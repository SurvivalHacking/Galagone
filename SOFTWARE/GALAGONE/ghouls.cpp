// ============================================================================
// ghouls.cpp — Ghouls'n Ghosts (Capcom 1988) su CABINATONE. FASE 2: VIDEO+INPUT
//
// Hardware CPS-1, tutto verificato riga per riga su src/mame/capcom/cps1.cpp e
// cps1_v.cpp (MAME master):
//   main   68000 @ 10 MHz, vblank -> IPL1 (= IRQ2). L'ACK azzera la linea
//          (sulla scheda e' il PAL che risponde VPA: irqack_r di cps1.cpp).
//   sound  Z80 @ 3.579545 + YM2151  -> FASE 3, qui non c'e'
//   video  CPS-A + CPS-B-01, mapper DM620, 384x224 @ 59.6390 Hz
//          (8 MHz / (512 * 262) — CPS_PIXEL_CLOCK/CPS_HTOTAL/CPS_VTOTAL)
//   niente OKI6295: il set 'ghouls' non ha ROM di campioni
//
// Mappa (main_map di cps1.cpp):
//   000000-0fffff ROM      800000-800007 IN1 (giocatori)
//   800018-80001f IN0+DSW  800030-800037 coin control
//   800100-80013f CPS-A    800140-80017f CPS-B
//   800180-80018f soundlatch 1/2         900000-92ffff gfxram
//   ff0000-ffffff RAM
//
// ⭐ Prima di scrivere questo file, l'INTERO video e' stato validato OFFLINE:
// un harness in C (Musashi + questa stessa mappa + questo stesso renderer)
// compilato sul PC ha reso in PNG l'attract e il livello 1 giocato. Quello che
// c'e' qui e' la traduzione di codice gia' visto funzionare, non un tentativo.
// ============================================================================
#include <Arduino.h>
#include "lingua.h"   // TR(): scritta di caricamento in italiano / inglese
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_cache.h"
#if __has_include("driver/ppa.h")
  #include "driver/ppa.h"
  #define GH_HAS_PPA 1
#else
  #define GH_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "sd_rom.h"
#include "input_bt.h"
#include "font8x8.h"
#include "audio_pce.h"
#include "cpus/z80/Z80.h"
#include "z80_bus.h"
#include "ghouls.h"

// YM2151 di Jarek Burczynski (versione vgmplay: dipende solo da mamedef.h, che
// il progetto ha gia' per fm.c). ⚠️ E' C puro: senza extern "C" i simboli
// verrebbero cercati decorati.
extern "C" {
#include "mamedef.h"      // ⚠️ PRIMA di ym2151.h: e' li' che stanno INT16 e
#include "ym2151.h"       //    stream_sample_t, da cui dipende il typedef SAMP
}

// Musashi e' C puro senza guardie __cplusplus: senza extern "C" i simboli
// verrebbero cercati decorati (stessa trappola gia' pagata con fm.h e z80_bus).
extern "C" {
#include "cpus/m68k/m68k.h"
#include "cpus/m68k/m68kops.h"      // m68k_set_tables()
}
#include "m68k_bus.h"               // callback globali condivise con outrun
extern "C" {
}

extern jd9165_lcd lcd;

// bit gamepad (come chooser.cpp / input_bt.cpp)
#define B_LEFT  0x01
#define B_RIGHT 0x02
#define B_UP    0x04
#define B_DOWN  0x08
#define B_FIRE  0x10
#define B_START 0x20
#define B_COIN  0x40
#define B_EXTRA 0x80             // 2o pulsante (tasto B sui pad Xbox, via C6)

// ---------------------------------------------------------------- geometria
#define GH_W  384                // area visibile: HBEND 64 -> HBSTART 448
#define GH_H  224                //                VBEND 16 -> VBSTART 240
// ⭐ L'origine dell'area visibile NON e' (0,0): MAME disegna in coordinate
// assolute del quadro e ritaglia a x=64..447, y=16..239. Le tilemap vanno
// quindi lette con +64/+16 sullo scroll, e gli sprite disegnati a -64/-16.
// (Il gioco stesso mette scroll1x = 0xFFC0 = -64 proprio per compensare: se si
// dimentica l'offset il layer del testo esce spostato di mezzo schermo.)
#define GH_XORG 64
#define GH_YORG 16

// dimensione a schermo, 4:3 come il monitor originale, il piu' grande possibile:
//   altezza 588 su 600 -> 588 * 4/3 = 784 di larghezza "ideale".
//   Il PPA scala a passi di 1/16: 42/16 = 2.625 esatto in verticale (224->588),
//   e in orizzontale 33/16 = 2.0625 -> 792 (l'alternativa 32/16 darebbe 768,
//   piu' lontano dal 4:3). 792/588 = 1.347 contro 1.333: 1% di larghezza in piu',
//   invisibile, e nessuna approssimazione nel passo del PPA.
#define GW    792
#define GH    588
#define GH_OX ((LCD_H_RES - GW) / 2)     // 116
#define GH_OY ((LCD_V_RES - GH) / 2)     // 6

// PACING: 8e6/(512*262) = 59.63899 Hz -> 16767 us. GH_SPEED_PCT come Black Tiger.
#define GH_SPEED_PCT 100
#define FRAME_US     (16767 * 100 / GH_SPEED_PCT)
#define CYC_FRAME    167672              // 10 MHz / 59.63899 Hz

// pannello di misura (spento: il gioco si prende tutto lo schermo)
#define GH_STATS 0

// ------------------------------------------------------------------- memoria
#define PRG_SIZE     0x100000            // ghouls usa 0x000000-0x0fffff
#define GFXRAM_SIZE  0x030000            // 900000-92ffff
#define MAINRAM_SIZE 0x010000            // ff0000-ffffff
#define GFXROM_SIZE  0x300000            // region "gfx" interlacciata (da SD)
#define GFXPX_SIZE   (GFXROM_SIZE * 2)   // 6 MB espansi a 1 byte/pixel
#define GFXROWS      (GFXROM_SIZE / 8)   // 393216 righe da 16 pixel
#define OBJ_SIZE     0x800
#define PAL_ENTRIES  0xc00

// tabelle di Musashi: 256 KB + 320 KB, allocate in PSRAM (vedi m68kops.c)
#define M68K_JUMP_SIZE   (0x10000 * sizeof(void *))
#define M68K_CYC_SIZE    (5 * 0x10000)

static uint8_t  *prg      = nullptr;     // ROM 68000            1 MB  PSRAM
static uint8_t  *gfxram   = nullptr;     // 900000-92ffff      192 KB  PSRAM
static uint8_t  *mainram  = nullptr;     // ff0000-ffffff       64 KB  INTERNA
static uint8_t  *gfxpx    = nullptr;     // grafica espansa      6 MB  PSRAM
static uint8_t  *rowblank = nullptr;     // 1 bit per riga      48 KB  PSRAM
static uint16_t *objbuf   = nullptr;     // obj latch a vblank   2 KB  INTERNA
static uint16_t *pal565   = nullptr;     // palette convertita   6 KB  INTERNA
static void     *m68k_jump = nullptr, *m68k_cyc = nullptr;

// ------------------------------------------------------- sottosistema sonoro
// Z80 @ 3.579545 MHz + YM2151 @ 3.579545 MHz. Niente OKI6295: il set 'ghouls'
// non ha ROM di campioni (ROMREGION_ERASEFF), quindi $F002/$F006 sono inerti.
//
// ⭐ Analisi STATICA del ROM sonoro (fatta sui byte di snd.bin, non supposta):
//   $0000  DI / IM 1 / LD SP,$D7FF / JP $005B          -> modo di interrupt 1
//   $0038  DI / LD BC,$F001 / LD A,(BC) / BIT 0,A ...  -> il gestore LEGGE lo
//          STATO del YM2151 e testa il bit 0 = flag del Timer A; termina con
//          RETI a $0059 (il core di Marat implementa ED 4D).
//   $F008 letto in un solo punto ($0124) = soundlatch; $F00A a $03B0.
//   $F004 = banco ROM (5 riferimenti), $F002/$F006 = OKI (inerti qui).
// Quindi: l'IRQ del Z80 sonoro nasce dal TIMER del YM2151, e si iniett a
// LIVELLO leggendo il registro di stato — la stessa soluzione di Black Tiger
// (in questo core la callback di IRQ e' commentata via, ma i flag vengono
// alzati dentro ym2151_update_one, righe 2424/2502).
#define SND_ROM_SIZE  0x18000            // 0x0000-0x7fff + 2 banchi a 0x10000
#define SNDRAM_SIZE   0x800              // 0xd000-0xd7ff
#define AUD_RATE      PCE_SAMPLERATE     // 32000, clock dell'I2S/ES8311
#define YM_CLOCK      3579545
#define SND_Z80_HZ    3579545
#define AUD_CHUNK     64                 // campioni per blocco (2 ms)
// cicli Z80 per campione in virgola fissa 16.16: 3579545/32000 = 111.8608
#define Z80_CYC_PER_SAMPLE_FP ((uint32_t)(((uint64_t)SND_Z80_HZ << 16) / AUD_RATE))
// Guadagno, MISURATO sull'harness (sndtest.c) e non messo a occhio: mandando
// al ROM sonoro i comandi $00..$40 il picco piu' alto del chip e' 16852, cioe'
// -5.8 dBFS. Con 3/4 il picco tipico sta a -8.3 dBFS e, siccome il core tosa
// gia' a +-32767, il caso peggiore assoluto e' 32767*3/4 = 24575: **non puo'
// mai clippare**. (MAME instrada a 0.35, ma qui l'altoparlante e' piccolo.)
#define AUD_GAIN_NUM  3
#define AUD_GAIN_DEN  4

static uint8_t  *snd_rom = nullptr;      // 96 KB PSRAM
static uint8_t  *sndram  = nullptr;      // 2 KB INTERNA
static void     *ym      = nullptr;
static Z80       sndcpu;
static int       snd_bank = 0;           // $F004 bit0 -> banco a 0x10000/0x14000
static uint8_t   ym_addr  = 0;           // registro latchato da $F000
static volatile uint8_t soundlatch = 0xFF, soundlatch2 = 0xFF;   // scritti dal 68000
static bool      audio_ok = false;
// ⚠️ i buffer del YM2151 sono a 32 BIT, non 16: in ym2151.h `SAMP` e'
// `stream_sample_t` = INT32 (la variante INT16 e' commentata via). Allocandoli
// a 16 bit, ym2151_update_one scrive il doppio dei byte e sfonda l'heap —
// crash preso dall'harness sul PC, sarebbe successo identico sul P4.
// (Parente stretto della trappola dei DUE buffer di fm.c su Black Tiger.)
static int32_t  *ym_l = nullptr, *ym_r = nullptr;
static int16_t  *aud_out = nullptr;

static uint16_t cps_a[0x20], cps_b[0x20];
static uint8_t  in0 = 0xFF, in1_lo = 0xFF;      // tutti ACTIVE LOW
static uint8_t  dswa = 0xFF, dswb = 0xFF, dswc = 0xFF;
static bool     pal_dirty = true;

// video
static uint16_t *fb = nullptr, *gamebuf = nullptr;
static size_t    fb_sz = 0, gb_sz = 0;
static void     *panel_fb = nullptr;
static bool      fb_internal = false;
#if GH_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
static bool ppa_ok = false;
#endif
static bool ppa_direct = false;

// ============================================================ mappa memoria
// Percorso caldissimo: ordinato per frequenza misurata sull'harness
// (26k letture a 16 bit per frame, di cui la stragrande maggioranza dalla ROM).
static inline uint32_t rd16(uint32_t a)
{
    if (a < PRG_SIZE)                  return (prg[a] << 8) | prg[a + 1];
    if (a >= 0xff0000)                 { a &= 0xffff; return (mainram[a] << 8) | mainram[a + 1]; }
    if (a >= 0x900000 && a < 0x930000) { a -= 0x900000; return (gfxram[a] << 8) | gfxram[a + 1]; }
    if (a >= 0x800000 && a < 0x800008) return (in1_lo << 8) | in1_lo;   // IN1: P1 basso, P2 alto
    if (a >= 0x800018 && a < 0x800020) {                                // cps1_dsw_r
        const int off = (a - 0x800018) >> 1;
        int v = 0xff;
        if      (off == 0) v = in0;
        else if (off == 1) v = dswa;
        else if (off == 2) v = dswb;
        else if (off == 3) v = dswc;
        return (v << 8) | 0xff;        // il byte basso e' sempre 0xff
    }
    // CPS-B in lettura: per ghouls (CPS_B_01) non c'e' ne' ID ne' moltiplicatore
    // di protezione (cpsb_addr = -1, mult "__not_applicable__"): torna il registro.
    if (a >= 0x800140 && a < 0x800180) return cps_b[(a - 0x800140) >> 1];
    return 0xffff;
}

static inline void wr16(uint32_t a, uint32_t v)
{
    if (a >= 0xff0000)                 { a &= 0xffff; mainram[a] = v >> 8; mainram[a + 1] = v; return; }
    if (a >= 0x900000 && a < 0x930000) {
        a -= 0x900000; gfxram[a] = v >> 8; gfxram[a + 1] = v;
        pal_dirty = true;              // vedi gh_build_palette(): rifa' solo se serve
        return;
    }
    if (a >= 0x800100 && a < 0x800140) { cps_a[(a - 0x800100) >> 1] = v; pal_dirty = true; return; }
    if (a >= 0x800140 && a < 0x800180) { cps_b[(a - 0x800140) >> 1] = v; pal_dirty = true; return; }
    // soundlatch: cps1_soundlatch_w prende il byte BASSO se l'accesso tocca i
    // bit 0-7, altrimenti quello alto (qui arriva una word: byte basso).
    if (a >= 0x800180 && a < 0x800188) { soundlatch  = (uint8_t)v; return; }
    if (a >= 0x800188 && a < 0x800190) { soundlatch2 = (uint8_t)v; return; }
    // coin control (800030): ignorato. La ROM e' sola lettura.
}

// ⚠️ 2026-07-26: queste NON sono piu' le callback globali di Musashi. Con un
// secondo gioco 68000 (outrun) i simboli sarebbero duplicati in link, quindi le
// uniche definizioni globali stanno in m68k_bus.cpp e qui si registrano con
// m68k_bus_set() in gh_task(). Vedi m68k_bus.h (stesso schema di z80_bus).
static unsigned int gh_r8(unsigned int a)
{
    if (a < PRG_SIZE)                  return prg[a];
    if (a >= 0xff0000)                 return mainram[a & 0xffff];
    if (a >= 0x900000 && a < 0x930000) return gfxram[a - 0x900000];
    { const unsigned int w = rd16(a & ~1u); return (a & 1) ? (w & 0xff) : (w >> 8); }
}
static unsigned int gh_r16(unsigned int a) { return rd16(a); }
static unsigned int gh_r32(unsigned int a) { return (rd16(a) << 16) | rd16(a + 2); }

static void gh_w8(unsigned int a, unsigned int v)
{
    if (a >= 0xff0000)                 { mainram[a & 0xffff] = v; return; }
    if (a >= 0x900000 && a < 0x930000) { gfxram[a - 0x900000] = v; pal_dirty = true; return; }
    // ⚠️ il soundlatch va intercettato QUI e non tramite lettura-modifica-scrittura
    // della word: il gioco ci scrive un BYTE, e passando da wr16 si perderebbe
    // quale dei due byte e' stato scritto (MAME sceglie in base a mem_mask).
    if (a >= 0x800180 && a < 0x800188) { soundlatch  = (uint8_t)v; return; }
    if (a >= 0x800188 && a < 0x800190) { soundlatch2 = (uint8_t)v; return; }
    unsigned int w = rd16(a & ~1u);
    w = (a & 1) ? ((w & 0xff00) | (v & 0xff)) : ((w & 0x00ff) | ((v & 0xff) << 8));
    wr16(a & ~1u, w);
}
static void gh_w16(unsigned int a, unsigned int v) { wr16(a, v); }
static void gh_w32(unsigned int a, unsigned int v) { wr16(a, v >> 16); wr16(a + 2, v); }

// ACK dell'interrupt: la scheda risponde VPA e CANCELLA la linea (irqack_r).
// Senza questo la IPL1 resterebbe asserita e il 68000 rientrerebbe nel gestore
// all'infinito appena riabilita gli interrupt.
static int gh_int_ack(int level)
{
    (void)level;
    m68k_set_irq(0);
    return M68K_INT_ACK_AUTOVECTOR;
}

static const M68kBus GH_BUS = {
    gh_r8, gh_r16, gh_r32, gh_w8, gh_w16, gh_w32, gh_int_ack
};

// ============================================================ basi video
// cps1_base() di cps1_v.cpp:2099:
//   base = reg * 256;  base &= ~(boundary - 1);  indice = (base & 0x3ffff)
// ⚠️ la maschera e' 0x3FFFF FISSA, NON la dimensione della gfxram (0x30000):
//    sbagliandola la palette finisce a offset 0, sopra la tilemap del testo.
static inline uint32_t cps_base(int reg, uint32_t boundary)
{
    uint32_t b = (uint32_t)cps_a[reg] * 0x100;
    b &= ~(boundary - 1);
    return b & 0x3ffff;
}
// indici a WORD dei registri CPS-A (cps1.h:176 e seguenti)
#define CPSA_OBJ        (0x00 / 2)
#define CPSA_SCROLL1    (0x02 / 2)
#define CPSA_SCROLL2    (0x04 / 2)
#define CPSA_SCROLL3    (0x06 / 2)
#define CPSA_OTHER      (0x08 / 2)
#define CPSA_PALETTE    (0x0a / 2)
#define CPSA_SCR1X      (0x0c / 2)
#define CPSA_SCR1Y      (0x0e / 2)
#define CPSA_SCR2X      (0x10 / 2)
#define CPSA_SCR2Y      (0x12 / 2)
#define CPSA_SCR3X      (0x14 / 2)
#define CPSA_SCR3Y      (0x16 / 2)
#define CPSA_ROWSCROLL  (0x20 / 2)
#define CPSA_VIDEOCTRL  (0x22 / 2)
// CPS-B-01: ctrl 0x26, priorita' 0x28-0x2e, palctrl 0x30, layer enable
// {scroll1 0x02, scroll2 0x04, scroll3 0x08} (cps1_v.cpp:486)
#define CPSB_LAYERCTRL  (0x26 / 2)
#define CPSB_PALCTRL    (0x30 / 2)

static inline uint32_t grw(uint32_t off)         // word big-endian nella gfxram
{
    return ((uint32_t)gfxram[off] << 8) | gfxram[off + 1];
}

// ============================================================ mapper DM620
// cps1_v.cpp:580. bank_sizes = { 0x8000, 0x2000, 0x2000, 0 }
//   SCROLL3 0x8000-0xbfff -> banco 1
//   SPRITES 0x2000-0x3fff -> banco 2
//   tutto il resto        -> banco 0
// Lo shift porta il codice nell'unita' comune (sprite/scroll2 x2, scroll3 x8).
#define GT_SPRITES 1
#define GT_SCROLL1 2
#define GT_SCROLL2 4
#define GT_SCROLL3 8
#define GT_STARS   16

static inline int dm620_map(int type, int code)
{
    int shift = 0;
    if      (type == GT_SPRITES) shift = 1;
    else if (type == GT_SCROLL2) shift = 1;
    else if (type == GT_SCROLL3) shift = 3;
    code <<= shift;

    if (code >= 0x8000 && code <= 0xbfff && (type & GT_SCROLL3))
        return (0x8000 + (code & 0x1fff)) >> shift;              // banco 1
    if (code >= 0x2000 && code <= 0x3fff && (type & GT_SPRITES))
        return (0xa000 + (code & 0x1fff)) >> shift;              // banco 2
    if (code >= 0x00000 && code <= 0x1ffff)
        return (code & 0x7fff) >> shift;                         // banco 0
    return -1;
}

// ============================================================ palette
// cps1_build_palette(): 6 pagine da 0x200 voci, copiate SOLO se abilitate dal
// registro palctrl; se una pagina iniziale e' saltata, le successive scalano.
// Colore: xRGB 4-4-4-4 con la "brightness" nei 4 bit alti.
static uint8_t bright_tab[16][16];        // [brightness][componente] -> 0..255

static void gh_init_bright(void)
{
    for (int b = 0; b < 16; b++) {
        const int bright = 0x0f + (b << 1);
        for (int c = 0; c < 16; c++)
            bright_tab[b][c] = (uint8_t)(c * 0x11 * bright / 0x2d);
    }
}

static void gh_build_palette(void)
{
    if (!pal_dirty) return;
    pal_dirty = false;

    const uint32_t off  = cps_base(CPSA_PALETTE, 0x400);   // m_palette_align
    const uint16_t ctrl = cps_b[CPSB_PALCTRL];
    uint32_t src = off;
    for (int page = 0; page < 6; page++) {
        if (ctrl & (1 << page)) {
            uint16_t *d = pal565 + page * 0x200;
            for (int i = 0; i < 0x200; i++) {
                const uint32_t v = grw(src); src += 2;
                const uint8_t *t = bright_tab[v >> 12];
                const uint8_t r = t[(v >> 8) & 0x0f];
                const uint8_t g = t[(v >> 4) & 0x0f];
                const uint8_t b = t[v & 0x0f];
                d[i] = (uint16_t)(((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3));
            }
        } else if (src != off) {
            src += 0x400;                 // pagina saltata (0x200 word)
        }
    }
}

// ============================================================ grafica
// Espansione UNA TANTUM di gfx.bin (3 MB interlacciati) a 1 byte/pixel (6 MB).
// Struttura della region: 8 byte = 1 riga da 16 pixel a 4 bit,
//   byte 0..3 = piani 0..3 dei pixel 0..7   (bit MSB-first)
//   byte 4..7 = idem per i pixel 8..15
// da cui: tile 16x16 n -> riga n*16+y ; 8x8 n -> riga n*8+y meta' 0/1 ;
//         32x32 n -> righe n*64+2y e +1 (32 byte CONTIGUI).
static void gh_expand_gfx(const uint8_t *raw)
{
    uint8_t *d = gfxpx;
    memset(rowblank, 0, GFXROWS / 8);
    for (uint32_t r = 0; r < GFXROWS; r++) {
        const uint8_t *s = raw + (size_t)r * 8;
        uint8_t any = 0;
        for (int h = 0; h < 2; h++) {
            const uint8_t b0 = s[h * 4], b1 = s[h * 4 + 1], b2 = s[h * 4 + 2], b3 = s[h * 4 + 3];
            for (int x = 0; x < 8; x++) {
                const uint8_t m = (uint8_t)(0x80 >> x);
                const uint8_t v = (uint8_t)(((b3 & m) ? 8 : 0) | ((b2 & m) ? 4 : 0) |
                                            ((b1 & m) ? 2 : 0) | ((b0 & m) ? 1 : 0));
                *d++ = v;
                if (v != 15) any = 1;      // pen 15 = trasparente
            }
        }
        // riga interamente trasparente: il renderer la salta di netto. E' la
        // stessa trappola/vittoria del layer di testo di Black Tiger (2000us -> 121us).
        if (!any) rowblank[r >> 3] |= (uint8_t)(1 << (r & 7));
    }
}

static inline bool row_blank(uint32_t row)
{
    return (rowblank[row >> 3] >> (row & 7)) & 1;
}

// ============================================================ render tilemap
// Scan delle tre tilemap (cps1_v.cpp:2434): logico (col,row) -> offset in RAM.
static inline int scan1(int c, int r) { return (r & 0x1f) + ((c & 0x3f) << 5) + ((r & 0x20) << 6); }
static inline int scan2(int c, int r) { return (r & 0x0f) + ((c & 0x3f) << 4) + ((r & 0x30) << 6); }
static inline int scan3(int c, int r) { return (r & 0x07) + ((c & 0x3f) << 3) + ((r & 0x38) << 6); }

static void gh_draw_layer(int layer)
{
    int sz, colbase, type;
    uint32_t off = 0;
    int sx, sy;
    if (layer == 1) {
        sz = 8;  colbase = 0x20; type = GT_SCROLL1; off = cps_base(CPSA_SCROLL1, 0x4000);
        sx = cps_a[CPSA_SCR1X] + GH_XORG; sy = cps_a[CPSA_SCR1Y] + GH_YORG;
    } else if (layer == 2) {
        sz = 16; colbase = 0x40; type = GT_SCROLL2; off = cps_base(CPSA_SCROLL2, 0x4000);
        sx = cps_a[CPSA_SCR2X] + GH_XORG; sy = cps_a[CPSA_SCR2Y] + GH_YORG;
    } else {
        sz = 32; colbase = 0x60; type = GT_SCROLL3; off = cps_base(CPSA_SCROLL3, 0x4000);
        sx = cps_a[CPSA_SCR3X] + GH_XORG; sy = cps_a[CPSA_SCR3Y] + GH_YORG;
    }
    sx &= 0xffff; sy &= 0xffff;

    // row scroll dello SCROLL2 (videocontrol bit0): ogni riga dello schermo ha
    // il suo scrollx = scroll2x + other[(riga + rowscroll_offs) & 0x3ff]
    const bool rowscroll = (layer == 2) && (cps_a[CPSA_VIDEOCTRL] & 1);
    const uint32_t other_off = cps_base(CPSA_OTHER, 0x800);
    const int rs_offs = cps_a[CPSA_ROWSCROLL];

    const int shift = (sz == 8) ? 3 : (sz == 16 ? 4 : 5);
    const int mask  = sz - 1;

    // Col row scroll ogni riga ha un'origine diversa: si disegna per righe di
    // schermo. Senza, si va per griglia di tile (molto piu' economico).
    if (rowscroll) {
        for (int py = 0; py < GH_H; py++) {
            const int rsx = (sx + (int16_t)grw(other_off + (((py + rs_offs) & 0x3ff) * 2))) & 0xffff;
            const int ty  = ((sy >> shift) + ((sy & mask) + py) / sz) & 0x3f;
            const int oy  = ((sy & mask) + py) & mask;
            for (int tc = -1;; tc++) {
                const int px0 = tc * sz - (rsx & mask);
                if (px0 >= GH_W) break;
                if (px0 + sz <= 0) continue;
                const int tx  = ((rsx >> shift) + tc) & 0x3f;
                const int idx = scan2(tx, ty);
                const int code = grw(off + idx * 4), attr = grw(off + idx * 4 + 2);
                const int c = dm620_map(type, code);
                if (c < 0) continue;
                const uint32_t row = (uint32_t)c * 16 + ((attr & 0x40) ? (15 - oy) : oy);
                if (row_blank(row)) continue;
                const uint8_t *src = gfxpx + (size_t)row * 16;
                const uint16_t *pal = pal565 + (((attr & 0x1f) + colbase) * 16);
                uint16_t *dst = fb + (size_t)py * GH_W;
                for (int x = 0; x < sz; x++) {
                    const int px = px0 + x;
                    if ((unsigned)px >= GH_W) continue;
                    const uint8_t v = src[(attr & 0x20) ? (sz - 1 - x) : x];
                    if (v != 15) dst[px] = pal[v];
                }
            }
        }
        return;
    }

    const int oy0 = sy & mask, ox0 = sx & mask;
    for (int tr = 0; tr * sz - oy0 < GH_H; tr++) {
        const int ty = ((sy >> shift) + tr) & 0x3f;
        const int syy = tr * sz - oy0;
        for (int tc = 0; tc * sz - ox0 < GH_W; tc++) {
            const int tx = ((sx >> shift) + tc) & 0x3f;
            const int sxx = tc * sz - ox0;
            const int idx = (sz == 8) ? scan1(tx, ty) : (sz == 16 ? scan2(tx, ty) : scan3(tx, ty));
            const int code = grw(off + idx * 4);
            const int attr = grw(off + idx * 4 + 2);
            const int c = dm620_map(type, (sz == 32) ? (code & 0x3fff) : code);
            if (c < 0) continue;
            const uint16_t *pal = pal565 + (((attr & 0x1f) + colbase) * 16);
            const bool fx = attr & 0x20, fy = attr & 0x40;
            // per lo scroll1 la META' del tile 16x16 dipende dal bit 5 dell'INDICE
            // in mappa, non dal codice (get_tile0_info: gfxset = BIT(tile_index,5))
            const int half = (sz == 8) ? ((idx >> 5) & 1) : 0;

            const int y0 = (syy < 0) ? -syy : 0;
            const int y1 = (syy + sz > GH_H) ? (GH_H - syy) : sz;
            const int x0 = (sxx < 0) ? -sxx : 0;
            const int x1 = (sxx + sz > GH_W) ? (GH_W - sxx) : sz;
            for (int y = y0; y < y1; y++) {
                const int sry = fy ? (sz - 1 - y) : y;
                uint32_t row;
                const uint8_t *src;
                if (sz == 8)       { row = (uint32_t)c * 8 + sry;      src = gfxpx + (size_t)row * 16 + half * 8; }
                else if (sz == 16) { row = (uint32_t)c * 16 + sry;     src = gfxpx + (size_t)row * 16; }
                else               { row = (uint32_t)c * 64 + sry * 2; src = gfxpx + (size_t)row * 16; }
                if (row_blank(row) && (sz != 32 || row_blank(row + 1))) continue;
                uint16_t *dst = fb + (size_t)(syy + y) * GH_W + sxx;
                if (!fx) {
                    for (int x = x0; x < x1; x++) {
                        const uint8_t v = src[x];
                        if (v != 15) dst[x] = pal[v];
                    }
                } else {
                    for (int x = x0; x < x1; x++) {
                        const uint8_t v = src[sz - 1 - x];
                        if (v != 15) dst[x] = pal[v];
                    }
                }
            }
        }
    }
}

// ============================================================ render sprite
// Tabella oggetti: 8 byte per voce (x, y, codice, attributi), fine marcata da
// attributi == 0xff00. La RAM oggetti e' BUFFERIZZATA a vblank (cps1_objram_latch).
static void gh_draw_sprite16(int c, const uint16_t *pal, bool fx, bool fy, int sx, int sy)
{
    const int y0 = (sy < 0) ? -sy : 0;
    const int y1 = (sy + 16 > GH_H) ? (GH_H - sy) : 16;
    const int x0 = (sx < 0) ? -sx : 0;
    const int x1 = (sx + 16 > GH_W) ? (GH_W - sx) : 16;
    if (y0 >= y1 || x0 >= x1) return;
    for (int y = y0; y < y1; y++) {
        const uint32_t row = (uint32_t)c * 16 + (fy ? (15 - y) : y);
        if (row_blank(row)) continue;
        const uint8_t *src = gfxpx + (size_t)row * 16;
        uint16_t *dst = fb + (size_t)(sy + y) * GH_W + sx;
        for (int x = x0; x < x1; x++) {
            const uint8_t v = src[fx ? (15 - x) : x];
            if (v != 15) dst[x] = pal[v];
        }
    }
}

// Latch della tabella oggetti a vblank (cps1_objram_latch di MAME): il renderer
// deve vedere la tabella com'era a fine quadro, non mentre il gioco la riscrive.
// ⚠️ NON si puo' fare con un memcpy: nella gfxram le word sono BIG-ENDIAN,
// mentre objbuf e' un uint16_t* letto in little-endian dal RISC-V. Copiando i
// byte cosi' com'erano, x=0x01B7 diventava 0xB701 e TUTTI gli sprite finivano
// fuori schermo — il gioco si vedeva completo di fondali ma senza personaggi.
// (Trovato con l'harness offline sul PC, prima di flashare.)
static void gh_latch_obj(void)
{
    const uint8_t *s = gfxram + cps_base(CPSA_OBJ, 0x800);
    for (int i = 0; i < OBJ_SIZE / 2; i++)
        objbuf[i] = (uint16_t)((s[i * 2] << 8) | s[i * 2 + 1]);
}

static void gh_draw_sprites(void)
{
    for (int i = 0; i < OBJ_SIZE / 8; i++) {
        const uint16_t *e = objbuf + i * 4;
        const int colour = e[3];
        if ((colour & 0xff00) == 0xff00) break;      // marcatore di fine tabella
        const int x = e[0], y = e[1];
        int code = e[2];
        const int c0 = dm620_map(GT_SPRITES, code);
        if (c0 < 0) continue;
        const uint16_t *pal = pal565 + ((colour & 0x1f) * 16);
        const bool fx = colour & 0x20, fy = colour & 0x40;

        if (colour & 0xff00) {
            const int nx = ((colour & 0x0f00) >> 8) + 1;
            const int ny = ((colour & 0xf000) >> 12) + 1;
            for (int nys = 0; nys < ny; nys++) {
                const int sy = ((y + nys * 16) & 0x1ff) - GH_YORG;
                for (int nxs = 0; nxs < nx; nxs++) {
                    const int sx = ((x + nxs * 16) & 0x1ff) - GH_XORG;
                    // blocco: il codice avanza di 1 in orizzontale ma resta
                    // dentro la stessa "riga" di 16 (code & ~0xf), e di 0x10
                    // per ogni riga verticale (cps1_render_sprites)
                    int cc;
                    if (fx) cc = (code & ~0xf) + ((code + (nx - 1) - nxs) & 0xf);
                    else    cc = (code & ~0xf) + ((code + nxs) & 0xf);
                    cc += 0x10 * (fy ? (ny - 1 - nys) : nys);
                    const int c = dm620_map(GT_SPRITES, cc);
                    if (c >= 0) gh_draw_sprite16(c, pal, fx, fy, sx, sy);
                }
            }
        } else {
            gh_draw_sprite16(c0, pal, fx, fy,
                             (x & 0x1ff) - GH_XORG, (y & 0x1ff) - GH_YORG);
        }
    }
}

// Barra verde del volume (COIN tenuto = modalita' volume, vedi input_bt).
// ⚠️ NON DEVE LAMPEGGIARE, ed e' garantito dal punto in cui si disegna: va
// dentro `fb`, alla risoluzione nativa, come ULTIMA cosa del frame. Quindi:
//  - viene ridisegnata a OGNI frame (il fondo di fb e' appena stato riempito),
//    non a frame alterni;
//  - passa dal PPA insieme al gioco, quindi non c'e' nessuna scrittura diretta
//    nel framebuffer del pannello che possa essere sovrascritta dal frame dopo.
// (Disegnarla invece dopo la scala, direttamente sul pannello, la farebbe
// sparire e riapparire a ogni blit: e' l'errore da non fare.)
static void gh_draw_vol_bar(void)
{
    if (!bt_vol_mode()) return;
    const int BW = 240, BH = 9, BX = (GH_W - BW) / 2, BY = 4;   // coord native
    const int vfill = BW * bt_vol_pct() / 100;
    for (int y = 0; y < BH; y++) {
        uint16_t *row = fb + (size_t)(BY + y) * GH_W + BX;
        for (int x = 0; x < BW; x++) {
            const bool border = (y < 1 || y >= BH - 1 || x < 1 || x >= BW - 1);
            row[x] = border ? 0xFFFF : (x < vfill ? 0x07E0 : 0x2104);
        }
    }
}

static void gh_render(void)
{
    gh_build_palette();

    // Sfondo: i giochi CPS-1 usano la pen 0xbff come colore di fondo
    // (bitmap.fill(0xbff) in screen_update_cps1).
    {
        const uint16_t bg = pal565[0xbff];
        uint32_t *p = (uint32_t *)fb;
        const uint32_t v2 = ((uint32_t)bg << 16) | bg;
        for (size_t i = 0; i < (size_t)GH_W * GH_H / 2; i++) p[i] = v2;
    }

    // ordine e abilitazione dei layer dal registro di controllo del CPS-B.
    // Le priorita' fini (maschere 0x28-0x2e) NON sono implementate in fase 2:
    // come su Black Tiger e GnG, gli sprite restano sopra i tile.
    const uint16_t ctrl = cps_b[CPSB_LAYERCTRL];
    const int order[4] = { (ctrl >> 6) & 3, (ctrl >> 8) & 3, (ctrl >> 10) & 3, (ctrl >> 12) & 3 };
    for (int i = 0; i < 4; i++) {
        const int l = order[i];
        if (l == 0) gh_draw_sprites();
        else if (l == 1 && (ctrl & 0x02)) gh_draw_layer(1);
        else if (l == 2 && (ctrl & 0x04)) gh_draw_layer(2);
        else if (l == 3 && (ctrl & 0x08)) gh_draw_layer(3);
    }

    gh_draw_vol_bar();      // sopra a tutto, ultima cosa dentro fb
}

// ============================================================ audio: Z80+YM2151
// Mappa del Z80 sonoro (sub_map di cps1.cpp:631):
//   0000-7fff ROM fissa          8000-bfff ROM bancata ($F004 bit0)
//   d000-d7ff RAM                f000/f001 YM2151 (indirizzo/dato; f001 in
//                                lettura = STATO)
//   f002 OKI (assente)           f004 banco    f006 pin7 OKI (assente)
//   f008 soundlatch              f00a soundlatch 2 ("sound timer fade")
static uint8_t gh_snd_rd(uint16_t a)
{
    if (a < 0x8000)  return snd_rom[a];
    if (a < 0xc000)  return snd_rom[0x10000 + snd_bank * 0x4000 + (a - 0x8000)];
    if (a >= 0xd000 && a < 0xd800) return sndram[a - 0xd000];
    if (a == 0xf001) return (uint8_t)ym2151_read_status(ym);
    if (a == 0xf002) return 0;              // OKI assente: stato "non suona"
    if (a == 0xf008) return soundlatch;
    if (a == 0xf00a) return soundlatch2;
    return 0xff;
}

static void gh_snd_wr(uint16_t a, uint8_t v)
{
    if (a >= 0xd000 && a < 0xd800) { sndram[a - 0xd000] = v; return; }
    if (a == 0xf000) { ym_addr = v; return; }
    if (a == 0xf001) { ym2151_write_reg(ym, ym_addr, v); return; }
    if (a == 0xf004) { snd_bank = v & 1; return; }
    // f002/f006 = OKI: nessuna ROM di campioni in questo set, scritture inerti
}

static uint8_t gh_snd_in(uint16_t p)          { (void)p; return 0xff; }
static void    gh_snd_out(uint16_t p, uint8_t v) { (void)p; (void)v; }

static const Z80Bus gh_snd_bus = { gh_snd_rd, gh_snd_wr, gh_snd_in, gh_snd_out, gh_snd_rd };
// ---- fine del bus sonoro: da qui in su il blocco viene estratto VERBATIM e
//      compilato sul PC dall'harness (sndtest.c), come per il video ----

static void gh_audio_init(void)
{
    ym_l    = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_INTERNAL);
    ym_r    = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_INTERNAL);
    aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!ym_l || !ym_r || !aud_out) return;

    ym = ym2151_init(YM_CLOCK, AUD_RATE);
    if (!ym) return;
    ym2151_reset_chip(ym);

    z80_bus_set(&gh_snd_bus);
    ResetZ80(&sndcpu);
    sndcpu.IRequest = INT_NONE;
    sndcpu.IAutoReset = 1;
    sndcpu.TrapBadOps = 0;

    audio_pce_begin();
    audio_ok = true;
}

// Task audio sul CORE 0 (l'emulazione sta sul core 1). E' l'audio a dare il
// tempo al Z80 sonoro, non il video: audio_pce_write e' BLOCCANTE finche' il
// DMA non consuma, quindi i 32000 campioni/s scandiscono da soli il clock del
// chip e della CPU sonora. Lezione di Hyper Sports: se lo ritma il video, la
// musica rallenta quando calano gli fps.
static void gh_audio_task(void *arg)
{
    (void)arg;
    uint32_t acc = 0;
    for (;;) {
        // 1) il Z80 sonoro avanza del tempo del blocco, a fette di 8 campioni,
        //    iniettando l'IRQ del timer. A LIVELLO, non a fronte: il gestore
        //    azzera il flag scrivendo il registro $14, e finche' il flag c'e'
        //    la linea resta asserita. IntZ80 azzera da solo IFF_1.
        for (int s = 0; s < AUD_CHUNK; s += 8) {
            acc += Z80_CYC_PER_SAMPLE_FP * 8;
            const int cyc = (int)(acc >> 16);
            acc &= 0xffff;
            ExecZ80(&sndcpu, cyc);
            if ((ym2151_read_status(ym) & 0x03) && (sndcpu.IFF & IFF_1))
                IntZ80(&sndcpu, INT_RST38);
        }

        // 2) il chip genera il blocco (qui dentro avanzano i suoi timer)
        SAMP *bufs[2] = { (SAMP *)ym_l, (SAMP *)ym_r };
        ym2151_update_one(ym, bufs, AUD_CHUNK);

        // 3) mix stereo -> I2S. La write blocca: e' il nostro orologio.
        for (int i = 0; i < AUD_CHUNK; i++) {
            int l = ym_l[i] * AUD_GAIN_NUM / AUD_GAIN_DEN;
            int r = ym_r[i] * AUD_GAIN_NUM / AUD_GAIN_DEN;
            if (l >  32767) l =  32767; if (l < -32768) l = -32768;
            if (r >  32767) r =  32767; if (r < -32768) r = -32768;
            aud_out[i * 2]     = (int16_t)l;
            aud_out[i * 2 + 1] = (int16_t)r;
        }
        audio_pce_write(aud_out, AUD_CHUNK);
    }
}

// ============================================================ scala + blit
static void gh_scale(void)
{
#if GH_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};
        op.in.buffer          = fb;
        op.in.pic_w           = GH_W; op.in.pic_h   = GH_H;
        op.in.block_w         = GH_W; op.in.block_h = GH_H;
        op.in.block_offset_x  = 0;    op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? GH_OX : 0;
        op.out.block_offset_y = direct ? GH_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = PPA_SRM_ROTATION_ANGLE_0;
        op.scale_x            = (float)GW / (float)GH_W;   // 2.0625 = 33/16
        op.scale_y            = (float)GH / (float)GH_H;   // 2.625  = 42/16
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) { ppa_direct = direct; return; }
        ppa_ok = false;
    }
#endif
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)GH_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)GH_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)y * ystep) >> 16) * GH_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void gh_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(GH_OX, GH_OY, GH_OX + GW, GH_OY + GH, gamebuf);
}

// ============================================================ testo/errori
static void gh_text_direct(int x, int y, const char *s, uint16_t fg, int SC)
{
    const int n = (int)strlen(s);
    const int W = n * 8 * SC, H = 8 * SC;
    if (W <= 0 || W > LCD_H_RES) return;
    uint16_t *buf = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_INTERNAL);
    if (!buf) buf = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_SPIRAM);
    if (!buf) return;
    memset(buf, 0, (size_t)W * H * 2);
    for (int ci = 0; ci < n; ci++) {
        char ch = s[ci];
        if (ch < 0x20 || ch > 0x7E) ch = 0x20;
        const uint8_t *g = FONT8X8[ch - 0x20];
        for (int row = 0; row < 8; row++) {
            const uint8_t bits = g[row];
            for (int col = 0; col < 8; col++) {
                if (!(bits & (1 << col))) continue;
                for (int dy = 0; dy < SC; dy++)
                    for (int dx = 0; dx < SC; dx++)
                        buf[(row * SC + dy) * W + (ci * 8 + col) * SC + dx] = fg;
            }
        }
    }
    lcd.lcd_draw_bitmap(x, y, x + W, y + H, buf);
    heap_caps_free(buf);
}

static void gh_fatal(const char *msg)
{
    lcd.clear_fb_black();
    gh_text_direct(60, 200, TR("GHOULS'N GHOSTS - ERRORE", "GHOULS'N GHOSTS - ERROR"), 0xF800, 4);
    gh_text_direct(60, 280, msg, 0xFFFF, 2);
    gh_text_direct(60, 340, TR("Lanciare romconv_ghouls.py e copiare", "Run romconv_ghouls.py and copy"), 0x8C51, 2);
    gh_text_direct(60, 370, TR("la cartella ghouls in /ghouls/ sulla SD.", "the ghouls folder to /ghouls/ on the SD."), 0x8C51, 2);
    gh_text_direct(60, 430, TR("FIRE = torna al menu", "FIRE = back to menu"), 0xFFE0, 2);
    uint8_t prev = bt_get_buttons();
    for (;;) {
        const uint8_t b = bt_get_buttons(), e = b & ~prev; prev = b;
        if (e & (B_FIRE | B_START)) break;
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    esp_restart();
}

// ============================================================ caricamento
static bool gh_load(char *err, size_t errlen)
{
    if (!sd_mount_ready()) { snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED")); return false; }

    prg = (uint8_t *)heap_caps_malloc(PRG_SIZE, MALLOC_CAP_SPIRAM);
    if (!prg) { snprintf(err, errlen, TR("PSRAM ESAURITA (code)", "PSRAM FULL (code)")); return false; }
    memset(prg, 0xff, PRG_SIZE);
    if (sd_read_exact("/sdcard/ghouls/code.bin", prg, PRG_SIZE) != PRG_SIZE) {
        snprintf(err, errlen, TR("MANCA/ERRATO /ghouls/code.bin", "MISSING/BAD /ghouls/code.bin")); return false;
    }

    // ⭐ PATCH DI MAME: il self-test di ghouls dura un'eternita' (con il ROM
    // integro l'harness misurava 21000 istr/frame in un loop di 153 PC e nessun
    // disegno). MAME lo salta cosi': rom[0x61964/2] = JMP $00000400.
    prg[0x61964] = 0x4e; prg[0x61965] = 0xf9;
    prg[0x61966] = 0x00; prg[0x61967] = 0x00;
    prg[0x61968] = 0x04; prg[0x61969] = 0x00;

    uint8_t *raw = (uint8_t *)heap_caps_malloc(GFXROM_SIZE, MALLOC_CAP_SPIRAM);
    if (!raw) { snprintf(err, errlen, TR("PSRAM ESAURITA (gfx grezza)", "PSRAM FULL (raw gfx)")); return false; }
    if (sd_read_exact("/sdcard/ghouls/gfx.bin", raw, GFXROM_SIZE) != GFXROM_SIZE) {
        heap_caps_free(raw);
        snprintf(err, errlen, TR("MANCA/ERRATO /ghouls/gfx.bin", "MISSING/BAD /ghouls/gfx.bin")); return false;
    }
    gfxpx = (uint8_t *)heap_caps_malloc(GFXPX_SIZE, MALLOC_CAP_SPIRAM);
    rowblank = (uint8_t *)heap_caps_malloc(GFXROWS / 8, MALLOC_CAP_SPIRAM);
    if (!gfxpx || !rowblank) {
        heap_caps_free(raw);
        snprintf(err, errlen, TR("PSRAM ESAURITA (gfx espansa)", "PSRAM FULL (expanded gfx)")); return false;
    }
    gh_expand_gfx(raw);
    heap_caps_free(raw);          // i 3 MB grezzi non servono piu'

    snd_rom = (uint8_t *)heap_caps_calloc(1, SND_ROM_SIZE, MALLOC_CAP_SPIRAM);
    if (!snd_rom) { snprintf(err, errlen, TR("PSRAM ESAURITA (snd)", "PSRAM FULL (snd)")); return false; }
    if (sd_read_exact("/sdcard/ghouls/snd.bin", snd_rom, SND_ROM_SIZE) != SND_ROM_SIZE) {
        snprintf(err, errlen, TR("MANCA/ERRATO /ghouls/snd.bin", "MISSING/BAD /ghouls/snd.bin")); return false;
    }
    return true;
}

static bool gh_alloc(char *err, size_t errlen)
{
    // RAM del 68000: piccola e caldissima -> INTERNA. gfxram (192 KB) invece in
    // PSRAM: e' grande e la legge quasi solo il renderer, in modo sequenziale.
    if (!mainram) mainram = (uint8_t *)heap_caps_calloc(1, MAINRAM_SIZE, MALLOC_CAP_INTERNAL);
    if (!objbuf)  objbuf  = (uint16_t *)heap_caps_calloc(1, OBJ_SIZE, MALLOC_CAP_INTERNAL);
    if (!pal565)  pal565  = (uint16_t *)heap_caps_calloc(1, PAL_ENTRIES * 2, MALLOC_CAP_INTERNAL);
    if (!sndram)  sndram  = (uint8_t *)heap_caps_calloc(1, SNDRAM_SIZE, MALLOC_CAP_INTERNAL);
    if (!mainram || !objbuf || !pal565 || !sndram) { snprintf(err, errlen, TR("RAM INTERNA ESAURITA", "INTERNAL RAM FULL")); return false; }
    if (!gfxram) gfxram = (uint8_t *)heap_caps_calloc(1, GFXRAM_SIZE, MALLOC_CAP_SPIRAM);
    if (!gfxram) { snprintf(err, errlen, TR("PSRAM ESAURITA (gfxram)", "PSRAM FULL (gfxram)")); return false; }

    // tabelle di Musashi in PSRAM (576 KB: non stanno nella DRAM interna e il
    // core Arduino non ha CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY)
    if (!m68k_jump) m68k_jump = heap_caps_calloc(1, M68K_JUMP_SIZE, MALLOC_CAP_SPIRAM);
    if (!m68k_cyc)  m68k_cyc  = heap_caps_calloc(1, M68K_CYC_SIZE,  MALLOC_CAP_SPIRAM);
    if (!m68k_jump || !m68k_cyc) { snprintf(err, errlen, TR("PSRAM ESAURITA (tabelle 68000)", "PSRAM FULL (68000 tables)")); return false; }
    return true;
}

// ============================================================ input
static void gh_read_inputs(void)
{
    const uint8_t b = bt_get_buttons();
    uint8_t i0 = 0xFF, i1 = 0xFF;
    // IN1 (cps1_2b_4way): b0 DESTRA, b1 SINISTRA, b2 GIU', b3 SU,
    //                     b4 BUTTON1 (spara), b5 BUTTON2 (salta)
    if (b & B_RIGHT) i1 &= ~0x01;
    if (b & B_LEFT)  i1 &= ~0x02;
    if (b & B_DOWN)  i1 &= ~0x04;
    if (b & B_UP)    i1 &= ~0x08;
    if (b & B_FIRE)  i1 &= ~0x10;
    if (b & B_EXTRA) i1 &= ~0x20;
    // IN0: b0 COIN1, b4 START1 (b6 = interruttore SERVICE, lasciato a riposo)
    if (b & B_COIN)  i0 &= ~0x01;
    if (b & B_START) i0 &= ~0x10;
    in0 = i0; in1_lo = i1;
}

// ============================================================ un frame
static void gh_run_frame(void)
{
    m68k_set_irq(2);                    // vblank -> IPL1 = IRQ2
    m68k_execute(CYC_FRAME);
    gh_latch_obj();      // tabella oggetti bufferizzata (vedi la nota sul big-endian)
}

// ============================================================ task
static void gh_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };

    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)GH_W * GH_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();
    // scritta di caricamento unica per tutti i giochi ARCADE, centrata:
    // "LOADING...SD" = 12 caratteri x 8 px x scala 6 = 576 px di larghezza
    gh_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                   TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    if (!gh_alloc(err, sizeof(err))) gh_fatal(err);
    if (!gh_load(err, sizeof(err)))  gh_fatal(err);

    gh_init_bright();
    memset(cps_a, 0, sizeof(cps_a));
    memset(cps_b, 0, sizeof(cps_b));
    memset(mainram, 0, MAINRAM_SIZE);
    memset(gfxram, 0, GFXRAM_SIZE);
    pal_dirty = true;

#if GH_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    // ⚠️ m68k_set_tables() PRIMA di m68k_init(): e' init che costruisce la
    // tabella dei salti, e senza puntatori validi scriverebbe a indirizzo 0.
    m68k_bus_set(&GH_BUS);          // le callback globali stanno in m68k_bus.cpp
    m68k_set_tables(m68k_jump, m68k_cyc);
    m68k_init();
    m68k_set_cpu_type(M68K_CPU_TYPE_68000);
    m68k_pulse_reset();

    bt_input_begin();

    // ⛔⛔⛔ L'AUDIO SI SERVE **PRIMA** DEL FRAMEBUFFER (2026-08-13).
    // Referto dell'utente: «non c'e' piu' audio». Diffando contro il backup del
    // 1 agosto — quando suonava — `ghouls.cpp`, `ym2151.c`, `audio_pce.cpp` e
    // `m68kconf.h` sono risultati IDENTICI: non c'e' nessuna regressione nel
    // codice di questo gioco. Cio' che e' cambiato e' il BILANCIO DELLA RAM
    // INTERNA, perche' ogni gioco aggiunto al binario porta con se' le sue
    // variabili globali, e qui l'audio era l'ULTIMO della fila:
    //     framebuffer 168 KB -> RAM di lavoro -> ROM -> ...e infine l'audio.
    // Chi arriva ultimo trova la porta chiusa, e — questa e' la parte cattiva —
    // **non lascia nessun sintomo**: il video e' perfetto e il gioco gira.
    // E' esattamente [[feedback_audio_muto_e_ram_interna]], che dice anche la
    // cura: **inizializzare l'audio PRIMA dei buffer video**. L'ordine di
    // allocazione e' una decisione di progetto, non un dettaglio: il
    // framebuffer un ripiego in PSRAM ce l'ha (si perde velocita'), le tabelle
    // del YM2151 e i buffer DMA dell'I2S no.
    // ⚠️ La create del task resta DOPO gh_load(): il task audio legge la ROM
    // sonora e `sndram`, e farlo partire prima che siano caricate sarebbe
    // rumore o un crash.
    gh_audio_init();
    if (audio_ok) {
        // ⭐ L'esito della create va CONTROLLATO: se fallisce per mancanza di
        // RAM interna (lo stack di un task non ha ripiego in PSRAM) il guasto
        // e' muto e accusa la cosa sbagliata — su Metal Slug lo stesso difetto
        // faceva stampare «Z80 ERROR» al BIOS del gioco
        // ([[feedback_stack_task_prenotato_per_primo]]).
        if (xTaskCreatePinnedToCore(gh_audio_task, "gh_audio", 8192,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            audio_ok = false;
    }
    // ⭐ Rete di sicurezza PERMANENTE: se l'audio non e' partito lo si dice, con
    // dentro il numero che serve a capire perche'. Non e' un flash diagnostico —
    // e' la «riga a schermo se l'inizializzazione fallisce, con i KB liberi» che
    // le regole del progetto chiedono di lasciare installata. Senza, il prossimo
    // che perde l'audio ricomincia questa caccia da capo.
    if (!audio_ok) {
        char m[64];
        snprintf(m, sizeof m, TR("AUDIO KO - RAM INTERNA LIBERA %luK, MAX %luK", "AUDIO KO - FREE INTERNAL RAM %luK, MAX %luK"),
                 (unsigned long)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                 (unsigned long)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
        gh_text_direct(40, LCD_V_RES / 2 + 80, m, 0xF800, 3);
        vTaskDelay(pdMS_TO_TICKS(4000));
    }

    // ---- E SOLO ORA IL FRAMEBUFFER, con quello che resta ----------------
    // fb (168 KB) e' scritto pixel per pixel dal renderer: in RAM interna e'
    // molto piu' veloce. Ora che tutto cio' che NON ha un ripiego e' gia'
    // servito, la guardia puo' essere piu' stretta (48 KB invece di 80, come
    // raiden.cpp): se non entra si finisce in PSRAM e si perde velocita', non
    // l'audio.
    const size_t free_int_kb = heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024;
    if (free_int_kb > fb_sz / 1024 + 48)
        fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    fb_internal = (fb != nullptr);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    if (!fb || !gamebuf) esp_restart();
    memset(fb, 0, fb_sz); memset(gamebuf, 0, gb_sz);

    lcd.clear_fb_black();

    uint32_t frames = 0, fcount = 0, fps10 = 0;
    int64_t  t_fps = esp_timer_get_time();
    int64_t  start_held_since = 0;
    (void)fps10; (void)fb_internal;

    for (;;) {
        const int64_t t0 = esp_timer_get_time();

        gh_read_inputs();
        gh_run_frame();
        gh_render();
        gh_scale();
        gh_flush();

        frames++; fcount++;
        if (esp_timer_get_time() - t_fps >= 1000000) {
            fps10 = frames * 10; frames = 0; t_fps = esp_timer_get_time();
        }

        // USCITA: START TENUTO 3 SECONDI (START e' un pulsante del gioco)
        if (bt_get_buttons() & B_START) {
            if (!start_held_since) start_held_since = esp_timer_get_time();
            else if (esp_timer_get_time() - start_held_since >= 3000000) break;
        } else start_held_since = 0;

        const int64_t due = t0 + FRAME_US;
        int64_t left = due - esp_timer_get_time();
        if (left > 2000) vTaskDelay(pdMS_TO_TICKS((left - 1000) / 1000));
        while (esp_timer_get_time() < due) { /* rifinitura */ }
        if ((fcount & 63) == 0) vTaskDelay(1);      // respiro per il watchdog
    }

    lcd.clear_fb_black();
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

void ghouls_start(void)
{
    // stack generoso come gli altri emulatori (il core FM della fase 3 e i
    // renderer sforano i 4 KB classici)
    xTaskCreatePinnedToCore(gh_task, "ghouls", 16384, nullptr, 5, nullptr, 1);
}

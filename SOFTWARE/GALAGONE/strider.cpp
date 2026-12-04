// ============================================================================
// strider.cpp — Strider (Capcom 1989) su CABINATONE. Video + input + audio.
//
// ⭐ NON E' UN PORTING NUOVO: e' la TRASCRIZIONE di ghouls.cpp, che e' lo stesso
// hardware. Strider e Ghouls'n Ghosts sono entrambi CPS-1 con lo **stesso**
// chip di controllo video (cps1_v.cpp: {"ghouls", CPS_B_01, mapper_DM620} e
// {"strider", CPS_B_01, mapper_ST24M1}), quindi mappa di memoria, registri,
// palette, tilemap, sprite, interrupt e bus sonoro sono IDENTICI.
// Tutto cio' che cambia e' elencato qui sotto, e non c'e' nient'altro:
//
//   1. MAPPER della grafica: **ST24M1** invece di DM620. Due banchi da 0x8000
//      invece di 0x8000+0x2000+0x2000, e una tabella di intervalli diversa
//      (vedi st24m1_map()). E' l'unico punto in cui il codice diverge davvero.
//   2. GRAFICA da **4 MB** invece di 3 (8 MB espansi in PSRAM invece di 6).
//   3. **OKI6295**: Strider ha 256 KB di campioni ADPCM (18.11c + 19.12c) che
//      ghouls non aveva. Serve il chip, e si mixa col YM2151.
//   4. **STARS**: il mapper di Strider dichiara GFXTYPE_STARS e il CPS-B-01 ha
//      le maschere di abilitazione 0x30/0x30 -> il campo stellato esiste
//      davvero e va disegnato (cps1_render_stars di cps1_v.cpp).
//   5. TRE pulsanti (cps1_3b) invece di due.
//
// Hardware (src/mame/capcom/cps1.cpp, macchina cps1_10MHz):
//   main   68000 @ 10 MHz, vblank -> IPL1 (= IRQ2). L'ACK azzera la linea.
//   sound  Z80 @ 3.579545 + YM2151 @ 3.579545 + OKI6295 @ 1 MHz (16/4/4), pin7 alto
//   video  CPS-A + CPS-B-01, mapper ST24M1, 384x224 @ 59.6390 Hz
//
// Mappa (main_map di cps1.cpp):
//   000000-0fffff ROM      800000-800007 IN1 (giocatori)
//   800018-80001f IN0+DSW  800030-800037 coin control
//   800100-80013f CPS-A    800140-80017f CPS-B
//   800180-80018f soundlatch 1/2         900000-92ffff gfxram
//   ff0000-ffffff RAM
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
  #define ST_HAS_PPA 1
#else
  #define ST_HAS_PPA 0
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
#include "strider.h"

// YM2151 di Jarek Burczynski (versione vgmplay: dipende solo da mamedef.h).
// ⚠️ E' C puro: senza extern "C" i simboli verrebbero cercati decorati.
extern "C" {
#include "mamedef.h"      // ⚠️ PRIMA di ym2151.h: e' li' che stanno INT16 e
#include "ym2151.h"       //    stream_sample_t, da cui dipende il typedef SAMP
}

// Musashi e' C puro senza guardie __cplusplus.
extern "C" {
#include "cpus/m68k/m68k.h"
#include "cpus/m68k/m68kops.h"      // m68k_set_tables()
}
#include "m68k_bus.h"               // callback globali condivise con ghouls/outrun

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
#define ST_W  384                // area visibile: HBEND 64 -> HBSTART 448
#define ST_H  224                //                VBEND 16 -> VBSTART 240
// ⭐ L'origine dell'area visibile NON e' (0,0): MAME disegna in coordinate
// assolute del quadro e ritaglia a x=64..447, y=16..239. Le tilemap vanno
// quindi lette con +64/+16 sullo scroll, e gli sprite disegnati a -64/-16.
#define ST_XORG 64
#define ST_YORG 16

// dimensione a schermo, come ghouls: 4:3 il piu' grande possibile con passi
// del PPA esatti (33/16 in orizzontale, 42/16 in verticale).
#define GW    792
#define GH    588
#define ST_OX ((LCD_H_RES - GW) / 2)     // 116
#define ST_OY ((LCD_V_RES - GH) / 2)     // 6

// PACING: 8e6/(512*262) = 59.63899 Hz -> 16767 us.
#define ST_SPEED_PCT 100
#define FRAME_US     (16767 * 100 / ST_SPEED_PCT)
#define CYC_FRAME    167672              // 10 MHz / 59.63899 Hz

// ============================================================ overlay prestazioni
// ⭐⭐ IL PRIMO FLASH E' LO STRUMENTO, NON UNA CURA. Su STRIDER non e' MAI
// stato misurato niente: non si sa se sia lento ne' di quanto ne' DOVE. Le due
// leve candidate (idle-skip sul 68000, PPA non bloccante) valevano tanto su
// altri giochi e potrebbero non valere niente qui — su PC Engine una cura
// misurata e giusta in se' ha PEGGIORATO tutto, perche' era sul task sbagliato
// ([[feedback_ottimizzare_contando_accessi]] caso 5).
// Percio' questo va a 1 per un flash, si leggono i numeri, e SOLO POI si sceglie
// ([[ricetta_ottimizzare_fps_cabinatone]] passo 1 · [[feedback_una_modifica_per_flash]]).
// A 0 sparisce del tutto: si verifica sulla riga delle globali del compilatore.
#define ST_PROF 0
#if ST_PROF
// Blocchi audio prodotti, contati DAL TASK AUDIO (core 0) e letti dal ciclo di
// emulazione (core 1): `volatile` perche' attraversa i due core. E' l'unico modo
// di vedere da fuori se il task audio sta in pari
// ([[feedback_task_audio_indietro_watchdog]]: musica lenta e riavvii sono lo
// stesso difetto). Contatore monotono: la corsa in lettura e' benigna.
static volatile uint32_t st_aud_blocchi = 0;
// `heap_caps_get_free_size` e' costosa: si campiona UNA volta all'avvio, mai a
// ogni quadro ([[feedback_no_costly_calls_in_render]]).
static uint32_t st_lib_kb = 0;
// definita piu' avanti (sezione "testo/errori"): serve qui per disegnare.
static void st_text_direct(int x, int y, const char *s, uint16_t fg, int SC);
#endif

// ------------------------------------------------------------------- memoria
#define PRG_SIZE     0x100000            // strider usa 0x000000-0x0fffff
#define GFXRAM_SIZE  0x030000            // 900000-92ffff
#define MAINRAM_SIZE 0x010000            // ff0000-ffffff
// ⭐ QUI la differenza con ghouls: la region "gfx" e' di 4 MB (otto ROM da
// 512K, ROM_LOAD64_WORD) invece di 3, quindi l'espansione a 1 byte/pixel sono
// 8 MB e le righe da 16 pixel sono 524288 invece di 393216.
#define GFXROM_SIZE  0x400000
#define GFXPX_SIZE   (GFXROM_SIZE * 2)   // 8 MB espansi a 1 byte/pixel
#define GFXROWS      (GFXROM_SIZE / 8)   // 524288 righe da 16 pixel
#define OBJ_SIZE     0x800
#define PAL_ENTRIES  0xc00
#define OKI_ROM_SIZE 0x40000             // campioni ADPCM (ghouls non li aveva)
// La "stars ROM" e' una COPIA dei primi byte della gfx (ROM_COPY nel driver);
// MAME ne usa 0x2000 (cps1_v.cpp:2543), leggendo 8 byte per voce.
#define STARS_ROM_SZ 0x2000

// tabelle di Musashi: 256 KB + 320 KB, allocate in PSRAM (vedi m68kops.c)
#define M68K_JUMP_SIZE   (0x10000 * sizeof(void *))
#define M68K_CYC_SIZE    (5 * 0x10000)

static uint8_t  *prg      = nullptr;     // ROM 68000            1 MB  PSRAM
static uint8_t  *gfxram   = nullptr;     // 900000-92ffff      192 KB  PSRAM
static uint8_t  *mainram  = nullptr;     // ff0000-ffffff       64 KB  INTERNA
static uint8_t  *gfxpx    = nullptr;     // grafica espansa      8 MB  PSRAM
static uint8_t  *rowblank = nullptr;     // 1 bit per riga      64 KB  PSRAM
static uint16_t *objbuf   = nullptr;     // obj latch a vblank   2 KB  INTERNA
static uint16_t *pal565   = nullptr;     // palette convertita   6 KB  INTERNA
static void     *m68k_jump = nullptr, *m68k_cyc = nullptr;

// ------------------------------------------------------- sottosistema sonoro
// Z80 @ 3.579545 MHz + YM2151 + OKI6295. Il ROM sonoro e' lo stesso schema di
// ghouls (analisi statica gia' fatta li'): IM 1, gestore a $0038 che legge lo
// STATO del YM2151 e testa il flag del Timer A, idle loop `EI ; JR $-1`.
// L'IRQ si inietta quindi a LIVELLO leggendo il registro di stato.
#define SND_ROM_SIZE  0x18000            // 0x0000-0x7fff + 2 banchi a 0x10000
#define SNDRAM_SIZE   0x800              // 0xd000-0xd7ff
#define AUD_RATE      PCE_SAMPLERATE     // 32000, clock dell'I2S/ES8311
#define YM_CLOCK      3579545
#define SND_Z80_HZ    3579545
#define AUD_CHUNK     64                 // campioni per blocco (2 ms)
// cicli Z80 per campione in virgola fissa 16.16: 3579545/32000 = 111.8608
#define Z80_CYC_PER_SAMPLE_FP ((uint32_t)(((uint64_t)SND_Z80_HZ << 16) / AUD_RATE))
// Guadagno del YM2151: 3/4, lo stesso di ghouls, dove era stato MISURATO
// sull'harness (picco del chip 16852 = -5.8 dBFS, caso peggiore 32767*3/4 =
// 24575: non puo' clippare).
#define AUD_GAIN_NUM  3
#define AUD_GAIN_DEN  4
// Guadagno dell'OKI: 5/8. ⭐ Non e' un numero a occhio: MAME instrada il
// YM2151 a 0.35 e l'OKI a 0.30 (cps1_10MHz), cioe' l'OKI vale 0.857 volte il
// YM. Tenendo il YM a 3/4, l'OKI diventa 3/4 * 0.30/0.35 = 0.643 ~= 5/8, e il
// RAPPORTO fra i due resta quello della scheda vera.
// ⚠️ Il livello assoluto non e' mai stato ascoltato su questa scheda: se i
// campioni risultassero bassi si alza QUESTO numeratore, non il mix del chip.
#define OKI_GAIN_NUM  5
#define OKI_GAIN_DEN  8

static uint8_t  *snd_rom = nullptr;      // 96 KB PSRAM
static uint8_t  *oki_rom = nullptr;      // 256 KB PSRAM
static uint8_t  *sndram  = nullptr;      // 2 KB INTERNA
static void     *ym      = nullptr;
static Z80       sndcpu;
static int       snd_bank = 0;           // $F004 bit0 -> banco a 0x10000/0x14000
static uint8_t   ym_addr  = 0;           // registro latchato da $F000
static volatile uint8_t soundlatch = 0xFF, soundlatch2 = 0xFF;   // scritti dal 68000
static bool      audio_ok = false;
// ⚠️ i buffer del YM2151 sono a 32 BIT, non 16: in ym2151.h `SAMP` e'
// `stream_sample_t` = INT32. Allocandoli a 16 bit, ym2151_update_one scrive il
// doppio dei byte e sfonda l'heap (crash gia' pagato su ghouls).
static int32_t  *ym_l = nullptr, *ym_r = nullptr;
static int16_t  *aud_out = nullptr;

static uint16_t cps_a[0x20], cps_b[0x20];
static uint8_t  in0 = 0xFF, in1_lo = 0xFF;      // tutti ACTIVE LOW
static uint8_t  dswa = 0xFF, dswb = 0xFF, dswc = 0xFF;
static bool     pal_dirty = true;
static uint32_t frame_no = 0;                   // serve al lampeggio delle stelle

// video
static uint16_t *fb = nullptr, *gamebuf = nullptr;
static size_t    fb_sz = 0, gb_sz = 0;
static void     *panel_fb = nullptr;
static bool      fb_internal = false;
#if ST_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
static bool ppa_ok = false;
// ⚡⚡ PPA NON BLOCCANTE (2026-08-26). Il PPA e' un acceleratore HARDWARE: con
// `PPA_TRANS_MODE_BLOCKING` il core 1 resta fermo ad aspettarlo, e l'overlay
// l'ha MISURATO sul cabinato — **SCA 7,4 ms su 24,9 di quadro, il 30% del
// lavoro buttato in un'attesa**. Avviandolo e basta, quel tempo si sovrappone
// all'emulazione del quadro DOPO (CPU+REN = 17,5 ms, piu' che sufficienti a
// coprirlo). Stessa cura gia' pagata su SHINOBI (6,6 ms) e RAIDEN (5,2).
// ⚠️ Il prezzo e' una regola di sequenza: finche' il PPA non ha finito, `fb`
// NON si tocca (lo sta LEGGENDO) e nemmeno la banda del pannello — le
// sincronizzazioni della cache lavorano su righe INTERE, che attraversano il
// rettangolo che il PPA sta scrivendo. Per questo l'attesa sta **all'inizio del
// quadro dopo**, prima di qualunque scrittura, e l'overlay viene dopo di essa.
// Nessun buffer in piu': cambia solo l'ordine.
static SemaphoreHandle_t ppa_fatto = nullptr;
static volatile bool     ppa_in_corso = false;
static bool              ppa_async = false;   // spento se la registrazione fallisce

// gira in contesto di INTERRUZIONE: solo la Give, niente altro.
static bool IRAM_ATTR st_ppa_done(ppa_client_handle_t c, ppa_event_data_t *d, void *ud)
{
    (void)c; (void)d;
    BaseType_t sveglia = pdFALSE;
    xSemaphoreGiveFromISR((SemaphoreHandle_t)ud, &sveglia);
    return sveglia == pdTRUE;
}

// Aspetta che il PPA abbia finito. Da chiamare PRIMA di riscrivere `fb` o il
// pannello. Se il PPA e' rimasto bloccante non fa niente.
static void st_ppa_attendi(void)
{
    if (!ppa_in_corso) return;
    // ⚠️ Timeout di sicurezza: un semaforo che non arriva non deve poter
    // piantare il gioco per sempre — al massimo si perde un quadro.
    xSemaphoreTake(ppa_fatto, pdMS_TO_TICKS(100));
    ppa_in_corso = false;
}
#else
static inline void st_ppa_attendi(void) {}
#endif
static bool ppa_direct = false;

// ============================================================ mappa memoria
// Percorso caldissimo: ordinato per frequenza (la stragrande maggioranza degli
// accessi e' alla ROM).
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
    // CPS-B in lettura: per strider (CPS_B_01) non c'e' ne' ID ne' moltiplicatore
    // di protezione (cpsb_addr = -1, mult "__not_applicable__"): torna il registro.
    if (a >= 0x800140 && a < 0x800180) return cps_b[(a - 0x800140) >> 1];
    return 0xffff;
}

static inline void wr16(uint32_t a, uint32_t v)
{
    if (a >= 0xff0000)                 { a &= 0xffff; mainram[a] = v >> 8; mainram[a + 1] = v; return; }
    if (a >= 0x900000 && a < 0x930000) {
        a -= 0x900000; gfxram[a] = v >> 8; gfxram[a + 1] = v;
        pal_dirty = true;              // vedi st_build_palette(): rifa' solo se serve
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

// ⚠️ Queste NON sono le callback globali di Musashi: con piu' giochi a 68000 i
// simboli sarebbero duplicati in link. Le uniche definizioni globali stanno in
// m68k_bus.cpp e qui si registrano con m68k_bus_set() in st_task().
static unsigned int st_r8(unsigned int a)
{
    if (a < PRG_SIZE)                  return prg[a];
    if (a >= 0xff0000)                 return mainram[a & 0xffff];
    if (a >= 0x900000 && a < 0x930000) return gfxram[a - 0x900000];
    { const unsigned int w = rd16(a & ~1u); return (a & 1) ? (w & 0xff) : (w >> 8); }
}
static unsigned int st_r16(unsigned int a) { return rd16(a); }
static unsigned int st_r32(unsigned int a) { return (rd16(a) << 16) | rd16(a + 2); }

static void st_w8(unsigned int a, unsigned int v)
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
static void st_w16(unsigned int a, unsigned int v) { wr16(a, v); }
static void st_w32(unsigned int a, unsigned int v) { wr16(a, v >> 16); wr16(a + 2, v); }

// ACK dell'interrupt: la scheda risponde VPA e CANCELLA la linea (irqack_r).
static int st_int_ack(int level)
{
    (void)level;
    m68k_set_irq(0);
    return M68K_INT_ACK_AUTOVECTOR;
}

static const M68kBus ST_BUS = {
    st_r8, st_r16, st_r32, st_w8, st_w16, st_w32, st_int_ack
};

// ============================================================ basi video
// cps1_base() di cps1_v.cpp:
//   base = reg * 256;  base &= ~(boundary - 1);  indice = (base & 0x3ffff)
// ⚠️ la maschera e' 0x3FFFF FISSA, NON la dimensione della gfxram (0x30000).
static inline uint32_t cps_base(int reg, uint32_t boundary)
{
    uint32_t b = (uint32_t)cps_a[reg] * 0x100;
    b &= ~(boundary - 1);
    return b & 0x3ffff;
}
// indici a WORD dei registri CPS-A (cps1.h)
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
#define CPSA_STARS1X    (0x18 / 2)
#define CPSA_STARS1Y    (0x1a / 2)
#define CPSA_STARS2X    (0x1c / 2)
#define CPSA_STARS2Y    (0x1e / 2)
#define CPSA_ROWSCROLL  (0x20 / 2)
#define CPSA_VIDEOCTRL  (0x22 / 2)
// CPS-B-01: ctrl 0x26, priorita' 0x28-0x2e, palctrl 0x30, maschere di
// abilitazione {scroll1 0x02, scroll2 0x04, scroll3 0x08, stars1 0x30,
// stars2 0x30} (cps1_v.cpp, #define CPS_B_01).
#define CPSB_LAYERCTRL  (0x26 / 2)
#define CPSB_PALCTRL    (0x30 / 2)
#define CPSB_STARS_MASK 0x30

static inline uint32_t grw(uint32_t off)         // word big-endian nella gfxram
{
    return ((uint32_t)gfxram[off] << 8) | gfxram[off + 1];
}

// ============================================================ mapper ST24M1
// ⭐ E' L'UNICO PEZZO DI LOGICA CHE CAMBIA RISPETTO A GHOULS.
// cps1_v.cpp: #define mapper_ST24M1 { 0x8000, 0x8000, 0, 0 }, mapper_ST24M1_table
// La funzione e' la TRASCRIZIONE LETTERALE di cps_state::gfxrom_bank_mapper(),
// tabella compresa: si scorrono gli intervalli in ordine e si prende il PRIMO
// che contiene il codice **e** ha il tipo giusto — un intervallo che contiene
// il codice ma non il tipo non interrompe la ricerca (dettaglio che, scritto a
// mano invece che trascritto, si perde).
#define GT_SPRITES 1
#define GT_SCROLL1 2
#define GT_SCROLL2 4
#define GT_SCROLL3 8
#define GT_STARS   16

struct StGfxRange { int type, start, end, bank; };
static const StGfxRange ST24M1_TAB[] = {
    // verificata dal dump del PAL (commento di MAME):
    // banco 0 = pin 19 (ROM 2,4,6,8) · banco 1 = pin 16 (ROM 1,3,5,7)
    { GT_STARS,   0x00000, 0x003ff, 0 },
    { GT_SPRITES, 0x00000, 0x04fff, 0 },
    { GT_SCROLL2, 0x04000, 0x07fff, 0 },
    { GT_SCROLL3, 0x00000, 0x07fff, 1 },
    { GT_SCROLL1, 0x07000, 0x07fff, 1 },
    { 0, 0, 0, 0 }
};
static const int ST24M1_BANK[4] = { 0x8000, 0x8000, 0, 0 };

static inline int st24m1_map(int type, int code)
{
    int shift = 0;
    switch (type) {
        case GT_SPRITES: shift = 1; break;
        case GT_SCROLL1: shift = 0; break;
        case GT_SCROLL2: shift = 1; break;
        case GT_SCROLL3: shift = 3; break;
        default:         shift = 0; break;
    }
    code <<= shift;
    for (const StGfxRange *r = ST24M1_TAB; r->type; r++) {
        if (code >= r->start && code <= r->end && (r->type & type)) {
            int base = 0;
            for (int i = 0; i < r->bank; i++) base += ST24M1_BANK[i];
            return (base + (code & (ST24M1_BANK[r->bank] - 1))) >> shift;
        }
    }
    return -1;                          // fuori dalla ROM: tile trasparente
}

// ============================================================ palette
// cps1_build_palette(): 6 pagine da 0x200 voci, copiate SOLO se abilitate dal
// registro palctrl; se una pagina iniziale e' saltata, le successive scalano.
// Colore: xRGB 4-4-4-4 con la "brightness" nei 4 bit alti.
static uint8_t bright_tab[16][16];        // [brightness][componente] -> 0..255

static void st_init_bright(void)
{
    for (int b = 0; b < 16; b++) {
        const int bright = 0x0f + (b << 1);
        for (int c = 0; c < 16; c++)
            bright_tab[b][c] = (uint8_t)(c * 0x11 * bright / 0x2d);
    }
}

static void st_build_palette(void)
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
// Espansione UNA TANTUM di gfx.bin (4 MB interlacciati) a 1 byte/pixel (8 MB).
// Struttura della region: 8 byte = 1 riga da 16 pixel a 4 bit,
//   byte 0..3 = piani 0..3 dei pixel 0..7   (bit MSB-first)
//   byte 4..7 = idem per i pixel 8..15
// da cui: tile 16x16 n -> riga n*16+y ; 8x8 n -> riga n*8+y meta' 0/1 ;
//         32x32 n -> righe n*64+2y e +1 (32 byte CONTIGUI).
static void st_expand_gfx(const uint8_t *raw)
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
        // riga interamente trasparente: il renderer la salta di netto.
        if (!any) rowblank[r >> 3] |= (uint8_t)(1 << (r & 7));
        // ⚠️ RESPIRO: qui si scrivono 8 MB in PSRAM di fila (33% piu' che su
        // ghouls) e sono parecchi secondi senza mai bloccarsi. Ogni tratto
        // lungo va spezzato, o scatta il watchdog dei task.
        if ((r & 0xFFFF) == 0xFFFF) vTaskDelay(1);
    }
}

static inline bool row_blank(uint32_t row)
{
    return (rowblank[row >> 3] >> (row & 7)) & 1;
}

// ============================================================ render tilemap
// Scan delle tre tilemap (cps1_v.cpp): logico (col,row) -> offset in RAM.
static inline int scan1(int c, int r) { return (r & 0x1f) + ((c & 0x3f) << 5) + ((r & 0x20) << 6); }
static inline int scan2(int c, int r) { return (r & 0x0f) + ((c & 0x3f) << 4) + ((r & 0x30) << 6); }
static inline int scan3(int c, int r) { return (r & 0x07) + ((c & 0x3f) << 3) + ((r & 0x38) << 6); }

static void st_draw_layer(int layer)
{
    int sz, colbase, type;
    uint32_t off = 0;
    int sx, sy;
    if (layer == 1) {
        sz = 8;  colbase = 0x20; type = GT_SCROLL1; off = cps_base(CPSA_SCROLL1, 0x4000);
        sx = cps_a[CPSA_SCR1X] + ST_XORG; sy = cps_a[CPSA_SCR1Y] + ST_YORG;
    } else if (layer == 2) {
        sz = 16; colbase = 0x40; type = GT_SCROLL2; off = cps_base(CPSA_SCROLL2, 0x4000);
        sx = cps_a[CPSA_SCR2X] + ST_XORG; sy = cps_a[CPSA_SCR2Y] + ST_YORG;
    } else {
        sz = 32; colbase = 0x60; type = GT_SCROLL3; off = cps_base(CPSA_SCROLL3, 0x4000);
        sx = cps_a[CPSA_SCR3X] + ST_XORG; sy = cps_a[CPSA_SCR3Y] + ST_YORG;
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
        for (int py = 0; py < ST_H; py++) {
            const int rsx = (sx + (int16_t)grw(other_off + (((py + rs_offs) & 0x3ff) * 2))) & 0xffff;
            const int ty  = ((sy >> shift) + ((sy & mask) + py) / sz) & 0x3f;
            const int oy  = ((sy & mask) + py) & mask;
            for (int tc = -1;; tc++) {
                const int px0 = tc * sz - (rsx & mask);
                if (px0 >= ST_W) break;
                if (px0 + sz <= 0) continue;
                const int tx  = ((rsx >> shift) + tc) & 0x3f;
                const int idx = scan2(tx, ty);
                const int code = grw(off + idx * 4), attr = grw(off + idx * 4 + 2);
                const int c = st24m1_map(type, code);
                if (c < 0) continue;
                const uint32_t row = (uint32_t)c * 16 + ((attr & 0x40) ? (15 - oy) : oy);
                if (row_blank(row)) continue;
                const uint8_t *src = gfxpx + (size_t)row * 16;
                const uint16_t *pal = pal565 + (((attr & 0x1f) + colbase) * 16);
                uint16_t *dst = fb + (size_t)py * ST_W;
                for (int x = 0; x < sz; x++) {
                    const int px = px0 + x;
                    if ((unsigned)px >= ST_W) continue;
                    const uint8_t v = src[(attr & 0x20) ? (sz - 1 - x) : x];
                    if (v != 15) dst[px] = pal[v];
                }
            }
        }
        return;
    }

    const int oy0 = sy & mask, ox0 = sx & mask;
    for (int tr = 0; tr * sz - oy0 < ST_H; tr++) {
        const int ty = ((sy >> shift) + tr) & 0x3f;
        const int syy = tr * sz - oy0;
        for (int tc = 0; tc * sz - ox0 < ST_W; tc++) {
            const int tx = ((sx >> shift) + tc) & 0x3f;
            const int sxx = tc * sz - ox0;
            const int idx = (sz == 8) ? scan1(tx, ty) : (sz == 16 ? scan2(tx, ty) : scan3(tx, ty));
            const int code = grw(off + idx * 4);
            const int attr = grw(off + idx * 4 + 2);
            const int c = st24m1_map(type, (sz == 32) ? (code & 0x3fff) : code);
            if (c < 0) continue;
            const uint16_t *pal = pal565 + (((attr & 0x1f) + colbase) * 16);
            const bool fx = attr & 0x20, fy = attr & 0x40;
            // per lo scroll1 la META' del tile 16x16 dipende dal bit 5 dell'INDICE
            // in mappa, non dal codice (get_tile0_info: gfxset = BIT(tile_index,5))
            const int half = (sz == 8) ? ((idx >> 5) & 1) : 0;

            const int y0 = (syy < 0) ? -syy : 0;
            const int y1 = (syy + sz > ST_H) ? (ST_H - syy) : sz;
            const int x0 = (sxx < 0) ? -sxx : 0;
            const int x1 = (sxx + sz > ST_W) ? (ST_W - sxx) : sz;
            for (int y = y0; y < y1; y++) {
                const int sry = fy ? (sz - 1 - y) : y;
                uint32_t row;
                const uint8_t *src;
                if (sz == 8)       { row = (uint32_t)c * 8 + sry;      src = gfxpx + (size_t)row * 16 + half * 8; }
                else if (sz == 16) { row = (uint32_t)c * 16 + sry;     src = gfxpx + (size_t)row * 16; }
                else               { row = (uint32_t)c * 64 + sry * 2; src = gfxpx + (size_t)row * 16; }
                if (row_blank(row) && (sz != 32 || row_blank(row + 1))) continue;
                uint16_t *dst = fb + (size_t)(syy + y) * ST_W + sxx;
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
// attributi == 0xff00. La RAM oggetti e' BUFFERIZZATA a vblank.
static void st_draw_sprite16(int c, const uint16_t *pal, bool fx, bool fy, int sx, int sy)
{
    const int y0 = (sy < 0) ? -sy : 0;
    const int y1 = (sy + 16 > ST_H) ? (ST_H - sy) : 16;
    const int x0 = (sx < 0) ? -sx : 0;
    const int x1 = (sx + 16 > ST_W) ? (ST_W - sx) : 16;
    if (y0 >= y1 || x0 >= x1) return;
    for (int y = y0; y < y1; y++) {
        const uint32_t row = (uint32_t)c * 16 + (fy ? (15 - y) : y);
        if (row_blank(row)) continue;
        const uint8_t *src = gfxpx + (size_t)row * 16;
        uint16_t *dst = fb + (size_t)(sy + y) * ST_W + sx;
        for (int x = x0; x < x1; x++) {
            const uint8_t v = src[fx ? (15 - x) : x];
            if (v != 15) dst[x] = pal[v];
        }
    }
}

// Latch della tabella oggetti a vblank (cps1_objram_latch di MAME).
// ⚠️ NON si puo' fare con un memcpy: nella gfxram le word sono BIG-ENDIAN,
// mentre objbuf e' un uint16_t* letto in little-endian dal RISC-V. Copiando i
// byte cosi' com'erano, x=0x01B7 diventa 0xB701 e TUTTI gli sprite finiscono
// fuori schermo (difetto gia' trovato e corretto su ghouls).
static void st_latch_obj(void)
{
    const uint8_t *s = gfxram + cps_base(CPSA_OBJ, 0x800);
    for (int i = 0; i < OBJ_SIZE / 2; i++)
        objbuf[i] = (uint16_t)((s[i * 2] << 8) | s[i * 2 + 1]);
}

static void st_draw_sprites(void)
{
    for (int i = 0; i < OBJ_SIZE / 8; i++) {
        const uint16_t *e = objbuf + i * 4;
        const int colour = e[3];
        if ((colour & 0xff00) == 0xff00) break;      // marcatore di fine tabella
        const int x = e[0], y = e[1];
        int code = e[2];
        const int c0 = st24m1_map(GT_SPRITES, code);
        if (c0 < 0) continue;
        const uint16_t *pal = pal565 + ((colour & 0x1f) * 16);
        const bool fx = colour & 0x20, fy = colour & 0x40;

        if (colour & 0xff00) {
            const int nx = ((colour & 0x0f00) >> 8) + 1;
            const int ny = ((colour & 0xf000) >> 12) + 1;
            for (int nys = 0; nys < ny; nys++) {
                const int sy = ((y + nys * 16) & 0x1ff) - ST_YORG;
                for (int nxs = 0; nxs < nx; nxs++) {
                    const int sx = ((x + nxs * 16) & 0x1ff) - ST_XORG;
                    // blocco: il codice avanza di 1 in orizzontale ma resta
                    // dentro la stessa "riga" di 16 (code & ~0xf), e di 0x10
                    // per ogni riga verticale (cps1_render_sprites)
                    int cc;
                    if (fx) cc = (code & ~0xf) + ((code + (nx - 1) - nxs) & 0xf);
                    else    cc = (code & ~0xf) + ((code + nxs) & 0xf);
                    cc += 0x10 * (fy ? (ny - 1 - nys) : nys);
                    const int c = st24m1_map(GT_SPRITES, cc);
                    if (c >= 0) st_draw_sprite16(c, pal, fx, fy, sx, sy);
                }
            }
        } else {
            st_draw_sprite16(c0, pal, fx, fy,
                             (x & 0x1ff) - ST_XORG, (y & 0x1ff) - ST_YORG);
        }
    }
}

// ============================================================ campo stellato
// cps1_render_stars() di cps1_v.cpp, trascritta. ⭐ Ghouls non ce l'ha: il suo
// mapper non dichiara GFXTYPE_STARS. Qui si': le stelle sono singoli PIXEL
// presi dai primi 0x2000 byte della grafica (la "stars ROM" e' un ROM_COPY
// della gfx), fatti scorrere dai registri CPS-A 0x18-0x1e e con il colore che
// cambia ogni 16 quadri (il lampeggio).
// ⚠️ Le due sorgenti leggono byte DIVERSI dello stesso gruppo di 8: la prima
// l'offset +4, la seconda l'offset +0. Facile scambiarle e non accorgersene.
// La stars ROM e' la grafica GREZZA, che dopo l'espansione non c'e' piu' in
// quella forma: i primi 0x2000 byte vengono tenuti da parte al caricamento.
static const uint8_t *st_stars_rom = nullptr;

static void st_draw_stars(void)
{
    const uint16_t ctrl = cps_b[CPSB_LAYERCTRL];
    if (!(ctrl & CPSB_STARS_MASK)) return;
    if (!st_stars_rom) return;

    const int cnt16 = (int)((frame_no / 16) % 16);
    const int cnt15 = (int)((frame_no / 16) % 15);

    for (int pass = 0; pass < 2; pass++) {
        // pass 0 = "stars 1" (byte +4, registri 0x18/0x1a, palette 0xa00)
        // pass 1 = "stars 2" (byte +0, registri 0x1c/0x1e, palette 0x800)
        const int bofs  = pass ? 0 : 4;
        const int scrx  = cps_a[pass ? CPSA_STARS1X : CPSA_STARS2X];
        const int scry  = cps_a[pass ? CPSA_STARS1Y : CPSA_STARS2Y];
        const int pbase = pass ? 0x800 : 0xa00;
        for (int offs = 0; offs < STARS_ROM_SZ / 2; offs++) {
            int col = st_stars_rom[8 * offs + bofs];
            if ((col & 0x1f) == 0x0f) continue;
            int sx = ((offs / 256) * 32 - scrx + (col & 0x1f)) & 0x1ff;
            int sy = (offs % 256 - scry) & 0xff;
            sx -= ST_XORG; sy -= ST_YORG;
            if ((unsigned)sx >= ST_W || (unsigned)sy >= ST_H) continue;
            const int cnt = (col & 0x80) ? cnt15 : cnt16;
            col = ((col & 0xe0) >> 1) + cnt;
            fb[(size_t)sy * ST_W + sx] = pal565[pbase + col];
        }
    }
}

// Barra verde del volume (COIN tenuto = modalita' volume, vedi input_bt).
// ⚠️ NON DEVE LAMPEGGIARE, ed e' garantito dal punto in cui si disegna: va
// dentro `fb`, alla risoluzione nativa, come ULTIMA cosa del frame.
static void st_draw_vol_bar(void)
{
    if (!bt_vol_mode()) return;
    const int BW = 240, BH = 9, BX = (ST_W - BW) / 2, BY = 4;   // coord native
    const int vfill = BW * bt_vol_pct() / 100;
    for (int y = 0; y < BH; y++) {
        uint16_t *row = fb + (size_t)(BY + y) * ST_W + BX;
        for (int x = 0; x < BW; x++) {
            const bool border = (y < 1 || y >= BH - 1 || x < 1 || x >= BW - 1);
            row[x] = border ? 0xFFFF : (x < vfill ? 0x07E0 : 0x2104);
        }
    }
}

static void st_render(void)
{
    st_build_palette();

    // Sfondo: i giochi CPS-1 usano la pen 0xbff come colore di fondo.
    {
        const uint16_t bg = pal565[0xbff];
        uint32_t *p = (uint32_t *)fb;
        const uint32_t v2 = ((uint32_t)bg << 16) | bg;
        for (size_t i = 0; i < (size_t)ST_W * ST_H / 2; i++) p[i] = v2;
    }

    // Le stelle stanno SOTTO tutto (screen_update_cps1 le disegna subito dopo
    // il riempimento di fondo e prima dei layer).
    st_draw_stars();

    // ordine e abilitazione dei layer dal registro di controllo del CPS-B.
    // Le priorita' fini (maschere 0x28-0x2e) NON sono implementate: come su
    // ghouls e Black Tiger, gli sprite restano sopra i tile.
    const uint16_t ctrl = cps_b[CPSB_LAYERCTRL];
    const int order[4] = { (ctrl >> 6) & 3, (ctrl >> 8) & 3, (ctrl >> 10) & 3, (ctrl >> 12) & 3 };
    for (int i = 0; i < 4; i++) {
        const int l = order[i];
        if (l == 0) st_draw_sprites();
        else if (l == 1 && (ctrl & 0x02)) st_draw_layer(1);
        else if (l == 2 && (ctrl & 0x04)) st_draw_layer(2);
        else if (l == 3 && (ctrl & 0x08)) st_draw_layer(3);
    }

    st_draw_vol_bar();      // sopra a tutto, ultima cosa dentro fb
}

// ============================================================ OKI MSM6295
// ⭐ Chip che ghouls NON aveva. Trascritto da MAME (okim6295.cpp +
// okiadpcm.cpp), non reinventato:
//   - 4 voci ADPCM indipendenti, ognuna con il suo puntatore e il suo volume;
//   - il comando arriva in DUE scritture: prima il numero del campione (bit 7
//     alto), poi la maschera delle voci nel nibble alto e il volume nel basso;
//   - una scrittura col bit 7 basso e nessun comando in sospeso e' uno STOP,
//     e li' la maschera delle voci sta nei bit 3-6 (non 4-7: e' diverso, ed e'
//     esattamente il punto in cui si sbaglia scrivendolo a memoria);
//   - l'indirizzo del campione sta in una tabella di 8 byte in testa alla ROM:
//     3 byte di inizio, 3 di fine.
// Il passo dell'ADPCM e' `floor(16 * 1.1^step)`: qui e' una TABELLA COSTANTE
// invece del calcolo in virgola mobile, perche' l'ESP32-P4 non ha il double in
// hardware e questi 49 numeri non cambiano mai.
static const int16_t OKI_STEPVAL[49] = {
      16,   17,   19,   21,   23,   25,   28,   31,   34,   37,   41,   45,
      50,   55,   60,   66,   73,   80,   88,   97,  107,  118,  130,  143,
     157,  173,  190,  209,  230,  253,  279,  307,  337,  371,  408,  449,
     494,  544,  598,  658,  724,  796,  876,  963, 1060, 1166, 1282, 1411,
    1552
};
static const int8_t OKI_INDEX_SHIFT[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };
// volume_table di okim6295.cpp: 0 dB, -3.2, -6, -9.2, -12, -14.5, -18, -20.5,
// -24 dB, poi silenzio.
static const uint8_t OKI_VOL[16] = {
    0x20, 0x16, 0x10, 0x0b, 0x08, 0x06, 0x04, 0x03,
    0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

struct OkiVoice {
    bool     playing;
    uint32_t base, sample, count;
    int      signalv, step, volume;
};
static OkiVoice oki_v[4];
static int      oki_command = -1;
static uint32_t oki_acc = 0;             // 16.16: passo del chip verso i 32 kHz
static uint32_t oki_step_fp = 0;         // (rate OKI << 16) / 32000
static int32_t  oki_last = 0;            // ultimo campione generato (tenuta)

// clock dell'OKI: 16 MHz / 4 / 4 = 1 MHz. Il divisore lo sceglie il pin 7, che
// il Z80 puo' cambiare scrivendo a $F006 (cps1_oki_pin7_w).
#define OKI_CLOCK   1000000
static int oki_pin7 = 1;                 // 1 = alto -> /132 (7576 Hz)

static void oki_set_rate(void)
{
    const uint32_t rate = OKI_CLOCK / (oki_pin7 ? 132 : 165);
    oki_step_fp = (uint32_t)(((uint64_t)rate << 16) / AUD_RATE);
}

static void oki_reset(void)
{
    memset(oki_v, 0, sizeof(oki_v));
    oki_command = -1;
    oki_acc = 0; oki_last = 0;
    oki_pin7 = 1;
    oki_set_rate();
}

static inline int oki_rom_byte(uint32_t a) { return oki_rom ? oki_rom[a & (OKI_ROM_SIZE - 1)] : 0; }

static void oki_write(uint8_t data)
{
    if (oki_command != -1) {
        int voicemask = data >> 4;
        for (int v = 0; v < 4; v++, voicemask >>= 1) {
            if (!(voicemask & 1)) continue;
            OkiVoice &vo = oki_v[v];
            if (vo.playing) continue;               // fixes Got-cha/Steel Force (MAME)
            const uint32_t b = (uint32_t)oki_command * 8;
            uint32_t start = ((uint32_t)oki_rom_byte(b + 0) << 16) |
                             ((uint32_t)oki_rom_byte(b + 1) << 8)  |
                              (uint32_t)oki_rom_byte(b + 2);
            uint32_t stop  = ((uint32_t)oki_rom_byte(b + 3) << 16) |
                             ((uint32_t)oki_rom_byte(b + 4) << 8)  |
                              (uint32_t)oki_rom_byte(b + 5);
            start &= 0x3ffff; stop &= 0x3ffff;
            if (start < stop) {
                vo.playing = true;
                vo.base = start; vo.sample = 0;
                vo.count = 2 * (stop - start + 1);
                vo.signalv = -2; vo.step = 0;       // oki_adpcm_state::reset()
                vo.volume = OKI_VOL[data & 0x0f];
            }
        }
        oki_command = -1;
    } else if (data & 0x80) {
        oki_command = data & 0x7f;
    } else {
        // STOP: qui la maschera delle voci parte dal bit 3, non dal 4.
        int voicemask = data >> 3;
        for (int v = 0; v < 4; v++, voicemask >>= 1)
            if (voicemask & 1) oki_v[v].playing = false;
    }
}

static uint8_t oki_read(void)
{
    // okim6295_device::read(): si parte da 0xF0 (i bit 4-7 sono SEMPRE a 1 —
    // c'e' un gioco, naname, che se li aspetta) e si accende il bit 0..3 della
    // voce che sta suonando. ⚠️ Qui la numerazione dei bit e' quella naturale,
    // mentre nel comando di STOP le voci stanno nei bit 3-6: sono due schemi
    // diversi nello stesso chip, ed e' il posto dove si sbaglia a memoria.
    uint8_t r = 0xf0;
    for (int v = 0; v < 4; v++) if (oki_v[v].playing) r |= (uint8_t)(1 << v);
    return r;
}

// un passo del chip (una nibble per voce), somma delle 4 voci
static int32_t oki_clock_once(void)
{
    int32_t out = 0;
    for (int v = 0; v < 4; v++) {
        OkiVoice &vo = oki_v[v];
        if (!vo.playing) continue;
        const int nib = (oki_rom_byte(vo.base + vo.sample / 2) >>
                         (((vo.sample & 1) << 2) ^ 4)) & 0x0f;
        // ⭐ oki_adpcm_state::clock(), scritta per esteso invece che con la
        // tabella diff_lookup di MAME: il valore e' identico bit per bit.
        //   delta = stepval/8 + (b2 ? stepval/4 : 0) + (b1 ? stepval/2 : 0) +
        //           (b0 ? stepval : 0), col segno del bit 3.
        {
            const int sv = OKI_STEPVAL[vo.step];
            int delta = sv / 8;
            if (nib & 1) delta += sv / 4;
            if (nib & 2) delta += sv / 2;
            if (nib & 4) delta += sv;
            vo.signalv += (nib & 8) ? -delta : delta;
        }
        if (vo.signalv >  2047) vo.signalv =  2047;
        if (vo.signalv < -2048) vo.signalv = -2048;
        vo.step += OKI_INDEX_SHIFT[nib & 7];
        if (vo.step > 48) vo.step = 48;
        if (vo.step < 0)  vo.step = 0;
        // segnale -2048..2047, volume 2..32 -> il prodotto/2 sta in -32768..32767
        out += vo.signalv * vo.volume / 2;
        if (++vo.sample >= vo.count) vo.playing = false;
    }
    return out;
}

// Genera n campioni a 32 kHz partendo dai 7576 Hz del chip: si avanza col
// passo in virgola fissa e fra un passo e l'altro si TIENE l'ultimo valore.
// (Il chip vero esce comunque da un filtro passa-basso sulla scheda.)
static void oki_update(int32_t *dst, int n)
{
    for (int i = 0; i < n; i++) {
        oki_acc += oki_step_fp;
        while (oki_acc >= 0x10000) { oki_acc -= 0x10000; oki_last = oki_clock_once(); }
        dst[i] = oki_last;
    }
}

// ============================================================ audio: Z80
// Mappa del Z80 sonoro (sub_map di cps1.cpp):
//   0000-7fff ROM fissa          8000-bfff ROM bancata ($F004 bit0)
//   d000-d7ff RAM                f000/f001 YM2151 (indirizzo/dato; f001 in
//                                lettura = STATO)
//   f002 OKI6295 (dato/stato)    f004 banco    f006 pin 7 dell'OKI
//   f008 soundlatch              f00a soundlatch 2
static uint8_t st_snd_rd(uint16_t a)
{
    if (a < 0x8000)  return snd_rom[a];
    if (a < 0xc000)  return snd_rom[0x10000 + snd_bank * 0x4000 + (a - 0x8000)];
    if (a >= 0xd000 && a < 0xd800) return sndram[a - 0xd000];
    if (a == 0xf001) return (uint8_t)ym2151_read_status(ym);
    if (a == 0xf002) return oki_read();
    if (a == 0xf008) return soundlatch;
    if (a == 0xf00a) return soundlatch2;
    return 0xff;
}

static void st_snd_wr(uint16_t a, uint8_t v)
{
    if (a >= 0xd000 && a < 0xd800) { sndram[a - 0xd000] = v; return; }
    if (a == 0xf000) { ym_addr = v; return; }
    if (a == 0xf001) { ym2151_write_reg(ym, ym_addr, v); return; }
    if (a == 0xf002) { oki_write(v); return; }
    if (a == 0xf004) { snd_bank = v & 1; return; }
    if (a == 0xf006) { oki_pin7 = (v & 1) ? 1 : 0; oki_set_rate(); return; }
}

static uint8_t st_snd_in(uint16_t p)          { (void)p; return 0xff; }
static void    st_snd_out(uint16_t p, uint8_t v) { (void)p; (void)v; }

static const Z80Bus st_snd_bus = { st_snd_rd, st_snd_wr, st_snd_in, st_snd_out, st_snd_rd };

static int32_t *oki_buf = nullptr;

static void st_audio_init(void)
{
    ym_l    = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_INTERNAL);
    ym_r    = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_INTERNAL);
    oki_buf = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_INTERNAL);
    aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!ym_l || !ym_r || !oki_buf || !aud_out) return;

    ym = ym2151_init(YM_CLOCK, AUD_RATE);
    if (!ym) return;
    ym2151_reset_chip(ym);
    oki_reset();

    z80_bus_set(&st_snd_bus);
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
// chip e della CPU sonora.
static void st_audio_task(void *arg)
{
    (void)arg;
    uint32_t acc = 0;
    for (;;) {
        // 1) il Z80 sonoro avanza del tempo del blocco, a fette di 8 campioni,
        //    iniettando l'IRQ del timer del YM2151. A LIVELLO, non a fronte.
        for (int s = 0; s < AUD_CHUNK; s += 8) {
            acc += Z80_CYC_PER_SAMPLE_FP * 8;
            const int cyc = (int)(acc >> 16);
            acc &= 0xffff;
            ExecZ80(&sndcpu, cyc);
            if ((ym2151_read_status(ym) & 0x03) && (sndcpu.IFF & IFF_1))
                IntZ80(&sndcpu, INT_RST38);
        }

        // 2) i due chip generano il blocco
        SAMP *bufs[2] = { (SAMP *)ym_l, (SAMP *)ym_r };
        ym2151_update_one(ym, bufs, AUD_CHUNK);
        oki_update(oki_buf, AUD_CHUNK);

        // 3) mix stereo -> I2S. La write blocca: e' il nostro orologio.
        //    L'OKI e' MONO e va su tutti e due i canali, come sulla scheda
        //    (MAME: add_route(ALL_OUTPUTS, "mono", 0.30)).
        for (int i = 0; i < AUD_CHUNK; i++) {
            const int o = oki_buf[i] * OKI_GAIN_NUM / OKI_GAIN_DEN;
            int l = ym_l[i] * AUD_GAIN_NUM / AUD_GAIN_DEN + o;
            int r = ym_r[i] * AUD_GAIN_NUM / AUD_GAIN_DEN + o;
            if (l >  32767) l =  32767; if (l < -32768) l = -32768;
            if (r >  32767) r =  32767; if (r < -32768) r = -32768;
            aud_out[i * 2]     = (int16_t)l;
            aud_out[i * 2 + 1] = (int16_t)r;
        }
        audio_pce_write(aud_out, AUD_CHUNK);
#if ST_PROF
        st_aud_blocchi++;
#endif
    }
}

// ============================================================ scala + blit
static void st_scale(void)
{
#if ST_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};
        op.in.buffer          = fb;
        op.in.pic_w           = ST_W; op.in.pic_h   = ST_H;
        op.in.block_w         = ST_W; op.in.block_h = ST_H;
        op.in.block_offset_x  = 0;    op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? ST_OX : 0;
        op.out.block_offset_y = direct ? ST_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = PPA_SRM_ROTATION_ANGLE_0;
        op.scale_x            = (float)GW / (float)ST_W;   // 2.0625 = 33/16
        op.scale_y            = (float)GH / (float)ST_H;   // 2.625  = 42/16
        op.mode               = ppa_async ? PPA_TRANS_MODE_NON_BLOCKING
                                          : PPA_TRANS_MODE_BLOCKING;
        op.user_data          = ppa_fatto;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) {
            ppa_direct   = direct;
            ppa_in_corso = ppa_async;   // il quadro dopo dovra' aspettarlo
            return;
        }
        ppa_ok = false;
    }
#endif
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)ST_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)ST_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)y * ystep) >> 16) * ST_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void st_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(ST_OX, ST_OY, ST_OX + GW, ST_OY + GH, gamebuf);
}

// ============================================================ testo/errori
static void st_text_direct(int x, int y, const char *s, uint16_t fg, int SC)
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

#if ST_PROF
// ⭐⭐ COSA MOSTRA, e perche' proprio questi numeri (nove righe, banda SINISTRA):
//   FPS  quadri completati nell'ultimo secondo.
//        ⛔ **Da solo non dice niente**: il ciclo e' a passo FISSO (aspetta fino
//        a FRAME_US), quindi finche' si sta in pari segna 59,6 comunque — sia
//        che avanzi il 40% del tempo sia che ne avanzi l'1%. Dice QUANDO si e'
//        rotto, mai quanto margine resta ([[feedback_fps_a_passo_fisso_sono_ciechi]]).
//   CAR  il CARICO: lavoro medio per quadro in % dei 16,8 ms. **E' il numero che
//        risponde a «si deve ottimizzare?»**: 60 largo, 95 al limite, >100 si
//        perdono quadri. Se qui esce 60, STRIDER non va ottimizzato affatto e
//        le due cure candidate si buttano.
//   PIC  il PICCO di un quadro nell'ultimo secondo. La media NASCONDE il picco
//        ([[feedback_misurare_anche_cosa_non_cerchi]]).
//   CPU  il 68000 (`st_run_frame`)  -> se alto, la leva e' l'IDLE-SKIP
//   REN  il disegno in `fb` (`st_render`) -> se alto, buffer caldi in interna
//   SCA  scala del PPA + blit       -> se alto, la leva e' il PPA NON BLOCCANTE
//   AUD  blocchi audio/s, attesi **AUD_RATE/AUD_CHUNK = 500**.
//   MEM  dove sta `fb` (I = RAM interna, E = PSRAM) · LIB interna libera.
// ⛔ IL CONTO DEVE CHIUDERE: CPU+REN+SCA deve fare CAR x FRAME_US. Se non torna,
// il numero che si sta guardando puo' essere lo STRUMENTO e non il paziente
// ([[feedback_ottimizzare_contando_accessi]] caso 7).
//
// ⚠️ NIENTE `%f`: su questa build la stringa esce VUOTA e l'overlay non
// comparirebbe affatto ([[esp32_arduino_no_float_printf]]). I decimi a mano.
// ⚠️ Ogni riga e' lunga ESATTAMENTE 7 caratteri: `st_text_direct` disegna un
// rettangolo largo quanto la stringa, e una riga piu' corta della precedente
// lascerebbe in fondo i caratteri di prima.
//
// DOVE: nella BANDA NERA di SINISTRA (fx 0..115, perche' ST_OX = 116), **mai
// dentro `fb`** — li' passerebbe dal PPA insieme al gioco e finirebbe misurato
// in pixel di GIOCO invece che di SCHERMO ([[feedback_barra_volume_player_autonomi]]).
// Si puo' scrivere li' perche' il PPA riscrive SOLO il rettangolo del gioco.
// Il conto: PF_X 2 + 7 caratteri x 8 x SC2 = 114 <= 115. Ci sta per 1 pixel.
#define PF_SC  2
#define PF_X   2                 // 2 + 7*16 = 114 <= ST_OX-1 = 115
#define PF_Y   40
#define PF_DY  26
#define PF_N   9

static uint32_t pf_cpu = 0, pf_ren = 0, pf_sca = 0;
static uint32_t pf_picco = 0, pf_quadri = 0, pf_aud0 = 0;
static int64_t  pf_t0 = 0;
static char     pf_riga[PF_N][12];
static uint16_t pf_col[PF_N];
static bool     pf_da_disegnare = false;

static void st_perf_tick(uint32_t us_cpu, uint32_t us_ren, uint32_t us_sca)
{
    const uint32_t us_tot = us_cpu + us_ren + us_sca;
    pf_cpu += us_cpu; pf_ren += us_ren; pf_sca += us_sca;
    if (us_tot > pf_picco) pf_picco = us_tot;
    pf_quadri++;

    const int64_t ora = esp_timer_get_time();
    if (pf_t0 == 0) { pf_t0 = ora; pf_aud0 = st_aud_blocchi; return; }
    const int64_t dt = ora - pf_t0;
    if (dt < 1000000) return;                     // una volta al secondo

    const uint32_t n     = pf_quadri ? pf_quadri : 1;
    const uint32_t fps10 = (uint32_t)((uint64_t)pf_quadri * 10000000ULL / (uint64_t)dt);
    const uint32_t med   = (pf_cpu + pf_ren + pf_sca) / n;
    uint32_t car = (uint32_t)((uint64_t)med * 100ULL / (uint64_t)FRAME_US);
    uint32_t aud = (uint32_t)((uint64_t)(st_aud_blocchi - pf_aud0) * 1000000ULL / (uint64_t)dt);
    uint32_t c10 = pf_cpu / n / 100, r10 = pf_ren / n / 100, s10 = pf_sca / n / 100;
    uint32_t p10 = pf_picco / 100;
    if (car > 999) car = 999;
    if (aud > 9999) aud = 9999;
    if (c10 > 999) c10 = 999;  if (r10 > 999) r10 = 999;
    if (s10 > 999) s10 = 999;  if (p10 > 999) p10 = 999;

    pf_cpu = pf_ren = pf_sca = 0; pf_picco = 0; pf_quadri = 0;
    pf_t0  = ora; pf_aud0 = st_aud_blocchi;

    // ⭐ verde con margine, giallo sopra l'85%, rosso quando si perdono quadri:
    // il colore si legge da lontano, il numero no.
    const uint16_t c = (car >= 100) ? 0xF800 : (car >= 85 ? 0xFFE0 : 0x07E0);
    char n0[12], n1[12], n2[12], n3[12], n4[12], n5[12], n6[12], n7[12], n8[12];
    snprintf(n0, sizeof n0, "FPS%2lu.%lu", (unsigned long)(fps10 / 10), (unsigned long)(fps10 % 10));
    snprintf(n1, sizeof n1, "CAR%3lu%%",   (unsigned long)car);
    snprintf(n2, sizeof n2, "PIC%2lu.%lu", (unsigned long)(p10 / 10), (unsigned long)(p10 % 10));
    snprintf(n3, sizeof n3, "CPU%2lu.%lu", (unsigned long)(c10 / 10), (unsigned long)(c10 % 10));
    snprintf(n4, sizeof n4, "REN%2lu.%lu", (unsigned long)(r10 / 10), (unsigned long)(r10 % 10));
    snprintf(n5, sizeof n5, "SCA%2lu.%lu", (unsigned long)(s10 / 10), (unsigned long)(s10 % 10));
    snprintf(n6, sizeof n6, "AUD%4lu",     (unsigned long)aud);
    snprintf(n7, sizeof n7, "MEM  %c ",    fb_internal ? 'I' : 'E');
    snprintf(n8, sizeof n8, "LIB%3luK",    (unsigned long)(st_lib_kb > 999 ? 999 : st_lib_kb));

    const char *nuove[PF_N] = { n0, n1, n2, n3, n4, n5, n6, n7, n8 };
    const uint16_t colori[PF_N] = { c, c, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF,
                                    0x07FF, 0xFFE0, 0xFFE0 };
    // ⭐ Si aggiorna SOLO cio' che e' cambiato: il PPA non tocca la banda, che
    // quindi resta com'era fra un quadro e l'altro. Costo a regime: quasi zero.
    for (int i = 0; i < PF_N; i++) {
        if (!strcmp(nuove[i], pf_riga[i]) && pf_col[i] == colori[i]) continue;
        strncpy(pf_riga[i], nuove[i], sizeof pf_riga[i] - 1);
        pf_col[i] = colori[i];
        pf_da_disegnare = true;
    }
    // ⛔⛔ QUI SI MISURA E BASTA. Disegnare adesso vorrebbe dire toccare la banda
    // del pannello mentre il PPA — che ora e' NON BLOCCANTE — sta ancora
    // scrivendo il rettangolo del gioco, e le sincronizzazioni della cache
    // lavorano su righe INTERE, che lo attraversano. Il disegno lo fa
    // st_perf_disegna(), chiamata dal ciclo DOPO st_ppa_attendi().
}

// Disegna l'overlay se c'e' qualcosa di nuovo. Da chiamare quando il pannello
// non e' in uso dal PPA (vedi st_ppa_attendi).
static void st_perf_disegna(void)
{
    if (!pf_da_disegnare) return;
    pf_da_disegnare = false;
    for (int i = 0; i < PF_N; i++)
        if (pf_riga[i][0])
            st_text_direct(PF_X, PF_Y + i * PF_DY, pf_riga[i], pf_col[i], PF_SC);
}
#endif  // ST_PROF

static void st_fatal(const char *msg)
{
    lcd.clear_fb_black();
    st_text_direct(60, 200, TR("STRIDER - ERRORE", "STRIDER - ERROR"), 0xF800, 4);
    st_text_direct(60, 280, msg, 0xFFFF, 2);
    st_text_direct(60, 340, TR("Lanciare romconv_strider.py e copiare", "Run romconv_strider.py and copy"), 0x8C51, 2);
    st_text_direct(60, 370, TR("la cartella strider in /strider/ sulla SD.", "the strider folder to /strider/ on the SD."), 0x8C51, 2);
    st_text_direct(60, 430, TR("FIRE = torna al menu", "FIRE = back to menu"), 0xFFE0, 2);
    uint8_t prev = bt_get_buttons();
    for (;;) {
        const uint8_t b = bt_get_buttons(), e = b & ~prev; prev = b;
        if (e & (B_FIRE | B_START)) break;
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    esp_restart();
}

// ============================================================ caricamento
static uint8_t *stars_keep = nullptr;    // copia dei primi 0x2000 byte di gfx

static bool st_load(char *err, size_t errlen)
{
    if (!sd_mount_ready()) { snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED")); return false; }

    prg = (uint8_t *)heap_caps_malloc(PRG_SIZE, MALLOC_CAP_SPIRAM);
    if (!prg) { snprintf(err, errlen, TR("PSRAM ESAURITA (code)", "PSRAM FULL (code)")); return false; }
    memset(prg, 0xff, PRG_SIZE);
    if (sd_read_exact("/sdcard/strider/code.bin", prg, PRG_SIZE) != PRG_SIZE) {
        snprintf(err, errlen, TR("MANCA/ERRATO /strider/code.bin", "MISSING/BAD /strider/code.bin")); return false;
    }

    uint8_t *raw = (uint8_t *)heap_caps_malloc(GFXROM_SIZE, MALLOC_CAP_SPIRAM);
    if (!raw) { snprintf(err, errlen, TR("PSRAM ESAURITA (gfx grezza)", "PSRAM FULL (raw gfx)")); return false; }
    if (sd_read_exact("/sdcard/strider/gfx.bin", raw, GFXROM_SIZE) != GFXROM_SIZE) {
        heap_caps_free(raw);
        snprintf(err, errlen, TR("MANCA/ERRATO /strider/gfx.bin", "MISSING/BAD /strider/gfx.bin")); return false;
    }
    // ⭐ La "stars ROM" del driver e' un ROM_COPY dei primi byte della GREZZA:
    // dopo l'espansione quei byte non esistono piu' in quella forma, quindi si
    // tengono da parte adesso. Sono 8 KB.
    stars_keep = (uint8_t *)heap_caps_malloc(STARS_ROM_SZ, MALLOC_CAP_INTERNAL);
    if (!stars_keep) stars_keep = (uint8_t *)heap_caps_malloc(STARS_ROM_SZ, MALLOC_CAP_SPIRAM);
    if (stars_keep) { memcpy(stars_keep, raw, STARS_ROM_SZ); st_stars_rom = stars_keep; }

    gfxpx = (uint8_t *)heap_caps_malloc(GFXPX_SIZE, MALLOC_CAP_SPIRAM);
    rowblank = (uint8_t *)heap_caps_malloc(GFXROWS / 8, MALLOC_CAP_SPIRAM);
    if (!gfxpx || !rowblank) {
        heap_caps_free(raw);
        snprintf(err, errlen, TR("PSRAM ESAURITA (gfx espansa)", "PSRAM FULL (expanded gfx)")); return false;
    }
    st_expand_gfx(raw);
    heap_caps_free(raw);          // i 4 MB grezzi non servono piu'

    snd_rom = (uint8_t *)heap_caps_calloc(1, SND_ROM_SIZE, MALLOC_CAP_SPIRAM);
    if (!snd_rom) { snprintf(err, errlen, TR("PSRAM ESAURITA (snd)", "PSRAM FULL (snd)")); return false; }
    if (sd_read_exact("/sdcard/strider/snd.bin", snd_rom, SND_ROM_SIZE) != SND_ROM_SIZE) {
        snprintf(err, errlen, TR("MANCA/ERRATO /strider/snd.bin", "MISSING/BAD /strider/snd.bin")); return false;
    }

    oki_rom = (uint8_t *)heap_caps_calloc(1, OKI_ROM_SIZE, MALLOC_CAP_SPIRAM);
    if (!oki_rom) { snprintf(err, errlen, TR("PSRAM ESAURITA (oki)", "PSRAM FULL (oki)")); return false; }
    if (sd_read_exact("/sdcard/strider/oki.bin", oki_rom, OKI_ROM_SIZE) != OKI_ROM_SIZE) {
        snprintf(err, errlen, TR("MANCA/ERRATO /strider/oki.bin", "MISSING/BAD /strider/oki.bin")); return false;
    }
    return true;
}

static bool st_alloc(char *err, size_t errlen)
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

    // tabelle di Musashi in PSRAM (576 KB: non stanno nella DRAM interna)
    if (!m68k_jump) m68k_jump = heap_caps_calloc(1, M68K_JUMP_SIZE, MALLOC_CAP_SPIRAM);
    if (!m68k_cyc)  m68k_cyc  = heap_caps_calloc(1, M68K_CYC_SIZE,  MALLOC_CAP_SPIRAM);
    if (!m68k_jump || !m68k_cyc) { snprintf(err, errlen, TR("PSRAM ESAURITA (tabelle 68000)", "PSRAM FULL (68000 tables)")); return false; }
    return true;
}

// ============================================================ input
static void st_read_inputs(void)
{
    const uint8_t b = bt_get_buttons();
    uint8_t i0 = 0xFF, i1 = 0xFF;
    // IN1 (cps1_3b): b0 DESTRA, b1 SINISTRA, b2 GIU', b3 SU,
    //                b4 BUTTON1, b5 BUTTON2, b6 BUTTON3
    // Su Strider BUTTON1 = colpo di spada, BUTTON2 = salto. Il terzo pulsante
    // esiste nella porta ma il gioco non lo usa: il mobile ha due tasti.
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
static void st_run_frame(void)
{
    m68k_set_irq(2);                    // vblank -> IPL1 = IRQ2
    m68k_execute(CYC_FRAME);
    st_latch_obj();      // tabella oggetti bufferizzata (nota sul big-endian)
    frame_no++;
}

// ============================================================ task
static void st_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };

    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)ST_W * ST_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();
    // scritta di caricamento unica per tutti i giochi ARCADE, centrata
    st_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                   TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    if (!st_alloc(err, sizeof(err))) st_fatal(err);
    if (!st_load(err, sizeof(err)))  st_fatal(err);

    st_init_bright();
    memset(cps_a, 0, sizeof(cps_a));
    memset(cps_b, 0, sizeof(cps_b));
    memset(mainram, 0, MAINRAM_SIZE);
    memset(gfxram, 0, GFXRAM_SIZE);
    pal_dirty = true;

#if ST_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    // ⚡ una trasferta in volo per volta: e' esattamente lo schema «avvia adesso,
    // aspetta all'inizio del quadro dopo».
    pc.max_pending_trans_num = 1;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    // ⚠️ L'asincrono si accende SOLO se semaforo e callback ci sono davvero: se
    // qualcosa non si ottiene si resta bloccanti come prima — piu' lento, ma
    // corretto. Un ripiego silenzioso che lascia `ppa_in_corso` alzato senza
    // nessuno che dia il semaforo bloccherebbe il gioco 100 ms per quadro.
    if (ppa_ok) {
        ppa_fatto = xSemaphoreCreateBinary();
        if (ppa_fatto) {
            ppa_event_callbacks_t cbs = {};
            cbs.on_trans_done = st_ppa_done;
            ppa_async = (ppa_client_register_event_callbacks(ppa, &cbs) == ESP_OK);
        }
    }
    panel_fb = lcd.get_frame_buffer();
#endif

    // ⚠️ m68k_set_tables() PRIMA di m68k_init(): e' init che costruisce la
    // tabella dei salti, e senza puntatori validi scriverebbe a indirizzo 0.
    m68k_bus_set(&ST_BUS);          // le callback globali stanno in m68k_bus.cpp
    m68k_set_tables(m68k_jump, m68k_cyc);
    m68k_init();
    m68k_set_cpu_type(M68K_CPU_TYPE_68000);
    m68k_pulse_reset();

    bt_input_begin();

    // ⛔⛔⛔ L'AUDIO SI SERVE **PRIMA** DEL FRAMEBUFFER (2026-08-13).
    // Su Ghouls — stesso hardware CPS-1, stesso framebuffer da 168 KB, stesso
    // ordine — questo difetto ha fatto sparire l'audio senza toccare una riga
    // del suo codice: e' bastato che gli altri giochi del binario crescessero
    // di qualche KB di variabili globali. Il framebuffer un ripiego in PSRAM ce
    // l'ha (si perde velocita'), le tabelle del YM2151 e i buffer DMA dell'I2S
    // NO — e chi non ha ripiego va servito per primo
    // ([[feedback_audio_muto_e_ram_interna]]).
    // ⚠️ La create resta DOPO st_load(): il task audio legge la ROM sonora e
    // `sndram`, farlo partire prima sarebbe rumore o un crash.
    st_audio_init();
    if (audio_ok) {
        // ⭐ esito CONTROLLATO: lo stack di un task non ha ripiego in PSRAM, e
        // una create fallita in silenzio accusa la cosa sbagliata
        // ([[feedback_stack_task_prenotato_per_primo]]).
        if (xTaskCreatePinnedToCore(st_audio_task, "st_audio", 8192,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            audio_ok = false;
    }
    if (!audio_ok) {
        char m[64];
        snprintf(m, sizeof m, TR("AUDIO KO - RAM INTERNA LIBERA %luK, MAX %luK", "AUDIO KO - FREE INTERNAL RAM %luK, MAX %luK"),
                 (unsigned long)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                 (unsigned long)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
        st_text_direct(40, LCD_V_RES / 2 + 80, m, 0xF800, 3);
        vTaskDelay(pdMS_TO_TICKS(4000));
    }

    // ---- E SOLO ORA IL FRAMEBUFFER, con quello che resta ----------------
    // Guardia a 48 KB (era 80) come ghouls/raiden: tutto cio' che non ha un
    // ripiego e' gia' servito. Se non entra si finisce in PSRAM e si perde
    // velocita', non l'audio.
    const size_t free_int_kb = heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024;
    if (free_int_kb > fb_sz / 1024 + 48)
        fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    fb_internal = (fb != nullptr);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    if (!fb || !gamebuf) esp_restart();
    memset(fb, 0, fb_sz); memset(gamebuf, 0, gb_sz);
#if ST_PROF
    st_lib_kb = (uint32_t)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024);
#endif

    lcd.clear_fb_black();

    uint32_t frames = 0, fcount = 0, fps10 = 0;
    int64_t  t_fps = esp_timer_get_time();
    int64_t  start_held_since = 0;
    (void)fps10; (void)fb_internal;

    for (;;) {
        const int64_t t0 = esp_timer_get_time();

        st_read_inputs();
#if ST_PROF
        // ⚠️ I tempi si prendono QUI, PRIMA dell'attesa di pacing in fondo al
        // ciclo: dopo, il totale sarebbe sempre FRAME_US e non direbbe niente
        // ([[feedback_fps_a_passo_fisso_sono_ciechi]] punto 3).
        const int64_t p_a = esp_timer_get_time();
#endif
        st_run_frame();
#if ST_PROF
        const int64_t p_b = esp_timer_get_time();
#endif
        // ⚡⚡ QUI si aspetta il PPA avviato alla FINE del quadro precedente: ha
        // avuto tutto st_run_frame() per finire, quindi in pratica questa attesa
        // e' vicina a zero — ed e' esattamente il tempo che prima si buttava
        // fermi dentro st_scale().
        // ⚠️ Sta PRIMA di ogni scrittura su `fb` e sul pannello, non dopo: il
        // PPA sta LEGGENDO `fb`, e st_render() lo riscrive dalla prima riga.
        st_ppa_attendi();
#if ST_PROF
        // ora il pannello e' libero: si puo' scrivere nella banda nera
        st_perf_disegna();
        const int64_t p_pre = esp_timer_get_time();
#endif
        st_render();
#if ST_PROF
        const int64_t p_c = esp_timer_get_time();
#endif
        st_scale();             // ⚡ avvia il PPA e torna subito
        st_flush();             // no-op quando il PPA scrive sul pannello
#if ST_PROF
        const int64_t p_d = esp_timer_get_time();
        // ⭐ L'attesa del PPA finisce in SCA insieme all'avvio: cosi' **SCA
        // misura quanto il PPA costa DAVVERO al core**. Se la sovrapposizione
        // funziona deve crollare vicino a zero; se restasse alta vorrebbe dire
        // che il PPA e' piu' lento di un quadro di emulazione — e il numero lo
        // direbbe, invece di lasciarlo indovinare.
        st_perf_tick((uint32_t)(p_b - p_a),
                     (uint32_t)(p_c - p_pre),
                     (uint32_t)((p_d - p_c) + (p_pre - p_b)));
#endif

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

void strider_start(void)
{
    // stack generoso come gli altri emulatori (il core YM2151 e i renderer
    // sforano i 4 KB classici)
    xTaskCreatePinnedToCore(st_task, "strider", 16384, nullptr, 5, nullptr, 1);
}

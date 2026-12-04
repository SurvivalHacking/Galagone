// ============================================================================
// blktiger.cpp — Black Tiger (Capcom 1987) su CABINATONE. FASE 2: MISURA.
//
// SCOPO: rispondere con NUMERI MISURATI alla domanda "ci sta nei 16.7ms?".
// Fa girare l'hardware vero (2x Z80 + mappa memoria + banking + video) e mostra
// a schermo quanto costa ogni pezzo. NON emula ancora i 2x YM2203: quello e'
// l'unico costo grosso che manca e va sommato a mano (vedi overlay).
//
// Hardware (da src/mame/capcom/blktiger.cpp, MAME master — tutto verificato):
//   main  Z80 @ 24MHz/4 = 6.000000 MHz, IRQ0 su vblank (IM1 -> RST38)
//   sound Z80 @ 3.579545 MHz, IRQ dal timer di ym1 (NON emulato in fase 2)
//   video 256x224, 59.6373 Hz, ROT0 (orizzontale)
//   palette 1024 colori in RAM, formato xBRG_444 (NON PROM)
//
// PROTEZIONE: il set parent ha un i8751 (bd.6k). NON lo emuliamo: si usa la
// hack storica di MAME (src/drivers/blktiger.c 0.106), che ha fatto girare il
// gioco per ~10 anni: IN A,(0x07) restituisce il registro D del Z80, OUT = NOP.
//
// ROM/grafica: NON compilate nel firmware. Stanno su SD in /blktiger/, prodotte
// offline da romconv_blktiger.py (grafica gia' deinterlacciata a 1 byte/pixel).
// ============================================================================
#include <Arduino.h>
#include "lingua.h"   // TR(): scritta di caricamento in italiano / inglese
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_cache.h"
// PPA = acceleratore hardware del P4 (scale/rotate/mirror). Presente in
// esp32p4-libs 3.3.8 (driver/ppa.h + libesp_driver_ppa.a): fa la scala 2x in
// hardware invece che con un ciclo sopra 229.000 pixel.
#if __has_include("driver/ppa.h")
  #include "driver/ppa.h"
  #define BT_HAS_PPA 1
#else
  #define BT_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "sd_rom.h"
#include "input_bt.h"
#include "font8x8.h"
#include "cpus/z80/Z80.h"
#include "z80_bus.h"
#include "audio_pce.h"
#include "blktiger.h"

// core FM di MAME (fm.c, versione vgmplay trimmata a solo YM2203, presa dal
// porting Arkanoid 2 dello SPINNERINO). fm.h e' C puro e NON ha guardie
// __cplusplus: senza extern "C" i simboli verrebbero cercati decorati.
extern "C" {
#include "fm.h"
}

extern jd9165_lcd lcd;

// bit gamepad (come chooser.cpp / input_bt.cpp)
#define B_LEFT 0x01
#define B_RIGHT 0x02
#define B_UP   0x04
#define B_DOWN 0x08
#define B_FIRE 0x10
#define B_START 0x20
#define B_COIN 0x40
#define B_EXTRA 0x80             // 2o pulsante (tasto B sui pad Xbox, via C6)

// ---------------------------------------------------------------- geometria
#define BT_W        256          // area visibile (set_raw: 384,0,256, 262,16,240)
#define BT_H        224

// ---- dimensione a schermo: PIU' GRANDE POSSIBILE a 4:3 ---------------------
// Black Tiger manda 256x224 a un monitor arcade 4:3: i pixel NON sono quadrati,
// e 4:3 e' l'aspetto ORIGINALE (lo stesso che mostra MAME).
//   784x588 = 4:3 esatto, e riempie il 98% dell'altezza dei 600 disponibili.
//   scale_x = 784/256 = 3.0625 = 49/16   scale_y = 588/224 = 2.625 = 42/16
// Entrambi multipli esatti di 1/16 = il passo del PPA: nessuna approssimazione.
#define GW          784
#define GH          588
// Immagine CENTRATA. (Avevo temuto che gli offset dovessero essere multipli di
// 16 per via dei macroblocchi del motore SRM: **falso**, verificato sul sorgente
// ESP-IDF v5.5 `ppa_srm.c` — l'allineamento a 2 e' richiesto solo per i formati
// YUV, per RGB565 nessun vincolo. Gli offset finiscono direttamente nei campi
// x/y del descrittore 2D-DMA, larghi 14 bit.)
#define BT_OX       ((LCD_H_RES - GW) / 2)   // 120
#define BT_OY       ((LCD_V_RES - GH) / 2)   // 6

// Pannello di misura: SPENTO (il gioco si prende tutto lo schermo). Rimettere a
// 1 quando servono i numeri — es. per misurare i 2x YM2203 in fase 4: il gioco
// si rimpicciolisce da solo per far posto alla banda.
#define BT_STATS    0
#if BT_STATS
  #define PBH       152
  #define PBY       (LCD_V_RES - PBH)
#endif

// OVERLAY PRESTAZIONI nella banda nera a sinistra del gioco (0..119): non copre
// l'immagine e non la rimpicciolisce, a differenza di BT_STATS. Una riga al
// secondo: FPS, carico contro FRAME_US, picco e ripartizione in ms, presi PRIMA
// dell'attesa di pacing. Lo stato sta sullo stack del task: globali +0.
// Si spegne rimettendo 0.
#define BT_PROF     0

// ⭐ PRIMA RIGA VISIBILE. MAME: set_raw(..., 262, **16**, 240) -> l'area visibile
// sono le righe **16..239** del quadro, non 0..223. Renderizzando da 0 si
// mostrano 16 righe che sull'originale stanno nell'overscan e se ne perdono 16
// in fondo: immagine slittata, roba che spunta sopra e taglio sotto, e il layer
// di testo sfalsato di 2 righe di tile. Vale per BG, sprite e testo.
#define BT_YOFF     16

// reset del Z80 sonoro via OUT 0x04 bit5: disattivato, vedi nota in bt_out()
#define BT_SND_RESET 0

// PACING. L'originale gira a 59.6373 Hz = 16767us per frame.
// BT_SPEED_PCT alza/abbassa la velocita' su richiesta: 100 = identico alla
// scheda vera, 110 = +10%. Alzarlo se lo si vuole ancora piu' reattivo.
// NB: la MUSICA non accelera — il suo tempo lo detta il timer del YM2203, che
// gira in tempo reale sul task audio (come sulla scheda vera, dove il chip
// sonoro e' indipendente dal video). Spingendo troppo, gioco e musica si
// scollano: 110 e' ancora naturale, oltre 125 si nota.
// ⭐ 100 dal 04/11: col 125 si compensava senza saperlo l'IRQ di vblank perso (vedi
// BT_IRQ_TENUTO). Ora ogni quadro e' un tick vero: 125 sarebbe il 25% oltre l'originale.
#define BT_SPEED_PCT 100
#define FRAME_US    (16767 * 100 / BT_SPEED_PCT)

// clock: 6 MHz e 3.579545 MHz su 59.6373 Hz
#define BT_FPS_N    596373       // Hz * 10000
#define MAIN_CYC_FRAME  100608   // 6000000 * 10000 / 596373
#define SND_CYC_FRAME    60021   // 3579545 * 10000 / 596373
#define NSLICE      64           // granularita' di interleave main<->sound

// ------------------------------------------------------------------- memoria
static uint8_t *rom_fixed  = nullptr;   // 0x0000-0x7fff        32K  PSRAM
static uint8_t *rom_bank   = nullptr;   // 16 banchi da 16K    256K  PSRAM
static uint8_t *rom_snd    = nullptr;   // Z80 sonoro           32K  PSRAM
static uint8_t *gfx_chars  = nullptr;   // 2048 x 8x8          128K  PSRAM
static uint8_t *gfx_tiles  = nullptr;   // 2048 x 16x16        512K  PSRAM
static uint8_t *gfx_sprites= nullptr;   // 2048 x 16x16        512K  PSRAM

// RAM emulata: piccola e caldissima -> INTERNA (28KB in tutto).
// ⭐ ALLOCATA a runtime in bt_alloc_ram(), NON statica: in questo binario
// convivono sei emulatori e un array statico occupa RAM INTERNA SEMPRE, anche
// quando gira un altro gioco. Erano 36KB che mancavano al PC Engine (i suoi
// fb8/strip sono MALLOC_CAP_INTERNAL senza fallback): l'alloc falliva e si
// vedeva schermo ciano + reboot. Ora se li prende Black Tiger quando parte.
// I call site NON cambiano: bgram[i] funziona identico su un puntatore.
// ⚠️ le dimensioni ora sono macro: su un puntatore sizeof() darebbe 4, quindi i
// memset di reset DEVONO usare queste, non sizeof().
#define BGRAM_SZ    0x4000
#define TXRAM_SZ    0x0800
#define PALRAM_SZ   0x0800
#define WORKRAM_SZ  0x1e00
#define SPRRAM_SZ   0x0200
#define SNDRAM_SZ   0x0800
#define PAL565_SZ   (1024 * 2)
#define CHARBLANK_SZ (2048 / 8)

static uint8_t *bgram   = nullptr;      // 4 banchi da 4K = tutta la tilemap
static uint8_t *txram   = nullptr;      // 0xd000-0xd7ff (codici + attributi)
static uint8_t *palram  = nullptr;      // 0xd800-0xdfff (basso + alto)
static uint8_t *workram = nullptr;      // 0xe000-0xfdff
static uint8_t *sprram  = nullptr;      // 0xfe00-0xffff (128 sprite x 4)
static uint8_t *sndram  = nullptr;      // sound Z80 0xc000-0xc7ff

// registri hardware
static int      bank_base    = 0;       // OUT 0x01 & 0x0f -> offset in rom_bank
static int      scroll_bank  = 0;       // OUT 0x0d -> finestra bgram (0..3)*0x1000
static uint16_t scrollx = 0, scrolly = 0;   // OUT 0x08/09, 0x0a/0b
static uint8_t  screen_layout = 0;      // OUT 0x0e: !=0 = 8x4, 0 = 4x8
static uint8_t  bgon = 1, objon = 1, chon = 1;
static uint8_t  soundlatch = 0;
static bool     snd_reset = false;      // OUT 0x04 bit5: Z80 sonoro in reset
// IRQ dal timer di ym1 -> Z80 sonoro. Dichiarato QUI e non nella sezione audio
// perche' bt_out() (piu' sopra) lo azzera quando rilascia il reset del chip.
static volatile bool snd_irq = false;

static uint8_t  dsw0 = 0xFF;            // 1C/1C, flip off, test off
static uint8_t  dsw1 = 0x6F;            // 3 vite, difficolta' 5 (normale), demo on, continue si, upright
static uint8_t  in0 = 0xFF, in1 = 0xFF, in2 = 0xFF;   // tutti active-low

static Z80 cpu[2];                      // 0 = main, 1 = sound
static volatile int current_cpu = 0;    // quale CPU sta chiamando le callback

// i due YM2203: dichiarati QUI perche' le callback memoria del Z80 sonoro
// (bt_rd/bt_wr, piu' sopra nel file) ci accedono prima della sezione audio
static void *ym[2] = { nullptr, nullptr };

// contatori di vitalita': se restano a zero il ROM non sta girando davvero
static uint32_t w_pal, w_spr, w_bg, w_tx;

// ---- diagnostica AUDIO (temporanea): distingue tre cause di "rumore continuo"
//  ymw = 0        -> il Z80 sonoro non scrive i chip (bloccato/latch/reset)
//  ymw>0, irq = 0 -> il timer non genera IRQ, la musica non avanza
//  us > 16767     -> non stiamo al passo: meno di 32000 campioni/s = underrun
//                    dell'I2S, che ripete il buffer -> rumore continuo
#define BT_SNDDIAG 0
static uint32_t d_ymw, d_irq;         // per secondo
static uint32_t c_ymw, c_irq;         // accumulatori

// ------------------------------------------------------------------- video
static uint16_t *fb      = nullptr;     // 256x224 RGB565 (render nativo)
static uint16_t *gamebuf = nullptr;     // 512x448 RGB565 (scalato 2x, blittato)
static uint16_t *panelbuf= nullptr;     // 1024x152 RGB565 (banda numeri)
static uint16_t *pal565 = nullptr;      // 1024 voci: palette convertita ogni frame (alloc runtime)
static size_t   fb_sz, gb_sz, pb_sz;    // dimensioni allineate (servono a msync/PPA)

// tile di testo interamente trasparenti (tutti i pixel = pen 3): saltarli evita
// di ridisegnare ~800 tile vuoti su 896 ogni frame
static uint8_t *char_blank = nullptr;   // 2048/8 byte (alloc runtime, vedi bt_alloc_ram)
static inline bool is_blank_char(int c) { return (char_blank[c >> 3] >> (c & 7)) & 1; }

#if BT_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
#endif
static bool  ppa_ok = false;            // false = si ricade sulla scala software
static bool  ppa_direct = false;        // true = il PPA ha gia' scritto nel pannello
static void *panel_fb = nullptr;        // framebuffer del pannello (num_fbs=1)
static bool  fb_internal = false;       // fb in RAM interna? (render piu' veloce)
static size_t free_int_kb = 0;          // heap interno libero misurato davvero

// ============================================================ callback Z80
// Due CPU, un solo set di callback globali (il core non passa contesto):
// si rami­fica su current_cpu, che run_frame() aggiorna PRIMA di ogni slice.
// Idiom preso da 1942.cpp / arkanoid2.cpp dei progetti GALAGONE/SPINNERINO.

static uint8_t bt_rd(uint16_t a)
{
    if (current_cpu == 0) {
        if (a < 0x8000) return rom_fixed[a];
        if (a < 0xc000) return rom_bank[bank_base + (a - 0x8000)];
        if (a < 0xd000) return bgram[scroll_bank + (a - 0xc000)];
        if (a < 0xd800) return txram[a - 0xd000];
        if (a < 0xe000) return palram[a - 0xd800];
        if (a < 0xfe00) return workram[a - 0xe000];
        return sprram[a - 0xfe00];
    }
    // sound CPU
    if (a < 0x8000) return rom_snd[a];
    if (a >= 0xc000 && a < 0xc800) return sndram[a - 0xc000];
    if (a == 0xc800) return soundlatch;
    // YM2203: e000/e001 = ym1, e002/e003 = ym2 (MAME sound_map).
    // La lettura dello STATO (a=0) serve al ROM per sapere se i timer sono
    // scattati: restituire 0 fisso, come in fase 2, lo lascerebbe in attesa.
    if (a >= 0xe000 && a <= 0xe001) return ym[0] ? ym2203_read(ym[0], a & 1) : 0;
    if (a >= 0xe002 && a <= 0xe003) return ym[1] ? ym2203_read(ym[1], a & 1) : 0;
    return 0xFF;
}

static void bt_wr(uint16_t a, uint8_t v)
{
    if (current_cpu == 0) {
        if (a < 0xc000) return;                              // ROM
        if (a < 0xd000) { bgram[scroll_bank + (a - 0xc000)] = v; w_bg++;  return; }
        if (a < 0xd800) { txram[a - 0xd000] = v;              w_tx++;  return; }
        if (a < 0xe000) { palram[a - 0xd800] = v;             w_pal++; return; }
        if (a < 0xfe00) { workram[a - 0xe000] = v;                     return; }
        sprram[a - 0xfe00] = v; w_spr++;
        return;
    }
    if (a >= 0xc000 && a < 0xc800) { sndram[a - 0xc000] = v; return; }
    if (a >= 0xe000 && a <= 0xe001) { c_ymw++; if (ym[0]) ym2203_write(ym[0], a & 1, v); return; }
    if (a >= 0xe002 && a <= 0xe003) { c_ymw++; if (ym[1]) ym2203_write(ym[1], a & 1, v); return; }
}

static uint8_t bt_in(uint16_t p)
{
    if (current_cpu != 0) return 0xFF;
    switch (p & 0xff) {
        case 0x00: return in0;
        case 0x01: return in1;
        case 0x02: return in2;
        case 0x03: return dsw0;
        case 0x04: return dsw1;
        case 0x05: return 0x01;          // FREEZE off
        // PROTEZIONE i8751: la hack storica di MAME restituisce il registro D.
        // LSB_FIRST e' definito (Z80.h:23) -> .B.h e' davvero il byte alto = D.
        case 0x07: return cpu[0].DE.B.h;
        default:   return 0xFF;
    }
}

static void bt_out(uint16_t p, uint8_t v)
{
    if (current_cpu != 0) return;
    switch (p & 0xff) {
        case 0x00: soundlatch = v; break;
        case 0x01: bank_base = (v & 0x0f) * 0x4000; break;
        case 0x03: break;                                  // coin lockout
        case 0x04:                                         // video control
            // bit6 flip schermo (non implementato), bit7 abilita i char
            chon = (~v & 0x80) ? 1 : 0;
            // bit5 = RESET del Z80 sonoro (MAME: set_input_line(INPUT_LINE_RESET,
            // (data & 0x20) ? ASSERT : CLEAR)).
            // ⛔ DISATTIVATO. L'avevo aggiunto per ipotesi, per spiegare un audio
            // "che si ripete": PRIMA c'era suono, DOPO e' sparito del tutto ->
            // il gioco tiene bit5 alto in condizioni normali e cosi' il Z80
            // sonoro restava in reset per sempre. Ipotesi mia, smentita dalla
            // prova: si torna a ignorare il bit finche' non ho una misura che
            // dica cosa scrive davvero il gioco su questa porta.
#if BT_SND_RESET
            if (v & 0x20) {
                snd_reset = true;
            } else if (snd_reset) {
                snd_reset = false;
                const int save = current_cpu;
                current_cpu = 1;
                ResetZ80(&cpu[1]);
                cpu[1].IRequest = INT_NONE; cpu[1].IAutoReset = 1;
                snd_irq = false;
                current_cpu = save;
            }
#endif
            break;
        case 0x06: break;                                  // watchdog: ignorato
        case 0x07: break;                                  // protezione: NOP
        case 0x08: scrollx = (scrollx & 0xff00) | v; break;
        case 0x09: scrollx = (scrollx & 0x00ff) | (v << 8); break;
        case 0x0a: scrolly = (scrolly & 0xff00) | v; break;
        case 0x0b: scrolly = (scrolly & 0x00ff) | (v << 8); break;
        case 0x0c: bgon  = (~v & 0x02) ? 1 : 0;
                   objon = (~v & 0x04) ? 1 : 0; break;
        case 0x0d: scroll_bank = (v % 4) * 0x1000; break;
        case 0x0e: screen_layout = v; break;
        default:   break;
    }
}

static uint8_t bt_op(uint16_t a)
{
    // fetch opcode: stesso spazio della lettura dati (nessuna separazione M1)
    return bt_rd(a);
}

static const Z80Bus bt_bus = { bt_rd, bt_wr, bt_in, bt_out, bt_op };

// ============================================================ palette
// xBRG_444: raw = basso(0xd800) | alto(0xdc00)<<8 ; R=(raw>>4)&15, G=raw&15,
// B=(raw>>8)&15. (MAME emupal.cpp: standard_rgb_decoder<4,4,4, 4,0,8>.)
static inline void bt_build_palette(void)
{
    for (int i = 0; i < 1024; i++) {
        uint16_t raw = palram[i] | ((uint16_t)palram[0x400 + i] << 8);
        uint8_t r = (raw >> 4) & 0x0f, g = raw & 0x0f, b = (raw >> 8) & 0x0f;
        // 4 bit -> 5/6 bit replicando i bit alti (come palexpand<4> di MAME)
        pal565[i] = (uint16_t)((((r << 1) | (r >> 3)) << 11) |
                               (((g << 2) | (g >> 2)) <<  5) |
                                ((b << 1) | (b >> 3)));
    }
}

// ============================================================ render
// Scan a PAGINE della tilemap (MAME bg8x4_scan / bg4x8_scan, verbatim):
//   8x4: (col&0x0f) + ((row&0x0f)<<4) + ((col&0x70)<<4) + ((row&0x30)<<7)
//   4x8: (col&0x0f) + ((row&0x0f)<<4) + ((col&0x30)<<4) + ((row&0x70)<<6)
static inline int bg_scan(int col, int row)
{
    if (screen_layout)
        return (col & 0x0f) + ((row & 0x0f) << 4) + ((col & 0x70) << 4) + ((row & 0x30) << 7);
    return (col & 0x0f) + ((row & 0x0f) << 4) + ((col & 0x30) << 4) + ((row & 0x70) << 6);
}

// BG: 16x16 4bpp, colori 0x000-0x0ff.
//   Reso a SPAN di tile: l'attributo si legge una volta per tile e il ciclo
//   interno non ricalcola piu' ne' maschera ne' colonna ad ogni pixel (era la
//   voce piu' cara del render dopo la scala: 4076us alla misura di fase 2).
static void bt_render_bg(void)
{
    const int cols  = screen_layout ? 128 : 64;
    const int rows  = screen_layout ? 64  : 128;
    const int maskx = cols * 16 - 1, masky = rows * 16 - 1;

    for (int y = 0; y < BT_H; y++) {
        // +BT_YOFF: la riga 0 dello schermo e' la riga 16 del quadro (vbend)
        const int bgy  = (y + BT_YOFF + scrolly) & masky;
        const int trow = bgy >> 4, ty = bgy & 15;
        uint16_t *dst = fb + (size_t)y * BT_W;

        int x = 0, bgx = scrollx & maskx;
        while (x < BT_W) {
            const int tcol = bgx >> 4, tx = bgx & 15;
            int n = 16 - tx;                       // pixel residui in questo tile
            if (x + n > BT_W) n = BT_W - x;

            const int idx = bg_scan(tcol, trow);
            const uint8_t a = bgram[2 * idx + 1];
            const int code  = bgram[2 * idx] | ((a & 0x07) << 8);
            const uint8_t  *tp = gfx_tiles + (size_t)code * 256 + ty * 16;
            const uint16_t *cp = pal565 + ((a & 0x78) >> 3) * 16;   // base tiles = 0x000

            if (a & 0x80) for (int i = 0; i < n; i++) dst[x + i] = cp[tp[15 - tx - i]];
            else          for (int i = 0; i < n; i++) dst[x + i] = cp[tp[tx + i]];

            x   += n;
            bgx  = (bgx + n) & maskx;
        }
    }
}

// Sprite: 128 x 4 byte, 16x16 4bpp, pen 15 trasparente, colori 0x200-0x27f.
// MAME scorre dal fondo verso 0 -> l'entry 0 finisce disegnata per ultima
// (sopra le altre): stesso ordine qui.
static void bt_render_sprites(void)
{
    for (int offs = 0x200 - 4; offs >= 0; offs -= 4) {
        const uint8_t attr = sprram[offs + 1];
        const int sx    = sprram[offs + 3] - ((attr & 0x10) << 4);
        // sy e' in coordinate QUADRO: la riga 0 dello schermo e' la 16 (vbend)
        const int sy    = sprram[offs + 2] - BT_YOFF;
        const int code  = sprram[offs] | ((attr & 0xe0) << 3);
        const int flipx = attr & 0x08;
        const uint16_t *cp = pal565 + 0x200 + (attr & 0x07) * 16;
        const uint8_t  *sp = gfx_sprites + (size_t)code * 256;

        if (sx <= -16 || sx >= BT_W || sy <= -16 || sy >= BT_H) continue;

        // estremi calcolati UNA volta invece di testare ogni pixel
        const int px0 = (sx < 0) ? -sx : 0;
        const int px1 = (sx + 16 > BT_W) ? (BT_W - sx) : 16;
        const int py0 = (sy < 0) ? -sy : 0;
        const int py1 = (sy + 16 > BT_H) ? (BT_H - sy) : 16;

        for (int py = py0; py < py1; py++) {
            uint16_t *dst = fb + (size_t)(sy + py) * BT_W + sx;
            const uint8_t *row = sp + py * 16;
            if (flipx) for (int px = px0; px < px1; px++) {
                const uint8_t v = row[15 - px];
                if (v != 15) dst[px] = cp[v];        // pen 15 = trasparente
            }
            else for (int px = px0; px < px1; px++) {
                const uint8_t v = row[px];
                if (v != 15) dst[px] = cp[v];
            }
        }
    }
}

// Testo: 32x32 tile da 8x8, 2bpp, pen 3 trasparente, colori 0x300-0x37f.
// Sullo schermo ci stanno 32x28 tile (256x224).
static void bt_render_text(void)
{
    // Il tilemap testo e' 32x32 tile SENZA scroll, in coordinate quadro: le
    // righe visibili sono la 16..239, cioe' i tile 2..29 (16/8 = 2), non 0..27.
    for (int trow = BT_YOFF / 8; trow < BT_YOFF / 8 + 28; trow++) {
        const int sy = trow * 8 - BT_YOFF;          // riga schermo del tile
        for (int tcol = 0; tcol < 32; tcol++) {
            const int i = trow * 32 + tcol;
            const uint8_t a = txram[i + 0x400];
            const int code  = txram[i] + ((a & 0xe0) << 3);
            // in gioco la stragrande maggioranza dei 896 tile e' vuota: saltarli
            // (mappa calcolata una volta al caricamento) toglie quasi tutto il costo
            if (is_blank_char(code)) continue;
            const uint16_t *cp = pal565 + 0x300 + (a & 0x1f) * 4;
            const uint8_t *tp = gfx_chars + (size_t)code * 64;
            for (int py = 0; py < 8; py++) {
                uint16_t *dst = fb + (size_t)(sy + py) * BT_W + tcol * 8;
                const uint8_t *row = tp + py * 8;
                for (int px = 0; px < 8; px++) {
                    const uint8_t v = row[px];
                    if (v != 3) dst[px] = cp[v];     // pen 3 = trasparente
                }
            }
        }
    }
}

// barra volume VERDE (stile PC Engine / Hyper Sports), disegnata NEL fb 256x224
// PRIMA dello scale -> va al pannello insieme al gioco, in un unico frame coerente
// (niente flicker). Il volume e' gestito centralmente da input_bt (COIN-hold +
// SU/GIU, salvataggio NVS): qui si DISEGNA soltanto quando bt_vol_mode() e' attivo.
static void bt_draw_vol_bar(void)
{
    if (!bt_vol_mode()) return;
    const int BW = 200, BH = 9, BX = (BT_W - BW) / 2, BY = 4;   // coord native
    const int vfill = BW * bt_vol_pct() / 100;
    for (int y = 0; y < BH; y++) {
        uint16_t *row = fb + (size_t)(BY + y) * BT_W + BX;
        for (int x = 0; x < BW; x++) {
            const bool border = (y < 1 || y >= BH - 1 || x < 1 || x >= BW - 1);
            row[x] = border ? 0xFFFF : (x < vfill ? 0x07E0 : 0x2104);
        }
    }
}

#if BT_SNDDIAG
// Riga di diagnostica disegnata DENTRO fb (256x224), quindi scalata insieme al
// gioco: non serve un buffer a parte ne' rimpicciolire l'immagine. TEMPORANEA,
// si toglie mettendo BT_SNDDIAG a 0.
static void bt_diag_text(int x, int y, const char *s)
{
    for (int ci = 0; s[ci]; ci++) {
        char c = s[ci];
        if (c < 0x20 || c > 0x7E) c = 0x20;
        const uint8_t *g = FONT8X8[c - 0x20];
        for (int row = 0; row < 8; row++) {
            const uint8_t bits = g[row];
            const int py = y + row;
            if (py < 0 || py >= BT_H) continue;
            uint16_t *dst = fb + (size_t)py * BT_W;
            for (int col = 0; col < 8; col++) {
                const int px = x + ci * 8 + col;
                if (px < 0 || px >= BT_W) continue;
                dst[px] = (bits & (1 << col)) ? 0xFFFF : 0x0000;
            }
        }
    }
}
#endif

// ============================================================ testo
// generico: disegna in un buffer qualsiasi (serve sia per la banda numeri sia,
// in emergenza, per le schermate di errore)
static void bt_text_in(uint16_t *dst, int dw, int dh,
                       int x, int y, const char *s, uint16_t fg, int SC)
{
    if (!dst) return;
    for (int ci = 0; s[ci]; ci++) {
        char c = s[ci];
        if (c < 0x20 || c > 0x7E) c = 0x20;
        const uint8_t *g = FONT8X8[c - 0x20];
        for (int row = 0; row < 8; row++) {
            const uint8_t bits = g[row];
            for (int col = 0; col < 8; col++) {
                if (!(bits & (1 << col))) continue;
                for (int dy = 0; dy < SC; dy++) {
                    const int py = y + row * SC + dy;
                    if (py < 0 || py >= dh) continue;
                    for (int dx = 0; dx < SC; dx++) {
                        const int px = x + (ci * 8 + col) * SC + dx;
                        if (px < 0 || px >= dw) continue;
                        dst[(size_t)py * dw + px] = fg;
                    }
                }
            }
        }
    }
}

// testo blittato DIRETTAMENTE sul pannello, senza framebuffer intero: usato per
// le schermate di caricamento/errore (quando i buffer grossi non ci sono ancora
// o il caricamento e' fallito). Buffer INTERNO: e' la lezione di ace_text, la
// PSRAM scritta dalla CPU e riletta dal DMA si vede nera se non sincronizzata.
static void bt_text_direct(int x, int y, const char *s, uint16_t fg, int SC)
{
    const int n = (int)strlen(s);
    const int W = n * 8 * SC, H = 8 * SC;
    if (W <= 0 || x + W > LCD_H_RES) return;
    uint16_t *buf = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_INTERNAL);
    if (!buf) return;
    memset(buf, 0, (size_t)W * H * 2);
    bt_text_in(buf, W, H, 0, 0, s, fg, SC);
    lcd.lcd_draw_bitmap(x, y, x + W, y + H, buf);
    heap_caps_free(buf);
}

// ============================================================ RAM emulata
// Prende la RAM INTERNA che prima era statica. Va chiamata PRIMA di bt_load_all
// e prima di qualunque accesso alle callback Z80. Tutto azzerato come lo era il
// .bss, cosi' il comportamento e' identico a prima.
// alloc runtime (vedi bt_alloc_ram): la sintassi ym_buf[c][i] resta identica.
// Dichiarati QUI e non nella sezione audio piu' sotto: bt_alloc_ram li usa.
static int32_t (*ym_buf)[256] = nullptr;  // uscita per chip (mono, INT32)
static int16_t *aud_out = nullptr;        // PCM stereo interlacciato per l'I2S

static bool bt_alloc_ram(char *err, size_t errlen)
{
    struct { void **dst; size_t n; const char *what; } R[] = {
        { (void **)&bgram,      BGRAM_SZ,   "bgram"      },
        { (void **)&txram,      TXRAM_SZ,   "txram"      },
        { (void **)&palram,     PALRAM_SZ,  "palram"     },
        { (void **)&workram,    WORKRAM_SZ, "workram"    },
        { (void **)&sprram,     SPRRAM_SZ,  "sprram"     },
        { (void **)&sndram,     SNDRAM_SZ,  "sndram"     },
        { (void **)&pal565,     PAL565_SZ,  "pal565"     },
        { (void **)&char_blank, CHARBLANK_SZ, "char_blank" },
        { (void **)&ym_buf,     2 * 256 * 4,"ym_buf"     },
        { (void **)&aud_out,    512 * 2,    "aud_out"    },
    };
    for (unsigned i = 0; i < sizeof(R) / sizeof(R[0]); i++) {
        if (*R[i].dst) continue;                  // gia' allocato (rientro)
        *R[i].dst = heap_caps_calloc(1, R[i].n, MALLOC_CAP_INTERNAL);
        if (!*R[i].dst) {
            snprintf(err, errlen, TR("RAM INTERNA ESAURITA (%s)", "INTERNAL RAM FULL (%s)"), R[i].what);
            return false;
        }
    }
    return true;
}

// ============================================================ caricamento SD
struct BtFile { const char *path; uint8_t **dst; size_t len; const char *what; };

static bool bt_load_all(char *err, size_t errlen)
{
    static const struct { const char *p; size_t n; } F[] = {
        { "/sdcard/blktiger/code.bin",     0x008000 },
        { "/sdcard/blktiger/bank.bin",     0x040000 },
        { "/sdcard/blktiger/snd.bin",      0x008000 },
        { "/sdcard/blktiger/chars.bin",    2048 *  64 },
        { "/sdcard/blktiger/tiles.bin",    2048 * 256 },
        { "/sdcard/blktiger/sprites.bin",  2048 * 256 },
    };
    uint8_t **D[6] = { &rom_fixed, &rom_bank, &rom_snd,
                       &gfx_chars, &gfx_tiles, &gfx_sprites };

    if (!sd_mount_ready()) {
        snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED"));
        return false;
    }
    for (int i = 0; i < 6; i++) {
        *D[i] = (uint8_t *)heap_caps_malloc(F[i].n, MALLOC_CAP_SPIRAM);
        if (!*D[i]) { snprintf(err, errlen, TR("PSRAM ESAURITA (%s)", "PSRAM FULL (%s)"), F[i].p); return false; }
        if (sd_read_exact(F[i].p, *D[i], F[i].n) != F[i].n) {
            // lunghezza sbagliata o file assente: dirlo, non proseguire a meta'
            snprintf(err, errlen, TR("MANCA/ERRATO %s", "MISSING/BAD %s"), F[i].p);
            return false;
        }
    }
    return true;
}

// ============================================================ audio: 2x YM2203
// Entrambi a 3.579545 MHz (MAME: XTAL(3'579'545), "verified on PCB"). Solo ym1
// pilota l'IRQ del Z80 sonoro: ym1.irq_handler().set_inputline(m_audiocpu, 0).
//
// ⭐ TRAPPOLA (gia' pagata su Bubble Bobble, vedi memoria): le macro
// INTERNAL_TIMER_A/B di fm.c fanno avanzare il timer **SOLO se
// ST->timer_handler == NULL**. Passando un TimerHandler non-NULL il chip
// presume che sia il chiamante a schedulare i timer, quello interno non scatta
// MAI, nessun IRQ arriva, e il Z80 sonoro che fa "EI; HALT" in attesa del tick
// musicale resta bloccato: compila benissimo e l'audio e' muto del tutto.
// Quindi: **TimerHandler = NULL, IRQHandler = il nostro.**
#define AUD_RATE      PCE_SAMPLERATE      // 32000 (clock I2S dell'ES8311)
#define YM_CLOCK      3579545
#define AUD_CHUNKS    8                   // blocchi audio per frame: gli IRQ del
                                          // timer cadono a grana fine, non 1/frame
// GUADAGNO DEL MIX. Ogni YM2203 esce a fondo scala ±32767 (fm.c fa Limit() a
// MAXOUT), quindi la somma dei due arriva a ±65534: **serve attenuare**, non
// amplificare. MAME instrada ciascun chip a **0.15** (`add_route(ALL_OUTPUTS,
// "mono", 0.15)`), cioe' ~0.30 di somma.
// Il primo tentativo era 3/4 = 0.75 -> tosatura continua = suono sgradevole.
// 1/4 e' un compromesso: piu' forte di MAME (l'altoparlante e' piccolo) ma con
// margine prima del clipping. Se risultasse ancora distorto, scendere a 1/5.
#define AUD_GAIN_NUM  1
#define AUD_GAIN_DEN  4

// ym_buf/aud_out sono dichiarati piu' in alto (servono a bt_alloc_ram)
static uint32_t aud_acc = 0;              // 32000/59.6373 = 536.58 campioni/frame
static bool audio_ok = false;

// ============================================================ sezione SSG (AY)
// ⭐ fm.c NON emula la parte SSG del YM2203: la delega a queste callback.
// Con callback vuote si perde TUTTA la parte a onde quadre — su Black Tiger
// sono gli EFFETTI (colpi, salti): restava solo la musica FM.
// Qui c'e' un AY-3-8910 vero, adattato da quello di Space Ace (ace_hw.cpp), gia'
// collaudato su questa scheda. Serve UNO PER CHIP, quindi `param` deve essere
// distinto: si passa &ay[i] a ym2203_init e lo si ricava nelle callback.
//
// Semantica delle callback (da fm.c):
//   write(param, 0, v) -> v e' l'INDIRIZZO del registro (latch)   [riga 2350]
//   write(param, a, v) con a!=0 -> DATO nel registro latchato     [riga 2364]
//   read(param)        -> valore del registro latchato            [riga 2393]
//   set_clock(param,c) -> clock SSG = ST.clock*2/SSGpres          [riga 1779]
struct AY {
    uint8_t  reg[16];
    uint8_t  latch;
    float    phase[3], noise_ph, env_ph;
    uint32_t lfsr;
    uint8_t  noise_bit;
    int      env_pos, env_dir;
    bool     env_stop;
    float    clock;
};
static AY ay[2];

// tabella volumi AY (~3dB/passo, 16 livelli)
static const int16_t AY_VOL[16] = {
    0, 55, 78, 111, 158, 224, 316, 447, 632, 894, 1265, 1789, 2530, 3578, 5060, 7155 };

static void ay_reset(AY &A)
{
    memset(A.reg, 0, sizeof(A.reg));
    A.latch = 0; A.lfsr = 1; A.noise_bit = 0;
    A.phase[0] = A.phase[1] = A.phase[2] = 0.0f;
    A.noise_ph = A.env_ph = 0.0f;
    A.env_pos = 15; A.env_dir = -1; A.env_stop = false;
    if (A.clock < 1.0f) A.clock = 1789772.0f;   // 3579545/2, finche' non arriva set_clock
}

static void ay_reg_write(AY &A, uint8_t r, uint8_t v)
{
    if (r > 15) return;
    A.reg[r] = v;
    if (r == 13) {                          // shape -> riparte l'envelope
        A.env_ph = 0; A.env_stop = false;
        A.env_dir = (v & 0x04) ? +1 : -1;
        A.env_pos = (v & 0x04) ? 0 : 15;
    }
}

// SOMMA l'uscita dell'AY nel buffer (il FM ci ha gia' scritto sopra)
static void ay_render_add(AY &A, int32_t *dst, int n)
{
    const float Fs = (float)AUD_RATE, CK = A.clock;
    for (int i = 0; i < n; i++) {
        // rumore
        float nper = (float)(A.reg[6] & 0x1F); if (nper < 1) nper = 1;
        A.noise_ph += (CK / (16.0f * nper)) / Fs;
        while (A.noise_ph >= 1.0f) {        // while, non if: a periodo basso
            A.noise_ph -= 1.0f;             // servono piu' toggle per campione
            A.lfsr = (A.lfsr >> 1) ^ ((A.lfsr & 1) ? 0x12000u : 0u);   // x^17+x^14
            A.noise_bit = A.lfsr & 1;
        }
        // envelope
        float eper = (float)((A.reg[12] << 8) | A.reg[11]); if (eper < 1) eper = 1;
        A.env_ph += (CK / (256.0f * eper)) / Fs;
        while (A.env_ph >= 1.0f) {
            A.env_ph -= 1.0f;
            if (!A.env_stop) {
                A.env_pos += A.env_dir;
                if (A.env_pos < 0 || A.env_pos > 15) {
                    uint8_t sh = A.reg[13] & 0x0F;
                    if (!(sh & 0x08)) { A.env_pos = 0; A.env_stop = true; }
                    else if (sh & 0x01) { A.env_pos = (sh & 0x04) ? 15 : 0; A.env_stop = true; }
                    else if (sh & 0x02) { A.env_dir = -A.env_dir; A.env_pos += A.env_dir; }
                    else A.env_pos = (A.env_dir > 0) ? 0 : 15;
                }
            }
        }
        const int env_v = A.env_pos & 0x0F;
        // 3 canali tono/rumore
        int32_t mix = 0;
        for (int ch = 0; ch < 3; ch++) {
            int period = ((A.reg[2 * ch + 1] & 0x0F) << 8) | A.reg[2 * ch];
            if (period < 1) period = 1;
            A.phase[ch] += (CK / (16.0f * period)) / Fs;
            while (A.phase[ch] >= 1.0f) A.phase[ch] -= 1.0f;
            const uint8_t tone = A.phase[ch] < 0.5f ? 1 : 0;
            const uint8_t ten  = !((A.reg[7] >> ch) & 1);        // 0 = abilitato
            const uint8_t nen  = !((A.reg[7] >> (ch + 3)) & 1);
            const uint8_t on   = (tone | !ten) & (A.noise_bit | !nen);
            const uint8_t vr   = A.reg[8 + ch];
            if (on) mix += AY_VOL[(vr & 0x10) ? env_v : (vr & 0x0F)];
        }
        // EFFETTI +50% rispetto alla musica FM (mix + mix/2), su richiesta.
        // Il conto del picco resta dentro il fondo scala: peggior caso
        // (32767 FM + 32196 AY) x 2 chip / 4 = 32481 < 32767 -> niente tosatura.
        // Per alzarli ancora: mix*2. Per tornare com'erano: solo `mix`.
        dst[i] += mix + (mix >> 1);
    }
}

static inline AY &ay_of(void *p) { return *(AY *)p; }
static void bt_ssg_set_clock(void *p, int c) { if (c > 0) ay_of(p).clock = (float)c; }
static void bt_ssg_write(void *p, int a, int d)
{
    AY &A = ay_of(p);
    if (a == 0) { A.latch = (uint8_t)(d & 0x0F); return; }   // porta indirizzo
    ay_reg_write(A, A.latch, (uint8_t)d);                    // porta dato
}
static int  bt_ssg_read(void *p)  { AY &A = ay_of(p); return A.reg[A.latch & 0x0F]; }
static void bt_ssg_reset(void *p) { ay_reset(ay_of(p)); }
static const ssg_callbacks bt_ssg_cb = {
    bt_ssg_set_clock, bt_ssg_write, bt_ssg_read, bt_ssg_reset
};

// IRQ del chip -> linea IRQ del Z80 sonoro.
// Non serve distinguere il chiamante: **solo ym1 riceve un IRQHandler** (ym2 ne
// prende NULL), esattamente come sulla scheda vera, quindi ogni chiamata qui
// viene da ym1 per costruzione.
static void bt_ym_irq(void *param, int irq)
{
    (void)param;
    snd_irq = (irq != 0);
}

static void bt_audio_init(void)
{
    // param = &ay[i]: e' cosi' che le callback SSG sanno DI QUALE chip si tratta
    // (prima passavo nullptr a entrambi e non erano distinguibili).
    ay_reset(ay[0]); ay_reset(ay[1]);
    ym[0] = ym2203_init(&ay[0], YM_CLOCK, AUD_RATE, nullptr, bt_ym_irq, &bt_ssg_cb);
    ym[1] = ym2203_init(&ay[1], YM_CLOCK, AUD_RATE, nullptr, nullptr,   &bt_ssg_cb);
    if (!ym[0] || !ym[1]) return;
    ym2203_reset_chip(ym[0]);
    ym2203_reset_chip(ym[1]);
    audio_pce_begin();
    audio_ok = true;
}

// ---------------------------------------------------------------- task audio
// ⭐ L'AUDIO GIRA SUL CORE 0, DA SOLO. Prima lo rendevo dentro il frame di
// emulazione: misurato, costava **~5100us** e portava il frame a 18190us contro
// un budget di 16767 -> 56 fps invece di 59.6 -> **30016 campioni/s invece di
// 32000**, l'I2S restava a secco di continuo ed era quello il "rumore continuo".
//
// Spostarlo su un task suo risolve DUE cose insieme:
//  1. il costo esce dal budget del frame (l'emulazione torna a ~13000us);
//  2. il timer interno del YM2203 avanza a **32kHz reali** invece che alla
//     velocita' dell'emulazione — ed e' quel timer a generare l'IRQ che il Z80
//     sonoro sta aspettando fermo a $0009. E' anche il comportamento vero:
//     sulla scheda il chip suona per conto suo, non al passo della CPU.
//
// Convivenza: il Z80 sonoro scrive i registri dal core 1 mentre questo task
// chiama ym2203_update_one dal core 0. Sono scritture di byte su interi, non
// cambi di puntatore: al peggio una nota parte un buffer dopo, non si corrompe
// nulla. (audio_pce_write e' bloccante e fa da metronomo.)
#define AUD_TASK_CHUNK 64
static void bt_render_audio(int frames);      // definita piu' sotto
static void bt_audio_task(void *arg)
{
#if BT_PROF
    volatile uint32_t *blocchi = (volatile uint32_t *)arg;   // letto dal core 1
#else
    (void)arg;
#endif
    for (;;) {
        if (!audio_ok) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }
        bt_render_audio(AUD_TASK_CHUNK);
#if BT_PROF
        (*blocchi)++;
#endif
    }
}

// rende un blocco e lo manda all'I2S. audio_pce_write e' BLOCCANTE: aspetta che
// il DMA consumi, quindi il TASK AUDIO si autoregola a 32kHz reali.
static void bt_render_audio(int frames)
{
    if (!audio_ok || frames <= 0) return;
    if (frames > 256) frames = 256;
    // ⚠️ DUE puntatori, non uno. `ym2203_update_one` (fm.c:2136-2137) fa:
    //     FMSAMPLE *bufL = buffer[0];
    //     FMSAMPLE *bufR = buffer[1];
    // e piu' avanti scrive **entrambi** (`bufL[i] = lt; bufR[i] = lt;`) anche se
    // lo YM2203 e' mono. Passando un array di UN elemento, buffer[1] legge oltre
    // la fine dell'array = un valore qualunque dello stack, e ci scrive dentro i
    // campioni: corruzione di memoria a ogni frame -> crash.
    // Entrambi puntano allo stesso buffer: scrive due volte lo stesso valore.
    // (NB: arkanoid2.cpp nello SPINNERINO ha lo stesso bug latente.)
    int32_t *b0[2] = { ym_buf[0], ym_buf[0] };
    int32_t *b1[2] = { ym_buf[1], ym_buf[1] };
    memset(ym_buf[0], 0, sizeof(int32_t) * frames);
    memset(ym_buf[1], 0, sizeof(int32_t) * frames);
    ym2203_update_one(ym[0], (FMSAMPLE **)b0, frames);
    ym2203_update_one(ym[1], (FMSAMPLE **)b1, frames);
    // + la sezione SSG di ciascun chip (fm.c non la genera): sono gli EFFETTI
    ay_render_add(ay[0], ym_buf[0], frames);
    ay_render_add(ay[1], ym_buf[1], frames);
    for (int i = 0; i < frames; i++) {
        int32_t v = (ym_buf[0][i] + ym_buf[1][i]) * AUD_GAIN_NUM / AUD_GAIN_DEN;
        if (v >  32767) v =  32767;
        else if (v < -32768) v = -32768;
        aud_out[i * 2] = aud_out[i * 2 + 1] = (int16_t)v;   // mono -> stereo
    }
    audio_pce_write(aud_out, frames);
}

// ============================================================ input gamepad
// Mappatura da INPUT_PORTS_START(blktiger) in MAME. **Tutto ACTIVE LOW**
// (0 = premuto), quindi si parte da 0xFF e si azzerano i bit premuti.
//   IN0 (porta 0x00): b0 START1, b1 START2, b5 SERVICE1, b6 COIN1, b7 COIN2
//   IN1 (porta 0x01): b0 RIGHT, b1 LEFT, b2 DOWN, b3 UP, b4 BUTTON1, b5 BUTTON2
//   IN2 = comandi del 2o giocatore (cocktail): lasciato a riposo.
// Black Tiger ha DUE pulsanti: attacco e salto. Il bridge C6 ne fornisce due
// (FIRE 0x10 e EXTRA 0x80 = tasto B sui pad Xbox), quindi ci stanno entrambi.
static void bt_read_inputs(void)
{
    const uint8_t b = bt_get_buttons();
    uint8_t i0 = 0xFF, i1 = 0xFF;

    if (b & B_RIGHT) i1 &= ~0x01;
    if (b & B_LEFT)  i1 &= ~0x02;
    if (b & B_DOWN)  i1 &= ~0x04;
    if (b & B_UP)    i1 &= ~0x08;
    if (b & B_FIRE)  i1 &= ~0x10;      // BUTTON1 = attacco
    if (b & B_EXTRA) i1 &= ~0x20;      // BUTTON2 = salto

    if (b & B_START) i0 &= ~0x01;      // START1
    if (b & B_COIN)  i0 &= ~0x40;      // COIN1

    in0 = i0; in1 = i1;
}

// ============================================================ esecuzione CPU
// IRQ di vblank TENUTO, come irq0_line_hold di MAME. Il gestore dei task del
// gioco ($00C3-$00D4) fa DI a $00C3 e EI solo a $00CF: consegnando l'IRQ una volta
// sola a fine quadro se ne perdeva quasi la meta' (banco: accettato il 53,2%), e
// il gioco girava a ~33 tick/s invece di 59,6. Con IRequest lo prende la EI.
#ifndef BT_IRQ_TENUTO
#define BT_IRQ_TENUTO 1
#endif

// IDLE-SKIP del MAIN. Il gestore scandisce 16 task a $E880 (passo 8): stato >= 4 =
// pronto. Il ciclo non scrive memoria ne' I/O, e solo l'IRQ di vblank (fine quadro)
// puo' rendere pronto un task: il Z80 sonoro non scrive nella RAM del main. Il
// gestore IRQ alza $E886 e la scansione riparte da capo, quindi il punto in cui e'
// stata interrotta non cambia l'ordine dei task.
#ifndef BT_IDLE_SKIP
#define BT_IDLE_SKIP 1
#endif

#if BT_IDLE_SKIP
static inline bool bt_main_parcheggiato(void)
{
    const uint16_t pc = cpu[0].PC.W;
    if (pc < 0x00C3 || pc > 0x00D4) return false;
    if (cpu[0].IRequest != INT_NONE) return false;   // IRQ in attesa della EI
    if (workram[0x886]) return false;                // $E886: scansione da rifare
    for (int i = 0; i < 16; i++)
        if (workram[0x880 + i * 8] >= 4) return false;
    return true;
}
#endif

static void bt_run_frame(void)
{
    const int mslice = MAIN_CYC_FRAME / NSLICE;
    const int sslice = SND_CYC_FRAME  / NSLICE;
    // NB: l'audio NON si rende piu' qui — sta sul suo task, core 0 (vedi
    // bt_audio_task). Qui resta solo l'iniezione dell'IRQ che il chip genera.
#if BT_IDLE_SKIP
    bool main_fermo = false;     // nel quadro non puo' piu' ripartire: nessun IRQ
#endif
    for (int s = 0; s < NSLICE; s++) {
#if BT_IDLE_SKIP
        if (!main_fermo) main_fermo = bt_main_parcheggiato();
        if (!main_fermo)
#endif
        { current_cpu = 0; ExecZ80(&cpu[0], mslice); }
        // mentre e' tenuto in reset (OUT 0x04 bit5) il Z80 sonoro non gira
        if (!snd_reset) { current_cpu = 1; ExecZ80(&cpu[1], sslice); }

        // ⭐ IRQ del timer YM al Z80 sonoro — letto dal REGISTRO DI STATO, non
        // dalla callback del chip.
        // MOTIVO: fm.c chiama `FM_IRQMASK_SET` **solo nei rami del YM2608**
        // (righe 3312/3329). Per lo YM2203 `ST->irqmask` resta **0**, e in
        // FM_STATUS_SET la condizione `(ST->status & ST->irqmask)` e' sempre
        // falsa -> **l'IRQ_Handler non viene MAI chiamato**. Il timer conta e i
        // flag si alzano, ma la notifica non parte: il Z80 sonoro restava fermo
        // a $0009 (EI / JR $0009) ad aspettare un interrupt impossibile.
        // I bit 0/1 dello stato sono i flag Timer A/B, e TimerAOver li alza
        // solo se il gioco ha abilitato l'IRQ (mode & 0x04) — cioe' esattamente
        // la condizione della linea IRQ vera. Fronte 0->1: il gestore del ROM
        // azzera il flag scrivendo il registro 0x27.
        // ⚠️ A LIVELLO, NON A FRONTE. Avevo messo un rilevamento del fronte 0->1
        // di (status & 3): sbagliato. Il gestore del ROM tratta il Timer A e
        // azzera SOLO il suo flag (scrive 0x27=0x1F: bit4 = reset flag A, bit5
        // = 0), quindi il flag del Timer B resta alto -> la condizione non
        // tornava mai a zero, il fronte non si ripresentava e dopo 3 interrupt
        // non ne iniettavo piu' (misurato: ST=03 fisso, IRQ fermo a 3).
        // La linea IRQ vera resta ASSERITA finche' c'e' un flag: il Z80 accetta
        // l'interrupt ogni volta che ha IFF_1. Non serve limitare: IntZ80()
        // azzera IFF_1 da solo, e il gestore lo riabilita con EI/RETI.
        // (Stessa lezione gia' vista sul 6502 di Space Ace: level-held, non edge.)
        if (!snd_reset && ym[0]
            && (ym2203_read(ym[0], 0) & 0x03) && (cpu[1].IFF & IFF_1)) {
            current_cpu = 1;
            IntZ80(&cpu[1], INT_RST38);
            c_irq++;
        }

    }

    // vblank -> IRQ0 al main (irq0_line_hold; il Z80 e' in IM1 -> RST38)
    current_cpu = 0;
    if (cpu[0].IFF & IFF_1) IntZ80(&cpu[0], INT_RST38);
#if BT_IRQ_TENUTO
    else cpu[0].IRequest = INT_RST38;
#endif
}

// micro-benchmark d'avvio: costo PURO di ciascun Z80, senza render ne' l'altra
// CPU di mezzo. Fatto PRIMA del loop vero cosi' non ne inquina le misure.
static void bt_bench_cpu(uint32_t *us_main, uint32_t *us_snd)
{
    const int N = MAIN_CYC_FRAME;          // ~1 frame di cicli
    current_cpu = 0;
    int64_t t = esp_timer_get_time();
    ExecZ80(&cpu[0], N);
    *us_main = (uint32_t)(esp_timer_get_time() - t);

    current_cpu = 1;
    t = esp_timer_get_time();
    ExecZ80(&cpu[1], SND_CYC_FRAME);
    *us_snd = (uint32_t)(esp_timer_get_time() - t);
}

// ============================================================ scala + blit
// fb (256x224) -> gamebuf (512x448). Con PPA e' hardware; senza, ciclo software
// che scrive DUE pixel per volta come uint32 (meta' delle store) e duplica la
// riga con memcpy invece di rifare il ciclo.
static void bt_scale(void)
{
#if BT_HAS_PPA
    if (ppa_ok) {
        // il PPA legge fb via DMA: prima va scritta indietro la cache.
        // (Se fb sta in RAM interna il writeback e' molto piu' economico.)
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};
        op.in.buffer         = fb;
        op.in.pic_w          = BT_W;  op.in.pic_h  = BT_H;
        op.in.block_w        = BT_W;  op.in.block_h = BT_H;
        op.in.block_offset_x = 0;     op.in.block_offset_y = 0;
        op.in.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        // USCITA DIRETTA NEL FRAMEBUFFER DEL PANNELLO quando disponibile:
        // il PPA scrive il gioco gia' al suo posto (blocco a BT_OX,BT_OY dentro
        // il quadro 1024x600) e si risparmia la copia gamebuf->pannello, cioe'
        // 458KB riletti e riscritti ogni frame. Era il grosso dei 3523us: il
        // PPA non era lento, stavo scrivendo la stessa immagine due volte.
        const bool direct = (panel_fb != nullptr);
        op.out.buffer        = direct ? panel_fb : gamebuf;
        op.out.buffer_size   = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w         = direct ? LCD_H_RES : GW;
        op.out.pic_h         = direct ? LCD_V_RES : GH;
        op.out.block_offset_x= direct ? BT_OX : 0;
        op.out.block_offset_y= direct ? BT_OY : 0;
        op.out.srm_cm        = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle    = PPA_SRM_ROTATION_ANGLE_0;
        op.scale_x           = (float)GW / (float)BT_W;   // 3.0625 = 49/16
        op.scale_y           = (float)GH / (float)BT_H;   // 2.625  = 42/16
        op.mode              = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) {
            ppa_direct = direct;              // se diretto, niente blit dopo
            return;
        }
        ppa_ok = false;                       // fallito: da qui in poi software
    }
#endif
    // ripiego software: nearest-neighbour a virgola fissa (la scala non e' piu'
    // un intero, quindi non basta piu' duplicare il pixel)
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)BT_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)BT_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)y * ystep) >> 16) * BT_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

// blit della SOLA area di gioco (512x448 = 458KB invece di 1024x600 = 1.2MB).
// Il pannello ha num_fbs=1: quello che sta fuori da questa regione resta com'e',
// quindi non serve ridisegnare lo schermo intero ne' blittare piu' volte.
static void bt_flush_game(void)
{
    if (ppa_direct) return;              // il PPA ha gia' scritto nel pannello
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(BT_OX, BT_OY, BT_OX + GW, BT_OY + GH, gamebuf);
}

// banda dei numeri in basso: si aggiorna solo quando i valori cambiano (2/s)
#if BT_STATS
static void bt_flush_panel(void)
{
    esp_cache_msync(panelbuf, pb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(0, PBY, LCD_H_RES, PBY + PBH, panelbuf);
}
#endif

// mostra un errore a tutto schermo e aspetta FIRE (niente fallback muto: e' la
// lezione del menu boot, dove un file mancante faceva partire un altro gioco)
static void bt_fatal(const char *msg)
{
    lcd.clear_fb_black();
    bt_text_direct(60, 200, TR("BLACK TIGER - ERRORE", "BLACK TIGER - ERROR"), 0xF800, 4);
    bt_text_direct(60, 280, msg, 0xFFFF, 2);
    bt_text_direct(60, 340, TR("Lanciare romconv_blktiger.py e copiare", "Run romconv_blktiger.py and copy"), 0x8C51, 2);
    bt_text_direct(60, 370, TR("la cartella blktiger in /blktiger/ sulla SD.", "the blktiger folder to /blktiger/ on the SD."), 0x8C51, 2);
    bt_text_direct(60, 430, TR("FIRE = torna al menu", "FIRE = back to menu"), 0xFFE0, 2);
    uint8_t prev = bt_get_buttons();
    for (;;) {
        uint8_t b = bt_get_buttons(), e = b & ~prev; prev = b;
        if (e & (B_FIRE | B_START)) break;
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    esp_restart();
}

// ============================================================ banda misure
// Sta SOTTO il gioco (y 448..600, tutta larghezza) invece che sopra la grafica:
// col pannello a num_fbs=1 si aggiorna da sola, 2 volte al secondo, e il blit
// del gioco non la tocca. Valori CONGELATI: a 60Hz le cifre ballano e non si
// leggono, per quanto grandi siano.
struct BtStats {
    uint32_t tot, cpu, bg, spr, txt, scale, flush, fps10, bmain, bsnd;
    uint32_t wpal, wspr, wbg, wtx;
    uint16_t pc0, pc1;
    int bank, lay;
};

#if BT_STATS
static void bt_draw_panel(const BtStats &s)
{
    memset(panelbuf, 0, (size_t)LCD_H_RES * PBH * 2);
    for (int i = 0; i < 3; i++)                       // riga oro di separazione
        memset(panelbuf + (size_t)i * LCD_H_RES, 0xE0, LCD_H_RES * 2);

    char l[128];
    // riga 1: il verdetto, grande e colorato
    snprintf(l, sizeof(l), "TOTALE %5lu us   BUDGET 16700   FPS %lu.%lu",
             (unsigned long)s.tot,
             (unsigned long)(s.fps10 / 10), (unsigned long)(s.fps10 % 10));
    bt_text_in(panelbuf, LCD_H_RES, PBH, 20, 14, l,
               (s.tot > 16700) ? 0xF800 : 0x07E0, 3);

    // riga 2-3: da dove viene il tempo
    snprintf(l, sizeof(l), "Z80 %5lu   BG %5lu   SPR %5lu   TXT %5lu",
             (unsigned long)s.cpu, (unsigned long)s.bg,
             (unsigned long)s.spr, (unsigned long)s.txt);
    bt_text_in(panelbuf, LCD_H_RES, PBH, 20, 52, l, 0xFFFF, 2);

    // PPA=HW/sw, DIR=uscita diretta nel framebuffer, FB=dove sta il buffer di
    // render, INT=heap interno libero VERO (il totale di Arduino sul P4 e' falso)
    snprintf(l, sizeof(l), "SCALA %5lu %s%s  BLIT %5lu  FB:%s  INT %luK",
             (unsigned long)s.scale, ppa_ok ? "HW" : "sw",
             ppa_direct ? "+DIR" : "    ",
             (unsigned long)s.flush,
             fb_internal ? "int" : "psram",
             (unsigned long)free_int_kb);
    bt_text_in(panelbuf, LCD_H_RES, PBH, 20, 76, l, 0xFFFF, 2);

    // riga 4: vitalita' — se questi restano a 0 il ROM non gira davvero
    snprintf(l, sizeof(l), "PC %04X/%04X BANK %X LAY %d  W: pal %lu spr %lu bg %lu tx %lu",
             s.pc0, s.pc1, s.bank, s.lay,
             (unsigned long)s.wpal, (unsigned long)s.wspr,
             (unsigned long)s.wbg, (unsigned long)s.wtx);
    bt_text_in(panelbuf, LCD_H_RES, PBH, 20, 104, l, 0x8C51, 2);

    bt_text_in(panelbuf, LCD_H_RES, PBH, 20, 128,
               TR("START tenuto 3s = torna al menu", "hold START 3s = back to menu"), 0x8C51, 2);
}
#endif

#if BT_PROF
// Etichette di 7 caratteri esatti: 7 x 8 x 2 = 112 px, dentro la banda da 120.
#define PF_N   11
#define PF_X   4
#define PF_Y   16
#define PF_DY  22
#define PF_SC  2              // ⭐ alzare qui per farli piu' grandi

struct BtProf {
    volatile uint32_t aud;    // blocchi audio, contati dal task sul core 0
    uint32_t aud0, emu, pal, bg, spr, txt, sca, picco, quadri, lib_kb;
    int64_t  t0;
    char     riga[PF_N][12];
    uint16_t col[PF_N];
    bool     da_disegnare;
};

static void bt_prof_decimi(char *d, size_t n, const char *et, uint32_t us)
{
    uint32_t v = us / 100;
    if (v > 999) v = 999;
    snprintf(d, n, "%s%2lu.%lu", et, (unsigned long)(v / 10), (unsigned long)(v % 10));
}

static void bt_prof_tick(BtProf &p, uint32_t emu, uint32_t pal, uint32_t bg,
                         uint32_t spr, uint32_t txt, uint32_t sca)
{
    const uint32_t tot = emu + pal + bg + spr + txt + sca;
    p.emu += emu; p.pal += pal; p.bg += bg; p.spr += spr; p.txt += txt; p.sca += sca;
    if (tot > p.picco) p.picco = tot;
    p.quadri++;

    const int64_t ora = esp_timer_get_time();
    if (p.t0 == 0) { p.t0 = ora; p.aud0 = p.aud; return; }
    const int64_t dt = ora - p.t0;
    if (dt < 1000000) return;                     // una volta al secondo

    const uint32_t n     = p.quadri ? p.quadri : 1;
    const uint32_t fps10 = (uint32_t)((uint64_t)p.quadri * 10000000ULL / (uint64_t)dt);
    const uint32_t med   = (p.emu + p.pal + p.bg + p.spr + p.txt + p.sca) / n;
    uint32_t car = (uint32_t)((uint64_t)med * 100ULL / (uint64_t)FRAME_US);
    const uint32_t aud_ora = p.aud;
    uint32_t aud = (uint32_t)((uint64_t)(aud_ora - p.aud0) * 1000000ULL / (uint64_t)dt);
    if (car > 999) car = 999;
    if (aud > 9999) aud = 9999;

    char r[PF_N][12];
    snprintf(r[0], sizeof r[0], "FPS%2lu.%lu", (unsigned long)(fps10 / 10), (unsigned long)(fps10 % 10));
    snprintf(r[1], sizeof r[1], "CAR%3lu%%", (unsigned long)car);
    bt_prof_decimi(r[2], sizeof r[2], "PIC", p.picco);
    bt_prof_decimi(r[3], sizeof r[3], "Z80", p.emu / n);
    bt_prof_decimi(r[4], sizeof r[4], "PAL", p.pal / n);
    bt_prof_decimi(r[5], sizeof r[5], "BG ", p.bg / n);
    bt_prof_decimi(r[6], sizeof r[6], "SPR", p.spr / n);
    bt_prof_decimi(r[7], sizeof r[7], "TXT", p.txt / n);
    bt_prof_decimi(r[8], sizeof r[8], "SCA", p.sca / n);
    snprintf(r[9],  sizeof r[9],  "AUD%4lu", (unsigned long)aud);   // atteso 500
    snprintf(r[10], sizeof r[10], "MEM%c%3lu", fb_internal ? 'I' : 'E',
             (unsigned long)(p.lib_kb > 999 ? 999 : p.lib_kb));

    p.emu = p.pal = p.bg = p.spr = p.txt = p.sca = 0;
    p.picco = 0; p.quadri = 0; p.t0 = ora; p.aud0 = aud_ora;

    // verde con margine, giallo sopra l'85%, rosso quando si perdono quadri
    const uint16_t c = (car >= 100) ? 0xF800 : (car >= 85 ? 0xFFE0 : 0x07E0);
    const uint16_t colori[PF_N] = { c, c, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF,
                                    0xFFFF, 0xFFFF,
                                    (uint16_t)(aud < 480 ? 0xF800 : 0x07FF), 0xFFE0 };
    for (int i = 0; i < PF_N; i++) {
        if (!strcmp(r[i], p.riga[i]) && p.col[i] == colori[i]) continue;
        strncpy(p.riga[i], r[i], sizeof p.riga[i] - 1);
        p.col[i] = colori[i];
        p.da_disegnare = true;
    }
}

static void bt_prof_disegna(BtProf &p)
{
    if (!p.da_disegnare) return;
    p.da_disegnare = false;
    for (int i = 0; i < PF_N; i++)
        if (p.riga[i][0])
            bt_text_direct(PF_X, PF_Y + i * PF_DY, p.riga[i], p.col[i], PF_SC);
}
#endif

// ============================================================ task
static void bt_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };
#if BT_PROF
    BtProf pf = {};           // sullo stack: il task finisce solo con esp_restart()
#endif

    // Buffer allineati a 128 byte: il PPA lo pretende per la memoria esterna
    // ("align to L1 and L2 cache line size", ppa.h), e serve comunque a
    // esp_cache_msync. Anche le DIMENSIONI vanno arrotondate.
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)BT_W * BT_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);
#if BT_STATS
    pb_sz = ALIGN_UP((size_t)LCD_H_RES * PBH * 2, 128);
#endif
    // fb (112KB) e' scritto pixel per pixel dai tre renderer: in RAM INTERNA
    // sono molto piu' veloci che in PSRAM, e il writeback prima del PPA costa
    // molto meno. Si tenta l'interna, si ripiega su PSRAM se non ci sta.
    // (Il "36% di 327680" che stampa Arduino sul P4 e' un denominatore FALSO
    // copiato dall'ESP32 classico: qui misuro l'heap interno VERO.)
    // ⚠️ fm.c porta ~162KB di tabelle statiche in DRAM (lfo_pm_table da sola e'
    // 128KB, poi tl_tab 26KB e sin_tab 4KB). Prendere altri 112KB di interna
    // per fb potrebbe lasciare a secco i buffer DMA dell'I2S -> audio morto in
    // modo difficile da diagnosticare. Quindi si chiede l'interna SOLO se ne
    // resta abbastanza anche dopo: sotto la soglia si va in PSRAM, che costa
    // qualche centinaio di us di render ma non rischia di far fallire l'audio.
    // ⛔⛔ 2026-08-13: l'audio ora si inizializza PRIMA di arrivare qui (vedi
    // bt_audio_init() piu' sotto nel task). Questo commento qui sopra aveva
    // previsto ESATTAMENTE il difetto — «prendere altri 112KB di interna per fb
    // potrebbe lasciare a secco i buffer DMA dell'I2S -> audio morto in modo
    // difficile da diagnosticare» — ed e' quello che poi e' successo davvero, su
    // Ghouls. La cura non e' alzare il margine: e' servire per primo chi non ha
    // un ripiego ([[feedback_audio_muto_e_ram_interna]]). Percio' il margine
    // scende da 80 a 48 KB: quando si arriva qui, I2S e tabelle FM hanno gia'
    // avuto la loro parte.
    // ⇒ IL FRAMEBUFFER SI ALLOCA PIU' IN BASSO, DOPO L'AUDIO. Vedi la nota li'.

    lcd.clear_fb_black();
    // scritta di caricamento unica per tutti i giochi ARCADE, centrata:
    // "LOADING...SD" = 12 caratteri x 8 px x scala 6 = 576 px di larghezza
    bt_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                   TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    // RAM emulata (ex-statica): prima delle ROM e di ogni accesso Z80
    if (!bt_alloc_ram(err, sizeof(err))) bt_fatal(err);

    if (!bt_load_all(err, sizeof(err))) bt_fatal(err);

    // mappa dei caratteri interamente trasparenti (tutti i pixel = pen 3):
    // in gioco quasi tutti i 896 tile di testo sono vuoti, saltarli toglie
    // quasi per intero i 2000us che il layer testo costava in fase 2.
    memset(char_blank, 0, CHARBLANK_SZ);   // NON sizeof(): ora e' un puntatore
    for (int c = 0; c < 2048; c++) {
        const uint8_t *p = gfx_chars + (size_t)c * 64;
        bool blank = true;
        for (int i = 0; i < 64; i++) if (p[i] != 3) { blank = false; break; }
        if (blank) char_blank[c >> 3] |= (uint8_t)(1 << (c & 7));
    }

#if BT_HAS_PPA
    // scala 2x in hardware invece che con un ciclo su 229.000 pixel.
    // Se la registrazione fallisce si resta sulla scala software: nessun
    // percorso senza uscita, il gioco parte comunque.
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    // se il pannello ci da' il suo framebuffer, il PPA ci scrive dentro
    // direttamente e salta del tutto la copia intermedia
    panel_fb = lcd.get_frame_buffer();
#endif

    // reset hardware emulato
    // NON sizeof(): sono puntatori, darebbe 4 byte (vedi macro *_SZ sopra)
    memset(bgram, 0, BGRAM_SZ);        memset(txram, 0, TXRAM_SZ);
    memset(palram, 0, PALRAM_SZ);      memset(workram, 0, WORKRAM_SZ);
    memset(sprram, 0, SPRRAM_SZ);      memset(sndram, 0, SNDRAM_SZ);
    bank_base = 0; scroll_bank = 0; scrollx = scrolly = 0;
    screen_layout = 0; bgon = objon = chon = 1;

    z80_bus_set(&bt_bus);
    current_cpu = 0; ResetZ80(&cpu[0]);
    current_cpu = 1; ResetZ80(&cpu[1]);
    for (int i = 0; i < 2; i++) {
        cpu[i].IRequest = INT_NONE; cpu[i].IAutoReset = 1; cpu[i].TrapBadOps = 0;
    }

    uint32_t us_bench_main = 0, us_bench_snd = 0;
    bt_bench_cpu(&us_bench_main, &us_bench_snd);
    // il bench ha fatto avanzare le CPU: riparto pulito
    current_cpu = 0; ResetZ80(&cpu[0]);
    current_cpu = 1; ResetZ80(&cpu[1]);
    for (int i = 0; i < 2; i++) { cpu[i].IRequest = INT_NONE; cpu[i].IAutoReset = 1; }

    bt_input_begin();
    bt_audio_init();          // 2x YM2203 + codec ES8311
    // task audio sul CORE 0 (l'emulazione sta sul core 1): l'audio si autoregola
    // sul DMA a 32kHz e non pesa piu' sul budget del frame.
    if (audio_ok) {
        // ⭐ esito CONTROLLATO: lo stack di un task non ha ripiego in PSRAM, e
        // una create fallita in silenzio accusa la cosa sbagliata
        // ([[feedback_stack_task_prenotato_per_primo]]).
#if BT_PROF
        void *aud_arg = (void *)&pf.aud;
#else
        void *aud_arg = nullptr;
#endif
        if (xTaskCreatePinnedToCore(bt_audio_task, "bt_audio", 8192,
                                    aud_arg, 5, nullptr, 0) != pdPASS)
            audio_ok = false;
    }
    if (!audio_ok) {
        char m[64];
        snprintf(m, sizeof m, TR("AUDIO KO - RAM INTERNA LIBERA %luK, MAX %luK", "AUDIO KO - FREE INTERNAL RAM %luK, MAX %luK"),
                 (unsigned long)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                 (unsigned long)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
        bt_text_direct(40, LCD_V_RES / 2 + 80, m, 0xF800, 3);
        vTaskDelay(pdMS_TO_TICKS(4000));
    }

    // ---- E SOLO ORA IL FRAMEBUFFER (spostato qui il 2026-08-13) ----------
    // ⛔⛔⛔ Stava PRIMA di tutto, e il commento che lo accompagnava aveva
    // previsto il difetto con parole sue: «prendere altri 112KB di interna per
    // fb potrebbe lasciare a secco i buffer DMA dell'I2S -> audio morto in modo
    // difficile da diagnosticare». E' successo davvero, su Ghouls, il
    // 2026-08-13: audio sparito senza che nessuno avesse toccato il suo codice,
    // solo perche' i giochi aggiunti al binario avevano consumato qualche KB di
    // globali. La cura non e' alzare il margine, e' l'ORDINE: il framebuffer un
    // ripiego in PSRAM ce l'ha (si perde velocita'), le tabelle FM e i buffer
    // DMA dell'I2S no ([[feedback_audio_muto_e_ram_interna]]).
    free_int_kb = heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024;
    const size_t need_kb = fb_sz / 1024 + 48;      // fb + margine per stack/driver
    if (free_int_kb > need_kb)
        fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    fb_internal = (fb != nullptr);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    gamebuf  = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    if (!fb || !gamebuf) { esp_restart(); }
    memset(fb, 0, fb_sz); memset(gamebuf, 0, gb_sz);
#if BT_STATS
    panelbuf = (uint16_t *)heap_caps_aligned_alloc(128, pb_sz, MALLOC_CAP_SPIRAM);
    if (!panelbuf) { esp_restart(); }
    memset(panelbuf, 0, pb_sz);
#endif

    // Pulizia PRIMA di entrare nel ciclo: il gioco occupa 784x588 a (120,6) e
    // NON copre tutto lo schermo, mentre la scritta "carico da SD..." partiva da
    // x=60 — la parte a sinistra restava visibile nel bordo. Col pannello a
    // num_fbs=1 quello che si scrive resta finche' non lo si cancella.
    lcd.clear_fb_black();
#if BT_PROF
    // una volta sola, dopo tutte le allocazioni: prende il lock dell'heap
    pf.lib_kb = (uint32_t)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024);
#endif

    uint32_t us_cpu = 0, us_bg = 0, us_spr = 0, us_txt = 0, us_scale = 0, us_flush = 0;
    uint32_t us_tot = 0, frames = 0, fps10 = 0, fcount = 0;
    int64_t  t_fps = esp_timer_get_time(), t_show = 0;
    int64_t  start_held_since = 0;          // START tenuto -> torna al menu
    BtStats  st = {};
    (void)us_tot; (void)t_show; (void)st;   // usati solo con BT_STATS

    for (;;) {
        const int64_t t0 = esp_timer_get_time();
        w_pal = w_spr = w_bg = w_tx = 0;

        bt_read_inputs();                    // gamepad -> IN0/IN1 (active low)
        bt_run_frame();
        const int64_t t1 = esp_timer_get_time();

        bt_build_palette();
#if BT_PROF
        const int64_t t1p = esp_timer_get_time();
#endif
        if (bgon) bt_render_bg(); else memset(fb, 0, (size_t)BT_W * BT_H * 2);
        const int64_t t2 = esp_timer_get_time();
        if (objon) bt_render_sprites();
        const int64_t t3 = esp_timer_get_time();
        if (chon) bt_render_text();
        bt_draw_vol_bar();                   // barra volume verde (solo in vol mode)
#if BT_SNDDIAG
        // due righe in fondo all'immagine, DENTRO fb: vengono scalate col gioco.
        // Usano i valori del frame precedente (medie mobili) — va benissimo.
        // us = tempo totale del frame, budget 16767: se lo supera, produciamo
        // meno di 32000 campioni/s e l'I2S ripete il buffer = rumore continuo.
        {
            char d[40];
            const uint32_t us_frame = us_cpu + us_bg + us_spr + us_txt
                                    + us_scale + us_flush;
            // CUMULATIVI, non al secondo: il Z80 sonoro programma i chip una
            // volta sola all'avvio, quindi un contatore al secondo tornava a 0
            // e sembrava "non scrive mai". Errore mio della misura precedente.
            snprintf(d, sizeof(d), "YMW%lu IRQ%lu LAT%02X ST%02X",
                     (unsigned long)c_ymw, (unsigned long)c_irq, soundlatch,
                     ym[0] ? ym2203_read(ym[0], 0) : 0);
            bt_diag_text(2, BT_H - 18, d);
            snprintf(d, sizeof(d), "sPC%04X us%lu f%lu.%lu %s",
                     cpu[1].PC.W, (unsigned long)us_frame,
                     (unsigned long)(fps10 / 10), (unsigned long)(fps10 % 10),
                     audio_ok ? "A" : "-");
            bt_diag_text(2, BT_H - 9, d);
        }
#endif
        const int64_t t4 = esp_timer_get_time();
        bt_scale();
        const int64_t t5 = esp_timer_get_time();
        bt_flush_game();                 // in fase 2 NON lo misuravo: ~9000us
        const int64_t t6 = esp_timer_get_time();   // invisibili nel totale
#if BT_PROF
        // PPA bloccante: qui ha gia' finito, la banda del pannello e' libera
        bt_prof_tick(pf, (uint32_t)(t1 - t0), (uint32_t)(t1p - t1), (uint32_t)(t2 - t1p),
                     (uint32_t)(t3 - t2), (uint32_t)(t4 - t3), (uint32_t)(t6 - t4));
        bt_prof_disegna(pf);
#endif

        // media mobile leggera (le misure singole ballano troppo per leggerle)
        us_cpu   = (us_cpu   * 7 + (uint32_t)(t1 - t0)) >> 3;
        us_bg    = (us_bg    * 7 + (uint32_t)(t2 - t1)) >> 3;
        us_spr   = (us_spr   * 7 + (uint32_t)(t3 - t2)) >> 3;
        us_txt   = (us_txt   * 7 + (uint32_t)(t4 - t3)) >> 3;
        us_scale = (us_scale * 7 + (uint32_t)(t5 - t4)) >> 3;
        us_flush = (us_flush * 7 + (uint32_t)(t6 - t5)) >> 3;
        // ORA il totale comprende davvero tutto il frame
        us_tot = us_cpu + us_bg + us_spr + us_txt + us_scale + us_flush;

        frames++; fcount++;
        if (esp_timer_get_time() - t_fps >= 1000000) {
            fps10 = frames * 10;                 // frame nell'ultimo secondo x10
            frames = 0; t_fps = esp_timer_get_time();
        }


#if BT_STATS
        // ---- banda numeri: congelata, riaggiornata 2 volte al secondo ----
        if (esp_timer_get_time() - t_show >= 500000) {
            t_show = esp_timer_get_time();
            st.tot = us_tot; st.cpu = us_cpu; st.bg = us_bg; st.spr = us_spr;
            st.txt = us_txt; st.scale = us_scale; st.flush = us_flush;
            st.fps10 = fps10; st.bmain = us_bench_main; st.bsnd = us_bench_snd;
            st.pc0 = cpu[0].PC.W; st.pc1 = cpu[1].PC.W;
            st.bank = bank_base / 0x4000; st.lay = screen_layout ? 1 : 0;
            st.wpal = w_pal; st.wspr = w_spr; st.wbg = w_bg; st.wtx = w_tx;
            bt_draw_panel(st);
            bt_flush_panel();            // fuori dal conteggio: 2 volte al secondo
        }
#else
        (void)us_cpu; (void)us_bg; (void)us_spr; (void)us_txt;
        (void)us_scale; (void)us_flush; (void)fps10;
        (void)us_bench_main; (void)us_bench_snd;
#endif

        // USCITA: START TENUTO 3 SECONDI. Non piu' la semplice pressione di
        // FIRE/START — ora sono i pulsanti del gioco (attacco e start partita).
        // Stessa convenzione di Space Ace / Dragon's Lair.
        if (bt_get_buttons() & B_START) {
            if (!start_held_since) start_held_since = esp_timer_get_time();
            else if (esp_timer_get_time() - start_held_since >= 3000000) break;
        } else start_held_since = 0;

        // PACING A TEMPO, SEMPRE. Avevo lasciato che fosse l'audio a dare il
        // tempo (audio_pce_write e' bloccante), ma era fragile: se l'I2S non
        // parte, `i2s_tx_handle` e' nullo e la write **torna subito** invece di
        // bloccare -> niente orologio, gioco a briglia sciolta. Il timer non
        // litiga con l'audio: se la write ha gia' consumato il frame, qui non
        // si aspetta nulla.
        const int64_t due = t0 + FRAME_US;
        int64_t left = due - esp_timer_get_time();
        if (left > 2000) vTaskDelay(pdMS_TO_TICKS((left - 1000) / 1000));
        while (esp_timer_get_time() < due) { /* rifinitura */ }
        if ((fcount & 63) == 0) vTaskDelay(1);   // respiro per il watchdog
    }

    lcd.clear_fb_black();
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

void blktiger_start(void)
{
    // stack generoso: il core FM (fase 4) e i render ricorsivi sforano i 4KB
    // classici — lezione del task emulazione dello SPINNERINO.
    xTaskCreatePinnedToCore(bt_task, "blktiger", 16384, nullptr, 5, nullptr, 1);
}

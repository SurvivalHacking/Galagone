// ============================================================================
// hyperspt.cpp — Hyper Sports (Konami 1984) su CABINATONE. FASE 2.
//
// SCOPO: far girare main M6809 + video (tile+sprite) + input e mostrare
// l'ATTRACT a schermo. Audio = STUB (fase 3: Z80 + SN76489 + DAC + VLM5030).
//
// Hardware (src/mame/konami/hyperspt.cpp, MAME master):
//   main   M6809 @ 1.536 MHz (Konami-1, ROM gia' pre-decifrata offline)
//   video  256x224, ~60.6 Hz, ROT0 (orizzontale) — come Black Tiger
//   sound  Z80 + SN76489 + DAC + VLM5030   (NON emulato in fase 2)
//
// INFRASTRUTTURA (geometria/PPA/scale/flush/SD/task) COPIATA da blktiger.cpp:
// il gioco e' anch'esso 256x224 ROT0, quindi geometria e PPA sono IDENTICI.
//
// ROM/grafica: NON compilate nel firmware. Stanno su SD in /sdcard/hyperspt/,
// prodotte offline dal converter Python (grafica gia' a 1 byte/pixel 4bit,
// palette gia' RGB565 LE, PROM gia' risolte in char_lut/sprite_lut).
//
// START tenuto 3s = torna al menu boot (esp_restart).
// ============================================================================
#include <Arduino.h>
#include "lingua.h"   // TR(): scritta di caricamento in italiano / inglese
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_cache.h"
// PPA = acceleratore hardware del P4 (scale/rotate/mirror): stessa scala di
// blktiger, 256x224 -> 784x588.
#if __has_include("driver/ppa.h")
  #include "driver/ppa.h"
  #define HS_HAS_PPA 1
#else
  #define HS_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "sd_rom.h"
#include "input_bt.h"
#include "font8x8.h"
#include "hyperspt.h"

// Core M6809 (C puro, guardie __cplusplus presenti). Il core stesso e' compilato
// dal wrapper root m6809_core.c. Le sue tre callback sono GLOBALI senza contesto:
// da quando c'e' un SECONDO gioco 6809 (Hyper Olympic) non si definiscono piu'
// qui — si registrano con m6809_bus_set(), come per il core Z80 (z80_bus).
#include "cpus/m6809/m6809.h"
#include "m6809_bus.h"

// FASE 3 — AUDIO. Sound CPU Z80 (core Marat Fayzullin via z80_bus), SN76489A +
// DAC 8-bit. VLM5030 (voce) = STUB. Il core Z80 dichiara callback GLOBALI senza
// contesto: si passano via z80_bus_set() (come blktiger). audio_pce = codec
// ES8311/I2S (audio_pce_write BLOCCANTE = autoclock a 32kHz sul core 0).
#include "cpus/z80/Z80.h"
#include "z80_bus.h"
#include "audio_pce.h"
// FASE 3 — VOCE. VLM5030 (Sanyo LPC) portato da MAME in hs_vlm.{cpp,h}.
#include "hs_vlm.h"

extern jd9165_lcd lcd;

// bit gamepad (come blktiger.cpp / input_bt.cpp)
#define B_LEFT  0x01
#define B_RIGHT 0x02
#define B_UP    0x04
#define B_DOWN  0x08
#define B_FIRE  0x10
#define B_START 0x20
#define B_COIN  0x40
#define B_EXTRA 0x80

// ---------------------------------------------------------------- geometria
// (identica a blktiger: 256x224 nativo -> 784x588 4:3 centrato)
#define HS_W        256
#define HS_H        224
#define GW          784
#define GH          588
#define HS_OX       ((LCD_H_RES - GW) / 2)   // 120
#define HS_OY       ((LCD_V_RES - GH) / 2)   // 6

// PRIMA RIGA VISIBILE: MAME set_visarea vertico 16..239 (righe 2*8..30*8-1).
// Il layer BG (senza scroll verticale) e gli sprite (sy = 240-Y) sono in
// coordinate QUADRO: la riga 0 di fb corrisponde alla riga 16 del quadro.
#define HS_YOFF     16

// PACING VIDEO: refresh REALE = 60 Hz (MAME set_refresh_hz(60), NON 60.6).
// M6809 a 1.536 MHz -> 1536000/60 = 25600 cicli/frame.
#define FRAME_US        16667       // 1e6 / 60
#define HS_CYC_FRAME    25600       // 1536000 / 60

// (Il sound Z80 @ 3.579545 MHz non e' piu' ritmato dal frame: gira nel task audio
//  agganciato al clock a 32kHz, 111.86 cicli/campione. Vedi hs_render_audio.)

// ------------------------------------------------------------------- memoria
// RAM emulata $0000-$3FFF in un blocco contiguo (sprite/scroll/vram/color/
// wram/nvram sono tutte sotto-regioni qui dentro). ALLOCATA a runtime (non
// statica): in questo binario convivono piu' emulatori e un array statico
// occuperebbe RAM INTERNA sempre. INTERNA perche' caldissima.
#define HS_RAM_SZ   0x4000                    // $0000-$3FFF

static uint8_t *hs_ram      = nullptr;        // $0000-$3FFF (INTERNA)
static uint8_t *hs_main_raw = nullptr;        // $4000-$FFFF letture DATO  48K PSRAM
static uint8_t *hs_main_dec = nullptr;        // $4000-$FFFF fetch OPCODE  48K PSRAM
static uint8_t *gfx_chars   = nullptr;        // 1024 tile 8x8 4bpp   64K  PSRAM
static uint8_t *gfx_sprites = nullptr;        // 512 sprite 16x16 4bpp 128K PSRAM
static uint8_t *gfx_audio   = nullptr;        // audio.bin (fase 3)   16K  PSRAM
static uint8_t *gfx_vlm     = nullptr;        // vlm.bin  SPEECH ROM   8K  PSRAM

// puntatori dentro hs_ram (sotto-regioni della mappa)
#define VRAM_OFF    0x2000                     // codici tile   $2000-$27FF
#define CRAM_OFF    0x2800                     // attributi     $2800-$2FFF
#define SPR_OFF     0x1000                     // sprite RAM    $1000-$10BF (48*4)
#define SCROLL_OFF  0x10C0                     // scroll RAM    $10C0-$10FF (32*2)

// palette / lookup (piccoli: statici, ~576 byte, non incidono sulla RAM interna)
static uint16_t pal565[32];                    // RGB565 LE, copia diretta da SD
static uint8_t  char_lut[256];                 // PROM tile   (color<<4)|px
static uint8_t  sprite_lut[256];               // PROM sprite (color<<4)|px

// registri hardware (I/O)
static volatile uint8_t hs_irq_enable = 0;     // LS259 $1487 bit7
static volatile uint8_t hs_flipscreen = 0;     // LS259 $1480 bit0 (memorizzato)
static volatile uint8_t hs_sound_latch = 0;    // $1500 (per fase 3)

// DIP di default. DSW1=0xFF, DSW2=0x40 (come da spec; 0xFF se il boot si blocca).
static uint8_t hs_dsw1 = 0xFF;
static uint8_t hs_dsw2 = 0x40;

// porte input composte ogni frame (ACTIVE-LOW: 1 = non premuto)
static volatile uint8_t hs_in_system = 0xFF;   // $1680
static volatile uint8_t hs_in_p1p2   = 0xFF;   // $1681

static m6809_state hs_cpu;

// ------------------------------------------------------ FASE 3: stato sonoro
// Sound CPU Z80 + la sua RAM 4KB ($4000-$4FFF). gfx_audio (16KB, gia' caricato
// in fase 2) e' la ROM audio $0000-$3FFF. Tutte queste variabili sono scritte
// dal task emulazione (core 1) e lette/aggiornate dal task audio (core 0): come
// blktiger sono scritture di byte/interi (niente cambi di puntatore) -> ok.
static Z80              hs_snd_cpu;               // sound CPU (unico Z80)
static uint8_t         *hs_snd_ram = nullptr;     // $4000-$4FFF (4KB, INTERNA)
static volatile uint8_t hs_sn_latch = 0;          // byte latchato da $E001
static volatile int     hs_dac_sample = 0;        // ultimo campione DAC ($E000), -128..127
static volatile uint8_t hs_snd_irq_pending = 0;   // pulse da LS259 $1481 (bit1)
static volatile uint32_t hs_snd_cycles = 0;       // cicli Z80 accumulati (timer $8000)
static bool             hs_audio_ok = false;      // I2S+SN pronti

// registri/stato SN76489A (UN chip; portato dal donatore hyperolympic — vedi
// sotto). ch 0..2 = toni, ch 3 = rumore. volume 0..15 (15 = spento).
static int      hs_sn_period[4]     = { 0, 0, 0, 0 };   // period 10-bit (ch0-2 toni)
static int      hs_sn_volume[4]     = { 15, 15, 15, 15 };
static int      hs_sn_min_volume[4] = { 15, 15, 15, 15 };
static int      hs_sn_hold[4]       = { 0, 0, 0, 0 };
static int64_t  hs_sn_phase[4]      = { 0, 0, 0, 0 };   // accumulatore di fase (reload = 512000*period)
static int      hs_sn_toggle[4]     = { 1, 1, 1, 1 };
static uint8_t  hs_sn_latch_reg     = 0;          // registro selezionato (0..7)
static uint8_t  hs_sn_noise_ctrl    = 0;          // registro 6: bit0-1 rate, bit2 white/periodic
static uint32_t hs_sn_noise_lfsr    = 0x8000;     // LFSR (feedbackmask 0x10000, init != 0)

// buffer audio (alloc a runtime in hs_audio_init)
static int32_t *hs_sndbuf  = nullptr;             // mono INT32 (mix di lavoro)
static int16_t *hs_aud_out = nullptr;             // stereo INT16 per l'I2S
// stato DAC AC-coupled (come il donatore: evita il fischio della componente DC)
static int      hs_dac_last = 0;
static int      hs_dac_env  = 0;

// ------------------------------------------------------------------- video
static uint16_t *fb      = nullptr;            // 256x224 RGB565 (render nativo)
static uint16_t *gamebuf = nullptr;            // 784x588 RGB565 (scalato, blittato)
static size_t   fb_sz, gb_sz;

#if HS_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
#endif
static bool  ppa_ok = false;
static bool  ppa_direct = false;
static void *panel_fb = nullptr;
static bool  fb_internal = false;

// ============================================================ callback M6809
// Il core non passa contesto utile: usiamo lo stato globale del modulo. Sono
// STATICHE e vengono registrate con m6809_bus_set() in hs_task (prima erano le
// definizioni globali del core: con due giochi 6809 nel binario darebbero
// simbolo duplicato in link). Vedi mappa memoria in cima al file.
//
// rd: $4000+ = main_raw ; I/O intercettati; resto = hs_ram
// op: $4000+ = main_dec (Konami-1); resto = rd
// wr: I/O intercettati; $1000-$3FFF = hs_ram; $4000+ = ROM (ignora)
static uint8_t hs_m6809_read(m6809_state *s, uint16_t a)
{
    (void)s;
    if (a >= 0x4000) return hs_main_raw[a - 0x4000];
    // --- I/O intercettato PRIMA del fallback RAM ---
    if (a == 0x1400) return 0x00;                       // watchdog (read=0)
    if (a >= 0x1480 && a <= 0x1487) return 0x00;        // LS259 (write-only)
    if (a == 0x1500) return 0x00;                       // sound latch (write-only)
    if (a == 0x1600) return hs_dsw2;                    // DSW2
    if (a == 0x1680) return hs_in_system;               // SYSTEM (coin/start)
    if (a == 0x1681) return hs_in_p1p2;                 // P1_P2
    if (a == 0x1682) return 0xFF;                       // P3_P4 (non cablato)
    if (a == 0x1683) return hs_dsw1;                    // DSW1
    return hs_ram[a];                                   // $0000-$3FFF RAM
}

static uint8_t hs_m6809_read_opcode(m6809_state *s, uint16_t a)
{
    if (a >= 0x4000) return hs_main_dec[a - 0x4000];    // Konami-1 decifrato
    return hs_m6809_read(s, a);
}

static void hs_m6809_write(m6809_state *s, uint16_t a, uint8_t v)
{
    (void)s;
    if (a >= 0x4000) return;                            // ROM: ignora
    if (a == 0x1400) return;                            // watchdog: ignora
    if (a >= 0x1480 && a <= 0x1487) {                   // LS259 latch
        const uint8_t bit = a & 0x07, val = v & 1;
        if      (bit == 7) { hs_irq_enable = val; if (!val) hs_cpu.irq_pending = 0; }
        else if (bit == 0) { hs_flipscreen = val; }
        // FASE 3: bit1 ($1481) = SOUND IRQ trigger (MAME q_out_cb<1> ->
        // sh_irqtrigger). Fronte a 1 = pulse: arma l'IRQ del sound Z80, che
        // hs_run_frame inietta (RST38) alla prima fetta con IFF_1 attivo.
        else if (bit == 1) { if (val) hs_snd_irq_pending = 1; }
        // altri bit (coin counter, ecc.) ignorati in fase 2
        return;
    }
    if (a == 0x1500) { hs_sound_latch = v; return; }    // sound latch (fase 3)
    hs_ram[a] = v;                                       // sprite/scroll/vram/color/wram/nvram
}

static const M6809Bus hs_m6809_bus = { hs_m6809_read, hs_m6809_write, hs_m6809_read_opcode };

// ============================================================ testo (errori)
static void hs_text_in(uint16_t *dst, int dw, int dh,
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

// testo blittato direttamente sul pannello (schermate di caricamento/errore).
// Buffer INTERNO: la PSRAM scritta dalla CPU e riletta dal DMA si vede nera se
// non sincronizzata (lezione ace_text/blktiger).
static void hs_text_direct(int x, int y, const char *s, uint16_t fg, int SC)
{
    const int n = (int)strlen(s);
    const int W = n * 8 * SC, H = 8 * SC;
    if (W <= 0 || x + W > LCD_H_RES) return;
    uint16_t *buf = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_INTERNAL);
    if (!buf) return;
    memset(buf, 0, (size_t)W * H * 2);
    hs_text_in(buf, W, H, 0, 0, s, fg, SC);
    lcd.lcd_draw_bitmap(x, y, x + W, y + H, buf);
    heap_caps_free(buf);
}

static void hs_fatal(const char *msg)
{
    lcd.clear_fb_black();
    hs_text_direct(60, 200, TR("HYPER SPORTS - ERRORE", "HYPER SPORTS - ERROR"), 0xF800, 4);
    hs_text_direct(60, 280, msg, 0xFFFF, 2);
    hs_text_direct(60, 340, TR("Lanciare il converter e copiare", "Run the converter and copy"), 0x8C51, 2);
    hs_text_direct(60, 370, TR("la cartella hyperspt in /hyperspt/ sulla SD.", "the hyperspt folder to /hyperspt/ on the SD."), 0x8C51, 2);
    hs_text_direct(60, 430, TR("FIRE = torna al menu", "FIRE = back to menu"), 0xFFE0, 2);
    uint8_t prev = bt_get_buttons();
    for (;;) {
        uint8_t b = bt_get_buttons(), e = b & ~prev; prev = b;
        if (e & (B_FIRE | B_START)) break;
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    esp_restart();
}

// ============================================================ caricamento SD
static bool hs_load_all(char *err, size_t errlen)
{
    if (!sd_mount_ready()) { snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED")); return false; }

    // buffer grossi in PSRAM (alloc a runtime)
    struct { uint8_t **dst; const char *path; size_t n; } F[] = {
        { &hs_main_raw, "/sdcard/hyperspt/main_raw.bin",  49152      },
        { &hs_main_dec, "/sdcard/hyperspt/main_dec.bin",  49152      },
        { &gfx_chars,   "/sdcard/hyperspt/chars.bin",     65536      },
        { &gfx_sprites, "/sdcard/hyperspt/sprites.bin",   131072     },
        { &gfx_audio,   "/sdcard/hyperspt/audio.bin",     16384      }, // fase 3
        { &gfx_vlm,     "/sdcard/hyperspt/vlm.bin",       8192       }, // SPEECH ROM VLM5030
    };
    for (unsigned i = 0; i < sizeof(F) / sizeof(F[0]); i++) {
        *F[i].dst = (uint8_t *)heap_caps_malloc(F[i].n, MALLOC_CAP_SPIRAM);
        if (!*F[i].dst) { snprintf(err, errlen, TR("PSRAM ESAURITA (%s)", "PSRAM FULL (%s)"), F[i].path); return false; }
        if (sd_read_exact(F[i].path, *F[i].dst, F[i].n) != F[i].n) {
            snprintf(err, errlen, TR("MANCA/ERRATO %s", "MISSING/BAD %s"), F[i].path);
            return false;
        }
    }

    // palette (64 byte = 32 x RGB565 LE) e le due LUT PROM (256 byte l'una)
    if (sd_read_exact("/sdcard/hyperspt/palette.bin",     pal565,     sizeof(pal565))     != sizeof(pal565))
        { snprintf(err, errlen, TR("MANCA/ERRATO palette.bin", "MISSING/BAD palette.bin"));     return false; }
    if (sd_read_exact("/sdcard/hyperspt/char_lut.bin",    char_lut,   sizeof(char_lut))   != sizeof(char_lut))
        { snprintf(err, errlen, TR("MANCA/ERRATO char_lut.bin", "MISSING/BAD char_lut.bin"));    return false; }
    if (sd_read_exact("/sdcard/hyperspt/sprite_lut.bin",  sprite_lut, sizeof(sprite_lut)) != sizeof(sprite_lut))
        { snprintf(err, errlen, TR("MANCA/ERRATO sprite_lut.bin", "MISSING/BAD sprite_lut.bin"));  return false; }
    return true;
}

// ============================================================ render: BG
// Tilemap 64x32 (512x256). VRAM=$2000 codici, CRAM=$2800 attributi.
//   code  = videoram[i] + ((colorram[i]&0x80)<<1) + ((colorram[i]&0x40)<<3)  (0..0x3FF)
//   color = colorram[i] & 0x0F
//   flipx = colorram[i] & 0x10 ; flipy = colorram[i] & 0x20   (MAME get_tile_info)
// Scroll PER-RIGA orizzontale da $10C0: scrollx[row] = ram[row*2] | ((ram[row*2+1]&1)<<8).
// Nessuno scroll verticale (HS_YOFF fisso). Pixel 4bit; pen finale nelle 16
// entry ALTE della palette: pen = (char_lut[(color<<4)|px] | 0x10) & 0x1F.
static void hs_render_bg(void)
{
    const uint8_t *videoram = hs_ram + VRAM_OFF;
    const uint8_t *colorram = hs_ram + CRAM_OFF;
    const uint8_t *scroll   = hs_ram + SCROLL_OFF;

    for (int y = 0; y < HS_H; y++) {
        const int bgy  = y + HS_YOFF;                 // 16..239, niente scroll Y
        const int trow = (bgy >> 3) & 31;
        const int ty   = bgy & 7;
        const int scx  = scroll[trow * 2] | ((scroll[trow * 2 + 1] & 1) << 8);
        uint16_t *dst  = fb + (size_t)y * HS_W;

        for (int x = 0; x < HS_W; x++) {
            const int gx   = (x + scx) & 511;
            const int tcol = (gx >> 3) & 63;
            const int tx   = gx & 7;
            const int idx  = trow * 64 + tcol;
            const uint8_t v = videoram[idx];
            const uint8_t a = colorram[idx];
            const int code  = (v + ((a & 0x80) << 1) + ((a & 0x40) << 3)) & 0x3FF;
            const int color = a & 0x0F;
            const int src_r = (a & 0x20) ? (7 - ty) : ty;   // flipy
            const int src_c = (a & 0x10) ? (7 - tx) : tx;   // flipx
            const uint8_t px = gfx_chars[(size_t)code * 64 + src_r * 8 + src_c] & 0x0F;
            const uint8_t pen = (char_lut[(color << 4) | px] | 0x10) & 0x1F;
            dst[x] = pal565[pen];
        }
    }
}

// ============================================================ render: sprite
// 48 sprite, 4 byte l'uno in $1000-$10BF. Ordine (MAME draw_sprites hyperspt):
//   b0 = attr  (color b0-3, bank b5, flipx=~b6, flipy=b7)
//   b1 = Y     (sy = 240 - Y, coordinate quadro)
//   b2 = code  (+ 8*(attr&0x20) = +0x100 se bank)
//   b3 = X
// pen sprite = sprite_lut[(color<<4)|px] & 0x1F (16 entry BASSE); px==0 = trasp.
// MAME scorre dal fondo verso 0: l'entry 0 finisce sopra le altre -> stesso qui.
static inline void hs_draw_sprite(int code, int color, int basex, int fb_y,
                                  bool flipx, bool flipy)
{
    const uint8_t *sp = gfx_sprites + (size_t)code * 256;
    const uint16_t *cp = pal565;                          // 16 entry basse
    for (int py = 0; py < 16; py++) {
        const int dyf = fb_y + py;
        if (dyf < 0 || dyf >= HS_H) continue;
        const int ry = flipy ? (15 - py) : py;
        const uint8_t *row = sp + ry * 16;
        uint16_t *dst = fb + (size_t)dyf * HS_W;
        for (int px = 0; px < 16; px++) {
            const int dxf = basex + px;
            if (dxf < 0 || dxf >= HS_W) continue;
            const int rx = flipx ? (15 - px) : px;
            const uint8_t v = row[rx] & 0x0F;
            if (v == 0) continue;                          // pen 0 = trasparente
            dst[dxf] = cp[sprite_lut[(color << 4) | v] & 0x1F];
        }
    }
}

static void hs_render_sprites(void)
{
    const uint8_t *spr = hs_ram + SPR_OFF;
    for (int offs = 0xC0 - 4; offs >= 0; offs -= 4) {
        const uint8_t attr = spr[offs + 0];
        const int code  = (spr[offs + 2] + 8 * (attr & 0x20)) & 0x1FF;
        const int color = attr & 0x0F;
        const bool flipx = !(attr & 0x40);                // ~b6
        const bool flipy =  (attr & 0x80);
        const int sx   = spr[offs + 3];
        const int sy_q = 240 - spr[offs + 1];             // coordinate quadro
        const int fb_y = sy_q - HS_YOFF;                  // riga in fb

        // scarto rapido se completamente fuori (verticale)
        if (fb_y <= -16 || fb_y >= HS_H) continue;
        hs_draw_sprite(code, color, sx, fb_y, flipx, flipy);
        // wrap orizzontale Konami: seconda copia a sx-256 (mostra solo i pixel
        // che rientrano nel bordo sinistro; il clip in hs_draw_sprite fa il resto)
        hs_draw_sprite(code, color, sx - 256, fb_y, flipx, flipy);
    }
}

// ============================================================ input
// SYSTEM($1680): b0 COIN1, b1 COIN2, b3 START1, b4 START2  (CONFERMATI: coin b0,
//   start b3 — nota: START1 e' bit3, non bit0, per hyperspt).
// P1_P2($1681): b0 = P1 BUTTON3, b1 = P1 BUTTON2, b2 = P1 BUTTON1 (b4-b6 = P2).
//   ⭐ CHI E' CHI — ricavato dal ROM decifrato (2026-07-25), non piu' dedotto:
//     - $4531 salva le porte complementate (1 = premuto) in <$10/<$13/<$16 (DP=$30),
//       con lo storico; $4F8A/$4FA1 sono gli helper per giocatore: U = $3030 + 3*n,
//       e $4FA1 restituisce il FRONTE (`LDA 2,U ; ORA 1,U ; COMA ; ANDA ,U`).
//     - i chiamanti mascherano con **#$05 = bit0|bit2** per la CORSA (i due tasti
//       testati sempre insieme: $6680, $68B9, $720D, $7458, $9AC7...) e con
//       **#$02 = bit1 da solo** per l'AZIONE ($68EC, $692F, $61B5, $6262...).
//   => AZIONE = BUTTON2 (bit1); CORSA = BUTTON3 (bit0) + BUTTON1 (bit2).
//   Stessa convenzione di Hyper Olympic (stesso pannello Konami): comandi allineati.
// Tutto ACTIVE-LOW: si parte da 0xFF e si azzerano i bit premuti.
static void hs_read_inputs(void)
{
    const uint8_t b = bt_get_buttons();
    uint8_t sys = 0xFF, p1 = 0xFF;

    if (b & B_COIN)  sys &= ~0x01;      // COIN1
    if (b & B_START) sys &= ~0x08;      // START1 (bit3 su hyperspt)

    if (b & B_LEFT)             p1 &= ~0x04;   // P1 BUTTON1 = CORSA  (bit2)
    if (b & B_RIGHT)            p1 &= ~0x01;   // P1 BUTTON3 = CORSA  (bit0)
    if (b & (B_FIRE | B_EXTRA)) p1 &= ~0x02;   // P1 BUTTON2 = AZIONE (bit1)

    hs_in_system = sys;
    hs_in_p1p2   = p1;
}

// ============================================================ SN76489A
// PORTATO dal donatore hyperolympic (stessa famiglia Konami Track&Field):
//   - registri/latch: hyperolympic::sn76489_write (hyperolympic.cpp ~riga 396)
//   - render:         Audio::sn76489_render_buffer (audio.cpp ~riga 835)
// Ridotto a UN chip (hyperspt ne ha uno solo) e reso standalone SOMMANTE.
//
// ⭐ SN_INC (incremento del contatore di fase per campione). Nel donatore vale
// 22 per hyperolympic a 24kHz (audio.cpp:844-855, "Hyper Olympic only sn_inc=22").
// Qui il rate e' 32000: per conservare la STESSA intonazione scalo linearmente
// (pitch = Fs*inc/period), quindi inc = 22 * 32000/24000 = ~29. VALORE DA
// RIVEDERE all'ascolto (vedi report): se la musica e' calante alzarlo, se
// crescente abbassarlo. Il clock SN vero e' 14.318181MHz/8 = 1.789772 MHz.
// Virgola fissa ESATTA (MAME sound/sn76496.cpp): f_tono = clock/(32*N), clock =
// 14.318181MHz/8 = 1.789.772 Hz. Phase accumulator a Fs=32000: si sottrae `clock`
// per campione e si ricarica con 16*Fs*N = 512000*N (toni: 2 toggle/ciclo; rumore:
// 1 shift per scadenza). Il vecchio counter/INC=16 era ~4.6x = 2.2 ottave troppo
// alto (donatore INC=22@24k incluso, stesso errore).
#define HS_SN_CLK    1789772           // decremento per campione
#define HS_SN_RELOAD 512000            // 16*Fs (Fs=32000); reload = HS_SN_RELOAD * period

// Scrittura di un byte al chip SN76489A (da $E002 sul latch di $E001).
// reg 0/2/4 = period tono (10 bit), 1/3/5/7 = volume, 6 = controllo rumore.
static void hs_sn76489_write(uint8_t data)
{
    uint8_t reg;
    if (data & 0x80) hs_sn_latch_reg = reg = (data >> 4) & 0x07;  // byte di LATCH
    else             reg = hs_sn_latch_reg;                        // byte di DATO
    const int ch = reg >> 1;

    if (reg & 1) {                            // VOLUME (0..15, 15 = spento)
        const uint8_t v = data & 0x0F;
        hs_sn_volume[ch] = v;
        hs_sn_min_volume[ch] = v;
        if (v < 15) hs_sn_hold[ch] = 6;
    } else if (reg == 6) {                    // controllo RUMORE (3 bit)
        hs_sn_noise_ctrl = data & 0x07;
        hs_sn_noise_lfsr = 0x8000;            // il SN resetta il LFSR a ogni scrittura reg6
    } else {                                  // period TONO (ch 0/1/2)
        if (data & 0x80) hs_sn_period[ch] = (hs_sn_period[ch] & 0x3F0) | (data & 0x0F);        // 4 bit bassi
        else             hs_sn_period[ch] = (hs_sn_period[ch] & 0x00F) | ((data & 0x3F) << 4);  // 6 bit alti
    }
}

// SOMMA n campioni mono. Toni ch0-2 (onda quadra), rumore ch3 (LFSR 17 bit,
// tap bit2^bit3 -> bit16, da sn76496.cpp). volume 15 = spento.
static void hs_sn_render_add(int32_t *dst, int n)
{
    // volumi con "hold" (tiene il volume alto qualche campione dopo la scrittura
    // per non tagliare gli attacchi delle note)
    int vol[4];
    for (int c = 0; c < 4; c++) {
        if (hs_sn_hold[c] > 0) {
            vol[c] = hs_sn_min_volume[c];
            hs_sn_hold[c]--;
            if (hs_sn_hold[c] == 0) hs_sn_min_volume[c] = hs_sn_volume[c];
        } else {
            vol[c] = hs_sn_volume[c];
            hs_sn_min_volume[c] = hs_sn_volume[c];
        }
    }
    // period del rumore (reg6): 32/64/128 (rate fissi) oppure period del canale 2 x2
    int nper = ((hs_sn_noise_ctrl & 3) == 3) ? (hs_sn_period[2] << 1)
                                             : (1 << (5 + (hs_sn_noise_ctrl & 3)));
    if (nper <= 0) nper = 1;

    for (int i = 0; i < n; i++) {
        int32_t sample = 0;
        for (int c = 0; c < 3; c++) {                 // toni
            const int period = hs_sn_period[c];
            if (vol[c] < 15 && period > 0) {
                hs_sn_phase[c] -= HS_SN_CLK;
                while (hs_sn_phase[c] <= 0) {
                    hs_sn_phase[c] += (int64_t)HS_SN_RELOAD * period;
                    hs_sn_toggle[c] = -hs_sn_toggle[c];
                }
                sample += hs_sn_toggle[c] * (15 - vol[c]) * 6;
            }
        }
        if (vol[3] < 15) {                            // rumore
            hs_sn_phase[3] -= HS_SN_CLK;
            while (hs_sn_phase[3] <= 0) {
                hs_sn_phase[3] += (int64_t)HS_SN_RELOAD * nper;
                // shift LFSR (sn76496.cpp): white se bit2 di noise_ctrl, else periodic
                const uint32_t t2 = hs_sn_noise_lfsr & 0x04;
                const uint32_t t3 = hs_sn_noise_lfsr & 0x08;
                if ((t2 != 0) != ((t3 != 0) && (hs_sn_noise_ctrl & 0x04)))
                    hs_sn_noise_lfsr = (hs_sn_noise_lfsr >> 1) | 0x10000;
                else
                    hs_sn_noise_lfsr =  hs_sn_noise_lfsr >> 1;
            }
            sample += ((hs_sn_noise_lfsr & 1) ? 1 : -1) * (15 - vol[3]) * 6;
        }
        dst[i] += sample;
    }
}

// ============================================================ sound Z80 bus
// I/O MAPPATO IN MEMORIA (niente porte IN/OUT). Mappa da MAME konami/hyperspt.cpp
// (DIVERSA dal donatore trackfld!). Le callback puntano SEMPRE al sound CPU:
// c'e' un unico Z80, quindi niente idiom current_cpu.
//   rd:  $0000-$3FFF ROM audio (gfx_audio) · $4000-$4FFF RAM · $6000 latch dal
//        main · $8000 timer ((cicli>>10 & 0x03) | VLM BSY<<2) · resto 0xFF
//   wr:  $4000-$4FFF RAM · $A000 VLM data · $C000-$DFFF VLM ctrl (ST/RST) ·
//        $E000 DAC · $E001 SN latch · $E002 SN trigger · resto ignora
static uint8_t hs_snd_rd(uint16_t a)
{
    if (a < 0x4000)                 return gfx_audio ? gfx_audio[a] : 0xFF;   // ROM audio
    if (a >= 0x4000 && a <= 0x4FFF) return hs_snd_ram ? hs_snd_ram[a & 0x0FFF] : 0xFF;
    if (a == 0x6000)                return hs_sound_latch;                    // dal main ($1500)
    // $8000 timer. MAME hyperspt_sh_timer_r: (cycles/1024 & 0x03) | (VLM BSY?0x04:0).
    // TIMER_RATE=4096/4=1024 -> >>10. Il bit2 e' il BUSY del VLM: il ROM sonoro lo
    // polla per aspettare la fine del parlato (prima era erroneamente >>10 & 0x0F).
    if (a == 0x8000)                return (uint8_t)(((hs_snd_cycles >> 10) & 0x03) | (hsvlm_busy() ? 0x04 : 0));
    return 0xFF;
}

static void hs_snd_wr(uint16_t a, uint8_t v)
{
    if (a >= 0x4000 && a <= 0x4FFF) { if (hs_snd_ram) hs_snd_ram[a & 0x0FFF] = v; return; }
    if (a == 0xA000)                { hsvlm_data_w(v); return; }   // VLM5030 data ($A000)
    if (a >= 0xC000 && a <= 0xDFFF) {                             // VLM5030 ctrl (hyperspt_sound_w)
        // MAME konami/trackfld_a.cpp hyperspt_sound_w: decodifica dall'INDIRIZZO.
        //   A4 (0x10) = ST  (pin start) : st_w(BIT(offset,4))  — NON invertito
        //   A5 (0x20) = RST (pin reset) : rst_w(BIT(offset,5)) — 1 = reset
        // st/rst agiscono SOLO sui fronti (come nel device), quindi chiamarli a
        // ogni scrittura e' corretto. Se la voce non partisse, invertire la STA.
        hsvlm_st ((a & 0x10) ? 1 : 0);
        hsvlm_rst((a & 0x20) ? 1 : 0);
        return;
    }
    if (a == 0xE000) { hs_dac_sample = (int)v - 128; return; }    // DAC 8-bit -> segno
    if (a == 0xE001) { hs_sn_latch = v; return; }                 // SN latch (solo memorizza)
    if (a == 0xE002) { hs_sn76489_write(hs_sn_latch); return; }   // SN trigger (invia al chip)
    // $E003+ e resto: ignora
}

static uint8_t hs_snd_in(uint16_t p)          { (void)p; return 0xFF; }   // niente porte
static void    hs_snd_out(uint16_t p, uint8_t v) { (void)p; (void)v; }
static uint8_t hs_snd_op(uint16_t a)          { return hs_snd_rd(a); }    // fetch = rd

static const Z80Bus hs_snd_bus = { hs_snd_rd, hs_snd_wr, hs_snd_in, hs_snd_out, hs_snd_op };

// ============================================================ audio task/core0
// GUADAGNO. La SN76489 esce a fondo scala molto basso (peggior caso ~4 canali *
// (15*6) = 360), quindi qui si AMPLIFICA (a differenza di blktiger che attenua i
// suoi YM2203 a fondo scala pieno). Il DAC e' AC-coupled e clampato a ±3000 dal
// donatore, cioe' ~8x il picco SN: quel rapporto e' la taratura Konami del
// donatore, va conservato -> applico UN solo gain complessivo sulla somma.
// GAIN=8 -> SN picco ~2880, DAC picco ~24000 (margine prima del clipping).
// ⚠️ VALORE DA RIVEDERE all'ascolto (vedi report).
#define HS_AUD_GAIN   8

static void hs_render_audio(int frames)
{
    if (!hs_audio_ok || frames <= 0) return;
    if (frames > 256) frames = 256;

    // 0) SOUND Z80 AGGANCIATO AL CLOCK AUDIO (32kHz). Il tempo di musica/SFX = la
    //    velocita' del sound Z80 in TEMPO REALE; eseguendolo QUI (core 0, ritmato da
    //    audio_pce_write a 32kHz) invece che nel frame video, il tempo e' corretto A
    //    PRESCINDERE dal frame rate. Rapporto (ricerca MAME): 3.579.545/32.000 =
    //    111.86 cicli Z80 per campione. Accumulatore per la parte frazionaria.
    //    (Come blktiger aggancia il timer YM al render a 32kHz reali.)
    {
        static int64_t z80_acc = 0;
        z80_acc += (int64_t)frames * 3579545;
        int to_run = (int)(z80_acc / 32000);
        z80_acc -= (int64_t)to_run * 32000;
        int done = 0;
        while (done < to_run) {
            int slice = to_run - done; if (slice > 256) slice = 256;
            const int ret = ExecZ80(&hs_snd_cpu, slice);
            int ran = slice - ret; if (ran < 0) ran = 0;
            hs_snd_cycles += (uint32_t)ran;                 // timer $8000
            done += slice;
            if (hs_snd_irq_pending && (hs_snd_cpu.IFF & IFF_1)) {   // pulse dal main ($1481)
                IntZ80(&hs_snd_cpu, INT_RST38);
                hs_snd_irq_pending = 0;
            }
        }
    }

    // 1) SN76489: azzera e somma le onde
    memset(hs_sndbuf, 0, sizeof(int32_t) * frames);
    hs_sn_render_add(hs_sndbuf, frames);

    // 2) DAC AC-coupled (portato dal donatore audio.cpp:875-909). La variazione
    //    del campione DAC diventa un impulso che decade: toglie la componente DC
    //    (che sul donatore faceva un fischio) lasciando gli attacchi percussivi.
    const int ds = hs_dac_sample;          // -128..127
    const int delta = ds - hs_dac_last;
    hs_dac_last = ds;
    hs_dac_env += delta;                    // dac_gain = 1
    if (hs_dac_env >  3000) hs_dac_env =  3000;
    if (hs_dac_env < -3000) hs_dac_env = -3000;

    // 2b) VOCE VLM5030: somma i campioni ricampionati a 32kHz nel mix mono,
    //     PRIMA del gain complessivo (il gain locale della voce sta in hs_vlm.cpp,
    //     HS_VLM_GAIN). Nessun effetto se non c'e' parlato in corso.
    hsvlm_render_add(hs_sndbuf, frames);

    // 3) mix + clamp -> stereo (mono duplicato L/R)
    for (int i = 0; i < frames; i++) {
        int32_t v = hs_sndbuf[i] + hs_dac_env;
        hs_dac_env = (hs_dac_env * 15) / 16;   // decadimento veloce (passa-alto)
        v *= HS_AUD_GAIN;
        if (v >  32767) v =  32767;
        else if (v < -32768) v = -32768;
        hs_aud_out[i * 2]     = (int16_t)v;
        hs_aud_out[i * 2 + 1] = (int16_t)v;
    }
    audio_pce_write(hs_aud_out, frames);       // BLOCCANTE -> autoclock 32kHz
}

// Reset dello stato SN76489/DAC (chip spento = volumi a 15).
static void hs_sn_reset(void)
{
    for (int c = 0; c < 4; c++) {
        hs_sn_period[c] = 0;
        hs_sn_volume[c] = 15; hs_sn_min_volume[c] = 15;
        hs_sn_hold[c] = 0; hs_sn_phase[c] = 0; hs_sn_toggle[c] = 1;
    }
    hs_sn_latch_reg = 0; hs_sn_noise_ctrl = 0; hs_sn_noise_lfsr = 0x8000;
    hs_sn_latch = 0; hs_dac_sample = 0; hs_dac_last = 0; hs_dac_env = 0;
}

// init: alloca i buffer, resetta lo stato, avvia il codec/I2S.
static void hs_audio_init(void)
{
    hs_sn_reset();
    // VLM5030 (voce): la SPEECH ROM vlm.bin e' gia' caricata (hs_load_all gira
    // PRIMA di hs_audio_init nel task). Rate nativo = clock/440; ricampionato a
    // 32kHz dentro hsvlm_render_add.
    if (gfx_vlm) hsvlm_init(gfx_vlm, 8192, 32000);
    if (!hs_sndbuf)  hs_sndbuf  = (int32_t *)heap_caps_malloc(sizeof(int32_t) * 256, MALLOC_CAP_INTERNAL);
    if (!hs_aud_out) hs_aud_out = (int16_t *)heap_caps_malloc(sizeof(int16_t) * 512, MALLOC_CAP_INTERNAL);
    if (!hs_sndbuf || !hs_aud_out) return;     // audio disabilitato: il gioco gira comunque muto
    audio_pce_begin();
    hs_audio_ok = true;
}

// task audio sul CORE 0 (l'emulazione sta sul core 1). audio_pce_write e'
// bloccante -> il task si autoregola a 32kHz reali, come blktiger.
#define HS_AUD_TASK_CHUNK 64
static void hs_audio_task(void *arg)
{
    (void)arg;
    for (;;) {
        if (!hs_audio_ok) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }
        hs_render_audio(HS_AUD_TASK_CHUNK);
    }
}

// ============================================================ esecuzione CPU
// SOLO il main M6809 (1.536 MHz, 60 Hz -> 25600 cicli/frame) gira qui, ritmato dal
// frame VIDEO. Il sound Z80 NON gira piu' qui: e' stato spostato nel task audio
// (core 0) dove e' agganciato al clock a 32kHz -> il tempo dei suoni resta corretto
// anche se il frame rate video cala. Qui resta l'IRQ vblank del M6809.
static void hs_run_frame(void)
{
    int m_cyc = 0, safety = 0;
    const int SAFETY_LIMIT = 200000;
    while (m_cyc < HS_CYC_FRAME && safety < SAFETY_LIMIT) {
        int c = m6809_step(&hs_cpu);
        if (c <= 0) c = 1;
        m_cyc += c;
        safety++;
    }
    if (hs_irq_enable) m6809_irq(&hs_cpu);      // IRQ vblank del M6809
}

// ============================================================ scala + blit
// fb (256x224) -> gamebuf (784x588). PPA in hardware; fallback software
// nearest-neighbour. COPIATO VERBATIM da blktiger.cpp (stessa risoluzione).
static void hs_scale(void)
{
#if HS_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};
        op.in.buffer         = fb;
        op.in.pic_w          = HS_W;  op.in.pic_h  = HS_H;
        op.in.block_w        = HS_W;  op.in.block_h = HS_H;
        op.in.block_offset_x = 0;     op.in.block_offset_y = 0;
        op.in.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer        = direct ? panel_fb : gamebuf;
        op.out.buffer_size   = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w         = direct ? LCD_H_RES : GW;
        op.out.pic_h         = direct ? LCD_V_RES : GH;
        op.out.block_offset_x= direct ? HS_OX : 0;
        op.out.block_offset_y= direct ? HS_OY : 0;
        op.out.srm_cm        = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle    = PPA_SRM_ROTATION_ANGLE_0;
        op.scale_x           = (float)GW / (float)HS_W;   // 3.0625 = 49/16
        op.scale_y           = (float)GH / (float)HS_H;   // 2.625  = 42/16
        op.mode              = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) {
            ppa_direct = direct;
            return;
        }
        ppa_ok = false;
    }
#endif
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)HS_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)HS_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)y * ystep) >> 16) * HS_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void hs_flush_game(void)
{
    if (ppa_direct) return;                  // il PPA ha gia' scritto nel pannello
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(HS_OX, HS_OY, HS_OX + GW, HS_OY + GH, gamebuf);
}

// ---------------------------------------------------------------- barra volume
// STESSO stile dei giochi PC Engine (bordo bianco, riempimento VERDE 0x07E0 fino a
// bt_vol_pct(), fondo grigio scuro 0x2104). Il VOLUME e' gia' gestito centralmente
// da input_bt (COIN-hold + SU/GIU, salvataggio NVS al rilascio): qui si DISEGNA
// soltanto quando bt_vol_mode() e' on.
// ⚠️ La barra si disegna NEL FRAMEBUFFER NATIVO (fb), PRIMA di hs_scale(): cosi'
// viene scalata e mandata al pannello INSIEME al gioco, in un unico frame coerente.
// (Disegnarla come blit SEPARATO dopo il flush faceva lampeggiare: tra il blit del
// gioco e quello della barra c'era una finestra "senza barra" che la scansione del
// pannello catturava a intermittenza.) Coordinate native 256x224: si scala 3x.
static void hs_draw_vol_bar(void)
{
    if (!bt_vol_mode()) return;
    const int BW = 200, BH = 9, BX = (HS_W - BW) / 2, BY = 4;   // coord native
    const int vfill = BW * bt_vol_pct() / 100;
    for (int y = 0; y < BH; y++) {
        uint16_t *row = fb + (size_t)(BY + y) * HS_W + BX;
        for (int x = 0; x < BW; x++) {
            const bool border = (y < 1 || y >= BH - 1 || x < 1 || x >= BW - 1);
            row[x] = border ? 0xFFFF : (x < vfill ? 0x07E0 : 0x2104);
        }
    }
}

// ============================================================ task
static void hs_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };

    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)HS_W * HS_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    // ⇒ IL FRAMEBUFFER SI ALLOCA PIU' IN BASSO, DOPO L'AUDIO. Vedi la nota li'.

    lcd.clear_fb_black();
    // scritta di caricamento unica per tutti i giochi ARCADE, centrata:
    // "LOADING...SD" = 12 caratteri x 8 px x scala 6 = 576 px di larghezza
    hs_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                   TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    // RAM emulata $0000-$3FFF (INTERNA, azzerata)
    hs_ram = (uint8_t *)heap_caps_calloc(1, HS_RAM_SZ, MALLOC_CAP_INTERNAL);
    if (!hs_ram) hs_fatal(TR("RAM INTERNA ESAURITA (hs_ram)", "INTERNAL RAM FULL (hs_ram)"));

    // FASE 3: RAM del sound Z80 $4000-$4FFF (4KB, INTERNA, azzerata)
    hs_snd_ram = (uint8_t *)heap_caps_calloc(1, 0x1000, MALLOC_CAP_INTERNAL);
    if (!hs_snd_ram) hs_fatal(TR("RAM INTERNA ESAURITA (hs_snd_ram)", "INTERNAL RAM FULL (hs_snd_ram)"));

    if (!hs_load_all(err, sizeof(err))) hs_fatal(err);

#if HS_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    // reset hardware emulato
    memset(hs_ram, 0, HS_RAM_SZ);
    memset(hs_snd_ram, 0, 0x1000);
    hs_irq_enable = 0; hs_flipscreen = 0; hs_sound_latch = 0;
    hs_in_system = 0xFF; hs_in_p1p2 = 0xFF;
    hs_snd_irq_pending = 0; hs_snd_cycles = 0;

    memset(&hs_cpu, 0, sizeof(hs_cpu));
    m6809_bus_set(&hs_m6809_bus);            // callback di QUESTO gioco (vedi m6809_bus.h)
    m6809_reset(&hs_cpu);                    // PC dal vettore $FFFE (in main_raw)

    // FASE 3: sound Z80. Registra il bus PRIMA del reset (le callback globali del
    // core sono smistate da z80_bus), poi reset. IAutoReset=1: IntZ80 azzera da
    // solo la richiesta pendente (come blktiger).
    z80_bus_set(&hs_snd_bus);
    memset(&hs_snd_cpu, 0, sizeof(hs_snd_cpu));
    ResetZ80(&hs_snd_cpu);
    hs_snd_cpu.IRequest = INT_NONE; hs_snd_cpu.IAutoReset = 1; hs_snd_cpu.TrapBadOps = 0;

    // codec/I2S + stato SN76489, poi il task audio sul CORE 0 (gfx_audio e' gia'
    // caricato: il sound Z80 puo' leggere la sua ROM). Se l'init fallisce il
    // gioco gira comunque muto.
    hs_audio_init();
    if (hs_audio_ok) {
        // ⭐ esito CONTROLLATO: lo stack di un task non ha ripiego in PSRAM, e
        // una create fallita in silenzio accusa la cosa sbagliata
        // ([[feedback_stack_task_prenotato_per_primo]]).
        if (xTaskCreatePinnedToCore(hs_audio_task, "hs_audio", 8192,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            hs_audio_ok = false;
    }
    if (!hs_audio_ok) {
        char m[64];
        snprintf(m, sizeof m, TR("AUDIO KO - RAM INTERNA LIBERA %luK, MAX %luK", "AUDIO KO - FREE INTERNAL RAM %luK, MAX %luK"),
                 (unsigned long)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                 (unsigned long)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
        hs_text_direct(40, LCD_V_RES / 2 + 80, m, 0xF800, 3);
        vTaskDelay(pdMS_TO_TICKS(4000));
    }

    // ---- E SOLO ORA IL FRAMEBUFFER (spostato qui il 2026-08-13) ----------
    // ⛔⛔ Stava in cima al task. Su Ghouls lo stesso ordine ha fatto sparire
    // l'audio senza che nessuno toccasse il suo codice, solo perche' i giochi
    // aggiunti al binario avevano consumato qualche KB di globali. Il
    // framebuffer un ripiego in PSRAM ce l'ha, i buffer DMA dell'I2S no
    // ([[feedback_audio_muto_e_ram_interna]]). Margine da 64 a 48 KB.
    const size_t free_int_kb = heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024;
    const size_t need_kb = fb_sz / 1024 + 48;
    if (free_int_kb > need_kb)
        fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    fb_internal = (fb != nullptr);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    if (!fb || !gamebuf) { esp_restart(); }
    memset(fb, 0, fb_sz); memset(gamebuf, 0, gb_sz);

    bt_input_begin();

    lcd.clear_fb_black();

    int64_t start_held_since = 0;
    uint32_t fcount = 0;

    for (;;) {
        const int64_t t0 = esp_timer_get_time();

        hs_read_inputs();                    // gamepad -> SYSTEM/P1_P2 (active low)
        hs_run_frame();                      // M6809 + IRQ vblank

        hs_render_bg();
        hs_render_sprites();
        hs_draw_vol_bar();                   // barra volume NEL fb (prima dello scale: niente flicker)

        hs_scale();
        hs_flush_game();

        // USCITA: START tenuto 3 secondi -> torna al menu (come blktiger / DL)
        if (bt_get_buttons() & B_START) {
            if (!start_held_since) start_held_since = esp_timer_get_time();
            else if (esp_timer_get_time() - start_held_since >= 3000000) break;
        } else start_held_since = 0;

        // PACING A TEMPO
        const int64_t due = t0 + FRAME_US;
        int64_t left = due - esp_timer_get_time();
        if (left > 2000) vTaskDelay(pdMS_TO_TICKS((left - 1000) / 1000));
        while (esp_timer_get_time() < due) { /* rifinitura */ }
        if ((++fcount & 63) == 0) vTaskDelay(1);   // respiro per il watchdog
    }

    lcd.clear_fb_black();
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

void hyperspt_start(void)
{
    // stack generoso (lezione task emulazione SPINNERINO/blktiger)
    xTaskCreatePinnedToCore(hs_task, "hyperspt", 16384, nullptr, 5, nullptr, 1);
}

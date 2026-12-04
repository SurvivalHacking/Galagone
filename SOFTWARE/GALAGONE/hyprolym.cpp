// ============================================================================
// hyprolym.cpp — Hyper Olympic (Konami 1983) su CABINATONE.
//
// PORTATO DA hyperspt.cpp (Hyper Sports), che e' la scheda "gemella maggiore":
// stessa famiglia Konami (KONAMI1 + Z80 + SN76489A + DAC + VLM5030), stessa
// risoluzione, stessa geometria video, stesso schema di decifratura. MA la
// scheda e' la GX361 di TRACK & FIELD, non la hyperspt: mappa memoria, formato
// sprite e mappa sonora sono DIVERSI. Ground truth: src/mame/konami/trackfld.cpp
// (MAME master, set "hyprolym", machine "trackfld", init_trackfld = nessuna
// patch) + trackfld_a.cpp per l'audio.
//
//   main   KONAMI1 (M6809 cifrato) @ 18.432MHz/12 = 1.536 MHz
//   video  256x224 visibile (y 16..239), 60.606 Hz, ROT0 — come Hyper Sports
//   sound  Z80 @ 3.579545 MHz + SN76489A @ 1.789772 MHz + DAC 8 bit + VLM5030
//
// DIFFERENZE CHIAVE vs hyperspt (le uniche cose che cambiano davvero):
//   ROM main      $6000-$FFFF (40KB)        [hyperspt: $4000-$FFFF, 48KB]
//   watchdog      $1000  (mirror $107F)     [hyperspt: $1400]
//   LS259         $1080-$1087 (mirr $10FF)  [hyperspt: $1480-$1487]
//   sound latch   $1100                     [hyperspt: $1500]
//   DSW2          $1200                     [hyperspt: $1600]
//   SYSTEM/IN0/IN1/DSW1  $1280-$1283        [hyperspt: $1680-$1683]
//   sprite RAM    DUE blocchi: $1800 (attr,Y) + $1C00 (X,code), 32 sprite
//                                           [hyperspt: uno solo, $1000, 48 spr]
//   scroll        $1840 (basso) + $1C40 bit0 (alto)   [hyperspt: $10C0, coppie]
//   VRAM/CRAM     $3000 / $3800             [hyperspt: $2000 / $2800]
//   tile code     vram + 4*(attr&0xC0), 768 tile      [hyperspt: 1024 tile]
//   sprite        256 elementi              [hyperspt: 512]
//   mappa sonora  latch SN $A000 / trigger $C000 / DAC+VLM $E000-$E004
//                                           [hyperspt: $E000/E001/E002, VLM $A000]
//   timer sonoro  (cicli>>10)&0x0F          [hyperspt: &0x03 | BUSY<<2]
//   VLM busy      letto a $E002 come 0x10   [hyperspt: bit2 del timer]
//
// INFRASTRUTTURA (geometria/PPA/scale/flush/SD/task/barra volume) IDENTICA a
// hyperspt.cpp: stesso 256x224 -> 784x588 4:3.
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
// blktiger/hyperspt, 256x224 -> 784x588.
#if __has_include("driver/ppa.h")
  #include "driver/ppa.h"
  #define HY_HAS_PPA 1
#else
  #define HY_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "sd_rom.h"
#include "input_bt.h"
#include "font8x8.h"
#include "hyprolym.h"

// Core M6809 (C puro). Compilato dal wrapper root m6809_core.c; le callback si
// registrano con m6809_bus_set() perche' nel binario c'e' anche Hyper Sports.
#include "cpus/m6809/m6809.h"
#include "m6809_bus.h"

// Sound CPU Z80 (core Marat Fayzullin via z80_bus) + codec ES8311/I2S.
#include "cpus/z80/Z80.h"
#include "z80_bus.h"
#include "audio_pce.h"
// VOCE: VLM5030 (Sanyo LPC) portata da MAME, condivisa con Hyper Sports
// (istanza unica: gira un gioco alla volta).
#include "hs_vlm.h"

extern jd9165_lcd lcd;

// bit gamepad (come blktiger.cpp / hyperspt.cpp / input_bt.cpp)
#define B_LEFT  0x01
#define B_RIGHT 0x02
#define B_UP    0x04
#define B_DOWN  0x08
#define B_FIRE  0x10
#define B_START 0x20
#define B_COIN  0x40
#define B_EXTRA 0x80

// ---------------------------------------------------------------- geometria
// (identica a hyperspt: 256x224 nativo -> 784x588 4:3 centrato)
#define HY_W        256
#define HY_H        224
#define GW          784
#define GH          588
#define HY_OX       ((LCD_H_RES - GW) / 2)   // 120
#define HY_OY       ((LCD_V_RES - GH) / 2)   // 6

// PRIMA RIGA VISIBILE: MAME set_raw(..., 264, 16, 240) -> y visibile 16..239.
// BG e sprite lavorano in coordinate QUADRO: la riga 0 di fb = riga 16 del quadro.
#define HY_YOFF     16

// PACING VIDEO: pixel clock 18.432MHz/3 = 6.144MHz, htotal 384, vtotal 264
// -> 6144000/(384*264) = 60.6060 Hz. M6809 a 1.536 MHz -> 25344 cicli/frame
// (1536000 * 101376 / 6144000 = 25344 ESATTI).
#define FRAME_US        16500       // 1e6 / 60.606
#define HY_CYC_FRAME    25344       // 1536000 / 60.606

// (Il sound Z80 @ 3.579545 MHz NON e' ritmato dal frame: gira nel task audio
//  agganciato al clock a 32kHz, 111.86 cicli/campione. Vedi hy_render_audio —
//  e' la lezione di hyperspt fase 5b: il TEMPO della musica non deve dipendere
//  dal frame rate video.)

// ------------------------------------------------------------------- memoria
// RAM emulata $0000-$5FFF in un blocco contiguo (sprite/scroll/wram/nvram/vram/
// colorram sono sotto-regioni qui dentro; sotto $1000 e nei buchi non c'e'
// nulla di mappato, ma tenerla piatta costa poco e non puo' fare danni).
// ALLOCATA a runtime (non statica): in questo binario convivono piu' emulatori.
#define HY_RAM_SZ   0x6000                    // $0000-$5FFF

static uint8_t *hy_ram      = nullptr;        // $0000-$5FFF (INTERNA)
static uint8_t *hy_main_raw = nullptr;        // $6000-$FFFF letture DATO  40K PSRAM
static uint8_t *hy_main_dec = nullptr;        // $6000-$FFFF fetch OPCODE  40K PSRAM
static uint8_t *gfx_chars   = nullptr;        // 768 tile 8x8 4bpp     48K PSRAM
static uint8_t *gfx_sprites = nullptr;        // 256 sprite 16x16 4bpp 64K PSRAM
static uint8_t *gfx_audio   = nullptr;        // audio.bin (Z80)        8K PSRAM
static uint8_t *gfx_vlm     = nullptr;        // vlm.bin  SPEECH ROM    8K PSRAM

#define HY_ROM_BASE  0x6000                   // primo indirizzo di ROM
#define HY_ROM_SZ    0xA000                   // 40960

// puntatori dentro hy_ram (sotto-regioni della mappa trackfld)
#define SPR2_OFF    0x1800     // sprite: attr (pari) + Y (dispari)   $1800-$183F
#define SCROLL_OFF  0x1840     // scroll orizzontale per riga (32)    $1840-$185F
#define SPR_OFF     0x1C00     // sprite: X (pari) + code (dispari)   $1C00-$1C3F
#define SCRL2_OFF   0x1C40     // bit8 dello scroll per riga (32)     $1C40-$1C5F
#define VRAM_OFF    0x3000     // codici tile                         $3000-$37FF
#define CRAM_OFF    0x3800     // attributi tile                      $3800-$3FFF

#define HY_NTILES   768        // gfx2 = 24KB / 32 byte per tile
#define HY_NSPR     256        // gfx1 = 32KB / 128 byte per sprite

// palette / lookup (piccoli: statici, ~576 byte)
static uint16_t pal565[32];                    // RGB565 LE, copia diretta da SD
static uint8_t  char_lut[256];                 // PROM tile   (color<<4)|px
static uint8_t  sprite_lut[256];               // PROM sprite (color<<4)|px

// registri hardware (I/O)
static volatile uint8_t hy_irq_enable = 0;     // LS259 $1087 bit7 (INT)
static volatile uint8_t hy_flipscreen = 0;     // LS259 $1080 bit0 (memorizzato)
static volatile uint8_t hy_sound_latch = 0;    // $1100
static volatile uint8_t hy_snd_irq_last = 0;   // stato precedente di LS259 bit1

// DIP di default (valori DEFAULT di MAME INPUT_PORTS trackfld, active low):
//  DSW1 = coinage Konami, 0xFF = 1 moneta / 1 credito su A e B.
//  DSW2 = 0x59: 1 vita, "game continues", upright, no bonus, non cancellare i
//         record, difficolta' Normal, DEMO SOUNDS ON (bit7=0).
static uint8_t hy_dsw1 = 0xFF;
static uint8_t hy_dsw2 = 0x59;

// porte input composte ogni frame (ACTIVE-LOW: 1 = non premuto)
static volatile uint8_t hy_in_system = 0xFF;   // $1280
static volatile uint8_t hy_in0       = 0xFF;   // $1281 (P1/P2)
static volatile uint8_t hy_in1       = 0xFF;   // $1282 (P3/P4, non cablati)

static m6809_state hy_cpu;

// ------------------------------------------------------------ stato sonoro
// Sound CPU Z80 + la sua RAM 1KB ($4000-$43FF, mirrorata fino a $5FFF).
// gfx_audio (8KB) e' la ROM audio $0000-$1FFF. Scritte dal task emulazione
// (core 1) e lette dal task audio (core 0): come blktiger/hyperspt sono
// scritture di byte/interi (niente cambi di puntatore) -> ok.
static Z80              hy_snd_cpu;               // sound CPU (unico Z80)
static uint8_t         *hy_snd_ram = nullptr;     // $4000-$43FF (1KB, INTERNA)
static volatile uint8_t hy_sn_latch = 0;          // byte latchato da $A000
static volatile int     hy_dac_sample = 0;        // ultimo campione DAC ($E000), -128..127
static volatile uint8_t hy_snd_irq_pending = 0;   // pulse da LS259 $1081 (bit1)
static volatile uint32_t hy_snd_cycles = 0;       // cicli Z80 accumulati (timer $8000)
static bool             hy_audio_ok = false;      // I2S+SN pronti

// registri/stato SN76489A (UN chip). ch 0..2 = toni, ch 3 = rumore.
// volume 0..15 (15 = spento). Implementazione IDENTICA a hyperspt (virgola
// fissa esatta, gia' validata all'ascolto sul device: pitch e tempo corretti).
static int      hy_sn_period[4]     = { 0, 0, 0, 0 };   // period 10-bit (ch0-2 toni)
static int      hy_sn_volume[4]     = { 15, 15, 15, 15 };
static int      hy_sn_min_volume[4] = { 15, 15, 15, 15 };
static int      hy_sn_hold[4]       = { 0, 0, 0, 0 };
static int64_t  hy_sn_phase[4]      = { 0, 0, 0, 0 };   // accumulatore di fase
static int      hy_sn_toggle[4]     = { 1, 1, 1, 1 };
static uint8_t  hy_sn_latch_reg     = 0;          // registro selezionato (0..7)
static uint8_t  hy_sn_noise_ctrl    = 0;          // registro 6: bit0-1 rate, bit2 white/periodic
static uint32_t hy_sn_noise_lfsr    = 0x8000;     // LFSR (feedbackmask 0x10000, init != 0)

// buffer audio (alloc a runtime in hy_audio_init)
static int32_t *hy_sndbuf  = nullptr;             // mono INT32 (mix di lavoro)
static int16_t *hy_aud_out = nullptr;             // stereo INT16 per l'I2S
// stato DAC AC-coupled (toglie la componente continua, lascia le percussioni)
static int      hy_dac_last = 0;
static int      hy_dac_env  = 0;

// ------------------------------------------------------------------- video
static uint16_t *fb      = nullptr;            // 256x224 RGB565 (render nativo)
static uint16_t *gamebuf = nullptr;            // 784x588 RGB565 (scalato, blittato)
static size_t   fb_sz, gb_sz;

#if HY_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
#endif
static bool  ppa_ok = false;
static bool  ppa_direct = false;
static void *panel_fb = nullptr;
static bool  fb_internal = false;

// ============================================================ callback M6809
// Mappa memoria trackfld (main_map di MAME, mirror compresi):
//   $1000-$107F  watchdog (w)                      -> ignorato
//   $1080-$10FF  LS259 write_d0, bit = A0-A2
//   $1100-$117F  sound latch (w)
//   $1200-$127F  DSW2 (r)
//   $1280-$12FF  A0-A1: 0=SYSTEM 1=IN0 2=IN1 3=DSW1 (r)
//   $1800-$183F  sprite attr/Y   · $1840-$185F scroll
//   $1860-$1BFF  RAM             · $1C00-$1C3F sprite X/code
//   $1C40-$1C5F  scroll bit8     · $1C60-$1FFF RAM (stack: LDS #$1F80)
//   $2800-$2FFF  NVRAM (record del mondo; qui NON persistita)
//   $3000-$37FF  VRAM            · $3800-$3FFF colorRAM
//   $6000-$FFFF  ROM
static uint8_t hy_m6809_read(m6809_state *s, uint16_t a)
{
    (void)s;
    if (a >= HY_ROM_BASE) return hy_main_raw[a - HY_ROM_BASE];
    // --- I/O intercettato PRIMA del fallback RAM ---
    if (a >= 0x1000 && a < 0x1300) {
        if (a < 0x1080) return 0x00;                    // watchdog (write-only)
        if (a < 0x1100) return 0x00;                    // LS259 (write-only)
        if (a < 0x1180) return 0x00;                    // sound latch (write-only)
        if (a >= 0x1200 && a < 0x1280) return hy_dsw2;  // DSW2
        if (a >= 0x1280) {
            switch (a & 0x03) {
                case 0: return hy_in_system;            // SYSTEM (coin/start/service)
                case 1: return hy_in0;                  // IN0 (P1/P2)
                case 2: return hy_in1;                  // IN1 (P3/P4)
                default: return hy_dsw1;                // DSW1 (coinage)
            }
        }
        return 0xFF;                                    // buchi non mappati
    }
    return hy_ram[a];                                   // $0000-$5FFF RAM
}

static uint8_t hy_m6809_read_opcode(m6809_state *s, uint16_t a)
{
    if (a >= HY_ROM_BASE) return hy_main_dec[a - HY_ROM_BASE];   // Konami-1 decifrato
    return hy_m6809_read(s, a);
}

static void hy_m6809_write(m6809_state *s, uint16_t a, uint8_t v)
{
    (void)s;
    if (a >= HY_ROM_BASE) return;                       // ROM: ignora
    if (a >= 0x1000 && a < 0x1300) {
        if (a < 0x1080) return;                         // watchdog: ignora (MAME lo resetta)
        if (a < 0x1100) {                               // LS259 latch (A0-A2 = bit)
            const uint8_t bit = a & 0x07, val = v & 1;
            if      (bit == 7) { hy_irq_enable = val; if (!val) hy_cpu.irq_pending = 0; }
            else if (bit == 0) { hy_flipscreen = val; }
            // bit1 = SOUND ON: il FRONTE DI SALITA fa scattare l'IRQ del sound
            // Z80 (trackfld_audio_device::sh_irqtrigger_w, HOLD_LINE -> RST38).
            else if (bit == 1) {
                if (val && !hy_snd_irq_last) hy_snd_irq_pending = 1;
                hy_snd_irq_last = val;
            }
            // bit3/bit4 = contatori monete, bit2/5/6 = non collegati: ignorati
            return;
        }
        if (a < 0x1180) { hy_sound_latch = v; return; } // sound latch
        return;                                         // DSW/porte: sola lettura
    }
    hy_ram[a] = v;                                       // sprite/scroll/wram/nvram/vram/color
}

static const M6809Bus hy_m6809_bus = { hy_m6809_read, hy_m6809_write, hy_m6809_read_opcode };

// ============================================================ testo (errori)
static void hy_text_in(uint16_t *dst, int dw, int dh,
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
static void hy_text_direct(int x, int y, const char *s, uint16_t fg, int SC)
{
    const int n = (int)strlen(s);
    const int W = n * 8 * SC, H = 8 * SC;
    if (W <= 0 || x + W > LCD_H_RES) return;
    uint16_t *buf = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_INTERNAL);
    if (!buf) return;
    memset(buf, 0, (size_t)W * H * 2);
    hy_text_in(buf, W, H, 0, 0, s, fg, SC);
    lcd.lcd_draw_bitmap(x, y, x + W, y + H, buf);
    heap_caps_free(buf);
}

static void hy_fatal(const char *msg)
{
    lcd.clear_fb_black();
    hy_text_direct(60, 200, TR("HYPER OLYMPIC - ERRORE", "HYPER OLYMPIC - ERROR"), 0xF800, 4);
    hy_text_direct(60, 280, msg, 0xFFFF, 2);
    hy_text_direct(60, 340, TR("Lanciare romconv_hyprolym.py e copiare", "Run romconv_hyprolym.py and copy"), 0x8C51, 2);
    hy_text_direct(60, 370, TR("la cartella hyprolym in /hyprolym/ sulla SD.", "the hyprolym folder to /hyprolym/ on the SD."), 0x8C51, 2);
    hy_text_direct(60, 430, TR("FIRE = torna al menu", "FIRE = back to menu"), 0xFFE0, 2);
    uint8_t prev = bt_get_buttons();
    for (;;) {
        uint8_t b = bt_get_buttons(), e = b & ~prev; prev = b;
        if (e & (B_FIRE | B_START)) break;
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    esp_restart();
}

// ============================================================ caricamento SD
static bool hy_load_all(char *err, size_t errlen)
{
    if (!sd_mount_ready()) { snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED")); return false; }

    // buffer grossi in PSRAM (alloc a runtime)
    struct { uint8_t **dst; const char *path; size_t n; } F[] = {
        { &hy_main_raw, "/sdcard/hyprolym/main_raw.bin",  HY_ROM_SZ           },
        { &hy_main_dec, "/sdcard/hyprolym/main_dec.bin",  HY_ROM_SZ           },
        { &gfx_chars,   "/sdcard/hyprolym/chars.bin",     HY_NTILES * 64      },
        { &gfx_sprites, "/sdcard/hyprolym/sprites.bin",   HY_NSPR   * 256     },
        { &gfx_audio,   "/sdcard/hyprolym/audio.bin",     8192                },
        { &gfx_vlm,     "/sdcard/hyprolym/vlm.bin",       8192                },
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
    if (sd_read_exact("/sdcard/hyprolym/palette.bin",     pal565,     sizeof(pal565))     != sizeof(pal565))
        { snprintf(err, errlen, TR("MANCA/ERRATO palette.bin", "MISSING/BAD palette.bin"));     return false; }
    if (sd_read_exact("/sdcard/hyprolym/char_lut.bin",    char_lut,   sizeof(char_lut))   != sizeof(char_lut))
        { snprintf(err, errlen, TR("MANCA/ERRATO char_lut.bin", "MISSING/BAD char_lut.bin"));    return false; }
    if (sd_read_exact("/sdcard/hyprolym/sprite_lut.bin",  sprite_lut, sizeof(sprite_lut)) != sizeof(sprite_lut))
        { snprintf(err, errlen, TR("MANCA/ERRATO sprite_lut.bin", "MISSING/BAD sprite_lut.bin"));  return false; }
    return true;
}

// ============================================================ render: BG
// Tilemap 64x32 (512x256) 8x8. VRAM=$3000 codici, CRAM=$3800 attributi.
//   code  = videoram[i] + 4 * (colorram[i] & 0xC0)          (0..0x3FF)
//   color = colorram[i] & 0x0F
//   flipx = colorram[i] & 0x10 ; flipy = colorram[i] & 0x20  (get_bg_tile_info)
// I tile fisici sono 768: MAME (gfx_element) fa il modulo, quindi i codici
// 768..1023 rientrano da capo. Si replica alla lettera.
// Scroll PER-RIGA orizzontale: scrollx[row] = scroll[row] + 256*(scroll2[row]&1)
// (screen_update_trackfld). Nessuno scroll verticale.
// Pixel 4bit; pen finale nelle 16 entry ALTE della palette:
//   pen = (char_lut[(color<<4)|px] | 0x10) & 0x1F.
static void hy_render_bg(void)
{
    const uint8_t *videoram = hy_ram + VRAM_OFF;
    const uint8_t *colorram = hy_ram + CRAM_OFF;
    const uint8_t *scroll   = hy_ram + SCROLL_OFF;
    const uint8_t *scroll2  = hy_ram + SCRL2_OFF;

    for (int y = 0; y < HY_H; y++) {
        const int bgy  = y + HY_YOFF;                 // 16..239, niente scroll Y
        const int trow = (bgy >> 3) & 31;
        const int ty   = bgy & 7;
        const int scx  = scroll[trow] + 256 * (scroll2[trow] & 0x01);
        uint16_t *dst  = fb + (size_t)y * HY_W;

        for (int x = 0; x < HY_W; x++) {
            const int gx   = (x + scx) & 511;
            const int tcol = (gx >> 3) & 63;
            const int tx   = gx & 7;
            const int idx  = trow * 64 + tcol;
            const uint8_t v = videoram[idx];
            const uint8_t a = colorram[idx];
            int code = (v + 4 * (a & 0xC0)) & 0x3FF;
            if (code >= HY_NTILES) code -= HY_NTILES;   // wrap come gfx_element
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
// 32 sprite, in DUE blocchi da 2 byte (draw_sprites di MAME):
//   spriteram2 ($1800): [offs] = attr, [offs+1] = Y
//   spriteram  ($1C00): [offs] = X,    [offs+1] = code
//   color = attr & 0x0F ; flipx = ~attr & 0x40 ; flipy = attr & 0x80
//   sx = X - 1 ; sy = 240 - Y, poi sy += 1  ->  sy = 241 - Y (coordinate quadro)
// (Il bit0 di attr aggiunge 0x100 al codice solo per la conversione yiear: con
//  256 sprite fisici MAME lo maschera via, quindi qui non si applica.)
// TRASPARENZA: MAME usa transpen_mask(gfx, color, 0), cioe' e' trasparente il
// pixel la cui ENTRY DELLA LUT vale 0 — non il pixel di indice 0.
// MAME scorre dal fondo verso 0: l'entry 0 finisce sopra le altre -> stesso qui.
static inline void hy_draw_sprite(int code, int color, int basex, int fb_y,
                                  bool flipx, bool flipy)
{
    const uint8_t *sp  = gfx_sprites + (size_t)code * 256;
    const uint8_t *lut = sprite_lut + (color << 4);       // 16 entry del colorcode
    for (int py = 0; py < 16; py++) {
        const int dyf = fb_y + py;
        if (dyf < 0 || dyf >= HY_H) continue;
        const int ry = flipy ? (15 - py) : py;
        const uint8_t *row = sp + ry * 16;
        uint16_t *dst = fb + (size_t)dyf * HY_W;
        for (int px = 0; px < 16; px++) {
            const int dxf = basex + px;
            if (dxf < 0 || dxf >= HY_W) continue;
            const int rx = flipx ? (15 - px) : px;
            const uint8_t pen = lut[row[rx] & 0x0F] & 0x0F;
            if (pen == 0) continue;                        // trasparente
            dst[dxf] = pal565[pen];                        // 16 entry BASSE
        }
    }
}

static void hy_render_sprites(void)
{
    const uint8_t *spr  = hy_ram + SPR_OFF;    // X, code
    const uint8_t *spr2 = hy_ram + SPR2_OFF;   // attr, Y
    for (int offs = 0x40 - 2; offs >= 0; offs -= 2) {
        const uint8_t attr = spr2[offs + 0];
        const int code  = spr[offs + 1];                  // 0..255
        const int color = attr & 0x0F;
        const bool flipx = !(attr & 0x40);                // ~b6
        const bool flipy =  (attr & 0x80);
        const int sx   = (int)spr[offs] - 1;
        const int sy_q = 241 - spr2[offs + 1];            // coordinate quadro
        const int fb_y = sy_q - HY_YOFF;                  // riga in fb

        // scarto rapido se completamente fuori (verticale)
        if (fb_y <= -16 || fb_y >= HY_H) continue;
        hy_draw_sprite(code, color, sx, fb_y, flipx, flipy);
        // wrap orizzontale Konami: seconda copia a sx-256 (il clip interno fa il resto)
        hy_draw_sprite(code, color, sx - 256, fb_y, flipx, flipy);
    }
}

// ============================================================ input
// SYSTEM($1280): b0 COIN1, b1 COIN2, b2 SERVICE1, b3 START1, b4 START2.
// IN0($1281)   : b0 = P1 BUTTON3, b1 = P1 BUTTON2, b2 = P1 BUTTON1
//                (b4-b6 = gli stessi del P2). Hyper Olympic e' un button masher:
//                due pulsanti di CORSA da martellare + uno di AZIONE.
//   ⭐ CHI E' CHI — ricavato dal ROM decifrato, non dedotto (2026-07-25):
//     - $93D9 (routine della corsa): legge lo storico e il frame corrente e
//       maschera con **#$05 = bit0|bit2**, i due bit SEMPRE testati insieme con
//       rilevamento di fronte -> poi calcola la velocita' (MUL + tabelle).
//       => bit0 (BUTTON3) e bit2 (BUTTON1) sono i due tasti CORSA.
//     - $80E3/$83E3/$9801/$7D87/$8079/$82CD: `LDA ,U ; ANDA #$02 ; BEQ ...`
//       -> **bit1 (BUTTON2) da solo** = AZIONE (salto/lancio/angolo).
//     (La maschera #$01 che ricorre e' `LDA <$DF ; ANDA #$01` = numero del
//      giocatore, serve a scegliere l'offset +3: NON e' un bit di input.)
//   Mappa gamepad: SINISTRA e DESTRA = i due tasti di corsa da martellare,
//                  FIRE / B = AZIONE.
// IN1($1282)   : giocatori 3/4, non cablati -> 0xFF.
// Tutto ACTIVE-LOW: si parte da 0xFF e si azzerano i bit premuti.
static void hy_read_inputs(void)
{
    const uint8_t b = bt_get_buttons();
    uint8_t sys = 0xFF, in0 = 0xFF;

    if (b & B_COIN)  sys &= ~0x01;      // COIN1
    if (b & B_START) sys &= ~0x08;      // START1

    if (b & B_LEFT)              in0 &= ~0x04;   // P1 BUTTON1 = CORSA  (bit2)
    if (b & B_RIGHT)             in0 &= ~0x01;   // P1 BUTTON3 = CORSA  (bit0)
    if (b & (B_FIRE | B_EXTRA))  in0 &= ~0x02;   // P1 BUTTON2 = AZIONE (bit1)

    hy_in_system = sys;
    hy_in0       = in0;
    hy_in1       = 0xFF;
}

// ============================================================ SN76489A
// Virgola fissa ESATTA (MAME sound/sn76496.cpp): f_tono = clock/(32*N), clock =
// 14.318181MHz/8 = 1.789.772 Hz. Phase accumulator a Fs=32000: si sottrae
// `clock` per campione e si ricarica con 16*Fs*N = 512000*N (toni: 2 toggle per
// ciclo; rumore: 1 shift per scadenza). Copiato da hyperspt.cpp DOPO la
// correzione di pitch/tempo confermata sul device (fase 5b): non reintrodurre
// il vecchio contatore a incremento fisso.
#define HY_SN_CLK    1789772           // decremento per campione
#define HY_SN_RELOAD 512000            // 16*Fs (Fs=32000); reload = HY_SN_RELOAD * period

// Scrittura di un byte al chip SN76489A (dal latch di $A000, trigger a $C000).
// reg 0/2/4 = period tono (10 bit), 1/3/5/7 = volume, 6 = controllo rumore.
static void hy_sn76489_write(uint8_t data)
{
    uint8_t reg;
    if (data & 0x80) hy_sn_latch_reg = reg = (data >> 4) & 0x07;  // byte di LATCH
    else             reg = hy_sn_latch_reg;                        // byte di DATO
    const int ch = reg >> 1;

    if (reg & 1) {                            // VOLUME (0..15, 15 = spento)
        const uint8_t v = data & 0x0F;
        hy_sn_volume[ch] = v;
        hy_sn_min_volume[ch] = v;
        if (v < 15) hy_sn_hold[ch] = 6;
    } else if (reg == 6) {                    // controllo RUMORE (3 bit)
        hy_sn_noise_ctrl = data & 0x07;
        hy_sn_noise_lfsr = 0x8000;            // il SN resetta il LFSR a ogni scrittura reg6
    } else {                                  // period TONO (ch 0/1/2)
        if (data & 0x80) hy_sn_period[ch] = (hy_sn_period[ch] & 0x3F0) | (data & 0x0F);        // 4 bit bassi
        else             hy_sn_period[ch] = (hy_sn_period[ch] & 0x00F) | ((data & 0x3F) << 4);  // 6 bit alti
    }
}

// SOMMA n campioni mono. Toni ch0-2 (onda quadra), rumore ch3 (LFSR 17 bit,
// tap bit2^bit3 -> bit16, da sn76496.cpp). volume 15 = spento.
static void hy_sn_render_add(int32_t *dst, int n)
{
    // volumi con "hold" (tiene il volume alto qualche campione dopo la scrittura
    // per non tagliare gli attacchi delle note)
    int vol[4];
    for (int c = 0; c < 4; c++) {
        if (hy_sn_hold[c] > 0) {
            vol[c] = hy_sn_min_volume[c];
            hy_sn_hold[c]--;
            if (hy_sn_hold[c] == 0) hy_sn_min_volume[c] = hy_sn_volume[c];
        } else {
            vol[c] = hy_sn_volume[c];
            hy_sn_min_volume[c] = hy_sn_volume[c];
        }
    }
    // period del rumore (reg6): 32/64/128 (rate fissi) oppure period del canale 2 x2
    int nper = ((hy_sn_noise_ctrl & 3) == 3) ? (hy_sn_period[2] << 1)
                                             : (1 << (5 + (hy_sn_noise_ctrl & 3)));
    if (nper <= 0) nper = 1;

    for (int i = 0; i < n; i++) {
        int32_t sample = 0;
        for (int c = 0; c < 3; c++) {                 // toni
            const int period = hy_sn_period[c];
            if (vol[c] < 15 && period > 0) {
                hy_sn_phase[c] -= HY_SN_CLK;
                while (hy_sn_phase[c] <= 0) {
                    hy_sn_phase[c] += (int64_t)HY_SN_RELOAD * period;
                    hy_sn_toggle[c] = -hy_sn_toggle[c];
                }
                sample += hy_sn_toggle[c] * (15 - vol[c]) * 6;
            }
        }
        if (vol[3] < 15) {                            // rumore
            hy_sn_phase[3] -= HY_SN_CLK;
            while (hy_sn_phase[3] <= 0) {
                hy_sn_phase[3] += (int64_t)HY_SN_RELOAD * nper;
                // shift LFSR (sn76496.cpp): white se bit2 di noise_ctrl, else periodic
                const uint32_t t2 = hy_sn_noise_lfsr & 0x04;
                const uint32_t t3 = hy_sn_noise_lfsr & 0x08;
                if ((t2 != 0) != ((t3 != 0) && (hy_sn_noise_ctrl & 0x04)))
                    hy_sn_noise_lfsr = (hy_sn_noise_lfsr >> 1) | 0x10000;
                else
                    hy_sn_noise_lfsr =  hy_sn_noise_lfsr >> 1;
            }
            sample += ((hy_sn_noise_lfsr & 1) ? 1 : -1) * (15 - vol[3]) * 6;
        }
        dst[i] += sample;
    }
}

// ============================================================ sound Z80 bus
// I/O MAPPATO IN MEMORIA. Mappa da MAME konami/trackfld.cpp sound_map (mirror
// compresi) — DIVERSA da hyperspt:
//   rd:  $0000-$1FFF ROM audio (8KB; $2000-$3FFF vuoto = 0x00, come la region)
//        $4000-$5FFF RAM 1KB mirrorata · $6000-$7FFF latch dal main ($1100)
//        $8000-$9FFF timer (cicli/1024)&0x0F
//        $C000-$DFFF *legge* = manda il latch al SN (trackfld_SN76489a_r)
//        $E000+ con (A&7)==2: VLM BUSY -> 0x10 (trackfld_speech_r)
//   wr:  $4000-$5FFF RAM · $A000-$BFFF latch SN · $C000-$DFFF trigger SN
//        $E000+ (A&7)==0 DAC · ==3 VLM ctrl (A8=ST, A9=RST) · ==4 VLM data
static uint8_t hy_snd_rd(uint16_t a)
{
    if (a < 0x4000) {                                     // ROM audio (8KB)
        if (a < 0x2000) return gfx_audio ? gfx_audio[a] : 0xFF;
        return 0x00;                                      // region non riempita (come MAME)
    }
    if (a < 0x6000) return hy_snd_ram ? hy_snd_ram[a & 0x03FF] : 0xFF;   // RAM 1KB mirrorata
    if (a < 0x8000) return hy_sound_latch;                // $6000: dal main ($1100)
    if (a < 0xA000) return (uint8_t)((hy_snd_cycles >> 10) & 0x0F);      // $8000: timer
    if (a < 0xC000) return 0xFF;                          // $A000: latch SN (write-only)
    if (a < 0xE000) { hy_sn76489_write(hy_sn_latch); return 0xFF; }      // $C000: legge = trigger
    // $E000-$FFFF: decodifica sui 3 bit bassi
    if ((a & 0x07) == 2) return hsvlm_busy() ? 0x10 : 0x00;              // $E002: VLM BUSY
    return 0xFF;
}

static void hy_snd_wr(uint16_t a, uint8_t v)
{
    if (a < 0x4000) return;                               // ROM
    if (a < 0x6000) { if (hy_snd_ram) hy_snd_ram[a & 0x03FF] = v; return; }
    if (a < 0xA000) return;                               // latch main / timer: sola lettura
    if (a < 0xC000) { hy_sn_latch = v; return; }          // $A000: latch SN
    if (a < 0xE000) { hy_sn76489_write(hy_sn_latch); return; }   // $C000: trigger SN
    switch (a & 0x07) {                                   // $E000-$FFFF
        case 0: hy_dac_sample = (int)v - 128; break;      // $E000: DAC 8 bit -> segno
        case 3:                                           // $E003: VLM control
            // trackfld_audio_device::trackfld_sound_w: l'indirizzo porta i pin.
            //   A8 (0x100) = ST (start)  ·  A9 (0x200) = RST (reset)
            // st/rst agiscono sui FRONTI dentro il device: chiamarli a ogni
            // scrittura e' corretto.
            hsvlm_st ((a & 0x0100) ? 1 : 0);
            hsvlm_rst((a & 0x0200) ? 1 : 0);
            break;
        case 4: hsvlm_data_w(v); break;                   // $E004: VLM data
        default: break;                                   // $E001 watchdog, resto: ignora
    }
}

static uint8_t hy_snd_in(uint16_t p)          { (void)p; return 0xFF; }   // niente porte
static void    hy_snd_out(uint16_t p, uint8_t v) { (void)p; (void)v; }
static uint8_t hy_snd_op(uint16_t a)          { return hy_snd_rd(a); }    // fetch = rd

static const Z80Bus hy_snd_bus = { hy_snd_rd, hy_snd_wr, hy_snd_in, hy_snd_out, hy_snd_op };

// ============================================================ audio task/core0
// GUADAGNO: stesso rapporto tarato su Hyper Sports (SN a fondo scala molto
// basso -> si amplifica; DAC AC-coupled clampato a ±3000 = ~8x il picco SN).
#define HY_AUD_GAIN   8

static void hy_render_audio(int frames)
{
    if (!hy_audio_ok || frames <= 0) return;
    if (frames > 256) frames = 256;

    // 0) SOUND Z80 AGGANCIATO AL CLOCK AUDIO (32kHz): il tempo di musica/effetti
    //    dipende dal sound Z80 in TEMPO REALE, non dal frame rate video.
    //    3.579.545/32.000 = 111.86 cicli Z80 per campione (accumulatore per la
    //    parte frazionaria). Lezione fase 5b di hyperspt.
    {
        static int64_t z80_acc = 0;
        z80_acc += (int64_t)frames * 3579545;
        int to_run = (int)(z80_acc / 32000);
        z80_acc -= (int64_t)to_run * 32000;
        int done = 0;
        while (done < to_run) {
            int slice = to_run - done; if (slice > 256) slice = 256;
            const int ret = ExecZ80(&hy_snd_cpu, slice);
            int ran = slice - ret; if (ran < 0) ran = 0;
            hy_snd_cycles += (uint32_t)ran;                 // timer $8000
            done += slice;
            if (hy_snd_irq_pending && (hy_snd_cpu.IFF & IFF_1)) {   // pulse dal main ($1081)
                IntZ80(&hy_snd_cpu, INT_RST38);
                hy_snd_irq_pending = 0;
            }
        }
    }

    // 1) SN76489: azzera e somma le onde
    memset(hy_sndbuf, 0, sizeof(int32_t) * frames);
    hy_sn_render_add(hy_sndbuf, frames);

    // 2) DAC AC-coupled: la variazione del campione diventa un impulso che
    //    decade -> niente componente continua (che fischia), attacchi percussivi.
    const int ds = hy_dac_sample;          // -128..127
    const int delta = ds - hy_dac_last;
    hy_dac_last = ds;
    hy_dac_env += delta;                    // dac_gain = 1
    if (hy_dac_env >  3000) hy_dac_env =  3000;
    if (hy_dac_env < -3000) hy_dac_env = -3000;

    // 2b) VOCE VLM5030 ("New world record!"): campioni ricampionati a 32kHz
    //     sommati nel mix PRIMA del gain complessivo.
    hsvlm_render_add(hy_sndbuf, frames);

    // 3) mix + clamp -> stereo (mono duplicato L/R)
    for (int i = 0; i < frames; i++) {
        int32_t v = hy_sndbuf[i] + hy_dac_env;
        hy_dac_env = (hy_dac_env * 15) / 16;   // decadimento veloce (passa-alto)
        v *= HY_AUD_GAIN;
        if (v >  32767) v =  32767;
        else if (v < -32768) v = -32768;
        hy_aud_out[i * 2]     = (int16_t)v;
        hy_aud_out[i * 2 + 1] = (int16_t)v;
    }
    audio_pce_write(hy_aud_out, frames);       // BLOCCANTE -> autoclock 32kHz
}

// Reset dello stato SN76489/DAC (chip spento = volumi a 15).
static void hy_sn_reset(void)
{
    for (int c = 0; c < 4; c++) {
        hy_sn_period[c] = 0;
        hy_sn_volume[c] = 15; hy_sn_min_volume[c] = 15;
        hy_sn_hold[c] = 0; hy_sn_phase[c] = 0; hy_sn_toggle[c] = 1;
    }
    hy_sn_latch_reg = 0; hy_sn_noise_ctrl = 0; hy_sn_noise_lfsr = 0x8000;
    hy_sn_latch = 0; hy_dac_sample = 0; hy_dac_last = 0; hy_dac_env = 0;
}

// init: alloca i buffer, resetta lo stato, avvia il codec/I2S.
static void hy_audio_init(void)
{
    hy_sn_reset();
    // VLM5030: la SPEECH ROM vlm.bin e' gia' caricata (hy_load_all gira PRIMA).
    // Rate nativo = clock/440; ricampionato a 32kHz dentro hsvlm_render_add.
    if (gfx_vlm) hsvlm_init(gfx_vlm, 8192, 32000);
    if (!hy_sndbuf)  hy_sndbuf  = (int32_t *)heap_caps_malloc(sizeof(int32_t) * 256, MALLOC_CAP_INTERNAL);
    if (!hy_aud_out) hy_aud_out = (int16_t *)heap_caps_malloc(sizeof(int16_t) * 512, MALLOC_CAP_INTERNAL);
    if (!hy_sndbuf || !hy_aud_out) return;     // audio disabilitato: il gioco gira comunque muto
    audio_pce_begin();
    hy_audio_ok = true;
}

// task audio sul CORE 0 (l'emulazione sta sul core 1). audio_pce_write e'
// bloccante -> il task si autoregola a 32kHz reali.
#define HY_AUD_TASK_CHUNK 64
static void hy_audio_task(void *arg)
{
    (void)arg;
    for (;;) {
        if (!hy_audio_ok) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }
        hy_render_audio(HY_AUD_TASK_CHUNK);
    }
}

// ============================================================ esecuzione CPU
// SOLO il main M6809 (1.536 MHz, 60.606 Hz -> 25344 cicli/frame) gira qui.
// Il sound Z80 sta nel task audio (core 0). IRQ vblank gated da LS259 bit7.
// (Track & Field NON usa l'NMI: nella machine "trackfld" e' collegato solo
//  vblank_irq — vedi trackfld.cpp:1257.)
static void hy_run_frame(void)
{
    int m_cyc = 0, safety = 0;
    const int SAFETY_LIMIT = 200000;
    while (m_cyc < HY_CYC_FRAME && safety < SAFETY_LIMIT) {
        int c = m6809_step(&hy_cpu);
        if (c <= 0) c = 1;
        m_cyc += c;
        safety++;
    }
    if (hy_irq_enable) m6809_irq(&hy_cpu);      // IRQ vblank del M6809
}

// ============================================================ scala + blit
// fb (256x224) -> gamebuf (784x588). PPA in hardware; fallback software
// nearest-neighbour. COPIATO VERBATIM da hyperspt.cpp (stessa risoluzione).
static void hy_scale(void)
{
#if HY_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};
        op.in.buffer         = fb;
        op.in.pic_w          = HY_W;  op.in.pic_h  = HY_H;
        op.in.block_w        = HY_W;  op.in.block_h = HY_H;
        op.in.block_offset_x = 0;     op.in.block_offset_y = 0;
        op.in.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer        = direct ? panel_fb : gamebuf;
        op.out.buffer_size   = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w         = direct ? LCD_H_RES : GW;
        op.out.pic_h         = direct ? LCD_V_RES : GH;
        op.out.block_offset_x= direct ? HY_OX : 0;
        op.out.block_offset_y= direct ? HY_OY : 0;
        op.out.srm_cm        = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle    = PPA_SRM_ROTATION_ANGLE_0;
        op.scale_x           = (float)GW / (float)HY_W;   // 3.0625 = 49/16
        op.scale_y           = (float)GH / (float)HY_H;   // 2.625  = 42/16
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
    const uint32_t xstep = ((uint32_t)HY_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)HY_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)y * ystep) >> 16) * HY_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void hy_flush_game(void)
{
    if (ppa_direct) return;                  // il PPA ha gia' scritto nel pannello
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(HY_OX, HY_OY, HY_OX + GW, HY_OY + GH, gamebuf);
}

// ---------------------------------------------------------------- barra volume
// Stessa barra di Hyper Sports / PC Engine. Il VOLUME e' gestito centralmente da
// input_bt (COIN-hold + SU/GIU, salvataggio NVS): qui si DISEGNA soltanto.
// ⚠️ Si disegna NEL FRAMEBUFFER NATIVO (fb) PRIMA di hy_scale(): cosi' viene
// scalata e mandata al pannello INSIEME al gioco, in un unico frame coerente
// (come blit separato dopo il flush lampeggiava).
static void hy_draw_vol_bar(void)
{
    if (!bt_vol_mode()) return;
    const int BW = 200, BH = 9, BX = (HY_W - BW) / 2, BY = 4;   // coord native
    const int vfill = BW * bt_vol_pct() / 100;
    for (int y = 0; y < BH; y++) {
        uint16_t *row = fb + (size_t)(BY + y) * HY_W + BX;
        for (int x = 0; x < BW; x++) {
            const bool border = (y < 1 || y >= BH - 1 || x < 1 || x >= BW - 1);
            row[x] = border ? 0xFFFF : (x < vfill ? 0x07E0 : 0x2104);
        }
    }
}

// ============================================================ task
static void hy_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };

    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)HY_W * HY_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    // ⇒ IL FRAMEBUFFER SI ALLOCA PIU' IN BASSO, DOPO L'AUDIO. Vedi la nota li'.

    lcd.clear_fb_black();
    // scritta di caricamento unica per tutti i giochi ARCADE, centrata:
    // "LOADING...SD" = 12 caratteri x 8 px x scala 6 = 576 px di larghezza
    hy_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                   TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    // RAM emulata $0000-$5FFF (INTERNA, azzerata)
    hy_ram = (uint8_t *)heap_caps_calloc(1, HY_RAM_SZ, MALLOC_CAP_INTERNAL);
    if (!hy_ram) hy_fatal(TR("RAM INTERNA ESAURITA (hy_ram)", "INTERNAL RAM FULL (hy_ram)"));

    // RAM del sound Z80 $4000-$43FF (1KB, INTERNA, azzerata)
    hy_snd_ram = (uint8_t *)heap_caps_calloc(1, 0x400, MALLOC_CAP_INTERNAL);
    if (!hy_snd_ram) hy_fatal(TR("RAM INTERNA ESAURITA (hy_snd_ram)", "INTERNAL RAM FULL (hy_snd_ram)"));

    if (!hy_load_all(err, sizeof(err))) hy_fatal(err);

#if HY_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    // reset hardware emulato
    memset(hy_ram, 0, HY_RAM_SZ);
    memset(hy_snd_ram, 0, 0x400);
    hy_irq_enable = 0; hy_flipscreen = 0; hy_sound_latch = 0; hy_snd_irq_last = 0;
    hy_in_system = 0xFF; hy_in0 = 0xFF; hy_in1 = 0xFF;
    hy_snd_irq_pending = 0; hy_snd_cycles = 0;

    memset(&hy_cpu, 0, sizeof(hy_cpu));
    m6809_bus_set(&hy_m6809_bus);            // callback di QUESTO gioco (vedi m6809_bus.h)
    m6809_reset(&hy_cpu);                    // PC dal vettore $FFFE (= $6000)

    // sound Z80: registra il bus PRIMA del reset (le callback globali del core
    // sono smistate da z80_bus), poi reset. IAutoReset=1: IntZ80 azzera da solo
    // la richiesta pendente.
    z80_bus_set(&hy_snd_bus);
    memset(&hy_snd_cpu, 0, sizeof(hy_snd_cpu));
    ResetZ80(&hy_snd_cpu);
    hy_snd_cpu.IRequest = INT_NONE; hy_snd_cpu.IAutoReset = 1; hy_snd_cpu.TrapBadOps = 0;

    // codec/I2S + stato SN76489, poi il task audio sul CORE 0 (gfx_audio e' gia'
    // caricato). Se l'init fallisce il gioco gira comunque muto.
    hy_audio_init();
    if (hy_audio_ok) {
        // ⭐ esito CONTROLLATO: lo stack di un task non ha ripiego in PSRAM, e
        // una create fallita in silenzio accusa la cosa sbagliata
        // ([[feedback_stack_task_prenotato_per_primo]]).
        if (xTaskCreatePinnedToCore(hy_audio_task, "hy_audio", 8192,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            hy_audio_ok = false;
    }
    if (!hy_audio_ok) {
        char m[64];
        snprintf(m, sizeof m, TR("AUDIO KO - RAM INTERNA LIBERA %luK, MAX %luK", "AUDIO KO - FREE INTERNAL RAM %luK, MAX %luK"),
                 (unsigned long)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                 (unsigned long)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
        hy_text_direct(40, LCD_V_RES / 2 + 80, m, 0xF800, 3);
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

        hy_read_inputs();                    // gamepad -> SYSTEM/IN0 (active low)
        hy_run_frame();                      // M6809 + IRQ vblank

        hy_render_bg();
        hy_render_sprites();
        hy_draw_vol_bar();                   // barra volume NEL fb (niente flicker)

        hy_scale();
        hy_flush_game();

        // USCITA: START tenuto 3 secondi -> torna al menu (come hyperspt / DL)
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

void hyprolym_start(void)
{
    // stack generoso (lezione task emulazione SPINNERINO/blktiger)
    xTaskCreatePinnedToCore(hy_task, "hyprolym", 16384, nullptr, 5, nullptr, 1);
}

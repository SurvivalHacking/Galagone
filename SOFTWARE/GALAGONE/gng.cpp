// ============================================================================
// gng.cpp — Ghosts'n Goblins (Capcom 1985) su CABINATONE (ESP32-P4).
// FASE 2: video + input + menu. L'audio arriva in fase 3 (qui il soundlatch si
// scrive e basta, il Z80 sonoro non gira).
//
// Hardware (src/mame/capcom/gng.cpp, MAME master — verificato riga per riga):
//   main   MC6809 @ XTAL 12MHz/2 = 6 MHz in ingresso -> **E = 1.5 MHz**
//          (il 6809 divide per 4 internamente), IRQ su vblank (irq0_line_hold)
//   sound  Z80 @ 12MHz/4 = 3 MHz, IRQ periodico a 4*60 = 240 Hz
//   audio  2x YM2203 @ 12MHz/8 = **1.5 MHz** (NON 3.579545: quel valore, che
//          gira nei porting piu' vecchi, darebbe l'intonazione sbagliata)
//   video  256x224, set_raw(6MHz, 384,0,256, 262,16,240) -> 59.6386 Hz,
//          **area visibile = righe 16..239 del quadro**, come Black Tiger
//   palette 256 colori in RAM lato CPU, formato RGBx_444 su due banchi
//          ($3800 = byte ALTO, $3900 = byte BASSO)
//
// Set ROM: **gngb** (i file gg1..gg17). ROM e grafica su SD in /gng/, prodotte
// da romconv_gng.py (grafica gia' deinterlacciata a 1 byte/pixel).
//
// La LOGICA di emulazione viene dal porting collaudato dello SPINNERINO
// (machines/gng/gng.cpp, versione S3/sambi), ma con tre cose rimesse a posto
// secondo MAME — vedi i commenti marcati [FIX] piu' sotto:
//   [FIX 1] mainlatch LS259: q0 = flipscreen (invertito), q1 = reset del Z80
//           sonoro (invertito), q2/q3 = contamonete. Non esiste nessun bit di
//           "IRQ enable": il vblank IRQ e' incondizionato.
//   [FIX 2] sprite RAM BUFFERIZZATA: la scrittura a $3C00 copia $1E00-$1FFF in
//           un buffer, ed e' quel buffer che si disegna (buffered_spriteram8).
//   [FIX 3] priorita' BG: MAME disegna BG-dietro, poi gli sprite, poi la parte
//           DAVANTI dei tile con attr bit3 (group 1), esclusi i pen 0 e 6
//           (set_transmask(1, 0x41, 0xbe)).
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
  #define GNG_HAS_PPA 1
#else
  #define GNG_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "sd_rom.h"
#include "input_bt.h"
#include "font8x8.h"
#include "cpus/m6809/m6809.h"
#include "m6809_bus.h"
#include "cpus/z80/Z80.h"
#include "z80_bus.h"
#include "audio_pce.h"
#include "gng.h"

// core FM di MAME (fm.c, versione trimmata a solo YM2203, la stessa che usa
// Black Tiger). fm.h e' C puro e NON ha guardie __cplusplus: senza extern "C"
// i simboli verrebbero cercati decorati.
extern "C" {
#include "fm.h"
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
#define GNG_W       256          // area visibile
#define GNG_H       224
// PRIMA RIGA VISIBILE: set_raw(..., 262, 16, 240) -> le righe 16..239 del
// quadro. Sprite e tilemap lavorano in coordinate QUADRO, quindi lo schermo
// parte da 16: renderizzando da 0 l'immagine risulterebbe slittata.
#define GNG_YOFF    16

// dimensione a schermo: 784x588 = 4:3 esatto, 98% dell'altezza.
// scale_x = 49/16, scale_y = 42/16 = multipli esatti del passo del PPA.
// Copiato verbatim da blktiger/hyperspt: stessa risoluzione nativa.
#define GW          784
#define GH          588
#define GNG_OX      ((LCD_H_RES - GW) / 2)   // 120
#define GNG_OY      ((LCD_V_RES - GH) / 2)   // 6

// PACING. 6.000.000 / (384*262) = 59.6386 Hz -> 16767 us.
// GNG_SPEED_PCT alza/abbassa la velocita': 100 = identico alla scheda vera.
#define GNG_SPEED_PCT 100
#define FRAME_US    (16767 * 100 / GNG_SPEED_PCT)

// cicli per frame: E = 6 MHz / 4 = 1.5 MHz
#define GNG_CYC_FRAME  25151     // 1500000 / 59.6386

// ------------------------------------------------------------------- memoria
static uint8_t *rom_fixed  = nullptr;   // CPU $6000-$FFFF     40K  PSRAM
static uint8_t *rom_bank   = nullptr;   // 5 banchi da 8K      40K  PSRAM
static uint8_t *rom_snd    = nullptr;   // Z80 sonoro          32K  PSRAM (fase 3)
static uint8_t *gfx_chars  = nullptr;   // 1024 x 8x8          64K  PSRAM
static uint8_t *gfx_tiles  = nullptr;   // 1024 x 16x16       256K  PSRAM
static uint8_t *gfx_sprites= nullptr;   // 1024 x 16x16       256K  PSRAM

// RAM emulata: piccola e caldissima -> INTERNA (~14KB in tutto).
// ⭐ ALLOCATA A RUNTIME, MAI statica: in questo binario convivono sette
// emulatori e un array statico si prende la RAM interna SEMPRE, anche mentre
// gira un altro gioco (e' cosi' che Black Tiger uccideva il PC Engine).
// ⚠️ le dimensioni sono macro: su un puntatore sizeof() darebbe 4, quindi i
// memset DEVONO usare queste.
#define RAM_SZ      0x2000       // $0000-$1DFF RAM + $1E00-$1FFF sprite RAM
#define FGRAM_SZ    0x0800       // $2000-$27FF
#define BGRAM_SZ    0x0800       // $2800-$2FFF
#define SPRBUF_SZ   0x0200       // copia bufferizzata della sprite RAM
#define PAL_SZ      0x0100       // 256 voci per banco
#define CHARBLANK_SZ (1024 / 8)

static uint8_t *ram     = nullptr;
static uint8_t *fgram   = nullptr;
static uint8_t *bgram   = nullptr;
static uint8_t *sprbuf  = nullptr;      // [FIX 2] buffered_spriteram8
static uint8_t *pal_hi  = nullptr;      // $3800-$38FF (write8_ext) = byte ALTO
static uint8_t *pal_lo  = nullptr;      // $3900-$39FF (write8)     = byte BASSO
static uint16_t *pal565 = nullptr;      // 256 voci convertite

// Buffer della sezione audio: dichiarati QUI e non piu' sotto, perche'
// gng_alloc_ram() li alloca insieme al resto della RAM emulata.
static uint8_t *sndram  = nullptr;      // RAM del Z80 sonoro $C000-$C7FF (2K)
static int32_t (*ym_buf)[256] = nullptr;// uscita per chip (mono, INT32)
static int16_t *aud_out = nullptr;      // PCM stereo interlacciato per l'I2S

// registri hardware
static m6809_state gng_cpu;
static int      bank_sel   = 0;         // $3E00
static uint16_t scrollx = 0, scrolly = 0;   // $3B08/09, $3B0A/0B
// scritti dal 6809 (core 1) e letti dal Z80 sonoro (core 0): volatile.
static volatile uint8_t soundlatch = 0; // $3A00
static uint8_t  flipscreen = 0;         // LS259 q0 (invertito)
static volatile bool snd_reset = true;  // LS259 q1 (invertito): reset asserito
static uint8_t  in_system = 0xFF, in_p1 = 0xFF, in_p2 = 0xFF;   // active low

// DIP: valori di default di MAME (secondo argomento di PORT_DIPNAME).
//   DSW1 0xDF = 1C/1C, coinage su Coin A, DEMO SOUNDS ON, service off, no flip
//   DSW2 0xFB = 3 vite, UPRIGHT, bonus 20K/70K/70K, difficolta' Normal
static uint8_t  dsw1 = 0xDF, dsw2 = 0xFB;

// ------------------------------------------------------------------- video
static uint16_t *fb      = nullptr;     // 256x224 RGB565 (render nativo)
static uint16_t *gamebuf = nullptr;     // 784x588 RGB565 (solo senza PPA)
static size_t   fb_sz, gb_sz;
static uint8_t *char_blank = nullptr;   // char interamente trasparenti (pen 3)
static inline bool is_blank_char(int c) { return (char_blank[c >> 3] >> (c & 7)) & 1; }

#if GNG_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
#endif
static bool  ppa_ok = false;
static bool  ppa_direct = false;
static void *panel_fb = nullptr;
static bool  fb_internal = false;

// ============================================================ callback M6809
// Il core dichiara m6809_read/write/read_opcode come GLOBALI senza contesto:
// qui sono static e si registrano con m6809_bus_set() (vedi m6809_bus.h), che
// e' obbligatorio perche' nel binario ci sono gia' Hyper Sports e Hyper
// Olympic con le loro.
// Mappa presa da gng_state::gng_main_map, MAME master.

static uint8_t gng_rd(m6809_state *s, uint16_t a)
{
    (void)s;
    if (a < 0x2000) return ram[a];                  // RAM + sprite RAM
    if (a < 0x2800) return fgram[a - 0x2000];
    if (a < 0x3000) return bgram[a - 0x2800];
    if (a < 0x3005) {
        switch (a) {
            case 0x3000: return in_system;
            case 0x3001: return in_p1;
            case 0x3002: return in_p2;
            case 0x3003: return dsw1;
            default:     return dsw2;               // 0x3004
        }
    }
    // finestra bancata $4000-$5FFF (5 banchi da 8K, consecutivi su SD)
    if (a >= 0x4000 && a < 0x6000)
        return rom_bank[bank_sel * 0x2000 + (a - 0x4000)];
    if (a >= 0x6000) return rom_fixed[a - 0x6000];
    return 0xFF;                                    // $3005-$3FFF: solo scrittura
}

// nessuna cifratura su GnG: l'opcode si legge dallo stesso spazio dei dati
static uint8_t gng_op(m6809_state *s, uint16_t a) { return gng_rd(s, a); }

static void gng_wr(m6809_state *s, uint16_t a, uint8_t v)
{
    (void)s;
    if (a < 0x2000) { ram[a] = v; return; }
    if (a < 0x2800) { fgram[a - 0x2000] = v; return; }
    if (a < 0x3000) { bgram[a - 0x2800] = v; return; }

    if (a >= 0x3800 && a < 0x3900) { pal_hi[a & 0xFF] = v; return; }   // write8_ext
    if (a >= 0x3900 && a < 0x3A00) { pal_lo[a & 0xFF] = v; return; }   // write8

    if (a == 0x3A00) { soundlatch = v; return; }

    // scroll BG: coppie lo/hi, valore a 9 bit utili (tilemap 512x512)
    if (a == 0x3B08) { scrollx = (scrollx & 0xFF00) | v; return; }
    if (a == 0x3B09) { scrollx = (scrollx & 0x00FF) | ((uint16_t)v << 8); return; }
    if (a == 0x3B0A) { scrolly = (scrolly & 0xFF00) | v; return; }
    if (a == 0x3B0B) { scrolly = (scrolly & 0x00FF) | ((uint16_t)v << 8); return; }

    // [FIX 2] $3C00 = buffered_spriteram8::write. Sulla scheda vera e' un
    // circuito DMA che copia la sprite RAM della CPU in un buffer (e nel
    // frattempo tiene ferma la CPU). Il porting SPINNERINO leggeva la sprite
    // RAM viva: si vedono gli sprite a meta' aggiornamento.
    if (a == 0x3C00) { memcpy(sprbuf, ram + 0x1E00, SPRBUF_SZ); return; }

    // [FIX 1] mainlatch LS259 $3D00-$3D07, write_d0 (conta solo il bit 0):
    //   q0 -> flip_screen_set, INVERTITO
    //   q1 -> reset del Z80 sonoro + reset dei due YM, INVERTITO
    //   q2/q3 -> contamonete (ignorati)
    // Il porting SPINNERINO usava q3 = flipscreen e q5 = "abilita IRQ": bit
    // che su questa scheda non esistono. Funzionava per caso, perche' il gioco
    // non scrive mai q5 e il suo default era "IRQ abilitato".
    if (a >= 0x3D00 && a < 0x3D08) {
        const int st = v & 1;
        switch (a & 7) {
            case 0: flipscreen = !st; break;
            case 1: snd_reset  = !st; break;   // fase 3: tiene fermo il Z80
            default: break;
        }
        return;
    }

    // bank switch $3E00 (MAME bankswitch_w, verbatim)
    if (a == 0x3E00) { bank_sel = (v == 4) ? 4 : (v & 0x03); return; }
}

static const M6809Bus gng_m6809_bus = { gng_rd, gng_wr, gng_op };

// ============================================================ palette
// PALETTE(config, m_palette).set_format(palette_device::RGBx_444, 256):
// R nei bit 12-15, G 8-11, B 4-7, x 0-3 del valore a 16 bit; il byte ALTO e'
// quello scritto a $3800 (write8_ext), il basso quello a $3900.
//   -> R = pal_hi>>4, G = pal_hi&15, B = pal_lo>>4
// 4 bit -> 5/6 replicando i bit alti (come palexpand<4> di MAME).
static void gng_build_palette(void)
{
    for (int i = 0; i < 256; i++) {
        const uint8_t r = (pal_hi[i] >> 4) & 0x0F;
        const uint8_t g =  pal_hi[i]       & 0x0F;
        const uint8_t b = (pal_lo[i] >> 4) & 0x0F;
        pal565[i] = (uint16_t)((((r << 1) | (r >> 3)) << 11) |
                               (((g << 2) | (g >> 2)) <<  5) |
                                ((b << 1) | (b >> 3)));
    }
}

// basi colore dalla GFXDECODE: chars 0x80 (16 gruppi x 4), tiles 0x00
// (8 gruppi x 8), sprites 0x40 (4 gruppi x 16).
#define PAL_TILE_BASE    0x00
#define PAL_SPRITE_BASE  0x40
#define PAL_CHAR_BASE    0x80

// ============================================================ render
// Tilemap BG: 32x32 tile da 16x16 = 512x512, **TILEMAP_SCAN_COLS** ->
// indice = col*32 + row. Attributo a +0x400.
//   code = bgram[i] + ((attr & 0xc0) << 2)   (10 bit, 1024 tile)
//   color = attr & 0x07 ; group = (attr >> 3) & 1
//   flipx = attr bit4 ; flipy = attr bit5   (TILE_FLIPYX((attr & 0x30) >> 4))
//
// PASSATA DI FONDO. Disegna TUTTI i tile per intero: in MAME i pixel del
// group 1 che non sono pen 0/6 restano al valore precedente del bitmap e
// vengono coperti dalla passata di testa; disegnarli qui e poi ricoprirli da'
// lo stesso risultato senza lasciare buchi.
static void gng_render_bg_back(void)
{
    for (int y = 0; y < GNG_H; y++) {
        const int bgy  = (y + GNG_YOFF + scrolly) & 0x1FF;
        const int trow = bgy >> 4, ty = bgy & 15;
        uint16_t *dst = fb + (size_t)y * GNG_W;

        int x = 0, bgx = scrollx & 0x1FF;
        while (x < GNG_W) {
            const int tcol = bgx >> 4, tx = bgx & 15;
            int n = 16 - tx;
            if (x + n > GNG_W) n = GNG_W - x;

            const int i = (tcol & 0x1F) * 32 + (trow & 0x1F);   // SCAN_COLS
            const uint8_t a = bgram[i + 0x400];
            const int code  = bgram[i] + ((a & 0xC0) << 2);
            const int py    = (a & 0x20) ? (15 - ty) : ty;      // flipy
            const uint8_t  *tp = gfx_tiles + (size_t)code * 256 + py * 16;
            const uint16_t *cp = pal565 + PAL_TILE_BASE + (a & 0x07) * 8;

            if (a & 0x10) for (int k = 0; k < n; k++) dst[x + k] = cp[tp[15 - tx - k]];
            else          for (int k = 0; k < n; k++) dst[x + k] = cp[tp[tx + k]];

            x  += n;
            bgx = (bgx + n) & 0x1FF;
        }
    }
}

// [FIX 3] PASSATA DI TESTA: solo i tile con group 1 (attr bit3), e di quelli
// solo i pixel diversi da 0 e 6 — set_transmask(1, 0x41, 0xbe): nella meta'
// davanti i pen 0 e 6 sono trasparenti. I tile group 0 non compaiono affatto
// davanti (transmask 0xff). E' cosi' che il personaggio passa DIETRO a certe
// colonne e strutture.
static void gng_render_bg_front(void)
{
    for (int y = 0; y < GNG_H; y++) {
        const int bgy  = (y + GNG_YOFF + scrolly) & 0x1FF;
        const int trow = bgy >> 4, ty = bgy & 15;
        uint16_t *dst = fb + (size_t)y * GNG_W;

        int x = 0, bgx = scrollx & 0x1FF;
        while (x < GNG_W) {
            const int tcol = bgx >> 4, tx = bgx & 15;
            int n = 16 - tx;
            if (x + n > GNG_W) n = GNG_W - x;

            const int i = (tcol & 0x1F) * 32 + (trow & 0x1F);
            const uint8_t a = bgram[i + 0x400];
            if (a & 0x08) {                         // group 1: ha una parte davanti
                const int code = bgram[i] + ((a & 0xC0) << 2);
                const int py   = (a & 0x20) ? (15 - ty) : ty;
                const uint8_t  *tp = gfx_tiles + (size_t)code * 256 + py * 16;
                const uint16_t *cp = pal565 + PAL_TILE_BASE + (a & 0x07) * 8;
                if (a & 0x10) for (int k = 0; k < n; k++) {
                    const uint8_t v = tp[15 - tx - k];
                    if (v != 0 && v != 6) dst[x + k] = cp[v];
                }
                else for (int k = 0; k < n; k++) {
                    const uint8_t v = tp[tx + k];
                    if (v != 0 && v != 6) dst[x + k] = cp[v];
                }
            }
            x  += n;
            bgx = (bgx + n) & 0x1FF;
        }
    }
}

// Sprite: 128 entry da 4 byte nel buffer, 16x16 4bpp, pen 15 trasparente.
// MAME scorre dal fondo verso 0, cosi' l'entry 0 finisce disegnata per ultima
// (sopra le altre): stesso ordine qui.
//   sx = spr[3] - 0x100 * (attr & 0x01)
//   sy = spr[2]                       (coordinate QUADRO -> -GNG_YOFF)
//   code = spr[0] + ((attr << 2) & 0x300)
//   color = (attr >> 4) & 3 ; flipx = attr & 0x04 ; flipy = attr & 0x08
static void gng_render_sprites(void)
{
    for (int offs = SPRBUF_SZ - 4; offs >= 0; offs -= 4) {
        const uint8_t attr = sprbuf[offs + 1];
        const int sx = sprbuf[offs + 3] - 0x100 * (attr & 0x01);
        const int sy = sprbuf[offs + 2] - GNG_YOFF;
        if (sx <= -16 || sx >= GNG_W || sy <= -16 || sy >= GNG_H) continue;

        const int code = sprbuf[offs] + ((attr << 2) & 0x300);
        const uint16_t *cp = pal565 + PAL_SPRITE_BASE + ((attr >> 4) & 3) * 16;
        const uint8_t  *sp = gfx_sprites + (size_t)code * 256;
        const bool fx = attr & 0x04, fy = attr & 0x08;

        const int px0 = (sx < 0) ? -sx : 0;
        const int px1 = (sx + 16 > GNG_W) ? (GNG_W - sx) : 16;
        const int py0 = (sy < 0) ? -sy : 0;
        const int py1 = (sy + 16 > GNG_H) ? (GNG_H - sy) : 16;

        for (int py = py0; py < py1; py++) {
            uint16_t *dst = fb + (size_t)(sy + py) * GNG_W + sx;
            const uint8_t *row = sp + (fy ? (15 - py) : py) * 16;
            if (fx) for (int px = px0; px < px1; px++) {
                const uint8_t v = row[15 - px];
                if (v != 15) dst[px] = cp[v];
            }
            else for (int px = px0; px < px1; px++) {
                const uint8_t v = row[px];
                if (v != 15) dst[px] = cp[v];
            }
        }
    }
}

// Testo/FG: 32x32 tile da 8x8, 2bpp, pen 3 trasparente, colori 0x80-0xBF.
// TILEMAP_SCAN_ROWS, nessuno scroll, coordinate quadro -> righe 2..29.
static void gng_render_fg(void)
{
    for (int trow = GNG_YOFF / 8; trow < GNG_YOFF / 8 + 28; trow++) {
        const int sy = trow * 8 - GNG_YOFF;
        for (int tcol = 0; tcol < 32; tcol++) {
            const int i = trow * 32 + tcol;
            const uint8_t a = fgram[i + 0x400];
            const int code  = fgram[i] + ((a & 0xC0) << 2);
            // in gioco la gran parte dei 896 tile e' vuota: saltarli (mappa
            // calcolata una volta al caricamento) toglie quasi tutto il costo
            if (is_blank_char(code)) continue;
            const uint16_t *cp = pal565 + PAL_CHAR_BASE + (a & 0x0F) * 4;
            const uint8_t *tp = gfx_chars + (size_t)code * 64;
            const bool fx = a & 0x10, fy = a & 0x20;
            for (int py = 0; py < 8; py++) {
                uint16_t *dst = fb + (size_t)(sy + py) * GNG_W + tcol * 8;
                const uint8_t *row = tp + (fy ? (7 - py) : py) * 8;
                if (fx) for (int px = 0; px < 8; px++) {
                    const uint8_t v = row[7 - px];
                    if (v != 3) dst[px] = cp[v];
                }
                else for (int px = 0; px < 8; px++) {
                    const uint8_t v = row[px];
                    if (v != 3) dst[px] = cp[v];
                }
            }
        }
    }
}

// ============================================================ testo di servizio
static void gng_text_in(uint16_t *dst, int dw, int dh,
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

// testo blittato DIRETTAMENTE sul pannello (schermate di caricamento/errore,
// quando i buffer grossi non ci sono ancora). Buffer INTERNO: la PSRAM scritta
// dalla CPU e riletta dal DMA si vede nera se non sincronizzata.
static void gng_text_direct(int x, int y, const char *s, uint16_t fg, int SC)
{
    const int n = (int)strlen(s);
    const int W = n * 8 * SC, H = 8 * SC;
    if (W <= 0 || x + W > LCD_H_RES) return;
    uint16_t *buf = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_INTERNAL);
    if (!buf) return;
    memset(buf, 0, (size_t)W * H * 2);
    gng_text_in(buf, W, H, 0, 0, s, fg, SC);
    lcd.lcd_draw_bitmap(x, y, x + W, y + H, buf);
    heap_caps_free(buf);
}

// mostra un errore a tutto schermo e aspetta FIRE (niente fallback muto)
static void gng_fatal(const char *msg)
{
    lcd.clear_fb_black();
    gng_text_direct(60, 200, TR("GHOSTS'N GOBLINS - ERRORE", "GHOSTS'N GOBLINS - ERROR"), 0xF800, 4);
    gng_text_direct(60, 280, msg, 0xFFFF, 2);
    gng_text_direct(60, 340, TR("Lanciare romconv_gng.py e copiare", "Run romconv_gng.py and copy"), 0x8C51, 2);
    gng_text_direct(60, 370, TR("la cartella gng in /gng/ sulla SD.", "the gng folder to /gng/ on the SD."), 0x8C51, 2);
    gng_text_direct(60, 430, TR("FIRE = torna al menu", "FIRE = back to menu"), 0xFFE0, 2);
    uint8_t prev = bt_get_buttons();
    for (;;) {
        uint8_t b = bt_get_buttons(), e = b & ~prev; prev = b;
        if (e & (B_FIRE | B_START)) break;
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    esp_restart();
}

// ============================================================ RAM + SD
static bool gng_alloc_ram(char *err, size_t errlen)
{
    struct { void **dst; size_t n; const char *what; } R[] = {
        { (void **)&ram,        RAM_SZ,       "ram"        },
        { (void **)&fgram,      FGRAM_SZ,     "fgram"      },
        { (void **)&bgram,      BGRAM_SZ,     "bgram"      },
        { (void **)&sprbuf,     SPRBUF_SZ,    "sprbuf"     },
        { (void **)&pal_hi,     PAL_SZ,       "pal_hi"     },
        { (void **)&pal_lo,     PAL_SZ,       "pal_lo"     },
        { (void **)&pal565,     256 * 2,      "pal565"     },
        { (void **)&char_blank, CHARBLANK_SZ, "char_blank" },
        { (void **)&sndram,     0x800,        "sndram"     },
        { (void **)&ym_buf,     2 * 256 * 4,  "ym_buf"     },
        { (void **)&aud_out,    512 * 2,      "aud_out"    },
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

static bool gng_load_all(char *err, size_t errlen)
{
    static const struct { const char *p; size_t n; } F[] = {
        { "/sdcard/gng/code.bin",    40960 },
        { "/sdcard/gng/bank.bin",    40960 },
        { "/sdcard/gng/snd.bin",     32768 },
        { "/sdcard/gng/chars.bin",   1024 *  64 },
        { "/sdcard/gng/tiles.bin",   1024 * 256 },
        { "/sdcard/gng/sprites.bin", 1024 * 256 },
    };
    uint8_t **D[6] = { &rom_fixed, &rom_bank, &rom_snd,
                       &gfx_chars, &gfx_tiles, &gfx_sprites };

    if (!sd_mount_ready()) { snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED")); return false; }
    for (int i = 0; i < 6; i++) {
        if (*D[i]) continue;
        *D[i] = (uint8_t *)heap_caps_malloc(F[i].n, MALLOC_CAP_SPIRAM);
        if (!*D[i]) { snprintf(err, errlen, TR("PSRAM ESAURITA (%s)", "PSRAM FULL (%s)"), F[i].p); return false; }
        if (sd_read_exact(F[i].p, *D[i], F[i].n) != F[i].n) {
            snprintf(err, errlen, TR("MANCA/ERRATO %s", "MISSING/BAD %s"), F[i].p);
            return false;
        }
    }
    return true;
}

// ============================================================ input
// INPUT_PORTS_START(gng), tutto ACTIVE LOW (0 = premuto):
//   SYSTEM ($3000): b0 START1, b1 START2, b5 SERVICE1, b6 COIN1, b7 COIN2
//   P1     ($3001): b0 RIGHT, b1 LEFT, b2 DOWN, b3 UP, b4 BUTTON1, b5 BUTTON2
//   P2     ($3002): comandi del 2o giocatore (cocktail): a riposo.
// GnG ha DUE pulsanti: BUTTON1 = lancia l'arma, BUTTON2 = salto. Il bridge C6
// ne fornisce due (FIRE 0x10 e EXTRA 0x80 = tasto B sui pad Xbox).
static void gng_read_inputs(void)
{
    const uint8_t b = bt_get_buttons();
    uint8_t sys = 0xFF, p1 = 0xFF;

    if (b & B_RIGHT) p1 &= ~0x01;
    if (b & B_LEFT)  p1 &= ~0x02;
    if (b & B_DOWN)  p1 &= ~0x04;
    if (b & B_UP)    p1 &= ~0x08;
    if (b & B_FIRE)  p1 &= ~0x10;      // BUTTON1 = arma
    if (b & B_EXTRA) p1 &= ~0x20;      // BUTTON2 = salto

    if (b & B_START) sys &= ~0x01;     // START1
    if (b & B_COIN)  sys &= ~0x40;     // COIN1

    in_system = sys; in_p1 = p1;
}

// ============================================================ AUDIO
// Z80 sonoro @ 3 MHz + 2x YM2203 @ 1.5 MHz, mappa da gng_state::sound_map:
//   $0000-$7FFF ROM · $C000-$C7FF RAM · $C800 soundlatch (lettura)
//   $E000/$E001 = ym1 · $E002/$E003 = ym2 (in MAME solo in SCRITTURA)
//
// ⭐ Cosa fa davvero il ROM sonoro (letto dal binario, non supposto):
//   $0000: IM 1 / LD SP,$C800 / JP $00E5
//   $00E5: init dei due chip, poi **EI ; JR $-3** = ciclo stretto a vuoto:
//          TUTTO il lavoro sta nell'handler.
//   $0038: DI / JP $00D4 -> INC ($C000) (contatore) + CALL $010E (comando) +
//          tre sequencer ($031A, $0620, $0A68). Nessun RETI: RET normale.
//   $010E: confronta il latch con la copia in $C001 e fa **RET Z** se uguale
//          (fronte in software); **$FF = sentinella "nessun comando"**;
//          `AND $3F` + `RST $30` sulla tabella a $0120.
//   Il ROM **non legge mai** $E000/$E002: niente attesa del flag BUSY, e i due
//   YM non generano interrupt (in MAME nessun irq handler e' collegato).
//
// ⭐ Quindi l'UNICO motore dell'audio e' l'IRQ periodico a **240 Hz** del
// machine config (set_periodic_int(irq0_line_hold, 4*60)). Per questo il Z80
// sonoro gira sul **task audio (core 0), agganciato al clock dei 32 kHz** e non
// al frame video: se lo ritmasse il video, un calo di fps rallenterebbe la
// musica (e' esattamente il bug tempo/pitch gia' pagato su Hyper Sports).
#define AUD_RATE      PCE_SAMPLERATE     // 32000 (clock I2S dell'ES8311)
#define YM_CLOCK      1500000            // XTAL 12MHz/8, "verified on PCB"
#define SND_CPU_HZ    3000000            // XTAL 12MHz/4, "verified on PCB"
#define SND_IRQ_HZ    240                // 4*60
#define AUD_TASK_CHUNK 64                // campioni per giro del task audio

// GUADAGNO. MAME instrada ogni chip con FM (canali 0,1,2) a 0.40 e SSG
// (canale 3) a 0.20: la parte a onde quadre vale META' della FM. Ogni YM2203
// esce a fondo scala +-32767, quindi due chip sommati vanno attenuati.
// Peggior caso con questi valori: (32767 + 16099) * 2 / 3 = 32577 < 32767,
// cioe' non tosa mai. Da ritoccare a orecchio se risulta basso/distorto.
#define AUD_GAIN_NUM  1
#define AUD_GAIN_DEN  3

// Guadagno della sola sezione SSG (gli EFFETTI) rispetto alla FM (la musica).
// Vedi la nota in ay_render_add: misurato, non tarato a caso. Alzarlo se gli
// effetti restano coperti, abbassarlo se coprono la musica.
#define GNG_SSG_NUM   4
#define GNG_SSG_DEN   1

// (sndram / ym_buf / aud_out sono dichiarati nella sezione memoria in alto:
//  li alloca gng_alloc_ram insieme al resto della RAM emulata)
static Z80      snd_cpu;
static void    *ym[2]   = { nullptr, nullptr };
static bool     audio_ok = false;
static bool     snd_was_reset = true;    // solo task audio (rileva il rilascio)
static uint32_t z80_acc = 0, irq_acc = 0;// accumulatori frazionari

// ------------------------------------------------------------ sezione SSG
// ⭐ fm.c NON emula la parte SSG del YM2203: la delega a queste callback, e con
// callback vuote si perde tutta la parte a onde quadre (su GnG: buona parte
// degli effetti). Questo AY-3-8910 e' lo stesso di blktiger.cpp — copiato e non
// condiviso di proposito: Black Tiger e' chiuso e collaudato, non lo tocco.
// Serve UNA istanza PER CHIP, quindi `param` deve essere distinto: si passa
// &ay[i] a ym2203_init e lo si ricava nelle callback.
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

static const int16_t AY_VOL[16] = {   // ~3dB/passo, 16 livelli
    0, 55, 78, 111, 158, 224, 316, 447, 632, 894, 1265, 1789, 2530, 3578, 5060, 7155 };

static void ay_reset(AY &A)
{
    memset(A.reg, 0, sizeof(A.reg));
    A.latch = 0; A.lfsr = 1; A.noise_bit = 0;
    A.phase[0] = A.phase[1] = A.phase[2] = 0.0f;
    A.noise_ph = A.env_ph = 0.0f;
    A.env_pos = 15; A.env_dir = -1; A.env_stop = false;
    if (A.clock < 1.0f) A.clock = (float)(YM_CLOCK / 2);   // finche' non arriva set_clock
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
        float nper = (float)(A.reg[6] & 0x1F); if (nper < 1) nper = 1;
        A.noise_ph += (CK / (16.0f * nper)) / Fs;
        while (A.noise_ph >= 1.0f) {
            A.noise_ph -= 1.0f;
            A.lfsr = (A.lfsr >> 1) ^ ((A.lfsr & 1) ? 0x12000u : 0u);   // x^17+x^14
            A.noise_bit = A.lfsr & 1;
        }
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
        // ⭐ GUADAGNO DEGLI EFFETTI. Prima era 3/4, seguendo il rapporto di MAME
        // (FM 0.40 / PSG 0.20): risultato, effetti inudibili sotto la musica.
        // MISURATO offline (harness p6_ay/p7_all: ROM sonoro vero su core Z80 +
        // questa stessa funzione), picco nel mix finale:
        //     lancio arma ($06)  1341 = -27.8 dBFS      altri effetti  782..1060
        //     con x2             3578 = -19.2 dBFS
        //     con x3             5366 = -15.7 dBFS
        //     con x4             7152 = -13.2 dBFS   <- valore attuale (richiesto)
        // Il ROM usa volumi SSG 7..11 su 15, quindi parte gia' ~24 dB sotto il
        // suo massimo: attenuare ancora lo rendeva inutile. Su Black Tiger, dove
        // gli effetti si sentono bene, questa sezione sta a x1.5.
        // ⚠️ A x4 il CASO PEGGIORE TEORICO esce dal fondo scala e viene tosato
        // dal clamp: (21465*4 + 32767)/3 = 39542 > 32767. Serve pero' che i tre
        // canali SSG stiano insieme a volume 15, che in GnG non capita mai (il
        // ROM scrive 7..11). Col caso realistico peggiore misurato — l'effetto
        // piu' forte, il $08, insieme alla musica — si resta intorno a 19500,
        // quindi in pratica non tosa. Se si sentisse un fruscio sporco sui
        // colpi piu' forti, e' questo: tornare a x3 o attenuare la FM.
        dst[i] += mix * GNG_SSG_NUM / GNG_SSG_DEN;
    }
}

static inline AY &ay_of(void *p) { return *(AY *)p; }
static void gng_ssg_set_clock(void *p, int c) { if (c > 0) ay_of(p).clock = (float)c; }
static void gng_ssg_write(void *p, int a, int d)
{
    AY &A = ay_of(p);
    if (a == 0) { A.latch = (uint8_t)(d & 0x0F); return; }   // porta indirizzo
    ay_reg_write(A, A.latch, (uint8_t)d);                    // porta dato
}
static int  gng_ssg_read(void *p)  { AY &A = ay_of(p); return A.reg[A.latch & 0x0F]; }
static void gng_ssg_reset(void *p) { ay_reset(ay_of(p)); }
static const ssg_callbacks gng_ssg_cb = {
    gng_ssg_set_clock, gng_ssg_write, gng_ssg_read, gng_ssg_reset
};

// ------------------------------------------------------------ bus del Z80
static uint8_t gng_z80_rd(uint16_t a)
{
    if (a < 0x8000) return rom_snd[a];
    if (a >= 0xC000 && a < 0xC800) return sndram[a - 0xC000];
    // il ROM legge esattamente $C800; il resto della pagina e' l'eco della
    // decodifica parziale, innocuo restituire lo stesso latch.
    if (a >= 0xC800 && a < 0xD000) return soundlatch;
    // MAME non mappa le letture dei chip (il ROM non le fa mai): restituire
    // lo stato vero invece di 0xFF e' comunque piu' sicuro che lasciare il
    // bit 7 alto, che un eventuale attesa del BUSY leggerebbe come "occupato".
    if (a >= 0xE000 && a <= 0xE001) return ym[0] ? ym2203_read(ym[0], a & 1) : 0;
    if (a >= 0xE002 && a <= 0xE003) return ym[1] ? ym2203_read(ym[1], a & 1) : 0;
    return 0xFF;
}

static void gng_z80_wr(uint16_t a, uint8_t v)
{
    if (a >= 0xC000 && a < 0xC800) { sndram[a - 0xC000] = v; return; }
    if (a >= 0xE000 && a <= 0xE001) { if (ym[0]) ym2203_write(ym[0], a & 1, v); return; }
    if (a >= 0xE002 && a <= 0xE003) { if (ym[1]) ym2203_write(ym[1], a & 1, v); return; }
}

static uint8_t gng_z80_in(uint16_t p)  { (void)p; return 0xFF; }   // nessun IN/OUT
static void    gng_z80_out(uint16_t p, uint8_t v) { (void)p; (void)v; }
static const Z80Bus gng_snd_bus = { gng_z80_rd, gng_z80_wr,
                                    gng_z80_in, gng_z80_out, gng_z80_rd };

// ------------------------------------------------------------ init + render
static void gng_audio_init(void)
{
    // param = &ay[i]: e' cosi' che le callback SSG sanno DI QUALE chip si tratta.
    ay_reset(ay[0]); ay_reset(ay[1]);
    // ⚠️ TimerHandler = NULL obbligatorio: le macro INTERNAL_TIMER_A/B di fm.c
    // fanno avanzare il timer SOLO se ST->timer_handler == NULL. Con un handler
    // non nullo il chip presume che i timer li schedule il chiamante.
    // IRQHandler = NULL su entrambi: su GnG i YM non pilotano nessuna linea di
    // interrupt (l'IRQ del Z80 sonoro e' il periodico a 240 Hz).
    // ⚠️ le callback SSG devono esistere anche se non facessero nulla: fm.c fa
    // OPN->ST.SSG->set_clock(...) senza null-check.
    ym[0] = ym2203_init(&ay[0], YM_CLOCK, AUD_RATE, nullptr, nullptr, &gng_ssg_cb);
    ym[1] = ym2203_init(&ay[1], YM_CLOCK, AUD_RATE, nullptr, nullptr, &gng_ssg_cb);
    if (!ym[0] || !ym[1]) return;
    ym2203_reset_chip(ym[0]);
    ym2203_reset_chip(ym[1]);
    audio_pce_begin();
    audio_ok = true;
}

// fa girare il Z80 sonoro per 'frames' campioni di tempo reale, iniettando
// l'IRQ periodico a 240 Hz nei punti giusti dentro il blocco.
static void gng_run_sound(int frames)
{
    // LS259 q1: mentre il reset e' asserito il Z80 sonoro e i due YM stanno
    // fermi. Il rilascio lo esegue QUESTO task (il latch lo scrive il 6809 sul
    // core 1: resettare la CPU da li' mentre gira ExecZ80 sarebbe una corsa).
    if (snd_reset) { snd_was_reset = true; return; }
    if (snd_was_reset) {
        snd_was_reset = false;
        ResetZ80(&snd_cpu);
        snd_cpu.IRequest = INT_NONE; snd_cpu.IAutoReset = 1; snd_cpu.TrapBadOps = 0;
        if (ym[0]) ym2203_reset_chip(ym[0]);       // MAME: ym_reset_w
        if (ym[1]) ym2203_reset_chip(ym[1]);
        z80_acc = irq_acc = 0;
    }

    z80_acc += (uint32_t)frames * SND_CPU_HZ;      // 64 * 3e6 sta in uint32
    int cyc = (int)(z80_acc / AUD_RATE);
    z80_acc -= (uint32_t)cyc * AUD_RATE;

    irq_acc += (uint32_t)frames * SND_IRQ_HZ;
    int nirq = (int)(irq_acc / AUD_RATE);
    irq_acc -= (uint32_t)nirq * AUD_RATE;

    if (nirq <= 0) { ExecZ80(&snd_cpu, cyc); return; }
    const int slice = cyc / nirq;
    for (int i = 0; i < nirq; i++) {
        ExecZ80(&snd_cpu, slice);
        // irq0_line_hold su Z80 in IM 1 -> RST38. IntZ80 azzera IFF_1 da solo;
        // il gestore riabilita con EI.
        if (snd_cpu.IFF & IFF_1) IntZ80(&snd_cpu, INT_RST38);
    }
    const int rest = cyc - slice * nirq;
    if (rest > 0) ExecZ80(&snd_cpu, rest);
}

// rende un blocco e lo manda all'I2S. audio_pce_write e' BLOCCANTE: aspetta che
// il DMA consumi, quindi il task si autoregola a 32 kHz reali — ed e' quello a
// dare il tempo alla musica.
static void gng_render_audio(int frames)
{
    if (!audio_ok || frames <= 0) return;
    if (frames > 256) frames = 256;

    gng_run_sound(frames);            // prima la CPU: scrive i registri dei chip

    // ⚠️ DUE puntatori, non uno: ym2203_update_one scrive buffer[0] E buffer[1]
    // anche se il chip e' mono. Con un array da 1 elemento si scrive fuori
    // memoria (crash ciano + reboot, gia' pagato su Black Tiger).
    int32_t *b0[2] = { ym_buf[0], ym_buf[0] };
    int32_t *b1[2] = { ym_buf[1], ym_buf[1] };
    memset(ym_buf[0], 0, sizeof(int32_t) * frames);
    memset(ym_buf[1], 0, sizeof(int32_t) * frames);
    ym2203_update_one(ym[0], (FMSAMPLE **)b0, frames);
    ym2203_update_one(ym[1], (FMSAMPLE **)b1, frames);
    ay_render_add(ay[0], ym_buf[0], frames);     // la sezione SSG dei due chip
    ay_render_add(ay[1], ym_buf[1], frames);

    for (int i = 0; i < frames; i++) {
        int32_t v = (ym_buf[0][i] + ym_buf[1][i]) * AUD_GAIN_NUM / AUD_GAIN_DEN;
        if (v >  32767) v =  32767;
        else if (v < -32768) v = -32768;
        aud_out[i * 2] = aud_out[i * 2 + 1] = (int16_t)v;   // mono -> stereo
    }
    audio_pce_write(aud_out, frames);
}

// ⭐ L'AUDIO GIRA SUL CORE 0, DA SOLO (l'emulazione sta sul core 1). Cosi' il
// suo costo esce dal budget del frame e, soprattutto, il Z80 sonoro avanza a
// tempo reale: e' lui che scandisce la musica, non il video.
static void gng_audio_task(void *arg)
{
    (void)arg;
    for (;;) {
        if (!audio_ok) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }
        gng_render_audio(AUD_TASK_CHUNK);
    }
}

// ============================================================ esecuzione CPU
// Solo il main M6809 (E = 1.5 MHz, 59.6386 Hz -> 25151 cicli/frame). Il vblank
// IRQ e' INCONDIZIONATO (set_vblank_int(irq0_line_hold)): non c'e' nessun bit
// di abilitazione, a differenza delle schede Konami.
static void gng_run_frame(void)
{
    int cyc = 0, safety = 0;
    const int SAFETY_LIMIT = 200000;
    while (cyc < GNG_CYC_FRAME && safety < SAFETY_LIMIT) {
        int c = m6809_step(&gng_cpu);
        if (c <= 0) c = 1;
        cyc += c;
        safety++;
        // SYNC ($13) mette la CPU in attesa di un interrupt (il boot di GnG lo
        // usa subito, a $6016). Finche' non arriva l'IRQ non puo' succedere
        // nulla: inutile far girare a vuoto le 25000 iterazioni del frame.
        // ⛔ QUESTO CONTROLLO VA **DOPO** m6809_step, MAI PRIMA: il flag
        // `halted` lo azzera solo check_interrupts, che sta DENTRO m6809_step
        // (m6809.c:520). Mettendolo prima si esce dal ciclo senza mai chiamare
        // step, quindi l'IRQ iniettato qui sotto non viene mai esaminato e la
        // CPU resta ferma al primo SYNC per sempre: schermo nero, ma il task
        // video continua a girare (nessun freeze). Costato un flash.
        if (gng_cpu.halted) break;
    }
    m6809_irq(&gng_cpu);
}

// ============================================================ scala + blit
// fb (256x224) -> pannello. Col PPA la scala e' hardware e scrive DIRETTAMENTE
// nel framebuffer del pannello (num_fbs = 1). Verbatim da blktiger/hyprolym.
static void gng_scale(void)
{
#if GNG_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};
        op.in.buffer         = fb;
        op.in.pic_w          = GNG_W; op.in.pic_h  = GNG_H;
        op.in.block_w        = GNG_W; op.in.block_h = GNG_H;
        op.in.block_offset_x = 0;     op.in.block_offset_y = 0;
        op.in.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer        = direct ? panel_fb : gamebuf;
        op.out.buffer_size   = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w         = direct ? LCD_H_RES : GW;
        op.out.pic_h         = direct ? LCD_V_RES : GH;
        op.out.block_offset_x= direct ? GNG_OX : 0;
        op.out.block_offset_y= direct ? GNG_OY : 0;
        op.out.srm_cm        = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle    = PPA_SRM_ROTATION_ANGLE_0;
        op.scale_x           = (float)GW / (float)GNG_W;   // 3.0625 = 49/16
        op.scale_y           = (float)GH / (float)GNG_H;   // 2.625  = 42/16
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
    const uint32_t xstep = ((uint32_t)GNG_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)GNG_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)y * ystep) >> 16) * GNG_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void gng_flush_game(void)
{
    if (ppa_direct) return;              // il PPA ha gia' scritto nel pannello
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(GNG_OX, GNG_OY, GNG_OX + GW, GNG_OY + GH, gamebuf);
}

// barra volume verde, disegnata NEL framebuffer nativo PRIMA della scala (cosi'
// arriva al pannello insieme al gioco, senza flicker). Il volume lo gestisce
// input_bt (COIN-hold + SU/GIU, salvataggio NVS): qui si DISEGNA soltanto.
static void gng_draw_vol_bar(void)
{
    if (!bt_vol_mode()) return;
    const int BW = 200, BH = 9, BX = (GNG_W - BW) / 2, BY = 4;
    const int vfill = BW * bt_vol_pct() / 100;
    for (int y = 0; y < BH; y++) {
        uint16_t *row = fb + (size_t)(BY + y) * GNG_W + BX;
        for (int x = 0; x < BW; x++) {
            const bool border = (y < 1 || y >= BH - 1 || x < 1 || x >= BW - 1);
            row[x] = border ? 0xFFFF : (x < vfill ? 0x07E0 : 0x2104);
        }
    }
}

// ============================================================ task
static void gng_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };

    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)GNG_W * GNG_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    // ⇒ IL FRAMEBUFFER SI ALLOCA PIU' IN BASSO, DOPO L'AUDIO. Vedi la nota li'.

    lcd.clear_fb_black();
    // scritta di caricamento unica per tutti i giochi ARCADE, centrata:
    // "LOADING...SD" = 12 caratteri x 8 px x scala 6 = 576 px di larghezza
    gng_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                    TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    if (!gng_alloc_ram(err, sizeof(err))) gng_fatal(err);
    if (!gng_load_all(err, sizeof(err)))  gng_fatal(err);

    // mappa dei char interamente trasparenti (tutti i pixel = pen 3)
    memset(char_blank, 0, CHARBLANK_SZ);           // NON sizeof(): e' un puntatore
    for (int c = 0; c < 1024; c++) {
        const uint8_t *p = gfx_chars + (size_t)c * 64;
        bool blank = true;
        for (int i = 0; i < 64; i++) if (p[i] != 3) { blank = false; break; }
        if (blank) char_blank[c >> 3] |= (uint8_t)(1 << (c & 7));
    }

#if GNG_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    // reset dell'hardware emulato (NON sizeof(): sono puntatori)
    memset(ram, 0, RAM_SZ);       memset(fgram, 0, FGRAM_SZ);
    memset(bgram, 0, BGRAM_SZ);   memset(sprbuf, 0, SPRBUF_SZ);
    memset(pal_hi, 0, PAL_SZ);    memset(pal_lo, 0, PAL_SZ);
    bank_sel = 0; scrollx = scrolly = 0; soundlatch = 0;
    flipscreen = 0; snd_reset = true;
    in_system = in_p1 = in_p2 = 0xFF;

    memset(&gng_cpu, 0, sizeof(gng_cpu));
    m6809_bus_set(&gng_m6809_bus);       // callback di QUESTO gioco (m6809_bus.h)
    m6809_reset(&gng_cpu);               // PC dal vettore $FFFE

    // Z80 sonoro: registrare il bus PRIMA del reset (le callback globali del
    // core sono smistate da z80_bus, vedi z80_bus.h). Parte tenuto in reset dal
    // LS259 q1; il rilascio, e il reset vero, li fa il task audio.
    memset(sndram, 0, 0x800);
    z80_bus_set(&gng_snd_bus);
    memset(&snd_cpu, 0, sizeof(snd_cpu));
    ResetZ80(&snd_cpu);
    snd_cpu.IRequest = INT_NONE; snd_cpu.IAutoReset = 1; snd_cpu.TrapBadOps = 0;
    snd_was_reset = true; z80_acc = irq_acc = 0;

    gng_audio_init();                    // 2x YM2203 + codec ES8311
    if (audio_ok) {                      // task audio sul CORE 0
        // ⭐ esito CONTROLLATO: lo stack di un task non ha ripiego in PSRAM, e
        // una create fallita in silenzio accusa la cosa sbagliata
        // ([[feedback_stack_task_prenotato_per_primo]]).
        if (xTaskCreatePinnedToCore(gng_audio_task, "gng_audio", 8192,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            audio_ok = false;
    }
    if (!audio_ok) {
        char m[64];
        snprintf(m, sizeof m, TR("AUDIO KO - RAM INTERNA LIBERA %luK, MAX %luK", "AUDIO KO - FREE INTERNAL RAM %luK, MAX %luK"),
                 (unsigned long)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                 (unsigned long)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
        gng_text_direct(40, LCD_V_RES / 2 + 80, m, 0xF800, 3);
        vTaskDelay(pdMS_TO_TICKS(4000));
    }

    // ---- E SOLO ORA IL FRAMEBUFFER (spostato qui il 2026-08-13) ----------
    // ⛔⛔ Stava in cima al task, prima di tutto. Su Ghouls lo stesso ordine ha
    // fatto sparire l'audio senza che nessuno toccasse il suo codice: e' bastato
    // che i giochi aggiunti al binario consumassero qualche KB di globali. Il
    // framebuffer un ripiego in PSRAM ce l'ha (si perde velocita'), le tabelle
    // dei due YM2203 e i buffer DMA dell'I2S no, quindi vanno serviti prima
    // ([[feedback_audio_muto_e_ram_interna]]). Margine da 80 a 48 KB: quando si
    // arriva qui, tutto cio' che non ha ripiego ha gia' avuto la sua parte.
    const size_t free_int_kb = heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024;
    const size_t need_kb = fb_sz / 1024 + 48;      // fb + margine per stack/driver
    if (free_int_kb > need_kb)
        fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    fb_internal = (fb != nullptr);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    if (!fb || !gamebuf) esp_restart();
    memset(fb, 0, fb_sz); memset(gamebuf, 0, gb_sz);
    (void)fb_internal;

    bt_input_begin();
    lcd.clear_fb_black();

    int64_t start_held_since = 0;
    uint32_t fcount = 0;

    for (;;) {
        const int64_t t0 = esp_timer_get_time();

        gng_read_inputs();
        gng_run_frame();

        gng_build_palette();
        gng_render_bg_back();
        gng_render_sprites();
        gng_render_bg_front();           // [FIX 3] la parte davanti dei tile
        gng_render_fg();
        gng_draw_vol_bar();

        gng_scale();
        gng_flush_game();

        // USCITA: START tenuto 3 secondi (FIRE e START sono tasti di gioco)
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

void gng_start(void)
{
    // stack generoso (lezione del task emulazione SPINNERINO/blktiger)
    xTaskCreatePinnedToCore(gng_task, "gng", 16384, nullptr, 5, nullptr, 1);
}

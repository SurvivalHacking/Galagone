// ============================================================================
// galaxian.cpp — GALAXIAN (Namco 1979) sul CABINATONE, menu SHOOT'EM UP.
//
// ⭐⭐ Due sorgenti, ognuna per la sua parte ([[feedback_porta_non_riprogettare]]):
//   · la CPU, la mappa di memoria e l'audio vengono dal porting SPINNERINO
//     (`machines/galaxian/galaxian.cpp` + `Audio::galaxian_render_buffer`);
//   · il GUSCIO — SD, PPA, barra del volume, task, blitter di tile/sprite/spari
//     e stelle — viene da `supercobra.cpp` di QUESTA console, che e' lo stesso
//     hardware Galaxian, ha la stessa identica geometria e legge gia' da SD.
//
// L'hardware (MAME `src/mame/galaxian/galaxian.cpp`, letto alla fonte):
//   GAME( 1979, galaxian, 0, galaxian, galaxian, galaxian_state, init_galaxian,
//         ROT90, "Namco", "Galaxian (Namco set 1)", MACHINE_SUPPORTS_SAVE )
//   galaxian_base(): Z80 a GALAXIAN_PIXEL_CLOCK/3/2 = **3,072 MHz**
//     screen.set_raw(GALAXIAN_PIXEL_CLOCK, 384*3, 0*3, 256*3, 264, 16, 224+16)
//     -> X visibile 0..255, Y visibile 16..239 = **256x224**, ROT90 -> 224x256
//     -> 18.432.000/(1152 x 264) = **60,606 Hz**, e il quadro della CPU e'
//        1152 x 264 / 6 = **50.688 cicli**
//   `init_galaxian()` NON decodifica niente: le ROM si usano come stanno.
//   L'audio e' DISCRETO (nessuna CPU sonora, nessun chip): VCO + FS + HIT +
//   FIRE, tutti pilotati da latch sul bus.
//
// LE DIFFERENZE, tutte dichiarate:
//  1) **DATI DALLA SD** invece che da header PROGMEM.
//  2) **COLORI NATIVI** (il DSI non vuole il byte-swap dello SPI), e i pesi dei
//     resistori del MAME di OGGI — 29/62/133 e 69/148 invece dei 33/71/151 e
//     79/168 del convertitore SPINNERINO, che sono di un MAME vecchio. Li fa
//     `romconv_galaxian.py`.
//  3) ⭐ **Quadro a CICLI VERI** (50.688) invece che a numero di istruzioni.
//  4) ⭐⭐ **Emulazione disaccoppiata dal disegno con l'accumulatore**
//     ([[feedback_multi_step_emulation]]).
//  5) **AUDIO RICAMPIONATO 3:4**: la sintesi discreta del sorgente e' scritta
//     per 24 kHz e le costanti che dipendono dal ritmo sono CINQUE
//     (`fs_period {92,71,52}`, `24000/(lfo+1)`, `(256-pitch)*32`,
//     `fire_cnt>=9`, `pitch_active=500`). Si lascia intatta e si ricampiona
//     ([[feedback_adattare_il_ritmo_non_le_costanti]]).
//
// ⛔⛔ DUE COSE CHE NON SI COPIANO DAL GIOCO ACCANTO, e sono marcate qui perche'
// il banco offline le decida contro lo screenshot di MAME:
//   a) **L'ORDINE DEI PIANI** (`GAL_PIANI_SCAMBIATI`). `supercobra.cpp` SCAMBIA
//      i due bit del pen; il porting SPINNERINO di Galaxian li prende DIRETTI
//      (`pen = pix & 3`). Due giochi della stessa famiglia, due ordini, e
//      tutt'e due funzionano sul loro cabinato: su GIGAS lo stesso scambio
//      valeva 3.130 pixel diversi da MAME
//      ([[spinner_cinque_porting_cabinatone]]). Qui si parte **DIRETTO**,
//      perche' e' cosi' che gira il porting di QUESTO gioco.
//   b) **LA SCALA DELLE STELLE** (`GAL_STAR_SCALA`). Il sorgente usa
//      `{0,150,200,255}`; da `galaxian_palette()` con RGB_MAXIMUM 224 si
//      ricava `{0,194,214,255}`. Si parte da quella del sorgente, come ha fatto
//      supercobra, e la si dichiara.
// ============================================================================
#pragma GCC optimize("O2")

#include <Arduino.h>
#include "lingua.h"   // TR(): scritta di caricamento in italiano / inglese
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_cache.h"
#if __has_include("driver/ppa.h")
  #include "driver/ppa.h"
  #define GAL_HAS_PPA 1
#else
  #define GAL_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "audio_pce.h"
#include "sd_rom.h"
#include "galaxian.h"

extern "C" {
#include "cpus/z80/Z80.h"
}
#include "z80_bus.h"

#include "machines/galaxian/tileaddr_gal.h"      // tileaddr[36][28]

extern jd9165_lcd lcd;

#define B_LEFT  0x01
#define B_RIGHT 0x02
#define B_UP    0x04
#define B_DOWN  0x08
#define B_FIRE  0x10
#define B_START 0x20
#define B_COIN  0x40
#define B_EXTRA 0x80

// ---------------------------------------------------------------- geometria
// ⭐ E' la STESSA di SUPER COBRA e FROGGER, e non perche' «e' un altro
// verticale»: e' proprio lo stesso chip video, la stessa `set_raw()` e lo stesso
// buffer galagino a 36 righe di tile, di cui si vedono le righe 2..33
// ([[feedback_costante_del_primo_caso]], corollario MotoRace).
#define GAL_W    224
#define GAL_H    288
#define GAL_ROWS 36
#define GAL_COLS 28
#define GAL_VIS_Y0 16
#define GAL_VIS_H  256

#define GAL_PANNELLO_GIRATO 1
#if GAL_PANNELLO_GIRATO
  #define GAL_ROT_PPA PPA_SRM_ROTATION_ANGLE_270
  #define GW    784                   // 256 x 49/16 — asse X del gioco
  #define GH    588                   // 224 x 42/16 — asse Y del gioco
#else
  #define GAL_ROT_PPA PPA_SRM_ROTATION_ANGLE_0
  #define GW    448
  #define GH    512
#endif
#define GAL_OX ((LCD_H_RES - GW) / 2)
#define GAL_OY ((LCD_V_RES - GH) / 2)

// 1.000.000 / 60,606 = 16.500 esatti (1152 x 264 / 18,432 us).
#define FRAME_US 16500
// Il quadro della CPU: pixel clock / 6, cioe' 1152 x 264 / 6.
#define GAL_CYC_FRAME 50688

// ✅ DECISO DAL BANCO (2026-09-23): **0**, pen DIRETTO. Col confronto contro lo
// screenshot di MAME i conteggi per colore dei tile e degli sprite tornano
// ESATTI (801 = 801, 306 = 306): se i piani fossero scambiati cambierebbero le
// forme, quindi i conteggi ([[feedback_mame_driver_source]]). Super Cobra li
// scambia davvero — due giochi della stessa famiglia, due ordini
// ([[spinner_cinque_porting_cabinatone]]).
#define GAL_PIANI_SCAMBIATI 0
// ✅ DECISO DAL BANCO (2026-09-23): **1**, cioe' la scala ricavata da
// `galaxian_palette()` con RGB_MAXIMUM 224. Nello screenshot di MAME i colori
// delle stelle sono `(0,194,214)`, `(194,214,255)`, `(0,214,0)`, `(255,0,0)`…
// cioe' esattamente i livelli **{0, 194, 214, 255}**; con quelli del sorgente
// `{0,150,200,255}` uscivano `(0,132,144)` e `(0,88,216)`, che nel riferimento
// non compaiono. ⚠️ `supercobra.cpp` ha ancora quella del sorgente e lo
// dichiara come divergenza nota: li' NON si tocca senza chiederlo, perche' e'
// un gioco che l'utente ha gia' accettato cosi'
// ([[feedback_adattare_il_ritmo_non_le_costanti]]).
#define GAL_STAR_SCALA_MAME 1

#include "machines/galaxian/galaxian_dipswitches.h"

// La RAM in un blocco solo, con gli stessi indici del sorgente.
#define GAL_MEM_RAM   0x0000    // $4000-$47FF  2 KB  RAM di lavoro
#define GAL_MEM_VRAM  0x0800    // $5000-$53FF  1 KB  codici dei caratteri
#define GAL_MEM_ORAM  0x0C00    // $5800-$58FF  256 B scroll + sprite + spari
#define GAL_MEM_SIZE  0x0D00

#define GAL_ROM_SIZE    0x4000
#define GAL_NUM_TILES   256
#define GAL_NUM_SPRITE  64
#define GAL_MAX_STARS   256

// ---------------------------------------------------------------- stato
static Z80       cpu;
static uint8_t  *memory   = nullptr;
static uint8_t  *main_rom = nullptr;      // 16 KB, PSRAM
static uint16_t *tiles    = nullptr;      // [256][8]      RAM interna
static uint32_t *sprites  = nullptr;      // [4][64][16]   RAM interna
static uint16_t *colormap = nullptr;      // [8][4]        RAM interna
static uint16_t *fb = nullptr, *gamebuf = nullptr;
static size_t    fb_sz = 0, gb_sz = 0;
static uint16_t *rt = nullptr;            // base della striscia in disegno

struct Sprite { uint16_t code; uint8_t color, flags; short x, y; };
struct Star { uint8_t x, y; uint16_t color; };

// ⛔⛔⛔ 25/09 — questi array erano GLOBALI: 1.440 byte di `.bss` in RAM
// INTERNA, occupati anche quando gira un ALTRO gioco. Col porting di Galaxian
// i globali sono saliti da 155.960 a 157.628 e la RAM interna libera e' scesa
// sotto la soglia di `pce_alloc_calda()` (pce.c): VRAM del PC ENGINE in PSRAM
// = **giochi PC Engine rallentati**. Stessa cura del NES il 21/09
// ([[nes_cabinatone_port]]): puntatore + macro OMONIME, allocato in `gal_task`,
// cosi' il codice che li usa non cambia di una lettera.
struct GalScena {
    Sprite sprite[16];
    short  bullet_x[8], bullet_y[8];
    Star   stars[GAL_MAX_STARS];
    bool   star_visible[GAL_MAX_STARS];
};
static GalScena *gs = nullptr;
#define sprite        (gs->sprite)
#define bullet_x      (gs->bullet_x)
#define bullet_y      (gs->bullet_y)
#define stars         (gs->stars)
#define star_visible  (gs->star_visible)

static int      active_sprites = 0;
static uint8_t  bullet_active = 0;
static int      star_count = 0;
static int      star_scroll_offset = 0;
static bool     stars_enabled = false, stars_initialized = false;
static uint32_t frame_counter = 0;

static uint8_t nmi_enable = 0;
static uint8_t soundregs[16];
static bool    coin_prec = false;
static int     coin_read_pulse = 0;

#if GAL_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
static bool ppa_ok = false;
#endif
static bool  ppa_direct = false;
static void *panel_fb = nullptr;

// ---------------------------------------------------------------- bus Z80
// ⚠️ A15 e' IGNORATO dall'hardware: $8000-$FFFF specchia $0000-$7FFF.
static uint8_t gal_rd(uint16_t a)
{
    a &= 0x7FFF;
    if (a < 0x4000) return main_rom ? main_rom[a] : 0xFF;
    if ((a & 0xF800) == 0x4000) return memory[GAL_MEM_RAM  + (a & 0x07FF)];
    if ((a & 0xFC00) == 0x5000) return memory[GAL_MEM_VRAM + (a & 0x03FF)];
    if ((a & 0xF800) == 0x5800) return memory[GAL_MEM_ORAM + (a & 0x00FF)];

    if ((a & 0xF800) == 0x6000) {          // IN0 — ATTIVI ALTI
        // ⚠️ Nessuna guardia su `bt_is_connected()`: senza pad appaiato
        // azzererebbe anche la plancia ([[feedback_guardia_sbagliata_sull_input]]).
        const uint8_t b = bt_get_buttons();
        uint8_t v = 0x00;
        // ⭐ Il gettone e' un IMPULSO di due letture: il gioco interroga la
        // porta molte volte per quadro e una pressione varrebbe piu' crediti.
        if (coin_read_pulse > 0) { v |= 0x01; coin_read_pulse--; }
        if (b & B_LEFT)  v |= 0x04;
        if (b & B_RIGHT) v |= 0x08;
        if (b & B_FIRE)  v |= 0x10;
        return v;
    }
    if ((a & 0xF800) == 0x6800) {          // IN1: dip + START
        uint8_t v = GALAXIAN_DIP_IN1;
        if (bt_get_buttons() & B_START) v |= 0x01;
        return v;
    }
    if ((a & 0xF800) == 0x7000) return GALAXIAN_DIP_IN2;
    return 0x00;
}

static void gal_wr(uint16_t a, uint8_t v)
{
    a &= 0x7FFF;
    if ((a & 0xF800) == 0x4000) { memory[GAL_MEM_RAM  + (a & 0x07FF)] = v; return; }
    if ((a & 0xFC00) == 0x5000) { memory[GAL_MEM_VRAM + (a & 0x03FF)] = v; return; }
    if ((a & 0xF800) == 0x5800) { memory[GAL_MEM_ORAM + (a & 0x00FF)] = v; return; }

    if ((a & 0xFFF8) == 0x6000) {          // 6004-6007: i 4 bit del DAC del LFO
        if ((a & 7) >= 4) soundregs[1 + (a & 3)] = (uint8_t)(v & 1);
        return;
    }
    if ((a & 0xFFF8) == 0x6800) {          // FS1,FS2,FS3,HIT,-,FIRE,VOL1,VOL2
        soundregs[8 + (a & 7)] = (uint8_t)(v & 1);
        return;
    }
    if ((a & 0xFFF8) == 0x7000) {
        if ((a & 7) == 1) nmi_enable    = (uint8_t)(v & 1);
        if ((a & 7) == 4) stars_enabled = (v & 1) != 0;
        return;
    }
    if ((a & 0xF800) == 0x7800) { soundregs[0] = v; return; }   // passo del VCO
}

static uint8_t gal_in(uint16_t)        { return 0x00; }
static void    gal_out(uint16_t, uint8_t) { }

static const Z80Bus GAL_BUS = { gal_rd, gal_wr, gal_in, gal_out, gal_rd };

// ---------------------------------------------------------------- esecuzione
static void gal_run_frame(void)
{
    const bool coin_now = (bt_get_buttons() & B_COIN) != 0;
    if (coin_now && !coin_prec) coin_read_pulse = 2;
    coin_prec = coin_now;

    // ⭐ A cicli veri, col resto risommato: l'idiom di `arkanoid.cpp:818`.
    static int resto = 0;
    resto = ExecZ80(&cpu, GAL_CYC_FRAME + resto);

    // L'unico interrupt e' l'NMI di fine quadro, e solo se il gioco l'ha
    // abilitato scrivendo a $7001.
    if (nmi_enable) IntZ80(&cpu, INT_NMI);
}

// ---------------------------------------------------------------- disegno
#if GAL_PIANI_SCAMBIATI
static inline int gal_pen(unsigned pix) { return ((pix & 2) >> 1) | ((pix & 1) << 1); }
#else
static inline int gal_pen(unsigned pix) { return (int)(pix & 3); }
#endif
static inline const uint16_t *gal_tile_rom(uint8_t code) { return tiles + 8 * (size_t)code; }
static inline const uint16_t *gal_colors(uint8_t pal)    { return colormap + 4 * (size_t)(pal & 7); }
static inline const uint32_t *gal_sprite_rom(uint8_t flags, uint8_t code)
{
    return sprites + (((size_t)(flags & 3) * GAL_NUM_SPRITE + code) * 16);
}
static inline uint16_t gal_rgb565(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

static void gal_blit_tile(short row, char col)
{
    if (row < 2 || row >= 34) return;
    const uint16_t addr = tileaddr[row][col];
    const uint16_t *tile = gal_tile_rom(memory[GAL_MEM_VRAM + addr]);
    const uint16_t *colors = gal_colors(memory[GAL_MEM_ORAM + 2 * (addr & 31) + 1] & 7);

    uint16_t *p = rt + 8 * col;
    for (char r = 0; r < 8; r++, p += (GAL_W - 8)) {
        unsigned short pix = tile[r];
        for (char k = 0; k < 8; k++, pix >>= 2) {
            if (pix & 3) *p = colors[gal_pen(pix)];
            p++;
        }
    }
}

// Ogni COLONNA di 8 pixel ha il suo scroll (il quadro e' girato: nel buffer
// sono le righe). Il pezzo che sborda si disegna con la colonna «-1».
static void gal_blit_tile_scroll(short row, signed char col, uint8_t scroll)
{
    if (row < 2 || row >= 34) return;
    uint16_t addr, mask = 0xFFFF;
    const int sub = scroll & 0x07;

    if (col >= 0) {
        addr = tileaddr[row][col];
        addr = (uint16_t)((addr + ((scroll & ~7) << 2)) & 1023);
        if (sub && col == 27) mask = (uint16_t)(0xFFFF >> (2 * sub));
    } else {
        addr = tileaddr[row][0];
        addr = (uint16_t)((addr + 32 + ((scroll & ~7) << 2)) & 1023);
        mask = (uint16_t)(0xFFFF << (2 * (8 - sub)));
    }

    const uint16_t *tile = gal_tile_rom(memory[GAL_MEM_VRAM + addr]);
    const uint16_t *colors = gal_colors(memory[GAL_MEM_ORAM + 2 * (addr & 31) + 1] & 7);
    uint16_t *p = rt + 8 * col + sub;

    for (char r = 0; r < 8; r++, p += (GAL_W - 8)) {
        unsigned short pix = (unsigned short)(tile[r] & mask);
        for (char k = 0; k < 8; k++, pix >>= 2) {
            if (pix & 3) *p = colors[gal_pen(pix)];
            p++;
        }
    }
}

static void gal_blit_sprite(short row, uint8_t s)
{
    const uint32_t *spr = gal_sprite_rom(sprite[s].flags, (uint8_t)sprite[s].code);
    const uint16_t *colors = gal_colors(sprite[s].color);

    uint32_t mask = 0xFFFFFFFFul;
    if (sprite[s].x < 0) mask <<= -2 * sprite[s].x;
    if (sprite[s].x > GAL_W - 16) mask >>= 2 * (sprite[s].x - (GAL_W - 16));

    const short y_offset = sprite[s].y - 8 * row;
    unsigned char lines2draw = 8;
    if (y_offset < -8) lines2draw = (unsigned char)(16 + y_offset);
    unsigned short startline = 0;
    if (y_offset > 0) { startline = (unsigned short)y_offset; lines2draw = (unsigned char)(8 - y_offset); }
    if (y_offset < 0) spr -= y_offset;

    const int sx = sprite[s].x;
    uint16_t *p = rt + sx + GAL_W * startline;
    for (char r = 0; r < lines2draw; r++, p += (GAL_W - 16)) {
        uint32_t pix = *spr++ & mask;
        for (char k = 0; k < 16; k++, pix >>= 2) {
            const int px = sx + k;
            if ((pix & 3) && px >= 0 && px < GAL_W) *p = colors[gal_pen(pix)];
            p++;
        }
    }
}

// Il generatore delle stelle e' un registro a scorrimento a 17 bit: la stessa
// sequenza di `stars_init()` di MAME. Il colore si compone NATIVO.
static void gal_stars_init(void)
{
#if GAL_STAR_SCALA_MAME
    static const uint8_t starmap[4] = { 0, 194, 214, 255 };   // da galaxian_palette()
#else
    static const uint8_t starmap[4] = { 0, 150, 200, 255 };   // quella del sorgente
#endif
    uint16_t lut[64];
    for (int i = 0; i < 64; i++) {
        const uint8_t r = starmap[((i >> 4) & 2) | ((i >> 5) & 1)];
        const uint8_t g = starmap[((i >> 2) & 2) | ((i >> 3) & 1)];
        const uint8_t b = starmap[((i >> 0) & 2) | ((i >> 1) & 1)];
        lut[i] = gal_rgb565(r, g, b);
    }

    star_count = 0;
    uint32_t sh = 0;
    for (int i = 0; i < 131071 && star_count < GAL_MAX_STARS; i++) {
        if ((sh & 0x1FE01) == 0x1FE00) {
            const int ci = (~sh >> 3) & 0x3F;
            const int x = (i % 512) / 2, y = i / 512;
            if ((y ^ (x >> 3)) & 1) {
                const int gx = 255 - y, gy = x + 16;
                if (gx >= 0 && gx < GAL_W && gy >= 16 && gy < GAL_H) {
                    stars[star_count].x = (uint8_t)gx;
                    stars[star_count].y = (uint8_t)gy;
                    stars[star_count].color = lut[ci];
                    star_count++;
                }
            }
        }
        sh = (sh >> 1) | ((((sh >> 12) ^ ~sh) & 1) << 16);
    }
    stars_initialized = true;
}

static void gal_extract_objects(void)
{
    // ⭐ L'azzeramento e' INCONDIZIONATO. Su `scramble.cpp` del sorgente stava
    // dentro un `if(stars_enabled)` col corpo commentato, e la lista degli
    // sprite si congelava: `galaxian.cpp:148` ha le graffe ed e' giusto
    // ([[feedback_if_con_corpo_commentato]]).
    active_sprites = 0;
    for (int idx = 7; idx >= 0 && active_sprites < 16; idx--) {
        const uint8_t *b = memory + GAL_MEM_ORAM + 0x40 + 4 * idx;
        Sprite s;
        s.code  = (uint16_t)(b[1] & 0x3F);
        s.flags = (uint8_t)((b[1] >> 6) & 3);
        s.color = (uint8_t)(b[2] & 7);
        s.x = (short)(b[0] - 16);
        s.y = (short)(b[3] + 16);
        if (b[3] && s.y > -16 && s.y < GAL_H && s.x > -16 && s.x < GAL_W)
            sprite[active_sprites++] = s;
    }

    bullet_active = 0;
    for (int idx = 0; idx < 8; idx++) {
        const uint8_t *bb = memory + GAL_MEM_ORAM + 0x60 + 4 * idx;
        bullet_x[idx] = (short)(bb[1] - 16);
        bullet_y[idx] = (short)(266 - bb[3]);
        if (bb[1] && bb[3] && bullet_x[idx] >= 0 && bullet_x[idx] < GAL_W &&
            bullet_y[idx] > -4 && bullet_y[idx] < GAL_H)
            bullet_active |= (uint8_t)(1 << idx);
    }
}

static void gal_render_strip(short row)
{
    if (row <= 1 || row >= 34) return;

    if (stars_enabled && stars_initialized) {
        const int row_top = 8 * row, row_bot = row_top + 8;
        for (int i = 0; i < star_count; i++) {
            if (!star_visible[i]) continue;
            int sy = stars[i].y + star_scroll_offset;
            while (sy >= 288) sy -= 272;
            if (sy < 16) sy += 272;
            if (sy >= row_top && sy < row_bot) {
                const int sx = stars[i].x;
                if (sx >= 0 && sx < GAL_W) {
                    uint16_t *q = rt + (sy - row_top) * GAL_W + sx;
                    if (*q == 0x0000) *q = stars[i].color;
                }
            }
        }
    }

    const uint8_t scroll = memory[GAL_MEM_ORAM + 2 * (row - 2)];
    if (scroll == 0) {
        for (char col = 0; col < GAL_COLS; col++) gal_blit_tile(row, col);
    } else {
        if (scroll & 7) gal_blit_tile_scroll(row, -1, scroll);
        for (signed char col = 0; col < GAL_COLS; col++) gal_blit_tile_scroll(row, col, scroll);
    }

    for (uint8_t s = 0; s < (uint8_t)active_sprites; s++)
        if (sprite[s].y < 8 * (row + 1) && (sprite[s].y + 16) > 8 * row)
            gal_blit_sprite(row, s);

    if (bullet_active) {
        const short row_top = 8 * row, row_bot = row_top + 8;
        for (int b = 0; b < 8; b++) {
            if (!(bullet_active & (1 << b))) continue;
            const short bx = bullet_x[b], by = bullet_y[b];
            if (bx < 0 || bx >= GAL_W) continue;
            if (by + 2 <= row_top || by >= row_bot) continue;
            // In GALAXIAN il missile del giocatore (l'ottavo) e' GIALLO e i
            // colpi dei nemici sono bianchi: qui e' la regola giusta, non un
            // rappezzo come lo era su Super Cobra.
            const uint16_t color = (b == 7) ? 0xFFE0 : 0xFFFF;
            for (int py = 0; py < 2; py++) {
                const short sy = by + py;
                if (sy < row_top || sy >= row_bot) continue;
                uint16_t *line = rt + (sy - row_top) * GAL_W;
                line[bx] = color;
                if (bx + 1 < GAL_W) line[bx + 1] = color;
            }
        }
    }
}

static void gal_render(void)
{
    if (!stars_initialized) gal_stars_init();

    // ⭐ Lo scorrimento del campo stellare avanza una volta per quadro, e SOLO
    // con le stelle accese: e' la riga che su `scramble.cpp` era commentata.
    if (stars_enabled) star_scroll_offset = (star_scroll_offset + 1) % 272;

    // Il lampeggio si calcola UNA VOLTA per quadro, non dentro le strisce:
    // sono 256 stelle x 36 strisce ([[feedback_no_costly_calls_in_render]]).
    frame_counter++;
    for (int i = 0; i < star_count; i++) {
        const int period = 60 + ((i * 131) % 240);
        const int duty   = 10 + ((i * 97) % 40);
        star_visible[i] = (int)((frame_counter + (uint32_t)i) % (uint32_t)period) < duty;
    }

    gal_extract_objects();
    memset(fb, 0, (size_t)GAL_W * GAL_H * 2);
    for (short srow = 0; srow < GAL_ROWS; srow++) {
        rt = fb + (size_t)srow * 8 * GAL_W;
        gal_render_strip(srow);
    }
}

// ---------------------------------------------------------------- scala/blit
static void gal_scale(void)
{
#if GAL_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};
        op.in.buffer          = fb;
        op.in.pic_w           = GAL_W;  op.in.pic_h   = GAL_H;
        op.in.block_w         = GAL_W;  op.in.block_h = GAL_VIS_H;
        op.in.block_offset_x  = 0;      op.in.block_offset_y = GAL_VIS_Y0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? GAL_OX : 0;
        op.out.block_offset_y = direct ? GAL_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = GAL_ROT_PPA;
        // ⚠️ Con 90/270 gli assi si scambiano ([[ppa_srm_ordine_operazioni]]).
        op.scale_x            = (float)GH / (float)GAL_W;      // 588/224 = 2,625
        op.scale_y            = (float)GW / (float)GAL_VIS_H;  // 784/256 = 3,0625
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) { ppa_direct = direct; return; }
        ppa_ok = false;
    }
#endif
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)GAL_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)GAL_VIS_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(GAL_VIS_Y0 + (((uint32_t)y * ystep) >> 16)) * GAL_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void gal_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(GAL_OX, GAL_OY, GAL_OX + GW, GAL_OY + GH, gamebuf);
}

// ⛔⛔ La barra del volume va nella BANDA NERA del pannello, in pixel di
// PANNELLO. Il criterio e' **come sta il monitor**: qui e' girato, come su
// SUPER COBRA ([[feedback_barra_volume_player_autonomi]]).
static void gal_vol_bar_pannello(void)
{
    static int ultimo = -2;
    const bool acceso = bt_vol_mode();
    const int  fill   = acceso ? bt_vol_pct() : -1;
    if (fill == ultimo) return;
    ultimo = fill;

    const int MARG = 16, SPES = 24, LUNG = 525;
    const int fy0 = (LCD_V_RES - LUNG) / 2;
    const int fx0 = LCD_H_RES - MARG - SPES;
    const int riemp = (fill > 0) ? LUNG * fill / 100 : 0;

    uint16_t *p = (uint16_t *)lcd.get_frame_buffer();
    if (!p) return;
    for (int i = 0; i < LUNG; i++) {
        uint16_t *riga = p + (size_t)(fy0 + i) * LCD_H_RES;
        for (int t = 0; t < SPES; t++) {
            uint16_t c = 0x0000;
            if (acceso) {
                const bool bordo = (t < 2 || t >= SPES - 2 || i < 2 || i >= LUNG - 2);
                c = bordo ? 0xFFFF : (i < riemp ? 0x07E0 : 0x2104);
            }
            riga[fx0 + t] = c;
        }
    }
    esp_cache_msync(p + (size_t)fy0 * LCD_H_RES,
                    (size_t)LUNG * LCD_H_RES * 2, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
}

// ============================================================ audio
// ⭐⭐ LA SINTESI DISCRETA E' QUELLA DEL SORGENTE, INTATTA, A 24 kHz, e si
// ricampiona 3:4 verso i 32 kHz dell'I2S. Le costanti legate al ritmo sono
// CINQUE ([[feedback_adattare_il_ritmo_non_le_costanti]]).
#define GAL_SYNTH_RATE 24000
#define GAL_OUT_FRAMES 256
// ⭐ MISURATO col banco (`mk_galtest.py audio 8`): la sintesi discreta esce a
// **picco grezzo 130 su 32767** (somma di onde quadre da 20..90). Sul sorgente
// non si nota perche' `valueToBuffer()` la moltiplica per 128/volume; qui il
// volume sta nel registro 0x32 del codec e i campioni arrivano come sono.
// x48 porta il picco a ~6.200, cioe' in famiglia con PHOENIX (7.686) e con
// cinque volte di margine prima di tosare. Il banco lo RIMISURA.
#define GAL_GAIN 48

static bool     audio_ok = false;
static int16_t *aud_out  = nullptr;

static uint32_t gal_noise_rng = 1, gal_fire_rng = 1;
static unsigned long gal_tone_cnt = 0, gal_lfo_acc = 0, gal_fs_cnt[3] = {0,0,0};
static int   gal_tone_toggle = 1, gal_fs_toggle[3] = {1,1,1};
static int   gal_fire_cnt = 0;
static int   gal_last_pitch = -1, gal_pitch_active = 0;

static int16_t gal_synth_sample(void)
{
    const int vco_pitch = soundregs[0];
    const int vol1 = soundregs[14], vol2 = soundregs[15];
    const int vco_vol = (vol1 || vol2) ? (20 + vol1 * 20 + vol2 * 20) : 25;
    const unsigned long half_period_fp = (unsigned long)(256 - vco_pitch) * 32;

    if (vco_pitch != gal_last_pitch) { gal_pitch_active = 500; gal_last_pitch = vco_pitch; }
    if (gal_pitch_active > 0) gal_pitch_active--;
    const bool vco_on = (half_period_fp > 32) && (vol1 || vol2 || gal_pitch_active > 0);

    static const int fs_period[3] = { 92, 71, 52 };     // a 24 kHz
    const int lfo_val = soundregs[1] | (soundregs[2] << 1) |
                        (soundregs[3] << 2) | (soundregs[4] << 3);
    const unsigned long lfo_period  = lfo_val ? (GAL_SYNTH_RATE / (lfo_val + 1)) : 0;
    const unsigned long lfo_on_time = lfo_period * 6 / 10;
    // ⚠️ Il marciare di sottofondo (FS1/FS2/FS3) e' SPENTO anche nel sorgente,
    // col commento «needs tuning». Trascritto com'e': si accende quando qualcuno
    // lo tara, non di nascosto ([[feedback_porta_non_riprogettare]]).
    const bool fs_any = false;

    int32_t value = 0;

    if (vco_on) {
        gal_tone_cnt += 256;
        if (gal_tone_cnt >= half_period_fp) {
            gal_tone_cnt -= half_period_fp;
            gal_tone_toggle = -gal_tone_toggle;
        }
        value += gal_tone_toggle * vco_vol;
    }

    if (fs_any && lfo_val > 0 && lfo_period > 0) {
        gal_lfo_acc++;
        if (gal_lfo_acc >= lfo_period) gal_lfo_acc = 0;
        if (gal_lfo_acc < lfo_on_time) {
            const int sweep = (int)(gal_lfo_acc * 50 / lfo_on_time);
            for (int fs = 0; fs < 3; fs++) {
                if (!soundregs[8 + fs]) continue;
                int mod = fs_period[fs] * (100 - sweep) / 100;
                if (mod < 4) mod = 4;
                gal_fs_cnt[fs]++;
                if (gal_fs_cnt[fs] >= (unsigned long)mod) {
                    gal_fs_cnt[fs] = 0; gal_fs_toggle[fs] = -gal_fs_toggle[fs];
                }
                const int env = (gal_lfo_acc < lfo_on_time / 4)
                              ? (int)(gal_lfo_acc * 30 / (lfo_on_time / 4)) : 30;
                value += gal_fs_toggle[fs] * env;
            }
        }
    }

    if (soundregs[11]) {                       // HIT: esplosione
        const uint32_t b = ((gal_noise_rng >> 0) ^ (gal_noise_rng >> 3)) & 1;
        gal_noise_rng = (gal_noise_rng >> 1) | (b << 16);
        value += (gal_noise_rng & 1) ? 90 : -90;
    }
    if (soundregs[13]) {                       // FIRE: sparo
        gal_fire_cnt++;
        if (gal_fire_cnt >= 9) {
            gal_fire_cnt = 0;
            const uint32_t b = ((gal_fire_rng >> 0) ^ (gal_fire_rng >> 3)) & 1;
            gal_fire_rng = (gal_fire_rng >> 1) | (b << 16);
        }
        value += (gal_fire_rng & 1) ? 70 : -70;
    }

    value *= GAL_GAIN;
    if (value >  32767) value =  32767;
    if (value < -32768) value = -32768;
    return (int16_t)value;
}

// Ricampionatore lineare 24 -> 32 kHz, rapporto ESATTO 3/4.
static int16_t rs_prev = 0, rs_cur = 0;
static uint32_t rs_frac = 0;
#define RS_STEP ((uint32_t)((GAL_SYNTH_RATE << 16) / 32000))   // 49152

static void gal_audio_block(void)
{
    for (int i = 0; i < GAL_OUT_FRAMES; i++) {
        const int32_t d = (int32_t)rs_cur - (int32_t)rs_prev;
        const int16_t s = (int16_t)((int32_t)rs_prev + ((d * (int32_t)(rs_frac >> 8)) >> 8));
        aud_out[2 * i] = aud_out[2 * i + 1] = s;
        rs_frac += RS_STEP;
        while (rs_frac >= 0x10000) {
            rs_frac -= 0x10000;
            rs_prev = rs_cur;
            rs_cur  = gal_synth_sample();
        }
    }
    // ⭐ La write BLOCCA: e' l'orologio ([[feedback_task_audio_indietro_watchdog]]).
    audio_pce_write(aud_out, GAL_OUT_FRAMES);
}

static void gal_audio_init(void)
{
    // ⛔⛔⛔ L'audio PRIMA del framebuffer ([[feedback_audio_muto_e_ram_interna]]).
    audio_pce_begin();
    aud_out = (int16_t *)heap_caps_malloc(GAL_OUT_FRAMES * 2 * sizeof(int16_t),
                                          MALLOC_CAP_INTERNAL);
    if (!aud_out) aud_out = (int16_t *)heap_caps_malloc(GAL_OUT_FRAMES * 2 * sizeof(int16_t),
                                                       MALLOC_CAP_SPIRAM);
    audio_ok = (aud_out != nullptr);
    if (audio_ok) memset(aud_out, 0, GAL_OUT_FRAMES * 2 * sizeof(int16_t));
}

static void gal_audio_task(void *arg) { (void)arg; for (;;) gal_audio_block(); }

// ---------------------------------------------------------------- caricamento
static bool gal_load_all(char *err, size_t errlen)
{
    struct F { const char *p; size_t n; };
    static const F FILES[] = {
        { "/sdcard/galaxian/rom.bin",     GAL_ROM_SIZE },                 // 16384
        { "/sdcard/galaxian/tiles.bin",   GAL_NUM_TILES * 8 * 2 },        //  4096
        { "/sdcard/galaxian/sprites.bin", 4 * GAL_NUM_SPRITE * 16 * 4 },  // 16384
        { "/sdcard/galaxian/cmap.bin",    8 * 4 * 2 },                    //    64
    };
    void **D[4] = { (void **)&main_rom, (void **)&tiles,
                    (void **)&sprites, (void **)&colormap };

    if (!sd_mount_ready()) { snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED")); return false; }

    for (int i = 0; i < 4; i++) {
        // ⭐ Tile, sprite e tavolozza sono i buffer CALDI: letti una volta per
        // pixel disegnato, vanno in RAM INTERNA. La ROM in PSRAM: una lettura
        // per fetch ([[feedback_ottimizzare_contando_accessi]]).
        const bool calda = (i >= 1);
        *D[i] = heap_caps_malloc(FILES[i].n, calda ? MALLOC_CAP_INTERNAL : MALLOC_CAP_SPIRAM);
        if (!*D[i]) *D[i] = heap_caps_malloc(FILES[i].n, MALLOC_CAP_SPIRAM);
        if (!*D[i]) { snprintf(err, errlen, TR("MEMORIA ESAURITA (%s)", "OUT OF MEMORY (%s)"), FILES[i].p); return false; }
        if (sd_read_exact(FILES[i].p, *D[i], FILES[i].n) != FILES[i].n) {
            snprintf(err, errlen, TR("MANCA/ERRATO %s", "MISSING/BAD %s"), FILES[i].p);
            return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------- messaggi
static void gal_text_direct(int x, int y, const char *s, uint16_t fg, int SCALA);

static void gal_fatal(const char *msg)
{
    lcd.clear_fb_black();
    for (int k = 0; k < 3; k++) {
        gal_text_direct(40, 240, "GALAXIAN", 0xFFE0, 5);
        gal_text_direct(40, 320, msg, 0xF800, 3);
        gal_text_direct(40, 380, TR("START torna al menu", "START back to menu"), 0x8C51, 2);
    }
    uint8_t prev = bt_get_buttons();
    for (;;) {
        const uint8_t b = bt_get_buttons();
        const uint8_t e = (uint8_t)(b & ~prev);
        prev = b;
        if (e & (B_FIRE | B_START)) break;
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    esp_restart();
}

// ==================================================================== task
// ⭐ IL CONTO DELLA RAM INTERNA, scritto PRIMA di flashare
// ([[feedback_audio_muto_e_ram_interna]]): l'heap interno vero e' ~305 KB.
//     stack di questo task            16.384
//     stack del task audio             4.096
//     memory[] (RAM emulata)           3.328
//     aud_out                          1.024
//     tiles + sprites + cmap          20.544   <- i buffer caldi da SD
//     fb (224x288x2)                 129.024   <- con ripiego in PSRAM
//     ------------------------------------------
//                                    174.400 byte su ~305.000
// La ROM (16 KB) sta in PSRAM. ⚠️ Come su SUPER COBRA e FROGGER i 129 KB del
// framebuffer sono appena SOPRA i ~120 KB oltre i quali il quadro si paga due
// volte: se il margine sparisse, la mossa gia' nota e' rendere a BANDE.
static void gal_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)GAL_W * GAL_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();
    gal_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                    TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    memory = (uint8_t *)heap_caps_calloc(1, GAL_MEM_SIZE, MALLOC_CAP_INTERNAL);
    if (!memory) gal_fatal(TR("RAM INTERNA ESAURITA", "INTERNAL RAM FULL"));
    // azzerata come lo erano i globali; se l'interna non basta, PSRAM
    gs = (GalScena *)heap_caps_calloc(1, sizeof(GalScena), MALLOC_CAP_INTERNAL);
    if (!gs) gs = (GalScena *)heap_caps_calloc(1, sizeof(GalScena), MALLOC_CAP_SPIRAM);
    if (!gs) gal_fatal(TR("RAM ESAURITA", "RAM FULL"));

    nmi_enable = 0; stars_enabled = false; stars_initialized = false;
    star_count = 0; star_scroll_offset = 0; frame_counter = 0;
    active_sprites = 0; bullet_active = 0;
    coin_prec = false; coin_read_pulse = 0;
    memset(soundregs, 0, sizeof(soundregs));
    gal_noise_rng = gal_fire_rng = 1;
    gal_tone_cnt = gal_lfo_acc = 0; gal_fs_cnt[0] = gal_fs_cnt[1] = gal_fs_cnt[2] = 0;
    gal_tone_toggle = 1; gal_fs_toggle[0] = gal_fs_toggle[1] = gal_fs_toggle[2] = 1;
    gal_fire_cnt = 0; gal_last_pitch = -1; gal_pitch_active = 0;
    rs_prev = rs_cur = 0; rs_frac = 0;

    if (!gal_load_all(err, sizeof(err))) gal_fatal(err);

#if GAL_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    z80_bus_set(&GAL_BUS);
    ResetZ80(&cpu);
    cpu.IAutoReset = 1;
    cpu.TrapBadOps = 0;

    bt_input_begin();

    gal_audio_init();
    if (audio_ok) {
        // ⚠️ La create si CONTROLLA ([[feedback_stack_task_prenotato_per_primo]]).
        if (xTaskCreatePinnedToCore(gal_audio_task, "gal_audio", 4096,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            audio_ok = false;
    }

    fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    if (!fb || !gamebuf) gal_fatal(TR("MEMORIA VIDEO ESAURITA", "OUT OF VIDEO MEMORY"));
    memset(fb, 0, fb_sz); memset(gamebuf, 0, gb_sz);

    lcd.clear_fb_black();

    uint32_t fcount = 0;
    int64_t start_held_since = 0;
    // ⭐⭐ L'ACCUMULATORE: emulazione a tempo VERO, non «un quadro per disegno»
    // ([[feedback_multi_step_emulation]]).
    int64_t emul_acc = 0;
    int64_t t_prec = esp_timer_get_time();

    for (;;) {
        const int64_t t0 = esp_timer_get_time();
        int64_t dt = t0 - t_prec;
        t_prec = t0;
        if (dt > 500000) dt = FRAME_US;
        emul_acc += dt;
        int passi = (int)(emul_acc / FRAME_US);
        emul_acc -= (int64_t)passi * FRAME_US;
        if (passi < 1) passi = 1;
        if (passi > 6) passi = 6;
        for (int p = 0; p < passi; p++) gal_run_frame();

        gal_render();
        gal_scale();
        gal_flush();
        if (ppa_direct) gal_vol_bar_pannello();

        fcount++;

        if (bt_get_buttons() & B_START) {
            if (!start_held_since) start_held_since = esp_timer_get_time();
            else if (esp_timer_get_time() - start_held_since >= 3000000) break;
        } else start_held_since = 0;

        const int64_t due = t0 + FRAME_US;
        int64_t left = due - esp_timer_get_time();
        if (left > 2000) vTaskDelay(pdMS_TO_TICKS((left - 1000) / 1000));
        while (esp_timer_get_time() < due) { }
        if ((fcount & 63) == 0) vTaskDelay(1);
    }

    lcd.clear_fb_black();
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

void galaxian_start(void)
{
    xTaskCreatePinnedToCore(gal_task, "galaxian", 16384, nullptr, 5, nullptr, 1);
}

// ---------------------------------------------------------------- testo
#include "font8x8.h"
static void gal_text_direct(int x, int y, const char *s, uint16_t fg, int SCALA)
{
    if (SCALA < 1) SCALA = 1;
    int n = (int)strlen(s);
    if (n > 40) n = 40;
    const int W = n * 8 * SCALA, H = 8 * SCALA;
    if (W <= 0 || W > LCD_H_RES) return;
    if (x < 0) x = 0;

    uint16_t *buf = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_INTERNAL);
    if (!buf) buf = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_SPIRAM);
    if (!buf) return;
    memset(buf, 0, (size_t)W * H * 2);

    for (int ci = 0; ci < n; ci++) {
        char c = s[ci];
        if (c < 0x20 || c > 0x7E) c = 0x20;
        const uint8_t *g = FONT8X8[c - 0x20];
        for (int row = 0; row < 8; row++) {
            const uint8_t bits = g[row];
            for (int col = 0; col < 8; col++) {
                if (!(bits & (1 << col))) continue;
                const int px0 = (ci * 8 + col) * SCALA, py0 = row * SCALA;
                for (int dy = 0; dy < SCALA; dy++)
                    for (int dx = 0; dx < SCALA; dx++)
                        buf[(py0 + dy) * W + (px0 + dx)] = fg;
            }
        }
    }
    lcd.lcd_draw_bitmap(x, y, x + W, y + H, buf);
    heap_caps_free(buf);
}

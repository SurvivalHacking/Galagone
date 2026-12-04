// ============================================================================
// mooncresta.cpp — MOON CRESTA (Nichibutsu 1980) sul CABINATONE, menu SHOOT'EM UP.
//
// ⭐⭐ IL GUSCIO E' `galaxian.cpp` DI QUESTA CONSOLE, chiuso al PRIMO flash il
// 23/09: stesso chip video, stessa `set_raw()`, stesso audio discreto, stessa
// tavolozza a 32 voci ([[feedback_porta_non_riprogettare]]). Cambia solo cio' che
// il driver dice che cambia, letto alla FONTE (MAME `src/mame/galaxian/`):
//   GAME( 1980, mooncrst, 0, mooncrst, mooncrst, galaxian_state, init_mooncrst,
//         ROT90, "Nichibutsu", "Moon Cresta (Nichibutsu)", MACHINE_SUPPORTS_SAVE )
//
// LE DIFFERENZE DA GALAXIAN, tutte dal driver di OGGI:
//  1) **MAPPA DI MEMORIA** `mooncrst_map_base` + `mooncrst_map`: ROM 0000-3FFF,
//     RAM 8000 (1 KB, specchio 0400), VRAM 9000, OBJRAM 9800, ingressi
//     A000/A800/B000, watchdog B800; NMI a **B000** (Galaxian: 7001), stelle a
//     B004, latch del suono a A800-A807, LFO a A004-A007, passo a B800.
//     `unmap_value_high()`: cio' che non e' mappato si legge **0xFF**.
//  2) **BANCO GRAFICO** `galaxian_gfxbank_w` (A000-A002) +
//     `mooncrst_extend_tile_info` / `mooncrst_extend_sprite_info`: 512 tile e
//     128 sprite. ⛔⛔ Il porting SPINNERINO lo SEMPLIFICAVA (un solo registro e
//     il bit 0x40 dell'ATTRIBUTO): la regola vera usa tre registri e i bit del
//     CODICE. Trascritta da `galaxian_v.cpp` riga per riga.
//  3) **DIP** dai default di `INPUT_PORTS_START( mooncrst )`: IN1 = 0x80
//     (inglese, bonus a 30.000), IN2 = 0x00 (1 gettone 1 partita). ⛔ Il
//     porting SPINNERINO metteva IN1 = 0x40, cioe' bonus a 50.000 e lingua
//     GIAPPONESE, e credeva che IN2 avesse le vite (in mooncrst non ci sono).
//  4) Il programma e' CIFRATO: lo decifra `romconv_mooncrst.py` come fa
//     `init_mooncrst()` (provato: 0 byte diversi dal programma in chiaro del
//     porting SPINNERINO, che gira).
//
// ⛔⛔⛔ NESSUNO STATO GLOBALE: tutto sta in `McStato`, allocata quando il gioco
// parte. Ogni byte di `.bss` e' RAM interna tolta ANCHE al PC ENGINE, la cui
// VRAM finisce in PSRAM sotto la soglia di `pce_alloc_calda()`
// ([[feedback_pce_lento_globali_soglia_vram]], pagato il 21/09 e il 25/09).
// Si usa il trucco gia' provato del NES: puntatore + macro OMONIME, cosi' il
// codice e' parola per parola quello di Galaxian.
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
  #define MC_HAS_PPA 1
#else
  #define MC_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "audio_pce.h"
#include "sd_rom.h"
#include "font8x8.h"
#include "mooncresta.h"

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
// ⭐ La STESSA di GALAXIAN, SUPER COBRA e FROGGER: stesso chip video, stessa
// `set_raw()` (galaxian_base) e stesso buffer galagino a 36 righe di tile.
// L'angolo del PPA e' quello di Galaxian, che sul cabinato esce DRITTO con
// questo stesso buffer VERTICALE ([[ppa_srm_ordine_operazioni]]: ci si ancora
// a un gioco che gira, non si ragiona sul verso).
#define MC_W    224
#define MC_H    288
#define MC_ROWS 36
#define MC_COLS 28
#define MC_VIS_Y0 16
#define MC_VIS_H  256

#define MC_PANNELLO_GIRATO 1
#if MC_PANNELLO_GIRATO
  #define MC_ROT_PPA PPA_SRM_ROTATION_ANGLE_270
  #define GW    784                   // 256 x 49/16 — asse X del gioco
  #define GH    588                   // 224 x 42/16 — asse Y del gioco
#else
  #define MC_ROT_PPA PPA_SRM_ROTATION_ANGLE_0
  #define GW    448
  #define GH    512
#endif
#define MC_OX ((LCD_H_RES - GW) / 2)
#define MC_OY ((LCD_V_RES - GH) / 2)

// galaxian_base(): 18.432.000/(1152 x 264) = 60,606 Hz -> 16.500 us esatti,
// e il quadro della CPU (pixel clock / 6) e' 50.688 cicli.
#define FRAME_US 16500
#define MC_CYC_FRAME 50688

// ✅ Come GALAXIAN, deciso dal banco contro MAME: pen DIRETTO e scala delle
// stelle di `galaxian_palette()` {0,194,214,255}. Il banco di Moon Cresta lo
// RIMISURA sul suo titolo ([[spinner_cinque_porting_cabinatone]]: l'ordine dei
// piani non si copia, si prova).
#define MC_PIANI_SCAMBIATI 0
#define MC_STAR_SCALA_MAME 1

// DIP, dai default di INPUT_PORTS_START( mooncrst ) nel driver di oggi.
#define MC_DIP_IN1  0x80    // bit 7 = 1 inglese, bit 6 = 0 bonus a 30.000
#define MC_DIP_IN2  0x00    // coin A 1C_1C, coin B 1C_1C

// La RAM emulata in un blocco solo (stessi indici di Galaxian).
#define MC_MEM_RAM   0x0000    // $8000-$83FF  1 KB  RAM di lavoro (specchio $8400)
#define MC_MEM_VRAM  0x0800    // $9000-$93FF  1 KB  codici dei caratteri
#define MC_MEM_ORAM  0x0C00    // $9800-$98FF  256 B scroll + sprite + spari
#define MC_MEM_SIZE  0x0D00

#define MC_ROM_SIZE    0x4000
#define MC_NUM_TILES   512      // regione gfx1 di 0x2000 byte
#define MC_NUM_SPRITE  128
#define MC_MAX_STARS   256

struct Sprite { uint16_t code; uint8_t color, flags; short x, y; };
struct Star { uint8_t x, y; uint16_t color; };

// ⛔⛔⛔ TUTTO lo stato del gioco, allocato in `mc_stato_nuovo()` quando il gioco
// parte: nei globali resta UN puntatore (4 byte). Vedi la testata.
struct McStato {
    Z80       cpu;
    uint8_t  *memory;
    uint8_t  *main_rom;                 // 16 KB, PSRAM
    uint16_t *tiles;                    // [512][8]      RAM interna
    uint32_t *sprites;                  // [4][128][16]  RAM interna
    uint16_t *colormap;                 // [8][4]        RAM interna
    uint16_t *fb, *gamebuf;
    size_t    fb_sz, gb_sz;
    uint16_t *rt;                       // base della striscia in disegno

    Sprite    sprite[16];
    int       active_sprites;
    short     bullet_x[8], bullet_y[8];
    uint8_t   bullet_active;
    Star      stars[MC_MAX_STARS];
    bool      star_visible[MC_MAX_STARS];
    int       star_count, star_scroll_offset;
    bool      stars_enabled, stars_initialized;
    uint32_t  frame_counter;

    uint8_t   nmi_enable;
    uint8_t   gfxbank[3];               // A000-A002 (galaxian_gfxbank_w)
    uint8_t   soundregs[16];
    bool      coin_prec;
    int       coin_read_pulse;
    int       run_resto;                // resto dei cicli fra un quadro e l'altro
    int       volbar_ultimo;

#if MC_HAS_PPA
    ppa_client_handle_t ppa;
    bool      ppa_ok;
#endif
    bool      ppa_direct;
    void     *panel_fb;

    // audio
    bool      audio_ok;
    int16_t  *aud_out;
    uint32_t  noise_rng, fire_rng;
    unsigned long tone_cnt, lfo_acc, fs_cnt[3];
    int       tone_toggle, fs_toggle[3];
    int       fire_cnt;
    int       last_pitch, pitch_active;
    int16_t   rs_prev, rs_cur;
    uint32_t  rs_frac;
};
static McStato *ms = nullptr;

#define cpu                (ms->cpu)
#define memory             (ms->memory)
#define main_rom           (ms->main_rom)
#define tiles              (ms->tiles)
#define sprites            (ms->sprites)
#define colormap           (ms->colormap)
#define fb                 (ms->fb)
#define gamebuf            (ms->gamebuf)
#define fb_sz              (ms->fb_sz)
#define gb_sz              (ms->gb_sz)
#define rt                 (ms->rt)
#define sprite             (ms->sprite)
#define active_sprites     (ms->active_sprites)
#define bullet_x           (ms->bullet_x)
#define bullet_y           (ms->bullet_y)
#define bullet_active      (ms->bullet_active)
#define stars              (ms->stars)
#define star_visible       (ms->star_visible)
#define star_count         (ms->star_count)
#define star_scroll_offset (ms->star_scroll_offset)
#define stars_enabled      (ms->stars_enabled)
#define stars_initialized  (ms->stars_initialized)
#define frame_counter      (ms->frame_counter)
#define nmi_enable         (ms->nmi_enable)
#define gfxbank            (ms->gfxbank)
#define soundregs          (ms->soundregs)
#define coin_prec          (ms->coin_prec)
#define coin_read_pulse    (ms->coin_read_pulse)
#if MC_HAS_PPA
#define ppa                (ms->ppa)
#define ppa_ok             (ms->ppa_ok)
#endif
#define ppa_direct         (ms->ppa_direct)
#define panel_fb           (ms->panel_fb)
#define audio_ok           (ms->audio_ok)
#define aud_out            (ms->aud_out)

// Alloca e azzera lo stato (azzerato come lo sarebbero stati i globali).
// La usano il task E il banco offline, cosi' il banco prova anche questa.
static bool mc_stato_nuovo(void)
{
    ms = (McStato *)heap_caps_calloc(1, sizeof(McStato), MALLOC_CAP_INTERNAL);
    if (!ms) ms = (McStato *)heap_caps_calloc(1, sizeof(McStato), MALLOC_CAP_SPIRAM);
    if (!ms) return false;
    ms->volbar_ultimo = -2;
    ms->noise_rng = ms->fire_rng = 1;
    ms->tone_toggle = 1;
    ms->fs_toggle[0] = ms->fs_toggle[1] = ms->fs_toggle[2] = 1;
    ms->last_pitch = -1;
    return true;
}

// ---------------------------------------------------------------- bus Z80
// `mooncrst_map_base` + `mooncrst_map` + `mooncrst_map_discrete`, con gli
// stessi specchi. A differenza di Galaxian A15 CONTA (la RAM sta a $8000).
static uint8_t mc_rd(uint16_t a)
{
    if (a < 0x4000) return main_rom ? main_rom[a] : 0xFF;
    if ((a & 0xF800) == 0x8000) return memory[MC_MEM_RAM  + (a & 0x03FF)];
    if ((a & 0xF800) == 0x9000) return memory[MC_MEM_VRAM + (a & 0x03FF)];
    if ((a & 0xF800) == 0x9800) return memory[MC_MEM_ORAM + (a & 0x00FF)];

    if ((a & 0xF800) == 0xA000) {          // IN0 — ATTIVI ALTI
        // ⚠️ Nessuna guardia su `bt_is_connected()`: senza pad appaiato
        // azzererebbe anche la plancia ([[feedback_guardia_sbagliata_sull_input]]).
        const uint8_t b = bt_get_buttons();
        uint8_t v = 0x00;                  // bit 5 = 0: mobile VERTICALE
        // ⭐ Il gettone e' un IMPULSO di due letture, come su Galaxian.
        if (coin_read_pulse > 0) { v |= 0x01; coin_read_pulse--; }
        if (b & B_LEFT)  v |= 0x04;
        if (b & B_RIGHT) v |= 0x08;
        if (b & B_FIRE)  v |= 0x10;
        return v;
    }
    if ((a & 0xF800) == 0xA800) {          // IN1: START + dip
        uint8_t v = MC_DIP_IN1;
        if (bt_get_buttons() & B_START) v |= 0x01;
        return v;
    }
    if ((a & 0xF800) == 0xB000) return MC_DIP_IN2;
    return 0xFF;                           // watchdog e non mappato: unmap_value_high
}

static void mc_wr(uint16_t a, uint8_t v)
{
    if ((a & 0xF800) == 0x8000) { memory[MC_MEM_RAM  + (a & 0x03FF)] = v; return; }
    if ((a & 0xF800) == 0x9000) { memory[MC_MEM_VRAM + (a & 0x03FF)] = v; return; }
    if ((a & 0xF800) == 0x9800) { memory[MC_MEM_ORAM + (a & 0x00FF)] = v; return; }

    if ((a & 0xF800) == 0xA000) {          // specchio 0x07F8
        const int o = a & 7;
        if (o < 3)  { gfxbank[o] = v; return; }                  // galaxian_gfxbank_w
        if (o >= 4) soundregs[1 + (o & 3)] = (uint8_t)(v & 1);    // i 4 bit del LFO
        return;                                                   // A003: contamonete
    }
    if ((a & 0xF800) == 0xA800) {          // FS1,FS2,FS3,HIT,-,FIRE,VOL1,VOL2
        soundregs[8 + (a & 7)] = (uint8_t)(v & 1);
        return;
    }
    if ((a & 0xF800) == 0xB000) {
        if ((a & 7) == 0) nmi_enable    = (uint8_t)(v & 1);       // irq_enable_w
        if ((a & 7) == 4) stars_enabled = (v & 1) != 0;
        return;                                                   // B006/B007: flip
    }
    if ((a & 0xF800) == 0xB800) { soundregs[0] = v; return; }     // passo del VCO
}

static uint8_t mc_in(uint16_t)        { return 0xFF; }
static void    mc_out(uint16_t, uint8_t) { }

static const Z80Bus MC_BUS = { mc_rd, mc_wr, mc_in, mc_out, mc_rd };

// ---------------------------------------------------------------- esecuzione
static void mc_run_frame(void)
{
    const bool coin_now = (bt_get_buttons() & B_COIN) != 0;
    if (coin_now && !coin_prec) coin_read_pulse = 2;
    coin_prec = coin_now;

    // ⭐ A cicli veri, col resto risommato: l'idiom di `arkanoid.cpp:818`.
    ms->run_resto = ExecZ80(&cpu, MC_CYC_FRAME + ms->run_resto);

    // L'unico interrupt e' l'NMI di fine quadro, se abilitato scrivendo a $B000.
    if (nmi_enable) IntZ80(&cpu, INT_NMI);
}

// ---------------------------------------------------------------- disegno
#if MC_PIANI_SCAMBIATI
static inline int mc_pen(unsigned pix) { return ((pix & 2) >> 1) | ((pix & 1) << 1); }
#else
static inline int mc_pen(unsigned pix) { return (int)(pix & 3); }
#endif
static inline const uint16_t *mc_tile_rom(uint16_t code) { return tiles + 8 * (size_t)code; }
static inline const uint16_t *mc_colors(uint8_t pal)     { return colormap + 4 * (size_t)(pal & 7); }
static inline const uint32_t *mc_sprite_rom(uint8_t flags, uint16_t code)
{
    return sprites + (((size_t)(flags & 3) * MC_NUM_SPRITE + code) * 16);
}
static inline uint16_t mc_rgb565(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

// `mooncrst_extend_tile_info` (galaxian_v.cpp), trascritta. Il `& 0x1FF`
// finale tiene il codice dentro i 512 tile anche se il gioco scrivesse nel
// registro del banco un valore diverso da 0/1 (MAME salva il byte intero).
static inline uint16_t mc_tile_code(uint16_t addr)
{
    uint16_t code = memory[MC_MEM_VRAM + addr];
    if (gfxbank[2] && (code & 0xC0) == 0x80)
        code = (uint16_t)((code & 0x3F) | (gfxbank[0] << 6) | (gfxbank[1] << 7) | 0x0100);
    return (uint16_t)(code & (MC_NUM_TILES - 1));
}

static void mc_blit_tile(short row, char col)
{
    if (row < 2 || row >= 34) return;
    const uint16_t addr = tileaddr[row][col];
    const uint16_t *tile = mc_tile_rom(mc_tile_code(addr));
    const uint16_t *colors = mc_colors(memory[MC_MEM_ORAM + 2 * (addr & 31) + 1] & 7);

    uint16_t *p = rt + 8 * col;
    for (char r = 0; r < 8; r++, p += (MC_W - 8)) {
        unsigned short pix = tile[r];
        for (char k = 0; k < 8; k++, pix >>= 2) {
            if (pix & 3) *p = colors[mc_pen(pix)];
            p++;
        }
    }
}

// Ogni COLONNA di 8 pixel ha il suo scroll (il quadro e' girato: nel buffer
// sono le righe). Il pezzo che sborda si disegna con la colonna «-1».
static void mc_blit_tile_scroll(short row, signed char col, uint8_t scroll)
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

    const uint16_t *tile = mc_tile_rom(mc_tile_code(addr));
    const uint16_t *colors = mc_colors(memory[MC_MEM_ORAM + 2 * (addr & 31) + 1] & 7);
    uint16_t *p = rt + 8 * col + sub;

    for (char r = 0; r < 8; r++, p += (MC_W - 8)) {
        unsigned short pix = (unsigned short)(tile[r] & mask);
        for (char k = 0; k < 8; k++, pix >>= 2) {
            if (pix & 3) *p = colors[mc_pen(pix)];
            p++;
        }
    }
}

static void mc_blit_sprite(short row, uint8_t s)
{
    const uint32_t *spr = mc_sprite_rom(sprite[s].flags, sprite[s].code);
    const uint16_t *colors = mc_colors(sprite[s].color);

    uint32_t mask = 0xFFFFFFFFul;
    if (sprite[s].x < 0) mask <<= -2 * sprite[s].x;
    if (sprite[s].x > MC_W - 16) mask >>= 2 * (sprite[s].x - (MC_W - 16));

    const short y_offset = sprite[s].y - 8 * row;
    unsigned char lines2draw = 8;
    if (y_offset < -8) lines2draw = (unsigned char)(16 + y_offset);
    unsigned short startline = 0;
    if (y_offset > 0) { startline = (unsigned short)y_offset; lines2draw = (unsigned char)(8 - y_offset); }
    if (y_offset < 0) spr -= y_offset;

    const int sx = sprite[s].x;
    uint16_t *p = rt + sx + MC_W * startline;
    for (char r = 0; r < lines2draw; r++, p += (MC_W - 16)) {
        uint32_t pix = *spr++ & mask;
        for (char k = 0; k < 16; k++, pix >>= 2) {
            const int px = sx + k;
            if ((pix & 3) && px >= 0 && px < MC_W) *p = colors[mc_pen(pix)];
            p++;
        }
    }
}

// Il generatore delle stelle e' un registro a scorrimento a 17 bit: la stessa
// sequenza di `stars_init()` di MAME. Il colore si compone NATIVO.
static void mc_stars_init(void)
{
#if MC_STAR_SCALA_MAME
    static const uint8_t starmap[4] = { 0, 194, 214, 255 };   // da galaxian_palette()
#else
    static const uint8_t starmap[4] = { 0, 150, 200, 255 };   // quella del sorgente
#endif
    uint16_t lut[64];
    for (int i = 0; i < 64; i++) {
        const uint8_t r = starmap[((i >> 4) & 2) | ((i >> 5) & 1)];
        const uint8_t g = starmap[((i >> 2) & 2) | ((i >> 3) & 1)];
        const uint8_t b = starmap[((i >> 0) & 2) | ((i >> 1) & 1)];
        lut[i] = mc_rgb565(r, g, b);
    }

    star_count = 0;
    uint32_t sh = 0;
    for (int i = 0; i < 131071 && star_count < MC_MAX_STARS; i++) {
        if ((sh & 0x1FE01) == 0x1FE00) {
            const int ci = (~sh >> 3) & 0x3F;
            const int x = (i % 512) / 2, y = i / 512;
            if ((y ^ (x >> 3)) & 1) {
                const int gx = 255 - y, gy = x + 16;
                if (gx >= 0 && gx < MC_W && gy >= 16 && gy < MC_H) {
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

static void mc_extract_objects(void)
{
    // ⭐ L'azzeramento e' INCONDIZIONATO ([[feedback_if_con_corpo_commentato]]).
    active_sprites = 0;
    for (int idx = 7; idx >= 0 && active_sprites < 16; idx--) {
        const uint8_t *b = memory + MC_MEM_ORAM + 0x40 + 4 * idx;
        Sprite s;
        uint16_t code = (uint16_t)(b[1] & 0x3F);
        // `mooncrst_extend_sprite_info` (galaxian_v.cpp), trascritta.
        if (gfxbank[2] && (code & 0x30) == 0x20)
            code = (uint16_t)((code & 0x0F) | (gfxbank[0] << 4) | (gfxbank[1] << 5) | 0x40);
        s.code  = (uint16_t)(code & (MC_NUM_SPRITE - 1));
        s.flags = (uint8_t)((b[1] >> 6) & 3);
        s.color = (uint8_t)(b[2] & 7);
        s.x = (short)(b[0] - 16);
        s.y = (short)(b[3] + 16);
        if (b[3] && s.y > -16 && s.y < MC_H && s.x > -16 && s.x < MC_W)
            sprite[active_sprites++] = s;
    }

    bullet_active = 0;
    for (int idx = 0; idx < 8; idx++) {
        const uint8_t *bb = memory + MC_MEM_ORAM + 0x60 + 4 * idx;
        bullet_x[idx] = (short)(bb[1] - 16);
        bullet_y[idx] = (short)(266 - bb[3]);
        if (bb[1] && bb[3] && bullet_x[idx] >= 0 && bullet_x[idx] < MC_W &&
            bullet_y[idx] > -4 && bullet_y[idx] < MC_H)
            bullet_active |= (uint8_t)(1 << idx);
    }
}

static void mc_render_strip(short row)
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
                if (sx >= 0 && sx < MC_W) {
                    uint16_t *q = rt + (sy - row_top) * MC_W + sx;
                    if (*q == 0x0000) *q = stars[i].color;
                }
            }
        }
    }

    const uint8_t scroll = memory[MC_MEM_ORAM + 2 * (row - 2)];
    if (scroll == 0) {
        for (char col = 0; col < MC_COLS; col++) mc_blit_tile(row, col);
    } else {
        if (scroll & 7) mc_blit_tile_scroll(row, -1, scroll);
        for (signed char col = 0; col < MC_COLS; col++) mc_blit_tile_scroll(row, col, scroll);
    }

    for (uint8_t s = 0; s < (uint8_t)active_sprites; s++)
        if (sprite[s].y < 8 * (row + 1) && (sprite[s].y + 16) > 8 * row)
            mc_blit_sprite(row, s);

    if (bullet_active) {
        const short row_top = 8 * row, row_bot = row_top + 8;
        for (int b = 0; b < 8; b++) {
            if (!(bullet_active & (1 << b))) continue;
            const short bx = bullet_x[b], by = bullet_y[b];
            if (bx < 0 || bx >= MC_W) continue;
            if (by + 2 <= row_top || by >= row_bot) continue;
            // `galaxian_draw_bullet` anche per mooncrst (init_mooncrst): il
            // missile del giocatore (l'ottavo) e' GIALLO, gli altri bianchi.
            const uint16_t color = (b == 7) ? 0xFFE0 : 0xFFFF;
            for (int py = 0; py < 2; py++) {
                const short sy = by + py;
                if (sy < row_top || sy >= row_bot) continue;
                uint16_t *line = rt + (sy - row_top) * MC_W;
                line[bx] = color;
                if (bx + 1 < MC_W) line[bx + 1] = color;
            }
        }
    }
}

static void mc_render(void)
{
    if (!stars_initialized) mc_stars_init();

    if (stars_enabled) star_scroll_offset = (star_scroll_offset + 1) % 272;

    // Il lampeggio si calcola UNA VOLTA per quadro, non dentro le strisce
    // ([[feedback_no_costly_calls_in_render]]).
    frame_counter++;
    for (int i = 0; i < star_count; i++) {
        const int period = 60 + ((i * 131) % 240);
        const int duty   = 10 + ((i * 97) % 40);
        star_visible[i] = (int)((frame_counter + (uint32_t)i) % (uint32_t)period) < duty;
    }

    mc_extract_objects();
    memset(fb, 0, (size_t)MC_W * MC_H * 2);
    for (short srow = 0; srow < MC_ROWS; srow++) {
        rt = fb + (size_t)srow * 8 * MC_W;
        mc_render_strip(srow);
    }
}

// ---------------------------------------------------------------- scala/blit
static void mc_scale(void)
{
#if MC_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};
        op.in.buffer          = fb;
        op.in.pic_w           = MC_W;   op.in.pic_h   = MC_H;
        op.in.block_w         = MC_W;   op.in.block_h = MC_VIS_H;
        op.in.block_offset_x  = 0;      op.in.block_offset_y = MC_VIS_Y0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? MC_OX : 0;
        op.out.block_offset_y = direct ? MC_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = MC_ROT_PPA;
        // ⚠️ Con 90/270 gli assi si scambiano ([[ppa_srm_ordine_operazioni]]).
        op.scale_x            = (float)GH / (float)MC_W;       // 588/224 = 2,625
        op.scale_y            = (float)GW / (float)MC_VIS_H;   // 784/256 = 3,0625
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) { ppa_direct = direct; return; }
        ppa_ok = false;
    }
#endif
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)MC_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)MC_VIS_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(MC_VIS_Y0 + (((uint32_t)y * ystep) >> 16)) * MC_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void mc_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(MC_OX, MC_OY, MC_OX + GW, MC_OY + GH, gamebuf);
}

// ⛔⛔ La barra del volume va nella BANDA NERA del pannello, in pixel di
// PANNELLO: il monitor e' girato come per GALAXIAN
// ([[feedback_barra_volume_player_autonomi]]).
static void mc_vol_bar_pannello(void)
{
    const bool acceso = bt_vol_mode();
    const int  fill   = acceso ? bt_vol_pct() : -1;
    if (fill == ms->volbar_ultimo) return;
    ms->volbar_ultimo = fill;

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
// ⭐⭐ LA SINTESI DISCRETA E' QUELLA DI GALAXIAN, INTATTA, A 24 kHz, ricampionata
// 3:4 verso i 32 kHz dell'I2S: il porting SPINNERINO usa per Moon Cresta la
// stessa `Audio::galaxian_render_buffer()`, e MAME monta lo stesso circuito
// ([[feedback_adattare_il_ritmo_non_le_costanti]]). Il guadagno e' quello
// misurato su Galaxian; il banco lo RIMISURA su questo gioco.
#define MC_SYNTH_RATE 24000
#define MC_OUT_FRAMES 256
#define MC_GAIN 48

static int16_t mc_synth_sample(void)
{
    McStato *const S = ms;
    const int vco_pitch = soundregs[0];
    const int vol1 = soundregs[14], vol2 = soundregs[15];
    const int vco_vol = (vol1 || vol2) ? (20 + vol1 * 20 + vol2 * 20) : 25;
    const unsigned long half_period_fp = (unsigned long)(256 - vco_pitch) * 32;

    if (vco_pitch != S->last_pitch) { S->pitch_active = 500; S->last_pitch = vco_pitch; }
    if (S->pitch_active > 0) S->pitch_active--;
    const bool vco_on = (half_period_fp > 32) && (vol1 || vol2 || S->pitch_active > 0);

    static const int fs_period[3] = { 92, 71, 52 };     // a 24 kHz
    const int lfo_val = soundregs[1] | (soundregs[2] << 1) |
                        (soundregs[3] << 2) | (soundregs[4] << 3);
    const unsigned long lfo_period  = lfo_val ? (MC_SYNTH_RATE / (lfo_val + 1)) : 0;
    const unsigned long lfo_on_time = lfo_period * 6 / 10;
    // ⚠️ FS1/FS2/FS3 spenti anche nel sorgente («needs tuning»), come su
    // Galaxian: si accendono quando qualcuno li tara, non di nascosto.
    const bool fs_any = false;

    int32_t value = 0;

    if (vco_on) {
        S->tone_cnt += 256;
        if (S->tone_cnt >= half_period_fp) {
            S->tone_cnt -= half_period_fp;
            S->tone_toggle = -S->tone_toggle;
        }
        value += S->tone_toggle * vco_vol;
    }

    if (fs_any && lfo_val > 0 && lfo_period > 0) {
        S->lfo_acc++;
        if (S->lfo_acc >= lfo_period) S->lfo_acc = 0;
        if (S->lfo_acc < lfo_on_time) {
            const int sweep = (int)(S->lfo_acc * 50 / lfo_on_time);
            for (int f = 0; f < 3; f++) {
                if (!soundregs[8 + f]) continue;
                int mod = fs_period[f] * (100 - sweep) / 100;
                if (mod < 4) mod = 4;
                S->fs_cnt[f]++;
                if (S->fs_cnt[f] >= (unsigned long)mod) {
                    S->fs_cnt[f] = 0; S->fs_toggle[f] = -S->fs_toggle[f];
                }
                const int env = (S->lfo_acc < lfo_on_time / 4)
                              ? (int)(S->lfo_acc * 30 / (lfo_on_time / 4)) : 30;
                value += S->fs_toggle[f] * env;
            }
        }
    }

    if (soundregs[11]) {                       // HIT: esplosione
        const uint32_t b = ((S->noise_rng >> 0) ^ (S->noise_rng >> 3)) & 1;
        S->noise_rng = (S->noise_rng >> 1) | (b << 16);
        value += (S->noise_rng & 1) ? 90 : -90;
    }
    if (soundregs[13]) {                       // FIRE: sparo
        S->fire_cnt++;
        if (S->fire_cnt >= 9) {
            S->fire_cnt = 0;
            const uint32_t b = ((S->fire_rng >> 0) ^ (S->fire_rng >> 3)) & 1;
            S->fire_rng = (S->fire_rng >> 1) | (b << 16);
        }
        value += (S->fire_rng & 1) ? 70 : -70;
    }

    value *= MC_GAIN;
    if (value >  32767) value =  32767;
    if (value < -32768) value = -32768;
    return (int16_t)value;
}

// Ricampionatore lineare 24 -> 32 kHz, rapporto ESATTO 3/4.
#define RS_STEP ((uint32_t)((MC_SYNTH_RATE << 16) / 32000))   // 49152

static void mc_audio_block(void)
{
    McStato *const S = ms;
    for (int i = 0; i < MC_OUT_FRAMES; i++) {
        const int32_t d = (int32_t)S->rs_cur - (int32_t)S->rs_prev;
        const int16_t s = (int16_t)((int32_t)S->rs_prev + ((d * (int32_t)(S->rs_frac >> 8)) >> 8));
        aud_out[2 * i] = aud_out[2 * i + 1] = s;
        S->rs_frac += RS_STEP;
        while (S->rs_frac >= 0x10000) {
            S->rs_frac -= 0x10000;
            S->rs_prev = S->rs_cur;
            S->rs_cur  = mc_synth_sample();
        }
    }
    // ⭐ La write BLOCCA: e' l'orologio ([[feedback_task_audio_indietro_watchdog]]).
    audio_pce_write(aud_out, MC_OUT_FRAMES);
}

static void mc_audio_init(void)
{
    // ⛔⛔⛔ L'audio PRIMA del framebuffer ([[feedback_audio_muto_e_ram_interna]]).
    audio_pce_begin();
    aud_out = (int16_t *)heap_caps_malloc(MC_OUT_FRAMES * 2 * sizeof(int16_t),
                                          MALLOC_CAP_INTERNAL);
    if (!aud_out) aud_out = (int16_t *)heap_caps_malloc(MC_OUT_FRAMES * 2 * sizeof(int16_t),
                                                       MALLOC_CAP_SPIRAM);
    audio_ok = (aud_out != nullptr);
    if (audio_ok) memset(aud_out, 0, MC_OUT_FRAMES * 2 * sizeof(int16_t));
}

static void mc_audio_task(void *arg) { (void)arg; for (;;) mc_audio_block(); }

// ---------------------------------------------------------------- caricamento
static bool mc_load_all(char *err, size_t errlen)
{
    struct F { const char *p; size_t n; };
    static const F FILES[] = {
        { "/sdcard/mooncrst/rom.bin",     MC_ROM_SIZE },                   // 16384
        { "/sdcard/mooncrst/tiles.bin",   MC_NUM_TILES * 8 * 2 },          //  8192
        { "/sdcard/mooncrst/sprites.bin", 4 * MC_NUM_SPRITE * 16 * 4 },    // 32768
        { "/sdcard/mooncrst/cmap.bin",    8 * 4 * 2 },                     //    64
    };
    void **D[4] = { (void **)&main_rom, (void **)&tiles,
                    (void **)&sprites, (void **)&colormap };

    if (!sd_mount_ready()) { snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED")); return false; }

    for (int i = 0; i < 4; i++) {
        // ⭐ Tile, sprite e tavolozza sono i buffer CALDI: RAM INTERNA. La ROM
        // in PSRAM ([[feedback_ottimizzare_contando_accessi]]).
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
static void mc_text_direct(int x, int y, const char *s, uint16_t fg, int SCALA);

static void mc_fatal(const char *msg)
{
    lcd.clear_fb_black();
    for (int k = 0; k < 3; k++) {
        mc_text_direct(40, 240, "MOON CRESTA", 0xFFE0, 5);
        mc_text_direct(40, 320, msg, 0xF800, 3);
        mc_text_direct(40, 380, TR("START torna al menu", "START back to menu"), 0x8C51, 2);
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
//     McStato                         ~1.700
//     memory[] (RAM emulata)           3.328
//     aud_out                          1.024
//     tiles + sprites + cmap          41.024   <- il doppio di Galaxian
//     fb (224x288x2)                 129.024   <- con ripiego in PSRAM
//     ------------------------------------------
//                                    196.580 byte su ~305.000
// La ROM (16 KB) sta in PSRAM.
static void mc_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };

    if (!mc_stato_nuovo()) {
        // senza stato non c'e' nemmeno dove scrivere: si torna al menu
        esp_restart();
    }
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)MC_W * MC_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();
    mc_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                   TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    memory = (uint8_t *)heap_caps_calloc(1, MC_MEM_SIZE, MALLOC_CAP_INTERNAL);
    if (!memory) mc_fatal(TR("RAM INTERNA ESAURITA", "INTERNAL RAM FULL"));

    if (!mc_load_all(err, sizeof(err))) mc_fatal(err);

#if MC_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    z80_bus_set(&MC_BUS);
    ResetZ80(&cpu);
    cpu.IAutoReset = 1;
    cpu.TrapBadOps = 0;

    bt_input_begin();

    mc_audio_init();
    if (audio_ok) {
        // ⚠️ La create si CONTROLLA ([[feedback_stack_task_prenotato_per_primo]]).
        if (xTaskCreatePinnedToCore(mc_audio_task, "mc_audio", 4096,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            audio_ok = false;
    }

    fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    if (!fb || !gamebuf) mc_fatal(TR("MEMORIA VIDEO ESAURITA", "OUT OF VIDEO MEMORY"));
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
        for (int p = 0; p < passi; p++) mc_run_frame();

        mc_render();
        mc_scale();
        mc_flush();
        if (ppa_direct) mc_vol_bar_pannello();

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

void mooncresta_start(void)
{
    xTaskCreatePinnedToCore(mc_task, "mooncresta", 16384, nullptr, 5, nullptr, 1);
}

// ---------------------------------------------------------------- testo
static void mc_text_direct(int x, int y, const char *s, uint16_t fg, int SCALA)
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

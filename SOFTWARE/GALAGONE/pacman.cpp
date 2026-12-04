// ============================================================================
// pacman.cpp — PAC-MAN (Namco 1980) e MS. PAC-MAN (Midway 1981) sul CABINATONE.
//
// ⭐⭐ NON E' UN PORTING NUOVO: e' la **trascrizione** di quello che gira su
// SPINNERINO PLUS (`BACKUP SPINNERINO PLUS\SPINNERINO\machines\pacman\` e
// `\mspacman\`), che a sua volta e' il Pac-Man di Galagino
// ([[feedback_porta_non_riprogettare]]).
//
// ⭐ QUI IL VIDEO E' PIU' SEMPLICE CHE ALTROVE, e vale la pena dire perche':
// su SPINNERINO `prepare_frame()` disegna gia' il quadro **NATIVO 224x288** in
// un buffer PSRAM (`pac_full`) con i blitter originali di Galagino, e
// `render_row()` si limita a TRASPORLO nel framebuffer del pannello, che li' e'
// orizzontale. Su questa console il quadro e' verticale: `fb` **E'** quel
// buffer nativo, e a girarlo pensa il PPA. Quindi la trasposizione sparisce e i
// blitter si prendono tali e quali — nessuna riga di geometria riscritta,
// che e' esattamente cio' che e' costato caro su MotoRace.
//
// ⛔ Le differenze rispetto al sorgente sono SOLO quelle che l'hardware impone,
//    e sono TRE, tutte dichiarate:
//    1) ⛔⛔ COLORI BYTE-SWAPPED: `pacman_colormap` e' nel formato del display
//       **SPI** dello SPINNERINO (si vede a occhio: 0x00F8 = rosso pieno coi
//       byte scambiati). Il pannello DSI li vuole nativi -> si passa da `COL()`.
//       Stessa trappola gia' pagata su 1942, Time Pilot, Galaga e MotoRace;
//    2) **AUDIO**: il WSG Namco e' quello **gia' scritto e tarato** in
//       `galaga.cpp` per i 32 kHz di questo I2S — stesso chip, stessa mappa dei
//       registri (`soundregs`), cambia solo la tavola d'onda. ⚠️ Il passo
//       dell'accumulatore di SPINNERINO vale per 24 kHz: qui si usa la forma
//       corretta, quella che l'utente ha confermato «perfetto» su Xevious;
//    3) INPUT: `bt_get_buttons()` al posto di `input->buttons_get()`, e niente
//       `game_started` (era il ritorno al menu di SPINNERINO).
//
// L'hardware (MAME `src/mame/pacman/pacman.cpp`):
//   Z80 @ 3,072 MHz, ROM 16 KB, interrupt in **modo 2** col vettore scritto
//   sulla porta di uscita. Video 224x288 VERTICALE: tilemap 28x36 di tile 8x8 +
//   8 sprite 16x16. Suono: **WSG Namco a 3 canali**, gli stessi registri di
//   Galaga e Xevious.
//   Ms. Pac-Man: la stessa scheda piu' una ROM di estensione e il «decode
//   switching» — certe letture commutano fra le ROM originali e quelle
//   rappezzate. Le trappole sono trascritte dal sorgente, non dedotte.
//
// ⭐ ROM in FLASH: **niente sulla SD**, nemmeno il logo del menu.
// ============================================================================
// ⚡⚡ L'IDE compila a -Os e qui dentro c'e' il bus della Z80 piu' due blitter
// per pixel ([[m68k_ottimizzazioni_cabinatone]] punto 2).
#pragma GCC optimize("O2")

#include <Arduino.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_cache.h"
#if __has_include("driver/ppa.h")
  #include "driver/ppa.h"
  #define PAC_HAS_PPA 1
#else
  #define PAC_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "audio_pce.h"
#include "pacman.h"

extern "C" {
#include "cpus/z80/Z80.h"
}
#include "z80_bus.h"

#include "machines/pacman/pacman_rom.h"          // pacman_rom[16384]
#include "machines/pacman/pacman_dipswitches.h"  // PACMAN_DIP
#include "machines/pacman/pacman_tilemap.h"      // [256][8]
#include "machines/pacman/pacman_spritemap.h"    // pacman_sprites[4][64][16]
#include "machines/pacman/pacman_cmap.h"         // pacman_colormap[64][4]
#include "machines/pacman/pacman_wavetable.h"    // [8][32] signed char
#include "machines/pacman/tileaddr_pac.h"        // tileaddr[36][28]
#include "machines/mspacman/mspacman_pacrom.h"   // ROM Pac-Man rappezzate
#include "machines/mspacman/mspacman_auxrom.h"   // ROM di estensione
#include "machines/mspacman/mspacman_tilemap.h"
#include "machines/mspacman/mspacman_spritemap.h"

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
// ⭐ 224x288: la STESSA risoluzione nativa di Galaga, Time Pilot, 1942 e
// Xevious su questa console. Qui la geometria del gioco accanto trasferisce
// davvero — a differenza di MotoRace, che era 256x240 con pixel non quadri
// ([[feedback_costante_del_primo_caso]]: si controlla, non si presume).
// MAME `pacman.cpp`: `set_raw(..., 288, 0, 224, 264, 0, 288)` con ROT90.
#define PAC_W 224                // il quadro nativo, VERTICALE
#define PAC_H 288
#define PAC_ROWS 36              // righe di tile (36 x 8 = 288)
#define PAC_COLS 28

#define PAC_PANNELLO_GIRATO 1
#if PAC_PANNELLO_GIRATO
  #define PAC_ROT_PPA PPA_SRM_ROTATION_ANGLE_270
  #define GW    756                     // 288 x 2,625 (asse Y del gioco)
  #define GH    588                     // 224 x 2,625 (asse X del gioco)
#else
  #define PAC_ROT_PPA PPA_SRM_ROTATION_ANGLE_0   // il fb e' gia' verticale
  #define GW    448
  #define GH    576
#endif
#define PAC_OX ((LCD_H_RES - GW) / 2)
#define PAC_OY ((LCD_V_RES - GH) / 2)

#define FRAME_US 16667                  // 60 Hz

// ⚠️ 1250 giri x 4 passi = 5.000 istruzioni Z80 a quadro: e' `INST_PER_FRAME`
// del sorgente (300000/60/4), un numero gia' pagato dal collaudo. Non si tocca.
#define PAC_INST_PER_FRAME 1250

// La RAM vista dalla Z80 parte da 0x4000; l'indice piu' alto che il gioco tocca
// e' 0x506F-0x4000 = 0x106F (i registri degli sprite a 0x5060).
#define PAC_MEM_SIZE 0x1100

static uint8_t  *memory = nullptr;
static uint16_t *fb = nullptr, *gamebuf = nullptr;
static size_t    fb_sz = 0, gb_sz = 0;
static void     *panel_fb = nullptr;
#if PAC_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
static bool ppa_ok = false;
#endif
static bool ppa_direct = false;

// ---------------------------------------------------------- stato della scheda
static Z80      cpu;
static uint8_t  irq_enable = 0;
static uint8_t  irq_ptr = 0;            // vettore del modo 2, scritto sulla porta
static uint8_t  soundregs[0x20];
// ⭐ Il set: false = PAC-MAN, true = MS. PAC-MAN. Deciso da chi chiama
// `pacman_start()` / `mspacman_start()`, e da li' in poi non cambia piu'.
static bool     ms_set = false;
static bool     ms_decode = true;       // solo Ms. Pac-Man: quale ROM e' in vista

struct Sprite { uint8_t code, color, flags; short x, y; };
static Sprite sprite[16];
static int    active_sprites = 0;
static uint16_t *rt = nullptr;          // base della striscia in disegno

// ============================================================ bus Z80
// Trascritti alla lettera: quello di Pac-Man da `pacman.cpp`, quello di
// Ms. Pac-Man da `mspacman.cpp`. Sono TENUTI SEPARATI invece di mettere un `if`
// dentro a ognuno: cosi' ciascuno resta la copia fedele del suo sorgente e il
// bus non paga un confronto a ogni accesso.

// ---- comune: ingressi e registri ------------------------------------------
static uint8_t pac_in_5000(void)
{
    const uint8_t k = bt_get_buttons();
    uint8_t r = 0xFF;
    if (k & B_UP)    r &= ~0x01;
    if (k & B_LEFT)  r &= ~0x02;
    if (k & B_RIGHT) r &= ~0x04;
    if (k & B_DOWN)  r &= ~0x08;
    if (k & B_COIN)  r &= ~0x20;
    return r;
}

static uint8_t pac_in_5040(void)
{
    const uint8_t k = bt_get_buttons();
    uint8_t r = 0xFF;                    // 0xEF per il service
    if (k & B_START) r &= ~0x20;
    return r;
}

static void pac_io_write(uint16_t a, uint8_t v)
{
    // 0x5060-0x506F scrive anche in RAM (spriteram2)
    if ((a & 0xFFF0) == 0x5060) memory[a - 0x4000] = v;
    if (a == 0x5000) irq_enable = v & 1;
    if ((a & 0xFFE0) == 0x5040) soundregs[a - 0x5040] = v & 0x0F;
}

// ---- PAC-MAN ---------------------------------------------------------------
static uint8_t pac_op(uint16_t a) { return pacman_rom[a & 0x3FFF]; }

static uint8_t pac_rd(uint16_t a)
{
    a &= 0x7FFF;                         // A15 non e' cablato
    if (a < 16384) return pacman_rom[a];
    if ((a & 0xF000) == 0x4000) return memory[a - 0x4000];
    if ((a & 0xF000) == 0x5000) {
        if (a == 0x5080) return PACMAN_DIP;
        if (a == 0x5000) return pac_in_5000();
        if (a == 0x5040) return pac_in_5040();
    }
    return 0xFF;
}

static void pac_wr(uint16_t a, uint8_t v)
{
    a &= 0x7FFF;
    if ((a & 0xF000) == 0x4000) { memory[a - 0x4000] = v; return; }
    if ((a & 0xFF00) == 0x5000) { pac_io_write(a, v); return; }
}

// ---- MS. PAC-MAN -----------------------------------------------------------
// «Decode switching»: certe letture commutano fra le ROM originali e quelle
// rappezzate. Le zone sono quelle del sorgente, trascritte una per una.
static inline bool ms_disable_trap(uint16_t a)
{
    return (a >= 0x0038 && a <= 0x003F) ||
           (a >= 0x03B0 && a <= 0x03B7) ||
           (a >= 0x1600 && a <= 0x1607) ||
           (a >= 0x2120 && a <= 0x2127) ||
           (a >= 0x3FF0 && a <= 0x3FF7) ||
           (a >= 0x8000 && a <= 0x8007) ||
           (a >= 0x97F0 && a <= 0x97F7);
}

static uint8_t ms_fetch(uint16_t a)
{
    if (a >= 0x3FF8 && a <= 0x3FFF) {          // ENABLE trap
        ms_decode = true;
        return mspacman_pacrom[a];
    }
    if (ms_disable_trap(a)) {                  // DISABLE trap
        ms_decode = false;
        return (a < 0x4000) ? pacman_rom[a] : pacman_rom[a & 0x3FFF];
    }
    if (a < 0x4000)
        return ms_decode ? mspacman_pacrom[a] : pacman_rom[a];
    if (a >= 0x8000 && a < 0xA000)
        return ms_decode ? mspacman_auxrom[a - 0x8000] : pacman_rom[a & 0x3FFF];
    if (a >= 0xA000)
        return ms_decode ? mspacman_pacrom[a - 0x8000] : pacman_rom[a & 0x3FFF];
    return 0xFF;
}

static uint8_t ms_op(uint16_t a) { return ms_fetch(a); }

static uint8_t ms_rd(uint16_t a)
{
    if ((a < 0x4000) || (a >= 0x8000)) return ms_fetch(a);
    if ((a & 0xF000) == 0x4000) return memory[a - 0x4000];
    if ((a & 0xF000) == 0x5000) {
        if (a == 0x5080) return PACMAN_DIP;
        if (a == 0x5000) return pac_in_5000();
        if (a == 0x5040) return pac_in_5040();
    }
    return 0xFF;
}

static void ms_wr(uint16_t a, uint8_t v)
{
    if (a >= 0x3FF8 && a <= 0x3FFF) { ms_decode = true;  return; }
    if (ms_disable_trap(a))         { ms_decode = false; return; }
    // A15 alto rispecchia la meta' bassa, come sull'hardware Pac-Man
    if (a >= 0xC000) a &= 0x7FFF;
    if ((a & 0xF000) == 0x4000) { memory[a - 0x4000] = v; return; }
    if ((a & 0xFF00) == 0x5000) { pac_io_write(a, v); return; }
}

// ---- porte: la scrittura porta il VETTORE dell'interrupt in modo 2 ----------
static uint8_t pac_inp(uint16_t p)             { (void)p; return 0x00; }
static void    pac_outp(uint16_t p, uint8_t v) { (void)p; irq_ptr = v; }

static const Z80Bus PAC_BUS = { pac_rd, pac_wr, pac_inp, pac_outp, pac_op };
static const Z80Bus MS_BUS  = { ms_rd,  ms_wr,  pac_inp, pac_outp, ms_op  };

// ============================================================ disegno
// ⛔⛔ Come su 1942, Time Pilot, Galaga e MotoRace: la tavola dei colori viene
// dal display **SPI** ed e' BYTE-SWAPPED. Il pannello DSI la vuole nativa.
#define COL(c) ((uint16_t)__builtin_bswap16((uint16_t)(c)))

static inline const uint16_t *pac_tile_rom(uint16_t addr)
{
    return ms_set ? mspacman_tilemap[memory[addr]] : pacman_tilemap[memory[addr]];
}

static inline const unsigned long *pac_sprite_rom(uint8_t flags, uint8_t code)
{
    return ms_set ? mspacman_sprites[flags][code] : pacman_sprites[flags][code];
}

// ---- una tile 8x8 ----------------------------------------------------------
// Trascritta dal sorgente: due bit per pixel, l'indice 0 e' TRASPARENTE.
static void pac_blit_tile(short row, char col)
{
    const uint16_t addr = tileaddr[row][col];
    const uint16_t *tile = pac_tile_rom(addr);
    const uint16_t *colors = pacman_colormap[memory[0x400 + addr] & 63];
    uint16_t *ptr = rt + 8 * col;

    for (char r = 0; r < 8; r++, ptr += (PAC_W - 8)) {
        uint16_t pix = *tile++;
        for (char c = 0; c < 8; c++, pix >>= 2) {
            if (pix & 3) *ptr = COL(colors[pix & 3]);
            ptr++;
        }
    }
}

// ---- uno sprite 16x16 ------------------------------------------------------
// Trascritto dal sorgente, maschera di ritaglio ai bordi compresa.
static void pac_blit_sprite(short row, uint8_t s)
{
    const unsigned long *spr = pac_sprite_rom(sprite[s].flags & 3, sprite[s].code);
    const uint16_t *colors = pacman_colormap[sprite[s].color & 63];

    unsigned long mask = 0xFFFFFFFF;
    if (sprite[s].x < 0)          mask <<= -2 * sprite[s].x;
    if (sprite[s].x > PAC_W - 16) mask >>= (2 * (sprite[s].x - (PAC_W - 16)));

    const short y_offset = sprite[s].y - 8 * row;

    uint8_t lines2draw = 8;
    if (y_offset < -8) lines2draw = 16 + y_offset;

    uint16_t startline = 0;
    if (y_offset > 0) { startline = y_offset; lines2draw = 8 - y_offset; }

    if (y_offset < 0) spr -= y_offset;

    uint16_t *ptr = rt + sprite[s].x + PAC_W * startline;

    for (char r = 0; r < (char)lines2draw; r++, ptr += (PAC_W - 16)) {
        unsigned long pix = *spr++ & mask;
        for (char c = 0; c < 16; c++, pix >>= 2) {
            const uint16_t col = colors[pix & 3];
            if (col) *ptr = COL(col);
            ptr++;
        }
    }
}

// ---- estrazione degli sprite dalla RAM -------------------------------------
static void pac_extract_sprites(void)
{
    active_sprites = 0;
    for (int idx = 0; idx < 8; idx++) {
        const uint8_t *base = memory + 2 * (7 - idx);
        Sprite spr;
        spr.code  = base[0x0FF0] >> 2;
        spr.color = base[0x0FF1] & 63;
        spr.flags = base[0x0FF0] & 3;
        // posizione adattata allo schermo verticale, come nel sorgente
        spr.x = (short)(255 - 16 - base[0x1060]);
        spr.y = (short)(16 + 256 - base[0x1061]);

        if ((spr.code < 64) &&
            (spr.y > -16) && (spr.y < PAC_H) &&
            (spr.x > -16) && (spr.x < PAC_W))
            sprite[active_sprites++] = spr;
    }
}

// ⛔⛔ La barra del volume va nella BANDA NERA del pannello, non dentro il
// gioco. Stessa funzione e stesse misure di Time Pilot, Xevious, 1942 e MotoRace.
static void pac_vol_bar_pannello(void)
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

// ⭐ Qui NON c'e' nessuna trasposizione: `fb` e' gia' il quadro nativo, ed e'
// esattamente il buffer che sul sorgente si chiama `pac_full`.
static void pac_render(void)
{
    pac_extract_sprites();
    memset(fb, 0, (size_t)PAC_W * PAC_H * 2);
    for (short srow = 0; srow < PAC_ROWS; srow++) {
        rt = fb + (size_t)srow * 8 * PAC_W;
        for (char col = 0; col < PAC_COLS; col++) pac_blit_tile(srow, col);
        for (uint8_t s = 0; s < active_sprites; s++)
            if ((sprite[s].y < 8 * (srow + 1)) && ((sprite[s].y + 16) > 8 * srow))
                pac_blit_sprite(srow, s);
    }
}

// ============================================================ audio: WSG Namco
// ⭐ E' il generatore **gia' scritto e collaudato** in `galaga.cpp` su questa
// console: stesso chip Namco a 3 canali, stessa mappa dei registri
// (`soundregs`), stesso codec. Cambia SOLO la tavola d'onda, che e' quella di
// Pac-Man (verificato: `pacman_wavetable.h` e `galaga_wavetable.h` NON sono lo
// stesso file). Manca il canale del campione, che Pac-Man non ha.
//
// ⛔⛔ Il passo dell'accumulatore e' quello per i **32 kHz**, non quello di
// SPINNERINO: li' l'I2S gira a 32 ma il codice e' scritto per 24, e Galaga
// suonava un terzo troppo veloce ([[spinnerino_audio_i2s_32khz]],
// [[feedback_adattare_il_ritmo_non_le_costanti]]). La forma usata qui e' quella
// che l'utente ha confermato «perfetto» su Xevious.
#define AUD_RATE   PCE_SAMPLERATE              // 32000, clock dell'I2S/ES8311
#define AUD_CHUNK  64                          // 2 ms per blocco
#define WSG_STEP   (96000 / AUD_RATE)          // 3
// ⭐ Guadagno: il mix grezzo dei 3 canali picca a 3 x 15 x 7 = 315 su 32767,
//    cioe' inudibile. x32 porta il picco a ~10000 = -10 dBFS, come Galaga e
//    Xevious, che hanno lo stesso chip e lo stesso codec.
#define AUD_GAIN   32

static int16_t *aud_out = nullptr;
static uint32_t wsg_acc[3];
static bool     audio_ok = false;

// Tenuta separata dal task apposta: cosi' l'harness del PC puo' ESTRARLA dal
// file vero e misurare il suono offline, invece di verificarne una copia
// ([[feedback_verify_against_source_not_copy]]).
static void pac_wsg_block(int16_t *out, int frames)
{
    // i registri si rileggono una volta per blocco (2 ms), non per campione
    const signed char *wave[3];
    uint32_t freq[3];
    int vol[3];
    for (int ch = 0; ch < 3; ch++) {
        wave[ch] = pacman_wavetable[soundregs[ch * 5 + 0x05] & 0x07];
        uint32_t f = (ch == 0) ? soundregs[0x10] : 0;   // il nibble basso ce l'ha
        f += (uint32_t)soundregs[ch * 5 + 0x11] << 4;   // solo il canale 0
        f += (uint32_t)soundregs[ch * 5 + 0x12] << 8;
        f += (uint32_t)soundregs[ch * 5 + 0x13] << 12;
        f += (uint32_t)soundregs[ch * 5 + 0x14] << 16;
        freq[ch] = f;
        vol[ch] = soundregs[ch * 5 + 0x15] & 0x0F;
    }

    for (int i = 0; i < frames; i++) {
        int value = 0;
        for (int ch = 0; ch < 3; ch++) {
            if (!vol[ch]) continue;
            value += vol[ch] * wave[ch][(wsg_acc[ch] >> 15) & 0x1F];
        }
        for (int ch = 0; ch < 3; ch++)
            wsg_acc[ch] = (wsg_acc[ch] + freq[ch] * WSG_STEP) & 0xFFFFF;

        int v = value * AUD_GAIN;
        if (v >  32767) v =  32767;
        if (v < -32768) v = -32768;
        out[i * 2] = out[i * 2 + 1] = (int16_t)v;
    }
}

static void pac_audio_task(void *arg)
{
    (void)arg;
    audio_pce_begin();
    for (;;) {
        pac_wsg_block(aud_out, AUD_CHUNK);
        // la write BLOCCA finche' il DMA non ha consumato: e' il nostro orologio
        audio_pce_write(aud_out, AUD_CHUNK);
    }
}

// ============================================================ scala + blit
static void pac_scale(void)
{
#if PAC_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};
        op.in.buffer          = fb;
        op.in.pic_w           = PAC_W; op.in.pic_h   = PAC_H;
        op.in.block_w         = PAC_W; op.in.block_h = PAC_H;
        op.in.block_offset_x  = 0;     op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? PAC_OX : 0;
        op.out.block_offset_y = direct ? PAC_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = PAC_ROT_PPA;
#if PAC_PANNELLO_GIRATO
        // ⚠️ Con 90/270 gli assi si SCAMBIANO ([[ppa_srm_ordine_operazioni]]).
        op.scale_x            = (float)GH / (float)PAC_W;   // 2,625
        op.scale_y            = (float)GW / (float)PAC_H;   // 2,625
#else
        op.scale_x            = (float)GW / (float)PAC_W;
        op.scale_y            = (float)GH / (float)PAC_H;
#endif
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) { ppa_direct = direct; return; }
        ppa_ok = false;
    }
#endif
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)PAC_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)PAC_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)y * ystep) >> 16) * PAC_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void pac_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(PAC_OX, PAC_OY, PAC_OX + GW, PAC_OY + GH, gamebuf);
}

// ============================================================ esecuzione CPU
// Trascritto alla lettera. L'interrupt e' in **modo 2**: il vettore e' il byte
// che il gioco ha scritto sulla porta di uscita, e arriva a fine quadro solo se
// il gioco l'ha abilitato scrivendo a 0x5000.
static void pac_run_frame(void)
{
    for (int i = 0; i < PAC_INST_PER_FRAME; i++) {
        StepZ80(&cpu); StepZ80(&cpu); StepZ80(&cpu); StepZ80(&cpu);
    }
    if (irq_enable) IntZ80(&cpu, irq_ptr);
}

// ============================================================ task
static void pac_task(void *arg)
{
    (void)arg;
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)PAC_W * PAC_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();

    memory = (uint8_t *)heap_caps_calloc(1, PAC_MEM_SIZE, MALLOC_CAP_INTERNAL);
    if (!memory) esp_restart();

    memset(soundregs, 0, sizeof(soundregs));
    memset(wsg_acc, 0, sizeof(wsg_acc));
    irq_enable = 0; irq_ptr = 0;
    ms_decode = true;                    // Ms. Pac-Man parte in modo «rappezzato»

#if PAC_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    z80_bus_set(ms_set ? &MS_BUS : &PAC_BUS);
    ResetZ80(&cpu);
    cpu.IAutoReset = 1;
    cpu.TrapBadOps = 0;

    bt_input_begin();

    // ⛔⛔⛔ L'AUDIO PRIMA DEL FRAMEBUFFER ([[feedback_audio_muto_e_ram_interna]])
    aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (aud_out) {
        // ⚠️ La create si CONTROLLA: senza, il guasto non ha voce e si manifesta
        // altrove ([[feedback_stack_task_prenotato_per_primo]]).
        audio_ok = (xTaskCreatePinnedToCore(pac_audio_task, "pac_audio", 4096,
                                            nullptr, 5, nullptr, 0) == pdPASS);
    }

    fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    if (!fb || !gamebuf) esp_restart();
    memset(fb, 0, fb_sz); memset(gamebuf, 0, gb_sz);

    lcd.clear_fb_black();

    uint32_t fcount = 0;
    int64_t start_held_since = 0;

    for (;;) {
        const int64_t t0 = esp_timer_get_time();

        pac_run_frame();
        pac_render();
        pac_scale();
        pac_flush();
        if (ppa_direct) pac_vol_bar_pannello();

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

// ⚠️ Il set si sceglie QUI e non cambia piu': i due punti d'ingresso non sono
// due giochi diversi, sono lo stesso modulo con un interruttore.
void pacman_start(void)
{
    ms_set = false;
    xTaskCreatePinnedToCore(pac_task, "pacman", 16384, nullptr, 5, nullptr, 1);
}

void mspacman_start(void)
{
    ms_set = true;
    xTaskCreatePinnedToCore(pac_task, "mspacman", 16384, nullptr, 5, nullptr, 1);
}

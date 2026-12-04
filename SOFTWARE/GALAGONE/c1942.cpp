// ============================================================================
// c1942.cpp — 1942 (Capcom 1984) su CABINATONE. Video + input + audio.
//
// ⭐ NON E' UN PORTING NUOVO: e' la **trascrizione** del porting che gira su
// SPINNERINO PLUS (`BACKUP SPINNERINO PLUS/SPINNERINO/machines/1942/1942.cpp`),
// che e' galagino-style. Bus, interrupt, passo delle due CPU, preparazione
// degli sprite e i tre blitter sono copiati **alla lettera**: sono decisioni
// gia' pagate col debug di qualcun altro ([[feedback_porta_non_riprogettare]]).
//
// Hardware (MAME `src/mame/capcom/1942.cpp`):
//   main   Z80 @ 4 MHz, ROM bancata a 0x8000-0xBFFF (3 banchi)
//   sound  Z80 @ 3 MHz + **2x AY-3-8910** @ 1,5 MHz (12 MHz / 8)
//   video  224x288 **VERTICALE** (ROT270): 1 tilemap di fondo 16x16 scrollante,
//          1 piano di caratteri 8x8, 512 sprite 16x16
//
// COSA E' CAMBIATO rispetto a SPINNERINO, e nient'altro. Sono tutti e tre
// adattamenti d'AMBIENTE, che [[feedback_tasto_esiste_ma_non_arriva]] dice di
// riverificare invece che copiare:
//
//   1. **VIDEO.** Su SPINNERINO `prepare_frame()` disegna il quadro nativo
//      224x288 in `_1942_full` e poi `render_row()` lo **traspone** riga per
//      riga, perche' quel display e' orizzontale. ⭐ Qui la trasposizione non
//      serve: `_1942_full` **E'** il framebuffer, e a girarlo ci pensa il PPA
//      (o il monitor). Un ciclo di 64.512 letture sparse per quadro in meno.
//   2. **AUDIO.** SPINNERINO fotografa i registri in `soundregs[]` e li rende
//      con un AY semplificato tarato a orecchio (`AY_INC`). Qui si usa
//      l'AY-3-8910 vero gia' scritto per Mazinger Z, alimentato dalle stesse
//      scritture e col **clock giusto (1,5 MHz)**: l'intonazione viene per
//      costruzione invece che per taratura.
//   3. **INPUT.** `bt_get_buttons()` al posto di `input->buttons_get()`.
//
// ⭐ Le ROM restano in FLASH (PROGMEM) come su SPINNERINO: sono **185 KB** in
// tutto su 13 MB di partizione. Nessun file sulla SD, nessun convertitore, e
// gli header sono quelli gia' verificati dal porting che gira.
// ============================================================================
// ⚡⚡ L'IDE compila TUTTO a -Os. Qui dentro c'e' il bus di DUE Z80 e tre
// blitter per pixel: e' esattamente il caso in cui il pragma conta
// ([[m68k_ottimizzazioni_cabinatone]] punto 2 — e su Dogyuun/Batsugun il solo
// pragma valeva quasi tutta la differenza fra 50 e 60 fps).
#pragma GCC optimize("O2")

#include <Arduino.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_cache.h"
#if __has_include("driver/ppa.h")
  #include "driver/ppa.h"
  #define C19_HAS_PPA 1
#else
  #define C19_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "font8x8.h"
#include "audio_pce.h"
#include "c1942.h"

extern "C" {
#include "cpus/z80/Z80.h"
}
#include "z80_bus.h"

// le ROM e le tabelle grafiche, gia' convertite dal porting SPINNERINO
#include "machines/1942/1942_rom1.h"
#include "machines/1942/1942_rom2.h"
#include "machines/1942/1942_rom1_b0.h"
#include "machines/1942/1942_rom1_b1.h"
#include "machines/1942/1942_rom1_b2.h"
#include "machines/1942/1942_dipswitches.h"
#include "machines/1942/1942_character_cmap.h"
#include "machines/1942/1942_spritemap.h"
#include "machines/1942/1942_tilemap.h"
#include "machines/1942/1942_charmap.h"
#include "machines/1942/1942_sprite_cmap.h"
#include "machines/1942/1942_tile_cmap.h"
#include "machines/1942/tileaddr.h"

extern jd9165_lcd lcd;

// bit gamepad (come chooser.cpp / input_bt.cpp)
#define B_LEFT  0x01
#define B_RIGHT 0x02
#define B_UP    0x04
#define B_DOWN  0x08
#define B_FIRE  0x10
#define B_START 0x20
#define B_COIN  0x40
#define B_EXTRA 0x80             // 2o pulsante: il "loop" (giro della morte)

// ---------------------------------------------------------------- geometria
#define C19_W 224                // il quadro nativo, VERTICALE
#define C19_H 288
// ============================================================================
// ⭐⭐ GEOMETRIA IDENTICA A XEVIOUS, e non e' una copia a occhi chiusi: 1942 ha
// **esattamente la stessa risoluzione nativa** (224x288) e come Xevious il suo
// framebuffer e' **gia' verticale**. Sono le due cose da cui dipende la
// costante di rotazione ([[feedback_costante_del_primo_caso]]), quindi qui
// trasferisce davvero — a differenza di Raiden/Batsugun, il cui fb e'
// orizzontale e che infatti vogliono 0.
//
//   C19_PANNELLO_GIRATO 0 — monitor dritto: il fb e' gia' verticale, il PPA non
//       ruota niente e si scala 2x esatti -> 448x576.
//   C19_PANNELLO_GIRATO 1 — monitor girato di 90 gradi ANTIORARI: nel
//       framebuffer il quadro sta CORICATO, 756x588, che il giocatore vede
//       **588x756**. Scala 2,625 = 42/16 su tutti e due gli assi (passo del PPA
//       esatto, nessuna deformazione), lato corto riempito al 98%.
// ============================================================================
#define C19_PANNELLO_GIRATO 1

#if C19_PANNELLO_GIRATO
  #define C19_ROT_PPA PPA_SRM_ROTATION_ANGLE_270
  #define GW    756                     // 288 x 2,625  (asse Y del gioco)
  #define GH    588                     // 224 x 2,625  (asse X del gioco)
#else
  #define C19_ROT_PPA PPA_SRM_ROTATION_ANGLE_0   // il fb e' gia' verticale
  #define GW    448                     // 224 x 2
  #define GH    576                     // 288 x 2
#endif
#define C19_OX ((LCD_H_RES - GW) / 2)
#define C19_OY ((LCD_V_RES - GH) / 2)

// PACING: 60 Hz, come il ciclo di SPINNERINO.
#define FRAME_US 16667

// INST_PER_FRAME di machineBase.h: 300000/60/4 = 1250. Il ciclo di run_frame lo
// divide ancora per 3 ed e' scritto cosi' nel sorgente: si trascrive com'e'.
#define INST_PER_FRAME (300000 / 60 / 4)

// ------------------------------------------------------------------- memoria
// Mappa della RAM come la usa il porting SPINNERINO (un solo blocco):
//   0000-0fff  4k RAM del main       1000-17ff  2k fgvram
//   1800-1fff  2k RAM dell'audio     2000-23ff  1k bgvram
//   2400-247f  128 byte spriteram
#define MEM_SIZE 0x2500

static uint8_t  *memory  = nullptr;      // 9,25 KB — INTERNA, e' caldissima
static uint16_t *fb      = nullptr;      // 224x288 = 126 KB
static uint16_t *gamebuf = nullptr;
static size_t    fb_sz = 0, gb_sz = 0;
static void     *panel_fb = nullptr;
#if C19_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
static bool ppa_ok = false;
#endif
static bool ppa_direct = false;

// ---------------------------------------------------------- stato della scheda
static Z80      cpu[2];
static int      current_cpu = 0;
static uint8_t  c19_bank = 0;
static uint8_t  c19_palette = 0;
static uint16_t c19_scroll = 0;
static volatile uint8_t c19_sound_latch = 0;
static uint8_t  c19_ay_addr[2] = { 0, 0 };
static char     sub_cpu_reset = 1;

struct Sprite { uint16_t code; uint8_t color, flags; short x, y; };
static Sprite sprite[128];
static int    active_sprites = 0;

static uint16_t *rt = nullptr;           // riga corrente dentro fb

// ============================================================ bus Z80
// Trascritto alla lettera da rdZ80/wrZ80/opZ80 del sorgente SPINNERINO.
// ⚠️ Il core Z80 non dice QUALE CPU sta chiedendo: si usa `current_cpu`, che il
// ciclo aggiorna prima di ogni gruppo di StepZ80 (l'idiom che z80_bus.h
// chiama «di 1942/arkanoid2»).
static uint8_t c19_op(uint16_t a)
{
    return (current_cpu == 0) ? _1942_rom_cpu1[a] : _1942_rom_cpu2[a];
}

static uint8_t c19_rd(uint16_t a)
{
    if (current_cpu == 0) {
        if (a < 32768) return _1942_rom_cpu1[a];

        if ((a & 0xc000) == 0x8000) {          // ROM bancata
            if (c19_bank == 0)                      return _1942_rom_cpu1_b0[a - 0x8000];
            else if ((c19_bank == 1) && (a < 0xb000)) return _1942_rom_cpu1_b1[a - 0x8000];
            else if (c19_bank == 2)                 return _1942_rom_cpu1_b2[a - 0x8000];
        }
        if ((a & 0xf000) == 0xe000) return memory[a - 0xe000];              // 4k RAM
        if ((a & 0xff80) == 0xcc00) return memory[a - 0xcc00 + 0x2400];     // spriteram
        if ((a & 0xf800) == 0xd000) return memory[a - 0xd000 + 0x1000];     // fgvram
        if ((a & 0xfc00) == 0xd800) return memory[a - 0xd800 + 0x2000];     // bgvram

        // COIN1,COIN2,X,SERVICE1,X,START2,START1 — attivi BASSI
        if (a == 0xc000) {
            const uint8_t k = bt_get_buttons();
            static uint8_t last_coin = 0;
            uint8_t r = 0xff;
            if ((k & B_COIN) && !last_coin) r &= ~0x80;
            if (k & B_START) r &= ~0x01;
            last_coin = k & B_COIN;
            return r;
        }
        // P1: X,X,B2,B1,U,D,L,R
        if (a == 0xc001) {
            const uint8_t k = bt_get_buttons();
            uint8_t r = 0xff;
            if (k & B_RIGHT) r &= ~0x01;
            if (k & B_LEFT)  r &= ~0x02;
            if (k & B_DOWN)  r &= ~0x04;
            if (k & B_UP)    r &= ~0x08;
            if (k & B_FIRE)  r &= ~0x10;
            if (k & B_EXTRA) r &= ~0x20;     // B2 = il "loop"
            return r;
        }
        if (a == 0xc002) return 0xff;                        // P2
        if (a == 0xc003) return (uint8_t)~_1942_DIP_A;
        if (a == 0xc004) return (uint8_t)~_1942_DIP_B;
    } else {
        if (a < 16384) return _1942_rom_cpu2[a];
        if ((a & 0xf800) == 0x4000) return memory[a - 0x4000 + 0x1800];   // 2k RAM audio
        if (a == 0x6000) return c19_sound_latch;
    }
    return 0xff;
}

// ⭐ Le scritture agli AY non finiscono piu' in `soundregs[]` come su
// SPINNERINO: vanno dritte al chip vero (vedi la sezione audio).
static void ay_write_reg(int chip, uint8_t reg, uint8_t val);

static void c19_wr(uint16_t a, uint8_t v)
{
    if (current_cpu == 0) {
        if ((a & 0xf000) == 0xe000) { memory[a - 0xe000] = v; return; }
        if ((a & 0xff80) == 0xcc00) { memory[a - 0xcc00 + 0x2400] = v; return; }
        if ((a & 0xf800) == 0xd000) { memory[a - 0xd000 + 0x1000] = v; return; }
        if ((a & 0xfc00) == 0xd800) { memory[a - 0xd800 + 0x2000] = v; return; }

        if ((a & 0xfff0) == 0xc800) {
            if (a == 0xc800) { c19_sound_latch = v; return; }
            if (a == 0xc802) { c19_scroll = v | (c19_scroll & 0xff00); return; }
            if (a == 0xc803) { c19_scroll = (v << 8) | (c19_scroll & 0xff); return; }
            if (a == 0xc804) {
                // bit 7 flip schermo · bit 4 reset della CPU sonora · bit 0 gettoni
                sub_cpu_reset = v & 0x10;
                if (sub_cpu_reset) { current_cpu = 1; ResetZ80(&cpu[1]); }
                return;
            }
            if (a == 0xc805) { c19_palette = v; return; }
            if (a == 0xc806) { c19_bank = v; return; }
        }
    } else {
        if ((a & 0xf800) == 0x4000) { memory[a - 0x4000 + 0x1800] = v; return; }
        if ((a & 0x8000) == 0x8000) {                 // i due AY
            const int ay = (a & 0x4000) != 0;
            if (a & 1) ay_write_reg(ay, c19_ay_addr[ay], v);
            else       c19_ay_addr[ay] = v & 15;
            return;
        }
    }
}

static uint8_t c19_in(uint16_t p)          { (void)p; return 0xff; }
static void    c19_out(uint16_t p, uint8_t v) { (void)p; (void)v; }

static const Z80Bus C19_BUS = { c19_rd, c19_wr, c19_in, c19_out, c19_op };

// ============================================================ disegno
// ⭐⭐ LE TABELLE DI COLORE SONO **BYTE-SWAPPED**, e questa e' la trappola
// d'ambiente che il porting SPINNERINO si porta dietro: quel progetto pilota un
// display **SPI** (ST7789), che vuole l'RGB565 con i byte scambiati, e i
// `_1942_colormap_*` sono gia' in quel formato (0xc002, 0x604b...). Il pannello
// **DSI** del CABINATONE vuole invece il formato NATIVO.
// ⛔ Senza lo scambio il titolo sembra quasi giusto — il bianco 0xFFFF e il nero
// 0x0000 sono simmetrici — ma in partita lo sfondo diventa un retino VERDE e
// ROSSO. L'ha preso l'harness al primo giro, prima di qualunque flash.
// 👉 E' esattamente cio' che dice [[feedback_tasto_esiste_ma_non_arriva]]: si
// trascrive alla lettera l'EMULAZIONE, ma **video, audio e input sono ambiente**
// e vanno riverificati, non copiati.
#define COL(c) ((uint16_t)__builtin_bswap16((uint16_t)(c)))

static void lsl64(unsigned long *mask, int pix)
{
    if (pix >= 32) { mask[1] = mask[0] << (pix - 32); mask[0] = 0; }
    else if (pix)  { mask[1] = (mask[1] << pix) | (mask[0] >> (32 - pix)); mask[0] <<= pix; }
}

static void lsr64(unsigned long *mask, int pix)
{
    if (pix >= 32) { mask[0] = mask[1] >> (pix - 32); mask[1] = 0; }
    else if (pix)  { mask[0] = (mask[0] >> pix) | (mask[1] << (32 - pix)); mask[1] >>= pix; }
}

// Tilemap di fondo, 16x16, scrollante. Trascritta alla lettera.
static void blit_bgtile_row(short row)
{
    row += 32 - 2;              // le prime due righe non si usano

    const int line = (-8 * row + c19_scroll) & 511;
    const char yoffset = (16 - line) & 15;
    const int lines2draw = (yoffset > 8) ? (16 - yoffset) : 8;
    uint16_t addr = 0x2000 + 32 * (((line - 1) & 511) / 16) + 1;

    for (char col = 0; col < 14; col++) {
        uint16_t *ptr = rt + 16 * col;

        uint8_t attr = memory[addr + col + 16];
        const uint16_t *colors = _1942_colormap_tiles[c19_palette][attr & 31];
        uint16_t chr = memory[addr + col] + ((attr & 0x80) << 1);
        const unsigned long *tile = _1942_tilemap[(attr >> 5) & 3][chr] + 2 * yoffset;

        char r;
        for (r = 0; r < lines2draw; r++, ptr += (C19_W - 16)) {
            unsigned long pix = *tile++;
            for (char c = 0; c < 8; c++, pix >>= 4) *ptr++ = COL(colors[pix & 7]);
            pix = *tile++;
            for (char c = 0; c < 8; c++, pix >>= 4) *ptr++ = COL(colors[pix & 7]);
        }

        if (r != 8) {                       // il resto viene dalla riga dopo
            const uint16_t next_addr = 0x2000 + 32 * (((line - 17) & 511) / 16) + 1;
            attr = memory[next_addr + col + 16];
            colors = _1942_colormap_tiles[c19_palette][attr & 31];
            chr = memory[next_addr + col] + ((attr & 0x80) << 1);
            tile = _1942_tilemap[(attr >> 5) & 3][chr];

            for (; r < 8; r++, ptr += (C19_W - 16)) {
                unsigned long pix = *tile++;
                for (char c = 0; c < 8; c++, pix >>= 4) *ptr++ = COL(colors[pix & 7]);
                pix = *tile++;
                for (char c = 0; c < 8; c++, pix >>= 4) *ptr++ = COL(colors[pix & 7]);
            }
        }
    }
}

// Piano dei caratteri 8x8. `tileaddr` e' la tabella dello schermo RUOTATO.
static void blit_tile(short row, char col)
{
    const uint16_t addr = tileaddr[35 - row][27 - col];
    uint16_t chr = memory[0x1000 + addr];
    if (chr == 0x30) return;                     // spazio vuoto

    const uint8_t attr = memory[0x1400 + addr];
    if (attr & 0x80) chr += 256;

    const uint16_t *tile = _1942_charmap[chr];
    const uint16_t *colors = _1942_colormap_chars[attr & 63];
    uint16_t *ptr = rt + 8 * col;

    for (char r = 0; r < 8; r++, ptr += (C19_W - 8)) {
        uint16_t pix = *tile++;
        for (char c = 0; c < 8; c++, pix >>= 2) {
            if (pix & 3) *ptr = COL(colors[pix & 3]);
            ptr++;
        }
    }
}

static void blit_sprite(short row, uint8_t s)
{
    const unsigned long *spr = _1942_sprites[sprite[s].code + 256 * (sprite[s].flags & 1)];
    const uint16_t *colors = _1942_colormap_sprites[4 * (sprite[s].color & 15)];

    unsigned long mask[2] = { 0xffffffff, 0xffffffff };
    if (sprite[s].x < 0)             lsl64(mask, -sprite[s].x);
    if (sprite[s].x > C19_W - 16)    lsr64(mask,  sprite[s].x - (C19_W - 16));

    if (sprite[s].flags & 0x80) {                 // solo meta' schermo sinistra
        if (sprite[s].x >= 113)      return;
        if (sprite[s].x > 113 - 16)  lsr64(mask, sprite[s].x - (113 - 16));
    }
    if (sprite[s].flags & 0x40) {                 // solo meta' schermo destra
        if (sprite[s].x <= 113 - 16) return;
        if (sprite[s].x < 113)       lsl64(mask, 113 - sprite[s].x);
    }
    mask[0] = ~mask[0]; mask[1] = ~mask[1];

    const short y_offset = sprite[s].y - 8 * row;
    uint8_t lines2draw = 8;
    if (y_offset < -8) lines2draw = 16 + y_offset;
    uint16_t startline = 0;
    if (y_offset > 0) { startline = y_offset; lines2draw = 8 - y_offset; }
    if (y_offset < 0) spr -= 2 * y_offset;

    uint16_t *ptr = rt + sprite[s].x + C19_W * startline;

    for (char r = 0; r < lines2draw; r++, ptr += (C19_W - 16)) {
        unsigned long pix = *spr++ | mask[0];
        for (char c = 0; c < 8; c++, pix >>= 4) {
            if ((pix & 15) != 15) *ptr = COL(colors[pix & 15]);
            ptr++;
        }
        pix = *spr++ | mask[1];
        for (char c = 0; c < 8; c++, pix >>= 4) {
            if ((pix & 15) != 15) *ptr = COL(colors[pix & 15]);
            ptr++;
        }
    }
}

// ⛔⛔ LA BARRA DEL VOLUME VA NELLA BANDA NERA DEL PANNELLO, non dentro il
// gioco. E' **la stessa funzione di Xevious**, con le stesse misure assolute
// (margine 16, spessore 24, lunghezza 525): su un gioco verticale «in alto sul
// display» non e' «in alto nel framebuffer», e questi giochi devono avere la
// barra tutti nello stesso posto ([[feedback_porta_non_riprogettare]], il
// referto «non hai messo la barra verde del volume uguale a RAIDEN»).
// Si ridisegna solo quando cambia qualcosa: la banda non la tocca nessun altro.
static void c19_vol_bar_pannello(void)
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

// Un quadro intero. Trascritto da prepare_frame() del sorgente SPINNERINO;
// ⭐ l'unica differenza e' che si disegna DIRETTAMENTE in `fb` invece che in un
// buffer d'appoggio da trasporre dopo.
static void c19_render(void)
{
    active_sprites = 0;
    for (int idx = 0; idx < 32 && active_sprites < 124; idx++) {
        Sprite spr;
        const uint8_t *b = memory + 0x2400 + 4 * (31 - idx);
        if (!(b[3] && b[2])) continue;

        // ⚠️ 1942 ha 512 sprite, a differenza di tutte le altre schede galagino
        spr.code  = (b[0] & 0x7f) + 4 * (b[1] & 0x20);
        spr.color = b[1] & 0x0f;
        spr.x = b[2] - 16;
        spr.y = 256 - (b[3] - 0x10 * (b[1] & 0x10));
        spr.flags = (b[0] & 0x80) >> 7;             // 9o bit del codice
        if ((idx >= 8) && (idx < 16)) spr.flags |= 0x80;   // solo meta' sinistra
        if ((idx >= 0) && (idx < 8))  spr.flags |= 0x40;   // solo meta' destra

        if ((spr.y > -16) && (spr.y < C19_H) && (spr.x > -16) && (spr.x < C19_W)) {
            sprite[active_sprites++] = spr;
            if (b[1] & 0xc0) {                      // sprite doppi e quadrupli
                spr.x += 16; spr.code += 1;
                if (spr.x < C19_W) {
                    sprite[active_sprites++] = spr;
                    if (b[1] & 0x80) {
                        spr.x += 16; spr.code += 1;
                        if (spr.x < C19_W) {
                            sprite[active_sprites++] = spr;
                            spr.x += 16; spr.code += 1;
                            if (spr.x < C19_W) sprite[active_sprites++] = spr;
                        }
                    }
                }
            }
        }
    }

    // le righe 0-1 e 34-35 restano nere: sono i bordi
    memset(fb, 0, (size_t)C19_W * C19_H * 2);
    for (short srow = 2; srow < 34; srow++) {
        rt = fb + (size_t)srow * 8 * C19_W;
        blit_bgtile_row(srow);
        for (uint8_t s = 0; s < active_sprites; s++)
            if ((sprite[s].y < 8 * (srow + 1)) && ((sprite[s].y + 16) > 8 * srow))
                blit_sprite(srow, s);
        for (char col = 0; col < 28; col++)
            blit_tile(srow, col);
    }
}

// ============================================================ audio: 2x AY-3-8910
// ⭐ NON e' l'AY semplificato di SPINNERINO (che fotografa `soundregs[]` e usa
// una costante `AY_INC` tarata a orecchio): e' l'AY-3-8910 vero gia' scritto per
// Mazinger Z, alimentato dalle stesse identiche scritture del gioco. Col clock
// giusto — **1,5 MHz, cioe' 12 MHz / 8** (MAME `1942.cpp`) — l'intonazione viene
// per costruzione. I due chip si sommano, come sulla scheda.
#define AUD_RATE   PCE_SAMPLERATE        // 32000, clock dell'I2S/ES8311
#define AY_CLOCK   1500000               // 12 MHz / 8
#define SND_Z80_HZ 3000000               // Z80 sonoro a 3 MHz
#define AUD_CHUNK  64
// guadagno: 6 canali sommati, ognuno fino a ~8000. 1/3 tiene il picco teorico
// a 16.000 su 32.767, cioe' 6 dB di margine.
#define AY_GAIN_NUM 1
#define AY_GAIN_DEN 3

struct AY {
    uint8_t  reg[16];
    float    phase[3], noise_ph, env_ph;
    uint32_t lfsr;
    uint8_t  noise_bit;
    int      env_pos, env_dir;
    bool     env_stop;
    float    clock;
};
static AY ay[2];
static bool audio_ok = false;
static int32_t *ay_buf = nullptr;
static int16_t *aud_out = nullptr;

static void ay_reset_chip(AY &A)
{
    memset(A.reg, 0, sizeof(A.reg));
    A.lfsr = 1; A.noise_bit = 0;
    A.phase[0] = A.phase[1] = A.phase[2] = 0.0f;
    A.noise_ph = A.env_ph = 0.0f;
    A.env_pos = 15; A.env_dir = -1; A.env_stop = false;
    A.clock = (float)AY_CLOCK;
}

static void ay_write_reg(int chip, uint8_t reg, uint8_t val)
{
    if (chip < 0 || chip > 1 || reg > 15) return;
    AY &A = ay[chip];
    A.reg[reg] = val;
    if (reg == 13) {                       // riscrivere la forma riavvia l'inviluppo
        A.env_ph = 0; A.env_stop = false;
        A.env_dir = (val & 0x04) ? +1 : -1;
        A.env_pos = (val & 0x04) ? 0 : 15;
    }
}

// somma n campioni del chip dentro dst (che il chiamante ha gia' azzerato)
static void ay_render_add(AY &A, int32_t *dst, int n)
{
    const float step = A.clock / 8.0f / (float)AUD_RATE;   // tono: clock/16, /2 per il toggle
    const float nstep = A.clock / 16.0f / (float)AUD_RATE;
    const float estep = A.clock / 256.0f / (float)AUD_RATE;

    for (int i = 0; i < n; i++) {
        // rumore: LFSR a 17 bit
        A.noise_ph += nstep;
        const int nper = (A.reg[6] & 0x1f) ? (A.reg[6] & 0x1f) : 1;
        while (A.noise_ph >= (float)nper) {
            A.noise_ph -= (float)nper;
            A.lfsr = (A.lfsr >> 1) ^ ((A.lfsr & 1) ? 0x14000 : 0);
            A.noise_bit = A.lfsr & 1;
        }
        // inviluppo
        const int eper = (A.reg[11] | (A.reg[12] << 8)) ? (A.reg[11] | (A.reg[12] << 8)) : 1;
        A.env_ph += estep;
        while (A.env_ph >= (float)eper) {
            A.env_ph -= (float)eper;
            if (!A.env_stop) {
                A.env_pos += A.env_dir;
                if (A.env_pos < 0 || A.env_pos > 15) {
                    const uint8_t sh = A.reg[13] & 0x0f;
                    if (!(sh & 0x08)) { A.env_pos = 0; A.env_stop = true; }        // one-shot
                    else if (sh & 0x01) { A.env_pos = (sh & 0x02) ? ((A.env_dir > 0) ? 15 : 0)
                                                                 : ((A.env_dir > 0) ? 0 : 15);
                                          A.env_stop = true; }                      // hold
                    else if (sh & 0x02) { A.env_dir = -A.env_dir;
                                          A.env_pos += A.env_dir; }                 // alternate
                    else A.env_pos = (A.env_dir > 0) ? 0 : 15;                       // ripeti
                }
            }
        }

        int32_t out = 0;
        for (int c = 0; c < 3; c++) {
            const int per = A.reg[2 * c] | ((A.reg[2 * c + 1] & 0x0f) << 8);
            const int p = per ? per : 1;
            A.phase[c] += step;
            while (A.phase[c] >= (float)p) A.phase[c] -= (float)p;
            const int tone = (A.phase[c] < (float)p * 0.5f) ? 1 : 0;

            const bool t_on = !((A.reg[7] >> c) & 1);
            const bool n_on = !((A.reg[7] >> (c + 3)) & 1);
            const int lvl = (A.reg[8 + c] & 0x10) ? A.env_pos : (A.reg[8 + c] & 0x0f);
            if (!lvl) continue;
            const int on = (t_on ? tone : 1) & (n_on ? A.noise_bit : 1);
            if (on) out += lvl * 546;      // 15 * 546 = 8190 di fondo scala
        }
        dst[i] += out;
    }
}

static void c19_audio_init(void)
{
    ay_buf  = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_INTERNAL);
    aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!ay_buf || !aud_out) return;
    ay_reset_chip(ay[0]); ay_reset_chip(ay[1]);
    audio_pce_begin();
    audio_ok = true;
}

// ⭐ Un blocco a parte, come su Batsugun: e' il pezzo che l'harness offline
// chiama direttamente per produrre il WAV, cosi' cio' che si ascolta sul PC e'
// lo STESSO codice che gira sul device.
static void c19_audio_block(void)
{
    memset(ay_buf, 0, AUD_CHUNK * sizeof(int32_t));
    ay_render_add(ay[0], ay_buf, AUD_CHUNK);
    ay_render_add(ay[1], ay_buf, AUD_CHUNK);
    for (int i = 0; i < AUD_CHUNK; i++) {
        int v = ay_buf[i] * AY_GAIN_NUM / AY_GAIN_DEN;
        if (v >  32767) v =  32767;
        if (v < -32768) v = -32768;
        aud_out[i * 2] = aud_out[i * 2 + 1] = (int16_t)v;   // gli AY sono MONO
    }
    audio_pce_write(aud_out, AUD_CHUNK);
}

// Task audio sul CORE 0. ⚠️ Qui la CPU sonora **non** gira nel task audio: la fa
// girare `c19_run_frame()` insieme alla principale, esattamente come nel
// sorgente SPINNERINO (le due Z80 sono interallacciate a mano). Il task audio
// rende soltanto i due AY dai registri che quella CPU ha gia' scritto.
static void c19_audio_task(void *arg)
{
    (void)arg;
    for (;;) c19_audio_block();
}

// ============================================================ scala + blit
static void c19_scale(void)
{
#if C19_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};
        op.in.buffer          = fb;
        op.in.pic_w           = C19_W; op.in.pic_h   = C19_H;
        op.in.block_w         = C19_W; op.in.block_h = C19_H;
        op.in.block_offset_x  = 0;     op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? C19_OX : 0;
        op.out.block_offset_y = direct ? C19_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = C19_ROT_PPA;
        // ⚠️ le scale sono nel verso del GIOCO, l'uscita in quello del PANNELLO:
        // con 90/270 gli assi si incrociano ([[ppa_srm_ordine_operazioni]]).
#if C19_PANNELLO_GIRATO
        op.scale_x            = (float)GH / (float)C19_W;   // 2,625
        op.scale_y            = (float)GW / (float)C19_H;   // 2,625
#else
        op.scale_x            = (float)GW / (float)C19_W;   // 2
        op.scale_y            = (float)GH / (float)C19_H;   // 2
#endif
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) { ppa_direct = direct; return; }
        ppa_ok = false;
    }
#endif
    // ripiego software (solo modo NON girato: li' il fb e' gia' nel verso giusto)
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)C19_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)C19_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)y * ystep) >> 16) * C19_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void c19_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(C19_OX, C19_OY, C19_OX + GW, C19_OY + GH, gamebuf);
}

// ============================================================ esecuzione CPU
// Trascritto alla lettera da run_frame() del sorgente SPINNERINO: quattro fette,
// due interrupt al main (RST con vettore alternato) e uno alla CPU sonora per
// fetta. ⚠️ Il rapporto 4:3 fra i passi delle due Z80 e' quello del sorgente e
// non e' un caso: rispecchia i due clock (4 MHz e 3 MHz).
static void c19_run_frame(void)
{
    current_cpu = 0;

    for (char f = 0; f < 4; f++) {
        for (int i = 0; i < INST_PER_FRAME / 3; i++) {
            current_cpu = 0;
            StepZ80(&cpu[0]); StepZ80(&cpu[0]); StepZ80(&cpu[0]); StepZ80(&cpu[0]);
            if (!sub_cpu_reset) {
                current_cpu = 1;
                StepZ80(&cpu[1]); StepZ80(&cpu[1]); StepZ80(&cpu[1]);
            }
        }
        // il main prende due interrupt per quadro, con vettore alternato
        if (f & 1) {
            current_cpu = 0;
            IntZ80(&cpu[0], 0xc7 | ((f & 2) ? (1 << 3) : (2 << 3)));
        }
        // la CPU sonora quattro: aggiorna i registri degli AY una volta per IRQ
        if (!sub_cpu_reset) {
            current_cpu = 1;
            IntZ80(&cpu[1], INT_RST38);
        }
    }
}

// ============================================================ task
static void c19_task(void *arg)
{
    (void)arg;
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)C19_W * C19_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();

    // ⭐ Niente "LOADING...SD": le ROM sono in flash, non c'e' niente da leggere.
    memory = (uint8_t *)heap_caps_calloc(1, MEM_SIZE, MALLOC_CAP_INTERNAL);
    if (!memory) memory = (uint8_t *)heap_caps_calloc(1, MEM_SIZE, MALLOC_CAP_SPIRAM);
    if (!memory) esp_restart();

    c19_bank = 0; c19_palette = 0; c19_scroll = 0;
    c19_sound_latch = 0; sub_cpu_reset = 1;
    c19_ay_addr[0] = c19_ay_addr[1] = 0;

#if C19_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    z80_bus_set(&C19_BUS);
    for (int i = 0; i < 2; i++) {
        current_cpu = i;
        ResetZ80(&cpu[i]);
        cpu[i].IAutoReset = 1;
        cpu[i].TrapBadOps = 0;
    }
    current_cpu = 0;

    bt_input_begin();

    // ⛔⛔⛔ L'AUDIO SI SERVE PRIMA DEL FRAMEBUFFER: i buffer DMA dell'I2S non
    // hanno un ripiego in PSRAM, il framebuffer si'
    // ([[feedback_audio_muto_e_ram_interna]]).
    c19_audio_init();
    if (audio_ok) {
        // esito CONTROLLATO ([[feedback_stack_task_prenotato_per_primo]])
        if (xTaskCreatePinnedToCore(c19_audio_task, "c19_audio", 4096,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            audio_ok = false;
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

        c19_run_frame();
        c19_render();
        c19_scale();
        c19_flush();
        if (ppa_direct) c19_vol_bar_pannello();

        fcount++;

        // USCITA: START TENUTO 3 SECONDI (START e' un pulsante del gioco)
        if (bt_get_buttons() & B_START) {
            if (!start_held_since) start_held_since = esp_timer_get_time();
            else if (esp_timer_get_time() - start_held_since >= 3000000) break;
        } else start_held_since = 0;

        const int64_t due = t0 + FRAME_US;
        int64_t left = due - esp_timer_get_time();
        if (left > 2000) vTaskDelay(pdMS_TO_TICKS((left - 1000) / 1000));
        while (esp_timer_get_time() < due) { }
        if ((fcount & 63) == 0) vTaskDelay(1);      // respiro per il watchdog
    }

    lcd.clear_fb_black();
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

void c1942_start(void)
{
    xTaskCreatePinnedToCore(c19_task, "1942", 16384, nullptr, 5, nullptr, 1);
}

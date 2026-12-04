// ============================================================================
// bombjack.cpp — BOMB JACK (Tehkan, 1984) sul CABINATONE. Video + input + audio.
//
// ⭐⭐ NON E' UN PORTING NUOVO: e' la **trascrizione** di quello che gira su
// SPINNERINO PLUS (`BACKUP SPINNERINO PLUS\SPINNERINO\machines\bombjack\`), che
// a sua volta viene da FULL33 ([[feedback_porta_non_riprogettare]]).
//
// ⭐ Come per Pac-Man, il video e' venuto quasi gratis: su SPINNERINO
// `prepare_frame()` disegna gia' il quadro **NATIVO 224x288** in un buffer PSRAM
// (`bj_full`) coi blitter originali, e `render_row()` si limita a TRASPORLO nel
// pannello, che li' e' orizzontale. Qui il quadro e' verticale: `fb` **E'** quel
// buffer, la trasposizione sparisce e i blitter si prendono tali e quali.
//
// ⛔ Le differenze rispetto al sorgente sono SOLO quelle che l'hardware impone,
//    e sono TRE, tutte dichiarate:
//    1) ⛔⛔ **COLORI**: qui la tavolozza NON e' una tabella, la costruisce il
//       gioco scrivendo a 0x9C00-0x9CFF. Il sorgente, in fondo al calcolo, fa
//       `(c >> 8) | (c << 8)` — cioe' scambia i byte per il display **SPI**
//       dello SPINNERINO. Sul pannello DSI quella riga si **toglie**: e' la
//       stessa trappola di 1942/Time Pilot/Galaga/MotoRace/Pac-Man, ma stavolta
//       sta nel CODICE e non in un header, quindi un `grep` sui dati non
//       l'avrebbe trovata ([[feedback_costante_del_primo_caso]]);
//    2) **AUDIO**: al posto della stima di SPINNERINO si usano **tre AY-3-8910
//       veri** (quelli di Time Pilot/MotoRace), col clock della scheda:
//       12 MHz / 8 = **1.500.000 Hz** (MAME `src/mame/tecmo/bombjack.cpp`,
//       `psg_type(config, m_ay8910[i], CLOCK_X2 / 8)`);
//    3) INPUT: `bt_get_buttons()` al posto di `input->buttons_get()`.
//
// L'hardware (MAME `src/mame/tecmo/bombjack.cpp`):
//   main   Z80 @ 4 MHz      ROM 48 KB (0x0000-0x7FFF + 0xC000-0xDFFF)
//   audio  Z80 @ 12/4 = 3 MHz, ROM 16 KB  ->  rapporto **3 passi ogni 4** del
//          main, che e' esattamente quello che fa il ciclo qui sotto
//   suono  **3x AY-3-8910** @ 12/8 = 1,5 MHz
//   video  224x288 verticale (ROT90): uno sfondo scelto fra 8 immagini + un
//          piano di caratteri + 32 sprite (16x16 e 32x32)
//   ⚠️ L'input e' **ATTIVO ALTO**, al contrario di quasi tutti gli altri.
//
// ⭐ ROM in FLASH: **niente sulla SD**, nemmeno il logo del menu.
// ============================================================================
// ⚡⚡ L'IDE compila a -Os e qui dentro c'e' il bus di DUE Z80 piu' tre blitter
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
  #define BJ_HAS_PPA 1
#else
  #define BJ_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "audio_pce.h"
#include "bombjack.h"

extern "C" {
#include "cpus/z80/Z80.h"
}
#include "z80_bus.h"

#include "machines/bombjack/bombjack_rom1.h"        // bombjack_rom_cpu1[65536]
#include "machines/bombjack/bombjack_rom2.h"        // bombjack_rom_cpu2[16384]
#include "machines/bombjack/bombjack_dipswitches.h"
#include "machines/bombjack/bombjack_bg_maps.h"     // [8192]
#include "machines/bombjack/bombjack_bg_tiles.h"    // [256][32]
#include "machines/bombjack/bombjack_fg_tiles.h"    // [512][8]
#include "machines/bombjack/bombjack_sprites.h"     // 16x16[256][32], 32x32[64][128]
#include "machines/pacman/tileaddr_pac.h"           // tileaddr[36][28], condivisa

extern jd9165_lcd lcd;

#define B_LEFT  0x01
#define B_RIGHT 0x02
#define B_UP    0x04
#define B_DOWN  0x08
#define B_FIRE  0x10
#define B_START 0x20
#define B_COIN  0x40
#define B_EXTRA 0x80

// porte di I/O della scheda (con i loro specchi a 0xB000)
#define PORT_P1_IN      0xB000
#define PORT_P2_IN      0xB001
#define PORT_SYSTEM_IN  0xB002
#define PORT_WATCHDOG   0xB003
#define PORT_DSW1_IN    0xB004
#define PORT_DSW2_IN    0xB005

// ---------------------------------------------------------------- geometria
// ⭐ 224x288, la stessa di Pac-Man, Galaga, Time Pilot e 1942 su questa
// console: la geometria trasferisce e le costanti si copiano senza pensarci
// due volte. ⚠️ MAME dichiara l'area visibile 256x224 grezza (ROT90 -> 224x256):
// il porting ne disegna 288 di altezza e le righe in piu' restano nere, com'e'
// nel sorgente che gira. Si tiene com'e' — trasfigurarlo sarebbe una
// riscrittura, e l'immagine e' quella giusta (verificata sull'harness).
#define BJ_W 224                 // il quadro nativo, VERTICALE
#define BJ_H 288
#define BJ_ROWS (BJ_H / 8)       // 36 strisce da 8

#define BJ_PANNELLO_GIRATO 1
#if BJ_PANNELLO_GIRATO
  #define BJ_ROT_PPA PPA_SRM_ROTATION_ANGLE_270
  #define GW    756                     // 288 x 2,625 (asse Y del gioco)
  #define GH    588                     // 224 x 2,625 (asse X del gioco)
#else
  #define BJ_ROT_PPA PPA_SRM_ROTATION_ANGLE_0
  #define GW    448
  #define GH    576
#endif
#define BJ_OX ((LCD_H_RES - GW) / 2)
#define BJ_OY ((LCD_V_RES - GH) / 2)

#define FRAME_US 16667                  // 60 Hz

// ⚠️ 1250 giri: e' `INST_PER_FRAME` del sorgente. Per ogni giro, QUATTRO passi
// della CPU principale e TRE di quella audio — il rapporto vero dei clock
// (4 MHz contro 3 MHz). ⛔ Sovra-cloccare l'audio SBALLA il tempo e le
// frequenze del sequencer: nel sorgente c'e' scritto, ed e' un errore gia'
// pagato una volta.
#define BJ_INST_PER_FRAME 1250

// disposizione della RAM in un blocco solo, come nel sorgente
#define BJ_M_MAIN    0x0000     // 0x8000-0x8FFF  4096
#define BJ_M_VIDEO   0x1000     // 0x9000-0x93FF  1024
#define BJ_M_COLOR   0x1400     // 0x9400-0x97FF  1024
#define BJ_M_SPRITE  0x1800     // 0x9800-0x987F   128
#define BJ_M_SPRSEL  0x1880     // 0x9A00-0x9A01     2
#define BJ_M_SND     0x1882     // 0x4000-0x47FF  2048 (CPU audio)
#define BJ_MEM_SIZE  0x2100

static uint8_t  *memory = nullptr;
static uint16_t *fb = nullptr, *gamebuf = nullptr;
static uint16_t *bj_bg = nullptr;       // cache dello sfondo statico
static int       bj_bg_cached = -1;
static size_t    fb_sz = 0, gb_sz = 0;
static void     *panel_fb = nullptr;
#if BJ_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
static bool ppa_ok = false;
#endif
static bool ppa_direct = false;

// ---------------------------------------------------------- stato della scheda
static Z80      cpu[2];
static int      current_cpu = 0;
static uint8_t  soundregs[48];          // 3 chip x 16 registri
static uint8_t  ay_address[3];
static volatile uint8_t sound_latch = 0;
static uint8_t  m_bg_image = 0;
static bool     m_nmi_on = false;
static bool     m_flip = false;
static uint8_t  game_started = 0;
static uint8_t  palette_raw[256];
static uint16_t bj_palette[128];

struct Sprite { uint16_t code; uint8_t color_block; bool flip_x, flip_y, is_32x32; short x, y; };
static Sprite sprite[32];
static int    active_sprites = 0;
static uint16_t *rt = nullptr;          // base della striscia in disegno

// ============================================================ bus Z80
// Trascritto alla lettera da rdZ80/wrZ80/outZ80/inZ80/opZ80 del sorgente.
// ⚠️ L'input di questa scheda e' **ATTIVO ALTO**: si parte da 0x00 e si ALZANO
// i bit dei tasti premuti, al contrario di quasi tutti gli altri giochi.
static void ay_write_reg(int chip, uint8_t reg, uint8_t val);

static uint8_t bj_op(uint16_t a)
{
    return (current_cpu == 0) ? bombjack_rom_cpu1[a] : bombjack_rom_cpu2[a & 0x3FFF];
}

static uint8_t bj_rd(uint16_t a)
{
    if (current_cpu == 0) {
        if (a <= 0x7FFF)                 return bombjack_rom_cpu1[a];
        if (a >= 0xC000 && a <= 0xDFFF)  return bombjack_rom_cpu1[a];

        if (a >= 0x8000 && a <= 0x8FFF)  return memory[BJ_M_MAIN   + (a - 0x8000)];
        if (a >= 0x9000 && a <= 0x93FF)  return memory[BJ_M_VIDEO  + (a - 0x9000)];
        if (a >= 0x9400 && a <= 0x97FF)  return memory[BJ_M_COLOR  + (a - 0x9400)];
        if (a >= 0x9800 && a <= 0x987F)  return memory[BJ_M_SPRITE + (a - 0x9800)];
        if (a >= 0x9A00 && a <= 0x9A01)  return memory[BJ_M_SPRSEL + (a - 0x9A00)];

        if ((a & 0xFFF8) == 0xB000) {                 // con i suoi specchi
            const uint8_t k = bt_get_buttons();
            switch (a & 0xB007) {
            case PORT_P1_IN: {
                uint8_t r = 0x00;                     // ATTIVO ALTO
                if (k & B_RIGHT) r |= 0x01;
                if (k & B_LEFT)  r |= 0x02;
                if (k & B_UP)    r |= 0x04;
                if (k & B_DOWN)  r |= 0x08;
                // ⚠️ FIRE solo a partita cominciata: prima serve al collaudo
                if ((k & B_FIRE) && game_started) r |= 0x10;
                return r;
            }
            case PORT_P2_IN:     return 0x00;
            case PORT_SYSTEM_IN: {
                uint8_t r = 0x00;
                if (k & B_COIN)  r |= 0x01;
                if (k & B_START) r |= 0x04;
                return r;
            }
            case PORT_WATCHDOG:  return 0xFF;
            // ⚠️ Niente `demoSoundsOff()`: qui il suono dell'attract resta
            // ACCESO, che e' il predefinito ([[feedback_tasto_esiste_ma_non_arriva]]).
            case PORT_DSW1_IN:   return BOMBJACK_DIP1 | BOMBJACK_DIP_DEMOSOUNDS_ON;
            case PORT_DSW2_IN:   return BOMBJACK_DIP2;
            }
        }
        return 0xFF;
    }

    // ---- CPU audio ----
    a &= 0x7FFF;                                      // A15 non e' cablato
    if (a <= 0x3FFF)                return bombjack_rom_cpu2[a];
    if (a >= 0x4000 && a <= 0x47FF) return memory[BJ_M_SND + (a - 0x4000)];
    if (a == 0x6000) {
        // ⭐ Leggere il latch lo AZZERA.
        const uint8_t v = sound_latch;
        sound_latch = 0;
        return v;
    }
    return 0xFF;
}

static void bj_wr(uint16_t a, uint8_t v)
{
    if (current_cpu == 0) {
        // la prima 'S' di «SIDE-ONE» dice che il gioco e' partito davvero
        if (a == 0x9144 && v == 83 && !game_started) game_started = 1;

        if (a >= 0x8000 && a <= 0x8FFF) { memory[BJ_M_MAIN   + (a - 0x8000)] = v; return; }
        if (a >= 0x9000 && a <= 0x93FF) { memory[BJ_M_VIDEO  + (a - 0x9000)] = v; return; }
        if (a >= 0x9400 && a <= 0x97FF) { memory[BJ_M_COLOR  + (a - 0x9400)] = v; return; }
        if (a >= 0x9800 && a <= 0x987F) { memory[BJ_M_SPRITE + (a - 0x9800)] = v; return; }
        if (a >= 0x9A00 && a <= 0x9A01) { memory[BJ_M_SPRSEL + (a - 0x9A00)] = v; return; }

        if (a >= 0x9C00 && a <= 0x9CFF) {             // la TAVOLOZZA, a due byte
            palette_raw[a - 0x9C00] = v;
            uint8_t b_p, b_d;
            if (a & 1) { b_p = palette_raw[a - 0x9C01]; b_d = v; }
            else       { b_p = v; b_d = palette_raw[a - 0x9C00 + 1]; }

            // RGB444 -> 8 bit per canale (nibble replicato), poi il ravvivamento
            int rn = b_p & 0x0F, gn = (b_p >> 4) & 0x0F, bn = b_d & 0x0F;
            int r = rn | (rn << 4), g = gn | (gn << 4), b = bn | (bn << 4);
            // ⭐ Ravvivamento dei colori: la tavolozza RGB444 su un LCD moderno
            // esce smorta. Valori del sorgente, chiesti dall'utente su
            // SPINNERINO. 1,0/1,0 = spento.
            {
                const float SAT = 1.3f, VAL = 1.12f;
                const float L = 0.299f * r + 0.587f * g + 0.114f * b;
                float nr = (L + (r - L) * SAT) * VAL;
                float ng = (L + (g - L) * SAT) * VAL;
                float nb = (L + (b - L) * SAT) * VAL;
                r = nr < 0 ? 0 : (nr > 255 ? 255 : (int)(nr + 0.5f));
                g = ng < 0 ? 0 : (ng > 255 ? 255 : (int)(ng + 0.5f));
                b = nb < 0 ? 0 : (nb > 255 ? 255 : (int)(nb + 0.5f));
            }
            // ⛔⛔ QUI il sorgente fa `(c >> 8) | (c << 8)`, cioe' scambia i byte
            // per il display SPI. Il pannello DSI li vuole NATIVI: la riga si
            // toglie. E' la stessa trappola degli altri porting, ma stavolta sta
            // nel CODICE e non in una tabella — un grep sui dati non l'avrebbe
            // trovata.
            bj_palette[(a - 0x9C00) / 2] =
                (uint16_t)(((r & 248) << 8) | ((g & 252) << 3) | (b >> 3));
            return;
        }

        if (a == 0x9E00) { m_bg_image = v; return; }
        if (a == 0xB000) { m_nmi_on = (v & 0x01) != 0; return; }
        if (a == 0xB003) { return; }                  // watchdog
        if (a == 0xB004) { m_flip = (v & 0x01) != 0; return; }
        if (a == 0xB800) { sound_latch = v; return; }
        return;
    }

    a &= 0x7FFF;
    if (a >= 0x4000 && a <= 0x47FF) { memory[BJ_M_SND + (a - 0x4000)] = v; return; }
}

// Le tre AY stanno su porte diverse: 0x00/01, 0x10/11, 0x80/81.
static void bj_out(uint16_t p, uint8_t v)
{
    const uint8_t pp = p & 0xFF;
    int chip;
    if (pp <= 0x01)                     chip = 0;
    else if (pp >= 0x10 && pp <= 0x11)  chip = 1;
    else if (pp >= 0x80 && pp <= 0x81)  chip = 2;
    else return;

    if ((pp & 1) == 0) {
        ay_address[chip] = v & 0x0F;                  // indirizzo del registro
    } else {
        const uint8_t reg = ay_address[chip];
        soundregs[chip * 16 + reg] = v;               // per la rilettura
        if (reg < 14) ay_write_reg(chip, reg, v);     // al chip vero
    }
}

static uint8_t bj_in(uint16_t p)
{
    const uint8_t pp = p & 0xFF;
    if (pp == 0x01) return soundregs[ay_address[0]];
    if (pp == 0x11) return soundregs[16 + ay_address[1]];
    if (pp == 0x81) return soundregs[32 + ay_address[2]];
    return 0xFF;
}

static const Z80Bus BJ_BUS = { bj_rd, bj_wr, bj_in, bj_out, bj_op };

// ============================================================ disegno
// ⭐ Tutti e tre i blitter sono presi VERBATIM dal sorgente: la rotazione sta
// nel campionamento della grafica (`source_x = dest_y`, ecc.), non nel
// framebuffer, quindi non c'e' niente da riscrivere. `rt` e' la base della
// striscia in disegno, esattamente come li'.

// ---- sfondo: una delle 8 immagini, tile 16x16 dalla mappa -------------------
static void bj_blit_bg(short logical_row)
{
    if ((m_bg_image & 0x10) == 0) {                   // sfondo spento
        memset(rt, 0, BJ_W * 8 * 2);
        return;
    }
    const uint16_t img_base = (m_bg_image & 7) * 0x0200;
    const int visual_x_offset = 16, visual_y_offset = 24;

    for (int y = 0; y < 8; y++) {
        for (int x = 0; x < BJ_W; x++) {
            const int dest_y = (logical_row * 8) + y;
            const int source_x = dest_y - visual_y_offset;
            const int source_y = 223 - (x - visual_x_offset);

            if (source_x < 0 || source_x >= 224 || source_y < 0 || source_y >= 288) {
                rt[y * BJ_W + x] = 0;
                continue;
            }
            const uint16_t map_addr = img_base + ((source_y / 16) * 16) + (source_x / 16);
            const uint8_t tile_code = bombjack_bg_maps[map_addr];
            const uint8_t attr      = bombjack_bg_maps[map_addr + 0x100];
            const uint8_t color_block = (attr & 0x0F) << 3;
            const bool flip_y = (attr & 0x80) != 0;

            const int py = flip_y ? (15 - (source_y % 16)) : (source_y % 16);
            const int px = source_x % 16;

            const unsigned long *gfx = bombjack_bg_tiles[tile_code];
            uint8_t pen;
            if (px < 8) pen = (gfx[py * 2]     >> (3 * (7 - px)))       & 0x07;
            else        pen = (gfx[py * 2 + 1] >> (3 * (7 - (px - 8)))) & 0x07;

            rt[y * BJ_W + x] = pen ? bj_palette[color_block | pen] : 0;
        }
    }
}

// ---- piano dei caratteri ---------------------------------------------------
static void bj_blit_fg(short row, char col)
{
    if (row < 2 || row >= 34) return;

    const uint16_t idx = tileaddr[row][col];
    const uint8_t chr = memory[BJ_M_VIDEO + idx];
    const uint8_t clr = memory[BJ_M_COLOR + idx];
    const uint16_t tile_id = chr | ((clr & 0x10) << 4);
    const uint8_t color_block = (clr & 0x0F) << 3;

    const unsigned long *gfx = bombjack_fg_tiles[tile_id];
    uint16_t *ptr = rt + (col * 8);

    for (char r = 0; r < 8; r++) {
        const unsigned long packed = *gfx++;
        for (char c = 0; c < 8; c++) {
            const uint8_t pen = (packed >> (3 * (7 - c))) & 0x07;
            if (pen) ptr[c] = bj_palette[color_block | pen];
        }
        ptr += BJ_W;
    }
}

// ---- sprite: 16x16 oppure 32x32 --------------------------------------------
static void bj_blit_sprite(short row, uint8_t s_idx)
{
    if (row < 2 || row >= 34) return;
    if (s_idx >= active_sprites) return;

    const Sprite *s = &sprite[s_idx];
    const int size = s->is_32x32 ? 32 : 16;

    const unsigned long *gfx;
    if (s->is_32x32) { if (s->code >= 64)  return; gfx = bombjack_sprites_32x32[s->code]; }
    else             { if (s->code >= 256) return; gfx = bombjack_sprites_16x16[s->code]; }

    const int strip_y0 = (row - 2) * 8, strip_y1 = strip_y0 + 8;
    if (s->y + size <= strip_y0 || s->y >= strip_y1) return;

    for (int ys = strip_y0; ys < strip_y1; ys++) {
        for (int xs = 0; xs < BJ_W; xs++) {
            const int ix = xs - s->x, iy = ys - s->y;
            if (ix < 0 || ix >= size || iy < 0 || iy >= size) continue;

            int sx = iy, sy = (size - 1) - ix;         // la rotazione sta QUI
            if (s->flip_x) sx = (size - 1) - sx;
            if (s->flip_y) sy = (size - 1) - sy;

            const int pi = sy * size + sx;
            const uint8_t pen = (gfx[pi / 8] >> (3 * (7 - (pi % 8)))) & 0x07;
            if (pen) rt[(ys - strip_y0) * BJ_W + xs] = bj_palette[s->color_block | pen];
        }
    }
}

// ---- estrazione degli sprite dalla RAM -------------------------------------
static void bj_extract_sprites(void)
{
    const uint8_t a0 = memory[BJ_M_SPRSEL], a1 = memory[BJ_M_SPRSEL + 1];
    const uint8_t rev = (a0 > a1) ? 1 : 0;
    const uint8_t big_start = memory[BJ_M_SPRSEL + rev];
    const uint8_t big_end   = memory[BJ_M_SPRSEL + (rev ^ 1)];
    active_sprites = 0;

    for (int idx = 31; idx >= 0; idx--) {
        if (active_sprites >= 32) break;
        const uint8_t *base = memory + BJ_M_SPRITE + 4 * (31 - idx);
        const uint8_t code_low = base[0];
        if (code_low == 0 && base[2] == 0 && base[3] == 0) continue;

        Sprite spr;
        spr.is_32x32 = (((31 - idx) / 2) > big_start) && (((31 - idx) / 2) <= big_end);
        if (spr.is_32x32) {
            if (((31 - idx) % 2) != 0) continue;
            spr.code = code_low & 0x3F;
        } else {
            spr.code = code_low;
        }
        spr.color_block = (base[1] & 0x0F) << 3;
        spr.flip_x = (base[1] & 0x40) != 0;
        spr.flip_y = (base[1] & 0x80) != 0;
        spr.x = (short)(base[2] - 16);
        spr.y = (short)base[3];
        if (spr.is_32x32) spr.x -= 1;

        if ((spr.y > -16) && (spr.y < BJ_H) && (spr.x > -16) && (spr.x < BJ_W))
            sprite[active_sprites++] = spr;
    }
}

// ⛔⛔ La barra del volume va nella BANDA NERA del pannello. Stessa funzione e
// stesse misure di Time Pilot, Xevious, 1942, MotoRace e Pac-Man.
static void bj_vol_bar_pannello(void)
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

// ⭐ LA CACHE DELLO SFONDO, presa dal sorgente e per la stessa ragione: lo
// sfondo si disegna pixel per pixel con due divisioni, ed e' il costo dominante
// — ma cambia solo quando cambia schermata. Si ricalcola SOLO quando
// `m_bg_image` cambia; ogni quadro e' un memcpy piu' i due piani sopra
// ([[feedback_ottimizzare_contando_accessi]]: si sposta il lavoro dal percorso
// caldo a quello freddo).
static void bj_render(void)
{
    bj_extract_sprites();

    if (bj_bg_cached != (int)m_bg_image) {
        for (short srow = 0; srow < BJ_ROWS; srow++) {
            rt = bj_bg + (size_t)srow * 8 * BJ_W;
            bj_blit_bg(srow);
        }
        bj_bg_cached = (int)m_bg_image;
    }
    memcpy(fb, bj_bg, (size_t)BJ_W * BJ_H * 2);

    for (short srow = 0; srow < BJ_ROWS; srow++) {
        rt = fb + (size_t)srow * 8 * BJ_W;
        for (char col = 0; col < 28; col++) bj_blit_fg(srow, col);
        for (uint8_t s = 0; s < active_sprites; s++) bj_blit_sprite(srow, s);
    }
}

// ============================================================ audio: 3x AY-3-8910
// ⭐ L'AY vero, quello di Time Pilot e MotoRace, in TRE copie. Clock della
// scheda: 12 MHz / 8 = 1.500.000 Hz — preso dalla fonte
// (MAME `src/mame/tecmo/bombjack.cpp`: `psg_type(config, m_ay8910[i], CLOCK_X2/8)`),
// non da un valore tarato a orecchio.
// ⛔⛔ Il passo del tono e' **/16**, non /8: l'accumulatore compie un giro ogni
// `p` conteggi e il confronto `< p/2` ne ricava UNA onda intera, quindi con /8
// il tono uscirebbe un'ottava sopra. Difetto trovato e misurato su MotoRace;
// `timeplt.cpp` e `mazinger.cpp` ce l'hanno ancora
// ([[feedback_adattare_il_ritmo_non_le_costanti]]).
#define AUD_RATE    PCE_SAMPLERATE
#define AY_CLOCK    1500000
#define AUD_CHUNK   64
// tre chip invece di due: si divide un po' di piu' per non tosare
#define AY_GAIN_NUM 1
#define AY_GAIN_DEN 4

struct AY {
    uint8_t  reg[16];
    float    phase[3], noise_ph, env_ph;
    uint32_t lfsr;
    uint8_t  noise_bit;
    int      env_pos, env_dir;
    bool     env_stop;
    float    clock;
};
static AY ay[3];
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
    if (chip < 0 || chip > 2 || reg > 15) return;
    AY &A = ay[chip];
    A.reg[reg] = val;
    if (reg == 13) {
        A.env_ph = 0; A.env_stop = false;
        A.env_dir = (val & 0x04) ? +1 : -1;
        A.env_pos = (val & 0x04) ? 0 : 15;
    }
}

static void ay_render_add(AY &A, int32_t *dst, int n)
{
    const float step  = A.clock / 16.0f / (float)AUD_RATE;   // ⛔ /16, vedi sopra
    const float nstep = A.clock / 16.0f / (float)AUD_RATE;
    const float estep = A.clock / 256.0f / (float)AUD_RATE;

    for (int i = 0; i < n; i++) {
        A.noise_ph += nstep;
        const int nper = (A.reg[6] & 0x1f) ? (A.reg[6] & 0x1f) : 1;
        while (A.noise_ph >= (float)nper) {
            A.noise_ph -= (float)nper;
            A.lfsr = (A.lfsr >> 1) ^ ((A.lfsr & 1) ? 0x14000 : 0);
            A.noise_bit = A.lfsr & 1;
        }
        const int eper = (A.reg[11] | (A.reg[12] << 8)) ? (A.reg[11] | (A.reg[12] << 8)) : 1;
        A.env_ph += estep;
        while (A.env_ph >= (float)eper) {
            A.env_ph -= (float)eper;
            if (!A.env_stop) {
                A.env_pos += A.env_dir;
                if (A.env_pos < 0 || A.env_pos > 15) {
                    const uint8_t sh = A.reg[13] & 0x0f;
                    if (!(sh & 0x08)) { A.env_pos = 0; A.env_stop = true; }
                    else if (sh & 0x01) { A.env_pos = (sh & 0x02) ? ((A.env_dir > 0) ? 15 : 0)
                                                                  : ((A.env_dir > 0) ? 0 : 15);
                                          A.env_stop = true; }
                    else if (sh & 0x02) { A.env_dir = -A.env_dir; A.env_pos += A.env_dir; }
                    else A.env_pos = (A.env_dir > 0) ? 0 : 15;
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
            if ((t_on ? tone : 1) & (n_on ? A.noise_bit : 1)) out += lvl * 546;
        }
        dst[i] += out;
    }
}

static void bj_audio_init(void)
{
    ay_buf  = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_INTERNAL);
    aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!ay_buf || !aud_out) return;
    ay_reset_chip(ay[0]); ay_reset_chip(ay[1]); ay_reset_chip(ay[2]);
    audio_pce_begin();
    audio_ok = true;
}

// un blocco: e' il pezzo che l'harness chiama direttamente per il WAV
static void bj_audio_block(void)
{
    memset(ay_buf, 0, AUD_CHUNK * sizeof(int32_t));
    ay_render_add(ay[0], ay_buf, AUD_CHUNK);
    ay_render_add(ay[1], ay_buf, AUD_CHUNK);
    ay_render_add(ay[2], ay_buf, AUD_CHUNK);
    for (int i = 0; i < AUD_CHUNK; i++) {
        int v = ay_buf[i] * AY_GAIN_NUM / AY_GAIN_DEN;
        if (v >  32767) v =  32767;
        if (v < -32768) v = -32768;
        aud_out[i * 2] = aud_out[i * 2 + 1] = (int16_t)v;    // gli AY sono MONO
    }
    audio_pce_write(aud_out, AUD_CHUNK);
}

static void bj_audio_task(void *arg) { (void)arg; for (;;) bj_audio_block(); }

// ============================================================ scala + blit
static void bj_scale(void)
{
#if BJ_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};
        op.in.buffer          = fb;
        op.in.pic_w           = BJ_W; op.in.pic_h   = BJ_H;
        op.in.block_w         = BJ_W; op.in.block_h = BJ_H;
        op.in.block_offset_x  = 0;    op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? BJ_OX : 0;
        op.out.block_offset_y = direct ? BJ_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = BJ_ROT_PPA;
#if BJ_PANNELLO_GIRATO
        op.scale_x            = (float)GH / (float)BJ_W;   // 2,625
        op.scale_y            = (float)GW / (float)BJ_H;   // 2,625
#else
        op.scale_x            = (float)GW / (float)BJ_W;
        op.scale_y            = (float)GH / (float)BJ_H;
#endif
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) { ppa_direct = direct; return; }
        ppa_ok = false;
    }
#endif
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)BJ_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)BJ_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)y * ystep) >> 16) * BJ_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void bj_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(BJ_OX, BJ_OY, BJ_OX + GW, BJ_OY + GH, gamebuf);
}

// ============================================================ esecuzione CPU
// Trascritto alla lettera: quattro passi della CPU principale e TRE di quella
// audio per giro (il rapporto vero 4 MHz : 3 MHz), poi i due NMI.
static void bj_run_frame(void)
{
    int audio_acc = 0;
    for (int i = 0; i < BJ_INST_PER_FRAME; i++) {
        current_cpu = 0;
        StepZ80(&cpu[0]); StepZ80(&cpu[0]); StepZ80(&cpu[0]); StepZ80(&cpu[0]);

        audio_acc += 30;                       // 30/10 = 3,0 passi per giro
        const int na = audio_acc / 10;
        audio_acc -= na * 10;
        current_cpu = 1;
        for (int k = 0; k < na; k++) StepZ80(&cpu[1]);
    }

    if (m_nmi_on) { current_cpu = 0; IntZ80(&cpu[0], INT_NMI); }

    // 04/11/2026 MUSICA ACCAVALLATA (da GALAGINO FULL 41): qui si saltava l'NMI audio
    // dopo ogni comando letto. Il comando del quadro dopo restava non letto e il
    // successivo lo sovrascriveva: se era 01 (riavvio del driver, ferma ogni suono) il
    // brano vecchio continuava sotto quello nuovo. MAME: NMI a ogni vblank, senza salti.
    // Il salto serviva perche' il riavvio azzera 1 KB di RAM (0x0083-0x008A) e con 3750
    // istruzioni per quadro dura 1,6 quadri: l'NMI a meta' faceva azzerare il comando
    // appena arrivato (i jingle persi). Sulla scheda vera dura meno di un quadro: quindi
    // si fa finire il riavvio, fino all'attesa del ciclo principale (0x0097-0x009A).
    if (cpu[1].PC.W >= 0x0077 && cpu[1].PC.W <= 0x008A) {
        current_cpu = 1;
        for (int g = 0; g < 20000 && !(cpu[1].PC.W >= 0x0097 && cpu[1].PC.W <= 0x009A); g++)
            StepZ80(&cpu[1]);
    }
    current_cpu = 1;
    IntZ80(&cpu[1], INT_NMI);
}

// ============================================================ task
static void bj_task(void *arg)
{
    (void)arg;
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)BJ_W * BJ_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();

    memory = (uint8_t *)heap_caps_calloc(1, BJ_MEM_SIZE, MALLOC_CAP_INTERNAL);
    if (!memory) esp_restart();

    memset(soundregs, 0, sizeof(soundregs));
    memset(palette_raw, 0, sizeof(palette_raw));
    memset(bj_palette, 0, sizeof(bj_palette));
    ay_address[0] = ay_address[1] = ay_address[2] = 0;
    sound_latch = 0;
    m_bg_image = 0; m_nmi_on = false; m_flip = false;
    game_started = 0; bj_bg_cached = -1;

#if BJ_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    z80_bus_set(&BJ_BUS);
    for (int i = 0; i < 2; i++) {
        current_cpu = i;
        ResetZ80(&cpu[i]);
        cpu[i].IAutoReset = 1;
        cpu[i].TrapBadOps = 0;
    }
    current_cpu = 0;

    bt_input_begin();

    // ⛔⛔⛔ L'AUDIO PRIMA DEL FRAMEBUFFER ([[feedback_audio_muto_e_ram_interna]])
    bj_audio_init();
    if (audio_ok) {
        // ⚠️ La create si CONTROLLA ([[feedback_stack_task_prenotato_per_primo]]).
        if (xTaskCreatePinnedToCore(bj_audio_task, "bj_audio", 4096,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            audio_ok = false;
    }

    fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    // ⭐ La cache dello sfondo sta in PSRAM: si legge una volta per quadro con
    // una memcpy, non e' un percorso caldo.
    bj_bg   = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    if (!fb || !bj_bg || !gamebuf) esp_restart();
    memset(fb, 0, fb_sz); memset(bj_bg, 0, fb_sz); memset(gamebuf, 0, gb_sz);

    lcd.clear_fb_black();

    uint32_t fcount = 0;
    int64_t start_held_since = 0;

    for (;;) {
        const int64_t t0 = esp_timer_get_time();

        bj_run_frame();
        bj_render();
        bj_scale();
        bj_flush();
        if (ppa_direct) bj_vol_bar_pannello();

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

void bombjack_start(void)
{
    xTaskCreatePinnedToCore(bj_task, "bombjack", 16384, nullptr, 5, nullptr, 1);
}

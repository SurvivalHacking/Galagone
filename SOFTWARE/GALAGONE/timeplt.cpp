// ============================================================================
// timeplt.cpp — TIME PILOT (Konami 1982) su CABINATONE. Video + input + audio.
//
// ⭐ NON E' UN PORTING NUOVO: e' la **trascrizione** del porting che gira su
// SPINNERINO PLUS (`BACKUP SPINNERINO PLUS/SPINNERINO/machines/timeplt/`).
// Bus delle due Z80, passo del ciclo, snapshot del multiplex degli sprite,
// anti-flicker per slot e i due blitter sono copiati **alla lettera**
// ([[feedback_porta_non_riprogettare]]).
// ⚠️ Esiste anche una versione in `GALAGONE PAOLO ULTIMO/GALAGONE_4.3_P4_NEW_multi`
// (P4 + DSI, ROM da SD): NON usata perche' e' piu' vecchia (10 maggio contro
// 25 giugno) e perche' quella dello SPINNERINO ha le ROM gia' negli header,
// quindi non tocca la SD. Quella cartella e' stata solo LETTA.
//
// Hardware (MAME `src/mame/konami/timeplt.cpp`):
//   main   Z80 @ 3,072 MHz — NESSUNA cifratura Konami-1, ROM in chiaro
//   sound  Z80 @ 1,789 MHz + **2x AY-3-8910** @ 1,789 MHz
//   video  224x288 **VERTICALE** (ROT90): tile 8x8 in DUE categorie di
//          priorita' + sprite 16x16 con **multiplexing** (la scheda mostra due
//          serie di sprite nello stesso quadro)
//
// COSA E' CAMBIATO rispetto a SPINNERINO — solo AMBIENTE, come su 1942
// ([[feedback_tasto_esiste_ma_non_arriva]]: video, audio e input si
// riverificano, non si copiano):
//   1. **VIDEO**: li' `prepare_frame()` disegna il quadro nativo in `scr_full` e
//      `render_row()` lo TRASPONE. Qui `fb` **e'** il quadro nativo e a girarlo
//      pensa il PPA.
//   2. ⛔⛔ **COLORI BYTE-SWAPPED**: i `timeplt_*_colormap` sono nel formato del
//      display **SPI** dello SPINNERINO. Il pannello **DSI** li vuole nativi —
//      stessa identica trappola gia' pagata su 1942, dove il titolo sembrava
//      giusto e in partita il mare era un retino verde/rosso. Qui si passa da
//      `COL()`.
//   3. **AUDIO**: al posto del render AY semplificato si usa l'AY-3-8910 vero,
//      col clock giusto (1,789773 MHz).
//   4. **INPUT**: `bt_get_buttons()` al posto di `input->buttons_get()`.
//
// ⭐ ROM in FLASH (PROGMEM), come su SPINNERINO: **niente sulla SD**.
// ============================================================================
// ⚡⚡ L'IDE compila a -Os e qui dentro c'e' il bus di DUE Z80 piu' due blitter
// per pixel: il pragma vale ([[m68k_ottimizzazioni_cabinatone]] punto 2).
#pragma GCC optimize("O2")

#include <Arduino.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_cache.h"
#if __has_include("driver/ppa.h")
  #include "driver/ppa.h"
  #define TP_HAS_PPA 1
#else
  #define TP_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "font8x8.h"
#include "audio_pce.h"
#include "timeplt.h"

extern "C" {
#include "cpus/z80/Z80.h"
}
#include "z80_bus.h"

#include "machines/timeplt/timeplt_rom.h"
#include "machines/timeplt/timeplt_snd_rom.h"
#include "machines/timeplt/timeplt_dipswitches.h"
#include "machines/timeplt/timeplt_tilemap.h"
#include "machines/timeplt/timeplt_spritemap.h"
#include "machines/timeplt/tileaddr_tp.h"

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
#define TP_W 224                 // il quadro nativo, VERTICALE
#define TP_H 288
// ⭐ Stessa risoluzione nativa e stesso framebuffer gia' verticale di 1942 e
// Xevious: sono le due cose da cui dipende la rotazione, quindi la geometria
// trasferisce davvero ([[feedback_costante_del_primo_caso]]).
#define TP_PANNELLO_GIRATO 1
#if TP_PANNELLO_GIRATO
  #define TP_ROT_PPA PPA_SRM_ROTATION_ANGLE_270
  #define GW    756                     // 288 x 2,625 (asse Y del gioco)
  #define GH    588                     // 224 x 2,625 (asse X del gioco)
#else
  #define TP_ROT_PPA PPA_SRM_ROTATION_ANGLE_0   // il fb e' gia' verticale
  #define GW    448
  #define GH    576
#endif
#define TP_OX ((LCD_H_RES - GW) / 2)
#define TP_OY ((LCD_V_RES - GH) / 2)

#define FRAME_US 16667                  // 60 Hz

// ------------------------------------------------------------------- memoria
#define MEM_COLORRAM  0x0000
#define MEM_VIDEORAM  0x0400
#define MEM_WORKRAM   0x0800
#define MEM_SPRITES0  0x1000
#define MEM_SPRITES1  0x1100
#define MEM_SIZE      0x1200
#define SNDRAM_SIZE   0x0400

#ifndef TP_PASSATE
#define TP_PASSATE 2                    // 2 = come SPINNERINO
#endif
// salto minimo (per asse) che identifica uno slot multiplexato: mezzo schermo
// e' 112 in x e 144 in y, si tiene un margine largo.
#define TP_SPRITE_SLOTS   24            // slot HW: offs 0x10..0x3E, passo 2
#ifndef TP_SPRITE_PERSIST
#define TP_SPRITE_PERSIST 1             // anti-blink: vedi extract_sprites
#endif

static uint8_t  *memory  = nullptr;
static uint8_t  *snd_ram = nullptr;
static uint16_t *fb = nullptr, *gamebuf = nullptr;
static size_t    fb_sz = 0, gb_sz = 0;
static void     *panel_fb = nullptr;
#if TP_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
static bool ppa_ok = false;
#endif
static bool ppa_direct = false;

// ---------------------------------------------------------- stato della scheda
static Z80      cpu[2];
static int      current_cpu = 0;
static volatile uint8_t soundlatch = 0;
static uint8_t  ay_regs[2][16];
static uint8_t  ay_addr[2] = { 0, 0 };
static uint32_t snd_icnt = 0;
static uint8_t  nmi_enable = 0, video_enable = 0;
static uint8_t  snd_irq_pending = 0, snd_irq_last = 0;
static uint8_t  scanline_counter = 0;
static uint8_t  multiplexUsed = 0, multiplexUsedCopy = 0;
static uint8_t  multiplexBank0[0x100], multiplexBank1[0x100];

struct Sprite { uint16_t code; uint8_t color, flags; short x, y; };
static Sprite  sprite[128];
static int     active_sprites = 0;
static Sprite  tp_slot_spr[2][TP_SPRITE_SLOTS];
static uint8_t tp_slot_age[2][TP_SPRITE_SLOTS];

static uint16_t *rt = nullptr;

// ============================================================ bus Z80
// Trascritto alla lettera da rdZ80/wrZ80/opZ80 del sorgente SPINNERINO.
static void ay_write_reg(int chip, uint8_t reg, uint8_t val);

static uint8_t tp_op(uint16_t a)
{
    if (current_cpu == 0) { if (a < 0x6000) return timeplt_rom[a]; }
    else                  { if (a < 0x1000) return timeplt_snd_rom[a]; }
    return 0xff;
}

static uint8_t tp_rd(uint16_t a)
{
    if (current_cpu == 1) {
        if (a < 0x1000) return timeplt_snd_rom[a];
        if (a < 0x3000) return 0xFF;
        if (a >= 0x3000 && a <= 0x3FFF) return snd_ram[a & 0x3FF];
        if ((a & 0xF000) == 0x4000) {                 // AY#1, lettura dato
            const uint8_t reg = ay_addr[0] & 0x0F;
            if (reg == 14) return soundlatch;
            if (reg == 15) {
                // porta B = timer LS90 bi-quinario, divide-by-5120
                static const uint8_t tmr[10] = {
                    0x00, 0x10, 0x20, 0x30, 0x40, 0x90, 0xa0, 0xb0, 0xa0, 0xd0
                };
                return tmr[(snd_icnt / 45) % 10];
            }
            return ay_regs[0][reg];
        }
        if ((a & 0xF000) == 0x6000) return ay_regs[1][ay_addr[1] & 0x0F];
        return 0xFF;
    }

    if (a < 0x6000) return timeplt_rom[a];
    if (a >= 0xA000 && a <= 0xA3FF) return memory[MEM_COLORRAM + (a & 0x3FF)];
    if (a >= 0xA400 && a <= 0xA7FF) return memory[MEM_VIDEORAM + (a & 0x3FF)];
    if (a >= 0xA800 && a <= 0xAFFF) return memory[MEM_WORKRAM + (a & 0x7FF)];
    if ((a & 0xFC00) == 0xB000)     return memory[MEM_SPRITES0 + (a & 0xFF)];
    if ((a & 0xFC00) == 0xB400)     return memory[MEM_SPRITES1 + (a & 0xFF)];

    if (a == 0xC000) {
        multiplexUsed = 1;          // il punto in cui si fotografa la sprite RAM
        return scanline_counter;
    }
    // ⚠️ `demoSoundsOff()` di SPINNERINO qui non esiste: si tiene il suono
    // dell'attract ACCESO, che e' il valore predefinito di quel progetto.
    if (a == 0xC200) return TIMEPLT_DSW2 | TIMEPILOT_DSW2_DEMO_SOUND_ON;
    if (a == 0xC300) {                            // IN0: gettone, start
        const uint8_t k = bt_get_buttons();
        uint8_t r = 0xFF;
        if (k & B_COIN)  r &= ~0x01;
        if (k & B_START) r &= ~0x08;
        return r;
    }
    if (a == 0xC320) {                            // IN1: giocatore 1
        const uint8_t k = bt_get_buttons();
        uint8_t r = 0xFF;
        if (k & B_LEFT)  r &= ~0x01;
        if (k & B_RIGHT) r &= ~0x02;
        if (k & B_UP)    r &= ~0x04;
        if (k & B_DOWN)  r &= ~0x08;
        if (k & B_FIRE)  r &= ~0x10;
        return r;
    }
    if (a == 0xC340) return 0xFF;                 // IN2: giocatore 2
    if (a == 0xC360) return TIMEPLT_DSW1;
    return 0x00;
}

static void tp_wr(uint16_t a, uint8_t v)
{
    if (current_cpu == 1) {
        if (a >= 0x3000 && a <= 0x3FFF) { snd_ram[a & 0x3FF] = v; return; }
        if ((a & 0xF000) == 0x4000) {             // AY#1 dato
            const uint8_t reg = ay_addr[0] & 0x0F;
            ay_regs[0][reg] = v;
            if (reg < 14) ay_write_reg(0, reg, v);
            return;
        }
        if ((a & 0xF000) == 0x5000) { ay_addr[0] = v & 0x0F; return; }
        if ((a & 0xF000) == 0x6000) {             // AY#2 dato
            const uint8_t reg = ay_addr[1] & 0x0F;
            ay_regs[1][reg] = v;
            if (reg < 14) ay_write_reg(1, reg, v);
            return;
        }
        if ((a & 0xF000) == 0x7000) { ay_addr[1] = v & 0x0F; return; }
        return;                                   // filtri RC a 0x8000+: ignorati
    }

    if (a >= 0xA000 && a <= 0xA3FF) { memory[MEM_COLORRAM + (a & 0x3FF)] = v; return; }
    if (a >= 0xA400 && a <= 0xA7FF) { memory[MEM_VIDEORAM + (a & 0x3FF)] = v; return; }
    if (a >= 0xA800 && a <= 0xAFFF) { memory[MEM_WORKRAM + (a & 0x7FF)] = v; return; }
    if ((a & 0xFC00) == 0xB000)     { memory[MEM_SPRITES0 + (a & 0xFF)] = v; return; }
    if ((a & 0xFC00) == 0xB400)     { memory[MEM_SPRITES1 + (a & 0xFF)] = v; return; }
    if (a == 0xC000) { soundlatch = v; return; }
    if (a == 0xC200) return;                      // watchdog

    if (a >= 0xC300 && a <= 0xC30F) {             // latch LS259
        const uint8_t sel = (a >> 1) & 0x07, val = v & 1;
        switch (sel) {
            case 0: nmi_enable = val; break;
            case 2: if (val && !snd_irq_last) snd_irq_pending = 1; snd_irq_last = val; break;
            case 4: video_enable = val; break;
            default: break;                       // flip, mute, contagettoni
        }
        return;
    }
}

static uint8_t tp_in(uint16_t p)          { (void)p; return 0x00; }
static void    tp_out(uint16_t p, uint8_t v) { (void)p; (void)v; }

static const Z80Bus TP_BUS = { tp_rd, tp_wr, tp_in, tp_out, tp_op };

// ============================================================ disegno
// ⛔⛔ Come su 1942: le tabelle di colore vengono dal display **SPI** dello
// SPINNERINO e sono BYTE-SWAPPED. Il pannello DSI le vuole native.
#define COL(c) ((uint16_t)__builtin_bswap16((uint16_t)(c)))

static void blit_tile_cat(short row, char col, signed char cat_filter)
{
    if (row < 2 || row >= 34) return;

    const uint16_t addr = tileaddr[row][col];
    const uint8_t vram = memory[MEM_VIDEORAM + addr];
    const uint8_t cram = memory[MEM_COLORRAM + addr];

    const uint8_t category = (cram & 0x10) >> 4;
    if (cat_filter >= 0 && category != (uint8_t)cat_filter) return;

    const uint16_t code = vram + ((cram & 0x20) << 3);
    const uint8_t color = cram & 0x1F;
    // ⭐⭐⭐ 2026-10-03 — LA CAUSA DELLO SPARO DOPPIO. MAME: `TILE_FLIPYX(attr >> 6)`
    // = bit6 flipX, bit7 flipY nel quadro ORIZZONTALE. Il convertitore RUOTA i
    // caratteri di 90 (portrait[py][px] = landscape[7-px][py]), quindi qui
    // **bit6 -> flip VERTICALE, bit7 -> flip ORIZZONTALE**. Prima era il contrario.
    // I proiettili del giocatore sono CARATTERI a coppie (celle affiancate, bit7
    // acceso a sinistra perche' i due puntini combacino sul bordo): con l'asse
    // sbagliato uscivano 4 colonne (x 104/111/112/119), cosi' UNA (111-112).
    // Provato sul banco su 70 quadri: cambia SOLO la colonna degli spari.
    const uint8_t flip_x = (cram >> 7) & 1, flip_y = (cram >> 6) & 1;

    const uint16_t *tile = timeplt_tilemap[code];
    const uint16_t *colors = timeplt_char_colormap[color];
    uint16_t *ptr = rt + 8 * col;

    for (char r = 0; r < 8; r++, ptr += (TP_W - 8)) {
        const int src_r = flip_y ? (7 - r) : r;
        uint16_t pix = tile[src_r];
        if (flip_x) {
            for (char c = 0; c < 8; c++)
                ptr[c] = COL(colors[(pix >> ((7 - c) * 2)) & 3]);
            ptr += 8;
        } else {
            for (char c = 0; c < 8; c++, pix >>= 2) { *ptr = COL(colors[pix & 3]); ptr++; }
        }
    }
}

// Sprite TRASPOSTI: i dati sono in orientamento landscape (il convertitore non
// li pre-ruota), quindi la rotazione la fa questo ciclo — riga della ROM ->
// colonna dello schermo (15-r), colonna della ROM -> riga.
static void blit_sprite(short row, uint8_t s)
{
    const unsigned long *spr_data = timeplt_spritemap[sprite[s].flags & 3][sprite[s].code];
    const uint16_t *colors = timeplt_sprite_colormap[sprite[s].color];

    const int spr_x = sprite[s].x, spr_y = sprite[s].y;
    const int row_start = 8 * row;
    const int y_begin = (spr_y > row_start) ? spr_y : row_start;
    const int y_end   = ((spr_y + 15) < (row_start + 7)) ? (spr_y + 15) : (row_start + 7);
    if (y_begin > y_end) return;

    for (int r = 0; r < 16; r++) {
        const int screen_x = spr_x + 15 - r;
        if (screen_x < 0 || screen_x >= TP_W) continue;
        const unsigned long row_data = spr_data[r];
        for (int screen_y = y_begin; screen_y <= y_end; screen_y++) {
            const int c = screen_y - spr_y;
            const uint8_t px = (row_data >> (c * 2)) & 3;
            if (px) rt[(screen_y - row_start) * TP_W + screen_x] = COL(colors[px]);
        }
    }
}

// Ordine di MAME: tile categoria 0 -> sprite -> tile categoria 1. Le tile di
// categoria 1 stanno SOPRA gli sprite: senza questo il «© KONAMI 1982» del
// titolo compare doppio (difetto gia' pagato, vedi [[timeplt]]).
static void render_strip(short row)
{
    if (row <= 1 || row >= 34) return;
    for (char col = 0; col < 28; col++) blit_tile_cat(row, col, 0);
    for (uint8_t s = 0; s < active_sprites; s++)
        if ((sprite[s].y < 8 * (row + 1)) && ((sprite[s].y + 16) > 8 * row))
            blit_sprite(row, s);
    for (char col = 0; col < 28; col++) blit_tile_cat(row, col, 1);
}

// ⭐ ANTI-FLICKER PER SLOT. Time Pilot fa lampeggiare alcuni sprite (le nuvole)
// a quadri alterni: a 30 fps non si nota, a 60 si vede. Uno slot spento in
// questo quadro ma valido di recente viene ridisegnato dall'ultimo valido.
// Non tocca il multiplex a due passate: e' in piu'.
static void extract_sprites(const uint8_t *bank0, const uint8_t *bank1, int pass)
{
    Sprite  *slot_spr = tp_slot_spr[pass];
    uint8_t *slot_age = tp_slot_age[pass];

    int slot = 0;
    for (int offs = 0x3E; offs >= 0x10; offs -= 2, slot++) {
        bool valid_now = false;
        Sprite spr = {};

        const uint8_t sx_raw = bank0[offs];
        const uint8_t sy_raw = bank1[offs + 1];
        const uint8_t code   = bank0[offs + 1];
        const uint8_t attr   = bank1[offs];

        const uint8_t color = attr & 0x3F;
        const uint8_t flipx = (~attr >> 6) & 1;
        const uint8_t flipy = (attr >> 7) & 1;

        const int sy = 241 - sy_raw;
        if (sy > -16 && sy < 256) {
            spr.x = (short)((int)sy_raw - 17);
            spr.y = (short)((int)sx_raw + 16);
            spr.code = code;
            spr.color = color;
            spr.flags = (uint8_t)((flipy ? 1 : 0) | (flipx ? 2 : 0));
            if ((spr.y > -16) && (spr.y < 304) && (spr.x > -16) && (spr.x < TP_W))
                valid_now = true;
        }

        if (valid_now) {
            slot_spr[slot] = spr;
            slot_age[slot] = 0;
            if (active_sprites < 128) sprite[active_sprites++] = spr;
        } else if (slot_age[slot] < TP_SPRITE_PERSIST) {
            // Slot spento in questo quadro ma valido di recente -> si ridisegna
            // l'ultimo valido (contrasta il lampeggio a quadri alterni).
            // ⚠️ Qui c'era un mio controllo «non ridisegnare se lo stesso sprite
            // e' gia' a schermo vicino», messo per lo sparo doppio: **provato e
            // REVOCATO**, non cambiava niente (l'harness contava zero fantasmi)
            // e lo sparo doppio e' rimasto identico.
            slot_age[slot]++;
            if (active_sprites < 128) sprite[active_sprites++] = slot_spr[slot];
        }    }
}

// ⛔⛔ La barra del volume va nella BANDA NERA del pannello, non dentro il
// gioco: su uno schermo ruotato «in alto sul display» non e' «in alto in fb».
// Stessa funzione e stesse misure assolute di Xevious e 1942.
static void tp_vol_bar_pannello(void)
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

static void tp_render(void)
{
    active_sprites = 0;
    if (video_enable) {
        // ⚠️⚠️ DUE PASSATE, com'e' nel porting SPINNERINO. **NON ridurle a una
        // sola**: e' stato provato il 2026-08-14 seguendo `draw_sprites()` di
        // MAME (che di passata ne fa una) e il referto e' stato netto —
        // *«stesso identico problema dello sparo e hai peggiorato le nuvole»*.
        // Cioe': lo sparo doppio NON viene da qui, e togliere la fotografia di
        // meta' quadro fa sparire sprite che il gioco alterna (le nuvole).
        // 👉 MAME puo' permettersi una passata sola perche' disegna al momento
        // giusto dentro il quadro; questo porting esegue il quadro tutto insieme
        // e poi disegna, quindi senza la fotografia perde cio' che stava a
        // schermo a meta'. La differenza e' l'ARCHITETTURA del porting, non il
        // driver ([[feedback_porta_non_riprogettare]]).
        // ⭐ TP_PASSATE: 0 = solo la FOTOGRAFIA di meta' quadro (il momento in
        // cui disegna MAME) · 1 = solo lo stato di fine quadro · 2 = tutte e due
        // (com'era). Serve a provarle offline senza flashare.
        // ⛔⛔⛔ NON TOCCARE: le due passate si SOMMANO, ed e' cosi' che
        // il gioco si vede bene. Provate e REVOCATE tutte e tre le alternative
        // (2026-08-14), ognuna col referto dell'utente:
        //   1. solo la fotografia di meta' quadro  -> sparo identico, nuvole peggio
        //   2. solo lo stato corrente              -> sparo identico, nuvole peggio
        //   3. corrente + fotografia solo sugli slot spenti -> sparo identico,
        //      nuvole peggio
        // 👉 Cioe' **lo sparo doppio NON viene da qui**: sopravvive a qualunque
        // combinazione delle passate. Ogni riduzione toglie solo nuvole.
        //    Il difetto e' altrove e NON e' ancora stato trovato.
        extract_sprites(multiplexBank0, multiplexBank1, 0);
        extract_sprites(&memory[MEM_SPRITES0], &memory[MEM_SPRITES1], 1);
    }
    memset(fb, 0, (size_t)TP_W * TP_H * 2);
    if (video_enable)
        for (short srow = 2; srow < 34; srow++) {
            rt = fb + (size_t)srow * 8 * TP_W;
            render_strip(srow);
        }
}

// ============================================================ audio: 2x AY-3-8910
// ⭐ AY vero (quello scritto per Mazinger Z), alimentato dalle stesse scritture
// del gioco e col clock della scheda: 14,318 MHz / 8 = 1,789773 MHz.
#define AUD_RATE    PCE_SAMPLERATE
#define AY_CLOCK    1789773
#define AUD_CHUNK   64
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
    if (reg == 13) {
        A.env_ph = 0; A.env_stop = false;
        A.env_dir = (val & 0x04) ? +1 : -1;
        A.env_pos = (val & 0x04) ? 0 : 15;
    }
}

static void ay_render_add(AY &A, int32_t *dst, int n)
{
    const float step  = A.clock / 8.0f  / (float)AUD_RATE;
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

static void tp_audio_init(void)
{
    ay_buf  = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_INTERNAL);
    aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!ay_buf || !aud_out) return;
    ay_reset_chip(ay[0]); ay_reset_chip(ay[1]);
    audio_pce_begin();
    audio_ok = true;
}

// un blocco: e' il pezzo che l'harness chiama direttamente per il WAV
static void tp_audio_block(void)
{
    memset(ay_buf, 0, AUD_CHUNK * sizeof(int32_t));
    ay_render_add(ay[0], ay_buf, AUD_CHUNK);
    ay_render_add(ay[1], ay_buf, AUD_CHUNK);
    for (int i = 0; i < AUD_CHUNK; i++) {
        int v = ay_buf[i] * AY_GAIN_NUM / AY_GAIN_DEN;
        if (v >  32767) v =  32767;
        if (v < -32768) v = -32768;
        aud_out[i * 2] = aud_out[i * 2 + 1] = (int16_t)v;    // gli AY sono MONO
    }
    audio_pce_write(aud_out, AUD_CHUNK);
}

static void tp_audio_task(void *arg) { (void)arg; for (;;) tp_audio_block(); }

// ============================================================ scala + blit
static void tp_scale(void)
{
#if TP_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};
        op.in.buffer          = fb;
        op.in.pic_w           = TP_W; op.in.pic_h   = TP_H;
        op.in.block_w         = TP_W; op.in.block_h = TP_H;
        op.in.block_offset_x  = 0;    op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? TP_OX : 0;
        op.out.block_offset_y = direct ? TP_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = TP_ROT_PPA;
#if TP_PANNELLO_GIRATO
        op.scale_x            = (float)GH / (float)TP_W;   // 2,625
        op.scale_y            = (float)GW / (float)TP_H;   // 2,625
#else
        op.scale_x            = (float)GW / (float)TP_W;
        op.scale_y            = (float)GH / (float)TP_H;
#endif
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) { ppa_direct = direct; return; }
        ppa_ok = false;
    }
#endif
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)TP_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)TP_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)y * ystep) >> 16) * TP_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void tp_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(TP_OX, TP_OY, TP_OX + GW, TP_OY + GH, gamebuf);
}

// ============================================================ esecuzione CPU
// Trascritto alla lettera. ⚠️ Il ciclo e' di **1280 giri**, non INST_PER_FRAME:
// con meno, il contatore di riga non arriva ai valori alti su cui la CPU
// principale fa attesa attiva, e il gioco si blocca. E' scritto cosi' nel
// sorgente ed e' un numero gia' pagato: non si tocca.
static void tp_run_frame(void)
{
    multiplexUsed = 0;
    multiplexUsedCopy = 0;
    scanline_counter = 0;

    for (int i = 0; i < 1280; i++) {
        current_cpu = 0;
        StepZ80(&cpu[0]); StepZ80(&cpu[0]); StepZ80(&cpu[0]); StepZ80(&cpu[0]);

        current_cpu = 1;
        StepZ80(&cpu[1]); snd_icnt++;
        StepZ80(&cpu[1]); snd_icnt++;

        if ((i % 5) == 0) scanline_counter++;

        if (snd_irq_pending && (cpu[1].IFF & IFF_1)) {
            IntZ80(&cpu[1], INT_RST38);
            snd_irq_pending = 0;
        }

        // fotografia della sprite RAM alla prima lettura del contatore di riga
        if (multiplexUsed && !multiplexUsedCopy) {
            multiplexUsedCopy = 1;
            memcpy(multiplexBank0, &memory[MEM_SPRITES0], 0x100);
            memcpy(multiplexBank1, &memory[MEM_SPRITES1], 0x100);
        }
    }

    if (!multiplexUsed) {
        memset(multiplexBank0, 0, sizeof(multiplexBank0));
        memset(multiplexBank1, 0, sizeof(multiplexBank1));
    }

    if (nmi_enable) {
        current_cpu = 0;
        IntZ80(&cpu[0], INT_NMI);
    }
}

// ============================================================ task
static void tp_task(void *arg)
{
    (void)arg;
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)TP_W * TP_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();

    memory  = (uint8_t *)heap_caps_calloc(1, MEM_SIZE, MALLOC_CAP_INTERNAL);
    snd_ram = (uint8_t *)heap_caps_calloc(1, SNDRAM_SIZE, MALLOC_CAP_INTERNAL);
    if (!memory || !snd_ram) esp_restart();

    memset(ay_regs, 0, sizeof(ay_regs));
    memset(tp_slot_age, 0xFF, sizeof(tp_slot_age));   // nessuno slot "recente"
    ay_addr[0] = ay_addr[1] = 0;
    nmi_enable = video_enable = 0;
    snd_irq_pending = snd_irq_last = 0;
    snd_icnt = 0; soundlatch = 0;

#if TP_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    z80_bus_set(&TP_BUS);
    for (int i = 0; i < 2; i++) {
        current_cpu = i;
        ResetZ80(&cpu[i]);
        cpu[i].IAutoReset = 1;
        cpu[i].TrapBadOps = 0;
    }
    current_cpu = 0;

    bt_input_begin();

    // ⛔⛔⛔ L'AUDIO PRIMA DEL FRAMEBUFFER ([[feedback_audio_muto_e_ram_interna]])
    tp_audio_init();
    if (audio_ok) {
        if (xTaskCreatePinnedToCore(tp_audio_task, "tp_audio", 4096,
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

        tp_run_frame();
        tp_render();
        tp_scale();
        tp_flush();
        if (ppa_direct) tp_vol_bar_pannello();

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

void timeplt_start(void)
{
    xTaskCreatePinnedToCore(tp_task, "timeplt", 16384, nullptr, 5, nullptr, 1);
}

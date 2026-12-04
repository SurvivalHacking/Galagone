// ============================================================================
// mpatrol.cpp — MOON PATROL (Irem 1982) sul CABINATONE, menu GIOCHI ARCADE.
//
// Driver: MAME `src/mame/irem/m52.cpp` + `irem.cpp` (scheda sonora), letti alla
// FONTE:
//   GAME(1982, mpatrol, 0, m52, mpatrol, m52_state, empty_init, ROT0, "Irem",
//        "Moon Patrol", MACHINE_SUPPORTS_SAVE)
//   Z80 a 18,432 MHz / 6 = 3,072 MHz
//   screen.set_raw(18.432 MHz / 3, 384, 136, 376, 282, 22, 274)
//     -> area visibile X 136..375, Y 22..273 = **240x252**, ROT0 (ORIZZONTALE)
//     -> 6.144.000 / (384 x 282) = **56,74 Hz**, quadro di **17.625 us**,
//        **54.144 cicli** di Z80 (384 x 282 / 2)
//   IRQ0 a inizio vblank (irq0_line_hold)
//   Suono IREM_M52_SOUNDC_AUDIO: M6803 a 3,579545 MHz (894.886 Hz interni) +
//     2x AY-3-8910 a 3,579545/4 + un MSM5205 a 384 kHz, il cui VCK e' l'NMI del
//     M6803. Mappa `m52_small_sound_map` (maschera 0x7FFF): ADPCM 0000-0FFF,
//     conferma dell'IRQ 1000-1FFF, ROM 2000-7FFF (mp-s1.1a a 7000 = F000).
//
// ⭐ Il GUSCIO (SD, PPA, task, accumulatore, stato in una struct) e' quello di
// GALAXIAN / MOON CRESTA; la CPU sonora e i due AY «veri» (a /16) vengono da
// `motorace.cpp`, che gira sul cabinato. La scheda video e' trascritta da
// `m52.cpp`: il porting SPINNERINO (da FULL33) NON e' la fonte qui, e per tre
// motivi scritti:
//   1) usava la mappa sonora di MotoRace (conferma a 0x0800): quella di Moon
//      Patrol e' la «small» (conferma a 0x1000) — e per rimediare si era
//      inventato dei suoni a «trigger» sui comandi 0x01/0x03/0x18/0x1F;
//   2) girava a 60 Hz e a numero di istruzioni: il quadro vero e' 56,74 Hz;
//   3) ridisegnava gli sprite «spenti» del quadro prima (anti-lampeggio):
//      qui il quadro e' quello di MAME ([[feedback_flicker_intenzionale_60hz]]).
//
// ⛔⛔⛔ NESSUNO STATO GLOBALE: tutto sta in `MpStato`, allocata quando il gioco
// parte ([[feedback_pce_lento_globali_soglia_vram]]).
// ============================================================================
#pragma GCC optimize("O2")

#include <Arduino.h>
#include "lingua.h"   // TR(): scritta di caricamento in italiano / inglese
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_cache.h"
#if __has_include("driver/ppa.h")
  #include "driver/ppa.h"
  #define MP_HAS_PPA 1
#else
  #define MP_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "audio_pce.h"
#include "sd_rom.h"
#include "font8x8.h"
#include "mpatrol.h"

extern "C" {
#include "cpus/z80/Z80.h"
#include "cpus/m6803/m6803.h"
}
#include "z80_bus.h"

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
// ⭐ Quadro ORIZZONTALE 240x252, monitor DRITTO (menu ARCADE). Il tubo e' 4:3,
// quindi il pixel NON e' quadro: si scala in 4:3 dentro i 600 px del pannello.
// Il PPA vuole fattori multipli di 1/16 ([[ppa_srm_ordine_operazioni]]):
//   altezza 252 x 36/16 = 567  (252 x k/16 e' intero solo per k multiplo di 4,
//                               e 40/16 darebbe 630 > 600)
//   larghezza 240 x 50/16 = 750 -> 750/567 = 1,323 contro 1,333 (-0,8%)
#define MP_W   240
#define MP_H   252
#define GW     750
#define GH     567
#define MP_OX  ((LCD_H_RES - GW) / 2)
#define MP_OY  ((LCD_V_RES - GH) / 2)

// 1.000.000 x 384 x 282 / 6.144.000 = 17.625 us esatti; 54.144 cicli di Z80.
#define FRAME_US      17625
#define MP_CYC_FRAME  54144

// Il raster di MAME: la prima colonna e la prima riga visibili.
#define MP_X0  136
#define MP_Y0  22

// ⭐⭐ DECISI DAL BANCO contro lo screenshot di MAME, non dedotti:
//   MP_TX_DY    riga del tilemap che sta sulla prima riga visibile
//               (set_scrolldy(16,16) con l'area visibile da 22: 22-16 = 6)
//   MP_BG_PIANI_MAME  1 = il bit dei piani dei fondali come la regola di
//               gfx.cpp (lo fa il convertitore); 0 = come il porting SPINNERINO
#ifndef MP_TX_DY
#define MP_TX_DY 6
#endif
// Correzione dei fondali rispetto a draw_background() (0 = come il driver).
#ifndef MP_BG_DX
#define MP_BG_DX 0
#endif
#ifndef MP_BG_DY
#define MP_BG_DY 0
#endif

// DIP, dai default di INPUT_PORTS_START( mpatrol ) + IREM_Z80_COINAGE_TYPE_1:
//   DSW1 = 0x02 (3 vite) | 0x0C (bonus 10/30/50 mila) | 0xF0 (1 gettone 1 credito)
//   DSW2 = tutto «off» (attivi bassi) tranne il bit 1 = 0 (mobile verticale...
//          cioe' UPRIGHT) -> 0xFD
#define MP_DSW1 0xFE
#define MP_DSW2 0xFD

// La RAM emulata in un blocco solo.
#define MP_MEM_VRAM   0x0000    // 8000-83FF  codici dei caratteri
#define MP_MEM_CRAM   0x0400    // 8400-87FF  attributi
#define MP_MEM_SPR    0x0800    // C800-CBFF  sprite (specchio a CC00)
#define MP_MEM_WRAM   0x0C00    // E000-E7FF  RAM di lavoro
#define MP_MEM_SIZE   0x1400

// I dati dalla SD (romconv_mpatrol.py)
#define MP_ROM_SIZE   0x4000
#define MP_SND_SIZE   0x1000
#define MP_TX_SIZE    (512 * 8 * 2)
#define MP_SP_SIZE    (128 * 16 * 2 * 4)
#define MP_BG_SIZE    (3 * 256 * 128)
#define MP_PAL_SIZE   ((512 + 12 + 256) * 2 + 256)

// Il gettone deve restare attivo per 19 quadri per essere contato (commento
// di `INPUT_PORTS_START( m52 )`): se ne tengono 20.
#define MP_COIN_QUADRI 20

// ---------------------------------------------------------------- audio: costanti
#define AUD_RATE     PCE_SAMPLERATE          // 32 kHz
#define AUD_CHUNK    64
#define SND_CLOCK    894886                  // 3,579545 MHz / 4: il M6803 e gli AY
#define AY_CLOCK     894886
#define AY_GAIN_NUM  1
#define AY_GAIN_DEN  3
#ifndef MSM_GAIN
#define MSM_GAIN     2                       // campione MSM (12 bit) x16 x GAIN / 4
#endif

// Aggancio per il banco offline: vuoto nel firmware (zero byte, zero cicli).
#ifndef MP_SPIA_AY
#define MP_SPIA_AY(chip, reg, val) do { } while (0)
#endif

struct AY {
    uint8_t  reg[16];
    float    phase[3], noise_ph, env_ph;
    uint32_t lfsr;
    uint8_t  noise_bit;
    int      env_pos, env_dir;
    bool     env_stop;
    float    clock;
};

// ⛔⛔⛔ TUTTO lo stato del gioco (vedi la testata).
struct MpStato {
    Z80       cpu;
    uint8_t  *memory;
    uint8_t  *rom;              // 16 KB   PSRAM
    uint8_t  *snd;              //  4 KB   RAM interna (la legge il M6803 a ogni fetch)
    uint16_t *tx;               //  8 KB   RAM interna
    uint32_t *sp;               // 16 KB   RAM interna
    uint8_t  *bg;               // 96 KB   PSRAM (una lettura per pixel di fondale)
    uint16_t *tx_pal, *bg_pal, *sp_pal;
    uint8_t  *sp_trasp;
    uint8_t  *pal_blocco;       // il blocco letto da SD, che le quattro tabelle indicano
    uint16_t *fb, *gamebuf;
    size_t    fb_sz, gb_sz;

    // registri video (porte di I/O)
    uint8_t   fg_scroll;
    uint8_t   bgxpos[2], bgypos[2], bgcontrol;

    // ingressi
    bool      coin_prec;
    int       coin_quadri;
    int       volbar_ultimo;

#if MP_HAS_PPA
    ppa_client_handle_t ppa;
    bool      ppa_ok;
#endif
    bool      ppa_direct;
    void     *panel_fb;

    // --- scheda sonora: vive sul task AUDIO (core 0) ---
    // ⚠️ ATTRAVERSA I DUE CORE solo con byte e contatori `volatile`, come CABAL:
    // il Z80 (core 1) scrive il latch e incrementa `irq_richieste`; il task
    // audio confronta con la sua copia. Niente lock, nessun comando perso.
    volatile uint8_t  latch;
    volatile uint32_t irq_richieste;
    uint32_t  irq_viste;
    bool      irq_linea;        // la linea IRQ del M6803: di LIVELLO
    m6803_state snd_cpu;
    uint8_t   port1, port2;
    uint8_t   ay_addr[2];
    AY        ay[2];
    // MSM5205
    int16_t   msm_diff[49 * 16];
    int       msm_signal, msm_step;
    uint8_t   msm_data, msm_mode;   // playmode (0..7) scritto dalla porta B dell'AY 45M
    bool      msm_reset;
    uint32_t  msm_acc;              // accumulatore del VCK in cicli del M6803
    uint32_t  cyc_frac;             // resto dei cicli del M6803 per campione
    int       snd_debito;           // cicli gia' eseguiti oltre il dovuto
    // contatori per il banco
    uint32_t  n_ay_write, n_adpcm_write, n_nmi, n_irq_ack;

    int32_t   hp_x, hp_y;           // passa-alto d'uscita (il condensatore della scheda)

    bool      audio_ok;
    int32_t  *ay_buf;
    int16_t  *aud_out;
    int       run_resto;
};
static MpStato *ms = nullptr;

#define cpu        (ms->cpu)
#define memory     (ms->memory)
#define fb         (ms->fb)
#define gamebuf    (ms->gamebuf)
#define fb_sz      (ms->fb_sz)
#define gb_sz      (ms->gb_sz)
#if MP_HAS_PPA
#define ppa        (ms->ppa)
#define ppa_ok     (ms->ppa_ok)
#endif
#define ppa_direct (ms->ppa_direct)
#define panel_fb   (ms->panel_fb)
#define audio_ok   (ms->audio_ok)

static void msm_tabelle(void);

// Alloca e azzera lo stato. La usano il task E il banco offline.
static bool mp_stato_nuovo(void)
{
    ms = (MpStato *)heap_caps_calloc(1, sizeof(MpStato), MALLOC_CAP_INTERNAL);
    if (!ms) ms = (MpStato *)heap_caps_calloc(1, sizeof(MpStato), MALLOC_CAP_SPIRAM);
    if (!ms) return false;
    ms->volbar_ultimo = -2;
    ms->msm_mode = 4;                       // S96_4B: il default del driver (4 kHz)
    ms->irq_linea = true;                   // device_reset: ASSERT_LINE
    msm_tabelle();
    return true;
}

// ---------------------------------------------------------------- bus Z80
// `main_map` + `main_portmap` di m52.cpp. Non mappato = 0x00 (la mappa non
// dichiara `unmap_value_high`).
static uint8_t mp_rd(uint16_t a)
{
    if (a < 0x4000) return ms->rom[a];
    if (a >= 0x8000 && a <= 0x83FF) return memory[MP_MEM_VRAM + (a & 0x3FF)];
    if (a >= 0x8400 && a <= 0x87FF) return memory[MP_MEM_CRAM + (a & 0x3FF)];
    if (a >= 0x8800 && a <= 0x8FFF) {       // protection_r (specchio 0x07FF)
        int pc = 0;
        for (int t = ms->bgxpos[0] & 0x7F; t; t >>= 1) pc += t & 1;
        return (uint8_t)(pc ^ (ms->bgxpos[0] >> 7));
    }
    if ((a & 0xF800) == 0xD000) {           // specchio 0x07F8
        const uint8_t k = bt_get_buttons();
        switch (a & 7) {
        case 0: {                            // IN0 — attivi BASSI
            uint8_t v = 0xFF;
            if (k & B_START)          v &= (uint8_t)~0x01;
            if (ms->coin_quadri > 0)  v &= (uint8_t)~0x08;
            return v;
        }
        case 1: {                            // IN1
            uint8_t v = 0xFF;
            if (k & B_RIGHT)            v &= (uint8_t)~0x01;
            if (k & B_LEFT)             v &= (uint8_t)~0x02;
            if (k & (B_UP | B_EXTRA))   v &= (uint8_t)~0x20;   // BUTTON2 = salto
            if (k & B_FIRE)             v &= (uint8_t)~0x80;   // BUTTON1 = sparo
            return v;
        }
        case 2: return 0xFF;                 // IN2 (giocatore 2)
        case 3: return MP_DSW1;
        case 4: return MP_DSW2;
        default: return 0x00;
        }
    }
    if (a >= 0xE000 && a <= 0xE7FF) return memory[MP_MEM_WRAM + (a & 0x7FF)];
    return 0x00;                            // anche la RAM sprite: e' «writeonly»
}

static void mp_wr(uint16_t a, uint8_t v)
{
    if (a >= 0x8000 && a <= 0x83FF) { memory[MP_MEM_VRAM + (a & 0x3FF)] = v; return; }
    if (a >= 0x8400 && a <= 0x87FF) { memory[MP_MEM_CRAM + (a & 0x3FF)] = v; return; }
    if (a >= 0xC800 && a <= 0xCFFF) { memory[MP_MEM_SPR + (a & 0x3FF)] = v; return; }
    if ((a & 0xF800) == 0xD000) {           // specchio 0x07FC
        if ((a & 3) == 0) {                 // irem_audio_device::cmd_w
            ms->latch = v;
            if ((v & 0x80) == 0) ms->irq_richieste++;
        }
        // (a & 3) == 1: flipscreen_w + contamonete. Il mobile e' dritto
        // (DSW2 bit 0 = 1): il gioco non capovolge, e il flip non si applica.
        return;
    }
    if (a >= 0xE000 && a <= 0xE7FF) { memory[MP_MEM_WRAM + (a & 0x7FF)] = v; return; }
}

static uint8_t mp_in(uint16_t p) { (void)p; return 0x00; }
static void    mp_out(uint16_t p, uint8_t v)
{
    switch (p & 0xE0) {                     // global_mask 0xFF, specchi 0x1F
    case 0x00: ms->fg_scroll = v; break;    // scroll_w
    case 0x40: ms->bgxpos[0] = v; break;
    case 0x60: ms->bgypos[0] = v; break;
    case 0x80: ms->bgxpos[1] = v; break;
    case 0xA0: ms->bgypos[1] = v; break;
    case 0xC0: ms->bgcontrol = v; break;
    default: break;
    }
}

static const Z80Bus MP_BUS = { mp_rd, mp_wr, mp_in, mp_out, mp_rd };

// ---------------------------------------------------------------- esecuzione
static void mp_run_frame(void)
{
    // il gettone: almeno MP_COIN_QUADRI quadri attivo dal fronte di pressione
    const bool coin_now = (bt_get_buttons() & B_COIN) != 0;
    if (coin_now && !ms->coin_prec) ms->coin_quadri = MP_COIN_QUADRI;
    else if (ms->coin_quadri > 0) ms->coin_quadri--;
    if (coin_now && ms->coin_quadri < 1) ms->coin_quadri = 1;
    ms->coin_prec = coin_now;

    // ⭐ A cicli veri, col resto risommato; IRQ0 a inizio vblank.
    ms->run_resto = ExecZ80(&cpu, MP_CYC_FRAME + ms->run_resto);
    IntZ80(&cpu, INT_IRQ);
}

// ---------------------------------------------------------------- disegno
// screen_update() di m52.cpp, in coordinate VISIBILI (px 0..239, py 0..251):
// raster X = px + 136, Y = py + 22.
static void mp_draw_background(int xpos, int ypos, int image)
{
    // draw_background(): xpos += 124, ypos += 16; l'immagine 256x128 si disegna
    // in xpos e in xpos-256 (quindi X - xpos si legge modulo 256), e sotto si
    // riempie per altre 128 righe col pen 3 del fondale (m_do_bg_fills).
    const uint8_t  *img = ms->bg + (size_t)image * 256 * 128;
    const uint16_t *pal = ms->bg_pal + image * 4;
    const int dx = MP_X0 - (xpos + 124) + MP_BG_DX;
    const int dy = MP_Y0 - (ypos + 16) + MP_BG_DY;
    for (int py = 0; py < MP_H; py++) {
        const int by = py + dy;
        uint16_t *riga = fb + (size_t)py * MP_W;
        if (by >= 0 && by < 128) {
            const uint8_t *src = img + by * 256;
            for (int px = 0; px < MP_W; px++) {
                const uint8_t p = src[(px + dx) & 255];
                if (p) riga[px] = pal[p];
            }
        } else if (by >= 128 && by < 256) {
            const uint16_t c = pal[3];
            for (int px = 0; px < MP_W; px++) riga[px] = c;
        }
    }
}

// Il tilemap 32x32 di caratteri: righe di tile 0..6 OPACHE (TILE_FORCE_LAYER0),
// le altre col pen 0 trasparente. `set_scroll_rows(4)`: le tre fasce alte hanno
// scroll 255, l'ultima (righe 192..255 del tilemap) `-(scroll+1)`; con
// `set_scrolldx(127)` la colonna del tilemap e' X + scroll - 127.
static void mp_draw_tx(void)
{
    const uint8_t *vram = memory + MP_MEM_VRAM;
    const uint8_t *cram = memory + MP_MEM_CRAM;
    for (int py = 0; py < MP_H; py++) {
        const int ty = (py + MP_TX_DY) & 255;
        const int trow = ty >> 3, tr = ty & 7;
        const bool opaca = (trow <= 6);
        const int sc = ((ty >> 6) == 3) ? -(ms->fg_scroll + 1) : 255;
        uint16_t *riga = fb + (size_t)py * MP_W;
        for (int px = 0; px < MP_W; px++) {
            const int tx_x = (px + MP_X0 + sc - 127) & 255;
            const int idx = trow * 32 + (tx_x >> 3);
            const uint8_t col = cram[idx];
            const int code = vram[idx] | ((col & 0x80) << 1);
            const int pix = (ms->tx[code * 8 + tr] >> (2 * (tx_x & 7))) & 3;
            if (pix || opaca) riga[px] = ms->tx_pal[(col & 0x7F) * 4 + pix];
        }
    }
}

// draw_sprites(): quattro gruppi da 16, dal 0x3C al 0xFC; dentro ogni gruppo
// dall'ultimo al primo. Colore: 6 bit nel registro, ma la gfx ne ha 16
// (`color % total_colors`). Trasparente il pen che punta al colore indiretto 0.
static void mp_draw_sprites(void)
{
    const uint8_t *sr = memory + MP_MEM_SPR;
    for (int init = 0x3C; init <= 0xFC; init += 0x40) {
        for (int offs = init; offs >= (init & 0xC0); offs -= 4) {
            const int sy = 257 - sr[offs];
            const int color = (sr[offs + 1] & 0x3F) & 15;
            const bool flipx = (sr[offs + 1] & 0x40) != 0;
            const bool flipy = (sr[offs + 1] & 0x80) != 0;
            const int code = sr[offs + 2] & 127;
            const int sx = sr[offs + 3] + 129;
            const int x0 = sx - MP_X0, y0 = sy - MP_Y0;
            if (x0 <= -16 || x0 >= MP_W || y0 <= -16 || y0 >= MP_H) continue;
            const uint32_t *g = ms->sp + (size_t)code * 32;
            const uint16_t *pal = ms->sp_pal + color * 8;
            const uint8_t  *tr  = ms->sp_trasp + color * 8;
            for (int y = 0; y < 16; y++) {
                const int py = y0 + y;
                if (py < 0 || py >= MP_H) continue;
                const int ry = flipy ? 15 - y : y;
                const uint32_t w0 = g[ry * 2], w1 = g[ry * 2 + 1];
                uint16_t *riga = fb + (size_t)py * MP_W;
                for (int x = 0; x < 16; x++) {
                    const int px = x0 + x;
                    if (px < 0 || px >= MP_W) continue;
                    const int rx = flipx ? 15 - x : x;
                    const int pen = (rx < 8) ? (int)((w0 >> (4 * rx)) & 7)
                                             : (int)((w1 >> (4 * (rx - 8))) & 7);
                    if (!tr[pen]) riga[px] = pal[pen];
                }
            }
        }
    }
}

// La barra del volume: in ALTO, dentro fb, prima della scala — come CABAL,
// l'altro gioco orizzontale di questo menu ([[feedback_barra_volume_player_autonomi]]).
static void mp_draw_vol_bar(void)
{
    if (!bt_vol_mode()) return;
    const int BW = 200, BH = 9, BX = (MP_W - BW) / 2, BY = 4;
    const int vfill = BW * bt_vol_pct() / 100;
    for (int y = 0; y < BH; y++) {
        uint16_t *row = fb + (size_t)(BY + y) * MP_W + BX;
        for (int x = 0; x < BW; x++) {
            const bool bordo = (y < 1 || y >= BH - 1 || x < 1 || x >= BW - 1);
            row[x] = bordo ? 0xFFFF : (x < vfill ? 0x07E0 : 0x2104);
        }
    }
}

static void mp_render(void)
{
    // bitmap.fill(paldata[0]) della tavolozza degli SPRITE
    const uint16_t fondo = ms->sp_pal[0];
    for (size_t i = 0; i < (size_t)MP_W * MP_H; i++) fb[i] = fondo;

    const uint8_t c = ms->bgcontrol;
    if (!(c & 0x20)) {
        if (!(c & 0x10)) mp_draw_background(ms->bgxpos[1], ms->bgypos[1], 0);   // montagne
        if (!(c & 0x02))      mp_draw_background(ms->bgxpos[0], ms->bgypos[0], 1); // colline
        else if (!(c & 0x04)) mp_draw_background(ms->bgxpos[0], ms->bgypos[0], 2); // citta'
    }
    mp_draw_tx();
    mp_draw_sprites();
    mp_draw_vol_bar();
}

// ---------------------------------------------------------------- scala/blit
static void mp_scale(void)
{
#if MP_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};      // ⚠️ SEMPRE azzerata
        op.in.buffer          = fb;
        op.in.pic_w           = MP_W;  op.in.pic_h   = MP_H;
        op.in.block_w         = MP_W;  op.in.block_h = MP_H;
        op.in.block_offset_x  = 0;     op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? MP_OX : 0;
        op.out.block_offset_y = direct ? MP_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = PPA_SRM_ROTATION_ANGLE_0;   // monitor dritto
        op.scale_x            = (float)GW / (float)MP_W;    // 750/240 = 50/16
        op.scale_y            = (float)GH / (float)MP_H;    // 567/252 = 36/16
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) { ppa_direct = direct; return; }
        ppa_ok = false;
    }
#endif
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)MP_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)MP_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)y * ystep) >> 16) * MP_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void mp_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(MP_OX, MP_OY, MP_OX + GW, MP_OY + GH, gamebuf);
}

// ============================================================ audio
// ⭐⭐ La scheda sonora IREM gira sul TASK AUDIO, a passo coi campioni: per ogni
// campione a 32 kHz si eseguono i cicli di M6803 che gli spettano (894.886 /
// 32.000 = 27,97), e il VCK del MSM5205 (= NMI) scatta al suo istante vero.
// E' la forma di CABAL, dove il Z80 sonoro vive sul task audio.

// ---- MSM5205 (msm5205.cpp: compute_tables + update_adpcm) ----------------
static void msm_tabelle(void)
{
    static const int8_t nbl2bit[16][4] = {
        { 1,0,0,0}, { 1,0,0,1}, { 1,0,1,0}, { 1,0,1,1},
        { 1,1,0,0}, { 1,1,0,1}, { 1,1,1,0}, { 1,1,1,1},
        {-1,0,0,0}, {-1,0,0,1}, {-1,0,1,0}, {-1,0,1,1},
        {-1,1,0,0}, {-1,1,0,1}, {-1,1,1,0}, {-1,1,1,1},
    };
    for (int step = 0; step <= 48; step++) {
        const int stepval = (int)floorf(16.0f * powf(11.0f / 10.0f, (float)step));
        for (int nib = 0; nib < 16; nib++)
            ms->msm_diff[step * 16 + nib] = (int16_t)(nbl2bit[nib][0] *
                (stepval   * nbl2bit[nib][1] +
                 stepval/2 * nbl2bit[nib][2] +
                 stepval/4 * nbl2bit[nib][3] +
                 stepval/8));
    }
}

static void msm_vck(void)
{
    static const int8_t index_shift[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };
    if (ms->msm_reset) {
        ms->msm_step = 0;
        ms->msm_signal = 0;
    } else {
        const int val = (ms->msm_mode & 4) ? (ms->msm_data & 15) : ((ms->msm_data & 7) << 1);
        int s = ms->msm_signal + ms->msm_diff[ms->msm_step * 16 + (val & 15)];
        if (s > 2047) s = 2047; else if (s < -2048) s = -2048;
        ms->msm_signal = s;
        int st = ms->msm_step + index_shift[val & 7];
        if (st < 0) st = 0; else if (st > 48) st = 48;
        ms->msm_step = st;
    }
    // il VCK passa per un invertitore NPN e diventa l'NMI del M6803
    m6803_nmi(&ms->snd_cpu);
    ms->n_nmi++;
}

// frequenza del VCK dal playmode: S96 = 4 kHz, S48 = 8 kHz, S64 = 6 kHz, SEX = fermo
static uint32_t msm_freq(void)
{
    switch (ms->msm_mode & 3) {
    case 0: return 384000 / 96;
    case 1: return 384000 / 48;
    case 2: return 384000 / 64;
    default: return 0;
    }
}

// ---- AY-3-8910: quello di motorace.cpp (tono a /16, provato col banco) ----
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
    MP_SPIA_AY(chip, reg, val);
    AY &A = ms->ay[chip];
    A.reg[reg] = val;
    if (reg == 13) {
        A.env_ph = 0; A.env_stop = false;
        A.env_dir = (val & 0x04) ? +1 : -1;
        A.env_pos = (val & 0x04) ? 0 : 15;
    }
    // AY 45M, porta B (registro 15): ay8910_45M_portb_w -> MSM5205
    //   bit 2-4 = playmode, bit 0 = reset
    if (chip == 0 && reg == 15) {
        ms->msm_mode  = (uint8_t)((val >> 2) & 7);
        ms->msm_reset = (val & 1) != 0;
    }
    // AY 45L, porta A (registro 14): la batteria analogica (BD/SD/OH/CH). Sulla
    // scheda M52 «soundc» MAME NON la collega (niente netlist): nemmeno qui.
}

static void ay_render_add(AY &A, int32_t *dst, int n)
{
    // ⛔⛔ IL PASSO DEL TONO E' /16, NON /8: f = clock / (16 * TP), provato col
    // banco di MotoRace ([[feedback_adattare_il_ritmo_non_le_costanti]]).
    const float step  = A.clock / 16.0f / (float)AUD_RATE;
    const float nstep = A.clock / 16.0f / (float)AUD_RATE;
    // ⛔⛔ L'INVILUPPO AVANZA DI UN PASSO OGNI 16·EP CICLI, non 256·EP: 256·EP e'
    // la durata dell'intero ciclo di 16 passi (datasheet: fE = clock/(256·EP);
    // ay8910.cpp: periodo = EP x m_step(2) sul contatore a clock/8). Con /256
    // ogni colpo di batteria durava 16 volte di piu'. MISURATO col banco
    // (`mk_mptest.py inviluppo`), non dedotto.
    const float estep = A.clock / 16.0f / (float)AUD_RATE;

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
                    // ⛔⛔ HOLD: senza «alternate» si resta sul valore d'ARRIVO della
                    // rampa (salita -> 15, discesa -> 0), con «alternate» su quello
                    // opposto. In motorace.cpp e' INVERTITO: la forma 0x09 (discesa
                    // + hold), quella della BATTERIA di Moon Patrol, finiva a 15 e
                    // restava li' = fruscio a tutto volume dopo ogni colpo.
                    else if (sh & 0x01) { A.env_pos = (sh & 0x02) ? ((A.env_dir > 0) ? 0 : 15)
                                                                  : ((A.env_dir > 0) ? 15 : 0);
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
            const bool env = (A.reg[8 + c] & 0x10) != 0;
            const int lvl = env ? A.env_pos : (A.reg[8 + c] & 0x0f);
            if (!lvl) continue;
            // ⭐ BATTERIA PIU' SECCA (richiesta utente 25/09, «solo il drum»):
            // il DAC dell'AY e' LOGARITMICO (~3 dB a gradino); la scala lineare
            // faceva perdere 20 dB a un colpo solo dopo 130 ms invece di ~60, e
            // la coda «impastava». In Moon Patrol l'inviluppo lo usano SOLO i
            // canali della batteria (misurato con la spia): la curva vera si
            // applica li', e le note a volume fisso della musica restano come
            // erano. Stesso massimo (15 -> 8190 = 15 x 546).
            static const uint16_t AY_LOG[16] = {
                0, 82, 118, 172, 251, 373, 528, 879,
                1037, 1679, 2393, 3054, 4034, 5203, 6598, 8190 };
            if ((t_on ? tone : 1) & (n_on ? A.noise_bit : 1)) out += env ? AY_LOG[lvl] : lvl * 546;
        }
        dst[i] += out;
    }
}

// ---- M6803: `m52_small_sound_map` (maschera 0x7FFF) ----------------------
static uint8_t mp_snd_read(uint16_t addr)
{
    addr &= 0x7FFF;
    if (addr >= 0x7000) return ms->snd[addr - 0x7000];   // mp-s1.1a a 0x7000
    return 0x00;                                         // resto della regione: vuoto
}

static void mp_snd_write(uint16_t addr, uint8_t val)
{
    addr &= 0x7FFF;
    if (addr < 0x1000) {                    // m52_adpcm_w: offset & 1 -> MSM #1
        if (addr & 1) { ms->msm_data = val; ms->n_adpcm_write++; }
        return;
    }
    if (addr < 0x2000) {                    // sound_irq_ack_w
        if (ms->latch & 0x80) { ms->irq_linea = false; ms->snd_cpu.irq_pending = 0; }
        ms->n_irq_ack++;
        return;
    }
}

static uint8_t mp_snd_port_read(uint8_t port)
{
    if (port == 1) {                        // m6803_port1_r: data_r dell'AY scelto
        if (ms->port2 & 0x08) {
            const uint8_t reg = ms->ay_addr[0] & 0x0F;
            if (reg == 14) return ms->latch;             // porta A dell'AY 45M = latch
            return ms->ay[0].reg[reg];
        }
        if (ms->port2 & 0x10) return ms->ay[1].reg[ms->ay_addr[1] & 0x0F];
        return 0xFF;
    }
    if (port == 2) return 0x00;             // m6803_port2_r
    return 0xFF;
}

static void mp_snd_port_write(uint8_t port, uint8_t val)
{
    if (port == 1) { ms->port1 = val; return; }
    if (port == 2) {
        // m6803_port2_w: fronte di DISCESA del bit 0 = scrittura sull'AY scelto
        if ((ms->port2 & 0x01) && !(val & 0x01)) {
            if (ms->port2 & 0x04) {
                if (ms->port2 & 0x08) ms->ay_addr[0] = ms->port1 & 0x0F;
                if (ms->port2 & 0x10) ms->ay_addr[1] = ms->port1 & 0x0F;
            } else {
                if (ms->port2 & 0x08) ay_write_reg(0, ms->ay_addr[0] & 0x0F, ms->port1);
                if (ms->port2 & 0x10) ay_write_reg(1, ms->ay_addr[1] & 0x0F, ms->port1);
                ms->n_ay_write++;
            }
        }
        ms->port2 = val;
    }
}

// Esegue `cicli` di M6803, col VCK del MSM5205 e il timer interno che avanzano
// con i cicli davvero eseguiti (il timer come in motorace.cpp).
static void mp_snd_run(int cicli)
{
    m6803_state *s = &ms->snd_cpu;
    int budget = cicli - ms->snd_debito;
    while (budget > 0) {
        // ⛔⛔⛔ la linea IRQ e' di LIVELLO: resta alzata finche' il driver non
        // conferma a 0x1000 ([[feedback_irq_di_livello_non_si_scarta]]). Il
        // core invece la cancella quando la serve: la si RIARMA qui.
        if (ms->irq_richieste != ms->irq_viste) {
            ms->irq_viste = ms->irq_richieste;
            ms->irq_linea = true;
        }
        if (ms->irq_linea) {
            if (s->wai_state) m6803_irq(s); else s->irq_pending = 1;
        }
        const int cyc = m6803_step(s);
        budget -= cyc;

        const uint16_t old_tc = s->timer_counter;
        s->timer_counter += cyc;
        if (s->timer_counter < old_tc) s->tcsr |= 0x20;
        if (old_tc <= s->timer_output_compare && s->timer_counter >= s->timer_output_compare)
            s->tcsr |= 0x40;

        const uint32_t f = msm_freq();
        if (f) {
            ms->msm_acc += (uint32_t)cyc * f;
            while (ms->msm_acc >= (uint32_t)SND_CLOCK) {
                ms->msm_acc -= (uint32_t)SND_CLOCK;
                msm_vck();
            }
        }
    }
    ms->snd_debito = -budget;
}

// un blocco: e' il pezzo che il banco chiama direttamente per il WAV
static void mp_audio_block(void)
{
    memset(ms->ay_buf, 0, AUD_CHUNK * sizeof(int32_t));
    for (int i = 0; i < AUD_CHUNK; i++) {
        // i cicli di M6803 che spettano a questo campione, col resto
        ms->cyc_frac += SND_CLOCK;
        const int c = (int)(ms->cyc_frac / AUD_RATE);
        ms->cyc_frac -= (uint32_t)c * AUD_RATE;
        mp_snd_run(c);
        ay_render_add(ms->ay[0], &ms->ay_buf[i], 1);
        ay_render_add(ms->ay[1], &ms->ay_buf[i], 1);
    }
    for (int i = 0; i < AUD_CHUNK; i++) {
        int x = ms->ay_buf[i] * AY_GAIN_NUM / AY_GAIN_DEN;
        x += (ms->msm_signal * 16 * MSM_GAIN) / 4;
        // ⛔⛔ L'uscita degli AY e' SOLO POSITIVA (livello x 546): senza questo
        // il mix gira attorno a +9.600 (misurato col banco) invece che a zero,
        // e ogni accensione/spegnimento di un canale e' un gradino di continua
        // ([[feedback_dac_unipolare_va_centrato]]). Sulla scheda lo toglie il
        // condensatore d'uscita: qui un passa-alto a un polo, ~21 Hz
        // (R = 4079/4096), che lascia passare tutta la musica.
        const int32_t y = x - ms->hp_x + (int32_t)(((int64_t)ms->hp_y * 4079) >> 12);
        ms->hp_x = x;
        ms->hp_y = y;
        int v = y;
        if (v >  32767) v =  32767;
        if (v < -32768) v = -32768;
        ms->aud_out[i * 2] = ms->aud_out[i * 2 + 1] = (int16_t)v;   // scheda MONO
    }
    // ⭐ La write BLOCCA: e' l'orologio della CPU sonora
    // ([[feedback_task_audio_indietro_watchdog]]).
    audio_pce_write(ms->aud_out, AUD_CHUNK);
}

static void mp_snd_reset(void)
{
    m6803_ext_read_fn   = mp_snd_read;
    m6803_ext_write_fn  = mp_snd_write;
    m6803_port_read_fn  = mp_snd_port_read;
    m6803_port_write_fn = mp_snd_port_write;
    ay_reset_chip(ms->ay[0]); ay_reset_chip(ms->ay[1]);
    m6803_reset(&ms->snd_cpu);
    ms->irq_linea = true;                   // device_reset: ASSERT_LINE
}

static void mp_audio_init(void)
{
    // ⛔⛔⛔ L'audio PRIMA del framebuffer ([[feedback_audio_muto_e_ram_interna]]).
    audio_pce_begin();
    ms->ay_buf  = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_INTERNAL);
    ms->aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!ms->ay_buf)  ms->ay_buf  = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_SPIRAM);
    if (!ms->aud_out) ms->aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_SPIRAM);
    audio_ok = (ms->ay_buf && ms->aud_out);
}

static void mp_audio_task(void *arg) { (void)arg; for (;;) mp_audio_block(); }

// ---------------------------------------------------------------- caricamento
static bool mp_load_all(char *err, size_t errlen)
{
    struct F { const char *p; size_t n; bool calda; };
    static const F FILES[] = {
        { "/sdcard/mpatrol/rom.bin", MP_ROM_SIZE, false },
        { "/sdcard/mpatrol/snd.bin", MP_SND_SIZE, true  },
        { "/sdcard/mpatrol/tx.bin",  MP_TX_SIZE,  true  },
        { "/sdcard/mpatrol/sp.bin",  MP_SP_SIZE,  true  },
        { "/sdcard/mpatrol/bg.bin",  MP_BG_SIZE,  false },
        { "/sdcard/mpatrol/pal.bin", MP_PAL_SIZE, true  },
    };
    void *dst[6] = { nullptr };

    if (!sd_mount_ready()) { snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED")); return false; }

    for (int i = 0; i < 6; i++) {
        // ⭐ Caratteri, sprite, tavolozze e ROM sonora sono CALDI: RAM INTERNA.
        // La ROM del Z80 e i fondali (96 KB) in PSRAM
        // ([[feedback_ottimizzare_contando_accessi]]).
        dst[i] = heap_caps_malloc(FILES[i].n, FILES[i].calda ? MALLOC_CAP_INTERNAL : MALLOC_CAP_SPIRAM);
        if (!dst[i]) dst[i] = heap_caps_malloc(FILES[i].n, MALLOC_CAP_SPIRAM);
        if (!dst[i]) { snprintf(err, errlen, TR("MEMORIA ESAURITA (%s)", "OUT OF MEMORY (%s)"), FILES[i].p); return false; }
        if (sd_read_exact(FILES[i].p, dst[i], FILES[i].n) != FILES[i].n) {
            snprintf(err, errlen, TR("MANCA/ERRATO %s", "MISSING/BAD %s"), FILES[i].p);
            return false;
        }
    }
    ms->rom = (uint8_t *)dst[0];
    ms->snd = (uint8_t *)dst[1];
    ms->tx  = (uint16_t *)dst[2];
    ms->sp  = (uint32_t *)dst[3];
    ms->bg  = (uint8_t *)dst[4];
    ms->pal_blocco = (uint8_t *)dst[5];
    ms->tx_pal   = (uint16_t *)ms->pal_blocco;
    ms->bg_pal   = ms->tx_pal + 512;
    ms->sp_pal   = ms->bg_pal + 12;
    ms->sp_trasp = (uint8_t *)(ms->sp_pal + 256);
    return true;
}

// ---------------------------------------------------------------- messaggi
static void mp_text_direct(int x, int y, const char *s, uint16_t fg, int SCALA);

static void mp_fatal(const char *msg)
{
    lcd.clear_fb_black();
    for (int k = 0; k < 3; k++) {
        mp_text_direct(40, 240, "MOON PATROL", 0xFFE0, 5);
        mp_text_direct(40, 320, msg, 0xF800, 3);
        mp_text_direct(40, 380, TR("START torna al menu", "START back to menu"), 0x8C51, 2);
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
//     MpStato                         ~2.400
//     memory[] (RAM emulata)           5.120
//     ay_buf + aud_out                   512
//     snd + tx + sp + pal             30.488   <- i buffer caldi da SD
//     fb (240x252x2)                 120.960   <- con ripiego in PSRAM
//     ------------------------------------------
//                                    180.000 byte su ~305.000
// ROM del Z80 (16 KB) e fondali (96 KB) in PSRAM.
static void mp_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };

    if (!mp_stato_nuovo()) esp_restart();
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)MP_W * MP_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();
    mp_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                   TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    memory = (uint8_t *)heap_caps_calloc(1, MP_MEM_SIZE, MALLOC_CAP_INTERNAL);
    if (!memory) mp_fatal(TR("RAM INTERNA ESAURITA", "INTERNAL RAM FULL"));

    if (!mp_load_all(err, sizeof(err))) mp_fatal(err);

#if MP_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    z80_bus_set(&MP_BUS);
    ResetZ80(&cpu);
    cpu.IAutoReset = 1;
    cpu.TrapBadOps = 0;

    bt_input_begin();

    mp_snd_reset();
    mp_audio_init();
    if (audio_ok) {
        // ⚠️ La create si CONTROLLA ([[feedback_stack_task_prenotato_per_primo]]).
        if (xTaskCreatePinnedToCore(mp_audio_task, "mp_audio", 4096,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            audio_ok = false;
    }

    fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    if (!fb || !gamebuf) mp_fatal(TR("MEMORIA VIDEO ESAURITA", "OUT OF VIDEO MEMORY"));
    memset(fb, 0, fb_sz); memset(gamebuf, 0, gb_sz);

    lcd.clear_fb_black();

    uint32_t fcount = 0;
    int64_t start_held_since = 0;
    // ⭐⭐ L'ACCUMULATORE: emulazione a tempo VERO ([[feedback_multi_step_emulation]]).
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
        for (int p = 0; p < passi; p++) mp_run_frame();

        mp_render();
        mp_scale();
        mp_flush();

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

void mpatrol_start(void)
{
    xTaskCreatePinnedToCore(mp_task, "mpatrol", 16384, nullptr, 5, nullptr, 1);
}

// ---------------------------------------------------------------- testo
static void mp_text_direct(int x, int y, const char *s, uint16_t fg, int SCALA)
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

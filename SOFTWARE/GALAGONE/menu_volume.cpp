// ============================================================================
// menu_volume.cpp — la barra del volume nei menu (vedi menu_volume.h).
// ============================================================================
#include <Arduino.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_cache.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "menu_volume.h"

extern jd9165_lcd lcd;

// ⭐⭐ ORIZZONTALE: e' la barra dei giochi 256x224 (BLACK TIGER, MARIO, CABAL,
// GREEN BERET...: BW 200, BH 9, BY 4 in pixel NATIVI) passata per la LORO scala,
// 784x588 a (120,6) => x 3,0625 e y 2,625. Misurata in pixel di SCHERMO:
//     X = 120 + 28*3,0625 = 206    L = 200*3,0625 = 612
//     Y =   6 +  4*2,625  =  17    H =   9*2,625  =  24    bordo 1 px nativo = 3
// ([[feedback_barra_volume_player_autonomi]]: una misura in pixel di GIOCO non
// e' una misura in pixel di SCHERMO).
#define MV_O_X   206
#define MV_O_Y    17
#define MV_O_L   612
#define MV_O_S    24
#define MV_O_B     3

// ⭐ VERTICALE: trascritta da `gig_vol_bar_pannello()` (gigas.cpp), che gira a
// pannello girato nello stesso verso della lista SHOOT'EM UP. Il criterio per
// copiare e' COME STA IL MONITOR, non la risoluzione.
#define MV_V_L   525
#define MV_V_S    24
#define MV_V_X   (LCD_H_RES - 16 - MV_V_S)
#define MV_V_Y   ((LCD_V_RES - MV_V_L) / 2)
#define MV_V_B     2

// ⛔ UN SOLO puntatore di globali (4 byte): tutto lo stato sta nel blocco in
// PSRAM, preso quando compare la barra e reso quando sparisce. I globali NON
// devono salire ([[feedback_pce_lento_globali_soglia_vram]]).
struct MvStato {
    bool     vert;
    int      x, y, w, h;      // rettangolo sul pannello
    int      ultimo;          // riempimento disegnato (-1 = nessuno)
    uint16_t pix[];           // il riquadro sotto la barra
};
static MvStato *mv = nullptr;

// riquadro pannello <-> copia. Il pannello ha UN framebuffer e i menu ci
// scrivono con `lcd_draw_bitmap` (memcpy dalla CPU), quindi leggerlo e' sicuro;
// scrivendoci sopra si chiude col msync, come fa gigas.
static void mv_copia(uint16_t *fb, bool verso_pannello)
{
    for (int r = 0; r < mv->h; r++) {
        uint16_t *riga = fb + (size_t)(mv->y + r) * LCD_H_RES + mv->x;
        uint16_t *s    = mv->pix + (size_t)r * mv->w;
        if (verso_pannello) memcpy(riga, s, (size_t)mv->w * 2);
        else                memcpy(s, riga, (size_t)mv->w * 2);
    }
    if (verso_pannello)
        esp_cache_msync(fb + (size_t)mv->y * LCD_H_RES,
                        (size_t)mv->h * LCD_H_RES * 2, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
}

// Stessi colori di TUTTI i giochi: bordo bianco, verde fino al livello, grigio dopo.
static void mv_disegna(uint16_t *fb, int pct)
{
    const int L     = mv->vert ? MV_V_L : MV_O_L;
    const int S     = mv->vert ? MV_V_S : MV_O_S;
    const int B     = mv->vert ? MV_V_B : MV_O_B;
    const int riemp = L * pct / 100;
    for (int r = 0; r < mv->h; r++) {
        uint16_t *riga = fb + (size_t)(mv->y + r) * LCD_H_RES + mv->x;
        for (int c = 0; c < mv->w; c++) {
            // lungo la barra / attraverso la barra
            const int lu = mv->vert ? r : c;
            const int sp = mv->vert ? c : r;
            const bool bordo = (sp < B || sp >= S - B || lu < B || lu >= L - B);
            riga[c] = bordo ? 0xFFFF : (lu < riemp ? 0x07E0 : 0x2104);
        }
    }
    esp_cache_msync(fb + (size_t)mv->y * LCD_H_RES,
                    (size_t)mv->h * LCD_H_RES * 2, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
}

bool menu_volume(bool verticale)
{
    if (bt_vol_mode()) {
        uint16_t *fb = (uint16_t *)lcd.get_frame_buffer();
        if (!fb) return true;
        if (!mv) {
            const int w = verticale ? MV_V_S : MV_O_L;
            const int h = verticale ? MV_V_L : MV_O_S;
            // in PSRAM e solo mentre serve
            mv = (MvStato *)heap_caps_malloc(sizeof(MvStato) + (size_t)w * h * 2,
                                             MALLOC_CAP_SPIRAM);
            if (!mv) return true;           // il volume cambia lo stesso, senza barra
            mv->vert = verticale;
            mv->x = verticale ? MV_V_X : MV_O_X;
            mv->y = verticale ? MV_V_Y : MV_O_Y;
            mv->w = w;
            mv->h = h;
            mv->ultimo = -1;
            mv_copia(fb, false);
        }
        // si ridisegna SOLO quando cambia il livello ([[feedback_vol_bar_no_flicker]]):
        // il menu e' fermo, nessun altro scrive in quel riquadro.
        const int pct = bt_vol_pct();
        if (pct != mv->ultimo) { mv->ultimo = pct; mv_disegna(fb, pct); }
        return true;
    }
    if (mv) {
        // COIN lasciato: si rimette lo sfondo, e anche questo giro va saltato
        // (il menu non deve leggere niente nel quadro in cui la barra sparisce).
        uint16_t *fb = (uint16_t *)lcd.get_frame_buffer();
        if (fb) mv_copia(fb, true);
        heap_caps_free(mv);
        mv = nullptr;
        return true;
    }
    return false;
}

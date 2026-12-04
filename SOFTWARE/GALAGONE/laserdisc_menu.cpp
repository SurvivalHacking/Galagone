// ============================================================================
// laserdisc_menu.cpp — sottomenu "LASER DISC" del menu boot.
//
// Mostra i 4 giochi laserdisc come tessere-logo con cursore (stessa grafica del
// menu boot, riusa chooser_dl/ace/dl2/cliff.scr gia' sulla SD):
//   0 Dragon's Lair   1 Space Ace   2 Dragon's Lair II   3 Cliff Hanger
// SINISTRA/DESTRA spostano (wrap), FIRE lancia il gioco, START torna al menu boot
// (esp_restart: e' un reset software, quindi il chooser salta lo splash).
//
// I launcher sono gli stessi che prima chiamava GALAGONE.ino: Space Ace e DL2
// nella versione M1 bring-up (come erano nel .ino con ACE_M1_BRINGUP/DL2_M1_BRINGUP=1).
// ============================================================================
#include <Arduino.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "chooser.h"            // menu_torna_al_boot(): «ATTENDI...» all'uscita
#include "sd_rom.h"
#include "input_bt.h"
#include "menu_volume.h"    // il volume si regola anche nei menu
#include "font8x8.h"
#include "ble_icona.h"      // spia BLUETOOTH in alto a destra
#include "laserdisc_menu.h"
#include "rientro.h"        // uscendo da un laserdisc si torna a QUESTA lista
#include "daphne_poc.h"     // daphne_poc_start (DL)
#include "cliff.h"          // cliff_start (Cliff Hanger, motore DirkSimple)
#include "ace_hw.h"         // ace_hw_start (Space Ace)
#include "dl2_hw.h"         // dl2_hw_start (DL2)
#include "lingua.h"         // TR(): scritte in italiano / inglese

extern jd9165_lcd lcd;

// --- layout: 4 tessere 160x216 in fila (come il menu boot) ---
#define NLD    4
#define TW     160
#define TH     216
#define TGAP   12
#define TX0    ((LCD_H_RES - (NLD * TW + (NLD - 1) * TGAP)) / 2)   // (1024-676)/2 = 174
#define TY     ((LCD_V_RES - TH) / 2)                              // 192
#define HL     8
#define FRAME_SEL  0xFFE0        // oro (selezionata)
#define FRAME_DIM  0x8C51        // bronzo (non selezionata)

// bit gamepad
#define B_LEFT  0x01
#define B_RIGHT 0x02
#define B_FIRE  0x10
#define B_START 0x20

static const char *LD_SCR[NLD] = {
    "/sdcard/chooser_dl.scr",
    "/sdcard/chooser_ace.scr",
    "/sdcard/chooser_dl2.scr",
    "/sdcard/chooser_cliff.scr",
};
static const char *LD_NAME[NLD] = {
    "chooser_dl.scr", "chooser_ace.scr", "chooser_dl2.scr", "chooser_cliff.scr",
};

static uint16_t *g_fb = nullptr;

// SFONDO: foto della sala giochi con i cabinati laserdisc (1024x600 RGB565) da
// /sdcard/laserdisc_bg.scr, prodotta da make_menu_bg.py (gia' SCURITA li' dentro,
// con la fascia alta piu' scura sotto il titolo). Caricata UNA VOLTA e riusata a
// ogni ridisegno: rileggerla dalla SD a ogni spostamento del cursore costerebbe
// 1.2 MB di lettura per tasto. Se il file manca, il menu resta a fondo nero.
static uint16_t *g_bg = nullptr;
static int       g_bg_w = 0, g_bg_h = 0;

static inline int tile_x(int i) { return TX0 + i * (TW + TGAP); }

static void fb_put_img(const uint16_t *src, int x, int y, int w, int h)
{
    int cw = (w < TW) ? w : TW, ch = (h < TH) ? h : TH;
    for (int r = 0; r < ch; r++)
        memcpy(g_fb + (size_t)(y + r) * LCD_H_RES + x, src + (size_t)r * w, (size_t)cw * 2);
}

static void fb_rect(int x, int y, int w, int h, uint16_t c)
{
    for (int r = 0; r < h; r++) {
        uint16_t *row = g_fb + (size_t)(y + r) * LCD_H_RES + x;
        for (int i = 0; i < w; i++) row[i] = c;
    }
}

static void fb_border(int i, int t, uint16_t c)
{
    int x = tile_x(i);
    fb_rect(x,          TY,          TW, t,  c);
    fb_rect(x,          TY + TH - t, TW, t,  c);
    fb_rect(x,          TY,          t,  TH, c);
    fb_rect(x + TW - t, TY,          t,  TH, c);
}

static void fb_text(int x, int y, const char *s, uint16_t fg, int SC)
{
    for (int ci = 0; s[ci]; ci++) {
        char c = s[ci];
        if (c < 0x20 || c > 0x7E) c = 0x20;
        const uint8_t *g = FONT8X8[c - 0x20];
        for (int row = 0; row < 8; row++) {
            uint8_t bits = g[row];
            for (int col = 0; col < 8; col++) {
                if (!(bits & (1 << col))) continue;
                for (int dy = 0; dy < SC; dy++) {
                    int py = y + row * SC + dy;
                    if (py < 0 || py >= LCD_V_RES) continue;
                    for (int dx = 0; dx < SC; dx++) {
                        int px = x + (ci * 8 + col) * SC + dx;
                        if (px < 0 || px >= LCD_H_RES) continue;
                        g_fb[(size_t)py * LCD_H_RES + px] = fg;
                    }
                }
            }
        }
    }
}

static void fb_placeholder(int i, const char *name)
{
    int x = tile_x(i);
    fb_rect(x, TY, TW, TH, 0x2104);
    fb_text(x + 12, TY + TH / 2 - 40, TR("MANCA", "MISSING"),   0xF800, 2);
    fb_text(x + 12, TY + TH / 2 - 10, TR("SU SD:", "FROM SD:"), 0xF800, 2);
    fb_text(x + 8,  TY + TH / 2 + 24, name,     0xFFFF, 1);
}

static void draw_menu(uint16_t *panel[NLD], const int *pw, const int *ph, int sel)
{
    // base: sfondo fotografico se c'e', altrimenti nero come prima
    if (g_bg && g_bg_w == LCD_H_RES && g_bg_h == LCD_V_RES)
        memcpy(g_fb, g_bg, (size_t)LCD_H_RES * LCD_V_RES * 2);
    else
        memset(g_fb, 0, (size_t)LCD_H_RES * LCD_V_RES * 2);
    // titolo
    fb_text((LCD_H_RES - 10 * 8 * 3) / 2, 60, "LASER DISC", 0xFFE0, 3);
    for (int i = 0; i < NLD; i++) {
        if (panel[i]) fb_put_img(panel[i], tile_x(i), TY, pw[i], ph[i]);
        else          fb_placeholder(i, LD_NAME[i]);
        fb_border(i, (i == sel) ? HL : 3, (i == sel) ? FRAME_SEL : FRAME_DIM);
    }
    // centrata su strlen: la frase inglese e' piu' lunga (40 car. = 640 px)
    const char *cmd = TR("SX/DX scegli  FIRE gioca  START menu",
                         "LEFT/RIGHT select  FIRE play  START menu");
    fb_text((LCD_H_RES - (int)strlen(cmd) * 8 * 2) / 2, TY + TH + 24, cmd, 0x8C51, 2);
    ble_icona_disegna(g_fb, LCD_H_RES, LCD_V_RES);       // spia BLUETOOTH
    for (int k = 0; k < 3; k++)
        lcd.lcd_draw_bitmap(0, 0, LCD_H_RES, LCD_V_RES, g_fb);
}

// lancia il gioco scelto (crea il suo task e ritorna, come gli altri moduli).
// Space Ace / DL2 = versione M1 bring-up (come nel .ino con i due #define a 1).
static void ld_launch(int sel)
{
    // ⭐ 2026-09-21 (richiesta dell'utente): uscendo da un laserdisc si torna a
    //    QUESTA lista, non al menu di avvio. Da qui START riporta al menu di
    //    avvio, esattamente come nelle altre categorie.
    // ⭐⭐ Sta QUI e non dentro i quattro moduli: `ld_launch` e' l'unico punto
    //    da cui partono tutti e quattro, quindi una riga sola li copre — e il
    //    quinto che si aggiungera' domani e' coperto per costruzione
    //    ([[feedback_costante_del_primo_caso]]: la stessa cosa scritta in
    //    quattro posti e' la stessa cosa dimenticata in uno).
    // ⚠️ Il segno vale UNA volta sola e NON sopravvive allo spegnimento: sta in
    //    RTC_NOINIT e si consuma leggendolo, quindi a freddo si riparte sempre
    //    dal menu di avvio, com'e' giusto.
    rientro_arma(RIENTRO_LASERDISC);

    switch (sel) {
        case 0: daphne_poc_start();          break;   // Dragon's Lair (motore multi-scena)
        case 1: ace_hw_start();              break;   // Space Ace (M1 bring-up)
        case 2: dl2_hw_start();              break;   // Dragon's Lair II (M1 bring-up)
        case 3: cliff_start();               break;   // Cliff Hanger (motore, giocabile)
    }
}

void laserdisc_menu_start(void)
{
    bt_input_begin();                                 // idempotente

    uint16_t *panel[NLD] = { nullptr };
    int pw[NLD] = { 0 }, ph[NLD] = { 0 };
    int loaded = 0;
    for (int i = 0; i < NLD; i++) {
        int w = 0, h = 0;
        panel[i] = sd_load_scr(LD_SCR[i], &w, &h);
        if (panel[i]) { pw[i] = w; ph[i] = h; loaded++; }
    }
    g_fb = (uint16_t *)heap_caps_malloc((size_t)LCD_H_RES * LCD_V_RES * 2, MALLOC_CAP_SPIRAM);
    // sfondo: solo se il framebuffer c'e' (senza, non lo userebbe nessuno)
    if (g_fb) g_bg = sd_load_scr("/sdcard/laserdisc_bg.scr", &g_bg_w, &g_bg_h);

    // Se non c'e' NULLA da mostrare o manca la PSRAM: torna al menu boot.
    if (loaded == 0 || !g_fb) {
        for (int i = 0; i < NLD; i++) if (panel[i]) heap_caps_free(panel[i]);
        if (g_fb) { heap_caps_free(g_fb); g_fb = nullptr; }
        if (g_bg) { heap_caps_free(g_bg); g_bg = nullptr; }
        menu_torna_al_boot();         // «ATTENDI...», pannello spento, riavvio (chooser.h)
    }

    int sel = 0;
    draw_menu(panel, pw, ph, sel);

    uint8_t prev = bt_get_buttons();
    int launch = -1;
    for (;;) {
        uint8_t b = bt_get_buttons();
        uint8_t edge = b & ~prev;
        prev = b;
        // COIN tenuto 2 s = VOLUME: barra a schermo e giro saltato (menu_volume.h)
        if (menu_volume(false)) { vTaskDelay(pdMS_TO_TICKS(30)); continue; }
        if (edge & B_LEFT)  { sel = (sel + NLD - 1) % NLD; draw_menu(panel, pw, ph, sel); }
        if (edge & B_RIGHT) { sel = (sel + 1)       % NLD; draw_menu(panel, pw, ph, sel); }
        if (edge & B_FIRE)  { launch = sel; break; }
        if (edge & B_START) break;                    // torna al menu boot
        vTaskDelay(pdMS_TO_TICKS(30));
    }

    // libero TUTTO prima di lanciare il gioco: la PSRAM serve all'emulatore
    for (int i = 0; i < NLD; i++) if (panel[i]) heap_caps_free(panel[i]);
    heap_caps_free(g_fb);
    g_fb = nullptr;
    if (g_bg) { heap_caps_free(g_bg); g_bg = nullptr; g_bg_w = g_bg_h = 0; }
    lcd.clear_fb_black();

    if (launch >= 0) {
        ld_launch(launch);           // crea il task del gioco e ritorna: setup() finisce
        return;
    }
    menu_torna_al_boot();            // START -> «ATTENDI...» e menu boot (chooser.h)
}

// ============================================================================
// neogeo_menu.cpp — sottomenu "NEO GEO" del menu boot (2026-07-31).
//
// Prima la voce NEO GEO del chooser lanciava DIRETTAMENTE Metal Slug; ora apre
// un sottomenu coi giochi NEO GEO, come gia' fanno LASER DISC e GIOCHI ARCADE.
// Struttura copiata da arcade_menu.cpp (logo del selezionato + lista con
// cursore + finestra scorrevole): stesso idiom, cosi' aggiungere il secondo
// gioco NEO GEO sara' una riga nella tabella e nient'altro.
//
// Loghi: /sdcard/neogeo/<gioco>.scr, prodotti da make_arcade_logos.py.
//   mslug.scr = 513x302, cioe' la STESSA LARGHEZZA del logo di Ghosts'n Goblins
//   (gng.scr, 513x166) su richiesta dell'utente; l'altezza segue l'aspetto del
//   marquee (582x343, il meno panoramico del gruppo) — le card di menu non si
//   deformano, vedi l'intestazione di make_arcade_logos.py.
//
// Comandi: SU/GIU scelgono, FIRE lancia (il gioco crea il suo task e ritorna),
// START torna al menu boot via esp_restart (reset software: niente splash).
// ============================================================================
#include <Arduino.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "chooser.h"            // menu_torna_al_boot(): «ATTENDI...» all'uscita
#include "input_bt.h"
#include "menu_volume.h"    // il volume si regola anche nei menu
#include "menu_ripeti.h"   // tenere premuto SU/GIU fa scorrere la lista
#include "sd_rom.h"
#include "font8x8.h"
#include "ble_icona.h"          // spia BLUETOOTH in alto a destra
#include "neogeo_menu.h"
#include "rientro.h"
#include "neogeo.h"
#include "lingua.h"             // TR(): scritte in italiano / inglese

extern jd9165_lcd lcd;

// bit gamepad (come chooser.cpp / arcade_menu.cpp / input_bt.cpp)
#define B_UP    0x04
#define B_DOWN  0x08
#define B_FIRE  0x10
#define B_START 0x20

// ---- testo font8x8 scalato, blittato direttamente sul pannello ----
// Serve solo nel ramo di ripiego (PSRAM esaurita): niente framebuffer intero,
// un buffer della sola stringa e un lcd_draw_bitmap.
static void ng_text_center(int y, const char *s, uint16_t fg, uint16_t bg, int SC)
{
    if (SC < 1) SC = 1;
    int n = (int)strlen(s);
    if (n > 40) n = 40;
    const int W = n * 8 * SC, H = 8 * SC;
    if (W > LCD_H_RES) return;
    int x = (LCD_H_RES - W) / 2;

    uint16_t *buf = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_INTERNAL);
    if (!buf) buf = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_SPIRAM);
    if (!buf) return;
    for (int i = 0; i < W * H; i++) buf[i] = bg;

    for (int ci = 0; ci < n; ci++) {
        char c = s[ci];
        if (c < 0x20 || c > 0x7E) c = 0x20;
        const uint8_t *g = FONT8X8[c - 0x20];
        for (int row = 0; row < 8; row++) {
            uint8_t bits = g[row];
            for (int col = 0; col < 8; col++) {
                if (!(bits & (1 << col))) continue;
                int px0 = (ci * 8 + col) * SC, py0 = row * SC;
                for (int dy = 0; dy < SC; dy++)
                    for (int dx = 0; dx < SC; dx++)
                        buf[(py0 + dy) * W + (px0 + dx)] = fg;
            }
        }
    }
    lcd.lcd_draw_bitmap(x, y, x + W, y + H, buf);
    heap_caps_free(buf);
}

// ---------------------------------------------------------------- framebuffer
// Logo + testo composti in un unico buffer PSRAM a schermo intero e blittati in
// un colpo solo, come arcade_menu.cpp e il chooser: niente vincoli di
// allineamento sulle sotto-immagini e niente corse col DMA del pannello.
static uint16_t *g_fb = nullptr;

// SFONDO opzionale (1024x600 RGB565) da /sdcard/neogeo/menubg.scr, stesso
// formato degli altri due menu. Caricato UNA VOLTA e riusato a ogni ridisegno:
// rileggerlo dalla SD a ogni tasto costerebbe 1.2 MB di lettura. Oggi il file
// non esiste e il menu resta a fondo nero — nessun fallback muto.
static uint16_t *g_bg = nullptr;
static int       g_bg_w = 0, g_bg_h = 0;

static void ng_free_buffers(void)
{
    if (g_fb) { heap_caps_free(g_fb); g_fb = nullptr; }
    if (g_bg) { heap_caps_free(g_bg); g_bg = nullptr; g_bg_w = g_bg_h = 0; }
}

static void ng_fb_text(int x, int y, const char *s, uint16_t fg, int SC)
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

static void ng_fb_text_center(int y, const char *s, uint16_t fg, int SC)
{
    int n = (int)strlen(s);
    int x = (LCD_H_RES - n * 8 * SC) / 2;
    if (x < 0) x = 0;
    ng_fb_text(x, y, s, fg, SC);
}

// ---------------------------------------------------------------- lista
// Elenco giochi NEO GEO. Ogni voce: nome, funzione di avvio (crea il suo task e
// ritorna, come gli altri moduli), logo .scr su SD (file mancante = solo testo).
struct NeogeoGame {
    const char *name;
    void      (*start)(void);
    const char *logo_scr;
};
// ⭐ ORDINE ALFABETICO per NOME VISUALIZZATO (richiesta dell'utente, 2026-08-01),
// come nel menu GIOCHI ARCADE. ⚠️ Un gioco nuovo va inserito al POSTO GIUSTO,
// non in fondo. L'ordine qui non e' legato a NG_GAMES[] di neogeo.cpp: la voce
// si lancia col puntatore a funzione, e gli indici di quella tabella restano
// quelli che sono.
static const NeogeoGame NEOGEO_GAMES[] = {
    // Il set si chiama `sonicwi2` (titolo giapponese Sonic Wings 2) ma la
    // schermata del titolo dice AERO FIGHTERS 2: qui va il nome che si vede —
    // ed e' anche il nome che decide il posto in ordine alfabetico.
    { "AERO FIGHTERS 2",   sonicwi2_start, "/sdcard/neogeo/sonicwi2.scr" },
    { "ART OF FIGHTING 2", aof2_start,     "/sdcard/neogeo/aof2.scr" },
    { "BLAZING STAR",      blazstar_start, "/sdcard/neogeo/blazstar.scr" },
    { "METAL SLUG",        neogeo_start,   "/sdcard/neogeo/mslug.scr"  },
    { "METAL SLUG 2",      neogeo2_start,  "/sdcard/neogeo/mslug2.scr" },
    { "METAL SLUG 3",      mslug3_start,   "/sdcard/neogeo/mslug3.scr" },
    { "METAL SLUG 4",      mslug4_start,   "/sdcard/neogeo/mslug4.scr" },
    { "METAL SLUG 5",      mslug5_start,   "/sdcard/neogeo/mslug5.scr" },
    // ⚠️ Il vero Metal Slug 6 e' un gioco ATOMISWAVE: questo e' l'hack che gira
    // su cartuccia Metal Slug 3 (set `mslug3b6`), l'unico modo di averlo qui.
    { "METAL SLUG 6",      mslug3b6_start, "/sdcard/neogeo/mslug3b6.scr" },
    // "METAL SLUG X": le cifre vengono prima delle lettere, quindi la X chiude
    // la famiglia Metal Slug e sta comunque prima di PUZZLE BOBBLE.
    { "METAL SLUG X",      mslugx_start,   "/sdcard/neogeo/mslugx.scr" },
    { "PUZZLE BOBBLE",     pbobblen_start, "/sdcard/neogeo/pbobblen.scr" },
    { "VIEW POINT",        viewpoin_start, "/sdcard/neogeo/viewpoin.scr" },
};
#define NEOGEO_N ((int)(sizeof(NEOGEO_GAMES) / sizeof(NEOGEO_GAMES[0])))

// Layout verticale. Il logo di Metal Slug e' alto 302 px (largo come quello di
// GNG, ma il suo marquee e' meno panoramico), quindi qui la lista parte piu' in
// basso che nel menu ARCADE: 110 + 302 = 412, lista a 440.
#define NG_LOGO_Y   110
#define NG_LIST_Y0  440
#define NG_Y_CMD    545
#define NG_LINE_H   24
#define NG_STEP_MAX 39       // 19/11: 24 testo + 15 vuoto (utente)
#define NG_VISIBILI 3        // righe che ci stanno fra NG_LIST_Y0 e la riga comandi

// Compone l'intera schermata (titolo + logo del selezionato + lista con cursore)
// in g_fb e la blitta. Menu, non hot-path: ridisegnare a ogni spostamento va bene.
static void ng_draw_menu(int sel)
{
    if (g_bg && g_bg_w == LCD_H_RES && g_bg_h == LCD_V_RES)
        memcpy(g_fb, g_bg, (size_t)LCD_H_RES * LCD_V_RES * 2);
    else
        memset(g_fb, 0, (size_t)LCD_H_RES * LCD_V_RES * 2);
    ng_fb_text_center(40, "NEO GEO", 0xFFE0, 6);

    // logo del gioco selezionato, se presente su SD
    int lw = 0, lh = 0;
    uint16_t *logo = sd_load_scr(NEOGEO_GAMES[sel].logo_scr, &lw, &lh);
    if (logo) {
        int lx = (LCD_H_RES - lw) / 2, ly = NG_LOGO_Y;
        if (lx < 0) lx = 0;
        int cw = (lw < LCD_H_RES) ? lw : LCD_H_RES;
        int ch = (ly + lh < LCD_V_RES) ? lh : (LCD_V_RES - ly);
        for (int r = 0; r < ch; r++)
            memcpy(g_fb + (size_t)(ly + r) * LCD_H_RES + lx,
                   logo + (size_t)r * lw, (size_t)cw * 2);
        heap_caps_free(logo);
    }

    // Lista con FINESTRA SCORREVOLE, identica a quella del menu ARCADE: oltre
    // NG_VISIBILI voci la lista scorre invece di stringere il passo (che
    // finirebbe sotto i 24 px del testo = righe sovrapposte).
    // ⚠️ Il clamp si fa sul PRIMO elemento, non sul "centro": con una finestra
    // PARI clampare il centro lascerebbe l'ULTIMA voce mai selezionabile.
    const int n_vis = (NEOGEO_N < NG_VISIBILI) ? NEOGEO_N : NG_VISIBILI;
    int primo = 0;
    if (NEOGEO_N > n_vis) {
        primo = sel - n_vis / 2;
        if (primo < 0) primo = 0;
        if (primo > NEOGEO_N - n_vis) primo = NEOGEO_N - n_vis;
    }

    int step = NG_STEP_MAX;
    if (n_vis > 1) {
        step = (NG_Y_CMD - NG_LIST_Y0 - NG_LINE_H) / (n_vis - 1);
        if (step > NG_STEP_MAX) step = NG_STEP_MAX;
    }
    for (int k = 0; k < n_vis; k++) {
        const int i = primo + k;
        char line[48];
        // le frecce dicono che sopra o sotto c'e' dell'altro
        const char *marca = (i == sel) ? ">" : " ";
        if (k == 0 && primo > 0)                          marca = "^";
        if (k == n_vis - 1 && primo + n_vis < NEOGEO_N)   marca = "v";
        snprintf(line, sizeof(line), "%s %s", marca, NEOGEO_GAMES[i].name);
        ng_fb_text_center(NG_LIST_Y0 + k * step, line, (i == sel) ? 0xFFFF : 0x8C51, 3);
    }

    ng_fb_text_center(NG_Y_CMD, TR("SU/GIU scegli   FIRE gioca   START menu", "UP/DOWN select   FIRE play   START menu"), 0x8C51, 2);

    ble_icona_disegna(g_fb, LCD_H_RES, LCD_V_RES);       // spia BLUETOOTH
    for (int k = 0; k < 3; k++)          // riempie tutti i framebuffer DPI
        lcd.lcd_draw_bitmap(0, 0, LCD_H_RES, LCD_V_RES, g_fb);
}

void neogeo_menu_start(void)
{
    bt_input_begin();                 // idempotente (il chooser l'ha gia' chiamata)
    lcd.clear_fb_black();

    g_fb = (uint16_t *)heap_caps_malloc((size_t)LCD_H_RES * LCD_V_RES * 2, MALLOC_CAP_SPIRAM);
    // sfondo: solo se il framebuffer c'e' (senza, non lo userebbe nessuno)
    if (g_fb) g_bg = sd_load_scr("/sdcard/neogeo/menubg.scr", &g_bg_w, &g_bg_h);

    int sel = 0;
    if (g_fb) {
        ng_draw_menu(sel);
    } else {
        // PSRAM esaurita: almeno il testo, blittato direttamente (niente logo)
        for (int k = 0; k < 3; k++) {
            ng_text_center(120, "NEO GEO", 0xFFE0, 0x0000, 5);
            ng_text_center(260, "FIRE = METAL SLUG", 0xFFFF, 0x0000, 3);
            ng_text_center(440, TR("START = torna al menu boot", "START = back to boot menu"), 0x8C51, 0x0000, 2);
        }
    }

    // Navigazione: SU/GIU muovono il cursore, FIRE lancia il selezionato (che
    // crea il suo task e ritorna: usciamo e setup() finisce, loop() a vuoto),
    // START torna al menu boot via esp_restart.
    uint8_t prev = bt_get_buttons();
    MenuRipeti ng_rip = { 0, 0 };   // stato dello scorrimento tenendo premuto
    for (;;) {
        uint8_t b = bt_get_buttons();
        uint8_t edge = b & ~prev;
        prev = b;
        // COIN tenuto 2 s = VOLUME: barra a schermo e giro saltato (menu_volume.h)
        if (menu_volume(false)) { vTaskDelay(pdMS_TO_TICKS(30)); continue; }
        // ⭐ SU/GIU passano da `menu_ripeti`: tenendo premuto la lista SCORRE
        //    invece di avanzare di una voce per pressione (le manopole
        //    stanno in menu_ripeti.h). FIRE e START restano sul FRONTE:
        //    un lancio non si deve ripetere.
        const uint8_t dirs = menu_ripeti(&ng_rip, b, edge, B_UP | B_DOWN);
        if (dirs & B_UP)   { sel = (sel - 1 + NEOGEO_N) % NEOGEO_N; if (g_fb) ng_draw_menu(sel); }
        if (dirs & B_DOWN) { sel = (sel + 1) % NEOGEO_N;      if (g_fb) ng_draw_menu(sel); }
        if (edge & B_FIRE) {
            ng_free_buffers();            // la PSRAM serve all'emulatore
            rientro_arma(RIENTRO_NEOGEO);   // all'uscita si torna a QUESTA lista
            NEOGEO_GAMES[sel].start();
            return;
        }
        if (edge & B_START) break;
        vTaskDelay(pdMS_TO_TICKS(30));
    }

    ng_free_buffers();
    menu_torna_al_boot();             // «ATTENDI...», pannello spento, riavvio (chooser.h)
}

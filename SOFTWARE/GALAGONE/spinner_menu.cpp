// ============================================================================
// spinner_menu.cpp - SETTIMA voce del menu di avvio: «GIOCHI SPINNER».
//
// I giochi a MANOPOLA: ARKANOID (1986) e ARKANOID 2 (1987).
//
// ⭐⭐ NON E' UN MENU NUOVO: e' `arcade_menu.cpp` trascritto, con la sola
// tabella cambiata — e' esattamente la ricetta scritta in
// [[cabinatone_menu_shmup_verticali]] («il sottomenu: copia di arcade_menu.cpp
// con la tabella cambiata») e vale [[feedback_porta_non_riprogettare]]: il
// layout, la finestra scorrevole, lo sfondo e la rotazione del pannello sono
// codice che ha gia' pagato i suoi difetti, e qui non si tocca una riga.
//   ⚠️ In particolare NON si tocca il clamp della finestra scorrevole, che nel
//   menu ARCADE era stato sbagliato una volta (clamp sul "centro" invece che
//   sul PRIMO elemento: con una finestra PARI l'ultima voce non si riusciva a
//   selezionare). Con una voce sola non si vedrebbe mai — e riapparirebbe alla
//   seconda.
//
// ⭐ 2026-10-04: SFONDI PROPRI, uno col pannello dritto (SD) e uno col
// pannello girato (FLASH), e la lista si disegna IN VERTICALE quando si rientra da un
// gioco verticale (come SHOOT'EM UP VERTICALI). Fino ad allora lo sfondo era
// `/sdcard/arcade/menubg.scr` del menu ARCADE e il layout solo orizzontale.
//
// ⭐ Il paddle ha DUE sorgenti che si sommano: il GAMEPAD e — dal 2026-08-26 —
// l'ENCODER EC11 su PB0/PB1 dell'MCP23017 (`ec11_mcp.cpp`), con la sensibilita'
// regolabile dal menu IMPOSTAZIONI. Vale per tutti e due gli Arkanoid.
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
#include "spinner_menu.h"
#include "rientro.h"
#include "schermo.h"            // pannello motorizzato: le voci VERTICALI lo girano
#include "arkanoid.h"
#include "arkanoid2.h"
#include "gigas.h"
#include "goindol.h"
#include "bombbee.h"
#include "pang.h"
#include "tempest.h"
#include "sbrkout.h"
// ⭐ Il logo di ARKANOID 2 sta in FLASH, non sulla SD: questa lista si incontra
// anche RIENTRANDO da una partita, cioe' subito dopo un flash, e li' un file da
// copiare a mano vuol dire «dopo il flash non c'e'»
// ([[feedback_asset_dove_lo_incontra_l_utente]]). Il campo `logo_flash` della
// tabella esisteva gia' apposta: fino a oggi non lo usava nessuno.
#include "machines/arkanoid2/arkanoid2_menu_logo.h"
// ⭐ 2026-10-04: SFONDI PROPRI, uno per verso (richiesta dell'utente: le foto
// «sala SPINNER» e «cabinato ARKANOID»), gia' scuriti nei dati come lo sfondo
// di prima; si rifanno con `convert_spinner_bg.py`.
//   - VERTICALE in FLASH: lo si vede RIENTRANDO da un gioco col pannello girato,
//     cioe' subito dopo un flash ([[feedback_asset_dove_lo_incontra_l_utente]]).
//     1,2 MB di .rodata, ZERO byte di RAM.
//   - ORIZZONTALE sulla SD (`/sdcard/arcade/spinnerbg.scr`): in flash non ci
//     stavano tutti e due (build a 11.098.492 su 13.107.200 + 2 x 1.228.800).
//     Se manca si ripiega su `arcade/menubg.scr`, lo sfondo di prima.
#include "machines/spinner/spinner_bg_vert.h"
#include "lingua.h"             // TR(): scritte in italiano / inglese

extern jd9165_lcd lcd;

// bit gamepad (come chooser.cpp / input_bt.cpp)
#define B_UP    0x04
#define B_DOWN  0x08
#define B_FIRE  0x10
#define B_START 0x20

// ---- testo font8x8 scalato, blittato direttamente sul pannello ----
//   Stessa tecnica di poc_text() in daphne_poc.cpp: un buffer temporaneo della
//   sola stringa, un solo lcd_draw_bitmap. Niente framebuffer intero: qui
//   disegniamo due righe su nero e basta.
static void sp_text_center(int y, const char *s, uint16_t fg, uint16_t bg, int SC)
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
// Compongo logo + testo in un unico buffer PSRAM a schermo intero e lo blitto in
// un colpo solo, come fa draw_menu() del chooser: niente vincoli di allineamento
// sulle sotto-immagini e niente corse col DMA asincrono del pannello.
static uint16_t *g_sfb = nullptr;

// ⭐ 2026-10-04: col pannello GIRATO (rientro da un gioco verticale) la lista si
// disegna in verticale, come in SHOOT'EM UP VERTICALI — da cui questo pezzo e'
// trascritto ([[feedback_porta_non_riprogettare]]). Il menu si compone su un
// «canvas»: col monitor dritto e' g_sfb stesso (1024x600), col monitor girato
// e' g_vert (600x1024, come lo vede il giocatore) e poi si ruota dentro g_sfb.
// Le funzioni di disegno usano g_cv/g_cw/g_ch, cosi' servono a tutti e due.
// ⛔ g_cv/g_cw/g_ch NON sono variabili globali (in shmup_menu.cpp si'): qui sono
//    LOCALI ricavate da g_vert con SP_CANVAS, perche' i globali non devono
//    salire — ogni byte di .bss toglie RAM interna alla VRAM del PC ENGINE
//    ([[feedback_pce_lento_globali_soglia_vram]]). Prima stesura: +8 byte.
static uint16_t *g_vert = nullptr;             // canvas verticale (solo se serve)
#define SP_CANVAS                                                          \
    uint16_t *const g_cv = g_vert ? g_vert : g_sfb;                        \
    const int g_cw = g_vert ? LCD_V_RES : LCD_H_RES;                       \
    const int g_ch = g_vert ? LCD_H_RES : LCD_V_RES;                       \
    (void)g_cv; (void)g_cw; (void)g_ch

// SFONDO ORIZZONTALE (1024x600) dalla SD, caricato UNA VOLTA all'ingresso e
// riusato a ogni ridisegno. Serve solo al layout dritto: il verticale e' in flash.
// ⚠️ Le misure si controllano al CARICAMENTO (un file di misura sbagliata viene
//    scartato subito), cosi' non servono due globali per ricordarle.
static uint16_t *g_sbg = nullptr;

static void sp_free_buffers(void)
{
    if (g_sfb)  { heap_caps_free(g_sfb);  g_sfb = nullptr; }
    if (g_vert) { heap_caps_free(g_vert); g_vert = nullptr; }
    if (g_sbg)  { heap_caps_free(g_sbg);  g_sbg = nullptr; }
}

// Carica un .scr come sfondo orizzontale: lo tiene solo se e' 1024x600 esatto.
static uint16_t *sp_carica_sfondo(const char *path)
{
    int w = 0, h = 0;
    uint16_t *p = sd_load_scr(path, &w, &h);
    if (p && (w != LCD_H_RES || h != LCD_V_RES)) { heap_caps_free(p); p = nullptr; }
    return p;
}

// Il canvas verticale dentro il framebuffer del pannello: trascrizione LETTERALE
// di sm_ruota_nel_fb() (shmup_menu.cpp), verso e blocchi 32x32 compresi — li'
// c'e' scritto perche' non si ruota riga per riga (passo 2048 byte = cache
// azzerata, scorrimento lento e pressioni perse).
static void sp_ruota_nel_fb(void)
{
    SP_CANVAS;
    const int TB = 32;
    for (int y0 = 0; y0 < g_ch; y0 += TB) {
        const int y1 = (y0 + TB < g_ch) ? (y0 + TB) : g_ch;
        for (int x0 = 0; x0 < g_cw; x0 += TB) {
            const int x1 = (x0 + TB < g_cw) ? (x0 + TB) : g_cw;
            for (int x = x0; x < x1; x++) {
                // dentro il blocco si scrive in avanti: y che scende = x_fb che sale
                uint16_t *dst = g_sfb + (size_t)x * LCD_H_RES + (LCD_H_RES - y1);
                const uint16_t *src = g_cv + (size_t)(y1 - 1) * g_cw + x;
                for (int y = y1 - 1; y >= y0; y--) { *dst++ = *src; src -= g_cw; }
            }
        }
    }
}

static void sp_fb_text(int x, int y, const char *s, uint16_t fg, int SC)
{
    SP_CANVAS;
    if (!g_cv) return;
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
                    if (py < 0 || py >= g_ch) continue;
                    for (int dx = 0; dx < SC; dx++) {
                        int px = x + (ci * 8 + col) * SC + dx;
                        if (px < 0 || px >= g_cw) continue;
                        g_cv[(size_t)py * g_cw + px] = fg;
                    }
                }
            }
        }
    }
}

static void sp_fb_text_center(int y, const char *s, uint16_t fg, int SC)
{
    SP_CANVAS;
    int n = (int)strlen(s);
    int x = (g_cw - n * 8 * SC) / 2;
    if (x < 0) x = 0;
    sp_fb_text(x, y, s, fg, SC);
}

// ---------------------------------------------------------------- griglia
// Elenco giochi ARCADE. Ogni voce: nome, funzione di avvio (crea il suo task e
// ritorna, come gli altri moduli), logo .scr opzionale su SD (nullptr o file
// mancante = solo testo, nessun fallback muto).
struct SpinnerGame {
    const char *name;
    void      (*start)(void);
    const char *logo_scr;
    // Logo in FLASH, alternativa alla SD: se c'e', il .scr non viene cercato.
    // Stessa forma di arcade_menu.cpp e shmup_menu.cpp — nessuno la usa ancora
    // qui, ma la tabella nasce gia' col campo per non doverla rifare dopo.
    const unsigned short *logo_flash;
    int logo_w, logo_h;
    // Il gioco vuole il monitor GIRATO: il pannello si gira PRIMA di lanciare.
    bool verticale;
};
static const SpinnerGame SPINNER_GAMES[] = {
    // ⭐⭐ ARKANOID (Taito 1986, set bootleg «arkangc»): verticale (MAME
    //    **ROT90**), quindi `verticale = true` e il pannello si gira da solo.
    //    ⛔ La geometria NON si copia dal vicino: `set_raw(12MHz/2, 384, 0, 256,
    //    264, **16**, 240)` da' **256x224** con le prime 16 righe di blanking,
    //    pixel non quadri -> due scale (49/16 e 42/16 = 784x588 sul pannello,
    //    cioe' 3:4 esatto per il giocatore). Il conto sta in testa a arkanoid.cpp.
    //    ⭐ ROM, caratteri e colori sono in FLASH: dalla SD arriva **solo questo
    //    logo**, come per NIBBLER e FROGGER.
    //    ⛔ Il paddle oggi e' sul GAMEPAD (sinistra/destra): l'EC11 non c'e'
    //    ancora su questa console. Vedi `ark_paddle_aggiorna()` in arkanoid.cpp.
    { "ARKANOID",         arkanoid_start, "/sdcard/arcade/arkanoid.scr", nullptr, 0, 0, true },
    // ⛔⛔ ARKANOID 2 (Taito 1987, hardware TNZS, set «arknoid2b»): verticale
    //    come il primo, ma girato DALL'ALTRA PARTE — MAME dichiara **ROT270**
    //    mentre ARKANOID 1 e' ROT90. Qui la differenza non si vede (`verticale
    //    = true` per tutti e due, il pannello fa lo stesso mezzo giro): si vede
    //    dentro `arkanoid2.cpp`, dove la rotazione del PPA e' **0** invece di
    //    180 ([[feedback_costante_del_primo_caso]]).
    //    ⭐ Logo in FLASH e ROM in FLASH: dalla SD non legge NIENTE.
    { "ARKANOID 2",       arkanoid2_start, nullptr,
      arkanoid2_menu_logo, ARKANOID2_MENU_LOGO_W, ARKANOID2_MENU_LOGO_H_PX, true },
    // ⭐⭐ GIGAS (Sega / Nihon System 1986, set bootleg «gigasb»): verticale
    //    come i due Arkanoid — MAME dichiara **ROT270**, cioe' lo stesso verso
    //    di ARKANOID 2 e l'opposto di ARKANOID 1. Anche qui la differenza non
    //    si vede da questa tabella (`verticale = true` per tutti e tre, il
    //    pannello fa lo stesso mezzo giro): si vede dentro `gigas.cpp`, dove
    //    la rotazione del PPA e' **0**.
    //    ⭐ E' il PRIMO gioco di questa lista con **tutto sulla microSD**:
    //    programma, grafica e PROM stanno in `/sdcard/gigas/` (193,5 KB) e in
    //    flash non c'e' un byte di ROM. Anche il logo viene dalla SD.
    //    ⭐ La manopola qui non e' un paddle assoluto come Arkanoid: il gioco
    //    legge un **dial a 8 bit che gira liberamente** e ne prende la
    //    differenza fra due letture ([[spinnerino_paddle_dial_vs_clamp]]).
    { "GIGAS",            gigas_start,     "/sdcard/arcade/gigas.scr", nullptr, 0, 0, true },
    // ⭐⭐ GIGAS MARK II: **stessa funzione di avvio, stesso modulo**. In MAME i
    //    due set condividono `machine_config gigas` e `init_gigasb`, e le sei
    //    PROM della tavolozza sono perfino gli stessi file: l'unica differenza
    //    e' la cartella sulla microSD. Non esiste un `gigas2.cpp`, e non deve
    //    esistere — due copie dello stesso motore divergono alla prima
    //    correzione ([[feedback_full33_compiled_file_check]]).
    { "GIGAS 2",          gigas2_start,    "/sdcard/arcade/gigas2.scr", nullptr, 0, 0, true },
    // ⭐ GOINDOL (SunA 1987): verticale come gli altri, ma **ROT90** — il verso
    //    OPPOSTO a Gigas, che e' ROT270. Da qui non si vede (il pannello fa lo
    //    stesso mezzo giro): si vede in `goindol.cpp`, dove il PPA e' a 180.
    //    ⭐ DUE Z80 e uno YM2203 vero; la manopola e' un dial come Gigas, ma
    //    qui c'e' ANCHE il joystick, che il gioco legge per conto suo.
    { "GOINDOL",          goindol_start,   "/sdcard/arcade/goindol.scr", nullptr, 0, 0, true },
    // ⭐ BOMB BEE (Namco 1979): il piu' vecchio dei cinque e l'unico con un
    //    **Intel 8080** (emulato sul core Z80 con la parita' 8080 accesa).
    //    Verticale come gli altri (ROT90 -> PPA 180), ma il quadro e' **272x224
    //    e parte dalla riga 0**, non 256x224 dalla 16: la geometria non si copia
    //    dal gioco accanto ([[feedback_costante_del_primo_caso]]).
    //    ⭐ Ed e' l'unico in cui la manopola e' un **paddle ASSOLUTO** e non un
    //    dial: il gioco legge una posizione, non una differenza.
    { "BOMB BEE",         bombbee_start,   "/sdcard/arcade/bombbee.scr", nullptr, 0, 0, true },
    // ⛔⛔ PANG (Mitchell 1989): **`verticale = false`**, ed e' l'unico di questa
    //    lista. MAME lo dichiara **ROT0**: il pannello NON si gira, e se lo
    //    facesse il gioco si leggerebbe di traverso. Mettere `true` «perche' lo
    //    fanno tutti gli altri» e' esattamente la costante del primo caso
    //    ([[feedback_costante_del_primo_caso]]).
    //    ⭐ Si gioca col JOYSTICK, non con la manopola: sta qui perche' e' dove
    //    l'utente lo vuole, non perche' abbia uno spinner.
    //    ⭐ 1,19 MB sulla SD, il piu' grosso dei cinque, col programma **KABUKI
    //    gia' decifrato dal convertitore**.
    { "PANG",             pang_start,      "/sdcard/arcade/pang.scr", nullptr, 0, 0, false },
    // ⭐⭐ SUPER BREAKOUT (Atari 1978, set «sbrkout» rev 04), 2026-10-17:
    //    verticale, MAME **ROT270** come GIGAS e TEMPEST -> `verticale = true`,
    //    e dentro sbrkout.cpp il PPA a 0. Messo prima di TEMPEST come nel
    //    carosello dello SPINNERINO, da cui e' portato.
    //    ⭐ ROM in FLASH (17 KB): dalla SD arriva solo questo logo.
    //    ⭐ La manopola e' un PADDLE ASSOLUTO 0..255 (il pot), come BOMB BEE.
    { "SUPER BREAKOUT",   sbrkout_start,   "/sdcard/arcade/sbrkout.scr", nullptr, 0, 0, true },
    // ⭐⭐ TEMPEST (Atari 1981, set «tempest3»), 2026-10-14: verticale, MAME
    //    **ROT270** come GIGAS -> `verticale = true`, e dentro tempest.cpp il
    //    PPA a 0. E' VETTORIALE: niente quadro da scalare, i vettori si
    //    disegnano a 800x600 nelle coordinate native del tubo (come STAR WARS).
    //    ⭐ Motore portato da SPINNERINO PLUS, dove gira; dati sulla microSD in
    //    `/sdcard/tempest/` (24 KB), logo dalla SD come gli altri.
    //    ⭐ La manopola e' un DIAL a 4 bit che gira libero, come GIGAS.
    { "TEMPEST",          tempest_start,   "/sdcard/arcade/tempest.scr", nullptr, 0, 0, true },
};
#define SPINNER_N ((int)(sizeof(SPINNER_GAMES) / sizeof(SPINNER_GAMES[0])))

// I pixel del logo del gioco `sel`, presi dalla FLASH o dalla SD.
// ⚠️ `*da_liberare` e' non-nullo SOLO quando il buffer viene dalla SD: il logo in
//    flash non si libera, o si darebbe della FLASH in pasto a `heap_caps_free`.
//    Stessa funzione (e stessa trappola) di `sm_logo()` in shmup_menu.cpp.
static const uint16_t *sp_logo(int sel, int *w, int *h, uint16_t **da_liberare)
{
    *da_liberare = nullptr;
    if (SPINNER_GAMES[sel].logo_flash) {
        *w = SPINNER_GAMES[sel].logo_w;
        *h = SPINNER_GAMES[sel].logo_h;
        return (const uint16_t *)SPINNER_GAMES[sel].logo_flash;
    }
    if (!SPINNER_GAMES[sel].logo_scr) return nullptr;
    *da_liberare = sd_load_scr(SPINNER_GAMES[sel].logo_scr, w, h);
    return *da_liberare;
}

// Compone l'intera schermata (titolo + logo del selezionato + lista con cursore)
// in g_sfb e la blitta. Menu, non hot-path: ridisegnare a ogni spostamento va bene.
static void sp_draw_oriz(int sel)
{
    // (qui g_vert e' nullo: il canvas e' il pannello, g_sfb)
    // base: sfondo fotografico se c'e', altrimenti nero come prima
    if (g_sbg)
        memcpy(g_sfb, g_sbg, (size_t)LCD_H_RES * LCD_V_RES * 2);
    else
        memset(g_sfb, 0, (size_t)LCD_H_RES * LCD_V_RES * 2);
    sp_fb_text_center(40, TR("GIOCHI SPINNER", "SPINNER GAMES"), 0xFFE0, 6);

    // logo del gioco selezionato: dalla flash se ce l'ha, altrimenti dalla SD
    int lw = 0, lh = 0;
    uint16_t *da_liberare = nullptr;
    const uint16_t *logo = sp_logo(sel, &lw, &lh, &da_liberare);
    if (logo) {
        int lx = (LCD_H_RES - lw) / 2, ly = 100;   // 150 -> 100: spazio per l'8a voce
        if (lx < 0) lx = 0;
        int cw = (lw < LCD_H_RES) ? lw : LCD_H_RES;
        int ch = (ly + lh < LCD_V_RES) ? lh : (LCD_V_RES - ly);
        for (int r = 0; r < ch; r++)
            memcpy(g_sfb + (size_t)(ly + r) * LCD_H_RES + lx,
                   logo + (size_t)r * lw, (size_t)cw * 2);
        if (da_liberare) heap_caps_free(da_liberare);
    }

    // lista voci con cursore. Il passo si stringe da solo quando le voci
    // aumentano: con 4 giochi il passo fisso di 46 px faceva finire l'ultima
    // riga SOTTO la riga dei comandi (y=545). Lo spazio utile va da y0 alla
    // riga comandi, meno l'altezza di una riga di testo (8*3 = 24 px).
    // y0 sceso da 400 a 340 con l'ottavo gioco: 8 righe da 24 px non stavano
    // piu' nei 121 px disponibili. Con 340 il passo calcolato e' 25 px.
    const int y0 = 340, y_cmd = 545, line_h = 24, step_max = 39;   // 19/11: 24 testo + 15 vuoto (utente)

    // ⭐ FINESTRA SCORREVOLE. Nello spazio utile (y0..riga comandi) ci stanno
    // SP_VISIBILI righe da line_h; oltre quel numero la lista SCORRE invece di
    // stringere il passo. E' lo stesso idiom del menu di avvio (chooser.cpp
    // win_center), girato in verticale: NON e' la selezione a stare sempre al
    // centro, e' una finestra. Tenendo il centro nell'intervallo
    // [meta, N-1-meta] la finestra e' sempre piena: la selezione si muove
    // DENTRO la finestra ai bordi e la trascina solo quando passa in mezzo.
    // ⚠️ Il clamp si fa sul PRIMO elemento, non sul "centro". Trascrivendo la
    // forma di chooser.cpp (`centro > N-1-meta`) si prende un difetto: quella
    // finestra e' DISPARI (3 tessere), dove i due modi coincidono; con una
    // finestra PARI il centro resta bloccato e l'ULTIMA voce non diventa mai
    // visibile — cioe' l'ultima della lista (oggi OUT RUN) non si sarebbe
    // potuta selezionare.
    const int SP_VISIBILI = (y_cmd - y0 - line_h) / step_max + 1;   // = 5 (19/11, passo 39)
    const int n_vis = (SPINNER_N < SP_VISIBILI) ? SPINNER_N : SP_VISIBILI;
    int primo = 0;
    if (SPINNER_N > n_vis) {
        primo = sel - n_vis / 2;
        if (primo < 0) primo = 0;
        if (primo > SPINNER_N - n_vis) primo = SPINNER_N - n_vis;
    }

    int step = step_max;
    if (n_vis > 1) {
        step = (y_cmd - y0 - line_h) / (n_vis - 1);
        if (step > step_max) step = step_max;
    }
    for (int k = 0; k < n_vis; k++) {
        const int i = primo + k;
        char line[48];
        // le frecce dicono che sopra o sotto c'e' dell'altro: senza, con una
        // lista che scorre non si capisce che esistono altri giochi
        const char *marca = (i == sel) ? ">" : " ";
        if (k == 0 && primo > 0)                          marca = "^";
        if (k == n_vis - 1 && primo + n_vis < SPINNER_N)   marca = "v";
        snprintf(line, sizeof(line), "%s %s", marca, SPINNER_GAMES[i].name);
        sp_fb_text_center(y0 + k * step, line, (i == sel) ? 0xFFFF : 0x8C51, 3);
    }

    sp_fb_text_center(545, TR("SU/GIU scegli   FIRE gioca   START menu", "UP/DOWN select   FIRE play   START menu"), 0x8C51, 2);

    ble_icona_disegna(g_sfb, LCD_H_RES, LCD_V_RES);      // spia BLUETOOTH
}

// ============================================================================
// LA STESSA LISTA COL MONITOR GIRATO (600x1024 come la vede il giocatore).
// Trascrizione di sm_draw_vert() di shmup_menu.cpp: stesse misure (titolo su due
// righe a scala 4, logo a y=190, lista da y=560, comandi a 940/970), cambiano
// solo lo sfondo, il titolo e la tabella.
// ============================================================================
static void sp_draw_vert(int sel)
{
    SP_CANVAS;                           // g_vert: 600 x 1024

    static_assert(SPINNER_BG_V_W == LCD_V_RES && SPINNER_BG_V_H_PX == LCD_H_RES,
                  "spinner_bg_vert deve essere 600x1024 (il canvas girato), "
                  "non 1024x600: rigenerare con convert_spinner_bg.py");
    memcpy(g_cv, spinner_bg_vert, (size_t)g_cw * g_ch * 2);

    sp_fb_text_center(40, TR("GIOCHI",  "SPINNER"), 0xFFE0, 4);
    sp_fb_text_center(90, TR("SPINNER", "GAMES"),   0xFFE0, 4);

    // logo del gioco selezionato, centrato e ritagliato alla larghezza utile
    int lw = 0, lh = 0;
    uint16_t *da_liberare = nullptr;
    const uint16_t *logo = sp_logo(sel, &lw, &lh, &da_liberare);
    if (logo) {
        const int cw = (lw < g_cw) ? lw : g_cw;
        const int lx = (g_cw - cw) / 2, ly = 190;
        const int ch = (ly + lh < g_ch) ? lh : (g_ch - ly);
        for (int r = 0; r < ch; r++)
            memcpy(g_cv + (size_t)(ly + r) * g_cw + lx, logo + (size_t)r * lw, (size_t)cw * 2);
        if (da_liberare) heap_caps_free(da_liberare);
    }

    // lista: qui ci stanno tutte (1024 px di altezza), passo calcolato come in
    // shmup_menu.cpp — con tetto 44, si stringe da solo se le voci crescono.
    // ⭐ 19/11/2026: con 9 giochi il passo viene 43 px; l'utente lo vuole UGUALE
    //    anche negli SHOOT'EM UP verticali (sm_draw_vert, passo fisso 43).
    const int y0 = 560, y_cmd = 930, line_h = 24, passo_max = 39;   // 19/11: 24 testo + 15 vuoto (utente)
    int passo = passo_max;
    if (SPINNER_N > 1) {
        passo = (y_cmd - y0 - line_h) / (SPINNER_N - 1);
        if (passo > passo_max) passo = passo_max;
    }
    for (int i = 0; i < SPINNER_N; i++) {
        char line[48];
        snprintf(line, sizeof(line), "%s %s", (i == sel) ? ">" : " ", SPINNER_GAMES[i].name);
        sp_fb_text_center(y0 + i * passo, line, (i == sel) ? 0xFFFF : 0x8C51, 3);
    }

    sp_fb_text_center(940, TR("SU/GIU  FIRE gioca", "UP/DOWN  FIRE play"), 0x8C51, 2);
    sp_fb_text_center(970, TR("START menu boot", "START boot menu"), 0x8C51, 2);

    // ⛔ La spia va disegnata nel canvas 600x1024, non dopo la rotazione: «in
    // alto a destra» e' per chi guarda ([[feedback_barra_volume_player_autonomi]]).
    ble_icona_disegna(g_cv, g_cw, g_ch);

    sp_ruota_nel_fb();
}

static void sp_draw_menu(int sel)
{
    if (!g_sfb) return;
    if (g_vert) sp_draw_vert(sel);       // pannello girato
    else        sp_draw_oriz(sel);

    for (int k = 0; k < 3; k++)          // riempie tutti i framebuffer DPI
        lcd.lcd_draw_bitmap(0, 0, LCD_H_RES, LCD_V_RES, g_sfb);
}

// ---------------------------------------------------------------- rotazione
// Serve alla sola voce VERTICALE (MOTORACE). E' la trascrizione LETTERALE di
// sm_annulla/sm_avviso/sm_ruota di shmup_menu.cpp: quel codice ha gia' pagato
// un difetto che qui si ripresenterebbe identico ([[feedback_porta_non_riprogettare]]).
//
// ⛔⛔ Freno d'emergenza: senza, se una camma non scattasse il pannello
// girerebbe all'infinito. MA il tasto e' lo STESSO con cui si esce dal menu, e
// si esce tenendolo premuto — quindi si annulla solo su una pressione NUOVA: lo
// stato del tasto viene fotografato quando la rotazione comincia, e finche'
// resta quello non conta.
static bool sp_start_era_giu = false;

static bool sp_annulla(void)
{
    const bool giu = (bt_get_buttons() & B_START) != 0;
    if (!giu) { sp_start_era_giu = false; return false; }   // rilasciato: da qui vale
    return !sp_start_era_giu;
}

// Messaggio a tutto schermo mentre il monitor gira: sono secondi in cui non
// succede nient'altro, e senza avviso la console sembra piantata.
static void sp_avviso(const char *s)
{
    lcd.clear_fb_black();
    for (int k = 0; k < 3; k++)
        sp_text_center(280, s, 0xFFE0, 0x0000, 3);
}

static void sp_ruota(int orient, const char *msg)
{
    if (schermo_orientamento() == orient) return;
    sp_start_era_giu = (bt_get_buttons() & B_START) != 0;   // il tasto di adesso non annulla
    sp_avviso(msg);
    schermo_orienta(orient);
}

void spinner_menu_start(void)
{
    bt_input_begin();                 // idempotente (il chooser l'ha gia' chiamata)
    schermo_begin();                  // idempotente
    schermo_set_annulla(sp_annulla);

    // ⭐⭐ 2026-10-04 (richiesta dell'utente): rientrando da un gioco VERTICALE
    // col monitor ancora girato, la lista si disegna IN VERTICALE e il pannello
    // resta dov'e' — come in SHOOT'EM UP VERTICALI. Prima qui lo si rimetteva
    // sempre dritto, perche' il layout era solo orizzontale.
    g_sfb = (uint16_t *)heap_caps_malloc((size_t)LCD_H_RES * LCD_V_RES * 2, MALLOC_CAP_SPIRAM);
    if (g_sfb && schermo_orientamento() == SCHERMO_VERTICALE)
        g_vert = (uint16_t *)heap_caps_malloc((size_t)LCD_H_RES * LCD_V_RES * 2, MALLOC_CAP_SPIRAM);
    // ⚠️ In OGNI altro caso il pannello si rimette DRITTO, come prima: verso
    //    ignoto (fuori dalla camma, `schermo_orientamento()` = -1) o PSRAM che non
    //    basta per il canvas girato. Un layout orizzontale su un monitor girato
    //    si leggerebbe di traverso — e' la trappola segnata in
    //    [[feedback_asset_dove_lo_incontra_l_utente]] per il menu SHOOT'EM UP.
    //    `sp_ruota` esce subito se il verso e' gia' quello: entrando dal menu di
    //    avvio non costa niente e non muove il motore.
    if (!g_vert)
        sp_ruota(SCHERMO_ORIZZONTALE, TR("RIMETTO IL DISPLAY ORIZZONTALE...", "TURNING THE DISPLAY HORIZONTAL..."));

    // sfondo orizzontale dalla SD: solo per il layout dritto. Prima il suo, poi —
    // se non e' stato copiato — quello di prima, che sulla SD c'e' gia'.
    if (g_sfb && !g_vert) {
        g_sbg = sp_carica_sfondo("/sdcard/arcade/spinnerbg.scr");
        if (!g_sbg) g_sbg = sp_carica_sfondo("/sdcard/arcade/menubg.scr");
    }

    lcd.clear_fb_black();

    int sel = 0;
    if (g_sfb) {
        sp_draw_menu(sel);
    } else {
        // PSRAM esaurita: almeno il testo, blittato direttamente (niente logo/cursore)
        for (int k = 0; k < 3; k++) {
            sp_text_center(120, TR("GIOCHI SPINNER", "SPINNER GAMES"), 0xFFE0, 0x0000, 5);
            sp_text_center(260, "FIRE = ARKANOID", 0xFFFF, 0x0000, 3);
            sp_text_center(320, TR("(SU/GIU per gli altri)", "(UP/DOWN for the others)"), 0x8C51, 0x0000, 2);
            sp_text_center(440, TR("START = torna al menu boot", "START = back to boot menu"), 0x8C51, 0x0000, 2);
        }
    }

    // Navigazione: SU/GIU muovono il cursore, FIRE lancia il selezionato (che
    // crea il suo task e ritorna: usciamo e setup() finisce, loop() a vuoto),
    // START torna al menu boot via esp_restart.
    uint8_t prev = bt_get_buttons();
    MenuRipeti sp_rip = { 0, 0 };   // stato dello scorrimento tenendo premuto
    for (;;) {
        uint8_t b = bt_get_buttons();
        uint8_t edge = b & ~prev;
        prev = b;
        // COIN tenuto 2 s = VOLUME: barra a schermo e giro saltato (menu_volume.h)
        // ⭐ col pannello girato la barra va dove la vede il giocatore, IN ALTO,
        //    come nel menu SHOOT'EM UP (dal 23/10/2026 passa anche lui `g_vert`)
        if (menu_volume(g_vert != nullptr)) { vTaskDelay(pdMS_TO_TICKS(30)); continue; }
        // ⭐ SU/GIU passano da `menu_ripeti`: tenendo premuto la lista SCORRE
        //    invece di avanzare di una voce per pressione (le manopole
        //    stanno in menu_ripeti.h). FIRE e START restano sul FRONTE:
        //    un lancio non si deve ripetere.
        const uint8_t dirs = menu_ripeti(&sp_rip, b, edge, B_UP | B_DOWN);
        if (dirs & B_UP)   { sel = (sel - 1 + SPINNER_N) % SPINNER_N; if (g_sfb) sp_draw_menu(sel); }
        if (dirs & B_DOWN) { sel = (sel + 1) % SPINNER_N;      if (g_sfb) sp_draw_menu(sel); }
        if (edge & B_FIRE) {
            sp_free_buffers();            // la PSRAM serve all'emulatore
            // ⭐ Il monitor si gira DA SOLO prima di lanciare una voce
            // verticale, e l'ordine conta: prima la rotazione, poi il gioco —
            // che appena parte puo' mettersi a leggere dalla SD, e la SD non si
            // tocca mentre il motore assorbe (spunto 200-300 mA sulla stessa
            // rete 5V). MOTORACE dalla SD non legge niente, ma la regola resta
            // scritta qui per la prossima voce verticale.
            // ⛔ Da quando la lista si puo' aprire GIRATA, serve anche il verso
            //    opposto: PANG (`verticale = false`) lanciato dal layout
            //    verticale rimette prima il pannello DRITTO. Gia' dritto o gia'
            //    girato come serve, `sp_ruota` non muove niente.
            if (SPINNER_GAMES[sel].verticale)
                sp_ruota(SCHERMO_VERTICALE, TR("GIRO IL DISPLAY IN VERTICALE...", "TURNING THE DISPLAY VERTICAL..."));
            else
                sp_ruota(SCHERMO_ORIZZONTALE, TR("RIMETTO IL DISPLAY ORIZZONTALE...", "TURNING THE DISPLAY HORIZONTAL..."));
            rientro_arma(RIENTRO_SPINNER);   // all'uscita si torna a QUESTA lista
            lcd.clear_fb_black();
            SPINNER_GAMES[sel].start();
            return;
        }
        if (edge & B_START) break;
        vTaskDelay(pdMS_TO_TICKS(30));
    }

    // ⭐ Si esce verso il menu di avvio: il monitor torna ORIZZONTALE prima del
    // riavvio, come in SHOOT'EM UP (la lista ora puo' essere aperta girata).
    sp_free_buffers();
    sp_ruota(SCHERMO_ORIZZONTALE, TR("RIMETTO IL DISPLAY ORIZZONTALE...", "TURNING THE DISPLAY HORIZONTAL..."));
    menu_torna_al_boot();             // «ATTENDI...», pannello spento, riavvio (chooser.h)
}

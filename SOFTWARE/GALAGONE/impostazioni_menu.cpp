// ============================================================================
// impostazioni_menu.cpp — OTTAVA voce del menu di avvio: «IMPOSTAZIONI».
//
// ⭐⭐ NON E' UN MENU NUOVO: la struttura (framebuffer 1024x600 in PSRAM, testo
// font8x8 scalato, ciclo a fronti su `bt_get_buttons()`, uscita con
// `esp_restart()`, ripiego a solo testo se la PSRAM e' finita) e' quella di
// `spinner_menu.cpp`, che a sua volta e' `arcade_menu.cpp` trascritto. Il
// CONTENUTO — la riga con lo slider — viene dal `SettingsMenu` di SPINNERINO
// PLUS (boot_menu.cpp:693). Di mio non c'e' nessuna architettura nuova
// ([[feedback_porta_non_riprogettare]]).
//
// ⚠️ E' stata messa **IN FONDO** al menu di avvio, dopo GIOCHI SPINNER, per la
// stessa ragione per cui ci era stata messa quella: `SEL_INIZIALE`, `IDX_CALIB`
// e TUTTI i `case` della .ino restano quelli di prima
// ([[feedback_costante_del_primo_caso]] · [[feedback_una_modifica_per_flash]]).
//
// ⛔⛔ E NON VUOLE NIENTE SULLA SD. Il carosello Magazine Madness carica tre
// `.mgi` per voce con una AND su TUTTE (chooser.cpp:294): una voce nuova i cui
// file non fossero sulla scheda farebbe cadere il tema INTERO sul menu di
// ripiego a tessere — cioe' peggiorerebbe vistosamente un menu che funziona,
// per una voce di regolazione. Percio' la sua copertina la disegna il firmware
// (`mm_synth_*`), esattamente come si era gia' fatto per CALIBRAZIONE DISPLAY.
// E' [[feedback_asset_dove_lo_incontra_l_utente]]: questo lo si incontra
// riaccendendo subito dopo un flash, quindi sta in FLASH.
// ============================================================================
#include <Arduino.h>
#include <string.h>
#include <stdio.h>
#include "esp_heap_caps.h"
#include "c6_prog.h"       // PROGRAMMA ESP32C6: la voce-AZIONE in fondo
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "menu_volume.h"    // il volume si regola anche nei menu
#include "font8x8.h"
#include "ble_icona.h"          // spia BLUETOOTH in alto a destra
#include "ec11_mcp.h"
#include "luminosita.h"
#include "wifi_fm.h"            // voce FILE MANAGER WIFI (dallo SPINNERINO PLUS)
#include "fm_link.h"            // nome/password della rete, per la nota
#include "fiera.h"              // voce MODALITA' FIERA (17/10/2026)
#include "lingua.h"             // voce LINGUA (23/10/2026) e TR()
#include "impostazioni_menu.h"
#include "chooser.h"            // voce SUONO AVVIO (14/11/2026)

extern jd9165_lcd lcd;

// bit gamepad (come chooser.cpp / spinner_menu.cpp)
#define B_LEFT  0x01
#define B_RIGHT 0x02
#define B_UP    0x04
#define B_DOWN  0x08
#define B_FIRE  0x10
#define B_START 0x20

static uint16_t *g_fb = nullptr;

// ---------------------------------------------------------------- disegno
static void im_fb_text(int x, int y, const char *s, uint16_t fg, int SC)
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

static void im_fb_text_center(int y, const char *s, uint16_t fg, int SC)
{
    int n = (int)strlen(s);
    int x = (LCD_H_RES - n * 8 * SC) / 2;
    if (x < 0) x = 0;
    im_fb_text(x, y, s, fg, SC);
}

static void im_fb_rect(int x, int y, int w, int h, uint16_t c)
{
    for (int yy = y; yy < y + h; yy++) {
        if (yy < 0 || yy >= LCD_V_RES) continue;
        for (int xx = x; xx < x + w; xx++) {
            if (xx < 0 || xx >= LCD_H_RES) continue;
            g_fb[(size_t)yy * LCD_H_RES + xx] = c;
        }
    }
}

// ---------------------------------------------------------------- le voci
// ⭐ E' una TABELLA, non una schermata cucita su una regolazione sola. Oggi la
// riga e' una; la seconda sara' una riga qui dentro, non una riscrittura
// ([[feedback_costante_del_primo_caso]]: la struttura si prepara al secondo
// caso PRIMA che arrivi, o le costanti del primo restano dentro).
struct Voce {
    const char *nome;
    const char *aiuto;
    int  (*leggi)(void);
    void (*scrivi)(int);
    int  minimo, massimo;
    // ⭐ Aggiunti esponendo la SECONDA voce, ed entrambi servono a togliere di
    // qui una costante del primo caso ([[feedback_costante_del_primo_caso]]):
    //   · `etichette`: NULL = slider numerico (la sensibilita'); non-NULL =
    //     interruttore, e si disegna la parola invece di N celle. Un ON/OFF
    //     disegnato come slider sarebbe UNA cella, cioe' illeggibile.
    //   · `nota`: la riga in fondo alla schermata. Prima era il «passo
    //     effettivo» cucito dentro `im_draw`, cioe' un dato della manopola
    //     scritto sotto QUALUNQUE voce fosse selezionata.
    const char *const *etichette;              // [minimo..massimo], o NULL
    void (*nota)(char *buf, size_t n);         // riga in fondo, o NULL
    // ⭐⭐ TERZA FORMA di voce (2026-09-07): non una REGOLAZIONE ma un'AZIONE —
    // si apre una schermata e si torna qui. Quando `azione` non e' nullo,
    // `leggi`/`scrivi`/`minimo`/`massimo`/`etichette` non vengono MAI chiamati
    // ne' letti: una voce di azione non ha un valore. ⛔ Per questo nel disegno
    // e nel ciclo il campo `azione` si guarda PER PRIMO — qui `leggi` e'
    // nullptr, e chiamarlo sarebbe un salto a zero.
    // ⭐ La struttura era gia' preparata al caso nuovo («oggi la riga e' una; la
    // seconda sara' una riga qui dentro»): anche la terza forma e' un campo in
    // piu' e un ramo, non una schermata nuova ([[feedback_costante_del_primo_caso]]).
    void (*azione)(void);                      // voce-AZIONE, o NULL
    // ⭐ 23/10/2026, LINGUA: le stesse tre scritte in INGLESE (stessi limiti
    // NOME_MAX_CAR / AIUTO_MAX_CAR). Si leggono con `v_nome` / `v_aiuto` /
    // `v_etichetta`, mai direttamente.
    const char *nome_en;
    const char *aiuto_en;
    const char *const *etichette_en;           // NULL se `etichette` e' NULL
    // ⭐ Interruttore SENZA acceso/spento (la LINGUA): riquadro blu fisso, non
    // verde/rosso — «ENGLISH» verde e «ITALIANO» rosso si leggerebbero come
    // «giusto» e «sbagliato».
    bool neutro;
};

// --- adattatori: la tabella parla in `int`, il ponte BLE in `bool` ----------
static int  im_ble_leggi(void)   { return ble_abilitato() ? 1 : 0; }
static void im_ble_scrivi(int v) { ble_imposta(v != 0); }

static void im_nota_passo(char *buf, size_t n)
{
    // ⭐⭐ IL PASSO EFFETTIVO, scritto in chiaro. Nasceva perche' col passo
    // INTERO due livelli vicini davano lo stesso risultato e il menu sembrava
    // rotto; dal 2026-08-26 il passo e' in sedicesimi e i dieci livelli sono
    // tutti distinti, ma il numero resta — e' l'unico modo di vedere DOVE si e'
    // sulla scala senza far partire il gioco.
    // ⛔ Un DECIMALE, e fatto a mano: su questa build `%f` fa uscire la stringa
    // VUOTA, cioe' la riga sparirebbe del tutto ([[esp32_arduino_no_float_printf]],
    // gia' pagato sull'overlay degli fps).
    //   u/scatto x10 = passo16 x 4 transizioni x 10 / 16 = passo16 * 5 / 2
    const int u10 = ec11_passo16(EC11_BASE16) * 5 / 2;
    snprintf(buf, n, TR("passo effettivo: %d.%d unita per scatto",
                        "effective step: %d.%d units per click"), u10 / 10, u10 % 10);
}

static void im_nota_ble(char *buf, size_t n)
{
    // ⚠️ Questa nota NON e' un abbellimento: l'interruttore ha effetto al
    // RIAVVIO, e senza dirlo uno lo spegne, vede il pad che continua a muovere
    // il cursore del menu e lo prende per un guasto. Un limite dichiarato non
    // e' un difetto; lo stesso limite taciuto lo diventa.
    snprintf(buf, n, "%s",                                 // < NOTA_MAX_CAR
             ble_abilitato() ? TR("il gamepad Bluetooth comanda il cabinato",      // 39
                                  "the Bluetooth gamepad controls the cabinet")   // 42
                             : TR("spento: comanda solo la plancia, dal prossimo avvio", // 51
                                  "off: control panel only, from the next power-up"));  // 47
}

static void im_nota_lum(char *buf, size_t n)
{
    // ⚠️ Se il PWM non si e' attaccato al pin del backlight la regolazione non
    // ha effetto e il pannello resta a piena luce: va DETTO qui, o l'utente
    // muove lo slider, non vede cambiare niente e lo prende per un guasto del
    // menu ([[feedback_tasto_esiste_ma_non_arriva]]: una regolazione che
    // COMPILA non e' una regolazione che ARRIVA).
    if (!lum_disponibile()) {
        snprintf(buf, n, "%s", TR("PWM non attivo: il pannello resta a luce fissa",   // 45
                                   "PWM not active: the panel stays at full light")); // 45
        return;
    }
    // ⭐ La percentuale serve perche' la scala NON e' lineare (e' geometrica,
    // vedi `luminosita.cpp`): senza, il livello 5 sembrerebbe «meta' luce»
    // mentre e' il 25%. E' lo stesso motivo per cui la voce della manopola
    // scrive il passo effettivo invece del solo livello.
    snprintf(buf, n, TR("retroilluminazione al %d%% della piena luce",   // <= 43
                        "backlight at %d%% of full brightness"), lum_percento()); // <= 37
}

static const char *const ETI_ACCESO[]    = { "SPENTO", "ACCESO" };
static const char *const ETI_ACCESO_EN[] = { "OFF", "ON" };
// la LINGUA si scrive nella SUA lingua, uguale nei due menu: chi non capisce
// l'italiano deve riconoscere «ENGLISH» anche a menu in italiano
static const char *const ETI_LINGUA[]    = { "ITALIANO", "ENGLISH" };   // 8 car. x SC3 = 192 < BAR_W

// La schermata della voce-AZIONE. Definita piu' sotto (usa `im_fb_*`, che sono
// le stesse funzioni di disegno del menu: nessuna copia del font-blitter).
static void im_test_plancia(void);

// La schermata del FILE MANAGER WIFI (wifi_fm.cpp). Definita piu' sotto: le
// serve `g_fb`, il framebuffer di questo menu, che disegna lei stessa.
static void im_wifi_fm(void);

static void im_nota_wifi(char *buf, size_t n)
{
    // ⭐ Nome e password della rete GIA' qui, prima di entrare: chi ha il
    // telefono in mano li legge senza dover aprire la schermata.
    snprintf(buf, n, TR("rete %s  password %s  http://%s",       // 56 car. < NOTA_MAX_CAR
                        "network %s  password %s  http://%s"), // 59
             FM_AP_SSID, FM_AP_PASS, FM_AP_IP);
}

// La schermata della MAPPA DEI PULSANTI. Definita piu' sotto, accanto a TEST
// PLANCIA: usa le stesse `tp_box` / `tp_text_c`.
static void im_mappa_pulsanti(void);

static void im_nota_mappa(char *buf, size_t n)
{
    // ⭐ La mappa INTERA gia' qui, prima di entrare: chi ha scambiato due
    // pulsanti e poi non ricorda quali, lo legge senza aprire la schermata.
    // Caso peggiore, contato: "plancia  " 9 + nomi dei pulsanti 12 + cinque
    // ">" 5 + quattro separatori 8 + funzioni al massimo 5+4+3+1+1 = 14
    // (sono tutte DIVERSE, quindi START, COIN e X+Y compaiono una volta sola)
    // = 48 caratteri, sotto NOTA_MAX_CAR (64).
    // ⭐ 19/10/2026: in coda anche gli INTERRUTTORI accesi, corti: "  AF ABX"
    // 8 + "  INV" 5 = 13 car. Col caso peggiore della mappa (48) fanno 61, sotto
    // NOTA_MAX_CAR. A mappa di fabbrica c'e' posto per la forma lunga (49).
    const uint8_t o = pan_opzioni();
    char af[4] = "";
    int na = 0;
    if (o & PAN_OPZ_AF_A) af[na++] = 'A';
    if (o & PAN_OPZ_AF_B) af[na++] = 'B';
    if (o & PAN_OPZ_AF_X) af[na++] = 'X';
    af[na] = 0;
    if (pan_mappa_di_fabbrica()) {
        if (o == 0) {
            snprintf(buf, n, "%s", TR("mappa di fabbrica: ogni pulsante fa il suo nome", // 47
                                       "factory map: each button does what it says")); // 42
            return;
        }
        snprintf(buf, n, "%s%s%s%s", TR("mappa di fabbrica", "factory map"),
                 na ? "  autofire " : "", af,
                 (o & PAN_OPZ_INV_SG) ? TR("  SU/GIU invertiti", "  UP/DOWN swapped") : "");
        return;
    }
    const int k = snprintf(buf, n, TR("plancia  %s>%s  %s>%s  %s>%s  %s>%s  %s>%s",
                                       "panel  %s>%s  %s>%s  %s>%s  %s>%s  %s>%s"),
             pan_fis_nome(0), pan_funz_nome(pan_mappa_funz(0)),
             pan_fis_nome(1), pan_funz_nome(pan_mappa_funz(1)),
             pan_fis_nome(2), pan_funz_nome(pan_mappa_funz(2)),
             pan_fis_nome(3), pan_funz_nome(pan_mappa_funz(3)),
             pan_fis_nome(4), pan_funz_nome(pan_mappa_funz(4)));
    if (k > 0 && (size_t)k < n)
        snprintf(buf + k, n - k, "%s%s%s", na ? "  AF " : "", af,
                 (o & PAN_OPZ_INV_SG) ? "  INV" : "");
}

// --- MODALITA' FIERA: stessa forma della voce BLUETOOTH (interruttore) -------
static int  im_fiera_leggi(void)   { return fiera_attiva() ? 1 : 0; }
static void im_fiera_scrivi(int v) { fiera_imposta(v != 0); }

static void im_nota_fiera(char *buf, size_t n)
{
    // ⭐ Accesa, la nota dice COME SI ESCE: senza, uno si trova un gioco
    //    partito da solo e non sa come tornare qui a spegnerla.
    snprintf(buf, n, "%s",                                 // < NOTA_MAX_CAR
             fiera_attiva() ? TR("ogni 2 minuti un gioco a caso;  START 3 s esce dal gioco", // 56
                                 "a random game every 2 minutes;  hold START 3 s to quit")  // 54
                            : TR("spenta: i menu aspettano senza lanciare giochi",          // 46
                                 "off: the menus wait without starting games"));            // 42
}

static void im_nota_test(char *buf, size_t n)
{
    // ⭐ La nota dice l'unica cosa che serve PRIMA di entrare: che l'expander
    // c'e' o non c'e'. Se non c'e', la schermata mostrerebbe tutto spento e
    // sembrerebbe un difetto dei contatti ([[feedback_tasto_esiste_ma_non_arriva]]:
    // la fonte non e' il file di configurazione, e' il chip che risponde).
    const uint8_t a = ec11_indirizzo();
    if (!a) snprintf(buf, n, "%s", TR("MCP23017 NON TROVATO: la plancia non risponde",  // 44
                                       "MCP23017 NOT FOUND: the control panel is silent")); // 47
    else    snprintf(buf, n, TR("MCP23017 a 0x%02X: joystick, tasti e spinner",     // 41
                                 "MCP23017 at 0x%02X: joystick, buttons and spinner"), a); // 47
}

// --- SUONO AVVIO (14/11/2026): stessa forma della MODALITA' FIERA -----------
static int  im_suono_leggi(void)   { return splash_suono_attivo() ? 1 : 0; }
static void im_suono_scrivi(int v) { splash_suono_imposta(v != 0); }

static void im_nota_suono(char *buf, size_t n)
{
    // ⚠️ Detto qui: lo splash c'e' SOLO all'accensione, non uscendo dai menu.
    //    Senza, uno lo spegne, esce, non sente niente di diverso e pensa che
    //    non funzioni ([[feedback_tasto_esiste_ma_non_arriva]]).
    snprintf(buf, n, "%s",                                 // < NOTA_MAX_CAR
             splash_suono_attivo() ? TR("musica dello splash alla prossima accensione",   // 44
                                        "splash music at the next power-on")             // 33
                                   : TR("splash muto dalla prossima accensione",          // 37
                                        "silent splash from the next power-on"));         // 36
}

static void im_nota_lingua(char *buf, size_t n)
{
    // ⚠️ Detto qui perche' altrimenti sembrerebbe una traduzione a meta': le
    // copertine del menu di avvio sono IMMAGINI sulla SD (lingua.h).
    snprintf(buf, n, "%s", TR("vale subito; le copertine sulla SD restano come sono",  // 52
                              "applies at once; the SD cover pictures stay as they are")); // 55
}

// La schermata INFO (27/10/2026). Definita piu' sotto, accanto a FILE MANAGER.
static void im_info(void);

static void im_nota_info(char *buf, size_t n)
{
    snprintf(buf, n, TR("versione %s del %s", "version %s of %s"),
             SW_VERSIONE, SW_DATA);
}

// ⭐⭐ DECIMA voce (13/11/2026): PROGRAMMA ESP32C6. Quinta voce-AZIONE:
// una riga nella tabella e un ramo che c'era gia'. La schermata sta tutta in
// c6_prog.cpp, che porta dentro il mobile il programmatore stand-alone.
static void im_nota_c6(char *buf, size_t n)
{
    snprintf(buf, n, TR("i 4 file del firmware vanno in /C6 sulla microSD",   // 48
                        "the 4 firmware files go in /C6 on the microSD"));    // 45
}

static const Voce VOCI[] = {
    // ⭐⭐ OTTAVA voce (23/10/2026): LINGUA. ⚠️ Messa PRIMA di tutte per scelta
    // dell'utente, non in fondo come le altre: qui l'ordine non conta per
    // nessun altro file (nessun `case` ne' costante guarda l'indice di una
    // voce), quindi spostarle tutte di uno non tocca niente fuori da questo menu.
    // Un interruttore `neutro` (riquadro blu), con le etichette nella loro
    // lingua in tutti e due i menu.
    { "LINGUA",                                              //  6 car. < NOME_MAX_CAR
      "lingua di tutti i menu: italiano o inglese",          // 42 < AIUTO_MAX_CAR
      lingua_leggi, lingua_imposta, LINGUA_IT, LINGUA_EN,
      ETI_LINGUA, im_nota_lingua, nullptr,
      "LANGUAGE",                                            //  8
      "language of all the menus: Italian or English",       // 46
      ETI_LINGUA, true },
    { "SENSIBILITA SPINNER",                                 // 19 car. < NOME_MAX_CAR
      "quanto corre la racchetta a ogni scatto dello spinner",  // 53 < AIUTO_MAX_CAR
      ec11_sens_livello, ec11_sens_imposta, EC11_SENS_MIN, EC11_SENS_MAX,
      nullptr, im_nota_passo, nullptr,
      "SPINNER SENSITIVITY",                                 // 19
      "how far the paddle moves at each spinner click",      // 46
      nullptr, false },
    // ⭐ Il Bluetooth di questa console sta nel C6, non nel P4: qui si spegne il
    // PONTE, cioe' il cabinato smette di ascoltare il gamepad. Il dettaglio e'
    // scritto in `input_bt.h`, e va detto perche' «disabilita il BLE» promette
    // una radio spenta che da questo lato non si puo' spegnere.
    { "BLUETOOTH GAMEPAD",
      "ignora il pad BLE: si gioca solo dalla plancia",   // 46 car. < AIUTO_MAX_CAR
      im_ble_leggi, im_ble_scrivi, 0, 1,
      ETI_ACCESO, im_nota_ble, nullptr,
      "BLUETOOTH GAMEPAD",                                   // 17
      "ignore the BLE pad: play from the control panel only", // 52
      ETI_ACCESO_EN, false },
    // ⭐ La TERZA voce e' una riga in questa tabella, esattamente come diceva il
    // commento della struttura: nessuna schermata nuova, nessuna funzione di
    // disegno toccata. Aggiunta IN FONDO come si e' fatto per tutto il resto di
    // questa console ([[feedback_costante_del_primo_caso]]).
    // ⚠️ Ha dieci livelli come la SENSIBILITA', quindi riusa lo slider a 10
    // celle e `BAR_W` resta la stessa: e' l'unica ragione per cui il conto delle
    // larghezze qui sopra non va rifatto. Le ALTEZZE invece si', ed e' stato
    // fatto (ROW0 / ROW_H / le due righe in fondo).
    { "LUMINOSITA SCHERMO",                                  // 18 car. < NOME_MAX_CAR
      "quanta luce fa il pannello, da 1 (minimo) a 10",   // 46 car. < AIUTO_MAX_CAR
      lum_livello, lum_imposta, LUM_MIN, LUM_MAX,
      nullptr, im_nota_lum, nullptr,
      "SCREEN BRIGHTNESS",                                   // 17
      "how bright the panel is, from 1 (minimum) to 10",     // 47
      nullptr, false },
    // ⭐⭐ QUARTA voce, e la PRIMA che non regola niente: apre una schermata di
    // prova degli ingressi del mobile. Sta in fondo per la stessa ragione di
    // tutte le altre — cosi' l'ordine delle prime tre non cambia.
    // ⛔ Con la quarta riga il conto delle ALTEZZE non tornava piu' (la nota
    // sarebbe finita a y=620 su un pannello alto 600): ROW0, ROW_H e CELL_H
    // sono stati rifatti, ed e' il conto scritto sopra `#define ROW0` — non a
    // occhio. L'anteprima e' stata GUARDATA con `_verify_gfx/mk_impostazioni_prev.py`
    // prima di consegnare ([[feedback_fps_a_passo_fisso_sono_ciechi]]).
    { "TEST PLANCIA",                                        // 12 car. < NOME_MAX_CAR
      "prova joystick, pulsanti e spinner del mobile",    // 45 car. < AIUTO_MAX_CAR
      nullptr, nullptr, 0, 0,
      nullptr, im_nota_test, im_test_plancia,
      "CONTROL PANEL TEST",                                  // 18
      "test joystick, buttons and spinner of the cabinet",   // 49
      nullptr, false },
    // ⭐⭐ QUINTA voce (12/10/2026): FILE MANAGER WIFI, portato dallo SPINNERINO
    // PLUS. E' la seconda voce-AZIONE: una riga qui e un ramo che c'era gia'.
    // In fondo, come tutte le altre, cosi' l'ordine delle prime quattro resta.
    { "FILE MANAGER WIFI",                                   // 17 car. < NOME_MAX_CAR
      "carica e scarica i file della SD dal telefono o dal PC", // 54 car. < AIUTO_MAX_CAR
      nullptr, nullptr, 0, 0,
      nullptr, im_nota_wifi, im_wifi_fm,
      "WIFI FILE MANAGER",                                   // 17
      "upload and download SD files from your phone or PC",  // 50
      nullptr, false },
    // ⭐⭐ SESTA voce (17/10/2026): MAPPA PULSANTI. Terza voce-AZIONE, una riga
    // qui e un ramo che c'era gia'. ⛔ Solo la PLANCIA: il gamepad BLE non
    // cambia (scelta dell'utente). Il contratto sta in ec11_mcp.h.
    // In fondo come tutte le altre, cosi' l'ordine delle prime cinque resta.
    { "MAPPA PULSANTI",                                      // 14 car. < NOME_MAX_CAR
      "pulsanti plancia, autofire A B X, SU/GIU invertiti", // 51 car. < AIUTO_MAX_CAR
      nullptr, nullptr, 0, 0,
      nullptr, im_nota_mappa, im_mappa_pulsanti,
      "BUTTON MAPPING",                                      // 14
      "panel buttons, autofire A B X, UP/DOWN swapped",      // 46
      nullptr, false },
    // ⭐⭐ SETTIMA voce (17/10/2026): MODALITA' FIERA. Un interruttore come il
    // BLUETOOTH (`ETI_ACCESO`), quindi una riga qui e nessuna forma nuova. Il
    // contratto sta in fiera.h. In fondo come tutte le altre.
    // ⛔ Con la settima riga il conto delle ALTEZZE e' stato rifatto: e' quello
    // sopra `#define ROW0` (titolo piu' in alto, le due righe in fondo in una).
    { "MODALITA' FIERA",                                     // 15 car. < NOME_MAX_CAR
      "30 s fermo nei menu: gioco a caso ARCADE o SHOOT'EM UP", // 54 car. < AIUTO_MAX_CAR
      im_fiera_leggi, im_fiera_scrivi, 0, 1,
      ETI_ACCESO, im_nota_fiera, nullptr,
      "EXHIBITION MODE",                                     // 15
      "30 s idle in menus: random ARCADE or SHOOT'EM UP game", // 53
      ETI_ACCESO_EN, false },
    // ⭐⭐ SUONO AVVIO (14/11/2026, richiesta utente: PRIMA di PROGRAMMA
    // ESP32C6). Interruttore come MODALITA' FIERA: la musica dello splash
    // all'accensione. Salvataggio in chooser.cpp (NVS «avvio»/«suono»).
    { "SUONO AVVIO",                                         // 11 car. < NOME_MAX_CAR
      "la musica dello splash quando si accende il mobile",  // 50 < AIUTO_MAX_CAR
      im_suono_leggi, im_suono_scrivi, 0, 1,
      ETI_ACCESO, im_nota_suono, nullptr,
      "STARTUP SOUND",                                       // 13
      "the splash music when the cabinet is switched on",    // 49
      ETI_ACCESO_EN, false },
    // ⭐⭐ DECIMA voce (13/11/2026): PROGRAMMA ESP32C6. Riscrive il
    // firmware del gamepad Bluetooth leggendo i binari dalla microSD
    // (/C6), senza PC e senza esptool. In fondo come tutte le altre: la
    // lista SCORRE (VISIBILI), quindi le altezze non cambiano.
    { "PROGRAMMA ESP32C6",                                   // 18 car. < NOME_MAX_CAR
      "riscrive il firmware del gamepad Bluetooth dalla SD", // 51 car. < AIUTO_MAX_CAR
      nullptr, nullptr, 0, 0,
      nullptr, im_nota_c6, c6_prog_schermata,
      "ESP32C6 PROGRAMMING",                                 // 19
      "rewrite the Bluetooth gamepad firmware from the SD",  // 50
      nullptr, false },
    // ⭐⭐ INFO (27/10/2026), come nello SPINNERINO PLUS NUOVO MENU. Quarta
    // voce-AZIONE: una riga qui e il ramo che c'era gia'.
    // ⛔ 14/11/2026 (utente): INFO va SEMPRE nell'ULTIMA riga. Una voce nuova
    // si aggiunge SOPRA questa, non sotto. Nessun codice usa l'indice delle
    // voci (la selezione scorre su NVOCI), quindi spostarla non rompe nulla.
    { "INFO",                                                //  4 car. < NOME_MAX_CAR
      "versione del software e autori del progetto",         // 43 < AIUTO_MAX_CAR
      nullptr, nullptr, 0, 0,
      nullptr, im_nota_info, im_info,
      "INFO",                                                //  4
      "software version and project authors",                // 36
      nullptr, false },
};
#define NVOCI ((int)(sizeof(VOCI) / sizeof(VOCI[0])))

// Le scritte della voce nella lingua scelta (lingua.h)
static const char *v_nome(int i)  { return TR(VOCI[i].nome,  VOCI[i].nome_en); }
static const char *v_aiuto(int i) { return TR(VOCI[i].aiuto, VOCI[i].aiuto_en); }
static const char *v_etichetta(int i, int idx)
{
    const char *const *e = TR(VOCI[i].etichette, VOCI[i].etichette_en);
    return e[idx - VOCI[i].minimo];
}

// ---------------------------------------------------------------- schermata
// ⚠️ MISURE RICAVATE, non scelte a occhio. `im_fb_text` ritaglia per pixel,
// quindi niente si corrompe — ma il nome piu' lungo finirebbe SOTTO lo slider e
// il numero fuori dallo schermo, e sono difetti che si vedono solo sul pannello.
// Il conto, su 1024 px di larghezza:
//   nome  "SENSIBILITA SPINNER"  = 19 car. x 8 x SC3 = 456  ->  140..596
//   nome  "BLUETOOTH GAMEPAD"    = 17 car. x 8 x SC3 = 408  ->  140..548
//   barra 10 celle x (24+5) - 5  = 285                     ->  650..935
//   valore "10" = 2 car. x 8 x SC4 = 64                    ->  955..1019
//   interruttore: stessa fascia della barra (BAR_W), testo 6 car. x 8 x SC3
//                 = 144 centrati                          ->  720..864
// Chi aggiunge una voce con un nome piu' lungo di 20 caratteri rifaccia questo
// conto: NOME_MAX_CAR e' li' per ricordarlo.
// ⚠️ E il conto vale anche per le due righe di TESTO, che partono da NOME_X e
// non sono centrate: l'aiuto a SC2 ha (1024-140)/16 = 55 caratteri buoni. Il
// piu' lungo oggi ne ha 52 — quello della voce BLE e' stato ACCORCIATO per
// stare sotto quel limite, non scritto e poi ritagliato dal disegnatore.
// La nota in fondo e' centrata, quindi il suo limite e' 1024/16 = 64 caratteri.
// ⛔⛔ LE ALTEZZE DIPENDONO DA QUANTE VOCI CI SONO, e con la terza il conto non
// tornava piu': i valori di prima (ROW0 200, ROW_H 110) mettevano la riga della
// NOTA a 200+3*110+30 = 550, cioe' SOPRA il «si salva da solo» che stava a 545.
// Con due voci non si vedeva — e' esattamente una costante del primo caso, solo
// che qui il «primo caso» era il NUMERO DI RIGHE ([[feedback_costante_del_primo_caso]]).
// ⛔⛔⛔ ED E' RISUCCESSO CON LA QUARTA (2026-09-07, TEST PLANCIA): coi valori
// di tre voci (ROW0 170, ROW_H 105, CELL_H 46) la nota sarebbe finita a
// 170+4*105+30 = **620**, cioe' venti pixel SOTTO il fondo del pannello, e le
// due righe in fondo sarebbero state coperte dalla quarta riga. Terza volta che
// il «primo caso» e' il NUMERO DI RIGHE: la scala si rifa' TUTTA, non si
// sposta l'ultima voce ([[feedback_costante_del_primo_caso]]).
// Il conto rifatto per QUATTRO voci, su 600 px di altezza:
//   titolo SC6           30..78
//   linea               105..107
//   voce 0  slider      125..165   aiuto 181..197
//   voce 1  slider      215..255   aiuto 271..287
//   voce 2  slider      305..345   aiuto 361..377
//   voce 3  slider      395..435   aiuto 451..467
//   nota    ROW0+4*ROW_H+NOTA_DY = 497..513
//   "SU/GIU scegli"     536..552
//   "si salva da solo"  564..580   <- ultimo pixel usato, 600 e' il fondo
// ⛔⛔⛔ RIFATTO PER CINQUE VOCI (12/10/2026, FILE MANAGER WIFI): coi valori di
// quattro (ROW0 125, ROW_H 90) la nota sarebbe finita a 125+5*90+12 = 587,
// cioe' SOPRA le due righe in fondo. ROW_H scende a 76: e' il minimo che tiene
// l'aiuto (y+56..y+72) sopra la riga seguente (y+76).
//   titolo SC6           30..78
//   linea               105..107
//   voce 0  slider      120..160   aiuto 176..192
//   voce 1  slider      196..236   aiuto 252..268
//   voce 2  slider      272..312   aiuto 328..344
//   voce 3  slider      348..388   aiuto 404..420
//   voce 4  slider      424..464   aiuto 480..496
//   nota    ROW0+5*ROW_H+NOTA_DY = 512..528
//   "SU/GIU scegli"     536..552
//   "si salva da solo"  564..580
// ⛔⛔⛔ RIFATTO PER SEI VOCI (17/10/2026, MAPPA PULSANTI). Con ROW_H 76 la
// sesta riga non ci stava (aiuto a 120+5*76+56 = 556, sopra le righe in
// fondo), e scendere sotto 76 tenendo gli scostamenti di prima metteva l'aiuto
// (y+56..y+72) addosso alla riga seguente. Gli SCOSTAMENTI dentro la riga
// erano numeri sparsi nel disegno (y+8, y+56): ora sono costanti anche loro
// (TESTO_DY, VALORE_DY, AIUTO_DY) e l'anteprima le legge da qui — sei righe
// con lo stesso respiro di cinque non c'e' modo di farle stare, quindi si
// stringe la RIGA (riquadro 34 invece di 40), non il testo.
//   titolo SC6           30..78
//   linea               105..107
//   voce 0  riquadro    118..152   aiuto 160..176
//   voce 1  riquadro    182..216   aiuto 224..240
//   voce 2  riquadro    246..280   aiuto 288..304
//   voce 3  riquadro    310..344   aiuto 352..368
//   voce 4  riquadro    374..408   aiuto 416..432
//   voce 5  riquadro    438..472   aiuto 480..496
//   nota    ROW0+6*ROW_H+NOTA_DY = 510..526
//   "SU/GIU scegli"     536..552
//   "si salva da solo"  564..580
//   dentro la riga: nome SC3 a y+5..y+29 (centrato nei 34), numero e cursore
//   SC4 a y+1..y+33, aiuto SC2 a y+42..y+58, 6 px prima della riga seguente.
// ⛔⛔⛔ RIFATTO PER SETTE VOCI (17/10/2026, MODALITA' FIERA). Come previsto qui
// sotto, la riga non si poteva stringere ancora (l'aiuto tocca gia' la riga
// seguente a 6 px): lo spazio si e' preso SOPRA (titolo da 30 a 20, linea da
// 105 a 82) e SOTTO, fondendo le due righe in fondo in una sola — «si salva da
// solo» e' finito dentro la riga dei comandi. ROW_H e la riga restano quelle.
//   titolo SC6           20..68     (TITOLO_Y)
//   linea                82..85     (LINEA_Y)
//   voce 0  riquadro     94..128   aiuto 136..152
//   voce 1  riquadro    158..192   aiuto 200..216
//   voce 2  riquadro    222..256   aiuto 264..280
//   voce 3  riquadro    286..320   aiuto 328..344
//   voce 4  riquadro    350..384   aiuto 392..408
//   voce 5  riquadro    414..448   aiuto 456..472
//   voce 6  riquadro    478..512   aiuto 520..536
//   nota    ROW0+7*ROW_H+NOTA_DY = 546..562
//   comandi             578..594   (FONDO_Y)  <- ultimo pixel usato, 600 e' il fondo
// ⚠️ Chi aggiunge l'OTTAVA voce rifaccia questo conto: qui non c'e' piu'
// niente da prendere, servira' una lista che scorre o due colonne. Il sintomo
// di uno sforo e' testo sovrapposto — niente lo segnala in compilazione.
// ⭐⭐ OTTAVA voce (23/10/2026, LINGUA): la LISTA SCORRE (scelta dell'utente).
// Le misure qui sotto restano TUTTE quelle di sette voci: se ne disegnano
// VISIBILI alla volta, e la nota sta sotto l'ultima riga VISIBILE, non sotto
// l'ultima voce. Una freccia gialla dice che ci
// sono voci sopra o sotto (a SINISTRA, x 60..76: vedi FRECCIA_X). Il conto delle altezze qui sopra quindi vale
// ancora, comunque cresca la tabella.
// L'anteprima si GUARDA, non si calcola: `_verify_gfx/mk_impostazioni_prev.py`
// disegna la schermata sul PC leggendo queste stesse costanti dal file
// ([[feedback_fps_a_passo_fisso_sono_ciechi]]: la geometria di cio' che si
// disegna fuori dal gioco si guarda), e si FERMA con «CI SONO SOVRAPPOSIZIONI»
// invece di lasciarlo scoprire dopo un flash.
#define TITOLO_Y     20       // 30 fino a sei voci
#define LINEA_Y      82       // 105 fino a sei voci
#define FONDO_Y      578      // riga dei comandi (prima due righe, a 536 e 564)
#define ROW0         94       // y della prima riga (118 con sei voci, 120 con cinque)
#define ROW_H        64       // 76 con cinque voci: con la sesta non ci stavano
#define NOTA_DY      4        // di quanto la nota sta sotto l'ultima riga (8 con sei, 12 con cinque)
#define TESTO_DY     5        // nome della voce, SC3: centrato nel riquadro da 34
#define VALORE_DY    1        // numero dello slider e cursore «>», SC4 (32 px)
#define AIUTO_DY     42       // riga d'aiuto, SC2 (56 con cinque voci)
#define NOME_X       140
#define NOME_MAX_CAR 20       // a SC 3 sono 480 px: oltre, si tocca lo slider
#define AIUTO_MAX_CAR 55      // riga d'aiuto: SC2 a partire da NOME_X, (1024-140)/16
#define NOTA_MAX_CAR  64      // riga in fondo: SC2 centrata, 1024/16
#define BAR_X        650      // x della prima cella dello slider
#define CELL_W       24
#define CELL_H       34       // 46 con tre voci, 40 con quattro e cinque
#define CELL_G       5
// Larghezza dell'intera fascia dei valori = 10 celle x (24+5) - 5. La usa anche
// l'INTERRUTTORE, che deve occupare la stessa fascia dello slider perche' le due
// righe restino incolonnate. E' scritta come numero e non come
// `EC11_SENS_MAX * ...` di proposito: e' la larghezza della COLONNA, non il
// numero di livelli di una voce — legarla a una voce sarebbe esattamente la
// costante del primo caso che questo file sta cercando di non rifare.
#define BAR_W        285
#define VISIBILI     7        // righe a schermo: il conto delle altezze e' per sette
// "^" / "v" che dicono «ci sono altre voci». ⛔ A SINISTRA del cursore «>»
// (100..132), non a destra: li' c'e' il numero dello slider, che col «10»
// arriva a 1019.
#define FRECCIA_X    60       // SC2: 60..76

// La prima voce disegnata. ⭐ Si RICAVA dalla voce scelta, non si tiene in una
// variabile: sarebbe un globale in piu' ([[feedback_pce_lento_globali_soglia_vram]]).
// Finche' la scelta sta nelle prime VISIBILI la lista e' ferma; oltre, la voce
// scelta resta l'ultima riga.
static int im_primo(int sel)
{
    return (sel < VISIBILI) ? 0 : sel - VISIBILI + 1;
}

static void im_draw(int sel)
{
    memset(g_fb, 0, (size_t)LCD_H_RES * LCD_V_RES * 2);

    im_fb_text_center(TITOLO_Y, TR("IMPOSTAZIONI", "SETTINGS"), 0xFFE0, 6);
    im_fb_rect(140, LINEA_Y, LCD_H_RES - 280, 3, 0x630C);

    const int primo  = im_primo(sel);
    const int ultimo = (primo + VISIBILI < NVOCI) ? primo + VISIBILI : NVOCI;
    if (primo > 0)
        im_fb_text(FRECCIA_X, ROW0 + (CELL_H - 16) / 2, "^", 0xFFE0, 2);
    if (ultimo < NVOCI)
        im_fb_text(FRECCIA_X, ROW0 + (VISIBILI - 1) * ROW_H + (CELL_H - 16) / 2,
                   "v", 0xFFE0, 2);

    for (int i = primo; i < ultimo; i++) {
        const int y   = ROW0 + (i - primo) * ROW_H;
        const bool se = (i == sel);
        // ⛔ `leggi` si chiama SOLO se la voce ha un valore: su una voce-AZIONE
        // e' nullptr. Il ramo `azione` va guardato per primo, qui e nel ciclo.
        const int liv = VOCI[i].azione ? 0 : VOCI[i].leggi();

        if (se) im_fb_text(100, y + VALORE_DY, ">", 0xFFE0, 4);
        im_fb_text(NOME_X, y + TESTO_DY, v_nome(i), se ? 0xFFFF : 0x8C51, 3);

        if (VOCI[i].azione) {
            // VOCE-AZIONE: un riquadro largo quanto lo slider con dentro
            // «APRI», nella stessa fascia 650..935 delle altre due forme —
            // cosi' le quattro righe restano incolonnate e il conto delle
            // larghezze qui sopra vale anche per questa.
            // ⭐ Colore diverso dall'interruttore acceso (che e' verde): un
            // riquadro verde in mezzo alle regolazioni si leggerebbe come «e'
            // attivo», mentre qui non c'e' niente di attivo — c'e' qualcosa da
            // premere. Blu = si apre.
            im_fb_rect(BAR_X, y, BAR_W, CELL_H, se ? 0x02BF : 0x0139);
            const char *t = TR("APRI", "OPEN");
            const int tw = (int)strlen(t) * 8 * 3;
            im_fb_text(BAR_X + (BAR_W - tw) / 2, y + (CELL_H - 24) / 2,
                       t, 0xFFFF, 3);
        } else if (VOCI[i].etichette) {
            // INTERRUTTORE: un riquadro largo quanto lo slider, con dentro la
            // parola. ⚠️ Occupa la STESSA fascia 650..935 dello slider, cosi' le
            // due righe restano incolonnate e il conto delle larghezze qui sopra
            // vale per tutt'e due.
            const int idx = (liv < VOCI[i].minimo) ? VOCI[i].minimo
                          : (liv > VOCI[i].massimo) ? VOCI[i].massimo : liv;
            const bool on = (idx != 0);
            // `neutro` (la LINGUA): blu come le voci-AZIONE, ne' verde ne' rosso
            im_fb_rect(BAR_X, y, BAR_W, CELL_H,
                       VOCI[i].neutro ? (se ? 0x02BF : 0x0139)
                       : on ? (se ? 0x05E0 : 0x0300) : (se ? 0x7000 : 0x3000));
            const char *t = v_etichetta(i, idx);
            const int tw = (int)strlen(t) * 8 * 3;
            im_fb_text(BAR_X + (BAR_W - tw) / 2, y + (CELL_H - 24) / 2,
                       t, 0xFFFF, 3);
            // ⛔ Niente numero a destra: con `massimo` = 1 finirebbe a x=699,
            // cioe' SOPRA il riquadro. E' la stessa aritmetica dello slider —
            // ma su una voce che ha una cella sola da' un risultato assurdo.
        } else {
            // slider: una cella per livello, piene fino al valore corrente
            for (int c = 0; c < VOCI[i].massimo; c++) {
                const int cx = BAR_X + c * (CELL_W + CELL_G);
                const bool piena = (c < liv);
                im_fb_rect(cx, y, CELL_W, CELL_H,
                           piena ? (se ? 0xFE60 : 0x0500) : 0x2104);
            }

            char num[8];
            snprintf(num, sizeof num, "%d", liv);
            im_fb_text(BAR_X + VOCI[i].massimo * (CELL_W + CELL_G) + 20, y + VALORE_DY,
                       num, se ? 0xFFE0 : 0x8C51, 4);
        }

        if (se) im_fb_text(NOME_X, y + AIUTO_DY, v_aiuto(i), 0x630C, 2);
    }

    // La riga in fondo appartiene alla VOCE SELEZIONATA, non alla schermata:
    // prima era il passo della manopola, e restava scritto anche stando su
    // un'altra voce ([[feedback_costante_del_primo_caso]]).
    // ⛔ Sotto l'ultima riga VISIBILE (VISIBILI), non sotto l'ultima voce
    // (NVOCI): con otto voci sarebbe finita a 610, fuori dal pannello.
    if (VOCI[sel].nota) {
        char eff[80];
        eff[0] = 0;
        VOCI[sel].nota(eff, sizeof eff);
        im_fb_text_center(ROW0 + VISIBILI * ROW_H + NOTA_DY, eff, 0x07FF, 2);
    }

    // ⚠️ La riga dei comandi cambia con la FORMA della voce: su TEST PLANCIA
    // «SX/DX regola» sarebbe una bugia (non c'e' niente da regolare) e il tasto
    // che serve — FUOCO — non comparirebbe da nessuna parte. Un comando che
    // esiste ma che non e' scritto da nessuna parte e' un comando che non
    // arriva ([[feedback_tasto_esiste_ma_non_arriva]]).
    // ⚠️ Con la settima voce le due righe in fondo sono diventate UNA (il conto
    //    sta sopra `#define ROW0`): 48 e 60 caratteri, sotto NOTA_MAX_CAR.
    im_fb_text_center(FONDO_Y, VOCI[sel].azione
                          ? TR("SU/GIU scegli   FUOCO apre   START torna al menu",
                               "UP/DOWN select   FIRE opens   START back to menu")        // 48
                          : TR("SU/GIU scegli   SX/DX regola (si salva da solo)   START menu",
                               "UP/DOWN select   LEFT/RIGHT adjust (auto-saved)   START menu"), // 61
                      0xFFFF, 2);

    // ⭐ Qui la spia segue l'INTERRUTTORE all'istante: `ble_abilitato()` legge
    // `g_ble_scelta`, che `ble_imposta()` aggiorna appena si preme SX/DX. Cioe'
    // muovendo la voce BLUETOOTH l'icona compare e sparisce sotto gli occhi —
    // ed e' la conferma che il comando e' arrivato, non solo che lo slider si e'
    // mosso ([[feedback_tasto_esiste_ma_non_arriva]]).
    // ⚠️ Non e' `g_ble_attivo` (la fotografia presa all'avvio, che comanda
    // davvero il ponte): quella cambia solo al riavvio, e una spia che non
    // reagisce sembrerebbe un interruttore rotto. Le due coincidono comunque
    // ovunque tranne che dentro questo menu, perche' di qui si esce con
    // `esp_restart()`.
    ble_icona_disegna(g_fb, LCD_H_RES, LCD_V_RES);
    for (int k = 0; k < 3; k++)     // 3 blit: come gli altri menu del progetto
        lcd.lcd_draw_bitmap(0, 0, LCD_H_RES, LCD_V_RES, g_fb);
}

// ---------------------------------------------------------------- ripiego
// PSRAM esaurita: niente framebuffer, ma il menu deve restare USABILE — e'
// l'unico posto da cui si regola la manopola.
// ⛔ Le `im_fb_*` qui NON si possono usare: scrivono in `g_fb`, che in questo
// ramo e' nullo. Si blitta la singola riga da un buffer suo, che e' esattamente
// cio' che fa `sp_text_center()` di spinner_menu.cpp nel proprio ripiego —
// trascritta da li'.
static void im_text_direct(int y, const char *s, uint16_t fg, int SC)
{
    if (SC < 1) SC = 1;
    int n = (int)strlen(s);
    if (n > 40) n = 40;
    const int W = n * 8 * SC, H = 8 * SC;
    if (W <= 0 || W > LCD_H_RES) return;
    const int x = (LCD_H_RES - W) / 2;

    uint16_t *buf = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_INTERNAL);
    if (!buf) buf = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_SPIRAM);
    if (!buf) return;
    memset(buf, 0, (size_t)W * H * 2);

    for (int ci = 0; ci < n; ci++) {
        char c = s[ci];
        if (c < 0x20 || c > 0x7E) c = 0x20;
        const uint8_t *g = FONT8X8[c - 0x20];
        for (int row = 0; row < 8; row++) {
            uint8_t bits = g[row];
            for (int col = 0; col < 8; col++) {
                if (!(bits & (1 << col))) continue;
                const int px0 = (ci * 8 + col) * SC, py0 = row * SC;
                for (int dy = 0; dy < SC; dy++)
                    for (int dx = 0; dx < SC; dx++)
                        buf[(py0 + dy) * W + (px0 + dx)] = fg;
            }
        }
    }
    lcd.lcd_draw_bitmap(x, y, x + W, y + H, buf);
    heap_caps_free(buf);
}

static void im_draw_povero(int sel)
{
    // ⛔ Era cucito sulla sensibilita' — nome e unita' di misura scritti dentro:
    // con la seconda voce avrebbe detto «SENSIBILITA 1 (passo 4)» stando sul
    // BLUETOOTH. E' la costante del primo caso nella sua forma piu' banale, e
    // sarebbe uscita solo qui, cioe' nel ramo che si vede quasi mai
    // ([[feedback_costante_del_primo_caso]]).
    const int liv = VOCI[sel].azione ? 0 : VOCI[sel].leggi();
    char riga[64];
    if (VOCI[sel].azione) {
        // ⛔ Anche qui `azione` si guarda per PRIMO: `leggi` e' nullptr.
        snprintf(riga, sizeof riga, "%s: %s", v_nome(sel), TR("FUOCO", "FIRE"));
    } else if (VOCI[sel].etichette) {
        const int idx = (liv < VOCI[sel].minimo) ? VOCI[sel].minimo
                      : (liv > VOCI[sel].massimo) ? VOCI[sel].massimo : liv;
        snprintf(riga, sizeof riga, "%s: %s", v_nome(sel), v_etichetta(sel, idx));
    } else {
        snprintf(riga, sizeof riga, "%s: %d", v_nome(sel), liv);
    }
    // ⚠️ LIMITE DICHIARATO: `im_text_direct` TRONCA a 40 caratteri (a SC3 sono
    // 960 px, il massimo che ci sta). «BLUETOOTH GAMEPAD: SPENTO» = 25 e
    // «SENSIBILITA SPINNER: 10» = 23 ci stanno; la NOTA piu' lunga ne ha 51 e
    // qui si vedra' tagliata. E' il ramo «PSRAM esaurita», dove conta che il
    // menu resti USABILE — e i due dati che servono per usarlo, il nome della
    // voce e il suo valore, sono nella riga di sopra e sono interi.
    char nota[80];
    nota[0] = 0;
    if (VOCI[sel].nota) VOCI[sel].nota(nota, sizeof nota);

    lcd.clear_fb_black();
    for (int k = 0; k < 3; k++) {      // 3 passate: tutti i framebuffer DPI
        im_text_direct(150, TR("IMPOSTAZIONI", "SETTINGS"), 0xFFE0, 5);
        im_text_direct(300, riga, 0xFFFF, 3);
        if (nota[0]) im_text_direct(370, nota, 0x07FF, 2);
        im_text_direct(440, TR("SU/GIU scegli SX/DX regola START esce",       // 37 < 40
                               "UP/DOWN select L/R adjust START exits"), 0x8C51, 2); // 37
    }
}

// ============================================================================
// TEST PLANCIA — la voce-AZIONE di questo menu (2026-09-07, richiesta utente).
//
// A cosa serve: vedere se joystick, pulsanti e spinner del MOBILE arrivano
// davvero al firmware, senza dover entrare in un gioco e indovinare. Ogni
// elemento si accende quando il comando e' attivo.
//
// ⭐⭐ E' il `TestMenu` di SPINNERINO PLUS (boot_menu.cpp:815) trascritto: stessa
// disposizione (croce per le direzioni, fila per i pulsanti, barra + contatore +
// verso per l'encoder), stesso timeout di 400 ms sul verso, stessa idea di
// dichiarare a schermo cio' che sembrerebbe un difetto. Cambia solo il DISEGNO —
// li' sono strisce in coordinate portrait, qui il framebuffer 1024x600 di questo
// menu, con le sue `im_fb_*` ([[feedback_porta_non_riprogettare]]).
//
// ⭐⭐⭐ LA COSA IN PIU' RISPETTO A SPINNERINO, ed e' quella che rende utile la
// schermata su QUESTA console: qui gli ingressi sono **DUE** — la plancia
// (MCP23017) e il gamepad BLE via C6 — e `input_bt.cpp` li mette in OR nella
// stessa maschera. Un test che guardasse solo la maschera direbbe «il tasto
// arriva» anche quando ad arrivare e' il PAD e la plancia e' morta, cioe'
// esattamente la domanda a cui deve rispondere un TEST PLANCIA. Percio' ogni
// elemento ha TRE stati e si legge dal colore:
//     grigio = nessuno lo preme
//     VERDE  = arriva dalla PLANCIA          (`pan_buttons()` / `pan_flags()`)
//     AMBRA  = arriva SOLO dal GAMEPAD       (maschera totale meno la plancia)
// ([[feedback_tasto_esiste_ma_non_arriva]]: un tasto che COMPILA non e' un
// tasto che ARRIVA — e qui si vede anche DA DOVE arriva.)
//
// ⛔ Si legge `bt_raw_buttons()`, non `bt_get_buttons()`: la seconda MASCHERA
// COIN, SU e GIU' mentre e' attivo il modo volume (COIN tenuto 2 s). In una
// schermata di prova quei tre riquadri resterebbero spenti proprio mentre
// l'utente li sta premendo, e sembrerebbero rotti. Il modo volume viene invece
// DICHIARATO in fondo, che e' la stessa scelta fatta su SPINNERINO.
// ============================================================================

// ⛔ Uscita: START TENUTO 1,2 s, non 3 s come su SPINNERINO. La ragione sta in
// `input_bt.cpp`: `bt_menu_combo()` gira nel task del ponte SEMPRE — anche
// mentre questa schermata e' aperta — e a **3 s** di START da solo chiama
// `esp_restart()`. Uscire a 1,2 s, piu' 0,6 s di attesa del rilascio, lascia
// 1,2 s di margine prima di quel riavvio. ⚠️ Chi continua a tenere START anche
// dopo essere tornato al menu finisce comunque al menu di avvio: e' il
// comportamento globale del firmware, non un difetto di questa schermata.
// ⭐ E il TENUTO serve perche' START e' anche uno dei tasti da PROVARE: con
// l'uscita sul TAP il suo riquadro non si vedrebbe mai accendersi.
#define TP_USCITA_MS   1200
#define TP_RILASCIO_MS 600
#define TP_VERSO_MS    400    // dopo quanto si spegne l'indicazione del verso
#define TP_PERIODO_MS  40

// riquadro con cornice (im_fb_rect fa solo pieni)
static void tp_box(int x, int y, int w, int h, uint16_t bordo, uint16_t dentro)
{
    im_fb_rect(x, y, w, 2, bordo);
    im_fb_rect(x, y + h - 2, w, 2, bordo);
    im_fb_rect(x, y, 2, h, bordo);
    im_fb_rect(x + w - 2, y, 2, h, bordo);
    im_fb_rect(x + 2, y + 2, w - 4, h - 4, dentro);
}

// testo centrato dentro una COLONNA (x0..x0+w), non dentro lo schermo: la
// schermata e' a due colonne e `im_fb_text_center` centra sui 1024 px.
static void tp_text_c(int x0, int w, int y, const char *s, uint16_t fg, int SC)
{
    const int tw = (int)strlen(s) * 8 * SC;
    im_fb_text(x0 + (w - tw) / 2, y, s, fg, SC);
}

// Un elemento dell'ingresso. `stato`: 0 = spento, 1 = solo pad, 2 = plancia.
static void tp_cella(int x, int y, int w, int h, const char *et, int stato)
{
    const uint16_t bordo  = (stato == 0) ? 0x630C : 0xFFFF;
    const uint16_t dentro = (stato == 2) ? 0x07E0     // verde  = PLANCIA
                          : (stato == 1) ? 0xFE60     // ambra  = solo GAMEPAD
                                         : 0x2104;    // grigio = spento
    const uint16_t testo  = (stato == 0) ? 0x8C51 : 0x0000;
    tp_box(x, y, w, h, bordo, dentro);
    const int tw = (int)strlen(et) * 8 * 3;
    im_fb_text(x + (w - tw) / 2, y + (h - 24) / 2, et, testo, 3);
}

// Geometria, contata sui 1024x600 come tutto il resto di questo file:
//   titolo SC5            20..60      stato SC2          72..88
//   colonna SX  x  40..480 (centro 260)   colonna DX  x 520..1000 (centro 760)
//   etichette di colonna              104..120
//   croce: box 100x54     SU 210/126  SX 100/190  DX 320/190  GIU 210/254
//   tasti: box 140x54     A 530/126   B 690/126   X 850/126
//                         START 610/190           COIN 770/190
//   nota del tasto X                  258..274
//   "SPINNER"                         330..346
//   barra 700x34  x=162               352..386
//   contatore SC3                     398..422    sensibilita' SC2  432..448
//   legenda / maschere / volume / uscita  470 · 498 · 526 · 554..570
// ⚠️ Le righe centrate a SC2 hanno lo stesso limite del menu: 1024/16 = 64
// caratteri (NOTA_MAX_CAR). La piu' lunga qui ne ha 56.
static void tp_draw(uint8_t pan, uint8_t panf, uint8_t tot, uint8_t totf,
                    int32_t passi, int paddle, int verso, bool volmode)
{
    memset(g_fb, 0, (size_t)LCD_H_RES * LCD_V_RES * 2);

    im_fb_text_center(20, TR("TEST PLANCIA", "CONTROL PANEL TEST"), 0xFFE0, 5); // 18 x 40 = 720

    // ⭐ Lo stato dell'expander e' la PRIMA cosa: se l'MCP non risponde tutto
    // resta spento, e senza questa riga sembrerebbe un guasto dei contatti.
    char riga[80];
    const uint8_t addr = ec11_indirizzo();
    if (addr) {
        snprintf(riga, sizeof riga, TR("MCP23017 trovato a 0x%02X - plancia attiva",
                                       "MCP23017 found at 0x%02X - control panel active"), addr); // 47
        im_fb_text_center(72, riga, 0x07E0, 2);
    } else {
        im_fb_text_center(72, TR("PLANCIA NON TROVATA: nessun MCP23017 fra 0x20 e 0x27",
                                 "CONTROL PANEL NOT FOUND: no MCP23017 at 0x20..0x27"), // 50
                          0xF800, 2);
    }

    // stato di un bit: 2 = plancia, 1 = solo pad, 0 = spento
    #define TP_ST(m)  (((pan) & (m)) ? 2 : (((tot) & (m)) ? 1 : 0))

    // ---- JOYSTICK, a croce come sul mobile
    tp_text_c(40, 440, 104, "JOYSTICK", 0xFE60, 2);
    // ⚠️ Riquadri larghi 100 a SC3: al massimo 4 caratteri (96 px). «RIGHT»
    //    (120) non ci sta, percio' le sigle inglesi LT / RT / DN.
    tp_cella(210, 126, 100, 54, TR("SU", "UP"),     TP_ST(PAN_UP));
    tp_cella(100, 190, 100, 54, TR("SX", "LT"),     TP_ST(PAN_LEFT));
    tp_cella(320, 190, 100, 54, TR("DX", "RT"),     TP_ST(PAN_RIGHT));
    tp_cella(210, 254, 100, 54, TR("GIU", "DN"),    TP_ST(PAN_DOWN));

    // ---- PULSANTI
    tp_text_c(520, 480, 104, TR("PULSANTI", "BUTTONS"), 0xFE60, 2);
    tp_cella(530, 126, 140, 54, "A", TP_ST(PAN_FIRE));
    tp_cella(690, 126, 140, 54, "B", TP_ST(PAN_EXTRA));
    // ⭐ Il TERZO tasto della plancia (PA6) non ha un bit suo nella maschera dei
    // tasti: manda X e Y nel byte `flags` (vedi `pan_decodifica()` in
    // ec11_mcp.cpp, e il perche' — ogni gioco ha scelto un flag diverso per il
    // proprio terzo pulsante). Percio' il suo stato si legge dai FLAGS, non da
    // `pan`, ed e' l'unico che non passa da TP_ST.
    {
        const int st = (panf & (PAN_FLAG_X | PAN_FLAG_Y)) ? 2
                     : (totf & (PAN_FLAG_X | PAN_FLAG_Y)) ? 1 : 0;
        tp_cella(850, 126, 140, 54, "X", st);
    }
    tp_cella(610, 190, 140, 54, "START", TP_ST(PAN_START));
    tp_cella(770, 190, 140, 54, "COIN",  TP_ST(PAN_COIN));
    // ⚠️ AL MASSIMO 33 caratteri: centrata su una colonna larga 480 px a SC2, il
    // testo puo' SFORARE la colonna e uscire dallo schermo a destra, perche'
    // `tp_text_c` centra e non ritaglia — lo ritaglia `im_fb_text`, PER PIXEL.
    // La prima versione («C = terzo tasto: manda X e Y insieme», 36 car) finiva
    // a x=1048 e si leggeva «insiem». L'ha detto l'ANTEPRIMA, non il conto
    // ([[feedback_fps_a_passo_fisso_sono_ciechi]]).
    // ⭐ Con la MAPPA DEI PULSANTI cambiata la nota di fabbrica diventerebbe
    // falsa: i riquadri mostrano la FUNZIONE che arriva (pan_buttons e' gia'
    // passato dalla mappa), non quale pulsante si e' premuto. Due chiamate
    // intere e non un ternario: l'anteprima estrae le stringhe dalle chiamate.
    if (pan_mappa_di_fabbrica())
        tp_text_c(520, 480, 258, TR("il tasto X manda X e Y insieme",
                                    "button X sends X and Y together"), 0x630C, 2);  // 31
    else
        tp_text_c(520, 480, 258, TR("mappa attiva: vedi la funzione",   // 30 car = la colonna
                                    "mapping on: shows the function"), 0x630C, 2);   // 30

    #undef TP_ST

    // ---- SPINNER (encoder EC11)
    im_fb_text_center(330, TR("SPINNER (manopola EC11)", "SPINNER (EC11 knob)"), 0xFE60, 2);
    const int BX = 162, BW = 700, BY = 352, BH = 34;
    tp_box(BX, BY, BW, BH, 0xFFFF, 0x2104);
    int pieni = paddle * (BW - 4) / 255;
    if (pieni < 0) pieni = 0; else if (pieni > BW - 4) pieni = BW - 4;
    if (pieni > 0) im_fb_rect(BX + 2, BY + 2, pieni, BH - 4, 0x07E0);

    // ⭐ Il conteggio e' quello GREZZO delle transizioni di quadratura (4 per
    // scatto): e' il numero che dice se l'encoder viene letto, indipendentemente
    // dalla sensibilita'. La barra sopra e' invece la racchetta SIMULATA con la
    // sensibilita' scelta nel menu — cosi' si prova anche quella regolazione.
    const char *v = (verso > 0) ? ">>>" : (verso < 0) ? "<<<" : TR("FERMO", "STILL");
    snprintf(riga, sizeof riga, TR("PASSI %ld   SPINNER %d   %s", "STEPS %ld   SPINNER %d   %s"),
             (long)passi, paddle, v);
    im_fb_text_center(398, riga, verso ? 0x07E0 : 0xFFFF, 3);

    // ⛔ Un DECIMALE fatto a mano: `%f` su questa build fa uscire la stringa
    // VUOTA ([[esp32_arduino_no_float_printf]]). Stessa aritmetica di
    // `im_nota_passo`, che e' la riga che l'utente legge nel menu qui sopra: se
    // i due numeri divergessero, uno dei due mentirebbe.
    const int u10 = ec11_passo16(EC11_BASE16) * 5 / 2;
    snprintf(riga, sizeof riga, TR("sensibilita %d  -  passo %d.%d unita per scatto",
                                   "sensitivity %d  -  step %d.%d units per click"),
             ec11_sens_livello(), u10 / 10, u10 % 10);
    im_fb_text_center(432, riga, 0x07FF, 2);

    // ---- piede
    im_fb_text_center(470, TR("verde = arriva dalla PLANCIA    ambra = solo dal GAMEPAD",
                              "green = from the CONTROL PANEL    amber = GAMEPAD only"), // 52
                      0x8C51, 2);
    // ⭐ Le due maschere in esadecimale sono cio' che i giochi VEDONO davvero.
    // Non e' un ornamento da debug: e' il modo di distinguere «il contatto non
    // si chiude» da «si chiude ma non arriva», che sono due guasti diversi con
    // due cure diverse ([[feedback_tasto_esiste_ma_non_arriva]]).
    snprintf(riga, sizeof riga,
             TR("PLANCIA %02X/%02X   TOTALE %02X/%02X   (tasti/flags)",
                "PANEL %02X/%02X   TOTAL %02X/%02X   (buttons/flags)"),
             pan, panf, tot, totf);
    im_fb_text_center(498, riga, 0x630C, 2);

    if (volmode)
        im_fb_text_center(526, TR("MODO VOLUME ATTIVO: lascia il COIN",
                                  "VOLUME MODE ON: release COIN"), 0xFE60, 2);
    im_fb_text_center(554, TR("tieni START ~1 s e torni a IMPOSTAZIONI",
                              "hold START ~1 s to go back to SETTINGS"), 0x8C51, 2);

    // ⭐ Qui la spia dice una cosa in piu' che altrove: se e' SPENTA, i riquadri
    // AMBRA («arriva solo dal gamepad») non possono accendersi per costruzione —
    // il ponte non viene nemmeno ascoltato. Senza, sembrerebbe un guasto del pad.
    ble_icona_disegna(g_fb, LCD_H_RES, LCD_V_RES);

    for (int k = 0; k < 3; k++)     // 3 blit: come gli altri menu del progetto
        lcd.lcd_draw_bitmap(0, 0, LCD_H_RES, LCD_V_RES, g_fb);
}

static void im_test_plancia(void)
{
    // ⚠️ Senza framebuffer non si puo' disegnare niente, e le `im_fb_*` qui
    // scriverebbero in un puntatore nullo. Il ramo esiste per lo stesso motivo
    // di `im_draw_povero`: la PSRAM puo' essere finita. Si dice e si torna.
    if (!g_fb) {
        lcd.clear_fb_black();
        for (int k = 0; k < 3; k++) {
            im_text_direct(250, TR("TEST PLANCIA NON DISPONIBILE",
                                   "PANEL TEST NOT AVAILABLE"), 0xF800, 3);
            im_text_direct(320, TR("PSRAM esaurita", "PSRAM full"), 0x8C51, 2);
        }
        vTaskDelay(pdMS_TO_TICKS(2000));
        return;
    }

    // ⭐ Il conteggio dell'encoder e' MONOTONO e non si azzera: si prende il
    // valore corrente come punto di partenza, esattamente come fa
    // `ark_paddle_aggiorna()`. Partendo da zero, il primo quadro riverserebbe
    // in un colpo tutti gli scatti fatti prima di entrare qui.
    int32_t prec   = ec11_conteggio();
    int32_t base   = prec;              // per mostrare i passi FATTI QUI
    int32_t resto16 = 0;
    int     paddle  = 128;              // racchetta simulata, parte a meta'
    int     verso   = 0;
    uint32_t verso_t0 = 0, start_t0 = 0;
    const int p16 = ec11_passo16(EC11_BASE16);

    // impronta dello stato disegnato: si ridisegna SOLO quando cambia qualcosa.
    // ⭐ Un ridisegno e' un memset da 1,2 MB piu' tre blit: farlo a vuoto 25
    // volte al secondo sarebbe lavoro buttato, e su un pannello fermo si
    // vedrebbe come sfarfallio ([[feedback_vol_bar_no_flicker]]).
    uint32_t impronta = 0xFFFFFFFFu;
    bool primo = true;

    for (;;) {
        const uint8_t pan  = pan_buttons();
        const uint8_t panf = pan_flags();
        const uint8_t tot  = bt_raw_buttons();
        const uint8_t totf = bt_raw_flags();
        const bool    vm   = bt_vol_mode();

        // --- encoder: delta dal giro prima, col resto accumulato (⛔ la
        // frazione NON si butta: ai livelli bassi uno scatto varrebbe zero e la
        // barra non si muoverebbe mai. E' la riga di `ark_paddle_aggiorna()`.)
        const int32_t ora   = ec11_conteggio();
        const int32_t tot16 = (ora - prec) * p16 + resto16;
        const int de = (int)(tot16 / 16);
        resto16 = tot16 - (int32_t)de * 16;
        prec = ora;
        if (de) {
            paddle += de;
            if (paddle < 0) paddle = 0; else if (paddle > 255) paddle = 255;
            verso = (de > 0) ? +1 : -1;
            verso_t0 = millis();
        } else if (verso && (millis() - verso_t0) > TP_VERSO_MS) {
            verso = 0;
        }

        // --- uscita: START TENUTO (vedi TP_USCITA_MS)
        if (tot & PAN_START) {
            const uint32_t now = millis();
            if (start_t0 == 0) start_t0 = now ? now : 1;
            if ((now - start_t0) >= TP_USCITA_MS) break;
        } else {
            start_t0 = 0;
        }

        // ⚠️ I campi vanno tenuti SEPARATI: impastandone due sugli stessi bit,
        // due stati diversi darebbero la stessa impronta e la schermata non si
        // aggiornerebbe — un difetto che si vedrebbe come «il riquadro non si
        // accende», cioe' accuserebbe il tasto invece del disegno.
        const uint32_t f = ((uint32_t)pan)
                         ^ ((uint32_t)panf   <<  8)
                         ^ ((uint32_t)tot    << 16)
                         ^ ((uint32_t)totf   << 24)
                         ^ ((uint32_t)(paddle & 0xFF) * 0x01010101u)
                         ^ ((uint32_t)(verso + 1) * 0x11111111u)
                         ^ ((uint32_t)(ora - base) * 0x00010001u)
                         ^ (vm ? 0xA5A5A5A5u : 0u);
        if (primo || f != impronta) {
            impronta = f;
            primo = false;
            tp_draw(pan, panf, tot, totf, ora - base, paddle, verso, vm);
        }

        vTaskDelay(pdMS_TO_TICKS(TP_PERIODO_MS));
    }

    // ⛔ Si aspetta il RILASCIO di START prima di tornare: chi rientra nel menu
    // con START ancora premuto ne farebbe scattare il fronte e uscirebbe subito
    // ([[feedback_init_una_volta_sola_vs_rientro]]). Il tetto e' obbligatorio —
    // senza, un contatto incollato terrebbe qui per sempre; e sta a 0,6 s per
    // restare sotto i 3 s di `bt_menu_combo()`, che riavvierebbe la scheda.
    const uint32_t t0 = millis();
    while ((bt_raw_buttons() & PAN_START) && (millis() - t0) < TP_RILASCIO_MS)
        vTaskDelay(pdMS_TO_TICKS(20));
}

// ============================================================================
// MAPPA PULSANTI — la terza voce-AZIONE (17/10/2026, richiesta utente).
//
// Una riga per ognuno dei cinque pulsanti FISICI della plancia, con accanto la
// FUNZIONE che manda. SU/GIU sceglie la riga, SX/DX cambia la funzione; l'ultima
// riga rimette la mappa di fabbrica. Le regole (scambio, COIN/START/A sempre
// presenti, salvataggio in NVS) stanno tutte in ec11_mcp.cpp: qui si disegna e
// si legge il joystick, e basta.
// ⛔ SOLO LA PLANCIA: il gamepad BLE non cambia (scelta dell'utente).
//
// ⭐⭐ PREMENDO UN PULSANTE LA SUA RIGA SI ACCENDE (verde), e si legge da
// `pan_fisici()`, cioe' PRIMA della mappa. Sembra un ornamento ed e' la cosa
// che rende la schermata usabile: chi ha cablato i pulsanti in un altro ordine
// non sa quale dei cinque e' «A» — lo preme e lo vede. E' lo stesso principio
// di TEST PLANCIA ([[feedback_tasto_esiste_ma_non_arriva]]).
//
// ⛔ Il cursore si muove col JOYSTICK, che non passa dalla mappa: qualunque
// mappa si scelga, questa schermata resta comandabile. Ed SX/DX valgono anche
// sulla riga RIPRISTINA — niente FUOCO in questa schermata, perche' il pulsante
// che manda A puo' essere appena cambiato.
// ⛔ L'uscita e' START TENUTO ~1 s, come TEST PLANCIA (il perche' dei tempi sta
// sopra TP_USCITA_MS): vale sia il pulsante START FISICO sia qualunque cosa
// arrivi come START dopo la mappa (il pad, o il pulsante a cui e' stato dato
// START). Cosi' non c'e' mappa che chiuda dentro.
// ============================================================================
// ⭐⭐ 19/10/2026: QUATTRO RIGHE IN PIU' — AUTOFIRE A, AUTOFIRE B, AUTOFIRE X e
// SU/GIU INVERTITI (richiesta utente). Sono interruttori come BLUETOOTH del
// menu (verde ACCESO / rosso SPENTO, stessi colori), e SX/DX li accende e li
// spegne. Il contratto (solo plancia, COIN/START non pulsano mai) sta in
// ec11_mcp.h. Le righe AUTOFIRE si accendono anche loro premendo il pulsante.
#define MAPP_RIGA0   124      // y della prima riga (140 con sei righe)
#define MAPP_RIGA_H  38       // 60 con sei righe: con dieci non ci stavano
#define MAPP_BOX_H   34       // 48 con sei righe
#define MAPP_FIS_X   124      // colonna del pulsante FISICO (150 con sei righe)
#define MAPP_FUN_X   560      // colonna della FUNZIONE (574 con sei righe)
#define MAPP_BOX_W   356      // 300 con sei righe: «INVERTI SU/GIU» e' 336 px, 10 di margine
#define MAPP_OPZ0    PAN_NFIS             // prima riga-interruttore
#define MAPP_NOPZ    4                    // AUTOFIRE A, B, X e SU/GIU
#define MAPP_RIP     (MAPP_OPZ0 + MAPP_NOPZ)
#define MAPP_RIGHE   (MAPP_RIP + 1)
#define MAPP_RIP_Y   (MAPP_RIGA0 + MAPP_RIP * MAPP_RIGA_H)
#define MAPP_RIP_H   MAPP_BOX_H
// Geometria, contata sui 1024x600 come tutto il resto di questo file:
//   titolo SC5                    20..60     stato SC2           72..88
//   intestazioni SC2             100..116
//   righe 0..9 riquadri da 34, passo 38: 124..158 ... riga 8 428..462
//     cursore SC4 (32 px) x 88..120, y+1 · testo SC3 (24 px) y+5
//     pulsante x 124..480 · "->" SC3 x 496..544 · funzione x 560..916
//     ("< INVERTITO >" = 13 car x 24 = 312 px su 356, il piu' lungo)
//   RIPRISTINA                   466..500   x 124..916 (22 car x 24 = 528 su 792)
//   righe in fondo SC2           516 · 540 · 564..580
// ⚠️ Righe centrate a SC2: al massimo 64 caratteri (NOTA_MAX_CAR); la piu'
// lunga qui ne ha 59. L'anteprima: `_verify_gfx/mk_mappa_pulsanti_prev.py`.
static const char *const MAPP_OPZ_NOME[MAPP_NOPZ] =
    { "AUTOFIRE A", "AUTOFIRE B", "AUTOFIRE X", "INVERTI SU/GIU" };
static const char *const MAPP_OPZ_NOME_EN[MAPP_NOPZ] =
    { "AUTOFIRE A", "AUTOFIRE B", "AUTOFIRE X", "SWAP UP/DOWN" };   // <= 14 car.
static const uint8_t MAPP_OPZ_BIT[MAPP_NOPZ] =
    { PAN_OPZ_AF_A, PAN_OPZ_AF_B, PAN_OPZ_AF_X, PAN_OPZ_INV_SG };
// pulsante FISICO che accende la riga premendolo (-1 = nessuno: il joystick
// non e' fra i `pan_fisici()`)
static const int8_t MAPP_OPZ_FIS[MAPP_NOPZ] = { PAN_P_A, PAN_P_B, PAN_P_X, -1 };

static void mapp_draw(int sel, uint8_t fis)
{
    memset(g_fb, 0, (size_t)LCD_H_RES * LCD_V_RES * 2);

    im_fb_text_center(20, TR("MAPPA PULSANTI", "BUTTON MAPPING"), 0xFFE0, 5);
    // ⭐ Senza expander la schermata funziona lo stesso (la mappa si salva e
    // vale dal giorno che la plancia risponde), ma le righe non si
    // accenderebbero mai: va detto, o sembrerebbe un guasto dei pulsanti.
    if (ec11_indirizzo())
        im_fb_text_center(72, TR("solo la plancia del mobile - il gamepad BLE non cambia",
                                 "cabinet control panel only - BLE gamepad unchanged"), // 50
                          0x07E0, 2);
    else
        im_fb_text_center(72, TR("PLANCIA NON TROVATA: la mappa vale quando risponde",
                                 "CONTROL PANEL NOT FOUND: applies once it answers"),   // 48
                          0xF800, 2);

    tp_text_c(MAPP_FIS_X, MAPP_BOX_W, 100, TR("PULSANTE", "BUTTON"),   0xFE60, 2);
    tp_text_c(MAPP_FUN_X, MAPP_BOX_W, 100, TR("FUNZIONE", "FUNCTION"), 0xFE60, 2);

    for (int i = 0; i < PAN_NFIS; i++) {
        const int  y  = MAPP_RIGA0 + i * MAPP_RIGA_H;
        const bool se = (i == sel);
        const bool premuto = (fis >> i) & 1;
        if (se) im_fb_text(88, y + (MAPP_BOX_H - 32) / 2, ">", 0xFFE0, 4);

        // il pulsante FISICO: verde finche' lo si preme
        tp_box(MAPP_FIS_X, y, MAPP_BOX_W, MAPP_BOX_H,
               se ? 0xFFFF : 0x630C, premuto ? 0x07E0 : 0x2104);
        tp_text_c(MAPP_FIS_X, MAPP_BOX_W, y + (MAPP_BOX_H - 24) / 2, pan_fis_nome(i),
                  premuto ? 0x0000 : (se ? 0xFFFF : 0x8C51), 3);

        tp_text_c(MAPP_FIS_X + MAPP_BOX_W, MAPP_FUN_X - MAPP_FIS_X - MAPP_BOX_W,
                  y + (MAPP_BOX_H - 24) / 2, "->", 0x8C51, 3);

        // la FUNZIONE: blu come i riquadri APRI del menu (si cambia, non e'
        // uno stato acceso/spento), con le frecce sulla riga scelta
        im_fb_rect(MAPP_FUN_X, y, MAPP_BOX_W, MAPP_BOX_H, se ? 0x02BF : 0x0139);
        char t[16];
        const char *fn = pan_funz_nome(pan_mappa_funz(i));
        if (se) snprintf(t, sizeof t, "< %s >", fn);
        else    snprintf(t, sizeof t, "%s", fn);
        tp_text_c(MAPP_FUN_X, MAPP_BOX_W, y + (MAPP_BOX_H - 24) / 2, t, 0xFFFF, 3);
    }

    // --- le quattro righe-INTERRUTTORE (19/10/2026)
    const uint8_t opz = pan_opzioni();
    for (int k = 0; k < MAPP_NOPZ; k++) {
        const int  r  = MAPP_OPZ0 + k;
        const int  y  = MAPP_RIGA0 + r * MAPP_RIGA_H;
        const bool se = (r == sel);
        const bool premuto = MAPP_OPZ_FIS[k] >= 0 && ((fis >> MAPP_OPZ_FIS[k]) & 1);
        const bool on = (opz & MAPP_OPZ_BIT[k]) != 0;
        if (se) im_fb_text(88, y + (MAPP_BOX_H - 32) / 2, ">", 0xFFE0, 4);

        tp_box(MAPP_FIS_X, y, MAPP_BOX_W, MAPP_BOX_H,
               se ? 0xFFFF : 0x630C, premuto ? 0x07E0 : 0x2104);
        tp_text_c(MAPP_FIS_X, MAPP_BOX_W, y + (MAPP_BOX_H - 24) / 2,
                  TR(MAPP_OPZ_NOME[k], MAPP_OPZ_NOME_EN[k]),
                  premuto ? 0x0000 : (se ? 0xFFFF : 0x8C51), 3);

        // stessi colori dell'interruttore BLUETOOTH del menu
        im_fb_rect(MAPP_FUN_X, y, MAPP_BOX_W, MAPP_BOX_H,
                   on ? (se ? 0x05E0 : 0x0300) : (se ? 0x7000 : 0x3000));
        const char *v = (k == MAPP_NOPZ - 1)
                      ? (on ? TR("INVERTITO", "SWAPPED") : TR("NORMALE", "NORMAL"))
                      : (on ? TR("ACCESO", "ON")         : TR("SPENTO", "OFF"));
        char t[16];
        if (se) snprintf(t, sizeof t, "< %s >", v);
        else    snprintf(t, sizeof t, "%s", v);
        tp_text_c(MAPP_FUN_X, MAPP_BOX_W, y + (MAPP_BOX_H - 24) / 2, t, 0xFFFF, 3);
    }

    // la riga RIPRISTINA dice anche se serve: con TUTTO gia' di fabbrica (mappa
    // e interruttori) scrive che lo e', cosi' premere SX/DX li' non sembra un
    // comando perso
    const bool sr = (sel == MAPP_RIP);
    if (sr) im_fb_text(88, MAPP_RIP_Y + (MAPP_RIP_H - 32) / 2, ">", 0xFFE0, 4);
    im_fb_rect(MAPP_FIS_X, MAPP_RIP_Y, MAPP_FUN_X + MAPP_BOX_W - MAPP_FIS_X, MAPP_RIP_H,
               sr ? 0x02BF : 0x0139);
    if (pan_mappa_di_fabbrica() && opz == 0)
        tp_text_c(MAPP_FIS_X, MAPP_FUN_X + MAPP_BOX_W - MAPP_FIS_X,
                  MAPP_RIP_Y + (MAPP_RIP_H - 24) / 2,
                  TR("MAPPA ORIGINALE ATTIVA", "FACTORY MAPPING ACTIVE"), 0xFFFF, 3);
    else
        tp_text_c(MAPP_FIS_X, MAPP_FUN_X + MAPP_BOX_W - MAPP_FIS_X,
                  MAPP_RIP_Y + (MAPP_RIP_H - 24) / 2,
                  TR("RIPRISTINA ORIGINALI", "RESTORE FACTORY"), 0xFFFF, 3);

    // la prima riga in fondo spiega la riga SCELTA
    if (sel < MAPP_OPZ0)
        im_fb_text_center(516, TR("premi un pulsante: si accende. COIN START A non spariscono",
                                  "press a button: it lights up. COIN START A always stay"), // 54
                          0x07FF, 2);
    else if (sel < MAPP_OPZ0 + MAPP_NOPZ - 1)
        im_fb_text_center(516, TR("tenuto premuto spara a raffica (mai se fa COIN o START)",
                                  "held down it fires repeatedly (never as COIN or START)"), // 54
                          0x07FF, 2);
    else if (sel == MAPP_OPZ0 + MAPP_NOPZ - 1)
        im_fb_text_center(516, TR("il joystick della plancia: SU e GIU scambiati, anche qui",
                                  "the panel joystick: UP and DOWN swapped, here too"),     // 49
                          0x07FF, 2);
    else
        im_fb_text_center(516, TR("rimette mappa, autofire e joystick come di fabbrica",
                                  "puts mapping, autofire and joystick back to factory"),   // 51
                          0x07FF, 2);
    if (sr)
        im_fb_text_center(540, TR("SU/GIU scegli    SX/DX ripristina",
                                  "UP/DOWN select    LEFT/RIGHT restores"), 0xFFFF, 2);
    else if (sel >= MAPP_OPZ0)
        im_fb_text_center(540, TR("SU/GIU scegli    SX/DX accende e spegne",
                                  "UP/DOWN select    LEFT/RIGHT turns on/off"), 0xFFFF, 2);
    else
        im_fb_text_center(540, TR("SU/GIU scegli    SX/DX cambia funzione",
                                  "UP/DOWN select    LEFT/RIGHT changes function"), 0xFFFF, 2);
    im_fb_text_center(564, TR("tieni START ~1 s e torni a IMPOSTAZIONI",
                              "hold START ~1 s to go back to SETTINGS"), 0x8C51, 2);

    ble_icona_disegna(g_fb, LCD_H_RES, LCD_V_RES);
    for (int k = 0; k < 3; k++)     // 3 blit: come gli altri menu del progetto
        lcd.lcd_draw_bitmap(0, 0, LCD_H_RES, LCD_V_RES, g_fb);
}

static void im_mappa_pulsanti(void)
{
    if (!g_fb) {
        lcd.clear_fb_black();
        for (int k = 0; k < 3; k++) {
            im_text_direct(250, TR("MAPPA PULSANTI NON DISPONIBILE",
                                   "BUTTON MAPPING NOT AVAILABLE"), 0xF800, 3);
            im_text_direct(320, TR("PSRAM esaurita", "PSRAM full"), 0x8C51, 2);
        }
        vTaskDelay(pdMS_TO_TICKS(2000));
        return;
    }

    int sel = 0;
    // ⭐ `bt_get_buttons()` e non la maschera grezza: nel modo volume (COIN
    // tenuto 2 s) maschera SU/GIU, e il cursore non deve muoversi mentre si
    // regola il volume. Il joystick non passa dalla mappa, quindi qui la mappa
    // non conta per niente.
    uint8_t prev = bt_get_buttons();
    uint32_t start_t0 = 0;
    uint32_t impronta = 0xFFFFFFFFu;
    bool primo = true;

    for (;;) {
        const uint8_t b    = bt_get_buttons();
        const uint8_t edge = b & ~prev;
        prev = b;
        const uint8_t fis  = pan_fisici();

        if (edge & B_UP)   sel = (sel - 1 + MAPP_RIGHE) % MAPP_RIGHE;
        if (edge & B_DOWN) sel = (sel + 1) % MAPP_RIGHE;
        if (edge & (B_LEFT | B_RIGHT)) {
            if (sel < PAN_NFIS)       pan_mappa_cambia(sel, (edge & B_RIGHT) ? +1 : -1);
            else if (sel < MAPP_RIP)  // interruttore: SX e DX lo ribaltano tutti e due
                pan_opzioni_imposta((uint8_t)(pan_opzioni() ^ MAPP_OPZ_BIT[sel - MAPP_OPZ0]));
            else                      pan_mappa_ripristina();
        }

        // --- uscita: START TENUTO, fisico oppure come funzione (vedi sopra)
        const bool st = (fis & (1u << PAN_P_START)) || (bt_raw_buttons() & B_START);
        if (st) {
            const uint32_t now = millis();
            if (start_t0 == 0) start_t0 = now ? now : 1;
            if ((now - start_t0) >= TP_USCITA_MS) break;
        } else {
            start_t0 = 0;
        }

        // si ridisegna SOLO quando cambia qualcosa (come TEST PLANCIA): 4 bit
        // di riga (0..9), 5 di pulsanti premuti, 15 di mappa, 1 di plancia, 4
        // di interruttori — campi separati, 29 bit
        const uint32_t f = (uint32_t)sel
                         | ((uint32_t)(fis & 0x1F) << 4)
                         | ((uint32_t)pan_mappa_funz(0) <<  9)
                         | ((uint32_t)pan_mappa_funz(1) << 12)
                         | ((uint32_t)pan_mappa_funz(2) << 15)
                         | ((uint32_t)pan_mappa_funz(3) << 18)
                         | ((uint32_t)pan_mappa_funz(4) << 21)
                         | ((uint32_t)(ec11_indirizzo() != 0) << 24)
                         | ((uint32_t)(pan_opzioni() & PAN_OPZ_TUTTE) << 25);
        if (primo || f != impronta) {
            impronta = f;
            primo = false;
            mapp_draw(sel, fis);
        }

        vTaskDelay(pdMS_TO_TICKS(TP_PERIODO_MS));
    }

    // ⛔ Si aspetta il RILASCIO di START, col tetto di 0,6 s: stessa ragione e
    // stessi tempi di TEST PLANCIA (sotto i 3 s di `bt_menu_combo()`).
    const uint32_t t0 = millis();
    while (((pan_fisici() & (1u << PAN_P_START)) || (bt_raw_buttons() & B_START))
           && (millis() - t0) < TP_RILASCIO_MS)
        vTaskDelay(pdMS_TO_TICKS(20));
}

// ============================================================================
// FILE MANAGER WIFI — la seconda voce-AZIONE (12/10/2026). Tutto il lavoro sta
// in wifi_fm.cpp; qui solo il ramo «PSRAM finita», come per TEST PLANCIA.
// ============================================================================
static void im_wifi_fm(void)
{
    if (!g_fb) {
        lcd.clear_fb_black();
        for (int k = 0; k < 3; k++) {
            im_text_direct(250, TR("FILE MANAGER NON DISPONIBILE",
                                   "FILE MANAGER NOT AVAILABLE"), 0xF800, 3);
            im_text_direct(320, TR("PSRAM esaurita", "PSRAM full"), 0x8C51, 2);
        }
        vTaskDelay(pdMS_TO_TICKS(2000));
        return;
    }
    wifi_fm_schermata(g_fb);
}

// ============================================================================
// INFO — la quarta voce-AZIONE (27/10/2026). Le stesse scritte della InfoMenu
// dello SPINNERINO PLUS NUOVO MENU (boot_menu.cpp), disegnate sul framebuffer
// 1024x600 di questo menu. Nomi e canale restano uguali nelle due lingue.
// Geometria (y, px):
//   INFO SC6               20..68     linea 82..85
//   VERSIONE SOFTWARE SC3 108..132    numero SC5 142..182
//   ULTIMA MODIFICA SC2   200..216    data SC3 224..248
//   PROGETTO ... SC3      276..300    MARCO PRUNCA SC5 310..350
//   CON IL SUPPORTO SC3   378..402    DAVIDE GATTI SC5 412..452
//   DEL CANALE SC2        466..482    SURVIVAL HACKING SC3 492..516
//   comandi SC2           570..586
// La riga piu' larga: «PROGETTO REALIZZATO DA» 22 car. x 24 = 528 px su 1024.
// ⛔ Si esce sul FRONTE di FUOCO o START: `prev` parte dai tasti di adesso,
// cosi' il FUOCO che ha aperto la schermata non la richiude subito. Al ritorno
// il ciclo del menu risincronizza il suo `prev`, quindi lo START di uscita non
// chiude anche IMPOSTAZIONI.
// ============================================================================
static void im_info(void)
{
    if (!g_fb) {
        lcd.clear_fb_black();
        for (int k = 0; k < 3; k++) {
            im_text_direct(200, "INFO", 0xFFE0, 5);
            char v[40];
            snprintf(v, sizeof v, "%s %s - %s", TR("VERSIONE", "VERSION"),
                     SW_VERSIONE, SW_DATA);
            im_text_direct(300, v, 0xFFFF, 3);
        }
        vTaskDelay(pdMS_TO_TICKS(2000));
        return;
    }

    memset(g_fb, 0, (size_t)LCD_H_RES * LCD_V_RES * 2);
    im_fb_text_center(20, "INFO", 0xFFE0, 6);
    im_fb_rect(140, LINEA_Y, LCD_H_RES - 280, 3, 0x630C);

    im_fb_text_center(108, TR("VERSIONE SOFTWARE", "SOFTWARE VERSION"), 0x07FF, 3);
    im_fb_text_center(142, SW_VERSIONE, 0xFFFF, 5);
    im_fb_text_center(200, TR("ULTIMA MODIFICA", "LAST CHANGE"), 0x8C51, 2);
    im_fb_text_center(224, SW_DATA, 0xFFFF, 3);

    im_fb_text_center(276, TR("PROGETTO REALIZZATO DA", "PROJECT BY"), 0x07FF, 3);
    im_fb_text_center(310, "MARCO PRUNCA", 0xFFFF, 5);

    im_fb_text_center(378, TR("CON IL SUPPORTO DI", "WITH THE SUPPORT OF"), 0x07FF, 3);
    im_fb_text_center(412, "DAVIDE GATTI", 0xFFFF, 5);
    im_fb_text_center(466, TR("DEL CANALE YOUTUBE", "OF THE YOUTUBE CHANNEL"), 0x8C51, 2);
    im_fb_text_center(492, "SURVIVAL HACKING", 0xFE60, 3);

    im_fb_text_center(570, TR("FUOCO o START: torna a IMPOSTAZIONI",
                              "FIRE or START: back to SETTINGS"), 0xFFFF, 2);

    ble_icona_disegna(g_fb, LCD_H_RES, LCD_V_RES);
    for (int k = 0; k < 3; k++)     // 3 blit: come gli altri menu del progetto
        lcd.lcd_draw_bitmap(0, 0, LCD_H_RES, LCD_V_RES, g_fb);

    uint8_t prev = bt_get_buttons();
    for (;;) {
        const uint8_t b    = bt_get_buttons();
        const uint8_t edge = b & ~prev;
        prev = b;
        if (edge & (B_FIRE | B_START)) break;
        vTaskDelay(pdMS_TO_TICKS(30));
    }
}

// ---------------------------------------------------------------- pubblico
void impostazioni_menu_start(void)
{
    bt_input_begin();                 // idempotente (il chooser l'ha gia' chiamata)
    lcd.clear_fb_black();

    g_fb = (uint16_t *)heap_caps_malloc((size_t)LCD_H_RES * LCD_V_RES * 2,
                                        MALLOC_CAP_SPIRAM);
    int sel = 0;
    if (g_fb) im_draw(sel);
    else      im_draw_povero(sel);

    uint8_t prev = bt_get_buttons();
    for (;;) {
        const uint8_t b    = bt_get_buttons();
        const uint8_t edge = b & ~prev;
        prev = b;
        // COIN tenuto 2 s = VOLUME: barra a schermo e giro saltato (menu_volume.h)
        if (menu_volume(false)) { vTaskDelay(pdMS_TO_TICKS(30)); continue; }

        bool cambiato = false;
        if (NVOCI > 1) {
            if (edge & B_UP)   { sel = (sel - 1 + NVOCI) % NVOCI; cambiato = true; }
            if (edge & B_DOWN) { sel = (sel + 1) % NVOCI;         cambiato = true; }
        }
        // ⛔ SX/DX valgono solo per le voci CON un valore: su una voce-AZIONE
        // `leggi` e `scrivi` sono nullptr. La guardia e' sulla FORMA della voce,
        // non su quale voce sia ([[feedback_guardia_sbagliata_sull_input]]).
        if (!VOCI[sel].azione) {
            if (edge & B_LEFT) {
                const int v = VOCI[sel].leggi() - 1;
                if (v >= VOCI[sel].minimo) { VOCI[sel].scrivi(v); cambiato = true; }
            }
            if (edge & B_RIGHT) {
                const int v = VOCI[sel].leggi() + 1;
                if (v <= VOCI[sel].massimo) { VOCI[sel].scrivi(v); cambiato = true; }
            }
        } else if (edge & B_FIRE) {
            VOCI[sel].azione();
            // ⛔⛔ AL RITORNO SI RISINCRONIZZA `prev`, e non e' un dettaglio: la
            // schermata di prova si chiude tenendo START, quindi al rientro
            // START e' ANCORA premuto. Senza questa riga il `prev` di prima
            // varrebbe zero, il fronte di START scatterebbe subito e il menu si
            // chiuderebbe da solo — cioe' uscendo dal test si tornerebbe al
            // menu di avvio invece che a IMPOSTAZIONI, e sembrerebbe un difetto
            // del test ([[feedback_init_una_volta_sola_vs_rientro]]: chi cambia
            // uno stato condiviso scrive anche il percorso di RIENTRO).
            prev = bt_get_buttons();
            cambiato = true;
        }
        if (cambiato) { if (g_fb) im_draw(sel); else im_draw_povero(sel); }

        if (edge & B_START) break;
        vTaskDelay(pdMS_TO_TICKS(30));
    }

    if (g_fb) { heap_caps_free(g_fb); g_fb = nullptr; }
    menu_torna_al_boot();             // «ATTENDI...», pannello spento, riavvio (chooser.h)
}

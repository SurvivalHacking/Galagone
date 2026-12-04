// ============================================================================
// calib_menu.cpp — voce 6 del menu di avvio: "CALIBRAZIONE DISPLAY".
//
// NOVE voci:
//   VAI IN ORIZZONTALE · VAI IN VERTICALE   -> la rotazione, guidata dalle camme
//   RECUPERO ORIZZONTALE · RECUPERO VERTICALE -> il gioco degli ingranaggi
//   VELOCITA' · VERSO · TIENI COPPIA · MOTORE -> COME si muove
//   TEST FINECORSA                          -> i contatti funzionano?
// ⭐ 18/11/2026: DUE microswitch (H sul GPIO 5, V sul GPIO 47): la riga di stato
// mostra CHIUSO/APERTO di ciascuno.
//
// ⛔ Non c'e' nessuna voce che sposti il pannello di N passi «a mano» (i vari
// MUOVI 1/10/100/500 delle stesure vecchie), ne' una misura della corsa, ne' un
// azzeramento: le due posizioni le danno le due camme del microswitch.
// ⭐ Il RECUPERO non e' una di quelle voci: non porta il pannello da nessuna
// parte, dice solo di quanto rifinire DOPO che la camma ha gia' fermato la
// corsa. La riga ULTIMA CORSA in alto serve a sceglierlo con un numero in mano
// (quanti mezzi passi valgono 90 gradi) invece che a tentativi.
// ⛔ Non c'e' nemmeno «SALVA»: le impostazioni si scrivono in NVS da sole
// appena cambiano.
//
// ⭐⭐ QUESTO MENU NON TOCCA PIU' LA SD (2026-08-19). Lo sfondo e' una foto
// DEDICATA — l'officina coi cabinati — che sta in FLASH
// (`machines/calib/calib_bg.h`, 1024x600 nativi, 1.228.800 byte). Prima era il
// `menubg.scr` condiviso, letto dalla card all'ingresso.
// ⚠️ Il motivo non e' estetico: qui si comanda il MOTORE, e lo spunto sulla
// stessa rete 5V puo' far cadere la tensione — una lettura della card in quel
// momento era il caso peggiore. Ora quella lettura non esiste proprio.
// ============================================================================
#include <Arduino.h>
#include <string.h>
#include <stdio.h>
#include "esp_heap_caps.h"
#include "esp_system.h"          // esp_restart
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "chooser.h"            // menu_torna_al_boot(): «ATTENDI...» all'uscita
#include "input_bt.h"
#include "menu_volume.h"    // il volume si regola anche nei menu
#include "font8x8.h"
#include "ble_icona.h"          // spia BLUETOOTH in alto a destra
#include "schermo.h"
#include "calib_menu.h"
#include "lingua.h"             // TR(): scritte in italiano / inglese
// ⭐ Lo sfondo dedicato, in FLASH (1024x600 RGB565 nativo, 1.228.800 byte).
// Si rifa' con `convert_calib_bg.py` da `ROMS/sfondo per menu calibrazione
// display.jpeg`. Da quando c'e' questo, `sd_rom.h` qui non serve piu'.
#include "machines/calib/calib_bg.h"

extern jd9165_lcd lcd;

// bit gamepad (come chooser.cpp / shmup_menu.cpp)
#define B_LEFT  0x01
#define B_RIGHT 0x02
#define B_UP    0x04
#define B_DOWN  0x08
#define B_FIRE  0x10
#define B_START 0x20

static uint16_t *g_fb = nullptr;
static char      g_msg[64] = "";          // esito dell'ultima azione

// ⭐ I DUE GRIGI del menu. Erano 0x9CD3 e 0x8C51, cioe' due grigi MEDI: sul
// vecchio sfondo quasi nero andavano benissimo, sulla foto dell'officina a piena
// luminosita' sparivano — il grigio medio non si stacca da un'immagine fatta
// quasi tutta di toni medi, nemmeno con l'ombra dietro.
// Schiariti: la selezione resta comunque riconoscibile dal cursore `>` e dal
// valore GIALLO, non dal fatto che le altre righe siano spente.
#define CB_GRIGIO   0xD69A      // nomi delle voci NON selezionate
#define CB_GRIGIO2  0xC618      // valori non selezionati, aiuto, ULTIMA CORSA

// ------------------------------------------------------------------ testo
// ⭐⭐ OGNI GLIFO HA UN'OMBRA NERA, e serve a una cosa sola: **lasciare lo
// sfondo a piena luminosita'**. La richiesta era «lo sfondo piu' visibile», e la
// strada ovvia — smettere di attenuarlo — rendeva illeggibili le sette righe
// grigie non selezionate, che finivano dentro la foto dell'officina (si vede in
// `_verify_gfx/calib_sfondo_0.png` senza ombra). Riscurire lo sfondo per
// rimediare sarebbe stato tornare al punto di partenza: si e' invece staccato il
// TESTO dallo sfondo, che e' il pezzo giusto da cambiare.
// ⚠️ Il verso dell'ombra e' in basso a destra e lo scostamento CRESCE con la
// scala (`SC/2`, minimo 1): a scala 2 e' 1 px, a scala 4 sono 2 — cosi' il
// titolo grande e le righe piccole restano coerenti.
// Costo: si disegna il glifo due volte in un MENU, dove non c'e' nessun budget
// di quadro da rispettare.
static void cb_glifo(int x, int y, const char *s, uint16_t fg, int SC)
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

static void cb_text(int x, int y, const char *s, uint16_t fg, int SC)
{
    const int omb = (SC / 2) > 1 ? (SC / 2) : 1;
    cb_glifo(x + omb, y + omb, s, 0x0000, SC);   // prima l'ombra
    cb_glifo(x,       y,       s, fg,     SC);   // poi il testo
}

static void cb_text_center(int y, const char *s, uint16_t fg, int SC)
{
    int x = (LCD_H_RES - (int)strlen(s) * 8 * SC) / 2;
    if (x < 0) x = 0;
    cb_text(x, y, s, fg, SC);
}

// ------------------------------------------------------------------ voci
enum { R_VAI_H = 0, R_VAI_V, R_REC_H, R_REC_V, R_VEL, R_VERSO, R_HOLD, R_MOTORE, R_TEST, R_N };

static const char *R_NOME[R_N] = {
    "VAI IN ORIZZONTALE",
    "VAI IN VERTICALE",
    "RECUPERO ORIZZONTALE",
    "RECUPERO VERTICALE",
    "VELOCITA'",
    "VERSO",
    "TIENI COPPIA",
    "MOTORE",
    "TEST FINECORSA",
};
// ⚠️ Stesso limite dei nomi italiani: 20 caratteri a SC3 (vedi cb_draw)
static const char *R_NOME_EN[R_N] = {
    "GO HORIZONTAL",
    "GO VERTICAL",
    "HORIZONTAL TRIM",
    "VERTICAL TRIM",
    "SPEED",
    "DIRECTION",
    "HOLD TORQUE",
    "MOTOR",
    "LIMIT SWITCH TEST",
};

// righe di VALORE (SIN/DES) contro righe di AZIONE (FIRE)
static bool riga_lr(int r) { return (r >= R_REC_H && r <= R_MOTORE); }

// ripetizione tenendo premuto: sui NUMERI (recuperi, velocita'), non sugli
// interruttori — che si accenderebbero e spegnerebbero dieci volte
static bool riga_ripete(int r) { return (r == R_REC_H || r == R_REC_V || r == R_VEL); }

#define REC_PASSO 10        // di quanto cambia il recupero a ogni SIN/DES

static void cb_valore(int r, char *out, size_t n)
{
    switch (r) {
        case R_REC_H:  snprintf(out, n, "< %+d >", schermo_recupero(SCHERMO_ORIZZONTALE)); break;
        case R_REC_V:  snprintf(out, n, "< %+d >", schermo_recupero(SCHERMO_VERTICALE)); break;
        // ⭐ Livello E tempo insieme: «5» da solo non dice quanto ci mette, e il
        // tempo da solo era il difetto di prima (un numero che SALE mentre la
        // velocita' SCENDE). Il livello e' cio' che si regola, l'us e' il dato.
        case R_VEL:    snprintf(out, n, "< %d/%d - %lu us >", schermo_vel_livello(),
                                SCHERMO_VEL_MAX, (unsigned long)schermo_step_us()); break;
        case R_VERSO:  snprintf(out, n, "< %s >", schermo_verso_inv() ? TR("INVERTITO", "REVERSED")
                                                                      : TR("NORMALE", "NORMAL")); break;
        case R_HOLD:   snprintf(out, n, "< %s >", schermo_hold() ? TR("SI", "YES") : "NO"); break;
        case R_MOTORE: snprintf(out, n, "< %s >", schermo_abilitato() ? TR("ATTIVO", "ON")
                                                                      : TR("SPENTO", "OFF")); break;
        default:       out[0] = 0; break;
    }
}

// ------------------------------------------------------------------ disegno
static void cb_draw(int sel)
{
    if (!g_fb) return;
    // ⭐ Lo sfondo dedicato, da FLASH: nessuna SD, nessuna allocazione.
    memcpy(g_fb, calib_bg, (size_t)LCD_H_RES * LCD_V_RES * 2);
    // ⭐ Quanto resta della foto, in PERCENTUALE. 100 = piena, 0 = nera.
    // ⚠️ Prima era «quante volte si dimezza», e per questo non andava bene: gli
    // unici valori possibili erano 100, 50, 25, e «un po' meno di 100» non
    // esisteva. Un dimezzamento e' un salto enorme. Con la percentuale il
    // numero si sceglie fine, ed e' l'UNICA cosa da toccare.
    // Scelto **40** dall'utente, dopo aver guardato la scaletta affiancata che
    // genera `python _verify_gfx/mk_calib_sfondo.py` (100 / 85 / 70 / 55 / 40).
    // Storia dei tentativi, per non rifarli: 25 (com'era col vecchio menubg,
    // «troppo poco»), 100 («troppo visibile»), 70, e infine 40.
    #define CB_SFONDO_PCT 40
#if CB_SFONDO_PCT < 100
    {
        // tabelle dei canali: 32 valori per rosso e blu, 64 per il verde. Cosi'
        // si scala una volta sola per LIVELLO e non per pixel — sono 614.400
        // pixel a ogni ridisegno del menu.
        uint8_t t5[32], t6[64];
        for (int i = 0; i < 32; i++) t5[i] = (uint8_t)(i * CB_SFONDO_PCT / 100);
        for (int i = 0; i < 64; i++) t6[i] = (uint8_t)(i * CB_SFONDO_PCT / 100);
        const size_t n = (size_t)LCD_H_RES * LCD_V_RES;
        for (size_t i = 0; i < n; i++) {
            const uint16_t c = g_fb[i];
            g_fb[i] = (uint16_t)((t5[(c >> 11) & 31] << 11)
                               | (t6[(c >>  5) & 63] <<  5)
                               |  t5[ c        & 31]);
        }
    }
#endif

    cb_text_center(30, TR("CALIBRAZIONE DISPLAY", "DISPLAY CALIBRATION"), 0xFFE0, 4);

    const int orient = schermo_orientamento();
    char l[80];
    // ⭐ La riga di stato dice CHIUSO/APERTO per CIASCUN micro, cioe' esattamente
    // cio' che si misura col tester: cosi' un cablaggio sbagliato si vede qui,
    // senza dover interpretare niente. Col contatto NC: in ORIZZONTALE deve
    // dire «MICRO H APERTO  MICRO V CHIUSO», in VERTICALE il contrario, in mezzo
    // alla corsa tutti e due CHIUSI.
    snprintf(l, sizeof(l), TR("MICRO H %s  MICRO V %s   SCHERMO %s",
                              "SWITCH H %s  SWITCH V %s   SCREEN %s"),
             schermo_micro_aperto(SCHERMO_ORIZZONTALE) ? TR("APERTO", "OPEN") : TR("CHIUSO", "CLOSED"),
             schermo_micro_aperto(SCHERMO_VERTICALE)   ? TR("APERTO", "OPEN") : TR("CHIUSO", "CLOSED"),
             (orient == SCHERMO_VERTICALE)   ? TR("VERTICALE", "VERTICAL") :
             (orient == SCHERMO_ORIZZONTALE) ? TR("ORIZZONTALE", "HORIZONTAL")
                                             : TR("NON NOTO", "UNKNOWN"));
    cb_text_center(100, l, 0xFFFF, 2);

    // ⭐ Quanti mezzi passi e' durata l'ultima ricerca della camma. Da camma a
    // camma sono i 90 gradi: e' il numero con cui si sceglie il recupero invece
    // di andare a tentativi. Non decide niente, si legge e basta.
    if (schermo_ultima_corsa() > 0) {
        snprintf(l, sizeof(l), TR("ULTIMA CORSA: %ld mezzi passi", "LAST TRAVEL: %ld half-steps"),
                 schermo_ultima_corsa());
        cb_text_center(122, l, CB_GRIGIO2, 2);
    }

    // ⚠️ Larghezze a scala 3 (24 px per carattere): il nome piu' lungo e'
    // "RECUPERO ORIZZONTALE" (20 = 480 px) e il valore piu' lungo "< INVERTITO >"
    // (13 = 312 px). 170+480 = 650 < 700, e 700+312 = 1012 < 1024: ci stanno.
    // ⚠️ Nove righe: 148 + 8*40 = 468, piu' 24 di altezza = 492, e il messaggio
    // sta a 505. Aggiungendo una decima voce vanno rifatti y0 e passo.
    const int y0 = 148, passo = 40, SC = 3, x_cur = 120, x_nome = 170, x_val = 700;
    for (int r = 0; r < R_N; r++) {
        const int y = y0 + r * passo;
        if (r == sel) cb_text(x_cur, y, ">", 0xFFE0, SC);
        cb_text(x_nome, y, TR(R_NOME[r], R_NOME_EN[r]), (r == sel) ? 0xFFFF : CB_GRIGIO, SC);
        char v[32];
        cb_valore(r, v, sizeof(v));
        if (v[0]) cb_text(x_val, y, v, (r == sel) ? 0xFFE0 : CB_GRIGIO2, SC);
    }

    if (g_msg[0]) cb_text_center(505, g_msg, 0x07FF, 2);
    cb_text_center(540, riga_lr(sel) ? TR("SU/GIU scegli   SIN/DES cambia   START esci",
                                          "UP/DOWN select   LEFT/RIGHT change   START exit")
                                     : TR("SU/GIU scegli   FIRE esegue   START esci",
                                          "UP/DOWN select   FIRE runs   START exit"), CB_GRIGIO2, 2);
    cb_text_center(568, TR("durante la rotazione START ferma tutto",
                           "while rotating, START stops everything"), CB_GRIGIO2, 2);

    ble_icona_disegna(g_fb, LCD_H_RES, LCD_V_RES);       // spia BLUETOOTH
    for (int k = 0; k < 3; k++)          // riempie tutti i framebuffer DPI
        lcd.lcd_draw_bitmap(0, 0, LCD_H_RES, LCD_V_RES, g_fb);
}

// avviso a schermo PRIMA di muovere: la rotazione dura secondi e il menu non
// ridisegna mentre gira, quindi senza avviso sembra bloccata
static void cb_attendi(const char *s)
{
    snprintf(g_msg, sizeof(g_msg), "%s", s);
    cb_draw(-1);
}

static void cb_esito(int err, const char *ok)
{
    switch (err) {
        case SCHERMO_OK:          snprintf(g_msg, sizeof(g_msg), "%s", ok); break;
        case SCHERMO_ERR_OFF:     snprintf(g_msg, sizeof(g_msg), "%s",
                                           TR("MOTORE SPENTO: accendilo qui sotto",
                                              "MOTOR OFF: turn it on below")); break;
        case SCHERMO_ERR_SEMPRE:  snprintf(g_msg, sizeof(g_msg), "%s",
                                           TR("CONTATTO SEMPRE CHIUSO: camma o cablaggio?",
                                              "SWITCH ALWAYS CLOSED: cam or wiring?")); break;
        case SCHERMO_ERR_ANNULLA: snprintf(g_msg, sizeof(g_msg), "%s",
                                           TR("FERMATO CON START", "STOPPED WITH START")); break;
        case SCHERMO_ERR_DUE:     snprintf(g_msg, sizeof(g_msg), "%s",
                                           TR("MICRO H E V PREMUTI INSIEME: filo staccato?",
                                              "SWITCH H AND V BOTH PRESSED: loose wire?")); break;
        case SCHERMO_ERR_TEMPO:   snprintf(g_msg, sizeof(g_msg), "%s",
                                           TR("60 s SENZA SCATTO: motore o micro?",
                                              "60 s WITHOUT A CLICK: motor or switch?")); break;
        case SCHERMO_ERR_VERSO:   snprintf(g_msg, sizeof(g_msg), "%s",
                                           TR("SCATTATO IL MICRO OPPOSTO: cambia VERSO",
                                              "OPPOSITE SWITCH CLICKED: change DIRECTION")); break;
        default:                  snprintf(g_msg, sizeof(g_msg), TR("ERRORE %d", "ERROR %d"), err); break;
    }
}

// Una rotazione, con il numero di mezzi passi che ci sono voluti: e' il dato
// che serve per tarare il recupero, e mostrarlo qui evita di doverlo andare a
// cercare da un'altra parte.
static void cb_vai(int orient)
{
    const char *nome = (orient == SCHERMO_ORIZZONTALE) ? TR("ORIZZONTALE", "HORIZONTAL")
                                                       : TR("VERTICALE", "VERTICAL");
    char att[64], ok[64];
    snprintf(att, sizeof(att), TR("VADO IN %s...", "GOING %s..."), nome);
    cb_attendi(att);

    const int err = schermo_orienta(orient);
    const int rec = schermo_recupero(orient);
    if (rec) snprintf(ok, sizeof(ok), TR("%s - %ld passi %+d di recupero", "%s - %ld steps %+d trim"),
                      nome, schermo_ultima_corsa(), rec);
    else     snprintf(ok, sizeof(ok), TR("%s - %ld passi", "%s - %ld steps"), nome, schermo_ultima_corsa());
    cb_esito(err, ok);
}

// SIN/DES sulle righe di valore. Le impostazioni si salvano da sole.
static void cb_cambia(int r, int d)
{
    switch (r) {
        case R_REC_H:
        case R_REC_V: {
            const int o = (r == R_REC_H) ? SCHERMO_ORIZZONTALE : SCHERMO_VERTICALE;
            schermo_set_recupero(o, schermo_recupero(o) + d * REC_PASSO);
            snprintf(g_msg, sizeof(g_msg), TR("RECUPERO %s %+d mezzi passi", "%s TRIM %+d half-steps"),
                     (o == SCHERMO_ORIZZONTALE) ? TR("ORIZZONTALE", "HORIZONTAL")
                                                : TR("VERTICALE", "VERTICAL"),
                     schermo_recupero(o));
            break;
        }
        case R_VEL:
            // ⭐⭐ IL VERSO ERA AL CONTRARIO DEL NOME: si sommava `d * 100` a un
            // TEMPO, quindi DESTRA faceva RALLENTARE la voce chiamata
            // «VELOCITA'». Ora `d` va sul LIVELLO, e livello alto = piu' veloce.
            schermo_set_vel_livello(schermo_vel_livello() + d);
            snprintf(g_msg, sizeof(g_msg), TR("VELOCITA' %d/%d  (%lu us/passo)", "SPEED %d/%d  (%lu us/step)"),
                     schermo_vel_livello(), SCHERMO_VEL_MAX,
                     (unsigned long)schermo_step_us());
            break;
        case R_VERSO:
            schermo_set_verso_inv(!schermo_verso_inv());
            snprintf(g_msg, sizeof(g_msg), TR("VERSO %s", "DIRECTION %s"),
                     schermo_verso_inv() ? TR("INVERTITO", "REVERSED") : TR("NORMALE", "NORMAL"));
            break;
        case R_HOLD:
            schermo_set_hold(!schermo_hold());
            snprintf(g_msg, sizeof(g_msg), TR("COPPIA DI TENUTA %s", "HOLD TORQUE %s"),
                     schermo_hold() ? TR("SEMPRE ATTIVA (motore caldo)", "ALWAYS ON (motor runs warm)")
                                    : TR("TOLTA A FINE CORSA", "RELEASED AT END OF TRAVEL"));
            break;
        case R_MOTORE:
            schermo_set_abilitato(!schermo_abilitato());
            snprintf(g_msg, sizeof(g_msg), TR("MOTORE %s", "MOTOR %s"),
                     schermo_abilitato() ? TR("ATTIVO", "ON") : TR("SPENTO", "OFF"));
            break;
        default: break;
    }
}

// ------------------------------------------------------------------ menu
// freno d'emergenza passato al driver: la rotazione non ha un limite di passi,
// si ferma sulla camma — o qui, se l'utente preme START.
static bool cb_annulla(void)
{
    return (bt_get_buttons() & B_START) != 0;
}

void calib_menu_start(void)
{
    bt_input_begin();                 // idempotente (il chooser l'ha gia' chiamata)
    schermo_begin();                  // pin a riposo + impostazioni da NVS
    schermo_set_annulla(cb_annulla);
    lcd.clear_fb_black();

    g_fb = (uint16_t *)heap_caps_malloc((size_t)LCD_H_RES * LCD_V_RES * 2, MALLOC_CAP_SPIRAM);
    // ⭐ Lo sfondo e' in FLASH: niente da leggere dalla SD prima di muovere il
    // motore, e niente da liberare all'uscita.

    g_msg[0] = 0;
    int sel = 0;
    cb_draw(sel);

    // ripetizione tenendo premuto SIN/DES: vale per i NUMERI (i due recuperi e
    // la velocita', vedi riga_ripete), non per gli interruttori — che si
    // accenderebbero e spegnerebbero dieci volte
    const uint32_t RIP_DOPO = 400, RIP_OGNI = 120;
    uint8_t  prev = bt_get_buttons();
    uint32_t giu_da = 0, ultima = 0;

    for (;;) {
        const uint8_t b    = bt_get_buttons();
        const uint8_t edge = b & ~prev;
        prev = b;
        // COIN tenuto 2 s = VOLUME: barra a schermo e giro saltato (menu_volume.h)
        if (menu_volume(false)) { vTaskDelay(pdMS_TO_TICKS(30)); continue; }
        const uint32_t now = millis();

        if (edge & B_UP)   { sel = (sel - 1 + R_N) % R_N; g_msg[0] = 0; cb_draw(sel); }
        if (edge & B_DOWN) { sel = (sel + 1) % R_N;       g_msg[0] = 0; cb_draw(sel); }

        if (edge & (B_LEFT | B_RIGHT)) {
            if (riga_lr(sel)) { cb_cambia(sel, (edge & B_RIGHT) ? +1 : -1); cb_draw(sel); }
            giu_da = now; ultima = now;
        } else if ((b & (B_LEFT | B_RIGHT)) && riga_ripete(sel)) {
            if (giu_da && (now - giu_da) > RIP_DOPO && (now - ultima) > RIP_OGNI) {
                cb_cambia(sel, (b & B_RIGHT) ? +1 : -1);
                cb_draw(sel);
                ultima = now;
            }
        } else {
            giu_da = 0;
        }

        if (edge & B_FIRE) {
            switch (sel) {
                case R_VAI_H: cb_vai(SCHERMO_ORIZZONTALE); break;
                case R_VAI_V: cb_vai(SCHERMO_VERTICALE);   break;
                case R_TEST:
                    cb_attendi(TR("PROVO IL CONTATTO...", "TESTING THE SWITCH..."));
                    cb_esito(schermo_test_finecorsa(), TR("CONTATTO OK: cambia stato",
                                                          "SWITCH OK: it changes state"));
                    break;
                default:
                    break;                      // le righe di valore usano SIN/DES
            }
            cb_draw(sel);
            // ⚠️ risincronizza i tasti: la rotazione puo' essere durata secondi,
            // e lo START usato per FERMARLA sarebbe letto qui sotto come «esci».
            prev = bt_get_buttons();
            continue;
        }
        if (edge & B_START) break;

        vTaskDelay(pdMS_TO_TICKS(30));
    }

    schermo_release();                // bobine spente prima di lasciare il menu
    if (g_fb) { heap_caps_free(g_fb); g_fb = nullptr; }
    menu_torna_al_boot();             // «ATTENDI...», pannello spento, riavvio (chooser.h)
}

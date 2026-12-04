// ============================================================================
// chooser.cpp — menu di scelta all'avvio, 6 VOCI in fila:
//   0 PC Engine  1 NEO GEO  2 LASER DISC  3 GIOCHI ARCADE  4 SHOOT'EM UP VERTICALI
//   5 CALIBRAZIONE DISPLAY (utilita': comanda il pannello motorizzato)
//   LASER DISC e GIOCHI ARCADE sono CONTENITORI: aprono un sottomenu coi giochi
//   (i 4 laserdisc -> laserdisc_menu.cpp; gli arcade -> arcade_menu.cpp).
//   Flusso: splash (cold boot) -> questo menu (3 tessere logo) -> ritorna la scelta.
//   Immagini su SD (formato .scr = magic 0x5343 + w,h + RGB565 LE, come lo splash),
//   tessere 160x216 in RADICE:
//     /sdcard/chooser_pce.scr  chooser_laserdisc.scr  chooser_arcade.scr
//   (chooser_dl/ace/dl2/cliff.scr restano su SD: li usa il sottomenu LASER DISC.)
//   La tessera LASER DISC la genera make_chooser3_scr.py.
//   Comandi gamepad: SINISTRA/DESTRA spostano (wrap), FIRE conferma.
// ============================================================================
#include <Arduino.h>
#include <stdio.h>               // fopen/fread per i .mgi del tema
#include "esp_heap_caps.h"
#include "esp_system.h"          // esp_reset_reason()
#include "esp_timer.h"           // esp_timer_get_time(): la scadenza dello splash
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "sd_rom.h"
#include "input_bt.h"
#include "menu_volume.h"    // il volume si regola anche nei menu
#include "menu_ripeti.h"    // tenere premuto ← / → = il carosello scorre di continuo
#include <math.h>           // fabsf/lroundf: posizioni dello scorrimento fluido
#include "fiera.h"          // MODALITA' FIERA: 30 s fermi -> un gioco a caso
#include "font8x8.h"
#include "ble_icona.h"           // spia BLUETOOTH in alto a destra
#include "lingua.h"              // TR(): scritte in italiano / inglese
#include "chooser.h"
#include "schermo.h"             // pannello motorizzato: il menu vuole il monitor dritto
#include "audio_pce.h"           // codec ES8311 + I2S: la musica dello splash
#include "splash_audio.h"        // il PCM, generato da convert_splash_audio.py
#include <Preferences.h>         // SUONO AVVIO acceso/spento (NVS)

extern jd9165_lcd lcd;

// La musica dello splash suona in un TASK, mentre il menu legge i suoi 7,3 MB
// dalla SD: chi sta per COPRIRE lo splash aspetta qui l'ultima nota. Dichiarata
// in cima perche' i due disegni del menu stanno sopra alla sua definizione.
// Dopo la prima volta torna subito, quindi si puo' chiamare a ogni quadro.
static void splash_musica_attendi(void);

// --- layout: 6 tessere 160x216 in fila su 1024x600 ---
//   Compongo TUTTO in un unico framebuffer PSRAM a schermo intero e lo blitto in un
//   colpo solo (0..1024 x 0..600): niente vincoli di allineamento a 16px sulle
//   sotto-immagini, niente corse col DMA asincrono del pannello DPI.
// ⭐ 2026-08-14: QUINTA categoria, «SHOOT'EM UP VERTICALI» — i giochi per cui
// il monitor va girato fisicamente di 90 gradi (shmup_menu.cpp). Aggiungerne
// una e' solo questo numero piu' una riga in ognuno dei cinque array qui sotto:
// sia il tema Magazine Madness sia il menu di ripiego a tessere sono gia'
// scritti su NGAMES, e la finestra scorrevole regge qualunque numero >= 3.
// ⭐ 2026-08-16: SESTA voce, «CALIBRAZIONE DISPLAY» — non e' una categoria di
// giochi ma l'utilita' che comanda il pannello MOTORIZZATO (schermo.cpp).
// ⚠️ Sta nel menu di avvio per una ragione pratica: quando lo schermo e' messo
// di traverso l'unica cosa che si riesce a fare e' rimetterlo dritto, e da qui
// ci si arriva senza entrare in nessun gioco.
// ⚠️ La sua copertina NON viene dalla SD: se ne mancasse anche un solo file il
// tema Magazine Madness cadrebbe INTERO sul menu di ripiego (l'ok della
// chooser_magazine_run e' una AND su tutte le voci). Per questo la si disegna
// nel codice (mm_synth_*), e un eventuale .mgi vero su SD ha comunque la
// precedenza.
// ⭐ 2026-08-22: SETTIMA voce, «GIOCHI SPINNER» — i giochi a manopola
// (spinner_menu.cpp). Per ora ne contiene uno, ARKANOID.
// ⚠️ E' stata messa **IN FONDO**, dopo CALIBRAZIONE DISPLAY, e non in mezzo
// alle altre categorie di giochi: cosi' `SEL_INIZIALE`, `IDX_CALIB` e TUTTI i
// `case` della .ino restano quelli di prima. Su un menu che funziona, spostare
// una voce vuol dire rifare tre cose insieme ([[feedback_costante_del_primo_caso]]),
// e il raggio d'azione della modifica va tenuto stretto
// ([[feedback_una_modifica_per_flash]]). Se un giorno la si vuole PRIMA di
// CALIBRAZIONE, si spostano insieme: questi due indici e lo switch della .ino.
// ⭐ 2026-08-26: OTTAVA voce, «IMPOSTAZIONI» — le regolazioni del mobile
// (impostazioni_menu.cpp). Per ora ne contiene una, la sensibilita' della
// manopola EC11. Anche questa **IN FONDO**, per la stessa ragione della
// settima: cosi' `SEL_INIZIALE`, `IDX_CALIB` e i sei `case` di prima non si
// toccano. Come CALIBRAZIONE e' una voce di SERVIZIO e la sua copertina la
// disegna il firmware: non deve dipendere da nessun file sulla SD.
// ⭐ 2026-09-21: NONA voce, «GIOCHI NES» (nes_menu.cpp, motore nofrendo).
// Anche questa **IN FONDO**, per la stessa ragione delle due precedenti:
// cosi' `SEL_INIZIALE`, `IDX_CALIB`, `IDX_IMPOST` e gli otto `case` di prima
// restano intatti — il raggio d'azione della modifica e' una riga di enum e un
// `case` nuovo ([[feedback_una_modifica_per_flash]]).
// ⚠️ La copertina NON e' di servizio: sta su SD come le altre categorie di
// giochi (`chooser_nes.scr`, 320x432, la genera make_chooser_nes.py). La si
// incontra entrando dal menu di avvio, quindi la SD va bene
// ([[feedback_asset_dove_lo_incontra_l_utente]]).
// ⭐ Le altre otto tessere NON vanno rigenerate: il menu di oggi e' una
// FINESTRA SCORREVOLE di tre tessere grandi e "regge qualunque numero >= 3"
// (vedi il commento sopra `tile_x`), al contrario del vecchio menu a sei
// tessere in fila dove aggiungerne una le stringeva tutte.
#define NGAMES     9
#define IDX_CALIB  5
#define IDX_IMPOST 7
// ⭐ Le voci di SERVIZIO (non categorie di giochi): la loro copertina, se non
// c'e' sulla SD, la sintetizza il firmware. Scritto come FUNZIONE e non come
// due confronti sparsi perche' i punti che devono saperlo sono TRE (le due
// copertine e il titolo del carosello, piu' la tessera del menu classico): la
// terza volta che si scrive `i == IDX_CALIB || i == IDX_IMPOST` e' la volta in
// cui se ne dimentica uno ([[feedback_costante_del_primo_caso]]).
static inline bool voce_di_servizio(int i) { return i == IDX_CALIB || i == IDX_IMPOST; }
// ⭐ VOCE SELEZIONATA ALL'ACCENSIONE (2026-08-21, chiesta dall'utente):
// **3 = GIOCHI ARCADE**, non piu' 0 = PC Engine. E' l'indice dei due array
// qui sotto ed e' lo stesso numero del `case` in `GALAGONE.ino`.
// ⚠️ UNA sola costante, usata da ENTRAMBI i menu (tema Magazine Madness e
// menu classico di ripiego): scriverla due volte vorrebbe dire ritrovarsi un
// giorno con i due menu che partono da voci diverse
// ([[feedback_costante_del_primo_caso]]).
// ⚠️ Se un giorno si aggiunge o si sposta una voce, questo numero va rifatto
// insieme agli array e allo switch della .ino.
#define SEL_INIZIALE 3
#define TW     320               // larghezza tessera (GRANDE: poche categorie)
#define TH     432               // altezza  tessera
#define TGAP   22                // spazio tra tessere
// ⭐ SCORRIMENTO ORIZZONTALE (2026-07-28, con l'aggiunta di NEO GEO).
// Con 4 tessere non ci stanno piu' tutte a schermo: 4*320 + 3*22 = 1346 su 1024.
// Quindi la tessera SELEZIONATA sta sempre al CENTRO e le altre scorrono ai lati:
// muovendo la selezione, i loghi scivolano in orizzontale.
#define TCEN   ((LCD_H_RES - TW) / 2)                  // x della tessera centrale
#define TX0    TCEN
#define TY     ((LCD_V_RES - TH) / 2)   // y tessere (centrato: (600-216)/2 = 192)
#define HL     8                 // spessore cornice (bordo interno alla tessera)
#define FRAME_SEL  0xFFE0        // cornice selezionata: oro
#define FRAME_DIM  0x8C51        // cornice non selezionata: bronzo/grigio

// bit gamepad (come pce_glue / input_bt)
#define B_LEFT  0x01
#define B_RIGHT 0x02
#define B_FIRE  0x10

static const char *SCR_PATH[NGAMES] = {
    "/sdcard/chooser_pce.scr",
    "/sdcard/chooser_neogeo.scr",
    "/sdcard/chooser_laserdisc.scr",
    "/sdcard/chooser_arcade.scr",
    "/sdcard/chooser_shmup.scr",
    "/sdcard/chooser_calib.scr",       // opzionale: se manca la disegno io
    "/sdcard/chooser_spinner.scr",
    "/sdcard/chooser_impostazioni.scr",// opzionale: se manca la disegno io
    "/sdcard/chooser_nes.scr",
};

// solo il nome file, per il messaggio sulla tessera segnaposto quando manca
static const char *SCR_NAME[NGAMES] = {
    "chooser_pce.scr",
    "chooser_neogeo.scr",
    "chooser_laserdisc.scr",
    "chooser_arcade.scr",
    "chooser_shmup.scr",
    "chooser_calib.scr",
    "chooser_spinner.scr",
    "chooser_impostazioni.scr",
    "chooser_nes.scr",
};

static uint16_t *g_fb = nullptr;                          // 1024x600 (allocato nel run)

// posizione della tessera i rispetto a quella al centro (g_sel_draw), le altre a
// distanza (TW+TGAP) per posto. Puo' uscire dallo schermo: fb_put_img e fb_rect
// vanno chiamati solo per le tessere almeno in parte visibili.
// ⚠️ NON e' la selezione a stare sempre al centro: e' una FINESTRA di 3 tessere.
// 3*TW + 2*TGAP = 1004 su 1024, quindi tre ne riempiono lo schermo con 10 px di
// margine per lato. Centrando invece la selezionata, all'avvio (sel=0) restavano
// TCEN=352 px vuoti a sinistra e l'ultima tessera finiva fuori a destra.
// Tenendo il centro nell'intervallo [1, NGAMES-2] lo schermo e' sempre pieno: la
// selezione si sposta DENTRO la finestra ai bordi e la trascina solo in mezzo.
static int g_sel_draw = 0;
static inline int win_center(int sel)
{
    if (NGAMES < 3) return sel;              // meno di 3 tessere: niente finestra
    if (sel < 1)           return 1;
    if (sel > NGAMES - 2)  return NGAMES - 2;
    return sel;
}
static inline int tile_x(int i) { return TCEN + (i - g_sel_draw) * (TW + TGAP); }
static inline bool tile_visible(int i)
{
    const int x = tile_x(i);
    return (x + TW > 0) && (x < LCD_H_RES);
}

// copia un'immagine w x h nel framebuffer alla posizione (x,y), clippata a TWxTH.
//   w = larghezza REALE del file .scr = stride di lettura. Va passata quella vera:
//   se si passa TW mentre il file e' piu' largo (es. una tessera 192x260 vecchia
//   rimasta sulla SD) ogni riga parte sfasata e l'immagine esce OBLIQUA.
static void fb_put_img(const uint16_t *src, int x, int y, int w, int h)
{
    int cw = (w < TW) ? w : TW, ch = (h < TH) ? h : TH;
    for (int r = 0; r < ch; r++)
        memcpy(g_fb + (size_t)(y + r) * LCD_H_RES + x, src + (size_t)r * w, (size_t)cw * 2);
}

// riempie un rettangolo nel framebuffer (assume dentro i bordi schermo)
static void fb_rect(int x, int y, int w, int h, uint16_t c)
{
    for (int r = 0; r < h; r++) {
        uint16_t *row = g_fb + (size_t)(y + r) * LCD_H_RES + x;
        for (int i = 0; i < w; i++) row[i] = c;
    }
}

// cornice (spessore t) disegnata DENTRO i bordi della tessera i (mai fuori schermo)
static void fb_border(int i, int t, uint16_t c)
{
    int x = tile_x(i);
    fb_rect(x,          TY,          TW, t,  c);   // sopra
    fb_rect(x,          TY + TH - t, TW, t,  c);   // sotto
    fb_rect(x,          TY,          t,  TH, c);   // sinistra
    fb_rect(x + TW - t, TY,          t,  TH, c);   // destra
}

// testo font8x8 scalato DENTRO g_fb (per le tessere segnaposto)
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

// tessera segnaposto: il .scr non c'e' sulla SD. Meglio un buco visibile con
// scritto COSA manca che far sparire tutto il menu (com'era prima: bastava un
// file assente per cadere sul PC Engine senza nessun messaggio).
static void fb_placeholder(int i, const char *name)
{
    int x = tile_x(i);
    fb_rect(x, TY, TW, TH, 0x2104);                       // grigio molto scuro
    // ⭐ 14/11/2026: SD non inserita -> non manca UN file, manca la scheda: lo
    // si dice, invece di nove tessere coi nomi dei file.
    if (sd_assente()) {
        fb_text(x + 12, TY + TH / 2 - 40, TR("SD NON", "NO SD"),   0xF800, 3);
        fb_text(x + 12, TY + TH / 2,      TR("INSERITA", "CARD"),  0xF800, 3);
        return;
    }
    fb_text(x + 12, TY + TH / 2 - 40, TR("MANCA", "MISSING"),   0xF800, 2);   // rosso
    fb_text(x + 12, TY + TH / 2 - 10, TR("SU SD:", "FROM SD:"), 0xF800, 2);
    fb_text(x + 8,  TY + TH / 2 + 24, name,     0xFFFF, 1);   // nome file
}

// compone e mostra il menu per la selezione corrente
//   pw/ph = dimensioni REALI di ogni tessera caricata (0 = tessera mancante)
// tessera CALIBRAZIONE DISPLAY del menu classico, disegnata qui per lo stesso
// motivo della copertina del tema: non deve dipendere da un file sulla SD.
static void fb_calib_tile(int i)
{
    const int x = tile_x(i);
    fb_rect(x, TY, TW, TH, 0x18E3);                       // ardesia scura
    fb_rect(x, TY, TW, 6, 0xFE60);
    fb_rect(x, TY + TH - 6, TW, 6, 0xFE60);
    fb_rect(x, TY, 6, TH, 0xFE60);
    fb_rect(x + TW - 6, TY, 6, TH, 0xFE60);

    // ⚠️ Centrate su strlen: le parole inglesi hanno un'altra lunghezza
    //    (al massimo 10 caratteri a SC4 = 320 = la tessera).
    const char *r1 = TR("CALIBRA", "CALIBRATE");
    const char *r2 = TR("ZIONE",   "THE");
    fb_text(x + (TW - (int)strlen(r1) * 8 * 4) / 2, TY + 40,  r1, 0xFFFF, 4);
    fb_text(x + (TW - (int)strlen(r2) * 8 * 4) / 2, TY + 80,  r2, 0xFFFF, 4);
    fb_text(x + (TW - 7 * 8 * 4) / 2, TY + 120, "DISPLAY", 0xFFE0, 4);

    // ⚠️ Le misure stanno DENTRO la tessera (320x432 a partire da TY): fb_rect
    // non ritaglia, e un rettangolo che sfora finirebbe sulla tessera accanto.
    // Stessa disposizione della copertina del tema: i due formati AFFIANCATI.
    const int lw = 120, lh = 72;
    const int x0 = x + (TW - (lw + 24 + lh)) / 2;
    const int cy = TY + 291;
    fb_rect(x0,               cy - lh / 2, lw, 3, 0xFFFF);   // orizzontale
    fb_rect(x0,               cy + lh / 2, lw, 3, 0xFFFF);
    fb_rect(x0,               cy - lh / 2, 3, lh, 0xFFFF);
    fb_rect(x0 + lw - 3,      cy - lh / 2, 3, lh, 0xFFFF);
    const int x1 = x0 + lw + 24;
    fb_rect(x1,               cy - lw / 2, lh, 3, 0x07E0);   // verticale
    fb_rect(x1,               cy + lw / 2, lh, 3, 0x07E0);
    fb_rect(x1,               cy - lw / 2, 3, lw, 0x07E0);
    fb_rect(x1 + lh - 3,      cy - lw / 2, 3, lw, 0x07E0);

    const char *gr = TR("90 GRADI", "90 DEGREES");             // 10 x 24 = 240 < 320
    fb_text(x + (TW - (int)strlen(gr) * 8 * 3) / 2, cy + lw / 2 + 12, gr, 0xFE60, 3);
}

// tessera IMPOSTAZIONI del menu classico, disegnata per lo stesso motivo di
// quella qui sopra: non deve dipendere da un file sulla SD.
static void fb_impost_tile(int i)
{
    const int x = tile_x(i);
    fb_rect(x, TY, TW, TH, 0x18E3);                       // ardesia scura
    fb_rect(x, TY, TW, 6, 0xFE60);
    fb_rect(x, TY + TH - 6, TW, 6, 0xFE60);
    fb_rect(x, TY, 6, TH, 0xFE60);
    fb_rect(x + TW - 6, TY, 6, TH, 0xFE60);

    const char *r1 = TR("IMPOSTA", "CABINET");
    const char *r2 = TR("ZIONI",   "SETTINGS");
    const char *r3 = TR("MOBILE",  "");
    fb_text(x + (TW - (int)strlen(r1) * 8 * 4) / 2, TY + 40,  r1, 0xFFFF, 4);
    fb_text(x + (TW - (int)strlen(r2) * 8 * 4) / 2, TY + 80,  r2, 0xFFFF, 4);
    fb_text(x + (TW - (int)strlen(r3) * 8 * 4) / 2, TY + 120, r3, 0xFFE0, 4);

    // ⚠️ Come per la tessera accanto, le misure stanno DENTRO la tessera
    // (320x432 da TY in giu'): fb_rect non ritaglia, e un rettangolo che sfora
    // finirebbe su quella vicina.
    const int celle = 10, riemp = 6;
    const int cw = 22, ch = 30, gap = 6;
    const int tot = celle * cw + (celle - 1) * gap;
    const int x0  = x + (TW - tot) / 2;
    const int cy  = TY + 291;
    for (int c = 0; c < celle; c++) {
        const int cx = x0 + c * (cw + gap);
        fb_rect(cx, cy - ch / 2, cw, ch, (c < riemp) ? 0xFE60 : 0x2104);
    }

    fb_text(x + (TW - 11 * 8 * 3) / 2, cy + ch / 2 + 20,
            TR("SENSIBILITA", "SENSITIVITY"), 0xFE60, 3);              // 11 car. tutte e due
}

static void draw_menu(uint16_t *panel[NGAMES], const int *pw, const int *ph, int sel)
{
    g_sel_draw = win_center(sel);   // ⭐ la finestra segue la selezione, non la centra
    memset(g_fb, 0, (size_t)LCD_H_RES * LCD_V_RES * 2);   // sfondo nero
    for (int i = 0; i < NGAMES; i++) {
        if (!tile_visible(i)) continue;
        if (panel[i])             fb_put_img(panel[i], tile_x(i), TY, pw[i], ph[i]);
        else if (i == IDX_CALIB)  fb_calib_tile(i);       // disegnata, non da SD
        else if (i == IDX_IMPOST) fb_impost_tile(i);      // idem
        else                      fb_placeholder(i, SCR_NAME[i]);
        fb_border(i, (i == sel) ? HL : 3, (i == sel) ? FRAME_SEL : FRAME_DIM);
    }
    ble_icona_disegna(g_fb, LCD_H_RES, LCD_V_RES);       // spia BLUETOOTH
    spie_sinistra_disegna(g_fb, LCD_H_RES, LCD_V_RES);   // spie AUTOFIRE / FIERA
    // ⭐ ULTIMA COSA PRIMA DI COPRIRE LO SPLASH: il quadro e' gia' composto in
    // `g_fb`, qui si aspetta soltanto l'ultima nota. Cosi' la copertina se ne va
    // con la musica e non un istante dopo. Dopo il primo giro torna subito.
    splash_musica_attendi();
    // blitto 3 volte per riempire tutti i framebuffer DPI (immagine statica, no sfarfallio)
    for (int k = 0; k < 3; k++)
        lcd.lcd_draw_bitmap(0, 0, LCD_H_RES, LCD_V_RES, g_fb);
}

// ----------------------------------------------------------------------------
// La MUSICA dello splash (splash_audio.h: PCM mono 16 bit a PCE_SAMPLERATE).
//
// ⭐ La durata dello splash non e' una costante: **e' la musica**. Il PCM si
// riversa sull'I2S con `audio_pce_write()`, che BLOCCA finche' il DMA non ha
// consumato — quindi il brano scandisce il tempo da se', senza timer e senza
// deriva. E' lo stesso orologio dei task audio di questa console
// ([[feedback_task_audio_indietro_watchdog]]: «la write bloccante e' il mio
// orologio»).
//
// ⛔⛔ E LA MUSICA SUONA IN UN TASK, NON QUI. Primo referto dell'utente:
// *«funziona ma la copertina di splash dura piu' della musica»*. Suonandola sul
// task principale i due tempi si SOMMAVANO: finita l'ultima nota, il menu
// cominciava a leggere **7,35 MB dalla SD** (27 copertine del tema + 1,2 MB di
// fondale) e la copertina restava a schermo tutto quel tempo, perche' nessuno
// ci disegnava sopra. Ora il brano parte in un task e il caricamento avviene
// SOTTO: chi sta per coprire lo splash chiama `splash_musica_attendi()`, quindi
// la copertina se ne va con l'ultima nota e l'accensione dura
// **max(musica, caricamento)** invece della somma.
// ⚠️ Limite dichiarato: se un giorno il caricamento diventasse piu' LUNGO del
// brano, la copertina lo supererebbe di nuovo — la cura in quel caso non e'
// qui, e' alleggerire cio' che il menu legge dalla SD.
// ⭐ Il task e' fatto come i task audio dei giochi — 4096 di stack, priorita' 5,
// core 0 — cioe' si copia la forma che gira invece di inventarne una
// ([[feedback_porta_non_riprogettare]]). Il core e' l'ALTRO rispetto a quello
// che legge la SD, cosi' il DMA non resta a secco durante i 7,3 MB.
//
// ⚠️ RETE DI SICUREZZA, due volte:
//   1. se l'audio non partisse, `audio_pce_write()` torna SUBITO e il ciclo
//      scorrerebbe a vuoto (splash lampo). Per questo l'attesa NON guarda solo
//      il flag: guarda anche una **scadenza calcolata sui campioni**. Con
//      l'audio vivo e' gia' passata, senza audio e' lei a tenere su la
//      copertina. Lo splash dura giusto nei due casi.
//   2. se la `xTaskCreate` fallisse, si suona **sul posto** come prima: la
//      musica non si perde mai, si perde solo la sovrapposizione col
//      caricamento ([[feedback_stack_task_prenotato_per_primo]]: un
//      `xTaskCreate*` che puo' fallire va sempre controllato).
//
// ⚠️ La CODA DI SILENZIO non e' un ritardo di comodo: il canale I2S resta
// acceso per tutto il menu, e alla fine dei dati il DMA **rimanda cio' che ha
// in pancia** (`auto_clear` e' spento). Senza questi campioni a zero, gli
// ultimi ~48 ms di musica resterebbero in loop sotto il menu. Scritta cosi' non
// si tocca il percorso audio comune ai 25 giochi
// ([[feedback_una_modifica_per_flash]]: il raggio d'azione va tenuto stretto).
// ----------------------------------------------------------------------------
#define SPLASH_FRAMES      256    // frame stereo per giro (1 KB di buffer)
#define SPLASH_SILENZIO_MS 150    // coda a zero: svuota il DMA e lo lascia muto
// Attenuazione della sola musica di benvenuto, in percento. 100 = come la
// suona il brano (gia' normalizzato all'88% dal convertitore), il livello lo
// decide poi il volume dell'utente sul registro 0x32 dell'ES8311. E' UN numero
// solo apposta: se un giorno si vorra' piu' bassa, si cambia qui.
// ⭐ 17/10/2026: 100 -> 90 su richiesta («abbassa del 10% il volume dello
// splash»). Si tocca il GUADAGNO e non SPLASH_VOL_PCT: questo e' un -10% esatto
// dell'ampiezza (-0,9 dB), mentre 10 punti della barra sul registro 0x32 sono
// ~20 passi da 0,5 dB, cioe' circa -10 dB — molto piu' del richiesto.
#define SPLASH_GAIN_PCT    90
// Volume del DAC durante lo splash, BLOCCATO (scala 0..100 della barra verde):
// il volume dell'utente vale solo per i giochi.
#define SPLASH_VOL_PCT     55

static volatile bool s_mus_finita   = true;   // true = non c'e' niente da aspettare
static int64_t       s_mus_scadenza = 0;      // fine NOMINALE, ricavata dai campioni

// Riversa tutto il brano sull'I2S. Gira nel task (o sul posto, se il task non
// si e' potuto creare).
static void splash_musica_riversa(void)
{
    int16_t *buf = (int16_t *)heap_caps_malloc(SPLASH_FRAMES * 2 * sizeof(int16_t),
                                               MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!buf) buf = (int16_t *)malloc(SPLASH_FRAMES * 2 * sizeof(int16_t));  // ripiego
    if (!buf) return;

    for (uint32_t pos = 0; pos < (uint32_t)SPLASH_AUDIO_LEN; ) {
        int n = (int)((uint32_t)SPLASH_AUDIO_LEN - pos);
        if (n > SPLASH_FRAMES) n = SPLASH_FRAMES;
        for (int i = 0; i < n; i++) {
            int32_t s = ((int32_t)splash_audio[pos + i] * SPLASH_GAIN_PCT) / 100;
            buf[2 * i] = buf[2 * i + 1] = (int16_t)s;      // mono -> le due casse
        }
        audio_pce_write(buf, n);
        pos += (uint32_t)n;
    }
    // coda di silenzio (vedi sopra): spinge fuori le ultime note e lascia nel
    // DMA campioni a zero, cosi' il menu resta muto.
    const int zeri = (SPLASH_SILENZIO_MS * SPLASH_AUDIO_RATE) / 1000;
    memset(buf, 0, SPLASH_FRAMES * 2 * sizeof(int16_t));
    for (int fatti = 0; fatti < zeri; fatti += SPLASH_FRAMES)
        audio_pce_write(buf, SPLASH_FRAMES);
    free(buf);
}

static void splash_musica_task(void *arg)
{
    (void)arg;
    splash_musica_riversa();
    s_mus_finita = true;
    vTaskDelete(nullptr);
}

// ⭐ SUONO AVVIO (14/11/2026, voce del menu IMPOSTAZIONI). Letto dalla NVS
// SOLO qui, all'accensione: nessuna variabile globale in piu'
// ([[feedback_pce_lento_globali_soglia_vram]]). Di fabbrica ACCESO, cosi' chi
// non entra mai nel menu sente lo splash come prima.
#define SPLASH_NVS_SPAZIO "avvio"
#define SPLASH_NVS_CHIAVE "suono"

bool splash_suono_attivo(void)
{
    Preferences p;
    if (!p.begin(SPLASH_NVS_SPAZIO, true)) return true;   // mai salvato: acceso
    const bool v = p.getBool(SPLASH_NVS_CHIAVE, true);
    p.end();
    return v;
}

void splash_suono_imposta(bool acceso)
{
    Preferences p;
    if (!p.begin(SPLASH_NVS_SPAZIO, false)) return;
    p.putBool(SPLASH_NVS_CHIAVE, acceso);
    p.end();
}

// NON blocca: la musica parte e si torna subito al chiamante, che nel frattempo
// carica il menu.
static void splash_musica_avvia(void)
{
    const uint32_t dur_ms = (uint32_t)(((uint64_t)SPLASH_AUDIO_LEN * 1000u)
                                       / (uint32_t)SPLASH_AUDIO_RATE);
    s_mus_scadenza = esp_timer_get_time() + (int64_t)(dur_ms + SPLASH_SILENZIO_MS) * 1000;

    // ⭐ SUONO AVVIO SPENTO: la copertina resta a schermo LO STESSO TEMPO (la
    // scadenza qui sopra e' gia' fissata), ma il codec non si apre e non parte
    // nessun task. `splash_musica_attendi()` trova `s_mus_finita` vero e chiama
    // `audio_pce_end()` su un canale mai aperto, che non fa niente (gia' cosi'
    // nel rientro da un gioco).
    if (!splash_suono_attivo()) {
        s_mus_finita = true;
        return;
    }

    // ⭐ Qui l'audio si prende la RAM interna PRIMA di qualunque framebuffer di
    // gioco: e' l'ordine che la regola prescrive, ottenuto gratis
    // ([[feedback_audio_muto_e_ram_interna]]). E' idempotente: il gioco lanciato
    // dal menu lo ritrova pronto e non riapre niente.
    // ⚠️ Chiamata QUI, sul task principale, e non dentro il task: cosi'
    // l'inizializzazione del codec resta in un punto solo e non c'e' nessuna
    // corsa con chi legge la SD.
    audio_pce_begin();
    // 03/10: la musica di benvenuto suona SEMPRE al 60% (scala della barra),
    // qualunque volume abbia scelto l'utente. Quello salvato non si tocca.
    audio_pce_vol_fisso_pct(SPLASH_VOL_PCT);

    s_mus_finita = false;
    if (xTaskCreatePinnedToCore(splash_musica_task, "splash_mus", 4096,
                                nullptr, 5, nullptr, 0) != pdPASS) {
        // niente task: si suona sul posto, come la prima versione. La copertina
        // tornera' a durare piu' della musica, ma la musica c'e'.
        splash_musica_riversa();
        s_mus_finita = true;
    }
}

// Aspetta l'ultima nota. La chiama chi sta per DISEGNARE sopra lo splash.
static void splash_musica_attendi(void)
{
    static bool s_mus_chiusa = false;     // il canale si chiude UNA volta sola
    if (s_mus_chiusa) return;
    s_mus_chiusa = true;

    // tetto assoluto: 2 s oltre la scadenza nominale. Un avvio non si appende
    // MAI a un flag che potrebbe non arrivare.
    const int64_t limite = s_mus_scadenza + 2000000;
    while ((!s_mus_finita || esp_timer_get_time() < s_mus_scadenza)
           && esp_timer_get_time() < limite)
        vTaskDelay(pdMS_TO_TICKS(10));

    // ⛔⛔ 25/09 — musica finita: si RESTITUISCE il canale I2S (i suoi DMA sono
    // ~6 KB di RAM INTERNA). Tenuto aperto, il gioco lanciato in questo stesso
    // avvio li trovava gia' presi: il PC Engine controlla la RAM interna libera
    // PRIMA di aprire l'audio (`pce_glue.cpp`: InitPCE, poi audio_pce_begin) e
    // la sua VRAM finiva sotto la soglia di `pce_alloc_calda()`, cioe' in PSRAM
    // = **giochi PC Engine rallentati**. Ogni gioco riapre l'I2S da se'.
    // ⚠️ SOLO se il task ha finito davvero: se il tetto e' scattato il task
    // potrebbe essere ancora dentro `audio_pce_write()`, e chiudergli il canale
    // sotto i piedi sarebbe peggio di qualche KB in meno. Senza splash (rientro
    // da un gioco) il canale non e' mai stato aperto e `audio_pce_end()` non fa niente.
    if (s_mus_finita) audio_pce_end();

    s_mus_finita   = true;      // le chiamate successive tornano subito
    s_mus_scadenza = 0;
}

// splash su cold boot (accensione vera): /sdcard/splash.scr, a schermo per
// tutta la durata della musica di benvenuto (splash_audio.h)
static void splash_cold_boot(void)
{
    if (esp_reset_reason() != ESP_RST_POWERON) return;    // reboot software -> salta
    int w = 0, h = 0;
    uint16_t *img = sd_load_scr("/sdcard/splash.scr", &w, &h);
    if (!img) return;
    int dw = (w < LCD_H_RES) ? w : LCD_H_RES;
    int dh = (h < LCD_V_RES) ? h : LCD_V_RES;
    lcd.lcd_draw_bitmap(0, 0, dw, dh, img);
    heap_caps_free(img);
    // la musica parte e NON si aspetta: il menu carica i suoi 7,3 MB mentre
    // suona, e sara' chi disegna a fermarsi sull'ultima nota.
    splash_musica_avvia();
}

// ============================================================================
// TEMA "MAGAZINE MADNESS"  (2026-07-31)
//   Riproduce il carosello del tema EmulationStation di Dwayne Hurst
//   (github.com/RetroHursty69/es-theme-magazinemadness): fondale di legno coi
//   faretti, tre copertine di rivista, la SELEZIONATA al centro e piu' grande
//   (nel tema: <logoScale>1.5</logoScale> su <maxLogoCount>3</maxLogoCount>),
//   sotto il nome della categoria col font del tema.
//   Le copertine sono le sue: pcengine, neogeo, daphne (=LASER DISC: la sua
//   copertina mostra proprio Dragon's Lair/Space Ace/Cliff Hanger/DL2), arcade.
//
//   ⚠️ Il carosello del tema fa WRAP e tiene la selezione SEMPRE al centro —
//   e' l'opposto della "finestra di 3" del menu classico qui sopra. Con 4
//   categorie va bene lo stesso: gli slot sinistra/centro/destra sono sempre
//   tre indici distinti, quindi nessuna copertina compare due volte.
//
//   File su SD (li genera ROM CONVERTER PY/make_chooser_magazine.py):
//     mm_bg.scr           fondale 1024x600 (.scr = opaco, come lo splash)
//     mm_<cat>.mgi        copertina grande 332x450   (selezionata)
//     mm_<cat>_s.mgi      copertina piccola 222x300  (laterali)
//     mm_t_<cat>.mgi      nome categoria
//   Il formato .mgi porta anche l'ALPHA: le png del tema hanno il bordo
//   antialiasato e l'ombra sfumata sotto la rivista, che con un color-key
//   sparirebbe. Il blending costa solo al cambio di selezione, non per frame.
//   Se manca anche un solo file il tema non parte e si torna al menu classico.
// ============================================================================
#define MM_MAGIC     0x474D          // "MG"
#define MM_STEP      324             // passo fra i centri (0.95*1024/3 del tema)
#define MM_CY        285             // centro verticale delle copertine
#define MM_TITLE_CY  560             // centro verticale del titolo
#define MM_CX        (LCD_H_RES / 2)

struct MagImg { uint16_t *px; uint8_t *al; int w, h; };

static const char *MM_BIG_PATH[NGAMES] = {
    "/sdcard/mm_pce.mgi", "/sdcard/mm_neogeo.mgi",
    "/sdcard/mm_laserdisc.mgi", "/sdcard/mm_arcade.mgi",
    "/sdcard/mm_shmup.mgi", "/sdcard/mm_calib.mgi",
    "/sdcard/mm_spinner.mgi", "/sdcard/mm_impostazioni.mgi",
    "/sdcard/mm_nes.mgi",
};
static const char *MM_SML_PATH[NGAMES] = {
    "/sdcard/mm_pce_s.mgi", "/sdcard/mm_neogeo_s.mgi",
    "/sdcard/mm_laserdisc_s.mgi", "/sdcard/mm_arcade_s.mgi",
    "/sdcard/mm_shmup_s.mgi", "/sdcard/mm_calib_s.mgi",
    "/sdcard/mm_spinner_s.mgi", "/sdcard/mm_impostazioni_s.mgi",
    "/sdcard/mm_nes_s.mgi",
};
static const char *MM_TIT_PATH[NGAMES] = {
    "/sdcard/mm_t_pce.mgi", "/sdcard/mm_t_neogeo.mgi",
    "/sdcard/mm_t_laserdisc.mgi", "/sdcard/mm_t_arcade.mgi",
    "/sdcard/mm_t_shmup.mgi", "/sdcard/mm_t_calib.mgi",
    "/sdcard/mm_t_spinner.mgi", "/sdcard/mm_t_impostazioni.mgi",
    "/sdcard/mm_t_nes.mgi",
};
// ⛔⛔⛔ 2026-09-21 — QUESTI TRE ARRAY SONO COSTATI UNO SCHERMO CIANO.
// Portando NGAMES da 8 a 9 avevo aggiunto la riga a SCR_PATH e SCR_NAME e mi
// ero fermato li'. Questi tre restavano con OTTO valori dentro una
// dichiarazione `[NGAMES]`: in C++ il nono diventa `nullptr` — non spazzatura,
// proprio NULL — e la `fopen(NULL)` del tema faceva panic PRIMA del menu.
// Il commento in cima diceva gia' «una riga in ognuno dei CINQUE array».
// 👉 Sono CINQUE, non due: SCR_PATH, SCR_NAME, MM_BIG_PATH, MM_SML_PATH,
//    MM_TIT_PATH. Il controllo che li trova tutti in un colpo e'
//    `grep -n "\[NGAMES\]" chooser.cpp` — e va fatto PRIMA di compilare, non
//    dopo il flash ([[feedback_costante_del_primo_caso]]).

// misure delle copertine del tema (make_chooser_magazine.py: 665x900 -> queste)
#define MM_BIG_W  332
#define MM_BIG_H  450
#define MM_SML_W  222
#define MM_SML_H  300

// carica un .mgi: magic + w,h + w*h RGB565 LE + w*h byte di alpha
static bool mm_load(const char *path, MagImg *out)
{
    out->px = nullptr; out->al = nullptr; out->w = out->h = 0;
    if (!sd_mount_ready()) return false;
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    uint16_t hdr[3];
    if (fread(hdr, sizeof(uint16_t), 3, f) != 3 || hdr[0] != MM_MAGIC ||
        hdr[1] < 8 || hdr[1] > LCD_H_RES || hdr[2] < 8 || hdr[2] > LCD_V_RES) {
        fclose(f);
        return false;
    }
    const int w = hdr[1], h = hdr[2];
    const size_t n = (size_t)w * h;
    uint16_t *px = (uint16_t *)heap_caps_malloc(n * 2, MALLOC_CAP_SPIRAM);
    uint8_t  *al = (uint8_t  *)heap_caps_malloc(n,     MALLOC_CAP_SPIRAM);
    if (!px || !al || fread(px, sizeof(uint16_t), n, f) != n ||
                      fread(al, 1,                n, f) != n) {
        if (px) heap_caps_free(px);
        if (al) heap_caps_free(al);
        fclose(f);
        return false;
    }
    fclose(f);
    out->px = px; out->al = al; out->w = w; out->h = h;
    return true;
}

static void mm_free(MagImg *im)
{
    if (im->px) heap_caps_free(im->px);
    if (im->al) heap_caps_free(im->al);
    im->px = nullptr; im->al = nullptr; im->w = im->h = 0;
}

// ---------------------------------------------------------------------------
// COPERTINA DISEGNATA NEL CODICE (voce CALIBRAZIONE DISPLAY)
//   Il tema Magazine Madness pretende TUTTI i suoi file: se ne manca uno solo
//   cade per intero. Una voce di servizio non puo' dipendere da un'immagine da
//   copiare a mano sulla SD, quindi la sua copertina se la disegna il firmware.
//   Costa ~300 KB di PSRAM per il tempo del menu, come una copertina vera.
// ---------------------------------------------------------------------------
static void mg_rect(MagImg *im, int x, int y, int w, int h, uint16_t c)
{
    for (int r = 0; r < h; r++) {
        const int yy = y + r;
        if (yy < 0 || yy >= im->h) continue;
        for (int i = 0; i < w; i++) {
            const int xx = x + i;
            if (xx < 0 || xx >= im->w) continue;
            im->px[(size_t)yy * im->w + xx] = c;
        }
    }
}

static void mg_cornice(MagImg *im, int x, int y, int w, int h, int t, uint16_t c)
{
    mg_rect(im, x, y,         w, t, c);
    mg_rect(im, x, y + h - t, w, t, c);
    mg_rect(im, x, y,         t, h, c);
    mg_rect(im, x + w - t, y, t, h, c);
}

static void mg_text_center(MagImg *im, int y, const char *s, uint16_t c, int SC)
{
    const int n = (int)strlen(s);
    const int x0 = (im->w - n * 8 * SC) / 2;
    for (int ci = 0; ci < n; ci++) {
        char ch = s[ci];
        if (ch < 0x20 || ch > 0x7E) ch = 0x20;
        const uint8_t *g = FONT8X8[ch - 0x20];
        for (int row = 0; row < 8; row++) {
            const uint8_t bits = g[row];
            for (int col = 0; col < 8; col++) {
                if (!(bits & (1 << col))) continue;
                mg_rect(im, x0 + (ci * 8 + col) * SC, y + row * SC, SC, SC, c);
            }
        }
    }
}

static bool mg_alloc(MagImg *out, int w, int h, uint16_t fondo)
{
    const size_t n = (size_t)w * h;
    out->px = (uint16_t *)heap_caps_malloc(n * 2, MALLOC_CAP_SPIRAM);
    out->al = (uint8_t  *)heap_caps_malloc(n,     MALLOC_CAP_SPIRAM);
    if (!out->px || !out->al) { mm_free(out); return false; }
    out->w = w; out->h = h;
    for (size_t i = 0; i < n; i++) out->px[i] = fondo;
    memset(out->al, 255, n);            // opaca: nessun bordo sfumato da imitare
    return true;
}

// copertina: cornice dorata, il titolo su tre righe e i due formati dello
// schermo (orizzontale sopra, verticale sotto) con la freccia dei 90 gradi.
// Scala massima con cui `s` entra tutto nella larghezza `w`, senza superare
// `voluta`. ⚠️ Non e' un vezzo: `mg_text_center` centra e `mg_rect` RITAGLIA,
// quindi una scritta troppo larga non corrompe niente — esce **tagliata ai due
// lati**, e ci si accorge solo guardando il pannello. La scritta di
// CALIBRAZIONE («90 GRADI», 8 caratteri) ci stava per fortuna; «SENSIBILITA»
// ne ha 11 e sforava di 20 px sulla copertina grande e di 42 sulla piccola.
// ⭐ Con la formula, per CALIBRAZIONE esce **esattamente la scala di prima** (4
// e 3): la tessera che gia' funziona non cambia di un pixel.
static int mg_scala_che_entra(int w, const char *s, int voluta)
{
    const int n = (int)strlen(s);
    if (n <= 0) return voluta;
    const int max = w / (n * 8);
    if (max < 1) return 1;
    return (voluta < max) ? voluta : max;
}

// ⚠️ `quale` e' IDX_CALIB o IDX_IMPOST. Prima questa funzione era scritta per
// CALIBRAZIONE e basta — testi e disegno cuciti dentro: esattamente la
// «costante del primo caso», che si vede solo quando arriva il secondo
// ([[feedback_costante_del_primo_caso]]). Ora la parte comune (fondo, cornici,
// due righe di titolo, la fascia centrale) e' una sola, e per voce cambiano i
// tre testi e cosa si disegna in mezzo.
static bool mm_synth_cover(MagImg *out, int w, int h, int quale)
{
    if (!mg_alloc(out, w, h, 0x18E3)) return false;      // ardesia scura
    const int SC = w / 64;                                // 5 sulla grande, 3 sulla piccola
    mg_cornice(out, 0, 0, w, h, 3 * SC / 2 + 1, 0xFE60);  // oro
    mg_cornice(out, 3 * SC, 3 * SC, w - 6 * SC, h - 6 * SC, 1, 0x630C);

    const bool calib = (quale != IDX_IMPOST);
    const int y_top = h * 8 / 100;
    // ⚠️ In inglese «CALIBRATE» e «SETTINGS» sono piu' lunghe: la scala si
    //    ricava dalla larghezza (mg_scala_che_entra), come per «90 GRADI».
    const char *r1 = calib ? TR("CALIBRA", "CALIBRATE") : TR("IMPOSTA", "CABINET");
    const char *r2 = calib ? TR("ZIONE",   "THE")       : TR("ZIONI",   "SETTINGS");
    const char *r3 = calib ? "DISPLAY"                  : TR("MOBILE",  "");
    mg_text_center(out, y_top,            r1, 0xFFFF, mg_scala_che_entra(w, r1, SC));
    mg_text_center(out, y_top + 10 * SC,  r2, 0xFFFF, mg_scala_che_entra(w, r2, SC));
    mg_text_center(out, y_top + 20 * SC,  r3, 0xFFE0, mg_scala_che_entra(w, r3, SC));

    // fascia centrale disponibile per il disegno, uguale per tutte e due
    const int y_a = y_top + 30 * SC;              // sotto il titolo
    const int y_z = h - 8 * SC;                   // sopra la cornice
    const int cy  = (y_a + y_z) / 2;
    const int t   = SC / 2 + 1;

    if (calib) {
        // I due formati AFFIANCATI (prima/dopo), non uno sopra l'altro: e' la
        // larghezza a essere abbondante qui, non l'altezza — impilandoli il testo
        // "90 GRADI" finiva SOPRA il riquadro verticale (visto nell'anteprima).
        const int lw  = w * 34 / 100, lh = lw * 6 / 10;
        const int gap = 6 * SC;
        const int x0  = (w - (lw + gap + lh)) / 2;
        mg_cornice(out, x0,            cy - lh / 2, lw, lh, t, 0xFFFF);   // orizzontale
        mg_cornice(out, x0 + lw + gap, cy - lw / 2, lh, lw, t, 0x07E0);   // verticale
        const char *gr = TR("90 GRADI", "90 DEGREES");
        mg_text_center(out, cy + lw / 2 + 3 * SC, gr, 0xFE60,
                       mg_scala_che_entra(w, gr, SC * 2 / 3 + 1));
    } else {
        // Uno SLIDER: e' il disegno che dice a colpo d'occhio cosa si trova
        // dentro, come i due riquadri lo dicono per la calibrazione.
        const int celle = 10, riemp = 6;
        const int cw = w * 7 / 100, ch = cw * 13 / 10, gap = cw / 3;
        const int tot = celle * cw + (celle - 1) * gap;
        const int x0  = (w - tot) / 2;
        for (int c = 0; c < celle; c++) {
            const int cx = x0 + c * (cw + gap);
            if (c < riemp) mg_rect(out, cx, cy - ch / 2, cw, ch, 0xFE60);
            else           mg_cornice(out, cx, cy - ch / 2, cw, ch, t, 0x630C);
        }
        const char *se = TR("SENSIBILITA", "SENSITIVITY");
        mg_text_center(out, cy + ch / 2 + 3 * SC, se, 0xFE60,
                       mg_scala_che_entra(w, se, SC * 2 / 3 + 1));
    }
    return true;
}

// scrive un pixel del titolo aprendo l'alpha dove tocca (il resto resta
// trasparente: il titolo sta sopra il fondale di legno del tema)
static inline void mg_tpix(MagImg *im, int x, int y, uint16_t c)
{
    if (x < 0 || x >= im->w || y < 0 || y >= im->h) return;
    im->px[(size_t)y * im->w + x] = c;
    im->al[(size_t)y * im->w + x] = 255;
}

// titolo sotto la copertina (le altre voci lo prendono da mm_t_*.mgi).
// Bianco con CONTORNO NERO come quelli del tema: il fondale di legno e' chiaro
// sotto i faretti e scuro in basso, senza contorno il testo sparirebbe in uno
// dei due.
static bool mm_synth_title(MagImg *out, const char *t)
{
    const int SC = 4, BD = 2;                       // corpo e spessore del contorno
    const int w = (int)strlen(t) * 8 * SC + 2 * BD;
    const int h = 8 * SC + 2 * BD;
    if (!mg_alloc(out, w, h, 0x0000)) return false;
    memset(out->al, 0, (size_t)w * h);              // tutto trasparente

    for (int pass = 0; pass < 2; pass++) {          // 0 = contorno, 1 = testo
        for (int ci = 0; t[ci]; ci++) {
            char ch = t[ci];
            if (ch < 0x20 || ch > 0x7E) ch = 0x20;
            const uint8_t *g = FONT8X8[ch - 0x20];
            for (int row = 0; row < 8; row++) {
                const uint8_t bits = g[row];
                for (int col = 0; col < 8; col++) {
                    if (!(bits & (1 << col))) continue;
                    const int x0 = BD + (ci * 8 + col) * SC;
                    const int y0 = BD + row * SC;
                    for (int dy = 0; dy < SC; dy++)
                        for (int dx = 0; dx < SC; dx++) {
                            if (pass == 0) {
                                for (int oy = -BD; oy <= BD; oy++)
                                    for (int ox = -BD; ox <= BD; ox++)
                                        mg_tpix(out, x0 + dx + ox, y0 + dy + oy, 0x0000);
                            } else {
                                mg_tpix(out, x0 + dx, y0 + dy, 0xFFFF);
                            }
                        }
                }
            }
        }
    }
    return true;
}

// alpha blend fra due RGB565: si lavora sui campi nativi (5/6/5), niente
// espansione a 8 bit — l'errore e' sotto il quanto del pannello.
static inline uint16_t mm_blend(uint16_t s, uint16_t d, uint8_t a)
{
    if (a == 255) return s;
    if (a == 0)   return d;
    const uint32_t ia = 255u - a;
    const uint32_t r = (((s >> 11) & 0x1F) * a + ((d >> 11) & 0x1F) * ia + 127) / 255;
    const uint32_t g = (((s >>  5) & 0x3F) * a + ((d >>  5) & 0x3F) * ia + 127) / 255;
    const uint32_t b = ((  s        & 0x1F) * a + ( d        & 0x1F) * ia + 127) / 255;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

// composita l'immagine in g_fb con clipping (nessuna posizione prevista esce
// dallo schermo, ma un .mgi rigenerato con altre misure non deve corrompere)
static void mm_blit(const MagImg *im, int x0, int y0)
{
    for (int r = 0; r < im->h; r++) {
        const int y = y0 + r;
        if (y < 0 || y >= LCD_V_RES) continue;
        const uint16_t *s = im->px + (size_t)r * im->w;
        const uint8_t  *a = im->al + (size_t)r * im->w;
        uint16_t *d = g_fb + (size_t)y * LCD_H_RES;
        for (int c = 0; c < im->w; c++) {
            const int x = x0 + c;
            if (x < 0 || x >= LCD_H_RES) continue;
            d[x] = mm_blend(s[c], d[x], a[c]);
        }
    }
}

static void mm_draw(const uint16_t *bg, const MagImg *big, const MagImg *sml,
                    const MagImg *tit, int sel)
{
    if (bg) memcpy(g_fb, bg, (size_t)LCD_H_RES * LCD_V_RES * 2);
    else    memset(g_fb, 0, (size_t)LCD_H_RES * LCD_V_RES * 2);

    const int L = (sel + NGAMES - 1) % NGAMES;
    const int R = (sel + 1) % NGAMES;
    // laterali prima: la copertina centrale, piu' grande, va disegnata SOPRA
    if (sml[L].px) mm_blit(&sml[L], MM_CX - MM_STEP - sml[L].w / 2, MM_CY - sml[L].h / 2);
    if (sml[R].px) mm_blit(&sml[R], MM_CX + MM_STEP - sml[R].w / 2, MM_CY - sml[R].h / 2);
    if (big[sel].px) mm_blit(&big[sel], MM_CX - big[sel].w / 2, MM_CY - big[sel].h / 2);
    if (tit[sel].px) mm_blit(&tit[sel], MM_CX - tit[sel].w / 2, MM_TITLE_CY - tit[sel].h / 2);

    ble_icona_disegna(g_fb, LCD_H_RES, LCD_V_RES);       // spia BLUETOOTH
    spie_sinistra_disegna(g_fb, LCD_H_RES, LCD_V_RES);   // spie AUTOFIRE / FIERA
    // come nel menu classico: si aspetta l'ultima nota SOLO adesso, col quadro
    // gia' composto in `g_fb` (vedi `draw_menu`). E' questo il punto in cui la
    // copertina dello splash viene coperta.
    splash_musica_attendi();
    // come nel menu classico: 3 blit per riempire tutti i framebuffer DPI
    for (int k = 0; k < 3; k++)
        lcd.lcd_draw_bitmap(0, 0, LCD_H_RES, LCD_V_RES, g_fb);
}

// ============================================================================
// ⭐ SCORRIMENTO FLUIDO DEL CAROSELLO (14/11/2026, richiesta utente: «scorrere
// tra una copertina e l'altra si puo' creare un effetto fluido?»).
//   Prima ← / → ridisegnava il quadro nuovo DI COLPO. Ora, per MM_ANIM_MS, le
//   copertine scivolano di un passo (MM_STEP): quella che lascia il centro
//   rimpicciolisce (332x450 -> 222x300), quella che arriva cresce, dal bordo
//   entra la nuova e dall'altro esce l'ultima; il titolo sfuma nel nuovo.
//   - Le misure INTERMEDIE si ricavano dalla copertina GRANDE gia' in PSRAM
//     (campionamento al piu' vicino, passo in virgola fissa): niente file nuovi
//     sulla SD, niente buffer nuovi. Alle misure esatte (0 e ±1) si usano le
//     immagini vere, quindi l'ultimo quadro e' identico a quello di `mm_draw`.
//   - L'animazione va a TEMPO, non a quadri: se la composizione e' lenta si
//     vedono meno quadri, ma dura sempre uguale. Su seriale una riga per
//     scorrimento dice quanti quadri sono usciti.
//   - Un blit per quadro (il pannello ha num_fbs=1, vedi jd9165_lcd.h),
//     allineato al «refresh done» con `vsync_wait` contro la riga di strappo.
//   - Tenendo premuto ← / → il carosello scorre di continuo (menu_ripeti.h,
//     la stessa delle liste); un tasto premuto DURANTE uno scorrimento non va
//     perso, parte appena finito.
//   ⛔ Nessuna variabile `static` nuova: i GLOBALI non devono salire.
// ============================================================================
#define MM_ANIM_MS  240                 // ⭐ MANOPOLA: durata di uno scorrimento (ms)

// come mm_blit ma ridimensionata a dw x dh (centro cx,cy) e con l'alpha
// moltiplicato per `fade` (0..256, 256 = pieno)
static void mm_blit_scalata(const MagImg *im, int cx, int cy, int dw, int dh, int fade)
{
    if (!im->px || dw < 1 || dh < 1 || fade <= 0) return;
    const int x0 = cx - dw / 2, y0 = cy - dh / 2;
    const uint32_t sx_step = ((uint32_t)im->w << 16) / (uint32_t)dw;
    // primo/ultimo pixel visibile in x: il clipping fuori dal ciclo interno
    int c0 = 0, c1 = dw;
    if (x0 < 0)               c0 = -x0;
    if (x0 + dw > LCD_H_RES)  c1 = LCD_H_RES - x0;
    if (c0 >= c1) return;
    for (int r = 0; r < dh; r++) {
        const int y = y0 + r;
        if (y < 0 || y >= LCD_V_RES) continue;
        const int sy = (int)(((int64_t)r * im->h) / dh);
        const uint16_t *s = im->px + (size_t)sy * im->w;
        const uint8_t  *a = im->al + (size_t)sy * im->w;
        uint16_t *d = g_fb + (size_t)y * LCD_H_RES + x0;
        uint32_t sx = (uint32_t)c0 * sx_step;
        for (int c = c0; c < c1; c++, sx += sx_step) {
            const int i = (int)(sx >> 16);
            uint8_t al = a[i];
            if (fade < 256) al = (uint8_t)(((uint32_t)al * (uint32_t)fade) >> 8);
            d[c] = mm_blend(s[i], d[c], al);
        }
    }
}

// compone in g_fb il carosello a meta' strada: `pos` = avanzamento 0..1 da
// `da` verso `da + dir`, `t_tit` = avanzamento lineare per la sfumatura titolo
static void mm_componi_scorrimento(const uint16_t *bg, const MagImg *big, const MagImg *sml,
                                   const MagImg *tit, int da, int dir, float pos, float t_tit)
{
    if (bg) memcpy(g_fb, bg, (size_t)LCD_H_RES * LCD_V_RES * 2);
    else    memset(g_fb, 0, (size_t)LCD_H_RES * LCD_V_RES * 2);

    // posizioni relative al centro (in passi) delle 5 copertine in gioco;
    // quelle oltre ±1 stanno fuori schermo o entrano/escono dal bordo
    float p[5]; int idx[5];
    for (int j = 0; j < 5; j++) {
        const int k = j - 2;                                // -2..2 rispetto a `da`
        idx[j] = ((da + k) % NGAMES + NGAMES) % NGAMES;
        p[j]   = (float)k - (float)dir * pos;
    }
    // si disegna dalla piu' lontana alla piu' vicina al centro: la grande SOPRA
    int ord[5] = { 0, 1, 2, 3, 4 };
    for (int a = 0; a < 5; a++)
        for (int b = a + 1; b < 5; b++)
            if (fabsf(p[ord[b]]) > fabsf(p[ord[a]])) { int t = ord[a]; ord[a] = ord[b]; ord[b] = t; }

    for (int o = 0; o < 5; o++) {
        const int j = ord[o];
        const float ap = fabsf(p[j]);
        if (ap >= 2.0f) continue;                           // tutta fuori schermo
        const int i  = idx[j];
        const int cx = MM_CX + (int)lroundf(p[j] * MM_STEP);
        if (ap >= 0.999f) {                                 // misura piccola esatta
            if (sml[i].px) mm_blit(&sml[i], cx - sml[i].w / 2, MM_CY - sml[i].h / 2);
        } else if (ap <= 0.001f) {                          // misura grande esatta
            if (big[i].px) mm_blit(&big[i], cx - big[i].w / 2, MM_CY - big[i].h / 2);
        } else {                                            // in mezzo: si scala la grande
            const int dw = MM_BIG_W - (int)lroundf((MM_BIG_W - MM_SML_W) * ap);
            const int dh = MM_BIG_H - (int)lroundf((MM_BIG_H - MM_SML_H) * ap);
            mm_blit_scalata(&big[i], cx, MM_CY, dw, dh, 256);
        }
    }

    // titolo: il vecchio sfuma via nella prima meta', il nuovo appare nella seconda
    const int nuovo = ((da + dir) % NGAMES + NGAMES) % NGAMES;
    const MagImg *tt = (t_tit < 0.5f) ? &tit[da] : &tit[nuovo];
    const float   ff = (t_tit < 0.5f) ? (1.0f - 2.0f * t_tit) : (2.0f * t_tit - 1.0f);
    if (tt->px)
        mm_blit_scalata(tt, MM_CX, MM_TITLE_CY, tt->w, tt->h, (int)(ff * 256.0f));

    ble_icona_disegna(g_fb, LCD_H_RES, LCD_V_RES);       // spia BLUETOOTH
    spie_sinistra_disegna(g_fb, LCD_H_RES, LCD_V_RES);   // spie AUTOFIRE / FIERA
}

// Anima il passaggio da `da` a `da + dir` (dir = +1 destra, -1 sinistra).
// Intanto continua a leggere i tasti: restituisce i FRONTI ← / → / FIRE
// arrivati durante lo scorrimento, da applicare subito dopo (FIRE premuto
// mentre scorre lancia la voce su cui il carosello si ferma).
static uint8_t mm_scorri(const uint16_t *bg, const MagImg *big, const MagImg *sml,
                         const MagImg *tit, int da, int dir, uint8_t *prev)
{
    uint8_t coda = 0;
    int quadri = 0;
    const int64_t t0 = esp_timer_get_time();
    for (;;) {
        float t = (float)(esp_timer_get_time() - t0) / (MM_ANIM_MS * 1000.0f);
        if (t > 1.0f) t = 1.0f;
        const float u = 1.0f - t;
        const float pos = 1.0f - u * u * u;              // ease-out: parte svelto, si posa piano
        mm_componi_scorrimento(bg, big, sml, tit, da, dir, pos, t);
        lcd.vsync_wait();                                // si scrive quando il pannello riparte
        lcd.lcd_draw_bitmap(0, 0, LCD_H_RES, LCD_V_RES, g_fb);
        quadri++;

        const uint8_t b = bt_get_buttons();
        coda |= (uint8_t)(b & ~*prev) & (B_LEFT | B_RIGHT | B_FIRE);
        *prev = b;
        if (t >= 1.0f) break;
    }
    Serial.printf("[chooser] scorrimento: %d quadri in %d ms\n", quadri,
                  (int)((esp_timer_get_time() - t0) / 1000));
    // tutte e due premute durante lo scorrimento (pad «storto»): se ne tiene
    // una sola, quella del verso appena fatto, invece di fare avanti e indietro
    if ((coda & B_LEFT) && (coda & B_RIGHT))
        coda = (uint8_t)((coda & B_FIRE) | ((dir > 0) ? B_RIGHT : B_LEFT));
    return coda;
}

// ritorna la scelta 0..NGAMES-1, oppure -1 se il tema non e' installato sulla SD
static int chooser_magazine_run(void)
{
    MagImg big[NGAMES] = {}, sml[NGAMES] = {}, tit[NGAMES] = {};
    uint16_t *bg = nullptr;
    int bw = 0, bh = 0;
    bool ok = true;

    for (int i = 0; i < NGAMES && ok; i++) {
        ok = mm_load(MM_BIG_PATH[i], &big[i]) && mm_load(MM_SML_PATH[i], &sml[i]);
        // ⭐ CALIBRAZIONE DISPLAY: e' una voce di servizio, non un sistema del
        // tema. Se i suoi .mgi non ci sono (e di norma non ci sono) la copertina
        // la disegna il firmware, cosi' l'assenza di un file sulla SD non fa
        // cadere l'INTERO tema sul menu di ripiego.
        if (!ok && voce_di_servizio(i)) {
            mm_free(&big[i]); mm_free(&sml[i]);
            ok = mm_synth_cover(&big[i], MM_BIG_W, MM_BIG_H, i) &&
                 mm_synth_cover(&sml[i], MM_SML_W, MM_SML_H, i);
        }
        if (!mm_load(MM_TIT_PATH[i], &tit[i]) && voce_di_servizio(i))
            mm_synth_title(&tit[i], i == IDX_IMPOST ? TR("IMPOSTAZIONI", "SETTINGS")
                                                    : TR("CALIBRAZIONE DISPLAY",
                                                         "DISPLAY CALIBRATION"));
                                                   // per gli altri il titolo puo' mancare
    }
    if (ok) {
        bg = sd_load_scr("/sdcard/mm_bg.scr", &bw, &bh);   // fondale: opzionale
        if (bg && (bw != LCD_H_RES || bh != LCD_V_RES)) {  // misura sbagliata:
            heap_caps_free(bg);                            // meglio nero che
            bg = nullptr;                                  // righe sfasate
        }
        g_fb = (uint16_t *)heap_caps_malloc((size_t)LCD_H_RES * LCD_V_RES * 2, MALLOC_CAP_SPIRAM);
        ok = (g_fb != nullptr);
    }
    if (!ok) {                                     // tema assente/incompleto
        Serial.printf("[chooser] tema Magazine Madness non installato -> menu classico\n");
        for (int i = 0; i < NGAMES; i++) { mm_free(&big[i]); mm_free(&sml[i]); mm_free(&tit[i]); }
        if (bg) heap_caps_free(bg);
        if (g_fb) { heap_caps_free(g_fb); g_fb = nullptr; }
        return -1;
    }

    int sel = SEL_INIZIALE;                        // all'accensione: GIOCHI ARCADE
    mm_draw(bg, big, sml, tit, sel);
    lcd.vsync_begin();                             // per lo scorrimento fluido (idempotente)

    uint8_t prev = bt_get_buttons();
    uint8_t coda = 0;                              // ← / → arrivati durante uno scorrimento
    MenuRipeti rip = {};                           // tenere premuto = scorre di continuo
    int result = 0;
    uint32_t fiera_t = fiera_menu_inizio();        // 0 = MODALITA' FIERA spenta
    for (;;) {
        fiera_menu_attesa(&fiera_t);               // 30 s fermi -> gioco a caso (non torna)
        uint8_t b = bt_get_buttons();
        uint8_t edge = (uint8_t)((b & ~prev) | coda);
        coda = 0;
        prev = b;
        // COIN tenuto 2 s = VOLUME: barra a schermo e giro saltato (menu_volume.h)
        if (menu_volume(false)) { vTaskDelay(pdMS_TO_TICKS(30)); continue; }

        const uint8_t dirs = menu_ripeti(&rip, b, edge, B_LEFT | B_RIGHT);
        if (dirs & B_LEFT) {
            const int da = sel;
            sel = (sel + NGAMES - 1) % NGAMES;
            coda = mm_scorri(bg, big, sml, tit, da, -1, &prev);
        } else if (dirs & B_RIGHT) {
            const int da = sel;
            sel = (sel + 1) % NGAMES;
            coda = mm_scorri(bg, big, sml, tit, da, +1, &prev);
        }
        if (edge & B_FIRE)  { result = sel; break; }

        vTaskDelay(pdMS_TO_TICKS(30));
    }

    for (int i = 0; i < NGAMES; i++) { mm_free(&big[i]); mm_free(&sml[i]); mm_free(&tit[i]); }
    if (bg) heap_caps_free(bg);
    heap_caps_free(g_fb);
    g_fb = nullptr;
    lcd.clear_fb_black();
    return result;
}

// menu classico (tessere 320x432 con cornice): fa da riserva se il tema non c'e'
static int chooser_classic_run(void)
{
    uint16_t *panel[NGAMES] = { nullptr };
    int pw[NGAMES] = { 0 }, ph[NGAMES] = { 0 };
    // ⭐ parte da 1: la tessera CALIBRAZIONE DISPLAY la disegna il firmware,
    // quindi c'e' sempre qualcosa da mostrare. Serve davvero: se la microSD non
    // e' inserita e lo schermo e' rimasto di traverso, questo e' l'unico modo
    // per arrivare al comando che lo rimette dritto.
    int loaded = 1;
    for (int i = 0; i < NGAMES; i++) {
        int w = 0, h = 0;
        panel[i] = sd_load_scr(SCR_PATH[i], &w, &h);
        if (panel[i]) { pw[i] = w; ph[i] = h; loaded++; }  // w reale = stride per fb_put_img
        else Serial.printf("[chooser] MANCA %s\n", SCR_PATH[i]);
    }
    g_fb = (uint16_t *)heap_caps_malloc((size_t)LCD_H_RES * LCD_V_RES * 2, MALLOC_CAP_SPIRAM);

    // Prima bastava UN .scr assente (loaded < NGAMES) per saltare il menu e finire
    // dritti sul PC Engine, senza dire niente: sintomo confuso, causa invisibile.
    // Ora le tessere mancanti diventano segnaposto "MANCA SU SD: <file>" e il menu
    // resta navigabile; si ricade sul PCE solo se non c'e' PROPRIO nulla da mostrare.
    if (loaded == 0 || !g_fb) {
        for (int i = 0; i < NGAMES; i++) if (panel[i]) heap_caps_free(panel[i]);
        if (g_fb) heap_caps_free(g_fb);
        g_fb = nullptr;
        return 0;
    }

    int sel = SEL_INIZIALE;                               // all'accensione: GIOCHI ARCADE
    draw_menu(panel, pw, ph, sel);

    // loop input: agisce sui FRONTI (premi-e-rilascia), spostamento con wrap-around
    uint8_t prev = bt_get_buttons();
    int result = 0;
    uint32_t fiera_t = fiera_menu_inizio();               // 0 = MODALITA' FIERA spenta
    for (;;) {
        fiera_menu_attesa(&fiera_t);                      // 30 s fermi -> gioco a caso (non torna)
        uint8_t b = bt_get_buttons();
        uint8_t edge = b & ~prev;                        // tasti appena premuti
        prev = b;
        // COIN tenuto 2 s = VOLUME: barra a schermo e giro saltato (menu_volume.h)
        if (menu_volume(false)) { vTaskDelay(pdMS_TO_TICKS(30)); continue; }

        if (edge & B_LEFT)  { sel = (sel + NGAMES - 1) % NGAMES; draw_menu(panel, pw, ph, sel); }
        if (edge & B_RIGHT) { sel = (sel + 1)          % NGAMES; draw_menu(panel, pw, ph, sel); }
        if (edge & B_FIRE)  { result = sel; break; }

        vTaskDelay(pdMS_TO_TICKS(30));
    }

    for (int i = 0; i < NGAMES; i++) if (panel[i]) heap_caps_free(panel[i]);
    heap_caps_free(g_fb);
    g_fb = nullptr;
    lcd.clear_fb_black();                                 // pulisci prima di lanciare la scelta
    return result;
}

// ---------------------------------------------------------------- pannello
// ⭐⭐ IL MENU DI AVVIO SI VEDE SOLO CON IL MONITOR DRITTO. Se il pannello e'
// rimasto VERTICALE — cioe' si e' appena usciti da un gioco verticale lanciato
// da GIOCHI ARCADE (MOTORACE), che al long press fa `esp_restart()` e riporta
// qui — va rimesso orizzontale PRIMA di disegnare qualunque cosa, splash
// compreso.
// ⚠️ Il menu SHOOT'EM UP VERTICALI non passa di qui: quello si riprende i suoi
// giochi con `shmup_rientro_richiesto()` in GALAGONE.ino, tenendo il monitor
// girato apposta, e rimette dritto il pannello per conto suo quando si esce.
// ⭐ L'orientamento sopravvive al riavvio: `schermo_begin()` lo rilegge da NVS,
// ma solo se il contatto e' chiuso — se il pannello e' stato mosso a mano la
// posizione e' «non nota» (-1) e allora si gira lo stesso, che e' la scelta
// giusta: la ricerca si ferma comunque sulla camma orizzontale.
static bool ch_start_era_giu = false;

static bool ch_annulla(void)
{
    const bool giu = (bt_get_buttons() & 0x20) != 0;      // B_START
    if (!giu) { ch_start_era_giu = false; return false; }
    return !ch_start_era_giu;
}

// testo su nero blittato dritto sul pannello: qui non c'e' ancora nessun
// framebuffer allocato (stessa tecnica di am_text_center in arcade_menu.cpp)
static void ch_msg(int y, const char *s, uint16_t fg, int SC)
{
    const int n = (int)strlen(s), W = n * 8 * SC, H = 8 * SC;
    if (W > LCD_H_RES) return;
    uint16_t *buf = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_INTERNAL);
    if (!buf) buf = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_SPIRAM);
    if (!buf) return;
    for (int i = 0; i < W * H; i++) buf[i] = 0x0000;
    for (int ci = 0; ci < n; ci++) {
        char c = s[ci];
        if (c < 0x20 || c > 0x7E) c = 0x20;
        const uint8_t *g = FONT8X8[c - 0x20];
        for (int row = 0; row < 8; row++) {
            const uint8_t bits = g[row];
            for (int col = 0; col < 8; col++) {
                if (!(bits & (1 << col))) continue;
                for (int dy = 0; dy < SC; dy++)
                    for (int dx = 0; dx < SC; dx++)
                        buf[(row * SC + dy) * W + (ci * 8 + col) * SC + dx] = fg;
            }
        }
    }
    lcd.lcd_draw_bitmap((LCD_H_RES - W) / 2, y, (LCD_H_RES - W) / 2 + W, y + H, buf);
    heap_caps_free(buf);
}

static void raddrizza_il_pannello(void)
{
    schermo_begin();                                      // idempotente
    if (schermo_orientamento() == SCHERMO_ORIZZONTALE) return;
    bt_input_begin();                                     // serve il tasto per annullare
    schermo_set_annulla(ch_annulla);
    ch_start_era_giu = (bt_get_buttons() & 0x20) != 0;    // il tasto di adesso non annulla
    lcd.clear_fb_black();
    for (int k = 0; k < 3; k++)
        ch_msg(280, TR("RIMETTO IL DISPLAY ORIZZONTALE...",
                       "TURNING THE DISPLAY HORIZONTAL..."), 0xFFE0, 3);
    schermo_orienta(SCHERMO_ORIZZONTALE);
    lcd.clear_fb_black();
}

// ⭐ 14/11/2026 «ATTENDI» (richiesta utente: «per non vedere schermo ciano,
// schermo nero e poi menu boot»). Si esce da ogni menu con esp_restart(), e il
// ritorno al menu boot rifa' avvio, mount della SD e 7,3 MB di copertine
// (secondi di schermo nero). La scritta resta finche' il carosello non ridisegna
// tutto lo schermo.
static void ch_attendi(void)
{
    lcd.clear_fb_black();
    for (int k = 0; k < 3; k++)
        ch_msg((LCD_V_RES - 32) / 2, TR("ATTENDI...", "PLEASE WAIT..."), 0xFFE0, 4);
}

void menu_torna_al_boot(void)
{
    ch_attendi();
    vTaskDelay(pdMS_TO_TICKS(300));   // la scritta esce e si legge
    // ⛔ Pannello SPENTO prima del reset: col video fermo e il pannello acceso si
    //    vedeva lo schermo CIANO. Da qui al nuovo `lcd.begin()` resta nero.
    lcd.spegni_per_riavvio();
    vTaskDelay(pdMS_TO_TICKS(20));
    esp_restart();
}

int boot_chooser_run(void)
{
    raddrizza_il_pannello();                              // prima di disegnare NULLA
    splash_cold_boot();                                   // splash prima del menu
    bt_input_begin();                                     // gamepad (idempotente)
    // ATTENDI mentre si caricano le copertine. ⛔ NON all'accensione: li' c'e'
    // lo SPLASH a schermo, e la scritta lo coprirebbe.
    const bool a_freddo = (esp_reset_reason() == ESP_RST_POWERON);
    if (!a_freddo) ch_attendi();

    // ⭐ La microSD si monta QUI, prima di chiedergliele le copertine, per un
    // motivo solo: se il mount ha dovuto spegnere e riaccendere la card (perche'
    // il reset software con cui si esce dai giochi l'aveva lasciata impuntata a
    // meta' di una lettura — vedi sd_mount() in sd_rom.cpp) lo si vede scritto,
    // invece di far sparire il sintomo in silenzio. Su una scheda sana questa
    // riga non compare mai e il mount sarebbe avvenuto un istante dopo comunque.
    sd_mount_ready();
    if (sd_riaccensioni() > 0) {
        lcd.clear_fb_black();
        for (int k = 0; k < 3; k++)
            ch_msg(280, TR("SD RECUPERATA (SPENTA E RIACCESA)",
                           "SD RECOVERED (POWER-CYCLED)"), 0xFFE0, 2);
        vTaskDelay(pdMS_TO_TICKS(1500));
        if (a_freddo) lcd.clear_fb_black(); else ch_attendi();
    }

    // ⭐ 14/11/2026, richiesta utente («quando non si inserisce la SD cosa
    // scrive il display?»): prima NIENTE di chiaro — secondi di nero, poi un
    // falso «SD RECUPERATA» e tessere «MANCA SU SD». Ora lo si dice per esteso,
    // poi si va al menu, dove CALIBRAZIONE e IMPOSTAZIONI (disegnate dal
    // firmware) restano usabili. Testo grande ([[feedback_overlay_caratteri_grandi]]).
    if (sd_assente()) {
        Serial.printf("[chooser] microSD NON montata: SD assente\n");
        lcd.clear_fb_black();
        for (int k = 0; k < 3; k++) {
            ch_msg(190, TR("SD NON INSERITA", "NO SD CARD"), 0xF800, 5);
            ch_msg(280, TR("INSERISCI LA MICROSD E RIACCENDI",
                           "INSERT THE MICROSD AND POWER CYCLE"), 0xFFFF, 3);
            ch_msg(350, TR("CALIBRAZIONE E IMPOSTAZIONI FUNZIONANO",
                           "CALIBRATION AND SETTINGS STILL WORK"), 0x8C51, 2);
        }
        vTaskDelay(pdMS_TO_TICKS(4000));
        lcd.clear_fb_black();
    }

    // Prima il tema Magazine Madness; se i suoi file non sono sulla SD si usa
    // il menu classico, cosi' una SD non aggiornata non lascia senza menu.
    const int r = chooser_magazine_run();
    return (r >= 0) ? r : chooser_classic_run();
}

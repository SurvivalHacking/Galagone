// ============================================================================
// shmup_menu.cpp — voce 5 del menu di avvio: "SHOOT'EM UP VERTICALI".
//
// ⭐ Contiene i giochi a schermo VERTICALE, quelli per cui il monitor va girato
// FISICAMENTE di 90 gradi in senso antiorario. Non e' una categoria di genere
// scelta a gusto: e' l'elenco **misurato** dei moduli che hanno
// `*_PANNELLO_GIRATO 1` nel loro .cpp — cioe' quelli che a monitor dritto si
// vedrebbero coricati. Raggrupparli ha un senso pratico: si gira il pannello
// una volta e da qui ci si gioca a tutti.
// ⚠️ Questi giochi sono stati TOLTI da GIOCHI ARCADE (arcade_menu.cpp): ognuno
// sta in un posto solo, niente doppioni.
//
// ⭐ E' la copia esatta di arcade_menu.cpp (finestra scorrevole, sfondo
// fotografico, comandi): cambia solo la tabella dei giochi e i due titoli.
// Se si tocca il layout di uno, va toccato anche l'altro.
// ============================================================================
#include <Arduino.h>
#include <string.h>
#include "esp_heap_caps.h"   // heap_caps_malloc/free
#include "esp_system.h"      // esp_restart, esp_reset_reason
#include "esp_attr.h"        // RTC_NOINIT_ATTR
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
#include "ble_icona.h"       // spia BLUETOOTH in alto a destra
#include "shmup_menu.h"
#include "schermo.h"         // pannello motorizzato: si gira da solo
#include "fiera.h"           // MODALITA' FIERA: 30 s fermi -> un gioco a caso
#include "gyruss.h"
#include "xevious.h"
#include "mazinger.h"
#include "raiden.h"
#include "c1942.h"
#include "c1943.h"
#include "timeplt.h"
#include "batsugun.h"
#include "dogyuun.h"
#include "galaga.h"
#include "spaceinvaders.h"
#include "phoenix.h"         // PHOENIX (Amstar 1980), dati su SD
#include "galaxian.h"        // GALAXIAN (Namco 1979), dati su SD
#include "gaplus.h"          // GAPLUS (Namco 1984), dati su SD
#include "galaga88.h"        // GALAGA '88 (Namco 1987), dati su SD
#include "exerion.h"         // EXERION (Jaleco 1983), dati su SD
#include "mooncresta.h"      // MOON CRESTA (Nichibutsu 1980), dati su SD
#include "terracre.h"        // TERRA CRESTA (Nichibutsu 1985), dati su SD
// ⭐ I loghi di GALAGA e SPACE INVADERS stanno in FLASH, non sulla SD: quei due
// giochi sono interamente nel binario (ROM, grafica, suoni) e il logo era
// l'unica cosa rimasta fuori.
#include "machines/galaga/galaga_menu_logo.h"
#include "machines/spaceinvaders/spaceinvaders_menu_logo.h"
// ⭐ Lo sfondo del layout COL PANNELLO GIRATO sta in FLASH (600x1024, gia' al
// 30%): e' l'unico che si vede RIENTRANDO da un gioco, cioe' subito dopo un
// flash, e un file da copiare a mano sulla SD si traduce in «dopo il flash non
// c'e'». Si rifa' con `convert_shmup_bg.py`.
// ⚠️ 1,2 MB di .rodata in FLASH, ZERO byte di RAM (verificato: globali invariate
// e simbolo a 0x40xxxxxx, cioe' flash mappata, non L2MEM).
// ⛔ Tolto per errore il 2026-08-20 mentre si cercava il rallentamento del PC
// Engine, e SCAGIONATO: i giochi erano lenti anche senza. La causa era la VRAM
// del PC Engine in PSRAM ([[cabinatone_pce]]). Non ritoglierlo per quel motivo.
#include "machines/shmup/shmup_bg_vert.h"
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
static void sm_text_center(int y, const char *s, uint16_t fg, uint16_t bg, int SC)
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
static uint16_t *g_fb = nullptr;

// SFONDO. Ce ne sono DUE, uno per verso, e non e' un doppione evitabile: il
// menu si compone sul CANVAS, che col pannello dritto e' 1024x600 e col pannello
// girato e' 600x1024 (vedi sm_ruota_nel_fb). Una foto orizzontale messa nel
// canvas verticale non ci sta, e ruotarla al volo vorrebbe dire pagare un altro
// giro sui 614.400 pixel a ogni pressione di tasto.
//
//   pannello DRITTO  -> `/sdcard/arcade/menubg.scr` (la sala giochi), 1024x600,
//                       da SD in `g_bg`, prodotta da make_menu_bg.py
//   pannello GIRATO  -> `shmup_bg_vert[]`, 600x1024, **in FLASH**,
//                       prodotta da convert_shmup_bg.py
//
// ⭐⭐ PERCHE' IL VERTICALE E' IN FLASH E L'ORIZZONTALE NO. Quello orizzontale
// lo si incontra entrando dal menu di avvio, insieme a decine di altri file che
// stanno gia' sulla SD. Quello verticale lo si incontra **rientrando da un
// gioco**, cioe' subito dopo un flash: un file da copiare a mano, li', vuol dire
// «ho flashato e non c'e'» — referto vero del 2026-08-20, con il firmware
// perfettamente corretto e il .scr mai copiato. Stessa scelta, per una ragione
// parente, dello sfondo della CALIBRAZIONE ([[cabinatone_schermo_motorizzato]]).
// Prezzo: 1.228.800 byte di flash su 15 MB. In cambio sparisce anche una lettura
// da SD di 1,2 MB all'ingresso nel menu.
//
// ⚠️ L'attenuazione al 30% e' COTTA NEI DATI, non applicata qui: a runtime
// sarebbero 614.400 pixel riletti e riscritti a ogni tasto (~2,4 MB), quasi
// quanto la rotazione a blocchi che si e' appena ottimizzata. Per cambiare
// livello si ritocca `PCT` in convert_shmup_bg.py e si riflasha.
//
// `g_bg` resta quindi SOLO per l'orizzontale: caricato una volta in
// shmup_menu_start e riusato a ogni ridisegno. Se il file manca, fondo nero.
static uint16_t *g_bg = nullptr;
static int       g_bg_w = 0, g_bg_h = 0;

// ---------------------------------------------------------------- il CANVAS
// ⭐ Il menu si compone su un «canvas» che non e' per forza il framebuffer del
// pannello: col monitor GIRATO si disegna in verticale (600x1024, come lo vede
// il giocatore) e poi si ruota dentro g_fb. Tutte le funzioni di disegno usano
// g_cv/g_cw/g_ch, cosi' il codice del layout e' lo stesso nei due casi.
static uint16_t *g_cv = nullptr;
static int       g_cw = LCD_H_RES, g_ch = LCD_V_RES;
static uint16_t *g_vert = nullptr;             // canvas verticale (solo se serve)

static void sm_free_buffers(void)
{
    if (g_fb)   { heap_caps_free(g_fb);   g_fb = nullptr; }
    if (g_bg)   { heap_caps_free(g_bg);   g_bg = nullptr; g_bg_w = g_bg_h = 0; }
    if (g_vert) { heap_caps_free(g_vert); g_vert = nullptr; }
    g_cv = nullptr;
}

// ---------------------------------------------------------------- rientro
// Quando si lancia un gioco verticale si lascia un segno: all'uscita dal gioco
// (long press = esp_restart) il firmware riparte, e questo segno gli dice di
// rientrare QUI invece che nel menu di avvio, senza rigirare il monitor.
// ⚠️ In RTC_NOINIT: sopravvive al riavvio software ma NON all'accensione, dove
// contiene spazzatura — per questo c'e' la firma, piu' il controllo sul motivo
// del reset (a freddo si torna al menu di avvio, com'e' giusto).
#define SM_FIRMA 0x5348554Du                   // "SHUM"
static RTC_NOINIT_ATTR uint32_t sm_firma;
static RTC_NOINIT_ATTR uint32_t sm_rientra;

static void sm_arma_rientro(void)
{
    sm_firma   = SM_FIRMA;
    sm_rientra = 1;
}

bool shmup_rientro_richiesto(void)
{
    const esp_reset_reason_t r = esp_reset_reason();
    const bool ok = (sm_firma == SM_FIRMA) && (sm_rientra == 1) &&
                    (r != ESP_RST_POWERON) && (r != ESP_RST_BROWNOUT);
    sm_firma   = 0;                            // si consuma: vale una volta sola
    sm_rientra = 0;
    return ok;
}

static void sm_fb_text(int x, int y, const char *s, uint16_t fg, int SC)
{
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

static void sm_fb_text_center(int y, const char *s, uint16_t fg, int SC)
{
    int n = (int)strlen(s);
    int x = (g_cw - n * 8 * SC) / 2;
    if (x < 0) x = 0;
    sm_fb_text(x, y, s, fg, SC);
}

// Il canvas verticale (600x1024, come lo vede il giocatore) dentro il
// framebuffer del pannello (1024x600).
// ⛔ Il verso NON e' dedotto: e' quello gia' collaudato sul mobile in
// gyruss.cpp:126 — «fb gia' verticale -> va PRE-RUOTATO in senso ORARIO perche'
// il monitor, che gira ANTIORARIO, lo rimetta dritto». Quindi il pixel logico
// (x,y) finisce in (LCD_H_RES-1-y, x).
//
// ⛔⛔ SI RUOTA A BLOCCHI, NON RIGA PER RIGA. Il ciclo ovvio
//     for (y) for (x) g_fb[x*LCD_H_RES + (LCD_H_RES-1-y)] = src[x];
// scrive con passo LCD_H_RES pixel = **2048 byte, una potenza di due**: ogni
// scrittura da 2 byte cade in una linea di cache diversa e tutte le linee di un
// giro finiscono in pochissimi insiemi, quindi si buttano a vicenda. Misurato
// offline (`_verify_gfx/mk_shmup_rot.py`, simulatore di cache LRU): **614.400
// scritture su 614.400 in mancanza**, cioe' 76,2 MB di traffico verso la PSRAM
// per UN ridisegno — e il numero non cambia da 16 KB 4 vie a 128 KB 16 vie:
// nessuna cache puo' salvare quel passo.
// Lavorando a blocchi di 32x32 le scritture di un blocco sono CONSECUTIVE (32
// pixel = 64 byte = una linea intera) e le letture restano in pochi KB riusati
// 32 volte: **3,5 MB invece di 76,2, ventun volte meno**, con l'immagine
// identica pixel per pixel (verificato dallo stesso script).
// Era questo a rendere lo scorrimento della lista lento e a far perdere le
// pressioni: il ciclo dei tasti non campiona mentre disegna.
//
// ⚠️ 32 non e' un numero a caso: 32 pixel RGB565 sono esattamente una linea di
// cache da 64 byte, e con LCD_H_RES = 1024 l'inizio di ogni riga di blocco
// (1024-1-(y0+31) = 992-y0) e' multiplo di 32, quindi le linee sono anche
// ALLINEATE. Cambiando quel valore si perde una delle due cose.
static void sm_ruota_nel_fb(void)
{
    const int TB = 32;
    for (int y0 = 0; y0 < g_ch; y0 += TB) {
        const int y1 = (y0 + TB < g_ch) ? (y0 + TB) : g_ch;
        for (int x0 = 0; x0 < g_cw; x0 += TB) {
            const int x1 = (x0 + TB < g_cw) ? (x0 + TB) : g_cw;
            for (int x = x0; x < x1; x++) {
                // dentro il blocco si scrive in avanti: y che scende = x_fb che sale
                uint16_t *dst = g_fb + (size_t)x * LCD_H_RES + (LCD_H_RES - y1);
                const uint16_t *src = g_cv + (size_t)(y1 - 1) * g_cw + x;
                for (int y = y1 - 1; y >= y0; y--) { *dst++ = *src; src -= g_cw; }
            }
        }
    }
}

// ---------------------------------------------------------------- griglia
// Elenco giochi ARCADE. Ogni voce: nome, funzione di avvio (crea il suo task e
// ritorna, come gli altri moduli), logo .scr opzionale su SD (nullptr o file
// mancante = solo testo, nessun fallback muto).
struct ShmupGame {
    const char *name;
    void      (*start)(void);
    const char *logo_scr;
    // ⭐ Logo in FLASH, alternativa alla SD. Serve ai giochi che NON toccano la
    // scheda: se c'e', il .scr non viene nemmeno cercato. Sono gli stessi pixel
    // gia' scalati a 513x220, quindi il menu non deve fare niente di diverso.
    const unsigned short *logo_flash;
    int logo_w, logo_h;
};
// ⭐ ORDINE ALFABETICO per NOME VISUALIZZATO (richiesta dell'utente, 2026-08-01).
// I titoli che cominciano per cifra vengono prima delle lettere, come in ogni
// elenco. ⚠️ Un gioco nuovo va inserito al POSTO GIUSTO, non in fondo.
// L'ordine di questa tabella e' solo quello del menu: non e' legato a niente
// altro (la voce si lancia col puntatore a funzione, e la selezione non viene
// salvata da nessuna parte — si riparte sempre dalla prima).
//
// STORIA DEL LAYOUT, che serve quando si aggiunge una voce:
//  - OTTAVA voce (2026-07-28): il passo si sarebbe stretto a 17 px contro i
//    24 px di altezza del testo, cioe' righe SOVRAPPOSTE. Invece di
//    rimpicciolire il testo o rigenerare i loghi piu' bassi si e' guadagnato
//    spazio in alto: logo da y=150 a y=100 (sotto il titolo c'era un buco) e
//    lista da y=400 a y=340. Passo di nuovo 25 px, loghi invariati (max 240:
//    100+240 = 340, a filo), testo alla scala 3.
//  - NONA voce (2026-07-29): li' lo spazio in alto era finito davvero. Invece
//    di rimpicciolire il testo o passare a due colonne, la lista e' diventata
//    una FINESTRA SCORREVOLE (SM_VISIBILI voci per volta). Cosi' il passo resta
//    25 px e le voci successive non richiedono altro lavoro.
// ⭐ ORDINE ALFABETICO come il menu ARCADE (richiesta dell'utente, 2026-08-01).
// L'elenco viene dai moduli con `*_PANNELLO_GIRATO 1`: batsugun, dogyuun,
// gyruss, mazinger, raiden, xevious.
// ⚠️ SUPER XEVIOUS **non** e' qui: nonostante il nome e' il set Nintendo VS.
// (un NES da sala giochi) e il suo quadro e' ORIZZONTALE, 800x600 — resta in
// GIOCHI ARCADE. E' esattamente il tipo di svista che il nome fa fare.
static const ShmupGame SHMUP_GAMES[] = {
    // ⭐ 1942: ROM in FLASH (dal porting SPINNERINO), non su SD.
    { "1942",             c1942_start,    "/sdcard/arcade/1942.scr",     nullptr, 0, 0 },
    // ⭐ 1943: al contrario di 1942, ROM e grafica stanno sulla SD in /1943/
    //   (romconv_1943.py). Il quadro e' 256x224 ROT270, la stessa identica
    //   geometria di RAIDEN.
    { "1943",             c1943_start,    "/sdcard/arcade/1943.scr",     nullptr, 0, 0 },
    { "BATSUGUN",         batsugun_start, "/sdcard/arcade/batsugun.scr", nullptr, 0, 0 },
    { "DOGYUUN",          dogyuun_start,  "/sdcard/arcade/dogyuun.scr",  nullptr, 0, 0 },
    // ⭐ EXERION (Jaleco 1983, 2026-10-12): set padre `exerion`, programmi,
    //   grafica e tavolozza sulla SD in /exerion/ (romconv_exerion.py). Quadro
    //   320x224 ROT90 -> 224x320, 61,32 Hz; PPA 180 come PHOENIX, scale come
    //   RAINBOW ISLANDS (780x588).
    { "EXERION",          exerion_start,  "/sdcard/arcade/exerion.scr",  nullptr, 0, 0 },
    // ⭐⭐ GALAGA: NON TOCCA LA SD PER NIENTE. ROM, grafica e onde stanno negli
    // header PROGMEM, e da qui anche il logo del menu: il gioco e' completo nel
    // binario, non c'e' nessun file da copiare sulla scheda.
    // ⚠️ `logo_scr` e' apposta `nullptr`: se ci fosse un percorso, alla prima
    // occasione qualcuno rimetterebbe il .scr sulla SD e i due si potrebbero
    // sfasare. Il logo ha UNA sola sorgente ([[feedback_full33_compiled_file_check]]).
    { "GALAGA",           galaga_start,   nullptr,
      galaga_menu_logo, GALAGA_MENU_LOGO_W, GALAGA_MENU_LOGO_H_PX },
    // ⭐ GALAGA '88 (Namco 1987, Namco System 1, 2026-11-07): set padre
    //   `galaga88`, programmi, grafica e voci sulla SD in /galaga88/
    //   (romconv_galaga88.py). Quadro 288x224 ROT270 -> PPA 0, come RAIDEN.
    { "GALAGA '88",       galaga88_start, "/sdcard/arcade/galaga88.scr", nullptr, 0, 0 },
    // ⭐ GALAXIAN: set `galaxian` (i file portano il nome del genitore
    //   `galmidw`), ROM e grafica sulla SD in /galaxian/ (romconv_galaxian.py).
    //   Quadro 256x224 ROT90, la stessa geometria di FROGGER e SUPER COBRA.
    { "GALAXIAN",         galaxian_start, "/sdcard/arcade/galaxian.scr", nullptr, 0, 0 },
    // ⭐ GAPLUS (Namco 1984): set padre `gaplus`, ROM, grafica, stelle e il
    //   campione dell'esplosione sulla SD in /gaplus/ (romconv_gaplus.py).
    //   Quadro 288x224 ROT90 = 224x288, la stessa geometria di GALAGA.
    { "GAPLUS",           gaplus_start,   "/sdcard/arcade/gaplus.scr",   nullptr, 0, 0 },
    { "GYRUSS",           gyruss_start,   "/sdcard/arcade/gyruss.scr",   nullptr, 0, 0 },
    { "MAZINGER Z",       mazinger_start, "/sdcard/arcade/mazinger.scr", nullptr, 0, 0 },
    // ⭐ MOON CRESTA: set `mooncrst` (programma cifrato, decifrato dal
    //   convertitore), dati sulla SD in /mooncrst/ (romconv_mooncrst.py).
    //   Hardware GALAXIAN: stessa geometria 256x224 ROT90 e stesso guscio.
    { "MOON CRESTA",      mooncresta_start, "/sdcard/arcade/mooncrst.scr", nullptr, 0, 0 },
    // ⭐ PHOENIX: dati sulla SD in /phoenix/ (romconv_phoenix.py). Quadro
    //   256x208 ROT90 -> 208x256, **61,035 Hz** e 90.112 cicli di Z80 per
    //   quadro: e' l'unico gioco di questa lista che non gira a 60 Hz.
    { "PHOENIX",          phoenix_start,  "/sdcard/arcade/phoenix.scr",  nullptr, 0, 0 },
    { "RAIDEN",           raiden_start,   "/sdcard/arcade/raiden.scr",   nullptr, 0, 0 },
    // ⭐⭐ SPACE INVADERS: come GALAGA, tutto in flash — logo compreso.
    { "SPACE INVADERS",   spaceinvaders_start, nullptr,
      spaceinvaders_menu_logo, SPACEINVADERS_MENU_LOGO_W, SPACEINVADERS_MENU_LOGO_H_PX },
    // ⭐ TIME PILOT: come 1942, ROM in FLASH dal porting SPINNERINO PLUS.
    // TERRA CRESTA (Nichibutsu 1985): 68000 + Z80, dati su SD in /terracre/.
    { "TERRA CRESTA",     terracre_start, "/sdcard/arcade/terracre.scr", nullptr, 0, 0 },
    { "TIME PILOT",       timeplt_start,  "/sdcard/arcade/timeplt.scr",  nullptr, 0, 0 },
    { "XEVIOUS",          xevious_start,  "/sdcard/arcade/xevious.scr",  nullptr, 0, 0 },
};
#define SHMUP_N ((int)(sizeof(SHMUP_GAMES) / sizeof(SHMUP_GAMES[0])))

// I pixel del logo del gioco `sel`, presi dalla FLASH o dalla SD.
// ⚠️ `*da_liberare` e' non-nullo SOLO quando il buffer viene dalla SD: il logo in
//    flash non si libera. I due layout devono passare da qui e non chiamare
//    `sd_load_scr` da soli, o su Galaga si darebbe della FLASH in pasto a
//    `heap_caps_free`.
static const uint16_t *sm_logo(int sel, int *w, int *h, uint16_t **da_liberare)
{
    *da_liberare = nullptr;
    if (SHMUP_GAMES[sel].logo_flash) {
        *w = SHMUP_GAMES[sel].logo_w;
        *h = SHMUP_GAMES[sel].logo_h;
        return (const uint16_t *)SHMUP_GAMES[sel].logo_flash;
    }
    if (!SHMUP_GAMES[sel].logo_scr) return nullptr;
    *da_liberare = sd_load_scr(SHMUP_GAMES[sel].logo_scr, w, h);
    return *da_liberare;
}

// Compone l'intera schermata (titolo + logo del selezionato + lista con cursore)
// in g_fb e la blitta. Menu, non hot-path: ridisegnare a ogni spostamento va bene.
static void sm_draw_oriz(int sel)
{
    g_cv = g_fb; g_cw = LCD_H_RES; g_ch = LCD_V_RES;   // si disegna nel pannello

    // base: sfondo fotografico se c'e', altrimenti nero come prima
    if (g_bg && g_bg_w == LCD_H_RES && g_bg_h == LCD_V_RES)
        memcpy(g_fb, g_bg, (size_t)LCD_H_RES * LCD_V_RES * 2);
    else
        memset(g_fb, 0, (size_t)LCD_H_RES * LCD_V_RES * 2);
    // ⚠️ scala 4 e non 6: "SHOOT'EM UP VERTICALI" sono 21 caratteri (anche in inglese),
    // che a 6 farebbero 21*8*6 = 1008 px su 1024 — a filo. A 4 sono 672.
    sm_fb_text_center(40, TR("SHOOT'EM UP VERTICALI", "VERTICAL SHOOT'EM UPS"), 0xFFE0, 4);

    // logo del gioco selezionato: dalla flash se ce l'ha, altrimenti dalla SD
    int lw = 0, lh = 0;
    uint16_t *da_liberare = nullptr;
    const uint16_t *logo = sm_logo(sel, &lw, &lh, &da_liberare);
    if (logo) {
        int lx = (LCD_H_RES - lw) / 2, ly = 100;   // 150 -> 100: spazio per l'8a voce
        if (lx < 0) lx = 0;
        int cw = (lw < LCD_H_RES) ? lw : LCD_H_RES;
        int ch = (ly + lh < LCD_V_RES) ? lh : (LCD_V_RES - ly);
        for (int r = 0; r < ch; r++)
            memcpy(g_fb + (size_t)(ly + r) * LCD_H_RES + lx,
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
    // SM_VISIBILI righe da line_h; oltre quel numero la lista SCORRE invece di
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
    const int SM_VISIBILI = (y_cmd - y0 - line_h) / step_max + 1;   // = 5 (19/11, passo 39)
    const int n_vis = (SHMUP_N < SM_VISIBILI) ? SHMUP_N : SM_VISIBILI;
    int primo = 0;
    if (SHMUP_N > n_vis) {
        primo = sel - n_vis / 2;
        if (primo < 0) primo = 0;
        if (primo > SHMUP_N - n_vis) primo = SHMUP_N - n_vis;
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
        if (k == n_vis - 1 && primo + n_vis < SHMUP_N)   marca = "v";
        snprintf(line, sizeof(line), "%s %s", marca, SHMUP_GAMES[i].name);
        sm_fb_text_center(y0 + k * step, line, (i == sel) ? 0xFFFF : 0x8C51, 3);
    }

    sm_fb_text_center(545, TR("SU/GIU scegli   FIRE gioca   START menu", "UP/DOWN select   FIRE play   START menu"), 0x8C51, 2);

    // spia BLUETOOTH. Qui il canvas E' il framebuffer del pannello (monitor
    // dritto), quindi «in alto a destra» e' lo stesso per tutti e due.
    ble_icona_disegna(g_cv, g_cw, g_ch);
}

// ============================================================================
// LA STESSA LISTA COL MONITOR GIRATO (600x1024 come la vede il giocatore).
// ⭐ Serve perche' uscendo da un gioco verticale si torna QUI e il pannello e'
// ancora in verticale: disegnarla in orizzontale la farebbe leggere di traverso.
// ⚠️ Layout SEPARATO da quello orizzontale, non una versione parametrica: cosi'
// il menu che gia' funziona non cambia di un pixel. Le misure sono diverse
// perche' lo spazio e' diverso — 600 px di larghezza non tengono il titolo alla
// scala 4 (21 caratteri x 32 = 672).
// ============================================================================
static void sm_draw_vert(int sel)
{
    g_cv = g_vert; g_cw = LCD_V_RES; g_ch = LCD_H_RES;      // 600 x 1024

    // base: lo sfondo verticale, dalla FLASH. Niente SD, niente allocazione,
    // niente da copiare: e' dentro il binario, quindi c'e' sempre.
    // ⚠️ Le misure dell'header devono essere quelle del CANVAS, non del pannello:
    //    il controllo e' a tempo di compilazione, cosi' se qualcuno rigenerasse
    //    lo sfondo a 1024x600 la build si ferma invece di produrre strisce.
    static_assert(SHMUP_BG_W == LCD_V_RES && SHMUP_BG_H_PX == LCD_H_RES,
                  "shmup_bg_vert deve essere 600x1024 (il canvas girato), "
                  "non 1024x600: rigenerare con convert_shmup_bg.py");
    memcpy(g_cv, shmup_bg_vert, (size_t)g_cw * g_ch * 2);

    sm_fb_text_center(40, TR("SHOOT'EM UP", "VERTICAL"),    0xFFE0, 4);
    sm_fb_text_center(90, TR("VERTICALI",   "SHOOT'EM UPS"), 0xFFE0, 4);   // 12 x 32 = 384 < 600

    // logo del gioco selezionato, centrato e ritagliato alla larghezza utile
    int lw = 0, lh = 0;
    uint16_t *da_liberare = nullptr;
    const uint16_t *logo = sm_logo(sel, &lw, &lh, &da_liberare);
    if (logo) {
        const int cw = (lw < g_cw) ? lw : g_cw;
        const int lx = (g_cw - cw) / 2, ly = 190;
        const int ch = (ly + lh < g_ch) ? lh : (g_ch - ly);
        for (int r = 0; r < ch; r++)
            memcpy(g_cv + (size_t)(ly + r) * g_cw + lx, logo + (size_t)r * lw, (size_t)cw * 2);
        if (da_liberare) heap_caps_free(da_liberare);
    }

    // lista: qui ci stanno tutte, niente finestra scorrevole (1024 px di altezza).
    // ⚠️ IL PASSO SI CALCOLA, non e' piu' fisso a 44. Con la DECIMA voce
    // (SPACE INVADERS, 2026-08-17) l'ultima riga sarebbe finita a y=956+24=980,
    // cioe' SOPRA le due righe dei comandi (940 e 970). Invece di spostare a mano
    // l'origine — che poi si romperebbe di nuovo all'undicesima — il passo si
    // stringe da solo fino a riempire lo spazio utile, esattamente come fa gia'
    // il layout ORIZZONTALE ([[cabinatone_menu_shmup_verticali]]).
    // Con 10 voci viene 38 px, contro i 24 px di altezza del testo.
    // ⛔⛔ 14/11/2026 (utente): «rientrando da un gioco non c'e' lo stesso spazio
    //    fra i giochi del menu d'inizio». Con 18 voci il passo calcolato era
    //    (930-560-24)/17 = 20 px, MENO dei 24 px del testo: righe attaccate.
    //    L'orizzontale (quello che si vede entrando) ha 25 px e una FINESTRA
    //    SCORREVOLE. Ora anche qui: passo FISSO = quello dell'orizzontale
    //    ((545-340-24)/(8-1) = 25), e oltre le righe che stanno la lista SCORRE,
    //    con le stesse frecce ^ v. Righe visibili: (930-560-24)/25+1 = 14.
    // ⛔⛔ 19/11/2026 (utente): «metti la distanza dei giochi SPINNER precedente
    //    anche negli SHOOT EM UP». Il menu SPINNER verticale (sp_draw_vert) con
    //    9 giochi ha passo (930-560-24)/(9-1) = 43 px: qui lo stesso, FISSO.
    //    Le 18 voci non stanno tutte: righe visibili (930-560-24)/43+1 = 9,
    //    il resto SCORRE con le frecce ^ v come prima.
    const int y0 = 560, y_cmd = 930, line_h = 24;
    const int passo = 24 + 15;                             // = 39: 24 testo + 15 vuoto (utente 19/11)
    const int vis_max = (y_cmd - y0 - line_h) / passo + 1; // = 9 (346/39+1)
    const int n_vis = (SHMUP_N < vis_max) ? SHMUP_N : vis_max;
    int primo = 0;
    if (SHMUP_N > n_vis) {                // clamp sul PRIMO, come in sm_draw_oriz
        primo = sel - n_vis / 2;
        if (primo < 0) primo = 0;
        if (primo > SHMUP_N - n_vis) primo = SHMUP_N - n_vis;
    }
    for (int k = 0; k < n_vis; k++) {
        const int i = primo + k;
        char line[48];
        const char *marca = (i == sel) ? ">" : " ";
        if (k == 0 && primo > 0)                        marca = "^";
        if (k == n_vis - 1 && primo + n_vis < SHMUP_N)  marca = "v";
        snprintf(line, sizeof(line), "%s %s", marca, SHMUP_GAMES[i].name);
        sm_fb_text_center(y0 + k * passo, line, (i == sel) ? 0xFFFF : 0x8C51, 3);
    }

    sm_fb_text_center(940, TR("SU/GIU  FIRE gioca", "UP/DOWN  FIRE play"), 0x8C51, 2);
    sm_fb_text_center(970, TR("START menu boot", "START boot menu"), 0x8C51, 2);

    // ⛔ La spia va disegnata QUI, nel canvas 600x1024, e non dopo la rotazione:
    // «in alto a destra» e' in alto a destra PER CHI GUARDA, e col monitor
    // girato le due cose non coincidono. Disegnandola nel framebuffer del
    // pannello finirebbe in un altro angolo — e' lo stesso errore gia' pagato
    // sulla barra del volume ([[feedback_barra_volume_player_autonomi]]).
    ble_icona_disegna(g_cv, g_cw, g_ch);

    sm_ruota_nel_fb();
}

static void sm_draw_menu(int sel)
{
    if (!g_fb) return;
    if (g_vert) sm_draw_vert(sel);       // pannello girato
    else        sm_draw_oriz(sel);

    for (int k = 0; k < 3; k++)          // riempie tutti i framebuffer DPI
        lcd.lcd_draw_bitmap(0, 0, LCD_H_RES, LCD_V_RES, g_fb);
}

// Freno d'emergenza per le rotazioni: senza, se una camma non scattasse il
// pannello girerebbe all'infinito e non ci sarebbe modo di fermarlo.
//
// ⛔⛔ MA il tasto e' lo STESSO con cui si esce dal menu, e si esce tenendolo
// premuto. Referto dell'utente: «uscendo dal menu dei giochi verticali il
// display non torna orizzontale» — la rotazione partiva e si annullava subito,
// perche' al primo controllo trovava START ancora giu'.
// ✅ Si annulla solo su una pressione NUOVA: lo stato del tasto viene fotografato
// quando la rotazione comincia, e finche' resta quello non conta.
static bool sm_start_era_giu = false;

static bool sm_annulla(void)
{
    const bool giu = (bt_get_buttons() & B_START) != 0;
    if (!giu) { sm_start_era_giu = false; return false; }   // rilasciato: da qui in poi vale
    return !sm_start_era_giu;
}

// Messaggio a tutto schermo mentre il monitor gira: sono secondi in cui non
// succede nient'altro, e senza avviso la console sembra piantata.
static void sm_avviso(const char *s)
{
    lcd.clear_fb_black();
    for (int k = 0; k < 3; k++)
        sm_text_center(280, s, 0xFFE0, 0x0000, 3);
}

// Gira il monitor, se non e' gia' dove deve stare.
static void sm_ruota(int orient, const char *msg)
{
    if (schermo_orientamento() == orient) return;
    sm_start_era_giu = (bt_get_buttons() & B_START) != 0;   // il tasto di adesso non annulla
    sm_avviso(msg);
    schermo_orienta(orient);
}

void shmup_menu_start(void)
{
    bt_input_begin();                 // idempotente (il chooser l'ha gia' chiamata)
    schermo_begin();                  // idempotente
    schermo_set_annulla(sm_annulla);
    lcd.clear_fb_black();

    // ⭐ 14/11/2026, richiesta utente: «quando entri il display deve subito
    // ruotare in verticale, cosi' e' gia' pronto». Prima girava solo al FIRE,
    // cioe' al lancio del gioco, e la lista si vedeva in orizzontale. Ora si
    // gira ENTRANDO: la lista esce gia' nel layout verticale (`g_vert` qui
    // sotto) e il FIRE trova il monitor a posto (sm_ruota non fa niente).
    // - Rientrando da un gioco e' gia' verticale: sm_ruota torna subito.
    // - Motore spento dal menu o rotazione annullata con START: l'orientamento
    //   resta orizzontale e la lista si disegna in orizzontale, come prima.
    // ⚠️ Qui la SD e' ferma (le copertine del menu boot sono gia' caricate e lo
    //    sfondo orizzontale si legge DOPO): il motore non gira mai insieme a
    //    una lettura ([[cabinatone_schermo_motorizzato]], spunto sui 5V).
    sm_ruota(SCHERMO_VERTICALE, TR("GIRO IL DISPLAY IN VERTICALE...", "TURNING THE DISPLAY VERTICAL..."));

    g_fb = (uint16_t *)heap_caps_malloc((size_t)LCD_H_RES * LCD_V_RES * 2, MALLOC_CAP_SPIRAM);
    // ⭐ Se il monitor e' GIRATO (di norma si': lo si e' appena girato qui sopra)
    // serve il canvas verticale: la lista va disegnata come la vede il giocatore.
    if (g_fb && schermo_orientamento() == SCHERMO_VERTICALE)
        g_vert = (uint16_t *)heap_caps_malloc((size_t)LCD_H_RES * LCD_V_RES * 2, MALLOC_CAP_SPIRAM);
    // sfondo da SD: serve SOLO al layout orizzontale. Quello del layout girato
    // sta in flash (`shmup_bg_vert`) e non ha bisogno di niente.
    if (g_fb && !g_vert) g_bg = sd_load_scr("/sdcard/arcade/menubg.scr", &g_bg_w, &g_bg_h);

    int sel = 0;
    if (g_fb) {
        sm_draw_menu(sel);
    } else {
        // PSRAM esaurita: almeno il testo, blittato direttamente (niente logo/cursore)
        for (int k = 0; k < 3; k++) {
            sm_text_center(120, TR("SHOOT'EM UP VERTICALI", "VERTICAL SHOOT'EM UPS"), 0xFFE0, 0x0000, 3);
            sm_text_center(260, "FIRE = BATSUGUN", 0xFFFF, 0x0000, 3);
            sm_text_center(320, TR("(SU/GIU per gli altri)", "(UP/DOWN for the others)"), 0x8C51, 0x0000, 2);
            sm_text_center(440, TR("START = torna al menu boot", "START = back to boot menu"), 0x8C51, 0x0000, 2);
        }
    }

    // Navigazione: SU/GIU muovono il cursore, FIRE lancia il selezionato (che
    // crea il suo task e ritorna: usciamo e setup() finisce, loop() a vuoto),
    // START torna al menu boot via esp_restart.
    uint8_t prev = bt_get_buttons();
    MenuRipeti sm_rip = { 0, 0 };   // stato dello scorrimento tenendo premuto
    uint32_t fiera_t = fiera_menu_inizio();   // 0 = MODALITA' FIERA spenta
    for (;;) {
        // 30 s senza toccare niente -> parte un gioco a caso (non torna)
        fiera_menu_attesa(&fiera_t);
        uint8_t b = bt_get_buttons();
        uint8_t edge = b & ~prev;
        prev = b;
        // COIN tenuto 2 s = VOLUME: barra a schermo e giro saltato (menu_volume.h)
        // ⛔ 23/10/2026: era `menu_volume(true)` SEMPRE. Ma entrando dal menu di
        //    avvio il monitor e' ancora ORIZZONTALE (gira solo lanciando un
        //    gioco) e la lista e' disegnata in orizzontale: la barra verticale
        //    finiva sul bordo DESTRO invece che in alto. Come GIOCHI SPINNER: la
        //    barra segue il LAYOUT disegnato, cioe' se c'e' il canvas girato.
        if (menu_volume(g_vert != nullptr)) { vTaskDelay(pdMS_TO_TICKS(30)); continue; }
        // ⭐ SU/GIU passano da `menu_ripeti`: tenendo premuto la lista SCORRE
        //    invece di avanzare di una voce per pressione (le manopole
        //    stanno in menu_ripeti.h). FIRE e START restano sul FRONTE:
        //    un lancio non si deve ripetere.
        const uint8_t dirs = menu_ripeti(&sm_rip, b, edge, B_UP | B_DOWN);
        if (dirs & B_UP)   { sel = (sel - 1 + SHMUP_N) % SHMUP_N; if (g_fb) sm_draw_menu(sel); }
        if (dirs & B_DOWN) { sel = (sel + 1) % SHMUP_N;      if (g_fb) sm_draw_menu(sel); }
        if (edge & B_FIRE) {
            sm_free_buffers();            // la PSRAM serve all'emulatore
            // ⭐ Il monitor si gira DA SOLO prima di lanciare, e l'ordine conta:
            // prima la rotazione, poi il gioco — che appena parte si mette a
            // leggere le ROM dalla SD, e la SD non si tocca mentre il motore
            // assorbe (spunto 200-300 mA sulla stessa rete 5V).
            sm_ruota(SCHERMO_VERTICALE, TR("GIRO IL DISPLAY IN VERTICALE...", "TURNING THE DISPLAY VERTICAL..."));
            sm_arma_rientro();            // uscendo dal gioco si torna QUI
            lcd.clear_fb_black();
            SHMUP_GAMES[sel].start();
            return;
        }
        if (edge & B_START) break;
        vTaskDelay(pdMS_TO_TICKS(30));
    }

    // ⭐ Si esce verso il menu di avvio: il monitor torna ORIZZONTALE prima del
    // riavvio, cosi' il menu si vede dritto.
    sm_free_buffers();
    sm_ruota(SCHERMO_ORIZZONTALE, TR("RIMETTO IL DISPLAY ORIZZONTALE...", "TURNING THE DISPLAY HORIZONTAL..."));
    menu_torna_al_boot();             // «ATTENDI...», pannello spento, riavvio (chooser.h)
}

// ---------------------------------------------------------------- FIERA
// Lo stesso lancio del FIRE qui sopra, senza la lista: lo chiama fiera.cpp
// appena dopo il riavvio. ⛔ NON arma `sm_arma_rientro()`: quel segno in
// setup() viene guardato PRIMA di RIENTRO_FIERA, e il cronometro della fiera
// riporterebbe in questa lista invece che al gioco successivo. Uscendo a mano
// (START 3 s) si torna al menu di avvio, che rimette il display dritto.
int shmup_fiera_quanti(void) { return SHMUP_N; }

void shmup_fiera_lancia(int i)
{
    if (i < 0 || i >= SHMUP_N) return;
    bt_input_begin();                 // idempotente
    schermo_begin();                  // idempotente
    schermo_set_annulla(sm_annulla);
    sm_ruota(SCHERMO_VERTICALE, TR("GIRO IL DISPLAY IN VERTICALE...", "TURNING THE DISPLAY VERTICAL..."));
    lcd.clear_fb_black();
    fiera_in_gioco();                 // 2 minuti, o 30 s dall'ultimo tasto
    SHMUP_GAMES[i].start();
}

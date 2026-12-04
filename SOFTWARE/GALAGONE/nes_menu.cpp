// ============================================================================
// nes_menu.cpp — sottomenu GIOCHI NES.
//
// ⭐⭐ TRASCRITTO da `spinner_menu.cpp`, che gira: stessa composizione in un
//    framebuffer PSRAM, stessa finestra scorrevole, stesso `menu_ripeti` per
//    lo scorrimento tenendo premuto, stesso rientro. Cambiano tre cose, tutte
//    perche' il NES le impone:
//      1. le voci vengono da `nes_giochi.h`, non da una tabella locale: la
//         stessa lista la usa `nes.cpp` per sapere regione e batteria, e due
//         copie divergerebbero alla prima aggiunta;
//      2. si lancia `nes_start(voce)`, non una funzione per gioco;
//         (18/10: le voci ora vengono dalla CARTELLA `/sdcard/nes/`, e la
//         tabella di `nes_giochi.h` ne completa i dati — vedi «lista» sotto)
//      3. NESSUNA voce verticale: il NES e' landscape, il pannello resta
//         dritto. Per questo non c'e' niente di `schermo.h` qui dentro —
//         tranne il raddrizzamento all'ingresso, che serve se si arriva qui
//         uscendo da un gioco girato di un'ALTRA lista.
//
// ⚠️ La lista mostra SOLO il titolo. Regione (PAL/NTSC) e batteria sono dati
//    del firmware — li dichiara `nes_giochi.h` e li usa `nes.cpp` — e NON si
//    scrivono accanto al nome: tolti su richiesta dell'utente il 21/09.
// ============================================================================
#include <Arduino.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <dirent.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "chooser.h"            // menu_torna_al_boot(): «ATTENDI...» all'uscita
#include "input_bt.h"
#include "menu_volume.h"    // il volume si regola anche nei menu
#include "menu_ripeti.h"
#include "sd_rom.h"
#include "font8x8.h"
#include "ble_icona.h"
#include "rientro.h"
#include "schermo.h"
#include "nes_menu.h"
#include "nes.h"
#include "machines/nes/nes_giochi.h"
#include "lingua.h"             // TR(): scritte in italiano / inglese

extern jd9165_lcd lcd;

#define B_UP    0x04
#define B_DOWN  0x08
#define B_FIRE  0x10
#define B_START 0x20

// ---------------------------------------------------------------- framebuffer
static uint16_t *g_nfb = nullptr;
static uint16_t *g_nbg = nullptr;
static int       g_nbg_w = 0, g_nbg_h = 0;

static void nm_free_buffers(void)
{
    if (g_nfb) { heap_caps_free(g_nfb); g_nfb = nullptr; }
    if (g_nbg) { heap_caps_free(g_nbg); g_nbg = nullptr; g_nbg_w = g_nbg_h = 0; }
}

static void nm_fb_text(int x, int y, const char *s, uint16_t fg, int SC)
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
                        g_nfb[(size_t)py * LCD_H_RES + px] = fg;
                    }
                }
            }
        }
    }
}

static void nm_fb_text_center(int y, const char *s, uint16_t fg, int SC)
{
    int n = (int)strlen(s);
    int x = (LCD_H_RES - n * 8 * SC) / 2;
    if (x < 0) x = 0;
    nm_fb_text(x, y, s, fg, SC);
}

// testo blittato diretto (ripiego quando la PSRAM per g_nfb non c'e')
static void nm_text_center(int y, const char *s, uint16_t fg, uint16_t bg, int SC)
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

// ---------------------------------------------------------------- lista
// ⭐⭐ 18/10: la lista la fa la CARTELLA `/sdcard/nes/`, non piu' la sola
//    tabella del firmware: un .nes copiato sulla SD compare nel menu SENZA
//    ricompilare ne' flashare. `nes_giochi.h` resta, e per i SUOI file comanda
//    lei (titolo, CRC, regione, batteria verificati a mano).
//    Per un file che la tabella non conosce:
//      - TITOLO   = nome del file senza ".nes" e senza le "(...)" / "[...]",
//                   in maiuscolo; se due file danno lo stesso titolo (USA ed
//                   Europe) si tiene il nome intero, se no salvataggi e voci
//                   si confonderebbero;
//      - REGIONE  = dal nome (USA/Japan/World -> NTSC, Europe/PAL/paesi -> PAL),
//                   poi dall'intestazione NES 2.0, altrimenti NTSC;
//      - BATTERIA = bit 1 del byte 6 dell'intestazione iNES;
//      - CRC      = 0 = non controllato (nes_verifica lo salta).
//    Se la cartella non ha nessun .nes si mostra la tabella com'era, cosi' chi
//    entra trova ancora «COPIA ... SULLA SD» invece di una lista vuota.
// ⚠️ La lista sta in PSRAM e NON si libera: `nes_start()` tiene il puntatore
//    alla voce scelta per tutta la partita (e si esce con esp_restart()).
// ⛔ Zero globali nuove: puntatore e conteggio stanno nello stack di
//    `nes_menu_start` ([[feedback_pce_lento_globali_soglia_vram]]).
#define NM_DIR_NES     "/sdcard/nes"
#define NM_MAX_GIOCHI  200

typedef struct {
    char file[84];      // nes.cpp: rom_path[96] = "/sdcard/nes/" (12) + 83
    char titolo[40];    // "> " + 39 caratteri a scala 3 = 984 px: entra nei 1024
    nes_gioco_t g;
} nm_voce_t;

static bool nm_contiene(const char *s, const char *chi)
{
    const size_t n = strlen(chi);
    for (; *s; s++)
        if (strncasecmp(s, chi, n) == 0) return true;
    return false;
}

static uint8_t nm_regione(const char *nome, const uint8_t *h)
{
    const char *tag = strchr(nome, '(');
    if (tag) {
        // ⚠️ NTSC PRIMA: «(USA, Europe)» e' un dump che gira giusto a 60 Hz.
        static const char *const NTSC[] = { "USA", "Japan", "World", "(U)", "(J)", "(JU)", "(UE)" };
        static const char *const PAL[]  = { "Europe", "(E)", "PAL", "Germany", "France", "Spain",
                                            "Italy", "Sweden", "Netherlands", "Australia", "(UK)",
                                            "Scandinavia" };
        for (size_t k = 0; k < sizeof(NTSC) / sizeof(NTSC[0]); k++) if (nm_contiene(tag, NTSC[k])) return 0;
        for (size_t k = 0; k < sizeof(PAL)  / sizeof(PAL[0]);  k++) if (nm_contiene(tag, PAL[k]))  return 1;
    }
    // NES 2.0 (byte 7, bit 2-3 = 10): il byte 12 dice la regione, e li' e' affidabile.
    if ((h[7] & 0x0C) == 0x08) return ((h[12] & 0x03) == 1) ? 1 : 0;
    return 0;
}

// corto = taglia alla prima "(" o "[" (il titolo pulito); altrimenti nome intero
static void nm_titolo(char *dst, size_t dsz, const char *nome, bool corto)
{
    size_t m = strlen(nome) - 4;                    // via ".nes"
    if (corto) {
        for (size_t i = 0; i < m; i++)
            if (nome[i] == '(' || nome[i] == '[') { m = i; break; }
        while (m > 0 && nome[m - 1] == ' ') m--;
        if (m == 0) m = strlen(nome) - 4;           // nome tutto tra parentesi
    }
    if (m >= dsz) m = dsz - 1;
    for (size_t i = 0; i < m; i++) dst[i] = (char)toupper((unsigned char)nome[i]);
    dst[m] = 0;
}

static int nm_cmp(const void *a, const void *b)
{
    return strcasecmp(((const nm_voce_t *)a)->titolo, ((const nm_voce_t *)b)->titolo);
}

// Ritorna quanti giochi; *out punta a voci che restano vive fino al riavvio.
static int nm_lista_dalla_sd(const nes_gioco_t **out)
{
    *out = NES_GIOCHI;                              // ripiego: la tabella
    if (!sd_mount_ready()) return NES_GIOCHI_N;
    DIR *d = opendir(NM_DIR_NES);
    if (!d) return NES_GIOCHI_N;
    nm_voce_t *v = (nm_voce_t *)heap_caps_calloc(NM_MAX_GIOCHI, sizeof(nm_voce_t), MALLOC_CAP_SPIRAM);
    if (!v) { closedir(d); return NES_GIOCHI_N; }

    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) != nullptr && n < NM_MAX_GIOCHI) {
        const char *nome = e->d_name;
        const size_t l = strlen(nome);
        if (l <= 4 || strcasecmp(nome + l - 4, ".nes") != 0) continue;
        if (nome[0] == '.') continue;               // i "._x.nes" che lascia il Mac
        nm_voce_t *x = &v[n];
        if (l >= sizeof(x->file)) continue;         // non entrerebbe in rom_path

        const nes_gioco_t *t = nullptr;
        for (int k = 0; k < NES_GIOCHI_N; k++)
            if (strcasecmp(NES_GIOCHI[k].file, nome) == 0) { t = &NES_GIOCHI[k]; break; }

        memcpy(x->file, nome, l + 1);
        if (t) {
            x->g = *t;
            snprintf(x->titolo, sizeof(x->titolo), "%s", t->titolo);
        } else {
            char p[100];
            uint8_t h[16];
            snprintf(p, sizeof(p), NM_DIR_NES "/%s", nome);
            FILE *f = fopen(p, "rb");
            if (!f) continue;
            const size_t letti = fread(h, 1, sizeof(h), f);
            fclose(f);
            if (letti != sizeof(h) || memcmp(h, "NES\x1A", 4) != 0) continue;   // non e' iNES
            nm_titolo(x->titolo, sizeof(x->titolo), nome, true);
            x->g.cover = nullptr;
            x->g.crc32 = 0;
            x->g.pal   = nm_regione(nome, h);
            x->g.sram  = (h[6] & 0x02) ? 1 : 0;
        }
        n++;
    }
    closedir(d);
    if (n == 0) { heap_caps_free(v); return NES_GIOCHI_N; }

    // Titoli doppi: il nome intero, ma SOLO a chi non sta in tabella — il
    // titolo di tabella da' il nome al .sav (Kirby) e non deve cambiare.
    qsort(v, n, sizeof(nm_voce_t), nm_cmp);
    for (int i = 0; i + 1 < n; i++)
        if (strcasecmp(v[i].titolo, v[i + 1].titolo) == 0)
            for (int j = i; j <= i + 1; j++)
                if (!v[j].g.crc32) nm_titolo(v[j].titolo, sizeof(v[j].titolo), v[j].file, false);
    qsort(v, n, sizeof(nm_voce_t), nm_cmp);

    // ⚠️ I puntatori si fissano DOPO l'ordinamento: qsort sposta le voci.
    nes_gioco_t *g = (nes_gioco_t *)heap_caps_malloc((size_t)n * sizeof(nes_gioco_t), MALLOC_CAP_SPIRAM);
    if (!g) { heap_caps_free(v); return NES_GIOCHI_N; }
    for (int i = 0; i < n; i++) {
        g[i] = v[i].g;
        g[i].file   = v[i].file;
        g[i].titolo = v[i].titolo;
    }
    *out = g;
    return n;
}

// ---------------------------------------------------------------- schermata
static void nm_draw_menu(int sel, const nes_gioco_t *giochi, int n_giochi)
{
    if (g_nbg && g_nbg_w == LCD_H_RES && g_nbg_h == LCD_V_RES)
        memcpy(g_nfb, g_nbg, (size_t)LCD_H_RES * LCD_V_RES * 2);
    else
        memset(g_nfb, 0, (size_t)LCD_H_RES * LCD_V_RES * 2);

    nm_fb_text_center(40, TR("GIOCHI NES", "NES GAMES"), 0xFFE0, 6);

    // copertina del selezionato, se c'e' (oggi nessuno dei quattro ne ha una:
    // il campo esiste perche' la tabella nasca gia' pronta, e un file mancante
    // NON e' un errore — si resta senza immagine, come le altre liste).
    int lw = 0, lh = 0;
    uint16_t *da_liberare = nullptr;
    if (giochi[sel].cover)
        da_liberare = sd_load_scr(giochi[sel].cover, &lw, &lh);
    if (da_liberare) {
        int lx = (LCD_H_RES - lw) / 2, ly = 120;
        if (lx < 0) lx = 0;
        int cw = (lw < LCD_H_RES) ? lw : LCD_H_RES;
        int ch = (ly + lh < LCD_V_RES) ? lh : (LCD_V_RES - ly);
        for (int r = 0; r < ch; r++)
            memcpy(g_nfb + (size_t)(ly + r) * LCD_H_RES + lx,
                   da_liberare + (size_t)r * lw, (size_t)cw * 2);
        heap_caps_free(da_liberare);
    }

    // Lista con finestra scorrevole. ⚠️ Il clamp e' sul PRIMO elemento e non
    // sul "centro": con una finestra PARI il centro resta bloccato e l'ultima
    // voce non diventa mai selezionabile. E' il difetto gia' pagato in
    // spinner_menu.cpp trascrivendo la forma di chooser.cpp.
    const int y0 = 300, y_cmd = 545, line_h = 24, step_max = 39;   // 19/11: 24 testo + 15 vuoto (utente)
    const int NM_VISIBILI = (y_cmd - y0 - line_h) / step_max + 1;   // = 6 (19/11, passo 39)
    const int n_vis = (n_giochi < NM_VISIBILI) ? n_giochi : NM_VISIBILI;
    int primo = 0;
    if (n_giochi > n_vis) {
        primo = sel - n_vis / 2;
        if (primo < 0) primo = 0;
        if (primo > n_giochi - n_vis) primo = n_giochi - n_vis;
    }
    int step = step_max;
    if (n_vis > 1) {
        step = (y_cmd - y0 - line_h) / (n_vis - 1);
        if (step > step_max) step = step_max;
    }
    for (int k = 0; k < n_vis; k++) {
        const int i = primo + k;
        char line[64];
        const char *marca = (i == sel) ? ">" : " ";
        if (k == 0 && primo > 0)                        marca = "^";
        if (k == n_vis - 1 && primo + n_vis < n_giochi) marca = "v";
        // ⚠️ SOLO il titolo: niente PAL/NTSC accanto al nome (tolto su richiesta
        //    dell'utente, 21/09). La regione resta un dato del FIRMWARE — la
        //    dichiara `nes_giochi.h` e la usa `nes.cpp` per il ritmo dei quadri
        //    — ma non e' roba che serva a chi sta scegliendo cosa giocare.
        snprintf(line, sizeof(line), "%s %s", marca, giochi[i].titolo);
        nm_fb_text_center(y0 + k * step, line, (i == sel) ? 0xFFFF : 0x8C51, 3);
    }

    nm_fb_text_center(545, TR("SU/GIU scegli   FIRE gioca   START menu", "UP/DOWN select   FIRE play   START menu"), 0x8C51, 2);

    ble_icona_disegna(g_nfb, LCD_H_RES, LCD_V_RES);
    for (int k = 0; k < 3; k++)
        lcd.lcd_draw_bitmap(0, 0, LCD_H_RES, LCD_V_RES, g_nfb);
}

// ---------------------------------------------------------------- rotazione
// ⚠️ Nessun gioco di questa lista e' verticale, ma il pannello va RADDRIZZATO
//    all'ingresso: ci si puo' arrivare col monitor ancora girato uscendo da una
//    voce verticale di un'altra lista. Senza, questo layout si leggerebbe di
//    traverso. `nm_ruota` esce subito se il verso e' gia' quello, quindi
//    entrando dal menu di avvio non muove il motore e non costa niente.
static bool nm_start_era_giu = false;

static bool nm_annulla(void)
{
    const bool giu = (bt_get_buttons() & B_START) != 0;
    if (!giu) { nm_start_era_giu = false; return false; }
    return !nm_start_era_giu;
}

static void nm_ruota_dritto(void)
{
    if (schermo_orientamento() == SCHERMO_ORIZZONTALE) return;
    nm_start_era_giu = (bt_get_buttons() & B_START) != 0;
    lcd.clear_fb_black();
    for (int k = 0; k < 3; k++)
        nm_text_center(280, TR("RIMETTO IL DISPLAY ORIZZONTALE...",
                               "TURNING THE DISPLAY HORIZONTAL..."), 0xFFE0, 0x0000, 3);
    schermo_orienta(SCHERMO_ORIZZONTALE);
}

// ---------------------------------------------------------------- avvio
void nes_menu_start(void)
{
    bt_input_begin();                 // idempotente
    schermo_begin();                  // idempotente
    schermo_set_annulla(nm_annulla);
    nm_ruota_dritto();

    lcd.clear_fb_black();

    g_nfb = (uint16_t *)heap_caps_malloc((size_t)LCD_H_RES * LCD_V_RES * 2, MALLOC_CAP_SPIRAM);
    // ⭐ Sfondo PROPRIO di questa lista (`/sdcard/nes/menubg.scr`, la foto della
    //    sala Nintendo), non piu' quello condiviso del menu GIOCHI ARCADE.
    //    Lo genera `make_menu_bg.py`, scurito con gli stessi valori di prima.
    // ⚠️ Se il file manca NON e' un errore: il menu resta su fondo nero, come
    //    fanno le altre liste.
    if (g_nfb) g_nbg = sd_load_scr("/sdcard/nes/menubg.scr", &g_nbg_w, &g_nbg_h);

    const nes_gioco_t *giochi = nullptr;
    const int n_giochi = nm_lista_dalla_sd(&giochi);

    int sel = 0;
    if (g_nfb) {
        nm_draw_menu(sel, giochi, n_giochi);
    } else {
        for (int k = 0; k < 3; k++) {
            nm_text_center(120, TR("GIOCHI NES", "NES GAMES"), 0xFFE0, 0x0000, 5);
            nm_text_center(260, TR("FIRE = primo gioco", "FIRE = first game"), 0xFFFF, 0x0000, 3);
            nm_text_center(320, TR("(SU/GIU per gli altri)", "(UP/DOWN for the others)"), 0x8C51, 0x0000, 2);
            nm_text_center(440, TR("START = torna al menu boot", "START = back to boot menu"), 0x8C51, 0x0000, 2);
        }
    }

    uint8_t prev = bt_get_buttons();
    MenuRipeti nm_rip = { 0, 0 };
    for (;;) {
        uint8_t b = bt_get_buttons();
        uint8_t edge = b & ~prev;
        prev = b;
        // COIN tenuto 2 s = VOLUME: barra a schermo e giro saltato (menu_volume.h)
        if (menu_volume(false)) { vTaskDelay(pdMS_TO_TICKS(30)); continue; }
        // SU/GIU scorrono tenendo premuto; FIRE e START restano sul FRONTE
        // (un lancio non si deve ripetere).
        const uint8_t dirs = menu_ripeti(&nm_rip, b, edge, B_UP | B_DOWN);
        if (dirs & B_UP)   { sel = (sel - 1 + n_giochi) % n_giochi; if (g_nfb) nm_draw_menu(sel, giochi, n_giochi); }
        if (dirs & B_DOWN) { sel = (sel + 1) % n_giochi;            if (g_nfb) nm_draw_menu(sel, giochi, n_giochi); }
        if (edge & B_FIRE) {
            nm_free_buffers();            // la PSRAM serve all'emulatore
            rientro_arma(RIENTRO_NES);    // all'uscita si torna a QUESTA lista
            lcd.clear_fb_black();
            nes_start(&giochi[sel]);
            return;
        }
        if (edge & B_START) break;
        vTaskDelay(pdMS_TO_TICKS(30));
    }

    nm_free_buffers();
    menu_torna_al_boot();             // «ATTENDI...», pannello spento, riavvio (chooser.h)
}

// ============================================================================
// ble_icona.cpp — la spia BLUETOOTH in alto a destra (vedi ble_icona.h).
//
// COSA SI VEDE: una piastrella blu con angoli arrotondati e dentro, in bianco,
// la runa del Bluetooth. Bluetooth spento = non c'e' niente, nemmeno lo sfondo.
//
// ⛔ PERCHE' UNA PIASTRELLA E NON LA SOLA RUNA BLU. Sotto l'icona non c'e' quasi
// mai il nero: il menu di avvio ha il fondale fotografico del tema Magazine
// Madness, GIOCHI ARCADE / NEO GEO / LASER DISC / SHOOT'EM UP hanno una foto di
// sala giochi, CALIBRAZIONE ha il suo sfondo. Una runa blu su una foto qualunque
// puo' sparire del tutto — e una spia che a volte non si vede e' peggio di
// nessuna spia, perche' «non c'e'» e' proprio l'altro stato che deve
// comunicare. La piastrella garantisce il contrasto su qualunque sfondo, e
// resta comunque «l'icona blu» che e' stata chiesta.
//
// ⚠️ Il colore e' RGB565 NATIVO, senza scambio di byte: su questa console il
// pannello e' un DSI/DPI e vuole i valori nativi (il menu di avvio scrive 0xFFE0
// per l'oro e lo si vede oro). Sullo SPINNERINO, che ha un TFT su SPI, gli
// stessi valori andrebbero scambiati: se un giorno questo file finisse la',
// e' questa la riga da guardare per prima.
// ============================================================================
#include <Arduino.h>
#include "ble_icona.h"
#include "input_bt.h"          // ble_abilitato()
#include "ec11_mcp.h"          // pan_opzioni(): AUTOFIRE A/B/X
#include "fiera.h"             // fiera_spia(): MODALITA' FIERA
#include "font8x8.h"

// ------------------------------------------------------------- la geometria
// ⭐ Tutte le misure stanno QUI e in nessun altro posto: l'anteprima offline
// `_verify_gfx/mk_ble_icona_prev.py` le rilegge da questo file, quindi
// cambiandone una l'immagine di controllo cambia con lei e non serve ricordarsi
// di aggiornare due cose ([[feedback_verify_against_source_not_copy]]).
#define BI_LATO      48        // piastrella quadrata 48x48
#define BI_MARGINE   16        // distanza dal bordo ALTO e dal bordo DESTRO
#define BI_RAGGIO    10        // raggio degli angoli arrotondati
#define BI_RUNA_W    22        // la runa: 22 px di larghezza...
#define BI_RUNA_H    33        // ...e 33 di altezza (dispari: e' simmetrica
                               // attorno alla riga 16, dove le due diagonali
                               // si incrociano)

#define BI_BLU       0x041F    // #0082FC — il blu del logo Bluetooth
#define BI_BLU_SCURO 0x0190    // bordo: stacca la piastrella da uno sfondo chiaro
#define BI_BIANCO    0xFFFF    // la runa

// ------------------------------------------------------------------ la runa
// Un bit per pixel, bit 0 = colonna 0 (a sinistra). Sono i cinque tratti del
// logo — lo stelo verticale, le due spalle in alto e in basso, le due diagonali
// lunghe che si incrociano sullo stelo — rasterizzati a spessore 2 e resi
// SIMMETRICI specchiando la meta' alta: cosi' la punta di sopra e quella di
// sotto sono identiche, che a 33 px di altezza si nota.
static const uint32_t BI_RUNA[BI_RUNA_H] = {
    0x000C00, 0x001C00, 0x003C00, 0x007C00, 0x00FC00, 0x01EC00,
    0x03CC00, 0x078C00, 0x070C18, 0x070C38, 0x078C78, 0x03CCF0,
    0x01EDE0, 0x00FFC0, 0x007F80, 0x003F00,
    0x001E00,                                  // l'incrocio delle diagonali
    0x003F00, 0x007F80, 0x00FFC0, 0x01EDE0, 0x03CCF0, 0x078C78,
    0x070C38, 0x070C18, 0x078C00, 0x03CC00, 0x01EC00, 0x00FC00,
    0x007C00, 0x003C00, 0x001C00, 0x000C00,
};

// ------------------------------------------- le spie in alto a SINISTRA
// 25/10/2026, richiesta utente: «quando c'e' autofire attivo e la modalita'
// fiera o entrambi attivi visualizzi un piccolo logo in alto a sinistra del
// display come gia' fa il bluetooth». Stessa piastrella (alta BI_LATO, stesso
// margine, stessi angoli) con una scritta bianca font8x8 a scala 2:
//   AF    arancio  = almeno uno fra AUTOFIRE A / B / X acceso (MAPPA PULSANTI)
//   FIERA verde    = MODALITA' FIERA accesa
// Se sono accese tutte e due, FIERA sta subito a destra di AF.
// ⛔ SOLO nel MENU DI AVVIO (utente: «i loghi devono comparire solo nel menu
// boot»): le chiama `spie_sinistra_disegna()` dai 2 punti di chooser.cpp, NON
// `ble_icona_disegna()` (che gira in 16 schermate).
// ⭐ Nel menu IMPOSTAZIONI seguono l'interruttore all'istante: pan_opzioni()
// e fiera_spia() leggono il valore appena impostato, non quello dell'avvio.
#define SP_SCALA     2
#define SP_PASSO     8         // spazio fra due piastrelle
#define SP_AF        0xFC00    // arancio
#define SP_AF_SCURO  0x8200
#define SP_FI        0x0560    // verde
#define SP_FI_SCURO  0x0280

// Una piastrella alta BI_LATO e larga quanto serve alla scritta; torna la sua
// larghezza (0 se non c'e' stata). Colori RGB565 nativi come la runa.
static int sp_piastrella(uint16_t *fb, int w, int h, int x0, const char *s,
                         uint16_t fondo, uint16_t bordo_c)
{
    const int n = (int)strlen(s);
    const int tw = n * 8 * SP_SCALA, th = 8 * SP_SCALA;
    const int L = tw + 16;                 // 8 px d'aria per lato
    const int y0 = BI_MARGINE;
    if (x0 < 0 || x0 + L > w || y0 + BI_LATO > h) return 0;

    const int r = BI_RAGGIO, R2 = r * r;
    for (int y = 0; y < BI_LATO; y++) {
        uint16_t *riga = fb + (size_t)(y0 + y) * w + x0;
        for (int x = 0; x < L; x++) {
            const int dx = (x < r) ? (r - x) : ((x >= L - r) ? (x - (L - 1 - r)) : 0);
            const int dy = (y < r) ? (r - y) : ((y >= BI_LATO - r) ? (y - (BI_LATO - 1 - r)) : 0);
            const int d2 = dx * dx + dy * dy;
            if (d2 > R2) continue;
            const bool bordo = (x < 2 || y < 2 || x >= L - 2 || y >= BI_LATO - 2 ||
                                d2 > (r - 2) * (r - 2));
            riga[x] = bordo ? bordo_c : fondo;
        }
    }

    const int tx = x0 + (L - tw) / 2, ty = y0 + (BI_LATO - th) / 2;
    for (int ci = 0; ci < n; ci++) {
        const uint8_t *g = FONT8X8[(uint8_t)s[ci] - 0x20];
        for (int row = 0; row < 8; row++)
            for (int col = 0; col < 8; col++) {
                if (!(g[row] & (1 << col))) continue;
                for (int sy = 0; sy < SP_SCALA; sy++) {
                    uint16_t *p = fb + (size_t)(ty + row * SP_SCALA + sy) * w
                                     + tx + (ci * 8 + col) * SP_SCALA;
                    for (int sx = 0; sx < SP_SCALA; sx++) p[sx] = BI_BIANCO;
                }
            }
    }
    return L;
}

void spie_sinistra_disegna(uint16_t *fb, int w, int h)
{
    if (!fb) return;
    int x = BI_MARGINE;
    if (pan_opzioni() & (PAN_OPZ_AF_A | PAN_OPZ_AF_B | PAN_OPZ_AF_X)) {
        const int L = sp_piastrella(fb, w, h, x, "AF", SP_AF, SP_AF_SCURO);
        if (L) x += L + SP_PASSO;
    }
    if (fiera_spia())
        sp_piastrella(fb, w, h, x, "FIERA", SP_FI, SP_FI_SCURO);
}

void ble_icona_disegna(uint16_t *fb, int w, int h)
{
    if (!fb) return;
    if (!ble_abilitato()) return;          // spento: non si disegna NIENTE

    // ⚠️ Se il buffer fosse troppo piccolo per contenerla, meglio non
    // disegnarla che scrivere fuori: nessuna schermata di oggi ci casca (la
    // piu' stretta e' il canvas verticale, 600 px), ma un buffer piu' piccolo
    // non deve poter corrompere la memoria accanto.
    const int x0 = w - BI_MARGINE - BI_LATO;
    const int y0 = BI_MARGINE;
    if (x0 < 0 || y0 < 0 || x0 + BI_LATO > w || y0 + BI_LATO > h) return;

    // --- la piastrella con gli angoli arrotondati
    // Il centro di ogni angolo sta a BI_RAGGIO dai due lati; un pixel dentro il
    // quadrante d'angolo si accende solo se sta nel cerchio. Il confronto e' fra
    // QUADRATI, cosi' non serve la radice.
    const int r = BI_RAGGIO, R2 = r * r;
    for (int y = 0; y < BI_LATO; y++) {
        uint16_t *riga = fb + (size_t)(y0 + y) * w + x0;
        for (int x = 0; x < BI_LATO; x++) {
            // distanza dal centro dell'angolo piu' vicino (0 se non siamo in un angolo)
            const int dx = (x < r) ? (r - x) : ((x >= BI_LATO - r) ? (x - (BI_LATO - 1 - r)) : 0);
            const int dy = (y < r) ? (r - y) : ((y >= BI_LATO - r) ? (y - (BI_LATO - 1 - r)) : 0);
            const int d2 = dx * dx + dy * dy;
            if (d2 > R2) continue;                       // fuori dall'angolo: trasparente
            // i 2 px piu' esterni sono il bordo scuro (anche sugli angoli)
            const bool bordo = (x < 2 || y < 2 || x >= BI_LATO - 2 || y >= BI_LATO - 2 ||
                                d2 > (r - 2) * (r - 2));
            riga[x] = bordo ? BI_BLU_SCURO : BI_BLU;
        }
    }

    // --- la runa, centrata nella piastrella
    // (48-22)/2 = 13 in orizzontale, (48-33)/2 = 7 in verticale (7,5 arrotondato
    // per difetto: l'icona resta un pixel piu' in alto che in basso, e a 33 px
    // dispari non c'e' modo di fare altrimenti).
    const int rx = x0 + (BI_LATO - BI_RUNA_W) / 2;
    const int ry = y0 + (BI_LATO - BI_RUNA_H) / 2;
    for (int y = 0; y < BI_RUNA_H; y++) {
        const uint32_t bit = BI_RUNA[y];
        if (!bit) continue;
        uint16_t *riga = fb + (size_t)(ry + y) * w + rx;
        for (int x = 0; x < BI_RUNA_W; x++)
            if (bit & (1u << x)) riga[x] = BI_BIANCO;
    }
}

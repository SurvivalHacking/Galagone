#pragma once
// ============================================================================
// menu_ripeti.h — TENERE PREMUTO SU/GIU' FA SCORRERE LA LISTA.
//
// Tutte le liste di questa console leggevano solo il FRONTE del tasto
// (`edge = b & ~prev`): premi, si muove di UNA voce, e per la successiva devi
// rilasciare e ripremere. Con liste da 27 voci significa 27 pressioni.
// Richiesta dell'utente (2026-09-14): *«quando tengo premuto il joystick su o
// giu' la lista deve scorrere»*.
//
// ⭐ UNA SOLA copia, condivisa dalle quattro liste (ARCADE, SHOOT'EM UP
// VERTICALI, NEO GEO, GIOCHI SPINNER). Quattro copie della stessa manciata di
// righe divergerebbero alla prima modifica — e' la trappola gia' pagata in
// questo progetto coi file doppi ([[feedback_full33_compiled_file_check]]) e coi
// `.py` in due cartelle ([[feedback_python_converters]]).
//
// COME SI USA, dentro il ciclo di un menu:
//     static MenuRipeti rip;                       // uno per lista
//     uint8_t b = bt_get_buttons();
//     uint8_t edge = b & ~prev;  prev = b;
//     const uint8_t dirs = menu_ripeti(&rip, b, edge, B_UP | B_DOWN);
//     if (dirs & B_UP)   { ... }
//     if (dirs & B_DOWN) { ... }
// cioe' al posto di `edge & B_UP` si guarda `dirs & B_UP`. Il resto del menu
// (FIRE, START) continua a usare il FRONTE, che li' e' giusto: un lancio non
// si deve ripetere.
// ============================================================================
#include <stdint.h>
#include "esp_timer.h"

// ⭐⭐ LE DUE MANOPOLE. Sono qui e in nessun altro posto.
//   PRIMA = quanto si tiene premuto prima che parta lo scorrimento. Troppo
//           corto e un tocco singolo diventa due voci; troppo lungo e sembra
//           che non funzioni. 400 ms e' il valore classico dei menu.
//   POI   = ogni quanto avanza mentre si tiene. A 110 ms sono ~9 voci al
//           secondo: una lista da 27 si percorre in tre secondi.
// ⚠️ Il ciclo dei menu dorme 30 ms, quindi la ripetizione vera e' arrotondata
// al multiplo di 30 piu' vicino (120 ms). E' voluto: non serve piu' fine di
// cosi', e un ciclo piu' stretto costerebbe CPU a un menu che non ne ha bisogno.
#define MENU_RIP_PRIMA_US  400000
#define MENU_RIP_POI_US    110000

struct MenuRipeti {
    uint8_t dir;          // la direzione attualmente tenuta (0 = nessuna)
    int64_t prossima;     // istante in cui scatta la ripetizione successiva
};

// Restituisce i bit direzionali da APPLICARE in questo giro: il fronte appena
// premuto, piu' le ripetizioni mentre il tasto resta giu'.
static inline uint8_t menu_ripeti(MenuRipeti *r, uint8_t b, uint8_t edge, uint8_t mask)
{
    const uint8_t tenuti = b & mask;
    const uint8_t fronte = edge & mask;
    const int64_t ora    = esp_timer_get_time();

    // Appena premuto: si muove SUBITO di una voce, e si arma il ritardo lungo.
    if (fronte) {
        r->dir = fronte;
        r->prossima = ora + MENU_RIP_PRIMA_US;
        return fronte;
    }
    // Tenuto premuto: si ripete a intervalli.
    // ⚠️ `tenuti == r->dir` e non `tenuti & r->dir`: se l'utente preme ANCHE
    // l'altra direzione, la ripetizione si ferma invece di impazzire. Su un
    // joystick a leva le due non dovrebbero mai essere premute insieme, ma un
    // pad digitale storto lo fa, e una lista che scorre da sola non si ferma.
    if (tenuti && tenuti == r->dir) {
        if (ora >= r->prossima) {
            r->prossima = ora + MENU_RIP_POI_US;
            return r->dir;
        }
        return 0;
    }
    // Rilasciato (o cambiata direzione): si riparte da capo al prossimo fronte.
    if (!tenuti) r->dir = 0;
    return 0;
}

// ============================================================================
// rientro.h — «uscendo da un gioco si torna alla SUA lista, non al menu di avvio»
//
// Uscire da un gioco col long press di START e' un `esp_restart()`: il firmware
// riparte da `setup()`. Senza un segno, riparte dal menu di avvio e per
// rigiocare bisogna rifare tutto il percorso. Questo modulo lascia il segno.
//
// ⭐ E' la generalizzazione di cio' che il menu SHOOT'EM UP VERTICALI faceva
// gia' da solo (`shmup_rientro_richiesto`), esteso a PC ENGINE, GIOCHI ARCADE e
// NEO GEO. Il menu verticale **tiene il suo**: funziona, ha in piu' la logica
// del pannello girato, e non si tocca cio' che gira
// ([[feedback_porta_non_riprogettare]]). I due meccanismi usano variabili
// distinte e non possono darsi fastidio: se ne arma sempre e solo uno.
//
// ⚠️ Il segno sta in `RTC_NOINIT_ATTR`: sopravvive al riavvio software ma NON
// all'accensione, dove contiene spazzatura. Per questo c'e' una FIRMA, piu' il
// controllo sul motivo del reset — a freddo si torna al menu di avvio, com'e'
// giusto. E si CONSUMA leggendolo: vale una volta sola.
// ============================================================================
#pragma once

enum {
    RIENTRO_NESSUNO = 0,
    RIENTRO_PCE,        // lista dei giochi PC Engine
    RIENTRO_ARCADE,     // sottomenu GIOCHI ARCADE
    RIENTRO_NEOGEO,     // sottomenu NEO GEO
    RIENTRO_SPINNER,    // sottomenu GIOCHI SPINNER (2026-08-22)
    RIENTRO_NES,        // sottomenu GIOCHI NES (2026-09-21)
    RIENTRO_LASERDISC,  // sottomenu LASER DISC (2026-09-21)
    // ⭐ Non una lista ma il PROSSIMO GIOCO A CASO della MODALITA' FIERA
    // (fiera.h, 17/10/2026): lo armano i menu dopo 30 s fermi e il cronometro
    // del gioco dopo 2 minuti. Uscendo a mano (START 3 s) non e' armato.
    RIENTRO_FIERA,
    // ⭐ Sentinella: il controllo di validita' in rientro.cpp si ferma QUI e non
    // su un nome preciso. Prima era `ri_quale <= RIENTRO_NEOGEO`, cioe' una
    // costante dell'ultimo caso aggiunto: aggiungendone un altro senza toccarla
    // il segno sarebbe stato scartato in silenzio e il rientro semplicemente
    // non avrebbe funzionato, senza nessun errore ([[feedback_costante_del_primo_caso]]).
    RIENTRO__ULTIMO,
};

// Da chiamare PRIMA di lanciare un gioco: dice a quale lista tornare all'uscita.
void rientro_arma(int quale);

// Da chiamare UNA VOLTA in setup(): torna RIENTRO_* e consuma il segno.
int  rientro_richiesto(void);

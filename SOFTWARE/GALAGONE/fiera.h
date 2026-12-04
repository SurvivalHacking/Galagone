#pragma once
// ============================================================================
// fiera.h — MODALITA' FIERA (menu IMPOSTAZIONI, 17/10/2026, richiesta utente).
//
// *«quando e' attiva dopo 30 secondi parte giochi random solo nei menu GIOCHI
// ARCADE e SHOOT EM UP»*. Scelte dell'utente:
//   · 30 s senza toccare niente nel MENU DI AVVIO o nelle liste GIOCHI ARCADE
//     e SHOOT'EM UP -> parte un gioco a caso, pescato da quelle DUE liste;
//   · ogni gioco resta 2 MINUTI (la sua demo), poi ne parte un altro;
//   · se qualcuno gioca il gioco RESTA, e il giro riprende dopo 30 s senza
//     toccare niente (mai prima dei 2 minuti dall'avvio);
//   · il display motorizzato gira quando il verso cambia.
//
// ⭐ COME FUNZIONA: ogni passaggio e' un `esp_restart()` con il segno
// `RIENTRO_FIERA` (rientro.h), esattamente come l'uscita da un gioco. Cosi'
// ogni gioco parte da un heap PULITO, come quando lo si lancia dal suo menu
// dopo un rientro, e non c'e' nessun gioco da «fermare»: il riavvio e' l'unica
// uscita che questa console conosce.
// ⭐ START tenuto 3 s esce dal gioco come sempre: si torna al menu di avvio e,
// se non si tocca niente per 30 s, la fiera riparte. Per fermarla davvero si
// spegne da IMPOSTAZIONI (li' il tempo non conta).
//
// ⛔⛔⛔ ZERO GLOBALI ([[feedback_pce_lento_globali_soglia_vram]]): il cronometro
// dei menu e' una variabile LOCALE del menu (passata per puntatore); quello in
// gioco e l'ultimo gioco estratto stanno in RTC_NOINIT, come i segni di
// rientro. ⛔ Niente esp_timer: si tirava dietro +16 byte di globali (fiera.cpp).
// ============================================================================
#include <stdint.h>

#define FIERA_ATTESA_MS  30000UL    // menu fermo per 30 s -> parte la fiera
#define FIERA_DEMO_MS   120000UL    // un gioco nessuno lo tocca: 2 minuti e cambia
#define FIERA_PAUSA_MS   30000UL    // qualcuno ha giocato: 30 s fermo e cambia
#define FIERA_VOL_PCT       40      // volume della demo (scala della barra 0..100; 20/10 utente: 40%)

// La scelta dell'utente, in NVS ("cabinatone"/"fiera"). Spenta di fabbrica.
bool fiera_attiva(void);
void fiera_imposta(bool on);        // salva subito
// Come fiera_attiva() ma per la SPIA in alto a sinistra (ble_icona.cpp), che si
// chiede a ogni ridisegno: la NVS la apre solo la prima volta dopo l'avvio,
// poi risponde da RTC_NOINIT (zero globali). fiera_imposta() la tiene allineata.
bool fiera_spia(void);

// --- nei tre MENU (avvio, GIOCHI ARCADE, SHOOT'EM UP) ------------------------
// Prima del ciclo:   uint32_t fiera_t = fiera_menu_inizio();
// A ogni giro:       fiera_menu_attesa(&fiera_t);
// `fiera_menu_inizio()` torna 0 se la fiera e' spenta, e allora l'attesa non fa
// niente. Dopo FIERA_ATTESA_MS senza nessun tasto la funzione NON torna:
// arma RIENTRO_FIERA e riavvia.
uint32_t fiera_menu_inizio(void);
void     fiera_menu_attesa(uint32_t *t_ultimo);

// --- in setup(), sul segno RIENTRO_FIERA -------------------------------------
// Pesca un gioco a caso (mai lo stesso due volte di fila) seguendo il GIRO:
// 3 orizzontali, poi 1 verticale (SHOOT'EM UP o arcade verticale), e da capo.
// Gira il display se serve e lo lancia. Torna false se la fiera e' stata spenta: si va al menu.
bool fiera_lancia(void);

// --- dai menu, subito PRIMA di `start()` di un gioco della fiera ---------------
// Fa partire il cronometro del gioco: 2 minuti, o 30 s dall'ultimo tasto.
// ⭐ E abbassa il volume a FIERA_VOL_PCT (richiesta utente 20/10/2026: «nella
// MODALITA' FIERA imposta il volume fisso al 10% se qualcuno preme un pulsante
// per giocare a quel gioco il volume torna all'impostazione memorizzata»).
void fiera_in_gioco(void);

// --- da audio_pce_begin() -----------------------------------------------------
// true = gioco della fiera che nessuno ha ancora toccato: il DAC va a
// FIERA_VOL_PCT invece del volume salvato. Il primo tasto (fiera_sorveglia)
// lo spegne e rimette il volume dell'utente. La NVS non si tocca mai.
bool fiera_volume_basso(void);

// --- da input_bt.cpp ----------------------------------------------------------
// `fiera_azzera()`: in `bt_input_begin()`, una volta per avvio, PRIMA di creare
// bt_task — spegne il cronometro rimasto in RTC dall'avvio precedente.
// `fiera_sorveglia()`: a ogni giro di bt_task (2 ms). Scaduto il tempo NON
// torna: arma RIENTRO_FIERA e riavvia.
void fiera_azzera(void);
void fiera_sorveglia(void);

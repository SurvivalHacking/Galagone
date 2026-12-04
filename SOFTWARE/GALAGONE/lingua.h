#pragma once
// ============================================================================
// lingua.h — LINGUA dei menu, ITALIANO o INGLESE (menu IMPOSTAZIONI, prima
// voce, 23/10/2026, richiesta utente: «aggiungi la possibilita di cambiare
// lingua ITALIANO e INGLESE», tutti i menu del firmware).
//
// ⭐ Ogni scritta a schermo dei menu passa da `TR("italiano", "english")`: le
// due frasi stanno UNA ACCANTO ALL'ALTRA nel punto in cui si disegnano, cosi'
// chi cambia una scritta vede subito anche l'altra.
// ⚠️ Le misure (caratteri massimi per riga) valgono per TUTTE E DUE le lingue:
// la frase inglese non deve essere piu' lunga del limite scritto accanto.
// ⚠️ Le copertine e i titoli del carosello sono immagini `.mgi` sulla SD:
// restano come sono. I nomi dei giochi non si traducono.
//
// ⛔⛔⛔ ZERO GLOBALI ([[feedback_pce_lento_globali_soglia_vram]]): la scelta sta
// in NVS ("cabinatone"/"lingua") e a ogni avvio `lingua_begin()` la copia in
// una variabile RTC_NOINIT, come i segni di rientro e la MODALITA' FIERA
// (.rtc_noinit e' fuori da dram0/dram1). Leggerla dalla NVS a ogni scritta
// costerebbe un'apertura della NVS per frase.
// ============================================================================
#include <stdint.h>

#define LINGUA_IT 0
#define LINGUA_EN 1

void lingua_begin(void);            // a ogni avvio, PRIMA di qualunque menu
int  lingua_leggi(void);            // LINGUA_IT / LINGUA_EN
void lingua_imposta(int v);         // salva in NVS e vale subito
bool lingua_inglese(void);

#define TR(it, en) (lingua_inglese() ? (en) : (it))

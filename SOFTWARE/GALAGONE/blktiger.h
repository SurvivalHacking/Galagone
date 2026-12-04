#pragma once
// ============================================================================
// Black Tiger (Capcom 1987) — FASE 2: MISURA PRESTAZIONI.
//
// Non e' ancora il gioco: fa girare l'hardware vero (2x Z80 + mappa memoria +
// video) e mostra a schermo QUANTO COSTA ogni pezzo, per decidere con dati
// misurati se il gioco sta nei 16.7ms di frame sul P4.
// Non emula ancora l'audio (2x YM2203): quello e' l'ultimo costo da sommare.
//
// FIRE o START = torna al menu boot (esp_restart).
// ============================================================================
void blktiger_start(void);

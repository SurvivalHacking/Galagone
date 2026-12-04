#pragma once
// Voce 5 del menu boot: "GIOCHI ARCADE" — contenitore dei giochi arcade.
// STUB (2026-07-19): per ora mostra solo una schermata "IN ARRIVO"; qui andra'
// la griglia di selezione dei giochi. Non ritorna: FIRE/START fa esp_restart(),
// che riporta al menu boot (lo splash viene saltato, e' un reset software).
void arcade_menu_start(void);

// MODALITA' FIERA (fiera.cpp): quanti giochi ha la lista, e lancia il gioco
// `i` girando il display se e' verticale. Non arma nessun rientro.
int  arcade_fiera_quanti(void);
bool arcade_fiera_verticale(int i);     // vuole il display girato?
void arcade_fiera_lancia(int i);

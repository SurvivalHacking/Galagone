#pragma once
// Voce 2 del menu boot: "NEO GEO" — contenitore dei giochi NEO GEO.
// Mostra il logo del gioco selezionato (/sdcard/neogeo/<gioco>.scr) e la lista
// con cursore; FIRE lancia il gioco (che crea il suo task e ritorna), START
// torna al menu boot via esp_restart (reset software: il chooser salta lo splash).
void neogeo_menu_start(void);

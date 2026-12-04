#pragma once
// Voce 6 del menu di avvio: "CALIBRAZIONE DISPLAY".
// Comanda il pannello motorizzato (schermo.cpp): azzeramento sul finecorsa,
// spostamenti fini, misura dei passi che valgono 90 gradi, prove e salvataggio.
// Esce con esp_restart(), come gli altri sottomenu: si torna al menu di avvio.
void calib_menu_start(void);

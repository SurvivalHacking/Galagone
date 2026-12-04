#pragma once
// ============================================================================
// spinner_menu.h — SETTIMA voce del menu di avvio: «GIOCHI SPINNER».
//
// I giochi a MANOPOLA. Per ora ne contiene uno solo, ARKANOID (Taito 1986, set
// bootleg «arkangc»), che e' a schermo VERTICALE: il menu gira il pannello
// prima di lanciarlo e lo rimette dritto rientrando, esattamente come fa
// GIOCHI ARCADE con MotoRace e gli altri verticali.
//
// Non ritorna: FIRE lancia il gioco (che crea il suo task), START fa
// esp_restart() e riporta al menu di avvio.
// ============================================================================
void spinner_menu_start(void);

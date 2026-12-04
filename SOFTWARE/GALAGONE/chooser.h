#pragma once
// Menu di scelta all'avvio (dopo lo splash): 6 voci affiancate.
//   0 = PC Engine (emulatore)      1 = NEO GEO (sottomenu)
//   2 = LASER DISC (sottomenu)     3 = GIOCHI ARCADE (sottomenu)
//   4 = SHOOT'EM UP VERTICALI (sottomenu)
//   5 = CALIBRAZIONE DISPLAY (utilita': pannello motorizzato, calib_menu.cpp)
// Comandi: SINISTRA/DESTRA per spostarsi (wrap), FIRE per confermare.
int boot_chooser_run(void);

// SUONO AVVIO (menu IMPOSTAZIONI, 14/11/2026): la musica dello splash
// all'accensione si' o no. Salvato in NVS («avvio»/«suono»), di fabbrica ACCESO.
// Vale dalla prossima ACCENSIONE: lo splash c'e' solo a freddo.
bool splash_suono_attivo(void);
void splash_suono_imposta(bool acceso);

// Uscita da un menu verso il MENU BOOT (14/11/2026): scrive «ATTENDI...»,
// spegne il pannello (niente schermo ciano durante il riavvio) e riavvia.
// Non ritorna. Da usare al posto di clear_fb_black + vTaskDelay + esp_restart.
void menu_torna_al_boot(void);

// ============================================================================
// supercobra.h — SUPER COBRA (Konami, 1981) per il sottomenu GIOCHI ARCADE.
//
// ⭐ Gioco a schermo VERTICALE (MAME: ROT90), quindi il pannello va GIRATO: ci
// pensa arcade_menu.cpp con `verticale = true`, come per FROGGER — che e' lo
// stesso hardware e la stessa identica geometria.
//
// Trascrizione del porting che gira su SPINNERINO PLUS
// (`BACKUP SPINNERINO PLUS\SPINNERINO\machines\supercobra\` piu' la sua classe
// base `machines\scramble\`), a sua volta da galagino
// ([[feedback_porta_non_riprogettare]]).
//
// ⛔⛔ I DATI STANNO SULLA microSD, in `/sdcard/scobra/`: cinque file, 52 KB,
// prodotti da `romconv_supercobra.py` a partire da `ROMS/scobra.zip`. E' la
// richiesta dell'utente. Dalla SD arriva anche il logo del menu
// (`/sdcard/arcade/scobra.scr`), che pero' lo legge arcade_menu.cpp e non
// questo modulo. `supercobra_start()` crea il suo task e ritorna, come gli altri.
//
// ⭐⭐ E' il SECONDO gioco su hardware GALAXIAN di questa console dopo FROGGER,
// e non e' un caso che sia costato poco: geometria, ritaglio della finestra
// visibile e catena sonora Konami erano gia' state pagate li'. Restano
// `galaxian` e `mooncresta`.
// ============================================================================
#ifndef SUPERCOBRA_H
#define SUPERCOBRA_H

void supercobra_start(void);

#endif // SUPERCOBRA_H

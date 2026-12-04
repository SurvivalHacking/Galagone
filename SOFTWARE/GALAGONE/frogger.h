// ============================================================================
// frogger.h — FROGGER (Konami, 1981) per il sottomenu GIOCHI ARCADE.
//
// ⭐ Gioco a schermo VERTICALE (MAME: ROT90), quindi il pannello va GIRATO: ci
// pensa arcade_menu.cpp con `verticale = true`, come per MotoRace, Pac-Man,
// Bomb Jack, Commando, Burnin' Rubber e Nibbler.
//
// Trascrizione del porting che gira su SPINNERINO PLUS
// (`BACKUP SPINNERINO PLUS\SPINNERINO\machines\frogger\`), a sua volta da
// Files_FULL33 e dal galagino originale ([[feedback_porta_non_riprogettare]]).
//
// ⭐ ROM delle due CPU, caratteri, sprite e tavolozza stanno in **FLASH**: il
// gioco non tocca la microSD. Dalla SD arriva **solo il logo del menu**
// (`/sdcard/arcade/frogger.scr`), che legge arcade_menu.cpp — non questo
// modulo. `frogger_start()` crea il suo task e ritorna, come gli altri.
//
// ⭐⭐ E' il PRIMO gioco su hardware GALAXIAN di questa console: quello che si
// impara qui (geometria, ritaglio della finestra visibile, catena sonora
// Konami) vale anche per galaxian, mooncresta, scramble e supercobra, che sono
// gli altri quattro rimasti da portare da SPINNERINO.
// ============================================================================
#ifndef FROGGER_H
#define FROGGER_H

void frogger_start(void);

#endif // FROGGER_H

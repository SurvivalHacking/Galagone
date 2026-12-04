// ============================================================================
// nibbler.h — NIBBLER (Rock-Ola, 1982) per il sottomenu GIOCHI ARCADE.
//
// ⭐ Gioco a schermo VERTICALE (MAME: ROT90), quindi il pannello va GIRATO: ci
// pensa arcade_menu.cpp con `verticale = true`, come per MotoRace, Pac-Man,
// Bomb Jack, Commando e Burnin' Rubber.
//
// Trascrizione del porting che gira su SPINNERINO PLUS
// (`BACKUP SPINNERINO PLUS\SPINNERINO\machines\nibbler\`), a sua volta venuto
// da Files_FULL33 e da GALAGONE P4 ([[feedback_porta_non_riprogettare]]).
//
// ⭐ ROM, grafica, tavolozza e campione del "crunch" stanno in **FLASH**: il
// gioco non tocca la microSD. Dalla SD arriva **solo il logo del menu**
// (`/sdcard/arcade/nibbler.scr`), che lo legge arcade_menu.cpp — non questo
// modulo. `nibbler_start()` crea il suo task e ritorna, come gli altri.
// ============================================================================
#ifndef NIBBLER_H
#define NIBBLER_H

void nibbler_start(void);

#endif // NIBBLER_H

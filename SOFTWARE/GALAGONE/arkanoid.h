// ============================================================================
// arkanoid.h — ARKANOID (Taito 1986, set bootleg «arkangc») per il sottomenu
//              «GIOCHI SPINNER».
//
// ⭐ Gioco a schermo VERTICALE (MAME: ROT90), quindi il pannello va GIRATO: ci
// pensa spinner_menu.cpp con `verticale = true`, come fanno gia' MotoRace,
// Pac-Man, Bomb Jack, Commando, Burnin' Rubber, Nibbler e Frogger dentro
// GIOCHI ARCADE.
//
// Trascrizione del porting che gira su SPINNERINO PLUS
// (`BACKUP SPINNERINO PLUS\SPINNERINO\machines\arkanoid\`)
// ([[feedback_porta_non_riprogettare]]). I dati sono gli STESSI: il converter
// `romconv_arkanoid.py --verifica` li riproduce da `ROMS/arkangc.zip` e li
// confronta con quel porting **valore per valore, 3 su 3 identici**.
//
// ⭐ ROM del Z80, caratteri e tavolozza stanno in **FLASH**: il gioco non tocca
// la microSD. Dalla SD arriva **solo il logo del menu**
// (`/sdcard/arcade/arkanoid.scr`), che legge spinner_menu.cpp — non questo
// modulo. `arkanoid_start()` crea il suo task e ritorna, come gli altri.
//
// ⭐ IL PADDLE ha DUE sorgenti che si sommano nella stessa funzione,
// `ark_paddle_aggiorna()`: il GAMEPAD (sinistra/destra) e — dal 2026-08-26 —
// l'ENCODER EC11, montato su PB0/PB1 di un MCP23017 sul bus I2C (ec11_mcp.cpp).
// Il punto di innesto era stato marcato apposta il 2026-08-22 ed e' bastato
// quello: nessun'altra funzione di questo modulo e' cambiata.
// ============================================================================
#ifndef ARKANOID_H
#define ARKANOID_H

void arkanoid_start(void);

#endif // ARKANOID_H

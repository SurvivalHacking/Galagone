// ============================================================================
// fantasy.h — FANTASY (SNK / Rock-Ola, 1981) per il sottomenu GIOCHI ARCADE.
//
// Gioco VERTICALE (MAME ROT90): il pannello si gira da solo prima di
// lanciarlo, `verticale = true`. ROM, grafica e voce sulla microSD in
// `/sdcard/fantasy/` (romconv_fantasy.py), logo in `/sdcard/arcade/fantasy.scr`.
//
// `fantasy_start()` crea il suo task e ritorna, come tutti gli altri moduli.
// ============================================================================
#ifndef FANTASY_H
#define FANTASY_H

void fantasy_start(void);

#endif // FANTASY_H

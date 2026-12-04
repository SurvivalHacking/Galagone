// ============================================================================
// bombjack.h — BOMB JACK (Tehkan 1984) per il sottomenu GIOCHI ARCADE.
//
// ⭐ E' un gioco a schermo VERTICALE (MAME: ROT90), quindi il pannello va
// GIRATO: ci pensa arcade_menu.cpp, come per MotoRace e Pac-Man.
//
// Trascrizione del porting che gira su SPINNERINO PLUS. ROM in FLASH (header
// sotto machines/bombjack/): non serve niente sulla SD, logo compreso.
// `bombjack_start()` crea il suo task e ritorna, come tutti gli altri moduli.
// ============================================================================
#ifndef BOMBJACK_H
#define BOMBJACK_H

void bombjack_start(void);

#endif // BOMBJACK_H

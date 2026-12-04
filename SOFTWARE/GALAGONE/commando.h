// ============================================================================
// commando.h — COMMANDO (Capcom 1985) per il sottomenu GIOCHI ARCADE.
//
// ⭐ E' un gioco a schermo VERTICALE (MAME: ROT270), quindi il pannello va
// GIRATO: ci pensa arcade_menu.cpp, come per MotoRace, Pac-Man e Bomb Jack.
//
// Trascrizione del porting che gira su SPINNERINO PLUS
// (`BACKUP SPINNERINO PLUS\SPINNERINO\machines\commando\`). ROM, grafica,
// tavolozza e logo del menu stanno in FLASH (header sotto machines/commando/):
// non serve NIENTE sulla microSD.
// `commando_start()` crea il suo task e ritorna, come tutti gli altri moduli.
// ============================================================================
#ifndef COMMANDO_H
#define COMMANDO_H

void commando_start(void);

#endif // COMMANDO_H

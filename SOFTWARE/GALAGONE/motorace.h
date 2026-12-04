// ============================================================================
// motorace.h — MOTORACE USA (Irem 1983) per il sottomenu GIOCHI ARCADE.
//
// ⭐ E' un gioco a schermo VERTICALE (MAME: ROT270), quindi il pannello va
// GIRATO: ci pensa arcade_menu.cpp prima di chiamare `motorace_start()`, e al
// ritorno dal gioco il monitor viene rimesso dritto dal menu di avvio.
// E' l'unica voce di GIOCHI ARCADE che gira il monitor.
//
// Trascrizione del porting che gira su SPINNERINO PLUS. ROM in FLASH (header
// PROGMEM sotto machines/motorace/): non serve niente sulla SD, logo compreso.
// `motorace_start()` crea il suo task e ritorna, come tutti gli altri moduli.
// ============================================================================
#ifndef MOTORACE_H
#define MOTORACE_H

void motorace_start(void);

#endif // MOTORACE_H

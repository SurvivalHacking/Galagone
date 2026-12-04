// ============================================================================
// spaceinvaders.h — SPACE INVADERS (Midway 1978) per il sottomenu
// SHOOT'EM UP VERTICALI.
//
// Trascrizione del porting che gira su SPINNERINO PLUS. ROM in FLASH (header
// PROGMEM sotto machines/spaceinvaders/), **logo del menu compreso**: come
// GALAGA, non legge NIENTE dalla microSD.
// `spaceinvaders_start()` crea il suo task e ritorna, come tutti gli altri.
// ============================================================================
#ifndef SPACEINVADERS_H
#define SPACEINVADERS_H

void spaceinvaders_start(void);

#endif // SPACEINVADERS_H

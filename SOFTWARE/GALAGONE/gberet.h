// ============================================================================
// gberet.h — GREEN BERET (Konami, 1985) per il sottomenu GIOCHI ARCADE.
//
// Gioco ORIZZONTALE (MAME ROT0): monitor dritto, `verticale = false`.
// ROM e grafica sulla microSD in `/sdcard/gberet/` (romconv_gberet.py), logo in
// `/sdcard/arcade/gberet.scr`.
//
// `gberet_start()` crea il suo task e ritorna, come tutti gli altri moduli.
// ============================================================================
#ifndef GBERET_H
#define GBERET_H

void gberet_start(void);

#endif // GBERET_H

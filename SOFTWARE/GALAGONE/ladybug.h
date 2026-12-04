// ============================================================================
// ladybug.h — LADY BUG (Universal, 1981) per il sottomenu GIOCHI ARCADE.
//
// Gioco VERTICALE (MAME ROT270): il pannello si gira da solo prima di
// lanciarlo, `verticale = true`. ROM e grafica sulla microSD in
// `/sdcard/ladybug/` (romconv_ladybug.py), logo in `/sdcard/arcade/ladybug.scr`.
//
// `ladybug_start()` crea il suo task e ritorna, come tutti gli altri moduli.
// ============================================================================
#ifndef LADYBUG_H
#define LADYBUG_H

void ladybug_start(void);

#endif // LADYBUG_H

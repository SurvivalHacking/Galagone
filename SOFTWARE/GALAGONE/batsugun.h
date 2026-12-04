// ============================================================================
// batsugun.h — BATSUGUN (Toaplan 1993) per il sottomenu GIOCHI ARCADE.
//
// Come tutti gli altri moduli: `batsugun_start()` crea il suo task e ritorna
// subito, cosi' arcade_menu.cpp puo' uscire e lasciare finire `setup()`.
// ROM da SD in /batsugun/ (romconv_batsugun.py).
// ============================================================================
#ifndef BATSUGUN_H
#define BATSUGUN_H

void batsugun_start(void);

#endif // BATSUGUN_H

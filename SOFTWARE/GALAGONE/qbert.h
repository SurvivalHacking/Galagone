// ============================================================================
// qbert.h — Q*BERT (Gottlieb, 1982) per il sottomenu GIOCHI ARCADE.
//
// Gioco VERTICALE (MAME ROT270): il pannello si gira da solo prima di
// lanciarlo, `verticale = true`. ROM e grafica sulla microSD in
// `/sdcard/qbert/` (romconv_qbert.py), logo in `/sdcard/arcade/qbert.scr`.
//
// `qbert_start()` crea il suo task e ritorna, come tutti gli altri moduli.
// ============================================================================
#ifndef QBERT_H
#define QBERT_H

void qbert_start(void);

#endif // QBERT_H

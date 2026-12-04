// ============================================================================
// dkong.h — DONKEY KONG (Nintendo, 1981) per il sottomenu GIOCHI ARCADE.
//
// ⭐ Gioco a schermo VERTICALE, quindi il pannello va GIRATO: ci pensa
// arcade_menu.cpp con `verticale = true`, come per MotoRace, Pac-Man, Bomb
// Jack, Commando, Burnin' Rubber, Nibbler e Frogger.
//
// Trascrizione del porting che gira su SPINNERINO PLUS
// (`BACKUP SPINNERINO PLUS\SPINNERINO\machines\dkong\`), a sua volta dal
// galagino originale ([[feedback_porta_non_riprogettare]]).
//
// ⛔⛔ ROM, grafica, tavolozze e campioni stanno sulla **microSD**, in
// `/sdcard/dkong/` — 121 KB in 14 file, generati da `romconv_dkong.py`. E' una
// richiesta esplicita dell'utente; gli altri giochi galagino di questa console
// (Frogger, Nibbler, Pac-Man, Bomb Jack) tengono invece tutto in flash.
// Dalla SD arriva anche il logo del menu (`/sdcard/arcade/dkong.scr`), che pero'
// legge arcade_menu.cpp e non questo modulo.
//
// ⭐⭐ E' il primo gioco di questa console con la coppia **Z80 + MB8884**
// (un 8048 che fa da generatore sonoro **e** da lettore di campioni). Il core
// MCS-48 c'era gia' — lo usano GYRUSS (i8039 dei drum) e SHINOBI (N7751 della
// voce) — e si prende dal bus condiviso `i8048_bus.h`, non si ricopia
// ([[feedback_bus_condiviso_un_solo_proprietario]] applicato al codice: un
// core, un proprietario delle callback globali).
//
// `dkong_start()` crea il suo task e ritorna, come tutti gli altri moduli.
// ============================================================================
#ifndef DKONG_H
#define DKONG_H

void dkong_start(void);

#endif // DKONG_H

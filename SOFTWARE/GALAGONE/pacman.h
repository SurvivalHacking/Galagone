// ============================================================================
// pacman.h — PAC-MAN (Namco 1980) e MS. PAC-MAN (Midway 1981) sul CABINATONE.
//
// ⭐ UN SOLO MODULO, DUE GIOCHI: Ms. Pac-Man gira sulla stessa scheda Pac-Man
// con una ROM di estensione e il famoso «decode switching». Nel porting da cui
// viene la trascrizione e' una classe derivata; qui, dove i giochi sono moduli
// autonomi, e' lo stesso file con due punti d'ingresso e due bus.
//
// Sono giochi a schermo VERTICALE (MAME: ROT90, 224x288 — la stessa risoluzione
// di Galaga, Time Pilot, 1942 e Xevious che gia' girano). Il pannello va
// GIRATO: ci pensa arcade_menu.cpp, come per MotoRace.
//
// ROM in FLASH (header PROGMEM sotto machines/pacman/ e machines/mspacman/):
// non serve niente sulla SD, logo compreso.
// Ognuna delle due funzioni crea il suo task e ritorna, come tutti gli altri
// moduli.
// ============================================================================
#ifndef PACMAN_H
#define PACMAN_H

void pacman_start(void);
void mspacman_start(void);

#endif // PACMAN_H

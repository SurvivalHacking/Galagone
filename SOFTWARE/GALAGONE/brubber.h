// ============================================================================
// brubber.h — BURNIN' RUBBER (Data East, 1982) per il sottomenu GIOCHI ARCADE.
//
// ⭐ E' un gioco a schermo VERTICALE (MAME: ROT270), quindi il pannello va
// GIRATO: ci pensa arcade_menu.cpp, come per MotoRace, Pac-Man, Bomb Jack e
// Commando.
//
// Trascrizione del porting che gira su SPINNERINO PLUS
// (`BACKUP SPINNERINO PLUS\SPINNERINO\machines\brubber\`). ROM delle due CPU,
// grafica, sfondo e logo del menu stanno in FLASH: non serve NIENTE sulla
// microSD. `brubber_start()` crea il suo task e ritorna, come gli altri moduli.
//
// ⭐⭐ Sul CABINATONE il quadro e' piu' FEDELE che su SPINNERINO: la' il
// framebuffer verticale ha solo 224 colonne e `render_row()` schiacciava le 240
// native (-7% in orizzontale). Qui il PPA scala liberamente e le 240 colonne
// arrivano intere. Vedi il blocco «geometria» in brubber.cpp.
// ============================================================================
#ifndef BRUBBER_H
#define BRUBBER_H

void brubber_start(void);

#endif // BRUBBER_H

#pragma once
// strider.h — Strider (Capcom 1989, CPS-1) per il sottomenu GIOCHI ARCADE.
// Stesso hardware di Ghouls'n Ghosts (68000 + Z80 + YM2151), in piu' l'OKI6295
// dei campioni. Crea il suo task e ritorna, come tutti gli altri emulatori.
// Dati su SD: /strider/code.bin, gfx.bin, snd.bin, oki.bin (romconv_strider.py).
void strider_start(void);

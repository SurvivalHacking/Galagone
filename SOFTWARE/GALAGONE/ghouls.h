#pragma once
// ============================================================================
// Ghouls'n Ghosts (Capcom 1988, hardware CPS-1) — 5a voce di GIOCHI ARCADE.
//
// FASE 2: video + input. Audio (Z80 + YM2151) nella fase successiva.
// ROM da SD in /ghouls/ (code.bin, gfx.bin, snd.bin), prodotte offline da
// romconv_ghouls.py.
//
// USCITA: START TENUTO 3 SECONDI (START e' un pulsante del gioco), come
// Black Tiger / Space Ace / Dragon's Lair.
// ============================================================================
void ghouls_start(void);

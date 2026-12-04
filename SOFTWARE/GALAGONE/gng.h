#pragma once
// ============================================================================
// gng.h — Ghosts'n Goblins (Capcom 1985), 4a voce del menu GIOCHI ARCADE.
//
// Avvia l'emulatore: crea il suo task e ritorna subito (come blktiger_start /
// hyperspt_start / hyprolym_start). ROM e grafica NON sono nel firmware:
// stanno su SD in /sdcard/gng/, prodotte da romconv_gng.py.
// ============================================================================
void gng_start(void);

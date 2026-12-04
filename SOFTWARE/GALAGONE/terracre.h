#pragma once
// ============================================================================
// TERRA CRESTA (Nichibutsu, 1985) — set `terracre` (YM3526 set 1).
//
// Sta nel menu SHOOT'EM UP VERTICALI: il quadro e' 256x224 ROT270, cioe' la
// stessa geometria di 1943 e RAIDEN, e il monitor si gira.
//
// ROM e grafica NON sono nel firmware: stanno su SD in /terracre/, prodotte da
// `romconv_terracre.py` (grafica gia' decodificata, tavolozza gia' risolta).
//
// START tenuto 3 secondi = torna alla lista dei giochi verticali.
// ============================================================================
void terracre_start(void);

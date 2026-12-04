#pragma once
// ============================================================================
// 1943: THE BATTLE OF MIDWAY (Capcom, 1987) — set `1943` (Euro).
//
// Sta nel menu SHOOT'EM UP VERTICALI: il quadro e' 256x224 ROT270, cioe' la
// stessa identica geometria di RAIDEN, e il monitor si gira.
//
// ROM e grafica NON sono nel firmware: stanno su SD in /1943/, prodotte da
// `romconv_1943.py` (grafica gia' decodificata a 1 byte/pixel).
//
// START tenuto 3 secondi = torna alla lista dei giochi verticali.
// ============================================================================
void c1943_start(void);

#pragma once
// ============================================================================
// Hyper Sports (Konami 1984) — CABINATONE, FASE 2: CPU + VIDEO + INPUT.
//
// Fa girare il main M6809 (Konami-1, gia' pre-decifrato offline nei due file
// main_raw/main_dec su SD), il video (tile + sprite Konami trackfld con le PROM
// gia' risolte in char_lut/sprite_lut) e l'input, e mostra l'attract a schermo.
// AUDIO = STUB (Z80 + SN76489 + DAC + VLM5030 arrivano in fase 3).
//
// 256x224 ORIZZONTALE (ROT0) come Black Tiger -> stessa geometria/PPA/scale.
// START tenuto 3s = torna al menu boot (esp_restart).
// ============================================================================
void hyperspt_start(void);

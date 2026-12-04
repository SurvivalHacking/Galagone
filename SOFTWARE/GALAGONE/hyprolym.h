#pragma once
// ============================================================================
// hyprolym.h — Hyper Olympic (Konami 1983, scheda GX361 "Track & Field").
//
// Avvia l'emulatore: crea il suo task e ritorna subito (come blktiger_start /
// hyperspt_start). ROM e grafica NON sono nel firmware: stanno su SD in
// /sdcard/hyprolym/, prodotte da romconv_hyprolym.py.
// ============================================================================
void hyprolym_start(void);

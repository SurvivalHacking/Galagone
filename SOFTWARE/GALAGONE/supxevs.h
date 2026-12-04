#pragma once
// ============================================================================
// Super Xevious — «Vs. Super Xevious» (Namco 1986) su CABINATONE (ESP32-P4).
//
// ⚠️ NON E' L'XEVIOUS DI xevious.cpp. Quello e' l'arcade Namco del 1982 a 3x
//    Z80; questo e' un **Nintendo VS. UniSystem**, cioe' un NES da sala giochi
//    (CPU RP2A03 + PPU RP2C04-0001). Non condividono una riga di codice ne' un
//    byte di ROM. Driver MAME: src/mame/nintendo/vsnes.cpp.
//
// ⭐⭐ Portato ALLA LETTERA dal porting che GIRA:
//    SPINNERINO PLUS WIFI\BACKUP SPINNERINO PLUS\SPINNERINO\machines\supxevs\
//    Tutta l'emulazione sta in nes_vs.cpp, che non dipende da Arduino ed e' la
//    trascrizione di quel file. Questo modulo e' solo il raccordo col
//    CABINATONE: ROM dalla SD, scala col PPA, audio sull'ES8311, gamepad BT.
//
// ROM e grafica DALLA microSD (/sdcard/supxevs/, 160 KB), prodotte da
// romconv_supxevs.py a partire da ROMS/supxevs.zip.
//
// START tenuto 3s = torna al menu boot (esp_restart), come gli altri moduli.
// ============================================================================
void supxevs_start(void);

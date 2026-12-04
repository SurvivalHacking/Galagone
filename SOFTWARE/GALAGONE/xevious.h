#pragma once
// ============================================================================
// Xevious (Namco, 1982) — CABINATONE (ESP32-P4).
//
// Portato dal sorgente di SPINNERINO PLUS (machines/xevious), dove il gioco
// gira completo: 3x Z80, I/O Namco 06xx/51xx, terreno via cascata di ROM,
// audio WSG a 3 canali. Li' il video esce su un ST7789 SPI a strisce di 8
// righe e `render_row()` traspone; qui si disegna il framebuffer intero
// 224x288 e lo scala il PPA, come Gyruss e Black Tiger.
//
// ROM e grafica DALLA microSD (/sdcard/xevious/, 225 KB), prodotte da
// romconv_xevious.py.
//
// START tenuto 3s = torna al menu boot (esp_restart), come gli altri moduli.
// ============================================================================
void xevious_start(void);

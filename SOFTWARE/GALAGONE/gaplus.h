#pragma once
// ============================================================================
// GAPLUS (Namco 1984) sul CABINATONE — menu SHOOT'EM UP VERTICALI.
//
// Driver: `src/mame/namco/gaplus.cpp`
//   GAME( 1984, gaplus, 0, gapluso, gapluso, gapluso_state, driver_init,
//         ROT90, "Namco", "Gaplus (GP2 rev. B)", ... )
//
// I dati stanno sulla microSD in **/sdcard/gaplus/** e li fa `romconv_gaplus.py`
// (radice + `ROM CONVERTER PY/`):
//   main.bin  sub.bin  sub2.bin   i programmi delle tre 6809
//   tiles.bin sprites.bin         grafica gia' ruotata nel verso del quadro
//   cmap.bin                      tavolozze RGB565 NATIVE + trasparenze + fondo
//   wave.bin                      le 8 forme d'onda del Namco 15XX
//   stars.bin                     il campo di stelle di `starfield_init()`
//   bang.bin                      l'esplosione (campione, 24 kHz)
// ============================================================================
void gaplus_start(void);

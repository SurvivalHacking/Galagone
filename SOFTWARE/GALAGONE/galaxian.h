#pragma once
// ============================================================================
// GALAXIAN (Namco 1979) sul CABINATONE — menu SHOOT'EM UP VERTICALI.
//
// Driver: `src/mame/galaxian/galaxian.cpp`
//   GAME( 1979, galaxian, 0, galaxian, galaxian, galaxian_state, init_galaxian,
//         ROT90, "Namco", "Galaxian (Namco set 1)", MACHINE_SUPPORTS_SAVE )
//
// I dati stanno sulla microSD in **/sdcard/galaxian/** e li fa
// `romconv_galaxian.py` (radice + `ROM CONVERTER PY/`):
//   rom.bin      16384   programma Z80 (5 ROM del set, riempito a 16 KB)
//   tiles.bin     4096   256 tile 8x8, 2 bit per pixel, gia' impacchettati
//   sprites.bin  16384   64 sprite 16x16 nelle 4 specchiature
//   cmap.bin        64   8 tavolozze x 4 colori, RGB565 NATIVI
// ============================================================================
void galaxian_start(void);

#pragma once
// ============================================================================
// MOON CRESTA (Nichibutsu 1980) sul CABINATONE — menu SHOOT'EM UP VERTICALI.
//
// Driver: `src/mame/galaxian/galaxian.cpp`
//   GAME( 1980, mooncrst, 0, mooncrst, mooncrst, galaxian_state, init_mooncrst,
//         ROT90, "Nichibutsu", "Moon Cresta (Nichibutsu)", MACHINE_SUPPORTS_SAVE )
//
// I dati stanno sulla microSD in **/sdcard/mooncrst/** e li fa
// `romconv_mooncrst.py` (radice + `ROM CONVERTER PY/`):
//   rom.bin      16384   programma Z80 GIA' DECIFRATO (decode_mooncrst)
//   tiles.bin     8192   512 tile 8x8, 2 bit per pixel, gia' impacchettati
//   sprites.bin  32768   128 sprite 16x16 nelle 4 specchiature
//   cmap.bin        64   8 tavolozze x 4 colori, RGB565 NATIVI
// ============================================================================
void mooncresta_start(void);

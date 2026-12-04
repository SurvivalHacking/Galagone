#pragma once
// ============================================================================
// EXERION (Jaleco 1983) sul CABINATONE — menu SHOOT'EM UP VERTICALI.
//
// Driver: `src/mame/jaleco/exerion.cpp`
//   GAME( 1983, exerion, 0, exerion, exerion, exerion_state, init_exerion,
//         ROT90, "Jaleco", "Exerion", MACHINE_SUPPORTS_SAVE )
//
// I dati stanno sulla microSD in **/sdcard/exerion/** e li fa
// `romconv_exerion.py` (radice + `ROM CONVERTER PY/`):
//   main.bin    24576   programma del Z80 principale
//   sub.bin      8192   programma del Z80 che genera lo SFONDO
//   chars.bin    8192   512 caratteri decodificati (uint16 per riga)
//   sprites.bin 16384   256 sprite decodificati (uint32 per riga)
//   bg.bin      32768   i 4 piani dello sfondo, grezzi come nella regione bgdata
//   pal.bin      2048   0x300 pen RGB565 + trasparenze sprite + PROM del mixer
// Il logo del menu e' `/sdcard/arcade/exerion.scr` (make_arcade_logos.py).
// ============================================================================
void exerion_start(void);

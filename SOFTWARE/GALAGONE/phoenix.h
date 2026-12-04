#pragma once
// ============================================================================
// PHOENIX (Amstar 1980) sul CABINATONE — menu SHOOT'EM UP VERTICALI.
//
// Driver: `src/mame/phoenix/phoenix.cpp`
//   GAME( 1980, phoenix, 0, phoenix, phoenix, phoenix_state, empty_init,
//         ROT90, "Amstar", "Phoenix (Amstar, set 1)", MACHINE_SUPPORTS_SAVE )
//
// I dati stanno sulla microSD in **/sdcard/phoenix/** e li fa
// `romconv_phoenix.py` (radice + `ROM CONVERTER PY/`):
//   rom.bin      16384   programma Z80 (8 ROM da 2 KB)
//   bgtiles.bin   4096   tile di sfondo, DUE PIANI GREZZI come nella ROM
//   fgtiles.bin   4096   tile in primo piano, idem
//   cmap.bin       512   256 voci RGB565 native (niente byte-swap: il DSI
//                        vuole i valori nativi)
//
// ⚠️ La tavolozza e' l'unica cosa non ancora provata contro MAME: vedi il
// blocco in testa a `romconv_phoenix.py` e [[phoenix_galaxian_cabinatone_port]].
// ============================================================================
void phoenix_start(void);

#pragma once
// ============================================================================
// MOON PATROL (Irem 1982) sul CABINATONE — menu GIOCHI ARCADE, monitor DRITTO.
//
// Driver: `src/mame/irem/m52.cpp`
//   GAME(1982, mpatrol, 0, m52, mpatrol, m52_state, empty_init, ROT0, "Irem",
//        "Moon Patrol", MACHINE_SUPPORTS_SAVE)
//
// I dati stanno sulla microSD in **/sdcard/mpatrol/** e li fa
// `romconv_mpatrol.py` (radice + `ROM CONVERTER PY/`): rom.bin, snd.bin,
// tx.bin, sp.bin, bg.bin, pal.bin — 145.176 byte in tutto.
// ============================================================================
void mpatrol_start(void);

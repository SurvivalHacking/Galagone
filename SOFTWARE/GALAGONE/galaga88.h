#pragma once
// ============================================================================
// GALAGA '88 (Namco 1987) sul GALAGONE — menu SHOOT'EM UP VERTICALI.
//
// Driver: `src/mame/namco/namcos1.cpp` (Namco System 1)
//   GAME( 1987, galaga88, 0, ns1, galaga88, namcos1_state, init_galaga88,
//         ROT270, "Namco", "Galaga '88", MACHINE_SUPPORTS_SAVE )
//
// I dati stanno sulla microSD in **/sdcard/galaga88/** e li fa
// `romconv_galaga88.py` (ROM CONVERTER PY/):
//   prg.bin    i programmi di main e sub (8 chip da 64 KB, 2-3-4 vuoti)
//   snd.bin    il programma della 6809 del suono (128 KB, 8 banchi)
//   mcu.bin    la ROM interna del 63701 (CUS64, 4 KB)
//   voice.bin  le voci campionate lette dal 63701 (6 x 64 KB)
//   chr.bin    8192 caratteri 8x8 a 8 bit   mask.bin la loro maschera a 1 bit
//   obj.bin    1536 sprite 32x32 a 4 bit, come stanno nelle ROM
// ============================================================================
void galaga88_start(void);

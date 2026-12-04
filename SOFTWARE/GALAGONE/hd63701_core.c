// ============================================================================
// hd63701_core.c — wrapper ROOT per il core Hitachi HD63701V0 (famiglia 6301).
//
// Arduino IDE compila SOLO i sorgenti della radice dello sketch: questo file
// tira dentro il core vero con una #include (stessa forma di m6803_core.c).
//
// ⭐ E' un core NUOVO, separato da cpus/m6803 (che fa suonare MotoRace e non
// va toccato): trascritto da MAME (m6800.cpp, 6800ops.hxx, m6801.cpp: tabelle
// `hd63701_insn` e `cycles_63701`, timer, porte, interrupt). Tutto lo stato sta
// in `h63_state` e il bus passa da puntatori a funzione con un contesto:
// nessuna globale, nessun simbolo in comune con m6803_*. Lo usa GALAGA '88
// (il MCU CUS64 della Namco System 1).
// ============================================================================
// L'IDE compila a -Os: il core gira ~1,5 milioni di cicli al secondo, quindi
// -O2 solo per questo file (come galaga88.cpp e gli altri giochi).
#pragma GCC optimize("O2")
#include "cpus/hd63701/hd63701.c"

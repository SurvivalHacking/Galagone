// ============================================================================
// i8048_core.c — wrapper ROOT per il core Intel MCS-48 (i8039/i8048).
//
// Stessa convenzione di m6809_core.c e m68k_core.c: Arduino IDE compila solo i
// sorgenti che stanno nella cartella dello sketch, quindi cpus/i8048/i8048.c
// verrebbe ignorato. Qui lo tiriamo dentro con una #include.
//
// Serve a GYRUSS: i drum non sono campioni pre-registrati ma un i8039 @ 8 MHz
// con 4 KB di ROM propria (gyrussk.3a) che pilota un DAC sulla porta P1. E' il
// sesto generatore audio del gioco, oltre ai cinque AY-3-8910.
//
// ⚠️ Le callback (i8048_port_write / i8048_xdm_* / i8048_rom_read...) sono
// dichiarate GLOBALI dal core, come per lo Z80 di Marat e per Musashi: finche'
// c'e' UN SOLO gioco che usa questa CPU le definisce direttamente gyruss.cpp.
// Se un domani ne servisse un secondo (DK Jr / Mario Bros usano lo stesso core)
// va fatto un i8048_bus.c sul modello di z80_bus.cpp / m68k_bus.cpp.
// ============================================================================
#include "cpus/i8048/i8048.c"

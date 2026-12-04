// ============================================================================
// m6502_core.c — wrapper ROOT per il core MOS 6502 / RP2A03.
//
// Stessa convenzione di m6809_core.c, m68k_core.c e i8048_core.c: Arduino IDE
// compila SOLO i sorgenti che stanno nella cartella dello sketch, quindi
// cpus/m6502/m6502.c verrebbe ignorato. Qui lo si tira dentro con una #include.
//
// Serve a SUPER XEVIOUS (`supxevs`, Vs. Super Xevious): il set gira su un
// Nintendo VS. UniSystem, cioe' un NES da sala giochi, la cui CPU e' un RP2A03
// (un 6502 senza modo decimale, con l'APU integrata).
//
// ⭐ A differenza dello Z80 di Marat e di Musashi, questo core NON ha callback
//    globali: lettura e scrittura sono PUNTATORI DENTRO LA STRUTTURA `m6502_t`
//    (`cpu->read` / `cpu->write` / `cpu->user`). Non serve quindi nessun
//    m6502_bus.c: due giochi diversi possono usarlo insieme senza conflitti di
//    simboli, ognuno con le sue funzioni di bus.
//
// Il core arriva alla lettera da SPINNERINO PLUS (cpus/m6502/m6502.c), dove fa
// girare questo stesso gioco su hardware vero.
// ============================================================================
#include "cpus/m6502/m6502.c"

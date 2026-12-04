// ============================================================================
// m6803_core.c — wrapper ROOT per il core Motorola 6803.
//
// Arduino IDE compila SOLO i sorgenti nella cartella dello sketch (root): i .c
// nelle sottocartelle (cpus/m6803/) vengono IGNORATI dal build. Questo file, che
// STA nella root, tira dentro il core vero con una singola #include: cosi' il
// core viene compilato e i suoi simboli (m6803_reset/step/irq/nmi) sono
// disponibili al linker. Stessa forma di m6809_core.c e m6502_core.c.
//
// ⭐ A differenza del 6809, qui NON serve un file di bus condiviso: il 6803
// arriva al gioco attraverso QUATTRO PUNTATORI A FUNZIONE
// (`m6803_ext_read_fn` / `m6803_ext_write_fn` / `m6803_port_read_fn` /
// `m6803_port_write_fn`), che il modulo di gioco assegna nel proprio reset().
// Niente callback extern da definire una volta sola, quindi niente rischio di
// simbolo duplicato quando un secondo gioco a M6803 (Moon Patrol e' l'altro
// candidato Irem M52) si aggiungera' a MotoRace.
//
// Il core viene da `SPINNERINO PLUS WIFI\BACKUP SPINNERINO PLUS\SPINNERINO\
// cpus\m6803\`, copiato tale e quale: e' quello che fa suonare MotoRace su
// quella scheda ([[feedback_porta_non_riprogettare]]).
// ============================================================================
// ⚡ L'IDE compila a -Os: qui dentro c'e' l'interprete di una CPU che gira
// ~15.000 cicli per quadro ([[m68k_ottimizzazioni_cabinatone]] punto 2).
#pragma GCC optimize("O2")

#include "cpus/m6803/m6803.c"

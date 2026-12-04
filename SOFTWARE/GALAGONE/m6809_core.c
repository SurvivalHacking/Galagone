// ============================================================================
// m6809_core.c — wrapper ROOT per il core Motorola 6809.
//
// Arduino IDE compila SOLO i sorgenti nella cartella dello sketch (root): i .c
// nelle sottocartelle (cpus/m6809/) vengono IGNORATI dal build. Questo file, che
// STA nella root, tira dentro il core vero con una singola #include: cosi' il
// core viene compilato e i suoi simboli (m6809_reset/step/irq/firq/nmi) sono
// disponibili al linker. Le TRE callback esterne del core
// (m6809_read / m6809_write / m6809_read_opcode) sono definite UNA SOLA VOLTA in
// m6809_bus.cpp, che le smista al gioco attivo (Hyper Sports / Hyper Olympic):
// definirle dentro i moduli di gioco darebbe simbolo duplicato in link.
// ============================================================================
#include "cpus/m6809/m6809.c"

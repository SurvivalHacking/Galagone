#pragma once
#include <stdint.h>
#include "cpus/m6809/m6809.h"
// ============================================================================
// m6809_bus — smistamento dei callback GLOBALI del core M6809.
//
// PERCHE' ESISTE: come il core Z80 di Marat Fayzullin, anche il core M6809
// (cpus/m6809/m6809.c) dichiara le sue tre callback di memoria come funzioni
// GLOBALI senza contesto (m6809.h:72-76):
//     m6809_read / m6809_write / m6809_read_opcode
// Finche' c'era un solo gioco 6809 (Hyper Sports) bastava definirle in
// hyperspt.cpp. Col secondo (Hyper Olympic) si avrebbe **simbolo duplicato in
// link**: i due .cpp finiscono nello stesso binario anche se a runtime ne gira
// uno solo. Identica trappola, identica soluzione di z80_bus.h.
//
// SOLUZIONE: qui stanno le uniche definizioni globali (in m6809_bus.cpp);
// smistano su puntatori a funzione che il modulo attivo registra con
// m6809_bus_set() PRIMA di m6809_reset(). Costo: una chiamata indiretta per
// accesso in memoria (trascurabile a 1.536 MHz emulati).
// ============================================================================

typedef uint8_t (*m6809_rd_fn)(m6809_state *s, uint16_t addr);
typedef void    (*m6809_wr_fn)(m6809_state *s, uint16_t addr, uint8_t val);

struct M6809Bus {
    m6809_rd_fn rd;      // lettura memoria (dato/operandi: byte GREZZI)
    m6809_wr_fn wr;      // scrittura memoria
    m6809_rd_fn op;      // fetch opcode (Konami-1: byte DECIFRATI)
};

// Registra le callback del modulo attivo. Chiamare PRIMA di m6809_reset/step.
// nullptr ripristina gli stub inerti (letture 0xFF, scritture ignorate).
void m6809_bus_set(const M6809Bus *bus);

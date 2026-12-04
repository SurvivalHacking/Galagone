// ============================================================================
// m6809_bus.cpp — le UNICHE definizioni delle callback globali del core M6809.
// Vedi m6809_bus.h per il perche'. Gemello di z80_bus.cpp.
// ============================================================================
#include "m6809_bus.h"

// stub inerti: usati se nessun modulo ha ancora registrato il suo bus
static uint8_t stub_rd(m6809_state *s, uint16_t a)            { (void)s; (void)a; return 0xFF; }
static void    stub_wr(m6809_state *s, uint16_t a, uint8_t v) { (void)s; (void)a; (void)v; }

static const M6809Bus g_stub = { stub_rd, stub_wr, stub_rd };
static const M6809Bus *g_bus = &g_stub;

void m6809_bus_set(const M6809Bus *bus)
{
    g_bus = (bus && bus->rd && bus->wr && bus->op) ? bus : &g_stub;
}

// --- callback globali richieste dal core (m6809.h) --------------------------
extern "C" {

uint8_t m6809_read(m6809_state *s, uint16_t addr)
{
    return g_bus->rd(s, addr);
}

void m6809_write(m6809_state *s, uint16_t addr, uint8_t val)
{
    g_bus->wr(s, addr, val);
}

uint8_t m6809_read_opcode(m6809_state *s, uint16_t addr)
{
    return g_bus->op(s, addr);
}

} // extern "C"

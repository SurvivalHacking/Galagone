// ============================================================================
// z80_bus.cpp — le UNICHE definizioni dei callback globali del core Z80.
// Vedi z80_bus.h per il perche'. Nessun altro .cpp deve definire RdZ80 & co.
// ============================================================================
#include "cpus/z80/Z80.h"
#include "z80_bus.h"

// ⭐ path caldissimo: ogni accesso in memoria di OGNI gioco Z80 passa di qui,
//    e l'IDE compila a -Os.
#pragma GCC optimize("O2")


// stub inerti: se nessun modulo ha registrato nulla la CPU legge 0xFF (NOP-ish)
// invece di dereferenziare un puntatore nullo.
static uint8_t stub_rd(uint16_t a)            { (void)a; return 0xFF; }
static void    stub_wr(uint16_t a, uint8_t v) { (void)a; (void)v; }
static uint8_t stub_in(uint16_t p)            { (void)p; return 0xFF; }
static void    stub_out(uint16_t p, uint8_t v){ (void)p; (void)v; }

static Z80Bus g_bus = { stub_rd, stub_wr, stub_in, stub_out, stub_rd };

void z80_bus_set(const Z80Bus *bus)
{
    if (!bus) {
        g_bus = (Z80Bus){ stub_rd, stub_wr, stub_in, stub_out, stub_rd };
        return;
    }
    g_bus = *bus;
    // un campo lasciato a nullptr dal chiamante e' un crash silenzioso al primo
    // accesso: meglio ricadere sullo stub.
    if (!g_bus.rd)  g_bus.rd  = stub_rd;
    if (!g_bus.wr)  g_bus.wr  = stub_wr;
    if (!g_bus.in)  g_bus.in  = stub_in;
    if (!g_bus.out) g_bus.out = stub_out;
    if (!g_bus.op)  g_bus.op  = g_bus.rd;   // default sensato: opcode = lettura
}

extern "C" byte RdZ80(word Addr)                 { return g_bus.rd(Addr); }
extern "C" void WrZ80(word Addr, byte V)         { g_bus.wr(Addr, V); }
extern "C" byte InZ80(word P)                    { return g_bus.in(P); }
extern "C" void OutZ80(word P, byte V)           { g_bus.out(P, V); }
extern "C" unsigned char OpZ80_INL(unsigned short Addr) { return g_bus.op(Addr); }

// IRQ: sia Space Ace che Black Tiger lo iniettano a mano con IntZ80() ai momenti
// giusti (campo video / vblank), quindi il core non deve chiedere nulla qui.
extern "C" word LoopZ80(Z80 *R)  { (void)R; return INT_NONE; }
extern "C" void PatchZ80(Z80 *R) { (void)R; }

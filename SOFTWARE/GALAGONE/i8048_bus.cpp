// ============================================================================
// i8048_bus.cpp — le UNICHE definizioni globali dei callback del core MCS-48.
// Vedi i8048_bus.h per il perche'. Stesso schema di z80_bus.cpp e m68k_bus.cpp.
// ============================================================================
#include "i8048_bus.h"
extern "C" {
#include "cpus/i8048/i8048.h"
}

static void          stub_pw(struct i8048_state_S *, unsigned char, unsigned char) {}
static unsigned char stub_pr(struct i8048_state_S *, unsigned char) { return 0xFF; }
static void          stub_xw(struct i8048_state_S *, unsigned char, unsigned char) {}
static unsigned char stub_xr(struct i8048_state_S *, unsigned char) { return 0xFF; }
static unsigned char stub_rd(struct i8048_state_S *, unsigned short) { return 0xFF; }

static I8048Bus g_bus = { stub_pw, stub_pr, stub_xw, stub_xr, stub_rd };

void i8048_bus_set(const I8048Bus *bus)
{
    if (bus) g_bus = *bus;
    else     g_bus = I8048Bus{ stub_pw, stub_pr, stub_xw, stub_xr, stub_rd };
}

extern "C" {
void i8048_port_write(struct i8048_state_S *s, unsigned char port, unsigned char val)
{ g_bus.port_write(s, port, val); }

unsigned char i8048_port_read(struct i8048_state_S *s, unsigned char port)
{ return g_bus.port_read(s, port); }

void i8048_xdm_write(struct i8048_state_S *s, unsigned char addr, unsigned char val)
{ g_bus.xdm_write(s, addr, val); }

unsigned char i8048_xdm_read(struct i8048_state_S *s, unsigned char addr)
{ return g_bus.xdm_read(s, addr); }

unsigned char i8048_rom_read(struct i8048_state_S *s, unsigned short addr)
{ return g_bus.rom_read(s, addr); }
}  // extern "C"

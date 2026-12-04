#pragma once
#include <stdint.h>
// ============================================================================
// i8048_bus — smistamento dei callback GLOBALI del core MCS-48 (i8039/i8048).
//
// PERCHE' ESISTE: come il core Z80 di Marat (z80_bus.h) e come Musashi
// (m68k_bus.h), il core dichiara i8048_port_read/write, i8048_xdm_read/write e
// i8048_rom_read come funzioni GLOBALI senza parametro di contesto. Finche' a
// usarle era un gioco solo (GYRUSS, che ha un i8039 @ 8 MHz per i drum) bastava
// definirle in gyruss.cpp. Con un secondo modulo — SHINOBI, che ha l'**N7751**
// della voce campionata — i simboli sarebbero DUPLICATI in link: i due .cpp
// finiscono nello stesso binario anche se a runtime ne gira uno solo.
// Il commento in testa a i8048_core.c prevedeva esattamente questo caso.
//
// SOLUZIONE: qui stanno le uniche definizioni globali; smistano su puntatori a
// funzione che il modulo attivo registra con i8048_bus_set() prima di far
// partire la CPU. Costo: una chiamata indiretta per accesso.
// ============================================================================

struct i8048_state_S;

typedef void          (*i8048_pw_fn)(struct i8048_state_S *, unsigned char port, unsigned char val);
typedef unsigned char (*i8048_pr_fn)(struct i8048_state_S *, unsigned char port);
typedef void          (*i8048_xw_fn)(struct i8048_state_S *, unsigned char addr, unsigned char val);
typedef unsigned char (*i8048_xr_fn)(struct i8048_state_S *, unsigned char addr);
typedef unsigned char (*i8048_rd_fn)(struct i8048_state_S *, unsigned short addr);

struct I8048Bus {
    i8048_pw_fn port_write;
    i8048_pr_fn port_read;
    i8048_xw_fn xdm_write;
    i8048_xr_fn xdm_read;
    i8048_rd_fn rom_read;
};

// Registra le callback del modulo attivo. Chiamare PRIMA di i8048_reset().
// nullptr ripristina gli stub inerti (letture 0xFF, scritture ignorate).
void i8048_bus_set(const I8048Bus *bus);

#pragma once
#include <stdint.h>
// ============================================================================
// z80_bus — smistamento dei callback GLOBALI del core Z80 (Marat Fayzullin).
//
// PERCHE' ESISTE: il core dichiara RdZ80/WrZ80/InZ80/OutZ80/OpZ80_INL come
// funzioni GLOBALI senza parametro di contesto (Z80.h:138-147). Finche' c'era
// un solo gioco Z80 (Space Ace) bastava definirle in ace_hw.cpp. Con un secondo
// modulo (blktiger) che ne vuole di proprie si avrebbe **simbolo duplicato in
// link**: i due .cpp finiscono nello stesso binario anche se a runtime ne gira
// uno solo.
//
// SOLUZIONE: qui stanno le uniche definizioni globali; smistano su puntatori a
// funzione che il modulo attivo registra con z80_bus_set() prima di far partire
// la sua CPU. Costo: una chiamata indiretta per accesso in memoria.
//
// NB per chi emula PIU' Z80 nello stesso gioco (blktiger ne ha 2): il core non
// dice QUALE CPU sta chiedendo. Si usa l'idiom di 1942/arkanoid2: una variabile
// `current_cpu` che il modulo aggiorna PRIMA di ogni slice di ExecZ80, e le sue
// callback ci si ramificano sopra.
// ============================================================================

typedef uint8_t (*z80_rd_fn)(uint16_t addr);
typedef void    (*z80_wr_fn)(uint16_t addr, uint8_t val);
typedef uint8_t (*z80_in_fn)(uint16_t port);
typedef void    (*z80_out_fn)(uint16_t port, uint8_t val);

struct Z80Bus {
    z80_rd_fn  rd;      // lettura memoria
    z80_wr_fn  wr;      // scrittura memoria
    z80_in_fn  in;      // IN  (porta I/O)
    z80_out_fn out;     // OUT (porta I/O)
    z80_rd_fn  op;      // fetch opcode (OpZ80_INL) — separato: spesso e' RAM diretta
};

// Registra le callback del modulo attivo. Chiamare PRIMA di ResetZ80/ExecZ80.
// Passare nullptr ripristina gli stub inerti (letture 0xFF, scritture ignorate).
void z80_bus_set(const Z80Bus *bus);

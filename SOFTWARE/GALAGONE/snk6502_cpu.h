// ============================================================================
// snk6502_cpu.h — il 6502 delle schede SNK6502 (NIBBLER e FANTASY), UNA copia.
//
// Il core `cpus/m6502/fake6502.c` e' incluso UNA sola volta, dentro
// `namespace nb6502` in nibbler.cpp. Il suo bus passa dal puntatore
// `snk6502_bus`, che per default punta alle funzioni di Nibbler; FANTASY lo
// reindirizza alle sue quando parte ([[feedback_pce_lento_globali_soglia_vram]]:
// una seconda copia del core costerebbe ~48 byte di globali).
//
// Qui si dichiara solo cio' che FANTASY usa del core.
// ============================================================================
#ifndef SNK6502_CPU_H
#define SNK6502_CPU_H

#include <stdint.h>

struct Snk6502Bus {
    uint8_t (*rd)(uint16_t a);
    void    (*wr)(uint16_t a, uint8_t v);
    uint8_t (*op)(uint16_t a);
};
extern const Snk6502Bus *snk6502_bus;

namespace nb6502 {
    extern uint32_t clockticks6502, clockgoal6502;
    extern uint8_t  m6502_status;
    void reset6502();
    void exec6502(uint32_t tickcount);
    void nmi6502();
    void irq6502();
    void hookexternal(void (*funcptr)());
}

#endif // SNK6502_CPU_H

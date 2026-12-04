// ============================================================================
// nec_bus.h — l'unico posto dove sono definite le funzioni di bus del core NEC
// (cpu_readmem20 / cpu_writemem20 / _op / _arg / porte).
//
// Stessa ragione di m68k_bus.h: il core le dichiara GLOBALI e SENZA contesto,
// quindi possono esistere una volta sola in tutto il binario. Qui vengono
// smistate su una struttura di puntatori a funzione, una PER CPU: Raiden ha
// due V30 con mappe di memoria DIVERSE, e il core sa solo quale CPU e' aperta.
//
// ⚠️ Chi registra il bus deve farlo PRIMA di far girare la CPU, e azzerarlo
// all'uscita dal gioco: i puntatori guardano dentro buffer che il gioco libera
// ([[feedback_init_una_volta_sola_vs_rientro]]).
// ============================================================================
#ifndef NEC_BUS_H
#define NEC_BUS_H

#include <stdint.h>

// ⭐ 3 slot: 0 e 1 sono le due V30 di Raiden, 2 e' il **V25 sonoro di
// Batsugun**. Il core V25 (cpus/nec/v25.cpp) chiama le stesse identiche
// funzioni globali del V30 — non e' una scelta, sono simboli globali e due
// definizioni non potrebbero convivere — quindi passa di qui come gli altri.
// I due giochi non girano mai insieme, ma tenere slot distinti evita che
// l'uscita da uno lasci puntatori vivi addosso all'altro
// ([[feedback_init_una_volta_sola_vs_rientro]]).
#define NEC_BUS_MAX_CPU 3        // Raiden: main + sub · Batsugun: V25 sonoro
#define NEC_BUS_CPU_V25 2        // lo slot del V25 di Batsugun

struct NecBus {
    // ⚡⚡ FINESTRA DIRETTA sulla ROM. MISURATO con l'harness: l'emulazione delle
    // due V30 e' il **72%** del costo totale (video 19%, suono 9%), e dentro
    // quel 72% ogni singolo accesso in memoria — fetch degli opcode compresi,
    // cioe' 3 byte per istruzione — passava per una CHIAMATA INDIRETTA piu' una
    // catena di confronti. Dichiarando qui l'intervallo della ROM, le letture
    // che ci cadono (la stragrande maggioranza) si risolvono con un confronto e
    // una lettura, senza chiamare niente.
    // Lasciare `rom` a nullptr disattiva la scorciatoia: si torna alle r8/op8.
    const unsigned char *rom;
    unsigned int   rom_base, rom_end;                       // [base, end)

    unsigned char (*r8)(unsigned int addr);                 // lettura dati
    void          (*w8)(unsigned int addr, unsigned char v);
    // Spazio OPCODE separato. Se nullo si usa r8 — che e' il caso di Raiden:
    // le ROM dei V30 sono cifrate ma vengono decifrate UNA VOLTA dal
    // convertitore (romconv_raiden.py), non a ogni fetch. Il campo esiste
    // perche' altre schede Seibu cifrano davvero gli opcode.
    unsigned char (*op8)(unsigned int addr);
    unsigned char (*in8)(unsigned int port);                // porte I/O
    void          (*out8)(unsigned int port, unsigned int v);
};

// Registra (o azzera, con bus = nullptr) la mappa di una CPU.
void nec_bus_set(int cpu, const NecBus *bus);
// Dice al ponte quale CPU e' aperta. Va chiamata INSIEME a necCpuOpen().
void nec_bus_select(int cpu);

#endif // NEC_BUS_H

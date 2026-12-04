// ============================================================================
// v25_core.cpp — wrapper ROOT per il core NEC V25 (da FBNeo).
//
// Stessa convenzione di nec_core.cpp / m68k_core.c / vxt_cpu.c: Arduino IDE
// compila solo i sorgenti nella cartella dello sketch, quindi i file sotto
// cpus/nec/ verrebbero ignorati. Qui viene tirato dentro in UNA sola unita' di
// compilazione (il core e' scritto cosi': v25.cpp include v25sfr.c,
// necinstr.c e v25instr.c).
//
// ⚠️ E' un .cpp e non un .c apposta: `CompressFlags()` in v25priv.h usa la
//    sintassi C++ `int(CF)`. FBNeo lo compila come C++ per lo stesso motivo.
//
// ⚠️ Convive con nec_core.cpp (V30 di Raiden) senza collidere: sono due unita'
//    di compilazione separate e tutto cio' che condividono — i file delle
//    istruzioni — e' `static`. Le uniche funzioni GLOBALI in comune sono le sei
//    del bus, che infatti stanno in un terzo file (nec_bus.cpp) e sono definite
//    una volta sola.
// ============================================================================
// ⚡ Arduino compila TUTTO a -Os (`compiler.optimization_flags=-Os` in
//    platform.txt). Un interprete di CPU e' uno switch gigante percorso
//    milioni di volte al secondo: qui -O2 conta. Il pragma vale solo per
//    questa unita', quindi non gonfia il resto del binario — stessa scelta
//    gia' fatta per Musashi in m68k_core.c e per il V30 in nec_core.cpp.
#pragma GCC optimize("O2")

#include "cpus/nec/v25.cpp"

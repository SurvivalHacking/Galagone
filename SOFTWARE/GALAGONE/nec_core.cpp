// ============================================================================
// nec_core.cpp — wrapper ROOT per il core NEC V20/V30/V33 (da FBNeo).
//
// Stessa convenzione di m68k_core.c / vxt_cpu.c: Arduino IDE compila solo i
// sorgenti nella cartella dello sketch, quindi i file sotto cpus/nec/
// verrebbero ignorati. Qui vengono tirati dentro in UNA sola unita' di
// compilazione (il core e' scritto cosi': nec.cpp include necinstr.c).
//
// ⚠️ E' un .cpp e non un .c apposta: `CompressFlags()` in necpriv.h usa la
//    sintassi C++ `int(CF)`. FBNeo lo compila come C++ per lo stesso motivo.
// ============================================================================
// ⚡ Arduino compila TUTTO a -Os (`compiler.optimization_flags=-Os` in
//    platform.txt). Un interprete di CPU e' uno switch gigante percorso
//    milioni di volte al secondo: qui -O2 conta. Il pragma vale solo per
//    questa unita', quindi non gonfia il resto del binario — stessa scelta
//    gia' fatta per Musashi in m68k_core.c.
#pragma GCC optimize("O2")

#include "cpus/nec/nec.cpp"

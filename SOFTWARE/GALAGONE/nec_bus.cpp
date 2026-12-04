// ============================================================================
// nec_bus.cpp — le UNICHE definizioni delle funzioni di bus del core NEC.
// Vedi nec_bus.h per il perche'.
// ============================================================================
// ⚡ Qui passano TUTTE le letture e scritture delle due CPU di Raiden, fetch
//    degli opcode compreso: sono milioni al secondo. L'IDE compila a -Os,
//    questi thunk vogliono -O2 — stessa scelta gia' fatta in m68k_bus.cpp.
#pragma GCC optimize("O2")

#include "nec_bus.h"
extern "C" {
#include "cpus/nec/nec.h"
}

// stub inerti: senza un modulo registrato la CPU legge 0xFF invece di
// dereferenziare un puntatore nullo.
static unsigned char stub_r8(unsigned int a) { (void)a; return 0xFF; }
static void stub_w8(unsigned int a, unsigned char v) { (void)a; (void)v; }
static unsigned char stub_in8(unsigned int p) { (void)p; return 0xFF; }
static void stub_out8(unsigned int p, unsigned int v) { (void)p; (void)v; }

static const NecBus NEC_BUS_INERTE = { nullptr, 0, 0, stub_r8, stub_w8, stub_r8, stub_in8, stub_out8 };

static NecBus g_bus[NEC_BUS_MAX_CPU] = { NEC_BUS_INERTE, NEC_BUS_INERTE, NEC_BUS_INERTE };
static int    g_cpu = 0;

void nec_bus_set(int cpu, const NecBus *bus)
{
    if (cpu < 0 || cpu >= NEC_BUS_MAX_CPU) return;
    if (!bus) { g_bus[cpu] = NEC_BUS_INERTE; return; }
    g_bus[cpu] = *bus;
    // un campo lasciato a nullptr sarebbe un crash silenzioso al primo accesso
    NecBus &b = g_bus[cpu];
    if (!b.r8)   b.r8   = stub_r8;
    if (!b.w8)   b.w8   = stub_w8;
    if (!b.op8)  b.op8  = b.r8;      // opcode = dati, se non dichiarato
    if (!b.in8)  b.in8  = stub_in8;
    if (!b.out8) b.out8 = stub_out8;
}

void nec_bus_select(int cpu)
{
    g_cpu = (cpu >= 0 && cpu < NEC_BUS_MAX_CPU) ? cpu : 0;
}

// ⚠️ Il V30 ha 20 bit di indirizzo. Il core li calcola come (segmento<<4)+offset,
// che con segmento e offset entrambi a 0xFFFF arriva a **0x10FFEF**: cioe' oltre
// il megabyte. Su una CPU vera l'indirizzo si tronca a 20 bit (l'8086 fa lo
// stesso, ed e' il famoso "wrap" della A20). Se non si mascherasse, un gioco che
// indirizza cosi' leggerebbe FUORI dai buffer allocati — la stessa famiglia di
// difetto dell'indirizzo dispari sul 68000
// ([[feedback_68000_indirizzo_dispari_corrompe_heap]]), che li' e' costato tre
// sessioni. Costa un AND e chiude la questione prima che si apra.
#define A20(a) ((a) & 0xFFFFFu)

// ⭐⭐ CONTATORI PER L'HARNESS — spenti nel firmware, dove `CONTA()` sparisce e
// il codice generato e' identico byte per byte. Servono a rispondere con un
// NUMERO alla domanda «dove va il tempo delle due V30», invece di ragionarci:
// e' [[feedback_ottimizzare_contando_accessi]] applicato al bus. Si accendono
// compilando con -DNEC_CONTA_ACCESSI (lo fa mk_raitest.py).
#ifdef NEC_CONTA_ACCESSI
unsigned long nec_n_op = 0, nec_n_arg = 0, nec_n_rd = 0;
unsigned long nec_n_wr = 0, nec_n_io = 0, nec_n_rom = 0;
// istogramma dei FETCH per pagina da 4 KB, una tabella per CPU: dice quanto e'
// concentrato il codice caldo, cioe' se basterebbe poca RAM interna per togliere
// dalla PSRAM la grande maggioranza dei fetch.
unsigned long nec_pag[NEC_BUS_MAX_CPU][256] = {{0}};
#define CONTA(x) ((x)++)
#define CONTA_PAG(a) (nec_pag[g_cpu][((a) >> 12) & 0xFF]++)
#else
#define CONTA(x) do {} while (0)
#define CONTA_PAG(a) do {} while (0)
#endif

// ⚡ La finestra diretta si prova PRIMA della chiamata indiretta: e' il caso
// della stragrande maggioranza delle letture (tutto il codice del gioco sta in
// ROM). Se non ci cade, si passa dal gestore come sempre.
// ⚠️ Il ripiego resta DIVERSO fra dati e opcode (`r8` contro `op8`): su una
// scheda con lo spazio degli opcode cifrato sono due flussi, e confonderli
// sarebbe un difetto silenzioso. La scorciatoia invece e' la stessa, perche' la
// ROM di Raiden e' gia' in chiaro (decifrata dal convertitore).
#define VIA_DIRETTA(a, ripiego)                                    \
    do {                                                           \
        const NecBus &b = g_bus[g_cpu];                            \
        const unsigned int _a = A20(a);                            \
        if (b.rom && _a >= b.rom_base && _a < b.rom_end) {         \
            CONTA(nec_n_rom);                                      \
            return b.rom[_a - b.rom_base];                         \
        }                                                          \
        return b.ripiego(_a);                                      \
    } while (0)

unsigned char cpu_readmem20(unsigned int a)              { CONTA(nec_n_rd);  VIA_DIRETTA(a, r8); }
void          cpu_writemem20(unsigned int a, unsigned char d) { CONTA(nec_n_wr); g_bus[g_cpu].w8(A20(a), d); }
unsigned char cpu_readmem20_op(unsigned int a)           { CONTA(nec_n_op);  CONTA_PAG(A20(a)); VIA_DIRETTA(a, op8); }
unsigned char cpu_readmem20_arg(unsigned int a)          { CONTA(nec_n_arg); CONTA_PAG(A20(a)); VIA_DIRETTA(a, op8); }
unsigned char cpu_readport(unsigned int p)               { CONTA(nec_n_io); return g_bus[g_cpu].in8(p); }
void          cpu_writeport(unsigned int p, unsigned int d) { CONTA(nec_n_io); g_bus[g_cpu].out8(p, d); }

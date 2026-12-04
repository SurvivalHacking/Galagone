// ============================================================================
// cpus/nec/nec.h — interfaccia pubblica del core NEC V20/V30/V33.
//
// Il core viene da FBNeo (src/cpu/nec/, a sua volta derivato da MAME) ed e'
// stato portato qui per RAIDEN (Seibu Kaihatsu 1990), che monta **due V30**.
// E' la prima CPU x86 del progetto: il core 8088 di VirtualXT (cpus/vxt/, usato
// da Dragon's Lair II) NON va bene, non ha il V20/V30 e vive dentro un PC XT
// intero (memoria, PIT, PIC, porte) invece che su un bus di scheda arcade.
//
// COSA E' STATO TOLTO rispetto all'originale FBNeo, e nient'altro:
//   - `necScan()` (salvataggio di stato: qui non esiste),
//   - le due `bprintf` di diagnostica,
//   - il blocco finale `#if 0` con le CPU_GET_INFO di MAME (codice morto),
//   - gli include di FBNeo (burnint.h, driver.h, nec_intf.h, bitswap.h),
//     sostituiti dalle poche definizioni che servivano davvero (vedi nec.cpp).
// La logica delle istruzioni e dei cicli e' INTATTA, byte per byte:
// necinstr.c/.h, necmacro.h, necea.h, necmodrm.h e necpriv.h sono copie
// verbatim ([[feedback_porta_non_riprogettare]]).
//
// CHI FORNISCE IL BUS: le sei funzioni qui sotto vanno definite dal chiamante.
// Nel progetto le definisce `nec_bus.cpp` (radice), che smista sulla CPU
// APERTA in quel momento — Raiden ne ha due con mappe diverse.
// ============================================================================
#ifndef CABINATONE_NEC_H
#define CABINATONE_NEC_H

#ifdef __cplusplus
extern "C" {
#endif

// tipi della CPU (passi di 8: servono al calcolo dei cicli, vedi CLKS)
#define V33_TYPE 0
#define V30_TYPE 8
#define V20_TYPE 16
#define i86_TYPE 32

// linee di interrupt riconosciute da nec_set_irq_line_and_vector()
#define NEC_INPUT_LINE_INTP0 10
#define NEC_INPUT_LINE_INTP1 11
#define NEC_INPUT_LINE_INTP2 12
#define NEC_INPUT_LINE_POLL  20
#define NEC_INPUT_LINE_NMI   0x20

// stati delle linee (in FBNeo/MAME stanno in driver.h)
#ifndef CLEAR_LINE
#define CLEAR_LINE  0
#define ASSERT_LINE 1
#define HOLD_LINE   2
#endif

// ---------------------------------------------------------------- il bus
// ⚠️ Il V30 ha 20 bit di indirizzo: 1 MB, indirizzi 0x00000-0xFFFFF.
// `_op` e' la lettura di un OPCODE e `_arg` quella di un operando immediato:
// sono separate perche' su alcune schede (non su Raiden) lo spazio degli
// opcode e' cifrato. Chi non ne ha bisogno le fa puntare alla lettura dati.
unsigned char cpu_readmem20(unsigned int addr);
void          cpu_writemem20(unsigned int addr, unsigned char data);
unsigned char cpu_readmem20_op(unsigned int addr);
unsigned char cpu_readmem20_arg(unsigned int addr);
unsigned char cpu_readport(unsigned int port);
void          cpu_writeport(unsigned int port, unsigned int data);

// ---------------------------------------------------------------- la CPU
// Fino a 4 CPU. Si lavora sempre su quella APERTA con necCpuOpen().
void necInit(int cpu, int type);
void necCpuOpen(int cpu);
void necCpuClose(void);
int  nec_reset(void);
int  nec_execute(int cycles);
void nec_set_irq_line(int state);
void nec_set_irq_line_and_vector(int line, int vector, int state);
void nec_set_vector(int vector);
void nec_set_vector_callback(unsigned char (*cb)(void));
unsigned int nec_total_cycles(void);
void nec_new_frame(void);
void necRunEnd(void);
void necIdle(int cycles);
int  necGetPC(int cpu);          // -1 = quella aperta

#ifdef __cplusplus
}
#endif

#endif // CABINATONE_NEC_H

// ============================================================================
// cpus/nec/v25.h — interfaccia pubblica del core NEC V25/V35.
//
// Il core viene da FBNeo (src/cpu/nec/v25.cpp, a sua volta da MAME) ed e' stato
// portato qui per BATSUGUN (Toaplan 1993), la cui CPU sonora e' un V25
// marchiato «TS-007-SPY TOA PLAN». Vedi la testa di v25.cpp per l'elenco
// esatto di cio' che e' stato tolto.
//
// ⭐ STA NELLA STESSA CARTELLA DEL V30 apposta: il V25 e' della stessa
//    famiglia e riusa **gli stessi file di istruzioni** (necinstr.c,
//    necmacro.h, necea.h, necmodrm.h). E' anche il modo in cui li tiene FBNeo.
//
// ⭐ IL BUS E' QUELLO DI `nec_bus.cpp`: le sei funzioni globali
//    `cpu_readmem20*` / `cpu_readport` / `cpu_writeport` sono le stesse del
//    V30. Chi usa il V25 chiama `nec_bus_set(slot, ...)` + `nec_bus_select(slot)`
//    prima di farlo girare. Batsugun usa lo **slot 2** (0 e 1 sono le due V30
//    di Raiden).
//
// ⚠️ La CPU non e' quella "aperta" di nec.h: il V25 ha il suo `v25_open()`,
//    con un array di stati separato. Le due famiglie non si parlano.
//
// ⛔ NON compilare v25.cpp da solo: Arduino IDE compila solo i sorgenti nella
//    cartella dello sketch. Lo tira dentro `v25_core.cpp` in radice, che e'
//    anche il posto dove sta il #pragma di ottimizzazione.
// ============================================================================
#ifndef CABINATONE_V25_H
#define CABINATONE_V25_H

#ifdef __cplusplus
extern "C" {
#endif

// tipi accettati da v25Init(). ⚠️ Sono i NOMI del V20/V30 perche' il core li
// riusa per scegliere la coda di prefetch: nel gergo di FBNeo (nec_intf.h)
// `V25_TYPE = V20_TYPE | (1<<16)` e la parte alta la consuma il dispatcher.
// Qui si chiama v25Init() direttamente, quindi si passa V25_CHIP / V35_CHIP.
#define V25_CHIP 16      // = V20_TYPE: prefetch 4 byte, 4 cicli per byte
#define V35_CHIP  8      // = V30_TYPE: prefetch 6 byte, 2 cicli per byte

// linee di interrupt riconosciute da v25_set_irq_line_and_vector()
#define NEC_INPUT_LINE_INTP0 10
#define NEC_INPUT_LINE_INTP1 11
#define NEC_INPUT_LINE_INTP2 12
#define NEC_INPUT_LINE_POLL  20
#ifndef INPUT_LINE_NMI
#define INPUT_LINE_NMI       0x20
#endif

// ⭐ Le PORTE del V25 non sono porte I/O vere: il core chiama `cpu_readport()`
// con questi indirizzi finti quando il programma legge i piedini P0/P1/P2/PT.
// Sono gli stessi valori di nec_intf.h di FBNeo, che il driver di Batsugun usa
// in `batsugun_v25_read_port()`.
#define V25_PORT_P0 0x10000
#define V25_PORT_P1 0x10002
#define V25_PORT_P2 0x10004
#define V25_PORT_PT 0x10006

// ---------------------------------------------------------------- la CPU
// Fino a 4 CPU. Si lavora sempre su quella APERTA con v25_open().
void v25Init(int cpu, int type, int clock);   // clock PRIMA del divisore
void v25_open(int cpu);
void v25_close(void);
int  v25_reset(void);
int  v25_execute(int cycles);
void v25_set_irq_line_and_vector(int line, int vector, int state);
void v25_set_decode(unsigned char *table);    // NULL = codice in chiaro
unsigned int v25_total_cycles(void);
void v25_new_frame(void);
void v25RunEnd(void);
void v25Idle(int cycles);
int  v25GetPC(int cpu);                       // -1 = quella aperta

#ifdef __cplusplus
}
#endif

#endif // CABINATONE_V25_H

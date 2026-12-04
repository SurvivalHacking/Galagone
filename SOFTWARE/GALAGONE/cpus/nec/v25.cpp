/****************************************************************************

    NEC V25/V35 emulator

    ---------------------------------------------

    TODO:

    Using V20/V30 cycle counts for now. V25/V35 cycle counts
    vary based on whether internal RAM access is enabled (RAMEN).
    Likewise, the programmable clock divider (PCK) currently only
    affects the timers, not instruction execution.

    BTCLR and STOP instructions not implemented.

    IBRK flag (trap I/O instructions) not implemented.

    Interrupt macro service function not implemented.

    Port implementation is incomplete: mode control registers are ignored.

    Timer implementation is incomplete: polling is not implemented
    (reading any of the registers just returns the last value written)

    Serial interface and DMA functions not implemented.
    Note that these functions differ considerably between
    the V25/35 and the V25+/35+.

    Make internal RAM into a real RAM region, and use an
    internal address map (remapped when IDB is written to)
    instead of memory access wrapper functions.
    That way the internal RAM would be visible to the debugger,
    among other benefits.

****************************************************************************/
// ============================================================================
// PORTATO IN CABINATONE per BATSUGUN (Toaplan 1993), che monta un **NEC V25**
// come CPU sonora (il chip marchiato «TS-007-SPY TOA PLAN»).
//
// COSA E' STATO TOLTO rispetto all'originale FBNeo (src/cpu/nec/v25.cpp), e
// nient'altro:
//   - `v25Scan()` (salvataggio di stato: qui non esiste),
//   - il blocco finale `#if 0` con le CPU_GET_INFO di MAME (codice morto),
//   - gli include di FBNeo (burnint.h, driver.h, nec_intf.h, bitswap.h),
//     sostituiti dalle poche definizioni che servivano davvero (qui sotto).
// La logica delle istruzioni, dei timer e degli interrupt e' INTATTA:
// v25priv.h, v25instr.h, v25instr.c e v25sfr.c sono copie VERBATIM, e le
// istruzioni vere arrivano da `necinstr.c`, lo stesso file gia' usato dal core
// V30 di Raiden ([[feedback_porta_non_riprogettare]]).
//
// ⭐ IL BUS E' LO STESSO DEL V30: questo core chiama le identiche
//    `cpu_readmem20` / `cpu_writemem20` / `cpu_readport` / `cpu_writeport`
//    definite una volta sola in `nec_bus.cpp`. Non e' una scelta estetica: sono
//    simboli GLOBALI, e due definizioni non potrebbero convivere nello stesso
//    binario. Batsugun prende quindi lo slot 2 di `nec_bus_select()`, dopo le
//    due V30 di Raiden.
// ⚠️ Le porte del V25 arrivano a `cpu_readport` con gli indirizzi finti
//    V25_PORT_P0/P1/P2/PT (0x10000..0x10006), non con numeri di porta veri.
// ============================================================================
#include <stddef.h>
#include <string.h>
#include "../../mamedef.h"      // UINT8/16/32, INT8/16/32
#include "v25.h"                // API pubblica + costanti delle linee/porte

// stati delle linee: in FBNeo stanno in driver.h
#ifndef CLEAR_LINE
#define CLEAR_LINE  0
#define ASSERT_LINE 1
#define HOLD_LINE   2
#endif

// il core legge i registri a 8 bit come meta' di quelli a 16 (v25priv.h sceglie
// l'ordine dei nibble in base a questo). ESP32-P4 (RISC-V) e i PC su cui gira
// l'harness sono tutti little-endian.
#ifndef LSB_FIRST
#define LSB_FIRST 1
#endif

// da bitswap.h di FBNeo: serve solo a v25_read_byte quando c'e' una tabella di
// decifratura (Batsugun non ce l'ha, il suo V25 esegue in chiaro).
#ifndef BITSWAP8
#define BITSWAP8(val,B7,B6,B5,B4,B3,B2,B1,B0) \
	((((val) >> (B7)) & 1) << 7 | (((val) >> (B6)) & 1) << 6 | \
	 (((val) >> (B5)) & 1) << 5 | (((val) >> (B4)) & 1) << 4 | \
	 (((val) >> (B3)) & 1) << 3 | (((val) >> (B2)) & 1) << 2 | \
	 (((val) >> (B1)) & 1) << 1 | (((val) >> (B0)) & 1) << 0)
#endif

// da burnint.h: indice di un byte dentro una word, su macchina LITTLE-endian
// e' l'identita' (mamedef.h definisce solo il gemello BYTE_XOR_BE).
#ifndef BYTE_XOR_LE
#define BYTE_XOR_LE(x) (x)
#endif

// ⭐ Le sei funzioni di bus, le stesse del V30: le definisce `nec_bus.cpp`.
// `_op` e' la lettura di un OPCODE, `_arg` quella di un operando immediato:
// restano separate perche' su altre schede Toaplan (dogyuun, kbash, fixeight)
// lo spazio degli opcode del V25 e' CIFRATO. Batsugun no.
// ⚠️ `extern "C"`: questo file si compila come C++ (v25priv.h usa `int(CF)`) ma
// nec_bus.cpp le definisce con linkage C, attraverso nec.h. Senza, il linker
// cerca i nomi decorati e non trova niente.
extern "C" {
unsigned char cpu_readmem20(unsigned int);
void          cpu_writemem20(unsigned int,unsigned char);
unsigned char cpu_readmem20_op(unsigned int);
unsigned char cpu_readmem20_arg(unsigned int);
unsigned char cpu_readport(unsigned int);
void cpu_writeport(unsigned int,unsigned int);
}

static inline void write_port_word(unsigned int a, unsigned short d)
{
	cpu_writeport((a),(unsigned char)(d));
	cpu_writeport((a)+1,(d)>>8);
}

#define cpu_readop cpu_readmem20_op
#define cpu_readop_arg cpu_readmem20_arg

#define INPUT_LINE_NMI	0x20 // nmi

#define NEC_INLINE

typedef UINT8 BOOLEAN;
typedef UINT8 BYTE;
typedef UINT16 WORD;
typedef UINT32 DWORD;

#include "v25priv.h"

static void add_timer(v25_state_t *nec_state, int timer, double tmp, int param, int flags)
{
	float cycles = (nec_state->clock / 2) * (tmp * (1.000000000 / nec_state->clock));

	nec_state->timer_param[timer]			= param;
	nec_state->timer_enabled[timer]			= 1;
	nec_state->timer_flags[timer]			= flags; // 1 = periodic, 0 = oneshot
	nec_state->timer_cycles_period[timer]		= (int)cycles;
	nec_state->timer_cycles_until_trigger[timer]	= (int)cycles;
}

#include "v25sfr.c"

static v25_state_t sChips[4]; // 4 cpus should be plenty!
static v25_state_t *sChipsPtr;

static void v25_timer_callback(int param)
{
	v25_state_t *nec_state = sChipsPtr;
	nec_state->pending_irq |= param;
}

NEC_INLINE void prefetch(v25_state_t *nec_state)
{
	nec_state->prefetch_count--;
}

static void do_prefetch(v25_state_t *nec_state, int previous_ICount)
{
	int diff = previous_ICount - (int) nec_state->icount;

	/* The implementation is not accurate, but comes close.
     * It does not respect that the V30 will fetch two bytes
     * at once directly, but instead uses only 2 cycles instead
     * of 4. There are however only very few sources publicly
     * available and they are vague.
     */
	while (nec_state->prefetch_count<0)
	{
		nec_state->prefetch_count++;
		if (diff>nec_state->prefetch_cycles)
			diff -= nec_state->prefetch_cycles;
		else
			nec_state->icount -= nec_state->prefetch_cycles;
	}

	if (nec_state->prefetch_reset)
	{
		nec_state->prefetch_count = 0;
		nec_state->prefetch_reset = 0;
		return;
	}

	while (diff>=nec_state->prefetch_cycles && nec_state->prefetch_count < nec_state->prefetch_size)
	{
		diff -= nec_state->prefetch_cycles;
		nec_state->prefetch_count++;
	}

}

NEC_INLINE UINT8 fetch(v25_state_t *nec_state)
{
	prefetch(nec_state);
	return cpu_readop_arg(((Sreg(PS)<<4)+nec_state->ip++) ^ nec_state->fetch_xor);
}

NEC_INLINE UINT16 fetchword(v25_state_t *nec_state)
{
	UINT16 r = FETCH();
	r |= (FETCH()<<8);
	return r;
}

#define nec_state_t v25_state_t

#include "v25instr.h"
#include "necmacro.h"
#include "necea.h"
#include "necmodrm.h"

static UINT8 parity_table[256];

static UINT8 fetchop(v25_state_t *nec_state)
{
	UINT8 ret;

	prefetch(nec_state);
	ret = cpu_readop(((Sreg(PS)<<4)+nec_state->ip++) ^ nec_state->fetch_xor);

	if (nec_state->MF == 0)
		if (nec_state->decode)
		{
			ret = nec_state->decode[ret];
		}
	return ret;
}


void v25_open(int cpu)
{
	sChipsPtr = &sChips[cpu];
}

void v25_close()
{
	sChipsPtr = NULL;
}


/***************************************************************************/

int v25_reset()
{
	v25_state_t *nec_state = sChipsPtr;
	int tmp;

	nec_state->ip = 0;
	nec_state->IBRK = 1;
	nec_state->F0 = 0;
	nec_state->F1 = 0;
	nec_state->TF = 0;
	nec_state->IF = 0;
	nec_state->DF = 0;
	nec_state->SignVal = 0;
	nec_state->AuxVal = 0;
	nec_state->OverVal = 0;
	nec_state->ZeroVal = 1;
	nec_state->CarryVal = 0;
	nec_state->ParityVal = 1;
	nec_state->pending_irq = 0;
	nec_state->unmasked_irq = INT_IRQ | NMI_IRQ;
	nec_state->bankswitch_irq = 0;
	nec_state->priority_inttu = 7;
	nec_state->priority_intd = 7;
	nec_state->priority_intp = 7;
	nec_state->priority_ints0 = 7;
	nec_state->priority_ints1 = 7;
	nec_state->IRQS = nec_state->ISPR = 0;
	nec_state->nmi_state = 0;
	nec_state->irq_state = 0;
	nec_state->poll_state = 1;
	nec_state->intp_state[0] = 0;
	nec_state->intp_state[1] = 0;
	nec_state->intp_state[2] = 0;
	nec_state->halted = 0;
	nec_state->vector = 0xff; // default
	nec_state->cycles_total = 0;

	nec_state->TM0 = nec_state->MD0 = nec_state->TM1 = nec_state->MD1 = 0;
	nec_state->TMC0 = nec_state->TMC1 = 0;

	nec_state->RAMEN = 1;
	nec_state->TB = 20;
	nec_state->PCK = 8;
	nec_state->IDB = 0xFFE00;

	memset (nec_state->timer_enabled, 0, sizeof(char) * 4);

	tmp = nec_state->PCK << nec_state->TB;
	add_timer(nec_state, 3, tmp, INTTB, 1);

	SetRB(7);
	Sreg(PS) = 0xffff;
	Sreg(SS_) = 0;
	Sreg(DS0) = 0;
	Sreg(DS1) = 0;

	CHANGE_PC;

	return 0;
}

static void nec_interrupt(v25_state_t *nec_state, unsigned int_num, V25_INTSOURCES source)
{
	UINT32 dest_seg, dest_off;

	i_pushf(nec_state);
	nec_state->TF = nec_state->IF = 0;
	nec_state->MF = nec_state->mode_state;

	switch(source)
	{
		case BRKN:	/* force native mode */
			nec_state->MF = 1;
			break;
		case BRKS:	/* force secure mode */
			if (nec_state->decode)
				nec_state->MF = 0;
//			else
//				logerror("%06x: BRKS executed with no decryption table\n",PC(nec_state));
			break;
		case INT_IRQ:	/* get vector */
			int_num = nec_state->vector; //(*nec_state->irq_callback)(0);
			break;
		default:
			break;
	}

	dest_off = read_mem_word(int_num*4);
 	dest_seg = read_mem_word(int_num*4+2);

	PUSH(Sreg(PS));
	PUSH(nec_state->ip);
	nec_state->ip = (WORD)dest_off;
	Sreg(PS) = (WORD)dest_seg;
	CHANGE_PC;
}

static void nec_bankswitch(v25_state_t *nec_state, unsigned bank_num)
{
	int tmp = CompressFlags();

	nec_state->TF = nec_state->IF = 0;
	nec_state->MF = nec_state->mode_state;

	SetRB(bank_num);

	Wreg(PSW_SAVE) = tmp;
	Wreg(PC_SAVE) = nec_state->ip;
	nec_state->ip = Wreg(VECTOR_PC);
	CHANGE_PC;
}

static void nec_trap(v25_state_t *nec_state)
{
	nec_instruction[fetchop(nec_state)](nec_state);
	nec_interrupt(nec_state, NEC_TRAP_VECTOR, BRK);
}

#define INTERRUPT(source, vector, priority) \
	if(pending & (source)) {				\
		nec_state->IRQS = vector;				\
		nec_state->ISPR |= (1 << (priority));	\
		nec_state->pending_irq &= ~(source);	\
		if(nec_state->bankswitch_irq & (source))	\
			nec_bankswitch(nec_state, priority);	\
		else									\
			nec_interrupt(nec_state, vector, source);	\
		break;	/* break out of loop */	\
	}

/* interrupt sources subject to priority control */
#define SOURCES	(INTTU0 | INTTU1 | INTTU2 | INTD0 | INTD1 | INTP0 | INTP1 | INTP2 \
				| INTSER0 | INTSR0 | INTST0 | INTSER1 | INTSR1 | INTST1 | INTTB)

static void external_int(v25_state_t *nec_state)
{
	int pending = nec_state->pending_irq & nec_state->unmasked_irq;

	if (pending & NMI_IRQ)
	{
		nec_interrupt(nec_state, NEC_NMI_VECTOR, NMI_IRQ);
		nec_state->pending_irq &= ~NMI_IRQ;
	}
	else if (pending & SOURCES)
	{
		for(int i = 0; i < 8; i++)
		{
			if (nec_state->ISPR & (1 << i)) break;

			if (nec_state->priority_inttu == i)
			{
				INTERRUPT(INTTU0, NEC_INTTU0_VECTOR, i)
				INTERRUPT(INTTU1, NEC_INTTU1_VECTOR, i)
				INTERRUPT(INTTU2, NEC_INTTU2_VECTOR, i)
			}

			if (nec_state->priority_intd == i)
			{
				INTERRUPT(INTD0, NEC_INTD0_VECTOR, i)
				INTERRUPT(INTD1, NEC_INTD1_VECTOR, i)
			}

			if (nec_state->priority_intp == i)
			{
				INTERRUPT(INTP0, NEC_INTP0_VECTOR, i)
				INTERRUPT(INTP1, NEC_INTP1_VECTOR, i)
				INTERRUPT(INTP2, NEC_INTP2_VECTOR, i)
			}

			if (nec_state->priority_ints0 == i)
			{
				INTERRUPT(INTSER0, NEC_INTSER0_VECTOR, i)
				INTERRUPT(INTSR0, NEC_INTSR0_VECTOR, i)
				INTERRUPT(INTST0, NEC_INTST0_VECTOR, i)
			}

			if (nec_state->priority_ints1 == i)
			{
				INTERRUPT(INTSER1, NEC_INTSER1_VECTOR, i)
				INTERRUPT(INTSR1, NEC_INTSR1_VECTOR, i)
				INTERRUPT(INTST1, NEC_INTST1_VECTOR, i)
			}

			if (i == 7)
				INTERRUPT(INTTB, NEC_INTTB_VECTOR, 7)
		}
	}
	else if (pending & INT_IRQ)
	{
		/* the actual vector is retrieved after pushing flags */
		/* and clearing the IF */
		nec_interrupt(nec_state, (UINT32)-1, INT_IRQ);
		nec_state->irq_state = CLEAR_LINE;
		nec_state->pending_irq &= ~INT_IRQ;
	}
}

/****************************************************************************/
/*                             OPCODES                                      */
/****************************************************************************/

#include "necinstr.c"
#include "v25instr.c"

/*****************************************************************************/

void v25_set_irq_line_and_vector(int irqline, int vector, int state)
{
	v25_state_t *nec_state = sChipsPtr;

	switch (irqline)
	{
		case 0:
			nec_state->vector = vector;
			nec_state->irq_state = state;
			if (state == CLEAR_LINE)
				nec_state->pending_irq &= ~INT_IRQ;
			else
			{
				nec_state->pending_irq |= INT_IRQ;
				nec_state->halted = 0;;
			}
			break;
		case INPUT_LINE_NMI:
			nec_state->vector = vector;
			if (nec_state->nmi_state == (unsigned int)state) return;
			nec_state->nmi_state = state;
			if (state != CLEAR_LINE)
			{
				nec_state->pending_irq |= NMI_IRQ;
				nec_state->halted = 0;
			}
			break;
		case NEC_INPUT_LINE_INTP0:
		case NEC_INPUT_LINE_INTP1:
		case NEC_INPUT_LINE_INTP2:
			nec_state->vector = vector;
			irqline -= NEC_INPUT_LINE_INTP0;
			if (nec_state->intp_state[irqline] == (unsigned int)state) return;
			nec_state->intp_state[irqline] = state;
			if (state != CLEAR_LINE)
				nec_state->pending_irq |= (INTP0 << irqline);
			break;
		case NEC_INPUT_LINE_POLL:
			nec_state->vector = vector;
			nec_state->poll_state = state;
			break;
	}
}

void v25_common_init(int)
{
	v25_state_t *nec_state = sChipsPtr;

	unsigned int i, j, c;

	static const V25_WREGS wreg_name[8]={ AW, CW, DW, BW, SP, BP, IX, IY };
	static const V25_BREGS breg_name[8]={ AL, CL, DL, BL, AH, CH, DH, BH };

	for (i = 0; i < 256; i++)
	{
		for (j = i, c = 0; j > 0; j >>= 1)
			if (j & 1) c++;
		parity_table[i] = !(c & 1);
	}

	for (i = 0; i < 256; i++)
	{
		Mod_RM.reg.b[i] = breg_name[(i & 0x38) >> 3];
		Mod_RM.reg.w[i] = wreg_name[(i & 0x38) >> 3];
	}

	for (i = 0xc0; i < 0x100; i++)
	{
		Mod_RM.RM.w[i] = wreg_name[i & 7];
		Mod_RM.RM.b[i] = breg_name[i & 7];
	}

	memset(nec_state, 0, sizeof(*nec_state));

	nec_state->decode = NULL;
}

void v25_set_decode(unsigned char *table)
{
	sChipsPtr->decode = table;
	sChipsPtr->mode_state = sChipsPtr->MF = (table != NULL) ? 0 : 1;
}

unsigned int v25_total_cycles()
{
	return sChipsPtr->cycles_total + (sChipsPtr->cycles_remaining - sChipsPtr->icount);
}

void v25_new_frame()
{
	for (int i = 0; i < 4; i++) {
		nec_state_t *nec_state = &sChips[i];
		nec_state->cycles_total = 0;
	}
}

int v25_execute(int cycles)
{
	v25_state_t *nec_state = sChipsPtr;
	int prev_ICount;

	int pending = nec_state->pending_irq & nec_state->unmasked_irq;

	if (nec_state->halted && pending)
	{
		for(int i = 0; i < 8; i++)
		{
			if (nec_state->ISPR & (1 << i)) break;

			if (nec_state->priority_inttu == i && (pending & (INTTU0|INTTU1|INTTU2)))
				nec_state->halted = 0;

			if (nec_state->priority_intd == i && (pending & (INTD0|INTD1)))
				nec_state->halted = 0;

			if (nec_state->priority_intp == i && (pending & (INTP0|INTP1|INTP2)))
				nec_state->halted = 0;

			if (nec_state->priority_ints0 == i && (pending & (INTSER0|INTSR0|INTST0)))
				nec_state->halted = 0;

			if (nec_state->priority_ints1 == i && (pending & (INTSER1|INTSR1|INTST1)))
				nec_state->halted = 0;

			if (i == 7 && (pending & INTTB))
				nec_state->halted = 0;
		}
	}

	if (nec_state->halted)
	{
		nec_state->icount = 0;
		return 0;
	}

	nec_state->icount = cycles;
	nec_state->cycles_remaining = cycles;
	nec_state->stop_run = 0;

	while(nec_state->icount>0 && !nec_state->stop_run) {
		/* Dispatch IRQ */
		if (nec_state->no_interrupt==0 && (nec_state->pending_irq & nec_state->unmasked_irq))
		{
			if (nec_state->pending_irq & NMI_IRQ)
				external_int(nec_state);
			else if (nec_state->IF)
				external_int(nec_state);
		}

		/* No interrupt allowed between last instruction and this one */
		if (nec_state->no_interrupt)
			nec_state->no_interrupt--;

		prev_ICount = nec_state->icount;
		nec_instruction[fetchop(nec_state)](nec_state);
		do_prefetch(nec_state, prev_ICount);

		for (int i = 0; i < 4; i++) { // timers!
			if (nec_state->timer_enabled[i]) {
				nec_state->timer_cycles_until_trigger[i] -= prev_ICount - nec_state->icount;

				if (nec_state->timer_cycles_until_trigger[i] <= 0) {
					if (nec_state->timer_flags[i]) {	// periodic
						nec_state->timer_cycles_until_trigger[i] = nec_state->timer_cycles_period[i];
					} else {				// oneshot
						nec_state->timer_enabled[i] = 0; // disabled
					}

					v25_timer_callback(nec_state->timer_param[i]);
				}
			}
		}
	}

	cycles = cycles - nec_state->icount;
	nec_state->cycles_total += cycles;
	nec_state->icount = nec_state->cycles_remaining = 0;

	return cycles;
}

void v25Init(int cpu, int type, int clock)
{
	sChipsPtr = &sChips[cpu];
	v25_state_t *nec_state = sChipsPtr;

	v25_common_init(cpu);

	nec_state->clock = clock; // not divided!

	switch (type)
	{
		case V20_TYPE: // v25
		{
			nec_state->fetch_xor = 0;
			nec_state->chip_type=V20_TYPE;
			nec_state->prefetch_size = 4;		/* 3 words */
			nec_state->prefetch_cycles = 4;		/* four cycles per byte */
		}
		break;

		case V30_TYPE: // v35
		{
			nec_state->fetch_xor = 0;
			nec_state->chip_type=V30_TYPE;
			nec_state->prefetch_size = 6;		/* 3 words */
			nec_state->prefetch_cycles = 2;		/* two cycles per byte / four per word */
		}
		break;
	}
}

void v25RunEnd()
{
	sChipsPtr->stop_run = 1;
}

void v25Idle(int cycles)
{
	sChipsPtr->cycles_total += cycles;
}

int v25GetPC(int n)
{
	if (n == -1) { // current cpu
		return ((sChipsPtr->ram.w[sChipsPtr->RBW + (PS)]<<4) + sChipsPtr->ip);
	} else {
		v25_state_t *nec_state = &sChips[n];
		return ((nec_state->ram.w[nec_state->RBW + (PS)]<<4) + nec_state->ip);
	}
}

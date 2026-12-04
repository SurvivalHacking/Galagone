// ============================================================================
// cpus/nec/nec.cpp — core NEC V20/V30/V33, portato da FBNeo (src/cpu/nec/nec.cpp,
// a sua volta da MAME). Vedi nec.h per cosa e' stato tolto e perche'.
//
// ⛔ NON compilare questo file da solo: Arduino IDE compila solo i sorgenti
//    nella cartella dello sketch. Lo tira dentro `nec_core.cpp` in radice, che
//    e' anche il posto dove sta il #pragma di ottimizzazione.
// ============================================================================

// --- cio' che serviva da burnint.h / driver.h / nec_intf.h, e nient'altro ---
#include <string.h>
#include "../../mamedef.h"      // UINT8/16/32, INT8/16/32
#include "nec.h"                // API pubblica + le sei funzioni di bus
// ⛔⛔ PROVATO E REVOCATO (2026-08-13): le sei funzioni di bus rese `static
// inline` in un `nec_bus_inline.h`. Sulla carta era ovvia — 93.717 accessi per
// quadro, cioe' **5,6 milioni di chiamate al secondo**, e l'assembler del target
// confermava **657 `call cpu_*` -> 0**. Sul device la CPU e' passata da 19,0 a
// 19,6 ms: **nessun guadagno**, e i quadri erano identici byte per byte, quindi
// non era un errore di trascrizione. La spiegazione piu' probabile e' che
// l'inlining gonfiava il core del 14% (16.877 -> 19.294 istruzioni, +4,8 KB
// replicati in ~660 punti) e un interprete che non sta piu' nella cache delle
// istruzioni perde piu' di quanto risparmia in chiamate.
// 👉 Stessa famiglia della ROM in RAM interna di Bubble Bobble
// ([[feedback_ottimizzare_contando_accessi]]): un conto giusto sul modello
// sbagliato. NON rifarla senza prima misurare la cache istruzioni del P4.

// Il core legge i registri a 8 bit come meta' di quelli a 16 (necpriv.h sceglie
// l'ordine dei nibble in base a questo). ESP32-P4 (RISC-V) e i PC su cui gira
// l'harness sono tutti little-endian.
#ifndef LSB_FIRST
#define LSB_FIRST 1
#endif
#define INPUT_LINE_NMI	0x20 // nmi

#define NEC_INLINE
#define NEC_CPU_CPP

static NEC_INLINE void write_mem_word(unsigned int a, unsigned short d)
{
	cpu_writemem20((a),(unsigned char)(d));
	cpu_writemem20((a)+1,(d)>>8);
}

static NEC_INLINE void write_port_word(unsigned int a, unsigned short d)
{
	cpu_writeport((a),(unsigned char)(d));
	cpu_writeport((a)+1,(d)>>8);
}

typedef UINT8 BOOLEAN;
typedef UINT8 BYTE;
typedef UINT16 WORD;
typedef UINT32 DWORD;

#include "necpriv.h"

static nec_state_t sChips[4]; // 4 cpus should be plenty!
static nec_state_t *sChipsPtr;

NEC_INLINE void prefetch(nec_state_t *nec_state)
{
	nec_state->prefetch_count--;
}

static void do_prefetch(nec_state_t *nec_state, int previous_ICount)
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

NEC_INLINE UINT8 fetch(nec_state_t *nec_state)
{
	prefetch(nec_state);
	return cpu_readop_arg(((Sreg(PS)<<4)+nec_state->ip++) ^ nec_state->fetch_xor); // ^ fetch_xor?
}

NEC_INLINE UINT16 fetchword(nec_state_t *nec_state)
{
	UINT16 r = FETCH();
	r |= (FETCH()<<8);
	return r;
}

#include "necinstr.h"
#include "necmacro.h"
#include "necea.h"
#include "necmodrm.h"

static UINT8 parity_table[256];

static UINT8 fetchop(nec_state_t *nec_state)
{
	prefetch(nec_state);
	return cpu_readop(((Sreg(PS)<<4)+nec_state->ip++) ^ nec_state->fetch_xor);
}


/***************************************************************************/

void nec_set_vector_callback(UINT8 (*cb)())
{
	nec_state_t *nec_state = sChipsPtr;

	nec_state->getvector_cb = cb;
}

int nec_reset()
{
	nec_state_t *nec_state = sChipsPtr;

	memset( &nec_state->regs.w, 0, sizeof(nec_state->regs.w));

	nec_state->ip = 0;
	nec_state->TF = 0;
	nec_state->IF = 0;
	nec_state->DF = 0;
	nec_state->MF = 1;	// brkem should set to 0 when implemented
	nec_state->SignVal = 0;
	nec_state->AuxVal = 0;
	nec_state->OverVal = 0;
	nec_state->ZeroVal = 1;
	nec_state->CarryVal = 0;
	nec_state->ParityVal = 1;
	nec_state->pending_irq = 0;
	nec_state->nmi_state = 0;
	nec_state->irq_state = 0;
	nec_state->poll_state = 1;
	nec_state->halted = 0;
	nec_state->cycles_total = 0;
	nec_state->cycles_remaining = 0;
	nec_state->vector = 0xff; //default vector

	Sreg(PS) = 0xffff;
	Sreg(SS_) = 0;
	Sreg(DS0) = 0;
	Sreg(DS1) = 0;

	CHANGE_PC;

	return 0;
}

static void nec_interrupt(nec_state_t *nec_state, unsigned int_num, INTSOURCES source)
{
	UINT32 dest_seg, dest_off;

	i_pushf(nec_state);
	nec_state->TF = nec_state->IF = 0;

	if (source == INT_IRQ) {	/* get vector */
		int_num = (nec_state->getvector_cb) ? nec_state->getvector_cb() : nec_state->vector;
	}

	dest_off = read_mem_word(int_num*4);
	dest_seg = read_mem_word(int_num*4+2);

	PUSH(Sreg(PS));
	PUSH(nec_state->ip);
	nec_state->ip = (WORD)dest_off;
	Sreg(PS) = (WORD)dest_seg;
	CHANGE_PC;
}

static void nec_trap(nec_state_t *nec_state)
{
	nec_instruction[fetchop(nec_state)](nec_state);
	nec_interrupt(nec_state, NEC_TRAP_VECTOR, BRK);
}

static void external_int(nec_state_t *nec_state)
{
	if (nec_state->pending_irq & NMI_IRQ)
	{
		nec_interrupt(nec_state, NEC_NMI_VECTOR, NMI_IRQ);
		nec_state->pending_irq &= ~NMI_IRQ;
	}
	else if (nec_state->pending_irq)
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

/*****************************************************************************/

void nec_set_irq_line(int state) // for use with vector callback
{
	nec_state_t *nec_state = sChipsPtr;

	nec_state->irq_state = state;
	if (state == CLEAR_LINE)
		nec_state->pending_irq &= ~INT_IRQ;
	else
	{
		nec_state->pending_irq |= INT_IRQ;
		nec_state->halted = 0;
	}
}

void nec_set_irq_line_and_vector(int irqline, int vector, int state)
{
	nec_state_t *nec_state = sChipsPtr;

	switch (irqline)
	{
		case 0:
			nec_state->irq_state = state;
			if (state == CLEAR_LINE)
				nec_state->pending_irq &= ~INT_IRQ;
			else
			{
				nec_state->vector = vector;
				nec_state->pending_irq |= INT_IRQ;
				nec_state->halted = 0;
			}
			break;
		case INPUT_LINE_NMI:
			if (nec_state->nmi_state == (unsigned int)state) return;
		    	nec_state->nmi_state = state;
			if (state != CLEAR_LINE)
			{
				nec_state->vector = vector;
				nec_state->pending_irq |= NMI_IRQ;
				nec_state->halted = 0;
			}
			break;
		case NEC_INPUT_LINE_POLL:
			nec_state->vector = vector;
			nec_state->poll_state = state;
			break;
	}
}

void nec_init(int cpu)
{
	nec_state_t *nec_state = &sChips[cpu];

	unsigned int i, j, c;

	static const WREGS wreg_name[8]={ AW, CW, DW, BW, SP, BP, IX, IY };
	static const BREGS breg_name[8]={ AL, CL, DL, BL, AH, CH, DH, BH };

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
}

void necCpuOpen(int cpu)
{
	sChipsPtr = &sChips[cpu];
}

void necCpuClose()
{
	sChipsPtr = NULL;
}

unsigned int nec_total_cycles()
{
	return sChipsPtr->cycles_total + (sChipsPtr->cycles_remaining - sChipsPtr->icount);
}

void nec_new_frame()
{
	for (int i = 0; i < 4; i++) {
		nec_state_t *nec_state = &sChips[i];
		nec_state->cycles_total = 0;
	}
}

void nec_set_vector(int vector)
{
	nec_state_t *nec_state = sChipsPtr;
	nec_state->vector = vector;
}

void necRunEnd()
{
	sChipsPtr->stop_run = 1;
}

void necIdle(int cycles)
{
	sChipsPtr->cycles_total += cycles;
}

int nec_execute(int cycles)
{
	nec_state_t *nec_state = sChipsPtr;
	int prev_ICount;

	nec_state->icount = cycles;
	nec_state->cycles_remaining = cycles;
	nec_state->stop_run = 0;

	if (nec_state->halted)
	{
		nec_state->icount = 0;
		//debugger_instruction_hook(device, (Sreg(PS)<<4) + nec_state->ip);
		return cycles;
	}

	while((nec_state->icount>0) && (!nec_state->stop_run)) {
		/* Dispatch IRQ */
		if (nec_state->pending_irq && nec_state->no_interrupt==0)
		{
			if (nec_state->pending_irq & NMI_IRQ)
				external_int(nec_state);
			else if (nec_state->IF)
				external_int(nec_state);
		}

		/* No interrupt allowed between last instruction and this one */
		if (nec_state->no_interrupt)
			nec_state->no_interrupt--;

		//debugger_instruction_hook(device, (Sreg(PS)<<4) + nec_state->ip);
		prev_ICount = nec_state->icount;
		nec_instruction[fetchop(nec_state)](nec_state);
		do_prefetch(nec_state, prev_ICount);
	}

	cycles = cycles - nec_state->icount;
	nec_state->cycles_total += cycles;
	nec_state->cycles_remaining = nec_state->icount = 0;

	return cycles;
}

void necInit(int cpu, int type)
{
	nec_state_t *nec_state = &sChips[cpu];

	nec_init(cpu);

	switch (type)
	{
		case i86_TYPE:
		{
			// (qui FBNeo stampava una riga di diagnostica: in questo progetto
			//  non c'e' console. Ramo mai percorso: Raiden apre le due CPU
			//  con V30_TYPE.)
			nec_state->i86_neg = 1;
			// fallthrough to V20_TYPE
		}
		case V20_TYPE:
		{
			nec_state->fetch_xor = 0;
			nec_state->chip_type=V20_TYPE;
			nec_state->prefetch_size = 4;		/* 3 words */
			nec_state->prefetch_cycles = 4;		/* four cycles per byte */
		}
		break;

		case V30_TYPE:
		{
			nec_state->fetch_xor = 0;
			nec_state->chip_type=V30_TYPE;
			nec_state->prefetch_size = 6;		/* 3 words */
			nec_state->prefetch_cycles = 2;		/* two cycles per byte / four per word */
		}
		break;

		case V33_TYPE:
		{
			nec_state->fetch_xor = 0;
			nec_state->chip_type=V33_TYPE;
			nec_state->prefetch_size = 6;
			/* FIXME: Need information about prefetch size and cycles for V33.
		         * complete guess below, nbbatman will not work
		         * properly without. */
			nec_state->prefetch_cycles = 1;		/* two cycles per byte / four per word */
		}
		break;
	}
}

int necGetPC(int n)
{
	if (n == -1) { // current cpu
		return ((sChipsPtr->sregs[PS]<<4) + sChipsPtr->ip);
	} else {
		nec_state_t *nec_state = &sChips[n];
		return ((nec_state->sregs[PS]<<4) + nec_state->ip);
	}
}

/*
 * hd63701.c - Hitachi HD63701V0 CPU core, transcribed from MAME
 * (src/devices/cpu/m6800/m6800.cpp, 6800ops.hxx, m6801.cpp; BSD-3-Clause,
 * copyright-holders Aaron Giles).  See hd63701.h for the memory map.
 *
 * Every opcode case is tagged with the MAME OP_HANDLER it transcribes.
 * Call structure mirrors MAME: execute_run -> execute_one -> handler ->
 * increment_counter -> check_timer_event -> check_irq2 -> enter_interrupt.
 */
#include "hd63701.h"
#include <string.h>

/* ------------------------------------------------------------------------ */
/* constants (m6801.cpp)                                                    */
/* ------------------------------------------------------------------------ */
#define TCSR_OLVL 0x01
#define TCSR_IEDG 0x02
#define TCSR_ETOI 0x04
#define TCSR_EOCI 0x08
#define TCSR_EICI 0x10
#define TCSR_TOF  0x20
#define TCSR_OCF  0x40
#define TCSR_ICF  0x80

#define TRCSR_RDRF 0x80
#define TRCSR_ORFE 0x40
#define TRCSR_TDRE 0x20
#define TRCSR_RIE  0x10
#define TRCSR_RE   0x08
#define TRCSR_TIE  0x04
#define TRCSR_TE   0x02

#define P3CSR_LE         0x08
#define P3CSR_OSS        0x10
#define P3CSR_IS3_ENABLE 0x40
#define P3CSR_IS3_FLAG   0x80

/* m6801.cpp: cycles_63701[]  (XX = 4) */
#define XX 4
static const uint8_t h63_cycles[256] =
{
	/* 0  1  2  3  4  5  6  7  8  9  A  B  C  D  E  F */
	  XX, 1,XX,XX, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, /*0*/
	   1, 1,XX,XX,XX,XX, 1, 1, 2, 2, 4, 1,XX,XX,XX,XX, /*1*/
	   3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, /*2*/
	   1, 1, 3, 3, 1, 1, 4, 4, 4, 5, 1,10, 5, 7, 9,12, /*3*/
	   1,XX,XX, 1, 1,XX, 1, 1, 1, 1, 1,XX, 1, 1,XX, 1, /*4*/
	   1,XX,XX, 1, 1,XX, 1, 1, 1, 1, 1,XX, 1, 1,XX, 1, /*5*/
	   6, 7, 7, 6, 6, 7, 6, 6, 6, 6, 6, 5, 6, 4, 3, 5, /*6*/
	   6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 4, 6, 4, 3, 5, /*7*/
	   2, 2, 2, 3, 2, 2, 2,XX, 2, 2, 2, 2, 3, 5, 3,XX, /*8*/
	   3, 3, 3, 4, 3, 3, 3, 3, 3, 3, 3, 3, 4, 5, 4, 4, /*9*/
	   4, 4, 4, 5, 4, 4, 4, 4, 4, 4, 4, 4, 5, 5, 5, 5, /*A*/
	   4, 4, 4, 5, 4, 4, 4, 4, 4, 4, 4, 4, 5, 6, 5, 5, /*B*/
	   2, 2, 2, 3, 2, 2, 2,XX, 2, 2, 2, 2, 3,XX, 3,XX, /*C*/
	   3, 3, 3, 4, 3, 3, 3, 3, 3, 3, 3, 3, 4, 4, 4, 4, /*D*/
	   4, 4, 4, 5, 4, 4, 4, 4, 4, 4, 4, 4, 5, 5, 5, 5, /*E*/
	   4, 4, 4, 5, 4, 4, 4, 4, 4, 4, 4, 4, 5, 5, 5, 5  /*F*/
};
#undef XX

/* ------------------------------------------------------------------------ */
/* PAIR helpers: MAME's u32 PAIR, w.l = low 16, w.h = high 16                */
/* ------------------------------------------------------------------------ */
#define LO16(v)  ((uint16_t)((v) & 0xffff))
#define HI16(v)  ((uint16_t)((v) >> 16))
static inline void set_lo16(uint32_t *v, uint16_t w) { *v = (*v & 0xffff0000u) | w; }
static inline void set_hi16(uint32_t *v, uint16_t w) { *v = (*v & 0x0000ffffu) | ((uint32_t)w << 16); }

/* forward */
static void execute_one(h63_state *s);
static void check_irq_lines(h63_state *s);
static void check_irq2(h63_state *s);
static void increment_counter(h63_state *s, int amount);

/* ------------------------------------------------------------------------ */
/* internal register file (m6801.cpp "internal registers")                  */
/* ------------------------------------------------------------------------ */
static uint8_t in_port(h63_state *s, int idx)
{
	return s->port_read ? s->port_read(s->ctx, idx + 1) : 0xff;
}
static void out_port(h63_state *s, int idx, uint8_t v)
{
	if (s->port_write) s->port_write(s->ctx, idx + 1, v);
}
static void out_port_std(h63_state *s, int idx)
{
	out_port(s, idx, (uint8_t)((s->port_data[idx] & s->port_ddr[idx]) | (s->port_ddr[idx] ^ 0xff)));
}

/* write_port2 */
static void write_port2(h63_state *s)
{
	uint8_t data, ddr;
	if (!s->port2_written) return;
	data = s->port_data[1];
	ddr = s->port_ddr[1] & 0x1f;
	if ((ddr != 0x1f) && ddr)
		data = (uint8_t)((s->port_data[1] & ddr) | (ddr ^ 0xff));
	if (s->trcsr & TRCSR_TE)
	{
		data = (uint8_t)((data & 0xef) | (s->tx << 4));
		ddr |= 0x10;
	}
	data &= 0x1f;
	out_port(s, 1, data);
}

/* p1/p2/p3/p4 data_r: ddr==0xff -> latch, else mix */
static uint8_t port_data_r(h63_state *s, int idx)
{
	uint8_t ddr = s->port_ddr[idx];
	if (ddr == 0xff) return s->port_data[idx];
	return (uint8_t)((in_port(s, idx) & ~ddr) | (s->port_data[idx] & ddr));
}

/* set_timer_event */
static void set_timer_event(h63_state *s)
{
	s->timer_next = (s->output_compare < s->timer_over) ? s->output_compare : s->timer_over;
}

/* modified_counters */
static void modified_counters(h63_state *s)
{
	uint16_t cth = HI16(s->counter);
	set_hi16(&s->output_compare, (LO16(s->output_compare) >= LO16(s->counter)) ? cth : (uint16_t)(cth + 1));
	set_timer_event(s);
}

/* p3_data_r (set_os3 has no host callback here) */
static uint8_t p3_data_r(h63_state *s)
{
	uint8_t data, ddr;
	if (s->pending_isf_clear)
	{
		s->p3csr &= ~P3CSR_IS3_FLAG;
		s->pending_isf_clear = 0;
	}
	ddr = s->port_ddr[2];
	if ((s->p3csr & P3CSR_LE) || (ddr == 0xff))
		data = s->port_data[2];
	else
		data = (uint8_t)((in_port(s, 2) & ~ddr) | (s->port_data[2] & ddr));
	s->port3_latched = 0;
	return data;
}

/* returns 1 if handled internally (value in *v) */
static int internal_r(h63_state *s, uint16_t addr, uint8_t *v)
{
	switch (addr)
	{
	case 0x00: case 0x01: case 0x04: case 0x05: *v = 0xff; return 1;   /* ff_r (DDRs) */
	case 0x02: *v = port_data_r(s, 0); return 1;                        /* p1_data_r */
	case 0x03: *v = port_data_r(s, 1); return 1;                        /* p2_data_r */
	case 0x06: *v = p3_data_r(s); return 1;                             /* p3_data_r */
	case 0x07: *v = port_data_r(s, 3); return 1;                        /* p4_data_r */
	case 0x08:                                                          /* tcsr_r */
		s->pending_tcsr = 0;
		*v = s->tcsr; return 1;
	case 0x09:                                                          /* ch_r */
		if (!(s->pending_tcsr & TCSR_TOF))
			s->tcsr &= ~TCSR_TOF;
		*v = (uint8_t)(s->counter >> 8); return 1;
	case 0x0a: *v = (uint8_t)s->counter; return 1;                      /* cl_r */
	case 0x0b: *v = (uint8_t)(s->output_compare >> 8); return 1;        /* ocrh_r */
	case 0x0c: *v = (uint8_t)s->output_compare; return 1;               /* ocrl_r */
	case 0x0d:                                                          /* icrh_r */
		if (!(s->pending_tcsr & TCSR_ICF))
			s->tcsr &= ~TCSR_ICF;
		*v = (uint8_t)(s->input_capture >> 8); return 1;
	case 0x0e: *v = (uint8_t)s->input_capture; return 1;                /* icrl_r */
	case 0x0f:                                                          /* p3_csr_r */
		if (s->p3csr & P3CSR_IS3_FLAG)
			s->pending_isf_clear = 1;
		*v = s->p3csr; return 1;
	case 0x10: *v = s->rmcr; return 1;                                  /* sci_rmcr_r */
	case 0x11:                                                          /* sci_trcsr_r */
		if (s->trcsr & TRCSR_TDRE) s->trcsr_read_tdre = 1;
		if (s->trcsr & TRCSR_ORFE) s->trcsr_read_orfe = 1;
		if (s->trcsr & TRCSR_RDRF) s->trcsr_read_rdrf = 1;
		*v = s->trcsr; return 1;
	case 0x12:                                                          /* sci_rdr_r */
		if (s->trcsr_read_orfe) { s->trcsr_read_orfe = 0; s->trcsr &= ~TRCSR_ORFE; }
		if (s->trcsr_read_rdrf) { s->trcsr_read_rdrf = 0; s->trcsr &= ~TRCSR_RDRF; }
		*v = s->rdr; return 1;
	case 0x13: return 0;                                                /* write-only: external */
	case 0x14: *v = (uint8_t)(s->ram_ctrl | 0x3f); return 1;            /* rcr_r */
	default: return 0;
	}
}

static int internal_w(h63_state *s, uint16_t addr, uint8_t data)
{
	switch (addr)
	{
	case 0x00: case 0x04: case 0x05:                    /* p1_ddr_w / p3_ddr_w / p4_ddr_w */
	{
		int idx = (addr == 0x00) ? 0 : (addr == 0x04) ? 2 : 3;
		if (s->port_ddr[idx] != data)
		{
			s->port_ddr[idx] = data;
			out_port_std(s, idx);
		}
		return 1;
	}
	case 0x01:                                          /* p2_ddr_w */
		if (s->port_ddr[1] != data)
		{
			s->port_ddr[1] = data;
			write_port2(s);
		}
		return 1;
	case 0x02:                                          /* p1_data_w */
		s->port_data[0] = data;
		out_port_std(s, 0);
		return 1;
	case 0x03:                                          /* p2_data_w */
		s->port_data[1] = data;
		s->port2_written = 1;
		write_port2(s);
		return 1;
	case 0x06:                                          /* p3_data_w (os3 not exported) */
		if (s->pending_isf_clear)
		{
			s->p3csr &= ~P3CSR_IS3_FLAG;
			s->pending_isf_clear = 0;
		}
		s->port_data[2] = data;
		out_port_std(s, 2);
		return 1;
	case 0x07:                                          /* p4_data_w */
		s->port_data[3] = data;
		out_port_std(s, 3);
		return 1;
	case 0x08:                                          /* tcsr_w */
		data &= 0x1f;
		s->tcsr = (uint8_t)(data | (s->tcsr & 0xe0));
		s->pending_tcsr &= s->tcsr;
		check_irq2(s);
		return 1;
	case 0x09:                                          /* ch_w */
		s->latch09 = data;   /* 6301 only */
		set_lo16(&s->counter, 0xfff8);
		set_hi16(&s->timer_over, HI16(s->counter));
		modified_counters(s);
		return 1;
	case 0x0a:                                          /* cl_w */
		set_lo16(&s->counter, (uint16_t)((s->latch09 << 8) | data));
		set_hi16(&s->timer_over, HI16(s->counter));
		modified_counters(s);
		return 1;
	case 0x0b:                                          /* ocrh_w */
		if (!(s->pending_tcsr & TCSR_OCF))
			s->tcsr &= ~TCSR_OCF;
		if ((uint8_t)(s->output_compare >> 8) != data)
		{
			s->output_compare = (s->output_compare & 0xffff00ffu) | ((uint32_t)data << 8);
			modified_counters(s);
		}
		return 1;
	case 0x0c:                                          /* ocrl_w */
		if (!(s->pending_tcsr & TCSR_OCF))
			s->tcsr &= ~TCSR_OCF;
		if ((uint8_t)s->output_compare != data)
		{
			s->output_compare = (s->output_compare & 0xffffff00u) | data;
			modified_counters(s);
		}
		return 1;
	case 0x0d: case 0x0e: case 0x12: return 0;          /* read-only: external */
	case 0x0f:                                          /* p3_csr_w */
		s->p3csr = (uint8_t)((s->p3csr & P3CSR_IS3_FLAG) | (data & ~P3CSR_IS3_FLAG));
		check_irq2(s);
		return 1;
	case 0x10:                                          /* sci_rmcr_w -> set_rmcr (no SCI clock) */
		s->rmcr = data;
		return 1;
	case 0x11:                                          /* sci_trcsr_w */
		if ((data & TRCSR_TE) && !(s->trcsr & TRCSR_TE))
			s->tx = 1;
		s->trcsr = (uint8_t)((s->trcsr & 0xe0) | (data & 0x1f));
		return 1;
	case 0x13:                                          /* sci_tdr_w */
		if (s->trcsr_read_tdre)
		{
			s->trcsr_read_tdre = 0;
			s->trcsr &= ~TRCSR_TDRE;
		}
		s->tdr = data;
		return 1;
	case 0x14:                                          /* rcr_w */
		s->ram_ctrl = data;
		return 1;
	default: return 0;
	}
}

/* ------------------------------------------------------------------------ */
/* memory (RM / WM / RM16 / WM16)                                           */
/* ------------------------------------------------------------------------ */
static inline uint8_t RM(h63_state *s, uint16_t addr)
{
	if (addr < 0x0100)
	{
		if (addr >= 0x0080) return s->ram[addr - 0x80];
		if (addr <= 0x0014)
		{
			uint8_t v;
			if (internal_r(s, addr, &v)) return v;
		}
	}
	return s->read(s->ctx, addr);
}

static inline void WM(h63_state *s, uint16_t addr, uint8_t v)
{
	if (addr < 0x0100)
	{
		if (addr >= 0x0080) { s->ram[addr - 0x80] = v; return; }
		if (addr <= 0x0014 && internal_w(s, addr, v)) return;
	}
	s->write(s->ctx, addr, v);
}

static inline uint16_t RM16(h63_state *s, uint16_t addr)
{
	uint16_t r = (uint16_t)(RM(s, addr) << 8);
	return (uint16_t)(r | RM(s, (uint16_t)(addr + 1)));
}

static inline void WM16(h63_state *s, uint16_t addr, uint16_t w)
{
	WM(s, addr, (uint8_t)(w >> 8));
	WM(s, (uint16_t)(addr + 1), (uint8_t)w);
}

/* ------------------------------------------------------------------------ */
/* register / flag macros (local re-statements of m6800.cpp)                */
/* ------------------------------------------------------------------------ */
#define PC  s->pc
#define S   s->s
#define X   s->x
#define A   s->a
#define B   s->b
#define CC  s->cc
#define GETD()   ((uint16_t)((s->a << 8) | s->b))
#define SETD(v)  do { uint16_t _d = (uint16_t)(v); s->a = (uint8_t)(_d >> 8); s->b = (uint8_t)_d; } while (0)

#define CLR_HNZVC   CC &= 0xd0
#define CLR_NZV     CC &= 0xf1
#define CLR_NZVC    CC &= 0xf0
#define CLR_Z       CC &= 0xfb
#define CLR_C       CC &= 0xfe

#define SEC CC |= 0x01
#define CLC CC &= 0xfe
#define SEZ CC |= 0x04
#define SEV CC |= 0x02
#define CLV CC &= 0xfd
#define SEI CC |= 0x10
#define CLI CC &= (uint8_t)~0x10

#define SET_Z(a)        do { if (!(a)) SEZ; } while (0)
#define SET_Z8(a)       SET_Z((uint8_t)(a))
#define SET_Z16(a)      SET_Z((uint16_t)(a))
#define SET_N8(a)       CC |= (uint8_t)((((uint32_t)(a)) & 0x80) >> 4)
#define SET_N16(a)      CC |= (uint8_t)((((uint32_t)(a)) & 0x8000) >> 12)
#define SET_H(a,b,r)    CC |= (uint8_t)(((((uint32_t)(a)) ^ ((uint32_t)(b)) ^ ((uint32_t)(r))) & 0x10) << 1)
#define SET_C8(a)       CC |= (uint8_t)((((uint32_t)(a)) & 0x100) >> 8)
#define SET_C16(a)      CC |= (uint8_t)((((uint32_t)(a)) & 0x10000) >> 16)
#define SET_V8(a,b,r)   CC |= (uint8_t)(((((uint32_t)(a)) ^ ((uint32_t)(b)) ^ ((uint32_t)(r)) ^ (((uint32_t)(r)) >> 1)) & 0x80) >> 6)
#define SET_V16(a,b,r)  CC |= (uint8_t)(((((uint32_t)(a)) ^ ((uint32_t)(b)) ^ ((uint32_t)(r)) ^ (((uint32_t)(r)) >> 1)) & 0x8000) >> 14)
#define SET_NZ8(a)          do { SET_N8(a); SET_Z8(a); } while (0)
#define SET_NZ16(a)         do { SET_N16(a); SET_Z16(a); } while (0)
#define SET_FLAGS8(a,b,r)   do { SET_N8(r); SET_Z8(r); SET_V8(a,b,r); SET_C8(r); } while (0)
#define SET_FLAGS16(a,b,r)  do { SET_N16(r); SET_Z16(r); SET_V16(a,b,r); SET_C16(r); } while (0)

/* flags8i[] / flags8d[] tables, computed */
#define SET_FLAGS8I(a)  CC |= (uint8_t)((((uint8_t)(a)) == 0 ? 0x04 : 0) | ((((uint8_t)(a)) & 0x80) ? 0x08 : 0) | (((uint8_t)(a)) == 0x80 ? 0x02 : 0))
#define SET_FLAGS8D(a)  CC |= (uint8_t)((((uint8_t)(a)) == 0 ? 0x04 : 0) | ((((uint8_t)(a)) & 0x80) ? 0x08 : 0) | (((uint8_t)(a)) == 0x7f ? 0x02 : 0))

#define SIGNED(b)  ((int16_t)(int8_t)(b))
#define NXORV  ((CC & 0x08) ^ ((CC & 0x02) << 2))
#define NXORC  ((CC & 0x08) ^ ((CC & 0x01) << 3))

/* addressing */
static inline uint8_t  IMMBYTE(h63_state *s) { uint8_t v = RM(s, PC); PC++; return v; }
static inline uint16_t IMMWORD(h63_state *s) { uint16_t v = (uint16_t)(RM(s, PC) << 8); v |= RM(s, (uint16_t)(PC + 1)); PC += 2; return v; }
#define DIRECT    ea = IMMBYTE(s)
#define EXTENDED  ea = IMMWORD(s)
#define INDEXED   do { ea = (uint16_t)(X + RM(s, PC)); PC++; } while (0)
#define IMM8      ea = PC++
#define IMM16     do { ea = PC; PC += 2; } while (0)

#define PUSHBYTE(v)  do { WM(s, S, (uint8_t)(v)); --S; } while (0)
#define PUSHWORD(w)  do { WM(s, S, (uint8_t)(w)); --S; WM(s, S, (uint8_t)((w) >> 8)); --S; } while (0)
#define PULLBYTE(v)  do { S++; (v) = RM(s, S); } while (0)
#define PULLWORD(w)  do { S++; (w) = (uint16_t)(RM(s, S) << 8); S++; (w) |= RM(s, S); } while (0)

#define BRANCH(f) do { uint8_t t_ = IMMBYTE(s); if (f) PC = (uint16_t)(PC + SIGNED(t_)); } while (0)

/* ------------------------------------------------------------------------ */
/* interrupts / timer (m6800.cpp + m6801.cpp)                               */
/* ------------------------------------------------------------------------ */

/* m6800_cpu_device::enter_interrupt */
static void enter_interrupt(h63_state *s, uint16_t irq_vector)
{
	int cycles_to_eat;
	if (s->wai_state & H63_WAI)
	{
		cycles_to_eat = 4;
		s->wai_state &= ~H63_WAI;
	}
	else
	{
		PUSHWORD(PC);
		PUSHWORD(X);
		PUSHBYTE(A);
		PUSHBYTE(B);
		PUSHBYTE(CC);
		cycles_to_eat = 12;
	}
	SEI;
	PC = RM16(s, irq_vector);
	increment_counter(s, cycles_to_eat);
}

/* m6801_cpu_device::take_irq2 */
static void take_irq2(h63_state *s, uint16_t irq_vector)
{
	s->wai_state &= ~H63_SLP;
	if (!(CC & 0x10))
		enter_interrupt(s, irq_vector);
}

/* m6801_cpu_device::check_irq2 (IS3, ICI, OCI, TOI, SCI) */
static void check_irq2(h63_state *s)
{
	if ((s->p3csr & (P3CSR_IS3_ENABLE | P3CSR_IS3_FLAG)) == (P3CSR_IS3_ENABLE | P3CSR_IS3_FLAG))
		take_irq2(s, 0xfff8);                                   /* IS3 */
	else if ((s->tcsr & (TCSR_EICI | TCSR_ICF)) == (TCSR_EICI | TCSR_ICF))
		take_irq2(s, 0xfff6);                                   /* ICI */
	else if ((s->tcsr & (TCSR_EOCI | TCSR_OCF)) == (TCSR_EOCI | TCSR_OCF))
		take_irq2(s, 0xfff4);                                   /* OCI */
	else if ((s->tcsr & (TCSR_ETOI | TCSR_TOF)) == (TCSR_ETOI | TCSR_TOF))
		take_irq2(s, 0xfff2);                                   /* TOI */
	else if (((s->trcsr & (TRCSR_RIE | TRCSR_RDRF)) == (TRCSR_RIE | TRCSR_RDRF)) ||
	         ((s->trcsr & (TRCSR_RIE | TRCSR_ORFE)) == (TRCSR_RIE | TRCSR_ORFE)) ||
	         ((s->trcsr & (TRCSR_TIE | TRCSR_TDRE)) == (TRCSR_TIE | TRCSR_TDRE)))
		take_irq2(s, 0xfff0);                                   /* SCI */
}

/* m6800_cpu_device::check_irq_lines */
static void check_irq_lines(h63_state *s)
{
	if (s->nmi_pending)
	{
		s->wai_state &= ~H63_SLP;
		s->nmi_pending = 0;
		enter_interrupt(s, 0xfffc);
	}
	else if (s->irq1_state)          /* check_irq1_enabled */
	{
		s->wai_state &= ~H63_SLP;
		if (!(CC & 0x10))
			enter_interrupt(s, 0xfff8);
	}
	else
		check_irq2(s);
}

/* m6801_cpu_device::check_timer_event */
static void check_timer_event(h63_state *s)
{
	/* OCI */
	if (s->counter >= s->output_compare)
	{
		set_hi16(&s->output_compare, (uint16_t)(HI16(s->output_compare) + 1));
		s->tcsr |= TCSR_OCF;
		s->pending_tcsr |= TCSR_OCF;

		/* if output on P21 is enabled, let's do it */
		if (s->port_ddr[1] & 2)
		{
			s->port_data[1] &= ~2;
			s->port_data[1] |= (uint8_t)((s->tcsr & TCSR_OLVL) << 1);
			s->port2_written = 1;
			write_port2(s);
		}
	}

	/* TOI */
	if (s->counter >= s->timer_over)
	{
		set_hi16(&s->timer_over, (uint16_t)(HI16(s->timer_over) + 1));
		s->tcsr |= TCSR_TOF;
		s->pending_tcsr |= TCSR_TOF;
	}

	check_irq2(s);
	set_timer_event(s);
}

/* m6801_cpu_device::increment_counter */
static void increment_counter(h63_state *s, int amount)
{
	s->icount -= amount;
	s->total_cycles += (uint64_t)amount;
	s->counter += (uint32_t)amount;
	if (s->counter >= s->timer_next)
		check_timer_event(s);
}

/* m6801_cpu_device::eat_cycles */
static void eat_cycles(h63_state *s)
{
	int cycles_to_eat = (int)(s->timer_next - s->counter);
	if (s->icount < cycles_to_eat) cycles_to_eat = s->icount;
	if (cycles_to_eat > 0)
		increment_counter(s, cycles_to_eat);
}

/* m6801_cpu_device::cleanup_counters */
static void cleanup_counters(h63_state *s)
{
	uint16_t cth = HI16(s->counter);
	set_hi16(&s->output_compare, (uint16_t)(HI16(s->output_compare) - cth));
	set_hi16(&s->timer_over, (uint16_t)(HI16(s->timer_over) - cth));
	set_hi16(&s->counter, 0);
	set_timer_event(s);
	if (s->counter >= s->timer_next)
		check_timer_event(s);
}

/* ------------------------------------------------------------------------ */
/* opcode dispatch (hd63701_insn[])                                          */
/* ------------------------------------------------------------------------ */
static void do_op(h63_state *s, uint8_t ireg)
{
	uint16_t ea;
	uint16_t t, r;
	uint32_t r32, d32, b32;
	uint8_t  t8, r8;

	switch (ireg)
	{
	/* ---- trap: 00 02 03 14 15 1C-1F 41 42 45 4B 4E 51 52 55 5B 5E 87 8F C7 CD CF */
	case 0x00: case 0x02: case 0x03: case 0x14: case 0x15:
	case 0x1c: case 0x1d: case 0x1e: case 0x1f:
	case 0x41: case 0x42: case 0x45: case 0x4b: case 0x4e:
	case 0x51: case 0x52: case 0x55: case 0x5b: case 0x5e:
	case 0x87: case 0x8f: case 0xc7: case 0xcd: case 0xcf:
		/* trap: PC--; take_trap() -> enter_interrupt("TRAP", 0xffee) */
		PC--;
		enter_interrupt(s, 0xffee);
		break;

	case 0x01: break;                                                /* nop */
	case 0x04:                                                       /* lsrd */
		CLR_NZVC; t = GETD(); CC |= (uint8_t)(t & 0x0001);
		t >>= 1; SET_Z16(t);
		if (NXORC) SEV;
		SETD(t);
		break;
	case 0x05:                                                       /* asld */
		t = GETD(); r32 = (uint32_t)t << 1;
		CLR_NZVC; SET_FLAGS16(t, t, r32);
		SETD(r32);
		break;
	case 0x06:                                                       /* tap */
		CC = A;
		/* TAP blocks IRQ until the next opcode */
		execute_one(s);
		check_irq_lines(s);
		break;
	case 0x07: A = CC; break;                                        /* tpa */
	case 0x08: ++X; CLR_Z; SET_Z16(X); break;                        /* inx */
	case 0x09: --X; CLR_Z; SET_Z16(X); break;                        /* dex */
	case 0x0a: CLV; break;                                           /* clv */
	case 0x0b: SEV; break;                                           /* sev */
	case 0x0c: CLC; break;                                           /* clc */
	case 0x0d: SEC; break;                                           /* sec */
	case 0x0e:                                                       /* cli */
		t8 = CC & 0x10;
		CLI;
		/* pending IRQ won't be triggered until next machine cycle */
		if (t8) execute_one(s);
		check_irq_lines(s);
		break;
	case 0x0f: SEI; break;                                           /* sei */

	case 0x10: t = (uint16_t)(A - B); CLR_NZVC; SET_FLAGS8(A, B, t); A = (uint8_t)t; break;  /* sba */
	case 0x11: t = (uint16_t)(A - B); CLR_NZVC; SET_FLAGS8(A, B, t); break;                  /* cba */
	case 0x12:                                                       /* undoc1 */
	case 0x13:                                                       /* undoc2 */
		X = (uint16_t)(X + RM(s, (uint16_t)(S + 1)));
		break;
	case 0x16: B = A; CLR_NZV; SET_NZ8(B); break;                    /* tab */
	case 0x17: A = B; CLR_NZV; SET_NZ8(A); break;                    /* tba */
	case 0x18: t = X; X = GETD(); SETD(t); break;                    /* xgdx */
	case 0x19:                                                       /* daa */
	{
		uint8_t msn = A & 0xf0, lsn = A & 0x0f;
		uint16_t cf = 0;
		if (lsn > 0x09 || (CC & 0x20)) cf |= 0x06;
		if (msn > 0x80 && lsn > 0x09) cf |= 0x60;
		if (msn > 0x90 || (CC & 0x01)) cf |= 0x60;
		t = (uint16_t)(cf + A);
		CLR_NZV; /* keep carry from previous operation */
		SET_NZ8((uint8_t)t); SET_C8(t);
		A = (uint8_t)t;
		break;
	}
	case 0x1a:                                                       /* slp */
		s->wai_state |= H63_SLP;
		check_irq_lines(s);
		if (s->wai_state & H63_SLP)
			eat_cycles(s);
		break;
	case 0x1b: t = (uint16_t)(A + B); CLR_HNZVC; SET_FLAGS8(A, B, t); SET_H(A, B, t); A = (uint8_t)t; break; /* aba */

	/* ---- branches 20-2F (bra brn bhi bls bcc bcs bne beq bvc bvs bpl bmi bge blt bgt ble) */
	case 0x20: BRANCH(1); break;
	case 0x21: BRANCH(0); break;
	case 0x22: BRANCH(!(CC & 0x05)); break;
	case 0x23: BRANCH(CC & 0x05); break;
	case 0x24: BRANCH(!(CC & 0x01)); break;
	case 0x25: BRANCH(CC & 0x01); break;
	case 0x26: BRANCH(!(CC & 0x04)); break;
	case 0x27: BRANCH(CC & 0x04); break;
	case 0x28: BRANCH(!(CC & 0x02)); break;
	case 0x29: BRANCH(CC & 0x02); break;
	case 0x2a: BRANCH(!(CC & 0x08)); break;
	case 0x2b: BRANCH(CC & 0x08); break;
	case 0x2c: BRANCH(!NXORV); break;
	case 0x2d: BRANCH(NXORV); break;
	case 0x2e: BRANCH(!(NXORV || (CC & 0x04))); break;
	case 0x2f: BRANCH(NXORV || (CC & 0x04)); break;

	/* ---- 30-3F */
	case 0x30: X = (uint16_t)(S + 1); break;                         /* tsx */
	case 0x31: ++S; break;                                           /* ins */
	case 0x32: PULLBYTE(A); break;                                   /* pula */
	case 0x33: PULLBYTE(B); break;                                   /* pulb */
	case 0x34: --S; break;                                           /* des */
	case 0x35: S = (uint16_t)(X - 1); break;                         /* txs */
	case 0x36: PUSHBYTE(A); break;                                   /* psha */
	case 0x37: PUSHBYTE(B); break;                                   /* pshb */
	case 0x38: PULLWORD(X); break;                                   /* pulx */
	case 0x39: PULLWORD(PC); break;                                  /* rts */
	case 0x3a: X = (uint16_t)(X + B); break;                         /* abx */
	case 0x3b:                                                       /* rti */
		PULLBYTE(CC);
		PULLBYTE(B);
		PULLBYTE(A);
		PULLWORD(X);
		PULLWORD(PC);
		check_irq_lines(s);
		break;
	case 0x3c: PUSHWORD(X); break;                                   /* pshx */
	case 0x3d:                                                       /* mul */
		t = (uint16_t)(A * B);
		CLR_C;
		if (t & 0x80) SEC;
		SETD(t);
		break;
	case 0x3e:                                                       /* wai */
		s->wai_state |= H63_WAI;
		PUSHWORD(PC);
		PUSHWORD(X);
		PUSHBYTE(A);
		PUSHBYTE(B);
		PUSHBYTE(CC);
		check_irq_lines(s);
		if (s->wai_state & H63_WAI)
			eat_cycles(s);
		break;
	case 0x3f:                                                       /* swi */
		PUSHWORD(PC);
		PUSHWORD(X);
		PUSHBYTE(A);
		PUSHBYTE(B);
		PUSHBYTE(CC);
		SEI;
		PC = RM16(s, 0xfffa);
		break;

	/* ---- 40-4F accumulator A */
	case 0x40: t = (uint16_t)(-A); CLR_NZVC; SET_FLAGS8(0, A, t); A = (uint8_t)t; break;      /* nega */
	case 0x43: A = (uint8_t)~A; CLR_NZV; SET_NZ8(A); SEC; break;                               /* coma */
	case 0x44: CLR_NZVC; CC |= (uint8_t)(A & 0x01); A >>= 1; SET_Z8(A); if (NXORC) SEV; break; /* lsra */
	case 0x46:                                                                                  /* rora */
		r8 = (uint8_t)((CC & 0x01) << 7);
		CLR_NZVC; CC |= (uint8_t)(A & 0x01);
		r8 |= (uint8_t)(A >> 1); SET_NZ8(r8);
		if (NXORC) SEV;
		A = r8;
		break;
	case 0x47:                                                                                  /* asra */
		CLR_NZVC; CC |= (uint8_t)(A & 0x01);
		A >>= 1; A |= (uint8_t)((A & 0x40) << 1);
		SET_NZ8(A);
		if (NXORC) SEV;
		break;
	case 0x48: t = (uint16_t)(A << 1); CLR_NZVC; SET_FLAGS8(A, A, t); A = (uint8_t)t; break;  /* asla */
	case 0x49:                                                                                  /* rola */
		t = A; r = (uint16_t)(CC & 0x01); r |= (uint16_t)(t << 1);
		CLR_NZVC; SET_FLAGS8(t, t, r);
		A = (uint8_t)r;
		break;
	case 0x4a: --A; CLR_NZV; SET_FLAGS8D(A); break;                  /* deca */
	case 0x4c: ++A; CLR_NZV; SET_FLAGS8I(A); break;                  /* inca */
	case 0x4d: CLR_NZVC; SET_NZ8(A); break;                          /* tsta */
	case 0x4f: A = 0; CLR_NZVC; SEZ; break;                          /* clra */

	/* ---- 50-5F accumulator B */
	case 0x50: t = (uint16_t)(-B); CLR_NZVC; SET_FLAGS8(0, B, t); B = (uint8_t)t; break;      /* negb */
	case 0x53: B = (uint8_t)~B; CLR_NZV; SET_NZ8(B); SEC; break;                               /* comb */
	case 0x54: CLR_NZVC; CC |= (uint8_t)(B & 0x01); B >>= 1; SET_Z8(B); if (NXORC) SEV; break; /* lsrb */
	case 0x56:                                                                                  /* rorb */
		r8 = (uint8_t)((CC & 0x01) << 7);
		CLR_NZVC; CC |= (uint8_t)(B & 0x01);
		r8 |= (uint8_t)(B >> 1); SET_NZ8(r8);
		if (NXORC) SEV;
		B = r8;
		break;
	case 0x57:                                                                                  /* asrb */
		CLR_NZVC; CC |= (uint8_t)(B & 0x01);
		B >>= 1; B |= (uint8_t)((B & 0x40) << 1);
		SET_NZ8(B);
		if (NXORC) SEV;
		break;
	case 0x58: t = (uint16_t)(B << 1); CLR_NZVC; SET_FLAGS8(B, B, t); B = (uint8_t)t; break;  /* aslb */
	case 0x59:                                                                                  /* rolb */
		t = B; r = (uint16_t)(CC & 0x01); r |= (uint16_t)(t << 1);
		CLR_NZVC; SET_FLAGS8(t, t, r);
		B = (uint8_t)r;
		break;
	case 0x5a: --B; CLR_NZV; SET_FLAGS8D(B); break;                  /* decb */
	case 0x5c: ++B; CLR_NZV; SET_FLAGS8I(B); break;                  /* incb */
	case 0x5d: CLR_NZVC; SET_NZ8(B); break;                          /* tstb */
	case 0x5f: B = 0; CLR_NZVC; SEZ; break;                          /* clrb */

	/* ---- 60-7F memory read-modify-write.  60-6F indexed, 70-7F extended,
	        except 71/72/75/7B which are AIM/OIM/EIM/TIM *direct* (HD6301) */
	case 0x60: case 0x70:                                            /* neg_ix / neg_ex */
		if (ireg == 0x60) INDEXED; else EXTENDED;
		t = RM(s, ea); r = (uint16_t)(-t);
		CLR_NZVC; SET_FLAGS8(0, t, r);
		WM(s, ea, (uint8_t)r);
		break;
	case 0x61: case 0x71:                                            /* aim_ix / aim_di */
		t8 = IMMBYTE(s);
		if (ireg == 0x61) INDEXED; else DIRECT;
		r8 = RM(s, ea);
		r8 &= t8;
		CLR_NZV; SET_NZ8(r8);
		WM(s, ea, r8);
		break;
	case 0x62: case 0x72:                                            /* oim_ix / oim_di */
		t8 = IMMBYTE(s);
		if (ireg == 0x62) INDEXED; else DIRECT;
		r8 = RM(s, ea);
		r8 |= t8;
		CLR_NZV; SET_NZ8(r8);
		WM(s, ea, r8);
		break;
	case 0x63: case 0x73:                                            /* com_ix / com_ex */
		if (ireg == 0x63) INDEXED; else EXTENDED;
		t8 = RM(s, ea); t8 = (uint8_t)~t8;
		CLR_NZV; SET_NZ8(t8); SEC;
		WM(s, ea, t8);
		break;
	case 0x64: case 0x74:                                            /* lsr_ix / lsr_ex */
		if (ireg == 0x64) INDEXED; else EXTENDED;
		t8 = RM(s, ea); CLR_NZVC; CC |= (uint8_t)(t8 & 0x01);
		t8 >>= 1; SET_Z8(t8);
		if (NXORC) SEV;
		WM(s, ea, t8);
		break;
	case 0x65: case 0x75:                                            /* eim_ix / eim_di */
		t8 = IMMBYTE(s);
		if (ireg == 0x65) INDEXED; else DIRECT;
		r8 = RM(s, ea);
		r8 ^= t8;
		CLR_NZV; SET_NZ8(r8);
		WM(s, ea, r8);
		break;
	case 0x66: case 0x76:                                            /* ror_ix / ror_ex */
		if (ireg == 0x66) INDEXED; else EXTENDED;
		t8 = RM(s, ea); r8 = (uint8_t)((CC & 0x01) << 7);
		CLR_NZVC; CC |= (uint8_t)(t8 & 0x01);
		r8 |= (uint8_t)(t8 >> 1); SET_NZ8(r8);
		if (NXORC) SEV;
		WM(s, ea, r8);
		break;
	case 0x67: case 0x77:                                            /* asr_ix / asr_ex */
		if (ireg == 0x67) INDEXED; else EXTENDED;
		t8 = RM(s, ea); CLR_NZVC; CC |= (uint8_t)(t8 & 0x01);
		t8 >>= 1; t8 |= (uint8_t)((t8 & 0x40) << 1);
		SET_NZ8(t8);
		if (NXORC) SEV;
		WM(s, ea, t8);
		break;
	case 0x68: case 0x78:                                            /* asl_ix / asl_ex */
		if (ireg == 0x68) INDEXED; else EXTENDED;
		t = RM(s, ea); r = (uint16_t)(t << 1);
		CLR_NZVC; SET_FLAGS8(t, t, r);
		WM(s, ea, (uint8_t)r);
		break;
	case 0x69: case 0x79:                                            /* rol_ix / rol_ex */
		if (ireg == 0x69) INDEXED; else EXTENDED;
		t = RM(s, ea); r = (uint16_t)(CC & 0x01); r |= (uint16_t)(t << 1);
		CLR_NZVC; SET_FLAGS8(t, t, r);
		WM(s, ea, (uint8_t)r);
		break;
	case 0x6a: case 0x7a:                                            /* dec_ix / dec_ex */
		if (ireg == 0x6a) INDEXED; else EXTENDED;
		t8 = RM(s, ea); --t8;
		CLR_NZV; SET_FLAGS8D(t8);
		WM(s, ea, t8);
		break;
	case 0x6b: case 0x7b:                                            /* tim_ix / tim_di */
		t8 = IMMBYTE(s);
		if (ireg == 0x6b) INDEXED; else DIRECT;
		r8 = RM(s, ea);
		r8 &= t8;
		CLR_NZV; SET_NZ8(r8);
		break;
	case 0x6c: case 0x7c:                                            /* inc_ix / inc_ex */
		if (ireg == 0x6c) INDEXED; else EXTENDED;
		t8 = RM(s, ea); ++t8;
		CLR_NZV; SET_FLAGS8I(t8);
		WM(s, ea, t8);
		break;
	case 0x6d: case 0x7d:                                            /* tst_ix / tst_ex */
		if (ireg == 0x6d) INDEXED; else EXTENDED;
		t8 = RM(s, ea); CLR_NZVC; SET_NZ8(t8);
		break;
	case 0x6e: INDEXED; PC = ea; break;                              /* jmp_ix */
	case 0x7e: EXTENDED; PC = ea; break;                             /* jmp_ex */
	case 0x6f: case 0x7f:                                            /* clr_ix / clr_ex */
		if (ireg == 0x6f) INDEXED; else EXTENDED;
		(void)RM(s, ea); WM(s, ea, 0);
		CLR_NZVC; SEZ;
		break;

	/* ---- 8x/9x/Ax/Bx: accumulator A, imm/dir/idx/ext ---------------- */
	case 0x8d:                                                       /* bsr */
		t8 = IMMBYTE(s);
		PUSHWORD(PC);
		PC = (uint16_t)(PC + SIGNED(t8));
		break;
	case 0x9d: DIRECT;   PUSHWORD(PC); PC = ea; break;               /* jsr_di */
	case 0xad: INDEXED;  PUSHWORD(PC); PC = ea; break;               /* jsr_ix */
	case 0xbd: EXTENDED; PUSHWORD(PC); PC = ea; break;               /* jsr_ex */

	/* lds_im / lds_di / lds_ix / lds_ex */
	case 0x8e: S = IMMWORD(s);                CLR_NZV; SET_NZ16(S); break;
	case 0x9e: DIRECT;   S = RM16(s, ea);     CLR_NZV; SET_NZ16(S); break;
	case 0xae: INDEXED;  S = RM16(s, ea);     CLR_NZV; SET_NZ16(S); break;
	case 0xbe: EXTENDED; S = RM16(s, ea);     CLR_NZV; SET_NZ16(S); break;
	/* sts_di / sts_ix / sts_ex (sts_im 8F = trap) */
	case 0x9f: CLR_NZV; SET_NZ16(S); DIRECT;   WM16(s, ea, S); break;
	case 0xaf: CLR_NZV; SET_NZ16(S); INDEXED;  WM16(s, ea, S); break;
	case 0xbf: CLR_NZV; SET_NZ16(S); EXTENDED; WM16(s, ea, S); break;

	/* sta_di / sta_ix / sta_ex (sta_im 87 = trap) */
	case 0x97: CLR_NZV; SET_NZ8(A); DIRECT;   WM(s, ea, A); break;
	case 0xa7: CLR_NZV; SET_NZ8(A); INDEXED;  WM(s, ea, A); break;
	case 0xb7: CLR_NZV; SET_NZ8(A); EXTENDED; WM(s, ea, A); break;
	/* stb_di / stb_ix / stb_ex (stb_im C7 = trap) */
	case 0xd7: CLR_NZV; SET_NZ8(B); DIRECT;   WM(s, ea, B); break;
	case 0xe7: CLR_NZV; SET_NZ8(B); INDEXED;  WM(s, ea, B); break;
	case 0xf7: CLR_NZV; SET_NZ8(B); EXTENDED; WM(s, ea, B); break;

	/* subd_im/di/ix/ex */
	case 0x83: case 0x93: case 0xa3: case 0xb3:
		switch (ireg & 0x30) {
		case 0x00: b32 = IMMWORD(s); break;
		case 0x10: DIRECT;   b32 = RM16(s, ea); break;
		case 0x20: INDEXED;  b32 = RM16(s, ea); break;
		default:   EXTENDED; b32 = RM16(s, ea); break;
		}
		d32 = GETD();
		r32 = d32 - b32;
		CLR_NZVC;
		SET_FLAGS16(d32, b32, r32);
		SETD(r32);
		break;
	/* cpx_im/di/ix/ex (6803/6301: all flags) */
	case 0x8c: case 0x9c: case 0xac: case 0xbc:
		switch (ireg & 0x30) {
		case 0x00: b32 = IMMWORD(s); break;
		case 0x10: DIRECT;   b32 = RM16(s, ea); break;
		case 0x20: INDEXED;  b32 = RM16(s, ea); break;
		default:   EXTENDED; b32 = RM16(s, ea); break;
		}
		d32 = X;
		r32 = d32 - b32;
		CLR_NZVC; SET_FLAGS16(d32, b32, r32);
		break;
	/* addd_im/di/ix/ex */
	case 0xc3: case 0xd3: case 0xe3: case 0xf3:
		switch (ireg & 0x30) {
		case 0x00: b32 = IMMWORD(s); break;
		case 0x10: DIRECT;   b32 = RM16(s, ea); break;
		case 0x20: INDEXED;  b32 = RM16(s, ea); break;
		default:   EXTENDED; b32 = RM16(s, ea); break;
		}
		d32 = GETD();
		r32 = d32 + b32;
		CLR_NZVC;
		SET_FLAGS16(d32, b32, r32);
		SETD(r32);
		break;
	/* ldd_im/di/ix/ex */
	case 0xcc: SETD(IMMWORD(s));            CLR_NZV; SET_NZ16(GETD()); break;
	case 0xdc: DIRECT;   SETD(RM16(s, ea)); CLR_NZV; SET_NZ16(GETD()); break;
	case 0xec: INDEXED;  SETD(RM16(s, ea)); CLR_NZV; SET_NZ16(GETD()); break;
	case 0xfc: EXTENDED; SETD(RM16(s, ea)); CLR_NZV; SET_NZ16(GETD()); break;
	/* std_di/ix/ex (std_im CD = trap) */
	case 0xdd: DIRECT;   CLR_NZV; SET_NZ16(GETD()); WM16(s, ea, GETD()); break;
	case 0xed: INDEXED;  CLR_NZV; SET_NZ16(GETD()); WM16(s, ea, GETD()); break;
	case 0xfd: EXTENDED; CLR_NZV; SET_NZ16(GETD()); WM16(s, ea, GETD()); break;
	/* ldx_im/di/ix/ex */
	case 0xce: X = IMMWORD(s);            CLR_NZV; SET_NZ16(X); break;
	case 0xde: DIRECT;   X = RM16(s, ea); CLR_NZV; SET_NZ16(X); break;
	case 0xee: INDEXED;  X = RM16(s, ea); CLR_NZV; SET_NZ16(X); break;
	case 0xfe: EXTENDED; X = RM16(s, ea); CLR_NZV; SET_NZ16(X); break;
	/* stx_di/ix/ex (stx_im CF = trap) */
	case 0xdf: CLR_NZV; SET_NZ16(X); DIRECT;   WM16(s, ea, X); break;
	case 0xef: CLR_NZV; SET_NZ16(X); INDEXED;  WM16(s, ea, X); break;
	case 0xff: CLR_NZV; SET_NZ16(X); EXTENDED; WM16(s, ea, X); break;

	default:
	{
		/* 8-bit ALU group: 80-BF (A) and C0-FF (B), low nibble 0,1,2,4,5,6,8,9,A,B
		   suba/cmpa/sbca/anda/bita/lda/eora/adca/ora/adda (and the B forms) */
		uint8_t *acc = (ireg & 0x40) ? &s->b : &s->a;
		switch (ireg & 0x30) {
		case 0x00: t = IMMBYTE(s); break;                    /* _im */
		case 0x10: DIRECT;   t = RM(s, ea); break;           /* _di */
		case 0x20: INDEXED;  t = RM(s, ea); break;           /* _ix */
		default:   EXTENDED; t = RM(s, ea); break;           /* _ex */
		}
		switch (ireg & 0x0f)
		{
		case 0x0: r = (uint16_t)(*acc - t); CLR_NZVC; SET_FLAGS8(*acc, t, r); *acc = (uint8_t)r; break;              /* sub */
		case 0x1: r = (uint16_t)(*acc - t); CLR_NZVC; SET_FLAGS8(*acc, t, r); break;                                  /* cmp */
		case 0x2: r = (uint16_t)(*acc - t - (CC & 0x01)); CLR_NZVC; SET_FLAGS8(*acc, t, r); *acc = (uint8_t)r; break; /* sbc */
		case 0x4: *acc &= (uint8_t)t; CLR_NZV; SET_NZ8(*acc); break;                                                  /* and */
		case 0x5: r8 = (uint8_t)(*acc & t); CLR_NZV; SET_NZ8(r8); break;                                              /* bit */
		case 0x6: *acc = (uint8_t)t; CLR_NZV; SET_NZ8(*acc); break;                                                   /* ld */
		case 0x8: *acc ^= (uint8_t)t; CLR_NZV; SET_NZ8(*acc); break;                                                  /* eor */
		case 0x9: r = (uint16_t)(*acc + t + (CC & 0x01)); CLR_HNZVC; SET_FLAGS8(*acc, t, r); SET_H(*acc, t, r); *acc = (uint8_t)r; break; /* adc */
		case 0xa: *acc |= (uint8_t)t; CLR_NZV; SET_NZ8(*acc); break;                                                  /* or */
		case 0xb: r = (uint16_t)(*acc + t); CLR_HNZVC; SET_FLAGS8(*acc, t, r); SET_H(*acc, t, r); *acc = (uint8_t)r; break; /* add */
		default: break; /* unreachable: every other low nibble is handled above */
		}
		break;
	}
	}
}

/* m6800_cpu_device::execute_one */
static void execute_one(h63_state *s)
{
	uint8_t ireg;
	s->ppc = s->pc;
	ireg = RM(s, s->pc);
	s->pc++;
	do_op(s, ireg);
	increment_counter(s, h63_cycles[ireg]);
}

/* ------------------------------------------------------------------------ */
/* public API                                                               */
/* ------------------------------------------------------------------------ */
void h63_init(h63_state *s, void *ctx, h63_read_fn rd, h63_write_fn wr,
              h63_port_read_fn prd, h63_port_write_fn pwr)
{
	/* m6800 + m6801 device_start: everything 0 */
	memset(s, 0, sizeof(*s));
	s->ctx = ctx;
	s->read = rd;
	s->write = wr;
	s->port_read = prd;
	s->port_write = pwr;
}

void h63_reset(h63_state *s)
{
	/* m6800_cpu_device::device_reset */
	s->cc = 0xc0;
	s->cc |= 0x10;  /* SEI: IRQ disabled */
	s->pc = RM16(s, 0xfffe);
	s->wai_state = 0;
	s->nmi_state = 0;
	s->nmi_pending = 0;

	/* m6801_cpu_device::device_reset */
	s->is3_state = 0;
	memset(s->port_ddr, 0, sizeof(s->port_ddr));
	s->p3csr = 0x00;
	s->pending_isf_clear = 0;
	s->port2_written = 0;
	s->port3_latched = 0;
	s->tcsr = 0x00;
	s->pending_tcsr = 0x00;
	s->counter = 0x0000;
	s->output_compare = 0xffff;
	s->timer_over = 0xffff;
	s->timer_next = 0xffff;
	s->ram_ctrl |= 0x40;
	s->latch09 = 0;
	s->trcsr = TRCSR_TDRE;
	s->tx = 1;
	s->trcsr_read_tdre = 0;
	s->trcsr_read_orfe = 0;
	s->trcsr_read_rdrf = 0;
	/* set_rmcr(0): no-op when rmcr already 0; SCI clock not emulated */
	s->rmcr = 0;
}

/* m6800_cpu_device::execute_run */
int h63_execute(h63_state *s, int cycles)
{
	s->icount = cycles;
	check_irq_lines(s);
	cleanup_counters(s);
	do
	{
		if (s->wai_state & (H63_WAI | H63_SLP))
			eat_cycles(s);
		else
			execute_one(s);
	} while (s->icount > 0);
	return cycles - s->icount;
}

/* m6800_cpu_device::execute_set_input, default (IRQ1) */
void h63_set_irq1(h63_state *s, int level)
{
	s->irq1_state = level ? 1 : 0;
}

/* m6800_cpu_device::execute_set_input, INPUT_LINE_NMI */
void h63_set_nmi(h63_state *s, int level)
{
	if (!s->nmi_state && level)
		s->nmi_pending = 1;
	s->nmi_state = level ? 1 : 0;
}

/* m6801_cpu_device::execute_set_input, M6801_TIN_LINE */
void h63_set_tin(h63_state *s, int level)
{
	level = level ? 1 : 0;
	if (level != s->tin_state)
	{
		s->tin_state = (uint8_t)level;
		if (((s->tcsr & TCSR_IEDG) ^ (level == 0 ? TCSR_IEDG : 0)) == 0)
			return;
		/* active edge in */
		s->tcsr |= TCSR_ICF;
		s->pending_tcsr |= TCSR_ICF;
		s->input_capture = LO16(s->counter);
	}
}

/* m6801_cpu_device::execute_set_input, M6801_IS3_LINE */
void h63_set_is3(h63_state *s, int level)
{
	level = level ? 1 : 0;
	if (!s->is3_state && level)
	{
		if (!s->port3_latched && (s->p3csr & P3CSR_LE))
		{
			uint8_t ddr = s->port_ddr[2];
			s->port_data[2] = (uint8_t)((in_port(s, 2) & ~ddr) | (s->port_data[2] & ddr));
			s->port3_latched = 1;
			s->p3csr |= P3CSR_IS3_FLAG;
		}
	}
	s->is3_state = (uint8_t)level;
}

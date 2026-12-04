/*
 * hd63701.h - Hitachi HD63701V0 (HD6301 family) CPU core.
 *
 * Faithful C transcription of MAME (mamedev/mame master):
 *   src/devices/cpu/m6800/m6800.cpp, 6800ops.hxx  (opcodes, flags, interrupts)
 *   src/devices/cpu/m6800/m6801.cpp               (hd63701_insn, cycles_63701,
 *                                                  m6801_io + hd6801_mem map, timer)
 * Original MAME code: license BSD-3-Clause, copyright-holders Aaron Giles.
 *
 * C99, also compiles as C++.  No global state: everything is in h63_state.
 * All public symbols are prefixed h63_ / H63_.
 *
 * Clocking: like MAME, one "cycle" here = one E cycle (MAME divides the input
 * clock by 4: Namco System 1 = 49.152 MHz / 8 = 6.144 MHz -> E = 1.536 MHz).
 *
 * Address space as MAME hd63701v0 (hd6801_mem = m6803_mem + ROM):
 *   0x0000-0x0014  internal registers (inside the core; m6801_io)
 *                  - 0x0D,0x0E,0x12 are read-only and 0x13 write-only in MAME:
 *                    the other direction falls through to the external
 *                    read()/write() callbacks, exactly as MAME's map merge does
 *   0x0015-0x007F  external  -> read()/write()
 *   0x0080-0x00FF  internal RAM, 128 bytes (inside the core)
 *   0x0100-0xFFFF  external  -> read()/write()
 *                  (the internal 4KB ROM F000-FFFF is a read-only region in MAME,
 *                   here it must be served by read(); writes in F000-FFFF go to
 *                   write(), as in MAME where .rom() installs no write handler)
 */
#ifndef H63_HD63701_H
#define H63_HD63701_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uint8_t (*h63_read_fn)(void *ctx, uint16_t addr);
typedef void    (*h63_write_fn)(void *ctx, uint16_t addr, uint8_t val);
/* port = 1..4.  port_read is only called for bits whose DDR is 0 (input);
   NULL -> 0xff (MAME default for unbound in_pX_cb).
   port_write receives MAME's out value: (data & ddr) | (ddr ^ 0xff)
   (port 2: masked to 5 bits, see write_port2); the DDR is in s->port_ddr[]. */
typedef uint8_t (*h63_port_read_fn)(void *ctx, int port);
typedef void    (*h63_port_write_fn)(void *ctx, int port, uint8_t val);

/* m_wai_state bits (m6800.h) */
#define H63_WAI 0x08
#define H63_SLP 0x10

typedef struct h63_state
{
	/* CPU registers */
	uint16_t pc, ppc, s, x;
	uint8_t  a, b, cc;

	uint8_t  wai_state;      /* H63_WAI / H63_SLP */
	uint8_t  nmi_state;      /* NMI line level */
	uint8_t  nmi_pending;    /* edge latched */
	uint8_t  irq1_state;     /* IRQ1 line level (held) */
	uint8_t  tin_state;      /* P20/TIN input capture line level */
	uint8_t  is3_state;      /* SC1/IS3 line level */

	/* internal RAM 0x80-0xFF */
	uint8_t  ram[128];

	/* ports */
	uint8_t  port_ddr[4];
	uint8_t  port_data[4];
	uint8_t  p3csr;
	uint8_t  pending_isf_clear;
	uint8_t  port3_latched;
	uint8_t  port2_written;

	/* timer (MAME keeps 32 bit "PAIR"s: low word = register, high word = epoch) */
	uint8_t  tcsr;
	uint8_t  pending_tcsr;
	uint8_t  latch09;
	uint8_t  ram_ctrl;
	uint32_t counter;        /* m_counter.d  (CT = low word, CTH = high word) */
	uint32_t output_compare; /* m_output_compare[0].d */
	uint32_t timer_over;     /* m_timer_over.d */
	uint32_t timer_next;     /* m_timer_next */
	uint16_t input_capture;

	/* SCI registers (stub: no bit clocking, register semantics as MAME) */
	uint8_t  trcsr, rmcr, rdr, tdr;
	uint8_t  trcsr_read_tdre, trcsr_read_orfe, trcsr_read_rdrf;
	uint8_t  tx;

	/* cycle accounting */
	int      icount;         /* MAME m_icount for the running slice */
	uint64_t total_cycles;   /* every E cycle ever consumed */

	/* host interface */
	void              *ctx;
	h63_read_fn        read;
	h63_write_fn       write;
	h63_port_read_fn   port_read;   /* may be NULL */
	h63_port_write_fn  port_write;  /* may be NULL */
} h63_state;

/* device_start: zero everything and attach callbacks (does NOT reset). */
void h63_init(h63_state *s, void *ctx, h63_read_fn rd, h63_write_fn wr,
              h63_port_read_fn prd, h63_port_write_fn pwr);
/* device_reset (m6800 + m6801): reads the reset vector at FFFE via read(). */
void h63_reset(h63_state *s);
/* execute_run: runs until at least `cycles` E cycles are consumed;
   returns the cycles actually consumed (>= cycles, the excess is the carry). */
int  h63_execute(h63_state *s, int cycles);
/* input lines (MAME execute_set_input). Levels: 0 = CLEAR, !0 = ASSERT. */
void h63_set_irq1(h63_state *s, int level);  /* level-held */
void h63_set_nmi(h63_state *s, int level);   /* edge: pending on 0->1 */
void h63_set_tin(h63_state *s, int level);   /* input capture edge (TCSR IEDG) */
void h63_set_is3(h63_state *s, int level);   /* port 3 strobe/latch */

#ifdef __cplusplus
}
#endif

#endif

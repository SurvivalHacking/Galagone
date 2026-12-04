// ============================================================================
// mb88_core.h — Fujitsu MB8843/MB8844 (i custom Namco 51xx/52xx/53xx/54xx).
//
// Trascritto RIGA PER RIGA da MAME di oggi, `src/devices/cpu/mb88xx/mb88xx.cpp`
// (BSD-3-Clause, copyright-holders: Ernesto Corvi). Cambia solo l'ambiente:
//   · i port K/O/P/R/SI sono puntatori a funzione con un contesto;
//   · il timer della seriale di MAME (`clock()/SERIAL_PRESCALE`, cioe' UNO per
//     ciclo macchina: il clock del chip diviso 6) scatta dentro burn_cycles(),
//     un ciclo per volta, invece che da un emu_timer.
// MB8843 e MB8844: programma 10 bit (1 KB), dati 6 bit (64 nibble), PLA a 8 bit.
//
// Va incluso da UNA sola unita' di compilazione (polepos.cpp).
// ============================================================================
#pragma once
#include <stdint.h>
#include <string.h>

struct Mb88 {
    // ---- ambiente ----
    const uint8_t *rom;                 // 1 KB
    uint8_t  ram[64];                   // dati: 6 bit di indirizzo, nibble
    void    *ctx;
    uint8_t (*read_k)(void *ctx);
    void    (*write_o)(void *ctx, uint8_t data, uint8_t mask);
    void    (*write_p)(void *ctx, uint8_t data);
    uint8_t (*read_r)(void *ctx, int port);
    void    (*write_r)(void *ctx, int port, uint8_t data);
    int     (*read_si)(void *ctx);

    // ---- stato (nomi di MAME) ----
    uint8_t  PC, PA;
    uint16_t SP[4];
    uint8_t  SI, A, X, Y;
    uint8_t  st, zf, cf, vf, sf, if_;
    uint8_t  pio;
    uint8_t  TH, TL, TP, ctr;
    uint8_t  SB;
    uint16_t SBcount;
    bool     serial_on;                 // il timer della seriale sta girando
    uint8_t  o_output;
    uint8_t  pending_irq;
    bool     in_irq;
    bool     in_reset;                  // linea di RESET tenuta (il chip e' fermo)
    int      icount;
    uint64_t total_cycles;

    // ⚡ SALTO DELL'ATTESA (facoltativo, 0 = spento). Un ciclo di attesa che va
    // da idle_pc fino al salto all'indietro in idle_back e dura idle_period
    // cicli. Si saltano i giri INTERI solo quando e' dimostrabilmente uguale:
    //   · si e' appena ripassati da idle_back a idle_pc (stato del giro stabile);
    //   · nessun interrupt puo' scattare dentro la fetta: (pending & pio) == 0,
    //     timer interno spento (pio & 0x80 == 0), IRQ seriale non abilitato;
    //   · gli ingressi del chip cambiano solo FRA una fetta e l'altra (IRQ, TC,
    //     porte): e' cosi' nel guscio che lo chiama.
    // Timer e seriale avanzano lo stesso (burn_cycles), la fase resta esatta.
    uint16_t idle_pc, idle_back;
    uint8_t  idle_period;
    uint32_t n_saltati;
};

#define MB88_SERIAL_DISABLE_THRESH 1000
#define MB88_TIMER_PRESCALE        32
#define MB88_INT_CAUSE_SERIAL      0x01
#define MB88_INT_CAUSE_TIMER       0x02
#define MB88_INT_CAUSE_EXTERNAL    0x04
#define MB88_IRQ_LINE 0
#define MB88_TC_LINE  1

#define MB88_RDMEM(c, a)     ((c)->ram[(a) & 0x3f] & 0x0f)
#define MB88_WRMEM(c, a, v)  ((c)->ram[(a) & 0x3f] = (uint8_t)((v) & 0x0f))
#define MB88_GETPC(c)        ((((int)(c)->PA) << 6) + (c)->PC)
#define MB88_GETEA(c)        (((c)->X << 4) + (c)->Y)
#define MB88_READOP(c, a)    ((c)->rom[(a) & 0x3ff])

static inline void mb88_incpc(Mb88 *c) { c->PC++; if (c->PC >= 0x40) { c->PC = 0; c->PA++; } }

// device_start + device_reset
static void mb88_init(Mb88 *c)
{
    c->if_ = 0; c->ctr = 0; c->o_output = 0;
    c->in_reset = false;
    c->total_cycles = 0;
}

static void mb88_reset(Mb88 *c)
{
    c->PC = 0; c->PA = 0;
    c->SP[0] = c->SP[1] = c->SP[2] = c->SP[3] = 0;
    c->SI = 0; c->A = 0; c->X = 0; c->Y = 0;
    c->st = 1;                          // start off with st=1
    c->zf = 0; c->cf = 0; c->vf = 0; c->sf = 0;
    c->pio = 0;
    c->TH = 0; c->TL = 0; c->TP = 0;
    c->SB = 0; c->SBcount = 0;
    c->serial_on = false;
    c->pending_irq = 0;
    c->in_irq = false;
}

// INPUT_LINE_RESET: tenuta alta = chip fermo; al rilascio riparte da capo
static void mb88_set_reset(Mb88 *c, int state)
{
    if (state && !c->in_reset) mb88_reset(c);
    c->in_reset = state != 0;
}

static void mb88_serial_timer(Mb88 *c)
{
    c->SBcount++;
    // if we get too many interrupts with no servicing, disable the timer until somebody does something
    if (c->SBcount >= MB88_SERIAL_DISABLE_THRESH)
        c->serial_on = false;
    // only read if not full
    if (!c->sf) {
        c->SB = (uint8_t)((c->SB >> 1) | ((c->read_si && c->read_si(c->ctx)) ? 8 : 0));
        if (c->SBcount >= 4) {
            c->sf = 1;
            c->pending_irq |= MB88_INT_CAUSE_SERIAL;
        }
    }
}

static void mb88_write_pla(Mb88 *c, uint8_t index)
{
    // m_pla_bits == 8
    const uint8_t shift = (index & 0x10) ? 4 : 0;
    const uint8_t mask = (uint8_t)(0xf << shift);
    c->o_output = (uint8_t)((c->o_output & ~mask) | ((index << shift) & mask));
    if (c->write_o) c->write_o(c->ctx, c->o_output, mask);
}

static void mb88_increment_timer(Mb88 *c)
{
    c->TL = (c->TL + 1) & 0x0f;
    if (c->TL == 0) {
        c->TH = (c->TH + 1) & 0x0f;
        if (c->TH == 0) {
            c->vf = 1;
            c->pending_irq |= MB88_INT_CAUSE_TIMER;
        }
    }
}

static void mb88_set_input(Mb88 *c, int inputnum, int state)
{
    state = state ? 1 : 0;
    switch (inputnum) {
    case MB88_IRQ_LINE:
        // On rising edge trigger interrupt.
        if (!c->if_ && state && (c->pio & MB88_INT_CAUSE_EXTERNAL))
            c->pending_irq |= MB88_INT_CAUSE_EXTERNAL;
        c->if_ = (uint8_t)state;
        break;
    case MB88_TC_LINE:
        // on a falling clock, increment the timer, but only if enabled
        if (c->ctr && !state && (c->pio & 0x40))
            mb88_increment_timer(c);
        c->ctr = (uint8_t)state;
        break;
    default:
        break;
    }
}

static void mb88_pio_enable(Mb88 *c, uint8_t newpio)
{
    // if the serial state has changed, configure the timer
    if ((c->pio ^ newpio) & 0x30) {
        if ((newpio & 0x30) == 0)
            c->serial_on = false;
        else if ((newpio & 0x30) == 0x20)
            c->serial_on = true;
        // (MAME: fatalerror sugli altri valori; i quattro programmi Namco non li usano)
    }
    c->pio = newpio;
}

static void mb88_burn_cycles(Mb88 *c, int cycles)
{
    c->icount -= cycles;
    c->total_cycles += (uint64_t)cycles;

    // il timer della seriale di MAME: periodo clock/6 = un ciclo macchina
    if (c->serial_on)
        for (int k = 0; k < cycles && c->serial_on; k++)
            mb88_serial_timer(c);

    // internal clock enable
    if (c->pio & 0x80) {
        c->TP += cycles;
        while (c->TP >= MB88_TIMER_PRESCALE) {
            c->TP -= MB88_TIMER_PRESCALE;
            mb88_increment_timer(c);
        }
    }

    // process pending interrupts
    if (!c->in_irq && (c->pending_irq & c->pio)) {
        c->in_irq = true;
        const uint16_t intpc = (uint16_t)MB88_GETPC(c);

        c->SP[c->SI] = intpc;
        c->SP[c->SI] |= (uint16_t)((c->cf & 1) << 15);
        c->SP[c->SI] |= (uint16_t)((c->zf & 1) << 14);
        c->SP[c->SI] |= (uint16_t)((c->st & 1) << 13);
        c->SI = (c->SI + 1) & 3;

        if (c->pending_irq & c->pio & MB88_INT_CAUSE_EXTERNAL)
            c->PC = 0x02;
        else if (c->pending_irq & c->pio & MB88_INT_CAUSE_TIMER)
            c->PC = 0x04;
        else if (c->pending_irq & c->pio & MB88_INT_CAUSE_SERIAL)
            c->PC = 0x06;

        c->PA = 0x00;
        c->st = 1;
        c->pending_irq = 0;

        mb88_burn_cycles(c, 3); // ?
    }
}

#define UPDATE_ST_C(v)      c->st = ((v) & 0x10) ? 0 : 1
#define UPDATE_ST_Z(v)      c->st = ((v) == 0) ? 0 : 1
#define UPDATE_CF(v)        c->cf = (((v) & 0x10) == 0) ? 0 : 1
#define UPDATE_ZF(v)        c->zf = ((v) != 0) ? 0 : 1
#define TEST_ST()           (c->st & 1)
#define TEST_CF()           (c->cf & 1)
#define RD_R(p)             (c->read_r ? c->read_r(c->ctx, (p)) : 0)
#define WR_R(p, v)          do { if (c->write_r) c->write_r(c->ctx, (p), (uint8_t)(v)); } while (0)

// execute_run(): esegue almeno `cycles` cicli macchina, torna il resto (<= 0)
static int mb88_run(Mb88 *c, int cycles)
{
    c->icount += cycles;
    if (c->in_reset) { c->total_cycles += (uint64_t)(c->icount > 0 ? c->icount : 0); c->icount = 0; return 0; }
    while (c->icount > 0) {
        uint8_t opcode, arg, oc;
        const uint16_t pc_ora = (uint16_t)MB88_GETPC(c);

        // fetch the opcode
        opcode = MB88_READOP(c, pc_ora);
        // increment the PC
        mb88_incpc(c);
        // start with instruction doing 1 cycle
        oc = 1;

        switch (opcode) {
        case 0x00: c->st = 1; break;                                       // nop
        case 0x01: mb88_write_pla(c, (uint8_t)(TEST_CF() << 4 | c->A)); c->st = 1; break;   // outO
        case 0x02: if (c->write_p) c->write_p(c->ctx, c->A); c->st = 1; break;               // outP
        case 0x03: arg = c->Y; WR_R(arg & 3, c->A); c->st = 1; break;      // outR
        case 0x04: c->Y = c->A; c->st = 1; break;                          // tay
        case 0x05: c->TH = c->A; c->st = 1; break;                         // tath
        case 0x06: c->TL = c->A; c->st = 1; break;                         // tatl
        case 0x07: c->SB = c->A; c->st = 1; break;                         // tas
        case 0x08:                                                         // icy
            c->Y++; UPDATE_ST_C(c->Y); c->Y &= 0x0f; UPDATE_ZF(c->Y); break;
        case 0x09:                                                         // icm
            arg = MB88_RDMEM(c, MB88_GETEA(c)); arg++; UPDATE_ST_C(arg); arg &= 0x0f;
            UPDATE_ZF(arg); MB88_WRMEM(c, MB88_GETEA(c), arg); break;
        case 0x0a:                                                         // stic
            MB88_WRMEM(c, MB88_GETEA(c), c->A); c->Y++; UPDATE_ST_C(c->Y); c->Y &= 0x0f;
            UPDATE_ZF(c->Y); break;
        case 0x0b:                                                         // x
            arg = MB88_RDMEM(c, MB88_GETEA(c)); MB88_WRMEM(c, MB88_GETEA(c), c->A);
            c->A = arg; UPDATE_ZF(c->A); c->st = 1; break;
        case 0x0c:                                                         // rol
            c->A <<= 1; c->A |= TEST_CF(); UPDATE_ST_C(c->A); c->cf = c->st ^ 1;
            c->A &= 0x0f; UPDATE_ZF(c->A); break;
        case 0x0d:                                                         // l
            c->A = MB88_RDMEM(c, MB88_GETEA(c)); UPDATE_ZF(c->A); c->st = 1; break;
        case 0x0e:                                                         // adc
            arg = MB88_RDMEM(c, MB88_GETEA(c)); arg += c->A; arg += TEST_CF();
            UPDATE_ST_C(arg); c->cf = c->st ^ 1; c->A = arg & 0x0f; UPDATE_ZF(c->A); break;
        case 0x0f:                                                         // and
            c->A &= MB88_RDMEM(c, MB88_GETEA(c)); UPDATE_ZF(c->A); c->st = c->zf ^ 1; break;
        case 0x10:                                                         // daa
            if (TEST_CF() || c->A > 9) c->A += 6;
            UPDATE_ST_C(c->A); c->cf = c->st ^ 1; c->A &= 0x0f; break;
        case 0x11:                                                         // das
            if (TEST_CF() || c->A > 9) c->A += 10;
            UPDATE_ST_C(c->A); c->cf = c->st ^ 1; c->A &= 0x0f; break;
        case 0x12:                                                         // inK
            c->A = (c->read_k ? c->read_k(c->ctx) : 0) & 0x0f; UPDATE_ZF(c->A); c->st = 1; break;
        case 0x13:                                                         // inR
            arg = c->Y; c->A = RD_R(arg & 3) & 0x0f; UPDATE_ZF(c->A); c->st = 1; break;
        case 0x14: c->A = c->Y;  UPDATE_ZF(c->A); c->st = 1; break;        // tya
        case 0x15: c->A = c->TH; UPDATE_ZF(c->A); c->st = 1; break;        // ttha
        case 0x16: c->A = c->TL; UPDATE_ZF(c->A); c->st = 1; break;        // ttla
        case 0x17: c->A = c->SB; UPDATE_ZF(c->A); c->st = 1; break;        // tsa
        case 0x18:                                                         // dcy
            c->Y--; UPDATE_ST_C(c->Y); c->Y &= 0x0f; break;
        case 0x19:                                                         // dcm
            arg = MB88_RDMEM(c, MB88_GETEA(c)); arg--; UPDATE_ST_C(arg); arg &= 0x0f;
            UPDATE_ZF(arg); MB88_WRMEM(c, MB88_GETEA(c), arg); break;
        case 0x1a:                                                         // stdc
            MB88_WRMEM(c, MB88_GETEA(c), c->A); c->Y--; UPDATE_ST_C(c->Y); c->Y &= 0x0f;
            UPDATE_ZF(c->Y); break;
        case 0x1b:                                                         // xx
            arg = c->X; c->X = c->A; c->A = arg; UPDATE_ZF(c->A); c->st = 1; break;
        case 0x1c:                                                         // ror
            c->A |= (uint8_t)(TEST_CF() << 4); UPDATE_ST_C((uint8_t)(c->A << 4)); c->cf = c->st ^ 1;
            c->A >>= 1; c->A &= 0x0f; UPDATE_ZF(c->A); break;
        case 0x1d: MB88_WRMEM(c, MB88_GETEA(c), c->A); c->st = 1; break;  // st
        case 0x1e:                                                         // sbc
            arg = MB88_RDMEM(c, MB88_GETEA(c)); arg -= c->A; arg -= TEST_CF();
            UPDATE_ST_C(arg); c->cf = c->st ^ 1; c->A = arg & 0x0f; UPDATE_ZF(c->A); break;
        case 0x1f:                                                         // or
            c->A |= MB88_RDMEM(c, MB88_GETEA(c)); UPDATE_ZF(c->A); c->st = c->zf ^ 1; break;
        case 0x20:                                                         // setR
            arg = RD_R(c->Y >> 2) & 0x0f; WR_R(c->Y >> 2, arg | (1 << (c->Y & 3))); c->st = 1; break;
        case 0x21: c->cf = 1; c->st = 1; break;                            // setc
        case 0x22:                                                         // rstR
            arg = RD_R(c->Y >> 2) & 0x0f; WR_R(c->Y >> 2, arg & ~(1 << (c->Y & 3))); c->st = 1; break;
        case 0x23: c->cf = 0; c->st = 1; break;                            // rstc
        case 0x24:                                                         // tstr
            arg = RD_R(c->Y >> 2) & 0x0f; c->st = (arg & (1 << (c->Y & 3))) ? 0 : 1; break;
        case 0x25: c->st = c->if_ ^ 1; break;                              // tsti
        case 0x26: c->st = c->vf ^ 1; c->vf = 0; break;                    // tstv
        case 0x27:                                                         // tsts
            c->st = c->sf ^ 1;
            if (c->sf) {
                // re-enable the timer if we disabled it previously
                if (c->SBcount >= MB88_SERIAL_DISABLE_THRESH) c->serial_on = true;
                c->SBcount = 0;
            }
            c->sf = 0;
            break;
        case 0x28: c->st = c->cf ^ 1; break;                               // tstc
        case 0x29: c->st = c->zf ^ 1; break;                               // tstz
        case 0x2a:                                                         // sts
            MB88_WRMEM(c, MB88_GETEA(c), c->SB); UPDATE_ZF(c->SB); c->st = 1; break;
        case 0x2b:                                                         // ls
            c->SB = MB88_RDMEM(c, MB88_GETEA(c)); UPDATE_ZF(c->SB); c->st = 1; break;
        case 0x2c:                                                         // rts
            c->SI = (c->SI - 1) & 3; c->PC = c->SP[c->SI] & 0x3f;
            c->PA = (c->SP[c->SI] >> 6) & 0x1f; c->st = 1; break;
        case 0x2d:                                                         // neg
            c->A = (uint8_t)((~c->A) + 1); c->A &= 0x0f; UPDATE_ST_Z(c->A); break;
        case 0x2e:                                                         // c
            arg = MB88_RDMEM(c, MB88_GETEA(c)); arg -= c->A; UPDATE_CF(arg); arg &= 0x0f;
            UPDATE_ST_Z(arg); c->zf = c->st ^ 1; break;
        case 0x2f:                                                         // eor
            c->A ^= MB88_RDMEM(c, MB88_GETEA(c)); UPDATE_ST_Z(c->A); c->zf = c->st ^ 1; break;
        case 0x30: case 0x31: case 0x32: case 0x33:                        // sbit
            arg = MB88_RDMEM(c, MB88_GETEA(c)); MB88_WRMEM(c, MB88_GETEA(c), arg | (1 << (opcode & 3)));
            c->st = 1; break;
        case 0x34: case 0x35: case 0x36: case 0x37:                        // rbit
            arg = MB88_RDMEM(c, MB88_GETEA(c)); MB88_WRMEM(c, MB88_GETEA(c), arg & ~(1 << (opcode & 3)));
            c->st = 1; break;
        case 0x38: case 0x39: case 0x3a: case 0x3b:                        // tbit
            arg = MB88_RDMEM(c, MB88_GETEA(c)); c->st = (arg & (1 << (opcode & 3))) ? 0 : 1; break;
        case 0x3c:                                                         // rti
            c->in_irq = false;
            c->SI = (c->SI - 1) & 3;
            c->PC = c->SP[c->SI] & 0x3f;
            c->PA = (c->SP[c->SI] >> 6) & 0x1f;
            c->st = (c->SP[c->SI] >> 13) & 1;
            c->zf = (c->SP[c->SI] >> 14) & 1;
            c->cf = (c->SP[c->SI] >> 15) & 1;
            break;
        case 0x3d:                                                         // jpa imm
            c->PA = MB88_READOP(c, MB88_GETPC(c)) & 0x1f;
            c->PC = (uint8_t)(c->A * 4);
            oc++;
            c->st = 1;
            break;
        case 0x3e:                                                         // en imm
            mb88_pio_enable(c, c->pio | MB88_READOP(c, MB88_GETPC(c)));
            mb88_incpc(c); oc++; c->st = 1; break;
        case 0x3f:                                                         // dis imm
            mb88_pio_enable(c, c->pio & ~(MB88_READOP(c, MB88_GETPC(c))));
            mb88_incpc(c); oc++; c->st = 1; break;
        case 0x40: case 0x41: case 0x42: case 0x43:                        // setD
            arg = RD_R(0) & 0x0f; arg |= (1 << (opcode & 3)); WR_R(0, arg); c->st = 1; break;
        case 0x44: case 0x45: case 0x46: case 0x47:                        // rstD
            arg = RD_R(0) & 0x0f; arg &= ~(1 << (opcode & 3)); WR_R(0, arg); c->st = 1; break;
        case 0x48: case 0x49: case 0x4a: case 0x4b:                        // tstD
            arg = RD_R(2) & 0x0f; c->st = (arg & (1 << (opcode & 3))) ? 0 : 1; break;
        case 0x4c: case 0x4d: case 0x4e: case 0x4f:                        // tba
            c->st = (c->A & (1 << (opcode & 3))) ? 0 : 1; break;
        case 0x50: case 0x51: case 0x52: case 0x53:                        // xd
            arg = MB88_RDMEM(c, opcode & 3); MB88_WRMEM(c, (opcode & 3), c->A); c->A = arg;
            UPDATE_ZF(c->A); c->st = 1; break;
        case 0x54: case 0x55: case 0x56: case 0x57:                        // xyd
            arg = MB88_RDMEM(c, (opcode & 3) + 4); MB88_WRMEM(c, (opcode & 3) + 4, c->Y); c->Y = arg;
            UPDATE_ZF(c->Y); c->st = 1; break;
        case 0x58: case 0x59: case 0x5a: case 0x5b:
        case 0x5c: case 0x5d: case 0x5e: case 0x5f:                        // lxi
            c->X = opcode & 7; UPDATE_ZF(c->X); c->st = 1; break;
        case 0x60: case 0x61: case 0x62: case 0x63:
        case 0x64: case 0x65: case 0x66: case 0x67:                        // call imm
            arg = MB88_READOP(c, MB88_GETPC(c));
            mb88_incpc(c);
            oc++;
            if (TEST_ST()) {
                c->SP[c->SI] = (uint16_t)MB88_GETPC(c);
                c->SI = (c->SI + 1) & 3;
                c->PC = arg & 0x3f;
                c->PA = (uint8_t)(((opcode & 7) << 2) | (arg >> 6));
            }
            c->st = 1;
            break;
        case 0x68: case 0x69: case 0x6a: case 0x6b:
        case 0x6c: case 0x6d: case 0x6e: case 0x6f:                        // jpl imm
            arg = MB88_READOP(c, MB88_GETPC(c));
            mb88_incpc(c);
            oc++;
            if (TEST_ST()) {
                c->PC = arg & 0x3f;
                c->PA = (uint8_t)(((opcode & 7) << 2) | (arg >> 6));
            }
            c->st = 1;
            break;
        case 0x70: case 0x71: case 0x72: case 0x73:
        case 0x74: case 0x75: case 0x76: case 0x77:
        case 0x78: case 0x79: case 0x7a: case 0x7b:
        case 0x7c: case 0x7d: case 0x7e: case 0x7f:                        // ai
            arg = opcode & 0x0f; arg += c->A; UPDATE_ST_C(arg); c->cf = c->st ^ 1;
            c->A = arg & 0x0f; UPDATE_ZF(c->A); break;
        case 0x80: case 0x81: case 0x82: case 0x83:
        case 0x84: case 0x85: case 0x86: case 0x87:
        case 0x88: case 0x89: case 0x8a: case 0x8b:
        case 0x8c: case 0x8d: case 0x8e: case 0x8f:                        // lyi
            c->Y = opcode & 0x0f; UPDATE_ZF(c->Y); c->st = 1; break;
        case 0x90: case 0x91: case 0x92: case 0x93:
        case 0x94: case 0x95: case 0x96: case 0x97:
        case 0x98: case 0x99: case 0x9a: case 0x9b:
        case 0x9c: case 0x9d: case 0x9e: case 0x9f:                        // li
            c->A = opcode & 0x0f; UPDATE_ZF(c->A); c->st = 1; break;
        case 0xa0: case 0xa1: case 0xa2: case 0xa3:
        case 0xa4: case 0xa5: case 0xa6: case 0xa7:
        case 0xa8: case 0xa9: case 0xaa: case 0xab:
        case 0xac: case 0xad: case 0xae: case 0xaf:                        // cyi
            arg = (opcode & 0x0f) - c->Y; UPDATE_CF(arg); arg &= 0x0f;
            UPDATE_ST_Z(arg); c->zf = c->st ^ 1; break;
        case 0xb0: case 0xb1: case 0xb2: case 0xb3:
        case 0xb4: case 0xb5: case 0xb6: case 0xb7:
        case 0xb8: case 0xb9: case 0xba: case 0xbb:
        case 0xbc: case 0xbd: case 0xbe: case 0xbf:                        // ci
            arg = (opcode & 0x0f) - c->A; UPDATE_CF(arg); arg &= 0x0f;
            UPDATE_ST_Z(arg); c->zf = c->st ^ 1; break;
        default:                                                           // jmp
            if (TEST_ST())
                c->PC = opcode & 0x3f;
            c->st = 1;
            break;
        }

        // update cycle count, also update interrupts, serial and timer flags
        mb88_burn_cycles(c, oc);

        // ⚡ salto dell'attesa (vedi la struct): solo dopo il salto all'indietro
        if (c->idle_period && pc_ora == c->idle_back && MB88_GETPC(c) == c->idle_pc &&
            !(c->pending_irq & c->pio) && !(c->pio & (0x80 | MB88_INT_CAUSE_SERIAL)) &&
            !c->in_irq && c->icount > c->idle_period) {
            const int giri = (c->icount - 1) / c->idle_period;   // ne resta almeno uno vero
            if (giri > 0) {
                mb88_burn_cycles(c, giri * c->idle_period);
                c->n_saltati += (uint32_t)giri;
            }
        }
    }
    return c->icount;
}

#undef UPDATE_ST_C
#undef UPDATE_ST_Z
#undef UPDATE_CF
#undef UPDATE_ZF
#undef TEST_ST
#undef TEST_CF
#undef RD_R
#undef WR_R

// ============================================================================
// MCS-51 (8051 / 8751) — core per CABINATONE.  Vedi mcs51.h.
//
// Trascritto dal manuale Intel MCS-51 (set di istruzioni, tabella dei cicli,
// DA A, indirizzamento a bit) e NON da un'altra implementazione: l'unico modo
// di verificarlo era contro la fonte ([[feedback_verify_against_source_not_copy]]).
//
// ⛔⛔ DUE COSE CHE NON SI INDOVINANO, e che rompono in silenzio se sbagliate:
//  1. **Sopra 0x7F, DIRETTO e INDIRETTO sono due spazi diversi.** `MOV A,80h`
//     legge la porta P0 (SFR); `MOV R0,#80h / MOV A,@R0` legge la RAM interna
//     alta. Confonderli fa "quasi funzionare" tutto e sbagliare le variabili.
//  2. **`DA A` somma 6, non 9.** E' esattamente l'errore che era gia' costato
//     l'audio di Shinobi nel core i8048 di questo progetto
//     ([[shinobi_cabinatone_port]]): la' `DA A` sommava 9 e il ritardo fra i
//     campioni non arrivava mai a zero. Qui e' scritto con la formula del
//     manuale e il riporto trattato in due passi.
// ============================================================================
#include "mcs51.h"
#include <string.h>

#define ACC  (c->sfr[SFR_ACC - 0x80])
#define BREG (c->sfr[SFR_B   - 0x80])
#define PSW  (c->sfr[SFR_PSW - 0x80])
#define SPR  (c->sfr[SFR_SP  - 0x80])
#define DPTR (((uint16_t)c->sfr[SFR_DPH - 0x80] << 8) | c->sfr[SFR_DPL - 0x80])

// cicli macchina per opcode (manuale MCS-51). 1 salvo dove indicato.
static const uint8_t CICLI[256] = {
/*0*/ 1,2,2,1,1,1,1,1, 1,1,1,1,1,1,1,1,
/*1*/ 2,2,2,1,1,1,1,1, 1,1,1,1,1,1,1,1,
/*2*/ 2,2,2,1,1,1,1,1, 1,1,1,1,1,1,1,1,
/*3*/ 2,2,2,1,1,1,1,1, 1,1,1,1,1,1,1,1,
/*4*/ 2,2,1,2,1,1,1,1, 1,1,1,1,1,1,1,1,
/*5*/ 2,2,1,2,1,1,1,1, 1,1,1,1,1,1,1,1,
/*6*/ 2,2,1,2,1,1,1,1, 1,1,1,1,1,1,1,1,
/*7*/ 2,2,2,2,1,2,1,1, 1,1,1,1,1,1,1,1,
/*8*/ 2,2,2,2,4,2,2,2, 2,2,2,2,2,2,2,2,
/*9*/ 2,2,2,2,1,1,1,1, 1,1,1,1,1,1,1,1,
/*A*/ 2,2,1,2,4,1,2,2, 2,2,2,2,2,2,2,2,
/*B*/ 2,2,1,1,2,2,2,2, 2,2,2,2,2,2,2,2,
/*C*/ 2,2,1,1,1,1,1,1, 1,1,1,1,1,1,1,1,
/*D*/ 2,2,1,1,1,2,1,1, 2,2,2,2,2,2,2,2,
/*E*/ 2,2,2,2,1,1,1,1, 1,1,1,1,1,1,1,1,
/*F*/ 2,2,2,2,1,1,1,1, 1,1,1,1,1,1,1,1,
};

static inline uint8_t fetch(mcs51_t *c) { return c->rom[(c->pc++) & c->rom_mask]; }
static inline uint8_t *regs(mcs51_t *c) { return &c->ram[(PSW & (MCS51_RS0 | MCS51_RS1)) >> 3 << 3]; }

// parita' di ACC: bit 0 del PSW, aggiornata a ogni scrittura dell'accumulatore
static inline void par(mcs51_t *c)
{
    uint8_t v = ACC, p = 0;
    while (v) { p ^= (v & 1); v >>= 1; }
    PSW = (uint8_t)((PSW & ~MCS51_P) | p);
}

// ---- lettura/scrittura DIRETTA (sopra 0x7F sono gli SFR) -------------------
static uint8_t rd_dir(mcs51_t *c, uint8_t a)
{
    if (a < 0x80) return c->ram[a];
    // le porte si leggono dal PIEDINO, non dal latch
    if ((a == SFR_P0 || a == SFR_P1 || a == SFR_P2 || a == SFR_P3) && c->port_r) {
        const int p = (a - SFR_P0) >> 4;
        return (uint8_t)(c->port_r(p) & c->sfr[a - 0x80]);
    }
    return c->sfr[a - 0x80];
}

static void wr_dir(mcs51_t *c, uint8_t a, uint8_t v)
{
    if (a < 0x80) { c->ram[a] = v; return; }
    c->sfr[a - 0x80] = v;
    if (a == SFR_ACC) par(c);
    else if ((a == SFR_P0 || a == SFR_P1 || a == SFR_P2 || a == SFR_P3) && c->port_w)
        c->port_w((a - SFR_P0) >> 4, v);
}

// ---- indirizzamento a BIT ---------------------------------------------------
// b < 0x80  -> RAM interna 0x20..0x2F
// b >= 0x80 -> SFR indirizzabili a bit (byte = b & 0xF8)
static inline uint8_t bit_byte(uint8_t b) { return (b < 0x80) ? (uint8_t)(0x20 + (b >> 3)) : (uint8_t)(b & 0xF8); }
static inline uint8_t bit_mask(uint8_t b) { return (uint8_t)(1u << (b & 7)); }

static uint8_t rd_bit(mcs51_t *c, uint8_t b)
{
    return (uint8_t)((rd_dir(c, bit_byte(b)) & bit_mask(b)) ? 1 : 0);
}
static void wr_bit(mcs51_t *c, uint8_t b, int v)
{
    const uint8_t a = bit_byte(b), m = bit_mask(b);
    uint8_t x = (a < 0x80) ? c->ram[a] : c->sfr[a - 0x80];   // latch, non piedino
    x = (uint8_t)(v ? (x | m) : (x & ~m));
    wr_dir(c, a, x);
}

static inline void push(mcs51_t *c, uint8_t v) { c->ram[++SPR] = v; }
static inline uint8_t pop(mcs51_t *c) { return c->ram[SPR--]; }

// ---- timer 0 e 1 ------------------------------------------------------------
// modi 0 (13 bit), 1 (16 bit), 2 (8 bit con ricarica). Il modo 3 e' raro e qui
// si comporta come lo 0: se un gioco lo usasse davvero si vedrebbe, perche' i
// suoi interrupt non arriverebbero mai.
static void tick_timer(mcs51_t *c, int t, int n)
{
    const uint8_t tmod = c->sfr[SFR_TMOD - 0x80] >> (t * 4);
    uint8_t *tcon = &c->sfr[SFR_TCON - 0x80];
    const uint8_t tr = (uint8_t)(t ? 0x40 : 0x10);
    if (!(*tcon & tr)) return;          // fermo
    if (tmod & 0x04) return;            // contatore di eventi esterni: non cablato
    uint8_t *tl = &c->sfr[(t ? SFR_TL1 : SFR_TL0) - 0x80];
    uint8_t *th = &c->sfr[(t ? SFR_TH1 : SFR_TH0) - 0x80];
    const uint8_t tf = (uint8_t)(t ? 0x80 : 0x20);

    switch (tmod & 3) {
        case 2: {                        // 8 bit con ricarica da TH
            int v = *tl + n;
            while (v > 0xFF) { v -= 0x100 - *th; *tcon |= tf; }
            *tl = (uint8_t)v;
            break;
        }
        case 1: {                        // 16 bit
            uint32_t v = (uint32_t)((*th << 8) | *tl) + (uint32_t)n;
            if (v > 0xFFFF) *tcon |= tf;
            *th = (uint8_t)(v >> 8); *tl = (uint8_t)v;
            break;
        }
        default: {                       // 13 bit: TL 5 bit + TH 8
            uint32_t v = (uint32_t)((*th << 5) | (*tl & 0x1F)) + (uint32_t)n;
            if (v > 0x1FFF) *tcon |= tf;
            *th = (uint8_t)((v >> 5) & 0xFF); *tl = (uint8_t)(v & 0x1F);
            break;
        }
    }
}

static void tick(mcs51_t *c, int n)
{
    tick_timer(c, 0, n);
    tick_timer(c, 1, n);
    // interrupt esterni: IT=1 -> sul FRONTE, IT=0 -> sul LIVELLO
    uint8_t *tcon = &c->sfr[SFR_TCON - 0x80];
    if (*tcon & 0x01) { if (c->int0_line && !c->int0_prec) *tcon |= 0x02; }
    else              { if (c->int0_line) *tcon |= 0x02; else *tcon &= (uint8_t)~0x02; }
    if (*tcon & 0x04) { if (c->int1_line && !c->int1_prec) *tcon |= 0x08; }
    else              { if (c->int1_line) *tcon |= 0x08; else *tcon &= (uint8_t)~0x08; }
    c->int0_prec = c->int0_line;
    c->int1_prec = c->int1_line;
}

// ---- interrupt --------------------------------------------------------------
static void chiama(mcs51_t *c, uint16_t vett, int prio)
{
    push(c, (uint8_t)c->pc);
    push(c, (uint8_t)(c->pc >> 8));
    c->pc = vett;
    c->in_irq = (uint8_t)(prio + 1);
    c->cicli += 2;
}

static void servi_irq(mcs51_t *c)
{
    const uint8_t ie = c->sfr[SFR_IE - 0x80];
    if (!(ie & 0x80)) return;                     // EA
    uint8_t *tcon = &c->sfr[SFR_TCON - 0x80];

    // ⭐⭐⭐ USCITA RAPIDA. Questa funzione gira PRIMA DI OGNI ISTRUZIONE, e
    // senza questa riga costruisce ogni volta sullo stack la tabella delle
    // quattro sorgenti — e la costruisce DUE volte, una per livello di
    // priorita'. Su Golden Axe sono ~8.000 istruzioni MCS-51 per quadro, cioe'
    // ~16.000 tabelle inizializzate per quadro **per non fare niente**: il
    // misuratore sul cabinato ha dato 7.048 us per l'MCU, pari a **254 cicli
    // host per ciclo macchina** di un 8 bit che fa pochissimo.
    // ✅ Se nessuna sorgente e' insieme ABILITATA e PENDENTE non c'e' niente da
    // servire, e il ciclo sotto lo scoprirebbe comunque scartandole tutte con
    // `if (!s[i].abil || !s[i].pend) continue;`. Equivalente per costruzione.
    // (E' [[feedback_ottimizzare_contando_accessi]]: la funzione piccola e
    // innocua eseguita centomila volte.)
    {
        const uint8_t t = *tcon;
        const uint8_t pend = (uint8_t)(((t & 0x02) ? 0x01 : 0) |   // INT0
                                       ((t & 0x20) ? 0x02 : 0) |   // Timer 0
                                       ((t & 0x08) ? 0x04 : 0) |   // INT1
                                       ((t & 0x80) ? 0x08 : 0));   // Timer 1
        if (!(pend & ie & 0x0F)) return;
    }

    const uint8_t ip = c->sfr[SFR_IP - 0x80];

    // due giri: prima le sorgenti ad alta priorita', poi le altre
    for (int alta = 1; alta >= 0; alta--) {
        if (c->in_irq > (uint8_t)alta) continue;  // gia' dentro una >= a questa
        struct { uint8_t abil, pend, prio; uint16_t vett; uint8_t azzera; } s[4] = {
            { (uint8_t)(ie & 0x01), (uint8_t)(*tcon & 0x02), (uint8_t)(ip & 0x01), 0x0003, 0x02 },
            { (uint8_t)(ie & 0x02), (uint8_t)(*tcon & 0x20), (uint8_t)(ip & 0x02), 0x000B, 0x20 },
            { (uint8_t)(ie & 0x04), (uint8_t)(*tcon & 0x08), (uint8_t)(ip & 0x04), 0x0013, 0x08 },
            { (uint8_t)(ie & 0x08), (uint8_t)(*tcon & 0x80), (uint8_t)(ip & 0x08), 0x001B, 0x80 },
        };
        for (int i = 0; i < 4; i++) {
            if (!s[i].abil || !s[i].pend) continue;
            if ((s[i].prio ? 1 : 0) != alta) continue;
            // ⚠️ il flag dell'interrupt ESTERNO si azzera da solo solo se e' a
            // FRONTE; a livello lo tiene alto il piedino ed e' giusto cosi'.
            if (i == 0 && (*tcon & 0x01)) *tcon &= (uint8_t)~0x02;
            else if (i == 2 && (*tcon & 0x04)) *tcon &= (uint8_t)~0x08;
            else if (i == 1 || i == 3) *tcon &= (uint8_t)~s[i].azzera;
            c->fermo = 0;
            chiama(c, s[i].vett, alta);
            return;
        }
    }
}

// ============================================================================
void mcs51_reset(mcs51_t *c, const uint8_t *rom, uint32_t rom_size)
{
    memset(c, 0, sizeof(*c));
    c->rom = rom;
    c->rom_mask = rom_size - 1;
    SPR = 0x07;                       // il manuale: SP = 07h al reset
    c->sfr[SFR_P0 - 0x80] = 0xFF;
    c->sfr[SFR_P1 - 0x80] = 0xFF;
    c->sfr[SFR_P2 - 0x80] = 0xFF;
    c->sfr[SFR_P3 - 0x80] = 0xFF;
    c->pc = 0;
}

void mcs51_set_int0(mcs51_t *c, int alto) { c->int0_line = (uint8_t)(alto ? 1 : 0); }
void mcs51_set_int1(mcs51_t *c, int alto) { c->int1_line = (uint8_t)(alto ? 1 : 0); }

int mcs51_run(mcs51_t *c, int cicli)
{
    c->cicli = 0;
    while (c->cicli < cicli) {
        servi_irq(c);
        if (c->fermo) {                    // IDLE: il tempo passa, il PC no
            const int n = cicli - c->cicli;
            c->cicli = cicli;
            tick(c, n);
            break;
        }
        const uint8_t op = fetch(c);
        const int base = CICLI[op];
        c->cicli += base;
        uint8_t *R = regs(c);

        switch (op) {
        // ---------------------------------------------------------- controllo
        case 0x00: break;                                            // NOP
        case 0x02: { const uint8_t h = fetch(c), l = fetch(c);        // LJMP
                     c->pc = (uint16_t)((h << 8) | l); break; }
        case 0x12: { const uint8_t h = fetch(c), l = fetch(c);        // LCALL
                     push(c, (uint8_t)c->pc); push(c, (uint8_t)(c->pc >> 8));
                     c->pc = (uint16_t)((h << 8) | l); break; }
        case 0x22: { const uint8_t h = pop(c), l = pop(c);            // RET
                     c->pc = (uint16_t)((h << 8) | l); break; }
        case 0x32: { const uint8_t h = pop(c), l = pop(c);            // RETI
                     c->pc = (uint16_t)((h << 8) | l); c->in_irq = 0; break; }
        case 0x80: { const int8_t r = (int8_t)fetch(c); c->pc = (uint16_t)(c->pc + r); break; }  // SJMP
        case 0x73: c->pc = (uint16_t)(DPTR + ACC); break;             // JMP @A+DPTR

        // ---- AJMP / ACALL: 11 bit dentro la pagina da 2 KB del PC che SEGUE --
        case 0x01: case 0x21: case 0x41: case 0x61:
        case 0x81: case 0xA1: case 0xC1: case 0xE1: {
            const uint8_t l = fetch(c);
            c->pc = (uint16_t)((c->pc & 0xF800) | ((op & 0xE0) << 3) | l);
            break; }
        case 0x11: case 0x31: case 0x51: case 0x71:
        case 0x91: case 0xB1: case 0xD1: case 0xF1: {
            const uint8_t l = fetch(c);
            push(c, (uint8_t)c->pc); push(c, (uint8_t)(c->pc >> 8));
            c->pc = (uint16_t)((c->pc & 0xF800) | ((op & 0xE0) << 3) | l);
            break; }

        // ---------------------------------------------------------- salti
        case 0x40: { const int8_t r = (int8_t)fetch(c); if (PSW & MCS51_CY) c->pc = (uint16_t)(c->pc + r); break; }
        case 0x50: { const int8_t r = (int8_t)fetch(c); if (!(PSW & MCS51_CY)) c->pc = (uint16_t)(c->pc + r); break; }
        case 0x60: { const int8_t r = (int8_t)fetch(c); if (ACC == 0) c->pc = (uint16_t)(c->pc + r); break; }
        case 0x70: { const int8_t r = (int8_t)fetch(c); if (ACC != 0) c->pc = (uint16_t)(c->pc + r); break; }
        case 0x20: { const uint8_t b = fetch(c); const int8_t r = (int8_t)fetch(c);
                     if (rd_bit(c, b)) c->pc = (uint16_t)(c->pc + r); break; }
        case 0x30: { const uint8_t b = fetch(c); const int8_t r = (int8_t)fetch(c);
                     if (!rd_bit(c, b)) c->pc = (uint16_t)(c->pc + r); break; }
        case 0x10: { const uint8_t b = fetch(c); const int8_t r = (int8_t)fetch(c);
                     if (rd_bit(c, b)) { wr_bit(c, b, 0); c->pc = (uint16_t)(c->pc + r); } break; }

        // ---------------------------------------------------------- aritmetica
        case 0x04: ACC++; par(c); break;                              // INC A
        case 0x05: { const uint8_t a = fetch(c); wr_dir(c, a, (uint8_t)(rd_dir(c, a) + 1)); break; }
        case 0x06: case 0x07: c->ram[R[op & 1]]++; break;
        case 0x08: case 0x09: case 0x0A: case 0x0B:
        case 0x0C: case 0x0D: case 0x0E: case 0x0F: R[op & 7]++; break;
        case 0x14: ACC--; par(c); break;                              // DEC A
        case 0x15: { const uint8_t a = fetch(c); wr_dir(c, a, (uint8_t)(rd_dir(c, a) - 1)); break; }
        case 0x16: case 0x17: c->ram[R[op & 1]]--; break;
        case 0x18: case 0x19: case 0x1A: case 0x1B:
        case 0x1C: case 0x1D: case 0x1E: case 0x1F: R[op & 7]--; break;
        case 0xA3: { uint16_t d = (uint16_t)(DPTR + 1);                // INC DPTR
                     c->sfr[SFR_DPH - 0x80] = (uint8_t)(d >> 8);
                     c->sfr[SFR_DPL - 0x80] = (uint8_t)d; break; }

        case 0x24: case 0x25: case 0x26: case 0x27:                   // ADD
        case 0x28: case 0x29: case 0x2A: case 0x2B:
        case 0x2C: case 0x2D: case 0x2E: case 0x2F:
        case 0x34: case 0x35: case 0x36: case 0x37:                   // ADDC
        case 0x38: case 0x39: case 0x3A: case 0x3B:
        case 0x3C: case 0x3D: case 0x3E: case 0x3F: {
            uint8_t v;
            const uint8_t lo = (uint8_t)(op & 0x0F);
            if (lo == 4)      v = fetch(c);
            else if (lo == 5) v = rd_dir(c, fetch(c));
            else if (lo <= 7) v = c->ram[R[lo & 1]];
            else              v = R[lo & 7];
            const uint8_t cy = (uint8_t)((op >= 0x34 && (PSW & MCS51_CY)) ? 1 : 0);
            const uint16_t s = (uint16_t)(ACC + v + cy);
            const uint8_t r7 = (uint8_t)(((ACC & 0x7F) + (v & 0x7F) + cy) >> 7);
            PSW &= (uint8_t)~(MCS51_CY | MCS51_AC | MCS51_OV);
            if (s > 0xFF) PSW |= MCS51_CY;
            if (((ACC & 0x0F) + (v & 0x0F) + cy) > 0x0F) PSW |= MCS51_AC;
            if (r7 ^ ((s > 0xFF) ? 1 : 0)) PSW |= MCS51_OV;
            ACC = (uint8_t)s; par(c); break; }

        case 0x94: case 0x95: case 0x96: case 0x97:                   // SUBB
        case 0x98: case 0x99: case 0x9A: case 0x9B:
        case 0x9C: case 0x9D: case 0x9E: case 0x9F: {
            uint8_t v;
            const uint8_t lo = (uint8_t)(op & 0x0F);
            if (lo == 4)      v = fetch(c);
            else if (lo == 5) v = rd_dir(c, fetch(c));
            else if (lo <= 7) v = c->ram[R[lo & 1]];
            else              v = R[lo & 7];
            const uint8_t cy = (uint8_t)((PSW & MCS51_CY) ? 1 : 0);
            const int16_t s = (int16_t)(ACC - v - cy);
            const int r7 = ((ACC & 0x7F) - (v & 0x7F) - cy) < 0;
            PSW &= (uint8_t)~(MCS51_CY | MCS51_AC | MCS51_OV);
            if (s < 0) PSW |= MCS51_CY;
            if (((ACC & 0x0F) - (v & 0x0F) - cy) < 0) PSW |= MCS51_AC;
            if (r7 ^ ((s < 0) ? 1 : 0)) PSW |= MCS51_OV;
            ACC = (uint8_t)s; par(c); break; }

        case 0xA4: {                                                  // MUL AB
            const uint16_t p = (uint16_t)(ACC * BREG);
            ACC = (uint8_t)p; BREG = (uint8_t)(p >> 8);
            PSW &= (uint8_t)~(MCS51_CY | MCS51_OV);
            if (BREG) PSW |= MCS51_OV;
            par(c); break; }
        case 0x84: {                                                  // DIV AB
            PSW &= (uint8_t)~(MCS51_CY | MCS51_OV);
            if (BREG == 0) PSW |= MCS51_OV;
            else { const uint8_t q = (uint8_t)(ACC / BREG), r = (uint8_t)(ACC % BREG);
                   ACC = q; BREG = r; }
            par(c); break; }

        case 0xD4: {                                                  // DA A
            // ⛔ SEI, non nove. E il riporto va guardato DUE volte: prima sul
            // nibble basso, poi su quello alto.
            uint16_t a = ACC;
            if ((a & 0x0F) > 9 || (PSW & MCS51_AC)) {
                a += 6;
                if (a > 0xFF) PSW |= MCS51_CY;
            }
            if (((a & 0xF0) > 0x90) || (PSW & MCS51_CY)) {
                a += 0x60;
                PSW |= MCS51_CY;
            }
            ACC = (uint8_t)a; par(c); break; }

        // ---------------------------------------------------------- logiche
        case 0x44: case 0x45: case 0x46: case 0x47:                   // ORL A,src
        case 0x48: case 0x49: case 0x4A: case 0x4B:
        case 0x4C: case 0x4D: case 0x4E: case 0x4F:
        case 0x54: case 0x55: case 0x56: case 0x57:                   // ANL A,src
        case 0x58: case 0x59: case 0x5A: case 0x5B:
        case 0x5C: case 0x5D: case 0x5E: case 0x5F:
        case 0x64: case 0x65: case 0x66: case 0x67:                   // XRL A,src
        case 0x68: case 0x69: case 0x6A: case 0x6B:
        case 0x6C: case 0x6D: case 0x6E: case 0x6F: {
            uint8_t v;
            const uint8_t lo = (uint8_t)(op & 0x0F);
            if (lo == 4)      v = fetch(c);
            else if (lo == 5) v = rd_dir(c, fetch(c));
            else if (lo <= 7) v = c->ram[R[lo & 1]];
            else              v = R[lo & 7];
            if (op < 0x54)      ACC |= v;
            else if (op < 0x64) ACC &= v;
            else                ACC ^= v;
            par(c); break; }
        case 0x42: case 0x52: case 0x62: {                            // OP direct,A
            const uint8_t a = fetch(c); uint8_t x = rd_dir(c, a);
            if (op == 0x42) x |= ACC; else if (op == 0x52) x &= ACC; else x ^= ACC;
            wr_dir(c, a, x); break; }
        case 0x43: case 0x53: case 0x63: {                            // OP direct,#imm
            const uint8_t a = fetch(c), i = fetch(c); uint8_t x = rd_dir(c, a);
            if (op == 0x43) x |= i; else if (op == 0x53) x &= i; else x ^= i;
            wr_dir(c, a, x); break; }
        case 0xF4: ACC = (uint8_t)~ACC; par(c); break;                // CPL A
        case 0xE4: ACC = 0; par(c); break;                            // CLR A
        case 0xC4: ACC = (uint8_t)((ACC >> 4) | (ACC << 4)); par(c); break;   // SWAP A
        case 0x03: ACC = (uint8_t)((ACC >> 1) | (ACC << 7)); par(c); break;   // RR A
        case 0x23: ACC = (uint8_t)((ACC << 1) | (ACC >> 7)); par(c); break;   // RL A
        case 0x13: { const uint8_t nc = (uint8_t)(ACC & 1);            // RRC A
                     ACC = (uint8_t)((ACC >> 1) | ((PSW & MCS51_CY) ? 0x80 : 0));
                     PSW = (uint8_t)((PSW & ~MCS51_CY) | (nc ? MCS51_CY : 0)); par(c); break; }
        case 0x33: { const uint8_t nc = (uint8_t)(ACC >> 7);           // RLC A
                     ACC = (uint8_t)((ACC << 1) | ((PSW & MCS51_CY) ? 1 : 0));
                     PSW = (uint8_t)((PSW & ~MCS51_CY) | (nc ? MCS51_CY : 0)); par(c); break; }

        // ---------------------------------------------------------- bit
        case 0xC3: PSW &= (uint8_t)~MCS51_CY; break;                  // CLR C
        case 0xD3: PSW |= MCS51_CY; break;                            // SETB C
        case 0xB3: PSW ^= MCS51_CY; break;                            // CPL C
        case 0xC2: wr_bit(c, fetch(c), 0); break;                     // CLR bit
        case 0xD2: wr_bit(c, fetch(c), 1); break;                     // SETB bit
        case 0xB2: { const uint8_t b = fetch(c); wr_bit(c, b, !rd_bit(c, b)); break; }
        case 0xA2: { const uint8_t b = fetch(c);                       // MOV C,bit
                     PSW = (uint8_t)((PSW & ~MCS51_CY) | (rd_bit(c, b) ? MCS51_CY : 0)); break; }
        case 0x92: wr_bit(c, fetch(c), (PSW & MCS51_CY) ? 1 : 0); break;      // MOV bit,C
        case 0x72: { const uint8_t b = fetch(c); if (rd_bit(c, b)) PSW |= MCS51_CY; break; }        // ORL C,bit
        case 0xA0: { const uint8_t b = fetch(c); if (!rd_bit(c, b)) PSW |= MCS51_CY; break; }       // ORL C,/bit
        case 0x82: { const uint8_t b = fetch(c); if (!rd_bit(c, b)) PSW &= (uint8_t)~MCS51_CY; break; } // ANL C,bit
        case 0xB0: { const uint8_t b = fetch(c); if (rd_bit(c, b)) PSW &= (uint8_t)~MCS51_CY; break; }  // ANL C,/bit

        // ---------------------------------------------------------- MOV
        case 0x74: ACC = fetch(c); par(c); break;
        case 0x75: { const uint8_t a = fetch(c), i = fetch(c); wr_dir(c, a, i); break; }
        case 0x76: case 0x77: c->ram[R[op & 1]] = fetch(c); break;
        case 0x78: case 0x79: case 0x7A: case 0x7B:
        case 0x7C: case 0x7D: case 0x7E: case 0x7F: R[op & 7] = fetch(c); break;
        case 0x85: { /* MOV direct,direct — ⚠️ nel codice macchina viene PRIMA la
                        SORGENTE e poi la destinazione: al contrario del mnemonico. */
                     const uint8_t src = fetch(c), dst = fetch(c);
                     wr_dir(c, dst, rd_dir(c, src)); break; }
        case 0x86: case 0x87: { const uint8_t a = fetch(c); wr_dir(c, a, c->ram[R[op & 1]]); break; }
        case 0x88: case 0x89: case 0x8A: case 0x8B:
        case 0x8C: case 0x8D: case 0x8E: case 0x8F: { const uint8_t a = fetch(c); wr_dir(c, a, R[op & 7]); break; }
        case 0x90: { const uint8_t h = fetch(c), l = fetch(c);
                     c->sfr[SFR_DPH - 0x80] = h; c->sfr[SFR_DPL - 0x80] = l; break; }
        case 0xA6: case 0xA7: { const uint8_t a = fetch(c); c->ram[R[op & 1]] = rd_dir(c, a); break; }
        case 0xA8: case 0xA9: case 0xAA: case 0xAB:
        case 0xAC: case 0xAD: case 0xAE: case 0xAF: { const uint8_t a = fetch(c); R[op & 7] = rd_dir(c, a); break; }
        case 0xE5: ACC = rd_dir(c, fetch(c)); par(c); break;
        case 0xE6: case 0xE7: ACC = c->ram[R[op & 1]]; par(c); break;
        case 0xE8: case 0xE9: case 0xEA: case 0xEB:
        case 0xEC: case 0xED: case 0xEE: case 0xEF: ACC = R[op & 7]; par(c); break;
        case 0xF5: wr_dir(c, fetch(c), ACC); break;
        case 0xF6: case 0xF7: c->ram[R[op & 1]] = ACC; break;
        case 0xF8: case 0xF9: case 0xFA: case 0xFB:
        case 0xFC: case 0xFD: case 0xFE: case 0xFF: R[op & 7] = ACC; break;

        case 0xC0: push(c, rd_dir(c, fetch(c))); break;               // PUSH
        case 0xD0: { const uint8_t a = fetch(c); wr_dir(c, a, pop(c)); break; }   // POP

        case 0xC5: { const uint8_t a = fetch(c), t = rd_dir(c, a);    // XCH A,direct
                     wr_dir(c, a, ACC); ACC = t; par(c); break; }
        case 0xC6: case 0xC7: { const uint8_t t = c->ram[R[op & 1]];
                     c->ram[R[op & 1]] = ACC; ACC = t; par(c); break; }
        case 0xC8: case 0xC9: case 0xCA: case 0xCB:
        case 0xCC: case 0xCD: case 0xCE: case 0xCF: { const uint8_t t = R[op & 7];
                     R[op & 7] = ACC; ACC = t; par(c); break; }
        case 0xD6: case 0xD7: { /* XCHD: solo il nibble basso */
                     const uint8_t p = R[op & 1], t = c->ram[p];
                     c->ram[p] = (uint8_t)((t & 0xF0) | (ACC & 0x0F));
                     ACC = (uint8_t)((ACC & 0xF0) | (t & 0x0F)); par(c); break; }

        // ---------------------------------------------------------- MOVC / MOVX
        case 0x83: ACC = c->rom[(c->pc + ACC) & c->rom_mask]; par(c); break;   // MOVC A,@A+PC
        case 0x93: ACC = c->rom[(DPTR + ACC) & c->rom_mask]; par(c); break;    // MOVC A,@A+DPTR
        case 0xE0: ACC = c->movx_r ? c->movx_r(DPTR) : 0xFF; par(c); break;
        case 0xF0: if (c->movx_w) c->movx_w(DPTR, ACC); break;
        case 0xE2: case 0xE3: {   // ⭐ MOVX @Ri: indirizzo a 8 BIT, con P2 in alto
            const uint16_t a = (uint16_t)((c->sfr[SFR_P2 - 0x80] << 8) | R[op & 1]);
            ACC = c->movx_r ? c->movx_r(a) : 0xFF; par(c); break; }
        case 0xF2: case 0xF3: {
            const uint16_t a = (uint16_t)((c->sfr[SFR_P2 - 0x80] << 8) | R[op & 1]);
            if (c->movx_w) c->movx_w(a, ACC); break; }

        // ---------------------------------------------------------- CJNE / DJNZ
        case 0xB4: case 0xB5: {                                       // CJNE A,src,rel
            const uint8_t v = (op == 0xB4) ? fetch(c) : rd_dir(c, fetch(c));
            const int8_t r = (int8_t)fetch(c);
            PSW = (uint8_t)((PSW & ~MCS51_CY) | ((ACC < v) ? MCS51_CY : 0));
            if (ACC != v) c->pc = (uint16_t)(c->pc + r); break; }
        case 0xB6: case 0xB7: {                                       // CJNE @Ri,#imm,rel
            const uint8_t x = c->ram[R[op & 1]], i = fetch(c);
            const int8_t r = (int8_t)fetch(c);
            PSW = (uint8_t)((PSW & ~MCS51_CY) | ((x < i) ? MCS51_CY : 0));
            if (x != i) c->pc = (uint16_t)(c->pc + r); break; }
        case 0xB8: case 0xB9: case 0xBA: case 0xBB:
        case 0xBC: case 0xBD: case 0xBE: case 0xBF: {                 // CJNE Rn,#imm,rel
            const uint8_t x = R[op & 7], i = fetch(c);
            const int8_t r = (int8_t)fetch(c);
            PSW = (uint8_t)((PSW & ~MCS51_CY) | ((x < i) ? MCS51_CY : 0));
            if (x != i) c->pc = (uint16_t)(c->pc + r); break; }
        case 0xD5: {                                                  // DJNZ direct,rel
            const uint8_t a = fetch(c); const int8_t r = (int8_t)fetch(c);
            const uint8_t x = (uint8_t)(rd_dir(c, a) - 1); wr_dir(c, a, x);
            if (x) c->pc = (uint16_t)(c->pc + r); break; }
        case 0xD8: case 0xD9: case 0xDA: case 0xDB:
        case 0xDC: case 0xDD: case 0xDE: case 0xDF: {                 // DJNZ Rn,rel
            const int8_t r = (int8_t)fetch(c);
            if (--R[op & 7]) c->pc = (uint16_t)(c->pc + r); break; }

        default: break;      // 0xA5 e' l'unico opcode non assegnato: si ignora
        }

        // PCON bit0 = IDLE: la CPU si ferma finche' non arriva un interrupt
        if (c->sfr[SFR_PCON - 0x80] & 1) { c->fermo = 1; c->sfr[SFR_PCON - 0x80] &= (uint8_t)~1; }
        tick(c, base);
    }
    return c->cicli;
}

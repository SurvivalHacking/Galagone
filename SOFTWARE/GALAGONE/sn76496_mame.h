// ============================================================================
// sn76496_mame.h — il chip SN76489 / SN76489A trascritto da MAME, per il
// CABINATONE. Usato da GREEN BERET (un SN76489A) e LADY BUG (due SN76489).
//
// Fonte: `src/devices/sound/sn76496.cpp` di OGGI (letto, non riassunto):
//   · il chip gira a clock/2 campioni al secondo, e ogni `clock_divider` (8)
//     campioni fa UN passo: cioe' un passo ogni 16 periodi di clock;
//   · tono: `count--; if (count <= 0) { output ^= 1; count = period; }`
//     -> f = clock / (32 x periodo); **periodo 0 vale 0x400**;
//   · rumore: `period[3] = 1 << (5 + (n & 3))` = 32/64/128 passi (N/512,
//     N/1024, N/2048), oppure `period[2] << 1` col valore 3; a ogni scadenza il
//     registro a scorrimento avanza e l'uscita e' il suo bit 0;
//   · scrivere il registro 6 ricarica il registro a scorrimento;
//   · volume a 2 dB per gradino da 0x7fff/4, il 15 e' muto; all'accensione i
//     registri valgono 0, cioe' VOLUME MASSIMO e periodo 0x400.
//   · le due varianti che servono:
//       SN76489  : feedback 0x4000,  prese 0x01/0x02, uscita NEGATA
//       SN76489A : feedback 0x10000, prese 0x04/0x08
//
// ⭐ Differenze VOLUTE da MAME, entrambe d'ambiente:
//   1) MAME produce clock/2 campioni e poi ricampiona; qui si fa un campione a
//      32 kHz e dentro quel campione si simulano **esattamente** i passi che
//      gli spettano (frazione 16.16), con la MEDIA dell'uscita sul campione:
//      e' un passa-basso a scatola che evita l'aliasing dei toni acuti.
//   2) L'uscita e' **bipolare** (+v/2 o -v/2 invece di v o 0): e' la stessa
//      onda senza la componente continua, che sul mobile toglie il
//      condensatore d'uscita ([[feedback_dac_unipolare_va_centrato]]).
//
// ⛔ Nessuna variabile globale: lo stato sta in `SnChip`, che il gioco tiene
// dentro la sua struct allocata nel task ([[feedback_pce_lento_globali_soglia_vram]]).
// ============================================================================
#ifndef SN76496_MAME_H
#define SN76496_MAME_H

#include <stdint.h>

struct SnChip {
    uint16_t reg[8];
    uint8_t  last;
    int32_t  period[4];
    int32_t  count[4];
    uint8_t  out[4];
    int16_t  vol[4];
    uint32_t rng;
    uint32_t fb_mask, tap1, tap2;
    bool     negate;
    uint32_t passo16;      // passi del chip per campione, in 16.16
    uint32_t frac16;
    int16_t  tab[16];      // tabella dei volumi
};

// `clock` e' il clock del chip, `rate` il sample rate d'uscita.
static inline void sn_init(SnChip *c, uint32_t clock, uint32_t rate, bool variante_a)
{
    for (int i = 0; i < 8; i++) c->reg[i] = 0;
    c->last = 0;
    for (int i = 0; i < 4; i++) {
        c->out[i] = 0;
        c->count[i] = 0;
        c->period[i] = (i == 3) ? 0 : 0x400;
    }
    if (variante_a) { c->fb_mask = 0x10000; c->tap1 = 0x04; c->tap2 = 0x08; c->negate = false; }
    else            { c->fb_mask = 0x4000;  c->tap1 = 0x01; c->tap2 = 0x02; c->negate = true;  }
    c->rng = c->fb_mask;
    c->out[3] = (uint8_t)(c->rng & 1);
    // tabella: 0x7fff/4 e poi -2 dB per gradino (device_start di sn76496.cpp)
    double v = 32767.0 / 4.0;
    for (int i = 0; i < 15; i++) { c->tab[i] = (int16_t)v; v /= 1.258925412; }
    c->tab[15] = 0;
    for (int i = 0; i < 4; i++) c->vol[i] = c->tab[c->reg[i * 2 + 1]];
    // un passo ogni 16 periodi di clock
    c->passo16 = (uint32_t)(((uint64_t)clock << 16) / (16ull * rate));
    c->frac16 = 0;
}

// sn76496_base_device::write(), trascritta (senza il ramo NCR e senza READY).
static inline void sn_write(SnChip *c, uint8_t data)
{
    int r;
    if (data & 0x80) {
        r = (data & 0x70) >> 4;
        c->last = (uint8_t)r;
        c->reg[r] = (uint16_t)((c->reg[r] & 0x3F0) | (data & 0x0F));
    } else {
        r = c->last;
    }
    const int ch = r >> 1;
    switch (r) {
    case 0: case 2: case 4:
        if ((data & 0x80) == 0)
            c->reg[r] = (uint16_t)((c->reg[r] & 0x0F) | ((data & 0x3F) << 4));
        c->period[ch] = c->reg[r] ? c->reg[r] : 0x400;
        if (r == 4 && (c->reg[6] & 0x03) == 0x03)
            c->period[3] = c->period[2] << 1;
        break;
    case 1: case 3: case 5: case 7:
        c->vol[ch] = c->tab[data & 0x0F];
        if ((data & 0x80) == 0)
            c->reg[r] = (uint16_t)((c->reg[r] & 0x3F0) | (data & 0x0F));
        break;
    case 6: {
        if ((data & 0x80) == 0)
            c->reg[r] = (uint16_t)((c->reg[r] & 0x3F0) | (data & 0x0F));
        const int n = c->reg[6];
        c->period[3] = ((n & 3) == 3) ? (c->period[2] << 1) : (1 << (5 + (n & 3)));
        c->rng = c->fb_mask;
        break;
    }
    }
}

// Un campione: i passi che gli spettano, con la media dell'uscita.
static inline int32_t sn_campione(SnChip *c)
{
    c->frac16 += c->passo16;
    const int n = (int)(c->frac16 >> 16);
    c->frac16 &= 0xFFFF;
    if (n <= 0) return 0;

    int32_t somma = 0;             // somma di vol * (2*alto - n)
    // --- i tre toni ---
    for (int ch = 0; ch < 3; ch++) {
        int rem = n, alto = 0;
        int32_t t = c->count[ch] > 0 ? c->count[ch] : 1;
        while (t <= rem) {
            if (c->out[ch]) alto += t;
            rem -= t;
            c->out[ch] ^= 1;
            t = c->period[ch];
        }
        if (c->out[ch]) alto += rem;
        c->count[ch] = t - rem;
        somma += (int32_t)c->vol[ch] * (2 * alto - n);
    }
    // --- il rumore ---
    {
        int rem = n, alto = 0;
        int32_t t = c->count[3] > 0 ? c->count[3] : 1;
        const int32_t per = c->period[3] > 0 ? c->period[3] : 1;
        while (t <= rem) {
            if (c->out[3]) alto += t;
            rem -= t;
            // if (((RNG & tap1) != 0) != (((RNG & tap2) != 0) && BIT(reg[6], 2)))
            const bool a = (c->rng & c->tap1) != 0;
            const bool b = ((c->rng & c->tap2) != 0) && ((c->reg[6] >> 2) & 1);
            c->rng >>= 1;
            if (a != b) c->rng |= c->fb_mask;
            c->out[3] = (uint8_t)(c->rng & 1);
            t = per;
        }
        if (c->out[3]) alto += rem;
        c->count[3] = t - rem;
        somma += (int32_t)c->vol[3] * (2 * alto - n);
    }
    int32_t s = somma / (2 * n);
    return c->negate ? -s : s;
}

#endif // SN76496_MAME_H

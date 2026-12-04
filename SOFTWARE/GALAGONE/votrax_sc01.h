// ============================================================================
// votrax_sc01.h — sintetizzatore vocale Votrax SC-01 / SC-01-A, trascritto da
// MAME `src/devices/sound/votrax.cpp` (Olivier Galibert, BSD-3-Clause), con il
// temporizzatore fatto come nel porting FBNeo (`src/burn/snd/votrax.cpp`, dink):
// in tic del clock principale, 18 tic per campione.
//
// ⭐ Header SENZA globali: tutto lo stato sta in `VxChip`, che il chiamante
// alloca dove vuole (in Q*bert: dentro lo stato del gioco, a gioco avviato) —
// [[feedback_pce_lento_globali_soglia_vram]].
//
// ⭐ L'UNICO adattamento d'ambiente: i filtri per campione girano in `VX_REAL`,
// che di default e' **float**. L'ESP32-P4 ha la FPU solo a precisione singola:
// in `double` ogni moltiplicazione sarebbe una chiamata di libreria
// ([[esp32p4_no_hardware_double]]), ~60 per campione a ~50 kHz. I COEFFICIENTI
// invece si calcolano in double come in MAME (tan/sqrt, poche centinaia di
// volte al secondo) e si NORMALIZZANO per b[0] al momento del calcolo: e' la
// stessa divisione che MAME fa in `apply_filter()` a ogni campione, spostata
// dal percorso caldo a quello freddo ([[feedback_ottimizzare_contando_accessi]]).
// Il banco offline compila anche la variante `-DVX_REAL=double` e misura lo
// scarto fra le due.
//
// Interfaccia (uguale ai metodi del device MAME):
//   vx_init(chip, rom512, clock)  vx_reset(chip)        vx_write(chip, phone)
//   vx_inflection(chip, i)        vx_set_clock(chip, c)  vx_request(chip)
//   float vx_campione(chip)       -> un campione al ritmo vx_sclock(chip)
// ============================================================================
#ifndef VOTRAX_SC01_H
#define VOTRAX_SC01_H

#include <stdint.h>
#include <string.h>
#include <math.h>

#ifndef VX_REAL
#define VX_REAL float
#endif
typedef VX_REAL vxr;

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

enum { VX_T_COMMIT_PHONE = 0, VX_T_END_OF_PHONE = 1 };

struct VxChip {
    uint64_t rom[64];
    uint32_t mainclock;           // clock principale corrente
    double   sclock, cclock;      // main/18 (campioni) e main/36 (condensatori)
    uint32_t sample_count;

    uint8_t  inflection, phone;
    uint8_t  ar_state;            // 1 = ASSERT (pronto)

    uint8_t  rom_duration, rom_vd, rom_cld;
    uint8_t  rom_fa, rom_fc, rom_va;
    uint8_t  rom_f1, rom_f2, rom_f2q, rom_f3;
    uint8_t  rom_closure, rom_pause;

    uint8_t  cur_fa, cur_fc, cur_va;
    uint8_t  cur_f1, cur_f2, cur_f2q, cur_f3;

    uint8_t  filt_fa, filt_fc, filt_va;
    uint8_t  filt_f1, filt_f2, filt_f2q, filt_f3;

    uint16_t phonetick;
    uint8_t  ticks, pitch, closure, update_counter;

    uint8_t  cur_closure;
    uint16_t noise;
    uint8_t  cur_noise;

    vxr voice_1[4], voice_2[4], voice_3[4];
    vxr noise_1[3], noise_2[3], noise_3[2], noise_4[2];
    vxr vn_1[4], vn_2[4], vn_3[4], vn_4[4], vn_5[2], vn_6[2];

    // coefficienti GIA' divisi per b[0] (quindi b[0] = 1 e non si usa)
    vxr f1_a[4],  f1_b[4];
    vxr f2v_a[4], f2v_b[4];
    vxr f2n_a[2], f2n_b[2];
    vxr f3_a[4],  f3_b[4];
    vxr f4_a[4],  f4_b[4];
    vxr fx_a[1],  fx_b[2];
    vxr fn_a[3],  fn_b[3];

    // il temporizzatore di MAME, in tic del clock principale
    int32_t  timer_left;
    uint8_t  timer_on, timer_param;

    // quanti filtri sono stati ricalcolati (in double): lo legge il banco
    uint32_t n_ricalcoli;
};

// ---------------------------------------------------------------- utilita'
static inline uint8_t vx_bit(uint64_t v, int b) { return (uint8_t)((v >> b) & 1); }

static double vx_bits_to_caps(uint32_t value, int cnt, const double *caps)
{
    double total = 0;
    for (int i = 0; i < cnt; i++) {
        if (value & 1) total += caps[i];
        value >>= 1;
    }
    return total;
}

template <int N> static inline void vx_shift_hist(vxr val, vxr (&h)[N])
{
    for (int i = N - 1; i > 0; i--) h[i] = h[i - 1];
    h[0] = val;
}

// apply_filter() di MAME, con i coefficienti gia' normalizzati (b[0] == 1)
template <int Nx, int Ny, int Na, int Nb>
static inline vxr vx_apply(const vxr (&x)[Nx], const vxr (&y)[Ny], const vxr (&a)[Na], const vxr (&b)[Nb])
{
    vxr total = 0;
    for (int i = 0; i < Na; i++) total += x[i] * a[i];
    for (int i = 1; i < Nb; i++) total -= y[i - 1] * b[i];
    return total;
}

// salva a[]/b[] divisi per b[0]
static void vx_salva(vxr *a, vxr *b, const double *da, int na, const double *db, int nb)
{
    const double b0 = db[0];
    for (int i = 0; i < na; i++) a[i] = (vxr)(da[i] / b0);
    b[0] = (vxr)1;
    for (int i = 1; i < nb; i++) b[i] = (vxr)(db[i] / b0);
}

// ---------------------------------------------------------------- filtri
static void vx_build_standard_filter(VxChip *c, vxr *a, vxr *b,
                                     double c1t, double c1b, double c2t,
                                     double c2b, double c3, double c4)
{
    c->n_ricalcoli++;
    const double k0 = c1t / (c->cclock * c1b);
    const double k1 = c4 * c2t / (c->cclock * c1b * c3);
    const double k2 = c4 * c2b / (c->cclock * c->cclock * c1b * c3);
    const double fpeak = sqrt(fabs(k0 * k1 - k2)) / (2 * M_PI * k2);
    const double zc = 2 * M_PI * fpeak / tan(M_PI * fpeak / c->sclock);
    const double m0 = zc * k0;
    const double m1 = zc * k1;
    const double m2 = zc * zc * k2;
    const double da[4] = { 1 + m0, 3 + m0, 3 - m0, 1 - m0 };
    const double db[4] = { 1 + m1 + m2, 3 + m1 - m2, 3 - m1 - m2, 1 - m1 + m2 };
    vx_salva(a, b, da, 4, db, 4);
}

static void vx_build_lowpass_filter(VxChip *c, vxr *a, vxr *b, double c1t, double c1b)
{
    // «The caps values puts the cutoff at around 150Hz, put that's no good.
    //  Recordings shows we want it around 4K, so fuzz it.» (MAME)
    const double k = c1b / (c->cclock * c1t) * (150.0 / 4000.0);
    const double fpeak = 1 / (2 * M_PI * k);
    const double zc = 2 * M_PI * fpeak / tan(M_PI * fpeak / c->sclock);
    const double m = zc * k;
    const double da[1] = { 1 };
    const double db[2] = { 1 + m, 1 - m };
    vx_salva(a, b, da, 1, db, 2);
}

static void vx_build_noise_shaper_filter(VxChip *c, vxr *a, vxr *b,
                                         double c1, double c2t, double c2b,
                                         double c3, double c4)
{
    const double k0 = c2t * c3 * c2b / c4;
    const double k1 = c2t * (c->cclock * c2b);
    const double k2 = c1 * c2t * c3 / (c->cclock * c4);
    const double fpeak = sqrt(1 / k2) / (2 * M_PI);
    const double zc = 2 * M_PI * fpeak / tan(M_PI * fpeak / c->sclock);
    const double m0 = zc * k0;
    const double m1 = zc * k1;
    const double m2 = zc * zc * k2;
    const double da[3] = { m0, 0, -m0 };
    const double db[3] = { 1 + m1 + m2, 2 - 2 * m2, 1 - m1 + m2 };
    vx_salva(a, b, da, 3, db, 3);
}

static void vx_build_injection_filter(VxChip *c, vxr *a, vxr *b,
                                      double c1b, double c2t, double c2b,
                                      double c3, double c4)
{
    (void)c; (void)c1b; (void)c2t; (void)c2b; (void)c3; (void)c4;
    // MAME calcola il filtro e poi lo NEUTRALIZZA: «That ends up in a
    // numerically unstable filter.  Neutralize it for now.» -> a = {0,0},
    // b = {1,0}. Si riporta direttamente il risultato.
    const double da[2] = { 0, 0 };
    const double db[2] = { 1, 0 };
    vx_salva(a, b, da, 2, db, 2);
}

static void vx_filters_commit(VxChip *c, bool force)
{
    c->filt_fa = c->cur_fa >> 4;
    c->filt_fc = c->cur_fc >> 4;
    c->filt_va = c->cur_va >> 4;

    if (force || c->filt_f1 != c->cur_f1 >> 4) {
        c->filt_f1 = c->cur_f1 >> 4;
        static const double cf1[4] = { 2546, 4973, 9861, 19724 };
        vx_build_standard_filter(c, c->f1_a, c->f1_b, 11247, 11797, 949, 52067,
                                 2280 + vx_bits_to_caps(c->filt_f1, 4, cf1), 166272);
    }

    if (force || c->filt_f2 != c->cur_f2 >> 3 || c->filt_f2q != c->cur_f2q >> 4) {
        c->filt_f2 = c->cur_f2 >> 3;
        c->filt_f2q = c->cur_f2q >> 4;
        static const double cf2q[4] = { 1390, 2965, 5875, 11297 };
        static const double cf2[5]  = { 833, 1663, 3164, 6327, 12654 };
        vx_build_standard_filter(c, c->f2v_a, c->f2v_b, 24840, 29154,
                                 829 + vx_bits_to_caps(c->filt_f2q, 4, cf2q), 38180,
                                 2352 + vx_bits_to_caps(c->filt_f2, 5, cf2), 34270);
        vx_build_injection_filter(c, c->f2n_a, c->f2n_b, 29154,
                                  829 + vx_bits_to_caps(c->filt_f2q, 4, cf2q), 38180,
                                  2352 + vx_bits_to_caps(c->filt_f2, 5, cf2), 34270);
    }

    if (force || c->filt_f3 != c->cur_f3 >> 4) {
        c->filt_f3 = c->cur_f3 >> 4;
        static const double cf3[4] = { 2226, 4485, 9056, 18111 };
        vx_build_standard_filter(c, c->f3_a, c->f3_b, 0, 17594, 868, 18828,
                                 8480 + vx_bits_to_caps(c->filt_f3, 4, cf3), 50019);
    }

    if (force) {
        vx_build_standard_filter(c, c->f4_a, c->f4_b, 0, 28810, 1165, 21457, 8558, 7289);
        vx_build_lowpass_filter(c, c->fx_a, c->fx_b, 1122, 23131);
        vx_build_noise_shaper_filter(c, c->fn_a, c->fn_b, 15500, 14854, 8450, 9523, 14083);
    }
}

// ---------------------------------------------------------------- logica
static void vx_phone_commit(VxChip *c)
{
    c->phonetick = 0;
    c->ticks = 0;
    for (int i = 0; i < 64; i++) {
        const uint64_t val = c->rom[i];
        if (c->phone == ((val >> 56) & 0x3f)) {
            // bitswap(val, a, b, c, d): il PRIMO indice va nel bit ALTO
            #define VX_BS4(v, a, b, cc, d) (uint8_t)((vx_bit(v, a) << 3) | (vx_bit(v, b) << 2) | (vx_bit(v, cc) << 1) | vx_bit(v, d))
            c->rom_f1  = VX_BS4(val,  0,  7, 14, 21);
            c->rom_va  = VX_BS4(val,  1,  8, 15, 22);
            c->rom_f2  = VX_BS4(val,  2,  9, 16, 23);
            c->rom_fc  = VX_BS4(val,  3, 10, 17, 24);
            c->rom_f2q = VX_BS4(val,  4, 11, 18, 25);
            c->rom_f3  = VX_BS4(val,  5, 12, 19, 26);
            c->rom_fa  = VX_BS4(val,  6, 13, 20, 27);
            // invertiti nel prototipo, compensati nella ROM (vedi MAME)
            c->rom_cld = VX_BS4(val, 34, 32, 30, 28);
            c->rom_vd  = VX_BS4(val, 35, 33, 31, 29);
            #undef VX_BS4
            c->rom_closure = vx_bit(val, 36);
            const uint64_t nv = ~val;
            c->rom_duration = (uint8_t)((vx_bit(nv, 37) << 6) | (vx_bit(nv, 38) << 5) |
                                        (vx_bit(nv, 39) << 4) | (vx_bit(nv, 40) << 3) |
                                        (vx_bit(nv, 41) << 2) | (vx_bit(nv, 42) << 1) |
                                         vx_bit(nv, 43));
            c->rom_pause = (c->phone == 0x03) || (c->phone == 0x3e);
            if (c->rom_cld == 0) c->cur_closure = c->rom_closure;
            return;
        }
    }
}

static inline void vx_interpolate(uint8_t &reg, uint8_t target)
{
    reg = (uint8_t)(reg - (reg >> 3) + (target << 1));
}

static void vx_chip_update(VxChip *c)
{
    if (c->ticks != 0x10) {
        c->phonetick++;
        if (c->phonetick == ((c->rom_duration << 2) | 1)) {
            c->phonetick = 0;
            c->ticks++;
            if (c->ticks == c->rom_cld) c->cur_closure = c->rom_closure;
        }
    }

    c->update_counter++;
    if (c->update_counter == 0x30) c->update_counter = 0;

    const bool tick_625 = !(c->update_counter & 0xf);
    const bool tick_208 = c->update_counter == 0x28;

    if (tick_208 && (!c->rom_pause || !(c->filt_fa || c->filt_va))) {
        vx_interpolate(c->cur_fc,  c->rom_fc);
        vx_interpolate(c->cur_f1,  c->rom_f1);
        vx_interpolate(c->cur_f2,  c->rom_f2);
        vx_interpolate(c->cur_f2q, c->rom_f2q);
        vx_interpolate(c->cur_f3,  c->rom_f3);
    }

    if (tick_625) {
        if (c->ticks >= c->rom_vd) vx_interpolate(c->cur_fa, c->rom_fa);
        if (c->ticks >= c->rom_cld) vx_interpolate(c->cur_va, c->rom_va);
    }

    if (!c->cur_closure && (c->filt_fa || c->filt_va))
        c->closure = 0;
    else if (c->closure != 7 << 2)
        c->closure++;

    c->pitch = (uint8_t)((c->pitch + 1) & 0xff);
    if (c->pitch == (0xe0 ^ (c->inflection << 5) ^ (c->filt_f1 << 1)) + 2)
        c->pitch = 0;

    if ((c->pitch & 0xf9) == 0x08) vx_filters_commit(c, false);

    const bool inp = c->cur_noise && (c->noise != 0x7fff);
    c->noise = (uint16_t)(((c->noise << 1) & 0x7ffe) | (inp ? 1 : 0));
    c->cur_noise = !(((c->noise >> 14) ^ (c->noise >> 13)) & 1);
}

static const vxr VX_GLOTTAL[9] = {
    (vxr)0, (vxr)(-4 / 7.0), (vxr)(7 / 7.0), (vxr)(6 / 7.0), (vxr)(5 / 7.0),
    (vxr)(4 / 7.0), (vxr)(3 / 7.0), (vxr)(2 / 7.0), (vxr)(1 / 7.0)
};

static vxr vx_analog_calc(VxChip *c)
{
    vxr v = c->pitch >= (9 << 3) ? (vxr)0 : VX_GLOTTAL[c->pitch >> 3];
    v = v * (vxr)c->filt_va / (vxr)15.0;
    vx_shift_hist(v, c->voice_1);
    v = vx_apply(c->voice_1, c->voice_2, c->f1_a, c->f1_b);
    vx_shift_hist(v, c->voice_2);
    v = vx_apply(c->voice_2, c->voice_3, c->f2v_a, c->f2v_b);
    vx_shift_hist(v, c->voice_3);

    vxr n = (vxr)1e4 * (((c->pitch & 0x40) ? c->cur_noise : false) ? (vxr)1 : (vxr)-1);
    n = n * (vxr)c->filt_fa / (vxr)15.0;
    vx_shift_hist(n, c->noise_1);
    n = vx_apply(c->noise_1, c->noise_2, c->fn_a, c->fn_b);
    vx_shift_hist(n, c->noise_2);

    vxr n2 = n * (vxr)c->filt_fc / (vxr)15.0;
    vx_shift_hist(n2, c->noise_3);
    n2 = vx_apply(c->noise_3, c->noise_4, c->f2n_a, c->f2n_b);
    vx_shift_hist(n2, c->noise_4);

    vxr vn = v + n2;
    vx_shift_hist(vn, c->vn_1);
    vn = vx_apply(c->vn_1, c->vn_2, c->f3_a, c->f3_b);
    vx_shift_hist(vn, c->vn_2);

    vn += n * (vxr)(5 + (15 ^ c->filt_fc)) / (vxr)20.0;
    vx_shift_hist(vn, c->vn_3);
    vn = vx_apply(c->vn_3, c->vn_4, c->f4_a, c->f4_b);
    vx_shift_hist(vn, c->vn_4);

    vn = vn * (vxr)(7 ^ (c->closure >> 2)) / (vxr)7.0;
    vx_shift_hist(vn, c->vn_5);
    vn = vx_apply(c->vn_5, c->vn_6, c->fx_a, c->fx_b);
    vx_shift_hist(vn, c->vn_6);

    return vn * (vxr)0.35;
}

// ---------------------------------------------------------------- temporizzatore
static void vx_phone_tick(VxChip *c, int param)
{
    switch (param) {
    case VX_T_COMMIT_PHONE:
        vx_phone_commit(c);
        // one-shot riarmato: il resto (negativo) del tic scaduto si porta avanti
        c->timer_left += 16 * (c->rom_duration * 4 + 1) * 4 * 9 + 2;
        c->timer_param = VX_T_END_OF_PHONE;
        c->timer_on = 1;
        break;
    case VX_T_END_OF_PHONE:
        c->ar_state = 1;
        c->timer_on = 0;
        break;
    }
}

// ---------------------------------------------------------------- interfaccia
static void vx_reset(VxChip *c)
{
    c->phone = 0x3f;
    c->inflection = 0;
    c->ar_state = 1;
    c->sample_count = 0;
    vx_phone_commit(c);
    c->cur_fa = c->cur_fc = c->cur_va = 0;
    c->cur_f1 = c->cur_f2 = c->cur_f2q = c->cur_f3 = 0;
    vx_filters_commit(c, true);
    c->pitch = 0;
    c->closure = 0;
    c->update_counter = 0;
    c->cur_closure = 1;
    c->noise = 0;
    c->cur_noise = 0;
    memset(c->voice_1, 0, sizeof c->voice_1); memset(c->voice_2, 0, sizeof c->voice_2);
    memset(c->voice_3, 0, sizeof c->voice_3);
    memset(c->noise_1, 0, sizeof c->noise_1); memset(c->noise_2, 0, sizeof c->noise_2);
    memset(c->noise_3, 0, sizeof c->noise_3); memset(c->noise_4, 0, sizeof c->noise_4);
    memset(c->vn_1, 0, sizeof c->vn_1); memset(c->vn_2, 0, sizeof c->vn_2);
    memset(c->vn_3, 0, sizeof c->vn_3); memset(c->vn_4, 0, sizeof c->vn_4);
    memset(c->vn_5, 0, sizeof c->vn_5); memset(c->vn_6, 0, sizeof c->vn_6);
    c->timer_on = 0;
    c->timer_left = 0;
}

// rom512 = sc01a.bin (ROM_REGION64_LE: 8 byte little endian per voce)
static void vx_init(VxChip *c, const uint8_t *rom512, uint32_t clock)
{
    memset(c, 0, sizeof *c);
    for (int i = 0; i < 64; i++) {
        uint64_t v = 0;
        for (int b = 0; b < 8; b++) v |= (uint64_t)rom512[i * 8 + b] << (b * 8);
        c->rom[i] = v;
    }
    c->mainclock = clock;
    c->sclock = clock / 18.0;
    c->cclock = clock / 36.0;
    c->ar_state = 1;
    vx_reset(c);
}

static inline uint8_t vx_request(const VxChip *c) { return c->ar_state; }

static void vx_write(VxChip *c, uint8_t data)
{
    c->phone = data & 0x3f;
    c->ar_state = 0;
    // «Schedule a commit/ar reset at roughly 0.1ms in the future ... but only
    //  if there isn't already one on the fly.»
    if (!c->timer_on || c->timer_param != VX_T_COMMIT_PHONE) {
        c->timer_on = 1;
        c->timer_left = 72;
        c->timer_param = VX_T_COMMIT_PHONE;
    }
}

static inline void vx_inflection(VxChip *c, uint8_t data) { c->inflection = data & 3; }

// device_clock_changed(): il temporizzatore conserva i tic che gli restano
// (in MAME `remaining().as_ticks(old)` -> `from_ticks(remaining, new)`), che e'
// esattamente un contatore in tic come questo, lasciato com'e'.
static void vx_set_clock(VxChip *c, uint32_t newclock)
{
    if (newclock == c->mainclock) return;
    c->mainclock = newclock;
    c->sclock = newclock / 18.0;
    c->cclock = newclock / 36.0;
    vx_filters_commit(c, true);
}

// Un campione al ritmo sclock = main/18. Prima il temporizzatore (18 tic), poi
// sound_stream_update() di MAME: chip_update un campione si' e uno no.
static inline vxr vx_campione(VxChip *c)
{
    if (c->timer_on) {
        c->timer_left -= 18;
        if (c->timer_left <= 0) vx_phone_tick(c, c->timer_param);
    }
    c->sample_count++;
    if (c->sample_count & 1) vx_chip_update(c);
    return vx_analog_calc(c);
}

#endif // VOTRAX_SC01_H

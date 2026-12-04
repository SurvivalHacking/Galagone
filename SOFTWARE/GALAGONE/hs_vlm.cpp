// ============================================================================
// hs_vlm.cpp — Sanyo VLM5030 (LPC speech) — porting FEDELE da MAME.
//
// Sorgente: mamedev/mame  src/devices/sound/vlm5030.cpp  (autore Tatsuyuki
// Satoh, license BSD-3-Clause) + tabelle LPC vlm5030_coeff da tms5110r.hxx.
// Qui la classe vlm5030_device e' espansa in funzioni C (prefisso hsvlm_) con
// stato statico (una sola istanza nel gioco). NESSUNA dipendenza da emu.h /
// device-framework: solo <stdint.h>/<string.h> e le tabelle costanti (flash).
//
// COSA E' PORTATO 1:1:
//   - tabelle LPC: energytable[32], pitchtable[32], K1..K10 (ktable) con i
//     rispettivi kbits {6,5,4,4,3,3,3,3,3,3}, chirp e interp_coeff (queste due
//     ultime NON servono alla sintesi a traliccio della VLM ma sono incluse per
//     fedelta', come richiesto).
//   - macchina a stati dei frame (PH_RESET/IDLE/SETUP/WAIT/RUN/STOP/END).
//   - parse_frame / get_bits (lettura bit-packed dei frame da ROM).
//   - interpolazione a passi (25/50/75/100%) tra frame vecchio e target.
//   - filtro a traliccio a 10 poli (identico, con /512 e clamp a +-512).
//   - generazione campioni voiced / unvoiced / silent.
//
// AGGIUNTE non-MAME:
//   - read_byte(): la VLM MAME usa device_rom_interface<16> (spazio 16 bit).
//     Una ROM da 8KB e' MIRRORata su 64KB: qui mascheriamo con (rom_len-1) se
//     potenza di due, altrimenti bound-check (byte fuori = 0).
//   - RNG proprio (xorshift32) al posto di machine().rand() per i campioni
//     unvoiced (la todo di MAME chiedeva proprio di togliere machine().rand()).
//   - RESAMPLING in hsvlm_render_add: la VLM emette a clock/440 (~8135 Hz);
//     accumulatore di fase 16.16 + interpolazione lineare fino a out_rate.
//
// THREAD-SAFETY: hsvlm_data_w/st/rst sono chiamate dal task emulazione (core 1,
// Z80); hsvlm_render_add dal task audio (core 0). Come per SN76489/DAC nel resto
// del progetto sono scritture di scalari/array (niente cambi di puntatore): si
// accetta il race (nessun lock), al piu' un frame di confine leggermente
// sfasato. Documentato come richiesto.
// ============================================================================
#include "hs_vlm.h"
#include <string.h>

// clock del quarzo VLM5030 (OSC 3.579545 MHz). rate nativo = clock/440.
#define HSVLM_CLOCK  3579545

// ------------------------------------------------------- costanti macchina LPC
// (verbatim da vlm5030.cpp)
#define FR_SIZE 4                       // interpolatori per frame
#define IP_SIZE_SLOWER  (240/FR_SIZE)
#define IP_SIZE_SLOW    (200/FR_SIZE)
#define IP_SIZE_NORMAL  (160/FR_SIZE)
#define IP_SIZE_FAST    (120/FR_SIZE)
#define IP_SIZE_FASTER  ( 80/FR_SIZE)

enum {
    PH_RESET, PH_IDLE, PH_SETUP, PH_WAIT, PH_RUN, PH_STOP, PH_END
};

// tabella velocita' (bit 3,4,5 del mode-param) — verbatim
static const int vlm5030_speed_table[8] = {
    IP_SIZE_NORMAL,
    IP_SIZE_FAST,
    IP_SIZE_FASTER,
    IP_SIZE_FASTER,
    IP_SIZE_NORMAL,
    IP_SIZE_SLOWER,
    IP_SIZE_SLOW,
    IP_SIZE_SLOW
};

// =========================================================== tabelle LPC (flash)
// Portate ESATTAMENTE da tms5110r.hxx  ->  vlm5030_coeff.
// energy_bits = 5, pitch_bits = 5, num_k = 10.
static const int  hsvlm_kbits[10]      = { 6, 5, 4, 4, 3, 3, 3, 3, 3, 3 };
static const int  hsvlm_energy_bits    = 5;
static const int  hsvlm_pitch_bits     = 5;

// E : energia (volume) 0=off .. 0x1f=max
static const unsigned short hsvlm_energytable[32] = {
    0,  1,  2,  3,  5,  6,  7,  9,
   11, 13, 15, 17, 19, 22, 24, 27,
   31, 34, 38, 42, 47, 51, 57, 62,
   68, 75, 82, 89, 98,107,116,127
};

// P : pitch  0=noize, 1=fast .. 0x1f=slow
static const unsigned short hsvlm_pitchtable[32] = {
    0,  21,  22,  23,  24,  25,  26,  27,
   28,  29,  31,  33,  35,  37,  39,  41,
   43,  45,  49,  53,  57,  61,  65,  69,
   73,  77,  85,  93, 101, 109, 117, 125
};

// K1 (64 entry)
static const int hsvlm_k1[64] = {
   390, 403, 414, 425, 434, 443, 450, 457,
   463, 469, 474, 478, 482, 485, 488, 491,
   494, 496, 498, 499, 501, 502, 503, 504,
   505, 506, 507, 507, 508, 508, 509, 509,
  -390,-376,-360,-344,-325,-305,-284,-261,
  -237,-211,-183,-155,-125, -95, -64, -32,
     0,  32,  64,  95, 125, 155, 183, 211,
   237, 261, 284, 305, 325, 344, 360, 376
};
// K2 (32 entry) — nota: entry 0x10 = 0 (particolarita' del silicio, cfr MAME)
static const int hsvlm_k2[32] = {
     0,  50, 100, 149, 196, 241, 284, 325,
   362, 396, 426, 452, 473, 490, 502, 510,
     0,-510,-502,-490,-473,-452,-426,-396,
  -362,-325,-284,-241,-196,-149,-100, -50
};
// K3 (16)
static const int hsvlm_k3[16] = {
     0, 64, 128, 192, 256, 320, 384, 448,
  -512,-448,-384,-320,-256,-192,-128, -64
};
// K4 (16)
static const int hsvlm_k4[16] = {
     0, 64, 128, 192, 256, 320, 384, 448,
  -512,-448,-384,-320,-256,-192,-128, -64
};
// K5..K10 (8 ciascuna, identiche)
static const int hsvlm_k5[8]  = { 0, 128, 256, 384,-512,-384,-256,-128 };
static const int hsvlm_k6[8]  = { 0, 128, 256, 384,-512,-384,-256,-128 };
static const int hsvlm_k7[8]  = { 0, 128, 256, 384,-512,-384,-256,-128 };
static const int hsvlm_k8[8]  = { 0, 128, 256, 384,-512,-384,-256,-128 };
static const int hsvlm_k9[8]  = { 0, 128, 256, 384,-512,-384,-256,-128 };
static const int hsvlm_k10[8] = { 0, 128, 256, 384,-512,-384,-256,-128 };

static const int * const hsvlm_ktable[10] = {
    hsvlm_k1, hsvlm_k2, hsvlm_k3, hsvlm_k4, hsvlm_k5,
    hsvlm_k6, hsvlm_k7, hsvlm_k8, hsvlm_k9, hsvlm_k10
};

// chirp / interpolation coeff: NON usate dalla sintesi a traliccio della VLM,
// incluse solo per fedelta' alla tabella vlm5030_coeff (richiesta esplicita).
__attribute__((unused))
static const int16_t hsvlm_chirptable[54] = {
    0,127,127,  0,  0,  0,  0,  0,
    0,  0,  0,  0,  0,  0,  0,  0,
    0,  0,  0,  0,  0,  0,  0,  0,
    0,  0,  0,  0,  0,  0,  0,  0,
    0,  0,  0,  0,  0,  0,  0,  0,
    0,  0,  0,  0,  0,  0,  0,  0,
    0,  0,  0,  0,  0,  0
};
__attribute__((unused))
static const int8_t hsvlm_interp_coeff[8] = { 3, 3, 3, 2, 2, 1, 1, 0 };

// ================================================================= stato chip
// (rispecchia i membri m_* del device MAME)
static const uint8_t *s_rom      = nullptr;
static int            s_rom_len  = 0;
static uint32_t       s_rom_mask = 0;      // se rom potenza-di-2, altrimenti 0
static int            s_out_rate = 32000;

static uint16_t s_address;
// s_pin_BSY e' POLLATO dal sound Z80 (core 1, hsvlm_busy) mentre il render
// (core 0) lo azzera a fine parlato: volatile per non farlo cachear nel loop di
// polling (lezione "stato condiviso cross-core = volatile" del progetto).
static volatile uint8_t s_pin_BSY;
static uint8_t  s_pin_ST, s_pin_VCU, s_pin_RST;
static uint8_t  s_latch_data;
static uint16_t s_vcu_addr_h;
static uint8_t  s_parameter;
static uint8_t  s_phase;

static int      s_frame_size;
static int      s_pitch_offset;
static uint8_t  s_interp_step;

static uint8_t  s_interp_count;
static uint8_t  s_sample_count;
static uint8_t  s_pitch_count;

static uint16_t s_old_energy;
static uint8_t  s_old_pitch;
static int16_t  s_old_k[10];
static uint16_t s_target_energy;
static uint8_t  s_target_pitch;
static int16_t  s_target_k[10];
static uint16_t s_new_energy;
static uint8_t  s_new_pitch;
static int16_t  s_new_k[10];

static unsigned int s_current_energy;
static unsigned int s_current_pitch;
static int          s_current_k[10];
static int32_t      s_x[10];

// RNG per i campioni unvoiced (sostituisce machine().rand())
static uint32_t s_rng = 0x12345678u;
static inline int hsvlm_rand_bit(void)
{
    // xorshift32
    uint32_t x = s_rng;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    s_rng = x;
    return (int)(x & 1u);
}

// stato del resampler (16.16)
static uint32_t s_phase_acc;
static uint32_t s_phase_step;
static int32_t  s_prev_native;
static int32_t  s_cur_native;

// ------------------------------------------------------------------ ROM read
static inline int hsvlm_read_byte(int offset)
{
    if (!s_rom) return 0;
    uint32_t a = (uint32_t)offset;
    if (s_rom_mask) return s_rom[a & s_rom_mask];        // rom potenza di 2 -> mirror
    return (a < (uint32_t)s_rom_len) ? s_rom[a] : 0;     // altrimenti bound
}

// ------------------------------------------------------------------ get_bits
static int hsvlm_get_bits(int sbit, int bits)
{
    const int offset = s_address + (sbit >> 3);
    int data = hsvlm_read_byte(offset) | (hsvlm_read_byte(offset + 1) << 8);
    data >>= (sbit & 7);
    data &= (0xff >> (8 - bits));
    return data;
}

// --------------------------------------------------------------- parse_frame
static int hsvlm_parse_frame(void)
{
    // ricorda il frame precedente
    s_old_energy = s_new_energy;
    s_old_pitch  = s_new_pitch;
    for (int i = 0; i <= 9; i++) s_old_k[i] = s_new_k[i];

    uint8_t cmd = (uint8_t)hsvlm_read_byte(s_address);
    if (cmd & 0x01) {
        // frame di estensione
        s_new_energy = s_new_pitch = 0;
        for (int i = 0; i <= 9; i++) s_new_k[i] = 0;
        s_address++;
        if (cmd & 0x02) {
            return 0;                                    // fine parlato
        } else {
            int nums = ((cmd >> 2) + 1) * 2;             // frame silenzioso
            return nums * FR_SIZE;
        }
    }

    // pitch
    s_new_pitch = (uint8_t)hsvlm_pitchtable[hsvlm_get_bits(1, hsvlm_pitch_bits)];
    if (s_new_pitch > 0) s_new_pitch += s_pitch_offset;

    // energia
    s_new_energy = hsvlm_energytable[hsvlm_get_bits(6, hsvlm_energy_bits)];

    // 10 coefficienti K (ordine identico a MAME)
    s_new_k[9] = (int16_t)hsvlm_ktable[9][hsvlm_get_bits(11, hsvlm_kbits[9])];
    s_new_k[8] = (int16_t)hsvlm_ktable[8][hsvlm_get_bits(14, hsvlm_kbits[8])];
    s_new_k[7] = (int16_t)hsvlm_ktable[7][hsvlm_get_bits(17, hsvlm_kbits[7])];
    s_new_k[6] = (int16_t)hsvlm_ktable[6][hsvlm_get_bits(20, hsvlm_kbits[6])];
    s_new_k[5] = (int16_t)hsvlm_ktable[5][hsvlm_get_bits(23, hsvlm_kbits[5])];
    s_new_k[4] = (int16_t)hsvlm_ktable[4][hsvlm_get_bits(26, hsvlm_kbits[4])];
    s_new_k[3] = (int16_t)hsvlm_ktable[3][hsvlm_get_bits(29, hsvlm_kbits[3])];
    s_new_k[2] = (int16_t)hsvlm_ktable[2][hsvlm_get_bits(33, hsvlm_kbits[2])];
    s_new_k[1] = (int16_t)hsvlm_ktable[1][hsvlm_get_bits(37, hsvlm_kbits[1])];
    s_new_k[0] = (int16_t)hsvlm_ktable[0][hsvlm_get_bits(42, hsvlm_kbits[0])];

    s_address += 6;
    return FR_SIZE;
}

// ---------------------------------------------------------- setup_parameter
static void hsvlm_setup_parameter(uint8_t param)
{
    s_parameter = param;

    // bit 0,1 : 4800/9600 bps -> passo interpolatore
    if (param & 2)      s_interp_step = 4;   // 9600bps : no interp
    else if (param & 1) s_interp_step = 2;   // 4800bps : 2 interp
    else                s_interp_step = 1;   // 2400bps : 4 interp

    // bit 3,4,5 : velocita' (dimensione frame)
    s_frame_size = vlm5030_speed_table[(param >> 3) & 7];

    // bit 6,7 : pitch basso/alto
    if (param & 0x80)      s_pitch_offset = -8;
    else if (param & 0x40) s_pitch_offset =  8;
    else                   s_pitch_offset =  0;
}

// ------------------------------------------------------------------- reset
static void hsvlm_device_reset(void)
{
    s_phase = PH_RESET;
    s_address = 0;
    s_vcu_addr_h = 0;
    s_pin_BSY = 0;

    s_old_energy = s_old_pitch = 0;
    s_new_energy = s_new_pitch = 0;
    s_current_energy = s_current_pitch = 0;
    s_target_energy = s_target_pitch = 0;
    memset(s_old_k, 0, sizeof(s_old_k));
    memset(s_new_k, 0, sizeof(s_new_k));
    memset(s_current_k, 0, sizeof(s_current_k));
    memset(s_target_k, 0, sizeof(s_target_k));
    s_interp_count = s_sample_count = s_pitch_count = 0;
    memset(s_x, 0, sizeof(s_x));
    hsvlm_setup_parameter(0x00);
}

// ============================================================ API pubbliche

void hsvlm_init(const uint8_t *rom, int rom_len, int out_rate)
{
    s_rom     = rom;
    s_rom_len = rom_len;
    s_out_rate = (out_rate > 0) ? out_rate : 32000;

    // maschera di mirror se rom_len e' potenza di due (8192 -> 0x1FFF)
    s_rom_mask = 0;
    if (rom_len > 0 && (rom_len & (rom_len - 1)) == 0)
        s_rom_mask = (uint32_t)(rom_len - 1);

    // reset pin (come device_start)
    s_pin_RST = s_pin_ST = s_pin_VCU = 0;
    s_latch_data = 0;
    hsvlm_device_reset();
    s_phase = PH_IDLE;

    // resampler: passo 16.16 = (clock/440) / out_rate
    // step = clock * 65536 / (440 * out_rate)
    s_phase_step = (uint32_t)(((uint64_t)HSVLM_CLOCK << 16) / ((uint64_t)440 * (uint64_t)s_out_rate));
    s_phase_acc  = 0;
    s_prev_native = s_cur_native = 0;
}

void hsvlm_data_w(uint8_t v)
{
    s_latch_data = v;
}

void hsvlm_rst(int state)
{
    state = state ? 1 : 0;
    if (s_pin_RST != state) {
        s_pin_RST = (uint8_t)state;
        if (!state) {
            // H -> L : latch dei parametri (mode-param)
            hsvlm_setup_parameter(s_latch_data);
        } else {
            // L -> H : reset chip (solo se stava parlando)
            if (s_pin_BSY) hsvlm_device_reset();
        }
    }
}

void hsvlm_st(int state)
{
    state = state ? 1 : 0;
    if (s_pin_ST != state) {
        s_pin_ST = (uint8_t)state;
        if (!state) {
            // H -> L
            if (s_pin_VCU) {
                // modalita' diretta, indirizzo alto
                s_vcu_addr_h = (uint16_t)(((int)s_latch_data << 8) + 0x01);
            } else {
                // start speech
                if (s_vcu_addr_h) {
                    // accesso diretto
                    s_address = (uint16_t)((s_vcu_addr_h & 0xff00) + s_latch_data);
                    s_vcu_addr_h = 0;
                } else {
                    // accesso indiretto: tabella frasi in testa alla ROM
                    int table = (s_latch_data & 0xfe) + (((int)s_latch_data & 1) << 8);
                    s_address = (uint16_t)((hsvlm_read_byte(table) << 8) | hsvlm_read_byte(table + 1));
                }
                s_sample_count = (uint8_t)s_frame_size;
                s_interp_count = FR_SIZE;
                s_phase = PH_RUN;
            }
        } else {
            // L -> H : setup, BSY on
            s_phase = PH_SETUP;
            s_sample_count = 1;
            s_pin_BSY = 1;
        }
    }
}

int hsvlm_busy(void)
{
    return s_pin_BSY ? 1 : 0;
}

// ------------------------------------- genera UN campione nativo (~8135 Hz)
// Porting 1:1 del corpo di sound_stream_update, ridotto a 1 campione per
// chiamata (stream.samples() == 1). Ritorna u[0] clampato a +-512.
static int hsvlm_next_native(void)
{
    int out = 0;

    if (s_phase == PH_RUN || s_phase == PH_STOP) {
        int u[11];

        if (s_sample_count == 0) {
            if (s_phase == PH_STOP) {
                s_phase = PH_END;
                s_sample_count = 1;
                goto phase_stop;                 // salta la generazione
            }
            s_sample_count = (uint8_t)s_frame_size;

            // cambio interpolatore
            if (s_interp_count == 0) {
                // nuovo frame
                s_interp_count = (uint8_t)hsvlm_parse_frame();
                if (s_interp_count == 0) {
                    // fine parlato
                    s_interp_count = FR_SIZE;
                    s_sample_count = (uint8_t)s_frame_size;
                    s_phase = PH_STOP;
                }

                // il vecchio target diventa l'inizio del nuovo frame
                s_current_energy = s_old_energy;
                s_current_pitch  = s_old_pitch;
                for (int i = 0; i <= 9; i++) s_current_k[i] = s_old_k[i];

                if (s_current_energy == 0) {
                    s_target_energy = 0;
                    s_target_pitch  = (uint8_t)s_current_pitch;
                    for (int i = 0; i <= 9; i++) s_target_k[i] = (int16_t)s_current_k[i];
                } else {
                    s_target_energy = s_new_energy;
                    s_target_pitch  = s_new_pitch;
                    for (int i = 0; i <= 9; i++) s_target_k[i] = s_new_k[i];
                }
            }

            // prossimo interpolatore (25/50/75/100%)
            s_interp_count -= s_interp_step;
            int interp_effect = FR_SIZE - (s_interp_count % FR_SIZE);
            s_current_energy = s_old_energy + (s_target_energy - s_old_energy) * interp_effect / FR_SIZE;
            if (s_old_pitch > 1)
                s_current_pitch = s_old_pitch + (s_target_pitch - s_old_pitch) * interp_effect / FR_SIZE;
            for (int i = 0; i <= 9; i++)
                s_current_k[i] = s_old_k[i] + (s_target_k[i] - s_old_k[i]) * interp_effect / FR_SIZE;
        }

        // sorgente di eccitazione
        int current_val;
        if (s_old_energy == 0) {
            current_val = 0x00;                                   // silenzio
        } else if (s_old_pitch <= 1) {
            current_val = hsvlm_rand_bit() ? (int)s_current_energy : -(int)s_current_energy; // unvoiced
        } else {
            current_val = (s_pitch_count == 0) ? (int)s_current_energy : 0;                  // voiced
        }

        // filtro a traliccio a 10 poli (identico, /512 con troncamento verso 0)
        u[10] = current_val;
        for (int i = 9; i >= 0; i--)
            u[i] = u[i + 1] - ((-s_current_k[i] * s_x[i]) / 512);
        for (int i = 9; i >= 1; i--)
            s_x[i] = s_x[i - 1] + ((-s_current_k[i - 1] * u[i - 1]) / 512);
        s_x[0] = u[0];

        // clipping a +-512 (come stream.put_int_clamp(...,512))
        int v = u[0];
        if (v >  512) v =  512;
        if (v < -512) v = -512;
        out = v;

        s_sample_count--;

        s_pitch_count++;
        if (s_pitch_count >= s_current_pitch) s_pitch_count = 0;
    }

phase_stop:
    switch (s_phase) {
    case PH_SETUP:
        if (s_sample_count <= 1) { s_sample_count = 0; s_phase = PH_WAIT; }
        else                     { s_sample_count--; }
        break;
    case PH_END:
        if (s_sample_count <= 1) { s_sample_count = 0; s_pin_BSY = 0; s_phase = PH_IDLE; }
        else                     { s_sample_count--; }
        break;
    default: break;
    }

    return out;
}

// ------------------------------------------------------------- render (mix)
// GUADAGNO locale della voce. Native +-512; questo valore viene poi SOMMATO
// in hs_sndbuf e infine moltiplicato dal gain complessivo del gioco. Parti
// ~1:1 col picco SN (che nel buffer sta ~360) e alza se la voce si perde.
//   HS_VLM_GAIN 2 -> voce +-1024 nel buffer -> ~"fondo scala medio" dopo il
//   gain complessivo. Da RIVEDERE all'ascolto.
#ifndef HS_VLM_GAIN
#define HS_VLM_GAIN 2
#endif

void hsvlm_render_add(int32_t *dst, int n)
{
    if (!s_rom || n <= 0) return;
    for (int i = 0; i < n; i++) {
        // interpolazione lineare tra due campioni nativi consecutivi
        int32_t frac = (int32_t)(s_phase_acc & 0xFFFF);
        int32_t s = s_prev_native + (((s_cur_native - s_prev_native) * frac) >> 16);
        dst[i] += s * HS_VLM_GAIN;

        s_phase_acc += s_phase_step;
        while (s_phase_acc >= 0x10000u) {
            s_phase_acc -= 0x10000u;
            s_prev_native = s_cur_native;
            s_cur_native  = hsvlm_next_native();
        }
    }
}

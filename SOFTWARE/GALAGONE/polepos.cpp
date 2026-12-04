// ============================================================================
// polepos.cpp — POLE POSITION (Namco 1982) sul CABINATONE, menu GIOCHI ARCADE.
//
// Driver: MAME `src/mame/namco/polepos.cpp` + `polepos_v.cpp` + `polepos_a.cpp`
// + `namco06.cpp`, `namco51/52/53/54.cpp`, `sound/namco.cpp` (POLEPOS_WSG),
// letti alla FONTE:
//   GAME( 1982, polepos, 0, polepos, poleposa, polepos_state, empty_init, ROT0,
//         "Namco", "Pole Position (World)", ... )
//   MASTER_CLOCK 24,576 MHz: Z80 e DUE Z8002 a /8 = **3,072 MHz**
//   screen.set_raw(MASTER/4, 384, 0, 256, 264, 16, 224+16)
//     -> area visibile **256x224**, ROT0 (orizzontale, pannello DRITTO)
//     -> 6.144.000 / (384 x 264) = **60,606 Hz**: quadro di **16.500 us**,
//        **192 cicli** di CPU per riga, **50.688** per quadro
//   custom 51xx/52xx/53xx (MB8843) e 54xx (MB8844) a MASTER/16 = 1,536 MHz,
//   cioe' UN ciclo macchina ogni 12 cicli dello Z80; 06xx a MASTER/512 = 48 kHz
//
// ⭐ NON ESISTE un porting da cui partire ([[polepos_blocco_z8000]]): qui la
// macchina e' trascritta da MAME pezzo per pezzo, e i quattro custom Namco
// girano col LORO programma (51xx/52xx/53xx/54xx.bin della zip) su un core
// MB88xx trascritto da `mb88xx.cpp`, come fa MAME oggi — niente HLE, che
// risponderebbe una bugia coerente ([[feedback_chip_finto_risponde_bugia]]).
// Lo Z8002 e' il core di MAME di OGGI incluso tale e quale
// (`cpus/z8000/z8002_core.h`, generato da `_verify_gfx/polepos_harness/mk_z8002.py`).
//
// ⭐ Il GUSCIO orizzontale e' quello di CABAL (256x224 ROT0, 784x588 a 120/6,
// barra del volume dentro fb); lo STATO in una struct come Q*BERT.
//
// ⛔⛔⛔ NESSUNO STATO GLOBALE: tutto sta in `PpStato`, allocata quando il gioco
// parte ([[feedback_pce_lento_globali_soglia_vram]]).
// ============================================================================
#pragma GCC optimize("O2")

#include <Arduino.h>
#include "lingua.h"   // TR(): scritta di caricamento in italiano / inglese
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <new>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_cache.h"
#if __has_include("driver/ppa.h")
  #include "driver/ppa.h"
  #define PP_HAS_PPA 1
#else
  #define PP_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "audio_pce.h"
#include "sd_rom.h"
#include "font8x8.h"
#include "polepos.h"

extern jd9165_lcd lcd;

#define B_LEFT  0x01
#define B_RIGHT 0x02
#define B_UP    0x04
#define B_DOWN  0x08
#define B_FIRE  0x10
#define B_START 0x20
#define B_COIN  0x40
#define B_EXTRA 0x80

// ======================================================================= MOTORE
// Da qui fino a «FINE MOTORE» il codice gira identico sul cabinato e nel banco
// offline (_verify_gfx/polepos_harness/mk_pptest.py lo ESTRAE da questo file).
// Usa solo: heap_caps_*, bt_get_buttons(), bt_btn_x(), bt_vol_mode(), bt_vol_pct().

extern "C" {
#include "cpus/z80/Z80.h"
}
#include "z80_bus.h"
#include "cpus/z8000/z8002_core.h"
#include "cpus/mb88/mb88_core.h"

// ---------------------------------------------------------------- geometria
#define PP_W   256
#define PP_H   224
#define PP_Y0  16                      // prima riga visibile del bitmap di MAME
#define GW     784                     // 256 x 49/16
#define GH     588                     // 224 x 42/16: 784/588 = 4:3 esatto
#define PP_OX  ((LCD_H_RES - GW) / 2)  // 120
#define PP_OY  ((LCD_V_RES - GH) / 2)  // 6

#define PP_CYC_RIGA    192
#define PP_RIGHE       264
#define PP_CYC_QUADRO  (PP_CYC_RIGA * PP_RIGHE)   // 50.688
#define FRAME_US       16500                      // 50.688 / 3,072 MHz
#define PP_FETTA       96              // fetta massima dello Z80 (= un campione audio)
#define PP_CYC_MCU     12              // un ciclo MB88 = 12 cicli Z80
#define PP_CYC_06XX    64              // il clock del 06xx (48 kHz)
#define PP_CYC_ADC     592             // ADC0804: 74 clock a 384 kHz
#define PP_CYC_CAMP    96              // un campione audio a 32 kHz

// DIP di fabbrica, dai PORT_DIPNAME di `INPUT_PORTS_START( poleposa )` (il set
// World usa quella tabella): DSWA tutto a 1 (1C_1C, 90 s, 3 giri),
// DSWB = Practice B 0x60 | Extended C 0x14 | mph 0x00 | Demo Sounds ON 0x00.
#define PP_DSWA        0xFF
#define PP_DSWB        0x74
#define PP_COIN_QUADRI 6
// sterzo: unita' del «dial» per quadro col joystick (MAME: KEYDELTA 4;
// 05/10 sul cabinato 4 era troppo sensibile -> 1, scelto dall'utente)
#ifndef PP_STERZO_PASSO
#define PP_STERZO_PASSO 1
#endif
#define PP_PEDALE_MAX  0x90            // PORT_MINMAX(0, 0x90)

// audio
#define AUD_RATE       PCE_SAMPLERATE  // 32 kHz
#define AUD_CHUNK      64
#define PP_RING        4096            // campioni STEREO nell'anello
#ifndef PP_GAIN
#define PP_GAIN        19000.0f        // da float (scala MAME) a int16: a 14000 urti ~27k, resto ~5k (banco); 05/10 «leggermente basso» -> +2,7 dB, tosano solo i picchi degli urti
#endif

// Agganci per il banco offline: vuoti nel firmware.
#ifndef PP_SPIA_06
#define PP_SPIA_06(ctrl) do { } while (0)
#endif
#ifndef PP_SPIA_54
#define PP_SPIA_54(v) do { } while (0)
#endif
#ifndef PP_SPIA_52
#define PP_SPIA_52(v) do { } while (0)
#endif
// cronometro del banco offline: nel firmware esegue e basta
#ifndef PP_CRONO
#define PP_CRONO(k, x) x
#endif
#ifndef PP_SPIA_RIGA
#define PP_SPIA_RIGA(y) do { } while (0)
#endif
#ifndef PP_SPIA_MIX
#define PP_SPIA_MIX(w, eng, c1, c2, c3, c4) do { } while (0)
#endif

// i filtri del suono «discrete» (polepos_a.cpp, disc_flt.hxx)
struct PpFiltro { float a1, a2, b0, b1, b2, x1, x2, y1, y2; };

// ⛔⛔⛔ TUTTO lo stato del gioco.
struct PpStato {
    // --- dati da SD ---
    uint8_t  *main_rom;            // 12 KB  Z80
    uint8_t  *sub_rom[2];          // 16 KB  Z8002, byte nell'ordine degli indirizzi
    uint8_t  *chars, *tiles;       // 16 KB  un byte per pixel
    uint8_t  *spr, *bigspr;        // 32 + 128 KB
    uint8_t  *road;                // 20 KB
    uint8_t  *scale;               //  4 KB
    uint8_t  *proms;               //  4 KB
    uint8_t  *wave;                // 256 B
    uint8_t  *engine;              // 16 KB
    uint8_t  *voice;               // 32 KB
    uint8_t  *mcu;                 //  4 KB  51xx 52xx 53xx 54xx

    // --- memorie emulate ---
    uint8_t   z80ram[0x400];       // 8000-83BF (+ registri del suono a 83C0-83FF)
    uint8_t   nvram[0x800];        // 3000-37FF, DEFAULT_ALL_1
    uint8_t   sh[0x3000];          // RAM condivisa 8000-AFFF degli Z8002, big endian
    uint8_t   wsgreg[0x40];

    // --- tavolozza (polepos_palette) ---
    uint16_t  col[128];            // i colori veri, RGB565
    uint32_t  alpha_lut[512];      // bit 16 = trasparente
    uint16_t  bg_lut[256];
    uint32_t  spr_lut[2048];       // bit 16 = trasparente
    uint16_t  road_lut[1024];
    uint16_t  vpm[256];            // m_vertical_position_modifier

    // --- CPU ---
    Z80       z80;
    z8002_device sub[2];
    Mb88      m51, m52, m53, m54;
    int       z80_resto;
    uint64_t  t_ora;               // tempo emulato, cicli Z80 dall'avvio
    uint64_t  t_sub[2];            // dove sono arrivati i due Z8002
    uint64_t  t_mcu[4];            // dove sono arrivati i MB88: 51xx 53xx 52xx 54xx
    // fetta in corso dello Z80 (per sapere l'istante esatto dentro una callback)
    uint64_t  z80_t0;
    int       z80_chiesti;
    bool      z80_sync;            // una scrittura chiede di fermare la fetta
    int       riga;                // riga del raster in corso (0..263)
    bool      z80_irq;             // linea IRQ tenuta
    bool      z80_nmi;             // linea NMI (fronte)

    // --- 74LS259 a 8E ---
    uint8_t   latch;
    bool      sub_reset[2];        // RESB/RESA tenuti
    uint8_t   sub_irq_mask;
    bool      mcu_reset;           // IOSEL
    bool      snd_enable;          // CLSON
    uint8_t   adc_input;           // GASEL
    int8_t    auto_start_mask;     // SB0
    uint8_t   chacl;

    // --- 06xx ---
    uint8_t   c06_ctrl;
    bool      c06_state, c06_stretch, c06_on;
    uint64_t  c06_next;
    uint32_t  c06_period;
    // --- custom ---
    uint8_t   p51_portO, p51_rw;
    uint8_t   p52_cmd; uint16_t p52_addr;
    uint8_t   p53_portO;
    uint8_t   p54_cmd;
    uint8_t   dac54[3], dac52;

    // --- ADC0804 ---
    bool      adc_busy, adc_intr;
    uint64_t  adc_fine;
    uint8_t   adc_result;

    // --- video ---
    uint16_t  road_vscroll, scroll;
    uint16_t *fb;
    uint8_t   pri_vuota;

    // --- ingressi ---
    uint8_t   steer;               // il «dial» virtuale
    uint8_t   steer_last, steer_delta;
    int16_t   steer_accum;
    uint8_t   accel, brake;
    uint8_t   gear;                // 0 = bit a riposo (alto), 1 = bit basso
    uint8_t   coin_quadri;
    bool      coin_prec, x_prec;
    bool      start_btn;           // START del cabinato, in AND con SB0 (vedi pp_in0)
    uint32_t  wdog;

    // --- audio: lo PRODUCE il motore, campione per campione ---
    struct { uint32_t freq, counter; uint8_t vol[4], wf; } voce[8];
    uint32_t  eng_pos; uint8_t eng_msb, eng_lsb; bool eng_on;
    PpFiltro  eng_f[3];
    float     eng_prec, eng_cur;
    uint32_t  eng_fase;
    float     dac54_v[16], dac52_v[16];
    PpFiltro  ch_f[3];             // 54XX: CHANL1, CHANL2, CHANL3 (band pass 1M)
    PpFiltro  c4_hp, c4_lp;        // 52XX: CHANL4
    int16_t  *ring;
    volatile uint32_t r_testa, r_coda;
    uint64_t  t_camp;              // prossimo campione
    uint32_t  n_persi;

    // --- contatori per il banco ---
    uint32_t  n_nmi, n_irq, n_nvi, n_wdog_reset, n_06w, n_06r;
    uint32_t  n_cmd52, n_cmd54;
    int       vol_ultimo;

    // --- tabelle dello Z8002, condivise dalle due CPU ---
    uint16_t *z8k_exec;            // 65.536 x 2 = 128 KB, PSRAM: pochi indirizzi caldi
    uint8_t   z8k_zsp[256];
    bool      z8k_ok;

    void     *guscio;              // lo stato del cabinato (PpGuscio, fuori dal motore)
};
// ⛔ L'UNICO globale del gioco: 4 byte ([[feedback_pce_lento_globali_soglia_vram]]).
static PpStato *ps = nullptr;

static bool pp_stato_nuovo(void)
{
    void *m = heap_caps_calloc(1, sizeof(PpStato), MALLOC_CAP_INTERNAL);
    if (!m) m = heap_caps_calloc(1, sizeof(PpStato), MALLOC_CAP_SPIRAM);
    if (!m) return false;
    ps = new (m) PpStato();             // le classi (Z8002) vanno costruite
    ps->vol_ultimo = -2;
    // la tabella dei 65.536 opcode: letta a ogni istruzione, ma con pochi
    // indirizzi caldi -> PSRAM, la cache fa il resto
    ps->z8k_exec = (uint16_t *)heap_caps_malloc(0x10000 * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
    if (!ps->z8k_exec) ps->z8k_exec = (uint16_t *)heap_caps_malloc(0x10000 * sizeof(uint16_t), MALLOC_CAP_INTERNAL);
    ps->z8k_ok = z8002_device::build_tables(ps->z8k_exec, ps->z8k_zsp);
    return true;
}

// ---------------------------------------------------------------- tavolozza
// polepos_palette(): pesi 0x0e/0x1f/0x43/0x8f sui 4 bit (220/470/1k/2,2k ohm).
static inline uint16_t pp_565(int r, int g, int b)
{
    return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

static void pp_tavolozza(void)
{
    const uint8_t *p = ps->proms;
    #define PP_C(v) (0x0e * ((v) & 1) + 0x1f * (((v) >> 1) & 1) + 0x43 * (((v) >> 2) & 1) + 0x8f * (((v) >> 3) & 1))
    for (int i = 0; i < 128; i++)
        ps->col[i] = pp_565(PP_C(p[0x000 + i]), PP_C(p[0x100 + i]), PP_C(p[0x200 + i]));
    #undef PP_C
    // alpha: il gruppo trasparente e' il colore indiretto 0x2f (configure_groups)
    for (int i = 0; i < 256; i++) {
        const int c = p[0x300 + i];
        const int i0 = (c != 15) ? (0x020 + c) : 0x2f;
        const int i1 = (c != 15) ? (0x060 + c) : 0x2f;
        ps->alpha_lut[i]       = ps->col[i0] | (i0 == 0x2f ? 0x10000u : 0);
        ps->alpha_lut[0x100 + i] = ps->col[i1] | (i1 == 0x2f ? 0x10000u : 0);
    }
    for (int i = 0; i < 256; i++) ps->bg_lut[i] = ps->col[p[0x400 + i] & 0x7f];
    // sprite: trasparente il pen il cui colore indiretto e' 0x1f (transpen_mask)
    for (int i = 0; i < 1024; i++) {
        const int c = p[0xc00 + i];
        const int i0 = (c != 15) ? (0x010 + c) : 0x1f;
        const int i1 = (c != 15) ? (0x050 + c) : 0x1f;
        ps->spr_lut[i]        = ps->col[i0] | (i0 == 0x1f ? 0x10000u : 0);
        ps->spr_lut[0x400 + i] = ps->col[i1] | (i1 == 0x1f ? 0x10000u : 0);
    }
    for (int i = 0; i < 1024; i++) ps->road_lut[i] = ps->col[(0x040 + p[0x800 + i]) & 0x7f];
    for (int i = 0; i < 256; i++)
        ps->vpm[i] = (uint16_t)(p[0x500 + i] + (p[0x600 + i] << 4) + (p[0x700 + i] << 8));
}

// ---------------------------------------------------------------- audio: WSG e motore
// polepos_wsg_device::polepos_sound_w
static void pp_wsg_w(int offset, uint8_t data)
{
    uint8_t *r = ps->wsgreg;
    if (r[offset] == data) return;
    r[offset] = data;
    const int ch = (offset & 0x1f) >> 2;
    auto &v = ps->voce[ch];
    switch (offset & 0x23) {
    case 0x00: case 0x01:
        v.freq = r[ch * 4 + 0x00] + (r[ch * 4 + 0x01] << 8);
        break;
    case 0x23:
        v.wf = data & 7;
        // fall through
    case 0x02: case 0x03:
        v.vol[0] = r[ch * 4 + 0x03] >> 4;
        v.vol[1] = r[ch * 4 + 0x03] & 0x0f;
        v.vol[2] = r[ch * 4 + 0x23] >> 4;
        v.vol[3] = r[ch * 4 + 0x02] >> 4;
        if (r[ch * 4 + 0x23] & 8) v.vol[0] = v.vol[1] = v.vol[2] = v.vol[3] = 0;
        break;
    }
}

// polepos_sound_device: lsb/msb del suono del motore; CLSON a 0 li azzera
static void pp_eng_lsb(uint8_t d) { ps->eng_lsb = d & 62; ps->eng_on = d & 1; }
static void pp_eng_msb(uint8_t d) { ps->eng_msb = d & 63; }

// filter2_context::setup / opamp_m_bandpass_setup / calculate_filter2_coefficients
static void pp_filtro2(PpFiltro *f, int tipo, double fc, double d, double gain, double sr)
{
    const double two_over_T = 2 * sr;
    const double tq = two_over_T * two_over_T;
    const double w = sr * 2.0 * tan(M_PI * fc / sr);
    const double w2 = w * w;
    const double den = tq + d * w * two_over_T + w2;
    double b0 = 0, b1 = 0, b2 = 0;
    f->a1 = (float)(2.0 * (-tq + w2) / den);
    f->a2 = (float)((tq - d * w * two_over_T + w2) / den);
    if (tipo == 0)      { b0 = b2 = w2 / den; b1 = 2.0 * b0; }          // LOWPASS
    else if (tipo == 1) { b0 = b2 = tq / den; b1 = -2.0 * b0; }          // HIGHPASS
    else                { b0 = d * w * two_over_T / den; b1 = 0; b2 = -b0; }   // BANDPASS
    f->b0 = (float)(b0 * gain); f->b1 = (float)(b1 * gain); f->b2 = (float)(b2 * gain);
    f->x1 = f->x2 = f->y1 = f->y2 = 0;
}

static void pp_opamp_m_bandpass(PpFiltro *f, double r1, double r2, double r3, double c1, double c2, double sr)
{
    double r_in, gain;
    if (r2 == 0) { gain = 1; r_in = r1; }
    else { gain = r2 / (r1 + r2); r_in = 1.0 / (1.0 / r1 + 1.0 / r2); }
    const double fc = 1.0 / (2 * M_PI * sqrt(r_in * r3 * c1 * c2));
    const double d = (c1 + c2) / sqrt(r3 / r_in * c1 * c2);
    gain *= -r3 / r_in * c2 / (c1 + c2);
    pp_filtro2(f, 2, fc, d, gain, sr);
}

static inline float pp_passo(PpFiltro *f, float x0)
{
    const float y0 = -f->a1 * f->y1 - f->a2 * f->y2 + f->b0 * x0 + f->b1 * f->x1 + f->b2 * f->x2;
    f->x2 = f->x1; f->x1 = x0; f->y2 = f->y1; f->y1 = y0;
    return y0;
}

// polepos_sound_device::sound_stream_update, UN campione a 24 kHz.
// ⚠️ I filtri MAME li calcola con `machine().sample_rate()` (48 kHz) ma li fa
// girare sullo stream a 24 kHz: si fa uguale, il suono del motore e' quello.
static float pp_motore_campione(void)
{
    if (!ps->eng_on) return 0.0f;
    static const float VOL[8] = {
        // volume_table: (R168 R167 R166 shunt o no + 2200) / 10000
        (float)((1.0/(1.0/1000+1.0/250)) * 3 + 2200) / 10000,
        (float)((1.0/(1.0/1000+1.0/250)) * 2 + 1000 + 2200) / 10000,
        (float)((1.0/(1.0/1000+1.0/250)) * 2 + 2200 + 2200) / 10000,
        (float)((1.0/(1.0/1000+1.0/250)) + 2200 + 1000 + 2200) / 10000,
        (float)(4700 + (1.0/(1.0/1000+1.0/250)) * 2 + 2200) / 10000,
        (float)(4700 + (1.0/(1.0/1000+1.0/250)) + 1000 + 2200) / 10000,
        (float)(4700 + 2200 + (1.0/(1.0/1000+1.0/250)) + 2200) / 10000,
        (float)(4700 + 2200 + 1000 + 2200) / 10000,
    };
    static const float R_OUT[3] = { 4700.0f, 7500.0f, 10000.0f };
    const float r_tot = (float)(1.0 / (1.0 / 4700 + 1.0 / 7500 + 1.0 / 10000));
    const uint32_t clock = (3072000u / 16) * ((ps->eng_msb + 1) * 64 + ps->eng_lsb + 1) / (64 * 64);
    const uint32_t step = (clock << 12) / 24000;
    const unsigned slot = (ps->eng_msb >> 3) & 7;
    const uint8_t *base = ps->engine + slot * 0x800;
    const float x0 = (3.4f / 255 * base[(ps->eng_pos >> 12) & 0x7ff] - 2) * VOL[slot];
    float i_tot = 0;
    for (int k = 0; k < 3; k++) {
        // ⚠️ MAME tosa y0 DOPO step(): lo stato del filtro (y1) resta NON tosato
        float y = pp_passo(&ps->eng_f[k], x0);
        if (y > 1.5f) y = 1.5f;
        if (y < -2.0f) y = -2.0f;
        i_tot += y / R_OUT[k];
    }
    i_tot *= r_tot / 2;
    ps->eng_pos += step;
    return i_tot;
}

// ---- «discrete» (polepos_discrete): DAC a scala R1, op-amp band pass 1M ----
#define PP_VREF 2.0f                   // 5 x 1k / (1,5k + 1k)
static void pp_dac_tabella(float *v, const double *r)
{
    double rt = 0;
    for (int b = 0; b < 4; b++) rt += 1.0 / r[b];
    rt = 1.0 / rt;
    for (int i = 0; i < 16; i++) {
        double it = 0;
        for (int b = 0; b < 4; b++) if ((i >> b) & 1) it += 4.0 / r[b];   // VDATA 4 V
        v[i] = (float)(it * rt);
    }
}

// DST_OP_AMP_FILT, DISC_OP_AMP_FILTER_IS_BAND_PASS_1M (non Norton):
// rTotal = r1 || r3, v = (in - vRef)/r1 * rTotal, biquad, +vRef, rotaie 0..3,5
static void pp_opamp_setup(PpFiltro *f, double r1, double r3, double rF, double c1, double c2, double sr)
{
    const double rt = 1.0 / (1.0 / r1 + 1.0 / r3);
    const double fc = 1.0 / (2 * M_PI * sqrt(rt * rF * c1 * c2));
    const double d = (c1 + c2) / sqrt(rF / rt * c1 * c2);
    const double gain = -rF / rt * c2 / (c1 + c2);
    pp_filtro2(f, 2, fc, d, gain, sr);
    f->b2 = f->b2;                     // (b1 = 0: e' un passa banda)
}

static inline float pp_opamp_passo(PpFiltro *f, float in, float r1, float rt)
{
    const float v = (in - PP_VREF) / r1 * rt;
    float vo = -f->a1 * f->y1 - f->a2 * f->y2 + f->b0 * v + f->b1 * f->x1 + f->b2 * f->x2 + PP_VREF;
    f->x2 = f->x1; f->x1 = v; f->y2 = f->y1;
    if (vo > 3.5f) vo = 3.5f;          // vP - OP_AMP_VP_RAIL_OFFSET
    if (vo < 0.0f) vo = 0.0f;
    f->y1 = vo - PP_VREF;
    return vo;
}

static const double PP_R54[4] = { 47000, 22000, 10000, 4700 };
static const double PP_R52[4] = { 100000, 47000, 22000, 10000 };
#define PP_R54_DAC (1.0 / (1.0/47000 + 1.0/22000 + 1.0/10000 + 1.0/4700))
// (r1 = DAC + Rserie, r3, rF, c1 = c2) di polepos_chanl1/2/3_filt
#define PP_CH1_R1 (PP_R54_DAC + 22000)
#define PP_CH2_R1 (PP_R54_DAC + 15000)
#define PP_CH3_R1 (PP_R54_DAC + 22000)

static void pp_audio_setup(void)
{
    // motore: i coefficienti a 48 kHz (machine().sample_rate()), vedi sopra
    pp_opamp_m_bandpass(&ps->eng_f[0], 220000, 33000, 390000, 0.01e-6, 0.01e-6, 48000);
    pp_opamp_m_bandpass(&ps->eng_f[1], 150000, 22000, 330000, 0.0047e-6, 0.0047e-6, 48000);
    pp_filtro2(&ps->eng_f[2], 1, 950, 1.0 / 0.707, 1, 48000);
    // discrete: al NOSTRO ritmo (il circuito e' analogico, il ritmo e' dell'ambiente)
    pp_dac_tabella(ps->dac54_v, PP_R54);
    pp_dac_tabella(ps->dac52_v, PP_R52);
    pp_opamp_setup(&ps->ch_f[0], PP_CH1_R1, 12000, 120000, 0.0022e-6, 0.0022e-6, AUD_RATE);
    pp_opamp_setup(&ps->ch_f[1], PP_CH2_R1, 15000, 120000, 0.022e-6, 0.022e-6, AUD_RATE);
    pp_opamp_setup(&ps->ch_f[2], PP_CH3_R1, 22000, 180000, 0.047e-6, 0.047e-6, AUD_RATE);
    pp_filtro2(&ps->c4_hp, 1, 100, 1.0 / 0.3, 1, AUD_RATE);
    pp_filtro2(&ps->c4_lp, 0, 1200, 1.0 / 0.8, 1, AUD_RATE);
    // ⭐ Condensatori «gia' carichi»: con gli ingressi a 0 V contro vRef = 2 V i
    // filtri appena accesi danno uno scalino che tosa per mezzo millisecondo (lo
    // schiocco d'accensione: nel banco 23 campioni a fondo scala). Lo si lascia
    // scaricare QUI, prima del primo campione; dopo, l'uscita e' la stessa.
    const float rt0 = (float)(1.0 / (1.0 / PP_CH1_R1 + 1.0 / 12000));
    const float rt1 = (float)(1.0 / (1.0 / PP_CH2_R1 + 1.0 / 15000));
    const float rt2 = (float)(1.0 / (1.0 / PP_CH3_R1 + 1.0 / 22000));
    for (int i = 0; i < AUD_RATE / 10; i++) {
        pp_opamp_passo(&ps->ch_f[0], ps->dac54_v[0], (float)PP_CH1_R1, rt0);
        pp_opamp_passo(&ps->ch_f[1], ps->dac54_v[0], (float)PP_CH2_R1, rt1);
        pp_opamp_passo(&ps->ch_f[2], ps->dac54_v[0], (float)PP_CH3_R1, rt2);
        pp_passo(&ps->c4_lp, pp_passo(&ps->c4_hp, ps->dac52_v[0] - PP_VREF));
    }
}

// UN campione a 32 kHz: WSG (8 voci a 192 kHz mediate su 6), motore
// (24 kHz interpolato), discrete. Mix dei `add_route` del machine_config.
static void pp_campione(void)
{
    // --- WSG: 4 uscite (fronte sx/dx, retro sx/dx) ---
    float w[4] = { 0, 0, 0, 0 };
    if (ps->snd_enable) {
        for (int ch = 0; ch < 8; ch++) {
            auto &v = ps->voce[ch];
            if (!(v.vol[0] | v.vol[1] | v.vol[2] | v.vol[3])) continue;
            int somma = 0;
            uint32_t c = v.counter;
            const uint8_t *wf = ps->wave + (v.wf << 5);
            for (int k = 0; k < 6; k++) {           // 192 kHz / 32 kHz
                somma += (wf[(c >> 17) & 0x1f] & 0x0f) - 8;
                c += v.freq;
            }
            v.counter = c;
            for (int o = 0; o < 4; o++) w[o] += (float)(somma * v.vol[o]);
        }
        for (int o = 0; o < 4; o++) w[o] *= 1.0f / (6.0f * 1024.0f);   // MIX_RES = 128 x 8
    }
    // --- motore a 24 kHz, interpolato ---
    ps->eng_fase += 24000;
    while (ps->eng_fase >= AUD_RATE) {
        ps->eng_fase -= AUD_RATE;
        ps->eng_prec = ps->eng_cur;
        ps->eng_cur = pp_motore_campione();
    }
    const float t = (float)ps->eng_fase / (float)AUD_RATE;
    const float eng = ps->eng_prec + (ps->eng_cur - ps->eng_prec) * t;
    // --- discrete ---
    static const float RT[3] = {
        (float)(1.0 / (1.0 / PP_CH1_R1 + 1.0 / 12000)),
        (float)(1.0 / (1.0 / PP_CH2_R1 + 1.0 / 15000)),
        (float)(1.0 / (1.0 / PP_CH3_R1 + 1.0 / 22000)),
    };
    const float c1 = pp_opamp_passo(&ps->ch_f[0], ps->dac54_v[ps->dac54[2] & 15], (float)PP_CH1_R1, RT[0]) - PP_VREF;
    const float c2 = pp_opamp_passo(&ps->ch_f[1], ps->dac54_v[ps->dac54[1] & 15], (float)PP_CH2_R1, RT[1]) - PP_VREF;
    const float c3 = pp_opamp_passo(&ps->ch_f[2], ps->dac54_v[ps->dac54[0] & 15], (float)PP_CH3_R1, RT[2]) - PP_VREF;
    float c4 = pp_passo(&ps->c4_lp, pp_passo(&ps->c4_hp, ps->dac52_v[ps->dac52 & 15] - PP_VREF)) * 0.5f;
    if (c4 < 0) c4 = 0;
    if (c4 > 5.0f - 1.5f - PP_VREF) c4 = 5.0f - 1.5f - PP_VREF;
    const float disc = (c1 + c2 + c3 + c4) * (32767.0f / 2.0f / 32768.0f);
    PP_SPIA_MIX(w, eng, c1, c2, c3, c4);
    // --- add_route: WSG 0.80, discrete 0.90, motore 0.90 x 0.77 su TUTTI gli altoparlanti ---
    const float comune = 0.90f * disc + 0.90f * 0.77f * eng;
    const float sx = 0.80f * (w[0] + w[2]) + 2.0f * comune;   // fronte + retro
    const float dx = 0.80f * (w[1] + w[3]) + 2.0f * comune;
    int32_t l = (int32_t)(sx * PP_GAIN), r = (int32_t)(dx * PP_GAIN);
    if (l > 32767) l = 32767; if (l < -32768) l = -32768;
    if (r > 32767) r = 32767; if (r < -32768) r = -32768;
    const uint32_t h = ps->r_testa;
    if (h - ps->r_coda >= PP_RING) { ps->n_persi++; return; }   // anello pieno
    ps->ring[(h % PP_RING) * 2]     = (int16_t)l;
    ps->ring[(h % PP_RING) * 2 + 1] = (int16_t)r;
    __sync_synchronize();
    ps->r_testa = h + 1;
}

// ---------------------------------------------------------------- 06xx e custom
static inline uint64_t pp_z80_adesso(void)
{
    return ps->z80_t0 + (uint64_t)(ps->z80_chiesti - ps->z80.ICount);
}

// la sincronizzazione di MAME: la fetta dello Z80 si ferma QUI, gli altri lo
// raggiungono, poi la scrittura si applica ([[feedback_chip_deve_avanzare_a_ogni_accesso]])
static void pp_raggiungi(uint64_t t);
static void pp_sync_z80(void)
{
    const uint64_t t = pp_z80_adesso();
    ps->z80_chiesti -= ps->z80.ICount;     // i cicli davvero fatti
    ps->z80.ICount = 0;
    ps->z80_sync = true;
    pp_raggiungi(t);
}

static void pp_set_nmi(bool st)
{
    if (st && !ps->z80_nmi) { IntZ80(&ps->z80, INT_NMI); ps->n_nmi++; }
    ps->z80_nmi = st;
}

static void pp_chipsel(int n, bool st)
{
    Mb88 *m = (n == 0) ? &ps->m51 : (n == 1) ? &ps->m53 : (n == 2) ? &ps->m52 : &ps->m54;
    mb88_set_input(m, MB88_IRQ_LINE, st ? 1 : 0);
}

// namco_06xx_device::nmi_generate
static void pp_06_evento(void)
{
    ps->c06_state = !ps->c06_state;
    if (ps->c06_state) ps->p51_rw = (ps->c06_ctrl >> 4) & 1;     // solo il 51xx ha rw
    if (ps->c06_state && !ps->c06_stretch) pp_set_nmi(true);
    else pp_set_nmi(false);
    ps->c06_stretch = false;
    for (int i = 0; i < 4; i++) pp_chipsel(i, ((ps->c06_ctrl >> i) & 1) && ps->c06_state);
}

static void pp_06_ctrl_w(uint8_t data, uint64_t t)
{
    ps->c06_ctrl = data;
    PP_SPIA_06(data);
    if ((data & 0xe0) == 0) {
        ps->c06_on = false;
        ps->c06_state = false;
        pp_set_nmi(false);
        for (int i = 0; i < 4; i++) pp_chipsel(i, false);
    } else {
        if (data & 0x10) { pp_set_nmi(false); ps->c06_stretch = true; }
        else ps->c06_stretch = false;
        const uint32_t divisor = 1u << ((data & 0xe0) >> 5);
        ps->c06_period = 32u * divisor;               // (1 / (48 kHz / div)) / 2
        ps->c06_next = (t / PP_CYC_06XX + 1) * PP_CYC_06XX;   // prossimo fronte del clock
        ps->c06_on = true;
    }
}

static uint8_t pp_06_data_r(void)
{
    ps->n_06r++;
    if (!(ps->c06_ctrl & 0x10)) return 0;             // lettura in modo scrittura
    uint8_t r = 0xff;
    if (ps->c06_ctrl & 1) r &= ps->p51_portO;         // 51xx read
    if (ps->c06_ctrl & 2) r &= ps->p53_portO;         // 53xx read
    return r;                                         // 52xx/54xx: 0xff
}

static void pp_06_data_w(uint8_t data)
{
    ps->n_06w++;
    if (ps->c06_ctrl & 0x10) return;                  // scrittura in modo lettura
    if (ps->c06_ctrl & 1) ps->p51_portO = data;
    if (ps->c06_ctrl & 4) { ps->p52_cmd = data; ps->n_cmd52++; PP_SPIA_52(data); }
    if (ps->c06_ctrl & 8) { ps->p54_cmd = data; ps->n_cmd54++; PP_SPIA_54(data); }
}

// ---- ingressi della macchina ----
static uint8_t pp_in0(void)
{
    uint8_t v = 0xFF;
    if (ps->gear) v &= ~0x02;                         // Gear Change (PORT_TOGGLE, attivo basso)
    // start 1, comandato dal programma (SB0). Il mobile originale non ha START:
    // se lo Z80 non lo «preme» (8219 rimasto a 1) il gioco resta per sempre su
    // PUSH START BUTTON con un credito in cassa (riprodotto nel banco, 05/10).
    // Il tasto START del cabinato chiude lo stesso contatto.
    if (!ps->auto_start_mask || ps->start_btn) v &= ~0x04;
    if (ps->coin_quadri) v &= ~0x10;                  // COIN1
    return v;
}

// polepos_state::steering_changed_r / steering_delta_r (letti dal 53xx)
static uint8_t pp_steer_changed(void)
{
    const uint8_t nuovo = ps->steer;
    ps->steer_accum += (int8_t)(nuovo - ps->steer_last) * 2;
    ps->steer_last = nuovo;
    if (ps->steer_accum < 0) { ps->steer_delta = 0; ps->steer_accum++; }
    else if (ps->steer_accum > 0) { ps->steer_delta = 1; ps->steer_accum--; }
    return ps->steer_accum & 1;
}

// 51xx (MB8843): namco_51xx_device
static uint8_t m51_k(void *c) { (void)c; return (uint8_t)((ps->p51_rw << 3) | (ps->p51_portO & 0x07)); }
static uint8_t m51_r(void *c, int p)
{
    (void)c;
    switch (p) {
    case 0: return PP_DSWB & 0x0f;
    case 1: return PP_DSWB >> 4;
    case 2: return pp_in0() & 0x0f;
    default: return pp_in0() >> 4;
    }
}
static void m51_o(void *c, uint8_t d, uint8_t m) { (void)c; (void)m; ps->p51_portO = d; }
// 53xx (MB8843)
static uint8_t m53_k(void *c) { (void)c; return 0; }      // namco_53xx_k_r: a massa
static uint8_t m53_r(void *c, int p)
{
    (void)c;
    switch (p) {
    case 0: return pp_steer_changed();
    case 1: return ps->steer_delta;
    case 2: return PP_DSWA & 0x0f;
    default: return PP_DSWA >> 4;
    }
}
static void m53_o(void *c, uint8_t d, uint8_t m) { (void)c; (void)m; ps->p53_portO = d; }
// 52xx (MB8843): il lettore di campioni
static uint8_t m52_k(void *c) { (void)c; return ps->p52_cmd & 0x0f; }
static int     m52_si(void *c) { (void)c; return 1; }      // tirato a +5 V
static uint8_t m52_r(void *c, int p)
{
    (void)c;
    const uint8_t b = (ps->p52_addr < 0x8000) ? ps->voice[ps->p52_addr] : 0xff;
    if (p == 0) return b & 0x0f;
    if (p == 1) return b >> 4;
    return 0;
}
static void m52_w(void *c, int p, uint8_t d)
{
    (void)c;
    if (p == 2) ps->p52_addr = (uint16_t)((ps->p52_addr & 0xfff0) | (d & 0xf));
    else if (p == 3) ps->p52_addr = (uint16_t)((ps->p52_addr & 0xff0f) | ((d & 0xf) << 4));
}
static void m52_o(void *c, uint8_t d, uint8_t m) { (void)c; (void)m; ps->p52_addr = (uint16_t)((ps->p52_addr & 0x00ff) | (d << 8)); }
static void m52_p(void *c, uint8_t d) { (void)c; ps->dac52 = d & 0x0f; }
// 54xx (MB8844): il generatore di rumore
static uint8_t m54_k(void *c) { (void)c; return ps->p54_cmd >> 4; }
static uint8_t m54_r(void *c, int p) { (void)c; return (p == 0) ? (ps->p54_cmd & 0x0f) : 0; }
static void m54_o(void *c, uint8_t d, uint8_t m)
{
    (void)c;
    if (m == 0x0f) ps->dac54[0] = d & 0x0f;
    else ps->dac54[1] = d >> 4;
}
static void m54_w(void *c, int p, uint8_t d) { (void)c; if (p == 1) ps->dac54[2] = d & 0x0f; }

// ---- ADC0804 (pedali) ----
static void pp_adc_aggiorna(uint64_t t)
{
    if (ps->adc_busy && t >= ps->adc_fine) {
        ps->adc_busy = false;
        ps->adc_result = (ps->adc_input & 1) ? ps->accel : ps->brake;   // m_analog_io {BRAKE, ACCEL}
        ps->adc_intr = true;
    }
}

// ---------------------------------------------------------------- bus Z80
static uint8_t pp_ready_r(void)
{
    uint8_t r = 0xff;
    if (ps->riga >= 128) r ^= 0x02;                   // 128V
    pp_adc_aggiorna(pp_z80_adesso());
    if (ps->adc_intr) r ^= 0x08;                      // ADC End Flag
    return r;
}

static void pp_latch_w(int bit, int st);

static uint8_t pp_z80_rd(uint16_t a)
{
    if (a < 0x3000) return ps->main_rom[a];
    if (a < 0x4000) return ps->nvram[a & 0x7ff];
    if (a < 0x4800) return ps->sh[0x0000 + ((a & 0x7ff) << 1) + 1];     // sprite_r
    if (a < 0x4c00) return ps->sh[0x1000 + ((a & 0x3ff) << 1) + 1];     // road_r
    if (a < 0x5000) return ps->sh[0x1800 + ((a & 0x3ff) << 1) + 1];     // alpha_r
    if (a < 0x5800) return ps->sh[0x2000 + ((a & 0x7ff) << 1) + 1];     // view_r
    if (a < 0x8000) return 0;
    if (a < 0x9000) {
        const unsigned o = a & 0x3ff;
        return (o < 0x3c0) ? ps->z80ram[o] : ps->wsgreg[o - 0x3c0];
    }
    if (a < 0xa000) {
        if (a & 0x100) return ps->c06_ctrl;
        pp_sync_z80();                                // i custom all'istante giusto
        return pp_06_data_r();
    }
    if (a < 0xb000) { if (((a >> 8) & 3) == 0) return pp_ready_r(); return 0; }
    return 0;
}

static void pp_z80_wr(uint16_t a, uint8_t v)
{
    if (a < 0x3000) return;
    if (a < 0x4000) { ps->nvram[a & 0x7ff] = v; return; }
    if (a < 0x4800) { ps->sh[0x0000 + ((a & 0x7ff) << 1) + 1] = v; return; }
    if (a < 0x4c00) { ps->sh[0x1000 + ((a & 0x3ff) << 1) + 1] = v; return; }
    if (a < 0x5000) { ps->sh[0x1800 + ((a & 0x3ff) << 1) + 1] = v; return; }
    if (a < 0x5800) { ps->sh[0x2000 + ((a & 0x7ff) << 1) + 1] = v; return; }
    if (a < 0x8000) return;
    if (a < 0x9000) {
        const unsigned o = a & 0x3ff;
        if (o < 0x3c0) ps->z80ram[o] = v;
        else pp_wsg_w((int)(o - 0x3c0), v);
        return;
    }
    if (a < 0xa000) {
        const uint64_t t = pp_z80_adesso();
        pp_sync_z80();                                // MAME: synchronize()
        if (a & 0x100) pp_06_ctrl_w(v, t);
        else pp_06_data_w(v);
        return;
    }
    if (a < 0xb000) {
        switch ((a >> 8) & 3) {
        case 0: pp_sync_z80(); pp_latch_w(a & 7, v & 1); return;   // reset dei custom: a istante esatto
        case 1: ps->wdog = 0; return;                 // WDR
        case 2: pp_eng_lsb(v); return;                // XSOUND
        default: pp_eng_msb(v); return;               // XSON
        }
    }
}

static uint8_t pp_z80_in(uint16_t p)
{
    (void)p;
    pp_adc_aggiorna(pp_z80_adesso());
    ps->adc_intr = false;                             // RD_STROBED
    return ps->adc_result;
}

static void pp_z80_out(uint16_t p, uint8_t v)
{
    (void)p; (void)v;
    ps->adc_intr = false;                             // write: nuova conversione
    if (!ps->adc_busy) { ps->adc_busy = true; ps->adc_fine = pp_z80_adesso() + PP_CYC_ADC; }
}

static const Z80Bus PP_BUS = { pp_z80_rd, pp_z80_wr, pp_z80_in, pp_z80_out, pp_z80_rd };

// ---- il 74LS259 ----
static void pp_reset_mcu(bool tenuto)
{
    mb88_set_reset(&ps->m51, tenuto);
    mb88_set_reset(&ps->m52, tenuto);
    mb88_set_reset(&ps->m53, tenuto);
    mb88_set_reset(&ps->m54, tenuto);
}

static void pp_sub_reset(int n, bool tenuto)
{
    if (ps->sub_reset[n] && !tenuto) ps->sub[n].reset();   // al rilascio: device_reset
    ps->sub_reset[n] = tenuto;
}

static void pp_latch_w(int bit, int st)
{
    const uint8_t prima = ps->latch;
    if (st) ps->latch |= (uint8_t)(1 << bit); else ps->latch &= (uint8_t)~(1 << bit);
    if (prima == ps->latch && bit != 0) return;
    switch (bit) {
    case 0:                                           // IRQON (0 = ack)
        if (!st) { ps->z80_irq = false; ps->z80.IRequest = INT_NONE; }
        break;
    case 1: ps->mcu_reset = !st; pp_reset_mcu(!st); break;   // IOSEL
    case 2:                                           // CLSON
        ps->snd_enable = st != 0;
        if (!st) { pp_eng_lsb(0); pp_eng_msb(0); }
        break;
    case 3: ps->adc_input = (uint8_t)st; break;       // GASEL
    case 4: pp_sub_reset(0, !st); break;              // RESB
    case 5: pp_sub_reset(1, !st); break;              // RESA
    case 6: ps->auto_start_mask = (int8_t)!st; break; // SB0
    case 7: ps->chacl = (uint8_t)st; break;           // CHACL
    }
}

// ---------------------------------------------------------------- bus Z8002
// z8002_map: ROM 0000-7FFF (16 KB caricati, il resto 0), RAM condivisa 8000-AFFF,
// 6000-7FFF in scrittura = NVI enable (NON condiviso), C000+ = scroll.
static uint16_t pp_sub_rd(void *ctx, uint32_t a)
{
    PpStato *p = ps;
    a &= 0xfffe;
    if (a < 0x4000) { const uint8_t *m = p->sub_rom[(int)(intptr_t)ctx] + a; return (uint16_t)((m[0] << 8) | m[1]); }
    if (a >= 0x8000 && a < 0xb000) { const uint8_t *m = p->sh + (a - 0x8000); return (uint16_t)((m[0] << 8) | m[1]); }
    return 0;                                         // ROM fuori dai 16 KB: ERASE00
}

static void pp_sub_wr(void *ctx, uint32_t a, uint16_t d, uint16_t mask)
{
    const int n = (int)(intptr_t)ctx;
    a &= 0xfffe;
    if (a >= 0x8000 && a < 0xb000) {
        uint8_t *m = ps->sh + (a - 0x8000);
        if (mask & 0xff00) m[0] = (uint8_t)(d >> 8);
        if (mask & 0x00ff) m[1] = (uint8_t)d;
        return;
    }
    if (a >= 0x6000 && a < 0x8000) {                  // z8002_nvi_enable_w<n>
        const uint8_t v = d & 1;
        ps->sub_irq_mask = v;
        if (!v) ps->sub[n].set_input_line(z8002_device::NVI_LINE, CLEAR_LINE);
        return;
    }
    if (a >= 0xc000) {
        const unsigned f = a & 0x0700;
        if (f == 0x000) ps->scroll = (uint16_t)((ps->scroll & ~mask) | (d & mask));
        else if (f == 0x100) ps->road_vscroll = (uint16_t)((ps->road_vscroll & ~mask) | (d & mask));
    }
}

// ---------------------------------------------------------------- esecuzione
// Tutte le CPU nello stesso tempo (cicli Z80): lo Z80 fa la sua fetta, poi
// MB88 e Z8002 lo raggiungono. Una scrittura al 06xx ferma la fetta a meta'
// (pp_sync_z80), come la synchronize() di MAME.
// ⚡ I quattro MB88 non si parlano fra loro: parlano SOLO con lo Z80, e
// sempre attraverso cose che cambiano a fetta FERMA (06xx, porte, reset, TC).
// Quindi ognuno ha il SUO tempo e lo si porta avanti solo quando serve:
//   · tutti e quattro agli eventi del 06xx, agli accessi dello Z80 al 06xx e
//     al latch (pp_sync_z80), al vblank;
//   · 52xx e 54xx anche a ogni campione audio, perche' il loro DAC suona.
// Cosi' il 51xx e il 53xx fanno pezzi lunghi, e il salto dell'attesa del core
// (mb88_core.h) ha giri interi da saltare.
static inline void pp_mcu_raggiungi(Mb88 *m, uint64_t *tm, uint64_t t)
{
    if (*tm + PP_CYC_MCU > t) return;
    const uint64_t n = (t - *tm) / PP_CYC_MCU;
    mb88_run(m, (int)n);
    *tm += n * PP_CYC_MCU;
}

static void pp_raggiungi(uint64_t t)
{
    pp_mcu_raggiungi(&ps->m51, &ps->t_mcu[0], t);
    pp_mcu_raggiungi(&ps->m53, &ps->t_mcu[1], t);
    pp_mcu_raggiungi(&ps->m52, &ps->t_mcu[2], t);
    pp_mcu_raggiungi(&ps->m54, &ps->t_mcu[3], t);
}

static void pp_sub_raggiungi(int n, uint64_t t)
{
    if (ps->t_sub[n] >= t) return;
    if (ps->sub_reset[n]) { ps->t_sub[n] = t; return; }
    const int voglio = (int)(t - ps->t_sub[n]);
    const int resto = ps->sub[n].run(voglio);
    ps->t_sub[n] = t + (uint64_t)(-resto);                  // lo sforo resta sul conto
}

static void pp_esegui_fino(uint64_t t)
{
    while (ps->t_ora < t) {
        uint64_t fine = t;
        if (fine - ps->t_ora > PP_FETTA) fine = ps->t_ora + PP_FETTA;
        if (ps->c06_on && ps->c06_next > ps->t_ora && ps->c06_next < fine) fine = ps->c06_next;
        if (ps->t_camp > ps->t_ora && ps->t_camp < fine) fine = ps->t_camp;

        // IRQ di LIVELLO: tenuto finche' il gioco non scrive IRQON a 0
        if (ps->z80_irq && (ps->z80.IFF & 1)) IntZ80(&ps->z80, INT_RST38);
        ps->z80.IRequest = ps->z80_irq ? INT_RST38 : INT_NONE;

        // lo Z80. z80_resto <= 0: lo Z80 e' AVANTI di -z80_resto cicli (lo
        // sforo dell'ultima istruzione della fetta prima).
        ps->z80_t0 = ps->t_ora - ps->z80_resto;
        const int voglio = (int)(fine - ps->t_ora) + ps->z80_resto;
        ps->z80_sync = false;
        if (voglio > 0) {
            ps->z80_chiesti = voglio;
            int resto;
            PP_CRONO(0, resto = ExecZ80(&ps->z80, voglio));
            if (ps->z80_sync) {
                // una callback ha fermato la fetta: lo Z80 e' esattamente qui
                const uint64_t tz = ps->z80_t0 + (uint64_t)ps->z80_chiesti;
                if (tz > fine) fine = tz;
                ps->z80_resto = (int)((int64_t)fine - (int64_t)tz);   // 0, o il pezzo che manca
                if (ps->z80_resto > 0) {                              // fermo PRIMA di fine
                    fine = tz; ps->z80_resto = 0;
                }
            } else ps->z80_resto = resto;
        } else ps->z80_resto = voglio;
        ps->t_ora = fine;

        // eventi a quest'istante: prima i custom raggiungono l'istante, poi il 06xx
        if (ps->c06_on && ps->c06_next <= ps->t_ora) {
            PP_CRONO(1, pp_raggiungi(ps->t_ora));
            while (ps->c06_on && ps->c06_next <= ps->t_ora) {
                pp_06_evento();
                ps->c06_next += ps->c06_period;
            }
        }
        if (ps->t_camp <= ps->t_ora) {
            PP_CRONO(1, pp_mcu_raggiungi(&ps->m52, &ps->t_mcu[2], ps->t_ora));
            PP_CRONO(1, pp_mcu_raggiungi(&ps->m54, &ps->t_mcu[3], ps->t_ora));
            PP_CRONO(4, pp_campione());
            ps->t_camp += PP_CYC_CAMP;
        }
    }
    // ⚡ gli Z8002 si allineano UNA volta per riga, come nello scheduler di MAME
    // (il timer di riga ferma tutte le CPU ogni 64 us): parlano con lo Z80 solo
    // dalla RAM condivisa, e a nessuno serve un istante piu' fine.
    PP_CRONO(2, pp_sub_raggiungi(0, t));
    PP_CRONO(3, pp_sub_raggiungi(1, t));
}

static void pp_vblank(bool st)
{
    pp_mcu_raggiungi(&ps->m51, &ps->t_mcu[0], ps->t_ora);   // il TC cambia ADESSO
    // 51xx: il timer conta sui fronti di DISCESA della linea TC = vblank negato
    mb88_set_input(&ps->m51, MB88_TC_LINE, st ? 0 : 1);
}

static void pp_macchina_reset(void);

static void pp_run_frame(void)
{
    // ingressi del quadro
    const uint8_t k = bt_get_buttons();
    if (k & B_LEFT)  ps->steer = (uint8_t)(ps->steer - PP_STERZO_PASSO);
    if (k & B_RIGHT) ps->steer = (uint8_t)(ps->steer + PP_STERZO_PASSO);
    ps->accel = (k & B_FIRE)  ? PP_PEDALE_MAX : 0;
    ps->brake = (k & B_EXTRA) ? PP_PEDALE_MAX : 0;
    // cambio sul tasto X a toggle (05/10, richiesta utente): ogni pressione
    // alterna bassa/alta, come il PORT_TOGGLE di MAME
    const bool x = bt_btn_x();
    if (x && !ps->x_prec) ps->gear ^= 1;
    ps->x_prec = x;
    ps->start_btn = (k & B_START) != 0;
    const bool coin = (k & B_COIN) != 0;
    if (coin && !ps->coin_prec) ps->coin_quadri = PP_COIN_QUADRI;
    ps->coin_prec = coin;

    for (int y = 0; y < PP_RIGHE; y++) {
        ps->riga = y;
        // polepos_state::scanline
        if ((y == 64 || y == 192) && (ps->latch & 1)) { ps->z80_irq = true; ps->n_irq++; }
        if (y == 240 && ps->sub_irq_mask) {
            ps->sub[0].set_input_line(z8002_device::NVI_LINE, ASSERT_LINE);
            ps->sub[1].set_input_line(z8002_device::NVI_LINE, ASSERT_LINE);
            ps->n_nvi++;
        }
        if (y == 240) pp_vblank(true);
        if (y == 16)  pp_vblank(false);
        pp_esegui_fino(ps->t_ora + PP_CYC_RIGA);
        PP_SPIA_RIGA(y);
    }

    if (ps->coin_quadri) ps->coin_quadri--;
    // watchdog: 16 vblank senza WDR resettano la macchina
    if (++ps->wdog >= 16) { ps->n_wdog_reset++; pp_macchina_reset(); }
}

// ---------------------------------------------------------------- disegno
// screen_update(): sfondo (righe 0..127), strada (128..255), sprite, alpha.
// Il nostro fb e' la finestra visibile: righe 16..239 del bitmap di MAME.
static inline uint16_t pp_w16(const uint8_t *m, int i) { return (uint16_t)((m[i * 2] << 8) | m[i * 2 + 1]); }

static void pp_draw_bg(void)
{
    const uint8_t *view = ps->sh + 0x2000;
    const int scroll = ps->scroll;
    for (int y = PP_Y0; y < 128; y++) {
        uint16_t *riga = ps->fb + (size_t)(y - PP_Y0) * PP_W;
        const int row = y >> 3, ry = y & 7;
        for (int x = 0; x < PP_W; x++) {
            const int tx = (x + scroll) & 511;
            // TILEMAP_SCAN_COLS 64x16: tile_index = col * 16 + row
            const uint16_t w = pp_w16(view, (tx >> 3) * 16 + row);
            const int code = ((w & 0xff) | ((w & 0x4000) >> 6)) & 0xff;   // % 256 elementi
            const int color = (w & 0x3f00) >> 8;
            const int pen = ps->tiles[code * 64 + ry * 8 + (tx & 7)];
            riga[x] = ps->bg_lut[color * 4 + pen];
        }
    }
}

static void pp_draw_road(void)
{
    const uint8_t *road16 = ps->sh + 0x1000;
    const uint8_t *rb1 = ps->road + 0x2000, *rb2 = ps->road + 0x4000;
    for (int y = 128; y < PP_Y0 + PP_H; y++) {
        uint16_t scan[256 + 8];
        uint16_t *dest = scan;
        const int yoffs = ((ps->vpm[y] + ps->road_vscroll) >> 3) & 0x1ff;
        const int roadpal = pp_w16(road16, yoffs) & 15;
        const int pen_base = roadpal << 6;
        int xoffs = pp_w16(road16, 0x380 + (y & 0x7f)) & 0x3ff;
        const int xscroll = xoffs & 7;
        xoffs &= ~7;
        for (int x = 0; x < 256 / 8 + 1; x++, xoffs += 8) {
            if (xoffs & 0x200) {
                for (int i = 0; i < 8; i++) *dest++ = (uint16_t)(pen_base | 0);
            } else {
                const int romoffs = ((y & 0x07f) << 6) + ((xoffs & 0x1f8) >> 3);
                const int control = ps->road[romoffs];
                const int bits1 = rb1[romoffs];
                const int bits2 = rb2[(romoffs & 0xfff) | ((romoffs & 0x1000) >> 1)];
                int roadval = control & 0x3f;
                const int carin = control >> 7;
                for (int i = 8; i > 0; i--) {
                    int bits = ((bits1 >> i) & 1) + (((bits2 >> i) & 1) << 1);
                    if (!carin && bits) bits++;
                    *dest++ = (uint16_t)(pen_base | (roadval & 0x3f));
                    roadval += bits;
                }
            }
        }
        uint16_t *riga = ps->fb + (size_t)(y - PP_Y0) * PP_W;
        for (int x = 0; x < PP_W; x++) riga[x] = ps->road_lut[scan[x + xscroll]];
    }
}

static void pp_zoom_sprite(bool big, uint32_t code, uint32_t color, bool flipx, int sx, int sy, int sizex, int sizey)
{
    const int w = big ? 32 : 16;
    const uint8_t *gfxdata = (big ? ps->bigspr : ps->spr) + (code % 128) * (w * w);
    const uint32_t *lut = ps->spr_lut + color * 16;
    const int offsxor = flipx ? (big ? 0x1f : 0x0f) : 0;
    for (int y = 0; y <= sizey; y++) {
        const int yy = (sy + y) & 0x1ff;
        if (yy >= 0x10 && yy < 0xf0) {
            int dy = ps->scale[(y << 6) + sizey] & 0x1f;
            int xx = sx & 0x3ff;
            int siz = 0, offs = 0;
            if (!big) dy >>= 1;
            const uint8_t *src = &gfxdata[dy * w];
            uint16_t *riga = ps->fb + (size_t)(yy - PP_Y0) * PP_W;
            for (int x = (big ? 0x40 : 0x20); x > 0; x--) {
                if (xx < 0x100) {
                    const uint32_t c = lut[src[(offs / 2) ^ offsxor]];
                    if (!(c & 0x10000u)) riga[xx] = (uint16_t)c;
                }
                offs++;
                siz = siz + 1 + sizex;
                if (siz & 0x40) { siz &= 0x3f; xx = (xx + 1) & 0x3ff; }
            }
        }
    }
}

static void pp_draw_sprites(void)
{
    const uint8_t *spr16 = ps->sh;
    for (int i = 0; i < 64; i++) {
        const uint16_t pos0 = pp_w16(spr16, 0x380 + 2 * i), pos1 = pp_w16(spr16, 0x381 + 2 * i);
        const uint16_t siz0 = pp_w16(spr16, 0x780 + 2 * i), siz1 = pp_w16(spr16, 0x781 + 2 * i);
        const int sx = (pos1 & 0x3ff) - 0x40 + 4;
        const int sy = 512 - (pos0 & 0x1ff) + 1;      // buffer degli sprite: una riga di ritardo
        const int sizex = (siz1 & 0x3f00) >> 8;
        const int sizey = (siz0 & 0x3f00) >> 8;
        const int code = siz0 & 0x7f;
        const bool flipx = (siz0 >> 7) & 1;
        int color = siz1 & 0x3f;
        if (sy >= 128) color |= 0x40;                 // 128V
        pp_zoom_sprite((siz0 >> 15) & 1, code, color, flipx, sx, sy, sizex, sizey);
    }
}

static void pp_draw_tx(void)
{
    const uint8_t *alpha = ps->sh + 0x1800;
    for (int y = PP_Y0; y < PP_Y0 + PP_H; y++) {
        uint16_t *riga = ps->fb + (size_t)(y - PP_Y0) * PP_W;
        const int row = y >> 3, ry = y & 7;
        for (int col = 0; col < 32; col++) {
            const int ti = row * 32 + col;
            const uint16_t w = pp_w16(alpha, ti);
            int code = (w & 0xff) | ((w & 0x4000) >> 6);
            int color = (w & 0x3f00) >> 8;
            if (ps->chacl == 0) { code &= 0xff; color = 0; }
            if (ti >= 32 * 16) color |= 0x40;         // 128V
            code &= 0xff;                             // % 256 elementi
            const uint8_t *g = ps->chars + code * 64 + ry * 8;
            const uint32_t *lut = ps->alpha_lut + color * 4;
            uint16_t *d = riga + col * 8;
            for (int x = 0; x < 8; x++) {
                const uint32_t c = lut[g[x]];
                if (!(c & 0x10000u)) d[x] = (uint16_t)c;
            }
        }
    }
}

// ---------------------------------------------------------------- barra
// Trascritta da CABAL (stesso quadro 256x224, pannello dritto): dentro fb,
// ultima cosa del quadro ([[feedback_vol_bar_no_flicker]]).
static void pp_draw_vol_bar(void)
{
    if (!bt_vol_mode()) return;
    const int BW = 200, BH = 9, BX = (PP_W - BW) / 2, BY = 4;
    const int vfill = BW * bt_vol_pct() / 100;
    for (int y = 0; y < BH; y++) {
        uint16_t *row = ps->fb + (size_t)(BY + y) * PP_W + BX;
        for (int x = 0; x < BW; x++) {
            const bool bordo = (y < 1 || y >= BH - 1 || x < 1 || x >= BW - 1);
            row[x] = bordo ? 0xFFFF : (x < vfill ? 0x07E0 : 0x2104);
        }
    }
}

static void pp_render(void)
{
    pp_draw_bg();
    pp_draw_road();
    pp_draw_sprites();
    pp_draw_tx();
    pp_draw_vol_bar();
}

// ---------------------------------------------------------------- accensione
static void pp_mcu_prepara(Mb88 *m, const uint8_t *rom,
                           uint8_t (*k)(void *), void (*o)(void *, uint8_t, uint8_t),
                           void (*p)(void *, uint8_t), uint8_t (*r)(void *, int),
                           void (*w)(void *, int, uint8_t), int (*si)(void *))
{
    memset(m, 0, sizeof(*m));
    m->rom = rom; m->ctx = nullptr;
    m->read_k = k; m->write_o = o; m->write_p = p; m->read_r = r; m->write_r = w; m->read_si = si;
    mb88_init(m);
    mb88_reset(m);
}

static void pp_macchina_reset(void)
{
    memset(ps->z80ram, 0, sizeof ps->z80ram);
    memset(ps->sh, 0, sizeof ps->sh);
    memset(ps->wsgreg, 0, sizeof ps->wsgreg);
    for (int i = 0; i < 8; i++) { ps->voce[i].freq = ps->voce[i].counter = 0; memset(ps->voce[i].vol, 0, 4); ps->voce[i].wf = 0; }

    z80_bus_set(&PP_BUS);
    ResetZ80(&ps->z80);
    ps->z80.IAutoReset = 0;           // IRQ di LIVELLO ([[feedback_irq_di_livello_non_si_scarta]])
    ps->z80.IRequest = INT_NONE;
    ps->z80_resto = 0; ps->z80_irq = false; ps->z80_nmi = false;

    for (int n = 0; n < 2; n++) {
        z8002_device &c = ps->sub[n];
        c.bus_ctx = (void *)(intptr_t)n;
        c.bus_rd16 = pp_sub_rd;
        c.bus_wr16 = pp_sub_wr;
        c.rom = ps->sub_rom[n];
        c.rom_end = 0x4000;
        c.init(ps->z8k_exec, ps->z8k_zsp);
        c.reset();
    }
    pp_mcu_prepara(&ps->m51, ps->mcu + 0x000, m51_k, m51_o, nullptr, m51_r, nullptr, nullptr);
    pp_mcu_prepara(&ps->m52, ps->mcu + 0x400, m52_k, m52_o, m52_p, m52_r, m52_w, m52_si);
    pp_mcu_prepara(&ps->m53, ps->mcu + 0x800, m53_k, m53_o, nullptr, m53_r, nullptr, nullptr);
    pp_mcu_prepara(&ps->m54, ps->mcu + 0xc00, m54_k, m54_o, nullptr, m54_r, m54_w, nullptr);
    // ⚡ le due ATTESE misurate nel banco (istogramma dei PC, partita di 40 s):
    //   51xx  90%: 182 ttla / 183 c / 184 jpl / 186 jmp 182  (5 cicli)
    //          aspetta che il timer (TC = vblank) cambi rispetto a una cella;
    //   52xx  72%: 066 tsti / 067 jmp 066                     (2 cicli)
    //          aspetta la linea IRQ (chip select del 06xx).
    // Tutt'e due le condizioni cambiano solo FRA una fetta e l'altra: si saltano
    // i giri interi (mb88_core.h). Impronta di quadri e WAV IDENTICA nel banco.
    ps->m51.idle_pc = 0x182; ps->m51.idle_back = 0x186; ps->m51.idle_period = 5;
    ps->m52.idle_pc = 0x066; ps->m52.idle_back = 0x067; ps->m52.idle_period = 2;

    // LS259 azzerato all'accensione: Z8002 e custom in reset, suono spento
    ps->latch = 0;
    ps->sub_reset[0] = ps->sub_reset[1] = true;
    ps->mcu_reset = true; pp_reset_mcu(true);
    ps->snd_enable = false; ps->adc_input = 0; ps->auto_start_mask = 1; ps->chacl = 0;
    ps->sub_irq_mask = 0;
    pp_eng_lsb(0); pp_eng_msb(0);
    ps->c06_ctrl = 0; ps->c06_on = false; ps->c06_state = false; ps->c06_stretch = false;
    ps->p51_portO = ps->p51_rw = 0; ps->p52_cmd = 0; ps->p52_addr = 0; ps->p53_portO = 0; ps->p54_cmd = 0;
    ps->adc_busy = false; ps->adc_intr = false; ps->adc_result = 0;
    ps->wdog = 0;
    ps->t_sub[0] = ps->t_sub[1] = ps->t_ora;
    for (int i = 0; i < 4; i++) ps->t_mcu[i] = ps->t_ora;
    if (ps->t_camp < ps->t_ora) ps->t_camp = ps->t_ora;
    mb88_set_input(&ps->m51, MB88_TC_LINE, 1);
}

static void pp_accensione(void)
{
    memset(ps->nvram, 0xFF, sizeof ps->nvram);      // nvram_device::DEFAULT_ALL_1
    pp_tavolozza();
    pp_audio_setup();
    ps->t_ora = 0; ps->t_camp = PP_CYC_CAMP;
    pp_macchina_reset();
}
// ================================================================= FINE MOTORE

// ---------------------------------------------------------------- guscio: stato del cabinato
// Overlay delle prestazioni (trascritto da CABAL): 0 = spento, costo zero.
#ifndef PP_PROF
#define PP_PROF 0
#endif
#define PF_N 8

struct PpGuscio {
    uint16_t *gamebuf;
    size_t    fb_sz, gb_sz;
    int16_t  *aud_out;
    bool      audio_ok;
    bool      fb_interno;
#if PP_HAS_PPA
    ppa_client_handle_t ppa;
    bool      ppa_ok;
    // ⚡⚡ PPA NON BLOCCANTE, come CABAL/TOKI/SHINOBI (misurato sul cabinato):
    // finche' il PPA non ha finito, `fb` NON si tocca (lo sta leggendo).
    SemaphoreHandle_t ppa_fatto;
    volatile bool     ppa_in_corso;
    bool      ppa_async;
#endif
    bool      ppa_direct;
    void     *panel_fb;
    volatile uint32_t aud_blocchi;
    // overlay (vive qui anche se spento: nessun globale in piu')
    uint32_t  lib_kb;
    uint32_t  pf_emu, pf_ren, pf_sca, pf_picco, pf_quadri, pf_aud0;
    int64_t   pf_t0;
    char      pf_riga[PF_N][12];
    uint16_t  pf_col[PF_N];
    bool      pf_da_disegnare;
};
// vive dentro lo stato del gioco: nessun globale in piu'
#define pg ((PpGuscio *)ps->guscio)

#if PP_HAS_PPA
// gira in contesto di INTERRUZIONE: solo la Give, niente altro.
static bool IRAM_ATTR pp_ppa_done(ppa_client_handle_t c, ppa_event_data_t *d, void *ud)
{
    (void)c; (void)d;
    BaseType_t sveglia = pdFALSE;
    xSemaphoreGiveFromISR((SemaphoreHandle_t)ud, &sveglia);
    return sveglia == pdTRUE;
}

// Aspetta il PPA avviato alla fine del quadro precedente. Da chiamare PRIMA di
// riscrivere `fb` o il pannello. ⚠️ Timeout di sicurezza: al massimo si perde un quadro.
static void pp_ppa_attendi(void)
{
    if (!pg->ppa_in_corso) return;
    xSemaphoreTake(pg->ppa_fatto, pdMS_TO_TICKS(100));
    pg->ppa_in_corso = false;
}
#else
static inline void pp_ppa_attendi(void) {}
#endif

// ---------------------------------------------------------------- scala/blit
static void pp_scale(void)
{
#if PP_HAS_PPA
    if (pg->ppa_ok) {
        esp_cache_msync(ps->fb, pg->fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};      // ⚠️ SEMPRE azzerata
        op.in.buffer          = ps->fb;
        op.in.pic_w           = PP_W;  op.in.pic_h   = PP_H;
        op.in.block_w         = PP_W;  op.in.block_h = PP_H;
        op.in.block_offset_x  = 0;     op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (pg->panel_fb != nullptr);
        op.out.buffer         = direct ? pg->panel_fb : pg->gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : pg->gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? PP_OX : 0;
        op.out.block_offset_y = direct ? PP_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = PPA_SRM_ROTATION_ANGLE_0;   // ROT0, pannello dritto
        op.scale_x            = (float)GW / (float)PP_W;    // 49/16
        op.scale_y            = (float)GH / (float)PP_H;    // 42/16
        op.mode               = pg->ppa_async ? PPA_TRANS_MODE_NON_BLOCKING
                                              : PPA_TRANS_MODE_BLOCKING;
        op.user_data          = pg->ppa_fatto;
        if (ppa_do_scale_rotate_mirror(pg->ppa, &op) == ESP_OK) {
            pg->ppa_direct   = direct;
            pg->ppa_in_corso = pg->ppa_async;      // il quadro dopo dovra' aspettarlo
            return;
        }
        pg->ppa_ok = false;
    }
#endif
    pg->ppa_direct = false;
    if (!pg->gamebuf) return;
    const uint32_t xstep = ((uint32_t)PP_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)PP_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = ps->fb + (size_t)(((uint32_t)y * ystep) >> 16) * PP_W;
        uint16_t *dst = pg->gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void pp_flush(void)
{
    if (pg->ppa_direct) return;
    esp_cache_msync(pg->gamebuf, pg->gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(PP_OX, PP_OY, PP_OX + GW, PP_OY + GH, pg->gamebuf);
}

// ---------------------------------------------------------------- audio: il task
// Il suono lo PRODUCE il motore (pp_campione, 528 campioni per quadro, al tempo
// emulato); qui si svuota l'anello al ritmo dell'I2S. Se l'anello e' vuoto si
// manda silenzio, e la write bloccante tiene comunque il passo.
static void pp_audio_task(void *arg)
{
    (void)arg;
    uint32_t respiro = 0;
    for (;;) {
        for (int i = 0; i < AUD_CHUNK; i++) {
            if (ps->r_coda != ps->r_testa) {
                __sync_synchronize();
                const uint32_t c = ps->r_coda % PP_RING;
                pg->aud_out[i * 2]     = ps->ring[c * 2];
                pg->aud_out[i * 2 + 1] = ps->ring[c * 2 + 1];
                ps->r_coda = ps->r_coda + 1;
            } else {
                pg->aud_out[i * 2] = pg->aud_out[i * 2 + 1] = 0;
            }
        }
        audio_pce_write(pg->aud_out, AUD_CHUNK);
        pg->aud_blocchi++;
        if ((++respiro & 31) == 0) vTaskDelay(1);   // [[feedback_task_audio_indietro_watchdog]]
    }
}

// ---------------------------------------------------------------- overlay prestazioni
// Trascritto da CABAL (le sette righe, il conto che deve chiudere, niente %f,
// righe da 7 caratteri, banda NERA di sinistra: PP_OX = 120). In piu' «ANE» =
// campioni audio nell'anello (deve restare fra 0 e 4096, mai fisso a 0).
static void pp_text_direct(int x, int y, const char *s, uint16_t fg, int SCALA);
#define PF_SC  2
#define PF_X   4
#define PF_Y   40
#define PF_DY  26

static void pp_perf_tick(uint32_t us_emu, uint32_t us_ren, uint32_t us_sca, int passi)
{
#if PP_PROF
    const uint32_t us_tot = us_emu + us_ren + us_sca;
    pg->pf_emu += us_emu; pg->pf_ren += us_ren; pg->pf_sca += us_sca;
    if (us_tot > pg->pf_picco) pg->pf_picco = us_tot;
    pg->pf_quadri += (uint32_t)passi;
    const int64_t ora = esp_timer_get_time();
    if (pg->pf_t0 == 0) { pg->pf_t0 = ora; pg->pf_aud0 = pg->aud_blocchi; return; }
    const int64_t dt = ora - pg->pf_t0;
    if (dt < 1000000) return;
    const uint32_t n     = pg->pf_quadri ? pg->pf_quadri : 1;
    const uint32_t fps10 = (uint32_t)((uint64_t)pg->pf_quadri * 10000000ULL / (uint64_t)dt);
    const uint32_t med   = (pg->pf_emu + pg->pf_ren + pg->pf_sca) / n;
    uint32_t car = (uint32_t)((uint64_t)med * 100ULL / (uint64_t)FRAME_US);
    uint32_t aud = (uint32_t)((uint64_t)(pg->aud_blocchi - pg->pf_aud0) * 1000000ULL / (uint64_t)dt);
    uint32_t e10 = pg->pf_emu / n / 100, r10 = pg->pf_ren / n / 100;
    uint32_t s10 = pg->pf_sca / n / 100, p10 = pg->pf_picco / 100;
    uint32_t ane = ps->r_testa - ps->r_coda;
    if (car > 999) car = 999;
    if (aud > 9999) aud = 9999;
    if (ane > 9999) ane = 9999;
    if (e10 > 999) e10 = 999;  if (r10 > 999) r10 = 999;
    if (s10 > 999) s10 = 999;  if (p10 > 999) p10 = 999;
    pg->pf_emu = pg->pf_ren = pg->pf_sca = 0; pg->pf_picco = 0; pg->pf_quadri = 0;
    pg->pf_t0 = ora; pg->pf_aud0 = pg->aud_blocchi;
    const uint16_t c = (car >= 100) ? 0xF800 : (car >= 85 ? 0xFFE0 : 0x07E0);
    char r[PF_N][12];
    snprintf(r[0], 12, "FPS%2lu.%lu", (unsigned long)(fps10 / 10), (unsigned long)(fps10 % 10));
    snprintf(r[1], 12, "CAR%3lu%%",   (unsigned long)car);
    snprintf(r[2], 12, "PIC%2lu.%lu", (unsigned long)(p10 / 10), (unsigned long)(p10 % 10));
    snprintf(r[3], 12, "EMU%2lu.%lu", (unsigned long)(e10 / 10), (unsigned long)(e10 % 10));
    snprintf(r[4], 12, "REN%2lu.%lu", (unsigned long)(r10 / 10), (unsigned long)(r10 % 10));
    snprintf(r[5], 12, "SCA%2lu.%lu", (unsigned long)(s10 / 10), (unsigned long)(s10 % 10));
    snprintf(r[6], 12, "AUD%4lu",     (unsigned long)aud);
    snprintf(r[7], 12, "ANE%4lu",     (unsigned long)ane);
    const uint16_t col[PF_N] = { c, c, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0x07FF, 0x07FF };
    for (int i = 0; i < PF_N; i++) {
        if (!strcmp(r[i], pg->pf_riga[i]) && pg->pf_col[i] == col[i]) continue;
        strncpy(pg->pf_riga[i], r[i], sizeof pg->pf_riga[i] - 1);
        pg->pf_col[i] = col[i];
        pg->pf_da_disegnare = true;
    }
#else
    (void)us_emu; (void)us_ren; (void)us_sca; (void)passi;
#endif
}

static void pp_perf_disegna(void)
{
#if PP_PROF
    if (!pg->pf_da_disegnare) return;
    pg->pf_da_disegnare = false;
    for (int i = 0; i < PF_N; i++)
        if (pg->pf_riga[i][0])
            pp_text_direct(PF_X, PF_Y + i * PF_DY, pg->pf_riga[i], pg->pf_col[i], PF_SC);
#endif
}

// ---------------------------------------------------------------- caricamento
struct PpFile { const char *p; size_t n; uint8_t **dst; bool calda; };

static bool pp_carica(const PpFile *f, int n, char *err, size_t errlen)
{
    for (int i = 0; i < n; i++) {
        void *d = heap_caps_malloc(f[i].n, f[i].calda ? MALLOC_CAP_INTERNAL : MALLOC_CAP_SPIRAM);
        if (!d) d = heap_caps_malloc(f[i].n, MALLOC_CAP_SPIRAM);
        if (!d) { snprintf(err, errlen, TR("MEMORIA ESAURITA (%s)", "OUT OF MEMORY (%s)"), f[i].p); return false; }
        if (sd_read_exact(f[i].p, d, f[i].n) != f[i].n) {
            snprintf(err, errlen, TR("MANCA/ERRATO %s", "MISSING/BAD %s"), f[i].p);
            return false;
        }
        *f[i].dst = (uint8_t *)d;
    }
    return true;
}

// ---------------------------------------------------------------- messaggi
static void pp_text_direct(int x, int y, const char *s, uint16_t fg, int SCALA);

static void pp_fatal(const char *msg)
{
    lcd.clear_fb_black();
    for (int k = 0; k < 3; k++) {
        pp_text_direct(40, 240, "POLE POSITION", 0xFFE0, 5);
        pp_text_direct(40, 320, msg, 0xF800, 3);
        pp_text_direct(40, 380, TR("START torna al menu", "START back to menu"), 0x8C51, 2);
    }
    uint8_t prev = bt_get_buttons();
    for (;;) {
        const uint8_t b = bt_get_buttons();
        const uint8_t e = (uint8_t)(b & ~prev);
        prev = b;
        if (e & (B_FIRE | B_START)) break;
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    esp_restart();
}

// ==================================================================== task
// ⭐ IL CONTO DELLA RAM INTERNA, scritto PRIMA di flashare
// ([[feedback_audio_muto_e_ram_interna]]): l'heap interno vero e' ~305 KB.
//     stack di questo task            16.384
//     stack del task audio             4.096
//     PpStato (RAM emulate, LUT)      ~38.000
//     anello audio (4096 x 2 x 2)     16.384
//     aud_out                            256
//     ROM calde: main+sub1+sub2       45.056
//     chars + tiles + road + scale    57.344
//     fb (256x224x2)                 114.688   <- con ripiego in PSRAM
//     ------------------------------------------
//                                    ~292.000 byte su ~305.000: per questo
//     sprite, suoni, PROM e tabella dello Z8002 vanno in PSRAM d'ufficio.
static void pp_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };

    if (!pp_stato_nuovo()) esp_restart();
    ps->guscio = heap_caps_calloc(1, sizeof(PpGuscio), MALLOC_CAP_INTERNAL);
    if (!ps->guscio) esp_restart();
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    pg->fb_sz = ALIGN_UP((size_t)PP_W * PP_H * 2, 128);
    pg->gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();
    // scritta di sistema: centrata sul PANNELLO, scala 6, come in tutti i giochi
    pp_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                   TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    if (!sd_mount_ready()) pp_fatal(TR("SD NON MONTATA", "SD NOT MOUNTED"));

    // ⛔⛔⛔ L'audio PRIMA del framebuffer ([[feedback_audio_muto_e_ram_interna]]).
    audio_pce_begin();
    pg->aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!pg->aud_out) pg->aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_SPIRAM);
    ps->ring = (int16_t *)heap_caps_calloc(PP_RING * 2, 2, MALLOC_CAP_INTERNAL);
    if (!ps->ring) ps->ring = (int16_t *)heap_caps_calloc(PP_RING * 2, 2, MALLOC_CAP_SPIRAM);
    pg->audio_ok = (pg->aud_out != nullptr && ps->ring != nullptr);

    // le ROM: le CALDE (lette a ogni istruzione o a ogni pixel) in RAM interna
    const PpFile CALDE[] = {
        { "/sdcard/polepos/main.bin",  0x3000, &ps->main_rom,   true },
        { "/sdcard/polepos/sub1.bin",  0x4000, &ps->sub_rom[0], true },
        { "/sdcard/polepos/sub2.bin",  0x4000, &ps->sub_rom[1], true },
        { "/sdcard/polepos/mcu.bin",   0x1000, &ps->mcu,        true },
        { "/sdcard/polepos/wave.bin",  0x0100, &ps->wave,       true },
        { "/sdcard/polepos/proms.bin", 0x1040, &ps->proms,      false },
        { "/sdcard/polepos/engine.bin",0x4000, &ps->engine,     false },
        { "/sdcard/polepos/voice.bin", 0x8000, &ps->voice,      false },
    };
    if (!pp_carica(CALDE, sizeof CALDE / sizeof CALDE[0], err, sizeof err)) pp_fatal(err);

#if PP_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    pc.max_pending_trans_num = 1;       // una trasferta in volo per volta
    pg->ppa_ok = (ppa_register_client(&pc, &pg->ppa) == ESP_OK);
    // ⚠️ L'asincrono si accende SOLO se semaforo e callback ci sono davvero.
    if (pg->ppa_ok) {
        pg->ppa_fatto = xSemaphoreCreateBinary();
        if (pg->ppa_fatto) {
            ppa_event_callbacks_t cbs = {};
            cbs.on_trans_done = pp_ppa_done;
            pg->ppa_async = (ppa_client_register_event_callbacks(pg->ppa, &cbs) == ESP_OK);
        }
    }
    pg->panel_fb = lcd.get_frame_buffer();
#endif

    bt_input_begin();

    // La macchina si accende PRIMA del task audio, e il task si crea PRIMA del
    // framebuffer: lo stack non ha ripiego in PSRAM ([[feedback_stack_task_prenotato_per_primo]]).
    pp_accensione();
    if (pg->audio_ok) {
        // ⚠️ La create si CONTROLLA.
        if (xTaskCreatePinnedToCore(pp_audio_task, "pp_audio", 4096,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            pg->audio_ok = false;
    }

    ps->fb = (uint16_t *)heap_caps_aligned_alloc(128, pg->fb_sz, MALLOC_CAP_INTERNAL);
    pg->fb_interno = (ps->fb != nullptr);
    if (!ps->fb) ps->fb = (uint16_t *)heap_caps_aligned_alloc(128, pg->fb_sz, MALLOC_CAP_SPIRAM);
    pg->gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, pg->gb_sz, MALLOC_CAP_SPIRAM);
    if (!ps->fb || !pg->gamebuf) pp_fatal(TR("MEMORIA VIDEO ESAURITA", "OUT OF VIDEO MEMORY"));
    memset(ps->fb, 0, pg->fb_sz); memset(pg->gamebuf, 0, pg->gb_sz);

    // la grafica DOPO il framebuffer: tile e strada in interna se resta, sprite in PSRAM
    const PpFile GFX[] = {
        { "/sdcard/polepos/chars.bin",  0x4000,  &ps->chars,  true  },
        { "/sdcard/polepos/tiles.bin",  0x4000,  &ps->tiles,  true  },
        { "/sdcard/polepos/road.bin",   0x5000,  &ps->road,   true  },
        { "/sdcard/polepos/scale.bin",  0x1000,  &ps->scale,  true  },
        { "/sdcard/polepos/spr.bin",    0x8000,  &ps->spr,    false },
        { "/sdcard/polepos/bigspr.bin", 0x20000, &ps->bigspr, false },
    };
    if (!pp_carica(GFX, sizeof GFX / sizeof GFX[0], err, sizeof err)) pp_fatal(err);
    if (!ps->z8k_ok) pp_fatal(TR("MEMORIA ESAURITA (Z8002)", "OUT OF MEMORY (Z8002)"));

    lcd.clear_fb_black();
    // ⭐ Se l'audio non e' partito, lo si DICE invece di restare muti.
    if (!pg->audio_ok) {
        char m[64];
        snprintf(m, sizeof m, "AUDIO KO INT %uK MAX %uK",
                 (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                 (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
        pp_text_direct(40, 40, m, 0xF800, 3);
        vTaskDelay(pdMS_TO_TICKS(3000));
        lcd.clear_fb_black();
    }

    uint32_t fcount = 0;
    int64_t start_held_since = 0;
    // ⭐⭐ L'ACCUMULATORE: emulazione a tempo VERO ([[feedback_multi_step_emulation]]).
    int64_t emul_acc = 0;
    int64_t t_prec = esp_timer_get_time();

    for (;;) {
        const int64_t t0 = esp_timer_get_time();
        int64_t dt = t0 - t_prec;
        t_prec = t0;
        if (dt > 500000) dt = FRAME_US;
        emul_acc += dt;
        int passi = (int)(emul_acc / FRAME_US);
        emul_acc -= (int64_t)passi * FRAME_US;
        if (passi < 1) passi = 1;
        if (passi > 4) passi = 4;
        const int64_t p_a = esp_timer_get_time();
        for (int p = 0; p < passi; p++) pp_run_frame();   // non tocca `fb`
        const int64_t p_b = esp_timer_get_time();
        // ⚡⚡ QUI si aspetta il PPA avviato alla fine del quadro precedente:
        // da adesso si riscrive `fb`, che e' quello che stava leggendo.
        pp_ppa_attendi();
        pp_perf_disegna();                                // ora il pannello e' libero
        const int64_t p_c = esp_timer_get_time();
        pp_render();
        const int64_t p_d = esp_timer_get_time();
        pp_scale();             // ⚡ avvia il PPA e torna subito
        pp_flush();             // no-op quando il PPA scrive sul pannello
        const int64_t p_e = esp_timer_get_time();
        pp_perf_tick((uint32_t)(p_b - p_a), (uint32_t)(p_d - p_c),
                     (uint32_t)((p_e - p_d) + (p_c - p_b)), passi);
        (void)p_a; (void)p_b; (void)p_c; (void)p_d; (void)p_e;

        fcount++;

        if (bt_get_buttons() & B_START) {
            if (!start_held_since) start_held_since = esp_timer_get_time();
            else if (esp_timer_get_time() - start_held_since >= 3000000) break;
        } else start_held_since = 0;

        const int64_t due = t0 + FRAME_US;
        int64_t left = due - esp_timer_get_time();
        if (left > 2000) vTaskDelay(pdMS_TO_TICKS((left - 1000) / 1000));
        while (esp_timer_get_time() < due) { }
        if ((fcount & 63) == 0) vTaskDelay(1);
    }

    lcd.clear_fb_black();
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

void polepos_start(void)
{
    xTaskCreatePinnedToCore(pp_task, "polepos", 16384, nullptr, 5, nullptr, 1);
}

// ---------------------------------------------------------------- testo
static void pp_text_direct(int x, int y, const char *s, uint16_t fg, int SCALA)
{
    if (SCALA < 1) SCALA = 1;
    int n = (int)strlen(s);
    if (n > 40) n = 40;
    const int W = n * 8 * SCALA, H = 8 * SCALA;
    if (W <= 0 || W > LCD_H_RES) return;
    if (x < 0) x = 0;

    uint16_t *buf = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_INTERNAL);
    if (!buf) buf = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_SPIRAM);
    if (!buf) return;
    memset(buf, 0, (size_t)W * H * 2);

    for (int ci = 0; ci < n; ci++) {
        char c = s[ci];
        if (c < 0x20 || c > 0x7E) c = 0x20;
        const uint8_t *g = FONT8X8[c - 0x20];
        for (int row = 0; row < 8; row++) {
            const uint8_t bits = g[row];
            for (int col = 0; col < 8; col++) {
                if (!(bits & (1 << col))) continue;
                const int px0 = (ci * 8 + col) * SCALA, py0 = row * SCALA;
                for (int dy = 0; dy < SCALA; dy++)
                    for (int dx = 0; dx < SCALA; dx++)
                        buf[(py0 + dy) * W + (px0 + dx)] = fg;
            }
        }
    }
    lcd.lcd_draw_bitmap(x, y, x + W, y + H, buf);
    heap_caps_free(buf);
}

// ============================================================================
// dkong3.cpp — DONKEY KONG 3 (Nintendo, 1983) sul CABINATONE (ESP32-P4).
//
// Trascrizione del porting che GIRA su SPINNERINO PLUS
// (`machines\dkong3\dkong3.cpp`), sul guscio video di `dkong.cpp` di questa
// console: buffer galagino 224x288 a 36 righe di tile, finestra visibile
// 224x256 dalla riga 16, scale PPA 42/16 e 49/16, rotazione 270.
//
// ⛔⛔⛔ MA NON E' IL TERZO CASO DELLO STESSO HARDWARE. Del padre resta solo lo
// schema del video. Qui:
//   · il suono lo fanno **DUE RP2A03** (6502 + APU del NES), non un 8048 —
//     core `cpus/m6502/m6502.c`, gia' compilato per SUPER XEVIOUS;
//   · la tavolozza dei TILE passa da una **PROM di codici colore**
//     (`dkc1-v.2n`) che dkong e dkongjr non hanno;
//   · la ROM del Z80 e' un'immagine da **64 KB** con un buco: le quattro ROM
//     stanno a 0x0000, 0x2000, 0x4000 e **0x8000**;
//   · i registri di controllo sono a **$7E80-$7E87**, non a $7D80;
//   · `gfx_bank` e' **invertito** (`(~v) & 1`);
//   · la DMA copia **512 byte** (dkong 384, Jr 1024) da `general_ram+0x900`;
//   · gli sprite sono **256** con 64 tavolozze, non 128 con 16.
// ([[feedback_costante_del_primo_caso]]: la parentela nel nome non e' una
// parentela nell'hardware.)
//
// ⭐⭐ I DATI VENGONO DALLA ZIP, e cinque regioni su sette sono PROVATE
// identiche agli header del porting che gira (`romconv_dkong3.py`): la ROM del
// Z80, le due ROM sonore, la PROM dei codici colore e i 512 tile decodificati.
// Sprite e tavolozze restano dagli header perche' il loro layout non e' stato
// ricavato — dichiarato nel converter, non nascosto.
//
// ⛔⛔⛔ E IL RITMO AUDIO ERA SBAGLIATO NEL SORGENTE. Il porting SPINNERINO
// genera **400 campioni per quadro = 24 kHz** mentre l'I2S ne consuma 32.000 al
// secondo: manca un quarto dell'audio. Non e' una scoperta di oggi — e' scritta
// in questo stesso progetto, nel commento di `supxevs_render_buffer`:
//     «Il motore produce 536 campioni per quadro = 32 kHz [...]
//      Erano 400 (24 kHz), COPIATI DA DKONG3: mancava un quarto dell'audio»
// Li' e' stato corretto (gracchio a 60 Hz e tutto un terzo piu' acuto, +5
// semitoni); in `dkong3.cpp` il 400 e' rimasto, e la memoria del progetto lo
// segnava come «da verificare separatamente». Qui si nasce col numero giusto.
// ============================================================================
#include <Arduino.h>
#include "lingua.h"   // TR(): scritta di caricamento in italiano / inglese
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_cache.h"
#if __has_include("driver/ppa.h")
  #include "driver/ppa.h"
  #define DK3_HAS_PPA 1
#else
  #define DK3_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "audio_pce.h"
#include "sd_rom.h"
#include "dkong3.h"

extern "C" {
#include "cpus/z80/Z80.h"
}
#include "cpus/m6502/m6502.h"
#include "z80_bus.h"

#include "machines/dkong3/tileaddr_dk3.h"     // tileaddr[36][28]

extern jd9165_lcd lcd;

#define B_LEFT  0x01
#define B_RIGHT 0x02
#define B_UP    0x04
#define B_DOWN  0x08
#define B_FIRE  0x10
#define B_START 0x20
#define B_COIN  0x40
#define B_EXTRA 0x80

// ---------------------------------------------------------------- geometria
// Identica a DONKEY KONG e a FROGGER: schema galagino a 36 righe di tile, di
// cui le 32 centrali sono il quadro (256 px dalla riga 16). Al PPA si da' una
// FINESTRA, non tutto il buffer. Scale 42/16 e 49/16 -> 588x784, 3:4 esatto.
#define DK3_W    224
#define DK3_H    288
#define DK3_ROWS 36
#define DK3_COLS 28
#define DK3_VIS_Y0 16
#define DK3_VIS_H  256

#define DK3_PANNELLO_GIRATO 1
#if DK3_PANNELLO_GIRATO
  #define DK3_ROT_PPA PPA_SRM_ROTATION_ANGLE_270
  #define GW    784
  #define GH    588
#else
  #define DK3_ROT_PPA PPA_SRM_ROTATION_ANGLE_0
  #define GW    448
  #define GH    512
#endif
#define DK3_OX ((LCD_H_RES - GW) / 2)
#define DK3_OY ((LCD_V_RES - GH) / 2)

#define FRAME_US 16667                  // 60 Hz

// ⚠️ Dal sorgente: 1666 giri x 4 passi del Z80. Non si tocca.
#define DK3_INST_PER_FRAME 1666

// RAM del Z80 in un blocco solo, con gli offset del sorgente:
//   +0x0000  $6000  RAM di lavoro (4 KB; a +0x0900 la sorgente della DMA)
//   +0x1000  $7000  sprite RAM (1 KB, destinazione della DMA)
//   +0x1400  $7400  videoram (1 KB)
#define DK3_MEM_SIZE 0x1800
#define DK3_DSW1 0x00
#define DK3_DSW2 0x00

// ---------------------------------------------------------------- audio
// ⭐⭐⭐ I DUE NUMERI CHE IL SORGENTE AVEVA SBAGLIATI (vedi l'intestazione):
//   · `DK3_SAMPLES_PER_FRAME` 400 -> **536**. E' lo stesso valore che SUPER
//     XEVIOUS usa su questa console per lo stesso APU: a 60 quadri fa i 32.000
//     campioni/s che l'I2S consuma. Con 400 ne mancherebbe un quarto.
//   · `DK3_CPU_TICKS` 75 -> **56**. Non e' una conseguenza automatica: e' il
//     numero di cicli del RP2A03 (1.789.773 Hz) che stanno in UN campione
//     d'uscita. A 24 kHz erano 1789773/24000 = 74,6 -> 75; a 32 kHz sono
//     1789773/32000 = 55,9 -> **56**. Cambiare il primo e non il secondo
//     avrebbe rimesso l'audio in tempo ma con TUTTE le note trasposte
//     ([[feedback_adattare_il_ritmo_non_le_costanti]]: le costanti che
//     dipendono dal ritmo si cercano TUTTE, non solo quella che si ricorda).
#define AUD_RATE    PCE_SAMPLERATE      // 32000
#define AUD_CHUNK   64
#define DK3_SAMPLES_PER_FRAME 536
#define DK3_CPU_TICKS         56
#define DK3_OS                4         // sovracampionamento anti-alias
#define DK3_RING              1024      // campioni nel ring (potenza di 2)

// ---------------------------------------------------------------- i dati (SD)
static uint8_t  *rom1 = nullptr;        // [65536] immagine del Z80
static uint8_t  *snd_rom[2] = { nullptr, nullptr };   // [8192] x2, RP2A03
static uint16_t *tiles = nullptr;       // [512][8]
static uint32_t *sprites = nullptr;     // [4][256][16]
static uint16_t *cmap = nullptr;        // [64][4]  RGB565 NATIVI
static uint8_t  *ccodes = nullptr;      // [256]    PROM dei codici colore

// ---------------------------------------------------------------- stato
static uint8_t  *memory = nullptr;
static uint8_t  *general_ram = nullptr, *sprite_ram = nullptr, *video_ram = nullptr;
static uint16_t *fb = nullptr, *gamebuf = nullptr;
static size_t    fb_sz = 0, gb_sz = 0;
static void     *panel_fb = nullptr;
static ppa_client_handle_t ppa = nullptr;
static bool ppa_ok = false;
static bool ppa_direct = false;

static Z80      cpu;
static uint8_t  irq_enable = 0;
static uint8_t  palette_bank = 0, gfx_bank = 0, flip_screen = 0;
static uint8_t  sound_latch[3] = { 0, 0, 0 };
static uint8_t  coin_latch = 0;
static bool     coin_prev = false;

struct Sprite { short x, y; uint16_t code; uint8_t color, flags; };
static Sprite sprite[96];
static int    active_sprites = 0;
static uint16_t *rt = nullptr;

// --- APU NES ----------------------------------------------------------------
struct dk3_apu_t {
    uint8_t  p_ctrl[2];  uint16_t p_timer[2]; bool p_en[2]; int p_cnt[2];
    uint8_t  p_seq[2];   uint8_t p_env_vol[2]; uint8_t p_env_cnt[2]; bool p_env_rst[2];
    uint8_t  p_len[2];   uint8_t p_sweep[2]; uint8_t p_sweep_cnt[2]; bool p_sweep_rst[2];
    uint16_t t_timer;    bool t_en; int t_cnt; uint8_t t_seq;
    uint8_t  t_lin_ctrl; uint8_t t_lin; bool t_lin_reload; uint8_t t_len;
    uint8_t  n_ctrl;     uint8_t n_period_idx; bool n_mode; bool n_en; int n_cnt;
    uint16_t n_lfsr;     uint8_t n_env_vol; uint8_t n_env_cnt; bool n_env_rst; uint8_t n_len;
};
static dk3_apu_t apu[2];
static m6502_t   snd_cpu[2];
static uint8_t  *snd_ram[2] = { nullptr, nullptr };   // 2 KB ciascuna
// ⭐ Lo spazio $4xxx del RP2A03 e' condiviso con la RAM (decoding su A15),
// quindi i registri dell'APU sono RILEGGIBILI: il driver fa read-modify-write
// su $4002/$4006/$400A per gli slide di intonazione (morte, bonus, fine
// livello). Senza questa copia gli slide partirebbero da zero, cioe' distorti.
// (MAME bug 08520.)
static uint8_t   apu_shadow[2][0x14];
static short    *ring = nullptr;
static uint16_t  ring_r = 0, ring_w = 0;

static const uint8_t DK3_LENGTH_TABLE[32] = {
    10,254,20,2,40,4,80,6,160,8,60,10,14,12,26,14,
    12,16,24,18,48,20,96,22,192,24,72,26,16,28,32,30
};
static const uint8_t DK3_DUTY[4][8] = {
    {0,1,0,0,0,0,0,0},{0,1,1,0,0,0,0,0},{0,1,1,1,1,0,0,0},{1,0,0,1,1,1,1,1}
};
static const uint8_t DK3_TRI_SEQ[32] = {
    15,14,13,12,11,10,9,8,7,6,5,4,3,2,1,0, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
};
static const uint16_t DK3_NOISE_PERIOD[16] = {
    4,8,16,32,64,96,128,160,202,254,380,508,762,1016,2034,4068
};

// Mixer NON LINEARE del NES (nesdev): due tabelle. La somma lineare
// distorcerebbe. Scala 2048, come nel sorgente.
#define DK3_LUT_SCALE 2048
static int  dk3_pulse_lut[31];
static int  dk3_tnd_lut[203];
static void dk3_init_lut(void)
{
    dk3_pulse_lut[0] = 0;
    for (int n = 1; n < 31; n++)
        dk3_pulse_lut[n] = (int)(95.52 / (8128.0 / n + 100.0) * DK3_LUT_SCALE + 0.5);
    dk3_tnd_lut[0] = 0;
    for (int n = 1; n < 203; n++)
        dk3_tnd_lut[n] = (int)(163.67 / (24329.0 / n + 100.0) * DK3_LUT_SCALE + 0.5);
}

static int dk3_apu_sample(dk3_apu_t *a, int ticks)
{
    int p_out[2] = { 0, 0 };
    for (int ch = 0; ch < 2; ch++) {
        uint16_t cur_per = (uint16_t)(a->p_timer[ch] & 0x7FF);
        int period = (int)(cur_per + 1) * 2;
        if (period >= 4) {
            a->p_cnt[ch] -= ticks;
            while (a->p_cnt[ch] <= 0) { a->p_cnt[ch] += period; a->p_seq[ch] = (uint8_t)((a->p_seq[ch] + 1) & 7); }
        }
        if (a->p_en[ch] && a->p_len[ch] && cur_per >= 8) {
            bool muted = false;
            uint8_t sw_shift = (uint8_t)(a->p_sweep[ch] & 7);
            if (sw_shift && !((a->p_sweep[ch] >> 3) & 1) &&
                (cur_per + (cur_per >> sw_shift) > 0x7FF)) muted = true;
            if (!muted) {
                uint8_t vol = (a->p_ctrl[ch] & 0x10) ? (uint8_t)(a->p_ctrl[ch] & 0x0F) : a->p_env_vol[ch];
                uint8_t duty = (uint8_t)((a->p_ctrl[ch] >> 6) & 3);
                if (DK3_DUTY[duty][a->p_seq[ch]]) p_out[ch] = vol;
            }
        }
    }
    int tri_out = 0;
    // Il sequencer del triangolo avanza SOLO con lunghezza e contatore lineare
    // attivi; altrimenti resta fermo sul valore corrente (come sul NES vero).
    if (a->t_en && a->t_len && a->t_lin) {
        int period = (int)(a->t_timer & 0x7FF) + 1;
        if (period >= 2) {
            a->t_cnt -= ticks;
            while (a->t_cnt <= 0) { a->t_cnt += period; a->t_seq = (uint8_t)((a->t_seq + 1) & 31); }
        }
        tri_out = DK3_TRI_SEQ[a->t_seq];
    }
    int noise_out = 0;
    {
        int period = DK3_NOISE_PERIOD[a->n_period_idx & 0x0F];
        a->n_cnt -= ticks;
        while (a->n_cnt <= 0) {
            a->n_cnt += period;
            uint16_t bit = (uint16_t)((a->n_lfsr & 1) ^ ((a->n_mode ? (a->n_lfsr >> 6) : (a->n_lfsr >> 1)) & 1));
            a->n_lfsr = (uint16_t)((a->n_lfsr >> 1) | (bit << 14));
        }
        if (a->n_en && a->n_len && !(a->n_lfsr & 1)) {
            uint8_t nvol = (a->n_ctrl & 0x10) ? (uint8_t)(a->n_ctrl & 0x0F) : a->n_env_vol;
            noise_out = nvol;
        }
    }
    return dk3_pulse_lut[p_out[0] + p_out[1]] + dk3_tnd_lut[3 * tri_out + 2 * noise_out];
}

static void dk3_apu_write(dk3_apu_t &a, uint16_t addr, uint8_t val)
{
    switch (addr) {
        case 0x4000: a.p_ctrl[0] = val; break;
        case 0x4001: a.p_sweep[0] = val; a.p_sweep_rst[0] = true; break;
        case 0x4002: a.p_timer[0] = (uint16_t)((a.p_timer[0] & 0x700) | val); break;
        case 0x4003: a.p_timer[0] = (uint16_t)((a.p_timer[0] & 0x0FF) | ((val & 7) << 8));
                     a.p_seq[0] = 0; a.p_cnt[0] = 0; a.p_env_rst[0] = true;
                     if (a.p_en[0]) a.p_len[0] = DK3_LENGTH_TABLE[val >> 3]; break;
        case 0x4004: a.p_ctrl[1] = val; break;
        case 0x4005: a.p_sweep[1] = val; a.p_sweep_rst[1] = true; break;
        case 0x4006: a.p_timer[1] = (uint16_t)((a.p_timer[1] & 0x700) | val); break;
        case 0x4007: a.p_timer[1] = (uint16_t)((a.p_timer[1] & 0x0FF) | ((val & 7) << 8));
                     a.p_seq[1] = 0; a.p_cnt[1] = 0; a.p_env_rst[1] = true;
                     if (a.p_en[1]) a.p_len[1] = DK3_LENGTH_TABLE[val >> 3]; break;
        case 0x4008: a.t_lin_ctrl = val; break;
        case 0x400A: a.t_timer = (uint16_t)((a.t_timer & 0x700) | val); break;
        case 0x400B: a.t_timer = (uint16_t)((a.t_timer & 0x0FF) | ((val & 7) << 8));
                     a.t_cnt = 0; a.t_lin_reload = true;
                     if (a.t_en) a.t_len = DK3_LENGTH_TABLE[val >> 3]; break;
        case 0x400C: a.n_ctrl = val; break;
        case 0x400E: a.n_period_idx = (uint8_t)(val & 0x0F); a.n_mode = (val >> 7) & 1; break;
        case 0x400F: a.n_env_rst = true;
                     if (a.n_en) a.n_len = DK3_LENGTH_TABLE[val >> 3]; break;
        case 0x4015:
            if (!((val >> 0) & 1)) a.p_len[0] = 0;
            if (!((val >> 1) & 1)) a.p_len[1] = 0;
            if (!((val >> 2) & 1)) a.t_len = 0;
            if (!((val >> 3) & 1)) a.n_len = 0;
            a.p_en[0] = (val >> 0) & 1; a.p_en[1] = (val >> 1) & 1;
            a.t_en = (val >> 2) & 1;    a.n_en = (val >> 3) & 1;
            break;
        default: break;
    }
}

static uint8_t dk3_apu_status(dk3_apu_t &a)
{
    return (uint8_t)((a.p_len[0] ? 0x01 : 0) | (a.p_len[1] ? 0x02 : 0) |
                     (a.t_len ? 0x04 : 0) | (a.n_len ? 0x08 : 0));
}

// --- bus dei due RP2A03 -----------------------------------------------------
static uint8_t dk3_snd0_rd(m6502_t *, uint16_t addr)
{
    if (addr >= 0x8000) return snd_rom[0][addr & 0x1FFF];
    if (addr < 0x0800)  return snd_ram[0][addr & 0x07FF];
    if (addr >= 0x4000 && addr <= 0x4013) return apu_shadow[0][addr - 0x4000];
    if (addr == 0x4016) return sound_latch[0];
    if (addr == 0x4017) return sound_latch[1];
    if (addr == 0x4015) return dk3_apu_status(apu[0]);
    return 0;
}
static void dk3_snd0_wr(m6502_t *, uint16_t addr, uint8_t val)
{
    if (addr < 0x0800) { snd_ram[0][addr] = val; return; }
    if (addr >= 0x4000 && addr <= 0x4013) apu_shadow[0][addr - 0x4000] = val;
    dk3_apu_write(apu[0], addr, val);
}
static uint8_t dk3_snd1_rd(m6502_t *, uint16_t addr)
{
    if (addr >= 0x8000) return snd_rom[1][addr & 0x1FFF];
    if (addr < 0x0800)  return snd_ram[1][addr & 0x07FF];
    if (addr >= 0x4000 && addr <= 0x4013) return apu_shadow[1][addr - 0x4000];
    if (addr == 0x4016) return sound_latch[2];
    if (addr == 0x4017) return 0xFF;
    if (addr == 0x4015) return dk3_apu_status(apu[1]);
    return 0;
}
static void dk3_snd1_wr(m6502_t *, uint16_t addr, uint8_t val)
{
    if (addr < 0x0800) { snd_ram[1][addr] = val; return; }
    if (addr >= 0x4000 && addr <= 0x4013) apu_shadow[1][addr - 0x4000] = val;
    dk3_apu_write(apu[1], addr, val);
}

// ============================================================ bus Z80
// ⛔ La ROM sta in DUE tratti: $0000-$5FFF e $8000-$9FFF. In mezzo c'e' la RAM.
static uint8_t dk3_op(uint16_t a) { return rom1[a]; }

static uint8_t dk3_rd(uint16_t a)
{
    if (a < 0x6000)                  return rom1[a];
    if (a >= 0x8000 && a <= 0x9FFF)  return rom1[a];
    if (a >= 0x6000 && a <= 0x6FFF)  return general_ram[a - 0x6000];
    if (a >= 0x7000 && a <= 0x73FF)  return sprite_ram[a - 0x7000];
    if (a >= 0x7400 && a <= 0x77FF)  return video_ram[a - 0x7400];

    if (a >= 0x7C00 && a <= 0x7DFF) {
        const uint8_t k = bt_get_buttons();
        uint8_t r = 0x00;
        switch (a) {
            case 0x7C00:
                if (k & B_RIGHT) r |= 0x01;
                if (k & B_LEFT)  r |= 0x02;
                if (k & B_UP)    r |= 0x04;
                if (k & B_DOWN)  r |= 0x08;
                if (k & B_FIRE)  r |= 0x10;
                if (k & B_START) r |= 0x20;   // ⚠️ START qui sta coi comandi
                return r;
            case 0x7C80: {
                // ⭐ Il gettone e' un IMPULSO che dura ~20 quadri: il gioco lo
                // campiona a suo comodo e un fronte solo si perderebbe.
                const bool ora = (k & B_COIN) != 0;
                if (ora && !coin_prev) coin_latch = 20;
                coin_prev = ora;
                r = (coin_latch > 0) ? 0x20 : 0;
                if (coin_latch) coin_latch--;
                return r;
            }
            case 0x7D00: return DK3_DSW2;
            case 0x7D80: return DK3_DSW1;
            default: break;
        }
    }
    return 0xFF;
}

static void dk3_wr(uint16_t a, uint8_t v)
{
    if (a >= 0x6000 && a <= 0x6FFF) { general_ram[a - 0x6000] = v; return; }
    if (a >= 0x7000 && a <= 0x73FF) { sprite_ram [a - 0x7000] = v; return; }
    if (a >= 0x7400 && a <= 0x77FF) { video_ram  [a - 0x7400] = v; return; }

    // i tre latch verso i due RP2A03
    if (a == 0x7C00) { sound_latch[0] = v; return; }
    if (a == 0x7C80) { sound_latch[1] = v; return; }
    if (a == 0x7D00) { sound_latch[2] = v; return; }
    if (a == 0x7D80) return;

    // ⛔ I registri di controllo stanno a $7E80, non a $7D80 come in dkong/Jr.
    if (a >= 0x7E80 && a <= 0x7E87) {
        switch (a) {
            // ⛔ gfx_bank INVERTITO rispetto a Jr: qui e' `(~v) & 1`.
            case 0x7E81: gfx_bank = (uint8_t)((~v) & 0x01); break;
            case 0x7E82: flip_screen = (uint8_t)(v & 1); break;
            case 0x7E84: irq_enable = (uint8_t)(v & 1); break;
            // ⛔ la DMA copia 512 byte (dkong 384, Jr 1024)
            case 0x7E85: if (v & 1) memcpy(sprite_ram, general_ram + 0x0900, 512); break;
            case 0x7E86: palette_bank = (uint8_t)((v & 1) ? (palette_bank | 1) : (palette_bank & ~1)); break;
            case 0x7E87: palette_bank = (uint8_t)((v & 1) ? (palette_bank | 2) : (palette_bank & ~2)); break;
            default: break;
        }
    }
}

static uint8_t dk3_in(uint16_t) { return 0xFF; }
static void    dk3_out(uint16_t, uint8_t) { }
static const Z80Bus DK3_BUS = { dk3_rd, dk3_wr, dk3_in, dk3_out, dk3_op };

// ============================================================ disegno
static inline const uint16_t *dk3_tile(uint16_t code)  { return tiles + (size_t)code * 8; }
static inline const uint16_t *dk3_pal(uint16_t idx)    { return cmap + (size_t)(idx & 63) * 4; }
static inline const uint32_t *dk3_spr(uint8_t flags, uint16_t code)
{
    return sprites + ((size_t)(flags & 3) * 256 + code) * 16;
}

// ⛔ La tavolozza del tile NON e' scelta dalla posizione come in dkong: passa
// dalla **PROM dei codici colore**, indicizzata da riga e colonna dentro la
// videoram. E' la differenza che dkong e dkongjr non hanno.
static void dk3_blit_tile(short row, char col)
{
    if (row < 2 || row >= 34) return;
    const uint16_t addr = tileaddr[row][col];
    if (video_ram[addr] == 0x10) return;

    const uint16_t final_code = (uint16_t)(video_ram[addr] + 256 * gfx_bank);
    const uint16_t *tile = dk3_tile(final_code);

    const uint16_t color_idx = (uint16_t)((addr % 32) + 32 * ((addr / 32) / 4));
    const uint8_t  base_pal  = (uint8_t)(ccodes[color_idx & 0xFF] & 0x0F);
    const uint16_t *colors   = dk3_pal((uint16_t)(base_pal + palette_bank * 16));

    uint16_t *ptr = rt + 8 * col;
    for (char r = 0; r < 8; r++, ptr += (DK3_W - 8)) {
        uint16_t pix = *tile++;
        // ⚠️ Qui NON c'e' trasparenza: si scrive anche il colore 0. E' cosi'
        // nel sorgente, ed e' il motivo per cui il fondo del gioco e' pieno.
        for (char c = 0; c < 8; c++, pix >>= 2) *ptr++ = colors[pix & 3];
    }
}

static void dk3_blit_sprite(short row, uint8_t s)
{
    const uint32_t *spr    = dk3_spr(sprite[s].flags, sprite[s].code);
    const uint16_t *colors = dk3_pal(sprite[s].color);

    // ⭐ Qui la maschera e' GIA' scritta bene nel sorgente — `(x - (224-16)) * 2`
    // con le parentesi al posto giusto — al contrario di dkong e dkongjr, dove
    // mancavano e lo spostamento diventava negativo. Trascritta com'e'.
    uint32_t mask = 0xFFFFFFFFu;
    if (sprite[s].x < 0)          mask <<= (-sprite[s].x * 2);
    if (sprite[s].x > DK3_W - 16) mask >>= ((sprite[s].x - (DK3_W - 16)) * 2);

    const short y_off = sprite[s].y - 8 * row;
    unsigned char lines = 8;
    unsigned short startline = 0;
    if (y_off < -8) lines = (unsigned char)(16 + y_off);
    if (y_off > 0)  { startline = (unsigned short)y_off; lines = (unsigned char)(8 - y_off); }
    if (y_off < 0)  spr += (-y_off);

    uint16_t *ptr = rt + sprite[s].x + (size_t)DK3_W * startline;
    const short x0 = sprite[s].x;
    for (char r = 0; r < (char)lines; r++, ptr += (DK3_W - 16)) {
        uint32_t pix = *spr++ & mask;
        for (char c = 0; c < 16; c++, pix >>= 2) {
            const short px = (short)(x0 + c);
            if (px < 0 || px >= DK3_W) { ptr++; continue; }
            if (pix & 3) *ptr = colors[pix & 3];
            ptr++;
        }
    }
}

static void dk3_extract_sprites(void)
{
    active_sprites = 0;
    for (int idx = 0; idx < 92 && active_sprites < 92; idx++) {
        const uint8_t *b = sprite_ram + 4 * idx;
        if (b[0] == 0) continue;
        Sprite s;
        s.x = (short)(224 + 8 - b[0]);      // ⛔ senza il -1 di dkongjr
        s.y = (short)(224 - 24 - b[3]);
        const uint8_t attr = b[2];
        // ⛔ 256 sprite: il nono bit del codice sta nel bit 6 dell'attributo.
        s.code  = (uint16_t)((b[1] & 0x7F) | ((attr & 0x40) << 1));
        s.color = (uint8_t)(attr & 0x3F);   // ⛔ 64 tavolozze, non 16
        s.flags = (uint8_t)(((b[1] & 0x80) ? 1 : 0) | ((attr & 0x80) ? 2 : 0));
        if (flip_screen) {
            s.x = (short)(224 - 16 - s.x);
            s.y = (short)(224 - 16 - s.y);
            s.flags ^= 1;
        }
        if (s.y > -16 && s.y < DK3_H && s.x > -16 && s.x < DK3_W)
            sprite[active_sprites++] = s;
    }
}

static void dk3_render_strip(short row)
{
    for (char col = 0; col < DK3_COLS; col++) dk3_blit_tile(row, col);
    for (uint8_t s = 0; s < (uint8_t)active_sprites; s++)
        if (sprite[s].y < 8 * (row + 1) && (sprite[s].y + 16) > 8 * row)
            dk3_blit_sprite(row, s);
}

static void dk3_render(void)
{
    dk3_extract_sprites();
    memset(fb, 0, (size_t)DK3_W * DK3_H * 2);
    for (short srow = 0; srow < DK3_ROWS; srow++) {
        rt = fb + (size_t)srow * 8 * DK3_W;
        dk3_render_strip(srow);
    }
}

// ⛔⛔ La barra del volume va nella BANDA NERA del pannello, in pixel di
// PANNELLO e non di gioco. Stessa funzione e misure degli altri giochi.
static void dk3_vol_bar_pannello(void)
{
    static int ultimo = -2;
    const bool acceso = bt_vol_mode();
    const int  fill   = acceso ? bt_vol_pct() : -1;
    if (fill == ultimo) return;
    ultimo = fill;

    const int MARG = 16, SPES = 24, LUNG = 525;
    const int fy0 = (LCD_V_RES - LUNG) / 2;
    const int fx0 = LCD_H_RES - MARG - SPES;
    const int riemp = (fill > 0) ? LUNG * fill / 100 : 0;

    uint16_t *p = (uint16_t *)lcd.get_frame_buffer();
    if (!p) return;
    for (int i = 0; i < LUNG; i++) {
        uint16_t *riga = p + (size_t)(fy0 + i) * LCD_H_RES;
        for (int t = 0; t < SPES; t++) {
            uint16_t c = 0x0000;
            if (acceso) {
                const bool bordo = (t < 2 || t >= SPES - 2 || i < 2 || i >= LUNG - 2);
                c = bordo ? 0xFFFF : (i < riemp ? 0x07E0 : 0x2104);
            }
            riga[fx0 + t] = c;
        }
    }
    esp_cache_msync(p + (size_t)fy0 * LCD_H_RES,
                    (size_t)LUNG * LCD_H_RES * 2, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
}

// ============================================================ audio
static bool     audio_ok = false;
static int16_t *aud_out = nullptr;

// Il task audio drena il ring che `dk3_run_frame` riempie. Se il ring si
// svuotasse si sentirebbe il gracchio: e' esattamente il difetto che il 400
// produceva sul sorgente.
static void dk3_audio_block(void)
{
    static short ultimo = 0;
    for (int i = 0; i < AUD_CHUNK; i++) {
        int v;
        if (ring_r != ring_w) {
            v = ring[ring_r];
            ring_r = (uint16_t)((ring_r + 1) & (DK3_RING - 1));
            ultimo = (short)v;
        } else {
            // ring vuoto: si tiene l'ultimo campione con decadimento dolce
            // invece di scrivere zero (uno zero in mezzo all'onda e' un click)
            v = ultimo;
            ultimo = (short)(ultimo - (ultimo >> 3));
        }
        int u = v * 8;                     // taratura del livello, come SPINNERINO
        if (u >  32767) u =  32767;
        if (u < -32768) u = -32768;
        aud_out[i * 2] = aud_out[i * 2 + 1] = (int16_t)u;
    }
    audio_pce_write(aud_out, AUD_CHUNK);
}

static void dk3_audio_init(void)
{
    aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!aud_out) return;
    audio_pce_begin();
    audio_ok = true;
}

static void dk3_audio_task(void *arg) { (void)arg; for (;;) dk3_audio_block(); }

// ============================================================ scala + blit
static void dk3_scale(void)
{
#if DK3_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};
        op.in.buffer          = fb;
        op.in.pic_w           = DK3_W;     op.in.pic_h   = DK3_H;
        op.in.block_w         = DK3_W;     op.in.block_h = DK3_VIS_H;
        op.in.block_offset_x  = 0;         op.in.block_offset_y = DK3_VIS_Y0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? DK3_OX : 0;
        op.out.block_offset_y = direct ? DK3_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = DK3_ROT_PPA;
#if DK3_PANNELLO_GIRATO
        op.scale_x            = (float)GH / (float)DK3_W;
        op.scale_y            = (float)GW / (float)DK3_VIS_H;
#else
        op.scale_x            = (float)GW / (float)DK3_W;
        op.scale_y            = (float)GH / (float)DK3_VIS_H;
#endif
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) { ppa_direct = direct; return; }
        ppa_ok = false;
    }
#endif
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)DK3_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)DK3_VIS_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(DK3_VIS_Y0 + (((uint32_t)y * ystep) >> 16)) * DK3_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void dk3_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(DK3_OX, DK3_OY, DK3_OX + GW, DK3_OY + GH, gamebuf);
}

// ============================================================ esecuzione
static void dk3_run_frame(void)
{
    for (int i = 0; i < DK3_INST_PER_FRAME; i++) {
        StepZ80(&cpu); StepZ80(&cpu); StepZ80(&cpu); StepZ80(&cpu);
    }
    if (irq_enable) IntZ80(&cpu, INT_NMI);

    // frame sequencer NES: 4 passi (inviluppi a 240 Hz, lunghezze a 120)
    for (int step = 0; step < 4; step++) {
        const bool clock_length = (step == 1 || step == 3);
        for (int ai = 0; ai < 2; ai++) {
            dk3_apu_t &a = apu[ai];
            for (int ch = 0; ch < 2; ch++) {
                if (a.p_env_rst[ch]) { a.p_env_rst[ch] = false; a.p_env_vol[ch] = 15; a.p_env_cnt[ch] = (uint8_t)(a.p_ctrl[ch] & 0x0F); }
                else if (!(a.p_ctrl[ch] & 0x10)) {
                    const uint8_t per = (uint8_t)(a.p_ctrl[ch] & 0x0F);
                    if (a.p_env_cnt[ch] > 0) a.p_env_cnt[ch]--;
                    else { a.p_env_cnt[ch] = per; if (a.p_env_vol[ch] > 0) a.p_env_vol[ch]--; else if (a.p_ctrl[ch] & 0x20) a.p_env_vol[ch] = 15; }
                }
            }
            if (a.n_env_rst) { a.n_env_rst = false; a.n_env_vol = 15; a.n_env_cnt = (uint8_t)(a.n_ctrl & 0x0F); }
            else if (!(a.n_ctrl & 0x10)) {
                const uint8_t per = (uint8_t)(a.n_ctrl & 0x0F);
                if (a.n_env_cnt > 0) a.n_env_cnt--;
                else { a.n_env_cnt = per; if (a.n_env_vol > 0) a.n_env_vol--; else if (a.n_ctrl & 0x20) a.n_env_vol = 15; }
            }
            if (a.t_lin_reload) a.t_lin = (uint8_t)(a.t_lin_ctrl & 0x7F);
            else if (a.t_lin > 0) a.t_lin--;
            if (!(a.t_lin_ctrl & 0x80)) a.t_lin_reload = false;

            if (clock_length) {
                for (int ch = 0; ch < 2; ch++) {
                    if (!(a.p_ctrl[ch] & 0x20) && a.p_len[ch] > 0) a.p_len[ch]--;
                    const uint8_t sw = a.p_sweep[ch];
                    const uint8_t sw_per = (uint8_t)((sw >> 4) & 7);
                    if (a.p_sweep_rst[ch]) { a.p_sweep_cnt[ch] = sw_per; a.p_sweep_rst[ch] = false; }
                    else if (a.p_sweep_cnt[ch] > 0) a.p_sweep_cnt[ch]--;
                    else {
                        a.p_sweep_cnt[ch] = sw_per;
                        const bool sw_en = (sw >> 7) & 1, sw_neg = (sw >> 3) & 1;
                        const uint8_t sw_sh = (uint8_t)(sw & 7);
                        const uint16_t cur = (uint16_t)(a.p_timer[ch] & 0x7FF);
                        if (sw_en && sw_sh > 0 && cur >= 8) {
                            const uint16_t delta = (uint16_t)(cur >> sw_sh);
                            const uint16_t target = (uint16_t)(sw_neg ? cur - delta - (ch == 0 ? 1 : 0) : cur + delta);
                            if (target <= 0x7FF) a.p_timer[ch] = target;
                        }
                    }
                }
                if (!(a.t_lin_ctrl & 0x80) && a.t_len > 0) a.t_len--;
                if (!(a.n_ctrl & 0x20) && a.n_len > 0) a.n_len--;
            }
        }
    }

    snd_cpu[0].nmi = 1; snd_cpu[1].nmi = 1;
    m6502_exec(&snd_cpu[0], 12000);
    m6502_exec(&snd_cpu[1], 12000);

    // ⭐ La sintesi: 536 campioni per quadro (32 kHz), 56 cicli APU ciascuno,
    // sovracampionati 4 volte per non aliasare le onde quadre acute.
    static int dc = 0, lpf = 0;
    for (int i = 0; i < DK3_SAMPLES_PER_FRAME; i++) {
        const uint16_t next = (uint16_t)((ring_w + 1) & (DK3_RING - 1));
        if (next == ring_r) break;                 // ring pieno
        int acc = 0;
        for (int k = 0; k < DK3_OS; k++) {
            const int t = (DK3_CPU_TICKS * (k + 1)) / DK3_OS - (DK3_CPU_TICKS * k) / DK3_OS;
            acc += dk3_apu_sample(&apu[0], t) + dk3_apu_sample(&apu[1], t);
        }
        const int m = acc / DK3_OS;
        const int ac = m - dc;                     // toglie la componente continua
        dc += ac >> 7;
        lpf = (ac * 3 + lpf) >> 2;
        int val = lpf;
        if (val >  2000) val =  2000;
        if (val < -2000) val = -2000;
        ring[ring_w] = (short)val;
        ring_w = next;
    }
}

// ============================================================ caricamento SD
static bool dk3_load_all(char *err, size_t errlen)
{
    struct F { const char *p; size_t n; };
    // ⚠️ Le misure sono quelle che scrive `romconv_dkong3.py`, e cinque di esse
    // vengono dalla ZIP e sono provate identiche agli header del porting.
    static const F FILE_FISSI[] = {
        { "/sdcard/dkong3/rom1.bin",    65536 },  // immagine del Z80 (col buco)
        { "/sdcard/dkong3/snd_a.bin",    8192 },
        { "/sdcard/dkong3/snd_b.bin",    8192 },
        { "/sdcard/dkong3/tiles.bin",    8192 },  // 512 x 8 uint16
        { "/sdcard/dkong3/sprites.bin", 65536 },  // 4 x 256 x 16 uint32
        { "/sdcard/dkong3/cmap.bin",      512 },  // 64 x 4 uint16
        { "/sdcard/dkong3/ccodes.bin",    256 },  // PROM dei codici colore
    };
    void **D[7] = { (void **)&rom1, (void **)&snd_rom[0], (void **)&snd_rom[1],
                    (void **)&tiles, (void **)&sprites, (void **)&cmap, (void **)&ccodes };

    if (!sd_mount_ready()) { snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED")); return false; }

    for (int i = 0; i < 7; i++) {
        // ⭐ In RAM INTERNA solo i buffer CALDI (tile, tavolozze, PROM): sono
        // letti una volta per pixel. ROM e sprite (128 KB) in PSRAM
        // ([[feedback_ottimizzare_contando_accessi]]: non conta quanta memoria
        // si sposta, conta quanti accessi la toccano).
        const bool calda = (i == 3 || i == 5 || i == 6);
        *D[i] = heap_caps_malloc(FILE_FISSI[i].n,
                    calda ? MALLOC_CAP_INTERNAL : MALLOC_CAP_SPIRAM);
        if (!*D[i]) *D[i] = heap_caps_malloc(FILE_FISSI[i].n, MALLOC_CAP_SPIRAM);
        if (!*D[i]) { snprintf(err, errlen, TR("MEMORIA ESAURITA (%s)", "OUT OF MEMORY (%s)"), FILE_FISSI[i].p); return false; }
        if (sd_read_exact(FILE_FISSI[i].p, *D[i], FILE_FISSI[i].n) != FILE_FISSI[i].n) {
            snprintf(err, errlen, TR("MANCA/ERRATO %s", "MISSING/BAD %s"), FILE_FISSI[i].p);
            return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------- messaggi
static void dk3_text_direct(int x, int y, const char *s, uint16_t fg, int SC);

static void dk3_fatal(const char *msg)
{
    lcd.clear_fb_black();
    for (int k = 0; k < 3; k++) {
        dk3_text_direct(40, 240, "DONKEY KONG 3", 0xFFE0, 5);
        dk3_text_direct(40, 320, msg, 0xF800, 3);
        dk3_text_direct(40, 380, TR("START torna al menu", "START back to menu"), 0x8C51, 2);
    }
    uint8_t prev = bt_get_buttons();
    for (;;) {
        const uint8_t b = bt_get_buttons();
        const uint8_t e = b & ~prev;
        prev = b;
        if (e & (B_FIRE | B_START)) break;
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    esp_restart();
}

// ==================================================================== task
// ⭐ IL CONTO DELLA RAM INTERNA, prima di flashare
// ([[feedback_audio_muto_e_ram_interna]]): l'heap interno vero e' ~305 KB.
//     stack di questo task            16.384
//     stack del task audio             4.096
//     memory[] (RAM del Z80)           6.144
//     snd_ram[0] + snd_ram[1]          4.096
//     ring audio (1024 short)          2.048
//     aud_out                            256
//     tiles + cmap + ccodes            8.960   <- i buffer caldi da SD
//     fb (224x288x2)                 129.024   <- con ripiego in PSRAM
//     -------------------------------------------
//                                    171.008 byte su ~305.000
// ⚠️ ROM (64 KB) e sprite (64 KB) stanno in PSRAM: sono 128 KB che in interna
// non ci starebbero, e non servono li' — le ROM si leggono una volta per
// istruzione, gli sprite solo per i pixel disegnati.
static void dk3_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)DK3_W * DK3_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();
    dk3_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                    TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    memory = (uint8_t *)heap_caps_calloc(1, DK3_MEM_SIZE, MALLOC_CAP_INTERNAL);
    if (!memory) dk3_fatal(TR("RAM INTERNA ESAURITA", "INTERNAL RAM FULL"));
    general_ram = memory + 0x0000;
    sprite_ram  = memory + 0x1000;
    video_ram   = memory + 0x1400;

    snd_ram[0] = (uint8_t *)heap_caps_calloc(1, 2048, MALLOC_CAP_INTERNAL);
    snd_ram[1] = (uint8_t *)heap_caps_calloc(1, 2048, MALLOC_CAP_INTERNAL);
    ring = (short *)heap_caps_calloc(DK3_RING, sizeof(short), MALLOC_CAP_INTERNAL);
    if (!snd_ram[0] || !snd_ram[1] || !ring) dk3_fatal(TR("RAM INTERNA ESAURITA", "INTERNAL RAM FULL"));

    irq_enable = 0; palette_bank = 0; gfx_bank = 0; flip_screen = 0;
    sound_latch[0] = sound_latch[1] = sound_latch[2] = 0;
    coin_latch = 0; coin_prev = false;
    active_sprites = 0; ring_r = ring_w = 0;
    memset(apu, 0, sizeof(apu)); apu[0].n_lfsr = 1; apu[1].n_lfsr = 1;
    memset(apu_shadow, 0, sizeof(apu_shadow));
    dk3_init_lut();

    if (!dk3_load_all(err, sizeof(err))) dk3_fatal(err);

#if DK3_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    z80_bus_set(&DK3_BUS);
    ResetZ80(&cpu); cpu.IAutoReset = 1; cpu.TrapBadOps = 0;

    memset(&snd_cpu[0], 0, sizeof(m6502_t));
    snd_cpu[0].read = dk3_snd0_rd; snd_cpu[0].write = dk3_snd0_wr;
    m6502_reset(&snd_cpu[0]);
    memset(&snd_cpu[1], 0, sizeof(m6502_t));
    snd_cpu[1].read = dk3_snd1_rd; snd_cpu[1].write = dk3_snd1_wr;
    m6502_reset(&snd_cpu[1]);

    bt_input_begin();

    // ⛔⛔⛔ L'AUDIO PRIMA DEL FRAMEBUFFER, e la create si CONTROLLA.
    dk3_audio_init();
    if (audio_ok) {
        if (xTaskCreatePinnedToCore(dk3_audio_task, "dk3_audio", 4096,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            audio_ok = false;
    }

    fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    if (!fb || !gamebuf) dk3_fatal(TR("MEMORIA VIDEO ESAURITA", "OUT OF VIDEO MEMORY"));
    memset(fb, 0, fb_sz); memset(gamebuf, 0, gb_sz);

    lcd.clear_fb_black();

    uint32_t fcount = 0;
    int64_t start_held_since = 0;
    // ⭐⭐ PACING A TEMPO ASSOLUTO, non «t0 + FRAME_US» come negli altri giochi.
    // Il sorgente dichiara `freeRunEmulation() = true` e la ragione e' l'audio:
    // il ring si riempie DENTRO run_frame, quindi l'emulazione deve girare a 60
    // quadri veri anche se il rendering e' piu' lento — se rallentasse col
    // video, il ring si svuoterebbe e si sentirebbe il gracchio. E' la stessa
    // scelta gia' fatta per SUPER XEVIOUS su questa console.
    int64_t prossimo = esp_timer_get_time();

    for (;;) {
        dk3_run_frame();
        dk3_render();
        dk3_scale();
        dk3_flush();
        if (ppa_direct) dk3_vol_bar_pannello();

        fcount++;

        if (bt_get_buttons() & B_START) {
            if (!start_held_since) start_held_since = esp_timer_get_time();
            else if (esp_timer_get_time() - start_held_since >= 3000000) break;
        } else start_held_since = 0;

        prossimo += FRAME_US;
        int64_t left = prossimo - esp_timer_get_time();
        // ⚠️ Se si accumula troppo ritardo si riparte da adesso invece di
        // rincorrere all'infinito (che darebbe audio a scatti).
        if (left < -100000) { prossimo = esp_timer_get_time(); left = 0; }
        if (left > 2000) vTaskDelay(pdMS_TO_TICKS((left - 1000) / 1000));
        while (esp_timer_get_time() < prossimo) { }
        if ((fcount & 63) == 0) vTaskDelay(1);
    }

    lcd.clear_fb_black();
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

void dkong3_start(void)
{
    xTaskCreatePinnedToCore(dk3_task, "dkong3", 16384, nullptr, 5, nullptr, 1);
}

// ---------------------------------------------------------------- testo
#include "font8x8.h"
static void dk3_text_direct(int x, int y, const char *s, uint16_t fg, int SC)
{
    if (SC < 1) SC = 1;
    int n = (int)strlen(s);
    if (n > 40) n = 40;
    const int W = n * 8 * SC, H = 8 * SC;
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
            uint8_t bits = g[row];
            for (int col = 0; col < 8; col++) {
                if (!(bits & (1 << col))) continue;
                const int px0 = (ci * 8 + col) * SC, py0 = row * SC;
                for (int dy = 0; dy < SC; dy++)
                    for (int dx = 0; dx < SC; dx++)
                        buf[(py0 + dy) * W + (px0 + dx)] = fg;
            }
        }
    }
    lcd.lcd_draw_bitmap(x, y, x + W, y + H, buf);
    heap_caps_free(buf);
}

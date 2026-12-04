// ============================================================================
// starwars.cpp — STAR WARS (Atari 1983) sul CABINATONE, menu GIOCHI ARCADE.
//
// Driver: MAME `src/mame/atari/starwars.cpp` + `starwars_m.cpp` (Math Box e
// divisore), `devices/video/avgdvg.cpp` (avg_starwars_device), `emu/vector.cpp`,
// `devices/sound/pokey.cpp`, `devices/sound/tms5220.cpp`,
// `devices/machine/mos6530.cpp` (RIOT 6532), `adc0808.cpp`, `x2212.cpp`,
// `gen_latch.cpp`, letti alla FONTE:
//   GAME( 1983, starwars, 0, starwars, starwars, starwars_state, init_starwars,
//         ROT0, "Atari", "Star Wars (Atari, set 1)", 0 ) // newest
//   MASTER_CLOCK 12,096 MHz: i DUE 6809 (MC6809E) a /8 = **1,512 MHz**,
//   i quattro POKEY a /8 (= un clock di POKEY per ciclo di CPU), il RIOT a /8,
//   il TMS5220 a /2/9 = 672 kHz -> un campione di voce ogni 80 clock =
//   **8.400 Hz = 180 cicli di CPU esatti**, l'ADC0809 a /16.
//   IRQ della CPU principale: CLOCK_3KHZ/12 = 246 Hz = **6.144 cicli**, linea
//   TENUTA (irq0_line_assert) fino alla scrittura a $4660.
//   vector.set_visarea(0, 250, 0, 280): schermo vettoriale ROT0, monitor 4:3.
//
// ⭐ NON ESISTE un porting da cui partire: nessun progetto sul PC ha Star Wars.
// Il pezzo piu' vicino e' TEMPEST dello SPINNERINO (stesso AVG, stesso POKEY):
// da li' viene il POKEY a salti (provato coi toni entro lo 0,04%), qui con
// l'uscita LEGACY_LINEAR che Star Wars usa (nessun set_output_rc). L'AVG invece
// gira con la SUA PROM (136021-109.4b, che lo zip ha): macchina a stati di
// MAME trascritta, non la semantica degli opcode «a mano» di Tempest.
//
// ⭐ Il GUSCIO orizzontale e' quello di POLE POSITION (stato in una struct,
// audio prodotto dal motore in un anello, PPA asincrono, overlay PROF).
// Il quadro pero' NON e' un bitmap scalato: i vettori si disegnano DIRETTAMENTE
// alla risoluzione del pannello, 800x600 = il 4:3 del monitor vero, e il PPA
// copia (scala 1) nel pannello a x=112.
//
// ⛔⛔⛔ NESSUNO STATO GLOBALE: tutto sta in `SwStato`, allocata quando il gioco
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
  #define SW_HAS_PPA 1
#else
  #define SW_HAS_PPA 0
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
#include "starwars.h"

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
// offline (_verify_gfx/starwars_harness/mk_swtest.py lo ESTRAE da questo file).
// Usa solo: heap_caps_*, bt_get_buttons(), bt_btn_x(), bt_vol_mode(), bt_vol_pct().

extern "C" {
#include "cpus/m6809/m6809.h"
}
#include "m6809_bus.h"
// Le tabelle LPC dei chip TI, il file di MAME TALE E QUALE: si usa solo
// `tms5220_coeff` (le altre costanti non usate non finiscono nel binario).
#include "tms5110r.hxx"

// ---------------------------------------------------------------- tempi
#define SW_CPU_HZ       1512000                 // MASTER_CLOCK / 8
#define SW_CYC_QUADRO   25200                   // 60 Hz di quadro
#define FRAME_US        16667
#define SW_IRQ_PERIODO  6144                    // CLOCK_3KHZ / 12 = 4096*12/8
#define SW_WD_PERIODO   65536                   // CLOCK_3KHZ / 128 = 4096*128/8
// Le fette fra i due 6809, come lo scheduler di MAME: lunghe fino al prossimo
// evento (IRQ, RIOT, AVG, TMS), e per 100 us dopo ogni scrittura di un latch
// strette quasi a un'istruzione (`perfect_quantum(attotime::from_usec(100))` del
// driver, sul data_pending_callback dei due latch).
#define SW_FETTA        4096                    // fetta massima senza eventi
#define SW_FETTA_STRETTA 8                      // durante il perfect_quantum
#define SW_QUANTO_PERF  152                     // 100 us = 151,2 cicli
#define SW_VGSLICE      10000                   // avgdvg.cpp: VGSLICE (clock MASTER)
#define SW_TMS_CYC      180                     // un campione TMS5220 in cicli CPU
#define SW_TMS_WS_CYC   36                      // clocks_to_attotime(16) = 16/672 kHz
#define SW_TMS_RS_CYC   20                      // attotime::from_usec(13) = 19,7 cicli
#define SW_AUD_RATE     PCE_SAMPLERATE          // 32 kHz

// ---------------------------------------------------------------- geometria
// set_visarea(0, 250, 0, 280): 251 x 281 unita', mostrate su un 4:3 (il tubo
// e' orizzontale, ROT0). Sul pannello 1024x600: 800x600 a x = 112.
#define SW_VIS_W        251
#define SW_VIS_H        281
#define GW              800
#define GH              600
#define SW_OX           ((LCD_H_RES - GW) / 2)  // 112
#define SW_OY           ((LCD_V_RES - GH) / 2)  // 0
// spessore della traccia: MAME disegna larghe beam_width (1/512 dello schermo
// = 1,6 pixel a 800) e sfumate; qui 2 pixel pieni
#ifndef SW_SPESSORE
#define SW_SPESSORE     2
#endif

// ---------------------------------------------------------------- ingressi
// DIP di fabbrica, dai PORT_DIPNAME di `INPUT_PORTS_START( starwars )`:
//   DSW0: 6 scudi 0x00 | Hard 0x08 | 1 scudo bonus 0x10 | Demo Sounds ON 0x00 | Freeze OFF 0x80
//   DSW1: 1C_1C 0x02 | Coin B *1 | Coin A *1 | nessun Bonus Coin Adder
#define SW_DSW0         0x98
#define SW_DSW1         0x02
#define SW_COIN_QUADRI  6
// la cloche: porte analogiche STICKX/STICKY 0..255, centro 0x80. Il joystick
// digitale la sposta di SW_CLOCHE_PASSO per quadro. Quando si molla RESTA DOV'E'
// (l'utente lo vuole cosi', 09/10: in MAME con la tastiera torna al centro).
// SW_CLOCHE_RITORNO > 0 = passo di ritorno al centro per quadro (era 10).
// Il verso si e' provato sul banco: vedi sw_ingressi().
// Il gioco NON usa la cloche cosi' com'e': il mirino la INSEGUE ($486B, misurato
// sul banco ~1/10 della distanza a quadro). Se la cloche resta spostata il mirino
// ci arriva in ritardo: per questo, quando si molla, la cloche si mette DOVE STA
// IL MIRINO (stima con lo stesso inseguimento, SW_CLOCHE_INSEGUE/256 a quadro).
#ifndef SW_CLOCHE_PASSO
#define SW_CLOCHE_PASSO 5               // sensibilita' (era 10, l'utente 09/10: troppo)
#endif
#ifndef SW_CLOCHE_RITORNO
#define SW_CLOCHE_RITORNO 0
#endif
#ifndef SW_CLOCHE_INSEGUE
#define SW_CLOCHE_INSEGUE 34              // tarato sul banco: dopo il rilascio il mirino si sposta 1-3 su 256
#endif

// ---------------------------------------------------------------- audio
#define SW_RING         4096                    // campioni STEREO nell'anello
#ifndef SW_GAIN
#define SW_GAIN         32000.0f                // da float (scala MAME) a int16
#endif
#define SW_POKEY_GAIN   (32767 / 11 / 4)        // pokey.cpp POKEY_DEFAULT_GAIN

// Agganci per il banco offline: vuoti nel firmware.
#ifndef SW_SPIA_TMS
#define SW_SPIA_TMS(v) do { } while (0)
#endif
#ifndef SW_SPIA_POKEY
#define SW_SPIA_POKEY(chip, reg, v) do { } while (0)
#endif
#ifndef SW_SPIA_STOP
#define SW_SPIA_STOP() do { } while (0)
#endif
#ifndef SW_SPIA_VUOTO
#define SW_SPIA_VUOTO() do { } while (0)
#endif
#ifndef SW_SPIA_CMD
#define SW_SPIA_CMD(v) do { } while (0)
#endif
#ifndef SW_CRONO
#define SW_CRONO(k, x) x
#endif

// ============================================================================
// POKEY — trascritto da `pokey.cpp` (step_one_clock / process_channel /
// write_internal), la stessa forma «a salti» di TEMPEST su SPINNERINO: fuori
// dai clock in cui qualcosa puo' cambiare si salta, e si avanzano solo i
// puntatori dei polinomi. Star Wars i POKEY li SCRIVE soltanto
// (quad_pokeyn_w): niente pot, niente RANDOM, niente seriale.
// Uscita LEGACY_LINEAR (Star Wars non chiama set_output_rc): la somma dei
// quattro volumi x POKEY_DEFAULT_GAIN, tagliata a 0x7fff, / 32768.
// ============================================================================
#define SWK_POLY17_N  0x1ffff
#define SWK_POLY9_N   0x1ff
#define SWK_NOTPOLY5  0x80
#define SWK_POLY4     0x40
#define SWK_PURE      0x20
#define SWK_VOLONLY   0x10
#define SWK_POLY9     0x80
#define SWK_CH1_HI    0x40
#define SWK_CH3_HI    0x20
#define SWK_CH12_J    0x10
#define SWK_CH34_J    0x08
#define SWK_CH1_FILT  0x04
#define SWK_CH2_FILT  0x02
#define SWK_CLK15     0x01
#define SWK_SK_RESET  0x03
#define SWK_C17_BYTES 16384

struct SwChan { uint8_t audf, audc; int32_t counter, borrow; uint8_t output, filt; };
struct SwPokey {
    SwChan   ch[4];
    uint8_t  audctl, skctl;
    uint64_t t;                 // clock gia' simulati (= cicli CPU assoluti)
    uint32_t pclk;              // clock da quando SKCTL ha tolto il reset
    uint16_t out_raw;
    uint64_t acc;               // somma INTERA dell'uscita lineare nel campione in corso
    uint32_t acc_n;
    uint64_t nsamp;             // campioni a 32 kHz emessi
    // ⚡ canali MUTI «addormentati» (vedi swk_dormi / swk_sveglia). Unita' che
    // dormono: un canale singolo, oppure una coppia unita (16 bit) intera.
    uint8_t  reset_canali;      // bit ch: il canale ch ha appena fatto il reset di fine periodo
    uint8_t  dorme;             // bit ch: il canale ch dorme
    uint8_t  pg_tipo[4];        // 0 singolo lento, 1 singolo veloce, 2 coppia unita
    uint32_t pg_pclk0[4];       // pclk alla fine del clock di reset (inizio del periodo)
    uint32_t pg_P[4];           // periodo in clock
    uint8_t  pg_audf[4][2];     // gli AUDF con cui e' stato misurato il periodo di una coppia
    uint8_t  pg_n[4];           // eventi process per periodo, per canale
    uint16_t pg_off[4][8];      // a che clock del periodo (1..P) cadono
};

// ============================================================================
// TMS5220 — trascritto da `tms5220.cpp` (variante TMS5220, coefficienti
// `tms5220_coeff`), SENZA TMS5220_PERFECT_INTERPOLATION_HACK, con
// FAST_START_HACK, FORCE_SUBC_RELOAD 1, uscita analogica (clip_analog), nessuna
// VSM collegata (Star Wars parla solo con SPEAK EXTERNAL dal FIFO).
// ============================================================================
#define SW_TMS_FIFO 16
#define SW_TMS_NOCOMMAND 0xff
struct SwTms {
    bool     schedule_dummy_read;
    uint8_t  read_byte_register; bool RDB_flag;
    uint8_t  fifo[SW_TMS_FIFO], fifo_head, fifo_tail, fifo_count, fifo_bits_taken;
    bool     previous_talk_status, SPEN, DDIS, TALK, TALKD, buffer_low, buffer_empty, irq_pin, ready_pin;
    uint8_t  command_register; bool data_latched;
    bool     OLDE, OLDP;
    uint8_t  new_frame_energy_idx, new_frame_pitch_idx, new_frame_k_idx[10];
    int16_t  current_energy, current_pitch, current_k[10];
    uint16_t previous_energy;
    uint8_t  subcycle, subc_reload, PC, IP;
    bool     inhibit, uv_zpar, zpar, pitch_zero;
    uint8_t  c_variant_rate;
    uint16_t pitch_count;
    int32_t  u[11], x[10];
    uint16_t RNG;
    int16_t  excitation_data;
    bool     digital_select, io_ready, true_timing;
    uint8_t  rs_ws, read_latch, write_latch;
    // tempo: campioni prodotti e il timer io_ready
    uint64_t n;                 // campioni gia' prodotti (il campione k copre [k*180, (k+1)*180))
    bool     timer_on; uint64_t timer_at;
    int16_t  buf[256];          // ultimi campioni (per il ricampionatore)
};

// ============================================================================
// RIOT 6532 — trascritto da `mos6530.cpp` (mos6532_device): timer col
// prescaler, IRQ del timer e del fronte su PA7, porte A e B.
// ============================================================================
struct SwRiot {
    uint8_t  ram[0x80];
    uint8_t  pa_in, pa_out, pa_ddr, pa7, pa7_dir;
    uint8_t  pb_in, pb_out, pb_ddr;
    bool     ie_timer, irq_timer, ie_edge, irq_edge;
    uint8_t  timershift;
    bool     contando;          // TIMER_COUNTING (altrimenti SPINNING)
    uint64_t t_fine;            // quando scade il timer (clock RIOT = cicli CPU)
    uint64_t timeout;           // m_timeout
};

// ============================================================================
// AVG — `avg_device` + `avg_starwars_device` di avgdvg.cpp, macchina a stati
// guidata dalla PROM 136021-109.4b. Tempo in clock MASTER (12,096 MHz).
// ============================================================================
#define SW_MAXVECT 10000        // avgdvg.h MAXVECT
#define SW_MAXSEG  10000        // vector.cpp MAX_POINTS 20000 = 10000 coppie
struct SwVg  { int32_t x, y; uint8_t color, intensity; };
struct SwSeg { int16_t x0, y0, x1, y1; uint16_t col; };
struct SwAvg {
    uint16_t pc; uint8_t sp; uint16_t dvx, dvy; uint16_t stack[4]; uint16_t data;
    uint8_t  state_latch, scale, intensity, op, halt, sync_halt;
    int32_t  xpos, ypos;
    uint8_t  dvy12; uint16_t timer; uint8_t int_latch, bin_scale, color;
    uint16_t xdac_xor, ydac_xor;
    int      nvect;
    bool     attiva;            // il timer della macchina a stati e' in corsa
    uint64_t prossima8;         // prossima fetta (clock MASTER)
    bool     halt_pend; uint64_t halt_at8;
};

// ⛔⛔⛔ TUTTO lo stato del gioco.
struct SwStato {
    // --- dati da SD ---
    uint8_t  *main_rom;            // 48 KB: $6000-$FFFF + il banco 1
    uint8_t  *vrom;                //  4 KB: $3000-$3FFF
    uint8_t  *snd_rom;             // 16 KB: $4000-$7FFF (e $C000-$FFFF)
    uint8_t  *avgprom;             // 256 B
    uint8_t  *mathprom;            //  4 KB (nibble bassi)

    // --- memorie emulate ---
    uint8_t   ram[0x3000];         // $0000-$2FFF (la RAM vettoriale e' qui)
    uint8_t   ram48[0x800];        // $4800-$4FFF
    uint8_t   mathram[0x1000];     // $5000-$5FFF
    uint8_t   sram[0x800];         // CPU del suono $2000-$27FF

    // --- CPU ---
    m6809_state cpu_main, cpu_snd;
    uint64_t  t;                   // confine della fetta in corso (cicli CPU)
    uint64_t  fine_fetta;          // dove finisce la fetta in corso (la accorcia chi programma un evento)
    uint64_t  t_main, t_snd;       // dove sono arrivate le due CPU
    bool      irq_main;            // linea IRQ della CPU principale (tenuta)
    uint64_t  prox_irq;
    uint64_t  wd_ultimo;

    // --- latch (generic_latch_8) ---
    uint8_t   soundlatch, mainlatch;
    bool      sl_da_scrivere;      // la CPU principale ha scritto il soundlatch: si applica a inizio fetta
    uint8_t   sl_valore;
    uint64_t  stretto_fino;        // fino a quando le fette sono strette (perfect_quantum)
    bool      soundlatch_pend, mainlatch_pend;

    // --- LS259 a 9L/M ---
    uint8_t   outlatch;
    uint8_t   banco;

    // --- X2212 (NVRAM 256 x 4 bit) ---
    uint8_t   nv_sram[256], nv_e2[256];
    bool      nv_store, nv_recall;

    // --- ADC0809 ---
    uint8_t   adc_addr, adc_sar;
    bool      adc_pend; uint64_t adc_t;
    uint8_t   cloche[3];           // 0 = STICKY (beccheggio), 1 = STICKX (imbardata), 2 = 0

    // --- Math Box e divisore (starwars_m.cpp) ---
    uint8_t   prom_str[1024], prom_mas[1024], prom_am[1024];
    int       MPA, BIC;
    uint16_t  dvd_shift, quotient_shift, divisor, dividend;
    int16_t   A, B, C;
    int32_t   ACC;
    uint64_t  math_fine8;          // math_run fino a questo clock MASTER
    uint32_t  prng;

    // --- AVG ---
    SwAvg     avg;
    SwVg     *vectbuf;             // SW_MAXVECT, PSRAM
    SwSeg    *lista;               // SW_MAXSEG, PSRAM: la lista del vector_device
    SwSeg    *disegnata;           // SW_MAXSEG, PSRAM: la lista che sta nel quadro (per cancellarla)
    int       ndisegnata;
    bool      barra_disegnata;
    int       nlista;
    bool      lista_nuova;         // il renderer ha da disegnare

    // --- RIOT, TMS5220, POKEY ---
    SwRiot    riot;
    bool      riot_irq;            // linea IRQ della CPU del suono
    SwTms     tms;
    SwPokey   pk[4];
    uint8_t   pk_p4[15], pk_p5[31];
    uint16_t  pk_p9[SWK_POLY9_N];
    uint8_t  *pk_c17;              // 131071 bit (16 KB)

    // --- mix e anello audio ---
    float     mix[1024];           // i POKEY (gia' x 0,20) per numero di campione & 1023
    uint64_t  mix_next;
    float     hp_x, hp_y;          // passa-alto: l'uscita dei POKEY e' unipolare
    int16_t  *ring;
    volatile uint32_t r_testa, r_coda;
    uint32_t  n_persi;

    // --- ingressi ---
    uint8_t   in0, in1;            // senza i bit 6/7 di IN1 (AVG e Math Box)
    uint8_t   coin_quadri;
    bool      coin_prec;
    int       cloche_x, cloche_y;  // -128..+127 intorno al centro
    int       stima_x, stima_y;    // dove sta il MIRINO (x256): il gioco insegue la cloche

    // --- le quattro attese parcheggiate (sw_parcheggia_*) ---
    struct { uint64_t t_testa; uint32_t giro; } att[4];
    uint32_t  n_parcheggi, n_giri_saltati;

    // --- contatori per il banco ---
    uint32_t  n_go, n_irq_main, n_wd, n_math, n_tms_w, n_tms_cmd, n_snd_irq, n_pk_w, n_cmd;
    int       vol_ultimo;

    void     *guscio;              // lo stato del cabinato (SwGuscio, fuori dal motore)
};
// ⛔ L'UNICO globale del gioco: 4 byte ([[feedback_pce_lento_globali_soglia_vram]]).
static SwStato *sw = nullptr;

static bool sw_stato_nuovo(void)
{
    void *m = heap_caps_calloc(1, sizeof(SwStato), MALLOC_CAP_INTERNAL);
    if (!m) m = heap_caps_calloc(1, sizeof(SwStato), MALLOC_CAP_SPIRAM);
    if (!m) return false;
    sw = new (m) SwStato();
    sw->vol_ultimo = -2;
    // scritte una per vettore: sequenziali, la PSRAM con la cache basta
    sw->vectbuf = (SwVg *)heap_caps_calloc(SW_MAXVECT, sizeof(SwVg), MALLOC_CAP_SPIRAM);
    sw->lista   = (SwSeg *)heap_caps_calloc(SW_MAXSEG, sizeof(SwSeg), MALLOC_CAP_SPIRAM);
    sw->disegnata = (SwSeg *)heap_caps_calloc(SW_MAXSEG, sizeof(SwSeg), MALLOC_CAP_SPIRAM);
    // letta solo quando un canale a rumore cambia uscita: PSRAM
    sw->pk_c17  = (uint8_t *)heap_caps_calloc(1, SWK_C17_BYTES, MALLOC_CAP_SPIRAM);
    return true;                        // i buffer in PSRAM li controlla il guscio (con un messaggio)
}

// ---------------------------------------------------------------- tempo
static inline uint64_t sw_now_main(void) { return sw->t_main; }
static inline uint64_t sw_now_snd(void)  { return sw->t_snd; }

// ============================================================================
// POKEY: tabelle e passo (pokey.cpp poly_init_4_5 / poly_init_9_17 / step_one_clock)
// ============================================================================
static void sw_pokey_tabelle(void)
{
    for (int size = 4; size <= 5; size++) {
        int mask = (1 << size) - 1; uint32_t lfsr = 0; int xorbit = size - 1;
        uint8_t *dst = (size == 4) ? sw->pk_p4 : sw->pk_p5;
        for (int i = 0; i < mask; i++) {
            lfsr = (lfsr << 1) | (~((lfsr >> 2) ^ (lfsr >> xorbit)) & 1);
            dst[i] = (uint8_t)(lfsr & mask);
        }
    }
    {   // poly9: in = bit0 ^ bit5; lfsr = (lfsr>>1) | (in<<8), da 0x1ff
        uint32_t lfsr = 0x1ff;
        for (int i = 0; i < SWK_POLY9_N; i++) {
            uint32_t in = (lfsr & 1) ^ ((lfsr >> 5) & 1);
            lfsr = (lfsr >> 1) | (in << 8);
            sw->pk_p9[i] = (uint16_t)lfsr;
        }
    }
    // poly17: basta il bit 0 di ogni stato (vedi TEMPEST, provato su 131071 indici)
    memset(sw->pk_c17, 0, SWK_C17_BYTES);
    uint32_t lfsr = 0x1ffff;
    for (uint32_t i = 0; i < SWK_POLY17_N; i++) {
        if (lfsr & 1) sw->pk_c17[i >> 3] |= (uint8_t)(1 << (i & 7));
        uint32_t in8 = ((lfsr >> 8) ^ (lfsr >> 13)) & 1;
        uint32_t in  = lfsr & 1;
        lfsr = lfsr >> 1;
        lfsr = (lfsr & 0xff7f) | (in8 << 7);
        lfsr = (in << 16) | lfsr;
    }
}
// m_poly17[p] & 1 = bit 0 di s_{p+1}
static inline uint8_t swk_noise17(uint32_t p)
{
    uint32_t i = (p + 1) % SWK_POLY17_N;
    return (uint8_t)((sw->pk_c17[i >> 3] >> (i & 7)) & 1);
}

static void sw_pokey_reset(SwPokey *pk)
{
    memset(pk, 0, sizeof(*pk));
    for (int i = 0; i < 4; i++) { pk->ch[i].audc = 0xb0; pk->ch[i].filt = (i < 2) ? 1 : 0; }  // device_start: AUDC 0xb0
}
static inline void swk_update_raw(SwPokey *pk)
{
    uint16_t sum = 0;
    for (int c = 0; c < 4; c++) {
        const SwChan &q = pk->ch[c];
        if ((q.output ^ q.filt) || (q.audc & SWK_VOLONLY)) sum |= (uint16_t)((q.audc & 15) << (c * 4));
    }
    pk->out_raw = sum;
}
static inline void swk_inc_chan(SwChan &q, int cycles)
{
    q.counter = (q.counter + 1) & 0xff;
    if (q.counter == 0 && q.borrow == 0) q.borrow = cycles;
}
static inline int swk_check_borrow(SwChan &q)
{
    if (q.borrow > 0) { q.borrow--; return q.borrow == 0; }
    return 0;
}
static inline void swk_reset_chan(SwChan &q) { q.counter = q.audf ^ 0xff; q.borrow = 0; }
static inline void swk_process(SwPokey *pk, int c)
{
    SwChan &q = pk->ch[c];
    const uint32_t pc = pk->pclk;
    if ((q.audc & SWK_NOTPOLY5) || (sw->pk_p5[pc % 31] & 1)) {
        if (q.audc & SWK_PURE)            q.output ^= 1;
        else if (q.audc & SWK_POLY4)      q.output = sw->pk_p4[pc % 15] & 1;
        else if (pk->audctl & SWK_POLY9)  q.output = sw->pk_p9[pc % SWK_POLY9_N] & 1;
        else                              q.output = swk_noise17(pc % SWK_POLY17_N);
    }
}
// ⚡⚡ Un canale che DORME (vedi swk_dormi) non si tocca: ne' incrementi, ne'
// borrow. Si rimette in pari da solo in swk_sveglia, prima di ogni scrittura.
static inline bool swk_step_one(SwPokey *pk)
{
    bool inval = false;
    const uint8_t ctl = pk->audctl;
    const uint8_t d = pk->dorme;
    if (pk->skctl & SWK_SK_RESET) {
        pk->pclk++;
        const bool t28  = (pk->pclk % 28) == 0;
        const bool t114 = (pk->pclk % 114) == 0;
        const bool base = (ctl & SWK_CLK15) ? t114 : t28;
        if (!(d & 1)) {
            if (ctl & SWK_CH1_HI) swk_inc_chan(pk->ch[0], (ctl & SWK_CH12_J) ? 7 : 4);
            if (!(ctl & SWK_CH1_HI) && base) swk_inc_chan(pk->ch[0], 1);
        }
        if (!(d & 4)) {
            if (ctl & SWK_CH3_HI) swk_inc_chan(pk->ch[2], (ctl & SWK_CH34_J) ? 7 : 4);
            if (!(ctl & SWK_CH3_HI) && base) swk_inc_chan(pk->ch[2], 1);
        }
        if (base) {
            if (!(d & 2) && !(ctl & SWK_CH12_J)) swk_inc_chan(pk->ch[1], 1);
            if (!(d & 8) && !(ctl & SWK_CH34_J)) swk_inc_chan(pk->ch[3], 1);
        }
    }
    if (!(d & 4) && swk_check_borrow(pk->ch[2])) {
        if (ctl & SWK_CH34_J) swk_inc_chan(pk->ch[3], 1);
        else { swk_reset_chan(pk->ch[2]); pk->reset_canali |= 4; }
        swk_process(pk, 2);
        if (ctl & SWK_CH1_FILT) pk->ch[0].filt = pk->ch[0].output; else pk->ch[0].filt = 1;
        inval = true;
    }
    if (!(d & 8) && swk_check_borrow(pk->ch[3])) {
        if (ctl & SWK_CH34_J) { swk_reset_chan(pk->ch[2]); pk->reset_canali |= 4; }
        swk_reset_chan(pk->ch[3]); pk->reset_canali |= 8;
        swk_process(pk, 3);
        if (ctl & SWK_CH2_FILT) pk->ch[1].filt = pk->ch[1].output; else pk->ch[1].filt = 1;
        inval = true;
    }
    if (!(d & 1) && swk_check_borrow(pk->ch[0])) {
        if (ctl & SWK_CH12_J) swk_inc_chan(pk->ch[1], 1);
        else { swk_reset_chan(pk->ch[0]); pk->reset_canali |= 1; }
        swk_process(pk, 0);
        inval = true;
    }
    if (!(d & 2) && swk_check_borrow(pk->ch[1])) {
        if (ctl & SWK_CH12_J) { swk_reset_chan(pk->ch[0]); pk->reset_canali |= 1; }
        swk_reset_chan(pk->ch[1]); pk->reset_canali |= 2;
        swk_process(pk, 1);
        inval = true;
    }
    return inval;
}

// ============================================================================
// ⚡⚡⚡ I CANALI MUTI DORMONO. All'accensione Star Wars mette TUTTI e sedici i
// canali con AUDF = 0 e volume 0: muti, ma coi contatori che scattano di
// continuo. POKEY 0 e 1 (AUDCTL 0x00): quattro canali lenti che vanno a zero a
// ogni tick da 28 clock (~900 eventi per quadro e per chip). POKEY 2 e 3
// (AUDCTL 0x78): due coppie a 16 bit col contatore basso a 1,5 MHz, periodo di
// ~10 clock (~2.500 eventi per quadro e per coppia). E in partita parte di
// questi canali resta cosi'. Era il 60% di tutto il tempo dell'emulazione.
// Un canale (o una coppia unita) col volume a 0 non arriva all'uscita
// (out_raw ne somma i volumi), e ripete ESATTAMENTE lo stesso periodo fra un
// reset e l'altro: allora, alla fine di un periodo, lo si «addormenta» e lo si
// risveglia solo prima di una SCRITTURA al chip, ricostruendo lo stato esatto
// a periodi interi: i contatori dal resto, le uscite dal conto degli eventi
// (onda pura: la parita'; rumore: il polinomio all'ultimo evento ammesso dal
// poly5). Provato sul banco: WAV identico al passo-passo (SWK_NO_SKIP) e lo
// STATO di ogni chip identico a ogni scrittura.
// ============================================================================
#define SWK_PG_PMAX 1024                      // coppie: periodi piu' lunghi hanno eventi rari
#define SWK_PG_FALLITO 0xFFFFFFFFu
// coppia unita col basso veloce: simula un periodo dal reset (offset nel canale basso)
static bool swk_periodo_coppia(SwPokey *pk, int lo)
{
    const int hi = lo + 1;
    int c_lo = pk->ch[lo].audf ^ 0xff, c_hi = pk->ch[hi].audf ^ 0xff, b_lo = 0, b_hi = 0;
    int n_lo = 0;
    for (int e = 1; e <= SWK_PG_PMAX; e++) {
        c_lo = (c_lo + 1) & 0xff;
        if (c_lo == 0 && b_lo == 0) b_lo = 7;                // inc_chan(.., 7): coppia unita
        if (b_lo > 0 && --b_lo == 0) {
            c_hi = (c_hi + 1) & 0xff;
            if (c_hi == 0 && b_hi == 0) b_hi = 1;
            if (n_lo >= 8) return false;
            pk->pg_off[lo][n_lo++] = (uint16_t)e;
        }
        if (b_hi > 0 && --b_hi == 0) {                        // reset dei due: fine del periodo
            pk->pg_off[hi][0] = (uint16_t)e;
            pk->pg_n[lo] = (uint8_t)n_lo;
            pk->pg_n[hi] = 1;
            pk->pg_P[lo] = pk->pg_P[hi] = (uint32_t)e;
            return true;
        }
    }
    return false;
}
// i contatori di una coppia unita r clock dopo il reset (r < periodo)
static void swk_resto_coppia(SwPokey *pk, int lo, uint32_t r)
{
    const int hi = lo + 1;
    int c_lo = pk->ch[lo].audf ^ 0xff, c_hi = pk->ch[hi].audf ^ 0xff, b_lo = 0, b_hi = 0;
    for (uint32_t e = 1; e <= r; e++) {
        c_lo = (c_lo + 1) & 0xff;
        if (c_lo == 0 && b_lo == 0) b_lo = 7;
        if (b_lo > 0 && --b_lo == 0) { c_hi = (c_hi + 1) & 0xff; if (c_hi == 0 && b_hi == 0) b_hi = 1; }
        if (b_hi > 0) --b_hi;                                 // (non arriva a 0 prima del periodo)
    }
    pk->ch[lo].counter = c_lo; pk->ch[lo].borrow = b_lo;
    pk->ch[hi].counter = c_hi; pk->ch[hi].borrow = b_hi;
}
static void swk_dormi(SwPokey *pk)
{
    const uint8_t rc = pk->reset_canali;
    pk->reset_canali = 0;
#if defined(SWK_NO_SKIP) || defined(SWK_NO_DORMI)
    (void)rc;
    return;
#endif
    const uint8_t ctl = pk->audctl;
    if (!(pk->skctl & SWK_SK_RESET)) return;
    if (ctl & (SWK_CH1_FILT | SWK_CH2_FILT)) return;
    const uint32_t base = (ctl & SWK_CLK15) ? 114 : 28;
    for (int c = 0; c < 2; c++) {
        const int lo = 2 * c, hi = lo + 1;
        const uint8_t J = c ? SWK_CH34_J : SWK_CH12_J, HI = c ? SWK_CH3_HI : SWK_CH1_HI;
        // i canali 2/3, svegli, scriverebbero 1 nei filt dei canali 0/1:
        // dormire e' esatto solo se lo sono gia'
        if (c == 1 && (pk->ch[0].filt != 1 || pk->ch[1].filt != 1)) continue;
        if (ctl & J) {
            if (!(rc & (1 << hi))) continue;                  // la coppia non ha appena fatto il reset
            if (!(ctl & HI)) continue;                        // coppia col basso lento: Star Wars non la usa
            if ((pk->ch[lo].audc & 15) || (pk->ch[hi].audc & 15)) continue;
            if (pk->pg_tipo[lo] != 2 || pk->pg_audf[lo][0] != pk->ch[lo].audf || pk->pg_audf[lo][1] != pk->ch[hi].audf) {
                pk->pg_tipo[lo] = pk->pg_tipo[hi] = 2;
                pk->pg_audf[lo][0] = pk->ch[lo].audf; pk->pg_audf[lo][1] = pk->ch[hi].audf;
                if (!swk_periodo_coppia(pk, lo)) pk->pg_P[lo] = SWK_PG_FALLITO;
            }
            if (pk->pg_P[lo] == SWK_PG_FALLITO) continue;
            pk->dorme |= (uint8_t)((1 << lo) | (1 << hi));
            pk->pg_pclk0[lo] = pk->pg_pclk0[hi] = pk->pclk;
        } else {
            for (int w = 0; w < 2; w++) {
                const int ch = lo + w;
                if (!(rc & (1 << ch))) continue;
                if (pk->ch[ch].audc & 15) continue;
                const bool veloce = (w == 0) && (ctl & HI);
                // lento: torna a 0 all'(audf+1)-esimo tick e fa il reset in quel clock
                // veloce: torna a 0 dopo audf+1 clock, il borrow da 4 chiude 3 clock dopo
                pk->pg_tipo[ch] = veloce ? 1 : 0;
                pk->pg_P[ch] = veloce ? (uint32_t)pk->ch[ch].audf + 4 : ((uint32_t)pk->ch[ch].audf + 1) * base;
                pk->pg_n[ch] = 1;
                pk->pg_off[ch][0] = (uint16_t)pk->pg_P[ch];
                pk->pg_pclk0[ch] = pk->pclk;
                pk->dorme |= (uint8_t)(1 << ch);
            }
        }
    }
}
static inline bool swk_porta(const SwPokey *pk, uint8_t audc, uint32_t pc)
{
    (void)pk;
    return (audc & SWK_NOTPOLY5) || (sw->pk_p5[pc % 31] & 1);
}
static inline uint8_t swk_valore(const SwPokey *pk, uint8_t audc, uint32_t pc)
{
    if (audc & SWK_POLY4)          return sw->pk_p4[pc % 15] & 1;
    if (pk->audctl & SWK_POLY9)    return sw->pk_p9[pc % SWK_POLY9_N] & 1;
    return swk_noise17(pc % SWK_POLY17_N);
}
// l'uscita di un canale dopo k periodi interi + r clock dal reset in pclk0
static void swk_uscita(SwPokey *pk, int ch, uint32_t pclk0, uint32_t P, uint32_t k, uint32_t r)
{
    SwChan &q = pk->ch[ch];
    const int n = pk->pg_n[ch];
    const uint16_t *off = pk->pg_off[ch];
    if (q.audc & SWK_PURE) {
        // onda pura: l'uscita cambia a ogni evento ammesso -> conta la parita'
        uint64_t cnt = 0;
        if (q.audc & SWK_NOTPOLY5) {
            cnt = (uint64_t)k * (uint64_t)n;
            for (int j = 0; j < n; j++) if (off[j] <= r) cnt++;
        } else {
            const uint32_t s = P % 31;
            for (int j = 0; j < n; j++) {
                const uint32_t r0 = (pclk0 + off[j]) % 31;
                uint32_t ciclo = 0, parz = 0;
                for (uint32_t i = 0; i < 31; i++) {
                    const uint32_t g = sw->pk_p5[(r0 + i * s) % 31] & 1;
                    ciclo += g;
                    if (i < k % 31) parz += g;
                }
                cnt += (uint64_t)(k / 31) * ciclo + parz;
                if (off[j] <= r && swk_porta(pk, q.audc, pclk0 + k * P + off[j])) cnt++;
            }
        }
        q.output ^= (uint8_t)(cnt & 1);
    } else {
        // rumore / poly: vale il polinomio all'ULTIMO evento ammesso dal poly5
        bool trovato = false;
        for (int j = n - 1; j >= 0 && !trovato; j--) {
            if (off[j] > r) continue;
            const uint32_t pc = pclk0 + k * P + off[j];
            if (swk_porta(pk, q.audc, pc)) { q.output = swk_valore(pk, q.audc, pc); trovato = true; }
        }
        const uint32_t i_min = (k > 31) ? k - 31 : 0;          // in 31 periodi passano tutti i resti
        for (uint32_t i = k; i-- > i_min && !trovato; ) {
            for (int j = n - 1; j >= 0 && !trovato; j--) {
                const uint32_t pc = pclk0 + i * P + off[j];
                if (swk_porta(pk, q.audc, pc)) { q.output = swk_valore(pk, q.audc, pc); trovato = true; }
            }
        }
    }
}
static void swk_sveglia(SwPokey *pk, int ch)
{
    if (!(pk->dorme & (1 << ch))) return;
    const uint32_t P = pk->pg_P[ch];
    const uint32_t pclk0 = pk->pg_pclk0[ch];
    const uint32_t E = pk->pclk - pclk0;
    const uint32_t k = E / P, r = E % P;
    if (pk->pg_tipo[ch] == 2) {                               // coppia unita: tutt'e due insieme
        const int lo = ch & ~1;
        pk->dorme &= (uint8_t)~((1 << lo) | (1 << (lo + 1)));
        swk_uscita(pk, lo, pclk0, P, k, r);
        swk_uscita(pk, lo + 1, pclk0, P, k, r);
        swk_resto_coppia(pk, lo, r);
        return;
    }
    pk->dorme &= (uint8_t)~(1 << ch);
    swk_uscita(pk, ch, pclk0, P, k, r);
    SwChan &q = pk->ch[ch];
    const int L = q.audf ^ 0xff;
    if (pk->pg_tipo[ch] == 1) {                               // singolo veloce
        const uint32_t w = 256u - (uint32_t)L;
        if (r < w) { q.counter = L + (int32_t)r; q.borrow = 0; }
        else       { q.counter = (int32_t)(r - w); q.borrow = 3 - (int32_t)(r - w); }
    } else {                                                  // singolo lento: un tick ogni base
        const uint32_t base = (pk->audctl & SWK_CLK15) ? 114 : 28;
        q.counter = L + (int32_t)(r / base);
        q.borrow = 0;
    }
}
// ⚡⚡ Clock "vuoti" prima del prossimo in cui step_one puo' cambiare qualcosa.
// Quello di TEMPEST valeva solo senza canali veloci: Star Wars accende CH1_HI /
// CH3_HI (contatori a 1,5 MHz), e li' si cadeva a UN passo per clock = il 67%
// del tempo di tutta l'emulazione (misurato sul banco). Qui il conto e' esatto
// anche coi canali veloci: un clock «cambia qualcosa» solo quando un borrow in
// corso arriva a 0 o un contatore torna a 0 (e accende il borrow); fra l'uno e
// l'altro i contatori avanzano e basta, e lo fa swk_salta(). Provato sul banco:
// WAV IDENTICO byte per byte al passo-passo (SWK_NO_SKIP).
static inline uint32_t swk_quiet_clocks(const SwPokey *pk)
{
#ifdef SWK_NO_SKIP
    return 0;
#endif
    const uint8_t d = pk->dorme;
    uint32_t k = 0xFFFFFFFFu;                    // fra quanti clock arriva il primo evento
    for (int c = 0; c < 4; c++) {
        if (d & (1 << c)) continue;              // chi dorme non ha eventi
        if (pk->ch[c].borrow > 0 && (uint32_t)pk->ch[c].borrow < k) k = (uint32_t)pk->ch[c].borrow;
    }
    if (pk->skctl & SWK_SK_RESET) {
        const uint8_t ctl = pk->audctl;
        const uint32_t base = (ctl & SWK_CLK15) ? 114 : 28;
        const uint32_t nb = base - (pk->pclk % base);        // prossimo tick lento (1..base)
        uint32_t w;
        // il contatore torna a 0 dopo (256 - counter) incrementi
        if (!(d & 1)) {
            w = (ctl & SWK_CH1_HI) ? 256u - (uint32_t)pk->ch[0].counter
                                   : nb + (255u - (uint32_t)pk->ch[0].counter) * base;
            if (w < k) k = w;
        }
        if (!(d & 2) && !(ctl & SWK_CH12_J)) { w = nb + (255u - (uint32_t)pk->ch[1].counter) * base; if (w < k) k = w; }
        if (!(d & 4)) {
            w = (ctl & SWK_CH3_HI) ? 256u - (uint32_t)pk->ch[2].counter
                                   : nb + (255u - (uint32_t)pk->ch[2].counter) * base;
            if (w < k) k = w;
        }
        if (!(d & 8) && !(ctl & SWK_CH34_J)) { w = nb + (255u - (uint32_t)pk->ch[3].counter) * base; if (w < k) k = w; }
    }
    return (k == 0xFFFFFFFFu) ? k : k - 1;
}
// avanza di n clock "vuoti" (n < quiet): contatori, borrow e puntatori dei polinomi
static inline void swk_salta(SwPokey *pk, uint32_t n)
{
    const uint8_t d = pk->dorme;
    for (int c = 0; c < 4; c++) {
        if (d & (1 << c)) continue;
        if (pk->ch[c].borrow > 0) pk->ch[c].borrow -= (int32_t)n;
    }
    if (pk->skctl & SWK_SK_RESET) {
        const uint8_t ctl = pk->audctl;
        const uint32_t base = (ctl & SWK_CLK15) ? 114 : 28;
        const uint32_t prima = pk->pclk;
        pk->pclk += n;
        const int32_t tick = (int32_t)(pk->pclk / base - prima / base);
        if (!(d & 1)) pk->ch[0].counter += (ctl & SWK_CH1_HI) ? (int32_t)n : tick;
        if (!(d & 2) && !(ctl & SWK_CH12_J)) pk->ch[1].counter += tick;
        if (!(d & 4)) pk->ch[2].counter += (ctl & SWK_CH3_HI) ? (int32_t)n : tick;
        if (!(d & 8) && !(ctl & SWK_CH34_J)) pk->ch[3].counter += tick;
    }
}
// un campione a 32 kHz copre 1512000/32000 = 47,25 clock: le finestre fanno
// 47/47/47/48 (= floor((n+1)*189/4) - floor(n*189/4), senza divisioni a 64 bit)
static inline uint32_t swk_win(uint64_t n) { return ((n & 3) == 3) ? 48u : 47u; }
// uscita LEGACY_LINEAR del valore corrente, intera (/32768 si fa all'emissione)
static inline uint32_t swk_lin(uint16_t raw)
{
    int32_t out = (raw & 15) + ((raw >> 4) & 15) + ((raw >> 8) & 15) + ((raw >> 12) & 15);
    out *= SW_POKEY_GAIN;
    if (out > 0x7fff) out = 0x7fff;
    return (uint32_t)out;
}
static void swk_run(SwPokey *pk, uint64_t t_end)
{
    while (pk->t < t_end) {
        uint32_t left = (uint32_t)(t_end - pk->t);
        const uint32_t win = swk_win(pk->nsamp) - pk->acc_n;
        if (left > win) left = win;
        const uint32_t quiet = swk_quiet_clocks(pk);
        if (quiet > 0) {
            const uint32_t n = quiet < left ? quiet : left;
            pk->acc += (uint64_t)n * swk_lin(pk->out_raw);
            swk_salta(pk, n);
            pk->t += n; pk->acc_n += n;
        } else {
            if (swk_step_one(pk)) swk_update_raw(pk);
            if (pk->reset_canali) swk_dormi(pk);
            pk->acc += swk_lin(pk->out_raw);
            pk->t += 1; pk->acc_n += 1;
        }
        if (pk->acc_n >= swk_win(pk->nsamp)) {
            // MAME: add_route(ALL_OUTPUTS, "mono", 0.20)
            sw->mix[pk->nsamp & 1023] += 0.20f * (float)pk->acc / (32768.0f * (float)pk->acc_n);
            pk->nsamp++; pk->acc = 0; pk->acc_n = 0;
        }
    }
}
// pokey_device::write_internal (registri usati da Star Wars)
static void sw_pokey_w(int c, int off, uint8_t data)
{
    SwPokey *pk = &sw->pk[c];
    SW_CRONO(4, swk_run(pk, sw_now_snd()));  // prima si porta il chip ad ADESSO
    for (int ch = 0; ch < 4; ch++) swk_sveglia(pk, ch);   // ...e si svegliano i canali che dormono
    SW_SPIA_POKEY(c, off & 15, data);
    sw->n_pk_w++;
    switch (off & 15) {
        case 0x00: pk->ch[0].audf = data; break;
        case 0x01: pk->ch[0].audc = data; swk_update_raw(pk); break;
        case 0x02: pk->ch[1].audf = data; break;
        case 0x03: pk->ch[1].audc = data; swk_update_raw(pk); break;
        case 0x04: pk->ch[2].audf = data; break;
        case 0x05: pk->ch[2].audc = data; swk_update_raw(pk); break;
        case 0x06: pk->ch[3].audf = data; break;
        case 0x07: pk->ch[3].audc = data; swk_update_raw(pk); break;
        case 0x08: if (data != pk->audctl) { pk->audctl = data; swk_update_raw(pk); } break;
        case 0x09:   // STIMER
            for (int i = 0; i < 4; i++) {
                swk_reset_chan(pk->ch[i]); pk->ch[i].output = 0; pk->ch[i].filt = (i < 2) ? 1 : 0;
            }
            swk_update_raw(pk);
            break;
        case 0x0f:   // SKCTL
            if (data == pk->skctl) break;
            pk->skctl = data;
            if (!(data & SWK_SK_RESET)) pk->pclk = 0;   // polinomi e prescaler a 0
            swk_update_raw(pk);
            break;
        default: break;                              // POTGO, SEROUT, IRQEN, SKREST: nulla che suoni
    }
}

// ============================================================================
// TMS5220 (tms5220.cpp)
// ============================================================================
#define TMSC (&tms5220_coeff)
static void sw_tms_process_one(int16_t *out);
static void sw_tms_update_fifo_status_and_ints(void);
static void sw_tms_process_command(uint8_t cmd);

static inline bool sw_tms_talk_status(void) { return sw->tms.SPEN || sw->tms.TALKD; }

static void sw_tms_device_reset(void)
{
    SwTms &T = sw->tms;
    T.digital_select = false;               // FORCE_DIGITAL 0
    memset(T.fifo, 0, sizeof T.fifo);
    T.fifo_head = T.fifo_tail = T.fifo_count = T.fifo_bits_taken = 0;
    T.SPEN = T.DDIS = T.TALK = T.TALKD = T.previous_talk_status = T.irq_pin = T.ready_pin = false;
    // set_interrupt_state(0) / update_ready_state(): piedini non collegati in Star Wars
    T.ready_pin = T.io_ready;
    T.buffer_empty = T.buffer_low = true;
    T.command_register = SW_TMS_NOCOMMAND;
    T.data_latched = false;
    T.RDB_flag = false;
    T.new_frame_energy_idx = 0; T.current_energy = 0; T.previous_energy = 0;
    T.new_frame_pitch_idx = 0; T.current_pitch = 0;
    T.zpar = T.uv_zpar = false;
    memset(T.new_frame_k_idx, 0, sizeof T.new_frame_k_idx);
    memset(T.current_k, 0, sizeof T.current_k);
    T.inhibit = true;
    T.subcycle = T.c_variant_rate = 0; T.pitch_count = 0; T.PC = 0;
    T.subc_reload = 1;                      // FORCE_SUBC_RELOAD
    T.OLDE = T.OLDP = true;
    T.IP = 0;                               // reload_table[0]
    T.RNG = 0x1FFF;
    memset(T.u, 0, sizeof T.u);
    memset(T.x, 0, sizeof T.x);
    T.schedule_dummy_read = false;          // perform_dummy_read: nessuna VSM
}

// produce i campioni fino a `t` (quelli che COMINCIANO prima di t)
static void sw_tms_update(uint64_t t)
{
    SwTms &T = sw->tms;
    while (T.n * SW_TMS_CYC < t) {
        int16_t s;
        SW_CRONO(5, sw_tms_process_one(&s));
        T.buf[T.n & 255] = s;
        T.n++;
    }
}

static void sw_tms_data_write(int data)
{
    SwTms &T = sw->tms;
    const bool old_buffer_low = T.buffer_low;
    if (T.DDIS) {
        if (T.fifo_count < SW_TMS_FIFO) {
            T.fifo[T.fifo_tail] = (uint8_t)data;
            T.fifo_tail = (T.fifo_tail + 1) % SW_TMS_FIFO;
            T.fifo_count++;
            sw_tms_update_fifo_status_and_ints();
            if ((!T.SPEN) && (old_buffer_low && (!T.buffer_low))) {
                T.zpar = true; T.uv_zpar = true; T.OLDE = true; T.OLDP = true;
                T.SPEN = true;
                T.TALK = true;                // FAST_START_HACK
                T.new_frame_energy_idx = 0;
                T.new_frame_pitch_idx = 0;
                for (int i = 0; i < 4; i++)  T.new_frame_k_idx[i] = 0;
                for (int i = 4; i < 7; i++)  T.new_frame_k_idx[i] = 0xF;
                for (int i = 7; i < 10; i++) T.new_frame_k_idx[i] = 0x7;
            }
        }
        T.data_latched = false;
    } else {
        sw_tms_process_command((uint8_t)data);
    }
    if (!T.data_latched) T.io_ready = true;
}

static uint8_t sw_tms_status_read(bool clear_int)
{
    SwTms &T = sw->tms;
    if (T.RDB_flag) { T.RDB_flag = false; return T.read_byte_register; }
    (void)clear_int;                        // il piedino /INT non e' collegato
    return (uint8_t)((sw_tms_talk_status() << 7) | (T.buffer_low << 6) | (T.buffer_empty << 5));
}

static void sw_tms_update_fifo_status_and_ints(void)
{
    SwTms &T = sw->tms;
    T.ready_pin = T.io_ready;               // update_ready_state
    if (T.fifo_count <= 8) {
        if (!T.buffer_low) { T.buffer_low = true; T.irq_pin = true; }
    } else T.buffer_low = false;
    if (T.fifo_count == 0) {
        if (!T.buffer_empty) { T.buffer_empty = true; T.irq_pin = true; }
        if (T.DDIS) { if (T.SPEN) SW_SPIA_VUOTO(); T.TALK = T.SPEN = false; }
    } else T.buffer_empty = false;
    if (T.previous_talk_status && !sw_tms_talk_status()) {
        T.irq_pin = true;
        T.DDIS = false;
        T.previous_talk_status = false;
        if (T.command_register != SW_TMS_NOCOMMAND) {
            sw_tms_process_command(T.command_register);
            if (T.data_latched) { T.timer_on = true; T.timer_at = sw->tms.n * SW_TMS_CYC + SW_TMS_WS_CYC; }
            else T.io_ready = true;
            T.ready_pin = T.io_ready;
        }
    }
    T.previous_talk_status = sw_tms_talk_status();
    if (T.rs_ws == 0x01 && !T.RDB_flag) T.read_latch = sw_tms_status_read(false);
}

static int sw_tms_read_bits(int count)
{
    SwTms &T = sw->tms;
    int val = 0;
    if (T.DDIS) {
        while (count--) {
            val = (val << 1) | ((T.fifo[T.fifo_head] >> T.fifo_bits_taken) & 1);
            T.fifo_bits_taken++;
            if (T.fifo_bits_taken >= 8) {
                T.fifo_count--;
                T.fifo[T.fifo_head] = 0;
                T.fifo_head = (T.fifo_head + 1) % SW_TMS_FIFO;
                T.fifo_bits_taken = 0;
                sw_tms_update_fifo_status_and_ints();
            }
        }
    } else {
        val = (1 << count) - 1;             // nessuna VSM: l'ingresso flotta alto
    }
    return val;
}

static void sw_tms_process_command(uint8_t cmd)
{
    SwTms &T = sw->tms;
    sw->n_tms_cmd++;
    T.command_register = cmd;
    switch (cmd & 0x70) {
    case 0x10:                              // read byte
        if (!sw_tms_talk_status()) {
            T.schedule_dummy_read = false;
            T.read_byte_register = (uint8_t)sw_tms_read_bits(8);
            T.RDB_flag = true;
            T.command_register = SW_TMS_NOCOMMAND;
        }
        break;
    case 0x00:
    case 0x20:                              // NOP sul TMS5220
        T.command_register = SW_TMS_NOCOMMAND;
        break;
    case 0x30:                              // read and branch
        if (!sw_tms_talk_status()) {
            T.RDB_flag = false;
            T.schedule_dummy_read = false;
            T.command_register = SW_TMS_NOCOMMAND;
        }
        break;
    case 0x40:                              // load address
        if (!sw_tms_talk_status()) {
            T.schedule_dummy_read = true;
            T.command_register = SW_TMS_NOCOMMAND;
        }
        break;
    case 0x50:                              // speak (VSM)
        T.schedule_dummy_read = false;
        T.SPEN = 1;
        T.TALK = 1;                         // FAST_START_HACK
        T.DDIS = false;
        T.zpar = true; T.uv_zpar = true; T.OLDE = true; T.OLDP = true;
        T.new_frame_energy_idx = 0; T.new_frame_pitch_idx = 0;
        for (int i = 0; i < 4; i++)  T.new_frame_k_idx[i] = 0;
        for (int i = 4; i < 7; i++)  T.new_frame_k_idx[i] = 0xF;
        for (int i = 7; i < 10; i++) T.new_frame_k_idx[i] = 0x7;
        T.command_register = SW_TMS_NOCOMMAND;
        break;
    case 0x60:                              // speak external
        memset(T.fifo, 0, sizeof T.fifo);
        T.fifo_head = T.fifo_tail = T.fifo_count = T.fifo_bits_taken = 0;
        T.DDIS = true;
        T.zpar = true; T.uv_zpar = true; T.OLDE = true; T.OLDP = true;
        T.new_frame_energy_idx = 0; T.new_frame_pitch_idx = 0;
        for (int i = 0; i < 4; i++)  T.new_frame_k_idx[i] = 0;
        for (int i = 4; i < 7; i++)  T.new_frame_k_idx[i] = 0xF;
        for (int i = 7; i < 10; i++) T.new_frame_k_idx[i] = 0x7;
        T.RDB_flag = false;
        T.command_register = SW_TMS_NOCOMMAND;
        break;
    case 0x70:                              // reset
        T.schedule_dummy_read = false;
        sw_tms_device_reset();              // device_t::reset()
        T.command_register = SW_TMS_NOCOMMAND;
        break;
    }
    sw_tms_update_fifo_status_and_ints();
}

static void sw_tms_parse_frame(void)
{
    SwTms &T = sw->tms;
    int i, rep_flag;
    T.uv_zpar = T.zpar = 0;
    T.IP = 0;                               // reload_table[c_variant_rate & 3], tasso fisso
    sw_tms_update_fifo_status_and_ints();
    if (T.DDIS && T.buffer_empty) return;
    T.new_frame_energy_idx = (uint8_t)sw_tms_read_bits(TMSC->energy_bits);
    sw_tms_update_fifo_status_and_ints();
    if (T.DDIS && T.buffer_empty) return;
    if ((T.new_frame_energy_idx == 0) || (T.new_frame_energy_idx == 15)) return;
    rep_flag = sw_tms_read_bits(1);
    T.new_frame_pitch_idx = (uint8_t)sw_tms_read_bits(TMSC->pitch_bits);
    T.uv_zpar = (T.new_frame_pitch_idx == 0);
    sw_tms_update_fifo_status_and_ints();
    if (T.DDIS && T.buffer_empty) return;
    if (rep_flag) return;
    for (i = 0; i < 4; i++) {
        T.new_frame_k_idx[i] = (uint8_t)sw_tms_read_bits(TMSC->kbits[i]);
        sw_tms_update_fifo_status_and_ints();
        if (T.DDIS && T.buffer_empty) return;
    }
    if (T.new_frame_pitch_idx == 0) return;
    for (i = 4; i < TMSC->num_k; i++) {
        T.new_frame_k_idx[i] = (uint8_t)sw_tms_read_bits(TMSC->kbits[i]);
        sw_tms_update_fifo_status_and_ints();
        if (T.DDIS && T.buffer_empty) return;
    }
}

static inline int32_t sw_tms_mm(int32_t a, int32_t b)
{
    while (a > 511) { a -= 1024; }
    while (a < -512) { a += 1024; }
    while (b > 16383) { b -= 32768; }
    while (b < -16384) { b += 32768; }
    return (a * b) >> 9;
}

static int32_t sw_tms_lattice(void)
{
    SwTms &T = sw->tms;
    T.u[10] = sw_tms_mm(T.previous_energy, (T.excitation_data << 6));
    T.u[9] = T.u[10] - sw_tms_mm(T.current_k[9], T.x[9]);
    T.u[8] = T.u[9] - sw_tms_mm(T.current_k[8], T.x[8]);
    T.u[7] = T.u[8] - sw_tms_mm(T.current_k[7], T.x[7]);
    T.u[6] = T.u[7] - sw_tms_mm(T.current_k[6], T.x[6]);
    T.u[5] = T.u[6] - sw_tms_mm(T.current_k[5], T.x[5]);
    T.u[4] = T.u[5] - sw_tms_mm(T.current_k[4], T.x[4]);
    T.u[3] = T.u[4] - sw_tms_mm(T.current_k[3], T.x[3]);
    T.u[2] = T.u[3] - sw_tms_mm(T.current_k[2], T.x[2]);
    T.u[1] = T.u[2] - sw_tms_mm(T.current_k[1], T.x[1]);
    T.u[0] = T.u[1] - sw_tms_mm(T.current_k[0], T.x[0]);
    T.x[9] = T.x[8] + sw_tms_mm(T.current_k[8], T.u[8]);
    T.x[8] = T.x[7] + sw_tms_mm(T.current_k[7], T.u[7]);
    T.x[7] = T.x[6] + sw_tms_mm(T.current_k[6], T.u[6]);
    T.x[6] = T.x[5] + sw_tms_mm(T.current_k[5], T.u[5]);
    T.x[5] = T.x[4] + sw_tms_mm(T.current_k[4], T.u[4]);
    T.x[4] = T.x[3] + sw_tms_mm(T.current_k[3], T.u[3]);
    T.x[3] = T.x[2] + sw_tms_mm(T.current_k[2], T.u[2]);
    T.x[2] = T.x[1] + sw_tms_mm(T.current_k[1], T.u[1]);
    T.x[1] = T.x[0] + sw_tms_mm(T.current_k[0], T.u[0]);
    T.x[0] = T.u[0];
    T.previous_energy = (uint16_t)T.current_energy;
    return T.u[0];
}

static int16_t sw_tms_clip_analog(int16_t cliptemp)
{
    if (cliptemp > 2047) cliptemp = 2047;
    else if (cliptemp < -2048) cliptemp = -2048;
    cliptemp &= ~0xF;
    return (int16_t)((cliptemp << 4) | ((cliptemp & 0x7F0) >> 3) | ((cliptemp & 0x400) >> 10));
}

// process() di MAME per UN campione
static void sw_tms_process_one(int16_t *out)
{
    SwTms &T = sw->tms;
    if (T.TALKD) {
        if ((T.IP == 0) && (T.PC == 12) && (T.subcycle == 1)) {
            T.IP = 0;                       // reload_table[c_variant_rate & 3]
            sw_tms_parse_frame();
            if (T.new_frame_energy_idx == 0x0F) {          // new_frame_stop_flag
                SW_SPIA_STOP();
                T.TALK = T.SPEN = false;
                sw_tms_update_fifo_status_and_ints();
            }
            const bool old_uv = T.OLDP, new_uv = (T.new_frame_pitch_idx == 0);
            const bool old_si = T.OLDE, new_si = (T.new_frame_energy_idx == 0);
            if ((!old_uv && new_uv) || (old_uv && !new_uv) || (old_si && !new_si) || (old_uv && new_si))
                T.inhibit = true;
            else
                T.inhibit = false;
        } else {
            const int inhibit_state = (T.inhibit && (T.IP != 0)) ? 1 : 0;
            const int sh = TMSC->interp_coeff[T.IP];
            if (T.subcycle == 2) {
                switch (T.PC) {
                case 0:
                    if (T.IP == 0) T.pitch_zero = 0;
                    T.current_energy = (int16_t)((T.current_energy + (((TMSC->energytable[T.new_frame_energy_idx] - T.current_energy) * (1 - inhibit_state)) >> sh)) * (1 - T.zpar));
                    break;
                case 1:
                    T.current_pitch = (int16_t)((T.current_pitch + (((TMSC->pitchtable[T.new_frame_pitch_idx] - T.current_pitch) * (1 - inhibit_state)) >> sh)) * (1 - T.zpar));
                    break;
                case 2: case 3: case 4: case 5: case 6: case 7: case 8: case 9: case 10: case 11: {
                    const int k = T.PC - 2;
                    T.current_k[k] = (int16_t)((T.current_k[k] + (((TMSC->ktable[k][T.new_frame_k_idx[k]] - T.current_k[k]) * (1 - inhibit_state)) >> sh)) * (1 - ((k < 4) ? T.zpar : T.uv_zpar)));
                    break;
                }
                case 12:
                    break;
                }
            }
        }
        if (T.OLDP) {
            T.excitation_data = (T.RNG & 1) ? (int16_t)~0x3F : (int16_t)0x40;
        } else {
            T.excitation_data = (T.pitch_count >= 51) ? (int8_t)TMSC->chirptable[51]
                                                      : (int8_t)TMSC->chirptable[T.pitch_count];
        }
        for (int i = 0; i < 20; i++) {
            const int bitout = ((T.RNG >> 12) & 1) ^ ((T.RNG >> 3) & 1) ^ ((T.RNG >> 2) & 1) ^ ((T.RNG >> 0) & 1);
            T.RNG <<= 1;
            T.RNG |= bitout;
        }
        int32_t this_sample = sw_tms_lattice();
        while (this_sample > 16383) this_sample -= 32768;
        while (this_sample < -16384) this_sample += 32768;
        *out = sw_tms_clip_analog((int16_t)this_sample);
        T.subcycle++;
        if ((T.subcycle == 2) && (T.PC == 12)) {
            if ((T.IP == 7) && T.inhibit) T.pitch_zero = true;
            if (T.IP == 7) {
                T.OLDE = (T.new_frame_energy_idx == 0);
                T.OLDP = (T.new_frame_pitch_idx == 0);
                T.TALKD = T.TALK;
                sw_tms_update_fifo_status_and_ints();
                if ((!T.TALK) && T.SPEN) T.TALK = true;
            }
            T.subcycle = T.subc_reload;
            T.PC = 0;
            T.IP++;
            T.IP &= 0x7;
        } else if (T.subcycle == 3) {
            T.subcycle = T.subc_reload;
            T.PC++;
        }
        T.pitch_count++;
        if ((T.pitch_count >= T.current_pitch) || T.pitch_zero) T.pitch_count = 0;
        T.pitch_count &= 0x1FF;
    } else {
        T.subcycle++;
        if ((T.subcycle == 2) && (T.PC == 12)) {
            if (T.IP == 7) {
                T.TALKD = T.TALK;
                sw_tms_update_fifo_status_and_ints();
                if ((!T.TALK) && T.SPEN) T.TALK = true;
            }
            T.subcycle = T.subc_reload;
            T.PC = 0;
            T.IP++;
            T.IP &= 0x7;
        } else if (T.subcycle == 3) {
            T.subcycle = T.subc_reload;
            T.PC++;
        }
        *out = -1;
    }
}

// set_io_ready (il timer): `t` e' l'istante in cui scatta
static void sw_tms_set_io_ready(void)
{
    SwTms &T = sw->tms;
    switch (T.rs_ws) {
    case 0x02:
        if ((T.fifo_count >= SW_TMS_FIFO) && T.DDIS) {
            T.timer_on = true; T.timer_at += SW_TMS_WS_CYC;
            return;
        }
        if (T.command_register != SW_TMS_NOCOMMAND) {
            // registro dei comandi occupato: /READY resta basso, il dato resta nel latch
        } else {
            T.data_latched = false;
            sw->n_tms_w++;
            SW_SPIA_TMS(T.write_latch);
            sw_tms_data_write(T.write_latch);
        }
        break;
    case 0x01:
        T.read_latch = sw_tms_status_read(true);
        T.io_ready = true;
        break;
    default:
        T.io_ready = true;
        break;
    }
    T.ready_pin = T.io_ready;
}

// porta il chip all'istante `t`, facendo scattare il timer nel momento giusto
static void sw_tms_sync(uint64_t t)
{
    SwTms &T = sw->tms;
    while (T.timer_on && T.timer_at <= t) {
        sw_tms_update(T.timer_at);
        T.timer_on = false;
        sw_tms_set_io_ready();
    }
    sw_tms_update(t);
}

static void sw_tms_rsq_w(int state, uint64_t now)
{
    SwTms &T = sw->tms;
    T.true_timing = true;
    state &= 1;
    const uint8_t new_val = (uint8_t)((T.rs_ws & 0x01) | (state << 1));
    if (new_val == T.rs_ws) return;
    T.rs_ws = new_val;
    if (new_val == 0) return;               // illegale sul TMS5220
    if (new_val == 3) { T.read_latch = 0xff; return; }
    if (!state) {
        T.io_ready = false;
        T.ready_pin = false;
        T.timer_on = true; T.timer_at = now + SW_TMS_RS_CYC;
    }
}

static void sw_tms_wsq_w(int state, uint64_t now)
{
    SwTms &T = sw->tms;
    T.true_timing = true;
    state &= 1;
    const uint8_t new_val = (uint8_t)((T.rs_ws & 0x02) | (state << 0));
    if (new_val == T.rs_ws) return;
    T.rs_ws = new_val;
    if (new_val == 0) return;
    if (new_val == 3) { T.read_latch = 0xff; return; }
    if (!state) {
        T.io_ready = false;
        T.ready_pin = false;
        T.timer_on = true; T.timer_at = now + SW_TMS_WS_CYC;
    }
}

static void sw_tms_data_w(uint8_t data)
{
    SwTms &T = sw->tms;
    T.write_latch = data;
    T.data_latched = true;
    if (!T.true_timing) sw_tms_data_write(T.write_latch);
}

static uint8_t sw_tms_status_r(void)
{
    SwTms &T = sw->tms;
    if (!T.true_timing) return sw_tms_status_read(true);
    if (T.rs_ws == 0x01) return T.read_latch;
    return 0xff;
}

static int sw_tms_readyq_r(void)
{
    SwTms &T = sw->tms;
    bool ready;
    if (!T.true_timing) ready = ((T.fifo_count < SW_TMS_FIFO) || (!T.DDIS)) && T.io_ready;
    else ready = T.io_ready;
    return ready ? 0 : 1;
}

static void sw_tms_power_on(void)
{
    SwTms &T = sw->tms;
    memset(&T, 0, sizeof T);
    T.io_ready = true;                      // device_start
    T.true_timing = false;
    T.rs_ws = 0x03;
    T.write_latch = 0;
    sw_tms_device_reset();
}

// ============================================================================
// RIOT 6532 (mos6530.cpp)
// ============================================================================
static inline void sw_riot_update_irq(void)
{
    const SwRiot &R = sw->riot;
    sw->riot_irq = (R.ie_timer && R.irq_timer) || (R.ie_edge && R.irq_edge);
    if (sw->riot_irq) sw->n_snd_irq++;
}
// fa scattare le scadenze del timer fino a `t`
static void sw_riot_sync(uint64_t t)
{
    SwRiot &R = sw->riot;
    while (R.t_fine <= t) {
        if (R.contando) {
            R.timeout = R.t_fine;
            R.irq_timer = true;
            sw_riot_update_irq();
        }
        R.contando = false;                 // TIMER_SPINNING
        R.t_fine += 256;
    }
}
static uint8_t sw_riot_get_timer(uint64_t now)
{
    SwRiot &R = sw->riot;
    const uint8_t shift = R.contando ? R.timershift : 0;
    const int64_t remain = (int64_t)(R.t_fine - now);
    const uint8_t val = (uint8_t)(remain >> shift);
    return (remain & ((1 << shift) - 1)) ? val : (uint8_t)(val - 1);
}
static void sw_riot_timer_start(uint8_t data, uint64_t now)
{
    SwRiot &R = sw->riot;
    R.contando = true;
    R.t_fine = now + 1 + ((uint64_t)data << R.timershift);
    // la scadenza nuova puo' cadere DENTRO la fetta in corso: la si accorcia,
    // o l'IRQ arriverebbe in ritardo fino alla fine della fetta
    if (R.t_fine < sw->fine_fetta) sw->fine_fetta = R.t_fine;
}
// porta A: bit 0 /WS, bit 1 /RS (uscite), bit 2 /READY (ingresso), bit 4 = 1,
// bit 6 e 7 = i due latch «pending» (scritti da pa_bit_w)
static void sw_riot_update_pa(uint64_t now)
{
    SwRiot &R = sw->riot;
    const uint8_t data = (uint8_t)((R.pa_out & R.pa_ddr) | (R.pa_ddr ^ 0xff));
    sw_tms_sync(now);
    sw_tms_wsq_w(data & 1, now);
    sw_tms_rsq_w((data >> 1) & 1, now);
}
static void sw_riot_update_pb(uint64_t now)
{
    SwRiot &R = sw->riot;
    const uint8_t data = (uint8_t)((R.pb_out & R.pb_ddr) | (R.pb_ddr ^ 0xff));
    sw_tms_sync(now);
    sw_tms_data_w(data);
}
static void sw_riot_edge_detect(void)
{
    SwRiot &R = sw->riot;
    const uint8_t data = (uint8_t)((R.pa_out & R.pa_ddr) | (R.pa_in & ~R.pa_ddr));
    const uint8_t state = (data >> 7) & 1;
    if ((R.pa7 ^ state) && !(R.pa7_dir ^ state) && !R.irq_edge) {
        R.irq_edge = true;
        sw_riot_update_irq();
    }
    R.pa7 = state;
}
// pa_bit_w<N>: i latch scrivono qui il loro «pending»
static void sw_riot_pa_bit(int n, int state)
{
    SwRiot &R = sw->riot;
    R.pa_in = (uint8_t)((R.pa_in & ~(1 << n)) | ((state & 1) << n));
    sw_riot_edge_detect();
}
static uint8_t sw_riot_rd(int off, uint64_t now)
{
    SwRiot &R = sw->riot;
    sw_riot_sync(now);
    off &= 0x1f;
    switch (off & 7) {
    case 0: {                               // pa_data_r
        sw_tms_sync(now);
        uint8_t in = R.pa_in;
        in = (uint8_t)((in & ~0x04) | (sw_tms_readyq_r() << 2));
        in |= 0x10;                         // «not sound self test»
        return (uint8_t)((R.pa_out & R.pa_ddr) | (in & ~R.pa_ddr));
    }
    case 1: return R.pa_ddr;
    case 2: {                               // pb_data_r: lo stato del TMS
        sw_tms_sync(now);
        const uint8_t in = sw_tms_status_r();
        return (uint8_t)((R.pb_out & R.pb_ddr) | (in & ~R.pb_ddr));
    }
    case 3: return R.pb_ddr;
    }
    if ((off & 5) == 5) {                   // irq_r (0x05 mirror 0x1a)
        uint8_t data = 0;
        if (R.irq_timer) data |= 0x80;      // IRQ_TIMER
        if (R.irq_edge)  data |= 0x40;      // IRQ_EDGE
        if (R.irq_edge) { R.irq_edge = false; sw_riot_update_irq(); }
        return data;
    }
    // timer_r (0x04/0x0c mirror 0x12): bit 3 = IE
    const bool ie = (off & 8) != 0;
    const uint8_t data = sw_riot_get_timer(now);
    // «IRQ is not cleared when reading at the same time IRQ is raised»
    if (R.timeout < now) {
        R.irq_timer = false;
        if (!R.contando) sw_riot_timer_start(data, now);
    }
    R.ie_timer = ie;
    sw_riot_update_irq();
    return data;
}
static void sw_riot_wr(int off, uint8_t v, uint64_t now)
{
    SwRiot &R = sw->riot;
    sw_riot_sync(now);
    off &= 0x1f;
    switch (off & 7) {
    case 0: R.pa_out = v; sw_riot_update_pa(now); sw_riot_edge_detect(); return;
    case 1: R.pa_ddr = v; sw_riot_update_pa(now); sw_riot_edge_detect(); return;
    case 2: R.pb_out = v; sw_riot_update_pb(now); return;
    case 3: R.pb_ddr = v; sw_riot_update_pb(now); return;
    }
    if (off & 0x10) {                       // timer_w: 0x14-0x17 off, 0x1c-0x1f on
        static const uint8_t timershift[4] = { 0, 3, 6, 10 };
        R.timershift = timershift[off & 3];
        sw_riot_timer_start(v, now);
        R.irq_timer = false;
        R.ie_timer = (off & 8) != 0;
        sw_riot_update_irq();
    } else {                                // edge_w: 0x04-0x07 mirror 0x08
        R.pa7_dir = (uint8_t)(off & 1);
        R.ie_edge = (off & 2) != 0;
        sw_riot_update_irq();
    }
}
static void sw_riot_reset(uint64_t now)
{
    SwRiot &R = sw->riot;
    R.pa_out = 0; R.pa_ddr = 0; R.pb_out = 0; R.pb_ddr = 0;
    R.ie_timer = false; R.ie_edge = false; R.irq_edge = false; R.pa7_dir = 0;
    sw_riot_update_pa(now);
    sw_riot_update_pb(now);
    sw_riot_update_irq();
    sw_riot_edge_detect();
}
static void sw_riot_power_on(void)
{
    SwRiot &R = sw->riot;
    memset(&R, 0, sizeof R);
    R.pa_in = 0xff; R.pa7 = 1; R.pb_in = 0xff;
    R.timershift = 10;                      // device_start: conta da 256 << 10
    R.contando = true;
    R.t_fine = (uint64_t)256 << 10;
    R.timeout = 0;
}

// ============================================================================
// Math Box e divisore (starwars_m.cpp)
// ============================================================================
#define SWM_LAC       0x01
#define SWM_READ_ACC  0x02
#define SWM_M_HALT    0x04
#define SWM_INC_BIC   0x08
#define SWM_CLEAR_ACC 0x10
#define SWM_LDC       0x20
#define SWM_LDB       0x40
#define SWM_LDA       0x80

static void sw_mproc_init(void)
{
    const uint8_t *src = sw->mathprom;
    for (int cnt = 0; cnt < 1024; cnt++) {
        int val;
        val  = (src[0x0c00 + cnt]      ) & 0x000f;
        val |= (src[0x0800 + cnt] <<  4) & 0x00f0;
        val |= (src[0x0400 + cnt] <<  8) & 0x0f00;
        val |= (src[0x0000 + cnt] << 12) & 0xf000;
        sw->prom_str[cnt] = (uint8_t)((val >> 8) & 0x00ff);
        sw->prom_mas[cnt] = (uint8_t)(val & 0x007f);
        sw->prom_am[cnt]  = (uint8_t)((val >> 7) & 0x0001);
    }
}

static void sw_run_mproc(uint64_t now)
{
    int RAMWORD, MA_byte, tmp, MA, IP15_8, IP7, IP6_0;
    int M_STOP = 100000;
    int mptime = 0;
    uint8_t *mr = sw->mathram;
    sw->n_math++;
    while (M_STOP > 0) {
        mptime += 5;
        IP15_8 = sw->prom_str[sw->MPA];
        IP7    = sw->prom_am[sw->MPA];
        IP6_0  = sw->prom_mas[sw->MPA];
        if (IP7 == 0) MA = (IP6_0 & 3) | ((sw->BIC & 0x01ff) << 2);
        else          MA = IP6_0;
        MA_byte = MA << 1;
        RAMWORD = (mr[MA_byte + 1] & 0x00ff) | ((mr[MA_byte] & 0x00ff) << 8);
        if (IP15_8 & SWM_CLEAR_ACC) sw->ACC = 0;
        if (IP15_8 & SWM_LAC) sw->ACC = (int32_t)((uint32_t)RAMWORD << 16);
        if (IP15_8 & SWM_READ_ACC) {
            mr[MA_byte + 1] = (uint8_t)((sw->ACC >> 16) & 0xff);
            mr[MA_byte    ] = (uint8_t)((sw->ACC >> 24) & 0xff);
        }
        if (IP15_8 & SWM_M_HALT) M_STOP = 0;
        if (IP15_8 & SWM_INC_BIC) sw->BIC = (sw->BIC + 1) & 0x1ff;
        if (IP15_8 & SWM_LDC) {
            sw->C = (int16_t)RAMWORD;
            sw->ACC += (int32_t)((uint32_t)(((int32_t)(sw->A - sw->B) << 1) * sw->C) << 1);
            sw->A = (sw->A & 0x8000) ? (int16_t)0xffff : 0;
            sw->B = (sw->B & 0x8000) ? (int16_t)0xffff : 0;
            mptime += 33;
        }
        if (IP15_8 & SWM_LDB) sw->B = (int16_t)RAMWORD;
        if (IP15_8 & SWM_LDA) sw->A = (int16_t)RAMWORD;
        tmp = sw->MPA + 1;
        sw->MPA = (sw->MPA & 0x0300) | (tmp & 0x00ff);
        M_STOP--;
    }
    // math_run = 1 fino a mptime clock MASTER da adesso
    sw->math_fine8 = now * 8 + (uint64_t)mptime;
}

static void sw_math_w(int offset, uint8_t data, uint64_t now)
{
    switch (offset) {
    case 0: sw->MPA = data << 2; sw_run_mproc(now); break;
    case 1: sw->BIC = (sw->BIC & 0x00ff) | ((data & 0x01) << 8); break;
    case 2: sw->BIC = (sw->BIC & 0x0100) | data; break;
    case 4:
        sw->divisor = (uint16_t)((sw->divisor & 0x00ff) | (data << 8));
        sw->dvd_shift = sw->dividend;
        sw->quotient_shift = 0;
        break;
    case 5:
        // il divisore parte con la scrittura del byte BASSO: il 6809 scrive
        // prima l'alto e poi il basso (WRITE16 del core: alto, poi basso)
        sw->divisor = (uint16_t)((sw->divisor & 0xff00) | data);
        for (int i = 1; i < 16; i++) {
            sw->quotient_shift <<= 1;
            if (((int32_t)sw->dvd_shift + (sw->divisor ^ 0xffff) + 1) & 0x10000) {
                sw->quotient_shift |= 1;
                sw->dvd_shift = (uint16_t)((sw->dvd_shift + (sw->divisor ^ 0xffff) + 1) << 1);
            } else {
                sw->dvd_shift <<= 1;
            }
        }
        break;
    case 6: sw->dividend = (uint16_t)((sw->dividend & 0x00ff) | (data << 8)); break;
    case 7: sw->dividend = (uint16_t)((sw->dividend & 0xff00) | data); break;
    default: break;
    }
}

// ============================================================================
// AVG (avgdvg.cpp, avg_device + avg_starwars_device)
// ============================================================================
#define AVG_XCENTER (((SW_VIS_W - 1) / 2) << 16)   // ((250 - 0) / 2) << 16
#define AVG_YCENTER (((SW_VIS_H - 1) / 2) << 16)   // ((280 - 0) / 2) << 16

static inline uint8_t sw_avg_leggi(uint16_t a)
{
    // update_databus: lo spazio della CPU principale, senza effetti collaterali
    if (a < 0x3000) return sw->ram[a];
    if (a < 0x4000) return sw->vrom[a - 0x3000];
    if (a >= 0x4800 && a < 0x5000) return sw->ram48[a - 0x4800];
    if (a >= 0x5000 && a < 0x6000) return sw->mathram[a - 0x5000];
    if (a >= 0x6000 && a < 0x8000) return sw->main_rom[(sw->banco ? 0xA000 : 0x0000) + (a - 0x6000)];
    if (a >= 0x8000) return sw->main_rom[0x2000 + (a - 0x8000)];
    return 0;
}

static inline void sw_vg_add_point_buf(int x, int y, int color, int intensity)
{
    SwAvg &V = sw->avg;
    if (V.nvect < SW_MAXVECT) {
        SwVg &p = sw->vectbuf[V.nvect];
        p.x = x; p.y = y; p.color = (uint8_t)color; p.intensity = (uint8_t)intensity;
        V.nvect++;
    }
}

// vector_device::clear_list
static inline void sw_lista_svuota(void) { sw->nlista = 0; sw->lista_nuova = true; }

// colore della traccia: color111 x intensita' (la miscela ADD di MAME), RGB565
static inline uint16_t sw_col565(int color, int intensity)
{
    const int i5 = intensity >> 3, i6 = intensity >> 2;
    return (uint16_t)(((color & 4) ? (i5 << 11) : 0) | ((color & 2) ? (i6 << 5) : 0) | ((color & 1) ? i5 : 0));
}

// vg_flush + vector_device::add_point (le coppie {inizio, intensita' 0} e
// {fine, intensita'}): la lista contiene i SEGMENTI gia' nelle coordinate del
// quadro 800x600. Star Wars non usa vg_add_clip (solo Major Havoc e Battlezone).
static void sw_vg_flush(void)
{
    SwAvg &V = sw->avg;
    if (V.nvect > 0) {
        int xs = sw->vectbuf[0].x, ys = sw->vectbuf[0].y;
        for (int i = 0; i < V.nvect; i++) {
            const SwVg &p = sw->vectbuf[i];
            const int x0 = xs, y0 = ys, x1 = p.x, y1 = p.y;
            xs = p.x; ys = p.y;
            if (p.intensity == 0) continue;               // movimento a fascio spento
            if (sw->nlista >= SW_MAXSEG) continue;        // MAX_POINTS
            SwSeg &s = sw->lista[sw->nlista++];
            s.x0 = (int16_t)(((int64_t)x0 * GW) / ((int64_t)SW_VIS_W << 16));
            s.y0 = (int16_t)(((int64_t)y0 * GH) / ((int64_t)SW_VIS_H << 16));
            s.x1 = (int16_t)(((int64_t)x1 * GW) / ((int64_t)SW_VIS_W << 16));
            s.y1 = (int16_t)(((int64_t)y1 * GH) / ((int64_t)SW_VIS_H << 16));
            s.col = sw_col565(p.color, p.intensity);
        }
    }
    V.nvect = 0;
    sw->lista_nuova = true;
}

static inline uint8_t sw_avg_state_addr(void)
{
    const SwAvg &V = sw->avg;
    return (uint8_t)((((V.state_latch >> 4) ^ 1) << 7) | (V.op << 4) | (V.state_latch & 0xf));
}

#define AOP0() (V.op & 1)
#define AOP1() ((V.op >> 1) & 1)
#define AOP2() ((V.op >> 2) & 1)

static int sw_avg_handler(int h)
{
    SwAvg &V = sw->avg;
    switch (h) {
    case 0:                                 // avg_latch0
        V.dvy = (uint16_t)((V.dvy & 0x1f00) | V.data);
        V.pc++;
        return 0;
    case 1:                                 // avg_latch1
        V.dvy12 = (V.data >> 4) & 1;
        V.op = (uint8_t)(V.data >> 5);
        V.int_latch = 0;
        V.dvy = (uint16_t)((V.dvy12 << 12) | ((V.data & 0xf) << 8));
        V.dvx = 0;
        V.pc++;
        return 0;
    case 2:                                 // avg_latch2
        V.dvx = (uint16_t)((V.dvx & 0x1f00) | V.data);
        V.pc++;
        return 0;
    case 3:                                 // avg_latch3
        V.int_latch = (uint8_t)(V.data >> 4);
        V.dvx = (uint16_t)(((V.int_latch & 1) << 12) | ((V.data & 0xf) << 8) | (V.dvx & 0xff));
        V.pc++;
        return 0;
    case 4:                                 // avg_strobe0
        if (AOP0()) {
            V.stack[V.sp & 3] = V.pc;
        } else {
            int i = 0;
            while ((((V.dvy ^ (V.dvy << 1)) & 0x1000) == 0)
                   && (((V.dvx ^ (V.dvx << 1)) & 0x1000) == 0)
                   && (i++ < 16)) {
                V.dvy = (uint16_t)((V.dvy & 0x1000) | ((V.dvy << 1) & 0x1fff));
                V.dvx = (uint16_t)((V.dvx & 0x1000) | ((V.dvx << 1) & 0x1fff));
                V.timer >>= 1;
                V.timer |= (uint16_t)(0x4000 | (AOP1() << 7));
            }
            if (AOP1()) V.timer &= 0xff;
        }
        return 0;
    case 5:                                 // avg_strobe1
        if (!AOP2()) {
            for (int i = V.bin_scale; i > 0; i--) {
                V.timer >>= 1;
                V.timer |= (uint16_t)(0x4000 | (AOP1() << 7));
            }
            if (AOP1()) V.timer &= 0xff;
        }
        if (AOP2()) {                       // avg_common_strobe1
            if (AOP1()) V.sp = (V.sp - 1) & 0xf;
            else        V.sp = (V.sp + 1) & 0xf;
        }
        return 0;
    case 6:                                 // starwars_strobe2
        if (!AOP2() && !V.dvy12) {
            V.intensity = (uint8_t)(V.dvy & 0xff);
            V.color = (uint8_t)((V.dvy >> 8) & 0xf);
        }
        // avg_common_strobe2
        if (AOP2()) {
            if (AOP0()) {
                V.pc = (uint16_t)(V.dvy << 1);
                if (V.dvy == 0) {           // salto a 0: clear_list + vg_flush
                    sw_lista_svuota();
                    sw_vg_flush();
                }
            } else {
                V.pc = V.stack[V.sp & 3];
            }
        } else {
            if (V.dvy12) {
                V.scale = (uint8_t)(V.dvy & 0xff);
                V.bin_scale = (uint8_t)((V.dvy >> 8) & 7);
            }
        }
        return 0;
    case 7: {                               // starwars_strobe3
        int cycles = 0;
        V.halt = AOP0();                    // avg_common_strobe3
        if (!AOP0() && !AOP2()) {
            if (AOP1()) cycles = 0x100 - (V.timer & 0xff);
            else        cycles = 0x8000 - V.timer;
            V.timer = 0;
            V.xpos += ((((V.dvx >> 3) ^ V.xdac_xor) - 0x200) * cycles * (V.scale ^ 0xff)) >> 4;
            V.ypos -= ((((V.dvy >> 3) ^ V.ydac_xor) - 0x200) * cycles * (V.scale ^ 0xff)) >> 4;
        }
        if (AOP2()) {
            cycles = 0x8000 - V.timer;
            V.timer = 0;
            V.xpos = AVG_XCENTER;
            V.ypos = AVG_YCENTER;
            sw_vg_add_point_buf(V.xpos, V.ypos, 0, 0);
        }
        if (!AOP0() && !AOP2()) {
            // DAC dell'intensita': 12k / 24k / 47k (rete a somma di correnti)
            const float DAC_FS = 1.0f + 0.5f + (12000.0f / 47000.0f);
            const float dac = ((V.int_latch >> 3) & 1) * 1.0f
                            + ((V.int_latch >> 2) & 1) * 0.5f
                            + ((V.int_latch >> 1) & 1) * (12000.0f / 47000.0f);
            const int intensity = (int)((dac / DAC_FS) * V.intensity + 0.5f);
            sw_vg_add_point_buf(V.xpos, V.ypos, V.color & 7, intensity);
        }
        return cycles;
    }
    }
    return 0;
}

// run_state_machine: una fetta da VGSLICE clock MASTER che comincia a `t8`
static void sw_avg_fetta(uint64_t t8)
{
    SwAvg &V = sw->avg;
    int cycles = 0;
    while (cycles < SW_VGSLICE) {
        V.state_latch = (uint8_t)((V.state_latch & 0x10) | (sw->avgprom[sw_avg_state_addr()] & 0xf));
        if (V.state_latch & 8) {            // ST3
            V.data = sw_avg_leggi(V.pc);    // starwars_data: m_membase + m_pc
            cycles += sw_avg_handler(V.state_latch & 7);
        }
        if (V.halt && !(V.state_latch & 0x10)) {
            V.halt_pend = true;
            V.halt_at8 = t8 + (uint64_t)cycles;
        }
        V.state_latch = (uint8_t)((V.halt << 4) | (V.state_latch & 0xf));
        cycles += 8;
        // ⭐ In HALT la PROM porta OGNI stato allo 0, che non ha ST3: da qui la
        // macchina gira a vuoto senza toccare niente (verificato sulla PROM:
        // le 128 voci con il bit 7 dell'indirizzo a 0 valgono tutte 0). MAME
        // continua a farla girare; qui ci si ferma fino al prossimo GO/RESET.
        if (V.halt && V.state_latch == 0x10) { V.attiva = false; return; }
    }
    V.prossima8 = t8 + (uint64_t)cycles;
}

// porta l'AVG all'istante `t` (cicli CPU): fette e timer dell'HALT in ordine di tempo
static void sw_avg_sync(uint64_t t)
{
    SwAvg &V = sw->avg;
    const uint64_t t8 = t * 8;
    for (;;) {
        const uint64_t a = V.attiva ? V.prossima8 : ~(uint64_t)0;
        const uint64_t h = V.halt_pend ? V.halt_at8 : ~(uint64_t)0;
        const uint64_t m = a < h ? a : h;
        if (m > t8) break;
        if (h <= a) { V.halt_pend = false; V.halt = 1; V.sync_halt = 1; }   // vg_set_halt(1)
        else sw_avg_fetta(a);
    }
}

// ⛔ Un GO/RESET a meta' fetta programma la prossima fetta dell'AVG (e il suo
// HALT) DENTRO la fetta delle CPU in corso: se la CPU andasse avanti fino al
// vecchio confine, potrebbe riscrivere la RAM vettoriale PRIMA che l'AVG la
// legga all'istante giusto. La fetta si accorcia (trovato dal banco: senza,
// il parcheggio della Math Box cambiava l'impronta, perche' era il TST del
// ciclo d'attesa a sincronizzare l'AVG «per caso» all'istante giusto).
static inline void sw_avg_accorcia(void)
{
    const SwAvg &V = sw->avg;
    if (V.attiva)    { const uint64_t a = (V.prossima8 + 7) / 8; if (a < sw->fine_fetta) sw->fine_fetta = a; }
    if (V.halt_pend) { const uint64_t h = (V.halt_at8 + 7) / 8;  if (h < sw->fine_fetta) sw->fine_fetta = h; }
}

static void sw_avg_go(uint64_t now)
{
    SwAvg &V = sw->avg;
    sw_avg_sync(now);
    sw->n_go++;
    V.pc = 0; V.sp = 0;                     // avg_vggo
    if (V.sync_halt && (V.nvect > 10)) sw_lista_svuota();
    sw_vg_flush();
    V.halt = 0; V.sync_halt = 0;            // vg_set_halt(0)
    V.attiva = true;
    sw_avg_fetta(now * 8);                  // m_vg_run_timer->adjust(attotime::zero)
    sw_avg_accorcia();
}

static void sw_avg_reset(uint64_t now)
{
    SwAvg &V = sw->avg;
    sw_avg_sync(now);
    V.state_latch = 0; V.bin_scale = 0; V.scale = 0; V.color = 0;   // avg_vgrst
    V.halt = 1; V.sync_halt = 1;            // vg_set_halt(1)
    if (!V.attiva) { V.attiva = true; V.prossima8 = now * 8; }
    sw_avg_accorcia();
}

static void sw_avg_power_on(void)
{
    SwAvg &V = sw->avg;
    memset(&V, 0, sizeof V);
    V.xdac_xor = 0x200; V.ydac_xor = 0x200;
    V.attiva = true; V.prossima8 = 0;       // il timer della macchina a stati gira dall'avvio
}

// ============================================================================
// Ingressi
// ============================================================================
static uint8_t sw_in1(uint64_t now)
{
    sw_avg_sync(now);
    uint8_t v = sw->in1 & 0x3f;
    if (sw->avg.sync_halt) v |= 0x40;                         // VG_HALT (done_r)
    if (now * 8 < sw->math_fine8) v |= 0x80;                  // MATH_RUN
    return v;
}

static uint8_t sw_adc_r(uint64_t now)
{
    // la conversione campiona l'ingresso 2 clock ADC (4 cicli) dopo lo start
    if (sw->adc_pend && now >= sw->adc_t + 4) {
        sw->adc_sar = sw->cloche[sw->adc_addr < 3 ? sw->adc_addr : 2];
        sw->adc_pend = false;
    }
    return sw->adc_sar;
}

// ============================================================================
// Bus della CPU principale (main_map)
// ============================================================================
static void sw_soft_reset(void);
static void sw_outlatch_w(int bit, int st)
{
    const uint8_t prima = sw->outlatch;
    if (st) sw->outlatch |= (uint8_t)(1 << bit); else sw->outlatch &= (uint8_t)~(1 << bit);
    if (prima == sw->outlatch) return;
    switch (bit) {
    case 4: sw->banco = (uint8_t)st; break;                    // bank switch
    case 7: {                                                  // recall_w -> recall(!state)
        const bool r = !st;
        if (r && !sw->nv_recall) memcpy(sw->nv_sram, sw->nv_e2, 256);
        sw->nv_recall = r;
        break;
    }
    default: break;                                            // contamonete, LED, PRNG
    }
}

static uint8_t sw_main_rd(uint16_t a)
{
    const uint64_t now = sw_now_main();
    if (a < 0x3000) return sw->ram[a];
    if (a < 0x4000) return sw->vrom[a - 0x3000];
    if (a >= 0x8000) return sw->main_rom[0x2000 + (a - 0x8000)];
    if (a >= 0x6000) return sw->main_rom[(sw->banco ? 0xA000 : 0x0000) + (a - 0x6000)];
    if (a >= 0x5000) return sw->mathram[a - 0x5000];
    if (a >= 0x4800) return sw->ram48[a - 0x4800];
    if (a >= 0x4300 && a < 0x4320) return sw->in0;
    if (a >= 0x4320 && a < 0x4340) return sw_in1(now);
    if (a >= 0x4340 && a < 0x4360) return SW_DSW0;
    if (a >= 0x4360 && a < 0x4380) return SW_DSW1;
    if (a >= 0x4380 && a < 0x43a0) return sw_adc_r(now);
    if (a == 0x4400) { sw->mainlatch_pend = false; sw_riot_pa_bit(6, 0); return sw->mainlatch; }
    if (a == 0x4401) return (uint8_t)((sw->soundlatch_pend << 7) | (sw->mainlatch_pend << 6));
    if (a >= 0x4500 && a < 0x4600) return (uint8_t)(sw->nv_sram[a & 0xff] & 0x0f);
    if (a == 0x4700) return (uint8_t)((sw->quotient_shift & 0xff00) >> 8);
    if (a == 0x4701) return (uint8_t)(sw->quotient_shift & 0x00ff);
    if (a == 0x4703) {                                         // il PRNG (MAME: machine().rand())
        uint32_t x = sw->prng; x ^= x << 13; x ^= x >> 17; x ^= x << 5; sw->prng = x;
        return (uint8_t)(x >> 8);
    }
    return 0;
}

static void sw_main_wr(uint16_t a, uint8_t v)
{
    const uint64_t now = sw_now_main();
    if (a < 0x3000) { sw->ram[a] = v; return; }
    if (a >= 0x4800 && a < 0x5000) { sw->ram48[a - 0x4800] = v; return; }
    if (a >= 0x5000 && a < 0x6000) { sw->mathram[a - 0x5000] = v; return; }
    if (a < 0x4400 || a >= 0x4800) return;
    if (a == 0x4400) {                                         // soundlatch
        // generic_latch_8::write fa synchronize(): la fetta della CPU principale
        // finisce QUI, la CPU del suono la raggiunge, e solo allora il latch
        // cambia (sw_run_frame, a inizio della fetta dopo). Cosi' il suono non
        // lo vede «in anticipo».
        sw->sl_da_scrivere = true;
        sw->sl_valore = v;
        if (now + 1 < sw->fine_fetta) sw->fine_fetta = now + 1;
        return;
    }
    if (a >= 0x4500 && a < 0x4600) { sw->nv_sram[a & 0xff] = v & 0x0f; return; }
    if (a >= 0x4600 && a < 0x4620) { sw_avg_go(now); return; }
    if (a >= 0x4620 && a < 0x4640) { sw_avg_reset(now); return; }
    if (a >= 0x4640 && a < 0x4660) { sw->wd_ultimo = now; return; }
    if (a >= 0x4660 && a < 0x4680) { sw->irq_main = false; return; }
    if (a >= 0x4680 && a < 0x46a0) { sw_outlatch_w(a & 7, (v >> 7) & 1); return; }
    if (a >= 0x46a0 && a < 0x46c0) {                           // nstore: store(0), store(1), store(0)
        memcpy(sw->nv_e2, sw->nv_sram, 256);
        return;
    }
    if (a >= 0x46c0 && a < 0x46c4) {                           // ADC: address_offset_start_w
        sw->adc_addr = (uint8_t)(a & 3);
        sw->adc_pend = true; sw->adc_t = now;
        return;
    }
    if (a == 0x46e0) {                                         // soundrst
        sw->soundlatch_pend = false; sw->mainlatch_pend = false;
        sw_riot_sync(now);
        sw_riot_pa_bit(7, 0); sw_riot_pa_bit(6, 0);
        m6809_reset(&sw->cpu_snd);
        return;
    }
    if (a >= 0x4700 && a < 0x4708) { sw_math_w(a & 7, v, now); return; }
}

// ============================================================================
// Bus della CPU del suono (sound_map)
// ============================================================================
static uint8_t sw_snd_rd(uint16_t a)
{
    const uint64_t now = sw_now_snd();
    if (a >= 0xc000) return sw->snd_rom[a - 0xc000];
    if (a >= 0x4000 && a < 0x8000) return sw->snd_rom[a - 0x4000];
    if (a >= 0x2000 && a < 0x2800) return sw->sram[a - 0x2000];
    if (a >= 0x1000 && a < 0x1080) return sw->riot.ram[a & 0x7f];
    if (a >= 0x1080 && a < 0x10a0) return sw_riot_rd(a & 0x1f, now);
    if (a >= 0x0800 && a < 0x1000) {                           // SIN
        sw->soundlatch_pend = false;
        sw_riot_sync(now);
        sw_riot_pa_bit(7, 0);
        return sw->soundlatch;
    }
    return 0;                                                  // $B000-$BFFF: regione vuota
}

static void sw_snd_wr(uint16_t a, uint8_t v)
{
    const uint64_t now = sw_now_snd();
    if (a >= 0x2000 && a < 0x2800) { sw->sram[a - 0x2000] = v; return; }
    if (a < 0x0800) {                                          // mainlatch
        sw->mainlatch = v;
        sw->mainlatch_pend = true;
        sw->stretto_fino = now + SW_QUANTO_PERF;               // perfect_quantum(100 us)
        sw_riot_sync(now);
        sw_riot_pa_bit(6, 1);
        return;
    }
    if (a >= 0x1000 && a < 0x1080) { sw->riot.ram[a & 0x7f] = v; return; }
    if (a >= 0x1080 && a < 0x10a0) { sw_riot_wr(a & 0x1f, v, now); return; }
    if (a >= 0x1800 && a < 0x1840) {                           // quad_pokeyn_w
        const int offset = a & 0x3f;
        const int pokey_num = (offset >> 3) & ~0x04;
        const int control = (offset & 0x20) >> 2;
        const int pokey_reg = (offset % 8) | control;
        sw_pokey_w(pokey_num, pokey_reg, v);
        return;
    }
}

static uint8_t sw_bus_rd(m6809_state *s, uint16_t a)
{
    return (s == &sw->cpu_snd) ? sw_snd_rd(a) : sw_main_rd(a);
}
static void sw_bus_wr(m6809_state *s, uint16_t a, uint8_t v)
{
    if (s == &sw->cpu_snd) sw_snd_wr(a, v); else sw_main_wr(a, v);
}
static const M6809Bus SW_BUS = { sw_bus_rd, sw_bus_wr, sw_bus_rd };

// ============================================================================
// Audio: il mix si chiude quando i QUATTRO POKEY e la voce sono arrivati
// ============================================================================
static void sw_audio_sync(uint64_t t)
{
    for (int c = 0; c < 4; c++) SW_CRONO(4, swk_run(&sw->pk[c], t));
    sw_tms_sync(t);
    uint64_t pronti = sw->pk[0].nsamp;
    for (int c = 1; c < 4; c++) if (sw->pk[c].nsamp < pronti) pronti = sw->pk[c].nsamp;
    const float k = 0.99608f;                    // passa-alto a 20 Hz: exp(-2*pi*20/32000)
    while (sw->mix_next < pronti) {
        // la voce, a 8.400 Hz, interpolata al centro del campione a 32 kHz
        const double tc = ((double)sw->mix_next + 0.5) * (189.0 / 4.0);
        const double u = tc / SW_TMS_CYC - 0.5;
        int64_t kk = (int64_t)floor(u);
        if (kk < 0) kk = 0;
        if ((uint64_t)(kk + 1) >= sw->tms.n) break;  // la voce non e' ancora li'
        const float f = (float)(u - (double)kk);
        const float v0 = sw->tms.buf[kk & 255], v1 = sw->tms.buf[(kk + 1) & 255];
        const float voce = (v0 + (v1 - v0) * f) * (1.0f / 32768.0f);
        float *p = &sw->mix[sw->mix_next & 1023];
        const float x = *p + 0.50f * voce;       // TMS5220 add_route(..., 0.50)
        *p = 0.0f;
        sw->hp_y = k * (sw->hp_y + x - sw->hp_x); sw->hp_x = x;
        int s = (int)(sw->hp_y * SW_GAIN);
        if (s > 32767) s = 32767;
        if (s < -32768) s = -32768;
        const uint32_t testa = sw->r_testa;
        if (testa - sw->r_coda < SW_RING) {
            const uint32_t c = testa % SW_RING;
            sw->ring[c * 2] = (int16_t)s;
            sw->ring[c * 2 + 1] = (int16_t)s;
            __sync_synchronize();
            sw->r_testa = testa + 1;
        } else sw->n_persi++;
        sw->mix_next++;
    }
}

// ============================================================================
// Ingressi del cabinato -> porte del gioco
// ============================================================================
static void sw_ingressi(void)
{
    const uint8_t b = bt_get_buttons();
    // gettone: un impulso di SW_COIN_QUADRI quadri sul fronte
    const bool coin = (b & B_COIN) != 0;
    if (coin && !sw->coin_prec) sw->coin_quadri = SW_COIN_QUADRI;
    sw->coin_prec = coin;
    uint8_t in0 = 0xDF;                     // tutti a riposo (attivi bassi), bit 5 non usato = 0
    if (sw->coin_quadri) { in0 &= (uint8_t)~0x02; sw->coin_quadri--; }   // COIN1
    // i quattro pulsanti della cloche: FIRE = i due grilletti, B = i due pollici
    uint8_t in1 = 0x37;                     // bit 0,1,3 non usati (0), 2/4/5 a riposo alti
    in1 &= (uint8_t)~0x08;
    if (b & B_FIRE)  { in0 &= (uint8_t)~0x80; in1 &= (uint8_t)~0x20; }   // BUTTON1, BUTTON2
    if (b & B_EXTRA) { in0 &= (uint8_t)~0x40; in1 &= (uint8_t)~0x10; }   // BUTTON4, BUTTON3
    sw->in0 = in0;
    sw->in1 = in1;

    // la cloche: posizione che resta dov'e' (SW_CLOCHE_RITORNO 0)
    int x = sw->cloche_x, y = sw->cloche_y;
    if (b & B_LEFT)       x -= SW_CLOCHE_PASSO;
    else if (b & B_RIGHT) x += SW_CLOCHE_PASSO;
    else if (x > 0) { x -= SW_CLOCHE_RITORNO; if (x < 0) x = 0; }
    else if (x < 0) { x += SW_CLOCHE_RITORNO; if (x > 0) x = 0; }
    // SU = mirino SU (l'utente lo vuole cosi', 09/10: era invertito come la cloche vera)
    if (b & B_UP)         y += SW_CLOCHE_PASSO;
    else if (b & B_DOWN)  y -= SW_CLOCHE_PASSO;
    else if (y > 0) { y -= SW_CLOCHE_RITORNO; if (y < 0) y = 0; }
    else if (y < 0) { y += SW_CLOCHE_RITORNO; if (y > 0) y = 0; }
    if (x < -128) x = -128;
    if (x > 127) x = 127;
    if (y < -128) y = -128;
    if (y > 127) y = 127;
    // mollata: la cloche si ferma dove sta il mirino, cosi' non «scivola» oltre
    if (SW_CLOCHE_RITORNO == 0) {
        if (!(b & (B_LEFT | B_RIGHT))) x = (sw->stima_x + 128) >> 8;
        if (!(b & (B_UP | B_DOWN)))    y = (sw->stima_y + 128) >> 8;
    }
    sw->stima_x += ((x << 8) - sw->stima_x) * SW_CLOCHE_INSEGUE / 256;
    sw->stima_y += ((y << 8) - sw->stima_y) * SW_CLOCHE_INSEGUE / 256;
    sw->cloche_x = x; sw->cloche_y = y;
    sw->cloche[0] = (uint8_t)(0x80 + y);    // STICKY: beccheggio
    sw->cloche[1] = (uint8_t)(0x80 + x);    // STICKX: imbardata
    sw->cloche[2] = 0;                      // spinta, non usata
}

// ============================================================================
// Un quadro di emulazione: 25.200 cicli a 1,512 MHz
// ============================================================================
static void sw_soft_reset(void)
{
    // watchdog -> reset di tutta la macchina, RAM intatta
    // ([[feedback_watchdog_fa_parte_dell_avvio]])
    sw->n_wd++;
    sw->irq_main = false;
    sw->MPA = sw->BIC = 0; sw->math_fine8 = 0;                 // machine_reset: mproc_reset
    sw->soundlatch_pend = sw->mainlatch_pend = false;          // gen_latch device_reset
    sw_riot_reset(sw->t);
    sw_riot_pa_bit(7, 0); sw_riot_pa_bit(6, 0);
    sw_tms_sync(sw->t);
    sw_tms_device_reset();
    sw->outlatch = 0; sw->banco = 0;
    m6809_reset(&sw->cpu_main);
    m6809_reset(&sw->cpu_snd);
    sw->wd_ultimo = sw->t;
}

// ============================================================================
// ⚡⚡ IL PARCHEGGIO DELLE ATTESE ([[feedback_ottimizzare_contando_accessi]]
// casi 7-9). L'istogramma dei PC del banco (60 s fra attract e partita) dice
// che le due CPU passano gran parte del tempo in QUATTRO cicli d'attesa,
// disassemblati dalla ROM:
//   main  $6005-$6011  LDX #0 / LDD #$F800 / LDA #$48 / TFR A,DP / LSR <$3D / BCC
//                      aspetta che l'IRQ metta a 1 il bit 0 di $483D   (~22% dei passi)
//   main  $6032-$6034  LDA <$3F / BMI       aspetta un flag in RAM      (~9%)
//   main  $CDBD-$CDC0  TST $4320 / BMI      aspetta la fine della MATH BOX (~11%)
//   suono $7D4C-$7D5E  LDA <$00 / CMPA #$3F / BNE / TFR DP,A / CMPA #$10 / BNE /
//                      LEAX -1,X / BEQ / LSR <$0B / BCC
//                      aspetta che l'IRQ del RIOT metta a 1 $100B      (~86%)
// Un giro intero di quei cicli, ripetuto, lascia i registri IDENTICI (salvo X
// nel ciclo del suono, che scende di uno a giro): si saltano i giri, avanzando
// il tempo di giro x numero di giri, finche' NIENTE puo' cambiare la condizione:
//   - l'IRQ non e' consegnabile (linea bassa o maschera I alzata) — e la linea
//     cambia solo ai confini della fetta, che finisce al prossimo evento;
//   - la cella attesa ha ancora il valore che fa ripetere il giro;
//   - per la Math Box: si saltano solo i giri che la leggerebbero ancora in corsa;
//   - per il suono: X non arriva a 0 (il ciclo ha un'uscita di sicurezza).
// Il giro si MISURA (tempo fra due passaggi consecutivi dalla testa), non si
// conta a mano. Provato sul banco con l'IMPRONTA di tutta la RAM e dei registri
// a ogni quadro + il WAV: IDENTICI con e senza (SW_NO_PARCHEGGIO).
// ============================================================================
#ifndef SW_ATTESE
#define SW_ATTESE 0xF                    // quali dei quattro cicli si parcheggiano (bit 0..3)
#endif
static inline bool sw_giro_noto(int i, uint16_t testa, uint16_t coda, uint16_t pc, uint16_t pc_prec, uint64_t t)
{
    if (pc != testa || !((SW_ATTESE >> i) & 1)) return false;
    const bool di_seguito = (pc_prec == coda) && sw->att[i].t_testa != 0;
    bool ok = false;
    if (di_seguito) {
        // ⚠️ un IRQ servito DENTRO un giro lo allunga: il giro vale solo se due
        // misure consecutive coincidono
        const uint32_t g = (uint32_t)(t - sw->att[i].t_testa);
        ok = (g == sw->att[i].giro) && g != 0;
        sw->att[i].giro = g;
    } else {
        sw->att[i].giro = 0;
    }
    sw->att[i].t_testa = t;
    return ok;
}

static void sw_parcheggia_main(uint16_t pc_prec, uint64_t tgt)
{
    m6809_state *c = &sw->cpu_main;
    const uint16_t pc = c->PC;
    const uint64_t t = sw->t_main;
    // ⛔ PRIMA si misura il giro (a ogni passaggio dalla testa), POI si decide se
    // saltare: con le uscite anticipate davanti, un passaggio che cadeva proprio
    // sul confine della fetta non aggiornava la misura, e il giro risultava
    // DOPPIO (20 invece di 10): si saltava un giro di troppo (trovato dal banco).
    int i = -1;
    if (sw_giro_noto(0, 0x6005, 0x6011, pc, pc_prec, t))      i = 0;
    else if (sw_giro_noto(1, 0x6032, 0x6034, pc, pc_prec, t)) i = 1;
    else if (sw_giro_noto(2, 0xCDBD, 0xCDC0, pc, pc_prec, t)) i = 2;
    if (i < 0) return;
    if (sw->irq_main && !(c->CC & M6809_CC_I)) return;          // l'IRQ entrerebbe subito
    if (tgt <= t) return;
    uint64_t k = 0;
    if (i == 0) {
        if (sw->banco != 0 || sw->ram48[0x3D] != 0) return;
        k = (tgt - t) / sw->att[0].giro;
    } else if (i == 1) {
        if (sw->banco != 0 || !(sw_avg_leggi((uint16_t)((c->DP << 8) | 0x3F)) & 0x80)) return;
        k = (tgt - t) / sw->att[1].giro;
    } else {
        // si saltano solo i giri il cui TST vedrebbe ancora MATH_RUN alto
        const uint64_t t8 = t * 8, g8 = (uint64_t)sw->att[2].giro * 8;
        if (sw->math_fine8 <= t8) return;
        const uint64_t in_corsa = (sw->math_fine8 - t8 + g8 - 1) / g8;
        k = (tgt - t) / sw->att[2].giro;
        if (in_corsa < k) k = in_corsa;
    }
    if (k == 0) return;
    sw->t_main = t + k * sw->att[i].giro;
    sw->att[i].t_testa = sw->t_main;
    sw->n_parcheggi++; sw->n_giri_saltati += (uint32_t)k;
}

static void sw_parcheggia_snd(uint16_t pc_prec, uint64_t tgt)
{
    m6809_state *c = &sw->cpu_snd;
    const uint64_t t = sw->t_snd;
    if (!sw_giro_noto(3, 0x7D4C, 0x7D5E, c->PC, pc_prec, t)) return;   // prima la misura
    if (sw->riot_irq && !(c->CC & M6809_CC_I)) return;
    if (tgt <= t) return;
    if (c->DP != 0x10 || sw->riot.ram[0x00] != 0x3F || sw->riot.ram[0x0B] != 0) return;
    uint64_t k = (tgt - t) / sw->att[3].giro;
    const uint16_t sicuri = (uint16_t)(c->X - 1);              // giri prima di quello in cui X arriva a 0
    if (k > sicuri) k = sicuri;
    if (k == 0) return;
    c->X = (uint16_t)(c->X - k);
    sw->t_snd = t + k * sw->att[3].giro;
    sw->att[3].t_testa = sw->t_snd;
    sw->n_parcheggi++; sw->n_giri_saltati += (uint32_t)k;
}

// le due CPU fino a sw->fine_fetta, che un evento programmato a meta' puo' accorciare
static void sw_esegui_fino(void)
{
    m6809_state *c = &sw->cpu_main;
    while (sw->t_main < sw->fine_fetta) {
        c->irq_pending = sw->irq_main;
        if (c->halted && !sw->irq_main) { sw->t_main = sw->fine_fetta; break; }
        const uint16_t pc_prec = c->PC;
        SW_CRONO(0, sw->t_main += (uint64_t)m6809_step(c));
#ifndef SW_NO_PARCHEGGIO
        sw_parcheggia_main(pc_prec, sw->fine_fetta);
#endif
    }
    c = &sw->cpu_snd;
    while (sw->t_snd < sw->fine_fetta) {
        c->irq_pending = sw->riot_irq;
        if (c->halted && !sw->riot_irq) { sw->t_snd = sw->fine_fetta; break; }
        const uint16_t pc_prec = c->PC;
        SW_CRONO(1, sw->t_snd += (uint64_t)m6809_step(c));
#ifndef SW_NO_PARCHEGGIO
        sw_parcheggia_snd(pc_prec, sw->fine_fetta);
#endif
    }
}

static void sw_run_frame(void)
{
    sw_ingressi();
    const uint64_t fine = sw->t + SW_CYC_QUADRO;
    while (sw->t < fine) {
        const uint64_t t = sw->t;
        // eventi dovuti
        while (sw->prox_irq <= t) { sw->irq_main = true; sw->n_irq_main++; sw->prox_irq += SW_IRQ_PERIODO; }
        if (t - sw->wd_ultimo >= SW_WD_PERIODO) sw_soft_reset();
        sw_riot_sync(t);
        SW_CRONO(2, sw_avg_sync(t));
        sw_tms_sync(t);
        if (sw->sl_da_scrivere) {          // il soundlatch scritto nella fetta appena chiusa
            sw->sl_da_scrivere = false;
            sw->soundlatch = sw->sl_valore;
            sw->soundlatch_pend = true;
            sw->n_cmd++;
            SW_SPIA_CMD(sw->sl_valore);
            sw_riot_pa_bit(7, 1);
            sw->stretto_fino = t + SW_QUANTO_PERF;                 // perfect_quantum(100 us)
        }
        // la fetta finisce al prossimo evento ([[feedback_sincronizza_solo_ai_contatti]])
        uint64_t tgt = t + ((t < sw->stretto_fino) ? SW_FETTA_STRETTA : SW_FETTA);
        if (tgt > fine) tgt = fine;
        if (sw->prox_irq < tgt) tgt = sw->prox_irq;
        if (sw->riot.t_fine < tgt) tgt = sw->riot.t_fine;
        if (sw->avg.attiva) { const uint64_t a = (sw->avg.prossima8 + 7) / 8; if (a < tgt) tgt = a; }
        if (sw->avg.halt_pend) { const uint64_t h = (sw->avg.halt_at8 + 7) / 8; if (h < tgt) tgt = h; }
        if (sw->tms.timer_on && sw->tms.timer_at < tgt) tgt = sw->tms.timer_at;
        if (tgt <= t) tgt = t + 1;
        sw->fine_fetta = tgt;
        sw_esegui_fino();
        sw->t = sw->fine_fetta > t ? sw->fine_fetta : t + 1;
    }
    SW_CRONO(3, sw_audio_sync(sw->t));
}

// ============================================================================
// Disegno: la lista dei segmenti nel quadro 800x600 (miscela ADD, come MAME)
// ============================================================================
static inline uint16_t sw_add565(uint16_t a, uint16_t b)
{
    uint32_t r = (uint32_t)(a & 0xF800) + (b & 0xF800); if (r > 0xF800) r = 0xF800;
    uint32_t g = (uint32_t)(a & 0x07E0) + (b & 0x07E0); if (g > 0x07E0) g = 0x07E0;
    uint32_t l = (uint32_t)(a & 0x001F) + (b & 0x001F); if (l > 0x001F) l = 0x001F;
    return (uint16_t)(r | g | l);
}

static inline void sw_punto(uint16_t *fb, int x, int y, uint16_t c)
{
    if ((unsigned)x < (unsigned)GW && (unsigned)y < (unsigned)GH) {
        uint16_t *p = fb + y * GW + x;
        *p = sw_add565(*p, c);
    }
}

// Cohen-Sutherland sul rettangolo del quadro (con un pixel di margine per lo spessore)
static bool sw_taglia(int &x0, int &y0, int &x1, int &y1)
{
    const int XM = 0, YM = 0, XX = GW - 1, YX = GH - 1;
    auto codice = [&](int x, int y) {
        int c = 0;
        if (x < XM) c |= 1; else if (x > XX) c |= 2;
        if (y < YM) c |= 4; else if (y > YX) c |= 8;
        return c;
    };
    int c0 = codice(x0, y0), c1 = codice(x1, y1);
    for (int giri = 0; giri < 8; giri++) {
        if (!(c0 | c1)) return true;
        if (c0 & c1) return false;
        const int co = c0 ? c0 : c1;
        int64_t x = 0, y = 0;
        const int64_t dx = x1 - x0, dy = y1 - y0;
        if (co & 8)      { y = YX; x = x0 + (dy ? dx * (YX - y0) / dy : 0); }
        else if (co & 4) { y = YM; x = x0 + (dy ? dx * (YM - y0) / dy : 0); }
        else if (co & 2) { x = XX; y = y0 + (dx ? dy * (XX - x0) / dx : 0); }
        else             { x = XM; y = y0 + (dx ? dy * (XM - x0) / dx : 0); }
        if (co == c0) { x0 = (int)x; y0 = (int)y; c0 = codice(x0, y0); }
        else          { x1 = (int)x; y1 = (int)y; c1 = codice(x1, y1); }
    }
    return false;
}

static inline void sw_spegni(uint16_t *fb, int x, int y)
{
    if ((unsigned)x < (unsigned)GW && (unsigned)y < (unsigned)GH) fb[y * GW + x] = 0;
}

// Bresenham. `cancella` = scrive 0 negli STESSI pixel che il disegno ha acceso
template <bool cancella>
static void sw_linea(uint16_t *fb, int x0, int y0, int x1, int y1, uint16_t c)
{
    if (!sw_taglia(x0, y0, x1, y1)) return;
    int dx = x1 - x0, dy = y1 - y0;
    const int sx = dx < 0 ? -1 : 1, sy = dy < 0 ? -1 : 1;
    dx = dx < 0 ? -dx : dx; dy = dy < 0 ? -dy : dy;
    if (dx >= dy) {
        int err = dx / 2;
        for (int i = 0; i <= dx; i++) {
            if (cancella) { sw_spegni(fb, x0, y0); if (SW_SPESSORE > 1) sw_spegni(fb, x0, y0 + 1); }
            else          { sw_punto(fb, x0, y0, c); if (SW_SPESSORE > 1) sw_punto(fb, x0, y0 + 1, c); }
            x0 += sx; err -= dy;
            if (err < 0) { y0 += sy; err += dx; }
        }
    } else {
        int err = dy / 2;
        for (int i = 0; i <= dy; i++) {
            if (cancella) { sw_spegni(fb, x0, y0); if (SW_SPESSORE > 1) sw_spegni(fb, x0 + 1, y0); }
            else          { sw_punto(fb, x0, y0, c); if (SW_SPESSORE > 1) sw_punto(fb, x0 + 1, y0, c); }
            y0 += sy; err -= dx;
            if (err < 0) { x0 += sx; err += dy; }
        }
    }
}

// barra del volume dentro fb, ultima cosa del quadro ([[feedback_vol_bar_no_flicker]]):
// la stessa misura sul PANNELLO degli altri orizzontali (200x9 su 256 x 49/16
// = 612 x 26 pixel), qui disegnata direttamente in pixel di pannello.
#define SW_BAR_W  612
#define SW_BAR_H  26
#define SW_BAR_X  ((GW - SW_BAR_W) / 2)
#define SW_BAR_Y  12
static bool sw_draw_vol_bar(uint16_t *fb)
{
    if (!bt_vol_mode()) return false;
    const int BR = 3;
    const int vfill = SW_BAR_W * bt_vol_pct() / 100;
    for (int y = 0; y < SW_BAR_H; y++) {
        uint16_t *row = fb + (size_t)(SW_BAR_Y + y) * GW + SW_BAR_X;
        for (int x = 0; x < SW_BAR_W; x++) {
            const bool bordo = (y < BR || y >= SW_BAR_H - BR || x < BR || x >= SW_BAR_W - BR);
            row[x] = bordo ? 0xFFFF : (x < vfill ? 0x07E0 : 0x2104);
        }
    }
    return true;
}

// ⚡ Il quadro NON si azzera tutto (960 KB di PSRAM a ogni lista, millisecondi
// sul P4): si spengono SOLO i pixel accesi dal quadro precedente, ripassando i
// suoi segmenti con lo stesso Bresenham, e la barra se c'era. Provato sul banco:
// quadri IDENTICI pixel per pixel al metodo col memset (SW_RENDER_MEMSET).
static void sw_render(uint16_t *fb)
{
#ifdef SW_RENDER_MEMSET
    memset(fb, 0, (size_t)GW * GH * 2);
#else
    const SwSeg *p = sw->disegnata;
    for (int i = 0; i < sw->ndisegnata; i++)
        sw_linea<true>(fb, p[i].x0, p[i].y0, p[i].x1, p[i].y1, 0);
    if (sw->barra_disegnata)
        for (int y = 0; y < SW_BAR_H; y++)
            memset(fb + (size_t)(SW_BAR_Y + y) * GW + SW_BAR_X, 0, SW_BAR_W * 2);
#endif
    const SwSeg *s = sw->lista;
    for (int i = 0; i < sw->nlista; i++)
        sw_linea<false>(fb, s[i].x0, s[i].y0, s[i].x1, s[i].y1, s[i].col);
    memcpy(sw->disegnata, sw->lista, (size_t)sw->nlista * sizeof(SwSeg));
    sw->ndisegnata = sw->nlista;
    sw->barra_disegnata = sw_draw_vol_bar(fb);
}

// ---------------------------------------------------------------- accensione
static void sw_accensione(void)
{
    memset(sw->ram, 0, sizeof sw->ram);
    memset(sw->ram48, 0, sizeof sw->ram48);
    memset(sw->mathram, 0, sizeof sw->mathram);
    memset(sw->sram, 0, sizeof sw->sram);
    memset(sw->nv_e2, 0xff, sizeof sw->nv_e2);                 // x2212 nvram_default: 0xff
    memcpy(sw->nv_sram, sw->nv_e2, 256);                       // recall all'accensione
    for (int i = 0; i < 256; i++) sw->nv_sram[i] &= 0x0f;
    sw->nv_recall = true;
    sw_mproc_init();
    sw_pokey_tabelle();
    for (int c = 0; c < 4; c++) sw_pokey_reset(&sw->pk[c]);
    memset(sw->mix, 0, sizeof sw->mix);
    sw->mix_next = 0; sw->hp_x = sw->hp_y = 0.0f;
    sw->t = sw->t_main = sw->t_snd = 0;
    sw->prox_irq = SW_IRQ_PERIODO;
    sw->wd_ultimo = 0;
    sw->prng = 0x12345678u;
    sw->outlatch = 0; sw->banco = 0;
    sw->in0 = 0xDF; sw->in1 = 0x37 & (uint8_t)~0x08;
    sw->cloche[0] = sw->cloche[1] = 0x80; sw->cloche[2] = 0;
    sw->adc_sar = 0x80;
    sw_avg_power_on();
    sw_tms_power_on();
    sw_riot_power_on();
    m6809_bus_set(&SW_BUS);
    m6809_reset(&sw->cpu_main);
    m6809_reset(&sw->cpu_snd);
    // device_reset del RIOT, poi la init_callback dei due latch (pending = 0)
    sw_riot_reset(0);
    sw_riot_pa_bit(6, 0);
    sw_riot_pa_bit(7, 0);
}
// ================================================================= FINE MOTORE

// ---------------------------------------------------------------- guscio: stato del cabinato
// Overlay delle prestazioni (trascritto da POLE POSITION): 0 = spento, costo zero.
#ifndef SW_PROF
#define SW_PROF 0
#endif
#define PF_N 8
#define AUD_CHUNK 64

struct SwGuscio {
    uint16_t *fb;                  // il quadro 800x600, PSRAM
    size_t    fb_sz;
    int16_t  *aud_out;
    bool      audio_ok;
#if SW_HAS_PPA
    ppa_client_handle_t ppa;
    bool      ppa_ok;
    // ⚡⚡ PPA NON BLOCCANTE: finche' il PPA non ha finito, `fb` NON si tocca
    SemaphoreHandle_t ppa_fatto;
    volatile bool     ppa_in_corso;
    bool      ppa_async;
#endif
    void     *panel_fb;
    int       vol_ultimo;          // -1 = barra spenta, altrimenti la percentuale
    volatile uint32_t aud_blocchi;
    // overlay (vive qui anche se spento: nessun globale in piu')
    uint32_t  pf_emu, pf_ren, pf_sca, pf_picco, pf_quadri, pf_aud0;
    int64_t   pf_t0;
    char      pf_riga[PF_N][12];
    uint16_t  pf_col[PF_N];
    bool      pf_da_disegnare;
};
#define sg ((SwGuscio *)sw->guscio)

#if SW_HAS_PPA
// gira in contesto di INTERRUZIONE: solo la Give, niente altro.
static bool IRAM_ATTR sw_ppa_done(ppa_client_handle_t c, ppa_event_data_t *d, void *ud)
{
    (void)c; (void)d;
    BaseType_t sveglia = pdFALSE;
    xSemaphoreGiveFromISR((SemaphoreHandle_t)ud, &sveglia);
    return sveglia == pdTRUE;
}
static void sw_ppa_attendi(void)
{
    if (!sg->ppa_in_corso) return;
    xSemaphoreTake(sg->ppa_fatto, pdMS_TO_TICKS(100));
    sg->ppa_in_corso = false;
}
#else
static inline void sw_ppa_attendi(void) {}
#endif

// il quadro va sul pannello: il PPA copia 800x600 a scala 1 in (112, 0)
static void sw_presenta(void)
{
    esp_cache_msync(sg->fb, sg->fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
#if SW_HAS_PPA
    if (sg->ppa_ok && sg->panel_fb) {
        ppa_srm_oper_config_t op = {};      // ⚠️ SEMPRE azzerata
        op.in.buffer          = sg->fb;
        op.in.pic_w           = GW;  op.in.pic_h   = GH;
        op.in.block_w         = GW;  op.in.block_h = GH;
        op.in.block_offset_x  = 0;   op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        op.out.buffer         = sg->panel_fb;
        op.out.buffer_size    = (size_t)LCD_H_RES * LCD_V_RES * 2;
        op.out.pic_w          = LCD_H_RES;
        op.out.pic_h          = LCD_V_RES;
        op.out.block_offset_x = SW_OX;
        op.out.block_offset_y = SW_OY;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = PPA_SRM_ROTATION_ANGLE_0;   // ROT0, pannello dritto
        op.scale_x            = 1.0f;
        op.scale_y            = 1.0f;
        op.mode               = sg->ppa_async ? PPA_TRANS_MODE_NON_BLOCKING
                                              : PPA_TRANS_MODE_BLOCKING;
        op.user_data          = sg->ppa_fatto;
        if (ppa_do_scale_rotate_mirror(sg->ppa, &op) == ESP_OK) {
            sg->ppa_in_corso = sg->ppa_async;
            return;
        }
        sg->ppa_ok = false;
    }
#endif
    lcd.lcd_draw_bitmap(SW_OX, SW_OY, SW_OX + GW, SW_OY + GH, sg->fb);
}

// ---------------------------------------------------------------- audio: il task
// Il suono lo PRODUCE il motore (533 campioni per quadro, al tempo emulato);
// qui si svuota l'anello al ritmo dell'I2S. Se l'anello e' vuoto si manda
// silenzio, e la write bloccante tiene comunque il passo.
static void sw_audio_task(void *arg)
{
    (void)arg;
    uint32_t respiro = 0;
    for (;;) {
        for (int i = 0; i < AUD_CHUNK; i++) {
            if (sw->r_coda != sw->r_testa) {
                __sync_synchronize();
                const uint32_t c = sw->r_coda % SW_RING;
                sg->aud_out[i * 2]     = sw->ring[c * 2];
                sg->aud_out[i * 2 + 1] = sw->ring[c * 2 + 1];
                sw->r_coda = sw->r_coda + 1;
            } else {
                sg->aud_out[i * 2] = sg->aud_out[i * 2 + 1] = 0;
            }
        }
        audio_pce_write(sg->aud_out, AUD_CHUNK);
        sg->aud_blocchi++;
        if ((++respiro & 31) == 0) vTaskDelay(1);   // [[feedback_task_audio_indietro_watchdog]]
    }
}

// ---------------------------------------------------------------- overlay prestazioni
// Trascritto da POLE POSITION: sette righe da 7 caratteri a scala 2, nella
// banda NERA di sinistra (SW_OX = 112). «ANE» = campioni audio nell'anello.
static void sw_text_direct(int x, int y, const char *s, uint16_t fg, int SCALA);
#define PF_SC  2
#define PF_X   0
#define PF_Y   40
#define PF_DY  26

static void sw_perf_tick(uint32_t us_emu, uint32_t us_ren, uint32_t us_sca, int passi)
{
#if SW_PROF
    const uint32_t us_tot = us_emu + us_ren + us_sca;
    sg->pf_emu += us_emu; sg->pf_ren += us_ren; sg->pf_sca += us_sca;
    if (us_tot > sg->pf_picco) sg->pf_picco = us_tot;
    sg->pf_quadri += (uint32_t)passi;
    const int64_t ora = esp_timer_get_time();
    if (sg->pf_t0 == 0) { sg->pf_t0 = ora; sg->pf_aud0 = sg->aud_blocchi; return; }
    const int64_t dt = ora - sg->pf_t0;
    if (dt < 1000000) return;
    const uint32_t n     = sg->pf_quadri ? sg->pf_quadri : 1;
    const uint32_t fps10 = (uint32_t)((uint64_t)sg->pf_quadri * 10000000ULL / (uint64_t)dt);
    const uint32_t med   = (sg->pf_emu + sg->pf_ren + sg->pf_sca) / n;
    uint32_t car = (uint32_t)((uint64_t)med * 100ULL / (uint64_t)FRAME_US);
    uint32_t aud = (uint32_t)((uint64_t)(sg->aud_blocchi - sg->pf_aud0) * 1000000ULL / (uint64_t)dt);
    uint32_t e10 = sg->pf_emu / n / 100, r10 = sg->pf_ren / n / 100;
    uint32_t s10 = sg->pf_sca / n / 100, p10 = sg->pf_picco / 100;
    uint32_t ane = sw->r_testa - sw->r_coda;
    if (car > 999) car = 999;
    if (aud > 9999) aud = 9999;
    if (ane > 9999) ane = 9999;
    if (e10 > 999) e10 = 999;  if (r10 > 999) r10 = 999;
    if (s10 > 999) s10 = 999;  if (p10 > 999) p10 = 999;
    sg->pf_emu = sg->pf_ren = sg->pf_sca = 0; sg->pf_picco = 0; sg->pf_quadri = 0;
    sg->pf_t0 = ora; sg->pf_aud0 = sg->aud_blocchi;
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
        if (!strcmp(r[i], sg->pf_riga[i]) && sg->pf_col[i] == col[i]) continue;
        strncpy(sg->pf_riga[i], r[i], sizeof sg->pf_riga[i] - 1);
        sg->pf_col[i] = col[i];
        sg->pf_da_disegnare = true;
    }
#else
    (void)us_emu; (void)us_ren; (void)us_sca; (void)passi;
#endif
}

static void sw_perf_disegna(void)
{
#if SW_PROF
    if (!sg->pf_da_disegnare) return;
    sg->pf_da_disegnare = false;
    for (int i = 0; i < PF_N; i++)
        if (sg->pf_riga[i][0])
            sw_text_direct(PF_X, PF_Y + i * PF_DY, sg->pf_riga[i], sg->pf_col[i], PF_SC);
#endif
}

// ---------------------------------------------------------------- caricamento
struct SwFile { const char *p; size_t n; uint8_t **dst; bool calda; };

static bool sw_carica(const SwFile *f, int n, char *err, size_t errlen)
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
static void sw_fatal(const char *msg)
{
    lcd.clear_fb_black();
    for (int k = 0; k < 3; k++) {
        sw_text_direct(40, 240, "STAR WARS", 0xFFE0, 5);
        sw_text_direct(40, 320, msg, 0xF800, 3);
        sw_text_direct(40, 380, TR("START torna al menu", "START back to menu"), 0x8C51, 2);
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
//     SwStato (RAM emulate, tabelle)  ~39.000
//     anello audio (4096 x 2 x 2)     16.384
//     aud_out + SwGuscio                 ~600
//     ROM calde: main + suono + vettori 69.888   (lette a ogni istruzione)
//     PROM dell'AVG                       256
//     ------------------------------------------
//                                    ~146.000 byte: largo. Il quadro 800x600
//     (960 KB), le liste dei vettori (200 KB), il poly17 e le PROM della Math
//     Box vanno in PSRAM d'ufficio.
static void sw_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };

    if (!sw_stato_nuovo()) esp_restart();
    sw->guscio = heap_caps_calloc(1, sizeof(SwGuscio), MALLOC_CAP_INTERNAL);
    if (!sw->guscio) esp_restart();
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    sg->fb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);
    sg->vol_ultimo = -1;

    lcd.clear_fb_black();
    // scritta di sistema: centrata sul PANNELLO, scala 6, come in tutti i giochi
    sw_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                   TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    if (!sd_mount_ready()) sw_fatal(TR("SD NON MONTATA", "SD NOT MOUNTED"));

    // ⛔⛔⛔ L'audio PRIMA del framebuffer ([[feedback_audio_muto_e_ram_interna]]).
    audio_pce_begin();
    sg->aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!sg->aud_out) sg->aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_SPIRAM);
    sw->ring = (int16_t *)heap_caps_calloc(SW_RING * 2, 2, MALLOC_CAP_INTERNAL);
    if (!sw->ring) sw->ring = (int16_t *)heap_caps_calloc(SW_RING * 2, 2, MALLOC_CAP_SPIRAM);
    sg->audio_ok = (sg->aud_out != nullptr && sw->ring != nullptr);

    // le ROM: le CALDE (lette a ogni istruzione) in RAM interna
    const SwFile FILES[] = {
        { "/sdcard/starwars/main.bin",     0xC000, &sw->main_rom, true  },
        { "/sdcard/starwars/sound.bin",    0x4000, &sw->snd_rom,  true  },
        { "/sdcard/starwars/vector.bin",   0x1000, &sw->vrom,     true  },
        { "/sdcard/starwars/avgprom.bin",  0x0100, &sw->avgprom,  true  },
        { "/sdcard/starwars/mathprom.bin", 0x1000, &sw->mathprom, false },
    };
    if (!sw_carica(FILES, sizeof FILES / sizeof FILES[0], err, sizeof err)) sw_fatal(err);
    if (!sw->vectbuf || !sw->lista || !sw->disegnata || !sw->pk_c17) sw_fatal(TR("MEMORIA ESAURITA (VETTORI)", "OUT OF MEMORY (VECTORS)"));

#if SW_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    pc.max_pending_trans_num = 1;       // una trasferta in volo per volta
    sg->ppa_ok = (ppa_register_client(&pc, &sg->ppa) == ESP_OK);
    // ⚠️ L'asincrono si accende SOLO se semaforo e callback ci sono davvero.
    if (sg->ppa_ok) {
        sg->ppa_fatto = xSemaphoreCreateBinary();
        if (sg->ppa_fatto) {
            ppa_event_callbacks_t cbs = {};
            cbs.on_trans_done = sw_ppa_done;
            sg->ppa_async = (ppa_client_register_event_callbacks(sg->ppa, &cbs) == ESP_OK);
        }
    }
#endif
    sg->panel_fb = lcd.get_frame_buffer();

    bt_input_begin();

    // La macchina si accende PRIMA del task audio, e il task si crea PRIMA del
    // framebuffer: lo stack non ha ripiego in PSRAM ([[feedback_stack_task_prenotato_per_primo]]).
    sw_accensione();
    if (sg->audio_ok) {
        // ⚠️ La create si CONTROLLA.
        if (xTaskCreatePinnedToCore(sw_audio_task, "sw_audio", 4096,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            sg->audio_ok = false;
    }

    sg->fb = (uint16_t *)heap_caps_aligned_alloc(128, sg->fb_sz, MALLOC_CAP_SPIRAM);
    if (!sg->fb) sw_fatal(TR("MEMORIA VIDEO ESAURITA", "OUT OF VIDEO MEMORY"));
    memset(sg->fb, 0, sg->fb_sz);

    lcd.clear_fb_black();
    // ⭐ Se l'audio non e' partito, lo si DICE invece di restare muti.
    if (!sg->audio_ok) {
        char m[64];
        snprintf(m, sizeof m, "AUDIO KO INT %uK MAX %uK",
                 (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                 (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
        sw_text_direct(40, 40, m, 0xF800, 3);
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
        for (int p = 0; p < passi; p++) sw_run_frame();   // non tocca `fb`
        const int64_t p_b = esp_timer_get_time();
        // si ridisegna SOLO se c'e' una lista nuova o se la barra del volume cambia:
        // il pannello tiene l'ultimo quadro da solo
        const int vol = bt_vol_mode() ? bt_vol_pct() : -1;
        const bool ridisegna = sw->lista_nuova || vol != sg->vol_ultimo;
        int64_t p_c = p_b, p_d = p_b;
        if (ridisegna) {
            // ⚡⚡ QUI si aspetta il PPA avviato col quadro precedente: da adesso
            // si riscrive `fb`, che e' quello che stava leggendo.
            sw_ppa_attendi();
            sw_perf_disegna();                            // ora il pannello e' libero
            p_c = esp_timer_get_time();
            sw->lista_nuova = false;
            sg->vol_ultimo = vol;
            sw_render(sg->fb);
            p_d = esp_timer_get_time();
            sw_presenta();                                // ⚡ avvia il PPA e torna subito
        }
        const int64_t p_e = esp_timer_get_time();
        sw_perf_tick((uint32_t)(p_b - p_a), (uint32_t)(p_d - p_c),
                     (uint32_t)((p_e - p_d) + (p_c - p_b)), passi);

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

    sw_ppa_attendi();
    lcd.clear_fb_black();
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

void starwars_start(void)
{
    xTaskCreatePinnedToCore(sw_task, "starwars", 16384, nullptr, 5, nullptr, 1);
}

// ---------------------------------------------------------------- testo
static void sw_text_direct(int x, int y, const char *s, uint16_t fg, int SCALA)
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

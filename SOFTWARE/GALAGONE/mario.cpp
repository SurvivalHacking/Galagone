// ============================================================================
// mario.cpp — MARIO BROS. (Nintendo 1983) sul CABINATONE, menu GIOCHI ARCADE.
//
// Driver: MAME `src/mame/nintendo/mario.cpp`, letto alla FONTE:
//   GAME(1983, mariof, mario, mario, mariof, mario_state, empty_init, ROT0,
//        "Nintendo of America", "Mario Bros. (US, revision F)", ...)
//   Z80 a 8 MHz / 2 = 4 MHz, piu' uno **Z80 DMA** sulla porta 0x00
//   screen.set_raw(24 MHz / 4, 384, 0, 256, 264, 16, 240)
//     -> area visibile X 0..255, Y 16..239 = **256x224**, ROT0 (ORIZZONTALE)
//     -> 6.000.000 / (384 x 264) = **59,19 Hz**, quadro di **16.896 us**,
//        **67.584 cicli** di Z80
//   NMI a inizio vblank se `nmi_mask` (LS259 2L, uscita 4)
//   Suono: **M58715** (un MCS-48) a 11 MHz = 733.333 cicli macchina/s, che
//     scrive un DAC a 8 bit con MOVX; la sua ROM interna non e' mai stata
//     letta e MAME la sostituisce con tre byte (SEL MB1, JMP 0).
//
// ⭐ Il GUSCIO (SD, PPA a 0 gradi, task, accumulatore, stato in una struct) e'
// quello di MOON PATROL, l'altro orizzontale di questo menu, gia' confermato sul
// cabinato. Il core MCS-48 e' quello di DONKEY KONG, preso dal bus condiviso
// `i8048_bus.h`. La MACCHINA e' trascritta da `mario.cpp` di MAME e NON dal
// porting SPINNERINO, che aveva quattro approssimazioni scritte:
//   1) la DMA degli sprite era una memcpy di 0x200 o 0x180 byte decisa da
//      «memory[0x05] == 0»: qui c'e' lo Z80 DMA coi suoi registri, e la
//      lunghezza la programma il gioco;
//   2) la ROM sonora era patchata una volta per tutte nei primi tre byte: qui
//      c'e' la linea **EA** (bit 5 di P2, invertito) che sceglie fra la ROM
//      interna finta e quella esterna, come nella `mario_sound_map`;
//   3) il ritmo della CPU sonora era «6 passi ogni 4 del Z80»: qui gira sul
//      task audio a CICLI VERI (733.333 / 32.000 per campione), quindi la
//      musica e' a tempo per costruzione e non per taratura;
//   4) i colori venivano da pesi fissi: qui dalla rete di resistenze di MAME
//      (lo fa `romconv_mario.py`).
//
// ⛔⛔⛔ NESSUNO STATO GLOBALE: tutto sta in `MbStato`, allocata quando il gioco
// parte ([[feedback_pce_lento_globali_soglia_vram]]).
// ⚠️ NON emulati (dichiarato): i tre suoni ANALOGICI della netlist di MAME —
// i passi di Mario e di Luigi (0x7C00 / 0x7C80 in scrittura) e la frenata
// (0x7F07). Nemmeno SPINNERINO li ha: sono circuiti discreti, non la CPU.
// ============================================================================
#pragma GCC optimize("O2")

#include <Arduino.h>
#include "lingua.h"   // TR(): scritta di caricamento in italiano / inglese
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_cache.h"
#if __has_include("driver/ppa.h")
  #include "driver/ppa.h"
  #define MB_HAS_PPA 1
#else
  #define MB_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "audio_pce.h"
#include "sd_rom.h"
#include "font8x8.h"
#include "mario.h"

extern "C" {
#include "cpus/z80/Z80.h"
#include "cpus/i8048/i8048.h"
}
#include "z80_bus.h"
#include "i8048_bus.h"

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
// ⭐ Quadro ORIZZONTALE 256x224, monitor DRITTO (menu ARCADE), come MOON PATROL:
// il buffer esce gia' nel verso di MAME, quindi PPA a 0 gradi — lo stesso angolo
// che su Moon Patrol e' confermato sul cabinato ([[phoenix_galaxian_cabinatone_port]]:
// il verso si decide ancorandosi a un gioco che gira).
// Il tubo e' 4:3 e il pixel NON e' quadro; il PPA vuole multipli di 1/16:
//   altezza 224 x 42/16 = 588  (48/16 darebbe 672 > 600)
//   larghezza 256 x 49/16 = 784 -> 784/588 = 1,3333: il 4:3 ESATTO
#define MB_W   256
#define MB_H   224
#define GW     784
#define GH     588
#define MB_OX  ((LCD_H_RES - GW) / 2)
#define MB_OY  ((LCD_V_RES - GH) / 2)

// 1.000.000 x 384 x 264 / 6.000.000 = 16.896 us esatti; 67.584 cicli di Z80.
#define FRAME_US      16896
#define MB_CYC_FRAME  67584

// La prima riga visibile del raster (set_raw: vbend 16).
#define MB_Y0  16

// DIP di `INPUT_PORTS_START( mariof )`: tutti a 0 = 3 vite, 1 gettone 1
// credito, bonus 20k/40k/+20k, facile.
#define MB_DSW 0x00

// La RAM emulata in un blocco solo, con gli indirizzi del gioco meno 0x6000
// (come DONKEY KONG, stessa famiglia di schede):
//   +0x0000  6000-67FF  RAM di lavoro
//   +0x0800  6800-6FFF  RAM «nvram» (azzerata all'avvio: DEFAULT_ALL_0)
//   +0x1000  7000-73FF  sprite
//   +0x1400  7400-77FF  videoram dei caratteri
#define MB_MEM_SPR    0x1000
#define MB_MEM_VRAM   0x1400
#define MB_MEM_SIZE   0x1800

// I dati dalla SD (romconv_mario.py)
#define MB_ROM_SIZE   0x7000
#define MB_SND_SIZE   0x1000
#define MB_TX_SIZE    (512 * 8 * 2)
#define MB_SP_SIZE    (256 * 16 * 2 * 4)
#define MB_PAL_SIZE   (256 * 2)

// ⭐ Il gettone della revisione F va tenuto PIU' di un quadro (testata del
// driver: «PORT_IMPULSE(1) ... works fine on revision E, but not on the other
// revisions») ma ⛔⛔ NEMMENO TROPPO: il banco ha MISURATO che una moneta attiva
// per 10 quadri o piu' non viene contata (CREDIT 0), da 2 a 9 si' a qualunque
// fase. Quindi un IMPULSO FISSO dal fronte di pressione, che NON si allunga se
// il tasto resta premuto — come la gettoniera vera (~85 ms).
#define MB_COIN_QUADRI 5

// ---------------------------------------------------------------- audio: costanti
#define AUD_RATE     PCE_SAMPLERATE          // 32 kHz
#define AUD_CHUNK    64
// Il M58715 a 11 MHz fa un ciclo macchina ogni 15 periodi: 733.333,3 cicli/s.
// Il conto per campione e' a interi esatti: 11.000.000 / (15 x 32.000).
#define SND_XTAL     11000000
#define SND_DIV      (15 * AUD_RATE)
#ifndef MB_GAIN
#define MB_GAIN      96                      // (dac - 128) x GAIN, prima dei filtri
#endif

// Aggancio per il banco offline: vuoto nel firmware (zero byte, zero cicli).
#ifndef MB_SPIA_W
#define MB_SPIA_W(a, v) do { } while (0)
#endif

// Lo Z80 DMA: solo cio' che il gioco usa (trasferimento memoria -> memoria).
struct MbDma {
    uint8_t  wr0, wr1, wr2, wr3, wr4, wr5;
    uint8_t  pa_lo, pa_hi, bl_lo, bl_hi, pb_lo, pb_hi;
    uint8_t  pa_tim, pb_tim, mask, match, intctl, pulse, vect, rmask;
    uint8_t *follow[8];
    int      nfollow, curfollow;
    uint16_t addr_a, addr_b, count, byte_counter;
    bool     enabled, force_ready, rdy;
    uint8_t  status;
};

// ⛔⛔⛔ TUTTO lo stato del gioco (vedi la testata).
struct MbStato {
    Z80       cpu;
    uint8_t  *memory;
    uint8_t  *rom;              // 28 KB   PSRAM
    uint8_t  *snd;              //  4 KB   RAM interna (la legge l'MCU a ogni fetch)
    uint16_t *tx;               //  8 KB   RAM interna
    uint32_t *sp;               // 32 KB   RAM interna
    uint16_t *pal;              // 512 B   RAM interna
    uint16_t *fb, *gamebuf;
    size_t    fb_sz, gb_sz;

    // LS259 2L (0x7E80) e scroll
    uint8_t   gfx_bank, palette_bank, flip, nmi_mask, scroll;
    MbDma     dma;

    // ingressi
    bool      coin_prec;
    int       coin_quadri;

#if MB_HAS_PPA
    ppa_client_handle_t ppa;
    bool      ppa_ok;
#endif
    bool      ppa_direct;
    void     *panel_fb;

    // --- scheda sonora: vive sul task AUDIO (core 0) ---
    // ⚠️ Fra i due core passano solo BYTE `volatile` (i latch del driver): il
    // Z80 li scrive, l'MCU li legge. Come CABAL e MOON PATROL.
    volatile uint8_t latch0;    // 7E00: il comando (letto con MOVX se P2.7 = 1)
    volatile uint8_t latch1;    // 7F03-7F06: granchio, tartaruga, mosca, moneta -> P1
    volatile uint8_t latch3;    // 7F01-7F02: moneta, ghiaccio -> T0, T1
    volatile uint8_t int_line;  // 7F00: morte -> INT dell'MCU, di LIVELLO
    uint8_t   latch2;           // P2 dell'MCU (pagina della ROM, EA, selettore)
    i8048_state_S mcu;
    uint8_t   cicli[256];       // cicli macchina per opcode (manuale MCS-48)
    uint32_t  cyc_frac;
    int       snd_debito;
    uint8_t   dac;
    // filtri d'uscita della scheda (netlist `nl_mario_dac` + mixer)
    float     bq_b0, bq_b1, bq_b2, bq_a1, bq_a2, bq_z1, bq_z2;
    float     lp_a, lp_y;
    int32_t   hp_x, hp_y;
    // contatori per il banco
    uint32_t  n_dac, n_dma, n_flip, n_int, n_int_servito;

    bool      audio_ok;
    int16_t  *aud_out;
    int       run_resto;
};
static MbStato *ms = nullptr;

#define cpu        (ms->cpu)
#define memory     (ms->memory)
#define fb         (ms->fb)
#define gamebuf    (ms->gamebuf)
#define fb_sz      (ms->fb_sz)
#define gb_sz      (ms->gb_sz)
#if MB_HAS_PPA
#define ppa        (ms->ppa)
#define ppa_ok     (ms->ppa_ok)
#endif
#define ppa_direct (ms->ppa_direct)
#define panel_fb   (ms->panel_fb)
#define audio_ok   (ms->audio_ok)

static void mb_filtri_init(void);

// Alloca e azzera lo stato. La usano il task E il banco offline.
static bool mb_stato_nuovo(void)
{
    ms = (MbStato *)heap_caps_calloc(1, sizeof(MbStato), MALLOC_CAP_INTERNAL);
    if (!ms) ms = (MbStato *)heap_caps_calloc(1, sizeof(MbStato), MALLOC_CAP_SPIRAM);
    if (!ms) return false;
    ms->dma.status = 0x38;
    ms->dac = 0x80;
    // ⭐ I CICLI MACCHINA del MCS-48 (manuale Intel): sono a DUE tutte le
    // istruzioni a 2 byte, piu' quelle a 1 byte che toccano il mondo esterno.
    // E' la tabella gia' usata per misurare DONKEY KONG (dkong_harness/dksnd.c).
    static const uint8_t DUE[] = {
        0x04,0x24,0x44,0x64,0x84,0xA4,0xC4,0xE4,        // JMP
        0x14,0x34,0x54,0x74,0x94,0xB4,0xD4,0xF4,        // CALL
        0x16,0x26,0x36,0x46,0x56,0x76,0x86,0x96,0xB6,0xC6,0xE6,0xF6,
        0x12,0x32,0x52,0x72,0x92,0xB2,0xD2,0xF2,        // JBb
        0xE8,0xE9,0xEA,0xEB,0xEC,0xED,0xEE,0xEF,        // DJNZ
        0x23,0x03,0x13,0x43,0x53,0xD3,
        0xB8,0xB9,0xBA,0xBB,0xBC,0xBD,0xBE,0xBF,0xB0,0xB1,
        0x98,0x88,0x99,0x9A,0x89,0x8A,
        0x80,0x81,0x90,0x91,                            // MOVX
        0x08,0x02,                                      // INS A,BUS · OUTL BUS,A
        0x09,0x0A,0x0B,0x39,0x3A,0x3B,                  // IN · OUTL
        0x0C,0x0D,0x0E,0x0F,0x3C,0x3D,0x3E,0x3F,        // MOVD
        0x9C,0x9D,0x9E,0x9F,0x8C,0x8D,0x8E,0x8F,        // ANLD · ORLD
        0x83,0x93,                                      // RET · RETR
        0xA3,0xE3,                                      // MOVP · MOVP3
        0xB3,                                           // JMPP @A
    };
    memset(ms->cicli, 1, sizeof(ms->cicli));
    for (size_t i = 0; i < sizeof(DUE); i++) ms->cicli[DUE[i]] = 2;
    mb_filtri_init();
    return true;
}

// ---------------------------------------------------------------- bus Z80
// ---- lo Z80 DMA (src/devices/machine/z80dma.cpp, la parte che serve) ------
static uint8_t mb_rd(uint16_t a);
static void    mb_wr(uint16_t a, uint8_t v);

static bool mb_dma_pronto(void)
{
    return ms->dma.force_ready || (ms->dma.rdy == (((ms->dma.wr5 >> 3) & 1) != 0));
}

// ⭐ Il trasferimento si fa IN UN COLPO quando RDY e' attivo e la DMA abilitata:
// nel driver il Z80 resta fermo col BUSREQ per tutta la durata, quindi nessuno
// vede il blocco a meta'. Conta `count + 1` byte, come `is_final` di MAME.
static void mb_dma_esegui(void)
{
    MbDma &d = ms->dma;
    if (!d.enabled || !mb_dma_pronto()) return;
    const bool a_src = (d.wr0 >> 2) & 1;
    const bool a_fix = ((d.wr1 >> 4) & 2) != 0, b_fix = ((d.wr2 >> 4) & 2) != 0;
    const bool a_inc = (d.wr1 & 0x10) != 0,     b_inc = (d.wr2 & 0x10) != 0;
    for (int guard = 0; guard < 0x10000; guard++) {
        const bool finale = d.count && d.byte_counter == d.count;
        if (a_src) mb_wr(d.addr_b, mb_rd(d.addr_a));
        else       mb_wr(d.addr_a, mb_rd(d.addr_b));
        d.addr_a = (uint16_t)(d.addr_a + (a_fix ? 0 : a_inc ? 1 : -1));
        d.addr_b = (uint16_t)(d.addr_b + (b_fix ? 0 : b_inc ? 1 : -1));
        d.byte_counter++;
        if (finale) break;
    }
    ms->n_dma++;
    d.enabled = false;                      // SEQ_FINISH: disable()
    d.status = 0x09 | (mb_dma_pronto() ? 0 : 2) | 0x10;
    if ((d.wr5 >> 5) & 1) {                 // AUTO_RESTART
        d.addr_a = (uint16_t)(d.pa_lo | (d.pa_hi << 8));
        d.addr_b = (uint16_t)(d.pb_lo | (d.pb_hi << 8));
        d.count  = (uint16_t)(d.bl_lo | (d.bl_hi << 8));
        d.byte_counter = 0;
        d.status |= 0x30;
        d.enabled = true;
    }
}

static void mb_dma_scrivi(uint8_t v)
{
    MbDma &d = ms->dma;
    if (d.nfollow == 0) {
        if ((v & 0x87) == 0) {                          // WR2
            d.wr2 = v;
            if (v & 0x40) d.follow[d.nfollow++] = &d.pb_tim;
        } else if ((v & 0x87) == 0x04) {                // WR1
            d.wr1 = v;
            if (v & 0x40) d.follow[d.nfollow++] = &d.pa_tim;
        } else if ((v & 0x80) == 0) {                   // WR0
            d.wr0 = v;
            if (v & 0x08) d.follow[d.nfollow++] = &d.pa_lo;
            if (v & 0x10) d.follow[d.nfollow++] = &d.pa_hi;
            if (v & 0x20) d.follow[d.nfollow++] = &d.bl_lo;
            if (v & 0x40) d.follow[d.nfollow++] = &d.bl_hi;
        } else if ((v & 0x83) == 0x80) {                // WR3
            d.wr3 = v;
            if (v & 0x08) d.follow[d.nfollow++] = &d.mask;
            if (v & 0x10) d.follow[d.nfollow++] = &d.match;
            if (v & 0x40) { d.enabled = true; mb_dma_esegui(); }
        } else if ((v & 0x83) == 0x81) {                // WR4
            d.wr4 = v;
            if (v & 0x04) d.follow[d.nfollow++] = &d.pb_lo;
            if (v & 0x08) d.follow[d.nfollow++] = &d.pb_hi;
            if (v & 0x10) d.follow[d.nfollow++] = &d.intctl;
        } else if ((v & 0xC7) == 0x82) {                // WR5
            d.wr5 = v;
        } else if ((v & 0x83) == 0x83) {                // WR6: comandi
            switch (v) {
            case 0xC3:                                  // RESET
                d.enabled = false; d.force_ready = false; d.status = 0x38; break;
            case 0xCF:                                  // LOAD
                d.force_ready = false;
                d.addr_a = (uint16_t)(d.pa_lo | (d.pa_hi << 8));
                d.addr_b = (uint16_t)(d.pb_lo | (d.pb_hi << 8));
                d.count  = (uint16_t)(d.bl_lo | (d.bl_hi << 8));
                d.byte_counter = 0;
                d.status |= 0x30;
                break;
            case 0x83: d.enabled = false; break;        // DISABLE
            case 0x87: d.enabled = true; mb_dma_esegui(); break;   // ENABLE
            case 0xD3:                                  // CONTINUE
                d.count = (uint16_t)(d.bl_lo | (d.bl_hi << 8));
                d.byte_counter = 0; d.status |= 0x30; break;
            case 0xB3: d.force_ready = true; mb_dma_esegui(); break; // FORCE READY
            case 0xBB: d.follow[d.nfollow++] = &d.rmask; break;
            default: break;
            }
        }
        d.curfollow = 0;
    } else {
        *d.follow[d.curfollow++] = v;
        if (d.curfollow >= d.nfollow) d.nfollow = 0;
        if (d.follow[d.curfollow - 1] == &d.intctl) {
            d.nfollow = 0;
            if (v & 0x08) d.follow[d.nfollow++] = &d.pulse;
            if (v & 0x10) d.follow[d.nfollow++] = &d.vect;
            d.curfollow = 0;
        }
    }
}

// ---- `base_map` + `mario_map` di mario.cpp --------------------------------
// Non mappato = 0x00 (la mappa non dichiara `unmap_value_high`).
static uint8_t mb_rd(uint16_t a)
{
    if (a < 0x6000) return ms->rom[a];
    if (a < 0x7800) return memory[a - 0x6000];
    if (a == 0x7C00) {                          // IN0 — attivi ALTI
        const uint8_t k = bt_get_buttons();
        uint8_t v = 0;
        if (k & B_RIGHT)            v |= 0x01;
        if (k & B_LEFT)             v |= 0x02;
        if (k & (B_FIRE | B_EXTRA)) v |= 0x10;  // BUTTON1 = salto
        if (k & B_START)            v |= 0x20;  // START1
        return v;
    }
    if (a == 0x7C80) return (ms->coin_quadri > 0) ? 0x20 : 0x00;   // IN1: COIN1
    if (a == 0x7F80) return MB_DSW;
    if (a >= 0xF000) return ms->rom[0x6000 + (a - 0xF000)];
    return 0x00;
}

static void mb_mainlatch(int bitn, int st)
{
    switch (bitn) {
    case 0: ms->gfx_bank = (uint8_t)st; break;          // ~T ROM
    case 2: ms->flip = (uint8_t)st; if (st) ms->n_flip++; break;
    case 3: ms->palette_bank = (uint8_t)st; break;      // CREF 0
    case 4: ms->nmi_mask = (uint8_t)st; break;          // NMI EI
    case 5: ms->dma.rdy = (st != 0); mb_dma_esegui(); break;   // DMA SET = RDY
    default: break;                                     // 2 PSL, contamonete
    }
}

static void mb_wr(uint16_t a, uint8_t v)
{
    if (a >= 0x6000 && a < 0x7800) { memory[a - 0x6000] = v; return; }
    if (a == 0x7D00) { ms->scroll = v; return; }
    if (a == 0x7E00) { ms->latch0 = v; MB_SPIA_W(a, v); return; }
    if (a >= 0x7E80 && a <= 0x7E87) { mb_mainlatch(a & 7, v & 1); return; }
    if (a >= 0x7F00 && a <= 0x7F07) {           // samples_w
        const int d = v & 1;
        MB_SPIA_W(a, v);
        switch (a & 7) {
        case 0: ms->int_line = (uint8_t)d; if (d) ms->n_int++; break;   // morte
        case 1: case 2: {                       // moneta, ghiaccio -> T0/T1
            const uint8_t m = (uint8_t)(1 << ((a & 7) - 1));
            ms->latch3 = (uint8_t)((ms->latch3 & ~m) | (d ? m : 0));
            break;
        }
        case 3: case 4: case 5: case 6: {       // granchio, tartaruga, mosca, moneta -> P1
            const uint8_t m = (uint8_t)(1 << ((a & 7) - 3));
            ms->latch1 = (uint8_t)((ms->latch1 & ~m) | (d ? m : 0));
            break;
        }
        default: break;                         // 7 = frenata (analogica)
        }
        return;
    }
    // 7C00/7C80 in scrittura: passi di Mario e Luigi (analogici, non emulati)
}

static uint8_t mb_in(uint16_t p)
{
    if ((p & 0xFF) == 0x00) return ms->dma.status;
    return 0x00;
}
static void mb_out(uint16_t p, uint8_t v)
{
    if ((p & 0xFF) == 0x00) mb_dma_scrivi(v);
}

static const Z80Bus MB_BUS = { mb_rd, mb_wr, mb_in, mb_out, mb_rd };

// ---------------------------------------------------------------- esecuzione
static void mb_run_frame(void)
{
    // il gettone: ESATTAMENTE MB_COIN_QUADRI quadri dal fronte di pressione
    const bool coin_now = (bt_get_buttons() & B_COIN) != 0;
    if (coin_now && !ms->coin_prec) ms->coin_quadri = MB_COIN_QUADRI;
    else if (ms->coin_quadri > 0) ms->coin_quadri--;
    ms->coin_prec = coin_now;

    // ⭐ L'NMI a inizio vblank (vblank_irq), poi un quadro intero a cicli veri
    // col resto risommato: il disegno che segue vede lo stato dell'inizio del
    // vblank successivo, che e' quello che vede lo screen_update di MAME.
    if (ms->nmi_mask) IntZ80(&cpu, INT_NMI);
    ms->run_resto = ExecZ80(&cpu, MB_CYC_FRAME + ms->run_resto);
}

// ---------------------------------------------------------------- disegno
// screen_update() di mario.cpp in coordinate VISIBILI (py 0..223 = raster 16..239).
// Il tilemap 32x32 (TILEMAP_SCAN_ROWS) e' OPACO; `set_scrolly(0, data + 17)`.
// Colore del carattere: 8 + (codice >> 5) + 16 * palette_bank, granularita' 8.
// ⛔⛔ IL GIOCO ACCENDE IL FLIP (LS259 uscita 2, misurato dal banco: scritto a 1
// all'avvio e mai piu' spento): il mobile ha il monitor montato capovolto. In
// MAME il tilemap si ribalta «attorno al centro dell'area visibile»
// (tilemap.cpp: effective_colscroll con yextent = 16 + 239 + 1 = 256, xextent =
// 256), cioe' una rotazione di 180 gradi ESATTA del quadro 256x224: il pixel
// (px, py) mostra quello che senza flip starebbe in (255 - px, 223 - py).
// ⚠️ SPINNERINO ribaltava lo schermo intero a mano: qui si segue il registro.
static void mb_draw_tx(void)
{
    const uint8_t *vram = memory + MB_MEM_VRAM;
    const uint16_t bank = (uint16_t)(ms->gfx_bank ? 256 : 0);
    const bool flip = ms->flip != 0;
    for (int py = 0; py < MB_H; py++) {
        const int sy = flip ? (MB_H - 1 - py) : py;
        const int ty = (sy + MB_Y0 + ms->scroll + 17) & 255;
        const int trow = ty >> 3, tr = ty & 7;
        uint16_t *riga = fb + (size_t)py * MB_W;
        for (int col = 0; col < 32; col++) {
            const uint8_t code = vram[trow * 32 + col];
            const uint16_t bits = ms->tx[(size_t)(code + bank) * 8 + tr];
            const uint16_t *pal = ms->pal + (8 + (code >> 5) + 16 * ms->palette_bank) * 8;
            if (!flip) {
                uint16_t *p = riga + col * 8;
                for (int x = 0; x < 8; x++) p[x] = pal[(bits >> (2 * x)) & 3];
            } else {
                uint16_t *p = riga + (MB_W - 1) - col * 8;
                for (int x = 0; x < 8; x++) p[-x] = pal[(bits >> (2 * x)) & 3];
            }
        }
    }
}

// draw_sprites(): tutte le 256 voci, in ordine (le ultime sopra); pen 0
// trasparente. Coordinate trascritte dal driver, COMPRESI i due scarti del ramo
// col flip (-14 e -7, «from schematics»): non e' una rotazione esatta, e per
// questo non si ruota il quadro alla fine ma si segue la formula.
static void mb_draw_sprites(void)
{
    const uint8_t *sr = memory + MB_MEM_SPR;
    const int flip = ms->flip ? 0xFF : 0;
    for (int offs = 0; offs < 0x400; offs += 4) {
        if (!sr[offs]) continue;
        int y = (sr[offs] + (flip ? 0xF7 : 0xF9) + 1) & 0xFF;
        int x = sr[offs + 3];
        y = 240 - y;
        y ^= flip;
        x ^= flip;
        const int code  = sr[offs + 2];
        const int color = (sr[offs + 1] & 0x0F) + 16 * ms->palette_bank;
        bool flipx = (sr[offs + 1] & 0x80) != 0;
        bool flipy = (sr[offs + 1] & 0x40) != 0;
        if (flip) { y -= 14; x -= 7; flipx = !flipx; flipy = !flipy; }
        else      { y += 1;  x -= 8; }
        const int y0 = y - MB_Y0;
        if (x <= -16 || x >= MB_W || y0 <= -16 || y0 >= MB_H) continue;
        const uint32_t *g = ms->sp + (size_t)code * 32;
        const uint16_t *pal = ms->pal + color * 8;
        for (int yy = 0; yy < 16; yy++) {
            const int py = y0 + yy;
            if (py < 0 || py >= MB_H) continue;
            const int ry = flipy ? 15 - yy : yy;
            const uint32_t w0 = g[ry * 2], w1 = g[ry * 2 + 1];
            uint16_t *riga = fb + (size_t)py * MB_W;
            for (int xx = 0; xx < 16; xx++) {
                const int px = x + xx;
                if (px < 0 || px >= MB_W) continue;
                const int rx = flipx ? 15 - xx : xx;
                const int pen = (rx < 8) ? (int)((w0 >> (4 * rx)) & 7)
                                         : (int)((w1 >> (4 * (rx - 8))) & 7);
                if (pen) riga[px] = pal[pen];
            }
        }
    }
}

// La barra del volume: in ALTO, dentro fb, prima della scala — come MOON PATROL
// e CABAL, gli altri orizzontali di questo menu
// ([[feedback_barra_volume_player_autonomi]]).
static void mb_draw_vol_bar(void)
{
    if (!bt_vol_mode()) return;
    const int BW = 200, BH = 9, BX = (MB_W - BW) / 2, BY = 4;
    const int vfill = BW * bt_vol_pct() / 100;
    for (int y = 0; y < BH; y++) {
        uint16_t *row = fb + (size_t)(BY + y) * MB_W + BX;
        for (int x = 0; x < BW; x++) {
            const bool bordo = (y < 1 || y >= BH - 1 || x < 1 || x >= BW - 1);
            row[x] = bordo ? 0xFFFF : (x < vfill ? 0x07E0 : 0x2104);
        }
    }
}

static void mb_render(void)
{
    mb_draw_tx();
    mb_draw_sprites();
    mb_draw_vol_bar();
}

// ---------------------------------------------------------------- scala/blit
static void mb_scale(void)
{
#if MB_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};      // ⚠️ SEMPRE azzerata
        op.in.buffer          = fb;
        op.in.pic_w           = MB_W;  op.in.pic_h   = MB_H;
        op.in.block_w         = MB_W;  op.in.block_h = MB_H;
        op.in.block_offset_x  = 0;     op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? MB_OX : 0;
        op.out.block_offset_y = direct ? MB_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = PPA_SRM_ROTATION_ANGLE_0;   // monitor dritto
        op.scale_x            = (float)GW / (float)MB_W;    // 784/256 = 49/16
        op.scale_y            = (float)GH / (float)MB_H;    // 588/224 = 42/16
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) { ppa_direct = direct; return; }
        ppa_ok = false;
    }
#endif
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)MB_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)MB_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)y * ystep) >> 16) * MB_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void mb_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(MB_OX, MB_OY, MB_OX + GW, MB_OY + GH, gamebuf);
}

// ============================================================ audio
// ⭐⭐ L'MCU sonora gira sul TASK AUDIO, a passo coi campioni: per ogni campione
// a 32 kHz si eseguono i cicli macchina che gli spettano (733.333 / 32.000 =
// 22,9), e il DAC si campiona li'. E' la forma di CABAL e MOON PATROL: il ritmo
// della musica e' quello del quarzo, non una costante da tarare
// ([[feedback_adattare_il_ritmo_non_le_costanti]]).

// ---- il bus del M58715: `mario_sound_map` / `mario_sound_io_map` ----------
// La ROM interna (non letta: NO_DUMP) e' ROMREGION_ERASE00 piu' i tre byte di
// `sound_start()`: SEL MB1, JMP 0 -> salta a 0x800 della ROM esterna.
// ⭐ La linea EA la comanda il bit 5 di P2, INVERTITO (`append_inputline(...,
// MCS48_INPUT_EA).bit(5).invert()`): con EA basso i primi 2 KB vengono dalla
// ROM interna, con EA alto dalla esterna. SPINNERINO patchava la ROM esterna.
static unsigned char mb8048_rr(i8048_state_S *, unsigned short addr)
{
    addr &= 0x0FFF;
    const bool ea = !(ms->latch2 & 0x20);
    if (addr < 0x800 && !ea) {
        static const uint8_t BOOT[3] = { 0xF5, 0x04, 0x00 };
        return (addr < 3) ? BOOT[addr] : 0x00;
    }
    return ms->snd[addr];
}

// tune_r: con P2.7 alto il comando del Z80, altrimenti la ROM esterna a pagine
static unsigned char mb8048_xr(i8048_state_S *, unsigned char addr)
{
    const uint8_t p2 = ms->latch2;
    if (p2 & 0x80) return ms->latch0;
    return ms->snd[((p2 & 0x0F) << 8) | addr];
}

// dac_w: OGNI scrittura MOVX e' un campione
static void mb8048_xw(i8048_state_S *, unsigned char, unsigned char v)
{
    ms->dac = v;
    ms->n_dac++;
}

static void mb8048_pw(i8048_state_S *, unsigned char port, unsigned char v)
{
    if (port == 2) ms->latch2 = v;          // p2_out -> soundlatch[2] (e EA)
    // P1 in uscita e il BUS non sono collegati nel driver
}

static unsigned char mb8048_pr(i8048_state_S *st, unsigned char port)
{
    if (port == 1) return ms->latch1;                     // p1_in = soundlatch[1]
    if (port == 2) return (unsigned char)(ms->latch2 & 0xEF);   // bit 4 a massa
    return st->bus_latch;
}

static const I8048Bus MB_8048_BUS = {
    mb8048_pw, mb8048_pr, mb8048_xw, mb8048_xr, mb8048_rr
};

// Esegue `cicli` cicli macchina dell'MCU, col resto risommato.
static void mb_snd_run(int cicli)
{
    i8048_state_S *s = &ms->mcu;
    int budget = cicli - ms->snd_debito;
    while (budget > 0) {
        // ⛔⛔⛔ INT e' di LIVELLO (`set_input_line(0, data ? ASSERT_LINE :
        // CLEAR_LINE)`): il core lo cancella quando lo serve, e la routine della
        // morte lo interroga con JNI — va RIARMATO a ogni passo
        // ([[feedback_irq_di_livello_non_si_scarta]]).
        s->notINT = !ms->int_line;
        const uint8_t l3 = ms->latch3;
        s->T0 = (l3 & 1) != 0;
        s->T1 = (l3 & 2) != 0;
        const uint8_t op = mb8048_rr(s, s->PC);
        const bool era_int = s->inInterrupt;
        i8048_step(s);
        int cyc = ms->cicli[op];
        if (s->inInterrupt && !era_int) {             // la CALL implicita
            cyc += 2;
            if (s->PC == 3) ms->n_int_servito++;
        }
        budget -= cyc;
    }
    ms->snd_debito = -budget;
}

// ---- i filtri della scheda (netlist `nl_mario_dac` e il mixer) ------------
//   · C20 1 uF su R37 750 k: passa-alto a 0,2 Hz -> qui un passa-alto a ~20 Hz,
//     che toglie la continua del DAC a riposo (come su MOON PATROL);
//   · 3M_2 (LM3900) a retroazione multipla, R37 750 k, R39 750 k, R38 360 k,
//     C18 = C30 = 100 pF: passa-basso a 3.063 Hz, Q 0,354;
//   · il nodo del mixer: C31 22 nF contro 22k || 22k || 22k || 100k = 6,83 k:
//     passa-basso a un polo a 1.059 Hz.
static void mb_filtri_init(void)
{
    const float fs = (float)AUD_RATE;
    const float f0 = 3063.0f, Q = 0.354f;
    const float w0 = 2.0f * 3.14159265f * f0 / fs;
    const float al = sinf(w0) / (2.0f * Q), c = cosf(w0);
    const float a0 = 1.0f + al;
    ms->bq_b0 = (1.0f - c) * 0.5f / a0;
    ms->bq_b1 = (1.0f - c) / a0;
    ms->bq_b2 = ms->bq_b0;
    ms->bq_a1 = -2.0f * c / a0;
    ms->bq_a2 = (1.0f - al) / a0;
    ms->lp_a  = 1.0f - expf(-2.0f * 3.14159265f * 1059.0f / fs);
}

// un blocco: e' il pezzo che il banco chiama direttamente per il WAV
static void mb_audio_block(void)
{
    for (int i = 0; i < AUD_CHUNK; i++) {
        ms->cyc_frac += SND_XTAL;
        const int c = (int)(ms->cyc_frac / SND_DIV);
        ms->cyc_frac -= (uint32_t)c * SND_DIV;
        mb_snd_run(c);

        // ⭐ Il DAC e' a 8 bit SENZA SEGNO: si centra su 128
        // ([[feedback_dac_unipolare_va_centrato]]).
        const float x = (float)(((int)ms->dac - 128) * MB_GAIN);
        const float y = ms->bq_b0 * x + ms->bq_z1;
        ms->bq_z1 = ms->bq_b1 * x - ms->bq_a1 * y + ms->bq_z2;
        ms->bq_z2 = ms->bq_b2 * x - ms->bq_a2 * y;
        ms->lp_y += ms->lp_a * (y - ms->lp_y);
        const int32_t xi = (int32_t)ms->lp_y;
        const int32_t h = xi - ms->hp_x + (int32_t)(((int64_t)ms->hp_y * 4079) >> 12);
        ms->hp_x = xi;
        ms->hp_y = h;
        int v = h;
        if (v >  32767) v =  32767;
        if (v < -32768) v = -32768;
        ms->aud_out[i * 2] = ms->aud_out[i * 2 + 1] = (int16_t)v;   // scheda MONO
    }
    // ⭐ La write BLOCCA: e' l'orologio dell'MCU
    // ([[feedback_task_audio_indietro_watchdog]]).
    audio_pce_write(ms->aud_out, AUD_CHUNK);
}

static void mb_snd_reset(void)
{
    i8048_bus_set(&MB_8048_BUS);
    i8048_reset(&ms->mcu);
    // sound_reset(): latch 0, 1 e 3 a zero; P2 dopo il reset del MCS-48 = 0xFF
    // (quindi EA basso: si parte dalla ROM interna finta).
    ms->latch0 = ms->latch1 = ms->latch3 = 0;
    ms->int_line = 0;
    ms->latch2 = 0xFF;
}

static void mb_audio_init(void)
{
    // ⛔⛔⛔ L'audio PRIMA del framebuffer ([[feedback_audio_muto_e_ram_interna]]).
    audio_pce_begin();
    ms->aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!ms->aud_out) ms->aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_SPIRAM);
    audio_ok = (ms->aud_out != nullptr);
}

static void mb_audio_task(void *arg) { (void)arg; for (;;) mb_audio_block(); }

// ---------------------------------------------------------------- caricamento
static bool mb_load_all(char *err, size_t errlen)
{
    struct F { const char *p; size_t n; bool calda; };
    static const F FILES[] = {
        { "/sdcard/mario/rom.bin", MB_ROM_SIZE, false },
        { "/sdcard/mario/snd.bin", MB_SND_SIZE, true  },
        { "/sdcard/mario/tx.bin",  MB_TX_SIZE,  true  },
        { "/sdcard/mario/sp.bin",  MB_SP_SIZE,  true  },
        { "/sdcard/mario/pal.bin", MB_PAL_SIZE, true  },
    };
    void *dst[5] = { nullptr };

    if (!sd_mount_ready()) { snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED")); return false; }

    for (int i = 0; i < 5; i++) {
        // ⭐ Caratteri, sprite, tavolozza e ROM sonora sono CALDI: RAM INTERNA.
        // La ROM del Z80 (28 KB) in PSRAM ([[feedback_ottimizzare_contando_accessi]]).
        dst[i] = heap_caps_malloc(FILES[i].n, FILES[i].calda ? MALLOC_CAP_INTERNAL : MALLOC_CAP_SPIRAM);
        if (!dst[i]) dst[i] = heap_caps_malloc(FILES[i].n, MALLOC_CAP_SPIRAM);
        if (!dst[i]) { snprintf(err, errlen, TR("MEMORIA ESAURITA (%s)", "OUT OF MEMORY (%s)"), FILES[i].p); return false; }
        if (sd_read_exact(FILES[i].p, dst[i], FILES[i].n) != FILES[i].n) {
            snprintf(err, errlen, TR("MANCA/ERRATO %s", "MISSING/BAD %s"), FILES[i].p);
            return false;
        }
    }
    ms->rom = (uint8_t *)dst[0];
    ms->snd = (uint8_t *)dst[1];
    ms->tx  = (uint16_t *)dst[2];
    ms->sp  = (uint32_t *)dst[3];
    ms->pal = (uint16_t *)dst[4];
    return true;
}

// ---------------------------------------------------------------- messaggi
static void mb_text_direct(int x, int y, const char *s, uint16_t fg, int SCALA);

static void mb_fatal(const char *msg)
{
    lcd.clear_fb_black();
    for (int k = 0; k < 3; k++) {
        mb_text_direct(40, 240, "MARIO BROS.", 0xFFE0, 5);
        mb_text_direct(40, 320, msg, 0xF800, 3);
        mb_text_direct(40, 380, TR("START torna al menu", "START back to menu"), 0x8C51, 2);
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
//     MbStato                           ~800
//     memory[] (RAM emulata)           6.144
//     aud_out                            256
//     snd + tx + sp + pal             45.568   <- i buffer caldi da SD
//     fb (256x224x2)                 114.688   <- con ripiego in PSRAM
//     ------------------------------------------
//                                    187.936 byte su ~305.000
// ROM del Z80 (28 KB) in PSRAM.
static void mb_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };

    if (!mb_stato_nuovo()) esp_restart();
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)MB_W * MB_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();
    mb_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                   TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    memory = (uint8_t *)heap_caps_calloc(1, MB_MEM_SIZE, MALLOC_CAP_INTERNAL);
    if (!memory) mb_fatal(TR("RAM INTERNA ESAURITA", "INTERNAL RAM FULL"));

    if (!mb_load_all(err, sizeof(err))) mb_fatal(err);

#if MB_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    z80_bus_set(&MB_BUS);
    ResetZ80(&cpu);
    cpu.IAutoReset = 1;
    cpu.TrapBadOps = 0;

    bt_input_begin();

    // ⚠️ Il reset dell'MCU PRIMA della create del task audio: e' il task audio a
    // farla girare, e partirebbe su uno stato non inizializzato.
    mb_snd_reset();
    mb_audio_init();
    if (audio_ok) {
        // ⚠️ La create si CONTROLLA ([[feedback_stack_task_prenotato_per_primo]]).
        if (xTaskCreatePinnedToCore(mb_audio_task, "mb_audio", 4096,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            audio_ok = false;
    }

    fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    if (!fb || !gamebuf) mb_fatal(TR("MEMORIA VIDEO ESAURITA", "OUT OF VIDEO MEMORY"));
    memset(fb, 0, fb_sz); memset(gamebuf, 0, gb_sz);

    lcd.clear_fb_black();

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
        if (passi > 6) passi = 6;
        for (int p = 0; p < passi; p++) mb_run_frame();

        mb_render();
        mb_scale();
        mb_flush();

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

void mario_start(void)
{
    xTaskCreatePinnedToCore(mb_task, "mario", 16384, nullptr, 5, nullptr, 1);
}

// ---------------------------------------------------------------- testo
static void mb_text_direct(int x, int y, const char *s, uint16_t fg, int SCALA)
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

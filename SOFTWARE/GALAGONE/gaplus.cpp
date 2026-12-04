// ============================================================================
// gaplus.cpp — GAPLUS (Namco 1984) sul CABINATONE, menu SHOOT'EM UP.
//
// ⭐⭐ Due sorgenti, ognuna per la sua parte ([[feedback_porta_non_riprogettare]]):
//   · l'EMULAZIONE viene dal porting di Claudio (Galagino 48 giochi,
//     `machines/gaplus/gaplus.cpp`): bus delle tre 6809, chip I/O 56XX/58XX e
//     custom #3, stelle, sprite — confrontato riga per riga col driver MAME di
//     oggi (`namco/gaplus.cpp`, `gaplus_v.cpp`, `gaplus_m.cpp`, `namcoio.cpp`)
//     e uguale a lui, chip I/O compresi;
//   · il GUSCIO — SD, PPA, barra del volume, task, audio ricampionato — viene da
//     `galaxian.cpp` di QUESTA console: stesso menu, stesso pannello girato.
//
// L'hardware (MAME, letto alla fonte):
//   GAME( 1984, gaplus, 0, gapluso, ..., ROT90, "Namco", "Gaplus (GP2 rev. B)" )
//   3 x MC6809E a 24.576.000/16 = 1,536 MHz (main, sub, sub2 = suono)
//   schermo 36x8 x 28x8 = 288x224 a 60,606 Hz, ROT90 -> 224x288 VERTICALE
//   -> 1.536.000 / 60,606 = **25.344 cicli per CPU per quadro**
//   Namco 15XX (8 voci) a 24.576.000/1024 = 24 kHz + campione «bang»
//   56XX (gettoni, comandi) a $6800, 58XX (DIP) a $6810, custom #3 a $6820
//
// LE DIFFERENZE dal porting di partenza, tutte dichiarate:
//  1) **SET PADRE `gaplus`** invece dell'ibrido col programma di `galaga3`
//     (gp3-*): e' quello del PC e quello dello screenshot di riferimento. La
//     mappa e' la stessa (`gapluso_state` e `gaplus_state` hanno 56XX e 58XX
//     agli stessi indirizzi; cambia solo che il service e' un DIP).
//  2) **CPU a CICLI VERI** (25.344 per quadro, fette di 256 = il quantum di
//     6000 Hz del driver) invece di 1600 x 4 istruzioni.
//  3) Il 56XX/58XX si esegue **50 us dopo il vblank** come in MAME
//     (`namcoioX_run_timer->adjust(attotime::from_usec(50))`), non prima che
//     le CPU abbiano scritto il comando.
//  4) **Codice dello sprite modulo 384** come `gfx_element::get_data` di MAME,
//     non scartato oltre 384.
//  5) **Trasparenze da MASCHERA** (pen il cui colore indiretto e' 0xFF), non
//     dal colore 0 col nero vero spostato a quasi-nero.
//  6) Sub e sub2 **in funzione all'accensione** e suono abilitato, come MAME
//     (nessuno asserisce la linea di reset finche' il main non scrive $8xxx).
//  7) **COLORI NATIVI** (il DSI non vuole il byte-swap), audio a 24 kHz
//     intatto + ricampionatore 3:4 verso i 32 kHz dell'I2S, livelli nel
//     rapporto di MAME (15XX x1.0, samples x0.80).
// ============================================================================
#pragma GCC optimize("O2")

#include <Arduino.h>
#include "lingua.h"   // TR(): scritta di caricamento in italiano / inglese
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_cache.h"
#if __has_include("driver/ppa.h")
  #include "driver/ppa.h"
  #define GP_HAS_PPA 1
#else
  #define GP_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "audio_pce.h"
#include "sd_rom.h"
#include "gaplus.h"

#include "cpus/m6809/m6809.h"
#include "m6809_bus.h"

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
// ⭐ Dalla FONTE: `set_size(36*8, 28*8)` con visarea piena, ROT90. Il quadro
// verticale e' 224x288 TUTTO visibile, come GALAGA (stesso chip video Namco),
// non 224x256 come Galaxian ([[feedback_costante_del_primo_caso]]).
#define GP_W 224
#define GP_H 288

#define GP_PANNELLO_GIRATO 1
#if GP_PANNELLO_GIRATO
  // Il fb e' GIA' verticale: il verso di GALAGA, XEVIOUS e GALAXIAN, che
  // girano su questo pannello con lo stesso buffer ([[ppa_srm_ordine_operazioni]]).
  #define GP_ROT_PPA PPA_SRM_ROTATION_ANGLE_270
  #define GW    756                     // 288 x 2,625 — asse Y del gioco
  #define GH    588                     // 224 x 2,625 — asse X del gioco
#else
  #define GP_ROT_PPA PPA_SRM_ROTATION_ANGLE_0
  #define GW    448
  #define GH    576
#endif
#define GP_OX ((LCD_H_RES - GW) / 2)
#define GP_OY ((LCD_V_RES - GH) / 2)

// 1.000.000 / 60,606060 = 16.500 us
#define FRAME_US 16500
// 1.536.000 Hz / 60,606060 = 25.344 cicli per CPU per quadro
#define GP_CYC_FRAME 25344
// `set_maximum_quantum(attotime::from_hz(6000))`: 1.536.000/6000 = 256
#define GP_FETTA     256
// 50 us dopo il vblank il 56XX/58XX eseguono il comando: 50 x 1,536 = 77 cicli
#define GP_CYC_IO    77

#define GP_NUM_TILES  512
#define GP_NUM_SPR    384
#define GP_MAX_STARS  250

// DIP di fabbrica (MAME, tutti a 1 = attivi bassi spenti): 1 gettone 1 credito,
// 3 vite, suono dell'attract acceso, bonus 50k/150k/150k, difficolta' standard,
// service (gapluso: DIP SW2:1) spento.
#define GP_DSWA_HIGH 0x0F
#define GP_DSWA_LOW  0x0F
#define GP_DSWB_HIGH 0x0F
#define GP_DSWB_LOW  0x0F
// IN2 del custom #3: cabinato verticale (bit 2) + bit 3 a riposo
#define GP_IN2       0x0F

// ---------------------------------------------------------------- stato
// ⛔⛔⛔ Niente array globali: TUTTO lo stato del gioco sta in una struct
// allocata nel task. I globali di un gioco occupano RAM interna anche mentre
// ne gira un altro, e oltre la soglia la VRAM del PC ENGINE finisce in PSRAM
// ([[feedback_pce_lento_globali_soglia_vram]]).
struct GpIo {                         // Namco 56XX / 58XX (namcoio.cpp)
    uint8_t ram[16];
    int lastcoins, lastbuttons, credits;
    int coins[2], coins_per_cred[2], creds_per_coin[2];
};
struct GpStella { int16_t x, y; uint16_t col; uint8_t set, pad; };
struct GpVoce { uint32_t cnt; };

struct GpStato {
    m6809_state cpu[3];               // 0 main, 1 sub, 2 sub2 (suono)
    int     resto[3];                 // cicli gia' fatti oltre la fetta
    uint8_t mem[0x2000];              // $0000-$07FF videoram, $0800-$1FFF spriteram
    uint8_t snd_ram[0x3C0];           // 15XX $040-$3FF: RAM condivisa vera
    uint8_t soundregs[0x40];          // 15XX $000-$03F: i registri delle voci
    uint8_t cio3[16];                 // custom #3 a $6820
    GpIo    io[2];                    // 0 = 56XX ($6800), 1 = 58XX ($6810)
    uint8_t main_irq_mask, sub_irq_mask, sub2_irq_mask;
    uint8_t subs_reset;               // 1 = sub e sub2 tenute in reset
    uint8_t io_reset;                 // 1 = 56XX/58XX tenuti in reset
    uint8_t snd_enable;               // sound_enable_w del 15XX
    uint8_t keys;                     // pulsanti, campionati UNA volta per quadro
    uint8_t starfield_control[4];
    int     star_count, starfield_framecount;
    GpStella stars[GP_MAX_STARS];
    // l'esplosione: la ARMA l'emulazione, la consuma il task audio
    volatile uint32_t bang_pos;       // 0xFFFFFFFF = ferma
    volatile uint32_t bang_seq;       // ogni scrittura «bang» la fa ripartire

    // ⛔⛔ Anche i PUNTATORI stanno qui: come variabili `static` erano 88 byte
    // di globali in piu' (154.800 -> 154.888) a carico di tutti gli altri
    // giochi. Le macro omonime qui sotto lasciano il codice com'e'
    // (la cura di GALAXIAN del 25/09).
    uint8_t  *rom_main, *rom_sub, *rom_sub2;
    uint16_t *tiles;                  // [512][8]     2 bit/pixel, ruotati
    uint32_t *sprites;                // [384][16][2] 4 bit/pixel, ruotati
    uint8_t  *cmapbin;                // vedi romconv_gaplus.py
    int8_t   *wavetab;                // [8][32]
    int16_t  *bang;
    uint32_t  bang_n;
    uint16_t *fb, *gamebuf;
    size_t    fb_sz, gb_sz;
#if GP_HAS_PPA
    ppa_client_handle_t ppa;
    bool      ppa_ok;
#endif
    bool      ppa_direct;
    void     *panel_fb;
    int       vol_ultimo;             // barra del volume: ultimo riempimento disegnato
    // audio
    bool      audio_ok;
    int16_t  *aud_out;
    GpVoce    voci[8];
    uint32_t  bang_seq_visto;
    int16_t   rs_prev, rs_cur;
    uint32_t  rs_frac;
};
static GpStato *S = nullptr;          // l'UNICO globale di questo gioco

#define rom_main       (S->rom_main)
#define rom_sub        (S->rom_sub)
#define rom_sub2       (S->rom_sub2)
#define tiles          (S->tiles)
#define sprites        (S->sprites)
#define cmapbin        (S->cmapbin)
#define wavetab        (S->wavetab)
#define bang           (S->bang)
#define bang_n         (S->bang_n)
#define fb             (S->fb)
#define gamebuf        (S->gamebuf)
#define fb_sz          (S->fb_sz)
#define gb_sz          (S->gb_sz)
#define ppa            (S->ppa)
#define ppa_ok         (S->ppa_ok)
#define ppa_direct     (S->ppa_direct)
#define panel_fb       (S->panel_fb)
#define vol_ultimo     (S->vol_ultimo)
#define audio_ok       (S->audio_ok)
#define aud_out        (S->aud_out)
#define voci           (S->voci)
#define bang_seq_visto (S->bang_seq_visto)
#define rs_prev        (S->rs_prev)
#define rs_cur         (S->rs_cur)
#define rs_frac        (S->rs_frac)

#define CM_TILE(g)    ((const uint16_t *)cmapbin + 4 * (g))
#define CM_SPR(g)     ((const uint16_t *)(cmapbin + 512) + 8 * (g))
#define CM_TMASK(g)   (cmapbin[1536 + (g)])
#define CM_SMASK(g)   (cmapbin[1600 + (g)])
#define CM_FONDO      (*(const uint16_t *)(cmapbin + 1664))

// ---------------------------------------------------------------- bus 6809
// Trascritto da `m6809_read/write` di Claudio e confrontato con le address_map
// di MAME (cpu1_map, cpu2_map, cpu3_map). L'istanza si riconosce dal puntatore.
static void gp_io_reset(void)
{
    for (int c = 0; c < 2; c++) {
        GpIo *io = &S->io[c];
        memset(io->ram, 0, sizeof(io->ram));
        io->lastcoins = io->lastbuttons = io->credits = 0;
        io->coins[0] = io->coins[1] = 0;
        io->coins_per_cred[0] = io->coins_per_cred[1] = 1;
        io->creds_per_coin[0] = io->creds_per_coin[1] = 1;
    }
}

// customio_3_r di gaplus_m.cpp
static uint8_t gp_cio3_r(uint8_t off)
{
    const uint8_t mode = S->cio3[8];
    switch (off) {
        case 0:  return GP_IN2;
        case 1:  return (mode == 2) ? S->cio3[1] : 0x0F;
        case 2:  return (mode == 2) ? 0x0F : 0x0E;
        case 3:  return (mode == 2) ? S->cio3[3] : 0x01;
        default: return S->cio3[off];
    }
}

static uint8_t gp_15xx_r(uint16_t o)
{
    o &= 0x03FF;
    return (o < 0x40) ? S->soundregs[o] : S->snd_ram[o - 0x40];
}
static void gp_15xx_w(uint16_t o, uint8_t v)
{
    o &= 0x03FF;
    if (o < 0x40) S->soundregs[o] = v;
    else          S->snd_ram[o - 0x40] = v;
}

static uint8_t gp_rd(m6809_state *s, uint16_t a)
{
    if (s == &S->cpu[1]) {                               // sub
        if (a < 0x2000)  return S->mem[a];
        if (a >= 0xA000) return rom_sub[a - 0xA000];
        return 0xFF;
    }
    if (s == &S->cpu[2]) {                               // sub2 (suono)
        if (a < 0x0400)  return gp_15xx_r(a);
        if (a >= 0xE000) return rom_sub2[a - 0xE000];
        return 0xFF;                                     // watchdog
    }
    // main
    if (a < 0x2000)                return S->mem[a];
    if ((a & 0xFC00) == 0x6000)    return gp_15xx_r(a);
    if ((a & 0xFFF0) == 0x6800)    return 0xF0 | S->io[0].ram[a & 0x0F];   // namcoio_1 = 56XX
    if ((a & 0xFFF0) == 0x6810)    return 0xF0 | S->io[1].ram[a & 0x0F];   // namcoio_2 = 58XX
    if ((a & 0xFFF0) == 0x6820)    return gp_cio3_r(a & 0x0F);
    if (a >= 0xA000)               return rom_main[a - 0xA000];
    return 0xFF;                                         // watchdog / vuoto
}

static void gp_sub_reset(void);

static void gp_wr(m6809_state *s, uint16_t a, uint8_t v)
{
    if (s == &S->cpu[1]) {                               // sub
        if (a < 0x2000) { S->mem[a] = v; return; }
        if ((a & 0xF000) == 0x6000) {                    // irq_2_ctrl_w: bit 0
            S->sub_irq_mask = a & 1;
            if (!S->sub_irq_mask) S->cpu[1].irq_pending = 0;
        }
        return;
    }
    if (s == &S->cpu[2]) {                               // sub2 (suono)
        if (a < 0x0400) { gp_15xx_w(a, v); return; }
        if (a >= 0x4000 && a < 0x8000) {                 // irq_3_ctrl_w: !bit 13
            S->sub2_irq_mask = (a & 0x2000) ? 0 : 1;
            if (!S->sub2_irq_mask) S->cpu[2].irq_pending = 0;
        }
        return;                                          // watchdog / ROM
    }
    // main
    if (a < 0x2000) { S->mem[a] = v; return; }
    if ((a & 0xFC00) == 0x6000) { gp_15xx_w(a, v); return; }
    if ((a & 0xFFF0) == 0x6800) { S->io[0].ram[a & 0x0F] = v & 0x0F; return; }
    if ((a & 0xFFF0) == 0x6810) { S->io[1].ram[a & 0x0F] = v & 0x0F; return; }
    if ((a & 0xFFF0) == 0x6820) {                        // customio_3_w
        const uint8_t off = a & 0x0F;
        if (off == 9 && v >= 0x0F) S->bang_seq++;        // m_samples->start(0,0)
        S->cio3[off] = v;
        return;
    }
    if ((a & 0xF000) == 0x7000) {                        // irq_1_ctrl_w: !bit 11
        S->main_irq_mask = (a & 0x0800) ? 0 : 1;
        if (!S->main_irq_mask) S->cpu[0].irq_pending = 0;
        return;
    }
    if ((a & 0xF000) == 0x8000) {                        // sreset_w: !bit 11
        const uint8_t gira = (a & 0x0800) ? 0 : 1;
        if (gira && S->subs_reset) gp_sub_reset();       // linea di reset rilasciata
        S->subs_reset = !gira;
        S->snd_enable = gira;
        return;
    }
    if ((a & 0xF000) == 0x9000) {                        // freset_w: !bit 11
        const uint8_t in_reset = (a & 0x0800) ? 1 : 0;
        if (in_reset && !S->io_reset) gp_io_reset();
        S->io_reset = in_reset;
        return;
    }
    if ((a & 0xF800) == 0xA000) {                        // starfield_control_w
        S->starfield_control[a & 3] = v;
        return;
    }
}

static uint8_t gp_op(m6809_state *s, uint16_t a) { return gp_rd(s, a); }

static const M6809Bus GP_BUS = { gp_rd, gp_wr, gp_op };

static void gp_sub_reset(void)
{
    m6809_reset(&S->cpu[1]);
    m6809_reset(&S->cpu[2]);
    S->resto[1] = S->resto[2] = 0;
}

// ---------------------------------------------------------------- chip I/O
// namcoio.cpp: 56XX e 58XX, trascritti (sono identici a quelli di Claudio).
// Porte a 4 bit ATTIVE BASSE. 56XX: 0 COINS, 1 P1, 2 P2, 3 BUTTONS.
// 58XX: 0 DSWA_HIGH, 1 DSWB_LOW, 2 DSWB_HIGH, 3 DSWA_LOW.
static uint8_t gp_io_in(int chip, int port)
{
    if (chip == 0) {
        const uint8_t k = S->keys;
        uint8_t v = 0x0F;
        switch (port) {
            case 0: if (k & B_COIN)  v &= ~0x01; break;          // COIN1
            case 1: if (k & B_UP)    v &= ~0x01;
                    if (k & B_RIGHT) v &= ~0x02;
                    if (k & B_DOWN)  v &= ~0x04;
                    if (k & B_LEFT)  v &= ~0x08; break;
            case 2: break;                                       // P2: cocktail
            case 3: if (k & B_FIRE)  v &= ~0x01;                 // BUTTON1
                    if (k & B_START) v &= ~0x04; break;          // START1
        }
        return v;
    }
    switch (port) {
        case 0: return GP_DSWA_HIGH;
        case 1: return GP_DSWB_LOW;
        case 2: return GP_DSWB_HIGH;
        default: return GP_DSWA_LOW;
    }
}

static void gp_handle_coins(int chip, int swap)
{
    GpIo *c = &S->io[chip];
    int credit_add = 0, credit_sub = 0;

    int val = ~gp_io_in(chip, 0);
    int toggled = val ^ c->lastcoins;
    c->lastcoins = val;
    if (val & toggled & 0x01) {
        c->coins[0]++;
        if (c->coins[0] >= (c->coins_per_cred[0] & 7)) {
            credit_add = c->creds_per_coin[0] - (c->coins_per_cred[0] >> 3);
            c->coins[0] -= c->coins_per_cred[0] & 7;
        } else if (c->coins_per_cred[0] & 8) credit_add = 1;
    }
    if (val & toggled & 0x02) {
        c->coins[1]++;
        if (c->coins[1] >= (c->coins_per_cred[1] & 7)) {
            credit_add = c->creds_per_coin[1] - (c->coins_per_cred[1] >> 3);
            c->coins[1] -= c->coins_per_cred[1] & 7;
        } else if (c->coins_per_cred[1] & 8) credit_add = 1;
    }
    if (val & toggled & 0x08) credit_add = 1;

    val = ~gp_io_in(chip, 3);
    toggled = val ^ c->lastbuttons;
    c->lastbuttons = val;
    if (c->ram[9] == 0) {
        if (val & toggled & 0x04)      { if (c->credits >= 1) credit_sub = 1; }
        else if (val & toggled & 0x08) { if (c->credits >= 2) credit_sub = 2; }
    }
    c->credits += credit_add - credit_sub;

    c->ram[0 ^ swap] = (uint8_t)((c->credits / 10) & 0x0F);
    c->ram[1 ^ swap] = (uint8_t)((c->credits % 10) & 0x0F);
    if (credit_add) c->ram[2 ^ swap] = (uint8_t)(credit_add & 0x0F);
    if (credit_sub) c->ram[3 ^ swap] = (uint8_t)(credit_sub & 0x0F);
    c->ram[4] = (uint8_t)(~gp_io_in(chip, 1) & 0x0F);
    c->ram[5] = (uint8_t)((((val & 0x05) << 1) | (val & toggled & 0x05)) & 0x0F);
    c->ram[6] = (uint8_t)(~gp_io_in(chip, 2) & 0x0F);
    c->ram[7] = (uint8_t)(((val & 0x0A) | ((val & toggled & 0x0A) >> 1)) & 0x0F);
}

static void gp_run_56xx(void)
{
    GpIo *c = &S->io[0];
    switch (c->ram[8]) {
        case 1:
            for (int p = 0; p < 4; p++) c->ram[p] = (uint8_t)(~gp_io_in(0, p) & 0x0F);
            break;
        case 2:
            c->coins_per_cred[0] = c->ram[9];  c->creds_per_coin[0] = c->ram[10];
            c->coins_per_cred[1] = c->ram[11]; c->creds_per_coin[1] = c->ram[12];
            break;
        case 4:
            gp_handle_coins(0, 0);
            break;
        case 8: {
            int sum = 0;
            for (int i = 9; i < 16; i++) sum += c->ram[i];
            c->ram[0] = (uint8_t)((sum >> 4) & 0x0F);
            c->ram[1] = (uint8_t)(sum & 0x0F);
            break;
        }
        case 9:
            for (int p = 0; p < 4; p++) {
                c->ram[2 * p]     = (uint8_t)(~gp_io_in(0, p) & 0x0F);
                c->ram[2 * p + 1] = (uint8_t)(~gp_io_in(0, p) & 0x0F);
            }
            break;
        default: break;
    }
}

static void gp_run_58xx(void)
{
    GpIo *c = &S->io[1];
    switch (c->ram[8]) {
        case 1:
            for (int p = 0; p < 4; p++) c->ram[4 + p] = (uint8_t)(~gp_io_in(1, p) & 0x0F);
            break;
        case 2:
            c->coins_per_cred[0] = c->ram[9];  c->creds_per_coin[0] = c->ram[10];
            c->coins_per_cred[1] = c->ram[11]; c->creds_per_coin[1] = c->ram[12];
            break;
        case 3:
            gp_handle_coins(1, 2);
            break;
        case 4:
            for (int p = 0; p < 4; p++) {
                c->ram[2 * p]     = (uint8_t)(~gp_io_in(1, p) & 0x0F);
                c->ram[2 * p + 1] = (uint8_t)(~gp_io_in(1, p) & 0x0F);
            }
            break;
        case 5: {                      // bootup check: XOR pilotati da un LFSR
            #define NEXT(n) ((((n) & 1) ? (n) ^ 0x90 : (n)) >> 1)
            int i, n, rng, seed;
            n = (c->ram[9] * 16 + c->ram[10]) & 0x7F;
            seed = 0x22;
            for (i = 0; i < n; i++) seed = NEXT(seed);
            for (i = 1; i < 8; i++) {
                n = 0;
                rng = seed;
                if (rng & 1) n ^= ~c->ram[11];
                rng = NEXT(rng);
                seed = rng;
                if (rng & 1) n ^= ~c->ram[10];
                rng = NEXT(rng);
                if (rng & 1) n ^= ~c->ram[9];
                rng = NEXT(rng);
                if (rng & 1) n ^= ~c->ram[15];
                rng = NEXT(rng);
                if (rng & 1) n ^= ~c->ram[14];
                rng = NEXT(rng);
                if (rng & 1) n ^= ~c->ram[13];
                rng = NEXT(rng);
                if (rng & 1) n ^= ~c->ram[12];
                c->ram[i] = (uint8_t)(~n & 0x0F);
            }
            c->ram[0] = 0x0;
            if (c->ram[9] == 0xF) c->ram[0] = 0xF;     // il «kludge for gaplus» di MAME
            #undef NEXT
            break;
        }
        default: break;
    }
}

// ---------------------------------------------------------------- esecuzione
// Le tre CPU avanzano a fette di 256 cicli, l'una dopo l'altra, col resto della
// fetta riportato alla successiva (l'idiom di `arkanoid.cpp:818`). Sub e sub2
// stanno ferme mentre la loro linea di reset e' tenuta.
static void gp_corri(int c, int fino)
{
    m6809_state *s = &S->cpu[c];
    int fatti = S->resto[c];
    while (fatti < fino) fatti += m6809_step(s);
    S->resto[c] = fatti - fino;
}

static void gp_fetta(int cicli)
{
    gp_corri(0, cicli);
    if (!S->subs_reset) {
        gp_corri(1, cicli);
        gp_corri(2, cicli);
    }
}

static void gp_stelle_vblank(void);

static void gp_run_frame(void)
{
    S->keys = bt_get_buttons();

    // vblank_irq (gapluso_state): IRQ a livello, tenuto finche' servito o
    // finche' il gioco non lo spegne dal suo registro.
    if (S->main_irq_mask) m6809_irq(&S->cpu[0]);
    if (!S->subs_reset) {
        if (S->sub_irq_mask)  m6809_irq(&S->cpu[1]);
        if (S->sub2_irq_mask) m6809_irq(&S->cpu[2]);
    }

    // 50 us di CPU, poi i due chip I/O eseguono il comando appena scritto
    gp_fetta(GP_CYC_IO);
    if (!S->io_reset) { gp_run_58xx(); gp_run_56xx(); }

    int fatti = GP_CYC_IO;
    while (fatti < GP_CYC_FRAME) {
        const int n = (GP_CYC_FRAME - fatti < GP_FETTA) ? (GP_CYC_FRAME - fatti) : GP_FETTA;
        gp_fetta(n);
        fatti += n;
    }

    gp_stelle_vblank();
}

// ---------------------------------------------------------------- disegno
// Il quadro di MAME e' 288x224 (x orizzontale) e il gioco e' ROT90: il nostro
// fb e' quello VERTICALE, con **px = 223 - y_mame, py = x_mame**. Grafica e
// coordinate si trasformano UNA volta, qui; il resto e' il driver alla lettera.
static inline void gp_px(int xm, int ym, uint16_t c)
{
    if ((unsigned)xm < 288u && (unsigned)ym < 224u)
        fb[(size_t)xm * GP_W + (223 - ym)] = c;
}

// gaplus_v.cpp: starfield_render()
static void gp_stelle_disegna(void)
{
    if (!(S->starfield_control[0] & 1)) return;
    for (int i = 0; i < S->star_count; i++) {
        const GpStella *st = &S->stars[i];
        if (st->set == 1 && S->starfield_control[2] != 0x85 && (i % 2) == 0) {
            const unsigned v = (unsigned)(S->starfield_framecount + i);
            const int b = ((v >> 3) & 1) ? 1 : 2;
            if ((v >> b) & 1) continue;
        }
        gp_px(st->x, st->y, st->col);
    }
}

// gaplus_v.cpp: screen_vblank() — fronte di discesa, una volta per quadro
static void gp_stelle_vblank(void)
{
    S->starfield_framecount++;
    if (!(S->starfield_control[0] & 1)) return;
    for (int i = 0; i < S->star_count; i++) {
        GpStella *st = &S->stars[i];
        switch (S->starfield_control[st->set + 1]) {
            case 0x87: break;
            case 0x85: case 0x86: st->x += 1; break;
            case 0x06: st->x += 2; break;
            case 0x80: st->x -= 1; break;
            case 0x82: st->x -= 2; break;
            case 0x81: st->x -= 3; break;
            case 0x9f: st->y += 3; break;
            case 0xaf: st->y -= 3; break;
        }
        if (st->x < 16)        st->x += 288 - 32;
        if (st->x >= 288 - 16) st->x -= 288 - 32;
        if (st->y < 0)         st->y += 224;
        if (st->y >= 224)      st->y -= 224;
    }
}

// tilemap 36x28 col `tilemap_scan` di gaplus_v.cpp. Nel fb verticale la colonna
// MAME `col` (0..35) e' la RIGA di tile, la riga MAME `row` (0..27) sta alla
// colonna di tile 27-row.
static void gp_tiles(int categoria)
{
    for (int col = 0; col < 36; col++) {
        for (int row = 0; row < 28; row++) {
            int r = row + 2, c = col - 2, idx;
            if (c & 0x20) idx = r + ((c & 0x1F) << 5);
            else          idx = c + (r << 5);
            const uint8_t attr = S->mem[0x400 + idx];
            if (((attr >> 6) & 1) != categoria) continue;
            const int code = S->mem[idx] + ((attr & 0x80) << 1);
            const int gr = attr & 0x3F;
            const uint16_t *pal = CM_TILE(gr);
            const uint8_t trasp = CM_TMASK(gr);
            const uint16_t *t = tiles + 8 * code;
            uint16_t *p = fb + (size_t)(8 * col) * GP_W + 8 * (27 - row);
            for (int y = 0; y < 8; y++, p += GP_W) {
                unsigned pix = t[y];
                for (int x = 0; x < 8; x++, pix >>= 2) {
                    const int pen = pix & 3;
                    if (!((trasp >> pen) & 1)) p[x] = pal[pen];
                }
            }
        }
    }
}

// gaplus_v.cpp: draw_sprites(), alla lettera. Gli sprite sono memorizzati
// ruotati (rot[y][x] = mame[15-x][y]), quindi il pixel MAME (colonna i, riga j)
// e' rot[i][15-j]: un nibble per pixel, x=0 nel nibble basso.
static void gp_sprite_1(int code, int color, int flipx, int flipy, int sx, int sy)
{
    code %= GP_NUM_SPR;                                  // gfx_element::get_data
    const uint32_t *spr = sprites + (size_t)code * 32;
    const uint16_t *pal = CM_SPR(color);
    const uint8_t trasp = CM_SMASK(color);
    for (int i = 0; i < 16; i++) {
        const int xm = sx + i;
        if ((unsigned)xm >= 288u) continue;
        const int sc = flipx ? 15 - i : i;               // colonna sorgente
        const uint32_t w0 = spr[2 * sc], w1 = spr[2 * sc + 1];
        uint16_t *riga = fb + (size_t)xm * GP_W;
        for (int j = 0; j < 16; j++) {
            const int ym = sy + j;
            if ((unsigned)ym >= 224u) continue;
            const int sr = flipy ? 15 - j : j;           // riga sorgente
            const int k = 15 - sr;                       // colonna ruotata
            const int pen = (k < 8 ? (w0 >> (4 * k)) : (w1 >> (4 * (k - 8)))) & 7;
            if (!((trasp >> pen) & 1)) riga[223 - ym] = pal[pen];
        }
    }
}

static void gp_sprites(void)
{
    static const uint8_t gfx_offs[2][2] = { { 0, 1 }, { 2, 3 } };
    const uint8_t *spriteram   = S->mem + 0x0800 + 0x780;
    const uint8_t *spriteram_2 = spriteram + 0x800;
    const uint8_t *spriteram_3 = spriteram_2 + 0x800;
    // ⚠️ flip_screen (spriteram[0x1f7f-0x800] & 1) lo accende solo il cocktail:
    // il banco conta se compare mai.
    for (int offs = 0; offs < 0x80; offs += 2) {
        if (spriteram_3[offs + 1] & 2) continue;
        const int sprite = spriteram[offs] | ((spriteram_3[offs] & 0x40) << 2);
        const int color  = spriteram[offs + 1] & 0x3F;
        const int sx     = spriteram_2[offs + 1] + 0x100 * (spriteram_3[offs + 1] & 1) - 71;
        int       sy     = 256 - spriteram_2[offs] - 8;
        const int flipx  = spriteram_3[offs] & 1;
        const int flipy  = (spriteram_3[offs] >> 1) & 1;
        const int sizex  = (spriteram_3[offs] >> 3) & 1;
        const int sizey  = (spriteram_3[offs] >> 5) & 1;
        const int dup    = spriteram_3[offs] & 0x80;
        sy -= 16 * sizey;
        sy = (sy & 0xFF) - 32;
        for (int y = 0; y <= sizey; y++)
            for (int x = 0; x <= sizex; x++)
                gp_sprite_1(sprite + (dup ? 0 : gfx_offs[y ^ (sizey * flipy)][x ^ (sizex * flipx)]),
                            color, flipx, flipy, sx + 16 * x, sy + 16 * y);
    }
}

// screen_update(): fondo (pen 0), stelle, caratteri bassi, sprite, caratteri alti
static void gp_render(void)
{
    const uint32_t f2 = (uint32_t)CM_FONDO | ((uint32_t)CM_FONDO << 16);
    uint32_t *q = (uint32_t *)fb;
    for (size_t i = 0; i < (size_t)GP_W * GP_H / 2; i++) q[i] = f2;
    gp_stelle_disegna();
    gp_tiles(0);
    gp_sprites();
    gp_tiles(1);
}

// ---------------------------------------------------------------- scala/blit
static void gp_scale(void)
{
#if GP_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};
        op.in.buffer          = fb;
        op.in.pic_w           = GP_W;  op.in.pic_h   = GP_H;
        op.in.block_w         = GP_W;  op.in.block_h = GP_H;
        op.in.block_offset_x  = 0;     op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? GP_OX : 0;
        op.out.block_offset_y = direct ? GP_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = GP_ROT_PPA;
        // ⚠️ Con 90/270 gli assi si scambiano ([[ppa_srm_ordine_operazioni]]).
        op.scale_x            = (float)GH / (float)GP_W;      // 588/224 = 2,625
        op.scale_y            = (float)GW / (float)GP_H;      // 756/288 = 2,625
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) { ppa_direct = direct; return; }
        ppa_ok = false;
    }
#endif
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)GP_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)GP_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)y * ystep) >> 16) * GP_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void gp_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(GP_OX, GP_OY, GP_OX + GW, GP_OY + GH, gamebuf);
}

// ⛔⛔ La barra del volume va nella BANDA NERA del pannello, in pixel di
// PANNELLO: il criterio e' **come sta il monitor**, e qui e' girato come su
// GALAXIAN, da cui e' copiata ([[feedback_barra_volume_player_autonomi]]).
static void gp_vol_bar_pannello(void)
{
    const bool acceso = bt_vol_mode();
    const int  fill   = acceso ? bt_vol_pct() : -1;
    if (fill == vol_ultimo) return;
    vol_ultimo = fill;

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
// ⭐ Namco 15XX trascritto da `sound/namco.cpp`: clock 24.000 Hz, contatore a 15
// bit di frazione (a 24 kHz `m_f_fracbits` vale 15 rispetto all'uscita), 32
// campioni per forma d'onda, voce = forma(-8..7) x volume(0..15). Si sintetizza
// a **24 kHz**, come il chip, e si ricampiona 3:4 verso i 32 kHz dell'I2S; il
// campione dell'esplosione sta gia' a 24 kHz ([[feedback_adattare_il_ritmo_non_le_costanti]]).
// LIVELLI nel rapporto di MAME: il 15XX esce come somma/1024 (MIX_RES =
// 128 x 8 voci) con route 1.0, i samples come campione/32768 con route 0.80.
// In int16 cio' fa **voce x 32** e **bang x 0,8**; GP_GAIN_NUM/DEN abbassa i
// due INSIEME per stare in famiglia con gli altri giochi senza toccare il
// rapporto (il banco misura il picco).
#define GP_SYNTH_RATE 24000
#define GP_OUT_FRAMES 256
// ⭐ MISURATO col banco (`mk_gptest.py audio`): a 1/2 la partita usciva a picco
// 15.556, il DOPPIO degli altri giochi (Phoenix 7.686, Galaxian 6.240, Lady Bug
// 7.348). 1/4 la riporta in famiglia; il rapporto 15XX/esplosione resta MAME.
#define GP_GAIN_NUM   1
#define GP_GAIN_DEN   4

static int16_t gp_synth_sample(void)
{
    int32_t wsg = 0;
    // ⚠️ `snd_enable` e i registri li scrive l'emulazione sull'ALTRO core:
    // si leggono volatile, o il compilatore li congela per tutto il blocco.
    if (*(volatile uint8_t *)&S->snd_enable) {
        const volatile uint8_t *r = S->soundregs;
        for (int ch = 0; ch < 8; ch++) {
            const int vol = r[ch * 8 + 3] & 0x0F;
            const uint32_t freq = (uint32_t)r[ch * 8 + 4] | ((uint32_t)r[ch * 8 + 5] << 8) |
                                  ((uint32_t)(r[ch * 8 + 6] & 0x0F) << 16);
            if (vol) {
                const int8_t *w = wavetab + 32 * ((r[ch * 8 + 6] >> 4) & 7);
                wsg += w[(voci[ch].cnt >> 15) & 0x1F] * vol;
                voci[ch].cnt += freq;                       // come namco_update_one:
            }                                               // solo le voci accese avanzano
        }
    }
    int32_t value = wsg * 32;

    // il campione riparte a ogni scrittura «bang» (samples->start(0,0))
    const uint32_t seq = S->bang_seq;
    if (seq != bang_seq_visto) { bang_seq_visto = seq; S->bang_pos = 0; }
    uint32_t pos = S->bang_pos;
    if (bang && pos < bang_n) {
        value += (int32_t)bang[pos] * 4 / 5;
        S->bang_pos = pos + 1;
    }

    value = value * GP_GAIN_NUM / GP_GAIN_DEN;
    if (value >  32767) value =  32767;
    if (value < -32768) value = -32768;
    return (int16_t)value;
}

// Ricampionatore lineare 24 -> 32 kHz, rapporto ESATTO 3/4 (quello di GALAXIAN).
#define RS_STEP ((uint32_t)((GP_SYNTH_RATE << 16) / 32000))   // 49152

static void gp_audio_block(void)
{
    for (int i = 0; i < GP_OUT_FRAMES; i++) {
        const int32_t d = (int32_t)rs_cur - (int32_t)rs_prev;
        const int16_t s = (int16_t)((int32_t)rs_prev + ((d * (int32_t)(rs_frac >> 8)) >> 8));
        aud_out[2 * i] = aud_out[2 * i + 1] = s;
        rs_frac += RS_STEP;
        while (rs_frac >= 0x10000) {
            rs_frac -= 0x10000;
            rs_prev = rs_cur;
            rs_cur  = gp_synth_sample();
        }
    }
    // ⭐ La write BLOCCA: e' l'orologio ([[feedback_task_audio_indietro_watchdog]]).
    audio_pce_write(aud_out, GP_OUT_FRAMES);
}

static void gp_audio_init(void)
{
    // ⛔⛔⛔ L'audio PRIMA del framebuffer ([[feedback_audio_muto_e_ram_interna]]).
    audio_pce_begin();
    const size_t n = GP_OUT_FRAMES * 2 * sizeof(int16_t);
    aud_out = (int16_t *)heap_caps_calloc(1, n, MALLOC_CAP_INTERNAL);
    if (!aud_out) aud_out = (int16_t *)heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM);
    audio_ok = (aud_out != nullptr);
    if (!audio_ok) return;
    memset(voci, 0, sizeof(voci));
    rs_prev = rs_cur = 0; rs_frac = 0;
    bang_seq_visto = S->bang_seq;
}

static void gp_audio_task(void *arg) { (void)arg; for (;;) gp_audio_block(); }

// ---------------------------------------------------------------- caricamento
static bool gp_load_all(char *err, size_t errlen)
{
    struct F { const char *p; size_t n; void **dst; bool calda; };
    const F FILES[] = {
        // ⭐ I buffer letti a ogni pixel o a ogni campione vanno in RAM INTERNA
        // ([[feedback_ottimizzare_contando_accessi]]); gli sprite (pochi pixel
        // per quadro) e l'esplosione in PSRAM.
        { "/sdcard/gaplus/tiles.bin",   GP_NUM_TILES * 8 * 2,      (void **)&tiles,   true  },
        { "/sdcard/gaplus/cmap.bin",    1668,                      (void **)&cmapbin, true  },
        { "/sdcard/gaplus/wave.bin",    256,                       (void **)&wavetab, true  },
        { "/sdcard/gaplus/sprites.bin", GP_NUM_SPR * 16 * 2 * 4,   (void **)&sprites, false },
    };
    if (!sd_mount_ready()) { snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED")); return false; }

    for (size_t i = 0; i < sizeof(FILES) / sizeof(FILES[0]); i++) {
        *FILES[i].dst = heap_caps_malloc(FILES[i].n, FILES[i].calda ? MALLOC_CAP_INTERNAL : MALLOC_CAP_SPIRAM);
        if (!*FILES[i].dst) *FILES[i].dst = heap_caps_malloc(FILES[i].n, MALLOC_CAP_SPIRAM);
        if (!*FILES[i].dst) { snprintf(err, errlen, TR("MEMORIA ESAURITA", "OUT OF MEMORY")); return false; }
        if (sd_read_exact(FILES[i].p, *FILES[i].dst, FILES[i].n) != FILES[i].n) {
            snprintf(err, errlen, TR("MANCA/ERRATO %s", "MISSING/BAD %s"), FILES[i].p + 8);
            return false;
        }
    }

    // stelle: conteggio + 250 voci da 8 byte
    uint8_t *st = (uint8_t *)heap_caps_malloc(2 + 8 * GP_MAX_STARS, MALLOC_CAP_SPIRAM);
    if (!st) { snprintf(err, errlen, TR("MEMORIA ESAURITA", "OUT OF MEMORY")); return false; }
    if (sd_read_exact("/sdcard/gaplus/stars.bin", st, 2 + 8 * GP_MAX_STARS) != 2 + 8 * GP_MAX_STARS) {
        heap_caps_free(st);
        snprintf(err, errlen, TR("MANCA/ERRATO gaplus/stars.bin", "MISSING/BAD gaplus/stars.bin"));
        return false;
    }
    int n = st[0] | (st[1] << 8);
    if (n > GP_MAX_STARS) n = GP_MAX_STARS;
    S->star_count = n;
    for (int i = 0; i < n; i++) {
        const uint8_t *e = st + 2 + 8 * i;
        S->stars[i].x   = (int16_t)(e[0] | (e[1] << 8));
        S->stars[i].y   = (int16_t)(e[2] | (e[3] << 8));
        S->stars[i].col = (uint16_t)(e[4] | (e[5] << 8));
        S->stars[i].set = e[6];
    }
    heap_caps_free(st);

    // ⚠️ L'esplosione ha una lunghezza che dipende dal campione: `sd_read_exact`
    // vuole la dimensione ESATTA, quindi si legge il file intero
    // ([[fantasy_cabinatone_port]]: «MANCA ERRATO voce.bin» col file perfetto).
    size_t nb = 0;
    bang = (int16_t *)sd_read_rom("/sdcard/gaplus/bang.bin", &nb);
    if (!bang || nb < 2) { snprintf(err, errlen, TR("MANCA/ERRATO gaplus/bang.bin", "MISSING/BAD gaplus/bang.bin")); return false; }
    bang_n = (uint32_t)(nb / 2);
    return true;
}

// ⭐ I tre programmi vanno in RAM interna se c'e' posto (si leggono a ogni
// fetch delle tre CPU), altrimenti in PSRAM: si caricano DOPO il framebuffer,
// che e' il buffer piu' caldo di tutti.
static bool gp_load_rom(char *err, size_t errlen)
{
    struct F { const char *p; size_t n; uint8_t **dst; };
    const F FILES[] = {
        { "/sdcard/gaplus/main.bin", 0x6000, &rom_main },
        { "/sdcard/gaplus/sub.bin",  0x6000, &rom_sub  },
        { "/sdcard/gaplus/sub2.bin", 0x2000, &rom_sub2 },
    };
    for (size_t i = 0; i < 3; i++) {
        *FILES[i].dst = (uint8_t *)heap_caps_malloc(FILES[i].n, MALLOC_CAP_INTERNAL);
        if (!*FILES[i].dst) *FILES[i].dst = (uint8_t *)heap_caps_malloc(FILES[i].n, MALLOC_CAP_SPIRAM);
        if (!*FILES[i].dst) { snprintf(err, errlen, TR("MEMORIA ESAURITA", "OUT OF MEMORY")); return false; }
        if (sd_read_exact(FILES[i].p, *FILES[i].dst, FILES[i].n) != FILES[i].n) {
            snprintf(err, errlen, TR("MANCA/ERRATO %s", "MISSING/BAD %s"), FILES[i].p + 8);
            return false;
        }
    }
    return true;
}

// Stato all'accensione, come `machine_reset()` + reset dei device di MAME.
static void gp_reset(void)
{
    S->main_irq_mask = S->sub_irq_mask = S->sub2_irq_mask = 0;
    S->subs_reset = 0;                // nessuno tiene la linea di reset all'avvio
    S->snd_enable = 1;                // «start with sound enabled» (namco.cpp)
    S->io_reset   = 0;
    S->bang_pos   = 0xFFFFFFFF;
    S->starfield_framecount = 0;
    gp_io_reset();
    m6809_bus_set(&GP_BUS);
    for (int c = 0; c < 3; c++) { m6809_reset(&S->cpu[c]); S->resto[c] = 0; }
}

// ---------------------------------------------------------------- messaggi
static void gp_text_direct(int x, int y, const char *s, uint16_t fg, int SCALA);

static void gp_fatal(const char *msg)
{
    lcd.clear_fb_black();
    for (int k = 0; k < 3; k++) {
        gp_text_direct(40, 240, "GAPLUS", 0xFFE0, 5);
        gp_text_direct(40, 320, msg, 0xF800, 3);
        gp_text_direct(40, 380, TR("START torna al menu", "START back to menu"), 0x8C51, 2);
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
//     GpStato (CPU, RAM, I/O, stelle) ~12.000
//     tiles + cmap + wave             10.116
//     aud_out                          1.024
//     fb (224x288x2)                 129.024   <- con ripiego in PSRAM
//     main + sub + sub2               57.344   <- con ripiego in PSRAM
//     ------------------------------------------
//                                    ~230.000 byte su ~305.000
// Sprite (48 KB), esplosione (62 KB) e gamebuf in PSRAM.
static void gp_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };

    lcd.clear_fb_black();
    gp_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                   TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    // ⛔⛔ PRIMA DI TUTTO `S`: `fb`, `fb_sz`, `audio_ok`... sono macro su
    // `S->...`, e qualunque riga che li tocca prima di questa scrive su nullptr.
    S = (GpStato *)heap_caps_calloc(1, sizeof(GpStato), MALLOC_CAP_INTERNAL);
    if (!S) S = (GpStato *)heap_caps_calloc(1, sizeof(GpStato), MALLOC_CAP_SPIRAM);
    if (!S) gp_fatal(TR("RAM ESAURITA", "RAM FULL"));
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)GP_W * GP_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);
    vol_ultimo = -2;                  // la barra non e' mai stata disegnata
    S->bang_pos = 0xFFFFFFFF;         // l'esplosione e' ferma (calloc la metterebbe a 0)

    if (!gp_load_all(err, sizeof(err))) gp_fatal(err);

#if GP_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    bt_input_begin();

    // ⛔⛔⛔ Audio e STACK del suo task PRIMA del framebuffer e delle ROM: le ROM
    // provano la RAM interna con ripiego, e un allocatore avido che passa
    // davanti lascia l'audio senza stack — e' cosi' che XEVIOUS e' diventato
    // muto il 25/09 ([[feedback_audio_muto_e_ram_interna]],
    // [[feedback_stack_task_prenotato_per_primo]]). Il task legge solo `S`,
    // `wavetab` e `bang`, gia' pronti; finche' `gp_reset()` non accende il
    // 15XX (`snd_enable`, a 0 dalla calloc) produce silenzio.
    // La create si CONTROLLA.
    gp_audio_init();
    if (audio_ok) {
        if (xTaskCreatePinnedToCore(gp_audio_task, "gp_audio", 4096,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            audio_ok = false;
    }

    fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    if (!fb || !gamebuf) gp_fatal(TR("MEMORIA VIDEO ESAURITA", "OUT OF VIDEO MEMORY"));
    memset(fb, 0, fb_sz); memset(gamebuf, 0, gb_sz);

    if (!gp_load_rom(err, sizeof(err))) gp_fatal(err);
    gp_reset();

    lcd.clear_fb_black();

    uint32_t fcount = 0;
    int64_t start_held_since = 0;
    // ⭐⭐ L'ACCUMULATORE: emulazione a tempo VERO, non «un quadro per disegno»
    // ([[feedback_multi_step_emulation]]).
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
        for (int p = 0; p < passi; p++) gp_run_frame();

        gp_render();
        gp_scale();
        gp_flush();
        if (ppa_direct) gp_vol_bar_pannello();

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

void gaplus_start(void)
{
    xTaskCreatePinnedToCore(gp_task, "gaplus", 16384, nullptr, 5, nullptr, 1);
}

// ---------------------------------------------------------------- testo
#include "font8x8.h"
static void gp_text_direct(int x, int y, const char *s, uint16_t fg, int SCALA)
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

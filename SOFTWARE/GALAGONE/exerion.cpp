// ============================================================================
// exerion.cpp — EXERION (Jaleco 1983) sul CABINATONE, menu SHOOT'EM UP.
//
// ⭐⭐ GIOCO MAI PORTATO PRIMA, in nessun progetto di questo PC: non c'e' un
// porting che gira da trascrivere, quindi l'EMULAZIONE viene riga per riga dal
// driver MAME di OGGI (`src/mame/jaleco/exerion.cpp`, [[feedback_mame_driver_source]])
// e il GUSCIO (task, caricamento da SD, scala/blit, barra del volume, uscita)
// da PHOENIX, che sul cabinato gira ed e' lo stesso caso: ROT90 con il buffer
// ORIZZONTALE ([[feedback_porta_non_riprogettare]]).
//
// L'hardware, letto ALLA FONTE:
//   GAME( 1983, exerion, 0, exerion, exerion, exerion_state, init_exerion,
//         ROT90, "Jaleco", "Exerion", MACHINE_SUPPORTS_SAVE )
//   MASTER_CLOCK 19,968 MHz
//   Z80(maincpu, MASTER/6) + Z80(subcpu, MASTER/6)   -> 3,328 MHz ciascuno
//   set_raw(MASTER/3, 424, 96, 96+320, 256, 16, 240)
//     -> pixel 6,656 MHz, HTOTAL 424, VTOTAL 256, visibili X 96..415, Y 16..239
//     -> quadro **320 x 224**, ROT90: il giocatore vede **224 x 320**
//     -> 6.656.000 / (424 x 256) = **61,32 Hz**
//     -> la CPU va a META' del pixel clock: **212 cicli per riga**, 54.272 per quadro
//   2 x AY8910(MASTER/12 = 1,664 MHz), ognuno a 0,30 sull'uscita MONO.
//   ⭐ Confermato da fuori: lo screenshot di MAME (ADB) e' **224x320**.
//
// LE COSE CHE QUESTA MACCHINA HA E GLI ALTRI GIOCHI NO (tutte dal driver):
//  1) ⛔ NESSUN INTERRUPT VIDEO. Il main legge il VBLANK sul bit 0 di 0xB000,
//     il sub legge VBLANK e «SNMI» (funzione di HPOS!) a 0xA000. L'unico
//     interrupt e' l'NMI del GETTONE, e scatta al RILASCIO (`coin_inserted`:
//     `newval ? CLEAR_LINE : ASSERT_LINE`).
//  2) ⭐⭐ LO SFONDO E' UN EFFETTO RASTER: il sub CPU riscrive 13 latch
//     (0x8000-0x800C) RIGA PER RIGA, sincronizzandosi su SNMI, e MAME rende con
//     `update_partial(scanline - 1)` a ogni scrittura. Qui le due CPU girano a
//     fette di UNA RIGA e i latch si FOTOGRAFANO a fine riga: e' la stessa
//     semantica (la riga y usa i valori presenti alla prima scrittura che cade
//     in una riga successiva), e il disegno si fa poi una volta per quadro.
//  3) ⭐ «Protezione» sulla porta A dell'AY2 (`porta_r`/`portb_w`) e sulle
//     letture 0x6008-0x600B col PC a 0x4143 (`protection_r`): trascritte tali e
//     quali. Il PC a 0x4143 e' quello DOPO il fetch di `CP (HL)` a 0x4142
//     (controllato sulla ROM), e il core di Marat lo ha uguale.
//
// LE DIFFERENZE DA MAME, tutte dichiarate:
//  - sprite e caratteri si disegnano dallo stato preso a FINE RIGA 239 (inizio
//    del vblank), non a strisce: e' lo stato che MAME mostra se il main aggiorna
//    la RAM durante il vblank;
//  - audio: i due AY girano al passo dello stream di MAME (clock/8 = 208 kHz) e
//    si fa la MEDIA dei passi che cadono in ogni campione a 32 kHz;
//  - INPUT da `bt_get_buttons()` senza guardia su `bt_is_connected()`
//    ([[feedback_guardia_sbagliata_sull_input]]).
//
// ⛔ PREFISSO `EXR_`/`exr_`, NON `EX_`: l'enum degli opcode del core Z80 ha
// `EX_AF_AF`, `EX_DE_HL`, `EX_HL_xSP` ([[feedback_prefisso_macro_collide_con_enum]]).
// ⛔⛔⛔ ZERO GLOBALI GROSSI: tutto lo stato sta in `ExrStato`, allocato nel task
// ([[feedback_pce_lento_globali_soglia_vram]]). Un solo globale: il puntatore.
// ============================================================================
// ⚡ L'IDE compila a -Os: qui ci sono due interpreti Z80 e un mixer a 4 piani
// che lavora su 71.680 pixel per quadro.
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
  #define EXR_HAS_PPA 1
#else
  #define EXR_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "audio_pce.h"
#include "sd_rom.h"
#include "exerion.h"

extern "C" {
#include "cpus/z80/Z80.h"
}
#include "z80_bus.h"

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
// Quadro nativo 320 x 224 ORIZZONTALE, come lo rende MAME: X = raster - 96,
// Y = raster - 16.
#define EXR_W        320
#define EXR_H        224
#define EXR_X0       96              // hbend di set_raw
#define EXR_Y0       16              // vbend di set_raw
#define EXR_HTOTAL   424
#define EXR_VTOTAL   256
#define EXR_CYC_RIGA 212             // 424 pixel / 2 (CPU = MASTER/6, pixel = MASTER/3)

// ⭐ L'ANGOLO DEL PPA E' 180, e non per analogia: e' il caso di PHOENIX, che
// sul cabinato e' giusto con lo STESSO verso di montaggio — ROT90 e buffer
// ORIZZONTALE (a PHOENIX il 270 copiato da SUPER COBRA era costato un flash:
// [[feedback_costante_del_primo_caso]], contro-corollario Xevious). Il banco
// lo RIPROVA contro lo screenshot di MAME (`mk_extest.py titolo`).
// Con 180 gli assi NON si scambiano ([[ppa_srm_ordine_operazioni]]):
//   GW = 320 x 39/16 = **780**   GH = 224 x 42/16 = **588**
//   -> il giocatore vede 588 x 780, rapporto 0,7538 contro 0,75 (+0,5%).
// Sono gli stessi numeri di RAINBOW ISLANDS, che ha lo stesso quadro 320x224.
#define EXR_ROT_PPA PPA_SRM_ROTATION_ANGLE_180
#define GW    780
#define GH    588
#define EXR_OX ((LCD_H_RES - GW) / 2)
#define EXR_OY ((LCD_V_RES - GH) / 2)

// 1.000.000 x 424 x 256 / 6.656.000 = 16.307,7 us
#define FRAME_US 16308

// DIP dai default di INPUT_PORTS_START( exerion ):
//   DSW0 = 0x02 (3 vite, bonus 10000, facile, mobile verticale)
//   DSW1 = 1 gettone 1 credito (0x00) + i quattro bit «unused» attivi BASSI,
//          cioe' a riposo 1 (0xF0). Il bit 0 e' il VBLANK, attivo ALTO.
#define EXR_DSW0 0x02
#define EXR_DSW1 0xF0

// Le regioni che arrivano dalla microSD (romconv_exerion.py).
#define EXR_MAIN_SIZE 0x6000
#define EXR_SUB_SIZE  0x2000
#define EXR_CHR_SIZE  (512 * 8 * 2)
#define EXR_SPR_SIZE  (256 * 16 * 4)
#define EXR_BG_SIZE   0x8000
#define EXR_PAL_SIZE  (0x300 * 2 + 0x100 + 0x100)

// La RAM emulata delle due CPU, in un blocco solo.
#define EXR_M_MAIN    0x0000         // main 6000-67FF
#define EXR_M_VRAM    0x0800         // main 8000-87FF   videoram (64x32)
#define EXR_M_SPR     0x1000         // main 8800-8BFF   spriteram 8800-887F + RAM
#define EXR_M_SUB     0x1400         // sub  4000-47FF
#define EXR_M_SIZE    0x1C00

// La coda delle scritture agli AY (CPU sul core 1 -> task audio sul core 0).
#define EXR_AYQ       1024           // potenza di due

// ---------------------------------------------------------------- stato
// L'AY-3-8910 dalla parte dell'AUDIO: i campi di `tone_t`/`envelope_t` di
// MAME (ay8910.h), e nient'altro.
struct ExrTono {
    uint32_t period;
    uint8_t  volume;
    int32_t  count;
    uint8_t  duty_cycle, output;
};
struct ExrAy {
    uint8_t  regs[16];
    ExrTono  tone[3];
    uint32_t e_period;
    int32_t  e_count;
    int8_t   e_step;
    uint32_t e_volume;
    uint8_t  e_hold, e_alternate, e_attack, e_holding;
    uint8_t  count_noise, prescale_noise;
    uint32_t rng;
};
// ...e dalla parte della CPU: il latch dell'indirizzo e i registri che il main
// RILEGGE (solo l'AY2 a 0xD802) o che pilotano le porte.
struct ExrAyCpu {
    uint8_t  regs[16];
    uint8_t  latch, last_enable;
    bool     active;
};

struct ExrStato {
    Z80       cpu[2];               // 0 = main, 1 = sub (sfondo)
    int       cur;                  // quale CPU sta girando (idiom di blktiger)
    int       resto[2];
    uint8_t  *mainrom, *subrom;     // PSRAM: un accesso per fetch
    uint8_t  *mem;                  // RAM emulata, interna
    uint8_t  *bg;                   // 32 KB, interna: 4 letture per pixel
    uint16_t *chr;                  //  8 KB, interna
    uint32_t *spr;                  // 16 KB, interna
    uint8_t  *pal_blk;              //  2 KB, interna (il blocco letto da SD)
    uint16_t *pal;                  // 0x300 pen RGB565
    uint8_t  *spr_trasp;            // 0x100: pen sprite trasparente
    uint8_t  *mixer;                // PROM k4
    uint16_t *fb, *gamebuf;
    size_t    fb_sz, gb_sz;

    // video
    uint8_t   videoreg;             // c000: flip, banchi
    uint8_t   latches[13];          // m_background_latches
    int       vpos;
    bool      vblank;
    bool      preso;                // la riga corrente e' gia' stata fotografata
    uint8_t   lat[EXR_H][14];       // 13 latch + il flip, per riga visibile
    uint8_t   snap_vram[0x800];     // fotografia a fine riga 239
    uint8_t   snap_spr[0x80];
    uint8_t   snap_videoreg;
    uint16_t  bglut[4][256][4];     // decodifica dello sfondo, 8 KB (exr_bglut)

    // fra le due CPU
    uint8_t   soundlatch;

    // «protezione»
    uint8_t   porta, portb;
    ExrAyCpu  ayc[2];

    // ingressi
    bool      coin_prec;
    int       volbar_ultimo;

#if EXR_HAS_PPA
    ppa_client_handle_t ppa;
    bool      ppa_ok;
#endif
    bool      ppa_direct;
    void     *panel_fb;

    // --- audio: vive sul task AUDIO (core 0) ---
    // ⚠️ Attraversa i due core SOLO con la coda e due indici, come CABAL:
    // niente lock, nessuna scrittura persa finche' la coda non e' piena.
    uint32_t  ayq[EXR_AYQ];
    volatile uint32_t ayq_w, ayq_r;
    ExrAy     ay[2];
    uint32_t  tick_acc;
    int32_t   hp_x, hp_y;
    bool      audio_ok;
    int16_t  *aud_out;
    uint32_t  n_ay_write, n_ay_persi;
};
static ExrStato *S = nullptr;

// Alloca e azzera lo stato. La usano il task E il banco offline.
static bool exr_stato_nuovo(void)
{
    S = (ExrStato *)heap_caps_calloc(1, sizeof(ExrStato), MALLOC_CAP_INTERNAL);
    if (!S) S = (ExrStato *)heap_caps_calloc(1, sizeof(ExrStato), MALLOC_CAP_SPIRAM);
    if (!S) return false;
    S->volbar_ultimo = -2;
    return true;
}

// ---------------------------------------------------------------- bus Z80
// --- l'AY8910 visto dalla CPU (ay8910_write_ym / ay8910_read_ym) ---
static void exr_ay_coda(int chip, int r, uint8_t v);

// exerion_state::portb_w: «pull the expected value from the ROM»
static void exr_portb_w(uint8_t data)
{
    S->porta = S->mainrom[0x5F76];
    S->portb = data;
}

// exerion_state::porta_r: «No clue if it's protection or some sort of timer»
static uint8_t exr_porta_r(void)
{
    S->porta ^= 0x40;
    return S->porta;
}

static void exr_ay_bus_w(int chip, int a0, uint8_t v)
{
    ExrAyCpu &C = S->ayc[chip];
    if (!a0) {                                  // porta dell'indirizzo
        C.active = (v >> 4) == 0;               // «mask programmed 4-bit code»
        if (C.active) C.latch = v & 0x0F;
        return;
    }
    if (!C.active) return;
    const int r = C.latch;
    C.regs[r] = v;
    // Solo l'AY2 ha le porte collegate (port_a_read / port_b_write).
    if (chip == 1) {
        if (r == 7) {
            // «output is high-impedance if port is set to input»: al cambio di
            // direzione della porta B parte la callback con 0xFF o col dato.
            if ((v & 0x80) != (C.last_enable & 0x80))
                exr_portb_w((v & 0x80) ? C.regs[15] : 0xFF);
            C.last_enable = v;
        } else if (r == 15) {
            if (C.regs[7] & 0x80) exr_portb_w(v);
        }
    } else if (r == 7) {
        C.last_enable = v;
    }
    exr_ay_coda(chip, r, v);
}

static uint8_t exr_ay2_data_r(void)
{
    ExrAyCpu &C = S->ayc[1];
    if (!C.active) return 0xFF;                 // alta impedenza
    const int r = C.latch;
    if (r == 14) C.regs[14] = exr_porta_r();    // anche se la porta e' in uscita
    // AY-3-8910: i bit che non esistono si rileggono a 0 (maschere di MAME)
    static const uint8_t MASK[16] = {
        0xff,0x0f,0xff,0x0f,0xff,0x0f,0x1f,0xff,0x1f,0x1f,0x1f,0xff,0xff,0x0f,0xff,0xff };
    return C.regs[r] & MASK[r];
}

// --- la riga corrente, dal punto di vista della CPU che sta girando ---
// ⭐ Il core scala l'ICount PRIMA di eseguire l'istruzione: qui dentro
// `EXR_CYC_RIGA - ICount` e' la posizione nella riga alla FINE dell'istruzione
// corrente, che e' dove cadono le letture e le scritture del Z80. Puo' superare
// 212 se l'istruzione sfora: allora siamo gia' nella riga dopo.
static inline int exr_pos(void)
{
    return EXR_CYC_RIGA - S->cpu[S->cur].ICount;
}

// Fotografa i latch della riga corrente, UNA volta per riga.
static void exr_cattura(void)
{
    if (S->preso) return;
    S->preso = true;
    const int y = S->vpos - EXR_Y0;
    if (y < 0 || y >= EXR_H) return;
    memcpy(S->lat[y], S->latches, 13);
    S->lat[y][13] = (uint8_t)(S->videoreg & 1);
}

// --- main CPU: `main_map` -------------------------------------------------
static uint8_t exr_main_rd(uint16_t a)
{
    if (a < 0x6000) return S->mainrom[a];
    if (a < 0x6800) {
        // protection_r: 0x6008-0x600B, solo in lettura
        if (a >= 0x6008 && a <= 0x600B) {
            const int off = a - 0x6008;
            if (S->cpu[0].PC.W == 0x4143)
                return S->mainrom[0x33C0 + (S->mem[EXR_M_MAIN + 0x0D] << 2) + off];
            return S->mem[EXR_M_MAIN + 0x08 + off];
        }
        return S->mem[EXR_M_MAIN + (a & 0x7FF)];
    }
    if (a >= 0x8000 && a < 0x8800) return S->mem[EXR_M_VRAM + (a & 0x7FF)];
    if (a >= 0x8800 && a < 0x8C00) return S->mem[EXR_M_SPR + (a & 0x3FF)];
    if (a == 0xA000) {
        // IN0: bit 0-5 = controls_r() (P1 attivo basso: su, giu', destra,
        // sinistra, tasto 1, tasto 2), bit 6 START1, bit 7 START2 (attivi bassi).
        // ⚠️ Col flip il gioco legge P2: col pad unico si da' lo stesso pad.
        const uint8_t b = bt_get_buttons();
        uint8_t v = 0xFF;
        if (b & B_UP)    v &= (uint8_t)~0x01;
        if (b & B_DOWN)  v &= (uint8_t)~0x02;
        if (b & B_RIGHT) v &= (uint8_t)~0x04;
        if (b & B_LEFT)  v &= (uint8_t)~0x08;
        if (b & B_FIRE)  v &= (uint8_t)~0x10;    // BUTTON1
        if (b & B_EXTRA) v &= (uint8_t)~0x20;    // BUTTON2
        if (b & B_START) v &= (uint8_t)~0x40;    // START1
        return v;
    }
    if (a == 0xA800) return EXR_DSW0;
    if (a == 0xB000) return (uint8_t)(EXR_DSW1 | (S->vblank ? 0x01 : 0x00));
    if (a == 0xD802) return exr_ay2_data_r();
    return 0x00;
}

static void exr_main_wr(uint16_t a, uint8_t v)
{
    if (a < 0x6000) return;
    if (a < 0x6800) { S->mem[EXR_M_MAIN + (a & 0x7FF)] = v; return; }
    if (a >= 0x8000 && a < 0x8800) { S->mem[EXR_M_VRAM + (a & 0x7FF)] = v; return; }
    if (a >= 0x8800 && a < 0x8C00) { S->mem[EXR_M_SPR + (a & 0x3FF)] = v; return; }
    switch (a) {
    case 0xC000: S->videoreg = v; return;            // videoreg_w
    case 0xC800: S->soundlatch = v; return;          // generic_latch_8
    case 0xD000: exr_ay_bus_w(0, 0, v); return;
    case 0xD001: exr_ay_bus_w(0, 1, v); return;
    case 0xD800: exr_ay_bus_w(1, 0, v); return;
    case 0xD801: exr_ay_bus_w(1, 1, v); return;
    default: return;
    }
}

// --- sub CPU: `sub_map` ---------------------------------------------------
// video_timing_r: «bit 0 is the SNMI signal, which is the negated value of H6,
// if H7=1 & H8=1 & VBLANK=0, otherwise 1 · bit 1 is VBLANK»
static uint8_t exr_video_timing_r(void)
{
    int v = S->vpos;
    int h = exr_pos() * 2;
    while (h >= EXR_HTOTAL) { h -= EXR_HTOTAL; v = (v + 1) & 0xFF; }
    const bool vb = (v >= 240) || (v < EXR_Y0);
    const int hcounter = h + (0x200 - EXR_HTOTAL);   // hcount_start = 0x200 - width
    uint8_t snmi = 1;
    if (((hcounter & 0x180) == 0x180) && !vb)
        snmi = (uint8_t)!((hcounter >> 6) & 0x01);
    return (uint8_t)((vb ? 2 : 0) | snmi);
}

static uint8_t exr_sub_rd(uint16_t a)
{
    if (a < 0x2000) return S->subrom[a];
    if (a >= 0x4000 && a < 0x4800) return S->mem[EXR_M_SUB + (a & 0x7FF)];
    if (a == 0x6000) return S->soundlatch;
    if (a == 0xA000) return exr_video_timing_r();
    return 0x00;
}

static void exr_sub_wr(uint16_t a, uint8_t v)
{
    if (a >= 0x4000 && a < 0x4800) { S->mem[EXR_M_SUB + (a & 0x7FF)] = v; return; }
    if (a >= 0x8000 && a <= 0x800C) {
        // video_latch_w: «update_partial(scanline - 1)» PRIMA di cambiare il
        // latch. Se la scrittura e' gia' nella riga dopo, la riga corrente va
        // fotografata adesso, coi valori VECCHI.
        if (exr_pos() >= EXR_CYC_RIGA) exr_cattura();
        S->latches[a - 0x8000] = v;
        return;
    }
}

// --- smistamento sulle due CPU ---------------------------------------------
static uint8_t exr_rd(uint16_t a) { return S->cur ? exr_sub_rd(a) : exr_main_rd(a); }
static void    exr_wr(uint16_t a, uint8_t v) { if (S->cur) exr_sub_wr(a, v); else exr_main_wr(a, v); }
static uint8_t exr_op(uint16_t a)
{
    if (S->cur) return (a < 0x2000) ? S->subrom[a] : exr_sub_rd(a);
    return (a < 0x6000) ? S->mainrom[a] : exr_main_rd(a);
}
// Nessuna delle due mappe ha porte di I/O: l'IN non mappato legge 0.
static uint8_t exr_in(uint16_t)           { return 0x00; }
static void    exr_out(uint16_t, uint8_t) { }

static const Z80Bus EXR_BUS = { exr_rd, exr_wr, exr_in, exr_out, exr_op };

// ---------------------------------------------------------------- esecuzione
// Fotografia di cio' che sprite e caratteri disegnano, a inizio vblank.
static void exr_istantanea(void)
{
    memcpy(S->snap_vram, S->mem + EXR_M_VRAM, 0x800);
    memcpy(S->snap_spr,  S->mem + EXR_M_SPR,  0x80);
    S->snap_videoreg = S->videoreg;
}

static void exr_run_frame(void)
{
    // ⭐ Il gettone e' l'NMI del main, e scatta al RILASCIO: in MAME
    // `coin_inserted` mette la linea a CLEAR quando il tasto si preme e ad
    // ASSERT quando si lascia, e l'NMI e' sul fronte.
    // ⛔⛔⛔ `S->cur = 0` PRIMA di IntZ80: l'NMI fa il PUSH del PC passando dal
    // bus GLOBALE, e qui l'ultima fetta era del SUB. Con `cur` a 1 la scrittura
    // finiva nella mappa del sub (buttata), e al RETN il main ripartiva da un
    // indirizzo vecchio dello stack: una copia da 256 righe che scavalcava la
    // videoram e corrompeva 0x6022, il comando dello SFONDO (trovato dal banco:
    // terreno in alto e magenta dopo ogni gettone, mai nell'attract).
    const bool coin_now = (bt_get_buttons() & B_COIN) != 0;
    S->cur = 0;
    if (S->coin_prec && !coin_now) IntZ80(&S->cpu[0], INT_NMI);
    S->coin_prec = coin_now;

    // ⭐ A fette di UNA RIGA, a cicli veri, col resto risommato (l'idiom di
    // `arkanoid.cpp:818`, che gira sul cabinato). Le due CPU si toccano solo
    // nel latch dei comandi: la riga basta e avanza
    // ([[feedback_sincronizza_solo_ai_contatti]]).
    for (int v = 0; v < EXR_VTOTAL; v++) {
        S->vpos   = v;
        S->vblank = (v >= 240) || (v < EXR_Y0);
        S->preso  = false;
        S->cur = 0; S->resto[0] = ExecZ80(&S->cpu[0], EXR_CYC_RIGA + S->resto[0]);
        S->cur = 1; S->resto[1] = ExecZ80(&S->cpu[1], EXR_CYC_RIGA + S->resto[1]);
        exr_cattura();
        if (v == EXR_Y0 + EXR_H - 1) exr_istantanea();
    }
}

// ---------------------------------------------------------------- disegno
// Lo SFONDO di una riga: `draw_background()` di MAME, con i quattro piani letti
// direttamente dai byte grezzi invece che dalla tabella da 512 KB di
// `video_start()` (stessi valori: la decodifica e' la stessa, fatta qui).
// ⭐ Questa e' la versione LETTERALE, pixel per pixel come il driver. La usa il
// modo cocktail (flip, contatori che scendono) e, con `-DEXR_BG_MAME`, TUTTE le
// righe: e' il RIFERIMENTO con cui il banco prova che quella veloce qui sotto
// da' lo stesso quadro byte per byte (`mk_extest.py confronto`).
static void exr_bg_riga_mame(int y, uint16_t *dst)
{
    const uint8_t *L = S->lat[y];
    const bool flip = L[13] != 0;
    uint16_t comb[EXR_W];
    memset(comb, 0, sizeof(comb));

    for (int i = 0; i < 4; i++) {
        const uint8_t *src = S->bg + i * 0x2000 + (size_t)L[2 * i + 1] * 32;
        int xo    = L[2 * i];
        int start = L[8 + i] & 0x0F;
        int stop  = L[8 + i] >> 4;
        const uint16_t flag = (uint16_t)(0x100 << i);
        const int sh = 2 * i;
        // «skip processing anything that's not visible»: da bg_x_start 0x20 al
        // primo pixel visibile, 96 -> 64 colpi di contatore
        if (!flip) { for (int k = 0; k < EXR_X0 - 0x20; k++) if (!(++xo & 0x1F)) start++, stop++; }
        else       { for (int k = 0; k < EXR_X0 - 0x20; k++) if (!(xo-- & 0x1F)) start++, stop++; }
        for (int x = 0; x < EXR_W; x++) {
            // l'uscita e' abilitata quando START ha riportato e STOP no
            if ((start ^ stop) & 0x10) {
                const int xx = xo & 0xFF;
                if (xx < 0x80) {                // 0x80..0xFF sono zeri in MAME
                    const uint8_t d = src[xx >> 2];
                    const int k = xx & 3;
                    const int val = ((d >> (3 + k)) & 2) | ((d >> k) & 1);
                    if (val) comb[x] |= (uint16_t)((val << sh) | flag);
                }
            }
            if (!flip) { if (!(++xo & 0x1F)) start++, stop++; }
            else       { if (!(xo-- & 0x1F)) start++, stop++; }
        }
    }

    // «bits 8-11 of the combined value contains the lookup for the mixer PROM»
    const uint8_t  *mixer = S->mixer + ((L[12] << 4) & 0xF0);
    const uint16_t *pens  = S->pal + 0x200 + ((L[12] >> 4) << 4);
    for (int x = 0; x < EXR_W; x++) {
        const uint16_t c = comb[x];
        const int lv = mixer[c >> 8] & 3;
        dst[x] = pens[(lv << 2) | ((c >> (2 * lv)) & 3)];
    }
}

// ⚡ La versione VELOCE, stessi numeri. Contando cosa cambia e quando
// ([[feedback_ottimizzare_contando_accessi]]):
//  - l'abilitazione di un piano `(start ^ stop) & 0x10` cambia SOLO quando i
//    5 bit bassi di xoffs riportano, cioe' ogni 32 pixel: si lavora a SEGMENTI
//    lunghi fino al prossimo multiplo di 32;
//  - lo 0x80 oltre il quale il piano vale zero e il giro a 0x100 cadono sugli
//    stessi confini: un segmento e' tutto dentro o tutto fuori;
//  - i 64 colpi di contatore prima della prima colonna visibile sono
//    `((xoffs & 31) + 64) >> 5` riporti, senza il ciclo;
//  - la decodifica di un pixel e' una tabella per byte (`bglut`, 8 KB) col
//    valore gia' spostato al suo piano e col bit di presenza.
// Una riga con TUTTI i piani spenti (il cielo) e' un colore unico.
static void exr_bg_riga(int y, uint16_t *dst)
{
    const uint8_t *L = S->lat[y];
#ifndef EXR_BG_MAME
    if (L[13] == 0) {
        uint16_t comb[EXR_W];
        bool qualcosa = false;
        for (int i = 0; i < 4; i++) {
            const uint8_t *src = S->bg + i * 0x2000 + (size_t)L[2 * i + 1] * 32;
            const uint16_t (*lut)[4] = S->bglut[i];
            int xo    = L[2 * i];
            int start = L[8 + i] & 0x0F;
            int stop  = L[8 + i] >> 4;
            const int rip = ((xo & 31) + (EXR_X0 - 0x20)) >> 5;
            xo += EXR_X0 - 0x20; start += rip; stop += rip;
            int x = 0;
            while (x < EXR_W) {
                int seg = 32 - (xo & 31);
                if (seg > EXR_W - x) seg = EXR_W - x;
                const int xx = xo & 0xFF;
                if (((start ^ stop) & 0x10) && xx < 0x80) {
                    if (!qualcosa) { memset(comb, 0, sizeof(comb)); qualcosa = true; }
                    for (int j = 0; j < seg; j++) {
                        const int p = xx + j;
                        comb[x + j] |= lut[src[p >> 2]][p & 3];
                    }
                }
                x += seg; xo += seg;
                if (!(xo & 31)) { start++; stop++; }
            }
        }
        const uint8_t  *mixer = S->mixer + ((L[12] << 4) & 0xF0);
        const uint16_t *pens  = S->pal + 0x200 + ((L[12] >> 4) << 4);
        if (!qualcosa) {
            const uint16_t c0 = pens[(mixer[0] & 3) << 2];
            for (int x = 0; x < EXR_W; x++) dst[x] = c0;
            return;
        }
        for (int x = 0; x < EXR_W; x++) {
            const uint16_t c = comb[x];
            const int lv = mixer[c >> 8] & 3;
            dst[x] = pens[(lv << 2) | ((c >> (2 * lv)) & 3)];
        }
        return;
    }
#endif
    (void)L;
    exr_bg_riga_mame(y, dst);
}

// La tabella di decodifica dello sfondo: per ogni piano e ogni byte, i quattro
// pixel come li costruisce `video_start()` di MAME (valore a 2 bit spostato di
// 2*piano, piu' il bit di presenza 0x100 << piano se il valore non e' zero).
static void exr_bglut(void)
{
    for (int i = 0; i < 4; i++)
        for (int d = 0; d < 256; d++)
            for (int k = 0; k < 4; k++) {
                const int val = ((d >> (3 + k)) & 2) | ((d >> k) & 1);
                S->bglut[i][d][k] = val ? (uint16_t)((val << (2 * i)) | (0x100 << i)) : 0;
            }
}

// Uno sprite 16x16 (sc = 1) o «doubled» 32x32 (sc = 2, GFXDECODE_SCALE 2,2),
// con `transmask`: salta i pen la cui voce indiretta e' 0x10. X e Y nel raster.
static void exr_sprite(int code, int color, bool fx, bool fy, int x, int y, int sc)
{
    const int size = 16 * sc;
    const uint32_t *g  = S->spr + (size_t)(code & 0xFF) * 16;
    const uint16_t *pl = S->pal + 0x100 + color * 4;
    const uint8_t  *tr = S->spr_trasp + color * 4;
    for (int dy = 0; dy < size; dy++) {
        const int py = y + dy - EXR_Y0;
        if (py < 0 || py >= EXR_H) continue;
        const uint32_t row = g[(fy ? (size - 1 - dy) : dy) / sc];
        uint16_t *d = S->fb + (size_t)py * EXR_W;
        for (int dx = 0; dx < size; dx++) {
            const int px = x + dx - EXR_X0;
            if (px < 0 || px >= EXR_W) continue;
            const int sx = (fx ? (size - 1 - dx) : dx) / sc;
            const int pix = (row >> (2 * sx)) & 3;
            if (tr[pix]) continue;
            d[px] = pl[pix];
        }
    }
}

static void exr_render(void)
{
    // --- lo sfondo, riga per riga dai latch fotografati ---
    for (int y = 0; y < EXR_H; y++) exr_bg_riga(y, S->fb + (size_t)y * EXR_W);

    const uint8_t vr = S->snap_videoreg;
    const bool flip = (vr & 1) != 0;

    // --- gli sprite: `screen_update()`, dal primo all'ultimo (l'ultimo sopra) ---
    const int sprite_palette = (vr & 0xC0) >> 6;
    const uint8_t *sr = S->snap_spr;
    for (int i = 0; i < 0x80; i += 4) {
        const int flags = sr[i + 0];
        int y    = sr[i + 1] ^ 255;
        int code = sr[i + 2];
        int x    = sr[i + 3] * 2 + 72;
        bool xflip = (flags & 0x80) != 0;
        bool yflip = (flags & 0x40) != 0;
        const bool doubled = (flags & 0x10) != 0;
        const bool wide    = (flags & 0x08) != 0;
        int code2 = code;
        const int color = ((flags >> 1) & 0x03) | ((code >> 5) & 0x04) | (code & 0x08)
                        | (sprite_palette * 16);
        const int sc = doubled ? 2 : 1;
        const int h  = 16 * sc;
        if (flip) {
            x = 64 * 8 - h - x;
            y = 32 * 8 - h - y;
            if (wide) y -= h;
            xflip = !xflip;
            yflip = !yflip;
        }
        if (wide) {
            if (yflip) { code |= 0x10; code2 &= ~0x10; }
            else       { code &= ~0x10; code2 |= 0x10; }
            exr_sprite(code2, color, xflip, yflip, x, y + h, sc);
        }
        exr_sprite(code, color, xflip, yflip, x, y, sc);
        if (doubled) i += 4;
    }

    // --- il testo sopra tutto, pen 0 trasparente ---
    const int char_palette = (vr & 0x06) >> 1;
    const int char_bank    = (vr & 0x08) >> 3;
    for (int sy = EXR_Y0 / 8; sy <= (EXR_Y0 + EXR_H - 1) / 8; sy++)
        for (int sx = EXR_X0 / 8; sx <= (EXR_X0 + EXR_W - 1) / 8; sx++) {
            const int x = flip ? (63 * 8 - 8 * sx) : 8 * sx;
            const int y = flip ? (31 * 8 - 8 * sy) : 8 * sy;
            const uint8_t c = S->snap_vram[sx + sy * 64];
            const uint16_t *g  = S->chr + (size_t)(c + 256 * char_bank) * 8;
            const uint16_t *pl = S->pal + ((c >> 4) + char_palette * 16) * 4;
            for (int r = 0; r < 8; r++) {
                const int py = y + r - EXR_Y0;
                if (py < 0 || py >= EXR_H) continue;
                const uint16_t row = g[flip ? 7 - r : r];
                if (!row) continue;
                uint16_t *d = S->fb + (size_t)py * EXR_W;
                for (int k = 0; k < 8; k++) {
                    const int px = x + k - EXR_X0;
                    if (px < 0 || px >= EXR_W) continue;
                    const int pix = (row >> (2 * (flip ? 7 - k : k))) & 3;
                    if (pix) d[px] = pl[pix];
                }
            }
        }
}

// ---------------------------------------------------------------- scala/blit
static void exr_scale(void)
{
#if EXR_HAS_PPA
    if (S->ppa_ok) {
        esp_cache_msync(S->fb, S->fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};
        op.in.buffer          = S->fb;
        op.in.pic_w           = EXR_W;  op.in.pic_h   = EXR_H;
        op.in.block_w         = EXR_W;  op.in.block_h = EXR_H;
        op.in.block_offset_x  = 0;      op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (S->panel_fb != nullptr);
        op.out.buffer         = direct ? S->panel_fb : S->gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : S->gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? EXR_OX : 0;
        op.out.block_offset_y = direct ? EXR_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = EXR_ROT_PPA;
        // ⚠️ Con 180 gli assi NON si scambiano: X con GW, Y con GH (come PHOENIX).
        op.scale_x            = (float)GW / (float)EXR_W;   // 780/320 = 2,4375 = 39/16
        op.scale_y            = (float)GH / (float)EXR_H;   // 588/224 = 2,625  = 42/16
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(S->ppa, &op) == ESP_OK) { S->ppa_direct = direct; return; }
        S->ppa_ok = false;
    }
#endif
    // Ripiego software: nessuna rotazione, solo scala. Serve a non restare col
    // nero se il PPA non c'e'.
    S->ppa_direct = false;
    if (!S->gamebuf) return;
    const uint32_t xstep = ((uint32_t)EXR_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)EXR_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = S->fb + (size_t)(((uint32_t)y * ystep) >> 16) * EXR_W;
        uint16_t *dst = S->gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void exr_flush(void)
{
    if (S->ppa_direct) return;
    esp_cache_msync(S->gamebuf, S->gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(EXR_OX, EXR_OY, EXR_OX + GW, EXR_OY + GH, S->gamebuf);
}

// ⛔⛔ La barra del volume va nella BANDA NERA del PANNELLO, in pixel di
// pannello, e il criterio per copiarla e' **come sta il monitor**: girato, e
// col buffer orizzontale come PHOENIX — sono le sue misure, trascritte
// ([[feedback_barra_volume_player_autonomi]]).
static void exr_vol_bar_pannello(void)
{
    const bool acceso = bt_vol_mode();
    const int  fill   = acceso ? bt_vol_pct() : -1;
    if (fill == S->volbar_ultimo) return;
    S->volbar_ultimo = fill;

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
// ⭐⭐ I DUE AY-3-8910 SONO QUELLI DI MAME, al loro passo: lo stream di
// `ay8910_device` gira a clock/8 = **208.000 Hz** e a ogni passo fa avanzare
// toni, rumore e inviluppo ESATTAMENTE come `sound_stream_update()` (trascritto
// sotto). Quindi niente costanti da ritarare per i 32 kHz: si fa girare il chip
// al suo ritmo e si fa la MEDIA dei 6-7 passi che cadono in ogni campione
// ([[feedback_adattare_il_ritmo_non_le_costanti]]).
// ⛔ Non e' il blocco di MOTORACE/MOON PATROL: quello avanza a frazioni di
// float per campione e ha l'inviluppo corretto a mano; qui si trascrive la
// fonte e basta, tono a clock/(16*TP) e passo d'inviluppo a clock/(16*EP)
// vengono da soli ([[feedback_ay_inviluppo_due_difetti]]).
#define AUD_RATE      PCE_SAMPLERATE         // 32 kHz
#define AUD_CHUNK     64
#define EXR_AY_CLOCK  1664000                // MASTER 19,968 MHz / 12
#define EXR_AY_RATE   (EXR_AY_CLOCK / 8)     // 208.000: il passo dello stream
// Guadagno sull'uscita, dopo lo 0,30 di `add_route`: tarato col banco
// (`mk_extest.py audio`) perche' il picco stia come quello degli altri giochi.
#ifndef EXR_GAIN_NUM
#define EXR_GAIN_NUM  1
#endif
#ifndef EXR_GAIN_DEN
#define EXR_GAIN_DEN  1
#endif

// `build_single_table(1000, &ay8910_param, normalize = 1, ...)`: l'uscita
// LEGACY che MAME usa di default (`m_flags(AY8910_LEGACY_OUTPUT)`), per il
// livello del registro (zero_is_off = 1) e per l'inviluppo (zero_is_off = 0).
// Valori in Q15, ricalcolati dalla formula (r_up 800k, r_down 8M, carico 1k,
// le 16 resistenze di Matthew Westcott): ((t-min)/(max-min) - 0,25) * 0,5.
static const int16_t AY_VOL[16] = {
    -4096, -3874, -3806, -3718, -3581, -3382, -3138, -2537,
    -2172,  -944,   267,  1698,  3646,  5712,  8888, 12288 };
static const int16_t AY_ENV[16] = {
    -4096, -3948, -3881, -3792, -3654, -3454, -3209, -2605,
    -2239, -1005,   212,  1650,  3606,  5682,  8872, 12288 };

// envelope_t::set_shape (mask 0x0F per l'AY8910)
static void exr_env_shape(ExrAy &A, uint8_t shape)
{
    A.e_attack = (shape & 0x04) ? 0x0F : 0x00;
    if ((shape & 0x08) == 0) {
        // «if Continue = 0, map the shape to the equivalent one which has Continue = 1»
        A.e_hold = 1;
        A.e_alternate = A.e_attack;
    } else {
        A.e_hold = shape & 0x01;
        A.e_alternate = shape & 0x02;
    }
    A.e_step = 0x0F;
    A.e_holding = 0;
    A.e_volume = (uint32_t)(A.e_step ^ A.e_attack);
}

// ay8910_write_reg, la parte che conta per il suono.
static void exr_ay_write(ExrAy &A, int r, uint8_t v)
{
    A.regs[r] = v;
    switch (r) {
    case 0: case 1: A.tone[0].period = A.regs[0] | ((A.regs[1] & 0x0F) << 8); break;
    case 2: case 3: A.tone[1].period = A.regs[2] | ((A.regs[3] & 0x0F) << 8); break;
    case 4: case 5: A.tone[2].period = A.regs[4] | ((A.regs[5] & 0x0F) << 8); break;
    case 8:  A.tone[0].volume = v; break;
    case 9:  A.tone[1].volume = v; break;
    case 10: A.tone[2].volume = v; break;
    case 11: case 12: A.e_period = A.regs[11] | (A.regs[12] << 8); break;
    case 13: exr_env_shape(A, v); break;
    default: break;                         // 6 rumore, 7 enable, 14/15 porte
    }
}

// ay8910_reset_ym
static void exr_ay_reset(ExrAy &A)
{
    memset(&A, 0, sizeof(A));
    A.rng = 1;
    for (int i = 0; i < 14; i++) exr_ay_write(A, i, 0);
}

// UN passo dello stream (clock/8): la somma dei tre canali in Q15.
static inline int32_t exr_ay_tick(ExrAy &A)
{
    const uint8_t en = A.regs[7];
    // toni
    for (int c = 0; c < 3; c++) {
        ExrTono &t = A.tone[c];
        const int32_t period = t.period ? (int32_t)t.period : 1;
        t.count += 1;
        while (t.count >= period) {
            t.duty_cycle = (uint8_t)((t.duty_cycle - 1) & 0x1F);
            t.output = t.duty_cycle & 1;
            t.count -= period;
        }
    }
    // rumore: il prescaler commuta a ogni periodo e il registro avanza ogni DUE
    if ((++A.count_noise) >= (A.regs[6] & 0x1F)) {
        A.count_noise = 0;
        A.prescale_noise ^= 1;
        if (!A.prescale_noise)
            A.rng = (A.rng >> 1) | (((A.rng ^ (A.rng >> 3)) & 1) << 16);
    }
    // inviluppo (l'AY8910 ne ha uno solo; m_step = 2)
    if (A.e_holding == 0) {
        const uint32_t period = A.e_period * 2;
        if ((uint32_t)(++A.e_count) >= period) {
            A.e_count = 0;
            A.e_step--;
            if (A.e_step < 0) {
                if (A.e_hold) {
                    if (A.e_alternate) A.e_attack ^= 0x0F;
                    A.e_holding = 1;
                    A.e_step = 0;
                } else {
                    // «if CountEnv has looped an odd number of times, invert the output»
                    if (A.e_alternate && (A.e_step & 0x10)) A.e_attack ^= 0x0F;
                    A.e_step &= 0x0F;
                }
            }
        }
    }
    A.e_volume = (uint32_t)(A.e_step ^ A.e_attack);

    // uscita: (ToneOn | ToneDisable) & (NoiseOn | NoiseDisable)
    const uint8_t noise = (uint8_t)(A.rng & 1);
    int32_t out = 0;
    for (int c = 0; c < 3; c++) {
        const ExrTono &t = A.tone[c];
        const bool on = ((t.output | ((en >> c) & 1)) & (noise | ((en >> (3 + c)) & 1))) != 0;
        if (t.volume & 0x10) out += AY_ENV[on ? A.e_volume : 0];
        else                 out += AY_VOL[on ? (t.volume & 0x0F) : 0];
    }
    return out;
}

// Dal core 1: si accoda la scrittura. Se il task audio non c'e' o la coda e'
// piena si conta e si butta (non si aspetta MAI: e' il ciclo della CPU).
static void exr_ay_coda(int chip, int r, uint8_t v)
{
    S->n_ay_write++;
    if (!S->audio_ok) return;
    const uint32_t w  = S->ayq_w;
    const uint32_t rr = __atomic_load_n(&S->ayq_r, __ATOMIC_ACQUIRE);
    if (w - rr >= EXR_AYQ) { S->n_ay_persi++; return; }
    S->ayq[w & (EXR_AYQ - 1)] = ((uint32_t)chip << 12) | ((uint32_t)r << 8) | v;
    __atomic_store_n(&S->ayq_w, w + 1, __ATOMIC_RELEASE);
}

// un blocco: e' il pezzo che il banco chiama direttamente per il WAV
static void exr_audio_block(void)
{
    // le scritture arrivate dalla CPU
    const uint32_t w = __atomic_load_n(&S->ayq_w, __ATOMIC_ACQUIRE);
    uint32_t r = S->ayq_r;
    while (r != w) {
        const uint32_t e = S->ayq[r & (EXR_AYQ - 1)];
        exr_ay_write(S->ay[(e >> 12) & 1], (int)((e >> 8) & 0x0F), (uint8_t)(e & 0xFF));
        r++;
    }
    __atomic_store_n(&S->ayq_r, r, __ATOMIC_RELEASE);

    for (int i = 0; i < AUD_CHUNK; i++) {
        S->tick_acc += EXR_AY_RATE;
        int n = 0;
        int32_t acc = 0;
        while (S->tick_acc >= (uint32_t)AUD_RATE) {
            S->tick_acc -= AUD_RATE;
            acc += exr_ay_tick(S->ay[0]) + exr_ay_tick(S->ay[1]);
            n++;
        }
        int32_t x = n ? acc / n : 0;
        x = x * 3 / 10;                              // add_route(..., 0.30) x 2 chip
        x = x * EXR_GAIN_NUM / EXR_GAIN_DEN;
        // ⛔⛔ L'uscita «legacy» di MAME parte da -0,125 e arriva a +0,375: ha
        // una CONTINUA che sulla scheda toglie il condensatore d'uscita. Qui un
        // passa-alto a un polo, ~21 Hz (R = 4079/4096), come MOON PATROL
        // ([[feedback_dac_unipolare_va_centrato]]).
        const int32_t y = x - S->hp_x + (int32_t)(((int64_t)S->hp_y * 4079) >> 12);
        S->hp_x = x;
        S->hp_y = y;
        int v = y;
        if (v >  32767) v =  32767;
        if (v < -32768) v = -32768;
        S->aud_out[i * 2] = S->aud_out[i * 2 + 1] = (int16_t)v;    // scheda MONO
    }
    // ⭐ La write BLOCCA finche' il DMA non ha consumato: e' l'orologio
    // dell'audio ([[feedback_task_audio_indietro_watchdog]]).
    audio_pce_write(S->aud_out, AUD_CHUNK);
}

static void exr_audio_init(void)
{
    // ⛔⛔⛔ L'audio si inizializza PRIMA del framebuffer: chi arriva prima si
    // serve sulla RAM interna ([[feedback_audio_muto_e_ram_interna]]).
    audio_pce_begin();
    exr_ay_reset(S->ay[0]);
    exr_ay_reset(S->ay[1]);
    S->aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!S->aud_out) S->aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_SPIRAM);
    S->audio_ok = (S->aud_out != nullptr);
}

static void exr_audio_task(void *arg) { (void)arg; for (;;) exr_audio_block(); }

// ---------------------------------------------------------------- caricamento
static bool exr_load_all(char *err, size_t errlen)
{
    struct F { const char *p; size_t n; bool calda; };
    static const F FILES[] = {
        { "/sdcard/exerion/main.bin",    EXR_MAIN_SIZE, false },
        { "/sdcard/exerion/sub.bin",     EXR_SUB_SIZE,  false },
        { "/sdcard/exerion/chars.bin",   EXR_CHR_SIZE,  true  },
        { "/sdcard/exerion/sprites.bin", EXR_SPR_SIZE,  true  },
        { "/sdcard/exerion/bg.bin",      EXR_BG_SIZE,   true  },
        { "/sdcard/exerion/pal.bin",     EXR_PAL_SIZE,  true  },
    };
    void *dst[6] = { nullptr };

    if (!sd_mount_ready()) { snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED")); return false; }

    for (int i = 0; i < 6; i++) {
        // ⭐ Sfondo, caratteri, sprite e tavolozza sono CALDI (letti per pixel):
        // RAM INTERNA. I programmi delle due CPU in PSRAM, come PHOENIX
        // ([[feedback_ottimizzare_contando_accessi]]).
        dst[i] = heap_caps_malloc(FILES[i].n, FILES[i].calda ? MALLOC_CAP_INTERNAL : MALLOC_CAP_SPIRAM);
        if (!dst[i]) dst[i] = heap_caps_malloc(FILES[i].n, MALLOC_CAP_SPIRAM);
        if (!dst[i]) { snprintf(err, errlen, TR("MEMORIA ESAURITA (%s)", "OUT OF MEMORY (%s)"), FILES[i].p); return false; }
        if (sd_read_exact(FILES[i].p, dst[i], FILES[i].n) != FILES[i].n) {
            snprintf(err, errlen, TR("MANCA/ERRATO %s", "MISSING/BAD %s"), FILES[i].p);
            return false;
        }
    }
    S->mainrom   = (uint8_t *)dst[0];
    S->subrom    = (uint8_t *)dst[1];
    S->chr       = (uint16_t *)dst[2];
    S->spr       = (uint32_t *)dst[3];
    S->bg        = (uint8_t *)dst[4];
    S->pal_blk   = (uint8_t *)dst[5];
    S->pal       = (uint16_t *)S->pal_blk;
    S->spr_trasp = S->pal_blk + 0x300 * 2;
    S->mixer     = S->spr_trasp + 0x100;
    exr_bglut();
    return true;
}

// Reset della macchina: machine_reset() di MAME + i due Z80 + le porte dell'AY.
static void exr_reset(void)
{
    memset(S->mem, 0, EXR_M_SIZE);
    memset(S->latches, 0, sizeof(S->latches));
    memset(S->lat, 0, sizeof(S->lat));
    memset(S->ayc, 0, sizeof(S->ayc));
    S->videoreg = 0; S->soundlatch = 0;
    S->porta = 0; S->portb = 0;               // DOPO il reset dell'AY, come MAME
    S->resto[0] = S->resto[1] = 0;
    S->coin_prec = false;
    z80_bus_set(&EXR_BUS);
    for (int c = 0; c < 2; c++) {
        S->cur = c;
        ResetZ80(&S->cpu[c]);
        S->cpu[c].IAutoReset = 1;
        S->cpu[c].TrapBadOps = 0;
    }
    S->cur = 0;
}

// ---------------------------------------------------------------- messaggi
static void exr_text_direct(int x, int y, const char *s, uint16_t fg, int SCALA);

static void exr_fatal(const char *msg)
{
    lcd.clear_fb_black();
    for (int k = 0; k < 3; k++) {
        exr_text_direct(40, 240, "EXERION", 0xFFE0, 5);
        exr_text_direct(40, 320, msg, 0xF800, 3);
        exr_text_direct(40, 380, TR("START torna al menu", "START back to menu"), 0x8C51, 2);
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
//     ExrStato                       ~14.900   (latch per riga, fotografie, bglut)
//     mem (RAM delle due CPU)          7.168
//     aud_out                            256
//     bg + chars + sprites + pal      59.392   <- letti per pixel
//     fb (320x224x2)                 143.360   <- SOLO se resta margine, se no PSRAM
//     ------------------------------------------
//                                    245.556 byte su ~305.000
// I due programmi (32 KB) stanno in PSRAM. Il framebuffer e' oltre i ~120 KB
// del caso POPEYE: si tenta l'interna con 40 KB di margine come RAINBOW ISLANDS
// (stesso quadro 320x224), e se non entra si ripiega in PSRAM.
static void exr_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };

    if (!exr_stato_nuovo()) esp_restart();
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    S->fb_sz = ALIGN_UP((size_t)EXR_W * EXR_H * 2, 128);
    S->gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();
    // scritta di caricamento: la formula canonica di TUTTI i giochi di questa
    // console — scala 6, centrata sul PANNELLO ([[feedback_overlay_caratteri_grandi]]).
    exr_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                    TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    S->mem = (uint8_t *)heap_caps_calloc(1, EXR_M_SIZE, MALLOC_CAP_INTERNAL);
    if (!S->mem) S->mem = (uint8_t *)heap_caps_calloc(1, EXR_M_SIZE, MALLOC_CAP_SPIRAM);
    if (!S->mem) exr_fatal(TR("MEMORIA ESAURITA (RAM)", "OUT OF MEMORY (RAM)"));

    if (!exr_load_all(err, sizeof(err))) exr_fatal(err);

#if EXR_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    S->ppa_ok = (ppa_register_client(&pc, &S->ppa) == ESP_OK);
    S->panel_fb = lcd.get_frame_buffer();
#endif

    exr_reset();
    bt_input_begin();

    exr_audio_init();
    if (S->audio_ok) {
        // ⚠️ La create si CONTROLLA ([[feedback_stack_task_prenotato_per_primo]]).
        if (xTaskCreatePinnedToCore(exr_audio_task, "exr_audio", 4096,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            S->audio_ok = false;
    }

    if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024 > S->fb_sz / 1024 + 40)
        S->fb = (uint16_t *)heap_caps_aligned_alloc(128, S->fb_sz, MALLOC_CAP_INTERNAL);
    if (!S->fb) S->fb = (uint16_t *)heap_caps_aligned_alloc(128, S->fb_sz, MALLOC_CAP_SPIRAM);
    S->gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, S->gb_sz, MALLOC_CAP_SPIRAM);
    if (!S->fb || !S->gamebuf) exr_fatal(TR("MEMORIA VIDEO ESAURITA", "OUT OF VIDEO MEMORY"));
    memset(S->fb, 0, S->fb_sz); memset(S->gamebuf, 0, S->gb_sz);

    lcd.clear_fb_black();
    // ⛔ Se l'audio non e' partito lo si DICE, coi KB liberi: un gioco muto
    // senza un perche' e' la caccia piu' lunga che ci sia
    // ([[feedback_audio_muto_e_ram_interna]], punto 5).
    if (!S->audio_ok) {
        char m[64];
        snprintf(m, sizeof(m), "AUDIO KO  RAM INT %uK",
                 (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
        exr_text_direct(16, 8, m, 0xF800, 3);
    }

    uint32_t fcount = 0;
    int64_t start_held_since = 0;
    // ⭐⭐ L'ACCUMULATORE: l'emulazione va a tempo VERO, non a «un quadro per
    // disegno» ([[feedback_multi_step_emulation]]).
    int64_t emul_acc = 0;
    int64_t t_prec = esp_timer_get_time();

    for (;;) {
        const int64_t t0 = esp_timer_get_time();
        int64_t dt = t0 - t_prec;
        t_prec = t0;
        if (dt > 500000) dt = FRAME_US;          // risincronizza dopo una pausa
        emul_acc += dt;
        int passi = (int)(emul_acc / FRAME_US);
        emul_acc -= (int64_t)passi * FRAME_US;   // il RESTO si conserva
        if (passi < 1) passi = 1;
        if (passi > 6) passi = 6;                // tetto: non si rincorre l'infinito
        for (int p = 0; p < passi; p++) exr_run_frame();

        exr_render();
        exr_scale();
        exr_flush();
        if (S->ppa_direct) exr_vol_bar_pannello();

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

void exerion_start(void)
{
    xTaskCreatePinnedToCore(exr_task, "exerion", 16384, nullptr, 5, nullptr, 1);
}

// ---------------------------------------------------------------- testo
#include "font8x8.h"
static void exr_text_direct(int x, int y, const char *s, uint16_t fg, int SCALA)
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

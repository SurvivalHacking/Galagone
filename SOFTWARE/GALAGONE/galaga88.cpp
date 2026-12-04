// ============================================================================
// galaga88.cpp — GALAGA '88 (Namco 1987, Namco System 1) sul GALAGONE,
// menu SHOOT'EM UP VERTICALI.
//
// ⭐⭐ Nessun porting che gira da copiare (cercato su tutto il Desktop): qui
// l'EMULAZIONE e' trascritta dal driver MAME di OGGI, file per file:
//   namco/namcos1.cpp      mappe di memoria, ns1(), ingressi, DIP
//   namco/namcos1_m.cpp    chiave CUS153 (tipo 2), banchi, patch del MCU
//   namco/namcos1_v.cpp    screen_update / screen_vblank / ombre degli sprite
//   namco/c117.cpp         la MMU di main e sub
//   namco/namco_c116.cpp   tavolozza e finestra visibile
//   namco/namco_c123tmap.cpp  i 6 piani di caratteri
//   namco/namcos1_sprite.cpp  gli sprite
//   devices/sound/namco.cpp   CUS30 (8 voci stereo + rumore)
//   emu/tilemap.cpp, emu/drawgfxt.ipp  scorrimento, rovesciamento, priorita'
// il GUSCIO (SD, PPA, barra del volume, task, testo) viene da `gaplus.cpp` di
// QUESTA console, stesso menu.
//
// L'hardware (MAME, letto alla fonte):
//   3 x MC6809E a 49.152.000/32 = 1,536 MHz (main, sub, suono)
//   HD63701V0 a 49.152.000/8 (E = 1,536 MHz): ingressi, EEPROM, 2 DAC delle voci
//   schermo set_raw(6.144.000, 384, 73, 361, 264, 16, 240) = 288x224 a 60,606 Hz
//   -> 1.536.000 / 60,606 = **25.344 cicli per CPU per quadro** (96 per riga)
//   `set_maximum_quantum(attotime::from_hz(38400))` -> fette da **40 cicli**
//   YM2151 a 3.579.545 Hz (IRQ -> FIRQ della 6809 del suono)
//   CUS30 a 49.152.000/2048/2 = 12 kHz, stereo
//
// LE DIFFERENZE dalla fonte, tutte dichiarate:
//  1) **L'AUDIO E' L'OROLOGIO.** La 6809 del suono parla con le altre TRE CPU
//     (TRIRAM e RAM del CUS30) a fette di 40 cicli: non puo' girare da sola sul
//     task audio come in Ghouls. Quindi le 4 CPU, il YM2151, il CUS30 e i DAC
//     girano tutti sul task di emulazione, che riempie un ANELLO di campioni a
//     32 kHz; il task audio lo svuota con la write bloccante. Si emula un quadro
//     ogni volta che l'anello scende sotto 3 quadri, poi si disegna una volta.
//  2) Audio sintetizzato a **32 kHz esatti** (1.536.000 / 32.000 = 48 cicli
//     per campione, 528 campioni per quadro): il CUS30 col suo contatore a 19
//     bit di frazione di MAME (192 kHz interni) fatto avanzare di 6 passi per
//     campione — stessa aritmetica, nessun ricampionatore.
//  3) I DAC delle voci sono UNIPOLARI (dac_mapper_unsigned): passa-alto a ~15 Hz
//     ([[feedback_dac_unipolare_va_centrato]]).
//  4) Watchdog non emulati (in MAME resettano la macchina solo se il gioco si
//     pianta). EEPROM (nvram del MCU) a zero a ogni avvio = DEFAULT_ALL_0 di MAME.
//  5) **COLORI NATIVI** (il DSI non vuole il byte-swap).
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
#include "esp_memory_utils.h"   // esp_ptr_internal(): dove e' finito un buffer (overlay)
#include "esp_cpu.h"            // esp_cpu_get_cycle_count(): sonde dell'overlay
#if __has_include("driver/ppa.h")
  #include "driver/ppa.h"
  #define G8_HAS_PPA 1
#else
  #define G8_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "audio_pce.h"
#include "sd_rom.h"
#include "galaga88.h"

#include "cpus/m6809/m6809.h"
#include "m6809_bus.h"
#include "cpus/hd63701/hd63701.h"
// YM2151 e' C puro senza guardie __cplusplus: senza extern "C" i simboli
// verrebbero cercati decorati (come in ghouls.cpp).
extern "C" {
#include "mamedef.h"      // ⚠️ PRIMA di ym2151.h (INT16, stream_sample_t)
#include "ym2151.h"
}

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
// screen.set_raw(XTAL(49'152'000)/8, 384, 9+8*8, 9+44*8, 264, 2*8, 30*8):
// area visibile x 73..360, y 16..239 nelle coordinate ASSOLUTE della bitmap,
// che sono quelle in cui ragionano tilemap e sprite di MAME.
#define G8_W     288
#define G8_H     224
#define G8_X0    73
#define G8_Y0    16
#define G8_XEXT  434      // visarea.right() + visarea.left() + 1 (tilemap.cpp)
#define G8_YEXT  256      // visarea.bottom() + visarea.top() + 1

// ⛔⛔ ROT270 -> PPA 0, MISURATO su questa console (BATSUGUN, RAIDEN,
// ARKANOID 2: vedi arkanoid2.cpp). Il fb resta nel verso di MAME, 288x224.
#define G8_ROT_PPA PPA_SRM_ROTATION_ANGLE_0
#define GW    756                     // 288 x 2,625 — come GAPLUS
#define GH    588                     // 224 x 2,625
#define G8_OX ((LCD_H_RES - GW) / 2)
#define G8_OY ((LCD_V_RES - GH) / 2)

#define FRAME_US        16500         // 384 x 264 / 6.144.000
#define G8_CYC_FRAME    25344         // 96 x 264
#define G8_CYC_LINE     96
#define G8_FETTA        40            // quantum 38400 Hz
#define G8_CYC_VBL_FINE (40 * G8_CYC_LINE)   // il vblank va dalla riga 240 alla 16
#define G8_CYC_CAMP     48            // 1.536.000 / 32.000
#define G8_CAMP_QUADRO  528           // 25.344 / 48
#define G8_YM_BLOCCO    8
#define AUD_RATE        32000
#define YM_CLOCK        3579545
#define G8_PEN_NERO     0x2000        // m_c116->black_pen(): fuori dalle 8192 pen

#define PRG_SZ    0x80000             // 8 chip PRG da 64 KB (in MAME ognuno e' ripetuto 8 volte)
#define SND_SZ    0x20000
#define MCU_SZ    0x1000
#define VOICE_SZ  0x60000             // 6 chip da 64 KB
#define CHR_TILES 8192                // la regione e' 16384: la meta' alta e' vuota (zeri)
#define CHR_SZ    (CHR_TILES * 64)
#define MASK_SZ   0x20000             // 16384 maschere da 8 byte
#define OBJ_SPR   2048                // la regione e' 0x100000 / 512
#define OBJ_PIENI 1536                // obj-0..5 riempiono 0xC0000: il resto e' zero
#define OBJ_SZ    (OBJ_SPR * 512)

// DIP: tutti a 1 (= spenti, attivi bassi), service spento.
#define G8_DIPSW  0xFF

// anello audio (coppie L/R)
#define RING_N        4096
#define RING_OBIETTIVO (3 * G8_CAMP_QUADRO)
#define AUD_BLOCCO    256

// ⭐ guadagno finale, MISURATO col banco (vedi la sezione audio)
// A 1/2 la partita del banco usciva a picco 5.983: 2/3 la porta a ~8.000, in
// famiglia con GAPLUS (7.778) e PHOENIX (7.686).
#define G8_GAIN_NUM   2
#define G8_GAIN_DEN   3

// ⭐ OVERLAY DI MISURA ([[feedback_fps_a_passo_fisso_sono_ciechi]],
// [[feedback_overlay_caratteri_grandi]]): tre righe a scala 3 nella banda nera
// SOTTO il gioco (col pannello girato), aggiornate una volta al secondo.
//   E  ms di emulazione per quadro di gioco   G  quadri di gioco al secondo (60,6)
//   R  ms del disegno (render+scala+blit)     D  quadri disegnati al secondo
//   Q  minimo dell'anello audio (campioni)    V  blocchi audio rimasti a secco /s
//   I  KB di RAM interna libera, poi dove stanno S / pen / vista / lut (I o P)
// 0 = spento, costo zero. (07/11: spento dopo il salto analitico delle attese;
// se il gioco tornasse lento si rimette a 1 e si leggono le 4 righe)
#ifndef G8_MISURA
  #define G8_MISURA 0
#endif

// ⛔⛔ RAM «INTERNA» VERA = interna E raggiungibile dal DMA. Su questo sdkconfig
// (CONFIG_ESP_SYSTEM_ALLOW_RTC_FAST_MEM_AS_HEAP=y) anche la RAM del dominio LP
// fa parte dell'heap col cap INTERNAL: e' LENTA per la CPU principale e il DMA
// (PPA) NON ci arriva. Sul device: disegno a 100+ ms, e col PPA a strisce lo
// schermo NERO. Chiedendo anche MALLOC_CAP_DMA la LP resta esclusa; il ripiego
// e' la PSRAM (dietro la cache, e il DMA la raggiunge).
#define G8_CAP_VELOCE (MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA)

// prova A/B del disegno (vedi il ciclo nel task): 1 = acceso, 0 = disegno sempre normale
#ifndef G8_PROVA_AB
  #define G8_PROVA_AB 0
#endif

// ---------------------------------------------------------------- stato
// ⛔⛔⛔ Niente array globali: TUTTO in una struct allocata nel task
// ([[feedback_pce_lento_globali_soglia_vram]]). L'UNICO globale e' `S`.
struct G8Vista;
struct G8Stato {
    m6809_state cpu[3];               // 0 main, 1 sub, 2 suono
    int      resto[3];
    h63_state mcu;
    int      mcu_resto;
    uint8_t  irq[3];                  // linee IRQ tenute (main, sub, suono)
    uint8_t  firq_sub;                // FIRQ della sub (FA00 del main, F800 la azzera)
    uint8_t  irq_mcu;                 // IRQ1 del 63701
    uint8_t  subres;                  // 1 = sub, suono e MCU tenuti in reset
    uint8_t  reset_prec;              // m_reset di subres_w
    // MMU C117
    uint32_t off[2][8];
    const uint8_t *rdp[2][8];
    uint8_t  *wrp[2][8];
    // memorie emulate
    uint8_t  ram[0x8000];             // 0x300000-0x307fff
    uint8_t  triram[0x800];
    uint8_t  scratch[0x800];          // 0x2fc000
    uint8_t  spriteram[0x800];        // 0x2fc800
    uint8_t  vram[0x8000];            // C123: parole a 16 bit, byte ALTO all'indirizzo pari
    uint8_t  ctrl[0x20];              // C123 control8
    // ⭐ la tavolozza GREZZA (24 KB) sta in PSRAM: la toccano solo le scritture
    // del gioco in tavolozza; il disegno legge la LUT. Misurato sul device:
    // con lei dentro la struct restavano 33 KB di RAM interna e la fotografia
    // finiva in PSRAM.
    uint8_t  *pal_r, *pal_g, *pal_b;
    uint16_t c116_regs[8];
    uint8_t  cus_wave[0x100], cus_regs[0x40], cus_shared[0x2c0];
    uint8_t  snd_ram[0x2000];         // 6809 del suono 0x8000-0x9fff
    uint8_t  nvram[0x800];            // MCU 0xc800-0xcfff
    uint8_t  snd_bank;
    uint32_t voice_off;               // banco del MCU, gia' tradotto in offset di voice.bin
    uint8_t  mcu_patch;
    uint8_t  key[8];
    uint32_t key_quot, key_rem, key_numhi;
    uint8_t  ym_addr;
    uint8_t  copy_sprites;
    uint8_t  flip;                    // flip_screen() di driver e sprite
    uint8_t  dac[2];
    uint8_t  dac_gain;                // porta 2 del MCU
    uint8_t  keys;
    // CUS30
    uint32_t v_cnt[8], n_cnt[8], n_seed[8];
    uint8_t  n_state[8];
    // passa-alto dei DAC
    int32_t  hp_x, hp_y;
    // audio del quadro corrente
    int32_t  ym_l[G8_CAMP_QUADRO + G8_YM_BLOCCO], ym_r[G8_CAMP_QUADRO + G8_YM_BLOCCO];
    int32_t  mx_l[G8_CAMP_QUADRO + G8_YM_BLOCCO], mx_r[G8_CAMP_QUADRO + G8_YM_BLOCCO];
    int      n_camp, ym_fatti, cyc_audio;
    void    *ym;

    // dati (puntatori: come variabili static sarebbero globali in piu')
    uint8_t  *prg, *snd, *mcurom, *voice, *chr, *chrmask, *obj;
    uint16_t *lut;                    // 8193 RGB565 (l'ultima = nero)
    uint16_t *pen;                    // UNA striscia 288 x G8_STRISCIA di indici di tavolozza
    uint8_t  *pri;                    // la «screen.priority()» di MAME, per la stessa striscia
    struct G8Vista *vista;            // fotografia dello stato video per il task di disegno
    volatile uint8_t disegno_occupato, fine;
    TaskHandle_t th_disegno;
    // misure per l'overlay (G8_MISURA)
    volatile uint32_t m_render_us, m_render_n, m_secco;
    uint32_t m_cyc[8];                // cicli: main, sub, suono, MCU, audio | piani, sprite, conversione
    volatile uint32_t m_ren_us[3];    // piani+sprite, PPA, invio al pannello
    char     ov_txt[4][24];
    volatile uint8_t ov_nuovo;
    char     dove[4];                 // 'I'/'P' di S, pen, vista, lut
    uint16_t *fb, *gamebuf;
    size_t    fb_sz, gb_sz;
#if G8_HAS_PPA
    ppa_client_handle_t ppa;
    bool      ppa_ok;
#endif
    bool      ppa_direct;
    void     *panel_fb;
    int       vol_ultimo;
    // anello audio
    int16_t  *ring;
    volatile uint32_t ring_w, ring_r;
    int16_t  *aud_out;
    bool      audio_ok;
};
static G8Stato *S = nullptr;

#define fb         (S->fb)
#define gamebuf    (S->gamebuf)
#define fb_sz      (S->fb_sz)
#define gb_sz      (S->gb_sz)
#define ppa        (S->ppa)
#define ppa_ok     (S->ppa_ok)
#define ppa_direct (S->ppa_direct)
#define panel_fb   (S->panel_fb)
#define vol_ultimo (S->vol_ultimo)
#define audio_ok   (S->audio_ok)
#define aud_out    (S->aud_out)

// ---------------------------------------------------------------- bus
// ===== tavolozza (namco_c116.cpp) =====
static inline void g8_lut_set(int c)
{
    S->lut[c] = (uint16_t)(((S->pal_r[c] >> 3) << 11) | ((S->pal_g[c] >> 2) << 5) | (S->pal_b[c] >> 3));
}

static uint8_t g8_c116_rd(uint32_t o)
{
    const uint8_t *ram;
    switch (o & 0x1800) {
        case 0x0000: ram = S->pal_r; break;
        case 0x0800: ram = S->pal_g; break;
        case 0x1000: ram = S->pal_b; break;
        default: {
            const int reg = (o & 0xf) >> 1;
            return (o & 1) ? (uint8_t)(S->c116_regs[reg] & 0xff) : (uint8_t)(S->c116_regs[reg] >> 8);
        }
    }
    return ram[((o & 0x6000) >> 2) | (o & 0x7ff)];
}

static void g8_c116_wr(uint32_t o, uint8_t v)
{
    uint8_t *ram;
    switch (o & 0x1800) {
        case 0x0000: ram = S->pal_r; break;
        case 0x0800: ram = S->pal_g; break;
        case 0x1000: ram = S->pal_b; break;
        default: {
            const int reg = (o & 0xf) >> 1;
            if (o & 1) S->c116_regs[reg] = (uint16_t)((S->c116_regs[reg] & 0xff00) | v);
            else       S->c116_regs[reg] = (uint16_t)((S->c116_regs[reg] & 0x00ff) | (v << 8));
            return;
        }
    }
    const int c = ((o & 0x6000) >> 2) | (o & 0x7ff);
    ram[c] = v;
    g8_lut_set(c);
}

// ===== chiave CUS153 (namcos1_m.cpp, key_type2_r / key_type2_w, key_id 0x31) =====
static uint8_t g8_key_rd(uint32_t o)
{
    S->key_numhi = 0;
    if (o < 4) {
        if (o == 0) return (uint8_t)(S->key_rem >> 8);
        if (o == 1) return (uint8_t)(S->key_rem & 0xff);
        if (o == 2) return (uint8_t)(S->key_quot >> 8);
        return (uint8_t)(S->key_quot & 0xff);
    }
    if (o == 4) return 0x31;
    return 0;
}

static void g8_key_wr(uint32_t o, uint8_t v)
{
    if (o >= 5) return;
    S->key[o] = v;
    if (o == 3) {
        const uint32_t d = ((uint32_t)S->key[0] << 8) | S->key[1];
        const uint32_t n = (S->key_numhi << 16) | ((uint32_t)S->key[2] << 8) | S->key[3];
        if (d) { S->key_quot = n / d; S->key_rem = n % d; }
        else   { S->key_quot = 0xffff; S->key_rem = 0x0000; }
        S->key_numhi = ((uint32_t)S->key[2] << 8) | S->key[3];
    }
}

// ===== CUS30 (sound/namco.cpp, amap) =====
static uint8_t g8_cus_rd(uint32_t o)
{
    o &= 0x3ff;
    if (o < 0x100) return S->cus_wave[o];
    if (o < 0x140) return S->cus_regs[o - 0x100];
    return S->cus_shared[o - 0x140];
}

static void g8_cus_wr(uint32_t o, uint8_t v)
{
    o &= 0x3ff;
    if (o < 0x100)      S->cus_wave[o] = v;
    else if (o < 0x140) S->cus_regs[o - 0x100] = v;   // la voce si ricalcola dai registri
    else                S->cus_shared[o - 0x140] = v;
}

// ===== spazio virtuale a 23 bit (namcos1.cpp, virtual_map) =====
static uint8_t g8_virt_rd(uint32_t va)
{
    if (va >= 0x400000) return S->prg[(((va >> 19) & 7) << 16) | (va & 0xffff)];
    if (va >= 0x300000) return (va < 0x308000) ? S->ram[va - 0x300000] : 0;
    switch (va >> 12) {
        case 0x2e0: case 0x2e1: case 0x2e2: case 0x2e3:
        case 0x2e4: case 0x2e5: case 0x2e6: case 0x2e7:
            return g8_c116_rd(va & 0x7fff);
        case 0x2f0: case 0x2f1: case 0x2f2: case 0x2f3:
        case 0x2f4: case 0x2f5: case 0x2f6: case 0x2f7:
            return S->vram[va & 0x7fff];
        case 0x2f8: case 0x2f9:
            return g8_key_rd(va - 0x2f8000);
        case 0x2fc:
            return (va < 0x2fc800) ? S->scratch[va & 0x7ff] : S->spriteram[va & 0x7ff];
        case 0x2fd:
            return S->ctrl[va & 0x1f];
        case 0x2fe:
            return g8_cus_rd(va);
        case 0x2ff:
            return S->triram[va & 0x7ff];
        default:
            return 0;
    }
}

static void g8_virt_wr(uint32_t va, uint8_t v)
{
    if (va >= 0x400000) return;
    if (va >= 0x300000) { if (va < 0x308000) S->ram[va - 0x300000] = v; return; }
    switch (va >> 12) {
        case 0x2e0: case 0x2e1: case 0x2e2: case 0x2e3:
        case 0x2e4: case 0x2e5: case 0x2e6: case 0x2e7:
            g8_c116_wr(va & 0x7fff, v); return;
        case 0x2f0: case 0x2f1: case 0x2f2: case 0x2f3:
        case 0x2f4: case 0x2f5: case 0x2f6: case 0x2f7:
            S->vram[va & 0x7fff] = v; return;
        case 0x2f8: case 0x2f9:
            g8_key_wr(va - 0x2f8000, v); return;
        case 0x2fc:
            if (va < 0x2fc800) { S->scratch[va & 0x7ff] = v; return; }
            {   // namcos1_sprite.cpp, spriteram_w
                const uint32_t o = va & 0x7ff;
                S->spriteram[o] = v;
                if (o == 0x7f2) S->copy_sprites = 1;
                if (o == 0x7f6) {
                    const uint8_t fl = v & 1;
                    if (fl != (S->flip ? 1 : 0)) S->flip = (v != 0);
                }
            }
            return;
        case 0x2fd:
            S->ctrl[va & 0x1f] = v; return;
        case 0x2fe:
            g8_cus_wr(va, v); return;
        case 0x2ff:
            S->triram[va & 0x7ff] = v; return;
        default:
            return;                   // 0x2c0000 = 3DCS (occhiali 3D): niente
    }
}

// ===== C117 (namco/c117.cpp) =====
static void g8_banco_ptr(int c, int b)
{
    const uint32_t va = S->off[c][b];
    if (va >= 0x400000) {
        S->rdp[c][b] = S->prg + ((((va >> 19) & 7) << 16) | (va & 0xe000));
        S->wrp[c][b] = nullptr;
    } else if (va >= 0x300000 && va < 0x308000) {
        S->rdp[c][b] = S->ram + (va - 0x300000);
        S->wrp[c][b] = S->ram + (va - 0x300000);
    } else {
        S->rdp[c][b] = nullptr;
        S->wrp[c][b] = nullptr;
    }
}

static void g8_subres(int stato);

static void g8_c117_reg(int c, uint16_t a, uint8_t v)
{
    const int reg = (a >> 9) & 0xf;
    switch (reg) {
        case 0: case 1: case 2: case 3: case 4: case 5: case 6: case 7: {
            uint32_t &bank = S->off[c][reg];
            if ((a & 1) == 0) bank = (bank & 0x1fe000) | ((uint32_t)(v & 0x03) * 0x200000);
            else              bank = (bank & 0x600000) | ((uint32_t)v * 0x2000);
            g8_banco_ptr(c, reg);
            break;
        }
        case 8:  if (c == 0) g8_subres((v & 1) ? 0 : 1); break;   // F000 SUBRES
        case 9:  break;                                           // F200 watchdog
        case 11: S->irq[c] = 0; break;                            // F600 IRQ ack
        case 12: if (c == 1) S->firq_sub = 0; break;              // F800 FIRQ ack (il main non ne riceve)
        case 13: if (c == 0) S->firq_sub = 1; break;              // FA00 FIRQ alla sub
        case 14: if (c == 0) { S->off[1][7] = 0x600000 | ((uint32_t)v * 0x2000); g8_banco_ptr(1, 7); } break;
        default: break;
    }
}

static inline uint8_t g8_cpu_rd(int c, uint16_t a)
{
    const uint8_t *p = S->rdp[c][a >> 13];
    if (p) return p[a & 0x1fff];
    return g8_virt_rd(S->off[c][a >> 13] | (a & 0x1fff));
}

static inline void g8_cpu_wr(int c, uint16_t a, uint8_t v)
{
    if (a >= 0xe000) { g8_c117_reg(c, a, v); return; }
    uint8_t *p = S->wrp[c][a >> 13];
    if (p) { p[a & 0x1fff] = v; return; }
    g8_virt_wr(S->off[c][a >> 13] | (a & 0x1fff), v);
}

// ===== 6809 del suono (namcos1.cpp, sound_map) =====
static void g8_ym_sync(void);

static uint8_t g8_snd_rd(uint16_t a)
{
    if (a < 0x4000)  return S->snd[((uint32_t)S->snd_bank << 14) | a];
    if (a >= 0xc000) return S->snd[a - 0xc000];
    if (a < 0x4002)  return (uint8_t)ym2151_read_status(S->ym);
    if (a >= 0x5000 && a < 0x6000) return g8_cus_rd(a);
    if (a >= 0x7000 && a < 0x8000) return S->triram[a & 0x7ff];
    if (a >= 0x8000 && a < 0xa000) return S->snd_ram[a - 0x8000];
    return 0;
}

static void g8_snd_wr(uint16_t a, uint8_t v)
{
    if (a >= 0x8000 && a < 0xa000) { S->snd_ram[a - 0x8000] = v; return; }
    if (a >= 0x7000 && a < 0x8000) { S->triram[a & 0x7ff] = v; return; }
    if (a >= 0x5000 && a < 0x6000) { g8_cus_wr(a, v); return; }
    if (a == 0x4000) { S->ym_addr = v; return; }
    if (a == 0x4001) { g8_ym_sync(); ym2151_write_reg(S->ym, S->ym_addr, v); return; }
    if (a == 0xc000 || a == 0xc001) { S->snd_bank = (uint8_t)((v & 0x70) >> 4); return; }
    if (a == 0xe000) { S->irq[2] = 0; return; }               // audiocpu_irq_ack_w
}

// ===== bus unico delle tre 6809: l'istanza si riconosce dal puntatore =====
static uint8_t g8_rd(m6809_state *s, uint16_t a)
{
    if (s == &S->cpu[0]) return g8_cpu_rd(0, a);
    if (s == &S->cpu[1]) return g8_cpu_rd(1, a);
    return g8_snd_rd(a);
}
static void g8_wr(m6809_state *s, uint16_t a, uint8_t v)
{
    if (s == &S->cpu[0])      g8_cpu_wr(0, a, v);
    else if (s == &S->cpu[1]) g8_cpu_wr(1, a, v);
    else                      g8_snd_wr(a, v);
}
static uint8_t g8_op(m6809_state *s, uint16_t a) { return g8_rd(s, a); }
static const M6809Bus G8_BUS = { g8_rd, g8_wr, g8_op };

// ===== HD63701 (namcos1.cpp, mcu_map + ns1()) =====
// 0x00-0x1f registri interni e 0x80-0xff RAM interna li gestisce il core.
static uint8_t g8_mcu_rd(void *ctx, uint16_t a)
{
    (void)ctx;
    if (a >= 0xf000) return S->mcurom[a - 0xf000];
    if (a >= 0x4000 && a < 0xc000) return S->voice[S->voice_off + (a - 0x4000)];
    if (a >= 0xc000 && a < 0xc800) return S->triram[a & 0x7ff];
    if (a >= 0xc800 && a < 0xd000) return S->nvram[a & 0x7ff];
    if (a >= 0x1000 && a < 0x1004) return G8_DIPSW;           // dsw_r con tutti i DIP a 1
    if (a == 0x1400) {                                        // CONTROL0, attivi bassi
        const uint8_t k = S->keys;
        uint8_t v = 0xff;
        if (k & B_RIGHT) v &= ~0x01;
        if (k & B_LEFT)  v &= ~0x02;
        if (k & B_DOWN)  v &= ~0x04;
        if (k & B_UP)    v &= ~0x08;
        if (k & B_FIRE)  v &= ~0x10;
        if (k & B_START) v &= ~0x80;
        return v;
    }
    if (a == 0x1401) return 0xff;                             // CONTROL1 (2P)
    return 0;
}

static void g8_mcu_bank(uint8_t data)
{
    // mcu_bankswitch_w: bit 2-7 = chip, bit 0-1 = A15/A16
    int bank;
    switch (data & 0xfc) {
        case 0xf8: bank = 0;  data ^= 2; break;
        case 0xf4: bank = 4;  break;
        case 0xec: bank = 8;  break;
        case 0xdc: bank = 12; break;
        case 0xbc: bank = 16; break;
        case 0x7c: bank = 20; break;
        default:   bank = 0;  break;
    }
    bank += (data & 3);
    // voce N di MAME = regione «voice» + N*0x8000; ogni chip da 64 KB sta a
    // k*0x20000 RIPETUTO a +0x10000 (ROM_LOAD_HS): in voice.bin = k*0x10000 + (N&1)*0x8000
    S->voice_off = (uint32_t)(bank >> 2) * 0x10000 + (uint32_t)(bank & 1) * 0x8000;
}

static void g8_mcu_wr(void *ctx, uint16_t a, uint8_t v)
{
    (void)ctx;
    if (a == 0xc000) {                                        // mcu_patch_w (la «kludge» di MAME)
        if (S->mcu_patch == 0xa6) return;
        S->mcu_patch = v;
        S->triram[0] = v;
        return;
    }
    if (a > 0xc000 && a < 0xc800) { S->triram[a & 0x7ff] = v; return; }
    if (a >= 0xc800 && a < 0xd000) { S->nvram[a & 0x7ff] = v; return; }
    if (a == 0xd000) { S->dac[0] = v; return; }
    if (a == 0xd400) { S->dac[1] = v; return; }
    if (a == 0xd800) { g8_mcu_bank(v); return; }
    if (a == 0xf000) { S->irq_mcu = 0; h63_set_irq1(&S->mcu, 0); return; }   // mcu_irq_ack_w
}

static uint8_t g8_mcu_port_rd(void *ctx, int port)
{
    (void)ctx;
    if (port == 1) {                  // «COIN»: bit 0-2 uscite (0), 3 COIN2, 4 COIN1, 5-6 service, 7 libero
        uint8_t v = 0xf8;
        if (S->keys & B_COIN) v &= ~0x10;
        return v;
    }
    return 0xff;
}

static void g8_mcu_port_wr(void *ctx, int port, uint8_t v)
{
    (void)ctx;
    if (port == 2) S->dac_gain = v;   // dac_gain_w; la porta 1 (coin_w) sono solo i contatori
}

// subres_w + reset dei device: sub, suono e MCU seguono la linea di SUBRES
static void g8_subres(int stato)
{
    if (stato != S->reset_prec) { S->mcu_patch = 0; S->reset_prec = (uint8_t)stato; }
    if (S->subres && !stato) {        // linea rilasciata: le tre CPU ripartono dal vettore
        m6809_reset(&S->cpu[1]);
        m6809_reset(&S->cpu[2]);
        h63_reset(&S->mcu);
        S->resto[1] = S->resto[2] = 0; S->mcu_resto = 0;
        S->irq[1] = S->irq[2] = 0; S->firq_sub = 0;
        S->irq_mcu = 0; h63_set_irq1(&S->mcu, 0);
    }
    S->subres = (uint8_t)stato;
}

// ---------------------------------------------------------------- esecuzione
// Fette di 40 cicli, una CPU dopo l'altra, col resto della fetta riportato
// alla successiva (l'idiom di gaplus.cpp). Le linee IRQ/FIRQ sono A LIVELLO:
// si ricopiano nel core prima di OGNI istruzione
// ([[feedback_irq_di_livello_non_si_scarta]]).
// ⭐⭐ SALTO DELLE ATTESE ([[feedback_ottimizzare_contando_accessi]] casi 7-9).
// Misurato col banco: le tre 6809 passano il 55-76% dei fetch in tre cicli
// stretti che aspettano un'interruzione o un'altra CPU:
//   main  $E16C  INC <$2C / LDA <$20 / BNE $E16C           (aspetta $20 = 0)
//   sub   $E05A  INC <$2D / LDA <$21 / ORA <$E6 / BNE $E05A (aspetta $21|$E6 = 0)
//   suono $D02A  LDA $53F3 / BEQ $D02A                      (aspetta $53F3 != 0)
// Dentro UNA fetta gira una CPU sola, quindi cio' che il ciclo legge non puo'
// cambiare: si esegue UN giro vero (i cicli li conta il core), poi si saltano
// i giri interi che stanno nella fetta applicandone l'unico effetto (+k al
// contatore) — stessa memoria, stessi flag (LDA rimette N/Z/V, C non cambia),
// stesso punto di ripresa. Solo se nessuna interruzione puo' entrare. I byte
// del ciclo si CONTROLLANO (il banco $E000 potrebbe cambiare).
// La prova di equivalenza e' nel banco (mk_g88test.py «impronta»): quadri e
// audio identici con e senza.
#ifndef G8_SALTO_ATTESE
  #define G8_SALTO_ATTESE 1
#endif

static const uint8_t ATT_MAIN[6] = { 0x0C, 0x2C, 0x96, 0x20, 0x26, 0xFA };
static const uint8_t ATT_SUB[8]  = { 0x0C, 0x2D, 0x96, 0x21, 0x9A, 0xE6, 0x26, 0xF8 };
static const uint8_t ATT_SND[5]  = { 0xB6, 0x53, 0xF3, 0x27, 0xFB };

static inline uint8_t g8_rdc(int c, uint16_t a) { return (c < 2) ? g8_cpu_rd(c, a) : g8_snd_rd(a); }

static bool g8_codice(int c, uint16_t pc, const uint8_t *cod, int n)
{
    for (int i = 0; i < n; i++) if (g8_rdc(c, (uint16_t)(pc + i)) != cod[i]) return false;
    return true;
}

// la condizione che fa RESTARE nel ciclo
static bool g8_resta(int c, const m6809_state *s)
{
    const uint16_t dp = (uint16_t)(s->DP << 8);
    if (c == 0) return g8_cpu_rd(0, dp | 0x20) != 0;
    if (c == 1) return (g8_cpu_rd(1, dp | 0x21) | g8_cpu_rd(1, dp | 0xE6)) != 0;
    return g8_snd_rd(0x53F3) == 0;
}

// cicli saltati (0 = nessun salto): `restano` = cicli ancora da fare nella fetta
static int g8_salta(int c, m6809_state *s, int restano, int firq)
{
#if G8_SALTO_ATTESE
    // si entra da QUALUNQUE istruzione del ciclo (una fetta puo' finire a meta'
    // giro): `idx` = quale istruzione e' la prossima
    int idx;
    if (c == 0)      idx = (s->PC == 0xE16C) ? 0 : (s->PC == 0xE16E) ? 1 : (s->PC == 0xE170) ? 2 : -1;
    else if (c == 1) idx = (s->PC == 0xE05A) ? 0 : (s->PC == 0xE05C) ? 1 : (s->PC == 0xE05E) ? 2 : (s->PC == 0xE060) ? 3 : -1;
    else             idx = (s->PC == 0xD02A) ? 0 : (s->PC == 0xD02D) ? 1 : -1;
    if (idx < 0) return 0;
    if (S->irq[c] && !(s->CC & M6809_CC_I)) return 0;
    if (firq && !(s->CC & M6809_CC_F)) return 0;
    if (c == 0 && !g8_codice(0, 0xE16C, ATT_MAIN, 6)) return 0;
    if (c == 1 && !g8_codice(1, 0xE05A, ATT_SUB, 8)) return 0;
    if (c == 2 && !g8_codice(2, 0xD02A, ATT_SND, 5)) return 0;
    if (!g8_resta(c, s)) return 0;
    // ⭐⭐ IL CICLO SI CALCOLA, NON SI INTERPRETA (07/11, misurato sul device:
    // ogni istruzione 6809 costava ~300 cicli del P4, e il «giro vero + salto»
    // ne lasciava eseguire comunque ~1 su 3). Ogni istruzione del ciclo si
    // applica con i SUOI cicli e i SUOI effetti, come li fa il core m6809.c:
    //   INC dir  6 cicli  op_inc8: N,Z dal risultato, V se era 0x7F, C invariato
    //   LDA dir  4 / LDA ext 5   A = valore, N,Z dal valore, V = 0
    //   ORA dir  4               A |= valore, N,Z, V = 0
    //   Bcc      3               sempre preso (la condizione e' «resta»)
    // fino al PRIMO confine di istruzione oltre i cicli della fetta, proprio
    // dove si fermerebbe l'esecuzione normale. Quello che il ciclo legge e'
    // costante (gira una CPU sola per fetta, nessuna interruzione puo' entrare).
    const uint16_t dp = (uint16_t)(s->DP << 8);
    if (c < 2 && !S->rdp[c][(dp | 0x20) >> 13]) return 0;       // pagina diretta = RAM vera
    int fatti = 0, ult = 0;
    if (c == 0) {
        static const uint16_t PCS[3] = { 0xE16C, 0xE16E, 0xE170 };
        const uint16_t a2c = dp | 0x2C;
        const uint8_t v20 = g8_cpu_rd(0, dp | 0x20);
        uint8_t cnt = g8_cpu_rd(0, a2c);
        while (fatti < restano) {
            if (idx == 0) {                                     // INC <$2C
                const uint8_t r = (uint8_t)(cnt + 1);
                s->CC &= ~(M6809_CC_N | M6809_CC_Z | M6809_CC_V);
                if (!r) s->CC |= M6809_CC_Z;
                if (r & 0x80) s->CC |= M6809_CC_N;
                if (cnt == 0x7F) s->CC |= M6809_CC_V;
                cnt = r; ult = 6;
            } else if (idx == 1) {                              // LDA <$20
                s->A = v20;
                s->CC &= ~(M6809_CC_N | M6809_CC_Z | M6809_CC_V);
                if (!v20) s->CC |= M6809_CC_Z;
                if (v20 & 0x80) s->CC |= M6809_CC_N;
                ult = 4;
            } else {                                            // BNE $E16C, sui flag VERI
                if (s->CC & M6809_CC_Z) break;                  // non preso: lo esegue il core
                ult = 3;
            }
            fatti += ult;
            idx = (idx + 1) % 3;
        }
        g8_cpu_wr(0, a2c, cnt);
        s->PC = PCS[idx];
    } else if (c == 1) {
        static const uint16_t PCS[4] = { 0xE05A, 0xE05C, 0xE05E, 0xE060 };
        const uint16_t a2d = dp | 0x2D;
        const uint8_t v21 = g8_cpu_rd(1, dp | 0x21), ve6 = g8_cpu_rd(1, dp | 0xE6);
        uint8_t cnt = g8_cpu_rd(1, a2d);
        while (fatti < restano) {
            if (idx == 0) {                                     // INC <$2D
                const uint8_t r = (uint8_t)(cnt + 1);
                s->CC &= ~(M6809_CC_N | M6809_CC_Z | M6809_CC_V);
                if (!r) s->CC |= M6809_CC_Z;
                if (r & 0x80) s->CC |= M6809_CC_N;
                if (cnt == 0x7F) s->CC |= M6809_CC_V;
                cnt = r; ult = 6;
            } else if (idx == 1 || idx == 2) {                  // LDA <$21 / ORA <$E6
                const uint8_t r = (idx == 1) ? v21 : (uint8_t)(s->A | ve6);
                s->A = r;
                s->CC &= ~(M6809_CC_N | M6809_CC_Z | M6809_CC_V);
                if (!r) s->CC |= M6809_CC_Z;
                if (r & 0x80) s->CC |= M6809_CC_N;
                ult = 4;
            } else {                                            // BNE $E05A, sui flag VERI
                if (s->CC & M6809_CC_Z) break;
                ult = 3;
            }
            fatti += ult;
            idx = (idx + 1) % 4;
        }
        g8_cpu_wr(1, a2d, cnt);
        s->PC = PCS[idx];
    } else {
        static const uint16_t PCS[2] = { 0xD02A, 0xD02D };
        const uint8_t v = g8_snd_rd(0x53F3);
        while (fatti < restano) {
            if (idx == 0) {                                     // LDA $53F3
                s->A = v;
                s->CC &= ~(M6809_CC_N | M6809_CC_Z | M6809_CC_V);
                if (!v) s->CC |= M6809_CC_Z;
                if (v & 0x80) s->CC |= M6809_CC_N;
                ult = 5;
            } else {                                            // BEQ $D02A, sui flag VERI
                if (!(s->CC & M6809_CC_Z)) break;
                ult = 3;
            }
            fatti += ult;
            idx = (idx + 1) % 2;
        }
        s->PC = PCS[idx];
    }
    s->cycles = ult;
    s->total_cycles += fatti;
    return fatti;
#else
    (void)c; (void)s; (void)restano; (void)firq;
    return 0;
#endif
}

static void g8_corri6809(int c, int fino, int firq)
{
    m6809_state *s = &S->cpu[c];
    int fatti = S->resto[c];
    // l'intervallo di indirizzi del ciclo d'attesa di questa CPU
    const uint16_t pc_da = (c == 0) ? 0xE16C : (c == 1) ? 0xE05A : 0xD02A;
    const uint16_t pc_a  = (c == 0) ? 0xE170 : (c == 1) ? 0xE060 : 0xD02D;
    while (fatti < fino) {
        s->irq_pending  = S->irq[c];
        s->firq_pending = (uint8_t)firq;
        // il PC si confronta QUI: la chiamata costa solo quando si e' all'ingresso del ciclo
        const int salto = (s->PC >= pc_da && s->PC <= pc_a) ? g8_salta(c, s, fino - fatti, firq) : 0;
        fatti += salto ? salto : m6809_step(s);
        if (c == 1) firq = S->firq_sub;   // la sub puo' azzerarsi la FIRQ da sola
    }
    S->resto[c] = fatti - fino;
}

static void g8_audio_campione(void);

// sonde di tempo: sul device, con l'overlay acceso, contano i CICLI della CPU
// (una lettura di registro: costo trascurabile); spente = vuote. Il banco del
// PC le definisce per conto suo prima di questo codice.
#ifndef G8_SONDA
  #if G8_MISURA
    #define G8_SONDA(i)      const uint32_t g8_c0_##i = esp_cpu_get_cycle_count()
    #define G8_SONDA_FINE(i) S->m_cyc[i] += esp_cpu_get_cycle_count() - g8_c0_##i
  #else
    #define G8_SONDA(i)
    #define G8_SONDA_FINE(i)
  #endif
#endif

static void g8_fetta(int cicli)
{
    G8_SONDA(0); g8_corri6809(0, cicli, 0); G8_SONDA_FINE(0);
    if (!S->subres) {
        G8_SONDA(1); g8_corri6809(1, cicli, S->firq_sub); G8_SONDA_FINE(1);
        const int ymirq = (ym2151_read_status(S->ym) & 3) ? 1 : 0;   // IRQ del YM2151 -> FIRQ
        G8_SONDA(2); g8_corri6809(2, cicli, ymirq); G8_SONDA_FINE(2);
        const int fino = cicli - S->mcu_resto;
        G8_SONDA(3); S->mcu_resto = (fino > 0) ? h63_execute(&S->mcu, fino) - fino : -fino; G8_SONDA_FINE(3);
    }
    S->cyc_audio += cicli;
    G8_SONDA(4);
    while (S->cyc_audio >= G8_CYC_CAMP) {
        S->cyc_audio -= G8_CYC_CAMP;
        g8_audio_campione();
    }
    G8_SONDA_FINE(4);
}

static void g8_copia_sprite(void);
static void g8_audio_chiudi_quadro(void);

// Il quadro parte dall'INIZIO del vblank (riga 240): screen_vblank(1) copia gli
// sprite e alza le IRQ di main e sub; 40 righe dopo (riga 16) screen_vblank(0)
// alza quelle del suono e del MCU.
static void g8_run_frame(void)
{
    S->keys = bt_get_buttons();
    S->n_camp = 0; S->ym_fatti = 0;

    g8_copia_sprite();
    S->irq[0] = 1;
    S->irq[1] = 1;

    int fatti = 0;
    bool fine_vbl = false;
    while (fatti < G8_CYC_FRAME) {
        if (!fine_vbl && fatti >= G8_CYC_VBL_FINE) {
            fine_vbl = true;
            S->irq[2] = 1;
            S->irq_mcu = 1;
            h63_set_irq1(&S->mcu, 1);
        }
        const int n = (G8_CYC_FRAME - fatti < G8_FETTA) ? (G8_CYC_FRAME - fatti) : G8_FETTA;
        g8_fetta(n);
        fatti += n;
    }
    g8_audio_chiudi_quadro();
}

// ---------------------------------------------------------------- disegno
// screen_update di namcos1_v.cpp. Tutto in coordinate ASSOLUTE della bitmap
// (x 73..360, y 16..239).
//
// ⭐⭐ Il disegno gira sul CORE 0, in parallelo all'emulazione (core 1), da una
// FOTOGRAFIA dello stato video presa fra un quadro e l'altro (G8Vista):
// videoram, controlli del C123, sprite, registri e tavolozza del C116. Cosi'
// l'emulazione non aspetta mai il disegno, e il disegno non vede mai un quadro
// a meta' ([[feedback_chi_disegna_su_quale_core]]).
// ⭐ A STRISCE di G8_STRISCIA righe: `pen`/`pri` sono una striscia sola, e
// stanno in RAM interna ([[feedback_ottimizzare_contando_accessi]] caso 6).
#define G8_STRISCIA 32

struct G8Vista {
    uint8_t  vram[0x8000];
    uint8_t  spriteram[0x800];
    uint8_t  ctrl[0x20];
    uint16_t c116_regs[8];
    uint8_t  flip;
    // ⚠️ la LUT NON e' nella fotografia (16 KB in meno di RAM interna): il
    // disegno legge quella viva, S->lut. Un colore cambiato mentre si disegna
    // puo' entrare nello stesso quadro: al piu' una striscia col colore nuovo.
};

struct G8Clip { int x0, x1, y0, y1; };   // inclusivi

static inline int g8_mod(int v, int m) { v %= m; return (v < 0) ? v + m : v; }

// la fotografia: sul core dell'emulazione, fra due quadri
static void g8_fotografa(G8Vista *V)
{
    memcpy(V->vram, S->vram, sizeof(V->vram));
    memcpy(V->spriteram, S->spriteram, sizeof(V->spriteram));
    memcpy(V->ctrl, S->ctrl, sizeof(V->ctrl));
    memcpy(V->c116_regs, S->c116_regs, sizeof(V->c116_regs));
    V->flip = S->flip;
}

// Un piano del C123 (namco_c123tmap.cpp + tilemap.cpp draw_instance), con la
// maschera a 1 bit (tile_apply_bitmask: bit 0x80 >> x, 0 = trasparente).
// A BLOCCHI: un carattere alla volta (fino a 8 pixel), e un blocco tutto
// trasparente costa un confronto. `pd`/`pp` puntano alla riga della striscia.
static void g8_piano(const G8Vista *V, int i, const G8Clip &cl, uint8_t prio, int sy0)
{
    static const int ADJ[4] = { 4, 2, 1, 0 };
    const bool scorre = (i < 4);
    const int W    = scorre ? 512 : 288;
    const int H    = scorre ? ((i == 3) ? 256 : 512) : 224;
    const int cols = scorre ? 64 : 36;
    const int base = scorre ? i * 0x1000 : ((i == 4) ? 0x3808 : 0x3c08);   // in parole
    const uint16_t paloff = (uint16_t)(0x800 + ((V->ctrl[0x18 + i] & 7) << 8));
    const bool fl = (V->flip != 0);

    int sx = 0, sy = 0, dx, dxf, dy, dyf;
    if (scorre) {
        // init_scroll: scroll a 16 bit dai byte di controllo, negato col flip
        sx = ((V->ctrl[i * 4 + 0] & 0xff) << 8) | (V->ctrl[i * 4 + 1] & 0xff);
        sy = ((V->ctrl[i * 4 + 2] & 0xff) << 8) | (V->ctrl[i * 4 + 3] & 0xff);
        if (fl) { sx = -sx; sy = -sy; }
        dx  = G8_X0 - (44 + ADJ[i]);  dxf = G8_X0 + 288 + (44 + ADJ[i]);
        dy  = G8_Y0 - 24;             dyf = G8_Y0 + 224 + 24;
    } else {
        dx = dxf = G8_X0;
        dy = dyf = G8_Y0;
    }
    // effective_rowscroll / effective_colscroll
    const int vx = g8_mod(fl ? (G8_XEXT - W - (dxf - sx)) : (dx - sx), W);
    const int vy = g8_mod(fl ? (G8_YEXT - H - (dyf - sy)) : (dy - sy), H);
    const uint8_t *vram = V->vram;
    const uint8_t *chrmask = S->chrmask;
    const uint8_t *chr = S->chr;

    for (int Y = cl.y0; Y <= cl.y1; Y++) {
        int py = g8_mod(Y - vy, H);
        if (fl) py = H - 1 - py;
        const int trow = base + (py >> 3) * cols;
        const int ry = py & 7;
        uint16_t *pd = S->pen + (size_t)(Y - sy0) * G8_W + (cl.x0 - G8_X0);
        uint8_t  *pp = S->pri + (size_t)(Y - sy0) * G8_W + (cl.x0 - G8_X0);
        int px = g8_mod(cl.x0 - vx, W);           // colonna del pixmap (prima del flip)
        int resta = cl.x1 - cl.x0 + 1;
        while (resta > 0) {
            const int x  = fl ? (W - 1 - px) : px;
            const int tx = x & 7;
            int n = fl ? (tx + 1) : (8 - tx);     // pixel di questo carattere nel verso dello schermo
            if (n > resta) n = resta;
            const int w = trow + (x >> 3);
            const int code = ((vram[2 * w] << 8) | vram[2 * w + 1]) & 0x3fff;
            const uint8_t m = chrmask[code * 8 + ry];
            if (m) {
                if (code < CHR_TILES) {
                    // ⭐ la riga del carattere (8 byte, allineata a 8) in DUE letture
                    // da 32 bit dalla PSRAM invece che fino a 8 da un byte: misurato
                    // sul device, ogni accesso alla PSRAM costa centinaia di cicli.
                    const uint32_t *r32 = (const uint32_t *)(chr + code * 64 + ry * 8);
                    uint8_t riga[8];
                    const uint32_t lo = r32[0], hi = r32[1];
                    riga[0] = (uint8_t)lo; riga[1] = (uint8_t)(lo >> 8); riga[2] = (uint8_t)(lo >> 16); riga[3] = (uint8_t)(lo >> 24);
                    riga[4] = (uint8_t)hi; riga[5] = (uint8_t)(hi >> 8); riga[6] = (uint8_t)(hi >> 16); riga[7] = (uint8_t)(hi >> 24);
                    if (!fl) {
                        for (int k = 0; k < n; k++)
                            if (m & (0x80 >> (tx + k))) { pd[k] = (uint16_t)(paloff + riga[tx + k]); pp[k] = prio; }
                    } else {
                        for (int k = 0; k < n; k++)
                            if (m & (0x80 >> (tx - k))) { pd[k] = (uint16_t)(paloff + riga[tx - k]); pp[k] = prio; }
                    }
                } else {                          // meta' alta della regione: pixel 0
                    for (int k = 0; k < n; k++)
                        if (m & (0x80 >> (fl ? tx - k : tx + k))) { pd[k] = paloff; pp[k] = prio; }
                }
            }
            pd += n; pp += n; resta -= n;
            px += n; if (px >= W) px -= W;
        }
    }
}

// namcos1_sprite.cpp draw_sprites + drawgfxt.ipp (PIXEL_OP_REBASE_TRANSPEN_PRIORITY
// e PIXEL_OP_REBASE_TRANSTABLE16_PRIORITY). La lista va da 0x7e0 a 0x000: il
// primo disegnato marca la priorita' a 31 e vince sui successivi.
static inline uint8_t g8_obj_pix(int code, int x, int y)
{
    if (code >= OBJ_PIENI) return 0;
    const uint8_t b = S->obj[(size_t)code * 512 + ((x >> 4) + ((y >> 4) << 1)) * 128 + (y & 15) * 8 + ((x & 15) >> 1)];
    return (x & 1) ? (b & 15) : (b >> 4);
}

static void g8_sprites(const G8Vista *V, const G8Clip &cl, int sy0)
{
    static const int SIZE[4] = { 16, 8, 32, 4 };
    const uint8_t *sr = V->spriteram;
    const int xoffs = sr[0x7f5] + ((sr[0x7f4] & 1) << 8);
    const int yoffs = sr[0x7f7];
    for (int src = 0x800 - 0x20; src >= 0; src -= 0x10) {
        const uint8_t *s = sr + src;
        const uint8_t attr1 = s[10], attr2 = s[14];
        uint32_t color = s[12];
        int flipx = (attr1 >> 5) & 1;
        int flipy = attr2 & 1;
        const int sizex = SIZE[(attr1 & 0xc0) >> 6];
        const int sizey = SIZE[(attr2 & 0x06) >> 1];
        const int tx = (attr1 & 0x18) & ~(sizex - 1);
        const int ty = (attr2 & 0x18) & ~(sizey - 1);
        int sx = s[13] + ((color & 0x01) << 8);
        int sy = -(int)s[15] - sizey;
        const int code = (s[11] & 0xff) + ((attr1 & 7) << 8);       // sprite_bank_cb
        const uint32_t pmask = (((0xffu << (((attr2 & 0xe0) >> 5) + 1)) & 0xff)) | 0x80000000u;
        color >>= 1;
        sx += xoffs;
        sy -= yoffs;
        if (V->flip) {
            sx = -sx - sizex;
            sy = -sy - sizey;
            flipx = !flipx;
            flipy = !flipy;
        }
        sy++;                                                       // ritardato di una riga
        const int X0 = sx & 0x1ff;
        const int Y0 = ((sy + 16) & 0xff) - 16;
        const bool ombra = (color == 0x7f);                         // sprite_shadow_cb
        const uint16_t cbase = (uint16_t)(color * 16);

        // solo le righe e le colonne dentro la finestra (la striscia)
        const int j0 = (cl.y0 > Y0) ? cl.y0 - Y0 : 0;
        const int j1 = (cl.y1 < Y0 + sizey - 1) ? cl.y1 - Y0 : sizey - 1;
        const int i0 = (cl.x0 > X0) ? cl.x0 - X0 : 0;
        const int i1 = (cl.x1 < X0 + sizex - 1) ? cl.x1 - X0 : sizex - 1;
        if (j0 > j1 || i0 > i1) continue;
        for (int j = j0; j <= j1; j++) {
            const int Y = Y0 + j;
            const int syy = ty + (flipy ? (sizey - 1 - j) : j);
            uint16_t *pd = S->pen + (size_t)(Y - sy0) * G8_W;
            uint8_t  *pp = S->pri + (size_t)(Y - sy0) * G8_W;
            for (int i = i0; i <= i1; i++) {
                const int X = X0 + i;
                const uint8_t pen = g8_obj_pix(code, tx + (flipx ? (sizex - 1 - i) : i), syy);
                if (pen == 15) continue;
                uint16_t &d = pd[X - G8_X0];
                uint8_t  &p = pp[X - G8_X0];
                if (!ombra) {
                    if (((1u << (p & 0x1f)) & pmask) == 0) d = (uint16_t)(cbase + pen);
                    p = 31;
                } else if ((p & 0x80) == 0 && ((1u << (p & 0x1f)) & pmask) == 0) {
                    // shadow_table di video_start: solo i colori dei piani (0x800-0xfff)
                    // passano alla pagina d'ombra; tutto il resto resta com'e'
                    if (d >= 0x800 && d < 0x1000) d = (uint16_t)(d + 0x800);
                    p = (uint8_t)(p | 0x80);                        // pridata | (DRAWMODE_SHADOW << 6)
                }
            }
        }
    }
}

// namcos1_sprite.cpp copy_sprites(), chiamata da screen_vblank(1)
static void g8_copia_sprite(void)
{
    if (!S->copy_sprites) return;
    for (int i = 0; i < 0x800; i += 16)
        for (int j = 10; j < 16; j++)
            S->spriteram[i + j] = S->spriteram[i + j - 6];
    S->copy_sprites = 0;
}

// manda la striscia (gia' in RGB565 dentro S->pen) al pannello: sul device la
// scala il PPA; il banco del PC la ricopia in un fb intero per le impronte
static void g8_striscia_fuori(int sy0);

static void g8_render(const G8Vista *V)
{
    // finestra del C116
    G8Clip win = { G8_X0, G8_X0 + G8_W - 1, G8_Y0, G8_Y0 + G8_H - 1 };
    int v = (int)V->c116_regs[0] - 1;            if (win.x0 < v) win.x0 = v;
    v = (int)V->c116_regs[1] - 1 - 1;            if (win.x1 > v) win.x1 = v;
    v = (int)V->c116_regs[2] - 0x11;             if (win.y0 < v) win.y0 = v;
    v = (int)V->c116_regs[3] - 0x11 - 1;         if (win.y1 > v) win.y1 = v;

    for (int sy0 = G8_Y0; sy0 < G8_Y0 + G8_H; sy0 += G8_STRISCIA) {
        const int sy1 = sy0 + G8_STRISCIA - 1;
        // fondo: black_pen su tutta la striscia
        {
            uint32_t *q = (uint32_t *)S->pen;
            const uint32_t n2 = ((uint32_t)G8_PEN_NERO << 16) | G8_PEN_NERO;
            for (int k = 0; k < G8_W * G8_STRISCIA / 2; k++) q[k] = n2;
        }
        G8Clip cl = win;
        if (cl.y0 < sy0) cl.y0 = sy0;
        if (cl.y1 > sy1) cl.y1 = sy1;
        if (cl.x0 <= cl.x1 && cl.y0 <= cl.y1) {
            for (int y = cl.y0; y <= cl.y1; y++)
                memset(S->pri + (size_t)(y - sy0) * G8_W + (cl.x0 - G8_X0), 0, (size_t)(cl.x1 - cl.x0 + 1));
            G8_SONDA(5);
            for (int prio = 0; prio < 8; prio++)
                for (int i = 0; i < 6; i++) {
                    const uint8_t c = V->ctrl[0x10 + i];
                    if ((c & 7) == prio && !(c & 8)) g8_piano(V, i, cl, (uint8_t)prio, sy0);
                }
            G8_SONDA_FINE(5);
            G8_SONDA(6);
            g8_sprites(V, cl, sy0);
            G8_SONDA_FINE(6);
        }
        // indici -> RGB565 SUL POSTO, nella striscia in RAM interna, e la striscia
        // va subito al pannello. ⛔ Niente fb intero in PSRAM: misurato sul
        // device, scrivere 129 KB di PSRAM pixel per pixel costava 38 ms.
        G8_SONDA(7);
        const uint16_t *lut = S->lut;
        uint16_t *pen = S->pen;
        for (int k = 0; k < G8_W * G8_STRISCIA; k++) pen[k] = lut[pen[k]];
        g8_striscia_fuori(sy0);
        G8_SONDA_FINE(7);
    }
}

// ---------------------------------------------------------------- scala/blit
// ⭐ UNA STRISCIA ALLA VOLTA: 32 righe x 2,625 = 84 righe di pannello ESATTE,
// quindi le 7 strisce si affiancano senza buchi ne' sovrapposizioni
// (7 x 84 = 588 = GH). La striscia sta in RAM interna (S->pen, gia' RGB565).
#define G8_RIGHE_OUT ((G8_STRISCIA * GH) / G8_H)     // 84

static void g8_striscia_fuori(int sy0)
{
    const int k = (sy0 - G8_Y0) / G8_STRISCIA;     // 0..6
    const size_t st_sz = (size_t)G8_W * G8_STRISCIA * 2;
#if G8_HAS_PPA
    // ⛔ il PPA SOLO su un ingresso che il DMA raggiunge davvero: su un buffer
    // in RAM LP il 2D-DMA non arriva e il task resta appeso (schermo NERO col
    // suono che continua, visto sul device). Altrimenti il ripiego software.
    if (ppa_ok && (esp_ptr_dma_capable(S->pen) || esp_ptr_dma_ext_capable(S->pen))) {
        esp_cache_msync(S->pen, st_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};
        op.in.buffer          = S->pen;
        op.in.pic_w           = G8_W;  op.in.pic_h   = G8_STRISCIA;
        op.in.block_w         = G8_W;  op.in.block_h = G8_STRISCIA;
        op.in.block_offset_x  = 0;     op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? G8_OX : 0;
        op.out.block_offset_y = (direct ? G8_OY : 0) + k * G8_RIGHE_OUT;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = G8_ROT_PPA;
        // con 0/180 gli assi NON si scambiano
        op.scale_x            = (float)GW / (float)G8_W;      // 756/288 = 2,625
        op.scale_y            = (float)GH / (float)G8_H;      // 588/224 = 2,625
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) { ppa_direct = direct; return; }
        ppa_ok = false;
    }
#endif
    // ripiego software, dentro gamebuf
    ppa_direct = false;
    if (!gamebuf) return;
    for (int y = 0; y < G8_RIGHE_OUT; y++) {
        const uint16_t *src = S->pen + (size_t)((y * G8_STRISCIA) / G8_RIGHE_OUT) * G8_W;
        uint16_t *dst = gamebuf + (size_t)(k * G8_RIGHE_OUT + y) * GW;
        const uint32_t xstep = ((uint32_t)G8_W << 16) / GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void g8_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(G8_OX, G8_OY, G8_OX + GW, G8_OY + GH, gamebuf);
}

// ⛔⛔ Barra del volume nella BANDA NERA del pannello, copiata da GAPLUS
// (stesso pannello girato) ([[feedback_barra_volume_player_autonomi]]).
static void g8_vol_bar_pannello(void)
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
// LIVELLI nel rapporto di MAME (ns1()): YM2151 route 0.50, CUS30 route 0.50
// (somma voce x volume / MIX_RES=1024), due DAC route 0.50 con guadagno
// (g+1)/4 dalla porta 2 del MCU. In int16 (x32768): YM x 1/2, CUS30 x 16,
// DAC x 16*(g+1). G8_GAIN_NUM/DEN abbassa tutto INSIEME (rapporti intatti).

// il YM2151 si porta al campione corrente prima di ogni scrittura e ogni
// G8_YM_BLOCCO campioni: i suoi timer danno la FIRQ della 6809 del suono.
static void g8_ym_sync(void)
{
    const int n = S->n_camp - S->ym_fatti;
    if (n <= 0) return;
    SAMP *bufs[2] = { (SAMP *)(S->ym_l + S->ym_fatti), (SAMP *)(S->ym_r + S->ym_fatti) };
    ym2151_update_one(S->ym, bufs, n);
    S->ym_fatti = S->n_camp;
}

// un campione a 32 kHz di CUS30 + DAC (namco_cus30_device::sound_stream_update)
static void g8_audio_campione(void)
{
    int32_t L = 0, R = 0;
    const uint8_t *rg = S->cus_regs;
    for (int ch = 0; ch < 8; ch++) {
        const int lv = rg[ch * 8 + 0] & 0x0f;
        const int rv = rg[ch * 8 + 4] & 0x0f;
        if (!lv && !rv) continue;                       // MAME non avanza le voci mute
        const bool rumore = (rg[((ch + 7) & 7) * 8 + 4] & 0x80) != 0;   // noise_sw dal reg 4 della voce PRIMA
        const uint32_t freq = ((uint32_t)(rg[ch * 8 + 1] & 15) << 16) | ((uint32_t)rg[ch * 8 + 2] << 8) | rg[ch * 8 + 3];
        if (rumore) {
            // a 192 kHz interni: un passo di rumore ogni 8 campioni, c += f<<4;
            // per un campione a 32 kHz (6 interni) c += (f<<4)*6/8 = f*12
            const int16_t ln = (int16_t)(0x07 * (lv >> 1)), rn = (int16_t)(0x07 * (rv >> 1));
            if (S->n_state[ch]) { L += ln; R += rn; } else { L -= ln; R -= rn; }
            uint32_t c = S->n_cnt[ch] + (freq & 0xff) * 12;
            int cnt = (int)(c >> 12);
            c &= (1 << 12) - 1;
            for (; cnt > 0; cnt--) {
                if ((S->n_seed[ch] + 1) & 2) S->n_state[ch] ^= 1;
                if (S->n_seed[ch] & 1) S->n_seed[ch] ^= 0x28000;
                S->n_seed[ch] >>= 1;
            }
            S->n_cnt[ch] = c;
        } else {
            // waveform_r Packed: nibble alto poi basso; posizione = contatore >> 19
            const int idx = ((rg[ch * 8 + 1] >> 4) << 5) + ((S->v_cnt[ch] >> 19) & 0x1f);
            const int w = ((S->cus_wave[(idx >> 1) & 0xff] >> ((~idx & 1) << 2)) & 0x0f) - 8;
            L += w * lv;
            R += w * rv;
            S->v_cnt[ch] += freq * 6;                   // 6 passi da 192 kHz
        }
    }
    L *= 16; R *= 16;

    // DAC delle voci (dac_mapper_unsigned 0..1) con il loro guadagno, mono su L e R
    const int g0 = (((S->dac_gain >> 2) & 1) << 1) | (S->dac_gain & 1);
    const int g1 = (((S->dac_gain >> 4) & 1) << 1) | ((S->dac_gain >> 3) & 1);
    const int32_t x = (int32_t)S->dac[0] * 16 * (g0 + 1) + (int32_t)S->dac[1] * 16 * (g1 + 1);
    // passa-alto 1 polo a ~15 Hz: y = x - x1 + a*y1, a = 32672/32768
    const int32_t y = x - S->hp_x + (int32_t)(((int64_t)S->hp_y * 32672) / 32768);
    S->hp_x = x; S->hp_y = y;

    const int n = S->n_camp;
    S->mx_l[n] = L + y;
    S->mx_r[n] = R + y;
    S->n_camp = n + 1;
    if (S->n_camp - S->ym_fatti >= G8_YM_BLOCCO) g8_ym_sync();
}

static inline uint32_t g8_ring_pieno(void) { return S->ring_w - S->ring_r; }

static void g8_audio_chiudi_quadro(void)
{
    g8_ym_sync();
    const int n = S->n_camp;
    // ⚠️ l'anello passa fra DUE core: prima si scrivono i campioni, poi (dopo
    // una barriera) si pubblica l'indice. Mai l'indice prima dei dati.
    uint32_t w = S->ring_w;
    const uint32_t r0 = S->ring_r;
    for (int i = 0; i < n; i++) {
        int32_t l = (S->mx_l[i] + S->ym_l[i] / 2) * G8_GAIN_NUM / G8_GAIN_DEN;
        int32_t r = (S->mx_r[i] + S->ym_r[i] / 2) * G8_GAIN_NUM / G8_GAIN_DEN;
        if (l >  32767) l =  32767; if (l < -32768) l = -32768;
        if (r >  32767) r =  32767; if (r < -32768) r = -32768;
        if (w - r0 >= RING_N) break;                   // pieno: si scarta (non succede col ritmo giusto)
        const uint32_t k = (w % RING_N) * 2;
        S->ring[k] = (int16_t)l; S->ring[k + 1] = (int16_t)r;
        w++;
    }
    __sync_synchronize();
    S->ring_w = w;
}

// Task audio sul core 0: svuota l'anello con la write BLOCCANTE, che e'
// l'orologio di tutto ([[feedback_task_audio_indietro_watchdog]]).
static void g8_audio_task(void *arg)
{
    (void)arg;
    int16_t ul = 0, ur = 0;
    for (;;) {
        const uint32_t w = S->ring_w;                 // indice pubblicato dal core 1
        __sync_synchronize();                         // ...e solo dopo i suoi campioni
        uint32_t r = S->ring_r;
        if (w - r < AUD_BLOCCO) S->m_secco++;         // misura: blocco non pieno = audio a secco
        for (int i = 0; i < AUD_BLOCCO; i++) {
            if (r != w) {
                const uint32_t k = (r % RING_N) * 2;
                ul = S->ring[k]; ur = S->ring[k + 1];
                r++;
            }
            aud_out[2 * i] = ul; aud_out[2 * i + 1] = ur;   // vuoto: si tiene l'ultimo (niente click)
        }
        __sync_synchronize();
        S->ring_r = r;
        audio_pce_write(aud_out, AUD_BLOCCO);
    }
}

static void g8_audio_init(void)
{
    // ⛔⛔⛔ L'audio PRIMA del framebuffer ([[feedback_audio_muto_e_ram_interna]]):
    // le tabelle del YM2151 (26 KB) si prendono la RAM interna per prime.
    audio_pce_begin();
    aud_out = (int16_t *)heap_caps_calloc(AUD_BLOCCO * 2, 2, G8_CAP_VELOCE);
    if (!aud_out) aud_out = (int16_t *)heap_caps_calloc(AUD_BLOCCO * 2, 2, MALLOC_CAP_SPIRAM);
    S->ring = (int16_t *)heap_caps_calloc(RING_N * 2, 2, G8_CAP_VELOCE);
    if (!S->ring) S->ring = (int16_t *)heap_caps_calloc(RING_N * 2, 2, MALLOC_CAP_SPIRAM);
    S->ym = ym2151_init(YM_CLOCK, AUD_RATE);
    audio_ok = (aud_out && S->ring && S->ym);
    if (S->ym) ym2151_reset_chip(S->ym);
}

// ---------------------------------------------------------------- caricamento
static bool g8_load_all(char *err, size_t errlen)
{
    struct F { const char *p; size_t n; uint8_t **dst; bool calda; size_t alloc; };
    const F FILES[] = {
        { "/sdcard/galaga88/mcu.bin",   MCU_SZ,     &S->mcurom,  true,  MCU_SZ   },
        { "/sdcard/galaga88/prg.bin",   PRG_SZ,     &S->prg,     false, PRG_SZ   },
        { "/sdcard/galaga88/snd.bin",   SND_SZ,     &S->snd,     false, SND_SZ   },
        { "/sdcard/galaga88/voice.bin", VOICE_SZ,   &S->voice,   false, VOICE_SZ },
        { "/sdcard/galaga88/chr.bin",   CHR_SZ,     &S->chr,     false, CHR_SZ   },
        { "/sdcard/galaga88/mask.bin",  MASK_SZ,    &S->chrmask, false, MASK_SZ  },
        // obj.bin = 1536 sprite pieni; gli altri 512 della regione MAME sono zeri
        { "/sdcard/galaga88/obj.bin",   OBJ_PIENI * 512, &S->obj, false, OBJ_SZ  },
    };
    if (!sd_mount_ready()) { snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED")); return false; }

    for (size_t i = 0; i < sizeof(FILES) / sizeof(FILES[0]); i++) {
        uint8_t *p = (uint8_t *)heap_caps_calloc(1, FILES[i].alloc, FILES[i].calda ? G8_CAP_VELOCE : MALLOC_CAP_SPIRAM);
        if (!p) p = (uint8_t *)heap_caps_calloc(1, FILES[i].alloc, MALLOC_CAP_SPIRAM);
        if (!p) { snprintf(err, errlen, TR("MEMORIA ESAURITA", "OUT OF MEMORY")); return false; }
        *FILES[i].dst = p;
        if (sd_read_exact(FILES[i].p, p, FILES[i].n) != FILES[i].n) {
            snprintf(err, errlen, TR("MANCA/ERRATO %s", "MISSING/BAD %s"), FILES[i].p + 8);
            return false;
        }
        vTaskDelay(1);
    }
    return true;
}

// Stato all'accensione: machine_reset() + device_reset() della C117 + reset dei device.
static void g8_reset(void)
{
    memset(S->off, 0, sizeof(S->off));
    S->off[0][0] = 0x0180 * 0x2000;
    S->off[0][1] = 0x0180 * 0x2000;
    S->off[0][7] = 0x03ff * 0x2000;
    S->off[1][0] = 0x0180 * 0x2000;
    S->off[1][7] = 0x03ff * 0x2000;
    for (int c = 0; c < 2; c++) for (int b = 0; b < 8; b++) g8_banco_ptr(c, b);

    memset(S->key, 0, sizeof(S->key));
    S->key_quot = S->key_rem = S->key_numhi = 0;
    S->mcu_patch = 0;
    S->snd_bank = 0;
    g8_mcu_bank(0);
    S->voice_off = 0;                 // m_mcubank: entry 0 finche' il MCU non scrive
    S->flip = 0;
    S->copy_sprites = 0;
    for (int ch = 0; ch < 8; ch++) { S->v_cnt[ch] = 0; S->n_cnt[ch] = 0; S->n_seed[ch] = 1; S->n_state[ch] = 0; }

    m6809_bus_set(&G8_BUS);
    h63_init(&S->mcu, S, g8_mcu_rd, g8_mcu_wr, g8_mcu_port_rd, g8_mcu_port_wr);

    for (int c = 0; c < 3; c++) { S->irq[c] = 0; S->resto[c] = 0; }
    S->firq_sub = 0; S->irq_mcu = 0;
    // la C117 asserisce SUBRES al reset: sub, suono e MCU fermi finche' il
    // main non scrive F000 col bit 0 a 1
    S->subres = 1; S->reset_prec = 1;
    m6809_reset(&S->cpu[0]);
    m6809_reset(&S->cpu[1]);
    m6809_reset(&S->cpu[2]);
    h63_reset(&S->mcu);
    h63_set_irq1(&S->mcu, 0);
    S->mcu_resto = 0;
    S->cyc_audio = 0;
}

// ---------------------------------------------------------------- messaggi
static void g8_text_direct(int x, int y, const char *s, uint16_t fg, int SCALA);

static void g8_fatal(const char *msg)
{
    lcd.clear_fb_black();
    for (int k = 0; k < 3; k++) {
        g8_text_direct(40, 240, "GALAGA '88", 0xFFE0, 5);
        g8_text_direct(40, 320, msg, 0xF800, 3);
        g8_text_direct(40, 380, TR("START torna al menu", "START back to menu"), 0x8C51, 2);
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
// In ordine di PRENOTAZIONE (chi arriva prima si serve):
//     stack di questo task (create)   16.384
//     tabelle YM2151                  ~27.000
//     anello audio + blocco           17.408
//     stack task audio + disegno      12.288   <- prenotati qui, task creati dopo
//     G8Stato                        ~117.000   <- con ripiego in PSRAM
//     lut (8193 x 2)                  16.386
//     G8Vista (fotografia)            ~51.000   <- con ripiego in PSRAM
//     pen + pri di UNA striscia       27.648
//     mcu.bin                          4.096
//     -------------------------------------
//                                    ~289.000
// fb, gamebuf, programmi, grafica e voci in PSRAM (fb lo legge il PPA via DMA).

#define G8_STACK_AUDIO   4096
#define G8_STACK_DISEGNO 8192

// ⛔ l'handle sta dentro `S` (S->th_disegno): come globale erano 4 byte in piu'
// per TUTTI i giochi ([[feedback_pce_lento_globali_soglia_vram]]).
#define g8_th_disegno (S->th_disegno)

#if G8_MISURA
#include "font8x8.h"
// Scrive le tre righe dell'overlay nella banda nera del PANNELLO a sinistra del
// gioco (colonne 0..133), che col pannello girato e' la banda SOTTO il gioco.
// Il testo va scritto nello STESSO verso del gioco: nel fb (verso di MAME) le
// scritte del gioco scorrono lungo +y e «in basso» per chi guarda e' -x, quindi
// pixel (u lungo la riga, v verso il basso) -> colonna XB - v, riga YB + u.
// Si ridisegna solo quando il testo cambia (una volta al secondo).
static void g8_overlay_pannello(void)
{
    uint16_t *p = (uint16_t *)lcd.get_frame_buffer();
    if (!p) return;
    const int SC = 3, Y_IN = 12, Y_FI = LCD_V_RES - 12;
    for (int y = Y_IN; y < Y_FI; y++)                          // pulisce la banda
        memset(p + (size_t)y * LCD_H_RES, 0, (size_t)G8_OX * 2);
    for (int riga = 0; riga < 4; riga++) {
        const int XB = 129 - riga * (8 * SC + 8);
        const char *s = S->ov_txt[riga];
        for (int ci = 0; s[ci] && ci < 23; ci++) {
            char c = s[ci];
            if (c < 0x20 || c > 0x7E) c = 0x20;
            const uint8_t *g = FONT8X8[c - 0x20];
            for (int r = 0; r < 8; r++)
                for (int col = 0; col < 8; col++) {
                    if (!(g[r] & (1 << col))) continue;
                    for (int dv = 0; dv < SC; dv++)
                        for (int du = 0; du < SC; du++) {
                            const int u = (ci * 8 + col) * SC + du, v = r * SC + dv;
                            const int px = XB - v, py = Y_IN + 8 + u;
                            if (px >= 0 && py < Y_FI) p[(size_t)py * LCD_H_RES + px] = 0xFFE0;
                        }
                }
        }
    }
    esp_cache_msync(p + (size_t)Y_IN * LCD_H_RES, (size_t)(Y_FI - Y_IN) * LCD_H_RES * 2,
                    ESP_CACHE_MSYNC_FLAG_DIR_C2M);
}
#endif

// Il task di DISEGNO, sul core 0: aspetta una fotografia, la disegna, scala,
// manda al pannello. Se e' ancora occupato quando l'emulazione ha un quadro
// nuovo, quel quadro non si disegna (si salta, l'emulazione non aspetta).
static void g8_disegno_task(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (!S->fine) {
            const int64_t t0 = esp_timer_get_time();
            g8_render(S->vista);              // ⭐ contiene anche il PPA, striscia per striscia
            const int64_t t1 = esp_timer_get_time();
            const int64_t t2 = t1;
            g8_flush();
            if (ppa_direct) g8_vol_bar_pannello();
            const int64_t t3 = esp_timer_get_time();
            S->m_ren_us[0] += (uint32_t)(t1 - t0);
            S->m_ren_us[1] += (uint32_t)(t2 - t1);
            S->m_ren_us[2] += (uint32_t)(t3 - t2);
            S->m_render_us += (uint32_t)(t3 - t0);
            S->m_render_n++;
#if G8_MISURA
            if (S->ov_nuovo) { S->ov_nuovo = 0; g8_overlay_pannello(); }
#endif
        }
        S->disegno_occupato = 0;
    }
}

static void g8_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };

    lcd.clear_fb_black();
    g8_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                   TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    // ⛔⛔ PRIMA DI TUTTO `S` (le macro fb, fb_sz, audio_ok... sono `S->...`):
    // per ora in PSRAM, cosi' non passa davanti all'audio nella RAM interna.
    S = (G8Stato *)heap_caps_calloc(1, sizeof(G8Stato), MALLOC_CAP_SPIRAM);
    if (!S) g8_fatal(TR("RAM ESAURITA", "RAM FULL"));
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)G8_W * G8_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);
    vol_ultimo = -2;

    bt_input_begin();

    // ⛔⛔⛔ Audio (tabelle YM, anello) e gli STACK dei due task PRIMA di tutto
    // il resto ([[feedback_stack_task_prenotato_per_primo]]). I task si creano
    // DOPO (statici, sugli stack gia' prenotati): leggono `S`, che sotto viene
    // spostata in RAM interna — un task gia' avviato leggerebbe la copia vecchia.
    g8_audio_init();
    if (!S->ym) g8_fatal(TR("YM2151: RAM ESAURITA", "YM2151: RAM FULL"));
    StackType_t  *st_audio   = (StackType_t *)heap_caps_malloc(G8_STACK_AUDIO, G8_CAP_VELOCE);
    StackType_t  *st_disegno = (StackType_t *)heap_caps_malloc(G8_STACK_DISEGNO, G8_CAP_VELOCE);
    StaticTask_t *tcb_audio   = (StaticTask_t *)heap_caps_malloc(sizeof(StaticTask_t), G8_CAP_VELOCE);
    StaticTask_t *tcb_disegno = (StaticTask_t *)heap_caps_malloc(sizeof(StaticTask_t), G8_CAP_VELOCE);
    if (!st_audio || !st_disegno || !tcb_audio || !tcb_disegno) g8_fatal(TR("STACK DEI TASK: RAM ESAURITA", "TASK STACKS: RAM FULL"));

    // la struct va in RAM interna se c'e' posto: ci sono le RAM delle CPU
    {
        G8Stato *in = (G8Stato *)heap_caps_malloc(sizeof(G8Stato), G8_CAP_VELOCE);
        if (in) { memcpy(in, S, sizeof(G8Stato)); G8Stato *vecchia = S; S = in; heap_caps_free(vecchia); }
    }

    S->lut = (uint16_t *)heap_caps_calloc(0x2001, 2, G8_CAP_VELOCE);
    if (!S->lut) S->lut = (uint16_t *)heap_caps_calloc(0x2001, 2, MALLOC_CAP_SPIRAM);
    S->pal_r = (uint8_t *)heap_caps_calloc(3, 0x2000, MALLOC_CAP_SPIRAM);   // tavolozza grezza: fredda
    if (!S->pal_r) g8_fatal(TR("TAVOLOZZA: RAM ESAURITA", "PALETTE: RAM FULL"));
    S->pal_g = S->pal_r + 0x2000;
    S->pal_b = S->pal_r + 0x4000;
    S->vista = (G8Vista *)heap_caps_calloc(1, sizeof(G8Vista), G8_CAP_VELOCE);
    if (!S->vista) S->vista = (G8Vista *)heap_caps_calloc(1, sizeof(G8Vista), MALLOC_CAP_SPIRAM);
    S->pri = (uint8_t *)heap_caps_malloc((size_t)G8_W * G8_STRISCIA, G8_CAP_VELOCE);
    if (!S->pri) S->pri = (uint8_t *)heap_caps_malloc((size_t)G8_W * G8_STRISCIA, MALLOC_CAP_SPIRAM);
    // la striscia la legge il PPA via DMA: allineata alla linea di cache (msync)
    S->pen = (uint16_t *)heap_caps_aligned_alloc(128, (size_t)G8_W * G8_STRISCIA * 2, G8_CAP_VELOCE);
    if (!S->pen) S->pen = (uint16_t *)heap_caps_aligned_alloc(128, (size_t)G8_W * G8_STRISCIA * 2, MALLOC_CAP_SPIRAM);
    // ⭐ niente fb intero: il quadro va al pannello una striscia alla volta
    fb = nullptr;
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    if (!S->lut || !S->vista || !S->pri || !S->pen || !gamebuf)
        g8_fatal(TR("MEMORIA VIDEO ESAURITA", "OUT OF VIDEO MEMORY"));
    memset(gamebuf, 0, gb_sz);
    S->lut[G8_PEN_NERO] = 0x0000;
    // per l'overlay: dove sono finiti i buffer caldi (I = interna, P = PSRAM)
    // per l'overlay: I = interna vera (DMA), L = interna LENTA (dominio LP), P = PSRAM
    {
        const void *pp[4] = { S, S->pen, S->vista, S->lut };
        for (int k = 0; k < 4; k++)
            S->dove[k] = !esp_ptr_internal(pp[k]) ? 'P' : (esp_ptr_dma_capable(pp[k]) ? 'I' : 'L');
    }

    if (!g8_load_all(err, sizeof(err))) g8_fatal(err);

#if G8_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    g8_reset();
    lcd.clear_fb_black();

    // i due task sul core 0, sugli stack prenotati: la create statica non
    // puo' fallire per mancanza di RAM, ma si controlla lo stesso
    TaskHandle_t th_audio = xTaskCreateStaticPinnedToCore(g8_audio_task, "g88_audio", G8_STACK_AUDIO,
                                                          nullptr, 5, st_audio, tcb_audio, 0);
    if (!th_audio) audio_ok = false;
    S->disegno_occupato = 0;
    S->fine = 0;
    g8_th_disegno = xTaskCreateStaticPinnedToCore(g8_disegno_task, "g88_disegno", G8_STACK_DISEGNO,
                                                  nullptr, 4, st_disegno, tcb_disegno, 0);
    if (!g8_th_disegno) g8_fatal(TR("TASK DISEGNO KO", "DRAW TASK KO"));

    uint32_t giri = 0;
    int64_t start_held_since = 0;
    // misure dell'overlay
    int64_t m_t1 = esp_timer_get_time();
    uint32_t m_emu_us = 0, m_quadri = 0, m_disegnati = 0, m_qmin = RING_N;
    bool fase_b = false;
#if G8_PROVA_AB
    const int64_t t_prova0 = esp_timer_get_time();
    int64_t ultimo_disegno_b = 0;
#endif
    for (;;) {
        // ⭐⭐ L'AUDIO E' L'OROLOGIO: si emula finche' l'anello non ha 3 quadri
        // ([[feedback_multi_step_emulation]]); poi, se il disegno e' libero, gli
        // si passa la fotografia dell'ultimo quadro.
        int passi = 0;
        {
            const uint32_t q = g8_ring_pieno();
            if (q < m_qmin) m_qmin = q;
        }
        const int64_t te0 = esp_timer_get_time();
        // ⭐ UN quadro per giro: anche quando l'emulazione e' in ritardo il disegno
        // riceve una fotografia a ogni quadro (con 4 di fila, misurato: D12)
        while (g8_ring_pieno() < RING_OBIETTIVO && passi < 1) { g8_run_frame(); passi++; }
        m_emu_us += (uint32_t)(esp_timer_get_time() - te0);
        m_quadri += passi;
        if (passi && !S->disegno_occupato) m_disegnati++;

#if G8_MISURA
        // una volta al secondo: si preparano le tre righe (il task di disegno le scrive)
        const int64_t ora = esp_timer_get_time();
        if (ora - m_t1 >= 1000000) {
            const uint32_t dt = (uint32_t)(ora - m_t1);
            const uint32_t e10 = m_quadri ? (m_emu_us * 10 / m_quadri) / 1000 : 0;   // decimi di ms
            const uint32_t g10 = (uint32_t)((uint64_t)m_quadri * 10000000ULL / dt);  // decimi di quadro/s
            const uint32_t rn = S->m_render_n, ru = S->m_render_us;
            S->m_render_n = 0; S->m_render_us = 0;
            const uint32_t r10 = rn ? (ru * 10 / rn) / 1000 : 0;
            const uint32_t secco = S->m_secco; S->m_secco = 0;
            // riga 1: + RAM interna libera: J = vera (DMA), I = compresa la LP
            snprintf(S->ov_txt[0], sizeof(S->ov_txt[0]), "E%lu.%lu G%lu.%lu J%lu I%lu %c",
                     (unsigned long)(e10 / 10), (unsigned long)(e10 % 10),
                     (unsigned long)(g10 / 10), (unsigned long)(g10 % 10),
                     (unsigned long)(heap_caps_get_free_size(G8_CAP_VELOCE) / 1024),
                     (unsigned long)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                     fase_b ? 'B' : 'A');
            // riga 2: + dove stanno S / pen / vista / lut (I, L o P)
            snprintf(S->ov_txt[1], sizeof(S->ov_txt[1]), "R%lu D%lu Q%lu V%lu %c%c%c%c",
                     (unsigned long)(r10 / 10), (unsigned long)rn,
                     (unsigned long)m_qmin, (unsigned long)secco,
                     S->dove[0], S->dove[1], S->dove[2], S->dove[3]);
            // riga 3: ms per quadro di GIOCO di main, sub, suono, MCU (decimi)
            const uint32_t mhz = (uint32_t)getCpuFrequencyMhz();
            uint32_t c10[5];
            for (int k = 0; k < 5; k++) {
                c10[k] = m_quadri ? (uint32_t)((uint64_t)S->m_cyc[k] * 10 / mhz / 1000 / m_quadri) : 0;
                S->m_cyc[k] = 0;
            }
            snprintf(S->ov_txt[2], sizeof(S->ov_txt[2]), "M%lu.%lu S%lu.%lu A%lu.%lu U%lu.%lu",
                     (unsigned long)(c10[0] / 10), (unsigned long)(c10[0] % 10),
                     (unsigned long)(c10[1] / 10), (unsigned long)(c10[1] % 10),
                     (unsigned long)(c10[2] / 10), (unsigned long)(c10[2] % 10),
                     (unsigned long)(c10[3] / 10), (unsigned long)(c10[3] % 10));
            // riga 4: audio (Y), il disegno per IMMAGINE diviso in piani di
            // caratteri (T), sprite (K), conversione colori (C), PPA (P) e invio (F)
            const uint32_t l1 = S->m_ren_us[1], l2 = S->m_ren_us[2];
            S->m_ren_us[0] = S->m_ren_us[1] = S->m_ren_us[2] = 0;
            uint32_t r3[3];
            for (int k = 0; k < 3; k++) {
                r3[k] = rn ? (uint32_t)((uint64_t)S->m_cyc[5 + k] / mhz / 1000 / rn) : 0;
                S->m_cyc[5 + k] = 0;
            }
            snprintf(S->ov_txt[3], sizeof(S->ov_txt[3]), "Y%lu.%lu T%lu K%lu C%lu P%lu F%lu",
                     (unsigned long)(c10[4] / 10), (unsigned long)(c10[4] % 10),
                     (unsigned long)r3[0], (unsigned long)r3[1], (unsigned long)r3[2],
                     (unsigned long)(rn ? l1 / rn / 1000 : 0),
                     (unsigned long)(rn ? l2 / rn / 1000 : 0));
            S->ov_nuovo = 1;
            m_t1 = ora; m_emu_us = 0; m_quadri = 0; m_disegnati = 0; m_qmin = RING_N;
        }
#endif

        // ⚠️ PROVA che divide in due le cause della lentezza dell'emulazione
        // (G8_PROVA_AB): ogni 10 s si alterna fra fase A (disegno normale) e
        // fase B (UNA immagine al secondo). Se in B la E crolla, l'emulazione e'
        // rallentata dal disegno sull'altro core (cache L2 condivisa); se resta
        // uguale, sono i core stessi. La fase e' scritta in fondo alla riga 1.
#if G8_PROVA_AB
        const bool disegna_ora = !fase_b || (esp_timer_get_time() - ultimo_disegno_b >= 1000000);
#else
        const bool disegna_ora = true;
#endif
        if (passi && !S->disegno_occupato && disegna_ora) {
            g8_fotografa(S->vista);
            S->disegno_occupato = 1;
            xTaskNotifyGive(g8_th_disegno);
#if G8_PROVA_AB
            ultimo_disegno_b = esp_timer_get_time();
#endif
        }
#if G8_PROVA_AB
        fase_b = (((esp_timer_get_time() - t_prova0) / 10000000) & 1) != 0;
#endif
        if (!passi) vTaskDelay(1);

        if (bt_get_buttons() & B_START) {
            if (!start_held_since) start_held_since = esp_timer_get_time();
            else if (esp_timer_get_time() - start_held_since >= 3000000) break;
        } else start_held_since = 0;

        if ((++giri & 63) == 0) vTaskDelay(1);
    }

    // si ferma il disegno PRIMA di pulire il pannello
    S->fine = 1;
    for (int k = 0; k < 100 && S->disegno_occupato; k++) vTaskDelay(pdMS_TO_TICKS(5));
    lcd.clear_fb_black();
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

void galaga88_start(void)
{
    xTaskCreatePinnedToCore(g8_task, "galaga88", 16384, nullptr, 5, nullptr, 1);
}

// ---------------------------------------------------------------- testo
#include "font8x8.h"
static void g8_text_direct(int x, int y, const char *s, uint16_t fg, int SCALA)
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

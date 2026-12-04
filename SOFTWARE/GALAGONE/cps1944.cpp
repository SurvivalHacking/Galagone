// ============================================================================
// 1944: The Loop Master (CPS-2) sul CABINATONE — video + input, senza audio.
//
// Tutto quello che c'e' qui e' stato prima fatto girare e verificare sul PC con
// `_verify_gfx/cps2_harness/mk_cps2test.py`, che con le stesse ROM produce le
// schermate vere del gioco (collaudi, attract con le palme, logo CAPCOM).
//
// Le fonti, tutte lette da MAME e non dedotte:
//   mappa di memoria      cps2.cpp  cps2_base_map + cps2_map
//   interrupt             cps1.cpp  raster_scanline + irqack_r
//   registri video        cps1.h    indici CPS1_*  (CPS-A)
//   layer                 cps1_v.cpp get_tile0/1/2_info, tilemap0/1/2_scan,
//                                    cps1_build_palette, mapper_cps2_table
//   sprite                cps2.cpp  cps2_render_sprites, cps2_objram_latch
//   EEPROM                cps2.cpp  porta EEPROMOUT + IN2
//
// ⛔ DIFFERENZE VOLUTE rispetto all'harness, tutte motivate:
//  1. la grafica (20 MB) NON sta in PSRAM: si legge dalla **cache su SD**
//     (gfx_cache). Per questo il disegno e' **per TILE** e non per pixel: un
//     tile non sta mai a cavallo di due banchi (64/128/512 dividono 4096),
//     quindi basta UNA lettura di cache per tile — ~2400 per frame.
//  2. la palette si converte in RGB565 una volta per frame in una LUT, invece
//     che a ogni pixel (e' la stessa lezione che ha dato "fps perfetti" al
//     NeoGeo: contare quante volte al frame gira una cosa).
//
// ⛔ COSA MANCA ANCORA, per non dimenticarlo:
//  - **audio**: niente Z80 ne' QSound. Il gioco aspetta che il sonoro risponda
//    0x77 in cima alla RAM condivisa; qui lo scrive una finzione una volta per
//    frame. ⚠️ Va tolta quando arriva il Z80 vero.
//  - **priorita' vere** fra layer e sprite (registri CPS-B 0x28-0x2E e i due
//    passaggi per gruppo di set_transmask): qui l'ordine e' fisso.
// ============================================================================
// ⚡ come m68k_core.c e outrun.cpp: l'IDE compila a -Os, e qui dentro ci sono
//    sia il bus del 68000 (~35.000 chiamate/frame) sia i cicli PER PIXEL del
//    renderer. A -Os `espandi8` non veniva nemmeno inlinata e la memcpy da 8
//    byte diventava una CHIAMATA a libc, ~50.000 volte per frame.
#pragma GCC optimize("O2")

#include <Arduino.h>
#include "lingua.h"   // TR(): scritta di caricamento in italiano / inglese
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_cache.h"
#if __has_include("driver/ppa.h")
  #include "driver/ppa.h"
  #define CPS_HAS_PPA 1
#else
  #define CPS_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "sd_rom.h"
#include "input_bt.h"
#include "font8x8.h"
#include "gfx_cache.h"
#include "eeprom93c46.h"
#include "cps1944.h"
#include "audio_pce.h"
#include "qsound_hle.h"
#include "cpus/z80/Z80.h"      // ⚠️ come ghouls.cpp: percorso completo, e NIENTE
#include "z80_bus.h"           //    extern "C" (Z80.h ha gia' le sue guardie)

extern "C" {
#include "cpus/m68k/m68k.h"
#include "cpus/m68k/m68kops.h"
}
#include "m68k_bus.h"

extern jd9165_lcd lcd;

#define B_LEFT  0x01
#define B_RIGHT 0x02
#define B_UP    0x04
#define B_DOWN  0x08
#define B_FIRE  0x10
#define B_START 0x20
#define B_COIN  0x40
#define B_EXTRA 0x80             // 2o pulsante (tasto B sui pad Xbox, via C6)

// ---- geometria: 384x224 -> 1008x588, scala 42/16 esatta su ENTRAMBI gli assi
// (passo del PPA, pixel quadrati, nessuna deformazione). Sul pannello 1024x600
// restano 8 px di margine per lato in orizzontale e 6 in verticale.
#define CPS_W    384
#define CPS_H    224
#define CPS_GW   1008
#define CPS_GH   588
#define CPS_OX   ((LCD_H_RES - CPS_GW) / 2)
#define CPS_OY   ((LCD_V_RES - CPS_GH) / 2)

// ⭐⭐ IL CLOCK VERO DEL CPS-2 NON E' 16 MHz. cps2.cpp init_cps2nc():
//     m_maincpu->set_clock_scale(0.7375);
//     // HACK: RAM access waitstates etc. aren't emulated - slow the CPU to compensate
// Cioe' MAME lo fa girare a 0,7375 x 16 MHz = **11,8 MHz**. Eseguire i 268.000
// cicli del clock nominale non e' solo il 36% di lavoro IN PIU' per noi: e'
// anche SBAGLIATO, perche' il gioco gira piu' veloce dell'originale.
//   16.000.000 * 0,7375 / 59,63 = 197.900 cicli per frame
#define CPS_RIGHE   262
#define CPS_CIC     (197900 / CPS_RIGHE)
#define CPS_VBL_RIGA 240
#define FRAME_US    16770            // 59,63 Hz

// ⭐ Render a frame alterni: l'emulazione resta a 59,63 Hz (gioco e tempi
// giusti) e si aggiorna lo schermo un frame su due. Dimezza in un colpo le tre
// voci piu' care del lato video: disegno, scala col PPA e blit.
// MISURATO sul PC (mk_cps2test.py / mk_fwcmp.py): CPU 223 us, render 383 us
// dopo l'ottimizzazione (era 7.383). Sul PC il render non domina piu', quindi
// il costo che resta sul device sta nella latenza della PSRAM e nella catena
// PPA/blit — ed e' esattamente quello che questa riga dimezza.
// E' la stessa leva che ha risolto Bubble Bobble.
#define CPS_VIDEO_HALF_RATE 1

// ---- memoria ---------------------------------------------------------------
#define PROM_SZ   0x180000           // p.bin / pdec.bin, 1,5 MB ciascuno
#define RAM_SZ    0x010000
#define GFXRAM_SZ 0x030000
#define OBJ_SZ    0x002000
#define QRAM_SZ   0x002000
#define XRAM_SZ   0x004000
#define M68K_JUMP_SIZE (0x10000 * sizeof(void *))
#define M68K_CYC_SIZE  (5 * 0x10000)

#define GFX_BANK  4096
#define GFX_CACHE (14 * 1024 * 1024)
#define Z80ROM_SZ 0x50000        // QSOUND_SIZE: 32 KB fissi + 6 banchi da 16 KB
#define QSROM_SZ  0x800000       // 8 MB di campioni QSound

static uint8_t  *prom = nullptr, *pdec = nullptr;
static uint8_t  *ram = nullptr, *gfxram = nullptr, *qram = nullptr, *xram = nullptr;
static uint8_t  *objram[2] = { nullptr, nullptr };
static uint8_t  *obj_latch = nullptr;        // l'istantanea del vblank
static void     *m68k_jump = nullptr, *m68k_cyc = nullptr;
static GfxCache  gfx;
static Eeprom93C46 eeprom;

static uint16_t cps_a[0x20], cps_b[0x20], out_reg[6];
static int      obj_bank = 0;
static uint16_t in0 = 0xFFFF, in1 = 0xFFFF, in2 = 0xFFFF;

static uint16_t *fb = nullptr;               // 384x224 RGB565
static uint16_t *gamebuf = nullptr;
static size_t    fb_sz = 0, gb_sz = 0;
#if CPS_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
#endif
static bool ppa_ok = false, ppa_direct = false, sw_scaled = false;
static void *panel_fb = nullptr;

static uint16_t *pal_lut = nullptr;          // 0xC00 voci RGB565

// ⭐⭐ LA PRIORITY BITMAP (screen.priority() di MAME), un byte per pixel.
// I tre tilemap ci fanno l'OR del loro bit (1, 2, 4) dove disegnano un pixel
// opaco; ogni sprite la consulta con la propria maschera e poi ci scrive 31.
// Senza di lei NON esiste nessuna priorita': ne' fra sprite e layer, ne' fra
// sprite e sprite — ed e' il motivo per cui al boss mancava grafica e l'aereo
// spariva sotto di lui.
static uint8_t  *pri_bm = nullptr;
static uint16_t  pri_ctrl = 0;               // CPS2_OBJ_PRI, latchato al vblank

// ============================================================ sonoro (QSound)
// Schema di ghouls.cpp: il Z80 sonoro gira DENTRO il task audio, sul core 0, e
// il metronomo e' `audio_pce_write()` che blocca. Qui e' legittimo perche' il
// bus del Z80 e' suo (l'unico contatto col 68000 e' la RAM condivisa).
static uint8_t  *z80rom = nullptr;            // m.bin, 0x50000
static uint8_t  *z80ram = nullptr;            // RAM privata 0xF000-0xFFFF
static uint8_t  *qsrom  = nullptr;            // q.bin, 8 MB di campioni
static int       z80_bank = 0;
static Z80       sndcpu;
static struct qsound_chip *qs = nullptr;
// ⚠️ scritte dal bus del 68000 (core 1) e lette dal task audio (core 0)
static volatile int z80_in_reset = 1;         // all'accensione il sonoro e' in reset
static volatile int z80_reset_req = 0;
static int16_t  *aud_out = nullptr;
#define AUD_CHUNK 64                          // 2 ms a 32 kHz, come ghouls.cpp
#define SND_Z80_HZ 8000000                    // cps2.cpp: Z80(config, m_audiocpu, 8_MHz_XTAL)
// 8 MHz / 32000 Hz = 250 cicli tondi per campione: nessun accumulatore 16.16
#define Z80_CYC_PER_SAMPLE (SND_Z80_HZ / PCE_SAMPLERATE)
// IRQ periodico a 250 Hz (cps2.cpp: attotime::from_hz(8_MHz_XTAL / 32000))
#define SND_IRQ_OGNI (PCE_SAMPLERATE / 250)   // = 128 campioni

// ============================================================ bus del 68000
static inline uint16_t rd16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }
static inline void     wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }

static unsigned int d_r16(unsigned int a)
{
    const unsigned pg = (a >> 16) & 0xFF;
    if (pg <= 0x3F) return (a < PROM_SZ) ? rd16(prom + a) : 0;
    if (a >= 0xFF0000)                  return rd16(ram + (a & 0xFFFF));
    if (a >= 0x900000 && a <= 0x92FFFF) return rd16(gfxram + (a - 0x900000));
    // ⭐ objram a DOPPIO BUFFER: l'indirizzo sceglie il banco RELATIVO
    // (cps2.cpp: m_objram[m_objram_bank ^ Xor], Xor=0 per 0x700000, 1 per 0x708000)
    if (a >= 0x708000 && a <= 0x70FFFF) return rd16(objram[(obj_bank ^ 1) & 1] + ((a - 0x708000) & 0x1FFF));
    if (a >= 0x700000 && a <= 0x701FFF) return rd16(objram[obj_bank & 1] + (a - 0x700000));
    // ⭐⭐ La RAM condivisa col sonoro e' larga OTTO bit: un byte ogni WORD del
    // 68000 (cps1.h qsound_sharedram_r: `return ram[offset] | 0xff00`).
    //   0x618000+2i  <->  shared[i]  <->  Z80 0xC000+i
    // Quindi 0x619FFF — dove il gioco aspetta 0x77 — e' shared[0xFFF], cioe' il
    // Z80 0xCFFF, e a scriverlo e' il PROGRAMMA Z80 (LD A,$77 / LD ($CFFF),A
    // nelle sue prime istruzioni).
    if (a >= 0x618000 && a <= 0x619FFF) return 0xFF00 | qram[(a - 0x618000) >> 1];
    if (a >= 0x660000 && a <= 0x663FFF) return rd16(xram + (a - 0x660000));
    if (a >= 0x400000 && a <= 0x40000B) return out_reg[(a - 0x400000) >> 1];
    if ((a & 0xFFFFC0) == 0x804140 || (a & 0xFFFFC0) == 0x800140) return cps_b[(a >> 1) & 0x1F];
    if (a == 0x804000) return in0;
    if (a == 0x804010) return in1;
    if (a == 0x804020) return (uint16_t)((in2 & 0xFFFE) | ee93c46_do(&eeprom));
    if (a == 0x804030) return 0xE021;     // volume al massimo, niente addon/rete
    if (a >= 0x8040B0 && a <= 0x8040B2) return 0xFFFF;
    return 0xFFFF;
}
static unsigned int d_r8(unsigned int a)
{
    const unsigned int w = d_r16(a & ~1u);
    return (a & 1) ? (w & 0xFF) : (w >> 8);
}
static unsigned int d_r32(unsigned int a) { return (d_r16(a) << 16) | d_r16(a + 2); }

// ⭐ spazio OPCODE: le ISTRUZIONI arrivano dalla ROM DECIFRATA, i dati da quella
// cifrata. E' il cuore del CPS-2 (m68kconf.h: M68K_SEPARATE_READS acceso).
static unsigned int o_r16(unsigned int a)
{
    if (((a >> 16) & 0xFF) <= 0x3F) return (a < PROM_SZ) ? rd16(pdec + a) : 0;
    return d_r16(a);
}
static unsigned int o_r8 (unsigned int a) { const unsigned w = o_r16(a & ~1u);
                                            return (a & 1) ? (w & 0xFF) : (w >> 8); }
static unsigned int o_r32(unsigned int a) { return (o_r16(a) << 16) | o_r16(a + 2); }

static void d_w16(unsigned int a, unsigned int v)
{
    const uint16_t d = (uint16_t)v;
    if (a >= 0xFF0000)                  { wr16(ram + (a & 0xFFFF), d); return; }
    if (a >= 0x900000 && a <= 0x92FFFF) { wr16(gfxram + (a - 0x900000), d); return; }
    if (a >= 0x708000 && a <= 0x70FFFF) { wr16(objram[(obj_bank ^ 1) & 1] + ((a - 0x708000) & 0x1FFF), d); return; }
    if (a >= 0x700000 && a <= 0x701FFF) { wr16(objram[obj_bank & 1] + (a - 0x700000), d); return; }
    if (a >= 0x618000 && a <= 0x619FFF) { qram[(a - 0x618000) >> 1] = (uint8_t)d; return; }
    if (a >= 0x660000 && a <= 0x663FFF) { wr16(xram + (a - 0x660000), d); return; }
    if (a >= 0x400000 && a <= 0x40000B) { out_reg[(a - 0x400000) >> 1] = d; return; }
    if ((a & 0xFFFFC0) == 0x804100 || (a & 0xFFFFC0) == 0x800100) { cps_a[(a >> 1) & 0x1F] = d; return; }
    if ((a & 0xFFFFC0) == 0x804140 || (a & 0xFFFFC0) == 0x800140) { cps_b[(a >> 1) & 0x1F] = d; return; }
    if (a == 0x804040) {   // EEPROMOUT: 12 = DI, 13 = CLK, 14 = CS (attivi alti)
        ee93c46_write_lines(&eeprom, (d >> 14) & 1, (d >> 13) & 1, (d >> 12) & 1);
        // ⭐⭐⭐ LO STESSO REGISTRO porta il RESET DEL Z80 SONORO, nel byte basso:
        // cps2.cpp cps2_eeprom_port_w -> "bit 3 - Allows access to Z80 address
        // space (Z80 reset)", `BIT(data,3) ? CLEAR_LINE : ASSERT_LINE`.
        // ⛔ Senza, il sonoro non parte MAI: il Z80 scrive la firma 0x77 in
        // 0xCFFF nelle sue prime istruzioni, ma poi il 68000 COLLAUDA la RAM
        // condivisa e la cancella. Sul ferro il Z80 e' tenuto in reset durante
        // il collaudo e riparte DOPO: solo allora la firma resta.
        { const int fuori = (d >> 3) & 1;
          if (fuori && z80_in_reset) z80_reset_req = 1;   // lo esegue il task audio
          z80_in_reset = !fuori; }
        return;
    }
    if (a == 0x8040E0) { obj_bank = d & 1; return; }
}
static void d_w8(unsigned int a, unsigned int v)
{
    const unsigned int w = d_r16(a & ~1u);
    d_w16(a & ~1u, (a & 1) ? ((w & 0xFF00) | (v & 0xFF)) : ((w & 0x00FF) | ((v & 0xFF) << 8)));
}
static void d_w32(unsigned int a, unsigned int v) { d_w16(a, v >> 16); d_w16(a + 2, v); }

// ============================================================ bus del Z80
// cps1.cpp `qsound_sub_map` (usata anche dal CPS-2):
//   0000-7FFF ROM fissa · 8000-BFFF banco da 16 KB (registro 0xD003, 4 bit)
//   C000-CFFF RAM CONDIVISA col 68000 · D000-D002 QSound · D007 stato QSound
//   F000-FFFF RAM privata (sul CPS-2 NON e' vista dal 68000)
static uint8_t snd_rd(uint16_t a)
{
    if (a < 0x8000) return z80rom[a];
    if (a < 0xC000) return z80rom[0x10000 + z80_bank * 0x4000 + (a - 0x8000)];
    if (a < 0xD000) return qram[a - 0xC000];
    if (a == 0xD007) return qs_hle_ready(qs);
    if (a >= 0xF000) return z80ram[a - 0xF000];
    return 0;
}
static uint16_t qs_latch = 0;
static void snd_wr(uint16_t a, uint8_t v)
{
    if (a >= 0xC000 && a < 0xD000) { qram[a - 0xC000] = v; return; }
    if (a == 0xD000) { qs_latch = (uint16_t)((qs_latch & 0x00FF) | (v << 8)); return; }
    if (a == 0xD001) { qs_latch = (uint16_t)((qs_latch & 0xFF00) | v);        return; }
    if (a == 0xD002) { qs_hle_write(qs, v, qs_latch);                         return; }
    if (a == 0xD003) { z80_bank = v & 0x0F;                                   return; }
    if (a >= 0xF000) { z80ram[a - 0xF000] = v;                                return; }
}
static uint8_t snd_in(uint16_t p)             { (void)p; return 0xFF; }
static void    snd_out(uint16_t p, uint8_t v) { (void)p; (void)v; }
static const Z80Bus SND_BUS = { snd_rd, snd_wr, snd_in, snd_out, snd_rd };

// l'ACK azzera la linea e da' l'autovettore (cps1.cpp irqack_r azzera IPL1+IPL2)
static int iack(int level) { (void)level; m68k_set_irq(0); return M68K_INT_ACK_AUTOVECTOR; }

static const M68kBus CPS_BUS = { d_r8, d_r16, d_r32, d_w8, d_w16, d_w32, iack,
                                 o_r8, o_r16, o_r32 };

// ⭐ Espandere gli 8 pixel a mano costa 8 iterazioni x 4 estrazioni di bit = 32
// operazioni per gruppo, e i gruppi sono ~59.000 per frame. Con una tabella che
// "apre" un byte in 8 byte (uno per bit) bastano **4 letture e 3 or**:
//   tab[b] = byte i-esimo <- bit (7-i) di b
// e poi si sovrappongono i quattro piani spostati di 0,1,2,3.
// Il risultato e' identico bit per bit: e' la stessa formula, scritta una volta
// sola per byte invece che otto volte per bit.
// ⛔⭐ ALLOCATA A RUNTIME, non statica. Erano 2.048 byte di RAM INTERNA occupati
// anche mentre gira un ALTRO dei 9 emulatori del binario: e' la regola pagata
// tre volte su questo progetto (197 KB di Black Tiger, poi 10 KB di Gyruss, poi
// i 20 KB del YM2610) — in un binario multi-emulatore i buffer di un gioco si
// allocano QUANDO PARTE QUEL GIOCO. Vedi fm_c_lfo_pm_table_128kb_ram.
static uint64_t *espandi_tab = nullptr;
static bool     espandi_pronta = false;
static void espandi_init(void)
{
    if (!espandi_tab) {
        espandi_tab = (uint64_t *)heap_caps_calloc(256, sizeof(uint64_t), MALLOC_CAP_INTERNAL);
        if (!espandi_tab)
            espandi_tab = (uint64_t *)heap_caps_calloc(256, sizeof(uint64_t), MALLOC_CAP_SPIRAM);
        if (!espandi_tab) return;
    }
    for (int b = 0; b < 256; b++) {
        uint64_t v = 0;
        for (int i = 0; i < 8; i++) v |= (uint64_t)((b >> (7 - i)) & 1) << (8 * i);
        espandi_tab[b] = v;
    }
    espandi_pronta = true;
}
static inline void espandi8(uint32_t w, uint8_t *pen)
{
    const uint64_t v = espandi_tab[w & 0xFF]
                     | (espandi_tab[(w >> 8) & 0xFF]  << 1)
                     | (espandi_tab[(w >> 16) & 0xFF] << 2)
                     | (espandi_tab[(w >> 24) & 0xFF] << 3);
    memcpy(pen, &v, 8);
}
// riga tutta trasparente: pen 15 su tutti e 8 i pixel = tutti i piani a 1
#define RIGA_VUOTA(w) ((w) == 0xFFFFFFFFu)

// ============================================================ palette
// cps1_build_palette: 6 pagine da 0x200, saltate se il bit corrispondente di
// palette_control (CPS-B 0x30) e' 0. Si converte in RGB565 UNA VOLTA per frame,
// non a ogni pixel.
static inline unsigned base_gfxram(int reg, int boundary)
{
    int base = cps_a[reg] * 256;
    base &= ~(boundary - 1);
    return (unsigned)((base & 0x3FFFF) / 2);      // indice in WORD
}
static inline uint16_t gword(unsigned widx) { return rd16(gfxram + widx * 2); }

// ⚠️ la formula del colore fa TRE divisioni per voce, per 3072 voci = 9216
// divisioni per frame. I fattori possibili pero' sono solo 16 nibble x 16
// valori di luminosita': si precalcolano una volta in 256 byte.
// ⚠️ puntatore a RIGA da 16, non `uint8_t *`: cosi' `conv_tab[bi][n]` continua
// a funzionare senza toccare i punti d'uso (trappola nota del progetto).
static uint8_t (*conv_tab)[16] = nullptr;   // [bright_idx][nibble] -> 0..255
static bool    conv_pronta = false;

static void costruisci_palette(void)
{
    if (!espandi_pronta) espandi_init();
    if (!conv_tab) {
        conv_tab = (uint8_t (*)[16])heap_caps_calloc(16, 16, MALLOC_CAP_INTERNAL);
        if (!conv_tab) conv_tab = (uint8_t (*)[16])heap_caps_calloc(16, 16, MALLOC_CAP_SPIRAM);
        if (!conv_tab) return;
    }
    if (!conv_pronta) {
        for (int bi = 0; bi < 16; bi++) {
            const int bright = 0x0F + (bi << 1);
            for (int n = 0; n < 16; n++)
                conv_tab[bi][n] = (uint8_t)(n * 0x11 * bright / 0x2D);
        }
        conv_pronta = true;
    }
    const unsigned base = base_gfxram(5, 0x400);      // CPS1_PALETTE_BASE
    const uint16_t ctrl = cps_b[0x30 / 2];            // palette_control
    unsigned src = base;
    for (int page = 0; page < 6; page++) {
        if ((ctrl >> page) & 1) {
            for (int off = 0; off < 0x200; off++) {
                const uint16_t p = gword(src++);
                const uint8_t *ct = conv_tab[(p >> 12) & 0x0F];
                const int r = ct[(p >> 8) & 0x0F];
                const int g = ct[(p >> 4) & 0x0F];
                const int b = ct[(p >> 0) & 0x0F];
                pal_lut[0x200 * page + off] =
                    (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
            }
        } else if (src != base) src += 0x200;
    }
}

// ============================================================ grafica da SD
// ⭐ UNA lettura di cache per TILE: 64/128/512 dividono il banco da 4096, quindi
// un tile non sta MAI a cavallo di due banchi. `unit` e' in unita' da 8 righe
// (64 byte), che e' il denominatore comune dei tre formati.
static inline const uint8_t *tile_ptr(unsigned unit)
{
    const uint32_t off = unit * 64;
    const uint8_t *b = gfx_cache_bank(&gfx, off);
    return b + (off & (GFX_BANK - 1));
}


// ⭐⭐ IL PUNTO CALDO. I quattro byte dei piani sono gli STESSI per 8 pixel
// consecutivi, sono contigui e allineati a 4: si leggono UNA VOLTA PER RIGA
// come word da 32 bit invece che 4 byte per PIXEL.
// Conti per frame, con ~472.000 pixel disegnati:
//   prima  ~1.900.000 letture dalla PSRAM (4 per pixel)
//   dopo      ~59.000 (1 per gruppo di 8 pixel)  -> 32 volte meno
// E' la stessa regola che ha risolto NeoGeo e Bubble Bobble: contare quante
// volte al frame gira una cosa, e togliere il lavoro dal path caldo.
// ⚠️ Su little-endian la word vale b0 | b1<<8 | b2<<16 | b3<<24, cioe'
// esattamente i quattro piani: il valore e' identico bit per bit alla lettura
// byte per byte.

// ============================================================ layer
// ⚠️ Il pen TRASPARENTE del CPS e' il **15**, non lo 0 (cps1_v.cpp
// set_transmask(i, mask, 0x8000)). Trattando lo 0 come trasparente il fondo
// esce grigio pieno.
// `primask` = il bit che questo layer lascia nella priority bitmap (1, 2 o 4),
// com'e' in cps1_render_layer(..., layer, primask). Con primask 0 la bitmap non
// si tocca: e' il caso pri_ctrl==0, dove nessuno sprite consulta i bit dei
// layer (tutte le primasks[1..7] valgono 0) — non scriverla e' EQUIVALENTE, e
// risparmia ~400.000 accessi per frame.
static void disegna_layer(int layer, unsigned primask)
{
    static const int LATO[3]    = { 8, 16, 32 };
    static const int SHIFT[3]   = { 0, 1, 3 };
    static const int COLBASE[3] = { 0x20, 0x40, 0x60 };
    static const int REGBASE[3] = { 1, 2, 3 };
    static const int REGX[3]    = { 6, 8, 10 };
    static const int REGY[3]    = { 7, 9, 11 };

    const int lato = LATO[layer];
    const unsigned mapbase = base_gfxram(REGBASE[layer], 0x4000);
    // ⭐ L'area VISIBILE del CPS parte da (HBEND, VBEND) = (64, 16), non da
    // (0,0): HTOTAL 512 con visibile 64..448, VTOTAL 262 con visibile 16..240
    // (cps1.h). Il pixel in alto a sinistra del nostro buffer e' quindi lo
    // schermo (64,16). Senza questa somma l'immagine esce SPOSTATA.
    // ⭐ Conferma dai dati: il gioco scrive scroll 0xFFC0/0xFFF0, cioe' -64 e
    // -16 — proprio l'opposto del bordo. Sommandolo vengono zero.
    const int sx0 = (int)cps_a[REGX[layer]] + 64;
    const int sy0 = (int)cps_a[REGY[layer]] + 16;
    const int mapw = lato * 64;

    // si scorre per TILE, non per pixel: e' cio' che rende sostenibile la cache
    const int y_ini = ((sy0 % mapw) + mapw) % mapw;
    const int x_ini = ((sx0 % mapw) + mapw) % mapw;

    for (int sy = -(y_ini % lato); sy < CPS_H; sy += lato) {
        const int my  = (((y_ini + sy) % mapw) + mapw) % mapw;
        const int row = my / lato;
        for (int sx = -(x_ini % lato); sx < CPS_W; sx += lato) {
            const int mx  = (((x_ini + sx) % mapw) + mapw) % mapw;
            const int col = mx / lato;

            unsigned off;
            if (layer == 0)      off = (row & 0x1F) + ((col & 0x3F) << 5) + ((row & 0x20) << 6);
            else if (layer == 1) off = (row & 0x0F) + ((col & 0x3F) << 4) + ((row & 0x30) << 6);
            else                 off = (row & 0x07) + ((col & 0x3F) << 3) + ((row & 0x38) << 6);

            unsigned code = gword(mapbase + 2 * off);
            const uint16_t attr = gword(mapbase + 2 * off + 1);
            if (layer == 2) code &= 0x3FFF;
            const uint16_t *prow = pal_lut + (((attr & 0x1F) + COLBASE[layer]) * 16);
            const int flipx = (attr & 0x20) ? 1 : 0, flipy = (attr & 0x40) ? 1 : 0;

            // mapper_cps2: i layer stanno nel banco 1 della grafica
            const unsigned unit = 0x20000 + ((code << SHIFT[layer]) & 0x1FFFF);
            const uint8_t *t = tile_ptr(unit);
            const int set = (layer == 0) ? ((off >> 5) & 1) : 0;   // meta' 8x8

            // estremi visibili del tile, calcolati UNA volta invece che per pixel
            const int tx0 = (sx < 0) ? -sx : 0;
            const int tx1 = (sx + lato > CPS_W) ? (CPS_W - sx) : lato;
            if (tx0 >= tx1) continue;

            for (int ty = 0; ty < lato; ty++) {
                const int py = sy + ty;
                if (py < 0 || py >= CPS_H) continue;
                const int fy = flipy ? (lato - 1 - ty) : ty;

                // i pen della riga: una word da 32 bit ogni 8 pixel
                uint8_t pen[32];
                int vuota = 1;
                for (int g = 0; g < lato / 8; g++) {
                    // dove sta il gruppo g di 8 pixel dentro la grafica
                    int riga, mezza;
                    if (layer == 0)      { riga = fy;              mezza = set; }
                    else if (layer == 1) { riga = fy;              mezza = g; }
                    else                 { riga = fy * 2 + (g >> 1); mezza = g & 1; }
                    const uint32_t w = *(const uint32_t *)(t + riga * 8 + mezza * 4);
                    if (RIGA_VUOTA(w)) { memset(pen + g * 8, 15, 8); continue; }
                    vuota = 0;
                    espandi8(w, pen + g * 8);
                }
                if (vuota) continue;              // niente da disegnare su questa riga

                uint16_t *drow = fb + (size_t)py * CPS_W + sx;
                // flipx e' deciso una volta per TILE: tenerlo nel ciclo dei
                // pixel voleva dire un ternario ogni pixel
                if (!primask) {
                    if (!flipx) {
                        for (int tx = tx0; tx < tx1; tx++) {
                            const int p = pen[tx];
                            if (p != 15) drow[tx] = prow[p];   // ⭐ trasparente = 15
                        }
                    } else {
                        for (int tx = tx0; tx < tx1; tx++) {
                            const int p = pen[lato - 1 - tx];
                            if (p != 15) drow[tx] = prow[p];
                        }
                    }
                } else {
                    // tilemap.cpp scanline_draw_masked_ind16:
                    // pri[i] = (pri[i] & (pcode>>8)) | pcode, con maschera 0xff
                    // di default -> e' un OR del bit del layer.
                    uint8_t *prip = pri_bm + (size_t)py * CPS_W + sx;
                    const uint8_t pm = (uint8_t)primask;
                    if (!flipx) {
                        for (int tx = tx0; tx < tx1; tx++) {
                            const int p = pen[tx];
                            if (p != 15) { drow[tx] = prow[p]; prip[tx] |= pm; }
                        }
                    } else {
                        for (int tx = tx0; tx < tx1; tx++) {
                            const int p = pen[lato - 1 - tx];
                            if (p != 15) { drow[tx] = prow[p]; prip[tx] |= pm; }
                        }
                    }
                }
            }
        }
    }
}

// ============================================================ sprite
// cps2_render_sprites. Record da 4 word. ⚠️ La lista e' l'ISTANTANEA del vblank.
// ⛔⭐⭐ NON e' vero che "si disegna dall'ultimo al primo cosi' il primo finisce
// sopra": drawgfx.cpp prio_transpen fa `pmask |= 1 << 31` e la macro
// PIXEL_OP_REBASE_TRANSPEN_PRIORITY scrive **31** nella priority bitmap su ogni
// pixel opaco, anche quando il pixel viene scartato. Uno sprite disegnato DOPO
// trova quel 31 e non passa: fra due sprite sovrapposti vince quello disegnato
// PRIMA, cioe' l'ULTIMO della lista. Sovrascrivere e basta (quel che facevamo)
// da' l'ordine INVERSO — ed e' esattamente il "l'aereo passa sotto il boss".
// ⭐⭐⭐ Quali PRIORITA' compaiono davvero nella lista sprite di QUESTO frame.
// Serve a non far scrivere ai layer bit della priority bitmap che nessuno
// leggera' mai: e' l'ottimizzazione piu' grossa del renderer (vedi render()).
static uint8_t sprite_pri_usate(void)
{
    const uint8_t *ob = obj_latch;
    int last = OBJ_SZ / 2 - 4;
    for (int off = 0; off < OBJ_SZ / 2; off += 4)
        if (rd16(ob + (off + 1) * 2) >= 0x8000 || rd16(ob + (off + 3) * 2) >= 0xFF00) {
            last = off - 4; break;
        }
    uint8_t m = 0;
    for (int i = last; i >= 0; i -= 4) m |= (uint8_t)(1u << ((rd16(ob + i * 2) >> 13) & 7));
    return m;
}

static void disegna_sprite(const uint32_t *primasks)
{
    const uint8_t *ob = obj_latch;
    const int xoffs = 64 - (int)out_reg[4];      // CPS2_OBJ_XOFFS
    const int yoffs = 16 - (int)out_reg[5];      // CPS2_OBJ_YOFFS
    const unsigned n_tile = 0x1400000u / 128u;

    int last = OBJ_SZ / 2 - 4;
    for (int off = 0; off < OBJ_SZ / 2; off += 4)
        if (rd16(ob + (off + 1) * 2) >= 0x8000 || rd16(ob + (off + 3) * 2) >= 0xFF00) {
            last = off - 4; break;
        }

    for (int i = last; i >= 0; i -= 4) {
        int x = rd16(ob + (i + 0) * 2);
        int y = rd16(ob + (i + 1) * 2);
        // cps2.cpp: `const int priority = (x >> 13) & 0x07;` — si legge PRIMA
        // che x venga corretto dall'offset, e sceglie una delle 8 maschere.
        const uint32_t pmask = primasks[(x >> 13) & 0x07] | (1u << 31);
        const unsigned code0 = (unsigned)rd16(ob + (i + 2) * 2) + (unsigned)((y & 0x6000) << 3);
        const uint16_t colore = rd16(ob + (i + 3) * 2);
        const uint16_t *prow = pal_lut + ((colore & 0x1F) * 16);
        const int flipx = (colore >> 5) & 1, flipy = (colore >> 6) & 1;
        if ((colore >> 7) & 1) { x += (int)out_reg[4]; y += (int)out_reg[5]; }
        const int nx = ((colore & 0x0F00) >> 8) + 1;
        const int ny = ((colore & 0xF000) >> 12) + 1;

        for (int nys = 0; nys < ny; nys++) {
            // ⚠️ NIENTE conversione con segno: MAME maschera & 0x3FF e basta,
            // e il ritaglio lo fa la finestra di disegno. Convertire in negativo
            // faceva comparire sprite che sull'originale sono fuori schermo
            // (377 pixel diversi, trovati da mk_fwcmp.py).
            // ⭐ gli sprite hanno coordinate di SCHERMO: il nostro buffer parte
            // da (64,16), quindi si sottrae il bordo (vedi disegna_layer).
            const int sy = ((y + nys * 16 + yoffs) & 0x3FF) - 16;
            if (sy >= CPS_H) continue;
            for (int nxs = 0; nxs < nx; nxs++) {
                const int sx = ((x + nxs * 16 + xoffs) & 0x3FF) - 64;
                if (sx >= CPS_W) continue;
                const int ix = flipx ? (nx - 1 - nxs) : nxs;
                const int iy = flipy ? (ny - 1 - nys) : nys;
                // ⛔⭐⭐ Il codice del tile NON e' semplicemente `code + ix`.
                // Nel caso SENZA FLIP, MAME fa riciclare l'indice orizzontale
                // dentro i 4 bit BASSI invece di riportarlo sui bit alti
                // (cps2.cpp, commentato "pgear fix"):
                //     (code & ~0xf) + ((code + nxs) & 0xf) + 0x10 * nys
                // Su uno sprite LARGO — cioe' un boss — se `code & 0xF` non e'
                // zero, i tile oltre il riporto finiscono su grafica del tutto
                // diversa: e' il motivo per cui al primo boss mancavano pezzi.
                // ⚠️ Gli altri tre rami (con flip) usano la somma semplice: e'
                // asimmetrico, ma e' cosi' nel driver e si copia com'e'.
                const unsigned code = (!flipx && !flipy)
                        ? (((code0 & ~0xFu) + ((code0 + nxs) & 0xF) + 0x10 * nys) % n_tile)
                        : ((code0 + ix + 0x10 * iy) % n_tile);
                const uint8_t *t = tile_ptr(code * 2);      // 16 righe = 2 unita'
                const int tx0 = (sx < 0) ? -sx : 0;
                const int tx1 = (sx + 16 > CPS_W) ? (CPS_W - sx) : 16;
                if (tx0 >= tx1) continue;
                for (int ty = 0; ty < 16; ty++) {
                    const int py = sy + ty;
                    if (py < 0 || py >= CPS_H) continue;
                    const int fy = flipy ? (15 - ty) : ty;
                    const uint32_t w0 = *(const uint32_t *)(t + fy * 8);
                    const uint32_t w1 = *(const uint32_t *)(t + fy * 8 + 4);
                    if (RIGA_VUOTA(w0) && RIGA_VUOTA(w1)) continue;
                    uint8_t pen[16];
                    if (RIGA_VUOTA(w0)) memset(pen, 15, 8); else espandi8(w0, pen);
                    if (RIGA_VUOTA(w1)) memset(pen + 8, 15, 8); else espandi8(w1, pen + 8);
                    uint16_t *drow = fb + (size_t)py * CPS_W + sx;
                    uint8_t  *prip = pri_bm + (size_t)py * CPS_W + sx;
                    // PIXEL_OP_REBASE_TRANSPEN_PRIORITY, trascritta:
                    //   if (srcdata != trans_pen) {
                    //       if (((1 << (PRIORITY & 0x1f)) & pmask) == 0) DEST = ...;
                    //       PRIORITY = 31;
                    //   }
                    if (!flipx) {
                        for (int tx = tx0; tx < tx1; tx++) {
                            const int p = pen[tx];
                            if (p == 15) continue;
                            if (((1u << (prip[tx] & 0x1F)) & pmask) == 0) drow[tx] = prow[p];
                            prip[tx] = 31;
                        }
                    } else {
                        for (int tx = tx0; tx < tx1; tx++) {
                            const int p = pen[15 - tx];
                            if (p == 15) continue;
                            if (((1u << (prip[tx] & 0x1F)) & pmask) == 0) drow[tx] = prow[p];
                            prip[tx] = 31;
                        }
                    }
                }
            }
        }
    }
}


// ============================================================ misura
// ⭐ UNO strumento permanente, messo UNA volta. La regola del progetto e' che
// il ciclo "misura -> flash -> misura -> flash" e' vietato: si legge la
// ripartizione, si applicano TUTTI gli interventi insieme, e si flasha una
// volta. Si accende tenendo COIN premuto all'avvio del gioco.
// Mostra: fps, e i microsecondi spesi in CPU / RENDER / SCALA+BLIT, piu' i
// miss della cache GFX (che leggono dalla SD e costano molto piu' di un hit).
#define CPS_MISURA 0   // ⛔ misura sul PC (harness), non sul device
#if CPS_MISURA
static bool     mostra_fps = false;
static uint32_t t_cpu = 0, t_ren = 0, t_sca = 0, fps_x10 = 0;
static uint32_t miss_frame = 0;

static void fb_char(int x, int y, char c, uint16_t col)
{
    if (c < 0x20 || c > 0x7E) c = 0x20;
    const uint8_t *g = FONT8X8[c - 0x20];
    for (int r = 0; r < 8; r++) {
        const int py = y + r;
        if (py < 0 || py >= CPS_H) continue;
        uint16_t *row = fb + (size_t)py * CPS_W;
        for (int b = 0; b < 8; b++) {
            const int px = x + b;
            if (px < 0 || px >= CPS_W) continue;
            row[px] = (g[r] & (1 << b)) ? col : 0x0000;
        }
    }
}
static void fb_text(int x, int y, const char *s, uint16_t col)
{
    for (int i = 0; s[i]; i++) fb_char(x + i * 8, y, s[i], col);
}

static void disegna_misura(void)
{
    if (!mostra_fps) return;
    char r1[40], r2[40];
    snprintf(r1, sizeof(r1), "%lu.%lu FPS  MISS %lu",
             (unsigned long)(fps_x10 / 10), (unsigned long)(fps_x10 % 10),
             (unsigned long)miss_frame);
    snprintf(r2, sizeof(r2), "CPU%5lu REN%5lu SCA%5lu",
             (unsigned long)t_cpu, (unsigned long)t_ren, (unsigned long)t_sca);
    fb_text(2, CPS_H - 18, r1, 0xFFE0);
    fb_text(2, CPS_H - 9,  r2, 0x07FF);
}
#endif

// ============================================================ barra volume
// ⭐ Dentro `fb`, alla risoluzione nativa, come ULTIMA cosa del frame: da li'
// passa per la scala e il blit INSIEME all'immagine. Disegnarla dopo la scala
// la farebbe sparire e riapparire a ogni blit.
static void draw_vol_bar(void)
{
    if (!bt_vol_mode()) return;
    const int BW = 200, BH = 9, BX = (CPS_W - BW) / 2, BY = 4;
    const int vfill = BW * bt_vol_pct() / 100;
    for (int y = 0; y < BH; y++) {
        uint16_t *row = fb + (size_t)(BY + y) * CPS_W + BX;
        for (int x = 0; x < BW; x++) {
            const bool bordo = (y < 1 || y >= BH - 1 || x < 1 || x >= BW - 1);
            row[x] = bordo ? 0xFFFF : (x < vfill ? 0x07E0 : 0x2104);
        }
    }
}

// ============================================================ render
// ⭐⭐⭐ cps2.cpp `cps2_state::render_layers`, trascritto riga per riga.
// L'ordine dei layer NON e' fisso: sta nei bit 6-13 di layer_control e in 1944
// CAMBIA da schermata a schermata (misurato sull'harness: 078E e 06CE, che sono
// scroll2 e scroll3 scambiati fra loro). Gli sprite vanno SEMPRE per ultimi, e
// quel che li fa finire sopra o sotto un layer sono le primasks + la priority
// bitmap, non l'ordine delle chiamate.
// ⚠️ I registri CPS-B 0x28-0x2E NON servono su CPS-2: reggono il passaggio
// "high layer" (cps1_render_high_layer), che `cps2_state::render_layers` non
// chiama mai. Su CPS-2 di ogni tile si disegna solo il gruppo LAYER1, cioe'
// tutti i pen diversi dal 15.
static void render(void)
{
    costruisci_palette();
    memset(fb, 0, fb_sz);

    const uint16_t lc = cps_b[0x26 / 2];        // layer_control
    const uint16_t vc = cps_a[17];              // videocontrol
    unsigned l0 = (lc >> 0x06) & 0x03, l1 = (lc >> 0x08) & 0x03;
    unsigned l2 = (lc >> 0x0a) & 0x03, l3 = (lc >> 0x0c) & 0x03;
    unsigned l0pri = (pri_ctrl >> (4 * l0)) & 0x0F, l1pri = (pri_ctrl >> (4 * l1)) & 0x0F;
    unsigned l2pri = (pri_ctrl >> (4 * l2)) & 0x0F, l3pri = (pri_ctrl >> (4 * l3)) & 0x0F;

    /* take out the CPS1 sprites layer */
    if (l0 == 0) { l0 = l1; l1 = 0; l0pri = l1pri; }
    if (l1 == 0) { l1 = l2; l2 = 0; l1pri = l2pri; }
    if (l2 == 0) { l2 = l3; l3 = 0; l2pri = l3pri; }

    uint32_t primasks[8] = { 0 };
    {
        uint32_t mask0 = 0xaa, mask1 = 0xcc;
        if (l0pri > l1pri) mask0 &= ~0x88u;
        if (l0pri > l2pri) mask0 &= ~0xa0u;
        if (l1pri > l2pri) mask1 &= ~0xc0u;
        primasks[0] = 0xff;
        for (unsigned i = 1; i < 8; i++) {
            if (i <= l0pri && i <= l1pri && i <= l2pri) { primasks[i] = 0xfe; continue; }
            primasks[i] = 0;
            if (i <= l0pri) primasks[i] |= mask0;
            if (i <= l1pri) primasks[i] |= mask1;
            if (i <= l2pri) primasks[i] |= 0xf0;
        }
    }

    // ⭐⭐⭐ QUALI BIT DELLA PRIORITY BITMAP SERVONO DAVVERO.
    // Un layer scrive il suo bit su OGNI pixel opaco: a schermo pieno sono
    // ~107.000 scritture per frame, e la bitmap sta in PSRAM. Ma il bit `b`
    // cambia l'esito solo se esiste una maschera, FRA QUELLE USATE DAGLI SPRITE
    // DI QUESTO FRAME, per cui `((1<<v) & pmask)` cambia scambiando quel bit.
    // Se non cambia mai, non scriverlo e' EQUIVALENTE — non un'euristica.
    // In 1944 gli sprite usano le priorita' 0, 4 e 7 (maschere FF, F0, 00):
    // serve il solo bit di l2, cioe' un layer che disegna ~1.100 pixel invece
    // di 86.000. ⭐ Regola di [[feedback_ottimizzare_contando_accessi]]: si
    // toglie lavoro dal path caldo, non si sposta memoria.
    const int usa_pri = (pri_ctrl != 0);
    unsigned bit_utili = 0;
    if (usa_pri) {
        const uint8_t usate = sprite_pri_usate();
        for (unsigned p = 0; p < 8; p++) {
            if (!(usate & (1u << p))) continue;
            const uint32_t pm = primasks[p];
            for (unsigned b = 1; b <= 4; b <<= 1)
                for (unsigned v = 0; v < 8; v++)
                    if ((((1u << v) & pm) != 0) != (((1u << (v ^ b)) & pm) != 0))
                        bit_utili |= b;
        }
    }
    memset(pri_bm, 0, (size_t)CPS_W * CPS_H);   // screen.priority().fill(0)

    // cps1_get_video_base: abilitazione dei tre tilemap. Maschere di
    // CPS_B_21_DEF {0x02,0x04,0x08}; scroll2/scroll3 vogliono anche il bit 2/3
    // di videocontrol.
    const unsigned ORD[3] = { l0, l1, l2 };
    // ⚠️ NON chiamarlo BIT: in ESP-IDF `BIT(n)` e' una macro (esp_bit_defs.h)
    // e un array con quel nome non compila.
    const unsigned PRIBIT[3] = { 1, 2, 4 };
    for (int k = 0; k < 3; k++) {
        const unsigned L = ORD[k];              // 1=scroll1 2=scroll2 3=scroll3
        if (L == 0) continue;                   // il posto degli sprite CPS1
        int acceso;
        if (L == 1)      acceso = (lc & 0x02) != 0;
        else if (L == 2) acceso = (lc & 0x04) && ((vc >> 2) & 1);
        else             acceso = (lc & 0x08) && ((vc >> 3) & 1);
        if (acceso) disegna_layer((int)L - 1, (PRIBIT[k] & bit_utili) ? PRIBIT[k] : 0);
    }
    disegna_sprite(primasks);                   // sempre per ULTIMI
    draw_vol_bar();
#if CPS_MISURA
    disegna_misura();
#endif
}

// ============================================================ scala + blit
static void scala(void)
{
#if CPS_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};        // ⚠️ azzerarla: un campo sporco fa abort()
        op.in.buffer   = fb;
        op.in.pic_w    = CPS_W;  op.in.pic_h    = CPS_H;
        op.in.block_w  = CPS_W;  op.in.block_h  = CPS_H;
        op.in.srm_cm   = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : CPS_GW;
        op.out.pic_h          = direct ? LCD_V_RES : CPS_GH;
        op.out.block_offset_x = direct ? CPS_OX : 0;
        op.out.block_offset_y = direct ? CPS_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = PPA_SRM_ROTATION_ANGLE_0;
        op.scale_x = (float)CPS_GW / (float)CPS_W;   // 2.625 = 42/16
        op.scale_y = (float)CPS_GH / (float)CPS_H;
        op.mode    = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) {
            ppa_direct = direct; sw_scaled = false; return;
        }
        ppa_ok = false;
    }
#endif
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)CPS_W << 16) / CPS_GW;
    const uint32_t ystep = ((uint32_t)CPS_H << 16) / CPS_GH;
    for (int y = 0; y < CPS_GH; y++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)y * ystep) >> 16) * CPS_W;
        uint16_t *dst = gamebuf + (size_t)y * CPS_GW;
        uint32_t ux = 0;
        for (int x = 0; x < CPS_GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
    sw_scaled = true;
}

static void flush(void)
{
    if (ppa_direct || !gamebuf) return;
    // ⚠️ la direzione dipende da CHI ha riempito gamebuf: C2M su un buffer
    // scritto dal PPA riversa la cache stantia sopra i dati freschi
    esp_cache_msync(gamebuf, gb_sz, sw_scaled ? ESP_CACHE_MSYNC_FLAG_DIR_C2M
                                              : ESP_CACHE_MSYNC_FLAG_DIR_M2C);
    lcd.lcd_draw_bitmap(CPS_OX, CPS_OY, CPS_OX + CPS_GW, CPS_OY + CPS_GH, gamebuf);
}

// ============================================================ testo / errori
static void testo(int x, int y, const char *s, uint16_t fg, int SC)
{
    const int n = (int)strlen(s);
    const int W = n * 8 * SC, H = 8 * SC;
    if (W <= 0 || x + W > LCD_H_RES) return;
    uint16_t *buf = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_INTERNAL);
    if (!buf) return;
    memset(buf, 0, (size_t)W * H * 2);
    for (int ci = 0; ci < n; ci++) {
        char c = s[ci];
        if (c < 0x20 || c > 0x7E) c = 0x20;
        const uint8_t *g = FONT8X8[c - 0x20];
        for (int row = 0; row < 8; row++)
            for (int col = 0; col < 8; col++) {
                if (!(g[row] & (1 << col))) continue;
                for (int dy = 0; dy < SC; dy++)
                    for (int dx = 0; dx < SC; dx++)
                        buf[(size_t)(row * SC + dy) * W + (ci * 8 + col) * SC + dx] = fg;
            }
    }
    lcd.lcd_draw_bitmap(x, y, x + W, y + H, buf);
    heap_caps_free(buf);
}

static void fatale(const char *msg)
{
    lcd.clear_fb_black();
    testo(60, 200, TR("1944 - ERRORE", "1944 - ERROR"), 0xF800, 4);
    testo(60, 280, msg, 0xFFFF, 2);
    testo(60, 430, TR("FIRE o START = torna al menu", "FIRE or START = back to menu"), 0xFFE0, 2);
    uint8_t prev = bt_get_buttons();
    for (;;) {
        const uint8_t b = bt_get_buttons(), e = b & ~prev; prev = b;
        if (e & (B_FIRE | B_START)) break;
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    lcd.clear_fb_black();
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

static uint32_t crc32(const uint8_t *p, size_t n)
{
    // ⚠️ tabella LOCALE (1 KB di stack), non statica: si usa 4 volte in tutto,
    // all'avvio, e 1 KB di RAM interna vale piu' di 8.000 operazioni in croce.
    uint32_t tab[256]; bool init = false;
    if (!init) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            tab[i] = c;
        }
        init = true;
    }
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) c = tab[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

// ============================================================ input
// Attivi BASSI. IN2 bit 8 = START1, bit 12 = COIN1.
// ⛔⭐ L'ORDINE DELLE DIREZIONI IN IN0 **NON** e' quello del NeoGeo. Letto da
// cps2.cpp PORT_START("IN0"):
//     0x0001 = RIGHT   0x0002 = LEFT   0x0004 = DOWN   0x0008 = UP
//     0x0010 = BUTTON1 (spara)   0x0020 = BUTTON2 (bomba)
// Avevo dato per scontato "UP DOWN LEFT RIGHT" (che e' l'ordine del NeoGeo,
// "DCBArldu"): il risultato era che destra andava in SU e sinistra in GIU'.
static void leggi_input(void)
{
    const uint8_t b = bt_get_buttons();
    uint16_t p1 = 0xFFFF, st = 0xFFFF;
    if (b & B_RIGHT) p1 &= ~0x0001;
    if (b & B_LEFT)  p1 &= ~0x0002;
    if (b & B_DOWN)  p1 &= ~0x0004;
    if (b & B_UP)    p1 &= ~0x0008;
    if (b & B_FIRE)  p1 &= ~0x0010;      // spara
    if (b & B_EXTRA) p1 &= ~0x0020;      // bomba
    if (b & B_START) st &= ~0x0100;      // START1
    if (b & B_COIN)  st &= ~0x1000;      // COIN1
    in0 = p1; in2 = st;
}

// ============================================================ task
static void run_frame(void)
{
    // ⭐ DUE fette invece di 262: non c'e' nessun interrupt raster, l'unico
    // evento a meta' frame e' il vblank alla riga 240. Ogni ingresso in
    // m68k_execute costa un prologo con un setjmp() (24 registri salvati su
    // RISC-V con FPU) e un check degli interrupt: 260 volte per frame a vuoto.
    // I cicli totali sono IDENTICI: 240*755 + 22*755 = 262*755 = 197.810.
    m68k_execute(CPS_CIC * CPS_VBL_RIGA);
    {
        {
            // ⭐ l'istantanea PRIMA dell'interrupt (screen_vblank -> objram_latch)
            // ⚠️ `m_pri_ctrl = m_output[CPS2_OBJ_PRI]` sta nella STESSA funzione:
            // anche la priorita' e' ritardata di un frame, non si legge al volo.
            pri_ctrl = out_reg[2];
            memcpy(obj_latch, objram[obj_bank & 1], OBJ_SZ);
            m68k_set_irq(2);             // IPL1 = vblank
        }
    }
    m68k_execute(CPS_CIC * (CPS_RIGHE - CPS_VBL_RIGA));   // righe 240..261
    // ✅ Niente piu' trucchi sul byte 0x77: ora gira il Z80 VERO (task audio,
    // core 0) e quella firma la scrive lui, appena il 68000 lo toglie dal reset
    // col bit 3 di 0x804040.
}

// ============================================================ task audio
// ⭐ E' l'AUDIO a dare il tempo al Z80 sonoro, non il video: `audio_pce_write()`
// blocca finche' l'I2S non ha spazio, quindi consegnando 32000 campioni al
// secondo il task si autoregola. (Lezione di Hyper Sports: se lo ritma il
// video, la musica rallenta quando calano gli fps.)
static void task_audio_1944(void *arg)
{
    (void)arg;
    int al_prossimo_irq = SND_IRQ_OGNI;
    int z80_sforo = 0;                    // ICount residuo (<=0) della fetta prima
    for (;;) {
        // il 68000 (core 1) puo' aver tolto il Z80 dal reset: qui lo si esegue
        if (z80_reset_req) {
            z80_reset_req = 0;
            ResetZ80(&sndcpu);
            sndcpu.IRequest = INT_NONE; sndcpu.IAutoReset = 1; sndcpu.TrapBadOps = 0;
        }
        if (!z80_in_reset) {
            // 250 cicli di Z80 per campione (8 MHz / 32 kHz, tondi), spezzati
            // dall'IRQ periodico a 250 Hz.
            // ⭐⭐⭐ UN CAMPIONE PER VOLTA: Z80 e QSound avanzano INSIEME.
            // Prima si eseguiva l'INTERO blocco di Z80 (64 campioni = 16.000
            // cicli) e solo dopo si faceva avanzare il DSP. Ma il driver di
            // 1944 aspetta il DSP con un busy-wait — `LD A,($D007) / RLCA /
            // JR NC,-6`, presente in 26 punti di m.bin — e con il DSP fermo
            // quel flag non poteva tornare alto prima del blocco successivo:
            // dopo OGNI comando il Z80 girava a vuoto per un blocco intero.
            // ⭐ Lo fanno tutte le fonti, e non nel core ma nel GUSCIO:
            //   MAME `qsoundhle.cpp`: `qsound_r() { m_stream->update();
            //        return m_ready_flag; }`, e lo stesso dentro `qsound_w`;
            //   MAME `qsound.cpp` (LLE): `machine().scheduler().synchronize()`;
            //   FBNeo `qs_c.cpp` — il core DA CUI VIENE il nostro qsound_hle.c:
            //        `QscRead()  { QscSyncQsnd(); return chip.ready_flag; }`
            //        `QscWrite() { ... QscSyncQsnd(); ... }`
            // ⭐ MISURATO offline (harness `SPINNERINO PLUS WIFI\_verify_gfx\
            //   cps2_snd`, 45 s di attract): comandi QSound consegnati 350/s ->
            //   606/s, letture di D007 3.422.972 -> 33.655, picco 19.734 ->
            //   28.814. E contro il rip VGM di VGMRips (timing di MAME) reso
            //   con QUESTO stesso chip, il brano passa da irriconoscibile
            //   (correlazione 0,31) a **velocita' 1.000, correlazione 0,92**.
            //   Prezzo: il render passa da 243 a 268 ms ogni 30 s di audio.
            for (int i = 0; i < AUD_CHUNK; i++) {
                // `ExecZ80` torna l'ICount residuo (<= 0): su fette da 250
                // cicli lo sforo dell'ultima istruzione pesa, e va sottratto
                // alla fetta dopo, altrimenti il Z80 guadagna velocita'.
                z80_sforo = ExecZ80(&sndcpu, Z80_CYC_PER_SAMPLE + z80_sforo);
                if (--al_prossimo_irq <= 0) {
                    al_prossimo_irq = SND_IRQ_OGNI;
                    // ⛔⛔ C'era `if (sndcpu.IFF & IFF_1) IntZ80(...)`, cioe'
                    // l'IRQ si consegnava SOLO se in quell'istante il Z80 aveva
                    // gli interrupt abilitati — altrimenti si BUTTAVA VIA. Ma
                    // in questo driver il tempo lo scandisce proprio questo IRQ
                    // a 250 Hz, e il Z80 passa molto tempo con IFF1 basso (a
                    // partire dal suo stesso gestore, mascherato fino al RETI).
                    // In cps2.cpp e' `set_periodic_int(irq0_line_hold, 250 Hz)`:
                    // `_hold` = linea TENUTA ALTA finche' non viene servita.
                    // L'idiom veniva da ghouls.cpp, dove e' innocuo perche' li'
                    // l'IRQ nasce dal FLAG del timer del YM2151 e il giro dopo
                    // si riprova da solo; qui l'evento e' unico.
                    // Gia' corretto su SPINNERINO PLUS e confermato:
                    // [[feedback_irq_di_livello_non_si_scarta]].
                    sndcpu.IRequest = INT_RST38;      // alza la linea e la TIENE
                }
                // servila appena il Z80 la accetta. Il controllo di IFF_1 sta
                // QUI e non dentro IntZ80 (che pure lo farebbe) perche' quella
                // toglie comunque la CPU dallo stato HALT PRIMA di guardarlo.
                if ((sndcpu.IRequest != INT_NONE) && (sndcpu.IFF & IFF_1))
                    IntZ80(&sndcpu, INT_RST38);
                // il DSP avanza di UN campione, subito: e' questo il sync che
                // sblocca il busy-wait del driver. Il chip gira a 24038,46 Hz e
                // ricampiona lui verso i 32000 dell'I2S.
                qs_hle_render(qs, aud_out + i * 2, 1, PCE_SAMPLERATE);
            }
        } else {
            // Z80 tenuto in reset dal 68000: nessuno scrive al DSP, il blocco
            // si puo' rendere in un colpo solo.
            qs_hle_render(qs, aud_out, AUD_CHUNK, PCE_SAMPLERATE);
        }
        // ⚠️ NESSUN guadagno: il chip esce gia' limitato a +-32767 e il picco
        // misurato sull'harness su 40 s di gioco e' 12771. Attenuare o
        // amplificare qui vorrebbe dire discostarsi dall'originale.
        audio_pce_write(aud_out, AUD_CHUNK);
    }
}

static void task_1944(void *arg)
{
    (void)arg;
    char err[96] = { 0 };

    lcd.clear_fb_black();
    // scritta di caricamento unica per tutti i giochi ARCADE, centrata:
    // "LOADING...SD" = 12 caratteri x 8 px x scala 6 = 576 px di larghezza
    testo((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
          TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)CPS_W * CPS_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)CPS_GW * CPS_GH * 2, 128);

    // fb: il buffer piu' caldo, prima scelta sulla RAM interna
    if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > fb_sz + 96 * 1024)
        fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    pal_lut = (uint16_t *)heap_caps_calloc(1, 0xC00 * 2, MALLOC_CAP_INTERNAL);
    if (!pal_lut) pal_lut = (uint16_t *)heap_caps_calloc(1, 0xC00 * 2, MALLOC_CAP_SPIRAM);
    // la priority bitmap si tocca quasi quanto `fb` (una scrittura per pixel di
    // layer, una lettura + una scrittura per pixel di sprite): va in interna se
    // ci sta ancora, altrimenti in PSRAM — ma `fb` viene sempre prima.
    {
        const size_t pri_sz = (size_t)CPS_W * CPS_H;
        if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > pri_sz + 96 * 1024)
            pri_bm = (uint8_t *)heap_caps_calloc(1, pri_sz, MALLOC_CAP_INTERNAL);
        if (!pri_bm) pri_bm = (uint8_t *)heap_caps_calloc(1, pri_sz, MALLOC_CAP_SPIRAM);
    }
    if (!fb || !pal_lut || !pri_bm) fatale(TR("MEMORIA ESAURITA (video)", "OUT OF MEMORY (video)"));

    // ⭐ ORDINE DI PRIORITA' PER LA RAM INTERNA = quante volte al frame si tocca.
    // `fb` (sopra) va per primo: ~400.000 SCRITTURE per frame. Poi la work RAM
    // del 68000. La **gfxram invece in PSRAM**: si legge 2 volte per tile,
    // ~4.000 volte per frame — cento volte meno di fb. Metterla in interna
    // (come facevo) spingeva fb in PSRAM ed e' il motivo per cui il gioco era
    // lentissimo. Non conta quanta memoria si sposta, contano gli accessi.
    // ⭐ In RAM interna ci va SOLO cio' che si tocca decine di migliaia di volte
    // al frame, perche' `fb` (172 KB) deve entrarci e lo spazio e' ~300 KB.
    // Conti presi dall'harness, su 600 frame:
    //   fb            ~400.000 SCRITTURE per frame   -> interna (allocato sopra)
    //   pal_lut       ~400.000 letture per frame     -> interna (allocato sopra)
    //   work RAM      ~300 scritture per frame       -> PSRAM
    //   objram/latch  ~2.000 letture per frame       -> PSRAM
    //   gfxram        ~4.000 letture per frame       -> PSRAM
    // Tenere work RAM e objram in interna (come facevo) rubava 88 KB a `fb`, che
    // rischiava di finire in PSRAM: 400.000 scritture lente per risparmiarne
    // 2.300. E' lo stesso errore di prima, in piccolo.
    struct { uint8_t **p; size_t n; bool interna; } R[] = {
        { &ram,       RAM_SZ,    false },
        { &objram[0], OBJ_SZ,    false }, { &objram[1], OBJ_SZ, false },
        { &obj_latch, OBJ_SZ,    false },
        { &qram,      QRAM_SZ,   false },
        { &xram,      XRAM_SZ,   false },
        { &gfxram,    GFXRAM_SZ, false },
    };
    for (unsigned i = 0; i < sizeof(R) / sizeof(R[0]); i++) {
        *R[i].p = (uint8_t *)heap_caps_calloc(1, R[i].n,
                      R[i].interna ? MALLOC_CAP_INTERNAL : MALLOC_CAP_SPIRAM);
        if (!*R[i].p) *R[i].p = (uint8_t *)heap_caps_calloc(1, R[i].n, MALLOC_CAP_SPIRAM);
        if (!*R[i].p) fatale(TR("MEMORIA ESAURITA (RAM emulata)", "OUT OF MEMORY (emulated RAM)"));
    }
    m68k_jump = heap_caps_calloc(1, M68K_JUMP_SIZE, MALLOC_CAP_SPIRAM);
    m68k_cyc  = heap_caps_calloc(1, M68K_CYC_SIZE,  MALLOC_CAP_SPIRAM);
    if (!m68k_jump || !m68k_cyc) fatale(TR("MEMORIA ESAURITA (tabelle 68000)", "OUT OF MEMORY (68000 tables)"));

    if (!sd_mount_ready()) fatale(TR("SD NON MONTATA", "SD NOT MOUNTED"));

    struct { const char *path; uint8_t **dst; uint32_t crc; const char *che; } F[] = {
        { "/sdcard/1944/p.bin",    &prom, 0x92D5B073, "68000 dati"   },
        { "/sdcard/1944/pdec.bin", &pdec, 0xBB3ED158, "68000 opcode" },
    };
    for (unsigned i = 0; i < sizeof(F) / sizeof(F[0]); i++) {
        *F[i].dst = (uint8_t *)heap_caps_malloc(PROM_SZ, MALLOC_CAP_SPIRAM);
        if (!*F[i].dst) fatale(TR("PSRAM ESAURITA (programma)", "PSRAM FULL (program)"));
        if (sd_read_exact(F[i].path, *F[i].dst, PROM_SZ) != PROM_SZ) {
            snprintf(err, sizeof(err), TR("MANCA %s", "MISSING %s"), F[i].path); fatale(err);
        }
        const uint32_t c = crc32(*F[i].dst, PROM_SZ);
        if (c != F[i].crc) {
            snprintf(err, sizeof(err), TR("CRC %s: %08lX invece di %08lX", "CRC %s: %08lX instead of %08lX"),
                     F[i].che, (unsigned long)c, (unsigned long)F[i].crc);
            fatale(err);
        }
    }

    // ---- il sonoro: Z80 + campioni QSound ---------------------------------
    // ⚠️ PRIMA della cache GFX: quella si dimezza finche' entra, questi no.
    z80rom = (uint8_t *)heap_caps_malloc(Z80ROM_SZ, MALLOC_CAP_SPIRAM);
    qsrom  = (uint8_t *)heap_caps_malloc(QSROM_SZ,  MALLOC_CAP_SPIRAM);
    z80ram = (uint8_t *)heap_caps_calloc(1, 0x1000, MALLOC_CAP_INTERNAL);
    if (!z80ram) z80ram = (uint8_t *)heap_caps_calloc(1, 0x1000, MALLOC_CAP_SPIRAM);
    qs      = (struct qsound_chip *)heap_caps_calloc(1, qs_hle_size(), MALLOC_CAP_INTERNAL);
    if (!qs) qs = (struct qsound_chip *)heap_caps_calloc(1, qs_hle_size(), MALLOC_CAP_SPIRAM);
    aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!z80rom || !qsrom || !z80ram || !qs || !aud_out) fatale(TR("PSRAM ESAURITA (sonoro)", "PSRAM FULL (sound)"));
    { struct { const char *path; uint8_t *dst; size_t n; uint32_t crc; const char *che; } S[] = {
        { "/sdcard/1944/m.bin", z80rom, Z80ROM_SZ, 0x113C31D0, "Z80 sonoro" },
        // ⚠️ q.bin e' CAMBIATO il 2026-07-30: ora il converter applica il
        // byte-swap che vuole il CPS-2 (ROM_LOAD16_WORD_SWAP). Con il file
        // vecchio il CRC non torna e il messaggio dice di ricopiarlo.
        { "/sdcard/1944/q.bin", qsrom,  QSROM_SZ,  0xD44884FA, "campioni QSound" },
      };
      for (unsigned i = 0; i < sizeof(S) / sizeof(S[0]); i++) {
          if (sd_read_exact(S[i].path, S[i].dst, S[i].n) != (int)S[i].n) {
              snprintf(err, sizeof(err), TR("MANCA %s", "MISSING %s"), S[i].path); fatale(err);
          }
          const uint32_t c = crc32(S[i].dst, S[i].n);
          if (c != S[i].crc) {
              snprintf(err, sizeof(err), TR("CRC %s %08lX != %08lX (ricopia dalla SD)", "CRC %s %08lX != %08lX (copy it again to the SD)"),
                       S[i].che, (unsigned long)c, (unsigned long)S[i].crc);
              fatale(err);
          }
      }
    }
    qs_hle_init(qs, qsrom, QSROM_SZ);
    z80_bus_set(&SND_BUS);
    ResetZ80(&sndcpu);
    sndcpu.IRequest = INT_NONE; sndcpu.IAutoReset = 1; sndcpu.TrapBadOps = 0;

    if (!gfx_cache_init(&gfx, "/1944/gfx.bin", GFX_BANK, GFX_CACHE))
        fatale(TR("CACHE GFX FALLITA", "GFX CACHE FAILED"));

#if CPS_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif
    if (!ppa_ok || !panel_fb) {
        gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
        if (gamebuf) memset(gamebuf, 0, gb_sz);
    }

    memset(cps_a, 0, sizeof(cps_a));
    memset(cps_b, 0, sizeof(cps_b));
    memset(out_reg, 0, sizeof(out_reg));
    pri_ctrl = 0;              // e' statico: va riazzerato se si rientra nel gioco
    obj_bank = 0;
    // il sonoro parte TENUTO IN RESET: e' il 68000 a liberarlo (bit 3 di 0x804040)
    z80_in_reset = 1; z80_reset_req = 0; z80_bank = 0;
    qs_hle_reset(qs);
    ee93c46_reset(&eeprom, 1);        // vergine: il gioco ci scrive i suoi valori

    m68k_bus_set(&CPS_BUS);
    m68k_set_tables(m68k_jump, m68k_cyc);   // ⚠️ PRIMA di m68k_init
    m68k_init();
    m68k_set_cpu_type(M68K_CPU_TYPE_68000);
    m68k_pulse_reset();

    bt_input_begin();

    // audio: codec + Z80 sonoro + QSound su un TASK PROPRIO, core 0 (l'emulazione
    // sta sul core 1). Se il codec non parte si gioca muti, non si blocca niente.
    audio_pce_begin();
    xTaskCreatePinnedToCore(task_audio_1944, "1944_audio", 8192, nullptr, 5, nullptr, 0);

#if CPS_MISURA
    // COIN tenuto mentre il gioco parte = mostra i tempi
    mostra_fps = (bt_get_buttons() & B_COIN) != 0;
#endif
    lcd.clear_fb_black();

    int64_t start_held = 0;
    uint32_t fcount = 0;
    for (;;) {
        const int64_t t0 = esp_timer_get_time();
        leggi_input();
#if CPS_MISURA
        const uint32_t miss0 = gfx.miss;
#endif
        run_frame();
#if CPS_MISURA
        const int64_t t_a = esp_timer_get_time();
#endif
#if CPS_VIDEO_HALF_RATE
        if ((fcount & 1) == 0)
#endif
        {
#if CPS_MISURA
            render();
            const int64_t t_b = esp_timer_get_time();
            scala(); flush();
            const int64_t t_c = esp_timer_get_time();
            // media mobile lenta: i numeri devono stare fermi abbastanza da
            // poterli leggere a schermo
            t_cpu = (t_cpu * 7 + (uint32_t)(t_a - t0)) / 8;
            t_ren = (t_ren * 7 + (uint32_t)(t_b - t_a)) / 8;
            t_sca = (t_sca * 7 + (uint32_t)(t_c - t_b)) / 8;
            miss_frame = (miss_frame * 7 + (gfx.miss - miss0)) / 8;
            { static int64_t t_prec = 0;
              if (t_prec) {
                  const uint32_t dt = (uint32_t)(t_c - t_prec);
                  if (dt) fps_x10 = (fps_x10 * 7 + 10000000u / dt) / 8;
              }
              t_prec = t_c; }
#else
            render(); scala(); flush();
#endif
        }

        // uscita: START tenuto 3 s (START serve anche al gioco, quindi si conta
        // la durata). Stessa convenzione degli altri moduli.
        if (bt_get_buttons() & B_START) {
            if (!start_held) start_held = esp_timer_get_time();
            else if (esp_timer_get_time() - start_held >= 3000000) break;
        } else start_held = 0;

        const int64_t due = t0 + FRAME_US;
        int64_t left = due - esp_timer_get_time();
        if (left > 2000) vTaskDelay(pdMS_TO_TICKS((left - 1000) / 1000));
        while (esp_timer_get_time() < due) { }
        if ((++fcount & 7) == 0) vTaskDelay(1);   // respiro per il watchdog
    }

    gfx_cache_free(&gfx);
    lcd.clear_fb_black();
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

void cps1944_start(void)
{
    // stack generoso: qui girano il 68000 e tutto il render
    xTaskCreatePinnedToCore(task_1944, "1944", 16384, nullptr, 5, nullptr, 1);
}

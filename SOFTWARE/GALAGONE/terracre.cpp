// ============================================================================
// terracre.cpp — TERRA CRESTA (Nichibutsu, 1985), set `terracre` (YM3526 set 1).
// Voce del menu SHOOT'EM UP VERTICALI. ROM dalla SD (/sdcard/terracre/).
//
// HARDWARE (MAME src/mame/nichibutsu/terracre.cpp, letto per intero):
//   68000 @ 8 MHz (16/2), IRQ 1 al vblank (`irq1_line_hold`)
//   Z80   @ 4 MHz (16/4), IRQ 0 periodico a 4 MHz/512 = 7812,5 Hz (hold)
//   YM3526 @ 4 MHz  +  DUE DAC R2R a 8 bit (i campioni della batteria/voci)
//   video 256x256, visibile 256x224 (righe 16..239), 60 Hz, MAME **ROT270**
//   tavolozza: PROM RGB a 4 bit + due tabelle di lookup (indiretta)
//
// ⭐⭐ DA DOVE VIENE OGNI PEZZO (tre gemelli gia' in casa, tutti chiusi):
//   • **1943** per la GEOMETRIA: stesso quadro 256x224, stessa ROT270, righe
//     visibili da 16. 784x588 a offset 120/6, PPA senza rotazione (il monitor lo
//     gira il menu), barra del volume nella banda nera del pannello.
//   • **CABAL** per il 68000: bus a 16 bit, ack che abbassa la linea (`_hold`),
//     Z80 sonoro sul task audio (core 0) a passo coi campioni, audio + stack
//     PRENOTATI prima del framebuffer.
//   • **BUBBLE BOBBLE** per il YM3526 (`fmopl.c`). Qui il chip e' solo scritto:
//     nella mappa del Z80 le porte 0x00-0x01 sono `.w()`, mai lette, e il suo
//     IRQ non e' collegato. Quindi i timer dell'OPL NON servono.
//
// ⛔ La tavolozza NON si calcola qui: `romconv_terracre.py` trascrive
// `terracre_state::palette()` e scrive le 4.368 voci gia' risolte in RGB565.
// A runtime serve solo la PROM 5.4e (banco colore degli sprite), che dipende dal
// codice dello sprite.
//
// COMANDI: joystick · A = spara · B = secondo tasto (formazione) ·
//   START = start 1 giocatore (tenuto 3 s = torna al menu) · COIN = gettone
// ============================================================================
#pragma GCC optimize("O2")

#include <Arduino.h>
#include "lingua.h"   // TR(): scritta di caricamento in italiano / inglese
#include <string.h>
#include <math.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_cache.h"
#if __has_include("driver/ppa.h")
  #include "driver/ppa.h"
  #define TC_HAS_PPA 1
#else
  #define TC_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "sd_rom.h"
#include "input_bt.h"
#include "font8x8.h"
#include "audio_pce.h"
#include "cpus/z80/Z80.h"
#include "z80_bus.h"
#include "terracre.h"

// YM3526 (fmopl.c, gia' nel binario per Bubble Bobble e Toki).
// ⚠️ mamedef.h PRIMA: li' sta stream_sample_t, cioe' OPLSAMPLE (32 bit).
extern "C" {
#include "mamedef.h"
#include "fmopl.h"
}

// Musashi
extern "C" {
#include "cpus/m68k/m68k.h"
#include "cpus/m68k/m68kops.h"
}
#include "m68k_bus.h"

extern jd9165_lcd lcd;

// bit del gamepad (come chooser.cpp / input_bt.cpp)
#define B_LEFT  0x01
#define B_RIGHT 0x02
#define B_UP    0x04
#define B_DOWN  0x08
#define B_FIRE  0x10
#define B_START 0x20
#define B_COIN  0x40
#define B_EXTRA 0x80

// ---------------------------------------------------------------- geometria
// `screen.set_size(32*8, 32*8)` + `set_visarea(0, 32*8-1, 2*8, 30*8-1)`:
// schermo 256x256, visibili le righe 16..239. Tutto il disegno fa "- 16".
#define TC_W    256
#define TC_H    224
#define TC_YOFF 16
// ⭐ GEOMETRIA = QUELLA DI 1943 (e di RAIDEN): stesso quadro nativo 256x224,
// stessa ROT270. Il monitor lo gira il menu, il PPA NON ruota: il quadro resta
// orizzontale nel framebuffer e si ingrandisce al massimo.
//     784 = 256 * 49/16   e   588 = 224 * 42/16   -> 4:3 ESATTO
#define TC_ROT_PPA PPA_SRM_ROTATION_ANGLE_0
#define GW    784
#define GH    588
#define TC_OX ((LCD_H_RES - GW) / 2)     // 120
#define TC_OY ((LCD_V_RES - GH) / 2)     // 6

// PACING: `screen.set_refresh_hz(60)`, vblank 2500 us ("not accurate", ma e'
// il valore del driver). 8 MHz / 60 = 133.333 cicli per quadro, di cui la
// parte VISIBILE sono (16667-2500)/16667.
#define FRAME_US       16667
#define M68K_HZ        8000000
#define CYC_FRAME      (M68K_HZ / 60)                       // 133.333
#define CYC_VBLANK     (M68K_HZ / 1000000 * 2500)           //  20.000
#define CYC_VISIBLE    (CYC_FRAME - CYC_VBLANK)             // 113.333
#define TC_FETTE       8          // fette della parte visibile (comandi al sonoro distribuiti)

// ---------------------------------------------------------------- memoria
// terracre_state::terracre_map:
//   0x000000-0x01ffff  ROM
//   0x020000-0x0201ff  sprite RAM   \
//   0x020200-0x021fff  RAM           |  un blocco solo da 16 KB (`ram`)
//   0x022000-0x022fff  VRAM fondale  |  ⚠️ SOLO SCRITTA: `.w().share()`, la
//   0x023000-0x023fff  RAM          /      lettura e' NON mappata -> 0
//   0x024000/2/4/6     P1, P2, SYSTEM, DSW
//   0x026000 flip+contamonete · 0x026002 scroll X · 0x026004 scroll Y
//   0x02600c comando al sonoro
//   0x028000-0x0287ff  VRAM del testo (lettura e scrittura)
#define ROM_SIZE     0x20000
#define RAM_SIZE     0x04000
#define SPRRAM_SIZE  0x00200      // 64 sprite x 4 word
#define BGRAM_OFF    0x02000      // dentro `ram`
#define FGRAM_SIZE   0x00800
#define SND_SIZE     0x0C000      // ROM del Z80 (0x0000-0xBFFF)
#define SNDRAM_SIZE  0x01000      // 0xC000-0xCFFF
#define FG_SIZE      0x04000      // 256 tile 8x8, 1 byte/pixel
#define BG_SIZE      0x20000      // 512 tile 16x16
#define SPR_SIZE     0x20000      // 512 sprite 16x16
#define BG_N         512          // `code % elements`: il codice ha 10 bit, i tile sono 512
#define CMAP_FG      0
#define CMAP_BG      16
#define CMAP_SPR     (16 + 256)
#define CMAP_N       (16 + 256 + 4096)

// tabelle di Musashi: 256 KB + 320 KB, in PSRAM (vedi m68kops.c)
#define M68K_JUMP_SIZE   (0x10000 * sizeof(void *))
#define M68K_CYC_SIZE    (5 * 0x10000)

#define AUD_RATE     PCE_SAMPLERATE   // 32000, clock dell'I2S/ES8311
#define AUD_CHUNK    32
#define TC_AUD_STACK 8192

// ============================================================ stato
// ⛔⛔ TUTTO QUI DENTRO, allocato nel task: nei globali resta UN puntatore.
// Ogni byte di .bss di questo gioco starebbe in RAM interna anche mentre gira
// il PC ENGINE, e la sua VRAM finisce in PSRAM appena la soglia scende
// ([[feedback_pce_lento_globali_soglia_vram]]).
struct TcStato {
    // --- memorie ---
    uint8_t  *prg, *ram, *fgram, *sprbuf;
    uint8_t  *gfx_fg, *gfx_bg, *gfx_spr;
    uint16_t *cmap;                  // 4.368 voci RGB565, gia' risolte
    uint8_t  *palbank;               // PROM 5.4e
    uint8_t  *snd_rom, *sndram;
    void     *m68k_jump, *m68k_cyc;
    // --- registri video ---
    uint16_t xscroll, yscroll;
    bool     flip;                   // letto, NON applicato (vedi tc_wr8)
    // --- ingressi (attivi BASSI) ---
    uint16_t in_p1, in_p2, in_sys, dsw;
    // --- sonoro: latch a 8 bit fra i due core ---
    volatile uint8_t  latch;
    volatile uint32_t latch_seq;     // +1 a ogni scrittura del 68000
    uint32_t latch_seq_letto;        // quello visto dal Z80 all'ultima lettura
    // --- Z80 + chip ---
    Z80      z;
    int      z_resto;
    uint32_t irq_acc;                // cicli verso il prossimo IRQ periodico
    void    *ym;
    uint8_t  dac[2];
    int32_t *ym_buf;                 // AUD_CHUNK campioni (OPLSAMPLE = 32 bit)
    int16_t *aud_out;
    float    bq_b0, bq_b1, bq_b2, bq_a1, bq_a2;   // filtro dei DAC (uguale per i due)
    float    bq_w[2][2];
    float    hp_x, hp_y;             // passa-alto d'uscita (condensatore)
    bool     audio_ok;
    uint32_t aud_respiro;
    uint32_t n_cmd, n_irq, n_dac;    // contatori per il banco offline
    // --- video di uscita ---
    uint16_t *fb, *gamebuf;
    size_t    fb_sz, gb_sz;
    bool      fb_interno;
    void     *panel_fb;
    bool      ppa_ok, ppa_direct;
#if TC_HAS_PPA
    ppa_client_handle_t ppa;
#endif
    int       vol_ultimo;
};
static TcStato *T = nullptr;

// ============================================================ disegno
// Trascrizione di get_bg_tile_info / get_fg_tile_info / draw_sprites /
// screen_update. Si scrive direttamente in RGB565 leggendo la tavolozza gia'
// risolta: il risultato per pixel e' lo stesso del bitmap di indici di MAME.
static inline uint16_t tc_word(const uint8_t *m, int w)      // word big-endian
{
    return (uint16_t)((m[w * 2] << 8) | m[w * 2 + 1]);
}

// --- fondale: tilemap 64x32 di tile 16x16, TILEMAP_SCAN_COLS, OPACA ---------
// tile_index = colonna*32 + riga. La word:  xxxx.----.----.----  colore
//                                          ----.--xx.xxxx.xxxx  codice
// ⚠️ `color = data >> 11` da' 5 bit, ma la gfx ha 16 colori e MAME fa
// `color % colors()`: restano i bit 11-14. Il codice e' a 10 bit su 512 tile:
// idem, `code % elements()`.
// Lo scroll: il pixel (x,y) dello schermo mostra il pixel
// ((x + scrollx) mod 1024, (y + scrolly) mod 512) della mappa. I bit 0x1000 e
// 0x2000 di scrollx sono comandi (vedi tc_render) e spariscono nel modulo.
static void tc_draw_bg(void)
{
    const uint8_t  *bgram = T->ram + BGRAM_OFF;
    const uint16_t *pal   = T->cmap + CMAP_BG;
    const int sx = T->xscroll & 1023;
    const int sy = T->yscroll & 511;
    for (int y = 0; y < TC_H; y++) {
        const int ty  = (y + TC_YOFF + sy) & 511;
        const int row = ty >> 4, fy = ty & 15;
        uint16_t *dst = T->fb + (size_t)y * TC_W;
        int x = 0;
        while (x < TC_W) {
            const int tx  = (x + sx) & 1023;
            const int col = tx >> 4;
            int fx = tx & 15;
            const uint16_t w = tc_word(bgram, col * 32 + row);
            const uint8_t *src = T->gfx_bg + (size_t)((w & 0x3ff) % BG_N) * 256 + fy * 16;
            const uint16_t *pc = pal + ((w >> 11) & 0x0f) * 16;
            for (; fx < 16 && x < TC_W; fx++, x++) dst[x] = pc[src[fx]];
        }
    }
}

// --- sprite: 64 voci da 4 word, lette dalla COPIA fatta al vblank -----------
// `BUFFERED_SPRITERAM16` + `vblank_copy_rising`. Ordine di disegno: dalla 0
// alla 63, cioe' le ultime SOPRA. Pen 0 trasparente (512 elementi, non > 0x200).
static void tc_draw_sprites(void)
{
    const uint8_t  *s   = T->sprbuf;
    const uint16_t *pal = T->cmap + CMAP_SPR;
    for (int i = 0; i < 64; i++, s += 8) {
        const uint16_t w0 = tc_word(s, 0), w1 = tc_word(s, 1);
        const uint16_t w2 = tc_word(s, 2), w3 = tc_word(s, 3);
        int tile = w1 & 0xff;
        const int attrs = w2;
        const bool flipx = (attrs & 0x04) != 0;
        const bool flipy = (attrs & 0x08) != 0;
        int color = (attrs & 0xf0) >> 4;
        const int sx = (w3 & 0xff) - 0x80 + 256 * (attrs & 1);
        const int sy = 240 - (w0 & 0xff);
        if (attrs & 0x02) tile |= 0x100;
        color += 16 * (T->palbank[(tile >> 1) & 0xff] & 0x0f);

        const uint8_t  *src = T->gfx_spr + (size_t)tile * 256;
        const uint16_t *pc  = pal + color * 16;
        for (int yy = 0; yy < 16; yy++) {
            const int dy = sy + yy - TC_YOFF;
            if (dy < 0 || dy >= TC_H) continue;
            const uint8_t *row = src + (flipy ? 15 - yy : yy) * 16;
            uint16_t *dst = T->fb + (size_t)dy * TC_W;
            for (int xx = 0; xx < 16; xx++) {
                const int dx = sx + xx;
                if (dx < 0 || dx >= TC_W) continue;
                const uint8_t px = row[flipx ? 15 - xx : xx];
                if (px) dst[dx] = pc[px];
            }
        }
    }
}

// --- testo: tilemap 64x32 di tile 8x8, SCAN_COLS, pen 15 trasparente --------
// Non scorre: dello schermo si vedono le colonne 0..31 e le righe 2..29.
static void tc_draw_fg(void)
{
    const uint16_t *pal = T->cmap + CMAP_FG;
    for (int col = 0; col < 32; col++) {
        for (int row = 2; row < 30; row++) {
            const int tile = tc_word(T->fgram, col * 32 + row) & 0xff;
            const uint8_t *src = T->gfx_fg + tile * 64;
            uint16_t *dst = T->fb + (size_t)(row * 8 - TC_YOFF) * TC_W + col * 8;
            for (int yy = 0; yy < 8; yy++, dst += TC_W, src += 8)
                for (int xx = 0; xx < 8; xx++)
                    if (src[xx] != 0x0f) dst[xx] = pal[src[xx]];
        }
    }
}

// screen_update(): fondale (o NERO se scrollx ha 0x2000), sprite, e il testo
// solo se scrollx NON ha 0x1000.
static void tc_render(void)
{
    if (T->xscroll & 0x2000) memset(T->fb, 0, (size_t)TC_W * TC_H * 2);   // black_pen
    else                     tc_draw_bg();
    tc_draw_sprites();
    if ((T->xscroll & 0x1000) == 0) tc_draw_fg();
}

// ============================================================ bus del 68000
static inline uint32_t tc_rd8(uint32_t a)
{
    a &= 0xFFFFFF;
    if (a < ROM_SIZE) return T->prg[a];
    if (a >= 0x020000 && a < 0x024000) {
        const uint32_t o = a - 0x020000;
        // la VRAM del fondale e' solo scritta: la lettura non e' mappata
        if (o >= BGRAM_OFF && o < BGRAM_OFF + 0x1000) return 0;
        return T->ram[o];
    }
    if (a >= 0x028000 && a < 0x028800) return T->fgram[a - 0x028000];
    switch (a) {
    case 0x024000: return (uint8_t)(T->in_p1 >> 8);
    case 0x024001: return (uint8_t)T->in_p1;
    case 0x024002: return (uint8_t)(T->in_p2 >> 8);
    case 0x024003: return (uint8_t)T->in_p2;
    case 0x024004: return (uint8_t)(T->in_sys >> 8);
    case 0x024005: return (uint8_t)T->in_sys;
    case 0x024006: return (uint8_t)(T->dsw >> 8);
    case 0x024007: return (uint8_t)T->dsw;
    }
    return 0;      // non mappato: MAME legge 0
}

// sound_w(): il latch riceve ((data & 0x7f) << 1) | 1.
static void tc_sound_w(uint16_t data)
{
    T->latch = (uint8_t)(((data & 0x7f) << 1) | 1);
    T->latch_seq++;
}

static void tc_wr8(uint32_t a, uint8_t v)
{
    a &= 0xFFFFFF;
    if (a >= 0x020000 && a < 0x024000) { T->ram[a - 0x020000] = v; return; }
    if (a >= 0x028000 && a < 0x028800) { T->fgram[a - 0x028000] = v; return; }
    switch (a) {
    // flipscreen_w: solo ACCESSING_BITS_0_7, cioe' il byte DISPARI.
    // ⚠️ Il flip NON e' applicato: la DIP «Flip Screen» e' OFF di fabbrica e il
    // mobile e' verticale singolo. Il flag resta qui come punto di partenza.
    case 0x026001: T->flip = (v & 0x04) != 0; return;
    case 0x026002: T->xscroll = (uint16_t)((T->xscroll & 0x00ff) | (v << 8)); return;
    case 0x026003: T->xscroll = (uint16_t)((T->xscroll & 0xff00) | v);        return;
    case 0x026004: T->yscroll = (uint16_t)((T->yscroll & 0x00ff) | (v << 8)); return;
    case 0x026005: T->yscroll = (uint16_t)((T->yscroll & 0xff00) | v);        return;
    // sound_w e' un handler a 16 bit: un accesso a byte arriva nella sua corsia
    case 0x02600c: tc_sound_w((uint16_t)(v << 8)); return;
    case 0x02600d: tc_sound_w(v);                  return;
    }
}

static unsigned int tc_r8 (unsigned int a) { return tc_rd8(a); }
static unsigned int tc_r16(unsigned int a)
{
    const uint32_t m = a & 0xFFFFFF;
    if (m + 1 < ROM_SIZE) return (T->prg[m] << 8) | T->prg[m + 1];
    return (tc_rd8(a) << 8) | tc_rd8(a + 1);
}
static unsigned int tc_r32(unsigned int a) { return (tc_r16(a) << 16) | tc_r16(a + 2); }
static void tc_w8 (unsigned int a, unsigned int v) { tc_wr8(a, (uint8_t)v); }
static void tc_w16(unsigned int a, unsigned int v)
{
    const uint32_t m = a & 0xFFFFFF;
    if (m == 0x02600c) { tc_sound_w((uint16_t)v); return; }   // un comando solo, non due
    tc_wr8(a, (uint8_t)(v >> 8)); tc_wr8(a + 1, (uint8_t)v);
}
static void tc_w32(unsigned int a, unsigned int v) { tc_w16(a, v >> 16); tc_w16(a + 2, v); }

// ⛔ `irq1_line_hold`: la linea resta alta finche' non e' SERVITA, poi si
// abbassa. Senza lo zero qui il 68000 rientra nel gestore all'infinito.
static int tc_int_ack(int level)
{
    (void)level;
    m68k_set_irq(0);
    return M68K_INT_ACK_AUTOVECTOR;
}

static const M68kBus TC_BUS = { tc_r8, tc_r16, tc_r32, tc_w8, tc_w16, tc_w32,
                                tc_int_ack, nullptr, nullptr, nullptr };

// ============================================================ audio
// Z80 @ 4 MHz: 4.000.000 / 32.000 = **125 cicli esatti per campione**, e
// l'IRQ periodico ogni 512 cicli. Il Z80 si fa avanzare UN CAMPIONE ALLA VOLTA
// perche' i due DAC li scrive lui: campionarli piu' di rado (a blocchi) vorrebbe
// dire perdere o allungare i campioni della batteria.
#define Z80_HZ          4000000
#define Z80_CYC_SAMPLE  (Z80_HZ / AUD_RATE)          // 125
#define Z80_IRQ_CYC     512
#define YM_CLOCK        4000000

// ⭐ IL MIX, dal driver (resistenze R9/R12/R8 gia' normalizzate da MAME):
//   YM3526 0.2558 · DAC1 0.2326 · DAC2 0.5116   -> somma 1,0: NON PUO' tosare.
// In MAME un DAC_8BIT_R2R vale (codice-128)/128 (`dac_mapper_unsigned` + range
// -1..1), cioe' e' gia' CENTRATO ([[feedback_dac_unipolare_va_centrato]]).
// In unita' da 16 bit: (codice-128)*256.
#define MIX_YM   0.2558f
#define MIX_D1   0.2326f
#define MIX_D2   0.5116f
// Guadagno finale, TARATO SUL BANCO (picco misurato, non a orecchio).
#define TC_GAIN  2.0f

// ⭐ I DAC passano da un Sallen-Key passa-basso (R 22k/22k, C 10n/4.7n):
//   fc = 1/(2*pi*sqrt(R1 R2 C1 C2)) = 1055 Hz,  Q = 0,729.
// E' cio' che smussa i gradini dei campioni a 7,8 kHz: senza, gracchiano.
// Coefficienti: `filter_biquad_device::recalc()` ramo LOWPASS, trascritto.
// ⚠️ Il filtro del YM (4.7k/4.7k, 3.3n/1n) ha fc 18,6 kHz, SOPRA la Nyquist
// dei 32 kHz: MAME in quel caso lo mette a b0 = 1 (passa tutto). Idem qui.
static void tc_filtro_init(void)
{
    const float r1 = 22000.0f, r2 = 22000.0f, c1 = 10e-9f, c2 = 4.7e-9f;
    const float s  = sqrtf(r1 * r2 * c1 * c2);
    const float fc = 1.0f / (2.0f * 3.14159265f * s);
    const float q  = s / (r1 * c2 + r2 * c2);       // guadagno 1: il terzo termine si annulla
    const float K  = tanf(3.14159265f * fc / (float)AUD_RATE);
    const float K2 = K * K, KQ = K / q;
    const float n  = 1.0f / (1.0f + KQ + K2);
    T->bq_b0 = K2 * n;
    T->bq_b1 = 2.0f * T->bq_b0;
    T->bq_b2 = T->bq_b0;
    T->bq_a1 = 2.0f * (K2 - 1.0f) * n;
    T->bq_a2 = (1.0f - KQ + K2) * n;
    memset(T->bq_w, 0, sizeof(T->bq_w));
    T->hp_x = T->hp_y = 0.0f;
}

// ⛔ PASSA-ALTO D'USCITA a ~20 Hz (un polo). MISURATO sul banco: i DAC a riposo
// non stanno a 0x80 (media -1.070 nell'attract, -110 in partita) e anche il
// YM3526 ha una continua che si sposta. Sulla scheda vera la tolgono i
// condensatori d'uscita; senza, ogni cambio di livello a riposo e' uno SCATTO
// udibile ([[feedback_dac_unipolare_va_centrato]], stessa cura di Moon Patrol).
#define TC_HP_R  0.99608f        // exp(-2*pi*20/32000)
static inline float tc_passa_alto(float x)
{
    const float y = x - T->hp_x + TC_HP_R * T->hp_y;
    T->hp_x = x; T->hp_y = y;
    return y;
}

// filter_biquad_device::step()
static inline float tc_filtro(int c, float in)
{
    float *w = T->bq_w[c];
    const float w0 = -T->bq_a1 * w[0] - T->bq_a2 * w[1] + in;
    const float out = T->bq_b0 * w0 + T->bq_b1 * w[0] + T->bq_b2 * w[1];
    w[1] = w[0]; w[0] = w0;
    return out;
}

// ---- memoria e porte del Z80 (sound_map + sound_3526_io_map) ----------------
static uint8_t tc_z80_rd(uint16_t a)
{
    if (a < SND_SIZE)                           return T->snd_rom[a];
    if (a >= 0xC000 && a < 0xC000 + SNDRAM_SIZE) return T->sndram[a - 0xC000];
    return 0;
}
static void tc_z80_wr(uint16_t a, uint8_t v)
{
    if (a >= 0xC000 && a < 0xC000 + SNDRAM_SIZE) T->sndram[a - 0xC000] = v;
}
// `map.global_mask(0xff)`
static uint8_t tc_z80_in(uint16_t p)
{
    switch (p & 0xff) {
    case 0x04:
        // soundlatch_clear_r. ⚠️ Il latch lo scrive l'ALTRO core: si azzera
        // solo se dopo l'ultima lettura non e' arrivato un comando nuovo — in
        // MAME i due accessi sono serializzati e quello nuovo non si perderebbe.
        if (T->latch_seq == T->latch_seq_letto) T->latch = 0;
        return 0;
    case 0x06:
        T->latch_seq_letto = T->latch_seq;
        if (T->latch) T->n_cmd++;
        return T->latch;
    }
    return 0;
}
static void tc_z80_out(uint16_t p, uint8_t v)
{
    switch (p & 0xff) {
    case 0x00: case 0x01: if (T->ym) ym3526_write(T->ym, p & 1, v); return;
    case 0x02: T->dac[0] = v; T->n_dac++; return;
    case 0x03: T->dac[1] = v; T->n_dac++; return;
    }
}
static uint8_t tc_z80_op(uint16_t a) { return tc_z80_rd(a); }

static const Z80Bus tc_snd_bus = { tc_z80_rd, tc_z80_wr, tc_z80_in, tc_z80_out, tc_z80_op };

static void tc_audio_reset(void)
{
    z80_bus_set(&tc_snd_bus);
    ResetZ80(&T->z);
    T->z.IRequest = INT_NONE; T->z.IAutoReset = 1; T->z.TrapBadOps = 0;
    T->z_resto = 0; T->irq_acc = 0;
    T->dac[0] = T->dac[1] = 0x80;
    T->latch = 0; T->latch_seq = T->latch_seq_letto = 0;
    if (T->ym) ym3526_reset_chip(T->ym);
    tc_filtro_init();
}

static void tc_audio_chunk(void)
{
    float d1[AUD_CHUNK], d2[AUD_CHUNK];
    for (int i = 0; i < AUD_CHUNK; i++) {
        // IRQ periodico `irq0_line_hold`: TENUTO finche' non e' servito
        // ([[feedback_irq_di_livello_non_si_scarta]]).
        T->irq_acc += Z80_CYC_SAMPLE;
        if (T->irq_acc >= Z80_IRQ_CYC) { T->irq_acc -= Z80_IRQ_CYC; T->z.IRequest = INT_RST38; }
        if (T->z.IRequest != INT_NONE && (T->z.IFF & IFF_1)) {
            IntZ80(&T->z, INT_RST38);
            T->n_irq++;
        }
        T->z_resto = ExecZ80(&T->z, Z80_CYC_SAMPLE + T->z_resto);
        d1[i] = tc_filtro(0, (float)((int)T->dac[0] - 128) * 256.0f);
        d2[i] = tc_filtro(1, (float)((int)T->dac[1] - 128) * 256.0f);
    }

    OPLSAMPLE *bufs[2] = { (OPLSAMPLE *)T->ym_buf, (OPLSAMPLE *)T->ym_buf };
    if (T->ym) ym3526_update_one(T->ym, bufs, AUD_CHUNK);
    else       memset(T->ym_buf, 0, AUD_CHUNK * sizeof(int32_t));

    for (int i = 0; i < AUD_CHUNK; i++) {
        const float mix = (float)T->ym_buf[i] * MIX_YM + d1[i] * MIX_D1 + d2[i] * MIX_D2;
        float v = tc_passa_alto(mix) * TC_GAIN;
        int32_t s = (int32_t)v;
        if (s > 32767) s = 32767; else if (s < -32768) s = -32768;
        T->aud_out[i * 2] = T->aud_out[i * 2 + 1] = (int16_t)s;
    }
    audio_pce_write(T->aud_out, AUD_CHUNK);
    // rete di sicurezza: se il task va in ritardo la write smette di bloccare
    // e questo ciclo affamerebbe l'IDLE -> watchdog
    // ([[feedback_task_audio_indietro_watchdog]]).
    if ((++T->aud_respiro & 31) == 0) vTaskDelay(1);
}

// ============================================================ scala + blit
static void tc_scale(void)
{
#if TC_HAS_PPA
    if (T->ppa_ok) {
        esp_cache_msync(T->fb, T->fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};      // ⚠️ SEMPRE azzerata
        op.in.buffer          = T->fb;
        op.in.pic_w           = TC_W;  op.in.pic_h   = TC_H;
        op.in.block_w         = TC_W;  op.in.block_h = TC_H;
        op.in.block_offset_x  = 0;     op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (T->panel_fb != nullptr);
        op.out.buffer         = direct ? T->panel_fb : T->gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : T->gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? TC_OX : 0;
        op.out.block_offset_y = direct ? TC_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = TC_ROT_PPA;
        op.scale_x            = (float)GW / (float)TC_W;    // 3,0625 = 49/16
        op.scale_y            = (float)GH / (float)TC_H;    // 2,625  = 42/16
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(T->ppa, &op) == ESP_OK) {
            T->ppa_direct = direct;
            return;
        }
        T->ppa_ok = false;
    }
#endif
    T->ppa_direct = false;
    if (!T->gamebuf) return;
    const uint32_t xstep = ((uint32_t)TC_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)TC_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = T->fb + (size_t)(((uint32_t)y * ystep) >> 16) * TC_W;
        uint16_t *dst = T->gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void tc_flush(void)
{
    if (T->ppa_direct || !T->gamebuf) return;
    esp_cache_msync(T->gamebuf, T->gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(TC_OX, TC_OY, TC_OX + GW, TC_OY + GH, T->gamebuf);
}

// ⭐ BARRA DEL VOLUME: trascritta da 1943 (stesso pannello, stesso verso). E'
// un elemento del PANNELLO, non del gioco: sta nella banda nera, a filo del
// bordo che il giocatore — col monitor girato — vede in ALTO
// ([[feedback_barra_volume_player_autonomi]]). Si ridisegna solo se cambia.
static void tc_vol_bar_pannello(void)
{
    const bool acceso = bt_vol_mode();
    const int  fill   = acceso ? bt_vol_pct() : -1;
    if (fill == T->vol_ultimo) return;
    T->vol_ultimo = fill;

    uint16_t *p = (uint16_t *)T->panel_fb;
    if (!p) return;

    const int MARG = 16, SPES = 24, LUNG = 525;
    const int fy0 = (LCD_V_RES - LUNG) / 2;
    const int fx1 = LCD_H_RES - 1 - MARG;
    const int fx0 = fx1 - SPES + 1;
    const int riemp = (fill > 0) ? LUNG * fill / 100 : 0;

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

// Ripiego dentro `fb`, per quando il PPA non scrive diretto sul pannello
// (trascritto da c43_vol_bar_fb: col monitor girato la striscia orizzontale che
// vede il giocatore e' una striscia VERTICALE al bordo destro del buffer).
static void tc_vol_bar_fb(void)
{
    if (!bt_vol_mode()) return;
    const int BW = 200, BH = 9;
    const int BX = (TC_H - BW) / 2, BY = 4;
    const int vfill = BW * bt_vol_pct() / 100;
    for (int y = 0; y < BH; y++)
        for (int x = 0; x < BW; x++) {
            const bool bordo = (y < 1 || y >= BH - 1 || x < 1 || x >= BW - 1);
            T->fb[(size_t)(BX + x) * TC_W + (TC_W - 1 - (BY + y))] =
                bordo ? 0xFFFF : (x < vfill ? 0x07E0 : 0x2104);
        }
}

// ---------------------------------------------------------------- testo
static void tc_text_direct(int x, int y, const char *s, uint16_t fg, int SC)
{
    const int n = (int)strlen(s);
    const int W = n * 8 * SC, H = 8 * SC;
    if (W <= 0 || x + W > LCD_H_RES) return;
    uint16_t *buf = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_INTERNAL);
    if (!buf) buf = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_SPIRAM);
    if (!buf) return;
    memset(buf, 0, (size_t)W * H * 2);
    for (int ci = 0; ci < n; ci++) {
        char ch = s[ci];
        if (ch < 0x20 || ch > 0x7E) ch = 0x20;
        const uint8_t *g = FONT8X8[ch - 0x20];
        for (int row = 0; row < 8; row++) {
            const uint8_t bits = g[row];
            for (int col = 0; col < 8; col++) {
                if (!(bits & (1 << col))) continue;
                for (int dy = 0; dy < SC; dy++)
                    for (int dx = 0; dx < SC; dx++)
                        buf[(row * SC + dy) * W + (ci * 8 + col) * SC + dx] = fg;
            }
        }
    }
    lcd.lcd_draw_bitmap(x, y, x + W, y + H, buf);
    heap_caps_free(buf);
}

static void tc_fatal(const char *msg)
{
    lcd.clear_fb_black();
    tc_text_direct(60, 200, TR("TERRA CRESTA - ERRORE", "TERRA CRESTA - ERROR"), 0xF800, 4);
    tc_text_direct(60, 280, msg, 0xFFFF, 2);
    tc_text_direct(60, 340, TR("Lanciare romconv_terracre.py e copiare", "Run romconv_terracre.py and copy"), 0x8C51, 2);
    tc_text_direct(60, 370, TR("la cartella terracre in /terracre/ sulla SD.", "the terracre folder to /terracre/ on the SD."), 0x8C51, 2);
    tc_text_direct(60, 430, TR("FIRE = torna al menu", "FIRE = back to menu"), 0xFFE0, 2);
    uint8_t prev = bt_get_buttons();
    for (;;) {
        const uint8_t b = bt_get_buttons(), e = b & ~prev; prev = b;
        if (e & (B_FIRE | B_START)) break;
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    esp_restart();
}

// ---------------------------------------------------------------- memoria + SD
// ⭐ ORDINE (la ricetta di CABAL, e la lezione di XEVIOUS del 25/09):
//   1. le piccole e calde, con ripiego: ram 16K, fgram 2K, cmap 8,5K,
//      RAM del Z80 4K, copia sprite, palbank;
//   2. l'AUDIO: tabelle dell'OPL (~43K), DMA dell'I2S, stack del task;
//   3. il FRAMEBUFFER (112K) in interna se c'e' il pezzo contiguo;
//   4. la grafica del testo in interna se avanza, il resto in PSRAM.
static void *tc_calloc(size_t n, bool interna)
{
    void *p = interna ? heap_caps_calloc(1, n, MALLOC_CAP_INTERNAL) : nullptr;
    if (!p) p = heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM);
    return p;
}

static bool tc_alloc_piccole(char *err, size_t errlen)
{
    T->ram     = (uint8_t *)tc_calloc(RAM_SIZE, true);
    T->fgram   = (uint8_t *)tc_calloc(FGRAM_SIZE, true);
    T->sprbuf  = (uint8_t *)tc_calloc(SPRRAM_SIZE, true);
    T->cmap    = (uint16_t *)tc_calloc(CMAP_N * 2, true);
    T->palbank = (uint8_t *)tc_calloc(256, true);
    T->sndram  = (uint8_t *)tc_calloc(SNDRAM_SIZE, true);
    T->m68k_jump = tc_calloc(M68K_JUMP_SIZE, false);
    T->m68k_cyc  = tc_calloc(M68K_CYC_SIZE, false);
    if (!T->ram || !T->fgram || !T->sprbuf || !T->cmap || !T->palbank ||
        !T->sndram || !T->m68k_jump || !T->m68k_cyc) {
        snprintf(err, errlen, TR("MEMORIA ESAURITA (RAM)", "OUT OF MEMORY (RAM)")); return false;
    }
    return true;
}

static bool tc_load(char *err, size_t errlen)
{
    if (!sd_mount_ready()) { snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED")); return false; }
    // la grafica del testo (16K, letta a ogni carattere) in interna se avanza
    // un margine: e' l'unica delle tre abbastanza piccola da valerne la pena
    const bool fg_int = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) > FG_SIZE + 48 * 1024;
    struct { const char *path; uint8_t **buf; size_t len; bool interna; } F[] = {
        { "/sdcard/terracre/code.bin",    &T->prg,     ROM_SIZE, false },
        { "/sdcard/terracre/snd.bin",     &T->snd_rom, SND_SIZE, false },
        { "/sdcard/terracre/fg.bin",      &T->gfx_fg,  FG_SIZE,  fg_int },
        { "/sdcard/terracre/bg.bin",      &T->gfx_bg,  BG_SIZE,  false },
        { "/sdcard/terracre/spr.bin",     &T->gfx_spr, SPR_SIZE, false },
    };
    for (auto &f : F) {
        *f.buf = (uint8_t *)tc_calloc(f.len, f.interna);
        if (!*f.buf) { snprintf(err, errlen, TR("PSRAM ESAURITA", "PSRAM FULL")); return false; }
        if (sd_read_exact(f.path, *f.buf, f.len) != f.len) {
            snprintf(err, errlen, TR("MANCA/ERRATO %s", "MISSING/BAD %s"), f.path); return false;
        }
        vTaskDelay(1);
    }
    if (sd_read_exact("/sdcard/terracre/cmap.bin", (uint8_t *)T->cmap, CMAP_N * 2) != CMAP_N * 2) {
        snprintf(err, errlen, TR("MANCA/ERRATO /sdcard/terracre/cmap.bin", "MISSING/BAD /sdcard/terracre/cmap.bin")); return false;
    }
    if (sd_read_exact("/sdcard/terracre/palbank.bin", T->palbank, 256) != 256) {
        snprintf(err, errlen, TR("MANCA/ERRATO /sdcard/terracre/palbank.bin", "MISSING/BAD /sdcard/terracre/palbank.bin")); return false;
    }
    return true;
}

// ---------------------------------------------------------------- ingressi
// INPUT_PORTS_START(terracre), tutti ATTIVI BASSI. I bit non dichiarati di una
// porta leggono 0: P1/P2 hanno solo il byte basso, SYSTEM solo quello alto.
//   P1 (0x024000): b0 SU, b1 GIU', b2 SINISTRA, b3 DESTRA, b4 BUTTON1, b5 BUTTON2
//   SYSTEM (0x024004): 0x0100 START1, 0x0200 START2, 0x0400 COIN1, 0x0800 COIN2
static void tc_read_inputs(void)
{
    const uint8_t b = bt_get_buttons();
    uint16_t p1 = 0x00FF, sys = 0xFF00;
    if (b & B_UP)    p1 &= (uint16_t)~0x01;
    if (b & B_DOWN)  p1 &= (uint16_t)~0x02;
    if (b & B_LEFT)  p1 &= (uint16_t)~0x04;
    if (b & B_RIGHT) p1 &= (uint16_t)~0x08;
    if (b & B_FIRE)  p1 &= (uint16_t)~0x10;
    if (b & B_EXTRA) p1 &= (uint16_t)~0x20;
    if (b & B_START) sys &= (uint16_t)~0x0100;
    if (b & B_COIN)  sys &= (uint16_t)~0x0400;
    T->in_p1 = p1; T->in_sys = sys;
}

// ============================================================ esecuzione CPU
// Il quadro si spezza al VBLANK, dove MAME fa due cose nello stesso istante:
// copia la sprite RAM nel buffer (`vblank_copy_rising`) e chiama
// `screen_update` con la VRAM di quel momento. Poi alza l'IRQ 1 e il 68000
// passa il vblank a preparare il quadro dopo.
// ⭐ E' lo stesso taglio che ha chiuso il lampeggio di VIEW POINT e OPERATION
// WOLF: disegnare a fine quadro fotograferebbe la VRAM a meta' riscrittura.
static void tc_run_visibile(void)
{
    const int per = CYC_VISIBLE / TC_FETTE;
    for (int i = 0; i < TC_FETTE; i++) m68k_execute(per);
}

static void tc_vblank_inizio(void)
{
    memcpy(T->sprbuf, T->ram, SPRRAM_SIZE);     // BUFFERED_SPRITERAM16
}

static void tc_run_vblank(void)
{
    m68k_set_irq(1);
    m68k_execute(CYC_VBLANK);
}

// ============================================================ task
static void tc_audio_task(void *arg)
{
    (void)arg;
    audio_pce_begin();                 // idempotente: gia' aperto da tc_task
    for (;;) {
        if (!T->audio_ok) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }
        tc_audio_chunk();
    }
}

static void tc_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };

    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    T->fb_sz = ALIGN_UP((size_t)TC_W * TC_H * 2, 128);
    T->gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);
    T->vol_ultimo = -2;
    T->dsw = 0xFFDF;       // vite 3, bonus 20k/60k, demo sounds ON, cabinato
                           // UPRIGHT (0x0020 = 0), 1C/1C, 1C/3C, facile, flip OFF,
                           // i due trucchi OFF — i default di INPUT_PORTS_START
    T->in_p1 = T->in_p2 = 0x00FF; T->in_sys = 0xFF00;

    lcd.clear_fb_black();
    // scritta di caricamento unica per tutti i giochi ARCADE, centrata
    tc_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                   TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    // 1. le piccole e calde
    if (!tc_alloc_piccole(err, sizeof(err))) tc_fatal(err);

    // 2. l'AUDIO, prima del framebuffer ([[feedback_audio_muto_e_ram_interna]])
    //    e con lo stack PRENOTATO ([[feedback_stack_task_prenotato_per_primo]]).
    audio_pce_begin();
    T->ym_buf  = (int32_t *)tc_calloc(AUD_CHUNK * sizeof(int32_t), true);
    T->aud_out = (int16_t *)tc_calloc(AUD_CHUNK * 2 * sizeof(int16_t), true);
    T->ym      = ym3526_init(YM_CLOCK, AUD_RATE);
    StackType_t  *aud_stack = (StackType_t *)heap_caps_malloc(TC_AUD_STACK, MALLOC_CAP_INTERNAL);
    StaticTask_t *aud_tcb   = (StaticTask_t *)heap_caps_malloc(sizeof(StaticTask_t), MALLOC_CAP_INTERNAL);

    // 3. il FRAMEBUFFER: interno se c'e' il pezzo CONTIGUO (il totale libero
    //    non basta: [[m68k_ottimizzazioni_cabinatone]] punto 4)
    if (heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) > T->fb_sz + 32 * 1024)
        T->fb = (uint16_t *)heap_caps_aligned_alloc(128, T->fb_sz, MALLOC_CAP_INTERNAL);
    T->fb_interno = (T->fb != nullptr);
    if (!T->fb) T->fb = (uint16_t *)heap_caps_aligned_alloc(128, T->fb_sz, MALLOC_CAP_SPIRAM);
    T->gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, T->gb_sz, MALLOC_CAP_SPIRAM);
    if (!T->fb) tc_fatal(TR("MEMORIA ESAURITA (framebuffer)", "OUT OF MEMORY (framebuffer)"));
    memset(T->fb, 0, T->fb_sz);
    if (T->gamebuf) memset(T->gamebuf, 0, T->gb_sz);

    // 4. ROM e grafica dalla SD
    if (!tc_load(err, sizeof(err))) tc_fatal(err);

#if TC_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    T->ppa_ok = (ppa_register_client(&pc, &T->ppa) == ESP_OK);
    T->panel_fb = lcd.get_frame_buffer();
#endif

    // Z80 + chip, poi il task audio (legge la ROM: si crea DOPO il caricamento)
    tc_audio_reset();
    bool audio_su = false;
    if (T->ym && T->ym_buf && T->aud_out) {
        T->audio_ok = true;
#if configSUPPORT_STATIC_ALLOCATION
        if (aud_stack && aud_tcb)
            audio_su = (xTaskCreateStaticPinnedToCore(tc_audio_task, "tc_audio", TC_AUD_STACK,
                                                      nullptr, 5, aud_stack, aud_tcb, 0) != nullptr);
#endif
        if (!audio_su) {
            if (aud_stack) { heap_caps_free(aud_stack); aud_stack = nullptr; }
            if (aud_tcb)   { heap_caps_free(aud_tcb);   aud_tcb   = nullptr; }
            audio_su = (xTaskCreatePinnedToCore(tc_audio_task, "tc_audio", TC_AUD_STACK,
                                                nullptr, 5, nullptr, 0) == pdPASS);
        }
        if (!audio_su) T->audio_ok = false;
    }
    // ⭐ rete di sicurezza permanente: se l'audio non parte lo si DICE, con i
    // due numeri che separano «finita» da «frammentata».
    if (!audio_su) {
        char r[48];
        snprintf(r, sizeof r, "AUDIO KO  INT %uK  MAX %uK",
                 (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                 (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
        tc_text_direct((LCD_H_RES - (int)strlen(r) * 8 * 3) / 2, LCD_V_RES / 2 + 80,
                       r, 0xF800, 3);
        vTaskDelay(pdMS_TO_TICKS(3000));
    }

    // ⚠️ m68k_set_tables() PRIMA di m68k_init(): la tabella dei salti e'
    // allocata da noi ([[feedback_init_una_volta_sola_vs_rientro]]).
    m68k_bus_set(&TC_BUS);
    m68k_set_tables(T->m68k_jump, T->m68k_cyc);
    m68k_init();
    m68k_set_cpu_type(M68K_CPU_TYPE_68000);
    m68k_pulse_reset();

    bt_input_begin();
    lcd.clear_fb_black();

    uint32_t fcount = 0;
    int64_t  start_held_since = 0;

    for (;;) {
        const int64_t t0 = esp_timer_get_time();

        tc_read_inputs();
        tc_run_visibile();
        tc_vblank_inizio();
        tc_render();
        tc_run_vblank();
        if (!T->panel_fb) tc_vol_bar_fb();      // ripiego: nessun pannello diretto
        tc_scale();
        tc_flush();
        if (T->panel_fb) tc_vol_bar_pannello(); // barra nella banda nera
        fcount++;

        // USCITA: START TENUTO 3 SECONDI
        if (bt_get_buttons() & B_START) {
            if (!start_held_since) start_held_since = esp_timer_get_time();
            else if (esp_timer_get_time() - start_held_since >= 3000000) break;
        } else start_held_since = 0;

        const int64_t due = t0 + FRAME_US;
        int64_t left = due - esp_timer_get_time();
        if (left > 2000) vTaskDelay(pdMS_TO_TICKS((left - 1000) / 1000));
        while (esp_timer_get_time() < due) { /* rifinitura */ }
        if ((fcount & 63) == 0) vTaskDelay(1);   // respiro per il watchdog
    }

    lcd.clear_fb_black();
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

void terracre_start(void)
{
    T = (TcStato *)heap_caps_calloc(1, sizeof(TcStato), MALLOC_CAP_INTERNAL);
    if (!T) T = (TcStato *)heap_caps_calloc(1, sizeof(TcStato), MALLOC_CAP_SPIRAM);
    if (!T) esp_restart();
    // stack generoso: ym3526_update_one e i blitter annidati
    xTaskCreatePinnedToCore(tc_task, "terracre", 16384, nullptr, 5, nullptr, 1);
}

// ============================================================================
// bombbee.cpp — BOMB BEE (Namco 1979) sul CABINATONE, set «bombbee».
//
// ⭐⭐ L'EMULAZIONE e' la trascrizione di quella che gira su SPINNERINO PLUS
// (`BACKUP SPINNERINO PLUS\SPINNERINO\machines\bombbee\`)
// ([[feedback_porta_non_riprogettare]]). Cambiano le tre cose che l'ambiente
// impone — geometria, audio e ingressi — piu' **una scelta in piu'**, dichiarata
// sotto: qui il quadro si vede INTERO.
//
// L'hardware, letto in `src/mame/namco/warpwarp.cpp` e `warpwarp_v.cpp`:
//   I8080(config, m_maincpu, MASTER_CLOCK/9);                   // 2,048 MHz
//   screen.set_raw(MASTER_CLOCK/3, 384, 0, 272, 264, 0, 224);   // 272x224 da 0
//   PALETTE(config, m_palette, FUNC(warpwarp_state::warpwarp_palette), 2*256+1);
//   WARPWARP_SOUND(config, m_warpwarp_sound, MASTER_CLOCK);
//   m_latch->q_out_cb<6>().set(FUNC(warpwarp_state::ball_on_w));
//   m_latch->q_out_cb<7>().set(FUNC(warpwarp_state::flip_screen_set));
//   GAME( 1979, bombbee, 0, bombbee, bombbee, ..., ROT90, "Namco", "Bomb Bee" )
//
// ============================================================================
// ⛔⛔⛔ LA PARITA' 8080 — senza, la pallina si impunta
// ============================================================================
// L'8080 mette nel bit P/V la PARITA' del risultato, lo Z80 l'OVERFLOW. Il
// programma di Bomb Bee usa ~25 salti JPE/JPO per la fisica del rimbalzo: con
// il comportamento Z80 la pallina entrava in un ciclo infinito su un bumper.
// `Z80_i8080 = 1` lo accende per questo gioco e basta (default 0 = tutti gli
// altri giochi bit-identici). Vedi il blocco in cima a Z80.c.
//
// ============================================================================
// ⭐ IL QUADRO E' INTERO: 272 colonne, non 256
// ============================================================================
// Il porting SPINNERINO mappa solo le 32 colonne centrali sui suoi 256 pixel e
// lascia FUORI le due colonne laterali — quelle del PUNTEGGIO — con tanto di
// nota «[da rivedere Fase 3]». Su questa console non serve tagliare: il
// framebuffer e' nostro e il PPA scala quello che gli si da'. Quindi qui il
// quadro e' **272x224**, cioe' tutto quello che la scheda produce.
//
// ============================================================================
// ⛔ IL RITMO DELL'AUDIO: una costante, e si ritocca
// ============================================================================
// La sintesi Namco gira a 192 kHz e SPINNERINO la scende a **24 kHz** con otto
// passi per campione. Qui l'I2S e' a **32** ([[feedback_adattare_il_ritmo_non_le_costanti]]):
// le costanti che dipendono dal ritmo sono **UNA SOLA** (il numero di passi),
// quindi si ritocca invece di ricampionare — e si scrive come FORMULA,
// `192000 / AUD_RATE`, cosi' resta giusta a qualunque rate.
// ⭐ I decadimenti (`s_dec`/`m_dec`) NON si toccano: sono per passo a 192 kHz,
//   non per campione d'uscita.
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
  #define BB_HAS_PPA 1
#else
  #define BB_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "font8x8.h"
#include "audio_pce.h"
#include "ec11_mcp.h"
#include "sd_rom.h"
#include "bombbee.h"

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
// 272x224 visibili **dalla riga 0** (`set_raw(...,264, 0, 224)`), tilemap
// 34x28 caratteri 8x8. ROT90 -> PPA 180, come Goindol e Arkanoid.
//
// ⭐ Le scale: il tubo e' 4:3 e sta girato, quindi il giocatore deve vedere un
//   **3:4** con 224 campioni in larghezza e 272 in altezza. Servono multipli di
//   1/16 con `(224 b)/(272 a) = 3/4`, cioe' `56 b = 51 a`: la soluzione esatta
//   (a=56, b=51) darebbe 714 px di altezza e NON ci sta nei 600 del pannello.
//   La coppia migliore che ci sta e' **a = 46, b = 42** -> 782 x 588, rapporto
//   0,752 contro 0,750: **0,3% di scarto**, invisibile.
// ⚠️ E' la stessa domanda di MotoRace — *quanti campioni ci stanno nei 4:3 del
//   tubo?* — e la risposta NON e' la stessa di Gigas, che ha 256 colonne e non
//   272 ([[feedback_costante_del_primo_caso]]).
#define BB_W    272
#define BB_H    224
#define BB_ROWS  28
#define BB_COLS  34

#define BB_ROT_PPA PPA_SRM_ROTATION_ANGLE_180
#define GW    782                    // 272 x 2,875  (46/16)
#define GH    588                    // 224 x 2,625  (42/16)
#define BB_OX ((LCD_H_RES - GW) / 2)
#define BB_OY ((LCD_V_RES - GH) / 2)

#define FRAME_US 16667

// ── Memoria emulata ──
//   0x0000 RAM di lavoro  $2000-$23FF  1 KB
//   0x0400 VRAM           $4000-$47FF  2 KB  (0x400 tile + 0x400 colore)
#define BB_MEM_RAM   0x0000
#define BB_MEM_VRAM  0x0400
#define BB_MEM_SIZE  0x0C00

#define BB_PROG_SZ 0x2000
#define BB_GFX_SZ  0x0800

// 8080 a 2,048 MHz. Il porting sorgente conta ISTRUZIONI (5200 per quadro) e
// quel numero e' stato tarato sul cabinato: si trascrive invece di rifarlo
// ([[feedback_porta_non_riprogettare]]).
#define BB_INST_PER_FRAME 5200
// Velocita' di gioco: 60 = nativa. 62 = ~+3%, il valore che l'utente ha scelto
// provando il gioco sull'altro cabinato. E' un fattore COSTANTE: alza sia la
// velocita' iniziale sia quella di punta, come fa l'originale accelerando.
#define BB_SPEED_TICKS    62
// Sensibilita' del paddle attorno al centro: 100 = nativo, 118 = +18%.
#define BB_PADDLE_GAIN    118

// ---------------------------------------------------------------- stato
static Z80       cpu;
static uint8_t  *memory = nullptr;
static uint8_t  *rom    = nullptr;     // PSRAM, 8 KB
static uint8_t  *gfx    = nullptr;     // PSRAM, 2 KB
static uint16_t  color_lut[256];       // la tavolozza, calcolata all'avvio

static uint16_t *fb      = nullptr;
static uint16_t *gamebuf = nullptr;
static size_t    fb_sz = 0, gb_sz = 0;
static void     *panel_fb = nullptr;
#if BB_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
static bool      ppa_ok = false;
#endif
static bool      ppa_direct = false;

static uint8_t   ball_h = 0, ball_v = 0, ball_on = 0, flip_screen = 0;
static uint8_t   dsw1 = 0x13;
static uint8_t   paddle_pos = 128;     // 0..255, ASSOLUTO (non un dial)
static uint8_t   sndreg[5] = {0};      // [0]=sound [1]=music1 [2]=music2 [3][4]=trigger

static void bb_text_direct(int x, int y, const char *s, uint16_t fg, int SC);

// ============================================================ dati dalla SD
static bool bb_carica_sd(char *err, size_t errlen)
{
    if (!sd_mount_ready()) { snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED")); return false; }

    rom = (uint8_t *)heap_caps_malloc(BB_PROG_SZ, MALLOC_CAP_INTERNAL);
    if (!rom) rom = (uint8_t *)heap_caps_malloc(BB_PROG_SZ, MALLOC_CAP_SPIRAM);
    gfx = (uint8_t *)heap_caps_malloc(BB_GFX_SZ, MALLOC_CAP_INTERNAL);
    if (!gfx) gfx = (uint8_t *)heap_caps_malloc(BB_GFX_SZ, MALLOC_CAP_SPIRAM);
    if (!rom || !gfx) { snprintf(err, errlen, TR("RAM ESAURITA", "RAM FULL")); return false; }

    // ⭐ Dieci kilobyte in tutto: stanno in RAM INTERNA senza togliere niente a
    //   nessuno, e sono i due blocchi piu' letti del gioco (ogni fetch e ogni
    //   pixel) — e' il caso da manuale di [[feedback_ottimizzare_contando_accessi]].
    if (sd_read_exact("/sdcard/bombbee/prog.bin", rom, BB_PROG_SZ) != BB_PROG_SZ) {
        snprintf(err, errlen, TR("MANCA/ERRATO prog.bin", "MISSING/BAD prog.bin")); return false;
    }
    if (sd_read_exact("/sdcard/bombbee/gfx.bin", gfx, BB_GFX_SZ) != BB_GFX_SZ) {
        snprintf(err, errlen, TR("MANCA/ERRATO gfx.bin", "MISSING/BAD gfx.bin")); return false;
    }
    return true;
}

// ---- la tavolozza: NESSUNA PROM, e' una rete di resistori ------------------
//   static constexpr int resistances_tiles_rg[] = { 1600, 820, 390 };
//   static constexpr int resistances_tiles_b[]  = { 820, 390 };
//   compute_resistor_weights(0, 0xff, -1.0, 3, rg, ..., 2, b, ...);
// Con `scaler = -1` MAME normalizza da solo perche' il massimo valga 255,
// quindi i pesi sono le CONDUTTANZE (1/R) normalizzate sulla loro somma.
// ⛔ Colori NATIVI: il pannello DSI li vuole cosi'. L'header di SPINNERINO e'
//   byte-swapped perche' quel progetto ha un display SPI — trappola gia' pagata
//   su 1942, Bomb Jack, Burnin' Rubber, Nibbler, Arkanoid e Gigas.
static void bb_build_palette(void)
{
    const double s_rg = 1.0 / 1600 + 1.0 / 820 + 1.0 / 390;
    const double w0 = (1.0 / 1600) / s_rg, w1 = (1.0 / 820) / s_rg, w2 = (1.0 / 390) / s_rg;
    const double s_b = 1.0 / 820 + 1.0 / 390;
    const double b0 = (1.0 / 820) / s_b, b1 = (1.0 / 390) / s_b;
    for (int i = 0; i < 256; i++) {
        const int r = (int)(255.0 * (w0 * ((i >> 0) & 1) + w1 * ((i >> 1) & 1)
                                   + w2 * ((i >> 2) & 1)) + 0.5);
        const int g = (int)(255.0 * (w0 * ((i >> 3) & 1) + w1 * ((i >> 4) & 1)
                                   + w2 * ((i >> 5) & 1)) + 0.5);
        const int b = (int)(255.0 * (b0 * ((i >> 6) & 1) + b1 * ((i >> 7) & 1)) + 0.5);
        color_lut[i] = (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
    }
}

// ============================================================ audio: Namco custom
// Port di `namco/warpwarp_a.cpp`: due segnali sommati, la MUSICA (un contatore
// mascherato) e il SUONO (toni e rumore), tutti e due con un decadimento
// esponenziale. La sintesi interna gira a 192 kHz e si scende al rate dell'I2S.
//
// ⭐ IL NUMERO DI PASSI E' UNA FORMULA, non un numero: `192000 / AUD_RATE` fa
//   **6** a 32 kHz (erano 8 a 24 kHz su SPINNERINO). Scritto cosi' resta giusto
//   se un giorno cambia il rate ([[feedback_costante_del_primo_caso]]).
#define AUD_RATE       PCE_SAMPLERATE      // 32000
#define AUD_CHUNK      64
#define BB_CLK16H      192000              // clock/3/2/16, il ritmo del chip
#define BB_PASSI       (BB_CLK16H / AUD_RATE)
#define BB_CLK1V       8000                // clock/3/2/384

static int16_t *aud_out = nullptr;
static bool     audio_ok = false;
static int16_t  bb_decay[256];

static void bb_audio_block(void)
{
    static uint8_t  s_latch = 0;
    static int32_t  s_vol = 0, m_vol = 0;
    static int32_t  s_vfrac = 0, m_vfrac = 0;
    static int      s_dec = 178, m_dec = 57;     // milli per passo a 192 kHz
    static uint16_t noise = 0;
    static int32_t  mcarry = 0, vcarry = 0;
    static uint32_t mcount = 0, vcount = 0;
    static int16_t  s_sig = 0, m_sig = 0;

    // gli inneschi dell'inviluppo, messi dal bus quando il gioco scrive
    if (sndreg[3]) {
        s_latch = sndreg[0] & 0x0F;
        s_vol = 0x7FFF; noise = 0;
        s_dec = (s_latch & 8) ? 178 : 89;
        sndreg[3] = 0;
    }
    if (sndreg[4]) {
        m_vol = 0x7FFF;
        m_dec = (sndreg[2] & 0x10) ? 178 : 57;
        sndreg[4] = 0;
    }
    const uint8_t m1 = sndreg[1] & 0x3F;
    const uint8_t m2 = sndreg[2] & 0x3F;

    for (int i = 0; i < AUD_CHUNK; i++) {
        for (int k = 0; k < BB_PASSI; k++) {
            const int16_t damp_m = bb_decay[m_vol >> 7];
            const int16_t damp_s = bb_decay[s_vol >> 7];

            // ---- musica: contatore a BB_CLK16H/(4*(64-m1)) ----
            mcarry -= BB_CLK16H / (4 * (64 - m1));
            while (mcarry < 0) {
                mcarry += BB_CLK16H;
                mcount++;
                bool on = (mcount & ~m2 & 15) != 0;
                if ((m2 & 32) && (noise & 0x8000)) on = true;
                m_sig = on ? damp_m : (int16_t)-damp_m;
            }

            // ---- suono e rumore: clock 1V = 8 kHz ----
            vcarry -= BB_CLK1V;
            while (vcarry < 0) {
                vcarry += BB_CLK16H;
                vcount++;
                if ((vcount & 3) == 2) {          // LFSR: bit0 = bit0 ^ !bit10
                    if ((noise & 1) == ((noise >> 10) & 1)) noise = (uint16_t)((noise << 1) | 1);
                    else                                    noise = (uint16_t)(noise << 1);
                }
                bool on;
                switch (s_latch & 7) {
                    case 0: on = vcount & 0x04; break;
                    case 1: on = vcount & 0x08; break;
                    case 2: on = vcount & 0x10; break;
                    case 3: on = vcount & 0x20; break;
                    case 4: on = !(vcount & 0x01) && !(vcount & 0x10); break;
                    case 5: on = !(vcount & 0x02) && !(vcount & 0x20); break;
                    case 6: on = !(vcount & 0x04) && !(vcount & 0x40); break;
                    default: on = (noise & 0x8000) != 0; break;
                }
                s_sig = on ? damp_s : (int16_t)-damp_s;
            }

            if (s_vol > 0) { s_vfrac += s_dec; while (s_vfrac >= 1000) { s_vfrac -= 1000; if (s_vol > 0) s_vol--; } }
            if (m_vol > 0) { m_vfrac += m_dec; while (m_vfrac >= 1000) { m_vfrac -= 1000; if (m_vol > 0) m_vol--; } }
        }
        // ⭐ Il segnale nativo e' piccolo (±300 al massimo): si alza di 32 volte
        //    per usare la dinamica dell'I2S, restando lontani dalla tosatura.
        int32_t v = (int32_t)(s_sig + m_sig) * 32;
        if (v >  32767) v =  32767;
        if (v < -32768) v = -32768;
        aud_out[i * 2] = aud_out[i * 2 + 1] = (int16_t)v;
    }
    audio_pce_write(aud_out, AUD_CHUNK);
}

static void bb_audio_init(void)
{
    aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!aud_out) return;
    // ampiezza bipolare ~±150, decadimento esponenziale come `m_decay[]` di MAME
    for (int i = 0; i < 256; i++)
        bb_decay[i] = (int16_t)(150.0 / exp((255 - i) / 32.0) + 0.5);
    audio_pce_begin();
    audio_ok = true;
}

static void bb_audio_task(void *arg) { (void)arg; for (;;) bb_audio_block(); }

// ============================================================ bus dell'8080
// ⚠️ L'I/O e' TUTTO mappato in memoria (`bombbee_map`): non esistono IN/OUT.
static uint8_t bb_rd(uint16_t a)
{
    if (a < 0x2000) return rom[a];
    if (a >= 0x2000 && a < 0x2400) return memory[BB_MEM_RAM + (a - 0x2000)];
    if (a >= 0x4000 && a < 0x4800) return memory[BB_MEM_VRAM + (a - 0x4000)];
    if (a >= 0x4800 && a < 0x5000) return gfx[a - 0x4800];
    if (a >= 0x6000 && a < 0x6010) {
        // `warpwarp_sw_r`: torna il BIT (a & 7) di IN0, non il byte. Attivo basso.
        uint8_t in0 = 0xFF;                       // bit 6 = 1 -> upright
        const uint8_t k = bt_get_buttons();
        if (k & B_COIN)  in0 &= ~0x01;
        if (k & B_START) in0 &= ~0x04;
        if (k & B_FIRE)  in0 &= ~0x10;            // servizio / lancio della palla
        return (uint8_t)((in0 >> (a & 7)) & 1);
    }
    if (a >= 0x6010 && a < 0x6020) {
        // `warpwarp_vol_r`: il paddle, su tutto il byte.
        // Da $14 a $AC e AL CONTRARIO (PORT_REVERSE nel driver).
        const int lo = 0x14, hi = 0xAC;
        int p = (int)paddle_pos - 128;
        p = (p * BB_PADDLE_GAIN) / 100;
        p += 128;
        if (p < 0) p = 0;
        if (p > 255) p = 255;
        int v = lo + (p * (hi - lo)) / 255;
        v = hi - (v - lo);
        if (v < lo) v = lo;
        if (v > hi) v = hi;
        return (uint8_t)v;
    }
    if (a >= 0x6020 && a < 0x6030) return (uint8_t)((dsw1 >> (a & 7)) & 1);
    return 0xFF;
}

static uint8_t bb_op(uint16_t a) { return bb_rd(a); }

static void bb_wr(uint16_t a, uint8_t v)
{
    if (a >= 0x2000 && a < 0x2400) { memory[BB_MEM_RAM + (a - 0x2000)] = v; return; }
    if (a >= 0x4000 && a < 0x4800) { memory[BB_MEM_VRAM + (a - 0x4000)] = v; return; }
    if (a >= 0x6000 && a < 0x6010) {               // `warpwarp_out0_w`
        switch (a & 3) {
            case 0: ball_h = v; break;
            case 1: ball_v = v; break;
            case 2: sndreg[0] = v; sndreg[3] = 1; break;   // suono + innesco
            case 3: break;                                  // watchdog
        }
        return;
    }
    if (a >= 0x6010 && a < 0x6020) { sndreg[1] = v; return; }               // musica 1
    if (a >= 0x6020 && a < 0x6030) { sndreg[2] = v; sndreg[4] = 1; return; } // musica 2 + innesco
    if (a >= 0x6030 && a < 0x6040) {               // latch LS259 (bit 0 = dato)
        const int n = a & 7;                        // ⚠️ `.mirror(0x0008)`
        const uint8_t bit = v & 1;
        if      (n == 6) ball_on = bit;
        else if (n == 7) flip_screen = bit;
        return;
    }
}

static uint8_t bb_in(uint16_t p)             { (void)p; return 0xFF; }
static void    bb_out(uint16_t p, uint8_t v) { (void)p; (void)v; }

static const Z80Bus BB_BUS = { bb_rd, bb_wr, bb_in, bb_out, bb_op };

// ============================================================ disegno
// La tilemap e' 34x28 dentro una VRAM 32x32, con questa mappatura
// (`TILEMAP_MAPPER_MEMBER(warpwarp_state::tilemap_scan)`, verbatim):
//     row += 2; col--;
//     if (col & 0x20) return row + ((col & 1) << 5);
//     else            return col + (row << 5);
// cioe' le colonne 0 e 33 sono le due strisce laterali del PUNTEGGIO e le
// colonne 1..32 il campo di gioco.
static inline int bb_scan(int col, int row)
{
    row += 2;
    const int c = col - 1;
    if (c & 0x20) return (row + ((c & 1) << 5)) & 0x3FF;
    return (c + (row << 5)) & 0x3FF;
}

static void bb_render(void)
{
    const uint8_t *vtile = memory + BB_MEM_VRAM;
    const uint8_t *vcol  = memory + BB_MEM_VRAM + 0x400;

    memset(fb, 0, (size_t)BB_W * BB_H * 2);        // il fondo e' NERO

    // La palla: `x = 264 - ball_h`, `y = 240 - ball_v`, un quadrato 4x4
    // disegnato **verso l'alto e verso sinistra** (`x-j`, `y-i` con i,j da 4 a 1).
    const int bx = 264 - ball_h;
    const int by = 240 - ball_v;

    for (int y = 0; y < BB_H; y++) {
        const int trow = y >> 3;
        const int py   = y & 7;
        uint16_t *dst = fb + (size_t)y * BB_W;
        const bool riga_palla = ball_on && y >= by - 4 && y <= by - 1;

        int last_tcol = -1;
        uint16_t colore = 0;
        uint8_t  bits = 0;

        for (int x = 0; x < BB_W; x++) {
            const int tcol = x >> 3;
            const int px   = x & 7;
            if (tcol != last_tcol) {
                const int off = bb_scan(tcol, trow);
                const uint8_t code = vtile[off];
                bits   = gfx[((code << 3) + py) & (BB_GFX_SZ - 1)];
                colore = color_lut[vcol[off]];
                last_tcol = tcol;
            }
            if (bits & (0x80 >> px)) dst[x] = colore;
            if (riga_palla && x >= bx - 4 && x <= bx - 1) dst[x] = 0xFFFF;
        }
    }

    // Il flip (bit 7 del latch) ribalta l'intero quadro: in cocktail e' il
    // secondo giocatore. Col DSW di fabbrica resta spento.
    if (flip_screen) {
        uint16_t *a = fb, *b = fb + (size_t)BB_W * BB_H - 1;
        while (a < b) { const uint16_t t = *a; *a++ = *b; *b-- = t; }
    }
}

// ============================================================ barra del volume
static void bb_vol_bar_pannello(void)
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

// ============================================================ scala + blit
static void bb_scale(void)
{
#if BB_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};
        op.in.buffer          = fb;
        op.in.pic_w           = BB_W; op.in.pic_h   = BB_H;
        op.in.block_w         = BB_W; op.in.block_h = BB_H;
        op.in.block_offset_x  = 0;    op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? BB_OX : 0;
        op.out.block_offset_y = direct ? BB_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = BB_ROT_PPA;
        op.scale_x            = (float)GW / (float)BB_W;   // 782/272 = 2,875
        op.scale_y            = (float)GH / (float)BB_H;   // 588/224 = 2,625
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) { ppa_direct = direct; return; }
        ppa_ok = false;
    }
#endif
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)BB_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)BB_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)y * ystep) >> 16) * BB_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void bb_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(BB_OX, BB_OY, BB_OX + GW, BB_OY + GH, gamebuf);
}

// ============================================================ esecuzione CPU
// ⭐ IL PADDLE E' ASSOLUTO, non un dial come Gigas e Goindol: il gioco legge una
// POSIZIONE e la racchetta ci va. Quindi qui si TOSA a 0..255, che e' il
// contrario di quello che serve a un dial ([[spinnerino_paddle_dial_vs_clamp]]).
#define BB_PADDLE_PASSO 3            // gamepad: unita' per quadro per tasto

static void bb_paddle_aggiorna(void)
{
    int d = 0;
    const uint8_t k = bt_get_buttons();
    if (k & B_LEFT)  d -= BB_PADDLE_PASSO;
    if (k & B_RIGHT) d += BB_PADDLE_PASSO;

    static bool    avviato = false;
    static int32_t prec    = 0;
    const int32_t  ora     = ec11_conteggio();
    if (!avviato) { prec = ora; avviato = true; }
    static const int p16 = ec11_passo16(EC11_BASE16);
    static int32_t resto16 = 0;
    const int32_t tot16 = (int32_t)(ora - prec) * p16 + resto16;
    const int de = (int)(tot16 / 16);
    resto16 = tot16 - (int32_t)de * 16;
    prec = ora;
    d += de;

    int p = (int)paddle_pos + d;
    if (p < 0) p = 0;
    if (p > 255) p = 255;
    paddle_pos = (uint8_t)p;
}

// ⛔⛔ L'IRQ di vblank e' **gated da ball_on** e va TENUTO per tutto il quadro,
// non consegnato a fine quadro: Bomb Bee passa quasi tutto il tempo con gli
// interrupt disabilitati (DI + ritardi), quindi con il modello «uno alla fine»
// ne perderebbe quasi tutti — misurato sul sorgente: 6 vblank su 600 contro
// 522 su 600. Senza il tick la display-list non si costruisce: schermo fermo e
// gettone ignorato. E' [[feedback_irq_di_livello_non_si_scarta]] in una forma
// che sembra un blocco invece che una lentezza.
static void bb_run_frame(void)
{
    bb_paddle_aggiorna();

    static int speed_acc = 0;
    speed_acc += BB_SPEED_TICKS;
    int ticks = 0;
    while (speed_acc >= 60) { speed_acc -= 60; ticks++; }
    if (ticks < 1) ticks = 1;

    for (int t = 0; t < ticks; t++) {
        bool pending = (ball_on != 0);
        for (int i = 0; i < BB_INST_PER_FRAME; i++) {
            if (pending && (cpu.IFF & IFF_1)) { IntZ80(&cpu, INT_RST38); pending = false; }
            StepZ80(&cpu);
        }
    }
}

// ============================================================ testo/errori
static void bb_text_direct(int x, int y, const char *s, uint16_t fg, int SC)
{
    const int n = (int)strlen(s);
    const int W = n * 8 * SC, H = 8 * SC;
    if (W <= 0 || W > LCD_H_RES) return;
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

// ============================================================ task
// ⭐ IL CONTO DELLA RAM INTERNA ([[feedback_audio_muto_e_ram_interna]]):
//     stack di questo task            16.384
//     stack del task audio             4.096
//     memory[] + ROM + grafica        13.312
//     aud_out + tavolozza + decay      1.280
//     fb (272x224x2)                 121.856   <- ripiego in PSRAM
//     ------------------------------------------
//                                    156.928 byte su ~305.000
// ⚠️ I 122 KB del framebuffer sono appena sopra i 120 del confine misurato su
// POPEYE: ci stanno, ma sono i piu' grossi di questi cinque giochi.
static void bb_task(void *arg)
{
    (void)arg;
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)BB_W * BB_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();
    // scritta di caricamento unica per tutti i giochi ARCADE, centrata:
    // "LOADING...SD" = 12 caratteri x 8 px x scala 6 = 576 px di larghezza
    // ⛔ Centrata sul PANNELLO (LCD_H_RES), non sulla finestra del gioco: e' una
    // scritta di sistema e deve stare dove sta in tutti gli altri giochi.
    bb_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                   TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    memory = (uint8_t *)heap_caps_calloc(1, BB_MEM_SIZE, MALLOC_CAP_INTERNAL);
    if (!memory) esp_restart();

    ball_h = ball_v = ball_on = flip_screen = 0;
    paddle_pos = 128;
    memset(sndreg, 0, sizeof sndreg);
    // DSW1: bit0-1 gettoni 1C/1C, bit2-3 tre vite, bit5-7 replay a 50.000.
    dsw1 = 0x13;

    char err[96] = {0};
    if (!bb_carica_sd(err, sizeof err)) {
        lcd.clear_fb_black();
        bb_text_direct(40, LCD_V_RES / 2 - 60, TR("BOMB BEE: DATI NON CARICATI", "BOMB BEE: DATA NOT LOADED"), 0xF800, 3);
        bb_text_direct(40, LCD_V_RES / 2,      err,                           0xFFE0, 3);
        bb_text_direct(40, LCD_V_RES / 2 + 60, TR("COPIA LA CARTELLA bombbee SULLA SD", "COPY THE bombbee FOLDER TO THE SD"), 0xFFFF, 2);
        vTaskDelay(pdMS_TO_TICKS(6000));
        lcd.clear_fb_black();
        vTaskDelay(pdMS_TO_TICKS(100));
        esp_restart();
    }
    bb_build_palette();

#if BB_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    z80_bus_set(&BB_BUS);
    ResetZ80(&cpu);
    cpu.IAutoReset = 1;
    cpu.TrapBadOps = 0;
    // ⛔ LA PARITA' 8080: senza, la fisica della pallina diverge (vedi Z80.c).
    Z80_i8080 = 1;

    bt_input_begin();

    // ⛔⛔⛔ L'AUDIO PRIMA DEL FRAMEBUFFER ([[feedback_audio_muto_e_ram_interna]])
    bb_audio_init();
    if (audio_ok) {
        if (xTaskCreatePinnedToCore(bb_audio_task, "bb_audio", 4096,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            audio_ok = false;
    }

    if (!ec11_begin()) {
        char m[96];
        snprintf(m, sizeof m, TR("EC11 KO - MCP23017 NON TROVATO (I2C SDA %d SCL %d)", "EC11 KO - MCP23017 NOT FOUND (I2C SDA %d SCL %d)"),
                 (int)I2C_SDA, (int)I2C_SCL);
        bb_text_direct(40, LCD_V_RES / 2 + 80, m, 0xF800, 2);
        vTaskDelay(pdMS_TO_TICKS(3000));
    }

    fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    if (!fb || !gamebuf) esp_restart();
    memset(fb, 0, fb_sz); memset(gamebuf, 0, gb_sz);

    lcd.clear_fb_black();

    uint32_t fcount = 0;
    int64_t start_held_since = 0;

    for (;;) {
        const int64_t t0 = esp_timer_get_time();

        bb_run_frame();
        bb_render();
        bb_scale();
        bb_flush();
        if (ppa_direct) bb_vol_bar_pannello();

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

    // ⚠️ La parita' 8080 si SPEGNE uscendo: e' uno stato GLOBALE del core Z80
    // condiviso con tutti gli altri giochi. Qui si esce con `esp_restart()` e
    // il flag tornerebbe a 0 da solo, ma scriverlo e' cio' che rende la cosa
    // vera anche se un domani si uscisse senza riavvio
    // ([[feedback_init_una_volta_sola_vs_rientro]]).
    Z80_i8080 = 0;
    lcd.clear_fb_black();
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

void bombbee_start(void)
{
    xTaskCreatePinnedToCore(bb_task, "bombbee", 16384, nullptr, 5, nullptr, 1);
}

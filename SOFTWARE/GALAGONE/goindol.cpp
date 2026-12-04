// ============================================================================
// goindol.cpp — GOINDOL (SunA Electronics 1987) sul CABINATONE, set «goindol».
//
// ⭐⭐ L'EMULAZIONE e' la trascrizione di quella che gira su SPINNERINO PLUS
// (`BACKUP SPINNERINO PLUS\SPINNERINO\machines\goindol\`): bus dei due Z80,
// protezione, doppia tilemap e sprite sono presi VERBATIM
// ([[feedback_porta_non_riprogettare]]). Cambiano solo le tre cose che
// l'ambiente impone — geometria, audio e ingressi — e ognuna e' motivata.
//
// L'hardware, letto in `src/mame/suna/goindol.cpp` (master, scaricato):
//   Z80(config, m_maincpu, XTAL(12'000'000) / 2);              // 6 MHz
//   m_maincpu->set_vblank_int("screen", FUNC(irq0_line_hold));
//   z80_device &audiocpu(Z80(config, "audiocpu", XTAL(12'000'000) / 2));
//   audiocpu.set_periodic_int(FUNC(irq0_line_hold), attotime::from_hz(4*60));
//   screen.set_size(32*8, 32*8);
//   screen.set_visarea(0*8, 32*8-1, 2*8, 30*8-1);              // 256x224 da y=16
//   PALETTE(..., palette_device::RGB_444_PROMS, "proms", 256);
//   YM2203(config, "ymsnd", XTAL(12'000'000) / 8);             // 1,5 MHz
//   GAME( 1987, goindol, 0, goindol, goindol, ..., ROT90, "SunA", ... )
//
// ============================================================================
// ⛔⛔⛔ LA PROTEZIONE E' IN DUE META', E SERVONO TUTT'E DUE
// ============================================================================
// MAME marca il gioco `MACHINE_UNEMULATED_PROTECTION`: il blocco resinato
// accanto allo Z80 non e' emulato, e' **aggirato**.
//   1. **Tredici byte della ROM corretti** da `init_goindol()`. Li applica
//      `romconv_goindol.py` mentre scrive `fixed.bin` — e li CONTA, perche' una
//      patch che cade su un byte che ha gia' quel valore vorrebbe dire set
//      sbagliato.
//   2. **Quattro scritture che correggono la RAM di lavoro**: il gioco scrive a
//      $FC44, $FD99, $FC66 e $FCB0 e si aspetta che dopo la RAM contenga certi
//      valori. Stanno qui sotto, in `goi_wr()`, identiche a MAME.
// ⚠️ Mancandone una meta', il gioco non parte e non dice perche'.
//
// ============================================================================
// ⭐ L'ORDINE DEI PIANI E' L'OPPOSTO DI GIGAS — e i due porting hanno ragione
// ============================================================================
// Qui il driver scrive il layout per esteso:
//     static const gfx_layout charlayout = { 8,8, RGN_FRAC(1,3), 3,
//         { RGN_FRAC(0,3), RGN_FRAC(1,3), RGN_FRAC(2,3) }, ... };
// cioe' **piano[0] = primo file = bit PIU' significativo** del pixel.
// GIGAS usa invece la macro `gfx_8x8x3_planar`, e li' il primo file e' il bit
// MENO significativo — provato, non dedotto: col confronto pixel per pixel
// contro lo screenshot di MAME (3.130 pixel diversi -> 0).
// 👉 Due giochi dello STESSO produttore, due ordini diversi. E' esattamente il
// motivo per cui l'ordine dei piani non si copia dal gioco accanto
// ([[feedback_costante_del_primo_caso]]).
//
// ============================================================================
// ⛔⛔ IL GETTONE E' A IMPULSO, e senza si va «subito a 9»
// ============================================================================
// Nel driver la linea del gettone e' `PORT_IMPULSE(1)`: resta attiva **un solo
// quadro** per pressione. Tenendo premuto senza impulso il gioco accredita un
// gettone per quadro. Qui il fronte di salita lo rileva `goi_run_frame()`.
// ============================================================================
// ⚡⚡ L'IDE compila a -Os e qui passano DUE interpreti Z80 e un renderer per
// pixel con scroll ([[m68k_ottimizzazioni_cabinatone]] punto 2).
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
  #define GOI_HAS_PPA 1
#else
  #define GOI_HAS_PPA 0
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
#include "goindol.h"

extern "C" {
#include "cpus/z80/Z80.h"
}
#include "z80_bus.h"

// core FM di MAME (fm.c trimmato a solo YM2203), lo stesso di 1943 e Black
// Tiger. `fm.h` e' C puro e non ha guardie __cplusplus.
extern "C" {
#include "fm.h"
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
// `set_size(32*8,32*8)` + `set_visarea(0, 255, 16, 239)` = **256x224 visibili**
// dentro una tilemap 32x32, con le prime 16 righe di blanking: la stessa forma
// di GIGAS, 1943 e BLACK TIGER.
//
// ⛔⛔ MA IL VERSO E' L'OPPOSTO DI GIGAS. La corrispondenza fra il ROT di MAME
// e il PPA e' gia' MISURATA su questa console:
//     MAME ROT270 -> PPA 0     (BATSUGUN, RAIDEN, 1943, ARKANOID 2, GIGAS)
//     MAME ROT90  -> PPA 180   (MAZINGER Z, ARKANOID)
// Goindol e' **ROT90** -> **PPA 180**, come i due giochi qui accanto nel menu.
// Le due scale sono quelle di Arkanoid e Gigas (stesso 256x224): 49/16 e 42/16,
// cioe' 784x588, l'unica coppia di multipli di 1/16 che da' un 3:4 esatto per
// il giocatore e ci sta nel pannello.
#define GOI_W    256
#define GOI_H    224
#define GOI_ROWS  28
#define GOI_COLS  32
#define GOI_VBLANK_TILE_OFFSET 2     // le righe visibili partono dalla 16

#define GOI_ROT_PPA PPA_SRM_ROTATION_ANGLE_180
#define GW    784                    // 256 x 3,0625 (49/16)
#define GH    588                    // 224 x 2,625  (42/16)
#define GOI_OX ((LCD_H_RES - GW) / 2)
#define GOI_OY ((LCD_V_RES - GH) / 2)

#define FRAME_US 16667

// ---------------------------------------------------------------- tempi
// Il sonoro ha un IRQ periodico a 240 Hz = **quattro per quadro**; il principale
// uno solo, a vblank. Si interleava in 16 fette perche' i due processori si
// parlano attraverso il soundlatch e un blocco unico li disallineerebbe.
//
// ⛔⛔⛔ I DUE PROCESSORI NON HANNO LO STESSO BUDGET, E NON E' UNA SVISTA
// ============================================================================
// MAME scrive `Z80(config, m_maincpu, XTAL(12'000'000) / 2)` — ma sulla stessa
// riga, **due volte**, aggiunge il commento `XTAL confirmed, divisor is not`:
// il quarzo e' misurato, **il divisore e' un'ipotesi**. Prenderlo per buono da'
// 100.000 cicli per quadro, che su questo core sono **12.576 istruzioni** —
// misurate, non stimate, con `mk_goindoltest.py`.
//
// Il porting che gira bene (SPINNERINO) ne esegue **20.000**, cioe' il 59% in
// piu': e' esattamente il «GOINDOL e' molto piu' lento del sorgente» che si
// vedeva giocando. ⭐ E il sintomo diceva anche DOVE NON cercare: spostare le
// ROM dalla PSRAM alla RAM interna non aveva cambiato **niente**, e una cura
// vera che non cambia niente vuol dire che il difetto e' un altro
// ([[feedback_quando_il_banco_non_riproduce]]). Non erano i fotogrammi: era
// **quanta macchina si simula dentro un fotogramma**.
//
// Quindi il principale gira a 160.000 cicli/quadro (~20.100 istruzioni, il
// numero del sorgente) e il sonoro resta a 100.000 (~12.470, e il sorgente ne
// fa 12.500: gia' combaciava, ed e' lui a dettare il passo della musica).
// ⚠️ Se un giorno si scoprisse il divisore vero, QUI si rimette /2 e basta.
#define GOI_SLICES         16
#define GOI_CYC_MAIN       160000                        // ~20.100 istruzioni
#define GOI_CYC_SND        100000                        // ~12.470 istruzioni
#define GOI_CYC_SLICE_MAIN (GOI_CYC_MAIN / GOI_SLICES)
#define GOI_CYC_SLICE_SND  (GOI_CYC_SND  / GOI_SLICES)

// ── Memoria emulata, stesso taglio del sorgente ──
//   0x0000 work RAM     $C000-$C7FF  2 KB  <- la corregge la protezione
//   0x0800 area D000    $D000-$D7FF  2 KB  [0x800..0x83F = sprite banco 0]
//   0x1000 BG video RAM $D800-$DFFF  2 KB
//   0x1800 area E000    $E000-$E7FF  2 KB  [0x1800..0x183F = sprite banco 1]
//   0x2000 FG video RAM $E800-$EFFF  2 KB
#define MEM_WORK    0x0000
#define MEM_D000    0x0800
#define MEM_BGVRAM  0x1000
#define MEM_E000    0x1800
#define MEM_FGVRAM  0x2000
#define GOI_MEM_SIZE 0x2800

// ── Le dimensioni dei file sulla SD (le stesse che scrive romconv_goindol.py) ──
#define GOI_FIXED_SZ 0x08000        // r1w, gia' PATCHATA
#define GOI_BANK_SZ  0x10000        // r2 + r3 = quattro banchi da 16 KB
#define GOI_AUDIO_SZ 0x08000        // r10, la ROM del Z80 sonoro
#define GOI_FG_SZ    0x18000        // r4 + r5 + r6 (tre piani da 32 KB)
#define GOI_BG_SZ    0x18000        // r7 + r8 + r9
#define GOI_PROMS_SZ 0x00300        // pr1 (R), pr2 (G), pr3 (B)

#define GOI_NUM_TILES 4096          // 32 KB per piano / 8 byte per tile

// DSW di fabbrica (dai PORT_DIPNAME di INPUT_PORTS_START(goindol))
#define GOI_DSW1  0xCE
#define GOI_DSW2  0xC7

// ---------------------------------------------------------------- stato
static Z80       cpu[2];               // 0 = principale, 1 = sonoro
static int       current_cpu = 0;
static uint8_t  *memory   = nullptr;
static uint8_t  *sndram   = nullptr;   // 2 KB, la RAM del Z80 sonoro
static uint8_t  *rom_fix  = nullptr;   // PSRAM
static uint8_t  *rom_bank = nullptr;
static uint8_t  *rom_aud  = nullptr;
static uint8_t  *gfx_fg   = nullptr;
static uint8_t  *gfx_bg   = nullptr;
static uint16_t *palette  = nullptr;   // 256 colori RGB565 NATIVI

static uint16_t *fb       = nullptr;
static uint16_t *gamebuf  = nullptr;
static size_t    fb_sz = 0, gb_sz = 0;
static void     *panel_fb = nullptr;
#if GOI_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
static bool      ppa_ok = false;
#endif
static bool      ppa_direct = false;

static uint8_t   bank = 0, char_bank = 0, flip_screen = 0;
static uint8_t   fg_scrollx = 0, fg_scrolly = 0;
static uint8_t   soundlatch = 0, prot_toggle = 0;
static uint8_t   coin_prev = 0, coin_impulse = 0;
static uint8_t   dial_pos = 0;
static uint8_t   sound_irq_pending = 0;

// ⭐ La cache del banco attivo in RAM INTERNA: vedi il blocco in
// `goi_carica_sd()`. `bank_cached` dice quale banco c'e' dentro.
static uint8_t  *bank_cache = nullptr;
static uint8_t   bank_cached = 0xFF;

static void goi_switch_bank(uint8_t idx)
{
    idx &= 3;
    if (idx == bank_cached) return;
    bank_cached = idx;
    if (!bank_cache || !rom_bank) return;
    memcpy(bank_cache, rom_bank + (size_t)idx * 0x4000, 0x4000);
}

static void goi_text_direct(int x, int y, const char *s, uint16_t fg, int SC);

// ============================================================ dati dalla SD
static bool goi_carica_sd(char *err, size_t errlen)
{
    static const char *NOMI[6] = { "fixed.bin", "bank.bin", "audio.bin",
                                   "fg.bin", "bg.bin", "proms.bin" };
    const size_t DIM[6] = { GOI_FIXED_SZ, GOI_BANK_SZ, GOI_AUDIO_SZ,
                            GOI_FG_SZ, GOI_BG_SZ, GOI_PROMS_SZ };
    uint8_t **D[5] = { &rom_fix, &rom_bank, &rom_aud, &gfx_fg, &gfx_bg };
    char p[64];

    if (!sd_mount_ready()) { snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED")); return false; }

    // ⛔⛔⛔ DOVE VA OGNI BLOCCO NON E' UN DETTAGLIO: E' LA VELOCITA' DEL GIOCO
    //
    // Qui girano DUE Z80 a 6 MHz, cioe' **200.000 cicli per quadro** fra tutt'e
    // due: ogni istruzione e' almeno una lettura della ROM. Se quelle ROM stanno
    // in PSRAM, l'emulazione paga un accesso lento a OGNI FETCH e il gioco va al
    // rallentatore — e' esattamente quello che PANG, in questo stesso lavoro,
    // risolve tenendo la ROM attiva in RAM interna.
    // ⭐ La grafica invece PUO' stare in PSRAM: si legge **una volta per tile**
    //    (~43.000 letture per quadro), non una volta per fetch. Non conta quanta
    //    memoria si sposta, conta quanti accessi la toccano
    //    ([[feedback_ottimizzare_contando_accessi]]).
    //
    //   `fixed.bin`  32 KB  ROM del principale        -> INTERNA  (fetch)
    //   `audio.bin`  32 KB  ROM del sonoro            -> INTERNA  (fetch)
    //   `bank.bin`   64 KB  i quattro banchi          -> PSRAM (sorgente)
    //                       + una cache da 16 KB      -> INTERNA  (fetch)
    //   `fg.bin` / `bg.bin` 96 KB l'uno               -> PSRAM (per tile)
    static const bool INTERNA[5] = { true, false, true, false, false };
    for (int i = 0; i < 5; i++) {
        snprintf(p, sizeof p, "/sdcard/goindol/%s", NOMI[i]);
        *D[i] = nullptr;
        if (INTERNA[i]) *D[i] = (uint8_t *)heap_caps_malloc(DIM[i], MALLOC_CAP_INTERNAL);
        if (!*D[i])     *D[i] = (uint8_t *)heap_caps_malloc(DIM[i], MALLOC_CAP_SPIRAM);
        if (!*D[i]) { snprintf(err, errlen, TR("MEMORIA ESAURITA (%s)", "OUT OF MEMORY (%s)"), NOMI[i]); return false; }
        if (sd_read_exact(p, *D[i], DIM[i]) != DIM[i]) {
            snprintf(err, errlen, TR("MANCA/ERRATO %s", "MISSING/BAD %s"), NOMI[i]);
            return false;
        }
    }

    // La cache del banco attivo: 16 KB in RAM interna. Il banco cambia di rado
    // (lo sceglie il gioco con una scrittura a $C810), i fetch dentro la
    // finestra $8000-$BFFF sono continui: e' il rapporto che rende la copia
    // conveniente.
    bank_cache = (uint8_t *)heap_caps_malloc(0x4000, MALLOC_CAP_INTERNAL);
    if (!bank_cache) bank_cache = (uint8_t *)heap_caps_malloc(0x4000, MALLOC_CAP_SPIRAM);
    if (!bank_cache) { snprintf(err, errlen, TR("RAM ESAURITA (cache banco)", "RAM FULL (bank cache)")); return false; }
    bank_cached = 0xFF;
    goi_switch_bank(0);

    snprintf(p, sizeof p, "/sdcard/goindol/%s", NOMI[5]);
    uint8_t *proms = (uint8_t *)heap_caps_malloc(GOI_PROMS_SZ, MALLOC_CAP_SPIRAM);
    if (!proms) { snprintf(err, errlen, TR("PSRAM ESAURITA (proms)", "PSRAM FULL (proms)")); return false; }
    if (sd_read_exact(p, proms, GOI_PROMS_SZ) != GOI_PROMS_SZ) {
        snprintf(err, errlen, TR("MANCA/ERRATO %s", "MISSING/BAD %s"), NOMI[5]);
        heap_caps_free(proms);
        return false;
    }

    // ---- la tavolozza: `palette_init_rgb_444_proms`, ma con **256 voci** ----
    // ⚠️ `entries` vale 256 e non 512 come su Gigas, quindi il verde sta a
    //    +0x100 e il blu a +0x200 (li' erano +0x200 e +0x400). E' una costante
    //    del primo caso che non si eredita: qui le PROM sono TRE, una per
    //    componente, non sei.
    // ⛔ Colori NATIVI, non byte-swapped: il pannello DSI li vuole cosi'.
    palette = (uint16_t *)heap_caps_malloc(256 * 2, MALLOC_CAP_INTERNAL);
    if (!palette) palette = (uint16_t *)heap_caps_malloc(256 * 2, MALLOC_CAP_SPIRAM);
    if (!palette) { snprintf(err, errlen, TR("RAM ESAURITA (palette)", "RAM FULL (palette)")); heap_caps_free(proms); return false; }
    for (int i = 0; i < 256; i++) {
        const uint8_t nr = proms[i]         & 0x0F;
        const uint8_t ng = proms[i + 0x100] & 0x0F;
        const uint8_t nb = proms[i + 0x200] & 0x0F;
        const int r = 0x0E * ((nr >> 0) & 1) + 0x1F * ((nr >> 1) & 1)
                    + 0x43 * ((nr >> 2) & 1) + 0x8F * ((nr >> 3) & 1);
        const int g = 0x0E * ((ng >> 0) & 1) + 0x1F * ((ng >> 1) & 1)
                    + 0x43 * ((ng >> 2) & 1) + 0x8F * ((ng >> 3) & 1);
        const int b = 0x0E * ((nb >> 0) & 1) + 0x1F * ((nb >> 1) & 1)
                    + 0x43 * ((nb >> 2) & 1) + 0x8F * ((nb >> 3) & 1);
        palette[i] = (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
    }
    heap_caps_free(proms);
    return true;
}

// ============================================================ audio: YM2203
// ⭐ E' il blocco di 1943 e BLACK TIGER, cioe' quello che su questa console
// suona gia': `fm.c` per la parte FM e una sezione **SSG scritta a mano**,
// perche' fm.c la delega alle callback e con callback vuote si perdono TUTTI
// gli effetti a onde quadre restando la sola musica.
//
// ⛔ `TimerHandler` deve essere **NULL**: le macro INTERNAL_TIMER_A/B di fm.c
// fanno avanzare il timer solo in quel caso. Passandone uno non nullo il timer
// non scatta mai — compila, e l'audio e' muto ([[feedback_fm_internal_timer_null_handler]]).
// ⚠️ Qui l'IRQ del Z80 sonoro **non viene dal chip**: e' un periodico a 240 Hz
// della scheda. L'IRQHandler sta qui solo perche' fm.c lo vuole.
#define AUD_RATE       PCE_SAMPLERATE      // 32000
#define YM_CLOCK       1500000             // 12 MHz / 8, dal machine_config
#define AUD_GAIN_NUM   1
#define AUD_GAIN_DEN   2
#define AUD_TASK_CHUNK 64

static void    *ym = nullptr;
static int32_t *ym_buf  = nullptr;
static int16_t *aud_out = nullptr;
static bool     audio_ok = false;

struct AY {
    uint8_t  reg[16];
    uint8_t  latch;
    float    phase[3], noise_ph, env_ph;
    uint32_t lfsr;
    uint8_t  noise_bit;
    int      env_pos, env_dir;
    bool     env_stop;
    float    clock;
};
static AY ay;

static const int16_t AY_VOL[16] = {
    0, 55, 78, 111, 158, 224, 316, 447, 632, 894, 1265, 1789, 2530, 3578, 5060, 7155 };

static void ay_reset(AY &A)
{
    memset(A.reg, 0, sizeof(A.reg));
    A.latch = 0; A.lfsr = 1; A.noise_bit = 0;
    A.phase[0] = A.phase[1] = A.phase[2] = 0.0f;
    A.noise_ph = A.env_ph = 0.0f;
    A.env_pos = 15; A.env_dir = -1; A.env_stop = false;
    // ripiego finche' non arriva set_clock: clock/2, come sul chip vero.
    // ⚠️ Va tenuto legato a YM_CLOCK: un ripiego rimasto indietro e' una
    // costante sbagliata che aspetta il suo turno
    // ([[feedback_adattare_il_ritmo_non_le_costanti]], corollario Commando).
    if (A.clock < 1.0f) A.clock = (float)(YM_CLOCK / 2);
}

static void ay_reg_write(AY &A, uint8_t r, uint8_t v)
{
    if (r > 15) return;
    A.reg[r] = v;
    if (r == 13) {
        A.env_ph = 0; A.env_stop = false;
        A.env_dir = (v & 0x04) ? +1 : -1;
        A.env_pos = (v & 0x04) ? 0 : 15;
    }
}

static void ay_render_add(AY &A, int32_t *dst, int n)
{
    const float Fs = (float)AUD_RATE, CK = A.clock;
    for (int i = 0; i < n; i++) {
        float nper = (float)(A.reg[6] & 0x1F); if (nper < 1) nper = 1;
        A.noise_ph += (CK / (16.0f * nper)) / Fs;
        while (A.noise_ph >= 1.0f) {
            A.noise_ph -= 1.0f;
            A.lfsr = (A.lfsr >> 1) ^ ((A.lfsr & 1) ? 0x12000u : 0u);   // x^17+x^14
            A.noise_bit = A.lfsr & 1;
        }
        float eper = (float)((A.reg[12] << 8) | A.reg[11]); if (eper < 1) eper = 1;
        A.env_ph += (CK / (256.0f * eper)) / Fs;
        while (A.env_ph >= 1.0f) {
            A.env_ph -= 1.0f;
            if (!A.env_stop) {
                A.env_pos += A.env_dir;
                if (A.env_pos < 0 || A.env_pos > 15) {
                    uint8_t sh = A.reg[13] & 0x0F;
                    if (!(sh & 0x08)) { A.env_pos = 0; A.env_stop = true; }
                    else if (sh & 0x01) { A.env_pos = (sh & 0x04) ? 15 : 0; A.env_stop = true; }
                    else if (sh & 0x02) { A.env_dir = -A.env_dir; A.env_pos += A.env_dir; }
                    else A.env_pos = (A.env_dir > 0) ? 0 : 15;
                }
            }
        }
        const int env_v = A.env_pos & 0x0F;
        int32_t mix = 0;
        for (int ch = 0; ch < 3; ch++) {
            int period = ((A.reg[2 * ch + 1] & 0x0F) << 8) | A.reg[2 * ch];
            if (period < 1) period = 1;
            A.phase[ch] += (CK / (16.0f * period)) / Fs;
            while (A.phase[ch] >= 1.0f) A.phase[ch] -= 1.0f;
            const uint8_t tone = A.phase[ch] < 0.5f ? 1 : 0;
            const uint8_t ten  = !((A.reg[7] >> ch) & 1);
            const uint8_t nen  = !((A.reg[7] >> (ch + 3)) & 1);
            const uint8_t on   = (tone | !ten) & (A.noise_bit | !nen);
            const uint8_t vr   = A.reg[8 + ch];
            if (on) mix += AY_VOL[(vr & 0x10) ? env_v : (vr & 0x0F)];
        }
        dst[i] += mix + (mix >> 1);          // effetti +50% sulla musica FM
    }
}

static inline AY &ay_of(void *p) { return *(AY *)p; }
static void goi_ssg_set_clock(void *p, int c) { if (c > 0) ay_of(p).clock = (float)c; }
static void goi_ssg_write(void *p, int a, int d)
{
    AY &A = ay_of(p);
    if (a == 0) { A.latch = (uint8_t)(d & 0x0F); return; }
    ay_reg_write(A, A.latch, (uint8_t)d);
}
static int  goi_ssg_read(void *p)  { AY &A = ay_of(p); return A.reg[A.latch & 0x0F]; }
static void goi_ssg_reset(void *p) { ay_reset(ay_of(p)); }
static const ssg_callbacks goi_ssg_cb = {
    goi_ssg_set_clock, goi_ssg_write, goi_ssg_read, goi_ssg_reset
};

static void goi_ym_irq(void *param, int irq) { (void)param; (void)irq; }

static void goi_audio_init(void)
{
    ym_buf  = (int32_t *)heap_caps_calloc(256, 4, MALLOC_CAP_INTERNAL);
    aud_out = (int16_t *)heap_caps_calloc(AUD_TASK_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!ym_buf || !aud_out) return;
    ay_reset(ay);
    ym = ym2203_init(&ay, YM_CLOCK, AUD_RATE, nullptr, goi_ym_irq, &goi_ssg_cb);
    if (!ym) return;
    ym2203_reset_chip(ym);
    audio_pce_begin();
    audio_ok = true;
}

// ⭐ L'AUDIO GIRA SUL CORE 0, DA SOLO: il suo costo esce dal budget del quadro e
// il chip avanza a 32 kHz REALI invece che alla velocita' dell'emulazione.
// `audio_pce_write` e' bloccante e fa da metronomo.
static void goi_render_audio(int frames)
{
    if (!audio_ok || frames <= 0) return;
    if (frames > 256) frames = 256;
    // ⚠️ DUE puntatori, non uno: `ym2203_update_one` scrive **sia** buffer[0]
    // sia buffer[1] anche se il chip e' mono (fm.c:2136). Con un array di un
    // elemento solo si scrive oltre la fine = corruzione di memoria.
    int32_t *b0[2] = { ym_buf, ym_buf };
    memset(ym_buf, 0, sizeof(int32_t) * frames);
    ym2203_update_one(ym, (FMSAMPLE **)b0, frames);
    ay_render_add(ay, ym_buf, frames);
    for (int i = 0; i < frames; i++) {
        int32_t v = ym_buf[i] * AUD_GAIN_NUM / AUD_GAIN_DEN;
        if (v >  32767) v =  32767;
        else if (v < -32768) v = -32768;
        aud_out[i * 2] = aud_out[i * 2 + 1] = (int16_t)v;
    }
    audio_pce_write(aud_out, frames);
}

static void goi_audio_task(void *arg)
{
    (void)arg;
    for (;;) goi_render_audio(AUD_TASK_CHUNK);
}

// ============================================================ bus dei due Z80
// ⭐ Il core non dice QUALE CPU sta chiedendo: si usa l'idiom del progetto
// (1942, arkanoid2, blktiger), cioe' `current_cpu`, aggiornata PRIMA di ogni
// fetta di esecuzione.
static uint8_t goi_rd(uint16_t a)
{
    if (current_cpu == 1) {                       // ---- Z80 SONORO ----
        if (a < 0x8000) return rom_aud[a];
        if (a >= 0xC000 && a < 0xC800) return sndram[a - 0xC000];
        if (a == 0xD800) return soundlatch;
        return 0xFF;
    }
    if (a < 0x8000) return rom_fix[a];
    if (a < 0xC000) return bank_cache[a - 0x8000];
    if (a < 0xC800) return memory[MEM_WORK + (a - 0xC000)];
    if (a < 0xD000) {
        // $C820 = la MANOPOLA (un dial a 8 bit che gira libero, come Gigas)
        if (a == 0xC820) return dial_pos;
        if (a == 0xC830) {                        // P1, ATTIVO BASSO
            const uint8_t b = bt_get_buttons();
            uint8_t v = 0xFF;
            if (b & B_UP)    v &= ~0x01;
            if (b & B_DOWN)  v &= ~0x02;
            if (b & B_LEFT)  v &= ~0x04;
            if (b & B_RIGHT) v &= ~0x08;
            if (b & B_FIRE)  v &= ~0x10;
            if (b & B_EXTRA) v &= ~0x20;
            if (b & B_START) v &= ~0x40;
            if (coin_impulse) v &= ~0x80;         // gettone A IMPULSO, vedi sopra
            return v;
        }
        if (a == 0xC834) return 0xFF;             // P2 (cocktail)
        return 0xFF;
    }
    if (a < 0xD800) return memory[MEM_D000   + (a - 0xD000)];
    if (a < 0xE000) return memory[MEM_BGVRAM + (a - 0xD800)];
    if (a < 0xE800) return memory[MEM_E000   + (a - 0xE000)];
    if (a < 0xF000) return memory[MEM_FGVRAM + (a - 0xE800)];
    if (a == 0xF000) return GOI_DSW1;
    if (a == 0xF422) { prot_toggle ^= 0x80; return prot_toggle; }   // prot_f422_r
    if (a == 0xF800) return GOI_DSW2;
    return 0xFF;
}

static uint8_t goi_op(uint16_t a)
{
    // Nessuna cifratura: l'opcode viene dalla stessa memoria dei dati.
    if (current_cpu == 1) return (a < 0x8000) ? rom_aud[a] : goi_rd(a);
    if (a < 0x8000) return rom_fix[a];
    if (a < 0xC000) return bank_cache[a - 0x8000];
    return goi_rd(a);
}

static void goi_wr(uint16_t a, uint8_t v)
{
    if (current_cpu == 1) {                       // ---- Z80 SONORO ----
        if (a == 0xA000 || a == 0xA001) { if (ym) ym2203_write(ym, a & 1, v); return; }
        if (a >= 0xC000 && a < 0xC800) { sndram[a - 0xC000] = v; return; }
        return;
    }
    if (a < 0xC000) return;                       // ROM
    if (a < 0xC800) { memory[MEM_WORK + (a - 0xC000)] = v; return; }
    if (a < 0xD000) {
        if (a == 0xC800) { soundlatch = v; return; }
        if (a == 0xC810) {                        // bankswitch_w
            bank        = v & 0x03;
            goi_switch_bank(bank);                // ⭐ ricopia il banco in RAM INTERNA
            char_bank   = (v >> 4) & 1;
            flip_screen = (v >> 5) & 1;
            return;
        }
        if (a == 0xC820) { fg_scrolly = v; return; }
        if (a == 0xC830) { fg_scrollx = v; return; }
        return;
    }
    if (a < 0xD800) { memory[MEM_D000   + (a - 0xD000)] = v; return; }
    if (a < 0xE000) { memory[MEM_BGVRAM + (a - 0xD800)] = v; return; }
    if (a < 0xE800) { memory[MEM_E000   + (a - 0xE000)] = v; return; }
    if (a < 0xF000) { memory[MEM_FGVRAM + (a - 0xE800)] = v; return; }
    // ---- la SECONDA meta' della protezione (identica a MAME) ----
    if (a == 0xFC44) { memory[MEM_WORK+0x419]=0x5b; memory[MEM_WORK+0x41a]=0x3f;
                       memory[MEM_WORK+0x41b]=0x6d; return; }
    if (a == 0xFD99) { memory[MEM_WORK+0x421]=0x3f; return; }
    if (a == 0xFC66) { memory[MEM_WORK+0x423]=0x06; return; }
    if (a == 0xFCB0) { memory[MEM_WORK+0x425]=0x06; return; }
}

static uint8_t goi_in(uint16_t p)             { (void)p; return 0xFF; }
static void    goi_out(uint16_t p, uint8_t v) { (void)p; (void)v; }

static const Z80Bus GOI_BUS = { goi_rd, goi_wr, goi_in, goi_out, goi_op };

// ============================================================ disegno
// Due tilemap 8x8 da 32x32: il FONDO e' opaco, il PRIMO PIANO scorre ed e'
// trasparente sul pixel 0. Poi due banchi di sprite 8x16 che **riusano i tile
// dei caratteri** (non c'e' una ROM sprite dedicata).
//
//   get_*_tile_info: attr = vram[2*i], code = vram[2*i+1] | ((attr&7)<<8)
//                                             | (char_bank << 11)
//                    color = (attr & 0xF8) >> 3
//   screen_update:   bg.draw -> fg.draw -> sprites(bg_chars, $D000)
//                                       -> sprites(fg_chars, $E000)
//
// ⭐ Piano[0] = PRIMO file = bit PIU' significativo (charlayout esplicito nel
//   driver). E' l'opposto di Gigas: vedi il blocco in cima.
#define GOI_FG_PLANE(k) (gfx_fg + (size_t)(k) * 0x8000)
#define GOI_BG_PLANE(k) (gfx_bg + (size_t)(k) * 0x8000)

static void goi_render_layers(void)
{
    const uint8_t *bgv = memory + MEM_BGVRAM;
    const uint8_t *fgv = memory + MEM_FGVRAM;
    const unsigned cb  = (unsigned)char_bank << 11;

    for (int y = 0; y < GOI_H; y++) {
        const int screen_y = GOI_VBLANK_TILE_OFFSET * 8 + y;      // 16 + y
        uint16_t *out = fb + (size_t)y * GOI_W;

        // ---- FONDO: opaco, nessuno scroll ----
        const int by = screen_y & 0xFF;
        const int brow = by >> 3, bpy = by & 7;
        for (int tcol = 0; tcol < GOI_COLS; tcol++) {
            const int tidx = brow * 32 + tcol;
            const uint8_t attr = bgv[2 * tidx];
            unsigned code = (unsigned)bgv[2 * tidx + 1] | (((unsigned)(attr & 7)) << 8) | cb;
            code &= (GOI_NUM_TILES - 1);
            const uint16_t *pal = &palette[((attr & 0xF8) >> 3) * 8];
            const unsigned bo = code * 8 + bpy;
            const uint8_t p0 = GOI_BG_PLANE(0)[bo];
            const uint8_t p1 = GOI_BG_PLANE(1)[bo];
            const uint8_t p2 = GOI_BG_PLANE(2)[bo];
            uint16_t *o = out + tcol * 8;
            for (int x = 0; x < 8; x++) {
                const int sh = 7 - x;
                const uint8_t pix = (uint8_t)((((p0 >> sh) & 1) << 2)
                                            | (((p1 >> sh) & 1) << 1)
                                            |  ((p2 >> sh) & 1));
                o[x] = pal[pix];
            }
        }

        // ---- PRIMO PIANO: scorre, trasparente sul pixel 0 ----
        const int fy = (screen_y + fg_scrolly) & 0xFF;
        const int frow = fy >> 3, fpy = fy & 7;
        int cur_tcol = -1;
        uint8_t f0 = 0, f1 = 0, f2 = 0;
        const uint16_t *fpal = palette;
        for (int gx = 0; gx < GOI_W; gx++) {
            const int fx = (gx + fg_scrollx) & 0xFF;
            const int tcol = fx >> 3;
            if (tcol != cur_tcol) {
                cur_tcol = tcol;
                const int tidx = frow * 32 + tcol;
                const uint8_t attr = fgv[2 * tidx];
                unsigned code = (unsigned)fgv[2 * tidx + 1] | (((unsigned)(attr & 7)) << 8) | cb;
                code &= (GOI_NUM_TILES - 1);
                fpal = &palette[((attr & 0xF8) >> 3) * 8];
                const unsigned fo = code * 8 + fpy;
                f0 = GOI_FG_PLANE(0)[fo];
                f1 = GOI_FG_PLANE(1)[fo];
                f2 = GOI_FG_PLANE(2)[fo];
            }
            const int sh = 7 - (fx & 7);
            const uint8_t pix = (uint8_t)((((f0 >> sh) & 1) << 2)
                                        | (((f1 >> sh) & 1) << 1)
                                        |  ((f2 >> sh) & 1));
            if (pix) out[gx] = fpal[pix];
        }
    }
}

// Un banco di 16 sprite da 4 byte. Ogni sprite e' alto 16 px = DUE tile 8x8.
//   sx = spr[0]; sy = 240 - spr[1]; visibile se (spr[1] >> 3) && sx < 248
//   tile = (spr[3] | ((spr[2] & 7) << 8)) * 2 ; tavolozza = spr[2] >> 3
static void goi_draw_sprites(const uint8_t *spr, bool usa_fg)
{
    const uint8_t *g0 = usa_fg ? GOI_FG_PLANE(0) : GOI_BG_PLANE(0);
    const uint8_t *g1 = usa_fg ? GOI_FG_PLANE(1) : GOI_BG_PLANE(1);
    const uint8_t *g2 = usa_fg ? GOI_FG_PLANE(2) : GOI_BG_PLANE(2);

    for (int offs = 0; offs < 0x40; offs += 4) {
        const uint8_t b0 = spr[offs], b1 = spr[offs + 1];
        const uint8_t b2 = spr[offs + 2], b3 = spr[offs + 3];
        const int sx = b0;
        const int sy = 240 - b1;
        if (!((b1 >> 3) && sx < 248)) continue;
        const unsigned tile = ((unsigned)b3 | (((unsigned)(b2 & 7)) << 8)) * 2;
        const uint16_t *pal = &palette[(b2 >> 3) * 8];

        for (int part = 0; part < 2; part++) {
            const unsigned t = (tile + part) & (GOI_NUM_TILES - 1);
            const int ty = sy + part * 8;
            for (int dy = 0; dy < 8; dy++) {
                // ⭐ Il quadro comincia alla riga 16: nel nostro `fb`, alto 224
                //    e che parte proprio da li', la riga e' `screen_y - 16`.
                const int y = ty + dy - GOI_VBLANK_TILE_OFFSET * 8;
                if (y < 0 || y >= GOI_H) continue;
                const unsigned bo = t * 8 + dy;
                const uint8_t p0 = g0[bo], p1 = g1[bo], p2 = g2[bo];
                uint16_t *o = fb + (size_t)y * GOI_W;
                for (int dx = 0; dx < 8; dx++) {
                    const int x = sx + dx;
                    if (x < 0 || x >= GOI_W) continue;
                    const int sh = 7 - dx;
                    const uint8_t pix = (uint8_t)((((p0 >> sh) & 1) << 2)
                                                | (((p1 >> sh) & 1) << 1)
                                                |  ((p2 >> sh) & 1));
                    if (pix == 0) continue;
                    o[x] = pal[pix];
                }
            }
        }
    }
}

static void goi_render(void)
{
    goi_render_layers();
    goi_draw_sprites(memory + MEM_D000, /*usa_fg=*/false);   // gfx1 = bg_chars
    goi_draw_sprites(memory + MEM_E000, /*usa_fg=*/true);    // gfx0 = fg_chars

    // Il flip e' hardware (bit 5 di $C810) e col DSW di fabbrica resta spento;
    // in MAME ribalta l'intero quadro, cioe' un mezzo giro del framebuffer.
    if (flip_screen) {
        uint16_t *a = fb, *b = fb + (size_t)GOI_W * GOI_H - 1;
        while (a < b) { const uint16_t t = *a; *a++ = *b; *b-- = t; }
    }
}

// ============================================================ barra del volume
static void goi_vol_bar_pannello(void)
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
static void goi_scale(void)
{
#if GOI_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};
        op.in.buffer          = fb;
        op.in.pic_w           = GOI_W; op.in.pic_h   = GOI_H;
        op.in.block_w         = GOI_W; op.in.block_h = GOI_H;
        op.in.block_offset_x  = 0;     op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? GOI_OX : 0;
        op.out.block_offset_y = direct ? GOI_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = GOI_ROT_PPA;
        // ⭐ Con 0/180 gli assi NON si scambiano ([[ppa_srm_ordine_operazioni]]).
        op.scale_x            = (float)GW / (float)GOI_W;
        op.scale_y            = (float)GH / (float)GOI_H;
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) { ppa_direct = direct; return; }
        ppa_ok = false;
    }
#endif
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)GOI_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)GOI_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)y * ystep) >> 16) * GOI_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void goi_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(GOI_OX, GOI_OY, GOI_OX + GW, GOI_OY + GH, gamebuf);
}

// ============================================================ esecuzione CPU
// ⭐ LA MANOPOLA: dial a 8 bit free-running (non un paddle assoluto), come
// Gigas. Non si tosa mai a 0 o 255, o la differenza fra due letture diventa
// zero e il gioco si ferma contro un bordo che non esiste
// ([[spinnerino_paddle_dial_vs_clamp]]).
#define GOI_DIAL_PASSO16  32
#define GOI_DIAL_INVERTE   0        // il driver NON dichiara PORT_REVERSE

static void goi_dial_aggiorna(void)
{
    static int32_t acc16 = 0;
    int32_t d16 = 0;

    // ⚠️ Qui il joystick serve AL GIOCO (P1 ha le quattro direzioni), quindi
    // sinistra/destra NON si rubano per la manopola come su Gigas: il dial
    // viene dal solo EC11.
    static bool    avviato = false;
    static int32_t prec    = 0;
    const int32_t  ora     = ec11_conteggio();
    if (!avviato) { prec = ora; avviato = true; }
    static const int p16 = ec11_passo16(EC11_BASE16);
    d16 += (int32_t)(ora - prec) * p16;
    prec = ora;

#if GOI_DIAL_INVERTE
    d16 = -d16;
#endif
    acc16 += d16;
    dial_pos = (uint8_t)((uint32_t)(acc16 >> 4) & 0xFF);
}

static void goi_run_frame(void)
{
    goi_dial_aggiorna();

    // ⛔ Il GETTONE e' a IMPULSO (`PORT_IMPULSE(1)`): un solo quadro attivo per
    // pressione. Senza, tenendolo premuto il gioco accredita un gettone per
    // quadro e il credito «va subito a 9».
    {
        const uint8_t b = bt_get_buttons();
        const uint8_t ora = (b & B_COIN) ? 1 : 0;
        if (ora && !coin_prev) coin_impulse = 1;
        coin_prev = ora;
    }

    static int resto0 = 0, resto1 = 0;
    for (int slice = 0; slice < GOI_SLICES; slice++) {
        current_cpu = 0;
        resto0 = ExecZ80(&cpu[0], GOI_CYC_SLICE_MAIN + resto0);

        // L'IRQ del sonoro e' periodico a 240 Hz = quattro per quadro, cioe'
        // una fetta su quattro. E' `irq0_line_hold`: la linea si TIENE alzata
        // finche' non viene servita ([[feedback_irq_di_livello_non_si_scarta]]).
        current_cpu = 1;
        if ((slice & 3) == 3) sound_irq_pending = 1;
        if (sound_irq_pending) {
            cpu[1].IRequest = INT_RST38;
            if (cpu[1].IFF & IFF_1) { IntZ80(&cpu[1], INT_RST38); sound_irq_pending = 0; }
        }
        resto1 = ExecZ80(&cpu[1], GOI_CYC_SLICE_SND + resto1);
    }

    // IRQ di vblank al principale, uno per quadro, anch'esso di livello.
    current_cpu = 0;
    cpu[0].IRequest = INT_RST38;
    if (cpu[0].IFF & IFF_1) IntZ80(&cpu[0], INT_RST38);

    if (coin_impulse) coin_impulse--;
}

// ============================================================ testo/errori
static void goi_text_direct(int x, int y, const char *s, uint16_t fg, int SC)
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
// ⭐ IL CONTO DELLA RAM INTERNA, scritto PRIMA di flashare
// ([[feedback_audio_muto_e_ram_interna]]): l'heap interno vero e' ~305 KB.
//     stack di questo task            16.384
//     stack del task audio             8.192   (fm.c annida parecchio)
//     memory[] (RAM emulata)          10.240
//     sndram                           2.048
//     palette (256 x 2)                  512
//     ym_buf + aud_out                 1.280
//     fb (256x224x2)                 114.688   <- l'unico con ripiego in PSRAM
//     ------------------------------------------
//                                    153.344 byte su ~305.000
// I 320 KB di ROM e grafica stanno in PSRAM: si leggono molto, ma il
// framebuffer e' riscritto pixel per pixel a ogni quadro ed e' lui che deve
// stare in interna ([[feedback_ottimizzare_contando_accessi]], caso POPEYE).
static void goi_task(void *arg)
{
    (void)arg;
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)GOI_W * GOI_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();
    // scritta di caricamento unica per tutti i giochi ARCADE, centrata:
    // "LOADING...SD" = 12 caratteri x 8 px x scala 6 = 576 px di larghezza
    // ⛔ Centrata sul PANNELLO (LCD_H_RES), non sulla finestra del gioco: e' una
    // scritta di sistema e deve stare dove sta in tutti gli altri giochi.
    goi_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                    TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    memory = (uint8_t *)heap_caps_calloc(1, GOI_MEM_SIZE, MALLOC_CAP_INTERNAL);
    sndram = (uint8_t *)heap_caps_calloc(1, 0x800, MALLOC_CAP_INTERNAL);
    if (!memory || !sndram) esp_restart();

    bank = char_bank = flip_screen = 0;
    fg_scrollx = fg_scrolly = 0;
    soundlatch = prot_toggle = 0;
    coin_prev = coin_impulse = 0;
    dial_pos = 0; sound_irq_pending = 0;

    char err[96] = {0};
    if (!goi_carica_sd(err, sizeof err)) {
        lcd.clear_fb_black();
        goi_text_direct(40, LCD_V_RES / 2 - 60, TR("GOINDOL: DATI NON CARICATI", "GOINDOL: DATA NOT LOADED"), 0xF800, 3);
        goi_text_direct(40, LCD_V_RES / 2,      err,                          0xFFE0, 3);
        goi_text_direct(40, LCD_V_RES / 2 + 60, TR("COPIA LA CARTELLA goindol SULLA SD", "COPY THE goindol FOLDER TO THE SD"), 0xFFFF, 2);
        vTaskDelay(pdMS_TO_TICKS(6000));
        lcd.clear_fb_black();
        vTaskDelay(pdMS_TO_TICKS(100));
        esp_restart();
    }

#if GOI_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    z80_bus_set(&GOI_BUS);
    for (int i = 0; i < 2; i++) {
        current_cpu = i;
        ResetZ80(&cpu[i]);
        cpu[i].IAutoReset = 1;
        cpu[i].TrapBadOps = 0;
    }
    // ⛔ `ResetZ80` mette SP a 0xF000, che sul principale e' il DSW1 (sola
    // lettura): le PUSH finirebbero nel vuoto. Si parte da cima alla RAM.
    cpu[0].SP.W = 0xC7FF;
    cpu[1].SP.W = 0xC800;
    current_cpu = 0;

    bt_input_begin();

    // ⛔⛔⛔ L'AUDIO PRIMA DEL FRAMEBUFFER ([[feedback_audio_muto_e_ram_interna]])
    goi_audio_init();
    if (audio_ok) {
        // ⚠️ La create si CONTROLLA ([[feedback_stack_task_prenotato_per_primo]]).
        // Stack 8192: `ym2203_update_one` di fm.c annida parecchio.
        if (xTaskCreatePinnedToCore(goi_audio_task, "goi_audio", 8192,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            audio_ok = false;
    }

    if (!ec11_begin()) {
        char m[96];
        snprintf(m, sizeof m, TR("EC11 KO - MCP23017 NON TROVATO (I2C SDA %d SCL %d)", "EC11 KO - MCP23017 NOT FOUND (I2C SDA %d SCL %d)"),
                 (int)I2C_SDA, (int)I2C_SCL);
        goi_text_direct(40, LCD_V_RES / 2 + 80, m, 0xF800, 2);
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

    // ========================================================================
    // ⛔⛔⛔ L'EMULAZIONE NON SI AGGANCIA AL DISEGNO
    // ========================================================================
    // Il ciclo di prima faceva **un quadro di gioco per ogni disegno**: se
    // `goi_render()+goi_scale()+goi_flush()` sforavano i 16,67 ms, il gioco
    // rallentava nella stessa proporzione. Non e' una teoria, e' il difetto che
    // ha gia' fatto perdere una giornata su PANG lato SPINNERINO
    // ([[pang_spinnerino_originale_port]]): li' erano stati provati multi-step,
    // bank-cache e spin-detection prima di capire che il collo era il vincolo
    // 1:1 fra emulazione e render ([[feedback_multi_step_emulation]]).
    // ⭐ L'utente lo descrive come **«lento»**, mai come «pochi fotogrammi»:
    // sono la stessa cosa vista da due lati.
    //
    // Qui l'emulazione va a **tempo vero**: si guarda quanto tempo e' passato e
    // si eseguono TANTI quadri di gioco quanti ne servono per stare in pari,
    // poi si disegna UNA volta. Il display va piu' a scatti, la velocita' resta
    // giusta — che e' l'unico compromesso accettabile.
    //
    // ⛔⛔ L'ACCUMULATORE NON E' UN DETTAGLIO: senza, `passi = dt / FRAME_US`
    // e' una divisione intera che a 40 fps da' 25000/16667 = **1** invece di
    // 1,5, e butta via la frazione a ogni giro — per QUALSIASI cadenza fra 30 e
    // 60 resta inchiodato a 1, cioe' il difetto di prima travestito. Il resto
    // si conserva, cosi' a 40 fps si alterna 1,2,1,2 = 1,5 di media.
    // Su SPINNERINO questo identico bug era costato un giro a vuoto.
    #define GOI_MAX_PASSI 6          // fino a ~10 fps di disegno la velocita' regge
    int64_t emul_acc = 0;
    int64_t t_prec   = esp_timer_get_time();

    for (;;) {
        const int64_t t0 = esp_timer_get_time();
        int64_t dt = t0 - t_prec;
        t_prec = t0;
        if (dt < 0 || dt > 500000) dt = FRAME_US;     // rientro da una pausa lunga

        emul_acc += dt;
        int passi = (int)(emul_acc / FRAME_US);
        if (passi > GOI_MAX_PASSI) { passi = GOI_MAX_PASSI; emul_acc = 0; }
        else                       { emul_acc -= (int64_t)passi * FRAME_US; }

        for (int i = 0; i < passi; i++) goi_run_frame();

        goi_render();
        goi_scale();
        goi_flush();
        if (ppa_direct) goi_vol_bar_pannello();

        fcount++;

        if (bt_get_buttons() & B_START) {
            if (!start_held_since) start_held_since = esp_timer_get_time();
            else if (esp_timer_get_time() - start_held_since >= 3000000) break;
        } else start_held_since = 0;

        // Se il disegno e' finito in anticipo si cede la CPU fino al quadro
        // successivo: cosi' il ciclo non supera i 60 Hz e non ruba tempo
        // all'audio. Se invece si e' in ritardo non si aspetta per niente —
        // ma un tick ogni tanto va ceduto lo stesso, o il watchdog protesta.
        const int64_t resta = FRAME_US - (esp_timer_get_time() - t0);
        if (resta > 2000)            vTaskDelay(pdMS_TO_TICKS((resta - 1000) / 1000));
        else if ((fcount & 15) == 0) vTaskDelay(1);
    }

    lcd.clear_fb_black();
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

void goindol_start(void)
{
    xTaskCreatePinnedToCore(goi_task, "goindol", 16384, nullptr, 5, nullptr, 1);
}

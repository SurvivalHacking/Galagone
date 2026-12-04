// ============================================================================
// pang.cpp — PANG / Buster Bros (Mitchell 1989) sul CABINATONE, set «pang».
//
// ⭐⭐ L'EMULAZIONE e' la trascrizione di quella che gira su SPINNERINO PLUS
// (`BACKUP SPINNERINO PLUS\SPINNERINO\machines\pang\`)
// ([[feedback_porta_non_riprogettare]]): bus del Z80, EEPROM, OKI6295, YM2413,
// tilemap e sprite sono presi VERBATIM. Cambiano le cose che l'ambiente impone,
// e su questo gioco una di esse **semplifica** invece di complicare.
//
// L'hardware, letto in `src/mame/capcom/mitchell.cpp`:
//   Z80(config, m_maincpu, XTAL(16'000'000) / 2);              // 8 MHz
//   m_maincpu->set_addrmap(AS_OPCODES, &mitchell_state::decrypted_opcodes_map);
//   TIMER(config, "scantimer").configure_scanline(FUNC(mitchell_irq), ...);
//   EEPROM_93C46_16BIT(config, m_eeprom);
//   screen.set_refresh_hz(57.42);                              // verified on PCB
//   screen.set_visarea(8*8, (64-8)*8-1, 1*8, 31*8-1);          // 384x240
//   PALETTE(config, m_palette).set_format(palette_device::xRGB_444, 2048);
//   OKIM6295(config, m_oki, XTAL(16'000'000)/16, PIN7_HIGH);   // 1 MHz
//   YM2413(config, "ymsnd", XTAL(16'000'000) / 4);             // 4 MHz
//   GAME( 1989, pang, 0, pang, pang, ..., ROT0, "Mitchell", "Pang (World)" )
//
// ============================================================================
// ⭐ QUI IL RENDER E' PIU' SEMPLICE CHE SUL SORGENTE, e vale la pena dirlo
// ============================================================================
// PANG e' **ROT0**, cioe' orizzontale. Su SPINNERINO il pannello e' montato
// girato, quindi quel porting rende il quadro nativo in un buffer e poi lo
// **ruota di 90 gradi e lo STIRA** a tutto schermo, riga per riga — due
// passaggi su 180 KB, con tanto di nota che «non regge i 57 fps».
// Qui niente di tutto questo: il quadro si disegna direttamente nel
// framebuffer e a scalarlo ci pensa il PPA. Un passaggio invece di due.
// 👉 Non e' una riprogettazione: e' la stessa immagine per una strada che su
// questa console esiste e la' no.
//
// ⭐⭐ IL QUADRO RIEMPIE TUTTI I 600 px DI ALTEZZA
// Il PPA scala a passi di 1/16, quindi le altezze possibili sono `240 x b/16`.
// Per fare **600** serve `b = 40` esatto: nessun avanzo, nessuna banda nera
// sopra o sotto. La larghezza in 4:3 pieno sarebbe 800, ma `384 x a/16 = 800`
// vorrebbe `a = 33,33` che il PPA non sa fare: si prende **a = 33 -> 792**,
// cioe' un rapporto di **1,32** contro 1,3333 — **l'1% di differenza**, che a
// occhio non si vede, mentre le due bande nere da 30 px si vedevano.
// 👉 Prima era 720 x 540 (4:3 esatto ma con le bande). La scelta e' stata
//    dell'utente: «PANG deve coprire tutti i 600px».
//
// ============================================================================
// ⛔⛔ IL FRAME DURA 17.422 us, NON 16.667
// ============================================================================
// `screen.set_refresh_hz(57.42)` — «verified on PCB». A 60 Hz il gioco andrebbe
// il 4,5% piu' veloce del vero. Qui il ciclo usa **17.422 us**, che e' il
// periodo reale: e' lo stesso numero che il porting sorgente mette nel suo
// `freeRunPeriodUs()`.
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
  #define PG_HAS_PPA 1
#else
  #define PG_HAS_PPA 0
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
#include "eeprom93c46.h"
#include "pang.h"

extern "C" {
#include "cpus/z80/Z80.h"
}
#include "z80_bus.h"

// Il core YM2413 (OPLL): header-only, portato dal porting SPINNERINO.
#include "machines/pang/ym2413.h"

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
#define PG_W     384
#define PG_H     240
#define PG_ROT_PPA PPA_SRM_ROTATION_ANGLE_0    // ⭐ ROT0: niente rotazione
#define GW    792                              // 384 x 2,0625 (33/16)
#define GH    600                              // 240 x 2,5    (40/16) = TUTTO il pannello
#define PG_OX ((LCD_H_RES - GW) / 2)           // 116
#define PG_OY ((LCD_V_RES - GH) / 2)           // 0 — niente bande sopra/sotto

#define FRAME_US 17422                         // 57,42 Hz, dal machine_config

// ── Memoria emulata (lo stesso taglio del sorgente) ──
//   0x0000 tavolozza (DUE banchi da 2 KB)   $C000-$C7FF
//   0x1000 RAM dei colori                   $C800-$CFFF
//   0x1800 VRAM                             $D000-$DFFF (banco video 0)
//   0x2800 RAM degli oggetti                $D000-$DFFF (banco video 1)
//   0x3800 RAM di lavoro                    $E000-$FFFF
#define PG_PAL   0x0000
#define PG_COL   0x1000
#define PG_VRAM  0x1800
#define PG_OBJ   0x2800
#define PG_WORK  0x3800
#define PG_MEM_SIZE 0x5800

// ── I file sulla SD (le stesse dimensioni che scrive romconv_pang.py) ──
#define PG_OPFX_SZ   0x08000
#define PG_DTFX_SZ   0x08000
#define PG_OPBK_SZ   0x20000
#define PG_DTBK_SZ   0x20000
#define PG_CHARS_SZ  0x80000
#define PG_SPR_SZ    0x40000
#define PG_OKI_SZ    0x20000
#define PG_NUM_BANKS 8
// ⚠️ La META' dei caratteri e degli sprite: e' la stessa grandezza che
// `romconv_pang.py` usa per compattare i due vuoti della regione di MAME. Se
// cambia una, cambia l'altra ([[feedback_costante_del_primo_caso]]).
#define PG_CHARS_HALF   0x40000
#define PG_SPRITES_HALF 0x20000
// ⛔⛔⛔ E DUE MASCHERE, che non sono prudenza: sono una CONSEGUENZA della
// compattazione. Nella regione di MAME i piani bassi dei caratteri occupano
// mezzo megabyte (32.768 tile x 16 byte) di cui la seconda meta' e' il VUOTO;
// qui quel vuoto non c'e', quindi un codice di tile oltre i 16.384 non
// leggerebbe il vuoto ma i **piani alti**, cioe' grafica sbagliata — e, sul
// bordo, memoria fuori dal buffer. Il codice della tilemap viene dalla VRAM e
// il gioco puo' scriverci qualunque cosa ([[feedback_68000_indirizzo_dispari_corrompe_heap]]:
// le maschere copiate da MAME valgono per le dimensioni di MAME).
// ⚠️ Se un giorno si smettesse di compattare, queste due righe vanno tolte
// INSIEME al cambio in `romconv_pang.py`.
#define PG_CHAR_MASK    0x3FFF      // 16.384 tile nella meta' che c'e'
#define PG_SPRITE_MASK  0x07FF      // 2.048 sprite (spritelayout del driver)

// Z80 a 8 MHz, quadro da 17.422 us -> 139.376 cicli. Il porting sorgente conta
// ISTRUZIONI (28.000 per quadro, ~5 cicli l'una) e quel numero e' tarato sul
// cabinato: si trascrive invece di rifarlo ([[feedback_porta_non_riprogettare]]).
#define PG_STEPS_PER_FRAME 28000

// ---------------------------------------------------------------- stato
static Z80       cpu;
static uint8_t  *memory = nullptr;
static uint8_t  *rom_opfx = nullptr, *rom_dtfx = nullptr;   // 32 KB ciascuno
static uint8_t  *rom_opbk = nullptr, *rom_dtbk = nullptr;   // 128 KB ciascuno (PSRAM)
static uint8_t  *bank_op = nullptr,  *bank_dt = nullptr;    // 16 KB in RAM INTERNA
static uint8_t   bank_cached = 0xFF;
static uint8_t  *gfx_chars = nullptr, *gfx_spr = nullptr, *oki_rom = nullptr;
static uint16_t *pal_cache = nullptr;                       // 128 x 16 colori RGB565

static uint16_t *fb      = nullptr;
static uint16_t *gamebuf = nullptr;
static size_t    fb_sz = 0, gb_sz = 0;
static void     *panel_fb = nullptr;
#if PG_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
static bool      ppa_ok = false;
#endif
static bool      ppa_direct = false;

static uint8_t   bank_index = 0, video_bank = 0, palette_bank = 0;
static uint8_t   flipscreen = 0, irq_source = 0, vblank = 0;
static uint8_t   oki_bank = 0, ym_addr = 0;
static int       oki_cmd = -1;

static Eeprom93C46 eeprom;
static uint8_t   ee_cs = 0, ee_clk = 0, ee_di = 0;

static Ym2413    opll;

static void pg_text_direct(int x, int y, const char *s, uint16_t fg, int SC);

// ============================================================ dati dalla SD
static void pg_switch_bank(uint8_t idx);

static bool pg_carica_sd(char *err, size_t errlen)
{
    if (!sd_mount_ready()) { snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED")); return false; }

    struct { const char *nome; size_t n; uint8_t **dst; bool interna; } F[] = {
        // ⭐ L'ORDINE CONTA. Il 94% dei fetch sta nella finestra BANCATA
        // $8000-$BFFF: la sua cache DEVE stare in RAM interna o l'emulazione va
        // al rallentatore. Si prenota per PRIMA, come lo stack di un task
        // ([[feedback_stack_task_prenotato_per_primo]]).
        { "op_fixed.bin",   PG_OPFX_SZ,  &rom_opfx,  true  },
        { "data_fixed.bin", PG_DTFX_SZ,  &rom_dtfx,  true  },
        { "op_banks.bin",   PG_OPBK_SZ,  &rom_opbk,  false },
        { "data_banks.bin", PG_DTBK_SZ,  &rom_dtbk,  false },
        { "chars.bin",      PG_CHARS_SZ, &gfx_chars, false },
        { "sprites.bin",    PG_SPR_SZ,   &gfx_spr,   false },
        { "oki.bin",        PG_OKI_SZ,   &oki_rom,   false },
    };

    // la cache del banco attivo: 32 KB, i piu' caldi del gioco
    bank_op = (uint8_t *)heap_caps_malloc(0x4000, MALLOC_CAP_INTERNAL);
    bank_dt = (uint8_t *)heap_caps_malloc(0x4000, MALLOC_CAP_INTERNAL);
    if (!bank_op) bank_op = (uint8_t *)heap_caps_malloc(0x4000, MALLOC_CAP_SPIRAM);
    if (!bank_dt) bank_dt = (uint8_t *)heap_caps_malloc(0x4000, MALLOC_CAP_SPIRAM);
    if (!bank_op || !bank_dt) { snprintf(err, errlen, TR("RAM ESAURITA (cache banco)", "RAM FULL (bank cache)")); return false; }

    char p[64];
    for (int i = 0; i < 7; i++) {
        *F[i].dst = nullptr;
        if (F[i].interna)
            *F[i].dst = (uint8_t *)heap_caps_malloc(F[i].n, MALLOC_CAP_INTERNAL);
        if (!*F[i].dst)
            *F[i].dst = (uint8_t *)heap_caps_malloc(F[i].n, MALLOC_CAP_SPIRAM);
        if (!*F[i].dst) { snprintf(err, errlen, TR("MEMORIA ESAURITA (%s)", "OUT OF MEMORY (%s)"), F[i].nome); return false; }
        snprintf(p, sizeof p, "/sdcard/pang/%s", F[i].nome);
        if (sd_read_exact(p, *F[i].dst, F[i].n) != F[i].n) {
            snprintf(err, errlen, TR("MANCA/ERRATO %s", "MISSING/BAD %s"), F[i].nome);
            return false;
        }
    }

    // La tavolozza convertita: 128 set da 16 colori, rifatta una volta per
    // quadro invece che a ogni cambio di tile.
    pal_cache = (uint16_t *)heap_caps_malloc(128 * 16 * 2, MALLOC_CAP_SPIRAM);
    if (!pal_cache) { snprintf(err, errlen, TR("PSRAM ESAURITA (tavolozza)", "PSRAM FULL (palette)")); return false; }

    bank_cached = 0xFF;
    pg_switch_bank(0);
    return true;
}

// ============================================================ audio: OKI6295 + YM2413
#define AUD_RATE   PCE_SAMPLERATE          // 32000
#define AUD_CHUNK  64
// ⭐ Il guadagno finale. Il sorgente tosa a ±1200 perche' il suo mixer scala di
// suo; qui `audio_pce_write` vuole campioni a fondo scala, quindi si moltiplica
// per 16 — il picco misurato resta ben sotto la tosatura. E' il punto di
// taratura del volume di questo gioco.
#define PG_GAIN    16

struct OkiVoice {
    bool     playing;
    uint32_t base, sample, count;
    int      vol, signal, sigPrev, step;
};
static OkiVoice okiV[4];
static uint32_t okiPhase = 0;
static int      okiLpf = 0;
static int     *okiDiff = nullptr;          // 49 x 16
static const int8_t  okiIndexShift[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };
static const uint8_t okiVolTab[16] = { 32, 22, 16, 11, 8, 6, 4, 3, 2, 0, 0, 0, 0, 0, 0, 0 };

static int16_t *aud_out = nullptr;
static bool     audio_ok = false;

static inline uint8_t oki_rd(uint32_t a) { return oki_rom[a & (PG_OKI_SZ - 1)]; }

static void oki_init_table(void)
{
    if (okiDiff) return;
    okiDiff = (int *)heap_caps_malloc(49 * 16 * sizeof(int), MALLOC_CAP_SPIRAM);
    if (!okiDiff) return;
    static const int8_t nbl2bit[16][4] = {
        { 1,0,0,0},{ 1,0,0,1},{ 1,0,1,0},{ 1,0,1,1},{ 1,1,0,0},{ 1,1,0,1},{ 1,1,1,0},{ 1,1,1,1},
        {-1,0,0,0},{-1,0,0,1},{-1,0,1,0},{-1,0,1,1},{-1,1,0,0},{-1,1,0,1},{-1,1,1,0},{-1,1,1,1}
    };
    for (int st = 0; st <= 48; st++) {
        const int sv = (int)floor(16.0 * pow(11.0 / 10.0, (double)st));
        for (int nb = 0; nb < 16; nb++)
            okiDiff[st * 16 + nb] = nbl2bit[nb][0] * (sv * nbl2bit[nb][1]
                                                    + sv / 2 * nbl2bit[nb][2]
                                                    + sv / 4 * nbl2bit[nb][3]
                                                    + sv / 8);
    }
}

static void oki_reset(void)
{
    memset(okiV, 0, sizeof okiV);
    oki_cmd = -1; okiPhase = 0; okiLpf = 0;
}

// Il protocollo dell'OKI6295: un primo byte col bit 7 alto latcha il numero del
// campione, il secondo dice su quali voci suonarlo e a che volume.
static void oki_write(uint8_t cmd)
{
    if (oki_cmd != -1) {
        const int mask = cmd >> 4;
        const uint32_t bankbase = oki_bank ? 0x10000u : 0;
        for (int v = 0; v < 4; v++) if ((mask >> v) & 1) {
            OkiVoice &V = okiV[v];
            if (V.playing) continue;
            const uint32_t hb = bankbase + (uint32_t)oki_cmd * 8;
            uint32_t start = ((uint32_t)oki_rd(hb) << 16) | ((uint32_t)oki_rd(hb + 1) << 8) | oki_rd(hb + 2);
            uint32_t stop  = ((uint32_t)oki_rd(hb + 3) << 16) | ((uint32_t)oki_rd(hb + 4) << 8) | oki_rd(hb + 5);
            start &= 0x3FFFF; stop &= 0x3FFFF;
            if (start < stop) {
                V.playing = true;
                V.base = bankbase + start;
                V.sample = 0;
                V.count = 2 * (stop - start + 1);
                V.signal = 0; V.step = 0; V.sigPrev = 0;
                V.vol = okiVolTab[cmd & 0x0F];
            }
        }
        oki_cmd = -1;
    } else if (cmd & 0x80) {
        oki_cmd = cmd & 0x7F;
    } else {
        const int mask = cmd >> 3;
        for (int v = 0; v < 4; v++) if ((mask >> v) & 1) okiV[v].playing = false;
    }
}

static void pg_audio_block(void)
{
    // L'OKI gira a 7.576 Hz (1 MHz / 132 col piedino 7 alto) e si ricampiona.
    static const uint32_t OKI_STEP = (7576u * 4096) / AUD_RATE;
    for (int i = 0; i < AUD_CHUNK; i++) {
        okiPhase += OKI_STEP;
        while (okiPhase >= 4096) {
            okiPhase -= 4096;
            for (int v = 0; v < 4; v++) {
                OkiVoice &V = okiV[v];
                if (!V.playing) continue;
                V.sigPrev = V.signal;
                const uint8_t b = oki_rd(V.base + (V.sample >> 1));
                const int nib = (V.sample & 1) ? (b & 0x0F) : (b >> 4);
                V.signal += okiDiff[V.step * 16 + (nib & 15)];
                if (V.signal > 2047) V.signal = 2047; else if (V.signal < -2048) V.signal = -2048;
                V.step += okiIndexShift[nib & 7];
                if (V.step > 48) V.step = 48; else if (V.step < 0) V.step = 0;
                if (++V.sample >= V.count) V.playing = false;
            }
        }
        const int frac = (int)okiPhase;
        int acc = 0;
        for (int v = 0; v < 4; v++) {
            OkiVoice &V = okiV[v];
            if (!V.playing) continue;
            const int interp = V.sigPrev + (((V.signal - V.sigPrev) * frac) >> 12);
            acc += interp * V.vol;
        }
        const int raw = acc >> 2;
        okiLpf += ((raw - okiLpf) * 3) >> 2;
        const int okiSample = okiLpf >> 6;
        const int ymSample  = opll.calc() >> 4;
        int32_t v = (int32_t)(okiSample + ymSample) * PG_GAIN;
        if (v >  32767) v =  32767;
        if (v < -32768) v = -32768;
        aud_out[i * 2] = aud_out[i * 2 + 1] = (int16_t)v;
    }
    audio_pce_write(aud_out, AUD_CHUNK);
}

static void pg_audio_init(void)
{
    aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!aud_out) return;
    oki_init_table();
    if (!okiDiff) return;
    oki_reset();
    opll.init(AUD_RATE);
    audio_pce_begin();
    audio_ok = true;
}

static void pg_audio_task(void *arg) { (void)arg; for (;;) pg_audio_block(); }

// ============================================================ bus del Z80
// ⭐⭐ KABUKI: gli OPCODE e i DATI vengono da DUE immagini diverse della stessa
// ROM, gia' decifrate sul PC. E' la stessa forma della doppia mappa di Gigas,
// ma qui le due meta' non sono due zone di un'unica regione: sono due file.
static void pg_switch_bank(uint8_t idx)
{
    idx &= (PG_NUM_BANKS - 1);
    if (idx == bank_cached) return;
    bank_cached = idx;
    if (!bank_op || !bank_dt || !rom_opbk || !rom_dtbk) return;
    const size_t base = (size_t)idx * 0x4000;
    memcpy(bank_op, rom_opbk + base, 0x4000);
    memcpy(bank_dt, rom_dtbk + base, 0x4000);
}

static uint8_t pg_rd(uint16_t a)
{
    if (a < 0x8000) return rom_dtfx[a];
    if (a < 0xC000) {
        if (bank_index == bank_cached) return bank_dt[a - 0x8000];
        return rom_dtbk[(size_t)bank_index * 0x4000 + (a - 0x8000)];
    }
    if (a < 0xC800) return memory[PG_PAL + (a - 0xC000) + (palette_bank ? 0x800 : 0)];
    if (a < 0xD000) return memory[PG_COL + (a - 0xC800)];
    if (a < 0xE000) return memory[(video_bank ? PG_OBJ : PG_VRAM) + (a - 0xD000)];
    return memory[PG_WORK + (a - 0xE000)];
}

static uint8_t pg_op(uint16_t a)
{
    if (a < 0x8000) return rom_opfx[a];
    if (a < 0xC000) {
        if (bank_index == bank_cached) return bank_op[a - 0x8000];
        return rom_opbk[(size_t)bank_index * 0x4000 + (a - 0x8000)];
    }
    return pg_rd(a);
}

static void pg_wr(uint16_t a, uint8_t v)
{
    if (a < 0xC000) return;                        // ROM
    if (a < 0xC800) { memory[PG_PAL + (a - 0xC000) + (palette_bank ? 0x800 : 0)] = v; return; }
    if (a < 0xD000) { memory[PG_COL + (a - 0xC800)] = v; return; }
    if (a < 0xE000) { memory[(video_bank ? PG_OBJ : PG_VRAM) + (a - 0xD000)] = v; return; }
    memory[PG_WORK + (a - 0xE000)] = v;
}

// ============================================================ MANOPOLA EC11
// ⭐⭐ PANG NON E' UN GIOCO A PADDLE: il personaggio si muove con SINISTRA e
// DESTRA digitali, non con una posizione assoluta. Quindi la manopola non puo'
// pilotare un valore: va TRADOTTA in pressioni.
//
// La traduzione e' quella del porting sorgente (`pang.h`,
// `ec11PulseHoldMs() = 100`): a ogni transizione di quadratura la direzione
// corrispondente resta PREMUTA per ~100 ms. Il perche' dei 100 ms e' scritto
// li' e vale identico qui: **il Z80 legge IN1 molte volte per quadro**, e un
// impulso lungo un quadro solo verrebbe perso o contato a caso. 100 ms sono
// ~6 quadri: il gioco lo vede di sicuro.
//
// ⭐ La durata segue la SENSIBILITA' del menu IMPOSTAZIONI con la stessa
// formula del sorgente (`ec11HoldMsEff`): `base * livello / 5`, minimo 15 ms —
// livello 5 = i 100 ms di fabbrica, livello 10 = corsa doppia per scatto.
//
// ⛔ Il joystick NON viene sostituito: le due sorgenti si SOMMANO in OR dentro
// `pg_readInput(1)`. Chi ha il mobile con la manopola e chi gioca col pad
// usano lo stesso codice ([[feedback_guardia_sbagliata_sull_input]]: una
// guardia che sceglie UNA sola sorgente e' il modo classico per spegnere
// l'altra senza accorgersene).
#define PG_EC11_HOLD_MS 100

static int32_t  ec11_prev_cnt  = 0;
static int8_t   ec11_dir_held  = 0;             // -1 sinistra, +1 destra, 0 fermo
static int64_t  ec11_hold_fino = 0;             // us, esp_timer

// Si chiama UNA VOLTA PER QUADRO (non a ogni lettura di IN1: il Z80 ne fa
// centinaia e pagherebbe un `esp_timer_get_time()` ciascuna per niente).
static void pg_ec11_aggiorna(void)
{
    const int32_t cnt = ec11_conteggio();
    const int32_t d   = cnt - ec11_prev_cnt;
    ec11_prev_cnt     = cnt;

    const int64_t ora = esp_timer_get_time();
    if (d != 0) {
        int hold = (PG_EC11_HOLD_MS * ec11_sens_livello()) / 5;
        if (hold < 15) hold = 15;
        ec11_dir_held  = (d > 0) ? +1 : -1;
        ec11_hold_fino = ora + (int64_t)hold * 1000;
    } else if (ora >= ec11_hold_fino) {
        ec11_dir_held = 0;
    }
}

static uint8_t pg_readInput(int which)
{
    const uint8_t raw = bt_get_buttons();
    if (which == 0) {                              // gettone e start
        uint8_t v = 0xFF;
        if (raw & B_COIN)  v &= ~0x80;
        if (raw & B_START) v &= ~0x08;
        return v;
    }
    if (which == 1) {                              // joystick e tiro del 1P
        uint8_t v = 0xFF;
        if (raw & B_UP)    v &= ~0x80;
        if (raw & B_DOWN)  v &= ~0x40;
        if (raw & B_LEFT)  v &= ~0x20;
        if (raw & B_RIGHT) v &= ~0x10;
        if (raw & B_FIRE)  v &= ~0x08;
        if (ec11_dir_held < 0) v &= ~0x20;      // ⭐ la MANOPOLA, in OR col joystick
        if (ec11_dir_held > 0) v &= ~0x10;
        return v;
    }
    return 0xFF;
}

static uint8_t pg_in(uint16_t port)
{
    switch (port & 0xFF) {
        case 0x00: return pg_readInput(0);
        case 0x01: return pg_readInput(1);
        case 0x02: return pg_readInput(2);
        case 0x05: {
            // `port5_r`: bit0 = irq_source, bit3 = VBLANK **vero** (segnale dello
            // schermo, indipendente da irq_source), bit7 = uscita dell'EEPROM.
            // Il resto e' il livello di riposo.
            uint8_t v = 0x76;
            if (irq_source) v |= 0x01;
            if (vblank)     v |= 0x08;
            if (ee93c46_do(&eeprom)) v |= 0x80;
            return v;
        }
    }
    return 0xFF;
}

static void pg_out(uint16_t port, uint8_t v)
{
    switch (port & 0xFF) {
        // `gfxctrl_w`: bit 2 = flip, bit 4 = banco dell'OKI, bit 5 = banco della
        // tavolozza.
        case 0x00: palette_bank = (v >> 5) & 1;
                   flipscreen   = (v >> 2) & 1;
                   oki_bank     = (v >> 4) & 1;   break;
        case 0x02: bank_index = v & (PG_NUM_BANKS - 1); pg_switch_bank(bank_index); break;
        case 0x03: opll.writeReg(ym_addr, v); break;
        case 0x04: ym_addr = v; break;
        case 0x05: oki_write(v); break;
        case 0x06: break;                          // DMA 86S105, non emulata
        case 0x07: video_bank = v & 1; break;
        // ⭐ L'EEPROM 93C46 e' quella del progetto (`eeprom93c46.cpp`, scritta
        // per il CPS-2 di 1944): il porting sorgente ne ha una propria copia
        // inline, ma una seconda implementazione della stessa cosa divergerebbe
        // ([[feedback_full33_compiled_file_check]]).
        // ⚠️ Quella API vuole le tre linee INSIEME, quindi lo stato si tiene qui
        // e si richiama a ogni cambio.
        case 0x08: ee_cs  = v & 1; ee93c46_write_lines(&eeprom, ee_cs, ee_clk, ee_di); break;
        case 0x10: ee_clk = v & 1; ee93c46_write_lines(&eeprom, ee_cs, ee_clk, ee_di); break;
        case 0x18: ee_di  = v & 1; ee93c46_write_lines(&eeprom, ee_cs, ee_clk, ee_di); break;
    }
}

static const Z80Bus PG_BUS = { pg_rd, pg_wr, pg_in, pg_out, pg_op };

// ============================================================ disegno
// ⭐ Qui si disegna DIRETTAMENTE nel framebuffer 384x240: niente buffer
// intermedio, niente rotazione, niente stiramento (vedi il blocco in cima).
//
// La tavolozza e' **xRGB444 in RAM**, due byte per colore, e la scrive il gioco:
// non c'e' nessuna PROM. ⛔ I colori restano NATIVI — il pannello DSI li vuole
// cosi', mentre l'header di SPINNERINO li scambia per il suo display SPI.
// ⛔⛔ LA CONVERSIONE E' `pal4bit`, NON «moltiplica per due».
// `palette_device::xRGB_444` porta ogni nibble a 8 bit con **`(x << 4) | x`**
// (cioe' x*17), non con x*16: il 15 deve diventare 255, non 240. Il porting
// sorgente fa `r*2` sui 5 bit, che e' `x*16` mascherato, e sbaglia ogni tinta
// di una o due unita' — abbastanza perche' **ogni pixel acceso** risulti diverso
// dallo screenshot di MAME pur essendo l'immagine giusta.
// ⭐ E' la stessa firma gia' vista su GIGAS: conteggi e forme giuste, tinte no
// ([[feedback_mame_driver_source]], corollario Arkanoid).
static inline uint16_t pg_rgb444(uint16_t c)
{
    const int r = (c >> 8) & 0xF, g = (c >> 4) & 0xF, b = c & 0xF;
    const int r8 = (r << 4) | r, g8 = (g << 4) | g, b8 = (b << 4) | b;
    return (uint16_t)(((r8 & 0xF8) << 8) | ((g8 & 0xFC) << 3) | (b8 >> 3));
}

static void pg_build_pal(void)
{
    for (int i = 0; i < 128 * 16; i++) {
        const uint16_t c = memory[PG_PAL + i * 2] | (memory[PG_PAL + i * 2 + 1] << 8);
        pal_cache[i] = pg_rgb444(c);
    }
}

// Sprite 16x16 a 4 piani, con le colonne in un ordine tutto suo.
static inline uint8_t pg_sprite_pixel(uint16_t code, int x, int y)
{
    static const int xoff[16] = {0,1,2,3,8,9,10,11,256,257,258,259,264,265,266,267};
    const uint32_t base = (uint32_t)(code & PG_SPRITE_MASK) * 64;
    const int bb = y * 16 + xoff[x];
    const uint32_t bi  = base + (bb >> 3);
    const int      sh  = 7 - (bb & 7);
    const uint32_t bi4 = base + ((bb + 4) >> 3);
    const int      sh4 = 7 - ((bb + 4) & 7);
    const uint8_t lo  = gfx_spr[bi];
    const uint8_t lo4 = gfx_spr[bi4];
    const uint8_t hi  = gfx_spr[PG_SPRITES_HALF + bi];
    const uint8_t hi4 = gfx_spr[PG_SPRITES_HALF + bi4];
    return (uint8_t)(((lo >> sh) & 1)
                  | (((lo4 >> sh4) & 1) << 1)
                  | (((hi >> sh) & 1) << 2)
                  | (((hi4 >> sh4) & 1) << 3));
}

static void pg_draw_sprites(void)
{
    for (int offs = 0x1000 - 0x40; offs >= 0; offs -= 0x20) {
        const uint8_t c0 = memory[PG_OBJ + offs];
        const uint8_t at = memory[PG_OBJ + offs + 1];
        const int color = at & 0x0F;
        const int sx = memory[PG_OBJ + offs + 3] + ((at & 0x10) << 4);
        const int sy = ((memory[PG_OBJ + offs + 2] + 8) & 0xFF) - 8;
        const uint16_t code = (uint16_t)(c0 + ((at & 0xE0) << 3));
        const int fy = sy - 8;
        const uint16_t *pal = &pal_cache[(color & 0x0F) * 16];
        for (int yy = 0; yy < 16; yy++) {
            const int gy = fy + yy;
            if (gy < 0 || gy >= PG_H) continue;
            uint16_t *dst = fb + (size_t)gy * PG_W;
            for (int xx = 0; xx < 16; xx++) {
                const int gx = sx + xx - 64;
                if (gx < 0 || gx >= PG_W) continue;
                const uint8_t pen = pg_sprite_pixel(code, xx, yy);
                if (pen == 15) continue;               // pixel trasparente
                dst[gx] = pal[pen];
            }
        }
    }
}

// ⛔⛔⛔ DUE COSE CHE IL PORTING SORGENTE NON FA, e sono la stessa riga del
// driver: `screen_update` riempie il quadro con **pen 0** e poi disegna una
// tilemap **TRASPARENTE SUL PEN 15**:
//     bitmap.fill(0, cliprect);
//     m_bg_tilemap->draw(screen, bitmap, cliprect, 0, 0);
//     ...
//     m_bg_tilemap->set_transparent_pen(15);                  // video_start
// Disegnando anche il pen 15 si copre il fondo con del nero: sul titolo erano
// **20.968 pixel** diversi da MAME, tutti la stessa sostituzione. Il fondo non
// e' «nero», e' la voce 0 della tavolozza — su Pang vale 0x0111, un grigio
// scurissimo che a occhio sembra nero e nel confronto no.
// ⭐ L'ha trovato il confronto pixel per pixel, non la lettura: l'immagine
// sembrava giusta ([[feedback_dump_framebuffer_first]]).
// ============================================================ barra del volume
// ⛔⛔ PRIMA stava sul BORDO DESTRO del pannello, verticale (MARG 16 / SPES 24 /
// LUNG 525, scritta dopo il PPA dentro `lcd.get_frame_buffer()`). Quella e' la
// geometria dei giochi a pannello GIRATO — Raiden, Arkanoid 2, Gigas, Goindol,
// Bomb Bee: li' il monitor fa mezzo giro, quindi una barra verticale a destra
// il giocatore la vede IN ALTO. **Pang e' ROT0 e il pannello NON si gira**
// (`verticale = false` in spinner_menu.cpp), percio' restava di lato per davvero.
// E' il corollario ARKANOID 2 di [[feedback_barra_volume_player_autonomi]]: il
// criterio per scegliere da chi copiare non e' il quadro nativo, e' **come sta
// il monitor**.
// ✅ Trascritta da `gh_draw_vol_bar()` di ghouls.cpp — stesso quadro nativo largo
// 384 e stesso pannello dritto — con le sue costanti tali e quali (BW 240, BH 9,
// BY 4, gli stessi colori): [[feedback_porta_non_riprogettare]].
// ⚠️ Va dentro `fb` alla risoluzione NATIVA, come ULTIMA cosa del quadro, non sul
// framebuffer del pannello: cosi' passa dal PPA insieme al gioco e non puo'
// esistere un quadro in cui il gioco c'e' e la barra no
// ([[feedback_vol_bar_no_flicker]]). Qui e' anche l'unica strada possibile —
// `GH` vale 600, cioe' **tutto il pannello**, e sopra il gioco non c'e' nessuna
// banda nera in cui scrivere.
static void pg_draw_vol_bar(void)
{
    if (!bt_vol_mode()) return;
    const int BW = 240, BH = 9, BX = (PG_W - BW) / 2, BY = 4;   // coord native
    const int vfill = BW * bt_vol_pct() / 100;
    for (int y = 0; y < BH; y++) {
        uint16_t *row = fb + (size_t)(BY + y) * PG_W + BX;
        for (int x = 0; x < BW; x++) {
            const bool border = (y < 1 || y >= BH - 1 || x < 1 || x >= BW - 1);
            row[x] = border ? 0xFFFF : (x < vfill ? 0x07E0 : 0x2104);
        }
    }
}

static void pg_render(void)
{
    pg_build_pal();

    // ⭐⭐ IL `bitmap.fill(0)` DI MAME QUI NON SERVE, E COSTAVA UN QUADRO INTERO
    // La tilemap e' 48x30 tile da 8x8 = **esattamente 384x240**: copre ogni
    // singolo pixel del framebuffer. Riempire prima e riscrivere dopo voleva
    // dire **92.160 scritture buttate per quadro** (184 KB), e il framebuffer
    // di Pang non sta in RAM interna — sono 184 KB di traffico in PSRAM.
    // Il fondo si ottiene gratis scrivendo `fondo` dove il pen e' trasparente,
    // invece di saltare il pixel: stesso risultato, meta' delle scritture.
    // ⚠️ Verificato col banco offline: **0 pixel diversi** da prima.
    const uint16_t fondo = pal_cache[0];

    for (int gy = 0; gy < PG_H; gy++) {
        const int sy = gy + 8;                         // la finestra visibile
        const int trow = sy >> 3, trc = sy & 7;
        uint16_t *dst = fb + (size_t)gy * PG_W;
        int lastCol = -1, lastColor = -1;
        uint8_t flipx = 0, lo0 = 0, lo1 = 0, hi0 = 0, hi1 = 0;
        const uint16_t *pal = pal_cache;
        for (int gx = 0; gx < PG_W; gx++) {
            const int sx = gx + 64;
            const int col = sx >> 3;
            if (col != lastCol) {
                lastCol = col;
                const int ti = trow * 64 + col;        // tilemap 64x32
                const uint16_t code = (uint16_t)(memory[PG_VRAM + 2 * ti]
                                     | (memory[PG_VRAM + 2 * ti + 1] << 8));
                const uint8_t attr = memory[PG_COL + ti];
                flipx = (attr & 0x80) ? 1 : 0;
                const int cc = attr & 0x7F;
                if (cc != lastColor) { pal = &pal_cache[cc * 16]; lastColor = cc; }
                const uint32_t cb = (uint32_t)(code & PG_CHAR_MASK) * 16 + trc * 2;
                lo0 = gfx_chars[cb];
                lo1 = gfx_chars[cb + 1];
                hi0 = gfx_chars[PG_CHARS_HALF + cb];
                hi1 = gfx_chars[PG_CHARS_HALF + cb + 1];
            }
            int tx = sx & 7; if (flipx) tx = 7 - tx;
            uint8_t pen;
            if (tx < 4) {
                pen = (uint8_t)(((lo0 >> (7 - tx)) & 1)
                             | (((lo0 >> (3 - tx)) & 1) << 1)
                             | (((hi0 >> (7 - tx)) & 1) << 2)
                             | (((hi0 >> (3 - tx)) & 1) << 3));
            } else {
                const int xx = tx - 4;
                pen = (uint8_t)(((lo1 >> (7 - xx)) & 1)
                             | (((lo1 >> (3 - xx)) & 1) << 1)
                             | (((hi1 >> (7 - xx)) & 1) << 2)
                             | (((hi1 >> (3 - xx)) & 1) << 3));
            }
            // ⛔ il pen 15 e' TRASPARENTE: sotto non c'e' altro che il fondo
            dst[gx] = (pen == 15) ? fondo : pal[pen];
        }
    }
    pg_draw_sprites();
    pg_draw_vol_bar();      // sopra a tutto, ultima cosa dentro fb
}

// ============================================================ scala + blit
static void pg_scale(void)
{
#if PG_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};
        op.in.buffer          = fb;
        op.in.pic_w           = PG_W; op.in.pic_h   = PG_H;
        op.in.block_w         = PG_W; op.in.block_h = PG_H;
        op.in.block_offset_x  = 0;    op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? PG_OX : 0;
        op.out.block_offset_y = direct ? PG_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = PG_ROT_PPA;            // ⭐ 0: il gioco e' dritto
        op.scale_x            = (float)GW / (float)PG_W;   // 720/384 = 1,875
        op.scale_y            = (float)GH / (float)PG_H;   // 540/240 = 2,25
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) { ppa_direct = direct; return; }
        ppa_ok = false;
    }
#endif
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)PG_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)PG_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)y * ystep) >> 16) * PG_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void pg_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(PG_OX, PG_OY, PG_OX + GW, PG_OY + GH, gamebuf);
}

// ============================================================ esecuzione CPU
// ⛔ `mitchell_irq` scatta a DUE scanline (0 e 240) e la linea e' di LIVELLO:
// l'IRQ si consegna appena la CPU riabilita gli interrupt, non si butta
// ([[feedback_irq_di_livello_non_si_scarta]]). Il boot fa DI...EI aspettando il
// vblank, e senza questo l'interrupt andrebbe perso.
// ⚠️ `irq_source` e `vblank` sono DUE cose diverse sulla porta 0x05: il secondo
// e' il segnale dello schermo, il primo dice quale delle due scanline ha
// generato l'interrupt.
static void pg_run_frame(void)
{
    const int META = PG_STEPS_PER_FRAME / 2;
    for (int half = 0; half < 2; half++) {
        irq_source = (half == 1) ? 1 : 0;
        vblank     = (half == 1) ? 1 : 0;
        bool pending = true;
        for (int i = 0; i < META; i++) {
            StepZ80(&cpu);
            if (pending && (cpu.IFF & IFF_1)) { IntZ80(&cpu, INT_RST38); pending = false; }
        }
    }
}

// ============================================================ testo/errori
static void pg_text_direct(int x, int y, const char *s, uint16_t fg, int SC)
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
//     stack del task audio             8.192
//     memory[] (RAM emulata)          22.528
//     cache del banco attivo          32.768   <- la piu' importante: 94% dei fetch
//     op_fixed + data_fixed           65.536   <- ripiegano in PSRAM se non ci stanno
//     aud_out                            256
//     fb (384x240x2)                 184.320   <- ripiego in PSRAM
//     ------------------------------------------
//                                    329.984 byte su ~305.000  ⚠️ NON CI STA TUTTO
// ⚠️ Ed e' previsto: i due blocchi con `if (!...) heap_caps_malloc(..., SPIRAM)`
// sono proprio `op_fixed`/`data_fixed` (il 6% dei fetch) e il framebuffer. A
// dover restare in interna sono la **cache del banco** (che si prenota per
// prima) e lo stack dei task. E' la stessa scelta del porting sorgente, dove il
// conto era ancora piu' stretto.
static void pg_task(void *arg)
{
    (void)arg;
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)PG_W * PG_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();
    // scritta di caricamento unica per tutti i giochi ARCADE, centrata:
    // "LOADING...SD" = 12 caratteri x 8 px x scala 6 = 576 px di larghezza
    // ⛔ Centrata sul PANNELLO (LCD_H_RES), non sulla finestra del gioco: e' una
    // scritta di sistema e deve stare dove sta in tutti gli altri giochi.
    pg_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                   TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    memory = (uint8_t *)heap_caps_calloc(1, PG_MEM_SIZE, MALLOC_CAP_INTERNAL);
    if (!memory) esp_restart();

    bank_index = video_bank = palette_bank = 0;
    flipscreen = irq_source = vblank = 0;
    oki_bank = ym_addr = 0; oki_cmd = -1;
    ee_cs = ee_clk = ee_di = 0;

    char err[96] = {0};
    if (!pg_carica_sd(err, sizeof err)) {
        lcd.clear_fb_black();
        pg_text_direct(40, LCD_V_RES / 2 - 60, TR("PANG: DATI NON CARICATI", "PANG: DATA NOT LOADED"), 0xF800, 3);
        pg_text_direct(40, LCD_V_RES / 2,      err,                       0xFFE0, 3);
        pg_text_direct(40, LCD_V_RES / 2 + 60, TR("COPIA LA CARTELLA pang SULLA SD", "COPY THE pang FOLDER TO THE SD"), 0xFFFF, 2);
        vTaskDelay(pdMS_TO_TICKS(6000));
        lcd.clear_fb_black();
        vTaskDelay(pdMS_TO_TICKS(100));
        esp_restart();
    }

#if PG_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    // ⭐ EEPROM VERGINE: il gioco ci trova 0xFFFF, se ne accorge e ci scrive i
    // suoi valori di partenza. E' lo stesso comportamento del cabinato nuovo.
    ee93c46_reset(&eeprom, 1);

    z80_bus_set(&PG_BUS);
    ResetZ80(&cpu);
    cpu.IAutoReset = 1;
    cpu.TrapBadOps = 0;

    bt_input_begin();                            // accende anche l'MCP23017/EC11
    ec11_prev_cnt  = ec11_conteggio();           // si parte da fermo, senza scatto finto
    ec11_dir_held  = 0;
    ec11_hold_fino = 0;

    // ⛔⛔⛔ L'AUDIO PRIMA DEL FRAMEBUFFER ([[feedback_audio_muto_e_ram_interna]])
    pg_audio_init();
    if (audio_ok) {
        // Stack 8192: il core OPLL annida parecchio.
        if (xTaskCreatePinnedToCore(pg_audio_task, "pg_audio", 8192,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            audio_ok = false;
    }

    // ⚠️ PANG si gioca col JOYSTICK, non con la manopola: sta nella lista dei
    // giochi spinner perche' e' li' che l'utente lo vuole, ma il gioco legge le
    // quattro direzioni. L'EC11 non serve, quindi niente riga d'errore se manca.
    fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    if (!fb || !gamebuf) esp_restart();
    memset(fb, 0, fb_sz); memset(gamebuf, 0, gb_sz);

    lcd.clear_fb_black();

    uint32_t fcount = 0;
    int64_t start_held_since = 0;

    // ========================================================================
    // ⛔⛔⛔ L'EMULAZIONE NON SI AGGANCIA AL DISEGNO — QUI E' GIA' SUCCESSO
    // ========================================================================
    // Questo identico gioco, sul porting SPINNERINO, e' stato «lento» per
    // un'intera giornata ([[pang_spinnerino_originale_port]]). Erano stati
    // provati: multi-step, accumulatore, cache del banco in RAM interna,
    // spin-detection, `run_frame` riscritto da MAME. **Nessuno ha cambiato
    // niente**, perche' la causa era una sola: `emulation_frame()` faceva
    // `run_frame()` e poi ASPETTAVA il render, cioe' **un quadro di gioco per
    // ogni disegno**. Il render di Pang (384x240) non sta nei 17,4 ms, quindi
    // il gioco era costretto alla cadenza del render. La cura che ha chiuso il
    // caso — e che l'utente ha approvato con «adesso e' perfetta la velocita'»
    // — e' stata disaccoppiare i due ([[feedback_multi_step_emulation]]).
    //
    // Il ciclo di prima qui faceva **esattamente lo stesso errore**. Ora
    // l'emulazione va a tempo vero: si eseguono tanti quadri di gioco quanti ne
    // servono per stare in pari, poi si disegna una volta sola.
    //
    // ⛔⛔ L'ACCUMULATORE: senza, `passi = dt / FRAME_US` e' una divisione
    // intera che a 40 fps da' 1 invece di 1,5 e resta inchiodata a 1 per ogni
    // cadenza fra 30 e 60 — cioe' il difetto di prima travestito da cura. Su
    // SPINNERINO era costato un giro a vuoto: il resto si CONSERVA.
    #define PG_MAX_PASSI 6           // fino a ~10 fps di disegno la velocita' regge
    int64_t emul_acc = 0;
    int64_t t_prec   = esp_timer_get_time();

    for (;;) {
        const int64_t t0 = esp_timer_get_time();
        int64_t dt = t0 - t_prec;
        t_prec = t0;
        if (dt < 0 || dt > 500000) dt = FRAME_US;     // rientro da una pausa lunga

        emul_acc += dt;
        int passi = (int)(emul_acc / FRAME_US);
        if (passi > PG_MAX_PASSI) { passi = PG_MAX_PASSI; emul_acc = 0; }
        else                      { emul_acc -= (int64_t)passi * FRAME_US; }

        pg_ec11_aggiorna();                      // ⭐ manopola -> SINISTRA/DESTRA
        for (int i = 0; i < passi; i++) pg_run_frame();

        pg_render();
        pg_scale();
        pg_flush();

        fcount++;

        if (bt_get_buttons() & B_START) {
            if (!start_held_since) start_held_since = esp_timer_get_time();
            else if (esp_timer_get_time() - start_held_since >= 3000000) break;
        } else start_held_since = 0;

        // In anticipo si cede la CPU fino al quadro successivo (cosi' il ciclo
        // non supera i 57,42 Hz e non ruba tempo all'audio); in ritardo non si
        // aspetta, ma un tick ogni tanto va ceduto o il watchdog protesta.
        const int64_t resta = FRAME_US - (esp_timer_get_time() - t0);
        if (resta > 2000)            vTaskDelay(pdMS_TO_TICKS((resta - 1000) / 1000));
        else if ((fcount & 15) == 0) vTaskDelay(1);
    }

    lcd.clear_fb_black();
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

void pang_start(void)
{
    xTaskCreatePinnedToCore(pg_task, "pang", 16384, nullptr, 5, nullptr, 1);
}

// ============================================================================
// c1943.cpp — 1943: THE BATTLE OF MIDWAY (Capcom 1987) su CABINATONE.
//
// Fonte dell'EMULAZIONE: MAME master, `src/mame/capcom/1943.cpp` e
// `src/mame/capcom/1943_v.cpp`, scaricati e trascritti riga per riga
// ([[feedback_verify_against_source_not_copy]]: si legge il driver, non un
// riassunto del driver).
//
// Fonte dell'ARCHITETTURA del porting: due gemelli, tutti e due gia' sul
// cabinato ([[feedback_porta_non_riprogettare]]):
//   • **RAIDEN** per la GEOMETRIA — e' 256x224 ROT270 **identico**: stesso
//     rettangolo 784x588, stessi offset 120/6, stessa barra del volume nella
//     banda nera. Non e' «un altro verticale», sono gli stessi numeri.
//   • **BLACK TIGER** per le due CPU e l'AUDIO — Capcom con gli stessi **due
//     YM2203**, stesso schema `fm.c` + sezione SSG scritta a mano, stesso task
//     audio sul core 0. Anche lui e' 256x224 con le righe che partono dalla 16.
//
// HARDWARE (dal driver, verificato riga per riga)
//   Z80 main  @ 6 MHz (24/4)    — 2 IRQ per quadro, alle righe 144 e 240
//   Z80 sound @ 3 MHz (24/8)    — 4 IRQ per quadro (righe 32, 96, 160, 224)
//   I8751     @ 3 MHz (24/8)    — **SIMULATO**, vedi sotto
//   2x YM2203 @ 1,5 MHz (24/16) — «verified on pcb»
//   video 384x262, **visibile 256x224** (set_raw: X 0..255, Y **16..239**)
//   palette da 12 PROM: 256 colori + tabelle di lookup per ogni piano
//   MAME: **ROT270**
//
// ============================================================================
// ⛔⛔⛔ L'8751 NON STA NELLA ZIP: LA PROTEZIONE E' SIMULATA
// ============================================================================
// Nella zip ci sono 36 file su 36 col CRC giusto e manca `bm.7k` (4 KB), la ROM
// interna del C8751H-88. E' la stessa situazione del c-chip di OPERATION WOLF.
// Qui pero' costa poco, e lo dice il driver stesso:
//     «The MCU is actually hooked up to a lot more than it actually uses. It
//      can potentially communicate with the audio CPU, read the current
//      vertical line and has a vblank counter. All this isn't used by the MCU
//      program, **it only exchanges a value with the main CPU**.»
// Cioe' tutta la protezione e' UN byte dentro (0xC807) e UN byte fuori (0xC007).
// La tabella delle risposte l'ha ricavata dal dump **FBNeo**
// (`src/burn/drv/pre90s/d_1943.cpp`, `Drv1943ProtRead()`, col commento «this
// data comes from a table at $21a containing 64 entries»); li' `bm.7k` e'
// marcato **BRF_OPT**, cioe' quel driver fa girare questo stesso set senza MCU.
// ⚠️ Se un domani si volesse emulare l'MCU davvero, il core MCS-51 c'e' gia' in
//    `cpus/mcs51/` (l'ha portato GOLDEN AXE): manca solo il dump.
//
// ⛔⛔ LE DUE TRAPPOLE DI QUESTO HARDWARE, scritte prima di sbagliarle
//  1. **Le righe visibili partono dalla 16**, non da 0 (`set_raw(...,262,16,240)`).
//     E' l'inquadratura che costo' un flash a BLACK TIGER: renderizzando da 0 si
//     mostrano 16 righe di overscan e se ne perdono 16 in fondo, e il piano dei
//     testi esce sfalsato di due righe di tile. Vale per TUTTI e quattro i piani.
//  2. **I nomi «bg» e «fg» del driver sono INVERTITI rispetto all'ordine di
//     disegno.** La regione `gfx2` si chiama «bg tiles» ma e' il piano di SOPRA
//     (SCR, `m_bg_tilemap`, gfx index 1); `gfx3` si chiama «fg tiles» ed e' il
//     FONDO (SCR2, `m_bg2_tilemap`, gfx index 2). Qui i due piani si chiamano
//     **SCR** e **SCR2** come li chiama l'hardware, cosi' l'ordine non si puo'
//     sbagliare leggendo il nome di un file.
// ============================================================================
// ⚡⚡ L'IDE compila tutto a -Os. Qui dentro ci sono il bus di DUE Z80 e quattro
// blitter per pixel: e' esattamente il caso in cui il pragma vale gli fps
// ([[feedback_ottimizzare_contando_accessi]] caso 4, corollario Batsugun).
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
  #define C43_HAS_PPA 1
#else
  #define C43_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "sd_rom.h"
#include "input_bt.h"
#include "font8x8.h"
#include "audio_pce.h"
#include "c1943.h"

#include "cpus/z80/Z80.h"
#include "z80_bus.h"

// core FM di MAME (fm.c trimmato a solo YM2203, lo stesso di Black Tiger).
// fm.h e' C puro e non ha guardie __cplusplus: senza extern "C" i simboli
// verrebbero cercati decorati.
extern "C" {
#include "fm.h"
}

extern jd9165_lcd lcd;

// bit gamepad (come chooser.cpp / input_bt.cpp)
#define B_LEFT  0x01
#define B_RIGHT 0x02
#define B_UP    0x04
#define B_DOWN  0x08
#define B_FIRE  0x10
#define B_START 0x20
#define B_COIN  0x40
#define B_EXTRA 0x80             // 2o pulsante: la BOMBA (il "loop" di 1943)

// ---------------------------------------------------------------- geometria
#define C43_W    256             // area visibile (set_raw: 384,0,256, 262,16,240)
#define C43_H    224
#define C43_YOFF 16              // ⭐ prima riga visibile: la 16, non la 0

// ============================================================================
// ⭐⭐ GEOMETRIA = QUELLA DI RAIDEN, E NON E' UNA COPIA A OCCHI CHIUSI.
// 1943 e Raiden hanno **lo stesso quadro nativo (256x224)** e **la stessa
// rotazione (ROT270)**: sono le due sole cose da cui dipendono la costante del
// PPA e le misure ([[feedback_costante_del_primo_caso]], corollario Raiden).
// Qui il monitor lo gira gia' il menu SHOOT'EM UP VERTICALI, quindi il PPA
// **non deve ruotare niente**: il quadro resta orizzontale nel framebuffer e si
// ingrandisce al massimo.
//     784 = 256 * 49/16   e   588 = 224 * 42/16   -> 4:3 ESATTO
// Tutt'e due multipli esatti di 1/16 (il passo del PPA): nessuna
// approssimazione, e il lato corto del pannello e' usato al 98% (588 su 600).
// Il giocatore, col monitor girato, vede **588x784**.
// ============================================================================
#define C43_ROT_PPA PPA_SRM_ROTATION_ANGLE_0
#define GW       784
#define GH       588
#define C43_OX   ((LCD_H_RES - GW) / 2)      // 120
#define C43_OY   ((LCD_V_RES - GH) / 2)      // 6

// PACING: 6 MHz / (384 * 262) = 59,6375 Hz -> 16767 us
#define FRAME_US        16767
#define MAIN_CYC_FRAME  100608               // 6.000.000 / 59,6375
#define SND_CYC_FRAME    50304               // 3.000.000 / 59,6375
#define NSLICE          64                   // fette di interleave per quadro

// bit5 di control_w = RESET del Z80 sonoro (MAME lo fa). ⚠️ Su BLACK TIGER lo
// stesso bit, implementato, aveva ucciso l'audio perche' quel gioco lo tiene
// alto: qui e' un interruttore, cosi' se l'audio nascesse muto si prova a
// spegnerlo senza cercare altrove ([[feedback_una_modifica_per_flash]]).
#define C43_SND_RESET 1

// ------------------------------------------------------------------- memoria
// Tutto cio' che e' grosso e freddo (ROM e grafica decodificata) sta in PSRAM;
// la RAM emulata, piccola e caldissima, in RAM INTERNA.
static uint8_t *rom_main = nullptr;     // 0x30000: 32K fissi + 8 banchi da 16K
static uint8_t *rom_snd  = nullptr;     // 0x10000 (la ROM e' 32K)
static uint8_t *gfx_char = nullptr;     // 2048 x 8x8   = 128K
static uint8_t *gfx_scr  = nullptr;     //  512 x 32x32 = 512K  (gfx2, piano SOPRA)
static uint8_t *gfx_scr2 = nullptr;     //  128 x 32x32 = 128K  (gfx3, FONDO)
static uint8_t *gfx_spr  = nullptr;     // 2048 x 16x16 = 512K
static uint8_t *tilerom  = nullptr;     // 0x10000: mappa SCR a 0x0000, SCR2 a 0x8000
static uint8_t *proms    = nullptr;     // 0x0c00: le 12 PROM, grezze

#define VRAM_SZ    0x0400      // 0xd000-0xd3ff codici dei caratteri
#define CRAM_SZ    0x0400      // 0xd400-0xd7ff attributi dei caratteri
#define WRAM_SZ    0x1000      // 0xe000-0xefff RAM di lavoro
#define SPRRAM_SZ  0x1000      // 0xf000-0xffff spriteram (viva)
#define SPRBUF_SZ  0x1000      // la copia CONGELATA (BUFFERED_SPRITERAM8)
#define SNDRAM_SZ  0x0800      // 0xc000-0xc7ff RAM del Z80 sonoro
#define CHARBLANK_SZ (2048 / 8)

static uint8_t *vram   = nullptr;
static uint8_t *cram   = nullptr;
static uint8_t *wram   = nullptr;
static uint8_t *sprram = nullptr;
static uint8_t *sprbuf = nullptr;
static uint8_t *sndram = nullptr;

// tavolozze gia' in RGB565, una per piano (vedi c43_build_palette)
static uint16_t *pal_char = nullptr;    // 128 voci: 32 colori x 4 pen
static uint16_t *pal_scr  = nullptr;    // 256 voci: 16 colori x 16 pen
static uint16_t *pal_scr2 = nullptr;    // 256
static uint16_t *pal_spr  = nullptr;    // 256
static uint8_t  *spr_hide = nullptr;    // 256: bit3 della PROM 0x900 (priorita')
// ⛔⛔⛔ TRASPARENZA DEL PIANO SCR: **non e' «pen 15»**, e' «il colore che esce
// dalla TABELLA vale 0x0f». Lo dice `video_start()`:
//     m_bg_tilemap->configure_groups(*m_gfxdecode->gfx(1), 0x0f);
// e `configure_groups` chiama `transpen_mask(gfx, color, transcolor)`, che
// guarda quali PEN **mappano** sul colore 0x0f nella tavolozza indiretta — non
// quali pen valgono 15. Sono due regole diverse e danno immagini diverse: col
// «pen 15» il piano SCR esce OPACO NERO e si mangia il cielo del titolo
// (misurato: 43.352 pixel diversi da MAME, poi 0).
// L'avevo scritto per analogia con blktiger invece di trascrivere il driver —
// e' esattamente cio' che vieta [[feedback_verify_against_source_not_copy]].
static uint8_t  *scr_trans = nullptr;   // 256: 1 = questo pixel e' TRASPARENTE
static uint8_t  *char_blank = nullptr;  // caratteri tutti a pen 0: si saltano
static inline bool is_blank_char(int c) { return (char_blank[c >> 3] >> (c & 7)) & 1; }

// mappa delle priorita', UN BYTE PER PIXEL (la `screen.priority()` di MAME).
// ⚠️ Serve DAVVERO e non si puo' sostituire invertendo l'ordine degli sprite:
// in `_1943_drawgfx` un pixel di sprite **marca `pri=0xff` anche quando non
// viene disegnato** perche' sta dietro al piano SCR. Cioe' uno sprite nascosto
// BLOCCA comunque quelli dopo di lui. Disegnando al contrario si perderebbe
// proprio quel caso ([[opwolf_cabinatone_port]]: la' la priorita' fra sprite
// rovesciata e' costata cinque flash).
static uint8_t *pri = nullptr;
#define PRI_SZ ((size_t)C43_W * C43_H)

// ----------------------------------------------------------- registri video
static uint16_t scr_x = 0, scr2_x = 0;   // 0xd800/01 e 0xd803/04
static uint8_t  scr_y = 0;               // 0xd802
static uint8_t  char_on = 0, obj_on = 0, bg1_on = 0, bg2_on = 0;
static int      bank_base = 0;           // control_w bit 2-4
static bool     flip_screen = false;     // control_w bit 6 (non implementato)
static bool     snd_reset = false;       // control_w bit 5

static volatile uint8_t soundlatch = 0;
static uint8_t  in_system = 0xFF, in_p1 = 0xFF, in_p2 = 0xFF;
static uint8_t  dswa = 0xF8;   // difficolta' 8 (normale), 2 crediti/2 giocatori,
                               // flip OFF, screen stop OFF, service OFF
static uint8_t  dswb = 0xFF;   // 1C/1C, 1C/1C, continue SI, demo sounds ON

// vblank: il gioco lo legge dal bit 3 di SYSTEM (ATTIVO ALTO, e' l'unico bit
// attivo alto di quella porta). Lo alza l'ultima fetta del quadro.
static volatile uint8_t vblank_bit = 0;

static Z80 cpu[2];                       // 0 = main, 1 = sound
static volatile int current_cpu = 0;

static void *ym[2] = { nullptr, nullptr };

// ------------------------------------------------------------------- video
static uint16_t *fb = nullptr, *gamebuf = nullptr;
static size_t    fb_sz = 0, gb_sz = 0;
static void     *panel_fb = nullptr;
#if C43_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
#endif
static bool ppa_ok = false, ppa_direct = false;

// ============================================================ protezione 8751
// Le 32 coppie di `Drv1943ProtRead()` di FBNeo, trascritte tali e quali.
// Fuori tabella si torna 0, come fa FBNeo: e' anche cio' che il driver di MAME
// mappa per i bootleg, dove la protezione e' stata tolta a colpi di patch
// («the bootleg expects 0x00 to be returned from the protection reads»).
static const uint8_t PROT[32][2] = {
    {0x24,0x1d}, {0x60,0xf7}, {0x01,0xac}, {0x55,0x50}, {0x56,0xe2}, {0x2a,0x58},
    {0xa8,0x13}, {0x22,0x3e}, {0x3b,0x5a}, {0x1e,0x1b}, {0xe9,0x41}, {0x7d,0xd5},
    {0x43,0x54}, {0x37,0x6f}, {0x4c,0x59}, {0x5f,0x56}, {0x3f,0x2f}, {0x3e,0x3d},
    {0xfb,0x36}, {0x1d,0x3b}, {0x27,0xae}, {0x26,0x39}, {0x58,0x3c}, {0x32,0x51},
    {0x1a,0xa8}, {0xbc,0x33}, {0x30,0x4a}, {0x64,0x12}, {0x11,0x40}, {0x33,0x35},
    {0x09,0x17}, {0x25,0x04},
};
static uint8_t prot_value = 0;

static uint8_t c43_prot_read(void)
{
    for (int i = 0; i < 32; i++) if (PROT[i][0] == prot_value) return PROT[i][1];
    return 0;
}

// ============================================================ callback Z80
// Due CPU, un solo set di callback globali (il core non passa contesto): si
// rami-fica su `current_cpu`, che run_frame aggiorna prima di ogni fetta.
static uint8_t c43_rd(uint16_t a)
{
    if (current_cpu == 0) {
        if (a < 0x8000) return rom_main[a];
        if (a < 0xc000) return rom_main[0x10000 + bank_base + (a - 0x8000)];
        if (a < 0xc800) {
            switch (a) {
                case 0xc000: return in_system | vblank_bit;   // bit3 = vblank, ALTO
                case 0xc001: return in_p1;
                case 0xc002: return in_p2;
                case 0xc003: return dswa;
                case 0xc004: return dswb;
                case 0xc007: return c43_prot_read();
                default:     return 0xFF;
            }
        }
        if (a < 0xd000) return 0xFF;                       // solo scritture
        if (a < 0xd400) return vram[a - 0xd000];
        if (a < 0xd800) return cram[a - 0xd400];
        if (a < 0xe000) return 0xFF;                       // registri di scroll
        if (a < 0xf000) return wram[a - 0xe000];
        return sprram[a - 0xf000];
    }
    // ---- Z80 sonoro
    if (a < 0x8000) return rom_snd[a];
    if (a >= 0xc000 && a < 0xc800) return sndram[a - 0xc000];
    if (a == 0xc800) return soundlatch;
    if (a == 0xd800) return 0;                             // porta verso l'MCU
    if (a >= 0xe000 && a <= 0xe001) return ym[0] ? ym2203_read(ym[0], a & 1) : 0;
    if (a >= 0xe002 && a <= 0xe003) return ym[1] ? ym2203_read(ym[1], a & 1) : 0;
    return 0xFF;
}

static void c43_wr(uint16_t a, uint8_t v)
{
    if (current_cpu == 0) {
        if (a < 0xc000) return;                            // ROM
        if (a < 0xd000) {
            switch (a) {
                case 0xc800: soundlatch = v; return;
                case 0xc804:                               // control_w
                    bank_base   = ((v & 0x1c) >> 2) * 0x4000;
                    flip_screen = (v & 0x40) != 0;
                    char_on     = (v & 0x80) ? 1 : 0;
#if C43_SND_RESET
                    // MAME: set_input_line(INPUT_LINE_RESET, (data & 0x20) ?
                    // ASSERT : CLEAR). Tenuto in reset finche' il bit resta alto.
                    if (v & 0x20) {
                        snd_reset = true;
                    } else if (snd_reset) {
                        snd_reset = false;
                        const int save = current_cpu;
                        current_cpu = 1;
                        ResetZ80(&cpu[1]);
                        cpu[1].IRequest = INT_NONE; cpu[1].IAutoReset = 1;
                        current_cpu = save;
                    }
#endif
                    return;
                case 0xc806:                               // 86S105: DMA sprite
                    memcpy(sprbuf, sprram, SPRBUF_SZ);
                    return;
                case 0xc807: prot_value = v; return;
                default: return;
            }
        }
        if (a < 0xd400) { vram[a - 0xd000] = v; return; }
        if (a < 0xd800) { cram[a - 0xd400] = v; return; }
        if (a < 0xe000) {
            switch (a) {
                case 0xd800: scr_x  = (uint16_t)((scr_x  & 0xff00) | v); return;
                case 0xd801: scr_x  = (uint16_t)((scr_x  & 0x00ff) | (v << 8)); return;
                case 0xd802: scr_y  = v; return;
                case 0xd803: scr2_x = (uint16_t)((scr2_x & 0xff00) | v); return;
                case 0xd804: scr2_x = (uint16_t)((scr2_x & 0x00ff) | (v << 8)); return;
                case 0xd806:                               // layer_w
                    bg1_on = (v & 0x10) ? 1 : 0;
                    bg2_on = (v & 0x20) ? 1 : 0;
                    obj_on = (v & 0x40) ? 1 : 0;
                    return;
                default: return;                           // d808/d868/d888/d8a8: nopw
            }
        }
        if (a < 0xf000) { wram[a - 0xe000] = v; return; }
        sprram[a - 0xf000] = v;
        return;
    }
    // ---- Z80 sonoro
    if (a >= 0xc000 && a < 0xc800) { sndram[a - 0xc000] = v; return; }
    if (a == 0xd800) return;                               // porta verso l'MCU
    if (a >= 0xe000 && a <= 0xe001) { if (ym[0]) ym2203_write(ym[0], a & 1, v); return; }
    if (a >= 0xe002 && a <= 0xe003) { if (ym[1]) ym2203_write(ym[1], a & 1, v); return; }
}

static uint8_t c43_in(uint16_t p)  { (void)p; return 0xFF; }
static void    c43_out(uint16_t p, uint8_t v) { (void)p; (void)v; }
static uint8_t c43_op(uint16_t a)  { return c43_rd(a); }

static const Z80Bus c43_bus = { c43_rd, c43_wr, c43_in, c43_out, c43_op };

// ============================================================ palette
// Trascrizione di `_1943_palette()` (1943_v.cpp). Tre PROM da 256x4 per i tre
// cannoni, con la rete di resistori 220/470/1k/2.2k:
//     componente = 0x0e*bit0 + 0x1f*bit1 + 0x43*bit2 + 0x8f*bit3
// e poi una tabella di lookup DIVERSA per ogni piano, che dice quale dei 256
// colori usare. Qui le due cose si fondono una volta sola al caricamento in
// quattro tavolozze gia' in RGB565: a runtime resta un solo accesso.
static void c43_build_palette(void)
{
    uint16_t base[256];
    for (int i = 0; i < 256; i++) {
        const uint8_t pr = proms[0x000 + i], pg = proms[0x100 + i], pb = proms[0x200 + i];
        const int r = 0x0e * ( pr       & 1) + 0x1f * ((pr >> 1) & 1)
                    + 0x43 * ((pr >> 2) & 1) + 0x8f * ((pr >> 3) & 1);
        const int g = 0x0e * ( pg       & 1) + 0x1f * ((pg >> 1) & 1)
                    + 0x43 * ((pg >> 2) & 1) + 0x8f * ((pg >> 3) & 1);
        const int b = 0x0e * ( pb       & 1) + 0x1f * ((pb >> 1) & 1)
                    + 0x43 * ((pb >> 2) & 1) + 0x8f * ((pb >> 3) & 1);
        base[i] = (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
    }

    // caratteri: 128 voci, colori 0x40-0x4f   (PROM 0x300)
    for (int i = 0; i < 0x80; i++)
        pal_char[i] = base[(proms[0x300 + i] & 0x0f) | 0x40];

    // piano SCR (gfx2, quello di SOPRA): 256 voci  (PROM 0x400 basso, 0x500 alto)
    // ⭐ e insieme la maschera di TRASPARENZA: il pixel sparisce quando il
    //   colore che esce dalla tabella e' **0x0f**, non quando il pen e' 15.
    for (int i = 0; i < 0x100; i++) {
        const uint8_t ctab = (uint8_t)(((proms[0x500 + i] & 0x03) << 4) |
                                        (proms[0x400 + i] & 0x0f));
        pal_scr[i]   = base[ctab];
        scr_trans[i] = (ctab == 0x0f) ? 1 : 0;
    }

    // piano SCR2 (gfx3, il FONDO): 256 voci      (PROM 0x600 basso, 0x700 alto)
    for (int i = 0; i < 0x100; i++)
        pal_scr2[i] = base[((proms[0x700 + i] & 0x03) << 4) | (proms[0x600 + i] & 0x0f)];

    // sprite: 256 voci, colori 0x80-0xff        (PROM 0x800 basso, 0x900 alto)
    // ⭐ e dalla STESSA PROM 0x900 esce il bit 3, che non e' colore: e' la
    //    PRIORITA' (il pixel sta dietro al piano SCR). Si estrae qui una volta
    //    invece di rileggere la PROM dentro il ciclo di disegno.
    for (int i = 0; i < 0x100; i++) {
        pal_spr[i]  = base[(((proms[0x900 + i] & 0x07) << 4) | (proms[0x800 + i] & 0x0f)) | 0x80];
        spr_hide[i] = (proms[0x900 + i] & 0x08) ? 1 : 0;
    }
}

// ============================================================ render
// I due piani di sfondo sono tilemap di 2048x8 tile da 32x32, scandite PER
// COLONNE (TILEMAP_SCAN_COLS): indice = colonna*8 + riga. In pixel sono quindi
// 65536 x 256: la X gira su 16 bit, la Y su 8.
static inline int tm_index(int px, int py)
{
    return (((px >> 5) & 2047) * 8) + ((py >> 5) & 7);
}

// --- FONDO: SCR2 (gfx3, `m_bg2_tilemap`), OPACO, mappa a tilerom[0x8000] ----
// Disegna per primo e riempie tutto `fb`. Marca priorita' **1**.
static void c43_render_scr2(void)
{
    for (int y = 0; y < C43_H; y++) {
        const int  py  = (y + C43_YOFF) & 255;          // SCR2 non ha scroll verticale
        const int  ty  = py & 31;
        uint16_t  *dst = fb  + (size_t)y * C43_W;
        uint8_t   *pr  = pri + (size_t)y * C43_W;

        int x = 0;
        int px = scr2_x & 0xffff;
        while (x < C43_W) {
            const int tx = px & 31;
            int n = 32 - tx;
            if (x + n > C43_W) n = C43_W - x;

            const int     idx  = 0x8000 + tm_index(px, py) * 2;
            const uint8_t attr = tilerom[idx + 1];
            const int     code = tilerom[idx] & 127;      // gfx3 ha 128 tile
            const uint16_t *cp = pal_scr2 + ((attr & 0x3c) >> 2) * 16;
            const int flipx = (attr & 0x40), flipy = (attr & 0x80);
            const uint8_t *tp = gfx_scr2 + (size_t)code * 1024
                              + (flipy ? (31 - ty) : ty) * 32;

            if (flipx) for (int i = 0; i < n; i++) dst[x + i] = cp[tp[31 - tx - i]];
            else       for (int i = 0; i < n; i++) dst[x + i] = cp[tp[tx + i]];
            for (int i = 0; i < n; i++) pr[x + i] = 1;

            x  += n;
            px  = (px + n) & 0xffff;
        }
    }
}

// --- SOPRA: SCR (gfx2, `m_bg_tilemap`), pen 15 TRASPARENTE, mappa a 0 -------
// Marca priorita' **2** dove disegna: e' quel bit che gli sprite guardano.
static void c43_render_scr(void)
{
    for (int y = 0; y < C43_H; y++) {
        const int  py  = (y + C43_YOFF + scr_y) & 255;
        const int  ty  = py & 31;
        uint16_t  *dst = fb  + (size_t)y * C43_W;
        uint8_t   *pr  = pri + (size_t)y * C43_W;

        int x = 0;
        int px = scr_x & 0xffff;
        while (x < C43_W) {
            const int tx = px & 31;
            int n = 32 - tx;
            if (x + n > C43_W) n = C43_W - x;

            const int     idx  = tm_index(px, py) * 2;
            const uint8_t attr = tilerom[idx + 1];
            const int     code = (tilerom[idx] | ((attr & 0x01) << 8)) & 511;
            const int     col  = (attr & 0x3c) >> 2;
            const uint16_t *cp = pal_scr   + col * 16;
            const uint8_t  *tr = scr_trans + col * 16;   // vedi scr_trans
            const int flipx = (attr & 0x40), flipy = (attr & 0x80);
            const uint8_t *tp = gfx_scr + (size_t)code * 1024
                              + (flipy ? (31 - ty) : ty) * 32;

            if (flipx) for (int i = 0; i < n; i++) {
                const uint8_t v = tp[31 - tx - i];
                if (!tr[v]) { dst[x + i] = cp[v]; pr[x + i] = 2; }
            }
            else for (int i = 0; i < n; i++) {
                const uint8_t v = tp[tx + i];
                if (!tr[v]) { dst[x + i] = cp[v]; pr[x + i] = 2; }
            }

            x  += n;
            px  = (px + n) & 0xffff;
        }
    }
}

// --- SPRITE (gfx4), pen 0 trasparente ---------------------------------------
// Trascrizione di `draw_sprites` + `_1943_drawgfx`. Passo **32 byte** per
// entry (non 4): la spriteram e' 4 KB e gli sprite sono 128.
// ⭐ Il primo della lista ha la priorita' piu' ALTA: chi disegna per primo
// marca `pri = 0xff` e chi viene dopo non tocca piu' quel pixel.
static void c43_render_sprites(void)
{
    for (int offs = 0; offs < SPRBUF_SZ; offs += 32) {
        const uint8_t attr = sprbuf[offs + 1];
        const int code  = sprbuf[offs] + ((attr & 0xe0) << 3);
        const int color = attr & 0x0f;
        const int sx    = sprbuf[offs + 3] - ((attr & 0x10) << 4);
        const int sy    = (int)sprbuf[offs + 2] - C43_YOFF;   // coord. di QUADRO

        if (sx <= -16 || sx >= C43_W || sy <= -16 || sy >= C43_H) continue;

        const uint8_t  *sp = gfx_spr + (size_t)(code & 2047) * 256;
        const uint16_t *cp = pal_spr  + color * 16;
        const uint8_t  *hp = spr_hide + color * 16;

        const int px0 = (sx < 0) ? -sx : 0;
        const int px1 = (sx + 16 > C43_W) ? (C43_W - sx) : 16;
        const int py0 = (sy < 0) ? -sy : 0;
        const int py1 = (sy + 16 > C43_H) ? (C43_H - sy) : 16;

        for (int py = py0; py < py1; py++) {
            uint16_t      *dst = fb  + (size_t)(sy + py) * C43_W + sx;
            uint8_t       *pr  = pri + (size_t)(sy + py) * C43_W + sx;
            const uint8_t *row = sp + py * 16;
            for (int px = px0; px < px1; px++) {
                if (pr[px] & 0x80) continue;          // qui c'e' gia' uno sprite
                const uint8_t c = row[px];
                if (c == 0) continue;                 // pen 0 = trasparente
                // sta dietro al piano SCR? lo dice il bit 3 della PROM 0x900
                if (!(pr[px] & 2) || !hp[c]) dst[px] = cp[c];
                pr[px] = 0xff;                        // marcato comunque
            }
        }
    }
}

// --- CARATTERI (gfx1), 2 bit, pen 0 trasparente, SOPRA a tutto --------------
// Tilemap 32x32 di tile 8x8 senza scroll, in coordinate di QUADRO: le righe
// visibili 16..239 sono i tile 2..29, non 0..27.
static void c43_render_chars(void)
{
    for (int trow = C43_YOFF / 8; trow < C43_YOFF / 8 + 28; trow++) {
        const int sy = trow * 8 - C43_YOFF;
        for (int tcol = 0; tcol < 32; tcol++) {
            const int i = trow * 32 + tcol;
            const uint8_t attr = cram[i];
            const int code = (vram[i] + ((attr & 0xe0) << 3)) & 2047;
            if (is_blank_char(code)) continue;
            const uint16_t *cp = pal_char + (attr & 0x1f) * 4;
            const uint8_t  *tp = gfx_char + (size_t)code * 64;
            for (int py = 0; py < 8; py++) {
                uint16_t *dst = fb + (size_t)(sy + py) * C43_W + tcol * 8;
                const uint8_t *row = tp + py * 8;
                for (int px = 0; px < 8; px++) {
                    const uint8_t v = row[px];
                    if (v) dst[px] = cp[v];           // pen 0 = trasparente
                }
            }
        }
    }
}

// ============================================================ barra volume
// ⛔⛔⛔ VA NELLA BANDA NERA, NON DENTRO IL GIOCO — ed e' la lezione che RAIDEN
// ha gia' pagato con un referto («quella di RAIDEN e' troppo bassa»):
//   altri giochi:  immagine 784x588 su 1024x600 ->   6 px di banda sopra
//   qui (girato):  immagine 588x784 su 600x1024 -> 120 px di banda sopra
// quindi gli stessi 4 px di gioco diventerebbero ~132 px dal bordo dello SCHERMO
// contro i ~16 degli altri. La distanza da pareggiare e' quella dal bordo dello
// SCHERMO ([[feedback_barra_volume_player_autonomi]]).
// Le misure sono quelle degli altri giochi moltiplicate per la scala 42/16:
// 4 px -> 16 di margine, 9 -> 24 di spessore, 200 -> 525 di lunghezza.
// Si ridisegna SOLO quando cambia qualcosa: il pannello ha un framebuffer solo
// e il PPA riscrive il solo rettangolo del gioco, quindi la banda resta com'e'.
static void c43_vol_bar_pannello(void)
{
    static int ultimo = -2;                     // -1 = spenta, >=0 = riempimento
    const bool acceso = bt_vol_mode();
    const int  fill   = acceso ? bt_vol_pct() : -1;
    if (fill == ultimo) return;
    ultimo = fill;

    uint16_t *p = (uint16_t *)panel_fb;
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

// Ripiego dentro `fb`, per quando il PPA non scrive diretto sul pannello.
// ⚠️ Col monitor girato la striscia ORIZZONTALE che vede il giocatore e' una
// striscia VERTICALE al bordo destro del buffer, e la sua lunghezza si misura
// lungo C43_H (che per il giocatore e' la LARGHEZZA).
static void c43_vol_bar_fb(void)
{
    if (!bt_vol_mode()) return;
    const int BW = 200, BH = 9;
    const int BX = (C43_H - BW) / 2, BY = 4;
    const int vfill = BW * bt_vol_pct() / 100;
    for (int y = 0; y < BH; y++)
        for (int x = 0; x < BW; x++) {
            const bool bordo = (y < 1 || y >= BH - 1 || x < 1 || x >= BW - 1);
            fb[(size_t)(BX + x) * C43_W + (C43_W - 1 - (BY + y))] =
                bordo ? 0xFFFF : (x < vfill ? 0x07E0 : 0x2104);
        }
}

// ============================================================ il quadro
// screen_update() del driver, nell'ordine esatto:
//   SCR2 (o nero) -> SCR -> sprite -> caratteri
static void c43_render(void)
{
    memset(pri, 0, PRI_SZ);
    if (bg2_on) c43_render_scr2();
    else        memset(fb, 0, (size_t)C43_W * C43_H * 2);
    if (bg1_on) c43_render_scr();
    if (obj_on) c43_render_sprites();
    if (char_on) c43_render_chars();
}

// ============================================================ audio: 2x YM2203
// Tutti e due a 1,5 MHz (MAME: XTAL(24'000'000)/16, «verified on pcb»).
// ⭐ TRAPPOLA gia' pagata su Bubble Bobble e su Black Tiger: le macro
// INTERNAL_TIMER_A/B di fm.c fanno avanzare il timer **solo se
// ST->timer_handler == NULL**. Passando un TimerHandler non nullo il timer
// interno non scatta MAI: compila, e l'audio e' muto del tutto.
// Quindi TimerHandler = NULL, IRQHandler = il nostro.
// ⚠️ ...ma su 1943 l'IRQ del Z80 sonoro **non viene dal chip**: e' il timer di
//    scanline della scheda (4 per quadro, riga 32/96/160/224). L'IRQHandler sta
//    qui solo perche' fm.c lo vuole.
#define AUD_RATE      PCE_SAMPLERATE       // 32000 (clock I2S dell'ES8311)
#define YM_CLOCK      1500000              // 24 MHz / 16
#define AUD_GAIN_NUM  1
#define AUD_GAIN_DEN  4
#define AUD_TASK_CHUNK 64

static int32_t (*ym_buf)[256] = nullptr;
static int16_t *aud_out = nullptr;
static bool     audio_ok = false;

// --- sezione SSG (AY-3-8910) -------------------------------------------------
// fm.c NON emula la parte SSG del YM2203: la delega a queste callback. Con
// callback vuote si perdono TUTTI gli effetti a onde quadre (spari, esplosioni)
// e resta solo la musica FM. Blocco trascritto da blktiger.cpp, che a sua volta
// lo prese da ace_hw.cpp: gira sul cabinato da agosto.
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
static AY ay[2];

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
    // ⚠️ E' QUESTO il numero da cambiare se un giorno cambia YM_CLOCK — su
    // COMMANDO un ripiego rimasto indietro fu un difetto che aspettava il suo
    // turno ([[feedback_adattare_il_ritmo_non_le_costanti]]).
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
static void c43_ssg_set_clock(void *p, int c) { if (c > 0) ay_of(p).clock = (float)c; }
static void c43_ssg_write(void *p, int a, int d)
{
    AY &A = ay_of(p);
    if (a == 0) { A.latch = (uint8_t)(d & 0x0F); return; }
    ay_reg_write(A, A.latch, (uint8_t)d);
}
static int  c43_ssg_read(void *p)  { AY &A = ay_of(p); return A.reg[A.latch & 0x0F]; }
static void c43_ssg_reset(void *p) { ay_reset(ay_of(p)); }
static const ssg_callbacks c43_ssg_cb = {
    c43_ssg_set_clock, c43_ssg_write, c43_ssg_read, c43_ssg_reset
};

static void c43_ym_irq(void *param, int irq) { (void)param; (void)irq; }

static void c43_audio_init(void)
{
    ay_reset(ay[0]); ay_reset(ay[1]);
    ym[0] = ym2203_init(&ay[0], YM_CLOCK, AUD_RATE, nullptr, c43_ym_irq, &c43_ssg_cb);
    ym[1] = ym2203_init(&ay[1], YM_CLOCK, AUD_RATE, nullptr, nullptr,    &c43_ssg_cb);
    if (!ym[0] || !ym[1]) return;
    ym2203_reset_chip(ym[0]);
    ym2203_reset_chip(ym[1]);
    audio_pce_begin();
    audio_ok = true;
}

// ⭐ L'AUDIO GIRA SUL CORE 0, DA SOLO: cosi' il suo costo esce dal budget del
// quadro e i chip avanzano a 32 kHz REALI invece che alla velocita'
// dell'emulazione. `audio_pce_write` e' bloccante e fa da metronomo.
static void c43_render_audio(int frames)
{
    if (!audio_ok || frames <= 0) return;
    if (frames > 256) frames = 256;
    // ⚠️ DUE puntatori, non uno: ym2203_update_one scrive **sia** buffer[0] sia
    // buffer[1] anche se il chip e' mono (fm.c:2136). Con un array di un
    // elemento solo si scrive oltre la fine = corruzione di memoria.
    int32_t *b0[2] = { ym_buf[0], ym_buf[0] };
    int32_t *b1[2] = { ym_buf[1], ym_buf[1] };
    memset(ym_buf[0], 0, sizeof(int32_t) * frames);
    memset(ym_buf[1], 0, sizeof(int32_t) * frames);
    ym2203_update_one(ym[0], (FMSAMPLE **)b0, frames);
    ym2203_update_one(ym[1], (FMSAMPLE **)b1, frames);
    ay_render_add(ay[0], ym_buf[0], frames);
    ay_render_add(ay[1], ym_buf[1], frames);
    for (int i = 0; i < frames; i++) {
        int32_t v = (ym_buf[0][i] + ym_buf[1][i]) * AUD_GAIN_NUM / AUD_GAIN_DEN;
        if (v >  32767) v =  32767;
        else if (v < -32768) v = -32768;
        aud_out[i * 2] = aud_out[i * 2 + 1] = (int16_t)v;
    }
    audio_pce_write(aud_out, frames);
}

static void c43_audio_task(void *arg)
{
    (void)arg;
    for (;;) {
        if (!audio_ok) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }
        c43_render_audio(AUD_TASK_CHUNK);
    }
}

// ============================================================ input gamepad
// Da INPUT_PORTS_START(1943). **Tutto ACTIVE LOW** tranne il bit 3 di SYSTEM,
// che e' il vblank ed e' attivo ALTO.
//   SYSTEM (0xc000): b0 START1, b1 START2, b3 VBLANK(alto), b6 COIN1, b7 COIN2
//   P1     (0xc001): b0 RIGHT, b1 LEFT, b2 DOWN, b3 UP, b4 BUTTON1, b5 BUTTON2
// 1943 ha DUE pulsanti: sparo e **bomba** (il "loop"). Il ponte C6 ne da' due.
static void c43_read_inputs(void)
{
    const uint8_t b = bt_get_buttons();
    uint8_t sys = 0xFF, p1 = 0xFF;

    if (b & B_RIGHT) p1 &= ~0x01;
    if (b & B_LEFT)  p1 &= ~0x02;
    if (b & B_DOWN)  p1 &= ~0x04;
    if (b & B_UP)    p1 &= ~0x08;
    if (b & B_FIRE)  p1 &= ~0x10;      // BUTTON1 = sparo
    if (b & B_EXTRA) p1 &= ~0x20;      // BUTTON2 = bomba

    if (b & B_START) sys &= ~0x01;     // START1
    if (b & B_COIN)  sys &= ~0x40;     // COIN1

    sys &= ~0x08;                      // il bit del vblank lo mette c43_rd
    in_system = sys; in_p1 = p1;
}

// ============================================================ esecuzione CPU
// Gli interrupt non sono «uno a vblank»: il driver ha un timer di scanline.
//   main:  righe 144 e 240            -> 2 per quadro
//   sound: ogni 64 righe, sulla 32    -> 32, 96, 160, 224 = 4 per quadro
// Su 262 righe e 64 fette, una fetta sono 4,09 righe: la fetta di una riga R e'
// R*64/262.
#define SLICE_OF(r) ((r) * NSLICE / 262)
static void c43_run_frame(void)
{
    const int mslice = MAIN_CYC_FRAME / NSLICE;
    const int sslice = SND_CYC_FRAME  / NSLICE;

    for (int s = 0; s < NSLICE; s++) {
        // il vblank comincia alla riga 240 (set_raw: vbstart 240)
        vblank_bit = (s >= SLICE_OF(240)) ? 0x08 : 0x00;

        current_cpu = 0; ExecZ80(&cpu[0], mslice);
        if (!snd_reset) { current_cpu = 1; ExecZ80(&cpu[1], sslice); }

        // ⭐ IRQ TENUTI ALZATI, non «provo e se non puoi pazienza»: MAME usa
        // HOLD_LINE, cioe' la linea resta asserita finche' non viene servita.
        // Scartare un IRQ che arriva a interrupt mascherati vuol dire perdere un
        // tick del sequencer -> musica lenta, e nessuna ottimizzazione lo cura
        // ([[feedback_irq_di_livello_non_si_scarta]]).
        if (s == SLICE_OF(144) || s == SLICE_OF(240)) cpu[0].IRequest = INT_RST38;
        if (!snd_reset && (s == SLICE_OF(32) || s == SLICE_OF(96) ||
                           s == SLICE_OF(160) || s == SLICE_OF(224)))
            cpu[1].IRequest = INT_RST38;

        if ((cpu[0].IRequest != INT_NONE) && (cpu[0].IFF & IFF_1)) {
            current_cpu = 0; IntZ80(&cpu[0], INT_RST38);
        }
        if (!snd_reset && (cpu[1].IRequest != INT_NONE) && (cpu[1].IFF & IFF_1)) {
            current_cpu = 1; IntZ80(&cpu[1], INT_RST38);
        }
    }
    vblank_bit = 0;
}

// ============================================================ scala + blit
// fb (256x224) -> 784x588 nel framebuffer del pannello. Col PPA e' hardware.
static void c43_scale(void)
{
#if C43_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};
        op.in.buffer          = fb;
        op.in.pic_w           = C43_W;  op.in.pic_h   = C43_H;
        op.in.block_w         = C43_W;  op.in.block_h = C43_H;
        op.in.block_offset_x  = 0;      op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? C43_OX : 0;
        op.out.block_offset_y = direct ? C43_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = C43_ROT_PPA;
        op.scale_x            = (float)GW / (float)C43_W;   // 3,0625 = 49/16
        op.scale_y            = (float)GH / (float)C43_H;   // 2,625  = 42/16
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) {
            ppa_direct = direct;
            return;
        }
        ppa_ok = false;
    }
#endif
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)C43_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)C43_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)y * ystep) >> 16) * C43_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void c43_flush_game(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(C43_OX, C43_OY, C43_OX + GW, C43_OY + GH, gamebuf);
}

// ============================================================ testo di servizio
// Trascritto da blktiger.cpp: la prima versione me l'ero scritta da solo e non
// compilava nemmeno (`fill_rect` non esiste, il font si chiama FONT8X8 e parte
// da 0x20). Quando una cosa esiste gia' e gira, si copia — anche se sono venti
// righe ([[feedback_porta_non_riprogettare]]).
static void c43_text_in(uint16_t *dst, int dw, int dh,
                        int x, int y, const char *s, uint16_t fg, int SC)
{
    if (!dst) return;
    for (int ci = 0; s[ci]; ci++) {
        char c = s[ci];
        if (c < 0x20 || c > 0x7E) c = 0x20;
        const uint8_t *g = FONT8X8[c - 0x20];
        for (int row = 0; row < 8; row++) {
            const uint8_t bits = g[row];
            for (int col = 0; col < 8; col++) {
                if (!(bits & (1 << col))) continue;
                for (int dy = 0; dy < SC; dy++) {
                    const int py = y + row * SC + dy;
                    if (py < 0 || py >= dh) continue;
                    for (int dx = 0; dx < SC; dx++) {
                        const int px = x + (ci * 8 + col) * SC + dx;
                        if (px < 0 || px >= dw) continue;
                        dst[(size_t)py * dw + px] = fg;
                    }
                }
            }
        }
    }
}

// ⚠️ Buffer INTERNO: la PSRAM scritta dalla CPU e riletta dal DMA si vede nera
// se non sincronizzata (lezione di ace_text).
static void c43_text_direct(int x, int y, const char *s, uint16_t fg, int SC)
{
    const int n = (int)strlen(s);
    const int W = n * 8 * SC, H = 8 * SC;
    if (W <= 0 || x + W > LCD_H_RES) return;
    uint16_t *buf = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_INTERNAL);
    if (!buf) return;
    memset(buf, 0, (size_t)W * H * 2);
    c43_text_in(buf, W, H, 0, 0, s, fg, SC);
    lcd.lcd_draw_bitmap(x, y, x + W, y + H, buf);
    heap_caps_free(buf);
}

static void c43_fatal(const char *msg)
{
    lcd.clear_fb_black();
    c43_text_direct(60, 200, TR("1943 - ERRORE", "1943 - ERROR"), 0xF800, 4);
    c43_text_direct(60, 280, msg, 0xFFFF, 2);
    c43_text_direct(60, 340, TR("Lanciare romconv_1943.py e copiare", "Run romconv_1943.py and copy"), 0x8C51, 2);
    c43_text_direct(60, 370, TR("la cartella 1943 in /1943/ sulla SD.", "the 1943 folder to /1943/ on the SD."), 0x8C51, 2);
    c43_text_direct(60, 430, TR("FIRE = torna al menu", "FIRE = back to menu"), 0xFFE0, 2);
    uint8_t prev = bt_get_buttons();
    for (;;) {
        uint8_t b = bt_get_buttons(), e = b & ~prev; prev = b;
        if (e & (B_FIRE | B_START)) break;
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    esp_restart();
}

// ============================================================ RAM e SD
static bool c43_alloc_ram(char *err, size_t errlen)
{
    struct { void **dst; size_t n; const char *what; } R[] = {
        { (void **)&vram,       VRAM_SZ,      "vram"     },
        { (void **)&cram,       CRAM_SZ,      "cram"     },
        { (void **)&wram,       WRAM_SZ,      "wram"     },
        { (void **)&sprram,     SPRRAM_SZ,    "sprram"   },
        { (void **)&sprbuf,     SPRBUF_SZ,    "sprbuf"   },
        { (void **)&sndram,     SNDRAM_SZ,    "sndram"   },
        { (void **)&pal_char,   128 * 2,      "pal_char" },
        { (void **)&pal_scr,    256 * 2,      "pal_scr"  },
        { (void **)&pal_scr2,   256 * 2,      "pal_scr2" },
        { (void **)&pal_spr,    256 * 2,      "pal_spr"  },
        { (void **)&spr_hide,   256,          "spr_hide" },
        { (void **)&scr_trans,  256,          "scr_trans" },
        { (void **)&char_blank, CHARBLANK_SZ, "char_blank" },
        { (void **)&ym_buf,     2 * 256 * 4,  "ym_buf"   },
        { (void **)&aud_out,    512 * 2,      "aud_out"  },
    };
    for (unsigned i = 0; i < sizeof(R) / sizeof(R[0]); i++) {
        if (*R[i].dst) continue;                       // rientro: gia' allocato
        *R[i].dst = heap_caps_calloc(1, R[i].n, MALLOC_CAP_INTERNAL);
        if (!*R[i].dst) {
            snprintf(err, errlen, TR("RAM INTERNA ESAURITA (%s)", "INTERNAL RAM FULL (%s)"), R[i].what);
            return false;
        }
    }
    // La mappa delle priorita' e' 56 KB: si prova l'interna (la si tocca a ogni
    // pixel di sprite) ma ha il RIPIEGO in PSRAM, perche' 56 KB in piu' di
    // interna non devono poter far fallire l'audio, che di ripiego non ne ha
    // ([[feedback_audio_muto_e_ram_interna]]).
    if (!pri) {
        pri = (uint8_t *)heap_caps_calloc(1, PRI_SZ, MALLOC_CAP_INTERNAL);
        if (!pri) pri = (uint8_t *)heap_caps_calloc(1, PRI_SZ, MALLOC_CAP_SPIRAM);
        if (!pri) { snprintf(err, errlen, TR("MEMORIA ESAURITA (pri)", "OUT OF MEMORY (pri)")); return false; }
    }
    return true;
}

static bool c43_load_all(char *err, size_t errlen)
{
    static const struct { const char *p; size_t n; } F[] = {
        { "/sdcard/1943/code.bin",    0x30000 },
        { "/sdcard/1943/snd.bin",     0x10000 },
        { "/sdcard/1943/chars.bin",   2048 *  64 },
        { "/sdcard/1943/bg.bin",       512 * 1024 },
        { "/sdcard/1943/fg.bin",       128 * 1024 },
        { "/sdcard/1943/spr.bin",     2048 * 256 },
        { "/sdcard/1943/tilerom.bin", 0x10000 },
        { "/sdcard/1943/proms.bin",   0x00c00 },
    };
    uint8_t **D[8] = { &rom_main, &rom_snd, &gfx_char, &gfx_scr,
                       &gfx_scr2, &gfx_spr, &tilerom,  &proms };

    if (!sd_mount_ready()) { snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED")); return false; }
    for (int i = 0; i < 8; i++) {
        if (*D[i]) continue;
        *D[i] = (uint8_t *)heap_caps_malloc(F[i].n, MALLOC_CAP_SPIRAM);
        if (!*D[i]) { snprintf(err, errlen, TR("PSRAM ESAURITA (%s)", "PSRAM FULL (%s)"), F[i].p); return false; }
        if (sd_read_exact(F[i].p, *D[i], F[i].n) != F[i].n) {
            snprintf(err, errlen, TR("MANCA/ERRATO %s", "MISSING/BAD %s"), F[i].p);
            return false;
        }
    }
    return true;
}

// ============================================================ task
static void c43_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };

    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)C43_W * C43_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();
    c43_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                    TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    if (!c43_alloc_ram(err, sizeof(err))) c43_fatal(err);
    if (!c43_load_all(err, sizeof(err)))  c43_fatal(err);

    c43_build_palette();

    // caratteri interamente trasparenti (tutti i pixel a pen 0): in gioco quasi
    // tutti gli 896 tile dello schermo sono vuoti, saltarli toglie quasi per
    // intero il costo del piano dei testi.
    memset(char_blank, 0, CHARBLANK_SZ);
    for (int c = 0; c < 2048; c++) {
        const uint8_t *p = gfx_char + (size_t)c * 64;
        bool blank = true;
        for (int i = 0; i < 64; i++) if (p[i]) { blank = false; break; }
        if (blank) char_blank[c >> 3] |= (uint8_t)(1 << (c & 7));
    }

#if C43_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    // reset dell'hardware emulato
    memset(vram, 0, VRAM_SZ);     memset(cram, 0, CRAM_SZ);
    memset(wram, 0, WRAM_SZ);     memset(sprram, 0, SPRRAM_SZ);
    memset(sprbuf, 0, SPRBUF_SZ); memset(sndram, 0, SNDRAM_SZ);
    scr_x = scr2_x = 0; scr_y = 0;
    bank_base = 0; prot_value = 0; soundlatch = 0;
    flip_screen = false; snd_reset = false;
    // machine_reset() del driver: control_w(0) e layer_w(0), cioe' tutti i piani
    // SPENTI finche' il gioco non li accende. Non e' un dettaglio: partire con
    // i piani accesi mostrerebbe spazzatura nei primi quadri.
    char_on = obj_on = bg1_on = bg2_on = 0;

    z80_bus_set(&c43_bus);
    current_cpu = 0; ResetZ80(&cpu[0]);
    current_cpu = 1; ResetZ80(&cpu[1]);
    for (int i = 0; i < 2; i++) {
        cpu[i].IRequest = INT_NONE; cpu[i].IAutoReset = 1; cpu[i].TrapBadOps = 0;
    }

    bt_input_begin();

    // ⛔⛔⛔ L'AUDIO PRIMA DEL FRAMEBUFFER. Chi alloca per primo si serve, e i
    // buffer DMA dell'I2S non hanno ripiego in PSRAM: invertire questi due
    // blocchi e' il difetto a orologeria che fece sparire l'audio di Ghouls
    // ([[feedback_audio_muto_e_ram_interna]]).
    c43_audio_init();
    if (audio_ok) {
        if (xTaskCreatePinnedToCore(c43_audio_task, "c43_audio", 8192,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            audio_ok = false;
    }
    if (!audio_ok) {
        char m[80];
        snprintf(m, sizeof m, TR("AUDIO KO - INTERNA %luK, MAX %luK", "AUDIO KO - INTERNAL %luK, MAX %luK"),
                 (unsigned long)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                 (unsigned long)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
        c43_text_direct(40, LCD_V_RES / 2 + 80, m, 0xF800, 3);
        vTaskDelay(pdMS_TO_TICKS(3000));
    }

    // ---- e SOLO ORA il framebuffer: interna se ci sta, altrimenti PSRAM ----
    fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    if (!fb) c43_fatal(TR("MEMORIA ESAURITA (framebuffer)", "OUT OF MEMORY (framebuffer)"));
    memset(fb, 0, fb_sz);
    // gamebuf serve SOLO se il PPA non scrive diretto sul pannello
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);

    lcd.clear_fb_black();

    int64_t start_held_since = 0;
    uint32_t fcount = 0;

    for (;;) {
        const int64_t t0 = esp_timer_get_time();

        c43_read_inputs();
        c43_run_frame();
        c43_render();
        if (!panel_fb) c43_vol_bar_fb();      // ripiego: nessun pannello diretto
        c43_scale();
        c43_flush_game();
        if (panel_fb) c43_vol_bar_pannello(); // barra nella banda nera

        fcount++;

        // USCITA: START TENUTO 3 SECONDI (i due pulsanti servono al gioco).
        if (bt_get_buttons() & B_START) {
            if (!start_held_since) start_held_since = esp_timer_get_time();
            else if (esp_timer_get_time() - start_held_since >= 3000000) break;
        } else start_held_since = 0;

        // PACING A TEMPO. Non ci si appoggia all'audio: se l'I2S non parte,
        // audio_pce_write torna subito e il gioco correrebbe a briglia sciolta.
        const int64_t due = t0 + FRAME_US;
        int64_t left = due - esp_timer_get_time();
        if (left > 2000) vTaskDelay(pdMS_TO_TICKS((left - 1000) / 1000));
        while (esp_timer_get_time() < due) { /* rifinitura */ }
        if ((fcount & 63) == 0) vTaskDelay(1);      // respiro per il watchdog
    }

    lcd.clear_fb_black();
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

void c1943_start(void)
{
    // stack generoso: `ym2203_update_one` di fm.c e i blitter annidati sforano i
    // 4 KB classici ([[feedback_stack_task_prenotato_per_primo]]).
    xTaskCreatePinnedToCore(c43_task, "c1943", 16384, nullptr, 5, nullptr, 1);
}

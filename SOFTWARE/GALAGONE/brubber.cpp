// ============================================================================
// brubber.cpp — BURNIN' RUBBER (Data East, 1982) sul CABINATONE.
//
// ⭐⭐ NON E' UN PORTING NUOVO: e' la **trascrizione** di quello che gira su
// SPINNERINO PLUS (`BACKUP SPINNERINO PLUS\SPINNERINO\machines\brubber\`), a sua
// volta venuto da GALAGONE PAOLO P4 e da FULL22 ([[feedback_porta_non_riprogettare]]).
// Bus delle due CPU, raccolta degli sprite e i tre blitter (sfondo scorrevole,
// caratteri, sprite) sono presi VERBATIM, compresi i rappezzi gia' pagati la':
//   - i tile dello SFONDO **non** sono pre-ruotati, quelli dei caratteri e gli
//     sprite SI' (lettura diretta `riga=py, colonna=px` solo per lo sfondo);
//   - la formula dello scroll di MAME, col segno meno confermato sul device;
//   - `disp_y = 240 - mx` sugli sprite (la Y era invertita);
//   - i DIP **0x43 / 0x00**: col vecchio 0xF7 il bootleg attivava le VITE
//     INFINITE e col vecchio 0x80 servivano 2 gettoni per un credito
//     ([[brubber_dsw_lives_fix]]).
//
// L'hardware (MAME `src/mame/dataeast/btime.cpp`, letto alla fonte):
//   void btime_state::bnj(machine_config &config) {
//       btime(config);
//       DECO_C10707(config.replace(), m_maincpu, 12_MHz_XTAL / 2 / 2 / 2 / 2);
//       m_screen->set_visarea(0*8, 32*8-1, 1*8, 31*8-1);
//   }
//   e da btime(config):
//       M6502(config, m_audiocpu, 12_MHz_XTAL / 2 / 2 / 3 / 2);   //  500 kHz
//       AY8910(config, "ay1", 12_MHz_XTAL / 2 / 2 / 2);           // 1,5 MHz
//       AY8910(config, "ay2", 12_MHz_XTAL / 2 / 2 / 2);           // 1,5 MHz
//       PALETTE(...).set_format(palette_device::BGR_233_inverted, 16);
//   -> main **DECO C10707 a 750 kHz** (6502 con gli opcode CIFRATI: bit 5 e 6
//      scambiati SOLO nel fetch), sonora **6502 a 500 kHz**, due AY a 1,5 MHz,
//      tavolozza di 16 colori BGR233 **invertita**, area visibile **256x240**.
//   ⚠️ **Nessun interrupt di VBLANK**: il gioco lo POLLA dal bit 7 di DSW1
//      (attivo ALTO). L'NMI della CPU principale arriva solo dal gettone.
//
// ⛔ Le differenze rispetto al sorgente sono SOLO quelle che l'ambiente impone,
//    e sono QUATTRO, tutte dichiarate:
//    1) ⛔⛔ **COLORI**: la tavolozza la costruisce il gioco scrivendo a
//       $5C00-$5C0F, e il sorgente in fondo al calcolo scambia i byte per il
//       display **SPI** dello SPINNERINO. Sul pannello DSI quella riga si
//       **toglie** — la stessa trappola di Bomb Jack, e come li' sta nel CODICE
//       e non in una tabella ([[feedback_costante_del_primo_caso]]);
//    2) ⭐⭐ **GEOMETRIA: le 240 colonne native NON si schiacciano piu'.** Vedi
//       il blocco «geometria» qui sotto: e' un MIGLIORAMENTO, non una copia;
//    3) **AUDIO**: due AY-3-8910 **VERE** (quelle di Time Pilot / MotoRace /
//       Bomb Jack, col passo del tono /16) al posto della stima di SPINNERINO,
//       col clock preso dal driver;
//    4) INPUT: `bt_get_buttons()` al posto di `input->buttons_get()`.
//
// ⭐ ROM in FLASH: **niente sulla SD**, nemmeno il logo del menu.
// ============================================================================
// ⚡⚡ L'IDE compila a -Os e qui dentro ci sono l'interprete di DUE 6502 (12.500
// + 8.333 cicli per quadro), il bus, e tre blitter per pixel — lo sfondo
// scorrevole disegna 240x256 pixel uno a uno ([[m68k_ottimizzazioni_cabinatone]]
// punto 2, e la stessa svista era costata 10 fps su Batsugun).
#pragma GCC optimize("O2")

#include <Arduino.h>
#include <string.h>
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
#include "audio_pce.h"
#include "brubber.h"

#include "machines/brubber/brubber_dipswitches.h"
#include "machines/brubber/brubber_rom.h"        // brubber_rom[16384]      $C000-$FFFF
#include "machines/brubber/brubber_snd_rom.h"    // brubber_snd_rom[4096]   $E000-$EFFF
#include "machines/brubber/brubber_tilemap.h"    // [1024][8]  caratteri 8x8 3bpp
#include "machines/brubber/brubber_spritemap.h"  // [4][256][32] sprite 16x16, 4 orient
#include "machines/brubber/brubber_bgmap.h"      // [64][32]   sfondo 16x16, NON ruotato

extern jd9165_lcd lcd;

// ⭐⭐ IL CORE 6502 STA NELLA STESSA UNITA' DI COMPILAZIONE, non in un
// `*_core.c` alla radice come m6502/m6803/m6809. Non e' una svista, sono due
// motivi:
//  1. e' la forma che gira su SPINNERINO (li' `fake6502.c` e' #include-ato dal
//     .ino, quindi brubber lo vede in scope): copiarla evita di dover
//     inventare un header per `m6502_state_t`, che sarebbe una SECONDA copia
//     della struttura da tenere allineata a mano
//     ([[feedback_verify_against_source_not_copy]]);
//  2. `cpus/m6502/m6502.c` (il core del NES, per SUPER XEVIOUS) e' un core
//     DIVERSO e resta dov'e': i due non si toccano.
// ⚠️ Perche' non collide niente: i globali del core si chiamano `m6502_pc`,
// `m6502_a`, `m6502_x`... e gli alias corti (`pc`, `a`, `x`, `value`, `result`)
// sono MACRO che il file stesso `#undef`-a in fondo. Senza quello un core con un
// globale chiamato `x` in un binario da venti giochi sarebbe una bomba a
// orologeria ([[feedback_prefisso_macro_collide_con_enum]]).
// I tre gestori del bus (`read6502`/`write6502`/`opread6502`) sono `extern` nel
// core e definiti qui sotto: stessa unita', nessun problema di decorazione.
static uint8_t  bb_rd(uint16_t a);
static void     bb_wr(uint16_t a, uint8_t v);
static uint8_t  bb_op(uint16_t a);
uint8_t read6502(uint16_t a)             { return bb_rd(a); }
void    write6502(uint16_t a, uint8_t v) { bb_wr(a, v); }
uint8_t opread6502(uint16_t a)           { return bb_op(a); }
#include "cpus/m6502/fake6502.c"

#define B_LEFT  0x01
#define B_RIGHT 0x02
#define B_UP    0x04
#define B_DOWN  0x08
#define B_FIRE  0x10
#define B_START 0x20
#define B_COIN  0x40
#define B_EXTRA 0x80

// ---------------------------------------------------------------- geometria
// ⛔⛔ NON e' la geometria di nessuno degli altri verticali di questa console, e
// la fonte lo dice in due righe:
//   btime():  m_screen->set_raw(12_MHz_XTAL / 2, 384, 8, 248, 272, 8, 248);
//   bnj():    m_screen->set_visarea(0*8, 32*8-1, 1*8, 31*8-1);
// cioe' visibile X 0..255 e Y 8..247 -> **256x240 orizzontale**, ROT270 ->
// **240x256 verticale**. Non 224x256 (Commando, Gyruss) e non 224x288
// (Pac-Man, Galaga, Bomb Jack): 240 colonne, non 224.
//
// Il pixel non e' quadro: il tubo e' 4:3 e ci stanno 256 campioni in larghezza
// e 240 in altezza, quindi girato il giocatore vede un 3:4 con 240 campioni in
// larghezza e 256 in altezza. Servono **due scale diverse**:
//   larghezza sul pannello: 240 x 2,5    (40/16) = **600**
//   altezza    sul pannello: 256 x 3,0625... no: 256 x 3,125 (50/16) = **800**
//   -> 600/800 = **3/4 ESATTO**, ed e' anche il caso di BATSUGUN («600x800, 4:3
//      esatto»). Copiare le scale di Commando (42/16 e 49/16) darebbe 588x784 su
//      un quadro che ha 240 colonne, non 224: immagine deformata
//      ([[feedback_costante_del_primo_caso]], il difetto di MotoRace).
//
// ⭐⭐ E QUI IL CABINATONE FA MEGLIO DELLO SPINNERINO. Su quella scheda il
// framebuffer verticale ha **224 colonne**, e `render_row()` ci infilava le 240
// native con una riga esplicita di compromesso:
//     #define BB_DISP_W 224   // colonne effettive del path verticale SPINNERINO
//     int col = (BB_NW - 1) - (fb_y * BB_NW) / BB_DISP_W;   // squish -7%
// cioe' il gioco era **schiacciato del 7% in orizzontale** per non perdere
// strada e HUD ai bordi. Qui il PPA scala quanto gli si chiede: le 240 colonne
// arrivano intere e la proporzione e' quella vera. E' una differenza in MEGLIO,
// quindi va scritta: chi confrontasse i due schermi troverebbe un'immagine
// diversa e potrebbe pensare a un difetto.
#define BB_W 240                 // il quadro nativo, VERTICALE
#define BB_H 256
#define BB_ROWS (BB_H / 8)       // 32 strisce da 8
#define BB_COLS 30               // 30 colonne di caratteri (la 0 non si vede)

#define BB_PANNELLO_GIRATO 1
#if BB_PANNELLO_GIRATO
  #define BB_ROT_PPA PPA_SRM_ROTATION_ANGLE_270
  #define GW    800                     // 256 x 3,125 (asse Y del gioco)
  #define GH    600                     // 240 x 2,5   (asse X del gioco)
#else
  #define BB_ROT_PPA PPA_SRM_ROTATION_ANGLE_0
  #define GW    480                     // 240 x 2,0
  #define GH    512                     // 256 x 2,0
#endif
#define BB_OX ((LCD_H_RES - GW) / 2)
#define BB_OY ((LCD_V_RES - GH) / 2)

#define FRAME_US 16667                  // 60 Hz

// cicli per quadro, dai clock del driver: 750.000/60 e 500.000/60
#define BB_MAIN_CYCLES_PER_FRAME 12500
#define BB_SND_CYCLES_PER_FRAME   8333

// disposizione della RAM in un blocco solo, come nel sorgente
#define BB_MEM_RAM     0x0000   // $0000-$07FF  2048  RAM di lavoro
#define BB_MEM_VRAM    0x0800   // $4000-$43FF  1024  codici (e gli sprite)
#define BB_MEM_CRAM    0x0C00   // $4400-$47FF  1024  attributi
#define BB_MEM_BGRAM   0x1000   // $5000-$51FF   512  sfondo
#define BB_MEM_EXTRA   0x1200   // $5200-$53FF   512  RAM in piu'
#define BB_MEM_PAL     0x1400   // $5C00-$5C0F    16  tavolozza
#define BB_MEM_SNDRAM  0x1410   // $0000-$03FF  1024  RAM della CPU sonora
#define BB_MEM_TOTAL   0x1810

static uint8_t  *memory = nullptr;
static uint16_t *fb = nullptr, *gamebuf = nullptr;
static size_t    fb_sz = 0, gb_sz = 0;
static void     *panel_fb = nullptr;
#if BB_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
static bool ppa_ok = false;
#endif
static bool ppa_direct = false;

// ---------------------------------------------------------- stato della scheda
static m6502_state_t main_cpu_state, sound_cpu_state;
static bool     is_sound_cpu = false;   // su quale CPU sta girando il bus
static bool     coin_prev = false;      // fronte del gettone -> NMI
static bool     vblank_flag = false;    // bit 7 di DSW1, POLLATO dal gioco
static uint8_t  scroll_reg[2] = { 0, 0 };
static uint8_t  video_control = 0;
static volatile uint8_t sound_latch = 0;
static bool     sound_latch_pending = false;
static bool     sound_nmi_enable = false;
static uint8_t  game_started = 0;
static uint16_t palette_cache[16];

struct Sprite { uint16_t code; uint8_t color, flags; short x, y; };
static Sprite sprite[64];
static int    active_sprites = 0;
static uint16_t *rt = nullptr;          // base della striscia in disegno

static void ay_write_reg(int chip, uint8_t reg, uint8_t val);   // sezione audio

// ============================================================ bus 6502
// Trascritto alla lettera da rd6502/wr6502/op6502 del sorgente. Le due CPU si
// distinguono con `is_sound_cpu`, che il ciclo del quadro imposta prima di
// restituire il contesto giusto — il core e' UNO SOLO e si salva/ripristina.
static uint8_t bb_rd(uint16_t a)
{
    if (is_sound_cpu) {
        if (a < 0x2000)               return memory[BB_MEM_SNDRAM + (a & 0x3FF)];
        if (a >= 0xA000 && a < 0xC000) return sound_latch;
        if (a >= 0xE000)              return brubber_snd_rom[a & 0xFFF];
        return 0xFF;
    }

    if (a < 0x0800) return memory[BB_MEM_RAM + a];

    if (a >= 0x1000 && a <= 0x1004) {
        const uint8_t k = bt_get_buttons();
        switch (a & 0x07) {
        case 0: {                                  // DSW1, col VBLANK sul bit 7
            uint8_t v = BRUBBER_DSW1 & 0x7F;
            if (vblank_flag) v |= 0x80;            // ⚠️ attivo ALTO
            return v;
        }
        case 1: return BRUBBER_DSW2;
        case 2: {                                  // P1, attivo BASSO
            uint8_t v = 0xFF;
            if (k & B_RIGHT) v &= ~0x01;
            if (k & B_LEFT)  v &= ~0x02;
            if (k & B_UP)    v &= ~0x04;
            if (k & B_DOWN)  v &= ~0x08;
            if (k & B_FIRE)  v &= ~0x10;           // il SALTO
            return v;
        }
        case 3: return 0xFF;                       // P2 (cocktail)
        case 4: {                                  // SYSTEM
            uint8_t v = 0xFF;
            if (k & B_START) v &= ~0x08;
            if (k & B_COIN)  v &= ~0x40;
            return v;
        }
        }
    }

    if (a >= 0x4000 && a < 0x4400) return memory[BB_MEM_VRAM + (a & 0x3FF)];
    if (a >= 0x4400 && a < 0x4800) return memory[BB_MEM_CRAM + (a & 0x3FF)];
    // ⭐ Gli specchi $4800/$4C00 hanno X e Y SCAMBIATE: e' l'hardware, e gli
    // sprite del gioco vivono proprio la' dentro.
    if (a >= 0x4800 && a < 0x4C00) {
        const int o = a & 0x3FF;
        return memory[BB_MEM_VRAM + (o % 32) * 32 + (o / 32)];
    }
    if (a >= 0x4C00 && a < 0x5000) {
        const int o = a & 0x3FF;
        return memory[BB_MEM_CRAM + (o % 32) * 32 + (o / 32)];
    }
    if (a >= 0x5000 && a < 0x5200) return memory[BB_MEM_BGRAM  + (a & 0x1FF)];
    if (a >= 0x5200 && a < 0x5400) return memory[BB_MEM_EXTRA  + (a & 0x1FF)];
    if (a >= 0x5C00 && a < 0x5C10) return memory[BB_MEM_PAL    + (a & 0x0F)];
    // ⚠️ Il set `brubber` popola solo $C000-$FFFF: $A000-$BFFF e' l'area della
    // ROM di servizio, che questa scheda non ha.
    if (a >= 0xC000) return brubber_rom[a - 0xC000];
    return 0xFF;
}

static void bb_update_palette(uint8_t idx, uint8_t val)
{
    // ⚠️ BGR233 **INVERTITA** (MAME: `palette_device::BGR_233_inverted`):
    // prima si invertono tutti i bit, poi si spacchetta.
    val = (uint8_t)~val;
    const uint8_t b2 = (val >> 6) & 0x03;
    const uint8_t g3 = (val >> 3) & 0x07;
    const uint8_t r3 =  val       & 0x07;
    const uint8_t r5 = (uint8_t)((r3 * 31) / 7);
    const uint8_t g6 = (uint8_t)((g3 * 63) / 7);
    const uint8_t b5 = (uint8_t)((b2 * 31) / 3);
    // ⛔⛔ QUI il sorgente fa `((rgb & 0xFF00) >> 8) | ((rgb & 0x00FF) << 8)`,
    // cioe' scambia i byte per il display SPI. Il pannello DSI li vuole NATIVI:
    // la riga si toglie. Stessa trappola di Bomb Jack — sta nel CODICE, un grep
    // sui dati non l'avrebbe trovata.
    palette_cache[idx] = (uint16_t)((r5 << 11) | (g6 << 5) | b5);
}

static void bb_wr(uint16_t a, uint8_t v)
{
    if (is_sound_cpu) {
        if (a < 0x2000) { memory[BB_MEM_SNDRAM + (a & 0x3FF)] = v; return; }
        // Le due AY sono su quattro finestre da 8 KB: dato e indirizzo separati.
        if (a < 0x4000) { ay_write_reg(0, 0xFF, v); return; }   // AY1 dato
        if (a < 0x6000) { ay_write_reg(0, 0xFE, v); return; }   // AY1 indirizzo
        if (a < 0x8000) { ay_write_reg(1, 0xFF, v); return; }   // AY2 dato
        if (a < 0xA000) { ay_write_reg(1, 0xFE, v); return; }   // AY2 indirizzo
        if (a >= 0xC000 && a < 0xE000) { sound_nmi_enable = (v & 1) != 0; return; }
        return;
    }

    if (a < 0x0800) { memory[BB_MEM_RAM + a] = v; return; }

    // $1000 in scrittura: niente (sulla scheda BNJ non c'e' abilitazione NMI)
    if (a == 0x1001) { video_control = v; return; }
    if (a == 0x1002) { sound_latch = v; sound_latch_pending = true; return; }

    if (a >= 0x4000 && a < 0x4400) {
        memory[BB_MEM_VRAM + (a & 0x3FF)] = v;
        game_started = 1;
        return;
    }
    if (a >= 0x4400 && a < 0x4800) { memory[BB_MEM_CRAM + (a & 0x3FF)] = v; return; }
    if (a >= 0x4800 && a < 0x4C00) {
        const int o = a & 0x3FF;
        memory[BB_MEM_VRAM + (o % 32) * 32 + (o / 32)] = v;
        return;
    }
    if (a >= 0x4C00 && a < 0x5000) {
        const int o = a & 0x3FF;
        memory[BB_MEM_CRAM + (o % 32) * 32 + (o / 32)] = v;
        return;
    }
    if (a >= 0x5000 && a < 0x5200) { memory[BB_MEM_BGRAM + (a & 0x1FF)] = v; return; }
    if (a >= 0x5200 && a < 0x5400) { memory[BB_MEM_EXTRA + (a & 0x1FF)] = v; return; }
    if (a == 0x5400) { scroll_reg[0] = v; return; }
    if (a == 0x5800) { scroll_reg[1] = v; return; }
    if (a >= 0x5C00 && a < 0x5C10) {
        const uint8_t idx = a & 0x0F;
        memory[BB_MEM_PAL + idx] = v;
        bb_update_palette(idx, v);
        return;
    }
}

// ⭐ Il fetch degli OPCODE della CPU principale passa dal DECO C10707, che
// scambia i bit 5 e 6. E' l'unico punto in cui i dati arrivano diversi: le
// letture normali (`bb_rd`) leggono la ROM in chiaro.
static uint8_t bb_op(uint16_t a)
{
    if (is_sound_cpu) {
        if (a >= 0xE000) return brubber_snd_rom[a & 0xFFF];
        if (a < 0x0400)  return memory[BB_MEM_SNDRAM + (a & 0x3FF)];
        return 0xFF;
    }
    uint8_t raw;
    if (a >= 0xC000)     raw = brubber_rom[a - 0xC000];
    else if (a < 0x0800) raw = memory[BB_MEM_RAM + a];
    else                 raw = 0xFF;
    return (uint8_t)((raw & 0x9F) | ((raw & 0x20) << 1) | ((raw & 0x40) >> 1));
}

// ============================================================ disegno
// ⭐ I tre blitter sono presi VERBATIM dal sorgente. L'unica differenza e' che
// scrivono in `fb` (che QUI e' il quadro nativo) invece che in un buffer di
// appoggio da trasporre, e che `pgm_read_*` diventa un accesso diretto — sul P4
// non c'e' nessuna PROGMEM da cui leggere.

// ---- sfondo scorrevole (solo quando lo scroll e' attivo) -------------------
// ⛔⛔ I tile dello SFONDO **non sono pre-ruotati** nei dati, al contrario di
// quelli dei caratteri e degli sprite: si leggono diritti (`riga = py`,
// `colonna = px`). E' la stessa asimmetria di Bomb Jack e va rispettata, o lo
// sfondo esce a coriandoli.
static void bb_render_background(short row)
{
    // formula dello scroll di MAME (ramo non ribaltato)
    const int scroll_raw = (scroll_reg[0] & 0x02) * 128 + 511 - scroll_reg[1];
    const int scroll = 767 - scroll_raw;

    for (int line = 0; line < 8; line++) {
        const int display_y = row * 8 + line;
        const int screen_x  = 255 - display_y;          // ROT270
        const int bx = (screen_x - scroll + 2048) & 0x1FF;   // bitmap 512 di larghezza
        const int tile_x = bx >> 4;
        const int px = bx & 0x0F;
        const int col_index = 31 - tile_x;              // MAME al contrario
        uint16_t *fb_line = rt + line * BB_W;

        for (int display_x = 0; display_x < BB_W; display_x++) {
            const int by = display_x + 8;               // screen_y = display_x + 8
            const int tile_y = by >> 4;
            const int py = by & 0x0F;

            const int col_bits = (col_index < 16) ? col_index : (col_index - 16);
            const int row_bits = tile_y & 7;
            const int bit7 = (tile_y >= 8) ? 0x80 : 0;
            int offs = (col_bits << 3) | row_bits | bit7;
            if (col_index >= 16) offs |= 0x100;

            const uint8_t bg_byte = memory[BB_MEM_BGRAM + offs];
            const int tile_code = (bg_byte >> 4) + ((offs & 0x80) >> 3) + 32;
            if (tile_code >= BRUBBER_NUM_BG_TILES) continue;

            const int word_idx = py * 2 + (px >= 8 ? 1 : 0);
            const int bit_pos  = (px & 7) * 4;
            const unsigned long pix = brubber_bgmap[tile_code][word_idx];
            const uint8_t ci = (uint8_t)((pix >> bit_pos) & 0x07);
            // ⭐ lo sfondo usa le voci 8..15 della tavolozza, ed e' OPACO
            fb_line[display_x] = palette_cache[8 + ci];
        }
    }
}

// ---- caratteri 8x8 (trasparenti solo quando c'e' lo sfondo) -----------------
static void bb_blit_tile(short row, int col, bool transparent)
{
    const int vram_offs = row * 32 + (col + 1);         // +1: la colonna 0 non si vede
    if (vram_offs >= 1024) return;
    const uint8_t lo   = memory[BB_MEM_VRAM + vram_offs];
    const uint8_t attr = memory[BB_MEM_CRAM + vram_offs];
    int code = lo + 256 * (attr & 0x03);
    if (code >= BRUBBER_NUM_TILES) code = 0;

    uint16_t *ptr = rt + 8 * col;
    for (int r = 0; r < 8; r++, ptr += (BB_W - 8)) {
        unsigned long pix = brubber_tilemap[code][r];
        for (int c = 0; c < 8; c++, pix >>= 4) {
            const uint8_t idx = (uint8_t)(pix & 0x07);
            if (idx)             *ptr = palette_cache[idx];
            else if (!transparent) *ptr = palette_cache[0];
            ptr++;
        }
    }
}

// ---- sprite 16x16, quattro orientamenti gia' nei dati -----------------------
static void bb_blit_sprite(short row, uint8_t s)
{
    const int code = sprite[s].code;
    if (code >= BRUBBER_NUM_SPRITES) return;
    const int flags = sprite[s].flags & 3;
    const int sx = sprite[s].x, sy = sprite[s].y;

    const int y_offset = sy - 8 * row;
    int startline = 0, lines2draw = 8;
    if (y_offset > 0)       { startline = y_offset; lines2draw = 8 - y_offset; }
    else if (y_offset < -8) { startline = 0;        lines2draw = 16 + y_offset; }
    if (lines2draw <= 0 || lines2draw > 16) return;
    const int spr_start_row = (y_offset < 0) ? -y_offset : 0;

    for (int r = 0; r < lines2draw; r++) {
        const int spr_row = spr_start_row + r;
        if (spr_row < 0 || spr_row >= 16) continue;
        unsigned long lo = brubber_spritemap[flags][code][spr_row * 2];
        unsigned long hi = brubber_spritemap[flags][code][spr_row * 2 + 1];
        uint16_t *ptr = rt + sx + BB_W * (startline + r);
        for (int c = 0; c < 8; c++, lo >>= 4, ptr++) {
            const int px = sx + c;
            if (px >= 0 && px < BB_W) {
                const uint8_t idx = (uint8_t)(lo & 0x07);
                if (idx) *ptr = palette_cache[idx];
            }
        }
        for (int c = 0; c < 8; c++, hi >>= 4, ptr++) {
            const int px = sx + 8 + c;
            if (px >= 0 && px < BB_W) {
                const uint8_t idx = (uint8_t)(hi & 0x07);
                if (idx) *ptr = palette_cache[idx];
            }
        }
    }
}

// ---- raccolta degli sprite --------------------------------------------------
// ⭐ Gli 8 sprite stanno nella VRAM vista attraverso lo specchio con X e Y
// scambiate, con passo 0x20. byte 0: bit0 attivo, bit1 flipY, bit2 flipX;
// byte 1 codice; byte 2 Y; byte 3 X (entrambe come `240 - valore`).
static void bb_extract_sprites(void)
{
    active_sprites = 0;
    for (int i = 0; i < 8 && active_sprites < 64; i++) {
        const int offs = i * 4;
        const uint8_t ctrl   = memory[BB_MEM_VRAM + offs * 32];
        const uint8_t code   = memory[BB_MEM_VRAM + offs * 32 + 32];
        const uint8_t sy_raw = memory[BB_MEM_VRAM + offs * 32 + 64];
        const uint8_t sx_raw = memory[BB_MEM_VRAM + offs * 32 + 96];
        if (!(ctrl & 0x01)) continue;                  // sprite spento

        const int mx = 240 - sx_raw;                   // coordinate MAME
        const int my = 240 - sy_raw;
        // ROT270: x = Y originale - 8 (il bordo della set_visarea), y = 240 - X
        const int disp_x = my - 8;
        const int disp_y = 240 - mx;                   // = sx_raw
        if (disp_x <= -16 || disp_x >= BB_W) continue;
        if (disp_y <= -16 || disp_y >= BB_H) continue;

        sprite[active_sprites].code  = code;
        sprite[active_sprites].flags = (uint8_t)((ctrl >> 1) & 0x03);
        sprite[active_sprites].color = 0;              // gli sprite usano le voci 0..7
        sprite[active_sprites].x = (short)disp_x;
        sprite[active_sprites].y = (short)disp_y;
        active_sprites++;
    }
}

// ---- il quadro intero ------------------------------------------------------
static void bb_render(void)
{
    bb_extract_sprites();
    memset(fb, 0, (size_t)BB_W * BB_H * 2);
    const bool con_sfondo = (scroll_reg[0] != 0);

    for (short srow = 0; srow < BB_ROWS; srow++) {
        rt = fb + (size_t)srow * 8 * BB_W;
        if (con_sfondo) bb_render_background(srow);
        for (int col = 0; col < BB_COLS; col++) bb_blit_tile(srow, col, con_sfondo);
        for (uint8_t s = 0; s < active_sprites; s++) {
            const int sy = sprite[s].y;
            if (sy < 8 * (srow + 1) && (sy + 16) > 8 * srow) bb_blit_sprite(srow, s);
        }
    }
}

// ⛔⛔ La barra del volume va nella BANDA NERA del pannello. Stessa funzione e
// stesse misure di Time Pilot, 1942, MotoRace, Pac-Man, Bomb Jack e Commando.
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

// ============================================================ audio: 2x AY-3-8910
// ⭐ Le AY VERE (quelle di Time Pilot, MotoRace e Bomb Jack) al posto della
// stima di SPINNERINO. Clock dal driver: `AY8910(config, "ay1", 12_MHz_XTAL/2/2/2)`
// = **1.500.000 Hz**, per tutte e due.
// ⛔⛔ Il passo del tono e' **/16**, non /8: con /8 il tono esce un'ottava sopra
// (difetto misurato su MotoRace, e ancora presente in `timeplt.cpp` e
// `mazinger.cpp` — [[feedback_adattare_il_ritmo_non_le_costanti]]).
// ⚠️ MAME instrada queste AY in una rete DISCRETA (`AY8910_DISCRETE_OUTPUT` +
// `set_resistors_load` + il filtro `btime_sound_discrete`): quella NON e'
// emulata qui, come non lo era nel porting di partenza. Il timbro e' quello di
// una AY pulita, non quello filtrato del cabinato originale.
#define AUD_RATE    PCE_SAMPLERATE
#define AY_CLOCK    1500000
#define AUD_CHUNK   64
#define AY_GAIN_NUM 1
#define AY_GAIN_DEN 3                   // due chip: si divide meno che con tre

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
static bool audio_ok = false;
static int32_t *ay_buf = nullptr;
static int16_t *aud_out = nullptr;

static void ay_reset_chip(AY &A)
{
    memset(A.reg, 0, sizeof(A.reg));
    A.latch = 0; A.lfsr = 1; A.noise_bit = 0;
    A.phase[0] = A.phase[1] = A.phase[2] = 0.0f;
    A.noise_ph = A.env_ph = 0.0f;
    A.env_pos = 15; A.env_dir = -1; A.env_stop = false;
    A.clock = (float)AY_CLOCK;
}

// reg == 0xFE -> e' una scrittura all'INDIRIZZO; 0xFF -> al DATO latchato.
static void ay_write_reg(int chip, uint8_t reg, uint8_t val)
{
    if (chip < 0 || chip > 1) return;
    AY &A = ay[chip];
    if (reg == 0xFE) { A.latch = (uint8_t)(val & 0x0F); return; }
    const uint8_t r = (reg == 0xFF) ? A.latch : reg;
    if (r > 15) return;
    A.reg[r] = val;
    if (r == 13) {
        A.env_ph = 0; A.env_stop = false;
        A.env_dir = (val & 0x04) ? +1 : -1;
        A.env_pos = (val & 0x04) ? 0 : 15;
    }
}

static void ay_render_add(AY &A, int32_t *dst, int n)
{
    const float step  = A.clock / 16.0f / (float)AUD_RATE;   // ⛔ /16, vedi sopra
    const float nstep = A.clock / 16.0f / (float)AUD_RATE;
    const float estep = A.clock / 256.0f / (float)AUD_RATE;

    for (int i = 0; i < n; i++) {
        A.noise_ph += nstep;
        const int nper = (A.reg[6] & 0x1f) ? (A.reg[6] & 0x1f) : 1;
        while (A.noise_ph >= (float)nper) {
            A.noise_ph -= (float)nper;
            A.lfsr = (A.lfsr >> 1) ^ ((A.lfsr & 1) ? 0x14000 : 0);
            A.noise_bit = A.lfsr & 1;
        }
        const int eper = (A.reg[11] | (A.reg[12] << 8)) ? (A.reg[11] | (A.reg[12] << 8)) : 1;
        A.env_ph += estep;
        while (A.env_ph >= (float)eper) {
            A.env_ph -= (float)eper;
            if (!A.env_stop) {
                A.env_pos += A.env_dir;
                if (A.env_pos < 0 || A.env_pos > 15) {
                    const uint8_t sh = A.reg[13] & 0x0f;
                    if (!(sh & 0x08)) { A.env_pos = 0; A.env_stop = true; }
                    else if (sh & 0x01) { A.env_pos = (sh & 0x02) ? ((A.env_dir > 0) ? 15 : 0)
                                                                  : ((A.env_dir > 0) ? 0 : 15);
                                          A.env_stop = true; }
                    else if (sh & 0x02) { A.env_dir = -A.env_dir; A.env_pos += A.env_dir; }
                    else A.env_pos = (A.env_dir > 0) ? 0 : 15;
                }
            }
        }

        int32_t out = 0;
        for (int c = 0; c < 3; c++) {
            const int per = A.reg[2 * c] | ((A.reg[2 * c + 1] & 0x0f) << 8);
            const int p = per ? per : 1;
            A.phase[c] += step;
            while (A.phase[c] >= (float)p) A.phase[c] -= (float)p;
            const int tone = (A.phase[c] < (float)p * 0.5f) ? 1 : 0;
            const bool t_on = !((A.reg[7] >> c) & 1);
            const bool n_on = !((A.reg[7] >> (c + 3)) & 1);
            const int lvl = (A.reg[8 + c] & 0x10) ? A.env_pos : (A.reg[8 + c] & 0x0f);
            if (!lvl) continue;
            if ((t_on ? tone : 1) & (n_on ? A.noise_bit : 1)) out += lvl * 546;
        }
        dst[i] += out;
    }
}

static void bb_audio_init(void)
{
    ay_buf  = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_INTERNAL);
    aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!ay_buf || !aud_out) return;
    ay_reset_chip(ay[0]); ay_reset_chip(ay[1]);
    audio_pce_begin();
    audio_ok = true;
}

// un blocco: e' il pezzo che l'harness chiama direttamente per il WAV
static void bb_audio_block(void)
{
    memset(ay_buf, 0, AUD_CHUNK * sizeof(int32_t));
    ay_render_add(ay[0], ay_buf, AUD_CHUNK);
    ay_render_add(ay[1], ay_buf, AUD_CHUNK);
    for (int i = 0; i < AUD_CHUNK; i++) {
        int v = ay_buf[i] * AY_GAIN_NUM / AY_GAIN_DEN;
        if (v >  32767) v =  32767;
        if (v < -32768) v = -32768;
        aud_out[i * 2] = aud_out[i * 2 + 1] = (int16_t)v;    // le AY sono MONO
    }
    audio_pce_write(aud_out, AUD_CHUNK);
}

static void bb_audio_task(void *arg) { (void)arg; for (;;) bb_audio_block(); }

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
#if BB_PANNELLO_GIRATO
        // ⚠️ Le due scale sono DIVERSE (il pixel non e' quadro):
        op.scale_x            = (float)GH / (float)BB_W;    // 600/240 = 2,5
        op.scale_y            = (float)GW / (float)BB_H;    // 800/256 = 3,125
#else
        op.scale_x            = (float)GW / (float)BB_W;
        op.scale_y            = (float)GH / (float)BB_H;
#endif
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
// ⭐⭐ QUESTA SCHEDA NON HA L'INTERRUPT DI VBLANK: il gioco lo POLLA dal bit 7
// di DSW1 in un ciclo stretto. `exec6502()` non torna prima di aver consumato i
// cicli chiesti, quindi il quadro si spezza in fette da 64 cicli e il flag si
// alza a tre quarti: cosi' il ciclo di polling VEDE la transizione. Non e' una
// stima mia, e' il codice del sorgente che gira.
// ⚠️ L'unico interrupt della CPU principale e' l'NMI del GETTONE, sul FRONTE.
static void bb_run_frame(void)
{
    if (!game_started) game_started = 1;

    // ---- CPU principale ----
    is_sound_cpu = false;
    m6502_restore(&main_cpu_state);
    clockticks6502 = 0;
    clockgoal6502  = 0;
    {
        const int visible_cycles = BB_MAIN_CYCLES_PER_FRAME * 75 / 100;   // ~9375
        const int vblank_cycles  = BB_MAIN_CYCLES_PER_FRAME * 25 / 100;   // ~3125
        const int slice = 64;
        vblank_flag = false;
        for (int run = 0; run < visible_cycles; run += slice) exec6502(slice);
        vblank_flag = true;
        for (int run = 0; run < vblank_cycles;  run += slice) exec6502(slice);
    }

    // ⚠️ LIMITE NOTO, che arriva col sorgente: sul cabinato servono **due
    // pressioni del gettone per un credito**. E' lo stesso comportamento del
    // porting di partenza e non l'ho «aggiustato»: la causa non e' provata
    // (probabilmente il rapporto fra il polling e questa finestra di 2000 cicli),
    // e una modifica a caso qui e' esattamente cio' che vieta
    // [[feedback_no_debug_static_only]].
    const uint8_t k = bt_get_buttons();
    if ((k & B_COIN) && !coin_prev) {
        nmi6502();
        exec6502(2000);
    }
    coin_prev = (k & B_COIN) != 0;
    m6502_save(&main_cpu_state);

    // ---- CPU sonora ----
    is_sound_cpu = true;
    m6502_restore(&sound_cpu_state);
    clockticks6502 = 0;
    clockgoal6502  = 0;
    if (sound_latch_pending) { irq6502(); sound_latch_pending = false; }
    // NMI dal contatore di scansione: 272 righe / 8 = 34 periodi, e scatta ogni
    // DUE periodi -> ~17 per quadro (MAME: `TIMER "8vck" audio_nmi_gen`).
    {
        const int nmi_count = 17;
        const int chunk = BB_SND_CYCLES_PER_FRAME / nmi_count;
        for (int i = 0; i < nmi_count; i++) {
            exec6502(chunk);
            if (sound_nmi_enable) nmi6502();
        }
    }
    m6502_save(&sound_cpu_state);
    is_sound_cpu = false;
}

// ============================================================ task
// ⭐ IL CONTO DELLA RAM INTERNA, scritto PRIMA di flashare
// ([[feedback_audio_muto_e_ram_interna]]): l'heap interno vero e' ~305 KB.
//     stack di questo task            16.384
//     stack del task audio             4.096   (prenotato per PRIMO fra i due)
//     memory[] (RAM emulata)           6.160
//     ay_buf + aud_out                   512
//     fb (240x256x2)                 122.880   <- l'unico con ripiego in PSRAM
//     ------------------------------------------
//                                    150.032 byte su ~305.000
// Largo. E l'ordine e' quello giusto: audio, poi framebuffer.
static void bb_task(void *arg)
{
    (void)arg;
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)BB_W * BB_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();

    memory = (uint8_t *)heap_caps_calloc(1, BB_MEM_TOTAL, MALLOC_CAP_INTERNAL);
    if (!memory) esp_restart();

    memset(palette_cache, 0, sizeof(palette_cache));
    scroll_reg[0] = scroll_reg[1] = 0;
    video_control = 0;
    sound_latch = 0; sound_latch_pending = false; sound_nmi_enable = false;
    coin_prev = false; vblank_flag = false; game_started = 0;
    active_sprites = 0;

#if BB_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    // Le DUE CPU condividono un core solo: si azzera ciascuna e si salva il suo
    // contesto, poi il ciclo del quadro fa restore/save a ogni passaggio.
    is_sound_cpu = false;
    clockticks6502 = 0; clockgoal6502 = 0;
    reset6502();
    m6502_save(&main_cpu_state);

    is_sound_cpu = true;
    clockticks6502 = 0; clockgoal6502 = 0;
    reset6502();
    m6502_save(&sound_cpu_state);
    is_sound_cpu = false;

    bt_input_begin();

    // ⛔⛔⛔ L'AUDIO PRIMA DEL FRAMEBUFFER ([[feedback_audio_muto_e_ram_interna]])
    bb_audio_init();
    if (audio_ok) {
        // ⚠️ La create si CONTROLLA ([[feedback_stack_task_prenotato_per_primo]]).
        if (xTaskCreatePinnedToCore(bb_audio_task, "bb_audio", 4096,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            audio_ok = false;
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

    lcd.clear_fb_black();
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

void brubber_start(void)
{
    xTaskCreatePinnedToCore(bb_task, "brubber", 16384, nullptr, 5, nullptr, 1);
}

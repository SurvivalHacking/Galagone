// ============================================================================
// galaga.cpp — GALAGA (Namco, 1981) sul CABINATONE (ESP32-P4).
//
// ⭐⭐ NON E' UN PORTING NUOVO: e' la **trascrizione** di quello che gira.
//   - EMULAZIONE (bus delle tre Z80, 06xx/51xx, passo del ciclo, interrupt,
//     estrazione degli sprite, stelle) copiata alla lettera da
//     `SPINNERINO PLUS WIFI\BACKUP SPINNERINO PLUS\SPINNERINO\machines\galaga\`
//     ([[feedback_porta_non_riprogettare]]).
//   - VIDEO: si riprendono i blitter **NATIVI** di Galagino V3
//     (`GALAGINO PROGETTO ORIGINALE\...\Files_FULL33\...\machines\galaga\`),
//     non quelli di SPINNERINO. Li' il pannello e' orizzontale e il renderer e'
//     stato riscritto TRASPOSTO (`blit_tile_t`/`blit_sprite_t`), per giunta
//     tagliando 32 righe del quadro. Qui l'area di gioco e' gia' verticale:
//     `fb` E' il quadro nativo 224x288 e a girarlo pensa il PPA. Una rotazione
//     in meno, non una in piu' — ed e' identico a quello che fanno 1942,
//     Time Pilot e Xevious su questa console.
//   - DATI: gli stessi header PROGMEM di SPINNERINO, bit per bit
//     (`machines/galaga/*.h`, rigenerabili da `ROMS/galaga.zip` con
//     `romconv_galaga.py`).
//
// ⛔ Le differenze rispetto al sorgente sono SOLO quelle che l'hardware di
//    destinazione impone, e sono QUATTRO, tutte dichiarate:
//    1) niente `render_row` trasposto (vedi sopra);
//    2) ⛔⛔ COLORI BYTE-SWAPPED: `galaga_colormap_*` e i colori delle stelle
//       sono nel formato del display **SPI** dello SPINNERINO; il pannello DSI
//       li vuole nativi. Si passa da `COL()`. E' la stessa trappola gia' pagata
//       su 1942 (il mare a retino verde/rosso) e su Time Pilot;
//    3) ⛔⛔ il passo dell'accumulatore del WSG: vedi il blocco AUDIO piu' sotto
//       — la costante di SPINNERINO vale per 24 kHz, qui l'I2S gira a 32;
//    4) INPUT: `bt_get_buttons()` al posto di `input->buttons_get()`, e niente
//       `demoSoundsOff()` (suono dell'attract ACCESO, il predefinito di
//       SPINNERINO). [[feedback_tasto_esiste_ma_non_arriva]]: video, audio e
//       input sono ambiente e si riverificano, non si copiano.
//
// L'hardware (MAME `src/mame/namco/galaga.cpp`):
//   maincpu  Z80 @ 3,072 MHz  ROM 16 KB   RST38 di vblank (mascherabile a 6820)
//   subcpu   Z80 @ 3,072 MHz  ROM  4 KB   RST38 di vblank (mascherabile a 6821)
//   sub2cpu  Z80 @ 3,072 MHz  ROM  4 KB   NMI 2x per quadro -> WSG Namco 3 canali
//   Namco 06xx + 51xx (I/O, gettoni e crediti) — simulati, niente MCU
//   Video 224x288 **VERTICALE** (ROT90): tile 8x8 + sprite 16x16 (anche doppi
//   in X e in Y) + il campo di STELLE generato dall'hardware.
//
// ⭐ ROM in FLASH (PROGMEM), come 1942 e Time Pilot: **niente sulla SD**, quindi
//   nessuna schermata di caricamento (il gioco parte subito).
// ============================================================================
// ⚡⚡ L'IDE compila a -Os e qui dentro passano il bus di TRE Z80 e i tre blitter
// per pixel: il pragma vale ([[m68k_ottimizzazioni_cabinatone]] punto 2, e
// [[feedback_ottimizzare_contando_accessi]] caso 4 — su batsugun mancava).
#pragma GCC optimize("O2")

#include <Arduino.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_cache.h"
#if __has_include("driver/ppa.h")
  #include "driver/ppa.h"
  #define GG_HAS_PPA 1
#else
  #define GG_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "audio_pce.h"
#include "galaga.h"

extern "C" {
#include "cpus/z80/Z80.h"
}
#include "z80_bus.h"

#include "machines/galaga/galaga_rom1.h"          // galaga_rom_cpu1[16384]
#include "machines/galaga/galaga_rom2.h"          // galaga_rom_cpu2[4096]
#include "machines/galaga/galaga_rom3.h"          // galaga_rom_cpu3[4096]
#include "machines/galaga/galaga_dipswitches.h"
#include "machines/galaga/galaga_tilemap.h"       // [256][8]  2 bit/px
#include "machines/galaga/galaga_spritemap.h"     // [4][128][16]  2 bit/px
#include "machines/galaga/galaga_cmap_tiles.h"    // [64][4]
#include "machines/galaga/galaga_cmap_sprites.h"  // [64][4]
#include "machines/galaga/galaga_wavetable.h"     // [8][32] signed char
#include "machines/galaga/galaga_sample_boom.h"   // campione dell'esplosione
#include "machines/galaga/galaga_starseed.h"      // 4 insiemi da 63 stelle
#include "machines/galaga/tileaddr_gg.h"          // tileaddr[36][28]
// ⚠️ `galaga_logo.h` NON si include: il logo del menu sta sulla SD
//    (`/sdcard/arcade/galaga.scr`, prodotto da `convert_galaga_logo.py` proprio
//    da quell'header). Includerlo qui costerebbe 43 KB di flash per niente.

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
#define GG_W 224                        // il quadro nativo, VERTICALE
#define GG_H 288
// ⭐ Stessa risoluzione nativa e stesso framebuffer gia' verticale di 1942,
// Time Pilot e Xevious: la geometria si trasferisce davvero, ed e' l'unico caso
// in cui una costante si copia senza ridiscuterla
// ([[feedback_costante_del_primo_caso]]).
#define GG_PANNELLO_GIRATO 1
#if GG_PANNELLO_GIRATO
  // Il fb e' GIA' verticale: per farlo stare coricato nel pannello va
  // pre-ruotato in senso ORARIO, e il PPA ruota in senso ANTIORARIO -> 270.
  // E' il verso di Xevious/Time Pilot, l'OPPOSTO di Raiden (che parte da un fb
  // orizzontale). [[ppa_srm_ordine_operazioni]]
  #define GG_ROT_PPA PPA_SRM_ROTATION_ANGLE_270
  #define GGW   756                     // 288 x 2,625 (asse Y del gioco)
  #define GGH   588                     // 224 x 2,625 (asse X del gioco)
#else
  #define GG_ROT_PPA PPA_SRM_ROTATION_ANGLE_0    // il fb e' gia' verticale
  #define GGW   448                     // 224 x 2
  #define GGH   576                     // 288 x 2
#endif
#define GG_OX ((LCD_H_RES - GGW) / 2)
#define GG_OY ((LCD_V_RES - GGH) / 2)

#define FRAME_US 16667                  // 60 Hz

// ---------------------------------------------------------------- emulazione
// ⚠️ NUMERO TRASCRITTO: `INST_PER_FRAME` di SPINNERINO/Galagino e'
//    300000/60/4 = 1250, cioe' 1250 giri x 4 istruzioni per CPU. Non e' una
//    stima da rifare: e' il passo con cui il gioco gira su hardware vero.
#define INST_PER_FRAME (300000 / 60 / 4)

#define MEM_SIZE 0x2000                 // 8 KB: CPU 0x8000..0x9FFF

// ---------------------------------------------------------------- stato
static uint8_t  *memory = nullptr;
static uint16_t *fb = nullptr, *gamebuf = nullptr;
static size_t    fb_sz = 0, gb_sz = 0;
static void     *panel_fb = nullptr;
#if GG_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
static bool ppa_ok = false;
#endif
static bool ppa_direct = false;

static Z80     cpu[3];
static int     current_cpu = 0;
static char    irq_enable[3];
static char    sub_cpu_reset = 1;
static uint8_t game_started = 0;

static uint8_t  stars_scroll_y = 0;
static uint8_t  starcontrol = 0;
static uint8_t  credit = 0;
static char     credit_mode = 0;
static int      namco_cnt = 0;
static int      namco_busy = 0;
static uint8_t  cs_ctrl = 0;
static int      nmi_cnt = 0;
static int      coincredMode = 0;

// pulsanti: campionati UNA VOLTA per quadro. Le callback del bus li leggono
// molte volte (il 51xx viene interrogato in continuazione) e la lettura deve
// essere COERENTE dentro il quadro, o il rilevamento dei fronti di FIRE/START/
// COIN vedrebbe stati diversi nello stesso frame.
static volatile uint8_t gg_keys = 0;

// registri del WSG: li scrive la CPU sonora (core 1), li legge il task audio
// (core 0) — come su Xevious.
static volatile uint8_t soundregs[32];
// campione dell'esplosione: lo ARMA l'emulazione, lo consuma il task audio
static volatile uint32_t      snd_boom_cnt = 0;   // campioni x2 che restano
static const int8_t * volatile snd_boom_ptr = nullptr;

struct sprite_S { uint16_t code; uint8_t color, flags; short x, y; };
// 128 come nel sorgente (SPINNERINO.ino:855): il ciclo si ferma a 92, ma
// l'ultima iterazione puo' aggiungerne quattro in un colpo.
// ⚠️ A RUNTIME, non come array statico: in un binario con 24 emulatori il .bss
// di un gioco resta occupato anche mentre ne gira un ALTRO, e la RAM interna e'
// la risorsa scarsa — e' cosi' che Ghouls e' diventato muto senza che il suo
// codice cambiasse ([[feedback_audio_muto_e_ram_interna]]). 1,5 KB di globali
// in meno per tutti gli altri giochi, al prezzo di un puntatore.
#define GG_MAX_SPRITES 128
static sprite_S *sprite = nullptr;
static int      active_sprites = 0;

// base della striscia in lavorazione (il `frame_buffer` di machineBase)
static uint16_t *rt = nullptr;

// ============================================================ bus Z80
// Trascritto alla lettera da rdZ80/wrZ80/opZ80 del sorgente SPINNERINO.
static void gg_trigger_sound_explosion(void)
{
    snd_boom_ptr = (const int8_t *)galaga_sample_boom;
    snd_boom_cnt = 2 * sizeof(galaga_sample_boom);
}

static uint8_t gg_op(uint16_t a)
{
    if (current_cpu == 0)      return galaga_rom_cpu1[a];
    else if (current_cpu == 1) return galaga_rom_cpu2[a];
    else                       return galaga_rom_cpu3[a];
}

static uint8_t gg_rd(uint16_t a)
{
    if (a < 16384) {
        if (current_cpu == 0)      return galaga_rom_cpu1[a];
        else if (current_cpu == 1) return galaga_rom_cpu2[a];
        else                       return galaga_rom_cpu3[a];
    }

    // video/sprite RAM
    if ((a & 0xe000) == 0x8000) return memory[a - 0x8000];

    // latch dei DIP. ⚠️ `demoSoundsOff()` qui non esiste: il suono dell'attract
    // resta ACCESO, che e' il predefinito di SPINNERINO (stessa scelta di
    // Time Pilot).
    if ((a & 0xfff8) == 0x6800) {
        const uint8_t dip_a = (GALAGA_DIPA & (0x80 >> (a & 7))) ? 0 : 1;
        const uint8_t dip_b = ((GALAGA_DIPB | GALAGA_DIPB_DEMO_SND)
                               & (0x80 >> (a & 7))) ? 0 : 2;
        return dip_a + dip_b;
    }

    // Namco 06xx: ctrl_r
    if ((a & 0xfe00) == 0x7000) {
        if (a & 0x100) {
            return namco_busy ? 0x00 : 0x10;      // cmd ack
        } else {
            uint8_t retval = 0x00;
            if (cs_ctrl & 1) {                    // bit0 -> 51xx selezionato
                if (!credit_mode) {
                    // in modo non-credito Galaga non usa le mappature dei
                    // pulsanti nei byte 1 e 2: non si implementano
                    const uint8_t map71[] = { 0xff, 0xff, 0xff };
                    if (namco_cnt > 2) return 0xff;
                    retval = map71[namco_cnt];
                } else {
                    static uint8_t prev_mask = 0;
                    static uint8_t fire_timer = 0;

                    // byte 0 = crediti in BCD, byte 1 e 2 = ...FLURD
                    uint8_t mapb1[] = {
                        (uint8_t)(16 * (credit / 10) + credit % 10), 0xff, 0xff
                    };
                    const uint8_t keymask = gg_keys;

                    if (keymask & B_LEFT)  mapb1[1] &= ~0x08;
                    if (keymask & B_UP)    mapb1[1] &= ~0x04;
                    if (keymask & B_RIGHT) mapb1[1] &= ~0x02;
                    if (keymask & B_DOWN)  mapb1[1] &= ~0x01;

                    // il fuoco si riporta solo quando viene PREMUTO
                    if ((keymask & B_FIRE) && !(prev_mask & B_FIRE)) {
                        mapb1[1] &= ~0x10;
                        fire_timer = 1;   // 0 e' troppo corto per le iniziali,
                                          // 5 e' troppo lungo
                    } else if (fire_timer) {
                        mapb1[1] &= ~0x10;
                        fire_timer--;
                    }

                    if ((keymask & B_START) && !(prev_mask & B_START) && credit)
                        credit -= 1;
                    if ((keymask & B_COIN) && !(prev_mask & B_COIN) && (credit < 99))
                        credit += 1;

                    if (namco_cnt > 2) return 0xff;

                    retval = mapb1[namco_cnt];
                    prev_mask = keymask;
                }
                namco_cnt++;
            }
            return retval;
        }
    }
    return 0xff;
}

static void gg_wr(uint16_t a, uint8_t v)
{
    if (a < 16384) return;                        // scritture in ROM ignorate

    if ((a & 0xe000) == 0x8000) memory[a - 0x8000] = v;

    // Namco 06xx
    if ((a & 0xf800) == 0x7000) {
        if (a & 0x100) {                          // 7100
            namco_cnt = 0;
            cs_ctrl = v;
            namco_busy = 5000;                    // ⚠️ questo ritardo e'
                                                  // indispensabile all'avvio
            if (v == 0xa8) gg_trigger_sound_explosion();
        } else {                                  // 7000
            if (cs_ctrl & 1) {
                if (coincredMode) { coincredMode--; return; }
                switch (v) {
                    case 1: coincredMode = 4; break;   // gettoni e crediti: 4 byte
                    case 2: credit_mode = 1;  break;
                    case 3: case 4: break;             // rimappatura del joystick
                    case 5: credit_mode = 0;  break;
                }
                namco_cnt++;
            }
        }
    }

    // registri del WSG (Namco)
    if ((a & 0xffe0) == 0x6800) {
        const int offset = a - 0x6800;
        v &= 0x0f;
        if (soundregs[offset] != v) soundregs[offset] = v;
        return;
    }

    // maschere degli interrupt / reset delle due CPU secondarie
    if ((a & 0xfffc) == 0x6820) {
        if ((a & 3) < 3) {
            irq_enable[a & 3] = v;
        } else {
            sub_cpu_reset = !v;
            credit_mode = 0;                      // questo azzera anche il 51xx
            if (sub_cpu_reset) {
                current_cpu = 1; ResetZ80(&cpu[1]);
                current_cpu = 2; ResetZ80(&cpu[2]);
            }
        }
        return;
    }

    if (v == 0 && a == 0x8210) game_started = 1;  // gg1-4.s L1725

    // controllo del campo di stelle (a000-a007)
    if ((a & 0xfff0) == 0xa000) {
        if (v & 1) starcontrol |=  (1 << (a & 7));
        else       starcontrol &= ~(1 << (a & 7));
        return;
    }
}

static uint8_t gg_in(uint16_t p)             { (void)p; return 0x00; }
static void    gg_out(uint16_t p, uint8_t v) { (void)p; (void)v; }

static const Z80Bus GG_BUS = { gg_rd, gg_wr, gg_in, gg_out, gg_op };

// ============================================================ disegno
// ⛔⛔ Come su 1942 e Time Pilot: le tabelle di colore (e i colori delle stelle)
// vengono dal display **SPI** dello SPINNERINO e sono BYTE-SWAPPED. Il pannello
// DSI li vuole nativi. `__builtin_bswap16` e' UNA istruzione: si applica al
// momento della scrittura, senza tabelle di appoggio in RAM.
#define COL(c) ((uint16_t)__builtin_bswap16((uint16_t)(c)))

// tile 8x8 — renderer NATIVO di Galagino V3, trascritto
static void gg_blit_tile(short row, char col)
{
    const uint16_t addr = tileaddr[row][col];
    if (memory[addr] == 0x24) return;             // tile vuota: si salta

    const uint16_t *tile   = galaga_tilemap[memory[addr]];
    const uint16_t *colors = galaga_colormap_tiles[memory[0x400 + addr] & 63];

    uint16_t *ptr = rt + 8 * col;
    for (char r = 0; r < 8; r++, ptr += (GG_W - 8)) {
        uint16_t pix = *tile++;
        for (char c = 0; c < 8; c++, pix >>= 2) {
            if (pix & 3) *ptr = COL(colors[pix & 3]);
            ptr++;
        }
    }
}

// sprite 16x16 — renderer NATIVO di Galagino V3, trascritto.
// Disegna su UNA striscia da 224x8, quindi viene chiamato piu' volte per lo
// stesso sprite. La maschera taglia le colonne fuori schermo: i pixel mascherati
// hanno pen 0 e `colors[0]` e' 0 (controllato sopra), quindi non si scrive nulla
// fuori dal quadro anche quando x e' negativo.
static void gg_blit_sprite(short row, uint8_t s)
{
    const unsigned long *spr = galaga_sprites[sprite[s].flags & 3][sprite[s].code];
    const uint16_t *colors = galaga_colormap_sprites[sprite[s].color & 63];
    if (colors[0] != 0) return;                   // voce di colormap non valida

    unsigned long mask = 0xffffffff;
    if (sprite[s].x < 0)          mask <<= -2 * sprite[s].x;
    if (sprite[s].x > GG_W - 16)  mask >>= (2 * (sprite[s].x - (GG_W - 16)));

    const short y_offset = sprite[s].y - 8 * row;

    uint8_t lines2draw = 8;
    if (y_offset < -8) lines2draw = 16 + y_offset;

    uint16_t startline = 0;
    if (y_offset > 0) { startline = y_offset; lines2draw = 8 - y_offset; }

    if (y_offset < 0) spr -= y_offset;            // si entra dentro l'immagine

    uint16_t *ptr = rt + sprite[s].x + GG_W * startline;

    for (char r = 0; r < lines2draw; r++, ptr += (GG_W - 16)) {
        unsigned long pix = *spr++ & mask;
        for (char c = 0; c < 16; c++, pix >>= 2) {
            const uint16_t col = colors[pix & 3];
            if (col) *ptr = COL(col);
            ptr++;
        }
    }
}

// campo di stelle generato dall'hardware — trascritto
static void gg_render_stars_set(short row, const struct galaga_star *set)
{
    for (char star_cntr = 0; star_cntr < 63; star_cntr++) {
        const struct galaga_star *s = set + star_cntr;

        const uint16_t x = (244 - s->x) & 0xff;
        // ⚠️ `y` e' UNSIGNED apposta: sotto la striscia il calcolo va in
        //    negativo e ci si affida all'avvolgimento perche' `y < 8` sia
        //    falso. E' cosi' nel sorgente che gira: non si "corregge".
        const uint16_t y = ((s->y + stars_scroll_y) & 0xff) + 16 - row * 8;

        if (y < 8 && x < GG_W) rt[GG_W * y + x] = COL(s->col);
    }
}

static void gg_render_row(short row)
{
    if (starcontrol & 0x20) {
        // due insiemi di stelle, scelti da questi bit
        gg_render_stars_set(row, galaga_star_set[(starcontrol & 0x08) ? 1 : 0]);
        gg_render_stars_set(row, galaga_star_set[(starcontrol & 0x10) ? 3 : 2]);
    }

    for (uint8_t s = 0; s < active_sprites; s++)
        if ((sprite[s].y < 8 * (row + 1)) && ((sprite[s].y + 16) > 8 * row))
            gg_blit_sprite(row, s);

    for (char col = 0; col < 28; col++) gg_blit_tile(row, col);
}

// estrazione degli sprite (compresi i doppi in X e in Y) — trascritta.
//
// ⚠️ DIFETTO EREDITATO, MISURATO E LASCIATO COM'E'. Il controllo `code < 128`
//    protegge solo il PRIMO dei quattro blocchi: i tre delle copie (doppio in X,
//    in Y, in tutti e due) ricopiano `spr` senza rifarlo, e per giunta gli
//    sommano fino a +3. `galaga_sprites` ha esattamente 128 voci per variante,
//    quindi un codice fuori tabella pesca nella variante di flip successiva.
//    E' cosi' in Galagino V3 e in SPINNERINO, cioe' nel codice che gira da anni.
//    Misurato con `_verify_gfx/galaga_harness/mk_ggtest.py` su 3.600 quadri
//    (60 s, partita vera): **160 voci fuori tabella in lista e solo 10
//    effettivamente disegnate** — 10 quadri su 3.600, lo 0,3%.
//    ⛔ NON si "corregge" qui: aggiungere la guardia toglierebbe 10 sprite al
//    minuto che il porting di riferimento DISEGNA, cioe' cambierebbe l'immagine
//    rispetto a quella collaudata ([[feedback_porta_non_riprogettare]]). Se un
//    giorno l'utente segnalasse uno sprite sbagliato che lampeggia, il posto da
//    guardare e' QUESTO, e il numero da confrontare e' quello qui sopra.
static void gg_prepare_frame(void)
{
    active_sprites = 0;
    for (int idx = 0; idx < 64 && active_sprites < 92; idx++) {
        const uint8_t *sprite_base_ptr = memory + 2 * (63 - idx);
        if ((sprite_base_ptr[0x1b80 + 1] & 2) != 0) continue;   // non visibile

        sprite_S spr;
        spr.code  = sprite_base_ptr[0x0b80];
        spr.color = sprite_base_ptr[0x0b80 + 1];
        spr.flags = sprite_base_ptr[0x1b80];
        spr.x = (short)(sprite_base_ptr[0x1380] - 16);
        spr.y = (short)(sprite_base_ptr[0x1380 + 1] +
                        0x100 * (sprite_base_ptr[0x1b80 + 1] & 1) - 40);

        if ((spr.code < 128) &&
            (spr.y > -16) && (spr.y < GG_H) &&
            (spr.x > -16) && (spr.x < GG_W)) {
            sprite[active_sprites] = spr;
            // per gli sprite doppi in orizzontale questo diventa il pezzo code+2
            if (spr.flags & 0x08) sprite[active_sprites].code += 2;
            active_sprites++;
        }

        if ((spr.flags & 0x08) &&
            (spr.y > -16) && (spr.y < GG_H) &&
            ((spr.x + 16) >= -16) && ((spr.x + 16) < GG_W)) {
            sprite[active_sprites] = spr;
            sprite[active_sprites].x += 16;
            active_sprites++;
        }

        if ((spr.flags & 0x04) &&
            ((spr.y + 16) > -16) && ((spr.y + 16) < GG_H) &&
            (spr.x > -16) && (spr.x < GG_W)) {
            sprite[active_sprites] = spr;
            sprite[active_sprites].code += 3;
            sprite[active_sprites].y += 16;
            active_sprites++;
        }

        if (((spr.flags & 0x0c) == 0x0c) &&
            ((spr.y + 16) > -16) && ((spr.y + 16) < GG_H) &&
            ((spr.x + 16) > -16) && ((spr.x + 16) < GG_W)) {
            sprite[active_sprites] = spr;
            sprite[active_sprites].code += 1;
            sprite[active_sprites].x += 16;
            sprite[active_sprites].y += 16;
            active_sprites++;
        }
    }

    // il quadro si aggiorna ogni due frame: la velocita' di scorrimento e'
    // percio' raddoppiata
    static const signed char speeds[8] = { -1, -2, -3, 0, 3, 2, 1, 0 };
    stars_scroll_y += 2 * speeds[starcontrol & 7];
}

static void gg_render(void)
{
    gg_prepare_frame();
    memset(fb, 0, (size_t)GG_W * GG_H * 2);       // lo sfondo di Galaga e' nero
    for (short row = 0; row < 36; row++) {
        rt = fb + (size_t)row * 8 * GG_W;
        gg_render_row(row);
    }
}

// ⛔⛔ La barra del volume va nella BANDA NERA del pannello, non dentro il
// gioco: su uno schermo ruotato «in alto sul display» non e' «in alto in fb».
// Stessa funzione e stesse misure assolute di Xevious, 1942 e Time Pilot.
static void gg_vol_bar_pannello(void)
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

// ============================================================ audio: WSG Namco
// Tre canali a tavola d'onda. Ogni canale ha una frequenza a 20 bit (5 nibble
// nei registri) e un volume a 4 bit; la forma d'onda e' una delle 8 da 32
// campioni firmati, scelta da un registro.
//
// ⛔⛔⛔ QUI STA L'UNICA DIVERGENZA VERA DAL SORGENTE, ed e' voluta.
// Il generatore vero somma la frequenza a un accumulatore di **20 bit a 96 kHz**
// e usa i 5 bit alti come indice. SPINNERINO (che eredita Galagino) scrive
//     snd_cnt += freq;   indice = (snd_cnt >> 13) & 0x1f
// che e' l'equivalente ESATTO **a 24 kHz** (96000/24000 = 4, e >>15 di 4*freq
// e' come >>13 di freq). Ma su quella scheda l'I2S gira davvero a **32 kHz**
// ([[spinnerino_audio_i2s_32khz]]: `i2s_set_sample_rates` e' codice morto col
// driver nuovo), quindi li' Galaga suona un terzo troppo veloce — lo stesso
// difetto che in `audio.cpp` era gia' stato corretto per il SN76489 di Gigas
// (11 -> 8) e che sul WSG non era mai stato applicato.
// Qui l'I2S e' a 32 kHz DICHIARATI (PCE_SAMPLERATE), quindi si usa la forma
// corretta: passo x3 su un accumulatore di 20 bit, indice = bit 19..15. E'
// identica a quella di `xevious.cpp`, che e' lo STESSO chip su questa console e
// che l'utente ha confermato «perfetto» sul cabinato.
#define AUD_RATE   PCE_SAMPLERATE              // 32000, clock dell'I2S/ES8311
#define AUD_CHUNK  64                          // 2 ms per blocco
#define WSG_STEP   (96000 / AUD_RATE)          // 3
// ⭐ Guadagno: il mix grezzo dei 3 canali picca a 3 x 15 x 7 = 315 su 32767,
//    cioe' -40 dBFS = inudibile. x32 porta il picco a 10080 = -10 dBFS. E' lo
//    stesso valore di Xevious, che ha lo stesso chip e lo stesso codec.
#define AUD_GAIN   32
// ⭐ L'esplosione: campione a 16 kHz (il puntatore avanza ogni DUE campioni, ed
//    e' per questo che il contatore parte dal DOPPIO della lunghezza) sommato
//    al WSG **prima** del guadagno, cosi' il suo livello resta legato a quello
//    degli altri suoni. Guadagno 3, com'e' nel sorgente che gira.
#define BOOM_GAIN  3

static int16_t *aud_out = nullptr;
static uint32_t wsg_acc[3];

// Genera `frames` campioni STEREO (L=R). Tenuta separata dal task apposta: cosi'
// l'harness del PC puo' ESTRARLA dal file vero e misurare il suono offline,
// invece di verificarne una propria copia
// ([[feedback_verify_against_source_not_copy]]).
static void gg_wsg_block(int16_t *out, int frames)
{
    // i registri si rileggono una volta per blocco (2 ms), non per campione
    const signed char *wave[3];
    uint32_t freq[3];
    int vol[3];
    for (int ch = 0; ch < 3; ch++) {
        wave[ch] = galaga_wavetable[soundregs[ch * 5 + 0x05] & 0x07];
        uint32_t f = (ch == 0) ? soundregs[0x10] : 0;   // il nibble basso ce l'ha
        f += (uint32_t)soundregs[ch * 5 + 0x11] << 4;   // solo il canale 0
        f += (uint32_t)soundregs[ch * 5 + 0x12] << 8;
        f += (uint32_t)soundregs[ch * 5 + 0x13] << 12;
        f += (uint32_t)soundregs[ch * 5 + 0x14] << 16;
        freq[ch] = f;
        vol[ch] = soundregs[ch * 5 + 0x15] & 0x0F;
    }

    for (int i = 0; i < frames; i++) {
        int value = 0;
        for (int ch = 0; ch < 3; ch++) {
            if (!vol[ch]) continue;
            value += vol[ch] * wave[ch][(wsg_acc[ch] >> 15) & 0x1F];
        }
        for (int ch = 0; ch < 3; ch++)
            wsg_acc[ch] = (wsg_acc[ch] + freq[ch] * WSG_STEP) & 0xFFFFF;

        if (snd_boom_cnt) {
            value += *snd_boom_ptr * BOOM_GAIN;
            if (snd_boom_cnt & 1) snd_boom_ptr++;
            snd_boom_cnt--;
        }

        int v = value * AUD_GAIN;
        if (v >  32767) v =  32767;
        if (v < -32768) v = -32768;
        out[i * 2] = out[i * 2 + 1] = (int16_t)v;
    }
}

static void gg_audio_task(void *arg)
{
    (void)arg;
    audio_pce_begin();
    for (;;) {
        gg_wsg_block(aud_out, AUD_CHUNK);
        // la write BLOCCA finche' il DMA non ha consumato: e' il nostro orologio
        audio_pce_write(aud_out, AUD_CHUNK);
    }
}

// ============================================================ scala + blit
static void gg_scale(void)
{
#if GG_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};
        op.in.buffer          = fb;
        op.in.pic_w           = GG_W; op.in.pic_h   = GG_H;
        op.in.block_w         = GG_W; op.in.block_h = GG_H;
        op.in.block_offset_x  = 0;    op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GGW;
        op.out.pic_h          = direct ? LCD_V_RES : GGH;
        op.out.block_offset_x = direct ? GG_OX : 0;
        op.out.block_offset_y = direct ? GG_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = GG_ROT_PPA;
#if GG_PANNELLO_GIRATO
        // ⛔ le scale sono nel verso del GIOCO, la rotazione in quello
        //    dell'uscita: con 90/270 i due assi si INCROCIANO
        //    ([[ppa_srm_ordine_operazioni]]).
        op.scale_x            = (float)GGH / (float)GG_W;   // 2,625
        op.scale_y            = (float)GGW / (float)GG_H;   // 2,625
#else
        op.scale_x            = (float)GGW / (float)GG_W;
        op.scale_y            = (float)GGH / (float)GG_H;
#endif
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) { ppa_direct = direct; return; }
        ppa_ok = false;
    }
#endif
    // ripiego software: nessuna rotazione, serve solo a non lasciare lo schermo
    // nero se il PPA non parte
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)GG_W << 16) / GGW;
    const uint32_t ystep = ((uint32_t)GG_H << 16) / GGH;
    for (int y = 0; y < GGH; y++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)y * ystep) >> 16) * GG_W;
        uint16_t *dst = gamebuf + (size_t)y * GGW;
        uint32_t ux = 0;
        for (int x = 0; x < GGW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void gg_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(GG_OX, GG_OY, GG_OX + GGW, GG_OY + GGH, gamebuf);
}

// ============================================================ esecuzione CPU
// Trascritto alla lettera da `galaga::run_frame`.
static void gg_run_frame(void)
{
    for (int i = 0; i < INST_PER_FRAME; i++) {
        current_cpu = 0;
        StepZ80(&cpu[0]); StepZ80(&cpu[0]); StepZ80(&cpu[0]); StepZ80(&cpu[0]);
        if (!sub_cpu_reset) {
            current_cpu = 1;
            StepZ80(&cpu[1]); StepZ80(&cpu[1]); StepZ80(&cpu[1]); StepZ80(&cpu[1]);
            current_cpu = 2;
            StepZ80(&cpu[2]); StepZ80(&cpu[2]); StepZ80(&cpu[2]); StepZ80(&cpu[2]);
        }

        if (namco_busy) namco_busy--;

        // contatore dell'NMI per la CPU principale: ctrl[7:5] * 64 * 330 ns
        if ((cs_ctrl & 0xe0) != 0) {
            if (nmi_cnt < (cs_ctrl >> 5) * 64) {
                nmi_cnt++;
            } else {
                current_cpu = 0;
                IntZ80(&cpu[0], INT_NMI);
                nmi_cnt = 0;
            }
        }

        // NMI della CPU sonora alle righe ~64 e ~192
        if (!sub_cpu_reset && !irq_enable[2] &&
            ((i == INST_PER_FRAME / 4) || (i == 3 * INST_PER_FRAME / 4))) {
            current_cpu = 2;
            IntZ80(&cpu[2], INT_NMI);
        }
    }

    if (irq_enable[0]) {
        current_cpu = 0;
        IntZ80(&cpu[0], INT_RST38);
    }
    if (!sub_cpu_reset && irq_enable[1]) {
        current_cpu = 1;
        IntZ80(&cpu[1], INT_RST38);
    }
}

// ============================================================ task
static void gg_task(void *arg)
{
    (void)arg;
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)GG_W * GG_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GGW * GGH * 2, 128);

    lcd.clear_fb_black();

    memory = (uint8_t *)heap_caps_calloc(1, MEM_SIZE, MALLOC_CAP_INTERNAL);
    sprite = (sprite_S *)heap_caps_calloc(GG_MAX_SPRITES, sizeof(sprite_S),
                                          MALLOC_CAP_INTERNAL);
    if (!memory || !sprite) esp_restart();

    memset((void *)soundregs, 0, sizeof(soundregs));
    memset(wsg_acc, 0, sizeof(wsg_acc));
    memset(irq_enable, 0, sizeof(irq_enable));
    sub_cpu_reset = 1;
    starcontrol = 0; stars_scroll_y = 0;
    credit = 0; credit_mode = 0; coincredMode = 0;
    namco_cnt = 0; namco_busy = 0; cs_ctrl = 0; nmi_cnt = 0;
    game_started = 0; active_sprites = 0;
    // stato del campione da ripulire, o al RIENTRO nel gioco si ripartirebbe da
    // meta' esplosione con un puntatore vecchio
    // ([[feedback_init_una_volta_sola_vs_rientro]])
    snd_boom_cnt = 0; snd_boom_ptr = nullptr;

#if GG_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    z80_bus_set(&GG_BUS);
    for (int i = 0; i < 3; i++) {
        current_cpu = i;
        ResetZ80(&cpu[i]);
        cpu[i].IAutoReset = 1;
        cpu[i].TrapBadOps = 0;
    }
    current_cpu = 0;

    bt_input_begin();

    // ⛔⛔⛔ L'AUDIO PRIMA DEL FRAMEBUFFER ([[feedback_audio_muto_e_ram_interna]]):
    //    chi alloca per ultimo resta a secco di RAM interna, e l'audio muto non
    //    lascia nessun segnale. E l'esito della create si CONTROLLA
    //    ([[feedback_stack_task_prenotato_per_primo]]).
    aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (aud_out) {
        if (xTaskCreatePinnedToCore(gg_audio_task, "gg_audio", 8192,
                                    nullptr, 5, nullptr, 0) != pdPASS) {
            heap_caps_free(aud_out);
            aud_out = nullptr;
        }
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

        gg_keys = bt_get_buttons();

        gg_run_frame();
        gg_render();
        gg_scale();
        gg_flush();
        if (ppa_direct) gg_vol_bar_pannello();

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

void galaga_start(void)
{
    xTaskCreatePinnedToCore(gg_task, "galaga", 16384, nullptr, 5, nullptr, 1);
}

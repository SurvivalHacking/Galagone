// ============================================================================
// frogger.cpp — FROGGER (Konami, 1981) sul CABINATONE.
//
// ⭐⭐ NON E' UN PORTING NUOVO: e' la **trascrizione** di quello che gira su
// SPINNERINO PLUS (`BACKUP SPINNERINO PLUS\SPINNERINO\machines\frogger\`), a sua
// volta da Files_FULL33 e dal galagino originale di Till Harbaum
// ([[feedback_porta_non_riprogettare]]). Bus delle due CPU, raccolta degli
// sprite, i tre blitter (caratteri, caratteri con SCROLL di corsia, sprite) e la
// matematica dello scroll sono presi VERBATIM.
//
// L'hardware (MAME `src/mame/galaxian/galaxian.cpp`, letto alla fonte):
//   GAME( 1981, frogger, 0, frogger, frogger, galaxian_state, init_frogger, ROT90, "Konami", ... )
//   void galaxian_state::frogger(machine_config &config) {
//       konami_base(config);  konami_sound_1x_ay8910(config);
//       m_maincpu->set_addrmap(AS_PROGRAM, &galaxian_state::frogger_map);
//   }
//   da galaxian_base():  Z80(config, m_maincpu, GALAXIAN_PIXEL_CLOCK/3/2);   // 3,072 MHz
//                        screen.set_raw(GALAXIAN_PIXEL_CLOCK, 384*3, 0*3, 256*3,
//                                       264, 16, 224+16);
//   da konami_sound_1x_ay8910(): Z80 e **UNA sola AY8910**, tutt'e due a
//                        KONAMI_SOUND_CLOCK/8 = 14.318181/8 = **1.789.773 Hz**.
//   e da init_frogger(): decode_frogger_sound() + decode_frogger_gfx(), cioe'
//                        due scambi di LINEE DATI D0/D1 (li fa il converter).
//
// ⛔ Le differenze rispetto al sorgente sono SOLO quelle che l'ambiente impone,
//    e sono CINQUE, tutte dichiarate:
//    1) ⛔⛔ **COLORI**: `frogger_cmap.h` di galagino ha i valori RGB565
//       **byte-swapped** per il display SPI (`cmapconv.py` fa lo scambio in
//       fondo). Il pannello DSI li vuole NATIVI: l'header lo rigenera
//       `romconv_frogger.py`, che prova lo scambio come UNICA differenza.
//       Stessa trappola di 1942, Bomb Jack, Burnin' Rubber e Nibbler;
//    2) **GEOMETRIA**: niente trasposizione software (la fa il PPA), e la
//       finestra visibile si RITAGLIA — vedi il blocco «geometria»;
//    3) **AUDIO**: una AY-3-8910 **VERA** (quella di Bomb Jack / MotoRace /
//       Burnin' Rubber, col passo del tono /16) al posto dell'approssimazione
//       generica di SPINNERINO, col clock preso dal driver;
//    4) ⛔ **una lettura FUORI DAL BLOCCO corretta**: vedi `fr_rd`;
//    5) INPUT: `bt_get_buttons()` al posto di `input->buttons_get()`.
//
// ⭐ ROM in FLASH: dalla SD arriva **solo il logo del menu**.
// ============================================================================
// ⚡⚡ L'IDE compila a -Os e qui dentro ci sono DUE interpreti Z80 (5.000 + 2.500
// istruzioni per quadro) e tre blitter per pixel che riempiono 224x288 punti a
// ogni quadro ([[m68k_ottimizzazioni_cabinatone]] punto 2).
#pragma GCC optimize("O2")

#include <Arduino.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_cache.h"
#if __has_include("driver/ppa.h")
  #include "driver/ppa.h"
  #define FR_HAS_PPA 1
#else
  #define FR_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "audio_pce.h"
#include "frogger.h"

extern "C" {
#include "cpus/z80/Z80.h"
}
#include "z80_bus.h"

#include "machines/frogger/frogger_dipswitches.h"
#include "machines/frogger/frogger_rom1.h"       // [12288] CPU principale
#include "machines/frogger/frogger_rom2.h"       // [6144]  CPU sonora
#include "machines/frogger/frogger_tilemap.h"    // [256][8]
#include "machines/frogger/frogger_spritemap.h"  // [4][64][16]
#include "machines/frogger/frogger_cmap.h"       // [8][4] RGB565 NATIVI
#include "machines/frogger/tileaddr_frog.h"      // tileaddr[36][28]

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
// ⛔⛔ QUI C'E' LA TRAPPOLA DELL'HARDWARE GALAXIAN, e vale anche per i quattro
// giochi che verranno dopo (galaxian, mooncresta, scramble, supercobra).
// L'ADB dichiara «768x224 R90». **768 non sono pixel**: l'orologio del pennello
// fa TRE punti per ogni pixel visibile (`GALAXIAN_XSCALE = 3`), e infatti la
// fonte dice
//     screen.set_raw(PIXEL_CLOCK, 384*3, 0*3, 256*3, 264, 16, 224+16);
// cioe' X visibile 0..255 e Y visibile 16..239 -> **256x224**, ROT90 ->
// **224x256**. Preso alla lettera, il 768 darebbe una scala sbagliata di 3.
//
// ⭐ Ma il buffer del porting e' **224x288**, non 224x256: galagino usa lo
// schema a **36 righe logiche** (`tileaddr[36][28]`, 36 x 8 = 288) e i suoi
// blitter scartano le righe 0, 1, 34 e 35. Restano 32 righe = **256 pixel**,
// dalla riga 16 alla 271. Cioe' il quadro vero e' gia' dentro il buffer, con
// 16 pixel di bordo sopra e 16 sotto.
// 👉 Quindi NON si scala tutto il buffer: si da' al PPA una **finestra**
// (`block_offset_y = 16`, `block_h = 256`). Scalare le 288 righe intere
// mostrerebbe i bordi e schiaccerebbe l'immagine del 12,5%.
//
// Il pixel non e' quadro (256/224 = 1,143, non 1,333): girato, il giocatore
// vede un 3:4 con 224 campioni in larghezza e 256 in altezza. Le scale del PPA
// sono multipli di 1/16 e perche' il rapporto finale sia 3:4 esatto serve
// `(224a)/(256b) = 3/4` cioe' `b = 7a/6`, con `a` multiplo di 6:
//     a = 42 -> b = 49 :  588 x 784   <- scelta (588 <= 600, ci sta)
//     a = 48 -> b = 56 :  672 x 896   -> 672 > 600, non ci sta
// Stesse scale di NIBBLER, COMMANDO e GYRUSS — ma ricavate da QUI, non copiate.
#define FR_W    224              // larghezza del buffer nativo (gia' verticale)
#define FR_H    288              // altezza del buffer: 36 righe di tile
#define FR_ROWS 36
#define FR_COLS 28
#define FR_VIS_Y0 16             // prima riga VISIBILE dentro il buffer
#define FR_VIS_H  256            // righe visibili (32 righe di tile)

// Lo sfondo blu della meta' alta: MAME `frogger_draw_background()` usa
// `rgb_t(0, 0, 0x47)`, che in RGB565 e' 0x0008. Vedi `fr_render_strip`.
#define FR_BG_BLU 0x0008

#define FR_PANNELLO_GIRATO 1
#if FR_PANNELLO_GIRATO
  #define FR_ROT_PPA PPA_SRM_ROTATION_ANGLE_270
  #define GW    784                     // 256 x 3,0625 (49/16) — asse X del gioco
  #define GH    588                     // 224 x 2,625  (42/16) — asse Y del gioco
#else
  #define FR_ROT_PPA PPA_SRM_ROTATION_ANGLE_0
  #define GW    448                     // 224 x 2,0
  #define GH    512                     // 256 x 2,0
#endif
#define FR_OX ((LCD_H_RES - GW) / 2)
#define FR_OY ((LCD_V_RES - GH) / 2)

#define FRAME_US 16667                  // 60 Hz

// ⚠️ 1250 giri x (4 passi CPU principale + 2 passi CPU sonora) = `INST_PER_FRAME`
// del sorgente (300000/60/4). E' un numero gia' pagato dal collaudo: NON si
// tocca — e nel commento del sorgente c'e' scritto perche', «la velocita' della
// CPU sonora e' cruciale, determina il ritmo di riproduzione dell'audio».
#define FR_INST_PER_FRAME 1250

// La RAM in un blocco solo, con gli stessi indici del sorgente:
#define FR_MEM_RAM     0x0000   // $8000-$87FF  2 KB  RAM di lavoro
#define FR_MEM_VRAM    0x0800   // $A800-$ABFF  1 KB  codici dei caratteri
#define FR_MEM_ORAM    0x0C00   // $B000-$B0FF  256 B attributi + sprite
#define FR_MEM_SNDRAM  0x1000   // $4000-$43FF  1 KB  RAM della CPU sonora
#define FR_MEM_SIZE    0x1400

// ---------------------------------------------------------------- audio: costanti
// UNA sola AY-3-8910 a 1.789.773 Hz (KONAMI_SOUND_CLOCK/8, dal driver).
// ⛔⛔ Il passo del tono e' **/16**, non /8: con /8 esce un'ottava sopra. E' il
// difetto misurato su MotoRace, ancora presente in `timeplt.cpp` e
// `mazinger.cpp` ([[feedback_adattare_il_ritmo_non_le_costanti]]).
// ⚠️ MAME instrada questa AY in una rete a NETLIST (`konami_sound_filter_w` +
// i filtri RC del CTL0..CTL5): quella NON e' emulata qui, come non lo era nel
// porting di partenza. Il timbro e' quello di una AY pulita.
#define AUD_RATE    PCE_SAMPLERATE      // 32000, clock dell'I2S/ES8311
#define AUD_CHUNK   64
#define AY_CLOCK    1789773
// ⭐ Guadagno MISURATO sul picco del WAV dell'harness, non scelto a occhio: un
// chip solo, quindi si divide meno che con due (Burnin' Rubber usa 1/3 con due).
#define AY_GAIN_NUM 1
#define AY_GAIN_DEN 1

static uint8_t  *memory = nullptr;
static uint16_t *fb = nullptr, *gamebuf = nullptr;
static size_t    fb_sz = 0, gb_sz = 0;
static void     *panel_fb = nullptr;
#if FR_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
static bool ppa_ok = false;
#endif
static bool ppa_direct = false;

// ---------------------------------------------------------- stato della scheda
static Z80      cpu[2];
static int      current_cpu = 0;
static uint8_t  irq_enable = 0;         // $B808, abilita l'NMI di fine quadro
static uint8_t  snd_irq_state = 0;      // handshake fra le due CPU ($D002)
static uint8_t  snd_command = 0;        // il latch letto dalla porta A della AY
static uint8_t  snd_ay_port = 0;        // registro selezionato sulla AY
static uint32_t snd_icnt = 0;           // istruzioni della CPU sonora (per il timer)
static uint8_t  game_started = 0;

struct Sprite { uint16_t code; uint8_t color, flags; short x, y; };
static Sprite sprite[16];
static int    active_sprites = 0;
static uint16_t *rt = nullptr;          // base della striscia in disegno

// ⭐ CONTATORI DI COLLAUDO, non di debug: costano due incrementi e li legge
// l'harness sul PC, mai il device. Dicono se due punti dubbi del sorgente
// capitano davvero (vedi `fr_blit_sprite` e `fr_op`).
static unsigned long spr_x_oltre = 0;   // sprite oltre il bordo destro (x > 208)
static unsigned long rom1_oltre  = 0;   // letture della CPU 0 sopra 0x2FFF

static void ay_write_reg(uint8_t reg, uint8_t val);   // sezione audio
static uint8_t ay_read_reg(uint8_t reg);

// ============================================================ bus Z80
// Trascritto alla lettera da rd/wr/in/out/opZ80 del sorgente. Il core Z80 non
// dice QUALE CPU sta chiedendo: si usa `current_cpu`, che il ciclo del quadro
// imposta prima di ogni gruppo di passi (l'idiom di 1942 e Black Tiger).
static uint8_t fr_op(uint16_t a)
{
    if (current_cpu == 0) {
        // ⛔ IL SORGENTE LEGGE FUORI DAL BLOCCO. `frogger_rom_cpu1` e' lungo
        // **0x3000** (12 KB: .26 + .27 + frsm3.7) ma il sorgente indicizza fino
        // a 0x3FFF: sono 4 KB letti oltre l'array. Sull'ESP32 finisce comunque
        // in flash e non si nota, ma e' esattamente la famiglia di difetto di
        // [[feedback_68000_indirizzo_dispari_corrompe_heap]] — un accesso fuori
        // blocco che non da' sintomi finche' non ne da' uno altrove.
        // ✅ MAME dice cosa deve tornare: `frogger_map` ha `map.unmap_value_high()`
        // e carica solo 0x0000-0x2FFF, quindi da 0x3000 in su si legge **0xFF**.
        // `rom1_oltre` conta quante volte succede davvero: se resta a zero, la
        // guardia non cambia niente e il difetto era solo latente.
        if (a < sizeof(frogger_rom_cpu1)) return frogger_rom_cpu1[a];
        rom1_oltre++;
        return 0xFF;
    }
    return (a < sizeof(frogger_rom_cpu2)) ? frogger_rom_cpu2[a] : 0xFF;
}

static uint8_t fr_rd(uint16_t a)
{
    if (current_cpu == 0) {
        if (a < 0x4000) return fr_op(a);            // ROM (con la guardia sopra)

        if ((a & 0xF800) == 0x8000) return memory[FR_MEM_RAM + (a - 0x8000)];

        // Frogger legge $4000 e se torna $55 salta a $4001: qui torna 0.
        if (a == 0x4000) return 0x00;
        if (a == 0x8800) return 0x00;               // watchdog

        // $C000-$FFFF: i due 8255. Ingressi ATTIVI BASSI.
        if ((a & 0xC000) == 0xC000) {
            const uint8_t k = bt_get_buttons();
            uint8_t v = 0xFF;
            if (a == 0xE000) {                      // IN0
                if (k & B_LEFT)  v &= ~0x20;
                if (k & B_RIGHT) v &= ~0x10;
                if (k & B_FIRE)  v &= ~0x08;
                if (k & B_COIN)  v &= ~0x04;
                return v;
            }
            if (a == 0xE002) {                      // IN1: START1 + numero di vite
                v = FROGGER_DIP1 | 0xFC;
                if (k & B_START) v &= ~0x80;
                return v;
            }
            if (a == 0xE004) {                      // IN2: su/giu' + monetiera
                v = FROGGER_DIP2 | 0xF9;
                if (k & B_UP)   v &= ~0x10;
                if (k & B_DOWN) v &= ~0x40;
                return v;
            }
            return v;
        }
        return 0xFF;
    }

    // ---- CPU sonora ----
    if (a < 0x1800) return frogger_rom_cpu2[a];
    if ((a & 0xFC00) == 0x4000) return memory[FR_MEM_SNDRAM + (a & 0x3FF)];
    return 0xFF;
}

static void fr_wr(uint16_t a, uint8_t v)
{
    if (current_cpu == 0) {
        if ((a & 0xF800) == 0x8000) { memory[FR_MEM_RAM + (a - 0x8000)] = v; return; }

        if ((a & 0xFC00) == 0xA800) {               // RAM dei caratteri
            if (!game_started && a == 0xA800 + 800 && v == 1) game_started = 1;
            memory[FR_MEM_VRAM + (a - 0xA800)] = v;
            return;
        }
        if ((a & 0xFF00) == 0xB000) {               // attributi + sprite
            memory[FR_MEM_ORAM + (a - 0xB000)] = v;
            return;
        }
        if (a == 0x8805) return;
        if (a == 0xB808) { irq_enable = v & 1; return; }
        if (a == 0xB80C) return;                    // ribaltamento Y
        if (a == 0xB810) return;                    // ribaltamento X
        if (a == 0xB818) return;                    // contamonete 1
        if (a == 0xB81C) return;                    // contamonete 2

        if ((a & 0xC000) == 0xC000) {
            if (a == 0xD000) { snd_command = v; return; }   // latch per la CPU sonora
            if (a == 0xD002) {
                // ⭐ Fronte di salita sul bit 3 = interrupt alla CPU sonora.
                // Lo stato si tiene in due bit: 1 = «alzato dalla principale»,
                // 2 = «da consegnare». E' un IRQ di LIVELLO travestito: la
                // consegna aspetta che il sonoro abiliti gli interrupt, non si
                // butta ([[feedback_irq_di_livello_non_si_scarta]]).
                if (!(snd_irq_state & 1) && (v & 8)) snd_irq_state |= 1;
                if (!(v & 8) && (snd_irq_state & 1)) {
                    snd_irq_state |= 2;
                    snd_irq_state &= 0xFE;
                }
                return;
            }
            if (a == 0xD006) return;                // parola di controllo 8255 #1
            if (a == 0xE006) return;                // parola di controllo 8255 #2
        }
        return;
    }

    // ---- CPU sonora ----
    if ((a & 0xFC00) == 0x4000) { memory[FR_MEM_SNDRAM + (a & 0x3FF)] = v; return; }
    if ((a & 0xF000) == 0x6000) return;             // filtri RC: non emulati
}

static void fr_out(uint16_t p, uint8_t v)
{
    if (current_cpu != 1) return;
    if ((p & 0xFF) == 0x40) { ay_write_reg(snd_ay_port, v); return; }  // dato
    if ((p & 0xFF) == 0x80) { snd_ay_port = v & 15; return; }          // indirizzo
}

static uint8_t fr_in(uint16_t p)
{
    // Tabella del timer letta dalla porta B della AY. Sorgente e commento
    // presi alla lettera: AY e Z80 girano tutt'e due a 1,75 MHz nominali e il
    // contatore va allo stesso passo; usare il conto delle ISTRUZIONI non e'
    // perfetto (non durano tutte uguale) ma e' quello che gira.
    static const uint8_t frogger_timer[20] = {
        0x00, 0x10, 0x00, 0x10, 0x08, 0x18, 0x08, 0x18, 0x40, 0x50,
        0x80, 0x90, 0x80, 0x90, 0x88, 0x98, 0x88, 0x98, 0xC0, 0xD0
    };
    if (current_cpu == 1 && (p & 0xFF) == 0x40) {
        if (snd_ay_port < 14) return ay_read_reg(snd_ay_port);
        if (snd_ay_port == 14) return snd_command;              // porta A = latch
        if (snd_ay_port == 15) return frogger_timer[(snd_icnt / 20) % 20];
        return 0;
    }
    return 0;
}

static const Z80Bus FR_BUS = { fr_rd, fr_wr, fr_in, fr_out, fr_op };

// ============================================================ disegno
// ⭐ I tre blitter sono presi VERBATIM dal sorgente. L'unica differenza e' che
// scrivono in `fb` (che QUI e' il quadro nativo, senza trasposizione a valle) e
// che `pgm_read_*` diventa un accesso diretto.

static inline const unsigned short *fr_tile_rom(uint16_t addr)
{
    return frogger_tilemap[addr];
}
static inline const unsigned short *fr_color_rom(uint16_t addr)
{
    return frogger_colormap[addr];
}
static inline const unsigned long *fr_sprite_rom(uint8_t flags, uint8_t code)
{
    return frogger_sprites[flags][code];
}

// ---- carattere 8x8 senza scroll --------------------------------------------
static void fr_blit_tile(short row, char col)
{
    if (row < 2 || row >= 34) return;
    const uint16_t addr = tileaddr[row][col];
    const unsigned short *tile = fr_tile_rom(memory[FR_MEM_VRAM + addr]);

    // Frogger ha una gestione del colore ridottissima: un solo attributo ogni
    // due byte, e i tre bit vanno rimescolati prima di indicizzare.
    const int c = memory[FR_MEM_ORAM + 2 * (addr & 31) + 1] & 7;
    const unsigned short *colors = fr_color_rom(((c >> 1) & 0x03) | ((c << 2) & 0x04));

    uint16_t *p = rt + 8 * col;
    for (char r = 0; r < 8; r++, p += (FR_W - 8)) {
        unsigned short pix = *tile++;
        for (char k = 0; k < 8; k++, pix >>= 2) {
            if (pix & 3) *p = colors[pix & 3];
            p++;
        }
    }
}

// ---- carattere 8x8 con lo SCROLL di corsia ----------------------------------
// ⭐ E' la cosa che distingue Frogger: ogni corsia (acqua e strada) scorre per
// conto suo, e il pezzo di tile che sborda a sinistra si disegna a parte con la
// colonna «-1». La matematica e' quella del sorgente, riga per riga.
static void fr_blit_tile_scroll(short row, signed char col, short scroll)
{
    if (row < 2 || row >= 34) return;

    uint16_t addr;
    uint16_t mask = 0xFFFF;
    const int sub = scroll & 0x07;
    if (col >= 0) {
        addr = tileaddr[row][col];
        // un tile piu' in la' (8 pixel) sono 32 indirizzi
        addr = (addr + ((scroll & ~7) << 2)) & 1023;
        if (sub != 0 && col == 27) mask = 0xFFFF >> (2 * sub);
    } else {
        // colonna negativa: il caso speciale del tile piu' a sinistra, visibile
        // solo in parte
        addr = tileaddr[row][0];
        addr = (addr + 32 + ((scroll & ~7) << 2)) & 1023;
        mask = (uint16_t)(0xFFFF << (2 * (8 - sub)));
    }

    const unsigned short *tile = fr_tile_rom(memory[FR_MEM_VRAM + addr]);
    const int c = memory[FR_MEM_ORAM + 2 * (addr & 31) + 1] & 7;
    const unsigned short *colors = fr_color_rom(((c >> 1) & 0x03) | ((c << 2) & 0x04));

    uint16_t *p = rt + 8 * col + sub;
    for (char r = 0; r < 8; r++, p += (FR_W - 8)) {
        unsigned short pix = (unsigned short)(*tile++ & mask);
        for (char k = 0; k < 8; k++, pix >>= 2) {
            if (pix & 3) *p = colors[pix & 3];
            p++;
        }
    }
}

// ---- sprite 16x16, quattro orientamenti gia' nei dati -----------------------
static void fr_blit_sprite(short row, uint8_t s)
{
    const unsigned long *spr = fr_sprite_rom(sprite[s].flags & 3, (uint8_t)sprite[s].code);
    const unsigned short *colors = fr_color_rom(sprite[s].color);

    unsigned long mask = 0xFFFFFFFFul;
    if (sprite[s].x < 0) mask <<= -2 * sprite[s].x;
    // ⛔⛔ QUI IL SORGENTE HA UNO SPOSTAMENTO NEGATIVO. La riga originale e'
    //     if (spr.x > 224-16) mask >>= 2*(spr.x - 224 - 16);
    // La condizione scatta per x > 208, ma l'esponente e' `x - 240`, che li' e'
    // fra -31 e -17: uno shift di quantita' NEGATIVA e' comportamento
    // indefinito in C, e quel che ne esce dipende dal compilatore. Quasi
    // sicuramente si voleva `x - (224-16)`.
    // ✅ Non lo «correggo» — sarebbe riprogettare ([[feedback_porta_non_riprogettare]])
    //    e cambierebbe il ritaglio degli sprite sul bordo destro. Lo rendo solo
    //    NON indefinito e lo CONTO: se `spr_x_oltre` resta a zero, il caso non
    //    capita mai e la questione e' chiusa senza toccare niente — la stessa
    //    disciplina del banco dei caratteri di Nibbler
    //    ([[feedback_chip_finto_risponde_bugia]]: uno stub va misurato).
    if (sprite[s].x > FR_W - 16) {
        spr_x_oltre++;
        const int sh = 2 * (sprite[s].x - FR_W - 16);
        if (sh > 0 && sh < 32) mask >>= sh;
    }

    const short y_offset = sprite[s].y - 8 * row;
    unsigned char lines2draw = 8;
    if (y_offset < -8) lines2draw = (unsigned char)(16 + y_offset);
    unsigned short startline = 0;
    if (y_offset > 0) { startline = (unsigned short)y_offset; lines2draw = (unsigned char)(8 - y_offset); }
    if (y_offset < 0) spr -= y_offset;

    // ⛔⛔ E IL CONTROLLO SULLA COLONNA C'E', anche se nel sorgente non c'era.
    // Li' il ritaglio a destra lo faceva SOLO la maschera qui sopra — quella con
    // lo spostamento negativo. L'harness dice che il caso capita **72 volte**
    // nell'attract, quindi non e' teorico: senza controllo un tile a x=220
    // scriverebbe 12 pixel all'INIZIO DELLA RIGA SOTTO. E' la stessa guardia
    // `px >= 0 && px < W` che hanno gia' i blitter di Burnin' Rubber: puo' solo
    // TOGLIERE pixel che finirebbero dove non devono, mai aggiungerne
    // ([[feedback_ottimizzare_contando_accessi]] punto 4: una modifica che
    // cambia l'immagine non e' un'ottimizzazione — qui infatti e' una
    // correzione, ed e' misurata contro il fotogramma di MAME).
    const int sx = sprite[s].x;
    uint16_t *p = rt + sx + FR_W * startline;
    for (char r = 0; r < lines2draw; r++, p += (FR_W - 16)) {
        unsigned long pix = *spr++ & mask;
        for (char k = 0; k < 16; k++, pix >>= 2) {
            const int px = sx + k;
            if ((pix & 3) && px >= 0 && px < FR_W) *p = colors[pix & 3];
            p++;
        }
    }
}

// ---- raccolta degli sprite --------------------------------------------------
static void fr_extract_sprites(void)
{
    active_sprites = 0;
    // Frogger ha 8 sprite, negli ultimi 32 byte della RAM attributi ($B040).
    for (int idx = 7; idx >= 0 && active_sprites < 16; idx--) {
        const uint8_t *b = memory + FR_MEM_ORAM + 0x40 + 4 * idx;
        if (!b[3]) continue;

        Sprite s;
        short x = b[0];
        x = (short)((((x << 4) & 0xF0) | ((x >> 4) & 0x0F)) - 16);   // nibble scambiati
        s.x = x;
        s.y = (short)(b[3] + 16);
        uint8_t c = b[2] & 7;
        s.color = (uint8_t)(((c >> 1) & 0x03) | ((c << 2) & 0x04));
        s.code  = (uint16_t)(b[1] & 0x3F);
        // ⚠️ Trascritto com'e': il sorgente ricava ENTRAMBI i bit di
        // orientamento dallo stesso bit 7, quindi i valori possibili sono solo
        // 0 e 3. Non e' una svista mia — e' cosi' nel codice che gira, e
        // toccarlo sarebbe riprogettare ([[feedback_porta_non_riprogettare]]).
        s.flags = (uint8_t)(((b[1] & 0x80) ? 1 : 0) | ((b[1] & 0x80) ? 2 : 0));

        if (s.y > -16 && s.y < FR_H && s.x > -16 && s.x < FR_W)
            sprite[active_sprites++] = s;
    }
}

// ---- una striscia di 8 righe ------------------------------------------------
static void fr_render_strip(short row)
{
    // La meta' alta dello schermo ha lo sfondo BLU, e non viene dalla tavolozza:
    // MAME lo disegna a parte con `frogger_draw_background()` ->
    // `background_draw_colorsplit(..., rgb_t(0, 0, 0x47), 128, 128)`, cioe' un
    // colore FISSO sulla meta' del quadro (game x 0..127 = qui le prime 128
    // righe visibili: 16 strisce da 8, le righe 2..17). Il taglio del sorgente
    // e' gia' esatto.
    // ⚠️ NEL CONFRONTO COL FOTOGRAMMA DI MAME QUESTE 8 RIGHE RESTANO DIVERSE, ed
    // e' atteso: lo screenshot dell'ADB ha il blu fino a y=135, cioe' **136**
    // righe. Il perche' sta scritto nel driver, sopra la chiamata:
    //     «according to schematics it is at 128+8; but it has been verified
    //      different on real machine. Video proof: youtube ssr69mQf224»
    // Cioe' MAME e' passato da 136 (schemi) a 128 (macchina vera) e lo
    // screenshot e' di prima. Si segue il driver di OGGI
    // ([[feedback_mame_driver_source]]) — e' la stessa famiglia di scarto atteso
    // dei pesi della tavolozza vecchia su MotoRace.
    // ⛔ Il COLORE invece no: il sorgente fa `memset(rt, 8, ...)`, che riempie
    // **tutti e due i byte** e produce 0x0808 = un blu con un pizzico di rosso
    // (il commento originale lo dice: «using 8 in fact adds a tiny fraction of
    // red as well. But that does not hurt»). Qui si scrive il valore giusto a
    // 16 bit: rgb_t(0,0,0x47) in RGB565 e' **0x0008**. Sono 8/255 di rosso di
    // differenza su meta' schermo — invisibili a occhio, ma bastano a far
    // divergere il confronto col fotogramma di MAME, e questo confronto e'
    // l'unica prova che il porting e' giusto.
    if (row >= 2 && row <= 17) {
        uint16_t *p = rt;
        for (int i = 0; i < FR_W * 8; i++) *p++ = FR_BG_BLU;
    }

    if (row <= 1 || row >= 34) return;

    // lo scroll di questa corsia (nibble scambiati)
    uint8_t scroll = memory[FR_MEM_ORAM + 2 * (row - 2)];
    scroll = (uint8_t)(((scroll << 4) & 0xF0) | ((scroll >> 4) & 0x0F));

    if (scroll == 0) {
        for (char col = 0; col < FR_COLS; col++) fr_blit_tile(row, col);
    } else {
        // se lo scroll non e' multiplo di 8 serve anche il frammento di
        // sinistra, prima delle 28 colonne
        if (scroll & 7) fr_blit_tile_scroll(row, -1, (short)scroll);
        for (signed char col = 0; col < FR_COLS; col++)
            fr_blit_tile_scroll(row, col, (short)scroll);
    }

    for (uint8_t s = 0; s < active_sprites; s++)
        if (sprite[s].y < 8 * (row + 1) && (sprite[s].y + 16) > 8 * row)
            fr_blit_sprite(row, s);
}

static void fr_render(void)
{
    fr_extract_sprites();
    memset(fb, 0, (size_t)FR_W * FR_H * 2);
    for (short srow = 0; srow < FR_ROWS; srow++) {
        rt = fb + (size_t)srow * 8 * FR_W;
        fr_render_strip(srow);
    }
}

// ⛔⛔ La barra del volume va nella BANDA NERA del pannello, in pixel di
// PANNELLO e non di gioco. Stessa funzione e stesse misure di Time Pilot, 1942,
// MotoRace, Pac-Man, Bomb Jack, Commando, Burnin' Rubber e Nibbler.
static void fr_vol_bar_pannello(void)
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

// ============================================================ audio: 1x AY-3-8910
// ⭐ La AY VERA (quella di Bomb Jack, MotoRace e Burnin' Rubber) al posto
// dell'approssimazione generica di SPINNERINO. Clock dal driver:
// `AY8910(config, m_ay8910[0], KONAMI_SOUND_CLOCK/8)` = 1.789.773 Hz.
struct AY {
    uint8_t  reg[16];
    float    phase[3], noise_ph, env_ph;
    uint32_t lfsr;
    uint8_t  noise_bit;
    int      env_pos, env_dir;
    bool     env_stop;
    float    clock;
};
static AY ay;
static bool audio_ok = false;
static int32_t *ay_buf = nullptr;
static int16_t *aud_out = nullptr;

static void ay_reset_chip(AY &A)
{
    memset(A.reg, 0, sizeof(A.reg));
    A.lfsr = 1; A.noise_bit = 0;
    A.phase[0] = A.phase[1] = A.phase[2] = 0.0f;
    A.noise_ph = A.env_ph = 0.0f;
    A.env_pos = 15; A.env_dir = -1; A.env_stop = false;
    A.clock = (float)AY_CLOCK;
}

static void ay_write_reg(uint8_t reg, uint8_t val)
{
    if (reg > 15) return;
    ay.reg[reg] = val;
    if (reg == 13) {
        ay.env_ph = 0; ay.env_stop = false;
        ay.env_dir = (val & 0x04) ? +1 : -1;
        ay.env_pos = (val & 0x04) ? 0 : 15;
    }
}

// ⚠️ La CPU sonora RILEGGE i registri della AY (il sorgente lo fa per i primi
// 14): serve quindi l'ombra, non basta generare il suono.
static uint8_t ay_read_reg(uint8_t reg) { return (reg < 16) ? ay.reg[reg] : 0; }

static void ay_render_add(AY &A, int32_t *dst, int n)
{
    const float step  = A.clock / 16.0f / (float)AUD_RATE;   // ⛔ /16, vedi sopra
    const float nstep = A.clock / 16.0f / (float)AUD_RATE;
    const float estep = A.clock / 256.0f / (float)AUD_RATE;

    for (int i = 0; i < n; i++) {
        A.noise_ph += nstep;
        const int nper = (A.reg[6] & 0x1F) ? (A.reg[6] & 0x1F) : 1;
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
                    const uint8_t sh = A.reg[13] & 0x0F;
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
            const int per = A.reg[2 * c] | ((A.reg[2 * c + 1] & 0x0F) << 8);
            const int p = per ? per : 1;
            A.phase[c] += step;
            while (A.phase[c] >= (float)p) A.phase[c] -= (float)p;
            const int tone = (A.phase[c] < (float)p * 0.5f) ? 1 : 0;
            const bool t_on = !((A.reg[7] >> c) & 1);
            const bool n_on = !((A.reg[7] >> (c + 3)) & 1);
            const int lvl = (A.reg[8 + c] & 0x10) ? A.env_pos : (A.reg[8 + c] & 0x0F);
            if (!lvl) continue;
            if ((t_on ? tone : 1) & (n_on ? A.noise_bit : 1)) out += lvl * 546;
        }
        dst[i] += out;
    }
}

// un blocco: e' il pezzo che l'harness chiama direttamente per il WAV
static void fr_audio_block(void)
{
    memset(ay_buf, 0, AUD_CHUNK * sizeof(int32_t));
    ay_render_add(ay, ay_buf, AUD_CHUNK);
    for (int i = 0; i < AUD_CHUNK; i++) {
        int v = ay_buf[i] * AY_GAIN_NUM / AY_GAIN_DEN;
        if (v >  32767) v =  32767;
        if (v < -32768) v = -32768;
        aud_out[i * 2] = aud_out[i * 2 + 1] = (int16_t)v;    // la AY e' MONO
    }
    audio_pce_write(aud_out, AUD_CHUNK);
}

static void fr_audio_init(void)
{
    ay_buf  = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_INTERNAL);
    aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!ay_buf || !aud_out) return;
    ay_reset_chip(ay);
    audio_pce_begin();
    audio_ok = true;
}

static void fr_audio_task(void *arg) { (void)arg; for (;;) fr_audio_block(); }

// ============================================================ scala + blit
static void fr_scale(void)
{
#if FR_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};
        op.in.buffer          = fb;
        op.in.pic_w           = FR_W;      op.in.pic_h   = FR_H;
        // ⭐ LA FINESTRA: si scalano solo le 256 righe VISIBILI, dalla 16.
        // Le 16 sopra e le 16 sotto sono il bordo del buffer a 36 righe di
        // galagino, non fanno parte del quadro (vedi il blocco «geometria»).
        op.in.block_w         = FR_W;      op.in.block_h = FR_VIS_H;
        op.in.block_offset_x  = 0;         op.in.block_offset_y = FR_VIS_Y0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? FR_OX : 0;
        op.out.block_offset_y = direct ? FR_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = FR_ROT_PPA;
#if FR_PANNELLO_GIRATO
        // ⚠️ Con la rotazione di 90/270 gli assi si SCAMBIANO: la scala X va
        // riferita a GH e la Y a GW ([[ppa_srm_ordine_operazioni]]).
        op.scale_x            = (float)GH / (float)FR_W;      // 588/224 = 2,625
        op.scale_y            = (float)GW / (float)FR_VIS_H;  // 784/256 = 3,0625
#else
        op.scale_x            = (float)GW / (float)FR_W;
        op.scale_y            = (float)GH / (float)FR_VIS_H;
#endif
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) { ppa_direct = direct; return; }
        ppa_ok = false;
    }
#endif
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)FR_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)FR_VIS_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(FR_VIS_Y0 + (((uint32_t)y * ystep) >> 16)) * FR_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void fr_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(FR_OX, FR_OY, FR_OX + GW, FR_OY + GH, gamebuf);
}

// ============================================================ esecuzione CPU
// Trascritto alla lettera. Le due CPU avanzano INTRECCIATE — quattro passi
// della principale e due della sonora per giro — e non a blocchi: il commento
// del sorgente dice perche' («la velocita' della CPU sonora e' cruciale,
// determina il ritmo di riproduzione»). L'unico interrupt della principale e'
// l'NMI di fine quadro, e solo se il gioco l'ha abilitato scrivendo a $B808.
static void fr_run_frame(void)
{
    for (int i = 0; i < FR_INST_PER_FRAME; i++) {
        current_cpu = 0;
        StepZ80(&cpu[0]); StepZ80(&cpu[0]); StepZ80(&cpu[0]); StepZ80(&cpu[0]);
        current_cpu = 1;
        StepZ80(&cpu[1]); snd_icnt++;
        StepZ80(&cpu[1]); snd_icnt++;

        // ⭐ L'interrupt della CPU sonora si TIENE finche' lei non abilita gli
        // interrupt: non si consegna «se puoi». E' esattamente la regola di
        // [[feedback_irq_di_livello_non_si_scarta]], e qui il sorgente la
        // rispettava gia'.
        if ((snd_irq_state & 2) && (cpu[1].IFF & IFF_1)) {
            IntZ80(&cpu[1], INT_RST38);
            snd_irq_state &= (uint8_t)~2;
        }
    }

    if (irq_enable) {
        current_cpu = 0;
        IntZ80(&cpu[0], INT_NMI);
    }
    current_cpu = 0;
}

// ============================================================ task
// ⭐ IL CONTO DELLA RAM INTERNA, scritto PRIMA di flashare
// ([[feedback_audio_muto_e_ram_interna]]): l'heap interno vero e' ~305 KB.
//     stack di questo task            16.384
//     stack del task audio             4.096   (prenotato per PRIMO fra i due)
//     memory[] (RAM emulata)           5.120
//     ay_buf + aud_out                   512
//     fb (224x288x2)                 129.024   <- l'unico con ripiego in PSRAM
//     ------------------------------------------
//                                    155.136 byte su ~305.000
// ⚠️ I 129 KB del framebuffer sono appena SOPRA i ~120 KB oltre i quali su
// questa scheda il quadro comincia a pagarsi due volte (il caso POPEYE in
// [[feedback_ottimizzare_contando_accessi]]). Qui ci stanno ancora in RAM
// interna e il ripiego in PSRAM c'e' comunque; se un domani il margine
// sparisse, la mossa gia' nota e' rendere a BANDE.
static void fr_task(void *arg)
{
    (void)arg;
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)FR_W * FR_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();

    memory = (uint8_t *)heap_caps_calloc(1, FR_MEM_SIZE, MALLOC_CAP_INTERNAL);
    if (!memory) esp_restart();

    irq_enable = 0; snd_irq_state = 0; snd_command = 0; snd_ay_port = 0;
    snd_icnt = 0; game_started = 0; active_sprites = 0; current_cpu = 0;

#if FR_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    z80_bus_set(&FR_BUS);
    current_cpu = 0; ResetZ80(&cpu[0]); cpu[0].IAutoReset = 1; cpu[0].TrapBadOps = 0;
    current_cpu = 1; ResetZ80(&cpu[1]); cpu[1].IAutoReset = 1; cpu[1].TrapBadOps = 0;
    current_cpu = 0;

    bt_input_begin();

    // ⛔⛔⛔ L'AUDIO PRIMA DEL FRAMEBUFFER ([[feedback_audio_muto_e_ram_interna]])
    fr_audio_init();
    if (audio_ok) {
        // ⚠️ La create si CONTROLLA ([[feedback_stack_task_prenotato_per_primo]]).
        if (xTaskCreatePinnedToCore(fr_audio_task, "fr_audio", 4096,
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

        fr_run_frame();
        fr_render();
        fr_scale();
        fr_flush();
        if (ppa_direct) fr_vol_bar_pannello();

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

void frogger_start(void)
{
    xTaskCreatePinnedToCore(fr_task, "frogger", 16384, nullptr, 5, nullptr, 1);
}

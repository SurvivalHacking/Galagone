// ============================================================================
// motorace.cpp — MOTORACE USA (Irem, 1983) su CABINATONE. Video + input + audio.
//
// ⭐⭐ NON E' UN PORTING NUOVO: e' la **trascrizione** di due porting che girano
// gia' su hardware, presi ognuno per la parte in cui e' quello giusto
// ([[feedback_porta_non_riprogettare]]):
//   - EMULAZIONE (bus Z80, CPU sonora M6803, le due AY-3-8910, il passo del
//     quadro) da `SPINNERINO PLUS WIFI\BACKUP SPINNERINO PLUS\SPINNERINO\
//     machines\motorace\` — la copia VIVA, dove il gioco e' attivo in config.h.
//   - VIDEO dai blitter **NATIVI in verticale** di
//     `GALAGONE PAOLO ULTIMO\GALAGONE_4.3_P4_NEW_multi\motorace.cpp` (P4 + DSI,
//     la stessa famiglia di questa console). Li' `frame_buffer` E' gia' il
//     quadro portrait 224x288 con la ROT270 applicata dentro al blitter;
//     SPINNERINO invece ha il pannello orizzontale e il suo renderer e'
//     TRASPOSTO a mano su 256x224. Qui l'area di gioco e' verticale, quindi si
//     prende quello che NON traspone: una rotazione in meno, non una in piu' —
//     identico a Galaga, 1942, Time Pilot e Xevious su questa console.
//   - DATI: gli stessi header PROGMEM dei due progetti, che sono **identici fra
//     loro** (verificato: ROM, ROM sonora, tile, sprite e colormap hanno lo
//     stesso contenuto). Rigenerabili da `ROMS/motorace.zip` con
//     `romconv_motorace.py`.
//
// ⛔ Le differenze rispetto ai sorgenti sono SOLO quelle che l'hardware di
//    destinazione impone, e sono QUATTRO, tutte dichiarate:
//    1) niente `render_row` a strisce: qui si disegna dritti in `fb`, e le
//       righe 3..32 (le uniche visibili) coprono ogni pixel — il fondo e'
//       OPACO, quindi il quadro non si azzera mai dopo il primo;
//    2) ⛔⛔ COLORI BYTE-SWAPPED: `motorace_char_cmap` / `motorace_spr_cmap`
//       sono nel formato del display **SPI** — lo dice l'intestazione stessa
//       dell'header, «RGB565 byte-swapped for ESP32 SPI». Il pannello DSI li
//       vuole nativi: si passa da `COL()`. Stessa trappola gia' pagata su 1942
//       (il mare a retino verde/rosso), Time Pilot e Galaga;
//    3) **AUDIO**: al posto del render AY semplificato di SPINNERINO (che sui
//       registri fa una stima e per giunta deve **zittire il canale di rumore**
//       perche' copriva la musica) si usa l'**AY-3-8910 vero**, lo stesso di
//       Time Pilot e Mazinger, col clock della scheda M52: 3,579545 MHz / 4 =
//       894.886 Hz. Il canale di rumore NON si zittisce: con il chip vero e'
//       forte quanto sull'originale;
//    4) INPUT: `bt_get_buttons()` al posto di `input->buttons_get()`, e niente
//       `game_started` (era il ritorno al menu di SPINNERINO).
//       [[feedback_tasto_esiste_ma_non_arriva]]: video, audio e input sono
//       ambiente e si riverificano, non si copiano.
//
// L'hardware (MAME `src/mame/irem/travrusa.cpp` + `irem_audio.cpp`):
//   maincpu  Z80   @ 3,072 MHz  ROM 32 KB — i primi 8 KB CIFRATI (linee di
//            indirizzo e di dato rimescolate: le decifra il convertitore)
//   sound    M6803 @   894 kHz  ROM 4 KB a 0xF000 + **2x AY-3-8910**
//   NMI del MSM5205 a ~4 kHz (ogni 224 cicli del M6803): e' lui a scandire il
//            tempo della musica. ⚠️ I due MSM5205 (ADPCM) **non sono emulati**,
//            come nel porting di partenza: il loro NMI c'e', il campione no.
//   Video 224x288 **VERTICALE** (ROT270): tilemap 64x32 di tile 8x8 a 3 piani
//            con scorrimento orizzontale (le prime 24 righe di gioco scorrono,
//            il cruscotto e' fisso) + sprite 16x16.
//
// ⭐ ROM in FLASH (PROGMEM), come Galaga e Space Invaders: **niente sulla SD**,
//   nemmeno il logo del menu.
// ============================================================================
// ⚡⚡ L'IDE compila a -Os e qui dentro passano il bus di due CPU e un ciclo per
// pixel sul fondo (224x240 pixel a quadro): il pragma vale
// ([[m68k_ottimizzazioni_cabinatone]] punto 2, e [[feedback_ottimizzare_contando_accessi]]
// caso 4 — su batsugun mancava e valeva una decina di fps).
#pragma GCC optimize("O2")

#include <Arduino.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_cache.h"
#if __has_include("driver/ppa.h")
  #include "driver/ppa.h"
  #define MR_HAS_PPA 1
#else
  #define MR_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "audio_pce.h"
#include "motorace.h"

extern "C" {
#include "cpus/z80/Z80.h"
#include "cpus/m6803/m6803.h"
}
#include "z80_bus.h"

#include "machines/motorace/motorace_rom.h"        // motorace_rom[32768] (decifrata)
#include "machines/motorace/motorace_snd_rom.h"    // motorace_snd_rom[16384] (0xC000..0xFFFF)
#include "machines/motorace/motorace_dipswitches.h"
#include "machines/motorace/motorace_tilemap.h"    // [1024][8] long
#include "machines/motorace/motorace_spritemap.h"  // [4][256][32] long
#include "machines/motorace/motorace_cmap.h"       // char_cmap[16][8], spr_cmap[16][8]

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
// ⛔⛔⛔ QUI NON VALE LA MISURA DEGLI ALTRI VERTICALI (224x288). Copiarla e'
// stato il primo errore, e il referto dell'utente e' stato netto: «ha i lati
// come fosse stretchato e delle scritte dell'HUD escono fuori dal display».
// Aveva ragione su tutte e due le cose, ed erano due difetti DIVERSI.
//
// Cosa dice la FONTE (MAME `src/mame/irem/travrusa.cpp`):
//     screen.set_raw(18.432_MHz_XTAL/3, 384, 8, 248, 282, 0, 256);
//     GAME( 1983, motorace, ... ROT270 ... )
// cioe' area visibile del quadro grezzo **X 8..247 (240) · Y 0..255 (256)**,
// e con la ROT270 il giocatore vede **256 di larghezza x 240 di altezza**.
// ⭐ Confermato da fuori: lo screenshot MAME di riferimento di `motorace` e'
// esattamente **256x240** ([[feedback_verify_against_source_not_copy]]).
//
// I due difetti della prima stesura, che veniva dal renderer di GALAGONE:
//   1. ⛔ **LARGHEZZA 224 invece di 256**: si mostravano solo le righe di
//      tilemap Y 16..239, cioe' **16 tagliate per lato**. A destra ci finiva
//      la colonna dei NOMI DELLE CITTA' (N.Y., CHI., ST.L., HOU., L.V., L.A.)
//      accanto alla barra del carburante — l'HUD «fuori dal display» del referto.
//   2. ⛔ **8 px di sfasamento sull'altro asse**: si mostrava X 0..239 invece
//      di 8..247, cioe' otto colonne che la scheda non manda e otto in meno di
//      quelle che manda.
#define MR_W 256                 // larghezza del quadro come lo vede il giocatore
#define MR_H 240                 // altezza    (righe di tile: 30 da 8)
#define MR_ROWS (MR_H / 8)

// ⛔⛔ E il PIXEL NON E' QUADRO. Il tubo e' 4:3 e viene montato girato, quindi
// il giocatore vede un fotogramma **3:4**; dentro ci stanno 256 campioni in
// larghezza e 240 in altezza, cioe' pixel piu' ALTI che larghi di 1,42 volte.
// Scalando 2,625 su tutti e due gli assi — come fanno 1942, Time Pilot, Xevious
// e Galaga, che invece hanno il quadro gia' quasi 3:4 — l'immagine esce
// schiacciata: e' lo «stretchato» del referto.
// ⭐ Il precedente giusto e' BATSUGUN, che sul cabinato riempie 600x800 «4:3
// esatto»: si sceglie la coppia di fattori che da' 3:4, non la stessa scala due
// volte. GYRUSS ha gia' due fattori diversi (42/16 e 49/16), quindi il PPA li
// regge: l'unico vincolo e' che siano multipli di **1/16**.
//   altezza  del pannello 592 = 256 x 37/16  -> larghezza vista dal giocatore
//   larghezza del pannello 795 = 240 x 53/16 -> altezza    vista dal giocatore
//   592/795 = 0,7447 contro 0,7500 -> 0,7% di scarto, il migliore che i passi
//   da 1/16 consentano stando dentro i 600 px del lato corto del pannello.
#define MR_PANNELLO_GIRATO 1
#if MR_PANNELLO_GIRATO
  #define MR_ROT_PPA PPA_SRM_ROTATION_ANGLE_270
  #define GW    795                     // 240 x 53/16 (asse Y del gioco)
  #define GH    592                     // 256 x 37/16 (asse X del gioco)
#else
  // monitor dritto: il quadro resta coricato, si scala per riempire l'altezza
  #define MR_ROT_PPA PPA_SRM_ROTATION_ANGLE_0
  #define GW    640
  #define GH    600
#endif
#define MR_OX ((LCD_H_RES - GW) / 2)
#define MR_OY ((LCD_V_RES - GH) / 2)

#define FRAME_US 16667                  // 60 Hz

// ------------------------------------------------------------------- memoria
// Stessa disposizione del porting SPINNERINO, un blocco solo.
#define MR_MEM_VRAM     0x0000          // 0x8000-0x8FFF (4096)
#define MR_MEM_SPRITES  0x1000          // 0xC800-0xC9FF ( 512)
#define MR_MEM_WORKRAM  0x1200          // 0xE000-0xEFFF (4096)
#define MR_MEM_SIZE     0x2200

// ⚠️ 1250 giri x 4 passi = 5000 istruzioni Z80 per quadro, con l'IRQ di vblank
// sull'ultimo giro. E' `INST_PER_FRAME` di SPINNERINO (300000/60/4): un numero
// gia' pagato dal collaudo di quel progetto, non si tocca.
#define MR_INST_PER_FRAME 1250
// Cicli del M6803 in un quadro: 894 kHz / 60. E il periodo dell'NMI che arriva
// dal MSM5205, in cicli del M6803 (~4 kHz).
#define MR_SND_CYCLES_FRAME 14900
#define MR_NMI_PERIOD       224

static uint8_t  *memory = nullptr;
static uint16_t *fb = nullptr, *gamebuf = nullptr;
static size_t    fb_sz = 0, gb_sz = 0;
static void     *panel_fb = nullptr;
#if MR_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
static bool ppa_ok = false;
#endif
static bool ppa_direct = false;

// ---------------------------------------------------------- stato della scheda
static Z80         cpu;
static m6803_state snd_cpu;
static uint8_t     scroll_x_low = 0, scroll_x_high = 0;
static uint8_t     flipscreen = 0;
static volatile uint8_t sound_cmd = 0;
static uint8_t     snd_port1 = 0, snd_port2 = 0;
static uint8_t     ay_addr[2] = { 0, 0 };
static uint8_t     ay_regs[2][16];

struct Sprite { uint16_t code; uint8_t color, flags; short x, y; };
static Sprite sprite[128];
static int    active_sprites = 0;

// ============================================================ bus Z80 + M6803
// Trascritto alla lettera da rdZ80/wrZ80/opZ80 e dai quattro gestori del M6803
// del sorgente SPINNERINO. L'unica differenza e' l'input.
static void ay_write_reg(int chip, uint8_t reg, uint8_t val);

static uint8_t mr_op(uint16_t a)
{
    if (a < 0x8000) return motorace_rom[a];
    return 0xFF;
}

static uint8_t mr_rd(uint16_t a)
{
    if (a < 0x8000) return motorace_rom[a];

    if (a >= 0x8000 && a <= 0x8FFF) return memory[MR_MEM_VRAM + (a - 0x8000)];
    if (a >= 0xC800 && a <= 0xC9FF) return memory[MR_MEM_SPRITES + (a - 0xC800)];

    if (a == 0xD000) {                            // SYSTEM: gettone, start
        const uint8_t k = bt_get_buttons();
        uint8_t r = 0xFF;
        if (k & B_START) r &= ~0x01;
        if (k & B_COIN)  r &= ~0x08;
        return r;
    }
    if (a == 0xD001) {                            // giocatore 1
        const uint8_t k = bt_get_buttons();
        uint8_t r = 0xFF;
        if (k & B_RIGHT) r &= ~0x01;              // sterzo
        if (k & B_LEFT)  r &= ~0x02;
        if (k & B_FIRE)  r &= ~0x20;              // acceleratore
        if (k & B_DOWN)  r &= ~0x80;              // freno
        return r;
    }
    if (a == 0xD002) return 0xFF;                 // giocatore 2
    if (a == 0xD003) return MOTORACE_DSW1;
    if (a == 0xD004) return MOTORACE_DSW2;

    if (a >= 0xE000 && a <= 0xEFFF) return memory[MR_MEM_WORKRAM + (a - 0xE000)];
    return 0xFF;
}

static void mr_wr(uint16_t a, uint8_t v)
{
    if (a >= 0x8000 && a <= 0x8FFF) { memory[MR_MEM_VRAM + (a - 0x8000)] = v; return; }
    if (a == 0x9000) { scroll_x_low  = v; return; }
    if (a == 0xA000) { scroll_x_high = v; return; }
    if (a >= 0xC800 && a <= 0xC9FF) { memory[MR_MEM_SPRITES + (a - 0xC800)] = v; return; }

    if (a == 0xD000) {                            // comando al sonoro
        sound_cmd = v;
        if ((v & 0x80) == 0) m6803_irq(&snd_cpu); // IRQ solo col bit 7 basso
        return;
    }
    if (a == 0xD001) {
        flipscreen = v & 1;                       // ⚠️ letto ma non applicato,
        return;                                   //    come nei due sorgenti
    }
    if (a >= 0xE000 && a <= 0xEFFF) { memory[MR_MEM_WORKRAM + (a - 0xE000)] = v; return; }
}

static uint8_t mr_in(uint16_t p)             { (void)p; return 0x00; }
static void    mr_out(uint16_t p, uint8_t v) { (void)p; (void)v; }

static const Z80Bus MR_BUS = { mr_rd, mr_wr, mr_in, mr_out, mr_op };

// ---- CPU sonora M6803 (scheda Irem M52) -----------------------------------
// Il core arriva al gioco per puntatori a funzione, assegnati in mr_reset().
static uint8_t mr_snd_read(uint16_t addr)
{
    if (addr == 0x0800) return sound_cmd;
    if (addr >= 0xC000) return motorace_snd_rom[addr - 0xC000];
    return 0xFF;
}

static void mr_snd_write(uint16_t addr, uint8_t val)
{
    (void)val;
    if (addr == 0x0800) {
        // Il gioco «consuma» il comando: con il bit 7 alto l'IRQ si ritira.
        if ((sound_cmd & 0x80) != 0) snd_cpu.irq_pending = 0;
        return;
    }
    // 0x0801/0x0802 = ADPCM (MSM5205): non emulato, come nel porting di partenza.
}

static uint8_t mr_snd_port_read(uint8_t port)
{
    if (port == 1) {
        if (snd_port2 & 0x08) {
            const uint8_t reg = ay_addr[0] & 0x0F;
            if (reg == 14) return sound_cmd;      // porta A dell'AY#1 = latch
            return ay_regs[0][reg];
        }
        if (snd_port2 & 0x10) return ay_regs[1][ay_addr[1] & 0x0F];
        return 0xFF;
    }
    if (port == 2) return 0x00;
    return 0xFF;
}

static void mr_snd_port_write(uint8_t port, uint8_t val)
{
    if (port == 1) { snd_port1 = val; return; }
    if (port == 2) {
        // fronte di DISCESA del bit 0 (WR) = scrittura vera sull'AY selezionato
        if ((snd_port2 & 0x01) && !(val & 0x01)) {
            if (snd_port2 & 0x04) {               // bit 2 = indirizzo/dato
                if (snd_port2 & 0x08) ay_addr[0] = snd_port1 & 0x0F;
                if (snd_port2 & 0x10) ay_addr[1] = snd_port1 & 0x0F;
            } else {
                if (snd_port2 & 0x08) {
                    const uint8_t reg = ay_addr[0] & 0x0F;
                    ay_regs[0][reg] = snd_port1;
                    if (reg < 14) ay_write_reg(0, reg, snd_port1);
                }
                if (snd_port2 & 0x10) {
                    const uint8_t reg = ay_addr[1] & 0x0F;
                    ay_regs[1][reg] = snd_port1;
                    if (reg < 14) ay_write_reg(1, reg, snd_port1);
                }
            }
            // ⭐ Il segnale di temporizzazione che il driver sonoro aspetta in
            // RAM[$BD]: senza, il ciclo di attesa a 0xFCD7 non si sblocca mai.
            // Preso alla lettera dal porting che suona.
            m6803_internal_ram[0x3D] = 1;
        }
        snd_port2 = val;
        return;
    }
}

// ============================================================ disegno
// ⛔⛔ Come su 1942, Time Pilot e Galaga: le tabelle di colore vengono dal
// display **SPI** e sono BYTE-SWAPPED. Il pannello DSI le vuole native.
#define COL(c) ((uint16_t)__builtin_bswap16((uint16_t)(c)))

// ---- fondo scorrevole -----------------------------------------------------
// Modello di MAME: tilemap 64x32 (TILEMAP_SCAN_ROWS), `set_scroll_rows(4)` da
// fasce da 64 righe: le tre con y < 192 scorrono in orizzontale, la quarta (il
// cruscotto) e' fissa.
// La ROT270 e' gia' dentro a questo ciclo:
//   riga    portrait py -> X grezza = 247 - py   (py 0..239 -> X 247..8)
//   colonna portrait px -> Y grezza = px         (px 0..255 -> Y 0..255)
// ⭐ I due estremi vengono dall'area visibile del driver, non da una stima:
// `set_raw(..., 8, 248, ..., 0, 256)` = X 8..247, Y 0..255.
static void mr_blit_scroll_row(short row)
{
    const int scroll = scroll_x_low + (scroll_x_high << 8);

    for (int line = 0; line < 8; line++) {
        const int py = row * 8 + line;
        const int lx = 247 - py;
        uint16_t *ptr = fb + (size_t)py * MR_W;

        for (int px = 0; px < MR_W; px++) {
            const int ly = px;                            // landscape Y
            const int lxs = (ly < 192) ? (lx + scroll) : lx;

            const int tile_row = (ly >> 3) & 31;
            const int tile_col = (lxs >> 3) & 63;
            const int tile_index = tile_row * 64 + tile_col;

            const uint8_t code_lo = memory[MR_MEM_VRAM + 2 * tile_index];
            const uint8_t attr    = memory[MR_MEM_VRAM + 2 * tile_index + 1];

            const int tile_code = code_lo + ((attr & 0xC0) << 2);
            const int palette   = attr & 0x0F;
            // ⚠️ MAME TILE_FLIPXY scambia i bit: attr bit4 -> flipY, bit5 -> flipX
            const int flip_x = (attr >> 5) & 1;
            const int flip_y = (attr >> 4) & 1;

            int rom_row   = ly & 7;
            int pixel_col = lxs & 7;
            if (flip_y) rom_row = 7 - rom_row;
            if (flip_x) pixel_col = 7 - pixel_col;

            const unsigned long d = motorace_tilemap[tile_code][rom_row];
            const uint8_t pixel = (uint8_t)((d >> (pixel_col * 4)) & 7);
            ptr[px] = COL(motorace_char_cmap[palette][pixel]);
        }
    }
}

// ---- sprite ---------------------------------------------------------------
// I dati sono in orientamento landscape (il convertitore non li pre-ruota):
//   riga della ROM r    -> colonna portrait  (spr.x + r)
//   colonna della ROM c -> riga portrait     (spr.y + 15 - c)
static void mr_blit_sprite(uint8_t s)
{
    const int orientation = sprite[s].flags & 3;
    const unsigned long *spr_data = motorace_spritemap[orientation][sprite[s].code];
    const unsigned short *colors  = motorace_spr_cmap[sprite[s].color];

    const int spr_x = sprite[s].x;          // colonna portrait di partenza
    const int spr_y = sprite[s].y;          // riga    portrait di partenza

    int y0 = spr_y, y1 = spr_y + 15;
    if (y0 < 0)      y0 = 0;
    if (y1 >= MR_H)  y1 = MR_H - 1;
    if (y0 > y1) return;

    for (int r = 0; r < 16; r++) {
        const int sx = spr_x + r;
        if (sx < 0 || sx >= MR_W) continue;

        const unsigned long row_lo = spr_data[r * 2];
        const unsigned long row_hi = spr_data[r * 2 + 1];

        for (int sy = y0; sy <= y1; sy++) {
            const int c = spr_y + 15 - sy;               // colonna landscape
            if ((unsigned)c > 15) continue;
            const uint8_t px = (c < 8) ? (uint8_t)((row_lo >> (c * 4)) & 7)
                                       : (uint8_t)((row_hi >> ((c - 8) * 4)) & 7);
            if (px) fb[(size_t)sy * MR_W + sx] = COL(colors[px]);
        }
    }
}

// ---- estrazione degli sprite dalla RAM ------------------------------------
// 128 sprite da 4 byte: [Y, attributi, codice, X], letti dal fondo.
static void mr_extract_sprites(void)
{
    active_sprites = 0;
    for (int offs = 0x1FF; offs >= 0; offs -= 4) {
        const uint8_t *base = &memory[MR_MEM_SPRITES + offs - 3];

        const uint8_t sy_raw = base[0];
        const uint8_t attr   = base[1];
        const uint8_t code   = base[2];
        const uint8_t sx_raw = base[3];

        if (sy_raw == 0 && sx_raw == 0) continue;

        const bool flipx = (attr & 0x40) != 0;
        const bool flipy = (attr & 0x80) != 0;

        const int sx = ((sx_raw + 8) & 0xFF) - 8;        // landscape X
        const int sy = 240 - sy_raw;                     // landscape Y
        // MAME `spritevisiblearea(1*8, 31*8-1, 0*8, 24*8-1)`: gli sprite sono
        // ritagliati a Y <= 191, cioe' non entrano nel cruscotto.
        if (sy > 191) continue;

        Sprite spr;
        spr.code  = code;
        spr.color = attr & 0x0F;
        spr.flags = (uint8_t)((flipy ? 1 : 0) | (flipx ? 2 : 0));
        // ⚠️ Stessa mappatura del fondo, e cambia con essa: colonna = Y grezza,
        // riga = 247 - X grezza. Il -15 e' l'angolo da cui parte il disegno.
        spr.x = (short)(sy);                             // colonna portrait
        spr.y = (short)(232 - sx);                       // riga    portrait  (247-15)

        if ((spr.y > -16) && (spr.y < MR_H) && (spr.x > -16) && (spr.x < MR_W)) {
            sprite[active_sprites++] = spr;
            if (active_sprites >= 124) break;
        }
    }
}

// ⛔⛔ La barra del volume va nella BANDA NERA del pannello, non dentro il
// gioco: su uno schermo ruotato «in alto sul display» non e' «in alto in fb».
// Stessa funzione e stesse misure assolute di Time Pilot, Xevious e 1942.
static void mr_vol_bar_pannello(void)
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

static void mr_render(void)
{
    mr_extract_sprites();
    // ⭐ Niente memset per quadro: il fondo e' OPACO e riempie OGNI pixel del
    // framebuffer (adesso `fb` e' esattamente l'area visibile, senza bordi).
    for (short row = 0; row < MR_ROWS; row++) mr_blit_scroll_row(row);
    for (uint8_t s = 0; s < active_sprites; s++) mr_blit_sprite(s);
}

// ============================================================ audio: 2x AY-3-8910
// ⭐ AY vero (quello scritto per Mazinger Z e gia' usato da Time Pilot),
// alimentato dalle stesse scritture del gioco e col clock della scheda Irem
// M52: 3,579545 MHz / 4 = 894.886 Hz.
// ⚠️ E' un clock META' di quello di Time Pilot (1,789 MHz): e' esattamente il
// tipo di costante che, copiata insieme al codice, farebbe suonare tutto
// un'ottava sopra ([[feedback_costante_del_primo_caso]]).
#define AUD_RATE    PCE_SAMPLERATE
#define AY_CLOCK    894886
#define AUD_CHUNK   64
#define AY_GAIN_NUM 1
#define AY_GAIN_DEN 3

struct AY {
    uint8_t  reg[16];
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
    A.lfsr = 1; A.noise_bit = 0;
    A.phase[0] = A.phase[1] = A.phase[2] = 0.0f;
    A.noise_ph = A.env_ph = 0.0f;
    A.env_pos = 15; A.env_dir = -1; A.env_stop = false;
    A.clock = (float)AY_CLOCK;
}

static void ay_write_reg(int chip, uint8_t reg, uint8_t val)
{
    if (chip < 0 || chip > 1 || reg > 15) return;
    AY &A = ay[chip];
    A.reg[reg] = val;
    if (reg == 13) {
        A.env_ph = 0; A.env_stop = false;
        A.env_dir = (val & 0x04) ? +1 : -1;
        A.env_pos = (val & 0x04) ? 0 : 15;
    }
}

static void ay_render_add(AY &A, int32_t *dst, int n)
{
    // ⛔⛔ IL PASSO DEL TONO E' /16, NON /8 — e questa e' l'unica riga che si
    // discosta dall'AY copiato da Time Pilot e Mazinger.
    // Perche': `A.phase[c]` compie un giro intero ogni `p` conteggi e il
    // confronto `< p/2` ne ricava UNA onda quadra completa per giro. Con
    // `clock/8` il giro dura `8p` cicli, quindi l'onda esce a clock/(8p) —
    // il DOPPIO di quella vera. Il datasheet dell'AY-3-8910 (e ay8910.cpp di
    // MAME) danno **f = clock / (16 * TP)**: il prescaler e' /8 e l'uscita
    // COMMUTA a ogni scadenza, cioe' un'onda completa ogni DUE scadenze.
    // ⭐ Non e' una deduzione: l'harness misura i passaggi per il valor medio
    // su un secondo di segnale e prima di questa riga dava +99,9% su tutti e
    // quattro i periodi di prova ([[feedback_adattare_il_ritmo_non_le_costanti]]:
    // si prova con un tono di frequenza NOTA, non si dichiara).
    // ⚠️ Lo stesso scarto c'e' in `timeplt.cpp` e `mazinger.cpp`, da cui questo
    // blocco viene: la' NON e' stato toccato (girano e sono stati accettati
    // cosi'), ma va detto — e' scritto in memoria.
    // Il rumore resta com'era: `clock/16 / NP` e' gia' la frequenza del datasheet.
    const float step  = A.clock / 16.0f / (float)AUD_RATE;
    const float nstep = A.clock / 16.0f / (float)AUD_RATE;
    // ⛔⛔ L'INVILUPPO AVANZA DI UN PASSO OGNI 16·EP CICLI, non 256·EP: 256·EP e'
    // la durata dell'intero ciclo di 16 passi (datasheet: fE = clock/(256·EP);
    // ay8910.cpp: periodo = EP x m_step(2) sul contatore a clock/8). Stessa cura
    // di mpatrol.cpp (stessa scheda Irem M52). La BATTERIA della musica di
    // partenza (comando 0x9C) e' rumore + inviluppo forma 0x09 con EP 0x0400
    // sul canale C dell'AY 45M, ripartito ogni 5 quadri: con /256 un passo
    // durava 293 ms, il colpo non scendeva mai e restava un fruscio continuo.
    // MISURATO con la spia del banco, non dedotto.
    const float estep = A.clock / 16.0f / (float)AUD_RATE;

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
                    // ⛔⛔ HOLD: senza «alternate» si resta sul valore d'ARRIVO della
                    // rampa (salita -> 15, discesa -> 0), con «alternate» su quello
                    // opposto. Prima era INVERTITO: la forma 0x09 (discesa + hold)
                    // della batteria finiva a 15 e restava li'.
                    else if (sh & 0x01) { A.env_pos = (sh & 0x02) ? ((A.env_dir > 0) ? 0 : 15)
                                                                  : ((A.env_dir > 0) ? 15 : 0);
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
            const bool env = (A.reg[8 + c] & 0x10) != 0;
            const int lvl = env ? A.env_pos : (A.reg[8 + c] & 0x0f);
            if (!lvl) continue;
            // ⭐ Il DAC dell'AY e' LOGARITMICO (~3 dB a gradino): la curva vera si
            // applica ai soli livelli d'INVILUPPO, come in mpatrol.cpp. In MotoRace
            // l'inviluppo lo usano solo la batteria e alcuni effetti (spia del
            // banco): le note della musica, a volume fisso, restano come erano.
            // Stesso massimo (15 -> 8190 = 15 x 546).
            static const uint16_t AY_LOG[16] = {
                0, 82, 118, 172, 251, 373, 528, 879,
                1037, 1679, 2393, 3054, 4034, 5203, 6598, 8190 };
            if ((t_on ? tone : 1) & (n_on ? A.noise_bit : 1)) out += env ? AY_LOG[lvl] : lvl * 546;
        }
        dst[i] += out;
    }
}

static void mr_audio_init(void)
{
    ay_buf  = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_INTERNAL);
    aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!ay_buf || !aud_out) return;
    ay_reset_chip(ay[0]); ay_reset_chip(ay[1]);
    audio_pce_begin();
    audio_ok = true;
}

// un blocco: e' il pezzo che l'harness chiama direttamente per il WAV
static void mr_audio_block(void)
{
    memset(ay_buf, 0, AUD_CHUNK * sizeof(int32_t));
    ay_render_add(ay[0], ay_buf, AUD_CHUNK);
    ay_render_add(ay[1], ay_buf, AUD_CHUNK);
    for (int i = 0; i < AUD_CHUNK; i++) {
        int v = ay_buf[i] * AY_GAIN_NUM / AY_GAIN_DEN;
        if (v >  32767) v =  32767;
        if (v < -32768) v = -32768;
        aud_out[i * 2] = aud_out[i * 2 + 1] = (int16_t)v;    // gli AY sono MONO
    }
    audio_pce_write(aud_out, AUD_CHUNK);
}

static void mr_audio_task(void *arg) { (void)arg; for (;;) mr_audio_block(); }

// ============================================================ scala + blit
static void mr_scale(void)
{
#if MR_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};
        op.in.buffer          = fb;
        op.in.pic_w           = MR_W; op.in.pic_h   = MR_H;
        op.in.block_w         = MR_W; op.in.block_h = MR_H;
        op.in.block_offset_x  = 0;    op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? MR_OX : 0;
        op.out.block_offset_y = direct ? MR_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = MR_ROT_PPA;
#if MR_PANNELLO_GIRATO
        // ⚠️ Con 90/270 gli assi si SCAMBIANO: la X del gioco diventa l'ALTEZZA
        // dell'uscita e la Y la LARGHEZZA ([[ppa_srm_ordine_operazioni]]).
        // ⛔ E i due fattori NON sono uguali, a differenza di tutti gli altri
        // verticali: 37/16 e 53/16 sono cio' che rimette il quadro a 3:4 (vedi
        // il blocco «geometria» in cima). Devono restare multipli di 1/16, o il
        // PPA li arrotonda per conto suo.
        op.scale_x            = (float)GH / (float)MR_W;   // 592/256 = 37/16 = 2,3125
        op.scale_y            = (float)GW / (float)MR_H;   // 795/240 = 53/16 = 3,3125
#else
        op.scale_x            = (float)GW / (float)MR_W;
        op.scale_y            = (float)GH / (float)MR_H;
#endif
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) { ppa_direct = direct; return; }
        ppa_ok = false;
    }
#endif
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)MR_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)MR_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)y * ystep) >> 16) * MR_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void mr_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(MR_OX, MR_OY, MR_OX + GW, MR_OY + GH, gamebuf);
}

// ============================================================ esecuzione CPU
// Trascritto alla lettera: la Z80 principale fa il quadro, poi il M6803
// recupera il suo budget di cicli. L'NMI del MSM5205 e il timer interno del
// 6803 avanzano insieme ai cicli davvero eseguiti.
static void mr_run_frame(void)
{
    for (int i = 0; i < MR_INST_PER_FRAME; i++) {
        StepZ80(&cpu); StepZ80(&cpu);
        StepZ80(&cpu); StepZ80(&cpu);
        if (i == MR_INST_PER_FRAME - 1) IntZ80(&cpu, INT_IRQ);
    }

    static int nmi_cycle_cnt = 0;
    int snd_budget = MR_SND_CYCLES_FRAME;
    while (snd_budget > 0) {
        const int cyc = m6803_step(&snd_cpu);
        snd_budget -= cyc;
        nmi_cycle_cnt += cyc;
        if (nmi_cycle_cnt >= MR_NMI_PERIOD) {
            nmi_cycle_cnt -= MR_NMI_PERIOD;
            m6803_nmi(&snd_cpu);
        }
        const uint16_t old_tc = snd_cpu.timer_counter;
        snd_cpu.timer_counter += cyc;
        if (snd_cpu.timer_counter < old_tc) snd_cpu.tcsr |= 0x20;
        if (old_tc <= snd_cpu.timer_output_compare &&
            snd_cpu.timer_counter >= snd_cpu.timer_output_compare)
            snd_cpu.tcsr |= 0x40;
    }
}

// ============================================================ task
static void mr_task(void *arg)
{
    (void)arg;
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)MR_W * MR_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();

    memory = (uint8_t *)heap_caps_calloc(1, MR_MEM_SIZE, MALLOC_CAP_INTERNAL);
    if (!memory) esp_restart();

    memset(ay_regs, 0, sizeof(ay_regs));
    ay_addr[0] = ay_addr[1] = 0;
    scroll_x_low = scroll_x_high = 0;
    flipscreen = 0;
    sound_cmd = 0;
    snd_port1 = snd_port2 = 0;

#if MR_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    z80_bus_set(&MR_BUS);
    ResetZ80(&cpu);
    cpu.IAutoReset = 1;
    cpu.TrapBadOps = 0;

    m6803_ext_read_fn   = mr_snd_read;
    m6803_ext_write_fn  = mr_snd_write;
    m6803_port_read_fn  = mr_snd_port_read;
    m6803_port_write_fn = mr_snd_port_write;
    m6803_reset(&snd_cpu);
    snd_cpu.irq_pending = 1;                  // MAME: IRQ gia' alto al reset

    bt_input_begin();

    // ⛔⛔⛔ L'AUDIO PRIMA DEL FRAMEBUFFER ([[feedback_audio_muto_e_ram_interna]])
    mr_audio_init();
    if (audio_ok) {
        if (xTaskCreatePinnedToCore(mr_audio_task, "mr_audio", 4096,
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

        mr_run_frame();
        mr_render();
        mr_scale();
        mr_flush();
        if (ppa_direct) mr_vol_bar_pannello();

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

void motorace_start(void)
{
    xTaskCreatePinnedToCore(mr_task, "motorace", 16384, nullptr, 5, nullptr, 1);
}

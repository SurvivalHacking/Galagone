// ============================================================================
// commando.cpp — COMMANDO (Capcom, 1985) sul CABINATONE. Video + input + audio.
//
// ⭐⭐ NON E' UN PORTING NUOVO: e' la **trascrizione** di quello che gira su
// SPINNERINO PLUS (`BACKUP SPINNERINO PLUS\SPINNERINO\machines\commando\`), che
// a sua volta viene da GALAGONE PAOLO P4 ([[feedback_porta_non_riprogettare]]).
// Bus delle due CPU, raccolta degli sprite e i tre blitter sono presi VERBATIM,
// compresi i tre rappezzi che l'utente ha gia' confermato sul suo hardware:
//   - la spriteram BUFFERIZZATA al trigger DMA 0xC806 (ponte che lampeggiava),
//   - la raccolta degli sprite dall'indice 95 a 0 (moto invisibile sul ponte),
//   - `CMD_VBEND_DY 16` su sprite e sfondo insieme (cursore dei crediti).
//
// ⭐ Come per Pac-Man e Bomb Jack il video e' venuto quasi gratis: su SPINNERINO
// `prepare_frame()` disegna gia' il quadro **NATIVO 224x288** in un buffer PSRAM
// (`cmd_full`) e `render_row()` si limita a TRASPORLO nel pannello, che li' e'
// orizzontale. Qui il quadro e' verticale: `fb` **E'** quel buffer, la
// trasposizione sparisce e i blitter si prendono tali e quali.
//
// ⛔ Le differenze rispetto al sorgente sono SOLO quelle che l'ambiente impone,
//    e sono QUATTRO, tutte dichiarate:
//    1) ⛔⛔ **COLORI**: le tre cmap in flash sono RGB565 con i **byte
//       scambiati** (SPINNERINO pilota un display SPI). Il pannello DSI li vuole
//       nativi -> ogni lettura passa da `COL()`, come 1942, Time Pilot, Galaga,
//       MotoRace e Pac-Man. Gli header restano IDENTICI a quelli che girano,
//       cosi' `romconv_commando.py --verifica` continua a confrontarli.
//    2) ⛔⛔ **GEOMETRIA**: NON e' quella di Pac-Man/Bomb Jack. Vedi il blocco
//       «geometria» qui sotto — i pixel di questo gioco non sono quadri.
//    3) **AUDIO**: al posto della stima a onde quadre di SPINNERINO si usano
//       **due YM2203 VERI** (il core `fm.c` gia' in questo progetto per Black
//       Tiger, che e' la stessa coppia di chip Capcom), col clock della scheda.
//    4) INPUT: `bt_get_buttons()` al posto di `input->buttons_get()`.
//
// L'hardware (MAME `src/mame/capcom/commando.cpp`, letto alla fonte):
//   static constexpr XTAL MAIN = 12_MHz_XTAL;  PHI_B = PHI_MAIN = MAIN/2/2;
//   Z80(config, m_maincpu,  PHI_MAIN);            // 3 MHz, opcode CIFRATI
//   Z80(config, m_audiocpu, PHI_B);               // 3 MHz
//   YM2203(config, "ym1", PHI_B / 2)              // 1,5 MHz
//   YM2203(config, "ym2", PHI_B / 2)              // 1,5 MHz
//   screen.set_raw(MAIN / 2, 384, 0, 256, 262, 16, 240);
//   GAME( 1985, commando, ... ROT270 ... )
//
// ⭐ ROM in FLASH: **niente sulla SD**, nemmeno il logo del menu.
// ============================================================================
// ⚡⚡ L'IDE compila a -Os e qui dentro c'e' il bus di DUE Z80 piu' tre blitter
// per pixel ([[m68k_ottimizzazioni_cabinatone]] punto 2).
#pragma GCC optimize("O2")

#include <Arduino.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_cache.h"
#if __has_include("driver/ppa.h")
  #include "driver/ppa.h"
  #define CMD_HAS_PPA 1
#else
  #define CMD_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "audio_pce.h"
#include "commando.h"

extern "C" {
#include "cpus/z80/Z80.h"
}
#include "z80_bus.h"

// core FM di MAME (fm.c, versione vgmplay trimmata a solo YM2203). fm.h e' C
// puro e NON ha guardie __cplusplus: senza extern "C" i simboli verrebbero
// cercati decorati. Stessa nota di blktiger.cpp, da cui viene tutto l'audio.
extern "C" {
#include "fm.h"
}

#include "machines/commando/commando_dipswitches.h"
#include "machines/commando/commando_rom_cpu1.h"       // [49152] dati
#include "machines/commando/commando_rom_cpu1_op.h"    // [49152] opcode decifrati
#include "machines/commando/commando_rom_cpu2.h"       // [16384] CPU sonora
#include "machines/commando/commando_charmap.h"        // [8192]  ushort
#include "machines/commando/commando_tilemap.h"        // [32768] ulong
#include "machines/commando/commando_spritemap.h"      // [98304] ulong
#include "machines/commando/commando_cmap_chars.h"     // [64]    ushort
#include "machines/commando/commando_cmap_tiles.h"     // [128]   ushort
#include "machines/commando/commando_cmap_sprites.h"   // [64]    ushort
#include "machines/pacman/tileaddr_pac.h"              // tileaddr[36][28], condivisa

extern jd9165_lcd lcd;

#define B_LEFT  0x01
#define B_RIGHT 0x02
#define B_UP    0x04
#define B_DOWN  0x08
#define B_FIRE  0x10
#define B_START 0x20
#define B_COIN  0x40
#define B_EXTRA 0x80

// ⛔⛔ I colori degli header sono RGB565 con i BYTE SCAMBIATI (display SPI dello
// SPINNERINO). Il pannello DSI li vuole nativi -> si passa da qui.
#define COL(c) ((uint16_t)__builtin_bswap16((uint16_t)(c)))

// ---------------------------------------------------------------- geometria
// ⛔⛔ ATTENZIONE: **NON e' la geometria di Pac-Man/Galaga/Bomb Jack.** Quelli
// hanno 224x288 con la STESSA scala sui due assi; qui no, e la fonte lo dice:
//
//   screen.set_raw(MAIN / 2, 384, 0, 256, 262, 16, 240);
//        htotal 384, visibile X 0..255  -> 256 campioni
//        vtotal 262, visibile Y 16..239 -> 224 righe
//
// cioe' il quadro nativo e' **256x224 in orizzontale**, ROT270 -> 224x256 in
// verticale. Il tubo pero' e' 4:3 (3:4 una volta girato) e dentro ci stanno 224
// campioni in larghezza e 256 in altezza: **il pixel non e' quadro**, e' 1,167
// volte piu' alto che largo. Copiare la scala unica di Pac-Man darebbe
// «i lati stretchati» — l'errore gia' pagato su MotoRace
// ([[feedback_costante_del_primo_caso]]).
//
// Le due scale giuste sono 42/16 e 49/16, e non le ho inventate: sono
// **esattamente quelle di GYRUSS**, che e' 224x256 dalla stessa `set_raw`.
//   larghezza sul pannello: 224 x 2,625   = 588
//   altezza    sul pannello: 256 x 3,0625 = 784   -> 588/784 = 3/4 ESATTO
//
// ⭐ Il buffer resta pero' **224x288** come nel sorgente che gira: il gioco
// disegna solo le strisce 2..33 (righe 16..271), le altre 32 restano nere e
// fanno da bordo. Scalando tutte e 288 le righe per 49/16 vengono 882 px, di
// cui 784 di immagine e 49 di banda nera sopra e sotto. Ritagliare le bande
// sarebbe una riscrittura per zero guadagno: sono nere comunque.
#define CMD_W 224                // il quadro nativo, VERTICALE
#define CMD_H 288
#define CMD_ROWS (CMD_H / 8)     // 36 strisce da 8

#define CMD_PANNELLO_GIRATO 1
#if CMD_PANNELLO_GIRATO
  #define CMD_ROT_PPA PPA_SRM_ROTATION_ANGLE_270
  #define GW    882                     // 288 x 3,0625 (asse Y del gioco)
  #define GH    588                     // 224 x 2,625  (asse X del gioco)
#else
  #define CMD_ROT_PPA PPA_SRM_ROTATION_ANGLE_0
  #define GW    448                     // 224 x 2,0
  #define GH    576                     // 288 x 2,0
#endif
#define CMD_OX ((LCD_H_RES - GW) / 2)
#define CMD_OY ((LCD_V_RES - GH) / 2)

#define FRAME_US 16667                  // 60 Hz

// ⚠️ 1250 giri: e' `INST_PER_FRAME` del sorgente (300000/60/4). Per ogni giro
// del ciclo interno QUATTRO passi della CPU principale e TRE di quella sonora.
// Le due CPU hanno lo STESSO clock (3 MHz): il 4:3 non e' un rapporto di clock,
// compensa la diversa lunghezza media delle istruzioni dei due programmi —
// 4x416x4 = 6.656 istruzioni principali per quadro a ~7,5 cicli l'una fanno i
// 50.000 cicli veri. ⛔ Non e' una manopola di velocita': cambiarlo accelera
// gioco E musica insieme.
#define CMD_INST_PER_FRAME 1250

// Spostamento orizzontale del layer FG (caratteri) in CELLE da 8px. 0 = nessuno
// (il disallineamento dei crediti era del CURSORE, non delle lettere).
#define CMD_FG_DCOL 0

// ⭐ Offset VBEND (MAME: `set_raw(..., 16, 240)`, l'area visibile parte alla
// riga 16). Il layer FG lo incorpora gia' nella tabella `tileaddr`, sprite e
// sfondo no: per allineare il cursore dei crediti alle lettere si spostano
// sprite E sfondo INSIEME di questo offset — cosi' le palme restano sul
// terreno. ⛔ Vicolo cieco gia' esplorato sul sorgente: spostare il FG invece
// degli sprite peggiora e non serve.
#define CMD_VBEND_DY 16

// disposizione della RAM in un blocco solo, come nel sorgente
#define CMD_M_FGVRAM 0x0000     // D000-D3FF  1024  codici dei caratteri
#define CMD_M_FGCRAM 0x0400     // D400-D7FF  1024  attributi dei caratteri
#define CMD_M_BGVRAM 0x0800     // D800-DBFF  1024  codici dello sfondo
#define CMD_M_BGCRAM 0x0C00     // DC00-DFFF  1024  attributi dello sfondo
#define CMD_M_MAIN   0x1000     // E000-FFFF  8192  RAM di lavoro + spriteram
#define CMD_M_SND    0x3000     // 4000-47FF  2048  RAM della CPU sonora
#define CMD_MEM_SIZE 0x3800
// la spriteram FE00-FF7F cade dentro la RAM principale, a questo scostamento
#define CMD_M_SPRITE (CMD_M_MAIN + 0x1E00)

static uint8_t  *memory = nullptr;
static uint16_t *fb = nullptr, *gamebuf = nullptr;
static size_t    fb_sz = 0, gb_sz = 0;
static void     *panel_fb = nullptr;
#if CMD_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
static bool ppa_ok = false;
#endif
static bool ppa_direct = false;

// ---------------------------------------------------------- stato della scheda
static Z80      cpu[2];
static int      current_cpu = 0;
static uint16_t cmd_scroll_x = 0, cmd_scroll_y = 0;
static volatile uint8_t cmd_sound_latch = 0;
static uint8_t  sub_cpu_reset = 1;      // la CPU sonora nasce tenuta in reset
static uint32_t cmd_kick_frames = 0;

// ⭐ Spriteram BUFFERIZZATA, come MAME (`draw_sprites` legge
// `m_spriteram->buffer()`). Copia latchata al trigger DMA 0xC806. Il gioco
// pulisce e riscrive la spriteram viva ogni quadro: leggerla direttamente la
// beccava a meta' aggiornamento -> moto e pezzo centrale del ponte che
// sparivano e lampeggiavano. Rappezzo del sorgente, confermato dall'utente.
static uint8_t  sprite_ram_buf[0x180];  // 384 byte = 96 sprite x 4 (FE00-FF7F)

struct Sprite { uint16_t code; uint8_t color, flags; short x, y; };
static Sprite sprite[96];
static int    active_sprites = 0;
static uint16_t *rt = nullptr;          // base della striscia in disegno

// ============================================================ bus Z80
// Trascritto alla lettera da rdZ80/wrZ80/opZ80 del sorgente. Commando non usa
// porte I/O: e' tutto mappato in memoria, quindi in/out restano inerti.
static uint8_t cmd_op(uint16_t a)
{
    if (current_cpu == 0) {
        // ⭐ La CPU principale preleva gli OPCODE dalla ROM DECIFRATA e i DATI
        // da quella normale: sono due immagini della stessa ROM.
        if (a < 0xC000) return commando_rom_cpu1_op[a];
    } else {
        if (a < 0x4000) return commando_rom_cpu2[a];
    }
    return 0xFF;
}

static uint8_t cmd_rd(uint16_t a)
{
    if (current_cpu == 0) {
        if (a < 0xC000) return commando_rom_cpu1[a];

        if ((a & 0xFC00) == 0xD000) return memory[CMD_M_FGVRAM + (a - 0xD000)];
        if ((a & 0xFC00) == 0xD400) return memory[CMD_M_FGCRAM + (a - 0xD400)];
        if ((a & 0xFC00) == 0xD800) return memory[CMD_M_BGVRAM + (a - 0xD800)];
        if ((a & 0xFC00) == 0xDC00) return memory[CMD_M_BGCRAM + (a - 0xDC00)];
        if (a >= 0xE000)            return memory[CMD_M_MAIN   + (a - 0xE000)];

        // ⚠️ Per i primi ~90 quadri passa SOLO il gettone: un FIRE/START ancora
        // premuto dalla scelta nel menu disturberebbe il collaudo d'avvio.
        // C000 (SYSTEM): b0 START1, b1 START2, b6 COIN2, b7 COIN1. ATTIVO BASSO.
        if (a == 0xC000) {
            const uint8_t k  = bt_get_buttons();
            const uint8_t km = (cmd_kick_frames < 90) ? (uint8_t)(k & B_COIN) : k;
            uint8_t r = 0xFF;
            if (km & B_COIN)  r &= ~0x80;
            if (km & B_START) r &= ~0x01;
            return r;
        }
        if (a == 0xC001) {                       // P1, ATTIVO BASSO
            const uint8_t k = (cmd_kick_frames < 90) ? 0 : bt_get_buttons();
            uint8_t r = 0xFF;
            if (k & B_RIGHT) r &= ~0x01;
            if (k & B_LEFT)  r &= ~0x02;
            if (k & B_DOWN)  r &= ~0x04;
            if (k & B_UP)    r &= ~0x08;
            if (k & B_FIRE)  r &= ~0x10;         // BUTTON1 = spara
            if (k & B_EXTRA) r &= ~0x20;         // BUTTON2 = granata
            return r;
        }
        if (a == 0xC002) return 0xFF;            // P2 (cocktail): a riposo
        if (a == 0xC003) return (uint8_t)~COMMANDO_DIP_A;
        if (a == 0xC004) return (uint8_t)~COMMANDO_DIP_B;
        return 0xFF;
    }

    // ---- CPU sonora ----
    if (a < 0x4000)                 return commando_rom_cpu2[a];
    if ((a & 0xF800) == 0x4000)     return memory[CMD_M_SND + (a - 0x4000)];
    if (a == 0x6000)                return cmd_sound_latch;
    return 0xFF;
}

static void cmd_ym_write(int chip, uint8_t port, uint8_t v);   // sotto, sezione audio

static void cmd_wr(uint16_t a, uint8_t v)
{
    if (current_cpu == 0) {
        if ((a & 0xFC00) == 0xD000) { memory[CMD_M_FGVRAM + (a - 0xD000)] = v; return; }
        if ((a & 0xFC00) == 0xD400) { memory[CMD_M_FGCRAM + (a - 0xD400)] = v; return; }
        if ((a & 0xFC00) == 0xD800) { memory[CMD_M_BGVRAM + (a - 0xD800)] = v; return; }
        if ((a & 0xFC00) == 0xDC00) { memory[CMD_M_BGCRAM + (a - 0xDC00)] = v; return; }
        if (a >= 0xE000)            { memory[CMD_M_MAIN   + (a - 0xE000)] = v; return; }

        if (a == 0xC800) { cmd_sound_latch = v; return; }
        if (a == 0xC804) {
            // bit4 = reset della CPU sonora (1 = reset asserito)
            const uint8_t nuovo = (v & 0x10) ? 1 : 0;
            if (nuovo && !sub_cpu_reset) {
                const int salva = current_cpu;
                current_cpu = 1;
                ResetZ80(&cpu[1]);
                current_cpu = salva;
            }
            sub_cpu_reset = nuovo;
            return;
        }
        if (a == 0xC806) {
            // ⭐ Trigger DMA sprite: latcha la copia STABILE della spriteram.
            memcpy(sprite_ram_buf, &memory[CMD_M_SPRITE], sizeof(sprite_ram_buf));
            return;
        }
        if (a == 0xC808) { cmd_scroll_x = (cmd_scroll_x & 0xFF00) | v; return; }
        if (a == 0xC809) { cmd_scroll_x = (cmd_scroll_x & 0x00FF) | (v << 8); return; }
        if (a == 0xC80A) { cmd_scroll_y = (cmd_scroll_y & 0xFF00) | v; return; }
        if (a == 0xC80B) { cmd_scroll_y = (cmd_scroll_y & 0x00FF) | (v << 8); return; }
        return;
    }

    // ---- CPU sonora ----
    if ((a & 0xF800) == 0x4000) { memory[CMD_M_SND + (a - 0x4000)] = v; return; }
    if (a >= 0x8000 && a <= 0x8001) { cmd_ym_write(0, a & 1, v); return; }
    if (a >= 0x8002 && a <= 0x8003) { cmd_ym_write(1, a & 1, v); return; }
}

static uint8_t cmd_in(uint16_t p)          { (void)p; return 0xFF; }
static void    cmd_out(uint16_t p, uint8_t v) { (void)p; (void)v; }

static const Z80Bus CMD_BUS = { cmd_rd, cmd_wr, cmd_in, cmd_out, cmd_op };

// ============================================================ disegno
// ⭐ Tutti e tre i blitter sono presi VERBATIM dal sorgente: la rotazione sta
// nel campionamento della grafica e nei dati pre-ruotati dal convertitore, non
// nel framebuffer. `rt` e' la base della striscia in disegno, come li'.
// L'unica aggiunta e' `COL()` su ogni colore.

// ---- sfondo: tile 16x16 con scroll a 512x512 ------------------------------
static void cmd_blit_bg_row(short row)
{
    // I tile sono pre-ruotati di 90 in senso ORARIO nei dati.
    //   ruotato[y'][x'] = originale[15-x'][y']
    //   per leggere originale[py][px]: ruotato[px][15-py]
    // cioe' indice di riga nel dato = px, colonna = 15 - py.
    //
    // landscape (lx, ly) <- portrait (fb_x, fb_y), ROT270:
    //   lx = 271 - fb_y    (X landscape, invertita)
    //   ly = fb_x + 16     (la Y landscape visibile parte da 16)
    const int scx = cmd_scroll_x;
    const int scy = cmd_scroll_y;

    for (int strip_y = 0; strip_y < 8; strip_y++) {
        const int fb_y = 8 * row + strip_y;
        const int tmx  = ((271 - fb_y) + scx) & 0x1FF;
        const int tile_x = (tmx >> 4) & 0x1F;
        const int px_x   = tmx & 15;
        uint16_t *dst = rt + strip_y * CMD_W;

        int fb_x = 0;
        while (fb_x < CMD_W) {
            int tmy    = (fb_x + CMD_VBEND_DY + scy) & 0x1FF;
            int tile_y = (tmy >> 4) & 0x1F;
            const int px_y = tmy & 15;
            int vram_idx = tile_x * 32 + tile_y;          // TILEMAP_SCAN_COLS
            uint8_t chr  = memory[CMD_M_BGVRAM + vram_idx];
            uint8_t attr = memory[CMD_M_BGCRAM + vram_idx];
            int code   = chr | ((attr & 0xC0) << 2);
            int colgrp = attr & 0x0F;
            int flipx  = (attr & 0x10) != 0;
            int flipy  = (attr & 0x20) != 0;
            const unsigned short *colors = &commando_cmap_tiles[colgrp * 8];

            int eff_px_x = flipx ? (15 - px_x) : px_x;    // riga nel dato ruotato
            const unsigned long *tile_rows = &commando_tilemap[code * 32 + 2 * eff_px_x];

            int resto = 16 - px_y;
            if (fb_x + resto > CMD_W) resto = CMD_W - fb_x;

            for (int i = 0; i < resto; i++) {
                const int py = (px_y + i) & 15;
                if (py == 0 && i > 0) {                   // si passa al tile dopo
                    tile_y   = (tile_y + 1) & 0x1F;
                    vram_idx = tile_x * 32 + tile_y;
                    chr    = memory[CMD_M_BGVRAM + vram_idx];
                    attr   = memory[CMD_M_BGCRAM + vram_idx];
                    code   = chr | ((attr & 0xC0) << 2);
                    colgrp = attr & 0x0F;
                    flipx  = (attr & 0x10) != 0;
                    flipy  = (attr & 0x20) != 0;
                    colors = &commando_cmap_tiles[colgrp * 8];
                    eff_px_x = flipx ? (15 - px_x) : px_x;
                    tile_rows = &commando_tilemap[code * 32 + 2 * eff_px_x];
                }
                const int r_col = flipy ? py : (15 - py); // colonna nel dato ruotato
                const unsigned long pix_dat = (r_col >= 8) ? tile_rows[1] : tile_rows[0];
                const int pixel = (int)((pix_dat >> ((r_col & 7) * 4)) & 0x07);
                dst[fb_x + i] = COL(colors[pixel]);
            }
            fb_x += resto;
        }
    }
}

// ---- piano dei caratteri (sopra tutto, trasparente) ------------------------
static void cmd_blit_tile(short row, int col)
{
    // ⚠️ La posizione a schermo resta 8*col: CMD_FG_DCOL cambia solo QUALE cella
    // della VRAM si legge, cosi' la riga di lettere scorre senza sforare il
    // framebuffer.
    const int vcol = (27 - col) + CMD_FG_DCOL;
    if (vcol < 0 || vcol > 27) return;
    const uint16_t addr = tileaddr[35 - row][vcol];
    if (addr >= 0x400) return;
    const uint8_t chr  = memory[CMD_M_FGVRAM + addr];
    const uint8_t attr = memory[CMD_M_FGCRAM + addr];
    int code = chr | ((attr & 0xC0) << 2);
    if (code >= 1024) code = 0;
    const int colgrp = attr & 0x0F;
    const unsigned short *tile   = &commando_charmap[code * 8];
    const unsigned short *colors = &commando_cmap_chars[colgrp * 4];
    uint16_t *ptr = rt + 8 * col;
    // ⚠️ Nei caratteri di Commando il colore TRASPARENTE e' il 3, non lo 0.
    for (int r = 0; r < 8; r++, ptr += (CMD_W - 8)) {
        unsigned short pix = tile[r];
        for (int c = 0; c < 8; c++, pix >>= 2) {
            const unsigned p = pix & 3;
            if (p != 3) *ptr = COL(colors[p]);
            ptr++;
        }
    }
}

// ---- sprite 16x16, quattro orientamenti gia' nei dati ----------------------
static void cmd_blit_sprite(short row, uint8_t s)
{
    const int code = sprite[s].code;
    if (code >= 768) return;
    const int orient = sprite[s].flags & 3;
    const unsigned long *spr = &commando_spritemap[((orient * 768 + code) * 16) * 2];
    const unsigned short *colors = &commando_cmap_sprites[(sprite[s].color & 0x03) * 16];

    const int fb_x = sprite[s].x;
    const short y_offset = (short)(sprite[s].y - 8 * row);
    int strip_start, spr_start, lines2draw;
    if (y_offset >= 0) {
        strip_start = y_offset;
        spr_start   = 0;
        lines2draw  = 8 - y_offset;
        if (lines2draw > 16) lines2draw = 16;
    } else {
        strip_start = 0;
        spr_start   = -y_offset;
        lines2draw  = 8;
        if (spr_start + lines2draw > 16) lines2draw = 16 - spr_start;
    }
    if (lines2draw <= 0) return;

    for (int r = 0; r < lines2draw; r++) {
        unsigned long lo = spr[(spr_start + r) * 2];
        unsigned long hi = spr[(spr_start + r) * 2 + 1];
        uint16_t *ptr = rt + (strip_start + r) * CMD_W + fb_x;
        for (int c = 0; c < 8; c++, lo >>= 4) {
            const int sx = fb_x + c;
            if (sx >= 0 && sx < CMD_W) {
                const unsigned p = lo & 0x0F;
                if (p != 15) *ptr = COL(colors[p]);       // 15 = trasparente
            }
            ptr++;
        }
        for (int c = 0; c < 8; c++, hi >>= 4) {
            const int sx = fb_x + 8 + c;
            if (sx >= 0 && sx < CMD_W) {
                const unsigned p = hi & 0x0F;
                if (p != 15) *ptr = COL(colors[p]);
            }
            ptr++;
        }
    }
}

// ---- raccolta degli sprite dalla copia bufferizzata ------------------------
//  sp[0] codice basso · sp[1] attributi (b7-6 banco, b5-4 colore, b3 flipy,
//  b2 flipx, b0 bit alto della X) · sp[2] Y nativa · sp[3] X nativa bassa
static void cmd_extract_sprites(void)
{
    active_sprites = 0;
    // ⭐ Ordine BACK-TO-FRONT come MAME (`draw_sprites` scorre da bytes-4 giu'
    // fino a 0, cioe' 95 -> 0): chi si raccoglie prima si disegna prima, quindi
    // l'indice 0 finisce SOPRA. Con l'ordine invertito il ponte copriva la moto.
    for (int idx = 95; idx >= 0; idx--) {
        const uint8_t *sp = &sprite_ram_buf[idx * 4];
        const uint8_t attr = sp[1];
        const uint8_t bank = (attr >> 6) & 0x03;
        if (bank >= 3) continue;                          // banco non valido
        if (sp[2] == 0) continue;                         // Y=0 = slot spento

        // landscape -> portrait (ROT270):
        //   portrait_x = landscape_y - CMD_VBEND_DY   (allinea il cursore alle lettere)
        //   portrait_y = 256 - landscape_x            (= 240 - sx + 16)
        const int sx = sp[3] - ((attr & 0x01) << 8);      // 9 bit con segno
        const int fb_x = sp[2] - CMD_VBEND_DY;
        const int fb_y = 256 - sx;
        if (fb_x <= -16 || fb_x >= CMD_W) continue;
        if (fb_y <= -16 || fb_y >= CMD_H) continue;
        if (active_sprites >= (int)(sizeof(sprite) / sizeof(sprite[0]))) break;

        sprite[active_sprites].code  = (uint16_t)(sp[0] + 256 * bank);
        sprite[active_sprites].color = (uint8_t)((attr >> 4) & 0x03);
        sprite[active_sprites].x = (short)fb_x;
        sprite[active_sprites].y = (short)fb_y;
        // ⚠️ Dopo la rotazione di 90 antioraria applicata alla grafica NEI DATI:
        //   flipx del gioco (orizzontale)  ==  bit 1 dell'orientamento
        //   flipy del gioco (verticale)    ==  bit 0
        // Non e' uno scambio sbagliato: e' quella rotazione.
        sprite[active_sprites].flags =
            (uint8_t)(((attr & 0x04) ? 2 : 0) | ((attr & 0x08) ? 1 : 0));
        active_sprites++;
    }
}

// ---- il quadro intero ------------------------------------------------------
// Ordine: sfondo -> sprite -> caratteri. Le strisce 0-1 e 34-35 restano nere:
// sono le 32 righe di bordo fuori dall'area visibile della `set_raw`.
static void cmd_render(void)
{
    cmd_extract_sprites();
    memset(fb, 0, (size_t)CMD_W * CMD_H * 2);
    for (short srow = 2; srow < 34; srow++) {
        rt = fb + (size_t)srow * 8 * CMD_W;
        cmd_blit_bg_row(srow);
        for (uint8_t s = 0; s < active_sprites; s++)
            if ((sprite[s].y < 8 * (srow + 1)) && ((sprite[s].y + 16) > 8 * srow))
                cmd_blit_sprite(srow, s);
        for (int col = 0; col < 28; col++)
            cmd_blit_tile(srow, col);
    }
}

// ⛔⛔ La barra del volume va nella BANDA NERA del pannello. Stessa funzione e
// stesse misure di Time Pilot, Xevious, 1942, MotoRace, Pac-Man e Bomb Jack.
static void cmd_vol_bar_pannello(void)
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

// ============================================================ audio: 2x YM2203
// ⭐ Due YM2203 VERI (core `fm.c`), non la stima a onde quadre di SPINNERINO:
// il chip e' lo stesso di Black Tiger — anche quello Capcom, anche quello in
// coppia — e su questa console gira gia'. Cambia solo il clock:
//   MAME: `YM2203(config, "ym1", PHI_B / 2)` con PHI_B = 12 MHz/2/2 = 3 MHz
//         -> **1.500.000 Hz**, contro i 3.579.545 di Black Tiger.
// La parte SSG la scala fm.c da sola (`OPNSetPres(..., 4*2)` -> clock/4 =
// 375 kHz) e la consegna alle callback qui sotto.
//
// ⭐ TRAPPOLA gia' pagata su Bubble Bobble: le macro INTERNAL_TIMER_A/B di fm.c
// fanno avanzare il timer **SOLO se ST->timer_handler == NULL**. Qui il timer
// interno non serve nemmeno — l'interrupt della CPU sonora lo genera la PROM di
// scansione, non il chip — ma **TimerHandler resta NULL** lo stesso, che e' la
// forma sicura. E l'IRQHandler e' NULL su tutti e due: sulla scheda vera i
// YM2203 di Commando non hanno la linea IRQ cablata (MAME non collega nessun
// `irq_handler`), al contrario di Black Tiger.
#define AUD_RATE      PCE_SAMPLERATE      // 32000 (clock I2S dell'ES8311)
#define YM_CLOCK      1500000
#define AUD_CHUNK     64
// GUADAGNO DEL MIX. Ogni YM2203 esce a fondo scala ±32767 (fm.c fa Limit()),
// quindi la somma dei due arriva a ±65534: **serve attenuare**. MAME instrada
// ciascun chip a 0.15; 1/4 e' il compromesso gia' scelto su Black Tiger (piu'
// forte di MAME perche' l'altoparlante e' piccolo, ma con margine prima della
// tosatura). Se risultasse distorto, scendere a 1/5.
#define AUD_GAIN_NUM  1
#define AUD_GAIN_DEN  4

static void    *ym[2] = { nullptr, nullptr };
static int32_t (*ym_buf)[AUD_CHUNK] = nullptr;   // uscita per chip (mono, INT32)
static int16_t *aud_out = nullptr;               // PCM stereo per l'I2S
static bool     audio_ok = false;

// ---------------------------------------------------------- sezione SSG (AY)
// ⭐ fm.c NON emula la parte SSG del YM2203: la delega a queste callback. Con
// callback vuote si perde TUTTA la parte a onde quadre — su Commando sono il
// gettone, le esplosioni (canale rumore) e la scritta dei crediti.
// Trascritta da blktiger.cpp, che l'ha gia' collaudata su questa scheda.
// Serve UNA istanza PER CHIP, quindi `param` dev'essere distinto: si passa
// &ay[i] a ym2203_init e lo si ricava nelle callback.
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

// tabella volumi AY (~3 dB per passo, 16 livelli)
static const int16_t AY_LIV[16] = {
    0, 55, 78, 111, 158, 224, 316, 447, 632, 894, 1265, 1789, 2530, 3578, 5060, 7155 };

static void ay_reset(AY &A)
{
    memset(A.reg, 0, sizeof(A.reg));
    A.latch = 0; A.lfsr = 1; A.noise_bit = 0;
    A.phase[0] = A.phase[1] = A.phase[2] = 0.0f;
    A.noise_ph = A.env_ph = 0.0f;
    A.env_pos = 15; A.env_dir = -1; A.env_stop = false;
    // ⛔ /2, NON /4. Il prescaler del YM2203 alla reset e' `ssg_pres[2] = 4` e
    // fm.c calcola `ST.clock * 2 / SSGpres` -> **master/2** = 750 kHz (lo stesso
    // dice ymfm: `scale = clock_prescale()*2/3` = 4 con prescale 6). Vale solo
    // come ripiego finche' `set_clock` non arriva, ma un ripiego sbagliato e' una
    // costante sbagliata che aspetta il suo turno — e blktiger.cpp, da cui questo
    // blocco viene, aveva gia' il /2. Misurato con `mk_cmdtono.py`.
    if (A.clock < 1.0f) A.clock = (float)(YM_CLOCK / 2);   // finche' non arriva set_clock
}

static void ay_reg_write(AY &A, uint8_t r, uint8_t v)
{
    if (r > 15) return;
    A.reg[r] = v;
    if (r == 13) {                          // shape -> riparte l'envelope
        A.env_ph = 0; A.env_stop = false;
        A.env_dir = (v & 0x04) ? +1 : -1;
        A.env_pos = (v & 0x04) ? 0 : 15;
    }
}

// SOMMA l'uscita dell'AY nel buffer (il FM ci ha gia' scritto sopra)
static void ay_render_add(AY &A, int32_t *dst, int n)
{
    const float Fs = (float)AUD_RATE, CK = A.clock;
    for (int i = 0; i < n; i++) {
        // rumore
        float nper = (float)(A.reg[6] & 0x1F); if (nper < 1) nper = 1;
        A.noise_ph += (CK / (16.0f * nper)) / Fs;
        while (A.noise_ph >= 1.0f) {        // while, non if: a periodo basso
            A.noise_ph -= 1.0f;             // servono piu' commutazioni per campione
            A.lfsr = (A.lfsr >> 1) ^ ((A.lfsr & 1) ? 0x12000u : 0u);   // x^17+x^14
            A.noise_bit = A.lfsr & 1;
        }
        // envelope
        float eper = (float)((A.reg[12] << 8) | A.reg[11]); if (eper < 1) eper = 1;
        A.env_ph += (CK / (256.0f * eper)) / Fs;
        while (A.env_ph >= 1.0f) {
            A.env_ph -= 1.0f;
            if (!A.env_stop) {
                A.env_pos += A.env_dir;
                if (A.env_pos < 0 || A.env_pos > 15) {
                    const uint8_t sh = A.reg[13] & 0x0F;
                    if (!(sh & 0x08)) { A.env_pos = 0; A.env_stop = true; }
                    else if (sh & 0x01) { A.env_pos = (sh & 0x04) ? 15 : 0; A.env_stop = true; }
                    else if (sh & 0x02) { A.env_dir = -A.env_dir; A.env_pos += A.env_dir; }
                    else A.env_pos = (A.env_dir > 0) ? 0 : 15;
                }
            }
        }
        const int env_v = A.env_pos & 0x0F;
        // 3 canali tono/rumore
        int32_t mix = 0;
        for (int ch = 0; ch < 3; ch++) {
            int period = ((A.reg[2 * ch + 1] & 0x0F) << 8) | A.reg[2 * ch];
            if (period < 1) period = 1;
            A.phase[ch] += (CK / (16.0f * period)) / Fs;
            while (A.phase[ch] >= 1.0f) A.phase[ch] -= 1.0f;
            const uint8_t tone = A.phase[ch] < 0.5f ? 1 : 0;
            const uint8_t ten  = !((A.reg[7] >> ch) & 1);        // 0 = abilitato
            const uint8_t nen  = !((A.reg[7] >> (ch + 3)) & 1);
            const uint8_t on   = (tone | !ten) & (A.noise_bit | !nen);
            const uint8_t vr   = A.reg[8 + ch];
            if (on) mix += AY_LIV[(vr & 0x10) ? env_v : (vr & 0x0F)];
        }
        // EFFETTI +50% rispetto alla musica FM, come su Black Tiger.
        dst[i] += mix + (mix >> 1);
    }
}

static inline AY &ay_of(void *p) { return *(AY *)p; }
static void cmd_ssg_set_clock(void *p, int c) { if (c > 0) ay_of(p).clock = (float)c; }
static void cmd_ssg_write(void *p, int a, int d)
{
    AY &A = ay_of(p);
    if (a == 0) { A.latch = (uint8_t)(d & 0x0F); return; }   // porta indirizzo
    ay_reg_write(A, A.latch, (uint8_t)d);                    // porta dato
}
static int  cmd_ssg_read(void *p)  { AY &A = ay_of(p); return A.reg[A.latch & 0x0F]; }
static void cmd_ssg_reset(void *p) { ay_reset(ay_of(p)); }
static const ssg_callbacks CMD_SSG_CB = {
    cmd_ssg_set_clock, cmd_ssg_write, cmd_ssg_read, cmd_ssg_reset
};

// la scrittura che arriva dal bus della CPU sonora (0x8000/1 e 0x8002/3)
static void cmd_ym_write(int chip, uint8_t port, uint8_t v)
{
    if (ym[chip]) ym2203_write(ym[chip], port, v);
}

static void cmd_audio_init(void)
{
    ym_buf  = (int32_t (*)[AUD_CHUNK])heap_caps_calloc(2 * AUD_CHUNK, 4, MALLOC_CAP_INTERNAL);
    aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!ym_buf || !aud_out) return;
    // param = &ay[i]: e' cosi' che le callback SSG sanno DI QUALE chip si tratta
    ay_reset(ay[0]); ay_reset(ay[1]);
    ym[0] = ym2203_init(&ay[0], YM_CLOCK, AUD_RATE, nullptr, nullptr, &CMD_SSG_CB);
    ym[1] = ym2203_init(&ay[1], YM_CLOCK, AUD_RATE, nullptr, nullptr, &CMD_SSG_CB);
    if (!ym[0] || !ym[1]) return;
    ym2203_reset_chip(ym[0]);
    ym2203_reset_chip(ym[1]);
    audio_pce_begin();
    audio_ok = true;
}

// un blocco: e' il pezzo che l'harness chiama direttamente per il WAV.
// `audio_pce_write` e' BLOCCANTE, quindi il task si autoregola a 32 kHz reali.
static void cmd_audio_block(void)
{
    if (!audio_ok) { vTaskDelay(pdMS_TO_TICKS(100)); return; }
    // ⚠️ DUE puntatori, non uno. `ym2203_update_one` (fm.c) fa
    //     FMSAMPLE *bufL = buffer[0];  FMSAMPLE *bufR = buffer[1];
    // e scrive **entrambi** anche se lo YM2203 e' mono: con un array di UN solo
    // elemento, buffer[1] legge oltre la fine e ci scrive dentro i campioni.
    int32_t *b0[2] = { ym_buf[0], ym_buf[0] };
    int32_t *b1[2] = { ym_buf[1], ym_buf[1] };
    memset(ym_buf[0], 0, sizeof(int32_t) * AUD_CHUNK);
    memset(ym_buf[1], 0, sizeof(int32_t) * AUD_CHUNK);
    ym2203_update_one(ym[0], (FMSAMPLE **)b0, AUD_CHUNK);
    ym2203_update_one(ym[1], (FMSAMPLE **)b1, AUD_CHUNK);
    // + la sezione SSG di ciascun chip (fm.c non la genera): sono gli EFFETTI
    ay_render_add(ay[0], ym_buf[0], AUD_CHUNK);
    ay_render_add(ay[1], ym_buf[1], AUD_CHUNK);
    for (int i = 0; i < AUD_CHUNK; i++) {
        int32_t v = (ym_buf[0][i] + ym_buf[1][i]) * AUD_GAIN_NUM / AUD_GAIN_DEN;
        if (v >  32767) v =  32767;
        else if (v < -32768) v = -32768;
        aud_out[i * 2] = aud_out[i * 2 + 1] = (int16_t)v;   // mono -> stereo
    }
    audio_pce_write(aud_out, AUD_CHUNK);
}

static void cmd_audio_task(void *arg) { (void)arg; for (;;) cmd_audio_block(); }

// ============================================================ scala + blit
static void cmd_scale(void)
{
#if CMD_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};
        op.in.buffer          = fb;
        op.in.pic_w           = CMD_W; op.in.pic_h   = CMD_H;
        op.in.block_w         = CMD_W; op.in.block_h = CMD_H;
        op.in.block_offset_x  = 0;     op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? CMD_OX : 0;
        op.out.block_offset_y = direct ? CMD_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = CMD_ROT_PPA;
#if CMD_PANNELLO_GIRATO
        // ⚠️ Le due scale sono DIVERSE (il pixel non e' quadro, vedi geometria):
        op.scale_x            = (float)GH / (float)CMD_W;   // 588/224 = 2,625
        op.scale_y            = (float)GW / (float)CMD_H;   // 882/288 = 3,0625
#else
        op.scale_x            = (float)GW / (float)CMD_W;
        op.scale_y            = (float)GH / (float)CMD_H;
#endif
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) { ppa_direct = direct; return; }
        ppa_ok = false;
    }
#endif
    // ripiego software: stessa geometria, senza rotazione (pannello dritto)
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)CMD_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)CMD_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)y * ystep) >> 16) * CMD_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void cmd_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(CMD_OX, CMD_OY, CMD_OX + GW, CMD_OY + GH, gamebuf);
}

// ============================================================ esecuzione CPU
// Trascritto alla lettera dal sorgente: quattro quarti di quadro, e in ognuno
// 416 giri da 4 passi della CPU principale e 3 di quella sonora.
//
// ⭐ GLI INTERRUPT SI TENGONO ALZATI, non si consegnano «se si puo'». MAME:
//     if (irq & 8) m_maincpu->set_input_line_and_vector(0, HOLD_LINE, ...);
//     if (irq & 4) m_audiocpu->set_input_line(0, HOLD_LINE);
// **HOLD_LINE** vuol dire linea TENUTA ALTA finche' non viene servita. Il core
// di Marat, se si chiama `IntZ80` a interrupt mascherati, li BUTTA VIA: e' il
// difetto di 1944 ([[feedback_irq_di_livello_non_si_scarta]]), che si vede come
// musica lenta e non come blocco. Qui si alza `IRequest` e la si serve appena
// IFF1 lo consente — il core la ripesca da solo dopo la prima EI (Z80.c:551) e
// `IAutoReset` la azzera.
// ⚠️ Il controllo di IFF_1 va fatto FUORI da IntZ80, che toglie comunque la CPU
// dallo stato HALT prima di guardarlo.
static void cmd_irq(int c, word vettore)
{
    cpu[c].IRequest = vettore;                       // alza la linea e la TIENE
    if (cpu[c].IFF & IFF_1) {
        const int salva = current_cpu;
        current_cpu = c;
        IntZ80(&cpu[c], vettore);                    // servila subito se si puo'
        current_cpu = salva;
    }
}

static void cmd_run_frame(void)
{
    if (cmd_kick_frames < 120) cmd_kick_frames++;

    for (int f = 0; f < 4; f++) {
        for (int i = 0; i < CMD_INST_PER_FRAME / 3; i++) {
            current_cpu = 0;
            StepZ80(&cpu[0]); StepZ80(&cpu[0]); StepZ80(&cpu[0]); StepZ80(&cpu[0]);
            if (!sub_cpu_reset) {
                current_cpu = 1;
                StepZ80(&cpu[1]); StepZ80(&cpu[1]); StepZ80(&cpu[1]);
            }
        }
        // principale: RST 10h alla riga 240, cioe' il vblank (una volta a quadro)
        if (f == 3) cmd_irq(0, INT_RST10);
        // sonora: 4 interrupt per quadro (IM1 -> RST 38h)
        if (!sub_cpu_reset) cmd_irq(1, INT_RST38);
    }
}

// ============================================================ task
// ⭐ IL CONTO DELLA RAM INTERNA, scritto PRIMA di flashare, come chiede
// [[feedback_audio_muto_e_ram_interna]] (l'heap interno vero del P4 e' ~305 KB,
// e chi alloca per ultimo resta a secco senza nessun sintomo se non il silenzio):
//     stack di questo task            16.384
//     stack del task audio             8.192   (prenotato per PRIMO fra i due)
//     memory[] (RAM emulata)          14.336
//     ym_buf + aud_out                   768
//     fb (224x288x2)                 129.024   <- l'unico con ripiego in PSRAM
//     ------------------------------------------
//                                    168.704 byte su ~305.000
// Largo. E l'ordine e' quello giusto: audio, poi framebuffer.
static void cmd_task(void *arg)
{
    (void)arg;
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)CMD_W * CMD_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();

    memory = (uint8_t *)heap_caps_calloc(1, CMD_MEM_SIZE, MALLOC_CAP_INTERNAL);
    if (!memory) esp_restart();

    memset(sprite_ram_buf, 0, sizeof(sprite_ram_buf));
    cmd_scroll_x = cmd_scroll_y = 0;
    cmd_sound_latch = 0;
    sub_cpu_reset = 1;                  // la CPU sonora parte tenuta in reset
    cmd_kick_frames = 0;
    active_sprites = 0;

#if CMD_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    z80_bus_set(&CMD_BUS);
    for (int i = 0; i < 2; i++) {
        current_cpu = i;
        ResetZ80(&cpu[i]);
        cpu[i].IAutoReset = 1;
        cpu[i].TrapBadOps = 0;          // gli opcode non documentati sono NOP
    }
    current_cpu = 0;

    bt_input_begin();

    // ⛔⛔⛔ L'AUDIO PRIMA DEL FRAMEBUFFER ([[feedback_audio_muto_e_ram_interna]]):
    // i buffer video si mangiano la RAM interna e chi alloca per ultimo resta a
    // secco, senza nessun sintomo se non il silenzio.
    cmd_audio_init();
    if (audio_ok) {
        // ⚠️ La create si CONTROLLA ([[feedback_stack_task_prenotato_per_primo]]).
        // Stack 8192 come Black Tiger: `ym2203_update_one` non e' leggero.
        if (xTaskCreatePinnedToCore(cmd_audio_task, "cmd_audio", 8192,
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

        cmd_run_frame();
        cmd_render();
        cmd_scale();
        cmd_flush();
        if (ppa_direct) cmd_vol_bar_pannello();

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

void commando_start(void)
{
    xTaskCreatePinnedToCore(cmd_task, "commando", 16384, nullptr, 5, nullptr, 1);
}

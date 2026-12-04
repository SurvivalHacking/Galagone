// ============================================================================
// mazinger.cpp — MAZINGER Z (Banpresto / Cave 1994) su CABINATONE.
//
// ⛔ NON e' un gioco Neo Geo, nonostante il nome dello zip: e' **hardware CAVE
// di 1a generazione**, cioe' una famiglia che in questo progetto non esisteva.
// Fonti (lette, non riassunte):
//   FBNeo  src/burn/drv/cave/d_mazinger.cpp  + cave_tile.cpp / cave_sprite.cpp
//          / cave_palette.cpp  ← e' il porting DA CUI si trascrive
//   MAME   src/mame/atlus/cave.cpp (mazinger_map, mazinger(machine_config),
//          mazinger_decrypt_cb, eeprom_w)
// Le due fonti concordano su tutto cio' che conta (scramble degli sprite,
// mappa, chip, EEPROM): dove divergono e' annotato nel punto.
//
// Hardware:
//   main   68000 @ 16 MHz, IRQ **di livello 1** (autovettore). La linea si
//          alza a vblank e la ABBASSA il gioco leggendo $300004/$300006.
//   sound  Z80 @ 4 MHz + YM2203 @ 4 MHz + MSM6295 @ 1,056 MHz (pin7 alto).
//          Il 68000 gli manda i comandi con un NMI ($30006E).
//   video  due tilemap 038 (8x8 o 16x16, 4 priorita' ciascuna) + sprite con
//          ZOOM, 384x240 a **57,5506 Hz** (15625 / 271.5).
//   ⭐ Lo schermo e' VERTICALE: 240x384 (MAME ROT90, FBNeo VERTICAL|FLIPPED).
//   nvram  EEPROM 93C46 a 16 bit (eeprom93c46.cpp, gia' nel progetto per 1944);
//          il contenuto di fabbrica sta sulla SD, come la sram di Metal Slug 2.
//
// Mappa del 68000 (mazinger_map di MAME, identica a quella di FBNeo):
//   000000-07ffff ROM          100000-10ffff RAM
//   200000-20ffff sprite RAM   300000-30007f registri video / IRQ / suono
//   400000-403fff layer 1 (mirror 404000)  500000-503fff layer 0 (mirror)
//   600000-600005 reg layer 1  700000-700005 reg layer 0
//   800000-800003 ingressi + EEPROM (lettura)   900000 EEPROM (scrittura)
//   c08000-c0ffff palette      d00000-d7ffff ROM dati extra
//
// DATI SU SD (li prepara romconv_mazinger.py, vedi la sua intestazione):
//   code.bin 1M · snd.bin 128K · spr.bin 4M · l0.bin 2M · l1.bin 2M ·
//   oki.bin 512K · eeprom.bin 128B      → in /mazinger/ sulla SD
// ============================================================================
#include <Arduino.h>
#include "lingua.h"   // TR(): scritta di caricamento in italiano / inglese
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_cache.h"
#if __has_include("driver/ppa.h")
  #include "driver/ppa.h"
  #define MZ_HAS_PPA 1
#else
  #define MZ_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "sd_rom.h"
#include "input_bt.h"
#include "font8x8.h"
#include "audio_pce.h"
#include "eeprom93c46.h"
#include "cpus/z80/Z80.h"
#include "z80_bus.h"
#include "mazinger.h"

// fm.c (core FM di MAME trimmato al solo YM2203, gia' usato da GnG e Black
// Tiger). E' C puro e senza guardie __cplusplus.
extern "C" {
#include "fm.h"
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
#define MZ_W 384                 // il quadro come lo disegna la scheda
#define MZ_H 240
// ============================================================================
// ⭐⭐ DUE MODI DI RIEMPIRE IL PANNELLO. Si sceglie con la riga qui sotto, ed e'
// l'UNICA cosa da toccare: disegno, bus e audio non sanno niente della rotazione.
//
//   MZ_PANNELLO_GIRATO 0 — pannello nella posizione normale (orizzontale).
//       Ruota il PPA, e il gioco verticale sta in una striscia in mezzo:
//       **450x600**, con 287 px di bande nere per lato.
//
//   MZ_PANNELLO_GIRATO 1 — il monitor viene girato FISICAMENTE di 90 gradi per
//       questo gioco. Il quadro resta ORIZZONTALE nel framebuffer e si puo'
//       ingrandire fino a **792x600**, che visto dal giocatore col monitor
//       girato e' **600x792**.
//       ⚡ 475.200 pixel contro 270.000: **1,76x**, e il lato corto del pannello
//       e' usato al **100%**: nessuna banda nera ai lati.
//
// ⭐ LA ROTAZIONE E' **180** — confermata sul cabinato, non dedotta. Su Raiden
// (stesso framebuffer orizzontale) e' 0 e su Xevious 270: **non si copia mai da
// un altro gioco** ([[feedback_costante_del_primo_caso]]).
// `_verify_gfx/mazinger_harness/mk_mazpannello.py` rifa' offline i due passaggi
// (PPA + rotazione FISICA del monitor) e salva le due varianti affiancate in
// `girato_confronto.png`: si guarda quale ha le scritte dritte.
//
// ⛔⛔⛔ MA IL SIMULATORE VA VERIFICATO PRIMA DI CREDERGLI, e qui e' costato due
// giri. Aveva **DUE** rotazioni sbagliate:
//   1. `fb_dal_png()` ricostruiva il framebuffer dal PNG con ROTATE_270 invece
//      di ROTATE_90 -> quadro capovolto;
//   2. `come_lo_vede()` girava il monitor nel verso opposto.
// Al primo giro i due errori **si compensavano** e il risultato era giusto per
// le ragioni sbagliate (180); correggendone **uno solo** il simulatore ha
// iniziato a "dimostrare" 0, che il cabinato ha smentito.
// ⭐ Il segnale che c'era qualcosa che non andava c'era gia': con l'errore 2 la
// barra del volume finiva in FONDO allo schermo, mentre su Raiden — verificata
// sul cabinato — sta in CIMA. **Un pezzo gia' verificato che si comporta male
// nel simulatore accusa il simulatore, non il codice.**
// 👉 Riferimenti buoni, entrambi ROTATE_90 in PIL:
//      monitor:  schermo(px,py) = pannello(fx = LCD_H_RES-1-py, fy = px)
//                (da `ra_text_pannello()` di raiden.cpp)
//      PNG:      fb[y][x] = PNG[x][239-y]  (inversa di `salva_ppm`)
//
// ⭐⭐ LE MISURE, e perche' QUI il 3:4 esatto non conviene (referto dell'utente
// 2026-08-13: «perche' non sfrutti mai la dimensione del display? ci sono
// piccole bande nere ai lati»).
// Il PPA scala a passi di 1/16, quindi entrambi i fattori devono essere
// multipli esatti di 1/16. Col rapporto 3:4 ESATTO le uniche misure intere
// arrivano a **720x540**, che lascia 30 px di banda per lato: il quadro di
// Mazinger e' 384x240 (8:5), una forma che col 3:4 e il passo di 1/16 non
// riesce a riempire il lato corto. ⚠️ Non e' cosi' per tutti: Raiden (256x224)
// e Xevious ci arrivano al 98%, ed e' per questo che li' il 3:4 esatto e' la
// scelta giusta e qui no.
// ✅ Accettando **l'1% di deformazione** (impercettibile) si arriva a
// **792x600**: il lato corto e' riempito al **100%**, le bande laterali
// spariscono e i pixel passano da 388.800 a **475.200 (+22%)**.
//     girato:      792 = 384 * 33/16   e   600 = 240 * 40/16   -> 600:792
//                  (il 3:4 esatto vorrebbe 800: siamo a -1%)
//     non girato:  600 = 384 * 25/16   e   450 = 240 * 30/16   -> 3:4 ESATTO
// L'alternativa 816x600 (34/16) darebbe +2% di deformazione nell'altro verso:
// 792 e' la piu' fedele fra le due che riempiono il lato corto.
// ⚠️ Restano le bande SOPRA e SOTTO (116 px): sono inevitabili, perche' un
// monitor 600x1024 e' molto piu' allungato di qualunque quadro arcade 3:4.
// Toglierle vorrebbe dire tagliare il gioco o stirarlo del 30%.
//
// ⚠️ VERSO DELLA ROTAZIONE FISICA: col modo 1 il pannello va girato di 90 gradi
// in senso **ANTIORARIO** (il bordo ALTO va a SINISTRA), come per Raiden e
// Xevious. Girandolo dall'altra parte l'immagine esce capovolta: si mette
// `PPA_SRM_ROTATION_ANGLE_180` al posto di `..._0` e non si tocca altro.
// ============================================================================
#define MZ_PANNELLO_GIRATO 1

#if MZ_PANNELLO_GIRATO
  // il quadro resta ORIZZONTALE nel framebuffer ma va CAPOVOLTO: vedi sopra.
  // ✅ CONFERMATO SUL CABINATO (2026-08-13): con 0 il gioco si vedeva a testa in
  // giu'; con 180 e' dritto e la barra del volume resta al suo posto.
  #define MZ_ROT_PPA PPA_SRM_ROTATION_ANGLE_180
  #define GW    792
  #define GH    600
#else
  // ⭐ ROTAZIONE. Il monitor e' verticale: l'immagine da mostrare e' 240x384.
  // MAME dichiara ROT90 (rotazione ORARIA di 90 gradi) e FBNeo VERTICAL|FLIPPED,
  // che e' la stessa cosa. Il PPA del P4 ruota in senso ANTIORARIO (lo dice
  // driver/ppa.h: "Rotation (counter-clockwise)"), quindi 90 orari = **270**.
  // La corrispondenza e': schermo(dx,dy) = (239 - gy, gx).
  #define MZ_ROT_PPA PPA_SRM_ROTATION_ANGLE_270
  // Misura a schermo: 450x600. Il pannello e' alto 600, quindi l'altezza e' il
  // vincolo; 450 di larghezza da' il rapporto 3:4 del monitor verticale vero, e
  // **entrambi i fattori sono multipli esatti di 1/16**, che e' il passo del PPA:
  //   lungo la x del gioco (384 -> 600) = 25/16    lungo la y (240 -> 450) = 30/16
  #define GW    450
  #define GH    600
#endif
#define MZ_OX ((LCD_H_RES - GW) / 2)     // girato 116, non girato 287
#define MZ_OY ((LCD_V_RES - GH) / 2)     // girato   0, non girato   0

// PACING: CAVE_REFRESHRATE = 15625 / 271.5 = 57,5506 Hz -> 17376 us
#define MZ_SPEED_PCT 100
#define FRAME_US     (17376 * 100 / MZ_SPEED_PCT)
#define CYC_FRAME    278015              // 16 MHz / 57,5506
// il vblank comincia 12 righe prima della fine del quadro (CAVE_VBLANK_LINES)
#define CYC_VBLANK   (CYC_FRAME - (int)((int64_t)CYC_FRAME * 120 / 2715))

// ------------------------------------------------------------------- memoria
#define PRG_SIZE     0x100000            // 000000-07ffff + d00000-d7ffff
#define RAM_SIZE     0x010000
#define SPRRAM_SIZE  0x010000
#define TILERAM_SIZE 0x008000            // per layer; la CPU vede 0x4000-0x7fff
#define PALSRC_SIZE  0x010000            // 0x8000 word
#define PAL_LUT_N    0x4800              // voci di palette davvero usate (vedi sotto)
#define SPR_ROM_SIZE 0x800000            // spr.bin (4 MB) espansa a 1 px/byte
#define L0_ROM_SIZE  0x400000            // l0.bin  (2 MB) espansa a 1 px/byte
#define L1_ROM_SIZE  0x400000            // l1.bin  (2 MB) copiata, resto a zero
#define SND_ROM_SIZE 0x020000
#define OKI_ROM_SIZE 0x080000
#define SPR_MASK     (SPR_ROM_SIZE - 1)
#define TILES_L0     (L0_ROM_SIZE / 64)  // 65536 tile 8x8 da 64 byte
#define TILES_L1     (L1_ROM_SIZE / 64)

// tabelle di Musashi: 256 KB + 320 KB, in PSRAM (vedi m68kops.c)
#define M68K_JUMP_SIZE   (0x10000 * sizeof(void *))
#define M68K_CYC_SIZE    (5 * 0x10000)

static uint8_t  *prg     = nullptr;      // ROM 68000              1 MB PSRAM
static uint8_t  *ram01   = nullptr;      // work RAM              64 KB INTERNA
static uint8_t  *sprram  = nullptr;      // sprite RAM            64 KB PSRAM
static uint8_t  *tileram[2] = { nullptr, nullptr };   // 32 KB l'una  PSRAM
static uint8_t  *palsrc  = nullptr;      // palette RAM           64 KB PSRAM
static uint16_t *pal565  = nullptr;      // palette convertita    36 KB INTERNA
static uint8_t  *sprrom  = nullptr;      // sprite espansi         8 MB PSRAM
static uint8_t  *tilerom[2] = { nullptr, nullptr };   // 4 MB l'una  PSRAM
static uint8_t  *tileblank[2] = { nullptr, nullptr }; // 1 bit per tile: vuoto
static uint8_t  *snd_rom = nullptr;      // Z80                  128 KB PSRAM
static uint8_t  *oki_rom = nullptr;      // campioni MSM6295     512 KB PSRAM
static void     *m68k_jump = nullptr, *m68k_cyc = nullptr;

// ---------------------------------------------------------- registri video
static uint16_t tilereg[2][3];           // [layer][0..2] = X, Y, controllo
static int      cave_xoffset = 0, cave_yoffset = 0;
static int      spr_bank = 0, spr_bank_delay = 0;

// stato degli interrupt (d_mazinger.cpp: 1 = a riposo, 0 = attivo)
static int  irq_video = 1, irq_sound = 1, irq_unknown = 1;

// ⭐⭐ IL WATCHDOG NON E' UN ACCESSORIO: E' IL MODO IN CUI IL GIOCO PARTE.
// A macchina fredda il programma fa (0x001D7C, disassemblato dalla ROM vera):
//     CMPI.L #$55555555, $00100000     ; c'e' gia' la firma in RAM?
//     BEQ    avanti                    ; si' -> parte
//     MOVE.L #$55555555, $00100000     ; no -> la scrive
//     BRA    *                         ; ...e si PIANTA APPOSTA
// Il ciclo infinito serve a farsi resettare dal watchdog: al secondo avvio la
// firma c'e' e il gioco prosegue. Senza watchdog lo schermo resta nero per
// sempre — ed e' esattamente il sintomo che ha avuto questo porting al primo
// giro dell'harness (PC fermo a 0x001D92 per 120 quadri).
// ⚠️ Il reset del watchdog NON azzera la RAM (in FBNeo la callback riceve 0,
// non 1): se la azzerasse, la firma sparirebbe e il gioco non partirebbe mai.
#define WD_FRAMES 180                    // BurnWatchdogInit(..., 180)
static int  wd_count = 0;
static volatile uint32_t snd_reset_req = 0;   // il Z80 lo resetta il task audio

static Eeprom93C46 eeprom;
static uint16_t in_port[2] = { 0, 0 };   // ingressi grezzi (attivi ALTI)

// video
static uint16_t *fb = nullptr, *gamebuf = nullptr;
static size_t    fb_sz = 0, gb_sz = 0;
static void     *panel_fb = nullptr;
static bool      fb_internal = false;
#if MZ_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
static bool ppa_ok = false;
#endif
static bool ppa_direct = false;

// ============================================================ palette
// cave_palette.cpp, CalcCol(): il colore e' a 15 bit con i campi in ordine
// **G R B** (non R G B):  r = (c & 0x03E0) >> 5,  g = (c & 0x7C00) >> 10,
// b = c & 0x001F, ognuno a 5 bit. Il verde in RGB565 ne vuole 6: si replica il
// bit alto, che e' quello che fa FBNeo espandendo `g |= g >> 5`.
//
// ⭐ La conversione si fa **in SCRITTURA** e non per pixel: le scritture in
// palette RAM sono decine per quadro, le letture ~92.000
// ([[feedback_ottimizzare_contando_accessi]], la LUT del NeoGeo).
// La tabella copre 0x0000-0x47FF, cioe' tutto cio' che i due layer e gli
// sprite possono indirizzare:
//   sprite  palette = word & 0x3F00, pen 0..15         -> 0x0000-0x3F0F
//   layer 0 offset 0, colore*256 (8 bit), pen 0..15    -> 0x0000-0x3F0F
//   layer 1 offset 0x4400, colore*64 (6 bit), pen 0..63-> 0x4400-0x47FF
static inline uint16_t cave_rgb565(uint16_t c)
{
    const uint16_t r = (c >> 5) & 0x1F;
    const uint16_t g = (c >> 10) & 0x1F;
    const uint16_t b = c & 0x1F;
    return (uint16_t)((r << 11) | ((g << 1 | (g >> 4)) << 5) | b);
}

// ⛔⛔ LA PALETTE RAM NON E' UN BLOCCO SOLO, e la tabella NON e' una copia.
// FBNeo mappa i 32 KB visti dal 68000 in DUE finestre diverse dentro un buffer
// da 64 KB (d_mazinger.cpp, DrvInit):
//     SekMapMemory(CavePalSrc,          0xC08000, 0xC087FF)  -> parola 0x0000+
//     SekMapMemory(CavePalSrc + 0x8800, 0xC08800, 0xC0FFFF)  -> parola 0x4400+
// e le due finestre si RIVERSANO nella tabella in modi diversi (cave_palette.cpp):
//   CavePalUpdate4Bit(0, 64)      64 palette da 16 colori, sorgente COMPATTA
//                                 (1024 parole di fila) ma destinazione a passo
//                                 256: voce k -> ((k>>4)<<8) | (k&15).
//                                 Le usano gli SPRITE e il LAYER 0.
//   CavePalUpdate8Bit(0x4400, 12) 12 palette da 256, sorgente = destinazione.
//                                 Le usa il LAYER 1 (offset 0x4400).
// ⚠️ Trattarla come un blocco lineare compila, fa vedere i testi con colori
// sbagliati e lascia i FONDALI NERI: e' esattamente il sintomo avuto al primo
// giro dell'harness (attract con "INSERT COIN" leggibile e schermo vuoto).
static inline uint32_t pal_word(uint32_t a)      // a = 0xC08000..0xC0FFFF
{
    const uint32_t off = a - 0xC08000;
    return ((off < 0x800) ? off : (off + 0x8000)) >> 1;
}

static inline void pal_touch(uint32_t e)         // e = parola dentro palsrc
{
    const uint32_t b = e * 2;
    if (b + 1 >= PALSRC_SIZE) return;
    const uint16_t c = (uint16_t)((palsrc[b] << 8) | palsrc[b + 1]);
    const uint32_t lut = (e < 0x400) ? (((e >> 4) << 8) | (e & 15)) : e;
    if (lut < PAL_LUT_N) pal565[lut] = cave_rgb565(c);
}

static void pal_rebuild(void)
{
    for (uint32_t e = 0; e < 0x400; e++)  pal_touch(e);            // 4 bit
    for (uint32_t e = 0x4400; e < 0x5000; e++) pal_touch(e);       // 8 bit
}

// ============================================================ tilemap
// Trascrizione di cave_tile.cpp. DUE differenze dichiarate rispetto a FBNeo,
// nessuna delle quali cambia un pixel:
//   1. niente CODA dei tile per priorita': la mappa viene riscorsa a ogni
//      passata di priorita' (sono ~1.500 letture per passata, contro 98 KB di
//      code da tenere in RAM su una scheda che ne ha 305 in tutto);
//   2. `CaveTileAttrib` (un byte per tile) diventa **un bit per tile**: 8 KB
//      invece di 64 per layer, stessa informazione (tile tutto trasparente).
static inline uint32_t tr_w(const uint8_t *p) { return ((uint32_t)p[0] << 8) | p[1]; }

static inline bool tile_blank(int layer, uint32_t t)
{
    const uint8_t *bm = tileblank[layer];
    return bm ? ((bm[t >> 3] >> (t & 7)) & 1) : false;
}

// disegna un tile 8x8 (dati a 1 pixel per byte) con clipping per riga
static inline void draw_tile8(int x, int y, const uint8_t *src, const uint16_t *pal)
{
    for (int ty = 0; ty < 8; ty++, src += 8) {
        const int sy = y + ty;
        if (sy < 0 || sy >= MZ_H) continue;
        uint16_t *dst = fb + (size_t)sy * MZ_W + x;
        for (int tx = 0; tx < 8; tx++) {
            const int sx = x + tx;
            if (sx < 0 || sx >= MZ_W) continue;
            const uint8_t pen = src[tx];
            if (pen) dst[tx] = pal[pen];
        }
    }
}

// versione veloce per il caso — larghissima maggioranza — tutto dentro
static inline void draw_tile8_fast(int x, int y, const uint8_t *src, const uint16_t *pal)
{
    uint16_t *dst = fb + (size_t)y * MZ_W + x;
    for (int ty = 0; ty < 8; ty++, src += 8, dst += MZ_W) {
        for (int tx = 0; tx < 8; tx++) {
            const uint8_t pen = src[tx];
            if (pen) dst[tx] = pal[pen];
        }
    }
}

static inline void put_tile8(int layer, uint32_t tile, int x, int y, const uint16_t *pal)
{
    const uint32_t nmax = (layer == 0) ? TILES_L0 : TILES_L1;
    if (tile >= nmax || tile_blank(layer, tile)) return;
    const uint8_t *src = tilerom[layer] + ((size_t)tile << 6);
    if (x >= 0 && x <= MZ_W - 8 && y >= 0 && y <= MZ_H - 8) draw_tile8_fast(x, y, src, pal);
    else if (x > -8 && x < MZ_W && y > -8 && y < MZ_H)       draw_tile8(x, y, src, pal);
}

// Una passata di un layer per una priorita'. Trascrive CaveQueue8x8Layer_Normal
// + Cave8x8Layer_Normal (e le gemelle 16x16) fuse in un solo giro.
static void draw_layer(int layer, int prio, int layer_xoff, int layer_yoff)
{
    const uint8_t *map = tileram[layer];
    const uint16_t *pal_base = pal565 + ((layer == 0) ? 0x0000 : 0x4400);
    // nPaletteSize: layer 0 = 8 bit (colore*256), layer 1 = 6 bit (colore*64)
    const uint32_t pal_mask  = (layer == 0) ? 0x3F000000u : 0x0F000000u;
    const int      pal_shift = 24 - ((layer == 0) ? 8 : 6);

    if (tilereg[layer][1] & 0x2000) {
        // ---------------------------------------------------------- 16x16
        int bx = (tilereg[layer][0] - 0x12 + layer_xoff) & 0x1FF;
        const int cx = (bx >> 4) << 2; bx &= 0x0F;
        int by = (tilereg[layer][1] + layer_yoff) & 0x1FF;
        const int cy = (by >> 4) << 7; by &= 0x0F;
        const int mx = (MZ_W >> 4) << 2;

        for (int y = 0; y < (16 << 7); y += (1 << 7)) {
            const int row = (cy + y) & (0x1F << 7);
            const int ypos = (y >> 3) - by;
            if (ypos <= -16 || ypos >= MZ_H) continue;
            for (int x = mx; x >= 0; x -= (1 << 2)) {
                const int col = (cx + x) & (0x1F << 2);
                const uint32_t t = (tr_w(map + row + col) << 16) | tr_w(map + row + col + 2);
                if ((int)(t >> 30) != prio) continue;
                const int xpos = (x << 2) - bx;
                if (xpos <= -16 || xpos >= MZ_W) continue;
                const uint16_t *pal = pal_base + ((t & pal_mask) >> pal_shift);
                // un 16x16 sono QUATTRO 8x8 consecutivi, in ordine
                // alto-sinistra, alto-destra, basso-sinistra, basso-destra
                const uint32_t base = (t << 2) & 0x3FFFFF;
                put_tile8(layer, base + 0, xpos,     ypos,     pal);
                put_tile8(layer, base + 1, xpos + 8, ypos,     pal);
                put_tile8(layer, base + 2, xpos,     ypos + 8, pal);
                put_tile8(layer, base + 3, xpos + 8, ypos + 8, pal);
            }
        }
        return;
    }

    // ------------------------------------------------------------- 8x8
    // ⚠️ il -0x0A e il +0x12 (in layer_yoff) NON sono aggiustamenti a occhio:
    // sono le costanti di cave_tile.cpp, cioe' la posizione del bordo visibile
    // rispetto all'origine della tilemap sull'hardware vero.
    int bx = (tilereg[layer][0] - 0x0A + layer_xoff) & 0x1FF;
    const int cx = (bx >> 3) << 2; bx &= 0x07;
    int by = (tilereg[layer][1] + layer_yoff) & 0x1FF;
    const int cy = (by >> 3) << 8; by &= 0x07;
    const int mx = (MZ_W >> 3) << 2;

    for (int y = 0; y < (31 << 8); y += (1 << 8)) {
        const int row = (cy + y) & (0x3F << 8);
        const int ypos = (y >> 5) - by;
        if (ypos <= -8 || ypos >= MZ_H) continue;
        for (int x = mx; x >= 0; x -= (1 << 2)) {
            const int col = (cx + x) & (0x3F << 2);
            const uint32_t t = (tr_w(map + 0x4000 + row + col) << 16) |
                                tr_w(map + 0x4002 + row + col);
            if ((int)(t >> 30) != prio) continue;
            const int xpos = (x << 1) - bx;
            if (xpos <= -8 || xpos >= MZ_W) continue;
            put_tile8(layer, t & 0x3FFFF, xpos, ypos, pal_base + ((t & pal_mask) >> pal_shift));
        }
    }
}

// ============================================================ sprite
// Trascrizione di CaveSpriteBuffer_ZoomB + CaveSpriteRender (cave_sprite.cpp).
// ⚠️ NON e' implementato lo Z-BUFFER di FBNeo: li' serve a impedire che uno
// sprite disegnato in una passata successiva copra uno gia' disegnato quando le
// passate si sovrappongono. Qui gli sprite si disegnano in ordine di lista
// dentro ogni gruppo di priorita', che e' il comportamento del pittore. Se si
// vedessero sprite che si coprono male, e' QUESTO il punto — non il blit.
struct MzSprite {
    int8_t   flip;          // bit0 = flip Y, bit1 = flip X
    uint8_t  prio;          // 0..3
    uint16_t palette;       // indice base nella palette
    int      x, y;
    int      xsize, ysize;  // in pixel, multipli di 16
    int      xzoom, yzoom;  // 8.8 (0x100 = 1:1)
    uint32_t address;
};
// ⚠️ ALLOCATA A RUNTIME, non statica: sono 32 KB (1024 sprite x 32 byte) e in
// .bss li toglierebbe a TUTTI gli altri giochi del binario per sempre — e'
// costato il PC Engine una volta ([[fm_c_lfo_pm_table_128kb_ram]]). Misurato:
// da statica il totale delle globali passava da 101.588 a 137.324 byte.
static MzSprite *spr_list = nullptr;
static int      spr_count = 0;

static void spr_buffer(void)
{
    const uint8_t *p = sprram + ((size_t)spr_bank << 14);
    spr_count = 0;
    if (!spr_list) return;
    for (int i = 0; i < 0x400; i++, p += 16) {
        const uint32_t w6 = tr_w(p + 12);
        const int xs = (int)((w6 >> 4) & 0x01F0);
        const int ys = (int)((w6 << 4) & 0x01F0);
        if (xs == 0 || ys == 0) continue;

        const uint32_t w2 = tr_w(p + 4);
        const int prio = (int)((w2 >> 4) & 3);
        const int x = (int)(tr_w(p + 0) & 0x03FF);
        const int y = (int)(tr_w(p + 2) & 0x03FF);
        const int xz = (int)tr_w(p + 8), yz = (int)tr_w(p + 10);

        // scarto rapido di cio' che e' fuori schermo (solo se non ingrandito)
        if (xz <= 0x100 && yz <= 0x100) {
            if (x >= MZ_W && x + xs <= 0x400) continue;
            if (y >= MZ_H && y + ys <= 0x400) continue;
        }

        MzSprite &s = spr_list[spr_count++];
        s.prio    = (uint8_t)prio;
        s.xzoom   = xz ? xz : 0x100;
        s.yzoom   = yz ? yz : 0x100;
        s.xsize   = xs;
        s.ysize   = ys;
        s.x       = x;
        s.y       = y;
        s.flip    = (int8_t)((w2 >> 2) & 3);
        s.palette = (uint16_t)(w2 & 0x3F00);
        s.address = tr_w(p + 6) | ((w2 & 3) << 16);
        if (spr_count >= 0x400) break;
    }
}

// Disegna uno sprite. Il percorso e' UNO SOLO, con il passo in virgola fissa
// 16.16: con zoom 0x100 il passo vale esattamente 1.0 e l'immagine e' identica
// al ramo "senza zoom" di FBNeo (che li tiene separati solo per velocita').
static void draw_sprite(const MzSprite &s)
{
    const uint8_t *data = sprrom + ((s.address << 8) & SPR_MASK);
    const uint16_t *pal = pal565 + s.palette;

    // ---- X
    int xpos = s.x;
    int xsize = (s.xsize * s.xzoom) >> 8;
    int xstep = 0x01000000 / s.xzoom;
    if (xsize < 1) { xsize = 1; xstep = 0x10000; }
    if (xstep > (s.xsize << 16)) xstep = s.xsize << 16;
    int xoff = xstep >> 1;
    if (s.flip & 2) {                       // flip X
        xpos += s.xsize - xsize;
        xoff = (s.xsize << 16) - xoff;
        xstep = -xstep;
    }
    if (xpos >= 0x200) xpos -= 0x400;
    if (xpos < 0) {
        if (xpos + xsize <= 0) return;
        const int d = -xpos;
        xoff += d * xstep;
        xsize -= d;
        xpos = 0;
    }
    if (xpos + xsize >= MZ_W) {
        if (xpos >= MZ_W) return;
        xsize = MZ_W - xpos;
    }

    // ---- Y
    int ypos = s.y;
    int ysize = (s.ysize * s.yzoom) >> 8;
    int ystep = 0x01000000 / s.yzoom;
    if (ysize < 1) { ysize = 1; ystep = 0x10000; }
    if (ystep > (s.ysize << 16)) ystep = s.ysize << 16;
    int yoff = ystep >> 1;
    if (s.flip & 1) {                       // flip Y
        ypos += s.ysize - ysize;
        yoff = (s.ysize << 16) - yoff;
        ystep = -ystep;
    }
    if (ypos >= 0x200) ypos -= 0x400;
    if (ypos < 0) {
        if (ypos + ysize <= 0) return;
        const int d = -ypos;
        yoff += d * ystep;
        ysize -= d;
        ypos = 0;
    }
    if (ypos + ysize >= MZ_H) {
        if (ypos >= MZ_H) return;
        ysize = MZ_H - ypos;
    }

    const int rowsize = s.xsize;            // byte per riga sorgente
    int yacc = yoff;
    for (int j = 0; j < ysize; j++, yacc += ystep) {
        int sy = yacc >> 16;
        if (sy < 0) sy = 0; else if (sy >= s.ysize) sy = s.ysize - 1;
        const uint8_t *src = data + (size_t)sy * rowsize;
        uint16_t *dst = fb + (size_t)(ypos + j) * MZ_W + xpos;
        int xacc = xoff;
        for (int i = 0; i < xsize; i++, xacc += xstep) {
            int sx = xacc >> 16;
            if (sx < 0) sx = 0; else if (sx >= s.xsize) sx = s.xsize - 1;
            const uint8_t pen = src[sx];
            if (pen) dst[i] = pal[pen];
        }
    }
}

static void draw_sprites(int lo, int hi)
{
    for (int i = 0; i < spr_count; i++) {
        const int p = spr_list[i].prio;
        if (p < lo || p > hi) continue;
        draw_sprite(spr_list[i]);
    }
}

// ============================================================ un quadro video
// DrvDraw + CaveTileRender(1) di d_mazinger.cpp / cave_tile.cpp:
// fondo = CavePalette[0x3F00], poi per ogni priorita' prima gli sprite e poi i
// layer, ordinati per il loro registro di priorita' (reg[2] & 3).
static void mz_render(void)
{
    const uint16_t bg = pal565[0x3F00];
    uint32_t *p32 = (uint32_t *)fb;
    const uint32_t bg32 = ((uint32_t)bg << 16) | bg;
    for (size_t i = 0; i < (size_t)MZ_W * MZ_H / 2; i++) p32[i] = bg32;

    const int layer_yoff = 0x12 - cave_yoffset;
    int lo = 0;
    for (int prio = 0; prio < 4; prio++) {
        draw_sprites(lo, prio);
        lo = prio + 1;
        for (int order = 0; order < 4; order++) {
            for (int layer = 0; layer < 2; layer++) {
                if (tilereg[layer][2] & 0x0010) continue;          // layer spento
                if ((tilereg[layer][2] & 3) != (uint32_t)order) continue;
                draw_layer(layer, prio, layer - cave_xoffset, layer_yoff);
            }
        }
    }
}

// ============================================================ EEPROM 93C46
// MAME cave_state::eeprom_w:  DI = bit 3, CS = bit 1, CLK = bit 2.
// FBNeo scrive EEPROMWrite(d & 0x04, d & 0x02, d & 0x08), cioe' gli stessi tre
// bit: le due fonti coincidono.
static inline void mz_eeprom_w(uint8_t d)
{
    ee93c46_write_lines(&eeprom, (d & 0x02) ? 1 : 0, (d & 0x04) ? 1 : 0, (d & 0x08) ? 1 : 0);
}

// ============================================================ suono (dal 68000)
static volatile uint8_t  snd_latch = 0;      // comando verso il Z80
static volatile uint8_t  snd_reply = 0;      // risposta del Z80
static volatile uint32_t snd_nmi_pending = 0;

// ============================================================ bus del 68000
static inline void irq_update(void)
{
    const bool pending = (irq_video == 0 || irq_sound == 0 || irq_unknown == 0);
    // ⭐ IRQ **di LIVELLO**: si tiene alzato finche' il gioco non lo scarica
    // leggendo i registri di causa. Vedi [[feedback_irq_di_livello_non_si_scarta]].
    m68k_set_irq(pending ? 1 : 0);
}

static uint32_t mz_rd16(uint32_t a)
{
    if (a < 0x080000)                    return (prg[a] << 8) | prg[a + 1];
    if (a >= 0xD00000 && a < 0xD80000)   { const uint32_t o = 0x80000 + (a - 0xD00000);
                                           return (prg[o] << 8) | prg[o + 1]; }
    if (a >= 0x100000 && a < 0x110000)   { const uint32_t o = a - 0x100000;
                                           return (ram01[o] << 8) | ram01[o + 1]; }
    if (a >= 0x200000 && a < 0x210000)   { const uint32_t o = a - 0x200000;
                                           return (sprram[o] << 8) | sprram[o + 1]; }
    if (a >= 0x400000 && a < 0x408000)   { const uint32_t o = 0x4000 + ((a - 0x400000) & 0x3FFF);
                                           return (tileram[1][o] << 8) | tileram[1][o + 1]; }
    if (a >= 0x500000 && a < 0x508000)   { const uint32_t o = 0x4000 + ((a - 0x500000) & 0x3FFF);
                                           return (tileram[0][o] << 8) | tileram[0][o + 1]; }
    if (a >= 0xC08000 && a < 0xC10000)   { const uint32_t o = pal_word(a) * 2;
                                           return (palsrc[o] << 8) | palsrc[o + 1]; }
    if (a >= 0x600000 && a < 0x600006)   return tilereg[1][(a - 0x600000) >> 1];
    if (a >= 0x700000 && a < 0x700006)   return tilereg[0][(a - 0x700000) >> 1];

    switch (a) {
    // registri di causa dell'interrupt: leggerli SCARICA la linea
    case 0x300000: case 0x300002: return (uint32_t)((irq_unknown << 1) | irq_video);
    case 0x300004: { const uint32_t v = (irq_unknown << 1) | irq_video;
                     irq_video = 1; irq_update(); return v; }
    case 0x300006: { const uint32_t v = (irq_unknown << 1) | irq_video;
                     irq_unknown = 1; irq_update(); return v; }
    case 0x30006E: return snd_reply;
    case 0x800000: return (uint32_t)(in_port[0] ^ 0xFFFF);
    // bit 11 = uscita della EEPROM
    case 0x800002: return (uint32_t)((in_port[1] ^ 0xF7FF) | (ee93c46_do(&eeprom) << 11));
    }
    return 0;
}

static void mz_wr16(uint32_t a, uint32_t v)
{
    if (a >= 0x100000 && a < 0x110000)   { const uint32_t o = a - 0x100000;
                                           ram01[o] = v >> 8; ram01[o + 1] = v; return; }
    if (a >= 0x200000 && a < 0x210000)   { const uint32_t o = a - 0x200000;
                                           sprram[o] = v >> 8; sprram[o + 1] = v; return; }
    if (a >= 0x400000 && a < 0x408000)   { const uint32_t o = 0x4000 + ((a - 0x400000) & 0x3FFF);
                                           tileram[1][o] = v >> 8; tileram[1][o + 1] = v; return; }
    if (a >= 0x500000 && a < 0x508000)   { const uint32_t o = 0x4000 + ((a - 0x500000) & 0x3FFF);
                                           tileram[0][o] = v >> 8; tileram[0][o + 1] = v; return; }
    if (a >= 0xC08000 && a < 0xC10000)   { const uint32_t e = pal_word(a);
                                           palsrc[e * 2] = v >> 8; palsrc[e * 2 + 1] = v;
                                           pal_touch(e); return; }
    if (a >= 0x600000 && a < 0x600006)   { tilereg[1][(a - 0x600000) >> 1] = (uint16_t)v; return; }
    if (a >= 0x700000 && a < 0x700006)   { tilereg[0][(a - 0x700000) >> 1] = (uint16_t)v; return; }

    // registri video 300000-30007f: il grosso non fa nulla (FBNeo li scarta
    // esplicitamente), contano questi.
    switch (a) {
    case 0x300000: cave_xoffset = (int)(int16_t)v; return;
    case 0x300002: cave_yoffset = (int)(int16_t)v; return;
    case 0x300008: spr_bank = v & 1; return;
    case 0x300068: wd_count = 0; return;        // calcio al watchdog
    case 0x30006E:
        snd_latch = (uint8_t)v;
        // ⭐ Il comando al Z80 arriva con un NMI. Il Z80 pero' gira sul TASK
        // AUDIO (core 0) e questo codice sta sul core 1: non si puo' farlo
        // avanzare da qui (FBNeo, che e' a un thread solo, fa ZetNmi() +
        // ZetRun(0x400) sul posto). Si lascia il compito in sospeso e lo
        // raccoglie il task audio, che lo controlla ogni 8 campioni = 0,25 ms.
        snd_nmi_pending++;
        return;
    case 0x900000: mz_eeprom_w((uint8_t)(v >> 8)); return;
    }
}

static unsigned int mz_r8(unsigned int a)
{
    if (a < 0x080000)                  return prg[a];
    if (a >= 0xD00000 && a < 0xD80000) return prg[0x80000 + (a - 0xD00000)];
    if (a >= 0x100000 && a < 0x110000) return ram01[a - 0x100000];
    if (a >= 0x200000 && a < 0x210000) return sprram[a - 0x200000];
    if (a == 0x800002) return (unsigned int)(((in_port[1] >> 8) ^ 0xF7) | (ee93c46_do(&eeprom) << 3));
    if (a == 0x800003) return (unsigned int)((in_port[1] & 0xFF) ^ 0xFF);
    { const unsigned int w = mz_rd16(a & ~1u); return (a & 1) ? (w & 0xFF) : (w >> 8); }
}
static unsigned int mz_r16(unsigned int a) { return mz_rd16(a); }
static unsigned int mz_r32(unsigned int a) { return (mz_rd16(a) << 16) | mz_rd16(a + 2); }

static void mz_w8(unsigned int a, unsigned int v)
{
    if (a >= 0x100000 && a < 0x110000) { ram01[a - 0x100000] = (uint8_t)v; return; }
    if (a >= 0x200000 && a < 0x210000) { sprram[a - 0x200000] = (uint8_t)v; return; }
    if (a == 0x900000)                 { mz_eeprom_w((uint8_t)v); return; }
    if (a == 0x30006E || a == 0x30006F) { snd_latch = (uint8_t)v; snd_nmi_pending++; return; }
    unsigned int w = mz_rd16(a & ~1u);
    w = (a & 1) ? ((w & 0xFF00) | (v & 0xFF)) : ((w & 0x00FF) | ((v & 0xFF) << 8));
    mz_wr16(a & ~1u, w);
}
static void mz_w16(unsigned int a, unsigned int v) { mz_wr16(a, v); }
static void mz_w32(unsigned int a, unsigned int v) { mz_wr16(a, v >> 16); mz_wr16(a + 2, v); }

// L'ACK non abbassa niente: la linea e' di LIVELLO e la scarica il gioco
// leggendo $300004/$300006. Abbassarla qui vorrebbe dire perdere interrupt.
static int mz_int_ack(int level) { (void)level; return M68K_INT_ACK_AUTOVECTOR; }

static const M68kBus MZ_BUS = { mz_r8, mz_r16, mz_r32, mz_w8, mz_w16, mz_w32, mz_int_ack };

// ============================================================ MSM6295
// Trascritto da strider.cpp (che a sua volta viene da okim6295.cpp di MAME).
// ⭐ QUI IN PIU': i **banchi**. La ROM dei campioni e' 512 KB ma il chip ne
// indirizza 256: due finestre da 128 KB scelte dalla porta $74 del Z80
// (msm6295_bank() di d_mazinger.cpp).
#define AUD_RATE      PCE_SAMPLERATE     // 32000, clock dell'I2S/ES8311
#define OKI_CLOCK     1056000            // MSM6295Init(0, 1056000/132, 1)
#define OKI_DIV       132                // pin 7 alto, fisso su questa scheda

static const int16_t OKI_STEPVAL[49] = {
      16,   17,   19,   21,   23,   25,   28,   31,   34,   37,   41,   45,
      50,   55,   60,   66,   73,   80,   88,   97,  107,  118,  130,  143,
     157,  173,  190,  209,  230,  253,  279,  307,  337,  371,  408,  449,
     494,  544,  598,  658,  724,  796,  876,  963, 1060, 1166, 1282, 1411,
    1552
};
static const int8_t OKI_INDEX_SHIFT[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };
static const uint8_t OKI_VOL[16] = {
    0x20, 0x16, 0x10, 0x0b, 0x08, 0x06, 0x04, 0x03,
    0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

struct OkiVoice {
    bool     playing;
    uint32_t base, sample, count;
    int      signalv, step, volume;
};
static OkiVoice oki_v[4];
static int      oki_command = -1;
static uint32_t oki_acc = 0, oki_step_fp = 0;
static int32_t  oki_last = 0;
static int      oki_bank1 = 0, oki_bank2 = 0;

// il chip vede 256 KB: 0x00000-0x1FFFF dal banco 1, 0x20000-0x3FFFF dal banco 2
static inline int oki_rom_byte(uint32_t a)
{
    if (!oki_rom) return 0;
    a &= 0x3FFFF;
    const uint32_t real = (a < 0x20000) ? ((uint32_t)oki_bank1 * 0x20000 + a)
                                        : ((uint32_t)oki_bank2 * 0x20000 + (a - 0x20000));
    return oki_rom[real & (OKI_ROM_SIZE - 1)];
}

static void oki_reset(void)
{
    memset(oki_v, 0, sizeof(oki_v));
    oki_command = -1;
    oki_acc = 0; oki_last = 0;
    oki_bank1 = oki_bank2 = 0;
    oki_step_fp = (uint32_t)((((uint64_t)(OKI_CLOCK / OKI_DIV)) << 16) / AUD_RATE);
}

static void oki_write(uint8_t data)
{
    if (oki_command != -1) {
        int voicemask = data >> 4;
        for (int v = 0; v < 4; v++, voicemask >>= 1) {
            if (!(voicemask & 1)) continue;
            OkiVoice &vo = oki_v[v];
            if (vo.playing) continue;
            const uint32_t b = (uint32_t)oki_command * 8;
            uint32_t start = ((uint32_t)oki_rom_byte(b + 0) << 16) |
                             ((uint32_t)oki_rom_byte(b + 1) << 8)  |
                              (uint32_t)oki_rom_byte(b + 2);
            uint32_t stop  = ((uint32_t)oki_rom_byte(b + 3) << 16) |
                             ((uint32_t)oki_rom_byte(b + 4) << 8)  |
                              (uint32_t)oki_rom_byte(b + 5);
            start &= 0x3ffff; stop &= 0x3ffff;
            if (start < stop) {
                vo.playing = true;
                vo.base = start; vo.sample = 0;
                vo.count = 2 * (stop - start + 1);
                vo.signalv = -2; vo.step = 0;
                vo.volume = OKI_VOL[data & 0x0f];
            }
        }
        oki_command = -1;
    } else if (data & 0x80) {
        oki_command = data & 0x7f;
    } else {
        int voicemask = data >> 3;
        for (int v = 0; v < 4; v++, voicemask >>= 1)
            if (voicemask & 1) oki_v[v].playing = false;
    }
}

static uint8_t oki_read(void)
{
    uint8_t r = 0xf0;
    for (int v = 0; v < 4; v++) if (oki_v[v].playing) r |= (uint8_t)(1 << v);
    return r;
}

static int32_t oki_clock_once(void)
{
    int32_t out = 0;
    for (int v = 0; v < 4; v++) {
        OkiVoice &vo = oki_v[v];
        if (!vo.playing) continue;
        const int nib = (oki_rom_byte(vo.base + vo.sample / 2) >>
                         (((vo.sample & 1) << 2) ^ 4)) & 0x0f;
        {
            const int sv = OKI_STEPVAL[vo.step];
            int delta = sv / 8;
            if (nib & 1) delta += sv / 4;
            if (nib & 2) delta += sv / 2;
            if (nib & 4) delta += sv;
            vo.signalv += (nib & 8) ? -delta : delta;
        }
        if (vo.signalv >  2047) vo.signalv =  2047;
        if (vo.signalv < -2048) vo.signalv = -2048;
        vo.step += OKI_INDEX_SHIFT[nib & 7];
        if (vo.step > 48) vo.step = 48;
        if (vo.step < 0)  vo.step = 0;
        out += vo.signalv * vo.volume / 2;
        if (++vo.sample >= vo.count) vo.playing = false;
    }
    return out;
}

static void oki_update(int32_t *dst, int n)
{
    for (int i = 0; i < n; i++) {
        oki_acc += oki_step_fp;
        while (oki_acc >= 0x10000) { oki_acc -= 0x10000; oki_last = oki_clock_once(); }
        dst[i] = oki_last;
    }
}

// ============================================================ YM2203 + SSG
// fm.c non emula la sezione SSG del YM2203: la delega alle callback. Questo
// AY-3-8910 e' lo stesso di gng.cpp / blktiger.cpp, copiato e non condiviso di
// proposito (quei due giochi sono chiusi e collaudati, non li tocco).
#define YM_CLOCK      4000000            // 4 MHz, come il Z80
#define SND_CPU_HZ    4000000
#define AUD_CHUNK     32                 // 1 ms: tiene bassa la latenza del NMI
#define SNDRAM_SIZE   0x1000             // c000-c7ff + f800-ffff

// Guadagni. MAME instrada la FM del YM2203 a 0.60 e i tre canali SSG a 0.20
// ciascuno, l'OKI a 2.00 (mazinger(machine_config)). Tenendo la FM a 1/2 di
// fondo scala: SSG = 1/3 della FM, OKI = 3,3 volte la FM. Il RAPPORTO fra i
// tre e' quello della scheda; il livello assoluto non e' mai stato ascoltato su
// questa scheda, quindi se risultasse basso si alza MZ_GAIN_NUM.
#define MZ_GAIN_NUM   1
#define MZ_GAIN_DEN   2
#define MZ_SSG_NUM    1
#define MZ_SSG_DEN    3
#define MZ_OKI_NUM    10
#define MZ_OKI_DEN    3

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
            A.lfsr = (A.lfsr >> 1) ^ ((A.lfsr & 1) ? 0x12000u : 0u);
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
        dst[i] += mix * MZ_SSG_NUM / MZ_SSG_DEN;
    }
}

static inline AY &ay_of(void *p) { return *(AY *)p; }
static void mz_ssg_set_clock(void *p, int c) { if (c > 0) ay_of(p).clock = (float)c; }
static void mz_ssg_write(void *p, int a, int d)
{
    AY &A = ay_of(p);
    if (a == 0) { A.latch = (uint8_t)(d & 0x0F); return; }
    ay_reg_write(A, A.latch, (uint8_t)d);
}
static int  mz_ssg_read(void *p)  { AY &A = ay_of(p); return A.reg[A.latch & 0x0F]; }
static void mz_ssg_reset(void *p) { ay_reset(ay_of(p)); }
static const ssg_callbacks mz_ssg_cb = {
    mz_ssg_set_clock, mz_ssg_write, mz_ssg_read, mz_ssg_reset
};

// ============================================================ Z80 sonoro
// mazingerZIn/ZOut di d_mazinger.cpp (il Z80 parla SOLO con le porte I/O):
//   IN  $30 = comando dal 68000     IN  $52 = stato del YM2203
//   OUT $00 = banco della ROM       OUT $10 = risposta al 68000
//   OUT $50/$51 = YM2203            OUT $70 = MSM6295   OUT $74 = banchi OKI
// Memoria: 0000-3fff ROM fissa · 4000-7fff ROM bancata (8 banchi da 16 KB)
//          c000-c7ff RAM · f800-ffff RAM
static Z80      sndcpu;
static uint8_t *sndram = nullptr;
static void    *ym = nullptr;
static int      snd_bank = 0;
static bool     audio_ok = false;
static bool     ym_irq_seen = false;
static int32_t *ym_buf = nullptr, *oki_buf = nullptr;
static int16_t *aud_out = nullptr;

// ⭐ STRUMENTO DI MISURA PERMANENTE (20 byte e una compare): il TEMPO della
// musica lo detta il timer del YM2203, e questi sono i tre numeri che servono
// per giudicarlo senza flashare — quante volte l'IRQ e' stato consegnato,
// quanti comandi sono arrivati dal 68000, e con che periodo il driver ha
// programmato i timer. Vedi [[feedback_no_debug_static_only]]: uno strumento
// messo una volta, non un ciclo di flash diagnostici.
static uint32_t mz_irq_n = 0, mz_nmi_n = 0, mz_tset_n = 0, mz_tclr_n = 0;
static uint8_t  mz_ym_addr = 0;
static uint8_t  mz_ym_treg[4] = { 0, 0, 0, 0 };   // registri 0x24..0x27
static uint8_t  mz_ym_pres = 0;                   // ultimo 0x2D/0x2E/0x2F indirizzato
static uint32_t mz_ym_pres_n = 0;                 // quante volte

// ============================================================================
// ⛔⛔⛔ I TIMER DEL YM2203 LI FACCIAMO NOI, NON fm.c.
//
// Il tempo della musica lo detta l'IRQ del timer del chip. Il timer INTERNO di
// fm.c (macro INTERNAL_TIMER_A/B, attive perche' passiamo timer_handler = NULL)
// **non e' una base dei tempi utilizzabile**: carica il contatore con
// `TAC = 1024 - TA` e a ogni campione gli sottrae `freqbase * 4096`, che con
// clock 4 MHz e 32 kHz vale **7111** contro un contatore che parte da 926.
// Cioe' il timer trabocca a OGNI CAMPIONE e il flag di stato resta sempre alzato.
// MISURATO col banco `mk_ymtimer.py` (chip da solo, niente gioco):
//     Timer A 1000/s e Timer B 1000/s = una volta per ogni lettura, contro i
//     60,0 e 65,5 Hz dell'hardware. Nel gioco l'IRQ arrivava **~380 volte al
//     secondo invece di ~125**: musica a piu' del triplo della velocita'.
// ⚠️ Non e' una nostra copia sbagliata: il fm.c di VGMPlay ha le stesse righe
// (verificato sul sorgente). MAME non ci casca perche' usa SEMPRE il timer
// ESTERNO (timer_handler non nullo) e i tempi li calcola il suo scheduler.
//
// ✅ Cura: le due formule del YM2203, che sono quelle di MAME:
//     Timer A = 72   * (1024 - NA) / clock        (NA = 10 bit, reg 0x24/0x25)
//     Timer B = 1152 * (256  - NB) / clock        (NB = 8 bit,  reg 0x26)
// contate in CAMPIONI (il task audio e' a 32 kHz reali), con i bit di
// abilitazione/azzeramento del registro 0x27. Lo stato che legge il driver
// (porta $52) e' il NOSTRO, cosi' il gioco vede flag coerenti coi suoi timer.
// ⛔ fm.c NON si tocca: e' condiviso con GnG, Black Tiger e Bubble Bobble, che
// sono chiusi e collaudati ([[feedback_porta_non_riprogettare]]).
// ============================================================================
static uint8_t  ym_mode = 0;                 // registro 0x27
static uint16_t ym_ta = 0;                   // 10 bit
static uint8_t  ym_tb = 0;
static uint8_t  ym_tflag = 0;                // bit0 = timer A, bit1 = timer B
static uint32_t ym_ta_acc = 0, ym_tb_acc = 0;   // campioni in virgola fissa 16.16

static inline uint32_t ym_ta_period_fp(void)
{ return (uint32_t)((((uint64_t)72 * (1024 - ym_ta) * AUD_RATE) << 16) / YM_CLOCK); }
static inline uint32_t ym_tb_period_fp(void)
{ return (uint32_t)((((uint64_t)1152 * (256 - ym_tb) * AUD_RATE) << 16) / YM_CLOCK); }

static void ym_timers_advance(int samples)
{
    const uint32_t d = (uint32_t)samples << 16;
    if (ym_mode & 0x01) {                    // timer A in marcia
        const uint32_t p = ym_ta_period_fp();
        ym_ta_acc += d;
        while (p && ym_ta_acc >= p) { ym_ta_acc -= p; if (ym_mode & 0x04) { ym_tflag |= 1; mz_tset_n++; } }
    }
    if (ym_mode & 0x02) {                    // timer B in marcia
        const uint32_t p = ym_tb_period_fp();
        ym_tb_acc += d;
        while (p && ym_tb_acc >= p) { ym_tb_acc -= p; if (ym_mode & 0x08) { ym_tflag |= 2; mz_tset_n++; } }
    }
}

static void ym_timer_reg_write(uint8_t addr, uint8_t v)
{
    switch (addr) {
    case 0x24: ym_ta = (uint16_t)((ym_ta & 0x0003) | ((uint16_t)v << 2)); break;
    case 0x25: ym_ta = (uint16_t)((ym_ta & 0x03FC) | (v & 3)); break;
    case 0x26: ym_tb = v; break;
    case 0x27:
        if (v & 0x10) { ym_tflag &= (uint8_t)~1; mz_tclr_n++; }   // azzera il flag di A
        if (v & 0x20) { ym_tflag &= (uint8_t)~2; mz_tclr_n++; }   // azzera il flag di B
        if (!(ym_mode & 0x01) && (v & 0x01)) ym_ta_acc = 0;   // partenza di A
        if (!(ym_mode & 0x02) && (v & 0x02)) ym_tb_acc = 0;   // partenza di B
        ym_mode = v;
        break;
    }
}

static uint8_t mz_z80_rd(uint16_t a)
{
    if (a < 0x4000) return snd_rom[a];
    if (a < 0x8000) return snd_rom[(snd_bank * 0x4000 + (a - 0x4000)) & (SND_ROM_SIZE - 1)];
    if (a >= 0xC000 && a < 0xC800) return sndram[a - 0xC000];
    if (a >= 0xF800)               return sndram[0x800 + (a - 0xF800)];
    return 0xFF;
}

static void mz_z80_wr(uint16_t a, uint8_t v)
{
    if (a >= 0xC000 && a < 0xC800) { sndram[a - 0xC000] = v; return; }
    if (a >= 0xF800)               { sndram[0x800 + (a - 0xF800)] = v; return; }
}

static uint8_t mz_z80_in(uint16_t p)
{
    switch (p & 0xFF) {
    case 0x30: return snd_latch;
    // ⭐ Lo stato che vede il driver e' il NOSTRO: i flag dei timer li teniamo
    // noi (vedi il blocco sui timer del YM2203), del chip si tiene solo il bit
    // 7 di BUSY, che e' l'unico che fm.c calcola in modo sensato.
    case 0x52: return (uint8_t)((ym ? (ym2203_read(ym, 0) & 0x80) : 0) | ym_tflag);
    }
    return 0;
}

static void mz_z80_out(uint16_t p, uint8_t v)
{
    switch (p & 0xFF) {
    case 0x00: snd_bank = v & 0x07; return;
    case 0x10: snd_reply = v; return;
    case 0x50: mz_ym_addr = v;
               // 0x2D/0x2E/0x2F non sono registri: INDIRIZZARLI cambia il
               // PRESCALER del chip (/6 di default, /3, /2) e quindi il periodo
               // dei timer, cioe' il TEMPO DELLA MUSICA.
               if (v >= 0x2D && v <= 0x2F) { mz_ym_pres = v; mz_ym_pres_n++; }
               if (ym) ym2203_write(ym, 0, v); return;
    case 0x51: if (mz_ym_addr >= 0x24 && mz_ym_addr <= 0x27) {
                   mz_ym_treg[mz_ym_addr - 0x24] = v;
                   ym_timer_reg_write(mz_ym_addr, v);   // i timer li teniamo noi
               }
               if (ym) ym2203_write(ym, 1, v); return;
    case 0x70: oki_write(v); return;
    case 0x74: oki_bank1 = (v >> 0) & 3; oki_bank2 = (v >> 4) & 3; return;
    }
}

static const Z80Bus mz_snd_bus = { mz_z80_rd, mz_z80_wr, mz_z80_in, mz_z80_out, mz_z80_rd };

static void mz_audio_init(void)
{
    ym_buf  = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_INTERNAL);
    oki_buf = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_INTERNAL);
    aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!ym_buf || !oki_buf || !aud_out) return;

    ay_reset(ay);
    // ⚠️ TimerHandler = NULL obbligatorio: le macro INTERNAL_TIMER_A/B di fm.c
    // fanno avanzare il timer SOLO se timer_handler == NULL
    // ([[feedback_fm_internal_timer_null_handler]]). IRQHandler = NULL perche'
    // per lo YM2203 fm.c non chiama MAI la callback (irqmask resta 0,
    // [[fm_c_ym2203_irqmask_mai_impostata]]): la linea si legge dallo STATO.
    ym = ym2203_init(&ay, YM_CLOCK, AUD_RATE, nullptr, nullptr, &mz_ssg_cb);
    if (!ym) return;
    ym2203_reset_chip(ym);
    oki_reset();

    z80_bus_set(&mz_snd_bus);
    ResetZ80(&sndcpu);
    sndcpu.IRequest = INT_NONE;
    sndcpu.IAutoReset = 1;
    sndcpu.TrapBadOps = 0;

    audio_pce_begin();
    audio_ok = true;
}

// UN BLOCCO di AUD_CHUNK campioni: fa avanzare il Z80 e i due chip e lo manda
// all'I2S. ⭐ E' una funzione a se' e non il corpo del task perche' l'harness
// del PC chiama QUESTA — cosi' il suono che si ascolta offline viene dallo
// stesso codice che gira sul device ([[feedback_verify_against_source_not_copy]]).
static uint32_t aud_acc = 0, aud_nmi_done = 0, aud_respiro = 0, aud_reset_done = 0;

static void mz_audio_chunk(void)
{
    // il reset da watchdog lo chiede il core 1: il Z80 e i chip li rimette a
    // posto QUESTA funzione, che gira sul task audio — l'unico che li fa
    // avanzare (resettarli dall'altro core sarebbe una corsa).
    if (snd_reset_req != aud_reset_done) {
        aud_reset_done = snd_reset_req;
        ResetZ80(&sndcpu);
        sndcpu.IRequest = INT_NONE; sndcpu.IAutoReset = 1; sndcpu.TrapBadOps = 0;
        if (ym) ym2203_reset_chip(ym);
        oki_reset();
        snd_bank = 0;
        ym_irq_seen = false;
        ym_mode = 0; ym_tflag = 0; ym_ta_acc = ym_tb_acc = 0;
        aud_acc = 0;
    }

    for (int s = 0; s < AUD_CHUNK; s += 8) {
        // il comando dal 68000 arriva come NMI: si serve appena visto
        const uint32_t np = snd_nmi_pending;
        if (np != aud_nmi_done) { aud_nmi_done = np; IntZ80(&sndcpu, INT_NMI); mz_nmi_n++; }

        // ⭐ i timer avanzano PRIMA della fetta di CPU: e' il loro traboccare a
        // dare il tempo alla musica, e vanno visti nell'istante giusto.
        ym_timers_advance(8);

        aud_acc += (uint32_t)(((uint64_t)SND_CPU_HZ << 16) / AUD_RATE) * 8;
        const int cyc = (int)(aud_acc >> 16);
        aud_acc &= 0xFFFF;
        ExecZ80(&sndcpu, cyc);

        // IRQ del YM2203 verso il Z80. Sui nostri flag, non su quelli di fm.c
        // (che sono sempre alzati: vedi il blocco sui timer). Si consegna sul
        // FRONTE: la linea vera resterebbe alta, ma il gestore del driver
        // azzera i flag scrivendo 0x27, quindi il conto torna e non si
        // generano raffiche.
        if (ym_tflag) {
            if (!ym_irq_seen && (sndcpu.IFF & IFF_1)) {
                IntZ80(&sndcpu, INT_RST38);
                ym_irq_seen = true;
                mz_irq_n++;
            }
        } else ym_irq_seen = false;
    }

    // ⚠️ DUE puntatori, non uno: ym2203_update_one scrive buffer[0] E
    // buffer[1] anche se il chip e' mono ([[fm_c_update_one_two_buffers]]).
    memset(ym_buf, 0, sizeof(int32_t) * AUD_CHUNK);
    int32_t *b[2] = { ym_buf, ym_buf };
    if (ym) ym2203_update_one(ym, (FMSAMPLE **)b, AUD_CHUNK);
    ay_render_add(ay, ym_buf, AUD_CHUNK);
    oki_update(oki_buf, AUD_CHUNK);

    for (int i = 0; i < AUD_CHUNK; i++) {
        int32_t v = ym_buf[i] * MZ_GAIN_NUM / MZ_GAIN_DEN
                  + oki_buf[i] * MZ_OKI_NUM / MZ_OKI_DEN;
        if (v >  32767) v =  32767;
        else if (v < -32768) v = -32768;
        aud_out[i * 2] = aud_out[i * 2 + 1] = (int16_t)v;   // mono -> stereo
    }
    audio_pce_write(aud_out, AUD_CHUNK);
    // rete di sicurezza: se l'audio va in ritardo la write smette di bloccare e
    // questo task affamerebbe l'idle -> watchdog
    // ([[feedback_task_audio_indietro_watchdog]]).
    if ((++aud_respiro & 31) == 0) vTaskDelay(1);
}

// Task audio sul CORE 0 (l'emulazione sta sul core 1): audio_pce_write e'
// BLOCCANTE, quindi sono i 32.000 campioni al secondo a dare il tempo al Z80 e
// ai chip — non il video.
static void mz_audio_task(void *arg)
{
    (void)arg;
    for (;;) {
        if (!audio_ok) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }
        mz_audio_chunk();
    }
}

// ============================================================ barra del volume
// ⛔⛔ SU UN GIOCO RUOTATO «IN ALTO SUL DISPLAY» NON E' «IN ALTO IN fb».
// Col monitor girato di 90 gradi antiorari il giocatore vede:
//     schermo(px, py) = pannello(fx = LCD_H_RES - 1 - py,  fy = px)
// cioe' la sua riga in ALTO e' la COLONNA a fx massimo, e il suo asse
// orizzontale corre lungo fy. Una barra ORIZZONTALE in alto per lui e' quindi
// una **striscia VERTICALE al bordo destro** del framebuffer del pannello.
// E' la stessa relazione gia' verificata sul cabinato con Raiden.
//
// ⭐ DOVE C'E' POSTO, e qui e' diverso da Raiden. Con 792x600 il gioco occupa
// TUTTE le righe (fy 0..599, perche' MZ_OY = 0) e lascia libere solo le due
// bande in fx: 0..115 e 908..1023. Quella a fx alto e' l'ALTO del giocatore,
// ed e' li' che va la barra. ⚠️ Su Raiden le bande stanno dall'altra parte:
// **la geometria si ricava da MZ_OX/MZ_OY di QUESTO gioco, non si copia.**
//
// ⭐ Le MISURE invece si copiano apposta, identiche a Raiden (margine 16,
// spessore 24, lunghezza 525): l'uniformita' fra i giochi e' esattamente il
// requisito, e sono pixel di SCHERMO — misurarle in pixel di GIOCO e' l'errore
// gia' pagato sui player autonomi dello SPINNERINO
// ([[feedback_barra_volume_player_autonomi]]).
//
// ⚠️ Si ridisegna SOLO quando cambia qualcosa: la banda non la tocca nessun
// altro, quindi fra un aggiornamento e l'altro resta com'e'. Senza questo
// controllo sarebbero 1,2 MB di cache da sincronizzare a ogni quadro per una
// barra ferma.
// ⭐ Funziona anche col ripiego software: `mz_flush()` ridisegna solo il
// rettangolo del gioco, e la banda resta intatta in entrambi i casi.
static void mz_vol_bar_pannello(void)
{
    static int ultimo = -2;                    // -1 = spenta, >=0 = riempimento
    const bool acceso = bt_vol_mode();
    const int  fill = acceso ? bt_vol_pct() : -1;
    if (fill == ultimo) return;                // niente e' cambiato: non si tocca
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
            uint16_t c = 0x0000;               // spenta: si cancella con nero
            if (acceso) {
                const bool bordo = (t < 2 || t >= SPES - 2 || i < 2 || i >= LUNG - 2);
                c = bordo ? 0xFFFF : (i < riemp ? 0x07E0 : 0x2104);
            }
            riga[fx0 + t] = c;
        }
    }
    // il pannello legge in DMA: senza questa la barra puo' non comparire
    esp_cache_msync(p + (size_t)fy0 * LCD_H_RES,
                    (size_t)LUNG * LCD_H_RES * 2, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
}

// ============================================================ scala + blit
// ⭐ La ROTAZIONE la fa il PPA insieme alla scala, in un'operazione sola: il
// quadro esce 384x240 e sul pannello va 450x600.
static void mz_scale(void)
{
#if MZ_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};      // ⚠️ SEMPRE azzerata: con
                                            // rotation_angle sporco il driver fa abort()
        op.in.buffer          = fb;
        op.in.pic_w           = MZ_W; op.in.pic_h   = MZ_H;
        op.in.block_w         = MZ_W; op.in.block_h = MZ_H;
        op.in.block_offset_x  = 0;    op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? MZ_OX : 0;
        op.out.block_offset_y = direct ? MZ_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = MZ_ROT_PPA;
        // ⚠️ La scala si applica PRIMA della rotazione (ppa_srm.c), quindi i
        // fattori sono sempre nel verso del GIOCO. Con la rotazione a 270 gradi
        // gli assi si scambiano e vanno incrociati; senza rotazione no.
#if MZ_PANNELLO_GIRATO
        op.scale_x            = (float)GW / (float)MZ_W;    // 2,0625 = 33/16
        op.scale_y            = (float)GH / (float)MZ_H;    // 2,5    = 40/16
#else
        op.scale_x            = (float)GH / (float)MZ_W;    // 1,5625 = 25/16
        op.scale_y            = (float)GW / (float)MZ_H;    // 1,875  = 30/16
#endif
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) { ppa_direct = direct; return; }
        ppa_ok = false;
    }
#endif
    // ⚠️ Il ripiego software DEVE fare la stessa trasformazione del PPA. La
    // geometria e' scritta in DUE posti (la costante MZ_ROT_PPA e questo ciclo):
    // cambiarne uno solo non da' nessun errore e produce un difetto che si vede
    // SOLO quando il PPA fallisce, cioe' quasi mai e mesi dopo
    // ([[feedback_costante_del_primo_caso]]).
    ppa_direct = false;
    if (!gamebuf) return;
#if MZ_PANNELLO_GIRATO
    // ⚠️ rotazione di 180 come MZ_ROT_PPA (NON "nessuna rotazione"): il quadro
    // resta orizzontale ma capovolto.
    // schermo(dx,dy) = gioco(383 - dx*, 239 - dy*)
    const uint32_t xstep = ((uint32_t)MZ_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)MZ_H << 16) / GH;
    for (int dy = 0; dy < GH; dy++) {
        const uint32_t gy = MZ_H - 1 - (((uint32_t)dy * ystep) >> 16);
        const uint16_t *src = fb + (size_t)gy * MZ_W;
        uint16_t *dst = gamebuf + (size_t)dy * GW;
        uint32_t ux = 0;
        for (int dx = 0; dx < GW; dx++) {
            dst[dx] = src[MZ_W - 1 - (ux >> 16)];
            ux += xstep;
        }
    }
#else
    // stessa rotazione del PPA: schermo(dx,dy) = gioco(dy*, 239-dx*)
    const uint32_t xstep = ((uint32_t)MZ_H << 16) / GW;   // colonna schermo -> y gioco
    const uint32_t ystep = ((uint32_t)MZ_W << 16) / GH;   // riga schermo    -> x gioco
    for (int dy = 0; dy < GH; dy++) {
        const uint32_t gx = ((uint32_t)dy * ystep) >> 16;
        uint16_t *dst = gamebuf + (size_t)dy * GW;
        uint32_t uy = 0;
        for (int dx = 0; dx < GW; dx++) {
            const uint32_t gy = MZ_H - 1 - (uy >> 16);
            dst[dx] = fb[(size_t)gy * MZ_W + gx];
            uy += xstep;
        }
    }
#endif
}

static void mz_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(MZ_OX, MZ_OY, MZ_OX + GW, MZ_OY + GH, gamebuf);
}

// ============================================================ testo/errori
static void mz_text_direct(int x, int y, const char *s, uint16_t fg, int SC)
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

static void mz_fatal(const char *msg)
{
    lcd.clear_fb_black();
    mz_text_direct(60, 200, TR("MAZINGER Z - ERRORE", "MAZINGER Z - ERROR"), 0xF800, 4);
    mz_text_direct(60, 280, msg, 0xFFFF, 2);
    mz_text_direct(60, 340, TR("Lanciare romconv_mazinger.py e copiare", "Run romconv_mazinger.py and copy"), 0x8C51, 2);
    mz_text_direct(60, 370, TR("la cartella mazinger in /mazinger/ sulla SD.", "the mazinger folder to /mazinger/ on the SD."), 0x8C51, 2);
    mz_text_direct(60, 430, TR("FIRE = torna al menu", "FIRE = back to menu"), 0xFFE0, 2);
    uint8_t prev = bt_get_buttons();
    for (;;) {
        const uint8_t b = bt_get_buttons(), e = b & ~prev; prev = b;
        if (e & (B_FIRE | B_START)) break;
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    esp_restart();
}

// ============================================================ caricamento
// Le due espansioni che il firmware fa UNA VOLTA (d_mazinger.cpp, LoadRoms):
//   NibbleSwap1 (sprite): byte b -> (b & 15), (b >> 4)
//   NibbleSwap2 (tile)  : byte b -> (b >> 4), (b & 15)      ordine INVERTITO
// Si lavora **all'indietro sullo stesso buffer**, come FBNeo: cosi' non serve
// una seconda copia da 8 MB.
static void nibble_expand(uint8_t *buf, size_t packed_len, bool low_first)
{
    const uint8_t *src = buf + packed_len - 1;
    uint8_t *dst = buf + ((packed_len - 1) << 1);
    for (size_t i = 0; i < packed_len; i++, src--, dst -= 2) {
        const uint8_t b = *src;
        if (low_first) { dst[0] = b & 15; dst[1] = b >> 4; }
        else           { dst[0] = b >> 4; dst[1] = b & 15; }
        if ((i & 0x3FFFF) == 0) vTaskDelay(1);   // respiro: sono milioni di giri
    }
}

// bitmap "tile tutto trasparente" (CaveTileAttrib di cave_tile.cpp, ma a bit)
static void build_blank(int layer, uint32_t ntiles)
{
    uint8_t *bm = tileblank[layer];
    if (!bm) return;
    const uint8_t *rom = tilerom[layer];
    memset(bm, 0, (ntiles + 7) / 8);
    for (uint32_t t = 0; t < ntiles; t++) {
        const uint8_t *p = rom + ((size_t)t << 6);
        bool vuoto = true;
        for (int i = 0; i < 64; i++) if (p[i]) { vuoto = false; break; }
        if (vuoto) bm[t >> 3] |= (uint8_t)(1 << (t & 7));
        if ((t & 0x1FFF) == 0) vTaskDelay(1);
    }
}

static bool mz_load(char *err, size_t errlen)
{
    if (!sd_mount_ready()) { snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED")); return false; }

    prg = (uint8_t *)heap_caps_malloc(PRG_SIZE, MALLOC_CAP_SPIRAM);
    if (!prg) { snprintf(err, errlen, TR("PSRAM ESAURITA (code)", "PSRAM FULL (code)")); return false; }
    memset(prg, 0xFF, PRG_SIZE);
    if (sd_read_exact("/sdcard/mazinger/code.bin", prg, PRG_SIZE) != PRG_SIZE) {
        snprintf(err, errlen, TR("MANCA/ERRATO /mazinger/code.bin", "MISSING/BAD /mazinger/code.bin")); return false;
    }

    snd_rom = (uint8_t *)heap_caps_calloc(1, SND_ROM_SIZE, MALLOC_CAP_SPIRAM);
    if (!snd_rom) { snprintf(err, errlen, TR("PSRAM ESAURITA (snd)", "PSRAM FULL (snd)")); return false; }
    if (sd_read_exact("/sdcard/mazinger/snd.bin", snd_rom, SND_ROM_SIZE) != SND_ROM_SIZE) {
        snprintf(err, errlen, TR("MANCA/ERRATO /mazinger/snd.bin", "MISSING/BAD /mazinger/snd.bin")); return false;
    }

    oki_rom = (uint8_t *)heap_caps_calloc(1, OKI_ROM_SIZE, MALLOC_CAP_SPIRAM);
    if (!oki_rom) { snprintf(err, errlen, TR("PSRAM ESAURITA (oki)", "PSRAM FULL (oki)")); return false; }
    if (sd_read_exact("/sdcard/mazinger/oki.bin", oki_rom, OKI_ROM_SIZE) != OKI_ROM_SIZE) {
        snprintf(err, errlen, TR("MANCA/ERRATO /mazinger/oki.bin", "MISSING/BAD /mazinger/oki.bin")); return false;
    }

    // sprite: 4 MB dalla SD -> 8 MB espansi
    sprrom = (uint8_t *)heap_caps_malloc(SPR_ROM_SIZE, MALLOC_CAP_SPIRAM);
    if (!sprrom) { snprintf(err, errlen, TR("PSRAM ESAURITA (sprite)", "PSRAM FULL (sprite)")); return false; }
    memset(sprrom, 0, SPR_ROM_SIZE);
    if (sd_read_exact("/sdcard/mazinger/spr.bin", sprrom, SPR_ROM_SIZE / 2) != SPR_ROM_SIZE / 2) {
        snprintf(err, errlen, TR("MANCA/ERRATO /mazinger/spr.bin", "MISSING/BAD /mazinger/spr.bin")); return false;
    }
    nibble_expand(sprrom, SPR_ROM_SIZE / 2, true);

    // layer 0: 2 MB dalla SD -> 4 MB espansi
    tilerom[0] = (uint8_t *)heap_caps_malloc(L0_ROM_SIZE, MALLOC_CAP_SPIRAM);
    if (!tilerom[0]) { snprintf(err, errlen, TR("PSRAM ESAURITA (layer 0)", "PSRAM FULL (layer 0)")); return false; }
    memset(tilerom[0], 0, L0_ROM_SIZE);
    if (sd_read_exact("/sdcard/mazinger/l0.bin", tilerom[0], L0_ROM_SIZE / 2) != L0_ROM_SIZE / 2) {
        snprintf(err, errlen, TR("MANCA/ERRATO /mazinger/l0.bin", "MISSING/BAD /mazinger/l0.bin")); return false;
    }
    nibble_expand(tilerom[0], L0_ROM_SIZE / 2, false);

    // layer 1: 2 MB gia' rimpaccati dal converter, il resto del buffer a zero
    tilerom[1] = (uint8_t *)heap_caps_calloc(1, L1_ROM_SIZE, MALLOC_CAP_SPIRAM);
    if (!tilerom[1]) { snprintf(err, errlen, TR("PSRAM ESAURITA (layer 1)", "PSRAM FULL (layer 1)")); return false; }
    if (sd_read_exact("/sdcard/mazinger/l1.bin", tilerom[1], L1_ROM_SIZE / 2) != L1_ROM_SIZE / 2) {
        snprintf(err, errlen, TR("MANCA/ERRATO /mazinger/l1.bin", "MISSING/BAD /mazinger/l1.bin")); return false;
    }

    // EEPROM di fabbrica: senza, il gioco non trova le sue impostazioni
    uint8_t nv[0x80];
    if (sd_read_exact("/sdcard/mazinger/eeprom.bin", nv, sizeof(nv)) != sizeof(nv)) {
        snprintf(err, errlen, TR("MANCA/ERRATO /mazinger/eeprom.bin", "MISSING/BAD /mazinger/eeprom.bin")); return false;
    }
    ee93c46_reset(&eeprom, 0);
    for (int i = 0; i < 64; i++)                       // big-endian, come il file
        eeprom.mem[i] = (uint16_t)((nv[i * 2] << 8) | nv[i * 2 + 1]);

    tileblank[0] = (uint8_t *)heap_caps_calloc(1, TILES_L0 / 8, MALLOC_CAP_SPIRAM);
    tileblank[1] = (uint8_t *)heap_caps_calloc(1, TILES_L1 / 8, MALLOC_CAP_SPIRAM);
    build_blank(0, TILES_L0);
    build_blank(1, TILES_L1);
    return true;
}

static bool mz_alloc(char *err, size_t errlen)
{
    // work RAM del 68000 e LUT della palette: piccole e caldissime -> INTERNA.
    if (!ram01)  ram01  = (uint8_t *)heap_caps_calloc(1, RAM_SIZE, MALLOC_CAP_INTERNAL);
    if (!pal565) pal565 = (uint16_t *)heap_caps_calloc(PAL_LUT_N, 2, MALLOC_CAP_INTERNAL);
    if (!sndram) sndram = (uint8_t *)heap_caps_calloc(1, SNDRAM_SIZE, MALLOC_CAP_INTERNAL);
    if (!ram01 || !pal565 || !sndram) { snprintf(err, errlen, TR("RAM INTERNA ESAURITA", "INTERNAL RAM FULL")); return false; }
    // lista sprite: 32 KB, letta 4 volte per quadro (una per priorita'). Si
    // chiede l'interna, ma con la PSRAM come ripiego: non e' un dato caldissimo.
    if (!spr_list) spr_list = (MzSprite *)heap_caps_calloc(0x400, sizeof(MzSprite), MALLOC_CAP_INTERNAL);
    if (!spr_list) spr_list = (MzSprite *)heap_caps_calloc(0x400, sizeof(MzSprite), MALLOC_CAP_SPIRAM);
    if (!spr_list) { snprintf(err, errlen, TR("MEMORIA ESAURITA (lista sprite)", "OUT OF MEMORY (lista sprite)")); return false; }

    if (!sprram)     sprram     = (uint8_t *)heap_caps_calloc(1, SPRRAM_SIZE, MALLOC_CAP_SPIRAM);
    if (!tileram[0]) tileram[0] = (uint8_t *)heap_caps_calloc(1, TILERAM_SIZE, MALLOC_CAP_SPIRAM);
    if (!tileram[1]) tileram[1] = (uint8_t *)heap_caps_calloc(1, TILERAM_SIZE, MALLOC_CAP_SPIRAM);
    if (!palsrc)     palsrc     = (uint8_t *)heap_caps_calloc(1, PALSRC_SIZE, MALLOC_CAP_SPIRAM);
    if (!sprram || !tileram[0] || !tileram[1] || !palsrc) {
        snprintf(err, errlen, TR("PSRAM ESAURITA (RAM video)", "PSRAM FULL (video RAM)")); return false;
    }

    if (!m68k_jump) m68k_jump = heap_caps_calloc(1, M68K_JUMP_SIZE, MALLOC_CAP_SPIRAM);
    if (!m68k_cyc)  m68k_cyc  = heap_caps_calloc(1, M68K_CYC_SIZE,  MALLOC_CAP_SPIRAM);
    if (!m68k_jump || !m68k_cyc) { snprintf(err, errlen, TR("PSRAM ESAURITA (tabelle 68000)", "PSRAM FULL (68000 tables)")); return false; }
    return true;
}

// ============================================================ input
// mazingerInputList: bit 0 SU, 1 GIU', 2 SINISTRA, 3 DESTRA, 4/5/6 pulsanti,
// 7 START, 8 GETTONE, 9 diagnostica. Attivi ALTI (il bus li inverte).
// ⚠️ Il mobile ha DUE pulsanti: qui BUTTON1 = colpo, BUTTON2 = salto/scudo.
// Il terzo esiste nella porta ma resta a riposo.
static void mz_read_inputs(void)
{
    const uint8_t b = bt_get_buttons();
    uint16_t p1 = 0;
    if (b & B_UP)    p1 |= 0x0001;
    if (b & B_DOWN)  p1 |= 0x0002;
    if (b & B_LEFT)  p1 |= 0x0004;
    if (b & B_RIGHT) p1 |= 0x0008;
    if (b & B_FIRE)  p1 |= 0x0010;
    if (b & B_EXTRA) p1 |= 0x0020;
    if (b & B_START) p1 |= 0x0080;
    if (b & B_COIN)  p1 |= 0x0100;
    // niente direzioni opposte insieme (CaveClearOpposites)
    if ((p1 & 0x0003) == 0x0003) p1 &= ~0x0003;
    if ((p1 & 0x000C) == 0x000C) p1 &= ~0x000C;
    in_port[0] = p1;
    in_port[1] = 0;                  // giocatore 2 non collegato
}

// ============================================================ esecuzione CPU
// DrvDoReset(0) di d_mazinger.cpp: si rimettono a posto CPU, chip e stato degli
// interrupt, **senza toccare la RAM** (vedi la nota sul watchdog piu' sopra).
static void mz_soft_reset(void)
{
    m68k_pulse_reset();
    irq_video = irq_sound = irq_unknown = 1;
    irq_update();
    // il 93C46 torna a riposo ma il CONTENUTO resta: e' una memoria non volatile
    { uint16_t save[64];
      memcpy(save, eeprom.mem, sizeof(save));
      ee93c46_reset(&eeprom, 0);
      memcpy(eeprom.mem, save, sizeof(save)); }
    snd_latch = 0;
    snd_reply = 0;
    spr_bank = spr_bank_delay = 0;
    snd_reset_req++;                     // Z80 + YM2203 + OKI: li rifa' il task audio
}

static void mz_run_frame(void)
{
    // BurnWatchdogUpdate(): il conteggio avanza a ogni quadro e lo azzera solo
    // la scrittura del gioco a $300068.
    if (++wd_count >= WD_FRAMES) { wd_count = 0; mz_soft_reset(); }

    // fino al vblank
    m68k_execute(CYC_VBLANK);

    // vblank: si latchano gli sprite (col banco RITARDATO di un quadro, come
    // fa DrvFrame) e si alzano le due linee di interrupt.
    spr_buffer();
    { const int t = spr_bank; spr_bank = spr_bank_delay; spr_bank_delay = t; }
    irq_video = 0;
    irq_unknown = 0;
    irq_update();

    m68k_execute(CYC_FRAME - CYC_VBLANK);
}

// ============================================================ task
static void mz_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };

    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)MZ_W * MZ_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();
    mz_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                   TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    // ⭐⭐ ORDINE DELLE ALLOCAZIONI: prima le cose PICCOLE E CALDE che NON hanno
    // un ripiego (RAM del 68000, LUT della palette, RAM del Z80) e le tabelle
    // del chip sonoro, POI il framebuffer. Chi arriva prima si serve, e se
    // l'audio arriva ultimo resta a secco senza dare **nessun** sintomo:
    // video perfetto e silenzio ([[feedback_audio_muto_e_ram_interna]]).
    if (!mz_alloc(err, sizeof(err))) mz_fatal(err);
    if (!mz_load(err, sizeof(err)))  mz_fatal(err);
    mz_audio_init();                 // ~40 KB di tabelle FM, lette 19.000 volte/quadro

    // fb (180 KB): in RAM interna e' molto piu' veloce, ma ci va solo se dopo
    // tutto il resto ne resta abbastanza per stack e driver. Altrimenti PSRAM.
    const size_t free_int_kb = heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024;
    if (free_int_kb > fb_sz / 1024 + 80)
        fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    fb_internal = (fb != nullptr);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    if (!fb || !gamebuf) esp_restart();
    memset(fb, 0, fb_sz); memset(gamebuf, 0, gb_sz);
    (void)fb_internal;

    memset(tilereg, 0, sizeof(tilereg));
    tilereg[0][2] = tilereg[1][2] = 0x0000;      // layer abilitati
    cave_xoffset = cave_yoffset = 0;
    spr_bank = spr_bank_delay = 0;
    irq_video = irq_sound = irq_unknown = 1;
    pal_rebuild();

#if MZ_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    // ⚠️ m68k_set_tables() PRIMA di m68k_init()
    m68k_bus_set(&MZ_BUS);
    m68k_set_tables(m68k_jump, m68k_cyc);
    m68k_init();
    m68k_set_cpu_type(M68K_CPU_TYPE_68000);
    m68k_pulse_reset();

    bt_input_begin();

    if (audio_ok) {                  // l'init e' gia' stato fatto sopra
        // ⭐ lo stack del task audio si crea con la memoria che c'e' ADESSO: se
        // la create fallisce si gioca muti, ma lo si sa
        // ([[feedback_stack_task_prenotato_per_primo]]).
        if (xTaskCreatePinnedToCore(mz_audio_task, "mz_audio", 8192, nullptr, 5, nullptr, 0) != pdPASS)
            audio_ok = false;
    }

    lcd.clear_fb_black();

    uint32_t fcount = 0;
    int64_t  start_held_since = 0;

    for (;;) {
        const int64_t t0 = esp_timer_get_time();

        mz_read_inputs();
        mz_run_frame();
        mz_render();
        mz_scale();
        mz_flush();
        // ⭐ DOPO il blit: la barra sta nella banda nera, fuori dal rettangolo
        // che il PPA (o il ripiego) riscrive — vedi mz_vol_bar_pannello().
        mz_vol_bar_pannello();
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
        if ((fcount & 63) == 0) vTaskDelay(1);      // respiro per il watchdog
    }

    lcd.clear_fb_black();
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

void mazinger_start(void)
{
    xTaskCreatePinnedToCore(mz_task, "mazinger", 16384, nullptr, 5, nullptr, 1);
}

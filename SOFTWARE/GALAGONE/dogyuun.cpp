// ============================================================================
// dogyuun.cpp — DOGYUUN (Toaplan **1992**) su CABINATONE. Video + input + audio.
//
// Hardware **TP-022** (MAME `src/mame/toaplan/dogyuun.cpp`, FBNeo
// `src/burn/drv/toaplan/d_dogyuun.cpp` + `toa_gp9001.cpp`):
//   main   68000 @ 16 MHz. IRQ **4** a vblank.
//   sound  **NEC V25 CIFRATO** @ 12,5 MHz (25/2, diviso ancora 2 dentro il chip)
//          + YM2151 @ 3,375 MHz + MSM6295 @ 1,041667 MHz **pin 7 ALTO** -> /132
//   video  **DUE** chip GP9001 (2 MB + 4 MB), 320x240 @ **60 Hz esatti**,
//          schermo VERTICALE (ROT270)
//
// ⭐⭐ QUATTRO COSE DA SAPERE, E DUE SONO L'OPPOSTO DI BATSUGUN
//
// 1. **LA CPU SONORA NON HA UNA ROM, E QUI IL SUO PROGRAMMA E' CIFRATO.**
//    Il V25 (il chip marchiato «TS-002-MACH TOA PLAN») esegue un programma che
//    gli **scrive dentro il 68000** nella RAM condivisa; nello zip non c'e'
//    nessun file "audiocpu" e non ne manca nessuno. ⛔ A differenza di Batsugun
//    (TS-007-SPY, codice in chiaro) qui gli **opcode sono cifrati** e vanno
//    passati per `nitro_decryption_table` — vedi DG_NITRO piu' avanti.
//    Finche' il 68000 non rilascia la linea di reset (0x20001C bit 5) il V25 sta
//    fermo: se girasse prima, eseguirebbe spazzatura.
//
// 2. **DUE CHIP VIDEO IDENTICI**, ognuno con 3 tilemap + 256 sprite e la sua
//    grafica — **2 MB il chip 0 e 4 MB il chip 1**, cioe' l'inverso di Batsugun.
//    L'ordine di disegno e' il ramo `nMode == 2` di `ToaRenderGP9001()`: prima
//    tutto il chip 1, poi tutto il chip 0. E' FISSO, mentre quello di Batsugun
//    (`nMode == 3`) deve indovinare guardando gli scroll.
//
// 3. **IL 68000 PRENDE L'IRQ 4 A VBLANK** (Batsugun nessun interrupt: li' la
//    riga di FBNeo sta dentro un `#if 0`). Il bit di vblank a 0x30000D c'e'
//    lo stesso e il gioco lo legge, ma senza l'IRQ 4 resterebbe fermo.
//
// 4. **60 Hz ESATTI**, non i 59,637405 di Batsugun: il driver FBNeo calcola i
//    cicli con `/60`. E' una riga sola e cambia il passo di tutto il gioco.
//
// Mappa del 68000 (dogyuun_68k_mem):
//   000000-07ffff ROM            100000-103fff RAM (16 KB, non 64!)
//   200010/14/18  ingressi       20001c/1d     contatore gettoni + reset V25
//   210000-21ffff RAM condivisa col V25 (un byte ogni WORD: (a/2) & 0x7fff)
//   300000-30000d GP9001 #0      400000-400fff palette
//   500000-50000d GP9001 #1      700000        contatore che deve CAMBIARE
//
// Mappa del V25 (v25_mem):
//   00000-00001 YM2151     00004 MSM6295
//   80000-87fff RAM condivisa, ripetuta ogni 32 KB fino a 0xFFFFF
//
// SD: /dogyuun/{code,gp0,gp1,oki,attr0,attr1}.bin — vedi romconv_dogyuun.py.
// ============================================================================
// ⚡⚡ L'IDE compila TUTTO a -Os (`compiler.optimization_flags=-Os` in
// platform.txt), e questo file contiene le due cose che a -Os si pagano care:
// il **bus del 68000** (decine di migliaia di chiamate per quadro) e il **ciclo
// per pixel** del renderer (85.000 pixel per quadro, contati sull'harness).
// La regola del progetto dice di controllarlo «per ogni nuovo file con cicli per
// pixel o bus di CPU» ([[m68k_ottimizzazioni_cabinatone]], punto 2, dove su 1944
// la mancanza del pragma trasformava una memcpy di 8 byte in due `call` a libc
// 50.000 volte per quadro). Vale solo per questa unita' di compilazione.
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
  #define DG_HAS_PPA 1
#else
  #define DG_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "sd_rom.h"
#include "input_bt.h"
#include "font8x8.h"
#include "audio_pce.h"
#include "dogyuun.h"

// YM2151 di Jarek Burczynski (versione vgmplay: dipende solo da mamedef.h).
// ⚠️ E' C puro: senza extern "C" i simboli verrebbero cercati decorati.
extern "C" {
#include "mamedef.h"      // ⚠️ PRIMA di ym2151.h: e' li' che stanno INT16 e
#include "ym2151.h"       //    stream_sample_t, da cui dipende il typedef SAMP
}

// Musashi e' C puro senza guardie __cplusplus.
extern "C" {
#include "cpus/m68k/m68k.h"
#include "cpus/m68k/m68kops.h"      // m68k_set_tables()
}
#include "m68k_bus.h"               // callback globali condivise con gli altri

// il V25 sonoro. Il suo bus passa per nec_bus.cpp come quello delle V30 di
// Raiden: sono le stesse funzioni globali, non possono esistere due volte.
extern "C" {
#include "cpus/nec/v25.h"
}
#include "nec_bus.h"

extern jd9165_lcd lcd;

// bit gamepad (come chooser.cpp / input_bt.cpp)
#define B_LEFT  0x01
#define B_RIGHT 0x02
#define B_UP    0x04
#define B_DOWN  0x08
#define B_FIRE  0x10
#define B_START 0x20
#define B_COIN  0x40
#define B_EXTRA 0x80             // 2o pulsante (tasto B sui pad Xbox, via C6)

// ---------------------------------------------------------------- geometria
#define DG_W 320                 // set_raw(..., 432, 0, 320, 262, 0, 240)
#define DG_H 240
// ============================================================================
// ⭐⭐ DUE MODI DI RIEMPIRE IL PANNELLO. Si sceglie con la riga qui sotto, ed e'
// l'UNICA cosa da toccare: disegno, bus e audio non sanno niente della
// rotazione.
//
//   DG_PANNELLO_GIRATO 0 — pannello nella posizione normale (orizzontale).
//       Ruota il PPA, e il gioco verticale sta in una striscia in mezzo:
//       **450x600**, con 287 px di bande nere per lato.
//
//   DG_PANNELLO_GIRATO 1 — il monitor viene girato FISICAMENTE di 90 gradi per
//       questo gioco. Il quadro resta ORIZZONTALE nel framebuffer e si ingrandisce
//       fino a **800x600**, che visto dal giocatore col monitor girato e'
//       **600x800**.
//       ⚡ 480.000 pixel contro 270.000: **1,78x**, il lato corto del pannello
//       e' usato al **100%** (nessuna banda laterale) e — cosa che non capita
//       agli altri giochi — il rapporto e' **4:3 ESATTO senza deformazione**:
//           800 = 320 * 40/16   e   600 = 240 * 40/16
//       cioe' i due fattori di scala del PPA sono **lo stesso numero** (2,5).
//       Il PPA scala a passi di 1/16 e 40/16 e' intero: non ci sono avanzi.
//
// ⭐ LA ROTAZIONE E' **0** nel modo girato, come RAIDEN e non come Mazinger.
// Il motivo NON e' «si copia da Raiden», ed e' importante
// ([[feedback_costante_del_primo_caso]]): dipende da DUE cose insieme,
//   (a) l'orientamento del NOSTRO framebuffer — qui ORIZZONTALE, 320x240,
//       cioe' il quadro come lo genera la scheda, non gia' ruotato;
//   (b) il verso dichiarato dal driver: MAME dice **ROT270** per Dogyuun,
//       lo stesso di Raiden, mentre Mazinger Z e' ROT90 — cioe' l'opposto,
//       ed e' per questo che li' ci vuole 180.
// Girando il monitor di 90 gradi in senso ANTIORARIO la rotazione la fa il
// pannello e al PPA non ne resta da fare nessuna.
// ⚠️ Se il monitor venisse girato dall'altra parte l'immagine uscirebbe
// capovolta: si mette `PPA_SRM_ROTATION_ANGLE_180` al posto di `..._0` e non si
// tocca altro.
// ⭐ La verifica non e' un ragionamento: `mk_batpannello.py` rifa' offline i due
// passaggi (PPA + rotazione FISICA del monitor) e salva cosa vede il giocatore.
// L'ANCORA da guardare in quell'immagine e' **la barra del volume, che deve
// stare in CIMA** come su Raiden — un pezzo gia' verificato sul cabinato. Se nel
// simulatore finisce in fondo, il colpevole e' il simulatore
// ([[feedback_no_debug_static_only]], corollario di Mazinger).
// ⚠️ Girando il monitor si gira TUTTO: il menu e gli altri giochi restano
// coricati. E' voluto: si gira il pannello solo per giocare a Dogyuun.
// ============================================================================
#define DG_PANNELLO_GIRATO 1

#if DG_PANNELLO_GIRATO
  #define DG_ROT_PPA PPA_SRM_ROTATION_ANGLE_0
  #define GW    800
  #define GH    600
#else
  // Il monitor e' orizzontale: l'immagine da mostrare e' 240x320. MAME dichiara
  // ROT270 e il PPA del P4 ruota in senso ANTIORARIO (driver/ppa.h: "Rotation
  // (counter-clockwise)"), quindi qui servono **90 gradi**.
  // ⚠️ Con 90/270 gli assi si SCAMBIANO: la larghezza dell'uscita viene dalla
  // Y del gioco e l'altezza dalla X ([[ppa_srm_ordine_operazioni]]).
  //   larghezza 450 = 240 (y del gioco) * 30/16
  //   altezza   600 = 320 (x del gioco) * 30/16
  // Stesso fattore sui due assi, quindi 3:4 esatto; e' la piu' grande che sta
  // nei 600 px del lato corto.
  #define DG_ROT_PPA PPA_SRM_ROTATION_ANGLE_90
  #define GW    450
  #define GH    600
#endif
#define DG_OX ((LCD_H_RES - GW) / 2)     // girato 112, non girato 287
#define DG_OY ((LCD_V_RES - GH) / 2)     // 0 in entrambi i casi

// PACING. ⚠️ Dogyuun gira a **60 Hz esatti**, non ai 59,637405 di Batsugun:
// il driver FBNeo calcola i cicli con `/60` e non con TOA_REFRESHRATE. E' una
// riga sola di differenza e cambia il passo di tutto il gioco.
#define DG_SPEED_PCT 100
#define FRAME_US     (16667 * 100 / DG_SPEED_PCT)
#define CYC_FRAME    266667              // 16 MHz / 60
// il vblank comincia TOA_VBLANK_LINES = 22 righe prima della fine delle 262
#define CYC_VBLANK   (CYC_FRAME - (int)((int64_t)CYC_FRAME * 22 / 262))

// ------------------------------------------------------------------- memoria
#define PRG_SIZE     0x080000            // 000000-07ffff
// ⚠️ 16 KB, non 64 come Batsugun: la mappa dice 100000-103fff. Lo si vede
// anche nel vettore di reset, che mette lo stack a 0x104000.
#define RAM_SIZE     0x004000            // 100000-103fff
#define SHARE_SIZE   0x008000            // il 68000 la vede a 210000-21ffff,
                                         // UN byte ogni word: (a/2) & 0x7fff
#define PAL_SIZE     0x001000            // 400000-400fff
#define PAL_ENTRIES  0x0800              // 2048 colori (VDP_PALETTE_LENGTH)
#define GP_RAM_SIZE  0x004000            // per chip: 3 tilemap + sprite RAM
// ⚠️⚠️ SCAMBIATE rispetto a Batsugun: li' il chip 0 aveva 4 MB e l'1 ne
// aveva 2, qui e' il contrario. Sono le misure che, lasciate quelle del
// primo gioco, darebbero letture fuori dal buffer su un chip e meta'
// grafica mancante sull'altro, senza un solo errore
// ([[feedback_costante_del_primo_caso]]).
#define GP0_ROM_SIZE 0x200000            // grafica del GP9001 #0 — 2 MB
#define GP1_ROM_SIZE 0x400000            // grafica del GP9001 #1 — 4 MB
#define OKI_ROM_SIZE 0x040000            // campioni ADPCM

// tabelle di Musashi: 256 KB + 320 KB, in PSRAM (vedi m68kops.c)
#define M68K_JUMP_SIZE   (0x10000 * sizeof(void *))
#define M68K_CYC_SIZE    (5 * 0x10000)

static uint8_t  *prg      = nullptr;     // ROM 68000          512 KB  PSRAM
static uint8_t  *mainram  = nullptr;     // work RAM            64 KB  INTERNA
static uint8_t  *shareram = nullptr;     // condivisa col V25   32 KB  INTERNA
static uint8_t  *palram   = nullptr;     // palette RAM          4 KB  INTERNA
static uint16_t *pal565   = nullptr;     // palette convertita   4 KB  INTERNA
static uint8_t  *gp_rom[2]  = { nullptr, nullptr };   // 4 MB + 2 MB   PSRAM
static uint8_t  *gp_attr[2] = { nullptr, nullptr };   // opacita' per tile 8x8
static uint8_t  *oki_rom  = nullptr;     // campioni MSM6295   256 KB  PSRAM
static void     *m68k_jump = nullptr, *m68k_cyc = nullptr;

static const uint32_t GP_ROM_SIZE[2] = { GP0_ROM_SIZE, GP1_ROM_SIZE };

// ---------------------------------------------------------- registri video
// ⭐ La VRAM dei GP9001 resta `uint8_t*` come in FBNeo e le word ci si scrivono
// col verso nativo della macchina: il renderer legge sia word (le tilemap) sia
// BYTE singoli (gli sprite, `pSpriteInfo[0..7]`), e le due letture devono vedere
// gli stessi byte nello stesso ordine. Su ESP32-P4 (little-endian) e sui PC
// dell'harness il comportamento e' identico a quello di FBNeo su x86.
static uint8_t  *gp_ram[2]  = { nullptr, nullptr };
static uint16_t  gp_reg[2][0x100];
static uint32_t  gp_ptr[2];              // puntatore di scrittura (in word)
static int       gp_regnum[2];
static uint32_t  gp_max_tile[2], gp_max_sprite[2];
// GP9001TileBank[] di FBNeo: Dogyuun non scrive mai i registri di banco, quindi
// resta il valore che ToaInitGP9001 mette all'avvio.
static uint32_t  gp_tilebank[8];

// sprite bufferizzati a vblank (doppio buffer, come ToaBufferGP9001Sprites)
static uint8_t  *spr_buf_data[2] = { nullptr, nullptr };
static uint8_t  *spr_buf[2]      = { nullptr, nullptr };
static int       spr_toggle = 0;

// code dei tile e degli sprite per priorita' (0..15)
// ⭐ LA MISURA DELLA CODA, che in FBNeo e' sovradimensionata a 192 KB per chip.
// `QueueLayer()` scorre 16 righe per 21 colonne su 3 tilemap: al massimo
// 16*21*3 = **1008** tile per chip, in tutto, e ognuno occupa DUE parole.
// Anche mettendoli tutti nella stessa priorita' bastano 2016 parole + il
// terminatore: si arrotonda a 2048 e la coda non puo' traboccare per
// costruzione. Sono 16 * 2048 * 4 = **128 KB per chip** invece di 192.
#define TILEQ_PER_PRIO 2048
#define TILEQ_WORDS    (16 * TILEQ_PER_PRIO)
static uint32_t *tileq_data[2] = { nullptr, nullptr };
static uint32_t *tileq[2][16];
static uint8_t **sprq_data[2]  = { nullptr, nullptr };
static uint8_t **sprq[2][16];

// offset dei layer e degli sprite: DrvInit di d_dogyuun.cpp per i tre X, il
// resto dai valori di ToaInitGP9001 che qui non vengono sovrascritti.
#define SPR_XOFF     0x0024
#define SPR_YOFF     0x0001
#define LAYER0_XOFF  (-0x01D6)
#define LAYER1_XOFF  (-0x01D8)
#define LAYER2_XOFF  (-0x01DA)
#define LAYER0_YOFF  (-0x01EF)
#define LAYER1_YOFF  (-0x01EF)
#define LAYER2_YOFF  (-0x01EF)

static uint8_t  in_p1 = 0, in_p2 = 0, in_sys = 0;   // ingressi ATTIVI ALTI
// DIP: tutti a 0 = i valori predefiniti della tabella di FBNeo (0x00/0x00/0x0F).
// Il nibble basso di dsw_jmpr e' la REGIONE: 0x0F = Giappone.
static uint8_t  dsw_a = 0x00, dsw_b = 0x00, dsw_jmpr = 0x0F;

// video
static uint16_t *fb = nullptr, *gamebuf = nullptr;
static size_t    fb_sz = 0, gb_sz = 0;
static void     *panel_fb = nullptr;
static bool      fb_internal = false;
#if DG_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
static bool ppa_ok = false;
#endif
static bool ppa_direct = false;

// ============================================================ palette
// La palette del GP9001 e' **xBBBBBGGGGGRRRRR** (MAME:
// `palette_device::xBGR_555`), cioe' il rosso nei bit BASSI — l'opposto di
// quello che verrebbe da scrivere a memoria.
// Trascritta da `CalcCol()` di toa_palette.cpp: ogni componente a 5 bit viene
// portata a 8 con `x = (x<<3) | (x>>2)`; qui si va direttamente a RGB565, dove
// il verde vuole 6 bit e diventa `(g<<1) | (g>>4)`.
static inline uint16_t toa_rgb565(uint16_t c)
{
    const uint16_t r = c & 0x1F;
    const uint16_t g = (c >> 5) & 0x1F;
    const uint16_t b = (c >> 10) & 0x1F;
    return (uint16_t)((r << 11) | ((g << 1 | (g >> 4)) << 5) | b);
}

// La palette RAM la scrive il 68000 in BIG-endian; qui si converte tutta una
// volta per quadro. Sono 2048 voci: 2048 letture contro le ~150.000 che
// costerebbe convertire a ogni pixel ([[feedback_ottimizzare_contando_accessi]]).
static void dg_build_palette(void)
{
    for (int i = 0; i < PAL_ENTRIES; i++) {
        const uint16_t w = (uint16_t)((palram[i * 2] << 8) | palram[i * 2 + 1]);
        pal565[i] = toa_rgb565(w);
    }
}

// ============================================================ GP9001
// Trascrizione di toa_gp9001.cpp + toa_gp9001_render.h di FBNeo, nel caso
// «ROT0, 16 bit per pixel»: la rotazione qui la fa il PPA (o il monitor), quindi
// il renderer scrive sempre in un quadro ORIZZONTALE 320x240 e le due variabili
// `nBurnColumn`/`nBurnRow` dell'originale valgono 1 e DG_W.
// ⭐⭐ CONTATORI PER L'HARNESS — spenti nel firmware, dove `CONTA()` sparisce e
// il codice generato e' identico byte per byte. Servono a rispondere con un
// NUMERO alla domanda «dove va il tempo del quadro» invece di ragionarci: e'
// [[feedback_ottimizzare_contando_accessi]] applicato al renderer. Si accendono
// compilando con -DDG_CONTA=1 (lo fa mk_battest.py).
#ifndef DG_CONTA
#define DG_CONTA 0
#endif
#if DG_CONTA
unsigned long dg_c_tile8 = 0, dg_c_pixel = 0, dg_c_attr = 0, dg_c_spr = 0, dg_c_tileq = 0;
unsigned long dg_c_vbl = 0, dg_c_cyc = 0;
#define CONTA(x)  ((x)++)
#define CONTAN(x,n) ((x) += (n))
#else
#define CONTA(x)  ((void)0)
#define CONTAN(x,n) ((void)0)
#endif

static uint16_t       *pTile;            // dove comincia il tile nel framebuffer
static const uint32_t *pTileData;        // 8 pixel per parola, 2 per byte
static const uint16_t *pTilePalette;     // 16 colori
static int             nTileXPos, nTileYPos;

// ⭐ Le 16 funzioni di disegno. FBNeo le genera includendo lo stesso file 16
// volte con XFLIP/YFLIP/DOCLIP/ISOPAQUE ridefiniti; qui lo stesso lavoro lo fa
// UN template istanziato 16 volte. Il codice generato e' lo stesso — un corpo
// specializzato per combinazione, senza nessun test dentro il ciclo dei pixel —
// e la corrispondenza con l'originale resta riga per riga.
template<int XFLIP, int YFLIP, int CLIP, int OPAQUE>
static void render_tile8(void)
{
    CONTA(dg_c_tile8);
    for (int y = (YFLIP ? 7 : 0); YFLIP ? (y >= 0) : (y < 8); y += (YFLIP ? -1 : 1)) {
        // ⚠️ con YFLIP la riga di SCHERMO e' sempre nTileYPos + y (il ciclo va
        // all'indietro sulle righe del tile, non su quelle del quadro): il
        // ritaglio verticale si prova quindi sullo stesso numero in entrambi i
        // casi, com'e' nell'originale.
        uint16_t *pTileRow = pTile + (size_t)y * DG_W;
        if (CLIP) {
            if (nTileYPos + y < 0 || nTileYPos + y >= DG_H) { pTileData++; continue; }
        }
        uint16_t *pPixel = pTileRow + (XFLIP ? 7 : 0);
        uint32_t nColour = *pTileData++;
        for (int i = 0; i < 8; i++) {
            const uint32_t pen = nColour & 0x0F;
            const int off = XFLIP ? (7 - i) : i;
            if ((OPAQUE || pen) &&
                (!CLIP || (nTileXPos >= -off && nTileXPos < DG_W - off))) {
                *pPixel = pTilePalette[pen];
                CONTA(dg_c_pixel);
            }
            pPixel += (XFLIP ? -1 : 1);
            nColour >>= 4;
        }
    }
}

typedef void (*RenderTileFn)(void);
// L'ORDINE non e' libero: e' quello con cui l'originale indicizza la tabella.
//   sprite : RenderTile[nFlip]   e RenderTile[nFlip + 1], con nFlip =
//            ((attributo & 0x30) >> 3), cioe' 0/2/4/6 — bit 1 = flip X,
//            bit 2 = flip Y (lo dice RenderSpriteQueue, che su &2 gira la x).
//   tile   : RenderTile[opacita' - 1] e RenderTile[opacita'], con opacita'
//            1 = con trasparenza, 9 = tutto pieno. Da cui le voci 8 e 9.
// I tile del GP9001 non hanno bit di specchiatura: le caselle 10..15 non le
// usa nessuno e sono li' solo per non dover mascherare l'indice.
static const RenderTileFn RenderTile[16] = {
    render_tile8<0,0,0,0>, render_tile8<0,0,1,0>,     //  0,1  niente flip
    render_tile8<1,0,0,0>, render_tile8<1,0,1,0>,     //  2,3  flip X
    render_tile8<0,1,0,0>, render_tile8<0,1,1,0>,     //  4,5  flip Y
    render_tile8<1,1,0,0>, render_tile8<1,1,1,0>,     //  6,7  flip X e Y
    render_tile8<0,0,0,1>, render_tile8<0,0,1,1>,     //  8,9  OPACHI
    render_tile8<0,0,0,1>, render_tile8<0,0,1,1>,     // 10..15: mai usate
    render_tile8<0,0,0,1>, render_tile8<0,0,1,1>,
    render_tile8<0,0,0,1>, render_tile8<0,0,1,1>,
};

// ------------------------------------------------------------ sprite
static void dg_buffer_sprites(void)
{
    for (int i = 0; i < 2; i++) {
        spr_buf[i] = spr_buf_data[i] + 0x800 * spr_toggle;
    }
    spr_toggle ^= 1;
    for (int i = 0; i < 2; i++) {
        memcpy(spr_buf_data[i] + 0x800 * spr_toggle, gp_ram[i] + 0x3000, 0x800);
    }
}

static void dg_prepare_sprites(void)
{
    for (int i = 0; i < 2; i++) {
        for (int p = 0; p < 16; p++) sprq[i][p] = &sprq_data[i][(p << 8) + p];
        const uint8_t *info = spr_buf[i];
        for (int n = 0; n < 0x100; n++, info += 8) {
            const int attrib = info[1];
            if (attrib & 0x80) { CONTA(dg_c_spr); *sprq[i][attrib & 0x0F]++ = (uint8_t *)info; }
        }
    }
}

static void dg_render_sprite_queue(int i, int prio)
{
    int multi_x = gp_reg[i][6] & 0x1ff;
    int multi_y = gp_reg[i][7] & 0x1ff;

    *sprq[i][prio] = nullptr;
    sprq[i][prio] = &sprq_data[i][(prio << 8) + prio];

    const uint8_t *info;
    while ((info = *sprq[i][prio]++) != nullptr) {
        const int nFlip = ((info[1] & 0x30) >> 3);

        pTilePalette = &pal565[((info[0] & 0xFC) << 2)];
        uint32_t number = (((uint32_t)info[3] << 8) | info[2]) & 0x7FFF;
        number += gp_tilebank[(((info[0] & 3) << 1) | (info[3] >> 7))];

        const uint8_t *data = gp_rom[i] + ((size_t)number << 5);

        const int xsize = info[4] & 0x0F;
        int xpos = ((info[5] << 1) | (info[4] >> 7)) + gp_reg[i][6] + SPR_XOFF;
        xpos &= 0x01FF;
        const int ysize = info[6] & 0x0F;
        int ypos = ((info[7] << 1) | (info[6] >> 7)) + gp_reg[i][7] + SPR_YOFF;
        ypos &= 0x01FF;

        if (info[1] & 0x40) {                 // sprite "agganciato" al precedente
            xpos = (multi_x + ((info[5] << 1) | (info[4] >> 7))) & 0x1ff;
            ypos = (multi_y + ((info[7] << 1) | (info[6] >> 7))) & 0x1ff;
        }
        multi_x = xpos;
        multi_y = ypos;

        int xoff, yoff;
        if (nFlip & 2) {
            xoff = -8; xpos -= 7;
            if (xpos > (320 + 128)) xpos -= 0x0200;
        } else {
            xoff = 8;
            if (xpos > (512 - 128)) xpos -= 0x0200;
        }
        if (nFlip & 4) { yoff = -8; ypos -= 7; } else { yoff = 8; }
        if (ypos > 384) ypos -= 0x0200;

        for (int y = 0, ty = ypos; y <= ysize; y++, ty += yoff) {
            for (int x = 0, tx = xpos; x <= xsize; x++, tx += xoff, number++, data += 32) {
                if (number > gp_max_sprite[i]) break;
                CONTA(dg_c_attr);
                if (!gp_attr[i][number]) continue;
                if (tx <= -8 || tx >= 320 || ty <= -8 || ty >= 240) continue;
                nTileXPos = tx; nTileYPos = ty;
                pTileData = (const uint32_t *)data;
                pTile = fb + (size_t)ty * DG_W + tx;
                if (tx < 0 || tx > 312 || ty < 0 || ty > 232) RenderTile[nFlip + 1]();
                else                                          RenderTile[nFlip]();
            }
        }
    }
}

// ------------------------------------------------------------ tilemap
static void dg_queue_layer(int i, const uint16_t *tilemap, int xpos, int ypos)
{
    for (int y = 0; y < 16; y++) {
        const int row = (((ypos >> 4) + y) << 6) & 0x7C0;
        for (int x = 0; x < 21; x++) {
            const int col = (((xpos >> 4) + x) << 1) & 0x3E;
            const uint32_t number = tilemap[row + col + 1];
            if (number > 0 && number <= gp_max_tile[i]) {
                const uint32_t attrib = tilemap[row + col];
                uint32_t **q = &tileq[i][(attrib >> 8) & 0x0F];
                CONTA(dg_c_tileq);
                *(*q)++ = (attrib << 16) | number;
                const int tx = (x << 4) - (xpos & 15);
                const int ty = (y << 4) - (ypos & 15);
                *(*q)++ = ((uint32_t)tx << 16) | ((uint32_t)ty & 0xFFFF);
            }
        }
    }
}

// QueueLayer2: la variante che promuove a priorita' 1 i tile che hanno
// priorita' 0. Serve solo al chip 0 di Dogyuun quando il layer 2 e' scrollato.
static void dg_queue_layer2(int i, const uint16_t *tilemap, int xpos, int ypos)
{
    for (int y = 0; y < 16; y++) {
        const int row = (((ypos >> 4) + y) << 6) & 0x7C0;
        for (int x = 0; x < 21; x++) {
            const int col = (((xpos >> 4) + x) << 1) & 0x3E;
            const uint32_t number = tilemap[row + col + 1];
            if (number > 0 && number <= gp_max_tile[i]) {
                uint32_t attrib = tilemap[row + col];
                if ((attrib & 0x0F00) == 0) attrib |= 0x0100;
                uint32_t **q = &tileq[i][(attrib >> 8) & 0x0F];
                CONTA(dg_c_tileq);
                *(*q)++ = (attrib << 16) | number;
                const int tx = (x << 4) - (xpos & 15);
                const int ty = (y << 4) - (ypos & 15);
                *(*q)++ = ((uint32_t)tx << 16) | ((uint32_t)ty & 0xFFFF);
            }
        }
    }
}

static void dg_prepare_tiles(void)
{
    for (int i = 0; i < 2; i++)
        for (int p = 0; p < 16; p++)
            tileq[i][p] = &tileq_data[i][p * TILEQ_PER_PRIO];

    const uint16_t *r0 = (const uint16_t *)(gp_ram[0]);
    const uint16_t *r1 = (const uint16_t *)(gp_ram[1]);

    // ⚠️ Con `nMode == 2` i tre piani si accodano e basta: la variante
    // dg_queue_layer2 (che promuove a priorita' 1 i tile a priorita' 0) la usa
    // SOLO Batsugun. Qui non va chiamata.
    dg_queue_layer(0, r0 + 0x0000 / 2, gp_reg[0][0] + LAYER0_XOFF, gp_reg[0][1] + LAYER0_YOFF);
    dg_queue_layer(0, r0 + 0x1000 / 2, gp_reg[0][2] + LAYER1_XOFF, gp_reg[0][3] + LAYER1_YOFF);
    dg_queue_layer(0, r0 + 0x2000 / 2, gp_reg[0][4] + LAYER2_XOFF, gp_reg[0][5] + LAYER2_YOFF);
    dg_queue_layer(1, r1 + 0x0000 / 2, gp_reg[1][0] + LAYER0_XOFF, gp_reg[1][1] + LAYER0_YOFF);
    dg_queue_layer(1, r1 + 0x1000 / 2, gp_reg[1][2] + LAYER1_XOFF, gp_reg[1][3] + LAYER1_YOFF);
    dg_queue_layer(1, r1 + 0x2000 / 2, gp_reg[1][4] + LAYER2_XOFF, gp_reg[1][5] + LAYER2_YOFF);
}

static void dg_render_tile_queue(int i, int prio)
{
    *tileq[i][prio] = 0;
    tileq[i][prio] = &tileq_data[i][prio * TILEQ_PER_PRIO];

    uint32_t w;
    while ((w = *tileq[i][prio]++) != 0) {
        const uint32_t pos = *tileq[i][prio]++;
        nTileXPos = (int16_t)(pos >> 16);
        nTileYPos = (int16_t)(pos & 0xFFFF);
        const uint32_t attrib = w;
        const uint32_t number = ((w & 0x1FFF) << 2) + gp_tilebank[(w >> 13) & 7];

        const uint8_t *start = gp_rom[i] + ((size_t)number << 5);
        pTilePalette = &pal565[(attrib >> 12) & 0x07F0];

        // ⭐ Un tile 16x16 sono QUATTRO tile 8x8 consecutivi, in ordine
        // alto-sinistra, alto-destra, basso-sinistra, basso-destra.
        if (nTileXPos >= 0 && nTileXPos < 304 && nTileYPos >= 0 && nTileYPos < 224) {
            // tutto dentro: nessun ritaglio, il caso di gran lunga piu' comune
            pTile = fb + (size_t)nTileYPos * DG_W + nTileXPos;
            uint8_t op;
            CONTAN(dg_c_attr, 4);
            if ((op = gp_attr[i][number]) != 0)     { pTileData = (const uint32_t *)start;        RenderTile[op - 1](); }
            if ((op = gp_attr[i][number + 1]) != 0) { pTile += 8; pTileData = (const uint32_t *)(start + 32);  RenderTile[op - 1](); pTile -= 8; }
            pTile += 8 * DG_W;
            if ((op = gp_attr[i][number + 2]) != 0) { pTileData = (const uint32_t *)(start + 64); RenderTile[op - 1](); }
            if ((op = gp_attr[i][number + 3]) != 0) { pTile += 8; pTileData = (const uint32_t *)(start + 96);  RenderTile[op - 1](); }
        } else {
            uint8_t op;
            CONTAN(dg_c_attr, 4);
            pTile = fb + (size_t)nTileYPos * DG_W + nTileXPos;
            if ((op = gp_attr[i][number]) != 0) {
                if (nTileXPos > -8 && nTileXPos < 320 && nTileYPos > -8 && nTileYPos < 240) {
                    pTileData = (const uint32_t *)start;
                    if (nTileXPos > 0 && nTileXPos <= 312 && nTileYPos > 0 && nTileYPos <= 232) RenderTile[op - 1]();
                    else                                                                       RenderTile[op]();
                }
            }
            if ((op = gp_attr[i][number + 1]) != 0) {
                pTile += 8; nTileXPos += 8;
                if (nTileXPos > -8 && nTileXPos < 320 && nTileYPos > -8 && nTileYPos < 240) {
                    pTileData = (const uint32_t *)(start + 32);
                    if (nTileXPos > 0 && nTileXPos <= 312 && nTileYPos > 0 && nTileYPos <= 232) RenderTile[op - 1]();
                    else                                                                       RenderTile[op]();
                }
                nTileXPos -= 8; pTile -= 8;
            }
            nTileYPos += 8;
            pTile += 8 * DG_W;
            if ((op = gp_attr[i][number + 2]) != 0) {
                if (nTileXPos > -8 && nTileXPos < 320 && nTileYPos > -8 && nTileYPos < 240) {
                    pTileData = (const uint32_t *)(start + 64);
                    if (nTileXPos > 0 && nTileXPos <= 312 && nTileYPos > 0 && nTileYPos <= 232) RenderTile[op - 1]();
                    else                                                                       RenderTile[op]();
                }
            }
            if ((op = gp_attr[i][number + 3]) != 0) {
                nTileXPos += 8; pTile += 8;
                if (nTileXPos > -8 && nTileXPos < 320 && nTileYPos > -8 && nTileYPos < 240) {
                    pTileData = (const uint32_t *)(start + 96);
                    if (nTileXPos > 0 && nTileXPos <= 312 && nTileYPos > 0 && nTileYPos <= 232) RenderTile[op - 1]();
                    else                                                                       RenderTile[op]();
                }
            }
        }
    }
}

// ⛔⛔ LA BARRA DEL VOLUME DI UN GIOCO VERTICALE NON SI SCRIVE «IN ALTO IN fb».
// Il primo giro dell'harness l'aveva messa li' e il simulatore del pannello
// l'ha mostrata **in piedi sul fianco sinistro** dello schermo. Non era un
// dettaglio estetico: e' la firma del fatto che «in alto sul DISPLAY» non e'
// «in alto nel FRAMEBUFFER» quando il quadro viene ruotato di 90 gradi.
// Il giocatore vede
//        schermo(px, py) = fb(x = DG_W - 1 - py, y = px)
// — la stessa relazione in tutti e due i modi (col PPA che ruota o col monitor
// girato fisicamente: cambia CHI ruota, non cosa si vede). Quindi una barra
// ORIZZONTALE in alto sul display e' una striscia **VERTICALE al bordo DESTRO**
// del buffer, e la sua lunghezza si misura lungo DG_H (che e' la LARGHEZZA del
// display), non lungo DG_W. Stesso errore gia' pagato sui player autonomi dello
// SPINNERINO ([[feedback_barra_volume_player_autonomi]]) e su Raiden.
//
// ⚠️ Questa versione disegna DENTRO fb ed e' il RIPIEGO: si usa solo quando il
// PPA non scrive direttamente sul pannello (vedi dg_vol_bar_pannello).
static void dg_draw_vol_bar(void)
{
    if (!bt_vol_mode()) return;
    // misure VISTE DAL GIOCATORE, le stesse di Raiden
    const int BW = 200, BH = 9;
    const int BX = (DG_H - BW) / 2, BY = 4;      // DG_H = larghezza del display
    const int vfill = BW * bt_vol_pct() / 100;
    for (int y = 0; y < BH; y++) {
        for (int x = 0; x < BW; x++) {
            const bool bordo = (y < 1 || y >= BH - 1 || x < 1 || x >= BW - 1);
            const uint16_t c = bordo ? 0xFFFF : (x < vfill ? 0x07E0 : 0x2104);
            fb[(size_t)(BX + x) * DG_W + (DG_W - 1 - (BY + y))] = c;
        }
    }
}

// ⭐⭐ LA BARRA VERA VA NELLA BANDA NERA DEL PANNELLO, non dentro il gioco, ed
// e' **la stessa funzione di Raiden con le stesse identiche misure assolute**
// (16 di margine, 24 di spessore, 525 di lunghezza). Non e' pigrizia: e'
// esattamente il requisito. Su Xevious la barra era stata rifatta con un altro
// meccanismo tenendo le misure, e il referto dell'utente e' stato «non hai messo
// la barra verde del volume uguale a RAIDEN» ([[feedback_porta_non_riprogettare]]):
// quando una cosa **si vede** e ne esiste una versione che gira sul cabinato, si
// copia per intero — misure, colori E modo di scrivere sul pannello.
//
// Si puo' scrivere direttamente nel framebuffer del pannello perche':
//   - il pannello DSI ha **UN SOLO framebuffer** (jd9165_lcd.h: «num_fbs=1»);
//   - il PPA riscrive solo il rettangolo del gioco, quindi la banda resta com'e'
//     fra un quadro e l'altro — ed e' per questo che non lampeggia.
// ⚠️ Si ridisegna **solo quando cambia qualcosa**: senza quel controllo sarebbero
// 1,1 MB di cache da sincronizzare a ogni quadro per una barra ferma.
//
// GEOMETRIA. Col monitor girato di 90 gradi in senso antiorario la riga in ALTO
// per il giocatore e' la COLONNA a fx massimo, e il suo asse orizzontale corre
// lungo fy. Da cui una striscia verticale a destra. ⭐ Qui c'e' spazio con
// comodo: il gioco occupa fx 112..911, quindi la banda destra e' fx 912..1023 e
// la barra sta a fx 984..1007.
static void dg_vol_bar_pannello(void)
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

static void dg_render(void)
{
    dg_build_palette();

    // ⚠️ ToaClearScreen(**0x120**): il colore di fondo di Dogyuun NON e' la
    // prima voce della palette come in Batsugun, e' la 0x120.
    {
        const uint16_t bg = pal565[0x120];
        uint32_t *p = (uint32_t *)fb;
        const uint32_t v2 = ((uint32_t)bg << 16) | bg;
        for (size_t i = 0; i < (size_t)DG_W * DG_H / 2; i++) p[i] = v2;
    }

    dg_prepare_tiles();
    dg_prepare_sprites();

    // ⭐⭐ L'ORDINE DEI DUE CHIP — il ramo `nMode == 2` di ToaRenderGP9001().
    // ⚠️ E' PIU' SEMPLICE di quello di Batsugun (`nMode == 3`), non uguale: li'
    // FBNeo deve indovinare col trucco sugli scroll chi dei due va sotto, qui
    // l'ordine e' fisso — **prima TUTTO il chip 1, poi TUTTO il chip 0**.
    // Portarsi dietro il ramo di Batsugun darebbe una scena con i piani nel
    // verso sbagliato senza nessun errore ([[feedback_costante_del_primo_caso]]).
    for (int p = 0; p < 16; p++) {
        dg_render_tile_queue(1, p);
        dg_render_sprite_queue(1, p);
    }
    for (int p = 0; p < 16; p++) {
        dg_render_tile_queue(0, p);
        dg_render_sprite_queue(0, p);
    }

    // ⚠️ Solo il RIPIEGO: quando il PPA scrive direttamente sul pannello la
    // barra la disegna dg_vol_bar_pannello() nella banda nera, molto piu' vicina
    // al bordo dello schermo (dentro fb sarebbero 4 px di GIOCO, cioe' 10 px di
    // schermo piu' i 112 di banda: la barra sembrerebbe «troppo bassa», che e'
    // esattamente il referto avuto su Raiden).
    if (!ppa_direct) dg_draw_vol_bar();
}

// ============================================================ bus del 68000
// Il contatore di cicli serve al bit di vblank: il gioco lo LEGGE per
// sincronizzarsi (qui non ci sono interrupt, vedi la testa del file), quindi
// deve cambiare DURANTE il quadro e non solo alla fine.
static int64_t frame_cycles_base = 0;
static uint32_t i7hk = 0;      // contatore letto a 0x700000

// ⭐⭐⭐ IDLE-SKIP, ed e' ESATTO, non un'approssimazione.
// L'harness ha contato **6.405 letture del bit di vblank per quadro**: il gioco
// non ha interrupt (vedi la testa del file) e si sincronizza girando a vuoto in
// un ciclo di tre istruzioni finche' il bit non cambia. A ~28 cicli per giro
// sono ~180.000 dei 268.283 cicli del quadro spesi ad ASPETTARE, cioe' i due
// terzi del costo del 68000 — che la ripartizione dell'harness da' come la voce
// piu' grossa del quadro.
//
// ⭐ Perche' si puo' saltare senza perdere niente: `dg_run_frame()` esegue il
// quadro in DUE fette, e **dentro ciascuna il bit non cambia mai** (nella prima
// vale sempre 0, nella seconda sempre 1). Quindi un ciclo che aspetta quel bit
// non puo' uscirne prima della fine della fetta: i cicli che si saltano sono
// tutti e soli quelli che il 68000 passerebbe a girare a vuoto. Non e' una
// stima — e' la stessa proprieta' che rende corretto l'idle-skip di 1944.
//
// Il contatore si azzera a ogni scrittura in memoria (un ciclo d'attesa non ne
// fa) e all'inizio di ogni fetta.
//
// ⭐⭐ LA SOGLIA E' 1024, E NON E' IL MASSIMO RISPARMIO: e' il punto migliore
// del compromesso, MISURATO su 3.000 quadri con `mk_battest.py` confrontando
// l'impronta di OGNI quadro con e senza ([[feedback_ottimizzare_contando_accessi]]:
// una ottimizzazione dev'essere provabilmente equivalente).
//
//   soglia | cicli 68000/quadro |  % del budget | quadri diversi su 3.000
//   -------|--------------------|---------------|------------------------
//   spento |     268.297        |     100%      |        —
//      64  |      90.415        |      34%      |      123
//     256  |      97.799        |      36%      |       27
//   **1024**|    **121.122**    |    **45%**    |      **3**
//    4096  |     208.808        |      78%      |        0
//
// ⚠️ **NON e' equivalente al 100%, e va detto.** Le differenze non sono immagini
// sbagliate — l'insieme dei quadri distinti e' IDENTICO in tutte le prove, zero
// immagini che compaiano in una versione e non nell'altra — sono la DURATA di
// una sola schermata dell'attract (l'avviso «for use in Japan only»), che una
// pausa contata a giri di ciclo invece che a quadri fa allungare. Con 1024 sono
// **3 quadri su 3.000, cioe' 0,05 s**, e tutto il resto — selezione della
// navicella e partita al livello 1 compresi — e' bit per bit identico.
// Con 4096 la differenza sparisce del tutto ma il risparmio scende al 22%, che
// non basta a recuperare i quadri persi.
#ifndef DG_IDLE_SKIP
#define DG_IDLE_SKIP 1
#endif
#if DG_IDLE_SKIP
#ifndef IDLE_SOGLIA
#define IDLE_SOGLIA 1024
#endif
static int idle_letture = 0;
#define IDLE_AZZERA() (idle_letture = 0)
#else
#define IDLE_AZZERA() ((void)0)
#endif

static inline int dg_in_vblank(void)
{
    CONTA(dg_c_vbl);
    const int c = (int)(m68k_cycles_run() + frame_cycles_base);
#if DG_IDLE_SKIP
    if (++idle_letture >= IDLE_SOGLIA) { idle_letture = 0; m68k_end_timeslice(); }
#endif
    return (c >= CYC_VBLANK) ? 1 : 0;
}

static inline uint32_t rd16(uint32_t a)
{
    if (a < PRG_SIZE)                          return (prg[a] << 8) | prg[a + 1];
    if (a >= 0x100000 && a < 0x104000)         { const uint32_t o = a & 0x3FFE; return (mainram[o] << 8) | mainram[o + 1]; }
    if ((a & 0xFF0000) == 0x210000)            return shareram[(a / 2) & 0x7FFF];
    if (a >= 0x400000 && a < 0x401000)         { const uint32_t o = a & 0xFFE; return (palram[o] << 8) | palram[o + 1]; }
    switch (a) {
        case 0x200010: return in_p1;
        case 0x200014: return in_p2;
        case 0x200018: return in_sys;
        case 0x300004: return *(const uint16_t *)(gp_ram[0] + (gp_ptr[0] << 1));
        case 0x300006: return *(const uint16_t *)(gp_ram[0] + (gp_ptr[0] << 1) + 2);
        case 0x500004: return *(const uint16_t *)(gp_ram[1] + (gp_ptr[1] << 1));
        case 0x500006: return *(const uint16_t *)(gp_ram[1] + (gp_ptr[1] << 1) + 2);
        case 0x30000c: return dg_in_vblank();      // dogyuunReadByte 0x30000D
        // ⭐ Dogyuun legge qui un contatore che deve CAMBIARE a ogni lettura
        // (in Batsugun bastava tornare 0). Trascritto da dogyuunReadWord.
        case 0x700000: {
            i7hk++;
            uint16_t st = (uint16_t)(0xFFFF - (i7hk & 0xFF));
            if (i7hk & 1) st &= 0x00FF;
            return st;
        }
    }
    return 0;
}

// scrittura di UNA word sui registri video. ⚠️ Il puntatore di VRAM avanza da
// solo a ogni scrittura: e' cosi' che il gioco riempie le tilemap.
static inline void gp_write_ram(int i, uint16_t v)
{
    *(uint16_t *)(gp_ram[i] + (gp_ptr[i] << 1)) = v;
    gp_ptr[i] = (gp_ptr[i] + 1) & 0x1FFF;
}

static inline void wr16(uint32_t a, uint32_t v)
{
    IDLE_AZZERA();
    if (a >= 0x100000 && a < 0x104000) { const uint32_t o = a & 0x3FFE; mainram[o] = v >> 8; mainram[o + 1] = v; return; }
    if ((a & 0xFF0000) == 0x210000)    { shareram[(a / 2) & 0x7FFF] = (uint8_t)v; return; }
    if (a >= 0x400000 && a < 0x401000) { const uint32_t o = a & 0xFFE; palram[o] = v >> 8; palram[o + 1] = v; return; }
    switch (a) {
        // ⚠️ `& 0x1FFF` come ToaGP9001SetRAMPointer: alcuni giochi (Dogyuun in
        // particolare, dice il commento di FBNeo) scrivono il puntatore FUORI
        // dalla VRAM e la scheda maschera i bit alti. Senza la maschera si
        // scriverebbe oltre il buffer.
        case 0x300000: gp_ptr[0] = v & 0x1FFF; return;
        case 0x300004: case 0x300006: gp_write_ram(0, (uint16_t)v); return;
        case 0x300008: gp_regnum[0] = v & 0xFF; return;
        case 0x30000c: gp_reg[0][gp_regnum[0]] = (uint16_t)v; return;
        case 0x500000: gp_ptr[1] = v & 0x1FFF; return;
        case 0x500004: case 0x500006: gp_write_ram(1, (uint16_t)v); return;
        case 0x500008: gp_regnum[1] = v & 0xFF; return;
        case 0x50000c: gp_reg[1][gp_regnum[1]] = (uint16_t)v; return;
    }
}

// ⭐ LA LINEA DI RESET DEL V25, ed e' il pezzo che fa partire il suono.
// Il 68000 scrive il programma del V25 dentro la RAM condivisa TENENDOLO IN
// RESET, e solo alla fine alza il bit 5. `v25_held` lo legge il task audio.
static volatile int      v25_held = 1;
static volatile uint32_t v25_reset_req = 0;

static inline void dg_coin_sound_reset_w(uint8_t data)
{
    const int held = (~data & 0x20) ? 1 : 0;
    if (!v25_held && held) v25_reset_req++;    // running -> reset: azzeralo
    v25_held = held;
}

static unsigned int dg_r8(unsigned int a)
{
    if ((a & 0xFF0000) == 0x210000) return shareram[(a / 2) & 0x7FFF];
    switch (a) {
        case 0x200011: return in_p1;
        case 0x200015: return in_p2;
        case 0x200019: return in_sys;
        case 0x30000d: return dg_in_vblank();
    }
    const uint32_t w = rd16(a & ~1u);
    return (a & 1) ? (w & 0xFF) : (w >> 8);
}

static unsigned int dg_r16(unsigned int a) { return rd16(a); }
static unsigned int dg_r32(unsigned int a) { return (rd16(a) << 16) | rd16(a + 2); }

static void dg_w8(unsigned int a, unsigned int v)
{
    IDLE_AZZERA();
    if ((a & 0xFF0000) == 0x210000) { shareram[(a / 2) & 0x7FFF] = (uint8_t)v; return; }
    if (a == 0x20001c || a == 0x20001d) { dg_coin_sound_reset_w((uint8_t)v); return; }
    if (a >= 0x100000 && a < 0x104000) { mainram[a & 0x3FFF] = (uint8_t)v; return; }
    if (a >= 0x400000 && a < 0x401000) { palram[a & 0xFFF] = (uint8_t)v; return; }
}

static void dg_w16(unsigned int a, unsigned int v) { wr16(a, v); }
static void dg_w32(unsigned int a, unsigned int v) { wr16(a, v >> 16); wr16(a + 2, v); }

// ⚠️ L'ack DEVE abbassare la linea, o l'interrupt si ripresenta all'infinito
// (difetto gia' pagato su Toki). `CPU_IRQSTATUS_AUTO` di FBNeo fa esattamente
// questo: alza e lascia che l'acknowledge la riabbassi.
static int dg_int_ack(int level) { (void)level; m68k_set_irq(0); return M68K_INT_ACK_AUTOVECTOR; }

static const M68kBus DG_BUS = {
    dg_r8, dg_r16, dg_r32, dg_w8, dg_w16, dg_w32, dg_int_ack
};

// ============================================================ MSM6295
// Trascritto da MAME (okim6295.cpp + okiadpcm.cpp) come su strider.cpp — stesso
// chip, stesse tabelle. ⚠️ QUI IL PIN 7 E' **BASSO** (MAME:
// `OKIM6295(config, m_oki, 32_MHz_XTAL/8, okim6295_device::PIN7_LOW)`), quindi
// il divisore e' **165** e non 132: 4.000.000/165 = 24.242 Hz. E nessuno lo
// cambia a caso — su Dogyuun non c'e' nessun registro per il pin 7.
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
static uint32_t oki_acc = 0;             // 16.16: passo del chip verso i 32 kHz
static uint32_t oki_step_fp = 0;
static int32_t  oki_last = 0;

// ⚠️ Diversi da Batsugun (4 MHz /165): qui MSM6295Init(0, 1041667/132, 1),
// cioe' pin 7 **ALTO** e clock 1,041667 MHz -> 7891 Hz.
#define OKI_CLOCK   1041667              // 25 MHz / 24
#define OKI_DIV     132                  // pin 7 ALTO

static void oki_reset(void)
{
    memset(oki_v, 0, sizeof(oki_v));
    oki_command = -1;
    oki_acc = 0; oki_last = 0;
    oki_step_fp = (uint32_t)(((uint64_t)(OKI_CLOCK / OKI_DIV) << 16) / PCE_SAMPLERATE);
}

static inline int oki_rom_byte(uint32_t a) { return oki_rom ? oki_rom[a & (OKI_ROM_SIZE - 1)] : 0; }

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
        // STOP: qui la maschera delle voci parte dal bit 3, non dal 4.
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

// ============================================================ suono: V25 + YM2151
#define AUD_RATE      PCE_SAMPLERATE     // 32000, clock dell'I2S/ES8311
#define YM_CLOCK      3375000            // 27 MHz / 8
// ⚠️ 12,5 MHz (25 MHz / 2 sulla scheda) diviso ancora 2 dentro il chip:
// 6,25 MHz, non gli 8 di Batsugun.
#define V25_HZ        6250000            // 12,5 MHz diviso 2 dentro il chip
#define AUD_CHUNK     64                 // campioni per blocco (2 ms)
// cicli V25 per campione in virgola fissa 16.16: 6.250.000/32.000 = 195,3
#define V25_CYC_PER_SAMPLE_FP ((uint32_t)(((uint64_t)V25_HZ << 16) / AUD_RATE))
// ⭐ I GUADAGNI, e da dove vengono. MAME instrada YM2151 e OKI **allo stesso
// livello** (`add_route(ALL_OUTPUTS, "mono", 0.5)` per tutti e due), quindi qui
// il rapporto fra i due dev'essere **1:1** — a differenza di strider/ghouls,
// dove il CPS-1 li instrada a 0,35 e 0,30. Il valore assoluto 3/4 e' quello gia'
// MISURATO sull'harness di ghouls (picco del YM2151 16852 = -5,8 dBFS, caso
// peggiore 32767*3/4 = 24575: non puo' clippare da solo).
// ⭐ MISURATO sull'harness (25 s di gioco vero, `dogyuun_audio.wav`): RMS 4916,
// 99,9° percentile 22952, e **8 campioni su 1.609.600 arrivano a fondo scala** —
// cioe' lo 0,0005%, che non si sente. I guadagni quindi non vanno abbassati:
// abbassarli farebbe solo perdere dinamica.
// ⭐ ASCOLTATO sul cabinato (30/09): TROPPO FORTE rispetto agli altri giochi.
// Portati da 3/4 a 1/2 (-3,5 dB), YM e OKI INSIEME: il rapporto 1:1 di MAME
// resta quello. Per ritoccarlo si cambiano QUESTI numeratori, non il mix.
#define AUD_GAIN_NUM  1
#define AUD_GAIN_DEN  2
#define OKI_GAIN_NUM  1
#define OKI_GAIN_DEN  2

static void     *ym       = nullptr;
static uint8_t   ym_addr  = 0;
static bool      audio_ok = false;
// ⚠️ i buffer del YM2151 sono a 32 BIT, non 16: in ym2151.h `SAMP` e'
// `stream_sample_t` = INT32. Allocandoli a 16 bit, ym2151_update_one scrive il
// doppio dei byte e sfonda l'heap (crash gia' pagato su ghouls).
static int32_t  *ym_l = nullptr, *ym_r = nullptr, *oki_buf = nullptr;
static int16_t  *aud_out = nullptr;

// ------------------------------------------------------------ bus del V25
// v25_mem: 00000-00001 YM2151, 00004 MSM6295, 80000-87fff RAM condivisa
// ripetuta ogni 32 KB fino a fine memoria.
static unsigned char v25_r8(unsigned int a)
{
    if (a >= 0x80000) return shareram[a & 0x7FFF];
    switch (a) {
        case 0x00001: return (unsigned char)ym2151_read_status(ym);
        case 0x00004: return oki_read();
    }
    return 0;
}

static void v25_w8(unsigned int a, unsigned char v)
{
    if (a >= 0x80000) { shareram[a & 0x7FFF] = v; return; }
    switch (a) {
        case 0x00000: ym_addr = v; return;
        case 0x00001: ym2151_write_reg(ym, ym_addr, v); return;
        case 0x00004: oki_write(v); return;
    }
}

// ⭐ Le "porte" del V25 sono i suoi PIEDINI, e su questa scheda ci stanno
// attaccati i dip switch: PT = DSWA, P0 = DSWB, P1 = i ponticelli di REGIONE
// (nibble alto). Tutti NEGATI, come in MAME (`.exor(0xff)`).
static unsigned char v25_in8(unsigned int p)
{
    switch (p) {
        // ⚠️ SCAMBIATE rispetto a Batsugun: MAME collega pt_in a **DSWB** e
        // p0_in a **DSWA** (su Batsugun e' il contrario). Sbagliarle non da'
        // nessun errore: da' impostazioni di gioco a caso.
        case V25_PORT_PT: return (unsigned char)(dsw_b ^ 0xFF);
        case V25_PORT_P0: return (unsigned char)(dsw_a ^ 0xFF);
        case V25_PORT_P1: return (unsigned char)((dsw_jmpr << 4) ^ 0xFF);
    }
    return 0;
}

static void v25_out8(unsigned int p, unsigned int v) { (void)p; (void)v; }

static const NecBus DG_V25_BUS = {
    nullptr, 0, 0,          // niente finestra diretta: il V25 esegue dalla RAM
    v25_r8, v25_w8, v25_r8, v25_in8, v25_out8
};

// ⭐⭐⭐ LA TABELLA DI DECIFRATURA DEL V25 (`nitro_decryption_table`).
// Il chip sonoro di Dogyuun e' un «TS-002-MACH TOA PLAN»: un V25 che esegue
// **opcode cifrati**. Non e' un dato delle ROM — il programma glielo scrive
// dentro il 68000 in chiaro e a decifrarlo e' il chip — quindi la tabella sta
// qui e non nel convertitore. Il core la applica in `fetchop()`.
//
// ⚠️ VERIFICATA CONTRO DUE FONTI, e non coincidevano: MAME
// (`toaplan_v25_tables.h`) e FBNeo (`d_dogyuun.cpp`) **differiscono in 4 byte**
// — 0x4B, 0x75, 0xA4, 0xE6 — dove FBNeo ha 0x90 (NOP, il suo riempimento per le
// voci ignote) e MAME ha un opcode vero. Guardando le righe di marcatori di
// MAME, che annotano ogni voce con la routine in cui compare, **quelle quattro
// sono le uniche senza marcatore**: sono voci che nessun gioco usa mai. Le due
// tabelle sono quindi equivalenti in pratica; si tiene quella di MAME perche' e'
// strettamente piu' completa ([[feedback_verify_against_source_not_copy]]: due
// fonti indipendenti, e quando divergono si capisce PERCHE' prima di scegliere).
static unsigned char DG_NITRO[256] = {
    0x1b, 0x56, 0x75, 0x88, 0x8c, 0x06, 0x58, 0x72, 0x83, 0x86, 0x36, 0x1a, 0x5f, 0xd3, 0x8c, 0xe9,   // 00
    0x22, 0x0f, 0x03, 0x2a, 0xeb, 0x2a, 0xf9, 0x0f, 0xa4, 0xbd, 0x75, 0xf3, 0x4f, 0x53, 0x8e, 0xfe,   // 10
    0x87, 0xe8, 0xb1, 0x8d, 0x36, 0xb5, 0x43, 0x73, 0x2a, 0x5b, 0xf9, 0x02, 0x24, 0x8a, 0x03, 0x80,   // 20
    0x86, 0x8b, 0xd1, 0x3e, 0x8d, 0x3e, 0x58, 0xfb, 0xc3, 0x79, 0xbd, 0xb7, 0x8a, 0xe8, 0x0f, 0x81,   // 30
    0xb7, 0xd0, 0x8b, 0xeb, 0xff, 0xb8, 0x90, 0x8b, 0x5e, 0xa2, 0x90, 0xc1, 0xab, 0xb4, 0x80, 0x59,   // 40
    0x87, 0x72, 0xb5, 0xbd, 0xb0, 0x88, 0x50, 0x0f, 0xfe, 0xd2, 0xc3, 0x90, 0x8a, 0x90, 0xf9, 0x75,   // 50
    0x1a, 0xb3, 0x74, 0x0a, 0x68, 0x24, 0xbb, 0x90, 0x75, 0x47, 0xfe, 0x2c, 0xbe, 0xc3, 0x88, 0xd2,   // 60
    0x3e, 0xc1, 0x8c, 0x33, 0x0f, 0x4f, 0x8b, 0x90, 0xb9, 0x1e, 0xff, 0xa2, 0x3e, 0x22, 0xbe, 0x57,   // 70
    0x81, 0x3a, 0xf6, 0x88, 0xeb, 0xb1, 0x89, 0x8a, 0x32, 0x80, 0x0f, 0xb1, 0x48, 0xc3, 0x68, 0x72,   // 80
    0x53, 0x02, 0xc0, 0x02, 0xe8, 0xb4, 0x74, 0xbc, 0x90, 0x58, 0x0a, 0xf3, 0x75, 0xc6, 0x90, 0xe8,   // 90
    0x26, 0x50, 0xfc, 0x8c, 0x06, 0xb1, 0xc3, 0xd1, 0xeb, 0x83, 0xa4, 0xbf, 0x26, 0x4b, 0x46, 0xfe,   // a0
    0xe2, 0x89, 0xb3, 0x88, 0x03, 0x56, 0x0f, 0x38, 0xbb, 0x0c, 0x90, 0x0f, 0x07, 0x8a, 0x8a, 0x33,   // b0
    0xfe, 0xf9, 0xb1, 0xa0, 0x45, 0x36, 0x22, 0x5e, 0x8a, 0xbe, 0xc6, 0xea, 0x3c, 0xb2, 0x1e, 0xe8,   // c0
    0x90, 0xeb, 0x55, 0xf6, 0x8a, 0xb0, 0x5d, 0xc0, 0xbb, 0x8d, 0xf6, 0xd0, 0xd1, 0x88, 0x4d, 0x90,   // d0
    0x51, 0x51, 0x74, 0xbd, 0x32, 0xd1, 0xc6, 0xd2, 0x53, 0xc7, 0xab, 0x36, 0x50, 0xe9, 0x33, 0xb3,   // e0
    0x2e, 0x05, 0x88, 0x59, 0x74, 0x74, 0x22, 0x8e, 0x8a, 0x8a, 0x36, 0x08, 0x0f, 0x45, 0x90, 0x2e,   // f0
};

static void dg_audio_init(void)
{
    ym_l    = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_INTERNAL);
    ym_r    = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_INTERNAL);
    oki_buf = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_INTERNAL);
    aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!ym_l || !ym_r || !oki_buf || !aud_out) return;

    ym = ym2151_init(YM_CLOCK, AUD_RATE);
    if (!ym) return;
    ym2151_reset_chip(ym);
    oki_reset();

    nec_bus_set(NEC_BUS_CPU_V25, &DG_V25_BUS);
    nec_bus_select(NEC_BUS_CPU_V25);
    v25Init(0, V25_CHIP, 12500000);     // clock PRIMA del divisore interno
    v25_open(0);
    // ⭐⭐ IL PROGRAMMA DEL V25 E' CIFRATO (Batsugun era in chiaro).
    v25_set_decode(DG_NITRO);
    v25_reset();

    audio_pce_begin();
    audio_ok = true;
}

// Task audio sul CORE 0 (l'emulazione sta sul core 1). E' l'audio a dare il
// tempo al V25, non il video: audio_pce_write e' BLOCCANTE finche' il DMA non
// consuma, quindi i 32000 campioni/s scandiscono da soli il clock della CPU
// sonora e dei due chip.
// ⭐ Il V25 avanza a fette di 8 campioni (2000 cicli), non a fine blocco: chi
// scrive sul YM2151 e sull'OKI e' lui, e i due chip vengono resi subito dopo
// ([[feedback_chip_deve_avanzare_a_ogni_accesso]]).
// ⭐ UN BLOCCO, in una funzione a parte: e' il pezzo che l'harness offline
// (`mk_battest.py`) chiama direttamente per produrre il WAV. Cosi' cio' che si
// ascolta sul PC e' **lo stesso codice** che gira sul device, non una copia che
// col tempo diverge ([[feedback_verify_against_source_not_copy]]).
static void dg_audio_block(void)
{
    static uint32_t acc = 0;
    static uint32_t last_reset = 0;

    // il 68000 ha chiesto un reset della CPU sonora?
    const uint32_t rq = v25_reset_req;
    if (rq != last_reset) { last_reset = rq; v25_reset(); }

    for (int s = 0; s < AUD_CHUNK; s += 8) {
        acc += V25_CYC_PER_SAMPLE_FP * 8;
        const int cyc = (int)(acc >> 16);
        acc &= 0xffff;
        // ⚠️ Finche' il 68000 lo tiene in reset il V25 NON deve girare: la RAM
        // condivisa in quel momento contiene il programma a meta'.
        if (!v25_held) v25_execute(cyc);
    }

    SAMP *bufs[2] = { (SAMP *)ym_l, (SAMP *)ym_r };
    ym2151_update_one(ym, bufs, AUD_CHUNK);
    oki_update(oki_buf, AUD_CHUNK);

    // mix stereo -> I2S. La write blocca: e' il nostro orologio.
    // L'OKI e' MONO e va su tutti e due i canali, come sulla scheda.
    for (int i = 0; i < AUD_CHUNK; i++) {
        const int o = oki_buf[i] * OKI_GAIN_NUM / OKI_GAIN_DEN;
        int l = ym_l[i] * AUD_GAIN_NUM / AUD_GAIN_DEN + o;
        int r = ym_r[i] * AUD_GAIN_NUM / AUD_GAIN_DEN + o;
        if (l >  32767) l =  32767; if (l < -32768) l = -32768;
        if (r >  32767) r =  32767; if (r < -32768) r = -32768;
        aud_out[i * 2]     = (int16_t)l;
        aud_out[i * 2 + 1] = (int16_t)r;
    }
    audio_pce_write(aud_out, AUD_CHUNK);
}

static void dg_audio_task(void *arg)
{
    (void)arg;
    for (;;) {
        nec_bus_select(NEC_BUS_CPU_V25);
        dg_audio_block();
    }
}

// ============================================================ scala + blit
static void dg_scale(void)
{
#if DG_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};
        op.in.buffer          = fb;
        op.in.pic_w           = DG_W; op.in.pic_h   = DG_H;
        op.in.block_w         = DG_W; op.in.block_h = DG_H;
        op.in.block_offset_x  = 0;    op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? DG_OX : 0;
        op.out.block_offset_y = direct ? DG_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = DG_ROT_PPA;
        // ⚠️ Le due scale sono nel verso del GIOCO, l'uscita in quello del
        // PANNELLO: con 90/270 gli assi si incrociano ([[ppa_srm_ordine_operazioni]]).
        // Qui il fattore e' lo stesso sui due assi (2,5), quindi il calcolo
        // torna in entrambe le modalita' senza casi particolari.
#if DG_PANNELLO_GIRATO
        op.scale_x            = (float)GW / (float)DG_W;   // 2.5 = 40/16
        op.scale_y            = (float)GH / (float)DG_H;   // 2.5 = 40/16
#else
        op.scale_x            = (float)GH / (float)DG_W;   // x del gioco -> altezza
        op.scale_y            = (float)GW / (float)DG_H;   // y del gioco -> larghezza
#endif
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) { ppa_direct = direct; return; }
        ppa_ok = false;
    }
#endif
    // ---- ripiego software. ⚠️ La geometria e' scritta in DUE posti (la
    // costante DG_ROT_PPA e questo ciclo): vanno cambiati INSIEME, o si prende
    // un difetto che si vede solo quando il PPA fallisce, cioe' quasi mai
    // ([[feedback_costante_del_primo_caso]]).
    ppa_direct = false;
    if (!gamebuf) return;
#if DG_PANNELLO_GIRATO
    const uint32_t xstep = ((uint32_t)DG_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)DG_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)y * ystep) >> 16) * DG_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
#else
    // rotazione di 90 gradi ANTIORARIA: uscita(dx,dy) = gioco(gx,gy) con
    // gx = dy scalata, gy = (GW-1-dx) scalata.
    const uint32_t xstep = ((uint32_t)DG_H << 16) / GW;   // lungo la y del gioco
    const uint32_t ystep = ((uint32_t)DG_W << 16) / GH;   // lungo la x del gioco
    for (int y = 0; y < GH; y++) {
        const uint32_t gx = ((uint32_t)y * ystep) >> 16;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        for (int x = 0; x < GW; x++) {
            const uint32_t gy = ((uint32_t)(GW - 1 - x) * xstep) >> 16;
            dst[x] = fb[(size_t)gy * DG_W + gx];
        }
    }
#endif
}

static void dg_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(DG_OX, DG_OY, DG_OX + GW, DG_OY + GH, gamebuf);
}

// ============================================================ testo/errori
static void dg_text_direct(int x, int y, const char *s, uint16_t fg, int SC)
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

static void dg_fatal(const char *msg)
{
    lcd.clear_fb_black();
    dg_text_direct(60, 200, TR("DOGYUUN - ERRORE", "DOGYUUN - ERROR"), 0xF800, 4);
    dg_text_direct(60, 280, msg, 0xFFFF, 2);
    dg_text_direct(60, 340, TR("Lanciare romconv_dogyuun.py e copiare", "Run romconv_dogyuun.py and copy"), 0x8C51, 2);
    dg_text_direct(60, 370, TR("la cartella dogyuun in /dogyuun/ sulla SD.", "the dogyuun folder to /dogyuun/ on the SD."), 0x8C51, 2);
    dg_text_direct(60, 430, TR("FIRE = torna al menu", "FIRE = back to menu"), 0xFFE0, 2);
    uint8_t prev = bt_get_buttons();
    for (;;) {
        const uint8_t b = bt_get_buttons(), e = b & ~prev; prev = b;
        if (e & (B_FIRE | B_START)) break;
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    esp_restart();
}

// ============================================================ caricamento
static bool dg_load(char *err, size_t errlen)
{
    if (!sd_mount_ready()) { snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED")); return false; }

    prg = (uint8_t *)heap_caps_malloc(PRG_SIZE, MALLOC_CAP_SPIRAM);
    if (!prg) { snprintf(err, errlen, TR("PSRAM ESAURITA (code)", "PSRAM FULL (code)")); return false; }
    memset(prg, 0xff, PRG_SIZE);
    if (sd_read_exact("/sdcard/dogyuun/code.bin", prg, PRG_SIZE) != PRG_SIZE) {
        snprintf(err, errlen, TR("MANCA/ERRATO /dogyuun/code.bin", "MISSING/BAD /dogyuun/code.bin")); return false;
    }

    static const char *ROMF[2]  = { "/sdcard/dogyuun/gp0.bin",   "/sdcard/dogyuun/gp1.bin" };
    static const char *ATTRF[2] = { "/sdcard/dogyuun/attr0.bin", "/sdcard/dogyuun/attr1.bin" };
    for (int i = 0; i < 2; i++) {
        const uint32_t sz = GP_ROM_SIZE[i];
        gp_rom[i] = (uint8_t *)heap_caps_malloc(sz, MALLOC_CAP_SPIRAM);
        if (!gp_rom[i]) { snprintf(err, errlen, TR("PSRAM ESAURITA (gp%d)", "PSRAM FULL (gp%d)"), i); return false; }
        if (sd_read_exact(ROMF[i], gp_rom[i], sz) != (size_t)sz) {
            snprintf(err, errlen, TR("MANCA/ERRATO /dogyuun/gp%d.bin", "MISSING/BAD /dogyuun/gp%d.bin"), i); return false;
        }
        gp_attr[i] = (uint8_t *)heap_caps_malloc(sz >> 5, MALLOC_CAP_SPIRAM);
        if (!gp_attr[i]) { snprintf(err, errlen, TR("PSRAM ESAURITA (attr%d)", "PSRAM FULL (attr%d)"), i); return false; }
        if (sd_read_exact(ATTRF[i], gp_attr[i], sz >> 5) != (size_t)(sz >> 5)) {
            snprintf(err, errlen, TR("MANCA/ERRATO /dogyuun/attr%d.bin", "MISSING/BAD /dogyuun/attr%d.bin"), i); return false;
        }
        gp_max_tile[i]   = (sz - 1) >> 7;
        gp_max_sprite[i] = (sz - 1) >> 5;
    }

    // ⛔ NIENTE toppa sui "rubbish tiles": quella di ToaInitGP9001 vale solo per
    // `nMode == 3`, cioe' per Batsugun. Applicarla qui cancellerebbe 16 tile
    // BUONI di Dogyuun — e' una costante del primo caso che NON va portata.

    oki_rom = (uint8_t *)heap_caps_calloc(1, OKI_ROM_SIZE, MALLOC_CAP_SPIRAM);
    if (!oki_rom) { snprintf(err, errlen, TR("PSRAM ESAURITA (oki)", "PSRAM FULL (oki)")); return false; }
    if (sd_read_exact("/sdcard/dogyuun/oki.bin", oki_rom, OKI_ROM_SIZE) != OKI_ROM_SIZE) {
        snprintf(err, errlen, TR("MANCA/ERRATO /dogyuun/oki.bin", "MISSING/BAD /dogyuun/oki.bin")); return false;
    }
    return true;
}

static bool dg_alloc(char *err, size_t errlen)
{
    // Tutto cio' che il 68000 e il V25 toccano a ogni istruzione va in RAM
    // INTERNA: sono 100 KB in tutto. Le code dei tile (128 KB per chip) invece
    // in PSRAM — si scrivono e si rileggono in modo sequenziale una volta per
    // quadro ([[feedback_ottimizzare_contando_accessi]]: contano gli accessi,
    // non i byte).
    if (!mainram)  mainram  = (uint8_t *)heap_caps_calloc(1, RAM_SIZE, MALLOC_CAP_INTERNAL);
    if (!shareram) shareram = (uint8_t *)heap_caps_calloc(1, SHARE_SIZE, MALLOC_CAP_INTERNAL);
    if (!palram)   palram   = (uint8_t *)heap_caps_calloc(1, PAL_SIZE, MALLOC_CAP_INTERNAL);
    if (!pal565)   pal565   = (uint16_t *)heap_caps_calloc(PAL_ENTRIES, 2, MALLOC_CAP_INTERNAL);
    if (!mainram || !shareram || !palram || !pal565) {
        snprintf(err, errlen, TR("RAM INTERNA ESAURITA", "INTERNAL RAM FULL")); return false;
    }
    for (int i = 0; i < 2; i++) {
        // VRAM dei due chip: la scrive il 68000 una parola per volta attraverso
        // la porta 0x300004/0x500004 (migliaia di accessi per quadro) -> INTERNA.
        if (!gp_ram[i])       gp_ram[i]       = (uint8_t *)heap_caps_calloc(1, GP_RAM_SIZE, MALLOC_CAP_INTERNAL);
        if (!spr_buf_data[i]) spr_buf_data[i] = (uint8_t *)heap_caps_calloc(1, 0x800 * 2, MALLOC_CAP_INTERNAL);
        if (!gp_ram[i] || !spr_buf_data[i]) {
            snprintf(err, errlen, TR("RAM INTERNA ESAURITA (video %d)", "INTERNAL RAM FULL (video %d)"), i); return false;
        }
        // ⚡ Code degli sprite (16 KB) e dei tile (128 KB) in **PSRAM**: si
        // riempiono e si rileggono in modo sequenziale UNA volta per quadro
        // (~500 e ~2000 accessi), mentre la RAM interna serve a chi ci va
        // 150.000 volte ([[feedback_ottimizzare_contando_accessi]]: non conta
        // quanta memoria si sposta, conta quanti accessi la toccano).
        if (!sprq_data[i])  sprq_data[i]  = (uint8_t **)heap_caps_calloc(0x10 * 0x101, sizeof(uint8_t *), MALLOC_CAP_SPIRAM);
        if (!tileq_data[i]) tileq_data[i] = (uint32_t *)heap_caps_calloc(TILEQ_WORDS, 4, MALLOC_CAP_SPIRAM);
        if (!sprq_data[i] || !tileq_data[i]) { snprintf(err, errlen, TR("PSRAM ESAURITA (code %d)", "PSRAM FULL (code %d)"), i); return false; }
    }

    // tabelle di Musashi in PSRAM (576 KB: non stanno nella DRAM interna)
    if (!m68k_jump) m68k_jump = heap_caps_calloc(1, M68K_JUMP_SIZE, MALLOC_CAP_SPIRAM);
    if (!m68k_cyc)  m68k_cyc  = heap_caps_calloc(1, M68K_CYC_SIZE,  MALLOC_CAP_SPIRAM);
    if (!m68k_jump || !m68k_cyc) { snprintf(err, errlen, TR("PSRAM ESAURITA (tabelle 68000)", "PSRAM FULL (68000 tables)")); return false; }
    return true;
}

// ============================================================ input
// Le tre porte sono ATTIVE ALTE (dogyuunReadByte restituisce DrvInput[] cosi'
// com'e', senza negarlo): bit 0..3 = direzioni, 4..6 = i tre pulsanti.
//   IN0/IN1: b0 SU, b1 GIU', b2 SINISTRA, b3 DESTRA, b4/b5/b6 pulsanti 1/2/3
//   IN2 (di sistema): b0 SERVIZIO, b1 TILT, b3 GETTONE 1, b4 GETTONE 2,
//                     b5 START 1, b6 START 2
// ⭐ Su Dogyuun il pulsante 1 spara e il 2 lancia la bomba; il 3 non e' usato
// dalla versione normale (lo aggiunge la Special Version come autofire).
static void dg_read_inputs(void)
{
    const uint8_t b = bt_get_buttons();
    uint8_t p1 = 0, sys = 0;
    if (b & B_UP)    p1 |= 0x01;
    if (b & B_DOWN)  p1 |= 0x02;
    if (b & B_LEFT)  p1 |= 0x04;
    if (b & B_RIGHT) p1 |= 0x08;
    if (b & B_FIRE)  p1 |= 0x10;
    if (b & B_EXTRA) p1 |= 0x20;
    if (b & B_COIN)  sys |= 0x08;
    if (b & B_START) sys |= 0x20;
    // ToaClearOpposites: due direzioni opposte insieme non esistono sul mobile
    if ((p1 & 0x03) == 0x03) p1 &= ~0x03;
    if ((p1 & 0x0C) == 0x0C) p1 &= ~0x0C;
    in_p1 = p1; in_p2 = 0; in_sys = sys;
}

// ============================================================ esecuzione CPU
// ⭐ Il quadro si esegue in DUE tratti perche' il gioco legge il bit di vblank:
// al confine si bufferizzano gli sprite, esattamente dove lo fa DrvFrame()
// (`if (!bVBlank && nNext > nToaCyclesVBlankStart)`).
// ⚠️ Nessun interrupt: vedi la testa del file.
static void dg_run_frame(void)
{
    frame_cycles_base = 0;
    IDLE_AZZERA();
    const int c1 = m68k_execute(CYC_VBLANK);
    frame_cycles_base = CYC_VBLANK;
    dg_buffer_sprites();
    // ⭐ IRQ 4 a vblank. **Batsugun non ne aveva nessuno** (in FBNeo la riga e'
    // dentro un `#if 0`), Dogyuun si': `SekSetIRQLine(4, CPU_IRQSTATUS_AUTO)`.
    // E' la differenza che, non portata, lascerebbe il gioco fermo.
    m68k_set_irq(4);
    IDLE_AZZERA();
    const int c2 = m68k_execute(CYC_FRAME - CYC_VBLANK);
    // quanti cicli ha DAVVERO eseguito il 68000: con l'idle-skip sono molti meno
    // di CYC_FRAME, ed e' la misura del guadagno. Fuori dall'harness sparisce.
    CONTAN(dg_c_cyc, (unsigned long)(c1 + c2)); (void)c1; (void)c2;
}

// ============================================================ task
static void dg_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };

    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)DG_W * DG_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();
    // scritta di caricamento unica per tutti i giochi ARCADE, centrata
    dg_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                   TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    if (!dg_alloc(err, sizeof(err))) dg_fatal(err);
    if (!dg_load(err, sizeof(err)))  dg_fatal(err);

    memset(gp_reg, 0, sizeof(gp_reg));
    gp_ptr[0] = gp_ptr[1] = 0;
    gp_regnum[0] = gp_regnum[1] = 0;
    for (int i = 0; i < 8; i++) gp_tilebank[i] = (uint32_t)i << 15;
    spr_toggle = 0;
    dg_buffer_sprites();
    dg_buffer_sprites();
    v25_held = 1; v25_reset_req = 0;

#if DG_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    // ⚠️ m68k_set_tables() PRIMA di m68k_init(): e' init che costruisce la
    // tabella dei salti, e senza puntatori validi scriverebbe a indirizzo 0.
    m68k_bus_set(&DG_BUS);
    m68k_set_tables(m68k_jump, m68k_cyc);
    m68k_init();
    m68k_set_cpu_type(M68K_CPU_TYPE_68000);
    m68k_pulse_reset();

    bt_input_begin();

    // ⛔⛔⛔ L'AUDIO SI SERVE **PRIMA** DEL FRAMEBUFFER. Il framebuffer un
    // ripiego in PSRAM ce l'ha (si perde velocita'), le tabelle del YM2151 e i
    // buffer DMA dell'I2S NO — e chi non ha ripiego va servito per primo
    // ([[feedback_audio_muto_e_ram_interna]]).
    // ⚠️ La create resta DOPO dg_load(): il task audio legge `shareram` e la ROM
    // dell'OKI, farlo partire prima sarebbe rumore o un crash.
    dg_audio_init();
    if (audio_ok) {
        // ⭐ esito CONTROLLATO: lo stack di un task non ha ripiego in PSRAM, e
        // una create fallita in silenzio accusa la cosa sbagliata
        // ([[feedback_stack_task_prenotato_per_primo]]).
        if (xTaskCreatePinnedToCore(dg_audio_task, "dg_audio", 8192,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            audio_ok = false;
    }
    if (!audio_ok) {
        char m[64];
        snprintf(m, sizeof m, TR("AUDIO KO - RAM INTERNA LIBERA %luK, MAX %luK", "AUDIO KO - FREE INTERNAL RAM %luK, MAX %luK"),
                 (unsigned long)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                 (unsigned long)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
        dg_text_direct(40, LCD_V_RES / 2 + 80, m, 0xF800, 3);
        vTaskDelay(pdMS_TO_TICKS(4000));
    }

    // ---- E SOLO ORA IL FRAMEBUFFER, con quello che resta ----------------
    const size_t free_int_kb = heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024;
    if (free_int_kb > fb_sz / 1024 + 48)
        fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    fb_internal = (fb != nullptr);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    if (!fb || !gamebuf) esp_restart();
    memset(fb, 0, fb_sz); memset(gamebuf, 0, gb_sz);

    lcd.clear_fb_black();

    uint32_t frames = 0, fcount = 0, fps10 = 0;
    int64_t  t_fps = esp_timer_get_time();
    int64_t  start_held_since = 0;
    (void)fps10; (void)fb_internal;

    for (;;) {
        const int64_t t0 = esp_timer_get_time();

        dg_read_inputs();
        dg_run_frame();
        dg_render();
        dg_scale();
        dg_flush();
        // la barra nella banda nera: solo se il PPA ha scritto sul pannello
        if (ppa_direct) dg_vol_bar_pannello();

        frames++; fcount++;
        if (esp_timer_get_time() - t_fps >= 1000000) {
            fps10 = frames * 10; frames = 0; t_fps = esp_timer_get_time();
        }

        // USCITA: START TENUTO 3 SECONDI (START e' un pulsante del gioco)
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

void dogyuun_start(void)
{
    // stack generoso come gli altri emulatori (il core YM2151 e i renderer
    // sforano i 4 KB classici)
    xTaskCreatePinnedToCore(dg_task, "dogyuun", 16384, nullptr, 5, nullptr, 1);
}

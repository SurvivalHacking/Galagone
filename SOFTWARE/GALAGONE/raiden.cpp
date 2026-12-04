// ============================================================================
// raiden.cpp — RAIDEN (Seibu Kaihatsu, 1990), set `raidenj` (Japan).
// 13° gioco del menu GIOCHI ARCADE. ROM da SD, schermo VERTICALE.
//
// HARDWARE (MAME src/mame/seibu/raiden.cpp, FBNeo src/burn/drv/pst90s/d_raiden.cpp):
//   2 x NEC V30 @ 10 MHz (20 MHz / 2), memoria CONDIVISA
//   Z80A @ 3,579545 MHz con ROM CIFRATA dal custom SEI80BU
//   YM3812 @ 3,579545 MHz + OKI MSM6295 @ 1 MHz / 132 (pin 7 alto)
//   video 256x224 (schermo 256x256, visibile da y=16), 59,60 Hz, monitor ROT270
//
// ⭐⭐ E' IL PRIMO GIOCO x86 DEL PROGETTO. Il core V30 sta in cpus/nec/ (portato
// da FBNeo) e il bus in nec_bus.cpp — vedi li' per il perche' di ogni scelta.
// Il core 8088 di VirtualXT (cpus/vxt/, Dragon's Lair II) NON andava: non ha il
// V30 e vive dentro un PC XT intero.
//
// ⭐ COSA E' TRASCRIZIONE E DA DOVE (niente e' stato "ricostruito a memoria"):
//   - mappe di memoria, video, sprite, scroll  -> d_raiden.cpp di FBNeo,
//     incrociate con main_map/sub_map di MAME: coincidono.
//   - modulo sonoro Seibu (latch, IRQ RST10/RST18, banco, porte 0x4000-0x401b)
//     -> seibusnd.cpp di FBNeo + seibusound.cpp di MAME.
//   - MSM6295 -> okim6295.cpp di MAME, gia' trascritto in strider.cpp e
//     mazinger.cpp: qui e' la stessa copia, SENZA banchi (Raiden ha 64 KB di
//     campioni e il chip ne indirizza 256: nessuna commutazione).
//   - guscio (task, PPA, caricamento da SD, barra del volume, uscita col
//     long-press) -> mazinger.cpp, che e' l'altro gioco verticale.
//
// ⛔⛔ L'UNICO PUNTO IN CUI MI SONO SCOSTATO DA FBNeo, e perche':
// gli OPCODE del Z80 nella finestra bancata (0x8000-0xFFFF). FBNeo li prende dal
// flusso DATI (`ZetMapArea(0x8000,0xffff, 2, SeibuZ80ROM+...)`), MAME no: il
// SEI80BU e' mappato su TUTTO lo spazio 0x0000-0xFFFF, con `data_r` per le
// letture e `opcode_r` per i fetch, banco compreso
// (raiden_sound_map / raiden_sound_decrypted_opcodes_map). Qui si segue MAME,
// cioe' l'hardware: costa zero (il convertitore produce gia' i due flussi) e se
// il driver sonoro dovesse mai eseguire dal banco, la versione di FBNeo
// sbaglierebbe. Nel caso opposto le due scelte danno lo stesso risultato.
//
// ⭐ La decifratura delle ROM (V30 e Z80) NON e' qui: la fa UNA VOLTA
// romconv_raiden.py, che scrive su SD dati gia' in chiaro. Le due formulazioni
// (MAME a word, FBNeo a byte) sono state implementate entrambe e confrontate:
// 0 byte diversi su 655.360.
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
  #define RA_HAS_PPA 1
#else
  #define RA_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"     // il semaforo che aspetta il PPA (vedi ra_scale)

#include "board_config.h"
#include "jd9165_lcd.h"
#include "sd_rom.h"
#include "input_bt.h"
#include "font8x8.h"
#include "audio_pce.h"
#include "cpus/z80/Z80.h"
#include "z80_bus.h"
#include "raiden.h"

// fmopl.c (core OPL di MAME). ⚠️ BUILD_YM3812 e' stato acceso in fmopl.h per
// questo gioco: prima il file compilava il solo YM3526 (Bubble Bobble).
// ⚠️ mamedef.h PRIMA di fmopl.h: l'header usa UINT32/stream_sample_t e non se li
// tira dentro da solo (in boblbobl.cpp ci arrivava di rimbalzo da fm.h).
extern "C" {
#include "mamedef.h"
#include "fmopl.h"
}

// core NEC V30
extern "C" {
#include "cpus/nec/nec.h"
}
#include "nec_bus.h"

// ⭐⭐ L'IDE compila tutto a **-Os**. Qui dentro stanno i quattro disegni
//    (fondo, sprite, intermedio, testo), il ripiego software della scala e il
//    modulo sonoro Seibu: e' il codice piu' caldo del gioco dopo il core V30.
//    Gli altri porting pesanti del progetto lo fanno gia' (outrun.cpp,
//    neogeo.cpp, cps1944.cpp, xevious.cpp); raiden.cpp era rimasto indietro,
//    ed e' proprio la cosa che [[m68k_ottimizzazioni_cabinatone]] dice di
//    controllare «per ogni nuovo file con cicli per pixel o bus di CPU».
//    ⚠️ Non cambia la semantica: il quadro disegnato e' lo stesso byte per byte,
//    cambia solo il codice generato.
#pragma GCC optimize("O2")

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
// Il quadro come lo disegna la scheda e' ORIZZONTALE 256x224: lo schermo e'
// 256x256 e la finestra visibile parte da y=16 (MAME: set_visarea(0, 255, 16,
// 239)). E' per questo che tutte le funzioni di disegno fanno "- 16" sulla y.
#define RA_W 256
#define RA_H 224
// ⭐⭐ ROTAZIONE, e NON e' quella di Mazinger Z. Il monitor e' verticale:
// l'immagine da mostrare e' 224x256. Il PPA del P4 ruota in senso ANTIORARIO
// (driver/ppa.h: "Rotation (counter-clockwise)"), quindi:
//     MAME ROT90  (orario)  ->  PPA 270      <- Mazinger Z
//     MAME ROT270 (orario)  ->  PPA  90      <- **Raiden**
// e i due giochi verticali del progetto ruotano quindi in versi OPPOSTI.
// ⛔ Non e' una deduzione: il primo giro dell'harness, fatto col 270 copiato da
// mazinger.cpp, ha dato la schermata del titolo CAPOVOLTA (testo leggibile solo
// girando il PNG di 180 gradi). Il verso l'ha deciso l'immagine, non il
// ragionamento — ed e' esattamente la costante del primo caso rimasta dentro
// copiando il guscio ([[feedback_costante_del_primo_caso]]).

// ============================================================================
// ⭐⭐ DUE MODI DI RIEMPIRE IL PANNELLO. Si sceglie con la riga qui sotto, ed e'
// l'UNICA cosa da toccare: il disegno, il bus e l'audio non sanno niente della
// rotazione.
//
//   RA_PANNELLO_GIRATO 0 — pannello nella posizione normale (orizzontale).
//       Ruota il PPA, e il gioco verticale sta in una striscia in mezzo:
//       **420x560**, con 302 px di bande nere per lato.
//
//   RA_PANNELLO_GIRATO 1 — il monitor viene girato FISICAMENTE di 90 gradi per
//       questo gioco (richiesta dell'utente, 2026-08-12: «gira solo questo
//       gioco»). Allora la rotazione la fa il pannello e il PPA non ne deve fare
//       nessuna: il quadro resta ORIZZONTALE e si puo' ingrandire fino a
//       **784x588**, che visto dal giocatore col monitor girato e' **588x784**.
//       ⚡ 460.992 pixel contro 235.200: **quasi il doppio** (1,96x), e il lato
//       corto del pannello e' usato al **98%** (588 su 600).
//
// Le misure non sono a caso: il PPA scala a passi di 1/16, quindi entrambi i
// fattori devono essere multipli esatti di 1/16, e il monitor verticale vero
// vuole il rapporto 3:4. Le uniche misure intere che soddisfano tutt'e due:
//     girato:      784 = 256 * 49/16   e   588 = 224 * 42/16   -> 4:3 ESATTO
//     non girato:  560 = 256 * 35/16   e   420 = 224 * 30/16   -> 3:4 ESATTO
// e in entrambi i casi e' **la piu' grande possibile**: quella dopo sfora i
// 600 px del lato corto del pannello.
//
// ⚠️ VERSO DELLA ROTAZIONE FISICA: con la modalita' 1 il pannello va girato di
// 90 gradi in senso **ANTIORARIO** (il bordo ALTO va a SINISTRA). Girandolo
// dall'altra parte l'immagine esce capovolta: si mette
// `PPA_SRM_ROTATION_ANGLE_180` al posto di `..._0` e non si tocca altro.
// ⚠️ Girando il monitor si gira TUTTO: menu e altri dodici giochi restano
// coricati. E' voluto: il pannello si gira solo per giocare a Raiden.
// ============================================================================
#define RA_PANNELLO_GIRATO 1

#if RA_PANNELLO_GIRATO
  // il pannello ruota, il PPA no: il gioco resta orizzontale nel framebuffer
  #define RA_ROT_PPA PPA_SRM_ROTATION_ANGLE_0
  #define GW    784
  #define GH    588
#else
  // ⭐⭐ ROTAZIONE DEL PPA, e NON e' quella di Mazinger Z. Il PPA del P4 ruota in
  // senso ANTIORARIO (driver/ppa.h: "Rotation (counter-clockwise)"), quindi:
  //     MAME ROT90  (orario)  ->  PPA 270      <- Mazinger Z
  //     MAME ROT270 (orario)  ->  PPA  90      <- **Raiden**
  // cioe' i due giochi verticali del progetto ruotano in versi OPPOSTI.
  // ⛔ Non e' una deduzione: il primo giro dell'harness, fatto col 270 copiato
  // da mazinger.cpp, ha dato la schermata del titolo CAPOVOLTA (leggibile solo
  // girando il PNG di 180 gradi). Il verso l'ha deciso l'immagine
  // ([[feedback_costante_del_primo_caso]]).
  #define RA_ROT_PPA PPA_SRM_ROTATION_ANGLE_90
  #define GW    420
  #define GH    560
#endif
#define RA_OX ((LCD_H_RES - GW) / 2)     // girato 120, non girato 302
#define RA_OY ((LCD_V_RES - GH) / 2)     // girato   6, non girato  20

// ============================================================================
// ⚡ OVERLAY DELLE PRESTAZIONI — 1 = acceso, 0 = spento (e a costo zero).
// E' uno STRUMENTO DI MISURA PERMANENTE, messo una volta: non un flash
// diagnostico. [[feedback_no_debug_static_only]] vieta il ciclo
// misura->flash->misura->flash, ma chiede esattamente questo — un indicatore
// stabile da cui leggere la RIPARTIZIONE, per poi applicare tutti gli
// interventi insieme in UN solo flash.
// Si disegna nella BANDA NERA del pannello (vedi ra_perf_overlay).
// ============================================================================
// ⚡ SPENTO il 2026-08-13 a ottimizzazione conclusa, su richiesta dell'utente:
// serviva a decidere dove intervenire, non a giocare. Da spento non costa NIENTE
// (misurato: 176 byte di globali e 1.368 di flash fra le due compilazioni), e
// rimetterlo a 1 lo fa ricomparire tale e quale — misure, colori e posizione
// nella banda sono tutte ancora qui sotto.
#define RA_FPS_OVERLAY 0

// PACING: 59,60 Hz "verified on PCB" (MAME) -> 16778 us
#define RA_SPEED_PCT 100
#define FRAME_US     (16778 * 100 / RA_SPEED_PCT)
#define V30_HZ       10000000
// ⛔⛔ CICLI PER QUADRO, PER OGNI CPU: 10.000.000 / 59,6 = **167.785**.
// Qui c'era scritto `V30_HZ / 596 * 10 / 10`, che vale **16.778**: il `*10/10`
// si annulla e resta una divisione per 596 invece che per 59,6. Dieci volte
// meno cicli = gioco a un decimo della velocita', ed e' esattamente il referto
// dell'utente al primo flash («attract mode molto lento»).
// ⚠️ Non e' saltato all'occhio perche' 16778 e' ANCHE il valore giusto di
// FRAME_US (microsecondi per quadro a 59,6 Hz): due grandezze diverse che per
// sbaglio davano lo stesso numero, quindi il refuso "sembrava" coerente.
// La forma giusta moltiplica PRIMA di dividere (100.000.000 sta in un int32).
#define CYC_FRAME    (V30_HZ * 10 / 596)          // 167785 cicli per CPU
// FBNeo fa 400 fette per quadro alternando le due CPU. Non e' un dettaglio:
// le due V30 si parlano attraverso 4 KB di RAM CONDIVISA, e con fette troppo
// lunghe una vedrebbe i dati dell'altra "vecchi" di mezzo quadro.
#define INTERLEAVE   400

// ------------------------------------------------------------------- memoria
#define ROM0_SIZE   0x60000      // V30 principale, mappata a 0xA0000-0xFFFFF
#define ROM1_SIZE   0x40000      // V30 secondaria, mappata a 0xC0000-0xFFFFF
#define RAM0_SIZE   0x07000
#define RAM1_SIZE   0x02000
#define SHARE_SIZE  0x01000
#define SPRRAM_SIZE 0x01000
#define TXTRAM_SIZE 0x00800
#define BGRAM_SIZE  0x00800
#define FGRAM_SIZE  0x00800
#define PALRAM_SIZE 0x01000      // 0x800 colori
#define PAL_N       0x800
#define SND_SIZE    0x20000      // Z80: dati e opcode, due file da 128 KB
#define OKI_SIZE    0x10000
#define TXT_RAW     0x10000      // grezza da SD
#define TXT_SIZE    0x20000      // espansa a 1 byte/pixel
#define GFX_RAW     0x80000
#define GFX_SIZE    0x100000     // 4096 tile 16x16 espansi a 1 byte/pixel

static uint8_t  *rom0 = nullptr, *rom1 = nullptr;
static uint8_t  *ram0 = nullptr, *ram1 = nullptr, *shareram = nullptr;
static uint8_t  *sprram = nullptr, *txtram = nullptr, *bgram = nullptr, *fgram = nullptr;
static uint8_t  *palram = nullptr;
static uint16_t *pal565 = nullptr;
static uint8_t  *gfx_txt = nullptr, *gfx_bg = nullptr, *gfx_fg = nullptr, *gfx_spr = nullptr;
static uint8_t  *snd_rom = nullptr, *snd_op = nullptr, *oki_rom = nullptr;

// ---------------------------------------------------------- registri video
static uint8_t  scroll[8];
static uint8_t  layer_enable = 0;        // bit0 fondo, 1 intermedio, 2 testo, 3 sprite
static uint16_t in_port[4] = { 0, 0, 0, 0 };   // P1, P2, DSW1, DSW2 (attivi ALTI)

// video
static uint16_t *fb = nullptr, *gamebuf = nullptr;
static size_t    fb_sz = 0, gb_sz = 0;
// ⭐ dove e' finito il framebuffer: e' un dato di salute, non un dettaglio —
// in PSRAM il video costa molto di piu' (misurato: il video e' il 19% del
// totale). Mostrato sulla schermata di caricamento.
static bool      fb_interno = false;
// stack del task audio, PRENOTATO prima del framebuffer (vedi ra_task)
#define RA_AUD_STACK 8192
static StaticTask_t  ra_aud_tcb;
static StackType_t  *ra_aud_stack = nullptr;
static void     *panel_fb = nullptr;
#if RA_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
static bool ppa_ok = false;
// ⚡⚡ PPA NON BLOCCANTE. Il PPA e' un acceleratore HARDWARE: con
// PPA_TRANS_MODE_BLOCKING il core 1 restava fermo ad aspettarlo — 5,3 ms per
// quadro MISURATI sul device con l'overlay, cioe' il 18% del lavoro totale
// buttato in un'attesa. Avviandolo e basta, quel tempo si sovrappone
// all'emulazione del quadro DOPO (19 ms), e l'attesa vera diventa zero.
// ⚠️ Il prezzo e' una regola di sequenza da rispettare: finche' il PPA non ha
// finito, `fb` NON si tocca (lo sta leggendo) e la banda del pannello NEMMENO
// (le sincronizzazioni della cache lavorano su righe intere, che attraversano il
// rettangolo che il PPA sta scrivendo). Per questo nel ciclo l'attesa sta
// **subito prima** del disegno, e barra del volume e overlay vengono dopo di
// essa. Nessun buffer in piu': l'unica cosa che cambia e' l'ordine.
static SemaphoreHandle_t ppa_fatto = nullptr;
static volatile bool     ppa_in_corso = false;
static bool              ppa_async = false;   // spento se la registrazione fallisce

// gira in contesto di INTERRUZIONE: solo la Give, niente altro.
static bool IRAM_ATTR ra_ppa_done(ppa_client_handle_t c, ppa_event_data_t *d, void *ud)
{
    (void)c; (void)d;
    BaseType_t sveglia = pdFALSE;
    xSemaphoreGiveFromISR((SemaphoreHandle_t)ud, &sveglia);
    return sveglia == pdTRUE;
}

// Aspetta che il PPA abbia finito. Da chiamare PRIMA di riscrivere `fb` o la
// banda del pannello. Se il PPA e' bloccante non fa niente.
static void ra_ppa_attendi(void)
{
    if (!ppa_in_corso) return;
    // ⚠️ Timeout di sicurezza: un semaforo che non arriva non deve poter
    // piantare il gioco per sempre — al massimo si perde un quadro.
    xSemaphoreTake(ppa_fatto, pdMS_TO_TICKS(100));
    ppa_in_corso = false;
}
#else
static inline void ra_ppa_attendi(void) {}
#endif
static bool ppa_direct = false;

#if RA_FPS_OVERLAY
// ⭐ Blocchi audio prodotti, contati DAL TASK AUDIO (core 0) e letti dal ciclo
// di emulazione (core 1): `volatile` perche' attraversa i due core. Il ritmo
// atteso e' AUD_RATE/AUD_CHUNK = 1000 al secondo, ed e' l'unico modo di vedere
// dall'esterno se il task audio sta in pari — la firma di
// [[feedback_task_audio_indietro_watchdog]] (musica lenta E riavvii sono lo
// stesso difetto). Basta un contatore monotono: la corsa in lettura e' benigna.
static volatile uint32_t ra_aud_blocchi = 0;
#endif

// ============================================================ palette
// CalcCol() di d_raiden.cpp. Il formato e' xBGR444 (MAME:
// PALETTE(...).set_format(palette_device::xBGR_444, 2048)): 4 bit per canale,
// replicati per riempire gli 8 bit.
static inline uint16_t raiden_rgb565(uint16_t c)
{
    unsigned r = (c & 0x000F) << 4; r |= r >> 4;
    unsigned g = (c & 0x00F0);      g |= g >> 4;
    unsigned b = (c & 0x0F00) >> 4; b |= b >> 4;
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

// ⚡ La palette si converte IN SCRITTURA, non a ogni pixel: le scritture sono
// poche decine per quadro, i pixel ~57.000 ([[feedback_ottimizzare_contando_accessi]]).
static inline void pal_touch(uint32_t e)          // e = indice di COLORE (0..0x7FF)
{
    if (!pal565 || e >= PAL_N) return;
    pal565[e] = raiden_rgb565((uint16_t)(palram[e * 2] | (palram[e * 2 + 1] << 8)));
}

static void pal_rebuild(void)
{
    for (uint32_t e = 0; e < PAL_N; e++) pal_touch(e);
}

// ============================================================ disegno
// Le quattro funzioni di d_raiden.cpp (drawBackground, drawForeground,
// drawSprites, drawText), trascritte. Differenza di forma e una sola: qui si
// scrive direttamente in RGB565 leggendo la LUT, invece di riempire un buffer
// di indici e convertirlo dopo (BurnTransferCopy). Il risultato per pixel e'
// identico, si risparmia un passaggio su 57.344 pixel.
//
// La grafica e' gia' espansa a 1 byte/pixel al caricamento:
//   tile 16x16 t, riga y, colonna x  ->  gfx[t * 256 + y * 16 + x]
//   carattere  c, riga y, colonna x  ->  gfx_txt[c * 64 + y * 8 + x]
#define TRASP 15                 // colore trasparente della grafica Seibu

static inline void ra_put(int x, int y, uint16_t c)
{
    fb[(size_t)y * RA_W + x] = c;
}

// Un tile 16x16. `trasp` < 0 = opaco (il fondo si disegna cosi': copre tutto).
static void draw16(const uint8_t *gfx, uint32_t code, int sx, int sy,
                   int flipx, int flipy, int palbase, int trasp)
{
    const uint8_t *src = gfx + ((size_t)(code & 0xFFF) << 8);

    // ⚡ VIA RAPIDA per il tile INTERAMENTE dentro lo schermo e non specchiato:
    // e' il caso della grande maggioranza dei tile (lo schermo ne contiene 16x14
    // pieni contro una manciata a cavallo del bordo), e permette di togliere DUE
    // confronti per pixel — cioe' ~250.000 confronti per quadro fra fondo e
    // piano intermedio. Il risultato e' identico pixel per pixel: e' lo stesso
    // ciclo con le condizioni gia' risolte fuori.
    // La tabella dei colori si ancora una volta sola: `palbase + px` non puo'
    // uscire da 0x3FF, cioe' e' sempre dentro pal565 (0x800 voci).
    if (sx >= 0 && sx <= RA_W - 16 && sy >= 0 && sy <= RA_H - 16 && !flipx && !flipy) {
        const uint16_t *pal = pal565 + palbase;
        if (trasp < 0) {                                  // opaco: nessun confronto
            for (int y = 0; y < 16; y++) {
                const uint8_t *row = src + y * 16;
                uint16_t *dst = fb + (size_t)(sy + y) * RA_W + sx;
                for (int x = 0; x < 16; x++) dst[x] = pal[row[x]];
            }
        } else {
            const uint8_t t = (uint8_t)trasp;
            for (int y = 0; y < 16; y++) {
                const uint8_t *row = src + y * 16;
                uint16_t *dst = fb + (size_t)(sy + y) * RA_W + sx;
                for (int x = 0; x < 16; x++) {
                    const uint8_t px = row[x];
                    if (px != t) dst[x] = pal[px];
                }
            }
        }
        return;
    }

    // via generale: tile a cavallo del bordo, oppure specchiato
    for (int y = 0; y < 16; y++) {
        const int dy = sy + y;
        if (dy < 0 || dy >= RA_H) continue;
        const uint8_t *row = src + (flipy ? (15 - y) : y) * 16;
        uint16_t *dst = fb + (size_t)dy * RA_W;
        for (int x = 0; x < 16; x++) {
            const int dx = sx + x;
            if (dx < 0 || dx >= RA_W) continue;
            const uint8_t px = row[flipx ? (15 - x) : x];
            if (trasp >= 0 && px == (uint8_t)trasp) continue;
            dst[dx] = pal565[(palbase + px) & (PAL_N - 1)];
        }
    }
}

static void draw_background(void)
{
    // scroll: i registri non sono lineari, sono impacchettati cosi' (FBNeo,
    // ramo non-raidenb). Il bit 4 del primo byte e' il bit 8 dello scroll.
    const int scrollx = ((scroll[2] & 0x10) << 4) | ((scroll[3] & 0x7f) << 1) | ((scroll[3] & 0x80) >> 7);
    const int scrolly = ((scroll[0] & 0x10) << 4) | ((scroll[1] & 0x7f) << 1) | ((scroll[1] & 0x80) >> 7);

    for (int offs = 0; offs < 32 * 32; offs++) {
        int sy = (offs & 0x1f) * 16;
        int sx = (offs / 0x20) * 16;
        sx -= scrollx;                 if (sx < -15) sx += 512;
        sy -= (scrolly + 16) & 0x1ff;  if (sy < -15) sy += 512;
        if (sx >= RA_W || sy >= RA_H) continue;
        const uint16_t v = (uint16_t)(bgram[offs * 2] | (bgram[offs * 2 + 1] << 8));
        draw16(gfx_bg, v & 0x0FFF, sx, sy, 0, 0, ((v & 0xF000) >> 12) * 16 + 0x000, -1);
    }
}

static void draw_foreground(void)
{
    const int scrollx = ((scroll[6] & 0x10) << 4) | ((scroll[7] & 0x7f) << 1) | ((scroll[7] & 0x80) >> 7);
    const int scrolly = ((scroll[4] & 0x10) << 4) | ((scroll[5] & 0x7f) << 1) | ((scroll[5] & 0x80) >> 7);

    for (int offs = 0; offs < 32 * 32; offs++) {
        int sy = (offs & 0x1f) * 16;
        int sx = (offs / 0x20) * 16;
        sx -= scrollx;                 if (sx < -15) sx += 512;
        sy -= (scrolly + 16) & 0x1ff;  if (sy < -15) sy += 512;
        if (sx >= RA_W || sy >= RA_H) continue;
        const uint16_t v = (uint16_t)(fgram[offs * 2] | (fgram[offs * 2 + 1] << 8));
        if ((v & 0x0FFF) == 0) continue;
        draw16(gfx_fg, v & 0x0FFF, sx, sy, 0, 0, ((v & 0xF000) >> 12) * 16 + 0x100, TRASP);
    }
}

// Due passate: `pri` vale 0x40 (sotto il piano intermedio) e 0x80 (sopra).
static void draw_sprites(int pri)
{
    for (int offs = SPRRAM_SIZE - 8; offs >= 0; offs -= 8) {
        if (sprram[offs + 7] != 0x0f) continue;         // sprite non attivo
        if ((sprram[offs + 5] & pri) == 0) continue;

        const int flipx = sprram[offs + 1] & 0x20;
        const int flipy = sprram[offs + 1] & 0x40;
        int sy = sprram[offs + 0] - 16;
        int sx = sprram[offs + 4];
        if (sprram[offs + 5] & 0x01) sx = 0 - (0x100 - sx);   // x negativa

        // ⚡ Sprite del tutto FUORI schermo: si scarta qui invece di entrare in
        // draw16 e pagare 256 controlli per pixel. La lista ne contiene fino a
        // 512 e viene scandita DUE volte (una per priorita'), quindi il
        // risparmio si moltiplica. Non cambia un pixel: quei tile non avrebbero
        // scritto niente comunque.
        if (sx <= -16 || sx >= RA_W || sy <= -16 || sy >= RA_H) continue;

        const int color = sprram[offs + 1] & 0x0f;
        const uint32_t code = (uint32_t)(sprram[offs + 2] | (sprram[offs + 3] << 8)) & 0x0FFF;
        draw16(gfx_spr, code, sx, sy, flipx, flipy, color * 16 + 0x200, TRASP);
    }
}

static void draw_text(void)
{
    for (int offs = 0; offs < 32 * 32; offs++) {
        const int sx = (offs & 0x1f) * 8;
        const int sy = ((offs / 0x20) * 8) - 16;
        if (sy < 0 || sy >= RA_H) continue;
        const uint16_t v = (uint16_t)(txtram[offs * 2] | (txtram[offs * 2 + 1] << 8));
        // il codice del carattere e' a 10 bit: 8 bassi + i due ALTI del word
        const uint32_t code = (uint32_t)((v & 0x00FF) | ((v & 0xC000) >> 6));
        if (code == 0) continue;
        const int palbase = ((v & 0x0F00) >> 8) * 16 + 0x300;

        const uint8_t *src = gfx_txt + ((size_t)code << 6);
        for (int y = 0; y < 8; y++) {
            const int dy = sy + y;
            if (dy < 0 || dy >= RA_H) continue;
            uint16_t *dst = fb + (size_t)dy * RA_W;
            const uint8_t *row = src + y * 8;
            for (int x = 0; x < 8; x++) {
                const uint8_t px = row[x];
                if (px == TRASP) continue;
                const int dx = sx + x;
                if (dx < 0 || dx >= RA_W) continue;
                dst[dx] = pal565[(palbase + px) & (PAL_N - 1)];
            }
        }
    }
}

// Barra verde del volume (COIN tenuto = modalita' volume, vedi input_bt).
// ⚠️ NON DEVE LAMPEGGIARE: si disegna dentro `fb`, come ULTIMA cosa del quadro,
// cosi' passa dal PPA insieme al gioco ([[feedback_vol_bar_no_flicker]]).
//
// ⛔⛔ MA QUI C'E' LA TRAPPOLA, e non c'e' negli altri giochi: **Raiden e'
// VERTICALE**, quindi «in alto sul DISPLAY» non e' «in alto in fb». Il giocatore
// vede
//        schermo(px, py) = fb(x = 255 - py, y = px)
// — la stessa relazione in TUTT'E DUE i modi (col PPA che ruota o col pannello
// girato fisicamente: cambia CHI ruota, non cosa si vede). Quindi una barra
// ORIZZONTALE in alto sul display e' una striscia **VERTICALE al bordo DESTRO**
// del buffer, e la sua lunghezza si misura lungo RA_H (che e' la LARGHEZZA del
// display), non lungo RA_W.
// ⭐ Misurare l'overlay in pixel di GIOCO invece che di SCHERMO e' lo stesso
// errore gia' pagato sui player autonomi dello SPINNERINO
// ([[feedback_barra_volume_player_autonomi]]): li' la barra usciva lunga meta'
// e in mezzo al gioco.
// ⚠️ Questa versione disegna DENTRO fb ed e' il RIPIEGO: si usa solo quando il
// PPA non scrive direttamente sul pannello (vedi ra_vol_bar_pannello).
static void ra_draw_vol_bar(void)
{
    if (!bt_vol_mode()) return;
    // misure VISTE DAL GIOCATORE, le stesse degli altri giochi del progetto
    const int BW = 200, BH = 9;
    const int BX = (RA_H - BW) / 2, BY = 4;      // RA_H = larghezza del display
    const int vfill = BW * bt_vol_pct() / 100;
    for (int y = 0; y < BH; y++) {
        for (int x = 0; x < BW; x++) {
            const bool bordo = (y < 1 || y >= BH - 1 || x < 1 || x >= BW - 1);
            const uint16_t c = bordo ? 0xFFFF : (x < vfill ? 0x07E0 : 0x2104);
            fb[(size_t)(BX + x) * RA_W + (RA_W - 1 - (BY + y))] = c;
        }
    }
}

// ⛔⛔⛔ LA BARRA DI RAIDEN VA NELLA BANDA NERA, NON DENTRO IL GIOCO.
// Referto dell'utente (2026-08-12): «quella di RAIDEN e' troppo bassa».
// Non era un errore di disegno — dentro l'immagine stava a 4 px dal bordo,
// esattamente come negli altri giochi. Il punto e' un altro:
//   altri giochi: immagine 784x588 su 1024x600 -> **6 px** di banda sopra
//   Raiden girato: immagine 588x784 su 600x1024 -> **120 px** di banda sopra
// quindi gli stessi 4 px di gioco diventano ~132 px dal bordo dello SCHERMO
// contro i ~16 px degli altri. La distanza da pareggiare e' quella dal bordo
// dello schermo, non quella dal bordo del gioco.
// ⭐ Percio' la barra si scrive DIRETTAMENTE nel framebuffer del pannello,
// dentro la banda. Si puo' fare perche':
//   - il pannello DSI ha **UN SOLO framebuffer** (jd9165_lcd.h: «num_fbs=1»);
//   - il PPA riscrive solo il rettangolo del gioco, quindi la banda resta com'e'
//     fra un quadro e l'altro.
// ⚠️ E si ridisegna **solo quando cambia qualcosa** (ingresso/uscita dalla
// modalita' volume o riempimento diverso): senza quel controllo sarebbero 1,1 MB
// di cache da sincronizzare a ogni quadro per una barra ferma. E' la stessa
// soluzione gia' collaudata sullo SPINNERINO ([[feedback_barra_volume_player_autonomi]]).
//
// GEOMETRIA. Col pannello girato di 90 gradi il giocatore vede il framebuffer
// ruotato: la sua riga in ALTO e' la COLONNA a fx massimo, e il suo asse
// orizzontale corre lungo fy. Da cui una striscia verticale a destra:
//   fx = 1023 - MARGINE - spessore … 1023 - MARGINE      (distanza dal bordo)
//   fy = centrata sui 600 px del lato corto                (lunghezza)
// Le misure sono quelle degli altri giochi **moltiplicate per la scala**
// (2,625 = 42/16): 4 px -> 16 di margine, 9 -> 24 di spessore, 200 -> 525 di
// lunghezza.
static void ra_vol_bar_pannello(void)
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

#if RA_FPS_OVERLAY
// ============================================================ overlay prestazioni
// ⭐⭐ COSA MOSTRA, e perche' proprio questi numeri:
//
//   FPS  quadri completati nell'ultimo secondo (un decimale).
//        ⛔ **Da solo non basta, ed e' il motivo per cui c'e' tutto il resto**:
//        il ciclo di ra_task e' a passo FISSO (aspetta fino a FRAME_US), quindi
//        finche' si sta in pari segna **59.6 comunque**, sia che avanzi il 40%
//        del tempo sia che ne avanzi l'1%. Gli fps dicono solo QUANDO si e' gia'
//        rotto, non quanto margine resta.
//   CAR  il CARICO: lavoro medio per quadro in percentuale del budget di
//        16,8 ms. **E' il numero che risponde alla domanda «si deve ottimizzare
//        ancora?»**: 60% = largo, 95% = al limite, oltre 100 = quadri persi.
//   PIC  il PICCO del lavoro in un singolo quadro nell'ultimo secondo, in ms.
//        La MEDIA NASCONDE IL PICCO: e' l'errore gia' pagato su Vs. Super
//        Xevious, dove 0,3 righe di media nascondevano punte di 4,3 e l'ipotesi
//        «esclusa» era la causa vera ([[feedback_misurare_anche_cosa_non_cerchi]]).
//        Con CAR 80 e PIC 20 il gioco perde quadri **anche se la media dice che
//        c'e' spazio**.
//   CPU / REN / SCA  la ripartizione in ms: le due V30 (piu' la lettura degli
//        ingressi, che sta nello stesso tratto), il disegno dentro fb,
//        la scala del PPA (piu' il blit, che con ppa_direct non copia niente).
//        ⛔ L'harness sul PC dava 72% / 19% / 9%, ma **li' tutta la memoria costa
//        uguale**: sul device la PSRAM e' molto piu' lenta della RAM interna,
//        quindi la ripartizione VERA e' solo questa. Era gia' scritto fra i
//        limiti dell'harness in [[raiden_cabinatone_port]].
//   AUD  blocchi audio al secondo, attesi **AUD_RATE/AUD_CHUNK = 1000**. Se
//        scende, il task audio non sta in pari: e' la firma di
//        [[feedback_task_audio_indietro_watchdog]] — musica lenta e riavvii sono
//        lo stesso difetto — e senza questo numero non si distingue da un
//        problema di emulazione.
//
// QUANTO COSTA: cinque letture di `esp_timer_get_time()` per quadro (~300 al
// secondo su un registro hardware) e un ridisegno **una volta al secondo**, solo
// se il testo e' cambiato davvero. Niente chiamate costose nel percorso di
// disegno ([[feedback_no_costly_calls_in_render]]).
//
// DOVE: nella BANDA NERA del pannello, **mai dentro fb**. Dentro fb finirebbe
// sotto la scala del PPA insieme al gioco, quindi misurato in pixel di GIOCO
// invece che di SCHERMO — l'errore gia' pagato sui player autonomi dello
// SPINNERINO ([[feedback_barra_volume_player_autonomi]]) e la stessa ragione per
// cui la barra del volume sta in ra_vol_bar_pannello() e non in ra_draw_vol_bar().
// Si puo' scrivere li' perche' il pannello DSI ha UN SOLO framebuffer e il PPA
// riscrive **solo** il rettangolo del gioco: la banda resta com'e' fra un quadro
// e l'altro. Vale in entrambi i casi, PPA diretto o ripiego con lcd_draw_bitmap
// (che pure disegna solo il rettangolo del gioco).
//
// GEOMETRIA. Col pannello girato il giocatore vede lo schermo 600x1024 e il
// gioco occupa py 120..903: la banda **in basso** (py 904..1023) e' tutta libera
// — quella in alto la usa gia' la barra del volume. Senza rotazione il pannello
// e' 1024x600 col gioco al centro (fx 302..721) e si usa la banda di SINISTRA,
// che e' stretta: li' il testo va a scala 1.
#if RA_PANNELLO_GIRATO
  #define PF_SC   2
  #define PF_X   20        // px del GIOCATORE (schermo 600 x 1024)
  #define PF_Y  928        // banda BASSA: il gioco finisce a py 903
  #define PF_DY  26
#else
  #define PF_SC   1
  #define PF_X   12        // pannello 1024 x 600, banda SINISTRA fx 0..301
  #define PF_Y   16
  #define PF_DY  12
#endif

// righe del framebuffer toccate dal disegno: servono a sincronizzare la cache
// UNA volta sola su tutto il blocco invece che riga per riga.
static int pf_fy_min = 0, pf_fy_max = 0;

// Scrive una riga di testo in coordinate del GIOCATORE dentro il framebuffer del
// pannello. NON fa msync: lo fa il chiamante sull'unione delle righe.
// ⚠️ Disegna anche lo SFONDO nero di ogni cella, cosi' il testo nuovo cancella
// il vecchio senza doverci passare sopra due volte; le stringhe hanno lunghezza
// fissa proprio perche' non restino code di quello di prima.
static void ra_text_pannello(int px, int py, const char *s, uint16_t fg)
{
    uint16_t *p = (uint16_t *)panel_fb;
    if (!p) return;
    for (int ci = 0; s[ci]; ci++) {
        char ch = s[ci];
        if (ch < 0x20 || ch > 0x7E) ch = 0x20;
        const uint8_t *g = FONT8X8[ch - 0x20];
        for (int row = 0; row < 8; row++) {
            const uint8_t bits = g[row];
            for (int col = 0; col < 8; col++) {
                const uint16_t c = (bits & (1 << col)) ? fg : 0x0000;
                for (int dy = 0; dy < PF_SC; dy++) {
                    for (int dx = 0; dx < PF_SC; dx++) {
                        const int X = px + (ci * 8 + col) * PF_SC + dx;
                        const int Y = py + row * PF_SC + dy;
#if RA_PANNELLO_GIRATO
                        // il pannello e' girato di 90 gradi in senso antiorario:
                        // la riga in ALTO del giocatore e' la COLONNA a fx
                        // massimo, e il suo asse orizzontale corre lungo fy.
                        // E' la stessa relazione usata da ra_vol_bar_pannello().
                        const int fx = LCD_H_RES - 1 - Y;
                        const int fy = X;
#else
                        const int fx = X, fy = Y;
#endif
                        if (fx < 0 || fx >= LCD_H_RES || fy < 0 || fy >= LCD_V_RES) continue;
                        p[(size_t)fy * LCD_H_RES + fx] = c;
                        if (fy < pf_fy_min) pf_fy_min = fy;
                        if (fy > pf_fy_max) pf_fy_max = fy;
                    }
                }
            }
        }
    }
}

// accumulatori dell'intervallo (un secondo)
static uint32_t pf_cpu = 0, pf_ren = 0, pf_sca = 0;
static uint32_t pf_picco = 0, pf_quadri = 0, pf_aud0 = 0;
static int64_t  pf_t0 = 0;
// le tre righe pronte da disegnare, il loro colore e il flag «c'e' del nuovo».
// Sono qui e non dentro la funzione perche' chi MISURA e chi DISEGNA sono due
// momenti diversi del quadro (vedi il fondo di ra_perf_tick).
static char     pf_r1[40] = "", pf_r2[40] = "", pf_r3[40] = "";
static uint16_t pf_colore = 0x07E0;
static bool     pf_da_disegnare = false;

// Chiamata a FINE QUADRO con i tre tempi in microsecondi. Accumula, e una volta
// al secondo formatta e ridisegna.
// ⚠️ Niente `%f`: su questa build snprintf non formatta i float e la stringa
// esce VUOTA — l'overlay semplicemente non comparirebbe, e il sintomo non nomina
// la causa ([[esp32_arduino_no_float_printf]]). I decimi si fanno a mano.
static void ra_perf_tick(uint32_t us_cpu, uint32_t us_ren, uint32_t us_sca)
{
    const uint32_t us_tot = us_cpu + us_ren + us_sca;
    pf_cpu += us_cpu; pf_ren += us_ren; pf_sca += us_sca;
    if (us_tot > pf_picco) pf_picco = us_tot;
    pf_quadri++;

    const int64_t ora = esp_timer_get_time();
    if (pf_t0 == 0) { pf_t0 = ora; pf_aud0 = ra_aud_blocchi; return; }
    const int64_t dt = ora - pf_t0;
    if (dt < 1000000) return;

    const uint32_t n     = pf_quadri ? pf_quadri : 1;
    const uint32_t fps10 = (uint32_t)((uint64_t)pf_quadri * 10000000ULL / (uint64_t)dt);
    const uint32_t med   = (pf_cpu + pf_ren + pf_sca) / n;
    const uint32_t car   = (uint32_t)((uint64_t)med * 100ULL / (uint64_t)FRAME_US);
    const uint32_t aud   = (uint32_t)((uint64_t)(ra_aud_blocchi - pf_aud0) * 1000000ULL / (uint64_t)dt);
    const uint32_t c10   = pf_cpu / n / 100, r10 = pf_ren / n / 100, s10 = pf_sca / n / 100;
    const uint32_t p10   = pf_picco / 100, q10 = FRAME_US / 100;

    pf_cpu = pf_ren = pf_sca = 0; pf_picco = 0; pf_quadri = 0;
    pf_t0  = ora; pf_aud0 = ra_aud_blocchi;

    // lunghezza FISSA (28 caratteri): una stringa piu' corta della precedente
    // lascerebbe in fondo i caratteri di prima.
    char n1[40], n2[40], n3[40];
    snprintf(n1, sizeof n1, "FPS %2lu.%lu  CAR %3lu%%  AUD %4lu",
             (unsigned long)(fps10 / 10), (unsigned long)(fps10 % 10),
             (unsigned long)car, (unsigned long)aud);
    snprintf(n2, sizeof n2, "CPU %2lu.%lu  REN %2lu.%lu  SCA %2lu.%lu",
             (unsigned long)(c10 / 10), (unsigned long)(c10 % 10),
             (unsigned long)(r10 / 10), (unsigned long)(r10 % 10),
             (unsigned long)(s10 / 10), (unsigned long)(s10 % 10));
    snprintf(n3, sizeof n3, "PIC %2lu.%lu  DI %2lu.%lu ms  %s",
             (unsigned long)(p10 / 10), (unsigned long)(p10 % 10),
             (unsigned long)(q10 / 10), (unsigned long)(q10 % 10),
             fb_interno ? "FB INT" : "FB PSR");

    if (!strcmp(n1, pf_r1) && !strcmp(n2, pf_r2) && !strcmp(n3, pf_r3)) return;
    strcpy(pf_r1, n1); strcpy(pf_r2, n2); strcpy(pf_r3, n3);
    // ⭐ verde quando c'e' margine, giallo sopra l'85%, rosso quando si perdono
    // quadri: il colore si legge da lontano, il numero no.
    pf_colore = (car >= 100) ? 0xF800 : (car >= 85 ? 0xFFE0 : 0x07E0);
    // ⚠️ QUI SI MISURA E BASTA. Il disegno lo fa ra_perf_disegna(), che il ciclo
    // chiama DOPO ra_ppa_attendi(): scrivere adesso vorrebbe dire toccare la
    // banda del pannello mentre il PPA sta ancora scrivendo il rettangolo del
    // gioco, e la sincronizzazione della cache lavora su righe INTERE, che lo
    // attraversano. Separare la misura dal disegno costa un flag e toglie una
    // corsa che si sarebbe vista come sporcizia sullo schermo, a caso.
    pf_da_disegnare = true;
}

// Disegna l'overlay se c'e' qualcosa di nuovo. Da chiamare quando il pannello
// non e' in uso dal PPA (vedi ra_ppa_attendi).
static void ra_perf_disegna(void)
{
    if (!pf_da_disegnare || !panel_fb) return;
    pf_da_disegnare = false;

    pf_fy_min = LCD_V_RES; pf_fy_max = -1;
    ra_text_pannello(PF_X, PF_Y,             pf_r1, pf_colore);
    ra_text_pannello(PF_X, PF_Y + PF_DY,     pf_r2, 0xFFFF);
    ra_text_pannello(PF_X, PF_Y + 2 * PF_DY, pf_r3, 0x8C51);

    // il pannello legge in DMA: una sola sincronizzazione su tutte le righe
    // toccate. Sono ~450 righe una volta al secondo, contro le 525 che la barra
    // del volume sincronizza a ogni scatto del volume.
    if (pf_fy_max >= pf_fy_min)
        esp_cache_msync((uint16_t *)panel_fb + (size_t)pf_fy_min * LCD_H_RES,
                        (size_t)(pf_fy_max - pf_fy_min + 1) * LCD_H_RES * 2,
                        ESP_CACHE_MSYNC_FLAG_DIR_C2M);
}
#endif  // RA_FPS_OVERLAY

// DrvDraw() di d_raiden.cpp: l'ORDINE e' la priorita' fra i piani.
static void ra_render(void)
{
    if (!fb || !pal565) return;
    if (~layer_enable & 1) memset(fb, 0, (size_t)RA_W * RA_H * 2);
    if (layer_enable & 1) draw_background();
    if (layer_enable & 8) draw_sprites(0x40);
    if (layer_enable & 2) draw_foreground();
    if (layer_enable & 8) draw_sprites(0x80);
    if (layer_enable & 4) draw_text();
    // ⭐ dentro fb SOLO se il PPA non sta scrivendo sul pannello: nel caso
    // normale la barra la disegna ra_vol_bar_pannello() nella banda nera, molto
    // piu' in alto (vedi li' il perche').
    if (!ppa_direct) ra_draw_vol_bar();
}

// ============================================================ modulo sonoro Seibu
// seibusnd.cpp di FBNeo / seibusound.cpp di MAME. Il 68000... anzi, il V30
// principale parla col Z80 attraverso due latch da 2 byte e due linee di
// interrupt (RST10 dal YM3812, RST18 dal comando).
//
// ⚠️ ATTRAVERSA I DUE CORE: il Z80 e i chip stanno sul task audio (core 0), le
// V30 sul task di emulazione (core 1). Come in mazinger.cpp lo scambio e' fatto
// di byte e di CONTATORI `volatile`: chi consuma confronta il contatore con la
// sua copia, cosi' non serve nessun lock e non si perde un comando.
static volatile uint8_t  main2sub[2] = { 0, 0 };
static volatile uint8_t  sub2main[2] = { 0, 0 };
static volatile uint8_t  main2sub_pending = 0, sub2main_pending = 0;
static volatile uint32_t rst18_req = 0;        // il V30 chiede l'IRQ del comando
static volatile uint32_t seibu_init_req = 0;   // scrittura a 0x4001 (VECTOR_INIT)
static volatile uint8_t  seibu_coin = 0;       // gettoni: li legge il Z80 (0x4013)

// ⛔⛔⛔ IL GETTONE E' UN IMPULSO BREVE, E VA MISURATO SULL'OROLOGIO DEL Z80.
//
// 1. **E' un impulso, non un livello.** In MAME la porta dei gettoni del modulo
//    Seibu e' dichiarata
//        PORT_BIT( 0x01, IP_ACTIVE_HIGH, IPT_COIN1 ) PORT_IMPULSE(4)
//    (seibusound.h): alla pressione la linea si alza per **4 quadri** e poi
//    ricade, anche se il giocatore tiene premuto. La polarita' e' ATTIVO ALTO.
//
// 2. **Perche' non basta contarlo in quadri.** Il driver sonoro segnala
//    «COIN ERROR WAS DETECTED!!» (stringa vera, in code0.bin+0x5F49C) quando la
//    linea resta attiva per piu' di **48 sue letture** della porta 0x4013: la
//    soglia sta in $2015 e il driver la prende da ($8000), cioe' dalla finestra
//    bancata, all'avvio (`XOR A; CALL $1263` -> banco 0 -> 48). MISURATO con
//    l'harness: il driver legge la gettoniera **3,2 volte per quadro**, quindi
//    la finestra utile e' **~15 quadri**.
//    ⛔ Ma quelle 3,2 letture/quadro sono al ritmo del **Z80**, che gira sul task
//    audio ed e' scandito dall'I2S, cioe' dal TEMPO REALE. Contando l'impulso in
//    quadri dell'EMULAZIONE, se il video non tiene i 59,6 fps quattro quadri
//    durano molto piu' di 67 ms, il Z80 fa molte piu' di 13 letture e si torna
//    sopra la soglia. E' esattamente il secondo referto dell'utente: col
//    gettone gia' a impulso, l'errore si ripresentava.
//    ✅ Cura: la durata la conta il **task audio**, in CAMPIONI (67 ms = 4 quadri
//    a 59,6 Hz), cosi' e' la stessa base dei tempi del Z80 che la legge.
//    L'emulazione si limita a dire "e' stato inserito un gettone".
// ⚠️ Vale per QUALSIASI porting Seibu futuro (Toki, Dynamite Duke, Blood Bros.).
// 👉 Regola generale: **un impulso si misura sull'orologio di CHI LO CONSUMA.**
static volatile uint32_t coin_req = 0;         // alzato dall'emulazione (core 1)
static bool coin_prec = false;

static void ra_coin_tick(bool premuto)
{
    if (premuto && !coin_prec) coin_req++;      // solo sul FRONTE di salita
    coin_prec = premuto;
}

static uint8_t seibu_main_read(uint32_t offset)
{
    switch ((offset >> 1) & 7) {
    case 2: case 3: return sub2main[((offset >> 1) & 7) - 2];
    case 5:         return main2sub_pending ? 1 : 0;
    default:        return 0xff;
    }
}

static void seibu_main_write(uint32_t offset, uint8_t data)
{
    switch ((offset >> 1) & 7) {
    case 0: case 1: main2sub[(offset >> 1) & 1] = data; break;
    case 4:         rst18_req++;                        break;   // RST18_ASSERT
    case 6:         sub2main_pending = 0; main2sub_pending = 1; break;
    default: break;
    }
}

// ============================================================ bus della V30 principale
// main_map di MAME, identica a raidenReadByte/raidenWriteByte di FBNeo.
// ⚡ ORDINE DEI CONFRONTI = PRESTAZIONI. Qui passano tutte le letture della CPU,
// e la piu' frequente di gran lunga e' il **fetch degli opcode dalla ROM**: ogni
// istruzione ne fa almeno una. Testare la ROM per ULTIMA (com'era) costava
// cinque confronti a ogni fetch, milioni di volte al secondo. Metterla per prima
// costa un confronto in piu' alle sole letture di RAM, che sono molte meno.
// E' [[feedback_ottimizzare_contando_accessi]]: non si sposta memoria, si conta
// quante volte al secondo si passa di li'.
static unsigned char ra_r0(unsigned int a)
{
    if (a >= 0xA0000)                return rom0[a - 0xA0000];
    if (a < 0x07000)                 return ram0[a];
    if (a < 0x08000)                 return sprram[a - 0x07000];
    if (a < 0x09000)                 return shareram[a - 0x08000];
    if (a >= 0x0A000 && a <= 0x0A00D) return seibu_main_read(a);
    if (a >= 0x0E000 && a <= 0x0E003) {
        // ingressi, ATTIVI BASSI sul bus (FBNeo: `return ~DrvInput[n]`)
        return (unsigned char)~in_port[a - 0x0E000];
    }
    return 0xFF;
}

static void ra_w0(unsigned int a, unsigned char v)
{
    if (a < 0x07000)                 { ram0[a] = v; return; }
    if (a < 0x08000)                 { sprram[a - 0x07000] = v; return; }
    if (a < 0x09000)                 { shareram[a - 0x08000] = v; return; }
    if (a >= 0x0A000 && a <= 0x0A00D) { seibu_main_write(a, v); return; }
    if (a >= 0x0C000 && a <= 0x0C7FF) { txtram[a - 0x0C000] = v; return; }
    if (a == 0x0E006 || a == 0x0E007) {
        // bit 0-3 = piani abilitati (attivi bassi). Lo specchio dello schermo
        // (flip screen) non e' emulato, come in FBNeo.
        layer_enable = (uint8_t)(~v & 0x0f);
        return;
    }
    // registri di scroll: 8 byte sparsi fra 0x0F002 e 0x0F034
    if (a >= 0x0F000 && a <= 0x0F03F) {
        if ((a & 3) == 2 || (a & 7) == 4)
            scroll[((a >> 2) & 1) | ((a >> 3) & 6)] = v;
        return;
    }
}

// ============================================================ bus della V30 secondaria
// sub_map di MAME / raidenSubWriteByte di FBNeo. Questa CPU possiede la palette
// e le due tilemap; la principale non le vede nemmeno.
static unsigned char ra_r1(unsigned int a)
{
    if (a >= 0xC0000)                return rom1[a - 0xC0000];   // ⚡ il piu' frequente
    if (a < 0x02000)                 return ram1[a];
    if (a < 0x02800)                 return bgram[a - 0x02000];
    if (a < 0x03000)                 return fgram[a - 0x02800];
    if (a < 0x04000)                 return palram[a - 0x03000];
    if (a < 0x05000)                 return shareram[a - 0x04000];
    return 0xFF;
}

static void ra_w1(unsigned int a, unsigned char v)
{
    if (a < 0x02000)                 { ram1[a] = v; return; }
    if (a < 0x02800)                 { bgram[a - 0x02000] = v; return; }
    if (a < 0x03000)                 { fgram[a - 0x02800] = v; return; }
    if (a < 0x04000) {
        const uint32_t o = a - 0x03000;
        palram[o] = v;
        pal_touch(o >> 1);            // converte SOLO il colore toccato
        return;
    }
    if (a < 0x05000)                 { shareram[a - 0x04000] = v; return; }
}

// ⚡ I tre campi della finestra diretta (`rom`, `rom_base`, `rom_end`) si
// riempiono in ra_task(), quando le ROM sono state caricate da SD: prima di
// allora i puntatori non esistono. Vedi nec_bus.h per cosa fa la scorciatoia.
static NecBus RA_BUS0 = { nullptr, 0, 0, ra_r0, ra_w0, nullptr, nullptr, nullptr };
static NecBus RA_BUS1 = { nullptr, 0, 0, ra_r1, ra_w1, nullptr, nullptr, nullptr };

// ============================================================ MSM6295
// Trascritto da mazinger.cpp/strider.cpp (che vengono da okim6295.cpp di MAME).
// ⭐ Qui SENZA banchi: Raiden ha 64 KB di campioni e il chip ne indirizza 256,
// quindi non c'e' niente da commutare.
#define AUD_RATE   PCE_SAMPLERATE     // 32000, clock dell'I2S/ES8311
#define OKI_CLOCK  1000000            // 12 MHz / 12, "verified on PCB" (MAME)
#define OKI_DIV    132                // pin 7 ALTO -> /132 = 7575,76 Hz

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

static inline int oki_rom_byte(uint32_t a)
{
    if (!oki_rom) return 0;
    return oki_rom[a & (OKI_SIZE - 1)];
}

static void oki_reset(void)
{
    memset(oki_v, 0, sizeof(oki_v));
    oki_command = -1;
    oki_acc = 0; oki_last = 0;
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

// ============================================================ YM3812 + Z80
#define YM_CLOCK   3579545            // 14,318181 MHz / 4
#define SND_CPU_HZ 3579545
#define AUD_CHUNK  32                 // 1 ms: tiene bassa la latenza del comando
#define SNDRAM_SIZE 0x800

// Mix: MAME instrada il YM3812 a 1.0 e l'OKI a 0.75. Il RAPPORTO e' quello
// della scheda e NON si tocca; il livello assoluto e' la solita taratura di
// questo progetto (mai alzare il mix del chip: si alza il guadagno qui).
// ⭐ MISURATO sull'harness, non a orecchio: con 1/2 e 3/8 il picco su 30 s di
// attract+partita era 4899/32767 (15%), troppo basso. Raddoppiati entrambi —
// il rapporto 1 : 0,75 resta identico — il picco sale a ~13000/32767 e non
// tosa. ⚠️ Il livello ASSOLUTO su questa scheda non e' mai stato ascoltato: se
// risultasse basso si alza RA_YM_NUM/RA_OKI_NUM insieme, non uno solo.
#define RA_YM_NUM   1
#define RA_YM_DEN   1
#define RA_OKI_NUM  3
#define RA_OKI_DEN  4

static Z80      sndcpu;
static uint8_t *sndram = nullptr;
static void    *opl = nullptr;
static int      snd_bank = 0;
static bool     audio_ok = false;
static int32_t *ym_buf = nullptr, *oki_buf = nullptr;
static int16_t *aud_out = nullptr;
static uint32_t aud_acc = 0, aud_respiro = 0;
static uint32_t aud_rst18_done = 0, aud_init_done = 0, aud_coin_done = 0;
// durata dell'impulso del gettone, in CAMPIONI: 4 quadri a 59,6 Hz = 67 ms.
// Contarla qui (task audio) e non in quadri di emulazione e' il punto: vedi la
// nota su ra_coin_tick(). Con 3,2 letture/quadro del driver sono ~13 letture,
// contro una soglia di 48 — margine 3,7x anche se il video va a scatti.
#define COIN_PULSE_SAMPLES (AUD_RATE * 4 / 60)
static int32_t coin_hold = 0;
static volatile uint32_t snd_reset_req = 0;
static uint32_t aud_reset_done = 0;

// ⭐ STRUMENTO DI MISURA PERMANENTE (poche decine di byte): sono i numeri che
// servono per giudicare l'audio senza flashare — quanti comandi sono arrivati,
// quanti IRQ del timer sono stati consegnati, quante note l'OKI ha avviato.
// Vedi [[feedback_no_debug_static_only]]: messo una volta, non un ciclo di flash.
// ⭐ `ra_coinrd_n` conta le letture della GETTONIERA fatte dal Z80 (porta
// 0x4013). Serve perche' il driver sonoro segnala l'errore quando il gettone
// resta attivo per **48 letture** (soglia in $2015, presa da ($8000) col banco
// 0): sapere quante letture al secondo fa il driver dice quanti quadri puo'
// durare l'impulso del gettone. Senza questo numero la durata si indovina.
static uint32_t ra_cmd_n = 0, ra_irq_n = 0, ra_oki_n = 0, ra_coinrd_n = 0, ra_coinhi_n = 0;

// ---- le due linee di interrupt del modulo Seibu -----------------------------
// update_irq_lines() di seibusnd.cpp: irq1 = 0xd7 (RST10, dal timer del YM3812),
// irq2 = 0xdf (RST18, dal comando del V30). Il vettore consegnato in IM0 e'
// l'AND dei due, cioe' 0xff quando non c'e' niente.
static uint8_t irq1 = 0xff, irq2 = 0xff;

// ⛔⛔⛔ UN IRQ DI LIVELLO NON SI SCARTA: SI TIENE ALZATO.
// La linea resta alta finche' il driver non la ACK-a (0x4001/0x4003, o il reset
// del flag del timer). Consegnarla solo "se in quell'istante IFF1 e' alto"
// significa buttarla via ogni volta che il Z80 e' dentro il proprio gestore, e
// il sintomo NON e' un blocco: e' musica LENTA.
// E' esattamente il difetto costato tre sessioni su 1944
// ([[feedback_irq_di_livello_non_si_scarta]]) — qui e' evitato per costruzione.
static inline void seibu_irq_update(void)
{
    const uint8_t v = (uint8_t)(irq1 & irq2);
    if (v == 0xff) { sndcpu.IRequest = INT_NONE; return; }
    sndcpu.IRequest = v;                       // 0xd7 = RST 10h, 0xdf = RST 18h
}

// callback dell'IRQ del YM3812 (DrvFMIRQHandler di FBNeo)
static void ra_opl_irq(void *p, int irq)
{
    (void)p;
    irq1 = irq ? 0xd7 : 0xff;
    seibu_irq_update();
}

// ⭐⭐ I TIMER DELL'OPL LI PILOTIAMO NOI: VERIFICATO SUL SORGENTE.
// In fmopl.c le chiamate al timer handler sono **commentate** (righe 1621, 1628
// e 2283): questo core NON auto-temporizza, il flag di stato non si alza mai da
// solo e quindi l'IRQ del timer — che e' il TICK DELLA MUSICA del driver Seibu —
// non arriverebbe mai. E' lo stesso difetto gia' pagato su Bubble Bobble.
// Le costanti vengono dal core stesso, non a memoria:
//     fmopl.c:1597  OPL->T[0] = (256 - v) * 4        (timer 1)
//     fmopl.c:1600  OPL->T[1] = (256 - v) * 16       (timer 2)
//     fmopl.c:1379  la base dei tempi e' 72 / clock  secondi per unita'
// quindi il periodo in CAMPIONI e'  T * 72 * AUD_RATE / clock.
// ⚠️ Bubble Bobble usa (256-N)*4 campioni "lisci", cioe' senza il fattore
// 72*rate/clock: li' vale ~0,77 e il gioco suona lo stesso, ma non e' una
// formula da copiare. Qui si usa quella vera (a 3,579545 MHz il fattore e'
// 0,6437: sbagliarlo darebbe la musica al 155% della velocita').
static uint8_t  opl_reg = 0, opl_t1_val = 0, opl_t2_val = 0;
static bool     opl_t1_on = false, opl_t2_on = false;
static uint32_t opl_t1_acc = 0, opl_t2_acc = 0;      // campioni in 16.16
static uint32_t opl_t1_per = 0, opl_t2_per = 0;

static inline uint32_t opl_period_fp(uint32_t T)
{
    return (uint32_t)((((uint64_t)T * 72 * AUD_RATE) << 16) / YM_CLOCK);
}

static void ra_opl_write(int a, uint8_t v)
{
    if (opl) ym3812_write(opl, a, v);
    if (a == 0) { opl_reg = v; return; }
    if (opl_reg == 0x02) { opl_t1_val = v; opl_t1_per = opl_period_fp((uint32_t)(256 - v) * 4); }
    else if (opl_reg == 0x03) { opl_t2_val = v; opl_t2_per = opl_period_fp((uint32_t)(256 - v) * 16); }
    else if (opl_reg == 0x04) {
        if (v & 0x80) return;                   // bit 7 = azzera i flag e basta
        // bit 0/1 = avvio, bit 5/6 = mascheratura. Come in Bubble Bobble, un
        // timer avviato si LASCIA correre: il driver riscrive 0x04 come parte
        // dell'ACK e prenderlo per uno stop fermerebbe la musica.
        if (v & 0x01) { if (!opl_t1_on) { opl_t1_acc = 0; } opl_t1_on = true; }
        if (v & 0x02) { if (!opl_t2_on) { opl_t2_acc = 0; } opl_t2_on = true; }
    }
}

static void opl_timers_advance(int samples)
{
    const uint32_t d = (uint32_t)samples << 16;
    if (opl && opl_t1_on && opl_t1_per) {
        opl_t1_acc += d;
        while (opl_t1_acc >= opl_t1_per) { opl_t1_acc -= opl_t1_per; ym3812_timer_over(opl, 0); }
    }
    if (opl && opl_t2_on && opl_t2_per) {
        opl_t2_acc += d;
        while (opl_t2_acc >= opl_t2_per) { opl_t2_acc -= opl_t2_per; ym3812_timer_over(opl, 1); }
    }
}

// ---- memoria e porte del Z80 (seibu_sound_map) ------------------------------
static void seibu_z80_bank(uint8_t data) { snd_bank = data & 1; }

// indice nel buffer da 128 KB per l'indirizzo Z80: 0x0000-0x7FFF fisso,
// 0x8000-0xFFFF dal banco (0x10000 oppure 0x18000).
static inline uint32_t z80_rom_idx(uint16_t a)
{
    return (a < 0x8000) ? a : (uint32_t)(0x10000 + snd_bank * 0x8000 + (a - 0x8000));
}

static uint8_t ra_z80_rd(uint16_t a)
{
    if (a >= 0x2000 && a < 0x2800) return sndram[a - 0x2000];
    if (a >= 0x4000 && a < 0x4020) {
        switch (a) {
        case 0x4008: return opl ? ym3812_read(opl, 0) : 0;
        case 0x4009: return 0;
        case 0x4010: return main2sub[0];
        case 0x4011: return main2sub[1];
        case 0x4012: return sub2main_pending ? 1 : 0;
        // ⭐ due contatori: le letture TOTALI e quelle in cui il gettone risulta
        // ATTIVO. Le seconde sono quelle che il driver somma contro la soglia di
        // 48: se per una singola pressione superano quel numero, esce
        // «COIN ERROR». E' la misura che rende giudicabile l'impulso.
        case 0x4013: ra_coinrd_n++; if (seibu_coin) ra_coinhi_n++; return seibu_coin;
        }
        return 0;
    }
    if (a >= 0x6000 && a < 0x6008) return (a == 0x6000) ? oki_read() : 0;
    return snd_rom ? snd_rom[z80_rom_idx(a)] : 0xFF;
}

// ⭐ Il fetch degli OPCODE passa dal flusso decifrato APPOSTA (vedi la nota in
// testa al file): il SEI80BU e' mappato su tutto lo spazio, banco compreso.
static uint8_t ra_z80_op(uint16_t a)
{
    if (a >= 0x2000 && a < 0x2800) return sndram[a - 0x2000];
    return snd_op ? snd_op[z80_rom_idx(a)] : 0xFF;
}

static void ra_z80_wr(uint16_t a, uint8_t v)
{
    if (a >= 0x2000 && a < 0x2800) { sndram[a - 0x2000] = v; return; }
    switch (a) {
    case 0x4000: main2sub_pending = 0; sub2main_pending = 1; return;
    case 0x4001: irq1 = irq2 = 0xff; seibu_irq_update();     return;  // VECTOR_INIT
    case 0x4002: return;                                              // ack RST10 (inutilizzato)
    case 0x4003: irq2 = 0xff; seibu_irq_update();            return;  // ack RST18
    case 0x4007: seibu_z80_bank(v);                          return;
    case 0x4008: ra_opl_write(0, v);                         return;
    case 0x4009: ra_opl_write(1, v);                         return;
    case 0x4018: sub2main[0] = v;                            return;
    case 0x4019: sub2main[1] = v;                            return;
    case 0x401b: return;                                              // contatori gettoni
    case 0x6000: oki_write(v); ra_oki_n++;                   return;
    }
}

// Il Z80 del modulo Seibu non usa le porte I/O.
static uint8_t ra_z80_in(uint16_t p) { (void)p; return 0xFF; }
static void    ra_z80_out(uint16_t p, uint8_t v) { (void)p; (void)v; }

static const Z80Bus ra_snd_bus = { ra_z80_rd, ra_z80_wr, ra_z80_in, ra_z80_out, ra_z80_op };

static void ra_audio_init(void)
{
    ym_buf  = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_INTERNAL);
    oki_buf = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_INTERNAL);
    aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!ym_buf || !oki_buf || !aud_out) return;

    if (!opl) opl = ym3812_init(YM_CLOCK, AUD_RATE);
    if (!opl) return;
    ym3812_set_irq_handler(opl, ra_opl_irq, nullptr);
    ym3812_reset_chip(opl);
    oki_reset();

    z80_bus_set(&ra_snd_bus);
    ResetZ80(&sndcpu);
    sndcpu.IRequest = INT_NONE;
    sndcpu.IAutoReset = 1;
    sndcpu.TrapBadOps = 0;

    // ⛔⛔⛔ QUESTA RIGA MANCAVA, ed e' costata due flash.
    // Apre il canale I2S verso l'ES8311. Senza, `audio_pce_write()` esce subito
    // (`if (!i2s_tx_handle) return;`) e succedono DUE cose, non una:
    //   1. non si sente niente;
    //   2. ⭐ la write **non blocca piu'**, quindi il task audio gira a vuoto al
    //      100% e il Z80 sonoro avanza a velocita' ILLIMITATA invece che a
    //      32.000 campioni/s. Da cui l'errore del gettone: il driver conta 48
    //      letture della porta 0x4013 e a quel ritmo le fa in un istante.
    // Cioe' il sintomo «audio muto» e il sintomo «COIN ERROR» erano LA STESSA
    // riga mancante. Tutti gli altri giochi la chiamano (ghouls, gng, blktiger,
    // boblbobl, 1944, mazinger...): trascrivendo il guscio di mazinger.cpp mi
    // era sfuggita proprio lei.
    // 👉 Regola: quando un ponte ha una `begin()`, il modulo nuovo va confrontato
    //    con un modulo che GIA' FUNZIONA riga per riga sull'inizializzazione —
    //    non basta che compili ([[feedback_tasto_esiste_ma_non_arriva]]: che una
    //    funzione esista non vuol dire che qualcuno la chiami).
    audio_pce_begin();
    audio_ok = true;
}

static void ra_audio_chunk(void)
{
    if (snd_reset_req != aud_reset_done) {
        aud_reset_done = snd_reset_req;
        ResetZ80(&sndcpu);
        sndcpu.IRequest = INT_NONE; sndcpu.IAutoReset = 1; sndcpu.TrapBadOps = 0;
        if (opl) ym3812_reset_chip(opl);
        oki_reset();
        snd_bank = 0;
        irq1 = irq2 = 0xff;
        coin_hold = 0; seibu_coin = 0;
        opl_t1_on = opl_t2_on = false;
        opl_t1_acc = opl_t2_acc = 0;
        aud_acc = 0;
    }

    // ⭐ L'IMPULSO DEL GETTONE, contato QUI perche' qui c'e' l'orologio del Z80
    // (32.000 campioni/s dati dall'I2S) — non nei quadri dell'emulazione.
    if (coin_req != aud_coin_done) { aud_coin_done = coin_req; coin_hold = COIN_PULSE_SAMPLES; }
    if (coin_hold > 0) { seibu_coin = 0x01; coin_hold -= AUD_CHUNK; }
    else               { seibu_coin = 0x00; }

    for (int s = 0; s < AUD_CHUNK; s += 8) {
        // comando dal V30 -> RST18 (la linea si ALZA e resta alzata)
        const uint32_t rq = rst18_req;
        if (rq != aud_rst18_done) { aud_rst18_done = rq; irq2 = 0xdf; ra_cmd_n++; }
        const uint32_t iq = seibu_init_req;
        if (iq != aud_init_done)  { aud_init_done = iq; irq1 = irq2 = 0xff; }
        seibu_irq_update();

        // ⭐ i timer avanzano PRIMA della fetta di CPU: e' il loro traboccare a
        // dare il tempo alla musica, e vanno visti nell'istante giusto.
        opl_timers_advance(8);

        // consegna dell'interrupt: solo quando il Z80 puo' accettarlo, ma la
        // linea NON si perde se non puo' (resta in IRequest).
        if (sndcpu.IRequest != INT_NONE && (sndcpu.IFF & IFF_1)) {
            IntZ80(&sndcpu, sndcpu.IRequest);
            ra_irq_n++;
        }

        aud_acc += (uint32_t)(((uint64_t)SND_CPU_HZ << 16) / AUD_RATE) * 8;
        const int cyc = (int)(aud_acc >> 16);
        aud_acc &= 0xFFFF;
        ExecZ80(&sndcpu, cyc);
    }

    // ⚠️ DUE puntatori, non uno: update_one scrive buffer[0] E buffer[1] anche
    // se il chip e' mono ([[fm_c_update_one_two_buffers]]).
    memset(ym_buf, 0, sizeof(int32_t) * AUD_CHUNK);
    int32_t *b[2] = { ym_buf, ym_buf };
    if (opl) ym3812_update_one(opl, (OPLSAMPLE **)b, AUD_CHUNK);
    oki_update(oki_buf, AUD_CHUNK);

    for (int i = 0; i < AUD_CHUNK; i++) {
        int32_t v = ym_buf[i] * RA_YM_NUM / RA_YM_DEN
                  + oki_buf[i] * RA_OKI_NUM / RA_OKI_DEN;
        if (v >  32767) v =  32767;
        else if (v < -32768) v = -32768;
        aud_out[i * 2] = aud_out[i * 2 + 1] = (int16_t)v;   // mono -> stereo
    }
    audio_pce_write(aud_out, AUD_CHUNK);
#if RA_FPS_OVERLAY
    // ⭐ contato DOPO la write, che e' bloccante: cosi' il numero e' il ritmo
    // vero dell'I2S (1000 blocchi/s), non quello del task.
    ra_aud_blocchi++;
#endif
    // rete di sicurezza: se l'audio va in ritardo la write smette di bloccare e
    // questo task affamerebbe l'idle -> watchdog
    // ([[feedback_task_audio_indietro_watchdog]]).
    if ((++aud_respiro & 31) == 0) vTaskDelay(1);
}

// Task audio sul CORE 0 (l'emulazione sta sul core 1): audio_pce_write e'
// BLOCCANTE, quindi sono i 32.000 campioni al secondo a dare il tempo al Z80 e
// ai chip — non il video.
static void ra_audio_task(void *arg)
{
    (void)arg;
    for (;;) {
        if (!audio_ok) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }
        ra_audio_chunk();
    }
}

// ============================================================ scala + blit
static void ra_scale(void)
{
#if RA_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};      // ⚠️ SEMPRE azzerata: con
                                            // rotation_angle sporco il driver fa abort()
        op.in.buffer          = fb;
        op.in.pic_w           = RA_W; op.in.pic_h   = RA_H;
        op.in.block_w         = RA_W; op.in.block_h = RA_H;
        op.in.block_offset_x  = 0;    op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? RA_OX : 0;
        op.out.block_offset_y = direct ? RA_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = RA_ROT_PPA;
        // ⚠️ La scala si applica PRIMA della rotazione (ppa_srm.c), quindi i
        // fattori sono sempre nel verso del GIOCO. Con la rotazione a 90 gradi
        // gli assi si scambiano e vanno incrociati; senza rotazione no.
#if RA_PANNELLO_GIRATO
        op.scale_x            = (float)GW / (float)RA_W;    // 3,0625 = 49/16
        op.scale_y            = (float)GH / (float)RA_H;    // 2,625  = 42/16
#else
        op.scale_x            = (float)GH / (float)RA_W;    // 2,1875 = 35/16
        op.scale_y            = (float)GW / (float)RA_H;    // 1,875  = 30/16
#endif
        // ⚡ non bloccante quando si puo': la scala si sovrappone all'emulazione
        // del quadro successivo. L'attesa la fa ra_ppa_attendi() nel ciclo,
        // prima del disegno.
        op.mode      = ppa_async ? PPA_TRANS_MODE_NON_BLOCKING : PPA_TRANS_MODE_BLOCKING;
        op.user_data = ppa_fatto;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) {
            ppa_direct = direct;
            if (ppa_async) ppa_in_corso = true;
            return;
        }
        ppa_ok = false;
    }
#endif
    // ⚠️ Il ripiego software DEVE fare la stessa trasformazione del PPA. La
    // geometria e' scritta in due posti (la costante RA_ROT_PPA e questo ciclo):
    // cambiarne uno solo non da' nessun errore e produce un difetto che si vede
    // SOLO quando il PPA fallisce, cioe' quasi mai e mesi dopo.
    ppa_direct = false;
    if (!gamebuf) return;
#if RA_PANNELLO_GIRATO
    // nessuna rotazione: solo scala. schermo(dx,dy) = gioco(dx*, dy*)
    const uint32_t xstep = ((uint32_t)RA_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)RA_H << 16) / GH;
    for (int dy = 0; dy < GH; dy++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)dy * ystep) >> 16) * RA_W;
        uint16_t *dst = gamebuf + (size_t)dy * GW;
        uint32_t ux = 0;
        for (int dx = 0; dx < GW; dx++) { dst[dx] = src[ux >> 16]; ux += xstep; }
    }
#else
    // rotazione di 90 gradi: schermo(dx, dy) = gioco(x = 255 - dy*, y = dx*)
    // ⚠️ E' l'OPPOSTA di quella di mazinger.cpp: li' la x del gioco cresce con
    // la riga di schermo e la y e' invertita, qui il contrario.
    const uint32_t xstep = ((uint32_t)RA_H << 16) / GW;   // colonna schermo -> y gioco
    const uint32_t ystep = ((uint32_t)RA_W << 16) / GH;   // riga schermo    -> x gioco
    for (int dy = 0; dy < GH; dy++) {
        const uint32_t gx = RA_W - 1 - (((uint32_t)dy * ystep) >> 16);
        uint16_t *dst = gamebuf + (size_t)dy * GW;
        uint32_t uy = 0;
        for (int dx = 0; dx < GW; dx++) {
            const uint32_t gy = (uy >> 16);
            dst[dx] = fb[(size_t)gy * RA_W + gx];
            uy += xstep;
        }
    }
#endif
}

static void ra_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(RA_OX, RA_OY, RA_OX + GW, RA_OY + GH, gamebuf);
}

// ============================================================ testo/errori
static void ra_text_direct(int x, int y, const char *s, uint16_t fg, int SC)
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

static void ra_fatal(const char *msg)
{
    lcd.clear_fb_black();
    ra_text_direct(60, 200, TR("RAIDEN - ERRORE", "RAIDEN - ERROR"), 0xF800, 4);
    ra_text_direct(60, 280, msg, 0xFFFF, 2);
    ra_text_direct(60, 340, TR("Lanciare romconv_raiden.py e copiare", "Run romconv_raiden.py and copy"), 0x8C51, 2);
    ra_text_direct(60, 370, TR("la cartella raiden in /raiden/ sulla SD.", "the raiden folder to /raiden/ on the SD."), 0x8C51, 2);
    ra_text_direct(60, 430, TR("FIRE = torna al menu", "FIRE = back to menu"), 0xFFE0, 2);
    uint8_t prev = bt_get_buttons();
    for (;;) {
        const uint8_t b = bt_get_buttons(), e = b & ~prev; prev = b;
        if (e & (B_FIRE | B_START)) break;
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    esp_restart();
}

// ============================================================ caricamento
// Le due espansioni della grafica Seibu, trascritte da decode_gfx_1/decode_gfx_2
// di d_raiden.cpp. Portano il formato a 4 piani interlacciati a 1 byte/pixel:
// il disegno diventa una lettura secca, senza estrazione di bit per pixel.
// ⚠️ Sono milioni di giri: `vTaskDelay(1)` ogni tanto, o scatta il watchdog
// durante il caricamento ([[feedback_task_audio_indietro_watchdog]]).
static void decode_gfx_1(uint8_t *dst, const uint8_t *src)
{
    for (int i = 0; i < 0x10000 / 32; i++) {
        for (int j = 0; j < 8; j++) {
            for (int k = 0; k < 2; k++) {
                const uint8_t b0 = src[k], b1 = src[k + 0x8000];
                for (int x = 0; x < 4; x++) {
                    const int sh = 7 - x;
                    dst[k * 4 + x] = (uint8_t)((((b0 >> sh) & 1) << 2) |
                                               (((b0 >> (sh - 4)) & 1) << 3) |
                                               (((b1 >> sh) & 1) << 0) |
                                               (((b1 >> (sh - 4)) & 1) << 1));
                }
            }
            src += 2;
            dst += 8;
        }
        if ((i & 0xFF) == 0) vTaskDelay(1);
    }
}

static void decode_gfx_2(uint8_t *dst, const uint8_t *src)
{
    static const uint8_t PAIR[4][2] = { { 1, 0 }, { 3, 2 }, { 65, 64 }, { 67, 66 } };
    for (int i = 0; i < 0x80000 / 128; i++) {
        for (int j = 0; j < 16; j++) {
            for (int h = 0; h < 4; h++) {
                const uint8_t a = src[PAIR[h][0]], b = src[PAIR[h][1]];
                for (int x = 0; x < 4; x++) {
                    const int sh = 7 - x;
                    dst[h * 4 + x] = (uint8_t)((((a >> sh) & 1) << 2) |
                                               (((a >> (sh - 4)) & 1) << 3) |
                                               (((b >> sh) & 1) << 0) |
                                               (((b >> (sh - 4)) & 1) << 1));
                }
            }
            src += 4;
            dst += 16;
        }
        src += 64;
        if ((i & 0x7F) == 0) vTaskDelay(1);
    }
}

// Legge una region grezza da 512 KB e la espande a 1 MB.
// ⚠️ Il buffer di appoggio si prende e si RILASCIA a ogni region: tenerne tre
// insieme sarebbero 1,5 MB di PSRAM fermi durante tutto il caricamento.
static bool load_gfx16(const char *path, uint8_t *dst, char *err, size_t errlen)
{
    uint8_t *tmp = (uint8_t *)heap_caps_malloc(GFX_RAW, MALLOC_CAP_SPIRAM);
    if (!tmp) { snprintf(err, errlen, TR("PSRAM ESAURITA (gfx)", "PSRAM FULL (gfx)")); return false; }
    if (sd_read_exact(path, tmp, GFX_RAW) != GFX_RAW) {
        heap_caps_free(tmp);
        snprintf(err, errlen, TR("MANCA/ERRATO %s", "MISSING/BAD %s"), path);
        return false;
    }
    decode_gfx_2(dst, tmp);
    heap_caps_free(tmp);
    return true;
}

static bool ra_load(char *err, size_t errlen)
{
    if (!sd_mount_ready()) { snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED")); return false; }

    struct { const char *path; uint8_t **buf; size_t len; } SEMPLICI[] = {
        { "/sdcard/raiden/code0.bin", &rom0,    ROM0_SIZE },
        { "/sdcard/raiden/code1.bin", &rom1,    ROM1_SIZE },
        { "/sdcard/raiden/snd.bin",   &snd_rom, SND_SIZE  },
        { "/sdcard/raiden/sndop.bin", &snd_op,  SND_SIZE  },
        { "/sdcard/raiden/oki.bin",   &oki_rom, OKI_SIZE  },
    };
    for (auto &f : SEMPLICI) {
        *f.buf = (uint8_t *)heap_caps_malloc(f.len, MALLOC_CAP_SPIRAM);
        if (!*f.buf) { snprintf(err, errlen, TR("PSRAM ESAURITA", "PSRAM FULL")); return false; }
        memset(*f.buf, 0xFF, f.len);
        if (sd_read_exact(f.path, *f.buf, f.len) != (int)f.len) {
            snprintf(err, errlen, TR("MANCA/ERRATO %s", "MISSING/BAD %s"), f.path);
            return false;
        }
    }

    // caratteri: 64 KB grezzi -> 128 KB espansi
    gfx_txt = (uint8_t *)heap_caps_malloc(TXT_SIZE, MALLOC_CAP_SPIRAM);
    if (!gfx_txt) { snprintf(err, errlen, TR("PSRAM ESAURITA (testo)", "PSRAM FULL (text)")); return false; }
    {
        uint8_t *raw = (uint8_t *)heap_caps_malloc(TXT_RAW, MALLOC_CAP_SPIRAM);
        if (!raw) { snprintf(err, errlen, TR("PSRAM ESAURITA (testo)", "PSRAM FULL (text)")); return false; }
        if (sd_read_exact("/sdcard/raiden/txt.bin", raw, TXT_RAW) != TXT_RAW) {
            heap_caps_free(raw);
            snprintf(err, errlen, TR("MANCA/ERRATO /raiden/txt.bin", "MISSING/BAD /raiden/txt.bin")); return false;
        }
        decode_gfx_1(gfx_txt, raw);
        heap_caps_free(raw);
    }

    // le tre region da 512 KB -> 1 MB l'una
    struct { const char *path; uint8_t **buf; } G16[] = {
        { "/sdcard/raiden/bg.bin",  &gfx_bg  },
        { "/sdcard/raiden/fg.bin",  &gfx_fg  },
        { "/sdcard/raiden/spr.bin", &gfx_spr },
    };
    for (auto &g : G16) {
        *g.buf = (uint8_t *)heap_caps_malloc(GFX_SIZE, MALLOC_CAP_SPIRAM);
        if (!*g.buf) { snprintf(err, errlen, TR("PSRAM ESAURITA (grafica)", "PSRAM FULL (graphics)")); return false; }
        memset(*g.buf, 0, GFX_SIZE);
        if (!load_gfx16(g.path, *g.buf, err, errlen)) return false;
    }
    return true;
}

static bool ra_alloc(char *err, size_t errlen)
{
    // ⭐⭐ ORDINE: prima le cose PICCOLE E CALDE che non hanno un ripiego (le RAM
    // di lavoro delle due CPU, la LUT della palette, la RAM del Z80), POI il
    // framebuffer. Chi arriva prima si serve, e se l'audio arriva ultimo resta a
    // secco senza dare NESSUN sintomo ([[feedback_audio_muto_e_ram_interna]]).
    // Somma richiesta in RAM INTERNA: 28+8+4+4+2+2+2+4+4+2 = 60 KB.
    struct { uint8_t **p; size_t n; } I[] = {
        { &ram0, RAM0_SIZE }, { &ram1, RAM1_SIZE }, { &shareram, SHARE_SIZE },
        { &sprram, SPRRAM_SIZE }, { &txtram, TXTRAM_SIZE },
        { &bgram, BGRAM_SIZE }, { &fgram, FGRAM_SIZE },
        { &palram, PALRAM_SIZE }, { &sndram, SNDRAM_SIZE },
    };
    for (auto &e : I) {
        if (!*e.p) *e.p = (uint8_t *)heap_caps_calloc(1, e.n, MALLOC_CAP_INTERNAL);
        if (!*e.p) *e.p = (uint8_t *)heap_caps_calloc(1, e.n, MALLOC_CAP_SPIRAM);
        if (!*e.p) { snprintf(err, errlen, TR("MEMORIA ESAURITA (RAM)", "OUT OF MEMORY (RAM)")); return false; }
    }
    if (!pal565) pal565 = (uint16_t *)heap_caps_calloc(PAL_N, 2, MALLOC_CAP_INTERNAL);
    if (!pal565) { snprintf(err, errlen, TR("RAM INTERNA ESAURITA (palette)", "INTERNAL RAM FULL (palette)")); return false; }
    return true;
}

// ============================================================ input
// raidenInputList: DrvInput[1] = giocatore 1 (bit 0-3 direzioni, 4/5 pulsanti,
// 7 START), DrvInput[2] = giocatore 2, DrvInput[3]/[4] = i due DIP.
// Attivi ALTI qui; il bus li inverte in lettura.
// ⚠️ I GETTONI NON PASSANO DA QUI: su hardware Seibu il gettoniera la legge il
// Z80 sonoro (0x4013), non la CPU principale — vedi SEIBU_COIN_INPUTS in MAME.
static void ra_read_inputs(void)
{
    const uint8_t b = bt_get_buttons();
    uint16_t p1 = 0;
    if (b & B_UP)    p1 |= 0x0001;
    if (b & B_DOWN)  p1 |= 0x0002;
    if (b & B_LEFT)  p1 |= 0x0004;
    if (b & B_RIGHT) p1 |= 0x0008;
    if (b & B_FIRE)  p1 |= 0x0010;   // colpo
    if (b & B_EXTRA) p1 |= 0x0020;   // bomba
    if (b & B_START) p1 |= 0x0080;
    if ((p1 & 0x0003) == 0x0003) p1 &= ~0x0003;   // niente direzioni opposte
    if ((p1 & 0x000C) == 0x000C) p1 &= ~0x000C;
    in_port[0] = p1;
    in_port[1] = 0;                  // giocatore 2 non collegato
    // I due DIP a zero = tutte le impostazioni di fabbrica (3 vite, normale,
    // 1 gettone 1 credito): la tabella raidenDIPList ha 0x00/0x00 come default.
    in_port[2] = 0;
    in_port[3] = 0;
    // ⭐ non un livello: l'impulso di 4 quadri (vedi ra_coin_tick)
    ra_coin_tick((b & B_COIN) != 0);
}

// ============================================================ esecuzione CPU
// ⚡⚡ IDLE-SKIP — non far girare a vuoto una CPU che sta ASPETTANDO.
//
// Gli indirizzi NON sono indovinati: vengono dall'istogramma dei PC dell'harness
// (`mk_raitest.py`, 360.000 campioni per CPU), e ognuno e' stato disassemblato
// per distinguere l'attesa dal lavoro vero — che e' tutta la differenza fra un
// guadagno gratis e un gioco rotto:
//
//   CPU0  F2D82  `CMP WORD PTR [0410],5 ; JL -7`        11,9%  ← ATTESA
//   CPU0  F2DBC  stesso ciclo, seconda copia            11,9%  ← ATTESA
//   CPU1  FCDE5  `MOV AX,[4008] ; CMP AX,40 ; JNZ -12`  30,2%  ← ATTESA (RAM CONDIVISA)
//
//   CPU0  FC1B1  `MOV CX,115 … TEST [SI],FFFF … LOOP`   38,0%  ⛔ NON e' attesa:
//                 e' la scansione dei 277 oggetti, lavoro vero del gioco
//   CPU1  FCE1F  `MOV CX,10 … CMP [BP+0],0 … `          35,7%  ⛔ idem, altra tabella
//
// ⭐ COME: quando la CPU si trova su uno di quei PC non le si taglia la fetta a
// zero — sarebbe uno STALLO, perche' il valore atteso lo vede solo eseguendo —
// ma le si da' una fetta MINIMA (96 cicli, due o tre giri del ciclo). Continua
// a controllare 400 volte per quadro, cioe' con la stessa finestra
// dell'interleave con cui l'altra CPU le scrive la risposta: il comportamento
// non cambia, cambia solo quanto lavoro fa l'host.
// ⚠️ Sono indirizzi del set **raidenj**: su un altro set del gioco andrebbero
// rimisurati. Con RA_IDLE_SKIP 0 si torna all'esecuzione piena.
#define RA_IDLE_SKIP 1
#define RA_FETTA_ATTESA 96

// ⚡ VIDEO A META' RITMO: l'emulazione resta a 59,6 Hz (la logica del gioco e i
// comandi al sonoro NON cambiano), ma si disegna e si manda al pannello un
// quadro ogni due. E' la leva ARCHITETTURALE, da usare dopo quelle gratis:
// costa la fluidita' (30 quadri al secondo mostrati) e rende **circa il 9%**
// del totale, perche' il video misurato e' il 19% e questo ne toglie la meta'.
// ⛔ Non tocca il tempo di gioco: chi si muove, si muove alla stessa velocita' —
// se ne vedono meta' delle posizioni intermedie.
// 0 = tutti i quadri, 1 = uno ogni due.
// ⛔ LASCIATO SPENTO il 2026-08-13, e il motivo e' un conto che va rifatto ogni
// volta che si e' tentati di accenderlo:
//   spento -> 41 quadri emulati/s, **41 disegnati**, velocita' di gioco 70%
//   acceso -> 46 quadri emulati/s, **23 disegnati**, velocita' 78%
// cioe' **−18 fps visti in cambio di +8% di velocita'**. Su uno sparatutto
// verticale non conviene: i 2,4 ms risparmiati vanno tutti in velocita', nessuno
// in fluidita', e 23 quadri al secondo si vedono benissimo.
// ⚠️ Se un domani lo si accende, l'overlay va corretto: conta le ITERAZIONI del
// ciclo, quindi scriverebbe «FPS 46» mentre a schermo ne arrivano 23.
#define RA_VIDEO_META 0

static inline bool ra_attesa0(unsigned pc)
{
    return (pc >= 0xF2D82 && pc <= 0xF2D88) || (pc >= 0xF2DBC && pc <= 0xF2DC2);
}
static inline bool ra_attesa1(unsigned pc)
{
    return (pc >= 0xFCDE5 && pc <= 0xFCDF0);
}

static void ra_run_frame(void)
{
    // DrvFrame() di d_raiden.cpp: 400 fette alternate fra le due V30. L'IRQ di
    // vblank (vettore 0xc8/4 = 0x32) si alza all'ULTIMA fetta su ENTRAMBE.
    // ⭐ In MAME e' HOLD_LINE: la linea resta alzata finche' non viene servita.
    // Il nostro core fa esattamente questo (pending_irq resta finche' IF non si
    // riapre), quindi un interrupt non si perde mai
    // ([[feedback_irq_di_livello_non_si_scarta]]).
    const int per_slice = CYC_FRAME / INTERLEAVE;
    for (int i = 0; i < INTERLEAVE; i++) {
        const bool ultima = (i == INTERLEAVE - 1);

        nec_bus_select(0); necCpuOpen(0);
#if RA_IDLE_SKIP
        nec_execute(ra_attesa0((unsigned)necGetPC(0)) ? RA_FETTA_ATTESA : per_slice);
#else
        nec_execute(per_slice);
#endif
        if (ultima) nec_set_irq_line_and_vector(0, 0xc8 / 4, ASSERT_LINE);
        necCpuClose();

        nec_bus_select(1); necCpuOpen(1);
#if RA_IDLE_SKIP
        nec_execute(ra_attesa1((unsigned)necGetPC(1)) ? RA_FETTA_ATTESA : per_slice);
#else
        nec_execute(per_slice);
#endif
        if (ultima) nec_set_irq_line_and_vector(0, 0xc8 / 4, ASSERT_LINE);
        necCpuClose();
    }
}

// ============================================================ task
static void ra_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };

    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)RA_W * RA_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();
    ra_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                   TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    if (!ra_alloc(err, sizeof(err))) ra_fatal(err);
    if (!ra_load(err, sizeof(err)))  ra_fatal(err);
    ra_audio_init();                 // le tabelle dell'OPL prima del framebuffer

    // ⭐⭐⭐ LO STACK DEL TASK AUDIO SI PRENOTA PER PRIMO, e con un buffer NOSTRO.
    // E' l'unica cosa che non ha un ripiego in PSRAM: in una gara per la RAM
    // interna va servita per prima, non con gli avanzi
    // ([[feedback_stack_task_prenotato_per_primo]]). Prenotandolo qui, la
    // creazione non dipende piu' ne' dalla memoria libera in quell'istante ne'
    // dalla frammentazione — e il framebuffer, che chiede 112 KB subito dopo,
    // non puo' piu' lasciare l'audio a secco ([[feedback_audio_muto_e_ram_interna]]).
    // ⚠️ In ESP-IDF la profondita' dello stack e' in BYTE, non in word come nel
    // FreeRTOS originale: il buffer e' grande esattamente RA_AUD_STACK byte.
    if (audio_ok) {
        bool creato = false;
#if configSUPPORT_STATIC_ALLOCATION
        ra_aud_stack = (StackType_t *)heap_caps_malloc(RA_AUD_STACK, MALLOC_CAP_INTERNAL);
        if (ra_aud_stack)
            creato = (xTaskCreateStaticPinnedToCore(ra_audio_task, "ra_audio", RA_AUD_STACK,
                                                    nullptr, 5, ra_aud_stack, &ra_aud_tcb, 0) != nullptr);
#endif
        if (!creato)   // ripiego: come prima, dall'heap
            creato = (xTaskCreatePinnedToCore(ra_audio_task, "ra_audio", RA_AUD_STACK,
                                              nullptr, 5, nullptr, 0) == pdPASS);
        if (!creato) audio_ok = false;
    }

    // fb (112 KB) IN RAM INTERNA (richiesta dell'utente, 2026-08-12: il video e'
    // il 19% del costo e in PSRAM ogni pixel scritto costa molto di piu').
    // ⭐ Ora si puo' chiedere con un margine piccolo, perche' TUTTO cio' che non
    // ha ripiego e' gia' stato servito: le tabelle dell'OPL, i buffer DMA
    // dell'I2S (aperti da audio_pce_begin dentro ra_audio_init) e lo stack qui
    // sopra. Restano 48 KB di guardia per driver e stack di sistema; se non
    // bastassero si finisce in PSRAM come prima, senza perdere l'audio.
    // ⚠️ Il numero da guardare e' quello a RUNTIME, non quello del report di
    // compilazione: su ESP32-P4 quel totale e' copiato dall'ESP32 classico e non
    // e' la RAM interna vera ([[esp32p4_arduino_98pct_dram_false]]).
    const size_t free_int_kb = heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024;
    if (free_int_kb > fb_sz / 1024 + 48)
        fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    fb_interno = (fb != nullptr);            // se e' arrivato di qui, e' interno
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    if (!fb || !gamebuf) esp_restart();
    memset(fb, 0, fb_sz); memset(gamebuf, 0, gb_sz);

    // (Qui c'era una riga di diagnostica sulla schermata di caricamento —
    //  «VIDEO: RAM INTERNA/PSRAM · AUDIO: OK/KO» con una pausa di 0,7 s. Tolta
    //  su richiesta dell'utente a porting chiuso: serviva a decidere le
    //  ottimizzazioni, non a giocare. `fb_interno` resta perche' e' il dato che
    //  la rende ricostruibile in un attimo se un domani servisse di nuovo.)
    //
    //  ⭐ E qui c'era anche, per un solo flash, il confronto PSRAM/RAM INTERNA
    //  (16 KB, due schemi d'accesso). Ha dato **0,99x sequenziale e 1,04x a
    //  salti**: su questa scheda la PSRAM costa quanto la RAM interna, quindi
    //  copiare le pagine calde delle ROM in interna NON serve — leva scartata
    //  senza spendere un flash per implementarla. Tolto a decisione presa: era
    //  uno strumento di misura, non qualcosa da vedere giocando.
    (void)fb_interno;

    memset(scroll, 0, sizeof(scroll));
    layer_enable = 0x0f;
    pal_rebuild();

#if RA_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    // basta UNA transazione in attesa: se ne avvia una per quadro e la si
    // aspetta prima di avviare la successiva.
    pc.max_pending_trans_num = 1;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    // ⚡ modo non bloccante: serve il semaforo E la callback. Se uno dei due non
    // si ottiene si resta bloccanti come prima — piu' lento, ma sempre corretto.
    if (ppa_ok) {
        ppa_fatto = xSemaphoreCreateBinary();
        if (ppa_fatto) {
            ppa_event_callbacks_t cbs = {};
            cbs.on_trans_done = ra_ppa_done;
            ppa_async = (ppa_client_register_event_callbacks(ppa, &cbs) == ESP_OK);
        }
    }
    panel_fb = lcd.get_frame_buffer();
#endif

    // le due CPU: bus, tipo, reset
    // ⚡ la scorciatoia sulla ROM: ora i puntatori esistono
    RA_BUS0.rom = rom0; RA_BUS0.rom_base = 0xA0000; RA_BUS0.rom_end = 0x100000;
    RA_BUS1.rom = rom1; RA_BUS1.rom_base = 0xC0000; RA_BUS1.rom_end = 0x100000;
    nec_bus_set(0, &RA_BUS0);
    nec_bus_set(1, &RA_BUS1);
    necInit(0, V30_TYPE);
    necInit(1, V30_TYPE);
    nec_bus_select(0); necCpuOpen(0); nec_reset(); necCpuClose();
    nec_bus_select(1); necCpuOpen(1); nec_reset(); necCpuClose();

    bt_input_begin();

    lcd.clear_fb_black();

    uint32_t fcount = 0;
    int64_t  start_held_since = 0;

    for (;;) {
        const int64_t t0 = esp_timer_get_time();

        ra_read_inputs();
        ra_run_frame();
#if RA_FPS_OVERLAY
        const int64_t t_cpu = esp_timer_get_time();
#endif
        // ⚡⚡ QUI si aspetta il PPA avviato alla FINE del quadro precedente. Ha
        // avuto tutto ra_run_frame() per finire (19 ms contro i 5,3 che impiega),
        // quindi in pratica questa attesa e' ZERO — ed e' esattamente il tempo
        // che prima si buttava fermi dentro ra_scale().
        // ⚠️ Sta PRIMA di ogni scrittura su `fb` e sul pannello, non dopo.
        ra_ppa_attendi();
        // Ora il pannello non e' in uso: si puo' scrivere nella banda nera.
        if (ppa_direct) ra_vol_bar_pannello();
#if RA_FPS_OVERLAY
        ra_perf_disegna();
        // ⭐ L'attesa del PPA si conta in SCA insieme all'avvio, non in REN: cosi'
        // **SCA e' la misura di quanto il PPA costa DAVVERO al core**. Se la
        // sovrapposizione funziona deve crollare vicino a zero; se restasse alta
        // vorrebbe dire che il PPA e' piu' lento di un quadro di emulazione, e
        // allora il numero lo direbbe invece di lasciarlo indovinare.
        const int64_t t_pre = esp_timer_get_time();
        int64_t t_ren = t_pre, t_sca = t_pre;
#endif

        // ⚡ col video a meta' ritmo si emula sempre e si DISEGNA un quadro su
        // due (vedi RA_VIDEO_META): la velocita' del gioco non cambia.
        if (!RA_VIDEO_META || (fcount & 1) == 0) {
            ra_render();
#if RA_FPS_OVERLAY
            t_ren = esp_timer_get_time();
#endif
            ra_scale();          // ⚡ avvia il PPA e torna subito
            ra_flush();          // no-op quando il PPA scrive sul pannello
#if RA_FPS_OVERLAY
            t_sca = esp_timer_get_time();
#endif
        }
        fcount++;
#if RA_FPS_OVERLAY
        // ⚠️ Misurato QUI, prima dell'attesa di pacing: quello che interessa e'
        // il LAVORO, non il tempo del quadro — che a passo fisso e' sempre
        // 16,8 ms finche' si sta in pari e non direbbe niente.
        ra_perf_tick((uint32_t)(t_cpu - t0),
                     (uint32_t)(t_ren - t_pre),
                     (uint32_t)((t_sca - t_ren) + (t_pre - t_cpu)));
#endif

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

    // ⚠️ Si esce solo a PPA fermo: qui sotto si azzera il framebuffer del
    // pannello, e farlo mentre il PPA ci sta ancora scrivendo dentro lascerebbe
    // sullo schermo l'ultimo rettangolo di gioco durante il riavvio.
    ra_ppa_attendi();
    lcd.clear_fb_black();
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

void raiden_start(void)
{
    xTaskCreatePinnedToCore(ra_task, "raiden", 16384, nullptr, 5, nullptr, 1);
}

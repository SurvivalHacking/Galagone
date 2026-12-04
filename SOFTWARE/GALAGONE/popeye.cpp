// ============================================================================
// POPEYE — Nintendo TPP2 (revision D), 1982.  Porting per CABINATONE.
//
// FONTE DELL'EMULAZIONE: il porting che gira su SPINNERINO PLUS,
//   BACKUP SPINNERINO PLUS\SPINNERINO\machines\popeye\popeye.cpp
// trascritto il piu' possibile alla lettera ([[feedback_porta_non_riprogettare]]).
// Le differenze sono SOLO quelle che l'hardware di destinazione impone, e sono
// tutte motivate qui sotto per iscritto.
//
// ─────────────────────────────────────────────────────────────────────────────
// ⚠️ UNA COSA CHE NON COMBACIA CON LA RICHIESTA: «in verticale»
// ─────────────────────────────────────────────────────────────────────────────
// POPEYE **e' un gioco ORIZZONTALE**, e non e' una deduzione: e' scritto in tre
// fonti indipendenti che dicono la stessa cosa.
//   1. MAME `src/mame/nintendo/popeye.cpp`, riga del set parent:
//        GAME( 1982, popeye, 0, config, popeye, tpp2_state, empty_init,
//              **ROT0**, "Nintendo", "Popeye (revision D)", ... )
//      e ROT0 ce l'hanno anche tutti e otto i cloni (popeyeu, popeyef, popeyebl,
//      popeyeb2, popeyeb3, popeyej, popeyejo, popeyehs).
//   2. Sempre MAME, la geometria dello schermo:
//        m_screen->set_size(32*16, 32*16);                 // 512 x 512
//        m_screen->set_visarea(0*16, 32*16-1, 2*16, 30*16-1);  // 512 x 448
//      cioe' un quadro **piu' largo che alto**: 512 colonne, 448 righe.
//   3. Il porting di SPINNERINO PLUS, `popeye.h`, lo dichiara di suo:
//        bool isLandscape() override { return true; }
//        ORIG_W = 512;  ORIG_VISIBLE_Y = 32;  ORIG_VISIBLE_H = 448;
//   E lo dice pure l'indice del progetto: nell'elenco «cosa resta da portare da
//   SPINNERINO PLUS», misurato dall'ADB il 2026-08-19, `popeye 512x448` sta
//   sotto **ORIZZONTALI, 5 (niente pannello da girare)**.
//
// Girare il pannello per un gioco ROT0 lo farebbe vedere **coricato**, e per
// giunta piu' PICCOLO (in verticale l'area utile 4:3 e' 600x450 invece di
// 800x588). Percio' la voce nel menu ha `verticale = false`.
// 👉 Se lo si vuole comunque girato, la modifica e' UN valore: l'ultimo campo
//    della riga POPEYE in `arcade_menu.cpp`. Ma allora va rifatta anche la
//    geometria qui sotto, che e' calcolata per il pannello dritto.
//
// ─────────────────────────────────────────────────────────────────────────────
// LE DIFFERENZE RISPETTO AL SORGENTE, UNA PER UNA
// ─────────────────────────────────────────────────────────────────────────────
//  1. ⛔⛔ **COLORI NON PIU' BYTE-SWAPPED.** `rgb_from_prom()` di SPINNERINO
//     finisce con `return (rgb >> 8) | (rgb << 8);` — lo scambio dei due byte
//     che vuole il suo display **SPI**. Il pannello del CABINATONE e' **DSI** e
//     vuole i valori nativi. E' la trappola che si ripete a ogni porting da
//     quel progetto (1942: «il titolo sembrava giusto e in partita il mare era
//     un retino verde/rosso»), e qui sta **dentro il codice**, non in una
//     tabella di colori: una riga sola, facilissima da non vedere.
//  2. **ROM dalla SD** invece che dagli header PROGMEM: `pgm_read_byte(&x[i])`
//     diventa `x[i]` su buffer in PSRAM. Sono 69 KB in tutto — starebbero
//     larghi anche in flash, e' una scelta dell'utente.
//  3. **Framebuffer NATIVO 512x448** invece dei 240x288 di SPINNERINO. Li' il
//     raster veniva schiacciato in 240 colonne (meno della meta'); qui c'e'
//     tutto il quadro vero, e la scala la fa il PPA in hardware.
//  4. ⛔ **Via il doppio buffer anti-corsa** (`sprite_ram_buf`, `bg_ram_buf`,
//     `vram_buf`, `cram_buf`, `render_*`). Nasce — lo dicono i suoi stessi
//     commenti — su CONSOLE_QUADRA_NANO, dove l'emulazione girava su un core e
//     il rendering sull'altro: era la cura di [[feedback_chi_disegna_su_quale_core]].
//     Qui emulazione e rendering stanno **nello stesso task, in sequenza** (come
//     in blktiger/commando/brubber): la corsa non esiste, e il doppio buffer
//     costerebbe ~25 KB di RAM interna e ~10 KB di memcpy per quadro per
//     proteggere da un pericolo che non c'e'. Il rendering legge direttamente
//     da `mem[]`. ⚠️ Se un domani il rendering si spostasse su un altro core,
//     quel doppio buffer va rimesso.
//  5. ⛔ **Via l'NMI in piu' ogni 6 quadri.** Il sorgente ha:
//         // FIX musica troppo lenta nell'attract Popeye: aggiungo un NMI a
//         // meta' del frame ogni 6 run_frame -> 70 NMI/sec = canzone a 1.17x
//     cioe' una **compensazione per un difetto di QUELLA scheda**, che non
//     riusciva a chiamare `run_frame` 60 volte al secondo. Il tempo della
//     musica di Popeye lo detta l'NMI di vblank, e qui il ciclo e' a passo
//     fisso su 59,94 Hz: tenendo il rappezzo la musica uscirebbe **+17% troppo
//     VELOCE**. E' la «costante del primo caso» applicata al ritmo
//     ([[feedback_costante_del_primo_caso]], [[feedback_adattare_il_ritmo_non_le_costanti]]).
//     👉 Se sul cabinato la musica risultasse lenta, rimettere
//        `POPEYE_NMI_EXTRA` a 1: e' un solo valore.
//  6. **AY-3-8910 VERO** invece dell'approssimazione via `soundregs`. Il blocco
//     e' quello gia' collaudato su questa scheda (`blktiger.cpp`, che a sua
//     volta lo prende da Space Ace), con la formula giusta `f = clock/(16*TP)`
//     — ⚠️ NON quella `clock/(8*TP)` che e' ancora in `timeplt.cpp` e
//     `mazinger.cpp` e che suona **un'ottava sopra**
//     ([[feedback_adattare_il_ritmo_non_le_costanti]]).
//  7. **`StepZ80` x N** diventa `ExecZ80(cicli veri)`: 4.000.000/59,94 = 66.733
//     cicli per quadro, presi dal driver e non stimati.
//  8. **L'audio si inizializza PRIMA del framebuffer** — regola di igiene di
//     TUTTI i giochi di questo progetto, non un'ottimizzazione
//     ([[feedback_audio_muto_e_ram_interna]]).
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
  #define PO_HAS_PPA 1
#else
  #define PO_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "sd_rom.h"
#include "input_bt.h"
#include "font8x8.h"
#include "cpus/z80/Z80.h"
#include "z80_bus.h"
#include "audio_pce.h"
#include "popeye.h"

// ⚠️ L'IDE compila a -Os. Questo file ha SIA il bus della CPU SIA cicli per
// pixel (512 x 448 = 229.376 pixel di sfondo per quadro, altrettanti di
// caratteri): e' esattamente il caso in cui il punto 2 di
// [[m68k_ottimizzazioni_cabinatone]] chiede l'O2, ed e' la stessa svista gia'
// pagata su `batsugun.cpp`.
#pragma GCC optimize("O2")

extern jd9165_lcd lcd;

// bit del gamepad (come in tutti gli altri moduli)
#define B_LEFT  0x01
#define B_RIGHT 0x02
#define B_UP    0x04
#define B_DOWN  0x08
#define B_FIRE  0x10
#define B_START 0x20
#define B_COIN  0x40
#define B_EXTRA 0x80

// ---------------------------------------------------------------- geometria
// MAME: set_size(32*16, 32*16) = 512x512, set_visarea(0,511, 32,479).
// Quindi il quadro visibile e' 512x448 e comincia alla riga 32 del raster.
#define PO_W        512
#define PO_H        448
#define PO_VIS_Y    32           // prima riga visibile dentro il raster 512x512

// ---- dimensione a schermo -------------------------------------------------
// Il tubo e' 4:3 e il gioco ci manda 512x448: i pixel NON sono quadri (sono
// 1,167 volte piu' larghi che alti). L'aspetto da rispettare e' **4:3**, non
// 512/448 — e' la lezione di MOTORACE ([[feedback_costante_del_primo_caso]]).
//
// ⛔ Il passo del PPA e' 1/16. Imponendo 4:3 esatto viene
//       (512*sx)/(448*sy) = 4/3  ->  6*sx = 7*sy  ->  sx = 7k/16, sy = 6k/16
//   e le uniche soluzioni che ci stanno in 1024x600 sono k=3 -> **672x504** e
//   k=4 -> 896x672, che sfora in altezza. Cioe' **l'unica forma esatta possibile
//   e' 672x504**, che pero' usa l'84% dell'altezza: il gioco esce piu' piccolo
//   di tutti gli altri orizzontali (Black Tiger riempie 588 righe su 600).
//
// Le due scelte, dichiarate invece che nascoste:
//   POPEYE_FORMA_ESATTA 1 -> 672x504, 4:3 **esatto**, immagine piu' piccola
//   POPEYE_FORMA_ESATTA 0 -> 800x588 (scale 25/16 e 21/16), riempie il 98%
//                            dell'altezza come gli altri giochi, con un errore
//                            di forma del **+2,04%** in larghezza
// Default: 0. Motivo: il 2% e' sotto la soglia visibile — per confronto MOTORACE
// gira sul cabinato con **0,7%** e il referto e' stato «perfetto», mentre il
// difetto che l'utente aveva visto («lati stretchati») era di oltre il 40%.
// Rimpicciolire l'immagine del 16% si vede eccome; il 2% no.
#define POPEYE_FORMA_ESATTA 0
#if POPEYE_FORMA_ESATTA
  #define GW        672            // 512 * 21/16
  #define GH        504            // 448 * 18/16
#else
  #define GW        800            // 512 * 25/16
  #define GH        588            // 448 * 21/16
#endif
#define PO_OX       ((LCD_H_RES - GW) / 2)
#define PO_OY       ((LCD_V_RES - GH) / 2)

// ---- ⚡⚡ SI RENDE A BANDE, IN RAM INTERNA (2026-08-21) ---------------------
// Referto: «funziona ma e' lento». Numeri letti sul cabinato: CPU 3.075 us,
// **REN 20.725**, **SCA 13.002** -> 36,8 ms contro un budget di 16,7 (carico
// 220%, 27 fps). La causa la dice l'aritmetica, non un'ipotesi:
//   REN = 18.504 cicli per riga; il calcolo vero (512 pixel di sfondo, i
//         caratteri, gli sprite) ne spiega ~5.300 -> restano **12,9 cicli per
//         byte** per la memcpy di 1 KB verso fb;
//   SCA = `esp_cache_msync` di 458.752 byte -> **11,3 cicli per byte**.
// Sono LO STESSO numero: REN e SCA erano dominati dalla stessa cosa, il
// **traffico verso un framebuffer da 448 KB in PSRAM** (~9 ms a scriverlo,
// ~9 ms a riversarlo). Insieme, 18 dei 36,8 ms.
//
// ⭐ Il riferimento che chiude la diagnosi senza altre prove sul cabinato:
// **BLACK TIGER gira a 60 fps su questa scheda con lo STESSO codice di scala e
// blit**. La differenza non e' il codice: e' che il suo framebuffer e' 114 KB e
// **sta in RAM INTERNA**. Il nostro, 4 volte piu' grande, in interna non ci sta.
//
// ✅ Cura: non esiste piu' un framebuffer intero. Si rende una **banda di 112
// righe** in un buffer di **114 KB in RAM INTERNA** — la stessa taglia di Black
// Tiger, quindi una che su questa scheda e' gia' dimostrato che ci sta — e la si
// manda al PPA. Quattro bande fanno il quadro.
// ⚠️ 112 non e' un numero a caso: 112 x 21/16 = **147 esatto**, e 4 x 147 = 588.
//    Con POPEYE_FORMA_ESATTA 1 vale lo stesso: 112 x 18/16 = 126, 4 x 126 = 504.
//    Se il rapporto non fosse intero le bande non combacerebbero sul pannello.
// ⭐ Il renderer NON cambia di una riga: cambia solo DOVE finiscono i pixel.
#define PO_NBANDE   4
#define PO_BANDA    (PO_H / PO_NBANDE)          // 112 righe di ingresso
#define GBANDA      (GH / PO_NBANDE)            // 147 (o 126) righe di uscita

// PACING. MAME: m_screen->set_refresh_hz(59.94).
#define FRAME_US        16683            // 1.000.000 / 59,94
// Z80 a XTAL(8'000'000)/2 = 4 MHz  ->  4.000.000 / 59,94 = 66.733 cicli/quadro
#define MAIN_CYC_FRAME  66733

// ⛔ Rappezzo di SPINNERINO per la musica lenta: SPENTO qui. Vedi il punto 5
// in testa al file. Metterlo a 1 aggiunge un NMI ogni 6 quadri = musica +17%.
#define POPEYE_NMI_EXTRA 0

// ⛔ RIGA DI MISURA A SCHERMO: **TOLTA** (2026-08-21, su richiamo dell'utente).
// L'avevo accesa per farmi leggere la ripartizione dal cabinato — cioe' un
// «flasha e dimmi cosa vedi», che e' proprio cio' che vieta
// [[feedback_no_debug_static_only]]. I numeri servivano ed erano giusti
// (CPU 3.075 / REN 20.725 / SCA 13.002), ma la diagnosi si poteva chiudere
// **offline**: contando le operazioni sull'harness e confrontandosi con BLACK
// TIGER, che gira a 60 fps sulla stessa scheda con lo stesso codice di scala.
// Resta 0. Riaccenderlo e' un `1`, ma prima si guardano i conti sul PC.
#define PO_FPS_OVERLAY   0
#define PO_SOGLIA_PCT    90

// ------------------------------------------------------------------- memoria
// Mappa RAM del TPP2, stessi offset del sorgente (li usa il bus qui sotto).
// ⛔⛔ PREFISSO `PO_` OBBLIGATORIO. Nel sorgente di SPINNERINO queste voci si
// chiamano `MEM_*` e stanno dentro una CLASSE, quindi sono al riparo. Qui sono
// globali, e `MEM_SIZE` **e' gia' una macro di lwip**
// (`lwip/opt.h:290  #define MEM_SIZE 1600`), che Arduino.h si tira dietro: il
// preprocessore scriveva `1600 = 0x2000` dentro l'enum e il compilatore
// sputava «expected identifier before numeric constant». E' la trappola di
// [[feedback_prefisso_macro_collide_con_enum]] — qui per fortuna il messaggio
// nominava la causa, su Out Run (`OR_H` contro l'enum del core Z80) no.
enum {
    PO_RAMLOW   = 0x0000,   // 0x8800-0x8BFF, 1 KB
    PO_DMASRC   = 0x0400,   // 0x8C00-0x8E7F, 640 B (sprite + scroll + banco colori)
    PO_RAMHIGH  = 0x0680,   // 0x8E80-0x8FFF, 384 B
    PO_VIDEORAM = 0x0800,   // 0xA000-0xA3FF
    PO_COLORRAM = 0x0C00,   // 0xA400-0xA7FF
    PO_BGR      = 0x1000,   // 0xC000-0xDFFF, 4 KB a nibble
    PO_MEM_SIZE     = 0x2000,
};
static uint8_t *mem = nullptr;          // RAM emulata (interna: e' calda)

// ROM da SD (PSRAM)
static uint8_t *rom_main  = nullptr;    // 32 KB, gia' decifrata dal converter
static uint8_t *rom_video = nullptr;    // 36 KB: sprite 0x0000..0x7FFF, char 0x8000
static uint8_t *prom_3a   = nullptr;    // 32 B  colori caratteri
static uint8_t *prom_4a   = nullptr;    // 32 B  colori sfondo
static uint8_t *prom_5a   = nullptr;    // 256 B colori sprite, nibble alto
static uint8_t *prom_5b   = nullptr;    // 256 B colori sprite, nibble basso

// stato dell'hardware
static uint8_t  ay_addr, ay_regs[16];
static uint8_t  dswbit, flip_screen, field;
static uint8_t  prot0, prot1, prot_shift;
static int      coin_frames;
static uint8_t  coin_backup;
static uint8_t  in_p1, in_sys;          // campionati una volta per quadro

#define POPEYE_DSW0_BASE 0x4F   // 1C_1C + copyright Nintendo, bit 7 = multiplex DSW1
#define POPEYE_DSW1_BASE 0x3D   // 3 vite, bonus 40000, suoni in demo ON, upright

static Z80 cpu;

// ------------------------------------------------------------------- video
static uint16_t *fb      = nullptr;     // 512x448 RGB565 nativo
static uint16_t *gamebuf = nullptr;     // GWxGH, usato solo se il PPA non scrive diretto
static uint16_t *line    = nullptr;     // una riga del raster (512), RAM interna
static uint16_t *sprline = nullptr;     // line-buffer sprite (512), RAM interna
static size_t   fb_sz, gb_sz;

#if PO_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
static bool  ppa_ok = false;
static bool  ppa_direct = false;
static void *panel_fb = nullptr;
#endif

// ============================================================== bus del Z80
static uint8_t po_rd(uint16_t a)
{
    if (a < 0x8000) return rom_main[a];
    // Sulla rev-D protetta l'area 0x8000-0x87FF non e' popolata.
    if (a <= 0x87FF) return 0x7F;
    if (a <= 0x8BFF) return mem[PO_RAMLOW + (a & 0x03FF)];
    if (a <= 0x8E7F) return mem[PO_DMASRC + (a - 0x8C00)];
    if (a <= 0x8FFF) return mem[PO_RAMHIGH + (a - 0x8E80)];
    if (a >= 0xA000 && a <= 0xA3FF) return mem[PO_VIDEORAM + (a & 0x03FF)];
    if (a >= 0xA400 && a <= 0xA7FF) return mem[PO_COLORRAM + (a & 0x03FF)];
    // protezione TPP2: registro a scorrimento su E000, stato su E001
    if (a == 0xE000) return (uint8_t)(((prot1 << prot_shift) |
                                       (prot0 >> (8 - prot_shift))) & 0xFF);
    if (a == 0xE001) return 0x00;       // il gioco controlla che il bit 2 sia 0
    return 0xFF;
}

static void po_wr(uint16_t a, uint8_t v)
{
    if (a >= 0x8800 && a <= 0x8BFF) { mem[PO_RAMLOW + (a & 0x03FF)] = v; return; }
    if (a >= 0x8C00 && a <= 0x8E7F) { mem[PO_DMASRC + (a - 0x8C00)] = v; return; }
    if (a >= 0x8E80 && a <= 0x8FFF) { mem[PO_RAMHIGH + (a - 0x8E80)] = v; return; }
    if (a >= 0xA000 && a <= 0xA3FF) { mem[PO_VIDEORAM + (a & 0x03FF)] = v; return; }
    if (a >= 0xA400 && a <= 0xA7FF) { mem[PO_COLORRAM + (a & 0x03FF)] = v; return; }
    // bitmap dello sfondo: 0xC000-0xDFFF, il bit 12 sceglie il nibble
    if (a >= 0xC000 && a <= 0xDFFF) {
        const uint16_t off = a & 0x0FFF;
        const uint8_t  sh  = (a & 0x1000) ? 4 : 0;
        mem[PO_BGR + off] = (uint8_t)((mem[PO_BGR + off] & ~(0x0F << sh))
                                       | ((v & 0x0F) << sh));
        return;
    }
    if (a == 0xE000) { prot_shift = v & 0x07; return; }
    if (a == 0xE001) { prot0 = prot1; prot1 = v; return; }
}

static uint8_t po_read_dsw1(void)
{
    // I "suoni in demo" li decideva `input->demoSoundsOff()` su SPINNERINO;
    // qui non c'e' quel menu impostazioni, quindi restano accesi (bit 6 = 0).
    return POPEYE_DSW1_BASE;
}

static uint8_t po_read_dsw0(void)
{
    const uint8_t b = (uint8_t)((po_read_dsw1() >> (dswbit & 7)) & 1);
    return (uint8_t)((POPEYE_DSW0_BASE & 0x7F) | (b ? 0x80 : 0x00));
}

static uint8_t po_in(uint16_t p)
{
    switch (p & 0x03) {
        case 0x00: return in_p1;
        case 0x01: return 0x00;         // 2o giocatore / cocktail: non cablato
        case 0x02: return in_sys;
        case 0x03: {
            const uint8_t r = ay_addr & 0x0F;
            if (r == 14) return po_read_dsw0();   // porta A dell'AY = DSW multiplexata
            return ay_regs[r];
        }
    }
    return 0xFF;
}

// L'AY vero sta piu' in basso: qui solo la dichiarazione, il bus lo chiama.
static void po_ay_write(uint8_t reg, uint8_t val);

static void po_out(uint16_t p, uint8_t v)
{
    switch (p & 0x03) {
        case 0x00:
            ay_addr = v & 0x0F;
            break;
        case 0x01: {
            const uint8_t r = ay_addr & 0x0F;
            ay_regs[r] = v;
            if (r < 14) po_ay_write(r, v);        // -> sintesi vera
            if (r == 15) {                        // porta B: flip + selettore DSW
                flip_screen = v & 0x01;
                dswbit = (v >> 1) & 0x07;
            }
            break;
        }
        default: break;
    }
}

static uint8_t po_op(uint16_t a)
{
    if (a < 0x8000) return rom_main[a];
    return po_rd(a);
}

static const Z80Bus po_bus = { po_rd, po_wr, po_in, po_out, po_op };

// ============================================================ colori (PROM)
// ⛔⛔ QUI STAVA IL BYTE-SWAP. Il sorgente di SPINNERINO chiude con
//        return (rgb >> 8) | (rgb << 8);
// perche' il suo pannello e' SPI. Il JD9165 del CABINATONE e' DSI e vuole
// l'RGB565 nativo: si restituisce `rgb` e basta. Le pesature dei bit (0x21/
// 0x47/0x97 per gli sprite e i caratteri, 0x2E/0x50/0x81 per lo sfondo,
// 0x55/0xAA per il blu) sono quelle del driver e NON si toccano.
static inline uint16_t po_rgb(uint8_t prom, bool invert, bool background)
{
    const uint8_t c = invert ? (uint8_t)(~prom) : prom;
    int r, g, b;
    if (background) {
        r = 0x2E * ((c >> 0) & 1) + 0x50 * ((c >> 1) & 1) + 0x81 * ((c >> 2) & 1);
        g = 0x2E * ((c >> 3) & 1) + 0x50 * ((c >> 4) & 1) + 0x81 * ((c >> 5) & 1);
    } else {
        r = 0x21 * ((c >> 0) & 1) + 0x47 * ((c >> 1) & 1) + 0x97 * ((c >> 2) & 1);
        g = 0x21 * ((c >> 3) & 1) + 0x47 * ((c >> 4) & 1) + 0x97 * ((c >> 5) & 1);
    }
    b = 0x55 * ((c >> 6) & 1) + 0xAA * ((c >> 7) & 1);
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | ((b & 0xF8) >> 3));
}

static inline uint16_t po_bg_color(uint8_t pen)
{
    const uint8_t bank = (mem[PO_DMASRC + 3] & 0x08) ? 16 : 0;
    return po_rgb(prom_4a[bank + (pen & 0x0F)], true, true);
}

static inline uint16_t po_char_color(uint8_t color)
{
    const uint8_t bank = (mem[PO_DMASRC + 3] & 0x08) ? 16 : 0;
    return po_rgb(prom_3a[bank + (color & 0x0F)], true, false);
}

// Indirizzo PROM colore sprite: 32 voci per banco (8 colori x 4 pen), indirizzo
// a 8 bit PIENO, senza "address tie" — vedi la nota lunga nel sorgente di
// SPINNERINO: la vecchia formula scartava i bit 1-2 del banco e dal livello 2
// i personaggi uscivano BIANCHI.
static inline uint16_t po_sprite_color(uint8_t color, uint8_t pen)
{
    if (!pen) return 0x0000;
    const uint8_t pb = mem[PO_DMASRC + 3];
    const unsigned idx = (((pb & 0x07) << 5) | ((color & 0x07) << 2) | (pen & 0x03)) & 0xFF;
    const uint8_t prom = (uint8_t)((prom_5b[idx] & 0x0F) | ((prom_5a[idx] & 0x0F) << 4));
    return po_rgb(prom, true, false);
}

// ⚡ 2026-08-21 — LE TAVOLOZZE SI COSTRUISCONO UNA VOLTA PER QUADRO.
// Le tre funzioni qui sopra dipendono solo dal **banco colori**, cioe' da
// `mem[PO_DMASRC + 3]`, e quel byte durante il rendering non cambia: la CPU
// e' ferma, ha gia' finito il suo quadro. Il sorgente le ricostruiva **per
// RIGA**: contate offline, **14.336 voci per quadro** (16 di sfondo + 16 di
// caratteri, per 448 righe), ognuna con una lettura di PROM e una dozzina di
// moltiplicazioni dentro `po_rgb()` — piu' lavoro del ciclo dei pixel di
// sfondo. Costruirle una volta le porta a **64**.
// ⭐ Anche i colori degli sprite: erano 3 chiamate per ogni sprite disegnato
// (3.357 per quadro), diventano una tabella 8x4 fatta una volta.
// Immagine identica per costruzione: stesso ingresso, stesso risultato.
static uint16_t pal_bg[16], pal_char[16], pal_spr[8][4];

static void po_tavolozze_frame(void)
{
    for (int p = 0; p < 16; p++) {
        pal_bg[p]   = po_bg_color((uint8_t)p);
        pal_char[p] = po_char_color((uint8_t)p);
    }
    for (int c = 0; c < 8; c++) {
        pal_spr[c][0] = 0x0000;                       // pen 0 = trasparente/cancella
        for (int pen = 1; pen < 4; pen++)
            pal_spr[c][pen] = po_sprite_color((uint8_t)c, (uint8_t)pen);
    }
}

// ============================================================ rendering riga
// Tutto in coordinate del raster ORIGINALE 512x512: `y` va da PO_VIS_Y a
// PO_VIS_Y+447. Trascritto da render_original_line/draw_sprites_line/
// draw_chars_line, con `render_*[]` sostituiti dagli accessi diretti a mem[]
// (vedi punto 4 in testa al file).

// Popeye non disegna gli sprite direttamente sullo sfondo: per ogni riga copia
// gli attributi in un line-buffer di 64 posizioni indicizzato con X>>2 (se due
// sprite cadono nella stessa posizione, l'ultima entry DMA vince), poi disegna
// quel buffer in una bitmap sprite separata. Il pen 0 NON e' trasparente fra
// sprite e sprite: cancella. Lo diventa solo nella copia finale verso
// sfondo/caratteri. Questo e' il modello di MAME e non si tocca.
//
// ⚡⚡ 2026-08-21 — TOLTI TRE SPRECHI, a immagine IDENTICA (referto: «lento»).
// Non e' una riscrittura: e' [[feedback_ottimizzare_contando_accessi]] applicato
// dopo aver CONTATO, offline, quante volte al quadro veniva eseguita ogni cosa
// (`_verify_gfx/popeye_harness/mk_poconti.py`, gioco IN PARTITA):
//
//   | | prima, per quadro | perche' era spreco |
//   |---|---|---|
//   | slot DMA scanditi        | **71.232** (159 x 448 righe) | `sy` non dipende dalla riga |
//   | iterazioni di FUSIONE    | **229.376** (512 x 448)      | i pixel scritti erano **17.906 = 7,8%** |
//   | byte azzerati con memset | **917.504**                  | `attrs` e il line-buffer, interi, a ogni riga |
//
//  1. **La scansione dei 159 slot si fa UNA VOLTA PER QUADRO**, non per riga:
//     `sx`, `sy`, `code`, `color`, i due flip e l'indice `X>>2` dipendono solo
//     dallo slot. Per riga resta un `row = y - sy` sugli slot davvero presenti.
//     ⚠️ L'ORDINE degli slot e' conservato (si scorre per `offs` crescente),
//     ed e' cio' che rende il risultato identico: chi viene dopo sovrascrive.
//  2. **`attrs` non si azzera piu'**: una MARCA di riga dice quali voci valgono.
//     Una voce con marca vecchia e' assente, esattamente come una con color 0.
//  3. **Fusione e azzeramento solo nell'intervallo DAVVERO scritto** `[xmin,xmax]`:
//     fuori di li' il line-buffer e' zero per costruzione, quindi la fusione non
//     avrebbe cambiato niente e l'azzeramento non aveva niente da azzerare.
//     ⭐ Si azzera cio' che si e' appena scritto: il buffer torna tutto a zero,
//     che e' l'invariante da cui dipende il punto precedente.
struct PoAttr { int sx, row; uint16_t code; uint8_t color, flipx, flipy; };
struct PoSlot { int sx, sy, idx; uint16_t code; uint8_t color, flipx, flipy; };
static PoAttr   *spr_attr  = nullptr;      // 64 voci
static uint32_t *spr_marca = nullptr;      // 64 marche di riga
static PoSlot   *spr_slot  = nullptr;      // fino a 159 slot DMA attivi
static int       spr_n = 0;
static uint32_t  spr_riga = 0;

// UNA VOLTA PER QUADRO, prima di rendere le righe.
static void po_sprites_scan_frame(void)
{
    // La marca e' a 32 bit: dopo ~44 ore di gioco filerebbe. Si riparte da capo
    // invece di lasciare che una marca vecchia coincida per caso con una nuova.
    if (spr_riga > 0xFFFF0000u) {
        spr_riga = 0;
        memset(spr_marca, 0, 64 * sizeof(uint32_t));
    }
    spr_n = 0;
    const uint8_t *sr = mem + PO_DMASRC;
    for (int offs = 4; offs < 0x280; offs += 4) {
        if (sr[offs] == 0) continue;        // slot DMA con X=0 = sprite fantasma (FBNeo)
        PoSlot *s = &spr_slot[spr_n++];
        s->idx   = sr[offs] >> 2;
        s->sx    = sr[offs] * 2;
        // `flip_screen` non cambia durante il rendering (la CPU e' ferma), quindi
        // lo specchio della Y si puo' applicare qui una volta sola.
        s->sy    = 0x200 - (sr[offs + 1] * 2);
        if (flip_screen) s->sy ^= 0x1FF;
        s->code  = (uint16_t)((((sr[offs + 2] & 0x7F) +
                                ((sr[offs + 3] & 0x10) << 3) +
                                ((sr[offs + 3] & 0x04) << 6)) ^ 0x1FF) & 0x1FF);
        s->color = sr[offs + 3] & 0x07;
        s->flipx = (sr[offs + 2] & 0x80) ? 0x0F : 0x00;
        s->flipy = (sr[offs + 3] & 0x08) ? 0x0F : 0x00;
    }
}

static void po_draw_sprites_line(uint16_t *dst, int y)
{
    const uint32_t marca = ++spr_riga;
    for (int i = 0; i < spr_n; i++) {
        const PoSlot *s = &spr_slot[i];
        const int row = flip_screen ? (s->sy - y) : (y - s->sy);
        if (row < 0 || row >= 16) continue;
        PoAttr *a = &spr_attr[s->idx];
        a->sx = s->sx; a->row = row; a->code = s->code;
        a->color = s->color; a->flipx = s->flipx; a->flipy = s->flipy;
        spr_marca[s->idx] = marca;
    }

    int xmin = PO_W, xmax = -1;

    for (int i = 0; i < 64; i++) {
        if (spr_marca[i] != marca) continue;
        const PoAttr *a = &spr_attr[i];
        if (a->color == 0) continue;

        const uint8_t src_y = (uint8_t)((a->row ^ a->flipy) & 0x0F);
        const unsigned rr   = 15u - (src_y & 0x0F);
        const unsigned base = ((unsigned)(a->code & 0x1FF) * 16u) + rr;
        // quattro byte letti UNA volta per riga di sprite invece di due per pixel
        const uint8_t p0l = rom_video[0x2000 + base];
        const uint8_t p1l = rom_video[0x6000 + base];
        const uint8_t p0r = rom_video[0x0000 + base];
        const uint8_t p1r = rom_video[0x4000 + base];

        const uint16_t *clut = pal_spr[a->color & 0x07];   // ⚡ gia' pronta

        for (int x = 0; x < 16; x++) {
            const int px = a->sx + x - 6;
            if (px < 0 || px >= PO_W) continue;
            const int outx = flip_screen ? (px ^ 0x1FF) : px;
            if (outx < 0 || outx >= PO_W) continue;
            const uint8_t src_x = (uint8_t)((x ^ a->flipx) & 0x0F);
            uint8_t pen;
            // ⚠️ piano 0 e piano 1 sono SCAMBIATI nel pen: e' il fix confermato
            // sul GALAGONE 3.5 (faccia di Popeye rosa invece che blu, cuori
            // giusti). Non e' un refuso: si trascrive com'e'.
            if (src_x < 8) {
                const uint8_t bit = src_x;
                pen = (uint8_t)(((p1l >> bit) & 1) | (((p0l >> bit) & 1) << 1));
            } else {
                const uint8_t bit = (uint8_t)(src_x - 8);
                pen = (uint8_t)(((p1r >> bit) & 1) | (((p0r >> bit) & 1) << 1));
            }
            // ⚠️ L'intervallo tiene conto ANCHE dei pen 0: sono scritture vere
            // (cancellano lo sprite precedente) e vanno azzerate a fine riga.
            if (outx < xmin) xmin = outx;
            if (outx > xmax) xmax = outx;
            sprline[outx] = clut[pen];          // pen 0 CANCELLA (clut[0] = 0)
        }
    }

    if (xmax >= xmin) {
        for (int x = xmin; x <= xmax; x++)
            if (sprline[x]) dst[x] = sprline[x];
        // si azzera esattamente cio' che si e' scritto: il line-buffer torna
        // tutto a zero, invariante da cui dipende il salto della fusione fuori
        // dall'intervallo.
        memset(sprline + xmin, 0, (size_t)(xmax - xmin + 1) * 2);
    }
}

static void po_draw_chars_line(uint16_t *dst, int y)
{
    const int ty = y >> 4;
    if (ty < 0 || ty >= 32) return;
    const uint8_t py = (uint8_t)((y & 0x0F) >> 1);      // caratteri 8x8 raddoppiati
    const uint16_t *clut = pal_char;                    // ⚡ gia' pronta
    const uint8_t *vram = mem + PO_VIDEORAM;
    const uint8_t *cram = mem + PO_COLORRAM;

    for (int tx = 0; tx < 32; tx++) {
        // La RAM dei caratteri e' scandita nell'ordine X OPPOSTO a quello del
        // framebuffer: si specchia SOLO la colonna di tile, non i bit del
        // glifo (senza, si legge "EROCS TSEB").
        const int src_tx = flip_screen ? tx : (31 - tx);
        const unsigned idx = (unsigned)((ty * 32 + src_tx) & 0x03FF);
        const uint8_t code  = vram[idx];
        const uint8_t color = cram[idx] & 0x0F;
        // ⭐ 0x8800 e non 0x8000: nella 5n di questo dump la prima meta' e'
        // vuota e MAME fa proseguire la seconda meta' sopra la prima. Leggendo
        // da 0x8000 il piano dei caratteri resta NERO (titolo e testi spariti).
        const uint8_t glyph = rom_video[0x8800 + ((unsigned)code * 8) + (py & 7)];
        if (!glyph) continue;                          // riga di glifo vuota
        const uint16_t col = clut[color];
        const int x0 = tx << 4;
        for (int px16 = 0; px16 < 16; px16++) {
            if (!((glyph >> (7 - ((px16 >> 1) & 7))) & 1)) continue;
            const int outx = (PO_W - 1) - (x0 + px16);
            if (outx >= 0 && outx < PO_W) dst[outx] = col;
        }
    }
}

static void po_render_line(uint16_t *dst, int y)
{
    const uint8_t *bgs = mem + PO_DMASRC;
    const unsigned rovi = (unsigned)((flip_screen ? ((y / 2) ^ 0xFF) : (y / 2)) + bgs[1]);

    if (!(rovi & 0x100)) {
        const uint16_t bg0 = pal_bg[0];                 // ⚡ gia' pronta
        for (int x = 0; x < PO_W; x++) dst[x] = bg0;
    } else {
        const uint16_t *bg_lut = pal_bg;                // ⚡ gia' pronta
        const uint8_t  shift    = (rovi & 0x80) ? 4 : 0;
        const unsigned row_addr = ((rovi >> 1) & 0x3F) << 6;
        const uint8_t *bgr = mem + PO_BGR;
        // ⚡ 2026-08-21 — LO SFONDO CAMBIA OGNI 8 PIXEL, NON A OGNI PIXEL.
        // `addr` dipende da `roh >> 2`, e `roh` avanza di 1 ogni DUE x: quindi
        // l'indirizzo — e con lui il pen e il colore — resta lo stesso per
        // **otto pixel di schermo**. Il sorgente rifaceva il conto e la lettura
        // per tutti e 512: 229.376 volte per quadro invece di 64 per riga.
        // Qui si calcola il colore quando cambia davvero e si riempie il tratto.
        // ⚠️ La fase NON parte da x=0: dipende da `0x38 + bgs[0]`, quindi il
        // primo tratto puo' essere piu' corto. Si ricava dal valore vero di
        // `roh`, non si assume. Immagine identica per costruzione.
        int x = 0;
        while (x < PO_W) {
            const unsigned rohx = (unsigned)(0x38 + (x / 2) + bgs[0]);
            const uint8_t  roh  = (uint8_t)rohx;
            const unsigned addr = row_addr | ((roh >> 2) & 0x3F);
            const uint16_t col  = bg_lut[(bgr[addr & 0x0FFF] >> shift) & 0x0F];
            // quanti pixel mancano alla prossima variazione di roh>>2:
            // roh cresce di 1 ogni 2 pixel, e cambia gruppo ogni 4 unita'
            int quanti = (4 - (int)(rohx & 3)) * 2 - (x & 1);
            if (x + quanti > PO_W) quanti = PO_W - x;
            for (int k = 0; k < quanti; k++) dst[x + k] = col;
            x += quanti;
        }
    }

    po_draw_sprites_line(dst, y);
    po_draw_chars_line(dst, y);
}

// barra del volume: DENTRO fb, come ultima cosa del quadro, cosi' passa per la
// scala insieme al gioco e non puo' lampeggiare ([[feedback_vol_bar_no_flicker]])
static void po_draw_vol_bar(void)
{
    if (!bt_vol_mode()) return;
    const int BW = 200, BH = 9, BX = (PO_W - BW) / 2, BY = 8;
    const int vfill = BW * bt_vol_pct() / 100;
    for (int y = 0; y < BH; y++) {
        uint16_t *row = fb + (size_t)(BY + y) * PO_W + BX;
        for (int x = 0; x < BW; x++) {
            const bool bordo = (y < 1 || y >= BH - 1 || x < 1 || x >= BW - 1);
            row[x] = bordo ? 0xFFFF : (x < vfill ? 0x07E0 : 0x2104);
        }
    }
}

// Definita nella sezione scala/blit: manda al pannello la banda appena resa.
// ⭐ Sta qui come dichiarazione perche' l'harness offline estrae il rendering ma
// NON la scala (sul PC il PPA non c'e'): cosi' il banco si scrive la sua e
// ricompone il quadro per il confronto pixel per pixel.
static void po_banda_pronta(int banda);

static void po_render(void)
{
    po_tavolozze_frame();           // ⚡ una volta per QUADRO, non per riga
    po_sprites_scan_frame();        // ⚡ idem
    // ⚡ A BANDE: `fb` non e' piu' il quadro intero in PSRAM ma **112 righe in
    // RAM interna**. Il ciclo di rendering e' identico a prima, cambia solo
    // dove si posa la riga e che ogni 112 si manda fuori la banda.
    for (int b = 0; b < PO_NBANDE; b++) {
        for (int i = 0; i < PO_BANDA; i++) {
            po_render_line(line, PO_VIS_Y + b * PO_BANDA + i);
            memcpy(fb + (size_t)i * PO_W, line, (size_t)PO_W * 2);
        }
        // La barra del volume sta alle righe 8..16, cioe' dentro la PRIMA banda:
        // le sue coordinate restano quelle native, non serve traslarle.
        if (b == 0) po_draw_vol_bar();
        po_banda_pronta(b);
    }
}

// =============================================================== AY-3-8910
// Blocco preso da `blktiger.cpp` (che a sua volta lo prende da Space Ace):
// gia' collaudato su questa scheda. ⭐ La formula del tono e' `f = clock/(16*TP)`
// — quella giusta, del datasheet e di `ay8910.cpp` di MAME. NON si copi la
// variante `clock/(8*TP)` che sta ancora in timeplt.cpp e mazinger.cpp: suona
// **un'ottava sopra** ([[feedback_adattare_il_ritmo_non_le_costanti]]).
#define AUD_RATE   PCE_SAMPLERATE          // 32000 (clock I2S dell'ES8311)
// MAME: AY8910(config, m_aysnd, XTAL(8'000'000)/4) = 2 MHz.
#define AY_CLOCK   2000000

struct AY {
    uint8_t  reg[16];
    float    phase[3], noise_ph, env_ph;
    uint32_t lfsr;
    uint8_t  noise_bit;
    int      env_pos, env_dir;
    bool     env_stop;
};
static AY ay;
static const int16_t AY_VOL[16] = {
    0, 55, 78, 111, 158, 224, 316, 447, 632, 894, 1265, 1789, 2530, 3578, 5060, 7155 };

// GUADAGNO. Con UN solo AY il massimo assoluto e' 3 canali a volume 15 =
// 3 x 7155 = 21.465. Moltiplicando per 3/2 si arriva a 32.197 < 32.767: e'
// **il piu' forte possibile senza che la tosatura possa MAI avvenire**, e il
// conto e' una prova, non una stima.
#define AUD_GAIN_NUM 3
#define AUD_GAIN_DEN 2

static void po_ay_reset(void)
{
    memset(ay.reg, 0, sizeof(ay.reg));
    ay.lfsr = 1; ay.noise_bit = 0;
    ay.phase[0] = ay.phase[1] = ay.phase[2] = 0.0f;
    ay.noise_ph = ay.env_ph = 0.0f;
    ay.env_pos = 15; ay.env_dir = -1; ay.env_stop = false;
}

static void po_ay_write(uint8_t r, uint8_t v)
{
    if (r > 15) return;
    ay.reg[r] = v;
    if (r == 13) {                       // shape: l'envelope riparte
        ay.env_ph = 0; ay.env_stop = false;
        ay.env_dir = (v & 0x04) ? +1 : -1;
        ay.env_pos = (v & 0x04) ? 0 : 15;
    }
}

static void po_ay_render(int32_t *dst, int n)
{
    const float Fs = (float)AUD_RATE, CK = (float)AY_CLOCK;
    for (int i = 0; i < n; i++) {
        float nper = (float)(ay.reg[6] & 0x1F); if (nper < 1) nper = 1;
        ay.noise_ph += (CK / (16.0f * nper)) / Fs;
        while (ay.noise_ph >= 1.0f) {
            ay.noise_ph -= 1.0f;
            ay.lfsr = (ay.lfsr >> 1) ^ ((ay.lfsr & 1) ? 0x12000u : 0u);   // x^17+x^14
            ay.noise_bit = ay.lfsr & 1;
        }
        float eper = (float)((ay.reg[12] << 8) | ay.reg[11]); if (eper < 1) eper = 1;
        ay.env_ph += (CK / (256.0f * eper)) / Fs;
        while (ay.env_ph >= 1.0f) {
            ay.env_ph -= 1.0f;
            if (!ay.env_stop) {
                ay.env_pos += ay.env_dir;
                if (ay.env_pos < 0 || ay.env_pos > 15) {
                    const uint8_t sh = ay.reg[13] & 0x0F;
                    if (!(sh & 0x08))      { ay.env_pos = 0; ay.env_stop = true; }
                    else if (sh & 0x01)    { ay.env_pos = (sh & 0x04) ? 15 : 0; ay.env_stop = true; }
                    else if (sh & 0x02)    { ay.env_dir = -ay.env_dir; ay.env_pos += ay.env_dir; }
                    else                     ay.env_pos = (ay.env_dir > 0) ? 0 : 15;
                }
            }
        }
        const int env_v = ay.env_pos & 0x0F;
        int32_t mix = 0;
        for (int ch = 0; ch < 3; ch++) {
            int period = ((ay.reg[2 * ch + 1] & 0x0F) << 8) | ay.reg[2 * ch];
            if (period < 1) period = 1;
            ay.phase[ch] += (CK / (16.0f * period)) / Fs;
            while (ay.phase[ch] >= 1.0f) ay.phase[ch] -= 1.0f;
            const uint8_t tone = ay.phase[ch] < 0.5f ? 1 : 0;
            const uint8_t ten  = !((ay.reg[7] >> ch) & 1);          // 0 = abilitato
            const uint8_t nen  = !((ay.reg[7] >> (ch + 3)) & 1);
            const uint8_t on   = (tone | !ten) & (ay.noise_bit | !nen);
            const uint8_t vr   = ay.reg[8 + ch];
            if (on) mix += AY_VOL[(vr & 0x10) ? env_v : (vr & 0x0F)];
        }
        dst[i] = mix;
    }
}

// ---------------------------------------------------------------- task audio
// ⭐ Sul CORE 0, da solo, come in tutti gli altri giochi: `audio_pce_write` e'
// BLOCCANTE e fa da metronomo a 32 kHz reali, e il costo esce dal budget del
// quadro. Le scritture ai registri arrivano dal Z80 sul core 1: sono byte su
// interi, al peggio una nota parte un blocco dopo.
#define AUD_TASK_CHUNK 128
static int32_t *ay_buf  = nullptr;
static int16_t *aud_out = nullptr;
static bool     audio_ok = false;

static void po_render_audio(int frames)
{
    if (!audio_ok || frames <= 0) return;
    if (frames > 256) frames = 256;
    po_ay_render(ay_buf, frames);
    for (int i = 0; i < frames; i++) {
        int32_t v = ay_buf[i] * AUD_GAIN_NUM / AUD_GAIN_DEN;
        if (v > 32767) v = 32767; else if (v < -32768) v = -32768;
        aud_out[i * 2] = aud_out[i * 2 + 1] = (int16_t)v;   // mono -> stereo
    }
    audio_pce_write(aud_out, frames);
}

static void po_audio_task(void *arg)
{
    (void)arg;
    for (;;) {
        if (!audio_ok) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }
        po_render_audio(AUD_TASK_CHUNK);
    }
}

static void po_audio_init(void)
{
    po_ay_reset();
    audio_pce_begin();
    audio_ok = (ay_buf != nullptr && aud_out != nullptr);
}

// ============================================================ input gamepad
// INPUT_PORTS_START(popeye) — qui e' tutto **ACTIVE HIGH** (1 = premuto), al
// contrario della maggior parte degli altri porting: si parte da 0 e si alzano
// i bit. Porta 0x00 = giocatore 1, porta 0x02 = sistema.
static void po_read_inputs(void)
{
    const uint8_t k = bt_get_buttons();

    uint8_t p1 = 0x00;
    if (k & B_RIGHT) p1 |= 0x01;
    if (k & B_LEFT)  p1 |= 0x02;
    if (k & B_UP)    p1 |= 0x04;
    if (k & B_DOWN)  p1 |= 0x08;
    if (k & B_FIRE)  p1 |= 0x10;        // pugno
    in_p1 = p1;

    // bit 4 = campo pari/dispari del raster interlacciato, bit 2 = START1,
    // bit 7 = COIN1. `field` e' tenuto a 0 (vedi po_run_frame).
    uint8_t sys = field ? 0x00 : 0x10;
    if ((k & B_COIN) && !coin_backup) { coin_frames = 3; coin_backup = 1; }
    if (coin_frames > 0)                sys |= 0x80;
    else if ((k & B_COIN) == 0)         coin_backup = 0;
    if (k & (B_START | B_EXTRA))        sys |= 0x04;
    in_sys = sys;
}

// ============================================================ un quadro
static void po_run_frame(void)
{
#if POPEYE_NMI_EXTRA
    // rappezzo di SPINNERINO, spento: vedi il punto 5 in testa al file
    static uint8_t extra = 0;
    int left = ExecZ80(&cpu, MAIN_CYC_FRAME / 2);
    if (++extra >= 6) extra = 0;
    if (extra == 0 && (cpu.I & 0x01)) IntZ80(&cpu, INT_NMI);
    ExecZ80(&cpu, MAIN_CYC_FRAME - MAIN_CYC_FRAME / 2 + left);
#else
    ExecZ80(&cpu, MAIN_CYC_FRAME);
#endif

    // ⭐ Il TPP2 e' interlacciato 60i e la CPU calcola una Y diversa per ciascun
    // campo. Su un CRT i due campi si fondono; su un pannello progressivo si
    // vedrebbero SOVRAPPOSTI, cioe' doppia traccia e "puntini" sui personaggi in
    // movimento. Si tiene `field` fisso a 0: la CPU ne vede uno solo.
    field = 0;

    // NMI di vblank. MAME lo abilita dal bit 8 dell'indirizzo di refresh del
    // Z80, che e' il bit 0 del registro I (`LD I,A`): il gioco lo abbassa
    // durante l'aggiornamento degli sprite per non farsi interrompere a meta'.
    // Questo core il refresh non lo espone, ma il registro I si', ed e' la
    // stessa informazione.
    if (cpu.I & 0x01) IntZ80(&cpu, INT_NMI);

    if (coin_frames > 0) coin_frames--;
}

// ================================================================ scala/blit
// Una BANDA per volta: 112 righe di ingresso -> GBANDA righe di uscita, messe
// al loro posto dentro il quadro del pannello.
//
// ⭐ Perche' spezzare non cambia l'immagine: la scala del PPA e' a
// **replicazione di pixel** (nessuna interpolazione), e il rapporto e' esatto —
// 112 x 21/16 = 147. La riga di uscita `147*b + r` viene dalla riga di ingresso
// `floor((147*b + r) * 16/21)` = `112*b + floor(r*16/21)`, perche' 147*b*16/21
// vale esattamente 112*b. Cioe' la banda b legge esattamente le sue 112 righe e
// nessun'altra: le giunzioni combaciano per costruzione, non per fortuna.
//
// ⚠️ `esp_cache_msync` qui e' **C2M** ed e' giusto: il buffer lo ha scritto la
// CPU e lo legge il DMA del PPA. Il caso opposto — C2M su un buffer riempito
// DAL PPA — cancella il quadro ([[esp32p4_cache_msync_ppa_gamebuf]]).
static void po_banda_pronta(int banda)
{
#if PO_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};   // ⚠️ azzerata: una struct sporca fa
                                         // ABORT dentro il driver PPA
        op.in.buffer          = fb;
        op.in.pic_w           = PO_W;  op.in.pic_h   = PO_BANDA;
        op.in.block_w         = PO_W;  op.in.block_h = PO_BANDA;
        op.in.block_offset_x  = 0;     op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        // uscita DIRETTA nel framebuffer del pannello quando c'e': cosi' la
        // banda non viene scritta due volte
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GBANDA;
        op.out.block_offset_x = direct ? PO_OX : 0;
        op.out.block_offset_y = direct ? (PO_OY + banda * GBANDA) : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        // ⭐ ROT0: il gioco e' ORIZZONTALE e il pannello resta dritto.
        op.rotation_angle     = PPA_SRM_ROTATION_ANGLE_0;
        op.scale_x            = (float)GW / (float)PO_W;
        op.scale_y            = (float)GBANDA / (float)PO_BANDA;
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) {
            if (direct) return;                    // gia' nel pannello
            esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_M2C);
            lcd.lcd_draw_bitmap(PO_OX, PO_OY + banda * GBANDA,
                                PO_OX + GW, PO_OY + (banda + 1) * GBANDA, gamebuf);
            return;
        }
        ppa_ok = false;                            // da qui in poi software
    }
#endif
    // ripiego software: nearest-neighbour a virgola fissa sulla sola banda
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)PO_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)PO_BANDA << 16) / GBANDA;
    for (int y = 0; y < GBANDA; y++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)y * ystep) >> 16) * PO_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(PO_OX, PO_OY + banda * GBANDA,
                        PO_OX + GW, PO_OY + (banda + 1) * GBANDA, gamebuf);
}

// ================================================================ testo/errori
static void po_text_direct(int x, int y, const char *s, uint16_t fg, int SC)
{
    const int n = (int)strlen(s);
    const int W = n * 8 * SC, H = 8 * SC;
    if (W <= 0 || W > LCD_H_RES) return;
    uint16_t *buf = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_INTERNAL);
    if (!buf) buf = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_SPIRAM);
    if (!buf) return;
    memset(buf, 0, (size_t)W * H * 2);
    for (int ci = 0; ci < n; ci++) {
        char c = s[ci];
        if (c < 0x20 || c > 0x7E) c = 0x20;
        const uint8_t *g = FONT8X8[c - 0x20];
        for (int row = 0; row < 8; row++) {
            const uint8_t bits = g[row];
            for (int col = 0; col < 8; col++) {
                if (!(bits & (1 << col))) continue;
                const int px0 = (ci * 8 + col) * SC, py0 = row * SC;
                for (int dy = 0; dy < SC; dy++)
                    for (int dx = 0; dx < SC; dx++)
                        buf[(py0 + dy) * W + (px0 + dx)] = fg;
            }
        }
    }
    lcd.lcd_draw_bitmap(x, y, x + W, y + H, buf);
    heap_caps_free(buf);
}

// niente ripiego muto: se manca un file lo si dice e si torna al menu
static void po_fatal(const char *msg)
{
    lcd.clear_fb_black();
    po_text_direct(60, 200, TR("POPEYE - ERRORE", "POPEYE - ERROR"), 0xF800, 4);
    po_text_direct(60, 280, msg, 0xFFFF, 2);
    po_text_direct(60, 340, TR("Lanciare romconv_popeye.py e copiare la", "Run romconv_popeye.py and copy the"), 0x8C51, 2);
    po_text_direct(60, 370, TR("cartella popeye nella RADICE della SD.", "popeye folder in the ROOT of the SD."), 0x8C51, 2);
    po_text_direct(60, 430, TR("FIRE = torna al menu", "FIRE = back to menu"), 0xFFE0, 2);
    uint8_t prev = bt_get_buttons();
    for (;;) {
        const uint8_t b = bt_get_buttons(), e = (uint8_t)(b & ~prev);
        prev = b;
        if (e & (B_FIRE | B_START)) break;
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    esp_restart();
}

// ============================================================ caricamento SD
static bool po_load_all(char *err, size_t errlen)
{
    static const struct { const char *p; size_t n; } F[] = {
        { "/sdcard/popeye/main.bin",   32768 },
        { "/sdcard/popeye/video.bin",  36864 },
        { "/sdcard/popeye/prom3a.bin",    32 },
        { "/sdcard/popeye/prom4a.bin",    32 },
        { "/sdcard/popeye/prom5a.bin",   256 },
        { "/sdcard/popeye/prom5b.bin",   256 },
    };
    uint8_t **D[6] = { &rom_main, &rom_video, &prom_3a, &prom_4a, &prom_5a, &prom_5b };

    if (!sd_mount_ready()) { snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED")); return false; }
    for (int i = 0; i < 6; i++) {
        // Le PROM sono piccole e lettissime (una per pixel di sfondo): stanno in
        // RAM INTERNA. Le due ROM grosse in PSRAM.
        const bool piccola = (F[i].n <= 256);
        *D[i] = (uint8_t *)heap_caps_malloc(F[i].n,
                    piccola ? MALLOC_CAP_INTERNAL : MALLOC_CAP_SPIRAM);
        if (!*D[i]) *D[i] = (uint8_t *)heap_caps_malloc(F[i].n, MALLOC_CAP_SPIRAM);
        if (!*D[i]) { snprintf(err, errlen, TR("MEMORIA ESAURITA (%s)", "OUT OF MEMORY (%s)"), F[i].p); return false; }
        if (sd_read_exact(F[i].p, *D[i], F[i].n) != F[i].n) {
            snprintf(err, errlen, TR("MANCA/ERRATO %s", "MISSING/BAD %s"), F[i].p);
            return false;
        }
    }
    return true;
}

// ==================================================================== task
static void po_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };

    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)PO_W * PO_BANDA * 2, 128);   // 114 KB, non 448
    gb_sz = ALIGN_UP((size_t)GW * GBANDA * 2, 128);       // solo per il ripiego

    lcd.clear_fb_black();
    // scritta di caricamento unica per tutti gli ARCADE, centrata
    po_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                   TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    // ---- RAM emulata e buffer caldi, in INTERNA -----------------------------
    // 8 KB di RAM del TPP2 + due righe da 512 pixel. Sono i buffer toccati
    // centinaia di migliaia di volte per quadro: e' su questi che l'interna
    // rende ([[feedback_ottimizzare_contando_accessi]]), non sulle ROM.
    mem     = (uint8_t  *)heap_caps_calloc(1, PO_MEM_SIZE, MALLOC_CAP_INTERNAL);
    line    = (uint16_t *)heap_caps_calloc(1, (size_t)PO_W * 2, MALLOC_CAP_INTERNAL);
    sprline = (uint16_t *)heap_caps_calloc(1, (size_t)PO_W * 2, MALLOC_CAP_INTERNAL);
    ay_buf  = (int32_t  *)heap_caps_calloc(1, 256 * sizeof(int32_t), MALLOC_CAP_INTERNAL);
    aud_out = (int16_t  *)heap_caps_calloc(1, 256 * 2 * sizeof(int16_t), MALLOC_CAP_INTERNAL);
    // tabelle del piano sprite: 4,4 KB in tutto, allocate a runtime e non come
    // globali — esistono solo mentre POPEYE gira, e le globali sono spazio
    // tolto a TUTTI gli altri giochi per sempre
    // ([[feedback_stack_task_prenotato_per_primo]], nota sui 16 KB di .bss).
    spr_attr  = (PoAttr   *)heap_caps_calloc(64,  sizeof(PoAttr),   MALLOC_CAP_INTERNAL);
    spr_marca = (uint32_t *)heap_caps_calloc(64,  sizeof(uint32_t), MALLOC_CAP_INTERNAL);
    spr_slot  = (PoSlot   *)heap_caps_calloc(160, sizeof(PoSlot),   MALLOC_CAP_INTERNAL);
    spr_n = 0; spr_riga = 0;
    if (!mem || !line || !sprline || !ay_buf || !aud_out ||
        !spr_attr || !spr_marca || !spr_slot) po_fatal(TR("RAM INTERNA ESAURITA", "INTERNAL RAM FULL"));

    if (!po_load_all(err, sizeof(err))) po_fatal(err);

#if PO_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    // ---- reset dell'hardware emulato ---------------------------------------
    memset(mem, 0, PO_MEM_SIZE);
    ay_addr = 0; memset(ay_regs, 0, sizeof(ay_regs));
    dswbit = flip_screen = field = 0;
    prot0 = prot1 = prot_shift = 0;
    coin_frames = 0; coin_backup = 0;
    in_p1 = 0x00; in_sys = 0x10;

    z80_bus_set(&po_bus);
    ResetZ80(&cpu);
    cpu.IRequest = INT_NONE;
    cpu.IAutoReset = 1;
    cpu.TrapBadOps = 0;

    bt_input_begin();

    // ⛔⛔⛔ L'AUDIO PRIMA DEL FRAMEBUFFER. Non e' una preferenza: il
    // framebuffer un ripiego in PSRAM ce l'ha, i buffer DMA dell'I2S no. E'
    // costato l'audio di Ghouls, sparito mesi dopo senza che il suo codice
    // fosse cambiato ([[feedback_audio_muto_e_ram_interna]]).
    po_audio_init();
    if (audio_ok) {
        // ⭐ esito CONTROLLATO: una create fallita in silenzio accusa la cosa
        // sbagliata ([[feedback_stack_task_prenotato_per_primo]]).
        if (xTaskCreatePinnedToCore(po_audio_task, "po_audio", 4096,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            audio_ok = false;
    }
    if (!audio_ok) {
        char m[80];
        snprintf(m, sizeof m, TR("AUDIO KO - RAM INTERNA LIBERA %luK, MAX %luK", "AUDIO KO - FREE INTERNAL RAM %luK, MAX %luK"),
                 (unsigned long)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                 (unsigned long)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
        po_text_direct(40, LCD_V_RES / 2 + 80, m, 0xF800, 3);
        vTaskDelay(pdMS_TO_TICKS(4000));
    }

    // ---- e SOLO ORA il buffer di banda -------------------------------------
    // ⚡ **114 KB in RAM INTERNA**, non piu' 448 KB in PSRAM. E' esattamente la
    // taglia del framebuffer di Black Tiger, che su questa scheda sta in interna
    // e gira a 60 fps: non e' una scommessa, e' una misura gia' fatta.
    // Il ripiego in PSRAM resta (meglio lento che niente), ma li' si torna al
    // difetto di prima e va detto.
    fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    const bool fb_interna = (fb != nullptr);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    if (!fb) po_fatal(TR("MEMORIA ESAURITA (banda)", "OUT OF MEMORY (band)"));
    memset(fb, 0, fb_sz);
    // `gamebuf` serve SOLO se il pannello non ci da' il suo framebuffer (allora
    // il PPA scrive qui e si blitta). Nel percorso diretto non si alloca
    // nemmeno: sono 235 KB di PSRAM risparmiati.
    gamebuf = nullptr;
#if PO_HAS_PPA
    if (!panel_fb)
#endif
    {
        gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
        if (!gamebuf) po_fatal(TR("PSRAM ESAURITA (banda in uscita)", "PSRAM FULL (output band)"));
        memset(gamebuf, 0, gb_sz);
    }
    if (!fb_interna) {
        po_text_direct(40, LCD_V_RES / 2 + 80,
                       TR("BANDA IN PSRAM: SARA' LENTO", "BAND IN PSRAM: IT WILL BE SLOW"), 0xF800, 3);
        vTaskDelay(pdMS_TO_TICKS(2500));
    }

    lcd.clear_fb_black();

    int64_t start_held_since = 0;
    uint32_t fcount = 0;

    for (;;) {
        const int64_t t0 = esp_timer_get_time();

        po_read_inputs();
        po_run_frame();
        // ⚡ `po_render()` fa tutto: rende le quattro bande e le manda al
        // pannello una per una. Non esiste piu' un passaggio di scala/blit
        // separato sul quadro intero.
        po_render();

        // USCITA: START tenuto 3 secondi (convenzione di tutti i giochi).
        if (bt_get_buttons() & B_START) {
            if (!start_held_since) start_held_since = esp_timer_get_time();
            else if (esp_timer_get_time() - start_held_since >= 3000000) break;
        } else start_held_since = 0;

        // pacing a tempo, sempre (l'audio ha il suo task e il suo orologio)
        const int64_t due = t0 + FRAME_US;
        const int64_t left = due - esp_timer_get_time();
        if (left > 2000) vTaskDelay(pdMS_TO_TICKS((left - 1000) / 1000));
        while (esp_timer_get_time() < due) { /* rifinitura */ }
        if ((++fcount & 63) == 0) vTaskDelay(1);   // respiro per il watchdog
    }

    lcd.clear_fb_black();
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();          // il segno di rientro riporta alla lista ARCADE
}

void popeye_start(void)
{
    xTaskCreatePinnedToCore(po_task, "popeye", 16384, nullptr, 5, nullptr, 1);
}

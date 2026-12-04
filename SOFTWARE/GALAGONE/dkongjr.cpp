// ============================================================================
// dkongjr.cpp — DONKEY KONG JR (Nintendo, 1982) sul CABINATONE (ESP32-P4).
//
// Trascrizione del porting che GIRA su SPINNERINO PLUS
// (`machines\dkongjr\dkongjr.cpp`, che li' EREDITA dalla classe `dkong`), sullo
// stesso guscio di `dkong.cpp` di questa console: buffer galagino 224x288 a 36
// righe di tile, finestra visibile 224x256 dalla riga 16, scale PPA 42/16 e
// 49/16, rotazione 270 ([[feedback_porta_non_riprogettare]]).
//
// L'HARDWARE e' quello di DONKEY KONG: Z80 + **MB8884** (un 8048) come
// generatore sonoro. Il core MCS-48 si prende dal bus condiviso `i8048_bus.h`.
//
// ⛔⛔⛔ MA E' IL SECONDO CASO, E IL LAVORO E' TUTTO LI'. Su SPINNERINO la
// parentela e' un'ereditarieta' di classe; qui i due moduli sono separati, e il
// rischio non e' il gioco nuovo — sono **le costanti di DONKEY KONG rimaste
// dentro** ([[feedback_costante_del_primo_caso]]). L'elenco, preso dalla FONTE
// riga per riga e non dedotto:
//
//   | | DONKEY KONG | DONKEY KONG JR |
//   |---|---|---|
//   | ROM del Z80        | 16 KB (`a < 16384`) | **24 KB** (`a < 0x6000`) |
//   | tile               | **256**             | **512, in DUE BANCHI** ($7C80) |
//   | banco di tavolozza | `colortable_select` | `palette_bank` (stessi bit) |
//   | blocco della DMA   | **384 byte**        | **1024 byte** |
//   | sprite, X          | `b[0] - 23`         | **`224 + 8 - b[0] - 1`** |
//   | sprite, Y          | `b[3] + 8`          | **`224 - 24 - b[3]`** |
//   | sprite, scarto     | nessuno             | **salta quelli con `b[0] == 0`** |
//   | sprite, flip       | i due bit grezzi    | **i due bit, poi `^ 1`** |
//   | registro MUS (8048)| `sfx_index ^ 0x0F`  | **`sfx_index`**, senza XOR |
//   | mappa di I/O       | indirizzi MASCHERATI (`& 0xFFF0`) | indirizzi ESATTI |
//   | $7C80              | ingresso del 2o giocatore | **scelta del banco tile** |
//   | flip screen        | non gestito         | **$7D82** (cocktail) |
//   | campioni PCM       | i suoi              | **quelli di DONKEY KONG** (v. sotto) |
//
// ⚠️ LIMITE CHE ARRIVA COL SORGENTE: i versi degli effetti **non sono quelli
// veri di Donkey Kong Jr**. Sta scritto nel porting di partenza — *«use Dkong
// sounds here to save flash memory, so the original DkongJr sounds are
// different»* — e non e' una regressione di questo porting.
//
// ⛔⛔ I DATI STANNO SULLA microSD, in `/sdcard/dkongjr/`: 14 file, 133 KB,
// generati da `romconv_dkongjr.py`.
//
// ⛔⛔⛔ LE TAVOLOZZE SONO GIRATE DAL CONVERTITORE, NON QUI (RGB565
// byte-swapped di SPINNERINO -> nativo del pannello DSI), come per dkong.
// ============================================================================
#include <Arduino.h>
#include "lingua.h"   // TR(): scritta di caricamento in italiano / inglese
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_cache.h"
#if __has_include("driver/ppa.h")
  #include "driver/ppa.h"
  #define DKJ_HAS_PPA 1
#else
  #define DKJ_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "audio_pce.h"
#include "sd_rom.h"
#include "dkongjr.h"

extern "C" {
#include "cpus/z80/Z80.h"
#include "cpus/i8048/i8048.h"
}
#include "z80_bus.h"
#include "i8048_bus.h"

#include "machines/dkongjr/tileaddr_dkj.h"          // tileaddr[36][28]
#include "machines/dkongjr/dkongjr_dipswitches.h"  // DKONGJR_DIP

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
// ⭐ NON e' copiata dal gioco accanto: e' quella di FROGGER perche' i due
// buffer sono lo stesso oggetto — lo schema galagino a **36 righe logiche**
// (`tileaddr[36][28]`, 36 x 8 = 288) i cui blitter scartano le righe 0, 1, 34 e
// 35. Restano 32 righe = **256 pixel**, dalla 16 alla 271: il quadro vero e'
// gia' dentro il buffer, con 16 px di bordo sopra e 16 sotto.
// 👉 Al PPA si da' quindi una FINESTRA (`block_offset_y = 16`, `block_h = 256`),
// non tutto il buffer: scalare le 288 righe mostrerebbe i bordi e schiaccerebbe
// l'immagine del 12,5%.
//
// Il quadro e' 224x256 con pixel NON quadri; girato, il giocatore vede un 3:4.
// Le scale del PPA sono multipli di 1/16 e perche' il rapporto sia 3:4 esatto
// serve `(224a)/(256b) = 3/4`, cioe' `b = 7a/6` con `a` multiplo di 6:
//     a = 42 -> b = 49 :  588 x 784   <- scelta (588 <= 600, ci sta)
//     a = 48 -> b = 56 :  672 x 896   -> 672 > 600, non ci sta
// Le stesse di FROGGER, NIBBLER, COMMANDO e GYRUSS.
#define DKJ_W    224              // larghezza del buffer nativo (gia' verticale)
#define DKJ_H    288              // altezza: 36 righe di tile
#define DKJ_ROWS 36
#define DKJ_COLS 28
#define DKJ_VIS_Y0 16             // prima riga VISIBILE dentro il buffer
#define DKJ_VIS_H  256            // righe visibili (32 righe di tile)

#define DKJ_PANNELLO_GIRATO 1
#if DKJ_PANNELLO_GIRATO
  // ⚠️ L'angolo NON si deduce dal ROT di MAME: dipende da **in che verso esce
  // il NOSTRO buffer** ([[ppa_srm_ordine_operazioni]] · il caso Xevious contro
  // Raiden). Qui il buffer e' costruito dagli stessi blitter di FROGGER, con lo
  // stesso `tileaddr`, quindi esce nello stesso verso e l'angolo e' lo stesso.
  // ⭐ Verificato GUARDANDO l'immagine, non ragionandoci: l'harness
  // `_verify_gfx/dkong_harness` ricompone il pannello e confronta il titolo con
  // lo screenshot MAME.
  #define DKJ_ROT_PPA PPA_SRM_ROTATION_ANGLE_270
  #define GW    784                     // 256 x 3,0625 (49/16) — asse X del gioco
  #define GH    588                     // 224 x 2,625  (42/16) — asse Y del gioco
#else
  #define DKJ_ROT_PPA PPA_SRM_ROTATION_ANGLE_0
  #define GW    448
  #define GH    512
#endif
#define DKJ_OX ((LCD_H_RES - GW) / 2)
#define DKJ_OY ((LCD_V_RES - GH) / 2)

#define FRAME_US 16667                  // 60 Hz

// ⚠️ `INST_PER_FRAME` del sorgente: 1250 giri x 4 passi del Z80. E' un numero
// gia' pagato dal collaudo su hardware, non si tocca.
#define DKJ_INST_PER_FRAME 1250

// La RAM in un blocco solo, con gli stessi indici del sorgente. Il gioco vede
// $6000-$77FF come un'unica finestra e il porting la indirizza sottraendo
// 0x6000, quindi qui basta un blocco da 6 KB.
//   +0x0000  $6000  RAM di lavoro
//   +0x0900  $6900  sprite (sorgente della DMA)
//   +0x1000  $7000  sprite (destinazione della DMA, quella che si disegna)
//   +0x1400  $7400  videoram dei caratteri
#define DKJ_MEM_SIZE 0x1800

// ---------------------------------------------------------------- audio
// ⭐⭐ IL RITMO NON SI TOCCA, e la ragione e' un numero: l'I2S di SPINNERINO e
// quello del CABINATONE girano **tutti e due a 32 kHz**
// ([[spinnerino_audio_i2s_32khz]] · `PCE_SAMPLERATE`). Quando il rate di
// destinazione e' lo stesso, l'unica cosa giusta e' trascrivere
// ([[feedback_adattare_il_ritmo_non_le_costanti]]: si ricampiona solo se il
// ritmo cambia).
//
// ⛔⛔ E il ramo da trascrivere e' quello con `WORKAROUND_I2S_APLL_PROBLEM`,
// che su SPINNERINO **e' attivo** (`emulation/audio.h:20`, ramo
// `SND_I2S_DIGITAL`). Non e' un dettaglio di compilazione: i due rami fanno
// cose diverse, e l'ALTRO e' rotto.
//   · ramo attivo  : dal buffer da 64 byte se ne consumano **32 per blocco**,
//                    ognuno suonato DUE volte (`i/2`), e `rptr` avanza ogni
//                    due blocchi. Anche i campioni PCM avanzano un byte ogni
//                    due uscite. Cioe' la sorgente gira a **SR/2 = 16 kHz**.
//   · ramo spento  : legge `[i]` ma **non incrementa mai `rptr`** (l'unica riga
//                    che lo fa sta dentro l'`#ifdef`) -> suonerebbe per sempre
//                    i primi 64 byte prodotti. Trascriverlo avrebbe dato un
//                    ronzio fisso, e sarebbe sembrato un difetto del porting.
//
// ⭐⭐⭐ IL RITMO DELLA SORGENTE E' MISURATO, E PER **QUESTA** ROM.
// Su DONKEY KONG il porting suonava a 1,36x perche' consumava 32 byte per
// blocco (= 16.000 campioni/s) mentre il DAC gira molto piu' piano. Il numero
// pero' non si eredita dal gioco accanto: e' un'altra ROM sonora, e andava
// rimisurato ([[feedback_costante_del_primo_caso]] — anche un RITMO e' una
// costante del primo caso).
// `_verify_gfx/dkong_harness/dksnd.c --noxor` fa girare `dkongjr/rom2.bin` col
// core del progetto e conta i **cicli macchina** (non le istruzioni: sul MCS-48
// sono 1 o 2 ciascuna) fra due scritture sulla porta 1:
//     **34,2-34,7 cicli per campione -> 11.539-11.702 Hz**
// contro i 34,2-34,8 / 11.505-11.685 di Donkey Kong. I due programmi sonori
// hanno lo stesso ciclo di uscita, e il valore tarato su hardware che
// SPINNERINO usa nell'altro ramo (`i2s_set_sample_rates(..., 11765)`) va bene
// per tutti e due — ma ora si sa, invece di sperarlo.
// ⚠️ `--noxor` non e' un dettaglio dell'harness: Jr legge il registro MUS senza
// l'inversione, e misurarlo con lo XOR di dkong avrebbe fatto imboccare
// all'8048 il ramo sbagliato.
//
// ✅ LA CURA E' UN RICAMPIONAMENTO, non una costante ritoccata. Il blocco che
// genera l'audio resta INTATTO e gira al SUO ritmo; in mezzo si mette un
// accumulatore a virgola fissa che avanza nella sorgente di 11.765 passi ogni
// 32.000 campioni di uscita ([[feedback_adattare_il_ritmo_non_le_costanti]]:
// una costante si ritocca, una dozzina si ricampiona — e qui il ritmo governa
// **sia** i campioni dell'8048 **sia** i tre canali PCM, che vanno rallentati
// insieme o si sfasano).
// ⭐ Rallentando il consumo l'8048 emulato viene frenato di piu' dalla coda,
// quindi rallenta anche il suo tempo interno: la musica torna al passo giusto,
// non solo l'intonazione.
// ⚠️ Il margine c'e' ed e' misurato anche qui: l'8048 di Jr puo' produrre fino
// a **16.476 campioni/s** (7500 istruzioni per quadro / 27,31 per campione),
// molto piu' degli 11.765 che ora gli si chiedono.
#define AUD_RATE    PCE_SAMPLERATE      // 32000, clock dell'I2S/ES8311
#define AUD_CHUNK   64

// Il ritmo VERO della sorgente. Scritto come numero perche' e' una frequenza
// misurata, e il passo si ricava da lui: cosi' resta giusto a qualunque
// `AUD_RATE` e nessuno lo «corregge» piu'.
#define DKJ_SRC_HZ   11765
#define DKJ_STEP16   ((uint32_t)(((uint64_t)DKJ_SRC_HZ << 16) / AUD_RATE))   // 24094

#define DKJ_AQ_LEN   16
#define DKJ_AQ_MASK  (DKJ_AQ_LEN - 1)

// ---------------------------------------------------------------- i dati (SD)
static uint8_t        *rom1 = nullptr;      // [16384] Z80
static uint8_t        *rom2 = nullptr;      // [4096]  8048 (programma + tabelle)
static uint16_t       *tiles = nullptr;     // [256][8]
static uint32_t       *sprites = nullptr;   // [4][128][16]
static uint16_t       *cmap = nullptr;      // [4][256][4]  RGB565 NATIVI
static uint16_t       *cmaps = nullptr;     // [4][16][4]   RGB565 NATIVI
static int8_t         *smp[8] = { nullptr };
static size_t          smp_len[8] = { 0 };

// ---------------------------------------------------------------- stato
static uint8_t  *memory = nullptr;
static uint16_t *fb = nullptr, *gamebuf = nullptr;
static size_t    fb_sz = 0, gb_sz = 0;
static void     *panel_fb = nullptr;
static ppa_client_handle_t ppa = nullptr;
static bool ppa_ok = false;
static bool ppa_direct = false;

static Z80      cpu;
static i8048_state_S cpu_8048;
static uint8_t  irq_enable = 0;
// ⛔ In dkong questo si chiama `colortable_select`. Qui e' `palette_bank`, e i
// bit arrivano dagli stessi due indirizzi ($7D86/$7D87): stesso meccanismo,
// nome diverso — tenuto quello della fonte per poterla rileggere accanto.
static uint8_t  palette_bank = 0;
// ⛔⛔ NON esiste in dkong: Jr ha 512 tile e commuta il banco da $7C80.
static uint8_t  gfx_bank = 0;
// cocktail: c'e' nel sorgente e si trascrive, anche se il mobile e' upright
static uint8_t  flip_screen = 0;
static uint8_t  sfx_index = 0x00;

// coda dei campioni prodotti dall'8048 sulla porta 1
static uint8_t  aq[DKJ_AQ_LEN][64];
static uint8_t  aq_rptr = 0, aq_wptr = 0;
static uint8_t  aq_assembly[64];
static int      aq_bptr = 0;
// cursore del RICAMPIONATORE: dove siamo dentro il blocco da 64 byte, e la
// frazione di campione avanzata (virgola fissa 16.16). Sostituiscono
// `obuf_toggle`, che serviva al raddoppio 1:2 di prima.
static uint32_t src_acc = 0;
static uint8_t  src_idx = 0;

// i tre canali di campioni PCM (walk, jump, stomp e i loro fratelli)
static uint16_t     smp_cnt[6] = { 0, 0, 0, 0, 0, 0 };
static const int8_t *smp_ptr[6] = { nullptr };

struct Sprite { short x, y; uint16_t code; uint8_t color, flags; };
static Sprite sprite[96];
static int    active_sprites = 0;
static uint16_t *rt = nullptr;          // base della striscia in disegno

// ⭐ Contatori dei due rappezzi qui sotto: servono a DIRE quante volte sono
// scattati invece di lasciarli come opinioni ([[feedback_verify_before_estimate]]).
// L'harness li stampa; nel firmware non li legge nessuno e costano 8 byte.
static unsigned long spr_clip_dx = 0;   // sprite che sfora a destra
static unsigned long spr_px_fuori = 0;  // pixel scartati oltre il bordo

static void dkj_trigger_sound(char snd);

// ============================================================ bus Z80
// Trascritto alla lettera da `dkongjr::rdZ80` / `wrZ80` / `opZ80`.
// ⛔ LA ROM ARRIVA A $6000 (24 KB), non a $4000: e' la prima costante del primo
// caso, e sbagliarla vorrebbe dire eseguire RAM invece di codice.
static uint8_t dkj_op(uint16_t a)
{
    return (a < 0x6000) ? rom1[a] : 0xFF;
}

static uint8_t dkj_rd(uint16_t a)
{
    if (a < 0x6000) return rom1[a];

    // $6000-$77FF: RAM, sprite e videoram in una finestra sola
    if (((a & 0xF000) == 0x6000) || ((a & 0xF800) == 0x7000))
        return memory[a - 0x6000];

    // ⛔ INDIRIZZI ESATTI, non mascherati come in dkong: il sorgente di Jr
    // confronta `Addr == 0x7c00` e non `(Addr & 0xfff0)`. Trascritto com'e'.
    if (a == 0x7C00) {                            // IN0: joystick + salto
        const uint8_t k = bt_get_buttons();
        uint8_t r = 0x00;
        if (k & B_RIGHT) r |= 0x01;
        if (k & B_LEFT)  r |= 0x02;
        if (k & B_UP)    r |= 0x04;
        if (k & B_DOWN)  r |= 0x08;
        if (k & B_FIRE)  r |= 0x10;
        return r;
    }
    if (a == 0x7C80) return 0x00;                 // IN1: il 2o giocatore

    if (a == 0x7D00) {                            // IN2: gettone e START
        const uint8_t k = bt_get_buttons();
        uint8_t r = 0x00;
        if (k & B_COIN)  r |= 0x80;
        if (k & B_START) r |= 0x04;
        return r;
    }
    if (a == 0x7D80) return DKONGJR_DIP;

    return 0xFF;
}

static void dkj_wr(uint16_t a, uint8_t v)
{
    if (((a & 0xF000) == 0x6000) || ((a & 0xF800) == 0x7000)) {
        memory[a - 0x6000] = v;
        return;
    }

    if (a >= 0x7800 && a <= 0x780F) return;       // registri della DMA: ignorati

    if (a == 0x7C00) { sfx_index = v; return; }   // effetto musicale per l'8048

    // ⛔⛔ $7C80 QUI E' LA SCELTA DEL BANCO DEI TILE, non un ingresso: Jr ha
    // **512 tile** e ne vede 256 per volta. E' la costante del primo caso piu'
    // insidiosa di tutte — senza, il gioco disegnerebbe meta' grafica sbagliata
    // senza nessun errore.
    if (a == 0x7C80) { gfx_bank = (uint8_t)(v & 1); return; }

    // $7D00..$7D03: salita, salto, atterraggio, ruggito
    if (a >= 0x7D00 && a <= 0x7D03) {
        if (v) dkj_trigger_sound((char)(a & 7));
        return;
    }
    if (a == 0x7D04) { cpu_8048.T1 = !(v & 1); return; }
    if (a == 0x7D05) { cpu_8048.T0 = !(v & 1); return; }
    if (a == 0x7D06) { if (v) dkj_trigger_sound((char)(a & 7)); return; }
    if (a == 0x7D07) return;                      // intonazione del passo: non usata

    if (a >= 0x7D80 && a <= 0x7D87) {
        const uint8_t bit = (uint8_t)(v & 1);
        // ⚠️ `ultimo` e' statico come nel sorgente: il suono della caduta parte
        // sul FRONTE, non sul livello.
        static uint8_t ultimo = 0;
        switch (a & 0x07) {
            case 0: cpu_8048.notINT = !bit; break;
            case 1: if (bit && !ultimo) dkj_trigger_sound(4); ultimo = bit; break;
            case 2: flip_screen = bit; break;
            case 4: irq_enable = bit; break;
            // ⛔ La DMA di Jr copia **1024 byte**, non 384 come Donkey Kong.
            case 5: if (bit) memcpy(memory + 0x1000, memory + 0x0900, 1024); break;
            case 6: if (bit) palette_bank |= 1; else palette_bank &= (uint8_t)~1; break;
            case 7: if (bit) palette_bank |= 2; else palette_bank &= (uint8_t)~2; break;
            default: break;
        }
        return;
    }
}

static uint8_t dkj_in(uint16_t) { return 0xFF; }
static void    dkj_out(uint16_t, uint8_t) { }

static const Z80Bus DKJ_BUS = { dkj_rd, dkj_wr, dkj_in, dkj_out, dkj_op };

// ============================================================ bus 8048 (MB8884)
// Trascritto alla lettera da `dkong::wrI8048_port` / `rdI8048_*`.
static void dkj8048_pw(i8048_state_S *st, unsigned char port, unsigned char val)
{
    if (port == 0) return;

    if (port == 1) {
        // Ogni scrittura sulla porta 1 e' UN campione. Si accumulano in blocchi
        // da 64 e si passano al task audio attraverso la coda.
        aq_assembly[aq_bptr++] = val;
        if (aq_bptr == 64) {
            aq_bptr = 0;
            // Non deve mai succedere di arrivare qui con la coda piena: e'
            // `dkj_run_frame` a fermare l'8048 finche' non si libera un posto.
            if (((aq_wptr + 1) & DKJ_AQ_MASK) != aq_rptr) {
                memcpy(aq[aq_wptr], aq_assembly, 64);
                aq_wptr = (uint8_t)((aq_wptr + 1) & DKJ_AQ_MASK);
            }
        }
        return;
    }

    if (port == 2) st->p2_state = val;
}

static unsigned char dkj8048_pr(i8048_state_S *st, unsigned char port)
{
    if (port == 2) return st->p2_state;
    return 0;
}

static unsigned char dkj8048_xr(i8048_state_S *st, unsigned char addr)
{
    // ⛔ IL REGISTRO MUS QUI **NON** SI INVERTE. Donkey Kong restituisce
    // `sfx_index ^ 0x0F`, Donkey Kong Jr `sfx_index` e basta: e' scritto cosi'
    // nella fonte, e con lo XOR di troppo l'8048 imbocca il ramo sbagliato e
    // suona un'altra cosa — senza nessun errore che lo dica.
    if (st->p2_state & 0x40) return (unsigned char)sfx_index;
    return rom2[2048 + addr + 256 * (st->p2_state & 7)];
}

static void dkj8048_xw(i8048_state_S *, unsigned char, unsigned char) { }

static unsigned char dkj8048_rr(i8048_state_S *, unsigned short addr)
{
    return rom2[addr & 0x0FFF];
}

static const I8048Bus DKJ_8048_BUS = {
    dkj8048_pw, dkj8048_pr, dkj8048_xw, dkj8048_xr, dkj8048_rr
};

// ============================================================ campioni PCM
static void dkj_trigger_sound(char snd)
{
    // indici in `smp[]`: 0,1,2 = passi · 3 = salto · 4 = martello · 5 = ruggito
    // 6 = caduta · 7 = mascella
    switch (snd) {
        case 0: {
            // i passi: uno dei tre a caso, come nel sorgente
            const int r = rand() % 3;
            smp_cnt[0] = (uint16_t)smp_len[r];  smp_ptr[0] = smp[r];  break;
        }
        case 1: smp_cnt[1] = (uint16_t)smp_len[3]; smp_ptr[1] = smp[3]; break;
        case 2: smp_cnt[2] = (uint16_t)smp_len[4]; smp_ptr[2] = smp[4]; break;
        case 3: smp_cnt[3] = (uint16_t)smp_len[5]; smp_ptr[3] = smp[5]; break;
        case 4: smp_cnt[4] = (uint16_t)smp_len[6]; smp_ptr[4] = smp[6]; break;
        case 6: smp_cnt[5] = (uint16_t)smp_len[7]; smp_ptr[5] = smp[7]; break;
        default: break;
    }
}

// ============================================================ disegno
// ⛔⛔ 512 TILE, non 256: il codice a 8 bit letto dalla videoram indirizza solo
// meta' della tavola, e la meta' la sceglie `gfx_bank` ($7C80).
static inline const uint16_t *dkj_tile(uint8_t code)
{
    return tiles + ((size_t)code + 256u * gfx_bank) * 8;
}
static inline const uint16_t *dkj_tile_colors(int idx)   { return cmap + ((size_t)palette_bank * 256 + idx) * 4; }
static inline const uint16_t *dkj_spr_colors(uint8_t c)  { return cmaps + ((size_t)palette_bank * 16 + c) * 4; }
static inline const uint32_t *dkj_spr(uint8_t flags, uint16_t code)
{
    return sprites + ((size_t)(flags & 3) * 128 + code) * 16;
}

// un tile 8x8
static void dkj_blit_tile(short row, char col)
{
    if (row < 2 || row >= 34) return;

    const uint16_t addr = tileaddr[row][col];
    const uint8_t  code = memory[0x1400 + addr];
    if (code == 0x10) return;                        // il tile vuoto di dkong

    const uint16_t *tile = dkj_tile(code);
    // ⭐ Donkey Kong ha una tavolozza per POSIZIONE: l'indice dipende dalla riga
    // e dal gruppo di 4 colonne. Trascritto identico al sorgente.
    const uint16_t *colors = dkj_tile_colors(row - 2 + 32 * (col / 4));

    uint16_t *ptr = rt + 8 * col;
    for (char r = 0; r < 8; r++, ptr += (DKJ_W - 8)) {
        uint16_t pix = *tile++;
        for (char c = 0; c < 8; c++, pix >>= 2) {
            if (pix & 3) *ptr = colors[pix & 3];
            ptr++;
        }
    }
}

// uno sprite 16x16
// ⚠️ Donkey Kong ha una routine sua: qui il NERO non e' sempre trasparente, lo
// usa per mascherare. Il sorgente lo dice e questa e' la ragione per cui non si
// puo' riusare il blitter di un altro gioco.
static void dkj_blit_sprite(short row, uint8_t s)
{
    const uint32_t *spr    = dkj_spr(sprite[s].flags, (uint16_t)sprite[s].code);
    const uint16_t *colors = dkj_spr_colors(sprite[s].color);

    // maschera per gli sprite tagliati a sinistra o a destra
    uint32_t mask = 0xFFFFFFFFu;
    if (sprite[s].x < 0) mask <<= (-2 * sprite[s].x);
    // ⛔⛔ RAPPEZZO, ed e' un difetto VERO del sorgente, non una scelta di
    // stile. Li' c'e' scritto `mask >>= 2*(x - 224 - 16)`: mancano le parentesi,
    // il conto viene `x - 240` ed e' NEGATIVO per ogni x che entra in questo
    // ramo (x sta fra 209 e 223). Uno spostamento di quantita' negativa e'
    // comportamento indefinito, e su RISC-V l'hardware usa i 5 bit bassi: per
    // x=209 diventa `>> 2` invece di `>> 30`, cioe' la maschera non taglia
    // NIENTE e lo sprite scrive fino a 15 pixel oltre il bordo destro — dentro
    // la riga successiva del buffer, o oltre il buffer sull'ultima riga.
    // Qui il conto e' `x - (224-16)`, che e' quello che il commento del sorgente
    // descrive; il numero di volte che scatta lo conta `spr_clip_dx`.
    // E' la stessa famiglia del rappezzo gia' fatto su FROGGER (lo spostamento
    // negativo sugli sprite a destra, 72 volte nell'attract).
    if (sprite[s].x > DKJ_W - 16) {
        mask >>= (2 * (sprite[s].x - (DKJ_W - 16)));
        spr_clip_dx++;
    }

    const short y_offset = sprite[s].y - 8 * row;

    unsigned char lines2draw = 8;
    if (y_offset < -8) lines2draw = (unsigned char)(16 + y_offset);

    unsigned short startline = 0;
    if (y_offset > 0) {
        startline  = (unsigned short)y_offset;
        lines2draw = (unsigned char)(8 - y_offset);
    }
    if (y_offset < 0) spr -= y_offset;

    uint16_t *ptr = rt + sprite[s].x + (size_t)DKJ_W * startline;
    const short x0 = sprite[s].x;

    for (char r = 0; r < (char)lines2draw; r++, ptr += (DKJ_W - 16)) {
        uint32_t pix = *spr++ & mask;
        for (char c = 0; c < 16; c++, pix >>= 2) {
            // ⛔ La seconda meta' dello stesso rappezzo: anche con la maschera
            // giusta il puntatore avanza comunque di 16, quindi la guardia sulla
            // COLONNA e' quella che garantisce che non si scriva mai fuori dalla
            // riga. Costa un confronto per pixel ed e' l'unica rete vera.
            const short px = (short)(x0 + c);
            if (px < 0 || px >= DKJ_W) { spr_px_fuori++; ptr++; continue; }
            if (pix & 3) *ptr = colors[pix & 3];
            ptr++;
        }
    }
}

static void dkj_extract_sprites(void)
{
    active_sprites = 0;
    for (int idx = 0; idx < 96 && active_sprites < 92; idx++) {
        // gli sprite stanno a $7000, cioe' dove la DMA li ha appena copiati
        const uint8_t *b = memory + 0x1000 + 4 * idx;
        // ⛔ Jr SCARTA le voci con il primo byte a zero; dkong non lo fa.
        if (b[0] == 0) continue;

        Sprite s;
        // ⛔⛔ Le due formule di posizione sono DIVERSE da quelle di dkong, e
        // non di poco: qui X e Y sono SPECCHIATE (`224 + 8 - b[0] - 1` e
        // `224 - 24 - b[3]`) invece che traslate. Copiare quelle di dkong
        // metterebbe ogni sprite nel posto sbagliato.
        s.x = (short)(224 + 8 - b[0] - 1);
        s.y = (short)(224 - 24 - b[3]);
        s.code  = (uint16_t)(b[1] & 0x7F);
        s.color = (uint8_t)(b[2] & 0x0F);

        // ⚠️ Trascritto com'e': si prendono i due bit di orientamento e poi si
        // inverte il bit 0. Il commento del sorgente dice «inverti solo Flip Y»
        // ma il codice fa `^ 1`, che e' il bit del flip X: fra i due vince il
        // CODICE, che e' quello che gira sul cabinato
        // ([[feedback_porta_non_riprogettare]]).
        const uint8_t grezzi = (uint8_t)(((b[2] & 0x80) ? 1 : 0) | ((b[1] & 0x80) ? 2 : 0));
        s.flags = (uint8_t)(grezzi ^ 1);

        if (flip_screen) {                        // cocktail
            s.x = (short)(224 - 16 - s.x);
            s.y = (short)(224 - 16 - s.y);
            s.flags ^= 3;
        }

        if (s.y > -16 && s.y < DKJ_H && s.x > -16 && s.x < DKJ_W)
            sprite[active_sprites++] = s;
    }
}

static void dkj_render_strip(short row)
{
    for (char col = 0; col < DKJ_COLS; col++) dkj_blit_tile(row, col);

    for (uint8_t s = 0; s < (uint8_t)active_sprites; s++)
        if (sprite[s].y < 8 * (row + 1) && (sprite[s].y + 16) > 8 * row)
            dkj_blit_sprite(row, s);
}

static void dkj_render(void)
{
    dkj_extract_sprites();
    memset(fb, 0, (size_t)DKJ_W * DKJ_H * 2);
    for (short srow = 0; srow < DKJ_ROWS; srow++) {
        rt = fb + (size_t)srow * 8 * DKJ_W;
        dkj_render_strip(srow);
    }
}

// ⛔⛔ La barra del volume va nella BANDA NERA del pannello, in pixel di
// PANNELLO e non di gioco. Stessa funzione e stesse misure di Frogger, Nibbler,
// Commando, Pac-Man, Bomb Jack, Burnin' Rubber, MotoRace e 1942.
static void dkj_vol_bar_pannello(void)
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

// ============================================================ audio
static bool     audio_ok = false;
static int16_t *aud_out = nullptr;

// un blocco di 64 campioni: e' il pezzo che l'harness chiama per il WAV.
// Il mix e' quello di `audio.cpp:594` di SPINNERINO (ramo WORKAROUND, l'unico
// attivo e l'unico che avanza `rptr`); cio' che cambia e' **come si avanza
// nella sorgente**, che ora e' ricampionata invece che raddoppiata — vedi il
// blocco delle costanti audio.
static void dkj_audio_block(void)
{
    for (int i = 0; i < AUD_CHUNK; i++) {
        // ⭐ Il riposo del DAC e' **128**, non 0 (8 bit SENZA SEGNO): con lo
        // zero, il centraggio qui sotto trasformerebbe ogni vuoto della coda in
        // un offset di -8192, cioe' un click
        // ([[feedback_dac_unipolare_va_centrato]]).
        short value = 128;

        if (aq_rptr != aq_wptr)
            value = (short)aq[aq_rptr][src_idx];

        // i tre canali PCM, con i loro pesi: >>2, >>1, >>0
        for (char j = 0; j < 3; j++)
            if (smp_cnt[j]) value = (short)(value + (*smp_ptr[j] >> (2 - j)));

        // ⭐ Il segnale dell'8048 e' un DAC a 8 bit senza segno centrato su 128;
        // i campioni PCM sono con segno e ci si sommano. Si centra e si scala
        // una volta sola, alla fine.
        int v = ((int)value - 128) * 64;
        if (v >  32767) v =  32767;
        if (v < -32768) v = -32768;
        aud_out[i * 2] = aud_out[i * 2 + 1] = (int16_t)v;   // il DAC e' MONO

        // ⭐ L'AVANZAMENTO DELLA SORGENTE, tutto in un punto solo: l'8048 e i
        // tre canali PCM sono registrati allo STESSO ritmo (11.765 Hz) e devono
        // avanzare insieme, o si sfasano fra loro.
        // ⚠️ E' un `while`, non un `if`: se un domani `AUD_RATE` scendesse sotto
        // `DKJ_SRC_HZ` servirebbe piu' di un passo per campione. Oggi il passo e'
        // 0,368 e il ciclo gira al massimo una volta.
        src_acc += DKJ_STEP16;
        while (src_acc >= 0x10000u) {
            src_acc -= 0x10000u;
            for (char j = 0; j < 3; j++)
                if (smp_cnt[j]) { smp_ptr[j]++; smp_cnt[j]--; }
            if (++src_idx >= 64) {
                src_idx = 0;
                if (aq_rptr != aq_wptr)
                    aq_rptr = (uint8_t)((aq_rptr + 1) & DKJ_AQ_MASK);
            }
        }
    }
    audio_pce_write(aud_out, AUD_CHUNK);
}

static void dkj_audio_init(void)
{
    aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!aud_out) return;
    audio_pce_begin();
    audio_ok = true;
}

static void dkj_audio_task(void *arg) { (void)arg; for (;;) dkj_audio_block(); }

// ============================================================ scala + blit
static void dkj_scale(void)
{
#if DKJ_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};
        op.in.buffer          = fb;
        op.in.pic_w           = DKJ_W;      op.in.pic_h   = DKJ_H;
        // LA FINESTRA: solo le 256 righe visibili, dalla 16 (vedi «geometria»).
        op.in.block_w         = DKJ_W;      op.in.block_h = DKJ_VIS_H;
        op.in.block_offset_x  = 0;         op.in.block_offset_y = DKJ_VIS_Y0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? DKJ_OX : 0;
        op.out.block_offset_y = direct ? DKJ_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = DKJ_ROT_PPA;
#if DKJ_PANNELLO_GIRATO
        // ⚠️ Con la rotazione di 90/270 gli assi si SCAMBIANO: la scala X va
        // riferita a GH e la Y a GW ([[ppa_srm_ordine_operazioni]]).
        op.scale_x            = (float)GH / (float)DKJ_W;      // 588/224 = 2,625
        op.scale_y            = (float)GW / (float)DKJ_VIS_H;  // 784/256 = 3,0625
#else
        op.scale_x            = (float)GW / (float)DKJ_W;
        op.scale_y            = (float)GH / (float)DKJ_VIS_H;
#endif
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) { ppa_direct = direct; return; }
        ppa_ok = false;
    }
#endif
    // ripiego software: nessuna rotazione, solo scala. Serve a non restare al
    // buio se il PPA non si registra.
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)DKJ_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)DKJ_VIS_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(DKJ_VIS_Y0 + (((uint32_t)y * ystep) >> 16)) * DKJ_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void dkj_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(DKJ_OX, DKJ_OY, DKJ_OX + GW, DKJ_OY + GH, gamebuf);
}

// ============================================================ esecuzione CPU
// Trascritto alla lettera. Le due CPU avanzano INTRECCIATE — quattro passi del
// Z80 e sei dell'8048 per giro — e l'8048 gira **solo se c'e' posto nella
// coda audio**: e' quel freno a tenere il ritmo del suono, e il commento del
// sorgente lo dice («l'8048 sembra aver bisogno di piu' tempo del Z80 stesso»).
static void dkj_run_frame(void)
{
    for (int i = 0; i < DKJ_INST_PER_FRAME; i++) {
        StepZ80(&cpu); StepZ80(&cpu); StepZ80(&cpu); StepZ80(&cpu);

        if (((aq_wptr + 1) & DKJ_AQ_MASK) != aq_rptr) {
            i8048_step(&cpu_8048); i8048_step(&cpu_8048);
            i8048_step(&cpu_8048); i8048_step(&cpu_8048);
            i8048_step(&cpu_8048); i8048_step(&cpu_8048);
        }
    }

    if (irq_enable) IntZ80(&cpu, INT_NMI);
}

// ============================================================ caricamento SD
static bool dkj_load_all(char *err, size_t errlen)
{
    struct F { const char *p; size_t n; };
    // ⛔ DUE misure diverse da dkong, e sono quelle che il converter scrive:
    // la ROM del Z80 e' 24 KB (non 16) e i tile sono 512 (non 256).
    static const F FILE_FISSI[] = {
        { "/sdcard/dkongjr/rom1.bin",    24576 },   // 24 KB, non 16
        { "/sdcard/dkongjr/rom2.bin",     4096 },
        { "/sdcard/dkongjr/tiles.bin",    8192 },   // 512 x 8 uint16, non 256
        { "/sdcard/dkongjr/sprites.bin", 32768 },   // 4 x 128 x 16 uint32
        { "/sdcard/dkongjr/cmap.bin",     8192 },   // 4 x 256 x 4 uint16
        { "/sdcard/dkongjr/cmaps.bin",     512 },   // 4 x 16 x 4 uint16
    };
    void **D[6] = { (void **)&rom1, (void **)&rom2, (void **)&tiles,
                    (void **)&sprites, (void **)&cmap, (void **)&cmaps };

    // ⭐ I campioni hanno lunghezze diverse e sono LORO a dire quanto sono
    // lunghi: il file si legge tutto, e la lunghezza serve poi a `trigger_sound`.
    // ⚠️ Un file mancante qui NON e' fatale: si perde quel suono, non il gioco.
    static const char *SMP_PATH[8] = {
        "/sdcard/dkongjr/s_walk0.bin", "/sdcard/dkongjr/s_walk1.bin",
        "/sdcard/dkongjr/s_walk2.bin", "/sdcard/dkongjr/s_jump.bin",
        "/sdcard/dkongjr/s_stomp.bin", "/sdcard/dkongjr/s_roar.bin",
        "/sdcard/dkongjr/s_fall.bin",  "/sdcard/dkongjr/s_snap.bin",
    };
    static const size_t SMP_LEN[8] = { 2204, 1706, 1495, 5620, 5970, 7970, 20610, 11958 };

    if (!sd_mount_ready()) { snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED")); return false; }

    for (int i = 0; i < 6; i++) {
        // ⭐ Le tavolozze e i tile sono i buffer CALDI: letti una volta per
        // pixel disegnato. Vanno in RAM INTERNA, le ROM in PSRAM
        // ([[feedback_ottimizzare_contando_accessi]]: non conta quanta memoria
        // si sposta, conta quanti accessi la toccano).
        const bool calda = (i >= 2);
        *D[i] = heap_caps_malloc(FILE_FISSI[i].n,
                    calda ? MALLOC_CAP_INTERNAL : MALLOC_CAP_SPIRAM);
        if (!*D[i]) *D[i] = heap_caps_malloc(FILE_FISSI[i].n, MALLOC_CAP_SPIRAM);
        if (!*D[i]) { snprintf(err, errlen, TR("MEMORIA ESAURITA (%s)", "OUT OF MEMORY (%s)"), FILE_FISSI[i].p); return false; }
        if (sd_read_exact(FILE_FISSI[i].p, *D[i], FILE_FISSI[i].n) != FILE_FISSI[i].n) {
            snprintf(err, errlen, TR("MANCA/ERRATO %s", "MISSING/BAD %s"), FILE_FISSI[i].p);
            return false;
        }
    }

    for (int i = 0; i < 8; i++) {
        smp[i] = (int8_t *)heap_caps_malloc(SMP_LEN[i], MALLOC_CAP_SPIRAM);
        if (!smp[i]) { smp_len[i] = 0; continue; }
        if (sd_read_exact(SMP_PATH[i], smp[i], SMP_LEN[i]) != SMP_LEN[i]) {
            heap_caps_free(smp[i]); smp[i] = nullptr; smp_len[i] = 0;
            continue;
        }
        smp_len[i] = SMP_LEN[i];
    }
    return true;
}

// ---------------------------------------------------------------- messaggi
static void dkj_text_direct(int x, int y, const char *s, uint16_t fg, int SC);

static void dkj_fatal(const char *msg)
{
    lcd.clear_fb_black();
    for (int k = 0; k < 3; k++) {
        dkj_text_direct(40, 240, "DONKEY KONG JR", 0xFFE0, 5);
        dkj_text_direct(40, 320, msg, 0xF800, 3);
        dkj_text_direct(40, 380, TR("START torna al menu", "START back to menu"), 0x8C51, 2);
    }
    uint8_t prev = bt_get_buttons();
    for (;;) {
        const uint8_t b = bt_get_buttons();
        const uint8_t e = b & ~prev;
        prev = b;
        if (e & (B_FIRE | B_START)) break;
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    esp_restart();
}

// ==================================================================== task
// ⭐ IL CONTO DELLA RAM INTERNA, scritto PRIMA di flashare
// ([[feedback_audio_muto_e_ram_interna]]): l'heap interno vero e' ~305 KB.
//     stack di questo task            16.384
//     stack del task audio             4.096   (prenotato per PRIMO fra i due)
//     memory[] (RAM emulata)           6.144
//     aud_out                            256
//     tiles + cmap + cmaps            16.896   <- i buffer caldi da SD
//                                                 (tiles 8 KB: 512 tile, non 256)
//     fb (224x288x2)                 129.024   <- l'unico con ripiego in PSRAM
//     -------------------------------------------
//                                    172.800 byte su ~305.000
// ⚠️ Come su FROGGER, i 129 KB del framebuffer sono appena sopra i ~120 KB
// oltre i quali su questa scheda il quadro si paga due volte (il caso POPEYE in
// [[feedback_ottimizzare_contando_accessi]]). Il ripiego in PSRAM c'e'; se un
// domani il margine sparisse, la mossa gia' nota e' rendere a BANDE.
static void dkj_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)DKJ_W * DKJ_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();
    // scritta di caricamento unica per tutti gli ARCADE, centrata
    dkj_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                   TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    memory = (uint8_t *)heap_caps_calloc(1, DKJ_MEM_SIZE, MALLOC_CAP_INTERNAL);
    if (!memory) dkj_fatal(TR("RAM INTERNA ESAURITA", "INTERNAL RAM FULL"));

    irq_enable = 0; palette_bank = 0; gfx_bank = 0; flip_screen = 0; sfx_index = 0;
    aq_rptr = aq_wptr = 0; aq_bptr = 0; src_acc = 0; src_idx = 0;
    memset(aq, 0, sizeof(aq));
    for (int i = 0; i < 6; i++) { smp_cnt[i] = 0; smp_ptr[i] = nullptr; }
    active_sprites = 0; spr_clip_dx = 0; spr_px_fuori = 0;

    if (!dkj_load_all(err, sizeof(err))) dkj_fatal(err);

#if DKJ_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    z80_bus_set(&DKJ_BUS);
    ResetZ80(&cpu); cpu.IAutoReset = 1; cpu.TrapBadOps = 0;

    i8048_bus_set(&DKJ_8048_BUS);
    i8048_reset(&cpu_8048);

    bt_input_begin();

    // ⛔⛔⛔ L'AUDIO PRIMA DEL FRAMEBUFFER ([[feedback_audio_muto_e_ram_interna]]).
    // ⚠️ Ma la create resta DOPO il caricamento delle ROM: il task audio legge
    // i campioni, e se partisse prima leggerebbe memoria non ancora riempita.
    dkj_audio_init();
    if (audio_ok) {
        // ⚠️ La create si CONTROLLA ([[feedback_stack_task_prenotato_per_primo]]).
        if (xTaskCreatePinnedToCore(dkj_audio_task, "dkj_audio", 4096,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            audio_ok = false;
    }

    fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    if (!fb || !gamebuf) dkj_fatal(TR("MEMORIA VIDEO ESAURITA", "OUT OF VIDEO MEMORY"));
    memset(fb, 0, fb_sz); memset(gamebuf, 0, gb_sz);

    lcd.clear_fb_black();

    uint32_t fcount = 0;
    int64_t start_held_since = 0;

    for (;;) {
        const int64_t t0 = esp_timer_get_time();

        dkj_run_frame();
        dkj_render();
        dkj_scale();
        dkj_flush();
        if (ppa_direct) dkj_vol_bar_pannello();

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

void dkongjr_start(void)
{
    xTaskCreatePinnedToCore(dkj_task, "dkongjr", 16384, nullptr, 5, nullptr, 1);
}

// ---------------------------------------------------------------- testo
// Copia di `fr_text_direct`: scrive una riga blittandola da un buffer proprio,
// senza passare da `fb` (che in caricamento non esiste ancora).
#include "font8x8.h"
static void dkj_text_direct(int x, int y, const char *s, uint16_t fg, int SC)
{
    if (SC < 1) SC = 1;
    int n = (int)strlen(s);
    if (n > 40) n = 40;
    const int W = n * 8 * SC, H = 8 * SC;
    if (W <= 0 || W > LCD_H_RES) return;
    if (x < 0) x = 0;

    uint16_t *buf = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_INTERNAL);
    if (!buf) buf = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_SPIRAM);
    if (!buf) return;
    memset(buf, 0, (size_t)W * H * 2);

    for (int ci = 0; ci < n; ci++) {
        char c = s[ci];
        if (c < 0x20 || c > 0x7E) c = 0x20;
        const uint8_t *g = FONT8X8[c - 0x20];
        for (int row = 0; row < 8; row++) {
            uint8_t bits = g[row];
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

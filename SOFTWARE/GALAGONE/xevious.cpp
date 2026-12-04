// ============================================================================
// xevious.cpp — Xevious (Namco, 1982) sul CABINATONE (ESP32-P4).
//
// ⭐⭐ TRASCRIZIONE DEL PORTING CHE GIRA.
// Emulazione, timing E VIDEO sono copiati alla lettera da
//   SPINNERINO PLUS WIFI\BACKUP SPINNERINO PLUS\SPINNERINO\machines\xevious\
// dove il gioco e' completo e tarato su hardware vero. Anche i DATI vengono da
// li': `romconv_xevious_h2bin.py` estrae i numeri dagli header di SPINNERINO e
// li scrive come .bin per la SD, quindi tile, sprite, palette e ROM sono
// identici bit per bit a quelli che funzionano.
//
// ⛔ Le differenze rispetto a SPINNERINO sono SOLO quelle che l'hardware di
//    destinazione impone, e sono queste tre, tutte dichiarate:
//    1) niente `render_row`: SPINNERINO ha il pannello orizzontale e deve
//       trasporre il quadro nativo; qui l'area di gioco e' gia' verticale
//       (224x288), quindi il buffer nativo E' il framebuffer. Una rotazione in
//       meno, non una in piu'.
//    2) i colori vengono de-swappati una volta all'avvio (gli header sono
//       RGB565 byte-swapped per il TFT SPI, il DSI li vuole nativi).
//    3) le ROM si leggono dalla SD invece che dalla flash.
//
// L'hardware (MAME namco/xevious.cpp):
//   maincpu  Z80 @ 3,072 MHz   ROM 16 KB   IRQ di vblank (RST38, mascherabile)
//   subcpu   Z80 @ 3,072 MHz   ROM  8 KB   IRQ di vblank
//   soundcpu Z80 @ 3,072 MHz   ROM  4 KB   NMI 2x per frame -> WSG Namco 3 canali
//   Namco 06xx/51xx/50xx/54xx  I/O e protezione (simulate, niente MCU)
//   Terreno: cascata di 3 ROM lette dalla CPU a 0xF000 (xevious_bb_r)
// ============================================================================
#include <Arduino.h>
#include "lingua.h"   // TR(): scritta di caricamento in italiano / inglese
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_cache.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#if __has_include("driver/ppa.h")
  #include "driver/ppa.h"
  #define XEV_HAS_PPA 1
#else
  #define XEV_HAS_PPA 0
#endif

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "font8x8.h"
#include "sd_rom.h"
#include "audio_pce.h"
#include "xevious.h"
#include "xevious_dipswitches.h"      // XEVIOUS_DIPA / XEVIOUS_DIPB (sono #define)
#include "xevious_boom.h"             // i due campioni delle esplosioni (54XX)

#include "cpus/z80/Z80.h"
#include "z80_bus.h"

// ⭐⭐ L'IDE compila tutto a **-Os**. Su questo file passano le callback del bus
//    Z80 e i tre blit: e' il codice piu' caldo del gioco. Gli altri porting
//    pesanti del progetto fanno lo stesso (outrun.cpp:34, neogeo.cpp:41,
//    cps1944.cpp:37).
#pragma GCC optimize("O2")

extern jd9165_lcd lcd;

#define B_LEFT  0x01
#define B_RIGHT 0x02
#define B_UP    0x04
#define B_DOWN  0x08
#define B_FIRE  0x10                  // ZAPPER (spara in aria)
#define B_START 0x20
#define B_COIN  0x40
#define B_EXTRA 0x80                  // BLASTER (bomba a terra) — tasto B

// ---------------------------------------------------------------- schermo
// Buffer nativo di SPINNERINO: 224 colonne x 288 righe (`xev_full`). Qui e'
// direttamente il framebuffer, perche' l'area di gioco del CABINATONE e'
// verticale.
#define XEV_W 224                     // colonne (stride)
#define XEV_H 288                     // righe

// ============================================================================
// ⭐⭐ DUE MODI DI RIEMPIRE IL PANNELLO. Si sceglie con la riga qui sotto, ed e'
// l'UNICA cosa da toccare: emulazione, disegno e audio non sanno niente della
// rotazione. E' lo stesso schema di `RA_PANNELLO_GIRATO` in raiden.cpp.
//
//   XEV_PANNELLO_GIRATO 0 — pannello nella posizione normale (orizzontale).
//       Il quadro e' gia' verticale, il PPA non ruota: **448x576**, scala 2x
//       esatta, con 288 px di bande nere per lato.
//
//   XEV_PANNELLO_GIRATO 1 — il monitor viene girato FISICAMENTE di 90 gradi,
//       come si fa gia' per Raiden. Allora la rotazione la fa il pannello, e il
//       quadro puo' occupare il lato LUNGO: nel framebuffer sta **coricato** a
//       756x588, che visto dal giocatore col monitor girato e' **588x756**.
//       ⚡ 444.528 pixel contro 258.048: **1,72x**, e il lato corto del pannello
//       e' usato al **98%** (588 su 600) invece che al 96% del lato... corto.
//
// ⛔ Qui il verso della rotazione del PPA e' l'OPPOSTO di quello di Raiden, e
//    non e' una svista: il framebuffer di Raiden e' nell'orientamento NATIVO del
//    gioco (orizzontale) e nel modo girato non va ruotato affatto, mentre
//    `fb` di Xevious e' **gia' verticale**, cioe' gia' com'e' visto dal
//    giocatore. Per farlo stare coricato nel pannello va quindi PRE-RUOTATO in
//    senso ORARIO, e il PPA ruota in senso ANTIORARIO (driver/ppa.h: "Rotation
//    (counter-clockwise)") -> orario 90 = **ANTIORARIO 270**.
//    La catena si chiude: PPA orario 90 + pannello antiorario 90 = immagine
//    dritta. Verificato in `_verify_gfx/xevious_harness/mk_xevpannello.py`, che
//    rifa' i due passaggi sui PNG veri dell'harness.
//
// LE MISURE. Il PPA scala a passi di 1/16 e il lato corto del pannello (600 px)
// ospita la LARGHEZZA vista dal giocatore: 224 * s <= 600 -> s <= 42/16 = 2,625,
// da cui 224*2,625 = **588** e 288*2,625 = **756**. E' la piu' grande possibile:
// il passo dopo (43/16) darebbe 602 e sforerebbe.
// ⚠️ Il 3:4 ESATTO del monitor verticale, che su Raiden si poteva avere, qui
//    NON e' ottenibile: 224a/288b = 3/4 vuole a=27k, b=28k, cioe' 378x504 (piu'
//    piccolo di quello che c'e' gia') oppure 756x1008 (sfora). Si tiene percio'
//    la scala UNIFORME: il rapporto resta 0,778 — esattamente quello di adesso,
//    quindi la forma dell'immagine non cambia, cambia solo la dimensione.
//
// ⚠️ VERSO DELLA ROTAZIONE FISICA: il pannello va girato di 90 gradi in senso
//    **ANTIORARIO** (bordo ALTO a SINISTRA), lo stesso verso di Raiden. Se
//    uscisse capovolto: `PPA_SRM_ROTATION_ANGLE_90` al posto del 270, e nel
//    ripiego software si invertono i due indici — sono dentro lo stesso `#if`.
// ⚠️ Girando il monitor si gira TUTTO: menu e altri giochi restano coricati.
// ============================================================================
#define XEV_PANNELLO_GIRATO 1

#if XEV_PANNELLO_GIRATO
  // il pannello ruota: nel framebuffer il quadro sta CORICATO, 756 x 588
  #define XEV_ROT_PPA PPA_SRM_ROTATION_ANGLE_270
  #define XW    756                     // 288 x 2,625  (asse Y del gioco)
  #define XH    588                     // 224 x 2,625  (asse X del gioco)
#else
  // ⭐ SCALA 2x ESATTA sui due assi: nessun ricampionamento, i pixel restano
  //    quadrati e netti. 448/576 = 0,778 contro il 3:4 = 0,75 del monitor
  //    verticale: il 3,7% di differenza non si vede. E' lo schema di Gyruss.
  #define XEV_ROT_PPA PPA_SRM_ROTATION_ANGLE_0   // il fb e' gia' verticale
  #define XW    448                     // 224 x 2
  #define XH    576                     // 288 x 2
#endif
#define XEV_OX ((LCD_H_RES - XW) / 2) // girato 134, non girato 288
#define XEV_OY ((LCD_V_RES - XH) / 2) // girato   6, non girato  12

// ---------------------------------------------------------------- timing
// ⭐⭐ FREE-RUN, come su SPINNERINO (`freeRunEmulation() = true`,
//    `freeRunPeriodUs() = 16000` in machines/xevious/xevious.h:44).
//    L'emulazione gira a cadenza REALE fissa, **slegata dal rendering**: se il
//    quadro costasse piu' di un frame video, agganciarci l'emulazione
//    rallenterebbe gameplay e musica in proporzione (e' il commento che sta in
//    emulation.cpp di SPINNERINO, ed e' il motivo per cui li' Xevious e' fluido).
//    Il pacing e' a TEMPO ASSOLUTO (`next += periodo`): auto-correttivo.
// ⛔⛔ 16000 (62,5 Hz, il «turbo leggero» chiesto per SPINNERINO) contro un
//    pannello a 60 Hz = 2,5 quadri di gioco al secondo che non arrivano mai a
//    schermo: uno strappo ogni 400 ms sul terreno che scorre (2026-09-27).
//    16500 = 60,606 Hz, la frequenza vera della scheda Namco (18,432 MHz / 3 /
//    384 / 264), la stessa di galaxian.cpp e hyprolym.cpp. Per il turbo: 16000.
#define XEV_PERIOD_US 16500
#define XEV_MAX_CATCHUP 4             // frame recuperabili in un giro
#define XEV_RESYNC_US 100000          // oltre questo ritardo si riparte da adesso

// ⚠️ 4 blocchi x 700 passi, NMI del sound CPU ai confini dei blocchi 1 e 3.
//    STRUTTURA E NUMERO SONO TIMING-CRITICI: col loop unico (o con meno passi)
//    i registri del terreno escono sbagliati e lo sfondo diventa "solo
//    foresta". E' il valore del porting che gira: non si tocca.
#define XEV_STEPS 700
#define XEVIOUS_NMI_DELAY 30

// ---------------------------------------------------------------- ROM da SD
// I formati sono quelli degli header di SPINNERINO (vedi romconv_xevious_h2bin.py).
#define ROM1_SZ     0x4000            // Z80 main
#define ROM2_SZ     0x2000            // Z80 sub
#define ROM3_SZ     0x1000            // Z80 sound
#define BG2A_SZ     0x1000            // terreno: xvi_9.2a
#define BG2B_SZ     0x2000            // terreno: xvi_10.2b
#define BG2C_SZ     0x1000            // terreno: xvi_11.2c
#define CHARS_SZ    (512 * 8 * 2)     // FG: 512 char pre-ruotati, 1 word per riga
#define BGTILES_SZ  (512 * 8 * 2)     // BG: idem
#define SPRITES_N   324               // 320 sprite veri + 4 di riempimento
#define SPRITES_VAR 4                 // varianti di flip: 0=nessuno 1=X 2=Y 3=XY
#define SPRITES_SZ  (SPRITES_VAR * SPRITES_N * 16 * 8)   // 16 righe da 48 bit
#define WAVE_SZ     (8 * 32)          // 8 forme d'onda del WSG
#define COLORS_N    (64 * 4 + 128 * 4 + 64 * 8)

static uint8_t  *rom1 = nullptr, *rom2 = nullptr, *rom3 = nullptr;
static uint8_t  *bg2a = nullptr, *bg2b = nullptr, *bg2c = nullptr;
static uint16_t *bgtiles = nullptr;           // [512][8]
static uint16_t *chars = nullptr;             // [512][8]  (FG, xevious_tilemap)
static uint64_t *sprrom = nullptr;            // [(var*324 + code)*16 + r]
static int8_t   *waverom = nullptr;           // [8][32]
static uint16_t *colors_raw = nullptr;        // fg[64][4] + bg[128][4] + spr[64][8]

// colormap de-swappate (vedi nota in testa), allocate a runtime
static uint16_t (*cmap_fg)[4]  = nullptr;     // [64][4]
static uint16_t (*cmap_bg)[4]  = nullptr;     // [128][4]
static uint16_t (*cmap_spr)[8] = nullptr;     // [64][8]

// ---------------------------------------------------------------- memoria
// Mappa (RAMSIZE = 16 KB), identica al porting di partenza:
//   memory[0x0000] = sr1  (CPU 0x8000) work + sprite RAM (posizioni a +0x780)
//   memory[0x0800] = sr2  (CPU 0x9000) work + sprite RAM (flip/dimensioni)
//   memory[0x1000] = sr3  (CPU 0xA000) work + sprite RAM (codice/colore)
//   memory[0x1800] = work condivisa (CPU 0x7800)
//   memory[0x2000] = colorram FG   memory[0x2800] = colorram BG
//   memory[0x3000] = videoram FG   memory[0x3800] = videoram BG
#define RAMSIZE 16384
static uint8_t *memory = nullptr;

// ---------------------------------------------------------------- CPU
static Z80 cpu[3];
static int cur_cpu = 0;
static char irq_enable[3];
static char sub_cpu_reset = 1;
static uint8_t game_started = 0;

static uint8_t  namco_command = 0, namco_mode = 0;
// ---- ESPLOSIONI (Namco 54XX), portate dal porting SPINNERINO PLUS ----------
// Il 54XX e' il microcontrollore che sull'hardware pilota il generatore di
// rumore: non lo emuliamo, ma i suoi COMANDI arrivano gia' qui (device 3 del
// 06XX). Bastava ascoltarli. I campioni vengono da Super Xevious (NES).
// ⚠️ volatile: li ARMA il task di emulazione (core 1) e li consuma il task
// audio (core 0). E' lo stesso schema di Galaga sullo SPINNERINO.
static volatile uint16_t     snd_boom_cnt = 0;   // campioni x2 che restano
static const int8_t * volatile snd_boom_ptr = nullptr;
static uint8_t  s54_b[2] = { 0, 0 };             // primi due byte del blocco
static uint8_t  s54_n = 0;                       // quanti byte gia' visti
static uint8_t  namco_nmi_counter = 0, namco_credit = 0;
static uint8_t  namco_customio[16];
static bool     coinReported = false, startReported = false;

static uint16_t scrollBgX = 0, scrollBgY = 0, scrollFgX = 0, scrollFgY = 0;
// ⭐⭐⭐ SCROLL LATCHATO — E' QUESTO CHE TIENE LE BASI INCOLLATE ALLE RADURE.
//    Dentro un frame l'ordine delle scritture e' (MISURATO con mk_xevwhen.py,
//    28 fettine per frame):
//      fettina 0  la CPU **main** aggiorna le posizioni degli sprite, usando lo
//                 scroll del frame PRECEDENTE (e' appena entrata nel vblank);
//      fettina 5  la CPU **sub** scrive il nuovo valore di scroll del terreno.
//    Disegnando a fine frame si mettevano insieme il terreno NUOVO e gli sprite
//    calcolati sul terreno VECCHIO: un frame di sfasamento, cioe' 1-2 px che
//    cambiano a ogni quadro — le basi «ballano» sulle radure mentre si scorre,
//    e nessun offset fisso puo' rimediare perche' l'errore non e' costante.
//    Il renderer usa quindi lo scroll com'era all'INIZIO del frame, lo stesso
//    con cui il gioco ha piazzato gli sprite.
//    PROVA (mk_xevbunker.py, oggetto fermo a terra): X_sprite + scroll passa da
//    125/126/127 ballerino a **127 fisso**.
static uint8_t  flipScreen = 0;
static uint8_t  bs_reg[2];
static uint8_t  watchdog_counter = 0;
static uint16_t watchdog_feed_count = 0;

// pulsanti: campionati UNA VOLTA per frame (le callback del bus li leggono
// molte volte per frame; interrogare il bridge li' dentro sarebbe lavoro
// inutile ripetuto — e la lettura deve essere coerente dentro il frame).
static volatile uint8_t xev_keys = 0;

// registri del WSG: li scrive la CPU sonora, li legge il task audio sul core 0
static volatile uint8_t soundregs[32];

// ---------------------------------------------------------------- video
static uint16_t *fb = nullptr;                // 224x288, e' `xev_full`
static bool      fb_interna = false;          // vero se e' finito in RAM interna
static uint16_t *gamebuf = nullptr;           // 448x576 scalato
static size_t    fb_sz = 0, gb_sz = 0;
// base della striscia in lavorazione: le blit_* ci scrivono dentro (e' il `rt`
// di machineBase, tenuto qui come statica per non cambiare la loro forma)
static uint16_t *rt = nullptr;

// sprite preprocessati, come in SPINNERINO (max 124)
struct xev_sprite_t {
    uint16_t code;
    uint8_t  color;
    uint8_t  flags;                   // variante di flip 0..3
    int16_t  x, y;
};
static xev_sprite_t sprite[124];
static uint8_t active_sprites = 0;

#if XEV_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
static bool ppa_ok = false;
static bool scaled_by_ppa = false;
#endif

// ============================================================ bus Z80
// Le tre CPU girano tutte nel task di emulazione (il WSG non ha una CPU propria
// da far girare nel task audio, a differenza di Gyruss/Black Tiger): basta
// quindi l'idiom `cur_cpu` di z80_bus.h, senza discriminare dal core.
static uint8_t xev_namco_read(uint16_t Addr);
static void    xev_namco_write(uint16_t Addr, uint8_t Value);

// ⭐ PRESTAZIONI: la ROM della CPU in esecuzione, aggiornata quando si cambia
//    CPU. Il bus e' la parte piu' calda del gioco: ogni fetch faceva due
//    confronti su `cur_cpu` per scegliere fra tre puntatori, ~80.000 volte per
//    frame. Ora ne fa zero. E' l'unica liberta' presa sul bus: il
//    comportamento e' identico a quello di SPINNERINO, riga per riga.
static const uint8_t *cur_rom = nullptr;
static uint16_t       cur_rom_mask = ROM1_SZ - 1;

static inline void xev_set_cpu(int n)
{
    cur_cpu = n;
    if (n == 0)      { cur_rom = rom1; cur_rom_mask = ROM1_SZ - 1; }
    else if (n == 1) { cur_rom = rom2; cur_rom_mask = ROM2_SZ - 1; }
    else             { cur_rom = rom3; cur_rom_mask = ROM3_SZ - 1; }
}

static uint8_t xev_rd(uint16_t Addr)
{
    if (Addr < 0x4000) return cur_rom[Addr & cur_rom_mask];

    // ⭐ La RAM di lavoro e video e' il secondo caso piu' frequente: viene
    //    PRIMA delle porte di I/O, che sono rare.
    if (Addr >= 0x8000 && Addr < 0xD000) {
        switch (Addr & 0xF800) {
            case 0x8000: return memory[Addr & 0x7FF];
            case 0x9000: return memory[0x0800 + (Addr & 0x7FF)];
            case 0xA000: return memory[0x1000 + (Addr & 0x7FF)];
            case 0xB000: return memory[0x2000 + (Addr & 0x7FF)];
            case 0xB800: return memory[0x2800 + (Addr & 0x7FF)];
            case 0xC000: return memory[0x3000 + (Addr & 0x7FF)];
            case 0xC800: return memory[0x3800 + (Addr & 0x7FF)];
        }
        return 0xFF;
    }

    if (Addr >= 0x6800 && Addr < 0x7000) {
        // bosco_dsw_r: due DIP servite un bit per indirizzo.
        // ⭐ Il BLASTER (bomba) si legge dal bit 0 di DSW-B: il gestore nel ROM
        //    fa `rrca` + `ret C` su 0x8016. Senza questo la bomba non parte mai.
        if ((Addr & 0xFFF8) == 0x6800) {
            const int bit = Addr & 7;
            uint8_t dipa = XEVIOUS_DIPA;
            uint8_t dipb = XEVIOUS_DIPB;
            if (xev_keys & B_EXTRA) dipb &= (uint8_t)~0x01;
            return (uint8_t)(((dipb >> bit) & 1) | (((dipa >> bit) & 1) << 1));
        }
        if ((Addr & 0xFFE0) == 0x6800) return soundregs[Addr - 0x6800];
        return 0xFF;
    }

    if ((Addr & 0xFE00) == 0x7000) return xev_namco_read(Addr & 0x1FF);

    if ((Addr & 0xF800) == 0x7800) return memory[0x1800 + (Addr & 0x7FF)];

    if (Addr >= 0xF000) {
        // Terreno (MAME xevious_bb_r): cascata di tre ROM indirizzata dai due
        // byte scritti a 0xF000 (bs_w). Copia fedele, comprese le due
        // inversioni condizionali di bit.
        const int adr_2b = ((bs_reg[1] & 0x7e) << 6) | ((bs_reg[0] & 0xfe) >> 1);
        int dat1;
        if (adr_2b & 1)
            dat1 = ((bg2a[(adr_2b >> 1) & (BG2A_SZ - 1)] & 0xf0) << 4) | bg2b[adr_2b & (BG2B_SZ - 1)];
        else
            dat1 = ((bg2a[(adr_2b >> 1) & (BG2A_SZ - 1)] & 0x0f) << 8) | bg2b[adr_2b & (BG2B_SZ - 1)];

        int adr_2c = ((dat1 & 0x1ff) << 2) | ((bs_reg[1] & 1) << 1) | (bs_reg[0] & 1);
        if (dat1 & 0x400) adr_2c ^= 1;
        if (dat1 & 0x200) adr_2c ^= 2;

        int dat2;
        if (Addr & 1) {
            dat2 = bg2c[(adr_2c | 0x800) & (BG2C_SZ - 1)];
        } else {
            dat2 = bg2c[adr_2c & (BG2C_SZ - 1)];
            dat2 = (dat2 & 0x3f) | ((dat2 & 0x80) >> 1) | ((dat2 & 0x40) << 1);
            if (dat1 & 0x400) dat2 ^= 0x40;
            if (dat1 & 0x200) dat2 ^= 0x80;
        }
        return (uint8_t)dat2;
    }

    return 0xFF;
}

static uint8_t xev_op(uint16_t Addr)
{
    // ⚠️ E' la funzione piu' chiamata di tutto il gioco (un fetch per ogni
    //    istruzione di tre Z80). La patch di boot a 0x01DD (`JR Z` -> `JR`
    //    incondizionato) e' quella di SPINNERINO, solo sul FETCH e solo per la
    //    CPU principale: la ROM in memoria resta intatta.
    if (Addr < 0x4000) {
        const uint8_t v = cur_rom[Addr & cur_rom_mask];
        return (Addr == 0x01DD && cur_cpu == 0) ? 0x18 : v;
    }
    return xev_rd(Addr);
}

static void xev_wr(uint16_t Addr, uint8_t Value)
{
    // ⭐ Come in lettura: la RAM e' il caso di gran lunga piu' frequente e sta
    //    per prima; le porte di I/O, che sono rare, vengono dopo.
    if (Addr >= 0x8000 && Addr < 0xD000) {
        switch (Addr & 0xF800) {
            case 0x8000: memory[Addr & 0x7FF] = Value; return;
            case 0x9000: memory[0x0800 + (Addr & 0x7FF)] = Value; return;
            case 0xA000: memory[0x1000 + (Addr & 0x7FF)] = Value; return;
            case 0xB000: memory[0x2000 + (Addr & 0x7FF)] = Value; return;
            case 0xB800: memory[0x2800 + (Addr & 0x7FF)] = Value; return;
            case 0xC000: memory[0x3000 + (Addr & 0x7FF)] = Value; return;
            case 0xC800: memory[0x3800 + (Addr & 0x7FF)] = Value; return;
        }
        return;
    }

    if ((Addr & 0xFFE0) == 0x6800) { soundregs[Addr - 0x6800] = Value & 0x0F; return; }

    // LS259: Q0/Q1/Q2 mascherano gli interrupt delle tre CPU, Q3 tiene a reset
    // le due CPU secondarie (scritto 1 = in marcia).
    if ((Addr & 0xFFF8) == 0x6820) {
        switch (Addr & 7) {
            case 0: irq_enable[0] = Value & 1; break;
            case 1: irq_enable[1] = Value & 1; break;
            case 2: irq_enable[2] = Value & 1; break;
            case 3:
                sub_cpu_reset = !(Value & 1);
                if (sub_cpu_reset) {
                    namco_command = 0; namco_mode = 0; namco_nmi_counter = 0;
                    xev_set_cpu(1); ResetZ80(&cpu[1]);
                    xev_set_cpu(2); ResetZ80(&cpu[2]);
                }
                break;
        }
        return;
    }

    if (Addr == 0x6830) {                       // watchdog
        watchdog_counter = 0;
        watchdog_feed_count++;
        // Rete di sicurezza: il set usato non scrive mai i latch 0x6820-0x6823.
        // Dopo ~2 s di marcia regolare si abilitano gli IRQ e si liberano le
        // CPU secondarie (la 2 e' quella del suono).
        if (!game_started && watchdog_feed_count > 120) {
            game_started = 1;
            if (!irq_enable[0]) irq_enable[0] = 1;
            if (!irq_enable[1]) irq_enable[1] = 1;
            sub_cpu_reset = 0;
        }
        return;
    }

    if ((Addr & 0xFE00) == 0x7000) { xev_namco_write(Addr & 0x1FF, Value); return; }

    if ((Addr & 0xF800) == 0x7800) { memory[0x1800 + (Addr & 0x7FF)] = Value; return; }

    // Registri di scorrimento (xevious_vh_latch_w): il dato e' il byte basso,
    // il bit 0 dell'offset e' il nono bit; l'offset >> 4 sceglie il registro.
    if (Addr >= 0xD000 && Addr < 0xD080) {
        const int offset = Addr & 0x7F;
        const uint16_t scroll = (uint16_t)(Value + ((offset & 1) << 8));
        switch ((offset >> 4) & 7) {
            case 0: scrollBgX = scroll; break;
            case 1: scrollFgX = scroll; break;
            case 2: scrollBgY = scroll; break;
            case 3: scrollFgY = scroll; break;
            case 7: flipScreen = scroll & 1; break;
        }
        return;
    }

    if (Addr >= 0xF000) { bs_reg[Addr & 1] = Value; return; }
}

static uint8_t xev_in(uint16_t port)  { (void)port; return 0xFF; }
static void    xev_out(uint16_t port, uint8_t v) { (void)port; (void)v; }

static const Z80Bus XEV_Z80_BUS = { xev_rd, xev_wr, xev_in, xev_out, xev_op };

// ============================================================ Namco 06xx/51xx
// Protocollo copiato dal porting di partenza (a sua volta dal VHDL DarFPGA del
// 51XX): niente MCU emulate, si risponde direttamente ai comandi.
static void xev_namco_write(uint16_t Addr, uint8_t Value)
{
    if (Addr & 0x100) {
        namco_command = Value;
        s54_n = 0;                      // nuovo chip select = nuovo blocco
        namco_nmi_counter = (Value != 0x10) ? XEVIOUS_NMI_DELAY : 0;
    } else {
        namco_customio[Addr & 0x0F] = Value;
        // ⭐ ESPLOSIONI: scrittura verso il **54XX** = device 3 del 06XX, cioe'
        // bit 3 del chip select alto e bit 4 (direzione) basso. Il gioco manda
        // un blocco di 7 byte; i primi due dicono quale suono e' — firme
        // MISURATE sullo SPINNERINO, non dedotte (si e' costruito un copione in
        // cui quell'evento era l'unico possibile):
        //   30 40 -> la NAVETTA esplode      40 40 -> un BERSAGLIO esplode
        //   30 10 -> credito inserito (non e' un'esplosione: si lascia stare)
        if ((namco_command & 0x18) == 0x08) {
            if (s54_n < 2) s54_b[s54_n] = Value;
            if (++s54_n == 2) {
                if (s54_b[0] == 0x30 && s54_b[1] == 0x40) {
                    snd_boom_ptr = XEV_BOOM_NAVETTA;
                    snd_boom_cnt = 2 * XEV_BOOM_NAVETTA_LEN;   // x2: avanza ogni 2
                } else if (s54_b[0] == 0x40 && s54_b[1] == 0x40) {
                    snd_boom_ptr = XEV_BOOM_BERSAGLIO;
                    snd_boom_cnt = 2 * XEV_BOOM_BERSAGLIO_LEN;
                }
            }
        }
        if (namco_command & 0x01) {
            if ((Value & 0x07) == 0x02) namco_mode = 0;   // modo credito
            if ((Value & 0x07) == 0x01) namco_mode = 1;   // modo interruttori
        }
    }
}

static uint8_t xev_namco_read(uint16_t Addr)
{
    if (Addr & 0x100) return namco_command;

    const uint8_t keymask = xev_keys;
    static uint8_t prevKeymask = 0;
    uint8_t keymask_p = (uint8_t)((keymask ^ prevKeymask) & keymask);
    prevKeymask = keymask;

    // COIN e START restano premuti per piu' frame: si consumano una volta sola
    if (!(keymask & B_COIN))  coinReported = false;
    if (!(keymask & B_START)) startReported = false;
    keymask_p &= (uint8_t)~(B_COIN | B_START);
    if ((keymask & B_COIN)  && !coinReported)  keymask_p |= B_COIN;
    if ((keymask & B_START) && !startReported) keymask_p |= B_START;

    if (keymask_p & B_COIN)  { if (namco_credit < 99) namco_credit++; coinReported = true; }
    if (keymask_p & B_START) { if (namco_credit > 0)  namco_credit--; startReported = true; }

    if (!game_started && namco_command == 0xb1) {
        if ((Addr & 15) <= 2) return 0x00;
        return 0xff;
    }

    if ((namco_command & 0x11) == 0x11) {       // lettura dal 51xx
        if (namco_mode) {
            // modo interruttori (boot/attract)
            if ((Addr & 15) == 0) {
                const uint8_t L = (keymask & B_LEFT)  ? 1 : 0;
                const uint8_t R = (keymask & B_RIGHT) ? 1 : 0;
                return (uint8_t)~((L << 7) | (R << 5) | (L << 3) | (R << 1));
            }
            if ((Addr & 15) == 1) {
                const uint8_t coin_b  = (keymask_p & B_COIN)  ? 1 : 0;
                const uint8_t start_b = (keymask_p & B_START) ? 1 : 0;
                const uint8_t fire_b  = (keymask & B_FIRE)    ? 1 : 0;
                return (uint8_t)~((coin_b << 4) | (start_b << 2) | (fire_b << 1) | fire_b);
            }
            return 0x00;
        }
        // modo credito
        if ((Addr & 15) == 0) return (uint8_t)(16 * (namco_credit / 10) + namco_credit % 10);
        if ((Addr & 15) == 1) {
            static const uint8_t joy_map[16] = {
                0x08,0x02,0x04,0x03,0x00,0x01,0x0A,0x0B,
                0x06,0x09,0x05,0x0E,0x07,0x0C,0x0D,0x0F };
            uint8_t raw_dir = 0;
            if (keymask & B_UP)    raw_dir |= 0x04;
            if (keymask & B_RIGHT) raw_dir |= 0x01;
            if (keymask & B_DOWN)  raw_dir |= 0x02;
            if (keymask & B_LEFT)  raw_dir |= 0x08;
            const uint8_t fire_bit = (keymask & B_FIRE) ? 0x00 : 0x20;
            return (uint8_t)(fire_bit | 0x10 | joy_map[raw_dir & 0x0F]);
        }
        return 0x38;
    }

    if (namco_command == 0xd2) {                // DIP via 06xx
        if ((Addr & 15) == 0) return XEVIOUS_DIPA;
        if ((Addr & 15) == 1) {
            uint8_t dipb = XEVIOUS_DIPB;
            if (keymask & B_EXTRA) dipb &= (uint8_t)~0x01;   // BLASTER
            return dipb;
        }
        return 0xFF;
    }

    if (namco_command == 0x74) {                // 50xx (punteggio/protezione)
        if ((Addr & 15) == 0) return namco_customio[0];
        if ((Addr & 15) == 3) {
            if (namco_customio[0] == 0x80 || namco_customio[0] == 0x10) return 0x05;
            return 0x95;
        }
        return 0x00;
    }

    if (namco_command == 0x08 || namco_command == 0xc1) return 0xff;
    return 0xFF;
}

// ============================================================ video
// ⭐⭐ I TRE BLIT SONO QUELLI DI SPINNERINO, RIGA PER RIGA.
// Non sono "il renderer di MAME": sono il renderer che gira sull'hardware, con
// i suoi dati pre-ruotati e i suoi offset di scroll. Le due cose stanno insieme
// — tile pre-ruotati + questi offset — e separarle e' esattamente cio' che
// aveva rotto la geometria le volte scorse.
//
// Il quadro nativo e' 224 colonne x 288 righe e si costruisce per strisce di 8
// righe: `rt` e' la base della striscia, BG opaco -> sprite -> FG trasparente.
// ⛔ NON toccare gli offset (+28/+16 per il BG, +32/+23 per il FG) e non
//    "correggerli" col driver MAME: i dati che li accompagnano sono ruotati nel
//    converter, e i numeri di MAME valgono per dati NON ruotati.

// ---------------------------------------------------------------- BG (terreno)
static void xev_blit_bg_row(short row)
{
    // ⛔⭐⭐ IL DIFETTO STORICO DELLE BASI FUORI DALLE RADURE ERA QUI (e nello
    //    sprite, sotto). SPINNERINO usa +28, ma il driver dice `set_scrolldx(-20)`
    //    e in MAME lo scrolld si SOTTRAE: il valore vero e' **+20**. Con 28 il
    //    terreno stava 8 px fuori posto rispetto al livello del testo (che ha
    //    sempre avuto il 32 giusto) e 3 px rispetto agli sprite.
    //    MISURATO, non dedotto: `mk_xevram.py` rendendo il SOLO terreno sulla
    //    RAM video di MAME dava «spostato di -8», il solo testo «0»;
    //    `mk_xevbase.py` (un tile e uno sprite nella stessa cella del mondo)
    //    dava +3 px costanti a tutti i valori di scroll.
    const int hw_scroll_x = (scrollBgX & 0x1FF) + 20;
    const int hw_scroll_y = (scrollBgY & 0xFF) + 16;

    for (int r = 0; r < 8; r++) {
        const int native_x = row * 8 + r;
        const int tm_px = (native_x + hw_scroll_x) & 0x1FF;
        const int tile_col = tm_px >> 3;
        const int rotated_row = tm_px & 7;

        uint16_t *ptr = rt + r * XEV_W;

        for (int col = 0; col < 28; col++) {
            const int tm_py = ((27 - col) * 8 + hw_scroll_y) & 0xFF;
            const int tile_row = tm_py >> 3;
            const int sub_y = tm_py & 7;

            const uint16_t bgAddr = (uint16_t)(tile_row * 64 + tile_col);
            const uint8_t tileCode = memory[0x3800 + bgAddr];
            const uint8_t tileAttr = memory[0x2800 + bgAddr];
            const uint16_t tileIdx = (uint16_t)(tileCode | ((tileAttr & 0x01) << 8));

            const uint8_t colorGroup = (uint8_t)(((tileAttr & 0x3c) >> 2)
                                               | ((tileCode & 0x80) >> 3)
                                               | ((tileAttr & 0x03) << 5));

            const uint16_t *tile = bgtiles + (size_t)(tileIdx & 0x1FF) * 8;
            const uint16_t *colors = cmap_bg[colorGroup & 0x7F];

            const int disp_flipx = (tileAttr >> 7) & 1;
            const int disp_flipy = (tileAttr >> 6) & 1;
            const int actual_row = disp_flipy ? (7 - rotated_row) : rotated_row;

            if (sub_y == 0) {
                const uint16_t pix = tile[actual_row];
                if (disp_flipx) {
                    ptr[0] = colors[ pix        & 3];
                    ptr[1] = colors[(pix >>  2) & 3];
                    ptr[2] = colors[(pix >>  4) & 3];
                    ptr[3] = colors[(pix >>  6) & 3];
                    ptr[4] = colors[(pix >>  8) & 3];
                    ptr[5] = colors[(pix >> 10) & 3];
                    ptr[6] = colors[(pix >> 12) & 3];
                    ptr[7] = colors[(pix >> 14) & 3];
                } else {
                    ptr[0] = colors[(pix >> 14) & 3];
                    ptr[1] = colors[(pix >> 12) & 3];
                    ptr[2] = colors[(pix >> 10) & 3];
                    ptr[3] = colors[(pix >>  8) & 3];
                    ptr[4] = colors[(pix >>  6) & 3];
                    ptr[5] = colors[(pix >>  4) & 3];
                    ptr[6] = colors[(pix >>  2) & 3];
                    ptr[7] = colors[ pix        & 3];
                }
                ptr += 8;
            } else {
                // la cella e' a cavallo di due tile: la seconda meta' viene da
                // quella successiva in verticale
                const int nextTileRow = (tile_row + 1) & 31;
                const uint16_t nextAddr = (uint16_t)(nextTileRow * 64 + tile_col);
                const uint8_t nextCode = memory[0x3800 + nextAddr];
                const uint8_t nextAttr = memory[0x2800 + nextAddr];
                const uint16_t nextIdx = (uint16_t)(nextCode | ((nextAttr & 0x01) << 8));
                const uint8_t nextClrGrp = (uint8_t)(((nextAttr & 0x3c) >> 2)
                                                   | ((nextCode & 0x80) >> 3)
                                                   | ((nextAttr & 0x03) << 5));
                const uint16_t *nextTile = bgtiles + (size_t)(nextIdx & 0x1FF) * 8;
                const uint16_t *nextColors = cmap_bg[nextClrGrp & 0x7F];
                const int nextDispFlipX = (nextAttr >> 7) & 1;
                const int nextDispFlipY = (nextAttr >> 6) & 1;
                const int nextActualRow = nextDispFlipY ? (7 - rotated_row) : rotated_row;

                for (int c = 0; c < 8; c++) {
                    const int s = sub_y + c;
                    if (s >= 8) {
                        const int sn = s - 8;
                        const int bp = nextDispFlipX ? sn : (7 - sn);
                        *ptr++ = nextColors[(nextTile[nextActualRow] >> (bp * 2)) & 3];
                    } else {
                        const int bp = disp_flipx ? s : (7 - s);
                        *ptr++ = colors[(tile[actual_row] >> (bp * 2)) & 3];
                    }
                }
            }
        }
    }
}

// ---------------------------------------------------------------- FG (testi)
static void xev_blit_tile(short row, int col)
{
    const int fg_scroll_x = (scrollFgX & 0x1FF) + 32;
    const int fg_scroll_y = (scrollFgY & 0xFF) + 23;

    const int tm_py = ((27 - col) * 8 + fg_scroll_y) & 0xFF;
    const int tile_row = tm_py >> 3;

    uint16_t *ptr = rt + 8 * col;

    for (int r = 0; r < 8; r++, ptr += XEV_W) {
        const int native_x = row * 8 + r;
        const int tm_px = (native_x + fg_scroll_x) & 0x1FF;
        const int tile_col = tm_px >> 3;
        const int rotated_row = tm_px & 7;

        const uint16_t addr = (uint16_t)(tile_row * 64 + tile_col);
        const uint8_t code = memory[0x3000 + addr];
        const uint8_t colorAttr = memory[0x2000 + addr];

        const uint8_t colorGroup = (uint8_t)(((colorAttr & 0x03) << 4)
                                           | ((colorAttr & 0x3c) >> 2));

        const uint8_t disp_flipx = (colorAttr >> 7) & 1;
        const uint8_t disp_flipy = (colorAttr >> 6) & 1;

        const uint16_t *tile = chars + (size_t)code * 8;
        const uint16_t *colors = cmap_fg[colorGroup & 0x3F];

        const int actual_row = disp_flipy ? (7 - rotated_row) : rotated_row;
        const uint16_t pix = tile[actual_row];
        if (pix == 0) continue;                 // riga vuota: niente da scrivere

        uint8_t p;
        if (disp_flipx) {
            p =  pix        & 3; if (p) ptr[0] = colors[p];
            p = (pix >>  2) & 3; if (p) ptr[1] = colors[p];
            p = (pix >>  4) & 3; if (p) ptr[2] = colors[p];
            p = (pix >>  6) & 3; if (p) ptr[3] = colors[p];
            p = (pix >>  8) & 3; if (p) ptr[4] = colors[p];
            p = (pix >> 10) & 3; if (p) ptr[5] = colors[p];
            p = (pix >> 12) & 3; if (p) ptr[6] = colors[p];
            p = (pix >> 14) & 3; if (p) ptr[7] = colors[p];
        } else {
            p = (pix >> 14) & 3; if (p) ptr[0] = colors[p];
            p = (pix >> 12) & 3; if (p) ptr[1] = colors[p];
            p = (pix >> 10) & 3; if (p) ptr[2] = colors[p];
            p = (pix >>  8) & 3; if (p) ptr[3] = colors[p];
            p = (pix >>  6) & 3; if (p) ptr[4] = colors[p];
            p = (pix >>  4) & 3; if (p) ptr[5] = colors[p];
            p = (pix >>  2) & 3; if (p) ptr[6] = colors[p];
            p =  pix        & 3; if (p) ptr[7] = colors[p];
        }
    }
}

// ---------------------------------------------------------------- sprite
// Le 4 varianti di flip sono gia' nei dati (indice `flags`), come in
// SPINNERINO: il blit non specchia niente, legge e basta.
static void xev_blit_sprite(short row, uint8_t s)
{
    const uint64_t *spr = sprrom
                        + ((size_t)(sprite[s].flags & 3) * SPRITES_N + sprite[s].code) * 16;
    const uint16_t *colors = cmap_spr[sprite[s].color & 63];

    const int sx = sprite[s].x;
    int px_start = 0;
    int px_end = 16;
    if (sx < 0)             px_start = -sx;
    if (sx + 16 > XEV_W)    px_end = XEV_W - sx;
    if (px_start >= px_end) return;
    const int draw_width = px_end - px_start;

    const short y_offset = (short)(sprite[s].y - 8 * row);

    int lines2draw = 8;
    if (y_offset < -8) lines2draw = 16 + y_offset;

    int startline = 0;
    if (y_offset > 0) {
        startline = y_offset;
        lines2draw = 8 - y_offset;
    }

    if (y_offset < 0) spr -= y_offset;

    uint16_t *ptr = rt + (sx < 0 ? 0 : sx) + XEV_W * startline;

    for (int r = 0; r < lines2draw; r++, ptr += (XEV_W - draw_width)) {
        uint64_t pix = *spr++;
        pix >>= (px_start * 3);
        for (int c = px_start; c < px_end; c++) {
            const uint16_t col = colors[pix & 7];
            if (col) *ptr = col;                // 0 = trasparente
            ptr++;
            pix >>= 3;
        }
    }
}

// Barra verde del volume (COIN tenuto da solo = modalita' volume).
// ⚠️ Va disegnata DENTRO `fb`, come ULTIMA cosa del frame: cosi' passa per la
//    scala e il blit insieme all'immagine di gioco e non puo' lampeggiare.
// ⚠️ Col pannello GIRATO questa versione non si usa: la banda nera sopra il
//    gioco e' di 134 px invece di 12, quindi 4 px di margine dentro l'immagine
//    diventano ~144 px dal bordo dello SCHERMO e la barra sembra "in mezzo".
//    E' lo stesso referto che l'utente ha dato su Raiden: li' la barra e'
//    finita nella banda, e qui si fa uguale (vedi xev_vol_bar_pannello).
#if !XEV_PANNELLO_GIRATO
static void xev_draw_vol_bar(void)
{
    if (!bt_vol_mode()) return;
    const int BW = 180, BH = 9, BX = (XEV_W - BW) / 2, BY = 4;
    const int vfill = BW * bt_vol_pct() / 100;
    for (int y = 0; y < BH; y++) {
        uint16_t *row = fb + (size_t)(BY + y) * XEV_W + BX;
        for (int x = 0; x < BW; x++) {
            const bool bordo = (y < 1 || y >= BH - 1 || x < 1 || x >= BW - 1);
            row[x] = bordo ? 0xFFFF : (x < vfill ? 0x07E0 : 0x2104);
        }
    }
}
#endif

#if XEV_PANNELLO_GIRATO
// ⛔⛔ COL PANNELLO GIRATO LA BARRA VA NELLA BANDA NERA, NON DENTRO IL GIOCO.
// Il conto e' lo stesso di Raiden:
//   pannello normale: immagine 448x576 su 1024x600 -> 12 px di banda sopra
//   pannello girato:  immagine 588x756 su 600x1024 -> **134 px** di banda sopra
// quindi gli stessi 4 px di margine dentro il gioco diventano ~144 px dal bordo
// dello schermo. La distanza da pareggiare e' quella dal bordo dello SCHERMO.
//
// GEOMETRIA. Col monitor girato di 90 gradi in senso antiorario il giocatore
// vede il framebuffer ruotato: la sua riga in ALTO e' la COLONNA a fx massimo, e
// il suo asse orizzontale corre lungo fy. Da cui una striscia VERTICALE a destra
// nel framebuffer:
//   fx = 1023 - MARG - SPES + 1 … 1023 - MARG   (distanza dal bordo alto visto)
//   fy = centrata sui 600 px del lato corto     (lunghezza vista)
// Misure identiche a quelle di raiden.cpp (l'altro gioco che si gioca col
// pannello girato: devono essere la stessa barra): margine 16, spessore 24,
// lunghezza 525.
//
// ⚠️ Si ridisegna SOLO quando cambia qualcosa: la banda non la tocca nessun
//    altro (il blit riguarda il solo rettangolo del gioco), quindi fra un
//    aggiornamento e l'altro resta com'e'. Senza questo controllo sarebbero 25 KB
//    di scritture e una msync per quadro per una barra ferma.
//
// ⛔⛔ SI SCRIVE DENTRO IL FRAMEBUFFER DEL PANNELLO, come fa `ra_vol_bar_pannello()`
//    di raiden.cpp — che e' la versione che l'utente vede sul cabinato. La prima
//    stesura di questa funzione passava invece da `lcd_draw_bitmap` su un buffer
//    di appoggio: stesse misure, stesso disegno, ma **un altro meccanismo**, e
//    il referto dell'utente e' stato «non l'hai messa uguale a RAIDEN». Quando
//    esiste una versione che gira, si porta QUELLA, meccanismo compreso
//    ([[feedback_porta_non_riprogettare]]).
// ⚠️ Si puo' fare perche' il pannello DSI ha UN SOLO framebuffer
//    (esp_lcd_jd9165.h: num_fbs = 1). ⛔ Questo NON contraddice la nota in
//    xev_scale: li' il problema era far comparire il GIOCO scritto dal PPA
//    quadro per quadro, qui si tratta di una scrittura una tantum in una zona
//    che nessun altro tocca.
static void xev_vol_bar_pannello(void)
{
    static int ultimo = -2;                    // -1 = spenta, >= 0 = riempimento
    const bool acceso = bt_vol_mode();
    const int  fill   = acceso ? bt_vol_pct() : -1;
    if (fill == ultimo) return;                // niente e' cambiato: non si tocca
    ultimo = fill;

    const int MARG = 16, SPES = 24, LUNG = 525;
    const int fy0 = (LCD_V_RES - LUNG) / 2;                // 37
    const int fx0 = LCD_H_RES - MARG - SPES;               // 984
    const int riemp = (fill > 0) ? LUNG * fill / 100 : 0;

    uint16_t *p = (uint16_t *)lcd.get_frame_buffer();
    if (p) {
        for (int i = 0; i < LUNG; i++) {
            uint16_t *riga = p + (size_t)(fy0 + i) * LCD_H_RES;
            for (int t = 0; t < SPES; t++) {
                uint16_t c = 0x0000;           // spenta: si cancella con nero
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
        return;
    }
    // ripiego se il framebuffer del pannello non e' accessibile
    uint16_t *buf = (uint16_t *)heap_caps_malloc((size_t)SPES * LUNG * 2,
                                                 MALLOC_CAP_INTERNAL);
    if (!buf) buf = (uint16_t *)heap_caps_malloc((size_t)SPES * LUNG * 2,
                                                 MALLOC_CAP_SPIRAM);
    if (!buf) return;
    for (int i = 0; i < LUNG; i++)
        for (int t = 0; t < SPES; t++) {
            uint16_t c = 0x0000;
            if (acceso) {
                const bool bordo = (t < 2 || t >= SPES - 2 || i < 2 || i >= LUNG - 2);
                c = bordo ? 0xFFFF : (i < riemp ? 0x07E0 : 0x2104);
            }
            buf[(size_t)i * SPES + t] = c;
        }
    lcd.lcd_draw_bitmap(fx0, fy0, fx0 + SPES, fy0 + LUNG, buf);
    heap_caps_free(buf);
}
#endif

// ---------------------------------------------------------------- frame intero
// `prepare_frame` di SPINNERINO: prima si preparano gli sprite (posizioni,
// varianti di flip, sotto-tile per quelli doppi), poi si costruisce il quadro
// per strisce di 8 righe.
static void xev_render(void)
{
    active_sprites = 0;
    const uint8_t *sr1 = memory + 0x0780;
    const uint8_t *sr2 = memory + 0x0F80;
    const uint8_t *sr3 = memory + 0x1780;

    for (int idx = 0; idx < 64 && active_sprites < 124; idx++) {
        const int offs = 2 * idx;
        if ((sr3[offs + 1] & 0x40) != 0) continue;

        const uint8_t sr2v = sr2[offs];
        int code = (sr2v & 0x80) ? ((sr3[offs] & 0x3F) + 0x100) : sr3[offs];

        const uint8_t color = sr3[offs + 1] & 0x3F;
        const int flipx = (sr2v >> 2) & 1;
        const int flipy = (sr2v >> 3) & 1;
        const int dw = sr2v & 1;
        const int dh = (sr2v >> 1) & 1;
        const uint8_t flip_variant = (uint8_t)(flipx | (flipy << 1));

        // ⛔⭐⭐ L'ALTRA META' DEL DIFETTO DELLE BASI. Il driver MAME dice
        //    `sx = spriteram_2[offs+1] - 40`: SPINNERINO sottraeva **45**, cioe'
        //    5 px in piu', e col terreno a +28 restavano 3 px di scarto fra la
        //    base e la radura — costanti, quindi visibili per tutta la partita.
        //    Ora terreno, sprite e testo usano i numeri del driver e coincidono.
        const int sx = (int)sr1[offs + 1] - 40 + 256 * (int)(sr2[offs + 1] & 1);
        const int sy = 208 - (int)sr1[offs];

        if (dw) code &= ~1;
        if (dh) code &= ~2;

        #define EMIT(c, nx, ny) do { \
            const short _dx = (short)(193 - (ny)); \
            const short _dy = (short)(nx); \
            if (_dy > -16 && _dy < XEV_H && _dx > -16 && _dx < XEV_W \
                && active_sprites < 124) { \
                sprite[active_sprites].code  = (uint16_t)(c); \
                sprite[active_sprites].color = color; \
                sprite[active_sprites].flags = flip_variant; \
                sprite[active_sprites].x = _dx; \
                sprite[active_sprites].y = _dy; \
                active_sprites++; \
            } \
        } while (0)

        if (dh) {
            if (dw) {
                EMIT(code + 3, flipx ? sx : sx + 16, flipy ? sy - 16 : sy);
                EMIT(code + 1, flipx ? sx : sx + 16, flipy ? sy : sy - 16);
            }
            EMIT(code + 2, flipx ? sx + 16 : sx, flipy ? sy - 16 : sy);
            EMIT(code,     flipx ? sx + 16 : sx, flipy ? sy : sy - 16);
        } else if (dw) {
            EMIT(code,     flipx ? sx + 16 : sx, flipy ? sy - 16 : sy);
            EMIT(code + 1, flipx ? sx : sx + 16, flipy ? sy - 16 : sy);
        } else {
            EMIT(code, sx, sy);
        }
        #undef EMIT
    }

    // 36 strisce da 8 righe = 288. Ordine di disegno: BG opaco, sprite, FG.
    for (short srow = 0; srow < 36; srow++) {
        rt = fb + (size_t)srow * 8 * XEV_W;
        xev_blit_bg_row(srow);
        for (uint8_t s = 0; s < active_sprites; s++)
            if ((sprite[s].y < 8 * (srow + 1)) && ((sprite[s].y + 16) > 8 * srow))
                xev_blit_sprite(srow, s);
        for (int col = 0; col < 28; col++)
            xev_blit_tile(srow, col);
    }

#if !XEV_PANNELLO_GIRATO
    xev_draw_vol_bar();
#endif
}

// ============================================================ scala e blit
static void xev_scale(void)
{
#if XEV_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        // ⚠️ struct SEMPRE azzerata: con rotation_angle non inizializzato il
        //    driver fa abort() invece di tornare errore.
        ppa_srm_oper_config_t op = {};
        op.in.buffer       = fb;
        op.in.pic_w        = XEV_W; op.in.pic_h   = XEV_H;
        op.in.block_w      = XEV_W; op.in.block_h = XEV_H;
        op.in.srm_cm       = PPA_SRM_COLOR_MODE_RGB565;
        // ⛔⛔ USCITA IN `gamebuf`, **NON** dentro il framebuffer del pannello:
        //    scriverci dentro col PPA sembra gratis (si risparmia una copia da
        //    516 KB) ma su questa scheda **l'immagine non arriva a video** — il
        //    quadro compare solo quando qualcuno chiama `lcd_draw_bitmap`.
        //    Misurato sul device: l'indicatore contava 55 giri/s mentre a
        //    schermo il terreno scorreva 2 volte al secondo.
        op.out.buffer      = gamebuf;
        op.out.buffer_size = gb_sz;
        op.out.pic_w       = XW;    op.out.pic_h  = XH;
        op.out.srm_cm      = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle  = XEV_ROT_PPA;
        // ⚠️ La scala si applica PRIMA della rotazione (ppa_srm.c), quindi i
        //    fattori sono sempre nel verso del GIOCO: con la rotazione di 90/270
        //    gradi gli assi si scambiano e vanno INCROCIATI, senza rotazione no.
#if XEV_PANNELLO_GIRATO
        op.scale_x         = (float)XH / (float)XEV_W;   // 588/224 = 2,625
        op.scale_y         = (float)XW / (float)XEV_H;   // 756/288 = 2,625
#else
        op.scale_x         = (float)XW / (float)XEV_W;   // 2,0 esatta
        op.scale_y         = (float)XH / (float)XEV_H;   // 2,0 esatta
#endif
        op.mode            = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) {
            scaled_by_ppa = true; return;
        }
        // ⛔ NON si spegne il PPA per sempre: un solo fallimento condannerebbe
        //    ogni frame successivo al ripiego software, in silenzio.
    }
#endif
    // Riserva software. ⚠️ DEVE FARE LA STESSA TRASFORMAZIONE DEL PPA: la
    // geometria e' scritta in due posti (XEV_ROT_PPA e questo ciclo), e
    // cambiarne uno solo non da' nessun errore — produce un difetto che si vede
    // SOLO quando il PPA fallisce, cioe' quasi mai e mesi dopo.
#if XEV_PANNELLO_GIRATO
    // rotazione ORARIA di 90 gradi + scala 2,625: pannello(fx,fy) = fb(x = fy*,
    // y = 287 - fx*). Niente divisioni per pixel: due accumulatori a virgola
    // fissa. ⚠️ Si legge una COLONNA di fb per ogni riga di uscita, quindi e'
    // molto piu' lento del percorso PPA: e' un ripiego, non un'alternativa.
    {
        const uint32_t xstep = ((uint32_t)XEV_W << 16) / XH;   // riga uscita -> x gioco
        const uint32_t ystep = ((uint32_t)XEV_H << 16) / XW;   // col. uscita -> y gioco
        for (int dy = 0; dy < XH; dy++) {
            const uint32_t gx = ((uint32_t)dy * xstep) >> 16;
            uint16_t *dst = gamebuf + (size_t)dy * XW;
            uint32_t uy = 0;
            for (int dx = 0; dx < XW; dx++) {
                const uint32_t gy = (uint32_t)(XEV_H - 1) - (uy >> 16);
                dst[dx] = fb[(size_t)gy * XEV_W + gx];
                uy += ystep;
            }
        }
    }
#else
    // ⚠️ NIENTE DIVISIONI PER PIXEL: con il raddoppio esatto bastano copie, due
    // pixel per scrittura a 32 bit.
    for (int y = 0; y < XH; y++) {
        const uint16_t *src = fb + (size_t)(y >> 1) * XEV_W;
        uint32_t *dst = (uint32_t *)(gamebuf + (size_t)y * XW);
        for (int x = 0; x < XEV_W; x++) {
            const uint32_t p = src[x];
            dst[x] = p | (p << 16);
        }
    }
#endif
#if XEV_HAS_PPA
    scaled_by_ppa = false;
#endif
}

// Blit della SOLA area di gioco (448x576), come Gyruss. Il pannello ha
// num_fbs=1: quello che sta fuori resta com'e', quindi la fascia nera (e
// l'indicatore che ci sta dentro) non va ridisegnata.
// ⚠️ QUESTA CHIAMATA E' CIO' CHE FA COMPARIRE IL FRAME. Non "ottimizzarla" via.
static void xev_flush(void)
{
    // ⚠️ il writeback serve SOLO se a riempire gamebuf e' stata la CPU: farlo
    //    dopo il PPA (che scrive in DMA) cancellerebbe il frame appena scalato.
#if XEV_HAS_PPA
    if (!scaled_by_ppa)
#endif
        esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(XEV_OX, XEV_OY, XEV_OX + XW, XEV_OY + XH, gamebuf);
}

// ============================================================ AUDIO (WSG Namco)
// Tre canali a tavola d'onda. Ogni canale ha una frequenza a 20 bit (5 nibble
// nei registri) e un volume a 4 bit; la forma d'onda e' una delle 8 da 32
// campioni firmati (-8..7) scelte da un registro.
// Il generatore vero somma la frequenza a un accumulatore di 20 bit a **96 kHz**
// e usa i 5 bit alti come indice nella tavola. Qui si genera a 32 kHz, cioe' un
// terzo del passo: si somma 3 volte la frequenza per campione — equivalente
// esatto, non un'approssimazione.
#define AUD_RATE   32000
#define AUD_CHUNK  64                          // 2 ms per blocco
#define WSG_STEP   (96000 / AUD_RATE)          // 3
// ⭐ Guadagno: il mix grezzo dei 3 canali picca a 3 x 15 x 7 = 315 su 32767,
//    cioe' -40 dBFS = inudibile. x32 porta il picco teorico a 10080 = -10 dBFS,
//    con 3x di margine prima del clamp.
#define AUD_GAIN   32
// ⭐ BLASTER (la bomba a terra, tasto B): l'utente lo sentiva basso. Non e' un
// campione mio, lo fa il WSG — e alzare AUD_GAIN alzerebbe anche musica e
// zapper, che vanno bene. Quale voce sia il blaster e' stato **MISURATO**, non
// intuito: `_verify_gfx\xevious_harness\mk_xevblast.py` gioca due partite
// identiche in tutto tranne il tasto B e confronta le terne (canale, forma
// d'onda, volume) che si accendono. Una sola compare col blaster e mai senza:
//   **canale 1, forma d'onda 1, volume 14** — 385 frame su 18 bombe, ~0,36 s
//   l'una.
// Quindi il guadagno si applica SOLO a quella combinazione.
// ⚠️ Il volume del registro e' gia' 14 su 15: non c'e' spazio "dentro" il
// chip, il moltiplicatore e' l'unica leva.
// ⭐ FINO A QUANTO SI PUO' ALZARE, misurato e non stimato: il caso peggiore per
// campione e' 105 (canale 0 al massimo) + 14*B*7 (blaster) + 105 (canale 2),
// e per non tosare deve stare sotto 32767/AUD_GAIN = 1023 -> **B <= 8**.
// Qui e' 3, cioe' +9,5 dB sulla sola voce del blaster: il picco peggiore
// diventa 210 + 294 = 504 su 1023, meta' del tetto.
#define XEV_BLAST_CH     1
#define XEV_BLAST_WAVE   1
// ⛔ 14/11/2026: riportato a 1. Il blaster era basso perche' l'onda 1 era
//    decodificata male (ampiezza 2 invece di 14, vedi xev_load): con le
//    onde giuste ha gia' il livello dell'originale, come su GALAGINO FULL 44.
#define XEV_BLAST_BOOST  1

// stack del task audio, in BYTE (ESP-IDF). Era gia' 8192: prenotato ora
// all'ingresso di xev_task, prima del framebuffer.
#define XEV_AUD_STACK    8192

static int16_t *aud_out = nullptr;
static uint32_t wsg_acc[3];

// Genera `frames` campioni STEREO (L=R). Tenuta separata dal task apposta:
// cosi' l'harness del PC puo' ESTRARLA dal file vero e misurare il suono
// offline, invece di verificarne una propria copia.
static void xev_wsg_block(int16_t *out, int frames)
{
    // i registri si rileggono una volta per blocco (2 ms), non per campione
    const int8_t *wave[3];
    uint32_t freq[3];
    int vol[3];
    for (int ch = 0; ch < 3; ch++) {
        const int onda = soundregs[ch * 5 + 0x05] & 0x07;
        wave[ch] = waverom + onda * 32;
        uint32_t f = (ch == 0) ? soundregs[0x10] : 0;    // solo il canale 0 ha il nibble basso
        f += (uint32_t)soundregs[ch * 5 + 0x11] << 4;
        f += (uint32_t)soundregs[ch * 5 + 0x12] << 8;
        f += (uint32_t)soundregs[ch * 5 + 0x13] << 12;
        f += (uint32_t)soundregs[ch * 5 + 0x14] << 16;
        freq[ch] = f;
        vol[ch] = soundregs[ch * 5 + 0x15] & 0x0F;
        // il boost del blaster: si moltiplica il VOLUME una volta per blocco,
        // non il campione dentro il ciclo (sarebbero 64 moltiplicazioni in piu')
        if (ch == XEV_BLAST_CH && onda == XEV_BLAST_WAVE) vol[ch] *= XEV_BLAST_BOOST;
    }

    for (int i = 0; i < frames; i++) {
        int value = 0;
        for (int ch = 0; ch < 3; ch++) {
            if (!vol[ch]) continue;
            value += vol[ch] * wave[ch][(wsg_acc[ch] >> 15) & 0x1F];
        }
        for (int ch = 0; ch < 3; ch++)
            wsg_acc[ch] = (wsg_acc[ch] + freq[ch] * WSG_STEP) & 0xFFFFF;

        // ⭐ ESPLOSIONI del 54XX, sommate al WSG **prima** del guadagno: cosi'
        // il loro livello resta legato a quello degli altri suoni qualunque
        // cosa si faccia con AUD_GAIN. Il campione e' a XEV_BOOM_RATE (16 kHz),
        // il buffer a 32: il puntatore avanza ogni DUE campioni, ed e' per
        // questo che il contatore parte dal DOPPIO della lunghezza.
        // Guadagno 2 (non 3): sullo SPINNERINO con 3 le esplosioni coprivano il
        // resto e l'utente ha chiesto di abbassare.
        if (snd_boom_cnt) {
            value += *snd_boom_ptr * 2;
            if (snd_boom_cnt & 1) snd_boom_ptr++;
            snd_boom_cnt--;
        }

        int v = value * AUD_GAIN;
        if (v >  32767) v =  32767;
        if (v < -32768) v = -32768;
        out[i * 2] = out[i * 2 + 1] = (int16_t)v;
    }
}

static void xev_audio_task(void *arg)
{
    (void)arg;
    audio_pce_begin();
    for (;;) {
        xev_wsg_block(aud_out, AUD_CHUNK);
        // la write BLOCCA finche' il DMA non ha consumato: e' il nostro orologio
        audio_pce_write(aud_out, AUD_CHUNK);
    }
}

// ============================================================ esecuzione
// ⚠️ STRUTTURA TIMING-CRITICA: 4 blocchi, il NMI del sound CPU ai confini dei
//    blocchi 1 e 3, il NMI del main pilotato dal contatore del 06xx. Copiata
//    alla lettera da `xevious::run_frame` di SPINNERINO.
static void xev_run_game_frame(void)
{
    watchdog_counter++;
    if (watchdog_counter >= 120) {              // ~2 s senza pasto = reset delle CPU
        watchdog_counter = 0;
        watchdog_feed_count = 0;
        for (int i = 0; i < 3; i++) {
            xev_set_cpu(i);
            ResetZ80(&cpu[i]);
            cpu[i].SP.W = 0x0000;
        }
        memset(irq_enable, 0, sizeof(irq_enable));
        sub_cpu_reset = 1;
        namco_command = 0; namco_mode = 0; namco_nmi_counter = 0;
    }

    for (int c = 0; c < 4; c++) {
        for (int i = 0; i < XEV_STEPS; i++) {
            xev_set_cpu(0);
            StepZ80(&cpu[0]); StepZ80(&cpu[0]); StepZ80(&cpu[0]); StepZ80(&cpu[0]);
            if (!sub_cpu_reset) {
                xev_set_cpu(1);
                StepZ80(&cpu[1]); StepZ80(&cpu[1]); StepZ80(&cpu[1]); StepZ80(&cpu[1]);
                // 04/11/2026 CPU del suono PARCHEGGIATA, come GALAGINO FULL 41: a 0x0098
                // c'e' `JR $` (18 FE) e ci resta fra una NMI e l'altra (85% dei blocchi).
                // Li' non scrive nulla, e la svegliano solo NMI e reset, che arrivano
                // FUORI da questo blocco. Banco, 3 partite x 8000 quadri: RAM, registri
                // CPU 0/1, registri suono, scroll e framebuffer IDENTICI, tempo -19,5%.
                if (cpu[2].PC.W != 0x0098) {
                    xev_set_cpu(2);
                    StepZ80(&cpu[2]); StepZ80(&cpu[2]); StepZ80(&cpu[2]); StepZ80(&cpu[2]);
                }
            }

            if (namco_nmi_counter) {            // temporizzatore del 06xx
                namco_nmi_counter--;
                if (!namco_nmi_counter) {
                    xev_set_cpu(0);
                    IntZ80(&cpu[0], INT_NMI);
                    namco_nmi_counter = XEVIOUS_NMI_DELAY;
                }
            }
        }

        // NMI del sound CPU: due volte per frame. ⚠️ la maschera e' INVERTITA
        // (scrivere 0 a 0x6822 ABILITA), come in MAME.
        if (!sub_cpu_reset && !irq_enable[2] && ((c == 1) || (c == 3))) {
            xev_set_cpu(2);
            IntZ80(&cpu[2], INT_NMI);
        }
    }

    // Rete di sicurezza: il set usato non esegue mai EI, quindi senza forzare
    // IFF_1 il RST38 di vblank non verrebbe mai accettato e l'attract si
    // fermerebbe (e il sound CPU resterebbe a reset = silenzio).
    // ⛔⛔⭐⭐⭐ QUI STAVA IL DIFETTO STORICO DELLE BASI CHE SCIVOLANO.
    //    Il porting di partenza forzava a OGNI frame
    //        irq_enable[0]=1; irq_enable[1]=1; sub_cpu_reset=0;
    //        cpu[0].IFF |= IFF_1; cpu[1].IFF |= IFF_1;
    //    come "rete di sicurezza", nella convinzione che il set usato non
    //    scrivesse mai i latch 0x6820-0x6823. **La premessa era falsa**: il
    //    gioco quei latch li scrive, e infatti senza la forzatura parte lo
    //    stesso (anzi, entra in partita 50 frame PRIMA).
    //    Scavalcare le maschere ogni frame faceva avanzare il contatore dello
    //    scroll in modo irregolare, e siccome quel contatore e' incrementale
    //    l'errore si accumulava:
    //        terreno  0,4400 px/frame, pause miste {1:67, 2:60, 3:137}
    //    contro MAME, che ha una cadenza PERFETTA:
    //        terreno  0,5000 px/frame, pause **tutte da 2 frame**
    //    Le posizioni degli sprite erano invece corrette (0,4967 contro 0,4983),
    //    quindi le basi restavano indietro rispetto al terreno di ~1 px ogni 18
    //    frame: dopo dieci secondi sono 34 px, ed e' esattamente il difetto che
    //    il porting si portava dietro da GALAGONE e da SPINNERINO.
    //    ✅ Tolta la forzatura, misurato con il metro usato su MAME:
    //       terreno 0,5000 px/frame, pause {2: 300}
    //       oggetti a terra: 11, di cui **7 incollati** e 4 entro 1 px
    //       (MAME sugli stessi criteri: 3 incollati, 3 entro 1 px)
    //    ⛔ NON reintrodurla: e' un cerotto su un problema che non esiste, e il
    //       prezzo e' il terreno che perde il passo.
    // ✅ DELLE CINQUE FORZATURE NE SERVE **UNA SOLA**, ed e' questa. Provate a
    //    una a una, misurando insieme la cadenza dello scroll e la ricchezza del
    //    terreno (quanti codici di tile diversi il gioco genera nella sua
    //    videoram: la foresta da sola ne usa pochi, radure/strade/mare molti):
    //      tutte e cinque   terreno 49 tile   scroll 0,4383  pause {1,2,3} ⛔
    //      nessuna          terreno 28 tile   scroll 0,5000  pause {2}     ⛔ solo verde
    //      solo IFF main    terreno **60** tile  scroll **0,5000** pause {2}  ✅
    //    Le due che rompevano la cadenza erano `irq_enable[0]=1` e
    //    `irq_enable[1]=1`: scavalcavano le maschere del gioco a ogni frame.
    //    `sub_cpu_reset=0` e l'IFF della sub non servono a niente.
    //    Quella che serve davvero e' tenere accettabili gli interrupt sulla CPU
    //    principale: senza, il gioco non pilota la cascata delle ROM del terreno
    //    e resta **solo foresta** — il difetto storico dello "sfondo verde".
    if (game_started) cpu[0].IFF |= IFF_1;

    if (irq_enable[0]) { xev_set_cpu(0); IntZ80(&cpu[0], INT_RST38); }
    if (!sub_cpu_reset && irq_enable[1]) { xev_set_cpu(1); IntZ80(&cpu[1], INT_RST38); }
}

// ============================================================ caricamento SD
static uint32_t xev_crc32(const uint8_t *p, size_t n)
{
    static uint32_t tab[256];
    static bool pronto = false;
    if (!pronto) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            tab[i] = c;
        }
        pronto = true;
    }
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) c = tab[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

static void xev_text_direct(int x, int y, const char *s, uint16_t fg, int SC)
{
    const int n = (int)strlen(s);
    const int W = n * 8 * SC, H = 8 * SC;
    if (W <= 0 || W > LCD_H_RES) return;
    uint16_t *buf = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_INTERNAL);
    if (!buf) return;
    memset(buf, 0, (size_t)W * H * 2);
    for (int ci = 0; ci < n; ci++) {
        char c = s[ci];
        if (c < 0x20 || c > 0x7E) c = 0x20;
        const uint8_t *g = FONT8X8[c - 0x20];
        for (int row = 0; row < 8; row++)
            for (int col = 0; col < 8; col++) {
                if (!(g[row] & (1 << col))) continue;
                for (int dy = 0; dy < SC; dy++)
                    for (int dx = 0; dx < SC; dx++)
                        buf[(row * SC + dy) * W + (ci * 8 + col) * SC + dx] = fg;
            }
    }
    lcd.lcd_draw_bitmap(x, y, x + W, y + H, buf);
    heap_caps_free(buf);
}

static void xev_fatal(const char *msg)
{
    lcd.clear_fb_black();
    xev_text_direct(40, 240, TR("XEVIOUS: ERRORE", "XEVIOUS: ERROR"), 0xF800, 4);
    xev_text_direct(40, 300, msg, 0xFFFF, 2);
    xev_text_direct(40, 360, TR("FIRE o START per tornare al menu", "FIRE or START to go back to menu"), 0x8C51, 2);
    uint8_t prev = bt_get_buttons();
    for (;;) {
        const uint8_t b = bt_get_buttons(), e = (uint8_t)(b & ~prev); prev = b;
        if (e & (B_FIRE | B_START)) break;
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    esp_restart();
}

// I CRC li stampa romconv_xevious_h2bin.py. Non e' pignoleria: una copia
// troncata sulla SD darebbe sprite mancanti o schermo nero senza alcun avviso.
// ⚠️ SONO CAMBIATI col passaggio ai dati di SPINNERINO: sprites.bin e' passato
//    da 41 KB a 162 KB (4 varianti di flip) e sprmask.bin non serve piu'.
static bool xev_load(char *err, size_t n)
{
    if (!sd_mount_ready()) { snprintf(err, n, TR("SD non montata", "SD not mounted")); return false; }
    struct { const char *p; void *d; size_t len; uint32_t crc; } F[] = {
        // ⭐ SET PARENT ORIGINALE NAMCO (xevious.zip) + i 12 byte di bypass sulle
        //    custom non emulate: e' quello che fa comparire nell'attract
        //    «© 1982 NAMCO LTD.» e il logo **namco** rosso, al posto del
        //    «© 1980 WATSON CO.» del bootleg. Lo scrive romconv_xevious.py;
        //    tutto il resto (grafica, palette, onde) resta di SPINNERINO, via
        //    romconv_xevious_h2bin.py --parent.
        { "/sdcard/xevious/rom1.bin",    rom1,       ROM1_SZ,      0x095A19DA },
        { "/sdcard/xevious/rom2.bin",    rom2,       ROM2_SZ,      0x0EDE5706 },
        { "/sdcard/xevious/rom3.bin",    rom3,       ROM3_SZ,      0xDD35CF1C },
        { "/sdcard/xevious/bg2a.bin",    bg2a,       BG2A_SZ,      0x57ED9879 },
        { "/sdcard/xevious/bg2b.bin",    bg2b,       BG2B_SZ,      0xAE3BA9E5 },
        { "/sdcard/xevious/bg2c.bin",    bg2c,       BG2C_SZ,      0x31E244DD },
        { "/sdcard/xevious/chars.bin",   chars,      CHARS_SZ,     0x5B87968A },
        { "/sdcard/xevious/bgtiles.bin", bgtiles,    BGTILES_SZ,   0x38199D5E },
        { "/sdcard/xevious/sprites.bin", sprrom,     SPRITES_SZ,   0x5BD83F0E },
        { "/sdcard/xevious/wave.bin",    waverom,    WAVE_SZ,      0x885EA6FB },
        { "/sdcard/xevious/colors.bin",  colors_raw, COLORS_N * 2, 0x5FC5ED88 },
    };
    for (unsigned i = 0; i < sizeof(F) / sizeof(F[0]); i++) {
        if (sd_read_exact(F[i].p, F[i].d, F[i].len) != F[i].len) {
            snprintf(err, n, TR("lettura fallita: %s", "read failed: %s"), F[i].p + 16);
            return false;
        }
        const uint32_t c = xev_crc32((const uint8_t *)F[i].d, F[i].len);
        if (c != F[i].crc) {
            snprintf(err, n, TR("%s: CRC %08lX invece di %08lX", "%s: CRC %08lX instead of %08lX"),
                     F[i].p + 16, (unsigned long)c, (unsigned long)F[i].crc);
            return false;
        }
    }
    // ⛔⛔ 14/11/2026 «non si sente il basso». wave.bin (romconv_xevious.py)
    //    contiene il nibble della PROM letto come numero A 4 BIT CON SEGNO
    //    (0..7 -> 0..7, 8..15 -> -8..-1). Il WSG vero, MAME, GALAGINO FULL 44
    //    e il nostro Gaplus usano invece **nibble - 8**. Con la lettura sbagliata
    //    le onde quadre (forme 1 e 3: basso e blaster) valevano -2/0 invece di
    //    6/-8 = 1/7 dell'ampiezza, e le altre erano spezzate (salto -7 -> +7).
    //    Si corregge QUI, dopo il CRC: il file sulla SD resta quello di prima.
    for (int i = 0; i < WAVE_SZ; i++)
        waverom[i] = (int8_t)((waverom[i] & 0x0F) - 8);
    return true;
}

static bool xev_alloc(char *err, size_t n)
{
    // ⚠️ TUTTO a runtime, NIENTE array statici: in un binario con molti
    //    emulatori il .bss di un gioco resta occupato anche mentre ne gira un
    //    ALTRO, e la RAM interna e' la risorsa scarsa.
    #define XEV_GET(p, sz, cap) do { \
        void *_q = heap_caps_malloc((sz), (cap)); \
        if (!_q) { snprintf(err, n, "%s%s", TR("memoria esaurita: ", "out of memory: "), #p); return false; } \
        memset(_q, 0, (sz)); p = (decltype(p))_q; } while (0)
    // ROM di CPU e tile: piccole e caldissime (fetch a ogni istruzione) -> interne
    XEV_GET(rom1,    ROM1_SZ,      MALLOC_CAP_INTERNAL);
    XEV_GET(rom2,    ROM2_SZ,      MALLOC_CAP_INTERNAL);
    XEV_GET(rom3,    ROM3_SZ,      MALLOC_CAP_INTERNAL);
    // ⭐ 2026-09-25: le tre ROM del terreno (16 KB) e i colori grezzi (2,5 KB)
    //    in PSRAM. Sono FREDDE: le prime si leggono solo quando la CPU legge
    //    0xF000+ (generazione di una colonna di terreno, qualche decina di volte
    //    per quadro), i secondi UNA volta in xev_init_colors. Cosi' si liberano
    //    18,5 KB interni, che coprono i ~15 KB dell'audio (DMA I2S + stack + TCB)
    //    prenotati subito dopo: fb e sprite trovano la STESSA RAM interna della
    //    versione che andava veloce, e l'audio non resta piu' a secco.
    XEV_GET(bg2a,    BG2A_SZ,      MALLOC_CAP_SPIRAM);
    XEV_GET(bg2b,    BG2B_SZ,      MALLOC_CAP_SPIRAM);
    XEV_GET(bg2c,    BG2C_SZ,      MALLOC_CAP_SPIRAM);
    XEV_GET(chars,   CHARS_SZ,     MALLOC_CAP_INTERNAL);
    XEV_GET(bgtiles, BGTILES_SZ,   MALLOC_CAP_INTERNAL);
    XEV_GET(waverom, WAVE_SZ,      MALLOC_CAP_INTERNAL);
    XEV_GET(colors_raw, COLORS_N * 2, MALLOC_CAP_SPIRAM);
    XEV_GET(cmap_fg,  64 * 4 * 2,  MALLOC_CAP_INTERNAL);
    XEV_GET(cmap_bg, 128 * 4 * 2,  MALLOC_CAP_INTERNAL);
    XEV_GET(cmap_spr, 64 * 8 * 2,  MALLOC_CAP_INTERNAL);
    XEV_GET(memory,  RAMSIZE,      MALLOC_CAP_INTERNAL);
    #undef XEV_GET
    return true;
}

// Gli sprite a parte: si chiedono DOPO la prenotazione dell'audio (xev_task).
static bool xev_alloc_sprites(char *err, size_t n)
{

    // ⭐ Gli sprite con le 4 varianti di flip pesano 162 KB: in RAM interna non
    //    ci stanno insieme al framebuffer, quindi si prova e si ripiega sulla
    //    PSRAM (e' la stessa scelta del porting di partenza, dove stavano in
    //    flash). `fb` ha la precedenza ed e' gia' stato preso.
    // ⛔⛔ 2026-09-25: NIENTE guardia qui. Provata (48 KB di margine, come
    //    Raiden) e SMENTITA dal device: audio tornato ma «tutto rallentato, fps e
    //    audio». Gli sprite si leggono a ogni pixel: in PSRAM il gioco si
    //    trascina, e la musica — che la scandisce la CPU sonora emulata — con
    //    lui. Qui devono poter entrare in interna appena ci stanno. L'audio non
    //    ne soffre piu' perche' si e' gia' preso la sua parte all'ingresso di
    //    xev_task: era QUELLO il difetto, non l'avidita' degli sprite.
    sprrom = (uint64_t *)heap_caps_malloc(SPRITES_SZ, MALLOC_CAP_INTERNAL);
    if (!sprrom) sprrom = (uint64_t *)heap_caps_malloc(SPRITES_SZ, MALLOC_CAP_SPIRAM);
    if (!sprrom) { snprintf(err, n, TR("memoria esaurita: sprites", "out of memory: sprites")); return false; }
    memset(sprrom, 0, SPRITES_SZ);
    return true;
}

static void xev_init_colors(void)
{
    // de-swap: gli header di SPINNERINO sono byte-swapped per il TFT SPI, il
    // DSI vuole i valori nativi. Lo zero (= trasparente) resta zero.
    #define UNSWAP(v) (uint16_t)((((v) & 0xFF) << 8) | (((v) >> 8) & 0xFF))
    const uint16_t *fgs = colors_raw;
    const uint16_t *bgs = colors_raw + 64 * 4;
    const uint16_t *sps = colors_raw + 64 * 4 + 128 * 4;
    for (int g = 0; g < 64; g++)
        for (int i = 0; i < 4; i++) cmap_fg[g][i] = UNSWAP(fgs[g * 4 + i]);
    for (int g = 0; g < 128; g++)
        for (int i = 0; i < 4; i++) cmap_bg[g][i] = UNSWAP(bgs[g * 4 + i]);
    for (int g = 0; g < 64; g++)
        for (int i = 0; i < 8; i++) cmap_spr[g][i] = UNSWAP(sps[g * 8 + i]);
    #undef UNSWAP
}

static void xev_reset(void)
{
    memset(memory, 0, RAMSIZE);
    memset((void *)soundregs, 0, sizeof(soundregs));
    memset(namco_customio, 0, sizeof(namco_customio));
    memset(irq_enable, 0, sizeof(irq_enable));
    memset(bs_reg, 0, sizeof(bs_reg));
    memset(wsg_acc, 0, sizeof(wsg_acc));
    sub_cpu_reset = 1;
    scrollBgX = scrollBgY = scrollFgX = scrollFgY = 0;
    flipScreen = 0;
    namco_command = namco_mode = namco_nmi_counter = namco_credit = 0;
    // esplosioni: stato da ripulire, o al rientro nel gioco il player
    // ripartirebbe da meta' campione con un puntatore vecchio
    snd_boom_cnt = 0; snd_boom_ptr = nullptr; s54_n = 0;
    s54_b[0] = s54_b[1] = 0;
    watchdog_counter = 0; watchdog_feed_count = 0;
    game_started = 0;
    coinReported = startReported = false;
    active_sprites = 0;

    z80_bus_set(&XEV_Z80_BUS);
    for (int i = 0; i < 3; i++) {
        xev_set_cpu(i);
        ResetZ80(&cpu[i]);
        // ⚠️ il core parte con SP=0xF000, MAME con SP=0x0000. A 0xF000 c'e' la
        //    finestra del terreno: la prima RET del boot tornerebbe a 0x0000 e
        //    la CPU girerebbe a vuoto finche' non si schianta. Con SP=0x0000 la
        //    RET pesca dalla ROM e il boot prosegue, come in MAME (e come in
        //    SPINNERINO, che fa la stessa cosa nel suo reset()).
        cpu[i].SP.W = 0x0000;
    }
    xev_set_cpu(0);
}

// ============================================================ avvio
static void xev_task(void *arg)
{
    (void)arg;
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)XEV_W * XEV_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)XW * XH * 2, 128);

    // ⚠️⚠️ DOVE FINISCE `fb` DECIDE TUTTO. Sono 126 KB toccati pixel per pixel:
    //    in RAM interna il rendering costa pochi millisecondi, in PSRAM si
    //    trascina — e nulla lo segnala. Lo dice l'indicatore in alto a sinistra
    //    (INT / PSR), cosi' non serve indovinarlo mai piu'.
    fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    fb_interna = (fb != nullptr);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    if (!fb || !gamebuf) esp_restart();
    memset(fb, 0, fb_sz); memset(gamebuf, 0, gb_sz);

    lcd.clear_fb_black();
    // scritta di caricamento unica per tutti i giochi ARCADE, centrata
    xev_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                    TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    char err[96] = { 0 };
    if (!xev_alloc(err, sizeof(err))) xev_fatal(err);

    // ⛔⛔⛔ 2026-09-25 — «non c'e' piu' audio su XEVIOUS». L'harness
    // (`mk_xevsnd.py`, funzioni vere) suona: 96% di quadri con suono -> non e'
    // l'emulazione, e' l'ORDINE della RAM interna ([[feedback_audio_muto_e_ram_interna]]).
    // L'audio arrivava ULTIMO, dopo gli sprite (162 KB) che PROVANO l'interna:
    // quando ci entravano, all'audio (DMA I2S, `aud_out`, stack — senza ripiego
    // e senza controllo) non restava niente. Muto, senza un messaggio.
    // ⭐ L'audio si prenota QUI: DOPO fb e ROM, PRIMA degli sprite.
    // ⛔ NON prima di fb: provato il 25/09 e SMENTITO dal device («tutto
    //    rallentato, fps e audio»). Ne' con una guardia sugli sprite: idem.
    //    fb e sprite devono trovare la RAM interna della versione veloce: i
    //    ~15 KB dell'audio li pagano le ROM del terreno e i colori grezzi,
    //    spostati in PSRAM dentro xev_alloc (18,5 KB, freddi).
    // ⚠️ `audio_pce_begin()` e' idempotente: la richiamata dentro il task torna
    // subito. Il task si crea dopo il caricamento (legge `waverom`).
    audio_pce_begin();
    aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!aud_out) aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_SPIRAM);
    StackType_t  *aud_stack = (StackType_t *)heap_caps_malloc(XEV_AUD_STACK, MALLOC_CAP_INTERNAL);
    StaticTask_t *aud_tcb   = (StaticTask_t *)heap_caps_malloc(sizeof(StaticTask_t), MALLOC_CAP_INTERNAL);

    if (!xev_alloc_sprites(err, sizeof(err))) xev_fatal(err);
    if (!xev_load(err, sizeof(err)))  xev_fatal(err);
    lcd.clear_fb_black();

#if XEV_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
#endif
    xev_init_colors();
    xev_reset();
    bt_input_begin();

    // AUDIO sul core 0 (l'emulazione sta sul core 1): il WSG legge soltanto i
    // registri che la CPU sonora scrive, quindi qui non ci sono CPU condivise.
    // Lo stack e' stato prenotato all'ingresso del task (vedi sopra); qui si
    // crea soltanto, e l'esito SI CONTROLLA: prima non lo guardava nessuno.
    bool audio_su = false;
    if (aud_out) {
#if configSUPPORT_STATIC_ALLOCATION
        if (aud_stack && aud_tcb)
            audio_su = (xTaskCreateStaticPinnedToCore(xev_audio_task, "xev_audio", XEV_AUD_STACK,
                                                      nullptr, 5, aud_stack, aud_tcb, 0) != nullptr);
#endif
        if (!audio_su) {                   // ripiego: come prima, dall'heap
            if (aud_stack) { heap_caps_free(aud_stack); aud_stack = nullptr; }
            if (aud_tcb)   { heap_caps_free(aud_tcb);   aud_tcb   = nullptr; }
            audio_su = (xTaskCreatePinnedToCore(xev_audio_task, "xev_audio", XEV_AUD_STACK,
                                                nullptr, 5, nullptr, 0) == pdPASS);
        }
    }
    // ⭐ RETE DI SICUREZZA PERMANENTE: se l'audio non parte lo si DICE, con i due
    // numeri che separano «RAM finita» da «RAM frammentata». Cosi' il prossimo
    // referto non riparte da zero. Su una partenza sana non compare mai.
    if (!audio_su) {
        char r[48];
        snprintf(r, sizeof r, "AUDIO KO  INT %uK  MAX %uK",
                 (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                 (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
        xev_text_direct((LCD_H_RES - (int)strlen(r) * 8 * 3) / 2, LCD_V_RES / 2 - 12,
                        r, 0xF800, 3);
        vTaskDelay(pdMS_TO_TICKS(3000));
        lcd.clear_fb_black();
    }

    int64_t emul_next = 0;
    int64_t start_held_since = 0;

    for (;;) {
        const int64_t t0 = esp_timer_get_time();

        // ⛔⛔ TOLTO il filtro `bt_is_connected()` (2026-08-26): senza un pad BLE
        // appaiato azzerava TUTTI i tasti, compresi quelli della plancia del
        // mobile. Stesso difetto trovato su GYRUSS col referto «non funziona il
        // COIN», e gia' corretto su Out Run. Il filtro chiedeva «c'e' un pad?»
        // per rispondere a «l'input e' valido?»: con la plancia lo e' sempre.
        xev_keys = bt_get_buttons();

        // ⭐⭐ FREE-RUN come SPINNERINO: si eseguono i frame di gioco DOVUTI
        //    dall'orologio, non uno per quadro disegnato. Se il rendering costa
        //    piu' di 16 ms il gioco resta alla velocita' giusta e si vedono
        //    meno quadri, invece di rallentare gameplay e musica.
        if (emul_next == 0) emul_next = t0;
        int n = 0;
        while (t0 >= emul_next && n < XEV_MAX_CATCHUP) {
            xev_run_game_frame();
            emul_next += XEV_PERIOD_US;
            n++;
        }
        if (t0 - emul_next > XEV_RESYNC_US) emul_next = t0;   // rientro dopo una pausa

        xev_render();
        xev_scale();
        xev_flush();
#if XEV_PANNELLO_GIRATO
        // ⭐ DOPO il blit: la barra sta nella banda nera, fuori dal rettangolo
        //    che il blit riscrive (vedi xev_vol_bar_pannello).
        xev_vol_bar_pannello();
#endif

        // ⭐ INDICATORE PERMANENTE, nella fascia nera a sinistra del quadro di
        //    gioco (il blit riguarda solo il blocco del gioco, quindi qui non
        //    passa nessuno: non lampeggia e non copre nulla).
        //    Mostra i quadri al secondo, dove e' finito `fb` (INT/PSR) e chi ha
        //    scalato (P = PPA, S = software).
        // ⚠️ Col pannello girato la fascia libera e' larga 134 px invece di 288:
        //    a corpo 2 la scritta (9 caratteri = 144 px) finirebbe SOPRA il
        //    gioco, quindi li' si scrive a corpo 1. Resta coricata come tutto il
        //    resto fuori dal quadro — e' voluto.
        static int64_t hud_t0 = 0;
        static int     hud_n = 0;
        hud_n++;
        if (hud_t0 == 0) hud_t0 = t0;
        if (t0 - hud_t0 >= 1000000) {
            char via = '?';
#if XEV_HAS_PPA
            via = scaled_by_ppa ? 'P' : 'S';
#endif
            char s[16];
            snprintf(s, sizeof(s), "%3d %s %c", hud_n, fb_interna ? "INT" : "PSR", via);
            xev_text_direct(8, 8, s, 0x7BEF, XEV_PANNELLO_GIRATO ? 1 : 2);
            hud_n = 0;
            hud_t0 = t0;
        }

        if (bt_get_buttons() & B_START) {
            if (!start_held_since) start_held_since = esp_timer_get_time();
            else if (esp_timer_get_time() - start_held_since >= 3000000) break;
        } else start_held_since = 0;

        // ⛔⛔ MICROSCATTI (2026-09-27): qui c'era solo `vTaskDelay(1)` e il giro
        //    ripartiva SUBITO, ridisegnando lo stesso quadro finche' l'orologio
        //    non ne dava uno nuovo: ogni quadro di gioco arrivava a schermo con
        //    un ritardo diverso (da 0 a un intero rendering), e il terreno che
        //    scorre avanzava a strappi. SPINNERINO non lo patisce perche' li'
        //    l'emulazione sta sull'ALTRO core con passo regolare.
        // ✅ Si fa come il gemello sano (galaxian.cpp, mario.cpp): dopo il blit
        //    si ASPETTA la scadenza del quadro seguente, con precisione al
        //    microsecondo, cosi' a ogni giro si emula UN quadro e lo si mostra
        //    a passo costante. Se il giro sfora, `left` e' negativo e non si
        //    aspetta: il recupero qui sopra resta quello di prima.
        static uint32_t fcount = 0;
        const int64_t left = emul_next - esp_timer_get_time();
        if (left > 2000) vTaskDelay(pdMS_TO_TICKS((left - 1000) / 1000));
        while (esp_timer_get_time() < emul_next) { }
        if ((++fcount & 63) == 0) vTaskDelay(1);   // respiro per il watchdog
    }

    lcd.clear_fb_black();
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

void xevious_start(void)
{
    xTaskCreatePinnedToCore(xev_task, "xevious", 16384, nullptr, 5, nullptr, 1);
}

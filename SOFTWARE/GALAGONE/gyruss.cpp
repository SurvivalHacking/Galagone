// ============================================================================
// gyruss.cpp — Gyruss (Konami, 1983) sul CABINATONE (ESP32-P4).
//
// FASE 3: Z80 main + M6809 sub + VIDEO + INPUT + AUDIO (5x AY + drum i8039).
//
// Portato dal sorgente di SPINNERINO PLUS (machines/gyruss), dove il gioco gira
// completo. Li' il video esce su un ST7789 SPI a strisce di 8 righe; qui si
// disegna il framebuffer intero e lo scala il PPA, come Black Tiger e Out Run.
//
// L'hardware (MAME konami/gyruss.cpp):
//   maincpu   Z80    @ 3,072 MHz   ROM 24 KB     NMI di vblank (mascherabile)
//   subcpu    M6809  @ 1,536 MHz   ROM 8 KB      opcode CIFRATI (Konami-1)
//   audiocpu  Z80    @ 3,579 MHz   ROM 16 KB     -> 5x AY-3-8910
//   i8039     MCS-48 @ 8 MHz       ROM 4 KB      DAC su P1 = DRUM
//
// ⭐ SCHERMO VERTICALE SENZA ROTAZIONE: si disegna direttamente in 224x256, che
//    e' gia' l'orientamento giusto (in SPINNERINO la trasposizione serviva solo
//    al suo pannello quadrato). Al PPA basta la scala 2,0 x 2,3125 -> 448x592,
//    centrata a (288,4); parametri verificati contro i controlli di ppa_srm.c.
// ⚠️ COLORI: gli header di SPINNERINO sono RGB565 **byte-swapped** (il converter
//    lo fa apposta per il TFT SPI: `((v & 0xFF) << 8) | (v >> 8)`). Il DSI vuole
//    quelli nativi, quindi le colormap si de-swappano una volta all'avvio.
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
  #define GY_HAS_PPA 1
#else
  #define GY_HAS_PPA 0
#endif

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "font8x8.h"
#include "gyruss.h"

#include "cpus/z80/Z80.h"
#include "z80_bus.h"
extern "C" {
#include "cpus/m6809/m6809.h"
#include "cpus/i8048/i8048.h"
}
#include "m6809_bus.h"
#include "i8048_bus.h"      // le callback MCS-48 sono condivise con shinobi

// ---- ROM e grafica: DALLA microSD, come Black Tiger e Out Run (197 KB in
//      /sdcard/gyruss/, prodotti da romconv_gyruss.py). In flash resterebbero
//      inutilmente, e il firmware e' condiviso da tutti i giochi.
#include "sd_rom.h"
#include "gyruss_dipswitches.h"     // GYRUSS_DSW0/1/2 (sono #define, non dati)

#define ROM_MAIN_SZ  0x6000
#define ROM_SUB_SZ   0x2000
#define ROM_AUD_SZ   0x4000
#define ROM_8039_SZ  0x1000
#define TILEROM_SZ   (512 * 8 * 2)          // 512 tile x 8 righe, 1 word per riga
#define SPRROM_SZ    (4 * 512 * 16 * 4)     // 4 varianti di flip x 512 x 16 dword
#define COLORS_N     (32 + 16 * 16 + 16 * 4)

static uint8_t  *rom_main = nullptr, *sub_raw = nullptr, *sub_dec = nullptr;
static uint8_t  *rom_audio = nullptr, *rom_8039 = nullptr;
static uint16_t *tilerom = nullptr;         // gyruss_tilemap[]  -> tilerom + code*8
static uint32_t *sprrom  = nullptr;         // gyruss_sprites[]  -> [(var*512+code)*16 + r]
static uint16_t *colors  = nullptr;         // palette(32) + sprite(256) + char(64)
#define COL_SPRITE (colors + 32)
#define COL_CHAR   (colors + 32 + 16 * 16)

extern jd9165_lcd lcd;

#define B_LEFT  0x01
#define B_RIGHT 0x02
#define B_UP    0x04
#define B_DOWN  0x08
#define B_FIRE  0x10
#define B_START 0x20
#define B_COIN  0x40

// ---------------------------------------------------------------- schermo
#define GY_W 224
#define GY_H 256

// ============================================================================
// ⭐⭐ DUE MODI DI RIEMPIRE IL PANNELLO, come in raiden.cpp e xevious.cpp. Si
// sceglie con la riga qui sotto ed e' l'UNICA cosa da toccare: emulazione,
// disegno e audio non sanno niente della rotazione.
//
//   GY_PANNELLO_GIRATO 0 — pannello orizzontale: **448x592**, bande di 288 px.
//   GY_PANNELLO_GIRATO 1 — monitor girato FISICAMENTE di 90 gradi in senso
//       ANTIORARIO (lo stesso verso di Raiden e Xevious, cosi' i tre giochi si
//       giocano con il pannello nella stessa posizione). Il quadro sta coricato
//       nel framebuffer a **784x588**, che visto dal giocatore e' **588x784**.
//       ⚡ 460.992 pixel contro 265.216: **1,74x**.
//
// ⭐ Qui il 3:4 ESATTO del monitor verticale si puo' avere, e viene gratis:
//       588 = 224 * 42/16   e   784 = 256 * 49/16
//    (sono gli stessi numeri di Raiden, che ha il quadro delle stesse misure).
//    Entrambe le scale sono multiple di 1/16, il passo del PPA, e sono le piu'
//    grandi possibili: la successiva sfora i 600 px del lato corto.
//
// ⛔⛔ LO SPECCHIO CAMBIA ASSE. Gyruss e' l'unico gioco del progetto che usa il
//    mirror del PPA (il framebuffer di SPINNERINO e' speculare per costruzione,
//    vedi gy_scale). Il TRM dell'ESP32-P4 §35.5.3.1 dice l'ordine delle
//    operazioni dentro l'SRM, ed e' la fonte che decide:
//      «It first SCALES the image based on the origin point, then ROTATES it
//       around the center point, and finally MIRRORS it horizontally and
//       vertically based on the center point»
//    cioe' **lo specchio si applica DOPO la rotazione, sull'USCITA**. Con la
//    rotazione di 90/270 gli assi si scambiano, quindi lo specchio che senza
//    rotazione e' `mirror_x` qui diventa **`mirror_y`**. Con `mirror_x` il
//    titolo uscirebbe capovolto invece che specchiato, e nessun errore lo
//    direbbe. ⚠️ Non e' una deduzione dal nome del campo: e' scritto nel TRM.
// ============================================================================
#define GY_PANNELLO_GIRATO 1

#if GY_PANNELLO_GIRATO
  // il pannello ruota: nel framebuffer il quadro sta CORICATO, 784 x 588
  // ⛔ 270 e non 90: `fb` e' gia' verticale (com'e' visto dal giocatore), quindi
  //    va PRE-RUOTATO in senso ORARIO perche' il monitor lo rimetta dritto, e il
  //    PPA ruota ANTIORARIO -> orario 90 = antiorario 270. E' lo stesso motivo
  //    per cui xevious.cpp usa 270 mentre raiden.cpp, che ha il framebuffer
  //    orizzontale, nel modo girato non ruota affatto.
  #define GY_ROT_PPA PPA_SRM_ROTATION_ANGLE_270
  #define GW    784                         // 256 x 3,0625  (asse Y del gioco)
  #define GH    588                         // 224 x 2,625   (asse X del gioco)
#else
  #define GY_ROT_PPA PPA_SRM_ROTATION_ANGLE_0   // il fb e' gia' verticale
  #define GW    448                         // 224 x 2,0
  #define GH    592                         // 256 x 2,3125 (il massimo dentro i 600)
#endif
#define GY_OX ((LCD_H_RES - GW) / 2)      // girato 120, non girato 288
#define GY_OY ((LCD_V_RES - GH) / 2)      // girato   6, non girato   4

// ---------------------------------------------------------------- timing
// Il gioco e' FRAME-LOCKED: un NMI per vblank = un frame di logica. Aumentare i
// passi di CPU non lo accelera (finisce prima e aspetta), per questo esiste la
// manopola sotto: quanti frame di GIOCO per frame video.
// ⭐⭐ LA MANOPOLA (una sola: regola gameplay E tempo dei suoni insieme).
//    Non sono i cicli di CPU per frame — il gioco e' frame-locked e se gli si
//    danno piu' passi finisce prima e aspetta — e non e' AY_INC, che e' il
//    PITCH. E' quanti frame di GIOCO si eseguono per frame video.
// ⚠️ IL CONFRONTO CHE CONTA, perche' il riferimento e' SPINNERINO:
//      SPINNERINO  video a 30 Hz (useVideoHalfRate) x 14/10 = **42 frame/s**
//      CABINATONE  video a 60 Hz pieni      x 10/10 = **60 frame/s**  (1,43x!)
//    Il "10 = 1.0x (lento)" annotato per SPINNERINO valeva su 30 Hz: qui lo
//    stesso 1,0x e' quasi una volta e mezza piu' veloce, ed e' per questo che
//    l'audio risultava accelerato.
//    Scala su questo hardware (60 Hz video):
//      7/10 = 42 f/s  (la velocita' tarata a orecchio su SPINNERINO)
//      8/10 = 48 f/s
//      9/10 = 54 f/s
//     10/10 = 60 f/s  (fedele all'originale, che gira a ~60,6 Hz)
//     12/10 = 72 f/s  (l'utente trovava lento anche il 9/10)
//     14/10 = 84 f/s  (richiesta dell'utente 07/11/2026: «metti a 1,4x»)
//     16/10 = 96 f/s  (07/11/2026: «aumenta la manopola di GYRUSS»)
//     18/10 = 108 f/s <-- ATTUALE (07/11/2026: «1.8X»)
// ⚠️ Sopra 10/10 si va piu' veloce del cabinato vero. Ha senso se il device NON
//    tiene il passo: quando l'emulazione sfora i 16,67 ms per giro, i frame di
//    gioco REALI scendono sotto quelli nominali e la manopola li ricompensa.
// ⚠️ La manopola muove ANCHE il tempo dei suoni. Alzandola l'audio riaccelera —
//    ma il difetto grosso sull'audio era un altro (lo Z80 sonoro contato a
//    istruzioni invece che a cicli, 1,56x di troppo), ora corretto: qui si
//    riparte quindi da una base piu' lenta di quella che risultava accelerata.
#define GY_SPEED_NUM 18
#define GY_SPEED_DEN 10
#define FRAME_US     16667                // 60 Hz

// ---------------------------------------------------------------- memoria
#define CRAM_SZ   0x400
#define VRAM_SZ   0x400
#define WRAM_SZ   0x1000
#define ARAM_SZ   0x400
#define SUBRAM_SZ 0x800
#define SHARED_SZ 0x800

// ⚠️ TUTTI a runtime, NIENTE array statici: in un binario che contiene molti
//    emulatori il .bss di un gioco resta occupato anche mentre gira un ALTRO
//    gioco, e la RAM interna e' la risorsa scarsa (vedi la regola del progetto:
//    197 KB di .bss avevano ucciso il PC Engine). Qui erano 10 KB sottratti a
//    Ghouls & C. per tutto il tempo.
static uint8_t *cram = nullptr, *vram = nullptr;
static uint8_t *wram = nullptr, *aram = nullptr;
static uint8_t *sub_ram = nullptr, *shared_ram = nullptr;
static uint8_t *tile_snap = nullptr;           // CRAM+VRAM copiate a inizio frame

// ---------------------------------------------------------------- CPU
static Z80         cpu_main, cpu_snd;
static m6809_state sub_cpu;
static i8048_state_S i8039_cpu;
static int  cur_cpu = 0;                  // 0 = main, 1 = audio (idiom di z80_bus.h)
static uint8_t nmi_enable = 0, sub_irq_mask = 1, flip_screen = 0;
static uint8_t scanline_counter = 0;
static uint8_t game_started = 0;          // FIRE ignorato finche' il gioco non parte

// audio (fase 3): i latch esistono gia' perche' il MAIN ci scrive
static volatile uint8_t sound_latch = 0, sound_irq_pending = 0;
static volatile uint8_t soundlatch2 = 0, i8039_dac = 128, i8039_irq_pending = 0;
static uint8_t ay_address[5];
static uint8_t soundregs[5 * 16];
static volatile unsigned long audio_cycle_approx = 0;

// ---------------------------------------------------------------- video
static uint16_t *fb      = nullptr;       // 224x256 nativo
static uint16_t *gamebuf = nullptr;       // 448x592 scalato
static size_t    fb_sz = 0, gb_sz = 0;
static uint16_t *rt      = nullptr;       // base della riga di tile in lavorazione

// colormap de-swappate (vedi nota in testa): 16 gruppi x 4 pen per le tile,
// 16 x 16 per gli sprite.
static uint16_t (*char_cmap)[4] = nullptr;     // [16][4], a runtime
static uint16_t (*spr_cmap)[16]  = nullptr;    // [16][16], a runtime

struct GySprite { int16_t x, y; uint16_t code; uint8_t color, flip_x, flip_y, bank; };
static GySprite *sprites = nullptr;            // 64 voci, a runtime
static int active_sprites = 0;

#if GY_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
static bool ppa_ok = false;
static bool scaled_by_ppa = false;
#endif

// ============================================================ i8039 (drums)
// Porta 0 = BUS (comando latchato), 1 = P1 -> DAC, 2 = P2 (irq clear).
// ⚠️ 2026-08-06: queste NON sono piu' le callback GLOBALI del core MCS-48. Con
//    un secondo gioco che usa la stessa CPU (shinobi, N7751 della voce
//    campionata) i simboli sarebbero duplicati in link, quindi le uniche
//    definizioni globali stanno in i8048_bus.cpp e qui si registrano con
//    i8048_bus_set() prima di i8048_reset(). Il CORPO delle funzioni e'
//    invariato: cambia solo chi le chiama. Vedi i8048_bus.h (stesso schema di
//    z80_bus e m68k_bus, ed era gia' previsto nel commento di i8048_core.c).
static void gy_i8048_pw(struct i8048_state_S *s, unsigned char port, unsigned char val)
{
    (void)s;
    if (port == 1) i8039_dac = val;       // campione corrente dei drum
}
static unsigned char gy_i8048_pr(struct i8048_state_S *s, unsigned char port)
{
    (void)s;
    return (port == 0) ? soundlatch2 : 0xFF;
}
static void gy_i8048_xw(struct i8048_state_S *s, unsigned char addr, unsigned char val)
{
    (void)s; (void)addr; (void)val;
}
static unsigned char gy_i8048_xr(struct i8048_state_S *s, unsigned char addr)
{
    (void)s; (void)addr;
    return soundlatch2;
}
static unsigned char gy_i8048_rd(struct i8048_state_S *s, unsigned short addr)
{
    (void)s;
    return rom_8039[addr & 0x0FFF];
}
static const I8048Bus GY_I8048_BUS = {
    gy_i8048_pw, gy_i8048_pr, gy_i8048_xw, gy_i8048_xr, gy_i8048_rd
};

// ============================================================ M6809 (sub)
// Mappa dal driver: 0x0000 contatore di scanline · 0x2000 acknowledge IRQ ·
// 0x4000-0x47FF RAM locale (con la sprite RAM a 0x4040) · 0x6000-0x67FF RAM
// condivisa col main (che la vede a 0xA000) · 0xE000+ ROM.
// ⚠️ Gli OPCODE arrivano da una seconda tabella (Konami-1 gia' decifrato
//    offline): e' esattamente il caso per cui m6809_bus tiene rd e op separati.
static uint8_t gy_sub_rd(m6809_state *s, uint16_t addr)
{
    (void)s;
    if (addr == 0x0000) return scanline_counter;
    if (addr >= 0x4000 && addr <= 0x47FF) return sub_ram[addr - 0x4000];
    if (addr >= 0x6000 && addr <= 0x67FF) return shared_ram[addr - 0x6000];
    if (addr >= 0xE000) return sub_raw[addr - 0xE000];
    return 0xFF;
}

static void gy_sub_wr(m6809_state *s, uint16_t addr, uint8_t val)
{
    (void)s;
    if (addr == 0x2000) return;           // irq_clear: l'IRQ e' one-shot nel core
    if (addr >= 0x4000 && addr <= 0x47FF) { sub_ram[addr - 0x4000] = val; return; }
    if (addr >= 0x6000 && addr <= 0x67FF) { shared_ram[addr - 0x6000] = val; return; }
}

static uint8_t gy_sub_op(m6809_state *s, uint16_t addr)
{
    if (addr >= 0xE000) return sub_dec[addr - 0xE000];
    return gy_sub_rd(s, addr);
}

static const M6809Bus GY_M6809_BUS = { gy_sub_rd, gy_sub_wr, gy_sub_op };

// ============================================================ Z80 (main+audio)
// Il core non dice quale CPU sta chiedendo: si usa `cur_cpu`, aggiornato prima
// di ogni fetta di esecuzione (idiom documentato in z80_bus.h, come Black Tiger).
// ⚠️⚠️ MA con l'audio in fase 3 le due CPU girano su CORE DIVERSI e in
//    parallelo: una variabile sola non basta piu', il main la sovrascriverebbe
//    mentre lo Z80 sonoro sta leggendo. Quando il task audio e' vivo si
//    discrimina dal CORE su cui si sta girando (stessa soluzione di SPINNERINO).
static volatile int  emu_core = -1;        // core dell'emulazione, noto al 1° frame
static volatile bool audio_task_up = false;

static inline bool is_audio_ctx(void)
{
    if (audio_task_up) return xPortGetCoreID() != emu_core;
    return cur_cpu == 1;
}

static uint8_t gy_rd(uint16_t a)
{
    if (!is_audio_ctx()) {
        if (a < 0x6000) return rom_main[a];
        if (a >= 0x8000 && a <= 0x83FF) return cram[a & 0x3FF];
        if (a >= 0x8400 && a <= 0x87FF) return vram[a & 0x3FF];
        if (a >= 0x9000 && a <= 0x9FFF) return wram[a - 0x9000];
        if (a >= 0xA000 && a <= 0xA7FF) return shared_ram[a - 0xA000];
        if (a == 0xC000) return GYRUSS_DSW1;
        if (a == 0xC080) {                       // COIN / START
            // ⛔⛔ TOLTO il filtro `bt_is_connected()` (2026-08-26), dopo il
            // referto «non funziona il COIN della plancia». Quel filtro chiede
            // «c'e' un pad BLE APPAIATO?», ma quello che serve sapere qui e'
            // «l'input di cui dispongo e' valido?» — e con la plancia sul mobile
            // lo e' sempre. Senza pad appaiato azzerava TUTTO: COIN, START,
            // joystick e fuoco.
            // ⭐ Si notava solo il COIN perche' senza credito non si arriva mai
            // a provare gli altri, e in attract il joystick non muove niente:
            // il sintomo osservabile era per forza «non parte il gettone».
            // ⚠️ La ragione storica del filtro («senza pad `bt_get_buttons()`
            // puo' restituire 0xFF, tutti i tasti premuti») e' stata verificata
            // ALLA FONTE ed e' falsa col ponte V2 — il conto per intero sta in
            // `or_read_inputs()` di outrun.cpp, dove lo stesso filtro era gia'
            // stato tolto e confermato sul cabinato.
            const uint8_t k = bt_get_buttons();
            uint8_t r = 0xFF;
            if (k & B_COIN)  r &= (uint8_t)~0x01;
            if (k & B_START) r &= (uint8_t)~0x08;
            return r;
        }
        if (a == 0xC0A0) {                       // joystick + fuoco
            const uint8_t k = bt_get_buttons();  // idem sopra: niente filtro
            uint8_t r = 0xFF;
            if (k & B_LEFT)  r &= (uint8_t)~0x01;
            if (k & B_RIGHT) r &= (uint8_t)~0x02;
            if (k & B_UP)    r &= (uint8_t)~0x04;
            if (k & B_DOWN)  r &= (uint8_t)~0x08;
            // ⚠️ il fuoco solo a partita avviata: in attract il gioco lo legge
            //    come "insert coin" e la demo si interrompe di continuo.
            if ((k & B_FIRE) && game_started) r &= (uint8_t)~0x10;
            return r;
        }
        if (a == 0xC0C0) return 0xFF;
        if (a == 0xC0E0) return GYRUSS_DSW0;
        if (a == 0xC100) return GYRUSS_DSW2;
        return 0xFF;
    }
    // ---- Z80 audio
    if (a < 0x4000) return rom_audio[a];
    if (a >= 0x6000 && a <= 0x63FF) return aram[a - 0x6000];
    if (a == 0x8000) return sound_latch;
    return 0xFF;
}

static uint8_t gy_op(uint16_t a)
{
    if (!is_audio_ctx()) return (a < 0x6000) ? rom_main[a] : gy_rd(a);
    return (a < 0x4000) ? rom_audio[a] : gy_rd(a);
}

static void gy_wr(uint16_t a, uint8_t v)
{
    if (!is_audio_ctx()) {
        if (a >= 0x8000 && a <= 0x83FF) { cram[a & 0x3FF] = v; return; }
        if (a >= 0x8400 && a <= 0x87FF) {
            vram[a & 0x3FF] = v;
            if (!game_started && v != 0) game_started = 1;
            return;
        }
        if (a >= 0x9000 && a <= 0x9FFF) { wram[a - 0x9000] = v; return; }
        if (a >= 0xA000 && a <= 0xA7FF) { shared_ram[a - 0xA000] = v; return; }
        if (a == 0xC080) { sound_irq_pending = 1; return; }   // IRQ allo Z80 audio
        if (a == 0xC100) { sound_latch = v; return; }         // comando sonoro
        // LS259 a 0xC180-0xC187: un indirizzo per ogni bit Q.
        // Q0 = maschera NMI · Q5 = flip schermo (Q2/Q3 sono i contacolpi).
        if (a >= 0xC180 && a <= 0xC187) {
            const int bit = a & 7, bval = v & 1;
            if (bit == 0) nmi_enable = (uint8_t)bval;
            else if (bit == 5) flip_screen = (uint8_t)bval;
            return;
        }
        return;
    }
    if (a >= 0x6000 && a <= 0x63FF) aram[a - 0x6000] = v;
}

// Porte: 5 AY a passo 4 (addr/read/write), 0x14 IRQ all'8039, 0x18 comando drum.
static void gy_out(uint16_t port, uint8_t v)
{
    if (!is_audio_ctx()) return;
    const uint8_t p = port & 0xFF;
    if (p == 0x18) { soundlatch2 = v; return; }
    if (p == 0x14) { i8039_irq_pending = 1; return; }
    if (p > 0x12) return;
    const int chip = p / 4, func = p % 4;
    if (func == 0)      ay_address[chip] = v & 0x0F;
    else if (func == 2) soundregs[chip * 16 + ay_address[chip]] = v;
}

static uint8_t gy_in(uint16_t port)
{
    if (!is_audio_ctx()) return 0xFF;
    const uint8_t p = port & 0xFF;
    if (p > 0x12) return 0xFF;
    const int chip = p / 4, func = p % 4;
    if (func == 1) {
        const int reg = ay_address[chip];
        // AY3 registro 14 = porta A: il driver ci legge un valore di temporizzazione
        if (chip == 2 && reg == 14) {
            static const uint8_t tt[10] = { 0x00,0x01,0x02,0x03,0x04,0x09,0x0a,0x0b,0x0a,0x0d };
            return tt[(audio_cycle_approx / 1024) % 10];
        }
        return soundregs[chip * 16 + reg];
    }
    return 0xFF;
}

static const Z80Bus GY_Z80_BUS = { gy_rd, gy_wr, gy_in, gy_out, gy_op };

// ============================================================ video
// ⚠️ VRAM a colonne e monitor ruotato: l'indirizzo si costruisce come nel
//    driver (colonna invertita, poi 31-col), non per righe.
static void gy_blit_tile(int row, int col)
{
    const int vram_row = row - 2;
    const int vram_col = 29 - col;
    if (vram_row < 0 || vram_row >= 32 || vram_col < 0 || vram_col >= 32) return;

    const uint16_t addr = (uint16_t)((31 - vram_col) * 32 + vram_row);
    const uint8_t  code_raw   = tile_snap[VRAM_SZ + addr];   // VRAM nella seconda meta'
    const uint8_t  color_attr = tile_snap[addr];             // CRAM nella prima

    uint16_t code = (uint16_t)(((color_attr & 0x20) ? 256 : 0) + code_raw);
    if (code >= 512) code = 0;

    const uint8_t  group  = color_attr & 0x0F;
    const uint8_t  flip_x = (color_attr >> 6) & 1;
    const uint8_t  flip_y = (color_attr >> 7) & 1;
    const uint16_t *tile  = tilerom + (size_t)code * 8;
    const uint16_t *lc    = char_cmap[group];

    uint16_t *ptr = rt + 8 * col;
    for (int r = 0; r < 8; r++) {
        const uint16_t pix = tile[flip_y ? (7 - r) : r];
        if (flip_x) for (int c = 0; c < 8; c++) ptr[c] = lc[(pix >> ((7 - c) * 2)) & 3];
        else        for (int c = 0; c < 8; c++) ptr[c] = lc[(pix >> (c * 2)) & 3];
        ptr += GY_W;
    }
}

// Dopo la rotazione del monitor lo sprite e' 16 largo x 8 alto: la riga della
// ROM diventa la X sullo schermo e la colonna la Y.
static void gy_blit_sprite(int row, int idx)
{
    const GySprite *s = &sprites[idx];
    const int row_y0 = row * 8;
    if (s->y >= row_y0 + 8 || s->y + 8 <= row_y0) return;

    int code = s->code + (s->bank ? 256 : 0);
    if (code >= 512) code = 0;
    int variant = 0;
    if (s->flip_y) variant |= 1;          // ribaltamento delle righe = flip X sullo schermo
    if (s->flip_x) variant |= 2;          // ribaltamento dei pixel  = flip Y sullo schermo

    const uint16_t *lc = spr_cmap[s->color & 0x0F];
    const int c_start = (row_y0 > s->y) ? (row_y0 - s->y) : 0;
    const int c_end   = ((row_y0 + 8) < (s->y + 8)) ? (row_y0 + 8 - s->y) : 8;
    const int y_base  = s->y - row_y0;

    for (int r = 0; r < 16; r++) {
        const int sx = s->x + r;
        if (sx < 0 || sx >= GY_W) continue;
        const uint32_t rowdata = sprrom[((size_t)variant * 512 + code) * 16 + r];
        for (int c = c_start; c < c_end; c++) {
            const uint8_t px = (uint8_t)((rowdata >> (c * 4)) & 0x0F);
            if (px) rt[(y_base + c) * GY_W + sx] = lc[px];
        }
    }
}

// Barra verde del volume (COIN tenuto da solo = modalita' volume, vedi input_bt).
// ⚠️ NON DEVE LAMPEGGIARE, ed e' garantito dal PUNTO in cui si disegna: dentro
// `fb`, alla risoluzione nativa 224x256, come ULTIMA cosa del frame. Cosi' e' lo
// stesso passaggio che ha appena riempito `fb` a ridisegnarla, e passa per il PPA
// e il blit INSIEME al gioco: non puo' esistere un frame in cui il gioco c'e' e
// la barra no.
// ⛔ Disegnarla dopo la scala, direttamente sul pannello, la farebbe sparire e
//    riapparire a ogni blit: e' l'errore da non fare.
// ⚠️⚠️ QUI IN PIU' RISPETTO AGLI ALTRI GIOCHI: il PPA specchia in X (mirror_x,
//    vedi gy_scale). Il riempimento va quindi disegnato **da destra** dentro
//    `fb`, altrimenti a schermo il livello crescerebbe al contrario.
// ⚠️ Col pannello GIRATO questa versione non si usa: la banda nera sopra il
//    gioco passa da 4 a 120 px, quindi i soliti 4 px di margine dentro
//    l'immagine diventano ~130 px dal bordo dello SCHERMO e la barra sembra "in
//    mezzo" — e' il referto che l'utente ha dato su Raiden. Li' si scrive nella
//    banda: gy_vol_bar_pannello().
#if !GY_PANNELLO_GIRATO
static void gy_draw_vol_bar(void)
{
    if (!bt_vol_mode()) return;
    const int BW = 180, BH = 9, BX = (GY_W - BW) / 2, BY = 4;
    const int vfill = BW * bt_vol_pct() / 100;
    for (int y = 0; y < BH; y++) {
        uint16_t *row = fb + (size_t)(BY + y) * GY_W + BX;
        for (int x = 0; x < BW; x++) {
            const bool bordo = (y < 1 || y >= BH - 1 || x < 1 || x >= BW - 1);
            const int xs = BW - 1 - x;          // dov'e' questo pixel DOPO lo specchio
            row[x] = bordo ? 0xFFFF : (xs < vfill ? 0x07E0 : 0x2104);
        }
    }
}
#else
// ⛔⛔ COL PANNELLO GIRATO LA BARRA VA NELLA BANDA NERA, NON DENTRO IL GIOCO.
// Trascritta ALLA LETTERA da `ra_vol_bar_pannello()` di raiden.cpp, che e' la
// versione che gira sul cabinato: stesse misure (margine 16, spessore 24,
// lunghezza 525 = i 200 px degli altri giochi per la scala 2,625) e **stesso
// modo di scrivere**, cioe' dentro il framebuffer del pannello + msync.
// ⚠️ Si puo' fare perche' il pannello DSI ha UN SOLO framebuffer
//    (esp_lcd_jd9165.h: num_fbs = 1) e nessuno riscrive la banda: il blit del
//    gioco riguarda solo il suo rettangolo.
// ⚠️ Si ridisegna SOLO quando cambia il riempimento: altrimenti sarebbero 25 KB
//    di scritture e una msync per quadro per una barra ferma.
//
// GEOMETRIA: col monitor girato di 90 gradi in senso antiorario il giocatore
// vede il framebuffer ruotato — la sua riga in ALTO e' la COLONNA a fx massimo,
// e il suo asse orizzontale corre lungo fy. Quindi una barra orizzontale in alto
// sul display e' una striscia VERTICALE all'estremita' destra del framebuffer.
static void gy_vol_bar_pannello(void)
{
    static int ultimo = -2;                    // -1 = spenta, >= 0 = riempimento
    const bool acceso = bt_vol_mode();
    const int  fill   = acceso ? bt_vol_pct() : -1;
    if (fill == ultimo) return;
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
    uint16_t *buf = (uint16_t *)heap_caps_malloc((size_t)SPES * LUNG * 2, MALLOC_CAP_INTERNAL);
    if (!buf) buf = (uint16_t *)heap_caps_malloc((size_t)SPES * LUNG * 2, MALLOC_CAP_SPIRAM);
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

static void gy_render(void)
{
    // istantanea di CRAM+VRAM: la CPU continua a scrivere mentre si disegna
    memcpy(tile_snap, cram, CRAM_SZ);
    memcpy(tile_snap + CRAM_SZ, vram, VRAM_SZ);

    // lista sprite dalla RAM del sub (0x4040), come nel driver
    active_sprites = 0;
    const uint8_t *sr = &sub_ram[0x40];
    for (int offs = 0xBC; offs >= 0 && active_sprites < 64; offs -= 4) {
        GySprite *d = &sprites[active_sprites++];
        const int bx = sr[offs];                 // X nel bitmap non ruotato
        const int by = 241 - sr[offs + 3];       // Y nel bitmap non ruotato
        d->x     = (int16_t)(by - 16);           // ruotando, la Y diventa la X
        d->y     = (int16_t)(bx + 16);
        d->code  = (uint16_t)(((sr[offs + 2] & 0x20) << 2) | (sr[offs + 1] >> 1));
        d->color = sr[offs + 2] & 0x0F;
        d->flip_x = (uint8_t)((~sr[offs + 2] >> 6) & 1);
        d->flip_y = (uint8_t)((sr[offs + 2] >> 7) & 1);
        d->bank   = sr[offs + 1] & 1;
    }

    memset(fb, 0, fb_sz);
    for (int row = 2; row < 34; row++) {         // 32 righe di tile = 256 px
        rt = fb + (size_t)(row - 2) * 8 * GY_W;
        for (int col = 0; col < 28; col++) gy_blit_tile(row, col);
        for (int s = 0; s < active_sprites; s++) gy_blit_sprite(row, s);
    }
#if !GY_PANNELLO_GIRATO
    gy_draw_vol_bar();                           // sopra a tutto, ultima cosa in fb
#endif
}

// ============================================================ scala e blit
static void gy_scale(void)
{
#if GY_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        // ⚠️ struct SEMPRE azzerata: con rotation_angle non inizializzato il
        //    driver fa abort() invece di tornare errore.
        ppa_srm_oper_config_t op = {};
        op.in.buffer          = fb;
        op.in.pic_w           = GY_W; op.in.pic_h   = GY_H;
        op.in.block_w         = GY_W; op.in.block_h = GY_H;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        op.out.buffer         = gamebuf;
        op.out.buffer_size    = gb_sz;
        op.out.pic_w          = GW;   op.out.pic_h = GH;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = GY_ROT_PPA;
        // ⭐⭐ SPECCHIO, e non e' un capriccio: in SPINNERINO `render_row` non
        //    ruota, TRASPONE (fb_x = gfb_y, fb_y = gfb_x), e una trasposizione
        //    equivale a rotazione + specchio. Quindi il framebuffer nativo e'
        //    speculare rispetto all'immagine giusta: verificato sul PC, senza lo
        //    specchio il titolo si legge "SSURYG". Il PPA lo fa in hardware.
        // ⛔ QUALE asse dipende dalla rotazione, perche' il TRM (§35.5.3.1) dice
        //    che lo specchio si applica DOPO la rotazione, cioe' sull'USCITA:
        //    senza rotazione e' l'asse X, con 90/270 gli assi si scambiano ed e'
        //    l'asse Y. La scala invece viene PRIMA della rotazione, quindi i
        //    suoi fattori restano sempre nel verso del GIOCO e con la rotazione
        //    vanno INCROCIATI.
#if GY_PANNELLO_GIRATO
        op.mirror_y           = true;
        op.scale_x            = (float)GH / (float)GY_W;    // 588/224 = 2,625
        op.scale_y            = (float)GW / (float)GY_H;    // 784/256 = 3,0625
#else
        op.mirror_x           = true;
        op.scale_x            = (float)GW / (float)GY_W;    // 2,0
        op.scale_y            = (float)GH / (float)GY_H;    // 2,3125
#endif
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) { scaled_by_ppa = true; return; }
        ppa_ok = false;
    }
#endif
    // riserva software: senza, un solo fallimento del PPA congelerebbe lo schermo
    // ⚠️ DEVE fare la stessa trasformazione del PPA — specchio compreso. La
    //    geometria e' scritta in due posti e cambiarne uno solo da' un difetto
    //    che si vede SOLO quando il PPA fallisce, cioe' quasi mai e mesi dopo.
#if GY_PANNELLO_GIRATO
    // rotazione ORARIA di 90 + specchio: pannello(fx,fy) = fb(x = 223 - fy*,
    //                                                        y = 255 - fx*)
    // ⚠️ si legge una COLONNA di fb per ogni riga di uscita: e' molto piu' lento
    //    del PPA, ed e' un ripiego, non un'alternativa.
    {
        const uint32_t xstep = ((uint32_t)GY_W << 16) / GH;   // riga uscita -> x gioco
        const uint32_t ystep = ((uint32_t)GY_H << 16) / GW;   // col. uscita -> y gioco
        for (int dy = 0; dy < GH; dy++) {
            const uint32_t gx = (uint32_t)(GY_W - 1) - ((((uint32_t)dy * xstep)) >> 16);
            uint16_t *dst = gamebuf + (size_t)dy * GW;
            uint32_t uy = 0;
            for (int dx = 0; dx < GW; dx++) {
                const uint32_t gy = (uint32_t)(GY_H - 1) - (uy >> 16);
                dst[dx] = fb[(size_t)gy * GY_W + gx];
                uy += ystep;
            }
        }
    }
#if GY_HAS_PPA
    scaled_by_ppa = false;
#endif
    return;
#endif
    static uint16_t *colmap = nullptr;
    if (!colmap) {
        colmap = (uint16_t *)heap_caps_malloc(GW * sizeof(uint16_t), MALLOC_CAP_INTERNAL);
        if (!colmap) return;
        for (int x = 0; x < GW; x++) {
            int sx = x / 2;
            if (sx >= GY_W) sx = GY_W - 1;
            colmap[x] = (uint16_t)(GY_W - 1 - sx);   // ⭐ stesso specchio del PPA
        }
    }
    for (int y = 0; y < GH; y++) {
        int sy = (y * 16) / 37;
        if (sy >= GY_H) sy = GY_H - 1;
        const uint16_t *src = fb + (size_t)sy * GY_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        for (int x = 0; x < GW; x++) dst[x] = src[colmap[x]];
    }
#if GY_HAS_PPA
    scaled_by_ppa = false;
#endif
}

static void gy_flush(void)
{
    // ⚠️ il writeback serve SOLO se a riempire gamebuf e' stata la CPU: farlo
    //    dopo il PPA (che scrive in DMA) cancellerebbe il frame appena scalato.
#if GY_HAS_PPA
    if (!scaled_by_ppa)
#endif
        esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(GY_OX, GY_OY, GY_OX + GW, GY_OY + GH, gamebuf);
}

// ============================================================ AUDIO (fase 3)
// Cinque AY-3-8910 pilotati dallo Z80 sonoro, piu' i DRUM dell'i8039 che scrive
// il suo DAC sulla porta P1. Il generatore AY e il mix sono quelli di SPINNERINO
// (audio.cpp), dove il gioco suona gia' bene: i numeri qui sotto sono TARATI,
// non scelti a occhio — vedi la memoria del progetto.
//   AY_INC  = passo del contatore = PITCH di tutti gli AY insieme (9 = originale;
//             alzarlo rende i suoni piu' acuti, NON piu' veloci)
//   AY_VOL  = 4 per non far clippare la somma di 15 canali
//   DRUM_*  = l'8039 fa 18 istruzioni per ogni campione a 32 kHz, volume x3
// ⚠️ La VELOCITA' di musica ed effetti non si regola qui: la scandisce l'IRQ che
//    il gioco manda allo Z80 sonoro una volta per frame, quindi dipende da
//    GY_SPEED_NUM. Provato e scartato su SPINNERINO: cambiare il passo dello
//    Z80 sonoro o mandargli IRQ extra non ha effetto.
#include "audio_pce.h"

#define AUD_RATE    32000
#define AUD_CHUNK   64                    // 2 ms per blocco
#define AY_N        5
#define AY_INC      9
#define AY_VOL      4
#define DRUM_VOL    3
#define DRUM_STEPS  18
// ⭐ GUADAGNO MISURATO, non messo a occhio (harness `mk_gyrsnd.py`, 15 s fra
//    attract e partita): il mix grezzo dei 5 AY picca a **472** su 32767, cioe'
//    -36,8 dBFS = inudibile — lo stesso "volume bassissimo" gia' visto altrove.
//    Scala provata sullo stesso materiale: x8 -18,8 dB · x16 -12,7 · **x32 -6,7**
//    · x64 -0,7, sempre **zero campioni clippati**. Preso 32: lascia 2,2x di
//    margine prima del clamp (il massimo TEORICO e' 1281, cioe' clamp oltre
//    1024), mentre 64 non ne lascerebbe per le scene piu' dense.
#define AUD_GAIN    32
// ⭐⭐ IL TEMPO DELLA MUSICA E' LA VELOCITA' DELLO Z80 SONORO, e va in CICLI.
//    Misurato sull'harness: il gioco consegna appena **0,9 IRQ al secondo** allo
//    Z80 sonoro (14 in 15 s), quindi la sequenza NON e' scandita dagli interrupt
//    ma dal **polling del registro 14 dell'AY3** (gy_in), che in MAME vale
//    `total_cycles() / 1024 % 10`. Di conseguenza il tempo dipende SOLO da
//    quanto in fretta gira questa CPU.
// ⛔ Prima si contavano ISTRUZIONI, con la taratura ereditata da SPINNERINO
//    (699.000 StepZ80/s): su un clock di 3,579545 MHz vorrebbe dire **5,12 cicli
//    per istruzione**, mentre la media vera dello Z80 e' ~10,5 → la CPU sonora
//    andava a **~2x** e la musica con lei.
// ✅ Ora si usa ExecZ80 a CICLI VERI, come fa ghouls.cpp, e `audio_cycle_approx`
//    conta cicli veri: cosi' il registro 14 coincide con quello di MAME.
#define SND_Z80_HZ  3579545
#define Z80_CYC_PER_SAMPLE_FP ((uint32_t)(((uint64_t)SND_Z80_HZ << 16) / AUD_RATE))

static uint16_t ay_period[AY_N][4];
static uint8_t  ay_ena[AY_N][3], ay_lvl[AY_N][3];
static int16_t  ay_toggle[AY_N][3];
static int32_t  ay_cnt[AY_N][4];
static uint32_t ay_rng[AY_N];
static int16_t *aud_out = nullptr;

// I registri si rileggono una volta per blocco (2 ms), non per campione.
static void gy_ay_latch(void)
{
    for (int ay = 0; ay < AY_N; ay++) {
        const uint8_t *r = &soundregs[16 * ay];
        for (int c = 0; c < 3; c++) {
            ay_period[ay][c] = (uint16_t)(r[2 * c] + 256 * (r[2 * c + 1] & 15));
            // il registro 7 e' a logica NEGATA: 0 = abilitato. Bit 0-2 tono,
            // bit 3-5 rumore; l'XOR con 3 rimette la logica dritta.
            ay_ena[ay][c] = (uint8_t)((((r[7] >> c) & 1) | ((r[7] >> (c + 2)) & 2)) ^ 3);
            const uint8_t v = r[8 + c];
            ay_lvl[ay][c] = (uint8_t)((v & 0x10) ? 15 : (v & 0x0F));
        }
        ay_period[ay][3] = (uint16_t)(r[6] & 0x1F);      // rumore
    }
}

static inline int gy_ay_sample(void)
{
    int value = 0;
    for (int ay = 0; ay < AY_N; ay++) {
        if (ay_period[ay][3]) {                          // generatore di rumore
            ay_cnt[ay][3] += AY_INC;
            if (ay_cnt[ay][3] > (int32_t)ay_period[ay][3]) {
                ay_cnt[ay][3] -= ay_period[ay][3];
                ay_rng[ay] ^= (((ay_rng[ay] & 1) ^ ((ay_rng[ay] >> 3) & 1)) << 17);
                ay_rng[ay] >>= 1;
            }
        }
        for (int c = 0; c < 3; c++) {
            if ((ay_period[ay][c] || (ay_ena[ay][c] & 2)) && ay_lvl[ay][c] && ay_ena[ay][c]) {
                short bit = 1;
                if (ay_ena[ay][c] & 1) bit &= (ay_toggle[ay][c] > 0) ? 1 : 0;
                if (ay_ena[ay][c] & 2) bit &= (ay_rng[ay] & 1) ? 1 : 0;
                if (bit == 0) bit = -1;
                value += AY_VOL * bit * ay_lvl[ay][c];
                ay_cnt[ay][c] += AY_INC;
                if (ay_cnt[ay][c] > (int32_t)ay_period[ay][c]) {
                    ay_cnt[ay][c] -= ay_period[ay][c];
                    ay_toggle[ay][c] = (int16_t)-ay_toggle[ay][c];
                }
            }
        }
    }
    // DRUM: il DAC dell'8039 sta a 128 a riposo. Un passa-alto (media lenta
    // sottratta) toglie quell'offset: senza, resta un "pop" e una distorsione
    // costante sul mix.
    static int dc = 0;
    const int s = (int)i8039_dac - 128;
    dc += (s - dc) >> 7;
    value += (s - dc) * DRUM_VOL;
    return value;
}

static void gy_audio_task(void *arg)
{
    (void)arg;
    audio_pce_begin();
    uint32_t acc = 0;
    for (;;) {
        gy_ay_latch();
        for (int i = 0; i < AUD_CHUNK; i++) {
            // 1) lo Z80 sonoro avanza del tempo di un campione
            acc += Z80_CYC_PER_SAMPLE_FP;
            const int cyc = (int)(acc >> 16);
            acc &= 0xFFFF;
            ExecZ80(&cpu_snd, cyc);
            if (sound_irq_pending && (cpu_snd.IFF & IFF_1)) {
                IntZ80(&cpu_snd, INT_RST38);
                sound_irq_pending = 0;
            }
            // ⭐ base dei tempi del programma sonoro: CICLI VERI, come
            //    `total_cycles()` in MAME. (Prima era `+= 8` per campione, cioe'
            //    21,8 volte troppo lento: la sequenza non avanzava e la musica
            //    ripartiva da capo. Poi `+= 8 * nstep`, che pero' ereditava i
            //    699.000 passi/s di SPINNERINO ed era ~1,6x troppo veloce.)
            audio_cycle_approx += cyc;
            // 2) l'8039 dei drum, steppato PER CAMPIONE: a raffiche produceva
            //    crackle, cosi' il DAC viene campionato a intervalli regolari.
            if (i8039_irq_pending) { i8039_cpu.notINT = false; i8039_irq_pending = 0; }
            for (int k = 0; k < DRUM_STEPS; k++) i8048_step(&i8039_cpu);
            // 3) il campione, portato a livello udibile (vedi AUD_GAIN)
            int v = gy_ay_sample() * AUD_GAIN;
            if (v >  32767) v =  32767;
            if (v < -32768) v = -32768;
            aud_out[i * 2] = aud_out[i * 2 + 1] = (int16_t)v;
        }
        // la write BLOCCA finche' il DMA non ha consumato: e' il nostro orologio
        audio_pce_write(aud_out, AUD_CHUNK);
    }
}

// ============================================================ esecuzione
// Un frame di gioco: il main e il sub si alternano a fette fini (20 istruzioni
// Z80 ogni 10 del 6809, come nel sorgente di partenza), poi arrivano gli
// interrupt di vblank. Il contatore di scanline che il sub legge a 0x0000
// avanza durante il frame.
static void gy_run_game_frame(void)
{
    cur_cpu = 0;
    scanline_counter = 0;
    int sc_acc = 0;
    for (int i = 0; i < 500; i++) {
        for (int k = 0; k < 20; k++) StepZ80(&cpu_main);
        for (int k = 0; k < 10; k++) m6809_step(&sub_cpu);
        sc_acc += 256;
        if (sc_acc >= 500) { sc_acc -= 500; scanline_counter++; }
    }
    if (nmi_enable)   IntZ80(&cpu_main, INT_NMI);
    if (sub_irq_mask) m6809_irq(&sub_cpu);
}

// ============================================================ caricamento SD
// I CRC li stampa romconv_gyruss.py. Non e' pignoleria: una copia troncata sulla
// SD darebbe sprite mancanti o schermo nero senza alcun avviso, ed e' successo.
static uint32_t gy_crc32(const uint8_t *p, size_t n)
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

static void gy_text_direct(int x, int y, const char *s, uint16_t fg, int SC)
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

static void gy_fatal(const char *msg)
{
    lcd.clear_fb_black();
    gy_text_direct(40, 240, TR("GYRUSS: ERRORE", "GYRUSS: ERROR"), 0xF800, 4);
    gy_text_direct(40, 300, msg, 0xFFFF, 2);
    gy_text_direct(40, 360, TR("FIRE o START per tornare al menu", "FIRE or START to go back to menu"), 0x8C51, 2);
    uint8_t prev = bt_get_buttons();
    for (;;) {
        const uint8_t b = bt_get_buttons(), e = b & ~prev; prev = b;
        if (e & (B_FIRE | B_START)) break;
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    esp_restart();
}

static bool gy_load(char *err, size_t n)
{
    if (!sd_mount_ready()) { snprintf(err, n, TR("SD non montata", "SD not mounted")); return false; }
    struct { const char *p; void *d; size_t len; uint32_t crc; } F[] = {
        { "/sdcard/gyruss/main.bin",    rom_main,  ROM_MAIN_SZ, 0x996C8C22 },
        { "/sdcard/gyruss/sub_raw.bin", sub_raw,   ROM_SUB_SZ,  0x822BF27E },
        { "/sdcard/gyruss/sub_dec.bin", sub_dec,   ROM_SUB_SZ,  0x5D0194EF },
        { "/sdcard/gyruss/audio.bin",   rom_audio, ROM_AUD_SZ,  0x7464475E },
        { "/sdcard/gyruss/i8039.bin",   rom_8039,  ROM_8039_SZ, 0x3F9B5DEA },
        { "/sdcard/gyruss/tiles.bin",   tilerom,   TILEROM_SZ,  0xA39821B2 },
        { "/sdcard/gyruss/sprites.bin", sprrom,    SPRROM_SZ,   0xAA4223DF },
        { "/sdcard/gyruss/colors.bin",  colors,    COLORS_N * 2, 0xFE9C85F1 },
    };
    for (unsigned i = 0; i < sizeof(F) / sizeof(F[0]); i++) {
        if (sd_read_exact(F[i].p, F[i].d, F[i].len) != F[i].len) {
            snprintf(err, n, TR("lettura fallita: %s", "read failed: %s"), F[i].p + 15);
            return false;
        }
        const uint32_t c = gy_crc32((const uint8_t *)F[i].d, F[i].len);
        if (c != F[i].crc) {
            snprintf(err, n, TR("%s: CRC %08lX invece di %08lX", "%s: CRC %08lX instead of %08lX"),
                     F[i].p + 15, (unsigned long)c, (unsigned long)F[i].crc);
            return false;
        }
    }
    return true;
}

static bool gy_alloc(char *err, size_t n)
{
    // `decltype` invece di un cast fisso: alcuni di questi puntatori sono a
    // ARRAY (es. uint16_t (*)[4]) e un `(tipo *)` non basterebbe.
    #define GY_GET(p, tipo, sz, cap) do { \
        void *_q = heap_caps_malloc((sz), (cap)); \
        if (!_q) { snprintf(err, n, "%s%s", TR("memoria esaurita: ", "out of memory: "), #p); return false; } \
        memset(_q, 0, (sz)); p = (decltype(p))_q; } while (0)
    // le ROM di CPU sono piccole e caldissime (fetch a ogni istruzione): interne
    GY_GET(rom_main,  uint8_t,  ROM_MAIN_SZ, MALLOC_CAP_INTERNAL);
    GY_GET(sub_raw,   uint8_t,  ROM_SUB_SZ,  MALLOC_CAP_INTERNAL);
    GY_GET(sub_dec,   uint8_t,  ROM_SUB_SZ,  MALLOC_CAP_INTERNAL);
    GY_GET(rom_audio, uint8_t,  ROM_AUD_SZ,  MALLOC_CAP_INTERNAL);
    GY_GET(rom_8039,  uint8_t,  ROM_8039_SZ, MALLOC_CAP_INTERNAL);
    GY_GET(tilerom,   uint16_t, TILEROM_SZ,  MALLOC_CAP_INTERNAL);
    GY_GET(colors,    uint16_t, COLORS_N * 2, MALLOC_CAP_INTERNAL);
    // gli sprite sono 128 KB e si leggono a righe intere: PSRAM
    GY_GET(sprrom,    uint32_t, SPRROM_SZ,   MALLOC_CAP_SPIRAM);
    // RAM del gioco e strutture di lavoro: interne (piccole e caldissime), ma
    // allocate ORA e non come .bss, cosi' non pesano sugli altri giochi.
    GY_GET(cram,      uint8_t,  CRAM_SZ,             MALLOC_CAP_INTERNAL);
    GY_GET(vram,      uint8_t,  VRAM_SZ,             MALLOC_CAP_INTERNAL);
    GY_GET(sub_ram,   uint8_t,  SUBRAM_SZ,           MALLOC_CAP_INTERNAL);
    GY_GET(shared_ram,uint8_t,  SHARED_SZ,           MALLOC_CAP_INTERNAL);
    GY_GET(tile_snap, uint8_t,  CRAM_SZ + VRAM_SZ,   MALLOC_CAP_INTERNAL);
    GY_GET(char_cmap, uint16_t, 16 * 4 * 2,          MALLOC_CAP_INTERNAL);
    GY_GET(spr_cmap,  uint16_t, 16 * 16 * 2,         MALLOC_CAP_INTERNAL);
    GY_GET(sprites,   GySprite, 64 * sizeof(GySprite), MALLOC_CAP_INTERNAL);
    #undef GY_GET
    return true;
}

// ============================================================ avvio
static void gy_init_colors(void)
{
    // de-swap: gli header sono byte-swapped per il TFT SPI di SPINNERINO
    #define UNSWAP(v) (uint16_t)((((v) & 0xFF) << 8) | (((v) >> 8) & 0xFF))
    for (int g = 0; g < 16; g++) {
        for (int i = 0; i < 4; i++)  char_cmap[g][i] = UNSWAP(COL_CHAR[g * 4 + i]);
        for (int i = 0; i < 16; i++) spr_cmap[g][i]  = UNSWAP(COL_SPRITE[g * 16 + i]);
    }
    #undef UNSWAP
}

static void gy_reset(void)
{
    memset(cram, 0, CRAM_SZ);        memset(vram, 0, VRAM_SZ);
    memset(wram, 0, WRAM_SZ);        memset(aram, 0, ARAM_SZ);
    memset(sub_ram, 0, SUBRAM_SZ);
    memset(shared_ram, 0, SHARED_SZ);
    memset(ay_address, 0, sizeof(ay_address));
    memset(soundregs, 0, sizeof(soundregs));
    nmi_enable = 0; sub_irq_mask = 1; flip_screen = 0;
    scanline_counter = 0; game_started = 0;
    sound_latch = 0; sound_irq_pending = 0;
    soundlatch2 = 0; i8039_dac = 128; i8039_irq_pending = 0;
    audio_cycle_approx = 0;

    // stato dei 5 AY: il toggle parte a +1 (a 0 l'onda non alternerebbe) e il
    // registro a scorrimento del rumore non puo' partire da zero.
    memset(ay_period, 0, sizeof(ay_period));
    memset(ay_ena, 0, sizeof(ay_ena));
    memset(ay_lvl, 0, sizeof(ay_lvl));
    memset(ay_cnt, 0, sizeof(ay_cnt));
    for (int a = 0; a < AY_N; a++) {
        ay_rng[a] = 0x1FFFF;
        for (int c = 0; c < 3; c++) ay_toggle[a][c] = 1;
    }

    z80_bus_set(&GY_Z80_BUS);
    m6809_bus_set(&GY_M6809_BUS);

    cur_cpu = 0; ResetZ80(&cpu_main);
    cur_cpu = 1; ResetZ80(&cpu_snd);
    cur_cpu = 0;
    m6809_reset(&sub_cpu);
    // ⚠️ PRIMA di i8048_reset: senza la registrazione il core userebbe gli stub
    // inerti di i8048_bus.cpp e i drum resterebbero muti (le callback non sono
    // piu' globali, vedi il blocco i8039 piu' in alto).
    i8048_bus_set(&GY_I8048_BUS);
    i8048_reset(&i8039_cpu);
}

static void gy_task(void *arg)
{
    (void)arg;
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)GY_W * GY_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    // il framebuffer nativo (112 KB) si tocca pixel per pixel: RAM interna se c'e'
    const size_t free_int_kb = heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024;
    if (free_int_kb > fb_sz / 1024 + 80)
        fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    wram = (uint8_t *)heap_caps_malloc(WRAM_SZ, MALLOC_CAP_INTERNAL);
    aram = (uint8_t *)heap_caps_malloc(ARAM_SZ, MALLOC_CAP_INTERNAL);
    if (!fb || !gamebuf || !wram || !aram) esp_restart();
    memset(fb, 0, fb_sz); memset(gamebuf, 0, gb_sz);

    lcd.clear_fb_black();
    // scritta di caricamento unica per tutti i giochi ARCADE, centrata:
    // "LOADING...SD" = 12 caratteri x 8 px x scala 6 = 576 px di larghezza
    gy_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                   TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    // ROM e grafica dalla microSD (197 KB), con i CRC verificati
    char err[96] = { 0 };
    if (!gy_alloc(err, sizeof(err))) gy_fatal(err);
    if (!gy_load(err, sizeof(err)))  gy_fatal(err);
    lcd.clear_fb_black();

#if GY_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
#endif

    gy_init_colors();
    gy_reset();
    bt_input_begin();

    // AUDIO sul core 0 (l'emulazione sta sul core 1). Da qui in poi le due CPU
    // Z80 girano DAVVERO in parallelo: il contesto si riconosce dal core.
    aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (aud_out) {
        emu_core = xPortGetCoreID();
        audio_task_up = true;
        xTaskCreatePinnedToCore(gy_audio_task, "gy_audio", 8192, nullptr, 5, nullptr, 0);
    }

    unsigned speed_acc = 0;
    int64_t start_held_since = 0;

    for (;;) {
        const int64_t t0 = esp_timer_get_time();

        // quanti frame di GIOCO in questo frame video (manopola NUM/DEN)
        speed_acc += GY_SPEED_NUM;
        while (speed_acc >= GY_SPEED_DEN) { speed_acc -= GY_SPEED_DEN; gy_run_game_frame(); }

        gy_render();
        gy_scale();
        gy_flush();
#if GY_PANNELLO_GIRATO
        // ⭐ DOPO il blit: la barra sta nella banda nera, fuori dal rettangolo
        //    che il blit riscrive (vedi gy_vol_bar_pannello).
        gy_vol_bar_pannello();
#endif

        if (bt_get_buttons() & B_START) {
            if (!start_held_since) start_held_since = esp_timer_get_time();
            else if (esp_timer_get_time() - start_held_since >= 3000000) break;
        } else start_held_since = 0;

        // ⚠️ un respiro a OGNI frame: se l'emulazione sfora il tempo di frame,
        //    senza yield il task non cede mai la CPU e scatta il watchdog.
        const int64_t due = t0 + FRAME_US;
        const int64_t left = due - esp_timer_get_time();
        if (left > 2000) vTaskDelay(pdMS_TO_TICKS((left - 1000) / 1000));
        else             vTaskDelay(1);
        while (esp_timer_get_time() < due) { /* rifinitura */ }
    }

    lcd.clear_fb_black();
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

void gyruss_start(void)
{
    xTaskCreatePinnedToCore(gy_task, "gyruss", 16384, nullptr, 5, nullptr, 1);
}

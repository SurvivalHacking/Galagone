// ============================================================================
// supercobra.cpp — SUPER COBRA (Konami, 1981) sul CABINATONE.
//
// ⭐⭐ NON E' UN PORTING NUOVO: e' la **trascrizione** di quello che gira su
// SPINNERINO PLUS. La', pero', il codice sta in DUE file — la classe base
// `machines/scramble/scramble.cpp` (hardware Konami Scramble: stelle, spari,
// PPI, AY, ciclo del quadro) e la derivata `machines/supercobra/supercobra.cpp`
// (mappa di memoria diversa, protezione propria, grafica propria). Qui sono
// APPIATTITI in un modulo solo, come tutti gli altri giochi di questa console,
// tenendo di ciascuno esattamente cio' che supercobra usava davvero
// ([[feedback_porta_non_riprogettare]]).
// ⚠️ Di `scramble.cpp` NON e' stato portato il blocco dell'8255 «vero»
// (`read_ppi0`/`write_ppi1`/`ppi_port_read`...): la derivata sovrascrive
// `rd/wrZ80` e gestisce le due PPI a mano, quindi quel codice non veniva
// eseguito. Portarlo sarebbe stato copiare codice morto.
//
// L'hardware (MAME `src/mame/galaxian/galaxian.cpp`, letto alla fonte):
//   GAME( 1981, scobra, 0, scobra, scobra, galaxian_state, init_scobra,
//         ROT90, "Konami", "Super Cobra", MACHINE_SUPPORTS_SAVE )
//   void galaxian_state::scobra(machine_config &config) {
//       scramble_base(config);
//       m_maincpu->set_addrmap(AS_PROGRAM, &galaxian_state::scobra_map);
//   }
//   scramble_base  = konami_base + konami_sound_2x_ay8910
//   da galaxian_base(): Z80(config, m_maincpu, GALAXIAN_PIXEL_CLOCK/3/2); // 3,072 MHz
//                       screen.set_raw(GALAXIAN_PIXEL_CLOCK, 384*3, 0*3, 256*3,
//                                      264, 16, 224+16);
//   da konami_sound_2x_ay8910(): Z80 sonoro e **DUE AY-3-8910**, tutt'e tre a
//                       KONAMI_SOUND_CLOCK/8 = 14.318181/8 = **1.789.773 Hz**.
//   e `init_scobra()` NON decodifica niente (a differenza di `init_frogger`,
//   che scambia D0/D1 su suono e grafica): le ROM si usano come stanno.
//
// ⛔ Le differenze rispetto al sorgente sono SOLO quelle che l'ambiente impone,
//    e sono SEI, tutte dichiarate:
//    1) ⛔⛔ **COLORI**: la tavolozza di SPINNERINO e' **byte-swapped** per il
//       suo display SPI; il pannello DSI vuole i valori NATIVI. Li produce
//       `romconv_supercobra.py`, che prova lo scambio come UNICA differenza (in
//       piu' rimette i pesi dei resistori del MAME di OGGI). Vale anche per i
//       colori delle STELLE, che il sorgente calcola a mano con una
//       `rgb_to_swapped565`: qui la funzione e' NATIVA.
//    2) **GEOMETRIA**: niente trasposizione software (la fa il PPA), e la
//       finestra visibile si RITAGLIA — vedi il blocco «geometria»;
//    3) **AUDIO**: due AY-3-8910 **VERE** (quelle di Frogger / Bomb Jack /
//       MotoRace, col passo del tono /16) al posto dell'approssimazione
//       generica di SPINNERINO, col clock preso dal driver;
//    4) **DATI DALLA SD** invece che da header PROGMEM;
//    5) INPUT: `bt_get_buttons()` al posto di `input->buttons_get()`, e i due
//       pulsanti SEPARATI — vedi `sc_rd`;
//    6) il colore dello SFONDO BLU, scritto a 16 bit invece che con una
//       `memset` di byte — vedi `sc_render_strip`.
//
// ⚠️ TRE divergenze del sorgente rispetto a MAME sono state TRASCRITTE COSI'
//    COM'ERANO, perche' e' codice che gira e che l'utente ha gia' accettato sul
//    cabinato SPINNERINO. Sono scritte qui perche' se un domani qualcosa non
//    torna, questi sono i primi posti da guardare — non perche' vadano corrette
//    di nascosto ([[feedback_adattare_il_ritmo_non_le_costanti]], corollario
//    «prima di correggerli va chiesto all'utente»):
//      a) il colore degli SPARI. MAME `scramble_draw_bullet()` li disegna
//         **tutti gialli** e lunghi 2 pixel; il sorgente ne fa quadratini 2x2
//         bianchi tranne l'ottavo, che e' giallo (cioe' la regola di GALAXIAN,
//         non quella di Scramble).
//      b) la scala delle STELLE: `{0, 150, 200, 255}` contro il
//         `{0, 194, 214, 255}` che si ricava da `galaxian_palette()` con
//         RGB_MAXIMUM = 224. Le stelle escono un po' piu' scure.
//      c) l'IRQ alla CPU sonora scatta sul fronte di SALITA del bit 3 di
//         $A001; MAME (`konami_sound_control_w`) usa quello di DISCESA. E' un
//         impulso: cambia mezzo periodo, non il numero di interrupt.
// ============================================================================
// ⚡⚡ L'IDE compila a -Os e qui dentro ci sono DUE interpreti Z80 (6.250 + 3.750
// istruzioni per quadro) e tre blitter per pixel che riempiono 224x288 punti a
// ogni quadro ([[m68k_ottimizzazioni_cabinatone]] punto 2).
#pragma GCC optimize("O2")

#include <Arduino.h>
#include "lingua.h"   // TR(): scritta di caricamento in italiano / inglese
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_cache.h"
#if __has_include("driver/ppa.h")
  #include "driver/ppa.h"
  #define SC_HAS_PPA 1
#else
  #define SC_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "audio_pce.h"
#include "sd_rom.h"
#include "supercobra.h"

extern "C" {
#include "cpus/z80/Z80.h"
}
#include "z80_bus.h"

#include "machines/supercobra/supercobra_dipswitches.h"
#include "machines/supercobra/tileaddr_sc.h"      // tileaddr[36][28]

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
// ⭐ E' la STESSA di FROGGER, e non perche' «e' un altro verticale»
// ([[feedback_costante_del_primo_caso]], corollario MotoRace): e' proprio lo
// stesso chip video, la stessa `set_raw()` e lo stesso buffer galagino a 36
// righe di tile. Il conto e' rifatto qui sotto perche' si legga senza aprire
// frogger.cpp, non perche' sia stato copiato a occhio.
//
// L'ADB dichiara «768x224 R90». **768 non sono pixel**: l'orologio del pennello
// fa TRE punti per ogni pixel visibile (`GALAXIAN_XSCALE = 3`), e la fonte dice
//     screen.set_raw(PIXEL_CLOCK, 384*3, 0*3, 256*3, 264, 16, 224+16);
// cioe' X visibile 0..255 e Y visibile 16..239 -> **256x224**, ROT90 ->
// **224x256**. Preso alla lettera, il 768 darebbe una scala sbagliata di 3.
//
// ⭐ Il buffer del porting e' pero' **224x288**: galagino usa lo schema a **36
// righe logiche** (`tileaddr[36][28]`, 36 x 8 = 288) e i suoi blitter scartano
// le righe 0, 1, 34 e 35. Restano 32 righe = **256 pixel**, dalla 16 alla 271.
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
#define SC_W    224              // larghezza del buffer nativo (gia' verticale)
#define SC_H    288              // altezza del buffer: 36 righe di tile
#define SC_ROWS 36
#define SC_COLS 28
#define SC_VIS_Y0 16             // prima riga VISIBILE dentro il buffer
#define SC_VIS_H  256            // righe visibili (32 righe di tile)

// ⛔ Lo sfondo BLU delle sezioni dopo il primo livello (porta $A803). Il
// sorgente fa `memset(rt, 8, ...)`, che riempie **tutti e due i byte** e
// produce 0x0808 — un blu con un pizzico di rosso; il commento originale lo
// ammette («using 8 in fact adds a tiny fraction of red as well»). MAME dice
// il valore giusto: `scramble_draw_background()` -> `rgb_t(0, 0, 0x56)`, che in
// RGB565 e' **0x000A**. Si scrive quello, a 16 bit. Stessa correzione gia'
// fatta su FROGGER (li' era 0x0008).
#define SC_BG_BLU 0x000A

#define SC_PANNELLO_GIRATO 1
#if SC_PANNELLO_GIRATO
  #define SC_ROT_PPA PPA_SRM_ROTATION_ANGLE_270
  #define GW    784                     // 256 x 3,0625 (49/16) — asse X del gioco
  #define GH    588                     // 224 x 2,625  (42/16) — asse Y del gioco
#else
  #define SC_ROT_PPA PPA_SRM_ROTATION_ANGLE_0
  #define GW    448                     // 224 x 2,0
  #define GH    512                     // 256 x 2,0
#endif
#define SC_OX ((LCD_H_RES - GW) / 2)
#define SC_OY ((LCD_V_RES - GH) / 2)

#define FRAME_US 16667                  // 60 Hz

// ⚠️ 1250 giri x (5 passi CPU principale + 3 passi CPU sonora) = `INST_PER_FRAME`
// del sorgente (300000/60/4) con la ripartizione di `scramble::run_frame`. E'
// un numero gia' pagato dal collaudo: NON si tocca. Il commento del sorgente
// dice anche perche' 5/3 e non 4/2 («give a much closer pace on ESP32»), ed e'
// lo stesso conteggio da cui dipende il timer della porta B della AY (sotto).
#define SC_INST_PER_FRAME 1250

// La RAM in un blocco solo, con gli stessi indici del sorgente. La mappa
// dell'hardware la traduce `sc_rd`/`sc_wr`.
#define SC_MEM_RAM     0x0000   // $8000-$87FF  2 KB  RAM di lavoro
#define SC_MEM_VRAM    0x0800   // $8800-$8BFF  1 KB  codici dei caratteri
#define SC_MEM_ORAM    0x0C00   // $9000-$90FF  256 B attributi+sprite+spari+ram2
#define SC_MEM_SNDRAM  0x1000   // $8000-$83FF  1 KB  RAM della CPU sonora
#define SC_MEM_SIZE    0x1400

// Le regioni che arrivano dalla microSD.
#define SC_MAIN_ROM_SIZE   0x6000   // 24 KB di programma
#define SC_AUDIO_ROM_SIZE  0x2000   // 8 KB (il gioco ne usa 0x1800)
#define SC_NUM_TILES       256
#define SC_NUM_SPRITE      64

#define SC_MAX_STARS 256

// ---------------------------------------------------------------- audio: costanti
// DUE AY-3-8910 a 1.789.773 Hz (KONAMI_SOUND_CLOCK/8, dal driver).
// ⛔⛔ Il passo del tono e' **/16**, non /8: con /8 esce un'ottava sopra. E' il
// difetto misurato su MotoRace, ancora presente in `timeplt.cpp` e
// `mazinger.cpp` ([[feedback_adattare_il_ritmo_non_le_costanti]]).
// ⚠️ MAME instrada le due AY in una rete a NETLIST (`konami_sound_filter_w` +
// i filtri RC dei CTL0..CTL11): quella NON e' emulata qui, come non lo era nel
// porting di partenza. Il timbro e' quello di due AY pulite.
#define AUD_RATE    PCE_SAMPLERATE      // 32000, clock dell'I2S/ES8311
#define AUD_CHUNK   64
#define AY_CLOCK    1789773
// ⭐ Con DUE chip il fondo scala e' il doppio di Frogger (3 canali x 15 x 546 =
// 24.570 per chip): a guadagno pieno si toserebbe. 1/2 riporta il caso peggiore
// esattamente a quello di Frogger, che e' gia' stato ascoltato sul cabinato.
// L'harness misura il picco del WAV: se tosa, e' li' che si vede.
#define AY_GAIN_NUM 1
#define AY_GAIN_DEN 2

static uint8_t  *memory = nullptr;
static uint16_t *fb = nullptr, *gamebuf = nullptr;
static size_t    fb_sz = 0, gb_sz = 0;
static void     *panel_fb = nullptr;
#if SC_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
static bool ppa_ok = false;
#endif
static bool ppa_direct = false;

// ---------------------------------------------------------- i dati dalla SD
static uint8_t        *main_rom  = nullptr;   // [0x6000]
static uint8_t        *audio_rom = nullptr;   // [0x2000]
static uint16_t       *tiles     = nullptr;   // [256][8]
static uint32_t       *sprites   = nullptr;   // [4][64][16]
static uint16_t       *colormap  = nullptr;   // [8][4]  RGB565 NATIVI

// ---------------------------------------------------------- stato della scheda
static Z80      cpu[2];
static int      current_cpu = 0;
static uint8_t  nmi_enable = 0;         // $A801: abilita l'NMI di fine quadro
static uint8_t  stars_enabled = 0;      // $A804
static uint8_t  background_enable = 0;  // $A803: lo sfondo blu
static uint8_t  flip_x = 0, flip_y = 0; // $A806 / $A807 (letti, non usati)
static uint8_t  soundlatch = 0;         // $A000 -> porta A della 2a AY
static uint8_t  snd_irq_pending = 0;
static uint8_t  snd_irq_last = 0;
static uint32_t snd_icnt = 0;           // istruzioni della CPU sonora (per il timer)
static uint8_t  game_started = 0;
static bool     coin_prec = false;      // fronte del gettone
static uint8_t  coin_read_pulse = 0;    // 1 pressione = 1 credito

// Protezione di scobra: tabella DIVERSA da quella di Scramble (casi
// 0x6/0x9/0xB/0xA/0xF). Il risultato si legge a $A002 e, per il solo bit 7,
// anche a $9802.
static uint16_t sc_prot_state  = 0;
static uint8_t  sc_prot_result = 0;

// le due AY: indirizzo selezionato + ombra dei registri (la CPU li RILEGGE)
static uint8_t  ay_addr[2] = { 0, 0 };

struct Sprite { uint16_t code; uint8_t color, flags; short x, y; };
struct Star { uint8_t x, y; uint16_t color; };

// ⛔⛔⛔ 25/09 — sprite, spari e stelle erano GLOBALI: ~1.440 byte di `.bss`
// in RAM INTERNA occupati anche mentre gira un ALTRO gioco, e la RAM interna
// libera decide se la VRAM del PC ENGINE sta in interna o in PSRAM (soglia di
// `pce_alloc_calda()`, pce.c) = giochi PC Engine lenti. Stessa cura del NES
// (21/09) e di Galaxian: puntatore + macro OMONIME, allocato in `sc_task`.
struct ScScena {
    Sprite sprite[16];
    short  bullet_x[8], bullet_y[8];     // spari: 8 slot, ricavati una volta per quadro
    Star   stars[SC_MAX_STARS];
    bool   star_visible[SC_MAX_STARS];
};
static ScScena *scs = nullptr;
#define sprite        (scs->sprite)
#define bullet_x      (scs->bullet_x)
#define bullet_y      (scs->bullet_y)
#define stars         (scs->stars)
#define star_visible  (scs->star_visible)

static int      active_sprites = 0;
static uint16_t *rt = nullptr;          // base della striscia in disegno
static uint8_t  bullet_active = 0;
static int      star_count = 0;
static bool     stars_initialized = false;
static uint32_t frame_counter = 0;

// ⭐ CONTATORI DI COLLAUDO, non di debug: costano un incremento e li legge
// l'harness sul PC, mai il device. Dicono se i punti dubbi del sorgente
// capitano davvero (vedi `sc_blit_sprite` e `sc_op`).
static unsigned long spr_x_oltre = 0;   // sprite oltre il bordo destro (x > 208)
static unsigned long rom_fuori   = 0;   // fetch fuori dalle ROM

static void ay_write_reg(int chip, uint8_t reg, uint8_t val);   // sezione audio
static uint8_t ay_read_reg(int chip, uint8_t reg);
static uint8_t sc_sound_timer(void);

// ============================================================ bus Z80
// Trascritto alla lettera da op/rd/wrZ80 di `supercobra.cpp` e da out/inZ80 di
// `scramble.cpp`. Il core Z80 non dice QUALE CPU sta chiedendo: si usa
// `current_cpu`, che il ciclo del quadro imposta prima di ogni gruppo di passi
// (l'idiom di 1942, Black Tiger e Frogger).

// La protezione. `sc_prot_state` accumula i nibble scritti a $A002.
static void sc_protezione_scrivi(uint8_t value)
{
    sc_prot_state = (uint16_t)((sc_prot_state << 4) | (value & 0x0F));
    const uint8_t num1 = (sc_prot_state >> 8) & 0x0F;
    const uint8_t num2 = (sc_prot_state >> 4) & 0x0F;

    switch (sc_prot_state & 0x0F) {
        case 0x6: sc_prot_result ^= 0x80;                                        break;
        case 0x9: sc_prot_result = (uint8_t)(((num1 + 1 < 0x0F) ? (num1 + 1) : 0x0F) << 4); break;
        case 0xB: sc_prot_result = (uint8_t)(((num2 > num1) ? (num2 - num1) : 0) << 4);     break;
        case 0xA: sc_prot_result = 0x00;                                         break;
        case 0xF: sc_prot_result = (uint8_t)(((num1 > num2) ? (num1 - num2) : 0) << 4);     break;
        default: break;
    }
}

static uint8_t sc_op(uint16_t a)
{
    if (current_cpu == 0) {
        if (a < SC_MAIN_ROM_SIZE) return main_rom[a];
    } else {
        if (a < SC_AUDIO_ROM_SIZE) return audio_rom[a];
        if (a >= 0x8000 && a <= 0x83FF) return memory[SC_MEM_SNDRAM + (a & 0x03FF)];
    }
    // ⚠️ Fuori ROM si torna **0x00 (NOP)**, non 0xFF, ed e' una scelta del
    // sorgente col suo motivo scritto: 0xFF sarebbe RST38 e, se il PC vagasse
    // fuori ROM, corromperebbe lo stack (schermo di spazzatura invece di un
    // giro a vuoto). `rom_fuori` conta se succede davvero: se resta a zero, la
    // questione e' chiusa senza toccare niente.
    rom_fuori++;
    return 0x00;
}

static uint8_t sc_rd(uint16_t a)
{
    // ---- CPU sonora ----
    if (current_cpu == 1) {
        if (a < SC_AUDIO_ROM_SIZE) return audio_rom[a];
        if (a >= 0x8000 && a <= 0x8FFF) return memory[SC_MEM_SNDRAM + (a & 0x03FF)];
        return 0xFF;
    }

    // ---- CPU principale ----
    if (a < SC_MAIN_ROM_SIZE)          return main_rom[a];
    if (a >= 0x8000 && a <= 0x87FF)    return memory[SC_MEM_RAM + (a - 0x8000)];
    if (a >= 0x8800 && a <= 0x8FFF)    return memory[SC_MEM_VRAM + ((a - 0x8800) & 0x03FF)];
    if (a >= 0x9000 && a <= 0x90FF)    return memory[SC_MEM_ORAM + (a - 0x9000)];

    switch (a) {
        case 0xB000: return 0xFF;              // watchdog

        case 0x9800: {                         // PPI0 porta A — IN0
            const uint8_t k = bt_get_buttons();
            uint8_t v = SUPERCOBRA_IN0_VALUE;
            if (coin_read_pulse) { v &= ~0x80; coin_read_pulse--; }
            if (k & B_LEFT)  v &= ~0x20;
            if (k & B_RIGHT) v &= ~0x10;
            // ⭐ QUI il porting di partenza e' stato ADATTATO, non copiato: su
            // SPINNERINO il tasto FIRE accende INSIEME laser (bit 3) e bomba
            // (bit 1), perche' quella console ha un pulsante solo. Il CABINATONE
            // ne ha due veri — sul gamepad e sulla plancia del mobile (PAN_FIRE
            // su PA7 e PAN_EXTRA su PA5) — e MAME li tiene distinti
            // (IPT_BUTTON1 e IPT_BUTTON2). L'input e' un adattamento
            // d'ambiente come il video e l'audio, non emulazione
            // ([[feedback_tasto_esiste_ma_non_arriva]] punto 3).
            if (k & B_FIRE)  v &= ~0x08;       // BUTTON1 = laser
            if (k & B_EXTRA) v &= ~0x02;       // BUTTON2 = bomba
            return v;
        }
        case 0x9801: {                         // PPI0 porta B — IN1
            const uint8_t k = bt_get_buttons();
            uint8_t v = SUPERCOBRA_IN1_VALUE;
            if (k & B_START) v &= ~0x80;
            return v;
        }
        case 0x9802: {                         // PPI0 porta C — IN2 (+ protezione)
            const uint8_t k = bt_get_buttons();
            uint8_t v = ((sc_prot_result >> 7) & 1) ? SUPERCOBRA_IN2_VALUE1
                                                    : SUPERCOBRA_IN2_VALUE0;
            if (k & B_DOWN) v &= ~0x40;
            if (k & B_UP)   v &= ~0x10;
            return v;
        }

        case 0xA000:
        case 0xA001: return 0xFF;              // PPI1 porte A/B
        case 0xA002: return sc_prot_result;    // PPI1 porta C = protezione
        default: break;
    }
    return 0xFF;
}

static void sc_wr(uint16_t a, uint8_t v)
{
    // ---- CPU sonora ----
    if (current_cpu == 1) {
        if (a >= 0x8000 && a <= 0x8FFF) { memory[SC_MEM_SNDRAM + (a & 0x03FF)] = v; return; }
        // $9000-$9FFF: i filtri RC del suono (netlist in MAME). Non emulati.
        return;
    }

    // ---- CPU principale ----
    if (a >= 0x8000 && a <= 0x87FF) { memory[SC_MEM_RAM + (a - 0x8000)] = v; return; }
    if (a >= 0x8800 && a <= 0x8FFF) {
        // ⚠️ `game_started` viene dal guscio di SPINNERINO, dove serviva a
        // sincronizzare emulazione e render (li' girano su task diversi). Su
        // questa console il ciclo e' sequenziale — `run_frame` poi `render`,
        // sullo stesso task — quindi non ha effetto. Lasciato perche' l'harness
        // lo legge e perche' toglierlo sarebbe riscrivere il sorgente.
        if (!game_started) game_started = 1;
        memory[SC_MEM_VRAM + ((a - 0x8800) & 0x03FF)] = v;
        return;
    }
    if (a >= 0x9000 && a <= 0x90FF) { memory[SC_MEM_ORAM + (a - 0x9000)] = v; return; }

    switch (a) {
        case 0xA801: nmi_enable = v & 1; if (v & 1) game_started = 1; return;
        case 0xA802: return;                                   // contamonete
        case 0xA803: background_enable = v & 1; game_started = 1; return;
        case 0xA804: stars_enabled = v & 1; return;
        case 0xA806: flip_x = v & 1; return;
        case 0xA807: flip_y = v & 1; return;

        case 0xA000: soundlatch = v; return;                   // PPI1 A -> latch
        case 0xA001:
            // ⚠️ Fronte di SALITA del bit 3 (il sorgente). MAME usa quello di
            // discesa: e' un impulso, quindi cambia mezzo periodo e non il
            // numero di interrupt. Vedi la nota (c) in testa al file.
            if ((v & 0x08) && !snd_irq_last) snd_irq_pending = 1;
            snd_irq_last = v & 0x08;
            return;
        case 0xA002: sc_protezione_scrivi(v & 0x0F); return;    // PPI1 C

        case 0x9800: case 0x9801: case 0x9802: case 0x9803:     // PPI0 -> ignora
        case 0xA003:                                            // PPI1 controllo
        case 0xB000:                                            // watchdog
            return;
        default: break;
    }
}

// Le porte della CPU sonora. La decodifica e' quella di MAME
// (`konami_ay8910_r`/`_w`): 0x10/0x20 = AY «A», 0x40/0x80 = AY «B».
// ⚠️ La numerazione qui e' quella del sorgente SPINNERINO ed e' SCAMBIATA
// rispetto a MAME: la nostra «A» e' `m_ay8910[1]` (3C) e la nostra «B» e'
// `m_ay8910[0]` (3D). Conta perche' e' la «B» quella che ha il LATCH sulla
// porta A e il TIMER sulla porta B — e infatti e' cosi' che legge `sc_in`.
static void sc_out(uint16_t p, uint8_t v)
{
    if (current_cpu != 1) return;
    switch (p & 0xFF) {
        case 0x10: ay_addr[0] = v & 0x0F; return;
        case 0x20: ay_write_reg(0, ay_addr[0], v); return;
        case 0x40: ay_addr[1] = v & 0x0F; return;
        case 0x80: ay_write_reg(1, ay_addr[1], v); return;
        default: return;
    }
}

static uint8_t sc_in(uint16_t p)
{
    if (current_cpu != 1) return 0xFF;
    switch (p & 0xFF) {
        case 0x20: return ay_read_reg(0, ay_addr[0]);
        case 0x80: {
            const uint8_t r = ay_addr[1] & 0x0F;
            if (r == 14) return soundlatch;          // porta A = comando
            if (r == 15) return sc_sound_timer();    // porta B = timer
            return ay_read_reg(1, r);
        }
        default: return 0xFF;
    }
}

static const Z80Bus SC_BUS = { sc_rd, sc_wr, sc_in, sc_out, sc_op };

// ============================================================ disegno
// ⭐ I tre blitter sono presi VERBATIM da `supercobra.cpp`. L'unica differenza
// e' che scrivono in `fb` (che QUI e' il quadro nativo, senza trasposizione a
// valle) e che i dati arrivano dai buffer letti da SD invece che da PROGMEM.
//
// ⚠️ Lo SCAMBIO D'INDICE `((pix&2)>>1)|((pix&1)<<1)` non e' un abbellimento: la
// tavolozza di questo gioco NON e' pre-rimescolata dal converter (a differenza
// di altri porting galagino), quindi i due bit del pixel vanno scambiati qui.
// E' la riga che distingue i blitter di supercobra da quelli della sua classe
// base scramble, e va tenuta.
static inline int sc_pix_idx(unsigned pix) { return ((pix & 2) >> 1) | ((pix & 1) << 1); }

static inline const uint16_t *sc_tile_rom(uint8_t code) { return tiles + 8 * (size_t)code; }
static inline const uint16_t *sc_colors(uint8_t pal)    { return colormap + 4 * (size_t)(pal & 7); }
static inline const uint32_t *sc_sprite_rom(uint8_t flags, uint8_t code)
{
    return sprites + (((size_t)(flags & 3) * SC_NUM_SPRITE + code) * 16);
}

// ---- carattere 8x8 senza scroll --------------------------------------------
static void sc_blit_tile(short row, char col)
{
    if (row < 2 || row >= 34) return;
    const uint16_t addr = tileaddr[row][col];
    const uint16_t *tile = sc_tile_rom(memory[SC_MEM_VRAM + addr]);
    const uint16_t *colors = sc_colors(memory[SC_MEM_ORAM + 2 * (addr & 31) + 1] & 7);

    uint16_t *p = rt + 8 * col;
    for (char r = 0; r < 8; r++, p += (SC_W - 8)) {
        unsigned short pix = tile[r];
        for (char k = 0; k < 8; k++, pix >>= 2) {
            if (pix & 3) *p = colors[sc_pix_idx(pix)];
            p++;
        }
    }
}

// ---- carattere 8x8 con lo SCROLL di corsia ----------------------------------
// ⭐ In Scramble/Super Cobra ogni COLONNA di 8 pixel ha il suo scroll verticale
// (il quadro e' girato: nel buffer sono le righe). Il pezzo di tile che sborda
// si disegna a parte con la colonna «-1». Matematica presa riga per riga.
static void sc_blit_tile_scroll(short row, signed char col, uint8_t scroll)
{
    if (row < 2 || row >= 34) return;

    uint16_t addr;
    uint16_t mask = 0xFFFF;
    const int sub = scroll & 0x07;

    if (col >= 0) {
        addr = tileaddr[row][col];
        addr = (uint16_t)((addr + ((scroll & ~7) << 2)) & 1023);
        if (sub && col == 27) mask = (uint16_t)(0xFFFF >> (2 * sub));
    } else {
        addr = tileaddr[row][0];
        addr = (uint16_t)((addr + 32 + ((scroll & ~7) << 2)) & 1023);
        mask = (uint16_t)(0xFFFF << (2 * (8 - sub)));
    }

    const uint16_t *tile = sc_tile_rom(memory[SC_MEM_VRAM + addr]);
    const uint16_t *colors = sc_colors(memory[SC_MEM_ORAM + 2 * (addr & 31) + 1] & 7);
    uint16_t *p = rt + 8 * col + sub;

    for (char r = 0; r < 8; r++, p += (SC_W - 8)) {
        unsigned short pix = (unsigned short)(tile[r] & mask);
        for (char k = 0; k < 8; k++, pix >>= 2) {
            if (pix & 3) *p = colors[sc_pix_idx(pix)];
            p++;
        }
    }
}

// ---- sprite 16x16, quattro orientamenti gia' nei dati -----------------------
static void sc_blit_sprite(short row, uint8_t s)
{
    const uint32_t *spr = sc_sprite_rom(sprite[s].flags, (uint8_t)sprite[s].code);
    const uint16_t *colors = sc_colors(sprite[s].color);

    uint32_t mask = 0xFFFFFFFFul;
    if (sprite[s].x < 0) mask <<= -2 * sprite[s].x;
    if (sprite[s].x > SC_W - 16) {
        spr_x_oltre++;
        mask >>= 2 * (sprite[s].x - (SC_W - 16));
    }

    const short y_offset = sprite[s].y - 8 * row;
    unsigned char lines2draw = 8;
    if (y_offset < -8) lines2draw = (unsigned char)(16 + y_offset);
    unsigned short startline = 0;
    if (y_offset > 0) { startline = (unsigned short)y_offset; lines2draw = (unsigned char)(8 - y_offset); }
    if (y_offset < 0) spr -= y_offset;

    // ⛔⛔ IL CONTROLLO SULLA COLONNA C'E', anche se nel sorgente non c'era: li'
    // il ritaglio a destra lo faceva SOLO la maschera qui sopra. E' la stessa
    // guardia `px >= 0 && px < W` che hanno gia' i blitter di Burnin' Rubber e
    // di Frogger: puo' solo TOGLIERE pixel che finirebbero dove non devono
    // (all'inizio della riga sotto), mai aggiungerne. `spr_x_oltre` dice se il
    // caso capita davvero, cosi' non e' una discussione ma un numero
    // ([[feedback_chip_finto_risponde_bugia]]: uno stub — o una guardia — va
    // MISURATO).
    const int sx = sprite[s].x;
    uint16_t *p = rt + sx + SC_W * startline;
    for (char r = 0; r < lines2draw; r++, p += (SC_W - 16)) {
        uint32_t pix = *spr++ & mask;
        for (char k = 0; k < 16; k++, pix >>= 2) {
            const int px = sx + k;
            if ((pix & 3) && px >= 0 && px < SC_W) *p = colors[sc_pix_idx(pix)];
            p++;
        }
    }
}

// ---- le stelle --------------------------------------------------------------
// Il generatore hardware e' un registro a scorrimento a 17 bit: la stessa
// sequenza di MAME (`stars_init`), trascritta dal sorgente. Cambia una cosa
// sola: il colore si compone NATIVO, non byte-swapped.
static inline uint16_t sc_rgb565(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

static void sc_stars_init(void)
{
    // ⚠️ La scala e' quella del sorgente. MAME ne ricava un'altra da
    // `galaxian_palette()` ({0, 194, 214, 255} con RGB_MAXIMUM = 224): qui le
    // stelle escono un po' piu' scure. Trascritta com'e' — vedi la nota (b) in
    // testa al file.
    static const uint8_t starmap[4] = { 0, 150, 200, 255 };

    uint16_t star_color_lut[64];
    for (int i = 0; i < 64; i++) {
        const uint8_t r = starmap[((i >> 4) & 2) | ((i >> 5) & 1)];
        const uint8_t g = starmap[((i >> 2) & 2) | ((i >> 3) & 1)];
        const uint8_t b = starmap[((i >> 0) & 2) | ((i >> 1) & 1)];
        star_color_lut[i] = sc_rgb565(r, g, b);
    }

    star_count = 0;
    uint32_t shiftreg = 0;
    for (int i = 0; i < 131071 && star_count < SC_MAX_STARS; i++) {
        if ((shiftreg & 0x1FE01) == 0x1FE00) {
            const int color_idx = (~shiftreg >> 3) & 0x3F;
            const int x = (i % 512) / 2;
            const int y = i / 512;
            if ((y ^ (x >> 3)) & 1) {
                const int gx = 255 - y;
                const int gy = x + 16;
                if (gx >= 0 && gx < SC_W && gy >= 16 && gy < SC_H) {
                    stars[star_count].x = (uint8_t)gx;
                    stars[star_count].y = (uint8_t)gy;
                    stars[star_count].color = star_color_lut[color_idx];
                    star_count++;
                }
            }
        }
        shiftreg = (shiftreg >> 1) | ((((shiftreg >> 12) ^ ~shiftreg) & 1) << 16);
    }
    stars_initialized = true;
}

// ---- raccolta degli sprite e degli spari ------------------------------------
static void sc_extract_objects(void)
{
    // ⛔⛔⛔ QUI IL SORGENTE HA IL DIFETTO DELLE «STRISCE COLORATE», quello che
    // su SPINNERINO non si era mai risolto. In `scramble::prepare_frame()`
    // (machines/scramble/scramble.cpp:450) c'e' scritto:
    //     if(stars_enabled)
    //         // star_scroll_offset = (star_scroll_offset + 1) % 288;
    //
    //     active_sprites = 0;
    // Il corpo dell'`if` e' COMMENTATO, quindi a diventarne il corpo e'
    // l'istruzione DOPO: **la lista degli sprite si azzera solo con le stelle
    // accese**. Super Cobra le spegne appena comincia la partita, e da li' la
    // lista cresce fino al tetto di 92 e ci resta CONGELATA — 92 sprite vecchi
    // ridisegnati per sempre sopra il gioco.
    // ⭐ Non e' lo schema di famiglia: `galaxian.cpp:148` ha le graffe e
    // `mooncresta.cpp:142` ha un'istruzione vera. E' un refuso nato commentando
    // quella riga, e riguarda anche SCRAMBLE (eredita lo stesso prepare_frame).
    // ✅ Qui l'azzeramento e' INCONDIZIONATO, com'e' giusto.
    // ⭐ Il difetto si RIMETTE per vederlo: `python mk_scobratest.py bugspin` —
    // fino a quando le stelle sono accese le due versioni danno **0 pixel
    // diversi**, dal quadro in cui si spengono divergono e non tornano piu'.
    active_sprites = 0;
    for (int idx = 7; idx >= 0 && active_sprites < 16; idx--) {
        const uint8_t *b = memory + SC_MEM_ORAM + 0x40 + 4 * idx;
        Sprite s;
        s.code  = (uint16_t)(b[1] & 0x3F);
        s.flags = (uint8_t)((b[1] >> 6) & 3);
        s.color = (uint8_t)(b[2] & 7);
        s.x = (short)(b[0] - 16);
        s.y = (short)(b[3] + 16);
        if (b[3] && s.y > -16 && s.y < SC_H && s.x > -16 && s.x < SC_W)
            sprite[active_sprites++] = s;
    }

    bullet_active = 0;
    for (int idx = 0; idx < 8; idx++) {
        const uint8_t *bb = memory + SC_MEM_ORAM + 0x60 + 4 * idx;
        bullet_x[idx] = (short)(bb[1] - 16);
        bullet_y[idx] = (short)(266 - bb[3]);
        if (bb[1] && bb[3] && bullet_x[idx] >= 0 && bullet_x[idx] < SC_W &&
            bullet_y[idx] > -4 && bullet_y[idx] < SC_H)
            bullet_active |= (uint8_t)(1 << idx);
    }
}

// ---- una striscia di 8 righe ------------------------------------------------
static void sc_render_strip(short row)
{
    // ⚠️ Il controllo sulle righe di bordo viene PRIMA del fondo, come nel
    // sorgente: le righe 0, 1, 34 e 35 restano nere. (Cadono comunque fuori
    // dalla finestra visibile, ma qui si trascrive, non si migliora.)
    if (row <= 1 || row >= 34) return;

    // Lo sfondo blu delle sezioni dopo il primo livello: quando $A803 e' alto,
    // i tile disegnano solo i pixel non nulli sopra un fondo pieno.
    if (background_enable) {
        uint16_t *p = rt;
        for (int i = 0; i < SC_W * 8; i++) *p++ = SC_BG_BLU;
    }

    if (stars_enabled && stars_initialized) {
        const int row_top = 8 * row, row_bot = row_top + 8;
        for (int i = 0; i < star_count; i++) {
            if (!star_visible[i]) continue;
            int sy = stars[i].y;
            if (sy < 16) sy += 272;
            if (sy >= row_top && sy < row_bot) {
                const int sx = stars[i].x;
                if (sx >= 0 && sx < SC_W) {
                    uint16_t *q = rt + (sy - row_top) * SC_W + sx;
                    // le stelle vanno sopra il nero, o sopra il fondo blu
                    if (*q == 0x0000 || background_enable) *q = stars[i].color;
                }
            }
        }
    }

    const uint8_t scroll = memory[SC_MEM_ORAM + 2 * (row - 2)];
    if (scroll == 0) {
        for (char col = 0; col < SC_COLS; col++) sc_blit_tile(row, col);
    } else {
        if (scroll & 7) sc_blit_tile_scroll(row, -1, scroll);
        for (signed char col = 0; col < SC_COLS; col++) sc_blit_tile_scroll(row, col, scroll);
    }

    for (uint8_t s = 0; s < (uint8_t)active_sprites; s++)
        if (sprite[s].y < 8 * (row + 1) && (sprite[s].y + 16) > 8 * row)
            sc_blit_sprite(row, s);

    if (bullet_active) {
        const short row_top = 8 * row, row_bot = row_top + 8;
        for (int b = 0; b < 8; b++) {
            if (!(bullet_active & (1 << b))) continue;
            const short bx = bullet_x[b], by = bullet_y[b];
            if (bx < 0 || bx >= SC_W) continue;
            if (by + 2 <= row_top || by >= row_bot) continue;
            // ⚠️ Il colore e' quello del sorgente (bianco, giallo l'ottavo).
            // MAME li fa TUTTI gialli e lunghi 2 pixel invece che 2x2: vedi la
            // nota (a) in testa al file. Qui i valori sono NATIVI, non
            // byte-swapped come nel sorgente.
            const uint16_t color = (b == 7) ? 0xFFE0 : 0xFFFF;
            for (int py = 0; py < 2; py++) {
                const short sy = by + py;
                if (sy < row_top || sy >= row_bot) continue;
                uint16_t *line = rt + (sy - row_top) * SC_W;
                line[bx] = color;
                if (bx + 1 < SC_W) line[bx + 1] = color;
            }
        }
    }
}

static void sc_render(void)
{
    if (!stars_initialized) sc_stars_init();

    // Il lampeggio delle stelle si calcola UNA VOLTA per quadro, non dentro le
    // strisce: sono 256 stelle x 36 strisce ([[feedback_no_costly_calls_in_render]]).
    frame_counter++;
    for (int i = 0; i < star_count; i++) {
        const int period = 60 + ((i * 131) % 240);
        const int duty   = 10 + ((i * 97) % 40);
        star_visible[i] = (int)((frame_counter + (uint32_t)i) % (uint32_t)period) < duty;
    }

    sc_extract_objects();
    memset(fb, 0, (size_t)SC_W * SC_H * 2);
    for (short srow = 0; srow < SC_ROWS; srow++) {
        rt = fb + (size_t)srow * 8 * SC_W;
        sc_render_strip(srow);
    }
}

// ⛔⛔ La barra del volume va nella BANDA NERA del pannello, in pixel di
// PANNELLO e non di gioco. Stessa funzione e stesse misure di Frogger, Donkey
// Kong, Time Pilot, 1942, MotoRace, Pac-Man, Bomb Jack, Commando, Burnin'
// Rubber e Nibbler ([[feedback_barra_volume_player_autonomi]]).
static void sc_vol_bar_pannello(void)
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

// ============================================================ audio: 2x AY-3-8910
// ⭐ Le AY VERE (quelle di Frogger, Bomb Jack, MotoRace e Burnin' Rubber) al
// posto dell'approssimazione generica di SPINNERINO. Clock dal driver:
// `AY8910(config, m_ay8910[n], KONAMI_SOUND_CLOCK/8)` = 1.789.773 Hz.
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
    if (reg > 15 || chip < 0 || chip > 1) return;
    AY &A = ay[chip];
    A.reg[reg] = val;
    if (reg == 13) {
        A.env_ph = 0; A.env_stop = false;
        A.env_dir = (val & 0x04) ? +1 : -1;
        A.env_pos = (val & 0x04) ? 0 : 15;
    }
}

// ⚠️ La CPU sonora RILEGGE i registri delle AY (il sorgente lo fa per i primi
// 14): serve quindi l'ombra, non basta generare il suono.
static uint8_t ay_read_reg(int chip, uint8_t reg)
{
    return (chip >= 0 && chip <= 1 && reg < 16) ? ay[chip].reg[reg] : 0;
}

// La tabella del timer letta dalla porta B della seconda AY. Sorgente e
// commento presi alla lettera da `scramble::scramble_portB_r`: MAME conta i
// CICLI (`total_cycles()/512`), qui si contano le ISTRUZIONI della CPU sonora e
// il divisore 70 e' quello tarato sul cabinato («Tuned to match original
// Scramble music tempo»).
// ⚠️ Il divisore dipende da QUANTI passi di CPU sonora si fanno per giro: e' per
// questo che il ciclo del quadro qui sotto tiene la ripartizione 5/3 del
// sorgente e non una a piacere.
static uint8_t sc_sound_timer(void)
{
    static const uint8_t timer[10] = {
        0x00, 0x10, 0x20, 0x30, 0x40, 0x90, 0xA0, 0xB0, 0xA0, 0xD0
    };
    return timer[(snd_icnt / 70) % 10];
}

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
static void sc_audio_block(void)
{
    memset(ay_buf, 0, AUD_CHUNK * sizeof(int32_t));
    ay_render_add(ay[0], ay_buf, AUD_CHUNK);
    ay_render_add(ay[1], ay_buf, AUD_CHUNK);
    for (int i = 0; i < AUD_CHUNK; i++) {
        int v = ay_buf[i] * AY_GAIN_NUM / AY_GAIN_DEN;
        if (v >  32767) v =  32767;
        if (v < -32768) v = -32768;
        aud_out[i * 2] = aud_out[i * 2 + 1] = (int16_t)v;    // le AY sono MONO
    }
    audio_pce_write(aud_out, AUD_CHUNK);
}

static void sc_audio_init(void)
{
    ay_buf  = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_INTERNAL);
    aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!ay_buf || !aud_out) return;
    ay_reset_chip(ay[0]);
    ay_reset_chip(ay[1]);
    audio_pce_begin();
    audio_ok = true;
}

static void sc_audio_task(void *arg) { (void)arg; for (;;) sc_audio_block(); }

// ============================================================ scala + blit
static void sc_scale(void)
{
#if SC_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};
        op.in.buffer          = fb;
        op.in.pic_w           = SC_W;      op.in.pic_h   = SC_H;
        // ⭐ LA FINESTRA: si scalano solo le 256 righe VISIBILI, dalla 16. Le 16
        // sopra e le 16 sotto sono il bordo del buffer a 36 righe di galagino,
        // non fanno parte del quadro (vedi il blocco «geometria»).
        op.in.block_w         = SC_W;      op.in.block_h = SC_VIS_H;
        op.in.block_offset_x  = 0;         op.in.block_offset_y = SC_VIS_Y0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? SC_OX : 0;
        op.out.block_offset_y = direct ? SC_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = SC_ROT_PPA;
#if SC_PANNELLO_GIRATO
        // ⚠️ Con la rotazione di 90/270 gli assi si SCAMBIANO: la scala X va
        // riferita a GH e la Y a GW ([[ppa_srm_ordine_operazioni]]).
        op.scale_x            = (float)GH / (float)SC_W;      // 588/224 = 2,625
        op.scale_y            = (float)GW / (float)SC_VIS_H;  // 784/256 = 3,0625
#else
        op.scale_x            = (float)GW / (float)SC_W;
        op.scale_y            = (float)GH / (float)SC_VIS_H;
#endif
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) { ppa_direct = direct; return; }
        ppa_ok = false;
    }
#endif
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)SC_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)SC_VIS_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(SC_VIS_Y0 + (((uint32_t)y * ystep) >> 16)) * SC_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void sc_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(SC_OX, SC_OY, SC_OX + GW, SC_OY + GH, gamebuf);
}

// ============================================================ esecuzione CPU
// Trascritto alla lettera da `scramble::run_frame`. Le due CPU avanzano
// INTRECCIATE — CINQUE passi della principale e TRE della sonora per giro — e
// non a blocchi: il commento del sorgente dice perche' (la ripartizione 5/3 e'
// stata scelta al posto della 4/2 generica per stare al passo dei clock veri).
// L'unico interrupt della principale e' l'NMI di fine quadro, e solo se il gioco
// l'ha abilitato scrivendo a $A801.
static void sc_run_frame(void)
{
    // ⭐ Il gettone si campiona UNA VOLTA per quadro e diventa un impulso di due
    // letture: cosi' una pressione vale UN credito anche se il gioco interroga
    // la porta molte volte mentre le CPU avanzano.
    // ⚠️ Nessuna guardia su `bt_is_connected()`: senza pad appaiato azzererebbe
    // anche la plancia del mobile ([[feedback_guardia_sbagliata_sull_input]]).
    const bool coin_now = (bt_get_buttons() & B_COIN) != 0;
    if (coin_now && !coin_prec) coin_read_pulse = 2;
    coin_prec = coin_now;

    for (int i = 0; i < SC_INST_PER_FRAME; i++) {
        current_cpu = 0;
        StepZ80(&cpu[0]); StepZ80(&cpu[0]); StepZ80(&cpu[0]);
        StepZ80(&cpu[0]); StepZ80(&cpu[0]);

        current_cpu = 1;
        StepZ80(&cpu[1]); snd_icnt++;
        StepZ80(&cpu[1]); snd_icnt++;
        StepZ80(&cpu[1]); snd_icnt++;

        // ⭐ L'interrupt della CPU sonora si TIENE finche' lei non abilita gli
        // interrupt: non si consegna «se puoi»
        // ([[feedback_irq_di_livello_non_si_scarta]]).
        if (snd_irq_pending && (cpu[1].IFF & IFF_1)) {
            IntZ80(&cpu[1], INT_RST38);
            snd_irq_pending = 0;
        }
    }

    if (nmi_enable) {
        current_cpu = 0;
        IntZ80(&cpu[0], INT_NMI);
    }
    current_cpu = 0;
}

// ============================================================ caricamento SD
static bool sc_load_all(char *err, size_t errlen)
{
    struct F { const char *p; size_t n; };
    static const F FILES[] = {
        { "/sdcard/scobra/rom1.bin",    SC_MAIN_ROM_SIZE  },   // 24576
        { "/sdcard/scobra/rom2.bin",    SC_AUDIO_ROM_SIZE },   //  8192
        { "/sdcard/scobra/tiles.bin",   SC_NUM_TILES * 8 * 2 },        //  4096
        { "/sdcard/scobra/sprites.bin", 4 * SC_NUM_SPRITE * 16 * 4 },  // 16384
        { "/sdcard/scobra/cmap.bin",    8 * 4 * 2 },                   //    64
    };
    void **D[5] = { (void **)&main_rom, (void **)&audio_rom,
                    (void **)&tiles, (void **)&sprites, (void **)&colormap };

    if (!sd_mount_ready()) { snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED")); return false; }

    for (int i = 0; i < 5; i++) {
        // ⭐ Tile, sprite e tavolozza sono i buffer CALDI: letti una volta per
        // pixel disegnato. Vanno in RAM INTERNA, le due ROM in PSRAM
        // ([[feedback_ottimizzare_contando_accessi]]: non conta quanta memoria
        // si sposta, conta quanti accessi la toccano). Sono 20,5 KB in tutto.
        const bool calda = (i >= 2);
        *D[i] = heap_caps_malloc(FILES[i].n, calda ? MALLOC_CAP_INTERNAL : MALLOC_CAP_SPIRAM);
        if (!*D[i]) *D[i] = heap_caps_malloc(FILES[i].n, MALLOC_CAP_SPIRAM);
        if (!*D[i]) { snprintf(err, errlen, TR("MEMORIA ESAURITA (%s)", "OUT OF MEMORY (%s)"), FILES[i].p); return false; }
        if (sd_read_exact(FILES[i].p, *D[i], FILES[i].n) != FILES[i].n) {
            snprintf(err, errlen, TR("MANCA/ERRATO %s", "MISSING/BAD %s"), FILES[i].p);
            return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------- messaggi
static void sc_text_direct(int x, int y, const char *s, uint16_t fg, int SCALA);

static void sc_fatal(const char *msg)
{
    lcd.clear_fb_black();
    for (int k = 0; k < 3; k++) {
        sc_text_direct(40, 240, "SUPER COBRA", 0xFFE0, 5);
        sc_text_direct(40, 320, msg, 0xF800, 3);
        sc_text_direct(40, 380, TR("START torna al menu", "START back to menu"), 0x8C51, 2);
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
//     memory[] (RAM emulata)           5.120
//     ay_buf + aud_out                   512
//     tiles + sprites + cmap          20.544   <- i buffer caldi da SD
//     fb (224x288x2)                 129.024   <- l'unico con ripiego in PSRAM
//     ------------------------------------------
//                                    175.680 byte su ~305.000
// Le due ROM (32 KB) stanno in PSRAM: il Z80 le legge una volta per fetch, non
// una per pixel.
// ⚠️ Come su FROGGER, i 129 KB del framebuffer sono appena SOPRA i ~120 KB oltre
// i quali su questa scheda il quadro si paga due volte (il caso POPEYE in
// [[feedback_ottimizzare_contando_accessi]]). Il ripiego in PSRAM c'e'; se un
// domani il margine sparisse, la mossa gia' nota e' rendere a BANDE.
static void sc_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)SC_W * SC_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();
    // scritta di caricamento unica per tutti gli ARCADE, centrata
    sc_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                   TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    memory = (uint8_t *)heap_caps_calloc(1, SC_MEM_SIZE, MALLOC_CAP_INTERNAL);
    if (!memory) sc_fatal(TR("RAM INTERNA ESAURITA", "INTERNAL RAM FULL"));
    // azzerata come lo erano i globali; se l'interna non basta, PSRAM
    scs = (ScScena *)heap_caps_calloc(1, sizeof(ScScena), MALLOC_CAP_INTERNAL);
    if (!scs) scs = (ScScena *)heap_caps_calloc(1, sizeof(ScScena), MALLOC_CAP_SPIRAM);
    if (!scs) sc_fatal(TR("RAM ESAURITA", "RAM FULL"));

    nmi_enable = 0; stars_enabled = 0; background_enable = 0;
    flip_x = flip_y = 0; soundlatch = 0;
    snd_irq_pending = 0; snd_irq_last = 0; snd_icnt = 0;
    sc_prot_state = 0; sc_prot_result = 0;
    ay_addr[0] = ay_addr[1] = 0;
    game_started = 0; active_sprites = 0; bullet_active = 0;
    star_count = 0; stars_initialized = false; frame_counter = 0;
    coin_prec = false; coin_read_pulse = 0;
    current_cpu = 0;

    if (!sc_load_all(err, sizeof(err))) sc_fatal(err);

#if SC_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    z80_bus_set(&SC_BUS);
    current_cpu = 0; ResetZ80(&cpu[0]); cpu[0].IAutoReset = 1; cpu[0].TrapBadOps = 0;
    current_cpu = 1; ResetZ80(&cpu[1]); cpu[1].IAutoReset = 1; cpu[1].TrapBadOps = 0;
    current_cpu = 0;

    bt_input_begin();

    // ⛔⛔⛔ L'AUDIO PRIMA DEL FRAMEBUFFER ([[feedback_audio_muto_e_ram_interna]]).
    // ⚠️ Ma la create resta DOPO il caricamento da SD, o il task audio girerebbe
    // su registri di chip non ancora azzerati.
    sc_audio_init();
    if (audio_ok) {
        // ⚠️ La create si CONTROLLA ([[feedback_stack_task_prenotato_per_primo]]).
        if (xTaskCreatePinnedToCore(sc_audio_task, "sc_audio", 4096,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            audio_ok = false;
    }

    fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    if (!fb || !gamebuf) sc_fatal(TR("MEMORIA VIDEO ESAURITA", "OUT OF VIDEO MEMORY"));
    memset(fb, 0, fb_sz); memset(gamebuf, 0, gb_sz);

    lcd.clear_fb_black();

    uint32_t fcount = 0;
    int64_t start_held_since = 0;

    for (;;) {
        const int64_t t0 = esp_timer_get_time();

        sc_run_frame();
        sc_render();
        sc_scale();
        sc_flush();
        if (ppa_direct) sc_vol_bar_pannello();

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

void supercobra_start(void)
{
    xTaskCreatePinnedToCore(sc_task, "supercobra", 16384, nullptr, 5, nullptr, 1);
}

// ---------------------------------------------------------------- testo
// Copia di `dk_text_direct`: scrive una riga blittandola da un buffer proprio,
// senza passare da `fb` (che in caricamento non esiste ancora).
#include "font8x8.h"
static void sc_text_direct(int x, int y, const char *s, uint16_t fg, int SCALA)
{
    if (SCALA < 1) SCALA = 1;
    int n = (int)strlen(s);
    if (n > 40) n = 40;
    const int W = n * 8 * SCALA, H = 8 * SCALA;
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
                const int px0 = (ci * 8 + col) * SCALA, py0 = row * SCALA;
                for (int dy = 0; dy < SCALA; dy++)
                    for (int dx = 0; dx < SCALA; dx++)
                        buf[(py0 + dy) * W + (px0 + dx)] = fg;
            }
        }
    }
    lcd.lcd_draw_bitmap(x, y, x + W, y + H, buf);
    heap_caps_free(buf);
}

// ============================================================================
// spaceinvaders.cpp — SPACE INVADERS (Midway, 1978) sul CABINATONE (ESP32-P4).
//
// ⭐⭐ NON E' UN PORTING NUOVO: e' la **trascrizione** di quello che gira su
//   `SPINNERINO PLUS WIFI\BACKUP SPINNERINO PLUS\SPINNERINO\machines\spaceinvaders\`
//   (bus, porte I/O, shift register, interrupt, mappa dei colori) e della sua
//   sintesi audio, che sta in `audio.cpp` -> `spaceinvaders_render_buffer()`.
//   ROM e logo dagli stessi header PROGMEM, bit per bit.
//
// L'hardware (MAME `src/mame/midway/mw8080bw.cpp`):
//   CPU     Intel 8080 @ 2 MHz — emulato sul core Z80 (l'8080 e' un
//           sottoinsieme dello Z80), due interrupt per quadro: RST 08 a meta'
//           schermo e RST 10 al vblank
//   Video   bitmap **1 bit per pixel**, 7 KB di VRAM a 0x2400: niente tile,
//           niente sprite. Il colore non esiste sull'hardware — e' una
//           **pellicola colorata incollata sul vetro**, e infatti qui e' una
//           funzione delle sole righe (`si_colore_riga`)
//   Suono   tutto **discreto** (SN76477 + rete RC): non c'e' nessun chip da
//           emulare, si sintetizza
//   Schermo 224x256 **VERTICALE**
//
// ⛔ Le differenze rispetto al sorgente sono SOLO quelle che l'hardware di
//    destinazione impone, e sono TRE, tutte dichiarate:
//    1) **VIDEO NATIVO invece che trasposto.** Su SPINNERINO il framebuffer e'
//       orizzontale (256x224) e `render_row()` traspone. Qui l'area di gioco e'
//       gia' verticale: `fb` E' il quadro 224x256 e a girarlo pensa il PPA.
//       ⭐ La mappatura (pixel del giocatore -> bit della VRAM) e' presa da li'
//       ALLA LETTERA, solo scritta dritta invece che ruotata.
//    2) ⛔⛔ **COLORI BYTE-SWAPPED**: le tre costanti della pellicola sono nel
//       formato del display **SPI** dello SPINNERINO; il DSI le vuole native.
//       Si passa da `COL()`. Stessa trappola di 1942, Time Pilot e Galaga.
//    3) ⛔⛔⛔ **LA SINTESI AUDIO E' SCRITTA PER 24 kHz**, e qui l'I2S gira a 32:
//       vedi il blocco AUDIO piu' sotto. E' lo stesso difetto gia' trovato sul
//       WSG di Galaga, ma qui e' dappertutto (7515, 12000, 4528, 1600, 50, 360,
//       e i campioni a 12 kHz suonati due volte) — percio' invece di ritoccare
//       una dozzina di costanti si **genera a 24 kHz e si ricampiona**.
//    4) INPUT: `bt_get_buttons()` al posto di `input->buttons_get()`.
//
// ⭐ TUTTO IN FLASH, logo del menu compreso: la microSD non viene mai toccata.
// ============================================================================
// ⚡ L'IDE compila a -Os e qui passano il bus dell'8080 e il ciclo per pixel.
#pragma GCC optimize("O2")

#include <Arduino.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_cache.h"
#if __has_include("driver/ppa.h")
  #include "driver/ppa.h"
  #define SI_HAS_PPA 1
#else
  #define SI_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "audio_pce.h"
#include "spaceinvaders.h"

extern "C" {
#include "cpus/z80/Z80.h"
}
#include "z80_bus.h"

#include "machines/spaceinvaders/spaceinvaders_rom.h"          // 8 KB
#include "machines/spaceinvaders/spaceinvaders_dipswitches.h"  // SINV_DIP
#include "machines/spaceinvaders/spaceinvaders_samples.h"      // sparo + invasore
// ⚠️ `spaceinvaders_logo.h` NON si include qui: il logo del menu sta in
//    `machines/spaceinvaders/spaceinvaders_menu_logo.h` (gia' scalato a 513x220)
//    e lo usa `shmup_menu.cpp`. Includere anche l'originale 224x96 costerebbe
//    43 KB di flash per niente.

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
#define SI_W 224                        // il quadro nativo, VERTICALE
#define SI_H 256
#define SI_PANNELLO_GIRATO 1
#if SI_PANNELLO_GIRATO
  // `fb` e' GIA' verticale: va pre-ruotato in senso ORARIO perche' il monitor,
  // che gira ANTIORARIO, lo rimetta dritto -> il PPA (antiorario) fa **270**.
  // E' il verso di Galaga, Xevious, 1942 e Time Pilot.
  #define SI_ROT_PPA PPA_SRM_ROTATION_ANGLE_270
  #define SIW   672                     // 256 x 2,625 (asse Y del gioco)
  #define SIH   588                     // 224 x 2,625 (asse X del gioco)
#else
  #define SI_ROT_PPA PPA_SRM_ROTATION_ANGLE_0    // il fb e' gia' verticale
  #define SIW   448                     // 224 x 2
  #define SIH   512                     // 256 x 2
#endif
#define SI_OX ((LCD_H_RES - SIW) / 2)
#define SI_OY ((LCD_V_RES - SIH) / 2)
// ⭐ La scala e' 2,625 (42/16) come su tutti gli altri verticali: il PPA va a
//    passi di 1/16 e il lato corto del pannello (600) ospita i 224 px del gioco
//    -> 224 x 43/16 = 602, sfora. Il lato lungo avanza (672 su 1024) ma allargare
//    solo quello deformerebbe l'immagine.

#define FRAME_US 16667                  // 60 Hz

// ---------------------------------------------------------------- memoria
// `memory[]` copre 0x2000-0x3FFF: 1 KB di RAM di lavoro + 7 KB di VRAM.
#define RAM_OFFSET   0x2000
#define VRAM_OFFSET  0x0400
#define MEM_SIZE     0x2000

// 8080 @ 2 MHz, 60 fps -> ~33.333 stati T per quadro, divisi in due mezzi quadri
// con RST 08 (meta' schermo) e RST 10 (vblank). ⚠️ Numero trascritto.
#define INST_PER_HALFFRAME 2083

// ---------------------------------------------------------------- stato
static uint8_t  *memory = nullptr;
static uint16_t *fb = nullptr, *gamebuf = nullptr;
static size_t    fb_sz = 0, gb_sz = 0;
static void     *panel_fb = nullptr;
#if SI_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
static bool ppa_ok = false;
#endif
static bool ppa_direct = false;

static Z80      cpu;
static uint16_t shift_data = 0;         // shift register hardware (Midway)
static uint8_t  shift_amount = 0;
static uint8_t  last_coin = 0;          // fronte del gettone, per il suono
static uint8_t  game_started = 0;

// pulsanti: campionati UNA VOLTA per quadro (le porte I/O vengono lette molte
// volte e la lettura dev'essere coerente dentro il quadro)
static volatile uint8_t si_keys = 0;

// "registri" del suono: li scrive la CPU (core 1), li legge il task audio
// (core 0). [0] = porta 3, [1] = porta 5, [2] = gettone appena inserito.
static volatile uint8_t soundregs[4];

// ============================================================ bus 8080
// Trascritto alla lettera da rdZ80/wrZ80/inZ80/outZ80/opZ80 del sorgente.
static uint8_t si_op(uint16_t a)
{
    a &= 0x3FFF;                        // ⚠️ vedi si_rd
    if (a < 0x2000) return spaceinvaders_rom[a];
    return memory[a - RAM_OFFSET];
}

static uint8_t si_rd(uint16_t a)
{
    // ⚠️ La maschera a 0x3FFF e' quella del sorgente. Sull'hardware vero
    //    0x4000-0x5FFF e' un MIRROR della RAM, mentre cosi' finisce sulla ROM:
    //    non e' un mirror fedele. Resta com'e' perche' e' il codice che gira e
    //    il gioco quella finestra non la usa ([[feedback_porta_non_riprogettare]]).
    a &= 0x3FFF;
    if (a < 0x2000) return spaceinvaders_rom[a];
    return memory[a - RAM_OFFSET];
}

static void si_wr(uint16_t a, uint8_t v)
{
    a &= 0x3FFF;
    if (a < 0x2000) return;             // area ROM
    memory[a - RAM_OFFSET] = v;
    if (!game_started && a >= 0x2400 && a < 0x4000 && v != 0) game_started = 1;
}

static uint8_t si_in(uint16_t p)
{
    p &= 0xFF;
    switch (p) {
        case 0:
            return 0x0E;                // inutilizzata, per compatibilita' MAME
        case 1: {
            // bit0 GETTONE (attivo ALTO), bit1 START 2P, bit2 START 1P, bit3=1,
            // bit4 FUOCO, bit5 SINISTRA, bit6 DESTRA
            const uint8_t k = si_keys;
            uint8_t r = 0x08;
            if (k & B_COIN) {
                r |= 0x01;
                if (!last_coin) soundregs[2] = 1;   // suono del gettone, sul fronte
                last_coin = 1;
            } else {
                last_coin = 0;
            }
            if (k & B_EXTRA) r |= 0x02;
            if (k & B_START) r |= 0x04;
            if (k & B_FIRE)  r |= 0x10;
            if (k & B_LEFT)  r |= 0x20;
            if (k & B_RIGHT) r |= 0x40;
            return r;
        }
        case 2: {
            // DIP + comandi del 2° giocatore (qui gli stessi del 1°: c'e' un
            // solo pannello comandi)
            const uint8_t k = si_keys;
            uint8_t r = SINV_DIP;
            if (k & B_FIRE)  r |= 0x10;
            if (k & B_LEFT)  r |= 0x20;
            if (k & B_RIGHT) r |= 0x40;
            return r;
        }
        case 3:
            return (uint8_t)((shift_data >> (8 - shift_amount)) & 0xFF);
    }
    return 0x00;
}

static void si_out(uint16_t p, uint8_t v)
{
    p &= 0xFF;
    switch (p) {
        case 2: shift_amount = v & 0x07; break;
        case 3: soundregs[0] = v; break;    // UFO/sparo/esplosione/invasore/vita
        case 4: shift_data = (uint16_t)((shift_data >> 8) | ((uint16_t)v << 8)); break;
        case 5: soundregs[1] = v; break;    // marcia della flotta + UFO colpito
        case 6: break;                      // watchdog
    }
}

static const Z80Bus SI_BUS = { si_rd, si_wr, si_in, si_out, si_op };

// ============================================================ disegno
// ⛔⛔ Colori nel formato del display **SPI** dello SPINNERINO: byte-swapped.
// Si tengono le costanti del sorgente e si de-swappa qui, cosi' restano
// riconoscibili accanto all'originale.
#define COL(c) ((uint16_t)__builtin_bswap16((uint16_t)(c)))
#define COL_WHITE  0xFFFF
#define COL_GREEN  0xE007
#define COL_RED    0x00F8

// La "pellicola" colorata incollata sul vetro del cabinato: bande orizzontali
// nelle coordinate del GIOCATORE (y = 0 in alto).
static inline uint16_t si_colore_riga(int y)
{
    if (y < 32)  return COL(COL_WHITE);   // punteggio
    if (y < 64)  return COL(COL_RED);     // fascia dell'UFO
    if (y < 184) return COL(COL_WHITE);   // invasori
    if (y < 240) return COL(COL_GREEN);   // cannone e ripari
    return COL(COL_WHITE);                // crediti
}

// ⭐ MAPPATURA PRESA DAL SORGENTE, solo scritta dritta.
// Su SPINNERINO (`render_row`) e':
//     vram_row = vram + player_x * 32;  x_orig = 255 - player_y;
//     acceso = vram_row[x_orig >> 3] & (1 << (x_orig & 7));
// cioe' il pixel del giocatore (player_x, player_y) sta in
//     vram[player_x * 32 + ((255 - player_y) >> 3)], bit (255 - player_y) & 7.
// Qui `fb` E' il quadro del giocatore, quindi basta scrivere in
// fb[player_y * SI_W + player_x].
// ⚡ Si cicla sulle RIGHE (player_y) all'esterno: cosi' le scritture in `fb` sono
//    sequenziali e il colore e la maschera si calcolano una volta per riga.
//    In VRAM si legge a passo 32, ma sono 7 KB in tutto e stanno in cache.
static void si_render(void)
{
    memset(fb, 0, (size_t)SI_W * SI_H * 2);      // lo sfondo e' nero
    const uint8_t *vram = memory + VRAM_OFFSET;

    for (int y = 0; y < SI_H; y++) {
        const int x_orig = 255 - y;
        const uint8_t maschera = (uint8_t)(1 << (x_orig & 7));
        const uint16_t colore = si_colore_riga(y);
        const uint8_t *p = vram + (x_orig >> 3);
        uint16_t *dst = fb + (size_t)y * SI_W;
        for (int x = 0; x < SI_W; x++, p += 32)
            if (*p & maschera) dst[x] = colore;
    }
}

// ⛔⛔ La barra del volume va nella BANDA NERA del pannello, non dentro il
// gioco. Stessa funzione e stesse misure assolute di Galaga, Xevious e 1942.
static void si_vol_bar_pannello(void)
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

// ============================================================ audio: sintesi discreta
// Space Invaders non ha un chip sonoro: ha un SN76477 e una rete di componenti
// discreti. La sintesi qui sotto e' quella di SPINNERINO
// (`audio.cpp::spaceinvaders_render_buffer`, a sua volta basata su
// `mw8080bw_a.cpp` di MAME), **trascritta senza toccare un numero**.
//
// ⛔⛔⛔ E' SCRITTA PER 24 kHz. Non e' un dettaglio: 24000 e' il modulo
// dell'accumulatore del rumore, 12000 (= 24000/2) e' la soglia di TUTTI i
// generatori a onda quadra, 4528 e' 24000/5,3 Hz, 1600 e' 24000/15 Hz, 50 e 360
// sono durate in campioni, e i due campioni PCM stanno a **12 kHz** e vengono
// suonati due volte (`convert_si_samples.py`: `TARGET_RATE = 12000  # half rate
// ... playback at 24kHz = 2x each sample`).
// ⚠️ L'intestazione di `spaceinvaders_samples.h` dice «24kHz»: e' SBAGLIATA, lo
//    dice il generatore. Verificato invece di dedotto.
// Su SPINNERINO l'I2S gira davvero a 32 kHz ([[spinnerino_audio_i2s_32khz]]),
// quindi li' tutto questo suona un terzo troppo acuto e veloce.
//
// ✅ LA CURA SCELTA, e perche' questa e non un'altra: invece di ritoccare una
// dozzina di costanti — dodici occasioni di sbagliare su un suono gia' tarato —
// la sintesi resta **identica** e gira al SUO ritmo (24 kHz), e in mezzo si mette
// un ricampionatore lineare 3:4. Il rapporto e' esatto (24000/32000 = 3/4),
// quindi non c'e' deriva, e la parte "delicata" e' un blocco solo, isolato e
// verificabile. E' [[feedback_porta_non_riprogettare]] applicato all'audio:
// l'adattamento sta nell'AMBIENTE, non dentro il pezzo che funziona.
#define AUD_RATE      PCE_SAMPLERATE          // 32000, clock dell'I2S/ES8311
#define AUD_CHUNK     64
#define SI_SYNTH_RATE 24000                   // il ritmo per cui e' scritta la sintesi
// ⭐ Guadagno: la sintesi tosa a +/-500; x20 porta il picco a 10.000 su 32767,
//    cioe' lo stesso livello del WSG di Galaga (315 x 32 = 10.080).
#define AUD_GAIN      20

static int16_t *aud_out = nullptr;

// --- stato della sintesi (gli stessi campi di `emulation/audio.h`) -----------
static uint32_t si_noise_rng = 0x1FFFF;   // LFSR a 17 bit
static int      si_noise_clock = 0, si_noise_out = 0;
static uint32_t si_ufo_sweep = 0, si_ufo_cnt = 0;
static int      si_ufo_toggle = 1;
static int      si_shot_pos = 0, si_shot_playing = 0;
static uint32_t si_explo_cnt = 0;
static int      si_explo_env = 0;
static int      si_invhit_pos = 0, si_invhit_playing = 0;
static uint32_t si_fleet_cnt = 0;
static int      si_fleet_toggle = 1;
static uint32_t si_ufohit_cnt = 0, si_ufohit_warble = 0;
static int      si_ufohit_toggle = 1, si_ufohit_freq = 0;
static uint32_t si_coin_cnt = 0, si_coin_cnt2 = 0;
static int      si_coin_toggle = 1, si_coin_toggle2 = 1;
static int      si_coin_timer = 0, si_coin_env = 0;

// Un blocco di `n` campioni **a 24 kHz**. Corpo trascritto dal sorgente.
static void si_synth_block(int16_t *dst, int n)
{
    const uint8_t p3 = soundregs[0];
    const uint8_t p5 = soundregs[1];

    // marcia della flotta: si prende il bit attivo piu' alto -> frequenza
    static const int fleet_freq[4] = { 110, 80, 74, 66 };
    int fleet_f = 0;
    for (int b = 3; b >= 0; b--)
        if (p5 & (1 << b)) { fleet_f = fleet_freq[b]; break; }

    for (int i = 0; i < n; i++) {
        int value = 0;

        // rumore: LFSR a 17 bit, prese 4 e 16, clock 7515 Hz
        si_noise_clock += 7515;
        while (si_noise_clock >= SI_SYNTH_RATE) {
            si_noise_clock -= SI_SYNTH_RATE;
            const int bit = ((si_noise_rng >> 4) ^ (si_noise_rng >> 16)) & 1;
            si_noise_rng = ((si_noise_rng << 1) | bit) & 0x1FFFF;
            si_noise_out = (si_noise_rng >> 12) & 1;
        }

        // UFO: SN76477, triangolo SLF ~5,3 Hz che modula un VCO 1220-3700 Hz
        if (p3 & 0x01) {
            si_ufo_sweep = (si_ufo_sweep + 1) % 4528;      // 24000/5,3
            const int slf_pos = (si_ufo_sweep < 2264) ? (int)si_ufo_sweep
                                                      : (int)(4528 - si_ufo_sweep);
            const int vco_freq = 1220 + (int)((long)slf_pos * 2480 / 2264);
            si_ufo_cnt += vco_freq;
            if (si_ufo_cnt >= 12000) { si_ufo_cnt -= 12000; si_ufo_toggle = -si_ufo_toggle; }
            value += si_ufo_toggle * 60;
        } else {
            si_ufo_sweep = 0;
        }

        // SPARO: campione originale (12 kHz, ogni campione suonato due volte)
        if (p3 & 0x02) {
            if (!si_shot_playing) { si_shot_playing = 1; si_shot_pos = 0; }
            if ((si_shot_pos >> 1) < si_sample_shot_LEN) {
                value += si_sample_shot[si_shot_pos >> 1] * 3;
                si_shot_pos++;
            }
        } else {
            si_shot_playing = 0;
        }

        // GETTONE: tintinnio metallico, armato da soundregs[2]
        if (soundregs[2] && si_coin_timer == 0) {
            si_coin_timer = 360;                            // ~15 ms
            si_coin_env = 120;
            soundregs[2] = 0;
        }
        if (si_coin_timer > 0) {
            si_coin_cnt += 4500;                            // tono principale
            if (si_coin_cnt >= 12000) { si_coin_cnt -= 12000; si_coin_toggle = -si_coin_toggle; }
            si_coin_cnt2 += 9500;                           // armonico metallico
            if (si_coin_cnt2 >= 12000) { si_coin_cnt2 -= 12000; si_coin_toggle2 = -si_coin_toggle2; }
            value += (si_coin_toggle * si_coin_env + si_coin_toggle2 * (si_coin_env / 2)) / 2;
            si_coin_timer--;
            if ((si_coin_timer % 12) == 0 && si_coin_env > 5) si_coin_env--;
        }

        // ESPLOSIONE (il cannone): raffica di rumore con decadimento lento
        if (p3 & 0x04) {
            if (si_explo_env == 0) si_explo_env = 120;
            value += (si_noise_out ? 1 : -1) * si_explo_env;
            si_explo_cnt++;
            if (si_explo_cnt >= 50) {
                si_explo_cnt = 0;
                if (si_explo_env > 15) si_explo_env--;
            }
        } else {
            si_explo_env = 0;
            si_explo_cnt = 0;
        }

        // INVASORE COLPITO: campione originale, come lo sparo
        if (p3 & 0x08) {
            if (!si_invhit_playing) { si_invhit_playing = 1; si_invhit_pos = 0; }
            if ((si_invhit_pos >> 1) < si_sample_invhit_LEN) {
                value += si_sample_invhit[si_invhit_pos >> 1] * 3;
                si_invhit_pos++;
            }
        } else {
            si_invhit_playing = 0;
        }

        // MARCIA DELLA FLOTTA: il basso a quattro note che accelera
        if (fleet_f > 0) {
            si_fleet_cnt += fleet_f;
            if (si_fleet_cnt >= 12000) { si_fleet_cnt -= 12000; si_fleet_toggle = -si_fleet_toggle; }
            value += si_fleet_toggle * 90;
        }

        // UFO COLPITO: tono discendente ~2000 Hz con vibrato a ~15 Hz
        if (p5 & 0x10) {
            if (si_ufohit_freq == 0) si_ufohit_freq = 2000;
            si_ufohit_warble = (si_ufohit_warble + 1) % 1600;   // 24000/15
            const int warble_pos = (si_ufohit_warble < 800) ? (int)si_ufohit_warble
                                                            : (int)(1600 - si_ufohit_warble);
            int mod_freq = si_ufohit_freq + (warble_pos * 400 / 800 - 200);
            if (mod_freq < 100) mod_freq = 100;
            si_ufohit_cnt += mod_freq;
            if (si_ufohit_cnt >= 12000) { si_ufohit_cnt -= 12000; si_ufohit_toggle = -si_ufohit_toggle; }
            value += si_ufohit_toggle * 80;
            if (si_ufohit_freq > 300) si_ufohit_freq--;
        } else {
            si_ufohit_freq = 0;
            si_ufohit_warble = 0;
        }

        if (value >  500) value =  500;
        if (value < -500) value = -500;
        dst[i] = (int16_t)value;
    }
}

// --- ricampionatore 24 -> 32 kHz --------------------------------------------
// Interpolazione lineare con passo FISSO di 0,75 campioni di sintesi per
// campione di uscita (24000/32000). Lo stato e' due campioni consecutivi piu'
// la frazione: nessun caso particolare ai bordi dei blocchi, nessuna deriva.
#define SI_STEP ((uint32_t)(((uint64_t)SI_SYNTH_RATE << 16) / AUD_RATE))   // 49152
static int16_t  si_s0 = 0, si_s1 = 0;
static uint32_t si_ph = 0;
static int16_t  si_blk[64];
static int      si_blk_n = 0, si_blk_i = 0;

static int16_t si_prossimo_campione(void)
{
    if (si_blk_i >= si_blk_n) {
        si_synth_block(si_blk, (int)(sizeof(si_blk) / sizeof(si_blk[0])));
        si_blk_n = (int)(sizeof(si_blk) / sizeof(si_blk[0]));
        si_blk_i = 0;
    }
    return si_blk[si_blk_i++];
}

// Genera `frames` campioni STEREO (L=R) a 32 kHz. Tenuta separata dal task
// apposta: l'harness del PC la ESTRAE dal file vero e misura il suono offline
// ([[feedback_verify_against_source_not_copy]]).
static void si_audio_block(int16_t *out, int frames)
{
    for (int i = 0; i < frames; i++) {
        int v = si_s0 + (int)(((int)(si_s1 - si_s0) * (int)(si_ph >> 4)) >> 12);
        v *= AUD_GAIN;
        if (v >  32767) v =  32767;
        if (v < -32768) v = -32768;
        out[i * 2] = out[i * 2 + 1] = (int16_t)v;

        si_ph += SI_STEP;
        while (si_ph >= 0x10000) {
            si_ph -= 0x10000;
            si_s0 = si_s1;
            si_s1 = si_prossimo_campione();
        }
    }
}

static void si_audio_task(void *arg)
{
    (void)arg;
    audio_pce_begin();
    for (;;) {
        si_audio_block(aud_out, AUD_CHUNK);
        // la write BLOCCA finche' il DMA non ha consumato: e' il nostro orologio
        audio_pce_write(aud_out, AUD_CHUNK);
    }
}

// ============================================================ scala + blit
static void si_scale(void)
{
#if SI_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};
        op.in.buffer          = fb;
        op.in.pic_w           = SI_W; op.in.pic_h   = SI_H;
        op.in.block_w         = SI_W; op.in.block_h = SI_H;
        op.in.block_offset_x  = 0;    op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : SIW;
        op.out.pic_h          = direct ? LCD_V_RES : SIH;
        op.out.block_offset_x = direct ? SI_OX : 0;
        op.out.block_offset_y = direct ? SI_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = SI_ROT_PPA;
#if SI_PANNELLO_GIRATO
        // ⛔ le scale sono nel verso del GIOCO, la rotazione in quello
        //    dell'uscita: con 90/270 i due assi si INCROCIANO
        //    ([[ppa_srm_ordine_operazioni]]).
        op.scale_x            = (float)SIH / (float)SI_W;   // 2,625
        op.scale_y            = (float)SIW / (float)SI_H;   // 2,625
#else
        op.scale_x            = (float)SIW / (float)SI_W;
        op.scale_y            = (float)SIH / (float)SI_H;
#endif
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) { ppa_direct = direct; return; }
        ppa_ok = false;
    }
#endif
    // ripiego software: nessuna rotazione, serve solo a non lasciare nero
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)SI_W << 16) / SIW;
    const uint32_t ystep = ((uint32_t)SI_H << 16) / SIH;
    for (int y = 0; y < SIH; y++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)y * ystep) >> 16) * SI_W;
        uint16_t *dst = gamebuf + (size_t)y * SIW;
        uint32_t ux = 0;
        for (int x = 0; x < SIW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void si_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(SI_OX, SI_OY, SI_OX + SIW, SI_OY + SIH, gamebuf);
}

// ============================================================ esecuzione CPU
// Trascritto alla lettera: mezzo quadro, RST 08, mezzo quadro, RST 10.
static void si_run_frame(void)
{
    for (int i = 0; i < INST_PER_HALFFRAME; i++) StepZ80(&cpu);
    IntZ80(&cpu, INT_RST08);
    for (int i = 0; i < INST_PER_HALFFRAME; i++) StepZ80(&cpu);
    IntZ80(&cpu, INT_RST10);
}

// ============================================================ task
static void si_task(void *arg)
{
    (void)arg;
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)SI_W * SI_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)SIW * SIH * 2, 128);

    lcd.clear_fb_black();

    memory = (uint8_t *)heap_caps_calloc(1, MEM_SIZE, MALLOC_CAP_INTERNAL);
    if (!memory) esp_restart();

    memset((void *)soundregs, 0, sizeof(soundregs));
    shift_data = 0; shift_amount = 0; last_coin = 0; game_started = 0;
    // stato dell'audio da ripulire, o al RIENTRO nel gioco si ripartirebbe da
    // meta' campione ([[feedback_init_una_volta_sola_vs_rientro]])
    si_noise_rng = 0x1FFFF; si_noise_clock = 0; si_noise_out = 0;
    si_ufo_sweep = si_ufo_cnt = 0; si_ufo_toggle = 1;
    si_shot_pos = si_shot_playing = 0;
    si_explo_cnt = 0; si_explo_env = 0;
    si_invhit_pos = si_invhit_playing = 0;
    si_fleet_cnt = 0; si_fleet_toggle = 1;
    si_ufohit_cnt = si_ufohit_warble = 0; si_ufohit_toggle = 1; si_ufohit_freq = 0;
    si_coin_cnt = si_coin_cnt2 = 0; si_coin_toggle = si_coin_toggle2 = 1;
    si_coin_timer = si_coin_env = 0;
    si_s0 = si_s1 = 0; si_ph = 0; si_blk_n = si_blk_i = 0;

#if SI_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    z80_bus_set(&SI_BUS);
    ResetZ80(&cpu);
    cpu.IAutoReset = 1;
    cpu.TrapBadOps = 0;

    bt_input_begin();

    // ⛔⛔⛔ L'AUDIO PRIMA DEL FRAMEBUFFER ([[feedback_audio_muto_e_ram_interna]]),
    //    e l'esito della create si CONTROLLA
    //    ([[feedback_stack_task_prenotato_per_primo]]).
    aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (aud_out) {
        if (xTaskCreatePinnedToCore(si_audio_task, "si_audio", 4096,
                                    nullptr, 5, nullptr, 0) != pdPASS) {
            heap_caps_free(aud_out);
            aud_out = nullptr;
        }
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

        si_keys = bt_get_buttons();

        si_run_frame();
        si_render();
        si_scale();
        si_flush();
        if (ppa_direct) si_vol_bar_pannello();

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

void spaceinvaders_start(void)
{
    xTaskCreatePinnedToCore(si_task, "spaceinv", 16384, nullptr, 5, nullptr, 1);
}

// ============================================================================
// boblbobl.cpp — Bubble Bobble (Taito 1986, set "boblbobl") su CABINATONE.
//
// FASE 2: 2x Z80 (main + slave/video), memory map completa, banking 0xFB40,
// protezione PAL ic43, rendering a oggetti/colonne, input. Il terzo Z80 (sonoro)
// e i chip FM sono la FASE 3: qui i semafori del latch rispondono "pronto" cosi'
// il main non resta ad aspettare un sound CPU che non gira.
//
// ── PROVENIENZA ─────────────────────────────────────────────────────────────
// L'emulazione arriva dal porting SPINNERINO PLUS (stessa CPU, ESP32-P4), dove
// il gioco e' completo e verificato su hardware. L'involucro (ROM da SD, video
// DSI + PPA, input, pacing) e' quello di blktiger.cpp, che ha ESATTAMENTE la
// stessa geometria video (256x224 -> 784x588 4:3).
//
// ── VERIFICATO CONTRO IL SORGENTE MAME (non contro il porting) ──────────────
// src/mame/taito/bublbobl.cpp, machine_config boblbobl():
//   Z80 main 24MHz/4 = 6 MHz · Z80 sub 6 MHz · Z80 sound 24MHz/8 = 3 MHz
//   set_raw(6MHz, 384, 0,256, 264, 16,240) -> 59.1856 Hz, visibile 256x224
//     a partire dalla RIGA 16 del quadro (di qui BB_YOFF)
//   ⭐ e' il set BOOTLEG ad aggiungere l'IRQ di vblank al MAIN
//     ("m_maincpu->set_vblank_int(...irq0_line_hold)" sta in boblbobl(), non in
//     bublbobl_nomcu()): quindi IRQ0 va a main E slave.
//   YM2203 route 0.25 · YM3526 route 0.50 (FASE 3)
//   IN0: 0x01 LEFT, 0x02 RIGHT, 0x10 BUTTON2, 0x20 BUTTON1, 0x40 START1 tutti
//     ACTIVE **LOW**, ma 0x04 COIN2 e 0x08 COIN1 ACTIVE **HIGH** (al contrario
//     del Bubble Bobble originale: e' una particolarita' del bootleg).
// src/mame/taito/bublbobl_v.cpp, screen_update_bublbobl: indice PROM
//   prom+0x80+((gfx_num&0xe0)>>1), gfx_offs=(gfx_num&0x1f)*0x80 con |=0x1000 se
//   (gfx_num&0xa0)==0xa0, doppio ciclo 32x2, code = videoram[goffs] +
//   256*(videoram[goffs+1]&3) + 1024*(gfx_attr&0x0f).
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
  #define BB_HAS_PPA 1
#else
  #define BB_HAS_PPA 0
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
#include "boblbobl.h"

// I tre core sonori. fm.h/fmopl.h/emu2149.h sono C puro e NON hanno guardie
// __cplusplus: senza extern "C" i simboli verrebbero cercati decorati.
// ⭐ fm.c e' GIA' in root per Black Tiger e si condivide: verificato che non
// collide con fmopl.c (in entrambi tl_tab/sin_tab/lfo_pm_table/sample/eg_inc
// sono `static`, quindi private alla propria unita' di compilazione, e i simboli
// pubblici sono disgiunti: ym2203_* / ym3526_* / PSG_*).
extern "C" {
#include "fm.h"
#include "fmopl.h"
#include "emu2149.h"
}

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

// Il Z80 sonoro + YM2203 + YM3526 + SSG. A 0 il gioco resta completo ma muto
// (i semafori del latch rispondono "pronto", vedi bb_rd): utile per isolare un
// problema video da uno audio senza toccare altro.
#define BB_AUDIO 1

// ---------------------------------------------------------------- geometria
#define BB_W        256          // set_raw: 0..255 = TUTTA la larghezza
#define BB_H        224          // set_raw: righe 16..239
// ⭐ PRIMA RIGA VISIBILE: il quadro e' alto 256 e il gioco compone gli oggetti
// con wrap a 0xff; a schermo vanno le righe 16..239. Renderizzando da 0 si
// mostrerebbero 16 righe di overscan perdendone 16 in fondo.
#define BB_YOFF     16

// dimensione a schermo: la stessa di Black Tiger, stessa risoluzione nativa.
// 784x588 = 4:3 esatto (l'aspetto del monitor arcade, i pixel non sono quadrati)
// e riempie il 98% dell'altezza. scale_x = 49/16, scale_y = 42/16: multipli
// esatti del passo del PPA (1/16), nessuna approssimazione.
#define GW          784
#define GH          588
#define BB_OX       ((LCD_H_RES - GW) / 2)   // 120
#define BB_OY       ((LCD_V_RES - GH) / 2)   // 6

// PACING. 6 MHz / (384*264) = 59.1856 Hz -> 16897us per frame, e il frame dura
// esattamente 101376 cicli di Z80 (il pixel clock E' il clock della CPU).
// BB_SPEED_PCT: 100 = identico alla scheda vera.
#define BB_SPEED_PCT   100
#define FRAME_US       (16897 * 100 / BB_SPEED_PCT)

// ⭐⭐ RENDER A FRAME ALTERNI (1 = acceso).
// E' la stessa scelta con cui il porting SPINNERINO fa girare BENE questo gioco
// (`useVideoHalfRate()` + `freeRunEmulation()`): l'EMULAZIONE resta a 59,19 Hz
// — quindi gameplay e musica mantengono la velocita' giusta — mentre il video si
// aggiorna a ~30 Hz. Bubble Bobble e' 100% sprite e ridisegna comunque tutto a
// ogni frame: dimezzare render + scala + blit toglie di mezzo la voce piu' cara
// dopo le CPU, e sullo schermo non si nota (l'originale stesso muove gli sprite
// a passi grossi).
// A 0 si torna a rendere ogni frame.
// ⛔ (2026-09-30) La premessa qui sopra era SBAGLIATA: su SPINNERINO
// `useVideoHalfRate()` e' dichiarata ma NESSUNO la chiama — li' si disegna a
// ogni quadro, con l'emulazione sull'altro core. Ora a 0: si disegna ogni
// quadro in cui l'emulazione e' in orario, e si salta (mai due di fila) solo
// quando e' in ritardo.
#define BB_VIDEO_HALF_RATE 0
#define MAIN_CYC_FRAME 101376    // 384 * 264
#define SUB_CYC_FRAME  101376
#define SND_CYC_FRAME  50688     // 3 MHz -> meta'
// Fette di interleave fra main e slave, che si parlano via share1 e NMI.
// MAME usa un quantum da 6000 Hz (~101 fette/frame), ma e' un default di
// sicurezza: il porting SPINNERINO ne usa **16** e il gioco gira bene. Con 32
// si resta il doppio piu' fini di li' e si risparmiano 136 chiamate a ExecZ80
// per frame (ognuna ha il suo prologo). Deve restare multiplo di BB_INTERLEAVE.
#define NSLICE         32
// vblank_int scatta a vbstart = riga 240 su 264 totali
#define VBLANK_SLICE   (NSLICE * 240 / 264)

// ------------------------------------------------------------------- memoria
// ⭐ TUTTO allocato a RUNTIME, niente array statici: in questo binario
// convivono otto emulatori e un array statico occupa RAM INTERNA SEMPRE, anche
// mentre gira un altro gioco (e' cio' che ha rotto Ghouls quando ho aggiunto
// Gyruss con 10KB di .bss).
static uint8_t *rom_main = nullptr;   // 0x30000: 0x0000-0x7fff fisso + 8 banchi
static uint8_t *rom_sub  = nullptr;   // 0x8000
static uint8_t *rom_snd  = nullptr;   // 0x8000
static uint8_t *gfx      = nullptr;   // 16384 tile 8x8 4bpp, 1 byte/pixel = 1MB
static uint8_t *prom     = nullptr;   // 256: pilota le COLONNE degli sprite

// Puntatori usati dal bus per la ROM fissa di ciascuna CPU. Restano uguali ai
// rom_* (PSRAM): la copia in RAM interna e' stata PROVATA E REVOCATA, vedi la
// nota in bb_load().
static const uint8_t *rd_main = nullptr;
static const uint8_t *rd_sub  = nullptr;
static const uint8_t *rd_snd  = nullptr;

// RAM emulata (piccola e caldissima -> interna)
#define VRAM_SZ    0x2000    // videoram 0xc000-0xdcff + objectram 0xdd00-0xdfff:
                             // ⚠️ sono la STESSA SRAM da 8K e il rendering
                             // indicizza `goffs` fin oltre 0x1d00, quindi UN
                             // buffer solo (due separati = sprite rotti)
#define SHARE1_SZ  0x1800    // work RAM condivisa main<->slave 0xe000-0xf7ff
#define PALRAM_SZ  0x0200    // palette RAM 0xf800-0xf9ff
#define MISCRAM_SZ 0x0200    // work del bootleg 0xfc00-0xfdff
#define SNDRAM_SZ  0x1000    // RAM del Z80 sonoro 0x8000-0x8fff (FASE 3)
#define PAL565_SZ  (256 * 2)

static uint8_t  *vram    = nullptr;
static uint8_t  *share1  = nullptr;
static uint8_t  *palram  = nullptr;
static uint8_t  *miscram = nullptr;
static uint8_t  *sndram  = nullptr;
static uint16_t *pal565  = nullptr;   // palette gia' convertita in RGB565

// ---- stato macchina ----
static const uint8_t *rom_bank_ptr = nullptr;  // finestra 0x8000-0xbfff
static bool     sub_running  = false;   // bit4 di 0xFB40: lo slave parte in RESET
static uint8_t  video_enable = 0;       // bit6
static uint8_t  flipscreen   = 0;       // bit7
static uint8_t  ic43_a = 0, ic43_b = 0;
static uint32_t prot_rng = 0x12345678;  // machine().rand() del ic43_a_r

// DIP: 3 vite, "Game" English, difficolta' Normal (come il porting SPINNERINO)
static uint8_t  dsw0 = 0xFE;
static uint8_t  dsw1 = 0x3F;

// Latch main<->sonoro. ⚠️ TUTTO volatile: da qui in poi le due parti girano su
// CORE DIVERSI (emulazione sul 1, audio sul 0) e il compilatore non deve tenersi
// questi valori nei registri.
static volatile uint8_t main_to_sound = 0, sound_to_main = 0;
static volatile bool main_to_sound_pending = false;
static volatile bool sound_to_main_pending = false;
static volatile bool sound_reset = false;

static Z80 cpu[3];                      // 0 = main, 1 = slave/video, 2 = sonoro
static volatile int current_cpu = 0;

// contatori di vitalita': se restano a zero il ROM non sta girando davvero
static uint32_t w_vram, w_pal;

// ------------------------------------------------------------------- video
static uint16_t *fb      = nullptr;     // 256x224 RGB565 (render nativo)
static uint16_t *gamebuf = nullptr;     // 784x588 (solo se il PPA non c'e')
static size_t   fb_sz, gb_sz;

#if BB_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
#endif
static bool  ppa_ok = false;
static bool  ppa_direct = false;
static void *panel_fb = nullptr;
static bool  fb_internal = false;

// ============================================================ palette
// RGBx_444 BIG ENDIAN (MAME: set_format(RGBx_444, 256).set_endianness(BIG)):
//   byte0 = RRRRGGGG, byte1 = BBBBxxxx
// ⚠️ NIENTE byte-swap. Il porting SPINNERINO scambia i due byte perche' il suo
// pannello e' un ST7789 su SPI; qui il DSI vuole i valori NATIVI. E' la stessa
// trappola gia' pagata su Gyruss (dove le colormap arrivavano scambiate).
static inline void bb_update_palette(int idx)
{
    const uint8_t hi = palram[idx * 2], lo = palram[idx * 2 + 1];
    const uint8_t r = (hi >> 4) & 0x0f, g = hi & 0x0f, b = (lo >> 4) & 0x0f;
    // 4 bit -> 5/6 bit replicando i bit alti (palexpand<4> di MAME)
    pal565[idx] = (uint16_t)((((r << 1) | (r >> 3)) << 11) |
                             (((g << 2) | (g >> 2)) <<  5) |
                              ((b << 1) | (b >> 3)));
}

// ============================================================ banking
// 0xFB40 (bublbobl_m.cpp::bublbobl_bankswitch_w):
//   bit0-2 banco ROM: set_entry((data ^ 4) & 7)
//   bit4   /SBRES: 0 = slave tenuto in reset, 1 = corre
//   bit6   /BLACK: abilita il video
//   bit7   VHINV : flip schermo
static void bb_bankswitch(uint8_t data)
{
    rom_bank_ptr = rom_main + 0x10000 + ((data ^ 4) & 7) * 0x4000;

    const bool run = (data & 0x10) != 0;
    if (run && !sub_running) {           // rilascio del /RESET: lo slave riparte
        const int save = current_cpu;
        current_cpu = 1;
        ResetZ80(&cpu[1]);
        cpu[1].IRequest = INT_NONE; cpu[1].IAutoReset = 1; cpu[1].TrapBadOps = 0;
        current_cpu = save;
    }
    sub_running  = run;
    video_enable = data & 0x40;
    flipscreen   = data & 0x80;
}

// ============================================================ protezione ic43
// Il bootleg non ha l'MCU 68705: la protezione e' fatta da PAL (pal16r4.u36,
// pal16l8.u38/u4) ed e' una pura tabella di XOR. Port verbatim da MAME
// bublbobl_m.cpp — non e' "quasi giusto" che vada bene: se un solo XOR e'
// sbagliato il gioco si blocca a meta' livello.
static uint8_t bb_ic43_a_r(uint8_t offset)
{
    if (offset == 0) return ic43_a << 4;
    // machine().rand(): un xorshift32 qualunque va bene, serve solo che vari
    prot_rng ^= prot_rng << 13; prot_rng ^= prot_rng >> 17; prot_rng ^= prot_rng << 5;
    return prot_rng & 0xff;
}

static void bb_ic43_a_w(uint8_t offset)
{
    int res = 0;
    switch (offset) {
        case 0:
            if (~ic43_a & 8) res ^= 1;
            if (~ic43_a & 1) res ^= 2;
            if (~ic43_a & 1) res ^= 4;
            if (~ic43_a & 2) res ^= 4;
            if (~ic43_a & 4) res ^= 8;
            break;
        case 1:
            if (~ic43_a & 8) res ^= 1;
            if (~ic43_a & 2) res ^= 1;
            if (~ic43_a & 8) res ^= 2;
            if (~ic43_a & 1) res ^= 4;
            if (~ic43_a & 4) res ^= 8;
            break;
        case 2:
            if (~ic43_a & 4) res ^= 1;
            if (~ic43_a & 8) res ^= 2;
            if (~ic43_a & 2) res ^= 4;
            if (~ic43_a & 1) res ^= 8;
            if (~ic43_a & 4) res ^= 8;
            break;
        case 3:
            if (~ic43_a & 2) res ^= 1;
            if (~ic43_a & 4) res ^= 2;
            if (~ic43_a & 8) res ^= 2;
            if (~ic43_a & 8) res ^= 4;
            if (~ic43_a & 1) res ^= 8;
            break;
    }
    ic43_a = res;
}

static uint8_t bb_ic43_b_r(uint8_t offset)
{
    if (offset == 0) return ic43_b << 4;
    return 0xff;
}

static void bb_ic43_b_w(uint8_t offset, uint8_t data)
{
    static const int xorval[4] = { 4, 1, 8, 2 };
    ic43_b = (data >> 4) ^ xorval[offset & 3];
}

// ============================================================ input
// IN0 = 0xFF02. Da INPUT_PORTS_START(boblbobl), verificato sul sorgente MAME:
//   0x01 LEFT (AL) · 0x02 RIGHT (AL) · 0x04 COIN2 (**AH**) · 0x08 COIN1 (**AH**)
//   0x10 BUTTON2 (AL) · 0x20 BUTTON1 (AL) · 0x40 START1 (AL)
// Bubble Bobble ha un joystick a 2 vie (solo sinistra/destra) e due pulsanti:
// BUTTON1 = salto, BUTTON2 = bolla. Il bridge C6 fornisce FIRE e EXTRA, e in
// piu' si accetta SU come salto (comodo col d-pad).
static uint8_t in0 = 0xF3;

static void bb_read_inputs(void)
{
    const uint8_t b = bt_get_buttons();
    uint8_t r = 0xF3;                          // AL a riposo = 1, i due coin (AH) = 0
    if (b & B_LEFT)  r &= ~0x01;
    if (b & B_RIGHT) r &= ~0x02;
    if (b & B_COIN)  r |=  0x08;               // COIN1 e' ACTIVE HIGH
    if (b & B_FIRE)  r &= ~0x10;               // BUTTON2 = sputa la bolla
    if ((b & B_EXTRA) || (b & B_UP)) r &= ~0x20;   // BUTTON1 = salto
    if (b & B_START) r &= ~0x40;
    in0 = r;
}

// ============================================================ AUDIO
// I tre chip: YM2203 (fm.c: FM + timer) · YM3526 (fmopl.c: OPL, la musica) ·
// la sezione SSG dello YM2203, che fm.c NON emula e delega a callback (qui un
// PSG emu2149, come nel porting SPINNERINO).
// Girano nel TASK AUDIO sul core 0 INSIEME al Z80 sonoro — vedi bb_audio_task.
#define AUD_RATE      PCE_SAMPLERATE    // 32000 (clock I2S dell'ES8311)
#define YM_CLOCK      3000000           // 24MHz/8, per ENTRAMBI i chip (MAME)
#define SND_Z80_HZ    3000000           // Z80 sonoro: 24MHz/8
#define AUD_CHUNK     64                // campioni per blocco verso l'I2S (2 ms)
// ⭐ Ritmo della sezione sonora: gli STESSI valori del porting SPINNERINO, dove
// l'audio gira bene su hardware. 16 fette per frame e ~1250 iterazioni di
// stepping (x4 StepZ80 ciascuna) per il Z80 sonoro a 3 MHz.
#define BB_INTERLEAVE          16
#define BB_SND_ITER_PER_FRAME  1250
// Trim del TEMPO musicale: >1 = piu' LENTO. Il tick e' l'IRQ dei timer, quindi
// agisce sul loro periodo. 1.04 e' il valore tarato a orecchio su SPINNERINO.
#define BB_MUSIC_TEMPO 1.04f
// Guadagno del mix. MAME instrada YM2203 a 0.25 e YM3526 a 0.50, cioe' l'OPL
// pesa il doppio; la SSG fa parte dello YM2203 e va nella sua quota.
// Il DIVISORE finale e' tarato sulla MISURA fatta dall'harness (mk_bbsnd.py
// scrive un WAV e ne stampa picco e clippati), non a orecchio.
#define AUD_GAIN_NUM  2
#define AUD_GAIN_DEN  1

static void *ym2203_chip = nullptr;
static void *ym3526_chip = nullptr;
static void *psg_chip    = nullptr;
static uint8_t ssg_latch = 0;           // registro SSG latchato (callback fm.c)
static bool  audio_ok    = false;
static int32_t *fmbuf = nullptr, *oplbuf = nullptr;   // uscite dei due core
static int16_t *aud_out = nullptr;                    // PCM stereo per l'I2S

// NMI del sonoro: MAME e' un input_merger ALL_HIGH fra "NMI abilitata" e "c'e'
// un comando nel latch" -> si consegna sul FRONTE di salita dell'AND.
static volatile bool sound_nmi_enabled = false;
static bool sound_nmi_prev = false;

// ⭐⭐ Timer dell'OPL PILOTATI A MANO. VERIFICATO SUL SORGENTE: in fmopl.c le
// chiamate al timer handler sono **commentate** (righe 1599, 1606 e 2261), cioe'
// questo core NON auto-temporizza: senza intervento il bit7 dello status non si
// alza mai. E Bubble Bobble ci si appoggia — il ROM sonoro sta in polling su
// 0xA000 bit7 — quindi senza questo la musica non parte affatto.
// Si intercettano i registri 0x02 (timer1), 0x03 (timer2) e 0x04 (control) e si
// chiama ym3526_timer_over() al ritmo giusto: TimerBase = clock/72 e i reload
// valgono (256-N)*4 per il timer 1 e (256-N)*16 per il 2.
static uint8_t opl_reg = 0, opl_t1_val = 0, opl_t2_val = 0;
static bool    opl_t1_on = false, opl_t2_on = false;
static float   opl_t1_acc = 0, opl_t2_acc = 0, opl_t1_reload = 0, opl_t2_reload = 0;

// ⛔⭐⭐ ANCHE I TIMER DELLO YM2203 VANNO PILOTATI A MANO — il timer INTERNO di
// fm.c e' inservibile a questo clock. Dimostrazione (dal sorgente + dai byte del
// ROM, non a intuito):
//   INTERNAL_TIMER_A fa  `TAC -= (int)(freqbase*4096)`  a ogni campione, con
//   freqbase = (clock/rate)/pres = (3000000/32000)/144 = 0,651  ->  2667 per
//   campione. Il ROM programma il Timer A con N=336 (registri 0x24/0x25
//   calcolati da 0x0110: DE = 0x0150<<6), quindi TAC parte da 1024-336 = 688:
//   si esaurisce in 0,26 CAMPIONI invece dei ~528 che valgono i 16,5 ms veri.
//   Fattore 2048 di troppo.
// Effetto misurato con l'harness: 2040 IRQ/s invece di ~120, il Z80 sonoro non
// esce piu' dall'ISR, non elabora i comandi del main e non suona una nota (solo
// il registro 0x27 di ack, 6029 volte in 15 s).
// Percio' si passa un TimerHandler NON-NULL (che disattiva il timer interno,
// vedi le guardie `timer_handler==0` nelle due macro) e si contano i periodi
// qui, come fa il porting SPINNERINO che gira bene su hardware.
static bool  ym_tA_on = false, ym_tB_on = false;
static float ym_tA_period = 0, ym_tB_period = 0;   // in campioni
static float ym_tA_acc = 0, ym_tB_acc = 0;

// fm.c chiama questo handler con (canale, count, clock): count e' gia'
// moltiplicato per il prescaler dei timer, quindi il periodo in secondi e'
// count/clock e in campioni count*rate/clock.
static void bb_fm_timer(void *p, int c, int count, int clock)
{
    (void)p;
    if (clock <= 0) return;
    const bool on = (count > 0);
    const float per = on ? ((float)count / (float)clock) * (float)AUD_RATE : 0.0f;
    if (c == 0) { ym_tA_on = on; if (on) ym_tA_period = per; }
    else        { ym_tB_on = on; if (on) ym_tB_period = per; }
}

// ⭐ DA QUALE CPU ARRIVA LA CHIAMATA.
// Il Z80 sonoro gira DENTRO run_frame, nello stesso task dell'emulazione
// (schema del porting SPINNERINO, che su hardware suona), quindi basta
// `current_cpu` e NON serve discriminare per core: sul bus non c'e' nessun
// parallelismo da proteggere. Il task audio fa solo da CONSUMATORE del ring.
static inline bool is_audio_ctx(void) { return current_cpu == 2; }

// ---- ring buffer audio (SPSC) --------------------------------------------
// Produttore = il core dell'emulazione dentro gen_audio; consumatore = il task
// audio. E' l'unica cosa che attraversa i due core, e lo fa senza lock.
#define BB_RING 4096                     // potenza di 2
static int16_t *ring = nullptr;
static volatile uint32_t ring_head = 0;  // avanzato dal consumatore
static volatile uint32_t ring_tail = 0;  // avanzato dal produttore

// campioni da generare, calcolati sul TEMPO REALE trascorso: cosi' il tempo
// musicale resta giusto e il ring resta in equilibrio anche se run_frame non
// gira esattamente a 59,19 Hz
static uint32_t snd_accum = 0, bb_last_audio_us = 0;

#if BB_AUDIO
static inline uint8_t bb_ym2203_read(int a)  { return ym2203_chip ? ym2203_read(ym2203_chip, a) : 0xff; }
static inline uint8_t bb_ym3526_read(int a)  { return ym3526_chip ? ym3526_read(ym3526_chip, a) : 0xff; }
static inline void    bb_ym2203_write(int a, uint8_t v) { if (ym2203_chip) ym2203_write(ym2203_chip, a, v); }

// La scrittura all'OPL passa di qui per intercettare i registri dei timer
static void bb_ym3526_write(int a, uint8_t v)
{
    if (ym3526_chip) ym3526_write(ym3526_chip, a, v);
    if (a == 0) { opl_reg = v; return; }                 // porta indirizzo
    if (opl_reg == 0x02) opl_t1_val = v;
    else if (opl_reg == 0x03) opl_t2_val = v;
    else if (opl_reg == 0x04 && !(v & 0x80)) {           // bit7 = reset dei flag
        // ⚠️ Una volta avviato il timer si LASCIA correre (regola presa dal
        // porting SPINNERINO, dove l'audio gira bene su hardware): il driver
        // scrive 0x04=0x00 come parte dell'ACK del flag, e prenderlo per uno
        // stop vero fermerebbe la musica.
        if (v & 0x01) { if (!opl_t1_on) { opl_t1_reload = (256 - opl_t1_val) * 4.0f;  opl_t1_acc = 0; } opl_t1_on = true; }
        if (v & 0x02) { if (!opl_t2_on) { opl_t2_reload = (256 - opl_t2_val) * 16.0f; opl_t2_acc = 0; } opl_t2_on = true; }
    }
}
#endif  // BB_AUDIO

// ============================================================ callback Z80
// Tre CPU, un solo set di callback globali (il core Marat Fayzullin non passa
// contesto): il sonoro si riconosce dal core (is_audio_ctx), main e slave da
// current_cpu, aggiornato prima di ogni slice.
// >>> BB_BUS_BEGIN (estratto dall'harness: non spostare questo marcatore) <<<
static uint8_t bb_rd(uint16_t a)
{
    if (is_audio_ctx()) {                            // ---- SOUND (sound_map)
        if (a < 0x8000) return rd_snd[a];
        if (a < 0x9000) return sndram[a & 0x0fff];
#if BB_AUDIO
        if (a < 0xa000) return bb_ym2203_read(a & 1);
        if (a < 0xb000) return bb_ym3526_read(a & 1);
#else
        if (a < 0xb000) return 0xff;
#endif
        if (a < 0xc000) {
            switch (a & 3) {
                case 0:  main_to_sound_pending = false; return main_to_sound;
                case 1:  return 0xfc | (main_to_sound_pending ? 2 : 0)
                                     | (sound_to_main_pending ? 1 : 0);
                default: return 0xff;
            }
        }
        return 0xff;
    }
    if (current_cpu == 1) {                          // ---- SLAVE (subcpu_map)
        if (a < 0x8000) return rd_sub[a];
        if (a >= 0xe000 && a <= 0xf7ff) return share1[a - 0xe000];
        return 0xff;
    }
    // ---- MAIN (bootleg_map)
    if (a < 0x8000) return rd_main[a];
    if (a < 0xc000) return rom_bank_ptr[a - 0x8000];
    if (a < 0xe000) return vram[a - 0xc000];         // videoram + objectram
    if (a < 0xf800) return share1[a - 0xe000];
    if (a < 0xfa00) return palram[a - 0xf800];
    if (a < 0xfa80) {                                // 0xfa00 latch + semafori
        switch (a & 3) {
            case 0:  sound_to_main_pending = false; return sound_to_main;
#if BB_AUDIO
            case 1:  return 0xfc | (main_to_sound_pending ? 2 : 0)
                                 | (sound_to_main_pending ? 1 : 0);
#else
            // FASE 2: nessun sound CPU. Rispondere "niente in sospeso" evita
            // che il main resti in busy-wait su un interlocutore che non c'e'.
            case 1:  return 0xfc;
#endif
            default: return 0xff;
        }
    }
    if (a < 0xfc00) return 0xff;                     // watchdog/nmi/bank: write-only
    if (a < 0xfe00) return miscram[a - 0xfc00];
    if (a < 0xfe80) return bb_ic43_a_r(a & 3);
    if (a < 0xff00) return bb_ic43_b_r(a & 3);
    switch (a & 3) {                                 // 0xff00-0xff03
        case 0:  return dsw0;
        case 1:  return dsw1;
        case 2:  return in0;
        default: return 0xff;                        // IN1 (2o giocatore/tilt)
    }
}

static void bb_wr(uint16_t a, uint8_t v)
{
    if (is_audio_ctx()) {                            // ---- SOUND
        if (a >= 0x8000 && a < 0x9000) { sndram[a & 0x0fff] = v; return; }
#if BB_AUDIO
        if (a >= 0x9000 && a < 0xa000) { bb_ym2203_write(a & 1, v); return; }
        if (a >= 0xa000 && a < 0xb000) { bb_ym3526_write(a & 1, v); return; }
#endif
        if (a >= 0xb000 && a < 0xc000) {
            switch (a & 3) {
                case 0: sound_to_main = v; sound_to_main_pending = true; break;
                case 1: sound_nmi_enabled = true;  break;   // in_set  (MAME)
                case 2: sound_nmi_enabled = false; break;   // in_clear
            }
        }
        return;
    }
    if (current_cpu == 1) {                          // ---- SLAVE
        if (a >= 0xe000 && a <= 0xf7ff) share1[a - 0xe000] = v;
        return;
    }
    // ---- MAIN
    if (a < 0xc000) return;                          // ROM / ROM bancata
    if (a < 0xe000) { vram[a - 0xc000] = v; w_vram++; return; }
    if (a < 0xf800) { share1[a - 0xe000] = v; return; }
    if (a < 0xfa00) {                                // palette
        const int off = a - 0xf800;
        palram[off] = v; bb_update_palette(off >> 1); w_pal++;
        return;
    }
    if (a < 0xfa80) {
        switch (a & 3) {
            case 0: // il main deposita un comando: la NMI viene consegnata dal
                    // task audio sul fronte di salita di (abilitata && pendente)
                main_to_sound = v; main_to_sound_pending = true;
                break;
            case 3: // 0xfa03: reset del Z80 sonoro (v!=0 = tenuto in reset)
                if (v) {
                    if (!sound_reset) {
                        // il reset vero azzera anche i chip. Lo esegue il core
                        // dell'emulazione mentre il task audio potrebbe leggere:
                        // si alza PRIMA il flag, cosi' il task smette di far
                        // girare il sonoro e di toccare i chip.
                        sound_reset = true;
                        sound_nmi_enabled = false;
                        main_to_sound_pending = sound_to_main_pending = false;
                    }
                } else {
                    sound_reset = false;
                }
                break;
        }
        return;
    }
    if (a < 0xfb00) return;                          // watchdog: ignorato
    if (a < 0xfb40) {                                // 0xfb00: NMI allo slave
        if (sub_running) {
            const int save = current_cpu;
            current_cpu = 1;
            IntZ80(&cpu[1], INT_NMI);
            current_cpu = save;
        }
        return;
    }
    if (a < 0xfb80) { bb_bankswitch(v); return; }
    if (a < 0xfc00) return;
    if (a < 0xfe00) { miscram[a - 0xfc00] = v; return; }
    if (a < 0xfe80) { bb_ic43_a_w(a & 3); return; }
    if (a < 0xff00) { bb_ic43_b_w(a & 3, v); return; }
    // 0xff00+ : porte di input, sola lettura
}

// Il Bubble Bobble non usa lo spazio di I/O del Z80 (tutto e' memory-mapped).
static uint8_t bb_in(uint16_t p)  { (void)p; return 0xff; }
static void    bb_out(uint16_t p, uint8_t v) { (void)p; (void)v; }

// fetch opcode: nessuna separazione M1, ma il MAIN legge gli opcode dalla ROM
// (fissa o bancata) senza passare per la mappa
static uint8_t bb_op(uint16_t a)
{
    if (is_audio_ctx()) return (a < 0x8000) ? rd_snd[a] : bb_rd(a);
    if (current_cpu == 1) return (a < 0x8000) ? rd_sub[a] : bb_rd(a);
    if (a < 0x8000) return rd_main[a];
    if (a < 0xc000) return rom_bank_ptr[a - 0x8000];
    return bb_rd(a);
}
// >>> BB_BUS_END <<<

static const Z80Bus bb_bus = { bb_rd, bb_wr, bb_in, bb_out, bb_op };

// ============================================================ render
// Bubble Bobble e' 100% SPRITE: niente tilemap, niente scroll. Gli oggetti
// stanno in objectram (vram+0x1d00) e ciascuno descrive una COLONNA di tile
// pescati dalla videoram; la PROM a71-25.41 dice, riga per riga, se saltare la
// riga (bit3), se aprire una nuova colonna (bit2) e quale sotto-offset usare
// (bit0-1).
//
// Differenza rispetto al porting SPINNERINO: li' si componeva un `indexfb`
// 256x256 di indici palette e lo si convertiva in un secondo passaggio. Qui si
// scrive DIRETTAMENTE in fb (RGB565, gia' ritagliato alle righe 16..239): si
// risparmiano 64KB di RAM interna e un passaggio su 57.000 pixel per frame.
// >>> BB_RENDER_BEGIN (estratto dall'harness: non spostare questo marcatore) <<<
static uint32_t px_drawn;                 // pixel effettivamente scritti (misura)

static inline void bb_draw_tile(int code, int color, int flipx, int flipy,
                                int x, int y)
{
    // ⭐ Estremi calcolati UNA volta invece di testare ogni pixel: il ciclo
    // interno girava ~78.000 volte per frame con due confronti a pixel. Chi e'
    // fuori quadro non entra proprio (stessa tecnica di blktiger.cpp).
    if (x <= -8 || x >= BB_W) return;
    const int qy0 = y, qy1 = y + 8;
    if (qy1 <= BB_YOFF || qy0 >= BB_YOFF + BB_H) return;

    const uint8_t *tile = gfx + (size_t)(code & 0x3fff) * 64;
    const uint16_t *cp  = pal565 + color * 16;
    const int tx0 = (x < 0) ? -x : 0;
    const int tx1 = (x + 8 > BB_W) ? (BB_W - x) : 8;
    const int ty0 = (qy0 < BB_YOFF) ? (BB_YOFF - qy0) : 0;
    const int ty1 = (qy1 > BB_YOFF + BB_H) ? (BB_YOFF + BB_H - qy0) : 8;

    // ⭐ La grafica sta in PSRAM (1 MB, non ci starebbe in interna) e qui la si
    // legge un byte per volta: e' l'accesso piu' frequente del frame. Nel caso
    // COMUNE — tile interamente dentro lo schermo e senza specchio — si leggono
    // gli 8 pixel della riga come DUE word da 32 bit invece di 8 byte: gli
    // accessi alla PSRAM passano da 8 a 2 per riga. Le righe sono allineate a 8
    // byte (ogni tile e' 64 byte a partire da gfx), quindi la lettura a 32 bit
    // e' lecita.
    const bool intero = (tx0 == 0 && tx1 == 8 && !flipx);
    for (int ty = ty0; ty < ty1; ty++) {
        const uint8_t *trow = tile + (flipy ? (7 - ty) : ty) * 8;
        uint16_t *drow = fb + (size_t)(y + ty - BB_YOFF) * BB_W + x;
        if (intero) {
            uint32_t w = *(const uint32_t *)trow;
            for (int tx = 0; tx < 4; tx++) {
                const uint8_t pen = (uint8_t)(w >> (tx * 8));
                if (pen != 15) { drow[tx] = cp[pen]; px_drawn++; }
            }
            w = *(const uint32_t *)(trow + 4);
            for (int tx = 0; tx < 4; tx++) {
                const uint8_t pen = (uint8_t)(w >> (tx * 8));
                if (pen != 15) { drow[tx + 4] = cp[pen]; px_drawn++; }
            }
        } else if (flipx) {
            for (int tx = tx0; tx < tx1; tx++) {
                const uint8_t pen = trow[7 - tx];
                if (pen != 15) { drow[tx] = cp[pen]; px_drawn++; }
            }
        } else {
            for (int tx = tx0; tx < tx1; tx++) {
                const uint8_t pen = trow[tx];
                if (pen != 15) { drow[tx] = cp[pen]; px_drawn++; }
            }
        }
    }
}

static void bb_render(void)
{
    // bitmap.fill(255): il pen 255 e' il colore di sfondo, non il nero fisso.
    // Riempimento a 32 bit = due pixel per scrittura: 28.672 store invece di
    // 57.344. (fb e' allineato a 128 byte, quindi l'accesso a 32 bit e' lecito.)
    const uint16_t bgc = pal565[255];
    const uint32_t bgc2 = ((uint32_t)bgc << 16) | bgc;
    uint32_t *p32 = (uint32_t *)fb;
    for (size_t i = 0; i < (size_t)BB_W * BB_H / 2; i++) p32[i] = bgc2;
    px_drawn = 0;
    if (!video_enable) return;

    const uint8_t *objectram = vram + 0x1d00;        // 0xdd00-0xdfff
    int sx = 0;
    for (int offs = 0; offs < 0x300; offs += 4) {
        // gli oggetti azzerati non si disegnano (e non fanno avanzare sx)
        if (objectram[offs] == 0 && objectram[offs + 1] == 0 &&
            objectram[offs + 2] == 0 && objectram[offs + 3] == 0) continue;

        const int gfx_num  = objectram[offs + 1];
        const int gfx_attr = objectram[offs + 3];
        const uint8_t *prom_line = prom + 0x80 + ((gfx_num & 0xe0) >> 1);

        int gfx_offs = (gfx_num & 0x1f) * 0x80;
        if ((gfx_num & 0xa0) == 0xa0) gfx_offs |= 0x1000;

        const int sy = -(int)objectram[offs + 0];

        for (int yc = 0; yc < 32; yc++) {
            if (prom_line[yc / 2] & 0x08) continue;              // NEXT: riga saltata
            if (!(prom_line[yc / 2] & 0x04)) {                   // nuova colonna
                sx = objectram[offs + 2];
                if (gfx_attr & 0x40) sx -= 256;
            }
            for (int xc = 0; xc < 2; xc++) {
                const int goffs = gfx_offs + xc * 0x40 + (yc & 7) * 0x02
                                + (prom_line[yc / 2] & 0x03) * 0x10;
                const int code  = vram[goffs] + 256 * (vram[goffs + 1] & 0x03)
                                + 1024 * (gfx_attr & 0x0f);
                const int color = (vram[goffs + 1] & 0x3c) >> 2;
                int flipx = vram[goffs + 1] & 0x40;
                int flipy = vram[goffs + 1] & 0x80;
                int x = sx + xc * 8;
                int y = (sy + yc * 8) & 0xff;        // il quadro e' alto 256: wrap
                if (flipscreen) {
                    x = 248 - x; y = 248 - y;
                    flipx = !flipx; flipy = !flipy;
                }
                bb_draw_tile(code, color, flipx, flipy, x, y);
            }
        }
        sx += 16;
    }
}
// >>> BB_RENDER_END <<<

// barra del volume: disegnata DENTRO fb come ultima cosa del frame, cosi'
// passa per la scala e il blit insieme all'immagine di gioco. Disegnarla dopo,
// sul framebuffer del pannello, la farebbe lampeggiare.
static void bb_draw_vol_bar(void)
{
    if (!bt_vol_mode()) return;
    const int BW = 200, BH = 9, BX = (BB_W - BW) / 2, BY = 4;
    const int vfill = BW * bt_vol_pct() / 100;
    for (int y = 0; y < BH; y++) {
        uint16_t *row = fb + (size_t)(BY + y) * BB_W + BX;
        for (int x = 0; x < BW; x++) {
            const bool bordo = (y < 1 || y >= BH - 1 || x < 1 || x >= BW - 1);
            row[x] = bordo ? 0xFFFF : (x < vfill ? 0x07E0 : 0x2104);
        }
    }
}

// ============================================================ scala + blit
static void bb_scale(void)
{
#if BB_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};
        op.in.buffer          = fb;
        op.in.pic_w           = BB_W;  op.in.pic_h   = BB_H;
        op.in.block_w         = BB_W;  op.in.block_h = BB_H;
        op.in.block_offset_x  = 0;     op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        // uscita DIRETTA nel framebuffer del pannello: il PPA scrive il gioco
        // gia' al suo posto e si salta del tutto la copia intermedia
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? BB_OX : 0;
        op.out.block_offset_y = direct ? BB_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = PPA_SRM_ROTATION_ANGLE_0;
        op.scale_x            = (float)GW / (float)BB_W;   // 3.0625 = 49/16
        op.scale_y            = (float)GH / (float)BB_H;   // 2.625  = 42/16
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) {
            ppa_direct = direct;
            return;
        }
        ppa_ok = false;                    // fallito: da qui in poi software
    }
#endif
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)BB_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)BB_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)y * ystep) >> 16) * BB_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void bb_flush(void)
{
    if (ppa_direct) return;                // il PPA ha gia' scritto nel pannello
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(BB_OX, BB_OY, BB_OX + GW, BB_OY + GH, gamebuf);
}

// ============================================================ testo / errori
static void bb_text_direct(int x, int y, const char *s, uint16_t fg, int SC)
{
    const int n = (int)strlen(s);
    const int W = n * 8 * SC, H = 8 * SC;
    if (W <= 0 || x + W > LCD_H_RES) return;
    uint16_t *buf = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_INTERNAL);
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
                for (int dy = 0; dy < SC; dy++)
                    for (int dx = 0; dx < SC; dx++)
                        buf[(size_t)(row * SC + dy) * W + (ci * 8 + col) * SC + dx] = fg;
            }
        }
    }
    lcd.lcd_draw_bitmap(x, y, x + W, y + H, buf);
    heap_caps_free(buf);
}

static void bb_fatal(const char *msg)
{
    lcd.clear_fb_black();
    bb_text_direct(60, 200, TR("BUBBLE BOBBLE - ERRORE", "BUBBLE BOBBLE - ERROR"), 0xF800, 4);
    bb_text_direct(60, 280, msg, 0xFFFF, 2);
    bb_text_direct(60, 340, TR("Lanciare romconv_boblbobl.py e copiare", "Run romconv_boblbobl.py and copy"), 0x8C51, 2);
    bb_text_direct(60, 370, TR("la cartella boblbobl in /boblbobl/ sulla SD.", "the boblbobl folder to /boblbobl/ on the SD."), 0x8C51, 2);
    bb_text_direct(60, 430, TR("FIRE = torna al menu", "FIRE = back to menu"), 0xFFE0, 2);
    uint8_t prev = bt_get_buttons();
    for (;;) {
        const uint8_t b = bt_get_buttons(), e = b & ~prev; prev = b;
        if (e & (B_FIRE | B_START)) break;
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    esp_restart();
}

// ============================================================ caricamento SD
static uint32_t bb_crc32(const uint8_t *p, size_t n)
{
    static uint32_t tab[256];
    static bool init = false;
    if (!init) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            tab[i] = c;
        }
        init = true;
    }
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) c = tab[(c ^ p[i]) & 0xff] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

// CRC32 stampati da romconv_boblbobl.py: una copia troncata sulla SD deve dare
// un errore leggibile, non uno schermo nero.
struct BbFile { const char *path; size_t len; uint32_t crc; uint8_t **dst; uint32_t caps; };

static bool bb_load(char *err, size_t errlen)
{
    const BbFile F[] = {
        { "/sdcard/boblbobl/main.bin",  0x30000,  0x18ABF5B7, &rom_main, MALLOC_CAP_SPIRAM },
        { "/sdcard/boblbobl/sub.bin",   0x08000,  0xAE11A07B, &rom_sub,  MALLOC_CAP_SPIRAM },
        { "/sdcard/boblbobl/audio.bin", 0x08000,  0x4F9A26E8, &rom_snd,  MALLOC_CAP_SPIRAM },
        { "/sdcard/boblbobl/prom.bin",  0x00100,  0x2D0F8545, &prom,     MALLOC_CAP_INTERNAL },
        { "/sdcard/boblbobl/gfx.bin",   0x100000, 0x8F2E10E8, &gfx,      MALLOC_CAP_SPIRAM },
    };
    if (!sd_mount_ready()) { snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED")); return false; }

    for (unsigned i = 0; i < sizeof(F) / sizeof(F[0]); i++) {
        if (!*F[i].dst) {
            *F[i].dst = (uint8_t *)heap_caps_malloc(F[i].len, F[i].caps);
            if (!*F[i].dst && F[i].caps == MALLOC_CAP_INTERNAL)
                *F[i].dst = (uint8_t *)heap_caps_malloc(F[i].len, MALLOC_CAP_SPIRAM);
            if (!*F[i].dst) { snprintf(err, errlen, TR("MEMORIA ESAURITA (%s)", "OUT OF MEMORY (%s)"), F[i].path); return false; }
        }
        if (sd_read_exact(F[i].path, *F[i].dst, F[i].len) != F[i].len) {
            snprintf(err, errlen, TR("MANCA/ERRATO %s", "MISSING/BAD %s"), F[i].path);
            return false;
        }
        const uint32_t c = bb_crc32(*F[i].dst, F[i].len);
        if (c != F[i].crc) {
            snprintf(err, errlen, TR("CRC %s: %08lX invece di %08lX", "CRC %s: %08lX instead of %08lX"),
                     F[i].path, (unsigned long)c, (unsigned long)F[i].crc);
            return false;
        }
    }

    // ⛔ REVOCATA (2026-07-28) la copia delle tre ROM calde in RAM INTERNA.
    // L'idea era di risparmiare sui fetch, ma il guadagno era **stimato, mai
    // misurato**, e sul device il risultato e' PEGGIORATO: quei 96 KB di RAM
    // interna servono ai buffer DMA dell'I2S, agli stack e al resto del sistema,
    // e toglierli costa piu' di quanto il fetch da PSRAM faccia risparmiare.
    // Il codice caldo sta comunque in gran parte nei BANCHI (0x8000-0xbfff), che
    // in interna non ci starebbero mai. Si legge tutto dalla PSRAM, come fa
    // Black Tiger che a 70 fps ci sta comodo.
    rd_main = rom_main; rd_sub = rom_sub; rd_snd = rom_snd;
    return true;
}

// ---- RAM emulata: allocata a runtime, azzerata come lo era il .bss ----
static bool bb_alloc(char *err, size_t errlen)
{
    struct { void **dst; size_t n; const char *what; } R[] = {
        { (void **)&vram,    VRAM_SZ,    "vram"    },
        { (void **)&share1,  SHARE1_SZ,  "share1"  },
        { (void **)&palram,  PALRAM_SZ,  "palram"  },
        { (void **)&miscram, MISCRAM_SZ, "miscram" },
        { (void **)&sndram,  SNDRAM_SZ,  "sndram"  },
        { (void **)&pal565,  PAL565_SZ,  "pal565"  },
#if BB_AUDIO
        // buffer audio: piccoli e usati a 32 kHz, quindi RAM interna
        { (void **)&fmbuf,   AUD_CHUNK * sizeof(int32_t), "fmbuf"   },
        { (void **)&oplbuf,  AUD_CHUNK * sizeof(int32_t), "oplbuf"  },
        { (void **)&aud_out, AUD_CHUNK * 2 * sizeof(int16_t), "aud_out" },
        { (void **)&ring,    BB_RING * sizeof(int16_t),   "ring"    },
#endif
    };
    for (unsigned i = 0; i < sizeof(R) / sizeof(R[0]); i++) {
        if (*R[i].dst) { memset(*R[i].dst, 0, R[i].n); continue; }
        *R[i].dst = heap_caps_calloc(1, R[i].n, MALLOC_CAP_INTERNAL);
        if (!*R[i].dst) { snprintf(err, errlen, TR("RAM INTERNA ESAURITA (%s)", "INTERNAL RAM FULL (%s)"), R[i].what); return false; }
    }
    return true;
}

// ============================================================ audio: i chip
#if BB_AUDIO
// ---- sezione SSG dello YM2203 ----
// fm.c non la emula e la delega a queste callback; con callback vuote si perde
// tutta la parte a onde quadre, cioe' gli EFFETTI. Qui c'e' un PSG emu2149.
// ⚠️ le callback devono esistere anche se no-op: fm.c fa
// `OPN->ST.SSG->set_clock(...)` SENZA null-check e andrebbe in crash.
// Semantica (da fm.c): write(p,0,v) = indirizzo del registro, write(p,a!=0,v) =
// dato, read(p) = valore del registro latchato.
static void bb_ssg_setclock(void *p, int clock)
{
    (void)p;
    if (psg_chip && clock > 0) PSG_setClock((PSG *)psg_chip, (uint32_t)clock);
}
static void bb_ssg_write(void *p, int addr, int data)
{
    (void)p;
    if (!psg_chip) return;
    if (addr == 0) ssg_latch = (uint8_t)data;
    else PSG_writeReg((PSG *)psg_chip, ssg_latch, (uint32_t)data);
}
static int  bb_ssg_read(void *p)
{
    (void)p;
    return psg_chip ? PSG_readReg((PSG *)psg_chip, ssg_latch) : 0;
}
static void bb_ssg_reset(void *p) { (void)p; if (psg_chip) PSG_reset((PSG *)psg_chip); }
static const ssg_callbacks bb_ssg_cb = {
    bb_ssg_setclock, bb_ssg_write, bb_ssg_read, bb_ssg_reset
};

// ⭐ LINEA IRQ DEL Z80 SONORO = OR DEI DUE CHIP (MAME: INPUT_MERGER_ANY_HIGH,
// YM2203 su in_w<0> e YM3526 su in_w<1>).
// ⛔⭐⭐ Si usano le CALLBACK dei chip, NON la lettura del registro di stato.
// Leggendo lo stato la linea risultava **sempre asserita**: il bit 7 dello
// status dell'OPL, una volta alzato dal suo timer, non torna giu' da solo, e
// cosi' l'ISR veniva richiamata di continuo e restava impigliata nel suo
// polling iniziale (`LD A,(0x9000); AND 3; JR Z` a 0x01A0), misurato al 70% del
// tempo del sonoro. Le callback riproducono la linea vera, che il chip
// **abbassa** quando il flag viene acquisito.
// Per lo YM2203 la callback funziona davvero: `ym2203_reset_chip` chiama
// `FM_IRQMASK_SET(&OPN->ST, 0x03)`, quindi l'irqmask e' impostata (per il solo
// YM2203 di fm.c la nota di Black Tiger non vale).
static volatile int sound_irq_ym2203 = 0, sound_irq_ym3526 = 0;
static void bb_fm_irq(void *p, int irq)  { (void)p; sound_irq_ym2203 = irq; }
static void bb_opl_irq(void *p, int irq) { (void)p; sound_irq_ym3526 = irq; }

// ⚠️ Linea A LIVELLO, non a fronte: finche' un chip la tiene asserita e il Z80
// ha IFF_1, l'interrupt si ripresenta (IntZ80 azzera IFF_1 da solo, e il
// gestore lo riabilita con EI/RETI).
static inline bool bb_snd_irq_line(void)
{
    return (sound_irq_ym2203 || sound_irq_ym3526);
}

// genera `n` campioni e li accoda nel RING (consumato dal task audio)
static void bb_gen_samples(int n, int pos)
{
    (void)pos;
    if (n <= 0 || !ring) return;
    if (n > AUD_CHUNK) n = AUD_CHUNK;
    // ⚠️ DUE puntatori, non uno: sia ym2203_update_one sia ym3526_update_one
    // leggono buffer[0] E buffer[1] e scrivono in entrambi anche se il chip e'
    // mono. Con un array di un solo elemento, buffer[1] pesca oltre la fine
    // dell'array e ci scrive dentro i campioni = memoria corrotta a ogni blocco.
    FMSAMPLE  *fmb[2]  = { (FMSAMPLE *)fmbuf,  (FMSAMPLE *)fmbuf  };
    OPLSAMPLE *oplb[2] = { (OPLSAMPLE *)oplbuf, (OPLSAMPLE *)oplbuf };
    memset(fmbuf,  0, sizeof(int32_t) * n);
    memset(oplbuf, 0, sizeof(int32_t) * n);
    if (ym2203_chip) ym2203_update_one(ym2203_chip, fmb,  n);
    if (ym3526_chip) ym3526_update_one(ym3526_chip, oplb, n);

    // timer dell'OPL, che il core non fa avanzare da solo (vedi bb_ym3526_write):
    // TimerBase = clock/72, quindi ogni campione vale (clock/72)/rate unita'
    const float OPL_TB_PER_SAMPLE = ((float)YM_CLOCK / 72.0f) / (float)AUD_RATE / BB_MUSIC_TEMPO;
    if (ym3526_chip && opl_t1_on && opl_t1_reload > 0) {
        opl_t1_acc += n * OPL_TB_PER_SAMPLE;
        while (opl_t1_acc >= opl_t1_reload) { opl_t1_acc -= opl_t1_reload; ym3526_timer_over(ym3526_chip, 0); }
    }
    if (ym3526_chip && opl_t2_on && opl_t2_reload > 0) {
        opl_t2_acc += n * OPL_TB_PER_SAMPLE;
        while (opl_t2_acc >= opl_t2_reload) { opl_t2_acc -= opl_t2_reload; ym3526_timer_over(ym3526_chip, 1); }
    }
    // e i timer dello YM2203, per lo stesso motivo (vedi bb_fm_timer): il timer
    // interno di fm.c scatterebbe 2048 volte troppo in fretta.
    if (ym2203_chip && ym_tA_on && ym_tA_period > 0) {
        ym_tA_acc += n;
        const float pa = ym_tA_period * BB_MUSIC_TEMPO;
        while (ym_tA_acc >= pa) { ym_tA_acc -= pa; ym2203_timer_over(ym2203_chip, 0); }
    }
    if (ym2203_chip && ym_tB_on && ym_tB_period > 0) {
        ym_tB_acc += n;
        const float pb = ym_tB_period * BB_MUSIC_TEMPO;
        while (ym_tB_acc >= pb) { ym_tB_acc -= pb; ym2203_timer_over(ym2203_chip, 1); }
    }

    // Mix e pesi: gli STESSI del porting SPINNERINO, dove suona bene
    // (l'OPL pesa il doppio del FM, come le route 0.50 / 0.25 di MAME).
    PSG *psg = (PSG *)psg_chip;
    uint32_t tail = ring_tail;
    const uint32_t head = ring_head;
    for (int i = 0; i < n; i++) {
        const int32_t ssg = psg ? PSG_calc(psg) : 0;
        int32_t s = (fmbuf[i] >> 1) + oplbuf[i] + (ssg << 1);
        s >>= 1;                                   // gain master
        s = s * AUD_GAIN_NUM / AUD_GAIN_DEN;
        if (s >  32767) s =  32767;
        else if (s < -32768) s = -32768;
        const uint32_t nt = (tail + 1) & (BB_RING - 1);
        if (nt == head) break;                     // ring pieno: niente overrun
        ring[tail] = (int16_t)s;
        tail = nt;
    }
    ring_tail = tail;
}

// estrae fino a n campioni dal ring (chiamata dal task audio). SPSC lock-free.
static int bb_audio_pop(int16_t *out, int n)
{
    uint32_t head = ring_head;
    const uint32_t tail = ring_tail;
    int got = 0;
    while (got < n && head != tail) {
        out[got++] = ring[head];
        head = (head + 1) & (BB_RING - 1);
    }
    ring_head = head;
    return got;
}

static void bb_audio_init(void)
{
    if (!psg_chip) psg_chip = PSG_new(YM_CLOCK / 2, AUD_RATE);   // set_clock lo aggiusta
    if (psg_chip)  PSG_reset((PSG *)psg_chip);
    // ⭐ TimerHandler = bb_fm_timer, NON NULL: cosi' fm.c NON usa il suo timer
    // interno (che a questo clock sbaglia di un fattore 2048, vedi bb_fm_timer)
    // e ci comunica invece il PERIODO, che contiamo noi in bb_gen_samples.
    // IRQHandler = NULL: la linea la leggiamo dal registro di stato
    // (bb_snd_irq_line), che e' la condizione vera dell'hardware.
    if (!ym2203_chip) ym2203_chip = ym2203_init(nullptr, YM_CLOCK, AUD_RATE,
                                                bb_fm_timer, bb_fm_irq, &bb_ssg_cb);
    if (ym2203_chip)  ym2203_reset_chip(ym2203_chip);
    if (!ym3526_chip) ym3526_chip = ym3526_init(YM_CLOCK, AUD_RATE);
    if (ym3526_chip) {
        ym3526_set_irq_handler(ym3526_chip, bb_opl_irq, nullptr);
        ym3526_reset_chip(ym3526_chip);
    }
    sound_irq_ym2203 = sound_irq_ym3526 = 0;
    if (!ym2203_chip || !ym3526_chip) return;
    audio_pce_begin();
    audio_ok = true;
}

// ---------------------------------------------------------------- task audio
// ⭐ Il Z80 SONORO GIRA QUI DENTRO, sul core 0, INSIEME ai suoi chip.
// Due motivi, entrambi gia' pagati altrove:
//  1. il costo (i due core FM sono la voce piu' cara) esce dal budget del frame;
//  2. soprattutto, il ROM sonoro POLLA IN TEMPO REALE i flag dei timer di
//     entrambi i chip (0xA000 bit7 dell'OPL e 0x9000 bit0-1 dello YM2203): se i
//     chip avanzassero su un altro core, o dopo lo stepping, l'ISR leggerebbe
//     flag stantii e la musica si fermerebbe. Tenendoli insieme e avanzando i
//     chip PRIMA di ogni fetta di CPU, l'ISR vede sempre valori aggiornati.
// audio_pce_write e' BLOCCANTE: e' lui l'orologio: 32000 campioni/s scandiscono
// il tempo del chip e della CPU sonora, come sulla scheda vera dove la sezione
// sonora e' indipendente dal video.
// Qui NON si emula nulla: il Z80 sonoro e i chip girano dentro run_frame, sul
// core dell'emulazione (vedi bb_run_frame). Questo task si limita a svuotare il
// ring e a passarlo all'I2S; audio_pce_write e' bloccante, quindi si autoregola
// sul DMA a 32 kHz. Se il ring e' in secca manda silenzio invece di ripetere il
// buffer precedente.
static void bb_audio_task(void *arg)
{
    (void)arg;
    for (;;) {
        if (!audio_ok) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }
        static int16_t mono[AUD_CHUNK];
        const int got = bb_audio_pop(mono, AUD_CHUNK);
        for (int i = 0; i < AUD_CHUNK; i++) {
            const int16_t v = (i < got) ? mono[i] : 0;
            aud_out[i * 2] = aud_out[i * 2 + 1] = v;      // mono -> stereo
        }
        audio_pce_write(aud_out, AUD_CHUNK);
    }
}
#endif  // BB_AUDIO

// ============================================================ esecuzione
// ⭐⭐⭐ SALTO DELL'ATTESA (idle-skip). E' LA leva di velocita' di questo gioco,
// e non e' stata indovinata: l'ha indicata l'ISTOGRAMMA DEGLI INDIRIZZI
// ESEGUITI dell'harness (`mk_bbtempi.py 1200 isto`), la stessa misura con cui
// si trovo' l'idle-skip di BATSUGUN ([[feedback_ottimizzare_contando_accessi]],
// caso 4). Il numero:
//     CPU PRINCIPALE: **56,7%** di TUTTI i fetch su UN indirizzo, 0x01ED
//     CPU SLAVE:      **93,3%** di TUTTI i fetch su UN indirizzo, 0x000A
// e nelle ROM vere, a quegli indirizzi, c'e' scritto:
//     main  0x01EC:  FB 18 FE       ->  EI ; JR $     (salta a se stesso)
//     slave 0x0009:  FB C3 0A 00    ->  EI ; JP $
// cioe' **le due CPU passano quasi tutto il quadro FERME ad aspettare il
// vblank**. Emularlo costa tempo vero e non produce niente: sono ~156.000 dei
// 253.000 cicli Z80 di ogni quadro, il **62%**.
//
// ⭐ PERCHE' SALTARLO E' *PROVABILMENTE* EQUIVALENTE, non «probabilmente»:
//  1. un salto a se' stesso non scrive memoria e non tocca l'I/O: l'unica cosa
//     che puo' tirarlo fuori di li' e' un interrupt;
//  2. in questo firmware l'interrupt di vblank arriva SOLO a `s == VBLANK_SLICE`,
//     cioe' **fra** una fetta e l'altra, mai dentro;
//  3. l'NMI che il main manda allo slave passa da `IntZ80`, che **cambia il PC
//     all'istante** (Z80.c: fa il PUSH e salta subito, non e' una coda) — quindi
//     appena arriva, il PC non e' piu' sul salto e il controllo qui sotto non
//     scatta piu'.
// Se all'inizio di una fetta il PC e' su un salto a se' stesso e `IRequest` e'
// vuoto, quella fetta e' un no-op: la si salta.
// ⭐ E la prova non e' un ragionamento: l'harness calcola un'IMPRONTA di tutti
//   i quadri resi e di tutto l'audio prodotto su 1.200 quadri, e dopo questa
//   modifica e' **identica** a prima ([[feedback_ottimizzare_contando_accessi]]
//   punto 4: se cambia un pixel non e' un'ottimizzazione, e' un bug).
//
// ⚠️ Il riconoscimento e' GENERICO — si guarda l'OPCODE, non un indirizzo
// scritto a mano: cosi' vale anche cambiando revisione di ROM e non e' una
// «costante del primo caso» ([[feedback_costante_del_primo_caso]]).
// ⚠️ `bb_op` e' una lettura pura di ROM: chiamarla non ha effetti collaterali.
// A 0 si torna al comportamento di prima (utile per confrontare, e per revocare
// in un numero solo se un domani desse noia).
#define BB_IDLE_SKIP 1
static inline bool bb_cpu_in_attesa(const Z80 *c)
{
#if !BB_IDLE_SKIP
    (void)c; return false;
#else
    if (c->IRequest != INT_NONE) return false;      // c'e' gia' qualcosa da servire
    if (c->IFF & IFF_HALT)       return true;       // HALT: aspetta e basta
    const uint16_t pc = c->PC.W;
    const uint8_t op = bb_op(pc);
    if (op == 0x18) return bb_op((uint16_t)(pc + 1)) == 0xFE;                 // JR $
    if (op == 0xC3) return (uint16_t)(bb_op((uint16_t)(pc + 1)) |
                                     (bb_op((uint16_t)(pc + 2)) << 8)) == pc; // JP $
    return false;
#endif
}

static void bb_run_frame(void)
{
    const int mslice = MAIN_CYC_FRAME / NSLICE;
    const int sslice = SUB_CYC_FRAME  / NSLICE;

#if BB_AUDIO
    // ⭐ Quanti campioni generare in questo frame: si guarda il TEMPO REALE
    // trascorso, non il conteggio dei frame. Cosi' il tempo musicale resta
    // giusto anche se run_frame non gira esattamente a 59,19 Hz, e il ring
    // resta in equilibrio col consumatore. (Schema del porting SPINNERINO.)
    const uint32_t now = (uint32_t)esp_timer_get_time();
    uint32_t elapsed = now - bb_last_audio_us;
    bb_last_audio_us = now;
    if (elapsed > 32000) elapsed = 32000;          // primo frame / singhiozzo
    snd_accum += elapsed * (AUD_RATE / 1000);
    int frame_samples = (int)(snd_accum / 1000);
    snd_accum %= 1000;
    const int snd_per = BB_SND_ITER_PER_FRAME / BB_INTERLEAVE;
#endif

    for (int s = 0; s < NSLICE; s++) {
        // ⭐ se la CPU e' ferma sul salto d'attesa, la fetta e' un no-op: si salta
        current_cpu = 0;
        if (!bb_cpu_in_attesa(&cpu[0])) ExecZ80(&cpu[0], mslice);
        // lo slave parte tenuto in RESET dal bit4 di 0xFB40: finche' il main non
        // lo rilascia non deve girare
        if (sub_running) {
            current_cpu = 1;
            if (!bb_cpu_in_attesa(&cpu[1])) ExecZ80(&cpu[1], sslice);
        }

#if BB_AUDIO
        // ---- sezione sonora, una fetta ogni NSLICE/BB_INTERLEAVE ----
        if ((s % (NSLICE / BB_INTERLEAVE)) == 0) {
            const int slice = s / (NSLICE / BB_INTERLEAVE);
            // 1) i CHIP avanzano PRIMA dello stepping del sonoro: il suo
            //    gestore polla in tempo reale i flag dei timer di entrambi
            //    (OPL 0xA000 bit7 e YM2203 0x9000 bit0-1). Se i chip avanzassero
            //    dopo, l'ISR leggerebbe flag stantii e la musica si fermerebbe.
            const int s0 = (int)((long)frame_samples * slice       / BB_INTERLEAVE);
            const int s1 = (int)((long)frame_samples * (slice + 1) / BB_INTERLEAVE);
            if (s1 > s0) bb_gen_samples(s1 - s0, 0);

            if (!sound_reset) {
                current_cpu = 2;
                // 2) NMI = comando nuovo nel latch, sul FRONTE di salita di
                //    (NMI abilitata && comando pendente) — input_merger ALL_HIGH.
                const bool nmi_line = sound_nmi_enabled && main_to_sound_pending;
                if (nmi_line && !sound_nmi_prev) IntZ80(&cpu[2], INT_NMI);
                sound_nmi_prev = nmi_line;
                // 3) stepping + IRQ. ⚠️ StepZ80 NON onora cpu[2].IRequest, quindi
                //    l'IRQ di livello va consegnato A MANO dopo OGNI gruppo di 4
                //    passi: la finestra in cui il main loop del sonoro tiene gli
                //    interrupt abilitati (fra l'EI di 0x0172 e il DI di 0x016E) e'
                //    breve, e controllandola una volta per fetta la si manca.
                for (int i = 0; i < snd_per; i++) {
                    StepZ80(&cpu[2]); StepZ80(&cpu[2]); StepZ80(&cpu[2]); StepZ80(&cpu[2]);
                    if (bb_snd_irq_line() && (cpu[2].IFF & IFF_1))
                        IntZ80(&cpu[2], INT_RST38);
                }
            }
        }
#endif

        // VBLANK: irq0_line_hold a ENTRAMBE le CPU (nel set bootleg anche il
        // main ce l'ha). Il Z80 e' in IM1 -> RST38.
        if (s == VBLANK_SLICE) {
            current_cpu = 0;
            if (cpu[0].IFF & IFF_1) IntZ80(&cpu[0], INT_RST38);
            if (sub_running) {
                current_cpu = 1;
                if (cpu[1].IFF & IFF_1) IntZ80(&cpu[1], INT_RST38);
            }
        }
    }
    current_cpu = 0;
}

// ============================================================ task
static void bb_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };

    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)BB_W * BB_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    // ⇒ IL FRAMEBUFFER SI ALLOCA PIU' IN BASSO, DOPO L'AUDIO. Vedi la nota li'.

    lcd.clear_fb_black();
    // scritta di caricamento unica per tutti i giochi ARCADE, centrata:
    // "LOADING...SD" = 12 caratteri x 8 px x scala 6 = 576 px di larghezza
    bb_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                   TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    if (!bb_alloc(err, sizeof(err))) bb_fatal(err);
    if (!bb_load(err, sizeof(err)))  bb_fatal(err);

#if BB_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif
    // il gamebuf serve SOLO se il PPA non scrive diretto nel pannello
    if (!ppa_ok || !panel_fb) {
        gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
        if (gamebuf) memset(gamebuf, 0, gb_sz);
    }

    // ---- reset hardware ----
    for (int i = 0; i < 256; i++) pal565[i] = 0;
    ic43_a = ic43_b = 0; prot_rng = 0x12345678;
    flipscreen = video_enable = 0; sub_running = false;
    main_to_sound = sound_to_main = 0;
    main_to_sound_pending = sound_to_main_pending = false;
    sound_reset = false;

    z80_bus_set(&bb_bus);
    for (int i = 0; i < 3; i++) {
        current_cpu = i; ResetZ80(&cpu[i]);
        cpu[i].IRequest = INT_NONE; cpu[i].IAutoReset = 1; cpu[i].TrapBadOps = 0;
    }
    current_cpu = 0;
    // come il /RESET vero: il latch 0xFB40 va a 0 -> banco (0^4)&7 = 4, slave
    // in reset (bit4=0), video spento (bit6=0)
    bb_bankswitch(0x00);

    bt_input_begin();

#if BB_AUDIO
    // Chip + Z80 sonoro girano dentro run_frame (core 1, con l'emulazione);
    // questo task sul core 0 fa solo da consumatore del ring verso l'I2S.
    // Se l'init fallisce si gioca muti, non si blocca niente.
    ring_head = ring_tail = snd_accum = 0;
    bb_last_audio_us = (uint32_t)esp_timer_get_time();
    sound_nmi_enabled = false; sound_nmi_prev = false;
    bb_audio_init();
    if (audio_ok) {
        // ⭐ esito CONTROLLATO: lo stack di un task non ha ripiego in PSRAM, e
        // una create fallita in silenzio accusa la cosa sbagliata
        // ([[feedback_stack_task_prenotato_per_primo]]).
        if (xTaskCreatePinnedToCore(bb_audio_task, "bb_audio", 4096,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            audio_ok = false;
    }
    if (!audio_ok) {
        char m[64];
        snprintf(m, sizeof m, TR("AUDIO KO - RAM INTERNA LIBERA %luK, MAX %luK", "AUDIO KO - FREE INTERNAL RAM %luK, MAX %luK"),
                 (unsigned long)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                 (unsigned long)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
        bb_text_direct(40, LCD_V_RES / 2 + 80, m, 0xF800, 3);
        vTaskDelay(pdMS_TO_TICKS(4000));
    }
#endif

    // ---- E SOLO ORA IL FRAMEBUFFER (spostato qui il 2026-08-13) ----------
    // ⛔⛔ Stava in cima al task. Su Ghouls lo stesso ordine ha fatto sparire
    // l'audio senza che nessuno toccasse il suo codice: e' bastato che i giochi
    // aggiunti al binario consumassero qualche KB di globali. Qui pesa ancora di
    // piu' che altrove, perche' fm.c porta ~162 KB di tabelle statiche e le
    // tabelle OPL vogliono la RAM interna per stare in tempo
    // ([[feedback_ottimizzare_contando_accessi]], caso Bubble Bobble). Il
    // framebuffer un ripiego in PSRAM ce l'ha, loro no
    // ([[feedback_audio_muto_e_ram_interna]]). Margine da 80 a 48 KB.
    const size_t free_int_kb = heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024;
    if (free_int_kb > fb_sz / 1024 + 48)
        fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    fb_internal = (fb != nullptr);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    if (!fb) esp_restart();
    memset(fb, 0, fb_sz);

    lcd.clear_fb_black();          // toglie la scritta di caricamento

    int64_t start_held_since = 0;
    uint32_t fcount = 0;
    int64_t due = esp_timer_get_time() + FRAME_US;   // scadenza ASSOLUTA del quadro
    bool saltato = false;                            // il quadro prima non e' stato disegnato

    for (;;) {
        bb_read_inputs();
        bb_run_frame();          // l'emulazione gira SEMPRE a 59,19 Hz
#if BB_VIDEO_HALF_RATE
        // il video un frame su due (vedi BB_VIDEO_HALF_RATE): l'emulazione non
        // rallenta, si aggiorna meno spesso lo schermo
        const bool disegna = ((fcount & 1) == 0);
#else
        // si disegna se l'emulazione e' IN ORARIO; se e' in ritardo si salta il
        // disegno per recuperare, ma mai due volte di fila (= mai sotto i ~30 fps
        // del vecchio mezzo quadro)
        const bool disegna = saltato || esp_timer_get_time() < due;
#endif
        saltato = !disegna;
        if (disegna)
        {
            bb_render();
            bb_draw_vol_bar();
            bb_scale();
            bb_flush();
        }

        // USCITA: START TENUTO 3 SECONDI (FIRE e START sono pulsanti di gioco).
        // Stessa convenzione di Black Tiger / Space Ace / Dragon's Lair.
        if (bt_get_buttons() & B_START) {
            if (!start_held_since) start_held_since = esp_timer_get_time();
            else if (esp_timer_get_time() - start_held_since >= 3000000) break;
        } else start_held_since = 0;

        // pacing a 59.1856 Hz a scadenza ASSOLUTA (due += FRAME_US): un quadro
        // lungo si recupera nei successivi invece di rallentare gioco e musica
        int64_t left = due - esp_timer_get_time();
        if (left > 2000) vTaskDelay(pdMS_TO_TICKS((left - 1000) / 1000));
        while (esp_timer_get_time() < due) { /* rifinitura */ }
        due += FRAME_US;
        if (esp_timer_get_time() - due > 100000)     // molto indietro: si riallinea
            due = esp_timer_get_time() + FRAME_US;
        // ⚠️ Respiro per il watchdog: `vTaskDelay(1)`, non `taskYIELD()`, ed
        // esplicito. Su SPINNERINO questo stesso gioco faceva **reboot** perche'
        // il task IDLE restava a secco (task_wdt) — e `taskYIELD()` non lo
        // alimenta. Ogni 8 frame invece che ogni 64: il busy-wait del pacing
        // tiene il core occupato, e cedere di rado non basta.
        if ((++fcount & 7) == 0) vTaskDelay(1);
    }

    lcd.clear_fb_black();
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

void boblbobl_start(void)
{
    // stack generoso: in fase 3 i core FM ne consumano parecchio (lezione del
    // task emulazione dello SPINNERINO, dove 4KB causavano reboot)
    xTaskCreatePinnedToCore(bb_task, "boblbobl", 16384, nullptr, 5, nullptr, 1);
}

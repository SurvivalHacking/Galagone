// ============================================================================
// fantasy.cpp — FANTASY (SNK / Rock-Ola 1981) sul CABINATONE, menu GIOCHI ARCADE.
//
// Driver: MAME `src/mame/snk/snk6502.cpp` + `snk6502_v.cpp` + `snk6502_a.cpp`,
// letti alla FONTE:
//   GAME( 1981, fantasyu, 0, fantasy, fantasyu, fantasy_state, empty_init, ROT90,
//         "SNK (Rock-Ola license)", "Fantasy (US)", MACHINE_IMPERFECT_SOUND | ...)
//   M6502 a 11,289 MHz / 8 = 1,411 MHz, ⭐ con UNO STATO D'ATTESA su ogni
//     lettura sopra $3FFF (`highmem_r`: `adjust_icount(-1)`), fetch compresi
//   screen.set_raw(11.289 MHz / 2, 360, 0, 256, 262, 0, 224)
//     -> **256x224** visibili, ROT90; 5.644.500 / (360 x 262) = 59,84 Hz,
//        quadro di **16.710 us**, **23.580 cicli** di CPU (90 per riga)
//   IRQ a inizio vblank, `HOLD_LINE` (resta pendente finche' la CPU lo accetta);
//   NMI dal gettone.
//   Suono: il chip snk6502 di NIBBLER (tre voci che leggono una ROM di note,
//   41,6 Hz) + la bomba (circuito discreto) + la VOCE HD38880, che MAME non
//   sintetizza: suona 12 CAMPIONI (ft_voi-0..b) scelti dall'indirizzo che il
//   gioco manda a $2400. Qui gli stessi 12 campioni, dalla SD.
//
// ⭐ Il MOTORE e' quello di NIBBLER (stessa scheda, gia' confermato sul
// cabinato), e anche la CPU e' LA SUA COPIA del core (vedi `snk6502_cpu.h`:
// una seconda copia costerebbe globali). Da MAME, oltre a Nibbler:
//   1) il BANCO dei caratteri dello sfondo: bit 3 di $2103, INVERTITO
//      (`bank = (~data & 0x08) >> 3`) — Nibbler lo forza, Fantasy lo cambia;
//   2) il COLORE DI FONDO: bit 0..2 di $2103 sostituiscono il pen 0 di OGNI
//      colore dello sfondo con `palette_val[4 * backcolor + 0x20]`;
//   3) lo SCROLL X/Y dello sfondo ($2200/$2300): il primo piano non scorre;
//   4) lo STATO D'ATTESA sopra $3FFF: SPINNERINO girava a 15.000 cicli «a
//      orecchio», qui 23.580 cicli veri piu' un ciclo per lettura alta;
//   5) l'IRQ di vblank TENUTO: il core ne ha solo uno che si butta se la CPU ha
//      il flag I alzato (`irq6502_safe`); qui resta pendente e lo si consegna
//      dopo la prima istruzione che lo permette ([[feedback_irq_di_livello_non_si_scarta]]);
//   6) la VOCE, dal protocollo di `snk6502_sound_device::speech_w()`.
// Il quadro si disegna nel verso di MAME (256x224 orizzontale) e lo gira il
// PPA di 180 gradi, ancorandosi a GOINDOL e ARKANOID (ROT90 con buffer
// orizzontale, gia' confermati sul cabinato).
//
// ⛔⛔⛔ NESSUNO STATO GLOBALE: tutto sta in `FnStato`, allocata quando il gioco
// parte ([[feedback_pce_lento_globali_soglia_vram]]).
// ============================================================================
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
  #define FN_HAS_PPA 1
#else
  #define FN_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "audio_pce.h"
#include "sd_rom.h"
#include "font8x8.h"
#include "fantasy.h"
#include "snk6502_cpu.h"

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
// Il quadro NATIVO e' 256x224 ORIZZONTALE, come lo rende MAME prima della ROT90.
// ⭐ Lo gira il PANNELLO (`verticale = true`) piu' il PPA a 180 gradi: la
// corrispondenza gia' MISURATA su questa console e' «MAME ROT90 con buffer
// nativo orizzontale -> PPA 180» (GOINDOL, ARKANOID, MAZINGER Z). Il pixel non
// e' quadro: 256 campioni sui 4 del tubo, 224 sui 3 -> le scale di GIGAS e
// TERRA CRESTA, stesso quadro 256x224: 49/16 e 42/16 -> 784x588, 3:4 ESATTO.
#define FN_W   256
#define FN_H   224
#define GW     784
#define GH     588
#define FN_OX  ((LCD_H_RES - GW) / 2)   // 120
#define FN_OY  ((LCD_V_RES - GH) / 2)   // 6

// 1.000.000 x 360 x 262 / 5.644.500 = 16.710 us; la CPU va a pixel/4.
#define FRAME_US        16710
#define FN_CYC_RIGA     90
#define FN_RIGHE        262
#define FN_VB_INIZIO    224

// DSW (ATTIVO ALTO) di `INPUT_PORTS_START( fantasyu )`:
//   bit 0 = 1 UPRIGHT (a 0 il gioco legge il giocatore 2 e la mongolfiera
//   «vola da sola»), bit 1..3 moneta, bit 4..5 vite (0 = 3), bit 6 bonus
//   moneta, bit 7 continue (0 = si').
// ⚠️ Il default di fabbrica della moneta e' 2 GETTONI = 1 CREDITO (0x02): qui
// 1 GETTONE = 1 CREDITO (0x00), come tutti gli altri giochi della console e
// come il porting SPINNERINO. E' l'unico DIP scelto, e lo si dichiara.
#ifndef FN_DSW
#define FN_DSW 0x01
#endif
// Quanti quadri il bit del gettone resta BASSO (vedi `fn_run_frame`).
#define FN_COIN_QUADRI 4

// La RAM del gioco: tutto lineare da $0000 a $1FFF
#define FN_MEM_VRAM2   0x0400  // $0400-$07FF  codici del PRIMO PIANO
#define FN_MEM_VRAM    0x0800  // $0800-$0BFF  codici dello SFONDO
#define FN_MEM_CRAM    0x0C00  // $0C00-$0FFF  attributi di colore
#define FN_MEM_CGRAM   0x1000  // $1000-$1FFF  generatore di caratteri (primo piano)
#define FN_MEM_TOTAL   0x2000

// I dati dalla SD (romconv_fantasy.py)
#define FN_ROM_SIZE    0x9000              // $3000-$BFFF
#define FN_BG_SIZE     (512 * 8 * 2)
#define FN_SND_SIZE    0x1800
#define FN_PAL_SIZE    (64 * 2)
#define FN_VOCI        12

// ---------------------------------------------------------------- audio: costanti
// Il chip snk6502 e' quello di NIBBLER, con le sue costanti gia' provate
// ([[nibbler_cabinatone_port]]): il passo del tono come FORMULA della fonte
// (set_music_freq(43000)) e l'avanzamento a 41,6 Hz (set_music_clock(1/41.6),
// che in MAME e' proprio del dispositivo di Fantasy).
#define AUD_RATE    PCE_SAMPLERATE       // 32000
#define AUD_CHUNK   64
#define FN_STEP_SCALE ((uint32_t)((43000ULL * 8 * 65536) / AUD_RATE))
#define FN_TONE_EXPIRE (AUD_RATE * 10 / 416)
#define FN_BOMB_LEN (AUD_RATE / 4)
// ⭐ I LIVELLI nel rapporto di MAME: le tre voci escono a `put_int(data, 3768)`
// e i campioni della voce a fondo scala 32768, entrambi instradati a 0.5. Un
// punto di voce vale quindi 3768/32768 = 0,115 punti di tono. Con le voci a
// FN_GAIN_TONI = 6 (Nibbler ne usa 12, ma Nibbler non parla), la voce va a
// 6 x 0,115 = 0,69 -> 177/256. Misurati sul banco: nessuna tosatura.
#ifndef FN_GAIN_TONI
#define FN_GAIN_TONI  6
#endif
// ⭐ 27/09, richiesta dell'utente dopo il flash («abbassa un po' la voce»):
// 177 (rapporto di MAME) -> 112 (-4 dB): «non e' quello il parametro», cioe'
// non si sentiva. MISURATO isolando la voce (partita con e senza): a 112 la
// voce aveva RMS 5.000-11.700 contro 3.000-4.000 di musica ed effetti, ancora
// 2-3 volte sopra. -> 56 = -10 dB da MAME, voce al livello della musica.
// ⚠️ E' l'UNICO punto dove i campioni della voce entrano nel mix.
#ifndef FN_GAIN_VOCE
#define FN_GAIN_VOCE  56                 // /256
#endif

// Aggancio per il banco offline: vuoto nel firmware (zero byte, zero cicli).
#ifndef FN_SPIA_VOCE
#define FN_SPIA_VOCE(i) do { } while (0)
#endif

struct FnVoce {
    unsigned int base, offset, mask, sample_cur, sample_step;
    short form[16];
    bool  mute;
};

// ⛔⛔⛔ TUTTO lo stato del gioco (vedi la testata).
struct FnStato {
    uint8_t  *memory;
    uint8_t  *rom;              // 36 KB   RAM interna (la legge ogni fetch)
    uint16_t *bg;               //  8 KB   RAM interna
    uint8_t  *snd;              //  6 KB   RAM interna
    uint16_t *pal;              // 128 B   RAM interna
    int16_t  *voce;             // ~1,2 MB PSRAM
    uint32_t  voce_tab[FN_VOCI][2];
    uint16_t *fb, *gamebuf;
    size_t    fb_sz, gb_sz;

    uint8_t   scroll_x, scroll_y, ctrl_reg;
    bool      coin_prev;
    uint8_t   coin_impulse;
    volatile bool irq_pendente;

    // voce HD38880 (lato Z... lato 6502: il protocollo di speech_w)
    uint8_t   hd_cmd, hd_byte;
    uint32_t  hd_addr;

    // contatori per il banco
    uint32_t  n_irq, n_irq_attesi, n_flip, n_voce, n_wait;

#if FN_HAS_PPA
    ppa_client_handle_t ppa;
    bool      ppa_ok;
#endif
    bool      ppa_direct;
    void     *panel_fb;
    int       vol_ultimo;

    // --- audio: vive sul task AUDIO (core 0) ---
    FnVoce    v[3];
    unsigned int bomb_active;
    bool      bomb_prev, sound0_stop_on_rollover;
    int       avanzamento;
    uint32_t  bomb_lfsr;
    volatile int voce_cmd;      // -1 niente, 0..11 parti, 99 ferma (dal 6502)
    volatile bool voce_attiva;  // la legge il 6502 (START non riparte se suona)
    int       voce_idx;
    uint32_t  voce_pos;
    bool      audio_ok;
    int16_t  *aud_out;
};
static FnStato *fs = nullptr;

#define memory     (fs->memory)
#define fb         (fs->fb)
#define gamebuf    (fs->gamebuf)
#define fb_sz      (fs->fb_sz)
#define gb_sz      (fs->gb_sz)
#if FN_HAS_PPA
#define ppa        (fs->ppa)
#define ppa_ok     (fs->ppa_ok)
#endif
#define ppa_direct (fs->ppa_direct)
#define panel_fb   (fs->panel_fb)
#define audio_ok   (fs->audio_ok)

static void fn_build_waveform(int channel, int mask);

// Alloca e azzera lo stato. La usano il task E il banco offline.
static bool fn_stato_nuovo(void)
{
    fs = (FnStato *)heap_caps_calloc(1, sizeof(FnStato), MALLOC_CAP_INTERNAL);
    if (!fs) fs = (FnStato *)heap_caps_calloc(1, sizeof(FnStato), MALLOC_CAP_SPIRAM);
    if (!fs) return false;
    fs->vol_ultimo = -2;
    fs->voce_cmd = -1;
    fs->voce_idx = -1;
    fs->bomb_lfsr = 0x12345;
    for (int i = 0; i < 3; i++) { fs->v[i].mask = 0xFF; fs->v[i].mute = true; }
    // forme d'onda di riposo, o si resta muti finche' il gioco non scrive $2102
    fn_build_waveform(0, 0xF);
    fn_build_waveform(1, 0xF);
    fn_build_waveform(2, 0xF);
    return true;
}

// ---------------------------------------------------------------- bus 6502
// La voce: `snk6502_sound_device::speech_w()` + `fantasy_table[]`, trascritti.
//   bit 4 CTP e bit 5 CMV alti = un comando; i 4 bit bassi il dato.
#define HD_ADSET 2
#define HD_INT1  4
#define HD_INT2  6
#define HD_SYSPD 8
#define HD_STOP  10
#define HD_START 12
static const uint32_t FN_TAB_VOCE[16] = {
    0x04000, 0x04297, 0x044b6, 0x04682, 0x04927, 0x04be0, 0x04cc2, 0x04e36,
    0x05000, 0x05163, 0x052c9, 0x053fd, 0, 0, 0, 0
};

static void fn_voce_w(uint8_t data)
{
    if (!((data & 0x10) && (data & 0x20))) return;
    data &= 0x0F;
    switch (fs->hd_cmd) {
    case 0:
        switch (data) {
        case HD_START:
            if (fs->hd_byte == 5 && !fs->voce_attiva && fs->voce_cmd < 0) {
                for (int i = 0; i < 16; i++) {
                    if (FN_TAB_VOCE[i] && FN_TAB_VOCE[i] == fs->hd_addr) {
                        fs->voce_cmd = i;
                        fs->n_voce++;
                        FN_SPIA_VOCE(i);
                        break;
                    }
                }
            }
            break;
        case HD_STOP:  fs->voce_cmd = 99; break;
        case HD_SYSPD: case HD_INT1: case HD_INT2: fs->hd_cmd = data; break;
        case HD_ADSET: fs->hd_cmd = data; fs->hd_addr = 0; fs->hd_byte = 0; break;
        default: break;
        }
        break;
    case HD_INT1: case HD_INT2: case HD_SYSPD:
        fs->hd_cmd = 0;
        break;
    case HD_ADSET:
        fs->hd_addr |= (uint32_t)data << (fs->hd_byte++ * 4);
        if (fs->hd_byte == 5) fs->hd_cmd = 0;
        break;
    }
}

// ⭐ Lo STATO D'ATTESA: «RDY toggles on phi2 during each access to memory above
// $3FFF, generating one wait state» — sulle LETTURE (le scritture no).
static inline void fn_attesa(uint16_t a)
{
    if (a >= 0x4000) { nb6502::clockticks6502++; fs->n_wait++; }
}

static uint8_t fn_rd(uint16_t a)
{
    fn_attesa(a);
    if (a < 0x2000) return memory[a];
    // ⚠️ Le porte sono ATTIVE ALTE (snk6502_generic_joy8way), a riposo 0x00.
    if (a >= 0x2104 && a <= 0x2107) {
        const uint8_t k = bt_get_buttons();
        switch (a) {
        case 0x2104: {                       // IN0: joystick a 8 direzioni
            uint8_t v = 0x00;
            if (k & B_DOWN)  v |= 0x10;
            if (k & B_UP)    v |= 0x20;
            if (k & B_RIGHT) v |= 0x40;
            if (k & B_LEFT)  v |= 0x80;
            return v;
        }
        case 0x2105: return 0x00;            // IN1: giocatore 2 (cocktail)
        case 0x2106: return FN_DSW;
        case 0x2107: {                       // IN2
            // ⛔ I due bit dei GETTONI a riposo valgono 1 e il gettone
            // inserito tira BASSO il suo: lo dice il gestore dell'NMI nella
            // ROM (vedi `fn_run_frame`), non la dichiarazione ACTIVE_HIGH.
            uint8_t v = 0x03;
            if (fs->coin_impulse > 0) v &= ~0x02;  // COIN1
            if (k & B_START)          v |= 0x80;   // START1
            return v;
        }
        }
    }
    if (a >= 0x3000 && a < 0xC000) return fs->rom[a - 0x3000];
    // ROM_RELOAD(0xf000) di ic14.cpu, che sta a $8000: i vettori
    if (a >= 0xF000) return fs->rom[0x5000 + (a - 0xF000)];
    return 0x00;
}

static void fn_wr(uint16_t a, uint8_t v)
{
    if (a < 0x2000) { memory[a] = v; return; }
    if (a <= 0x2001) return;                 // MC6845: temporizzatore video
    // ── chip sonoro (`fantasy_sound_device::sound_w`, casi 0..3) ──
    if (a == 0x2100) {
        fs->v[0].base = (v & 0x07) << 8;
        fs->v[0].mask = 0xFF;
        fs->sound0_stop_on_rollover = false;
        if (v & 0x08) fs->v[0].mute = false;
        else { fs->v[0].offset = fs->v[0].base; fs->v[0].mute = true; }
        if (v & 0x10) fs->v[2].mute = false;
        else { fs->v[2].offset = 0; fs->v[2].mute = true; }
        const bool bomb_now = (v & 0x80) != 0;             // FANTASY_BOMB_EN
        if (bomb_now && !fs->bomb_prev) fs->bomb_active = FN_BOMB_LEN;
        fs->bomb_prev = bomb_now;
        return;
    }
    if (a == 0x2101) {
        fs->v[1].base = 0x0800 + ((v & 0x07) << 8);
        fs->v[1].mask = 0xFF;
        if (v & 0x08) fs->v[1].mute = false;
        else { fs->v[1].mute = true; fs->v[1].offset = 0; }
        return;
    }
    if (a == 0x2102) {
        const int mask0 = (v & 0x9) | ((v & 2) << 1) | ((v & 4) >> 1);
        fn_build_waveform(0, mask0);
        fn_build_waveform(1, (v >> 4) & 0x0F);
        return;
    }
    if (a == 0x2103) {                       // fantasy_flipscreen_w: suono + video
        if ((v ^ fs->ctrl_reg) & 0x80) fs->n_flip++;
        fs->ctrl_reg = v;
        fs->v[2].base = 0x1000 + ((v & 0x70) << 4);
        fs->v[2].mask = 0xFF;
        return;
    }
    if (a == 0x2200) { fs->scroll_x = v; return; }
    if (a == 0x2300) { fs->scroll_y = v; return; }
    if (a == 0x2400) { fn_voce_w(v); return; }
}

static uint8_t fn_op(uint16_t a) { return fn_rd(a); }

static const Snk6502Bus FN_6502_BUS = { fn_rd, fn_wr, fn_op };

// ---------------------------------------------------------------- esecuzione
// ⭐ L'IRQ di vblank e' `HOLD_LINE`: resta pendente finche' la CPU lo accetta.
// Il core ha un gancio chiamato dopo OGNI istruzione: li' lo si consegna appena
// il flag I e' basso ([[feedback_irq_di_livello_non_si_scarta]]).
static void fn_gancio(void)
{
    if (fs->irq_pendente && !(nb6502::m6502_status & 0x04)) {
        fs->irq_pendente = false;
        fs->n_irq++;
        nb6502::irq6502();
    }
}

// Il quadro comincia alla riga 224 (inizio del vblank, dove MAME alza l'IRQ e
// disegna): il disegno che segue vede lo stato che vede lo `screen_update`.
static void fn_run_frame(void)
{
    // ⛔⛔ IL GETTONE, deciso dalla ROM e MISURATO. Il gestore dell'NMI ($A400)
    // aspetta ~1,3 quadri, legge 32 volte $2107 e serve **la gettoniera il cui
    // bit legge BASSO** (A49E = COIN1, A4FE = COIN2), poi ripete finche' tutti e
    // due tornano ALTI. Con le porte a riposo 0x00, come le dichiara il driver
    // (ACTIVE_HIGH), leggono basse TUTTE E DUE: il banco ha misurato 1 gettone =
    // 2 CREDITI (sia con l'NMI alla pressione, schema di Nibbler, sia a fine
    // impulso, schema di MAME). Coi bit a riposo ALTI e il gettone che tira
    // basso il SUO: 1, 2, 3 gettoni = 1, 2, 3 crediti.
    // La durata: con 1 quadro 0 crediti (il gestore legge quando il bit e' gia'
    // tornato alto), con 2, 4 e 8 quadri il conto e' giusto -> 4, nel mezzo.
    const uint8_t k = bt_get_buttons();
    if (fs->coin_impulse > 0) fs->coin_impulse--;
    if ((k & B_COIN) && !fs->coin_prev) { fs->coin_impulse = FN_COIN_QUADRI; nb6502::nmi6502(); }
    fs->coin_prev = (k & B_COIN) != 0;

    fs->irq_pendente = true;
    fs->n_irq_attesi++;
    fn_gancio();
    nb6502::exec6502(FN_RIGHE * FN_CYC_RIGA);
}

// ---------------------------------------------------------------- disegno
// `screen_update()`: sfondo (OPACO, scroll X/Y) poi primo piano (pen 0
// trasparente, fermo). Tilemap 32x32 da 8x8, TILEMAP_SCAN_ROWS.
//   sfondo : code = videoram + 256 * banco, colore = (colorram & 0x38) >> 3,
//            pen = 0x20 + colore*4 + p, col pen 0 sostituito dal colore di fondo
//   primo p.: code = videoram2 (CGRAM, 256 caratteri), colore = colorram & 7
// ⛔ Il flip (bit 7 di $2103) resta NON applicato: col mobile upright il gioco
// non lo accende (misurato dal banco: `n_flip`).
static void fn_render(void)
{
    const uint8_t *vram = memory + FN_MEM_VRAM;
    const uint8_t *vram2 = memory + FN_MEM_VRAM2;
    const uint8_t *cram = memory + FN_MEM_CRAM;
    const uint8_t *cg = memory + FN_MEM_CGRAM;
    const int banco = ((~fs->ctrl_reg) & 0x08) ? 256 : 0;
    const uint16_t fondo = fs->pal[4 * (fs->ctrl_reg & 7) + 0x20];
    for (int py = 0; py < FN_H; py++) {
        uint16_t *riga = fb + (size_t)py * FN_W;
        // --- sfondo ---
        const int ty = (py + fs->scroll_y) & 255;
        const int trow = ty >> 3, ry = ty & 7;
        for (int px = 0; px < FN_W; px++) {
            const int tx = (px + fs->scroll_x) & 255;
            const int idx = trow * 32 + (tx >> 3);
            const int code = vram[idx] + banco;
            const int col = (cram[idx] & 0x38) >> 3;
            const int pen = (fs->bg[code * 8 + ry] >> (2 * (tx & 7))) & 3;
            riga[px] = pen ? fs->pal[0x20 + col * 4 + pen] : fondo;
        }
        // --- primo piano: charlayout_memory, piani { 0, 256*8*8 } ---
        const int frow = py >> 3, fy = py & 7;
        for (int c = 0; c < 32; c++) {
            const int idx = frow * 32 + c;
            const int code = vram2[idx];
            const uint8_t hi = cg[code * 8 + fy], lo = cg[0x800 + code * 8 + fy];
            if (!(hi | lo)) continue;
            const uint16_t *pal = fs->pal + (cram[idx] & 7) * 4;
            uint16_t *p = riga + c * 8;
            for (int x = 0; x < 8; x++) {
                const int pen = (((hi >> (7 - x)) & 1) << 1) | ((lo >> (7 - x)) & 1);
                if (pen) p[x] = pal[pen];
            }
        }
    }
}

// ---------------------------------------------------------------- barra
// Trascritta da NIBBLER e GIGAS (pannello girato): nella banda nera a destra, in
// pixel di PANNELLO, ridisegnata solo quando cambia
// ([[feedback_barra_volume_player_autonomi]]). 984 sta fuori dal gioco (904).
static void fn_vol_bar_pannello(void)
{
    const bool acceso = bt_vol_mode();
    const int  fill   = acceso ? bt_vol_pct() : -1;
    if (fill == fs->vol_ultimo) return;
    fs->vol_ultimo = fill;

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

// ---------------------------------------------------------------- scala/blit
static void fn_scale(void)
{
#if FN_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};      // ⚠️ SEMPRE azzerata
        op.in.buffer          = fb;
        op.in.pic_w           = FN_W;  op.in.pic_h   = FN_H;
        op.in.block_w         = FN_W;  op.in.block_h = FN_H;
        op.in.block_offset_x  = 0;     op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? FN_OX : 0;
        op.out.block_offset_y = direct ? FN_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = PPA_SRM_ROTATION_ANGLE_180;  // ROT90 -> PPA 180
        // ⭐ Con 180 gli assi NON si scambiano ([[ppa_srm_ordine_operazioni]]).
        op.scale_x            = (float)GW / (float)FN_W;    // 784/256 = 49/16
        op.scale_y            = (float)GH / (float)FN_H;    // 588/224 = 42/16
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) { ppa_direct = direct; return; }
        ppa_ok = false;
    }
#endif
    // Ripiego software: stesse scale e lo stesso MEZZO GIRO del PPA (le due
    // strade vanno cambiate INSIEME, [[feedback_costante_del_primo_caso]]).
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)FN_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)FN_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(FN_H - 1 - (((uint32_t)y * ystep) >> 16)) * FN_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[FN_W - 1 - (ux >> 16)]; ux += xstep; }
    }
}

static void fn_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(FN_OX, FN_OY, FN_OX + GW, FN_OY + GH, gamebuf);
}

// ============================================================ audio
// Il chip snk6502 di NIBBLER, riga per riga (`nib_audio_block`), con la voce
// sommata. Gira sul TASK AUDIO; dal 6502 arrivano parole singole (come Nibbler)
// e il comando della voce in `voce_cmd`.
static void fn_build_waveform(int channel, int mask)
{
    int bit0 = 0, bit1 = 0, bit2 = 0, bit3 = 0;
    if ((mask & 1) || (mask & 2))      bit3 = 8;
    else if (mask & 4)                 bit3 = 4;
    else if (mask & 8)                 bit3 = 2;
    if (mask & 4)                      bit2 = 8;
    else if ((mask & 2) || (mask & 8)) bit2 = 4;
    if (mask & 8)                      bit1 = 8;
    else if (mask & 4)                 bit1 = 4;
    else if (mask & 2)                 bit1 = 2;
    bit0 = bit1 >> 1;
    if (bit0 + bit1 + bit2 + bit3 < 16) { bit0 <<= 1; bit1 <<= 1; bit2 <<= 1; bit3 <<= 1; }
    const int base = (bit0 + bit1 + bit2 + bit3 + 1) / 2;
    for (int i = 0; i < 16; i++) {
        const int data = ((i & 1) ? bit0 : 0) + ((i & 2) ? bit1 : 0)
                       + ((i & 4) ? bit2 : 0) + ((i & 8) ? bit3 : 0);
        fs->v[channel].form[i] = (short)((data - base) * 16);
    }
}

static void fn_audio_block(void)
{
    // i comandi della voce dal 6502
    const int cmd = fs->voce_cmd;
    if (cmd >= 0) {
        if (cmd == 99) { fs->voce_idx = -1; fs->voce_attiva = false; }
        else if (cmd < FN_VOCI && fs->voce) {
            fs->voce_idx = cmd; fs->voce_pos = 0; fs->voce_attiva = true;
        }
        fs->voce_cmd = -1;
    }

    // MAME `validate_tone_channel`: il passo si rilegge dalla ROM a ogni giro.
    for (int c = 0; c < 3; c++) {
        unsigned int step = 0;
        if (!fs->v[c].mute) {
            const unsigned int idx = (fs->v[c].base + fs->v[c].offset) & 0x1FFF;
            if (idx < FN_SND_SIZE) {
                const uint8_t nota = fs->snd[idx];
                if (nota != 0xFF) {
                    const int div = 256 - (int)nota;
                    if (div > 0) step = FN_STEP_SCALE / (unsigned int)div;
                }
            }
        }
        fs->v[c].sample_step = step;
    }

    for (int i = 0; i < AUD_CHUNK; i++) {
        int sum = 0;
        for (int c = 0; c < 3; c++) {
            FnVoce &vv = fs->v[c];
            if (vv.mute || !vv.sample_step) continue;
            vv.sample_cur += vv.sample_step;
            const unsigned int sc = vv.sample_cur;
            const int i0 = (sc >> 16) & 15, i1 = (i0 + 1) & 15;
            const int fr = sc & 0xFFFF;
            sum += (vv.form[i0] * (65536 - fr) + vv.form[i1] * fr) >> 16;
        }
        if (fs->bomb_active > 0) {
            const uint32_t bit = ((fs->bomb_lfsr >> 0) ^ (fs->bomb_lfsr >> 3)) & 1;
            fs->bomb_lfsr = (fs->bomb_lfsr >> 1) | (bit << 16);
            const int decay = (int)(fs->bomb_active * 800 / FN_BOMB_LEN);
            sum += (fs->bomb_lfsr & 1) ? decay : -decay;
            fs->bomb_active--;
        }
        int v16 = sum * FN_GAIN_TONI;
        if (fs->voce_idx >= 0) {
            const uint32_t *t = fs->voce_tab[fs->voce_idx];
            if (fs->voce_pos < t[1]) {
                v16 += (fs->voce[t[0] + fs->voce_pos] * FN_GAIN_VOCE) >> 8;
                fs->voce_pos++;
            } else { fs->voce_idx = -1; fs->voce_attiva = false; }
        }
        if (v16 >  32767) v16 =  32767;
        if (v16 < -32768) v16 = -32768;
        fs->aud_out[i * 2] = fs->aud_out[i * 2 + 1] = (int16_t)v16;   // MONO
    }

    // il passo lungo la ROM delle note: 41,6 Hz (set_music_clock(1/41.6))
    fs->avanzamento += AUD_CHUNK;
    while (fs->avanzamento >= FN_TONE_EXPIRE) {
        fs->avanzamento -= FN_TONE_EXPIRE;
        for (int c = 0; c < 3; c++) {
            if (fs->v[c].mute) continue;
            fs->v[c].offset = (fs->v[c].offset + 1) & fs->v[c].mask;
            if (c == 0 && fs->v[c].offset == 0 && fs->sound0_stop_on_rollover)
                fs->v[c].mute = true;
        }
    }
    audio_pce_write(fs->aud_out, AUD_CHUNK);
}

static void fn_audio_init(void)
{
    // ⛔⛔⛔ L'audio PRIMA del framebuffer ([[feedback_audio_muto_e_ram_interna]]).
    audio_pce_begin();
    fs->aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!fs->aud_out) fs->aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_SPIRAM);
    audio_ok = (fs->aud_out != nullptr);
}

static void fn_audio_task(void *arg) { (void)arg; for (;;) fn_audio_block(); }

// ---------------------------------------------------------------- caricamento
static bool fn_load_all(char *err, size_t errlen)
{
    struct F { const char *p; size_t n; };
    static const F FILES[] = {
        { "/sdcard/fantasy/rom.bin", FN_ROM_SIZE },
        { "/sdcard/fantasy/bg.bin",  FN_BG_SIZE  },
        { "/sdcard/fantasy/snd.bin", FN_SND_SIZE },
        { "/sdcard/fantasy/pal.bin", FN_PAL_SIZE },
    };
    void *dst[4] = { nullptr };

    if (!sd_mount_ready()) { snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED")); return false; }

    for (int i = 0; i < 4; i++) {
        // ⭐ Tutti piccoli e CALDI (la ROM la legge ogni fetch): RAM INTERNA.
        dst[i] = heap_caps_malloc(FILES[i].n, MALLOC_CAP_INTERNAL);
        if (!dst[i]) dst[i] = heap_caps_malloc(FILES[i].n, MALLOC_CAP_SPIRAM);
        if (!dst[i]) { snprintf(err, errlen, TR("MEMORIA ESAURITA (%s)", "OUT OF MEMORY (%s)"), FILES[i].p); return false; }
        if (sd_read_exact(FILES[i].p, dst[i], FILES[i].n) != FILES[i].n) {
            snprintf(err, errlen, TR("MANCA/ERRATO %s", "MISSING/BAD %s"), FILES[i].p);
            return false;
        }
    }
    fs->rom = (uint8_t *)dst[0];
    fs->bg  = (uint16_t *)dst[1];
    fs->snd = (uint8_t *)dst[2];
    fs->pal = (uint16_t *)dst[3];

    // la voce: la tabella (12 x inizio, lunghezza), poi i campioni.
    // ⛔⛔ NON con `sd_read_exact`: quella RIFIUTA un file la cui dimensione non
    // e' esattamente quella chiesta (sd_rom.cpp:225), e leggere prima i soli 96
    // byte della tabella da un file di 1,18 MB falliva SEMPRE -> «MANCA/ERRATO
    // voce.bin» sul cabinato col file perfetto. Il banco non lo vedeva perche'
    // la SUA `sd_read_exact` non controllava la dimensione: il difetto stava nel
    // GUSCIO ([[feedback_verify_against_source_not_copy]], corollario NES).
    // ✅ Si legge il file INTERO con `sd_read_rom` (dimensione libera, va in
    // PSRAM da solo: 1,18 MB in RAM interna non ci stanno) e si controlla che la
    // dimensione dichiarata dalla tabella torni.
    size_t n = 0;
    uint8_t *tutto = sd_read_rom("/sdcard/fantasy/voce.bin", &n);
    if (!tutto || n < sizeof(fs->voce_tab)) {
        snprintf(err, errlen, TR("MANCA/ERRATO /sdcard/fantasy/voce.bin", "MISSING/BAD /sdcard/fantasy/voce.bin"));
        return false;
    }
    memcpy(fs->voce_tab, tutto, sizeof(fs->voce_tab));
    const uint32_t tot = fs->voce_tab[FN_VOCI - 1][0] + fs->voce_tab[FN_VOCI - 1][1];
    if (sizeof(fs->voce_tab) + (size_t)tot * 2 != n) {
        snprintf(err, errlen, TR("ERRATO /sdcard/fantasy/voce.bin (%u)", "BAD /sdcard/fantasy/voce.bin (%u)"), (unsigned)n);
        return false;
    }
    fs->voce = (int16_t *)(tutto + sizeof(fs->voce_tab));
    return true;
}

// ---------------------------------------------------------------- messaggi
static void fn_text_direct(int x, int y, const char *s, uint16_t fg, int SCALA);

static void fn_fatal(const char *msg)
{
    lcd.clear_fb_black();
    for (int k = 0; k < 3; k++) {
        fn_text_direct(40, 240, "FANTASY", 0xFFE0, 5);
        fn_text_direct(40, 320, msg, 0xF800, 3);
        fn_text_direct(40, 380, TR("START torna al menu", "START back to menu"), 0x8C51, 2);
    }
    uint8_t prev = bt_get_buttons();
    for (;;) {
        const uint8_t b = bt_get_buttons();
        const uint8_t e = (uint8_t)(b & ~prev);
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
//     stack del task audio             4.096
//     FnStato                           ~400
//     memory[] (RAM emulata)           8.192
//     aud_out                            256
//     rom + bg + snd + tavolozza      51.328   <- i buffer caldi da SD
//     fb (256x224x2)                 114.688   <- con ripiego in PSRAM
//     ------------------------------------------
//                                    195.344 byte su ~305.000
// La voce (1,2 MB) in PSRAM.
static void fn_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };

    if (!fn_stato_nuovo()) esp_restart();
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)FN_W * FN_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();
    fn_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                   TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    memory = (uint8_t *)heap_caps_calloc(1, FN_MEM_TOTAL, MALLOC_CAP_INTERNAL);
    if (!memory) fn_fatal(TR("RAM INTERNA ESAURITA", "INTERNAL RAM FULL"));

    if (!fn_load_all(err, sizeof(err))) fn_fatal(err);

#if FN_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    // ⭐ La CPU e' la copia di NIBBLER: le si da' il NOSTRO bus e il gancio.
    snk6502_bus = &FN_6502_BUS;
    nb6502::hookexternal(fn_gancio);
    nb6502::clockticks6502 = 0;
    nb6502::clockgoal6502  = 0;
    nb6502::reset6502();

    bt_input_begin();

    fn_audio_init();
    if (audio_ok) {
        // ⚠️ La create si CONTROLLA ([[feedback_stack_task_prenotato_per_primo]]).
        if (xTaskCreatePinnedToCore(fn_audio_task, "fn_audio", 4096,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            audio_ok = false;
    }

    fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    if (!fb || !gamebuf) fn_fatal(TR("MEMORIA VIDEO ESAURITA", "OUT OF VIDEO MEMORY"));
    memset(fb, 0, fb_sz); memset(gamebuf, 0, gb_sz);

    lcd.clear_fb_black();
    if (!audio_ok) {
        char m[64];
        snprintf(m, sizeof m, "AUDIO KO INT %uK MAX %uK",
                 (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                 (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
        fn_text_direct(40, 40, m, 0xF800, 3);
        vTaskDelay(pdMS_TO_TICKS(3000));
        lcd.clear_fb_black();
    }

    uint32_t fcount = 0;
    int64_t start_held_since = 0;
    // ⭐⭐ L'ACCUMULATORE: emulazione a tempo VERO ([[feedback_multi_step_emulation]]).
    int64_t emul_acc = 0;
    int64_t t_prec = esp_timer_get_time();

    for (;;) {
        const int64_t t0 = esp_timer_get_time();
        int64_t dt = t0 - t_prec;
        t_prec = t0;
        if (dt > 500000) dt = FRAME_US;
        emul_acc += dt;
        int passi = (int)(emul_acc / FRAME_US);
        emul_acc -= (int64_t)passi * FRAME_US;
        if (passi < 1) passi = 1;
        if (passi > 6) passi = 6;
        for (int p = 0; p < passi; p++) fn_run_frame();

        fn_render();
        fn_scale();
        fn_flush();
        if (ppa_direct) fn_vol_bar_pannello();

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

void fantasy_start(void)
{
    xTaskCreatePinnedToCore(fn_task, "fantasy", 16384, nullptr, 5, nullptr, 1);
}

// ---------------------------------------------------------------- testo
static void fn_text_direct(int x, int y, const char *s, uint16_t fg, int SCALA)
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
            const uint8_t bits = g[row];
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

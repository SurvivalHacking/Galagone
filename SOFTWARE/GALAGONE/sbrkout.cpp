// ============================================================================
// sbrkout.cpp — SUPER BREAKOUT (Atari 1978, set MAME «sbrkout» rev 04) sul
//               CABINATONE, menu GIOCHI SPINNER, ROM in flash, logo da SD.
//
// ⭐ ESISTE UN PORTING CHE GIRA, e si porta QUELLO ([[feedback_porta_non_riprogettare]]):
// SPINNERINO PLUS (`BACKUP SPINNERINO PLUS\SPINNERINO\machines\sbrkout\`),
// chiuso sul device il 06/06 («adesso funziona»). Il bus del 6502, lo stepping
// a 48 cicli per riga, l'IRQ di livello tenuto fino all'ack, l'NMI del paddle
// latchato, l'alias zero-page/VRAM, i DIP e l'overlay colorato sono la COPIA di
// quel file — ognuno ha un difetto gia' pagato dietro (scritti in
// [[spinnerino_p4_sbrkout]] e [[fake6502_irq_ignores_iflag]]).
// ⛔ In particolare NON si toccano gli shift dei DIP in `sb_switch_read()`:
//    «correggerli» verso MAME ha gia' rotto la lingua una volta
//    ([[sbrkout_dip_language_mame]]).
//
// Fonte dell'emulazione: MAME `src/mame/atari/sbrkout.cpp` (master, scaricato):
//   GAMEL( 1978, sbrkout, 0, sbrkout, sbrkout, sbrkout_state, empty_init,
//          ROT270, "Atari", "Super Breakout (rev 04)", ... )
//   M6502(config, m_maincpu, 12.096_MHz_XTAL/16);   // 756KHz verified
//   m_screen->set_raw(12.096_MHz_XTAL/2, 384, 0, 256, 262, 0, 224);
//   DAC_1BIT: m_dac->write((m_videoram[0x380 + 0x11] & (scanline >> 2)) != 0);
//
// ============================================================================
// LE DIFFERENZE DALLO SPINNERINO — tutte d'AMBIENTE, nessuna d'emulazione
// ============================================================================
// 1) IL QUADRO NEL SUO VERSO NATIVO. Lo SPINNERINO disegna il quadro girato di
//    180 gradi (`x_fb = 255 - x`, `y_fb = 223 - y`) per il suo pannello SPI.
//    Qui `fb` e' la bitmap di MAME cosi' com'e' (x 0..255, y 0..223) e il verso
//    lo da' il PANNELLO MOTORIZZATO: ROT270 -> PPA 0, come GIGAS, RAIDEN e
//    ARKANOID 2 (misurato su questa console). L'overlay usa le STESSE coordinate
//    di gioco del sorgente: la sua `arcade_y` = 255 - x_fb = x, `mame_y` = y.
// 2) COLORI SENZA BYTE-SWAP: le costanti dello SPINNERINO sono scambiate per il
//    display SPI (0xBF4A); il DSI vuole i valori nativi (0x4ABF).
// 3) LA MANOPOLA: sullo SPINNERINO `ec11_dial_counter` avanza di 6 unita' per
//    transizione al livello di sensibilita' neutro; qui `ec11_passo16()` vale
//    32 sedicesimi (2 unita') al neutro, quindi si moltiplica per 3. Il joystick
//    come sullo SPINNERINO: una transizione ogni 16 ms = una per quadro.
// 4) L'AUDIO: il DAC a 1 bit e' quello del sorgente, ma il passo della riga e'
//    calcolato sul sample rate VERO. Lo SPINNERINO scrive «sample rate 24000»
//    e l'I2S li' gira a 32 kHz ([[spinnerino_audio_i2s_32khz]]): i suoi toni
//    escono 4/3 piu' acuti di MAME. Qui la costante e' la FORMULA
//    (`SB_RIGA_HZ / PCE_SAMPLERATE`), giusta a qualunque rate
//    ([[feedback_costante_del_primo_caso]], corollario Nibbler).
// 5) NESSUN GLOBALE NUOVO ([[feedback_pce_lento_globali_soglia_vram]]): le
//    `static` del sorgente (paddle, toggle del sync, fronte del FUOCO) stanno in
//    una struttura in heap, e il puntatore alla struttura NON e' una variabile:
//    il bus del 6502 e' il suo PRIMO membro e `::snk6502_bus` punta li'.
// 6) Il core 6502 NON e' una copia nuova: e' quello di NIBBLER (`namespace
//    nb6502`, in FLASH senza IRAM_ATTR), come TEMPEST e FANTASY.
// 7) Tolto il `Serial.printf` del cambio di modalita' (Progressive/Cavity/Double).
//
// ⭐ IL GUSCIO (task, PPA, barra del volume, EC11, LOADING) e' quello di GIGAS,
// che ha lo stesso quadro 256x224 e lo stesso verso; il ciclo di quadro ha
// l'accumulatore di TEMPEST ([[feedback_multi_step_emulation]]).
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
  #define SB_HAS_PPA 1
#else
  #define SB_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "font8x8.h"
#include "audio_pce.h"
#include "ec11_mcp.h"
#include "snk6502_cpu.h"
#include "sbrkout.h"

extern jd9165_lcd lcd;

#define B_LEFT  0x01
#define B_RIGHT 0x02
#define B_UP    0x04
#define B_DOWN  0x08
#define B_FIRE  0x10
#define B_START 0x20
#define B_COIN  0x40
#define B_EXTRA 0x80

// ======================================================================= MOTORE
// Da qui fino a «FINE MOTORE» il codice gira identico sul cabinato e nel banco
// offline (_verify_gfx/sbrkout_harness/mk_sbtest.py lo ESTRAE da questo file).
// Usa solo: bt_get_buttons(), ec11_conteggio(), ec11_passo16(), il core 6502
// di nibbler.cpp (snk6502_cpu.h) e i due header delle ROM.
#include "machines/sbrkout/sbrkout_rom_cpu.h"    // [16384] regione maincpu, ROM a $2800
#include "machines/sbrkout/sbrkout_gfx_char.h"   // [1024]  regione gfx1, 64 caratteri

// ---------------------------------------------------------------- geometria
#define SB_W     256             // il quadro nativo di MAME, ORIZZONTALE
#define SB_H     224
#define SB_ROWS   28             // righe di caratteri visibili (224 / 8)

// ---------------------------------------------------------------- tempi
// 756 kHz / 60 Hz / 262 righe = 48 cicli per riga (lo stepping «cycle-accurate»
// che sullo SPINNERINO ha chiuso il paddle invisibile).
#define SB_RIGHE_QUADRO  262
#define SB_CICLI_RIGA    48

// ⛔⛔ IL PADDLE, COME LO FA MAME (2026-10-17, referto: «nelle modalita' a 2
// racchette e con i 2 mattoncini al centro la racchetta a volte scompare, in
// quella con la racchetta blu funziona bene»). Riprodotto sul banco con la
// stessa partita: racchetta assente in 0 quadri in Progressive, 158 in Cavity,
// 51 in Double — cioe' solo quando ci sono PIU' PALLE, cioe' piu' lavoro per
// la CPU. Lo SPINNERINO non l'ha mai visto: li' il FIRE cambiava la lingua, e
// Cavity/Double non sono mai state giocate.
// Il paddle passa da tre meccanismi che nel sorgente sono APPROSSIMATI (due dei
// tre erano tentativi segnati «FALLITO» in [[spinnerino_p4_sbrkout]]):
//   1. sync_r/sync2_r: riga e mezza riga VERE invece di un toggle finto e di una
//      «finestra» di 8 letture;
//   2. la maschera del pot: MAME azzera SEMPRE il trigger (nessun NMI ritardato);
//   3. l'NMI: linea di livello, il 6502 scatta sul fronte, nel punto esatto
//      della riga (mezza riga per i pot dispari: `time_until_pos(56 + pot/2,
//      (pot % 2) * 128)`), e il trigger non si azzera a inizio quadro.
// SB_POT_MAME 0 = il sorgente dello SPINNERINO alla lettera.
// ⛔ ESITO (banco, 17/10): NON era la causa — con 1 la racchetta mancava in 140
//    e 52 quadri invece di 158 e 51. La causa era il DISEGNO a fine quadro (vedi
//    sb_fotografa_riga). Lasciato a 0 (la versione che sul cabinato muove gia'
//    bene la racchetta), cosi' il flash contiene UNA modifica sola
//    ([[feedback_una_modifica_per_flash]]); la versione 1 resta qui, pronta.
#ifndef SB_POT_MAME
#define SB_POT_MAME 0
#endif
// Con SB_POT_MAME la riga si esegue a fette: l'IRQ di livello si consegna fra
// una fetta e l'altra (MAME lo prende alla prima istruzione col flag I a zero,
// non a inizio riga) e il pot scatta al confine giusto (16 cicli = 128 pixel).
#define SB_FETTA         8

// ---------------------------------------------------------------- audio
// La frequenza di riga dalla `set_raw`: 12.096 MHz / 2 / 384 = 15.750 Hz (lo
// SPINNERINO usava 60 x 262 = 15.720: -0,2%, scritto qui perche' e' un numero
// cambiato rispetto all'originale).
#define SB_RIGA_HZ       (12096000 / 2 / 384)
// ⭐ IL LIVELLO. Sullo SPINNERINO le uscite di tutti i giochi passano dalla
// stessa `valueToBuffer`: Super Breakout ±200, TEMPEST picco ~1.100. Qui
// TEMPEST esce con picco 21.990 (TP_MIX_GAIN, misurato sul banco): x20. Con lo
// stesso rapporto i due giochi restano fra loro come sullo SPINNERINO, dove
// l'utente li ha sentiti tutti e due: ±200 x 20 = ±4.000.
#ifndef SB_AMPIEZZA
#define SB_AMPIEZZA      4000
#endif

// ---------------------------------------------------------------- manopola
// Unita' di paddle per transizione dell'EC11 = passo16 * SB_PASSO_MUL / 16:
// al neutro 32 * 3 / 16 = 6, come `g_ec11_dial_step` dello SPINNERINO.
#define SB_PASSO_MUL     3

// ---------------------------------------------------------------- colori
// Overlay «come la PCB» del sorgente (zone misurate dall'utente su una foto),
// in RGB565 NATIVO: le costanti dello SPINNERINO sono le stesse con i byte
// scambiati (0xBF4A -> 0x4ABF ...).
#define COL_BLUE    0x4ABF
#define COL_ORANGE  0xF464
#define COL_GREEN   0x3F29
#define COL_YELLOW  0xFFEA
#define COL_WHITE   0xFFFF

// Trascritta da overlay_color() dello SPINNERINO. `arcade_y` e' la x nativa del
// quadro (alta = in ALTO per il giocatore, ROT270), `mame_y` la y nativa.
static inline uint16_t sb_overlay(int arcade_y, int mame_y)
{
    // Muri laterali (sx/dx per il giocatore): sempre bianchi, niente overlay
    if (mame_y < 8 || mame_y >= 216) return COL_WHITE;
    if (arcade_y < 16)  return COL_WHITE;     // in basso: zona punteggio
    if (arcade_y < 25)  return COL_BLUE;      // banda BLU sopra il paddle
    if (arcade_y < 117) return COL_YELLOW;    // mattoni gialli (in basso)
    if (arcade_y < 172) return COL_GREEN;
    if (arcade_y < 192) return COL_ORANGE;
    if (arcade_y < 237) return COL_BLUE;      // mattoni BLU in alto
    return COL_WHITE;                         // cornice, muro orizzontale in alto
}

// ---------------------------------------------------------------- lo stato
// ⭐ Tutto in heap. Il bus e' il PRIMO membro: `::snk6502_bus` punta a lui, e
// quindi anche all'intera struttura — cosi' i gestori del bus (che il core
// chiama senza argomenti) la ritrovano senza un puntatore globale in piu'.
struct SbState {
    Snk6502Bus bus;                  // ⛔ DEVE restare il primo membro
    uint8_t  ram[0x80];              // zero page (mirror fino a $03FF)
    uint8_t  vram[0x400];            // $0400-$07FF; [$380..$3FF] = alias della zero page
    volatile uint8_t snd;            // zero page $11: i 4 toni del DAC (soundregs[0])
    uint8_t  b;                      // tasti del quadro (bt_get_buttons)
    // F9334 e paddle — stessi nomi e significati di sbrkout.h dello SPINNERINO
    uint8_t  outlatch;
    uint8_t  paddle_value;
    uint8_t  game_select;            // 0 Progressive, 1 Cavity, 2 Double
    uint8_t  pot_trigger;
    uint8_t  pot_mask[2];
    uint8_t  sync2_value;
    uint8_t  pot_sample_reads;
    uint8_t  hpos_sim, hpos_sim2;    // erano `static` dentro rd6502
    uint16_t nmi_scanline_target;
    uint16_t scanline;
    bool     nmi_fired_this_frame;
    bool     nmi_pending;
    bool     irq_asserted;
    bool     nmi_linea;              // SB_POT_MAME: livello della linea NMI (il 6502 scatta sul fronte)
    bool     sel_prev;              // fronte del tasto B (selettore di modalita')
    // manopola (erano `static` dentro run_frame)
    int      paddle_pos;
    bool     dial_avviato;
    int32_t  dial_prec;
    int32_t  resto16;
    int      passo16;                // ec11_passo16(EC11_BASE16), letto una volta
    // ⭐ CIO' CHE IL FASCIO HA VISTO: per ogni riga visibile, la riga di
    // caratteri e le tre palle (zero page $10..$1F) COM'ERANO quando il fascio
    // l'ha disegnata (vedi sb_fotografa_riga). 224 x 48 = 10.752 byte.
    uint8_t  vis_vram[SB_H][32];
    uint8_t  vis_palle[SB_H][16];
    // audio (lo tocca solo il task audio)
    uint32_t aud_acc;
    int      aud_riga;
    void    *cab;                    // SbCab (solo cabinato)
};
#define SB ((SbState *)::snk6502_bus)

// ---- switches_r ----
// ⛔⛔ DUE VERSIONI, e la scelta e' dell'utente (2026-10-17).
// SB_DIP_MAME 0 = quella dello SPINNERINO, alla lettera. Il banco ha trovato che
//   il suo «selettore di modalita'» risponde a $0830, che nella mappa Atari
//   originale (SBKMEM.MAP) e' «LANGUAGE SW OPTIONS»: il FIRE in attract cambia
//   la LINGUA (in partita compare «FREIES SPIEL 2000»), non la modalita'; e i
//   DIP letti cosi' danno 5 palline e «BONUS FOR 2000». In attract non compare
//   mai «1 COIN 1 PLAYER»: contro il titolo di MAME 404 pixel diversi.
// SB_DIP_MAME 1 = `switches_r` di MAME alla lettera, DIP di fabbrica 0x88
//   (inglese, 1 gettone 1 partita, niente extended play, 3 palline) e la porta
//   SELECT vera (Progressive/Cavity/Double) mossa dal FIRE in attract. Contro il
//   titolo di MAME: 9 pixel diversi fuori dalle palle, e sono i bordi delle
//   palle stesse (6x6 qui, 3x3 in MAME).
// ⚠️ [[sbrkout_dip_language_mame]] dice che sullo SPINNERINO la versione MAME
//   aveva «peggiorato»: quella prova pero' cambiava solo gli shift e lasciava il
//   caso speciale di $0830, che e' la causa.
// ✅ Scelta dell'utente il 17/10: **come MAME**.
#ifndef SB_DIP_MAME
#define SB_DIP_MAME 1
#endif
#if SB_DIP_MAME
static uint8_t sb_switch_read(SbState *s, uint8_t offs)
{
    unsigned result = 0xff;
    const unsigned DIPS = 0x88;                         // PORT_DIPNAME di fabbrica
    // SELECT (porta finta di MAME): 0x00 Progressive, 0x01 Cavity, 0x02 Double
    const unsigned SEL = (s->game_select < 3) ? s->game_select : 0;
    // i DIP si scelgono con ADR0+ADR1 se ADR3 == 0
    if ((offs & 0x0b) == 0x00) result &= (DIPS << 6) | 0x3f;
    if ((offs & 0x0b) == 0x01) result &= (DIPS << 4) | 0x3f;
    if ((offs & 0x0b) == 0x02) result &= (DIPS << 0) | 0x3f;
    if ((offs & 0x0b) == 0x03) result &= (DIPS << 2) | 0x3f;
    // gli altri con ADR0+ADR1+ADR2 se ADR4 == 0
    if ((offs & 0x17) == 0x00) result &= (SEL << 7) | 0x7f;
    if ((offs & 0x17) == 0x04) result &= ((s->pot_trigger & ~s->pot_mask[0]) << 7) | 0x7f;
    if ((offs & 0x17) == 0x05) result &= ((0 & ~s->pot_mask[1]) << 7) | 0x7f;
    if ((offs & 0x17) == 0x06) result &= (s->b & B_FIRE) ? 0xff : 0x7f;   // SERVE, bit 7 attivo ALTO
    if ((offs & 0x17) == 0x07) result &= (SEL << 6) | 0x7f;
    return (uint8_t)result;
}
#else
// sbrkout.cpp::switch_read dello SPINNERINO, alla lettera
static uint8_t sb_switch_read(SbState *s, uint8_t offs)
{
    const uint8_t btn = s->b;
    unsigned int result = 0xFF;

    const unsigned char DIPS_v = 0x08;
    // SELECT $0830: bit 7,6 = modalita'. 0 -> 0x3F (Progressive),
    // 1 -> 0x7F (Cavity), 2 -> 0xBF (Double)
    static const unsigned char select_table[3] = { 0x3F, 0x7F, 0xBF };
    const unsigned char SELECT_BYTE = select_table[s->game_select < 3 ? s->game_select : 0];
    const unsigned char SELECT_v = 0x00;  // usato solo per offset $00/$07, non $30
    const unsigned char SERVE_v = (btn & B_FIRE) ? 0x80 : 0x00;   // attivo ALTO

    if (offs == 0x30 || offs == 0x31) return SELECT_BYTE;

    // ⛔ NON «correggere» verso MAME ([[sbrkout_dip_language_mame]])
    if ((offs & 0x0B) == 0x00) result &= ((unsigned)DIPS_v << 7) | 0x7F;
    if ((offs & 0x0B) == 0x01) result &= ((unsigned)DIPS_v << 6) | 0x7F;
    if ((offs & 0x0B) == 0x02) result &= ((unsigned)DIPS_v << 5) | 0x7F;
    if ((offs & 0x0B) == 0x03) result &= ((unsigned)DIPS_v << 4) | 0x7F;

    if ((offs & 0x17) == 0x00) result &= ((unsigned)SELECT_v << 7) | 0x7F;
    // il trigger del pot vale solo se non mascherato (MAME: (trigger & ~mask) << 7)
    if ((offs & 0x17) == 0x04) result &= ((unsigned)(s->pot_trigger & ~s->pot_mask[0]) << 7) | 0x7F;
    if ((offs & 0x17) == 0x05) result &= ((unsigned)(0               & ~s->pot_mask[1]) << 7) | 0x7F;
    if ((offs & 0x17) == 0x06) result &= SERVE_v | 0x7F;
    if ((offs & 0x17) == 0x07) result &= ((unsigned)SELECT_v << 6) | 0x7F;

    return (uint8_t)result;
}
#endif // SB_DIP_MAME

// ---- bus del 6502 (Sbrkout::rd6502 / wr6502 dello SPINNERINO) ----
static uint8_t sb_rd(uint16_t Addr)
{
    SbState *s = SB;
    const uint16_t la = Addr & 0x3FFF;          // bus a 14 bit (global_mask 0x3FFF)

    if (la >= 0x2800) return sbrkout_rom_cpu[la];          // ROM $2800-$3FFF
    if (la < 0x0400) return s->ram[la & 0x7F];             // zero page, mirror fino a $3FF
    if (la < 0x0800) {
        // ⭐ In MAME `bank1` punta a videoram[0x380]: vram[$380..$3FF] e' la
        // zero page (palla a $10/$18, suono a $11). Senza: palla invisibile e muto.
        const uint16_t voff = la - 0x0400;
        if (voff >= 0x380) return s->ram[voff & 0x7F];
        return s->vram[voff];
    }
    if (la < 0x0840) return sb_switch_read(s, (uint8_t)(la & 0x3F));
    // COIN: bit 0..5 a riposo alti, COIN1 = 0x40 attivo ALTO
    if (la < 0x0880) return 0x3F | ((s->b & B_COIN) ? 0x40 : 0x00);
    // START: START1 = bit 6 attivo BASSO
    if (la < 0x08C0) return (s->b & B_START) ? 0xBF : 0xFF;
    // SERVICE/TILT a riposo
    if (la < 0x0900) return 0xFF;
#if SB_POT_MAME
    // MAME sync_r: la riga VERA, e `sync2 = (hpos >= 128 && hpos <= 255)` con la
    // posizione orizzontale VERA: 384 pixel per riga in 48 cicli = 8 pixel per
    // ciclo, contati dall'inizio della riga (clockticks6502 riparte da 0 a ogni
    // quadro e ogni riga ne prende SB_CICLI_RIGA). sync2_r restituisce l'ultimo
    // valore calcolato da sync_r, come in MAME.
    if (la >= 0x0C00 && la <= 0x0FFF) {
        int32_t hpos = ((int32_t)nb6502::clockticks6502
                        - (int32_t)s->scanline * SB_CICLI_RIGA) * 8;
        if (hpos < 0) hpos = 0;
        if (hpos > 383) hpos = 383;
        s->sync2_value = (hpos >= 128 && hpos <= 255) ? 1 : 0;
        return (uint8_t)(s->scanline & 0xFF);
    }
    if (la >= 0x1000 && la <= 0x13FF) return (s->sync2_value ? 0x80 : 0x00) | 0x7F;
#endif
    // sync_r = riga corrente. Subito dopo l'NMI del pot restituisce la riga
    // dell'NMI (nmi_scanline_target), cioe' cio' che l'handler deve leggere.
    if (la >= 0x0C00 && la <= 0x0FFF) {
        if (s->pot_sample_reads > 0) {
            s->sync2_value = (uint8_t)(s->paddle_value & 1);
            s->pot_sample_reads--;
            return (uint8_t)(s->nmi_scanline_target & 0xFF);
        } else {
            s->hpos_sim++;
            s->sync2_value = (s->hpos_sim & 0x20) ? 1 : 0;
        }
        return (uint8_t)(s->scanline & 0xFF);
    }
    // sync2_r = flag di mezza riga (bit 7)
    if (la >= 0x1000 && la <= 0x13FF) {
        if (s->pot_sample_reads > 0) {
            s->sync2_value = (uint8_t)(s->paddle_value & 1);
            s->pot_sample_reads--;
        } else {
            s->hpos_sim2++;
            if ((s->hpos_sim2 & 0x07) == 0) s->sync2_value ^= 1;
        }
        return (s->sync2_value ? 0x80 : 0x00) | 0x7F;
    }
    return 0xFF;
}

static void sb_wr(uint16_t Addr, uint8_t Value)
{
    SbState *s = SB;
    const uint16_t la = Addr & 0x3FFF;
    if (la >= 0x2800) return;                   // ROM
    if (la < 0x0400) {
        s->ram[la & 0x7F] = Value;
        if ((la & 0x7F) == 0x11) s->snd = Value;
        return;
    }
    if (la < 0x0800) {
        const uint16_t voff = la - 0x0400;
        if (voff >= 0x380) {                    // alias della zero page
            s->ram[voff & 0x7F] = Value;
            if ((voff & 0x7F) == 0x11) s->snd = Value;
        } else {
            s->vram[voff] = Value;
        }
        return;
    }
    // $0C00-$0C7F: latch F9334, MAME `write_bit(offset >> 4, offset & 1)`: bit e
    // valore stanno nell'INDIRIZZO, il dato scritto si ignora.
    //   bit 1 SERVE LED · 3 LAMP1 · 4 LAMP2 · 5 POT_MASK1 · 6 POT_MASK2 · 7 COIN COUNTER
    if (la >= 0x0C00 && la < 0x0C80) {
        const uint8_t bit_n = (la >> 4) & 0x07;
        const uint8_t state = (la & 1);
        (void)Value;
#if SB_POT_MAME
        // MAME: il latch chiama q_out_cb solo quando il bit CAMBIA, e
        // pot_mask1_w fa `mask = !state; trigger = 0; update_nmi_state()`: con
        // il trigger a zero la linea NMI si ABBASSA, sempre. Nessun NMI nasce
        // da una scrittura della maschera (niente «nmi_pending»).
        {
            const bool prima = (s->outlatch >> bit_n) & 1;
            if (state) s->outlatch |=  (1 << bit_n);
            else       s->outlatch &= ~(1 << bit_n);
            if (prima != (bool)state) {
                if (bit_n == 5) { s->pot_mask[0] = !state; s->pot_trigger = 0; s->nmi_linea = false; }
                if (bit_n == 6) { s->pot_mask[1] = !state; }
            }
            return;
        }
#endif
        if (state) s->outlatch |=  (1 << bit_n);
        else       s->outlatch &= ~(1 << bit_n);
        if (bit_n == 5) {
            s->pot_mask[0] = !state;
            if (s->pot_mask[0]) {
                s->pot_trigger = 0;             // mascherato: trigger azzerato
                s->nmi_pending = false;
            } else if (s->pot_trigger && !s->nmi_fired_this_frame) {
                // smascherato con il trigger gia' latchato: MAME asserisce l'NMI
                // adesso (eseguito in sb_quadro, fuori dal core)
                s->nmi_pending = true;
            }
        } else if (bit_n == 6) {
            s->pot_mask[1] = !state;
        }
        return;
    }
    if (la >= 0x0C80 && la < 0x0D00) return;   // watchdog
    // $0E00: ack dell'IRQ -> la linea di livello si abbassa
    if (la >= 0x0E00 && la < 0x0E80) { s->irq_asserted = false; return; }
}

// Fetch degli opcode: il programma sta tutto in ROM -> lettura diretta.
static uint8_t sb_op(uint16_t Addr)
{
    const uint16_t la = Addr & 0x3FFF;
    if (la >= 0x2800) return sbrkout_rom_cpu[la];
    return sb_rd(Addr);
}

// Accensione (Sbrkout::Sbrkout + reset dello SPINNERINO). `s` e' gia' azzerata.
static void sb_accensione(SbState *s)
{
    s->bus.rd = sb_rd; s->bus.wr = sb_wr; s->bus.op = sb_op;
    ::snk6502_bus = &s->bus;         // il core di nibbler.cpp ora parla con Super Breakout
    s->outlatch = 0;
    s->paddle_value = 128;
    s->paddle_pos = 128;
    s->game_select = 0;
    s->pot_mask[0] = 1;              // F9334 a zero -> mascherato
    s->pot_mask[1] = 1;
    s->pot_trigger = 0;
    s->nmi_pending = false;
    s->pot_sample_reads = 0;
    s->irq_asserted = false;
    s->dial_avviato = false;
    s->resto16 = 0;
    s->passo16 = ec11_passo16(EC11_BASE16);
    nb6502::reset6502();
}

// LA MANOPOLA: EC11 + gamepad -> posizione assoluta del pot, 0..255 TOSATA
// (paddle vero, non un dial: [[spinnerino_paddle_dial_vs_clamp]]).
static void sb_manopola(SbState *s)
{
    // ⚠️ Conteggio MONOTONO: si tiene la propria copia e si fa la differenza;
    // al primo giro si parte dal valore corrente.
    const int32_t ora = ec11_conteggio();
    if (!s->dial_avviato) { s->dial_prec = ora; s->dial_avviato = true; }
    int32_t d = ora - s->dial_prec;
    s->dial_prec = ora;
    if (s->b & B_RIGHT) d += 1;       // il joystick = una transizione per quadro
    if (s->b & B_LEFT)  d -= 1;
    // ⚠️ Si accumula il RESTO in sedicesimi, o ai livelli bassi uno scatto
    // muoverebbe di zero (ec11_mcp.h). La divisione C tronca verso zero e il
    // resto tiene il segno: torna giusto in tutti e due i versi.
    const int32_t tot16 = d * s->passo16 * SB_PASSO_MUL + s->resto16;
    const int32_t de = tot16 / 16;
    s->resto16 = tot16 - de * 16;
    s->paddle_pos += de;
    if (s->paddle_pos < 0)   { s->paddle_pos = 0;   s->resto16 = 0; }
    if (s->paddle_pos > 255) { s->paddle_pos = 255; s->resto16 = 0; }
}

// ⛔⛔⛔ IL QUADRO SI DISEGNA COME LO VEDE IL FASCIO, RIGA PER RIGA (2026-10-17).
// Referto: «nelle modalita' a 2 racchette e con i 2 mattoncini al centro la
// racchetta a volte scompare». La sonda del banco (mk_spia.py) ha mostrato che
// la racchetta in VRAM C'E' SEMPRE: ogni quadro il gioco la CANCELLA (colonna 2,
// PC $33CA/$33CE) e la RIDISEGNA ($33FC/$344A). Con una palla lo fa dentro il
// vblank (righe 218..230); con due o tre palle la CPU ha piu' lavoro e la
// routine parte alla riga 245 e finisce alle righe 5..7 del quadro DOPO. Sul
// monitor vero non cambia niente: durante le righe visibili 0..223 la racchetta
// e' in VRAM. Ma il porting dello SPINNERINO fotografava la VRAM UNA volta, a
// FINE quadro — esattamente quando la colonna era appena stata cancellata.
// MAME disegna mentre la CPU gira (`update_partial` ogni 4 righe nel
// scanline_callback); qui si salva, all'inizio di ogni riga visibile, la riga
// di caratteri e le palle che il fascio sta per disegnare.
static inline void sb_fotografa_riga(SbState *s, uint16_t sc)
{
    if (sc >= SB_H) return;
    memcpy(s->vis_vram[sc], s->vram + (sc >> 3) * 32, 32);
    memcpy(s->vis_palle[sc], s->ram + 0x10, 16);
}

// Un quadro di macchina (Sbrkout::run_frame dello SPINNERINO).
static void sb_quadro(SbState *s)
{
    s->b = bt_get_buttons();
    sb_manopola(s);
    s->paddle_value = (uint8_t)s->paddle_pos;
    s->nmi_scanline_target = 56 + (s->paddle_value / 2);

#if SB_POT_MAME
    // MAME scanline_callback + pot_trigger_callback: IRQ alzato a ogni riga
    // 16 mod 32 e tenuto fino all'ack; il pot scatta alla riga 56 + pot/2, a
    // hpos (pot % 2) * 128 = 16 cicli, e alza il trigger; la linea NMI e'
    // `trigger & ~mask`, e il 6502 prende l'NMI sul FRONTE di salita.
    // ⚠️ Il trigger NON si azzera a inizio quadro: lo azzera solo la scrittura
    //    della maschera (pot_mask1_w).
    {
        const uint16_t pot_riga  = s->nmi_scanline_target;
        const uint32_t pot_ciclo = (s->paddle_value & 1) ? (128 / 8) : 0;
        nb6502::clockticks6502 = 0;
        nb6502::clockgoal6502  = 0;
        for (uint16_t sc = 0; sc < SB_RIGHE_QUADRO; sc++) {
            s->scanline = sc;
            sb_fotografa_riga(s, sc);
            if ((sc & 31) == 16) s->irq_asserted = true;
            for (uint32_t c = 0; c < SB_CICLI_RIGA; c += SB_FETTA) {
                if (sc == pot_riga && c == pot_ciclo) {
                    s->pot_trigger = 1;
                    const bool linea = !s->pot_mask[0];      // trigger & ~mask
                    if (linea && !s->nmi_linea) nb6502::nmi6502();
                    s->nmi_linea = linea;
                }
                if (s->irq_asserted && !(nb6502::m6502_status & 0x04))
                    nb6502::irq6502();
                nb6502::exec6502(SB_FETTA);
            }
        }
    }
#else
    // stato per-quadro
    s->pot_trigger = 0;
    s->nmi_fired_this_frame = false;
    s->nmi_pending = false;

    nb6502::clockticks6502 = 0;
    nb6502::clockgoal6502  = 0;

    for (uint16_t sc = 0; sc < SB_RIGHE_QUADRO; sc++) {
        s->scanline = sc;
        sb_fotografa_riga(s, sc);

        // IRQ 16V di LIVELLO: alzato ogni 32 righe (scarto 16), tenuto fino
        // all'ack a $0E00, consegnato SOLO col flag I a zero
        // ([[fake6502_irq_ignores_iflag]]: irq6502() non guarda I).
        if ((sc & 31) == 16) s->irq_asserted = true;
        if (s->irq_asserted && !(nb6502::m6502_status & 0x04))
            nb6502::irq6502();

        nb6502::exec6502(SB_CICLI_RIGA);

        // NMI del pot alla riga 56 + pot/2: il trigger si LATCHA sempre, l'NMI
        // parte subito se smascherato, altrimenti allo smascheramento.
        if (!s->nmi_fired_this_frame && sc == s->nmi_scanline_target) {
            s->pot_trigger = 1;
            if (s->pot_mask[0] == 0) {
                s->sync2_value      = (uint8_t)(s->paddle_value & 1);
                s->pot_sample_reads = 8;
                nb6502::nmi6502();
                s->nmi_fired_this_frame = true;
            }
        }
        if (s->nmi_pending && !s->nmi_fired_this_frame) {
            s->nmi_pending      = false;
            s->sync2_value      = (uint8_t)(s->paddle_value & 1);
            s->pot_sample_reads = 8;
            nb6502::nmi6502();
            s->nmi_fired_this_frame = true;
        }
    }
#endif // SB_POT_MAME

    // Il commutatore di MODALITA' del mobile (MAME: la porta finta SELECT, una
    // MANOPOLA a parte sul mobile) sul TASTO B: ogni pressione 0 -> 1 -> 2 -> 0.
    // ⛔⛔ Lo SPINNERINO lo metteva sul FIRE «solo in attract» (bit 3 di $00), e
    //    non poteva funzionare, per due motivi (referto 17/10: «non cambia
    //    modalita'»):
    //    1. $00 e' un CONTATORE di quadri: il bit 3 cambia ogni 8 quadri, meta'
    //       delle pressioni si perdeva;
    //    2. le note di MAME (Stephh, in testa a atari/sbrkout.cpp): «the game is
    //       reset to Cavity» nella dimostrazione, e «you can only select the game
    //       after 1st coin is inserted and before you press BUTTON1 to launch the
    //       first ball». BUTTON1 e' il SERVE, cioe' proprio il FIRE: nell'unica
    //       finestra in cui il gioco legge il selettore, premere FIRE lancia la
    //       palla. Il selettore deve stare su un tasto che il gioco non usa.
    //    Come la manopola vera, il tasto vale SEMPRE: e' il gioco a decidere
    //    quando guardarlo.
    {
        const bool b_now = (s->b & B_EXTRA) != 0;
        if (b_now && !s->sel_prev)
            s->game_select = (uint8_t)((s->game_select + 1) % 3);
        s->sel_prev = b_now;
    }
}

// ---- disegno: tilemap 32x28 di caratteri 8x8 a 1 bit + 3 palle ----
// MAME: `code = (videoram & 0x80) ? videoram : 0`, 64 caratteri (codice mod 64);
// charlayout { 4,5,6,7, 0x200*8+4..7 }: i pixel 0..3 sono i bit 3..0 del byte
// della prima meta' della ROM, i pixel 4..7 quelli della seconda.
// ⭐ Ogni riga y si disegna da cio' che il fascio ha visto (vis_vram/vis_palle,
// salvati da sb_fotografa_riga), non dalla VRAM di fine quadro.
static void sb_render(SbState *s, uint16_t *fb)
{
    for (int y = 0; y < SB_H; y++) {
        const int tile_pix_y = y & 7;
        uint16_t *riga = fb + (size_t)y * SB_W;
        for (int tile_col = 0; tile_col < 32; tile_col++) {
            const uint8_t v = s->vis_vram[y][tile_col];
            const unsigned code = (v & 0x80) ? (v & 0x3F) : 0;
            const uint8_t L = sbrkout_gfx_char[        code * 8 + tile_pix_y];
            const uint8_t R = sbrkout_gfx_char[0x200 + code * 8 + tile_pix_y];
            uint16_t *p = riga + tile_col * 8;
            for (int px = 0; px < 8; px++) {
                const uint8_t bb = (px < 4) ? L : R;
                const int bit = (bb >> (3 - (px & 3))) & 1;
                const int x = tile_col * 8 + px;
                p[px] = bit ? sb_overlay(x, y) : 0x0000;
            }
        }
    }

    // Le tre palle dalla ZERO PAGE: x a $10/$12/$14, y a $18/$1A/$1C, il bit 7
    // del byte dopo la y = «niente palla». MAME: sx = 31*8 - x, sy = 30*8 - y.
    // ⭐ Come sullo SPINNERINO: un blocco 6x6 GIALLO invece del 3x3 della ROM
    // (richiesta dell'utente la', il 3x3 si vedeva poco).
    // Riga per riga, con le posizioni che la palla aveva quando il fascio ci e'
    // passato (vis_palle[y] = zero page $10..$1F: x a +0/+2/+4, y a +8/+A/+C,
    // flag a +9/+B/+D).
    for (int y = 0; y < SB_H; y++) {
        const uint8_t *zp = s->vis_palle[y];
        uint16_t *riga = fb + (size_t)y * SB_W;
        for (int ball = 0; ball < 3; ball++) {
            if (zp[8 + ball * 2 + 1] & 0x80) continue;
            const int sy = 30 * 8 - (int)zp[8 + ball * 2];
            if (y < sy || y >= sy + 6) continue;
            const int sx = 31 * 8 - (int)zp[ball * 2];
            for (int dx = 0; dx < 6; dx++) {
                const int x = sx + dx;
                if (x < 0 || x >= SB_W) continue;
                riga[x] = COL_YELLOW;
            }
        }
    }
}

// ---- audio: il DAC a 1 bit (Audio::sbrkout_render_buffer dello SPINNERINO) ----
// MAME: ogni 4 righe `dac = (videoram[0x391] & (riga >> 2)) != 0`. Qui la riga
// avanza di SB_RIGA_HZ / PCE_SAMPLERATE a campione. Con il byte a zero, silenzio.
static void sb_audio(SbState *s, int16_t *mono, int n)
{
    const uint8_t pwm = s->snd;
    if (pwm == 0) { memset(mono, 0, (size_t)n * sizeof(int16_t)); return; }
    for (int i = 0; i < n; i++) {
        s->aud_acc += SB_RIGA_HZ;
        while (s->aud_acc >= (uint32_t)PCE_SAMPLERATE) {
            s->aud_acc -= PCE_SAMPLERATE;
            if (++s->aud_riga >= SB_RIGHE_QUADRO) s->aud_riga = 0;
        }
        const uint8_t sc4 = (uint8_t)(s->aud_riga >> 2);
        mono[i] = (pwm & sc4) ? (int16_t)SB_AMPIEZZA : (int16_t)-SB_AMPIEZZA;
    }
}
// ================================================================= FINE MOTORE

// ---------------------------------------------------------------- guscio: cabinato
#define AUD_CHUNK 64
#define FRAME_US  16667

// La scala, dal conto di GIGAS (stesso quadro, stesso verso): perche' il
// giocatore veda un 3:4 esatto con 224 campioni in larghezza e 256 in altezza,
// l'unica coppia di sedicesimi che sta nel pannello e' 49/16 e 42/16.
// ⛔ ROT270 -> PPA **0** (BATSUGUN, RAIDEN, 1943, ARKANOID 2, GIGAS, TEMPEST).
#define SB_ROT_PPA PPA_SRM_ROTATION_ANGLE_0
#define GW    784                     // 256 x 3,0625 (49/16)
#define GH    588                     // 224 x 2,625  (42/16)
#define SB_OX ((LCD_H_RES - GW) / 2)  // 120
#define SB_OY ((LCD_V_RES - GH) / 2)  // 6

struct SbCab {
    uint16_t *fb;                     // 256x224, RAM interna se c'e'
    uint16_t *gamebuf;                // GW x GH, ripiego se il PPA non scrive diretto
    size_t    fb_sz, gb_sz;
    void     *panel_fb;
#if SB_HAS_PPA
    ppa_client_handle_t ppa;
    bool      ppa_ok;
#endif
    bool      ppa_direct;
    int16_t  *aud_mono;
    int16_t  *aud_out;
    bool      audio_ok;
    int       vol_ultimo;             // barra del volume: -2 = mai disegnata
};
#define SBC ((SbCab *)SB->cab)

// ============================================================ barra del volume
// Trascritta da GIGAS (gig_vol_bar_pannello): stesso verso del pannello, stessa
// banda a destra (= in alto per il giocatore), «si ridisegna solo quando
// cambia» ([[feedback_barra_volume_player_autonomi]]). L'«ultimo valore» sta
// nella struttura del guscio, non in una static: i globali non devono salire.
static void sb_vol_bar_pannello(void)
{
    const bool acceso = bt_vol_mode();
    const int  fill   = acceso ? bt_vol_pct() : -1;
    if (fill == SBC->vol_ultimo) return;
    SBC->vol_ultimo = fill;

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

// ============================================================ scala + blit
// Trascritta da gig_scale()/gig_flush().
static void sb_scale(void)
{
    SbCab *c = SBC;
#if SB_HAS_PPA
    if (c->ppa_ok) {
        esp_cache_msync(c->fb, c->fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};          // ⚠️ SEMPRE azzerata
        op.in.buffer          = c->fb;
        op.in.pic_w           = SB_W; op.in.pic_h   = SB_H;
        op.in.block_w         = SB_W; op.in.block_h = SB_H;
        op.in.block_offset_x  = 0;    op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (c->panel_fb != nullptr);
        op.out.buffer         = direct ? c->panel_fb : c->gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : c->gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? SB_OX : 0;
        op.out.block_offset_y = direct ? SB_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = SB_ROT_PPA;
        // ⭐ Con rotazione 0 gli assi NON si scambiano ([[ppa_srm_ordine_operazioni]]).
        op.scale_x            = (float)GW / (float)SB_W;    // 3,0625
        op.scale_y            = (float)GH / (float)SB_H;    // 2,625
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(c->ppa, &op) == ESP_OK) { c->ppa_direct = direct; return; }
        c->ppa_ok = false;
    }
#endif
    // Ripiego software: nessuna rotazione. Serve solo a non restare al buio.
    c->ppa_direct = false;
    if (!c->gamebuf) return;
    const uint32_t xstep = ((uint32_t)SB_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)SB_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = c->fb + (size_t)(((uint32_t)y * ystep) >> 16) * SB_W;
        uint16_t *dst = c->gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void sb_flush(void)
{
    SbCab *c = SBC;
    if (c->ppa_direct) return;
    esp_cache_msync(c->gamebuf, c->gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(SB_OX, SB_OY, SB_OX + GW, SB_OY + GH, c->gamebuf);
}

// ============================================================ audio: il task
// Il DAC si sintetizza qui, al ritmo dell'I2S (la write bloccante tiene il
// passo); il byte dei toni lo scrive il 6502 dall'altro core (volatile). Il
// volume lo applica il DAC (audio_pce_vol_*): niente moltiplicazioni qui.
static void sb_audio_task(void *arg)
{
    SbState *s = (SbState *)arg;
    SbCab *c = (SbCab *)s->cab;
    uint32_t respiro = 0;
    for (;;) {
        sb_audio(s, c->aud_mono, AUD_CHUNK);
        for (int i = 0; i < AUD_CHUNK; i++)
            c->aud_out[i * 2] = c->aud_out[i * 2 + 1] = c->aud_mono[i];
        audio_pce_write(c->aud_out, AUD_CHUNK);
        if ((++respiro & 31) == 0) vTaskDelay(1);   // [[feedback_task_audio_indietro_watchdog]]
    }
}

// ============================================================ testo/errori
static void sb_text_direct(int x, int y, const char *s, uint16_t fg, int SCL)
{
    const int n = (int)strlen(s);
    const int W = n * 8 * SCL, H = 8 * SCL;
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
                for (int dy = 0; dy < SCL; dy++)
                    for (int dx = 0; dx < SCL; dx++)
                        buf[(row * SCL + dy) * W + (ci * 8 + col) * SCL + dx] = fg;
            }
        }
    }
    lcd.lcd_draw_bitmap(x, y, x + W, y + H, buf);
    heap_caps_free(buf);
}

// ==================================================================== task
// ⭐ IL CONTO DELLA RAM INTERNA, scritto PRIMA di flashare
// ([[feedback_audio_muto_e_ram_interna]]): l'heap interno vero e' ~305 KB.
//     stack di questo task            16.384
//     stack del task audio             4.096
//     SbState + SbCab                ~12.100   (10.752 = le righe viste dal fascio)
//     aud_mono + aud_out                 384
//     fb (256x224x2)                 114.688   <- l'unico con ripiego in PSRAM
//     ------------------------------------------
//                                    ~147.700 byte: largo. Le ROM (17 KB) sono
//     in flash (.rodata); `gamebuf` (922 KB) in PSRAM, serve solo se il PPA non
//     scrive dritto nel pannello.
static void sb_task(void *arg)
{
    (void)arg;
    lcd.clear_fb_black();
    // scritta di sistema: centrata sul PANNELLO, scala 6, come in tutti i giochi
    sb_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                   TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    // ⛔⛔⛔ L'AUDIO PRIMA DEL FRAMEBUFFER ([[feedback_audio_muto_e_ram_interna]])
    audio_pce_begin();
    SbState *s = (SbState *)heap_caps_calloc(1, sizeof(SbState), MALLOC_CAP_INTERNAL);
    if (!s) s = (SbState *)heap_caps_calloc(1, sizeof(SbState), MALLOC_CAP_SPIRAM);
    if (!s) esp_restart();
    SbCab *c = (SbCab *)heap_caps_calloc(1, sizeof(SbCab), MALLOC_CAP_INTERNAL);
    if (!c) esp_restart();
    s->cab = c;
    c->vol_ultimo = -2;
    c->aud_mono = (int16_t *)heap_caps_calloc(AUD_CHUNK, 2, MALLOC_CAP_INTERNAL);
    if (!c->aud_mono) c->aud_mono = (int16_t *)heap_caps_calloc(AUD_CHUNK, 2, MALLOC_CAP_SPIRAM);
    c->aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!c->aud_out) c->aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_SPIRAM);
    c->audio_ok = (c->aud_mono != nullptr && c->aud_out != nullptr);

    bt_input_begin();

    // La macchina si accende PRIMA del task audio (il task legge lo stato), e il
    // task si crea PRIMA del framebuffer: lo stack non ha ripiego in PSRAM
    // ([[feedback_stack_task_prenotato_per_primo]]).
    sb_accensione(s);
    if (c->audio_ok) {
        // ⚠️ La create si CONTROLLA.
        if (xTaskCreatePinnedToCore(sb_audio_task, "sb_audio", 4096,
                                    s, 5, nullptr, 0) != pdPASS)
            c->audio_ok = false;
    }

#if SB_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    c->ppa_ok = (ppa_register_client(&pc, &c->ppa) == ESP_OK);
#endif
    c->panel_fb = lcd.get_frame_buffer();

    // ---- ENCODER EC11 -------------------------------------------------
    // Idempotente (l'ha gia' chiamata `bt_input_begin`), ma porta con se' il
    // ramo d'errore: senza manopola si gioca solo col joystick, e «non fa
    // niente» non distingue un filo staccato da un difetto del codice
    // ([[feedback_tasto_esiste_ma_non_arriva]] corollario 3).
    if (!ec11_begin()) {
        char m[96];
        snprintf(m, sizeof m, TR("EC11 KO - MCP23017 NON TROVATO (I2C SDA %d SCL %d)", "EC11 KO - MCP23017 NOT FOUND (I2C SDA %d SCL %d)"),
                 (int)I2C_SDA, (int)I2C_SCL);
        sb_text_direct(40, LCD_V_RES / 2 + 80, m, 0xF800, 2);
        vTaskDelay(pdMS_TO_TICKS(3000));
    }

    #define SB_ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    c->fb_sz = SB_ALIGN_UP((size_t)SB_W * SB_H * 2, 128);
    c->gb_sz = SB_ALIGN_UP((size_t)GW * GH * 2, 128);
    c->fb = (uint16_t *)heap_caps_aligned_alloc(128, c->fb_sz, MALLOC_CAP_INTERNAL);
    if (!c->fb) c->fb = (uint16_t *)heap_caps_aligned_alloc(128, c->fb_sz, MALLOC_CAP_SPIRAM);
    c->gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, c->gb_sz, MALLOC_CAP_SPIRAM);
    if (!c->fb || !c->gamebuf) esp_restart();
    memset(c->fb, 0, c->fb_sz); memset(c->gamebuf, 0, c->gb_sz);

    lcd.clear_fb_black();
    // ⭐ Se l'audio non e' partito, lo si DICE invece di restare muti.
    if (!c->audio_ok) {
        char m[64];
        snprintf(m, sizeof m, "AUDIO KO INT %uK MAX %uK",
                 (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                 (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
        sb_text_direct(40, 40, m, 0xF800, 3);
        vTaskDelay(pdMS_TO_TICKS(3000));
        lcd.clear_fb_black();
    }

    uint32_t fcount = 0;
    int64_t start_held_since = 0;
    // ⭐⭐ L'ACCUMULATORE: emulazione a tempo VERO, disegno disaccoppiato
    // ([[feedback_multi_step_emulation]]), come TEMPEST.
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
        if (passi > 4) passi = 4;
        for (int p = 0; p < passi; p++) sb_quadro(s);

        sb_render(s, c->fb);
        sb_scale();
        sb_flush();
        if (c->ppa_direct) sb_vol_bar_pannello();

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

void sbrkout_start(void)
{
    xTaskCreatePinnedToCore(sb_task, "sbrkout", 16384, nullptr, 5, nullptr, 1);
}

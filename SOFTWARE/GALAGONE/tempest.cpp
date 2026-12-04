// ============================================================================
// tempest.cpp — TEMPEST (Atari 1981, set MAME «tempest3») sul CABINATONE,
//               menu GIOCHI SPINNER, dati su microSD.
//
// ⭐ ESISTE UN PORTING CHE GIRA, e si porta QUELLO ([[feedback_porta_non_riprogettare]]):
// SPINNERINO PLUS (`machines/tempest/`), sul device dal 08/10 («ok funziona»),
// con autofire tolto e volume regolabile dal 10/10. Il motore e' la COPIA di
// quei file (`machines/tempest/tempest_core.h`, `avg.cpp`, `mathbox.cpp`);
// le differenze sono solo d'AMBIENTE e stanno scritte in testa a tempest_core.h.
// Il banco offline (`_verify_gfx/tempest_harness`) prova che l'emulazione e'
// IDENTICA a quella dello SPINNERINO (impronta della RAM a ogni quadro).
//
// Fonte dell'emulazione: MAME `src/mame/atari/tempest.cpp`
//   GAME( 1980, tempest3, tempest, tempest, tempest, tempest_state, empty_init,
//         ROT270, "Atari", "Tempest (rev 3)", ... )
//   CPU 6502 a 1,512 MHz, IRQ 246 Hz tenuto fino a $5000, 2 POKEY, AVG, Math
//   Box, EAROM ER2055. vector.set_visarea(0, 580, 0, 570), monitor 4:3.
//
// ⭐ IL QUADRO (dal gemello STAR WARS, l'altro vettoriale del cabinato): i
// vettori si disegnano DIRETTAMENTE a 800x600 = il 4:3 del monitor vero, e il
// PPA copia a scala 1 nel pannello a x = 112. Il tubo di Tempest e' girato
// (ROT270): qui i vettori restano nelle coordinate NATIVE del tubo e la
// rotazione la fa il PANNELLO MOTORIZZATO, come GIGAS e RAIDEN (MAME ROT270 ->
// PPA 0, misurato su tre giochi). Il banco ricompone il titolo col ROT270 di
// MAME e lo confronta con lo screenshot.
//
// ⭐ IL GUSCIO (task, audio, barra del volume, EC11, caricamento da SD) e' quello
// di GIGAS: stesso menu, stesso verso del pannello, stessa manopola a dial.
//
// ⭐ IL CORE 6502 NON E' UNA TERZA COPIA: e' quella di NIBBLER (e FANTASY),
// `namespace nb6502` in nibbler.cpp, con il bus dietro il puntatore
// `snk6502_bus` (snk6502_cpu.h). Una copia in piu' costerebbe ~48 byte di
// globali ([[feedback_pce_lento_globali_soglia_vram]]) e, con IRAM_ATTR, 6 KB di
// RAM interna a TUTTI i giochi. Quella copia sta gia' in FLASH: sullo SPINNERINO
// togliere l'IRAM a Tempest e' stata la cura dei NEO GEO rallentati.
// ============================================================================
#pragma GCC optimize("O2")

#include <Arduino.h>
#include "lingua.h"   // TR(): scritta di caricamento in italiano / inglese
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_cache.h"
#if __has_include("driver/ppa.h")
  #include "driver/ppa.h"
  #define TPC_HAS_PPA 1
#else
  #define TPC_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "font8x8.h"
#include "audio_pce.h"
#include "ec11_mcp.h"
#include "sd_rom.h"
#include "snk6502_cpu.h"
#include "tempest.h"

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
// offline (_verify_gfx/tempest_harness/mk_tptest_cab.py lo ESTRAE da questo
// file). Usa solo: heap_caps_*, bt_get_buttons(), ec11_conteggio(),
// ec11_passo16(), e il core 6502 di nibbler.cpp (snk6502_cpu.h).

// ---------------------------------------------------------------- geometria
// Il quadro: 800x600 = il 4:3 del monitor, coordinate NATIVE del tubo (vedi la
// mappa TP_ORIENT 4 in avg.cpp). Sul pannello 1024x600 sta a x = 112.
#define TPC_GW          800
#define TPC_GH          600
#define TPC_OX          ((LCD_H_RES - TPC_GW) / 2)   // 112
#define TPC_OY          ((LCD_V_RES - TPC_GH) / 2)   // 0
// spessore della traccia, come STAR WARS: MAME disegna larghe beam_width e
// sfumate; qui 2 pixel pieni
#ifndef TPC_SPESSORE
#define TPC_SPESSORE    2
#endif
#define FRAME_US        16667

// ---------------------------------------------------------------- audio
// I due POKEY escono dal mix del motore (tp_mix_drain, passa-alto compreso) a
// 32 kHz, mono. SPINNERINO li portava sulla scala di valueToBuffer (guadagno
// 1700, picco ~1100); qui l'uscita e' int16 a piena scala, e il guadagno e'
// tarato sul banco in partita (vedi la riga «mix:» di mk_tptest_cab).
#ifndef TP_MIX_GAIN
#define TP_MIX_GAIN     37000.0f
#endif
#ifndef TP_MIX_CLAMP
#define TP_MIX_CLAMP    32000
#endif
#define TPC_RING        2048                    // campioni MONO, potenza di 2

// ---------------------------------------------------------------- comandi
// ⭐ LA MANOPOLA. Il gioco legge un DIAL a 4 bit che gira libero e ne fa la
// differenza fra due IRQ: oltre 7 passi per quadro la legge al contrario,
// quindi se ne danno al massimo 7 e il resto si recupera nei quadri dopo
// (trascritto da SPINNERINO, run_frame).
// Il passo e' quello di SPINNERINO: una transizione di quadratura vale
// `ec11_dial_step` (6 al livello neutro) x 3/5 = **3,6 passi**. Qui il passo
// della sensibilita' e' `ec11_passo16(EC11_BASE16)` = 32 sedicesimi al livello
// neutro, quindi 3,6 = 32/16 x 9/5: si accumula in OTTANTESIMI di passo
// (delta x passo16 x 9) e si divide per 80.
// Il gamepad (sinistra/destra) fa come su SPINNERINO, dove il joystick vale
// UNA transizione ogni 16 ms: qui una per quadro, con la stessa sensibilita'.
// ⚠️ Il verso dell'EC11 e' quello di SPINNERINO: GIGAS dimostra che
//    `ec11_conteggio()` qui e `ec11_dial_counter` la' hanno lo stesso segno
//    (entrambi i porting lo negano per il PORT_REVERSE del driver, ed entrambi
//    girano). Se al primo flash girasse al contrario e' questa costante.
#ifndef TPC_DIAL_INVERTE
#define TPC_DIAL_INVERTE 0
#endif
#define TPC_DIAL_DEN     80

// Autofire tolto (SPINNERINO 10/10, richiesta dell'utente): al fronte del FUOCO
// il tasto resta premuto finche' non si accende un posto colpo in RAM
// ($02D3-$02DA, 0 = libero) o per TPC_FIRE_MAX quadri. Il gioco guarda il
// tasto ~ogni 2,2 quadri: un impulso fisso da 1 quadro a volte non lo vede, da 3
// a volte fa 2 colpi (misurato sul banco dello SPINNERINO).
#define TPC_FIRE_MAX    4

// ---------------------------------------------------------------- il motore
// Tutto dentro `namespace nb6502`: le dichiarazioni del core che tempest_core.h
// fa (`extern uint32_t clockticks6502` ecc.) cadono cosi' sulla copia del core
// che sta in nibbler.cpp. Nessun simbolo nuovo a livello globale.
#define ENABLE_TEMPEST
#define TP_ORIENT 4
#define TP_NW     TPC_GW
#define TP_NH     TPC_GH

namespace nb6502 {

#include "machines/tempest/tempest_core.h"
#include "machines/tempest/mathbox.cpp"
#include "machines/tempest/avg.cpp"

// Lo stato del guscio che il motore deve vedere (anche nel banco): sta in heap,
// appeso a tp->guscio. La parte del solo cabinato (PPA, pannello) e' a parte.
struct TpcGioco {
    // audio: anello mono, scritto dal task di gioco e letto dal task audio
    int16_t  *ring;
    volatile uint32_t r_testa, r_coda;
    // manopola
    bool      dial_avviato;
    int32_t   dial_prec;
    int32_t   dial_acc;             // in 1/TPC_DIAL_DEN di passo
    int       passo16;              // ec11_passo16(EC11_BASE16), letto una volta
    // fuoco senza autofire
    bool      fire_prev;
    uint8_t   fire_pulse;
    // disegno: i segmenti del quadro gia' sul pannello (per spegnerli)
    TpSeg    *disegnata;
    int       ndisegnata;
    void     *cab;                  // TpcCab (solo cabinato)
};
#define tg ((TpcGioco *)tp->guscio)

// --- bus del 6502 (snk6502_cpu.h) -----------------------------------------
static uint8_t tpc_rd(uint16_t a)            { return tp_rd(a); }
static void    tpc_wr(uint16_t a, uint8_t v) { tp_wr(a, v); }
// Fetch degli opcode: il programma sta tutto in ROM $9000-$DFFF -> lettura
// diretta, come Tempest::op6502 di SPINNERINO.
static uint8_t tpc_op(uint16_t a)
{
    if ((uint16_t)(a - 0x9000) < 0x5000) return tp_rom[a - 0x9000];
    return tp_rd(a);
}
static const Snk6502Bus TPC_6502_BUS = { tpc_rd, tpc_wr, tpc_op };

// Allocazione: prima la RAM interna (se chiesta), poi la PSRAM.
static void *tpc_alloc(size_t n, bool interna)
{
    void *p = interna ? heap_caps_calloc(1, n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) : nullptr;
    if (!p) p = heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p;
}

// Lo stato del motore e del guscio. ⭐ Ordine come su SPINNERINO: l'ANELLO
// AUDIO per primo (letto 32.000 volte al secondo), poi lo stato emulato e le
// tabelle del POKEY, per ultimi i segmenti vettoriali in PSRAM
// ([[feedback_audio_muto_e_ram_interna]]).
static bool tpc_stato_nuovo(void)
{
    int16_t *ring = (int16_t *)tpc_alloc(TPC_RING * sizeof(int16_t), true);
    tp = (TpState *)tpc_alloc(sizeof(TpState), true);
    if (!tp) return false;
    tp->guscio = tpc_alloc(sizeof(TpcGioco), true);
    if (!tp->guscio) return false;
    tg->ring = ring;
    uint8_t *tab = (uint8_t *)tpc_alloc(TPK_TABLES_BYTES, true);
    if (!tab) return false;
    tp_pokey_tables_init(tab);
    for (int i = 0; i < 3; i++) {
        avg_seg[i] = (TpSeg *)tpc_alloc(AVG_MAX_SEG * sizeof(TpSeg), false);
        if (!avg_seg[i]) return false;
    }
    tg->disegnata = (TpSeg *)tpc_alloc(AVG_MAX_SEG * sizeof(TpSeg), false);
    return tg->disegnata != nullptr;
}

// Accensione (Tempest::reset di SPINNERINO): DIP di fabbrica di MAME
// (tempest.cpp INPUT_PORTS):
//   DSW1 0x00 = 1 gettone 1 partita, nessun bonus · DSW2 0x00 = 3 vite,
//   bonus a 20000, inglese, 1 credito minimo · IN2 bit0..2 = 0x07
//   (Medium1 + rating 1,3,5,7,9) · IN1 bit 4 = 1 (mobile verticale)
static void tpc_accensione(const uint8_t *rom, const uint8_t *vrom)
{
    tp_rom  = rom;
    tp_vrom = vrom;
    tp_emit = tp_mix_emit;
    for (int i = 0; i < 3; i++) avg_nseg[i] = 0;
    avg_front = 0; avg_resv = 0; avg_back = 1; avg_ran = 0;
    tp->in0 = 0x3f; tp->dsw1 = 0x00; tp->dsw2 = 0x00;
    tp->in2_dsw = 0x07; tp->in1_cab = 0xf0; tp->buttons = 0x03; tp->in2_hi = 0xe0;
    tp->knob = 0;
    tg->dial_avviato = false; tg->dial_acc = 0;
    tg->passo16 = ec11_passo16(EC11_BASE16);
    tg->fire_prev = false; tg->fire_pulse = 0;
    tg->r_testa = tg->r_coda = 0;
    tg->ndisegnata = 0;
    ::snk6502_bus = &TPC_6502_BUS;   // il core di nibbler.cpp ora parla con Tempest
    tp_power_on();
}

// La manopola: EC11 + gamepad -> passi del dial a 4 bit.
static int tpc_manopola(uint8_t b)
{
    int32_t d = 0;
    // ⚠️ Conteggio MONOTONO: si tiene la propria copia e si fa la differenza;
    // al primo giro si parte dal valore corrente (gli scatti dati durante il
    // caricamento non arrivano tutti insieme).
    const int32_t ora = ec11_conteggio();
    if (!tg->dial_avviato) { tg->dial_prec = ora; tg->dial_avviato = true; }
    d += ora - tg->dial_prec;
    tg->dial_prec = ora;
    if (b & B_RIGHT) d += 1;          // il joystick = una transizione per quadro
    if (b & B_LEFT)  d -= 1;
#if TPC_DIAL_INVERTE
    d = -d;
#endif
    tg->dial_acc += d * tg->passo16 * 9;
    int steps = 0;
    while (tg->dial_acc >=  TPC_DIAL_DEN && steps <  7) { tg->dial_acc -= TPC_DIAL_DEN; steps++; }
    while (tg->dial_acc <= -TPC_DIAL_DEN && steps > -7) { tg->dial_acc += TPC_DIAL_DEN; steps--; }
    return steps;
}

// Un quadro di macchina (Tempest::run_frame di SPINNERINO): ingressi, 25.200
// cicli con IRQ/AVG/POKEY, rilascio del fuoco, audio nell'anello.
static void tpc_quadro(void)
{
    const uint8_t b = bt_get_buttons();
    tp->in0 = 0x3f;                                    // COIN3/2/1, TILT, TEST, STEP a riposo
    if (b & B_COIN)  tp->in0 &= ~0x04;                 // COIN1
    tp->in2_hi = 0xe0;
    if (b & B_START) tp->in2_hi &= ~0x20;              // START1
    tp->buttons = 0x03;                                // porta BUTTONSP1, attiva bassa
    {
        const bool fire = (b & B_FIRE) != 0;
        if (fire && !tg->fire_prev) tg->fire_pulse = TPC_FIRE_MAX;
        tg->fire_prev = fire;
        if (tg->fire_pulse) tp->buttons &= ~0x02;
    }
    // SUPERZAPPER sul tasto B. ⭐ Sullo SPINNERINO qui c'era anche
    // `&& !(b & START)`, perche' la sequenza di START di input.cpp FABBRICA un
    // EXTRA per 240 ms. Il CABINATONE non lo fabbrica (`bt_get_buttons` non ha
    // nessuna sequenza): la toppa curerebbe un difetto che qui non c'e'
    // ([[feedback_confronta_col_gemello_sano]]: le toppe stanno da una parte sola).
    if (b & B_EXTRA) tp->buttons &= ~0x01;

    tp->knob = (uint8_t)((tp->knob + tpc_manopola(b)) & 0x0f);

    uint8_t colpi_prima = 0;
    if (tg->fire_pulse)
        for (int k = 0; k < 8; k++) if (tp->ram[0x2d3 + k]) colpi_prima |= 1u << k;
    tp_run_frame();
    if (tg->fire_pulse) {
        bool partito = false;
        for (int k = 0; k < 8; k++)
            if (tp->ram[0x2d3 + k] && !(colpi_prima & (1u << k))) partito = true;
        tg->fire_pulse = partito ? 0 : (uint8_t)(tg->fire_pulse - 1);
    }

    // audio -> anello (se pieno si scarta il nuovo: il task audio e' indietro)
    int16_t tmp[600];
    const int n = tp_mix_drain(tmp, 600);
    if (tg->ring) {
        uint32_t w = tg->r_testa;
        for (int i = 0; i < n; i++) {
            if (w - tg->r_coda >= TPC_RING) break;
            tg->ring[w & (TPC_RING - 1)] = tmp[i];
            w++;
        }
        __sync_synchronize();
        tg->r_testa = w;
    }
}

// C'e' un quadro vettoriale piu' nuovo di quello sul pannello? (avg_publish
// sceglie sempre un buffer diverso da quello prenotato, vedi avg_build)
static inline bool tpc_lista_nuova(void) { return avg_front != avg_resv; }

// ---------------------------------------------------------------- disegno
// Trascritto da STAR WARS (sw_add565 / sw_taglia / sw_linea): miscela ADD come
// MAME, Bresenham, 2 pixel di spessore, taglio sul rettangolo del quadro.
static inline uint16_t tpc_add565(uint16_t a, uint16_t b)
{
    uint32_t r = (uint32_t)(a & 0xF800) + (b & 0xF800); if (r > 0xF800) r = 0xF800;
    uint32_t g = (uint32_t)(a & 0x07E0) + (b & 0x07E0); if (g > 0x07E0) g = 0x07E0;
    uint32_t l = (uint32_t)(a & 0x001F) + (b & 0x001F); if (l > 0x001F) l = 0x001F;
    return (uint16_t)(r | g | l);
}

static inline void tpc_punto(uint16_t *fb, int x, int y, uint16_t c)
{
    if ((unsigned)x < (unsigned)TPC_GW && (unsigned)y < (unsigned)TPC_GH) {
        uint16_t *p = fb + y * TPC_GW + x;
        *p = tpc_add565(*p, c);
    }
}

static inline void tpc_spegni(uint16_t *fb, int x, int y)
{
    if ((unsigned)x < (unsigned)TPC_GW && (unsigned)y < (unsigned)TPC_GH) fb[y * TPC_GW + x] = 0;
}

// Cohen-Sutherland sul rettangolo del quadro
static bool tpc_taglia(int &x0, int &y0, int &x1, int &y1)
{
    const int XM = 0, YM = 0, XX = TPC_GW - 1, YX = TPC_GH - 1;
    auto codice = [&](int x, int y) {
        int c = 0;
        if (x < XM) c |= 1; else if (x > XX) c |= 2;
        if (y < YM) c |= 4; else if (y > YX) c |= 8;
        return c;
    };
    int c0 = codice(x0, y0), c1 = codice(x1, y1);
    for (int giri = 0; giri < 8; giri++) {
        if (!(c0 | c1)) return true;
        if (c0 & c1) return false;
        const int co = c0 ? c0 : c1;
        int64_t x = 0, y = 0;
        const int64_t dx = x1 - x0, dy = y1 - y0;
        if (co & 8)      { y = YX; x = x0 + (dy ? dx * (YX - y0) / dy : 0); }
        else if (co & 4) { y = YM; x = x0 + (dy ? dx * (YM - y0) / dy : 0); }
        else if (co & 2) { x = XX; y = y0 + (dx ? dy * (XX - x0) / dx : 0); }
        else             { x = XM; y = y0 + (dx ? dy * (XM - x0) / dx : 0); }
        if (co == c0) { x0 = (int)x; y0 = (int)y; c0 = codice(x0, y0); }
        else          { x1 = (int)x; y1 = (int)y; c1 = codice(x1, y1); }
    }
    return false;
}

// Bresenham. `cancella` = scrive 0 negli STESSI pixel che il disegno ha acceso
template <bool cancella>
static void tpc_linea(uint16_t *fb, int x0, int y0, int x1, int y1, uint16_t c)
{
    if (!tpc_taglia(x0, y0, x1, y1)) return;
    int dx = x1 - x0, dy = y1 - y0;
    const int sx = dx < 0 ? -1 : 1, sy = dy < 0 ? -1 : 1;
    dx = dx < 0 ? -dx : dx; dy = dy < 0 ? -dy : dy;
    if (dx >= dy) {
        int err = dx / 2;
        for (int i = 0; i <= dx; i++) {
            if (cancella) { tpc_spegni(fb, x0, y0); if (TPC_SPESSORE > 1) tpc_spegni(fb, x0, y0 + 1); }
            else          { tpc_punto(fb, x0, y0, c); if (TPC_SPESSORE > 1) tpc_punto(fb, x0, y0 + 1, c); }
            x0 += sx; err -= dy;
            if (err < 0) { y0 += sy; err += dx; }
        }
    } else {
        int err = dy / 2;
        for (int i = 0; i <= dy; i++) {
            if (cancella) { tpc_spegni(fb, x0, y0); if (TPC_SPESSORE > 1) tpc_spegni(fb, x0 + 1, y0); }
            else          { tpc_punto(fb, x0, y0, c); if (TPC_SPESSORE > 1) tpc_punto(fb, x0 + 1, y0, c); }
            y0 += sy; err -= dx;
            if (err < 0) { x0 += sx; err += dy; }
        }
    }
}

// Il quadro vettoriale piu' recente dentro `fb` (800x600). ⚡ Come STAR WARS il
// quadro NON si azzera tutto (960 KB di PSRAM): si spengono SOLO i pixel accesi
// dal quadro precedente, ripassando i suoi segmenti con lo stesso Bresenham.
static void tpc_render(uint16_t *fb)
{
    avg_reserve();                                  // il quadro piu' recente
    const TpSeg *p = tg->disegnata;
#ifdef TPC_RENDER_MEMSET
    memset(fb, 0, (size_t)TPC_GW * TPC_GH * 2);
#else
    for (int i = 0; i < tg->ndisegnata; i++)
        tpc_linea<true>(fb, p[i].x0, p[i].y0, p[i].x1, p[i].y1, 0);
#endif
    const int fr = avg_resv;
    const TpSeg *s = avg_seg[fr];
    const int n = avg_nseg[fr];
    for (int i = 0; i < n; i++)
        tpc_linea<false>(fb, s[i].x0, s[i].y0, s[i].x1, s[i].y1, s[i].col);
    memcpy(tg->disegnata, s, (size_t)n * sizeof(TpSeg));
    tg->ndisegnata = n;
}

} // namespace nb6502
// ================================================================= FINE MOTORE

namespace nb6502 {

// ---------------------------------------------------------------- guscio: cabinato
#define AUD_CHUNK 64

struct TpcCab {
    uint16_t *fb;                  // il quadro 800x600, PSRAM
    size_t    fb_sz;
    int16_t  *aud_out;
    bool      audio_ok;
#if TPC_HAS_PPA
    ppa_client_handle_t ppa;
    bool      ppa_ok;
    // ⚡⚡ PPA NON BLOCCANTE (da STAR WARS): finche' il PPA non ha finito, `fb`
    // NON si tocca
    SemaphoreHandle_t ppa_fatto;
    volatile bool     ppa_in_corso;
    bool      ppa_async;
#endif
    void     *panel_fb;
    int       vol_ultimo;          // barra del volume: -2 = mai disegnata
};
#define tc ((TpcCab *)tg->cab)

#if TPC_HAS_PPA
// gira in contesto di INTERRUZIONE: solo la Give, niente altro.
static bool IRAM_ATTR tpc_ppa_done(ppa_client_handle_t c, ppa_event_data_t *d, void *ud)
{
    (void)c; (void)d;
    BaseType_t sveglia = pdFALSE;
    xSemaphoreGiveFromISR((SemaphoreHandle_t)ud, &sveglia);
    return sveglia == pdTRUE;
}
static void tpc_ppa_attendi(void)
{
    if (!tc->ppa_in_corso) return;
    xSemaphoreTake(tc->ppa_fatto, pdMS_TO_TICKS(100));
    tc->ppa_in_corso = false;
}
#else
static inline void tpc_ppa_attendi(void) {}
#endif

// il quadro va sul pannello: il PPA copia 800x600 a scala 1 in (112, 0).
// ⭐ Rotazione 0: il tubo e' gia' nel verso NATIVO e il pannello girato fa il
// ROT270 (MAME ROT270 -> PPA 0, come GIGAS e RAIDEN).
static void tpc_presenta(void)
{
    esp_cache_msync(tc->fb, tc->fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
#if TPC_HAS_PPA
    if (tc->ppa_ok && tc->panel_fb) {
        ppa_srm_oper_config_t op = {};      // ⚠️ SEMPRE azzerata
        op.in.buffer          = tc->fb;
        op.in.pic_w           = TPC_GW;  op.in.pic_h   = TPC_GH;
        op.in.block_w         = TPC_GW;  op.in.block_h = TPC_GH;
        op.in.block_offset_x  = 0;       op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        op.out.buffer         = tc->panel_fb;
        op.out.buffer_size    = (size_t)LCD_H_RES * LCD_V_RES * 2;
        op.out.pic_w          = LCD_H_RES;
        op.out.pic_h          = LCD_V_RES;
        op.out.block_offset_x = TPC_OX;
        op.out.block_offset_y = TPC_OY;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = PPA_SRM_ROTATION_ANGLE_0;
        op.scale_x            = 1.0f;
        op.scale_y            = 1.0f;
        op.mode               = tc->ppa_async ? PPA_TRANS_MODE_NON_BLOCKING
                                              : PPA_TRANS_MODE_BLOCKING;
        op.user_data          = tc->ppa_fatto;
        if (ppa_do_scale_rotate_mirror(tc->ppa, &op) == ESP_OK) {
            tc->ppa_in_corso = tc->ppa_async;
            return;
        }
        tc->ppa_ok = false;
    }
#endif
    lcd.lcd_draw_bitmap(TPC_OX, TPC_OY, TPC_OX + TPC_GW, TPC_OY + TPC_GH, tc->fb);
}

// ============================================================ barra del volume
// Trascritta da GIGAS (gig_vol_bar_pannello), che ha lo STESSO verso del
// pannello (MAME ROT270, PPA 0): stessa geometria, stessa banda a destra del
// pannello (= in alto per il giocatore), «si ridisegna solo quando cambia»
// ([[feedback_barra_volume_player_autonomi]]). La banda a destra (x 912..1023)
// non la tocca nessun altro: il PPA scrive solo 112..911.
// ⚠️ L'«ultimo valore» sta nella struttura del guscio, non in una static: i
// globali non devono salire.
static void tpc_vol_bar_pannello(void)
{
    const bool acceso = bt_vol_mode();
    const int  fill   = acceso ? bt_vol_pct() : -1;
    if (fill == tc->vol_ultimo) return;
    tc->vol_ultimo = fill;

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

// ---------------------------------------------------------------- audio: il task
// Il suono lo PRODUCE il motore (533 campioni per quadro, al tempo emulato);
// qui si svuota l'anello al ritmo dell'I2S. Se l'anello e' vuoto si manda
// silenzio, e la write bloccante tiene comunque il passo. Il volume lo applica
// il DAC (audio_pce_vol_*): niente moltiplicazioni qui.
static void tpc_audio_task(void *arg)
{
    (void)arg;
    uint32_t respiro = 0;
    for (;;) {
        for (int i = 0; i < AUD_CHUNK; i++) {
            int16_t v = 0;
            if (tg->r_coda != tg->r_testa) {
                __sync_synchronize();
                v = tg->ring[tg->r_coda & (TPC_RING - 1)];
                tg->r_coda = tg->r_coda + 1;
            }
            tc->aud_out[i * 2] = tc->aud_out[i * 2 + 1] = v;
        }
        audio_pce_write(tc->aud_out, AUD_CHUNK);
        if ((++respiro & 31) == 0) vTaskDelay(1);   // [[feedback_task_audio_indietro_watchdog]]
    }
}

// ============================================================ testo/errori
static void tpc_text_direct(int x, int y, const char *s, uint16_t fg, int SC)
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

// Errore a schermo, poi si torna alla lista (come GIGAS).
static void tpc_fatal(const char *riga2)
{
    lcd.clear_fb_black();
    tpc_text_direct(40, LCD_V_RES / 2 - 60, TR("TEMPEST: DATI NON CARICATI", "TEMPEST: DATA NOT LOADED"), 0xF800, 3);
    tpc_text_direct(40, LCD_V_RES / 2,      riga2,                         0xFFE0, 3);
    tpc_text_direct(40, LCD_V_RES / 2 + 60, TR("COPIA LA CARTELLA tempest SULLA SD", "COPY THE tempest FOLDER TO THE SD"), 0xFFFF, 2);
    vTaskDelay(pdMS_TO_TICKS(6000));
    lcd.clear_fb_black();
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

// ==================================================================== task
// ⭐ IL CONTO DELLA RAM INTERNA, scritto PRIMA di flashare
// ([[feedback_audio_muto_e_ram_interna]]): l'heap interno vero e' ~305 KB.
//     stack di questo task            16.384
//     stack del task audio             4.096
//     anello audio (2048 x 2)          4.096
//     TpState (RAM, VRAM, POKEY, mix)  ~12.000
//     tabelle POKEY (poly17 + poly9)   17.406
//     ROM calde (cpu + vettori)        24.576   (lette a ogni istruzione)
//     aud_out + guscio                   ~400
//     ------------------------------------------
//                                    ~79.000 byte: largo. Il quadro 800x600
//     (960 KB) e le quattro liste di segmenti (100 KB) vanno in PSRAM.
static void tpc_task(void *arg)
{
    (void)arg;
    char err[96] = {0};

    lcd.clear_fb_black();
    // scritta di sistema: centrata sul PANNELLO, scala 6, come in tutti i giochi
    tpc_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                    TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    // ⛔⛔⛔ L'AUDIO PRIMA DEL FRAMEBUFFER ([[feedback_audio_muto_e_ram_interna]]):
    // il codec, l'anello (dentro tpc_stato_nuovo, per primo) e il buffer d'uscita.
    audio_pce_begin();
    if (!tpc_stato_nuovo()) esp_restart();
    tg->cab = heap_caps_calloc(1, sizeof(TpcCab), MALLOC_CAP_INTERNAL);
    if (!tg->cab) esp_restart();
    tc->vol_ultimo = -2;
    tc->aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!tc->aud_out) tc->aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_SPIRAM);
    tc->audio_ok = (tc->aud_out != nullptr && tg->ring != nullptr);

    // ---- i dati dalla microSD: le ROM sono CALDE (fetch) -> RAM interna ----
    if (!sd_mount_ready()) tpc_fatal(TR("SD NON MONTATA", "SD NOT MOUNTED"));
    struct { const char *p; size_t n; uint8_t *d; } F[2] = {
        { "/sdcard/tempest/cpu.bin",    0x5000, nullptr },
        { "/sdcard/tempest/vector.bin", 0x1000, nullptr },
    };
    for (int i = 0; i < 2; i++) {
        F[i].d = (uint8_t *)heap_caps_malloc(F[i].n, MALLOC_CAP_INTERNAL);
        if (!F[i].d) F[i].d = (uint8_t *)heap_caps_malloc(F[i].n, MALLOC_CAP_SPIRAM);
        if (!F[i].d) tpc_fatal(TR("MEMORIA ESAURITA", "OUT OF MEMORY"));
        // ⛔ sd_read_exact vuole la dimensione ESATTA del file ([[fantasy_cabinatone_port]])
        if (sd_read_exact(F[i].p, F[i].d, F[i].n) != F[i].n) {
            snprintf(err, sizeof err, TR("MANCA/ERRATO %s", "MISSING/BAD %s"), F[i].p + 8);
            tpc_fatal(err);
        }
    }

#if TPC_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    pc.max_pending_trans_num = 1;       // una trasferta in volo per volta
    tc->ppa_ok = (ppa_register_client(&pc, &tc->ppa) == ESP_OK);
    // ⚠️ L'asincrono si accende SOLO se semaforo e callback ci sono davvero.
    if (tc->ppa_ok) {
        tc->ppa_fatto = xSemaphoreCreateBinary();
        if (tc->ppa_fatto) {
            ppa_event_callbacks_t cbs = {};
            cbs.on_trans_done = tpc_ppa_done;
            tc->ppa_async = (ppa_client_register_event_callbacks(tc->ppa, &cbs) == ESP_OK);
        }
    }
#endif
    tc->panel_fb = lcd.get_frame_buffer();

    bt_input_begin();

    // La macchina si accende PRIMA del task audio (il task legge l'anello), e
    // il task si crea PRIMA del framebuffer: lo stack non ha ripiego in PSRAM
    // ([[feedback_stack_task_prenotato_per_primo]]).
    tpc_accensione(F[0].d, F[1].d);
    if (tc->audio_ok) {
        // ⚠️ La create si CONTROLLA.
        if (xTaskCreatePinnedToCore(tpc_audio_task, "tp_audio", 4096,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            tc->audio_ok = false;
    }

    // ---- ENCODER EC11 -------------------------------------------------
    // Idempotente (l'ha gia' chiamata `bt_input_begin`), ma porta con se' il
    // ramo d'errore: senza manopola si gioca solo col joystick, e «non fa
    // niente» non distingue un filo staccato da un difetto del codice
    // ([[feedback_tasto_esiste_ma_non_arriva]] corollario 3).
    if (!ec11_begin()) {
        char m[96];
        snprintf(m, sizeof m, TR("EC11 KO - MCP23017 NON TROVATO (I2C SDA %d SCL %d)", "EC11 KO - MCP23017 NOT FOUND (I2C SDA %d SCL %d)"),
                 (int)I2C_SDA, (int)I2C_SCL);
        tpc_text_direct(40, LCD_V_RES / 2 + 80, m, 0xF800, 2);
        vTaskDelay(pdMS_TO_TICKS(3000));
    }

    #define TPC_ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    tc->fb_sz = TPC_ALIGN_UP((size_t)TPC_GW * TPC_GH * 2, 128);
    tc->fb = (uint16_t *)heap_caps_aligned_alloc(128, tc->fb_sz, MALLOC_CAP_SPIRAM);
    if (!tc->fb) tpc_fatal(TR("MEMORIA VIDEO ESAURITA", "OUT OF VIDEO MEMORY"));
    memset(tc->fb, 0, tc->fb_sz);

    lcd.clear_fb_black();
    // ⭐ Se l'audio non e' partito, lo si DICE invece di restare muti.
    if (!tc->audio_ok) {
        char m[64];
        snprintf(m, sizeof m, "AUDIO KO INT %uK MAX %uK",
                 (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                 (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
        tpc_text_direct(40, 40, m, 0xF800, 3);
        vTaskDelay(pdMS_TO_TICKS(3000));
        lcd.clear_fb_black();
    }

    uint32_t fcount = 0;
    int64_t start_held_since = 0;
    // ⭐⭐ L'ACCUMULATORE: emulazione a tempo VERO, disegno disaccoppiato
    // ([[feedback_multi_step_emulation]]). Sullo SPINNERINO era il free-run.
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
        for (int p = 0; p < passi; p++) tpc_quadro();     // non tocca `fb`
        // si ridisegna SOLO se c'e' una lista nuova: il pannello tiene l'ultimo
        // quadro da solo
        if (tpc_lista_nuova()) {
            // ⚡⚡ QUI si aspetta il PPA avviato col quadro precedente: da adesso
            // si riscrive `fb`, che e' quello che stava leggendo.
            tpc_ppa_attendi();
            tpc_render(tc->fb);
            tpc_presenta();                               // ⚡ avvia il PPA e torna subito
        }
        tpc_vol_bar_pannello();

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

    tpc_ppa_attendi();
    lcd.clear_fb_black();
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

} // namespace nb6502

void tempest_start(void)
{
    xTaskCreatePinnedToCore(nb6502::tpc_task, "tempest", 16384, nullptr, 5, nullptr, 1);
}

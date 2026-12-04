// ============================================================================
// OPERATION WOLF (Taito, 1987) — set `opwolf` (World, rev 2, set 1)
// ============================================================================
// Sparatutto a pistola. Sul cabinato la mitragliatrice non c'e': il MIRINO si
// muove col joystick, A spara, B lancia la granata (vedi ow_read_inputs).
//
// HARDWARE, preso dal driver e non dedotto
//   68000 @ 8 MHz (16 MHz / 2) — IRQ **5** di livello a ogni vblank
//   Z80 @ 4 MHz (8 MHz / 2) — banco di 4x16 KB su 0x4000-0x7FFF
//   YM2151 @ 4 MHz — la sua porta di uscita E' il bankswitch del Z80
//   2x MSM5205 @ 384 kHz, prescaler S48_4B -> 8000 Hz
//   PC060HA "ciu" — il latch dei comandi 68000 <-> Z80, con NMI
//   PC080SN — due tilemap 64x64 di tile 8x8, con scroll e rowscroll
//   PC090OJ — 256 sprite 16x16
//   schermo 320x256, **visibile 320x240** (`set_visarea(0, 319, 8, 247)`)
//   palette 2048 colori **xxxxRRRRGGGGBBBB**, 60 Hz, MAME **ROT0**
//
// ============================================================================
// ⛔⛔⛔ IL C-CHIP E' SIMULATO, NON EMULATO — ed e' la scelta che rende
// possibile questo porting con le ROM che abbiamo
// ============================================================================
// Il Taito TC0030CMD ("c-chip") e' un microcontrollore di protezione. MAME oggi
// lo emula per davvero e per farlo chiede un NONO file nel set, `b20-18.73`
// (2 KB, l'EPROM interna), che nella nostra zip **non c'e'**.
// Qui si usa invece la **simulazione** di MAME 0.200,
// `src/mame/machine/opwolf.cpp` (Bryan McPhail): 43 KB ricavati dal prototipo
// NON protetto e dall'osservazione della PCB vera, che l'autore dichiara
// «100% accurate gameplay» e che gira esattamente con le ROM che ci sono.
//
// ⚠️ Cosa fa il c-chip, cioe' cosa si rompe se questa parte e' sbagliata:
//   - conta i GETTONI e i crediti (la tabella delle monete la legge dalla ROM);
//   - tiene la difficolta' e la rialza dopo il sesto livello;
//   - tiene il numero di nemici/elicotteri/carri/barche di ogni livello e
//     decide QUANDO il livello e' finito;
//   - riversa in RAM condivisa la tabella dei nemici del livello (comando 0xf5);
//   - fa comparire i boss e le sequenze speciali scrivendo in `cchip_ram[0x5f]`
//     il numero di una funzione che il 68000 aspetta.
// Non e' «una protezione da aggirare»: e' meta' della logica di gioco.
//
// ⭐⭐ IL GEMELLO E' **CABAL**: stessa coppia YM2151 + DUE MSM5205, stesso
// schema «puntatore / fine / mezzo-byte dentro la ROM». Il decoder MSM5205 e'
// trascritto da `cabal.cpp` — tavola dei passi compresa — cambiando **un solo
// numero**, il clock (375000 -> 384000): il prescaler S48_4B e' lo stesso.
// ⛔ Il LATCH dei comandi invece NON e' quello di Cabal (li' era il modulo
// Seibu): qui e' il PC060HA di Taito, che e' un'altra cosa — quattro byte per
// verso, una modalita' scelta da una porta, e un NMI al Z80.
//
// ⭐ GEOMETRIA, il caso piu' pulito del progetto: 320x240 e' **4:3 ESATTO**,
// quindi il PPA scala di **2,5 su tutti e due gli assi** (800x600) e il blit va
// a x=112, y=0. Nessun pixel non quadro, nessuna coppia di scale da ricavare.
// ⚠️ Il conto e' rifatto qui sotto e non copiato da un gioco accanto: «e' un
// altro orizzontale» descrive il mobile, non il segnale
// ([[feedback_costante_del_primo_caso]], corollario MotoRace).
//
// I DATI stanno sulla microSD in /sdcard/opwolf/ (2,81 MB), prodotti da
// `romconv_opwolf.py`. La grafica arriva GIA' DECODIFICATA (1 byte per pixel).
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
#include "freertos/semphr.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "sd_rom.h"
#include "font8x8.h"
#include "audio_pce.h"
#include "opwolf.h"

#if __has_include("driver/ppa.h")
#include "driver/ppa.h"
#define OW_HAS_PPA 1
#else
#define OW_HAS_PPA 0
#endif

extern "C" {
#include "mamedef.h"
#include "ym2151.h"
}
#include "cpus/z80/Z80.h"
#include "z80_bus.h"

// Musashi
extern "C" {
#include "cpus/m68k/m68k.h"
#include "cpus/m68k/m68kops.h"
}
#include "m68k_bus.h"

#include "machines/opwolf/opwolf_cchip_data.h"

extern jd9165_lcd lcd;

// bit del gamepad (come chooser.cpp / input_bt.cpp)
#define B_LEFT  0x01
#define B_RIGHT 0x02
#define B_UP    0x04
#define B_DOWN  0x08
#define B_FIRE  0x10
#define B_START 0x20
#define B_COIN  0x40
#define B_EXTRA 0x80

// ---------------------------------------------------------------- geometria
// `set_size(40*8, 32*8)` = 320x256, `set_visarea(0*8, 40*8-1, 1*8, 31*8-1)`
// = x 0..319, y **8..247**. Percio' tutto cio' che si disegna usa coordinate di
// SCHERMO e poi sottrae 8 sulla y.
#define OW_W      320
#define OW_H      240
#define OW_YTOP   8              // prima riga visibile dello schermo 320x256

// ⭐ 320x240 e' 4:3 esatto: 800x600 e' la scala 2,5 su entrambi gli assi, cioe'
// 40/16 — multiplo del passo del PPA — e riempie il pannello in altezza.
#define OW_ROT_PPA PPA_SRM_ROTATION_ANGLE_0
#define GW    800
#define GH    600
#define OW_OX ((LCD_H_RES - GW) / 2)     // 112
#define OW_OY ((LCD_V_RES - GH) / 2)     // 0

// PACING: 60 Hz tondi (`set_refresh_hz(60)` nel driver)
#define FRAME_US     16667
#define M68K_HZ      8000000
#define CYC_FRAME    (M68K_HZ / 60)              // 133.333 cicli per quadro
// Fette per quadro. Qui NON servono a disegnare (niente effetti raster: il
// quadro si compone tutto insieme a fine ciclo); servono perche' i comandi al
// sonoro arrivino distribuiti nel tempo. MAME usa `QUANTUM_TIME(600 Hz)`, cioe'
// **10 fette per quadro**, col commento «enough for the sound CPU to read all
// commands»: 16 sta dalla parte giusta.
#define INTERLEAVE   16

// ---------------------------------------------------------------- memorie
#define ROM_SIZE     0x40000     // ROM 68000        256 KB  PSRAM
#define RAM_SIZE     0x8000      //  work RAM         32 KB
#define PALRAM_SIZE  0x1000      //  palette RAM       4 KB  (2048 colori)
#define SCRRAM_SIZE  0x10000     //  PC080SN          64 KB  (2 tilemap + rowscroll)
#define OBJRAM_SIZE  0x4000      //  PC090OJ          16 KB
#define CCHIP_SIZE   (0x400 * 8) //  RAM del c-chip    8 KB  (8 banchi da 1 KB)
#define SNDROM_SIZE  0x10000     //  ROM Z80          64 KB  PSRAM
#define SNDRAM_SIZE  0x1000      //  RAM Z80           4 KB
#define SCRGFX_SIZE  0x100000    //  tile 8x8 decodificati   1 MB PSRAM
#define SPRGFX_SIZE  0x100000    //  sprite 16x16 decodif.   1 MB PSRAM
#define ADPCM_SIZE   0x80000     //  campioni MSM5205      512 KB PSRAM
#define PAL_N        2048

// ⭐ Le due tabelle di Musashi le alloca il chiamante (m68k_set_tables): 256 KB
// di salti + 320 KB di cicli, in PSRAM. Stesse misure di cabal/shinobi/toki.
#define M68K_JUMP_SIZE   (0x10000 * sizeof(void *))
#define M68K_CYC_SIZE    (5 * 0x10000)

static uint8_t  *prg = nullptr;
static uint8_t  *ram = nullptr;
static uint8_t  *palram = nullptr, *scrram = nullptr, *objram = nullptr;
static uint8_t  *cchip_ram = nullptr;
static uint16_t *pal565 = nullptr;
static uint8_t  *gfx_scr = nullptr, *gfx_spr = nullptr;
static uint8_t  *snd_rom = nullptr, *adpcm_rom = nullptr;
static void     *m68k_jump = nullptr, *m68k_cyc = nullptr;

// video
static uint16_t *fb = nullptr, *gamebuf = nullptr;
static size_t    fb_sz = 0, gb_sz = 0;
static bool      fb_interno = false;
static void     *panel_fb = nullptr;
#if OW_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
static bool ppa_ok = false;
// ⚡ PPA NON BLOCCANTE, come cabal/toki/shinobi: il core non resta fermo ad
// aspettare un acceleratore hardware. Il prezzo e' una regola di sequenza:
// finche' il PPA non ha finito, `fb` NON si tocca (lo sta LEGGENDO).
static SemaphoreHandle_t ppa_fatto = nullptr;
static volatile bool     ppa_in_corso = false;
static bool              ppa_async = false;

static bool IRAM_ATTR ow_ppa_done(ppa_client_handle_t c, ppa_event_data_t *d, void *ud)
{
    (void)c; (void)d;
    BaseType_t sveglia = pdFALSE;
    xSemaphoreGiveFromISR((SemaphoreHandle_t)ud, &sveglia);
    return sveglia == pdTRUE;
}

static void ow_ppa_attendi(void)
{
    if (!ppa_in_corso) return;
    xSemaphoreTake(ppa_fatto, pdMS_TO_TICKS(100));
    ppa_in_corso = false;
}
#else
static inline void ow_ppa_attendi(void) {}
#endif
static bool ppa_direct = false;

// stack del task audio, PRENOTATO prima del framebuffer (vedi ow_task)
#define OW_AUD_STACK 8192
static StaticTask_t  ow_aud_tcb;
static StackType_t  *ow_aud_stack = nullptr;

// ⚠️ Queste due stanno QUI e non piu' in basso per DUE motivi insieme:
//   1. le legge l'overlay, che viene prima del resto del video;
//   2. devono restare **dentro il blocco che l'harness estrae** (da
//      `#define OW_W` fino a questa riga), o il banco offline non compila piu'
//      ([[feedback_harness_orfani_segnalano_rollback]]).
// Scroll delle due tilemap del PC080SN: `bgscroll* = -ctrl`.
static int16_t bgscrollx[2] = { 0, 0 }, bgscrolly[2] = { 0, 0 };
// Quanti sprite hanno messo almeno un pixel a schermo in QUESTO quadro: serve a
// distinguere «i nemici non vengono disegnati» da «vengono disegnati e qualcosa
// li copre» — due cause diverse e due lavori diversi.
static uint32_t ow_spr_disegnati = 0;

static void ow_text_direct(int x, int y, const char *s, uint16_t fg, int SC);

static void ow_fatal(const char *msg)
{
    lcd.clear_fb_black();
    ow_text_direct(40, LCD_V_RES / 2 - 24, msg, 0xF800, 4);
    vTaskDelay(pdMS_TO_TICKS(6000));
    esp_restart();
}

// ============================================================ overlay prestazioni
// ⭐⭐ SPENTO a gioco chiuso (2026-09-14). Si rimette a 1 e basta: e' uno
// strumento PERMANENTE, non codice di debug da cancellare.
// ⭐⭐⭐ QUESTO OVERLAY HA CHIUSO DUE CASI, e vale la pena ricordarlo:
//   · «molto lento» -> ha detto REN 41,0 su 47,2 ms (l'87% nel renderer),
//     EMU 5,6, SCA 0,6, e `MEM E` = framebuffer finito in PSRAM. Senza, avrei
//     ottimizzato il 68000, che era il 12%.
//   · «i nemici spariscono» -> le due righe FGY e SPR, aggiunte apposta, hanno
//     dato `FGY -8` + `SPR 73`: il primo piano era a posto e gli sprite
//     c'erano. Da li' restava solo l'ordine di disegno, che era rovesciato.
//     Dieci minuti di strumento contro cinque flash di tentativi
//     ([[feedback_quando_il_banco_non_riproduce]]).
// Le otto righe dicono FPS, CARICO, PICCO e la RIPARTIZIONE, presa **prima**
// dell'attesa di pacing — dopo, il totale sarebbe sempre FRAME_US e non direbbe
// niente ([[feedback_fps_a_passo_fisso_sono_ciechi]]).
// ⭐ Qui EMU, REN e SCA sono separabili per costruzione: `ow_run_*` fa solo il
// 68000, `ow_render()` disegna, `ow_scale()` parla col PPA.
// ⚠️ Va compilato anche a 0 (lezione di SHINOBI: le bandiere dentro l'`#if` lo
// rompevano). Si spegne rimettendo 0 e basta.
#define OW_PROF 0
#if OW_PROF
// Blocchi audio prodotti, contati DAL TASK AUDIO (core 0) e letti dal ciclo di
// emulazione (core 1): `volatile` perche' attraversa i due core. E' l'unico
// modo di vedere da fuori se il task audio sta in pari
// ([[feedback_task_audio_indietro_watchdog]]).
static volatile uint32_t ow_aud_blocchi = 0;
// campionata UNA VOLTA all'avvio: `heap_caps_get_free_size` prende il lock
// dell'heap e non va in un ciclo di disegno ([[feedback_no_costly_calls_in_render]]).
static uint32_t ow_lib_kb = 0;

#define PF_N   10        // ⭐ due righe in piu': FGY e SPR, vedi ow_perf_tick
// ⭐⭐⭐ I CARATTERI SI FANNO GRANDI. SEMPRE.
// Chi legge queste righe non e' seduto davanti a un monitor: e' in piedi
// davanti al mobile, a un metro, col gioco che si muove dietro. A scala 1
// (8 px su un pannello 1024x600) **non si leggono**, e un dato che non si
// riesce a leggere non e' uno strumento a meta': non esiste
// ([[feedback_overlay_caratteri_grandi]], regola dell'utente del 14/09 —
// la prima stesura di questo overlay era proprio a scala 1).
// ⚠️ Quando non ci sta si accorcia il TESTO, non si rimpicciolisce il
// carattere: le otto etichette sono tutte di **7 caratteri esatti**, e
// 7 x 8 x 2 = **112 px** = la banda nera a sinistra del gioco, al pixel.
#define PF_X   0              // la banda e' 0..111: si parte dal bordo
#define PF_Y   16
#define PF_DY  22             // 16 px di testo + 6 di respiro
#define PF_SC  2              // ⭐ LA MANOPOLA: alzare qui per farli piu' grandi
                              //   (a 3 sconfinano sul gioco: 168 px contro 112,
                              //    ed e' un prezzo accettabile — l'overlay e'
                              //    acceso solo quando serve)

static uint32_t pf_emu = 0, pf_ren = 0, pf_sca = 0, pf_picco = 0, pf_quadri = 0;
static int64_t  pf_t0 = 0;
static uint32_t pf_aud0 = 0;
static char     pf_riga[PF_N][12];
static uint16_t pf_col[PF_N];
static bool     pf_da_disegnare = false;

static void ow_perf_tick(uint32_t us_emu, uint32_t us_ren, uint32_t us_sca)
{
    const uint32_t us_tot = us_emu + us_ren + us_sca;
    pf_emu += us_emu; pf_ren += us_ren; pf_sca += us_sca;
    if (us_tot > pf_picco) pf_picco = us_tot;
    pf_quadri++;

    const int64_t ora = esp_timer_get_time();
    if (pf_t0 == 0) { pf_t0 = ora; pf_aud0 = ow_aud_blocchi; return; }
    const int64_t dt = ora - pf_t0;
    if (dt < 1000000) return;                     // una volta al secondo

    const uint32_t n     = pf_quadri ? pf_quadri : 1;
    const uint32_t fps10 = (uint32_t)((uint64_t)pf_quadri * 10000000ULL / (uint64_t)dt);
    const uint32_t med   = (pf_emu + pf_ren + pf_sca) / n;
    uint32_t car = (uint32_t)((uint64_t)med * 100ULL / (uint64_t)FRAME_US);
    uint32_t aud = (uint32_t)((uint64_t)(ow_aud_blocchi - pf_aud0) * 1000000ULL / (uint64_t)dt);
    uint32_t e10 = pf_emu / n / 100, r10 = pf_ren / n / 100;
    uint32_t s10 = pf_sca / n / 100, p10 = pf_picco / 100;
    if (car > 999) car = 999;
    if (aud > 9999) aud = 9999;
    if (e10 > 999) e10 = 999;  if (r10 > 999) r10 = 999;
    if (s10 > 999) s10 = 999;  if (p10 > 999) p10 = 999;

    pf_emu = pf_ren = pf_sca = 0; pf_picco = 0; pf_quadri = 0;
    pf_t0  = ora; pf_aud0 = ow_aud_blocchi;

    // ⭐ verde con margine, giallo sopra l'85%, rosso quando si perdono quadri:
    // il colore si legge da lontano, il numero no.
    const uint16_t c = (car >= 100) ? 0xF800 : (car >= 85 ? 0xFFE0 : 0x07E0);
    char n0[12], n1[12], n2[12], n3[12], n4[12], n5[12], n6[12], n7[12];
    snprintf(n0, sizeof n0, "FPS%2lu.%lu", (unsigned long)(fps10 / 10), (unsigned long)(fps10 % 10));
    snprintf(n1, sizeof n1, "CAR%3lu%%",   (unsigned long)car);
    snprintf(n2, sizeof n2, "PIC%2lu.%lu", (unsigned long)(p10 / 10), (unsigned long)(p10 % 10));
    snprintf(n3, sizeof n3, "EMU%2lu.%lu", (unsigned long)(e10 / 10), (unsigned long)(e10 % 10));
    snprintf(n4, sizeof n4, "REN%2lu.%lu", (unsigned long)(r10 / 10), (unsigned long)(r10 % 10));
    snprintf(n5, sizeof n5, "SCA%2lu.%lu", (unsigned long)(s10 / 10), (unsigned long)(s10 % 10));
    snprintf(n6, sizeof n6, "AUD%4lu",     (unsigned long)aud);
    // ⭐⭐ `I` o `E` = dove e' finito il FRAMEBUFFER (Interna o Esterna/PSRAM).
    // E' **la riga piu' importante di tutte** per questo gioco: 150 KB sono
    // oltre il confine dei ~120, e se dice `E` la causa della lentezza e'
    // quasi certamente li' ([[feedback_ottimizzare_contando_accessi]] caso 6).
    // ⚠️ 7 caratteri esatti come tutte le altre: "MEMI 46" / "MEME 49".
    snprintf(n7, sizeof n7, "MEM%c%3lu", fb_interno ? 'I' : 'E',
             (unsigned long)(ow_lib_kb > 999 ? 999 : ow_lib_kb));

    // ⭐⭐ LE DUE RIGHE CHE DISCRIMINANO, da leggere NEL MOMENTO in cui un nemico
    // sparisce ([[feedback_quando_il_banco_non_riproduce]]: il banco offline non
    // riproduce il sintomo, quindi il dato deve venire dal cabinato):
    //   FGY = lo scroll verticale del PRIMO PIANO. Se quando spariscono vale
    //         ~248-264 invece di ~-8, allora e' il primo piano che li copre.
    //   SPR = quanti sprite hanno messo ALMENO UN PIXEL a schermo. Se crolla a
    //         zero, i nemici non vengono proprio disegnati — causa opposta.
    char n8[12], n9[12];
    snprintf(n8, sizeof n8, "FGY%4d", (int)bgscrolly[1]);
    snprintf(n9, sizeof n9, "SPR%4lu", (unsigned long)(ow_spr_disegnati > 9999 ? 9999 : ow_spr_disegnati));

    const char *nuove[PF_N] = { n0, n1, n2, n3, n4, n5, n6, n7, n8, n9 };
    const uint16_t colori[PF_N] = { c, c, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF,
                                    0x07FF, 0xFFE0, 0xF81F, 0xF81F };
    for (int i = 0; i < PF_N; i++) {
        if (!strcmp(nuove[i], pf_riga[i]) && pf_col[i] == colori[i]) continue;
        strncpy(pf_riga[i], nuove[i], sizeof pf_riga[i] - 1);
        pf_col[i] = colori[i];
        pf_da_disegnare = true;
    }
    // ⛔⛔ QUI SI MISURA E BASTA. Col PPA NON BLOCCANTE, disegnare adesso
    // vorrebbe dire toccare la banda del pannello mentre l'acceleratore sta
    // ancora scrivendo il rettangolo del gioco. Il disegno lo fa
    // ow_perf_disegna(), chiamata DOPO ow_ppa_attendi().
}

static void ow_perf_disegna(void)
{
    if (!pf_da_disegnare) return;
    pf_da_disegnare = false;
    for (int i = 0; i < PF_N; i++)
        if (pf_riga[i][0])
            ow_text_direct(PF_X, PF_Y + i * PF_DY, pf_riga[i], pf_col[i], PF_SC);
}
#endif


// ============================================================ palette
// `MCFG_PALETTE_FORMAT(xxxxRRRRGGGGBBBB)`: **R nei bit 8-11, G nei 4-7, B nei
// 0-3**, ognuno replicato a 8 bit (`pal4bit`: x<<4 | x).
// ⛔⛔ NON e' l'ordine di CABAL, che e' xBGR444 (R nei bit BASSI): copiare quella
// riga darebbe un'immagine con rosso e blu scambiati, che e' proprio il tipo di
// difetto che «sembra quasi giusto» ([[feedback_costante_del_primo_caso]]).
// ⚠️ La palette la scrive il 68000, quindi la word in memoria e' BIG-ENDIAN.
// ⛔⛔⛔ CINQUE bit per canale, non quattro — e la differenza l'ha decisa il
// driver di OGGI, non quello vecchio:
//     MAME 0.200 : `palette_device::xxxxRRRRGGGGBBBB`        (4 bit)
//     MAME di OGGI: `palette_device::xRGBRRRRGGGGBBBB_bit0`  (**5 bit**)
// I bit 12-14, che la formula vecchia butta via, sono il bit MENO significativo
// di ciascun canale. La conversione esatta e' `emupal.cpp`:
//     r = pal5bit( ((raw >> 7) & 0x1e) | ((raw >> 14) & 0x01) )
//     g = pal5bit( ((raw >> 3) & 0x1e) | ((raw >> 13) & 0x01) )
//     b = pal5bit( ((raw << 1) & 0x1e) | ((raw >> 12) & 0x01) )
//
// ⚠️⚠️ E QUESTO SPIEGA UN «0 PIXEL DIVERSI» CHE ERA UN FALSO AMICO: il titolo
// combaciava perfettamente con lo screenshot dell'ADB **perche' anche quello
// viene da un MAME vecchio**, con la stessa formula a 4 bit. Due copie che si
// confermano a vicenda non sono una verifica
// ([[feedback_mame_driver_source]] corollario ARKANOID/FROGGER,
//  [[feedback_verify_against_source_not_copy]]).
// 👉 Da adesso il titolo NON sara' piu' a 0 pixel dallo screenshot dell'ADB, ed
// e' ATTESO: seguiamo il driver di oggi, e lo scarto e' quello.
static inline uint16_t opwolf_rgb565(uint16_t p)
{
    const unsigned r5 = ((p >> 7) & 0x1e) | ((p >> 14) & 0x01);
    const unsigned g5 = ((p >> 3) & 0x1e) | ((p >> 13) & 0x01);
    const unsigned b5 = ((p << 1) & 0x1e) | ((p >> 12) & 0x01);
    // pal5bit: 5 bit -> 8 bit. In RGB565 R e B tornano a 5 bit (identita') e
    // solo il VERDE va portato a 6: (v*63+15)/31 e' l'arrotondamento giusto.
    const unsigned G6 = (g5 * 63 + 15) / 31;
    return (uint16_t)((r5 << 11) | (G6 << 5) | b5);
}

// ⚡ conversione IN SCRITTURA: poche decine di scritture per quadro contro
// ~77.000 pixel disegnati ([[feedback_ottimizzare_contando_accessi]]).
static inline void pal_touch(uint32_t e)
{
    if (!pal565 || e >= PAL_N) return;
    pal565[e] = opwolf_rgb565((uint16_t)((palram[e * 2] << 8) | palram[e * 2 + 1]));
}

static void pal_rebuild(void)
{
    for (uint32_t e = 0; e < PAL_N; e++) pal_touch(e);
}

// ============================================================ PC080SN
// Due tilemap 64x64 di tile 8x8 = 512x512 pixel, pen 0 trasparente.
//   RAM word 0x0000-0x1fff  tilemap 0 (fondo)   : 2 word per tile
//   RAM word 0x2000-0x20ff  rowscroll tilemap 0
//   RAM word 0x4000-0x5fff  tilemap 1 (davanti)
//   RAM word 0x6000-0x60ff  rowscroll tilemap 1
// (in BYTE: 0x0000, 0x4000, 0x8000, 0xc000 — come dice l'intestazione del chip)
//
// Per ogni tile:  attr = ram[2*i], code = ram[2*i+1] & 0x3fff
//                 color = attr & 0x1ff,  bit14 = flipX, bit15 = flipY
//
// SCROLL: `m_bgscrollx[l] = -ctrl[l]`, `m_bgscrolly[l] = -ctrl[l+2]`, e le
// tilemap hanno **scrolldx = -16**, scrolldy = 0.
// In MAME una tilemap disegnata con scroll S ha origine a S, cioe'
//     pixel sorgente = pixel schermo - (scroll + scrolldx)
// da cui la formula usata qui sotto.
static uint16_t sn_ctrl[8] = { 0 };
// ⛔⛔⛔ DUE CHIP, DUE REGISTRI, DUE VARIABILI — e per tre flash sono stati UNO.
// Il flip dello schermo esiste in due posti INDIPENDENTI:
//   · `pc080sn::m_ctrl[4]` bit 0, scritto a **0xC50000** -> ribalta le TILEMAP
//   · `pc090oj::m_ctrl`    bit 0, scritto a **0xD01BFE** -> ribalta gli SPRITE
// Io li facevo scrivere tutti e due sulla STESSA variabile, che poi usavo solo
// per gli sprite. Cosi' bastava che il gioco toccasse il registro delle
// TILEMAP perche' la trasformazione degli sprite (`x = 320-x-16`,
// `y = 256-y-16`, flip invertiti) si accendesse o spegnesse **quando non
// doveva**: tutti i nemici saltavano di colpo dall'altra parte dello schermo,
// specchiati. Per il giocatore: **spariscono**.
// ⭐ Ed e' anche il motivo per cui il TITOLO era perfetto e il gioco no: nel
// titolo quel registro non viene toccato. Un difetto che si nasconde proprio
// nella schermata che si usa per verificare.
// 👉 La regola: **due registri di due chip diversi non condividono una
// variabile**, nemmeno se "vogliono dire la stessa cosa". Il momento in cui
// divergono non da' nessun errore — sposta soltanto tutto, altrove.
static bool sn_flip = false;      // PC080SN: ribalta le tilemap (DIP OFF: resta 0)
static bool oj_flip = false;      // PC090OJ: ribalta gli sprite

// ⭐ Contatore permanente: dice se questo gioco usa davvero il ROWSCROLL. Il
// chip ce l'ha, ma il commento di MAME avverte «only verified to exist on
// Topspeed». Invece di dedurlo si CONTA ([[feedback_ottimizzare_contando_accessi]]).
static uint32_t ow_rowscroll_n = 0;
// ⭐ quante volte un colore ha chiesto una voce di palette che NON ESISTE.
// Zero = il gioco sta dentro i 128 banchi dichiarati dalla GFXDECODE.
static uint32_t ow_pal_fuori_n = 0;
// ⭐ quanti sprite hanno chiesto un codice OLTRE la fine della ROM. Zero = il
// gioco sta dentro; diverso da zero = senza il modulo si disegnava spazzatura.
static uint32_t ow_spr_fuori_n = 0;
static uint32_t ow_fg_alto_w = 0, ow_fg_basso_w = 0;
// ⭐ quante volte i due flip CAMBIANO valore: se il flip delle TILEMAP
// cambia anche una sola volta, prima faceva saltare tutti gli sprite.
static uint32_t ow_snflip_n = 0, ow_ojflip_n = 0;

static inline uint16_t sn_w(int wordoff)      // word big-endian dalla RAM del chip
{
    const uint8_t *v = scrram + wordoff * 2;
    return (uint16_t)((v[0] << 8) | v[1]);
}

// Disegna una delle due tilemap dentro `fb`.
//   layer 0 = fondo, disegnato OPACO (TILEMAP_DRAW_OPAQUE) -> riempie tutto
//   layer 1 = davanti, pen 0 trasparente
//
// ⚡⚡⚡ NIENTE PRIORITY BITMAP: 75 KB e ~307.000 accessi per quadro RISPARMIATI.
// MAME tiene una mappa di priorita' (1 = fondo, 2 = primo piano) e poi disegna
// gli sprite con maschera 0xfc, cioe' «sopra il fondo, sotto il primo piano».
// Lo stesso identico risultato si ottiene **cambiando l'ORDINE di disegno**:
//     fondo (opaco)  ->  sprite  ->  primo piano (trasparente)
// perche' il primo piano, disegnato per ultimo, copre gli sprite esattamente
// dove la maschera glielo avrebbe impedito.
// ⭐ MAME la mappa ce l'ha perche' i suoi layer sono bitmap separate e il
// motore e' generico; qui si disegna dritti dentro `fb` e l'ordine basta.
// ⚠️ Non e' un'approssimazione: e' equivalente, e la prova e' l'IMPRONTA di
// tutti i quadri, identica prima e dopo ([[feedback_ottimizzare_contando_accessi]]:
// se cambia un pixel non e' un'ottimizzazione, e' un bug).
// ⚠️⚠️ TOPPA DICHIARATA, NON UNA CURA — e va tolta appena si trova la causa.
// In certi quadri il gioco porta lo scroll Y del PRIMO PIANO a **256 esatti**
// (mezza tilemap), e li' la tilemap contiene una schermata CIANO OPACA che
// copre tutto, sprite compresi. Per il giocatore: **i nemici spariscono dietro
// lo sfondo**, che e' il referto dell'utente.
//
// ⛔ Il perche' NON l'ho trovato, e lo scrivo invece di far finta:
//   · la formula dello scroll e' confermata dalla FONTE definitiva
//     (`tilemap.cpp`, `effective_colscroll`: src = dest - (dy - scroll), e con
//     dy = 0 fa dest + scroll, che e' cio' che faccio);
//   · gli indirizzi delle due tilemap sono quelli del chip (0x0000 e 0x8000);
//   · **0** colori fuori palette, **0** sprite fuori ROM, titolo IDENTICO a MAME;
//   · il gioco **scrive davvero** in quella meta' (41.216 volte in 2400 quadri):
//     non e' memoria dimenticata;
//   · lo scroll **non cambia dentro il quadro** (1 volta su 2000): non e' un
//     problema di QUANDO leggo.
// Resta che un gioco pubblicato non lampeggia ciano: **il difetto e' mio** e la
// causa e' aperta ([[feedback_verify_before_estimate]]: si dice cio' che si e'
// misurato, non cio' che si spera).
//
// Finche' non si trova, qui si salta il primo piano quando punta a quella
// meta': il gioco torna giocabile e non si perde niente di visibile, perche'
// li' c'e' solo il riempimento. A **0** si torna al comportamento fedele.
#define OW_SALTA_FG_META_BASSA 1

static void sn_draw_layer(int layer, bool opaque)
{
    const int wbase = (layer == 0) ? 0x0000 : 0x4000;      // in WORD
    const int rbase = (layer == 0) ? 0x2000 : 0x6000;      // rowscroll, in WORD
    const int sy_off = bgscrolly[layer];

#if OW_SALTA_FG_META_BASSA
    // il primo piano parcheggiato nella meta' bassa: non lo si disegna.
    if (layer == 1 && ((OW_YTOP + sy_off) & 0x1ff) >= 256) return;
#endif

    for (int y = 0; y < OW_H; y++) {
        const int screen_y = y + OW_YTOP;
        // ⭐⭐ IL VERSO DELLO SCROLL viene da `topspeed_custom_draw`, che sta
        // dentro `pc080sn.cpp` e rifa' A MANO, per QUESTO stesso chip, cio' che
        // la tilemap di MAME fa dietro le quinte:
        //     sx = bgscrollx[layer] + 16;   y_index = bgscrolly[layer] + y;
        //     x_index = sx - bgscroll_ram[layer][row_index];
        //     pixel = src[x_index & 0x1ff];  x_index++;
        // cioe' **sorgente = destinazione + scroll**, non meno.
        // ⛔ Scritto al contrario il gioco disegna lo stesso e sembra quasi
        // giusto: il titolo esce TRASLATO e l'HUD resta sopra. E' cosi' che si
        // e' visto — GUARDANDO l'immagine, non ragionandoci
        // ([[feedback_dump_framebuffer_first]]).
        const int src_y = (screen_y + sy_off) & 0x1ff;

        // rowscroll: l'indice e' la riga di SCHERMO (in topspeed
        // `row_index = (src_y_index - bgscrolly) & 0x1ff`, che si semplifica).
        const int j = screen_y & 0xff;
        const int rs = (int16_t)sn_w(rbase + j);
        if (rs) ow_rowscroll_n++;
        const int sx_off = bgscrollx[layer] + 16 - rs;     // +16 = -scrolldx

        uint16_t *dst = fb + (size_t)y * OW_W;
        const int ty = (src_y >> 3) & 63;
        const int fy = src_y & 7;

        // ⚡⚡ SI AVANZA PER TILE, NON PER PIXEL.
        // La prima stesura rileggeva attributo e codice — cioe' QUATTRO letture
        // dalla RAM del chip piu' il calcolo dell'indice — a **ogni singolo
        // pixel**: 307.200 volte per quadro invece di 38.400, otto volte il
        // necessario. Sul cabinato l'overlay ha detto **REN 41,0 ms** su un
        // budget di 16,67 (carico 289%, 20 fps) con EMU 5,6 e SCA 0,6: il collo
        // di bottiglia era qui, e solo qui — e a dirlo e' stato lo STRUMENTO,
        // non un'ipotesi ([[feedback_una_modifica_per_flash]]).
        // ⭐ E' [[feedback_ottimizzare_contando_accessi]] alla lettera: non si
        // sposta memoria, si **issa fuori dal ciclo cio' che e' costante** —
        // dentro un tile attributo, codice, riga di grafica e base della
        // palette non cambiano mai.
        // ⚠️ L'immagine deve restare IDENTICA: se cambia un pixel non e'
        // un'ottimizzazione, e' un bug. Provato con l'harness, 0 pixel diversi.
        int x = 0;
        while (x < OW_W) {
            const int src_x = (x + sx_off) & 0x1ff;
            const int px0   = src_x & 7;               // dove si entra nel tile
            int n = 8 - px0;                           // pixel fino a fine tile
            if (x + n > OW_W) n = OW_W - x;

            const int idx = ty * 64 + ((src_x >> 3) & 63);
            const uint16_t attr = sn_w(wbase + idx * 2);
            const uint16_t code = sn_w(wbase + idx * 2 + 1) & 0x3fff;
            const int py = (attr & 0x8000) ? (7 - fy) : fy;     // flip Y
            const uint8_t *row = gfx_scr + ((size_t)code << 6) + py * 8;

            // ⛔⛔ IL COLORE VA MASCHERATO: `attr & 0x1ff` arriva a **511**, ma
            // la GFXDECODE del driver dichiara **128 banchi** di 16 colori
            // (`GFXDECODE_ENTRY(..., 0, 128)`) = le 2048 voci della palette.
            // Senza maschera l'indice arriva a 8191 e si legge **fuori da
            // `pal565`**: memoria di qualcun altro, cioe' colori che cambiano
            // col resto del binario — un difetto a orologeria.
            // ⭐ Ora il controllo si fa UNA VOLTA PER TILE, non per pixel.
            const uint32_t base = (uint32_t)((attr & 0x1ff) << 4);
            if (base + 15u >= PAL_N) ow_pal_fuori_n++;
            const uint16_t *pal = pal565 + (base & (PAL_N - 16));

            if (attr & 0x4000) {                        // flip X
                for (int i = 0; i < n; i++) {
                    const uint8_t pen = row[7 - (px0 + i)];
                    if (!opaque && pen == 0) continue;
                    dst[x + i] = pal[pen];
                }
            } else {
                for (int i = 0; i < n; i++) {
                    const uint8_t pen = row[px0 + i];
                    if (!opaque && pen == 0) continue;
                    dst[x + i] = pal[pen];
                }
            }
            x += n;
        }
    }
}

// ============================================================ PC090OJ
// 256 sprite da 4 word. Il primo ha la priorita' piu' alta sulla carta, ma MAME
// li disegna in ordine crescente e l'ultimo copre: si trascrive quell'ordine
// ([[feedback_porta_non_riprogettare]]).
//   word 0: bit15 flipY, bit14 flipX, bit0-3 banco di colore
//   word 1: y (9 bit)
//   word 2: codice (13 bit)
//   word 3: x (9 bit)
static uint16_t sprite_ctrl = 0;

static inline uint16_t obj_w(int wordoff)
{
    const uint8_t *v = objram + wordoff * 2;
    return (uint16_t)((v[0] << 8) | v[1]);
}

static void oj_draw_sprites(void)
{
    ow_spr_disegnati = 0;
    // `sprite_colbank = (m_sprite_ctrl & 0xf) << 4`, e sprite_ctrl viene da
    // opwolf_spritectrl_w: `set_sprite_ctrl((data & 0xe0) >> 5)`.
    const int colbank = (sprite_ctrl & 0x0f) << 4;

    // ⛔⛔⛔ SI DISEGNA DALL'ULTIMO AL PRIMO, e non e' un dettaglio di stile.
    // Il commento in testa al chip lo dice in una riga:
    //     «First sprite has *highest* priority»
    // Disegnando in avanti (0, 4, 8, ...) l'ULTIMO finisce sopra, cioe' il primo
    // ha la priorita' piu' BASSA: **la priorita' fra sprite e' ROVESCIATA**.
    // Andando all'indietro, il primo si disegna per ultimo e resta sopra tutti,
    // che e' la regola del chip. FBNeo fa esattamente questo:
    //     `for (Offset = 0x400 - 4; Offset >= 0; Offset -= 4)`
    //
    // ⭐⭐ PERCHE' SI VEDEVA COSI' MALE, ed e' la parte che conta: in Operation
    // Wolf **molti elementi della scena — capanne, casse, bidoni — SONO SPRITE**,
    // non tilemap. Con l'ordine rovesciato i nemici (indici bassi, priorita'
    // alta) finivano DIETRO a quegli oggetti: per il giocatore «i nemici
    // spariscono quando passano davanti alla grafica di sfondo».
    //
    // ⭐⭐⭐ L'hanno deciso DUE NUMERI letti dal cabinato, non un ragionamento:
    // `FGY -8` (il primo piano era al suo posto, quindi non copriva lui) e
    // `SPR 73` (gli sprite venivano disegnati, e parecchi). Se sono disegnati e
    // non e' il primo piano a nasconderli, a coprirli sono **gli altri sprite**
    // — e da li' restava una cosa sola da guardare: l'ordine.
    // ⚠️ MAME, nel ramo con la priority-callback, usa l'ordine crescente: ma li'
    // la priorita' la arbitra la sua priority bitmap. Qui si segue il chip e
    // l'implementazione che fa girare il gioco
    // ([[feedback_confronta_col_gemello_sano]]).
    for (int offs = 0x800 / 2 - 4; offs >= 0; offs -= 4) {
        const uint16_t d0 = obj_w(offs);
        int flipy = (d0 & 0x8000) ? 1 : 0;
        int flipx = (d0 & 0x4000) ? 1 : 0;
        const int color = (d0 & 0x000f) | colbank;

        const uint16_t code = obj_w(offs + 2) & 0x1fff;
        int x = obj_w(offs + 3) & 0x1ff;
        int y = obj_w(offs + 1) & 0x1ff;

        // coordinate con segno
        if (x > 0x140) x -= 0x200;
        if (y > 0x140) y -= 0x200;

        // ⭐ `if (!(m_ctrl & 1))` del PC090OJ: e' il SUO registro, non quello
        // delle tilemap. Col bit a 0 (il caso normale) la trasformazione SI
        // applica — non e' un ramo d'eccezione, e' la via principale.
        if (!oj_flip) {
            x = 320 - x - 16;
            y = 256 - y - 16;
            flipx = !flipx;
            flipy = !flipy;
        }

        // ⛔⛔⛔ IL CODICE DELLO SPRITE VA RIPORTATO DENTRO LA ROM.
        // Il PC090OJ da' **13 bit** di codice (`& 0x1fff` = 0..8191), ma la ROM
        // degli sprite e' 1 MB = **4096** sprite da 16x16. Senza il modulo, uno
        // sprite con codice >= 4096 legge **fino a 1 MB oltre la fine del
        // buffer**: memoria di qualcun altro, disegnata a schermo come se fosse
        // grafica. E' il «la grafica dei nemici si sovrappone a quella statica»
        // del referto — roba che compare sopra la scena e non c'entra niente.
        // ⭐ MAME non lo dice a parole, lo fa: `gfx_element::get_data()` e'
        //   `m_gfxdata + code % m_total_elements * m_char_modulo`
        // e `m_total_elements` = 0x80000 / 128 = **4096**. Il modulo e' parte
        // del disegno, non una difesa ([[feedback_verify_against_source_not_copy]]:
        // la fonte e' il CORPO della funzione, non la sua firma).
        // ⚠️ Sui TILE invece non serve: `& 0x3fff` = 16383 e la ROM ne ha
        // 16384 esatti — verificato, non dato per buono.
        const uint8_t *src = gfx_spr + ((size_t)(code & 0x0fff) << 8);
        if (code >= 0x1000) ow_spr_fuori_n++;
        bool visto = false;
        const int palbase = color << 4;
        for (int py = 0; py < 16; py++) {
            const int sy = y + py - OW_YTOP;
            if (sy < 0 || sy >= OW_H) continue;
            const int ry = flipy ? 15 - py : py;
            uint16_t *dst = fb + (size_t)sy * OW_W;
            for (int px = 0; px < 16; px++) {
                const int sx = x + px;
                if (sx < 0 || sx >= OW_W) continue;
                const int rx = flipx ? 15 - px : px;
                const uint8_t pen = src[ry * 16 + rx];
                if (pen == 0) continue;                  // transpen 0
                dst[sx] = pal565[palbase + pen];
                visto = true;
            }
        }
        if (visto) ow_spr_disegnati++;
    }
}

// ============================================================ il MIRINO
// ⛔⛔⛔ IL GIOCO NON DISEGNA NESSUN MIRINO, ED E' CORRETTO COSI'.
// Su Operation Wolf si punta con la **mitragliatrice fisica** montata sul
// mobile: a schermo non c'e' niente da seguire. Chi lo disegna e' MAME, come
// aiuto per chi gioca col mouse, e il driver lo dichiara in chiaro:
//     PORT_BIT( 0xff, 0x80, IPT_LIGHTGUN_X ) **PORT_CROSSHAIR(X, 1.0, 0.0, 0)**
// ⭐ Provato, non dedotto: nella schermata di selezione della missione, che e'
// FERMA, due mire agli ANTIPODI danno **0 pixel diversi**. Il gioco non reagisce
// a dove punti finche' non spari — il cursore non esiste proprio.
//
// 👉 Su questa console pero' si mira col JOYSTICK, e senza un riferimento a
// schermo il gioco e' ingiocabile. Quindi il mirino lo disegniamo noi, ed e' un
// **adattamento d'ambiente dichiarato**, come il joystick al posto della
// pistola — non un pezzo di emulazione ([[feedback_porta_non_riprogettare]]:
// l'adattamento va messo nell'ambiente, non dentro cio' che gia' funziona).
//
// ⛔⛔ E LA POSIZIONE NON E' QUELLA DEL CROSSHAIR DI MAME.
// MAME disegna il suo a `valore_grezzo/255 * larghezza`, cioe' a (112,141) per
// p1x=90 p1y=150. Ma il GIOCO, a quella stessa mira, legge **(129,134)**:
//     gun_x = p1x * 320/256 + 0x15 + gun_xoffs
//     gun_y = p1y - 0x24 + gun_yoffs
// e **e' li' che arriva il colpo**. Quel `320/256` tradisce la natura del
// numero: mappa 0..255 sulla LARGHEZZA DELLO SCHERMO, quindi `gun_x`/`gun_y`
// sono gia' pixel di schermo, non un valore astratto.
// 👉 Il mirino si mette dove va il COLPO, non dove MAME aiuta chi usa il mouse:
// altrimenti si spara 17 px a fianco di dove si vede la croce, e il giocatore
// darebbe la colpa alla mira. I due offset sono la **calibrazione della
// pistola vera**, e vengono dalla ROM: seguirli e' l'unico modo di far
// coincidere mirino e proiettile per costruzione.
// ⚠️ `gun_y` e' in coordinate di SCHERMO (320x256): nel nostro `fb`, che parte
// dalla riga 8, va tolto OW_YTOP.
// ⭐ Ritocco fine del mirino, in pixel. A 0 la croce sta dove il gioco crede
// che si stia puntando; si toccano solo se il referto dice che e' fuori registro.
#define OW_MIRA_DX   0
#define OW_MIRA_DY   0
#define OW_MIRA_R    7        // raggio della croce
#define OW_MIRA_GAP  2        // buco al centro, per non coprire il bersaglio

// La posizione della pistola in unita' grezze 0..255 (centro 0x80), e i due
// offset che il driver RICAVA dalla ROM in `init_opwolf` — World e US hanno
// hardware di puntamento diverso, quindi non sono costanti scelte da noi.
// Il gioco li rimappa cosi': gun_x = P1X*320/256 + 0x15 + gun_xoffs
//                            gun_y = P1Y - 0x24 + gun_yoffs
static int gun_xoffs = 0, gun_yoffs = 0;
static int p1x = 0x80, p1y = 0x80;

static inline void mira_punto(int x, int y, uint16_t c)
{
    if (x < 0 || x >= OW_W || y < 0 || y >= OW_H) return;
    fb[(size_t)y * OW_W + x] = c;
}

static void ow_draw_mirino(void)
{
    // ⛔⛔⛔ QUI CI SONO CASCATO, e il referto e' stato
    // *«se miro alla M mi da' la lettera di fianco a sinistra»*.
    // La formula che il gioco LEGGE e' questa:
    //     int scaled = (p1x * 320) / 256;   // il commento di MAME dice:
    //                                       // «remap 8 bit input value into
    //                                       //  0-319 VISIBLE RANGE»
    //     return scaled + 0x15 + gun_xoffs;
    // ⭐ **`scaled` E' GIA' IL PIXEL DI SCHERMO** — lo dice quel commento. Il
    // `+0x15 + gun_xoffs` non e' una posizione: e' la **CALIBRAZIONE della
    // pistola vera**, cioe' quello che l'hardware aggiunge per conto suo.
    // Mettendolo anche nel disegno, la croce usciva **17 px piu' a destra** del
    // punto mirato: su un bersaglio grosso non si vede, su una griglia di
    // LETTERE prende quella accanto.
    // ⚠️ E il test che avevo fatto — «sparo sui 4 riquadri della selezione
    // missione e parte quello giusto» — **non poteva accorgersene**: quei
    // riquadri sono larghi piu' di 100 px. Una prova si fa sul bersaglio piu'
    // PICCOLO che il gioco ha, non sul piu' comodo
    // ([[feedback_misurare_anche_cosa_non_cerchi]]: la metrica va presa dove il
    // difetto si manifesta).
    // ⭐ E LA VERTICALE SEGUE LA STESSA REGOLA: `p1y` e' gia' la riga di
    // schermo, e `-0x24 + gun_yoffs` e' calibrazione, non posizione. Nel nostro
    // `fb`, che parte dalla riga 8, si toglie solo OW_YTOP.
    //
    // ⛔⛔⛔ E QUI HO SBAGLIATO UNA VOLTA, in un modo che vale la pena ricordare.
    // Avevo questa correzione gia' in mano — **+16 px**, calcolata — e l'ho
    // SCARTATA perche' il referto diceva «la lettera **di fianco**» e non
    // «sopra». Ho preso il SILENZIO dell'utente su un asse per una conferma che
    // quell'asse fosse a posto. Referto successivo: *«se spari alla lettera
    // sopra si seleziona quella sotto»* — l'errore verticale c'era eccome, ed
    // erano esattamente quei 16 px.
    // 👉 **«Non ne ha parlato» non vuol dire «e' a posto».** Chi gioca riporta
    // il difetto piu' evidente, non l'elenco completo: con la croce fuori di 17
    // px in orizzontale, l'errore verticale non poteva nemmeno essere isolato.
    // E' [[feedback_guardia_sbagliata_sull_input]] applicato agli ASSI invece
    // che ai tasti: *«un referto che nomina un tasto solo non vuol dire che sia
    // rotto un tasto solo»*.
    // ⭐ MANOPOLA: se restasse fuori registro si ritocca QUI, e in nessun altro
    // posto — due numeri, non venti.
    const int cx = (p1x * 320) / 256 + OW_MIRA_DX;
    const int cy = p1y - OW_YTOP     + OW_MIRA_DY;

    // ⭐ Prima il contorno NERO (spesso 3) e poi il bianco sopra (spesso 1):
    // cosi' si vede sia sul cielo chiaro sia sulla giungla scura. Un mirino di
    // un colore solo sparisce meta' delle volte — e sparisce proprio quando
    // serve, cioe' quando c'e' qualcosa dietro.
    for (int pass = 0; pass < 2; pass++) {
        const uint16_t c = pass ? 0xFFFF : 0x0000;
        const int s = pass ? 0 : 1;
        for (int d = OW_MIRA_GAP; d <= OW_MIRA_R; d++)
            for (int o = -s; o <= s; o++) {
                mira_punto(cx - d, cy + o, c);   mira_punto(cx + d, cy + o, c);
                mira_punto(cx + o, cy - d, c);   mira_punto(cx + o, cy + d, c);
            }
    }
}

// ============================================================ barra volume
// Barra verde del volume (COIN tenuto da solo = modalita' volume, vedi
// input_bt.cpp; il mascheramento dei tasti lo fa gia' `bt_get_buttons()`).
// ⚠️ NON DEVE LAMPEGGIARE, ed e' garantito dal PUNTO in cui si disegna: dentro
// `fb`, alla risoluzione nativa, come ULTIMA cosa del quadro. Cosi' passa dal
// PPA insieme al gioco e non esiste un quadro in cui il gioco c'e' e la barra
// no ([[feedback_vol_bar_no_flicker]]).
// Misure: **240x9 a y=4, centrata** — le stesse di shinobi.cpp, goldnaxe.cpp e
// outrun.cpp, cioe' gli altri giochi col quadro largo 320 e il monitor DRITTO
// ([[feedback_barra_volume_player_autonomi]] corollario: il criterio e' come sta
// il monitor, non la risoluzione — batsugun e dogyuun sono larghi 320 pure loro
// ma stanno GIRATI, e infatti usano 200).
static void ow_draw_vol_bar(void)
{
    if (!bt_vol_mode()) return;
    const int BW = 240, BH = 9, BX = (OW_W - BW) / 2, BY = 4;
    const int vfill = BW * bt_vol_pct() / 100;
    for (int y = 0; y < BH; y++) {
        uint16_t *row = fb + (size_t)(BY + y) * OW_W + BX;
        for (int x = 0; x < BW; x++) {
            const bool bordo = (y < 1 || y >= BH - 1 || x < 1 || x >= BW - 1);
            row[x] = bordo ? 0xFFFF : (x < vfill ? 0x07E0 : 0x2104);
        }
    }
}

// ============================================================ il quadro
// ⚡⚡⚡ L'ORDINE E' LA PRIORITA'. MAME disegna fondo, primo piano e poi gli
// sprite con la maschera 0xfc su una priority bitmap; qui si disegna
//     fondo (opaco) -> SPRITE -> primo piano (trasparente)
// e il risultato e' **lo stesso pixel per pixel**, perche' il primo piano
// disegnato per ultimo copre gli sprite esattamente dove la maschera glielo
// avrebbe impedito. Costo risparmiato: 75 KB di RAM interna e ~307.000 accessi
// per quadro. Provato con l'impronta di 1200 quadri: **identica**.
static void ow_render(void)
{
    sn_draw_layer(0, true);      // fondo, OPACO: riempie tutto `fb`
    oj_draw_sprites();           // gli sprite stanno FRA i due piani
    sn_draw_layer(1, false);     // primo piano, pen 0 trasparente
    ow_draw_mirino();            // ⭐ lo aggiungiamo NOI: vedi sopra
    ow_draw_vol_bar();           // sopra a tutto, ultima cosa dentro fb
}

// ============================================================ C-CHIP (simulato)
// Trascrizione di MAME 0.200 src/mame/machine/opwolf.cpp. Gira **a 60 Hz**, una
// volta per quadro, piu' un comando differito (0xf5) che MAME fa scattare dopo
// 80.000 cicli del 68000.
static uint8_t  cc_bank = 0, cc_cmd = 0;
static uint8_t  cc_last_7a = 0, cc_last_04 = 0xfc, cc_last_05 = 0xff;
static uint8_t  cc_coins_for_credit[2] = { 1, 1 }, cc_credits_for_coin[2] = { 1, 1 };
static uint8_t  cc_coins[2] = { 0, 0 };
static uint8_t  c588 = 0, c589 = 0, c58a = 0;
static uint8_t  trg1b, trg2, trg2b, trg2c, trg3b, trg13b, trg4, trg5, trg7, trg8, trg9;
static int      cc_region = 0;
static int32_t  cc_cmd_cycles = -1;      // <0 = nessun comando in volo

// gli ingressi che il c-chip legge (attivi come nel driver)
static uint8_t in0 = 0x00;               // gettoni: ATTIVI ALTI
static uint8_t in1 = 0xff;               // tasti:   ATTIVI BASSI

#define OPWOLF_REGION_JAPAN 1
#define OPWOLF_REGION_US    2
#define OPWOLF_REGION_WORLD 3

static void cc_updateDifficulty(int mode)
{
    const int d = cchip_ram[0x15] & 3;   // Dipswitch B
    if (mode == 0) {
        switch (d) {
        case 3: cchip_ram[0x2c]=0x31; cchip_ram[0x77]=0x05; cchip_ram[0x25]=0x0f; cchip_ram[0x26]=0x0b; break;
        case 0: cchip_ram[0x2c]=0x20; cchip_ram[0x77]=0x06; cchip_ram[0x25]=0x07; cchip_ram[0x26]=0x03; break;
        case 1: cchip_ram[0x2c]=0x31; cchip_ram[0x77]=0x05; cchip_ram[0x25]=0x0f; cchip_ram[0x26]=0x0b; break;
        case 2: cchip_ram[0x2c]=0x3c; cchip_ram[0x77]=0x04; cchip_ram[0x25]=0x13; cchip_ram[0x26]=0x0f; break;
        }
    } else {
        switch (d) {
        case 3: cchip_ram[0x2c]=0x46; cchip_ram[0x77]=0x05; cchip_ram[0x25]=0x11; cchip_ram[0x26]=0x0e; break;
        case 0: cchip_ram[0x2c]=0x30; cchip_ram[0x77]=0x06; cchip_ram[0x25]=0x0b; cchip_ram[0x26]=0x03; break;
        case 1: cchip_ram[0x2c]=0x3a; cchip_ram[0x77]=0x05; cchip_ram[0x25]=0x0f; cchip_ram[0x26]=0x09; break;
        case 2: cchip_ram[0x2c]=0x4c; cchip_ram[0x77]=0x04; cchip_ram[0x25]=0x19; cchip_ram[0x26]=0x11; break;
        }
    }
}

// Il comando 0xf5: riversa la tabella del livello in cchip_ram+0x200.
static void cc_timer_callback(void)
{
    if (cc_cmd == 0xf5) {
        const int level = cchip_ram[0x1b] % 10;
        const uint16_t *ld = level_data_lookup[level];

        memset(cchip_ram + 0x200, 0, 0x200);
        for (unsigned i = 0; (i < 0x200) && (ld[i] != 0xffff); i += 3) {
            cchip_ram[0x200 + i*2 + 0] = ld[i] >> 8;
            cchip_ram[0x200 + i*2 + 1] = ld[i] & 0xff;
            cchip_ram[0x200 + i*2 + 2] = ld[i+1] >> 8;
            cchip_ram[0x200 + i*2 + 3] = ld[i+1] & 0xff;
            cchip_ram[0x200 + i*2 + 4] = ld[i+2] >> 8;
            cchip_ram[0x200 + i*2 + 5] = ld[i+2] & 0xff;
        }

        cchip_ram[0x0]  = 0;
        cchip_ram[0x76] = 0; cchip_ram[0x75] = 0; cchip_ram[0x74] = 0;
        cchip_ram[0x72] = 0; cchip_ram[0x71] = 0;
        // ⚠️ 0x70 NON si azzera: quello lo fa il BOOTLEG per disabilitare i
        // mini-livelli. Il c-chip vero no, e il commento di MAME lo dice.
        cchip_ram[0x66] = 0; cchip_ram[0x2b] = 0;
        cchip_ram[0x30] = 0; cchip_ram[0x31] = 0; cchip_ram[0x32] = 0;
        cchip_ram[0x27] = 0;
        c588 = c589 = c58a = 0;
        trg1b = trg13b = trg2 = trg2b = trg2c = trg3b = 0;
        trg4 = trg5 = trg7 = trg8 = trg9 = 0;

        cchip_ram[0x1a] = 0;
        cchip_ram[0x7a] = 1;           // comando completato
    }
    cc_cmd = 0;
}

// Il 68000 scrive nella RAM del c-chip (0x0ff000-0x0ff7ff).
static void cc_data_w(uint32_t offset, uint8_t data)
{
    cchip_ram[(cc_bank * 0x400) + offset] = data;

    if (cc_bank != 0) return;

    if (offset == 0x14) {
        // ⭐ La tabella delle monete si LEGGE DALLA ROM del gioco, non si
        // indovina: e' `OPWOLF_READ_COINAGE_FROM_ROM 1` in MAME.
        uint32_t coin_table[2] = { 0, 0 };
        if (cc_region == OPWOLF_REGION_JAPAN || cc_region == OPWOLF_REGION_US) {
            coin_table[0] = 0x03ffce; coin_table[1] = 0x03ffce;
        } else {
            coin_table[0] = 0x03ffde; coin_table[1] = 0x03ffee;
        }
        const uint8_t coin_offset[2] = {
            (uint8_t)(12 - (4 * ((data & 0x30) >> 4))),
            (uint8_t)(12 - (4 * ((data & 0xc0) >> 6)))
        };
        for (int slot = 0; slot < 2; slot++) {
            if (!coin_table[slot]) continue;
            const uint32_t a = coin_table[slot] + coin_offset[slot];
            // word big-endian nella ROM, se ne prende il byte basso
            cc_coins_for_credit[slot] = prg[a + 1];
            cc_credits_for_coin[slot] = prg[a + 2 + 1];
        }
    }
    if (offset == 0x15) cc_updateDifficulty(0);
}

static uint8_t cc_data_r(uint32_t offset)
{
    return cchip_ram[(cc_bank * 0x400) + offset];
}

// Scritto una volta sola quando l'init del c-chip e' passato.
static void cc_status_w(void)
{
    cchip_ram[0x3d] = 1;
    cchip_ram[0x7a] = 1;
    cc_updateDifficulty(0);
}

// Il battito a 60 Hz: e' qui che sta tutta la logica di gioco del c-chip.
static void cc_tick(void)
{
    cchip_ram[0x4] = in0;
    cchip_ram[0x5] = in1;

    // --- gettoni ---
    if (cchip_ram[0x4] != cc_last_04) {
        int slot = -1;
        if (cchip_ram[0x4] & 1) slot = 0;
        if (cchip_ram[0x4] & 2) slot = 1;
        if (slot != -1) {
            cc_coins[slot]++;
            if (cc_coins[slot] >= cc_coins_for_credit[slot]) {
                cchip_ram[0x53] += cc_credits_for_coin[slot];
                cchip_ram[0x51] = 0x55;
                cchip_ram[0x52] = 0x55;
                cc_coins[slot] -= cc_coins_for_credit[slot];
            }
        }
        if (cchip_ram[0x53] > 9) cchip_ram[0x53] = 9;
    }
    cc_last_04 = cchip_ram[0x4];

    // --- tasto di servizio ---
    if (cchip_ram[0x5] != cc_last_05) {
        if ((cchip_ram[0x5] & 4) == 0) {
            cchip_ram[0x53]++;
            cchip_ram[0x51] = 0x55;
            cchip_ram[0x52] = 0x55;
        }
    }
    cc_last_05 = cchip_ram[0x5];

    // azzerate a ogni quadro durante attract e intro
    if (cchip_ram[0x34] < 2) {
        cc_updateDifficulty(0);
        cchip_ram[0x76] = 0; cchip_ram[0x75] = 0; cchip_ram[0x74] = 0;
        cchip_ram[0x72] = 0; cchip_ram[0x71] = 0; cchip_ram[0x70] = 0;
        cchip_ram[0x66] = 0; cchip_ram[0x2b] = 0;
        cchip_ram[0x30] = 0; cchip_ram[0x31] = 0; cchip_ram[0x32] = 0;
        cchip_ram[0x27] = 0;
        c588 = c589 = c58a = 0;
    }

    // --- fine livello: nessun nemico di nessun tipo rimasto ---
    if (cchip_ram[0x1c] == 0 && cchip_ram[0x1d] == 0 && cchip_ram[0x1e] == 0 &&
        cchip_ram[0x1f] == 0 && cchip_ram[0x20] == 0) {
        if (cchip_ram[0x1b] == 0x6) {
            if (cchip_ram[0x27] == 0x1) cchip_ram[0x32] = 1;
        } else if (cchip_ram[0x1b] == 0x2) {
            if (trg2 == 0 && cchip_ram[0x5f] == 0) { cchip_ram[0x5f] = 4; trg2 = 1; }
            if (trg2 && cchip_ram[0x5d] != 0) { cchip_ram[0x32] = 1; cchip_ram[0x5d] = 0; }
        } else if (cchip_ram[0x1b] == 0x4) {
            cchip_ram[0x32] = 1;
            if (trg4 == 0 && cchip_ram[0x5f] == 0) { cchip_ram[0x5f] = 10; trg4 = 1; }
        } else {
            cchip_ram[0x32] = 1;
        }
    }

    // --- tutti gli UOMINI eliminati: cambia la tabella dei nemici ---
    if (cchip_ram[0x1c] == 0 && cchip_ram[0x1d] == 0) {
        if (cchip_ram[0x1b] == 0x1 && trg1b == 0 && cchip_ram[0x5f] == 0) { cchip_ram[0x5f] = 7; trg1b = 1; }
        if (cchip_ram[0x1b] == 0x3 && trg3b == 0 && cchip_ram[0x5f] == 0) { cchip_ram[0x5f] = 8; trg3b = 1; }
        if (cchip_ram[0x1b] != 0x1 && cchip_ram[0x1b] != 0x3 && trg13b == 0 && cchip_ram[0x5f] == 0) {
            cchip_ram[0x5f] = 9; trg13b = 1;
        }
    }

    // --- livello 2: paracadutisti sotto i 45 uomini, poi sotto i 25 ---
    // ⚠️ E' giusto che 25 e 45 decimali siano scritti 0x25 e 0x45: il conteggio
    // e' in BCD. Lo dice il commento di MAME, e senza sembra un refuso.
    if (cchip_ram[0x1b] == 0x2) {
        const int numMen = (cchip_ram[0x1d] << 8) + cchip_ram[0x1c];
        if (numMen < 0x25 && trg2b == 1 && trg2c == 0 && cchip_ram[0x5f] == 0) { cchip_ram[0x5f] = 6; trg2c = 1; }
        if (numMen < 0x45 && trg2b == 0 && cchip_ram[0x5f] == 0)              { cchip_ram[0x5f] = 5; trg2b = 1; }
    }

    // --- livello 5: lo schermo scorre verso gli elicotteri ---
    if (cchip_ram[0x1b] == 0x5) {
        if (cchip_ram[0x1c] == 0 && cchip_ram[0x1d] == 0 && trg5 == 0) {
            cchip_ram[0x2f] = 1; trg5 = 1;
        }
    }

    // --- livello 6: elicottero finale ---
    if (cchip_ram[0x1b] == 0x6) {
        if (c58a == 0) {
            if ((cchip_ram[0x72] & 0x7f) >= 8 && cchip_ram[0x74] == 0 &&
                cchip_ram[0x1c] == 0 && cchip_ram[0x1d] == 0 && cchip_ram[0x1f] == 0) {
                cchip_ram[0x30] = 1; cchip_ram[0x74] = 1; c58a = 1;
            }
        }
        if (cchip_ram[0x1a] == 0x90) cchip_ram[0x74] = 0;
        if (c58a != 0) {
            if (c589 == 0 && cchip_ram[0x27] == 0 && cchip_ram[0x75] == 0 &&
                cchip_ram[0x1c] == 0 && cchip_ram[0x1d] == 0 &&
                cchip_ram[0x1e] == 0 && cchip_ram[0x1f] == 0) {
                cchip_ram[0x31] = 1; cchip_ram[0x75] = 1; c589 = 1;
            }
        }
        if (cchip_ram[0x2b] == 0x1) {
            cchip_ram[0x2b] = 0;
            if (cchip_ram[0x30] == 0x1) {
                if (cchip_ram[0x1a] != 0x90) cchip_ram[0x1a]--;
            }
            if (cchip_ram[0x72] == 0x9) {
                if (cchip_ram[0x76] != 0x4) cchip_ram[0x76] = 3;
            } else {
                // ⚠️ MAME: «questo timer viene dal bootleg, non sono sicuro al 100%»
                c588 |= 0x80;
                cchip_ram[0x72] = c588;
                c588++;
                cchip_ram[0x1a]--; cchip_ram[0x1a]--; cchip_ram[0x1a]--;
            }
        }
        if (cchip_ram[0x76] == 0) { cchip_ram[0x76] = 1; cc_updateDifficulty(1); }
    }

    // --- i tre livelli «Enemy has located you» ---
    if (cchip_ram[0x1b] == 0x7 && trg7 == 0 && cchip_ram[0x5f] == 0) { trg7 = 1; cchip_ram[0x5f] = 1; }
    if (cchip_ram[0x1b] == 0x8 && trg8 == 0 && cchip_ram[0x5f] == 0) { trg8 = 1; cchip_ram[0x5f] = 2; }
    if (cchip_ram[0x1b] == 0x9 && trg9 == 0 && cchip_ram[0x5f] == 0) { trg9 = 1; cchip_ram[0x5f] = 3; }

    if (cchip_ram[0xe] == 1) { cchip_ram[0xe] = 0xfd; cchip_ram[0x61] = 0x04; }

    // --- comando «carica i dati del livello» (0x7a passa da 1 a 0) ---
    if (cchip_ram[0x7a] == 0 && cc_last_7a != 0 && cc_cmd != 0xf5) {
        cc_cmd = 0xf5;
        cc_cmd_cycles = 80000;        // MAME: cycles_to_attotime(80000)
    }
    cc_last_7a = cchip_ram[0x7a];

    // contatore periodico: il 68000 aspetta questi due valori a 0xa
    if (cchip_ram[0x7f] == 0xa) { cchip_ram[0xfe] = 0xf7; cchip_ram[0xff] = 0x6e; }

    cchip_ram[0x64] = 0;
    cchip_ram[0x66] = 0;
}

static void cc_init(void)
{
    memset(cchip_ram, 0, CCHIP_SIZE);
    cc_bank = 0; cc_cmd = 0; cc_cmd_cycles = -1;
    cc_last_7a = 0; cc_last_04 = 0xfc; cc_last_05 = 0xff;
    c588 = c589 = c58a = 0;
    trg1b = trg2 = trg2b = trg2c = trg3b = trg13b = 0;
    trg4 = trg5 = trg7 = trg8 = trg9 = 0;
    cc_coins[0] = cc_coins[1] = 0;
    cc_coins_for_credit[0] = cc_credits_for_coin[0] = 1;
    cc_coins_for_credit[1] = cc_credits_for_coin[1] = 1;
    // ⭐ la regione la dice la ROM stessa (init_opwolf)
    cc_region = prg[0x03ffff];
}

// ============================================================ PC060HA (ciu)
// Il latch dei comandi fra 68000 e Z80: quattro byte per verso, la modalita' la
// sceglie una porta, e il Z80 riceve un **NMI** quando ci sono dati.
// ⛔⛔ `master_comm_w`/`master_comm_r` di MAME chiamano
// `machine().scheduler().synchronize()`, cioe' fanno avanzare il Z80 PRIMA di
// toccare il latch. E' la regola di [[feedback_chip_deve_avanzare_a_ogni_accesso]]:
// qui il Z80 gira su un ALTRO task, quindi il sincronismo lo danno le fette e i
// due contatori atomici — non si puo' fare di meglio senza fondere i due task.
#define SYT_PORT01_FULL        0x01
#define SYT_PORT23_FULL        0x02
#define SYT_PORT01_FULL_MASTER 0x04
#define SYT_PORT23_FULL_MASTER 0x08

static volatile uint8_t syt_slavedata[4]  = { 0, 0, 0, 0 };   // 68000 -> Z80
static volatile uint8_t syt_masterdata[4] = { 0, 0, 0, 0 };   // Z80 -> 68000
static volatile uint8_t syt_status = 0;
static volatile uint8_t syt_nmi_enabled = 0;
static volatile uint32_t syt_nmi_req = 0;     // il task audio lo consuma
static uint8_t syt_mainmode = 0, syt_submode = 0;

// ⭐ Strumenti di misura permanenti, letti dall'harness offline: quante volte il
// 68000 tocca il latch e quante il Z80 scrive al YM2151. Sono i due numeri che
// distinguono «i comandi non arrivano» da «arrivano e non producono suono»
// ([[feedback_verify_before_estimate]]). Costano due incrementi.
static uint32_t ow_cmd_n = 0, ow_ymw_n = 0;

static void syt_update_nmi(void)
{
    const bool pending = (syt_status & (SYT_PORT23_FULL | SYT_PORT01_FULL)) != 0;
    if (pending && syt_nmi_enabled) syt_nmi_req++;
}

// --- lato 68000 ---
static void syt_master_port_w(uint8_t data) { syt_mainmode = data & 0x0f; }

static void syt_master_comm_w(uint8_t data)
{
    ow_cmd_n++;
    data &= 0x0f;
    switch (syt_mainmode) {
    case 0x00: syt_slavedata[syt_mainmode++] = data; break;
    case 0x01: syt_slavedata[syt_mainmode++] = data;
               syt_status |= SYT_PORT01_FULL; syt_update_nmi(); break;
    case 0x02: syt_slavedata[syt_mainmode++] = data; break;
    case 0x03: syt_slavedata[syt_mainmode++] = data;
               syt_status |= SYT_PORT23_FULL; syt_update_nmi(); break;
    case 0x04: break;    // reset del Z80 sonoro: qui non serve
    default:   break;
    }
}

static uint8_t syt_master_comm_r(void)
{
    uint8_t res = 0;
    switch (syt_mainmode) {
    case 0x00: res = syt_masterdata[syt_mainmode++]; break;
    case 0x01: syt_status &= (uint8_t)~SYT_PORT01_FULL_MASTER;
               res = syt_masterdata[syt_mainmode++]; break;
    case 0x02: res = syt_masterdata[syt_mainmode++]; break;
    case 0x03: syt_status &= (uint8_t)~SYT_PORT23_FULL_MASTER;
               res = syt_masterdata[syt_mainmode++]; break;
    case 0x04: res = syt_status; break;
    default:   break;
    }
    return res;
}

// --- lato Z80 ---
static void syt_slave_port_w(uint8_t data) { syt_submode = data & 0x0f; }

static void syt_slave_comm_w(uint8_t data)
{
    data &= 0x0f;
    switch (syt_submode) {
    case 0x00: syt_masterdata[syt_submode++] = data; break;
    case 0x01: syt_masterdata[syt_submode++] = data;
               syt_status |= SYT_PORT01_FULL_MASTER; break;
    case 0x02: syt_masterdata[syt_submode++] = data; break;
    case 0x03: syt_masterdata[syt_submode++] = data;
               syt_status |= SYT_PORT23_FULL_MASTER; break;
    case 0x04: break;
    case 0x05: syt_nmi_enabled = 0; break;
    case 0x06: syt_nmi_enabled = 1; syt_update_nmi(); break;
    default:   break;
    }
}

static uint8_t syt_slave_comm_r(void)
{
    uint8_t res = 0;
    switch (syt_submode) {
    case 0x00: res = syt_slavedata[syt_submode++]; break;
    case 0x01: syt_status &= (uint8_t)~SYT_PORT01_FULL;
               res = syt_slavedata[syt_submode++]; syt_update_nmi(); break;
    case 0x02: res = syt_slavedata[syt_submode++]; break;
    case 0x03: syt_status &= (uint8_t)~SYT_PORT23_FULL;
               res = syt_slavedata[syt_submode++]; syt_update_nmi(); break;
    case 0x04: res = syt_status; break;
    default:   break;
    }
    return res;
}

// ============================================================ ingressi
// P1X/P1Y sono la posizione della PISTOLA, 8 bit, centro 0x80. Il gioco li
// rimappa cosi' (`opwolf_gun_x_r` / `opwolf_gun_y_r`):
//     gun_x = P1X * 320 / 256 + 0x15 + gun_xoffs
//     gun_y = P1Y - 0x24 + gun_yoffs
// ⭐ I due offset NON sono costanti scelte da noi: il driver li RICAVA dalla ROM
// (`init_opwolf`), perche' World e US hanno hardware di puntamento diverso.
// ⚠️ `gun_xoffs`/`gun_yoffs` e `p1x`/`p1y` sono dichiarati piu' SOPRA, insieme
// al mirino: e' il disegno ad averne bisogno per primo, e in C la dichiarazione
// deve precedere l'uso.

// ⭐⭐ MANOPOLA: quanto si sposta il mirino a ogni quadro con la leva tenuta.
// Con 3, attraversare tutto lo schermo (256 unita') prende ~85 quadri = 1,4 s.
// E' l'unico numero di questo porting scelto da noi e non dalla fonte: se il
// mirino risultasse lento o nervoso, si cambia QUI e in nessun altro posto.
#define OW_MIRA_PASSO 3

static void ow_read_inputs(void)
{
    const uint8_t b = bt_get_buttons();

    // il mirino si muove col joystick
    if (b & B_LEFT)  p1x -= OW_MIRA_PASSO;
    if (b & B_RIGHT) p1x += OW_MIRA_PASSO;
    if (b & B_UP)    p1y -= OW_MIRA_PASSO;
    if (b & B_DOWN)  p1y += OW_MIRA_PASSO;
    if (p1x < 0) p1x = 0; else if (p1x > 255) p1x = 255;
    if (p1y < 0) p1y = 0; else if (p1y > 255) p1y = 255;

    // IN1, ATTIVI BASSI: bit0 = colpo, bit1 = granata, bit2 = servizio,
    //                    bit3 = tilt, bit4 = START 1
    uint8_t v = 0xff;
    if (b & B_FIRE)  v &= (uint8_t)~0x01;
    if (b & B_EXTRA) v &= (uint8_t)~0x02;
    if (b & B_START) v &= (uint8_t)~0x10;
    in1 = v;

    // IN0, ATTIVI ALTI: bit0 = gettone 1. ⚠️ Il c-chip conta i FRONTI
    // (`if (cchip_ram[0x4] != cc_last_04)`), quindi basta seguire il tasto.
    in0 = (b & B_COIN) ? 0x01 : 0x00;
}

static inline uint16_t gun_x_r(void) { return (uint16_t)((p1x * 320) / 256 + 0x15 + gun_xoffs); }
static inline uint16_t gun_y_r(void) { return (uint16_t)(p1y - 0x24 + gun_yoffs); }

// DIP di fabbrica, dai valori di default di INPUT_PORTS_START(opwolf):
// tutte le voci al valore «normale», cioe' tutti i bit a 1 tranne quelli che il
// driver marca DEF_STR(Off)/normale. Il 68000 le copia nel c-chip a 0x14/0x15.
static uint16_t dswa = 0xff, dswb = 0xff;

// ============================================================ bus del 68000
static uint32_t ow_rd8(uint32_t a)
{
    a &= 0xFFFFFF;
    if (a < ROM_SIZE) return prg[a];

    // c-chip: 0x0f0000-0x0f0fff con mirror 0xf000 (cioe' anche 0x0ff000+)
    if ((a & 0xFF0000) == 0x0F0000) {
        const uint32_t o = a & 0x0FFF;
        if (o < 0x800) {
            // ⚠️ `umask16(0x00ff)` sul c-chip vero: risponde sui byte DISPARI.
            // La simulazione di MAME 0.200 mappa invece la word intera
            // (`opwolf_cchip_data_r` su 0x0f0000-0x0f07ff), e il 68000 legge a
            // BYTE: si restituisce il dato sul byte basso, 0 sull'alto.
            return (a & 1) ? cc_data_r(o >> 1) : 0x00;
        }
        if (o >= 0x802 && o <= 0x803) return (a & 1) ? 0x01 : 0x00;   // status: pronto
        return 0xFF;
    }

    if (a >= 0x100000 && a < 0x108000) return ram[a - 0x100000];
    if (a >= 0x200000 && a < 0x201000) return palram[a - 0x200000];
    if (a >= 0xC00000 && a < 0xC10000) return scrram[a - 0xC00000];
    if (a >= 0xD00000 && a < 0xD04000) return objram[a - 0xD00000];

    switch (a) {
    case 0x380000: return (uint8_t)(dswa);          // DSW A (byte basso della word)
    case 0x380001: return (uint8_t)(dswa);
    case 0x380002: return (uint8_t)(dswb);
    case 0x380003: return (uint8_t)(dswb);
    case 0x3A0000: return (uint8_t)(gun_x_r() >> 8);
    case 0x3A0001: return (uint8_t)(gun_x_r());
    case 0x3A0002: return (uint8_t)(gun_y_r() >> 8);
    case 0x3A0003: return (uint8_t)(gun_y_r());
    // ⛔⛔ SOLO il byte PARI. La mappa e' `map(0x3e0002, 0x3e0002)`, cioe' UN
    // byte all'indirizzo pari = il byte ALTO della word su un 68000. E' la
    // stessa trappola gia' pagata su CABAL col modulo Seibu, vista dall'altro
    // lato (li' rispondeva ai soli byte DISPARI).
    case 0x3E0002: return syt_master_comm_r();
    }
    return 0xFF;
}

static void ow_wr8(uint32_t a, uint8_t v)
{
    a &= 0xFFFFFF;

    if ((a & 0xFF0000) == 0x0F0000) {
        const uint32_t o = a & 0x0FFF;
        if (o < 0x800)               { if (a & 1) cc_data_w(o >> 1, v); return; }
        if (o >= 0x802 && o <= 0x803){ if (a & 1) cc_status_w();       return; }
        if (o >= 0xC00 && o <= 0xC01){ if (a & 1) cc_bank = v & 7;     return; }
        return;
    }

    if (a >= 0x100000 && a < 0x108000) { ram[a - 0x100000] = v; return; }
    if (a >= 0x200000 && a < 0x201000) {
        palram[a - 0x200000] = v; pal_touch((a - 0x200000) >> 1); return;
    }
    if (a >= 0xC00000 && a < 0xC10000) {
        // ⭐ CONTATORE DIAGNOSTICO: il gioco scrive MAI nella meta' bassa della
        // tilemap del primo piano (0xA000-0xBFFF)? Se no, quella zona non e'
        // tilemap usata, e mostrarla e' un errore NOSTRO.
        const uint32_t o = a - 0xC00000;
        if (o >= 0xA000 && o < 0xC000) ow_fg_basso_w++;
        if (o >= 0x8000 && o < 0xA000) ow_fg_alto_w++;
        scrram[o] = v; return;
    }
    if (a >= 0xC10000 && a < 0xC20000) { return; }   // «error in init code (?)»
    if (a >= 0xD00000 && a < 0xD04000) {
        objram[a - 0xD00000] = v;
        // offset word 0xdff = il registro di controllo del PC090OJ, bit 0 = flip
        // word 0xdff del PC090OJ = il suo registro di controllo, bit 0 = flip
        if ((a - 0xD00000) == 0x1bff) {
            if (((v & 1) != 0) != oj_flip) ow_ojflip_n++;
            oj_flip = (v & 1) != 0;
        }
        return;
    }

    // scroll del PC080SN
    if (a >= 0xC20000 && a <= 0xC20003) {            // yscroll
        const int i = (a - 0xC20000) >> 1;
        if (a & 1) sn_ctrl[2 + i] = (uint16_t)((sn_ctrl[2 + i] & 0xFF00) | v);
        else       sn_ctrl[2 + i] = (uint16_t)((sn_ctrl[2 + i] & 0x00FF) | (v << 8));
        bgscrolly[i] = (int16_t)(-(int16_t)sn_ctrl[2 + i]);
        return;
    }
    if (a >= 0xC40000 && a <= 0xC40003) {            // xscroll
        const int i = (a - 0xC40000) >> 1;
        if (a & 1) sn_ctrl[i] = (uint16_t)((sn_ctrl[i] & 0xFF00) | v);
        else       sn_ctrl[i] = (uint16_t)((sn_ctrl[i] & 0x00FF) | (v << 8));
        bgscrollx[i] = (int16_t)(-(int16_t)sn_ctrl[i]);
        return;
    }
    if (a >= 0xC50000 && a <= 0xC50003) {            // ctrl: bit0 = flip schermo
        // ⛔ Questo e' il registro del PC080SN: tocca SOLO le tilemap, e non
        // deve nemmeno sfiorare gli sprite.
        if ((a & 3) == 1) {
            if (((v & 1) != 0) != sn_flip) ow_snflip_n++;   // quante volte CAMBIA
            sn_flip = (v & 1) != 0;
        }
        return;
    }

    // 0x380000: spritectrl. `set_sprite_ctrl((data & 0xe0) >> 5)`
    if (a >= 0x380000 && a <= 0x380003) {
        if (a == 0x380001) sprite_ctrl = (uint16_t)((v & 0xe0) >> 5);
        return;
    }
    // ⛔⛔ SOLO i byte PARI, vedi la nota in ow_rd8: accettare anche i dispari
    // fa eseguire DUE volte l'accesso a ogni `move.w`, e la seconda col byte
    // sbagliato — il Z80 resta ad aspettare comandi che non arrivano.
    if (a == 0x3E0000) { syt_master_port_w(v); return; }
    if (a == 0x3E0002) { syt_master_comm_w(v); return; }
    if (a == 0x3E0001 || a == 0x3E0003) return;
    // 0x3c0000 = watchdog, `nopw()` nel driver.
}

static unsigned int ow_r8 (unsigned int a) { return ow_rd8(a); }
static unsigned int ow_r16(unsigned int a)
{
    const uint32_t m = a & 0xFFFFFF;
    if (m + 1 < ROM_SIZE)                    return (prg[m] << 8) | prg[m + 1];
    if (m >= 0x100000 && m + 1 < 0x108000)   { const uint32_t o = m - 0x100000; return (ram[o] << 8) | ram[o + 1]; }
    if (m >= 0xC00000 && m + 1 < 0xC10000)   { const uint32_t o = m - 0xC00000; return (scrram[o] << 8) | scrram[o + 1]; }
    return (ow_rd8(a) << 8) | ow_rd8(a + 1);
}
static unsigned int ow_r32(unsigned int a) { return (ow_r16(a) << 16) | ow_r16(a + 2); }
static void ow_w8 (unsigned int a, unsigned int v) { ow_wr8(a, (uint8_t)v); }
static void ow_w16(unsigned int a, unsigned int v) { ow_wr8(a, (uint8_t)(v >> 8)); ow_wr8(a + 1, (uint8_t)v); }
static void ow_w32(unsigned int a, unsigned int v) { ow_w16(a, v >> 16); ow_w16(a + 2, v); }

// ⛔⛔ L'ACK DEVE ABBASSARE LA LINEA: MAME dichiara `irq5_line_hold`, cioe'
// linea TENUTA alta finche' non e' servita, e poi cancellata. Senza, il 68000
// rientra nel gestore all'infinito ([[feedback_irq_di_livello_non_si_scarta]]).
static int ow_int_ack(int level)
{
    (void)level;
    m68k_set_irq(0);
    return M68K_INT_ACK_AUTOVECTOR;
}

static const M68kBus OW_BUS = { ow_r8, ow_r16, ow_r32, ow_w8, ow_w16, ow_w32,
                                ow_int_ack, nullptr, nullptr, nullptr };

// ============================================================ MSM5205 x2
// Trascritto da cabal.cpp: **stessa tavola, stesso decoder**. L'unica costante
// diversa e' il clock (384 kHz contro 375), e il prescaler e' lo stesso.
#define AUD_RATE      PCE_SAMPLERATE   // 32000, clock dell'I2S/ES8311
#define MSM_CLOCK     384000
#define MSM_PRESCALER 48               // S48_4B -> 384000/48 = 8000 Hz
// ⭐ Il passo 16.16 viene esatto: 8000/32000*65536 = 16384 tondi.
#define MSM_STEP_FP   ((uint32_t)(((uint64_t)MSM_CLOCK << 16) / (MSM_PRESCALER * (uint64_t)AUD_RATE)))

static const int16_t MSM_STEPVAL[49] = {
      16,   17,   19,   21,   23,   25,   28,   31,   34,   37,   41,   45,
      50,   55,   60,   66,   73,   80,   88,   97,  107,  118,  130,  143,
     157,  173,  190,  209,  230,  253,  279,  307,  337,  371,  408,  449,
     494,  544,  598,  658,  724,  796,  876,  963, 1060, 1166, 1282, 1411,
    1552
};
static const int8_t MSM_INDEX_SHIFT[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };

// ⛔ Qui il «Seibu ADPCM» non c'e': l'alimentazione e' quella di Taito, cioe'
// `opwolf_msm5205_vck`. La macchina a stati e' DIVERSA e va trascritta com'e':
// a ogni VCK si suona un mezzo-byte, ALTO per primo; il byte si legge quando si
// suona l'alto, e il controllo di FINE si fa DOPO aver suonato il basso.
struct MsmCh {
    uint32_t pos, end;
    int      data;        // -1 = il prossimo VCK legge un byte nuovo
    bool     playing;
    int      signalv;     // 12 bit interni, -2048..2047
    int      step;
};
static MsmCh msm[2];
static uint32_t msm_acc = 0;
static uint8_t  adpcm_b[8] = { 0 }, adpcm_c[8] = { 0 };

static void msm_reset(void)
{
    memset(msm, 0, sizeof(msm));
    msm[0].data = msm[1].data = -1;
    msm_acc = 0;
    memset(adpcm_b, 0, sizeof(adpcm_b));
    memset(adpcm_c, 0, sizeof(adpcm_c));
}

static inline void msm_feed(MsmCh &a, int nib)
{
    const int sv = MSM_STEPVAL[a.step];
    int delta = sv / 8;
    if (nib & 4) delta += sv;
    if (nib & 2) delta += sv / 2;
    if (nib & 1) delta += sv / 4;
    a.signalv += (nib & 8) ? -delta : delta;
    if (a.signalv >  2047) a.signalv =  2047;
    if (a.signalv < -2048) a.signalv = -2048;
    a.step += MSM_INDEX_SHIFT[nib & 7];
    if (a.step > 48) a.step = 48;
    if (a.step < 0)  a.step = 0;
}

static inline void msm_tick(void)
{
    for (int c = 0; c < 2; c++) {
        MsmCh &a = msm[c];
        if (!a.playing || !adpcm_rom) { a.signalv = 0; a.step = 0; continue; }

        if (a.data != -1) {
            msm_feed(a, a.data & 0x0f);          // mezzo-byte BASSO
            a.data = -1;
            if (a.pos == a.end) a.playing = false;
        } else {
            a.data = adpcm_rom[a.pos & (ADPCM_SIZE - 1)];
            a.pos  = (a.pos + 1) & (ADPCM_SIZE - 1);
            msm_feed(a, a.data >> 4);            // mezzo-byte ALTO
        }
    }
}

// `opwolf_adpcm_b_w` / `opwolf_adpcm_c_w`: i registri 0..3 sono inizio e fine in
// unita' da **16 byte**, e il registro 4 fa scattare la riproduzione.
static void msm_regs_w(int ch, uint32_t offset, uint8_t data)
{
    uint8_t *r = (ch == 0) ? adpcm_b : adpcm_c;
    if (offset > 6) return;
    r[offset] = data;
    if (offset == 0x04) {
        msm[ch].pos     = (uint32_t)(r[0] + r[1] * 256) * 16;
        msm[ch].end     = (uint32_t)(r[2] + r[3] * 256) * 16;
        msm[ch].data    = -1;
        msm[ch].playing = true;
    }
}

// ============================================================ YM2151 + Z80
#define YM_CLOCK   4000000            // 8 MHz / 2
#define SND_CPU_HZ 4000000
#define AUD_CHUNK  32

// ⭐ I livelli sono quelli del driver — YM2151 a **0.75** per canale, ciascun
// MSM5205 a **0.60** — moltiplicati per il 3/4 con cui ghouls.cpp ha tarato
// questo altoparlante. Il MSM5205 e' a 12 bit e in MAME esce diviso 4096, cioe'
// vale 8 volte tanto in unita' da 16 bit: 8 * 0.60 * 0.75 = 3,6 = 18/5.
// Il YM2151: 0.75 * 0.75 = 0,5625 = 9/16.
// ⚠️ Peggior caso sommato: 16852*9/16 + 2*2048*18/5 = 9479 + 14745 = 24224,
// cioe' -2,6 dBFS: non clippa (16852 e' il picco del YM2151 misurato su ghouls).
#define OW_YM_NUM   9
#define OW_YM_DEN  16
#define OW_AD_NUM  18
#define OW_AD_DEN   5

static Z80      sndcpu;
static uint8_t *sndram = nullptr;
static void    *ym = nullptr;
static uint8_t  ym_addr = 0;
static uint8_t  snd_bank = 0;
static bool     audio_ok = false;
static int32_t *ym_l = nullptr, *ym_r = nullptr;
static int16_t *aud_out = nullptr;
static uint32_t aud_acc = 0, aud_respiro = 0;
static uint32_t aud_nmi_done = 0;
static volatile uint32_t snd_reset_req = 0;
static uint32_t aud_reset_done = 0;

// strumenti di misura permanenti (contatori, letti dall'harness offline)
static uint32_t ow_nmi_n = 0, ow_irq_n = 0, ow_ad_n = 0;

static uint8_t ow_z80_rd(uint16_t a)
{
    if (a < 0x4000)  return snd_rom ? snd_rom[a] : 0xFF;
    if (a < 0x8000)  return snd_rom ? snd_rom[(snd_bank * 0x4000) + (a - 0x4000)] : 0xFF;
    if (a < 0x9000)  return sndram[a - 0x8000];
    if (a < 0x9002)  return ym ? (uint8_t)ym2151_read_status(ym) : 0;
    if (a >= 0xa000 && a <= 0xa001) {
        return (a == 0xa001) ? syt_slave_comm_r() : 0xFF;
    }
    return 0xFF;
}

static void ow_z80_wr(uint16_t a, uint8_t v)
{
    if (a >= 0x8000 && a < 0x9000) { sndram[a - 0x8000] = v; return; }
    if (a == 0x9000) { ym_addr = v; return; }
    if (a == 0x9001) {
        if (ym) ym2151_write_reg(ym, ym_addr, v);
        ow_ymw_n++;
        // ⛔⛔⛔ IL BANCO DEL Z80 ESCE DAL CHIP SONORO, non da una porta di I/O.
        // Il driver dichiara `YM2151_PORT_WRITE_HANDLER(sound_bankswitch_w)`, e
        // il "port" del YM2151 sono **CT1/CT2, cioe' i bit 6-7 del registro
        // 0x1B**: MAME chiama quel gestore con `data >> 6`, e il gestore fa
        // `set_entry(data & 3)`.
        // Senza questa riga il banco resta 0 per sempre, il driver riscrive
        // 0x1B all'infinito aspettando di vedere il codice nuovo, **non arriva
        // mai a un KEY-ON e il gioco resta MUTO**.
        // ⭐ Misurato, non dedotto: 58.642 scritture su 58.683 erano tutte al
        // registro 0x1B, e i KEY-ON (registro 0x08) erano ZERO. La firma da
        // riconoscere e' quella: **un registro solo che vale il 99,9% delle
        // scritture non e' musica, e' un ciclo di ATTESA**
        // ([[feedback_ottimizzare_contando_accessi]] caso 7,
        //  [[feedback_chip_finto_risponde_bugia]]: si conta per REGISTRO).
        if (ym_addr == 0x1b) snd_bank = (uint8_t)((v >> 6) & 0x03);
        return;
    }
    if (a == 0xa000) { syt_slave_port_w(v); return; }
    if (a == 0xa001) { syt_slave_comm_w(v); return; }
    if (a >= 0xb000 && a <= 0xb006) { msm_regs_w(0, a - 0xb000, v); if (a == 0xb004) ow_ad_n++; return; }
    if (a >= 0xc000 && a <= 0xc006) { msm_regs_w(1, a - 0xc000, v); if (a == 0xc004) ow_ad_n++; return; }
    // 0xd000 e 0xe000: gestori vuoti anche in MAME.
}

static uint8_t ow_z80_in(uint16_t p) { (void)p; return 0xFF; }
static void    ow_z80_out(uint16_t p, uint8_t v) { (void)p; (void)v; }

static const Z80Bus ow_snd_bus = { ow_z80_rd, ow_z80_wr, ow_z80_in, ow_z80_out, ow_z80_rd };

static void ow_audio_init(void)
{
    // ⚠️ i buffer del YM2151 sono a 32 BIT (`SAMP` = int32): a 16 bit
    // `ym2151_update_one` scrive il doppio dei byte e sfonda l'heap.
    ym_l    = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_INTERNAL);
    ym_r    = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_INTERNAL);
    aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!ym_l || !ym_r || !aud_out) return;

    if (!ym) ym = ym2151_init(YM_CLOCK, AUD_RATE);
    if (!ym) return;
    ym2151_reset_chip(ym);
    msm_reset();

    z80_bus_set(&ow_snd_bus);
    ResetZ80(&sndcpu);
    sndcpu.IRequest = INT_NONE;
    sndcpu.IAutoReset = 1;
    sndcpu.TrapBadOps = 0;
    snd_bank = 0;

    // ⛔⛔ Senza questa riga non si sente niente E la write non blocca piu',
    // quindi il Z80 correrebbe a velocita' illimitata (lezione di Raiden).
    audio_pce_begin();
    audio_ok = true;
}

static void ow_audio_chunk(void)
{
    if (snd_reset_req != aud_reset_done) {
        aud_reset_done = snd_reset_req;
        ResetZ80(&sndcpu);
        sndcpu.IRequest = INT_NONE; sndcpu.IAutoReset = 1; sndcpu.TrapBadOps = 0;
        if (ym) ym2151_reset_chip(ym);
        msm_reset();
        snd_bank = 0;
        aud_acc = 0;
    }

    for (int s = 0; s < AUD_CHUNK; s += 8) {
        // ⭐ L'IRQ del YM2151 e' MASCHERABILE (`YM2151_IRQ_HANDLER(INPUTLINE(
        // "audiocpu", 0))`). In questo core la callback e' commentata via, come
        // su cabal/ghouls, quindi si legge il REGISTRO DI STATO: bit 0 = Timer
        // A, bit 1 = Timer B. E' un livello: il gestore lo abbassa scrivendo il
        // registro 0x14 ([[feedback_irq_di_livello_non_si_scarta]]).
        // ⛔⛔⛔ UN IRQ DI LIVELLO NON SI SCARTA: SI TIENE ALZATO.
        // Il flag del timer resta alto finche' il gestore non lo azzera, quindi
        // e' una LINEA, non un evento. Consegnarlo solo «se in questo istante
        // IFF1 e' alto» vuol dire buttarlo via quasi sempre, perche' il ciclo
        // principale di questo driver riabilita gli interrupt per **UNA SOLA
        // ISTRUZIONE** per giro (`EI` / `JP` / `DI` a $0289-$0219) e qui si
        // guarda una volta ogni ~1000 cicli.
        // ⭐ Misurato: lo stato del chip aveva i bit dei timer alti nel **99,5%**
        // delle letture (107.193 su 107.727) e gli IRQ consegnati erano **0-1
        // al secondo**. Il sequencer non avanzava di un passo: nessun KEY-ON,
        // gioco MUTO ([[feedback_irq_di_livello_non_si_scarta]]).
        // ✅ Cura: si alza `IRequest` e la si TIENE; il core di Marat serve da
        // solo la richiesta pendente subito dopo la prima `EI`, e `IAutoReset`
        // la azzera. E' la stessa forma gia' in cabal.cpp e ghouls.cpp.
        // ⚠️ Il controllo di IFF_1 va fatto FUORI da IntZ80, che pure lo
        // farebbe: quella funzione toglie comunque la CPU dallo stato HALT
        // PRIMA di guardare IFF1, e l'hardware la lascerebbe ferma.
        sndcpu.IRequest = (ym && (ym2151_read_status(ym) & 0x03))
                          ? INT_RST38 : INT_NONE;   // il driver Taito e' in IM 1

        // ⭐ L'NMI del PC060HA ha la precedenza e NON e' mascherabile.
        const uint32_t nq = syt_nmi_req;
        if (nq != aud_nmi_done) {
            aud_nmi_done = nq;
            IntZ80(&sndcpu, INT_NMI);
            ow_nmi_n++;
        } else if (sndcpu.IRequest != INT_NONE && (sndcpu.IFF & IFF_1)) {
            IntZ80(&sndcpu, sndcpu.IRequest);
            ow_irq_n++;
        }

        aud_acc += (uint32_t)(((uint64_t)SND_CPU_HZ << 16) / AUD_RATE) * 8;
        const int cyc = (int)(aud_acc >> 16);
        aud_acc &= 0xFFFF;
        ExecZ80(&sndcpu, cyc);
    }

    // ⚠️ DUE buffer distinti: il YM2151 e' STEREO.
    SAMP *bufs[2] = { (SAMP *)ym_l, (SAMP *)ym_r };
    ym2151_update_one(ym, bufs, AUD_CHUNK);

    for (int i = 0; i < AUD_CHUNK; i++) {
        msm_acc += MSM_STEP_FP;
        while (msm_acc >= 0x10000) { msm_acc -= 0x10000; msm_tick(); }
        const int32_t ad = (int32_t)(msm[0].signalv + msm[1].signalv)
                           * OW_AD_NUM / OW_AD_DEN;

        int32_t l = ym_l[i] * OW_YM_NUM / OW_YM_DEN + ad;
        int32_t r = ym_r[i] * OW_YM_NUM / OW_YM_DEN + ad;
        if (l >  32767) l =  32767; else if (l < -32768) l = -32768;
        if (r >  32767) r =  32767; else if (r < -32768) r = -32768;
        aud_out[i * 2]     = (int16_t)l;
        aud_out[i * 2 + 1] = (int16_t)r;
    }
    audio_pce_write(aud_out, AUD_CHUNK);
#if OW_PROF
    ow_aud_blocchi++;
#endif

    // rete di sicurezza: se il task audio va in ritardo la write smette di
    // bloccare e questo ciclo affamerebbe l'IDLE -> watchdog -> riavvio
    // ([[feedback_task_audio_indietro_watchdog]]).
    if ((++aud_respiro & 31) == 0) vTaskDelay(1);
}

static void ow_audio_task(void *arg)
{
    (void)arg;
    for (;;) {
        if (!audio_ok) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }
        ow_audio_chunk();
    }
}

// ============================================================ scala + blit
static void ow_scale(void)
{
#if OW_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};      // ⚠️ SEMPRE azzerata
        op.in.buffer          = fb;
        op.in.pic_w           = OW_W; op.in.pic_h   = OW_H;
        op.in.block_w         = OW_W; op.in.block_h = OW_H;
        op.in.block_offset_x  = 0;    op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? OW_OX : 0;
        op.out.block_offset_y = direct ? OW_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = OW_ROT_PPA;                 // nessuna rotazione
        op.scale_x            = (float)GW / (float)OW_W;    // 2,5 = 40/16
        op.scale_y            = (float)GH / (float)OW_H;    // 2,5 = 40/16
        op.mode               = ppa_async ? PPA_TRANS_MODE_NON_BLOCKING
                                          : PPA_TRANS_MODE_BLOCKING;
        op.user_data          = ppa_fatto;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) {
            ppa_direct   = direct;
            ppa_in_corso = ppa_async;
            return;
        }
        ppa_ok = false;
    }
#endif
    // ripiego software: solo scala, nessuna rotazione
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)OW_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)OW_H << 16) / GH;
    for (int dy = 0; dy < GH; dy++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)dy * ystep) >> 16) * OW_W;
        uint16_t *dst = gamebuf + (size_t)dy * GW;
        uint32_t ux = 0;
        for (int dx = 0; dx < GW; dx++) { dst[dx] = src[ux >> 16]; ux += xstep; }
    }
}

static void ow_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(OW_OX, OW_OY, OW_OX + GW, OW_OY + GH, gamebuf);
}

// ============================================================ testo di servizio
static void ow_text_direct(int x, int y, const char *s, uint16_t fg, int SC)
{
    if (SC < 1) SC = 1;
    int n = (int)strlen(s);
    if (n > 40) n = 40;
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

// ============================================================ caricamento
static bool ow_load(char *err, size_t errlen)
{
    struct { const char *path; uint8_t **buf; size_t len; } F[] = {
        { "/sdcard/opwolf/code.bin",  &prg,       ROM_SIZE    },
        { "/sdcard/opwolf/snd.bin",   &snd_rom,   SNDROM_SIZE },
        { "/sdcard/opwolf/scr.bin",   &gfx_scr,   SCRGFX_SIZE },
        { "/sdcard/opwolf/spr.bin",   &gfx_spr,   SPRGFX_SIZE },
        { "/sdcard/opwolf/adpcm.bin", &adpcm_rom, ADPCM_SIZE  },
    };
    for (auto &f : F) {
        *f.buf = (uint8_t *)heap_caps_malloc(f.len, MALLOC_CAP_SPIRAM);
        if (!*f.buf) { snprintf(err, errlen, TR("PSRAM ESAURITA", "PSRAM FULL")); return false; }
        memset(*f.buf, 0, f.len);
        if (sd_read_exact(f.path, *f.buf, f.len) != f.len) {
            snprintf(err, errlen, TR("MANCA/ERRATO %s", "MISSING/BAD %s"), f.path);
            return false;
        }
        vTaskDelay(1);          // respiro fra un file e l'altro (sono 2,8 MB)
    }
    return true;
}

static bool ow_alloc(char *err, size_t errlen)
{
    // ⭐⭐⭐ CHI STA IN RAM INTERNA SI DECIDE CONTANDO GLI ACCESSI PER QUADRO,
    // non i byte ([[feedback_ottimizzare_contando_accessi]] · [[feedback_stack_task_prenotato_per_primo]]).
    // La classifica, misurata su questo gioco:
    //   fb        150 KB  **153.600 scritture** + la rilettura del PPA
    //   pal565      4 KB  **307.200 letture**  (una per pixel disegnato)
    //   sndram      4 KB   lo martella il Z80 sonoro, 4 MHz
    //   scrram     64 KB    38.400 letture  (2 word per TILE, non per pixel)
    //   objram     16 KB     1.024 letture
    //   ram 68000  32 KB   poche migliaia, sparse
    // ⛔ La prima stesura teneva in interna scrram e objram (80 KB) e lasciava
    // il **framebuffer in PSRAM**: l'overlay sul cabinato ha detto `MEM E` con
    // 49 KB liberi. Cioe' 80 KB caldi il giusto occupavano il posto dei 150 KB
    // piu' caldi di tutti. Qui si serve prima chi ha piu' accessi, e le due
    // grandi e FREDDE vanno in PSRAM di proposito — non come ripiego.
    struct { uint8_t **p; size_t n; } I[] = {
        { &palram, PALRAM_SIZE }, { &cchip_ram, CCHIP_SIZE },
        { &sndram, SNDRAM_SIZE },
    };
    for (auto &e : I) {
        if (!*e.p) *e.p = (uint8_t *)heap_caps_calloc(1, e.n, MALLOC_CAP_INTERNAL);
        if (!*e.p) *e.p = (uint8_t *)heap_caps_calloc(1, e.n, MALLOC_CAP_SPIRAM);
        if (!*e.p) { snprintf(err, errlen, TR("MEMORIA ESAURITA (RAM)", "OUT OF MEMORY (RAM)")); return false; }
    }
    // Le due grandi e fredde: PSRAM, per lasciare l'interna al framebuffer.
    struct { uint8_t **p; size_t n; } E[] = {
        { &scrram, SCRRAM_SIZE }, { &objram, OBJRAM_SIZE },
    };
    for (auto &e : E) {
        if (!*e.p) *e.p = (uint8_t *)heap_caps_calloc(1, e.n, MALLOC_CAP_SPIRAM);
        if (!*e.p) *e.p = (uint8_t *)heap_caps_calloc(1, e.n, MALLOC_CAP_INTERNAL);
        if (!*e.p) { snprintf(err, errlen, TR("MEMORIA ESAURITA (VRAM)", "OUT OF MEMORY (VRAM)")); return false; }
    }
    if (!pal565)    pal565    = (uint16_t *)heap_caps_calloc(PAL_N, 2, MALLOC_CAP_INTERNAL);
    if (!m68k_jump) m68k_jump = heap_caps_calloc(1, M68K_JUMP_SIZE, MALLOC_CAP_SPIRAM);
    if (!m68k_cyc)  m68k_cyc  = heap_caps_calloc(1, M68K_CYC_SIZE,  MALLOC_CAP_SPIRAM);
    if (!pal565 || !m68k_jump || !m68k_cyc) {
        snprintf(err, errlen, TR("MEMORIA ESAURITA (tabelle)", "OUT OF MEMORY (tabelle)")); return false;
    }
    return true;
}

// ============================================================ esecuzione
// Il 68000 gira a fette; l'IRQ 5 di vblank si alza all'ultima.
// ⭐ Qui NON si disegna: niente effetti raster, il quadro si compone tutto
// insieme in ow_render().
// ⛔⛔⛔ IL QUADRO SI SPEZZA AL VBLANK, NON ALLA FINE.
// MAME disegna a **inizio vblank**, cioe' dopo le 240 righe visibili di 262
// (`set_size(40*8, 32*8)` + `set_visarea(..., 1*8, 31*8-1)`), e nello stesso
// istante consegna l'IRQ 5. I cicli che restano fino a fine quadro il 68000 li
// esegue **DOPO** che MAME ha gia' disegnato.
// Eseguendo il 100% dei cicli e disegnando dopo, si fotografa uno stato che
// MAME non mostra mai: qui il gestore di vblank sposta lo scroll Y del piano
// davanti di **256** (da -8 a -264) per preparare il quadro successivo, e
// quella meta' della tilemap e' piena di tile CIANO OPACHI -> **schermo tutto
// ciano a quadri alterni**, che e' il «si sovrappone» del referto.
// ⭐ Il numero che l'ha trovato: nei quadri buoni `fg(-16,-8)`, in quelli ciano
// `fg(-16,-264)`. Una differenza di 256 tonda non e' una taratura: e' meta'
// tilemap ([[feedback_separare_i_piani_prima_di_spostare]] — il piano colpevole
// si e' visto rendendo i tre piani SEPARATI, non ragionandoci).
#define CYC_VBL   ((int)((int64_t)CYC_FRAME * 240 / 262))   // 122.137

static void ow_cchip_cicli(int n)
{
    if (cc_cmd_cycles < 0) return;
    cc_cmd_cycles -= n;
    if (cc_cmd_cycles <= 0) { cc_cmd_cycles = -1; cc_timer_callback(); }
}

// Prima meta': dall'inizio del quadro fino al vblank. In fondo alza l'IRQ 5,
// esattamente come `set_vblank_int`. Dopo questa si DISEGNA.
static void ow_run_fino_al_vblank(void)
{
    const int fette = INTERLEAVE * 240 / 262;          // 14 su 16
    const int per_slice = CYC_VBL / fette;
    for (int i = 0; i < fette; i++) {
        m68k_execute(per_slice);
        ow_cchip_cicli(per_slice);
    }
    m68k_set_irq(5);
}

// Seconda meta': i cicli del vblank vero e proprio, che girano DOPO il disegno.
static void ow_run_vblank(void)
{
    const int fette = INTERLEAVE - (INTERLEAVE * 240 / 262);   // 2
    const int per_slice = (CYC_FRAME - CYC_VBL) / fette;
    for (int i = 0; i < fette; i++) {
        m68k_execute(per_slice);
        ow_cchip_cicli(per_slice);
    }
}

// ============================================================ task
static void ow_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };

    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)OW_W * OW_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();
    ow_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                   TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    if (!ow_alloc(err, sizeof(err))) ow_fatal(err);
    if (!ow_load(err, sizeof(err)))  ow_fatal(err);
    ow_audio_init();

    // ⭐⭐ lo stack del task audio si PRENOTA prima del framebuffer: e' l'unica
    // cosa senza ripiego in PSRAM ([[feedback_stack_task_prenotato_per_primo]]).
    if (audio_ok) {
        bool creato = false;
#if configSUPPORT_STATIC_ALLOCATION
        ow_aud_stack = (StackType_t *)heap_caps_malloc(OW_AUD_STACK, MALLOC_CAP_INTERNAL);
        if (ow_aud_stack)
            creato = (xTaskCreateStaticPinnedToCore(ow_audio_task, "ow_audio", OW_AUD_STACK,
                                                    nullptr, 5, ow_aud_stack, &ow_aud_tcb, 0) != nullptr);
#endif
        if (!creato)
            creato = (xTaskCreatePinnedToCore(ow_audio_task, "ow_audio", OW_AUD_STACK,
                                              nullptr, 5, nullptr, 0) == pdPASS);
        if (!creato) audio_ok = false;
    }

    // ⚠️ IL FRAMEBUFFER E' 150 KB, cioe' OLTRE il confine dei ~120 KB sopra il
    // quale su questa scheda ogni quadro si paga due volte
    // ([[feedback_ottimizzare_contando_accessi]] caso 6, POPEYE). Si tenta
    // comunque la RAM interna, ma qui il ripiego in PSRAM e' lo scenario
    // PROBABILE, non quello raro: se il gioco risultera' lento, la cura gia'
    // misurata su Popeye e' rendere a BANDE che ci stiano in interna — e qui
    // costa poco, perche' la scala e' 2,5 esatta (una banda da 120 righe fa
    // 300 righe d'uscita tonde). ⛔ Non si fa PRIMA di avere il numero: l'unico
    // modo di saperlo e' l'overlay OW_PROF, non un'ipotesi.
    const size_t free_int_kb = heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024;
    if (free_int_kb > fb_sz / 1024 + 40)
        fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    fb_interno = (fb != nullptr);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    if (!fb || !gamebuf) ow_fatal(TR("MEMORIA ESAURITA (video)", "OUT OF MEMORY (video)"));
    memset(fb, 0, fb_sz); memset(gamebuf, 0, gb_sz);
    (void)fb_interno;

    // ⚡ La mappa delle priorita' NON ESISTE PIU': 75 KB di RAM interna tornati
    // al framebuffer, e ~307.000 accessi per quadro in meno. La priorita' la fa
    // l'ORDINE di disegno — vedi ow_render().

    // work RAM del 68000: interna se resta margine, altrimenti PSRAM
    if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024 > RAM_SIZE / 1024 + 32)
        ram = (uint8_t *)heap_caps_calloc(1, RAM_SIZE, MALLOC_CAP_INTERNAL);
    if (!ram) ram = (uint8_t *)heap_caps_calloc(1, RAM_SIZE, MALLOC_CAP_SPIRAM);
    if (!ram) ow_fatal(TR("MEMORIA ESAURITA (work RAM)", "OUT OF MEMORY (work RAM)"));

#if OW_PROF
    ow_lib_kb = (uint32_t)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024);
#endif
    cc_init();
    // ⭐ Gli offset del mirino vengono dalla ROM, come fa init_opwolf.
    gun_xoffs = 0xec - prg[0x03ffb1];
    gun_yoffs = 0x1c - prg[0x03ffaf];

    pal_rebuild();

#if OW_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    pc.max_pending_trans_num = 1;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    if (ppa_ok) {
        ppa_fatto = xSemaphoreCreateBinary();
        if (ppa_fatto) {
            ppa_event_callbacks_t cbs = {};
            cbs.on_trans_done = ow_ppa_done;
            ppa_async = (ppa_client_register_event_callbacks(ppa, &cbs) == ESP_OK);
        }
    }
    panel_fb = lcd.get_frame_buffer();
#endif

    // ⚠️ m68k_set_tables() PRIMA di m68k_init()
    // ([[feedback_init_una_volta_sola_vs_rientro]]).
    m68k_bus_set(&OW_BUS);
    m68k_set_tables(m68k_jump, m68k_cyc);
    m68k_init();
    m68k_set_cpu_type(M68K_CPU_TYPE_68000);
    m68k_pulse_reset();

    bt_input_begin();
    lcd.clear_fb_black();

    uint32_t fcount = 0;
    int64_t  start_held_since = 0;

    for (;;) {
        const int64_t t0 = esp_timer_get_time();

        ow_read_inputs();
        cc_tick();                      // il c-chip batte a 60 Hz
#if OW_PROF
        // ⚠️ I tempi si prendono QUI, PRIMA dell'attesa di pacing in fondo al
        // ciclo: dopo, il totale sarebbe sempre FRAME_US e non direbbe niente.
        const int64_t p_a = esp_timer_get_time();
#endif
        ow_run_fino_al_vblank();        // solo 68000: non tocca `fb`
#if OW_PROF
        const int64_t p_b = esp_timer_get_time();
#endif
        ow_ppa_attendi();               // da qui in poi si riscrive `fb`
#if OW_PROF
        ow_perf_disegna();              // ora il pannello e' libero
        const int64_t p_c = esp_timer_get_time();
#endif
        ow_render();                    // ⭐ si disegna AL VBLANK, come MAME
#if OW_PROF
        const int64_t p_d = esp_timer_get_time();
#endif
        ow_scale();
        ow_flush();
#if OW_PROF
        const int64_t p_e = esp_timer_get_time();
#endif
        ow_run_vblank();                // i cicli del vblank, DOPO il disegno
#if OW_PROF
        const int64_t p_f = esp_timer_get_time();
        // ⭐ L'attesa del PPA finisce in SCA insieme al suo avvio: cosi' SCA
        // misura quanto il PPA costa DAVVERO al core, non quanto ci mette il
        // chip. EMU sono i cicli del 68000, spezzati in due dal vblank.
        ow_perf_tick((uint32_t)((p_b - p_a) + (p_f - p_e)),
                     (uint32_t)(p_d - p_c),
                     (uint32_t)((p_e - p_d) + (p_c - p_b)));
#endif
        fcount++;

        // USCITA: START TENUTO 3 SECONDI
        if (bt_get_buttons() & B_START) {
            if (!start_held_since) start_held_since = esp_timer_get_time();
            else if (esp_timer_get_time() - start_held_since >= 3000000) break;
        } else start_held_since = 0;

        const int64_t due = t0 + FRAME_US;
        int64_t left = due - esp_timer_get_time();
        if (left > 2000) vTaskDelay(pdMS_TO_TICKS((left - 1000) / 1000));
        while (esp_timer_get_time() < due) { /* rifinitura */ }
        if ((fcount & 63) == 0) vTaskDelay(1);
    }

    lcd.clear_fb_black();
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

void opwolf_start(void)
{
    xTaskCreatePinnedToCore(ow_task, "opwolf", 16384, nullptr, 5, nullptr, 1);
}

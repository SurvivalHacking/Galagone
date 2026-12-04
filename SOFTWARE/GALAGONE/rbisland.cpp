// ============================================================================
// RAINBOW ISLANDS (Taito, 1987) — set `rbisland` (rev 1)
// ============================================================================
// Il seguito di Bubble Bobble: si sale un'isola saltando sugli arcobaleni che
// si sparano. Joystick a DUE direzioni (solo sinistra/destra) piu' due tasti.
//
// HARDWARE, preso dal driver e non dedotto (src/mame/taito/rbisland.cpp)
//   68000 @ 8 MHz (16 MHz / 2) — **IRQ 4** (HOLD_LINE) a ogni vblank
//   Z80 @ 4 MHz (16 MHz / 4) — banco di 16 KB su 0x4000-0x7FFF
//   YM2151 @ 4 MHz — la sua porta di uscita E' il bankswitch del Z80
//   PC060HA "ciu" — il latch dei comandi 68000 <-> Z80, con NMI
//   PC080SN — due tilemap 64x64 di tile 8x8, con scroll e rowscroll
//   PC090OJ — 256 sprite 16x16
//   TC0030CMD "c-chip" — **SIMULATO**, vedi sotto
//   schermo 320x256, **visibile 320x224** (`set_visarea(0, 319, 2*8, 30*8-1)`)
//   palette 2048 colori **xBGR_555**, 60 Hz, MAME **ROT0**
//
// ⭐⭐ IL GEMELLO E' **OPERATION WOLF**, gia' chiuso su questa console: stesso
// PC080SN, stesso PC090OJ, stesso PC060HA, stesso YM2151 col banco sulla porta
// del chip, stesso c-chip simulato. Il guscio si TRASCRIVE da li'
// ([[feedback_porta_non_riprogettare]]), e le differenze sono queste quattro,
// tutte prese dalla fonte:
//   1. **niente ADPCM**: qui il sonoro e' il solo YM2151 (Operation Wolf aveva
//      in piu' due MSM5205, e quel pezzo NON si porta);
//   2. **palette xBGR_555**, cioe' R nei bit BASSI e 5 bit per canale — non la
//      xRGB a 4 bit di Operation Wolf. Copiare quella riga darebbe rosso e blu
//      scambiati ([[feedback_costante_del_primo_caso]]);
//   3. **il latch risponde sui byte DISPARI** (`map(0x3e0001, 0x3e0001)`),
//      mentre su Operation Wolf erano i PARI. E' la stessa trappola di CABAL,
//      vista dal terzo lato: si legge la riga della mappa, non si ricorda;
//   4. **IRQ 4**, non 5.
//
// ⭐ GEOMETRIA: il gemello non e' Operation Wolf (320x240) ma **SHINOBI**, che
// ha lo stesso identico quadro **320x224** e sta gia' su questa console:
// 780x588 a offset (122, 6) = scala **39/16** in orizzontale e **42/16** in
// verticale. Non si ricava di nuovo e non si copia dal gioco accanto: si copia
// da quello che ha la STESSA geometria ([[feedback_costante_del_primo_caso]],
// corollario MotoRace).
//
// ============================================================================
// ⛔⛔⛔ IL C-CHIP E' SIMULATO, NON EMULATO
// ============================================================================
// Il set di MAME di OGGI chiede un DODICESIMO file, `cchip_b22-15.53` (8 KB):
// l'EPROM interna del Taito TC0030CMD. Nella zip non c'e'. Qui si usa la
// **simulazione di MAME 0.180**, `src/mame/machine/rbisland.cpp` di Robert
// Gallagher (2002), i cui dati furono ricavati inserendo un romset di servizio
// in una PCB vera e fotografando cio' che il chip rispondeva — «none of the
// data present has been 'made up', everything has been verified with real
// hardware».
//
// ⚠️ Cosa fa il c-chip, cioe' cosa si rompe se questa parte e' sbagliata:
//   - tiene gli INGRESSI (joystick, tasti, gettoni, start): il 68000 non li
//     legge da nessun'altra parte. Se il c-chip tace, il gioco e' immobile;
//   - a ogni quadro nuovo consegna **altezza e indirizzo del quadro** e i
//     percorsi degli arcobaleni (banchi 1 e 2);
//   - a ogni mondo nuovo consegna le **sequenze di animazione dei mostri** e le
//     loro proprieta' (banchi 4, 5, 6, 7);
//   - sorteggia le coordinate della **porta di uscita** (banco 1, 0x14A-0x155).
// Non e' «una protezione da aggirare»: senza, il gioco non sa com'e' fatto un
// livello.
//
// I DATI stanno in `machines/rbisland/rbisland_cchip_data.h`, **generato** da
// `romconv_rbisland_cchip.py`: sono migliaia di valori e non si ricopiano a
// mano ([[feedback_verify_against_source_not_copy]]).
//
// Le ROM stanno sulla microSD in /sdcard/rbisland/ (2,86 MB), prodotte da
// `romconv_rbisland.py`. La grafica arriva GIA' DECODIFICATA (1 byte per pixel).
// ============================================================================
#include <Arduino.h>
#include "lingua.h"   // TR(): scritta di caricamento in italiano / inglese
#include <string.h>
#include <stdlib.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_cache.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "sd_rom.h"
#include "font8x8.h"
#include "audio_pce.h"
#include "rbisland.h"

#if __has_include("driver/ppa.h")
#include "driver/ppa.h"
#define RB_HAS_PPA 1
#else
#define RB_HAS_PPA 0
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

#include "machines/rbisland/rbisland_cchip_data.h"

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
// `set_size(40*8, 32*8)` = 320x256, `set_visarea(0*8, 40*8-1, 2*8, 30*8-1)`
// = x 0..319, y **16..239**. Percio' tutto cio' che si disegna usa coordinate
// di SCHERMO e poi sottrae 16 sulla y.
#define RB_W      320
#define RB_H      224
#define RB_YTOP   16             // prima riga visibile dello schermo 320x256

// ⭐ La coppia di scale e' quella di SHINOBI, che ha lo stesso quadro 320x224:
// 780/320 = 2,4375 = 39/16 e 588/224 = 2,625 = 42/16. Il rettangolo 780x588 sta
// a 1,326:1, cioe' i 4:3 del tubo entro mezzo punto percentuale.
#define RB_ROT_PPA PPA_SRM_ROTATION_ANGLE_0
#define GW    780
#define GH    588
#define RB_OX ((LCD_H_RES - GW) / 2)     // 122
#define RB_OY ((LCD_V_RES - GH) / 2)     // 6

// PACING: 60 Hz tondi (`set_refresh_hz(60)` nel driver)
#define FRAME_US     16667
#define M68K_HZ      8000000
#define CYC_FRAME    (M68K_HZ / 60)              // 133.333 cicli per quadro
// Fette per quadro: non servono a disegnare (niente effetti raster), servono
// perche' i comandi al sonoro arrivino distribuiti nel tempo. MAME usa
// `set_maximum_quantum(600 Hz)` = **10 fette per quadro**, col commento
// «enough for the sound CPU to read all commands»: 16 sta dalla parte giusta.
#define INTERLEAVE   16

// ---------------------------------------------------------------- memorie
#define ROM_SIZE     0x80000     // ROM 68000        512 KB  PSRAM
#define RAM_SIZE     0x4000      //  work RAM         16 KB  (0x10c000-0x10ffff)
#define XRAM_SIZE    0x3000      //  RAM dei collaudi 12 KB  (0x201000-0x203fff)
#define PALRAM_SIZE  0x1000      //  palette RAM       4 KB  (2048 colori)
#define SCRRAM_SIZE  0x10000     //  PC080SN          64 KB  (2 tilemap + rowscroll)
#define OBJRAM_SIZE  0x4000      //  PC090OJ          16 KB
#define CCHIP_SIZE   (0x400 * 8) //  RAM del c-chip    8 KB  (8 banchi da 1 KB)
#define SNDROM_SIZE  0x1c000     //  REGIONE Z80     112 KB  PSRAM
#define SNDRAM_SIZE  0x1000      //  RAM Z80           4 KB
#define SCRGFX_SIZE  0x100000    //  16384 tile 8x8      1 MB PSRAM
#define SPRGFX_SIZE  0x140000    //   5120 sprite 16x16 1,25 MB PSRAM
#define PAL_N        2048
#define N_SPR_TILE   5120        // sprite nella ROM: 0xa0000*2/(16*16)

// ⭐ Le due tabelle di Musashi le alloca il chiamante (m68k_set_tables): 256 KB
// di salti + 320 KB di cicli, in PSRAM. Stesse misure di opwolf/cabal/shinobi.
#define M68K_JUMP_SIZE   (0x10000 * sizeof(void *))
#define M68K_CYC_SIZE    (5 * 0x10000)

static uint8_t  *prg = nullptr;
static uint8_t  *ram = nullptr, *xram = nullptr;
static uint8_t  *palram = nullptr, *scrram = nullptr, *objram = nullptr;
static uint8_t  *cchip_ram = nullptr;         // 8 banchi da 1 KB, contigui
static uint16_t *pal565 = nullptr;
static uint8_t  *gfx_scr = nullptr, *gfx_spr = nullptr;
static uint8_t  *snd_rom = nullptr;
static void     *m68k_jump = nullptr, *m68k_cyc = nullptr;

// video
static uint16_t *fb = nullptr, *gamebuf = nullptr;
static size_t    fb_sz = 0, gb_sz = 0;
static bool      fb_interno = false;
static void     *panel_fb = nullptr;
#if RB_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
static bool ppa_ok = false;
// ⚡ PPA NON BLOCCANTE, come opwolf/cabal/shinobi: il core non resta fermo ad
// aspettare un acceleratore. Il prezzo e' una regola di sequenza: finche' il
// PPA non ha finito, `fb` NON si tocca (lo sta LEGGENDO).
static SemaphoreHandle_t ppa_fatto = nullptr;
static volatile bool     ppa_in_corso = false;
static bool              ppa_async = false;

static bool IRAM_ATTR rb_ppa_done(ppa_client_handle_t c, ppa_event_data_t *d, void *ud)
{
    (void)c; (void)d;
    BaseType_t sveglia = pdFALSE;
    xSemaphoreGiveFromISR((SemaphoreHandle_t)ud, &sveglia);
    return sveglia == pdTRUE;
}

static void rb_ppa_attendi(void)
{
    if (!ppa_in_corso) return;
    xSemaphoreTake(ppa_fatto, pdMS_TO_TICKS(100));
    ppa_in_corso = false;
}
#else
static inline void rb_ppa_attendi(void) {}
#endif
static bool ppa_direct = false;

// stack del task audio, PRENOTATO prima del framebuffer (vedi rb_task)
#define RB_AUD_STACK 8192
static StaticTask_t  rb_aud_tcb;
static StackType_t  *rb_aud_stack = nullptr;

static void rb_text_direct(int x, int y, const char *s, uint16_t fg, int SC);

static void rb_fatal(const char *msg)
{
    lcd.clear_fb_black();
    rb_text_direct(40, LCD_V_RES / 2 - 24, msg, 0xF800, 4);
    vTaskDelay(pdMS_TO_TICKS(6000));
    esp_restart();
}

// ============================================================ overlay prestazioni
// ⭐⭐ Strumento PERMANENTE dietro un `#define`, non codice di debug: si accende
// mettendo 1 e costa zero da spento ([[feedback_fps_a_passo_fisso_sono_ciechi]]:
// in un ciclo a passo fisso gli fps segnano il valore nominale finche' non si e'
// gia' rotto, quindi la cosa da leggere e' il CARICO e la RIPARTIZIONE).
// ⭐⭐⭐ I CARATTERI SI FANNO GRANDI: chi legge queste righe e' in piedi davanti
// al mobile, a un metro ([[feedback_overlay_caratteri_grandi]]). Scala 2 = 16 px,
// etichette di 7 caratteri esatti = 112 px, cioe' la banda nera a sinistra
// (RB_OX = 122).
#define RB_PROF 0
#if RB_PROF
static volatile uint32_t rb_aud_blocchi = 0;
static uint32_t rb_lib_kb = 0;

#define PF_N   8
#define PF_X   0
#define PF_Y   16
#define PF_DY  22
#define PF_SC  2

static uint32_t pf_emu = 0, pf_ren = 0, pf_sca = 0, pf_picco = 0, pf_quadri = 0;
static int64_t  pf_t0 = 0;
static uint32_t pf_aud0 = 0;
static char     pf_riga[PF_N][12];
static uint16_t pf_col[PF_N];
static bool     pf_da_disegnare = false;

static void rb_perf_tick(uint32_t us_emu, uint32_t us_ren, uint32_t us_sca)
{
    const uint32_t us_tot = us_emu + us_ren + us_sca;
    pf_emu += us_emu; pf_ren += us_ren; pf_sca += us_sca;
    if (us_tot > pf_picco) pf_picco = us_tot;
    pf_quadri++;

    const int64_t ora = esp_timer_get_time();
    if (pf_t0 == 0) { pf_t0 = ora; pf_aud0 = rb_aud_blocchi; return; }
    const int64_t dt = ora - pf_t0;
    if (dt < 1000000) return;                     // una volta al secondo

    const uint32_t n     = pf_quadri ? pf_quadri : 1;
    const uint32_t fps10 = (uint32_t)((uint64_t)pf_quadri * 10000000ULL / (uint64_t)dt);
    const uint32_t med   = (pf_emu + pf_ren + pf_sca) / n;
    uint32_t car = (uint32_t)((uint64_t)med * 100ULL / (uint64_t)FRAME_US);
    uint32_t aud = (uint32_t)((uint64_t)(rb_aud_blocchi - pf_aud0) * 1000000ULL / (uint64_t)dt);
    uint32_t e10 = pf_emu / n / 100, r10 = pf_ren / n / 100;
    uint32_t s10 = pf_sca / n / 100, p10 = pf_picco / 100;
    if (car > 999) car = 999;
    if (aud > 9999) aud = 9999;
    if (e10 > 999) e10 = 999;  if (r10 > 999) r10 = 999;
    if (s10 > 999) s10 = 999;  if (p10 > 999) p10 = 999;

    pf_emu = pf_ren = pf_sca = 0; pf_picco = 0; pf_quadri = 0;
    pf_t0  = ora; pf_aud0 = rb_aud_blocchi;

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
    // Sono 140 KB, cioe' **oltre il confine dei ~120** sopra il quale ogni
    // quadro si paga due volte ([[feedback_ottimizzare_contando_accessi]] caso 6).
    snprintf(n7, sizeof n7, "MEM%c%3lu", fb_interno ? 'I' : 'E',
             (unsigned long)(rb_lib_kb > 999 ? 999 : rb_lib_kb));

    const char *nuove[PF_N] = { n0, n1, n2, n3, n4, n5, n6, n7 };
    const uint16_t colori[PF_N] = { c, c, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0x07FF, 0xFFE0 };
    for (int i = 0; i < PF_N; i++) {
        if (!strcmp(nuove[i], pf_riga[i]) && pf_col[i] == colori[i]) continue;
        strncpy(pf_riga[i], nuove[i], sizeof pf_riga[i] - 1);
        pf_col[i] = colori[i];
        pf_da_disegnare = true;
    }
    // ⛔⛔ QUI SI MISURA E BASTA: col PPA non bloccante, disegnare adesso
    // vorrebbe dire toccare il pannello mentre l'acceleratore ci sta scrivendo.
}

static void rb_perf_disegna(void)
{
    if (!pf_da_disegnare) return;
    pf_da_disegnare = false;
    for (int i = 0; i < PF_N; i++)
        if (pf_riga[i][0])
            rb_text_direct(PF_X, PF_Y + i * PF_DY, pf_riga[i], pf_col[i], PF_SC);
}
#endif

// ============================================================ palette
// ⛔⛔⛔ `PALETTE(config, m_palette).set_format(palette_device::xBGR_555, 2048)`
// e in `emupal.h` quel nome e' scritto per esteso: **xBBBBBGGGGGRRRRR**.
// Cioe' **R nei bit 0-4, G nei 5-9, B nei 10-14**, cinque bit per canale.
// ⛔ NON e' il formato di OPERATION WOLF (`xRGBRRRRGGGGBBBB_bit0`, R nei bit
// alti): trascrivere quella riga darebbe rosso e blu scambiati — il difetto che
// «sembra quasi giusto» ([[feedback_costante_del_primo_caso]]).
// ⭐ Confermato da una fonte ESTERNA e indipendente, FBNeo `CalcCol()`:
//     r = pal5bit(c >> 0);  g = pal5bit(c >> 5);  b = pal5bit(c >> 10);
// Due implementazioni che non si copiano a vicenda dicono lo stesso
// ([[feedback_verify_against_source_not_copy]]).
// ⚠️ La palette la scrive il 68000, quindi la word in memoria e' BIG-ENDIAN.
static inline uint16_t rbisland_rgb565(uint16_t p)
{
    const unsigned r5 = (p >> 0)  & 0x1f;
    const unsigned g5 = (p >> 5)  & 0x1f;
    const unsigned b5 = (p >> 10) & 0x1f;
    // In RGB565 R e B restano a 5 bit (identita'); solo il VERDE va portato a 6,
    // e (v*63+15)/31 e' l'arrotondamento giusto.
    const unsigned G6 = (g5 * 63 + 15) / 31;
    return (uint16_t)((r5 << 11) | (G6 << 5) | b5);
}

// ⚡ conversione IN SCRITTURA: poche decine di scritture per quadro contro
// ~300.000 pixel disegnati ([[feedback_ottimizzare_contando_accessi]]).
static inline void pal_touch(uint32_t e)
{
    if (!pal565 || e >= PAL_N) return;
    pal565[e] = rbisland_rgb565((uint16_t)((palram[e * 2] << 8) | palram[e * 2 + 1]));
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
// Per ogni tile:  attr = ram[2*i], code = ram[2*i+1] & 0x3fff
//                 color = attr & 0x1ff,  bit14 = flipX, bit15 = flipY
// SCROLL: `m_bgscrollx[l] = -ctrl[l]`, `m_bgscrolly[l] = -ctrl[l+2]`, e le
// tilemap hanno **scrolldx = -16**: sorgente = destinazione + scroll + 16.
static uint16_t sn_ctrl[8] = { 0 };
static int16_t bgscrollx[2] = { 0, 0 }, bgscrolly[2] = { 0, 0 };
// ⛔⛔ DUE CHIP, DUE REGISTRI, DUE VARIABILI. Il flip dello schermo esiste in due
// posti indipendenti: `pc080sn::m_ctrl[4]` bit 0 (scritto a 0xC50000, ribalta le
// TILEMAP) e `pc090oj::m_ctrl` bit 0 (scritto a 0xD01BFE, ribalta gli SPRITE).
// Su Operation Wolf furono UNA variabile sola per tre flash, e il sintomo era
// «i nemici spariscono»: qui nascono gia' separati.
static bool sn_flip = false;
static bool oj_flip = false;

// ⭐ Contatori permanenti letti dall'harness offline. Costano un incremento e
// dicono, senza flashare, se il gioco usa davvero il rowscroll e se qualcuno
// chiede colori o sprite fuori dai buffer.
static uint32_t rb_rowscroll_n = 0;
static uint32_t rb_pal_fuori_n = 0;
static uint32_t rb_spr_fuori_n = 0;
static uint32_t rb_spr_disegnati = 0;

static inline uint16_t sn_w(int wordoff)      // word big-endian dalla RAM del chip
{
    const uint8_t *v = scrram + wordoff * 2;
    return (uint16_t)((v[0] << 8) | v[1]);
}

// Disegna una delle due tilemap dentro `fb`.
//   layer 0 = fondo, disegnato OPACO (TILEMAP_DRAW_OPAQUE) -> riempie tutto
//   layer 1 = davanti, pen 0 trasparente
//
// ⚡⚡⚡ NIENTE PRIORITY BITMAP. MAME tiene una mappa di priorita' (1 = fondo,
// 2 = primo piano) e disegna gli sprite con maschera 0xfc, cioe' «sopra il
// fondo, sotto il primo piano». Lo stesso identico risultato si ottiene
// cambiando l'ORDINE di disegno:
//     fondo (opaco)  ->  sprite  ->  primo piano (trasparente)
// ⭐ E non e' una deduzione nostra: **FBNeo fa esattamente questo**, riga per
// riga, in `RbislandDraw()`:
//     PC080SNDrawBgLayer(0, 1, ...);  PC090OJDrawSprites(...);
//     PC080SNDrawFgLayer(0, 0, ...);
// Due implementazioni indipendenti che coincidono ([[feedback_confronta_col_gemello_sano]]).
// Risparmio: 70 KB di RAM interna e ~300.000 accessi per quadro.
static void sn_draw_layer(int layer, bool opaque)
{
    const int wbase = (layer == 0) ? 0x0000 : 0x4000;      // in WORD
    const int rbase = (layer == 0) ? 0x2000 : 0x6000;      // rowscroll, in WORD
    const int sy_off = bgscrolly[layer];

    for (int y = 0; y < RB_H; y++) {
        const int screen_y = y + RB_YTOP;
        // ⭐⭐ IL VERSO DELLO SCROLL viene da `topspeed_custom_draw`, dentro
        // `pc080sn.cpp`, che rifa' A MANO per QUESTO chip cio' che la tilemap di
        // MAME fa dietro le quinte:
        //     sx = bgscrollx[layer] + 16;  y_index = bgscrolly[layer] + y;
        //     x_index = sx - bgscroll_ram[layer][row];
        // cioe' **sorgente = destinazione + scroll**, non meno. Scritto al
        // contrario il gioco disegna lo stesso e sembra quasi giusto: su
        // Operation Wolf costo' un flash, e a smentirlo fu l'IMMAGINE
        // ([[feedback_dump_framebuffer_first]]).
        const int src_y = (screen_y + sy_off) & 0x1ff;

        const int j = screen_y & 0xff;
        const int rs = (int16_t)sn_w(rbase + j);
        if (rs) rb_rowscroll_n++;
        const int sx_off = bgscrollx[layer] + 16 - rs;     // +16 = -scrolldx

        uint16_t *dst = fb + (size_t)y * RB_W;
        const int ty = (src_y >> 3) & 63;
        const int fy = src_y & 7;

        // ⚡⚡ SI AVANZA PER TILE, NON PER PIXEL: attributo, codice, riga di
        // grafica e base della palette non cambiano dentro un tile. Leggerli a
        // ogni pixel costerebbe otto volte tanto — e' la cura che su Operation
        // Wolf ha portato il render da 41,0 a 12,6 ms
        // ([[feedback_ottimizzare_contando_accessi]]: issare fuori dal ciclo
        // cio' che e' costante).
        int x = 0;
        while (x < RB_W) {
            const int src_x = (x + sx_off) & 0x1ff;
            const int px0   = src_x & 7;               // dove si entra nel tile
            int n = 8 - px0;                           // pixel fino a fine tile
            if (x + n > RB_W) n = RB_W - x;

            const int idx = ty * 64 + ((src_x >> 3) & 63);
            const uint16_t attr = sn_w(wbase + idx * 2);
            const uint16_t code = sn_w(wbase + idx * 2 + 1) & 0x3fff;
            const int py = (attr & 0x8000) ? (7 - fy) : fy;     // flip Y
            const uint8_t *row = gfx_scr + ((size_t)code << 6) + py * 8;

            // ⛔⛔ IL COLORE VA MASCHERATO: `attr & 0x1ff` arriva a 511, ma la
            // GFXDECODE dichiara **128 banchi** di 16 colori
            // (`GFXDECODE_ENTRY("pc080sn", 0, gfx_8x8x4_packed_msb, 0, 0x80)`)
            // = le 2048 voci della palette. Senza maschera l'indice arriva a
            // 8191 e si legge fuori da `pal565`: memoria di qualcun altro,
            // cioe' colori che cambiano col resto del binario.
            const uint32_t base = (uint32_t)((attr & 0x1ff) << 4);
            if (base + 15u >= PAL_N) rb_pal_fuori_n++;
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
// 256 sprite da 4 word (0x800 byte attivi su 16 KB di RAM).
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
    rb_spr_disegnati = 0;
    // `colpri_cb`: «bits 5-7 are the sprite palette bank» ->
    //     sprite_colbank = (sprite_ctrl & 0xe0) >> 1;
    const int colbank = (sprite_ctrl & 0xe0) >> 1;

    // ⛔⛔⛔ SI DISEGNA DALL'ULTIMO AL PRIMO. Il commento in testa al chip lo
    // dice in una riga: «First sprite has *highest* priority». Disegnando in
    // avanti l'ULTIMO finirebbe sopra, cioe' la priorita' fra sprite sarebbe
    // ROVESCIATA — ed e' esattamente il difetto che su OPERATION WOLF e' costato
    // cinque flash («i nemici spariscono quando passano davanti alla grafica di
    // sfondo»).
    // ⭐ FBNeo fa cosi' per questo stesso chip:
    //     for (Offset = 0x400 - 4; Offset >= 0; Offset -= 4)
    // ⚠️ MAME, nel ramo con la priority-callback, cicla in avanti: ma li' la
    // priorita' la arbitra la sua priority bitmap, che qui non esiste perche'
    // l'ordine di disegno fa lo stesso lavoro. Si segue il chip e
    // l'implementazione che fa girare il gioco ([[feedback_confronta_col_gemello_sano]]).
    for (int offs = 0x800 / 2 - 4; offs >= 0; offs -= 4) {
        const uint16_t d0 = obj_w(offs);
        int flipy = (d0 & 0x8000) ? 1 : 0;
        int flipx = (d0 & 0x4000) ? 1 : 0;
        const int color = (d0 & 0x000f) | colbank;

        const uint16_t code = obj_w(offs + 2) & 0x1fff;
        int x = obj_w(offs + 3) & 0x1ff;
        int y = obj_w(offs + 1) & 0x1ff;

        // coordinate con segno («mask verified with Rainbowe board»)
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

        // ⛔⛔ IL CODICE DELLO SPRITE VA RIPORTATO DENTRO LA ROM. Il chip da'
        // **13 bit** (0..8191) ma la ROM ha **5120** sprite: senza il modulo si
        // legge fino a 750 KB oltre la fine del buffer, e quella roba finisce a
        // schermo come se fosse grafica.
        // ⭐ MAME non lo dice a parole, lo fa: `gfx_element::get_data()` e'
        // `m_gfxdata + code % m_total_elements * m_char_modulo`. E FBNeo pure:
        // `if (Code >= PC090OJNumTiles) Code %= PC090OJNumTiles;`
        uint16_t tile = code;
        if (tile >= N_SPR_TILE) { tile %= N_SPR_TILE; rb_spr_fuori_n++; }
        const uint8_t *src = gfx_spr + ((size_t)tile << 8);
        bool visto = false;
        const int palbase = color << 4;
        for (int py = 0; py < 16; py++) {
            const int sy = y + py - RB_YTOP;
            if (sy < 0 || sy >= RB_H) continue;
            const int ry = flipy ? 15 - py : py;
            uint16_t *dst = fb + (size_t)sy * RB_W;
            for (int px = 0; px < 16; px++) {
                const int sx = x + px;
                if (sx < 0 || sx >= RB_W) continue;
                const int rx = flipx ? 15 - px : px;
                const uint8_t pen = src[ry * 16 + rx];
                if (pen == 0) continue;                  // transpen 0
                dst[sx] = pal565[palbase + pen];
                visto = true;
            }
        }
        if (visto) rb_spr_disegnati++;
    }
}

// ============================================================ barra volume
// COIN tenuto da solo = modalita' volume (il mascheramento dei tasti lo fa gia'
// `bt_get_buttons()`).
// ⚠️ NON DEVE LAMPEGGIARE, ed e' garantito dal PUNTO in cui si disegna: dentro
// `fb`, alla risoluzione nativa, come ULTIMA cosa del quadro. Cosi' passa dal
// PPA insieme al gioco ([[feedback_vol_bar_no_flicker]]).
// Misure: **240x9 a y=4, centrata** — le stesse di shinobi.cpp, che ha lo stesso
// quadro 320x224 e lo stesso pannello DRITTO. Il criterio e' **come sta il
// monitor**, non la risoluzione ([[feedback_barra_volume_player_autonomi]]:
// batsugun e dogyuun sono larghi 320 pure loro, ma GIRATI, e usano 200).
static void rb_draw_vol_bar(void)
{
    if (!bt_vol_mode()) return;
    const int BW = 240, BH = 9, BX = (RB_W - BW) / 2, BY = 4;
    const int vfill = BW * bt_vol_pct() / 100;
    for (int y = 0; y < BH; y++) {
        uint16_t *row = fb + (size_t)(BY + y) * RB_W + BX;
        for (int x = 0; x < BW; x++) {
            const bool bordo = (y < 1 || y >= BH - 1 || x < 1 || x >= BW - 1);
            row[x] = bordo ? 0xFFFF : (x < vfill ? 0x07E0 : 0x2104);
        }
    }
}

// ============================================================ il quadro
// L'ORDINE E' LA PRIORITA': fondo opaco -> SPRITE -> primo piano trasparente.
static void rb_render(void)
{
    sn_draw_layer(0, true);      // fondo, OPACO: riempie tutto `fb`
    oj_draw_sprites();           // gli sprite stanno FRA i due piani
    sn_draw_layer(1, false);     // primo piano, pen 0 trasparente
    rb_draw_vol_bar();           // sopra a tutto, ultima cosa dentro fb
}

// ============================================================ C-CHIP (simulato)
// Trascrizione di MAME 0.180 `src/mame/machine/rbisland.cpp`. Gira **a 60 Hz**,
// una volta per quadro (`timer_pulse(attotime::from_hz(60))`).
//
// La RAM del chip e' fatta di **8 banchi da 1 KB**; il 68000 ne sceglie uno
// scrivendo a 0x800C00 e poi legge/scrive 0x800000-0x8007FF.
//   banco 0  003-006  ingressi (start/service, gettoni, joystick, cocktail)
//            00D      numero del mondo per la richiesta dati
//   banco 1  001-002  altezza del quadro       100  «dammi i dati del quadro»
//            141      numero del quadro        142-145 indirizzo del quadro
//            148      quadro segreto o boss    149  «dammi la porta di uscita»
//            14A-155  coordinate della porta
//   banco 2           grafica dell'arcobaleno che si dissolve/spacca
//   banco 4/5/6/7     animazioni e proprieta' dei mostri del mondo corrente
#define CC_BANK_SZ 0x400
static uint8_t cc_bank = 0;
// ⭐ La "Extra Version" (set `rbislande`) usa gli stessi identici banchi con due
// differenze: i mondi sono rimescolati e il banco 6 e' un altro. I dati ci sono
// gia' tutti nell'header ([[feedback_porta_non_riprogettare]] punto 4: non si
// pota una tabella perche' oggi se ne espone un caso solo) — per farla girare
// servirebbe solo il set `rbislande`, che ha altre ROM.
#define RB_EXTRA_VERSION 0

// ⭐ Contatori permanenti: dicono se il c-chip sta davvero lavorando. «Zero
// richieste di dati del quadro» e «zero letture» sono due guasti diversi
// ([[feedback_chip_finto_risponde_bugia]]: un chip stubbato non tace, risponde
// una bugia coerente — qui invece si CONTA registro per registro).
static uint32_t cc_round_n = 0, cc_world_n = 0, cc_goal_n = 0;
static uint32_t cc_fuori_n = 0;     // richieste con indici fuori tabella

static inline uint8_t *cram(int bank) { return cchip_ram + bank * CC_BANK_SZ; }

static void cc_request_round_data(void)
{
    int round = cram(1)[0x141];        /* 0...49 */
    if (round > 49) { round = 49; cc_fuori_n++; }   // rete: le tabelle ne hanno 50

    memcpy(cram(1), CROM_BANK1, sizeof CROM_BANK1);
    memcpy(cram(2), CROM_BANK2, sizeof CROM_BANK2);

    cram(1)[1] = (uint8_t)(cchip_round_height[round] >> 0);
    cram(1)[2] = (uint8_t)(cchip_round_height[round] >> 8);

    cram(1)[0x142] = (uint8_t)(cchip_round_address[round] >> 24);
    cram(1)[0x143] = (uint8_t)(cchip_round_address[round] >> 16);
    cram(1)[0x144] = (uint8_t)(cchip_round_address[round] >> 8);
    cram(1)[0x145] = (uint8_t)(cchip_round_address[round] >> 0);

    /* quadro segreto o boss */
    cram(1)[0x148] = (uint8_t)(round >= 40 || round % 4 == 3);
    cc_round_n++;
}

static void cc_request_world_data(void)
{
    int world = cram(0)[0x00d] / 4;    /* 0...9 */
    if (world > 9) { world = 9; cc_fuori_n++; }

#if RB_EXTRA_VERSION
    static const uint8_t world_swap[] = { 8, 7, 6, 4, 0, 2, 3, 5, 1, 9 };
    world = world_swap[world];
#endif

    /* i primi due byte di ogni banco restano quelli che ci sono */
    memcpy(cram(4) + 2, CROM_BANK4[world].data, CROM_BANK4[world].size);
    memcpy(cram(5) + 2, CROM_BANK5[world].data, CROM_BANK5[world].size);
    memcpy(cram(7) + 2, CROM_BANK7[world].data, CROM_BANK7[world].size);

#if RB_EXTRA_VERSION
    for (int i = 0; i < 8; i++) {
        const uint16_t patch = cchip_extra_patch[world][i];
        if (patch != 0) {
            cram(5)[cram(5)[2] + 22 * i + 18] = (uint8_t)(patch >> 0);
            cram(5)[cram(5)[2] + 22 * i + 19] = (uint8_t)(patch >> 8);
        }
    }
    memcpy(cram(6) + 2, CROM_BANK6_EXTRA, sizeof CROM_BANK6_EXTRA);
#else
    memcpy(cram(6) + 2, CROM_BANK6, sizeof CROM_BANK6);
#endif
    cc_world_n++;
}

// ⭐ Le coordinate verticali della porta di uscita sono SORTEGGIATE, e non e'
// una nostra libertà: il c-chip vero fa lo stesso, e MAME lo trascrive
// (`machine().rand() % 15`). Se fossero fisse, la porta uscirebbe sempre alla
// stessa altezza e il gioco sarebbe diverso da quello vero.
static void cc_request_goalin_data(void)
{
    const int n = (int)(esp_random() % 15);

    cram(1)[0x14B] = 0x00;   /* coordinate X, fisse */
    cram(1)[0x14D] = 0x10;
    cram(1)[0x14F] = 0x20;
    cram(1)[0x151] = 0x38;
    cram(1)[0x153] = 0x50;
    cram(1)[0x155] = 0x60;

    cram(1)[0x14A] = cchip_goalin[n][0];   /* coordinate Y, sorteggiate */
    cram(1)[0x14C] = cchip_goalin[n][1];
    cram(1)[0x14E] = cchip_goalin[n][2];
    cram(1)[0x150] = cchip_goalin[n][3];
    cram(1)[0x152] = cchip_goalin[n][4];
    cram(1)[0x154] = cchip_goalin[n][5];
    cc_goal_n++;
}

// gli ingressi che il c-chip riversa nel banco 0 (vedi rb_read_inputs)
static uint8_t in_800007 = 0xff;   // start/service : ATTIVI BASSI
static uint8_t in_800009 = 0x00;   // gettoni       : ATTIVI ALTI
static uint8_t in_80000B = 0xff;   // joystick+tasti: ATTIVI BASSI
static uint8_t in_80000D = 0xff;   // secondo giocatore (cocktail)

static void cc_tick(void)
{
    if (cram(1)[0x100] == 1) { cc_request_round_data();  cram(1)[0x100] = 0xFF; }
    if (cram(5)[0x000] == 1) { cc_request_world_data();  cram(5)[0x000] = 0xFF; }
    if (cram(1)[0x149] == 1) { cc_request_goalin_data(); cram(1)[0x149] = 0xFF; }

    // (cram(0)[8] sono i contatori e il blocco dei gettoni: su questo mobile non
    //  c'e' nessun contamonete da pilotare)

    cram(0)[3] = in_800007;
    cram(0)[4] = in_800009;
    cram(0)[5] = in_80000B;
    cram(0)[6] = in_80000D;
}

static void cc_init(void)
{
    memset(cchip_ram, 0, CCHIP_SIZE);
    cc_bank = 0;
    cc_round_n = cc_world_n = cc_goal_n = cc_fuori_n = 0;
}

// ============================================================ PC060HA (ciu)
// Il latch dei comandi fra 68000 e Z80: quattro byte per verso, la modalita' la
// sceglie una porta, e il Z80 riceve un **NMI** quando ci sono dati.
// Trascritto da `taitosnd.cpp`, identico a quello di Operation Wolf.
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

// ⭐ Strumenti di misura permanenti: quante volte il 68000 tocca il latch e
// quante il Z80 scrive al YM2151. Sono i due numeri che distinguono «i comandi
// non arrivano» da «arrivano e non producono suono»
// ([[feedback_verify_before_estimate]]).
static uint32_t rb_cmd_n = 0, rb_ymw_n = 0;

static void syt_update_nmi(void)
{
    const bool pending = (syt_status & (SYT_PORT23_FULL | SYT_PORT01_FULL)) != 0;
    if (pending && syt_nmi_enabled) syt_nmi_req++;
}

// --- lato 68000 ---
static void syt_master_port_w(uint8_t data) { syt_mainmode = data & 0x0f; }

static void syt_master_comm_w(uint8_t data)
{
    rb_cmd_n++;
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
// ⛔⛔ GLI INGRESSI PASSANO TUTTI DAL C-CHIP: il 68000 non ha una porta di I/O
// per il joystick. Le quattro porte del driver (`in_pa/pb/pc/ad_callback`)
// finiscono nel banco 0 del chip, offset 3, 4, 5, 6 — ed e' li' che il gioco le
// legge. Se il c-chip non gira, il gioco e' immobile e sembra un blocco.
//
//   800007  bit5 START2 · bit6 START1 · bit7 SERVICE      (attivi BASSI)
//   800009  bit0 COIN1 · bit1 COIN2                       (attivi ALTI)
//   80000B  bit0 TILT · bit4 SINISTRA · bit5 DESTRA
//           bit6 TASTO 1 · bit7 TASTO 2                   (attivi BASSI)
//   80000D  secondo giocatore (cocktail): non cablato
//
// ⭐ Il joystick e' a **DUE direzioni** (`PORT_2WAY`): su e giu' il gioco non li
// ha proprio. Su un cabinato pero' viene naturale saltare spingendo in ALTO, e
// costa una riga darglielo — e' un adattamento d'ambiente dichiarato, come il
// joystick al posto della pistola su Operation Wolf
// ([[feedback_porta_non_riprogettare]]: l'adattamento va nell'ambiente).
// ⭐⭐ MANOPOLA: a 0 il joystick fa SOLO sinistra/destra, come l'originale.
#define RB_SU_SALTA 1

static void rb_read_inputs(void)
{
    const uint8_t b = bt_get_buttons();

    // --- 80000B: joystick e i due tasti, attivi BASSI --------------------
    uint8_t v = 0xff;
    if (b & B_LEFT)  v &= (uint8_t)~0x10;
    if (b & B_RIGHT) v &= (uint8_t)~0x20;
    // A = TASTO 1 (salto), B = TASTO 2 (arcobaleno). E' la mappatura diretta
    // che usano gli altri giochi di questa console (ghouls.cpp: FIRE -> il
    // primo tasto del gioco, EXTRA -> il secondo).
    if (b & B_FIRE)  v &= (uint8_t)~0x40;
    if (b & B_EXTRA) v &= (uint8_t)~0x80;
#if RB_SU_SALTA
    if (b & B_UP)    v &= (uint8_t)~0x40;
#endif
    in_80000B = v;

    // --- 800007: START e SERVICE, attivi BASSI ---------------------------
    uint8_t s = 0xff;
    if (b & B_START) s &= (uint8_t)~0x40;
    in_800007 = s;

    // --- 800009: gettoni, attivi ALTI ------------------------------------
    in_800009 = (b & B_COIN) ? 0x01 : 0x00;
}

// DIP di fabbrica, dai valori di default di INPUT_PORTS_START(rbisland):
// DSWA tutto a 1 (cabinato UPRIGHT, suoni in attract accesi, 1 gettone 1 credito
// in tutte e due le fessure); DSWB: difficolta' NORMALE (0x03), bonus a 100k e
// 1000k (0x04), premio di fine quadro «1 Up» (0x08), **3 VITE** (0x30), lingua
// INGLESE (0x00 — nel driver il default di quel bit e' proprio 0), tabella
// gettoni «Mode A» (0x80).
// ⚠️ Il 68000 le legge a 0x390000 e 0x3b0000 e le copia nella sua work RAM: NON
// passano dal c-chip.
static uint16_t dswa = 0xff, dswb = 0xbf;

// ============================================================ bus del 68000
static uint32_t rb_rd8(uint32_t a)
{
    a &= 0xFFFFFF;
    if (a < ROM_SIZE) return prg[a];

    if (a >= 0x10C000 && a < 0x110000) return ram[a - 0x10C000];
    if (a >= 0x200000 && a < 0x201000) return palram[a - 0x200000];
    if (a >= 0x201000 && a < 0x204000) return xram[a - 0x201000];

    // --- c-chip ----------------------------------------------------------
    // ⚠️ `rbisland_cchip_ram_r` restituisce il byte come WORD: byte alto 0,
    // byte basso il dato. Il banco lo sceglie 0x800C00.
    if (a >= 0x800000 && a < 0x800800) {
        const uint32_t off = (a - 0x800000) >> 1;
        return (a & 1) ? cram(cc_bank)[off] : 0x00;
    }
    if (a >= 0x800802 && a <= 0x800803) {
        // «Bit 2 = Error signal, Bit 0 = Ready signal» -> 0x01 = pronto.
        return (a & 1) ? 0x01 : 0x00;
    }

    if (a >= 0xC00000 && a < 0xC10000) return scrram[a - 0xC00000];
    if (a >= 0xD00000 && a < 0xD04000) return objram[a - 0xD00000];

    switch (a) {
    case 0x390000: case 0x390001: case 0x390002: case 0x390003: return (uint8_t)dswa;
    case 0x3B0000: case 0x3B0001: case 0x3B0002: case 0x3B0003: return (uint8_t)dswb;
    // ⛔⛔ SOLO il byte DISPARI: la mappa e' `map(0x3e0003, 0x3e0003)`, cioe' UN
    // byte all'indirizzo DISPARI = il byte BASSO della word su un 68000.
    // ⚠️ Su OPERATION WOLF erano i byte PARI (`map(0x3e0002, 0x3e0002)`): e' la
    // stessa trappola di CABAL vista dal terzo lato. Accettare anche l'altro
    // byte fa eseguire DUE volte l'accesso a ogni `move.w`, e la seconda col
    // dato sbagliato — il Z80 resta ad aspettare comandi che non arrivano.
    case 0x3E0003: return syt_master_comm_r();
    }
    return 0xFF;
}

static void rb_wr8(uint32_t a, uint8_t v)
{
    a &= 0xFFFFFF;

    if (a >= 0x10C000 && a < 0x110000) { ram[a - 0x10C000] = v; return; }
    if (a >= 0x200000 && a < 0x201000) {
        palram[a - 0x200000] = v; pal_touch((a - 0x200000) >> 1); return;
    }
    if (a >= 0x201000 && a < 0x204000) { xram[a - 0x201000] = v; return; }

    // --- c-chip ----------------------------------------------------------
    // ⚠️ `rbisland_cchip_ram_w` fa `data &= mem_mask` e poi assegna a un byte:
    // una scrittura al byte ALTO (indirizzo PARI) finisce a ZERO. Si trascrive
    // com'e': con una `move.w` il byte basso arriva dopo e sovrascrive, quindi
    // il risultato e' quello giusto ([[feedback_porta_non_riprogettare]]: si
    // trascrive il meccanismo, non lo si "corregge").
    if (a >= 0x800000 && a < 0x800800) {
        const uint32_t off = (a - 0x800000) >> 1;
        cram(cc_bank)[off] = (a & 1) ? v : 0x00;
        return;
    }
    if (a >= 0x800802 && a <= 0x800803) return;          // ctrl: «value 2 is written here»
    if (a >= 0x800C00 && a <= 0x800C01) { if (a & 1) cc_bank = v & 7; return; }

    if (a >= 0xC00000 && a < 0xC10000) { scrram[a - 0xC00000] = v; return; }
    if (a >= 0xD00000 && a < 0xD04000) {
        objram[a - 0xD00000] = v;
        // word 0xdff del PC090OJ = il suo registro di controllo, bit 0 = flip
        if ((a - 0xD00000) == 0x1bff) oj_flip = (v & 1) != 0;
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
        if ((a & 3) == 1) sn_flip = (v & 1) != 0;    // ⛔ tocca SOLO le tilemap
        return;
    }

    // 0x3a0000: sprite ctrl. «bits 5-7 are the sprite palette bank»
    if (a >= 0x3A0000 && a <= 0x3A0001) {
        if (a & 1) sprite_ctrl = v;
        return;
    }
    // ⛔⛔ SOLO i byte DISPARI, vedi la nota in rb_rd8.
    if (a == 0x3E0001) { syt_master_port_w(v); return; }
    if (a == 0x3E0003) { syt_master_comm_w(v); return; }
    // 0x3c0000 = watchdog, `nopw()` nel driver.
}

static unsigned int rb_r8 (unsigned int a) { return rb_rd8(a); }
static unsigned int rb_r16(unsigned int a)
{
    const uint32_t m = a & 0xFFFFFF;
    if (m + 1 < ROM_SIZE)                    return (prg[m] << 8) | prg[m + 1];
    if (m >= 0x10C000 && m + 1 < 0x110000)   { const uint32_t o = m - 0x10C000; return (ram[o] << 8) | ram[o + 1]; }
    if (m >= 0xC00000 && m + 1 < 0xC10000)   { const uint32_t o = m - 0xC00000; return (scrram[o] << 8) | scrram[o + 1]; }
    return (rb_rd8(a) << 8) | rb_rd8(a + 1);
}
static unsigned int rb_r32(unsigned int a) { return (rb_r16(a) << 16) | rb_r16(a + 2); }
static void rb_w8 (unsigned int a, unsigned int v) { rb_wr8(a, (uint8_t)v); }
static void rb_w16(unsigned int a, unsigned int v) { rb_wr8(a, (uint8_t)(v >> 8)); rb_wr8(a + 1, (uint8_t)v); }
static void rb_w32(unsigned int a, unsigned int v) { rb_w16(a, v >> 16); rb_w16(a + 2, v); }

// ⛔⛔ L'ACK DEVE ABBASSARE LA LINEA: il driver usa `set_input_line(4, HOLD_LINE)`,
// cioe' linea TENUTA alta finche' non e' servita, e poi cancellata. Senza, il
// 68000 rientra nel gestore all'infinito ([[feedback_irq_di_livello_non_si_scarta]]).
static int rb_int_ack(int level)
{
    (void)level;
    m68k_set_irq(0);
    return M68K_INT_ACK_AUTOVECTOR;
}

static const M68kBus RB_BUS = { rb_r8, rb_r16, rb_r32, rb_w8, rb_w16, rb_w32,
                                rb_int_ack, nullptr, nullptr, nullptr };

// ============================================================ YM2151 + Z80
#define AUD_RATE   PCE_SAMPLERATE     // 32000, clock dell'I2S/ES8311
#define YM_CLOCK   4000000            // 16 MHz / 4
#define SND_CPU_HZ 4000000
#define AUD_CHUNK  32

// ⭐ Il YM2151 e' l'UNICA sorgente sonora di questo gioco (niente ADPCM), quindi
// il livello e' quello di GHOULS'N GHOSTS, che e' nella stessa identica
// situazione su questa console: **3/4**. Il picco misurato del chip su ghouls e'
// 16852, che per 3/4 fa 12639: non tosa.
#define RB_YM_NUM   3
#define RB_YM_DEN   4

static Z80      sndcpu;
static uint8_t *sndram = nullptr;
static void    *ym = nullptr;
static uint8_t  ym_addr = 0;
static uint8_t  snd_bank = 1;
static bool     audio_ok = false;
static int32_t *ym_l = nullptr, *ym_r = nullptr;
static int16_t *aud_out = nullptr;
static uint32_t aud_acc = 0, aud_respiro = 0;
static uint32_t aud_nmi_done = 0;

// strumenti di misura permanenti, letti dall'harness offline
static uint32_t rb_nmi_n = 0, rb_irq_n = 0;

// ⛔⛔ IL LAYOUT DELLA ROM SONORA E' QUELLO DELLA **REGIONE**, non del file:
//   `ROM_LOAD("b22-14.43", 0x0000, 0x4000) + ROM_CONTINUE(0x10000, 0xc000)`
//   `membank("soundbank")->configure_entries(0, 4, &rom[0xc000], 0x4000)`
// cioe' il banco N sta a 0xc000 + N*0x4000. `romconv_rbisland.py` spedisce
// `snd.bin` gia' in quel layout (112 KB, col buco di zeri in mezzo): cosi' qui
// non c'e' nessuna aritmetica da indovinare.
// ⭐ Verificato contro FBNeo, che scrive la stessa cosa in un altro modo
// (`TaitoZ80Bank = (Data - 1) & 3` su un ROM lineare): per i banchi che il gioco
// usa davvero (1, 2, 3) le due mappe COINCIDONO.
static uint8_t rb_z80_rd(uint16_t a)
{
    if (!snd_rom) return 0xFF;
    if (a < 0x4000)  return snd_rom[a];
    if (a < 0x8000)  return snd_rom[0xc000 + snd_bank * 0x4000 + (a - 0x4000)];
    if (a < 0x9000)  return sndram[a - 0x8000];
    if (a < 0x9002)  return ym ? (uint8_t)ym2151_read_status(ym) : 0;
    if (a >= 0xa000 && a <= 0xa001)
        return (a == 0xa001) ? syt_slave_comm_r() : 0xFF;
    return 0xFF;
}

static void rb_z80_wr(uint16_t a, uint8_t v)
{
    if (a >= 0x8000 && a < 0x9000) { sndram[a - 0x8000] = v; return; }
    if (a == 0x9000) { ym_addr = v; return; }
    if (a == 0x9001) {
        if (ym) ym2151_write_reg(ym, ym_addr, v);
        rb_ymw_n++;
        // ⛔⛔⛔ IL BANCO DEL Z80 ESCE DAL CHIP SONORO, non da una porta di I/O:
        //   `ymsnd.port_write_handler().set_membank("soundbank").mask(0x03)`
        // e il "port" del YM2151 sono **CT1/CT2, i bit 6-7 del registro 0x1B**.
        // Senza questa riga il banco resta fermo, il driver riscrive 0x1B
        // all'infinito aspettando di vedere il codice nuovo, non arriva mai a un
        // KEY-ON e **il gioco resta MUTO** — e' esattamente cio' che e' successo
        // su Operation Wolf, dove la firma era «un registro solo vale il 99,9%
        // delle scritture» ([[feedback_ottimizzare_contando_accessi]] caso 7).
        if (ym_addr == 0x1b) snd_bank = (uint8_t)((v >> 6) & 0x03);
        return;
    }
    if (a == 0xa000) { syt_slave_port_w(v); return; }
    if (a == 0xa001) { syt_slave_comm_w(v); return; }
}

static uint8_t rb_z80_in(uint16_t p) { (void)p; return 0xFF; }
static void    rb_z80_out(uint16_t p, uint8_t v) { (void)p; (void)v; }

static const Z80Bus rb_snd_bus = { rb_z80_rd, rb_z80_wr, rb_z80_in, rb_z80_out, rb_z80_rd };

static void rb_audio_init(void)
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

    z80_bus_set(&rb_snd_bus);
    ResetZ80(&sndcpu);
    sndcpu.IRequest = INT_NONE;
    sndcpu.IAutoReset = 1;
    sndcpu.TrapBadOps = 0;
    snd_bank = 1;

    // ⛔⛔ Senza questa riga non si sente niente E la write non blocca piu',
    // quindi il Z80 correrebbe a velocita' illimitata (lezione di Raiden).
    audio_pce_begin();
    audio_ok = true;
}

static void rb_audio_chunk(void)
{
    for (int s = 0; s < AUD_CHUNK; s += 8) {
        // ⛔⛔⛔ UN IRQ DI LIVELLO NON SI SCARTA: SI TIENE ALZATO.
        // `ymsnd.irq_handler().set_inputline(m_audiocpu, 0)`: il flag del timer
        // resta alto finche' il gestore non lo azzera, quindi e' una LINEA, non
        // un evento. Consegnarlo solo «se in questo istante IFF1 e' alto» vuol
        // dire buttarlo via quasi sempre — su Operation Wolf costava il silenzio
        // totale ([[feedback_irq_di_livello_non_si_scarta]]).
        // ⭐ Si alza `IRequest` e la si TIENE: il core di Marat serve da solo la
        // richiesta pendente subito dopo la prima `EI`, e `IAutoReset` la azzera.
        sndcpu.IRequest = (ym && (ym2151_read_status(ym) & 0x03))
                          ? INT_RST38 : INT_NONE;   // il driver Taito e' in IM 1

        // ⭐ L'NMI del PC060HA ha la precedenza e NON e' mascherabile.
        const uint32_t nq = syt_nmi_req;
        if (nq != aud_nmi_done) {
            aud_nmi_done = nq;
            IntZ80(&sndcpu, INT_NMI);
            rb_nmi_n++;
        } else if (sndcpu.IRequest != INT_NONE && (sndcpu.IFF & IFF_1)) {
            // ⚠️ Il controllo di IFF_1 va fatto FUORI da IntZ80, che pure lo
            // farebbe: quella funzione toglie comunque la CPU dallo stato HALT
            // PRIMA di guardare IFF1, e l'hardware la lascerebbe ferma.
            IntZ80(&sndcpu, sndcpu.IRequest);
            rb_irq_n++;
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
        int32_t l = ym_l[i] * RB_YM_NUM / RB_YM_DEN;
        int32_t r = ym_r[i] * RB_YM_NUM / RB_YM_DEN;
        if (l >  32767) l =  32767; else if (l < -32768) l = -32768;
        if (r >  32767) r =  32767; else if (r < -32768) r = -32768;
        aud_out[i * 2]     = (int16_t)l;
        aud_out[i * 2 + 1] = (int16_t)r;
    }
    audio_pce_write(aud_out, AUD_CHUNK);
#if RB_PROF
    rb_aud_blocchi++;
#endif

    // rete di sicurezza: se il task audio va in ritardo la write smette di
    // bloccare e questo ciclo affamerebbe l'IDLE -> watchdog -> riavvio
    // ([[feedback_task_audio_indietro_watchdog]]).
    if ((++aud_respiro & 31) == 0) vTaskDelay(1);
}

static void rb_audio_task(void *arg)
{
    (void)arg;
    for (;;) {
        if (!audio_ok) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }
        rb_audio_chunk();
    }
}

// ============================================================ scala + blit
static void rb_scale(void)
{
#if RB_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};      // ⚠️ SEMPRE azzerata
        op.in.buffer          = fb;
        op.in.pic_w           = RB_W; op.in.pic_h   = RB_H;
        op.in.block_w         = RB_W; op.in.block_h = RB_H;
        op.in.block_offset_x  = 0;    op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? RB_OX : 0;
        op.out.block_offset_y = direct ? RB_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = RB_ROT_PPA;                 // nessuna rotazione
        op.scale_x            = (float)GW / (float)RB_W;    // 2,4375 = 39/16
        op.scale_y            = (float)GH / (float)RB_H;    // 2,625  = 42/16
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
    const uint32_t xstep = ((uint32_t)RB_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)RB_H << 16) / GH;
    for (int dy = 0; dy < GH; dy++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)dy * ystep) >> 16) * RB_W;
        uint16_t *dst = gamebuf + (size_t)dy * GW;
        uint32_t ux = 0;
        for (int dx = 0; dx < GW; dx++) { dst[dx] = src[ux >> 16]; ux += xstep; }
    }
}

static void rb_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(RB_OX, RB_OY, RB_OX + GW, RB_OY + GH, gamebuf);
}

// ============================================================ testo di servizio
static void rb_text_direct(int x, int y, const char *s, uint16_t fg, int SC)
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
static bool rb_load(char *err, size_t errlen)
{
    struct { const char *path; uint8_t **buf; size_t len; } F[] = {
        { "/sdcard/rbisland/code.bin", &prg,     ROM_SIZE    },
        { "/sdcard/rbisland/snd.bin",  &snd_rom, SNDROM_SIZE },
        { "/sdcard/rbisland/scr.bin",  &gfx_scr, SCRGFX_SIZE },
        { "/sdcard/rbisland/spr.bin",  &gfx_spr, SPRGFX_SIZE },
    };
    for (auto &f : F) {
        *f.buf = (uint8_t *)heap_caps_malloc(f.len, MALLOC_CAP_SPIRAM);
        if (!*f.buf) { snprintf(err, errlen, TR("PSRAM ESAURITA", "PSRAM FULL")); return false; }
        memset(*f.buf, 0, f.len);
        if (sd_read_exact(f.path, *f.buf, f.len) != f.len) {
            snprintf(err, errlen, TR("MANCA/ERRATO %s", "MISSING/BAD %s"), f.path);
            return false;
        }
        vTaskDelay(1);          // respiro fra un file e l'altro (sono 2,9 MB)
    }
    return true;
}

static bool rb_alloc(char *err, size_t errlen)
{
    // ⭐⭐⭐ CHI STA IN RAM INTERNA SI DECIDE CONTANDO GLI ACCESSI PER QUADRO,
    // non i byte ([[feedback_ottimizzare_contando_accessi]] ·
    // [[feedback_stack_task_prenotato_per_primo]]). La classifica, sullo stesso
    // schema misurato su Operation Wolf:
    //   fb        140 KB  143.360 scritture + la rilettura del PPA -> INTERNA
    //   pal565      4 KB  ~300.000 letture (una per pixel)         -> INTERNA
    //   sndram      4 KB  lo martella il Z80 sonoro a 4 MHz        -> INTERNA
    //   cchip_ram   8 KB  poche centinaia, ma e' piccola           -> INTERNA
    //   scrram     64 KB  ~40.000 (2 word per TILE, non per pixel) -> PSRAM
    //   objram     16 KB  1.024                                    -> PSRAM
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
        { &scrram, SCRRAM_SIZE }, { &objram, OBJRAM_SIZE }, { &xram, XRAM_SIZE },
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
// ⛔⛔⛔ IL QUADRO SI SPEZZA AL VBLANK, NON ALLA FINE.
// MAME disegna a **inizio vblank**, cioe' dopo le 240 righe che precedono la
// fine dell'area visibile (`set_size(40*8, 32*8)` = 256 righe totali,
// `set_visarea(..., 2*8, 30*8-1)` = visibili fino alla 239), e nello stesso
// istante consegna l'IRQ 4. I cicli che restano il 68000 li esegue **DOPO** che
// MAME ha gia' disegnato. Eseguire il 100% dei cicli e poi disegnare vuol dire
// fotografare uno stato che MAME non mostra mai — su Operation Wolf produceva
// un lampo ciano a quadri alterni.
#define CYC_VBL   ((int)((int64_t)CYC_FRAME * 240 / 256))   // 125.000

// Prima meta': dall'inizio del quadro fino al vblank. In fondo alza l'IRQ 4,
// esattamente come `set_vblank_int`. Dopo questa si DISEGNA.
static void rb_run_fino_al_vblank(void)
{
    const int fette = INTERLEAVE * 240 / 256;          // 15 su 16
    const int per_slice = CYC_VBL / fette;
    for (int i = 0; i < fette; i++) m68k_execute(per_slice);
    m68k_set_irq(4);
}

// Seconda meta': i cicli del vblank vero e proprio, che girano DOPO il disegno.
static void rb_run_vblank(void)
{
    const int fette = INTERLEAVE - (INTERLEAVE * 240 / 256);   // 1
    const int per_slice = (CYC_FRAME - CYC_VBL) / fette;
    for (int i = 0; i < fette; i++) m68k_execute(per_slice);
}

// ============================================================ task
static void rb_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };

    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)RB_W * RB_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();
    // ⭐ La scritta di caricamento e' una costante del PROGETTO, non del gioco:
    // stessa posizione e stessa scala in tutti i giochi ARCADE, centrata sul
    // PANNELLO ([[feedback_overlay_caratteri_grandi]] corollario).
    rb_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                   TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    if (!rb_alloc(err, sizeof(err))) rb_fatal(err);
    if (!rb_load(err, sizeof(err)))  rb_fatal(err);
    rb_audio_init();

    // ⭐⭐ lo stack del task audio si PRENOTA prima del framebuffer: e' l'unica
    // cosa senza ripiego in PSRAM ([[feedback_stack_task_prenotato_per_primo]]).
    if (audio_ok) {
        bool creato = false;
#if configSUPPORT_STATIC_ALLOCATION
        rb_aud_stack = (StackType_t *)heap_caps_malloc(RB_AUD_STACK, MALLOC_CAP_INTERNAL);
        if (rb_aud_stack)
            creato = (xTaskCreateStaticPinnedToCore(rb_audio_task, "rb_audio", RB_AUD_STACK,
                                                    nullptr, 5, rb_aud_stack, &rb_aud_tcb, 0) != nullptr);
#endif
        if (!creato)
            creato = (xTaskCreatePinnedToCore(rb_audio_task, "rb_audio", RB_AUD_STACK,
                                              nullptr, 5, nullptr, 0) == pdPASS);
        if (!creato) audio_ok = false;
    }

    // ⚠️ IL FRAMEBUFFER E' 140 KB, cioe' oltre il confine dei ~120 KB sopra il
    // quale ogni quadro si paga due volte ([[feedback_ottimizzare_contando_accessi]]
    // caso 6, POPEYE). Si tenta la RAM interna; se non entra, la strada gia'
    // misurata e' rendere a BANDE — ma non si fa PRIMA di avere il numero
    // dall'overlay RB_PROF.
    const size_t free_int_kb = heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024;
    if (free_int_kb > fb_sz / 1024 + 40)
        fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    fb_interno = (fb != nullptr);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    if (!fb || !gamebuf) rb_fatal(TR("MEMORIA ESAURITA (video)", "OUT OF MEMORY (video)"));
    memset(fb, 0, fb_sz); memset(gamebuf, 0, gb_sz);
    (void)fb_interno;

    // work RAM del 68000: interna se resta margine, altrimenti PSRAM
    if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024 > RAM_SIZE / 1024 + 32)
        ram = (uint8_t *)heap_caps_calloc(1, RAM_SIZE, MALLOC_CAP_INTERNAL);
    if (!ram) ram = (uint8_t *)heap_caps_calloc(1, RAM_SIZE, MALLOC_CAP_SPIRAM);
    if (!ram) rb_fatal(TR("MEMORIA ESAURITA (work RAM)", "OUT OF MEMORY (work RAM)"));

#if RB_PROF
    rb_lib_kb = (uint32_t)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024);
#endif
    cc_init();
    pal_rebuild();

#if RB_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    pc.max_pending_trans_num = 1;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    if (ppa_ok) {
        ppa_fatto = xSemaphoreCreateBinary();
        if (ppa_fatto) {
            ppa_event_callbacks_t cbs = {};
            cbs.on_trans_done = rb_ppa_done;
            ppa_async = (ppa_client_register_event_callbacks(ppa, &cbs) == ESP_OK);
        }
    }
    panel_fb = lcd.get_frame_buffer();
#endif

    // ⚠️ m68k_set_tables() PRIMA di m68k_init()
    // ([[feedback_init_una_volta_sola_vs_rientro]]).
    m68k_bus_set(&RB_BUS);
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

        rb_read_inputs();
        cc_tick();                      // il c-chip batte a 60 Hz
#if RB_PROF
        const int64_t p_a = esp_timer_get_time();
#endif
        rb_run_fino_al_vblank();        // solo 68000: non tocca `fb`
#if RB_PROF
        const int64_t p_b = esp_timer_get_time();
#endif
        rb_ppa_attendi();               // da qui in poi si riscrive `fb`
#if RB_PROF
        rb_perf_disegna();              // ora il pannello e' libero
        const int64_t p_c = esp_timer_get_time();
#endif
        rb_render();                    // ⭐ si disegna AL VBLANK, come MAME
#if RB_PROF
        const int64_t p_d = esp_timer_get_time();
#endif
        rb_scale();
        rb_flush();
#if RB_PROF
        const int64_t p_e = esp_timer_get_time();
#endif
        rb_run_vblank();                // i cicli del vblank, DOPO il disegno
#if RB_PROF
        const int64_t p_f = esp_timer_get_time();
        rb_perf_tick((uint32_t)((p_b - p_a) + (p_f - p_e)),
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

void rbisland_start(void)
{
    xTaskCreatePinnedToCore(rb_task, "rbisland", 16384, nullptr, 5, nullptr, 1);
}

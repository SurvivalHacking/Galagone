// ============================================================================
// cabal.cpp — CABAL (TAD Corporation, 1988), set `cabal` (World, Joystick).
// Voce del menu GIOCHI ARCADE. ROM dalla SD (/sdcard/cabal/), schermo
// ORIZZONTALE (MAME ROT0): il pannello NON si gira.
//
// HARDWARE (MAME src/mame/seibu/cabal.cpp, letto per intero, non riassunto):
//   68000 @ 10 MHz (20 MHz / 2), IRQ 1 di livello a ogni vblank
//   Z80A @ 3,579545 MHz con i primi 8 KB CIFRATI dal custom SEI80BU
//   YM2151 @ 3,579545 MHz  +  DUE MSM5205 @ 375 kHz (12 MHz/32), prescaler
//     S48_4B -> 7812,5 Hz, alimentati dai due "Seibu ADPCM"
//   video 256x224 (schermo 256x256, visibile da y=16), 59,60 Hz
//   palette xBGR444, 1024 colori
//
// ⭐⭐ QUESTO PORTING E' CORTO PERCHE' IL SONORO E' GIA' SCRITTO: il modulo
// Seibu (i due latch da 2 byte, RST10/RST18, le porte 0x4000-0x401b, il gettone
// letto dal Z80) e' lo STESSO di TOKI e RAIDEN, che su questa console girano.
// Il blocco qui sotto e' trascritto da toki.cpp — copiato e NON condiviso di
// proposito: quei due sono chiusi e collaudati, e non si toccano per far posto
// a un gioco nuovo (stessa scelta con cui toki.cpp aveva copiato da raiden.cpp).
//
// ⛔⛔ LE QUATTRO DIFFERENZE DA TOKI, prese dalla fonte e non dedotte:
//   1. **Chip FM diverso: YM2151**, non YM3812. Qui c'e' gia' `ym2151.c`
//      (ghouls/shinobi/outrun) e in quel core la callback di IRQ e' commentata
//      via: l'interrupt del timer si legge dal REGISTRO DI STATO, esattamente
//      come fa ghouls.cpp. E' un IRQ di LIVELLO — il gestore lo abbassa
//      azzerando i flag dal registro 0x14 ([[feedback_irq_di_livello_non_si_scarta]]).
//   2. **Campioni ADPCM, non OKI6295**: due MSM5205 alimentati dai due "Seibu
//      ADPCM", che sono poco piu' di un puntatore e un contatore dentro la ROM
//      (seibusound.cpp: adr_w / ctl_w / msm_int, quaranta righe in tutto).
//   3. **Niente banco sul Z80**: 8 KB cifrati a 0x0000 + 32 KB in chiaro a
//      0x8000, e basta. In Toki c'era il banco commutabile da 0x4007.
//   4. ⭐ **NIENTE SCROLL E NIENTE EFFETTI RASTER.** Il fondale e' UNA tilemap
//      16x16 di tile da 16x16 che copre lo schermo, disegnata OPACA, e non ha
//      registri di scorrimento. Quindi qui si disegna a FINE QUADRO (come
//      shinobi.cpp e strider.cpp), non una riga per fetta come su Toki: quella
//      forma li' serviva agli scroll che il gioco cambia a meta' schermo.
//
// ⭐ La decifratura del Z80 (SEI80BU), il rimescolamento delle linee di dato
// delle due ROM dei campioni e la decodifica della grafica NON stanno qui: le
// fa UNA VOLTA romconv_cabal.py, che scrive su SD dati gia' pronti.
//
// COMANDI (versione JOYSTICK, tre tasti — MAME `cabalj`):
//   joystick = mira/movimento · A = spara · B = granata · 3° tasto = schivata
//   START = start 1 giocatore (tenuto 3 s = torna al menu) · COIN = gettone
// ============================================================================
#pragma GCC optimize("O2")

#include <Arduino.h>
#include "lingua.h"   // TR(): scritta di caricamento in italiano / inglese
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_cache.h"
#if __has_include("driver/ppa.h")
  #include "driver/ppa.h"
  #define CB_HAS_PPA 1
#else
  #define CB_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "sd_rom.h"
#include "input_bt.h"
#include "font8x8.h"
#include "audio_pce.h"
#include "cpus/z80/Z80.h"
#include "z80_bus.h"
#include "cabal.h"

// YM2151. ⚠️ mamedef.h PRIMA: e' li' che stanno INT16 e stream_sample_t, da cui
// dipende il typedef SAMP di ym2151.h (stessa trappola gia' pagata su ghouls).
extern "C" {
#include "mamedef.h"
#include "ym2151.h"
}

// Musashi
extern "C" {
#include "cpus/m68k/m68k.h"
#include "cpus/m68k/m68kops.h"
}
#include "m68k_bus.h"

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
// Il quadro e' ORIZZONTALE 256x224: lo schermo e' 256x256 e la finestra
// visibile parte da y=16 — MAME: `set_size(256,256)` +
// `set_visarea(0*8, 32*8-1, 2*8, 30*8-1)`. E' per questo che tutte le funzioni
// di disegno fanno "- 16" sulla y.
#define CB_W 256
#define CB_H 224
// ⭐ NIENTE ROTAZIONE: Cabal e' ROT0, il monitor sta come sta. Il PPA fa solo
// la scala. Le misure sono le piu' grandi possibili col rapporto 4:3 ESATTO e
// entrambi i fattori multipli di 1/16 (il passo del PPA):
//     784 = 256 * 49/16      588 = 224 * 42/16
// La misura successiva sforerebbe i 600 px del pannello.
// ⚠️ Sono le stesse di TOKI perche' il quadro e' lo stesso, non «perche' e' un
// altro orizzontale»: il conto e' rifatto sopra ([[feedback_costante_del_primo_caso]]).
#define CB_ROT_PPA PPA_SRM_ROTATION_ANGLE_0
#define GW    784
#define GH    588
#define CB_OX ((LCD_H_RES - GW) / 2)     // 120
#define CB_OY ((LCD_V_RES - GH) / 2)     // 6

// PACING: 59,60 fps ("verified on PCB" nel driver: `set_refresh_hz(59.60)`)
#define FRAME_US     16778
#define M68K_HZ      10000000
#define CYC_FRAME    (M68K_HZ * 100 / 5960)      // 167.785 cicli per quadro
// Fette per quadro. ⭐ Qui NON servono a disegnare (niente effetti raster, vedi
// la nota 4 in testa al file): servono solo a spezzare il quadro perche' i
// comandi al sonoro arrivino distribuiti nel tempo invece che tutti insieme.
#define INTERLEAVE   64

// ============================================================ overlay prestazioni
// ⭐⭐ A 1 per UN flash quando si vuole sapere se il gioco ha margine: le sette
// righe dicono FPS, CARICO, PICCO, e la ripartizione fra emulazione, disegno e
// scala. E' uno strumento PERMANENTE dietro un `#define`, non un flash
// diagnostico ([[feedback_fps_a_passo_fisso_sono_ciechi]] ·
// [[feedback_una_modifica_per_flash]] · [[ricetta_ottimizzare_fps_cabinatone]]).
// ⛔ A differenza di TOKI, qui CPU e DISEGNO SONO SEPARABILI: `cb_run_frame()`
// fa solo il 68000 e `cb_render()` disegna dopo. Percio' le voci sono due,
// **EMU** e **REN**, e non una sola — se un giorno servisse ottimizzare, il
// referto dice gia' da che parte guardare.
#define CB_PROF 0
#if CB_PROF
// Blocchi audio prodotti, contati DAL TASK AUDIO (core 0) e letti dal ciclo di
// emulazione (core 1): `volatile` perche' attraversa i due core
// ([[feedback_task_audio_indietro_watchdog]]).
static volatile uint32_t cb_aud_blocchi = 0;
// campionata UNA volta all'avvio: `heap_caps_get_free_size` e' costosa
// ([[feedback_no_costly_calls_in_render]]).
static uint32_t cb_lib_kb = 0;
static void cb_text_direct(int x, int y, const char *s, uint16_t fg, int SC);
#endif

// ------------------------------------------------------------------- memoria
// La mappa del 68000, da `cabal_state::main_map`:
//   0x00000-0x3ffff  ROM
//   0x40000-0x437ff  RAM        \
//   0x43800-0x43fff  sprite RAM  > un blocco solo da 64 KB
//   0x44000-0x4ffff  RAM        /
//   0x60000-0x607ff  VRAM del testo (32x32 tile da 8x8)
//   0x80000-0x801ff  VRAM del fondale (16x16 tile da 16x16)
//   0x80200-0x803ff  RAM (secondo piano mai usato: sta nel driver, si porta)
//   0xa0000/0xa0008/0xa0010  DIP, joystick, pulsanti
//   0xc0040 watchdog (ignorato) · 0xc0081 flip schermo
//   0xe0000-0xe07ff  palette (1024 colori xBGR444)
//   0xe8000-0xe800d  modulo sonoro Seibu (SOLO i byte dispari, umask16 0x00ff)
#define ROM_SIZE     0x40000
#define RAM_SIZE     0x10000
#define SPRRAM_OFF   0x03800      // dentro `ram`
#define SPRRAM_SIZE  0x00800
#define TXTRAM_SIZE  0x00800
#define BGRAM_SIZE   0x00400      // 0x80000-0x803ff: 0x200 usati + 0x200 di RAM
#define PALRAM_SIZE  0x00800
#define PAL_N        0x400        // 1024 colori
#define SND_SIZE     0x10000      // Z80: 8 KB cifrati + 32 KB in chiaro
#define SNDOP_SIZE   0x02000      // opcode decifrati: SOLO i primi 8 KB
#define ADPCM_SIZE   0x10000      // una ciascuno per i due MSM5205
#define CHARS_SIZE   0x10000      // 1024 caratteri 8x8, 1 byte/pixel
#define BG_SIZE      0x100000     // 4096 tile 16x16, 1 byte/pixel
#define SPR_SIZE     0x100000     // 4096 sprite 16x16, 1 byte/pixel

// tabelle di Musashi: 256 KB + 320 KB, in PSRAM (vedi m68kops.c)
#define M68K_JUMP_SIZE   (0x10000 * sizeof(void *))
#define M68K_CYC_SIZE    (5 * 0x10000)

static uint8_t  *prg = nullptr;          // ROM 68000            256 KB PSRAM
static uint8_t  *ram = nullptr;          // work RAM + sprite     64 KB INTERNA
static uint8_t  *txtram = nullptr, *bgram = nullptr, *palram = nullptr;
static uint16_t *pal565 = nullptr;
static uint8_t  *gfx_chars = nullptr, *gfx_bg = nullptr, *gfx_spr = nullptr;
static uint8_t  *snd_rom = nullptr, *snd_op = nullptr;
static uint8_t  *adpcm_rom[2] = { nullptr, nullptr };
static void     *m68k_jump = nullptr, *m68k_cyc = nullptr;

// ---------------------------------------------------------- ingressi e DIP
// ⚠️ Tutti ATTIVI BASSI: si parte da 0xFFFF e si AZZERA il bit premuto.
static uint16_t in_inputs = 0xFFFF;      // 0xa0010: pulsanti e START
static uint16_t in_joy    = 0xFFFF;      // 0xa0008: le due leve
// DIP di fabbrica, sommate una per una dai valori di default di INPUT_PORTS:
//   0x000F 1 gettone/1 credito · 0x0010 Coin Mode 1 · 0x0020 Invert Buttons Off
//   0x0040 Flip Screen Off     · 0x0080 Trackball "Small" (qui inerte)
//   0x0300 3 vite · 0x0C00 bonus 150k/650k/500k+ · 0x2000 difficolta' Normale
//   0x4000 (lasciata vuota nel manuale) · 0x8000 Demo Sounds On
static uint16_t dsw = 0xEFFF;
// ⚠️ Scritto dal gioco a 0xc0081 copiandoci il bit di DIP «Flip Screen», che
// nella tavola qui sopra e' **OFF**: percio' resta sempre 0 e il ribaltamento
// NON e' implementato. Se un giorno si volesse la DIP di ribaltamento, questo
// flag e' il punto da cui partire — e vanno ribaltati fondale, testo E sprite
// insieme (`flipscreen_w` + il ramo `if (flip_screen())` di draw_sprites).
static bool flipscreen = false;

// video
static uint16_t *fb = nullptr, *gamebuf = nullptr;
static size_t    fb_sz = 0, gb_sz = 0;
static bool      fb_interno = false;
static void     *panel_fb = nullptr;
#if CB_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
static bool ppa_ok = false;
// ⚡⚡ PPA NON BLOCCANTE, trascritto da toki.cpp dove e' MISURATO sul cabinato
// (SCA da 6,0 ms a ~0): il core 1 non resta fermo ad aspettare un acceleratore
// hardware, e nell'attesa ci sta il quadro dopo. Stessa cura di SHINOBI (6,6 ms),
// RAIDEN (5,2) e STRIDER (7,4).
// ⚠️ Il prezzo e' una regola di sequenza: finche' il PPA non ha finito, `fb`
// NON si tocca (lo sta LEGGENDO) e nemmeno la banda del pannello.
// ⭐ QUI l'attesa sta fra `cb_run_frame()` e `cb_render()`, come su STRIDER e
// NON come su TOKI: li' `tk_run_frame()` disegnava gia' dentro `fb` una riga
// per fetta, qui il 68000 non tocca `fb` affatto. La forma della cura si ADATTA
// al punto in cui la si innesta ([[feedback_ottimizzare_contando_accessi]] caso 8).
static SemaphoreHandle_t ppa_fatto = nullptr;
static volatile bool     ppa_in_corso = false;
static bool              ppa_async = false;   // spento se la registrazione fallisce

// gira in contesto di INTERRUZIONE: solo la Give, niente altro.
static bool IRAM_ATTR cb_ppa_done(ppa_client_handle_t c, ppa_event_data_t *d, void *ud)
{
    (void)c; (void)d;
    BaseType_t sveglia = pdFALSE;
    xSemaphoreGiveFromISR((SemaphoreHandle_t)ud, &sveglia);
    return sveglia == pdTRUE;
}

// Aspetta che il PPA abbia finito. Da chiamare PRIMA di riscrivere `fb` o il
// pannello. Se il PPA e' rimasto bloccante non fa niente.
static void cb_ppa_attendi(void)
{
    if (!ppa_in_corso) return;
    // ⚠️ Timeout di sicurezza: un semaforo che non arriva non deve poter
    // piantare il gioco per sempre — al massimo si perde un quadro.
    xSemaphoreTake(ppa_fatto, pdMS_TO_TICKS(100));
    ppa_in_corso = false;
}
#else
static inline void cb_ppa_attendi(void) {}
#endif
static bool ppa_direct = false;

// stack del task audio, PRENOTATO prima del framebuffer (vedi cb_task)
#define CB_AUD_STACK 8192
static StaticTask_t  cb_aud_tcb;
static StackType_t  *cb_aud_stack = nullptr;

// ============================================================ palette
// `PALETTE(config, m_palette).set_format(palette_device::xBGR_444, 1024)`:
// 4 bit per canale, R nei bit 0-3, G nei 4-7, B negli 8-11, replicati a 8 bit.
// ⚠️ La palette la scrive il 68000, quindi la word e' BIG-ENDIAN in memoria.
static inline uint16_t cabal_rgb565(uint16_t p)
{
    const unsigned r = (p >> 0) & 0x0f;
    const unsigned g = (p >> 4) & 0x0f;
    const unsigned b = (p >> 8) & 0x0f;
    const unsigned R = r * 16 + r, G = g * 16 + g, B = b * 16 + b;
    return (uint16_t)(((R & 0xF8) << 8) | ((G & 0xFC) << 3) | (B >> 3));
}

// ⚡ conversione IN SCRITTURA: poche decine di scritture per quadro contro
// ~120.000 pixel disegnati ([[feedback_ottimizzare_contando_accessi]]).
static inline void pal_touch(uint32_t e)          // e = indice di COLORE
{
    if (!pal565 || e >= PAL_N) return;
    pal565[e] = cabal_rgb565((uint16_t)((palram[e * 2] << 8) | palram[e * 2 + 1]));
}

static void pal_rebuild(void)
{
    for (uint32_t e = 0; e < PAL_N; e++) pal_touch(e);
}

// ============================================================ disegno
// Trascrizione di get_back_tile_info / get_text_tile_info / draw_sprites /
// screen_update di cabal.cpp. Differenza di forma una sola: qui si scrive
// direttamente in RGB565 leggendo la LUT invece di riempire un buffer di indici
// e convertirlo dopo. Il risultato per pixel e' identico.
//
// ⭐⭐ LE TRE BASI DI PALETTE VENGONO DA GFXDECODE, NON DA UN'IPOTESI:
//   GFXDECODE_ENTRY("chars",  0, text_layout,   **0**,     1024/4)  -> 4 colori
//   GFXDECODE_ENTRY("tiles",  0, tile_layout,   **32*16**, 16)      -> 16 colori
//   GFXDECODE_ENTRY("sprites",0, sprite_layout, **16*16**, 16)      -> 16 colori
// cioe' testo a 0, SPRITE a 256 e FONDALE a 512. ⚠️ Sprite e fondale sono
// INVERTITI rispetto all'ordine in cui si disegnano: l'ordine della GFXDECODE
// non e' l'ordine dei piani.
#define PAL_TXT   0
#define PAL_SPR   (16 * 16)
#define PAL_BG    (32 * 16)
#define TRASP_SPR 0x0f            // transpen degli sprite
#define TRASP_TXT 0x03            // set_transparent_pen(3) del piano di testo

static inline uint16_t vram_w(const uint8_t *v, int offs)   // word big-endian
{
    return (uint16_t)((v[offs * 2] << 8) | v[offs * 2 + 1]);
}

// --- fondale: 16x16 tile da 16x16, OPACO (TILEMAP_DRAW_OPAQUE) ---------------
// Copre esattamente lo schermo 256x256, quindi riempie tutto `fb` da solo: non
// serve nessuna pulizia prima.
static void cb_draw_bg(void)
{
    for (int idx = 0; idx < 256; idx++) {
        const uint16_t w = vram_w(bgram, idx);
        const uint8_t *src = gfx_bg + ((size_t)(w & 0xfff) << 8);
        const int palbase = PAL_BG + (((w >> 12) & 0x0f) << 4);
        const int sx = (idx & 15) << 4;                 // 0..240: mai fuori
        const int sy = ((idx >> 4) << 4) - 16;          // -16..224
        for (int y = 0; y < 16; y++) {
            const int dy = sy + y;
            if (dy < 0 || dy >= CB_H) continue;
            const uint8_t *row = src + y * 16;
            uint16_t *dst = fb + (size_t)dy * CB_W + sx;
            for (int x = 0; x < 16; x++) dst[x] = pal565[palbase + row[x]];
        }
    }
}

// --- sprite: 16x16 con trasparenza e ribaltamento orizzontale ---------------
// ⚠️ `flipy` in cabal.cpp e' SEMPRE 0 (lo diventa solo col flip schermo, che
// qui non c'e'): non si emula un ribaltamento che il gioco non chiede mai.
static void draw16_spr(uint32_t code, int sx, int sy, bool flipx, int palbase)
{
    const uint8_t *src = gfx_spr + ((size_t)(code & 0xfff) << 8);
    for (int y = 0; y < 16; y++) {
        const int dy = sy + y;
        if (dy < 0 || dy >= CB_H) continue;
        const uint8_t *row = src + y * 16;
        uint16_t *dst = fb + (size_t)dy * CB_W;
        for (int x = 0; x < 16; x++) {
            const int dx = sx + x;
            if (dx < 0 || dx >= CB_W) continue;
            const uint8_t px = row[flipx ? (15 - x) : x];
            if (px == TRASP_SPR) continue;
            dst[dx] = pal565[(palbase + px) & (PAL_N - 1)];
        }
    }
}

// draw_sprites() di cabal.cpp. Il formato, dal commento del driver:
//   +0   -------E YYYYYYYY     E = abilitato, Y = coordinata verticale
//   +1   ----BBTT TTTTTTTT     T = numero del tile
//   +2   -CCCCF-X XXXXXXXX     C = banco colore, F = flip X, X = orizzontale
// ⚠️ Si legge la sprite RAM VIVA, non un buffer latchato: cabal NON ha il
// BUFFERED_SPRITERAM16 che invece ha Toki. Trascritto, non uniformato.
static void cb_draw_sprites(void)
{
    const uint8_t *spr = ram + SPRRAM_OFF;
    for (int offs = (SPRRAM_SIZE / 2) - 4; offs >= 0; offs -= 4) {
        const uint16_t d0 = vram_w(spr, offs + 0);
        if (!(d0 & 0x100)) continue;                    // sprite spento
        const uint16_t d1 = vram_w(spr, offs + 1);
        const uint16_t d2 = vram_w(spr, offs + 2);

        const uint32_t code  = d1 & 0x0fff;
        const int      color = (d2 & 0x7800) >> 11;
        const int      sy    = d0 & 0x00ff;
        int            sx    = d2 & 0x01ff;
        const bool     flipx = (d2 & 0x0400) != 0;
        if (sx > 256) sx -= 512;                        // ⚠️ `> 256`, non `>=`

        draw16_spr(code, sx, sy - 16, flipx, PAL_SPR + color * 16);
    }
}

// --- piano di testo: 32x32 tile da 8x8 a 2 bit, pen 3 trasparente -----------
static void cb_draw_text(void)
{
    for (int idx = 0; idx < 0x400; idx++) {
        const uint16_t w = vram_w(txtram, idx);
        const uint32_t code = w & 0x3ff;
        // ⚠️ `color = (tile >> 10)` PRIMA della maschera, come nel driver: su
        // una word da 16 bit fa 0..63, e la granularita' e' 4 (il layout ha 2
        // piani di bit), quindi l'indice massimo e' 63*4+3 = 255.
        const int palbase = PAL_TXT + ((w >> 10) << 2);
        const int sx = (idx & 31) << 3;
        const int sy = ((idx >> 5) << 3) - 16;
        const uint8_t *src = gfx_chars + ((size_t)code << 6);
        for (int y = 0; y < 8; y++) {
            const int dy = sy + y;
            if (dy < 0 || dy >= CB_H) continue;
            const uint8_t *row = src + y * 8;
            uint16_t *dst = fb + (size_t)dy * CB_W + sx;
            for (int x = 0; x < 8; x++) {
                const uint8_t px = row[x];
                if (px == TRASP_TXT) continue;
                dst[x] = pal565[(palbase + px) & (PAL_N - 1)];
            }
        }
    }
}

// Barra verde del volume (COIN tenuto = modalita' volume, vedi input_bt).
// ⚠️ NON DEVE LAMPEGGIARE, ed e' garantito dal PUNTO in cui si disegna: dentro
// `fb`, alla risoluzione nativa, come ULTIMA cosa del quadro. Cosi' passa dal
// PPA insieme al gioco e non esiste un quadro in cui il gioco c'e' e la barra
// no ([[feedback_vol_bar_no_flicker]]).
// Misure: 200x9 a y=4, centrata — le stesse di toki.cpp, blktiger.cpp e
// boblbobl.cpp, cioe' gli altri giochi col quadro largo 256 e il monitor DRITTO
// ([[feedback_barra_volume_player_autonomi]] corollario: il criterio e' come sta
// il monitor, non la risoluzione).
static void cb_draw_vol_bar(void)
{
    if (!bt_vol_mode()) return;
    const int BW = 200, BH = 9, BX = (CB_W - BW) / 2, BY = 4;
    const int vfill = BW * bt_vol_pct() / 100;
    for (int y = 0; y < BH; y++) {
        uint16_t *row = fb + (size_t)(BY + y) * CB_W + BX;
        for (int x = 0; x < BW; x++) {
            const bool bordo = (y < 1 || y >= BH - 1 || x < 1 || x >= BW - 1);
            row[x] = bordo ? 0xFFFF : (x < vfill ? 0x07E0 : 0x2104);
        }
    }
}

// screen_update(): fondale OPACO, poi sprite, poi testo.
static void cb_render(void)
{
    cb_draw_bg();
    cb_draw_sprites();
    cb_draw_text();
    cb_draw_vol_bar();          // sopra a tutto, ultima cosa dentro fb
}

// ============================================================ modulo sonoro Seibu
// seibusound.cpp di MAME / seibusnd.cpp di FBNeo, trascritto da toki.cpp.
// Il 68000 parla col Z80 attraverso due latch da 2 byte e due linee di
// interrupt (RST10 dal timer del YM2151, RST18 dal comando).
// ⚠️ ATTRAVERSA I DUE CORE: il Z80 e i chip stanno sul task audio (core 0), il
// 68000 sul task di emulazione (core 1). Lo scambio e' fatto di byte e di
// CONTATORI `volatile`: chi consuma confronta il contatore con la sua copia,
// cosi' non serve nessun lock e non si perde un comando.
static volatile uint8_t  main2sub[2] = { 0, 0 };
static volatile uint8_t  sub2main[2] = { 0, 0 };
static volatile uint8_t  main2sub_pending = 0, sub2main_pending = 0;
static volatile uint32_t rst18_req = 0;
static volatile uint8_t  seibu_coin = 0;

// ⛔⛔ IL GETTONE E' UN IMPULSO BREVE, MISURATO SULL'OROLOGIO DEL Z80.
// In MAME la porta e' `PORT_BIT(0x01, IP_ACTIVE_HIGH, IPT_COIN1) PORT_IMPULSE(4)`
// e il driver sonoro Seibu segnala «COIN ERROR WAS DETECTED!!» se la linea resta
// attiva troppo a lungo. Contare l'impulso in QUADRI non basta: le letture le fa
// il Z80, che gira sul task audio ed e' scandito dall'I2S, cioe' dal tempo reale
// — se il video rallenta, quattro quadri durano molto piu' di 67 ms. Percio' la
// durata la conta il task audio, in CAMPIONI. Lezione pagata con due flash su
// Raiden. 👉 Un impulso si misura sull'orologio di CHI LO CONSUMA.
// ⚠️ non si usa AUD_RATE perche' e' definito piu' avanti: 32000 e' il clock I2S.
#define COIN_PULSE_SAMPLES (32000 * 4 / 60)           // 4 quadri = 67 ms
static volatile uint32_t coin_req = 0;
static bool     coin_prec = false;
static int32_t  coin_hold = 0;

static void cb_coin_tick(bool premuto)
{
    if (premuto && !coin_prec) coin_req++;      // solo sul FRONTE di salita
    coin_prec = premuto;
}

// seibu_sound_device::main_r / main_w, con `offset` gia' diviso per 2.
static uint8_t seibu_main_read(uint32_t offset)
{
    switch (offset & 7) {
    case 2: case 3: return sub2main[(offset & 7) - 2];
    case 5:         return main2sub_pending ? 1 : 0;
    default:        return 0xff;
    }
}

static void seibu_main_write(uint32_t offset, uint8_t data)
{
    switch (offset & 7) {
    case 0: case 1: main2sub[offset & 1] = data;                break;
    case 4:         rst18_req++;                                break;   // RST18_ASSERT
    case 2: case 6: sub2main_pending = 0; main2sub_pending = 1; break;
    default: break;
    }
}

// ============================================================ bus del 68000
static inline uint32_t cb_rd8(uint32_t a)
{
    a &= 0xFFFFFF;
    if (a < ROM_SIZE)                      return prg[a];
    if (a >= 0x040000 && a < 0x050000)     return ram[a - 0x040000];
    if (a >= 0x060000 && a < 0x060800)     return txtram[a - 0x060000];
    if (a >= 0x080000 && a < 0x080400)     return bgram[a - 0x080000];
    if (a >= 0x0E0000 && a < 0x0E0800)     return palram[a - 0x0E0000];
    // ⚠️ `umask16(0x00ff)`: il modulo Seibu sta sul byte BASSO della word, cioe'
    // agli indirizzi DISPARI. Rispondere anche sui pari raddoppierebbe l'effetto
    // di ogni accesso a word — e l'offset 4 fa scattare un RST18.
    if (a >= 0x0E8000 && a <= 0x0E800D)
        return (a & 1) ? seibu_main_read((a & 0x0F) >> 1) : 0xFF;
    switch (a) {
    case 0x0A0000: return (uint8_t)(dsw >> 8);         // DSW (word)
    case 0x0A0001: return (uint8_t)dsw;
    case 0x0A0008: return (uint8_t)(in_joy >> 8);      // IN2: le due leve
    case 0x0A0009: return (uint8_t)in_joy;
    case 0x0A0010: return (uint8_t)(in_inputs >> 8);   // INPUTS: pulsanti/START
    case 0x0A0011: return (uint8_t)in_inputs;
    }
    return 0xFF;
}

static void cb_wr8(uint32_t a, uint8_t v)
{
    a &= 0xFFFFFF;
    if (a >= 0x040000 && a < 0x050000) { ram[a - 0x040000] = v; return; }
    if (a >= 0x060000 && a < 0x060800) { txtram[a - 0x060000] = v; return; }
    if (a >= 0x080000 && a < 0x080400) { bgram[a - 0x080000] = v; return; }
    if (a >= 0x0E0000 && a < 0x0E0800) {
        palram[a - 0x0E0000] = v; pal_touch((a - 0x0E0000) >> 1); return;
    }
    if (a >= 0x0E8000 && a <= 0x0E800D) {
        if (a & 1) seibu_main_write((a & 0x0F) >> 1, v);
        return;
    }
    if (a == 0x0C0081) { flipscreen = (v & 0x20) != 0; return; }
    // 0xc0040 = watchdog, dichiarato `nopw()` nel driver: niente da fare.
}

// ⚡ Le letture a 16 bit sono le piu' frequenti (il 68000 preleva le istruzioni
// a word): ROM e RAM si servono senza passare dai confronti byte per byte.
static unsigned int cb_r8 (unsigned int a) { return cb_rd8(a); }
static unsigned int cb_r16(unsigned int a)
{
    const uint32_t m = a & 0xFFFFFF;
    if (m + 1 < ROM_SIZE)                    return (prg[m] << 8) | prg[m + 1];
    if (m >= 0x040000 && m + 1 < 0x050000)   { const uint32_t o = m - 0x040000; return (ram[o] << 8) | ram[o + 1]; }
    return (cb_rd8(a) << 8) | cb_rd8(a + 1);
}
static unsigned int cb_r32(unsigned int a) { return (cb_r16(a) << 16) | cb_r16(a + 2); }
static void cb_w8 (unsigned int a, unsigned int v) { cb_wr8(a, (uint8_t)v); }
static void cb_w16(unsigned int a, unsigned int v) { cb_wr8(a, (uint8_t)(v >> 8)); cb_wr8(a + 1, (uint8_t)v); }
static void cb_w32(unsigned int a, unsigned int v) { cb_w16(a, v >> 16); cb_w16(a + 2, v); }

// ⛔⛔ L'ACK DEVE ABBASSARE LA LINEA. MAME dichiara l'interrupt di vblank come
// `irq1_line_hold`: **_hold = tenuta alta finche' non viene SERVITA**, e a quel
// punto si cancella. Restituendo solo l'autovettore senza azzerare il livello,
// il 68000 rientra nel gestore all'infinito: il gioco non avanza di un passo e
// il suo gestore continua a mandare comandi al sonoro (su Toki il sintomo era
// schermo vuoto + 1000 comandi/s invece di 60).
static int cb_int_ack(int level)
{
    (void)level;
    m68k_set_irq(0);
    return M68K_INT_ACK_AUTOVECTOR;
}

static const M68kBus CB_BUS = { cb_r8, cb_r16, cb_r32, cb_w8, cb_w16, cb_w32,
                                cb_int_ack, nullptr, nullptr, nullptr };

// ============================================================ MSM5205 + Seibu ADPCM
// Due catene identiche. Il "Seibu ADPCM" (seibusound.cpp) non e' un chip: e' un
// puntatore, un fine e un mezzo-byte dentro la ROM dei campioni, che a ogni VCK
// del MSM5205 gli passa un nibble. Il MSM5205 fa il resto.
#define AUD_RATE     PCE_SAMPLERATE   // 32000, clock dell'I2S/ES8311
#define MSM_CLOCK    375000           // 12 MHz / 32, "verified on PCB"
#define MSM_PRESCALER 48              // S48_4B -> 375000/48 = 7812,5 Hz
// ⭐ Il passo in virgola fissa 16.16 viene ESATTO: 7812,5/32000*65536 = 16000
// tondi. Nessuna deriva, nessun caso particolare ai bordi dei blocchi.
#define MSM_STEP_FP  ((uint32_t)(((uint64_t)MSM_CLOCK << 16) / (MSM_PRESCALER * (uint64_t)AUD_RATE)))

// ⭐ La tavola dei passi del MSM5205 e' `floor(16 * 1.1^step)` per step 0..48
// (msm5205.cpp, compute_tables). E' la STESSA sequenza della tavola OKI gia'
// usata in toki.cpp e raiden.cpp — verificato agli estremi: 16 e 1552.
static const int16_t MSM_STEPVAL[49] = {
      16,   17,   19,   21,   23,   25,   28,   31,   34,   37,   41,   45,
      50,   55,   60,   66,   73,   80,   88,   97,  107,  118,  130,  143,
     157,  173,  190,  209,  230,  253,  279,  307,  337,  371,  408,  449,
     494,  544,  598,  658,  724,  796,  876,  963, 1060, 1166, 1282, 1411,
    1552
};
static const int8_t MSM_INDEX_SHIFT[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };

struct SeibuAdpcm {
    uint32_t current, end;
    int      nibble;      // 4 = mezzo-byte ALTO, 0 = basso
    bool     playing;
    int      signalv;     // MSM5205: 12 bit interni, -2048..2047
    int      step;
};
static SeibuAdpcm adpcm[2];
static uint32_t   adpcm_acc = 0;

static void adpcm_reset(void)
{
    memset(adpcm, 0, sizeof(adpcm));
    adpcm_acc = 0;
}

// seibu_adpcm_device::adr_w — offset 0 = inizio (e riparte dal mezzo-byte ALTO),
// offset 1 = fine. Le due sono in unita' da 256 byte (`data << 8`).
static void adpcm_adr_w(int ch, int offset, uint8_t data)
{
    if (offset) adpcm[ch].end = (uint32_t)data << 8;
    else      { adpcm[ch].current = (uint32_t)data << 8; adpcm[ch].nibble = 4; }
}

// seibu_adpcm_device::ctl_w — «la sequenza e' 00 02 01 ogni volta».
static void adpcm_ctl_w(int ch, uint8_t data)
{
    if (data == 0)      adpcm[ch].playing = false;   // msm->reset_w(1)
    else if (data == 1) adpcm[ch].playing = true;    // msm->reset_w(0)
    // data == 2: non fa niente, ed e' nella sequenza.
}

// Un colpo di VCK: il Seibu ADPCM sfila un nibble, il MSM5205 lo decodifica.
// ⚠️ Col reset alzato (cioe' fermo) il MSM5205 azzera segnale E passo: e' quello
// che fa `update_adpcm` nel ramo `if (m_reset)`, non un semplice «non suona».
static inline void adpcm_tick(void)
{
    for (int c = 0; c < 2; c++) {
        SeibuAdpcm &a = adpcm[c];
        if (!a.playing || !adpcm_rom[c]) { a.signalv = 0; a.step = 0; continue; }

        const int nib = (adpcm_rom[c][a.current & (ADPCM_SIZE - 1)] >> a.nibble) & 0x0f;

        // msm5205_device::compute_tables(): il nibble e' {segno, b1, b2, b3} e
        // il delta vale stepval*b1 + stepval/2*b2 + stepval/4*b3 + stepval/8.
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

        a.nibble ^= 4;
        if (a.nibble == 4) {
            a.current++;
            if (a.current >= a.end) a.playing = false;   // msm->reset_w(1)
        }
    }
}

// ============================================================ YM2151 + Z80
#define YM_CLOCK   3579545            // 14,318181 MHz / 4, "verified on PCB"
#define SND_CPU_HZ 3579545
#define AUD_CHUNK  32
#define SNDRAM_SIZE 0x800             // 0x2000-0x27ff

// ⭐ I livelli sono quelli del driver — YM2151 a **0.80**, ciascun MSM5205 a
// **0.40** — moltiplicati per il 3/4 con cui ghouls.cpp aveva tarato questo
// altoparlante. Il segnale del MSM5205 e' a 12 bit (+-2048) e in MAME esce
// diviso 4096, cioe' vale 8 volte tanto in unita' da 16 bit: 8 * 0.40 * 0.75 =
// 2,4 = 12/5. Il YM2151: 0.80 * 0.75 = 0,60 = 3/5.
// ⚠️ Peggior caso sommato: 16852*3/5 + 2*2048*12/5 = 10111 + 9830 = 19941,
// cioe' -4,3 dBFS. **Non puo' clippare** (il picco del YM2151, 16852, e' quello
// misurato sull'harness di ghouls).
#define CB_YM_NUM   3
#define CB_YM_DEN   5
#define CB_AD_NUM  12
#define CB_AD_DEN   5

static Z80      sndcpu;
static uint8_t *sndram = nullptr;
static void    *ym = nullptr;
static uint8_t  ym_addr = 0;
static bool     audio_ok = false;
static int32_t *ym_l = nullptr, *ym_r = nullptr;
static int16_t *aud_out = nullptr;
static uint32_t aud_acc = 0, aud_respiro = 0;
static uint32_t aud_rst18_done = 0, aud_coin_done = 0;
static volatile uint32_t snd_reset_req = 0;
static uint32_t aud_reset_done = 0;

// strumenti di misura permanenti (contatori, letti da un harness offline)
static uint32_t cb_cmd_n = 0, cb_irq_n = 0, cb_ad_n = 0;

static uint8_t irq1 = 0xff, irq2 = 0xff;

// ⛔ Un IRQ di LIVELLO non si scarta: si TIENE alzato finche' non e' servito
// ([[feedback_irq_di_livello_non_si_scarta]]). `irq1` e' il RST10 del timer FM
// (vettore 0xd7), `irq2` il RST18 del comando (0xdf); il vettore consegnato e'
// il loro AND, che e' la forma di seibusnd.cpp.
static inline void seibu_irq_update(void)
{
    const uint8_t v = (uint8_t)(irq1 & irq2);
    sndcpu.IRequest = (v == 0xff) ? INT_NONE : v;
}

// ---- memoria e porte del Z80 (cabal_state::sound_map) -----------------------
// ⛔ NIENTE BANCO: 0x8000-0xFFFF e' ROM fissa. In Toki c'era `bankr` su 0x4007.
static uint8_t cb_z80_rd(uint16_t a)
{
    if (a >= 0x2000 && a < 0x2800) return sndram[a - 0x2000];
    if (a >= 0x4000 && a < 0x4020) {
        switch (a) {
        case 0x4008: case 0x4009: return ym ? (uint8_t)ym2151_read_status(ym) : 0;
        case 0x4010: return main2sub[0];
        case 0x4011: return main2sub[1];
        case 0x4012: return sub2main_pending ? 1 : 0;
        case 0x4013: return seibu_coin;
        }
        return 0;
    }
    return snd_rom ? snd_rom[a] : 0xFF;
}

// ⭐ Il SEI80BU cifra SOLO 0x0000-0x1FFF, e produce due flussi diversi dallo
// stesso byte: `sound_map` legge i DATI, `sound_decrypted_opcodes_map` gli
// OPCODE. Da 0x8000 in su la ROM e' in chiaro per tutti e due.
static uint8_t cb_z80_op(uint16_t a)
{
    if (a < 0x2000)                return snd_op ? snd_op[a] : 0xFF;
    if (a >= 0x2000 && a < 0x2800) return sndram[a - 0x2000];
    return snd_rom ? snd_rom[a] : 0xFF;
}

static void cb_z80_wr(uint16_t a, uint8_t v)
{
    if (a >= 0x2000 && a < 0x2800) { sndram[a - 0x2000] = v; return; }
    switch (a) {
    case 0x4001: irq1 = irq2 = 0xff; seibu_irq_update();  return;  // irq_clear_w
    case 0x4002: return;                                           // rst10_ack_w
    case 0x4003: irq2 = 0xff; seibu_irq_update();         return;  // rst18_ack_w
    case 0x4005: adpcm_adr_w(0, 0, v);                    return;
    case 0x4006: adpcm_adr_w(0, 1, v);                    return;
    case 0x4008: ym_addr = v;                             return;
    case 0x4009: if (ym) ym2151_write_reg(ym, ym_addr, v); return;
    case 0x4018: sub2main[0] = v;                         return;
    case 0x4019: sub2main[1] = v;                         return;
    case 0x401a: adpcm_ctl_w(0, v); cb_ad_n++;            return;
    case 0x401b: return;                                           // contagettoni
    case 0x6005: adpcm_adr_w(1, 0, v);                    return;
    case 0x6006: adpcm_adr_w(1, 1, v);                    return;
    case 0x601a: adpcm_ctl_w(1, v); cb_ad_n++;            return;
    }
}

static uint8_t cb_z80_in(uint16_t p) { (void)p; return 0xFF; }
static void    cb_z80_out(uint16_t p, uint8_t v) { (void)p; (void)v; }

static const Z80Bus cb_snd_bus = { cb_z80_rd, cb_z80_wr, cb_z80_in, cb_z80_out, cb_z80_op };

static void cb_audio_init(void)
{
    // ⚠️ i buffer del YM2151 sono a 32 BIT, non 16: in ym2151.h `SAMP` e'
    // `stream_sample_t` = INT32. Allocandoli a 16 bit, `ym2151_update_one`
    // scrive il doppio dei byte e sfonda l'heap (trappola gia' pagata su ghouls).
    ym_l    = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_INTERNAL);
    ym_r    = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_INTERNAL);
    aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!ym_l || !ym_r || !aud_out) return;

    if (!ym) ym = ym2151_init(YM_CLOCK, AUD_RATE);
    if (!ym) return;
    ym2151_reset_chip(ym);
    adpcm_reset();

    z80_bus_set(&cb_snd_bus);
    ResetZ80(&sndcpu);
    sndcpu.IRequest = INT_NONE;
    sndcpu.IAutoReset = 1;
    sndcpu.TrapBadOps = 0;

    // ⛔⛔ Senza questa riga non si sente niente E la write non blocca piu',
    // quindi il Z80 correrebbe a velocita' illimitata: su Raiden e' costata due
    // flash e tre sintomi diversi (muto, pochi fps, «COIN ERROR»).
    audio_pce_begin();
    audio_ok = true;
}

static void cb_audio_chunk(void)
{
    if (snd_reset_req != aud_reset_done) {
        aud_reset_done = snd_reset_req;
        ResetZ80(&sndcpu);
        sndcpu.IRequest = INT_NONE; sndcpu.IAutoReset = 1; sndcpu.TrapBadOps = 0;
        if (ym) ym2151_reset_chip(ym);
        adpcm_reset();
        irq1 = irq2 = 0xff;
        coin_hold = 0; seibu_coin = 0;
        aud_acc = 0;
    }

    // ⭐ L'impulso del gettone si conta QUI, in campioni: e' l'orologio del Z80
    // che lo legge. Contarlo in quadri di emulazione lo rende lungo a piacere
    // quando il video rallenta, e il driver Seibu lo scambia per una gettoniera
    // inceppata («COIN ERROR WAS DETECTED!!»). Lezione pagata su Raiden.
    if (coin_req != aud_coin_done) { aud_coin_done = coin_req; coin_hold = COIN_PULSE_SAMPLES; }
    if (coin_hold > 0) { seibu_coin = 0x01; coin_hold -= AUD_CHUNK; }
    else               { seibu_coin = 0x00; }

    for (int s = 0; s < AUD_CHUNK; s += 8) {
        // ⭐ Il RST10 e' l'IRQ del TIMER del YM2151. In questo core la callback
        // e' commentata via (ym2151.h:78), quindi si legge il REGISTRO DI STATO
        // come fa ghouls.cpp: bit 0 = Timer A, bit 1 = Timer B. E' un livello —
        // il gestore lo abbassa scrivendo il registro 0x14.
        irq1 = (ym && (ym2151_read_status(ym) & 0x03)) ? 0xd7 : 0xff;

        const uint32_t rq = rst18_req;
        if (rq != aud_rst18_done) { aud_rst18_done = rq; irq2 = 0xdf; cb_cmd_n++; }
        seibu_irq_update();

        if (sndcpu.IRequest != INT_NONE && (sndcpu.IFF & IFF_1)) {
            IntZ80(&sndcpu, sndcpu.IRequest);
            cb_irq_n++;
        }

        aud_acc += (uint32_t)(((uint64_t)SND_CPU_HZ << 16) / AUD_RATE) * 8;
        const int cyc = (int)(aud_acc >> 16);
        aud_acc &= 0xFFFF;
        ExecZ80(&sndcpu, cyc);
    }

    // ⚠️ DUE buffer distinti: il YM2151 e' STEREO e `ym2151_update_one` scrive
    // sia buffers[0] sia buffers[1].
    SAMP *bufs[2] = { (SAMP *)ym_l, (SAMP *)ym_r };
    ym2151_update_one(ym, bufs, AUD_CHUNK);

    for (int i = 0; i < AUD_CHUNK; i++) {
        // i due MSM5205 girano a 7812,5 Hz: qui si avanza col passo esatto
        adpcm_acc += MSM_STEP_FP;
        while (adpcm_acc >= 0x10000) { adpcm_acc -= 0x10000; adpcm_tick(); }
        const int32_t ad = (int32_t)(adpcm[0].signalv + adpcm[1].signalv)
                           * CB_AD_NUM / CB_AD_DEN;

        int32_t l = ym_l[i] * CB_YM_NUM / CB_YM_DEN + ad;
        int32_t r = ym_r[i] * CB_YM_NUM / CB_YM_DEN + ad;
        if (l >  32767) l =  32767; else if (l < -32768) l = -32768;
        if (r >  32767) r =  32767; else if (r < -32768) r = -32768;
        aud_out[i * 2]     = (int16_t)l;
        aud_out[i * 2 + 1] = (int16_t)r;
    }
    audio_pce_write(aud_out, AUD_CHUNK);
#if CB_PROF
    cb_aud_blocchi++;
#endif
    // rete di sicurezza: se il task audio va in ritardo la write smette di
    // bloccare e questo ciclo affamerebbe l'IDLE -> watchdog -> riavvio
    // ([[feedback_task_audio_indietro_watchdog]]).
    if ((++aud_respiro & 31) == 0) vTaskDelay(1);
}

static void cb_audio_task(void *arg)
{
    (void)arg;
    for (;;) {
        if (!audio_ok) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }
        cb_audio_chunk();
    }
}

// ============================================================ scala + blit
static void cb_scale(void)
{
#if CB_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};      // ⚠️ SEMPRE azzerata
        op.in.buffer          = fb;
        op.in.pic_w           = CB_W; op.in.pic_h   = CB_H;
        op.in.block_w         = CB_W; op.in.block_h = CB_H;
        op.in.block_offset_x  = 0;    op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? CB_OX : 0;
        op.out.block_offset_y = direct ? CB_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = CB_ROT_PPA;                 // nessuna rotazione
        op.scale_x            = (float)GW / (float)CB_W;    // 3,0625 = 49/16
        op.scale_y            = (float)GH / (float)CB_H;    // 2,625  = 42/16
        op.mode               = ppa_async ? PPA_TRANS_MODE_NON_BLOCKING
                                          : PPA_TRANS_MODE_BLOCKING;
        op.user_data          = ppa_fatto;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) {
            ppa_direct   = direct;
            ppa_in_corso = ppa_async;   // il quadro dopo dovra' aspettarlo
            return;
        }
        ppa_ok = false;
    }
#endif
    // ripiego software: solo scala, nessuna rotazione
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)CB_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)CB_H << 16) / GH;
    for (int dy = 0; dy < GH; dy++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)dy * ystep) >> 16) * CB_W;
        uint16_t *dst = gamebuf + (size_t)dy * GW;
        uint32_t ux = 0;
        for (int dx = 0; dx < GW; dx++) { dst[dx] = src[ux >> 16]; ux += xstep; }
    }
}

static void cb_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(CB_OX, CB_OY, CB_OX + GW, CB_OY + GH, gamebuf);
}

// ============================================================ testo/errori
static void cb_text_direct(int x, int y, const char *s, uint16_t fg, int SC)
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

#if CB_PROF
// ⭐⭐ LE SETTE RIGHE (banda SINISTRA), e perche' proprio queste:
//   FPS  quadri completati nell'ultimo secondo.
//        ⛔ **Da solo non dice niente**: il ciclo e' a passo FISSO, quindi
//        finche' si sta in pari segna 59,6 comunque
//        ([[feedback_fps_a_passo_fisso_sono_ciechi]]).
//   CAR  il CARICO: lavoro medio per quadro in % dei 16,8 ms. **E' il numero
//        che risponde a «si deve ottimizzare?»**: 60 largo, 95 al limite,
//        >100 si perdono quadri.
//   PIC  il PICCO di un quadro nell'ultimo secondo: la media NASCONDE il picco.
//   EMU  il solo 68000 (`cb_run_frame`).
//   REN  il solo disegno (`cb_render`: fondale, sprite, testo).
//   SCA  scala del PPA + blit, ATTESA COMPRESA: se la sovrapposizione funziona
//        deve crollare vicino a zero.
//   AUD  blocchi audio/s, attesi **AUD_RATE/AUD_CHUNK = 1000**.
// ⛔ IL CONTO DEVE CHIUDERE: EMU+REN+SCA deve fare CAR x FRAME_US. Se non
// torna, il numero che si sta guardando puo' essere lo STRUMENTO
// ([[feedback_ottimizzare_contando_accessi]] caso 7).
// ⚠️ NIENTE `%f` ([[esp32_arduino_no_float_printf]]): la stringa uscirebbe
// VUOTA e l'overlay non comparirebbe affatto. I decimi si fanno a mano.
// ⚠️ Righe lunghe ESATTAMENTE 7 caratteri: `cb_text_direct` disegna un
// rettangolo largo quanto la stringa, e una riga piu' corta lascerebbe in fondo
// i caratteri di quella di prima.
// DOVE: banda NERA di SINISTRA (fx 0..119, perche' CB_OX = 120), **mai dentro
// `fb`**: li' passerebbe dal PPA insieme al gioco e sarebbe misurata in pixel
// di GIOCO ([[feedback_barra_volume_player_autonomi]]).
//   MEM  dove sta `fb` (I = RAM interna, E = PSRAM) + la RAM interna libera.
#define PF_SC  2
#define PF_X   4                 // 4 + 7*16 = 116 <= CB_OX-1 = 119
#define PF_Y   40
#define PF_DY  26
#define PF_N   8                 // 40 + 7*26 = 222: sta comodo nella banda

static uint32_t pf_emu = 0, pf_ren = 0, pf_sca = 0;
static uint32_t pf_picco = 0, pf_quadri = 0, pf_aud0 = 0;
static int64_t  pf_t0 = 0;
static char     pf_riga[PF_N][12];
static uint16_t pf_col[PF_N];
static bool     pf_da_disegnare = false;

static void cb_perf_tick(uint32_t us_emu, uint32_t us_ren, uint32_t us_sca)
{
    const uint32_t us_tot = us_emu + us_ren + us_sca;
    pf_emu += us_emu; pf_ren += us_ren; pf_sca += us_sca;
    if (us_tot > pf_picco) pf_picco = us_tot;
    pf_quadri++;

    const int64_t ora = esp_timer_get_time();
    if (pf_t0 == 0) { pf_t0 = ora; pf_aud0 = cb_aud_blocchi; return; }
    const int64_t dt = ora - pf_t0;
    if (dt < 1000000) return;                     // una volta al secondo

    const uint32_t n     = pf_quadri ? pf_quadri : 1;
    const uint32_t fps10 = (uint32_t)((uint64_t)pf_quadri * 10000000ULL / (uint64_t)dt);
    const uint32_t med   = (pf_emu + pf_ren + pf_sca) / n;
    uint32_t car = (uint32_t)((uint64_t)med * 100ULL / (uint64_t)FRAME_US);
    uint32_t aud = (uint32_t)((uint64_t)(cb_aud_blocchi - pf_aud0) * 1000000ULL / (uint64_t)dt);
    uint32_t e10 = pf_emu / n / 100, r10 = pf_ren / n / 100;
    uint32_t s10 = pf_sca / n / 100, p10 = pf_picco / 100;
    if (car > 999) car = 999;
    if (aud > 9999) aud = 9999;
    if (e10 > 999) e10 = 999;  if (r10 > 999) r10 = 999;
    if (s10 > 999) s10 = 999;  if (p10 > 999) p10 = 999;

    pf_emu = pf_ren = pf_sca = 0; pf_picco = 0; pf_quadri = 0;
    pf_t0  = ora; pf_aud0 = cb_aud_blocchi;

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
    snprintf(n7, sizeof n7, "MEM %c%3lu", fb_interno ? 'I' : 'E',
             (unsigned long)(cb_lib_kb > 999 ? 999 : cb_lib_kb));

    const char *nuove[PF_N] = { n0, n1, n2, n3, n4, n5, n6, n7 };
    const uint16_t colori[PF_N] = { c, c, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF,
                                    0x07FF, 0xFFE0 };
    // ⭐ Si aggiorna SOLO cio' che e' cambiato: il PPA non tocca la banda, che
    // resta com'era fra un quadro e l'altro. Costo a regime: quasi zero.
    for (int i = 0; i < PF_N; i++) {
        if (!strcmp(nuove[i], pf_riga[i]) && pf_col[i] == colori[i]) continue;
        strncpy(pf_riga[i], nuove[i], sizeof pf_riga[i] - 1);
        pf_col[i] = colori[i];
        pf_da_disegnare = true;
    }
    // ⛔⛔ QUI SI MISURA E BASTA. Col PPA NON BLOCCANTE, disegnare adesso
    // vorrebbe dire toccare la banda del pannello mentre l'acceleratore sta
    // ancora scrivendo il rettangolo del gioco — e le sincronizzazioni della
    // cache lavorano su righe INTERE, che lo attraversano. Il disegno lo fa
    // cb_perf_disegna(), chiamata dal ciclo DOPO cb_ppa_attendi().
}

static void cb_perf_disegna(void)
{
    if (!pf_da_disegnare) return;
    pf_da_disegnare = false;
    for (int i = 0; i < PF_N; i++)
        if (pf_riga[i][0])
            cb_text_direct(PF_X, PF_Y + i * PF_DY, pf_riga[i], pf_col[i], PF_SC);
}
#endif  // CB_PROF

static void cb_fatal(const char *msg)
{
    lcd.clear_fb_black();
    cb_text_direct(60, 200, TR("CABAL - ERRORE", "CABAL - ERROR"), 0xF800, 4);
    cb_text_direct(60, 280, msg, 0xFFFF, 2);
    cb_text_direct(60, 340, TR("Lanciare romconv_cabal.py e copiare", "Run romconv_cabal.py and copy"), 0x8C51, 2);
    cb_text_direct(60, 370, TR("la cartella cabal in /cabal/ sulla SD.", "the cabal folder to /cabal/ on the SD."), 0x8C51, 2);
    cb_text_direct(60, 430, TR("FIRE = torna al menu", "FIRE = back to menu"), 0xFFE0, 2);
    uint8_t prev = bt_get_buttons();
    for (;;) {
        const uint8_t b = bt_get_buttons(), e = b & ~prev; prev = b;
        if (e & (B_FIRE | B_START)) break;
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    esp_restart();
}

// ============================================================ caricamento
static bool cb_load(char *err, size_t errlen)
{
    if (!sd_mount_ready()) { snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED")); return false; }

    struct { const char *path; uint8_t **buf; size_t len; } F[] = {
        { "/sdcard/cabal/code.bin",   &prg,          ROM_SIZE   },
        { "/sdcard/cabal/snd.bin",    &snd_rom,      SND_SIZE   },
        { "/sdcard/cabal/sndop.bin",  &snd_op,       SNDOP_SIZE },
        { "/sdcard/cabal/adpcm1.bin", &adpcm_rom[0], ADPCM_SIZE },
        { "/sdcard/cabal/adpcm2.bin", &adpcm_rom[1], ADPCM_SIZE },
        { "/sdcard/cabal/chars.bin",  &gfx_chars,    CHARS_SIZE },
        { "/sdcard/cabal/bg.bin",     &gfx_bg,       BG_SIZE    },
        { "/sdcard/cabal/spr.bin",    &gfx_spr,      SPR_SIZE   },
    };
    for (auto &f : F) {
        *f.buf = (uint8_t *)heap_caps_malloc(f.len, MALLOC_CAP_SPIRAM);
        if (!*f.buf) { snprintf(err, errlen, TR("PSRAM ESAURITA", "PSRAM FULL")); return false; }
        memset(*f.buf, 0, f.len);
        if (sd_read_exact(f.path, *f.buf, f.len) != f.len) {
            snprintf(err, errlen, TR("MANCA/ERRATO %s", "MISSING/BAD %s"), f.path);
            return false;
        }
        vTaskDelay(1);          // respiro fra un file e l'altro (sono 2,5 MB)
    }
    return true;
}

static bool cb_alloc(char *err, size_t errlen)
{
    // ⭐⭐ Prima le cose PICCOLE E CALDE senza ripiego, poi l'audio, poi il
    // framebuffer ([[feedback_audio_muto_e_ram_interna]]). Somma in RAM
    // INTERNA: 2 + 1 + 2 + 2 = 7 KB, piu' 2 KB di LUT della palette.
    // ⛔⛔ LA WORK RAM DEL 68000 (64 KB) **NON STA QUI**: viene dopo il
    // framebuffer, e non e' un dettaglio d'ordine — vedi il blocco in cb_task.
    struct { uint8_t **p; size_t n; } I[] = {
        { &txtram, TXTRAM_SIZE }, { &bgram, BGRAM_SIZE },
        { &palram, PALRAM_SIZE }, { &sndram, SNDRAM_SIZE },
    };
    for (auto &e : I) {
        if (!*e.p) *e.p = (uint8_t *)heap_caps_calloc(1, e.n, MALLOC_CAP_INTERNAL);
        if (!*e.p) *e.p = (uint8_t *)heap_caps_calloc(1, e.n, MALLOC_CAP_SPIRAM);
        if (!*e.p) { snprintf(err, errlen, TR("MEMORIA ESAURITA (RAM)", "OUT OF MEMORY (RAM)")); return false; }
    }
    if (!pal565) pal565 = (uint16_t *)heap_caps_calloc(PAL_N, 2, MALLOC_CAP_INTERNAL);
    if (!m68k_jump) m68k_jump = heap_caps_calloc(1, M68K_JUMP_SIZE, MALLOC_CAP_SPIRAM);
    if (!m68k_cyc)  m68k_cyc  = heap_caps_calloc(1, M68K_CYC_SIZE,  MALLOC_CAP_SPIRAM);
    if (!pal565 || !m68k_jump || !m68k_cyc) {
        snprintf(err, errlen, TR("MEMORIA ESAURITA (tabelle)", "OUT OF MEMORY (tabelle)")); return false;
    }
    return true;
}

// ============================================================ input
// INPUT_PORTS_START(cabalj), attivi BASSI:
//   INPUTS (0xa0010): bit0 = colpo P1, bit1 = granata P1, bit2/3 = idem P2,
//                     bit12 = 3° tasto P2, bit13 = 3° tasto P1,
//                     bit14 = START 2, bit15 = START 1
//   IN2    (0xa0008): bit8..11 = su/giu/sinistra/destra P1, bit12..15 = P2
// ⚠️ IL GETTONE NON PASSA DA QUI: su hardware Seibu lo legge il Z80 sonoro
// (porta 0x4013), ed e' un IMPULSO breve — vedi cb_audio_chunk.
// ⭐ Il TERZO TASTO e' la SCHIVATA (la versione trackball non ce l'ha; su questa
// scheda il pulsante 3 e' cablato al piedino di servizio del JAMMA, e il driver
// lo dice in chiaro). Sulla plancia del mobile e' il tasto che manda X **e** Y
// insieme, quindi si accettano tutti e due ([[cabinatone_pannello_mcp23017]]).
static void cb_read_inputs(void)
{
    const uint8_t b = bt_get_buttons();

    uint16_t inp = 0xFFFF;
    if (b & B_FIRE)                  inp &= (uint16_t)~0x0001;   // colpo
    if (b & B_EXTRA)                 inp &= (uint16_t)~0x0002;   // granata
    if (bt_btn_x() || bt_btn_y())    inp &= (uint16_t)~0x2000;   // schivata
    if (b & B_START)                 inp &= (uint16_t)~0x8000;   // START 1
    in_inputs = inp;

    uint16_t joy = 0xFFFF;
    if (b & B_UP)    joy &= (uint16_t)~0x0100;
    if (b & B_DOWN)  joy &= (uint16_t)~0x0200;
    if (b & B_LEFT)  joy &= (uint16_t)~0x0400;
    if (b & B_RIGHT) joy &= (uint16_t)~0x0800;
    in_joy = joy;

    cb_coin_tick((b & B_COIN) != 0);
}

// ============================================================ esecuzione CPU
// Il 68000 gira a fette; l'IRQ 1 di vblank si alza all'ultima.
// ⭐ Qui NON si disegna: il fondale non ha scroll e non ci sono effetti raster
// (vedi la nota 4 in testa al file), quindi il quadro si compone tutto insieme
// in cb_render() — che e' anche cio' che rende separabili EMU e REN nell'overlay.
static void cb_run_frame(void)
{
    const int per_slice = CYC_FRAME / INTERLEAVE;
    for (int i = 0; i < INTERLEAVE; i++) {
        m68k_execute(per_slice);
        if (i == INTERLEAVE - 1) m68k_set_irq(1);
    }
}

// ============================================================ task
static void cb_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };

    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)CB_W * CB_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();
    cb_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                   TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    if (!cb_alloc(err, sizeof(err))) cb_fatal(err);
    if (!cb_load(err, sizeof(err)))  cb_fatal(err);
    cb_audio_init();

    // ⭐⭐ lo stack del task audio si PRENOTA prima del framebuffer: e' l'unica
    // cosa senza ripiego in PSRAM ([[feedback_stack_task_prenotato_per_primo]]).
    // ⚠️ In ESP-IDF la profondita' e' in BYTE, non in word.
    if (audio_ok) {
        bool creato = false;
#if configSUPPORT_STATIC_ALLOCATION
        cb_aud_stack = (StackType_t *)heap_caps_malloc(CB_AUD_STACK, MALLOC_CAP_INTERNAL);
        if (cb_aud_stack)
            creato = (xTaskCreateStaticPinnedToCore(cb_audio_task, "cb_audio", CB_AUD_STACK,
                                                    nullptr, 5, cb_aud_stack, &cb_aud_tcb, 0) != nullptr);
#endif
        if (!creato)
            creato = (xTaskCreatePinnedToCore(cb_audio_task, "cb_audio", CB_AUD_STACK,
                                              nullptr, 5, nullptr, 0) == pdPASS);
        if (!creato) audio_ok = false;
    }

    // ⭐⭐⭐ IL FRAMEBUFFER PRIMA DELLA WORK RAM DEL 68000, e il perche' e' un
    // CONTO, non un gusto ([[feedback_ottimizzare_contando_accessi]]):
    //   `fb`  112 KB — 57.344 pixel SCRITTI dal renderer a ogni quadro e poi
    //         114.688 byte sincronizzati verso il PPA. Su TOKI, che ha lo
    //         stesso identico quadro, tenerlo in PSRAM costava **6,0 ms per
    //         quadro** misurati sul cabinato (~18,8 cicli per byte, l'ordine di
    //         grandezza del caso 6 di quella regola: oltre i ~120 KB ogni
    //         quadro si paga due volte, a scriverlo e a riversarlo).
    //   `ram`  64 KB — qualche decina di migliaia di accessi del 68000 per
    //         quadro, sparsi. Vale, ma **molto meno**.
    // ⛔ Toki mette la sua work RAM (56 KB) PRIMA del framebuffer e ci sta per
    // un pelo: li' restavano 159 KB liberi contro i 152 richiesti. Qui la work
    // RAM e' 64 KB, cioe' 8 in piu': copiando quell'ordine il framebuffer
    // sarebbe finito in PSRAM **per un chilobyte**, che e' esattamente il
    // difetto che Toki ha gia' pagato. Si serve prima chi costa di piu'.
    // ⚠️ L'audio e' gia' servito PRIMA di qui (init + stack del task sopra),
    // quindi questi 112 KB non possono toglierglieli: il margine di 40 KB e'
    // quello scelto su Toki dopo la misura, e resta.
    const size_t free_int_kb = heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024;
    if (free_int_kb > fb_sz / 1024 + 40)
        fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    // ⚠️ Puo' comunque fallire: `heap_caps_get_free_size` e' il TOTALE libero,
    // NON il blocco contiguo piu' grande. Sotto c'e' il ripiego in PSRAM, e la
    // riga MEM dell'overlay dice quale dei due e' toccato: «non c'era posto»
    // resta distinguibile da «non ci stava in un pezzo solo».
    fb_interno = (fb != nullptr);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    if (!fb || !gamebuf) esp_restart();
    memset(fb, 0, fb_sz); memset(gamebuf, 0, gb_sz);
    (void)fb_interno;

    // ⭐ Ora la work RAM del 68000: interna se resta un margine, altrimenti
    // PSRAM. ⚠️ Il ripiego NON e' teorico — e' l'unico motivo per cui questo
    // riordino e' sicuro: se l'interna e' finita, il gioco parte lo stesso e
    // gira un po' piu' piano, invece di non partire.
    if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024 > RAM_SIZE / 1024 + 32)
        ram = (uint8_t *)heap_caps_calloc(1, RAM_SIZE, MALLOC_CAP_INTERNAL);
    if (!ram) ram = (uint8_t *)heap_caps_calloc(1, RAM_SIZE, MALLOC_CAP_SPIRAM);
    if (!ram) cb_fatal(TR("MEMORIA ESAURITA (work RAM)", "OUT OF MEMORY (work RAM)"));
#if CB_PROF
    cb_lib_kb = (uint32_t)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024);
#endif

    pal_rebuild();

#if CB_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    // ⚡ una trasferta in volo per volta: e' lo schema «avvia adesso, aspetta
    // all'inizio del quadro dopo».
    pc.max_pending_trans_num = 1;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    // ⚠️ L'asincrono si accende SOLO se semaforo e callback ci sono davvero: se
    // qualcosa non si ottiene si resta bloccanti come prima — piu' lento, ma
    // corretto. Un ripiego che lasciasse `ppa_in_corso` alzato senza nessuno a
    // dare il semaforo bloccherebbe il gioco 100 ms per quadro.
    if (ppa_ok) {
        ppa_fatto = xSemaphoreCreateBinary();
        if (ppa_fatto) {
            ppa_event_callbacks_t cbs = {};
            cbs.on_trans_done = cb_ppa_done;
            ppa_async = (ppa_client_register_event_callbacks(ppa, &cbs) == ESP_OK);
        }
    }
    panel_fb = lcd.get_frame_buffer();
#endif

    // ⚠️ m68k_set_tables() PRIMA di m68k_init(): la tabella dei salti e'
    // allocata da noi, e chi cambia la memoria dichiara che va rifatta
    // ([[feedback_init_una_volta_sola_vs_rientro]]).
    m68k_bus_set(&CB_BUS);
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

        cb_read_inputs();
#if CB_PROF
        // ⚠️ I tempi si prendono QUI, PRIMA dell'attesa di pacing in fondo al
        // ciclo: dopo, il totale sarebbe sempre FRAME_US e non direbbe niente.
        const int64_t p_a = esp_timer_get_time();
#endif
        cb_run_frame();                 // solo 68000: non tocca `fb`
#if CB_PROF
        const int64_t p_b = esp_timer_get_time();
#endif
        // ⚡⚡ QUI si aspetta il PPA avviato alla fine del quadro precedente:
        // da adesso in poi si riscrive `fb`, che e' quello che stava leggendo.
        cb_ppa_attendi();
#if CB_PROF
        cb_perf_disegna();              // ora il pannello e' libero
        const int64_t p_c = esp_timer_get_time();
#endif
        cb_render();
#if CB_PROF
        const int64_t p_d = esp_timer_get_time();
#endif
        cb_scale();             // ⚡ avvia il PPA e torna subito
        cb_flush();             // no-op quando il PPA scrive sul pannello
#if CB_PROF
        const int64_t p_e = esp_timer_get_time();
        // ⭐ L'attesa del PPA finisce in SCA insieme all'avvio: cosi' **SCA
        // misura quanto il PPA costa DAVVERO al core**.
        cb_perf_tick((uint32_t)(p_b - p_a),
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

void cabal_start(void)
{
    xTaskCreatePinnedToCore(cb_task, "cabal", 16384, nullptr, 5, nullptr, 1);
}

// ============================================================================
// toki.cpp — TOKI (TAD Corporation, 1989), set `toki` (World set 1).
// 14° gioco del menu GIOCHI ARCADE. ROM da SD, schermo ORIZZONTALE.
//
// HARDWARE (MAME src/mame/seibu/toki.cpp, FBNeo src/burn/drv/pre90s/d_toki.cpp):
//   68000 @ 10 MHz (20 MHz / 2)
//   Z80A @ 3,579545 MHz con ROM CIFRATA dal custom SEI80BU
//   YM3812 @ 3,579545 MHz + OKI MSM6295 @ 1 MHz / 132 (pin 7 alto)
//   video 256x224 (schermo 256x256, visibile da y=16), 59,61 Hz, MAME ROT0
//
// ⭐⭐ QUESTO PORTING E' CORTO PERCHE' IL SONORO E' GIA' SCRITTO: il modulo
// Seibu (latch, IRQ RST10/RST18, banco, porte 0x4000-0x401b, YM3812, OKI6295)
// e' lo STESSO di RAIDEN, agli stessi clock. Il blocco qui sotto e' trascritto
// da raiden.cpp — copiato e NON condiviso di proposito: Raiden e' chiuso e
// collaudato, e non lo si tocca per far posto a un gioco nuovo (e' la stessa
// scelta con cui mazinger.cpp ha copiato l'OKI da strider.cpp).
//
// ⛔⛔ LE TRE DIFFERENZE DA RAIDEN, prese dalla fonte e non dedotte:
//   1. **CPU principale: un 68000**, non due V30. Musashi era gia' in casa.
//   2. **Il SEI80BU cifra SOLO i primi 8 KB** (`map(0x0000,0x1fff).r(sei80bu…)`
//      in MAME, `seibu_sound_init(0, 0x2000, …)` in FBNeo). Il banco a
//      0x8000-0xFFFF e' in CHIARO sia per i dati sia per gli opcode
//      (`toki_audio_opcodes_map`: `bankr`, non sei80bu). In Raiden il custom
//      copriva tutto lo spazio. Da cui `sndop.bin` di soli 8 KB.
//   3. ⭐ **I FONDALI SI DISEGNANO RIGA PER RIGA, DENTRO IL QUADRO.** Il gioco
//      cambia i registri di scroll a meta' schermo (effetti raster), quindi
//      DrvFrame di FBNeo alterna CPU e disegno: `DrawByLine(i-16)` per le fette
//      da 16 a 239. Sprite e testo invece si disegnano alla FINE. Disegnare
//      tutto a fine quadro compila e perde gli effetti — sarebbe un difetto che
//      non nomina la sua causa.
//
// ⭐ La decifratura del Z80 e il rimescolamento delle linee di indirizzo della
// ROM campioni NON sono qui: li fa UNA VOLTA romconv_toki.py, che scrive su SD
// dati gia' in chiaro. Anche la grafica arriva gia' decodificata (4 piani di
// bit -> 1 byte/pixel): vedi la nota nel convertitore sul perche' qui conviene,
// mentre per Raiden no.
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
  #define TK_HAS_PPA 1
#else
  #define TK_HAS_PPA 0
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
#include "toki.h"

// fmopl.c (YM3812). ⚠️ mamedef.h PRIMA: fmopl.h usa UINT32/stream_sample_t e
// non se li tira dentro da solo.
extern "C" {
#include "mamedef.h"
#include "fmopl.h"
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
// visibile parte da y=16 (MAME: set_raw(..., 258, 16, 240)). E' per questo che
// tutte le funzioni di disegno fanno "- 16" sulla y.
#define TK_W 256
#define TK_H 224
// ⭐ NIENTE ROTAZIONE: Toki e' ROT0, il monitor sta come sta. Il PPA fa solo la
// scala. Le misure sono le piu' grandi possibili col rapporto 4:3 ESATTO e
// entrambi i fattori multipli di 1/16 (il passo del PPA):
//     784 = 256 * 49/16      588 = 224 * 42/16
// La misura successiva sforerebbe i 600 px del pannello.
#define TK_ROT_PPA PPA_SRM_ROTATION_ANGLE_0
#define GW    784
#define GH    588
#define TK_OX ((LCD_H_RES - GW) / 2)     // 120
#define TK_OY ((LCD_V_RES - GH) / 2)     // 6

// PACING: 59,61 fps (FBNeo: nCyclesTotal = 10000000*100/5961)
#define FRAME_US     16775
#define M68K_HZ      10000000
#define CYC_FRAME    (M68K_HZ * 100 / 5961)      // 167.757 cicli per quadro
// ⭐ 256 fette: le stesse di FBNeo, e NON e' un dettaglio di gusto — dentro il
// quadro si disegna una riga per fetta (vedi la nota 3 in testa al file).
#define INTERLEAVE   256

// ============================================================ overlay prestazioni
// ⭐⭐ IL PRIMO FLASH E' LO STRUMENTO, NON UNA CURA. Su TOKI non e' MAI stato
// misurato niente: non si sa se sia lento ne' di quanto ne' DOVE. Le due leve
// candidate (idle-skip sul 68000, PPA non bloccante) valevano molto su altri
// giochi e qui potrebbero non valere niente — su PC Engine una cura misurata e
// giusta in se' ha PEGGIORATO tutto perche' agiva sul task sbagliato
// ([[feedback_ottimizzare_contando_accessi]] caso 5).
// A 1 per un flash, si leggono i numeri, e SOLO POI si sceglie
// ([[ricetta_ottimizzare_fps_cabinatone]] passo 1 · [[feedback_una_modifica_per_flash]]).
//
// ⛔⛔ DIFFERENZA DA SHINOBI E STRIDER, ed e' il motivo per cui qui le righe
// sono OTTO e non nove: su TOKI **CPU e disegno NON sono separabili**.
// `tk_run_frame()` alterna una fetta di 68000 e una RIGA di sfondo, 256 volte
// per quadro, perche' gli scroll si rileggono a ogni riga — e' «il punto di
// tutto l'esercizio», scritto nella nota 3 in testa al file. Separarli
// vorrebbe dire o cambiare quell'architettura (vietato:
// [[feedback_porta_non_riprogettare]]) oppure leggere il timer 512 volte per
// quadro, che su 16,8 ms e' ~0,3% speso nel TERMOMETRO — proprio l'errore del
// caso 7 di [[feedback_ottimizzare_contando_accessi]], dove lo strumento
// costava piu' del lavoro misurato.
// 👉 Quindi qui la voce si chiama **EMU** (68000 + disegno degli sfondi + sprite
// + testo) e dice una cosa sola ma vera. Se EMU risultera' il collo di
// bottiglia, il passo DOPO sara' separare le due componenti — con una misura
// mirata, non con questo overlay.
#define TK_PROF 0
#if TK_PROF
// Blocchi audio prodotti, contati DAL TASK AUDIO (core 0) e letti dal ciclo di
// emulazione (core 1): `volatile` perche' attraversa i due core
// ([[feedback_task_audio_indietro_watchdog]]).
static volatile uint32_t tk_aud_blocchi = 0;
// campionata UNA volta all'avvio: `heap_caps_get_free_size` e' costosa
// ([[feedback_no_costly_calls_in_render]]).
static uint32_t tk_lib_kb = 0;
// definita piu' avanti (sezione "testo/errori"): serve qui per disegnare.
static void tk_text_direct(int x, int y, const char *s, uint16_t fg, int SC);
#endif

// ------------------------------------------------------------------- memoria
#define ROM_SIZE     0x60000      // 68000, mappata a 0x000000-0x05FFFF
#define RAM_SIZE     0x0E000      // 0x060000-0x06DFFF (RAM + sprite RAM)
#define SPRRAM_OFF   0x0D800      // gli sprite stanno in coda alla RAM
#define SPRRAM_SIZE  0x00800
#define PALRAM_SIZE  0x00800      // 1024 colori
#define PAL_N        0x400
#define VRAM_SIZE    0x00800      // bg1, bg2, testo: una ciascuno
#define SCROLL_SIZE  0x00060      // 0x0A0000-0x0A0057
#define SND_SIZE     0x20000      // Z80: 8 KB fissi + banchi
#define SNDOP_SIZE   0x02000      // opcode decifrati: SOLO i primi 8 KB
#define OKI_SIZE     0x20000
#define CHARS_SIZE   0x40000      // 4096 caratteri 8x8, 1 byte/pixel
#define SPR_SIZE     0x200000     // 8192 sprite 16x16
#define BG_SIZE      0x100000     // 4096 tile 16x16, per ciascuno dei due piani

// tabelle di Musashi: 256 KB + 320 KB, in PSRAM (vedi m68kops.c)
#define M68K_JUMP_SIZE   (0x10000 * sizeof(void *))
#define M68K_CYC_SIZE    (5 * 0x10000)

static uint8_t  *prg = nullptr;          // ROM 68000            384 KB PSRAM
static uint8_t  *ram = nullptr;          // work RAM + sprite     56 KB INTERNA
static uint8_t  *sprbuf = nullptr;       // sprite latchati a fine quadro
static uint8_t  *palram = nullptr;
static uint8_t  *bg1ram = nullptr, *bg2ram = nullptr, *fgram = nullptr;
static uint8_t  *scrollram = nullptr;
static uint16_t *pal565 = nullptr;
static uint8_t  *gfx_chars = nullptr, *gfx_spr = nullptr;
static uint8_t  *gfx_bg1 = nullptr, *gfx_bg2 = nullptr;
static uint8_t  *snd_rom = nullptr, *snd_op = nullptr, *oki_rom = nullptr;
static void     *m68k_jump = nullptr, *m68k_cyc = nullptr;

// ---------------------------------------------------------- registri video
static uint16_t in_port[2] = { 0xFFFF, 0xFFFF };   // attivi BASSI
// DIP di fabbrica (FBNeo TokiDIPList): 0xdf e 0xff
static uint8_t  dip_a = 0xDF, dip_b = 0xFF;

// video
static uint16_t *fb = nullptr, *gamebuf = nullptr;
static size_t    fb_sz = 0, gb_sz = 0;
static bool      fb_interno = false;
static void     *panel_fb = nullptr;
#if TK_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
static bool ppa_ok = false;
// ⚡⚡ PPA NON BLOCCANTE (2026-08-26). MISURATO sul cabinato con TK_PROF:
// **SCA 6,0 ms su 19,1 di quadro** (CAR 114%, FPS 51) — il core 1 fermo ad
// aspettare un acceleratore HARDWARE. E ne bastavano **2,3** per tornare in
// pari: questa cura da sola porta il carico a ~78%, quindi l'idle-skip sul
// 68000 — l'altra leva che era in lista dal 2026-08-22 — **non serve** e non e'
// stato messo. Stessa cura di SHINOBI (6,6 ms), RAIDEN (5,2) e STRIDER (7,4).
// ⚠️ Il prezzo e' una regola di sequenza: finche' il PPA non ha finito, `fb`
// NON si tocca (lo sta LEGGENDO) e nemmeno la banda del pannello — le
// sincronizzazioni della cache lavorano su righe INTERE, che attraversano il
// rettangolo che il PPA sta scrivendo.
// ⛔⛔ E QUI L'ATTESA VA IN UN PUNTO DIVERSO DA STRIDER, perche' la forma della
// cura si ADATTA al punto in cui la si innesta ([[feedback_ottimizzare_contando_accessi]]
// caso 8): su strider `st_run_frame()` fa solo la CPU e a disegnare ci pensa
// `st_render()` dopo, quindi l'attesa sta fra le due. **Qui `tk_run_frame()`
// DISEGNA GIA' dentro `fb`** (una riga di sfondo per fetta), percio' l'attesa
// deve stare **PRIMA di tk_run_frame**, non dopo. Copiarla dov'era su strider
// avrebbe fatto scrivere il quadro nuovo sopra quello che il PPA stava leggendo.
static SemaphoreHandle_t ppa_fatto = nullptr;
static volatile bool     ppa_in_corso = false;
static bool              ppa_async = false;   // spento se la registrazione fallisce

// gira in contesto di INTERRUZIONE: solo la Give, niente altro.
static bool IRAM_ATTR tk_ppa_done(ppa_client_handle_t c, ppa_event_data_t *d, void *ud)
{
    (void)c; (void)d;
    BaseType_t sveglia = pdFALSE;
    xSemaphoreGiveFromISR((SemaphoreHandle_t)ud, &sveglia);
    return sveglia == pdTRUE;
}

// Aspetta che il PPA abbia finito. Da chiamare PRIMA di riscrivere `fb` o il
// pannello. Se il PPA e' rimasto bloccante non fa niente.
static void tk_ppa_attendi(void)
{
    if (!ppa_in_corso) return;
    // ⚠️ Timeout di sicurezza: un semaforo che non arriva non deve poter
    // piantare il gioco per sempre — al massimo si perde un quadro.
    xSemaphoreTake(ppa_fatto, pdMS_TO_TICKS(100));
    ppa_in_corso = false;
}
#else
static inline void tk_ppa_attendi(void) {}
#endif
static bool ppa_direct = false;

// stack del task audio, PRENOTATO prima del framebuffer (vedi tk_task)
#define TK_AUD_STACK 8192
static StaticTask_t  tk_aud_tcb;
static StackType_t  *tk_aud_stack = nullptr;

// ============================================================ palette
// palette_write() di d_toki.cpp: formato xBGR444, 4 bit per canale replicati.
// ⚠️ La palette la scrive il 68000, quindi la word e' BIG-ENDIAN in memoria.
static inline uint16_t toki_rgb565(uint16_t p)
{
    const unsigned r = (p >> 0) & 0x0f;
    const unsigned g = (p >> 4) & 0x0f;
    const unsigned b = (p >> 8) & 0x0f;
    const unsigned R = r * 16 + r, G = g * 16 + g, B = b * 16 + b;
    return (uint16_t)(((R & 0xF8) << 8) | ((G & 0xFC) << 3) | (B >> 3));
}

// ⚡ conversione IN SCRITTURA: poche decine di scritture per quadro contro
// ~150.000 pixel disegnati ([[feedback_ottimizzare_contando_accessi]]).
static inline void pal_touch(uint32_t e)          // e = indice di COLORE
{
    if (!pal565 || e >= PAL_N) return;
    pal565[e] = toki_rgb565((uint16_t)((palram[e * 2] << 8) | palram[e * 2 + 1]));
}

static void pal_rebuild(void)
{
    for (uint32_t e = 0; e < PAL_N; e++) pal_touch(e);
}

// ============================================================ disegno
// Trascrizione di draw_bg_layer_by_line, toki_draw_sprites e draw_text_layer di
// d_toki.cpp. Differenza di forma e una sola: qui si scrive direttamente in
// RGB565 leggendo la LUT, invece di riempire un buffer di indici e convertirlo
// dopo (BurnTransferCopy). Il risultato per pixel e' identico.
#define TRASP 0x0f                 // colore trasparente della grafica Toki

static inline uint16_t vram_w(const uint8_t *v, int offs)   // word big-endian
{
    return (uint16_t)((v[offs * 2] << 8) | v[offs * 2 + 1]);
}

// ⭐ UNA RIGA di un piano di fondo. E' la funzione che va chiamata DENTRO il
// quadro, una volta per riga: e' cosi' che si prendono gli effetti raster.
static void draw_bg_line(const uint8_t *vram, const uint8_t *gfx, bool trasp,
                         int palbase, int scrollx, int scrolly, int line)
{
    int starty = line + scrolly;
    if (starty > 0x1ff) starty -= 0x200;
    starty = (starty & 0x1f0) << 1;

    uint16_t *riga = fb + (size_t)line * TK_W;

    for (int offs = starty; offs < starty + 0x20; offs++) {
        int sx = (offs & 0x1f) << 4;
        int sy = (offs >> 5) << 4;
        sx -= scrollx; if (sx < -15) sx += 0x200;
        sy -= scrolly; if (sy < -15) sy += 0x200;
        if (sx < -15 || sx >= TK_W) continue;

        const uint16_t code = vram_w(vram, offs);
        const int pal = palbase + ((code >> 12) << 4);
        const uint8_t *src = gfx + ((size_t)(code & 0xfff) << 8) + ((line - sy) << 4);

        if (trasp) {
            for (int x = 0; x < 16; x++, sx++)
                if (src[x] != TRASP && sx >= 0 && sx < TK_W) riga[sx] = pal565[pal + src[x]];
        } else {
            for (int x = 0; x < 16; x++, sx++)
                if (sx >= 0 && sx < TK_W) riga[sx] = pal565[pal + src[x]];
        }
    }
}

// Un tile 16x16 con trasparenza e ribaltamento orizzontale (gli sprite di Toki
// non usano il flip verticale: `flipy = 0` in d_toki.cpp).
static void draw16_spr(uint32_t code, int sx, int sy, bool flipx, int palbase)
{
    const uint8_t *src = gfx_spr + ((size_t)(code & 0x1fff) << 8);
    for (int y = 0; y < 16; y++) {
        const int dy = sy + y;
        if (dy < 0 || dy >= TK_H) continue;
        const uint8_t *row = src + y * 16;
        uint16_t *dst = fb + (size_t)dy * TK_W;
        for (int x = 0; x < 16; x++) {
            const int dx = sx + x;
            if (dx < 0 || dx >= TK_W) continue;
            const uint8_t px = row[flipx ? (15 - x) : x];
            if (px == TRASP) continue;
            dst[dx] = pal565[(palbase + px) & (PAL_N - 1)];
        }
    }
}

static void draw_sprites(void)
{
    // ⚠️ si legge il buffer LATCHATO a fine quadro, non la RAM viva: e' cosi'
    // sull'hardware (BUFFERED_SPRITERAM16 in MAME).
    for (int offs = (0x800 / 2) - 4; offs >= 0; offs -= 4) {
        const uint16_t w0 = vram_w(sprbuf, offs + 0);
        const uint16_t w1 = vram_w(sprbuf, offs + 1);
        const uint16_t w2 = vram_w(sprbuf, offs + 2);
        const uint16_t w3 = vram_w(sprbuf, offs + 3);
        if (w2 == 0xf000 || w0 == 0xffff) continue;

        int x = (w2 + (w0 & 0xf0)) & 0x1ff;
        if (x > 256) x -= 512;
        int y = (w3 + ((w0 & 0x0f) << 4)) & 0x1ff;
        if (y > 256) y -= 512;
        y -= 16;

        const int color = w1 >> 12;
        const bool flipx = (w0 & 0x100) != 0;
        const uint32_t code = (uint32_t)((w1 & 0xfff) + ((w2 & 0x8000) >> 3));

        if (x <= -16 || x >= TK_W || y <= -16 || y >= TK_H) continue;
        draw16_spr(code, x, y, flipx, color * 16);
    }
}

static void draw_text(void)
{
    for (int offs = 0x040; offs < 0x3c0; offs++) {
        const int sx = (offs & 0x1f) << 3;
        const int sy = ((offs >> 5) << 3) - 16;
        const uint16_t w = vram_w(fgram, offs);
        const uint32_t code = w & 0xfff;
        if (code == 0) continue;
        const int palbase = 0x100 + ((w >> 12) << 4);

        const uint8_t *src = gfx_chars + ((size_t)code << 6);
        for (int y = 0; y < 8; y++) {
            const int dy = sy + y;
            if (dy < 0 || dy >= TK_H) continue;
            uint16_t *dst = fb + (size_t)dy * TK_W;
            const uint8_t *row = src + y * 8;
            for (int x = 0; x < 8; x++) {
                const uint8_t px = row[x];
                if (px == TRASP) continue;
                const int dx = sx + x;
                if (dx >= 0 && dx < TK_W) dst[dx] = pal565[palbase + px];
            }
        }
    }
}

// Barra verde del volume (COIN tenuto = modalita' volume, vedi input_bt).
// ⚠️ NON DEVE LAMPEGGIARE, ed e' garantito dal PUNTO in cui si disegna: dentro
// `fb`, alla risoluzione nativa, come ULTIMA cosa del quadro. Cosi' passa dal
// PPA insieme al gioco e non esiste un quadro in cui il gioco c'e' e la barra
// no. Disegnarla DOPO la scala, direttamente sul pannello, la farebbe sparire e
// riapparire a ogni blit ([[feedback_vol_bar_no_flicker]]).
// Misure: 200x9 a y=4, centrata — le stesse di blktiger.cpp e boblbobl.cpp, che
// sono gli altri giochi con il quadro largo 256.
static void tk_draw_vol_bar(void)
{
    if (!bt_vol_mode()) return;
    const int BW = 200, BH = 9, BX = (TK_W - BW) / 2, BY = 4;
    const int vfill = BW * bt_vol_pct() / 100;
    for (int y = 0; y < BH; y++) {
        uint16_t *row = fb + (size_t)(BY + y) * TK_W + BX;
        for (int x = 0; x < BW; x++) {
            const bool bordo = (y < 1 || y >= BH - 1 || x < 1 || x >= BW - 1);
            row[x] = bordo ? 0xFFFF : (x < vfill ? 0x07E0 : 0x2104);
        }
    }
}

// I quattro scroll, impacchettati come in DrvDraw() di d_toki.cpp.
static inline int scroll_val(int wi_lo, int wi_hi)
{
    const uint16_t a = vram_w(scrollram, wi_hi);
    const uint16_t b = vram_w(scrollram, wi_lo);
    return ((a & 0x7f) << 1) | ((a & 0x80) >> 7) | ((b & 0x10) << 4);
}

// ============================================================ modulo sonoro Seibu
// seibusnd.cpp di FBNeo / seibusound.cpp di MAME, trascritto da raiden.cpp.
// Il 68000 parla col Z80 attraverso due latch da 2 byte e due linee di
// interrupt (RST10 dal timer del YM3812, RST18 dal comando).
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
// (seibusound.h). Il driver sonoro segnala «COIN ERROR WAS DETECTED!!» se la
// linea resta attiva per piu' di 48 sue letture della porta 0x4013. Contare
// l'impulso in QUADRI non basta: le letture le fa il Z80, che gira sul task
// audio ed e' scandito dall'I2S, cioe' dal tempo reale — se il video rallenta,
// quattro quadri durano molto piu' di 67 ms. Percio' la durata la conta il task
// audio, in CAMPIONI. Lezione pagata con due flash su Raiden.
// 👉 Un impulso si misura sull'orologio di CHI LO CONSUMA.
// ⚠️ non si usa AUD_RATE perche' e' definito piu' avanti (col blocco
//    MSM6295) e questo blocco viene prima: 32000 e' il clock dell'I2S.
#define COIN_PULSE_SAMPLES (32000 * 4 / 60)           // 4 quadri = 67 ms
static volatile uint32_t coin_req = 0;
static bool     coin_prec = false;
static int32_t  coin_hold = 0;

static void tk_coin_tick(bool premuto)
{
    if (premuto && !coin_prec) coin_req++;      // solo sul FRONTE di salita
    coin_prec = premuto;
}

static uint8_t seibu_main_read(uint32_t offset)
{
    switch ((offset >> 1) & 7) {
    case 2: case 3: return sub2main[((offset >> 1) & 7) - 2];
    case 5:         return main2sub_pending ? 1 : 0;
    default:        return 0xff;
    }
}

static void seibu_main_write(uint32_t offset, uint8_t data)
{
    switch ((offset >> 1) & 7) {
    case 0: case 1: main2sub[(offset >> 1) & 1] = data; break;
    case 4:         rst18_req++;                        break;   // RST18_ASSERT
    case 6:         sub2main_pending = 0; main2sub_pending = 1; break;
    default: break;
    }
}

// ============================================================ bus del 68000
static inline uint32_t tk_rd8(uint32_t a)
{
    a &= 0xFFFFFF;
    if (a < ROM_SIZE)                      return prg[a];
    if (a >= 0x060000 && a < 0x06E000)     return ram[a - 0x060000];
    if (a >= 0x06E000 && a < 0x06E800)     return palram[a - 0x06E000];
    if (a >= 0x06E800 && a < 0x06F000)     return bg1ram[a - 0x06E800];
    if (a >= 0x06F000 && a < 0x06F800)     return bg2ram[a - 0x06F000];
    if (a >= 0x06F800 && a < 0x070000)     return fgram[a - 0x06F800];
    if (a >= 0x080000 && a <= 0x08000D)    return seibu_main_read(a & 0xF);
    if (a >= 0x0A0000 && a < 0x0A0060)     return scrollram[a - 0x0A0000];
    switch (a) {
    case 0x0C0000: return dip_b;                     // word: DIP B in alto
    case 0x0C0001: return dip_a;
    case 0x0C0002: return (uint8_t)(in_port[0] >> 8);
    case 0x0C0003: return (uint8_t)(in_port[0]);
    case 0x0C0004: return (uint8_t)(in_port[1] >> 8);
    case 0x0C0005: return (uint8_t)(in_port[1]);
    case 0x0C000F: return 0xFF;
    }
    return 0;
}

static void tk_wr8(uint32_t a, uint8_t v)
{
    a &= 0xFFFFFF;
    if (a >= 0x060000 && a < 0x06E000)  { ram[a - 0x060000] = v; return; }
    if (a >= 0x06E000 && a < 0x06E800)  { palram[a - 0x06E000] = v; pal_touch((a - 0x06E000) >> 1); return; }
    if (a >= 0x06E800 && a < 0x06F000)  { bg1ram[a - 0x06E800] = v; return; }
    if (a >= 0x06F000 && a < 0x06F800)  { bg2ram[a - 0x06F000] = v; return; }
    if (a >= 0x06F800 && a < 0x070000)  { fgram[a - 0x06F800] = v; return; }
    if (a >= 0x080000 && a <= 0x08000D) { seibu_main_write(a & 0xF, v); return; }
    if (a >= 0x0A0000 && a < 0x0A0060)  { scrollram[a - 0x0A0000] = v; return; }
}

// ⚡ Le letture a 16 bit sono le piu' frequenti (il 68000 preleva le istruzioni
// a word): ROM e RAM si servono senza passare dai confronti byte per byte.
static unsigned int tk_r8 (unsigned int a) { return tk_rd8(a); }
static unsigned int tk_r16(unsigned int a)
{
    const uint32_t m = a & 0xFFFFFF;
    if (m + 1 < ROM_SIZE)                    return (prg[m] << 8) | prg[m + 1];
    if (m >= 0x060000 && m + 1 < 0x06E000)   { const uint32_t o = m - 0x060000; return (ram[o] << 8) | ram[o + 1]; }
    return (tk_rd8(a) << 8) | tk_rd8(a + 1);
}
static unsigned int tk_r32(unsigned int a) { return (tk_r16(a) << 16) | tk_r16(a + 2); }
static void tk_w8 (unsigned int a, unsigned int v) { tk_wr8(a, (uint8_t)v); }
static void tk_w16(unsigned int a, unsigned int v) { tk_wr8(a, (uint8_t)(v >> 8)); tk_wr8(a + 1, (uint8_t)v); }
static void tk_w32(unsigned int a, unsigned int v) { tk_w16(a, v >> 16); tk_w16(a + 2, v); }
// ⛔⛔ L'ACK DEVE ABBASSARE LA LINEA. MAME dichiara l'interrupt di vblank di
// Toki come `irq1_line_hold`: **_hold = tenuta alta finche' non viene SERVITA**,
// e a quel punto si cancella. Restituendo solo l'autovettore senza azzerare il
// livello, il 68000 rientra nel gestore all'infinito: il gioco non avanza di un
// passo e il suo gestore continua a mandare comandi al sonoro.
// ⭐ Il sintomo al primo giro dell'harness era netto e non nominava la causa:
// schermo VUOTO (palette e tilemap mai scritte) e **1000 comandi sonori al
// secondo invece di 60**. Il numero fuori scala era la spia.
// E' lo stesso idiom di strider.cpp/ghouls.cpp/shinobi.cpp, che sono chiusi e
// funzionanti: bastava guardarli ([[feedback_porta_non_riprogettare]]).
static int  tk_int_ack(int level)
{
    (void)level;
    m68k_set_irq(0);
    return M68K_INT_ACK_AUTOVECTOR;
}

static const M68kBus TK_BUS = { tk_r8, tk_r16, tk_r32, tk_w8, tk_w16, tk_w32,
                                tk_int_ack, nullptr, nullptr, nullptr };

// ============================================================ MSM6295
// Trascritto da raiden.cpp (che viene da okim6295.cpp di MAME). Stesso clock,
// stessa divisione, nessun banco: Toki ha 128 KB di campioni e il chip ne
// indirizza 256.
#define AUD_RATE   PCE_SAMPLERATE     // 32000, clock dell'I2S/ES8311
#define OKI_CLOCK  1000000            // 12 MHz / 12, "verified on PCB" (MAME)
#define OKI_DIV    132                // pin 7 ALTO -> /132 = 7575,76 Hz

static const int16_t OKI_STEPVAL[49] = {
      16,   17,   19,   21,   23,   25,   28,   31,   34,   37,   41,   45,
      50,   55,   60,   66,   73,   80,   88,   97,  107,  118,  130,  143,
     157,  173,  190,  209,  230,  253,  279,  307,  337,  371,  408,  449,
     494,  544,  598,  658,  724,  796,  876,  963, 1060, 1166, 1282, 1411,
    1552
};
static const int8_t OKI_INDEX_SHIFT[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };
static const uint8_t OKI_VOL[16] = {
    0x20, 0x16, 0x10, 0x0b, 0x08, 0x06, 0x04, 0x03,
    0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

struct OkiVoice {
    bool     playing;
    uint32_t base, sample, count;
    int      signalv, step, volume;
};
static OkiVoice oki_v[4];
static int      oki_command = -1;
static uint32_t oki_acc = 0, oki_step_fp = 0;
static int32_t  oki_last = 0;

static inline int oki_rom_byte(uint32_t a)
{
    if (!oki_rom) return 0;
    return oki_rom[a & (OKI_SIZE - 1)];
}

static void oki_reset(void)
{
    memset(oki_v, 0, sizeof(oki_v));
    oki_command = -1;
    oki_acc = 0; oki_last = 0;
    oki_step_fp = (uint32_t)((((uint64_t)(OKI_CLOCK / OKI_DIV)) << 16) / AUD_RATE);
}

static void oki_write(uint8_t data)
{
    if (oki_command != -1) {
        int voicemask = data >> 4;
        for (int v = 0; v < 4; v++, voicemask >>= 1) {
            if (!(voicemask & 1)) continue;
            OkiVoice &vo = oki_v[v];
            if (vo.playing) continue;
            const uint32_t b = (uint32_t)oki_command * 8;
            uint32_t start = ((uint32_t)oki_rom_byte(b + 0) << 16) |
                             ((uint32_t)oki_rom_byte(b + 1) << 8)  |
                              (uint32_t)oki_rom_byte(b + 2);
            uint32_t stop  = ((uint32_t)oki_rom_byte(b + 3) << 16) |
                             ((uint32_t)oki_rom_byte(b + 4) << 8)  |
                              (uint32_t)oki_rom_byte(b + 5);
            start &= 0x3ffff; stop &= 0x3ffff;
            if (start < stop) {
                vo.playing = true;
                vo.base = start; vo.sample = 0;
                vo.count = 2 * (stop - start + 1);
                vo.signalv = -2; vo.step = 0;
                vo.volume = OKI_VOL[data & 0x0f];
            }
        }
        oki_command = -1;
    } else if (data & 0x80) {
        oki_command = data & 0x7f;
    } else {
        int voicemask = data >> 3;
        for (int v = 0; v < 4; v++, voicemask >>= 1)
            if (voicemask & 1) oki_v[v].playing = false;
    }
}

static uint8_t oki_read(void)
{
    uint8_t r = 0xf0;
    for (int v = 0; v < 4; v++) if (oki_v[v].playing) r |= (uint8_t)(1 << v);
    return r;
}

static int32_t oki_clock_once(void)
{
    int32_t out = 0;
    for (int v = 0; v < 4; v++) {
        OkiVoice &vo = oki_v[v];
        if (!vo.playing) continue;
        const int nib = (oki_rom_byte(vo.base + vo.sample / 2) >>
                         (((vo.sample & 1) << 2) ^ 4)) & 0x0f;
        {
            const int sv = OKI_STEPVAL[vo.step];
            int delta = sv / 8;
            if (nib & 1) delta += sv / 4;
            if (nib & 2) delta += sv / 2;
            if (nib & 4) delta += sv;
            vo.signalv += (nib & 8) ? -delta : delta;
        }
        if (vo.signalv >  2047) vo.signalv =  2047;
        if (vo.signalv < -2048) vo.signalv = -2048;
        vo.step += OKI_INDEX_SHIFT[nib & 7];
        if (vo.step > 48) vo.step = 48;
        if (vo.step < 0)  vo.step = 0;
        out += vo.signalv * vo.volume / 2;
        if (++vo.sample >= vo.count) vo.playing = false;
    }
    return out;
}

static void oki_update(int32_t *dst, int n)
{
    for (int i = 0; i < n; i++) {
        oki_acc += oki_step_fp;
        while (oki_acc >= 0x10000) { oki_acc -= 0x10000; oki_last = oki_clock_once(); }
        dst[i] = oki_last;
    }
}

// ============================================================ YM3812 + Z80
#define YM_CLOCK   3579545            // 14,318181 MHz / 4
#define SND_CPU_HZ 3579545
#define AUD_CHUNK  32
#define SNDRAM_SIZE 0x800

// MAME instrada YM3812 e OKI **entrambi a 1.0** (in Raiden l'OKI stava a 0.75):
// il rapporto e' 1:1, il livello assoluto e' la solita taratura del progetto.
#define TK_YM_NUM   1
#define TK_YM_DEN   1
#define TK_OKI_NUM  1
#define TK_OKI_DEN  1

static Z80      sndcpu;
static uint8_t *sndram = nullptr;
static void    *opl = nullptr;
static int      snd_bank = 0;
static bool     audio_ok = false;
static int32_t *ym_buf = nullptr, *oki_buf = nullptr;
static int16_t *aud_out = nullptr;
static uint32_t aud_acc = 0, aud_respiro = 0;
static uint32_t aud_rst18_done = 0, aud_coin_done = 0;
static volatile uint32_t snd_reset_req = 0;
static uint32_t aud_reset_done = 0;

// strumenti di misura permanenti, letti dall'harness
static uint32_t tk_cmd_n = 0, tk_irq_n = 0, tk_oki_n = 0;

static uint8_t irq1 = 0xff, irq2 = 0xff;

// ⛔ Un IRQ di LIVELLO non si scarta: si TIENE alzato finche' non e' servito
// ([[feedback_irq_di_livello_non_si_scarta]]).
static inline void seibu_irq_update(void)
{
    const uint8_t v = (uint8_t)(irq1 & irq2);
    sndcpu.IRequest = (v == 0xff) ? INT_NONE : v;
}

static void tk_opl_irq(void *p, int irq)
{
    (void)p;
    irq1 = irq ? 0xd7 : 0xff;
    seibu_irq_update();
}

// ⭐⭐ I timer dell'OPL li pilotiamo NOI: in fmopl.c le chiamate al timer
// handler sono COMMENTATE (righe 1621, 1628, 2283), quindi il core non
// auto-temporizza e l'IRQ del timer — che e' il TICK DELLA MUSICA del driver
// Seibu — non arriverebbe mai. Costanti dal core stesso: T[0]=(256-v)*4,
// T[1]=(256-v)*16, base dei tempi 72/clock.
static uint8_t  opl_reg = 0, opl_t1_val = 0, opl_t2_val = 0;
static bool     opl_t1_on = false, opl_t2_on = false;
static uint32_t opl_t1_acc = 0, opl_t2_acc = 0;
static uint32_t opl_t1_per = 0, opl_t2_per = 0;

static inline uint32_t opl_period_fp(uint32_t T)
{
    return (uint32_t)((((uint64_t)T * 72 * AUD_RATE) << 16) / YM_CLOCK);
}

static void tk_opl_write(int a, uint8_t v)
{
    if (opl) ym3812_write(opl, a, v);
    if (a == 0) { opl_reg = v; return; }
    if (opl_reg == 0x02) { opl_t1_val = v; opl_t1_per = opl_period_fp((uint32_t)(256 - v) * 4); }
    else if (opl_reg == 0x03) { opl_t2_val = v; opl_t2_per = opl_period_fp((uint32_t)(256 - v) * 16); }
    else if (opl_reg == 0x04) {
        if (v & 0x80) return;
        if (v & 0x01) { if (!opl_t1_on) opl_t1_acc = 0; opl_t1_on = true; }
        if (v & 0x02) { if (!opl_t2_on) opl_t2_acc = 0; opl_t2_on = true; }
    }
}

static void opl_timers_advance(int samples)
{
    const uint32_t d = (uint32_t)samples << 16;
    if (opl && opl_t1_on && opl_t1_per) {
        opl_t1_acc += d;
        while (opl_t1_acc >= opl_t1_per) { opl_t1_acc -= opl_t1_per; ym3812_timer_over(opl, 0); }
    }
    if (opl && opl_t2_on && opl_t2_per) {
        opl_t2_acc += d;
        while (opl_t2_acc >= opl_t2_per) { opl_t2_acc -= opl_t2_per; ym3812_timer_over(opl, 1); }
    }
}

// ---- memoria e porte del Z80 (toki_audio_map) ------------------------------
static void seibu_z80_bank(uint8_t data) { snd_bank = data & 1; }

static inline uint32_t z80_rom_idx(uint16_t a)
{
    return (a < 0x8000) ? a : (uint32_t)(0x10000 + snd_bank * 0x8000 + (a - 0x8000));
}

static uint8_t tk_z80_rd(uint16_t a)
{
    if (a >= 0x2000 && a < 0x2800) return sndram[a - 0x2000];
    if (a >= 0x4000 && a < 0x4020) {
        switch (a) {
        case 0x4008: return opl ? ym3812_read(opl, 0) : 0;
        case 0x4009: return 0;
        case 0x4010: return main2sub[0];
        case 0x4011: return main2sub[1];
        case 0x4012: return sub2main_pending ? 1 : 0;
        case 0x4013: return seibu_coin;
        }
        return 0;
    }
    if (a >= 0x6000 && a < 0x6008) return (a == 0x6000) ? oki_read() : 0;
    return snd_rom ? snd_rom[z80_rom_idx(a)] : 0xFF;
}

// ⛔ DIFFERENZA DA RAIDEN: qui il SEI80BU copre SOLO 0x0000-0x1FFF. Il banco a
// 0x8000-0xFFFF e' in chiaro anche per gli OPCODE (`toki_audio_opcodes_map` lo
// mappa con `bankr`, non attraverso il custom).
static uint8_t tk_z80_op(uint16_t a)
{
    if (a < 0x2000)                return snd_op ? snd_op[a] : 0xFF;
    if (a >= 0x2000 && a < 0x2800) return sndram[a - 0x2000];
    return snd_rom ? snd_rom[z80_rom_idx(a)] : 0xFF;
}

static void tk_z80_wr(uint16_t a, uint8_t v)
{
    if (a >= 0x2000 && a < 0x2800) { sndram[a - 0x2000] = v; return; }
    switch (a) {
    case 0x4000: main2sub_pending = 0; sub2main_pending = 1; return;
    case 0x4001: irq1 = irq2 = 0xff; seibu_irq_update();     return;
    case 0x4002: return;
    case 0x4003: irq2 = 0xff; seibu_irq_update();            return;
    case 0x4007: seibu_z80_bank(v);                          return;
    case 0x4008: tk_opl_write(0, v);                         return;
    case 0x4009: tk_opl_write(1, v);                         return;
    case 0x4018: sub2main[0] = v;                            return;
    case 0x4019: sub2main[1] = v;                            return;
    case 0x401b: return;
    case 0x6000: oki_write(v); tk_oki_n++;                   return;
    }
}

static uint8_t tk_z80_in(uint16_t p) { (void)p; return 0xFF; }
static void    tk_z80_out(uint16_t p, uint8_t v) { (void)p; (void)v; }

static const Z80Bus tk_snd_bus = { tk_z80_rd, tk_z80_wr, tk_z80_in, tk_z80_out, tk_z80_op };

static void tk_audio_init(void)
{
    ym_buf  = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_INTERNAL);
    oki_buf = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_INTERNAL);
    aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!ym_buf || !oki_buf || !aud_out) return;

    if (!opl) opl = ym3812_init(YM_CLOCK, AUD_RATE);
    if (!opl) return;
    ym3812_set_irq_handler(opl, tk_opl_irq, nullptr);
    ym3812_reset_chip(opl);
    oki_reset();

    z80_bus_set(&tk_snd_bus);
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

static void tk_audio_chunk(void)
{
    if (snd_reset_req != aud_reset_done) {
        aud_reset_done = snd_reset_req;
        ResetZ80(&sndcpu);
        sndcpu.IRequest = INT_NONE; sndcpu.IAutoReset = 1; sndcpu.TrapBadOps = 0;
        if (opl) ym3812_reset_chip(opl);
        oki_reset();
        snd_bank = 0;
        irq1 = irq2 = 0xff;
        opl_t1_on = opl_t2_on = false;
        opl_t1_acc = opl_t2_acc = 0;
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
        const uint32_t rq = rst18_req;
        if (rq != aud_rst18_done) { aud_rst18_done = rq; irq2 = 0xdf; tk_cmd_n++; }
        seibu_irq_update();

        opl_timers_advance(8);

        if (sndcpu.IRequest != INT_NONE && (sndcpu.IFF & IFF_1)) {
            IntZ80(&sndcpu, sndcpu.IRequest);
            tk_irq_n++;
        }

        aud_acc += (uint32_t)(((uint64_t)SND_CPU_HZ << 16) / AUD_RATE) * 8;
        const int cyc = (int)(aud_acc >> 16);
        aud_acc &= 0xFFFF;
        ExecZ80(&sndcpu, cyc);
    }

    // ⚠️ DUE puntatori, non uno: update_one scrive buffer[0] E buffer[1] anche
    // se il chip e' mono.
    memset(ym_buf, 0, sizeof(int32_t) * AUD_CHUNK);
    int32_t *b[2] = { ym_buf, ym_buf };
    if (opl) ym3812_update_one(opl, (OPLSAMPLE **)b, AUD_CHUNK);
    oki_update(oki_buf, AUD_CHUNK);

    for (int i = 0; i < AUD_CHUNK; i++) {
        int32_t v = ym_buf[i] * TK_YM_NUM / TK_YM_DEN
                  + oki_buf[i] * TK_OKI_NUM / TK_OKI_DEN;
        if (v >  32767) v =  32767;
        else if (v < -32768) v = -32768;
        aud_out[i * 2] = aud_out[i * 2 + 1] = (int16_t)v;
    }
    audio_pce_write(aud_out, AUD_CHUNK);
#if TK_PROF
    tk_aud_blocchi++;
#endif
    if ((++aud_respiro & 31) == 0) vTaskDelay(1);
}

static void tk_audio_task(void *arg)
{
    (void)arg;
    for (;;) {
        if (!audio_ok) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }
        tk_audio_chunk();
    }
}

// ============================================================ scala + blit
static void tk_scale(void)
{
#if TK_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};      // ⚠️ SEMPRE azzerata
        op.in.buffer          = fb;
        op.in.pic_w           = TK_W; op.in.pic_h   = TK_H;
        op.in.block_w         = TK_W; op.in.block_h = TK_H;
        op.in.block_offset_x  = 0;    op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? TK_OX : 0;
        op.out.block_offset_y = direct ? TK_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = TK_ROT_PPA;          // nessuna rotazione
        op.scale_x            = (float)GW / (float)TK_W;    // 3,0625 = 49/16
        op.scale_y            = (float)GH / (float)TK_H;    // 2,625  = 42/16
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
    const uint32_t xstep = ((uint32_t)TK_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)TK_H << 16) / GH;
    for (int dy = 0; dy < GH; dy++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)dy * ystep) >> 16) * TK_W;
        uint16_t *dst = gamebuf + (size_t)dy * GW;
        uint32_t ux = 0;
        for (int dx = 0; dx < GW; dx++) { dst[dx] = src[ux >> 16]; ux += xstep; }
    }
}

static void tk_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(TK_OX, TK_OY, TK_OX + GW, TK_OY + GH, gamebuf);
}

// ============================================================ testo/errori
static void tk_text_direct(int x, int y, const char *s, uint16_t fg, int SC)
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

#if TK_PROF
// ⭐⭐ LE OTTO RIGHE (banda SINISTRA), e perche' proprio queste:
//   FPS  quadri completati nell'ultimo secondo.
//        ⛔ **Da solo non dice niente**: il ciclo e' a passo FISSO, quindi
//        finche' si sta in pari segna 59,6 comunque. Dice QUANDO si e' rotto,
//        mai quanto margine resta ([[feedback_fps_a_passo_fisso_sono_ciechi]]).
//   CAR  il CARICO: lavoro medio per quadro in % dei 16,8 ms. **E' il numero
//        che risponde a «si deve ottimizzare?»**: 60 largo, 95 al limite,
//        >100 si perdono quadri. Se esce 60, TOKI non va toccato affatto.
//   PIC  il PICCO di un quadro nell'ultimo secondo: la media NASCONDE il picco
//        ([[feedback_misurare_anche_cosa_non_cerchi]]).
//   EMU  `tk_run_frame()` = 68000 + sfondi riga per riga + sprite + testo.
//        ⛔ Qui NON si puo' separare la CPU dal disegno: vedi il blocco in
//        testa al file, accanto a TK_PROF.
//   SCA  la scala del PPA piu' il blit -> se alto, la leva e' il PPA NON
//        BLOCCANTE (su Shinobi valeva 6,6 ms, il 29% del quadro).
//   AUD  blocchi audio/s, attesi **AUD_RATE/AUD_CHUNK = 1000** (AUD_CHUNK qui
//        e' 32, non 64 come su strider/shinobi: il numero atteso e' il DOPPIO,
//        e chi lo legge senza saperlo penserebbe a un task audio a meta').
//   MEM  dove sta `fb` (I = RAM interna, E = PSRAM) · LIB interna libera.
// ⛔ IL CONTO DEVE CHIUDERE: EMU+SCA deve fare CAR x FRAME_US. Se non torna, il
// numero che si sta guardando puo' essere lo STRUMENTO
// ([[feedback_ottimizzare_contando_accessi]] caso 7).
//
// ⚠️ NIENTE `%f` ([[esp32_arduino_no_float_printf]]): la stringa uscirebbe
// VUOTA e l'overlay non comparirebbe affatto. I decimi si fanno a mano.
// ⚠️ Righe lunghe ESATTAMENTE 7 caratteri: `tk_text_direct` disegna un
// rettangolo largo quanto la stringa, e una riga piu' corta lascerebbe in fondo
// i caratteri di quella di prima.
// DOVE: banda NERA di SINISTRA (fx 0..119, perche' TK_OX = 120), **mai dentro
// `fb`** ([[feedback_barra_volume_player_autonomi]]): li' passerebbe dal PPA
// insieme al gioco e sarebbe misurato in pixel di GIOCO. Il conto:
// PF_X 4 + 7 caratteri x 8 x SC2 = 116 <= 119.
#define PF_SC  2
#define PF_X   4                 // 4 + 7*16 = 116 <= TK_OX-1 = 119
#define PF_Y   40
#define PF_DY  26
#define PF_N   8

static uint32_t pf_emu = 0, pf_sca = 0;
static uint32_t pf_picco = 0, pf_quadri = 0, pf_aud0 = 0;
static int64_t  pf_t0 = 0;
static char     pf_riga[PF_N][12];
static uint16_t pf_col[PF_N];
static bool     pf_da_disegnare = false;

static void tk_perf_tick(uint32_t us_emu, uint32_t us_sca)
{
    const uint32_t us_tot = us_emu + us_sca;
    pf_emu += us_emu; pf_sca += us_sca;
    if (us_tot > pf_picco) pf_picco = us_tot;
    pf_quadri++;

    const int64_t ora = esp_timer_get_time();
    if (pf_t0 == 0) { pf_t0 = ora; pf_aud0 = tk_aud_blocchi; return; }
    const int64_t dt = ora - pf_t0;
    if (dt < 1000000) return;                     // una volta al secondo

    const uint32_t n     = pf_quadri ? pf_quadri : 1;
    const uint32_t fps10 = (uint32_t)((uint64_t)pf_quadri * 10000000ULL / (uint64_t)dt);
    const uint32_t med   = (pf_emu + pf_sca) / n;
    uint32_t car = (uint32_t)((uint64_t)med * 100ULL / (uint64_t)FRAME_US);
    uint32_t aud = (uint32_t)((uint64_t)(tk_aud_blocchi - pf_aud0) * 1000000ULL / (uint64_t)dt);
    uint32_t e10 = pf_emu / n / 100, s10 = pf_sca / n / 100, p10 = pf_picco / 100;
    if (car > 999) car = 999;
    if (aud > 9999) aud = 9999;
    if (e10 > 999) e10 = 999;  if (s10 > 999) s10 = 999;  if (p10 > 999) p10 = 999;

    pf_emu = pf_sca = 0; pf_picco = 0; pf_quadri = 0;
    pf_t0  = ora; pf_aud0 = tk_aud_blocchi;

    // ⭐ verde con margine, giallo sopra l'85%, rosso quando si perdono quadri:
    // il colore si legge da lontano, il numero no.
    const uint16_t c = (car >= 100) ? 0xF800 : (car >= 85 ? 0xFFE0 : 0x07E0);
    char n0[12], n1[12], n2[12], n3[12], n4[12], n5[12], n6[12], n7[12];
    snprintf(n0, sizeof n0, "FPS%2lu.%lu", (unsigned long)(fps10 / 10), (unsigned long)(fps10 % 10));
    snprintf(n1, sizeof n1, "CAR%3lu%%",   (unsigned long)car);
    snprintf(n2, sizeof n2, "PIC%2lu.%lu", (unsigned long)(p10 / 10), (unsigned long)(p10 % 10));
    snprintf(n3, sizeof n3, "EMU%2lu.%lu", (unsigned long)(e10 / 10), (unsigned long)(e10 % 10));
    snprintf(n4, sizeof n4, "SCA%2lu.%lu", (unsigned long)(s10 / 10), (unsigned long)(s10 % 10));
    snprintf(n5, sizeof n5, "AUD%4lu",     (unsigned long)aud);
    snprintf(n6, sizeof n6, "MEM  %c ",    fb_interno ? 'I' : 'E');
    snprintf(n7, sizeof n7, "LIB%3luK",    (unsigned long)(tk_lib_kb > 999 ? 999 : tk_lib_kb));

    const char *nuove[PF_N] = { n0, n1, n2, n3, n4, n5, n6, n7 };
    const uint16_t colori[PF_N] = { c, c, 0xFFFF, 0xFFFF, 0xFFFF,
                                    0x07FF, 0xFFE0, 0xFFE0 };
    // ⭐ Si aggiorna SOLO cio' che e' cambiato: il PPA non tocca la banda, che
    // resta com'era fra un quadro e l'altro. Costo a regime: quasi zero.
    for (int i = 0; i < PF_N; i++) {
        if (!strcmp(nuove[i], pf_riga[i]) && pf_col[i] == colori[i]) continue;
        strncpy(pf_riga[i], nuove[i], sizeof pf_riga[i] - 1);
        pf_col[i] = colori[i];
        pf_da_disegnare = true;
    }
    // ⛔⛔ QUI SI MISURA E BASTA. Da quando il PPA e' NON BLOCCANTE, disegnare
    // adesso vorrebbe dire toccare la banda del pannello mentre l'acceleratore
    // sta ancora scrivendo il rettangolo del gioco — e le sincronizzazioni della
    // cache lavorano su righe INTERE, che lo attraversano. Il disegno lo fa
    // tk_perf_disegna(), chiamata dal ciclo DOPO tk_ppa_attendi().
}

// Disegna l'overlay se c'e' qualcosa di nuovo. Da chiamare quando il pannello
// non e' in uso dal PPA (vedi tk_ppa_attendi).
static void tk_perf_disegna(void)
{
    if (!pf_da_disegnare) return;
    pf_da_disegnare = false;
    for (int i = 0; i < PF_N; i++)
        if (pf_riga[i][0])
            tk_text_direct(PF_X, PF_Y + i * PF_DY, pf_riga[i], pf_col[i], PF_SC);
}
#endif  // TK_PROF

static void tk_fatal(const char *msg)
{
    lcd.clear_fb_black();
    tk_text_direct(60, 200, TR("TOKI - ERRORE", "TOKI - ERROR"), 0xF800, 4);
    tk_text_direct(60, 280, msg, 0xFFFF, 2);
    tk_text_direct(60, 340, TR("Lanciare romconv_toki.py e copiare", "Run romconv_toki.py and copy"), 0x8C51, 2);
    tk_text_direct(60, 370, TR("la cartella toki in /toki/ sulla SD.", "the toki folder to /toki/ on the SD."), 0x8C51, 2);
    tk_text_direct(60, 430, TR("FIRE = torna al menu", "FIRE = back to menu"), 0xFFE0, 2);
    uint8_t prev = bt_get_buttons();
    for (;;) {
        const uint8_t b = bt_get_buttons(), e = b & ~prev; prev = b;
        if (e & (B_FIRE | B_START)) break;
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    esp_restart();
}

// ============================================================ caricamento
static bool tk_load(char *err, size_t errlen)
{
    if (!sd_mount_ready()) { snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED")); return false; }

    struct { const char *path; uint8_t **buf; size_t len; } F[] = {
        { "/sdcard/toki/code.bin",  &prg,       ROM_SIZE   },
        { "/sdcard/toki/snd.bin",   &snd_rom,   SND_SIZE   },
        { "/sdcard/toki/sndop.bin", &snd_op,    SNDOP_SIZE },
        { "/sdcard/toki/oki.bin",   &oki_rom,   OKI_SIZE   },
        { "/sdcard/toki/chars.bin", &gfx_chars, CHARS_SIZE },
        { "/sdcard/toki/spr.bin",   &gfx_spr,   SPR_SIZE   },
        { "/sdcard/toki/bg1.bin",   &gfx_bg1,   BG_SIZE    },
        { "/sdcard/toki/bg2.bin",   &gfx_bg2,   BG_SIZE    },
    };
    for (auto &f : F) {
        *f.buf = (uint8_t *)heap_caps_malloc(f.len, MALLOC_CAP_SPIRAM);
        if (!*f.buf) { snprintf(err, errlen, TR("PSRAM ESAURITA", "PSRAM FULL")); return false; }
        memset(*f.buf, 0, f.len);
        if (sd_read_exact(f.path, *f.buf, f.len) != (int)f.len) {
            snprintf(err, errlen, TR("MANCA/ERRATO %s", "MISSING/BAD %s"), f.path);
            return false;
        }
        vTaskDelay(1);          // respiro fra un file e l'altro (sono 4,9 MB)
    }
    return true;
}

static bool tk_alloc(char *err, size_t errlen)
{
    // ⭐⭐ Prima le cose PICCOLE E CALDE senza ripiego, poi il framebuffer
    // ([[feedback_audio_muto_e_ram_interna]]). Somma in RAM INTERNA: 56+2+2+2+2+
    // 2+0,1+2 = ~68 KB, piu' 2 KB di LUT.
    struct { uint8_t **p; size_t n; } I[] = {
        { &ram, RAM_SIZE }, { &sprbuf, SPRRAM_SIZE }, { &palram, PALRAM_SIZE },
        { &bg1ram, VRAM_SIZE }, { &bg2ram, VRAM_SIZE }, { &fgram, VRAM_SIZE },
        { &scrollram, SCROLL_SIZE }, { &sndram, SNDRAM_SIZE },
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
// TokiInputList: DrvInps[0] bit 0-5 = giocatore 1 (su/giu/sinistra/destra e i
// due pulsanti), bit 8-13 = giocatore 2; DrvInps[1] bit 2 = servizio,
// bit 3 = START 1, bit 4 = START 2. **Attivi BASSI**: si parte da 0xFFFF e si
// azzera il bit premuto.
// ⚠️ IL GETTONE NON PASSA DA QUI: su hardware Seibu lo legge il Z80 sonoro
// (0x4013), ed e' un IMPULSO breve — vedi tk_audio_chunk.
static void tk_read_inputs(void)
{
    const uint8_t b = bt_get_buttons();
    uint16_t p = 0xFFFF;
    if (b & B_UP)    p &= ~0x0001;
    if (b & B_DOWN)  p &= ~0x0002;
    if (b & B_LEFT)  p &= ~0x0004;
    if (b & B_RIGHT) p &= ~0x0008;
    if (b & B_FIRE)  p &= ~0x0010;   // colpo
    if (b & B_EXTRA) p &= ~0x0020;   // salto
    in_port[0] = p;

    uint16_t s = 0xFFFF;
    if (b & B_START) s &= ~0x0008;   // START 1
    in_port[1] = s;

    tk_coin_tick((b & B_COIN) != 0);
}

// ============================================================ esecuzione CPU
// DrvFrame() di d_toki.cpp: 256 fette; i fondali si disegnano UNA RIGA PER
// FETTA (righe 0..223 nelle fette 16..239), gli sprite e il testo alla fine.
// L'IRQ di vblank e' di livello 1 e si alza all'ultima fetta.
static void tk_run_frame(void)
{
    const int per_slice = CYC_FRAME / INTERLEAVE;

    // gli scroll si rileggono a ogni riga: e' il punto di tutto l'esercizio
    for (int i = 0; i < INTERLEAVE; i++) {
        m68k_execute(per_slice);

        if (i >= 16 && i < 240) {
            const int line = i - 16;
            const int bgx = scroll_val(0x05, 0x06), bgy = scroll_val(0x0d, 0x0e);
            const int fgx = scroll_val(0x15, 0x16), fgy = scroll_val(0x1d, 0x1e);
            // l'ordine dei due piani lo decide un bit dei registri
            if (vram_w(scrollram, 0x28) & 0x0100) {
                draw_bg_line(bg1ram, gfx_bg1, false, 0x200, bgx, bgy + 16, line);
                draw_bg_line(bg2ram, gfx_bg2, true,  0x300, fgx, fgy + 16, line);
            } else {
                draw_bg_line(bg2ram, gfx_bg2, false, 0x300, fgx, fgy + 16, line);
                draw_bg_line(bg1ram, gfx_bg1, true,  0x200, bgx, bgy + 16, line);
            }
        }

        if (i == INTERLEAVE - 1) m68k_set_irq(1);
    }

    draw_sprites();
    draw_text();
    tk_draw_vol_bar();          // sopra a tutto, ultima cosa dentro fb

    // gli sprite si latchano a fine quadro (BUFFERED_SPRITERAM16)
    memcpy(sprbuf, ram + SPRRAM_OFF, SPRRAM_SIZE);
}

// ============================================================ task
static void tk_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };

    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)TK_W * TK_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();
    tk_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                   TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    if (!tk_alloc(err, sizeof(err))) tk_fatal(err);
    if (!tk_load(err, sizeof(err)))  tk_fatal(err);
    tk_audio_init();

    // ⭐⭐ lo stack del task audio si PRENOTA prima del framebuffer: e' l'unica
    // cosa senza ripiego in PSRAM ([[feedback_stack_task_prenotato_per_primo]]).
    // ⚠️ In ESP-IDF la profondita' e' in BYTE, non in word.
    if (audio_ok) {
        bool creato = false;
#if configSUPPORT_STATIC_ALLOCATION
        tk_aud_stack = (StackType_t *)heap_caps_malloc(TK_AUD_STACK, MALLOC_CAP_INTERNAL);
        if (tk_aud_stack)
            creato = (xTaskCreateStaticPinnedToCore(tk_audio_task, "tk_audio", TK_AUD_STACK,
                                                    nullptr, 5, tk_aud_stack, &tk_aud_tcb, 0) != nullptr);
#endif
        if (!creato)
            creato = (xTaskCreatePinnedToCore(tk_audio_task, "tk_audio", TK_AUD_STACK,
                                              nullptr, 5, nullptr, 0) == pdPASS);
        if (!creato) audio_ok = false;
    }

    // ⭐⭐⭐ IL MARGINE, E PERCHE' QUI VALE 40 E NON 48 (2026-08-26, MISURATO).
    // L'overlay sul cabinato ha detto **MEM E · LIB 159K**: il framebuffer
    // (256x224x2 = **112 KB**) finiva in PSRAM perche' la guardia pretendeva
    // `112 + 48 = 160` KB liberi e ce n'erano **159**. Un chilobyte.
    // Il prezzo di quel chilobyte era **SCA 6,0 ms per quadro**, cioe' il
    // `esp_cache_msync` di 114.688 byte verso la PSRAM — 18,8 cicli per byte,
    // l'ordine di grandezza gia' misurato su POPEYE ([[feedback_ottimizzare_contando_accessi]]
    // caso 6: oltre i ~120 KB ogni quadro si paga due volte, a scriverlo e a
    // riversarlo, e il costo NON compare dove lo si cerca).
    // ⚠️ 40 non e' un numero tirato: con 159 liberi e 112 presi restano **47 KB**,
    // cioe' praticamente il margine di 48 che era stato scelto il 2026-08-13 per
    // tutti i giochi ([[feedback_audio_muto_e_ram_interna]]). Non si sta
    // rinunciando alla riserva: si sta togliendo un arrotondamento che la
    // rendeva irraggiungibile per un pelo.
    // ⚠️ E l'audio e' gia' servito PRIMA di qui (init + stack del task sopra),
    // quindi questi 112 KB non possono toglierglieli.
    const size_t free_int_kb = heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024;
    if (free_int_kb > fb_sz / 1024 + 40)
        fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    // ⚠️ Puo' comunque fallire: `heap_caps_get_free_size` e' il TOTALE libero,
    // NON il blocco contiguo piu' grande, e 112 KB di fila potrebbero non
    // esserci per frammentazione. Non e' un problema — sotto c'e' il ripiego in
    // PSRAM, e la riga **MEM** dell'overlay dice quale dei due e' toccato:
    // «non e' sceso» resta distinguibile da «non ci stava».
    fb_interno = (fb != nullptr);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    if (!fb || !gamebuf) esp_restart();
    memset(fb, 0, fb_sz); memset(gamebuf, 0, gb_sz);
    (void)fb_interno;
#if TK_PROF
    tk_lib_kb = (uint32_t)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024);
#endif

    pal_rebuild();

#if TK_HAS_PPA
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
            cbs.on_trans_done = tk_ppa_done;
            ppa_async = (ppa_client_register_event_callbacks(ppa, &cbs) == ESP_OK);
        }
    }
    panel_fb = lcd.get_frame_buffer();
#endif

    // ⚠️ m68k_set_tables() PRIMA di m68k_init(): la tabella dei salti e'
    // allocata da noi, e chi cambia la memoria dichiara che va rifatta
    // ([[feedback_init_una_volta_sola_vs_rientro]]).
    m68k_bus_set(&TK_BUS);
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

        tk_read_inputs();
#if TK_PROF
        // ⚠️ I tempi si prendono QUI, PRIMA dell'attesa di pacing in fondo al
        // ciclo: dopo, il totale sarebbe sempre FRAME_US e non direbbe niente
        // ([[feedback_fps_a_passo_fisso_sono_ciechi]] punto 3).
        const int64_t p_w0 = esp_timer_get_time();
#endif
        // ⚡⚡ QUI si aspetta il PPA avviato alla FINE del quadro precedente.
        // ⛔ E STA PRIMA DI tk_run_frame, non dopo come su strider: qui
        // `tk_run_frame()` **disegna gia' dentro `fb`** (una riga di sfondo per
        // fetta, 256 volte), e `fb` e' proprio cio' che il PPA sta leggendo.
        // Metterla dov'e' su strider vorrebbe dire scrivere il quadro nuovo
        // sopra quello in lettura.
        tk_ppa_attendi();
#if TK_PROF
        // ora il pannello e' libero: si puo' scrivere nella banda nera
        tk_perf_disegna();
        const int64_t p_a = esp_timer_get_time();
#endif
        tk_run_frame();
#if TK_PROF
        const int64_t p_b = esp_timer_get_time();
#endif
        tk_scale();             // ⚡ avvia il PPA e torna subito
        tk_flush();             // no-op quando il PPA scrive sul pannello
#if TK_PROF
        const int64_t p_c = esp_timer_get_time();
        // ⭐ L'attesa del PPA finisce in SCA insieme all'avvio: cosi' **SCA
        // misura quanto il PPA costa DAVVERO al core**. Se la sovrapposizione
        // funziona deve crollare vicino a zero; se restasse alta vorrebbe dire
        // che il PPA e' piu' lento di un quadro di emulazione — e il numero lo
        // direbbe, invece di lasciarlo indovinare.
        tk_perf_tick((uint32_t)(p_b - p_a),
                     (uint32_t)((p_c - p_b) + (p_a - p_w0)));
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

void toki_start(void)
{
    xTaskCreatePinnedToCore(tk_task, "toki", 16384, nullptr, 5, nullptr, 1);
}

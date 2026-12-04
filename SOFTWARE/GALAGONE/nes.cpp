// ============================================================================
// nes.cpp — guscio CABINATONE per il motore nofrendo. Vedi nes.h.
//
// ⭐⭐ TRASCRITTO dal guscio che GIA' GIRA su questa console: `supxevs.cpp`.
//    Geometria, scala col PPA, ripiego software di Bresenham, barra del volume
//    dentro `fb`, task audio sul core 0, pacing free-run a tempo assoluto,
//    indicatore permanente, uscita col long-press di START: tutto uguale, con
//    le stesse motivazioni. Cambiano solo le tre cose che il motore impone e
//    che sono marcate una per una ([[feedback_porta_non_riprogettare]]).
// ============================================================================
#include <Arduino.h>
#include "lingua.h"   // TR(): scritta di caricamento in italiano / inglese
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_cache.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#if __has_include("driver/ppa.h")
  #include "driver/ppa.h"
  #define NES_HAS_PPA 1
#else
  #define NES_HAS_PPA 0
#endif

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "font8x8.h"
#include "sd_rom.h"
#include "audio_pce.h"
#include "nes.h"

extern "C" {
#include "machines/nes/nofrendo/noftypes.h"
#include "machines/nes/nofrendo/bitmap.h"
#include "machines/nes/nofrendo/event.h"
#include "machines/nes/nofrendo/gui.h"
#include "machines/nes/nofrendo/log.h"
#include "machines/nes/nofrendo/nofconfig.h"
#include "machines/nes/nofrendo/nofrendo.h"
#include "machines/nes/nofrendo/osd.h"
#include "machines/nes/nofrendo/vid_drv.h"
#include "machines/nes/nofrendo/nes/nes.h"
#include "machines/nes/nofrendo/nes/nes_region.h"
#include "machines/nes/nofrendo/nes/nesinput.h"
}

#include "machines/nes/nes_giochi.h"

// ⭐⭐ L'IDE compila tutto a **-Os**. Qui passano il ciclo di gioco, la
//    conversione dei 61.440 pixel e il blit; il motore ha le sue pragma.
#pragma GCC optimize("O2")

extern jd9165_lcd lcd;

#define B_LEFT  0x01
#define B_RIGHT 0x02
#define B_UP    0x04
#define B_DOWN  0x08
#define B_FIRE  0x10                  // pulsante B del NES (corsa / fuoco)
#define B_START 0x20
#define B_COIN  0x40                  // = SELECT del NES
#define B_EXTRA 0x80                  // pulsante A del NES (salto)

// ---------------------------------------------------------------- schermo
// ⭐ Identica a supxevs, e per le stesse ragioni: il quadro NES e' 256x240
//    LANDSCAPE, 600 e' tutta l'altezza del pannello, 800x600 e' **4:3** cioe'
//    l'aspetto di un televisore (i pixel del NES non sono quadrati), e i due
//    fattori 3,125 e 2,5 sono multipli esatti di 1/16, la grana del PPA.
#define NESX_W 256
#define NESX_H 240
#define SW     800
#define SH     600
#define NES_OX ((LCD_H_RES - SW) / 2)   // 112
#define NES_OY ((LCD_V_RES - SH) / 2)   // 0

// ---------------------------------------------------------------- timing
// ⭐⭐ FREE-RUN a tempo assoluto, come supxevs. ⛔ Il periodo NON e' fisso:
//    lo detta la REGIONE del gioco — 20.000 us su PAL (50 Hz), 16.667 su NTSC.
//    Non e' estetica: l'APU produce `sample_rate / refresh_rate` campioni a
//    quadro, quindi se il ritmo dei quadri non e' quello della regione il ring
//    audio si svuota o trabocca, e si sente.
static int64_t NES_PERIOD_US = 20000;

// ⭐ INDICATORE a schermo (fps, dove sta `fb`, chi ha scalato, regione).
//    **SPENTO** su richiesta dell'utente (21/09). Non e' stato cancellato: e'
//    lo strumento permanente che evita i flash diagnostici, e si riaccende
//    mettendo 1 ([[feedback_fps_a_passo_fisso_sono_ciechi]]).
#define NES_OVERLAY 0
#define NES_MAX_CATCHUP 4
#define NES_RESYNC_US   100000

// ---------------------------------------------------------------- stato
static const nes_gioco_t *gioco = nullptr;
// ⚠️ 128 e non 320: `/sdcard/nes/` piu' il nome piu' lungo dei quattro fa 58
//    caratteri. Ogni byte di `.bss` qui e' tolto agli altri trenta giochi
//    ([[fm_c_lfo_pm_table_128kb_ram]]).
static char rom_path[96];
static char sav_path[96];

static uint16_t *fb      = nullptr;   // 256x240 RGB565, uscita della conversione
static bool      fb_interna = false;
static uint16_t *gamebuf = nullptr;   // 800x600 scalato
static size_t    fb_sz = 0, gb_sz = 0;

static uint16_t  pal_lut[256];        // indice di tavolozza -> RGB565 NATIVO
static uint8_t   nes_keys = 0;        // pulsanti, campionati UNA volta per quadro

static nes_t    *macchina = nullptr;
static volatile bool quadro_nuovo = false;

#if NES_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
static bool ppa_ok = false;
static bool scaled_by_ppa = false;
#endif

// ============================================================ testo diretto
static void nes_text_direct(int x, int y, const char *s, uint16_t fg, int SC)
{
    uint16_t *dst = (uint16_t *)lcd.get_frame_buffer();
    if (!dst) return;
    for (; *s; s++, x += 8 * SC) {
        char ch = *s;
        if (ch < 0x20 || ch > 0x7E) ch = 0x20;
        const uint8_t *g = FONT8X8[ch - 0x20];
        for (int r = 0; r < 8; r++)
            for (int c = 0; c < 8; c++)
                if (g[r] & (1 << c))
                    for (int dy = 0; dy < SC; dy++)
                        for (int dx = 0; dx < SC; dx++) {
                            const int px = x + c * SC + dx, py = y + r * SC + dy;
                            if (px >= 0 && px < LCD_H_RES && py >= 0 && py < LCD_V_RES)
                                dst[(size_t)py * LCD_H_RES + px] = fg;
                        }
    }
}

static void nes_fatal(const char *msg)
{
    lcd.clear_fb_black();
    // ⚠️ scala 3, non 1: un messaggio che l'utente deve leggere in piedi a un
    //    metro dal mobile ([[feedback_overlay_caratteri_grandi]]).
    nes_text_direct(40, LCD_V_RES / 2 - 12, msg, 0xF800, 3);
    for (;;) vTaskDelay(pdMS_TO_TICKS(1000));
}

// ============================================================ barra volume
// ⭐ Dentro `fb`, come ULTIMA cosa del quadro: cosi' passa per la scala e il
//    blit insieme al gioco e non puo' lampeggiare. Il pannello di questo gioco
//    e' DRITTO (ROT0), quindi la barra va in alto dentro il quadro — come
//    ghouls e pang, non come i verticali ([[feedback_barra_volume_player_autonomi]]).
static void nes_draw_vol_bar(void)
{
    if (!bt_vol_mode()) return;
    const int BW = 200, BH = 9, BX = (NESX_W - BW) / 2, BY = 4;
    const int vfill = BW * bt_vol_pct() / 100;
    for (int y = 0; y < BH; y++) {
        uint16_t *row = fb + (size_t)(BY + y) * NESX_W + BX;
        for (int x = 0; x < BW; x++) {
            const bool bordo = (y < 1 || y >= BH - 1 || x < 1 || x >= BW - 1);
            row[x] = bordo ? 0xFFFF : (x < vfill ? 0x07E0 : 0x2104);
        }
    }
}

// ============================================================ scala e blit
static void nes_scale(void)
{
#if NES_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        // ⚠️ struct SEMPRE azzerata: con rotation_angle non inizializzato il
        //    driver fa abort() invece di tornare errore.
        ppa_srm_oper_config_t op = {};
        op.in.buffer       = fb;
        op.in.pic_w        = NESX_W; op.in.pic_h   = NESX_H;
        op.in.block_w      = NESX_W; op.in.block_h = NESX_H;
        op.in.srm_cm       = PPA_SRM_COLOR_MODE_RGB565;
        // ⛔⛔ USCITA IN `gamebuf`, NON dentro il framebuffer del pannello:
        //    scriverci dentro col PPA sembra gratis ma su questa scheda
        //    l'immagine non arriva a video. Misurato durante Xevious.
        op.out.buffer      = gamebuf;
        op.out.buffer_size = gb_sz;
        op.out.pic_w       = SW;     op.out.pic_h  = SH;
        op.out.srm_cm      = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle  = PPA_SRM_ROTATION_ANGLE_0;   // il NES e' landscape
        op.scale_x         = (float)SW / (float)NESX_W;  // 3,125
        op.scale_y         = (float)SH / (float)NESX_H;  // 2,5
        op.mode            = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) {
            scaled_by_ppa = true; return;
        }
        // ⛔ NON si spegne il PPA per sempre: un solo fallimento condannerebbe
        //    ogni quadro successivo al ripiego software, in silenzio.
    }
#endif
    // Riserva software: Bresenham, niente divisioni per pixel e niente tabella
    // statica (in un binario con dieci emulatori il .bss resta occupato anche
    // mentre gira un altro gioco).
    for (int y = 0; y < SH; y++) {
        const uint16_t *src = fb + (size_t)((y * NESX_H) / SH) * NESX_W;
        uint16_t *dst = gamebuf + (size_t)y * SW;
        int err = 0, sx = 0;
        for (int x = 0; x < SW; x++) {
            dst[x] = src[sx];
            err += NESX_W;
            while (err >= SW) { err -= SW; sx++; }
        }
    }
#if NES_HAS_PPA
    scaled_by_ppa = false;
#endif
}

// ⚠️ QUESTA CHIAMATA E' CIO' CHE FA COMPARIRE IL QUADRO. Non "ottimizzarla" via.
static void nes_flush(void)
{
    // il writeback serve SOLO se a riempire gamebuf e' stata la CPU: farlo dopo
    // il PPA (che scrive in DMA) cancellerebbe il quadro appena scalato.
#if NES_HAS_PPA
    if (!scaled_by_ppa)
#endif
        esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(NES_OX, NES_OY, NES_OX + SW, NES_OY + SH, gamebuf);
}

// ============================================================ AUDIO
// L'APU di nofrendo non tiene un ring: riempie un buffer su richiesta, tanti
// campioni quanti ne consuma un quadro. Il ring lo mettiamo qui, fra chi
// produce (il task emulazione, dentro custom_blit) e chi consuma (il task
// audio sul core 0), esattamente come fa nes_vs per supxevs.
#define AUD_CHUNK   64                 // 2 ms per blocco a 32 kHz
#define AUD_RING    4096               // potenza di due
// ⭐ Guadagno: nofrendo esce gia' a fondo scala a 16 bit (picco misurato
//    sull'harness: 24.579 su Kirby, 12.998 su SMB). NON si moltiplica: si
//    attenua, o si clipperebbe. 3/4 lascia margine ai picchi di Kirby e tiene
//    la stessa loudness degli altri giochi del progetto.
#define AUD_NUM     3
#define AUD_DEN     4

static int16_t *aud_out  = nullptr;
static short   *aud_ring = nullptr;
// ⛔ `volatile`: scrive il task emulazione (core 1), legge il task audio
//    (core 0). Senza, il compilatore tiene gli indici nei registri e l'altro
//    core vede un buffer fermo — si sentirebbe come un vuoto.
static volatile uint16_t aud_r = 0, aud_w = 0;

static void nes_audio_push(const short *src, int n)
{
    // ⛔ La guardia NON e' pleonastica: `aud_ring` sta in RAM INTERNA e non ha
    //    ripiego, quindi la sua allocazione PUO' fallire. Senza questa riga si
    //    scriveva dentro un puntatore NULL — schermata ciano sul cabinato.
    if (!aud_ring) return;
    for (int i = 0; i < n; i++) {
        const uint16_t nw = (uint16_t)((aud_w + 1) & (AUD_RING - 1));
        if (nw == aud_r) break;          // pieno: meglio un campione di troppo
        aud_ring[aud_w] = src[i];
        aud_w = nw;
    }
}

static int nes_audio_pop(short *dst, int n_max)
{
    int n = 0;
    while (n < n_max && aud_r != aud_w) {
        dst[n++] = aud_ring[aud_r];
        aud_r = (uint16_t)((aud_r + 1) & (AUD_RING - 1));
    }
    return n;
}

static void nes_audio_task(void *arg)
{
    (void)arg;
    audio_pce_begin();
    short mono[AUD_CHUNK];
    int16_t ultimo = 0;
    for (;;) {
        const int got = nes_audio_pop(mono, AUD_CHUNK);
        for (int i = 0; i < got; i++) {
            int v = (int)mono[i] * AUD_NUM / AUD_DEN;
            if (v >  32767) v =  32767;
            if (v < -32768) v = -32768;
            ultimo = (int16_t)v;
            aud_out[i * 2] = aud_out[i * 2 + 1] = ultimo;
        }
        // ⛔ Se il ring e' vuoto NON si scrivono ZERI: un gradino a fondo scala
        //    in mezzo all'onda e' lo schiocco gia' pagato sullo SPINNERINO.
        for (int i = got; i < AUD_CHUNK; i++) {
            ultimo = (int16_t)(ultimo - ultimo / 16);
            aud_out[i * 2] = aud_out[i * 2 + 1] = ultimo;
        }
        // la write BLOCCA finche' il DMA non ha consumato: e' il nostro orologio
        audio_pce_write(aud_out, AUD_CHUNK);
    }
}

// ============================================================ OSD di nofrendo
// Sono le funzioni che il motore pretende dall'ambiente. Stessa forma del
// guscio ESP32-S3 di riferimento, con le differenze che questa console impone.

extern "C" void *mem_alloc(int size, bool prefer_fast_memory)
{
    // ⭐ La RAM INTERNA e' la risorsa scarsa di questa scheda (~300 KB in tutto,
    //    e sopra ci vivono i buffer DMA dell'I2S e gli stack dei task). Ci vanno
    //    SOLO i blocchi piccoli e caldi; PRG e CHR — che sono i blocchi grossi,
    //    fino a 768 KB su Kirby — vanno in PSRAM, ed e' una scelta MISURATA:
    //    il banco offline conta ~16.000 byte di CHR per quadro, meno di un
    //    milione al secondo ([[feedback_ottimizzare_contando_accessi]]).
    void *p = nullptr;
    if (prefer_fast_memory && size <= 16384)
        p = heap_caps_malloc(size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!p)
        p = heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
    if (!p)
        p = heap_caps_malloc(size, MALLOC_CAP_8BIT);
    return p;
}

static int nes_vid_init(int w, int h)    { (void)w; (void)h; return 0; }
static void nes_vid_shutdown(void)       { }
static int nes_vid_setmode(int w, int h) { (void)w; (void)h; return 0; }

// ⭐ La conversione indice->RGB565 si paga QUI, alla scrittura della tavolozza
//    (poche decine di volte per quadro), non per pixel. E' la stessa mossa che
//    ha risolto gli fps del NeoGeo.
// ⚠️ RGB565 **NATIVO**, senza byte-swap: il pannello del CABINATONE e' MIPI DSI
//    e vuole i valori diritti (il byte-swap serve allo ST7789 su SPI dello
//    SPINNERINO).
static void nes_vid_setpalette(rgb_t *pal)
{
    for (int i = 0; i < 256; i++)
        pal_lut[i] = (uint16_t)(((pal[i].r & 0xF8) << 8) |
                                ((pal[i].g & 0xFC) << 3) |
                                 (pal[i].b >> 3));
}

static void nes_vid_clear(uint8_t color)
{
    if (fb) {
        const uint16_t c = pal_lut[color];
        for (size_t i = 0; i < (size_t)NESX_W * NESX_H; i++) fb[i] = c;
    }
}

// ⛔⛔⛔ DEVE restituire un bitmap VERO, e qui ci e' costato uno schermo ciano.
//    Avevo scritto «con un custom_blit installato non la chiama nessuno» e
//    restituivo `nullptr`. E' falso: la chiama `vid_findmode()` durante
//    l'inizializzazione (`vid_drv.c`), e subito dopo fa
//        nofrendo_log_printf(... screen->width, screen->height)
//    cioe' dereferenzia `screen` SENZA controllarlo -> panic, ciano, riavvio.
//    Nel banco offline non si vedeva perche' li' `lock_write` restituisce un
//    buffer vero: era l'UNICA differenza fra il banco e il firmware su questa
//    funzione ([[feedback_esistere_non_e_funzionare]]: che una funzione esista
//    e compili non dice che faccia quello che il chiamante si aspetta).
// ⚠️ Il buffer sta in PSRAM: nessuno ci disegna davvero (la PPU disegna nel
//    `primary_buffer` di nofrendo e noi leggiamo quello in custom_blit), serve
//    solo perche' l'inizializzazione abbia un bitmap valido da misurare.
static uint8_t  *idx_buf = nullptr;     // 256x240 indici di tavolozza
static bitmap_t *idx_bmp = nullptr;

static bitmap_t *nes_vid_lockwrite(void)
{
    if (!idx_buf) return nullptr;
    idx_bmp = bmp_createhw(idx_buf, NESX_W, NESX_H, NESX_W);
    return idx_bmp;
}

static void nes_vid_freewrite(int n, rect_t *r)
{
    (void)n; (void)r;
    if (idx_bmp) bmp_destroy(&idx_bmp);   // o si perde la struct a ogni giro
}

// ⭐ Il cuore: il motore consegna il quadro come INDICI di tavolozza, con il
//    passo del buffer (272, non 256 — c'e' il margine che serve alla PPU).
//    Qui si converte in RGB565 dentro `fb`, e si genera l'audio del quadro.
static void nes_vid_customblit(bitmap_t *bmp, int num_dirties, rect_t *dirty_rects)
{
    (void)num_dirties; (void)dirty_rects;
    if (!fb || !bmp) return;

    // ⛔ RIGA PER RIGA con `line[y]`: leggere 61.440 byte contigui da line[0]
    //    darebbe l'immagine INCLINATA di 16 px a riga, perche' il passo e' 272.
    for (int y = 0; y < NESX_H; y++) {
        const uint8_t *src = bmp->line[y];
        uint16_t *dst = fb + (size_t)y * NESX_W;
        for (int x = 0; x < NESX_W; x++) dst[x] = pal_lut[src[x]];
    }

    quadro_nuovo = true;
}

static viddriver_t nes_driver = {
    "CABINATONE",        /* name        */
    nes_vid_init,        /* init        */
    nes_vid_shutdown,    /* shutdown    */
    nes_vid_setmode,     /* set_mode    */
    nes_vid_setpalette,  /* set_palette */
    nes_vid_clear,       /* clear       */
    nes_vid_lockwrite,   /* lock_write  */
    nes_vid_freewrite,   /* free_write  */
    nes_vid_customblit,  /* custom_blit */
    false                /* invalidate  */
};

extern "C" void osd_getvideoinfo(vidinfo_t *info)
{
    info->default_width  = NESX_W;
    info->default_height = NESX_H;
    info->driver         = &nes_driver;
}

extern "C" void osd_getsoundinfo(sndinfo_t *info)
{
    // ⛔⛔ 32.000 Hz e non altro: e' il rate a cui `audio.cpp` apre l'I2S di
    //    questa console, e col driver nuovo la `i2s_set_sample_rates` non ha
    //    effetto ([[spinnerino_audio_i2s_32khz]]).
    info->sample_rate = 32000;
    info->bps         = 16;
}

static void (*apu_riempi)(void *buffer, int size) = nullptr;

extern "C" void osd_setsound(void (*playfunc)(void *buffer, int size))
{
    apu_riempi = playfunc;
}

// ---------------------------------------------------------------- ingressi
// ⛔⛔ NIENTE filtro `bt_is_connected()`: senza un pad BLE appaiato azzererebbe
//    anche i tasti della plancia del mobile. E' il difetto del «non funziona il
//    COIN» di GYRUSS ([[feedback_guardia_sbagliata_sull_input]]).
static void nes_premi(int ev, int giu)
{
    event_t f = event_get(ev);
    if (f) f(giu ? INP_STATE_MAKE : INP_STATE_BREAK);
}

extern "C" void osd_getinput(void)
{
    static uint8_t prec = 0;
    const uint8_t b = nes_keys;
    const uint8_t chg = (uint8_t)(b ^ prec);
    prec = b;
    if (!chg) return;

    // ⚠️ Si mandano solo i FRONTI: nofrendo lavora a eventi make/break, non a
    //    stato. Mandare lo stato a ogni quadro riempirebbe la coda di eventi.
    if (chg & B_LEFT)  nes_premi(event_joypad1_left,   b & B_LEFT);
    if (chg & B_RIGHT) nes_premi(event_joypad1_right,  b & B_RIGHT);
    if (chg & B_UP)    nes_premi(event_joypad1_up,     b & B_UP);
    if (chg & B_DOWN)  nes_premi(event_joypad1_down,   b & B_DOWN);
    if (chg & B_EXTRA) nes_premi(event_joypad1_a,      b & B_EXTRA);
    if (chg & B_FIRE)  nes_premi(event_joypad1_b,      b & B_FIRE);
    if (chg & B_START) nes_premi(event_joypad1_start,  b & B_START);
    if (chg & B_COIN)  nes_premi(event_joypad1_select, b & B_COIN);
}

extern "C" void osd_getmouse(int *x, int *y, int *button)
{
    if (x) *x = 0;
    if (y) *y = 0;
    if (button) *button = 0;
}

extern "C" int osd_init(void) { return 0; }
extern "C" void osd_shutdown(void) { }

extern "C" int osd_installtimer(int frequency, void *func, int funcsize,
                                void *counter, int countersize)
{
    // Nessun timer: il ritmo lo detta il ciclo del guscio (free-run a tempo
    // assoluto), come in tutti gli altri giochi di questa console.
    (void)frequency; (void)func; (void)funcsize; (void)counter; (void)countersize;
    return 0;
}

extern "C" void osd_fullname(char *fullname, const char *shortname)
{
    strncpy(fullname, shortname, PATH_MAX - 1);
    fullname[PATH_MAX - 1] = 0;
}

extern "C" char *osd_newextension(char *string, char *ext)
{
    size_t l = strlen(string);
    if (l >= 3) { string[l-3] = ext[1]; string[l-2] = ext[2]; string[l-1] = ext[3]; }
    return string;
}

extern "C" int osd_makesnapname(char *filename, int len)
{
    (void)filename; (void)len;
    return -1;
}

static char nes_cfgname[] = "na";

extern "C" int osd_main(int argc, char *argv[])
{
    (void)argc; (void)argv;
    config.filename = nes_cfgname;
    return 0;
}

// ============================================================ salvataggio
// ⛔⛔ Kirby's Adventure ha la batteria (8 KB di PRG-RAM tamponata). Questa
//    console esce da OGNI gioco con `esp_restart()`, quindi senza scrivere
//    quella RAM su SD il salvataggio sparisce a ogni spegnimento — e sarebbe un
//    difetto silenzioso: il gioco funziona, semplicemente non ricorda.
static void nes_sram_carica(void)
{
    if (!gioco->sram || !macchina || !macchina->rominfo->sram) return;
    // Se il file non c'e' e' la prima partita: non e' un errore.
    sd_read_exact(sav_path, macchina->rominfo->sram, 0x2000);
}

static bool nes_sram_salva(void)
{
    if (!gioco->sram || !macchina || !macchina->rominfo->sram) return false;
    FILE *f = fopen(sav_path, "wb");
    if (!f) return false;
    const size_t n = fwrite(macchina->rominfo->sram, 1, 0x2000, f);
    fclose(f);
    return n == 0x2000;
}

// ============================================================ verifica ROM
// ⛔ Senza tabella, a BIT. La versione con la tabella da 256 voci costava
//    **1.024 byte di `.bss` occupati sempre**, anche mentre gira un altro
//    gioco, per un conto che si fa UNA VOLTA SOLA al caricamento
//    ([[fm_c_lfo_pm_table_128kb_ram]]).
// ⭐ Il prezzo e' tutto qui: otto giri invece di uno per byte, su 768 KB al
//    massimo (Kirby), una tantum, mentre a schermo c'e' «LOADING...SD».
static uint32_t nes_crc32(const uint8_t *p, size_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++)
            c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
    }
    return c ^ 0xFFFFFFFFu;
}

// Legge l'intestazione iNES e confronta il CRC del corpo con quello atteso.
// ⚠️ Un CRC diverso NON ferma il gioco: una revisione diversa del dump e'
//    legittima. Si scrive a schermo e si va avanti. A essere non negoziabile e'
//    la REGIONE, che viene dalla tabella e non dal file.
static void nes_verifica(char *avviso, size_t n)
{
    avviso[0] = 0;
    FILE *f = fopen(rom_path, "rb");
    if (!f) { snprintf(avviso, n, TR("MANCA %s", "MISSING %s"), gioco->file); return; }
    fseek(f, 0, SEEK_END);
    const long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (len <= 16) { fclose(f); snprintf(avviso, n, TR("FILE TROPPO CORTO", "FILE TOO SHORT")); return; }
    // ⭐ 18/10: CRC 0 = gioco trovato sulla SD e non in tabella. Non c'e' un
    //    valore atteso, quindi niente conto (e niente lettura di tutto il file).
    if (!gioco->crc32) { fclose(f); return; }

    uint8_t *buf = (uint8_t *)heap_caps_malloc(len, MALLOC_CAP_SPIRAM);
    if (!buf) { fclose(f); return; }
    const size_t letti = fread(buf, 1, len, f);
    fclose(f);
    if (letti == (size_t)len) {
        const uint32_t crc = nes_crc32(buf + 16, len - 16);
        if (crc != gioco->crc32)
            snprintf(avviso, n, TR("CRC %08lX ATTESO %08lX", "CRC %08lX EXPECTED %08lX"),
                     (unsigned long)crc, (unsigned long)gioco->crc32);
    }
    heap_caps_free(buf);
}

// ============================================================ task
static void nes_task(void *arg)
{
    (void)arg;
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)NESX_W * NESX_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)SW * SH * 2, 128);

    // ⛔⛔⛔ L'AUDIO PRIMA DEL VIDEO, e stavolta anche nel CODICE.
    //    Alla prima stesura questo commento c'era gia' e diceva il giusto, ma
    //    le due righe stavano DOPO `fb`: 123 KB di framebuffer si servivano per
    //    primi e ad `aud_ring` (8 KB, interna, SENZA ripiego) non restava
    //    niente. Risultato sul cabinato: **schermata ciano** — `nes_audio_push`
    //    scriveva dentro un puntatore NULL.
    //    Chi alloca per primo si serve, e l'audio e' quello che non ha ripiego
    //    ([[feedback_audio_muto_e_ram_interna]]: «inizializzare l'AUDIO PRIMA
    //    dei buffer video» — il commento non basta, conta l'ORDINE).
    aud_out  = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    aud_ring = (short *)heap_caps_calloc(AUD_RING, sizeof(short), MALLOC_CAP_INTERNAL);

    // ⚠️⚠️ DOVE FINISCE `fb` DECIDE TUTTO: sono 123 KB riscritti pixel per pixel
    //    a ogni quadro. In RAM interna costa pochi millisecondi, in PSRAM si
    //    trascina — e nulla lo segnala. Lo dice l'indicatore (INT / PSR).
    fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    fb_interna = (fb != nullptr);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    // ⛔ Serve a `vid_findmode()`, che lo dereferenzia senza controllarlo.
    //    In PSRAM: non ci disegna nessuno (vedi nes_vid_lockwrite).
    idx_buf = (uint8_t *)heap_caps_malloc((size_t)NESX_W * NESX_H, MALLOC_CAP_SPIRAM);
    if (!fb || !gamebuf || !idx_buf) esp_restart();
    memset(fb, 0, fb_sz); memset(gamebuf, 0, gb_sz);
    memset(idx_buf, 0, (size_t)NESX_W * NESX_H);

    lcd.clear_fb_black();
    // scritta di caricamento unica per tutti i giochi, centrata sul PANNELLO
    nes_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                    TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    if (!sd_mount_ready()) nes_fatal(TR("SD NON MONTATA", "SD NOT MOUNTED"));

    snprintf(rom_path, sizeof(rom_path), "/sdcard/nes/%s", gioco->file);
    snprintf(sav_path, sizeof(sav_path), "/sdcard/nes/%s.sav", gioco->titolo);

    char avviso[64];
    nes_verifica(avviso, sizeof(avviso));
    if (avviso[0] && 0 == strncmp(avviso, TR("MANCA", "MISSING"), 5)) {
        char msg[96];
        snprintf(msg, sizeof(msg), TR("COPIA %s SULLA SD", "COPY %s TO THE SD"), gioco->file);
        nes_fatal(msg);
    }

    // ⚠️ La REGIONE va scelta PRIMA di nes_create(): li' dentro apu_create()
    //    costruisce le tabelle dell'APU sul clock e sul refresh.
    nes_region_set(gioco->pal);
    NES_PERIOD_US = 1000000 / nes_region.refresh_rate;   // 20.000 PAL, 16.666 NTSC

    config.filename = nes_cfgname;
    if (config.open())  nes_fatal("CONFIG KO");
    if (osd_init())     nes_fatal("OSD KO");
    if (gui_init())     nes_fatal("GUI KO");

    vidinfo_t video;
    osd_getvideoinfo(&video);
    if (vid_init(video.default_width, video.default_height, video.driver))
        nes_fatal("VIDEO KO");

    // ⛔ event_init() REGISTRA I DUE JOYPAD. Senza, i tasti partono e non
    //    arrivano a nessuno: il gioco resta sulla schermata del titolo, muto,
    //    e sembra un difetto dell'audio. Pagato nel banco offline.
    event_init();
    event_set_system(system_nes);

    macchina = nes_create();
    if (!macchina) nes_fatal("MOTORE KO");
    if (nes_insertcart(rom_path, macchina)) nes_fatal(TR("ROM NON CARICATA", "ROM NOT LOADED"));
    vid_setmode(NESX_W, NESX_H);

    nes_sram_carica();

#if NES_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
#endif

    nes_startframes();
    lcd.clear_fb_black();
    bt_input_begin();

    if (aud_out && aud_ring)
        xTaskCreatePinnedToCore(nes_audio_task, "nes_audio", 8192, nullptr, 5, nullptr, 0);

    // campioni audio che l'APU produce per quadro: e' `rate / refresh`, cioe'
    // 640 su PAL e 533 su NTSC. Deve combaciare con quello che l'I2S consuma.
    const int aud_per_quadro = 32000 / nes_region.refresh_rate;
    short *aud_quadro = (short *)heap_caps_malloc(aud_per_quadro * sizeof(short),
                                                  MALLOC_CAP_INTERNAL);

    int64_t emul_next = 0;
    int64_t start_held_since = 0;
    int64_t sram_next = esp_timer_get_time() + 10000000;   // salva ogni 10 s

    for (;;) {
        const int64_t t0 = esp_timer_get_time();

        nes_keys = bt_get_buttons();
        osd_getinput();

        // ⭐⭐ FREE-RUN: si eseguono i quadri DOVUTI dall'orologio, non uno per
        //    quadro disegnato. E' il rate audio a imporlo.
        if (emul_next == 0) emul_next = t0;
        int n = 0;
        quadro_nuovo = false;
        while (t0 >= emul_next && n < NES_MAX_CATCHUP) {
            nes_frame(true);                       // -> custom_blit riempie fb
            if (apu_riempi && aud_quadro) {        // audio dello stesso quadro
                apu_riempi(aud_quadro, aud_per_quadro);
                nes_audio_push(aud_quadro, aud_per_quadro);
            }
            emul_next += NES_PERIOD_US;
            n++;
        }
        if (t0 - emul_next > NES_RESYNC_US) emul_next = t0;

        // ⭐ ACCOPPIAMENTO 1:1: si scala e si blitta SOLO se e' uscito un quadro
        //    nuovo. Ridipingere lo stesso quadro non aggiunge niente ed era una
        //    delle due cause del lampeggio sullo SPINNERINO.
        if (n > 0 && quadro_nuovo) {
            nes_draw_vol_bar();       // ULTIMA cosa dentro fb, prima della scala
            nes_scale();
            nes_flush();
        }

        // ⭐ INDICATORE PERMANENTE nella fascia nera a sinistra del quadro (il
        //    PPA scrive solo il blocco 800x600 da x=112, qui non passa nessuno).
        //    fps, dove sta `fb` (INT/PSR), chi ha scalato (P/S) e la regione.
        //    E' lo strumento permanente al posto dei flash diagnostici.
#if NES_OVERLAY
        static int64_t hud_t0 = 0;
        static int     hud_n = 0;
        hud_n++;
        if (hud_t0 == 0) hud_t0 = t0;
        if (t0 - hud_t0 >= 1000000) {
            char via = '?';
#if NES_HAS_PPA
            via = scaled_by_ppa ? 'P' : 'S';
#endif
            char s[24];
            snprintf(s, sizeof(s), "%3d %s %c %s", hud_n,
                     fb_interna ? "INT" : "PSR", via, nes_region.nome);
            // ⚠️ scala 2, non 1: a un metro dal mobile 8 pixel non si leggono
            //    ([[feedback_overlay_caratteri_grandi]]).
            nes_text_direct(4, 4, s, 0x7BEF, 2);
            hud_n = 0;
            hud_t0 = t0;
        }
#endif

        // salvataggio periodico: se manca la corrente non si perde la partita
        if (gioco->sram && t0 >= sram_next) {
            nes_sram_salva();
            sram_next = t0 + 10000000;
        }

        if (bt_get_buttons() & B_START) {
            if (!start_held_since) start_held_since = esp_timer_get_time();
            else if (esp_timer_get_time() - start_held_since >= 3000000) break;
        } else start_held_since = 0;

        // ⚠️ un respiro a OGNI giro: senza, il task non cede mai la CPU e scatta
        //    il watchdog. Il ritmo vero lo detta l'orologio qui sopra.
        vTaskDelay(1);
    }

    // ⛔ Si salva PRIMA di riavviare, o la partita di Kirby e' persa.
    if (gioco->sram) {
        nes_text_direct((LCD_H_RES - 9 * 8 * 3) / 2, LCD_V_RES / 2, TR("SALVO...", "SAVING..."), 0xFFFF, 3);
        nes_sram_salva();
    }

    lcd.clear_fb_black();
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

void nes_start(const nes_gioco_t *voce)
{
    if (!voce) return;
    gioco = voce;
    // ⚠️ 16 KB di stack come supxevs: qui dentro girano il caricamento della
    //    ROM (fino a 768 KB) e il ciclo di gioco.
    xTaskCreatePinnedToCore(nes_task, "nes", 16384, nullptr, 5, nullptr, 1);
}

// ============================================================================
// supxevs.cpp — «Vs. Super Xevious» (Namco 1986, Nintendo VS. UniSystem)
//               sul CABINATONE (ESP32-P4).
//
// ⭐⭐ TRASCRIZIONE DEL PORTING CHE GIRA.
// L'emulazione e' TUTTA in nes_vs.cpp/.h, copiati alla lettera da
//   SPINNERINO PLUS WIFI\BACKUP SPINNERINO PLUS\SPINNERINO\machines\supxevs\
// dove il gioco e' CHIUSO su hardware vero (audio 32 kHz, ombre, sfarfallio).
// Questo file e' il raccordo col CABINATONE, sul modello di xevious.cpp: le
// differenze rispetto allo SPINNERINO sono SOLO quelle che l'hardware impone,
// e sono queste QUATTRO, tutte dichiarate:
//
//  1) ⭐ UN SOLO FRAMEBUFFER, non tre. Sullo SPINNERINO la PPU disegna dentro
//     run_frame() sul task emulazione (core 1) mentre il pannello legge dal
//     core 0, e il blit SPI dura quasi quanto un frame: da li' i tre buffer con
//     prenotazione. **Qui non c'e' nessuna concorrenza**: emulazione, scala e
//     blit girano nello STESSO task sul core 1, uno dopo l'altro, come in
//     Gyruss/Xevious/Black Tiger (i giochi che su questa scheda vanno
//     perfetti). Il motore ha gia' il percorso "un buffer solo" (fb_b/fb_c a
//     NULL): non e' codice nuovo, e' il suo degrado previsto. Risparmia 245 KB
//     di PSRAM.
//  2) niente `render_row`: lo SPINNERINO compone la finestra 240x288 del suo
//     pannello riga per riga e TAGLIA 8 colonne per lato; qui c'e' spazio, il
//     quadro NES esce INTERO (256x240) e lo ingrandisce il PPA a 800x600 —
//     cioe' il 4:3 del monitor di sala, senza tagliare niente.
//  3) i colori sono RGB565 NATIVI (il DSI li vuole diritti): la conversione si
//     paga una volta sola nel converter, vedi romconv_supxevs.py.
//  4) le ROM si leggono dalla SD invece che dalla flash.
//
// L'hardware (MAME nintendo/vsnes.cpp, set `supxevs`):
//   CPU   RP2A03 @ 1,7897 MHz  (6502 + APU) — cpus/m6502/m6502.c
//   PPU   RP2C04-0001, palette da PROM (64 colori, 3 bit per canale)
//   PRG   128 KB (16 banchi da 8 KB)   CHR 32 KB (32 banchi da 1 KB)
//   Mapper (Namco) 108 + protezione a 4 indirizzi ($54FF/$5678/$578F/$5567)
//   Ingressi VS "reversed": il P1 si legge da $4017, il suo START da $4016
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

#if __has_include("driver/ppa.h")
  #include "driver/ppa.h"
  #define SUP_HAS_PPA 1
#else
  #define SUP_HAS_PPA 0
#endif

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "font8x8.h"
#include "sd_rom.h"
#include "audio_pce.h"
#include "supxevs.h"
#include "nes_vs.h"

// ⭐⭐ L'IDE compila tutto a **-Os**. Qui passano il ciclo di gioco e il blit;
//    il motore (nes_vs.cpp) ha gia' la sua stessa pragma in testa.
#pragma GCC optimize("O2")

extern jd9165_lcd lcd;

#define B_LEFT  0x01
#define B_RIGHT 0x02
#define B_UP    0x04
#define B_DOWN  0x08
#define B_FIRE  0x10                  // ZAPPER (spara in aria)
#define B_START 0x20
#define B_COIN  0x40
#define B_EXTRA 0x80                  // BLASTER (sgancia la bomba) — tasto B

// ---------------------------------------------------------------- schermo
// Il quadro NES e' 256x240 ed e' LANDSCAPE (in MAME il set e' ROT0), al
// contrario dei giochi verticali del progetto.
// ⭐ SCALA 3,125 x 2,5 -> 800x600. Perche' proprio questi numeri:
//    - 600 e' TUTTA l'altezza del pannello: il gioco occupa il massimo;
//    - 800x600 e' esattamente **4:3**, cioe' l'aspetto del monitor di sala
//      (i pixel del NES non sono quadrati: 256x240 su un 4:3 si allargano);
//    - entrambi i fattori sono multipli esatti di 1/16 (50/16 e 40/16), che e'
//      la grana del PPA: nessun arrotondamento.
#define SUP_W  NES_W                  // 256
#define SUP_H  NES_H                  // 240
#define SW     800
#define SH     600
#define SUP_OX ((LCD_H_RES - SW) / 2) // 112
#define SUP_OY ((LCD_V_RES - SH) / 2) // 0

// ---------------------------------------------------------------- timing
// ⭐⭐ FREE-RUN, come su SPINNERINO (`freeRunEmulation() = true`,
//    `freeRunPeriodUs() = 16667` in machines/supxevs/supxevs.h:48).
//    ⛔ NON e' un dettaglio estetico: il motore riempie il ring audio con
//    NES_SAMPLES_PER_FRAME (536) campioni A QUADRO. A 60 quadri al secondo
//    fanno i 32.000 campioni/s che l'I2S consuma; se l'emulazione rallentasse
//    col rendering, il ring si svuoterebbe e si sentirebbe il gracchio (e' il
//    difetto misurato sullo SPINNERINO come `E47 ... A24`).
//    Il pacing e' a TEMPO ASSOLUTO (`next += periodo`): auto-correttivo.
#define SUP_PERIOD_US 16667           // 60,0 quadri al secondo
#define SUP_MAX_CATCHUP 4             // quadri recuperabili in un giro
#define SUP_RESYNC_US 100000          // oltre questo ritardo si riparte da adesso

// ---------------------------------------------------------------- ROM da SD
// Le scrive romconv_supxevs.py leggendo ROMS/supxevs.zip.
#define PRG_SZ  131072                // 16 banchi da 8 KB
#define CHR_SZ   32768                // 32 banchi da 1 KB
#define PAL_N       64                // colori della PROM RP2C04-0001

static uint8_t  *prg_rom = nullptr;
static uint8_t  *chr_rom = nullptr;
static uint16_t *pal64   = nullptr;   // RGB565 NATIVO (il DSI li vuole diritti)
static uint8_t  *nes_ram = nullptr;   // blocco condiviso: RAM+VRAM+OAM+NVRAM
static short    *aud_ring = nullptr;  // ring audio del motore

static bool prg_interna = false, chr_interna = false;

// ---------------------------------------------------------------- motore
static nes_vs_t nes;

// ---------------------------------------------------------------- video
static uint16_t *fb = nullptr;                // 256x240, ci disegna la PPU
static bool      fb_interna = false;
static uint16_t *gamebuf = nullptr;           // 800x600 scalato
static size_t    fb_sz = 0, gb_sz = 0;

// pulsanti: campionati UNA VOLTA per quadro
static uint8_t sup_keys = 0;
static bool    prev_coin = false, prev_start = false;

#if SUP_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
static bool ppa_ok = false;
static bool scaled_by_ppa = false;
#endif

// ============================================================ video
// Barra verde del volume (COIN tenuto da solo = modalita' volume).
// ⚠️ Va disegnata DENTRO `fb`, come ULTIMA cosa del quadro: cosi' passa per la
//    scala e il blit insieme all'immagine di gioco e non puo' lampeggiare.
static void sup_draw_vol_bar(void)
{
    if (!bt_vol_mode()) return;
    const int BW = 200, BH = 9, BX = (SUP_W - BW) / 2, BY = 4;
    const int vfill = BW * bt_vol_pct() / 100;
    for (int y = 0; y < BH; y++) {
        uint16_t *row = fb + (size_t)(BY + y) * SUP_W + BX;
        for (int x = 0; x < BW; x++) {
            const bool bordo = (y < 1 || y >= BH - 1 || x < 1 || x >= BW - 1);
            row[x] = bordo ? 0xFFFF : (x < vfill ? 0x07E0 : 0x2104);
        }
    }
}

// ============================================================ scala e blit
static void sup_scale(void)
{
#if SUP_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        // ⚠️ struct SEMPRE azzerata: con rotation_angle non inizializzato il
        //    driver fa abort() invece di tornare errore.
        ppa_srm_oper_config_t op = {};
        op.in.buffer       = fb;
        op.in.pic_w        = SUP_W; op.in.pic_h   = SUP_H;
        op.in.block_w      = SUP_W; op.in.block_h = SUP_H;
        op.in.srm_cm       = PPA_SRM_COLOR_MODE_RGB565;
        // ⛔⛔ USCITA IN `gamebuf`, **NON** dentro il framebuffer del pannello:
        //    scriverci dentro col PPA sembra gratis (si risparmia una copia)
        //    ma su questa scheda l'immagine NON arriva a video — il quadro
        //    compare solo quando qualcuno chiama `lcd_draw_bitmap`. Misurato
        //    sul device durante il porting di Xevious.
        op.out.buffer      = gamebuf;
        op.out.buffer_size = gb_sz;
        op.out.pic_w       = SW;    op.out.pic_h  = SH;
        op.out.srm_cm      = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle  = PPA_SRM_ROTATION_ANGLE_0;   // il gioco e' landscape
        op.scale_x         = (float)SW / (float)SUP_W;   // 3,125
        op.scale_y         = (float)SH / (float)SUP_H;   // 2,5
        op.mode            = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) {
            scaled_by_ppa = true; return;
        }
        // ⛔ NON si spegne il PPA per sempre: un solo fallimento condannerebbe
        //    ogni quadro successivo al ripiego software, in silenzio.
    }
#endif
    // Riserva software. La scala non e' intera (3,125 x 2,5): si replica ogni
    // pixel col metodo di Bresenham, cosi' non c'e' NE' una divisione per pixel
    // NE' una tabella statica da 1,6 KB (in un binario con dieci emulatori il
    // .bss di un gioco resta occupato anche mentre ne gira un altro).
    for (int y = 0; y < SH; y++) {
        const uint16_t *src = fb + (size_t)((y * SUP_H) / SH) * SUP_W;
        uint16_t *dst = gamebuf + (size_t)y * SW;
        int err = 0, sx = 0;
        for (int x = 0; x < SW; x++) {
            dst[x] = src[sx];
            err += SUP_W;                 // 256 avanzamenti sorgente ogni 800 uscita
            while (err >= SW) { err -= SW; sx++; }
        }
    }
#if SUP_HAS_PPA
    scaled_by_ppa = false;
#endif
}

// Blit della SOLA area di gioco (800x600), come Gyruss e Xevious.
// ⚠️ QUESTA CHIAMATA E' CIO' CHE FA COMPARIRE IL QUADRO. Non "ottimizzarla" via.
static void sup_flush(void)
{
    // ⚠️ il writeback serve SOLO se a riempire gamebuf e' stata la CPU: farlo
    //    dopo il PPA (che scrive in DMA) cancellerebbe il quadro appena scalato.
#if SUP_HAS_PPA
    if (!scaled_by_ppa)
#endif
        esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(SUP_OX, SUP_OY, SUP_OX + SW, SUP_OY + SH, gamebuf);
}

// ============================================================ AUDIO
// L'APU del RP2A03 e' dentro il motore: riempie il ring buffer di `nes` con 536
// campioni MONO per quadro (±2000 di fondo scala). Qui si drena e si manda
// all'ES8311 in stereo.
#define AUD_CHUNK  64                          // 2 ms per blocco a 32 kHz
// ⭐ Guadagno: il motore clampa a ±2000, quindi il tetto assoluto e' 2000 x 8 =
//    16.000 su 32.767 — non puo' clippare. MISURATO offline sull'harness, su 20
//    secondi di partita vera: picco 1191 grezzo -> **9.528 = -10,7 dBFS**,
//    88,8% di campioni non nulli. E' la stessa loudness degli altri arcade del
//    progetto (Xevious punta a 10.080).
#define AUD_GAIN   8

static int16_t *aud_out = nullptr;

static void sup_audio_task(void *arg)
{
    (void)arg;
    audio_pce_begin();
    short mono[AUD_CHUNK];
    int16_t ultimo = 0;
    for (;;) {
        const int got = nes_vs_audio_pop(&nes, mono, AUD_CHUNK);
        for (int i = 0; i < got; i++) {
            int v = (int)mono[i] * AUD_GAIN;
            if (v >  32767) v =  32767;
            if (v < -32768) v = -32768;
            ultimo = (int16_t)v;
            aud_out[i * 2] = aud_out[i * 2 + 1] = ultimo;
        }
        // ⛔ Se il ring e' vuoto NON si scrivono ZERI: un gradino a fondo scala
        //    in mezzo all'onda e' lo schiocco che si sentiva sullo SPINNERINO.
        //    Si tiene l'ultimo campione con decadimento dolce.
        for (int i = got; i < AUD_CHUNK; i++) {
            ultimo = (int16_t)(ultimo - ultimo / 16);
            aud_out[i * 2] = aud_out[i * 2 + 1] = ultimo;
        }
        // la write BLOCCA finche' il DMA non ha consumato: e' il nostro orologio
        audio_pce_write(aud_out, AUD_CHUNK);
    }
}

// ============================================================ esecuzione
static void sup_run_game_frame(void)
{
    const uint8_t b = sup_keys;

    uint8_t dir = 0;
    if (b & B_UP)    dir |= NESBTN_UP;
    if (b & B_DOWN)  dir |= NESBTN_DOWN;
    if (b & B_LEFT)  dir |= NESBTN_LEFT;
    if (b & B_RIGHT) dir |= NESBTN_RIGHT;

    // FIRE = zapper (spara in aria), EXTRA = blaster (sgancia la bomba sul
    // bersaglio a terra): sono i due tasti del cabinato Xevious. Stessa
    // assegnazione del porting di partenza.
    const int a_btn = (b & B_EXTRA) ? 1 : 0;
    const int b_btn = (b & B_FIRE)  ? 1 : 0;

    // COIN e START vanno passati come FRONTI: il motore li allunga
    // (NES_INPUT_HOLD_FRAMES), perche' la ROM li campiona con comodo.
    const bool coin_now  = (b & B_COIN)  != 0;
    const bool start_now = (b & B_START) != 0;
    const int coin_edge  = (coin_now  && !prev_coin)  ? 1 : 0;
    const int start_edge = (start_now && !prev_start) ? 1 : 0;
    prev_coin = coin_now;
    prev_start = start_now;

    nes_vs_set_input(&nes, dir, a_btn, b_btn, coin_edge, start_edge);
    nes_vs_run_frame(&nes);
}

// ============================================================ caricamento SD
static uint32_t sup_crc32(const uint8_t *p, size_t n)
{
    static uint32_t tab[256];
    static bool pronto = false;
    if (!pronto) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            tab[i] = c;
        }
        pronto = true;
    }
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) c = tab[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

static void sup_text_direct(int x, int y, const char *s, uint16_t fg, int SC)
{
    const int n = (int)strlen(s);
    const int W = n * 8 * SC, H = 8 * SC;
    if (W <= 0 || W > LCD_H_RES) return;
    uint16_t *buf = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_INTERNAL);
    if (!buf) return;
    memset(buf, 0, (size_t)W * H * 2);
    for (int ci = 0; ci < n; ci++) {
        char c = s[ci];
        if (c < 0x20 || c > 0x7E) c = 0x20;
        const uint8_t *g = FONT8X8[c - 0x20];
        for (int row = 0; row < 8; row++)
            for (int col = 0; col < 8; col++) {
                if (!(g[row] & (1 << col))) continue;
                for (int dy = 0; dy < SC; dy++)
                    for (int dx = 0; dx < SC; dx++)
                        buf[(row * SC + dy) * W + (ci * 8 + col) * SC + dx] = fg;
            }
    }
    lcd.lcd_draw_bitmap(x, y, x + W, y + H, buf);
    heap_caps_free(buf);
}

static void sup_fatal(const char *msg)
{
    lcd.clear_fb_black();
    sup_text_direct(40, 240, TR("SUPER XEVIOUS: ERRORE", "SUPER XEVIOUS: ERROR"), 0xF800, 4);
    sup_text_direct(40, 300, msg, 0xFFFF, 2);
    sup_text_direct(40, 360, TR("FIRE o START per tornare al menu", "FIRE or START to go back to menu"), 0x8C51, 2);
    uint8_t prev = bt_get_buttons();
    for (;;) {
        const uint8_t b = bt_get_buttons(), e = (uint8_t)(b & ~prev); prev = b;
        if (e & (B_FIRE | B_START)) break;
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    esp_restart();
}

// I CRC li stampa romconv_supxevs.py. Non e' pignoleria: una copia troncata
// sulla SD darebbe grafica sbagliata o schermo nero senza alcun avviso.
static bool sup_load(char *err, size_t n)
{
    if (!sd_mount_ready()) { snprintf(err, n, TR("SD non montata", "SD not mounted")); return false; }
    struct { const char *p; void *d; size_t len; uint32_t crc; } F[] = {
        { "/sdcard/supxevs/prg.bin", prg_rom, PRG_SZ,     0xF9D3B0A3 },
        { "/sdcard/supxevs/chr.bin", chr_rom, CHR_SZ,     0xE27C7434 },
        { "/sdcard/supxevs/pal.bin", pal64,   PAL_N * 2,  0xCD3DF125 },
    };
    for (unsigned i = 0; i < sizeof(F) / sizeof(F[0]); i++) {
        if (sd_read_exact(F[i].p, F[i].d, F[i].len) != F[i].len) {
            snprintf(err, n, TR("lettura fallita: %s", "read failed: %s"), F[i].p + 16);
            return false;
        }
        const uint32_t c = sup_crc32((const uint8_t *)F[i].d, F[i].len);
        if (c != F[i].crc) {
            snprintf(err, n, TR("%s: CRC %08lX invece di %08lX", "%s: CRC %08lX instead of %08lX"),
                     F[i].p + 16, (unsigned long)c, (unsigned long)F[i].crc);
            return false;
        }
    }
    return true;
}

static bool sup_alloc(char *err, size_t n)
{
    // ⚠️ TUTTO a runtime, NIENTE array statici: in un binario con molti
    //    emulatori il .bss di un gioco resta occupato anche mentre ne gira un
    //    ALTRO, e la RAM interna e' la risorsa scarsa.
    #define SUP_GET(p, sz, cap) do { \
        void *_q = heap_caps_malloc((sz), (cap)); \
        if (!_q) { snprintf(err, n, "%s%s", TR("memoria esaurita: ", "out of memory: "), #p); return false; } \
        memset(_q, 0, (sz)); p = (decltype(p))_q; } while (0)

    // ⭐ ORDINE DI PRECEDENZA SULLA RAM INTERNA, e il motivo di ognuno:
    //    1. `fb` (123 KB) — ci si scrive 61.440 pixel a quadro ed e' anche cio'
    //       che il PPA rilegge: e' il dato piu' caldo di tutti;
    //    2. `chr_rom` (32 KB) — il ciclo piu' interno del rendering la legge
    //       ~16.600 volte a quadro (misura fatta sullo SPINNERINO);
    //    3. `prg_rom` (128 KB) — ~20.000 letture a quadro, ma il gioco ne usa
    //       32 KB per volta (4 banchi) e quelli stanno in cache. E' l'unico che
    //       si accontenta della PSRAM, ed e' anche l'unico che non ci starebbe.
    //    `fb` viene allocato PRIMA di questa funzione, in sup_task.
    chr_rom = (uint8_t *)heap_caps_malloc(CHR_SZ, MALLOC_CAP_INTERNAL);
    chr_interna = (chr_rom != nullptr);
    if (!chr_rom) chr_rom = (uint8_t *)heap_caps_malloc(CHR_SZ, MALLOC_CAP_SPIRAM);
    if (!chr_rom) { snprintf(err, n, TR("memoria esaurita: chr", "out of memory: chr")); return false; }
    memset(chr_rom, 0, CHR_SZ);

    prg_rom = (uint8_t *)heap_caps_malloc(PRG_SZ, MALLOC_CAP_INTERNAL);
    prg_interna = (prg_rom != nullptr);
    if (!prg_rom) prg_rom = (uint8_t *)heap_caps_malloc(PRG_SZ, MALLOC_CAP_SPIRAM);
    if (!prg_rom) { snprintf(err, n, TR("memoria esaurita: prg", "out of memory: prg")); return false; }
    memset(prg_rom, 0, PRG_SZ);

    SUP_GET(pal64,   PAL_N * 2,   MALLOC_CAP_INTERNAL);
    SUP_GET(nes_ram, NESOFF_END,  MALLOC_CAP_INTERNAL);   // RAM+VRAM+OAM+NVRAM
    SUP_GET(aud_ring, NES_AUDIO_SAMPLES * sizeof(short), MALLOC_CAP_INTERNAL);
    #undef SUP_GET
    return true;
}

// ============================================================ avvio
static void sup_task(void *arg)
{
    (void)arg;
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)SUP_W * SUP_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)SW * SH * 2, 128);

    // ⚠️⚠️ DOVE FINISCE `fb` DECIDE TUTTO. Sono 123 KB toccati pixel per pixel
    //    dalla PPU: in RAM interna il rendering costa pochi millisecondi, in
    //    PSRAM si trascina — e nulla lo segnala. Lo dice l'indicatore in alto a
    //    sinistra (INT / PSR), cosi' non serve indovinarlo mai piu'.
    fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    fb_interna = (fb != nullptr);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    if (!fb || !gamebuf) esp_restart();
    memset(fb, 0, fb_sz); memset(gamebuf, 0, gb_sz);

    lcd.clear_fb_black();
    // scritta di caricamento unica per tutti i giochi ARCADE, centrata
    sup_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                    TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    char err[96] = { 0 };
    if (!sup_alloc(err, sizeof(err))) sup_fatal(err);
    if (!sup_load(err, sizeof(err)))  sup_fatal(err);
    lcd.clear_fb_black();

#if SUP_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
#endif

    // ⭐ UN SOLO framebuffer (fb2 = fb3 = NULL) e NIENTE copia della CHR in RAM
    //    (chr_ram_copy = NULL): la CHR e' GIA' dove serve, l'abbiamo caricata
    //    noi in RAM interna. Gli ultimi due parametri sono le uscite della media
    //    di due quadri, che sullo SPINNERINO e' stata TOLTA (era la cura di un
    //    difetto mal diagnosticato): restano NULL, come li'.
    nes_vs_init(&nes, prg_rom, PRG_SZ, chr_rom, CHR_SZ, pal64,
                nes_ram, fb, nullptr, nullptr, aud_ring, nullptr,
                nullptr, nullptr);
    nes_vs_reset(&nes);
    prev_coin = prev_start = false;
    bt_input_begin();

    // AUDIO sul core 0 (l'emulazione sta sul core 1): il task drena soltanto il
    // ring che l'APU riempie dentro run_frame, quindi non ci sono CPU condivise.
    aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (aud_out)
        xTaskCreatePinnedToCore(sup_audio_task, "sup_audio", 8192, nullptr, 5, nullptr, 0);

    int64_t emul_next = 0;
    int64_t start_held_since = 0;

    for (;;) {
        const int64_t t0 = esp_timer_get_time();

        // ⛔⛔ TOLTO il filtro `bt_is_connected()` (2026-08-26): senza un pad BLE
        // appaiato azzerava TUTTI i tasti, compresi quelli della plancia del
        // mobile. Stesso difetto trovato su GYRUSS col referto «non funziona il
        // COIN», e gia' corretto su Out Run. Il filtro chiedeva «c'e' un pad?»
        // per rispondere a «l'input e' valido?»: con la plancia lo e' sempre.
        sup_keys = bt_get_buttons();

        // ⭐⭐ FREE-RUN: si eseguono i quadri DOVUTI dall'orologio, non uno per
        //    quadro disegnato. Vedi SUP_PERIOD_US: e' il rate audio a imporlo.
        if (emul_next == 0) emul_next = t0;
        int n = 0;
        while (t0 >= emul_next && n < SUP_MAX_CATCHUP) {
            sup_run_game_frame();
            emul_next += SUP_PERIOD_US;
            n++;
        }
        if (t0 - emul_next > SUP_RESYNC_US) emul_next = t0;   // rientro dopo una pausa

        // ⭐ ACCOPPIAMENTO 1:1: si scala e si blitta SOLO se e' stato prodotto un
        //    quadro nuovo. Ridipingere lo stesso quadro non aggiunge niente e
        //    sullo SPINNERINO era una delle due cause del lampeggio (il pannello
        //    andava a 62 contro i 60 dell'emulazione, con la fase del blit che
        //    scorreva di continuo).
        if (n > 0) {
            sup_draw_vol_bar();       // ULTIMA cosa dentro fb, prima della scala
            sup_scale();
            sup_flush();
        }

        // ⭐ INDICATORE PERMANENTE, nella fascia nera a sinistra del quadro di
        //    gioco (il PPA scrive solo il blocco 800x600 a partire da x=112,
        //    quindi qui non passa nessuno: non lampeggia e non copre nulla).
        //    Mostra i quadri al secondo, dove sono finiti `fb`/`prg` (INT/PSR)
        //    e chi ha scalato (P = PPA, S = software).
        //    E' lo "strumento permanente" al posto dei flash diagnostici.
        static int64_t hud_t0 = 0;
        static int     hud_n = 0;
        hud_n++;
        if (hud_t0 == 0) hud_t0 = t0;
        if (t0 - hud_t0 >= 1000000) {
            char via = '?';
#if SUP_HAS_PPA
            via = scaled_by_ppa ? 'P' : 'S';
#endif
            char s[24];
            snprintf(s, sizeof(s), "%3d %s %s %c", hud_n,
                     fb_interna ? "INT" : "PSR", prg_interna ? "INT" : "PSR", via);
            sup_text_direct(4, 4, s, 0x7BEF, 1);
            hud_n = 0;
            hud_t0 = t0;
        }

        if (bt_get_buttons() & B_START) {
            if (!start_held_since) start_held_since = esp_timer_get_time();
            else if (esp_timer_get_time() - start_held_since >= 3000000) break;
        } else start_held_since = 0;

        // ⚠️ un respiro a OGNI giro: senza, il task non cede mai la CPU e
        //    scatta il watchdog. Il ritmo vero lo detta l'orologio qui sopra.
        vTaskDelay(1);
    }

    lcd.clear_fb_black();
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

void supxevs_start(void)
{
    xTaskCreatePinnedToCore(sup_task, "supxevs", 16384, nullptr, 5, nullptr, 1);
}

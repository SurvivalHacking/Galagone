// ============================================================================
// phoenix.cpp — PHOENIX (Amstar 1980) sul CABINATONE, menu SHOOT'EM UP.
//
// ⭐⭐ NON E' UN PORTING NUOVO: e' la trascrizione di quello che gira su
// SPINNERINO PLUS (`machines/phoenix/phoenix.cpp` + il ramo
// `Audio::phoenix_render_buffer` di `audio.cpp`), con solo le differenze che
// l'ambiente impone ([[feedback_porta_non_riprogettare]]).
//
// L'hardware, letto ALLA FONTE (`src/mame/phoenix/phoenix.cpp` e `phoenix.h`):
//   GAME( 1980, phoenix, 0, phoenix, phoenix, phoenix_state, empty_init,
//         ROT90, "Amstar", "Phoenix (Amstar, set 1)", MACHINE_SUPPORTS_SAVE )
//   MASTER_CLOCK 11 MHz · PIXEL_CLOCK = /2 = 5,5 MHz · **CPU_CLOCK = PIXEL_CLOCK**
//   HTOTAL 352 · HBEND 0 · HBSTART 256 · VTOTAL 256 · VBEND 0 · VBSTART 208
//     -> quadro visibile **256 x 208**, ROT90, il giocatore vede **208 x 256**
//     -> 5.500.000 / (352 x 256) = **61,035 Hz**
//     -> **90.112 cicli di Z80 per quadro** (il clock della CPU E' il pixel clock)
//   ⭐ Confermato da fuori: lo screenshot di riferimento di MAME e' 208x256.
//   ⚠️ Il commento in testa al porting SPINNERINO dice «208x208»: e' SBAGLIATO.
//
// Mappa di memoria (dal driver, e identica nel sorgente):
//   0000-3FFF  ROM 16 KB
//   4000-4FFF  VRAM 4 KB, **DUE PAGINE** (indice = bit 0 di videoreg)
//                FG = vram[pg][0x000..0x3FF]   BG = vram[pg][0x800..0xBFF]
//   5000-57FF  videoreg_w   bit 0 = pagina, bit 1 = banco della tavolozza
//   5800-5FFF  scroll_w     scroll orizzontale del BG
//   6000-67FF  suono A      6800-6FFF  suono B
//   7000-77FF  IN0 (ATTIVI BASSI)      7800-7FFF  DSW0 + VBLANK sul bit 7
//   ⛔ NESSUN INTERRUPT: il gioco si sincronizza POLLANDO il bit 7 di 0x7800.
//
// LE DIFFERENZE, tutte dichiarate:
//  1) **DATI DALLA SD** (`/sdcard/phoenix/`) invece che da header PROGMEM.
//  2) **COLORI NATIVI**: il pannello e' DSI e vuole la RGB565 non scambiata.
//  3) ⭐ **IL QUADRO SI SCANDISCE A CICLI VERI, non a numero di istruzioni.**
//     Il sorgente fa 2500 giri x 4 `StepZ80` e divide le due fasi «84% / 16%»
//     a occhio. Qui le due fasi sono i CICLI che la fonte dichiara: display
//     208 righe x 352 = **73.216**, vblank 48 x 352 = **16.896**. La
//     transizione 1->0 del bit 7 cade dove cade sull'hardware, non dove capita.
//  4) ⭐⭐ **EMULAZIONE DISACCOPPIATA DAL DISEGNO**, con l'accumulatore. Senza,
//     un quadro di gioco per ogni disegno = il gioco rallenta in proporzione a
//     quanto sforano scala e blit ([[feedback_multi_step_emulation]]).
//  5) **AUDIO RICAMPIONATO 3:4 invece di ritarato.** La sintesi del sorgente e'
//     scritta per 24 kHz e le costanti che dipendono dal ritmo sono CINQUE
//     (`24000/(fire_freq*2)`, `24000/5`, `*65536/24000`, e nel ramo Galaxian
//     altre): si lascia il blocco INTATTO a 24 kHz e si ricampiona verso i
//     32 kHz dell'I2S ([[feedback_adattare_il_ritmo_non_le_costanti]]). Il
//     rapporto e' esatto (3/4), come gia' fatto in `spaceinvaders.cpp`.
//  6) INPUT da `bt_get_buttons()` (plancia MCP23017 + pad in OR), senza
//     guardia su `bt_is_connected()` ([[feedback_guardia_sbagliata_sull_input]]).
//
// ⚠️⚠️ COSA NON E' ANCORA PROVATO: i VALORI della tavolozza. La catena di MAME
// e' trascritta per intero in `romconv_phoenix.py` e la struttura torna (tre
// livelli per canale, come se ne contano tre nello screenshot), ma dei 13 colori
// che lo screenshot usa solo 2 stanno nella tavolozza calcolata. Si chiude con
// la biiezione colore->colore sul banco offline, come su ARKANOID e GIGAS
// ([[feedback_mame_driver_source]]). **Finche' non e' chiusa, questo gioco non
// e' finito** ([[feedback_consegna_solo_giochi_finiti]]).
// ============================================================================
// ⚡ L'IDE compila a -Os e qui c'e' un interprete Z80 piu' un blitter per pixel
// che riempie 256x208 punti due volte per quadro (BG + FG).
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
  #define PH_HAS_PPA 1
#else
  #define PH_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "audio_pce.h"
#include "sd_rom.h"
#include "phoenix.h"

extern "C" {
#include "cpus/z80/Z80.h"
}
#include "z80_bus.h"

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
// Quadro nativo 256 x 208, TUTTO visibile: qui non c'e' lo schema galagino a 36
// righe con i bordi da scartare (quello e' dei giochi su hardware Galaxian).
#define PH_W     256
#define PH_H     208
#define PH_COLS  32                  // 32 x 8 = 256
#define PH_ROWS  26                  // 26 x 8 = 208

// ⛔⛔⛔ L'ANGOLO DEL PPA E' **180**, NON 270 — e il 270 era copiato da SUPER
// COBRA senza farsi la domanda giusta. Referto dell'utente al primo flash:
// *«phoenix ha lo schermo ruotato sbagliato»*.
//   Super Cobra e Galaxian hanno il buffer galagino **GIA' VERTICALE**
//   (224x288): per loro il 270 e' giusto. Phoenix rende **ORIZZONTALE**
//   (256x208, la stessa forma che ha in MAME), cioe' trasposto rispetto a
//   quelli: gli serve **mezzo giro in piu'**.
// 👉 [[feedback_costante_del_primo_caso]], contro-corollario Xevious: prima di
//   copiare una costante di geometria la domanda non e' «che ROT ha questo
//   gioco in MAME», e' **«in che orientamento e' il MIO buffer di partenza»**.
// ✅ Deciso dal banco, non dedotto: ancorandosi a GALAXIAN — che sul cabinato
//   e' giusto, quindi `pannello(rot270(buffer)) = identita'` e il pannello vale
//   +90 — si e' provato ogni angolo contro lo screenshot di MAME:
//   **PPA 0 -> 11.556 pixel diversi · PPA 180 -> ZERO** (90 e 270 non danno
//   nemmeno la misura giusta). Vedi `mk_phoenixtest.py`, sezione «Quale angolo».
//
// ⚠️ E con 180 gli assi **NON** si scambiano (lo fanno solo 90 e 270,
// [[ppa_srm_ordine_operazioni]]): quindi GW viene dalla LARGHEZZA del buffer e
// GH dalla sua ALTEZZA — il contrario di come stavano prima.
//   GH = 208 x 46/16 = **598**  (47/16 darebbe 611 > 600: non ci sta)
//   GW = 256 x 50/16 = **800**  -> il giocatore vede 598 x 800
// Rapporto visto: 598/800 = 0,7475 contro 0,75 = **-0,3%**, meglio di prima.
#define PH_ROT_PPA PPA_SRM_ROTATION_ANGLE_180
#define GW    800
#define GH    598
#define PH_OX ((LCD_H_RES - GW) / 2)
#define PH_OY ((LCD_V_RES - GH) / 2)

// 1.000.000 / 61,0352 = 16.384 esatti. Non e' un numero tondo per caso: e'
// 352 x 256 / 5,5 us.
#define FRAME_US 16384

// I cicli delle due fasi, dalla fonte e non da una percentuale.
#define PH_CYC_DISPLAY (208 * 352)   // 73.216 — bit 7 alto (display attivo)
#define PH_CYC_VBLANK  ( 48 * 352)   // 16.896 — bit 7 basso (vblank)

// DSW0: il default ufficiale di MAME. ⚠️ I due bit «unknown» vanno a 1 (Off):
// con 0 il sorgente vedeva la nave DERIVARE a sinistra.
#define PH_DSW0 0x60

// Le regioni che arrivano dalla microSD.
#define PH_ROM_SIZE   0x4000
#define PH_TILE_SIZE  0x1000
#define PH_CMAP_VOCI  256

// ---------------------------------------------------------------- stato
static Z80        cpu;
static uint8_t   *rom       = nullptr;   // 16 KB, PSRAM (un accesso per fetch)
static uint8_t   *vram      = nullptr;   // 2 pagine x 4 KB, RAM interna
static uint8_t   *bg_pens   = nullptr;   // 256 tile x 64 pen, RAM interna
static uint8_t   *fg_pens   = nullptr;   // idem
static uint16_t  *cmap      = nullptr;   // 256 voci RGB565, RAM interna
static uint16_t  *fb        = nullptr;   // 256x208x2 = 106.496
static uint16_t  *gamebuf   = nullptr;   // solo se il PPA non c'e'
static size_t     fb_sz = 0, gb_sz = 0;

static uint8_t  videoreg = 0;
static uint8_t  scroll_x = 0;
static uint8_t  palette_bank = 0;
static bool     vblank_active = false;
static uint8_t  soundreg_a = 0, soundreg_b = 0;

static bool     coin_prec = false;
static int      coin_read_pulse = 0;

#if PH_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
static bool  ppa_ok = false;
#endif
static bool  ppa_direct = false;
static void *panel_fb = nullptr;

// ---------------------------------------------------------------- bus Z80
static uint8_t ph_rd(uint16_t a)
{
    if (a < 0x4000) return rom ? rom[a] : 0xFF;

    if (a <= 0x4FFF)                              // VRAM, pagina corrente
        return vram[((videoreg & 1) << 12) | (a & 0x0FFF)];

    if (a <= 0x6FFF) return 0xFF;                 // zona di sola scrittura

    if (a <= 0x77FF) {
        // ⛔ IN0 e' ATTIVO BASSO: a riposo TUTTI i bit valgono 1. Con la
        // convenzione opposta il gioco vede scudo+destra+sinistra+fuoco premuti
        // insieme e la nave DERIVA — era il difetto che il sorgente ha pagato.
        const uint8_t b = bt_get_buttons();
        uint8_t v = 0xFF;
        // ⭐ Il gettone e' un IMPULSO di due letture: il gioco interroga la
        // porta molte volte per quadro, e senza l'impulso una pressione
        // varrebbe molti crediti ([[spinner_cinque_porting_cabinatone]]: il
        // gettone di GOINDOL e' `PORT_IMPULSE(1)`).
        if (coin_read_pulse > 0) { v &= ~0x01; coin_read_pulse--; }
        if (b & B_START) v &= ~0x02;              // bit 1 START1
        if (b & B_FIRE)  v &= ~0x10;              // bit 4 SPARO
        if (b & B_RIGHT) v &= ~0x20;              // bit 5 DESTRA
        if (b & B_LEFT)  v &= ~0x40;              // bit 6 SINISTRA
        if (b & B_EXTRA) v &= ~0x80;              // bit 7 SCUDO
        return v;
    }

    // DSW0 + VBLANK sul bit 7, attivo basso (vblank -> 0).
    return (uint8_t)((PH_DSW0 & 0x7F) | (vblank_active ? 0x00 : 0x80));
}

static void ph_wr(uint16_t a, uint8_t v)
{
    if (a < 0x4000) return;                        // ROM

    if (a <= 0x4FFF) { vram[((videoreg & 1) << 12) | (a & 0x0FFF)] = v; return; }

    if (a <= 0x57FF) {                             // videoreg
        videoreg = v;
        palette_bank = (uint8_t)((v >> 1) & 1);
        return;
    }
    if (a <= 0x5FFF) { scroll_x = v; return; }     // scroll del BG
    if (a <= 0x67FF) { soundreg_a = v; return; }   // suono A
    if (a <= 0x6FFF) { soundreg_b = v; return; }   // suono B
}

static uint8_t ph_in(uint16_t)        { return 0xFF; }
static void    ph_out(uint16_t, uint8_t) { }

static const Z80Bus PH_BUS = { ph_rd, ph_wr, ph_in, ph_out, ph_rd };

// ---------------------------------------------------------------- esecuzione
static void ph_run_frame(void)
{
    // Il gettone si campiona UNA volta per quadro e diventa un impulso.
    // ⚠️ Nessuna guardia su `bt_is_connected()`: azzererebbe anche la plancia
    // del mobile ([[feedback_guardia_sbagliata_sull_input]]).
    const bool coin_now = (bt_get_buttons() & B_COIN) != 0;
    if (coin_now && !coin_prec) coin_read_pulse = 2;
    coin_prec = coin_now;

    // Due fasi a CICLI VERI. `ExecZ80` torna i cicli **RIMASTI**, negativi se
    // l'ultima istruzione ha sforato: si risomma il resto alla richiesta dopo,
    // cosi' su un secondo il conto non deriva di un ciclo.
    // ⭐ E' l'idiom identico di `arkanoid.cpp:818`, che gira sul cabinato: non
    // se ne inventa un altro ([[feedback_porta_non_riprogettare]]).
    static int resto = 0;

    vblank_active = false;                        // display attivo: bit 7 = 1
    resto = ExecZ80(&cpu, PH_CYC_DISPLAY + resto);

    vblank_active = true;                         // vblank: bit 7 = 0
    resto = ExecZ80(&cpu, PH_CYC_VBLANK + resto);
    // ⛔ Nessun interrupt: Phoenix si sincronizza SOLO col polling del bit 7.
}

// ---------------------------------------------------------------- disegno
// Decodifica una volta sola i 256 tile di un piano: due piani grezzi come
// stanno nella ROM -> un byte di pen (0..3) per pixel.
// ⭐ Si fa al caricamento e non per pixel: il pen si legge ~106.000 volte per
// quadro ([[feedback_ottimizzare_contando_accessi]]).
static void ph_decodifica(const uint8_t *gfx, uint8_t *out)
{
    for (int code = 0; code < 256; code++)
        for (int py = 0; py < 8; py++) {
            const uint8_t p0 = gfx[code * 8 + py];
            const uint8_t p1 = gfx[code * 8 + py + 0x800];
            for (int px = 0; px < 8; px++)
                out[(code << 6) | (py << 3) | px] =
                    (uint8_t)(((p0 >> px) & 1) | (((p1 >> px) & 1) << 1));
        }
}

static void ph_render(void)
{
    const uint8_t *vp = vram + ((videoreg & 1) << 12);

    for (int row = 0; row < PH_ROWS; row++) {
        uint16_t *riga0 = fb + (size_t)row * 8 * PH_W;

        // --- BG, con lo scroll orizzontale e l'avvolgimento a 256 ---
        // MAME: `col = (code >> 5) | 0x00 | (palette_bank << 4)`, pen dal
        // gfx_set 0 -> voce = col * 4 + pen.
        for (int t = 0; t < PH_COLS; t++) {
            const uint8_t code = vp[row * PH_COLS + t + 0x800];
            const uint16_t *pal = &cmap[(((code >> 5) | (palette_bank << 4)) & 0x1F) * 4];
            const uint8_t *pens = &bg_pens[(size_t)code << 6];
            const int x0 = (t * 8 - (int)scroll_x) & 0xFF;

            if (x0 <= PH_W - 8) {
                for (int sr = 0; sr < 8; sr++) {
                    const uint8_t *rp = &pens[sr << 3];
                    uint16_t *p = riga0 + (size_t)sr * PH_W + x0;
                    for (int px = 0; px < 8; px++) p[px] = pal[rp[px]];
                }
            } else {                                // spezzato dall'avvolgimento
                const int n = PH_W - x0;
                for (int sr = 0; sr < 8; sr++) {
                    const uint8_t *rp = &pens[sr << 3];
                    uint16_t *l = riga0 + (size_t)sr * PH_W;
                    for (int px = 0; px < n; px++)     l[x0 + px]  = pal[rp[px]];
                    for (int px = n; px < 8; px++)     l[px - n]   = pal[rp[px]];
                }
            }
        }

        // --- FG sopra, SENZA scroll, pen 0 trasparente ---
        // MAME: `col = (code >> 5) | 0x08 | (palette_bank << 4)`, gfx_set 1.
        for (int t = 0; t < PH_COLS; t++) {
            const uint8_t code = vp[row * PH_COLS + t];
            const uint16_t *pal = &cmap[(((code >> 5) | 0x08 | (palette_bank << 4)) & 0x1F) * 4];
            const uint8_t *pens = &fg_pens[(size_t)code << 6];
            const int x0 = t * 8;
            for (int sr = 0; sr < 8; sr++) {
                const uint8_t *rp = &pens[sr << 3];
                uint16_t *p = riga0 + (size_t)sr * PH_W + x0;
                for (int px = 0; px < 8; px++) if (rp[px]) p[px] = pal[rp[px]];
            }
        }
    }
}

// ---------------------------------------------------------------- scala/blit
static void ph_scale(void)
{
#if PH_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};
        op.in.buffer          = fb;
        op.in.pic_w           = PH_W;   op.in.pic_h   = PH_H;
        op.in.block_w         = PH_W;   op.in.block_h = PH_H;   // tutto visibile
        op.in.block_offset_x  = 0;      op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? PH_OX : 0;
        op.out.block_offset_y = direct ? PH_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = PH_ROT_PPA;
        // ⚠️ Con **180** gli assi NON si scambiano (lo fanno solo 90 e 270):
        // la scala X si riferisce a GW e la Y a GH, dritte
        // ([[ppa_srm_ordine_operazioni]]). Era proprio questo scambio di troppo
        // a completare il difetto della rotazione.
        op.scale_x            = (float)GW / (float)PH_W;   // 800/256 = 3,125
        op.scale_y            = (float)GH / (float)PH_H;   // 598/208 = 2,875
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) { ppa_direct = direct; return; }
        ppa_ok = false;
    }
#endif
    // Ripiego software: nessuna rotazione, solo scala. Serve a non restare col
    // nero se il PPA non c'e'.
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)PH_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)PH_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)y * ystep) >> 16) * PH_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void ph_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(PH_OX, PH_OY, PH_OX + GW, PH_OY + GH, gamebuf);
}

// ⛔⛔ La barra del volume va nella BANDA NERA del PANNELLO, in pixel di
// pannello e non di gioco, e il criterio per copiarla e' **come sta il
// monitor**: qui e' girato, come su SUPER COBRA, quindi sono le sue misure
// ([[feedback_barra_volume_player_autonomi]]).
static void ph_vol_bar_pannello(void)
{
    static int ultimo = -2;
    const bool acceso = bt_vol_mode();
    const int  fill   = acceso ? bt_vol_pct() : -1;
    if (fill == ultimo) return;
    ultimo = fill;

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

// ============================================================ audio
// ⭐⭐ LA SINTESI E' QUELLA DEL SORGENTE, INTATTA, E GIRA A 24 kHz. Non e' una
// scelta di gusto: le costanti che dipendono dal ritmo sono cinque
// (`24000/(fire_freq*2)`, `24000/5`, `*65536/24000`, le soglie degli inviluppi,
// il cooldown in campioni). Ritoccarle sarebbe stato cinque occasioni di
// sbagliare su un suono gia' tarato, quindi si ricampiona
// ([[feedback_adattare_il_ritmo_non_le_costanti]]).
#define PH_SYNTH_RATE 24000
#define PH_OUT_FRAMES 256                   // frame a 32 kHz per blocco
#define PH_IN_SAMPLES 192                   // 256 x 3/4, esatto
// ⭐ GUADAGNO, e non e' un numero a caso. La sintesi del sorgente esce a
// **picco 961 su 32767** (misurato dal banco, `mk_phoenixtest.py audio`): li'
// non e' un problema perche' `valueToBuffer()` la moltiplica per 128/volume,
// cioe' fino a x128. Qui il volume sta nel registro 0x32 del codec e i campioni
// arrivano all'I2S come sono: senza guadagno il gioco esce a -30 dB rispetto
// agli altri. x8 porta il picco a **7.688**, con quattro volte di margine prima
// di tosare — e il banco lo RIMISURA, cosi' non e' un'opinione.
#define PH_GAIN 8

static bool     audio_ok = false;
static int16_t *aud_out  = nullptr;         // PH_OUT_FRAMES x 2 (stereo)

// stato della sintesi (era membro di Audio su SPINNERINO)
static uint32_t ph_noise_rng = 1, ph_lfsr = 1;
static int32_t  ph_n_lpf = 0;
static int32_t  ph_expl_env = 0, ph_expl_cooldown = 0, ph_expl_lpf1 = 0, ph_expl_lpf2 = 0;
static bool     ph_mel_active = false;
static uint8_t  ph_mel_tune = 0;
static int      ph_mel_idx = 0;
static int32_t  ph_mel_timer = 0;
static uint16_t ph_mel_freq = 0;
static uint32_t ph_mel_phase = 0;
static int16_t  fire_env = 0, hit_env = 0, fire_cnt = 0;
static uint16_t fire_freq = 0;
static int8_t   fire_tog = 1;
static uint8_t  last_a = 0, last_b = 0;
static uint8_t  sweep_div = 0;

// Le melodie, trascritte tali e quali: 0 = tieni la nota, 0xFFFF = fine.
static const uint16_t TUNE_ROMANCE[] = {
    440,0,440,0,440,0, 440,0,392,0,349,0, 349,0,330,0,294,0, 294,0,349,0,440,0,
    587,0,  0,0,  0,0, 587,0,523,0,466,0, 466,0,440,0,392,0, 392,0,440,0,466,0,
    440,0,466,0,440,0, 554,0,466,0,440,0, 440,0,392,0,349,0, 349,0,330,0,294,0,
    330,0,330,0,330,0, 330,0,349,0,330,0, 294,0,349,0,440,0, 587,0,  0,0,  0,0,
    0xFFFF
};
static const uint16_t TUNE_FUR_ELISE[] = { 659,622,659,622,659,494,587,523,440,0xFFFF };
static const uint16_t TUNE_WARNING[]   = { 523,784,523,784,523,784,523,784,0xFFFF };
static const uint16_t *TUNES[4] = { TUNE_ROMANCE, TUNE_WARNING, TUNE_FUR_ELISE, TUNE_ROMANCE };

// UN campione a 24 kHz. E' il corpo del ciclo del sorgente, per campione.
static int16_t ph_synth_sample(void)
{
    int32_t value = 0;

    if (ph_expl_env > 0) {                       // esplosione della navetta
        const uint32_t bit = ((ph_noise_rng >> 0) ^ (ph_noise_rng >> 3)) & 1;
        ph_noise_rng = (ph_noise_rng >> 1) | (bit << 16);
        const int32_t noise = (ph_noise_rng & 1) ? 246 : -246;
        ph_expl_lpf1 += (noise - ph_expl_lpf1) >> 2;
        ph_expl_lpf2 += (ph_expl_lpf1 - ph_expl_lpf2) >> 2;
        const int32_t env_q = (ph_expl_env * ph_expl_env) / 12000;
        value += (ph_expl_lpf2 * env_q) / 3000;
        ph_expl_env--;
    }

    if (fire_env > 0) {                          // sparo / ali
        if (++sweep_div >= 4) { sweep_div = 0; if (fire_freq > 200) fire_freq--; }
        fire_cnt++;
        uint16_t mezzo = (uint16_t)(PH_SYNTH_RATE / (fire_freq * 2));
        if (mezzo < 2) mezzo = 2;
        if (fire_cnt >= (int16_t)mezzo) { fire_cnt = 0; fire_tog = (int8_t)-fire_tog; }
        const uint32_t bit = ((ph_lfsr >> 0) ^ (ph_lfsr >> 3)) & 1;
        ph_lfsr = (ph_lfsr >> 1) | (bit << 16);
        const int16_t ns = (ph_lfsr & 1) ? 50 : -50;
        const int16_t mix = (int16_t)(fire_tog * 100 + (ns >> 1));
        value += (mix * (int32_t)fire_env) / 3000;
        fire_env--;
    }

    if (hit_env > 0) {                           // esplosioni dei nemici
        const uint32_t bit = ((ph_noise_rng >> 0) ^ (ph_noise_rng >> 3)) & 1;
        ph_noise_rng = (ph_noise_rng >> 1) | (bit << 16);
        const int16_t noise = (ph_noise_rng & 1) ? 180 : -180;
        ph_n_lpf += (noise - ph_n_lpf) >> 2;
        value += (ph_n_lpf * (int32_t)hit_env) / 8000;
        hit_env--;
    }

    if (ph_mel_active) {                         // la melodia
        if (--ph_mel_timer == 0) {
            const uint16_t *t = TUNES[ph_mel_tune & 3];
            const uint16_t f = t[ph_mel_idx];
            if (f == 0xFFFF) { ph_mel_active = false; ph_mel_freq = 0; }
            else {
                if (f != 0) ph_mel_freq = f;
                if (++ph_mel_idx >= 100) ph_mel_idx = 99;
                ph_mel_timer = PH_SYNTH_RATE / 5;          // ~200 ms per passo
            }
        }
        if (ph_mel_freq) {
            ph_mel_phase += (uint32_t)ph_mel_freq * 65536U / PH_SYNTH_RATE;
            const int16_t m  = (ph_mel_phase & 0x8000) ? 28 : -28;
            const int16_t m2 = ((ph_mel_phase << 1) & 0x8000) ? 14 : -14;
            value += m + m2;
        }
    }

    value *= PH_GAIN;
    if (value >  32767) value =  32767;
    if (value < -32768) value = -32768;
    return (int16_t)value;
}

// I fronti dei due latch, come nel sorgente: una volta per blocco.
static void ph_synth_fronti(void)
{
    if (ph_expl_cooldown > 0) ph_expl_cooldown--;

    const uint8_t a = soundreg_a, b = soundreg_b;
    if (a != last_a) {
        const uint8_t lvl = a & 0x0F, fsel = (uint8_t)((a >> 4) & 3);
        last_a = a;
        if (lvl == 15 && fsel == 0 && ph_expl_cooldown == 0) {
            ph_expl_env = 12000; ph_expl_cooldown = 1875;   // ~5 s
            ph_expl_lpf1 = ph_expl_lpf2 = 0;
        } else if (lvl) {
            static const uint16_t FREQ[4] = { 800, 1200, 1700, 2400 };
            fire_freq = FREQ[fsel];
            fire_env  = 3000;
        }
    }
    if (b != last_b) {
        const uint8_t old = last_b;
        last_b = b;
        if ((b & 0x0F) && hit_env < 1500) hit_env = 8000;
        const uint8_t ot = (uint8_t)((old >> 6) & 3), nt = (uint8_t)((b >> 6) & 3);
        if (nt != ot && nt != 0) {
            ph_mel_tune = nt; ph_mel_idx = 0; ph_mel_timer = 1; ph_mel_active = true;
        }
        if (nt == 0 && ot != 0) { ph_mel_active = false; ph_mel_freq = 0; }
    }
}

// Ricampionatore lineare 24 -> 32 kHz. Rapporto ESATTO 3/4, quindi non deriva:
// lo stato e' due campioni consecutivi piu' una frazione a 16.16.
static int16_t rs_prev = 0, rs_cur = 0;
static uint32_t rs_frac = 0;
#define RS_STEP ((uint32_t)((PH_SYNTH_RATE << 16) / 32000))   // 0,75 << 16 = 49152

static void ph_audio_block(void)
{
    ph_synth_fronti();
    for (int i = 0; i < PH_OUT_FRAMES; i++) {
        const int32_t d = (int32_t)rs_cur - (int32_t)rs_prev;
        const int16_t s = (int16_t)((int32_t)rs_prev + ((d * (int32_t)(rs_frac >> 8)) >> 8));
        aud_out[2 * i] = aud_out[2 * i + 1] = s;
        rs_frac += RS_STEP;
        while (rs_frac >= 0x10000) {
            rs_frac -= 0x10000;
            rs_prev = rs_cur;
            rs_cur  = ph_synth_sample();
        }
    }
    // ⭐ La write BLOCCA finche' il DMA non ha consumato: e' l'orologio
    // dell'audio ([[feedback_task_audio_indietro_watchdog]]).
    audio_pce_write(aud_out, PH_OUT_FRAMES);
}

static void ph_audio_init(void)
{
    // ⛔⛔⛔ L'audio si inizializza PRIMA del framebuffer: chi arriva prima si
    // serve sulla RAM interna ([[feedback_audio_muto_e_ram_interna]]).
    audio_pce_begin();
    aud_out = (int16_t *)heap_caps_malloc(PH_OUT_FRAMES * 2 * sizeof(int16_t),
                                         MALLOC_CAP_INTERNAL);
    if (!aud_out) aud_out = (int16_t *)heap_caps_malloc(PH_OUT_FRAMES * 2 * sizeof(int16_t),
                                                       MALLOC_CAP_SPIRAM);
    audio_ok = (aud_out != nullptr);
    if (audio_ok) memset(aud_out, 0, PH_OUT_FRAMES * 2 * sizeof(int16_t));
}

static void ph_audio_task(void *arg) { (void)arg; for (;;) ph_audio_block(); }

// ---------------------------------------------------------------- caricamento
static bool ph_load_all(char *err, size_t errlen)
{
    if (!sd_mount_ready()) { snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED")); return false; }

    // ROM in PSRAM: la si legge una volta per fetch, non una per pixel.
    rom = (uint8_t *)heap_caps_malloc(PH_ROM_SIZE, MALLOC_CAP_SPIRAM);
    // I buffer CALDI in RAM interna: i pen si leggono ~106.000 volte per quadro
    // e la tavolozza altrettanto ([[feedback_ottimizzare_contando_accessi]]).
    vram    = (uint8_t  *)heap_caps_calloc(1, 2 * 0x1000, MALLOC_CAP_INTERNAL);
    bg_pens = (uint8_t  *)heap_caps_malloc(256 * 64, MALLOC_CAP_INTERNAL);
    fg_pens = (uint8_t  *)heap_caps_malloc(256 * 64, MALLOC_CAP_INTERNAL);
    cmap    = (uint16_t *)heap_caps_malloc(PH_CMAP_VOCI * 2, MALLOC_CAP_INTERNAL);
    if (!rom || !vram || !bg_pens || !fg_pens || !cmap) {
        snprintf(err, errlen, TR("RAM INTERNA ESAURITA", "INTERNAL RAM FULL")); return false;
    }

    if (sd_read_exact("/sdcard/phoenix/rom.bin", rom, PH_ROM_SIZE) != PH_ROM_SIZE) {
        snprintf(err, errlen, TR("MANCA/ERRATO /sdcard/phoenix/rom.bin", "MISSING/BAD /sdcard/phoenix/rom.bin")); return false;
    }
    if (sd_read_exact("/sdcard/phoenix/cmap.bin", cmap, PH_CMAP_VOCI * 2) != PH_CMAP_VOCI * 2) {
        snprintf(err, errlen, TR("MANCA/ERRATO /sdcard/phoenix/cmap.bin", "MISSING/BAD /sdcard/phoenix/cmap.bin")); return false;
    }

    // I tile grezzi servono solo per la decodifica: si leggono in un buffer di
    // passaggio in PSRAM e si RESTITUISCE subito. Sono 8 KB che non hanno
    // motivo di restare in interna per tutta la partita.
    uint8_t *grezzi = (uint8_t *)heap_caps_malloc(PH_TILE_SIZE, MALLOC_CAP_SPIRAM);
    if (!grezzi) { snprintf(err, errlen, TR("MEMORIA ESAURITA (tile)", "OUT OF MEMORY (tile)")); return false; }
    bool ok = true;
    if (sd_read_exact("/sdcard/phoenix/bgtiles.bin", grezzi, PH_TILE_SIZE) != PH_TILE_SIZE) {
        snprintf(err, errlen, TR("MANCA/ERRATO /sdcard/phoenix/bgtiles.bin", "MISSING/BAD /sdcard/phoenix/bgtiles.bin")); ok = false;
    } else ph_decodifica(grezzi, bg_pens);
    if (ok && sd_read_exact("/sdcard/phoenix/fgtiles.bin", grezzi, PH_TILE_SIZE) != PH_TILE_SIZE) {
        snprintf(err, errlen, TR("MANCA/ERRATO /sdcard/phoenix/fgtiles.bin", "MISSING/BAD /sdcard/phoenix/fgtiles.bin")); ok = false;
    } else if (ok) ph_decodifica(grezzi, fg_pens);
    heap_caps_free(grezzi);
    return ok;
}

// ---------------------------------------------------------------- messaggi
static void ph_text_direct(int x, int y, const char *s, uint16_t fg, int SCALA);

static void ph_fatal(const char *msg)
{
    lcd.clear_fb_black();
    for (int k = 0; k < 3; k++) {
        ph_text_direct(40, 240, "PHOENIX", 0xFFE0, 5);
        ph_text_direct(40, 320, msg, 0xF800, 3);
        ph_text_direct(40, 380, TR("START torna al menu", "START back to menu"), 0x8C51, 2);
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
//     vram (2 pagine da 4 KB)          8.192
//     bg_pens + fg_pens               32.768   <- i pen, letti per pixel
//     cmap                                512
//     aud_out                           1.024
//     fb (256x208x2)                  106.496  <- con ripiego in PSRAM
//     ------------------------------------------
//                                    169.472 byte su ~305.000
// La ROM (16 KB) sta in PSRAM. I 106 KB del framebuffer stanno SOTTO i ~120 KB
// oltre i quali su questa scheda il quadro si paga due volte (il caso POPEYE in
// [[feedback_ottimizzare_contando_accessi]]): qui il margine c'e'.
static void ph_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)PH_W * PH_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();
    // scritta di caricamento: la formula canonica di TUTTI i giochi di questa
    // console — scala 6, centrata sul PANNELLO ([[feedback_overlay_caratteri_grandi]]).
    ph_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                   TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    videoreg = 0; scroll_x = 0; palette_bank = 0; vblank_active = false;
    soundreg_a = soundreg_b = 0;
    coin_prec = false; coin_read_pulse = 0;
    last_a = last_b = 0;
    fire_env = hit_env = fire_cnt = 0; fire_freq = 0; fire_tog = 1; sweep_div = 0;
    ph_expl_env = ph_expl_cooldown = ph_expl_lpf1 = ph_expl_lpf2 = 0;
    ph_n_lpf = 0; ph_noise_rng = ph_lfsr = 1;
    ph_mel_active = false; ph_mel_tune = 0; ph_mel_idx = 0; ph_mel_timer = 0;
    ph_mel_freq = 0; ph_mel_phase = 0;
    rs_prev = rs_cur = 0; rs_frac = 0;

    if (!ph_load_all(err, sizeof(err))) ph_fatal(err);

#if PH_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    z80_bus_set(&PH_BUS);
    ResetZ80(&cpu);
    cpu.IAutoReset = 1;
    cpu.TrapBadOps = 0;

    bt_input_begin();

    ph_audio_init();
    if (audio_ok) {
        // ⚠️ La create si CONTROLLA ([[feedback_stack_task_prenotato_per_primo]]).
        if (xTaskCreatePinnedToCore(ph_audio_task, "ph_audio", 4096,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            audio_ok = false;
    }

    fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    if (!fb || !gamebuf) ph_fatal(TR("MEMORIA VIDEO ESAURITA", "OUT OF VIDEO MEMORY"));
    memset(fb, 0, fb_sz); memset(gamebuf, 0, gb_sz);

    lcd.clear_fb_black();

    uint32_t fcount = 0;
    int64_t start_held_since = 0;
    // ⭐⭐ L'ACCUMULATORE. L'emulazione va a tempo VERO e non a «un quadro per
    // disegno»: se scala e blit sforano il periodo, il gioco NON rallenta in
    // proporzione. Senza il resto che si consuma, la divisione intera a 40 fps
    // darebbe 1 invece di 1,5 e resterebbe inchiodata a 1
    // ([[feedback_multi_step_emulation]]).
    int64_t emul_acc = 0;
    int64_t t_prec = esp_timer_get_time();

    for (;;) {
        const int64_t t0 = esp_timer_get_time();
        int64_t dt = t0 - t_prec;
        t_prec = t0;
        if (dt > 500000) dt = FRAME_US;          // risincronizza dopo una pausa
        emul_acc += dt;
        int passi = (int)(emul_acc / FRAME_US);
        emul_acc -= (int64_t)passi * FRAME_US;   // il RESTO si conserva
        if (passi < 1) passi = 1;
        if (passi > 6) passi = 6;                // tetto: non si rincorre l'infinito
        for (int p = 0; p < passi; p++) ph_run_frame();

        ph_render();
        ph_scale();
        ph_flush();
        if (ppa_direct) ph_vol_bar_pannello();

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

void phoenix_start(void)
{
    xTaskCreatePinnedToCore(ph_task, "phoenix", 16384, nullptr, 5, nullptr, 1);
}

// ---------------------------------------------------------------- testo
#include "font8x8.h"
static void ph_text_direct(int x, int y, const char *s, uint16_t fg, int SCALA)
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

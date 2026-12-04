// ============================================================================
// pce_glue.cpp — "colla" tra il core pce-go (PC Engine) e l'hardware CABINATONE
//
//   Callback del core: osd_gfx_framebuffer / osd_input_read / osd_vsync
//   + init display DSI (JD9165), caricamento ROM, task di emulazione.
//
// PIPELINE A DUE CORE (per la fluidita'):
//   - core 1: TASK EMULAZIONE  -> produce frame 8bpp in doppio buffer (fb8[0/1])
//   - core 0: TASK RENDERING    -> scala+ruota su bande in RAM interna e le manda
//                                  al pannello col DMA2D
//   Handoff via 2 code (q_free / q_ready): niente copie condivise, niente tearing.
//   Tempo/frame = max(emulazione, rendering) invece della somma.
//
// FASE 1: solo VIDEO. Input e audio nelle fasi successive.
// ============================================================================
#include <Arduino.h>
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_system.h"        // esp_reset_reason()
#include "esp_cache.h"         // esp_cache_msync() per la schermata rossa di RAM esaurita
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "audio_pce.h"
#include "sd_rom.h"
#include "menu.h"
#include "rientro.h"
#include ROM_HEADER

extern "C" {
  #include "pce-go.h"          // InitPCE / LoadCard / RunPCE / PalettePCE + XBUF_*
  #include "pce.h"             // la struct PCE: serve al riquadro diagnostico
}

extern jd9165_lcd lcd;         // oggetto display definito nel .ino

// ============================================================================
// ⭐⭐⭐ SCALATURA COL PPA — l'acceleratore 2D del P4. **Solo PC Engine**: i
// giochi arcade hanno il loro percorso e questo file non li tocca.
//
// PERCHE'. Misurato sul cabinato con due referti dell'utente (38 bande ->
// 21.840 us, 75 bande -> 24.050 us): il renderer costa **~19.600 us fissi** piu'
// ~60 us a banda. Anche azzerando le bande resterebbe fuori dai 16.667 us di un
// quadro. Il costo fisso e' la CPU che scala 336.000 pixel a mano e poi li copia
// nel framebuffer del pannello.
// ✅ Col PPA la CPU converte solo i pixel NATIVI (256x240 = 61.440, cioe' **cinque
// volte meno**) e scala+copia le fa il chip.
//
// LE TRAPPOLE, tutte gia' pagate in questo progetto e rispettate qui:
//  1. struct `ppa_srm_oper_config_t` **SEMPRE azzerata** (`= {}`): con
//     `rotation_angle` non inizializzato il driver fa abort(), non errore
//     ([[esp32p4_ppa_srm_vincoli]]).
//  2. `out.buffer` allineato a **128 byte** e `buffer_size` multiplo di 128.
//  3. ⛔ **niente `esp_cache_msync(C2M)` su gamebuf dopo il PPA**: il PPA scrive
//     in DMA, e riversarci sopra la cache stantia CANCELLA il quadro — costo
//     documentato: 4 flash ([[esp32p4_cache_msync_ppa_gamebuf]]). Il writeback
//     serve solo su `nat`, che lo riempie la CPU.
//  4. ⛔ **niente PPA direttamente dentro il framebuffer del pannello**: su
//     questa scheda il quadro non compare ([[p4_ppa_diretto_pannello_non_si_vede]]).
//     Si scala in `gamebuf` e si presenta con `lcd_draw_bitmap`.
//  5. La scala e' **quantizzata a 1/16** prima di calcolare il riquadro: il PPA
//     tronca i valori non rappresentabili, e se il riquadro fosse calcolato su
//     un fattore diverso da quello davvero applicato l'immagine uscirebbe
//     spostata. (Per tutti i giochi PCE viene 2,5 esatti = 40/16.)
//  6. **Riserva software**: se il PPA fallisce o il gioco e' ruotato si usa il
//     percorso a bande di prima, che resta li' intatto. Un fallimento non puo'
//     congelare lo schermo.
// ⚠️ La rotazione col PPA NON e' implementata apposta: oggi nessun gioco PCE la
//    usa (Galaga e' stato raddrizzato, il marker "tate" e' un opt-in), e sbagliare
//    il verso costa un flash. I giochi ruotati continuano col percorso a bande.
#if __has_include("driver/ppa.h")
  #include "driver/ppa.h"
  #define PCE_HAS_PPA 1
#else
  #define PCE_HAS_PPA 0
#endif
#define PCE_ALIGN128(n)  (((n) + 127u) & ~127u)

// ============================================================================
// ⭐ RIQUADRO DIAGNOSTICO — due righe in alto, dietro un #define.
//
// NON e' un flash diagnostico dei tanti: e' **UNO strumento permanente messo
// una volta**, la forma che [[feedback_fps_a_passo_fisso_sono_ciechi]] consente
// e chiede. Il PC Engine LO AVEVA fino all'11/7 (g_fps/g_emu_us/g_render_us) ed
// e' esattamente cosi' che venne diagnosticata la regressione «tutti i giochi
// lenti» di quel giorno. Fu tolto quando tutto andava bene.
//
// Risponde alle DUE domande che nessuna analisi statica ha saputo chiudere:
//  1. CHI E' IN RITARDO, l'emulazione (core 1) o il rendering (core 0)?
//     -> ATT e' il tempo che l'emulatore passa BLOCCATO ad aspettare un buffer
//        libero: se e' grande, il collo di bottiglia e' il RENDERING.
//  2. DOVE SONO FINITI I BUFFER? `I` = RAM interna (veloce), `P` = PSRAM.
//     Se VRAM o RAM sono `P`, il ripiego di pce_alloc_calda e' scattato e
//     l'interna era finita.
// ⭐⭐⭐ SPENTO IL 2026-08-20, A CACCIA FINITA — **ma NON rimosso**, e la
// differenza conta. Rimetterlo a 1 e' un `#define`: la prossima volta che il PC
// Engine «va lento» non si ricomincia da capo a indovinare, si accende questo e
// in tre secondi si sa CHI e' in ritardo e DOVE sono finiti i buffer.
// Oggi ha chiuso in UN flash cio' che cinque flash di ipotesi non avevano
// trovato ([[feedback_una_modifica_per_flash]]).
// Costo a 0: **zero byte** — tutto il blocco sparisce col preprocessore.
/* ⭐⭐ CABINATONE 2026-09-21: ACCESO. E' lo strumento permanente che dice
 * DOVE sono finiti i cinque buffer che contano (`I` interna / `P` PSRAM) e
 * quanti KB di interna restano liberi. Serve adesso perche' `pce_alloc_calda`
 * ripiega in PSRAM **in silenzio** quando la RAM interna scende sotto la
 * soglia, e la VRAM in PSRAM = gioco rallentato senza nessun avviso
 * ([[feedback_riciclo_al_rientro_e_una_bugia]]).
 * Non e' un flash diagnostico: e' un indicatore messo una volta, che la
 * prossima volta evita di indovinare ([[feedback_fps_a_passo_fisso_sono_ciechi]]). */
#define PCE_DIAG 0   /* ⭐ 21/09: acceso per trovare la VRAM finita in PSRAM,
                      * poi RISPENTO su richiesta dell'utente. La riga
                      * `FB/ST/VR/RA` + i KB liberi si riaccendono mettendo 1:
                      * e' il modo di non indovinare mai piu' dove sono finiti
                      * i buffer ([[feedback_riciclo_al_rientro_e_una_bugia]]). */
#if PCE_DIAG
#include "esp_memory_utils.h"   // esp_ptr_internal()
#include "font8x8.h"
static volatile uint32_t g_d_frame_us = 0;   // periodo fra due fine-quadro
static volatile uint32_t g_d_wait_us  = 0;   // quanto l'EMU aspetta il renderer
static volatile uint32_t g_d_rend_us  = 0;   // quanto dura render_frame()
static char     g_d_mem[32] = "";            // dove sono finiti i buffer
static uint32_t g_d_int_k   = 0;             // RAM interna libera, in KB

// ⚠️ Il testo e' piu' ALTO di una banda (STRIP_H = 16 righe) e va quindi
// disegnato **a pezzi**: ogni banda ne rende solo le righe che le competono.
// Per questo la funzione riceve `y0banda`/`rows` e ritaglia. Senza, alla scala 3
// si vedrebbe solo la prima fetta di ogni carattere.
#define DIAG_SC   3            // <- ingrandimento del testo (1 = 8 px, 3 = 24 px)
#define DIAG_OMBRA 1           // contorno nero: leggibile anche sul gioco chiaro

static void diag_glifo(uint16_t *dst, int stride, int y0banda, int rows,
                       int x, int y, const char *s, uint16_t fg, int SC)
{
    for (int ci = 0; s[ci]; ci++) {
        char c = s[ci];
        if (c < 0x20 || c > 0x7E) c = 0x20;
        const uint8_t *g = FONT8X8[c - 0x20];
        for (int row = 0; row < 8; row++) {
            const uint8_t bits = g[row];
            if (!bits) continue;
            for (int dy = 0; dy < SC; dy++) {
                const int py = y + row * SC + dy - y0banda;   // riga DENTRO la banda
                if (py < 0 || py >= rows) continue;           // non tocca a questa
                uint16_t *drow = dst + (size_t)py * stride;
                for (int col = 0; col < 8; col++) {
                    if (!(bits & (1 << col))) continue;
                    for (int dx = 0; dx < SC; dx++) {
                        const int px = x + (ci * 8 + col) * SC + dx;
                        if (px < 0 || px >= stride) continue;
                        drow[px] = fg;
                    }
                }
            }
        }
    }
}

// una riga con l'ombra nera intorno, cosi' si legge su qualunque gioco
static void diag_riga(uint16_t *dst, int stride, int y0banda, int rows,
                      int x, int y, const char *s, uint16_t fg, int SC)
{
#if DIAG_OMBRA
    const int o = (SC > 1) ? SC / 2 : 1;
    diag_glifo(dst, stride, y0banda, rows, x - o, y, s, 0x0000, SC);
    diag_glifo(dst, stride, y0banda, rows, x + o, y, s, 0x0000, SC);
    diag_glifo(dst, stride, y0banda, rows, x, y - o, s, 0x0000, SC);
    diag_glifo(dst, stride, y0banda, rows, x, y + o, s, 0x0000, SC);
#endif
    diag_glifo(dst, stride, y0banda, rows, x, y, s, fg, SC);
}
#endif

// ---------------------------------------------------------------- buffers
#define NBUF     2
// ⭐⭐⭐ 2026-08-20 — 49 KB DI RAM INTERNA RESTITUITI, e servono alla VRAM.
// Misurato sul cabinato col riquadro diagnostico: **INT 48K liberi e `VR P`**,
// cioe' la VRAM del PC Engine (64 KB, letta per ogni tile e ogni pixel di
// sprite) era finita in PSRAM perche' in interna non ci stava piu' — ed e' li'
// che se ne andavano i 77 ms per quadro (13 fps, con l'emulatore che NON
// aspettava il renderer: ATT 23 us).
// Due sprechi, tolti tutti e due:
//  1. **la banda era DOPPIA per niente.** `strip[0]/strip[1]` facevano
//     ping-pong per lasciare che il DMA della prima si sovrapponesse al
//     riempimento della seconda — ma `lcd_draw_bitmap` di questo pannello
//     chiama `esp_lcd_panel_draw_bitmap` su un DPI con **un solo framebuffer**:
//     e' una COPIA SINCRONA, quando torna ha gia' finito. Il secondo buffer non
//     si sovrapponeva a niente. -32 KB, e non cambia un pixel.
//  2. **16 righe erano piu' del necessario**: a 8 il lavoro totale e' identico
//     (stessi byte copiati, solo in piu' chiamate) perche' il costo e' la copia,
//     non la chiamata: 574 us per banda su 17.920 byte = 31 MB/s, cioe' e' la
//     memoria a decidere. -16 KB.
// Totale liberato: **49.152 byte**, che e' quanto manca alla VRAM per stare in
// RAM interna. [[feedback_ottimizzare_contando_accessi]]: la memoria veloce va
// a chi fa piu' accessi, e la VRAM ne fa centomila per quadro contro i due per
// pixel dei buffer video.
#define STRIP_H  8             // altezza banda di rendering (righe)
#define NSTRIP   1             // ⛔ NON rimettere 2: la draw e' sincrona

static uint8_t  *fb8[NBUF]   = { nullptr, nullptr }; // framebuffer 8bpp del core
static int       fw[NBUF]    = { 256, 256 };         // larghezza frame per buffer
static int       fh[NBUF]    = { 240, 240 };         // altezza  frame per buffer
static uint16_t *palette     = nullptr;              // 256 colori -> RGB565
static uint16_t *strip[NSTRIP] = { nullptr };        // banda interna (una sola: la draw e' sincrona)

// ---- percorso PPA (vedi il blocco in testa) --------------------------------
#if PCE_HAS_PPA
static ppa_client_handle_t ppa      = nullptr;
static bool                ppa_ok   = false;
static uint16_t           *nat      = nullptr;   // quadro NATIVO in RGB565 (PSRAM)
static uint16_t           *gamebuf  = nullptr;   // uscita gia' scalata  (PSRAM)
static size_t              nat_sz   = 0, gb_sz = 0;
#endif

static int         write_idx = 0;                    // buffer che l'emulatore riempie
static QueueHandle_t q_free  = nullptr;              // indici buffer liberi (emul)
static QueueHandle_t q_ready = nullptr;              // indici buffer pronti (render)

// stato del riquadro disegnato (solo il task rendering lo tocca)
static int last_ox = -1, last_oy = -1, last_ow = -1, last_oh = -1;

// ---- cattura screenshot per il menu boot ----------------------------------
//   AUTO: 1 sola volta per un gioco NUOVO (senza foto) al frame CAPTURE_AT_FRAME.
//   MANUALE: in gioco tieni COIN 2s e rilascia -> RISCRIVE la foto col frame
//            corrente (per sostituire screenshot che non piacciono).
//   g_shot_flash = frame residui del "flash" di conferma (solo cattura manuale).
#define CAPTURE_AT_FRAME  300          // ~5 s: passato il boot/title, buon frame
static char          g_art_name[64] = { 0 };
static volatile bool g_art_pending  = false;   // auto-cattura armata (gioco nuovo)
static volatile int  g_shot_flash   = 0;       // frame residui del flash di conferma
static volatile int  g_shot_fail    = 0;       // 0 = salvato (flash bianco), 1 = errore (rosso)

// rotazione ORARIA a runtime (0/90/180/270): default da config, override per-gioco
static volatile int g_screen_rot = SCREEN_ROT;


// ======================================================= CALLBACK DEL CORE
// Chiamata dal core DURANTE pce_run: il core disegna nel buffer che sta scrivendo.
extern "C" uint8_t *osd_gfx_framebuffer(int width, int height)
{
    if (width  > 0) fw[write_idx] = width;
    if (height > 0) fh[write_idx] = height;
    return fb8[write_idx] + 16;    // 16 byte di margine a sinistra
}

extern "C" void osd_input_read(uint8_t joypads[8])
{
#if BT_ENABLE
    // gamepad Bluetooth via C6 -> mappa sui tasti PC Engine (bit attivo-alto)
    const uint8_t b = bt_get_buttons();
    uint8_t j = 0;
    if (b & 0x01) j |= JOY_LEFT;
    if (b & 0x02) j |= JOY_RIGHT;
    if (b & 0x04) j |= JOY_UP;
    if (b & 0x08) j |= JOY_DOWN;
    if (b & 0x10) j |= JOY_B;        // A (FIRE)  -> bottone II   (invertiti A<->B)
    if (b & 0x80) j |= JOY_A;        // B (EXTRA) -> bottone I
    if (b & 0x20) j |= JOY_RUN;      // START -> RUN (avvia/pausa il gioco)
    if (b & 0x40) j |= JOY_SELECT;   // COIN/SELECT -> SELECT (credito/selezione)
    joypads[0] = j;
#else
    joypads[0] = 0;
#endif
}

// Chiamata dal core a fine frame: pubblica il frame e prende il prossimo buffer.
extern "C" void osd_vsync(void)
{
    int done = write_idx;
    xQueueSend(q_ready, &done, portMAX_DELAY);        // -> al renderer (core 0)

#if PCE_DIAG
    // ⭐ IL NUMERO CHE DECIDE: quanto l'emulatore resta FERMO ad aspettare che
    // il renderer gli liberi un buffer. Grande = il collo di bottiglia e' il
    // RENDERING (core 0); ~0 = il renderer sta in pari e il tempo se ne va
    // nell'EMULAZIONE (core 1).
    const int64_t d_a = esp_timer_get_time();
#endif
    int nxt;
    xQueueReceive(q_free, &nxt, portMAX_DELAY);       // prossimo buffer libero
    write_idx = nxt;                                  // (blocca se il render e' indietro)
#if PCE_DIAG
    {
        const int64_t d_b = esp_timer_get_time();
        static int64_t d_prev = 0;
        g_d_wait_us  = (uint32_t)(d_b - d_a);
        if (d_prev) g_d_frame_us = (uint32_t)(d_b - d_prev);
        d_prev = d_b;
    }
#endif

#if AUDIO_ENABLE
    audio_pce_pump();   // genera+scrive audio sul CORE EMU, non-bloccante (no contesa cross-core)
#endif

    // pacing ~60 fps a tempo (l'audio e' generato sopra, non-bloccante, sullo stesso core)
    static int64_t next_us = 0;
    int64_t now = esp_timer_get_time();
    if (next_us == 0) next_us = now;
    next_us += 16667;                                 // 1/60 s
    int64_t wait = next_us - now;
    if (wait > 1500)        vTaskDelay(pdMS_TO_TICKS((int)(wait / 1000)));
    else if (wait < -50000) next_us = now;            // troppo indietro: risincronizza
}

// ======================================================= RENDERING (core 0)
// schiarisce un pixel RGB565 verso il bianco (flash "foto salvata")
static inline uint16_t flash_lighten(uint16_t c, int a)
{
    int r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
    r += (31 - r) * a / 255; g += (63 - g) * a / 255; b += (31 - b) * a / 255;
    return (uint16_t)((r << 11) | (g << 5) | b);
}
// vira un pixel verso il rosso (flash "errore salvataggio")
static inline uint16_t flash_redden(uint16_t c, int a)
{
    int r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
    r += (31 - r) * a / 255; g += (0 - g) * a / 255; b += (0 - b) * a / 255;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

static void render_frame(int idx)
{
    const int w = fw[idx], h = fh[idx];
    if (w < 1 || h < 1) return;

    // Rotazione oraria a runtime (per-gioco) + scala uniforme che riempie il
    // pannello rispettando l'aspect ratio. Assi pannello: X = 1024, Y = 600.
    const int rot = g_screen_rot;
    const bool transposed = (rot == 90 || rot == 270);
    const int dimX = transposed ? h : w;   // 90/270 -> immagine trasposta
    const int dimY = transposed ? w : h;
    const float sfx = (float)LCD_H_RES / dimX;
    const float sfy = (float)LCD_V_RES / dimY;
    float s = (sfx < sfy) ? sfx : sfy;
    // ⚠️ QUANTIZZATA A 1/16 PRIMA di ricavarne il riquadro: il PPA lavora a passi
    // di 1/16 e TRONCA i fattori non rappresentabili senza dare errore. Se il
    // riquadro fosse calcolato su una scala diversa da quella davvero applicata,
    // l'immagine uscirebbe piu' piccola del riquadro e spostata
    // ([[esp32p4_ppa_srm_vincoli]]). Cosi' i due percorsi — PPA e bande —
    // usano anche lo STESSO fattore, quindi danno la stessa geometria.
    // Per tutti i giochi PC Engine viene 2,5 esatti (40/16): nulla cambia.
    s = (float)((int)(s * 16.0f)) / 16.0f;
    if (s < 1.0f / 16.0f) s = 1.0f / 16.0f;
    int ow = (int)(dimX * s + 0.5f); if (ow > LCD_H_RES) ow = LCD_H_RES;
    int oh = (int)(dimY * s + 0.5f); if (oh > LCD_V_RES) oh = LCD_V_RES;
    const int ox = (LCD_H_RES - ow) / 2;
    const int oy = (LCD_V_RES - oh) / 2;

    const uint8_t *src = fb8[idx] + 16;

    // LUT destinazione->sorgente (nearest neighbor); ricalcolate solo se cambia il riquadro
    static int rxlut[LCD_H_RES];
    static int rylut[LCD_V_RES];
    const bool changed = (ox != last_ox || oy != last_oy || ow != last_ow || oh != last_oh);
    if (changed) {
        for (int bx = 0; bx < ow; bx++) rxlut[bx] = (bx * dimX) / ow;   // 0..dimX-1
        for (int by = 0; by < oh; by++) rylut[by] = (by * dimY) / oh;   // 0..dimY-1
        lcd.clear_fb_black();       // azzera direttamente la memoria video: bordi neri persistenti
        last_ox = ox; last_oy = oy; last_ow = ow; last_oh = oh;
    }

    // parametri overlay barra volume
#if BT_ENABLE
    const bool vol_on = bt_vol_mode();
    const int  BW = 600, BH = 28;
    const int  BX = (LCD_H_RES - BW) / 2, BY = 26;
    const int  vfill = vol_on ? (BW * bt_vol_pct() / 100) : 0;
#endif

#if PCE_HAS_PPA
    // ================= PERCORSO VELOCE: scala col PPA =======================
    // La CPU fa SOLO la conversione 8bpp -> RGB565 alla risoluzione NATIVA
    // (w*h pixel invece di ow*oh: per Galaga 53.760 invece di 336.000).
    // ⚠️ Solo per i giochi NON ruotati: vedi la nota in testa al file.
    if (ppa_ok && !transposed && nat && gamebuf &&
        (size_t)w * h * 2 <= nat_sz && (size_t)ow * oh * 2 <= gb_sz) {

        for (int y = 0; y < h; y++) {
            const uint8_t *sr = src + (size_t)y * XBUF_WIDTH;
            uint16_t      *dr = nat + (size_t)y * w;
            for (int x = 0; x < w; x++) dr[x] = palette[sr[x]];
        }

        // ⭐ GLI OVERLAY VANNO QUI, in coordinate NATIVE e PRIMA della scala:
        //    cosi' passano per il PPA insieme al gioco e non possono esistere
        //    quadri in cui il gioco c'e' e l'overlay no
        //    ([[feedback_vol_bar_no_flicker]]). Le misure si dividono per la
        //    scala, quindi a schermo restano quelle di sempre.
#if BT_ENABLE
        if (vol_on && s > 0.0f) {
            const int bw = (int)(BW / s), bh = (int)(BH / s);
            const int bx = (int)((BX - ox) / s), by = (int)((BY - oy) / s);
            const int vf = (int)(vfill / s);
            for (int yy = 0; yy < bh; yy++) {
                const int py = by + yy;
                if (py < 0 || py >= h) continue;
                uint16_t *dr = nat + (size_t)py * w;
                for (int xx = 0; xx < bw; xx++) {
                    const int px = bx + xx;
                    if (px < 0 || px >= w) continue;
                    const bool bordo = (yy < 1 || yy >= bh - 1 || xx < 1 || xx >= bw - 1);
                    dr[px] = bordo ? 0xFFFF : (xx < vf ? 0x07E0 : 0x2104);
                }
            }
        }
#endif
        if (g_shot_flash > 0) {
            int amt = g_shot_flash * 22; if (amt > 210) amt = 210;
            for (int i = 0; i < w * h; i++)
                nat[i] = g_shot_fail ? flash_redden(nat[i], amt) : flash_lighten(nat[i], amt);
        }
#if PCE_DIAG
        {   // alla scala 1: il PPA lo ingrandisce insieme al gioco
            const int PASSO = 10;
            char l1[40], l2[40];
            const uint32_t fus = g_d_frame_us ? g_d_frame_us : 1;
            snprintf(l1, sizeof(l1), "FPS %lu.%lu  REN %lu",
                     (unsigned long)(1000000UL / fus),
                     (unsigned long)((10000000UL / fus) % 10),
                     (unsigned long)g_d_rend_us);
            snprintf(l2, sizeof(l2), "ATT %lu  INT %luK",
                     (unsigned long)g_d_wait_us, (unsigned long)g_d_int_k);
            diag_riga(nat, w, 0, h, 2, 1,             l1,       0xFFE0, 1);
            diag_riga(nat, w, 0, h, 2, 1 + PASSO,     l2,       0xFFE0, 1);
            diag_riga(nat, w, 0, h, 2, 1 + 2 * PASSO, g_d_mem,  0x07FF, 1);
        }
#endif
        // writeback: `nat` l'ha riempito la CPU e ora lo legge il DMA del PPA
        esp_cache_msync(nat, nat_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);

        ppa_srm_oper_config_t op = {};      // ⚠️ SEMPRE azzerata, o e' abort()
        op.in.buffer       = nat;
        op.in.pic_w        = w;   op.in.pic_h   = h;
        op.in.block_w      = w;   op.in.block_h = h;
        op.in.srm_cm       = PPA_SRM_COLOR_MODE_RGB565;
        op.out.buffer      = gamebuf;
        op.out.buffer_size = gb_sz;
        op.out.pic_w       = ow;  op.out.pic_h  = oh;
        op.out.srm_cm      = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle  = PPA_SRM_ROTATION_ANGLE_0;
        op.scale_x         = s;             // gia' quantizzata a 1/16 sopra
        op.scale_y         = s;
        op.mode            = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) {
            // ⛔ NIENTE msync qui: gamebuf l'ha scritto il PPA in DMA
            lcd.lcd_draw_bitmap(ox, oy, ox + ow, oy + oh, gamebuf);
            return;
        }
        ppa_ok = false;                     // una volta sola, poi si ripiega
    }
#endif

    // render SOLO la regione di gioco (veloce, STABILE). I bordi sono gia' neri
    // (puliti direttamente in memoria sopra). Rotazione scelta PER RIGA.
    for (int y0 = 0; y0 < oh; y0 += STRIP_H) {
        const int rows = (y0 + STRIP_H <= oh) ? STRIP_H : (oh - y0);
        uint16_t *buf = strip[0];
        for (int r = 0; r < rows; r++) {
            const int ry = rylut[y0 + r];
            uint16_t *drow = buf + (size_t)r * ow;
            if (!transposed) {
                const int sy = (rot == 0) ? ry : (h - 1 - ry);
                const uint8_t *srow = src + (size_t)sy * XBUF_WIDTH;
                if (rot == 0) for (int bx = 0; bx < ow; bx++) drow[bx] = palette[srow[rxlut[bx]]];
                else          for (int bx = 0; bx < ow; bx++) drow[bx] = palette[srow[(w - 1) - rxlut[bx]]];
            } else {
                const int sx = (rot == 90) ? ry : (w - 1 - ry);
                if (rot == 90) for (int bx = 0; bx < ow; bx++) drow[bx] = palette[src[(size_t)((h - 1) - rxlut[bx]) * XBUF_WIDTH + sx]];
                else           for (int bx = 0; bx < ow; bx++) drow[bx] = palette[src[(size_t)rxlut[bx] * XBUF_WIDTH + sx]];
            }
        }
#if BT_ENABLE
        if (vol_on) {
            for (int r = 0; r < rows; r++) {
                const int py = oy + y0 + r;
                if (py < BY || py >= BY + BH) continue;
                const int yb = py - BY;
                uint16_t *drow = buf + (size_t)r * ow;
                for (int bx = 0; bx < ow; bx++) {
                    const int px = ox + bx;
                    if (px < BX || px >= BX + BW) continue;
                    const int xb = px - BX;
                    const bool border = (yb < 2 || yb >= BH - 2 || xb < 2 || xb >= BW - 2);
                    drow[bx] = border ? 0xFFFF : (xb < vfill ? 0x07E0 : 0x2104);
                }
            }
        }
#endif
        // flash conferma: BIANCO = foto salvata, ROSSO = errore salvataggio
        if (g_shot_flash > 0) {
            int amt = g_shot_flash * 22;
            if (amt > 210) amt = 210;
            for (int r = 0; r < rows; r++) {
                uint16_t *drow = buf + (size_t)r * ow;
                if (g_shot_fail) for (int bx = 0; bx < ow; bx++) drow[bx] = flash_redden(drow[bx], amt);
                else             for (int bx = 0; bx < ow; bx++) drow[bx] = flash_lighten(drow[bx], amt);
            }
        }
#if PCE_DIAG
        // Tre righe in cima al riquadro di gioco, dentro le bande che si stanno
        // gia' spedendo: nessun blit in piu', nessun buffer in piu'.
        // ⚠️ Il blocco e' alto 3*8*DIAG_SC px, cioe' PIU' di una banda: si prova
        //    a disegnarlo per OGNI banda e ci pensa il ritaglio dentro
        //    diag_glifo a rendere solo le righe che le competono.
        {
            const int PASSO = 8 * DIAG_SC + DIAG_SC;      // riga + interlinea
            if (y0 < 3 * PASSO + 4) {                     // solo le bande in alto
                char l1[40], l2[40];
                const uint32_t fus = g_d_frame_us ? g_d_frame_us : 1;
                snprintf(l1, sizeof(l1), "FPS %lu.%lu  REN %lu",
                         (unsigned long)(1000000UL / fus),
                         (unsigned long)((10000000UL / fus) % 10),
                         (unsigned long)g_d_rend_us);
                snprintf(l2, sizeof(l2), "ATT %lu  INT %luK",
                         (unsigned long)g_d_wait_us, (unsigned long)g_d_int_k);
                diag_riga(buf, ow, y0, rows, 4, 2,             l1, 0xFFE0, DIAG_SC); // giallo
                diag_riga(buf, ow, y0, rows, 4, 2 + PASSO,     l2, 0xFFE0, DIAG_SC);
                diag_riga(buf, ow, y0, rows, 4, 2 + 2 * PASSO, g_d_mem, 0x07FF, DIAG_SC); // ciano
            }
        }
#endif
        lcd.lcd_draw_bitmap(ox, oy + y0, ox + ow, oy + y0 + rows, buf);
    }
}

// Converte il frame 8bpp corrente in RGB565 e lo salva su SD come screenshot.
// Chiamata SOLO dal render task, sul buffer 'idx' che il renderer possiede in
// esclusiva (l'emulatore in quel momento scrive l'altro buffer): lettura sicura.
static bool capture_screenshot(int idx)
{
    int w = fw[idx], h = fh[idx];
    if (w < 32 || h < 32 || !palette) return false;   // frame non ancora valido
    if (w > 512) w = 512;
    if (h > 512) h = 512;
    uint16_t *tmp = (uint16_t *)heap_caps_malloc((size_t)w * h * 2, MALLOC_CAP_SPIRAM);
    if (!tmp) return false;
    const uint8_t *src = fb8[idx] + 16;
    for (int y = 0; y < h; y++) {
        const uint8_t *sr = src + (size_t)y * XBUF_WIDTH;
        uint16_t      *dr = tmp + (size_t)y * w;
        for (int x = 0; x < w; x++) dr[x] = palette[sr[x]];
    }
    bool ok = art_save(g_art_name, tmp, w, h);
    heap_caps_free(tmp);
    return ok;
}

static void render_task(void *arg)
{
    int idx;
    uint32_t fcount = 0;
    for (;;) {
        if (xQueueReceive(q_ready, &idx, portMAX_DELAY) != pdTRUE) continue;
#if PCE_DIAG
        const int64_t r_a = esp_timer_get_time();
        render_frame(idx);
        g_d_rend_us = (uint32_t)(esp_timer_get_time() - r_a);
#else
        render_frame(idx);
#endif
        if (g_shot_flash > 0) g_shot_flash--;          // esaurisci il flash di conferma
        if (bt_take_shot()) {                          // MANUALE: COIN 2s -> riscrive la foto
            bool ok = capture_screenshot(idx);
            if (ok) g_art_pending = false;
            g_shot_fail  = ok ? 0 : 1;                 // rosso se il salvataggio fallisce
            g_shot_flash = 10;                         // lampeggia SEMPRE (conferma trigger)
        } else if (g_art_pending) {                    // AUTO: 1 volta per gioco nuovo
            if (++fcount >= CAPTURE_AT_FRAME) {
                if (capture_screenshot(idx)) g_art_pending = false;
                else fcount = CAPTURE_AT_FRAME - 30;   // frame non valido: riprova a breve
            }
        }
        xQueueSend(q_free, &idx, portMAX_DELAY);       // buffer di nuovo libero
        // cede 1 tick: fa girare il task idle del core 0 -> niente Task Watchdog reset
        vTaskDelay(1);
    }
}

// ======================================================= EMULAZIONE (core 1)
static void emu_task(void *arg)
{
    RunPCE();               // game-loop del core: non ritorna mai
    vTaskDelete(nullptr);
}

// ============================================================ AVVIO
static uint8_t *alloc_fast(size_t n)
{
    uint8_t *p = (uint8_t *)heap_caps_malloc(n, MALLOC_CAP_INTERNAL);
    if (!p) p = (uint8_t *)heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
    return p;
}

// rotazione in base al nome del gioco: portrait per gli shmup verticali.
// Marker generico "tate" nel nome -> forza portrait per qualunque gioco.
static int rot_for_name(const char *name)
{
    char low[80];
    int i = 0;
    for (; name[i] && i < 79; i++) {
        char c = name[i];
        low[i] = (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
    }
    low[i] = 0;
    // Marker ESPLICITO: chi rinomina la ROM con "tate" dentro sta dicendo
    // «questo lo gioco col pannello girato». Resta a 90 (orari).
    // ⚠️ I giochi ruotati NON passano dal PPA e restano sullo scaler software:
    //    misurato sul cabinato, **34 fps contro i 60** del percorso accelerato.
    if (strstr(low, "tate"))   return 90;
    // ⛔⛔ GALAGA NON STA PIU' QUI, E NON VA RIMESSO. Due motivi, tutti e due
    // verificati sul cabinato il 2026-08-20:
    //  1. ORIENTAMENTO: il frame che il core consegna e' **224x240**, cioe' gia'
    //     piu' ALTO che largo e GIA' DRITTO — ruotarlo lo CORICA. Ricomposto
    //     dallo screenshot vero da `ROM CONVERTER PY/mk_pce_galaga_rot.py`, col
    //     pannello orizzontale l'unica combinazione dritta e' rot 0, ed e'
    //     quella scelta dall'utente.
    //  2. VELOCITA': ruotato finiva sullo scaler software (**34 fps**), dritto
    //     passa dal PPA come tutti gli altri (**60 fps**).
    // 👉 La trappola da cui nasceva: «e' uno shmup verticale, quindi va ruotato»
    // descrive il GIOCO, non il segnale video. Su una CONSOLE il quadro esce gia'
    // nel verso giusto — non e' un cabinato girato
    // ([[feedback_costante_del_primo_caso]]).
    // ⚠️ Era gia' stata tolta stamattina e il ripristino byte-per-byte del
    // pomeriggio l'ha riportata dentro: se il file viene ripristinato di nuovo,
    // ricontrollare QUESTA riga.
    return SCREEN_ROT;                        // default (landscape)
}

extern "C" void cabinatone_pce_start(void)
{
    // (lo splash e' gestito dal menu di scelta in chooser.cpp, prima di questa chiamata)

    const size_t xsz = (size_t)XBUF_WIDTH * XBUF_HEIGHT + 32;

    // buffer CRITICI: SOLO RAM interna (mai PSRAM, o l'emulazione crolla).
    // L'emu scrive fb8 pixel-per-pixel e lo scaler lo rilegge: devono essere veloci.
    //
    // Il NULL va controllato: quando un porting nuovo si mangia troppa RAM interna
    // (e' successo con fm.c di Black Tiger: 128 KB di lfo_pm_table) queste malloc
    // falliscono e il memset su NULL diventa un panic muto = schermo ciano e reboot,
    // prima ancora di arrivare al menu. Meglio uno schermo ROSSO fisso: dice che il
    // problema e' la RAM interna, non il menu. Sul P4 la seriale non e' affidabile
    // (vedi note progetto), quindi la diagnostica deve essere grafica.
    bool ram_ok = true;
    for (int i = 0; i < NBUF; i++) {
        fb8[i] = (uint8_t *)heap_caps_malloc(xsz, MALLOC_CAP_INTERNAL);
        if (!fb8[i]) { ram_ok = false; break; }
        memset(fb8[i], 0, xsz);
    }
    strip[0] = (uint16_t *)heap_caps_malloc((size_t)LCD_H_RES * STRIP_H * 2, MALLOC_CAP_INTERNAL);
    if (!strip[0]) ram_ok = false;

    if (!ram_ok) {                     // RAM interna insufficiente: fermati e dillo
        // NB: NON usare lcd.fillScreen() qui — alloca 255 KB di RAM INTERNA (e senza
        // check NULL): proprio cio' che qui manca, quindi ricadrebbe nello stesso
        // panic che stiamo cercando di evitare. Si scrive dritto nel framebuffer.
        uint16_t *fb = (uint16_t *)lcd.get_frame_buffer();
        if (fb) {
            for (size_t i = 0; i < (size_t)LCD_H_RES * LCD_V_RES; i++) fb[i] = 0xF800;
            esp_cache_msync(fb, (size_t)LCD_H_RES * LCD_V_RES * 2,
                            ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        }
        while (true) vTaskDelay(pdMS_TO_TICKS(1000));   // rosso fisso = manca RAM interna
    }

    palette = (uint16_t *)PalettePCE(16);

#if PCE_HAS_PPA
    // ⭐ Buffer del PPA in **PSRAM**: li tocca il DMA, non la CPU pixel per
    // pixel, quindi non competono con la RAM interna che serve alla VRAM
    // dell'emulatore. Allineati a 128 byte e con dimensione multipla di 128,
    // come chiede il driver ([[esp32p4_ppa_srm_vincoli]]).
    nat_sz = PCE_ALIGN128((size_t)XBUF_WIDTH * XBUF_HEIGHT * 2);
    gb_sz  = PCE_ALIGN128((size_t)LCD_H_RES  * LCD_V_RES   * 2);
    nat     = (uint16_t *)heap_caps_aligned_alloc(128, nat_sz, MALLOC_CAP_SPIRAM);
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz,  MALLOC_CAP_SPIRAM);
    if (nat && gamebuf) {
        ppa_client_config_t pc = {};
        pc.oper_type = PPA_OPERATION_SRM;
        ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    }
    // se qualcosa non riesce, `ppa_ok` resta false e si usa il percorso a bande
#endif

    // code di handoff: l'emulatore parte scrivendo fb8[0]; fb8[1] e' "libero"
    q_free  = xQueueCreate(NBUF, sizeof(int));
    q_ready = xQueueCreate(NBUF, sizeof(int));
    write_idx = 0;
    int one = 1;
    xQueueSend(q_free, &one, 0);

    // (lo splash resta a schermo finche' il menu lo sovrascrive: niente pausa nera)
    InitPCE(PCE_SAMPLERATE, 1);

#if BT_ENABLE
    bt_input_begin();               // gamepad disponibile per il menu
#endif
#if AUDIO_ENABLE
    audio_pce_begin();              // codec + audio (psg gia' init da InitPCE)
#endif

    // ROM: elenca i .pce sulla SD e mostra il menu di scelta. Se la SD non c'e'
    // (o non ha .pce) usa la ROM incorporata in flash. Il buffer finisce sempre in
    // RAM scrivibile (LoadCard de-cifra in-place).
    uint8_t *rom = nullptr;
    size_t   romsz = 0;
#if SD_ENABLE
    // La lista ROM era "static RomEntry roms[SD_MAX_ROMS]" = 10 KB di RAM INTERNA
    // occupati per sempre, per una struttura che serve solo durante il menu e non
    // sta in nessun path caldo. Ora sta in PSRAM e si libera appena scelto il gioco.
    RomEntry *roms = (RomEntry *)heap_caps_malloc(sizeof(RomEntry) * SD_MAX_ROMS,
                                                  MALLOC_CAP_SPIRAM);
    int n = roms ? sd_list_roms(roms, SD_MAX_ROMS) : 0;
    if (n > 0) {
        int sel = menu_run(roms, n);
        // ⭐ -1 = START nella lista: si torna al MENU DI AVVIO. Va controllato
        // PRIMA di usarlo come indice, o si legge roms[-1].
        if (sel < 0) {
            heap_caps_free(roms);
            lcd.clear_fb_black();
            vTaskDelay(pdMS_TO_TICKS(100));   // lascia uscire l'ultimo blit
            esp_restart();
        }
        g_screen_rot = rot_for_name(roms[sel].name);   // portrait per i giochi "tate"
        strncpy(g_art_name, roms[sel].name, sizeof(g_art_name) - 1);  // nome per la cattura
        g_art_pending = !art_exists(g_art_name);        // auto-cattura solo se gioco NUOVO
        rom = sd_read_rom(roms[sel].path, &romsz);
    }
    if (roms) heap_caps_free(roms);                    // il gioco e' gia' scelto
#endif
    if (!rom) {                        // fallback: ROM incorporata in flash
        romsz = ROM_ARRAY_LEN;
        rom = alloc_fast(romsz);
        memcpy(rom, ROM_ARRAY, romsz);
    }
    rientro_arma(RIENTRO_PCE);         // uscendo dal gioco si torna alla LISTA
    lcd.clear_fb_black();              // pulizia ISTANTANEA (un colpo solo, niente bande)
    LoadCard(rom, romsz);              // esegue anche ResetPCE()

#if PCE_DIAG
    // ⭐ Fotografia di DOVE sono finiti i cinque buffer che contano, presa dopo
    // che sono stati allocati tutti. `I` = RAM interna (veloce), `P` = PSRAM.
    // E' il dato che nessuna analisi statica puo' dare: la politica
    // dell'allocatore e la memoria libera si vedono solo a runtime.
    snprintf(g_d_mem, sizeof(g_d_mem), "FB %c ST %c VR %c RA %c",
             esp_ptr_internal(fb8[0])               ? 'I' : 'P',
             esp_ptr_internal(strip[0])             ? 'I' : 'P',
             PCE.VRAM && esp_ptr_internal(PCE.VRAM) ? 'I' : 'P',
             PCE.RAM  && esp_ptr_internal(PCE.RAM)  ? 'I' : 'P');
    g_d_int_k = (uint32_t)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024);
#endif

    // rendering su core 0, emulazione su core 1
    // ⚠️ L'ESITO SI CONTROLLA. Lo stack di un task sta in RAM interna e non ha
    // ripiego: se qui non ce n'e' piu', la create fallisce IN SILENZIO e il
    // sintomo si presenta a valle accusando la cosa sbagliata (schermo fermo,
    // «il gioco non parte»). [[feedback_stack_task_prenotato_per_primo]].
    BaseType_t ok_r = xTaskCreatePinnedToCore(render_task, "render", 8192,  nullptr, 6, nullptr, 0);
    BaseType_t ok_e = xTaskCreatePinnedToCore(emu_task,    "pce",    16384, nullptr, 5, nullptr, 1);
    if (ok_r != pdPASS || ok_e != pdPASS) {
        uint16_t *fb = (uint16_t *)lcd.get_frame_buffer();
        if (fb) {
            for (size_t i = 0; i < (size_t)LCD_H_RES * LCD_V_RES; i++) fb[i] = 0xF800;
            esp_cache_msync(fb, (size_t)LCD_H_RES * LCD_V_RES * 2,
                            ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        }
        while (true) vTaskDelay(pdMS_TO_TICKS(1000));   // rosso = task non creati
    }
}

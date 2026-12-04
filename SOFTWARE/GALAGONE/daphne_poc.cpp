// ============================================================================
// daphne_poc.cpp — Player Dragon's Lair (CABINATONE, ESP32-P4).
//
//   RISCRITTO da zero (macchina a stati, IDENTICO al cabinato). Il "cervello" e'
//   il motore DirkSimple in dl_game.cpp (logica/dati ufficiali). Qui c'e' solo il
//   PLAYER: decodifica JPEG HW, audio ES8311, input gamepad, e le callback che il
//   motore usa (start_clip / show_still / play_sound). Niente emulazione ROM.
//
//   Flusso: il motore chiama dl_cb_start_clip(ms) -> mappiamo ms->frame laserdisc
//   (lair_framefile.h, framefile UFFICIALE) -> clip dlsNN su SD -> lo riproduciamo
//   dal punto giusto. Il tempo reale (esp_timer) e' il clock: le finestre-mossa del
//   motore coincidono col frame mostrato -> giocabile.
//
//   File SD: /sdcard/dl/<clip>.mjpg + .idx + .pcm  (build_all_dl.py).
//   REQUISITI IDE: esp32 core >= 3.1 (IDF >= 5.3) per driver/jpeg_decode.h.
// ============================================================================
#include <Arduino.h>
#include "lingua.h"   // TR(): scelta della difficolta' in italiano / inglese
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_cache.h"
#include "esp_system.h"           // esp_restart() (uscita intro -> menu)
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "sd_rom.h"
#include "font8x8.h"
#include "audio_pce.h"
#include "input_bt.h"
#include "daphne_poc.h"
#include "dl_game.h"
#include "dl_sfx.h"
#include "lair_framefile.h"

// Il driver JPEG hardware c'e' solo su P4 con IDF >= 5.3.
#if __has_include("driver/jpeg_decode.h")
  #include "driver/jpeg_decode.h"
  #define HAVE_HW_JPEG 1
#else
  #define HAVE_HW_JPEG 0
#endif

extern jd9165_lcd lcd;             // oggetto display definito nel .ino

// Maschere gamepad (dai bit di bt_get_buttons)
#define DLB_LEFT   0x01
#define DLB_RIGHT  0x02
#define DLB_UP     0x04
#define DLB_DOWN   0x08
#define DLB_SWORD  0x10   // A / FIRE = azione (spada)
#define DLB_START  0x20
#define DLB_COIN   0x40

// -------------------------------------------------------------- parametri video
#define DL_W           800         // 4:3 a 600 di altezza (800x600), centrato in 1024x600
#define DL_H           600
#define DL_H_ALLOC     608         // alloc altezza arrotondata al mult. 16 (MCU JPEG)
#define IN_BUF_MAX     (512 * 1024)
#define DL_FPS         25          // rate reale delle clip .mjpg
#define AUD_PER_FRAME  (PCE_SAMPLERATE / DL_FPS)   // campioni stereo per frame (1280 @32k/25)
#define DL_SWAP_BYTES  1           // scambia byte RGB565 in uscita dal JPEG HW (fix "solarizzato")
#define DL_RGB_BGR     0
#define MAX_FRAMES     8192
#define DL_MOVE_HINT   1           // 1 = disegna la freccia/spada della mossa corretta (aiuto)

// mappa: frame laserdisc <-> frame clip .mjpg (le clip sono 25fps, il disco 23.976)
static const double DL_CLIP_FPS = 25.0;
static const double DL_LD_FPS   = 23.976;

// ======================================================= OVERLAY TESTO (font8x8)
static void poc_text(int x, int y, const char *s, uint16_t fg, uint16_t bg, int SC)
{
    if (SC < 1) SC = 1;
    int n = (int)strlen(s);
    if (n > 40) n = 40;
    if (x + n * 8 * SC > LCD_H_RES) n = (LCD_H_RES - x) / (8 * SC);
    if (n < 1) return;
    const int W = n * 8 * SC, H = 8 * SC;
    uint16_t *buf = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_INTERNAL);
    if (!buf) buf = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_SPIRAM);
    if (!buf) return;
    for (int i = 0; i < W * H; i++) buf[i] = bg;
    for (int ci = 0; ci < n; ci++) {
        char c = s[ci]; if (c < 0x20 || c > 0x7E) c = 0x20;
        const uint8_t *g = FONT8X8[c - 0x20];
        for (int row = 0; row < 8; row++) {
            uint8_t bits = g[row];
            for (int col = 0; col < 8; col++) {
                if (!(bits & (1 << col))) continue;
                int px0 = (ci * 8 + col) * SC, py0 = row * SC;
                for (int dy = 0; dy < SC; dy++)
                    for (int dx = 0; dx < SC; dx++)
                        buf[(py0 + dy) * W + (px0 + dx)] = fg;
            }
        }
    }
    lcd.lcd_draw_bitmap(x, y, x + W, y + H, buf);
    heap_caps_free(buf);
}

// come poc_text ma centrata orizzontalmente sullo schermo (x auto)
static void poc_text_center(int y, const char *s, uint16_t fg, uint16_t bg, int SC)
{
    if (SC < 1) SC = 1;
    int n = (int)strlen(s); if (n > 40) n = 40;
    int x = (LCD_H_RES - n * 8 * SC) / 2; if (x < 0) x = 0;
    poc_text(x, y, s, fg, bg, SC);
}

// ======================================================= SD: mount
static void sd_ensure_mounted(void)
{
    static RomEntry dummy[1];
    sd_list_roms(dummy, 1);                 // mount lazy di /sdcard
}

// ============================================ CONTESTO DECODER (condiviso)
#if HAVE_HW_JPEG
static jpeg_decoder_handle_t g_jpgd     = nullptr;
static uint8_t             *g_in_buf    = nullptr;
static uint8_t             *g_out_buf   = nullptr;
static size_t               g_out_alloc = 0;
static jpeg_decode_cfg_t    g_dcfg;
#endif
static int                  g_ox = 0, g_oy = 0;
static int16_t   audchunk[AUD_PER_FRAME * 2];

// ---- CLIP PER-FILE (come Daphne vero): un file .mjpg/.idx/.pcm per clip su SD ----
// Solo l'INDICE (.idx, pochi byte) di tutti i clip viene caricato in PSRAM al boot.
// I dati video/audio restano nei file per-clip: il seek dentro un file piccolo e'
// veloce e i frame sono contigui -> niente piu' rallentamento da fseek dentro un
// unico file da 1.1GB (offset globali profondi = catena cluster FAT lunghissima).
// Per NON reintrodurre il freeze dell'attract (riapertura continua degli stessi 2
// clip) ogni task tiene una piccola cache LRU di handle di file GIA' APERTI.
struct ClipInfo {
    char      name[16];
    uint32_t  nfr;
    uint32_t *pairs;      // nfr*(off_LOCALE, len) dentro <name>.mjpg   (PSRAM)
};
static ClipInfo        g_clips[210];
static int             g_nclip = 0;
static const ClipInfo *g_clip_ff[256] = { nullptr };  // framefile ff -> clip
static const ClipInfo *g_cur_clip = nullptr;          // clip VIDEO corrente (solo task VIDEO)

// carica l'.idx di un clip (una volta) in PSRAM; ritorna l'indice in g_clips o -1
static int dl_load_clip_idx(const char *name)
{
    for (int i = 0; i < g_nclip; i++)
        if (strncmp(g_clips[i].name, name, 16) == 0) return i;   // gia' caricato
    if (g_nclip >= 210) return -1;
    char path[64];
    snprintf(path, sizeof(path), "/sdcard/dl/%s.idx", name);
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    uint32_t nfr = 0;
    if (fread(&nfr, 4, 1, f) != 1 || nfr == 0 || nfr > MAX_FRAMES) { fclose(f); return -1; }
    uint32_t *pairs = (uint32_t *)heap_caps_malloc((size_t)nfr * 8, MALLOC_CAP_SPIRAM);
    if (!pairs || fread(pairs, 8, nfr, f) != nfr) { if (pairs) heap_caps_free(pairs); fclose(f); return -1; }
    fclose(f);
    ClipInfo *c = &g_clips[g_nclip];
    strncpy(c->name, name, 15); c->name[15] = 0;
    c->nfr = nfr; c->pairs = pairs;
    return g_nclip++;
}

// carica gli indici di TUTTI i clip citati dal framefile e costruisce g_clip_ff
static bool dl_load_all_idx(void)
{
    for (int ff = 0; ff < DL_FRAMEFILE_N; ff++) {
        int idx = dl_load_clip_idx(DL_FRAMEFILE[ff].clip);
        g_clip_ff[ff] = (idx >= 0) ? &g_clips[idx] : nullptr;
    }
    return g_nclip > 0;
}

// ---- cache LRU di handle di file APERTI (una per-task: .mjpg per VIDEO, .pcm per AUDIO) ----
// Tenere aperti gli ultimi OC_N clip evita il fopen ripetuto (freeze attract). L'apertura
// avviene solo al primo uso di un clip (una volta per scena = costo trascurabile).
// ATTENZIONE: ci sono DUE cache (VIDEO .mjpg + AUDIO .pcm) -> fino a 2*OC_N file aperti
// insieme. mcfg.max_files (sd_rom.cpp) DEVE essere >= 2*OC_N + margine, altrimenti la
// fopen fallisce e il player freeza (video fermo + audio muto). Ora: 2*4=8, max_files=12.
#define OC_N 4
struct OpenCache {
    FILE           *f[OC_N];
    const ClipInfo *who[OC_N];
    uint32_t        used[OC_N];
    uint32_t        tick;
    const char     *ext;      // ".mjpg" oppure ".pcm"
};
static OpenCache g_vid_oc;    // handle .mjpg (task VIDEO)
static OpenCache g_aud_oc;    // handle .pcm  (task AUDIO)

static FILE *oc_get(OpenCache *oc, const ClipInfo *c)
{
    if (!c) return nullptr;
    oc->tick++;
    for (int i = 0; i < OC_N; i++)
        if (oc->who[i] == c) { oc->used[i] = oc->tick; return oc->f[i]; }
    // miss: riusa lo slot LRU (o libero)
    int lru = 0;
    for (int i = 1; i < OC_N; i++) if (oc->used[i] < oc->used[lru]) lru = i;
    if (oc->f[lru]) fclose(oc->f[lru]);
    char path[64];
    snprintf(path, sizeof(path), "/sdcard/dl/%s%s", c->name, oc->ext);
    oc->f[lru]   = fopen(path, "rb");
    oc->who[lru] = oc->f[lru] ? c : nullptr;
    oc->used[lru] = oc->tick;
    return oc->f[lru];
}

// dir del clip intro (Space Ace / DL2 / Cliff): se != null, player_task riproduce
// SOLO l'intro in loop (/sdcard/<dir>/intro.mjpg+.idx+.pcm), niente motore di gioco.
static const char *g_intro_dir = nullptr;

#if HAVE_HW_JPEG
// ===================================================== STATO PLAYER
// Il motore (task GIOCO) richiede i seek. I tre task hanno OGNUNO il proprio orologio
// a 64 bit (task-local): NIENTE letture cross-core a 64 bit (su RV32 darebbero valori
// "strappati" -> tempo enorme -> timeout istantanei -> gioco che vola da solo). Tra i
// core passano SOLO valori a 32 bit atomici: g_seek_seq / g_ready_seq / g_seek_frame.
static volatile uint32_t g_seek_seq   = 0;    // task GIOCO: ++ ad ogni seek
static volatile uint32_t g_ready_seq  = 0xFFFFFFFFu; // task VIDEO: ultimo seq per cui ha aperto il clip
static volatile int      g_seek_frame = 0;    // frame laserdisc GLOBALE del seek
static volatile bool     g_seek_still = false;// fermo-immagine
static int64_t           g_boot_us    = 0;
static int64_t           g_clock_us   = 0;    // orologio SEQUENZA — SOLO task GIOCO
static bool              g_clock_pending = false; //           — SOLO task GIOCO
static int               g_credits    = 0;    // crediti (feedback moneta, stile cabinato)
static bool              g_hints_on   = false; // aiuti mosse (freccia/spada): ON solo in FACILE
// suoni mosse ORIGINALI (accept/buzz/credit): campione mixato sull'audio del clip
static const int16_t * volatile g_sfx = nullptr;
static volatile int      g_sfx_pos = 0, g_sfx_len = 0, g_sfx_gain = 2;  // mosse forti, coin piu' basso
static volatile int64_t  g_vol_show_us = 0;   // mostra "VOLUME" nell'overlay fino a qui

// frame laserdisc GLOBALE ora, dato l'istante 'open_us' in cui il task ha aperto il clip
// (open_us e' locale al task chiamante -> niente 64bit condiviso).
static inline int dl_frame_at(int64_t open_us)
{
    if (g_seek_still) return g_seek_frame;
    int64_t el = esp_timer_get_time() - open_us;
    return g_seek_frame + (int)((double)el / 1e6 * DL_LD_FPS);
}

// stato clip corrente (usato da dl_show)
static int dl_vff = -1; static int dl_nfr = 0; static int dl_local = 0;

// ---- disegna testo 8x8 dentro il frame RGB565 (un solo blit, no overlay) ----
static void dl_blit_text(uint16_t *dst, int W, int H, int x, int y,
                         const char *s, uint16_t fg, uint16_t bg, int SC)
{
    for (int ci = 0; s[ci]; ci++) {
        char c = s[ci]; if (c < 0x20 || c > 0x7E) c = 0x20;
        const uint8_t *g = FONT8X8[c - 0x20];
        for (int row = 0; row < 8; row++) {
            uint8_t bits = g[row];
            for (int col = 0; col < 8; col++) {
                uint16_t color = (bits & (1 << col)) ? fg : bg;
                int bx = x + (ci * 8 + col) * SC, by = y + row * SC;
                for (int dy = 0; dy < SC; dy++)
                    for (int dx = 0; dx < SC; dx++) {
                        int px = bx + dx, py = by + dy;
                        if ((unsigned)px < (unsigned)W && (unsigned)py < (unsigned)H)
                            dst[py * W + px] = color;
                    }
            }
        }
    }
}

// ---- AIUTO MOSSE: SOLO CONTORNO bianco (niente riempimento/riquadro -> non copre la grafica) ----
static inline void dl_px(uint16_t *b, int x, int y, uint16_t c)
{ if ((unsigned)x < (unsigned)DL_W && (unsigned)y < (unsigned)DL_H) b[y * DL_W + x] = c; }

// appartenenza al pieno della FRECCIA verso (dx,dy): asta + punta triangolare
static inline bool dl_arrow_in(int x, int y, int R, int dx, int dy)
{
    const double inv = (dx && dy) ? 0.7071067811865476 : 1.0;   // normalizza le diagonali
    double t = (x * dx + y * dy) * inv;        // >0 = verso la punta
    double s = (x * dy - y * dx) * inv;        // distanza dall'asse
    if (t >= -R && t <= 0.0)      return (s > -0.25 * R && s < 0.25 * R);          // asta
    if (t > 0.0 && t <= (double)R){ double hw = (R - t) * 0.95; return (s > -hw && s < hw); } // punta
    return false;
}

// appartenenza al pieno della SPADA (lama verticale + guardia + impugnatura)
static inline bool dl_sword_in(int x, int y, int R)
{
    if (x >= -3        && x <= 3        && y >= -R    && y <= R - 9) return true;   // lama
    if (x >= -(R - 8)  && x <= (R - 8)  && y >=  2    && y <= 7)     return true;   // guardia
    if (x >= -6        && x <= 6        && y >= R - 9 && y <= R - 3) return true;   // impugnatura
    return false;
}

// contorno (~2px) della FRECCIA: pixel interno che ha un vicino (a 1 o 2 px) esterno
static void dl_arrow_outline(uint16_t *b, int cx, int cy, int R, int dx, int dy, uint16_t col)
{
    for (int y = -R; y <= R; y++)
        for (int x = -R; x <= R; x++) {
            if (!dl_arrow_in(x, y, R, dx, dy)) continue;
            bool bd = false;
            for (int k = 1; k <= 2 && !bd; k++)
                bd = !dl_arrow_in(x - k, y, R, dx, dy) || !dl_arrow_in(x + k, y, R, dx, dy) ||
                     !dl_arrow_in(x, y - k, R, dx, dy) || !dl_arrow_in(x, y + k, R, dx, dy);
            if (bd) dl_px(b, cx + x, cy + y, col);
        }
}

// contorno (~2px) della SPADA
static void dl_sword_outline(uint16_t *b, int cx, int cy, int R, uint16_t col)
{
    for (int y = -R; y <= R; y++)
        for (int x = -R; x <= R; x++) {
            if (!dl_sword_in(x, y, R)) continue;
            bool bd = false;
            for (int k = 1; k <= 2 && !bd; k++)
                bd = !dl_sword_in(x - k, y, R) || !dl_sword_in(x + k, y, R) ||
                     !dl_sword_in(x, y - k, R) || !dl_sword_in(x, y + k, R);
            if (bd) dl_px(b, cx + x, cy + y, col);
        }
}

// disegna l'aiuto (contorno freccia/spada) della mossa consigliata, in basso al centro
static void dl_draw_hint(void)
{
#if DL_MOVE_HINT
    if (!g_hints_on) return;                          // aiuti solo in modalita' FACILE
    int h = dl_game_move_hint();
    if (h == 0) return;
    uint16_t *b = (uint16_t *)g_out_buf;
    const int R = 30;
    const int cx = DL_W / 2, cy = DL_H - 74;
    if (h == IN_ACTION) { dl_sword_outline(b, cx, cy, R, 0xFFFF); return; }  // SPADA
    int dx = 0, dy = 0;
    switch (h) {
        case IN_UP:        dy = -1;          break;
        case IN_DOWN:      dy =  1;          break;
        case IN_LEFT:      dx = -1;          break;
        case IN_RIGHT:     dx =  1;          break;
        case IN_UPLEFT:    dx = -1; dy = -1; break;
        case IN_UPRIGHT:   dx =  1; dy = -1; break;
        case IN_DOWNLEFT:  dx = -1; dy =  1; break;
        case IN_DOWNRIGHT: dx =  1; dy =  1; break;
        default: return;
    }
    dl_arrow_outline(b, cx, cy, R, dx, dy, 0xFFFF);
#endif
}

// scoreboard del cabinato (CREDITI/SCORE/VITE) in cima al frame
static void dl_draw_scoreboard(void)
{
    char line[56];
    if (esp_timer_get_time() < g_vol_show_us) {
        snprintf(line, sizeof(line), "VOLUME %d%%", audio_pce_vol_pct());
    } else if (dl_game_in_attract()) {
        if (dl_game_gameover())
            snprintf(line, sizeof(line), "GAME OVER   CREDIT %02d   INSERT COIN", g_credits);
        else
            snprintf(line, sizeof(line), "CREDIT %02d   PRESS START", g_credits);
    } else {
        snprintf(line, sizeof(line), "SCORE %06d   DIRK %d   CREDIT %02d",
                 dl_game_score(), dl_game_lives(), g_credits);
    }
    dl_blit_text((uint16_t *)g_out_buf, DL_W, DL_H, 8, 6, line, 0xFFFF, 0x0000, 2);
}

// decodifica e mostra il frame locale corrente del clip aperto
static void dl_show(void)
{
    FILE *fmj = oc_get(&g_vid_oc, g_cur_clip);          // handle .mjpg del clip (cache)
    if (!fmj || !g_cur_clip || dl_local < 0 || dl_local >= (int)g_cur_clip->nfr) return;
    uint32_t off = g_cur_clip->pairs[2 * dl_local], len = g_cur_clip->pairs[2 * dl_local + 1];
    if (len == 0 || len > IN_BUF_MAX) return;
    fseek(fmj, (long)off, SEEK_SET);                    // seek dentro un file PICCOLO = veloce
    if (fread(g_in_buf, 1, len, fmj) != len) return;
    esp_cache_msync(g_in_buf, len, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    uint32_t out_len = 0;
    if (jpeg_decoder_process(g_jpgd, &g_dcfg, g_in_buf, len,
                             g_out_buf, g_out_alloc, &out_len) != ESP_OK) return;
    esp_cache_msync(g_out_buf, (size_t)DL_W * DL_H * 2, ESP_CACHE_MSYNC_FLAG_DIR_M2C);
    dl_draw_scoreboard();
    dl_draw_hint();                                  // aiuto: freccia/spada della mossa corretta
#if DL_SWAP_BYTES
    uint32_t *p32 = (uint32_t *)g_out_buf;
    const size_t n32 = ((size_t)DL_W * DL_H) / 2;
    for (size_t i = 0; i < n32; i++) {
        uint32_t v = p32[i];
        p32[i] = ((v >> 8) & 0x00FF00FFu) | ((v << 8) & 0xFF00FF00u);
    }
#endif
    lcd.lcd_draw_bitmap(g_ox, g_oy, g_ox + DL_W, g_oy + DL_H, (uint16_t *)g_out_buf);
}

// ================================= CALLBACK del motore (dl_game.cpp le chiama)
// mappa un tempo (ms nel video continuo DirkSimple) -> frame laserdisc -> clip
static void dl_seek(int32_t ms, bool still)
{
    // inverso di time_laserdisc_frame: frame = (ms + 6297)/1000 * 23.976
    int N = (int)((ms + 6297.0) / 1000.0 * DL_LD_FPS + 0.5);
    if (N < 0) N = 0;
    g_seek_frame    = N;
    g_seek_still    = still;
    g_clock_pending = true;                // l'orologio (task GIOCO) riparte quando il video e' pronto
    g_seek_seq      = g_seek_seq + 1;
}
extern "C" void dl_cb_start_clip(int32_t start_ms) { dl_seek(start_ms, false); }
extern "C" void dl_cb_show_still(int32_t start_ms) { dl_seek(start_ms, true);  }
extern "C" void dl_cb_play_sound(int snd)
{
    // campioni ORIGINALI del cabinato (dl_accept/dl_buzz/dl_credit)
    if      (snd == SND_ACCEPT) { g_sfx = SFX_ACCEPT; g_sfx_len = SFX_ACCEPT_LEN; g_sfx_gain = 2; } // mossa: FORTE
    else if (snd == SND_REJECT) { g_sfx = SFX_BUZZ;   g_sfx_len = SFX_BUZZ_LEN;   g_sfx_gain = 2; } // sbagliata: FORTE
    else                        { g_sfx = SFX_CREDIT; g_sfx_len = SFX_CREDIT_LEN; g_sfx_gain = 1; } // coin: piu' basso
    g_sfx_pos = 0;
}

// ================================= INPUT: gamepad -> dl_inputs_t (con diagonali)
static void build_inputs(dl_inputs_t *in)
{
    static uint16_t prev_dir = 0;
    static bool prev_coin = false, prev_start = false;
    uint8_t b = bt_get_buttons();

    uint16_t held = 0;
    if (b & DLB_UP)    held |= (1 << IN_UP);
    if (b & DLB_DOWN)  held |= (1 << IN_DOWN);
    if (b & DLB_LEFT)  held |= (1 << IN_LEFT);
    if (b & DLB_RIGHT) held |= (1 << IN_RIGHT);
    if (b & DLB_SWORD) held |= (1 << IN_ACTION);

    in->coinslot = 0;
    bool coin = (b & DLB_COIN) != 0;

    // VOLUME: COIN + SU/GIU regolano il volume (le direzioni NON muovono Dirk)
    static bool coin_vol_used = false;
    static int64_t vol_last = 0;
    if (coin && (b & (DLB_UP | DLB_DOWN))) {
        int64_t now = esp_timer_get_time();
        if (now - vol_last > 160000) {                 // auto-ripetizione ~160ms
            audio_pce_vol_step((b & DLB_UP) ? +1 : -1);
            vol_last = now;
        }
        coin_vol_used = true;
        g_vol_show_us = now + 900000;                  // overlay volume 0.9s
        held &= ~((1 << IN_UP) | (1 << IN_DOWN));       // niente movimento mentre regoli
    } else if (!coin) {
        vol_last = 0;
    }

    // sul RILASCIO del COIN: se usato per il volume -> persisti; se era un tap -> credito
    if (!coin && prev_coin) {
        if (coin_vol_used) audio_pce_vol_save();                          // salva volume in NVS
        else if (g_credits < 99) { g_credits++; in->coinslot = 1; }       // tap = credito
        coin_vol_used = false;
    }
    prev_coin = coin;

    // diagonali (dopo l'eventuale rimozione di su/giu per il volume)
    if ((held & (1 << IN_UP))   && (held & (1 << IN_LEFT)))  held |= (1 << IN_UPLEFT);
    if ((held & (1 << IN_UP))   && (held & (1 << IN_RIGHT))) held |= (1 << IN_UPRIGHT);
    if ((held & (1 << IN_DOWN)) && (held & (1 << IN_LEFT)))  held |= (1 << IN_DOWNLEFT);
    if ((held & (1 << IN_DOWN)) && (held & (1 << IN_RIGHT))) held |= (1 << IN_DOWNRIGHT);

    uint16_t pressed = held & ~prev_dir;   // fronte di salita
    prev_dir = held;

    // START: in attract consuma un credito (come il cabinato); fuori attract innocuo
    bool start = (b & DLB_START) != 0;
    if (start && !prev_start) {
        if (dl_game_in_attract()) {
            if (g_credits > 0) { g_credits--; pressed |= (1 << IN_START); }
        } else {
            pressed |= (1 << IN_START);
        }
    }
    prev_start = start;

    in->held    = held | (start ? (1 << IN_START) : 0);
    in->pressed = pressed;
}

// frame .mjpg locale nel clip 'ff' per il frame laserdisc globale 'ld' (telecine)
static inline int dl_local_frame(int ff, int ld)
{
    int lld = ld - DL_FRAMEFILE[ff].ld_start; if (lld < 0) lld = 0;
    return (int)(lld * (DL_CLIP_FPS / DL_LD_FPS) + 0.5);
}

// scrive audchunk sull'I2S mixando l'eventuale campione (suono mossa) originale
static void audio_write_mix(int frames)
{
    if (g_sfx && g_sfx_pos < g_sfx_len) {
        const int16_t *s = g_sfx; int pos = g_sfx_pos, len = g_sfx_len, gain = g_sfx_gain;
        for (int i = 0; i < frames && pos < len; i++) {
            int t = (int)s[pos++] * gain;              // guadagno per-suono (mosse x2, coin x1)
            int l = (audchunk[2 * i]     >> 1) + t;    // abbassa il fondo mentre suona (spicca)
            int r = (audchunk[2 * i + 1] >> 1) + t;
            if (l > 32767) l = 32767; else if (l < -32768) l = -32768;
            if (r > 32767) r = 32767; else if (r < -32768) r = -32768;
            audchunk[2 * i] = (int16_t)l; audchunk[2 * i + 1] = (int16_t)r;
        }
        g_sfx_pos = pos;
    }
    audio_pce_write(audchunk, frames);
}

// ============================================ TASK AUDIO (frame-driven, core1)
// Ha il PROPRIO orologio locale (open_us, mai condiviso a 64bit). Ad ogni frame calcola
// il frame laserdisc globale, mappa clip+frame locale, apre il .pcm del clip (dalla cache
// LRU: aperto una volta e riusato) e legge quel frame. Il seek e' dentro un file PICCOLO
// e la write I2S bloccante scandisce il tempo reale. Ricalcolando ff ogni volta il
// cross-clip (attract) e' seguito senza salti. Silenzio pulito quando fermo/non pronto.
static void dl_audio_task(void *arg)
{
    uint32_t myseq = 0xFFFFFFFFu;
    bool     started = false;
    int64_t  open_us = 0;
    for (;;) {
        uint32_t seq = g_seek_seq;
        if (seq != myseq) { myseq = seq; started = false; }   // nuovo seek: riparti quando pronto

        // fermo-immagine o video non ancora pronto: silenzio (tempo reale, no underrun)
        if (g_seek_still || g_ready_seq != myseq) {
            memset(audchunk, 0, sizeof(audchunk)); audio_write_mix(AUD_PER_FRAME); continue;
        }
        if (!started) { open_us = esp_timer_get_time(); started = true; }  // clock allineato al video

        int ld = g_seek_frame + (int)((double)(esp_timer_get_time() - open_us) / 1e6 * DL_LD_FPS);
        int ff = dl_framefile_find(ld); if (ff < 0) ff = 0;
        const ClipInfo *c = (ff < DL_FRAMEFILE_N) ? g_clip_ff[ff] : nullptr;
        FILE *fp = oc_get(&g_aud_oc, c);
        int local = dl_local_frame(ff, ld);
        if (fp && c && local >= 0 && local < (int)c->nfr) {
            fseek(fp, (long)local * AUD_PER_FRAME * 2 * (long)sizeof(int16_t), SEEK_SET);
            size_t rd = fread(audchunk, sizeof(int16_t), (size_t)AUD_PER_FRAME * 2, fp);
            if (rd < (size_t)AUD_PER_FRAME * 2)          // fine clip: azzera la coda
                memset((uint8_t *)audchunk + rd * sizeof(int16_t), 0, sizeof(audchunk) - rd * sizeof(int16_t));
            audio_write_mix(AUD_PER_FRAME);              // BLOCCANTE = tempo reale
        } else {
            memset(audchunk, 0, sizeof(audchunk)); audio_write_mix(AUD_PER_FRAME);
        }
    }
}

// imposta il clip VIDEO corrente (solo puntatore); il file .mjpg si apre nella cache LRU.
static bool dl_open_clip(int ff)
{
    g_cur_clip = (ff >= 0 && ff < DL_FRAMEFILE_N) ? g_clip_ff[ff] : nullptr;
    dl_vff = ff;
    dl_nfr = g_cur_clip ? (int)g_cur_clip->nfr : 0;
    return g_cur_clip != nullptr;
}

// ============================================ TASK VIDEO (orologio locale, core0)
static void dl_video_task(void *arg)
{
    uint32_t myseq = 0xFFFFFFFFu;
    int64_t open_us = 0; int shown = -1;
    int64_t last_dec = 0;
    const int64_t DEC_MIN_US = 40000;   // ~25fps (rate nativo clip): i seek per-clip sono veloci
    for (;;) {
        uint32_t seq = g_seek_seq;
        if (seq != myseq) {                     // NUOVO seek: apri il clip (puo' bloccare), poi segnala PRONTO
            myseq = seq;
            int ff = dl_framefile_find(g_seek_frame); if (ff < 0) ff = 0;
            dl_open_clip(ff);
            int local = dl_local_frame(ff, g_seek_frame);
            if (g_cur_clip && local >= 0 && local < dl_nfr) { dl_local = local; dl_show(); }
            open_us = esp_timer_get_time();     // orologio VIDEO locale
            shown = local;
            g_ready_seq = myseq;                // <- ORA pronto: il task GIOCO fa partire il suo orologio
        }
        int ld = dl_frame_at(open_us);
        int ff = dl_framefile_find(ld); if (ff < 0) ff = 0;
        if (ff != dl_vff) { dl_open_clip(ff); shown = -1; }   // attraversato un confine di clip
        int local = dl_local_frame(ff, ld);
        int64_t nowd = esp_timer_get_time();
        if (g_cur_clip && local != shown && local >= 0 && local < dl_nfr && (nowd - last_dec) >= DEC_MIN_US) {
            shown = local; dl_local = local; dl_show(); last_dec = nowd;   // cap fps -> meno carico SD/CPU
        }
        vTaskDelay(pdMS_TO_TICKS(8));
    }
}

// ============================================ SCELTA DIFFICOLTA' (prima di giocare)
// SU = FACILE (vite infinite + aiuti freccia/spada) ; GIU = NORMALE (5 vite, senza aiuti).
// 25/10/2026 utente: FACILE con VITE INFINITE come SPACE ACE (prima 10 vite).
static void dl_select_difficulty(void)
{
    bt_input_begin();
    bt_set_dl_mode(true);                             // input RAW (niente combo volume/coin nel menu)
    lcd.clear_fb_black();
    poc_text(310,  80, "DRAGON'S LAIR",                  0xFFE0, 0x0000, 4);
    poc_text_center(190, TR("SCEGLI DIFFICOLTA'", "CHOOSE DIFFICULTY"),              0xFFFF, 0x0000, 3);
    poc_text_center(290, TR("SU  = FACILE  (VITE INFINITE + AIUTI)",
                            "UP   = EASY    (INFINITE LIVES + HINTS)"),               0xFFFF, 0x0000, 2);
    poc_text_center(350, TR("GIU = NORMALE (5 VITE)", "DOWN = NORMAL  (5 LIVES)"),   0xFFFF, 0x0000, 2);

    for (;;) {                                        // attendi SU o GIU
        uint8_t b = bt_get_buttons();
        if (b & DLB_UP)   { g_hints_on = true;  dl_game_set_lives(DL_VITE_INFINITE);
                            poc_text_center(440, TR("> FACILE  <", "> EASY    <"), 0x07E0, 0x0000, 3); break; }
        if (b & DLB_DOWN) { g_hints_on = false; dl_game_set_lives(5);
                            poc_text_center(440, TR("> NORMALE <", "> NORMAL  <"), 0x07E0, 0x0000, 3); break; }
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    vTaskDelay(pdMS_TO_TICKS(800));                   // mostra la scelta un attimo
    while (bt_get_buttons() & (DLB_UP | DLB_DOWN))    // debounce: attendi il rilascio
        vTaskDelay(pdMS_TO_TICKS(20));
}

// ============================================ LOOP MOTORE (questo task, core1)
static void dl_run_game(void)
{
    dl_select_difficulty();               // NORMALE (5 vite, no aiuti) / FACILE (vite infinite + aiuti)
    lcd.clear_fb_black();
    bt_input_begin();
    bt_set_dl_mode(true);                 // input pulito per DL (coin/start/mosse dirette)
    g_boot_us = esp_timer_get_time();
    g_clock_us = g_boot_us;
    dl_game_reset();

    xTaskCreatePinnedToCore(dl_audio_task, "dl_aud", 8192, nullptr, 6, nullptr, 1);
    xTaskCreatePinnedToCore(dl_video_task, "dl_vid", 8192, nullptr, 5, nullptr, 0);

    for (;;) {
        dl_inputs_t in;
        build_inputs(&in);
        int64_t now = esp_timer_get_time();
        // l'orologio della SEQUENZA (task GIOCO, task-local) parte SOLO quando il VIDEO
        // ha aperto il clip (g_ready_seq == g_seek_seq). Finche' e' pending, clip_ms=0:
        // la sequenza non avanza -> mosse/morti restano sincronizzate col video, e nessun
        // valore a 64bit passa tra i core (niente letture strappate -> niente "vola da solo").
        if (g_clock_pending && g_ready_seq == g_seek_seq) { g_clock_us = now; g_clock_pending = false; }
        uint32_t clip_ms  = g_clock_pending ? 0u : (uint32_t)((now - g_clock_us) / 1000);
        uint32_t total_ms = (uint32_t)((now - g_boot_us) / 1000);
        dl_game_tick(total_ms, clip_ms, &in);
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}

// ============================================ PLAYER INTRO (un clip in loop)
// Riproduce /sdcard/<dir>/intro.mjpg (+ .idx = nfr + coppie off,len; + .pcm audio)
// a schermo pieno, in loop infinito, con l'AUDIO come clock (design del PoC "STEP 4",
// collaudato: audio bloccante scandisce ~25fps). START tenuto ~2s = riavvio -> menu.
// Usato dai rami Space Ace / Dragon's Lair II / Cliff Hanger (solo attract, no gameplay).
static void intro_fatal(const char *msg)
{
    poc_text(40, 40, msg, 0xFFFF, 0xF800, 2);
    for (;;) vTaskDelay(pdMS_TO_TICKS(1000));
}
static void intro_loop(const char *dir)
{
    char path[128];
    snprintf(path, sizeof(path), "/sdcard/%s/intro.idx", dir);
    FILE *fi = fopen(path, "rb");
    if (!fi) intro_fatal(TR("INTRO: manca intro.idx", "INTRO: intro.idx missing"));
    uint32_t nfr = 0;
    if (fread(&nfr, 4, 1, fi) != 1 || nfr == 0 || nfr > MAX_FRAMES) { fclose(fi); intro_fatal(TR("INTRO: idx non valido", "INTRO: invalid idx")); }
    uint32_t *pairs = (uint32_t *)heap_caps_malloc((size_t)nfr * 8, MALLOC_CAP_SPIRAM);
    if (!pairs || fread(pairs, 8, nfr, fi) != nfr) { if (pairs) heap_caps_free(pairs); fclose(fi); intro_fatal(TR("INTRO: idx corto", "INTRO: idx too short")); }
    fclose(fi);

    snprintf(path, sizeof(path), "/sdcard/%s/intro.mjpg", dir);
    FILE *fmj = fopen(path, "rb");
    if (!fmj) { heap_caps_free(pairs); intro_fatal(TR("INTRO: manca intro.mjpg", "INTRO: intro.mjpg missing")); }
    snprintf(path, sizeof(path), "/sdcard/%s/intro.pcm", dir);
    FILE *fpc = fopen(path, "rb");                 // puo' mancare -> intro muto

    int64_t start_hold = 0;
    for (;;) {                                     // loop infinito dell'attract
        for (uint32_t f = 0; f < nfr; f++) {
            uint32_t off = pairs[2 * f], len = pairs[2 * f + 1];
            if (len && len <= IN_BUF_MAX) {
                fseek(fmj, (long)off, SEEK_SET);
                if (fread(g_in_buf, 1, len, fmj) == len) {
                    esp_cache_msync(g_in_buf, len, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
                    uint32_t out_len = 0;
                    if (jpeg_decoder_process(g_jpgd, &g_dcfg, g_in_buf, len,
                                             g_out_buf, g_out_alloc, &out_len) == ESP_OK) {
                        esp_cache_msync(g_out_buf, (size_t)DL_W * DL_H * 2, ESP_CACHE_MSYNC_FLAG_DIR_M2C);
#if DL_SWAP_BYTES
                        uint32_t *p32 = (uint32_t *)g_out_buf;
                        const size_t n32 = ((size_t)DL_W * DL_H) / 2;
                        for (size_t i = 0; i < n32; i++) {
                            uint32_t v = p32[i];
                            p32[i] = ((v >> 8) & 0x00FF00FFu) | ((v << 8) & 0xFF00FF00u);
                        }
#endif
                        lcd.lcd_draw_bitmap(g_ox, g_oy, g_ox + DL_W, g_oy + DL_H, (uint16_t *)g_out_buf);
                    }
                }
            }
            if (fpc) {                              // AUDIO = clock (bloccante, tempo reale)
                size_t rd = fread(audchunk, sizeof(int16_t), (size_t)AUD_PER_FRAME * 2, fpc);
                if (rd < (size_t)AUD_PER_FRAME * 2)
                    memset((uint8_t *)audchunk + rd * sizeof(int16_t), 0, sizeof(audchunk) - rd * sizeof(int16_t));
                audio_pce_write(audchunk, AUD_PER_FRAME);
            } else {
                vTaskDelay(pdMS_TO_TICKS(1000 / DL_FPS));
            }
            if (bt_raw_buttons() & DLB_START) {     // START ~2s -> reboot al menu
                if (start_hold == 0) start_hold = esp_timer_get_time();
                else if (esp_timer_get_time() - start_hold > 2000000) esp_restart();
            } else start_hold = 0;
        }
        if (fpc) fseek(fpc, 0, SEEK_SET);           // riavvolgi l'audio per il loop
    }
}
#endif // HAVE_HW_JPEG

// ======================================================= PLAYER (task)
static void player_task(void *arg)
{
    lcd.clear_fb_black();

#if !HAVE_HW_JPEG
    poc_text(40, 40, TR("NO HW JPEG: SERVE CORE 3.1+ (IDF 5.3+)", "NO HW JPEG: NEEDS CORE 3.1+ (IDF 5.3+)"), 0xFFFF, 0xF800, 3);
    for (;;) vTaskDelay(pdMS_TO_TICKS(1000));
#else
    sd_ensure_mounted();

    jpeg_decode_engine_cfg_t eng = { .intr_priority = 0, .timeout_ms = 40 };
    if (jpeg_new_decoder_engine(&eng, &g_jpgd) != ESP_OK) {
        poc_text(40, 40, "JPEG ENGINE INIT KO", 0xFFFF, 0xF800, 3);
        for (;;) vTaskDelay(pdMS_TO_TICKS(1000));
    }
    jpeg_decode_memory_alloc_cfg_t in_cfg  = { .buffer_direction = JPEG_DEC_ALLOC_INPUT_BUFFER };
    jpeg_decode_memory_alloc_cfg_t out_cfg = { .buffer_direction = JPEG_DEC_ALLOC_OUTPUT_BUFFER };
    size_t in_alloc = 0;
    g_in_buf  = (uint8_t *)jpeg_alloc_decoder_mem(IN_BUF_MAX, &in_cfg, &in_alloc);
    g_out_buf = (uint8_t *)jpeg_alloc_decoder_mem((size_t)DL_W * DL_H_ALLOC * 2, &out_cfg, &g_out_alloc);
    if (!g_in_buf || !g_out_buf) {
        poc_text(40, 40, "JPEG MEM ALLOC KO", 0xFFFF, 0xF800, 3);
        for (;;) vTaskDelay(pdMS_TO_TICKS(1000));
    }
    g_dcfg.output_format = JPEG_DECODE_OUT_FORMAT_RGB565;
#if DL_RGB_BGR
    g_dcfg.rgb_order     = JPEG_DEC_RGB_ELEMENT_ORDER_BGR;
#else
    g_dcfg.rgb_order     = JPEG_DEC_RGB_ELEMENT_ORDER_RGB;
#endif
    g_dcfg.conv_std      = JPEG_YUV_RGB_CONV_STD_BT601;

    g_ox = (LCD_H_RES - DL_W) / 2;
    g_oy = (LCD_V_RES - DL_H) / 2;

    audio_pce_begin();

    // ramo INTRO (Space Ace / DL2 / Cliff): riproduce un solo clip in loop, niente motore.
    if (g_intro_dir) {
        bt_set_dl_mode(true);             // input pulito (niente combo volume del PCE)
        intro_loop(g_intro_dir);          // non ritorna
    }

    // ramo DRAGON'S LAIR completo: carica in PSRAM gli indici .idx di tutti i clip; i
    // file .mjpg/.pcm restano su SD, aperti on-demand dalla cache LRU (g_vid_oc/g_aud_oc).
    g_vid_oc.ext = ".mjpg";
    g_aud_oc.ext = ".pcm";
    if (!dl_load_all_idx()) {
        poc_text(30, 40, TR("SD: mancano i clip /dl/dlsNN.idx", "SD: clips /dl/dlsNN.idx missing"), 0xFFFF, 0xF800, 2);
        for (;;) vTaskDelay(pdMS_TO_TICKS(1000));
    }

    dl_run_game();                        // motore Dragon's Lair (non ritorna)
#endif
}

// ======================================================= AVVIO
extern "C" void daphne_poc_start(void)
{
    g_intro_dir = nullptr;                // ramo Dragon's Lair completo (motore)
    xTaskCreatePinnedToCore(player_task, "dl_poc", 16384, nullptr, 5, nullptr, 1);
}

// Avvia il player INTRO in loop per un gioco laserdisc (dir = "ace"/"dl2"/"cliff"):
// riproduce /sdcard/<dir>/intro.mjpg+.idx+.pcm. START ~2s = riavvio -> menu.
extern "C" void daphne_intro_start(const char *dir)
{
    g_intro_dir = dir;
    xTaskCreatePinnedToCore(player_task, "ld_intro", 16384, nullptr, 5, nullptr, 1);
}

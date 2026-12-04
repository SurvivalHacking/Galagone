// ============================================================================
// cliff.cpp — Player CLIFF HANGER (GALAGONE, ESP32-P4).
//
//   Ricalcato su daphne_poc.cpp (Dragon's Lair, collaudato sul cabinato): stessi
//   decoder JPEG HW, uscita audio, orologi TASK-LOCALI e cache di file aperti.
//   Il "cervello" e' cliff_game.cpp (logica di DirkSimple); qui ci sono il video,
//   l'audio, l'input, lo scoreboard, le schermate di testo e gli AIUTI.
//
//   Differenze VOLUTE rispetto al player di Dragon's Lair:
//   - tutto lo stato sta in UNA struct allocata a runtime (G): un puntatore di
//     globali invece di ~10 KB di .bss ([[feedback_pce_lento_globali_soglia_vram]]);
//   - SD: pezzi FISSI da 20 s del file (cNNN), niente framefile: pezzo = ms/20000;
//   - audio letto IN SEQUENZA (posizione che avanza dei campioni scritti) e
//     riallineato all'orologio solo se se ne scosta: niente blocchi ripetuti o
//     saltati dal jitter del task;
//   - audio inizializzato PRIMA dei buffer video ([[feedback_audio_muto_e_ram_interna]])
//     e creazione dei task CONTROLLATA ([[feedback_stack_task_prenotato_per_primo]]);
//   - due tasti azione: MANI = A (FIRE), PIEDI = B (EXTRA).
//
//   File SD: /sdcard/cliff/cNNN.mjpg + .idx + .pcm  (build_cliff_video.py)
// ============================================================================
#include <Arduino.h>
#include "lingua.h"   // TR(): scritta di caricamento in italiano / inglese
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_cache.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "sd_rom.h"
#include "font8x8.h"
#include "audio_pce.h"
#include "input_bt.h"
#include "cliff.h"
#include "cliff_game.h"
#include "cliff_scenes.h"
#include "dl_sfx.h"               // campioni del cabinato Dragon's Lair (accept / credit)

#if __has_include("driver/jpeg_decode.h")
  #include "driver/jpeg_decode.h"
  #define HAVE_HW_JPEG 1
#else
  #define HAVE_HW_JPEG 0
#endif

extern jd9165_lcd lcd;

// Maschere gamepad (dai bit di bt_get_buttons, vedi input_bt.cpp)
#define CLB_LEFT   0x01
#define CLB_RIGHT  0x02
#define CLB_UP     0x04
#define CLB_DOWN   0x08
#define CLB_HANDS  0x10   // A / FIRE  = MANI
#define CLB_START  0x20
#define CLB_COIN   0x40
#define CLB_FEET   0x80   // B / EXTRA = PIEDI

// -------------------------------------------------------------- parametri
#define CL_W           800         // 4:3 a 600 di altezza, centrato in 1024x600
#define CL_H           600
#define CL_H_ALLOC     608         // multiplo di 16 (MCU JPEG)
#define IN_BUF_MAX     (512 * 1024)
#define CL_FPS         25          // rate dei pezzi .mjpg
#define CHUNK_MS       20000       // CHUNK_S di build_cliff_video.py
#define CHUNK_SAMPLES  (CHUNK_MS / 1000 * PCE_SAMPLERATE)   // 640.000 campioni stereo
#define AUD_PER_FRAME  (PCE_SAMPLERATE / CL_FPS)            // 1280 campioni per blocco
#define MAX_CHUNKS     96          // il disco ne usa 85
#define MIN_CHUNKS     84          // la mossa piu' lontana (morte, fotogramma 49634) sta nel pezzo 82
#define OC_N           3           // file aperti per task: 2*OC_N < mcfg.max_files (12, sd_rom.cpp)
#define LIVES_FACILE   10
#define LIVES_NORMALE  6           // starting_lives del lua: il massimo dei DIP del cabinato
#define GRACE_FACILE   10          // FACILE: +1/3 s in fondo a ogni finestra (cliff_game.cpp)

struct Chunk { uint32_t nfr; uint32_t *pairs; };          // pairs in PSRAM
struct OpenCache {
    FILE    *f[OC_N];
    int      who[OC_N];
    uint32_t used[OC_N];
    uint32_t tick;
    const char *ext;
};

// ---- TUTTO lo stato del player (allocato in cliff_task) ----
struct ClState {
#if HAVE_HW_JPEG
    jpeg_decoder_handle_t jpgd;
    jpeg_decode_cfg_t     dcfg;
#endif
    uint8_t  *in_buf, *out_buf;
    size_t    out_alloc;
    int       ox, oy;
    int16_t   audchunk[AUD_PER_FRAME * 2];
    Chunk     ch[MAX_CHUNKS];
    int       nchunk;
    OpenCache voc, aoc;
    // fra i core passano SOLO valori a 32 bit (su RV32 un int64 condiviso si legge "strappato")
    volatile uint32_t seek_seq;      // task GIOCO: ++ a ogni seek/halt
    volatile uint32_t ready_seq;     // task VIDEO: seq del seek per cui ha aperto il pezzo
    volatile int32_t  seek_ms;       // tempo del FILE del seek
    volatile bool     halted;
    volatile uint32_t vol_show_ms;   // overlay VOLUME fino a millis()
    // solo task GIOCO
    int64_t   clock_us;
    bool      clock_pending;
    int       credits;
    bool      hints_on;
    int       lives, grace;           // scelti nel menu difficolta'
    uint8_t   in_prev;                // stato tasti del giro prima (fronti)
    bool      in_prev_coin, in_coin_vol;
    uint32_t  in_vol_last;
    // suono della mossa (mixato sull'audio del disco)
    const int16_t * volatile sfx;
    volatile int sfx_pos, sfx_len, sfx_gain;
};
// Niente puntatore globale: lo custodisce lo stato del motore (ch_game_user), cosi'
// Cliff Hanger costa ai globali UN puntatore solo (misurato con nm: erano due).
#define G (static_cast<ClState *>(ch_game_user()))

// ======================================================= testo (font8x8)
// direttamente sul pannello (fuori dal video): menu difficolta', errori, LOADING
static void cl_text_panel(int x, int y, const char *s, uint16_t fg, uint16_t bg, int SC)
{
    int n = (int)strlen(s); if (n > 60) n = 60;
    if (x < 0) x = (LCD_H_RES - n * 8 * SC) / 2;           // x < 0 = centrato sul PANNELLO
    if (x < 0) x = 0;
    if (x + n * 8 * SC > LCD_H_RES) n = (LCD_H_RES - x) / (8 * SC);
    if (n < 1) return;
    const int W = n * 8 * SC, H = 8 * SC;
    uint16_t *buf = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_SPIRAM);
    if (!buf) return;
    for (int i = 0; i < W * H; i++) buf[i] = bg;
    for (int ci = 0; ci < n; ci++) {
        char c = s[ci]; if (c < 0x20 || c > 0x7E) c = 0x20;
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

static void cl_fatal(const char *l1, const char *l2)
{
    lcd.clear_fb_black();
    cl_text_panel(-1, 220, l1, 0xFFFF, 0xF800, 3);
    if (l2) cl_text_panel(-1, 280, l2, 0xFFFF, 0x0000, 2);
    for (;;) vTaskDelay(pdMS_TO_TICKS(1000));
}

// dentro il buffer del video (800x600). bg == 1 = trasparente
static void cl_blit_text(uint16_t *dst, int x, int y, const char *s, uint16_t fg, uint32_t bg, int SC)
{
    for (int ci = 0; s[ci]; ci++) {
        char c = s[ci]; if (c < 0x20 || c > 0x7E) c = 0x20;
        const uint8_t *g = FONT8X8[c - 0x20];
        for (int row = 0; row < 8; row++)
            for (int col = 0; col < 8; col++) {
                bool on = (g[row] & (1 << col)) != 0;
                if (!on && bg == 1) continue;
                uint16_t color = on ? fg : (uint16_t)bg;
                int bx = x + (ci * 8 + col) * SC, by = y + row * SC;
                for (int dy = 0; dy < SC; dy++)
                    for (int dx = 0; dx < SC; dx++) {
                        int px = bx + dx, py = by + dy;
                        if ((unsigned)px < (unsigned)CL_W && (unsigned)py < (unsigned)CL_H)
                            dst[py * CL_W + px] = color;
                    }
            }
    }
}
// riga centrata nel video, con la scala piu' grande (fino a 4) che ci sta
static void cl_line_center(uint16_t *dst, int y, const char *s, uint16_t fg, uint32_t bg)
{
    int n = (int)strlen(s); if (n < 1) return;
    int SC = CL_W / (n * 8 + 16); if (SC > 4) SC = 4; if (SC < 2) SC = 2;
    cl_blit_text(dst, (CL_W - n * 8 * SC) / 2, y, s, fg, bg, SC);
}

#if HAVE_HW_JPEG
// ======================================================= SD: indici dei pezzi
static bool cl_load_all_idx(void)
{
    G->nchunk = 0;
    for (int k = 0; k < MAX_CHUNKS; k++) {
        char path[48];
        snprintf(path, sizeof(path), "/sdcard/cliff/c%03d.idx", k);
        FILE *f = fopen(path, "rb");
        if (!f) break;
        uint32_t nfr = 0;
        bool ok = fread(&nfr, 4, 1, f) == 1 && nfr > 0 && nfr <= 600;
        uint32_t *pairs = ok ? (uint32_t *)heap_caps_malloc((size_t)nfr * 8, MALLOC_CAP_SPIRAM) : nullptr;
        if (pairs && fread(pairs, 8, nfr, f) != nfr) { heap_caps_free(pairs); pairs = nullptr; }
        fclose(f);
        if (!pairs) break;
        G->ch[k].nfr = nfr; G->ch[k].pairs = pairs;
        G->nchunk = k + 1;
    }
    return G->nchunk >= MIN_CHUNKS;
}

// cache LRU di file APERTI (una per task): un pezzo si apre una volta per scena
static FILE *oc_get(OpenCache *oc, int k)
{
    if (k < 0 || k >= G->nchunk) return nullptr;
    oc->tick++;
    for (int i = 0; i < OC_N; i++)
        if (oc->f[i] && oc->who[i] == k) { oc->used[i] = oc->tick; return oc->f[i]; }
    int lru = 0;
    for (int i = 1; i < OC_N; i++) if (oc->used[i] < oc->used[lru]) lru = i;
    if (oc->f[lru]) fclose(oc->f[lru]);
    char path[48];
    snprintf(path, sizeof(path), "/sdcard/cliff/c%03d%s", k, oc->ext);
    oc->f[lru]    = fopen(path, "rb");
    oc->who[lru]  = k;
    oc->used[lru] = oc->tick;
    return oc->f[lru];
}

// ======================================================= AIUTI (solo contorno bianco)
static inline void cl_px(uint16_t *b, int x, int y, uint16_t c)
{ if ((unsigned)x < (unsigned)CL_W && (unsigned)y < (unsigned)CL_H) b[y * CL_W + x] = c; }

// FRECCIA verso (dx,dy) (solo assi): stessa forma dell'aiuto di Dragon's Lair
// (asta larga R/2, punta con semilarghezza 0,95*(R-t)), in interi: il P4 non ha
// i double in hardware ([[esp32p4_no_hardware_double]]).
static bool in_arrow(int x, int y, int R, int dx, int dy)
{
    int t = x * dx + y * dy;                  // >0 = verso la punta
    int s = x * dy - y * dx;                  // distanza dall'asse
    if (s < 0) s = -s;
    if (t >= -R && t <= 0) return 4 * s < R;
    if (t > 0 && t <= R)   return 20 * s < 19 * (R - t);
    return false;
}
// MANO aperta: palmo + quattro dita + pollice
static bool in_hand(int x, int y, int R)
{
    if (x >= -13 && x <= 13 && y >= -4 && y <= R - 4)  return true;            // palmo
    const int fx[4] = { -13, -6, 1, 8 }, ftop[4] = { -R + 8, -R + 2, -R, -R + 5 };
    for (int i = 0; i < 4; i++)
        if (x >= fx[i] && x <= fx[i] + 5 && y >= ftop[i] && y <= -4) return true; // dita
    int u = x + 13, v = y - 2;                                                 // pollice (in diagonale)
    if (u <= 0 && u >= -16 && v <= 0 && v >= -16 && (u - v) >= -5 && (u - v) <= 5) return true;
    return false;
}
// STIVALE: risvolto + gambale + collo del piede inclinato + punta tonda + suola
static bool in_boot(int x, int y, int R)
{
    if (x >= -16 && x <= 8 && y >= -R && y <= -R + 6)        return true;      // risvolto
    if (x >= -13 && x <= 5 && y >= -R + 6 && y <= R - 8)     return true;      // gambale
    if (x >= -13 && x <= R - 6 && y <= R - 5 &&                                // piede: il collo
        (R - 10) * (y - 2) >= (R - 20) * (x - 5))            return true;      // scende verso la punta
    int px = x - (R - 9), py = y - (R - 11);                                   // punta tonda
    if (px * px + py * py <= 7 * 7)                          return true;
    if (x >= -15 && x <= R - 3 && y > R - 5 && y <= R - 1)   return true;      // suola
    return false;
}

typedef bool (*shape_fn)(int, int, int, int, int);
static bool sh_arrow(int x, int y, int R, int dx, int dy) { return in_arrow(x, y, R, dx, dy); }
static bool sh_hand (int x, int y, int R, int, int)       { return in_hand(x, y, R); }
static bool sh_boot (int x, int y, int R, int, int)       { return in_boot(x, y, R); }

// contorno (~2px): pixel del pieno con un vicino (a 1 o 2 px) fuori dal pieno
static void cl_outline(uint16_t *b, int cx, int cy, int R, shape_fn f, int dx, int dy)
{
    for (int y = -R - 2; y <= R + 2; y++)
        for (int x = -R - 2; x <= R + 2; x++) {
            if (!f(x, y, R, dx, dy)) continue;
            bool bd = false;
            for (int k = 1; k <= 2 && !bd; k++)
                bd = !f(x - k, y, R, dx, dy) || !f(x + k, y, R, dx, dy) ||
                     !f(x, y - k, R, dx, dy) || !f(x, y + k, R, dx, dy);
            if (bd) cl_px(b, cx + x, cy + y, 0xFFFF);
        }
}

static void cl_draw_hint(uint16_t *b)
{
    if (!G->hints_on) return;
    int h = ch_game_hint();
    if (!h) return;
    const int R = 30, cx = CL_W / 2, cy = CL_H - 84;
    switch (h) {
        case CM_UP:    cl_outline(b, cx, cy, R, sh_arrow,  0, -1); break;
        case CM_DOWN:  cl_outline(b, cx, cy, R, sh_arrow,  0,  1); break;
        case CM_LEFT:  cl_outline(b, cx, cy, R, sh_arrow, -1,  0); break;
        case CM_RIGHT: cl_outline(b, cx, cy, R, sh_arrow,  1,  0); break;
        case CM_HANDS: cl_outline(b, cx, cy, R, sh_hand, 0, 0);       // MANO + tasto A
                       cl_blit_text(b, cx - 8, cy + R + 8, "A", 0xFFFF, 1, 2); break;
        case CM_FEET:  cl_outline(b, cx, cy, R, sh_boot, 0, 0);       // STIVALE + tasto B
                       cl_blit_text(b, cx - 8, cy + R + 8, "B", 0xFFFF, 1, 2); break;
    }
}

// scoreboard in alto (bianco su nero = uguale anche dopo lo scambio dei byte)
static void cl_draw_scoreboard(uint16_t *b)
{
    char line[56];
    if ((int32_t)(G->vol_show_ms - millis()) > 0)
        snprintf(line, sizeof(line), "VOLUME %d%%", audio_pce_vol_pct());
    else if (ch_game_in_attract())
        snprintf(line, sizeof(line), ch_game_gameover() ? "GAME OVER   CREDIT %02d   INSERT COIN"
                                                         : "CREDIT %02d   PRESS START", G->credits);
    else
        snprintf(line, sizeof(line), "SCORE %06d   CLIFF %d   CREDIT %02d",
                 ch_game_score(), ch_game_lives(), G->credits);
    cl_blit_text(b, 8, 6, line, 0xFFFF, 0x0000, 2);
}

static inline void cl_swap_bytes(uint8_t *buf)
{
    uint32_t *p32 = (uint32_t *)buf;
    const size_t n32 = ((size_t)CL_W * CL_H) / 2;
    for (size_t i = 0; i < n32; i++) {
        uint32_t v = p32[i];
        p32[i] = ((v >> 8) & 0x00FF00FFu) | ((v << 8) & 0xFF00FF00u);
    }
}

// decodifica e mostra il fotogramma `local` del pezzo `k`
static void cl_show(int k, int local)
{
    FILE *f = oc_get(&G->voc, k);
    if (!f || local < 0 || local >= (int)G->ch[k].nfr) return;
    uint32_t off = G->ch[k].pairs[2 * local], len = G->ch[k].pairs[2 * local + 1];
    if (len == 0 || len > IN_BUF_MAX) return;
    fseek(f, (long)off, SEEK_SET);
    if (fread(G->in_buf, 1, len, f) != len) return;
    esp_cache_msync(G->in_buf, len, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    uint32_t out_len = 0;
    if (jpeg_decoder_process(G->jpgd, &G->dcfg, G->in_buf, len,
                             G->out_buf, G->out_alloc, &out_len) != ESP_OK) return;
    esp_cache_msync(G->out_buf, (size_t)CL_W * CL_H * 2, ESP_CACHE_MSYNC_FLAG_DIR_M2C);
    uint16_t *b = (uint16_t *)G->out_buf;
    cl_draw_scoreboard(b);
    cl_draw_hint(b);
    cl_swap_bytes(G->out_buf);                       // il JPEG HW esce coi byte scambiati
    lcd.lcd_draw_bitmap(G->ox, G->oy, G->ox + CL_W, G->oy + CL_H, b);
}

// schermate di testo del lua (al posto del video). Colori NATIVI: niente scambio.
static uint16_t rgb(int r, int g, int b) { return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)); }
static void cl_show_screen(int scr)
{
    uint16_t *b = (uint16_t *)G->out_buf;
    uint16_t bg = rgb(36, 36, 255), fg = 0xFFFF;       // dark_blue (colortable del lua)
    if (scr == CH_SCR_FAIL)     bg = rgb(182, 36, 36);  // dark_red
    if (scr == CH_SCR_GAMEOVER) bg = 0x0000;
    if (scr == CH_SCR_WON)      { bg = rgb(255, 109, 109); fg = rgb(73, 109, 255); }  // light_red / light_blue
    const uint32_t bg2 = ((uint32_t)bg << 16) | bg;
    uint32_t *p = (uint32_t *)b;
    for (size_t i = 0; i < (size_t)CL_W * CL_H / 2; i++) p[i] = bg2;

    char l1[48];
    if (scr == CH_SCR_START) {
        cl_line_center(b, 180, "PLAYER #  1", fg, 1);
        if (ch_game_lives() >= G->lives) {            // lua: lives_left == starting_lives
            cl_line_center(b, 300, "G O O D   L U C K  ! ! !", fg, 1);
        } else {
            snprintf(l1, sizeof(l1), "YOUR SCORE IS %d", ch_game_score());
            cl_line_center(b, 280, l1, fg, 1);
            int n = ch_game_lives();
            snprintf(l1, sizeof(l1), n == 1 ? "You have 1 life left." : "You have %d lives left.", n);
            cl_line_center(b, 340, l1, fg, 1);
        }
    } else if (scr == CH_SCR_FAIL) {
        const char *msg = "Y O U ' V E   B L O W N   I T  !";
        switch (ch_game_fail_hint()) {
            case CM_UP:    msg = "SHOULD HAVE GONE UP  !";        break;
            case CM_DOWN:  msg = "SHOULD HAVE GONE DOWN  !";      break;
            case CM_LEFT:  msg = "SHOULD HAVE GONE LEFT  !";      break;
            case CM_RIGHT: msg = "SHOULD HAVE GONE RIGHT  !";     break;
            case CM_HANDS: msg = "SHOULD HAVE USED YOUR HAND  !"; break;
            case CM_FEET:  msg = "SHOULD HAVE USED YOUR FEET  !"; break;
        }
        cl_line_center(b, 200, "PLAYER #  1", fg, 1);
        cl_line_center(b, 300, msg, fg, 1);
    } else if (scr == CH_SCR_GAMEOVER) {
        cl_line_center(b, 230, "YOUR  GAME", fg, 1);
        cl_line_center(b, 310, "IS  NOW  OVER", fg, 1);
    } else if (scr == CH_SCR_WON) {
        cl_line_center(b, 200, "CONGRATULATIONS", fg, 1);
        cl_line_center(b, 280, "YOU HAVE COMPLETED", fg, 1);
        cl_line_center(b, 340, "THIS CHALLENGE", fg, 1);
    }
    lcd.lcd_draw_bitmap(G->ox, G->oy, G->ox + CL_W, G->oy + CL_H, b);
}

static void cl_show_black(void)
{
    memset(G->out_buf, 0, (size_t)CL_W * CL_H * 2);
    lcd.lcd_draw_bitmap(G->ox, G->oy, G->ox + CL_W, G->oy + CL_H, (uint16_t *)G->out_buf);
}

// ================================= CALLBACK del motore (girano nel task GIOCO)
extern "C" void ch_cb_seek(int32_t file_ms)
{
    if (file_ms < 0) file_ms = 0;
    G->seek_ms       = file_ms;
    G->halted        = false;
    G->clock_pending = true;          // l'orologio della sequenza parte quando il video e' pronto
    G->seek_seq      = G->seek_seq + 1;
}
extern "C" void ch_cb_halt(void)
{
    G->halted        = true;
    G->clock_pending = false;         // disco fermo: l'orologio riparte SUBITO da zero
    G->clock_us      = esp_timer_get_time();
    G->seek_seq      = G->seek_seq + 1;
}
extern "C" void ch_cb_sound(int snd)
{
    (void)snd;                        // l'unico suono e' la mossa giusta
    G->sfx = SFX_ACCEPT; G->sfx_len = SFX_ACCEPT_LEN; G->sfx_gain = 2; G->sfx_pos = 0;
}
static void cl_sound_credit(void)
{
    G->sfx = SFX_CREDIT; G->sfx_len = SFX_CREDIT_LEN; G->sfx_gain = 1; G->sfx_pos = 0;
}

// ================================= INPUT: gamepad/plancia -> ch_inputs_t
static void cl_build_inputs(ch_inputs_t *in)
{
    uint8_t b = bt_get_buttons();
    bool coin = (b & CLB_COIN) != 0;

    // VOLUME: COIN + SU/GIU (come Dragon's Lair); le direzioni non vanno al gioco
    if (coin && (b & (CLB_UP | CLB_DOWN))) {
        uint32_t now = millis();
        if (now - G->in_vol_last > 160) { audio_pce_vol_step((b & CLB_UP) ? +1 : -1); G->in_vol_last = now; }
        G->in_coin_vol = true;
        G->vol_show_ms = now + 900;
        b &= ~(CLB_UP | CLB_DOWN);
    } else if (!coin) {
        G->in_vol_last = 0;
    }
    // rilascio del COIN: usato per il volume -> salva; tocco -> credito
    if (!coin && G->in_prev_coin) {
        if (G->in_coin_vol) audio_pce_vol_save();
        else if (G->credits < 99) { G->credits++; cl_sound_credit(); }
        G->in_coin_vol = false;
    }
    G->in_prev_coin = coin;

    uint8_t edge = b & ~G->in_prev;
    G->in_prev = b;
    uint8_t p = 0;
    if (edge & CLB_UP)    p |= CHI_UP;
    if (edge & CLB_DOWN)  p |= CHI_DOWN;
    if (edge & CLB_LEFT)  p |= CHI_LEFT;
    if (edge & CLB_RIGHT) p |= CHI_RIGHT;
    if (edge & CLB_HANDS) p |= CHI_HANDS;
    if (edge & CLB_FEET)  p |= CHI_FEET;
    // START: in attract parte solo se c'e' un credito (e lo consuma)
    if ((edge & CLB_START) && ch_game_in_attract() && G->credits > 0) { G->credits--; p |= CHI_START; }
    in->pressed = p;
}

// ============================================ uscita audio con il suono della mossa
static void cl_audio_write(int frames)
{
    int16_t *a = G->audchunk;
    if (G->sfx && G->sfx_pos < G->sfx_len) {
        const int16_t *s = G->sfx; int pos = G->sfx_pos, len = G->sfx_len, gain = G->sfx_gain;
        for (int i = 0; i < frames && pos < len; i++) {
            int t = (int)s[pos++] * gain;
            int l = (a[2 * i] >> 1) + t, r = (a[2 * i + 1] >> 1) + t;
            if (l > 32767) l = 32767; else if (l < -32768) l = -32768;
            if (r > 32767) r = 32767; else if (r < -32768) r = -32768;
            a[2 * i] = (int16_t)l; a[2 * i + 1] = (int16_t)r;
        }
        G->sfx_pos = pos;
    }
    audio_pce_write(a, frames);                      // BLOCCANTE = tempo reale
}

// ============================================ TASK AUDIO (core 1)
// Posizione in CAMPIONI che avanza di quelli scritti; si riallinea all'orologio
// (proprio, task-local) solo se lo scarto supera 100 ms.
static void cl_audio_task(void *arg)
{
    uint32_t myseq = 0xFFFFFFFFu, respiro = 0;
    bool started = false;
    int64_t open_us = 0, pos = 0, base = 0;
    for (;;) {
        if ((++respiro & 15) == 0) vTaskDelay(1);    // rete di sicurezza: l'idle non resta mai a digiuno
        uint32_t seq = G->seek_seq;
        if (seq != myseq) { myseq = seq; started = false; }
        if (G->halted || G->ready_seq != myseq) {    // disco fermo o video non pronto: silenzio
            memset(G->audchunk, 0, sizeof(G->audchunk));
            cl_audio_write(AUD_PER_FRAME);
            continue;
        }
        if (!started) {
            open_us = esp_timer_get_time(); started = true;
            base = (int64_t)G->seek_ms * (PCE_SAMPLERATE / 1000);
            pos  = base;
        }
        int64_t want = base + (esp_timer_get_time() - open_us) * PCE_SAMPLERATE / 1000000;
        if (pos - want > PCE_SAMPLERATE / 10 || want - pos > PCE_SAMPLERATE / 10) pos = want;

        int done = 0;
        while (done < AUD_PER_FRAME) {
            int k = (int)(pos / CHUNK_SAMPLES);
            int off = (int)(pos % CHUNK_SAMPLES);
            int n = AUD_PER_FRAME - done;
            if (n > CHUNK_SAMPLES - off) n = CHUNK_SAMPLES - off;
            FILE *fp = oc_get(&G->aoc, k);
            size_t rd = 0;
            if (fp && fseek(fp, (long)off * 4, SEEK_SET) == 0)
                rd = fread(G->audchunk + 2 * done, 4, (size_t)n, fp);
            if ((int)rd < n) memset(G->audchunk + 2 * (done + rd), 0, (size_t)(n - rd) * 4);
            done += n; pos += n;
        }
        cl_audio_write(AUD_PER_FRAME);
    }
}

// ============================================ TASK VIDEO (core 0)
static void cl_video_task(void *arg)
{
    uint32_t myseq = 0xFFFFFFFFu;
    int64_t open_us = 0, last_dec = 0;
    int shown_k = -1, shown_l = -1;
    int last_scr = -1; uint32_t last_scr_ms = 0;
    bool black_done = false;
    const int64_t DEC_MIN_US = 40000;                 // 25 fps = il rate dei pezzi
    for (;;) {
        uint32_t seq = G->seek_seq;
        if (seq != myseq) {                           // nuovo seek (o halt)
            myseq = seq;
            black_done = false; shown_k = -1;
            if (!G->halted) {
                int32_t ms = G->seek_ms;
                int k = ms / CHUNK_MS, l = (ms % CHUNK_MS) * CL_FPS / 1000;
                if (ch_game_screen() == CH_SCR_NONE) { cl_show(k, l); shown_k = k; shown_l = l; }
                else oc_get(&G->voc, k);              // apri comunque il pezzo (puo' bloccare)
            }
            open_us = esp_timer_get_time();
            G->ready_seq = myseq;                     // <- pronto: parte l'orologio del GIOCO
        }
        int scr = ch_game_screen();
        if (scr != CH_SCR_NONE) {                     // schermata di testo al posto del video
            uint32_t now = millis();
            if (scr != last_scr || now - last_scr_ms > 250) {
                cl_show_screen(scr); last_scr = scr; last_scr_ms = now;
            }
            shown_k = -1;
        } else if (G->halted) {
            if (!black_done) { cl_show_black(); black_done = true; }
            last_scr = -1;
        } else {
            last_scr = -1;
            int64_t now = esp_timer_get_time();
            int64_t ms = (int64_t)G->seek_ms + (now - open_us) / 1000;
            int k = (int)(ms / CHUNK_MS), l = (int)((ms % CHUNK_MS) * CL_FPS / 1000);
            if (k < G->nchunk && (k != shown_k || l != shown_l) && (now - last_dec) >= DEC_MIN_US) {
                cl_show(k, l); shown_k = k; shown_l = l; last_dec = now;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(8));
    }
}

// ============================================ SCELTA DIFFICOLTA'
static void cl_select_difficulty(void)
{
    lcd.clear_fb_black();
    cl_text_panel(-1,  80, "CLIFF HANGER",                    0xFFE0, 0x0000, 4);
    cl_text_panel(-1, 190, TR("SCEGLI DIFFICOLTA'", "CHOOSE DIFFICULTY"), 0xFFFF, 0x0000, 3);
    cl_text_panel(-1, 290, TR("SU  = FACILE  (VITE INFINITE + AIUTI + 1/3 S IN PIU')",
                              "UP   = EASY    (INFINITE LIVES + HINTS + 1/3 S MORE)"), 0xFFFF, 0x0000, 2);
    cl_text_panel(-1, 350, TR("GIU = NORMALE (6 VITE)", "DOWN = NORMAL  (6 LIVES)"), 0xFFFF, 0x0000, 2);
    cl_text_panel(-1, 430, TR("A = MANI     B = PIEDI", "A = HANDS    B = FEET"),  0x8C51, 0x0000, 2);
    for (;;) {
        uint8_t b = bt_get_buttons();
        if (b & CLB_UP)   { G->hints_on = true;  G->lives = LIVES_FACILE;  G->grace = GRACE_FACILE;
                            cl_text_panel(-1, 500, TR("> FACILE  <", "> EASY    <"), 0x07E0, 0x0000, 3); break; }
        if (b & CLB_DOWN) { G->hints_on = false; G->lives = LIVES_NORMALE; G->grace = 0;
                            cl_text_panel(-1, 500, TR("> NORMALE <", "> NORMAL  <"), 0x07E0, 0x0000, 3); break; }
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    vTaskDelay(pdMS_TO_TICKS(800));
    while (bt_get_buttons() & (CLB_UP | CLB_DOWN)) vTaskDelay(pdMS_TO_TICKS(20));
}
#endif // HAVE_HW_JPEG

// ======================================================= task principale (core 1)
static void cliff_task(void *arg)
{
    lcd.clear_fb_black();
#if !HAVE_HW_JPEG
    cl_fatal(TR("NO HW JPEG: SERVE CORE 3.1+", "NO HW JPEG: NEEDS CORE 3.1+"), nullptr);
#else
    // PRIMA il motore (custodisce il puntatore del player), poi lo stato del player
    if (!ch_game_init()) cl_fatal(TR("CLIFF: MEMORIA ESAURITA", "CLIFF: OUT OF MEMORY"), nullptr);
    ClState *st = (ClState *)heap_caps_calloc(1, sizeof(ClState), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!st) st = (ClState *)heap_caps_calloc(1, sizeof(ClState), MALLOC_CAP_SPIRAM);
    if (!st) cl_fatal(TR("CLIFF: MEMORIA ESAURITA", "CLIFF: OUT OF MEMORY"), nullptr);
    ch_game_set_user(st);

    bt_input_begin();
    bt_set_dl_mode(true);                     // input grezzo: COIN e' un tasto di gioco (credito)
    audio_pce_begin();                        // l'AUDIO per primo, poi i buffer video

    cl_text_panel(-1, (LCD_V_RES - 8 * 6) / 2, TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 0x0000, 6);
    if (!sd_mount_ready()) cl_fatal(TR("SD NON LETTA", "SD NOT READ"), TR("CONTROLLA LA MICROSD", "CHECK THE MICROSD"));
    if (!cl_load_all_idx())
        cl_fatal(TR("MANCANO I FILE DI CLIFF HANGER", "CLIFF HANGER FILES ARE MISSING"), TR("COPIA LA CARTELLA cliff SULLA SD", "COPY THE cliff FOLDER TO THE SD"));
    G->voc.ext = ".mjpg";
    G->aoc.ext = ".pcm";

    jpeg_decode_engine_cfg_t eng = { .intr_priority = 0, .timeout_ms = 40 };
    if (jpeg_new_decoder_engine(&eng, &G->jpgd) != ESP_OK) cl_fatal("JPEG ENGINE INIT KO", nullptr);
    jpeg_decode_memory_alloc_cfg_t in_cfg  = { .buffer_direction = JPEG_DEC_ALLOC_INPUT_BUFFER };
    jpeg_decode_memory_alloc_cfg_t out_cfg = { .buffer_direction = JPEG_DEC_ALLOC_OUTPUT_BUFFER };
    size_t in_alloc = 0;
    G->in_buf  = (uint8_t *)jpeg_alloc_decoder_mem(IN_BUF_MAX, &in_cfg, &in_alloc);
    G->out_buf = (uint8_t *)jpeg_alloc_decoder_mem((size_t)CL_W * CL_H_ALLOC * 2, &out_cfg, &G->out_alloc);
    if (!G->in_buf || !G->out_buf) cl_fatal("JPEG MEM ALLOC KO", nullptr);
    G->dcfg.output_format = JPEG_DECODE_OUT_FORMAT_RGB565;
    G->dcfg.rgb_order     = JPEG_DEC_RGB_ELEMENT_ORDER_RGB;
    G->dcfg.conv_std      = JPEG_YUV_RGB_CONV_STD_BT601;
    G->ox = (LCD_H_RES - CL_W) / 2;
    G->oy = (LCD_V_RES - CL_H) / 2;
    G->ready_seq = 0xFFFFFFFFu;
    G->halted = true;

    cl_select_difficulty();
    ch_game_config(G->lives, G->grace, G->hints_on);   // FACILE = anche vite infinite
    lcd.clear_fb_black();

    if (xTaskCreatePinnedToCore(cl_audio_task, "cl_aud", 8192, nullptr, 6, nullptr, 1) != pdPASS ||
        xTaskCreatePinnedToCore(cl_video_task, "cl_vid", 8192, nullptr, 5, nullptr, 0) != pdPASS) {
        char m[48];
        snprintf(m, sizeof(m), "TASK KO  IRAM %uK", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
        cl_fatal(m, nullptr);
    }

    G->clock_us = esp_timer_get_time();
    for (;;) {
        ch_inputs_t in;
        cl_build_inputs(&in);
        int64_t now = esp_timer_get_time();
        // l'orologio della sequenza parte SOLO quando il VIDEO ha aperto il pezzo:
        // finche' e' pendente i tick restano a 0 -> mosse sincronizzate col video
        if (G->clock_pending && G->ready_seq == G->seek_seq) { G->clock_us = now; G->clock_pending = false; }
        uint32_t ticks = G->clock_pending ? 0u : (uint32_t)((now - G->clock_us) / 1000);
        ch_game_tick(ticks, &in);
        vTaskDelay(pdMS_TO_TICKS(15));
    }
#endif
}

extern "C" void cliff_start(void)
{
    if (xTaskCreatePinnedToCore(cliff_task, "cliff", 16384, nullptr, 5, nullptr, 1) != pdPASS)
        cl_fatal(TR("CLIFF: TASK NON CREATO", "CLIFF: TASK NOT CREATED"), nullptr);
}

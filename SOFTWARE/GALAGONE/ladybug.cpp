// ============================================================================
// ladybug.cpp — LADY BUG (Universal 1981) sul CABINATONE, menu GIOCHI ARCADE.
//
// Driver: MAME `src/mame/universal/ladybug.cpp` + `ladybug_video.cpp`, letti
// alla FONTE:
//   GAME( 1981, ladybug, 0, ladybug, ladybug, ladybug_state, empty_init, ROT270,
//         "Universal", "Lady Bug", MACHINE_SUPPORTS_SAVE )
//   Z80 a 4 MHz, NESSUN interrupt periodico: il vblank si LEGGE (IN1 bit 6 e 7)
//   screen.set_raw(9.828 MHz / 2, 312, 8, 248, 262, 32, 224)
//     -> area visibile X 8..247, Y 32..223 = **240x192**, girata ROT270
//     -> 4.914.000 / (312 x 262) = **60,11 Hz**, quadro di **16.635 us**,
//        253,97 cicli di Z80 per riga
//   due SN76489 a 4 MHz (0.5 ciascuno), su $B000 e $C000
//   il gettone di SINISTRA da' un NMI, quello di destra un IRQ
//
// ⭐ Il GUSCIO e' quello di MARIO BROS. (stato in una struct, audio prima del
// framebuffer, accumulatore), con la geometria e la barra del volume di GIGAS:
// l'altro ROT270 con quadro NATIVO ORIZZONTALE e pannello girato, gia'
// confermato sul cabinato. La MACCHINA e' trascritta da MAME e NON dal porting
// SPINNERINO, che aveva:
//   1) il secondo SN76489 su $B001 invece che su $C000: il driver lo mappa
//      da $C000 a $CFFF, quindi su SPINNERINO quel chip era MUTO;
//   2) gli sprite 8x8 scartati («Only 16x16 sprites supported»);
//   3) il vblank come «75% attivo, 25% vblank» di ISTRUZIONI: qui e' riga per
//      riga a cicli veri, righe 224..261 e 0..31 = 70 righe su 262;
//   4) DSW0 = 0x5F, cioe' 5 vite: il default di fabbrica e' 0xDF (3 vite);
//   5) una ROM ritoccata in 33 byte (tolte le scritte «UNIVERSAL», due CALL
//      annullate e il controllo di checksum scavalcato a $57F7): qui la ROM e'
//      quella ORIGINALE del set, con la sua checksum che torna;
//   6) la tavolozza dal convertitore con i pesi fissi: qui la rete di MAME;
//   7) il carattere col pen 0 disegnato col SUO colore: nel driver il pen 0 e'
//      trasparente e sotto c'e' il pen 0 della tavolozza (`bitmap.fill(0)`).
//
// ⛔⛔⛔ NESSUNO STATO GLOBALE: tutto sta in `LbStato`, allocata quando il gioco
// parte ([[feedback_pce_lento_globali_soglia_vram]]).
// ============================================================================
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
  #define LB_HAS_PPA 1
#else
  #define LB_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "audio_pce.h"
#include "sd_rom.h"
#include "font8x8.h"
#include "ladybug.h"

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
// Il quadro NATIVO e' 240x192, ORIZZONTALE come lo rende MAME prima della
// ROT270. ⭐ Il buffer resta cosi' e a girarlo ci pensa il PANNELLO motorizzato
// (`verticale = true` nel menu): la corrispondenza gia' MISURATA su questa
// console e' «MAME ROT270 con buffer nativo orizzontale -> PPA 0» (GIGAS,
// TERRA CRESTA, 1943, RAIDEN), e il verso si prende ancorandosi a loro
// ([[phoenix_galaxian_cabinatone_port]]), non ragionandoci.
// ⛔ La geometria NON si copia da Gigas (256x224): il giocatore vede il tubo 3:4
// con **192** campioni in larghezza e **240** in altezza, cioe' pixel NON
// quadri (192/240 = 0,8 contro 0,75). Scale a sedicesimi:
//   X nativa 240 x 52/16 = 780  (sul pannello: in orizzontale)
//   Y nativa 192 x 49/16 = 588  (sul pannello: in verticale)
// -> il giocatore vede 588 x 780 = 0,7538: il 3:4 con lo scarto dello 0,5%.
#define LB_W   240
#define LB_H   192
#define GW     780
#define GH     588
#define LB_OX  ((LCD_H_RES - GW) / 2)   // 122
#define LB_OY  ((LCD_V_RES - GH) / 2)   // 6

// Il raster: 312 punti a 4,914 MHz per riga, 262 righe, visibile X 8, Y 32.
#define LB_X0          8
#define LB_Y0          32
#define LB_RIGHE       262
#define LB_VB_INIZIO   224              // vblank: righe 224..261 e 0..31
// 1.000.000 x 312 x 262 / 4.914.000 = 16.634,9 us
#define FRAME_US       16635
// cicli di Z80 per riga = 4.000.000 x 312 / 4.914.000 = 253,97: si danno a
// frazione esatta, col resto portato alla riga dopo.
#define LB_CPU_NUM     (4000000ull * 312ull)
#define LB_CPU_DEN     4914000ull

// DIP di fabbrica, dai PORT_DIPNAME di `INPUT_PORTS_START( ladybug )`:
//   DSW0: Easy 0x03 | 10 lettere 0x04 | Rack Test OFF 0x08 | Freeze OFF 0x10 |
//         Upright 0x00 | Free Play NO 0x40 | 3 vite 0x80          -> 0xDF
//   DSW1: Coin A 1C/1C 0xF0 | Coin B 1C/1C 0x0F                    -> 0xFF
#define LB_DSW0 0xDF
#define LB_DSW1 0xFF

// La RAM emulata in un blocco solo:
//   +0x0000  6000-6FFF  RAM di lavoro
//   +0x1000  7000-73FF  sprite (il driver la mappa in SOLA scrittura)
//   +0x1400  D000-D7FF  videoram (0x000..0x3FF codici, 0x400..0x7FF attributi)
#define LB_MEM_SPR    0x1000
#define LB_MEM_BG     0x1400
#define LB_MEM_SIZE   0x1C00

// I dati dalla SD (romconv_ladybug.py)
#define LB_ROM_SIZE   0x6000
#define LB_CHR_SIZE   (512 * 8 * 2)
#define LB_S16_SIZE   (128 * 16 * 4)
#define LB_S8_SIZE    (512 * 8 * 2)
#define LB_PAL_SIZE   (96 * 2)

// ---------------------------------------------------------------- audio: costanti
#define AUD_RATE     PCE_SAMPLERATE          // 32 kHz
#define AUD_CHUNK    64
#define LB_SN_CLOCK  4000000                 // 4 MHz, dal machine_config
#ifndef LB_GAIN
#define LB_GAIN      1                       // moltiplicatore finale (vedi il banco)
#endif
#define LB_SNQ       512                     // coda Z80 -> task audio

// Aggancio per il banco offline: vuoto nel firmware (zero byte, zero cicli).
#ifndef LB_SPIA_SN
#define LB_SPIA_SN(c, v) do { } while (0)
#endif

#include "sn76496_mame.h"

// ⛔⛔⛔ TUTTO lo stato del gioco (vedi la testata).
struct LbStato {
    Z80       cpu;
    uint8_t  *memory;
    uint8_t  *rom;              // 24 KB   PSRAM
    uint16_t *chr;              //  8 KB   RAM interna (letto per ogni pixel)
    uint32_t *s16;              //  8 KB   RAM interna
    uint16_t *s8;               //  8 KB   RAM interna
    uint16_t *pal;              // 192 B   RAM interna
    uint16_t *fb, *gamebuf;
    size_t    fb_sz, gb_sz;

    uint8_t   flip;             // LS259 uscita 0 ($A000)
    uint8_t   vblank;           // lo legge il gioco (IN1 bit 6 e 7)
    bool      coin_prec;
    uint64_t  cyc_frac;         // resto dei cicli fra una riga e l'altra
    int       run_resto;

    // contatori per il banco
    uint32_t  n_nmi, n_flip, n_sn[2];

    // la barra del volume si ridisegna solo quando cambia: l'ultimo valore
    // disegnato (Gigas lo tiene in una `static`: qui sta nello stato, cosi'
    // non costa globali)
    int       vol_ultimo;

#if LB_HAS_PPA
    ppa_client_handle_t ppa;
    bool      ppa_ok;
#endif
    bool      ppa_direct;
    void     *panel_fb;

    // --- audio: vive sul task AUDIO (core 0) ---
    SnChip    sn[2];
    uint16_t  q[LB_SNQ];        // (chip << 8) | byte
    volatile uint32_t q_testa, q_coda;
    bool      audio_ok;
    int16_t  *aud_out;
};
static LbStato *ls = nullptr;

#define cpu        (ls->cpu)
#define memory     (ls->memory)
#define fb         (ls->fb)
#define gamebuf    (ls->gamebuf)
#define fb_sz      (ls->fb_sz)
#define gb_sz      (ls->gb_sz)
#if LB_HAS_PPA
#define ppa        (ls->ppa)
#define ppa_ok     (ls->ppa_ok)
#endif
#define ppa_direct (ls->ppa_direct)
#define panel_fb   (ls->panel_fb)
#define audio_ok   (ls->audio_ok)

// Alloca e azzera lo stato. La usano il task E il banco offline.
static bool lb_stato_nuovo(void)
{
    ls = (LbStato *)heap_caps_calloc(1, sizeof(LbStato), MALLOC_CAP_INTERNAL);
    if (!ls) ls = (LbStato *)heap_caps_calloc(1, sizeof(LbStato), MALLOC_CAP_SPIRAM);
    if (!ls) return false;
    sn_init(&ls->sn[0], LB_SN_CLOCK, AUD_RATE, false);   // SN76489
    sn_init(&ls->sn[1], LB_SN_CLOCK, AUD_RATE, false);
    ls->vol_ultimo = -2;
    return true;
}

// ---------------------------------------------------------------- bus Z80
static void lb_sn_metti(int chip, uint8_t v)
{
    const uint32_t t = ls->q_testa;
    if (t - ls->q_coda >= LB_SNQ) return;      // piena: non succede (vedi il banco)
    ls->q[t % LB_SNQ] = (uint16_t)((chip << 8) | v);
    // ⚠️ Il dato PRIMA dell'indice, anche per l'altro core: senza la barriera
    // il RISC-V puo' rendere visibile l'indice prima del byte.
    __sync_synchronize();
    ls->q_testa = t + 1;
    ls->n_sn[chip]++;
    LB_SPIA_SN(chip, v);
}

// I comandi del giocatore 1 (CONTP1), ATTIVI BASSI:
//   01 sinistra, 02 giu', 04 destra, 08 su, 10 non usato (alto)
static uint8_t lb_contp1(void)
{
    const uint8_t k = bt_get_buttons();
    uint8_t v = 0x1F;
    if (k & B_LEFT)  v &= ~0x01;
    if (k & B_DOWN)  v &= ~0x02;
    if (k & B_RIGHT) v &= ~0x04;
    if (k & B_UP)    v &= ~0x08;
    return v;
}

// ---- `ladybug_state::ladybug_map` -----------------------------------------
// Non mappato = 0x00 (la mappa non dichiara `unmap_value_high`).
static uint8_t lb_rd(uint16_t a)
{
    if (a < 0x6000) return ls->rom[a];
    if (a < 0x7000) return memory[a - 0x6000];
    if (a == 0x9000) {                      // IN0
        // 1F = CONTP1, 20 START1, 40 START2, 80 TILT (attivi bassi)
        uint8_t v = (uint8_t)(0xE0 | lb_contp1());
        if (bt_get_buttons() & B_START) v &= ~0x20;
        return v;
    }
    if (a == 0x9001) {                      // IN1
        // 1F = CONTP2, che col mobile UPRIGHT (DSW0 bit 5 = 0) e' CONTP1;
        // 20 non collegato (alto); 40 vblank ATTIVO BASSO; 80 vblank ATTIVO ALTO
        uint8_t v = (uint8_t)(0x20 | lb_contp1());
        v |= ls->vblank ? 0x80 : 0x40;
        return v;
    }
    if (a == 0x9002) return LB_DSW0;
    if (a == 0x9003) return LB_DSW1;
    if (a >= 0xD000 && a < 0xD800) return memory[LB_MEM_BG + (a - 0xD000)];
    if (a == 0xE000) return 0xFF;           // IN2, non usato
    return 0x00;
}

static void lb_wr(uint16_t a, uint8_t v)
{
    if (a >= 0x6000 && a < 0x7000) { memory[a - 0x6000] = v; return; }
    if (a >= 0x7000 && a < 0x7400) { memory[LB_MEM_SPR + (a - 0x7000)] = v; return; }
    if (a >= 0xA000 && a < 0xA008) {        // LS259: il dato e' d0, l'uscita 0 e' il flip
        if ((a & 7) == 0) { if ((v & 1) != ls->flip) ls->n_flip++; ls->flip = v & 1; }
        return;
    }
    if (a >= 0xB000 && a < 0xC000) { lb_sn_metti(0, v); return; }
    if (a >= 0xC000 && a < 0xD000) { lb_sn_metti(1, v); return; }
    if (a >= 0xD000 && a < 0xD800) { memory[LB_MEM_BG + (a - 0xD000)] = v; return; }
}

static uint8_t lb_in(uint16_t p)  { (void)p; return 0xFF; }
static void    lb_out(uint16_t p, uint8_t v) { (void)p; (void)v; }

static const Z80Bus LB_BUS = { lb_rd, lb_wr, lb_in, lb_out, lb_rd };

// ---------------------------------------------------------------- esecuzione
// ⭐ Nessun interrupt periodico: il gioco INTERROGA il vblank, quindi quello che
// conta e' che il bit cambi alla riga giusta. Si esegue RIGA PER RIGA, a cicli
// veri, cominciando dalla riga 224 (inizio del vblank): il disegno che segue
// vede lo stato che vede lo `screen_update` di MAME.
// Il gettone: `coin1_inserted` alza l'NMI alla pressione e lo abbassa al
// rilascio; l'NMI del Z80 scatta sul FRONTE, quindi uno per pressione.
static void lb_run_frame(void)
{
    const bool coin = (bt_get_buttons() & B_COIN) != 0;
    if (coin && !ls->coin_prec) { IntZ80(&cpu, INT_NMI); ls->n_nmi++; }
    ls->coin_prec = coin;

    int riga = LB_VB_INIZIO;
    for (int n = 0; n < LB_RIGHE; n++) {
        ls->vblank = (riga >= LB_VB_INIZIO || riga < LB_Y0) ? 1 : 0;
        ls->cyc_frac += LB_CPU_NUM;
        const int c = (int)(ls->cyc_frac / LB_CPU_DEN);
        ls->cyc_frac -= (uint64_t)c * LB_CPU_DEN;
        ls->run_resto = ExecZ80(&cpu, c + ls->run_resto);
        if (++riga >= LB_RIGHE) riga = 0;
    }
}

// ---------------------------------------------------------------- disegno
// `screen_update_ladybug()` + `ladybug_video_device::draw()`, in coordinate
// VISIBILI (px 0..239 = raster 8..247, py 0..191 = raster 32..223):
//   · bitmap.fill(0): il pen 0 della tavolozza;
//   · tilemap 32x32 (TILEMAP_SCAN_ROWS), pen 0 TRASPARENTE, scroll X per riga
//     preso da bg_ram[((riga & 3) << 5) | (riga >> 2)];
//   · gli sprite.
// ⛔ Il flip (LS259 uscita 0) resta NON applicato: col mobile upright il gioco
// non lo accende mai (misurato dal banco: 0 scritture che lo cambiano).
static void lb_draw_bg(void)
{
    const uint8_t *bg = memory + LB_MEM_BG;
    const uint16_t fondo = ls->pal[0];
    for (int i = 0; i < LB_W * LB_H; i++) fb[i] = fondo;
    for (int py = 0; py < LB_H; py++) {
        const int y = py + LB_Y0;
        const int trow = y >> 3, ty = y & 7;
        const int scroll = bg[((trow & 3) << 5) | (trow >> 2)];
        uint16_t *riga = fb + (size_t)py * LB_W;
        for (int px = 0; px < LB_W; px++) {
            const int tx = (px + LB_X0 + scroll) & 255;
            const int idx = trow * 32 + (tx >> 3);
            const uint8_t attr = bg[0x400 + idx];
            const int code = bg[idx] + (((attr >> 3) & 1) << 8);
            const int pen = (ls->chr[code * 8 + ty] >> (2 * (tx & 7))) & 3;
            if (pen) riga[px] = ls->pal[(attr & 7) * 4 + pen];
        }
    }
}

// ladybug_video_device::draw_sprites(), trascritta: blocchi da 0x40 byte dal
// 0x380 in giu' fino a 0x80; in ogni blocco si contano le voci col primo byte
// non nullo e le si disegna dall'ULTIMA alla prima.
//   abccdddd eeeeeeee fffghhhh iiiiiiii
//   a acceso · b 16x16 · cc flip · dddd y fine · e codice · g banco · h colore · i x
static void lb_draw_sprite(int code, int color, bool fx, bool fy, int x, int y, bool big)
{
    const int n = big ? 16 : 8;
    const uint16_t *pal = ls->pal + 32 + color * 4;
    for (int yy = 0; yy < n; yy++) {
        const int py = y - LB_Y0 + yy;
        if (py < 0 || py >= LB_H) continue;
        const int ry = fy ? n - 1 - yy : yy;
        const uint32_t bits = big ? ls->s16[code * 16 + ry] : ls->s8[code * 8 + ry];
        uint16_t *riga = fb + (size_t)py * LB_W;
        for (int xx = 0; xx < n; xx++) {
            const int px = x - LB_X0 + xx;
            if (px < 0 || px >= LB_W) continue;
            const int rx = fx ? n - 1 - xx : xx;
            const int pen = (bits >> (2 * rx)) & 3;
            if (pen) riga[px] = pal[pen];
        }
    }
}

static void lb_draw_sprites(void)
{
    const uint8_t *spr = memory + LB_MEM_SPR;
    for (int offs = 0x400 - (0x40 << 1); (0x40 << 1) <= offs; offs -= 0x40) {
        int i = 0;
        while ((0x40 > i) && spr[offs + i]) i += 4;
        while (0 < i) {
            i -= 4;
            const uint8_t b0 = spr[offs + i];
            if (!(b0 & 0x80)) continue;
            const bool big   = (b0 & 0x40) != 0;
            const bool xflip = (b0 & 0x20) != 0;
            const bool yflip = (b0 & 0x10) != 0;
            const int code  = spr[offs + i + 1] | (((spr[offs + i + 2] >> 4) & 1) << 8);
            const int color = spr[offs + i + 2] & 0x0F;
            const int xpos  = spr[offs + i + 3];
            const int ypos  = (offs >> 2) | (b0 & 0x0F);
            if (big) lb_draw_sprite(code >> 2, color, xflip, yflip, xpos, ypos - 8, true);
            else     lb_draw_sprite(code,      color, xflip, yflip, xpos, ypos,     false);
        }
    }
}

static void lb_render(void)
{
    lb_draw_bg();
    lb_draw_sprites();
}

// ---------------------------------------------------------------- barra
// Trascritta da GIGAS (stessa situazione: ROT270, buffer orizzontale, PPA 0,
// pannello girato): nella banda nera a destra, in pixel di PANNELLO, ridisegnata
// solo quando cambia ([[feedback_barra_volume_player_autonomi]]). 1024 - 16 - 24
// = 984 sta fuori dal gioco, che finisce a 122 + 780 = 902.
static void lb_vol_bar_pannello(void)
{
    const bool acceso = bt_vol_mode();
    const int  fill   = acceso ? bt_vol_pct() : -1;
    if (fill == ls->vol_ultimo) return;
    ls->vol_ultimo = fill;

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

// ---------------------------------------------------------------- scala/blit
static void lb_scale(void)
{
#if LB_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};      // ⚠️ SEMPRE azzerata
        op.in.buffer          = fb;
        op.in.pic_w           = LB_W;  op.in.pic_h   = LB_H;
        op.in.block_w         = LB_W;  op.in.block_h = LB_H;
        op.in.block_offset_x  = 0;     op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? LB_OX : 0;
        op.out.block_offset_y = direct ? LB_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = PPA_SRM_ROTATION_ANGLE_0;   // ROT270 -> PPA 0 (vedi geometria)
        // ⭐ Con rotazione 0 gli assi NON si scambiano ([[ppa_srm_ordine_operazioni]]).
        op.scale_x            = (float)GW / (float)LB_W;    // 780/240 = 52/16
        op.scale_y            = (float)GH / (float)LB_H;    // 588/192 = 49/16
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) { ppa_direct = direct; return; }
        ppa_ok = false;
    }
#endif
    // Ripiego software: stessa geometria (nessuna rotazione), stesse scale.
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)LB_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)LB_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)y * ystep) >> 16) * LB_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void lb_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(LB_OX, LB_OY, LB_OX + GW, LB_OY + GH, gamebuf);
}

// ============================================================ audio
// I due chip girano sul TASK AUDIO: a ogni blocco si applicano le scritture
// arrivate dal Z80, poi si producono i campioni (0.5 + 0.5 come nel
// machine_config). Il ritmo lo da' la write bloccante dell'I2S.
static void lb_audio_block(void)
{
    while (ls->q_coda != ls->q_testa) {
        __sync_synchronize();                  // l'indice letto PRIMA del dato
        const uint16_t e = ls->q[ls->q_coda % LB_SNQ];
        sn_write(&ls->sn[e >> 8], (uint8_t)e);
        ls->q_coda = ls->q_coda + 1;
    }
    for (int i = 0; i < AUD_CHUNK; i++) {
        int32_t v = ((sn_campione(&ls->sn[0]) + sn_campione(&ls->sn[1])) / 2) * LB_GAIN;
        if (v >  32767) v =  32767;
        if (v < -32768) v = -32768;
        ls->aud_out[i * 2] = ls->aud_out[i * 2 + 1] = (int16_t)v;   // scheda MONO
    }
    audio_pce_write(ls->aud_out, AUD_CHUNK);
}

static void lb_audio_init(void)
{
    // ⛔⛔⛔ L'audio PRIMA del framebuffer ([[feedback_audio_muto_e_ram_interna]]).
    audio_pce_begin();
    ls->aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!ls->aud_out) ls->aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_SPIRAM);
    audio_ok = (ls->aud_out != nullptr);
}

static void lb_audio_task(void *arg) { (void)arg; for (;;) lb_audio_block(); }

// ---------------------------------------------------------------- caricamento
static bool lb_load_all(char *err, size_t errlen)
{
    struct F { const char *p; size_t n; bool calda; };
    static const F FILES[] = {
        { "/sdcard/ladybug/rom.bin", LB_ROM_SIZE, false },
        { "/sdcard/ladybug/chr.bin", LB_CHR_SIZE, true  },
        { "/sdcard/ladybug/s16.bin", LB_S16_SIZE, true  },
        { "/sdcard/ladybug/s8.bin",  LB_S8_SIZE,  true  },
        { "/sdcard/ladybug/pal.bin", LB_PAL_SIZE, true  },
    };
    void *dst[5] = { nullptr };

    if (!sd_mount_ready()) { snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED")); return false; }

    for (int i = 0; i < 5; i++) {
        // ⭐ Caratteri, sprite e tavolozza sono CALDI e piccoli: RAM INTERNA.
        // La ROM (24 KB) in PSRAM ([[feedback_ottimizzare_contando_accessi]]).
        dst[i] = heap_caps_malloc(FILES[i].n, FILES[i].calda ? MALLOC_CAP_INTERNAL : MALLOC_CAP_SPIRAM);
        if (!dst[i]) dst[i] = heap_caps_malloc(FILES[i].n, MALLOC_CAP_SPIRAM);
        if (!dst[i]) { snprintf(err, errlen, TR("MEMORIA ESAURITA (%s)", "OUT OF MEMORY (%s)"), FILES[i].p); return false; }
        if (sd_read_exact(FILES[i].p, dst[i], FILES[i].n) != FILES[i].n) {
            snprintf(err, errlen, TR("MANCA/ERRATO %s", "MISSING/BAD %s"), FILES[i].p);
            return false;
        }
    }
    ls->rom = (uint8_t *)dst[0];
    ls->chr = (uint16_t *)dst[1];
    ls->s16 = (uint32_t *)dst[2];
    ls->s8  = (uint16_t *)dst[3];
    ls->pal = (uint16_t *)dst[4];
    return true;
}

// ---------------------------------------------------------------- messaggi
static void lb_text_direct(int x, int y, const char *s, uint16_t fg, int SCALA);

static void lb_fatal(const char *msg)
{
    lcd.clear_fb_black();
    for (int k = 0; k < 3; k++) {
        lb_text_direct(40, 240, "LADY BUG", 0xFFE0, 5);
        lb_text_direct(40, 320, msg, 0xF800, 3);
        lb_text_direct(40, 380, TR("START torna al menu", "START back to menu"), 0x8C51, 2);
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
//     LbStato (coda 1 KB compresa)    ~1.400
//     memory[] (RAM emulata)           7.168
//     aud_out                            256
//     chr + s16 + s8 + tavolozza      24.768   <- i buffer caldi da SD
//     fb (240x192x2)                  92.160   <- con ripiego in PSRAM
//     ------------------------------------------
//                                    146.232 byte su ~305.000
// La ROM (24 KB) in PSRAM.
static void lb_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };

    if (!lb_stato_nuovo()) esp_restart();
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)LB_W * LB_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();
    // scritta di sistema: centrata sul PANNELLO, scala 6, come in tutti i giochi
    lb_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                   TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    memory = (uint8_t *)heap_caps_calloc(1, LB_MEM_SIZE, MALLOC_CAP_INTERNAL);
    if (!memory) lb_fatal(TR("RAM INTERNA ESAURITA", "INTERNAL RAM FULL"));

    if (!lb_load_all(err, sizeof(err))) lb_fatal(err);

#if LB_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    z80_bus_set(&LB_BUS);
    ResetZ80(&cpu);
    cpu.IAutoReset = 1;
    cpu.TrapBadOps = 0;

    bt_input_begin();

    lb_audio_init();
    if (audio_ok) {
        // ⚠️ La create si CONTROLLA ([[feedback_stack_task_prenotato_per_primo]]).
        if (xTaskCreatePinnedToCore(lb_audio_task, "lb_audio", 4096,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            audio_ok = false;
    }

    fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    if (!fb || !gamebuf) lb_fatal(TR("MEMORIA VIDEO ESAURITA", "OUT OF VIDEO MEMORY"));
    memset(fb, 0, fb_sz); memset(gamebuf, 0, gb_sz);

    lcd.clear_fb_black();
    // ⭐ Se l'audio non e' partito, lo si DICE (una riga rossa per 3 s) invece
    // di restare muti senza una ragione ([[feedback_audio_muto_e_ram_interna]]).
    if (!audio_ok) {
        char m[64];
        snprintf(m, sizeof m, "AUDIO KO INT %uK MAX %uK",
                 (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                 (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
        lb_text_direct(40, 40, m, 0xF800, 3);
        vTaskDelay(pdMS_TO_TICKS(3000));
        lcd.clear_fb_black();
    }

    uint32_t fcount = 0;
    int64_t start_held_since = 0;
    // ⭐⭐ L'ACCUMULATORE: emulazione a tempo VERO ([[feedback_multi_step_emulation]]).
    int64_t emul_acc = 0;
    int64_t t_prec = esp_timer_get_time();

    for (;;) {
        const int64_t t0 = esp_timer_get_time();
        int64_t dt = t0 - t_prec;
        t_prec = t0;
        if (dt > 500000) dt = FRAME_US;
        emul_acc += dt;
        int passi = (int)(emul_acc / FRAME_US);
        emul_acc -= (int64_t)passi * FRAME_US;
        if (passi < 1) passi = 1;
        if (passi > 6) passi = 6;
        for (int p = 0; p < passi; p++) lb_run_frame();

        lb_render();
        lb_scale();
        lb_flush();
        if (ppa_direct) lb_vol_bar_pannello();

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

void ladybug_start(void)
{
    xTaskCreatePinnedToCore(lb_task, "ladybug", 16384, nullptr, 5, nullptr, 1);
}

// ---------------------------------------------------------------- testo
static void lb_text_direct(int x, int y, const char *s, uint16_t fg, int SCALA)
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

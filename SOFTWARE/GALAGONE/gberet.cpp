// ============================================================================
// gberet.cpp — GREEN BERET (Konami 1985) sul CABINATONE, menu GIOCHI ARCADE.
//
// Driver: MAME `src/mame/konami/gberet.cpp` + `k005849.cpp`, letti alla FONTE:
//   GAME( 1985, gberet, 0, gberet, gberet, gberet_state, empty_init, ROT0,
//         "Konami", "Green Beret", MACHINE_SUPPORTS_SAVE )
//   Z80 a 18,432 MHz / 6 = 3,072 MHz
//   screen.set_raw(18.432 MHz / 3, 384, 0, 256, 264, 16, 240)
//     -> area visibile X 0..255, Y 16..239 = **256x224**, ROT0 (ORIZZONTALE)
//     -> 6.144.000 / (384 x 264) = **60,606 Hz**, quadro di **16.500 us**,
//        **50.688 cicli** di Z80 (192 per riga)
//   SN76489A a 18,432 MHz / 12 = 1,536 MHz
//   Konami 005849: tilemap 64x32 con scroll PER RIGA, sprite, e gli interrupt:
//     NMI 8 volte per quadro (righe 16, 48, ... 240), IRQ e FIRQ al vblank
//     (riga 240; il FIRQ un quadro si' e uno no), IRQ e FIRQ uniti sulla linea
//     IRQ0 del Z80. Tutti e tre restano ALTI finche' il gioco non spegne il loro
//     bit nel registro 4 (`ctrl_w`: si cancellano sul fronte di discesa).
//
// ⭐ Il GUSCIO (SD, PPA a 0 gradi, 784x588, accumulatore, stato in una struct,
// audio prima del framebuffer) e' quello di MARIO BROS., l'altro 256x224
// orizzontale di questo menu, gia' confermato sul cabinato. La MACCHINA e'
// trascritta da MAME e NON dal porting SPINNERINO, che aveva:
//   1) l'NMI consegnato «se IFF1» a intervalli di ISTRUZIONI, senza la linea
//      che resta alta finche' il gioco non la cancella: qui la linea c'e', e
//      scatta sul FRONTE come sul Z80 vero;
//   2) IRQ e FIRQ lanciati una volta e buttati se il Z80 aveva gli interrupt
//      chiusi: qui sono di LIVELLO ([[feedback_irq_di_livello_non_si_scarta]]);
//   3) il passaggio dei tile «davanti» trasparente sul pen 0 e sul colore nero:
//      il driver (`configure_groups(gfx(0), 0x10)`) rende trasparente il pen
//      la cui voce di tabella vale 0x10, e gli sprite (`transpen_mask(..., 0)`)
//      quello la cui voce vale 0 — lo calcola `romconv_gberet.py` in msk.bin;
//   4) la «persistenza» degli sprite per 1 quadro contro lo sfarfallio: non
//      esiste nell'hardware e qui non c'e'; se il gioco li alterna lo si vede
//      come in MAME;
//   5) il quadro largo 240: qui e' 256 come nel driver, e le due colonne da 8
//      ai lati le mette NERE il gioco stesso (registro 3, bit 7);
//   6) la sintesi approssimata dell'SN76489 tarata per 24 kHz: qui il chip e'
//      quello di MAME (`sn76496_mame.h`), col SUO clock.
//
// ⛔⛔⛔ NESSUNO STATO GLOBALE: tutto sta in `GbStato`, allocata quando il gioco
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
  #define GB_HAS_PPA 1
#else
  #define GB_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "audio_pce.h"
#include "sd_rom.h"
#include "font8x8.h"
#include "gberet.h"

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
// ⭐ Quadro ORIZZONTALE 256x224, monitor DRITTO, come MARIO BROS.: il buffer esce
// nel verso di MAME, quindi PPA a 0 gradi — lo stesso angolo che su Mario e su
// Moon Patrol e' confermato sul cabinato ([[phoenix_galaxian_cabinatone_port]]:
// il verso si decide ancorandosi a un gioco che gira). Stesso quadro nativo di
// Mario, quindi stesse scale: 256 x 49/16 = 784, 224 x 42/16 = 588 -> 4:3 ESATTO.
#define GB_W   256
#define GB_H   224
#define GW     784
#define GH     588
#define GB_OX  ((LCD_H_RES - GW) / 2)
#define GB_OY  ((LCD_V_RES - GH) / 2)

// 1.000.000 x 384 x 264 / 6.144.000 = 16.500 us esatti; 50.688 cicli di Z80.
#define FRAME_US       16500
#define GB_CYC_RIGA    192          // 384 punti a 6,144 MHz = 192 cicli a 3,072 MHz
#define GB_RIGHE       264

// La prima riga visibile del raster (set_raw: vbend 16).
#define GB_Y0  16

// DIP di fabbrica, dai PORT_DIPNAME di `INPUT_PORTS_START( gberet )`:
//   DSW1 ($F600) coinage 1C/1C e 1C/1C          -> 0xFF
//   DSW2 ($F200) 3 vite 0x02 | upright 0x00 | bonus 50k/100k 0x08 |
//                normale 0x40 | suoni demo ON 0x00  -> 0x4A
//   DSW3 ($F400) flip OFF 0x01 | comandi singoli 0x02 | 0x04 | 0x08 -> 0x0F
//                (i bit alti non sono definiti nel driver: leggono 0)
#define GB_DSW1 0xFF
#define GB_DSW2 0x4A
#define GB_DSW3 0x0F

// La RAM emulata in un blocco solo, con gli indirizzi del gioco meno 0xC000:
//   +0x0000  C000-C7FF  colorram (attributi dei tile)
//   +0x0800  C800-CFFF  videoram (codici dei tile)
//   +0x1000  D000-D0FF  spriteram2
//   +0x1100  D100-D1FF  spriteram
//   +0x1200  D200-DFFF  RAM di lavoro
#define GB_MEM_CRAM   0x0000
#define GB_MEM_VRAM   0x0800
#define GB_MEM_SPR2   0x1000
#define GB_MEM_SPR    0x1100
#define GB_MEM_SIZE   0x2000

// I dati dalla SD (romconv_gberet.py)
#define GB_ROM_SIZE   0xC000
#define GB_TIL_SIZE   (512 * 8 * 4)
#define GB_SPR_SIZE   (512 * 16 * 8)
#define GB_PAL_SIZE   (512 * 2)
#define GB_MSK_SIZE   (32 * 2)

// ---------------------------------------------------------------- audio: costanti
#define AUD_RATE     PCE_SAMPLERATE          // 32 kHz
#define AUD_CHUNK    64
#define GB_SN_CLOCK  1536000                 // 18,432 MHz / 12, dal machine_config
#ifndef GB_GAIN
#define GB_GAIN      1                       // moltiplicatore sul chip (vedi il banco)
#endif
// La coda delle scritture al chip: il Z80 (core 1) le mette, il task audio
// (core 0) le applica all'inizio di ogni blocco. Una sola scrittrice e una sola
// lettrice: niente lock, solo gli indici `volatile`.
#define GB_SNQ       512

// Aggancio per il banco offline: vuoto nel firmware (zero byte, zero cicli).
#ifndef GB_SPIA_SN
#define GB_SPIA_SN(v) do { } while (0)
#endif

#include "sn76496_mame.h"

// ⛔⛔⛔ TUTTO lo stato del gioco (vedi la testata).
struct GbStato {
    Z80       cpu;
    uint8_t  *memory;
    uint8_t  *rom;              // 48 KB   PSRAM
    uint32_t *til;              // 16 KB   RAM interna (letto per ogni pixel)
    uint32_t *spr;              // 64 KB   PSRAM (letto solo dove c'e' uno sprite)
    uint16_t *pal;              //  1 KB   RAM interna
    uint16_t  msk[32];          // pen trasparenti: 0..15 tile davanti, 16..31 sprite
    uint16_t *fb, *gamebuf;
    size_t    fb_sz, gb_sz;

    // Konami 005849
    uint8_t   scroll[64];
    uint8_t   ctrl[8];
    uint8_t   flip;
    uint8_t   irq, firq, nmi;   // le tre linee (di LIVELLO)
    uint32_t  quadro;           // frame_number dello schermo (parita' del FIRQ)
    uint8_t   latch;            // $F200: il byte per l'SN

    // contatori per il banco
    uint32_t  n_nmi, n_irq, n_firq, n_flip, n_sn;

#if GB_HAS_PPA
    ppa_client_handle_t ppa;
    bool      ppa_ok;
#endif
    bool      ppa_direct;
    void     *panel_fb;

    // --- audio: vive sul task AUDIO (core 0) ---
    SnChip    sn;
    uint8_t   q[GB_SNQ];
    volatile uint32_t q_testa, q_coda;
    bool      audio_ok;
    int16_t  *aud_out;
    int       run_resto;
};
static GbStato *gs = nullptr;

#define cpu        (gs->cpu)
#define memory     (gs->memory)
#define fb         (gs->fb)
#define gamebuf    (gs->gamebuf)
#define fb_sz      (gs->fb_sz)
#define gb_sz      (gs->gb_sz)
#if GB_HAS_PPA
#define ppa        (gs->ppa)
#define ppa_ok     (gs->ppa_ok)
#endif
#define ppa_direct (gs->ppa_direct)
#define panel_fb   (gs->panel_fb)
#define audio_ok   (gs->audio_ok)

// Alloca e azzera lo stato. La usano il task E il banco offline.
static bool gb_stato_nuovo(void)
{
    gs = (GbStato *)heap_caps_calloc(1, sizeof(GbStato), MALLOC_CAP_INTERNAL);
    if (!gs) gs = (GbStato *)heap_caps_calloc(1, sizeof(GbStato), MALLOC_CAP_SPIRAM);
    if (!gs) return false;
    sn_init(&gs->sn, GB_SN_CLOCK, AUD_RATE, true);    // SN76489A
    return true;
}

// ---------------------------------------------------------------- bus Z80
// La linea IRQ0 = IRQ || FIRQ (`input_merger_any_high`), di LIVELLO: si TIENE
// alta finche' il gioco non spegne i bit del registro 4. Il core di Marat la
// serve subito se IFF1, altrimenti alla prima EI (IRequest).
static void gb_irq_aggiorna(void)
{
    if (gs->irq || gs->firq) {
        cpu.IRequest = INT_RST38;
        if (cpu.IFF & IFF_1) IntZ80(&cpu, INT_RST38);
    } else {
        cpu.IRequest = INT_NONE;
    }
}

// k005849_device::ctrl_w(), trascritta: il registro 4 CANCELLA le linee sul
// fronte di discesa dei suoi bit, e il bit 3 e' il flip dello schermo.
static void gb_ctrl_w(int off, uint8_t v)
{
    off &= 7;
    if (off == 4) {
        const uint8_t giu = (uint8_t)(~v & gs->ctrl[4]);
        if (giu & 0x02) gs->irq  = 0;
        if (giu & 0x04) gs->firq = 0;
        if (giu & 0x01) gs->nmi  = 0;
        if ((v ^ gs->ctrl[4]) & 0x08) { gs->flip = (v >> 3) & 1; gs->n_flip++; }
        gs->ctrl[4] = v;
        // ⛔ Qui siamo DENTRO un'istruzione (una scrittura sul bus): niente
        // IntZ80, si aggiorna solo la richiesta pendente. Da qui la linea puo'
        // solo scendere; se resta alta la ripropone il giro di `gb_run_frame`.
        cpu.IRequest = (gs->irq || gs->firq) ? INT_RST38 : INT_NONE;
        return;
    }
    gs->ctrl[off] = v;
}

static void gb_sn_metti(uint8_t v)
{
    const uint32_t t = gs->q_testa;
    if (t - gs->q_coda >= GB_SNQ) return;      // piena: non succede (vedi il banco)
    gs->q[t % GB_SNQ] = v;
    // ⚠️ Il dato PRIMA dell'indice, anche per l'altro core: senza la barriera
    // il RISC-V puo' rendere visibile l'indice prima del byte.
    __sync_synchronize();
    gs->q_testa = t + 1;
    gs->n_sn++;
    GB_SPIA_SN(v);
}

// ---- `gberet_state::prg_map` ----------------------------------------------
// Non mappato = 0x00 (la mappa non dichiara `unmap_value_high`).
static uint8_t gb_rd(uint16_t a)
{
    if (a < 0xC000) return gs->rom[a];
    if (a < 0xE000) return memory[a - 0xC000];
    if (a < 0xE040) return gs->scroll[a & 0x3F];              // scroll_r
    if (a == 0xF200) return GB_DSW2;
    if (a == 0xF400) return GB_DSW3;
    if (a == 0xF600) return GB_DSW1;
    if (a == 0xF601) return 0xFF;                             // P2 (cocktail)
    if (a == 0xF602) {                                        // P1, ATTIVI BASSI
        // KONAMI8_MONO_B12_UNK: 01 sinistra, 02 destra, 04 su, 08 giu',
        // 10 BUTTON1 (coltello), 20 BUTTON2 (arma speciale), 40/80 non usati.
        const uint8_t k = bt_get_buttons();
        uint8_t v = 0xFF;
        if (k & B_LEFT)  v &= ~0x01;
        if (k & B_RIGHT) v &= ~0x02;
        if (k & B_UP)    v &= ~0x04;
        if (k & B_DOWN)  v &= ~0x08;
        if (k & B_FIRE)  v &= ~0x10;
        if (k & B_EXTRA) v &= ~0x20;
        return v;
    }
    if (a == 0xF603) {                                        // SYSTEM, ATTIVI BASSI
        // KONAMI8_SYSTEM_10: 01 COIN1, 02 COIN2, 04 SERVICE1, 08 START1, 10 START2
        const uint8_t k = bt_get_buttons();
        uint8_t v = 0xFF;
        if (k & B_COIN)  v &= ~0x01;
        if (k & B_START) v &= ~0x08;
        return v;
    }
    return 0x00;
}

static void gb_wr(uint16_t a, uint8_t v)
{
    if (a < 0xC000) return;
    if (a < 0xE000) { memory[a - 0xC000] = v; return; }
    if (a < 0xE040) { gs->scroll[a & 0x3F] = v; return; }     // scroll_w
    if (a < 0xE048) { gb_ctrl_w(a & 7, v); return; }
    if (a == 0xF200) { gs->latch = v; return; }               // soundlatch
    if (a == 0xF400) { gb_sn_metti(gs->latch); return; }      // sound_w: m_sn->write(latch)
    // F000 contamonete, F600 watchdog: niente da fare
}

static uint8_t gb_in(uint16_t p)  { (void)p; return 0xFF; }
static void    gb_out(uint16_t p, uint8_t v) { (void)p; (void)v; }

static const Z80Bus GB_BUS = { gb_rd, gb_wr, gb_in, gb_out, gb_rd };

// ---------------------------------------------------------------- esecuzione
// ⭐ Il quadro comincia alla riga 240 (inizio del vblank), cosi' il disegno che
// segue vede lo stato che vede lo `screen_update` di MAME. Il timer del 005849
// scatta ogni 16 righe (0, 16, ..., 256, poi di nuovo 0: l'ultima fetta e'
// lunga 8 righe perche' il quadro ne ha 264):
//   · NMI se (riga & 0x1f) == 0x10 e il bit 0 del registro 4 e' acceso;
//   · alla riga 240: FIRQ se bit 2 e quadro DISPARI, IRQ se bit 1.
// L'NMI del Z80 e' un FRONTE: scatta solo se la linea era bassa.
static void gb_evento(int riga)
{
    if ((gs->ctrl[4] & 0x01) && (riga & 0x1F) == 0x10) {
        if (!gs->nmi) { gs->nmi = 1; gs->n_nmi++; IntZ80(&cpu, INT_NMI); }
    }
    if (riga == 240) {
        gs->quadro++;
        if ((gs->ctrl[4] & 0x04) && (gs->quadro & 1)) { gs->firq = 1; gs->n_firq++; }
        if (gs->ctrl[4] & 0x02) { gs->irq = 1; gs->n_irq++; }
        gb_irq_aggiorna();
    }
}

static void gb_run_frame(void)
{
    int riga = 240;
    for (int giro = 0; giro < 17; giro++) {
        gb_evento(riga);
        const int n = (riga == 256) ? 8 : 16;
        gs->run_resto = ExecZ80(&cpu, n * GB_CYC_RIGA + gs->run_resto);
        // la linea IRQ e' di livello: se e' ancora alta la si ripropone
        if (gs->irq || gs->firq) gb_irq_aggiorna();
        riga += n;
        if (riga >= GB_RIGHE) riga = 0;
    }
}

// ---------------------------------------------------------------- disegno
// `gberet_state::screen_update()`, in coordinate VISIBILI (py 0..223 = raster
// 16..239):
//   · se il bit 7 del registro 3 e' acceso: riempi col pen 0 e taglia 8 punti
//     per lato (l'hardware maschera le colonne dei bordi);
//   · tilemap OPACO (tutte le categorie), poi gli sprite, poi di nuovo il
//     tilemap ma solo la categoria 0 (attributo bit 7 = 0), trasparente sui pen
//     del gruppo 0x10: sono i tile che passano DAVANTI agli sprite.
// Tilemap 64x32 (TILEMAP_SCAN_ROWS), scroll X per riga di tile:
//   scroll = scroll_r(riga) | (scroll_r(riga | 0x20) & 1) << 8
static void gb_draw_tiles(bool davanti, int x0, int x1)
{
    const uint8_t *vram = memory + GB_MEM_VRAM;
    const uint8_t *cram = memory + GB_MEM_CRAM;
    for (int py = 0; py < GB_H; py++) {
        const int y = py + GB_Y0;
        const int trow = y >> 3, ty = y & 7;
        const int scroll = gs->scroll[trow] | ((gs->scroll[trow | 0x20] & 1) << 8);
        uint16_t *riga = fb + (size_t)py * GB_W;
        int px = x0;
        while (px < x1) {
            const int tx = (px + scroll) & 511;
            const int tcol = tx >> 3;
            const int idx = trow * 64 + tcol;
            const uint8_t attr = cram[idx];
            int n = 8 - (tx & 7);
            if (px + n > x1) n = x1 - px;
            if (davanti && (attr & 0x80)) { px += n; continue; }
            const int code  = vram[idx] + ((attr & 0x40) << 2);
            const int color = attr & 0x0F;
            const int ry = (attr & 0x20) ? 7 - ty : ty;
            const uint32_t bits = gs->til[code * 8 + ry];
            const uint16_t *pal = gs->pal + color * 16;
            const uint16_t m = gs->msk[color];
            const bool fx = (attr & 0x10) != 0;
            for (int k = 0; k < n; k++) {
                const int cx = (tx & 7) + k;
                const int rx = fx ? 7 - cx : cx;
                const int pen = (bits >> (4 * rx)) & 15;
                if (davanti && ((m >> pen) & 1)) continue;
                riga[px + k] = pal[pen];
            }
            px += n;
        }
    }
}

// draw_sprites(): banco scelto dal bit 3 del registro 3, 48 voci IN ORDINE (le
// ultime sopra), visibile se sr[offs+3] != 0; trasparenza dalla tabella.
static void gb_draw_sprites(int x0, int x1)
{
    const uint8_t *sr = memory + ((gs->ctrl[3] & 0x08) ? GB_MEM_SPR2 : GB_MEM_SPR);
    for (int offs = 0; offs < 0xC0; offs += 4) {
        if (!sr[offs + 3]) continue;
        const int attr  = sr[offs + 1];
        const int code  = sr[offs + 0] + ((attr & 0x40) << 2);
        const int color = attr & 0x0F;
        int sx = sr[offs + 2] - 2 * (attr & 0x80);
        int sy = sr[offs + 3];
        bool flipx = (attr & 0x10) != 0;
        bool flipy = (attr & 0x20) != 0;
        if (gs->flip) { sx = 240 - sx; sy = 240 - sy; flipx = !flipx; flipy = !flipy; }
        const int y0 = sy - GB_Y0;
        if (sx <= x0 - 16 || sx >= x1 || y0 <= -16 || y0 >= GB_H) continue;
        const uint32_t *g = gs->spr + (size_t)code * 32;
        const uint16_t *pal = gs->pal + 256 + color * 16;
        const uint16_t m = gs->msk[16 + color];
        for (int yy = 0; yy < 16; yy++) {
            const int py = y0 + yy;
            if (py < 0 || py >= GB_H) continue;
            const int ry = flipy ? 15 - yy : yy;
            const uint32_t w0 = g[ry * 2], w1 = g[ry * 2 + 1];
            uint16_t *riga = fb + (size_t)py * GB_W;
            for (int xx = 0; xx < 16; xx++) {
                const int px = sx + xx;
                if (px < x0 || px >= x1) continue;
                const int rx = flipx ? 15 - xx : xx;
                const int pen = (rx < 8) ? (int)((w0 >> (4 * rx)) & 15)
                                         : (int)((w1 >> (4 * (rx - 8))) & 15);
                if ((m >> pen) & 1) continue;
                riga[px] = pal[pen];
            }
        }
    }
}

// La barra del volume: in ALTO, dentro fb, prima della scala — come MARIO BROS.,
// MOON PATROL e CABAL, gli altri orizzontali di questo menu
// ([[feedback_barra_volume_player_autonomi]]).
static void gb_draw_vol_bar(void)
{
    if (!bt_vol_mode()) return;
    const int BW = 200, BH = 9, BX = (GB_W - BW) / 2, BY = 4;
    const int vfill = BW * bt_vol_pct() / 100;
    for (int y = 0; y < BH; y++) {
        uint16_t *row = fb + (size_t)(BY + y) * GB_W + BX;
        for (int x = 0; x < BW; x++) {
            const bool bordo = (y < 1 || y >= BH - 1 || x < 1 || x >= BW - 1);
            row[x] = bordo ? 0xFFFF : (x < vfill ? 0x07E0 : 0x2104);
        }
    }
}

static void gb_render(void)
{
    int x0 = 0, x1 = GB_W;
    if (gs->ctrl[3] & 0x80) {
        // bitmap.fill(0): il pen 0 della tavolozza, cioe' la voce del tile 0/0
        const uint16_t c = gs->pal[0];
        for (int i = 0; i < GB_W * GB_H; i++) fb[i] = c;
        x0 = 8; x1 = GB_W - 8;
    }
    gb_draw_tiles(false, x0, x1);
    gb_draw_sprites(x0, x1);
    gb_draw_tiles(true, x0, x1);
    gb_draw_vol_bar();
}

// ---------------------------------------------------------------- scala/blit
static void gb_scale(void)
{
#if GB_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};      // ⚠️ SEMPRE azzerata
        op.in.buffer          = fb;
        op.in.pic_w           = GB_W;  op.in.pic_h   = GB_H;
        op.in.block_w         = GB_W;  op.in.block_h = GB_H;
        op.in.block_offset_x  = 0;     op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? GB_OX : 0;
        op.out.block_offset_y = direct ? GB_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = PPA_SRM_ROTATION_ANGLE_0;   // monitor dritto
        op.scale_x            = (float)GW / (float)GB_W;    // 784/256 = 49/16
        op.scale_y            = (float)GH / (float)GB_H;    // 588/224 = 42/16
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) { ppa_direct = direct; return; }
        ppa_ok = false;
    }
#endif
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)GB_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)GB_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)y * ystep) >> 16) * GB_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void gb_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(GB_OX, GB_OY, GB_OX + GW, GB_OY + GH, gamebuf);
}

// ============================================================ audio
// Il chip gira sul TASK AUDIO: a ogni blocco si applicano le scritture arrivate
// dal Z80, poi si producono i campioni. Il ritmo lo da' la write bloccante
// dell'I2S ([[feedback_task_audio_indietro_watchdog]]).
static void gb_audio_block(void)
{
    while (gs->q_coda != gs->q_testa) {
        __sync_synchronize();                  // l'indice letto PRIMA del dato
        sn_write(&gs->sn, gs->q[gs->q_coda % GB_SNQ]);
        gs->q_coda = gs->q_coda + 1;
    }
    for (int i = 0; i < AUD_CHUNK; i++) {
        int32_t v = sn_campione(&gs->sn) * GB_GAIN;           // route 1.0
        if (v >  32767) v =  32767;
        if (v < -32768) v = -32768;
        gs->aud_out[i * 2] = gs->aud_out[i * 2 + 1] = (int16_t)v;   // scheda MONO
    }
    audio_pce_write(gs->aud_out, AUD_CHUNK);
}

static void gb_audio_init(void)
{
    // ⛔⛔⛔ L'audio PRIMA del framebuffer ([[feedback_audio_muto_e_ram_interna]]).
    audio_pce_begin();
    gs->aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!gs->aud_out) gs->aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_SPIRAM);
    audio_ok = (gs->aud_out != nullptr);
}

static void gb_audio_task(void *arg) { (void)arg; for (;;) gb_audio_block(); }

// ---------------------------------------------------------------- caricamento
static bool gb_load_all(char *err, size_t errlen)
{
    struct F { const char *p; size_t n; bool calda; };
    static const F FILES[] = {
        { "/sdcard/gberet/rom.bin",   GB_ROM_SIZE, false },
        { "/sdcard/gberet/tiles.bin", GB_TIL_SIZE, true  },
        { "/sdcard/gberet/spr.bin",   GB_SPR_SIZE, false },
        { "/sdcard/gberet/pal.bin",   GB_PAL_SIZE, true  },
    };
    void *dst[4] = { nullptr };

    if (!sd_mount_ready()) { snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED")); return false; }

    for (int i = 0; i < 4; i++) {
        // ⭐ Tile e tavolozza sono letti per OGNI pixel (due volte): RAM INTERNA.
        // ROM (48 KB) e sprite (64 KB) in PSRAM: gli sprite si leggono solo dove
        // ce n'e' uno ([[feedback_ottimizzare_contando_accessi]]).
        dst[i] = heap_caps_malloc(FILES[i].n, FILES[i].calda ? MALLOC_CAP_INTERNAL : MALLOC_CAP_SPIRAM);
        if (!dst[i]) dst[i] = heap_caps_malloc(FILES[i].n, MALLOC_CAP_SPIRAM);
        if (!dst[i]) { snprintf(err, errlen, TR("MEMORIA ESAURITA (%s)", "OUT OF MEMORY (%s)"), FILES[i].p); return false; }
        if (sd_read_exact(FILES[i].p, dst[i], FILES[i].n) != FILES[i].n) {
            snprintf(err, errlen, TR("MANCA/ERRATO %s", "MISSING/BAD %s"), FILES[i].p);
            return false;
        }
    }
    gs->rom = (uint8_t *)dst[0];
    gs->til = (uint32_t *)dst[1];
    gs->spr = (uint32_t *)dst[2];
    gs->pal = (uint16_t *)dst[3];
    if (sd_read_exact("/sdcard/gberet/msk.bin", gs->msk, GB_MSK_SIZE) != GB_MSK_SIZE) {
        snprintf(err, errlen, TR("MANCA/ERRATO /sdcard/gberet/msk.bin", "MISSING/BAD /sdcard/gberet/msk.bin"));
        return false;
    }
    return true;
}

// ---------------------------------------------------------------- messaggi
static void gb_text_direct(int x, int y, const char *s, uint16_t fg, int SCALA);

static void gb_fatal(const char *msg)
{
    lcd.clear_fb_black();
    for (int k = 0; k < 3; k++) {
        gb_text_direct(40, 240, "GREEN BERET", 0xFFE0, 5);
        gb_text_direct(40, 320, msg, 0xF800, 3);
        gb_text_direct(40, 380, TR("START torna al menu", "START back to menu"), 0x8C51, 2);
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
//     GbStato (coda 512 compresa)     ~1.000
//     memory[] (RAM emulata)           8.192
//     aud_out                            256
//     tiles + tavolozza               17.408   <- i buffer caldi da SD
//     fb (256x224x2)                 114.688   <- con ripiego in PSRAM
//     ------------------------------------------
//                                    162.024 byte su ~305.000
// ROM (48 KB) e sprite (64 KB) in PSRAM.
static void gb_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };

    if (!gb_stato_nuovo()) esp_restart();
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)GB_W * GB_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();
    gb_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                   TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    memory = (uint8_t *)heap_caps_calloc(1, GB_MEM_SIZE, MALLOC_CAP_INTERNAL);
    if (!memory) gb_fatal(TR("RAM INTERNA ESAURITA", "INTERNAL RAM FULL"));

    if (!gb_load_all(err, sizeof(err))) gb_fatal(err);

#if GB_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    z80_bus_set(&GB_BUS);
    ResetZ80(&cpu);
    cpu.IAutoReset = 1;
    cpu.TrapBadOps = 0;

    bt_input_begin();

    gb_audio_init();
    if (audio_ok) {
        // ⚠️ La create si CONTROLLA ([[feedback_stack_task_prenotato_per_primo]]).
        if (xTaskCreatePinnedToCore(gb_audio_task, "gb_audio", 4096,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            audio_ok = false;
    }

    fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    if (!fb || !gamebuf) gb_fatal(TR("MEMORIA VIDEO ESAURITA", "OUT OF VIDEO MEMORY"));
    memset(fb, 0, fb_sz); memset(gamebuf, 0, gb_sz);

    lcd.clear_fb_black();
    // ⭐ Se l'audio non e' partito, lo si DICE (una riga rossa per 3 s) invece
    // di restare muti senza una ragione ([[feedback_audio_muto_e_ram_interna]]).
    if (!audio_ok) {
        char m[64];
        snprintf(m, sizeof m, "AUDIO KO INT %uK MAX %uK",
                 (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                 (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
        gb_text_direct(40, 40, m, 0xF800, 3);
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
        for (int p = 0; p < passi; p++) gb_run_frame();

        gb_render();
        gb_scale();
        gb_flush();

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

void gberet_start(void)
{
    xTaskCreatePinnedToCore(gb_task, "gberet", 16384, nullptr, 5, nullptr, 1);
}

// ---------------------------------------------------------------- testo
static void gb_text_direct(int x, int y, const char *s, uint16_t fg, int SCALA)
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

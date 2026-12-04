// ============================================================================
// qbert.cpp — Q*BERT (Gottlieb 1982) sul CABINATONE, menu GIOCHI ARCADE.
//
// Driver: MAME `src/mame/gottlieb/gottlieb.cpp` + `src/mame/shared/gottlieb_a.cpp`
// + `src/devices/machine/mos6530.cpp` (la RIOT 6532) + `src/devices/sound/votrax.cpp`,
// letti alla FONTE:
//   GAME( 1982, qbert, 0, qbert, qbert, gottlieb_state, init_qbert, ROT270,
//         "Gottlieb", "Q*bert (US set 1)", ... )
//   I8088 a 15 MHz / 3 = **5 MHz**, NMI = vblank, INTR non collegato
//   screen.set_raw(20 MHz / 4, 318, 0, 256, 256, 0, 240)
//     -> area visibile **256x240**, girata ROT270
//     -> 5.000.000 / (318 x 256) = **61,42 Hz**, quadro di **16.281,6 us**,
//        e la CPU va al clock dei punti: **318 cicli di 8088 per riga**
//   scheda sonora rev.1 con voce (GOTTLIEB_SOUND_SPEECH_REV1A): 6502 a
//   3,579545 MHz / 4, RIOT 6532, DAC MC1408 (0.20) e Votrax SC-01-A (0.80)
//
// ⭐ Il porting di partenza e' FBNeo `src/burn/drv/pre90s/d_qbert.cpp`, che fa
// girare l'8088 sullo STESSO core NEC gia' in casa (quello di RAIDEN) in modo
// `i86_TYPE` («really i8088, but v20 is compatible»). La MACCHINA e' trascritta
// da MAME e NON dal porting GALAGONE (`GALAGONE PAOLO ULTIMO`), che aveva:
//   1) il DIP «Demo Sounds» col verso sbagliato: 0x01 e' OFF, quindi l'attract
//      era MUTO per costruzione (MAME: default 0x00 = ON);
//   2) il comando al sonoro NON negato: la scheda mette `~data & 0x3f` su PA0-5
//      e PA7 = «i 4 bit bassi non sono tutti a 1» (gottlieb_sound_r1::write_sync);
//   3) la NVRAM azzerata: MAME la riempie di 1 (`nvram_device::DEFAULT_ALL_1`);
//   4) la voce Votrax INVENTATA (tre sinusoidi per fonema): qui c'e' il chip di
//      MAME, filtri compresi (votrax_sc01.h);
//   5) un core 8088 che non conta i cicli (15.000 ISTRUZIONI per quadro);
//   6) l'emulazione AGGANCIATA al disegno: e' la firma del «va molto lento»
//      ([[feedback_multi_step_emulation]]). Qui c'e' l'accumulatore.
//
// ⭐ Il GUSCIO e' quello di LADY BUG (stato in una struct, audio prima del
// framebuffer, accumulatore, barra del volume nella banda nera): l'altro ROT270
// con quadro NATIVO ORIZZONTALE e pannello girato, chiuso al primo flash.
//
// ⛔⛔⛔ NESSUNO STATO GLOBALE: tutto sta in `QbStato`, allocata quando il gioco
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
  #define QB_HAS_PPA 1
#else
  #define QB_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "audio_pce.h"
#include "sd_rom.h"
#include "font8x8.h"
#include "qbert.h"

extern "C" {
#include "cpus/nec/nec.h"
#include "cpus/m6502/m6502.h"
}
#include "nec_bus.h"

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
// Il quadro NATIVO e' 256x240, ORIZZONTALE come lo rende MAME prima della
// ROT270. Il buffer resta cosi' e a girarlo ci pensa il PANNELLO motorizzato
// (`verticale = true` nel menu): «MAME ROT270 con buffer nativo orizzontale ->
// PPA 0» e' la corrispondenza gia' MISURATA su questa console (GIGAS, LADY BUG,
// TERRA CRESTA, RAIDEN), e il verso lo riconferma il banco contro lo screenshot.
// ⛔ La geometria NON si copia da Lady Bug (240x192): il giocatore vede il tubo
// 3:4 con **240** campioni in larghezza e **256** in altezza. Scale a sedicesimi:
//   X nativa 256 x 50/16 = 800  (sul pannello: in orizzontale)
//   Y nativa 240 x 40/16 = 600  (sul pannello: in verticale, tutta l'altezza)
// -> il giocatore vede 600 x 800 = 0,75: il 3:4 esatto.
#define QB_W   256
#define QB_H   240
#define GW     800
#define GH     600
#define QB_OX  ((LCD_H_RES - GW) / 2)   // 112
#define QB_OY  ((LCD_V_RES - GH) / 2)   // 0

// Il raster: 318 punti a 5 MHz per riga, 256 righe, visibili le prime 240.
#define QB_RIGHE       256
#define QB_VB_INIZIO   240              // vblank: righe 240..255
#define QB_CYC_RIGA    318              // cicli 8088 per riga (CPU = clock dei punti)
// 1.000.000 x 318 x 256 / 5.000.000 = 16.281,6 us
#define FRAME_US       16282

// DIP di fabbrica, dai PORT_DIPNAME di `INPUT_PORTS_START( qbert )`:
//   Demo Sounds ON 0x00 | Kicker ON 0x02 | Upright 0x00 | Demo Mode OFF 0x00 |
//   Free Play OFF 0x00                                             -> 0x02
// IN1: 0x40 = PORT_SERVICE ATTIVO BASSO (a riposo ALTO), il resto attivo alto.
#define QB_DSW         0x02
#define QB_IN1_RIPOSO  0x40
// Il gettone si consegna come un IMPULSO di durata fissa (vedi il banco: il
// gioco lo campiona a quadri e un tasto tenuto troppo puo' essere rifiutato).
#ifndef QB_COIN_QUADRI
#define QB_COIN_QUADRI 5
#endif

// La RAM emulata dell'8088 in un blocco solo:
//   +0x0000  0000-0FFF  NVRAM (all'accensione tutta a 1, come MAME)
//   +0x1000  1000-2FFF  RAM di lavoro
//   +0x3000  3000-30FF  sprite (specchiata fino a 37FF)
//   +0x3100  3800-3BFF  videoram (specchiata fino a 3FFF)
//   +0x3500  4000-4FFF  RAM dei caratteri (Q*bert disegna dalla ROM, ma la scrive)
//   +0x4500  5000-501F  tavolozza (specchiata fino a 57FF)
#define QB_MEM_SPR    0x3000
#define QB_MEM_VRAM   0x3100
#define QB_MEM_CHR    0x3500
#define QB_MEM_PAL    0x4500
#define QB_MEM_SIZE   0x4520

// I dati dalla SD (romconv_qbert.py)
#define QB_ROM_SIZE   0x6000            // A000-FFFF
#define QB_SND_SIZE   0x1000            // 7000-7FFF del 6502
#define QB_BG_SIZE    0x2000            // 256 caratteri 8x8, 4 bit, nibble alto = pixel pari
#define QB_SPR_SIZE   0x8000            // 256 sprite 16x16, idem
#define QB_VOX_SIZE   0x0200            // ROM interna del Votrax SC-01-A

// ---------------------------------------------------------------- audio: costanti
#define AUD_RATE      PCE_SAMPLERATE    // 32 kHz
#define AUD_CHUNK     64
// 6502 e RIOT a 3.579.545 / 4 Hz: per campione 3.579.545 / (4 x 32.000)
#define QB_SND_NUM    3579545u
#define QB_SND_DEN    (4u * AUD_RATE)
// tempo dell'8088 -> tempo del 6502: x 3.579.545 / 20.000.000
#define QB_M2S_NUM    3579545ull
#define QB_M2S_DEN    20000000ull
#define QB_CMDQ       64                // coda 8088 -> task audio
// mix del machine_config: DAC 0.20, Votrax 0.80 (gottlieb_sound_speech_r1)
#define QB_MIX_DAC    0.20f
#define QB_MIX_VOX    0.80f
#ifndef QB_GAIN
#define QB_GAIN       20000.0f          // da float a int16 (vedi il banco)
#endif
// bit 7 della porta B (SB1) = linea «request» del Votrax, cosi' com'e' in MAME
// (PORT_READ_LINE_DEVICE_MEMBER("votrax", request)). FBNeo la legge invertita:
// il banco decide quale delle due fa parlare il gioco.
#ifndef QB_VX_REQ_INVERTITO
#define QB_VX_REQ_INVERTITO 0
#endif

// Agganci per il banco offline: vuoti nel firmware (zero byte, zero cicli).
#ifndef QB_SPIA_CMD
#define QB_SPIA_CMD(v) do { } while (0)
#endif
#ifndef QB_SPIA_VOX
#define QB_SPIA_VOX(v) do { } while (0)
#endif

#include "votrax_sc01.h"

// ⛔⛔⛔ TUTTO lo stato del gioco (vedi la testata).
struct QbCmd { uint32_t t; uint8_t v; };

struct QbStato {
    uint8_t  *memory;
    uint8_t  *rom;              // 24 KB   RAM interna (ci gira il codice dell'8088)
    uint8_t  *snd;              //  4 KB   RAM interna (ci gira il 6502)
    uint8_t  *bg;               //  8 KB   RAM interna (letto per ogni pixel)
    uint8_t  *spr;              // 32 KB   RAM interna se resta, se no PSRAM
    uint8_t  *vox;              // 512 B   (copiata nel Votrax all'avvio)
    uint16_t  pal[16];          // tavolozza gia' in RGB565
    uint16_t *fb, *gamebuf;
    size_t    fb_sz, gb_sz;

    uint8_t   bg_prio, flipx, flipy;
    uint8_t   coin_quadri;      // impulso del gettone in corso
    bool      coin_prec;
    int       run_resto;        // sforo dell'ultima esecuzione (cicli, <= 0)

    // contatori per il banco
    uint32_t  n_cmd, n_wdog, n_flip, n_out;

    int       vol_ultimo;

#if QB_HAS_PPA
    ppa_client_handle_t ppa;
    bool      ppa_ok;
#endif
    bool      ppa_direct;
    void     *panel_fb;

    // --- coda dei comandi al sonoro: scrive l'8088 (core 1), legge l'audio ---
    QbCmd     q[QB_CMDQ];
    volatile uint32_t q_testa, q_coda;

    // --- audio: vive sul task AUDIO (core 0) ---
    bool      audio_ok;
    int16_t  *aud_out;
    m6502_t   cpu6;
    uint8_t   ram6[0x80];       // la RAM della RIOT
    uint64_t  snd_cyc;          // cicli del 6502 dall'avvio
    uint32_t  snd_frac;
    uint8_t   dac;              // ultimo byte del MC1408
    uint8_t   nmi_linea;        // ingresso NMI del 6502 (OR di PB7 negato e A/R)
    // il comando in attesa: si applica quando il 6502 arriva al suo istante
    bool      cmd_pronto;
    uint64_t  cmd_quando;
    uint8_t   cmd_val;
    uint32_t  cmd_t_prec;       // tempo 8088 del comando precedente
    uint64_t  cmd_q_prec;       // e quando e' stato applicato
    bool      cmd_primo;
    // RIOT 6532 (mos6530.cpp)
    uint8_t   pa_in, pa_out, pa_ddr, pa7, pa7_dir, pb_out, pb_ddr;
    bool      ie_timer, irq_timer, ie_edge, irq_edge;
    uint8_t   timershift, timer_spinning;
    uint64_t  t_end, t_timeout;
    // Votrax SC-01-A
    VxChip    vx;
    uint32_t  vx_acc;
    float     vx_ultimo;
    float     hp_x1, hp_y1;     // filtro anti-continua sull'uscita
    uint32_t  n_vx, n_dac, n_nmi6, n_irq6;
};
static QbStato *qs = nullptr;

#define memory     (qs->memory)
#define fb         (qs->fb)
#define gamebuf    (qs->gamebuf)
#define fb_sz      (qs->fb_sz)
#define gb_sz      (qs->gb_sz)
#if QB_HAS_PPA
#define ppa        (qs->ppa)
#define ppa_ok     (qs->ppa_ok)
#endif
#define ppa_direct (qs->ppa_direct)
#define panel_fb   (qs->panel_fb)
#define audio_ok   (qs->audio_ok)

// Alloca e azzera lo stato. La usano il task E il banco offline.
static bool qb_stato_nuovo(void)
{
    qs = (QbStato *)heap_caps_calloc(1, sizeof(QbStato), MALLOC_CAP_INTERNAL);
    if (!qs) qs = (QbStato *)heap_caps_calloc(1, sizeof(QbStato), MALLOC_CAP_SPIRAM);
    if (!qs) return false;
    qs->vol_ultimo = -2;
    return true;
}

// ---------------------------------------------------------------- bus 8088
// palette_w(): verde e blu nel byte PARI, rosso nel DISPARI, 4 bit l'uno, con
// `compute_resistor_weights(0, 255, -1.0, 4, {2000, 1000, 470, 240}, 180, 0)`
// e `combine_weights` (+0,5 e troncamento). I 16 livelli, calcolati con la
// formula di resnet.cpp (e uguali ai pesi di FBNeo 0x10/0x21/0x46/0x88):
static const uint8_t QB_LIVELLI[16] = {
    0, 16, 33, 49, 70, 86, 102, 119, 136, 153, 169, 185, 206, 222, 239, 255
};
static void qb_pal_w(int off, uint8_t v)
{
    uint8_t *p = memory + QB_MEM_PAL;
    p[off] = v;
    const int e = off >> 1;
    const uint8_t gb = p[e * 2], rr = p[e * 2 + 1];
    const uint8_t r = QB_LIVELLI[rr & 15], g = QB_LIVELLI[gb >> 4], b = QB_LIVELLI[gb & 15];
    qs->pal[e] = (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

// Il comando al sonoro: si mette in coda col TEMPO dell'8088, il task audio lo
// consegna alla RIOT quando il 6502 arriva allo stesso istante (vedi audio).
static void qb_sound_w(uint8_t v)
{
    const uint32_t t = qs->q_testa;
    if (t - qs->q_coda >= QB_CMDQ) return;          // piena: non succede (vedi il banco)
    qs->q[t % QB_CMDQ].t = nec_total_cycles();
    qs->q[t % QB_CMDQ].v = v;
    // ⚠️ Il dato PRIMA dell'indice: l'altro core legge l'indice e poi il dato.
    __sync_synchronize();
    qs->q_testa = t + 1;
    qs->n_cmd++;
    QB_SPIA_CMD(v);
}

// I comandi del giocatore (IN4), ATTIVI ALTI. Il joystick del mobile vero e'
// girato di 45 gradi: MAME chiama i quattro bit «Right (Down-Right)»,
// «Left (Up-Left)», «Up (Up-Right)», «Down (Down-Left)».
static uint8_t qb_in4(void)
{
    const uint8_t k = bt_get_buttons();
    uint8_t v = 0;
    if (k & B_RIGHT) v |= 0x01;
    if (k & B_LEFT)  v |= 0x02;
    if (k & B_UP)    v |= 0x04;
    if (k & B_DOWN)  v |= 0x08;
    return v;
}

// ---- `gottlieb_state::gottlieb_base_map` + `gottlieb_ram_map` ---------------
// `map.global_mask(0xffff)`: il decodificatore ignora i 4 bit alti dell'8088.
static unsigned char qb_r8(unsigned int addr)
{
    const unsigned a = addr & 0xFFFF;
    if (a >= 0xA000) return qs->rom[a - 0xA000];
    if (a <  0x3000) return memory[a];
    if (a <  0x3800) return memory[QB_MEM_SPR  + (a & 0xFF)];     // FBNeo: si rilegge
    if (a <  0x4000) return memory[QB_MEM_VRAM + (a & 0x3FF)];
    if (a <  0x5000) return memory[QB_MEM_CHR  + (a & 0xFFF)];
    if (a <  0x5800) return memory[QB_MEM_PAL  + (a & 0x1F)];     // FBNeo: si rilegge
    if (a <  0x6000) {
        switch (a & 7) {
        case 0: return QB_DSW;
        case 1: {
            uint8_t v = QB_IN1_RIPOSO;
            if (bt_get_buttons() & B_START) v |= 0x01;
            if (qs->coin_quadri) v |= 0x04;
            return v;
        }
        case 2: return 0xFF;                       // trackball H, non usato
        case 3: return 0xFF;                       // trackball V, non usato
        case 4: return qb_in4();
        default: return 0x00;
        }
    }
    return 0x00;                                   // 6000-9FFF: regione ROM vuota
}

static void qb_w8(unsigned int addr, unsigned char v)
{
    const unsigned a = addr & 0xFFFF;
    if (a <  0x3000) { memory[a] = v; return; }
    if (a <  0x3800) { memory[QB_MEM_SPR  + (a & 0xFF)]  = v; return; }
    if (a <  0x4000) { memory[QB_MEM_VRAM + (a & 0x3FF)] = v; return; }
    if (a <  0x5000) { memory[QB_MEM_CHR  + (a & 0xFFF)] = v; return; }
    if (a <  0x5800) { qb_pal_w(a & 0x1F, v); return; }
    if (a <  0x6000) {
        switch (a & 7) {
        case 0: qs->n_wdog++; return;              // watchdog
        case 1: return;                            // azzera la trackball
        case 2: qb_sound_w(v); return;
        case 3: {                                  // qbert_output_w -> general_output_w
            qs->n_out++;
            const uint8_t fx = (v >> 1) & 1, fy = (v >> 2) & 1;
            if (fx != qs->flipx || fy != qs->flipy) qs->n_flip++;
            qs->bg_prio = v & 1;
            qs->flipx = fx; qs->flipy = fy;
            return;                                // bit 4 contamonete, bit 5 il «knocker»
        }
        default: return;
        }
    }
    // A000-FFFF: ROM, scritture ignorate
}

static unsigned char qb_in8(unsigned int p) { (void)p; return 0xFF; }
static void qb_out8(unsigned int p, unsigned int v) { (void)p; (void)v; }

// ⚡ FINESTRA DIRETTA sulla ROM (nec_bus.h, la stessa di Raiden): MISURATO col
// banco, il codice dell'8088 sta tutto fra 0x0A000 e 0x0DFFF (CS = 0), quindi
// quasi ogni fetch cade in [0xA000, 0x10000) e si risolve con un confronto e
// una lettura, senza la chiamata indiretta. Fuori dalla finestra (i 4 bit alti
// che il decodificatore ignora) si passa da qb_r8, che maschera a 16 bit.
// Il NecBus si compone a runtime: `rom` e' il buffer caricato dalla SD.
static void qb_bus_registra(void)
{
    const NecBus b = { qs->rom, 0xA000, 0x10000, qb_r8, qb_w8, qb_r8, qb_in8, qb_out8 };
    nec_bus_set(0, &b);
}

// ---------------------------------------------------------------- esecuzione
// ⭐ L'NMI e' il vblank: la linea sale alla riga 240 e scende alla riga 0
// (`screen_vblank().set_inputline(m_maincpu, INPUT_LINE_NMI)`), e l'8088 lo
// prende sul FRONTE. Si esegue dalla riga 240 (inizio del vblank): il disegno
// che segue vede lo stato a fine area visibile, come lo `screen_update` di MAME.
static void qb_esegui(int righe)
{
    const int voglio = righe * QB_CYC_RIGA + qs->run_resto;
    const int fatti = nec_execute(voglio);
    qs->run_resto = voglio - fatti;
}

static void qb_run_frame(void)
{
    const bool coin = (bt_get_buttons() & B_COIN) != 0;
    if (coin && !qs->coin_prec) qs->coin_quadri = QB_COIN_QUADRI;
    qs->coin_prec = coin;

    nec_bus_select(0); necCpuOpen(0);
    nec_set_irq_line_and_vector(NEC_INPUT_LINE_NMI, 0xFF, ASSERT_LINE);
    qb_esegui(QB_RIGHE - QB_VB_INIZIO);                  // righe 240..255
    nec_set_irq_line_and_vector(NEC_INPUT_LINE_NMI, 0xFF, CLEAR_LINE);
    qb_esegui(QB_VB_INIZIO);                             // righe 0..239
    necCpuClose();

    if (qs->coin_quadri) qs->coin_quadri--;
}

// ---------------------------------------------------------------- disegno
// `gottlieb_state::screen_update()`:
//   · bg_prio = 0: tilemap OPACA, poi gli sprite;
//   · bg_prio = 1: tutto al pen 0, gli sprite, poi la tilemap col pen 0 TRASPARENTE.
// Tilemap 32x32 (TILEMAP_SCAN_ROWS), caratteri dalla ROM (init_romtiles).
// Col flip lo specchio e' quello della tilemap intera, 256x256.
static void qb_draw_bg(bool opaca)
{
    const uint8_t *vram = memory + QB_MEM_VRAM;
    const uint16_t *pal = qs->pal;
    for (int y = 0; y < QB_H; y++) {
        const int ty = qs->flipy ? 255 - y : y;
        const int trow = ty >> 3, ry = ty & 7;
        uint16_t *riga = fb + (size_t)y * QB_W;
        for (int x = 0; x < QB_W; x++) {
            const int tx = qs->flipx ? 255 - x : x;
            const uint8_t code = vram[trow * 32 + (tx >> 3)];
            const uint8_t b = qs->bg[code * 32 + ry * 4 + ((tx & 7) >> 1)];
            const int pen = (tx & 1) ? (b & 15) : (b >> 4);
            if (opaca || pen) riga[x] = pal[pen];
        }
    }
}

// draw_sprites(): 64 voci da 4 byte, disegnate IN ORDINE (l'ultima sopra),
// pen 0 trasparente, `clip.min_x = 8`.
static void qb_draw_sprites(void)
{
    const uint8_t *s = memory + QB_MEM_SPR;
    const uint16_t *pal = qs->pal;
    for (int offs = 0; offs < 256; offs += 4) {
        int sx = s[offs + 1] - 4;
        int sy = s[offs] - 13;
        const int code = 255 ^ s[offs + 2];
        if (qs->flipx) sx = 233 - sx;
        if (qs->flipy) sy = 228 - sy;
        const uint8_t *g = qs->spr + code * 128;
        for (int yy = 0; yy < 16; yy++) {
            const int py = sy + yy;
            if (py < 0 || py >= QB_H) continue;
            const int ry = qs->flipy ? 15 - yy : yy;
            const uint8_t *gr = g + ry * 8;
            uint16_t *riga = fb + (size_t)py * QB_W;
            for (int xx = 0; xx < 16; xx++) {
                const int px = sx + xx;
                if (px < 8 || px >= QB_W) continue;
                const int rx = qs->flipx ? 15 - xx : xx;
                const uint8_t b = gr[rx >> 1];
                const int pen = (rx & 1) ? (b & 15) : (b >> 4);
                if (pen) riga[px] = pal[pen];
            }
        }
    }
}

static void qb_render(void)
{
    if (!qs->bg_prio) {
        qb_draw_bg(true);
    } else {
        const uint16_t c0 = qs->pal[0];
        for (int i = 0; i < QB_W * QB_H; i++) fb[i] = c0;
    }
    qb_draw_sprites();
    if (qs->bg_prio) qb_draw_bg(false);
}

// ---------------------------------------------------------------- barra
// Trascritta da LADY BUG (stessa situazione: ROT270, buffer orizzontale, PPA 0,
// pannello girato): nella banda nera a destra, in pixel di PANNELLO, ridisegnata
// solo quando cambia ([[feedback_barra_volume_player_autonomi]]). 1024 - 16 - 24
// = 984 sta fuori dal gioco, che finisce a 112 + 800 = 912.
static void qb_vol_bar_pannello(void)
{
    const bool acceso = bt_vol_mode();
    const int  fill   = acceso ? bt_vol_pct() : -1;
    if (fill == qs->vol_ultimo) return;
    qs->vol_ultimo = fill;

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
static void qb_scale(void)
{
#if QB_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};      // ⚠️ SEMPRE azzerata
        op.in.buffer          = fb;
        op.in.pic_w           = QB_W;  op.in.pic_h   = QB_H;
        op.in.block_w         = QB_W;  op.in.block_h = QB_H;
        op.in.block_offset_x  = 0;     op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? QB_OX : 0;
        op.out.block_offset_y = direct ? QB_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = PPA_SRM_ROTATION_ANGLE_0;   // ROT270 -> PPA 0 (vedi geometria)
        // ⭐ Con rotazione 0 gli assi NON si scambiano ([[ppa_srm_ordine_operazioni]]).
        op.scale_x            = (float)GW / (float)QB_W;    // 800/256 = 50/16
        op.scale_y            = (float)GH / (float)QB_H;    // 600/240 = 40/16
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) { ppa_direct = direct; return; }
        ppa_ok = false;
    }
#endif
    // Ripiego software: stessa geometria (nessuna rotazione), stesse scale.
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)QB_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)QB_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)y * ystep) >> 16) * QB_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void qb_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(QB_OX, QB_OY, QB_OX + GW, QB_OY + GH, gamebuf);
}

// ============================================================ audio
// La scheda sonora parla con l'8088 SOLO attraverso il comando (PA0-5 + PA7):
// l'8088 non legge mai niente di suo. Quindi 6502, RIOT e Votrax girano tutti
// sul TASK AUDIO, al ritmo dell'I2S, e il comando arriva dalla coda col suo
// istante ([[feedback_chip_deve_avanzare_a_ogni_accesso]]: chi interroga un chip
// lo trova portato all'istante giusto — qui il 6502 e la sua RIOT avanzano
// insieme, istruzione per istruzione).

// ---- RIOT 6532: mos6530_device_base di MAME, in cicli del 6502 -------------
static void qb_riot_irq(void)
{
    const bool linea = (qs->ie_timer && qs->irq_timer) || (qs->ie_edge && qs->irq_edge);
    qs->cpu6.irq = linea ? 1 : 0;
}

static void qb_nmi_aggiorna(void)
{
    // INPUT_MERGER_ANY_HIGH: in 0 = PB7 NEGATO, in 1 = A/R del Votrax.
    // L'NMI del 6502 scatta sul FRONTE di salita.
    const uint8_t pb = (uint8_t)((qs->pb_out & qs->pb_ddr) | (qs->pb_ddr ^ 0xFF));
    const uint8_t linea = (uint8_t)((!(pb & 0x80)) || vx_request(&qs->vx));
    if (linea && !qs->nmi_linea) { qs->cpu6.nmi = 1; qs->n_nmi6++; }
    qs->nmi_linea = linea;
}

static void qb_riot_edge(void)
{
    const uint8_t data = (uint8_t)((qs->pa_out & qs->pa_ddr) | (qs->pa_in & ~qs->pa_ddr));
    const uint8_t state = (data >> 7) & 1;
    if ((qs->pa7 ^ state) && !(qs->pa7_dir ^ state) && !qs->irq_edge) {
        qs->irq_edge = true;
        qs->n_irq6++;
        qb_riot_irq();
    }
    qs->pa7 = state;
}

static void qb_riot_timer_start(uint8_t data)
{
    qs->timer_spinning = 0;
    qs->t_end = qs->snd_cyc + ((uint64_t)data << qs->timershift);
}

// timer_end(): a fine conteggio alza l'IRQ e continua SENZA prescaler
static void qb_riot_avanza(void)
{
    while (qs->snd_cyc >= qs->t_end) {
        if (!qs->timer_spinning) {
            qs->t_timeout = qs->t_end;
            qs->irq_timer = true;
            qb_riot_irq();
        }
        qs->timer_spinning = 1;
        qs->t_end += 256;
    }
}

static uint8_t qb_riot_get_timer(void)
{
    const uint8_t shift = qs->timer_spinning ? 0 : qs->timershift;
    const uint64_t remain = qs->t_end - qs->snd_cyc;
    const uint8_t val = (uint8_t)(remain >> shift);
    return (remain & ((1u << shift) - 1)) ? val : (uint8_t)(val - 1);
}

static uint8_t qb_riot_timer_r(bool ie)
{
    qb_riot_avanza();
    const uint8_t data = qb_riot_get_timer();
    // «IRQ is not cleared when reading at the same time IRQ is raised»
    if (qs->t_timeout < qs->snd_cyc) {
        qs->irq_timer = false;
        if (qs->timer_spinning) qb_riot_timer_start(data);
    }
    qs->ie_timer = ie;
    qb_riot_irq();
    return data;
}

static uint8_t qb_riot_r(uint8_t reg)
{
    switch (reg & 0x07) {
    case 0x00:                                     // PA (mirror 0x18)
        return (uint8_t)((qs->pa_out & qs->pa_ddr) | (qs->pa_in & ~qs->pa_ddr));
    case 0x01: return qs->pa_ddr;
    case 0x02: {                                   // PB = SB1: DIP a 1, bit 7 = request
        uint8_t req = vx_request(&qs->vx);
        if (QB_VX_REQ_INVERTITO) req = !req;
        const uint8_t in = (uint8_t)(0x7F | (req ? 0x80 : 0x00));
        return (uint8_t)((qs->pb_out & qs->pb_ddr) | (in & ~qs->pb_ddr));
    }
    case 0x03: return qs->pb_ddr;
    case 0x04: case 0x06:                          // timer: 04/06/14/16 senza IRQ, 0C/0E/1C/1E con
        return qb_riot_timer_r((reg & 0x08) != 0);
    default: {                                     // 05/07/0D/0F/15/17/1D/1F: irq_r
        qb_riot_avanza();
        uint8_t data = 0;
        if (qs->irq_timer) data |= 0x80;
        if (qs->irq_edge)  data |= 0x40;
        if (qs->irq_edge) { qs->irq_edge = false; qb_riot_irq(); }
        return data;
    }
    }
}

static void qb_riot_w(uint8_t reg, uint8_t v)
{
    if ((reg & 0x14) == 0x14) {                    // 14-17 / 1C-1F: timer
        static const uint8_t TSH[4] = { 0, 3, 6, 10 };
        qb_riot_avanza();
        qs->timershift = TSH[reg & 3];
        qb_riot_timer_start(v);
        qs->irq_timer = false;
        qs->ie_timer = (reg & 0x08) != 0;
        qb_riot_irq();
        return;
    }
    if (reg & 0x04) {                              // 04-07 / 0C-0F: edge_w
        qs->pa7_dir = reg & 1;
        qs->ie_edge = (reg & 2) != 0;
        qb_riot_irq();
        return;
    }
    switch (reg & 3) {
    case 0: qs->pa_out = v; qb_riot_edge(); break;
    case 1: qs->pa_ddr = v; qb_riot_edge(); break;
    case 2: qs->pb_out = v; qb_nmi_aggiorna(); break;
    case 3: qs->pb_ddr = v; qb_nmi_aggiorna(); break;
    }
}

// gottlieb_sound_r1_device::write_sync(): PA0-5 = ~comando, PA7 = «i 4 bit bassi
// non sono tutti a 1», maschera 0xBF (PA6 non si tocca).
static void qb_cmd_applica(uint8_t data)
{
    const uint8_t val = (uint8_t)((~data & 0x3F) | (((data & 0x0F) != 0x0F) ? 0x80 : 0x00));
    qs->pa_in = (uint8_t)((qs->pa_in & ~0xBF) | (val & 0xBF));
    qb_riot_edge();
}

// ---- `gottlieb_sound_r1_device::r1_map` + speech_r1 ------------------------
// `map.global_mask(0x7fff)`, `unmap_value_high`.
static uint8_t qb_snd_r(m6502_t *c, uint16_t addr)
{
    (void)c;
    const uint16_t a = addr & 0x7FFF;
    if (a < 0x1000) {
        if (a & 0x0200) return qb_riot_r((uint8_t)(a & 0x1F));
        return qs->ram6[a & 0x7F];
    }
    if (a >= 0x7000) return qs->snd[a - 0x7000];
    if (a >= 0x6000) return 0x00;                  // regione ROM non caricata
    return 0xFF;
}

static void qb_snd_w(m6502_t *c, uint16_t addr, uint8_t v)
{
    (void)c;
    const uint16_t a = addr & 0x7FFF;
    if (a < 0x1000) {
        if (a & 0x0200) qb_riot_w((uint8_t)(a & 0x1F), v);
        else            qs->ram6[a & 0x7F] = v;
        return;
    }
    if (a < 0x2000) { qs->dac = v; qs->n_dac++; return; }            // MC1408
    if (a < 0x3000) {                                                // votrax_data_w
        vx_inflection(&qs->vx, v >> 6);
        vx_write(&qs->vx, (uint8_t)(~v & 0x3F));
        qs->n_vx++;
        QB_SPIA_VOX(v);
        qb_nmi_aggiorna();
        return;
    }
    if (a < 0x4000) {                                                // speech_clock_dac_w
        uint8_t d = v;
        if (d < 0x40) d = 0x40;      // «prevent negative clock values»
        // «totally random guesswork; would like to get real measurements»
        vx_set_clock(&qs->vx, (uint32_t)(950000 + (d - 0xA0) * 5500));
        return;
    }
}

static void qb_audio_reset(void)
{
    qs->cpu6.read = qb_snd_r;
    qs->cpu6.write = qb_snd_w;
    // RIOT: costruttore + device_start + device_reset
    qs->pa_in = 0xFF; qs->pa_out = 0; qs->pa_ddr = 0; qs->pa7 = 1; qs->pa7_dir = 0;
    qs->pb_out = 0; qs->pb_ddr = 0;
    qs->ie_timer = false; qs->irq_timer = false; qs->ie_edge = false; qs->irq_edge = false;
    qs->timershift = 10; qs->timer_spinning = 0;
    qs->t_end = (uint64_t)256 << 10; qs->t_timeout = 0;
    qs->snd_cyc = 0; qs->snd_frac = 0;
    qb_riot_irq();
    qb_riot_edge();
    // Votrax: VOTRAX_SC01A(config, m_votrax, convert_speech_clock(0))
    vx_init(&qs->vx, qs->vox, (uint32_t)(950000 + (0x40 - 0xA0) * 5500));
    qs->nmi_linea = 0;
    qb_nmi_aggiorna();
    qs->dac = 0x80;
    qs->cmd_primo = true;
    m6502_reset(&qs->cpu6);
}

// Il prossimo comando della coda: si applica quando il 6502 arriva al suo
// istante. ⭐ Gli INTERVALLI fra un comando e l'altro sono quelli dell'8088
// (convertiti in cicli del 6502): il gioco manda il comando e poi un comando
// «nullo» per riarmare PA7, e se arrivassero insieme il 6502 non vedrebbe il
// primo. Il primo della serie si applica subito.
static void qb_cmd_prossimo(void)
{
    if (qs->cmd_pronto || qs->q_coda == qs->q_testa) return;
    __sync_synchronize();                          // l'indice letto PRIMA del dato
    const QbCmd e = qs->q[qs->q_coda % QB_CMDQ];
    qs->q_coda = qs->q_coda + 1;
    uint64_t quando = qs->snd_cyc;
    if (!qs->cmd_primo) {
        const uint64_t gap = (uint64_t)(uint32_t)(e.t - qs->cmd_t_prec) * QB_M2S_NUM / QB_M2S_DEN;
        const uint64_t dopo = qs->cmd_q_prec + gap;
        // se il ritardo accumulato supera ~1/4 di secondo si riallinea
        if (dopo > quando && dopo - quando < 220000) quando = dopo;
    }
    qs->cmd_primo = false;
    qs->cmd_t_prec = e.t;
    qs->cmd_q_prec = quando;
    qs->cmd_quando = quando;
    qs->cmd_val = e.v;
    qs->cmd_pronto = true;
}

static void qb_audio_block(void)
{
    for (int i = 0; i < AUD_CHUNK; i++) {
        // 1) il 6502 e la RIOT fino all'istante di questo campione
        qs->snd_frac += QB_SND_NUM;
        const uint32_t passi = qs->snd_frac / QB_SND_DEN;
        qs->snd_frac -= passi * QB_SND_DEN;
        const uint64_t fine = qs->snd_cyc + passi;
        while (qs->snd_cyc < fine) {
            qb_cmd_prossimo();
            if (qs->cmd_pronto && qs->snd_cyc >= qs->cmd_quando) {
                qb_cmd_applica(qs->cmd_val);
                qs->cmd_pronto = false;
            }
            qs->snd_cyc += (uint64_t)m6502_step(&qs->cpu6);
            if (qs->snd_cyc >= qs->t_end) qb_riot_avanza();
        }
        // 2) il Votrax al SUO ritmo (main/18), mediato sul periodo del campione
        float voce = qs->vx_ultimo;
        qs->vx_acc += qs->vx.mainclock;
        int n = 0; float somma = 0;
        while (qs->vx_acc >= 18u * AUD_RATE) {
            qs->vx_acc -= 18u * AUD_RATE;
            somma += (float)vx_campione(&qs->vx);
            n++;
            qb_nmi_aggiorna();                     // fine fonema -> A/R -> NMI
        }
        if (n) { voce = somma / (float)n; qs->vx_ultimo = voce; }
        // 3) mix (DAC unipolare 0..1 centrato, 0.20 + Votrax 0.80) e via la continua
        const float dac = ((float)qs->dac - 128.0f) / 255.0f;
        const float x = QB_MIX_DAC * dac + QB_MIX_VOX * voce;
        const float y = x - qs->hp_x1 + 0.995f * qs->hp_y1;
        qs->hp_x1 = x; qs->hp_y1 = y;
        int32_t v = (int32_t)(y * QB_GAIN);
        if (v >  32767) v =  32767;
        if (v < -32768) v = -32768;
        qs->aud_out[i * 2] = qs->aud_out[i * 2 + 1] = (int16_t)v;   // scheda MONO
    }
    audio_pce_write(qs->aud_out, AUD_CHUNK);
}

static void qb_audio_init(void)
{
    // ⛔⛔⛔ L'audio PRIMA del framebuffer ([[feedback_audio_muto_e_ram_interna]]).
    audio_pce_begin();
    qs->aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!qs->aud_out) qs->aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_SPIRAM);
    audio_ok = (qs->aud_out != nullptr);
}

static void qb_audio_task(void *arg)
{
    (void)arg;
    uint32_t respiro = 0;
    for (;;) {
        qb_audio_block();
        // rete di sicurezza: se l'audio va in ritardo la write non blocca piu'
        // e l'IDLE del core 0 morirebbe di fame ([[feedback_task_audio_indietro_watchdog]])
        if ((++respiro & 31) == 0) vTaskDelay(1);
    }
}

// ---------------------------------------------------------------- caricamento
static bool qb_load_all(char *err, size_t errlen)
{
    struct F { const char *p; size_t n; bool calda; };
    static const F FILES[] = {
        { "/sdcard/qbert/rom.bin", QB_ROM_SIZE, true  },
        { "/sdcard/qbert/snd.bin", QB_SND_SIZE, true  },
        { "/sdcard/qbert/bg.bin",  QB_BG_SIZE,  true  },
        { "/sdcard/qbert/vox.bin", QB_VOX_SIZE, false },
    };
    void *dst[4] = { nullptr };

    if (!sd_mount_ready()) { snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED")); return false; }

    for (int i = 0; i < 4; i++) {
        // ⭐ ROM dell'8088 e del 6502 e caratteri sono CALDI e piccoli: RAM INTERNA
        // ([[feedback_ottimizzare_contando_accessi]]).
        dst[i] = heap_caps_malloc(FILES[i].n, FILES[i].calda ? MALLOC_CAP_INTERNAL : MALLOC_CAP_SPIRAM);
        if (!dst[i]) dst[i] = heap_caps_malloc(FILES[i].n, MALLOC_CAP_SPIRAM);
        if (!dst[i]) { snprintf(err, errlen, TR("MEMORIA ESAURITA (%s)", "OUT OF MEMORY (%s)"), FILES[i].p); return false; }
        if (sd_read_exact(FILES[i].p, dst[i], FILES[i].n) != FILES[i].n) {
            snprintf(err, errlen, TR("MANCA/ERRATO %s", "MISSING/BAD %s"), FILES[i].p);
            return false;
        }
    }
    qs->rom = (uint8_t *)dst[0];
    qs->snd = (uint8_t *)dst[1];
    qs->bg  = (uint8_t *)dst[2];
    qs->vox = (uint8_t *)dst[3];
    return true;
}

// Gli sprite (32 KB) si caricano DOPO il framebuffer: ne leggono al massimo
// 64 x 256 pixel per quadro, contro i 61.440 del fondale scritti in `fb`.
static bool qb_load_spr(char *err, size_t errlen)
{
    qs->spr = (uint8_t *)heap_caps_malloc(QB_SPR_SIZE, MALLOC_CAP_INTERNAL);
    if (!qs->spr) qs->spr = (uint8_t *)heap_caps_malloc(QB_SPR_SIZE, MALLOC_CAP_SPIRAM);
    if (!qs->spr) { snprintf(err, errlen, TR("MEMORIA ESAURITA (spr.bin)", "OUT OF MEMORY (spr.bin)")); return false; }
    if (sd_read_exact("/sdcard/qbert/spr.bin", qs->spr, QB_SPR_SIZE) != QB_SPR_SIZE) {
        snprintf(err, errlen, TR("MANCA/ERRATO /sdcard/qbert/spr.bin", "MISSING/BAD /sdcard/qbert/spr.bin"));
        return false;
    }
    return true;
}

// Accensione della macchina: RAM, NVRAM a 1, 8088 e scheda sonora.
static void qb_macchina_reset(void)
{
    memset(memory, 0, QB_MEM_SIZE);
    memset(memory, 0xFF, 0x1000);          // nvram_device::DEFAULT_ALL_1
    for (int i = 0; i < 32; i++) qb_pal_w(i, 0);
    qb_bus_registra();
    necInit(0, i86_TYPE);                  // «really i8088, but v20 is compatible» (FBNeo)
    nec_bus_select(0); necCpuOpen(0); nec_reset(); necCpuClose();
    qs->run_resto = 0;
    qb_audio_reset();
}

// ---------------------------------------------------------------- messaggi
static void qb_text_direct(int x, int y, const char *s, uint16_t fg, int SCALA);

static void qb_fatal(const char *msg)
{
    lcd.clear_fb_black();
    for (int k = 0; k < 3; k++) {
        qb_text_direct(40, 240, "Q*BERT", 0xFFE0, 5);
        qb_text_direct(40, 320, msg, 0xF800, 3);
        qb_text_direct(40, 380, TR("START torna al menu", "START back to menu"), 0x8C51, 2);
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
//     stack del task audio             8.192   (Votrax: i filtri si ricalcolano in double)
//     QbStato (Votrax e coda compresi) ~2.000
//     memory[] (RAM emulata)          17.696
//     aud_out                            256
//     rom + snd + bg                  36.864   <- i buffer caldi da SD
//     fb (256x240x2)                 122.880   <- con ripiego in PSRAM
//     spr                             32.768   <- per ultimo, con ripiego in PSRAM
//     ------------------------------------------
//                                    237.040 byte su ~305.000
static void qb_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };

    if (!qb_stato_nuovo()) esp_restart();
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)QB_W * QB_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();
    // scritta di sistema: centrata sul PANNELLO, scala 6, come in tutti i giochi
    qb_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                   TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    memory = (uint8_t *)heap_caps_calloc(1, QB_MEM_SIZE, MALLOC_CAP_INTERNAL);
    if (!memory) qb_fatal(TR("RAM INTERNA ESAURITA", "INTERNAL RAM FULL"));

    if (!qb_load_all(err, sizeof(err))) qb_fatal(err);

#if QB_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    bt_input_begin();

    // La macchina si accende PRIMA del task audio (che legge la ROM del 6502 e
    // del Votrax) e il task si crea PRIMA del framebuffer: lo stack di un task
    // non ha ripiego in PSRAM e va servito per primo
    // ([[feedback_stack_task_prenotato_per_primo]]).
    qb_macchina_reset();
    qb_audio_init();
    if (audio_ok) {
        // ⚠️ La create si CONTROLLA.
        if (xTaskCreatePinnedToCore(qb_audio_task, "qb_audio", 8192,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            audio_ok = false;
    }

    fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    if (!fb || !gamebuf) qb_fatal(TR("MEMORIA VIDEO ESAURITA", "OUT OF VIDEO MEMORY"));
    memset(fb, 0, fb_sz); memset(gamebuf, 0, gb_sz);

    if (!qb_load_spr(err, sizeof(err))) qb_fatal(err);

    lcd.clear_fb_black();
    // ⭐ Se l'audio non e' partito, lo si DICE (una riga rossa per 3 s) invece
    // di restare muti senza una ragione ([[feedback_audio_muto_e_ram_interna]]).
    if (!audio_ok) {
        char m[64];
        snprintf(m, sizeof m, "AUDIO KO INT %uK MAX %uK",
                 (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                 (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
        qb_text_direct(40, 40, m, 0xF800, 3);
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
        for (int p = 0; p < passi; p++) qb_run_frame();

        qb_render();
        qb_scale();
        qb_flush();
        if (ppa_direct) qb_vol_bar_pannello();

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

void qbert_start(void)
{
    xTaskCreatePinnedToCore(qb_task, "qbert", 16384, nullptr, 5, nullptr, 1);
}

// ---------------------------------------------------------------- testo
static void qb_text_direct(int x, int y, const char *s, uint16_t fg, int SCALA)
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

// ============================================================================
// shinobi.cpp — Shinobi (Sega 1987) su CABINATONE ESP32-P4. Hardware SYSTEM 16A.
//
// Tutto verificato riga per riga su MAME master:
//   src/mame/sega/segas16a.cpp   (mappa, machine config, I/O, input)
//   src/mame/sega/segaic16.cpp   (tilemap 16A: formato tile, registri, pagine)
//   src/mame/sega/sega16sp.cpp   (sprite 16A: sega_sys16a_sprite_device::draw)
//
// ⭐ IL SET E' `shinobi` = System 16A **set 6, NON PROTETTO**:
//      GAME(1987, shinobi, 0, system16a, shinobi, ..., init_generic, ...
//           "Shinobi (set 6, System 16A) (unprotected)")
//    niente FD1094, niente MC-8123, nessuna chiave da procurarsi. E' il motivo
//    per cui questo porting e' possibile: i set 1..5 sono cifrati.
//
// CPU e clock (machine_config system16a):
//   main   68000 @ 10 MHz, vblank -> irq4_line_hold (autovector, IPL2 = IRQ4)
//   sound  Z80 @ 4 MHz + YM2151 @ 4 MHz
//   voce   N7751 (MCS-48) @ 6 MHz + i8243 + DAC 8 bit  -> vedi il blocco AUDIO
//   video  320x224 @ 60 Hz  (visarea 0..319 x 0..223)
//
// Mappa (system16a_map). ⚠️ i mirror NON sono decorativi: il vettore di reset
// mette SSP=0xFFFFFF00, che e' la work RAM 0xC70000 vista attraverso il mirror
// 0x38C000 (0xFFFF00 & ~0x38C000 = 0xC73F00). Senza i mirror il gioco muore
// alla prima PUSH.
//   000000-03ffff mirror 380000  ROM 68000 (256 KB)
//   400000-407fff mirror b88000  tile RAM  (8 pagine da 64x32 tile)
//   410000-410fff mirror b8f000  text RAM  (+ registri video da 0xE80)
//   440000-4407ff mirror 3bf800  sprite RAM (128 sprite da 8 word)
//   840000-840fff mirror 3bf000  palette RAM (2048 colori)
//   c40000-c43fff mirror 39c000  I/O (PPI 8255, input, DIP)
//   c60000-c6ffff                watchdog
//   c70000-c73fff mirror 38c000  work RAM (16 KB)
//
// ⭐ Il VIDEO e' stato validato OFFLINE prima di scrivere una riga di firmware:
// l'harness in _verify_gfx/shinobi_harness estrae VERBATIM il blocco marcato
// qui sotto e lo compila sul PC con Musashi, rendendo l'attract e il gioco in
// PNG. Quello che segue e' codice gia' visto funzionare, non un tentativo.
// ============================================================================
#include <Arduino.h>
#include "lingua.h"   // TR(): scritta di caricamento in italiano / inglese
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_memory_utils.h"   // esp_ptr_internal(): dice DOVE e' finito un buffer
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_cache.h"
#if __has_include("driver/ppa.h")
  #include "driver/ppa.h"
  #define SH_HAS_PPA 1
#else
  #define SH_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "sd_rom.h"
#include "input_bt.h"
#include "font8x8.h"
#include "audio_pce.h"
#include "cpus/z80/Z80.h"
#include "z80_bus.h"
extern "C" {
#include "cpus/i8048/i8048.h"       // N7751 della voce campionata
}
#include "i8048_bus.h"
#include "shinobi.h"

// YM2151 di Jarek Burczynski (versione vgmplay: dipende solo da mamedef.h).
// ⚠️ E' C puro: senza extern "C" i simboli verrebbero cercati decorati.
extern "C" {
#include "mamedef.h"      // ⚠️ PRIMA di ym2151.h: e' li' che stanno INT16 e
#include "ym2151.h"       //    stream_sample_t, da cui dipende il typedef SAMP
}

// Musashi e' C puro senza guardie __cplusplus.
extern "C" {
#include "cpus/m68k/m68k.h"
#include "cpus/m68k/m68kops.h"      // m68k_set_tables()
}
#include "m68k_bus.h"               // callback globali condivise con ghouls/outrun

extern jd9165_lcd lcd;

// bit gamepad (come chooser.cpp / input_bt.cpp)
#define B_LEFT  0x01
#define B_RIGHT 0x02
#define B_UP    0x04
#define B_DOWN  0x08
#define B_FIRE  0x10
#define B_START 0x20
#define B_COIN  0x40
#define B_EXTRA 0x80             // 2o pulsante (tasto B sui pad Xbox, via C6)

// ============================================================================
// ⬇⬇⬇  INIZIO BLOCCO ESTRATTO DALL'HARNESS  (mk_shinobi_harness.py)  ⬇⬇⬇
// Da qui fino al marcatore di FINE il codice viene preso VERBATIM e compilato
// sul PC. Non mettere qui dentro chiamate ad Arduino/ESP-IDF.
// ============================================================================

// ---------------------------------------------------------------- geometria
#define SH_W  320                // visarea 0*8 .. 40*8-1
#define SH_H  224                // visarea 0*8 .. 28*8-1

// ------------------------------------------------------------------- memoria
#define PRG_SIZE     0x40000     // ROM 68000
#define TILERAM_SIZE 0x8000      // 8 pagine da 64x32 word
#define TEXTRAM_SIZE 0x1000      // text + registri video
#define SPRRAM_SIZE  0x800       // 128 sprite x 8 word
#define PALRAM_SIZE  0x1000      // 2048 colori
#define WORKRAM_SIZE 0x4000      // 16 KB
#define TILEROM_SIZE 0x30000     // 3 bitplane da 64 KB
#define SPRROM_SIZE  0x80000     // word gia' little-endian (vedi romconv)
#define TILEPX_SIZE  (8192 * 64) // 8192 tile 8x8 espanse a 1 byte/pixel

static uint8_t  *prg     = 0;
static uint8_t  *tileram = 0, *textram = 0, *sprram = 0, *palram = 0, *workram = 0;
static uint8_t  *tilerom = 0;    // 3 piani grezzi
static uint8_t  *tilepx  = 0;    // tile espanse, 1 byte/pixel
static uint16_t *sprrom  = 0;    // sprite: word native
static uint16_t *sprbuf  = 0;    // istantanea della sprite RAM a fine quadro
static uint16_t *fb      = 0;    // framebuffer nativo 320x224
static uint8_t  *prio    = 0;    // priorita' per pixel (come screen.priority())
static uint16_t *pal565  = 0;    // 2048 colori normali
static uint16_t *pal565e = 0;    // 2048 colori "effects" (shadow / hilight)
static uint8_t   tile_blank[8192 / 8];

// ---- stato dell'hardware -------------------------------------------------
static uint8_t  ppi[4]      = { 0, 0, 0, 0 };  // i8255: porte A,B,C + control
static uint8_t  video_ctrl  = 0;    // porta B: bit4 display enable, bit7 flip
static bool     colscroll   = false;// porta C bit2 (attivo BASSO)
static bool     rowscroll   = false;// porta C bit1 (attivo BASSO)
static bool     pal_dirty   = true;
static uint8_t  in_service = 0xFF, in_p1 = 0xFF, in_p2 = 0xFF;
static uint8_t  dsw1 = 0xFF, dsw2 = 0xFF;

// ============================================================ mappa memoria
// ⚠️ I mirror si applicano con `a & ~mirror`: e' esattamente cio' che fa
// address_map_bank di MAME. Farlo con dei semplici confronti di intervallo
// funzionerebbe per il 99% degli accessi e romperebbe lo stack (vedi SSP).
static inline uint8_t *sh_area(uint32_t a, uint32_t *off)
{
    a &= 0xFFFFFF;
    uint32_t m;
    m = a & ~0x38C000u; if (m >= 0xC70000 && m < 0xC74000) { *off = m - 0xC70000; return workram; }
    m = a & ~0x380000u; if (m < 0x040000)                  { *off = m;            return prg;     }
    m = a & ~0xB8F000u; if (m >= 0x410000 && m < 0x411000) { *off = m - 0x410000; return textram; }
    m = a & ~0xB88000u; if (m >= 0x400000 && m < 0x408000) { *off = m - 0x400000; return tileram; }
    m = a & ~0x3BF800u; if (m >= 0x440000 && m < 0x440800) { *off = m - 0x440000; return sprram;  }
    m = a & ~0x3BF000u; if (m >= 0x840000 && m < 0x841000) { *off = m - 0x840000; return palram;  }
    return 0;
}

// ------------------------------------------------------------------- I/O
// standard_io_r/w di segas16a.cpp. offset di WORD mascherato a 0x3fff/2, poi
//   0x0000 -> PPI 8255 (4 registri)
//   0x1000 -> SERVICE / P1 / (inutilizzata) / P2
//   0x2000 -> DSW1 / DSW2
#define IS_IO(a) (((a) & ~0x39C000u) >= 0xC40000 && ((a) & ~0x39C000u) < 0xC44000)

// ⭐ Il Z80 sonoro sta su un ALTRO CORE e avanza a blocchi: con un solo latch il
// secondo comando di una coppia ravvicinata verrebbe perso. E' lo stesso caso di
// Out Run (48% di comandi persi con il latch singolo), quindi si usa la stessa
// cura gia' provata su hardware: una FIFO piccola. Non e' cio' che fa la scheda,
// ed e' voluto: compensa la granularita' con cui interlacciamo le CPU.
#define SND_FIFO_SZ 32                       // potenza di 2
static volatile uint8_t  snd_fifo[SND_FIFO_SZ];
static volatile uint16_t snd_fifo_w = 0, snd_fifo_r = 0;
static volatile uint8_t  soundlatch = 0;
static volatile bool     snd_nmi_pending = false;
static uint32_t snd_cmds = 0, snd_lost = 0;

static void snd_latch_write(uint8_t v)
{
    const uint16_t w = snd_fifo_w, nxt = (uint16_t)((w + 1) & (SND_FIFO_SZ - 1));
    if (nxt == snd_fifo_r) { snd_lost++; return; }
    snd_fifo[w] = v;
    __sync_synchronize();
    snd_fifo_w = nxt;
    snd_cmds++;
}

// ⭐⭐ /OBF: e' il PPI a generarlo, non il gioco. Vedi il blocco sh_ppi_w.
// Vive qui perche' lo alza il 68000 (scrittura porta A) e lo abbassa il Z80
// sonoro, che gira su un ALTRO CORE: dev'essere volatile.
static volatile bool ppi_obf_low = false;

static uint8_t snd_latch_read(void)
{
    const uint16_t r = snd_fifo_r;
    if (r == snd_fifo_w) { ppi_obf_low = false; return soundlatch; }
    soundlatch = snd_fifo[r];
    __sync_synchronize();
    snd_fifo_r = (uint16_t)((r + 1) & (SND_FIFO_SZ - 1));
    if (snd_fifo_r == snd_fifo_w) ppi_obf_low = false;   // coda vuota: /OBF alto
    return soundlatch;
}

// PPI 8255 in modo 0: le porte sono tutte in USCITA, quindi la lettura
// restituisce l'ultimo valore scritto (e' cosi' che si comporta il chip).
static uint32_t ppi_nmi_count = 0;       // fronti di NMI generati (misura)
static uint32_t ppi_bsr_count = 0;       // scritture in modo Bit Set/Reset

static void sh_ppi_w(int port, uint8_t v)
{
    if (port > 3) return;

    // ⚠️⚠️ REGISTRO DI CONTROLLO: due modi DIVERSI, e ignorare il secondo
    // avrebbe tolto tutto l'audio.
    //   bit7 = 1 -> "mode set": configura le porte e, come fa il chip vero,
    //               AZZERA le uscite.
    //   bit7 = 0 -> "Bit Set/Reset": accende o spegne UN SOLO bit della porta C
    //               (bit 1-3 = quale, bit 0 = valore). E' il modo classico con
    //               cui una scheda pilota una linea di handshake come /NMI:
    //               trattandolo come una scrittura qualunque, il fronte non
    //               sarebbe mai arrivato al Z80 sonoro.
    if (port == 3) {
        if (v & 0x80) {
            ppi[3] = v;
            ppi[0] = ppi[1] = ppi[2] = 0;    // il chip azzera le uscite
            video_ctrl = 0;
            colscroll = rowscroll = true;    // D2/D1 a 0 = attivi (sono bassi)
            return;
        }
        ppi_bsr_count++;
        const int bit = (v >> 1) & 7;
        const uint8_t nv = (uint8_t)((v & 1) ? (ppi[2] | (1 << bit))
                                             : (ppi[2] & ~(1 << bit)));
        sh_ppi_w(2, nv);                     // rifa' gli effetti collaterali
        return;
    }

    ppi[port] = v;
    if (port == 0) {
        // ⭐⭐ PORTA A = comando al Z80 sonoro, **in MODO 2** (handshake).
        // La control word che il gioco scrive e' 0xC0: bit 6-5 = 10 = modo 2
        // per il gruppo A, cioe' porta A con handshake completo, dove i bit
        // ALTI della porta C non li scrive il software ma li genera il chip:
        //   PC7 = /OBF  (basso appena si scrive la porta A)
        //   PC6 = /ACK  (lo abbassa chi legge il dato)
        //   PC5 = IBF · PC4 = /STB · PC3 = INTR
        // Ed e' /OBF a pilotare l'NMI del sonoro (misc_control/tilemap_sound_w
        // di segas16a.cpp descrive proprio questi segnali).
        // ⛔ Trattando la porta C come una normale uscita — cioe' aspettando
        // che sia il GIOCO a impulsare il bit 7 — l'NMI non sarebbe MAI
        // arrivato: l'harness ha misurato **0 NMI in 900 quadri** a fronte di
        // 29 comandi scritti. Sul device sarebbe stato silenzio totale, senza
        // un solo sintomo utile a capirne il motivo.
        snd_latch_write(v);
        ppi_obf_low = true;
        snd_nmi_pending = true;
        ppi_nmi_count++;
        return;
    }
    if (port == 1) {                     // porta B -> misc_control_w
        video_ctrl = v;                  // bit7 flip schermo, bit4 display enable
        return;
    }
    // porta C -> tilemap_sound_w. In modo 2 la scrittura software vale solo per
    // i bit BASSI: D2 SCONT1, D1 SCONT0, D0 mute dell'amplificatore.
    // D2/D1 = abilitazione column/row scroll, ATTIVE BASSE.
    colscroll = !(v & 0x04);
    rowscroll = !(v & 0x02);
}

static uint16_t sh_io_r(uint32_t a)
{
    const uint32_t off = (a & 0x3FFE) >> 1;      // offset di WORD
    switch (off & 0x1800) {
        // porta C: i bit alti li da' l'handshake del chip, non la RAM del PPI
        case 0x0000: return ((off & 3) == 2)
                          ? (uint8_t)((ppi[2] & 0x7F) | (ppi_obf_low ? 0x00 : 0x80))
                          : ppi[off & 3];
        case 0x0800: {
            static const uint8_t *const sys[4] = { &in_service, &in_p1, 0, &in_p2 };
            const uint8_t *p = sys[off & 3];
            return p ? *p : 0xFF;
        }
        case 0x1000: return (off & 1) ? dsw2 : dsw1;
    }
    return 0xFFFF;
}

static void sh_io_w(uint32_t a, uint16_t v, bool byte_lo)
{
    const uint32_t off = (a & 0x3FFE) >> 1;
    if ((off & 0x1800) == 0x0000) sh_ppi_w(off & 3, (uint8_t)(byte_lo ? v : (v & 0xFF)));
}

// ---- IDLE-SKIP -----------------------------------------------------------
// ⭐⭐⭐ LA LEVA DI VELOCITA' DI QUESTO GIOCO, e non e' stata indovinata: l'ha
// indicata l'ISTOGRAMMA DEI PC dell'harness (`mk_shinobi_harness.py 900`), che
// il file aveva gia' pronto. Il numero, su 900 quadri:
//     003526 x 4.802.345      003528 x 4.802.343      il terzo: x 203.008
// cioe' **due indirizzi da soli valgono il 67,8% di TUTTE le istruzioni
// eseguite** (14.159.417 in 900 quadri = 15.732 per quadro). E li' dentro, nella
// ROM vera, c'e' scritto:
//     003526:  4A 38 F0 1C     TST.B  ($FFF01C).w
//     00352A:  67 FA           BEQ.S  $3526
// cioe' **il 68000 aspetta il vblank girando su un flag in RAM di lavoro**
// (0xFFF01C attraverso il mirror = 0xC7301C), 5.336 volte per quadro.
//
// ⭐ PERCHE' SALTARE E' ESATTO, e qui piu' che altrove:
// quel flag lo puo' cambiare **soltanto il 68000 stesso**, dentro il proprio
// gestore di IRQ4. Shinobi ha UNA sola CPU sul bus principale — il Z80 sonoro
// vive dietro il PPI e non vede la work RAM. Quindi, finche' l'interrupt non
// arriva, NIENTE al mondo puo' far uscire la CPU da quel ciclo: i cicli che si
// saltano sono tutti e soli quelli che passerebbe a girare a vuoto.
// (Su BATSUGUN la stessa cura era corretta per un motivo piu' debole — il bit
// non cambiava DENTRO la fetta; qui non puo' cambiare affatto.)
//
// Il contatore conta le letture CONSECUTIVE e si azzera a ogni SCRITTURA (un
// ciclo d'attesa non ne fa nessuna) e all'inizio di ogni quadro.
#ifndef SH_IDLE_SKIP
#define SH_IDLE_SKIP 1
#endif
// ⭐⭐ LA SOGLIA E' 256, E NON E' IL MASSIMO RISPARMIO: e' il punto migliore del
// compromesso, MISURATO. `mk_shinobi_harness.py` confronta l'IMPRONTA DI OGNI
// QUADRO con e senza, su due copioni diversi (900 quadri di attract e 2.500 di
// partita con attacchi):
//
//   soglia | cicli 68000/quadro | % di 166.667 | quadri diversi su 2.500
//   -------|--------------------|--------------|------------------------
//   spento |      166.672       |     100%     |          -
//      64  |       61.279       |      37%     |          0
//   **256**|     **65.321**     |    **39%**   |        **0**
//    1024  |       81.477       |      49%     |          0
//
// ⭐ Qui, a differenza di BATSUGUN, e' ESATTO a **tutte** le soglie: zero quadri
// diversi e insieme delle 2.136 immagini distinte IDENTICO. E' la conseguenza
// del fatto che quel flag lo puo' scrivere soltanto il 68000 stesso.
// 👉 Allora perche' 256 e non 64, che risparmierebbe un altro 2%? Perche' quel
// 2% non paga il rischio: piu' alta e' la soglia, piu' si sta lontani dal caso
// — non visto in 3.400 quadri ma non impossibile — di un ciclo di lavoro vero
// che rilegge la stessa cella tante volte di fila. Si sceglie il compromesso,
// non l'estremo ([[feedback_ottimizzare_contando_accessi]], caso Batsugun).
#ifndef SH_IDLE_SOGLIA
#define SH_IDLE_SOGLIA 256
#endif
// ⛔⛔ E LA PRIMA STESURA ERA SBAGLIATA, in un modo che vale la pena scrivere.
// Contava TUTTE le letture del bus, azzerandosi solo sulle scritture — come fa
// Batsugun. Ma li' il contatore sta su UNA funzione sola (`bt_in_vblank`),
// mentre qui stava sulle callback generiche: e **Musashi legge anche gli OPCODE
// dal bus** (`m68ki_read_imm_16` passa da `m68k_read_memory_16`). Quindi
// contava una istruzione qualunque, e un tratto di codice normale lungo 1024
// istruzioni senza scritture faceva scattare il salto.
// Misura del disastro, presa dall'harness PRIMA di qualunque flash: il 68000
// eseguiva il **2% dei cicli** e delle **536 immagini distinte** dell'attract ne
// restavano **39**.
//
// ✅ La firma giusta e' piu' stretta e descrive esattamente il ciclo trovato:
// **letture consecutive dello STESSO indirizzo, dentro la RAM DI LAVORO**.
// I fetch degli opcode vengono dalla ROM e da indirizzi sempre diversi, quindi
// non contano; il codice normale che legge la work RAM salta da un indirizzo
// all'altro (e scrive) e azzera il contatore da solo.
#if SH_IDLE_SKIP
static uint32_t sh_idle_addr = 0xFFFFFFFFu;
static int      sh_idle_letture = 0;
#define SH_IDLE_AZZERA()  do { sh_idle_letture = 0; sh_idle_addr = 0xFFFFFFFFu; } while (0)
static inline void sh_idle_leggi(uint32_t a)
{
    if (a != sh_idle_addr) { sh_idle_addr = a; sh_idle_letture = 0; return; }
    if (++sh_idle_letture >= SH_IDLE_SOGLIA) { sh_idle_letture = 0; m68k_end_timeslice(); }
}
#else
#define SH_IDLE_AZZERA()  ((void)0)
static inline void sh_idle_leggi(uint32_t a) { (void)a; }
#endif

// ---- callback del bus per Musashi ---------------------------------------
static inline uint32_t sh_rd16(uint32_t a)
{
    uint32_t off;
    uint8_t *p = sh_area(a, &off);
    if (p) {
        if (p == workram) sh_idle_leggi(a);
        return ((uint32_t)p[off] << 8) | p[off + 1];
    }
    if (IS_IO(a)) { const uint16_t v = sh_io_r(a); return (uint16_t)((v << 8) | v); }
    return 0xFFFF;                       // watchdog e buchi: unmap_value_high
}

static inline void sh_wr16(uint32_t a, uint32_t v)
{
    uint32_t off;
    uint8_t *p = sh_area(a, &off);
    if (p) {
        if (p == prg) return;            // la ROM non si scrive
        p[off] = (uint8_t)(v >> 8); p[off + 1] = (uint8_t)v;
        if (p == palram) pal_dirty = true;
        return;
    }
    if (IS_IO(a)) sh_io_w(a, (uint16_t)v, true);
}

static unsigned int sh_r8(unsigned int a)
{
    uint32_t off;
    uint8_t *p = sh_area(a, &off);
    if (p) {
        if (p == workram) sh_idle_leggi(a);
        return p[off];
    }
    if (IS_IO(a)) return (uint8_t)sh_io_r(a);
    return 0xFF;
}
static unsigned int sh_r16(unsigned int a) { return sh_rd16(a); }
static unsigned int sh_r32(unsigned int a) { return (sh_rd16(a) << 16) | sh_rd16(a + 2); }

static void sh_w8(unsigned int a, unsigned int v)
{
    SH_IDLE_AZZERA();
    uint32_t off;
    uint8_t *p = sh_area(a, &off);
    if (p) {
        if (p == prg) return;
        p[off] = (uint8_t)v;
        if (p == palram) pal_dirty = true;
        return;
    }
    // ⚠️ Il PPI si scrive a BYTE (il gioco fa MOVE.B): passando da una
    // lettura-modifica-scrittura della word si perderebbe quale byte e' stato
    // scritto, e la porta A (soundlatch) prenderebbe il valore sbagliato.
    if (IS_IO(a)) sh_io_w(a, (uint16_t)v, true);
}
static void sh_w16(unsigned int a, unsigned int v) { SH_IDLE_AZZERA(); sh_wr16(a, v); }
static void sh_w32(unsigned int a, unsigned int v) { SH_IDLE_AZZERA(); sh_wr16(a, v >> 16); sh_wr16(a + 2, v); }

// irq4_line_hold: la linea si spegne all'ACK (in MAME lo fa il device stesso a
// fine gestore). Senza, il 68000 rientrerebbe nel gestore all'infinito.
static int sh_int_ack(int level)
{
    (void)level;
    m68k_set_irq(0);
    return M68K_INT_ACK_AUTOVECTOR;
}

static const M68kBus SH_BUS = {
    sh_r8, sh_r16, sh_r32, sh_w8, sh_w16, sh_w32, sh_int_ack
};

// ============================================================ palette
// sega_16bit_common_base::palette_init/paletteram_w (segaic16.cpp:396).
// Ogni componente ha 5 bit su una rete di resistori:
//   bit0 3.9K, bit1 2K, bit2 1K, bit3 1K/2, bit4 1K/4
// piu' un sesto ramo da 470 ohm pilotato da un buffer tri-state, comandato dal
// bit 15 della entry: tri-state = colore normale, pull-down = SHADOW (piu'
// scuro), pull-up = HILIGHT (piu' chiaro).
// Qui le tre curve si tabulano una volta sola sui 32 livelli: e' la stessa
// formula di compute_resistor_weights (scaler automatico perche' il massimo
// dia 255), non un'approssimazione lineare.
static uint8_t lvl_normal[32], lvl_shadow[32], lvl_hilight[32];

static void sh_init_levels(void)
{
    // conduttanze in 1/kohm, nell'ordine dei bit 0..4
    static const float w[5] = { 1.0f/3.9f, 1.0f/2.0f, 1.0f/1.0f, 2.0f/1.0f, 4.0f/1.0f };
    const float w470 = 1.0f / 0.47f;             // sesto ramo
    float sum_n = 0.0f;
    for (int i = 0; i < 5; i++) sum_n += w[i];
    const float sum_s = sum_n + w470;
    for (int v = 0; v < 32; v++) {
        float s = 0.0f;
        for (int i = 0; i < 5; i++) if (v & (1 << i)) s += w[i];
        lvl_normal[v]  = (uint8_t)(255.0f * s / sum_n + 0.5f);
        lvl_shadow[v]  = (uint8_t)(255.0f * s / sum_s + 0.5f);
        lvl_hilight[v] = (uint8_t)(255.0f * (s + w470) / sum_s + 0.5f);
    }
}

static inline uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

// Formato della entry (word big-endian nella palette RAM):
//   sBGR BBBB GGGG RRRR
//   x000 4321 4321 4321
// cioe' i 4 bit BASSI di ogni componente stanno nei nibble, e il bit PIU' BASSO
// (il "1" della scala a 5 bit) arriva dai bit 12/13/14.
static void sh_build_palette(void)
{
    if (!pal_dirty) return;
    pal_dirty = false;
    for (int i = 0; i < PALRAM_SIZE / 2; i++) {
        const uint32_t v = ((uint32_t)palram[i * 2] << 8) | palram[i * 2 + 1];
        const uint8_t r = (uint8_t)(((v >> 12) & 0x01) | ((v << 1) & 0x1E));
        const uint8_t g = (uint8_t)(((v >> 13) & 0x01) | ((v >> 3) & 0x1E));
        const uint8_t b = (uint8_t)(((v >> 14) & 0x01) | ((v >> 7) & 0x1E));
        pal565[i]  = rgb565(lvl_normal[r], lvl_normal[g], lvl_normal[b]);
        pal565e[i] = (v & 0x8000)
                   ? rgb565(lvl_hilight[r], lvl_hilight[g], lvl_hilight[b])
                   : rgb565(lvl_shadow[r],  lvl_shadow[g],  lvl_shadow[b]);
    }
}

// ============================================================ grafica
// Espansione UNA TANTUM delle 8192 tile 8x8 a 3 bitplane -> 1 byte/pixel, piu'
// la mappa "tile interamente trasparente" (1 bit per tile): saltare quelle
// costa niente ed e' equivalente per costruzione, il disegno le scartava
// comunque pixel per pixel.
static void sh_expand_tiles(void)
{
    memset(tile_blank, 0, sizeof(tile_blank));
    for (uint32_t n = 0; n < 8192; n++) {
        uint8_t any = 0;
        for (int y = 0; y < 8; y++) {
            const uint32_t o = n * 8 + y;
            const uint8_t b0 = tilerom[0x00000 + o];
            const uint8_t b1 = tilerom[0x10000 + o];
            const uint8_t b2 = tilerom[0x20000 + o];
            uint8_t *d = tilepx + (size_t)n * 64 + y * 8;
            for (int x = 0; x < 8; x++) {
                const uint8_t m = (uint8_t)(0x80 >> x);
                d[x] = (uint8_t)((b0 & m ? 1 : 0) | (b1 & m ? 2 : 0) | (b2 & m ? 4 : 0));
                any |= d[x];
            }
        }
        if (!any) tile_blank[n >> 3] |= (uint8_t)(1 << (n & 7));
    }
}

static inline uint16_t sh_tw(const uint8_t *ram, uint32_t off)   // word big-endian
{
    return (uint16_t)(((uint16_t)ram[off] << 8) | ram[off + 1]);
}

// ============================================================ tilemap 16A
// Registri, TUTTI dentro la text RAM (segaic16.cpp, blocco "Hang On/System
// 16A-style tilemaps"). `which`: 0 = FOREGROUND, 1 = BACKGROUND.
//   0xFF8 + 2*which   scroll X   (9 bit)
//   0xF24 + 2*which   scroll Y   (8 bit)
//   0xE9E - 2*which   selezione pagine (4 nibble da 3 bit)
//   0xF80 + 4*riga + 2*which   row scroll  (per 8 righe di schermo)
//   0xF30 + 4*col  + 2*which   column scroll (per 16 pixel di colonna)
// La tilemap virtuale e' 2x2 pagine da 64x32 tile = 1024x512 pixel, con
// avvolgimento. L'offset orizzontale e' **0xC8** (200 px): sul System 16B e su
// Out Run e' 0xC0, ed e' il tipo di dettaglio che sposta tutto lo sfondo di 8
// pixel se lo si prende dal driver sbagliato.
#define TM_XOFS 0xC8

static void sh_draw_tilemap(int which, uint8_t pri_cat0, uint8_t pri_cat1, bool opaque)
{
    uint16_t pages = sh_tw(textram, 0xE9E - 2 * which);
    // le pagine sono scambiate lungo X, e sono 8 (3 bit per nibble)
    pages = (uint16_t)(((pages >> 4) & 0x0707) | ((pages << 4) & 0x7070));

    const int base_x = sh_tw(textram, 0xFF8 + 2 * which) & 0x1FF;
    const int base_y = sh_tw(textram, 0xF24 + 2 * which) & 0x0FF;

    // ---- segmenti orizzontali: dipendono solo dallo scroll X della riga.
    // Con il row scroll cambiano riga per riga, altrimenti si calcolano una
    // volta sola per quadro (e' la lezione di or_draw_tilemap: i confini di
    // tile cadono su multipli di 8 e dentro un segmento pagina e tile non
    // cambiano mai, quindi il ciclo per pixel puo' uscire dal caso generale).
    struct seg_t { int16_t x, fx, run, tx; uint8_t qx; };
    seg_t seg[SH_W / 8 + 2];
    int nseg = 0;
    int seg_scrollx = -1;

    for (int y = 0; y < SH_H; y++) {
        int scrollx = base_x, scrolly = base_y;
        if (rowscroll) scrollx = sh_tw(textram, 0xF80 + (y / 8) * 4 + 2 * which) & 0x1FF;

        const int effx = (TM_XOFS - scrollx) & 0x3FF;
        if (effx != seg_scrollx) {
            nseg = 0;
            for (int x = 0; x < SH_W; ) {
                const int sx = (x + effx) & 0x3FF;
                const int fx = sx & 7;
                int run = 8 - fx;
                if (x + run > SH_W) run = SH_W - x;
                seg[nseg].x   = (int16_t)x;
                seg[nseg].fx  = (int16_t)fx;
                seg[nseg].run = (int16_t)run;
                seg[nseg].tx  = (int16_t)((sx >> 3) & 63);
                seg[nseg].qx  = (uint8_t)((sx & 0x200) ? 1 : 0);
                nseg++; x += run;
            }
            seg_scrollx = effx;
        }

        uint16_t *dst = fb + (size_t)y * SH_W;
        uint8_t  *pdt = prio + (size_t)y * SH_W;

        for (int i = 0; i < nseg; i++) {
            // column scroll: ogni colonna da 16 px ha il suo scroll verticale
            int sy;
            if (colscroll) {
                const int col = seg[i].x >> 4;
                const int cs  = sh_tw(textram, 0xF30 + col * 4 + 2 * which) & 0xFF;
                sy = (y + cs) & 0x1FF;
            } else {
                sy = (y + scrolly) & 0x1FF;
            }
            const int ty = (sy >> 3) & 31, py = sy & 7;
            const int qy = (sy & 0x100) ? 2 : 0;

            const int page = (pages >> ((qy | seg[i].qx) * 4)) & 0x07;
            const uint32_t o = (uint32_t)page * 4096 + (uint32_t)(ty * 64 + seg[i].tx) * 2;
            const uint16_t e = sh_tw(tileram, o);

            // formato tile System 16A (tilemap_16a_tile_info):
            //   code  = ((data >> 1) & 0x1000) | (data & 0xfff)     13 bit
            //   color = (data >> 5) & 0x7f                          7 bit -> x8 pen
            //   categoria (priorita' contro gli sprite) = bit 12
            const uint32_t tn = (uint32_t)(((e >> 1) & 0x1000) | (e & 0x0FFF));
            const uint8_t  pv = (e & 0x1000) ? pri_cat1 : pri_cat0;
            const bool blank  = (tile_blank[tn >> 3] >> (tn & 7)) & 1;

            uint16_t *d = dst + seg[i].x;
            uint8_t  *q = pdt + seg[i].x;

            if (blank) {
                // tile tutta trasparente: in modalita' opaca va comunque
                // riempita con la pen 0 della sua tavolozza, altrimenti
                // resterebbe il colore del quadro precedente.
                if (opaque) {
                    const uint16_t c0 = pal565[((e >> 5) & 0x7F) * 8];
                    for (int k = 0; k < seg[i].run; k++) d[k] = c0;
                }
                continue;
            }

            const uint8_t  *s   = tilepx + (size_t)tn * 64 + py * 8 + seg[i].fx;
            const uint16_t *pal = pal565 + ((e >> 5) & 0x7F) * 8;
            for (int k = 0; k < seg[i].run; k++) {
                const uint8_t p = s[k];
                if (p) { d[k] = pal[p]; q[k] = pv; }
                else if (opaque) d[k] = pal[0];
            }
        }
    }
}

// ============================================================ text layer
// tilemap_16a_text_info: code = data & 0xff, color = (data>>8)&7,
// categoria = bit 11. La mappa e' larga 64 colonne ma sullo schermo da 320 px
// ne entrano 40: lo scrolldx del driver e' **-192**, cioe' le colonne visibili
// sono le ULTIME (24..63). Leggendo dalla 0, tutto il testo esce spostato.
#define TEXT_COL0 24

static void sh_draw_text(uint8_t pri_cat0, uint8_t pri_cat1)
{
    for (int ty = 0; ty < 28; ty++) {
        const int y0 = ty * 8;
        for (int tx = 0; tx < 40; tx++) {
            const uint32_t o = (uint32_t)(ty * 64 + TEXT_COL0 + tx) * 2;
            const uint16_t e = sh_tw(textram, o);
            const uint32_t tn = e & 0xFF;
            if ((tile_blank[tn >> 3] >> (tn & 7)) & 1) continue;
            const uint16_t *pal = pal565 + ((e >> 8) & 0x07) * 8;
            const uint8_t   pv  = (e & 0x0800) ? pri_cat1 : pri_cat0;
            const uint8_t  *src = tilepx + (size_t)tn * 64;
            const int x0 = tx * 8;
            for (int y = 0; y < 8; y++) {
                const uint8_t *s = src + y * 8;
                uint16_t *d = fb   + (size_t)(y0 + y) * SH_W + x0;
                uint8_t  *q = prio + (size_t)(y0 + y) * SH_W + x0;
                for (int x = 0; x < 8; x++) {
                    const uint8_t p = s[x];
                    if (p) { d[x] = pal[p]; q[x] = pv; }
                }
            }
        }
    }
}

// ============================================================ sprite 16A
// sega_sys16a_sprite_device::draw, trascritto riga per riga.
//   +0  bbbbbbbb tttttttt   ultima e prima scanline, MENO 1
//   +2  -------x xxxxxxxx   X (la posizione 0xBD e' la colonna 0 dello schermo)
//   +4  pppppppp pppppppp   pitch con segno fra una scanline e l'altra
//   +6  f------- --------   flip orizzontale
//       -ooooooo oooooooo   offset dentro il banco
//   +8  --cccccc --------   tavolozza
//       -------- -bbb----   banco
//       -------- ------pp   priorita'
//
// ⭐ Il "difetto di progetto" che va emulato: l'indirizzo e' a 16 bit ma solo i
// 15 bassi indirizzano; il bit alto E' il flag di verso. Se l'indirizzo trabocca
// durante il disegno, la lettura prosegue AL CONTRARIO — e diversi giochi ci
// contano per rendere sprite a inizio banco.
// Origine: set_local_origin(189, -1) -> x schermo = x - 189, y schermo = y + 1.
#define SPR_XOFS 189
#define SPR_YOFS (-1)

// Quanti pixel di sprite chiedono l'effetto ombra/luce (colore == 0x3F)? Serve
// a decidere se vale la pena renderizzare per INDICE di tavolozza invece che
// direttamente in RGB565: l'effetto, per come lo fa l'hardware, sostituisce il
// colore GIA' presente sotto con la sua variante scura/chiara, cosa che in
// RGB565 non si puo' fare. Contatore, non ipotesi.
static uint32_t spr_shadow_px = 0;

static void sh_draw_sprites(void)
{
    const int numbanks = SPRROM_SIZE / 0x10000;      // 8

    for (int idx = 0; idx < SPRRAM_SIZE / 16; idx++) {
        uint16_t *data = sprbuf + idx * 8;

        int bottom = data[0] >> 8;
        if (bottom > 0xF0) break;                     // fine lista
        int top    = data[0] & 0xFF;
        const int xpos = data[1] & 0x1FF;
        const int pitch = (int16_t)data[2];
        uint16_t addr = data[3];
        const int colpri = (int)((((data[4] >> 8) & 0x3F) << 4) | ((data[4] & 0x03) << 10));
        int bank = (data[4] >> 4) & 0x07;

        if (top >= bottom) continue;
        bank %= numbanks;
        const uint16_t *spritedata = sprrom + 0x8000 * bank;

        for (int y = top; y < bottom; y++) {
            addr = (uint16_t)(addr + pitch);

            const int sy = y + 1 + SPR_YOFS + 1;      // vedi nota sull'origine
            const int scr_y = y - SPR_YOFS;           // = y + 1
            (void)sy;
            if (scr_y < 0 || scr_y >= SH_H) continue;

            uint16_t *dest = fb   + (size_t)scr_y * SH_W;
            uint8_t  *pdt  = prio + (size_t)scr_y * SH_W;
            uint32_t cur = addr;
            int x = xpos;
            int pix = 0;

            if (!(addr & 0x8000)) {                   // verso normale
                cur = (uint32_t)(uint16_t)(addr - 1);
                for (; ((xpos - x) & 0x1FF) != 1; ) {
                    cur = (cur + 1) & 0xFFFF;
                    const uint16_t pixels = spritedata[cur & 0x7FFF];
                    for (int n = 0; n < 4; n++) {
                        pix = (pixels >> (12 - 4 * n)) & 0xF;
                        const int sx = x - SPR_XOFS;
                        if ((unsigned)sx < SH_W && pix != 0 && pix != 15) {
                            const int p = colpri >> 10;
                            if ((1 << p) > pdt[sx]) {
                                // colore 0x3F = ombra/luce: l'hardware sostituisce
                                // il colore SOTTOSTANTE con la sua variante, non
                                // disegna un colore proprio (vedi il contatore).
                                if (((colpri | pix) & 0x3F0) == 0x3F0) spr_shadow_px++;
                                else dest[sx] = pal565[0x400 | ((colpri | pix) & 0x3FF)];
                            }
                        }
                        x++;
                    }
                    if (pix == 15) break;
                }
            } else {                                  // verso invertito
                cur = (uint32_t)(uint16_t)(addr + 1);
                for (; ((xpos - x) & 0x1FF) != 1; ) {
                    cur = (cur - 1) & 0xFFFF;
                    const uint16_t pixels = spritedata[cur & 0x7FFF];
                    for (int n = 0; n < 4; n++) {
                        pix = (pixels >> (4 * n)) & 0xF;
                        const int sx = x - SPR_XOFS;
                        if ((unsigned)sx < SH_W && pix != 0 && pix != 15) {
                            const int p = colpri >> 10;
                            if ((1 << p) > pdt[sx]) {
                                if (((colpri | pix) & 0x3F0) == 0x3F0) spr_shadow_px++;
                                else dest[sx] = pal565[0x400 | ((colpri | pix) & 0x3FF)];
                            }
                        }
                        x++;
                    }
                    if (pix == 15) break;
                }
            }
            addr = (uint16_t)addr;
        }
    }
}

// ============================================================ un quadro video
// screen_update di segas16a.cpp, nell'ordine esatto:
//   BG opaco (cat 0 poi cat 1)   -> nessuna priorita'
//   BG di nuovo, solo per marcare le priorita': cat0 = 0x01, cat1 = 0x02
//   FG: cat0 = 0x02, cat1 = 0x04
//   TESTO: cat0 = 0x04, cat1 = 0x08
//   sprite: si disegnano dove (1 << priorita') > priorita' gia' segnata
// I due passaggi sul BG danno lo stesso colore, quindi qui si fondono in uno
// solo che disegna E marca: equivalente, meta' del lavoro.
static void sh_render(void)
{
    sh_build_palette();

    if (!(video_ctrl & 0x10)) {          // display disabilitato: schermo nero
        memset(fb, 0, (size_t)SH_W * SH_H * 2);
        return;
    }
    memset(prio, 0, (size_t)SH_W * SH_H);

    sh_draw_tilemap(1, 0x01, 0x02, true);    // sfondo, opaco
    sh_draw_tilemap(0, 0x02, 0x04, false);   // primo piano
    sh_draw_text(0x04, 0x08);
    sh_draw_sprites();
}

// ============================================================================
// ⬆⬆⬆  FINE BLOCCO ESTRATTO DALL'HARNESS  ⬆⬆⬆
// ============================================================================

// dimensione a schermo: 320x224 e' 4:3 sul monitor originale.
//   altezza 588 su 600 -> 42/16 = 2.625 esatto (224 -> 588)
//   larghezza: 588*4/3 = 784 "ideale"; il PPA scala a passi di 1/16, e
//   39/16 = 2.4375 da' 780 (l'alternativa 40/16 darebbe 800, piu' lontano).
#define GW    780
#define GH    588
#define SH_OX ((LCD_H_RES - GW) / 2)     // 122
#define SH_OY ((LCD_V_RES - GH) / 2)     // 6

// PACING: set_refresh_hz(60) -> 60,00 Hz esatti.
#define FRAME_US   16667

// ⭐⭐⭐ OVERLAY DELLE PRESTAZIONI — 1 = acceso.
// Non e' «debug on-device», che le regole del progetto vietano: e' la forma che
// [[feedback_fps_a_passo_fisso_sono_ciechi]] **prescrive** — uno strumento
// PERMANENTE dietro un define, messo una volta, da cui leggere la ripartizione
// e poi applicare tutti gli interventi insieme in un flash solo. Ed e' la
// lezione di [[feedback_una_modifica_per_flash]]: davanti a un problema di
// prestazioni **il primo flash e' lo STRUMENTO, non un tentativo di cura**.
// A 0 sparisce del tutto (zero costo, si verifica confrontando la riga delle
// variabili globali del compilatore).
// ⭐ SPENTO (2026-08-22) dopo che ha fatto il suo lavoro: ha detto che il 68000
// era gia' a 4,5 ms e che il quadro se ne andava in REN 11,9 e SCA 6,6.
// **Resta nel file**: rimetterlo a 1 e' un numero solo, e la prossima volta che
// qualcuno dira' «e' lento» si parte da una misura invece che da un'ipotesi.
#define SH_PROF 0
#if SH_PROF
// Blocchi audio prodotti, contati DAL TASK AUDIO (core 0) e letti dal ciclo di
// emulazione (core 1): `volatile` perche' attraversa i due core. E' l'unico modo
// di vedere da fuori se il task audio sta in pari. Un contatore monotono basta:
// la corsa in lettura e' benigna.
static volatile uint32_t sh_aud_blocchi = 0;
// quanta RAM interna resta: `heap_caps_get_free_size` e' costosa, quindi si
// campiona UNA volta all'avvio e non a ogni quadro
// ([[feedback_no_costly_calls_in_render]]).
static uint32_t sh_lib_kb = 0;
// definita piu' avanti (sezione "testo/errori"): serve qui per disegnare.
static void sh_text_direct(int x, int y, const char *s, uint16_t fg, int SC);
#endif

// ⚠️ Queste due stanno FUORI dal `#if SH_PROF` di proposito: le scrive il codice
// di ALLOCAZIONE, che c'e' sempre. Tenendole dentro la guardia, spegnere
// l'overlay non compilava piu' — ed e' il genere di rottura che si scopre solo
// spegnendolo, cioe' mesi dopo e per caso. Costano due byte.
// Dicono dove sono finiti i due buffer caldi (RAM interna o PSRAM), che su
// questa scheda vale piu' di qualunque micro-ottimizzazione
// ([[feedback_ottimizzare_contando_accessi]]).
static bool fb_interno = false, prio_interno = false;
#define CYC_FRAME  166667                // 10 MHz / 60 Hz

// tabelle di Musashi: 256 KB + 320 KB, allocate in PSRAM (vedi m68kops.c)
#define M68K_JUMP_SIZE   (0x10000 * sizeof(void *))
#define M68K_CYC_SIZE    (5 * 0x10000)

static void *m68k_jump = 0, *m68k_cyc = 0;

// ------------------------------------------------------- sottosistema sonoro
#define SND_ROM_SIZE  0x8000             // epr-11267, ROM fissa 0000-7fff
#define SNDRAM_SIZE   0x800              // f800-ffff
#define N7751_ROM_SIZE 0x400             // 7751.bin, ROM interna dell'MCU
#define PCM_ROM_SIZE   0x8000            // epr-11268, campioni della voce
#define AUD_RATE      PCE_SAMPLERATE     // 32000, clock dell'I2S/ES8311
#define YM_CLOCK      4000000
#define SND_Z80_HZ    4000000
#define AUD_CHUNK     64                 // campioni per blocco (2 ms)
#define Z80_CYC_PER_SAMPLE_FP ((uint32_t)(((uint64_t)SND_Z80_HZ << 16) / AUD_RATE))
// Guadagno MISURATO sull'harness (sndtest), non messo a orecchio: riproducendo
// i 29 comandi veri del gioco per 20 s, il picco della somma YM2151 + DAC della
// voce campionata e' 22192 con guadagno 2x, cioe' **-3,4 dBFS**: troppo vicino
// al tetto per stare tranquilli, perche' basta una scena piu' affollata per
// tosare. Con 3/2 lo stesso picco va a 16644 = -5,9 dBFS.
// ⚠️ Prima di aggiungere la voce il picco era 16902 col 2x: e' proprio il DAC
// dell'N7751 ad aver alzato l'asticella. Chi ritocca questo numero rilanci
// l'harness, non vada a orecchio.
#define AUD_GAIN_NUM  3
#define AUD_GAIN_DEN  2

static uint8_t  *snd_rom = 0;
static uint8_t  *sndram  = 0;
static void     *ym      = 0;
static Z80       sndcpu;
static uint8_t   ym_addr = 0;
static bool      audio_ok = false;
// ⚠️ i buffer del YM2151 sono a 32 BIT: in ym2151.h `SAMP` e' stream_sample_t
// (= INT32). Allocandoli a 16 bit il chip scrive il doppio dei byte e sfonda
// l'heap — lezione gia' pagata su ghouls, presa dall'harness prima del flash.
static int32_t  *ym_l = 0, *ym_r = 0;
static int16_t  *aud_out = 0;

// video
static uint16_t *gamebuf = 0;
static size_t    fb_sz = 0, gb_sz = 0;
static void     *panel_fb = 0;
#if SH_HAS_PPA
static ppa_client_handle_t ppa = 0;
static bool ppa_ok = false;
// ⚡⚡ PPA NON BLOCCANTE. Il PPA e' un acceleratore HARDWARE: con
// `PPA_TRANS_MODE_BLOCKING` il core 1 restava fermo ad aspettarlo, e l'overlay
// l'ha MISURATO sul cabinato — **SCA 6,6 ms su 23,0 di quadro, il 29% del
// lavoro buttato in un'attesa**. Avviandolo e basta, quel tempo si sovrappone
// all'emulazione del quadro DOPO. E' la stessa cura gia' pagata su RAIDEN, dove
// valeva 5,2 ms ([[raiden_cabinatone_port]]).
// ⚠️ Il prezzo e' una regola di sequenza: finche' il PPA non ha finito, `fb`
// NON si tocca (lo sta leggendo) e nemmeno la banda del pannello (le
// sincronizzazioni della cache lavorano su righe INTERE, che attraversano il
// rettangolo che il PPA sta scrivendo). Per questo l'attesa sta **subito prima**
// del disegno, e l'overlay viene dopo di essa. Nessun buffer in piu': cambia
// solo l'ordine.
static SemaphoreHandle_t ppa_fatto = 0;
static volatile bool     ppa_in_corso = false;
static bool              ppa_async = false;   // spento se la registrazione fallisce

// gira in contesto di INTERRUZIONE: solo la Give, niente altro.
static bool IRAM_ATTR sh_ppa_done(ppa_client_handle_t c, ppa_event_data_t *d, void *ud)
{
    (void)c; (void)d;
    BaseType_t sveglia = pdFALSE;
    xSemaphoreGiveFromISR((SemaphoreHandle_t)ud, &sveglia);
    return sveglia == pdTRUE;
}

// Aspetta che il PPA abbia finito. Da chiamare PRIMA di riscrivere `fb` o il
// pannello. Se il PPA e' bloccante non fa niente.
static void sh_ppa_attendi(void)
{
    if (!ppa_in_corso) return;
    // ⚠️ Timeout di sicurezza: un semaforo che non arriva non deve poter
    // piantare il gioco per sempre — al massimo si perde un quadro.
    xSemaphoreTake(ppa_fatto, pdMS_TO_TICKS(100));
    ppa_in_corso = false;
}
#else
static inline void sh_ppa_attendi(void) {}
#endif
static bool ppa_direct = false;

// ============================================================ audio: Z80+YM2151
// ⬇⬇⬇  INIZIO BLOCCO SONORO ESTRATTO DALL'HARNESS  ⬇⬇⬇
//
// ---------------------------------------------------------------- N7751
// La VOCE campionata ("Shinobi!", i gong, gli effetti PCM) non la fa il
// YM2151: la fa un **N7751**, cioe' un MCS-48 con 1 KB di ROM mascherata
// (7751.bin), che legge i campioni da epr-11268 e li sputa su un DAC a 8 bit.
// Catena, da machine_config system16a:
//   Z80 porta 0x80  -> /CS delle ROM + A14 + 3 bit di comando (porta C del 7751)
//   YM2151 reg 0x1B -> CT1/CT2 = /IRQ e /RESET del 7751
//   7751 P1         -> DAC 8 bit
//   7751 P2 (basso) -> i8243, che compone l'INDIRIZZO della ROM campioni
//   7751 BUS        -> il byte letto a quell'indirizzo
// ⭐ L'i8243 non serve scriverlo: il core MCS-48 di questo progetto ha gia' i
// latch P4-P7 di MOVD/ORLD/ANLD, che sono esattamente i quattro nibble
// dell'indirizzo (upd7751_rom_offset_w<0/4/8/12> nel driver).
static struct i8048_state_S n7751;
static uint8_t  *n7751_rom = 0;        // 1 KB, ROM interna dell'MCU
static uint8_t  *pcm_rom   = 0;        // 32 KB di campioni
static uint8_t   n7751_cmd = 0;        // 3 bit alti della porta 0x80
static uint8_t   n7751_a14 = 0;        // bit 0 della porta 0x80
static volatile uint8_t n7751_dac = 0x80;   // ultimo campione sul DAC
static bool      n7751_run = false;    // /RESET rilasciato?

// upd7751_command_w: con UNA sola ROM da 32 KB gli altri /CS non spostano nulla
// (numroms = 1), quindi resta l'A14 nel bit 0 e il comando nei bit 5-7.
static void n7751_command_w(uint8_t data)
{
    n7751_a14 = (uint8_t)(data & 0x01);
    n7751_cmd = (uint8_t)(data >> 5);
}

// upd7751_control_w, che arriva dalla porta CT1/CT2 del YM2151 (registro 0x1B):
//   D0 = /RESET   D1 = /IRQ
static uint32_t n7751_ctrl_w = 0, n7751_irqs = 0;   // misure

static void n7751_control_w(uint8_t d)
{
    n7751_ctrl_w++;
    const bool run = (d & 0x01) != 0;
    if (run && !n7751_run) i8048_reset(&n7751);   // fronte di uscita dal reset
    n7751_run = run;
    // /INT e' attivo BASSO. Il core prende l'interrupt quando notINT == 0 e poi
    // se lo rialza da solo (e' a fronte), quindi qui basta ricopiare il livello.
    if (!(d & 0x02) && n7751.notINT) n7751_irqs++;
    n7751.notINT = (d & 0x02) ? 1 : 0;
}

static uint32_t n7751_dac_w = 0, n7751_bus_r = 0;   // misure

static void sh_n7751_pw(struct i8048_state_S *s, unsigned char port, unsigned char val)
{
    (void)s;
    if (port == 1) { n7751_dac = val; n7751_dac_w++; }   // P1 -> DAC
    // P2: i 4 bit bassi vanno all'i8243, che il core gestisce da solo con MOVD
}

static unsigned char sh_n7751_pr(struct i8048_state_S *s, unsigned char port)
{
    if (port == 0) {                     // BUS: il byte di campione
        n7751_bus_r++;
        const uint32_t addr = ((uint32_t)s->p4)        |
                              ((uint32_t)s->p5  << 4)  |
                              ((uint32_t)s->p6  << 8)  |
                              ((uint32_t)s->p7  << 12) |
                              ((uint32_t)n7751_a14 << 14);
        return pcm_rom ? pcm_rom[addr & 0x7FFF] : 0xFF;
    }
    if (port == 2)                       // P2: comando in alto, i8243 in basso
        return (unsigned char)(0x80 | ((n7751_cmd & 0x07) << 4) | (s->p2_state & 0x0F));
    return 0xFF;
}

static void          sh_n7751_xw(struct i8048_state_S *, unsigned char, unsigned char) {}
static unsigned char sh_n7751_xr(struct i8048_state_S *, unsigned char) { return 0xFF; }
static unsigned char sh_n7751_rd(struct i8048_state_S *s, unsigned short addr)
{
    (void)s;
    return n7751_rom ? n7751_rom[addr & 0x3FF] : 0xFF;
}
static const I8048Bus SH_I8048_BUS = {
    sh_n7751_pw, sh_n7751_pr, sh_n7751_xw, sh_n7751_xr, sh_n7751_rd
};

// sound_map / sound_portmap di segas16a.cpp:
//   memoria: 0000-7fff ROM · e800 = soundlatch · f800-ffff RAM
//   porte:   00/01 (mirror 0x3e) YM2151 · 80 comando all'N7751 · c0 soundlatch
static uint8_t sh_snd_rd(uint16_t a)
{
    if (a < 0x8000) return snd_rom[a];
    if (a == 0xE800) return snd_latch_read();
    if (a >= 0xF800) return sndram[a - 0xF800];
    return 0xFF;
}

static void sh_snd_wr(uint16_t a, uint8_t v)
{
    if (a >= 0xF800) { sndram[a - 0xF800] = v; return; }
}

static uint8_t sh_snd_in(uint16_t p)
{
    const uint8_t port = (uint8_t)p;
    if ((port & 0xC0) == 0x00) return (uint8_t)ym2151_read_status(ym);   // 00-3f
    if ((port & 0xC0) == 0xC0) return snd_latch_read();                  // c0-ff
    return 0xFF;
}

static uint32_t snd_7751_cmds = 0;     // scritture alla porta 0x80 (misura)
static uint8_t  snd_7751_last = 0;

static void sh_snd_out(uint16_t p, uint8_t v)
{
    const uint8_t port = (uint8_t)p;
    if ((port & 0xC0) == 0x00) {                    // 00-3f: YM2151
        if (port & 1) {
            // ⭐ Il registro 0x1B del YM2151 NON e' solo un registro del chip:
            // i suoi due bit alti sono i piedini CT1/CT2, e su questa scheda
            // pilotano /IRQ e /RESET dell'N7751 (nel driver e' il
            // port_write_handler del YM2151 collegato a upd7751_control_w).
            // Senza intercettarlo, l'MCU della voce resta in reset per sempre.
            if (ym_addr == 0x1B) n7751_control_w((uint8_t)(v >> 6));
            ym2151_write_reg(ym, ym_addr, v);
        } else {
            ym_addr = v;
        }
        return;
    }
    if ((port & 0xC0) == 0x80) {                    // 80-bf: comando all'N7751
        snd_7751_cmds++;
        snd_7751_last = v;
        n7751_command_w(v);
        return;
    }
}

static const Z80Bus sh_snd_bus = { sh_snd_rd, sh_snd_wr, sh_snd_in, sh_snd_out, sh_snd_rd };
// ⬆⬆⬆  FINE BLOCCO SONORO ESTRATTO DALL'HARNESS  ⬆⬆⬆

static void sh_audio_init(void)
{
    // ⚠️ Fallback in PSRAM: sono 768 byte in tutto, ma se falliscono `audio_ok`
    // resta false e il task audio non nasce nemmeno — cioe' SILENZIO TOTALE per
    // meno di un kilobyte. Non deve poter succedere.
    ym_l    = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_INTERNAL);
    if (!ym_l) ym_l = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_SPIRAM);
    ym_r    = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_INTERNAL);
    if (!ym_r) ym_r = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_SPIRAM);
    aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!aud_out) aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_SPIRAM);
    if (!ym_l || !ym_r || !aud_out) return;

    ym = ym2151_init(YM_CLOCK, AUD_RATE);
    if (!ym) return;
    ym2151_reset_chip(ym);

    // N7751: le callback MCS-48 sono condivise con gyruss (i8048_bus.h), quindi
    // vanno registrate PRIMA del reset o il core userebbe gli stub inerti.
    i8048_bus_set(&SH_I8048_BUS);
    i8048_reset(&n7751);
    n7751_run = false;
    n7751_dac = 0x80;

    z80_bus_set(&sh_snd_bus);
    ResetZ80(&sndcpu);
    sndcpu.IRequest = INT_NONE;
    sndcpu.IAutoReset = 1;
    sndcpu.TrapBadOps = 0;

    audio_pce_begin();
    audio_ok = true;
}

// Task audio sul CORE 0 (l'emulazione sta sul core 1). E' l'audio a dare il
// tempo al Z80 sonoro: audio_pce_write e' BLOCCANTE finche' il DMA non consuma.
// ⚠️ Qui l'interrupt del Z80 sonoro NON viene dal timer del YM2151 come su
// Black Tiger/Ghouls: su System 16A il ROM sonoro e' pilotato dall'**NMI**
// generato dal PPI quando il 68000 deposita un comando (tilemap_sound_w, D7).
// N7751 @ 6 MHz, 15 cicli di clock per ciclo macchina -> 400.000 istruzioni al
// secondo; a 32 kHz sono 12,5 per campione, in virgola fissa 16.16.
#define N7751_STEP_FP ((uint32_t)((6000000.0 / 15.0 / (double)AUD_RATE) * 65536.0))
static uint32_t n7751_acc = 0;
static uint8_t  dac_buf[AUD_CHUNK];      // il DAC campionato assieme all'audio

static void sh_audio_task(void *arg)
{
    (void)arg;
    uint32_t acc = 0;
    for (;;) {
        for (int s = 0; s < AUD_CHUNK; s += 8) {
            acc += Z80_CYC_PER_SAMPLE_FP * 8;
            const int cyc = (int)(acc >> 16);
            acc &= 0xFFFF;
            ExecZ80(&sndcpu, cyc);
            if (snd_nmi_pending) { snd_nmi_pending = false; IntZ80(&sndcpu, INT_NMI); }

            // N7751 @ 6 MHz: un ciclo macchina ogni 15 di clock = 400.000 al
            // secondo, cioe' **12,5 per campione** a 32 kHz. Il conto si tiene
            // in virgola fissa perche' la mezza istruzione, buttata via a ogni
            // giro, sarebbe un errore del 4% sull'altezza della voce.
            // ⭐ Si avanza CAMPIONE PER CAMPIONE, non a blocchi di otto: il DAC
            // va letto alla stessa cadenza con cui lo si mescola, altrimenti la
            // voce viene ricampionata a 4 kHz invece che a 32 e suona sporca.
            for (int k = 0; k < 8; k++) {
                if (n7751_run) {
                    n7751_acc += N7751_STEP_FP;
                    int steps = (int)(n7751_acc >> 16);
                    n7751_acc &= 0xFFFF;
                    if (steps > 64) steps = 64;          // rete di sicurezza
                    while (steps--) i8048_step(&n7751);
                }
                dac_buf[s + k] = n7751_dac;
            }
        }

        SAMP *bufs[2] = { (SAMP *)ym_l, (SAMP *)ym_r };
        ym2151_update_one(ym, bufs, AUD_CHUNK);

        for (int i = 0; i < AUD_CHUNK; i++) {
            // Il DAC dell'N7751 e' a 8 bit centrato su 0x80. Il fattore 48 lo
            // mette sulla stessa scala del YM2151: a fondo scala (+-128) da'
            // +-6144, contro il picco misurato di 8451 del chip FM. MAME
            // instrada il DAC a 0.4 e il YM2151 a 0.43, cioe' quasi alla pari:
            // qui e' lo stesso rapporto, ricavato pero' dai livelli veri e non
            // dalle percentuali del driver.
            const int dac = ((int)dac_buf[i] - 128) * 48;
            int l = (ym_l[i] + dac) * AUD_GAIN_NUM / AUD_GAIN_DEN;
            int r = (ym_r[i] + dac) * AUD_GAIN_NUM / AUD_GAIN_DEN;
            if (l >  32767) l =  32767; if (l < -32768) l = -32768;
            if (r >  32767) r =  32767; if (r < -32768) r = -32768;
            aud_out[i * 2]     = (int16_t)l;
            aud_out[i * 2 + 1] = (int16_t)r;
        }
        audio_pce_write(aud_out, AUD_CHUNK);
#if SH_PROF
        sh_aud_blocchi++;
#endif
    }
}

// ============================================================ barra volume
// ⚠️ Dentro `fb`, alla risoluzione nativa, come ULTIMA cosa del quadro: cosi'
// passa dal PPA insieme al gioco e non puo' lampeggiare. Disegnarla dopo la
// scala, sul framebuffer del pannello, la farebbe sparire a ogni blit.
static void sh_draw_vol_bar(void)
{
    if (!bt_vol_mode()) return;
    const int BW = 240, BH = 9, BX = (SH_W - BW) / 2, BY = 4;
    const int vfill = BW * bt_vol_pct() / 100;
    for (int y = 0; y < BH; y++) {
        uint16_t *row = fb + (size_t)(BY + y) * SH_W + BX;
        for (int x = 0; x < BW; x++) {
            const bool border = (y < 1 || y >= BH - 1 || x < 1 || x >= BW - 1);
            row[x] = border ? 0xFFFF : (x < vfill ? 0x07E0 : 0x2104);
        }
    }
}

#if SH_PROF
// ============================================================ overlay prestazioni
// ⭐⭐ COSA MOSTRA, e perche' proprio questi numeri (sette righe, banda SINISTRA):
//
//   FPS  quadri completati nell'ultimo secondo.
//        ⛔ **Da solo non dice niente**, ed e' il motivo per cui c'e' il resto:
//        il ciclo di `sh_task` e' a passo FISSO (aspetta fino a FRAME_US),
//        quindi finche' si sta in pari segna 60,0 comunque — sia che avanzi il
//        40% del tempo sia che ne avanzi l'1%. Dice QUANDO si e' rotto, mai
//        quanto margine resta.
//   CAR  il CARICO: lavoro medio per quadro in percentuale dei 16,7 ms. **E' il
//        numero che risponde a «si deve ottimizzare ancora?»**: 60 = largo,
//        95 = al limite, oltre 100 = si perdono quadri.
//   PIC  il PICCO di un singolo quadro nell'ultimo secondo, in ms. La MEDIA
//        NASCONDE IL PICCO ([[feedback_misurare_anche_cosa_non_cerchi]]): con
//        CAR 80 e PIC 20 si perdono quadri anche se la media dice che c'e' spazio.
//   CPU  i microsecondi del 68000 (`sh_run_frame`), in ms.
//   REN  il disegno dentro `fb` (`sh_render` + barra del volume).
//   SCA  la scala del PPA piu' il blit.
//   AUD  blocchi audio al secondo, attesi **AUD_RATE/AUD_CHUNK = 500**. Se
//        scende, il task audio non sta in pari: e' la firma di
//        [[feedback_task_audio_indietro_watchdog]] (musica lenta e riavvii sono
//        lo stesso difetto) e senza questo numero non si distingue da un
//        problema di emulazione.
//
// ⚠️ NIENTE `%f`: su questa build `snprintf` non formatta i float e la stringa
// esce VUOTA — l'overlay non comparirebbe affatto e il sintomo non nominerebbe
// la causa ([[esp32_arduino_no_float_printf]]). I decimi si fanno a mano.
// ⚠️ Ogni riga e' lunga ESATTAMENTE 7 caratteri: `sh_text_direct` disegna un
// rettangolo largo quanto la stringa, quindi una riga piu' corta della
// precedente lascerebbe in fondo i caratteri di prima.
//
// DOVE: nella BANDA NERA di SINISTRA del pannello (fx 0..121), **mai dentro
// `fb`**. Dentro `fb` passerebbe dalla scala del PPA insieme al gioco e
// finirebbe misurato in pixel di GIOCO invece che di SCHERMO — l'errore gia'
// pagato sui player autonomi dello SPINNERINO
// ([[feedback_barra_volume_player_autonomi]]). Si puo' scrivere li' perche' il
// PPA riscrive **solo** il rettangolo del gioco (SH_OX=122, largo 780): la
// banda resta com'e' fra un quadro e l'altro, quindi basta ridisegnarla quando
// cambia — una volta al secondo.
//
// QUANTO COSTA: quattro letture di `esp_timer_get_time()` per quadro e un
// ridisegno **una volta al secondo**, solo se il testo e' cambiato davvero.
// Niente chiamate costose nel percorso di disegno
// ([[feedback_no_costly_calls_in_render]]).
#define PF_SC  2                 // 8x8 x2 = 16x16 px per carattere
#define PF_X   6                 // banda sinistra: 6 + 7*16 = 118 <= 121
#define PF_Y   40
#define PF_DY  26

static uint32_t pf_cpu = 0, pf_ren = 0, pf_sca = 0;
static uint32_t pf_picco = 0, pf_quadri = 0, pf_aud0 = 0;
static int64_t  pf_t0 = 0;
#define PF_N 9
static char     pf_riga[PF_N][12];
static uint16_t pf_col[PF_N];
static bool     pf_da_disegnare = false;

static void sh_perf_tick(uint32_t us_cpu, uint32_t us_ren, uint32_t us_sca)
{
    const uint32_t us_tot = us_cpu + us_ren + us_sca;
    pf_cpu += us_cpu; pf_ren += us_ren; pf_sca += us_sca;
    if (us_tot > pf_picco) pf_picco = us_tot;
    pf_quadri++;

    const int64_t ora = esp_timer_get_time();
    if (pf_t0 == 0) { pf_t0 = ora; pf_aud0 = sh_aud_blocchi; return; }
    const int64_t dt = ora - pf_t0;
    if (dt < 1000000) return;

    const uint32_t n     = pf_quadri ? pf_quadri : 1;
    const uint32_t fps10 = (uint32_t)((uint64_t)pf_quadri * 10000000ULL / (uint64_t)dt);
    const uint32_t med   = (pf_cpu + pf_ren + pf_sca) / n;
    uint32_t car         = (uint32_t)((uint64_t)med * 100ULL / (uint64_t)FRAME_US);
    uint32_t aud         = (uint32_t)((uint64_t)(sh_aud_blocchi - pf_aud0) * 1000000ULL / (uint64_t)dt);
    uint32_t c10 = pf_cpu / n / 100, r10 = pf_ren / n / 100, s10 = pf_sca / n / 100;
    uint32_t p10 = pf_picco / 100;
    if (car > 999) car = 999;
    if (aud > 9999) aud = 9999;
    if (c10 > 999) c10 = 999;  if (r10 > 999) r10 = 999;
    if (s10 > 999) s10 = 999;  if (p10 > 999) p10 = 999;

    pf_cpu = pf_ren = pf_sca = 0; pf_picco = 0; pf_quadri = 0;
    pf_t0  = ora; pf_aud0 = sh_aud_blocchi;

    // ⭐ verde con margine, giallo sopra l'85%, rosso quando si perdono quadri:
    // il colore si legge da lontano, il numero no.
    const uint16_t c = (car >= 100) ? 0xF800 : (car >= 85 ? 0xFFE0 : 0x07E0);
    char n0[12], n1[12], n2[12], n3[12], n4[12], n5[12], n6[12];
    snprintf(n0, sizeof n0, "FPS%2lu.%lu", (unsigned long)(fps10 / 10), (unsigned long)(fps10 % 10));
    snprintf(n1, sizeof n1, "CAR%3lu%%",   (unsigned long)car);
    snprintf(n2, sizeof n2, "PIC%2lu.%lu", (unsigned long)(p10 / 10), (unsigned long)(p10 % 10));
    snprintf(n3, sizeof n3, "CPU%2lu.%lu", (unsigned long)(c10 / 10), (unsigned long)(c10 % 10));
    snprintf(n4, sizeof n4, "REN%2lu.%lu", (unsigned long)(r10 / 10), (unsigned long)(r10 % 10));
    snprintf(n5, sizeof n5, "SCA%2lu.%lu", (unsigned long)(s10 / 10), (unsigned long)(s10 % 10));
    snprintf(n6, sizeof n6, "AUD%4lu",     (unsigned long)aud);

    char n7[12], n8[12];
    snprintf(n7, sizeof n7, "MEM %c %c", fb_interno ? 'I' : 'E', prio_interno ? 'I' : 'E');
    snprintf(n8, sizeof n8, "LIB%3luK", (unsigned long)(sh_lib_kb > 999 ? 999 : sh_lib_kb));

    const char *nuove[PF_N] = { n0, n1, n2, n3, n4, n5, n6, n7, n8 };
    const uint16_t colori[PF_N] = { c, c, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF,
                                    0x07FF, 0xFFE0, 0xFFE0 };
    for (int i = 0; i < PF_N; i++) {
        if (!strcmp(nuove[i], pf_riga[i]) && pf_col[i] == colori[i]) continue;
        strncpy(pf_riga[i], nuove[i], sizeof pf_riga[i] - 1);
        pf_col[i] = colori[i];
    }
    // ⚠️ QUI SI MISURA E BASTA. Disegnare adesso vorrebbe dire toccare la banda
    // del pannello mentre il PPA — che ora e' NON BLOCCANTE — sta ancora
    // scrivendo il rettangolo del gioco, e le sincronizzazioni della cache
    // lavorano su righe INTERE, che lo attraversano. Il disegno lo fa
    // sh_perf_disegna(), chiamata dal ciclo DOPO sh_ppa_attendi().
    pf_da_disegnare = true;
}

// Disegna l'overlay se c'e' qualcosa di nuovo. Da chiamare quando il pannello
// non e' in uso dal PPA (vedi sh_ppa_attendi).
static void sh_perf_disegna(void)
{
    if (!pf_da_disegnare) return;
    pf_da_disegnare = false;
    for (int i = 0; i < PF_N; i++)
        if (pf_riga[i][0])
            sh_text_direct(PF_X, PF_Y + i * PF_DY, pf_riga[i], pf_col[i], PF_SC);
}
#endif  // SH_PROF

// ============================================================ scala + blit
static void sh_scale(void)
{
#if SH_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};
        op.in.buffer          = fb;
        op.in.pic_w           = SH_W; op.in.pic_h   = SH_H;
        op.in.block_w         = SH_W; op.in.block_h = SH_H;
        op.in.block_offset_x  = 0;    op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != 0);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? SH_OX : 0;
        op.out.block_offset_y = direct ? SH_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = PPA_SRM_ROTATION_ANGLE_0;
        op.scale_x            = (float)GW / (float)SH_W;   // 2.4375 = 39/16
        op.scale_y            = (float)GH / (float)SH_H;   // 2.625  = 42/16
        op.mode               = ppa_async ? PPA_TRANS_MODE_NON_BLOCKING
                                          : PPA_TRANS_MODE_BLOCKING;
        op.user_data          = ppa_fatto;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) {
            ppa_direct = direct;
            if (ppa_async) ppa_in_corso = true;   // l'attesa e' nel ciclo, non qui
            return;
        }
        ppa_ok = false;
    }
#endif
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)SH_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)SH_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)y * ystep) >> 16) * SH_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void sh_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(SH_OX, SH_OY, SH_OX + GW, SH_OY + GH, gamebuf);
}

// ============================================================ testo/errori
static void sh_text_direct(int x, int y, const char *s, uint16_t fg, int SC)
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

static void sh_fatal(const char *msg)
{
    lcd.clear_fb_black();
    sh_text_direct(60, 200, TR("SHINOBI - ERRORE", "SHINOBI - ERROR"), 0xF800, 4);
    sh_text_direct(60, 280, msg, 0xFFFF, 2);
    sh_text_direct(60, 340, TR("Lanciare romconv_shinobi.py e copiare", "Run romconv_shinobi.py and copy"), 0x8C51, 2);
    sh_text_direct(60, 370, TR("la cartella shinobi in /shinobi/ sulla SD.", "the shinobi folder to /shinobi/ on the SD."), 0x8C51, 2);
    sh_text_direct(60, 430, TR("FIRE = torna al menu", "FIRE = back to menu"), 0xFFE0, 2);
    uint8_t prev = bt_get_buttons();
    for (;;) {
        const uint8_t b = bt_get_buttons(), e = b & ~prev; prev = b;
        if (e & (B_FIRE | B_START)) break;
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    esp_restart();
}

// ============================================================ caricamento
static bool sh_load(char *err, size_t errlen)
{
    if (!sd_mount_ready()) { snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED")); return false; }

    prg = (uint8_t *)heap_caps_malloc(PRG_SIZE, MALLOC_CAP_SPIRAM);
    if (!prg) { snprintf(err, errlen, TR("PSRAM ESAURITA (code)", "PSRAM FULL (code)")); return false; }
    if (sd_read_exact("/sdcard/shinobi/code.bin", prg, PRG_SIZE) != PRG_SIZE) {
        snprintf(err, errlen, TR("MANCA/ERRATO /shinobi/code.bin", "MISSING/BAD /shinobi/code.bin")); return false;
    }

    tilerom = (uint8_t *)heap_caps_malloc(TILEROM_SIZE, MALLOC_CAP_SPIRAM);
    if (!tilerom) { snprintf(err, errlen, TR("PSRAM ESAURITA (tiles)", "PSRAM FULL (tiles)")); return false; }
    if (sd_read_exact("/sdcard/shinobi/tiles.bin", tilerom, TILEROM_SIZE) != TILEROM_SIZE) {
        snprintf(err, errlen, TR("MANCA/ERRATO /shinobi/tiles.bin", "MISSING/BAD /shinobi/tiles.bin")); return false;
    }
    tilepx = (uint8_t *)heap_caps_malloc(TILEPX_SIZE, MALLOC_CAP_SPIRAM);
    if (!tilepx) { snprintf(err, errlen, TR("PSRAM ESAURITA (tile espanse)", "PSRAM FULL (expanded tiles)")); return false; }
    sh_expand_tiles();
    heap_caps_free(tilerom); tilerom = 0;      // i piani grezzi non servono piu'

    sprrom = (uint16_t *)heap_caps_malloc(SPRROM_SIZE, MALLOC_CAP_SPIRAM);
    if (!sprrom) { snprintf(err, errlen, TR("PSRAM ESAURITA (sprites)", "PSRAM FULL (sprites)")); return false; }
    if (sd_read_exact("/sdcard/shinobi/sprites.bin", (uint8_t *)sprrom, SPRROM_SIZE) != SPRROM_SIZE) {
        snprintf(err, errlen, TR("MANCA/ERRATO /shinobi/sprites.bin", "MISSING/BAD /shinobi/sprites.bin")); return false;
    }

    snd_rom = (uint8_t *)heap_caps_calloc(1, SND_ROM_SIZE, MALLOC_CAP_SPIRAM);
    if (!snd_rom) { snprintf(err, errlen, TR("PSRAM ESAURITA (snd)", "PSRAM FULL (snd)")); return false; }
    if (sd_read_exact("/sdcard/shinobi/snd.bin", snd_rom, SND_ROM_SIZE) != SND_ROM_SIZE) {
        snprintf(err, errlen, TR("MANCA/ERRATO /shinobi/snd.bin", "MISSING/BAD /shinobi/snd.bin")); return false;
    }

    // N7751: ROM interna (1 KB) + campioni (32 KB). ⚠️ Se mancano NON si
    // interrompe il caricamento: si perde solo la voce campionata e il gioco
    // resta perfettamente giocabile con musica ed effetti del YM2151.
    n7751_rom = (uint8_t *)heap_caps_calloc(1, N7751_ROM_SIZE, MALLOC_CAP_INTERNAL);
    pcm_rom   = (uint8_t *)heap_caps_calloc(1, PCM_ROM_SIZE, MALLOC_CAP_SPIRAM);
    if (n7751_rom && sd_read_exact("/sdcard/shinobi/mcu.bin", n7751_rom, N7751_ROM_SIZE) != N7751_ROM_SIZE) {
        heap_caps_free(n7751_rom); n7751_rom = 0;
    }
    if (pcm_rom && sd_read_exact("/sdcard/shinobi/pcm.bin", pcm_rom, PCM_ROM_SIZE) != PCM_ROM_SIZE) {
        heap_caps_free(pcm_rom); pcm_rom = 0;
    }
    return true;
}

static bool sh_alloc(char *err, size_t errlen)
{
    // RAM emulata: piccola e caldissima -> INTERNA
    if (!workram) workram = (uint8_t *)heap_caps_calloc(1, WORKRAM_SIZE, MALLOC_CAP_INTERNAL);
    if (!tileram) tileram = (uint8_t *)heap_caps_calloc(1, TILERAM_SIZE, MALLOC_CAP_INTERNAL);
    if (!textram) textram = (uint8_t *)heap_caps_calloc(1, TEXTRAM_SIZE, MALLOC_CAP_INTERNAL);
    if (!sprram)  sprram  = (uint8_t *)heap_caps_calloc(1, SPRRAM_SIZE,  MALLOC_CAP_INTERNAL);
    if (!palram)  palram  = (uint8_t *)heap_caps_calloc(1, PALRAM_SIZE,  MALLOC_CAP_INTERNAL);
    if (!sprbuf)  sprbuf  = (uint16_t *)heap_caps_calloc(1, SPRRAM_SIZE, MALLOC_CAP_INTERNAL);
    if (!pal565)  pal565  = (uint16_t *)heap_caps_calloc(2048, 2, MALLOC_CAP_INTERNAL);
    if (!pal565e) pal565e = (uint16_t *)heap_caps_calloc(2048, 2, MALLOC_CAP_INTERNAL);
    if (!sndram)  sndram  = (uint8_t *)heap_caps_calloc(1, SNDRAM_SIZE, MALLOC_CAP_INTERNAL);
    if (!workram || !tileram || !textram || !sprram || !palram || !sprbuf ||
        !pal565 || !pal565e || !sndram) {
        snprintf(err, errlen, TR("RAM INTERNA ESAURITA", "INTERNAL RAM FULL")); return false;
    }

    if (!m68k_jump) m68k_jump = heap_caps_calloc(1, M68K_JUMP_SIZE, MALLOC_CAP_SPIRAM);
    if (!m68k_cyc)  m68k_cyc  = heap_caps_calloc(1, M68K_CYC_SIZE,  MALLOC_CAP_SPIRAM);
    if (!m68k_jump || !m68k_cyc) { snprintf(err, errlen, TR("PSRAM ESAURITA (tabelle 68000)", "PSRAM FULL (68000 tables)")); return false; }
    return true;
}

// ============================================================ input
// INPUT_PORTS_START(system16a_generic) + shinobi, TUTTO ATTIVO BASSO:
//   SERVICE b0 COIN1, b1 COIN2, b2 service, b3 service1, b4 START1, b5 START2
//   P1      b0 BUTTON3 (ninjutsu), b1 BUTTON1 (shuriken), b2 BUTTON2 (salto),
//           b4 GIU', b5 SU, b6 DESTRA, b7 SINISTRA
static void sh_read_inputs(void)
{
    const uint8_t b = bt_get_buttons();
    uint8_t sv = 0xFF, p1 = 0xFF;
    if (b & B_LEFT)  p1 &= ~0x80;
    if (b & B_RIGHT) p1 &= ~0x40;
    if (b & B_UP)    p1 &= ~0x20;
    if (b & B_DOWN)  p1 &= ~0x10;
    if (b & B_FIRE)  p1 &= ~0x02;        // BUTTON1: shuriken/spada
    if (b & B_EXTRA) p1 &= ~0x04;        // BUTTON2: salto
    if (bt_btn_x())  p1 &= ~0x01;        // BUTTON3: ninjutsu (tasto X del pad)
    if (b & B_COIN)  sv &= ~0x01;
    if (b & B_START) sv &= ~0x10;
    in_service = sv; in_p1 = p1; in_p2 = 0xFF;
}

// ============================================================ un frame
static void sh_run_frame(void)
{
    m68k_set_irq(4);                    // vblank -> irq4_line_hold
    SH_IDLE_AZZERA();                   // ogni quadro riparte da zero
    m68k_execute(CYC_FRAME);
    // istantanea della lista sprite a fine quadro: il renderer deve vedere la
    // lista com'era a vblank, non mentre il gioco la riscrive. ⚠️ Le word della
    // sprite RAM sono BIG-ENDIAN: un memcpy le leggerebbe scambiate e ogni
    // sprite finirebbe fuori schermo (la stessa trappola del latch oggetti di
    // ghouls, che li' costo' "fondali perfetti e nessun personaggio").
    for (int i = 0; i < SPRRAM_SIZE / 2; i++)
        sprbuf[i] = (uint16_t)((sprram[i * 2] << 8) | sprram[i * 2 + 1]);
}

// ============================================================ task
static void sh_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };

    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)SH_W * SH_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();
    // scritta di caricamento unica per tutti i giochi ARCADE, centrata
    sh_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                   TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    if (!sh_alloc(err, sizeof(err))) sh_fatal(err);
    if (!sh_load(err, sizeof(err)))  sh_fatal(err);

    // ⭐⭐ L'AUDIO SI PRENDE LA SUA RAM INTERNA **PRIMA** DEL VIDEO.
    // Il primo flash di questo porting ha dato «video perfetto, nessun audio», ed
    // era un problema di MEMORIA, non di emulazione: sommando le richieste in
    // RAM interna — fb 140 KB + prio 70 KB + RAM emulate 70 KB + tabelle del
    // YM2151 e buffer I2S ~27 KB — si arriva a **314 KB** contro i ~305 KB di
    // heap interno vero del P4. Chi alloca per ULTIMO resta a secco, e l'ultimo
    // era l'audio: l'I2S non apriva i suoi descrittori DMA e non c'era un solo
    // sintomo a schermo. E' esattamente la trappola gia' documentata su Black
    // Tiger («fb in interna puo' lasciare a secco i buffer DMA dell'I2S ->
    // audio morto e difficile da diagnosticare»).
    // Invertendo l'ordine, l'audio prende i suoi ~27 KB e il video si adatta a
    // quello che resta — che e' il verso giusto: un framebuffer in PSRAM costa
    // qualche centinaio di microsecondi, l'audio muto non si recupera.
    // ⚠️ Shinobi e' l'unico gioco del progetto con un buffer di PRIORITA' per
    // pixel (70 KB): ghouls, out run, 1944 e neogeo non ce l'hanno, ed e' per
    // questo che a loro l'interna bastava.
    sh_audio_init();

    // ⭐ DEI DUE BUFFER VIDEO NELL'INTERNA CE NE STA UNO SOLO, e il conto lo
    // dice prima di provarci: heap interno ~300 KB, meno 70 delle RAM emulate e
    // ~33 dell'audio = ~195 KB disponibili, contro 140 (fb) + 70 (prio) = 210.
    // Va in interna il piu' CALDO: `fb` lo scrivono TUTTI i livelli, due byte
    // per pixel; `prio` lo si tocca solo sui pixel opachi e sugli sprite, e
    // sempre scorrendo la riga — quindi in PSRAM lavora con buona localita' di
    // cache e costa poco. (Restano ~52 KB liberi: piu' comodo di ghouls, che
    // gira con ~20.)
    if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > fb_sz + 48 * 1024)
        fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    // ⚡⚡ `prio` in RAM INTERNA se ci sta. E' il buffer delle priorita' per
    // pixel: lo azzera un memset da 70 KB a ogni quadro e poi lo si scrive una
    // volta per pixel disegnato, su TRE passaggi (sfondo, primo piano, testo) —
    // molte piu' toccate al quadro di quante ne prenda la RAM
    // ([[feedback_ottimizzare_contando_accessi]]: non conta quanta memoria si
    // sposta, conta quanti accessi la toccano). Prima stava sempre in PSRAM.
    // ⚠️ Ripiego in PSRAM se non c'e' posto: meglio lento che non partire.
    prio = (uint8_t *)heap_caps_malloc((size_t)SH_W * SH_H, MALLOC_CAP_INTERNAL);
    prio_interno = (prio != 0);
    if (!prio) prio = (uint8_t *)heap_caps_malloc((size_t)SH_W * SH_H, MALLOC_CAP_SPIRAM);
    if (!fb || !gamebuf || !prio) esp_restart();
    memset(fb, 0, fb_sz); memset(gamebuf, 0, gb_sz);
    fb_interno = esp_ptr_internal(fb);
#if SH_PROF
    sh_lib_kb  = (uint32_t)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024);
#endif

    sh_init_levels();
    pal_dirty = true;
    video_ctrl = 0x10;                  // display abilitato finche' il gioco non decide

#if SH_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    // basta UNA transazione in attesa: se ne avvia una per quadro e la si
    // aspetta prima di avviare la successiva.
    pc.max_pending_trans_num = 1;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    // ⚡ modo non bloccante: servono il semaforo E la callback. Se uno dei due
    // non si ottiene si resta bloccanti come prima — piu' lento, ma corretto.
    if (ppa_ok) {
        ppa_fatto = xSemaphoreCreateBinary();
        if (ppa_fatto) {
            ppa_event_callbacks_t cbs = {};
            cbs.on_trans_done = sh_ppa_done;
            ppa_async = (ppa_client_register_event_callbacks(ppa, &cbs) == ESP_OK);
        }
    }
    panel_fb = lcd.get_frame_buffer();
#endif

    // ⚠️ m68k_set_tables() PRIMA di m68k_init(): e' init che costruisce la
    // tabella dei salti, e senza puntatori validi scriverebbe a indirizzo 0.
    m68k_bus_set(&SH_BUS);
    m68k_set_tables(m68k_jump, m68k_cyc);
    m68k_init();
    m68k_set_cpu_type(M68K_CPU_TYPE_68000);
    m68k_pulse_reset();

    bt_input_begin();

    // il task audio nasce QUI (l'inizializzazione e' gia' stata fatta sopra,
    // prima dei buffer video): a questo punto le ROM sono caricate e il Z80
    // sonoro puo' partire.
    if (audio_ok) {
        xTaskCreatePinnedToCore(sh_audio_task, "sh_audio", 8192, nullptr, 5, nullptr, 0);
    } else {
        // ⭐ RETE DI SICUREZZA, non diagnostica usa-e-getta: se l'audio non si
        // inizializza il gioco parte lo stesso, ma lo DICE. Senza, "non c'e'
        // audio" e' un sintomo cieco che non distingue fra chip non
        // inizializzato, task mai creato e memoria finita — ed e' costato un
        // flash. Resta nel firmware: costa una riga di testo e un secondo e
        // mezzo, solo nel caso in cui qualcosa e' andato storto davvero.
        char m[80];
        snprintf(m, sizeof(m), TR("AUDIO NON INIZIALIZZATO - RAM INTERNA LIBERA %u KB", "AUDIO NOT INITIALIZED - FREE INTERNAL RAM %u KB"),
                 (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
        sh_text_direct(40, LCD_V_RES - 40, m, 0xF800, 2);
        vTaskDelay(pdMS_TO_TICKS(1500));
    }

    lcd.clear_fb_black();

    uint32_t fcount = 0;
    int64_t  start_held_since = 0;

    for (;;) {
        const int64_t t0 = esp_timer_get_time();

        sh_read_inputs();
#if SH_PROF
        // ⚠️ I tempi si prendono QUI, PRIMA dell'attesa di pacing in fondo al
        // ciclo: dopo, il totale sarebbe sempre FRAME_US e non direbbe niente
        // ([[feedback_fps_a_passo_fisso_sono_ciechi]] punto 3).
        const int64_t p_a = esp_timer_get_time();
#endif
        sh_run_frame();
#if SH_PROF
        const int64_t p_b = esp_timer_get_time();
#endif
        // ⚡⚡ QUI si aspetta il PPA avviato alla FINE del quadro precedente: ha
        // avuto tutto sh_run_frame() per finire, quindi in pratica questa attesa
        // e' vicina a zero — ed e' esattamente il tempo che prima si buttava
        // fermi dentro sh_scale().
        // ⚠️ Sta PRIMA di ogni scrittura su `fb` e sul pannello, non dopo.
        sh_ppa_attendi();
#if SH_PROF
        // ora il pannello e' libero: si puo' scrivere nella banda nera
        sh_perf_disegna();
        const int64_t p_pre = esp_timer_get_time();
#endif
        sh_render();
        sh_draw_vol_bar();      // sopra a tutto, ultima cosa dentro fb
#if SH_PROF
        const int64_t p_c = esp_timer_get_time();
#endif
        sh_scale();             // ⚡ avvia il PPA e torna subito
        sh_flush();             // no-op quando il PPA scrive sul pannello
#if SH_PROF
        const int64_t p_d = esp_timer_get_time();
        // ⭐ L'attesa del PPA finisce in SCA insieme all'avvio: cosi' **SCA
        // misura quanto il PPA costa DAVVERO al core**. Se la sovrapposizione
        // funziona deve crollare vicino a zero; se restasse alta vorrebbe dire
        // che il PPA e' piu' lento di un quadro di emulazione — e il numero lo
        // direbbe, invece di lasciarlo indovinare.
        sh_perf_tick((uint32_t)(p_b - p_a),
                     (uint32_t)(p_c - p_pre),
                     (uint32_t)((p_d - p_c) + (p_pre - p_b)));
#endif

        fcount++;

        // USCITA: START TENUTO 3 SECONDI (START e' un pulsante del gioco)
        if (bt_get_buttons() & B_START) {
            if (!start_held_since) start_held_since = esp_timer_get_time();
            else if (esp_timer_get_time() - start_held_since >= 3000000) break;
        } else start_held_since = 0;

        const int64_t due = t0 + FRAME_US;
        int64_t left = due - esp_timer_get_time();
        if (left > 2000) vTaskDelay(pdMS_TO_TICKS((left - 1000) / 1000));
        while (esp_timer_get_time() < due) { /* rifinitura */ }
        if ((fcount & 63) == 0) vTaskDelay(1);      // respiro per il watchdog
    }

    lcd.clear_fb_black();
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

void shinobi_start(void)
{
    xTaskCreatePinnedToCore(sh_task, "shinobi", 16384, nullptr, 5, nullptr, 1);
}

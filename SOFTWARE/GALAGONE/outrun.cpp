// ============================================================================
// outrun.cpp — Out Run (Sega, 1986) sul CABINATONE (ESP32-P4).
//
// DUE 68000 @ 10 MHz (main + sub), video 320x224 a 60,0543 Hz.
// ⚠️ La LOGICA del gioco gira a 30 Hz (contatore di vblank caricato a 1 e
//    decrementato dall'IRQ4: 1 -> 0 -> -1 = due frame): disegnare a 30 fps e'
//    FEDELE all'originale, non un compromesso. Le CPU pero' vanno cadenzate a
//    60 vblank/s, perche' e' il vblank che genera i loro interrupt.
//
// Tutto quello che c'e' qui dentro e' stato verificato OFFLINE con l'harness in
// _verify_gfx\outrun_harness\ (Musashi + zig cc), che rende in PNG l'attract
// mode vero: mappa di memoria, formati di tile/palette/sprite/strada e ordine di
// composizione dei livelli. Vedi il LEGGIMI li' dentro.
//
// ⭐ MAPPA (dal mapper 315-5195, letta dalla tabella in ROM $7B40):
//   reg 0  512K @ 0x000000  ROM (0-0x5FFFF) + work RAM (0x60000-0x67FFF)
//   reg 1  128K @ 0x100000  tile RAM (0x100000) + text RAM (0x110000)
//   reg 2   64K @ 0x120000  PALETTE (8K)
//   reg 3   64K @ 0x130000  SPRITE RAM (4K)
//   reg 4   64K @ 0x140000  I/O: PPI ($140001/3/5), input ($140011), wdog ($140060)
//   reg 5    2M @ 0x200000  ROM del sub · shared 0x260000 · road RAM 0x280000
//   sub:   ROM 0-0x5FFFF · shared 0x60000 · road RAM 0x80000 · road ctrl 0x90000
//
// ⚠️ Il PPI si legge 0x00 (porte di uscita mai scritte), NON 0xFF: con 0xFF il
//    main resta per sempre nello stato 0 del suo main loop.
// ⚠️ Il SUB parte in RESET e lo rilascia il main col bit 0 della porta C del PPI
//    ($140005). Facendolo girare subito, l'azzeramento della shared fatto dal
//    main cancella quello che il sub ha gia' scritto e il gioco si pianta.
//
// USCITA: START tenuto 3 secondi, come gli altri moduli.
// ============================================================================
// ⚡ come in m68k_core.c: l'IDE compila a -Os, e qui dentro ci sono i cicli
//    per-pixel del renderer, dove -O2 conta parecchio. Vale solo per questo file.
#pragma GCC optimize("O2")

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
  #define OR_HAS_PPA 1
#else
  #define OR_HAS_PPA 0
#endif

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "sd_rom.h"
#include "font8x8.h"
#include "audio_pce.h"
#include "cpus/z80/Z80.h"
#include "z80_bus.h"
#include "outrun.h"

extern "C" {
#include "cpus/m68k/m68k.h"
#include "cpus/m68k/m68kops.h"      // m68k_set_tables()
}
#include "m68k_bus.h"

// YM2151 di Jarek Burczynski. ⚠️ E' C puro: senza extern "C" i simboli
// verrebbero cercati decorati. `mamedef.h` PRIMA di `ym2151.h`: e' li' che
// stanno INT16 e stream_sample_t, da cui dipende il typedef SAMP.
extern "C" {
#include "mamedef.h"
#include "ym2151.h"
}

extern jd9165_lcd lcd;

#define B_LEFT  0x01
#define B_RIGHT 0x02
#define B_UP    0x04
#define B_DOWN  0x08
#define B_FIRE  0x10
#define B_START 0x20
#define B_COIN  0x40
#define B_EXTRA 0x80

// ---------------------------------------------------------------- schermo
#define OR_W 320
#define OR_H 224
// PPA a passi di 1/16: 39/16 = 2.4375 (320->780), 42/16 = 2.625 (224->588).
// 780x588 e' quasi esattamente 4:3 (588*4/3 = 784) senza approssimare il passo.
#define GW    780
#define GH    588
#define OR_OX ((LCD_H_RES - GW) / 2)      // 122
#define OR_OY ((LCD_V_RES - GH) / 2)      // 6

// ---------------------------------------------------------------- timing
#define CYC_FRAME  166516                 // 10 MHz / 60,0543 Hz
#define FRAME_US   16651                  // 1e6 / 60,0543
#define LINES      262
#define CYC_HALF   (CYC_FRAME / LINES / 2)

// ---------------------------------------------------------------- memoria
#define ROM_SZ     0x60000
#define WORK_SZ    0x8000
#define TILE_SZ    0x10000
#define TEXT_SZ    0x1000
#define PAL_SZ     0x2000
#define SPR_SZ     0x1000
#define SHARED_SZ  0x8000
#define ROAD_SZ    0x1000
#define TILEROM_SZ 0x30000
#define SPRROM_SZ  0x100000
#define ROADROM_SZ 0x10000
#define TILEPX_SZ  (8192 * 64)            // 8192 tile 8x8 espanse a 1 byte/pixel

#define M68K_JUMP_SIZE (0x10000 * sizeof(void *))
#define M68K_CYC_SIZE  (5 * 0x10000)

static uint8_t *rom_main = nullptr, *rom_sub = nullptr;
static uint8_t *tilerom = nullptr, *sprrom = nullptr, *roadrom = nullptr;
static uint8_t *tilepx  = nullptr;        // tile espanse
static uint8_t *workram = nullptr, *tileram = nullptr, *textram = nullptr;
static uint8_t *palram  = nullptr, *sprram = nullptr, *shared = nullptr;
static uint8_t *roadram = nullptr;
// ⭐⭐ DOPPIO BUFFER. Sprite RAM e road RAM sono entrambe bufferizzate
// dall'hardware, ma con trigger DIVERSI:
//   sprite: SCRITTURA a 0x140070  -> `draw_write()`, scambia sprram <-> sprbuf
//   strada: LETTURA  di 0x?90000  -> `segaic16_road_control_0_r`, roadram <-> roadbuf
// In entrambi i casi e' uno SCAMBIO, non una copia: il buffer vecchio torna
// nella RAM vista dalla CPU, che ci ricostruisce sopra la lista successiva.
// Il DISEGNO legge sempre il buffer, mai la RAM viva.
static uint8_t *sprbuf  = nullptr, *roadbuf = nullptr;
static uint8_t road_control = 0;          // 0x90000: solo bit 0-1 su Out Run
static uint32_t spr_swaps = 0, road_swaps = 0;   // contatori per l'istantanea

static inline void or_swap_buf(uint8_t *a, uint8_t *b, size_t n)
{
    uint32_t *pa = (uint32_t *)a, *pb = (uint32_t *)b;
    for (size_t i = 0; i < n / 4; i++) { const uint32_t t = pa[i]; pa[i] = pb[i]; pb[i] = t; }
}
#define REG5_SZ 0x160000                  // 0x2A0000-0x3FFFFF, resto della regione 5
static uint8_t *reg5 = nullptr;
static uint16_t *pal565 = nullptr;        // palette convertita (4096 entry)
static void *m68k_jump = nullptr, *m68k_cyc = nullptr;
static void *ctx_main = nullptr, *ctx_sub = nullptr;

static uint16_t *fb = nullptr, *gamebuf = nullptr;
static size_t fb_sz = 0, gb_sz = 0;
#if OR_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
static bool ppa_ok = false;
static void *panel_fb = nullptr;
static bool ppa_direct = false;
#endif
static bool scaled_by_ppa = false;      // chi ha riempito gamebuf: PPA o CPU

static int  cur_cpu = 0;                  // 0 = main, 1 = sub
static int  irq_line[2] = { 0, 0 };
static bool sub_halted = true;            // il sub parte in reset
static bool sub_reset_pending = false;
static uint8_t adc_sel = 0;
static uint8_t in_port = 0xFF;            // $140011, attivo basso
static bool pal_dirty = true;
static uint32_t fcount_glob = 0;         // frame emulati, per l'istantanea
static uint32_t spr_px_count = 0;        // pixel di sprite scritti nell'ultimo frame

// ============================================================ mappa memoria
static inline uint8_t *main_area(uint32_t a, uint32_t *off)
{
    a &= 0xFFFFFF;
    if (a < 0x060000)                  { *off = a;                    return rom_main; }
    if (a < 0x080000)                  { *off = a & (WORK_SZ - 1);    return workram; }
    if (a >= 0x100000 && a < 0x110000) { *off = a & (TILE_SZ - 1);    return tileram; }
    if (a >= 0x110000 && a < 0x120000) { *off = a & (TEXT_SZ - 1);    return textram; }
    if (a >= 0x120000 && a < 0x130000) { *off = a & (PAL_SZ - 1);     return palram; }
    if (a >= 0x130000 && a < 0x140000) { *off = a & (SPR_SZ - 1);     return sprram; }
    if (a >= 0x200000 && a < 0x260000) { *off = a - 0x200000;         return rom_sub; }
    if (a >= 0x260000 && a < 0x280000) { *off = a & (SHARED_SZ - 1);  return shared; }
    if (a >= 0x280000 && a < 0x290000) { *off = a & (ROAD_SZ - 1);    return roadram; }
    // ⚠️ Il resto della regione 5 deve essere RAM leggibile/scrivibile: nel
    // simulatore offline lo e', e con questa zona assente (letture 0xFF,
    // scritture perse) il gioco si comporta diversamente. Vedi l'harness in
    // _verify_gfx\outrun_harness (main_ram: reg5 fino a 0x3FFFFF).
    if (a >= 0x2A0000 && a < 0x400000) { *off = a - 0x2A0000;         return reg5; }
    return nullptr;                     // 0x140000 = I/O, 0x290000 = road ctrl
}

static inline uint8_t *sub_area(uint32_t a, uint32_t *off)
{
    a &= 0xFFFFFF;
    if (a < 0x060000)                  { *off = a;                    return rom_sub; }
    if (a < 0x080000)                  { *off = a & (SHARED_SZ - 1);  return shared; }
    if (a >= 0x080000 && a < 0x090000) { *off = a & (ROAD_SZ - 1);    return roadram; }
    return nullptr;
}

// ------------------------------------------------------------------- I/O
#define IS_IO(a) (!cur_cpu && ((a) & 0xFFFFFF) >= 0x140000 && ((a) & 0xFFFFFF) < 0x150000)

// ⭐ Il ROAD CONTROL e' visibile a ENTRAMBE le CPU: il sub lo ha a 0x090000
// (`sub_map` del driver), il main a 0x290000 attraverso la regione 5 del mapper
// (`memory_mapper` case 5: `map_as_handler(0x90000, 0x10000, 0xf00000, ...)`).
#define IS_ROADCTL(a) (((a) & 0xFFFFFF & ~0x200000u) >= 0x090000 && \
                       ((a) & 0xFFFFFF & ~0x200000u) <  0x0A0000 && \
                       (cur_cpu ? (((a) & 0xFFFFFF) < 0x100000) \
                                : (((a) & 0xFFFFFF) >= 0x200000)))

// ⭐ REGISTRI DEL MAPPER 315-5195. Il driver installa il mapper su TUTTO lo
// spazio con `umask16(0x00ff)` (solo il byte BASSO = indirizzi dispari) e poi ci
// sovrascrive sopra le sei regioni programmate: quindi i registri rispondono
// ovunque NON sia coperto da una regione, ripetuti ogni 0x40 byte.
// Out Run usa la finestra a **$FFFF00**: e' li' che la routine di reset copia la
// tabella di 16 word da `$7B40` (`LEA $FF20.W,A0` = $FFFF20).
//   reg = (indirizzo >> 1) & 0x1F   ·   $FFFF07 = reg 0x03 = PORTA SONORA
// Noi la mappa la teniamo fissa, quindi degli altri registri non ce ne facciamo
// nulla: serve intercettare **solo il 3**.
#define IS_MAPPER(a) (!cur_cpu && ((a) & 0xFFFFFF) >= 0xFFFF00 && \
                                  ((a) & 0xFFFFFF) <= 0xFFFF3F)
#define MAPPER_REG(a) ((((a) & 0xFFFFFF) >> 1) & 0x1F)

// --- soundlatch (reg 0x03 del mapper) e reset del sonoro: lo stato sta QUI,
//     e non nel blocco audio piu' in basso, perche' lo usa il bus del 68000.
// ⚠️ Il flag PBF e' di LIVELLO verso il mapper, ma la linea NMI dello Z80 scatta
// solo sul FRONTE di salita: se il 68000 scrive un secondo comando prima che lo
// Z80 abbia letto la porta, il byte viene sovrascritto e **non parte un secondo
// NMI**. Va replicato, altrimenti si generano NMI che l'hardware vero non fa.
static volatile uint8_t snd_to = 0;
static volatile bool    snd_pbf = false;
static volatile bool    snd_nmi_pending = false;
static volatile bool    snd_halted = true;   // reset dal bit D0 della porta C
static volatile bool    snd_reset_pending = false;
// ⚠️⚠️ FINESTRA CIECA DOPO IL RESET DEL Z80 SONORO — difetto latente trovato
// sull'harness (ci si e' inciampati davvero, non e' teoria). Se un NMI arriva
// nei primi ~12,5 us dopo il reset, cioe' PRIMA che il Z80 abbia eseguito l'EXX
// a $000E, il gestore a $0066 legge una porta a caso: **il latch non viene mai
// svuotato**, `snd_pbf` resta alto per sempre, non parte piu' nessun NMI e la
// musica resta MUTA in modo definitivo. Per evitarlo si tiene un margine di
// silenzio dopo ogni reset prima di consegnare il primo NMI: il comando non si
// perde (resta in coda), arriva solo qualche ms piu' tardi.
#define SND_GUARD_SAMPLES 128                // ~4 ms a 32 kHz
static uint32_t snd_guard = SND_GUARD_SAMPLES;
static uint32_t         snd_cmds = 0, snd_lost = 0;   // contatori per l'istantanea

// ⭐⭐⭐ FIFO dei comandi sonori — NON e' quello che fa l'hardware, ed e' voluto.
// Sul cabinato c'e' UN SOLO byte di latch, ma il Z80 vero gira in lockstep col
// 68000 e fa in tempo a prenderlo. Qui il Z80 sonoro sta su un ALTRO CORE e
// avanza a blocchi: guarda l'NMI ogni 8 campioni = 250 us.
// ⚠️ Out Run manda i comandi **a coppie distanti 49,6 us** (due per ogni IRQ2,
// alle scanline 65/66, 129/130, 193/194 — misurato: mai meno di 496 cicli del
// 68000). Con un latch singolo il secondo della coppia veniva SEMPRE
// sovrascritto: **48% dei comandi persi**, un secondo di musica e poi silenzio.
// ⛔ Ridurre il passo dell'NMI NON risolve: provato a 1 campione (31 us), stesso
// identico risultato, perche' i due core non si sincronizzano fra loro.
// Con la FIFO: 0 comandi persi, uscita identica al modello hardware-fedele.
// E' lo stesso genere di aggiramento del "sub tenuto in reset": compensa la
// granularita' con cui interlacciamo le CPU, non un difetto dell'hardware.
#define SND_FIFO_SZ 32                       // potenza di 2
static volatile uint8_t  snd_fifo[SND_FIFO_SZ];
static volatile uint16_t snd_fifo_w = 0, snd_fifo_r = 0;

// produttore: task di emulazione (core 1)
static void snd_latch_write(uint8_t v)
{
    const uint16_t w   = snd_fifo_w;
    const uint16_t nxt = (uint16_t)((w + 1) & (SND_FIFO_SZ - 1));
    if (nxt == snd_fifo_r) { snd_lost++; return; }   // piena: non deve accadere
    snd_fifo[w] = v;
    __sync_synchronize();                    // il dato PRIMA dell'indice
    snd_fifo_w = nxt;
    snd_cmds++;
    if (!snd_pbf) { snd_pbf = true; snd_nmi_pending = true; }
}

// consumatore: task audio (core 0), quando il Z80 legge la porta 0x40-0x7F.
// Un NMI per comando: se dopo l'estrazione ne restano altri, se ne riarma uno.
static uint8_t snd_latch_read(void)
{
    const uint16_t r = snd_fifo_r;
    if (r == snd_fifo_w) { snd_pbf = false; return snd_to; }   // vuota
    snd_to = snd_fifo[r];
    __sync_synchronize();
    snd_fifo_r = (uint16_t)((r + 1) & (SND_FIFO_SZ - 1));
    if (snd_fifo_r != snd_fifo_w) snd_nmi_pending = true;
    else                          snd_pbf = false;
    return snd_to;
    // ⚠️ Finestra di corsa NOTA e ACCETTATA (esiste solo sull'hardware vero: i
    // due core girano davvero in parallelo, l'harness e' sequenziale). Se il
    // produttore legge `snd_pbf` mentre qui lo azzeriamo, e il nostro confronto
    // sugli indici avviene prima che `snd_fifo_w` aggiornato sia visibile, quel
    // comando resta in coda senza NMI armato finche' non arriva il successivo.
    // Non si perde nulla e l'ordine non cambia: si ritarda al piu' di un frame.
    // ⛔ NON "risolverla" facendo riarmare l'NMI anche qui dopo aver azzerato
    // `snd_pbf`: produttore e consumatore potrebbero armarlo ENTRAMBI per lo
    // stesso byte, e il secondo NMI leggerebbe a coda vuota **duplicando il
    // comando**. Un ritardo impercettibile e' meglio di un suono ripetuto.
    // ⚠️ Stessa corsa nello svuotamento `snd_fifo_r = snd_fifo_w` fatto al reset:
    // un byte scritto in quell'istante puo' sopravvivere con `snd_pbf` e
    // `snd_nmi_pending` gia' azzerati, e resta fermo finche' non arriva il
    // comando successivo (<=16 ms) che riarma l'NMI. Nessun blocco permanente.
}

// LETTURA del road control = scambio dei due buffer della strada; il valore
// restituito e' sempre 0xFFFF. ⚠️ E' una lettura CON EFFETTO COLLATERALE.
static inline uint16_t road_ctl_read(void)
{
    or_swap_buf(roadram, roadbuf, ROAD_SZ);
    road_swaps++;
    return 0xFFFF;
}
// SCRITTURA: solo il byte basso, e su Out Run mascherato con 3 (il bit 2,
// "indice per scanline", NON esiste: `data & ((type == ROAD_OUTRUN) ? 3 : 7)`).
static inline void road_ctl_write(uint8_t v) { road_control = v & 3; }

// ⭐⭐ Le QUATTRO porte digitali del gruppo 0x10 sono DISTINTE: l'indice e'
// `offset_word & 3`, cioe' `(off >> 1) & 3` — nel driver
// `return m_digital_ports[offset & 3]->read();` su { SERVICE, UNKNOWN, COINAGE, DSW }.
// ⚠️ Prima rispondevano TUTTE con `in_port`: il gioco leggeva i nostri pulsanti
// anche come DIP switch. Con la marcia sul bit 0x10 sarebbe finita dentro
// "Time Adj." del SWB — si sarebbe cambiata la difficolta' cambiando marcia.
#define DSW_SWA 0xFF   // coinage: 1 gettone / 1 credito
// SWB per il set `outrun`: 0x01 cabinato "Mini Up" · 0x04=0 demo sounds ON ·
// 0x08 inutilizzato · 0x30 Time Adj. Normal · 0xC0 Difficulty Normal
#define DSW_SWB 0xF9

// valori dei canali ADC. 0 = sterzo (0x20..0xE0, centro 0x80), 1 = gas,
// 2 = freno (0x00 a riposo), 3 = bank motor. Il driver, per i canali non
// mappati, restituisce 0x10 (`read_safe(0x10)`).
static uint8_t adc_val[8] = { 0x80, 0x00, 0x00, 0x10, 0x10, 0x10, 0x10, 0x10 };

static uint8_t io_read(uint32_t off)
{
    switch (off & 0x70) {
        // ⚠️ PPI: porte di USCITA mai scritte -> si rileggono 0x00, non 0xFF.
        case 0x00: return 0x00;
        case 0x10:
            switch ((off >> 1) & 3) {
                case 0:  return in_port;       // SERVICE: start, coin, marcia
                case 2:  return DSW_SWA;
                case 3:  return DSW_SWB;
                default: return 0xFF;          // UNKNOWN: tutto a riposo
            }
        case 0x30: return adc_val[adc_sel & 7];
        default:   return 0xFF;                // watchdog e resto
    }
}

static void io_write(uint32_t off, uint8_t v)
{
    // ⭐⭐ 0x140070 = `draw_write()`: SCAMBIA sprite RAM e buffer di disegno.
    // Nella ROM: `NOT.W $140070` a $9792 (init) e `MOVE.B #$FF,$140071` dentro
    // l'IRQ4 (una volta per frame). Il gruppo I/O e' 0x70..0x7F, come nel
    // driver (`switch (offset & 0x70/2)`).
    if ((off & 0x70) == 0x70) { or_swap_buf(sprram, sprbuf, SPR_SZ); spr_swaps++; return; }
    // ⚠️ La scrittura al gruppo 0x30 NON seleziona il canale: nel driver fa solo
    // `m_adc->write()`, cioe' avvia la conversione. Il canale sta altrove.
    if ((off & 0x70) == 0x30) return;
    // porta C del PPI ($140005). Il driver (`video_control_w`):
    //   D7 SG1 · D6 SG0 · D5 display · **D4-D2 = selezione ADC** · D1 CONT
    //   D0 reset della sezione sonora
    // ⭐ Prima `adc_sel` lo prendevamo dalla scrittura a 0x30 e con `& 3`:
    // sbagliata la sorgente E la posizione dei bit, quindi puntava a un canale
    // a caso e i pedali non avrebbero mai potuto rispondere.
    // ⚠️ Il bit 0 qui lo usiamo per tenere/rilasciare il RESET del SUB: e' quanto
    // trovato per scansione sistematica ed e' cio' che fa partire il gioco;
    // nel driver D0 e' il reset del sonoro. Da riconciliare quando si fara'
    // l'audio — vedi la nota nella memoria del progetto.
    if ((off & 0xFF) == 0x05) {
        adc_sel = (v >> 2) & 7;
        const bool gira = (v & 1) != 0;
        // ⭐ D0 nel driver e' il reset della CPU SONORA: qui lo usiamo per
        // entrambe le cose.
        // ⚠️ ATTENZIONE, misurato: D0 NON resta sempre 1 dopo il boot. Ci sono
        // **5 fronti 0->1** in una partita: 4 al boot (frame 2/11/12/29) e uno a
        // **frame 432 = 7,2 s, all'INIZIO PARTITA**. Quindi il nostro doppio uso
        // di D0 rimette in reset anche il **SUB 68000** a ogni inizio partita.
        // Succedeva gia' prima di toccare l'audio e non fa danni misurabili (i 9
        // CRC delle memorie restano identici), ma non e' quello che l'hardware fa:
        // il vero reset del sub e' altrove. Da rivedere se un giorno si toglie
        // l'aggiramento del "sub tenuto in reset".
        // Sul fronte 0->1 la CPU sonora RIPARTE davvero (come l'hardware), e con
        // lei si azzera lo stato del latch: vedi la nota sulla finestra cieca.
        if (gira && snd_halted) snd_reset_pending = true;
        snd_halted = !gira;
        if (gira && sub_halted)  { sub_halted = false; sub_reset_pending = true; }
        else if (!gira)          { sub_halted = true; }
    }
}

// ------------------------------------------------------- callback di Musashi
static unsigned int or_r8(unsigned int a)
{
    uint32_t o; uint8_t *m = cur_cpu ? sub_area(a, &o) : main_area(a, &o);
    if (m) return m[o];
    if (IS_ROADCTL(a)) return (uint8_t)road_ctl_read();
    if (IS_IO(a)) return io_read(a & 0xFF);
    return 0xFF;
}
static unsigned int or_r16(unsigned int a)
{
    uint32_t o; uint8_t *m = cur_cpu ? sub_area(a, &o) : main_area(a, &o);
    if (m) return ((unsigned int)m[o] << 8) | m[o + 1];
    if (IS_ROADCTL(a)) return road_ctl_read();
    if (IS_IO(a)) return 0xFF00 | io_read(a & 0xFF);
    return 0xFFFF;
}
static unsigned int or_r32(unsigned int a)
{
    uint32_t o; uint8_t *m = cur_cpu ? sub_area(a, &o) : main_area(a, &o);
    if (m) return ((unsigned int)m[o] << 24) | ((unsigned int)m[o + 1] << 16) |
                  ((unsigned int)m[o + 2] << 8) | m[o + 3];
    // il driver ha un handler a 16 bit: una lettura a 32 bit sono DUE accessi,
    // quindi due scambi — che si annullano. Netto: nessuno scambio.
    if (IS_ROADCTL(a)) return 0xFFFFFFFF;
    return 0xFFFFFFFF;
}
static inline bool is_rom(const uint8_t *m) { return m == rom_main || m == rom_sub; }

static void or_w8(unsigned int a, unsigned int v)
{
    uint32_t o; uint8_t *m = cur_cpu ? sub_area(a, &o) : main_area(a, &o);
    if (m) {
        if (is_rom(m)) return;
        m[o] = (uint8_t)v;
        if (m == palram) pal_dirty = true;
        return;
    }
    // il driver aggiorna il control solo se e' in gioco il byte BASSO
    // (`ACCESSING_BITS_0_7`): per un accesso a 8 bit significa indirizzo dispari.
    if (IS_ROADCTL(a)) { if (a & 1) road_ctl_write((uint8_t)v); return; }
    // registro 0x03 del mapper = comando al Z80 sonoro (solo byte basso)
    if (IS_MAPPER(a)) { if ((a & 1) && MAPPER_REG(a) == 0x03) snd_latch_write((uint8_t)v); return; }
    if (IS_IO(a)) io_write(a & 0xFF, (uint8_t)v);
}
static void or_w16(unsigned int a, unsigned int v)
{
    uint32_t o; uint8_t *m = cur_cpu ? sub_area(a, &o) : main_area(a, &o);
    if (m) {
        if (is_rom(m)) return;
        m[o] = (uint8_t)(v >> 8); m[o + 1] = (uint8_t)v;
        if (m == palram) pal_dirty = true;
        return;
    }
    if (IS_ROADCTL(a)) { road_ctl_write((uint8_t)v); return; }
    if (IS_MAPPER(a)) { if (MAPPER_REG(a) == 0x03) snd_latch_write((uint8_t)v); return; }
    if (IS_IO(a)) io_write(a & 0xFF, (uint8_t)v);
}
static void or_w32(unsigned int a, unsigned int v)
{
    or_w16(a, v >> 16); or_w16(a + 2, v);
}
static int or_int_ack(int level)
{
    // ⚠️ Qui NON si abbassa la linea: su questo hardware gli interrupt sono
    // temporizzati sulle scanline (assert e clear a una riga di distanza), non
    // cancellati dall'acknowledge come su CPS-1.
    (void)level;
    return M68K_INT_ACK_AUTOVECTOR;
}
static const M68kBus OR_BUS = {
    or_r8, or_r16, or_r32, or_w8, or_w16, or_w32, or_int_ack
};

// ============================================================ palette
// ⚡ I tre contributi RGB565 precalcolati sui 32 livelli possibili. La formula e'
//    identica a prima (`x * 255 / 31` e le stesse maschere), solo tabulata: cosi'
//    spariscono **12.288 divisioni intere per frame** (3 per ognuna delle 4096
//    entry), che su RISC-V non sono gratis.
static uint16_t pc_r[32], pc_g[32], pc_b[32];
static bool     pc_ready = false;

static void or_update_palette(void)
{
    if (!pc_ready) {
        for (uint32_t i = 0; i < 32; i++) {
            const uint32_t c = i * 255 / 31;
            pc_r[i] = (uint16_t)((c & 0xF8) << 8);
            pc_g[i] = (uint16_t)((c & 0xFC) << 3);
            pc_b[i] = (uint16_t)(c >> 3);
        }
        pc_ready = true;
    }
    // 4096 entry; formato S16: 5 bit per canale, il bit basso dai bit 12-14.
    for (int i = 0; i < PAL_SZ / 2; i++) {
        const uint32_t v = ((uint32_t)palram[i * 2] << 8) | palram[i * 2 + 1];
        pal565[i] = (uint16_t)(pc_r[((v & 0x000F) << 1) | ((v >> 12) & 1)] |
                               pc_g[(((v >> 4) & 0x000F) << 1) | ((v >> 13) & 1)] |
                               pc_b[(((v >> 8) & 0x000F) << 1) | ((v >> 14) & 1)]);
    }
    pal_dirty = false;
}

// ============================================================ grafica
// ⚡ 1 bit per tile: "tutti e 64 i pixel sono pen 0", cioe' la tile e' INVISIBILE.
//    Costa 1 KB e si calcola una volta sola, ma fa saltare interi blocchi di
//    schermo senza nemmeno toccare la PSRAM: la fascia del cielo, per esempio,
//    ha le tile tutte vuote (0/64, verificato sui dump del device).
//    Saltare una tile vuota e' equivalente per costruzione: il disegno la
//    scartava comunque pixel per pixel con `if (p)`.
static uint8_t tile_blank[8192 / 8];

// Espansione UNA TANTUM delle tile 8x8 a 3 bitplane -> 1 byte/pixel.
static void or_expand_tiles(void)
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
                const uint8_t m = 0x80 >> x;
                d[x] = (uint8_t)((b0 & m ? 1 : 0) | (b1 & m ? 2 : 0) | (b2 & m ? 4 : 0));
                any |= d[x];
            }
        }
        if (!any) tile_blank[n >> 3] |= (uint8_t)(1 << (n & 7));
    }
}

// ---- LE DUE TILEMAP (sfondo e primo piano), con scroll e selezione pagine.
// Registri dentro la TEXT RAM (word big-endian):
//   0xE80 pagine FG · 0xE82 pagine BG — 4 nibble: bit 3-0 alto-sx, 7-4 alto-dx,
//                                       11-8 basso-sx, 15-12 basso-dx
//   0xE90 scrollY FG · 0xE92 scrollY BG   (bit 15 = column scroll, non gestito)
//   0xE98 scrollX FG · 0xE9A scrollX BG   (bit 15 = row scroll, non gestito)
// ⚠️ Una pagina e' 64*32*2 = **4096 BYTE** (2048 word): 16 pagine x 4096 = 64 KB
//    = tutta la tile RAM. Calcolandola doppia, le pagine 8/9 — proprio quelle
//    che il gioco usa per lo sfondo — finivano fuori e lo schermo restava nero.
// ⚠️ Il formato della entry NON e' quello del text layer: qui
//    tile = e & 0x1FFF e colore = (e >> 6) & 0x7F (nel testo: 0x1FF e >> 9).
static inline uint16_t or_tw(const uint8_t *ram, uint32_t off)
{
    return (uint16_t)(((uint16_t)ram[off] << 8) | ram[off + 1]);
}

// ⚡⚡ RISCRITTA PER TILE (era per PIXEL) — misurato sul device: il render costava
// **26,9 ms** e teneva Out Run a 23 fps. La versione vecchia faceva 320x224 giri
// per tilemap e in ognuno DUE accessi alla PSRAM: la entry in `tileram` (riletta
// otto volte, una per pixel della tile) e un byte di `tilepx` preso da solo, con
// una linea di cache da 64 byte buttata via a ogni lettura. Circa 286.000 accessi
// sparsi alla PSRAM per frame reso, che e' esattamente il tempo che si misurava.
// Adesso:
//   - i SEGMENTI (i pezzi di tile che coprono una riga) dipendono solo da
//     `scrollx`: si calcolano UNA volta per frame, non per pixel;
//   - le entry si leggono UNA volta per riga di tile e si tengono in `rowe[]`:
//     valgono per tutte e 8 le righe, perche' `scrollx` non cambia dentro il
//     frame. Da ~72.000 letture a ~1.200;
//   - i pixel di una tile si leggono di fila (8 byte contigui = una sola linea
//     di cache) invece che uno sparso alla volta;
//   - le tile invisibili si saltano in blocco con `tile_blank`.
// ⚠️ Il risultato dev'essere IDENTICO pixel per pixel: verificato sul PC contro
//    la versione vecchia con i dump del device (`tilecmp.c` nell'harness).
// ⚠️ I confini di tile cadono sempre su multipli di 8, e sia il ribaltamento a
//    0x400 sia il cambio di quadrante a 0x200 sono multipli di 8: dentro un
//    segmento pagina e tile non cambiano MAI. E' cio' che rende lecito uscire
//    dal ciclo per pixel.
static void or_draw_tilemap(int bg)
{
    const uint16_t pages = or_tw(textram, bg ? 0xE82 : 0xE80);
    const int scrolly = or_tw(textram, bg ? 0xE92 : 0xE90) & 0x1FF;
    const int scrollx = or_tw(textram, bg ? 0xE9A : 0xE98) & 0x3FF;

    // ---- i segmenti della riga: dipendono solo da scrollx
    // ⭐ offset X delle tilemap: il driver usa `(0xC0 - xscroll) & 0x3FF` e poi
    // `tilemap_x = screen_x + quello`. A noi mancava il **+0xC0** (192 px), lo
    // stesso 192 del text layer ma con segno diverso.
    struct seg_t { int16_t x, fx, run, tx; uint8_t qx; };
    seg_t seg[OR_W / 8 + 2];
    int nseg = 0;
    for (int x = 0; x < OR_W; ) {
        const int sx = (x + 0xC0 - scrollx + 0x400) & 0x3FF;   // 2 pagine = 1024 px
        const int fx = sx & 7;                                 // 1° pixel dentro la tile
        int run = 8 - fx;                                      // ... fino al bordo
        if (x + run > OR_W) run = OR_W - x;
        seg[nseg].x  = (int16_t)x;
        seg[nseg].fx = (int16_t)fx;
        seg[nseg].run = (int16_t)run;
        seg[nseg].tx = (int16_t)((sx >> 3) & 63);
        seg[nseg].qx = (uint8_t)((sx & 0x200) ? 1 : 0);
        nseg++; x += run;
    }

    uint16_t rowe[OR_W / 8 + 2];             // entry per segmento (0 = niente da fare)
    int last_ty = -1, last_qy = -1;

    for (int y = 0; y < OR_H; y++) {
        const int sy = (y + scrolly) & 0x1FF;         // 2 pagine = 512 px
        const int ty = (sy >> 3) & 31, py = sy & 7;
        const int qy = (sy & 0x100) ? 2 : 0;

        if (ty != last_ty || qy != last_qy) {         // cambiata riga di tile
            for (int i = 0; i < nseg; i++) {
                const int page = (pages >> ((qy | seg[i].qx) * 4)) & 0x0F;
                const uint32_t o = (uint32_t)page * 4096 +
                                   (uint32_t)(ty * 64 + seg[i].tx) * 2;
                uint16_t e = (o + 1 >= TILE_SZ) ? 0 : or_tw(tileram, o);
                const uint32_t tn = e & 0x1FFF;
                if (e && (tile_blank[tn >> 3] & (1 << (tn & 7)))) e = 0;  // tile vuota
                rowe[i] = e;
            }
            last_ty = ty; last_qy = qy;
        }

        uint16_t *dst = fb + (size_t)y * OR_W;
        for (int i = 0; i < nseg; i++) {
            const uint16_t e = rowe[i];
            if (!e) continue;
            // (e >> 6) & 0x7F = banco di 8 pen; l'indice massimo e' 0x7F*8+7 =
            // 1023, sempre dentro le 4096 entry: la vecchia maschera & 0xFFF non
            // tagliava mai nulla.
            const uint8_t  *s   = tilepx + (size_t)(e & 0x1FFF) * 64 + py * 8 + seg[i].fx;
            const uint16_t *pal = pal565 + ((e >> 6) & 0x7F) * 8;
            uint16_t *d = dst + seg[i].x;
            for (int k = 0; k < seg[i].run; k++) {
                const uint8_t p = s[k];
                if (p) d[k] = pal[p];
            }
        }
    }
}

// ---- il TEXT layer. Entry: bit 9-11 colore, bit 0-8 tile (diverso dalle tilemap)
// ⭐⭐ `col0` = prima colonna VISIBILE. La text RAM e' larga `stride` colonne
// (64) ma sullo schermo da 320 px ne entrano solo 40: le visibili sono le
// ULTIME, cioe' 24..63 (64-40=24), non 0..39. Leggendo dalla 0 tutto il testo
// usciva spostato a destra e tagliato ("BES" invece di "BEST OUTRUNNERS",
// "INS" invece di "INSERT COINS!"). Verificato sui dump: con col0=24 compaiono
// intestazione, nomi della classifica, "CREDIT 0" e "1986 (C)SEGA".
static void or_draw_tiles(const uint8_t *ram, int cols, int rows, int stride, int col0)
{
    for (int ty = 0; ty < rows; ty++) {
        const int y0 = ty * 8;
        if (y0 >= OR_H) break;
        for (int tx = 0; tx < cols; tx++) {
            const uint32_t o = (uint32_t)(ty * stride +
                                          ((tx + col0) & (stride - 1))) * 2;
            const uint16_t e = ((uint16_t)ram[o] << 8) | ram[o + 1];
            if (!e) continue;
            const uint32_t tn = e & 0x1FF;
            if (tile_blank[tn >> 3] & (1 << (tn & 7))) continue;   // tile invisibile
            const uint8_t *src = tilepx + (size_t)tn * 64;
            const uint16_t *pal = pal565 + ((e >> 9) & 7) * 8;
            const int x0 = tx * 8;
            for (int y = 0; y < 8; y++) {
                const int py = y0 + y;
                if (py >= OR_H) break;
                uint16_t *dst = fb + (size_t)py * OR_W + x0;
                const uint8_t *s = src + y * 8;
                for (int x = 0; x < 8; x++) {
                    const uint8_t p = s[x];
                    if (p && (unsigned)(x0 + x) < OR_W) dst[x] = pal[p];
                }
            }
        }
    }
}

// ---- la strada (generatore 315-5217)
// road RAM: 0x000+ control/indice per scanline, 0x200+ posizione orizzontale.
// ROM: mappa 512x256 a 2 bit, piani separati (0x0000 e 0x4000), 64 byte/riga.
// ⚠️ costante di centratura 0x5F8: senza, hpos resta oltre 0x200 e non si
//    disegna nulla (esce tutta "fuori strada").
// ⭐ Il CIELO: le scanline col bit 11 (riempimento solido) stanno sopra
// l'orizzonte e non hanno strada. Le tile di quella zona sono **tutte vuote**
// (0/64 verificato sui dump), quindi il colore di fondo lo da' il road
// hardware: indice = `data0 & 0x7F` sulla base 0x400. Va disegnato per PRIMO.
// lettura di una word dal BUFFER della strada, per indice di word
static inline uint16_t or_rw(uint32_t widx)
{
    const uint32_t o = widx * 2;
    if (o + 1 >= ROAD_SZ) return 0;
    return (uint16_t)(((uint16_t)roadbuf[o] << 8) | roadbuf[o + 1]);
}

static void or_draw_sky(void)
{
    const int control = road_control & 3;
    for (int y = 0; y < OR_H; y++) {
        const uint16_t d0 = or_rw(0x000 + y), d1 = or_rw(0x100 + y);
        // ⭐ quale delle DUE strade decide il cielo dipende dal control: con la
        // priorita' invertita comanda road 1. Prima si guardava solo road 0.
        int color = -1;
        switch (control) {
            case 0: if (d0 & 0x800) color = d0 & 0x7F; break;
            case 1: if (d0 & 0x800) color = d0 & 0x7F;
               else if (d1 & 0x800) color = d1 & 0x7F; break;
            case 2: if (d1 & 0x800) color = d1 & 0x7F;
               else if (d0 & 0x800) color = d0 & 0x7F; break;
            case 3: if (d1 & 0x800) color = d1 & 0x7F; break;
        }
        if (color < 0) continue;
        // ⭐ base **0x780** (colorbase3), non 0x400: le entry 0x780-0x7BF sono
        // TUTTE 4F90 = (0,148,255), azzurro cielo — 64 entry identiche, uniche
        // in tutta la palette, ed e' esattamente l'ampiezza di (d & 0x7F). Con
        // 0x400 l'indice cadeva su 0x43F = beige, da cui il "cielo marrone".
        const uint16_t c = pal565[(0x780 | color) & 0xFFF];
        uint16_t *dst = fb + (size_t)y * OR_W;
        for (int x = 0; x < OR_W; x++) dst[x] = c;
    }
}

// ⭐ I COLORI VERI della strada (tabella di hwroad.cpp):
//     base strada  color_offset1 = 0x400 · base esterno color_offset2 = 0x420
//     pixel 0 -> 0x400 ^ 0x00 ^ ( color0       & 1)      asfalto
//     pixel 1 -> 0x400 ^ 0x02 ^ ((color0 >> 1) & 1)      striscia
//     pixel 2 -> 0x400 ^ 0x04 ^ ((color0 >> 2) & 1)      striscia laterale
//     pixel 3 -> se (data0 & 0x200) come il pixel 0, altrimenti
//                0x420 ^ ((color0 >> 8) & 0xF)           FUORI STRADA
// `color0` sta in road RAM 0x600 + indice, con indice = data0 & 0x1FF.
// ⚠️ Prima il pixel 3 lo lasciavo trasparente e i lati dello schermo restavano
//    NERI: il fuori-strada e' un colore del road hardware, non trasparenza.
// ⭐ un pixel della ROM strada. `road` 0 o 1: le due meta' del dump da 64K
// (0x0000 piano 0 / 0x4000 piano 1 per road 0, +0x8000 per road 1). 64 byte per
// riga = 512 pixel, bit dal piu' significativo.
// ⚠️ Il decode del driver marca con il bit 2 (valore **7**) i pixel di valore 3
// nelle colonne 248..255: e' la "stripe", e ha una voce di colore tutta sua.
// Senza, quella fascia usciva col colore del fuori-strada.
static inline uint8_t or_road_pix(int road, uint32_t line, uint32_t h)
{
    if (h >= 0x200) return 3;
    const uint8_t *p0 = roadrom + (road ? 0x8000 : 0) + line * 64;
    const uint8_t *p1 = p0 + 0x4000;
    const uint32_t o = h >> 3;
    const uint8_t m = (uint8_t)(0x80 >> (h & 7));
    uint8_t p = (uint8_t)((p0[o] & m ? 1 : 0) | (p1[o] & m ? 2 : 0));
    if (p == 3 && h >= 256 - 8 && h < 256) p |= 4;
    return p;
}

// ⭐ I COLORI VERI della strada: colorbase1 = 0x400 (strada), 0x420 (esterno).
// Cinque voci per strada, non quattro — la quinta e' la "stripe" (indice 7).
static void or_road_colors(uint16_t *col, uint16_t d, uint16_t c, int road)
{
    const int s = road ? 4 : 0;              // road 1 usa i bit alti di `color`
    const int b = road ? 0x08 : 0x00;        // e uno scostamento di base
    col[0] = pal565[(0x400 ^ (b + 0x00) ^ ((c >> (s + 0)) & 1)) & 0xFFF];
    col[1] = pal565[(0x400 ^ (b + 0x02) ^ ((c >> (s + 1)) & 1)) & 0xFFF];
    col[2] = pal565[(0x400 ^ (b + 0x04) ^ ((c >> (s + 2)) & 1)) & 0xFFF];
    col[3] = (d & 0x200) ? col[0]
           : pal565[(0x420 ^ (road ? 0x10 : 0x00) ^ ((c >> 8) & 0xF)) & 0xFFF];
    col[7] = pal565[(0x400 ^ (b + 0x06) ^ ((c >> (s + 3)) & 1)) & 0xFFF];
}

static void or_draw_road(void)
{
    // ⭐⭐ priorita' fra le due strade quando sono attive entrambe. Tabella presa
    // dal driver: `(priority_map[control-1][pix0] >> pix1) & 1` -> vince road 1.
    static const uint8_t prio_map[2][8] = {
        { 0x80, 0x81, 0x81, 0x87, 0, 0, 0, 0x00 },
        { 0x81, 0x81, 0x81, 0x8F, 0, 0, 0, 0x80 }
    };
    const int control = road_control & 3;
    for (int y = 0; y < OR_H; y++) {
        const uint16_t d0 = or_rw(0x000 + y), d1 = or_rw(0x100 + y);
        // se ENTRAMBE le strade sono "sotto l'orizzonte" la riga e' solo cielo
        if ((d0 & 0x800) && (d1 & 0x800)) continue;
        // ⭐⭐⭐ L'hpos NON si legge per scanline: la line table contiene in
        // `d & 0x1FF` un indice di PROFONDITA' (Z), ed e' QUELLO che indicizza
        // la tabella di scroll — come gia' si faceva per il colore. Il driver:
        //     hpos0 = roadram[0x200 + (data0 & 0x1ff)] & 0xfff
        // (`control & 4` userebbe la scanline, ma su Out Run il control e'
        // mascherato con 3: quel bit non esiste mai.)
        // ⚠️ Leggendolo per scanline la strada curvava in modo diverso da dove
        // il gioco piazza gli oggetti a bordo strada (che usa la STESSA tabella
        // indicizzata per Z): su rettilineo non si vede, in curva le palme e i
        // cartelli "non seguono la strada".
        const uint32_t i0 = d0 & 0x1FF, i1 = d1 & 0x1FF;
        const uint16_t c0 = or_rw(0x600 + i0), c1 = or_rw(0x600 + i1);
        uint16_t col0[8] = {0}, col1[8] = {0};
        or_road_colors(col0, d0, c0, 0);
        or_road_colors(col1, d1, c1, 1);
        // riga della ROM; con il bit 11 alzato si usa la riga fittizia (tutta 3)
        const uint32_t l0 = (d0 >> 1) & 0xFF, l1 = (d1 >> 1) & 0xFF;
        const int dummy0 = (d0 & 0x800) != 0, dummy1 = (d1 & 0x800) != 0;
        uint32_t h0 = (uint32_t)((or_rw(0x200 + i0) - 0x5F8) & 0xFFF);
        uint32_t h1 = (uint32_t)((or_rw(0x400 + i1) - 0x5F8) & 0xFFF);
        uint16_t *dst = fb + (size_t)y * OR_W;
        // lo switch sta FUORI dal ciclo sui pixel, come nel driver: con una
        // strada sola non ha senso calcolare anche l'altra 320 volte.
        if (control == 0) {
            if (dummy0) continue;
            for (int x = 0; x < OR_W; x++) {
                dst[x] = col0[or_road_pix(0, l0, h0)];
                h0 = (h0 + 1) & 0xFFF;
            }
        } else if (control == 3) {
            if (dummy1) continue;
            for (int x = 0; x < OR_W; x++) {
                dst[x] = col1[or_road_pix(1, l1, h1)];
                h1 = (h1 + 1) & 0xFFF;
            }
        } else {
            const uint8_t *pm = prio_map[control - 1];
            for (int x = 0; x < OR_W; x++) {
                const uint8_t p0 = dummy0 ? 3 : or_road_pix(0, l0, h0);
                const uint8_t p1 = dummy1 ? 3 : or_road_pix(1, l1, h1);
                dst[x] = ((pm[p0] >> p1) & 1) ? col1[p1] : col0[p0];
                h0 = (h0 + 1) & 0xFFF;
                h1 = (h1 + 1) & 0xFFF;
            }
        }
    }
}

// ---- gli sprite (315-5211)
// ⭐ Trascrizione FEDELE di `sega_outrun_sprite_device::draw` (MAME
//    src/mame/sega/sega16sp.cpp), che coincide riga per riga con
//    `hwsprites::render()` di Cannonball. Prima era una ricostruzione
//    "ragionata" dai riassunti, e sbagliava in tre punti (vedi sotto):
//    resa misurata sullo stesso dump, 1.491 -> 9.669 pixel.
// Entry di 16 byte: +0 fine lista/nascosto/banco/top+256 · +2 offset · +4
// pitch+X · +6 ombre/priorita'/zoomV · +8 verso/flip/zoomH · +A altezza+colore.
// ⚠️ height = (word[5] >> 8) + 1 e' l'altezza IN RIGHE DI SCHERMO; lo zoom
//    verticale non la cambia, decide solo quanto avanza l'indirizzo sorgente.
// ⚠️ la riga finisce quando il PENULTIMO nibble NELL'ORDINE DI CONSUMO e' 0xF,
//    non al primo 0xF incontrato; 0x0 e 0xF sono ENTRAMBI trasparenti.
#define SPR_PAL_BASE 0x800

// ---- OMBRE. Il pen 0xA di uno sprite col flag ombra (bit 14 di +6) NON e' un
// colore: l'hardware sposta il pixel GIA' PRESENTE in una seconda copia della
// palette, piu' scura. Disegnandolo come colore opaco usciva NERO (nelle ROM
// quel pen della bank ombra e' inutilizzato).
// Fisicamente e' una resistenza in parallelo al DAC a 5 bit, tirata a massa:
//   attenuazione = rShade / (rShade + rDAC),  rDAC = 128,93 ohm
// Cannonball (Chris White, dall'hardware vero): rShade = 220 ohm -> **0,63**.
// MAME usa 470 ohm -> 0,785; Cannonball annota esplicitamente che e' sbagliato,
// e per Out Run la fonte da seguire e' Cannonball.
// 0,63 x 256 = 161. Per passare a MAME basta mettere 201 qui sotto.
#define OR_SHADOW_MUL 161
static inline uint16_t or_shade(uint16_t c)
{
    const uint32_t r = ((c >> 11) & 0x1F) * OR_SHADOW_MUL >> 8;
    const uint32_t g = ((c >>  5) & 0x3F) * OR_SHADOW_MUL >> 8;
    const uint32_t b = ( c        & 0x1F) * OR_SHADOW_MUL >> 8;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

static void or_draw_sprites(void)
{
    const uint32_t ndw = SPRROM_SZ / 4;
    const uint32_t nbank = ndw / 0x10000;
    for (int i = 0; i < (int)(SPR_SZ / 16); i++) {
        // ⭐ dal BUFFER, non dalla RAM viva: la CPU sta gia' costruendo la
        // lista del frame successivo dentro `sprram`.
        const uint8_t *e = sprbuf + i * 16;
        #define EW(k) (((uint16_t)e[(k)] << 8) | e[(k) + 1])
        const uint16_t w0 = EW(0);
        if (w0 & 0x8000) break;                       // fine lista
        if ((w0 & 0x4000) || (w0 & 0x1000)) continue; // nascosto
        const uint16_t w2 = EW(4), w4 = EW(8);
        // ⚠️ zoom su 11 bit (0x7FF), non 10: con 0x3FF uno sprite ingrandito
        // 2x o piu' (zoom >= 0x400) diventava 0 e veniva SCARTATO. E lo zoom
        // piccolo non si scarta, si CLAMPA a 0x40 = 8x (MAME e Cannonball
        // fanno cosi'; con zoom 0 il ciclo su xacc non avanzerebbe mai).
        int32_t zv = EW(6) & 0x7FF, zh = w4 & 0x7FF;
        if (zv < 0x40) zv = 0x40;
        if (zh < 0x40) zh = 0x40;
        const int shadow = (EW(6) >> 14) & 1;   // ombra: il pen 0xA scurisce
        const uint32_t bank = ((w0 >> 9) & 7) % (nbank ? nbank : 1);
        int top = (int)(w0 & 0x1FF) - 0x100;
        const uint16_t off = EW(2);
        int32_t pitch = (int32_t)(int16_t)((w2 >> 1) | ((w4 & 0x1000) << 3)) >> 8;
        // ⚠️ l'aggiustamento della X va fatto PRIMA di togliere 0xBE, e va
        // insieme al bound direzionale del ciclo sui dword (sotto): da solo
        // porterebbe x a 322..449 e lo sprite morirebbe al primo dword.
        int xpos = (int)(w2 & 0x1FF);
        if (xpos < 0x80 && ((w4 & 0x2000) == 0)) xpos += 0x200;
        int x0 = xpos - 0xBE;
        // ⭐⭐ `flip` e' il bit 14 NEGATO, e comanda TRE cose: il verso di
        // lettura della ROM, l'ordine dei nibble e QUALE nibble e' il
        // terminatore di riga. Il bit 13 comanda solo il verso sullo SCHERMO.
        // Prima il verso dei dati veniva preso dal bit 13: sbagliato.
        const int flip   = (~w4 >> 14) & 1;
        const int xdelta = (w4 & 0x2000) ? 1 : -1;
        const int ydelta = (w4 & 0x8000) ? 1 : -1;
        const int h    = (EW(0x0A) >> 8) + 1;
        // ⭐ IL COLORE sta nel byte BASSO della stessa word +0x0A da cui viene
        // l'altezza: e' un indice di banco da 16 pen. La palette degli sprite
        // parte da **0x800**, quindi: palette = 0x800 + (colore << 4) + pixel.
        // ⚠️ Verificato sui colori veri del device: col banco 01 (le palme),
        // `0x800+(col<<4)` da' (98,148,65) e (0,148,0) = VERDE, mentre senza lo
        // 0x800 dava (213,230,246) azzurrino e (197,148,164) rosa — da cui le
        // "palme rosa". Col banco 0F escono (115,65,0) marrone e (230,180,148)
        // carnagione: tronchi e persone.
        const int color = EW(0x0A) & 0x7F;
        #undef EW
        const int adelta = flip ? -1 : 1;
        const uint32_t mark = flip ? 0x0F000000u : 0x000000F0u;
        // ⭐⭐⭐ NIENTE ±1 sull'indirizzo di partenza. L'idioma di Cannonball
        // `data[7] = addr - 1; pixels = spritedata[++data[7]]` PRE-incrementa,
        // quindi il primo dword letto e' `addr`, non `addr-1`. Leggendolo come
        // un post-incremento ogni riga partiva da un dword estraneo: era il
        // difetto piu' pesante (misurato: 9.669 -> 770 pixel da solo).
        const uint32_t sbase = bank * 0x10000;
        uint16_t addr = off;                  // ⚠️ 16 bit: ruota DENTRO il banco
        uint32_t yacc = 0;
        // ⚠️ il verso verticale viene dal bit 15 di +8: si puo' disegnare
        // dal basso verso l'alto. Il ciclo va fino a ytarget, e le righe fuori
        // schermo si SALTANO (niente break: il resto dello sprite puo' rientrare).
        const int ytarget = top + ydelta * h;
        for (int y = top; y != ytarget; y += ydelta) {
            if ((unsigned)y < (unsigned)OR_H) {
                int cx = x0; uint32_t xacc = 0; uint16_t a = addr;
                uint16_t *dst = fb + (size_t)y * OR_W;
                // bound DIREZIONALE come nel driver: chi scorre verso destra
                // esce a destra, chi scorre verso sinistra esce a sinistra.
                // Il vecchio `cx < -8 || cx >= OR_W+8` troncava al primo dword
                // gli sprite che entrano da un bordo.
                while ((xdelta > 0 && cx < (int)OR_W) || (xdelta < 0 && cx >= 0)) {
                    const uint8_t *sp = sprrom + (size_t)(sbase + a) * 4;
                    const uint32_t d = (uint32_t)sp[0] | ((uint32_t)sp[1] << 8) |
                                       ((uint32_t)sp[2] << 16) | ((uint32_t)sp[3] << 24);
                    a = (uint16_t)(a + adelta);
                    for (int n = 0; n < 8; n++) {
                        const int s = flip ? (n * 4) : (28 - n * 4);
                        const uint8_t p = (uint8_t)((d >> s) & 0xF);
                        while (xacc < 0x200) {
                            if ((unsigned)cx < OR_W) {
                                // ⭐ ordine come nel driver: l'OMBRA viene prima
                                // e vale solo per il pen 0xA; su uno sprite senza
                                // flag ombra il pen 0xA e' un colore normale.
                                if (shadow && p == 0x0A) {
                                    dst[cx] = or_shade(dst[cx]);
                                    spr_px_count++;
                                } else if (p != 0 && p != 0xF) {
                                    dst[cx] = pal565[(0x800 + (color << 4) + p) & 0xFFF];
                                    spr_px_count++;
                                }
                            }
                            cx += xdelta;
                            xacc += (uint32_t)zh;
                        }
                        xacc -= 0x200;
                    }
                    // ⚠️ il terminatore e' il PENULTIMO nibble nell'ordine di
                    // consumo: 0x000000F0 se si legge dal MSB, 0x0F000000 se
                    // si legge dal LSB (caso flipped). Prima era fisso.
                    if ((d & mark) == mark) break;
                }
            }
            yacc += (uint32_t)zv;
            addr = (uint16_t)(addr + pitch * (int32_t)(yacc >> 9));
            yacc &= 0x1FF;
        }
    }
}

// Barra verde del volume (COIN tenuto = modalita' volume, vedi input_bt).
// ⚠️ NON DEVE LAMPEGGIARE, ed e' garantito dal PUNTO in cui si disegna: dentro
// `fb`, alla risoluzione nativa 320x224, come ULTIMA cosa del frame. Quindi:
//  - la ridisegna lo stesso passaggio che ha appena riempito `fb`, percio' non
//    puo' capitare un frame in cui il gioco c'e' e la barra no;
//  - passa dal PPA e dal blit **insieme al gioco**: non c'e' nessuna scrittura
//    diretta nel framebuffer del pannello che il blit successivo possa coprire.
// ⛔ Disegnarla dopo la scala, direttamente sul pannello, la farebbe sparire e
//    riapparire a ogni blit: e' l'errore da non fare.
// ⚠️ Qui c'e' un motivo IN PIU' rispetto a Ghouls per tenerla dentro `or_render`:
//    Out Run disegna **un frame ogni due vblank** (logica a 30 Hz). Fuori di qui
//    la barra verrebbe aggiornata a 60 Hz su un'immagine che ne cambia 30, ed e'
//    esattamente cosi' che nascerebbe il lampeggio.
static void or_draw_vol_bar(void)
{
    if (!bt_vol_mode()) return;
    const int BW = 240, BH = 9, BX = (OR_W - BW) / 2, BY = 4;
    const int vfill = BW * bt_vol_pct() / 100;
    for (int y = 0; y < BH; y++) {
        uint16_t *row = fb + (size_t)(BY + y) * OR_W + BX;
        for (int x = 0; x < BW; x++) {
            const bool bordo = (y < 1 || y >= BH - 1 || x < 1 || x >= BW - 1);
            row[x] = bordo ? 0xFFFF : (x < vfill ? 0x07E0 : 0x2104);
        }
    }
}


static void or_render(void)
{
    // ⚡ Torna a convertirsi SOLO quando e' cambiata. Era stata resa incondizionata
    // per togliere di mezzo un dubbio di sincronizzazione mentre si cercava il bug
    // degli sprite; ora che il video e' confermato non serve piu'. Il flag lo
    // alzano tutte le scritture alla palette (or_w8/or_w16, e or_w32 passa da
    // or_w16), e chi scrive e' la stessa task che disegna: nessuna corsa.
    if (pal_dirty) or_update_palette();
    memset(fb, 0, fb_sz);
    or_draw_sky();                               // fondo: cielo dal road hardware
    or_draw_tilemap(1);                          // tilemap di sfondo
    or_draw_tilemap(0);                          // tilemap di primo piano
    or_draw_road();
    spr_px_count = 0;
    or_draw_sprites();
    // testo sopra a tutto. ⭐ col0=24: delle 64 colonne della text RAM sullo
    // schermo entrano solo le ULTIME 40 (scrolldx -192 nel driver).
    or_draw_tiles(textram, 40, 28, 64, 24);
    or_draw_vol_bar();                           // sopra a tutto, ultima cosa in fb
}

// ============================================================ istantanea su SD
// Scrive lo stato della memoria video in /outrun/, per l'analisi OFFLINE con
// gli stessi strumenti gia' usati (rendertest.c legge proprio questi nomi).
// Non e' un debug a schermo: un flash solo, poi si lavora sul PC.
#define OR_SNAPSHOT 0
#if OR_SNAPSHOT
static bool snap_done = false;

static void or_snap_file(const char *path, const void *p, size_t n)
{
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fwrite(p, 1, n, f);
    fclose(f);
}

static void or_snapshot(void)
{
    or_snap_file("/sdcard/outrun/dump_tileram.bin", tileram, TILE_SZ);
    or_snap_file("/sdcard/outrun/dump_textram.bin", textram, TEXT_SZ);
    or_snap_file("/sdcard/outrun/dump_palram.bin",  palram,  PAL_SZ);
    or_snap_file("/sdcard/outrun/dump_sprram.bin",  sprram,  SPR_SZ);
    or_snap_file("/sdcard/outrun/dump_roadram.bin", roadram, ROAD_SZ);
    // ⭐ i BUFFER di disegno: sono questi che il renderer legge davvero, quindi
    // sono questi che vanno dati a rendertest.c per riprodurre il frame.
    or_snap_file("/sdcard/outrun/dump_sprbuf.bin",  sprbuf,  SPR_SZ);
    or_snap_file("/sdcard/outrun/dump_roadbuf.bin", roadbuf, ROAD_SZ);
    // ⭐ il FRAMEBUFFER cosi' come il device lo ha appena disegnato: dice se gli
    // sprite mancano nel RENDER oppure si perdono dopo (scala/blit). Dati e
    // codice sono risultati identici al simulatore, quindi la differenza puo'
    // stare solo qui.
    or_snap_file("/sdcard/outrun/dump_fb.bin", fb, (size_t)OR_W * OR_H * 2);
    // ⭐ e l'immagine DOPO la scala: il framebuffer e' risultato perfetto
    // (71.084 pixel, identico al simulatore), quindi gli sprite si perdono fra
    // fb e schermo. Questo dice se il colpevole e' il PPA o il blit.
    or_snap_file("/sdcard/outrun/dump_gamebuf.bin", gamebuf, (size_t)GW * GH * 2);
    or_snap_file("/sdcard/outrun/dump_shared.bin",  shared,  SHARED_SZ);
    or_snap_file("/sdcard/outrun/dump_workram.bin", workram, WORK_SZ);
    // riepilogo leggibile: PC delle due CPU, stato del sub, conteggi
    FILE *f = fopen("/sdcard/outrun/dump_stato.txt", "w");
    if (!f) return;
    uint32_t palnz = 0;
    for (int i = 0; i < PAL_SZ / 2; i++) if (pal565[i]) palnz++;
    fprintf(f, "frame emulati: %lu\n", (unsigned long)fcount_glob);
    fprintf(f, "PC main = %06lX\n", (unsigned long)m68k_get_reg(ctx_main, M68K_REG_PC));
    fprintf(f, "PC sub  = %06lX\n", (unsigned long)m68k_get_reg(ctx_sub,  M68K_REG_PC));
    fprintf(f, "SR main = %04lX  SR sub = %04lX\n",
            (unsigned long)m68k_get_reg(ctx_main, M68K_REG_SR),
            (unsigned long)m68k_get_reg(ctx_sub,  M68K_REG_SR));
    fprintf(f, "sub_halted = %d\n", (int)sub_halted);
    fprintf(f, "pal565 non neri = %lu\n", (unsigned long)palnz);
    // quanti sprite il device considera disegnabili, e quanti pixel ha scritto
    {
        int esam = 0, dis = 0, hide = 0;
        for (int i = 0; i < (int)(SPR_SZ / 16); i++) {
            const uint8_t *e = sprbuf + i * 16;   // il BUFFER, non la RAM viva
            unsigned w0 = ((unsigned)e[0] << 8) | e[1];
            if (w0 & 0x8000) break;
            esam++;
            if ((w0 & 0x4000) || (w0 & 0x1000)) { hide++; continue; }
            dis++;                                // lo zoom non scarta piu' nulla
        }
        fprintf(f, "road_control = %u\n", (unsigned)road_control);
        fprintf(f, "swap sprite = %lu, swap strada = %lu\n",
                (unsigned long)spr_swaps, (unsigned long)road_swaps);
        fprintf(f, "sprite: esaminati %d, disegnabili %d, nascosti %d\n",
                esam, dis, hide);
        fprintf(f, "pixel sprite scritti nel frame = %lu\n",
                (unsigned long)spr_px_count);
    }
    fprintf(f, "ppa_ok = %d\n", (int)
#if OR_HAS_PPA
            ppa_ok
#else
            -1
#endif
            );
    fclose(f);
}
#endif  // OR_SNAPSHOT

// ============================================================ esecuzione
static void run_cpu(int which, int cycles)
{
    if (which == 1 && sub_halted) return;
    cur_cpu = which;
    m68k_set_context(which ? ctx_sub : ctx_main);
    if (which == 1 && sub_reset_pending) { m68k_pulse_reset(); sub_reset_pending = false; }
    // il livello si impone SEMPRE, anche 0: le linee di IRQ si alzano e si
    // abbassano a tempo (vedi or_run_frame), non all'acknowledge.
    m68k_set_irq(irq_line[which]);
    m68k_execute(cycles);
    m68k_get_context(which ? ctx_sub : ctx_main);
}

// ⭐⭐ Interrupt come li fa il driver (scanline_tick + update_main_irqs):
//   65/129/193  assert IRQ2      66/130/194  CLEAR IRQ2
//   223         assert VBLANK    224         CLEAR VBLANK
// Ogni linea di interrupt resta alzata **una sola scanline**, e il livello del
// main si RICAVA dai due stati: 6 se sono attivi entrambi, 4 se solo vblank,
// 2 se solo irq2.
// ⚠️ Questo era il difetto: tenendo l'IRQ alzato fino all'acknowledge, un IRQ4
// di vblank non ancora servito veniva SOVRASCRITTO dall'IRQ2 della scanline 65
// del frame dopo. Il main perdeva il vblank e smetteva di aggiornare il video,
// mentre il sub continuava a disegnare la strada: sullo schermo restava solo
// quella. ⚠️ Il vettore IRQ6 punta a $7DC0 = `STOP #$2700`, che ferma il 68000
// per sempre: con le linee temporizzate correttamente IRQ2 e vblank non si
// sovrappongono mai (65..66 contro 223..224) e il livello 6 non si presenta.
static int irq2_state = 0, vblank_state = 0;

static inline void update_main_irqs(void)
{
    irq_line[0] = (vblank_state && irq2_state) ? 6 :
                  (vblank_state ? 4 : (irq2_state ? 2 : 0));
}

static void or_run_frame(void)
{
    for (int line = 0; line < LINES; line++) {
        switch (line) {
            case 65: case 129: case 193: irq2_state = 1;  update_main_irqs(); break;
            case 66: case 130: case 194: irq2_state = 0;  update_main_irqs(); break;
            case 223: vblank_state = 1; irq_line[1] = 4;  update_main_irqs(); break;
            case 224: vblank_state = 0; irq_line[1] = 0;  update_main_irqs(); break;
            default: break;
        }
        run_cpu(0, CYC_HALF); run_cpu(1, CYC_HALF);
        run_cpu(0, CYC_HALF); run_cpu(1, CYC_HALF);
    }
}

// ==================================================== AUDIO — fase 1: Z80+YM2151
// Hardware sonoro di Out Run, dal driver (`sound_map` / `sound_portmap`):
//   Z80 @ 16 MHz/4 = 4 MHz
//     0000-EFFF  ROM (epr-10187, 32 KB dentro una region da 64 KB)
//     F000-F0FF  SegaPCM 315-5218, mirror 0x0700 -> risponde su F000-F7FF
//     F800-FFFF  RAM 2 KB
//   porte (global_mask 0xFF):
//     00-01 mirror 3E -> YM2151 @ 4 MHz, quindi risponde su 00-3F
//     40    mirror 3F -> soundlatch (`pread` del mapper), risponde su 40-7F
//
// ⚠️⚠️ L'UNICO interrupt del Z80 sonoro e' l'NMI dal mapper: in Out Run la linea
//   IRQ del YM2151 **non e' collegata** (nel machine config ci sono solo le
//   `add_route`, nessun `irq_handler`). E' la differenza piu' importante rispetto
//   a Ghouls, dove l'IRQ nasce dal timer del chip: qui il programma sonoro lavora
//   a polling sullo stato e l'NMI serve solo a consegnargli il comando.
#define SND_ROM_SZ   0x10000
#define SNDRAM_SZ    0x800
#define PCMREG_SZ    0x100
#define AUD_RATE     PCE_SAMPLERATE       // 32000, clock dell'I2S/ES8311
#define OR_YM_CLOCK  4000000
#define OR_Z80_HZ    4000000
#define AUD_CHUNK    64                   // campioni per blocco (2 ms)
// cicli Z80 per campione in virgola fissa 16.16: 4000000/32000 = 125 esatti
#define Z80_CYC_PER_SAMPLE_FP ((uint32_t)(((uint64_t)OR_Z80_HZ << 16) / AUD_RATE))
// ⭐ Proporzioni del mix: sono quelle del driver (`add_route` 0.30 per il YM2151
// e 0.70 per il SegaPCM), applicate nel ciclo di mix come 77/256 e 179/256.
// Non sono messe a occhio: il picco della sola parte FM, misurato sull'harness su
// 34 s di gioco, e' **28362 = -1,25 dBFS**; 0,30 x 28362 = 8509 lascia 22937 di
// margine al PCM, quindi la somma sta sotto i 32767 nei casi normali.
// ⚠️ Con piu' canali PCM forti insieme il clipping c'e' — ed e' cosi' anche in
// MAME, che somma i 16 canali senza attenuarli fra loro.

static uint8_t *snd_rom = nullptr;        // 64 KB PSRAM
static uint8_t *sndram  = nullptr;        // 2 KB interna
static uint8_t *pcmreg  = nullptr;        // 256 byte: registri SegaPCM (fase 2)
static void    *ym      = nullptr;
static Z80      sndcpu;
static uint8_t  ym_addr = 0;              // registro latchato dalla porta pari
// ⚠️ i buffer del YM2151 sono a 32 BIT, non 16: in ym2151.h `SAMP` e'
// `stream_sample_t` = INT32. Allocandoli a 16 bit, ym2151_update_one scrive il
// doppio dei byte e sfonda l'heap — crash gia' pagato su Ghouls.
static int32_t *ym_l = nullptr, *ym_r = nullptr;
static int16_t *aud_out = nullptr;
static bool     audio_ok = false;

// ---- SegaPCM 315-5218 (fase 2)
// ⚠️ I registri NON sono 16 canali da 16 byte contigui: sono **due blocchi da 8
// separati da 0x80** (nel driver `.select(0x78)` -> canale = (offset >> 3) & 15).
//   basso  +2 volume L · +3 volume R · +4/5 loop addr (bit 8-15 / 16-23)
//          +6 end addr · +7 delta (passo)
//   alto   +4/5 indirizzo corrente · +6 CTRL (bit0 spento, bit1 loop disabilitato,
//          bit4-6 banco)
// ⚠️ Gli offset non elencati sono **RAM vera**: il driver sonoro Sega li usa come
// scratchpad, non sono "registri sconosciuti da ignorare".
// ⭐ L'indirizzo qui e' un accumulatore **16.16** invece del 16.8 dell'hardware:
// cosi' il ricampionamento da 31250 Hz (clock/128) a 32000 e' ESATTO e gratuito,
// perche' 31250/32000 = 125/128 e basta avanzare di `delta * 250`. In piu' il
// wrap naturale a 32 bit sostituisce il mascheramento a 24.
#define PCM_ROM_SZ 0x80000
static uint8_t *pcm_rom = nullptr;
static uint32_t pcm_addr[16];

static inline void spcm_write(uint16_t a, uint8_t d)
{
    const uint8_t off = (uint8_t)a;               // mirror 0x0700: 8 alias, 256 reg
    pcmreg[off] = d;
    if (off & 0x80) {
        const int ch = (off >> 3) & 15;
        switch (off & 7) {
            case 4: pcm_addr[ch] = (pcm_addr[ch] & 0xFF00FFFFu) | ((uint32_t)d << 16); break;
            case 5: pcm_addr[ch] = (pcm_addr[ch] & 0x00FFFFFFu) | ((uint32_t)d << 24); break;
            case 6: if (d & 1) pcm_addr[ch] &= 0xFFFF0000u; break;   // spento: frazione a 0
        }
    }
}

static inline uint8_t spcm_read(uint16_t a)
{
    const uint8_t off = (uint8_t)a;
    if (off & 0x80) {
        const int ch = (off >> 3) & 15;
        // ⚠️ devono restituire l'indirizzo VIVO, non l'ultimo scritto: il driver
        // li polla per sapere se un campione e' finito.
        if ((off & 7) == 4) return (uint8_t)(pcm_addr[ch] >> 16);
        if ((off & 7) == 5) return (uint8_t)(pcm_addr[ch] >> 24);
    }
    return pcmreg[off];
}

// ---- bus del Z80 sonoro
static uint8_t or_snd_rd(uint16_t a)
{
    if (a < 0xF000) return snd_rom[a];
    if (a < 0xF800) return spcm_read(a);          // SegaPCM (mirror 0x0700)
    return sndram[a & (SNDRAM_SZ - 1)];
}

static void or_snd_wr(uint16_t a, uint8_t v)
{
    if (a < 0xF000) return;                       // ROM
    if (a < 0xF800) { spcm_write(a, v); return; }
    sndram[a & (SNDRAM_SZ - 1)] = v;
}

static uint8_t or_snd_in(uint16_t p)
{
    const uint8_t port = (uint8_t)p;              // global_mask(0xFF)
    if (port < 0x40) {                            // YM2151, mirror 0x3E
        if (port & 1) return (uint8_t)ym2151_read_status(ym);
        return 0xFF;
    }
    if (port < 0x80) return snd_latch_read();     // soundlatch: `pread`
    return 0xFF;
}

static void or_snd_out(uint16_t p, uint8_t v)
{
    const uint8_t port = (uint8_t)p;
    if (port < 0x40) {                            // YM2151: pari = indirizzo, dispari = dato
        if (port & 1) ym2151_write_reg(ym, ym_addr, v);
        else          ym_addr = v;
    }
}

static const Z80Bus or_snd_bus = { or_snd_rd, or_snd_wr, or_snd_in, or_snd_out, or_snd_rd };

// ---- fine del bus sonoro: da qui in su il blocco si estrae VERBATIM e si
//      compila sul PC con l'harness, come si e' fatto per il video ----

static void or_audio_init(void)
{
    ym_l    = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_INTERNAL);
    ym_r    = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_INTERNAL);
    aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!ym_l || !ym_r || !aud_out) return;

    ym = ym2151_init(OR_YM_CLOCK, AUD_RATE);
    if (!ym) return;
    ym2151_reset_chip(ym);

    z80_bus_set(&or_snd_bus);
    ResetZ80(&sndcpu);
    sndcpu.IRequest  = INT_NONE;
    sndcpu.IAutoReset = 1;
    sndcpu.TrapBadOps = 0;

    audio_pce_begin();
    audio_ok = true;
}

// Task audio sul CORE 0 (l'emulazione sta sul core 1). E' l'audio a dare il
// tempo al Z80 sonoro, non il video: `audio_pce_write` e' BLOCCANTE finche' il
// DMA non consuma, quindi i 32000 campioni/s scandiscono da soli il clock della
// CPU sonora. Lezione di Hyper Sports: se lo ritma il video, la musica rallenta
// quando calano gli fps.
static void or_audio_task(void *arg)
{
    (void)arg;
    uint32_t acc = 0;
    for (;;) {
        // 1) il Z80 sonoro avanza del tempo del blocco, a fette di 8 campioni.
        //    L'NMI si consegna sul FRONTE, una volta sola per comando.
        // la CPU sonora e' appena stata rilasciata dal reset: riparte da zero e
        // si azzera anche lo stato del latch, altrimenti un comando rimasto in
        // sospeso la troverebbe nella finestra cieca dei primi ~12,5 us.
        // ⚠️ Il reset si serve solo a inizio blocco (64 campioni = 2 ms) mentre
        // `snd_halted = false` ha effetto subito: per al piu' 2 ms qui gira il
        // Z80 NON ancora resettato. Innocuo (riparte dallo stato del ciclo
        // principale precedente) e misurato senza effetti, ma va saputo.
        if (snd_reset_pending) {
            snd_reset_pending = false;
            ResetZ80(&sndcpu);
            sndcpu.IRequest = INT_NONE;
            snd_fifo_r = snd_fifo_w;                 // svuota la coda
            snd_pbf = false;
            snd_nmi_pending = false;
            snd_guard = SND_GUARD_SAMPLES;
        }
        for (int s = 0; s < AUD_CHUNK; s += 8) {
            acc += Z80_CYC_PER_SAMPLE_FP * 8;
            const int cyc = (int)(acc >> 16);
            acc &= 0xFFFF;
            if (!snd_halted) {
                // niente NMI finche' il Z80 non ha finito la sua inizializzazione
                if (snd_guard) snd_guard = (snd_guard > 8) ? (snd_guard - 8) : 0;
                else if (snd_nmi_pending) { snd_nmi_pending = false; IntZ80(&sndcpu, INT_NMI); }
                ExecZ80(&sndcpu, cyc);
            }
        }

        // 2) il chip genera il blocco (qui dentro avanzano i suoi timer, che il
        //    programma sonoro legge a polling)
        SAMP *bufs[2] = { (SAMP *)ym_l, (SAMP *)ym_r };
        ym2151_update_one(ym, bufs, AUD_CHUNK);

        // 3) SegaPCM + mix stereo -> I2S. La write blocca: e' il nostro orologio.
        for (int i = 0; i < AUD_CHUNK; i++) {
            int32_t pl = 0, pr = 0;
            for (int ch = 0; ch < 16; ch++) {
                const uint8_t *lo = pcmreg + ch * 8;          // registri bassi
                uint8_t       *hi = pcmreg + 0x80 + ch * 8;   // registri alti
                const uint8_t ctrl = hi[6];
                if (ctrl & 1) continue;                       // canale spento
                uint32_t ad = pcm_addr[ch];
                // ⚠️ fine campione: confronto con **end + 1**. MAME master ha
                // tolto il +1 nel commit 926cb394b (2026-06-19) senza verifica
                // hardware nella PR, contro libvgm e vent'anni di MAME: senza il
                // +1 ogni campione viene troncato di 256 byte.
                if ((ad >> 24) == (uint8_t)(lo[6] + 1)) {
                    if (ctrl & 2) {                           // loop disabilitato
                        hi[6] = (uint8_t)(ctrl | 1);          // il canale si SPEGNE da solo
                        pcm_addr[ch] = ad & 0xFFFF0000u;
                        continue;
                    }
                    ad = ((uint32_t)lo[5] << 24) | ((uint32_t)lo[4] << 16);
                }
                // il banco si rilegge da ctrl a OGNI campione: cambiarlo mentre
                // il canale suona cambia ROM all'istante. BANK_512 = (ctrl & 0x70) << 12
                const uint32_t ra = (((uint32_t)(ctrl & 0x70) << 12) | (ad >> 16))
                                    & (PCM_ROM_SZ - 1);
                const int32_t v = (int32_t)pcm_rom[ra] - 0x80;   // 8 bit unsigned, 0x80 = silenzio
                pl += v * (lo[2] & 0x7F);                        // il bit 7 del volume si maschera
                pr += v * (lo[3] & 0x7F);
                pcm_addr[ch] = ad + (uint32_t)lo[7] * 250u;      // 31250 -> 32000 esatto
            }
            // ⭐ proporzioni del driver: YM2151 a 0.30, SegaPCM a 0.70
            // (`add_route`). 77/256 = 0,3008 · 179/256 = 0,6992.
            int l = ((ym_l[i] * 77) >> 8) + ((pl * 179) >> 8);
            int r = ((ym_r[i] * 77) >> 8) + ((pr * 179) >> 8);
            if (l >  32767) l =  32767;  if (l < -32768) l = -32768;
            if (r >  32767) r =  32767;  if (r < -32768) r = -32768;
            aud_out[i * 2]     = (int16_t)l;
            aud_out[i * 2 + 1] = (int16_t)r;
        }
        audio_pce_write(aud_out, AUD_CHUNK);
    }
}

// ============================================================ input
// ⭐ Mappa dei tasti (il bridge C6 manda tasti digitali, nessun asse analogico):
//   LEFT/RIGHT = sterzo · A = acceleratore · **B = freno**
//   **Y = marcia lenta/veloce** (alterna) · START = avvia · COIN = credito
//   DOWN resta un alias del freno (nel gioco non serve ad altro). X non e' usato.
// ⭐ Col bridge V2 il cambio ha un tasto suo (Y), cosi' B si libera e diventa il
//    freno: prima B alternava la marcia e il freno stava sul DOWN.
// ⚠️ Il freno non e' mai stato su START, e non deve andarci: `bt_menu_combo()`
//    in input_bt.cpp chiama `esp_restart()` quando START e' tenuto 3 s, ed e'
//    globale a tutti i giochi. Col freno su START una frenata lunga
//    riavvierebbe la console.
//
// Porta SERVICE, dal driver — bit e polarita':
//   0x08 START1 (attivo BASSO) · 0x40 COIN1 (attivo BASSO)
//   0x10 GEAR SHIFT — attivo ALTO, ed e' un PORT_TOGGLE: sul cabinato e' un
//        INTERRUTTORE a due posizioni, non un pulsante. Qui lo alterna il
//        fronte di salita di B. Stato iniziale 0 = marcia LENTA.
//   0x02 service/test, 0x04 service1, 0x80 coin2: lasciati a riposo.
// ⚠️ Prima usavamo 0x01 per COIN e 0x02 per START: 0x01 e' "unknown" e 0x02 e'
//    il TEST switch. Erano i bit sbagliati.
static uint8_t gear_high = 0;             // 0 = lenta, 1 = veloce

static void or_read_inputs(void)
{
    // ⛔⛔ TOLTO il filtro `bt_is_connected()` (2026-08-26). Era l'UNICO gioco
    // che lo aveva, e da quando c'e' la plancia sul mobile rendeva Out Run
    // completamente CIECO ai tasti fisici: non solo freno e cambio — anche
    // COIN, START e lo sterzo. Senza un pad BLE appaiato non si poteva giocare.
    // ⚠️ La ragione storica scritta qui («senza pad `bt_get_buttons()` puo'
    // restituire 0xFF, tutti i tasti premuti») e' stata VERIFICATA alla fonte,
    // non tolta per comodita' — ed e' **falsa col ponte V2**:
    //   · `C6_BLE_Bridge_V2.ino:575` manda `g_buttons`, che nasce a 0
    //     (`parseReport()` parte da `unsigned char buttons = 0`);
    //   · `onDisconnect()` fa esplicitamente `g_buttons = 0` — quindi nemmeno un
    //     tasto tenuto premuto mentre il pad si spegne resta appiccicato;
    //   · l'unico 0xFF nel firmware del C6 e' `lastSentButtons`, una sentinella
    //     per forzare il primo invio: non viene MAI trasmessa;
    //   · e su questo lato `g_uart_buttons` si scrive solo dopo il controllo
    //     dell'XOR, quindi il rumore su una linea scollegata non passa.
    // Il valore veniva da un ponte piu' vecchio ([[feedback_costante_del_primo_caso]]:
    // una condizione difensiva sopravvive all'hardware per cui era nata).
    const uint8_t b     = bt_get_buttons();      // pad OR plancia
    const bool    brake = (b & B_EXTRA) || (b & B_DOWN);   // PA5 / GIU'
    const bool    shift = bt_btn_y();                      // PA6 (o Y del pad)

    // ---- digitali
    // Il cambio e' un INTERRUTTORE, non un pulsante: alterna sul fronte di
    // salita di Y. (Prima lo alternava B, che adesso e' il freno.)
    static bool prev_shift = false;
    if (shift && !prev_shift) gear_high ^= 1;
    prev_shift = shift;

    uint8_t v = 0xFF;
    if (b & B_COIN)  v &= (uint8_t)~0x40;      // COIN1
    if (b & B_START) v &= (uint8_t)~0x08;      // START1
    if (gear_high)   v |=  0x10;               // attivo ALTO
    else             v &= (uint8_t)~0x10;
    in_port = v;

    // ---- analogici, simulati da tasti digitali. Le velocita' di corsa sono
    // quelle del driver (PORT_KEYDELTA): sterzo 4, gas 20, freno 40 per frame.
    // Lo sterzo si RICENTRA da solo al rilascio, come un volante con la molla.
    // ⚠️ Se lo sterzo risultasse invertito, basta scambiare LEFT e RIGHT qui:
    //    il set `outrun` non ha PORT_REVERSE (ce l'hanno altri set).
    int s = adc_val[0];
    if      (b & B_LEFT)  s -= 4;
    else if (b & B_RIGHT) s += 4;
    else if (s > 0x80)  { s -= 6; if (s < 0x80) s = 0x80; }
    else if (s < 0x80)  { s += 6; if (s > 0x80) s = 0x80; }
    if (s < 0x20) s = 0x20;
    if (s > 0xE0) s = 0xE0;
    adc_val[0] = (uint8_t)s;

    int g = adc_val[1] + ((b & B_FIRE) ? 20 : -20);      // acceleratore
    adc_val[1] = (uint8_t)(g < 0 ? 0 : (g > 0xFF ? 0xFF : g));
    int f = adc_val[2] + (brake ? 40 : -40);             // freno (B, oppure DOWN)
    adc_val[2] = (uint8_t)(f < 0 ? 0 : (f > 0xFF ? 0xFF : f));
}

// ============================================================ scala e blit
static void or_scale(void)
{
// PPA riattivato: provato a disattivarlo (scaler software) e il difetto RESTA,
// quindi la scala hardware non c'entra — e il software e' molto piu' lento
// (il gioco non arrivava nemmeno a 600 frame in 15 s).
#define OR_USE_PPA 1

#if OR_HAS_PPA && OR_USE_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        // ⚠️ Niente scrittura DIRETTA nel framebuffer del pannello finche' il
        // gioco non e' visto funzionare: si passa sempre da gamebuf + blit, che
        // e' il percorso sicuro. Il ramo diretto risparmia una copia da 900 KB
        // ma dipende da come il driver DSI ruota i suoi buffer.
        const bool direct = false;
        ppa_srm_oper_config_t op = {};
        op.in.buffer         = fb;
        op.in.pic_w          = OR_W; op.in.pic_h   = OR_H;
        op.in.block_w        = OR_W; op.in.block_h = OR_H;
        op.in.block_offset_x = 0;    op.in.block_offset_y = 0;
        op.in.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.out.buffer        = direct ? panel_fb : gamebuf;
        op.out.buffer_size   = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w         = direct ? LCD_H_RES : GW;
        op.out.pic_h         = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? OR_OX : 0;
        op.out.block_offset_y = direct ? OR_OY : 0;
        op.out.srm_cm        = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle    = PPA_SRM_ROTATION_ANGLE_0;
        op.scale_x           = (float)GW / (float)OR_W;    // 2.4375 = 39/16
        op.scale_y           = (float)GH / (float)OR_H;    // 2.625  = 42/16
        op.mode              = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) {
            ppa_direct = direct; scaled_by_ppa = true; return;
        }
        ppa_ok = false;      // da qui in poi si scala via software
    }
#endif
    // ⚠️ FALLBACK SOFTWARE. Senza, se il PPA fallisce (anche una volta sola)
    // gamebuf resta com'era e lo schermo si CONGELA sull'ultimo frame riuscito:
    // sembrerebbe un gioco bloccato. Qui l'immagine si disegna comunque.
    // Nearest-neighbour con tabella di colonne precalcolata: nessuna divisione
    // dentro il ciclo (39/16 in orizzontale, 42/16 in verticale).
    static uint16_t *colmap = nullptr;
    if (!colmap) {
        colmap = (uint16_t *)heap_caps_malloc(GW * sizeof(uint16_t), MALLOC_CAP_INTERNAL);
        if (!colmap) return;
        for (int x = 0; x < GW; x++) {
            int sx = (x * 16) / 39;             // inverso di 39/16
            colmap[x] = (uint16_t)(sx < OR_W ? sx : OR_W - 1);
        }
    }
    for (int y = 0; y < GH; y++) {
        int sy = (y * 16) / 42;                 // inverso di 42/16
        if (sy >= OR_H) sy = OR_H - 1;
        const uint16_t *src = fb + (size_t)sy * OR_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        for (int x = 0; x < GW; x++) dst[x] = src[colmap[x]];
    }
    ppa_direct = false;
    scaled_by_ppa = false;      // qui ha scritto la CPU: il writeback SERVE
}

static void or_flush(void)
{
#if OR_HAS_PPA
    if (ppa_direct) return;
#endif
    // ⚠️⚠️ IL BUG CHE CANCELLAVA IL FRAME.
    // Qui c'era `esp_cache_msync(gamebuf, ..., DIR_C2M)`. C2M e' cache->memoria:
    // ha senso quando la CPU ha scritto e il DMA deve leggere. Ma quando a
    // riempire gamebuf e' stato il PPA (che scrive in DMA), quel writeback
    // riversa la cache STANTIA sopra i dati appena scalati e li **cancella**:
    // sullo schermo resta il contenuto vecchio, cioe' un fermo-immagine dei
    // primi frame — solo la strada, tutto il resto nero.
    // Ghouls non se ne accorge perche' usa il percorso diretto e da qui esce
    // prima con `if (ppa_direct) return`.
    // Il writeback serve SOLO se a scrivere gamebuf e' stata la CPU, cioe' con
    // lo scaler software di riserva.
    if (!scaled_by_ppa)
        esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(OR_OX, OR_OY, OR_OX + GW, OR_OY + GH, gamebuf);
}

// ============================================================ testo/errori
static void or_text_direct(int x, int y, const char *s, uint16_t fg, int SC)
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

static void or_fatal(const char *msg)
{
    lcd.clear_fb_black();
    or_text_direct(40, 240, TR("OUT RUN: ERRORE", "OUT RUN: ERROR"), 0xF800, 4);
    or_text_direct(40, 300, msg, 0xFFFF, 2);
    or_text_direct(40, 360, TR("FIRE o START per tornare al menu", "FIRE or START to go back to menu"), 0x8C51, 2);
    uint8_t prev = bt_get_buttons();
    for (;;) {
        const uint8_t b = bt_get_buttons(), e = b & ~prev; prev = b;
        if (e & (B_FIRE | B_START)) break;
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    esp_restart();
}

// ============================================================ caricamento
static bool or_alloc(char *err, size_t n)
{
    #define GET(p, sz, cap) do { \
        p = (uint8_t *)heap_caps_malloc((sz), (cap)); \
        if (!p) { snprintf(err, n, "%s%s", TR("memoria esaurita: ", "out of memory: "), #p); return false; } } while (0)
    GET(rom_main, ROM_SZ,     MALLOC_CAP_SPIRAM);
    GET(rom_sub,  ROM_SZ,     MALLOC_CAP_SPIRAM);
    GET(tilerom,  TILEROM_SZ, MALLOC_CAP_SPIRAM);
    GET(sprrom,   SPRROM_SZ,  MALLOC_CAP_SPIRAM);
    GET(roadrom,  ROADROM_SZ, MALLOC_CAP_SPIRAM);
    GET(tilepx,   TILEPX_SZ,  MALLOC_CAP_SPIRAM);
    GET(tileram,  TILE_SZ,    MALLOC_CAP_SPIRAM);
    GET(shared,   SHARED_SZ,  MALLOC_CAP_SPIRAM);
    GET(reg5,     REG5_SZ,    MALLOC_CAP_SPIRAM);
    // le piu' calde in RAM interna, se c'e' posto
    workram = (uint8_t *)heap_caps_malloc(WORK_SZ, MALLOC_CAP_INTERNAL);
    if (!workram) GET(workram, WORK_SZ, MALLOC_CAP_SPIRAM);
    textram = (uint8_t *)heap_caps_malloc(TEXT_SZ, MALLOC_CAP_INTERNAL);
    if (!textram) GET(textram, TEXT_SZ, MALLOC_CAP_SPIRAM);
    palram  = (uint8_t *)heap_caps_malloc(PAL_SZ, MALLOC_CAP_INTERNAL);
    if (!palram)  GET(palram, PAL_SZ, MALLOC_CAP_SPIRAM);
    sprram  = (uint8_t *)heap_caps_malloc(SPR_SZ, MALLOC_CAP_INTERNAL);
    if (!sprram)  GET(sprram, SPR_SZ, MALLOC_CAP_SPIRAM);
    roadram = (uint8_t *)heap_caps_malloc(ROAD_SZ, MALLOC_CAP_INTERNAL);
    if (!roadram) GET(roadram, ROAD_SZ, MALLOC_CAP_SPIRAM);
    // i due buffer di disegno (4 KB l'uno): letti a ogni frame dal renderer,
    // quindi in RAM interna se c'e' posto
    sprbuf  = (uint8_t *)heap_caps_malloc(SPR_SZ, MALLOC_CAP_INTERNAL);
    if (!sprbuf)  GET(sprbuf, SPR_SZ, MALLOC_CAP_SPIRAM);
    roadbuf = (uint8_t *)heap_caps_malloc(ROAD_SZ, MALLOC_CAP_INTERNAL);
    if (!roadbuf) GET(roadbuf, ROAD_SZ, MALLOC_CAP_SPIRAM);
    // ---- audio
    GET(snd_rom, SND_ROM_SZ, MALLOC_CAP_SPIRAM);
    GET(pcm_rom, PCM_ROM_SZ, MALLOC_CAP_SPIRAM);
    sndram = (uint8_t *)heap_caps_malloc(SNDRAM_SZ, MALLOC_CAP_INTERNAL);
    if (!sndram) GET(sndram, SNDRAM_SZ, MALLOC_CAP_SPIRAM);
    pcmreg = (uint8_t *)heap_caps_malloc(PCMREG_SZ, MALLOC_CAP_INTERNAL);
    if (!pcmreg) GET(pcmreg, PCMREG_SZ, MALLOC_CAP_SPIRAM);
    pal565 = (uint16_t *)heap_caps_malloc((PAL_SZ / 2) * 2, MALLOC_CAP_INTERNAL);
    if (!pal565) { snprintf(err, n, TR("memoria esaurita: pal565", "out of memory: pal565")); return false; }
    // tabelle di Musashi (576 KB): non stanno nella DRAM interna, vanno in PSRAM
    m68k_jump = heap_caps_malloc(M68K_JUMP_SIZE, MALLOC_CAP_SPIRAM);
    m68k_cyc  = heap_caps_malloc(M68K_CYC_SIZE,  MALLOC_CAP_SPIRAM);
    if (!m68k_jump || !m68k_cyc) { snprintf(err, n, TR("memoria: tabelle 68000", "memory: 68000 tables")); return false; }
    #undef GET
    return true;
}

// CRC32 (stessa tabella di zlib), calcolato al volo senza tabella in memoria.
static uint32_t or_crc32(const uint8_t *p, size_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++)
            c = (c >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(c & 1)));
    }
    return ~c;
}

static bool or_load(char *err, size_t n)
{
    if (!sd_mount_ready()) { snprintf(err, n, TR("SD non montata", "SD not mounted")); return false; }
    // ⭐ CRC di riferimento dei file prodotti da romconv_outrun.py. Prima si
    // verificava solo il vettore di reset di main.bin: di sprites.bin non si
    // controllava NULLA, quindi una copia incompleta o corrotta sulla SD
    // avrebbe dato sprite mancanti senza alcun avviso.
    struct { const char *p; uint8_t *d; size_t len; uint32_t crc; } F[] = {
        { "/sdcard/outrun/main.bin",    rom_main, ROM_SZ,     0x6D38E5C1 },
        { "/sdcard/outrun/sub.bin",     rom_sub,  ROM_SZ,     0x981EBAE3 },
        { "/sdcard/outrun/tiles.bin",   tilerom,  TILEROM_SZ, 0xEFC8FD91 },
        { "/sdcard/outrun/sprites.bin", sprrom,   SPRROM_SZ,  0x14827157 },
        { "/sdcard/outrun/road.bin",    roadrom,  ROADROM_SZ, 0x0A5F6C05 },
        // ⭐ 32 KB dentro un buffer da 64 KB: il driver dichiara
        // `ROM_REGION(0x10000, "soundcpu")` con una sola ROM da 0x8000.
        // Il CRC A10ABAA9 coincide con `CRC(a10abaa9)` di epr-10187 in MAME.
        { "/sdcard/outrun/snd.bin",     snd_rom,  0x8000,     0xA10ABAA9 },
        // ⭐ 512 KB = 8 banchi da 64 KB. Out Run ne usa 6: i banchi 6-7 sono
        // tutti 0xFF, esattamente come il `ROMREGION_ERASEFF` del driver (e il
        // gioco non li seleziona mai).
        { "/sdcard/outrun/pcm.bin",     pcm_rom,  PCM_ROM_SZ, 0x56DFD68E },
    };
    for (unsigned i = 0; i < sizeof(F) / sizeof(F[0]); i++) {
        if (sd_read_exact(F[i].p, F[i].d, F[i].len) != F[i].len) {
            snprintf(err, n, TR("lettura fallita: %s", "read failed: %s"), F[i].p);
            return false;
        }
        const uint32_t c = or_crc32(F[i].d, F[i].len);
        if (c != F[i].crc) {
            snprintf(err, n, TR("%s: CRC %08lX invece di %08lX", "%s: CRC %08lX instead of %08lX"),
                     F[i].p + 15, (unsigned long)c, (unsigned long)F[i].crc);
            return false;
        }
    }
    // I vettori di reset sono la firma dell'interlacciamento: se un giorno le ROM
    // venissero rigenerate male si vede qui, non con uno schermo nero.
    const uint32_t ssp = ((uint32_t)rom_main[0] << 24) | ((uint32_t)rom_main[1] << 16) |
                         ((uint32_t)rom_main[2] << 8) | rom_main[3];
    if (ssp != 0x00068000) { snprintf(err, n, TR("main.bin: vettore %08lX", "main.bin: vector %08lX"), (unsigned long)ssp); return false; }
    return true;
}

// ============================================================ task
static void or_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };

    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)OR_W * OR_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    // ⇒ IL FRAMEBUFFER SI ALLOCA PIU' IN BASSO, DOPO L'AUDIO. Vedi la nota li'.

    lcd.clear_fb_black();
    // scritta di caricamento unica per tutti i giochi ARCADE, centrata:
    // "LOADING...SD" = 12 caratteri x 8 px x scala 6 = 576 px di larghezza
    or_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                   TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    if (!or_alloc(err, sizeof(err))) or_fatal(err);
    if (!or_load(err, sizeof(err)))  or_fatal(err);

    or_expand_tiles();
    memset(workram, 0, WORK_SZ); memset(tileram, 0, TILE_SZ);
    memset(textram, 0, TEXT_SZ); memset(palram, 0, PAL_SZ);
    memset(sprram, 0, SPR_SZ);   memset(shared, 0, SHARED_SZ);
    memset(roadram, 0, ROAD_SZ); memset(reg5, 0, REG5_SZ);
    memset(sprbuf, 0, SPR_SZ);   memset(roadbuf, 0, ROAD_SZ);
    road_control = 0;
    // sopra i 32 KB della ROM sonora non c'e' nulla (la region del driver e'
    // da 64 KB ma monta una sola EPROM da 32)
    memset(snd_rom + 0x8000, 0, SND_ROM_SZ - 0x8000);
    memset(sndram, 0, SNDRAM_SZ);
    // ⚠️ i registri del SegaPCM partono a 0xFF, NON a 0: il bit 0 di ctrl e'
    // "canale disabilitato", quindi con gli zeri partirebbero tutti e 16 accesi.
    memset(pcmreg, 0xFF, PCMREG_SZ);
    memset(pcm_addr, 0, sizeof(pcm_addr));
    pal_dirty = true;

#if OR_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    // ⚠️ m68k_set_tables() PRIMA di m68k_init(): e' init a costruire la tabella
    // dei salti, e senza puntatori validi scriverebbe a indirizzo 0.
    m68k_bus_set(&OR_BUS);
    m68k_set_tables(m68k_jump, m68k_cyc);
    m68k_init();
    m68k_set_cpu_type(M68K_CPU_TYPE_68000);

    const unsigned int csz = m68k_context_size();
    ctx_main = heap_caps_calloc(1, csz, MALLOC_CAP_INTERNAL);
    ctx_sub  = heap_caps_calloc(1, csz, MALLOC_CAP_INTERNAL);
    if (!ctx_main || !ctx_sub) or_fatal(TR("memoria: contesti 68000", "memory: 68000 contexts"));

    cur_cpu = 0; m68k_pulse_reset(); m68k_get_context(ctx_main);
    cur_cpu = 1; m68k_pulse_reset(); m68k_get_context(ctx_sub);
    sub_halted = true;                 // lo rilascia il main dal PPI

    bt_input_begin();

    // audio: chip + Z80 sonoro su un TASK PROPRIO, core 0 (l'emulazione sta sul
    // core 1). Se l'init fallisce si gioca muti, non si blocca niente.
    or_audio_init();
    if (audio_ok) {
        // ⭐ esito CONTROLLATO: lo stack di un task non ha ripiego in PSRAM, e
        // una create fallita in silenzio accusa la cosa sbagliata
        // ([[feedback_stack_task_prenotato_per_primo]]).
        if (xTaskCreatePinnedToCore(or_audio_task, "or_audio", 8192,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            audio_ok = false;
    }
    if (!audio_ok) {
        char m[64];
        snprintf(m, sizeof m, TR("AUDIO KO - RAM INTERNA LIBERA %luK, MAX %luK", "AUDIO KO - FREE INTERNAL RAM %luK, MAX %luK"),
                 (unsigned long)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                 (unsigned long)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
        or_text_direct(40, LCD_V_RES / 2 + 80, m, 0xF800, 3);
        vTaskDelay(pdMS_TO_TICKS(4000));
    }

    // ---- E SOLO ORA IL FRAMEBUFFER (spostato qui il 2026-08-13) ----------
    // ⛔⛔ Stava in cima al task. Su Ghouls lo stesso ordine ha fatto sparire
    // l'audio senza che nessuno toccasse il suo codice: e' bastato che i giochi
    // aggiunti al binario consumassero qualche KB di globali. Il framebuffer
    // (140 KB) un ripiego in PSRAM ce l'ha — costa velocita' — mentre la
    // `tl_tab` del YM2151 e i buffer DMA dell'I2S no
    // ([[feedback_audio_muto_e_ram_interna]]). Margine da 80 a 48 KB.
    const size_t free_int_kb = heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024;
    if (free_int_kb > fb_sz / 1024 + 48)
        fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    if (!fb || !gamebuf) esp_restart();
    memset(fb, 0, fb_sz); memset(gamebuf, 0, gb_sz);

    lcd.clear_fb_black();

    uint32_t fcount = 0;
    int64_t start_held_since = 0;

    for (;;) {
        const int64_t t0 = esp_timer_get_time();

        or_read_inputs();
        or_run_frame();
        // ⚠️ la logica del gioco gira a 30 Hz: si disegna un frame ogni due
        // vblank. Non e' un compromesso, e' quello che faceva la macchina vera.
        if ((fcount & 1) == 0) {
            or_render();
            or_scale();
            or_flush();
        }
        fcount++; fcount_glob = fcount;


        // Istantanea su SD: servita a trovare il bug della cache in or_flush()
        // (l'emulazione risulto' perfetta — 600 frame in 10 s, palette piena —
        // e il difetto era tutto nel percorso fb->schermo). Si riaccende
        // mettendo OR_SNAPSHOT a 1 e si analizza OFFLINE con rendertest.c.
#if OR_SNAPSHOT
        // soglia bassa: con lo scaler software il gioco non arrivava a 600
        // frame in 15 s e l'istantanea non veniva mai scritta.
        if (!snap_done && fcount >= 100) { snap_done = true; or_snapshot(); }
#endif

        if (bt_get_buttons() & B_START) {
            if (!start_held_since) start_held_since = esp_timer_get_time();
            else if (esp_timer_get_time() - start_held_since >= 3000000) break;
        } else start_held_since = 0;

        // ⚠️ Un frame di Out Run costa molto piu' di uno di Ghouls (DUE 68000):
        // se l'emulazione sfora il tempo di frame, `left` e' negativo e senza
        // uno yield esplicito il task non cede MAI la CPU. Con un solo respiro
        // ogni 64 frame si arriva a 2,5 s fra un yield e l'altro, cioe' al pelo
        // del watchdog dei task (5 s), che al primo intoppo resetta la scheda e
        // fa ripartire il gioco da capo — sembrerebbe "bloccato all'inizio".
        // Qui il respiro c'e' SEMPRE.
        const int64_t due = t0 + FRAME_US;
        int64_t left = due - esp_timer_get_time();
        if (left > 2000) vTaskDelay(pdMS_TO_TICKS((left - 1000) / 1000));
        else             vTaskDelay(1);
        while (esp_timer_get_time() < due) { /* rifinitura */ }
    }

    lcd.clear_fb_black();
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

void outrun_start(void)
{
    // stack generoso come gli altri emulatori
    xTaskCreatePinnedToCore(or_task, "outrun", 16384, nullptr, 5, nullptr, 1);
}

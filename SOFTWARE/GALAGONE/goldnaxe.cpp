// ============================================================================
// GOLDEN AXE — Sega System 16B (1989), ROM board 171-5797.  ⏳ FASE 1.
//
// Set `goldnaxe` (6, US, 8751 317-123A), verificato alla fonte:
//   GAME( 1989, goldnaxe, 0, system16b_i8751_5797, goldnaxe, segas16b_state,
//         init_generic_5797, ROT0, ... )
// `init_generic_5797` = **niente FD1094**: il programma 68000 e' in chiaro.
//
// ─────────────────────────────────────────────────────────────────────────────
// FASE 1 — LA MAPPA DI MEMORIA, che sul 16B NON e' cablata
// ─────────────────────────────────────────────────────────────────────────────
// Su System 16**A** (SHINOBI, [[shinobi_cabinatone_port]]) la mappa e' fissa e
// si scrive a mano. Sul 16**B** c'e' il **mappatore 315-5195**: otto REGIONI,
// ognuna con base e dimensione presi da due suoi registri
//   size = regs[0x10 + 2i] & 3   ->  64 KB / 128 KB / 512 KB / 2 MB
//   base = regs[0x11 + 2i] << 16 (allineata alla dimensione)
// e a reset i registri sono a ZERO: finche' non li scrive qualcuno, il 68000
// non ha una mappa e non va da nessuna parte.
//
// ⭐⭐⭐ A scriverli e' l'**MCU i8751**, il cui bus dati esterno — verificato su
// `mcu_data_map` di MAME — mappa **SOLO** i 32 registri del mappatore. Cioe' il
// mestiere principale di quel chip e' proprio programmare la mappa.
//
// I 16 byte NON sono stati indovinati: sono **estratti dal programma dell'MCU**
// (`mcu.bin`, 4 KB) con analisi statica. A 0x0410 c'e':
//     78 10        MOV  R0,#0x10        ; primo registro del mappatore
//     7A 10        MOV  R2,#0x10        ; 16 byte
//     90 0F EA     MOV  DPTR,#0x0FEA    ; la TABELLA
//     E4 93        CLR A / MOVC A,@A+DPTR
//     F2           MOVX @R0,A           ; -> registro del mappatore
// e la tabella a 0x0FEA e':
//     02 00  02 08  00 3F  00 FF  04 44  0D 40  00 84  00 C4
//
// ⭐ E c'e' una CONFERMA indipendente che la tabella e' quella giusta: il
// vettore di reset del 68000 da' **SSP = 0xFFFFFF00**, e con questa tabella la
// regione 3 (work RAM) sta a **0xFF0000-0xFFFFFF**. Se la tabella fosse
// sbagliata lo stack cadrebbe fuori dalla RAM alla prima PUSH. Non e' una
// supposizione che regge finche' non si prova: e' gia' provata.
// ⚠️ Nell'MCU c'e' anche una SECONDA tabella (a 0x0522) con una mappa diversa e
// compatta. Non e' quella d'avvio; se un giorno il gioco si comportasse in modo
// strano dopo un certo punto, e' li' che si guarda.
//
// ─────────────────────────────────────────────────────────────────────────────
// CHE ALTRO FA L'MCU, e cosa di quello serve gia' adesso
// ─────────────────────────────────────────────────────────────────────────────
// Dai suoi accessi al mappatore (tutti `MOVX @Ri`, 80 in scrittura e 34 in
// lettura) si vede che usa anche:
//   reg 0x03  -> scrive il latch del suono
//   reg 0x04  -> **alza gli interrupt del 68000** (logica negativa: 0x0B = IRQ4)
//   reg 0x05 + 0x07..0x0C -> legge e scrive la memoria del 68000 (protezione)
// ⭐ Il punto 0x04 conta subito: con l'MCU presente MAME NON collega il vblank
// del 68000 (`i8751_main_cpu_vblank` non fa nulla), quindi **l'IRQ4 di quadro
// arriva dall'MCU**. In fase 1 si simula quel solo gesto — alzare IRQ4 a
// vblank — che e' esattamente cio' che l'MCU scrive nel registro 4.
// ⛔ La protezione (reg 0x05) NON e' simulata: se il gioco si ferma ad
// aspettarla, si vedra' dall'harness e allora servira' un core MCS-51 vero.
// ============================================================================
#include <string.h>
#include "lingua.h"   // TR(): scritta di caricamento in italiano / inglese
#include <stdint.h>
#include "cpus/mcs51/mcs51.h"
#include "cpus/m68k/m68k.h"

// ⚠️ Tutto cio' che segue sta FUORI dal blocco estratto dall'harness (che parte
// al marcatore INIZIO piu' sotto): l'harness compila sul PC e non ha ne'
// Arduino ne' l'ESP-IDF. Gli include del guscio stanno quindi qui in testa.
#include <Arduino.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_cache.h"
#if __has_include("driver/ppa.h")
  #include "driver/ppa.h"
  #define GA_HAS_PPA 1
#else
  #define GA_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "board_config.h"
#include "jd9165_lcd.h"
#include "sd_rom.h"
#include "input_bt.h"
#include "font8x8.h"
#include "m68k_bus.h"               // callback globali condivise con gli altri 68000
extern "C" {
#include "cpus/m68k/m68kops.h"      // m68k_set_tables()
}
#include "goldnaxe.h"
// --- sonoro: Z80 + YM2151 + uPD7759 -------------------------------------
#include "audio_pce.h"          // I2S/ES8311 condiviso con gli altri giochi
#include "cpus/z80/Z80.h"
#include "z80_bus.h"            // le callback globali del core Z80
extern "C" {
#include "mamedef.h"            // PRIMA di ym2151.h: e' li' che sta SAMP
#include "ym2151.h"
}


extern jd9165_lcd lcd;

// bit del gamepad (come chooser.cpp / input_bt.cpp)
#define B_LEFT  0x01
#define B_RIGHT 0x02
#define B_UP    0x04
#define B_DOWN  0x08
#define B_FIRE  0x10
#define B_START 0x20
#define B_COIN  0x40
#define B_EXTRA 0x80             // 2o pulsante (tasto B sui pad Xbox, via C6)

// ⭐⭐⭐ L'IDE Arduino compila a **-Os**. Questo file ha SIA il bus del 68000
// (`ga_which`/`ga_r16`/`ga_w16`, su cui passa ogni accesso in memoria della CPU
// emulata) SIA i cicli per pixel del renderer: e' esattamente il caso descritto
// al punto 2 di [[m68k_ottimizzazioni_cabinatone]] — «da controllare per ogni
// nuovo file con cicli per pixel o bus di CPU».
// ⛔ Regola gia' scritta, gia' pagata una volta su `batsugun.cpp`, e che avevo
// letto stamattina senza applicarla al file nuovo. E' la stessa dinamica di
// [[feedback_audio_muto_e_ram_interna]]: una regola letta e non applicata.
#pragma GCC optimize("O2")

// ============================================================================
// ⬇⬇⬇  INIZIO BLOCCO ESTRATTO DALL'HARNESS  (mk_gatest.py)  ⬇⬇⬇
// Da qui fino al marcatore di FINE il codice e' preso VERBATIM e compilato sul
// PC. Non mettere qui dentro chiamate ad Arduino/ESP-IDF.
// ============================================================================

// ---------------------------------------------------------------- geometria
#define GA_W  320                // System 16B: visarea 320x224
#define GA_H  224

// ------------------------------------------------------------------- memoria
#define PRG_SIZE      0x80000    // ROM 68000, 512 KB
#define TILEROM_SIZE  0x60000    // 3 piani da 128 KB
#define SPRROM_SIZE   0x1C0000   // sprite (con il buco a 0x0C0000)
#define SNDROM_SIZE   0x8000     // Z80
#define PCMROM_SIZE   0x20000    // campioni uPD7759
#define TILERAM_SIZE  0x10000    // 64 KB
#define TEXTRAM_SIZE  0x1000
#define SPRRAM_SIZE   0x800
#define PALRAM_SIZE   0x1000
#define WORKRAM_SIZE  0x4000     // 16 KB, specchiata su FF0000-FFFFFF

static uint8_t *prg = 0, *tilerom = 0, *sprrom = 0, *sndrom = 0, *pcmrom = 0;
static uint8_t *tileram = 0, *textram = 0, *sprram = 0, *palram = 0, *workram = 0;

// ⭐ Banchi dei tile: li scrive il GIOCO (regione 1, offset 0x2000) e li legge
// il renderer. Dichiarati qui perche' il bus viene prima del video.
// ⛔⛔ `segaic16.cpp:1209` — i banchi si inizializzano SOLO fino a numbanks, e
// il resto della struttura e' azzerato (`*info = tilemap_info()`). Con
// numbanks = 2 valgono quindi {0, 1, 0, 0, 0, 0, 0, 0}, non {0..7}.
static uint8_t ga_tbank[8] = { 0, 1, 0, 0, 0, 0, 0, 0 };
// ⛔⛔⛔ NON e' 0x2000: `segaic16.cpp:1211` dice **`banksize = 0x2000 / numbanks`**,
// e `segas16b_v.cpp:21` chiama `tilemap_init(0, m_tilemap_type, 0x000, 0, 2)`
// -> numbanks = 2 -> **banksize = 0x1000**.
// Averlo lasciato a 0x2000 rendeva `code / banksize` sempre ZERO su un codice di
// 13 bit: il secondo banco non veniva MAI selezionato e tutte le tile uscivano
// dal primo. Sintomo: il PRIMO PIANO giusto e lo SFONDO fatto di tile sbagliate
// — visibile confrontando la schermata del titolo con lo screenshot MAME.
#define GA_BANKSIZE  0x1000

// ============================================================ mappatore 315-5195
// La tabella estratta dall'MCU (vedi la nota lunga in testa al file).
// ⛔⛔ CORRETTA il 2026-08-21: la mappa d'AVVIO e' quella della tabella a
// **0x0522**, NON quella a 0x0FEA che avevo messo qui leggendo il programma.
// Le tabelle nell'MCU sono due e leggendo il testo non si puo' sapere quale
// venga usata per prima: **l'ordine nel sorgente non e' l'ordine di
// esecuzione**. L'ha detto il core MCS-51 nuovo, ESEGUENDO l'MCU vero
// (`_verify_gfx/goldnaxe_harness/mk_mcu51.py`), e combacia con l'altro indizio
// che avevo gia' in mano e non avevo saputo leggere: il gioco a 0x1FE2 fa
// `LEA $00100000,A2`, e 0x100000 e' la TILERAM **solo in questa mappa**.
// 👉 Serve comunque l'MCU: questa e' la mappa del collaudo, e lui la cambia.
static const uint8_t GA_MAPPER_INIT[16] = {
    0x02, 0x00,   // regione 0: 512 KB @ 000000  ROM
    0x00, 0x1F,   // regione 1:  64 KB @ 1F0000  banchi + moltiplicatore (5797)
    0x08, 0x1E,   // regione 2:  64 KB @ 1E0000
    0x00, 0xFF,   // regione 3:  64 KB @ FF0000  WORK RAM  (SSP = FFFF00 ✓)
    0x04, 0x20,   // regione 4:  64 KB @ 200000  SPRITE RAM
    0x0D, 0x10,   // regione 5: 128 KB @ 100000  TILERAM + TEXTRAM
    0x00, 0x14,   // regione 6:  64 KB @ 140000  PALETTE
    0x00, 0xC4,   // regione 7:  64 KB @ C40000  I/O
};
static uint8_t ga_mapregs[32];

// dimensioni possibili di una regione, da `compute_region()` del device
static const uint32_t GA_REGION_SIZE[4] = { 0x00FFFF, 0x01FFFF, 0x07FFFF, 0x1FFFFF };

struct GaRegion { uint32_t base, mask; };
// tabella «blocco da 64 KB -> indice di regione» usata da `ga_which()`: la
// riempie `ga_mapper_update()`, quindi va dichiarata PRIMA di lei.
static int8_t ga_rgn64k[256];
static GaRegion ga_rgn[8];

static void ga_mapper_update(void)
{
    for (int i = 0; i < 8; i++) {
        const uint32_t mask = GA_REGION_SIZE[ga_mapregs[0x10 + 2 * i] & 3];
        ga_rgn[i].mask = mask;
        ga_rgn[i].base = ((uint32_t)ga_mapregs[0x11 + 2 * i] << 16) & ~mask;
    }
    // tabella 64 KB -> regione, per `ga_which()`.
    // ⚠️ Le regioni si esaminano dalla 7 alla 0 e si prende il PRIMO match: e'
    // la trascrizione letterale del ciclo che c'era qui prima, e va tenuta tale.
    // ⛔ Nota onesta: il commento originale diceva «chi ha indice PIU' BASSO
    // vince sulle sovrapposizioni», ma il codice si fermava al primo match
    // scendendo da 7, cioe' al piu' ALTO. NON e' stato cambiato — il gioco gira
    // cosi' e non ci sono accessi fuori mappa, quindi le regioni non si
    // sovrappongono e la differenza non si vede. Se un giorno si vedesse, la
    // domanda e' quale dei due sia giusto, non quale sia piu' veloce.
    for (int b = 0; b < 256; b++) {
        const uint32_t a = (uint32_t)b << 16;
        int r = -1;
        for (int i = 7; i >= 0; i--)
            if ((a & ~ga_rgn[i].mask) == ga_rgn[i].base) { r = i; break; }
        ga_rgn64k[b] = (int8_t)r;
    }
}

static void ga_mapper_reset(void)
{
    memset(ga_mapregs, 0, sizeof(ga_mapregs));
    memcpy(ga_mapregs + 0x10, GA_MAPPER_INIT, 16);
    ga_mapper_update();
}

// ⭐ Contatori di VITALITA': senza video non si "vede" niente, quindi la prova
// che il gioco gira sono questi. Li legge l'harness.
static uint32_t ga_w_tile = 0, ga_w_text = 0, ga_w_pal = 0, ga_w_spr = 0;
static uint32_t ga_w_work = 0, ga_r_io = 0, ga_w_sound = 0, ga_w_mapper = 0;
static uint32_t ga_bad_r = 0, ga_bad_w = 0;      // accessi fuori da ogni regione

// ⚙ SONDA — solo nell'harness (`-DGA_SONDA`), zero costo nel firmware.
// Conta quante volte il gioco tocca OGNI registro del compare/timer: e' il
// modo di sapere se il chip finto basta, invece di dedurlo
// ([[feedback_ottimizzare_contando_accessi]] / [[feedback_verify_before_estimate]]).
#ifdef GA_SONDA
static uint32_t ga_cmp1_rc[16], ga_cmp1_wc[16], ga_cmp2_rc[16], ga_cmp2_wc[16];
static uint32_t ga_mul_rc = 0, ga_mul_wc = 0;
// ⭐ Il VALORE che il gioco si sente rispondere quando rilegge la STORIA (reg4):
// e' li' che si vede la differenza fra il banco finto (sempre 0 = «mai dentro
// i limiti») e il chip vero. Istogramma sui 4 valori possibili con 2 confronti.
static uint32_t ga_cmp_st[8];
#define GA_S_CMP_ST(v) (ga_cmp_st[(v) & 7]++)
// ⭐ I COMANDI VERI AL Z80 SONORO, col quadro in cui il gioco li scrive: e' il
// materiale con cui l'harness del SUONO fa cantare il chip sul PC senza dover
// far girare anche il 68000 (stessa tecnica di `cmds.txt` per shinobi).
static uint16_t ga_cmd_quadro[1024]; static uint8_t ga_cmd_val[1024];
static uint32_t ga_cmd_n = 0, ga_quadro_corrente = 0;
#define GA_S_SNDCMD(v) do { if (ga_cmd_n < 1024) { \
        ga_cmd_quadro[ga_cmd_n] = (uint16_t)ga_quadro_corrente; \
        ga_cmd_val[ga_cmd_n] = (uint8_t)(v); ga_cmd_n++; } } while (0)
#define GA_S_CMP1_R(i) (ga_cmp1_rc[(i)]++)
#define GA_S_CMP1_W(i) (ga_cmp1_wc[(i)]++)
#define GA_S_CMP2_R(i) (ga_cmp2_rc[(i)]++)
#define GA_S_CMP2_W(i) (ga_cmp2_wc[(i)]++)
#define GA_S_MUL_R()   (ga_mul_rc++)
#define GA_S_MUL_W()   (ga_mul_wc++)
#else
#define GA_S_CMP_ST(v) ((void)0)
#define GA_S_SNDCMD(v) ((void)0)
#define GA_S_CMP1_R(i) ((void)0)
#define GA_S_CMP1_W(i) ((void)0)
#define GA_S_CMP2_R(i) ((void)0)
#define GA_S_CMP2_W(i) ((void)0)
#define GA_S_MUL_R()   ((void)0)
#define GA_S_MUL_W()   ((void)0)
#endif

// --------------------------------------------------------- 315-5248 moltiplicatore
// Due operandi a 16 bit, prodotto CON SEGNO a 32 bit. (regione 1, offset 0x0000)
static uint16_t ga_mul[4];
static uint16_t ga_mul_r(uint32_t off)
{
    switch (off & 3) {
        case 0: case 1: return ga_mul[off & 3];
        default: {
            const int32_t p = (int32_t)(int16_t)ga_mul[0] * (int32_t)(int16_t)ga_mul[1];
            return (off & 1) ? (uint16_t)p : (uint16_t)(p >> 16);
        }
    }
}
// ⚠️ MAME scrive `m_regs[offset & 1]`: i registri SCRIVIBILI sono DUE, non
// quattro. Con `& 3` una scrittura all'offset 2 o 3 finiva in un registro che
// nessuno legge, e i due operandi restavano quelli di prima.
static void ga_mul_w(uint32_t off, uint16_t v) { ga_mul[off & 1] = v; }

// --------------------------------------------------- 315-5250 compare/timer
// ⛔⛔⛔ NON e' un banco di registri: e' un CONFRONTO CON PINZATURA, e Golden
// Axe lo usa per la matematica di gioco. Trascritto da
// `src/mame/sega/segaic16_m.cpp`, `sega_315_5250_compare_timer_device`:
//   reg0 = limite A   reg1 = limite B   reg2 = valore
//   scrivere reg0/reg1/reg6 -> confronto SENZA storia
//   scrivere reg2          -> confronto E un BIT in piu' nella STORIA (reg4)
//   reg3 = 0x8000 sotto il minimo, 0x4000 sopra il massimo, 0x0000 se DENTRO
//   reg7 = il valore PINZATO fra i due limiti
//   scrivere reg4          -> azzera la storia e riparte dal bit 0
//   leggere  reg5/reg6     -> alias di reg1/reg2
// ⭐⭐ La misura che l'ha inchiodato (harness, 1.400 quadri): il gioco scrive
// 56 volte reg0, 56 reg1, 56 reg2, e **azzera e rilegge reg4 28 volte** — cioe'
// due confronti per interrogazione, e cio' che guarda sono i DUE BIT DI STORIA.
// Col banco finto rileggeva esattamente cio' che aveva appena scritto in reg4
// (zero): «nessun confronto e' andato a segno», sempre. Da cui i colpi che non
// fanno danno e i nemici che non muoiono.
// ⚠️ 9/D = riconoscimento dell'IRQ del timer, B/F = latch verso il Z80 sonoro:
// qui non servono (contati ZERO), il latch del suono passa dal mappatore.
typedef struct { uint16_t reg[16]; uint8_t bit; } GaCmp;
static GaCmp ga_cmp1, ga_cmp2;

static void ga_cmp_exec(GaCmp *c, bool storia)
{
    const int16_t b1 = (int16_t)c->reg[0], b2 = (int16_t)c->reg[1];
    const int16_t v  = (int16_t)c->reg[2];
    const int16_t mn = (b1 < b2) ? b1 : b2;
    const int16_t mx = (b1 > b2) ? b1 : b2;
    if      (v < mn) { c->reg[7] = (uint16_t)mn; c->reg[3] = 0x8000; }
    else if (v > mx) { c->reg[7] = (uint16_t)mx; c->reg[3] = 0x4000; }
    else             { c->reg[7] = (uint16_t)v;  c->reg[3] = 0x0000; }
    // ⚠️ MAME fa `m_regs[4] |= (m_regs[3] == 0) << m_bit++` senza limite: oltre
    // il 16° confronto sarebbe uno spostamento indefinito. Qui il contatore si
    // ferma a 16, che e' lo stesso risultato (reg4 e' a 16 bit) ma definito.
    if (storia) {
        if (c->bit < 16) {
            if (c->reg[3] == 0) c->reg[4] |= (uint16_t)(1u << c->bit);
            c->bit++;
        }
    }
}

static uint16_t ga_cmp_r(GaCmp *c, uint32_t off)
{
    switch (off & 15) {
        case 0x4: GA_S_CMP_ST(c->reg[4]); return c->reg[4];
        case 0x0: case 0x1: case 0x2: case 0x3: return c->reg[off & 15];
        case 0x5: return c->reg[1];
        case 0x6: return c->reg[2];
        case 0x7: return c->reg[7];
        default:  return 0xFFFF;
    }
}

static void ga_cmp_w(GaCmp *c, uint32_t off, uint16_t v)
{
    switch (off & 15) {
        case 0x0: c->reg[0] = v; ga_cmp_exec(c, false); break;
        case 0x1: c->reg[1] = v; ga_cmp_exec(c, false); break;
        case 0x2: c->reg[2] = v; ga_cmp_exec(c, true);  break;
        case 0x4: c->reg[4] = 0; c->bit = 0;            break;
        case 0x6: c->reg[2] = v; ga_cmp_exec(c, false); break;
        case 0x8: case 0xC: c->reg[8]  = v;             break;
        case 0xA: case 0xE: c->reg[10] = v;             break;
        default: break;
    }
}


// ------------------------------------------------------------------- I/O
// `standard_io_r/w` di segas16b.cpp: offset di word mascherato a 0x1fff, poi
//   0x1000/2 -> SERVICE / P1 / (inutilizzata) / P2
//   0x2000/2 -> DSW2 / DSW1
static uint8_t in_service = 0xFF, in_p1 = 0xFF, in_p2 = 0xFF;
static uint8_t dsw1 = 0xFF, dsw2 = 0xFF;
static uint8_t sound_latch = 0;

// ============================================================ bus del 68000
// Ogni accesso passa dalle otto regioni del mappatore: NON da intervalli
// cablati. E' l'unico modo perche' i mirror e una eventuale riprogrammazione
// della mappa restino fedeli.
// ⭐⭐⭐ La ricerca della regione era un ciclo di OTTO iterazioni su ogni singolo
// accesso in memoria del 68000 — e per una lettura word veniva fatto **DUE
// volte** (`ga_fuori` poi `ga_r16`). E' la funzione piccola eseguita centomila
// volte di [[feedback_ottimizzare_contando_accessi]].
// ✅ Diventa **un accesso a tabella**: tutte e quattro le dimensioni possibili di
// regione (64 KB, 128 KB, 512 KB, 2 MB) sono >= 64 KB e le basi sono allineate
// alla dimensione (`base & ~mask`), quindi l'appartenenza dipende SOLO dai bit
// 16..23 dell'indirizzo. 256 voci, ricostruite quando l'MCU riprogramma la mappa
// (~160 volte per quadro contro ~10.000 accessi: si paga dove costa meno).
// ⚠️ La tabella riproduce ESATTAMENTE il ciclo di prima — primo match scendendo
// da 7 — perche' una modifica di prestazioni non deve cambiare un solo pixel.
// ⚠️ Dichiarata piu' in alto (la RIEMPIE `ga_mapper_update`, che viene prima):
// stessa trappola gia' annotata per `ga_tbank`.
static inline int ga_which(uint32_t a, uint32_t *off)
{
    a &= 0xFFFFFF;
    const int r = ga_rgn64k[a >> 16];
    if (r < 0) return -1;
    *off = a & ga_rgn[r].mask;
    return r;
}

static uint16_t ga_r16(uint32_t a)
{
    uint32_t off;
    const int r = ga_which(a, &off);
    switch (r) {
        case 0:  return (uint16_t)((prg[off & (PRG_SIZE - 1)] << 8) | prg[(off & (PRG_SIZE - 1)) + 1]);
        case 1: {                                   // banchi + matematica
            const uint32_t w = (off >> 1) & 0x1FFF;
            if ((w & 0x1800) == 0x0000) { GA_S_MUL_R(); return ga_mul_r(w); }
            if ((w & 0x1800) == 0x0800) { GA_S_CMP1_R(w & 15); return ga_cmp_r(&ga_cmp1, w); }
            return 0xFFFF;
        }
        case 2:  GA_S_CMP2_R((off >> 1) & 15); return ga_cmp_r(&ga_cmp2, off >> 1);
        case 3:  { const uint32_t o = off & (WORKRAM_SIZE - 1);
                   return (uint16_t)((workram[o] << 8) | workram[o + 1]); }
        case 4:  { const uint32_t o = off & (SPRRAM_SIZE - 1);
                   return (uint16_t)((sprram[o] << 8) | sprram[o + 1]); }
        case 5:  if ((off & 0x1F000) >= 0x10000) {
                     const uint32_t o = off & (TEXTRAM_SIZE - 1);
                     return (uint16_t)((textram[o] << 8) | textram[o + 1]);
                 } else {
                     const uint32_t o = off & (TILERAM_SIZE - 1);
                     return (uint16_t)((tileram[o] << 8) | tileram[o + 1]);
                 }
        case 6:  { const uint32_t o = off & (PALRAM_SIZE - 1);
                   return (uint16_t)((palram[o] << 8) | palram[o + 1]); }
        case 7: {                                   // I/O
            ga_r_io++;
            const uint32_t w = (off >> 1) & 0x1FFF;
            if ((w & 0x1800) == 0x0800) {
                static const uint8_t *porte[4] = { &in_service, &in_p1, &in_p1, &in_p2 };
                const uint8_t v = (w & 3) == 2 ? 0xFF : *porte[w & 3];
                return (uint16_t)(0xFF00 | v);
            }
            if ((w & 0x1800) == 0x1000) return (uint16_t)(0xFF00 | ((w & 1) ? dsw1 : dsw2));
            return 0xFFFF;
        }
        default: ga_bad_r++; return 0xFFFF;
    }
}

static void ga_w16(uint32_t a, uint16_t v)
{
    uint32_t off;
    const int r = ga_which(a, &off);
    switch (r) {
        case 0:  return;                            // ROM: scritture ignorate
        case 1: {
            const uint32_t w = (off >> 1) & 0x1FFF;
            if      ((w & 0x1800) == 0x0000) { GA_S_MUL_W(); ga_mul_w(w, v); }
            else if ((w & 0x1800) == 0x0800) { GA_S_CMP1_W(w & 15); ga_cmp_w(&ga_cmp1, w, v); }
            // ⭐ IL BANCO DEI TILE: `tilemap_set_bank(0, offset & 1, data & 7)`.
            // Senza, meta' della grafica punta al posto sbagliato — e non da'
            // nessun errore, solo tile scambiate.
            else if ((w & 0x1800) == 0x1000) ga_tbank[w & 1] = (uint8_t)(v & 7);
            return;
        }
        case 2:  GA_S_CMP2_W((off >> 1) & 15); ga_cmp_w(&ga_cmp2, off >> 1, v); return;
        case 3:  { const uint32_t o = off & (WORKRAM_SIZE - 1);
                   workram[o] = (uint8_t)(v >> 8); workram[o + 1] = (uint8_t)v;
                   ga_w_work++; return; }
        case 4:  { const uint32_t o = off & (SPRRAM_SIZE - 1);
                   sprram[o] = (uint8_t)(v >> 8); sprram[o + 1] = (uint8_t)v;
                   ga_w_spr++; return; }
        case 5:  if ((off & 0x1F000) >= 0x10000) {
                     const uint32_t o = off & (TEXTRAM_SIZE - 1);
                     textram[o] = (uint8_t)(v >> 8); textram[o + 1] = (uint8_t)v;
                     ga_w_text++;
                 } else {
                     const uint32_t o = off & (TILERAM_SIZE - 1);
                     tileram[o] = (uint8_t)(v >> 8); tileram[o + 1] = (uint8_t)v;
                     ga_w_tile++;
                 }
                 return;
        case 6:  { const uint32_t o = off & (PALRAM_SIZE - 1);
                   palram[o] = (uint8_t)(v >> 8); palram[o + 1] = (uint8_t)v;
                   ga_w_pal++; return; }
        case 7:  return;                            // I/O in scrittura: fase 2
        default: ga_bad_w++; return;
    }
}

// ============================================================ registri del mappatore
// ⭐ Questi li usano ENTRAMBE le CPU: il 68000 (sui byte dispari di tutto lo
// spazio che nessuna regione rivendica, `umask16(0x00ff)`) e l'MCU (che ha SOLO
// questi 32 byte come bus dati esterno). Semantica trascritta da `read()`/
// `write()` del device 315-5195.
static uint8_t  ga_68k_halt = 0;     // regs[0x02] & 3 == 3
static uint8_t  ga_irq_lvl  = 0;     // livello richiesto al 68000 (0 = nessuno)
static uint8_t  ga_from_snd = 0;     // dato che il Z80 sonoro rimanda indietro
// ⭐ PBF: il 315-5195 alza questa linea quando il 68000 deposita un comando nel
// latch, ed e' cablata all'ingresso IRQ del Z80 sonoro. La abbassa il Z80
// LEGGENDO il latch. Sta qui dentro perche' la alza il mappatore; a servirsene
// e' il blocco sonoro, che sta fuori dal pezzo estratto dall'harness video.
static volatile uint8_t ga_snd_irq = 0;
static uint32_t ga_spin_68k = 0;     // cicli di stallo imposti dall'MCU
static uint8_t  ga_68k_da_resettare = 0;
static uint32_t ga_prot_r = 0, ga_prot_w = 0;   // operazioni di protezione

static uint8_t ga_mapper_r8(uint8_t reg)
{
    switch (reg & 0x1F) {
        case 0x00: case 0x01: return ga_mapregs[reg & 1];
        // ⛔⛔ NON rilegge cio' che si e' scritto: dice se il 68000 e' FERMO.
        // L'MCU scrive 0x03 (halt) e poi ASPETTA di rileggere zero. Modellarlo
        // come una normale cella lo fa girare a vuoto per sempre.
        case 0x02: return (uint8_t)(((ga_mapregs[0x02] & 3) == 3) ? 0x00 : 0x0F);
        case 0x03: return ga_from_snd;
        default:   return 0xFF;
    }
}

static void ga_mapper_w8(uint8_t reg, uint8_t v)
{
    reg &= 0x1F;
    const uint8_t vecchio = ga_mapregs[reg];
    ga_mapregs[reg] = v;
    ga_w_mapper++;
    switch (reg) {
        case 0x02:                      // halt / reset del 68000
            if ((vecchio ^ v) & 3) {
                const uint8_t nuovo = (uint8_t)(((v & 3) == 3) ? 1 : 0);
                // ⭐ Uscendo dall'halt il 68000 RIPARTE dai vettori — e li rilegge
                // attraverso la mappa che l'MCU ha appena programmato. E' cosi'
                // che il gioco vede una mappa valida al primo fetch.
                if (ga_68k_halt && !nuovo) ga_68k_da_resettare = 1;
                ga_68k_halt = nuovo;
            }
            break;
        // ⭐ `write_to_sound` del 315-5195: deposita il comando E alza PBF, cioe'
        // la linea IRQ del Z80 sonoro. E' un IRQ di LIVELLO — lo abbassa il Z80
        // quando LEGGE il latch ([[feedback_irq_di_livello_non_si_scarta]]).
        case 0x03: sound_latch = v; ga_snd_irq = 1; ga_w_sound++; GA_S_SNDCMD(v); break;
        case 0x04:                      // IRQ al 68000, LOGICA NEGATIVA: 0x0B = IRQ4
            if ((v & 7) != 7) ga_irq_lvl = (uint8_t)(~v & 7);
            break;
        case 0x05:
            // ⭐ IL CANALE DELLA PROTEZIONE: l'MCU legge e scrive la memoria del
            // 68000 attraverso questi latch. 0x01 = scrivi, 0x02 = leggi.
            if (v == 0x01) {
                const uint32_t a = ((uint32_t)ga_mapregs[0x0A] << 17)
                                 | ((uint32_t)ga_mapregs[0x0B] << 9)
                                 | ((uint32_t)ga_mapregs[0x0C] << 1);
                ga_w16(a, (uint16_t)((ga_mapregs[0x00] << 8) | ga_mapregs[0x01]));
                ga_prot_w++;
            } else if (v == 0x02) {
                const uint32_t a = ((uint32_t)ga_mapregs[0x07] << 17)
                                 | ((uint32_t)ga_mapregs[0x08] << 9)
                                 | ((uint32_t)ga_mapregs[0x09] << 1);
                const uint16_t d = ga_r16(a);
                ga_mapregs[0x00] = (uint8_t)(d >> 8);
                ga_mapregs[0x01] = (uint8_t)d;
                ga_prot_r++;
            }
            break;
        default:
            if (reg >= 0x10 && vecchio != v) ga_mapper_update();
            break;
    }
}

// il 68000 ci arriva da un indirizzo: il registro sta nei bit alti dispari
static inline void ga_mapper_w8_addr(uint32_t a, uint8_t v) { ga_mapper_w8((uint8_t)((a >> 1) & 0x1F), v); }
static inline uint8_t ga_mapper_r8_addr(uint32_t a) { return ga_mapper_r8((uint8_t)((a >> 1) & 0x1F)); }

// ============================================================ MCU i8751
// ⭐ Non e' un accessorio: programma la mappa, alza l'IRQ di quadro al 68000,
// scrive il latch del suono e fa la protezione. Il suo bus dati esterno vede
// SOLO i 32 registri del mappatore.
static mcs51_t ga_mcu;
static uint8_t *mcurom = 0;

static uint8_t ga_mcu_movx_r(uint16_t a) { return ga_mapper_r8((uint8_t)a); }
static void    ga_mcu_movx_w(uint16_t a, uint8_t v) { ga_mapper_w8((uint8_t)a, v); }
static uint8_t ga_mcu_port_r(int p) { return (p == 1) ? in_service : 0xFF; }
static void    ga_mcu_port_w(int p, uint8_t v)
{
    // ⚠️ `spin_68k_w` di MAME, con tanto di commento «this is probably a hack
    // but otherwise the 68k and i8751 end up fighting on 'goldnaxe' causing
    // hangs»: quando l'MCU scrive la porta 1, il 68000 si ferma per 20.000
    // cicli. Non e' eleganza, e' cio' che fa funzionare il gioco.
    (void)v;
    if (p == 1) ga_spin_68k = 20000;
}

// ============================================================ video: tavolozza
// ⭐ IDENTICA al System 16A (`shinobi.cpp`): cinque bit per canale su una rete
// di resistori (3.9K/2K/1K/1K:2/1K:4) piu' un sesto ramo da 470 ohm comandato
// dal bit 15, che fa SHADOW (pull-down) o HILIGHT (pull-up). E' la parte grossa
// del video che fra 16A e 16B non cambia, quindi si trascrive tale e quale.
static uint16_t *pal565 = 0, *pal565e = 0;
static uint8_t lvl_normal[32], lvl_shadow[32], lvl_hilight[32];
static bool ga_pal_dirty = true;

static void ga_init_levels(void)
{
    static const float w[5] = { 1.0f/3.9f, 1.0f/2.0f, 1.0f/1.0f, 2.0f/1.0f, 4.0f/1.0f };
    const float w470 = 1.0f / 0.47f;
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

static inline uint16_t ga_rgb565(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

static inline uint16_t ga_tw(const uint8_t *ram, uint32_t off)   // word big-endian
{
    return (uint16_t)(((uint16_t)ram[off] << 8) | ram[off + 1]);
}

// entry:  sBGR BBBB GGGG RRRR / x000 4321 4321 4321
static void ga_build_palette(void)
{
    if (!ga_pal_dirty) return;
    ga_pal_dirty = false;
    for (int i = 0; i < PALRAM_SIZE / 2; i++) {
        const uint32_t v = ga_tw(palram, i * 2);
        const uint8_t r = (uint8_t)(((v >> 12) & 0x01) | ((v << 1) & 0x1E));
        const uint8_t g = (uint8_t)(((v >> 13) & 0x01) | ((v >> 3) & 0x1E));
        const uint8_t b = (uint8_t)(((v >> 14) & 0x01) | ((v >> 7) & 0x1E));
        pal565[i]  = ga_rgb565(lvl_normal[r], lvl_normal[g], lvl_normal[b]);
        pal565e[i] = (v & 0x8000)
                   ? ga_rgb565(lvl_hilight[r], lvl_hilight[g], lvl_hilight[b])
                   : ga_rgb565(lvl_shadow[r],  lvl_shadow[g],  lvl_shadow[b]);
    }
}

// ============================================================ video: grafica
// ⚠️ **16.384 tile**, non 8.192 come sul 16A: le tre ROM sono da 128 KB l'una
// (0x20000/8 = 16.384 tile per piano) ed e' il motivo per cui il 16B ha i
// BANCHI — il codice del tile ha 13 bit e da solo non arriverebbe a meta'.
#define GA_NTILE   16384
#define GA_TILEPX_SIZE  ((size_t)GA_NTILE * 64)
static uint8_t *tilepx = 0;
static uint8_t *tile_blank = 0;      // 1 bit per tile: "interamente trasparente"

static void ga_expand_tiles(void)
{
    memset(tile_blank, 0, GA_NTILE / 8);
    for (uint32_t n = 0; n < GA_NTILE; n++) {
        uint8_t any = 0;
        for (int y = 0; y < 8; y++) {
            const uint32_t o = n * 8 + y;
            const uint8_t b0 = tilerom[0x00000 + o];
            const uint8_t b1 = tilerom[0x20000 + o];
            const uint8_t b2 = tilerom[0x40000 + o];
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

// ============================================================ video: tilemap 16B
// ⛔⛔ NIENTE di questo blocco si copia dal 16A di Shinobi: cambiano i registri,
// il formato del tile e il numero di pagine. Dalla documentazione di
// `segaic16.cpp`, blocco «System 16B-style tilemaps»:
//   textram[0xE80 + 2i]  selezione pagine (4 nibble da 4 bit -> **16 pagine**)
//   textram[0xE90 + 2i]  scroll Y   (bit 15 = column scroll acceso)
//   textram[0xE98 + 2i]  scroll X   (bit 15 = row scroll acceso)
//   textram[0xF16 + 0x40*which + 2*col]  scroll Y per colonne di 16 px
//   textram[0xF80 + 0x40*which + 2*riga] scroll X per righe di 8 px
//                                        (bit 15 = usa la tilemap ALTERNATA)
// con i = 0 FG, 1 BG, **2 e 3 le due tilemap ALTERNATE** (il 16A non le ha).
// Tile: `codice = d & 0x1FFF`, `colore = (d >> 6) & 0x7F`, `priorita' = bit 15`.
// ⭐ E lo scroll orizzontale e' **`(0xC0 - scroll) & 0x3FF`**: 0xC0 e non 0xC8,
// e SOTTRATTIVO. Mappa virtuale 2x2 pagine da 64x32 tile = **1024x512**.
static uint16_t *fb = 0;             // 320x224 RGB565
static uint8_t  *prio = 0;           // priorita' per pixel, come screen.priority()
static uint32_t  ga_ombre = 0;       // quante volte il gioco chiede un'OMBRA
static uint32_t  ga_spr_visti = 0, ga_spr_px = 0;   // sprite esaminati / pixel scritti
static uint32_t  ga_spr_dis = 0, ga_spr_pen[16];   // sprite disegnati / istogramma dei pen

// numero di tile dopo il banco: serve sia ai pixel sia alla mappa delle tile
// VUOTE, e le due cose devono usare lo STESSO indice o si salterebbe la tile
// sbagliata.
static inline uint32_t ga_tile_num(uint16_t d)
{
    uint32_t code = d & 0x1FFF;
    // ⚠️ il BANCO: senza, meta' della grafica punta al posto sbagliato
    code = (uint32_t)ga_tbank[(code / GA_BANKSIZE) & 7] * GA_BANKSIZE + (code % GA_BANKSIZE);
    return code % GA_NTILE;
}
static inline const uint8_t *ga_tile_px(uint16_t d)
{
    return tilepx + (size_t)ga_tile_num(d) * 64;
}

static void ga_draw_tilemap(int which, bool opaque, uint8_t pri0, uint8_t pri1)
{
    const uint16_t pg_n = ga_tw(textram, 0xE80 + 2 * which);
    const uint16_t ys_n = ga_tw(textram, 0xE90 + 2 * which);
    const uint16_t xs_n = ga_tw(textram, 0xE98 + 2 * which);
    const uint16_t pg_a = ga_tw(textram, 0xE80 + 2 * (which + 2));
    const uint16_t ys_a = ga_tw(textram, 0xE90 + 2 * (which + 2));
    const uint16_t xs_a = ga_tw(textram, 0xE98 + 2 * (which + 2));
    const bool colscroll = (ys_n & 0x8000) != 0;
    const bool rowscroll = (xs_n & 0x8000) != 0;

    for (int y = 0; y < GA_H; y++) {
        const uint16_t rs = ga_tw(textram, 0xF80 + 0x40 * which + 2 * (y / 8));
        const bool alt = (rs & 0x8000) != 0;
        const uint16_t pages = alt ? pg_a : pg_n;
        const uint16_t xs    = alt ? xs_a : (rowscroll ? rs : xs_n);
        const uint16_t ys_ba = alt ? ys_a : ys_n;
        const uint32_t sx = (uint32_t)((0xC0 - xs) & 0x3FF);

        for (int xblk = -8; xblk < GA_W; xblk += 16) {
            const uint16_t ys = colscroll
                ? ga_tw(textram, 0xF16 + 0x40 * which + 2 * (((xblk + 8) / 16) & 0x1F))
                : ys_ba;
            const uint32_t sy = (uint32_t)(ys & 0x1FF);
            const uint32_t vy = ((uint32_t)y + sy) & 0x1FF;

            // ⭐⭐⭐ A SEGMENTI, non per pixel. Dentro un segmento (<= 8 px,
            // perche' i confini di tile cadono su multipli di 8 in coordinate
            // VIRTUALI) pagina, tile, banco, tavolozza e priorita' NON cambiano
            // mai: si calcolano UNA volta e il ciclo interno tocca solo i pixel.
            // ⛔ Prima erano ricalcolati **per ogni pixel**: 71.680 volte per
            // tilemap invece di 9.184, cioe' **7,8x**. E' la stessa struttura di
            // `sh_draw_tilemap` in shinobi.cpp, che ha lo stesso identico video
            // System 16 e gira a 60 fps sulla stessa scheda
            // ([[feedback_ottimizzare_contando_accessi]] caso 1: il collo di
            // bottiglia e' la funzione piccola eseguita centomila volte).
            // ⚠️ L'immagine deve restare IDENTICA: verificato con le impronte
            // FNV di ogni quadro su 900 quadri.
            const uint32_t ty = (vy & 0xFF) >> 3;
            const int      py = (int)(vy & 7);
            const int      qy = (vy >= 256) ? 2 : 0;

            int x0 = xblk < 0 ? 0 : xblk;
            int x1 = xblk + 16; if (x1 > GA_W) x1 = GA_W;
            for (int x = x0; x < x1; ) {
                const uint32_t vx = ((uint32_t)x + sx) & 0x3FF;
                const int fx = (int)(vx & 7);
                int run = 8 - fx; if (x + run > x1) run = x1 - x;

                const int q = qy + ((vx >= 512) ? 1 : 0);
                const uint32_t page = (uint32_t)((pages >> (q * 4)) & 0x0F);
                const uint32_t tx   = (vx & 0x1FF) >> 3;
                const uint32_t idx  = page * (64 * 32) + ty * 64 + tx;
                const uint16_t d    = ga_tw(tileram, idx * 2);
                const uint8_t  pv   = ((d >> 15) & 1) ? pri1 : pri0;
                const uint16_t *pal = pal565 + (((d >> 6) & 0x7F) << 3);
                const uint32_t tn   = ga_tile_num(d);
                uint16_t *dst = fb   + (size_t)y * GA_W + x;

                // ⭐ Tile INTERAMENTE trasparente: nel primo piano non c'e'
                // niente da fare, nello sfondo opaco basta il colore 0 della sua
                // tavolozza. Salta la lettura dei pixel e — nel caso non opaco —
                // ogni scrittura verso `fb`. Stessa scorciatoia di
                // `sh_draw_tilemap`; la mappa `tile_blank` la riempie gia'
                // `ga_expand_tiles`, era solo inutilizzata qui.
                if ((tile_blank[tn >> 3] >> (tn & 7)) & 1) {
                    if (opaque) { const uint16_t c0 = pal[0];
                                  for (int k = 0; k < run; k++) dst[k] = c0; }
                    x += run;
                    continue;
                }

                const uint8_t *s = tilepx + (size_t)tn * 64 + py * 8 + fx;
                uint8_t *pdt = prio + (size_t)y * GA_W + x;

                for (int k = 0; k < run; k++) {
                    const uint8_t pen = s[k];
                    if (pen) { dst[k] = pal[pen]; pdt[k] |= pv; }
                    else if (opaque) dst[k] = pal[0];
                }
                x += run;
            }
        }
    }
}

// ============================================================ video: testo 16B
// Formato del 16B: `codice = d & 0x1FF`, `colore = (d >> 9) & 7`, priorita' bit
// 15. La mappa e' 64x28 tile e ha `scrolldx = -192`, cioe' **le colonne visibili
// partono dalla 24** (come Out Run e come Shinobi).
static void ga_draw_text(void)
{
    for (int ty = 0; ty < 28; ty++) {
        for (int tx = 24; tx < 64; tx++) {
            const uint16_t d = ga_tw(textram, (ty * 64 + tx) * 2);
            const uint32_t code = (uint32_t)(ga_tbank[0] * GA_BANKSIZE + (d & 0x1FF));
            if (tile_blank[(code % GA_NTILE) >> 3] & (1 << ((code % GA_NTILE) & 7))) continue;
            const uint8_t *src = tilepx + (size_t)(code % GA_NTILE) * 64;
            const uint16_t base = (uint16_t)(((d >> 9) & 7) << 3);
            const uint8_t p = (uint8_t)(((d >> 15) & 1) ? 0x08 : 0x04);
            const int x0 = (tx - 24) * 8, y0 = ty * 8;
            for (int py = 0; py < 8; py++) {
                const int yy = y0 + py;
                if (yy >= GA_H) break;
                for (int px = 0; px < 8; px++) {
                    const uint8_t pen = src[py * 8 + px];
                    if (!pen) continue;
                    const int xx = x0 + px;
                    if (xx < 0 || xx >= GA_W) continue;
                    const size_t o = (size_t)yy * GA_W + xx;
                    fb[o] = pal565[base | pen];
                    prio[o] |= p;
                }
            }
        }
    }
}

// ============================================================ video: sprite 16B
// ⛔ Chip DIVERSO da quello del 16A. Formato (sega16sp.cpp, «System 16B-style
// sprites»), otto word per sprite:
//   +0  bbbbbbbb tttttttt   ultima e prima scanline (meno uno)
//   +2  -------x xxxxxxxx   X (la posizione $BD e' la colonna 0 dello schermo)
//   +4  e------- --------   fine della lista
//       -h------ --------   sprite nascosto
//       -------f --------   specchiato in orizzontale
//       -------- pppppppp   PASSO fra una scanline e l'altra, CON SEGNO
//   +6  oooooooo oooooooo   offset dentro il banco
//   +8  ----bbbb --------   banco
//       -------- pp------   priorita' rispetto alle tilemap
//       -------- --cccccc   tavolozza
//   +A  ------vv vvv-----   zoom verticale     -------- ---hhhhh  zoom orizzontale
// ⭐ Quattro pixel per word, e **pen 0 e pen 15 non si disegnano** (ma la
// colonna avanza lo stesso: sono pixel SALTATI, non la fine di niente).
// ⛔⛔⛔ LA RIGA LA CHIUDE SOLO IL **QUARTO** PEN DELLA WORD, non un pen 15
// qualunque. In `sega16sp.cpp` i quattro pen si disegnano SEMPRE tutti e quattro
// e il controllo sta FUORI dal gruppo, sull'ultimo `pix` assegnato:
//     «// stop if the last pixel in the group was 0xf»  ->  if (pix == 15) break;
// Uscire dal gruppo al primo 15 e' cio' che rendeva gli sprite a ZERO pixel: il
// riempimento vale `000F` (letto in avanti: 0,0,0,F -> chiude davvero) ma i dati
// veri cominciano con word tipo `F000`/`F001`/`F199`, che HANNO un 15 in testa e
// non chiudono un bel niente. Rompendo li', ogni riga moriva sulla prima word.
// E' la stessa struttura "a righe con passo" di Out Run.
#define GA_SPR_XOFS  184             // set_local_origin(184, 0)

static void ga_draw_sprites(void)
{
    const uint32_t numbanks = SPRROM_SIZE / 0x20000;
    for (int s = 0; s < SPRRAM_SIZE / 16; s++) {
        const uint8_t *e = sprram + s * 16;
        const uint16_t d0 = ga_tw(e, 0), d1 = ga_tw(e, 2);
        const uint16_t d2 = ga_tw(e, 4), d3 = ga_tw(e, 6);
        const uint16_t d4 = ga_tw(e, 8), d5 = ga_tw(e, 10);
        ga_spr_visti++;
        if (d2 & 0x8000) break;                      // fine della lista
        const int bottom = d0 >> 8, top = d0 & 0xFF;
        if ((d2 & 0x4000) || top >= bottom) continue;  // nascosto o vuoto
        int xpos = d1 & 0x1FF;
        const int flip = d2 & 0x100;
        const int pitch = (int)(int8_t)(d2 & 0xFF);
        uint16_t addr = d3;
        const uint32_t bank = ((d4 >> 8) & 0x0F) % (numbanks ? numbanks : 1);
        const uint16_t colpri = (uint16_t)((d4 & 0xFF) << 4);
        const int vzoom = (d5 >> 5) & 0x1F, hzoom = d5 & 0x1F;
        ga_spr_dis++;
        const uint32_t sbase = 0x10000u * bank;      // in WORD
        // ⛔⛔ L'accumulatore dello zoom verticale e' `data[5]` STESSO, cioe' una
        // **word a 16 bit dentro la sprite RAM**, e MAME la azzera solo nei bit
        // alti: `data[5] &= 0x03ff`. Quindi (a) parte da `d5 & 0x03FF`, non da
        // zero, e (b) **TRABOCCA a 16 bit**. Averlo scritto come `uint32_t` che
        // parte da 0 faceva scattare il `+= pitch` in piu' sulle righe
        // sbagliate: l'indirizzo derivava e ogni riga cominciava sul
        // riempimento di FINE riga (pen 15), che chiude la riga subito.
        // Sintomo: **49.063 pen letti, tutti F, e zero pixel disegnati**.
        uint16_t vacc = (uint16_t)(d5 & 0x03FF);

        for (int y = top; y < bottom; y++) {
            addr = (uint16_t)(addr + pitch);
            vacc = (uint16_t)(vacc + ((uint16_t)vzoom << 10));
            if (vacc & 0x8000) { addr = (uint16_t)(addr + pitch); vacc &= (uint16_t)~0x8000; }
            if (y < 0 || y >= GA_H) continue;
            int xacc = 4 * hzoom;
            uint32_t p = flip ? (uint32_t)(addr + 1) : (uint32_t)(addr - 1);
            int x = xpos - GA_SPR_XOFS;
            int fine = 0;
            while (!fine && ((xpos - (x + GA_SPR_XOFS)) & 0x1FF) != 1) {
                uint16_t w;
                if (!flip) { p++; } else { p--; }
                const uint32_t wi = (sbase + (p & 0xFFFF)) * 2;
                w = (uint16_t)((sprrom[wi] << 8) | sprrom[wi + 1]);
                int pix = 0;                 /* ⛔ dev'essere VIVO dopo il gruppo:
                                                il terminatore e' il QUARTO pen */
                for (int k = 0; k < 4; k++) {
                    const int sh = flip ? (k * 4) : (12 - k * 4);
                    pix = (w >> sh) & 0x0F;
                    ga_spr_pen[pix]++;
                    xacc = (xacc & 0x3F) + hzoom;
                    if (xacc < 0x40) {
                        if (x >= 0 && x < GA_W && pix != 0 && pix != 15) {
                            const size_t o = (size_t)y * GA_W + x;
                            const int spri = (colpri >> 10) & 3;
                            ga_spr_px++;
                            if ((1 << spri) > prio[o]) {
                                // ⭐ colore al massimo = OMBRA su cio' che sta
                                // sotto. NON implementata (servirebbe tenere
                                // l'INDICE di tavolozza per pixel invece del
                                // colore gia' convertito, cioe' un secondo
                                // buffer): qui si CONTA quante volte capita,
                                // come si e' fatto su Shinobi, dove la misura
                                // ha detto ZERO pixel in 1.400 quadri. Se qui
                                // il contatore restasse a zero, non serve.
                                if ((colpri & 0x03F0) == 0x03F0) ga_ombre++;
                                else fb[o] = pal565[0x400 | ((colpri | pix) & 0x3FF)];
                            }
                        }
                        x++;
                    }
                }
                /* «stop if the last pixel in the group was 0xf» — FUORI dal
                   gruppo, sul quarto pen e su nessun altro. */
                if (pix == 15) fine = 1;
            }
        }
    }
}

// ============================================================ video: un quadro
// Ordine e priorita' da `segas16b_v.cpp::screen_update`, alla lettera:
//   sfondo OPACO (senza priorita') -> sfondo di nuovo, solo per le priorita'
//   (cat0 0x01, cat1 0x02) -> primo piano (0x02 / 0x04) -> testo (0x04 / 0x08)
//   -> sprite, disegnati se `(1 << priorita') > priorita' del pixel`.
static void ga_render(void)
{
    ga_pal_dirty = true;            // la tavolozza la riscrive il gioco di continuo
    ga_build_palette();
    memset(prio, 0, (size_t)GA_W * GA_H);
    ga_draw_tilemap(1, true,  0x01, 0x02);   // BACKGROUND, opaco
    ga_draw_tilemap(0, false, 0x02, 0x04);   // FOREGROUND
    ga_draw_text();
    ga_draw_sprites();
}

// ============================================================ un quadro
// ⭐ DUE CPU CHE SI PARLANO, quindi si avanzano a FETTE ALTERNATE. MAME per
// questo gioco alza il quanto a 6.000 Hz, cioe' **100 fette per quadro**: sotto
// quella grana il 68000 e l'MCU si scambiano i dati nell'ordine sbagliato.
#define GA_CIC_68K   166500      // 68000 a 10 MHz / 60,05 Hz
#define GA_CIC_MCU    11111      // 8751 a 8 MHz -> 666.667 cicli macchina/s / 60
// ⭐ Parametrizzabile da `-D` per poterla MISURARE offline con l'harness senza
// toccare il file: ogni ingresso in `m68k_execute` costa un prologo con
// `setjmp()` — 24 registri salvati su RISC-V con FPU
// ([[m68k_ottimizzazioni_cabinatone]] punto 3). Il numero di fette e' quindi una
// voce di COSTO, non solo di fedelta', e va scelto misurando le due cose.
// ⭐ 100 -> 10, MISURATO non dichiarato: l'harness ha confrontato l'impronta
// FNV di OGNI quadro su 900, e a 10 fette sono **900 su 900 identici** al
// comportamento a 100. Sotto (4 e 2) i quadri cominciano a sfasarsi nel tempo
// — nessuna immagine nuova, ma non c'e' motivo di scendere. E' il criterio
// dell'idle-skip di BATSUGUN ([[feedback_ottimizzare_contando_accessi]] caso 4).
// ⚠️ MAME alza il quanto a 6.000 Hz per questo gioco perche' 68000 e i8751 si
// scambiano dati: e' esattamente per questo che il numero si e' MISURATO invece
// di sceglierlo. A 10 fette la grana e' 600 Hz e basta ancora.
#ifndef GA_FETTE
#define GA_FETTE         10
#endif

// ⭐ Orologio iniettato dall'AMBIENTE (il guscio ci mette `esp_timer_get_time`,
// l'harness lo lascia a zero): serve a scomporre la voce CPU in **MCU** e
// **68000** senza duplicare questa funzione in un secondo posto. A 10 fette
// sono 20 letture di timer per quadro, cioe' niente.
// ⛔ La misura del cabinato ha dato CPU 25.516 us e NON so ancora di chi siano:
// il PC non lo dice (li' `setjmp` costa poco e il rapporto non cambia). Questo
// e' lo strumento che risponde, invece di indovinare.
static int64_t (*ga_orologio)(void) = 0;
static int64_t ga_t_mcu = 0, ga_t_68k = 0;

static void ga_run_frame(void)
{
    // ⭐ L'IRQ di quadro al 68000 NON viene dal video: viene dall'MCU, che lo
    // alza scrivendo nel registro 4 del mappatore perche' ha ricevuto INT0 dal
    // vblank. La catena e' vblank -> MCU -> mappatore -> 68000.
    mcs51_set_int0(&ga_mcu, 1);
    for (int f = 0; f < GA_FETTE; f++) {
        if (f == 1) mcs51_set_int0(&ga_mcu, 0);
        const int64_t ck0 = ga_orologio ? ga_orologio() : 0;
        mcs51_run(&ga_mcu, GA_CIC_MCU / GA_FETTE);
        if (ga_orologio) ga_t_mcu += ga_orologio() - ck0;

        if (ga_68k_da_resettare) { m68k_pulse_reset(); ga_68k_da_resettare = 0; }

        int n = GA_CIC_68K / GA_FETTE;
        if (ga_spin_68k) {                       // stallo imposto dall'MCU
            const uint32_t s = (ga_spin_68k < (uint32_t)n) ? ga_spin_68k : (uint32_t)n;
            ga_spin_68k -= s;
            n -= (int)s;
        }
        if (ga_68k_halt || n <= 0) continue;     // tenuto fermo dal registro 2

        const int64_t ck1 = ga_orologio ? ga_orologio() : 0;
        if (ga_irq_lvl) {
            // impulso lungo una fetta: e' l'`HOLD_LINE` di MAME, cioe' la linea
            // si abbassa da sola quando la CPU la serve
            m68k_set_irq(ga_irq_lvl);
            m68k_execute(n);
            m68k_set_irq(0);
            ga_irq_lvl = 0;
        } else {
            m68k_execute(n);
        }
        if (ga_orologio) ga_t_68k += ga_orologio() - ck1;
    }
}

// ============================================================================
// ⬆⬆⬆  FINE BLOCCO ESTRATTO DALL'HARNESS  ⬆⬆⬆
// ============================================================================

// ############################################################################
// #                                                                          #
// #   G U S C I O  —  tutto cio' che serve a far girare il gioco sul          #
// #   CABINATONE e NIENTE che l'harness debba compilare sul PC.               #
// #   Trascritto da `shinobi.cpp`, che e' l'altro System 16 del progetto e    #
// #   gira sul cabinato ([[feedback_porta_non_riprogettare]]).                #
// #                                                                          #
// ############################################################################


// ============================================================================
// SONORO — Z80 + YM2151 + uPD7759 (ROM board 171-5797)
//
// Catena, da `segas16b.cpp` (`sound_map`, `sound_portmap`, `system16b`):
//   Z80 @ 5 MHz   0000-7FFF ROM fissa (epr-12390, 32 KB)
//                 8000-DFFF FINESTRA BANCATA sui campioni (mpr-12384, 128 KB)
//                 E800      latch dal 68000 (`mapper->pread`)
//                 F800-FFFF RAM 2 KB
//   porte 00-3F   YM2151 @ 4 MHz (indirizzo su pari, dato su dispari)
//         40-7F   uPD7759: /MD, /RESET e il BANCO della finestra
//         80-BF   lettura = /BUSY nel bit 7 · scrittura = byte al uPD7759
//         C0-FF   latch dal 68000
//   IRQ           PBF del 315-5195 (il 68000 scrive il registro 3) — di LIVELLO
//   NMI           DRQ del uPD7759: «dammi il prossimo byte»
//
// ⭐ Il uPD7759 qui lavora in **modo SLAVE**: nel driver il chip NON ha una
// propria regione ROM (`UPD7759(config, m_upd7759);` senza `set_rom_tag`),
// quindi non legge niente da solo — e' il Z80 a leggere i campioni dalla
// finestra bancata e a imboccarglieli un byte per volta, uno per ogni DRQ.
// Per questo il banco lo comanda la stessa porta 0x40 che pilota /MD e /RESET.
// ============================================================================
// ⬇⬇⬇  INIZIO BLOCCO SONORO ESTRATTO DALL'HARNESS  ⬇⬇⬇

#define AUD_RATE       PCE_SAMPLERATE    // 32000, il clock dell'I2S/ES8311
#define YM_CLOCK       4000000           // MASTER_CLOCK_8MHz/2
#define SND_Z80_HZ     5000000           // MASTER_CLOCK_10MHz/2
#define UPD_CLOCK      640000            // upd7759.h: STANDARD_CLOCK
#define SNDRAM_SIZE    0x800             // F800-FFFF
#define AUD_CHUNK      64                // campioni per blocco (2 ms)
#define Z80_CYC_PER_SAMPLE_FP ((uint32_t)(((uint64_t)SND_Z80_HZ << 16) / AUD_RATE))
#define UPD_CLK_PER_SAMPLE_FP ((uint32_t)(((uint64_t)UPD_CLOCK  << 16) / AUD_RATE))

static uint8_t  *sndram   = 0;
static void     *ym       = 0;
static Z80       sndcpu;
static uint8_t   ym_addr  = 0;
static bool      audio_ok = false;       // I2S + YM2151 pronti
static volatile bool snd_pronto = false; // ROM caricate: il Z80 puo' partire
// ⚠️ i buffer del YM2151 sono a 32 BIT: in `ym2151.h` `SAMP` e' stream_sample_t
// (= INT32). Allocandoli a 16 bit il chip scrive il doppio dei byte e sfonda
// l'heap — lezione gia' pagata su ghouls e su shinobi.
static int32_t  *ym_l = 0, *ym_r = 0;
static int16_t  *aud_out = 0;
static volatile bool snd_nmi_pending = false;

// ⚙ SONDA del sonoro — solo nell'harness (`-DGA_SONDA`), zero costo nel
// firmware. Serve a scegliere i GUADAGNI MISURANDO i due picchi separatamente,
// invece di metterli a orecchio.
#ifdef GA_SONDA
static int32_t ga_pk_upd = 0, ga_pk_ym = 0;
#define GA_S_UPD(v) do { const int32_t a__ = (v) < 0 ? -(v) : (v); if (a__ > ga_pk_upd) ga_pk_upd = a__; } while (0)
#define GA_S_YM(v)  do { const int32_t a__ = (v) < 0 ? -(v) : (v); if (a__ > ga_pk_ym)  ga_pk_ym  = a__; } while (0)
#else
#define GA_S_UPD(v) ((void)0)
#define GA_S_YM(v)  ((void)0)
#endif

// --------------------------------------------------------------- uPD7759
// Trascritto da `src/devices/sound/upd7759.cpp` (MAME), ramo SLAVE.
enum {
    UPD_IDLE = 0, UPD_DROP_DRQ, UPD_START, UPD_FIRST_REQ, UPD_LAST_SAMPLE,
    UPD_DUMMY1, UPD_ADDR_MSB, UPD_ADDR_LSB, UPD_DUMMY2, UPD_BLOCK_HEADER,
    UPD_NIBBLE_COUNT, UPD_NIBBLE_MSN, UPD_NIBBLE_LSN
};

static const int16_t upd_step[16][16] = {
    { 0,  0,  1,  2,  3,   5,   7,  10,  0,   0,  -1,  -2,  -3,   -5,   -7,  -10 },
    { 0,  1,  2,  3,  4,   6,   8,  13,  0,  -1,  -2,  -3,  -4,   -6,   -8,  -13 },
    { 0,  1,  2,  4,  5,   7,  10,  15,  0,  -1,  -2,  -4,  -5,   -7,  -10,  -15 },
    { 0,  1,  3,  4,  6,   9,  13,  19,  0,  -1,  -3,  -4,  -6,   -9,  -13,  -19 },
    { 0,  2,  3,  5,  8,  11,  15,  23,  0,  -2,  -3,  -5,  -8,  -11,  -15,  -23 },
    { 0,  2,  4,  7, 10,  14,  19,  29,  0,  -2,  -4,  -7, -10,  -14,  -19,  -29 },
    { 0,  3,  5,  8, 12,  16,  22,  33,  0,  -3,  -5,  -8, -12,  -16,  -22,  -33 },
    { 1,  4,  7, 10, 15,  20,  29,  43, -1,  -4,  -7, -10, -15,  -20,  -29,  -43 },
    { 1,  4,  8, 13, 18,  25,  35,  53, -1,  -4,  -8, -13, -18,  -25,  -35,  -53 },
    { 1,  6, 10, 16, 22,  31,  43,  64, -1,  -6, -10, -16, -22,  -31,  -43,  -64 },
    { 2,  7, 12, 19, 27,  37,  51,  76, -2,  -7, -12, -19, -27,  -37,  -51,  -76 },
    { 2,  9, 16, 24, 34,  46,  64,  96, -2,  -9, -16, -24, -34,  -46,  -64,  -96 },
    { 3, 11, 19, 29, 41,  57,  79, 117, -3, -11, -19, -29, -41,  -57,  -79, -117 },
    { 4, 13, 24, 36, 50,  69,  96, 143, -4, -13, -24, -36, -50,  -69,  -96, -143 },
    { 4, 16, 29, 44, 62,  85, 118, 175, -4, -16, -29, -44, -62,  -85, -118, -175 },
    { 6, 20, 36, 54, 76, 104, 144, 214, -6, -20, -36, -54, -76, -104, -144, -214 },
};
static const int8_t upd_state_table[16] = { -1, -1, 0, 0, 1, 2, 2, 3, -1, -1, 0, 0, 1, 2, 2, 3 };

static int      upd_state = UPD_IDLE;
static int      upd_post_state = UPD_IDLE;
static int32_t  upd_clocks_left = 0, upd_post_clocks = 0;
static int      upd_nibbles_left = 0, upd_repeat_count = 0;
static uint8_t  upd_fifo_in = 0, upd_drq = 0, upd_md = 1, upd_reset = 1;
static uint8_t  upd_block_header = 0, upd_sample_rate = 0, upd_first_valid = 0;
static uint8_t  upd_req_sample = 0, upd_last_sample = 0;
static int      upd_adpcm_state = 0, upd_adpcm_data = 0;
static int      upd_sample = 0;
static bool     upd_attivo = false;      // il «timer» del chip sta girando
static uint32_t upd_bank = 0;            // finestra 8000-DFFF del Z80
static uint32_t upd_nmi_cnt = 0, upd_avvii = 0;   // misure per l'harness

static void upd_reset_chip(void)
{
    upd_state = UPD_IDLE; upd_post_state = UPD_IDLE;
    upd_clocks_left = 0;  upd_post_clocks = 0;
    upd_nibbles_left = 0; upd_repeat_count = 0;
    upd_block_header = 0; upd_sample_rate = 0; upd_first_valid = 0;
    upd_req_sample = 0;   upd_last_sample = 0;
    upd_adpcm_state = 0;  upd_adpcm_data = 0;  upd_sample = 0;
    upd_attivo = false;   upd_drq = 0;
}

static inline void upd_update_adpcm(int data)
{
    upd_sample += upd_step[upd_adpcm_state][data];
    upd_adpcm_state += upd_state_table[data];
    if (upd_adpcm_state < 0) upd_adpcm_state = 0;
    else if (upd_adpcm_state > 15) upd_adpcm_state = 15;
}

// `advance_state()` di MAME, con `m_mode` sempre SLAVE: i byte arrivano tutti
// dalla FIFO (cioe' dalla porta 0x80 scritta dal Z80), mai da una ROM del chip.
static void upd_advance_state(void)
{
    switch (upd_state) {
        case UPD_IDLE:
            upd_clocks_left = 4;
            break;
        case UPD_DROP_DRQ:
            upd_drq = 0;
            upd_clocks_left = upd_post_clocks;
            upd_state = upd_post_state;
            break;
        case UPD_START:
            upd_req_sample = 0x10;              // in slave e' sempre 0x10
            upd_clocks_left = 70;
            upd_state = UPD_FIRST_REQ;
            break;
        case UPD_FIRST_REQ:
            upd_drq = 1;
            upd_clocks_left = 44;
            upd_state = UPD_LAST_SAMPLE;
            break;
        case UPD_LAST_SAMPLE:
            upd_last_sample = upd_fifo_in;
            upd_drq = 1;
            upd_clocks_left = 28;
            upd_state = (upd_req_sample > upd_last_sample) ? UPD_IDLE : UPD_DUMMY1;
            break;
        case UPD_DUMMY1:
            upd_drq = 1;
            upd_clocks_left = 32;
            upd_state = UPD_ADDR_MSB;
            break;
        case UPD_ADDR_MSB:
            upd_drq = 1;
            upd_clocks_left = 44;
            upd_state = UPD_ADDR_LSB;
            break;
        case UPD_ADDR_LSB:
            upd_drq = 1;
            upd_clocks_left = 36;
            upd_state = UPD_DUMMY2;
            break;
        case UPD_DUMMY2:
            upd_first_valid = 0;
            upd_drq = 1;
            upd_clocks_left = 36;
            upd_state = UPD_BLOCK_HEADER;
            break;
        case UPD_BLOCK_HEADER:
            if (upd_repeat_count) upd_repeat_count--;
            upd_block_header = upd_fifo_in;
            upd_drq = 1;
            switch (upd_block_header & 0xC0) {
                case 0x00:                              // silenzio
                    upd_clocks_left = 1024 * ((upd_block_header & 0x3F) + 1);
                    upd_state = (upd_block_header == 0 && upd_first_valid) ? UPD_IDLE
                                                                          : UPD_BLOCK_HEADER;
                    upd_sample = 0;
                    upd_adpcm_state = 0;
                    break;
                case 0x40:                              // 256 nibble
                    upd_sample_rate = (uint8_t)((upd_block_header & 0x3F) + 1);
                    upd_nibbles_left = 256;
                    upd_clocks_left = 36;
                    upd_state = UPD_NIBBLE_MSN;
                    break;
                case 0x80:                              // n nibble
                    upd_sample_rate = (uint8_t)((upd_block_header & 0x3F) + 1);
                    upd_clocks_left = 36;
                    upd_state = UPD_NIBBLE_COUNT;
                    break;
                default:                                // 0xC0: ripeti
                    upd_repeat_count = (upd_block_header & 7) + 1;
                    upd_clocks_left = 36;
                    upd_state = UPD_BLOCK_HEADER;
                    break;
            }
            if (upd_block_header != 0) upd_first_valid = 1;
            break;
        case UPD_NIBBLE_COUNT:
            upd_nibbles_left = upd_fifo_in + 1;
            upd_drq = 1;
            upd_clocks_left = 36;
            upd_state = UPD_NIBBLE_MSN;
            break;
        case UPD_NIBBLE_MSN:
            upd_adpcm_data = upd_fifo_in;
            upd_update_adpcm(upd_adpcm_data >> 4);
            upd_drq = 1;
            upd_clocks_left = upd_sample_rate * 4;
            upd_state = (--upd_nibbles_left == 0) ? UPD_BLOCK_HEADER : UPD_NIBBLE_LSN;
            break;
        case UPD_NIBBLE_LSN:
            upd_update_adpcm(upd_adpcm_data & 15);
            upd_clocks_left = upd_sample_rate * 4;
            upd_state = (--upd_nibbles_left == 0) ? UPD_BLOCK_HEADER : UPD_NIBBLE_MSN;
            break;
        default: break;
    }

    if (upd_drq) {
        upd_post_state  = upd_state;
        upd_post_clocks = upd_clocks_left - 21;
        // ⚠️ MAME non lo protegge: con `sample_rate` 1..5 il residuo diventa
        // NEGATIVO e il suo timer riceverebbe un tempo negativo. Qui si tiene
        // almeno un ciclo, che e' l'unica lettura definita della stessa cosa.
        if (upd_post_clocks < 1) upd_post_clocks = 1;
        upd_state = UPD_DROP_DRQ;
        upd_clocks_left = 21;
    }
}

// Avanza il chip di `clk` cicli a 640 kHz. ⭐ Ogni fronte di salita del DRQ e'
// una richiesta di dato: sul cabinato diventa un NMI al Z80, che risponde
// scrivendo il byte successivo sulla porta 0x80.
static void upd_avanza(uint32_t clk)
{
    while (upd_attivo && clk) {
        if (upd_clocks_left > (int32_t)clk) { upd_clocks_left -= (int32_t)clk; return; }
        clk -= (uint32_t)upd_clocks_left;
        const int vecchio = upd_state;
        const uint8_t vecchio_drq = upd_drq;
        upd_advance_state();
        if (!vecchio_drq && upd_drq) { snd_nmi_pending = true; upd_nmi_cnt++; }
        if (upd_state == UPD_IDLE && vecchio == UPD_IDLE) { upd_attivo = false; return; }
    }
}

// porta 0x40: /MD (bit 7 negato), /RESET (bit 6) e il banco della finestra.
// ⚠️ L'ORDINE conta, ed e' quello del driver: prima /MD, poi /RESET — se le due
// linee scendessero insieme non dev'essere avviato nessun campione.
static void upd_control_w(uint8_t data)
{
    const uint8_t nuovo_md = (uint8_t)((~data >> 7) & 1);
    if (upd_state == UPD_IDLE && upd_reset) {
        if (upd_md && !nuovo_md) {           // 1 -> 0: entra in modo SLAVE e parte
            upd_state = UPD_START;
            upd_clocks_left = 1;
            upd_attivo = true;
            upd_avvii++;
        }
    }
    upd_md = nuovo_md;

    const uint8_t nuovo_reset = (uint8_t)((data >> 6) & 1);
    if (upd_reset && !nuovo_reset) upd_reset_chip();
    upd_reset = nuovo_reset;

    // banco della finestra 8000-DFFF, ROM board 171-5797:
    //   D4 = A17 · D3 = sceglie la ROM · D2/D1/D0 = A16/A15/A14
    uint32_t off = ((uint32_t)(data & 0x08) >> 3) * 0x40000;
    off += ((uint32_t)(data & 0x10) >> 4) * 0x20000;
    off += (uint32_t)(data & 0x07) * 0x4000;
    upd_bank = off % 0x80000;                // `bankoffs % size`, size = 0x90000-0x10000
}

// ------------------------------------------------------------- bus del Z80
static inline uint8_t snd_latch_read(void)
{
    // `pread()`: leggere il latch ABBASSA il PBF, cioe' toglie l'IRQ.
    ga_snd_irq = 0;
    sndcpu.IRequest = INT_NONE;
    return sound_latch;
}

static uint8_t ga_snd_rd(uint16_t a)
{
    if (a < 0x8000) return sndrom ? sndrom[a] : 0xFF;
    if (a < 0xE000) {                        // finestra bancata sui campioni
        const uint32_t o = upd_bank + (uint32_t)(a - 0x8000);
        // ⚠️ La regione "soundcpu" e' 0x90000 ma i campioni sono 0x20000: il
        // resto in MAME e' ZERO, non 0xFF. Qui e' lo stesso.
        return (pcmrom && o < PCMROM_SIZE) ? pcmrom[o] : 0x00;
    }
    if (a == 0xE800) return snd_latch_read();
    if (a >= 0xF800) return sndram[a - 0xF800];
    return 0xFF;                             // `map.unmap_value_high()`
}

static void ga_snd_wr(uint16_t a, uint8_t v)
{
    if (a >= 0xF800) sndram[a - 0xF800] = v;
}

static uint8_t ga_snd_in(uint16_t p)
{
    const uint8_t port = (uint8_t)p;
    if ((port & 0xC0) == 0x00) return (uint8_t)ym2151_read_status(ym);
    // ⭐ `busy_r()` torna /BUSY: bit 7 ALTO quando il chip e' FERMO.
    if ((port & 0xC0) == 0x80) return (uint8_t)((upd_state == UPD_IDLE) ? 0x80 : 0x00);
    if ((port & 0xC0) == 0xC0) return snd_latch_read();
    return 0xFF;
}

static void ga_snd_out(uint16_t p, uint8_t v)
{
    const uint8_t port = (uint8_t)p;
    if ((port & 0xC0) == 0x00) {                     // 00-3F: YM2151
        if (port & 1) ym2151_write_reg(ym, ym_addr, v);
        else          ym_addr = v;
        return;
    }
    if ((port & 0xC0) == 0x40) { upd_control_w(v); return; }
    if ((port & 0xC0) == 0x80) { upd_fifo_in = v;  return; }   // `port_w`
}

static const Z80Bus ga_snd_bus = { ga_snd_rd, ga_snd_wr, ga_snd_in, ga_snd_out, ga_snd_rd };

// ⭐⭐ I GUADAGNI SONO MISURATI, non messi a orecchio. `mk_gasnd.py` fa girare
// il ciclo sonoro VERO sul PC coi 93 comandi che il 68000 scrive davvero, e su
// 45 s di partita da':
//   picco del YM2151 da solo   **19.865**
//   picco del uPD7759 da solo  **654** (il suo accumulatore non e' limitato)
// Spazzolata di UPD_GAIN a parita' di tutto il resto (`GA_UPD_GAIN=n`):
//   12 -> picco 26.447 (-1,9 dBFS)   20 -> 31.015 (-0,5)   30 -> 32.767 e 19
//   campioni TOSATI   61 (il rapporto letterale di MAME) -> 2.895 tosati.
// ⭐ Scelti **UPD_GAIN 20** (la voce a 13.080 contro i 19.865 della musica: si
// sente forte senza coprirla) e **AUD_GAIN 2/3**, che porta il picco totale a
// **20.676 = -4,0 dBFS con ZERO campioni tosati**. Chi ritocca questi numeri
// rilanci l'harness, non vada a orecchio.
// I tre numeri si possono ridefinire da riga di comando (`-DUPD_GAIN=...`)
// per farne una SPAZZOLATA con l'harness sonoro, invece di sceglierli a mano.
#ifndef UPD_GAIN
#define UPD_GAIN      20
#endif
#ifndef AUD_GAIN_NUM
#define AUD_GAIN_NUM  2
#endif
#ifndef AUD_GAIN_DEN
#define AUD_GAIN_DEN  3
#endif

// L'audio si prende la sua RAM interna PRIMA del video
// ([[feedback_audio_muto_e_ram_interna]]): i buffer DMA dell'I2S e le tabelle
// del YM2151 sono gli unici senza ripiego in PSRAM, e un audio muto non da'
// nessun sintomo a schermo.
static void ga_audio_init(void)
{
    ym_l = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_INTERNAL);
    if (!ym_l) ym_l = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_SPIRAM);
    ym_r = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_INTERNAL);
    if (!ym_r) ym_r = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_SPIRAM);
    aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!aud_out) aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_SPIRAM);
    sndram = (uint8_t *)heap_caps_calloc(1, SNDRAM_SIZE, MALLOC_CAP_INTERNAL);
    if (!sndram) sndram = (uint8_t *)heap_caps_calloc(1, SNDRAM_SIZE, MALLOC_CAP_SPIRAM);
    if (!ym_l || !ym_r || !aud_out || !sndram) return;

    ym = ym2151_init(YM_CLOCK, AUD_RATE);
    if (!ym) return;
    ym2151_reset_chip(ym);

    audio_pce_begin();
    audio_ok = true;
}

// Chiamata quando le ROM sono in memoria: da qui il Z80 puo' partire.
static void ga_audio_start(void)
{
    if (!audio_ok || !sndrom) return;
    z80_bus_set(&ga_snd_bus);
    ResetZ80(&sndcpu);
    sndcpu.IRequest = INT_NONE;
    sndcpu.IAutoReset = 1;
    sndcpu.TrapBadOps = 0;
    upd_reset_chip();
    upd_md = 1; upd_reset = 1; upd_bank = 0;
    snd_pronto = true;
}

// Task audio sul CORE 0 (l'emulazione sta sul core 1). E' l'audio a dare il
// tempo al Z80: `audio_pce_write` blocca finche' il DMA non ha consumato.
// ⭐ Si avanza CAMPIONE PER CAMPIONE, non a blocchi: il uPD7759 chiede un byte
// ogni `sample_rate*4` cicli a 640 kHz — a fondo scala sono ~6 us — e un NMI
// servito in ritardo gli fa leggere il byte SBAGLIATO
// ([[feedback_chip_deve_avanzare_a_ogni_accesso]]).
static void ga_audio_task(void *arg)
{
    (void)arg;
    uint32_t acc_z80 = 0, acc_upd = 0;
    int32_t  upd_buf[AUD_CHUNK];
    for (;;) {
        if (!snd_pronto) {                     // ROM non ancora caricate
            memset(aud_out, 0, AUD_CHUNK * 2 * sizeof(int16_t));
            audio_pce_write(aud_out, AUD_CHUNK);
            continue;
        }
        for (int i = 0; i < AUD_CHUNK; i++) {
            acc_z80 += Z80_CYC_PER_SAMPLE_FP;
            const int cyc = (int)(acc_z80 >> 16);
            acc_z80 &= 0xFFFF;
            ExecZ80(&sndcpu, cyc);

            // ⛔ L'IRQ del latch e' di LIVELLO: si tiene alzato finche' il Z80
            // non LEGGE il latch, non si consuma servendolo
            // ([[feedback_irq_di_livello_non_si_scarta]]).
            if (ga_snd_irq) sndcpu.IRequest = INT_RST38;
            if ((sndcpu.IRequest != INT_NONE) && (sndcpu.IFF & IFF_1))
                IntZ80(&sndcpu, INT_RST38);
            // il DRQ del uPD7759 e' invece un NMI, che non si maschera
            if (snd_nmi_pending) { snd_nmi_pending = false; IntZ80(&sndcpu, INT_NMI); }

            acc_upd += UPD_CLK_PER_SAMPLE_FP;
            const uint32_t clk = acc_upd >> 16;
            acc_upd &= 0xFFFF;
            upd_avanza(clk);
            upd_buf[i] = upd_sample;
            GA_S_UPD(upd_sample);
        }

        SAMP *bufs[2] = { (SAMP *)ym_l, (SAMP *)ym_r };
        ym2151_update_one(ym, bufs, AUD_CHUNK);

        for (int i = 0; i < AUD_CHUNK; i++) {
            GA_S_YM(ym_l[i]);
            const int voce = upd_buf[i] * UPD_GAIN;
            int l = (ym_l[i] + voce) * AUD_GAIN_NUM / AUD_GAIN_DEN;
            int r = (ym_r[i] + voce) * AUD_GAIN_NUM / AUD_GAIN_DEN;
            if (l >  32767) l =  32767; if (l < -32768) l = -32768;
            if (r >  32767) r =  32767; if (r < -32768) r = -32768;
            aud_out[i * 2]     = (int16_t)l;
            aud_out[i * 2 + 1] = (int16_t)r;
        }
        audio_pce_write(aud_out, AUD_CHUNK);
    }
}
// ⬆⬆⬆  FINE BLOCCO SONORO ESTRATTO DALL'HARNESS  ⬆⬆⬆

// ============================================================ geometria d'uscita
// ⛔ NON copiata dal gioco accanto: presa da `segas16b.cpp`
//   m_screen->set_raw(MASTER_CLOCK_25MHz/4, 400, 0, 320, 262, 0, 224);
// cioe' **320x224 visibili**, identico al System 16A — quindi le stesse due
// scale di Shinobi valgono anche qui, e non per analogia ma perche' e' lo
// stesso identico segnale video ([[feedback_costante_del_primo_caso]]).
// Il tubo e' 4:3 e i pixel NON sono quadri: 320/224 = 1,43 contro 1,33, quindi
// servono DUE fattori diversi -> 780/320 = 39/16 e 588/224 = 42/16, e
// 780/588 = 1,3265 riempie i 4:3 del pannello.
#define GA_GW   780
#define GA_GH   588
#define GA_OX   ((LCD_H_RES - GA_GW) / 2)     // 122
#define GA_OY   ((LCD_V_RES - GA_GH) / 2)     // 6
#define GA_FRAME_US  16667

#define M68K_JUMP_SIZE  (0x10000 * sizeof(void *))
#define M68K_CYC_SIZE   (5 * 0x10000)
static void *m68k_jump = 0, *m68k_cyc = 0;

// ============================================================ misuratore
// ⭐⭐⭐ STRUMENTO PERMANENTE, non un flash diagnostico usa-e-getta: e' la forma
// che [[feedback_fps_a_passo_fisso_sono_ciechi]] PRESCRIVE e che
// [[feedback_una_modifica_per_flash]] indica come **primo** passo davanti a «e'
// lento», prima di qualunque cura. Messo una volta, si legge, si spegne.
// ⛔ Un contatore di fps DA SOLO non direbbe niente: il ciclo e' a passo fisso,
// quindi segna 60 finche' non e' gia' rotto. Quello che conta e' la
// RIPARTIZIONE del lavoro e il PICCO.
// Per spegnerlo: GA_PROF 0 (costo zero, verificato confrontando le globali).
// ⏸ SPENTO il 2026-08-21: il gioco e' CHIUSO e le tre righe di testo stavano
// sopra l'immagine. Si riaccende mettendo 1 quando si torna alle prestazioni.
#define GA_PROF 0
// ⚙ Spia degli ingressi: prende il posto della riga 3 (TILERAM/IRAM) e si
// aggiorna a OGNI QUADRO. Serviva a capire su quale bit arrivasse il tasto X
// del pad; la magia ora accetta X **o** Y, quindi la domanda e' chiusa per
// questo gioco. Resta qui perche' se un tasto X/Y non risponde su un ALTRO
// gioco del CABINATONE la risposta e' la stessa ([[feedback_tasto_esiste_ma_non_arriva]]).
// Vale solo con GA_PROF acceso.
#define GA_SPIA_TASTI 0
#if GA_PROF
static uint32_t ga_pf_n = 0;
static int64_t  ga_pf_cpu = 0, ga_pf_ren = 0, ga_pf_sca = 0, ga_pf_tot = 0;
static int64_t  ga_pf_att = 0;      /* attesa RESIDUA del PPA */
static int64_t  ga_pf_picco = 0, ga_pf_t_ultimo = 0;
static char     ga_pf_r1[42] = "", ga_pf_r2[42] = "", ga_pf_r3[42] = "";
static bool     ga_fb_interno = false;
static bool     ga_tileram_interna = false;
#endif

static uint16_t *gamebuf  = 0;
static size_t    ga_fb_sz = 0, ga_gb_sz = 0;
static void     *ga_panel_fb = 0;
#if GA_HAS_PPA
static ppa_client_handle_t ga_ppa = NULL;
static bool ga_ppa_ok = false;
// ⭐⭐⭐ PPA ASINCRONO: il core NON deve stare fermo ad aspettare che l'hardware
// scali 320x224 -> 780x588. L'emulazione del quadro SUCCESSIVO non tocca `fb`,
// quindi puo' girare mentre il PPA lo legge — e **non serve un secondo
// framebuffer**, che in RAM interna non ci starebbe (140 KB x 2).
// ⚠️ Si attiva SOLO nel percorso «diretto» (il PPA scrive nel framebuffer del
// pannello). Nell'altro il blit legge `gamebuf` mentre il PPA ci scriverebbe:
// li' si resta bloccanti, che e' il comportamento di sempre.
// Prezzo, dichiarato: **un quadro di latenza in piu'** fra input e schermo.
static SemaphoreHandle_t ga_ppa_sem = NULL;
static bool ga_ppa_async = false;
static bool ga_ppa_in_volo = false;

static bool ga_ppa_fatto(ppa_client_handle_t c, ppa_event_data_t *e, void *ud)
{
    (void)c; (void)e;
    BaseType_t sveglia = pdFALSE;
    xSemaphoreGiveFromISR((SemaphoreHandle_t)ud, &sveglia);
    return sveglia == pdTRUE;
}
#endif
static bool ga_ppa_direct = false;

// ============================================================ bus per Musashi
// ⭐ Trascritte ALLA LETTERA dalle `m68k_read/write_memory_*` dell'harness, che
// e' il codice provato: stessa asimmetria compresa — le letture/scritture a
// 16 e 32 bit fuori da ogni regione vanno al MAPPATORE, quelle a 8 bit no.
// ⚠️ Su `m68k_bus.cpp` gli accessi a 16/32 bit arrivano gia' con l'indirizzo
// forzato PARI; quelli a 8 bit no, ed e' giusto cosi'
// ([[feedback_68000_indirizzo_dispari_corrompe_heap]]).
static inline int ga_fuori(uint32_t a) { uint32_t o; return ga_which(a, &o) < 0; }

static unsigned int ga_bus_r8(unsigned int a)
{
    const uint16_t w = ga_r16(a & ~1u);
    return (a & 1) ? (w & 0xFF) : (w >> 8);
}
static unsigned int ga_bus_r16(unsigned int a)
{
    if (ga_fuori(a)) return (unsigned int)(0xFF00 | ga_mapper_r8_addr(a));
    return ga_r16(a & ~1u);
}
static unsigned int ga_bus_r32(unsigned int a)
{
    return ((uint32_t)ga_r16(a & ~1u) << 16) | ga_r16((a & ~1u) + 2);
}
static void ga_bus_w8(unsigned int a, unsigned int v)
{
    // ⭐ Il mappatore risponde sui byte DISPARI di tutto lo spazio non
    // rivendicato: e' cosi' che il 68000 scrive il latch del suono e
    // riprogramma la mappa.
    if (ga_fuori(a)) { if (a & 1) ga_mapper_w8_addr(a, (uint8_t)v); return; }
    const uint16_t old = ga_r16(a & ~1u);
    ga_w16(a & ~1u, (a & 1) ? (uint16_t)((old & 0xFF00) | (v & 0xFF))
                            : (uint16_t)((old & 0x00FF) | ((v & 0xFF) << 8)));
}
static void ga_bus_w16(unsigned int a, unsigned int v)
{
    if (ga_fuori(a)) { ga_mapper_w8_addr(a, (uint8_t)v); return; }
    ga_w16(a & ~1u, (uint16_t)v);
}
static void ga_bus_w32(unsigned int a, unsigned int v)
{
    ga_bus_w16(a, v >> 16); ga_bus_w16(a + 2, v);
}

// int_ack a nullptr = AUTOVETTORIALE, che e' cio' che usa il System 16 (e cio'
// con cui gira l'harness). La linea la abbassa gia' `ga_run_frame` da sola.
static const M68kBus GA_BUS = {
    ga_bus_r8, ga_bus_r16, ga_bus_r32, ga_bus_w8, ga_bus_w16, ga_bus_w32, nullptr
};

// ============================================================ barra volume
// ⚠️ Dentro `fb`, alla risoluzione nativa, come ULTIMA cosa del quadro: cosi'
// passa dal PPA insieme al gioco e non puo' lampeggiare
// ([[feedback_vol_bar_no_flicker]]). Stesse misure e stessi colori di tutti gli
// altri giochi ARCADE: si copia il MECCANISMO, non solo i numeri
// ([[feedback_porta_non_riprogettare]]).
static void ga_draw_vol_bar(void)
{
    if (!bt_vol_mode()) return;
    const int BW = 240, BH = 9, BX = (GA_W - BW) / 2, BY = 4;
    const int vfill = BW * bt_vol_pct() / 100;
    for (int y = 0; y < BH; y++) {
        uint16_t *row = fb + (size_t)(BY + y) * GA_W + BX;
        for (int x = 0; x < BW; x++) {
            const bool bordo = (y < 1 || y >= BH - 1 || x < 1 || x >= BW - 1);
            row[x] = bordo ? 0xFFFF : (x < vfill ? 0x07E0 : 0x2104);
        }
    }
}

#if GA_PROF
// Testo 8x8 DENTRO `fb`, come la barra del volume: cosi' passa dal PPA insieme
// al gioco e non puo' lampeggiare ([[feedback_vol_bar_no_flicker]]). Scriverlo
// dopo la scala, sul framebuffer del pannello, lo farebbe sparire a ogni blit.
static void ga_text_fb(int x, int y, const char *s, uint16_t fg)
{
    for (int ci = 0; s[ci]; ci++) {
        char ch = s[ci];
        if (ch < 0x20 || ch > 0x7E) ch = 0x20;
        const uint8_t *g = FONT8X8[ch - 0x20];
        for (int row = 0; row < 8; row++) {
            const int yy = y + row;
            if (yy < 0 || yy >= GA_H) continue;
            const uint8_t bits = g[row];
            for (int col = 0; col < 8; col++) {
                if (!(bits & (1 << col))) continue;
                const int xx = x + ci * 8 + col;
                if (xx < 0 || xx >= GA_W) continue;
                fb[(size_t)yy * GA_W + xx] = fg;
            }
        }
    }
}

// ⚠️ Niente `%f`: su questa build la stringa esce VUOTA e l'overlay non compare
// affatto ([[esp32_arduino_no_float_printf]]). I decimi si fanno a mano.
// ⭐⭐⭐ SPIA DEGLI INGRESSI (riga 3, per ora al posto di TILERAM/IRAM).
// «La magia non parte»: la catena e' `X del pad -> il C6 la riconosce nel suo
// formato HID -> bit 0x04 del byte flags -> bt_btn_x() -> BUTTON3`. Statico non
// si chiude: il pezzo che decide sta nel firmware dell'ALTRO chip e dipende da
// COME quel pad numera i pulsanti ([[feedback_tasto_esiste_ma_non_arriva]]
// corollario 2). Quindi si MISURA, e si misura dove l'occhio passa gia'
// ([[feedback_dire_subito_cosa_fare]]).
// ⚠️ Va aggiornata a OGNI QUADRO, non una volta al secondo: una pressione dura
// meno di un secondo e la riga la mancherebbe. Per questo `VISTI` tiene l'OR di
// tutto cio' che e' arrivato da quando il gioco e' partito: anche un tocco
// rapido resta scritto.
#if GA_SPIA_TASTI
static uint8_t ga_visti_b = 0, ga_visti_f = 0;
#endif

static void ga_draw_prof(void)
{
#if GA_SPIA_TASTI
    {   const uint8_t rb = bt_raw_buttons(), rf = bt_raw_flags();
        ga_visti_b |= rb; ga_visti_f |= rf;
        snprintf(ga_pf_r3, sizeof(ga_pf_r3), "TASTI B%02X F%02X   VISTI B%02X F%02X",
                 rb, rf, ga_visti_b, ga_visti_f);
    }
#endif
    for (int y = 0; y < 27; y++)
        memset(fb + (size_t)y * GA_W, 0, GA_W * 2);
    ga_text_fb(2,  1, ga_pf_r1, 0xFFE0);   // giallo
    ga_text_fb(2, 10, ga_pf_r2, 0x07FF);   // ciano
    ga_text_fb(2, 19, ga_pf_r3, 0xFFFF);   // bianco
}
#endif

// ============================================================ scala + blit
static void ga_scale(void)
{
#if GA_HAS_PPA
    if (ga_ppa_ok) {
        esp_cache_msync(fb, ga_fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};
        op.in.buffer          = fb;
        op.in.pic_w           = GA_W; op.in.pic_h   = GA_H;
        op.in.block_w         = GA_W; op.in.block_h = GA_H;
        op.in.block_offset_x  = 0;    op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool diretto = (ga_panel_fb != 0);
        op.out.buffer         = diretto ? ga_panel_fb : gamebuf;
        op.out.buffer_size    = diretto ? (size_t)LCD_H_RES * LCD_V_RES * 2 : ga_gb_sz;
        op.out.pic_w          = diretto ? LCD_H_RES : GA_GW;
        op.out.pic_h          = diretto ? LCD_V_RES : GA_GH;
        op.out.block_offset_x = diretto ? GA_OX : 0;
        op.out.block_offset_y = diretto ? GA_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = PPA_SRM_ROTATION_ANGLE_0;   // ROT0: niente da girare
        op.scale_x            = (float)GA_GW / (float)GA_W; // 2,4375 = 39/16
        op.scale_y            = (float)GA_GH / (float)GA_H; // 2,625  = 42/16
        // asincrono solo nel percorso diretto (vedi la nota su `ga_ppa_async`)
        const bool asinc = (ga_ppa_async && diretto);
        op.mode               = asinc ? PPA_TRANS_MODE_NON_BLOCKING : PPA_TRANS_MODE_BLOCKING;
        op.user_data          = ga_ppa_sem;
        if (ppa_do_scale_rotate_mirror(ga_ppa, &op) == ESP_OK) {
            ga_ppa_direct = diretto;
            ga_ppa_in_volo = asinc;
            return;
        }
        ga_ppa_ok = false;
    }
#endif
    // ⚠️ Ripiego software: le DUE scale devono restare quelle di sopra, o il
    // giorno in cui il PPA fallisce l'immagine cambia forma e nessuno capisce
    // perche' ([[feedback_costante_del_primo_caso]], caso Raiden).
    ga_ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)GA_W << 16) / GA_GW;
    const uint32_t ystep = ((uint32_t)GA_H << 16) / GA_GH;
    for (int y = 0; y < GA_GH; y++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)y * ystep) >> 16) * GA_W;
        uint16_t *dst = gamebuf + (size_t)y * GA_GW;
        uint32_t ux = 0;
        for (int x = 0; x < GA_GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

// ⭐ Aspetta che il PPA abbia finito di LEGGERE `fb`. Va chiamata PRIMA di
// `ga_render()`, che e' chi lo riscrive: fra l'avvio e questa attesa ci sta
// l'emulazione del quadro successivo, che `fb` non lo tocca.
static void ga_scale_attendi(void)
{
#if GA_HAS_PPA
    if (ga_ppa_in_volo) {
        // ⚠️ Timeout, non attesa infinita: se un giorno la callback non
        // arrivasse, il gioco deve rallentare, non piantarsi.
        xSemaphoreTake(ga_ppa_sem, pdMS_TO_TICKS(100));
        ga_ppa_in_volo = false;
    }
#endif
}

static void ga_flush(void)
{
    if (ga_ppa_direct) return;
    esp_cache_msync(gamebuf, ga_gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(GA_OX, GA_OY, GA_OX + GA_GW, GA_OY + GA_GH, gamebuf);
}

// ============================================================ testo / errori
static void ga_text_direct(int x, int y, const char *s, uint16_t fg, int SC)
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

static void ga_fatal(const char *msg)
{
    lcd.clear_fb_black();
    ga_text_direct(60, 200, TR("GOLDEN AXE - ERRORE", "GOLDEN AXE - ERROR"), 0xF800, 4);
    ga_text_direct(60, 280, msg, 0xFFFF, 2);
    ga_text_direct(60, 340, TR("Lanciare romconv_goldnaxe.py e copiare", "Run romconv_goldnaxe.py and copy"), 0x8C51, 2);
    ga_text_direct(60, 370, TR("la cartella goldnaxe in /goldnaxe/ sulla SD.", "the goldnaxe folder to /goldnaxe/ on the SD."), 0x8C51, 2);
    ga_text_direct(60, 430, TR("FIRE = torna al menu", "FIRE = back to menu"), 0xFFE0, 2);
    uint8_t prec = bt_get_buttons();
    for (;;) {
        const uint8_t b = bt_get_buttons(), e = b & ~prec; prec = b;
        if (e & (B_FIRE | B_START)) break;
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    esp_restart();
}

// ============================================================ caricamento
// I sei file li produce `romconv_goldnaxe.py` (14 CRC32 su 14 verificati
// contro `ROM_START(goldnaxe)`), in `DA COPIARE SU SD/goldnaxe/`.
static bool ga_load(char *err, size_t errlen)
{
    if (!sd_mount_ready()) { snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED")); return false; }

    prg = (uint8_t *)heap_caps_malloc(PRG_SIZE, MALLOC_CAP_SPIRAM);
    if (!prg) { snprintf(err, errlen, TR("PSRAM ESAURITA (main)", "PSRAM FULL (main)")); return false; }
    if (sd_read_exact("/sdcard/goldnaxe/main.bin", prg, PRG_SIZE) != PRG_SIZE) {
        snprintf(err, errlen, TR("MANCA/ERRATO /goldnaxe/main.bin", "MISSING/BAD /goldnaxe/main.bin")); return false;
    }

    // ⚠️ L'MCU non e' un accessorio: e' LUI che programma la mappa di memoria
    // del 68000. Senza `mcu.bin` il gioco non ha una mappa e non parte — quindi
    // qui si FALLISCE, al contrario del `mcu.bin` di Shinobi (che era solo la
    // voce campionata e si poteva perdere).
    mcurom = (uint8_t *)heap_caps_calloc(1, 4096, MALLOC_CAP_INTERNAL);
    if (!mcurom) mcurom = (uint8_t *)heap_caps_calloc(1, 4096, MALLOC_CAP_SPIRAM);
    if (!mcurom) { snprintf(err, errlen, TR("RAM ESAURITA (mcu)", "RAM FULL (mcu)")); return false; }
    if (sd_read_exact("/sdcard/goldnaxe/mcu.bin", mcurom, 4096) != 4096) {
        snprintf(err, errlen, TR("MANCA/ERRATO /goldnaxe/mcu.bin", "MISSING/BAD /goldnaxe/mcu.bin")); return false;
    }

    tilerom = (uint8_t *)heap_caps_malloc(TILEROM_SIZE, MALLOC_CAP_SPIRAM);
    if (!tilerom) { snprintf(err, errlen, TR("PSRAM ESAURITA (tiles)", "PSRAM FULL (tiles)")); return false; }
    if (sd_read_exact("/sdcard/goldnaxe/tiles.bin", tilerom, TILEROM_SIZE) != TILEROM_SIZE) {
        snprintf(err, errlen, TR("MANCA/ERRATO /goldnaxe/tiles.bin", "MISSING/BAD /goldnaxe/tiles.bin")); return false;
    }
    tilepx = (uint8_t *)heap_caps_malloc(GA_TILEPX_SIZE, MALLOC_CAP_SPIRAM);
    tile_blank = (uint8_t *)heap_caps_calloc(1, GA_NTILE / 8, MALLOC_CAP_INTERNAL);
    if (!tilepx || !tile_blank) { snprintf(err, errlen, TR("RAM ESAURITA (tile espanse)", "RAM FULL (expanded tiles)")); return false; }
    ga_expand_tiles();
    heap_caps_free(tilerom); tilerom = 0;      // i tre piani grezzi non servono piu'

    sprrom = (uint8_t *)heap_caps_malloc(SPRROM_SIZE, MALLOC_CAP_SPIRAM);
    if (!sprrom) { snprintf(err, errlen, TR("PSRAM ESAURITA (sprites)", "PSRAM FULL (sprites)")); return false; }
    if (sd_read_exact("/sdcard/goldnaxe/sprites.bin", sprrom, SPRROM_SIZE) != SPRROM_SIZE) {
        snprintf(err, errlen, TR("MANCA/ERRATO /goldnaxe/sprites.bin", "MISSING/BAD /goldnaxe/sprites.bin")); return false;
    }

    // Z80 sonoro (32 KB) e campioni uPD7759 (128 KB). ⚠️ Se mancano NON si
    // interrompe niente: il gioco resta muto ma giocabile, al contrario di
    // `mcu.bin` che e' fatale. Se ne accorge `ga_audio_start`, che senza
    // `sndrom` non avvia nemmeno il Z80.
    sndrom = (uint8_t *)heap_caps_calloc(1, SNDROM_SIZE, MALLOC_CAP_SPIRAM);
    pcmrom = (uint8_t *)heap_caps_calloc(1, PCMROM_SIZE, MALLOC_CAP_SPIRAM);
    if (sndrom && sd_read_exact("/sdcard/goldnaxe/snd.bin", sndrom, SNDROM_SIZE) != SNDROM_SIZE) {
        heap_caps_free(sndrom); sndrom = 0;
    }
    if (pcmrom && sd_read_exact("/sdcard/goldnaxe/pcm.bin", pcmrom, PCMROM_SIZE) != PCMROM_SIZE) {
        heap_caps_free(pcmrom); pcmrom = 0;
    }
    return true;
}

// ============================================================ RAM emulata
// ⭐ IL CONTO DELLA RAM INTERNA, fatto PRIMA di flashare
// ([[feedback_audio_muto_e_ram_interna]]). Heap interno vero del P4ergo ~300 KB:
//   tileram 64 + workram 16 + palram 4 + textram 4 + sprram 2   =  90 KB
//   pal565 4 + pal565e 4 + tile_blank 2 + mcurom 4              =  14 KB
//                                                        totale = 104 KB
// ne restano ~196, e `fb` ne vuole 140: ci sta, con ~56 KB di margine — quanto
// basta ai ~33 KB che chiedera' l'audio (tabelle YM2151 + DMA dell'I2S).
// ⛔⛔ QUANDO ARRIVERA' L'AUDIO va inizializzato **PRIMA** dei buffer video,
// come in `shinobi.cpp`: chi alloca per ultimo resta a secco e l'audio muto non
// da' nessun sintomo. Il controllo qui sotto (`fb_sz + 48 KB`) fa degradare `fb`
// in PSRAM da solo se quel giorno non ci sta piu'.
// `prio` (70 KB) sta in PSRAM apposta: lo si tocca solo sui pixel opachi e
// sempre scorrendo la riga, quindi la cache lavora bene
// ([[feedback_ottimizzare_contando_accessi]]).
// ⭐⭐⭐ L'ORDINE E' LA CURA. Il criterio non e' «quanti KB tengo da parte», e'
// **chi DEVE stare in interna, in ordine di ACCESSI**
// ([[feedback_stack_task_prenotato_per_primo]] + [[feedback_ottimizzare_contando_accessi]]):
// | | accessi/quadro | KB | accessi per KB |
// |---|---|---|---|
// | `pal565`+`pal565e` | ~200.000 | 8 | **25.000** |
// | `textram`/`sprram`/`palram` | ~20.000 | 10 | 2.000 |
// | **`fb`** | ~200.000 scritture | 140 | **1.429** |
// | `workram` | ~15.000 | 16 | 938 |
// | `tileram` | **9.184** | 64 | **144** |
// ⛔ `fb` e' il piu' caldo in assoluto e veniva allocato **per ULTIMO**, cioe'
// raccoglieva gli avanzi — e finiva in PSRAM per tre referti di fila, pagata
// due volte (REN 25-28 cicli/pixel, SCA 19,4 cicli/byte).
// ⭐ E chi deve cedergli il posto e' `tileram`: 64 KB letti appena 9.184 volte
// per quadro **da quando il renderer e' a segmenti** — prima erano 71.680, ed e'
// per questo che il conto e' cambiato insieme al renderer.
// ⚠️ Percio' `tileram` ha il ripiego in PSRAM e NON e' piu' un errore fatale.
static bool ga_alloc(char *err, size_t errlen)
{
    if (!textram) textram = (uint8_t *)heap_caps_calloc(1, TEXTRAM_SIZE, MALLOC_CAP_INTERNAL);
    if (!sprram)  sprram  = (uint8_t *)heap_caps_calloc(1, SPRRAM_SIZE,  MALLOC_CAP_INTERNAL);
    if (!palram)  palram  = (uint8_t *)heap_caps_calloc(1, PALRAM_SIZE,  MALLOC_CAP_INTERNAL);
    if (!workram) workram = (uint8_t *)heap_caps_calloc(1, WORKRAM_SIZE, MALLOC_CAP_INTERNAL);
    if (!pal565)  pal565  = (uint16_t *)heap_caps_calloc(PALRAM_SIZE / 2, 2, MALLOC_CAP_INTERNAL);
    if (!pal565e) pal565e = (uint16_t *)heap_caps_calloc(PALRAM_SIZE / 2, 2, MALLOC_CAP_INTERNAL);
    // per ultima, e con ripiego: e' la meno calda del gruppo
    if (!tileram) tileram = (uint8_t *)heap_caps_calloc(1, TILERAM_SIZE, MALLOC_CAP_INTERNAL);
#if GA_PROF
    // ⚠️ Il flag lo sa gia' chi alloca: e' vero solo se il PRIMO tentativo,
    //    quello in RAM interna, e' andato a buon fine. Niente `esp_ptr_internal`
    //    (vorrebbe un header in piu' per un dato che abbiamo gia').
    ga_tileram_interna = (tileram != 0);
#endif
    if (!tileram) tileram = (uint8_t *)heap_caps_calloc(1, TILERAM_SIZE, MALLOC_CAP_SPIRAM);
    if (!tileram || !textram || !sprram || !palram || !workram || !pal565 || !pal565e) {
        snprintf(err, errlen, TR("RAM INTERNA ESAURITA", "INTERNAL RAM FULL")); return false;
    }
    if (!m68k_jump) m68k_jump = heap_caps_calloc(1, M68K_JUMP_SIZE, MALLOC_CAP_SPIRAM);
    if (!m68k_cyc)  m68k_cyc  = heap_caps_calloc(1, M68K_CYC_SIZE,  MALLOC_CAP_SPIRAM);
    if (!m68k_jump || !m68k_cyc) { snprintf(err, errlen, TR("PSRAM ESAURITA (tabelle 68000)", "PSRAM FULL (68000 tables)")); return false; }
    return true;
}

// ============================================================ ingressi
// INPUT_PORTS_START(system16b_generic), TUTTO ATTIVO BASSO:
//   SERVICE b0 COIN1, b1 COIN2, b2 TEST, b3 SERVICE1, b4 START1, b5 START2
//   P1      b0 BUTTON3, b1 BUTTON1, b2 BUTTON2,
//           b4 GIU', b5 SU, b6 DESTRA, b7 SINISTRA
// ⭐ Stessa disposizione del System 16A, quindi **la stessa mappa gia' provata
// sul cabinato con Shinobi**: FIRE = BUTTON1, il 2o pulsante = BUTTON2, il tasto
// X del pad = BUTTON3. Non e' una scelta di gusto: e' l'unica mappa di questo
// progetto per un pannello System 16 a tre pulsanti, ed e' gia' nelle dita
// dell'utente ([[feedback_porta_non_riprogettare]]).
// ⚠️ Su Golden Axe i tre pulsanti sono ATTACCO / SALTO / MAGIA, ma **quale sia
// quale non e' stato verificato alla fonte**: MAME non li nomina e la ricerca in
// rete non ha dato una fonte primaria. Se sul cabinato risultassero scambiati si
// riordinano qui, in tre righe.
static void ga_read_inputs(void)
{
    const uint8_t b = bt_get_buttons();
    uint8_t sv = 0xFF, p1 = 0xFF;
    if (b & B_LEFT)  p1 &= (uint8_t)~0x80;
    if (b & B_RIGHT) p1 &= (uint8_t)~0x40;
    if (b & B_UP)    p1 &= (uint8_t)~0x20;
    if (b & B_DOWN)  p1 &= (uint8_t)~0x10;
    if (b & B_FIRE)  p1 &= (uint8_t)~0x02;        // BUTTON1
    if (b & B_EXTRA) p1 &= (uint8_t)~0x04;        // BUTTON2
    // ⭐ BUTTON3 = LA MAGIA (il lancio della pozione). Verificato guardando
    // l'immagine nell'harness, non dedotto dal driver: premendo SOLO il bit 0 di
    // P1 il personaggio alza la spada, il contatore MAGIC dell'HUD si svuota e
    // partono le colonne di fuoco; senza, non succede niente.
    // ⚠️ Si accetta X **oppure** Y. Non e' un ripiego a caso: nel firmware del C6
    // il ramo Xbox porta scritto «Y ⚠️ DA CONFERMARE» accanto al bit, ed e' il
    // solo punto non verificato di tutta la catena. Se quel pad numera i tasti
    // come l'HID generico (A=1, B=2, **niente su 4**, X=8, Y=16), la X del pad
    // accende il bit che il ponte chiama Y: cosi' la magia parte comunque.
    // ⛔ NON si aggiunge L1/R1: quelli accendono ANCHE il fuoco, e la magia
    // partirebbe insieme all'attacco ([[feedback_tasto_esiste_ma_non_arriva]]
    // corollario 1: due tasti fisici in un bit solo non si usano per distinguere).
    // In Golden Axe nessun altro comando usa X o Y, quindi il doppio non toglie
    // niente a nessuno. La riga 3 dell'overlay dice quale dei due e' arrivato.
    if (bt_btn_x() || bt_btn_y()) p1 &= (uint8_t)~0x01;   // BUTTON3 = magia
    if (b & B_COIN)  sv &= (uint8_t)~0x01;
    if (b & B_START) sv &= (uint8_t)~0x10;
    in_service = sv; in_p1 = p1; in_p2 = 0xFF;
}

// ============================================================ task
static void ga_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };

    #define GA_ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    ga_fb_sz = GA_ALIGN_UP((size_t)GA_W * GA_H * 2, 128);
    ga_gb_sz = GA_ALIGN_UP((size_t)GA_GW * GA_GH * 2, 128);

    lcd.clear_fb_black();
    // scritta di caricamento unica per tutti i giochi ARCADE, centrata
    ga_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                   TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    // ⛔⛔⛔ L'AUDIO PRIMA DEL VIDEO, e prima ancora di `fb`. I buffer DMA
    // dell'I2S, le tabelle del YM2151 e lo stack del task sonoro sono gli unici
    // che NON hanno un ripiego in PSRAM: chi si serve per ultimo resta a secco e
    // l'unico sintomo e' il silenzio ([[feedback_audio_muto_e_ram_interna]],
    // [[feedback_stack_task_prenotato_per_primo]]). Il task nasce SUBITO, cosi'
    // il suo stack esce da un heap ancora intero; finche' le ROM non sono in
    // memoria manda silenzio, e l'I2S gli fa da metronomo.
    // ⚠️ PREZZO DICHIARATO: sono ~35 KB di RAM interna in meno per `fb`, che
    // potrebbe tornare in PSRAM. Sul 5° referto quel passaggio valeva il 10%
    // del totale, quindi al massimo si tratta di qualche fps — e comunque
    // l'audio muto non si recupera, un framebuffer lento si'.
    ga_audio_init();
    if (audio_ok &&
        xTaskCreatePinnedToCore(ga_audio_task, "ga_audio", 8192, nullptr, 5, nullptr, 0) != pdPASS) {
        // ⚠️ Una create fallita in silenzio accuserebbe il gioco al posto della
        // memoria ([[feedback_stack_task_prenotato_per_primo]]).
        audio_ok = false;
    }

    // ⭐⭐⭐ `fb` SI PRENOTA PER PRIMO, prima di ogni altra cosa in RAM interna.
    // E' il buffer piu' caldo del gioco (~200.000 scritture per quadro) e finora
    // era l'ULTIMO a servirsi: per tre referti di fila e' finito in PSRAM, e lo
    // si pagava due volte — a scriverlo (REN 25-28 cicli/pixel) e a riversarlo
    // (SCA 19,4 cicli/byte), gli stessi due numeri per byte del caso POPEYE.
    // ⛔ Niente soglia: `heap_caps_aligned_alloc` fallisce da sola e pulita se il
    // blocco contiguo non c'e' (l'heap interno del P4 e' spezzato in due,
    // [[esp32p4_arduino_98pct_dram_false]]), e allora si cade in PSRAM.
    // ⛔⛔ QUANDO ARRIVERA' L'AUDIO va inizializzato PRIMA ANCORA di questa riga:
    // il suo stack e i buffer DMA sono gli unici che NON hanno un ripiego in
    // PSRAM, quindi vengono prima di tutti ([[feedback_audio_muto_e_ram_interna]],
    // [[feedback_stack_task_prenotato_per_primo]]).
    fb = (uint16_t *)heap_caps_aligned_alloc(128, ga_fb_sz, MALLOC_CAP_INTERNAL);
#if GA_PROF
    ga_fb_interno = (fb != 0);
#endif
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, ga_fb_sz, MALLOC_CAP_SPIRAM);

    if (!ga_alloc(err, sizeof(err))) ga_fatal(err);
    if (!ga_load(err, sizeof(err)))  ga_fatal(err);

    // ROM sonore in memoria: da qui il Z80 puo' partire. ⚠️ Se `snd.bin` manca
    // il gioco resta muto ma gira lo stesso (a differenza di `mcu.bin`).
    ga_audio_start();

    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, ga_gb_sz, MALLOC_CAP_SPIRAM);
    prio    = (uint8_t *)heap_caps_malloc((size_t)GA_W * GA_H, MALLOC_CAP_SPIRAM);
    if (!fb || !gamebuf || !prio) esp_restart();
    memset(fb, 0, ga_fb_sz); memset(gamebuf, 0, ga_gb_sz);

    ga_init_levels();
    ga_pal_dirty = true;

#if GA_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ga_ppa_ok = (ppa_register_client(&pc, &ga_ppa) == ESP_OK);
    ga_panel_fb = lcd.get_frame_buffer();
    // ⭐ La callback di fine trasferimento: se non si riesce a registrarla, o se
    //   manca il semaforo, si resta BLOCCANTI — cioe' esattamente com'era prima.
    //   Un'ottimizzazione che non puo' attivarsi non deve poter rompere niente.
    if (ga_ppa_ok) {
        ga_ppa_sem = xSemaphoreCreateBinary();
        ppa_event_callbacks_t cbs = {};
        cbs.on_trans_done = ga_ppa_fatto;
        ga_ppa_async = (ga_ppa_sem != NULL) &&
                       (ppa_client_register_event_callbacks(ga_ppa, &cbs) == ESP_OK);
    }
#endif

    // ⭐ L'ORDINE E' OBBLIGATORIO: il mappatore va azzerato e l'MCU deve avere
    // le sue callback PRIMA che il 68000 faccia il suo primo fetch — e' l'MCU a
    // scrivere la mappa, e senza mappa il reset legge i vettori dal nulla.
    ga_mapper_reset();
    mcs51_reset(&ga_mcu, mcurom, 4096);
    ga_mcu.movx_r = ga_mcu_movx_r; ga_mcu.movx_w = ga_mcu_movx_w;
    ga_mcu.port_r = ga_mcu_port_r; ga_mcu.port_w = ga_mcu_port_w;

    // ⚠️ `m68k_set_tables()` PRIMA di `m68k_init()`: e' init che costruisce la
    // tabella dei salti, e senza puntatori validi scriverebbe a indirizzo 0.
    m68k_bus_set(&GA_BUS);
    m68k_set_tables(m68k_jump, m68k_cyc);
    m68k_init();
    m68k_set_cpu_type(M68K_CPU_TYPE_68000);
    m68k_pulse_reset();

#if GA_PROF
    // l'orologio lo mette l'AMBIENTE: il blocco emulazione resta compilabile
    // anche sul PC, dove `ga_orologio` resta nullo e non costa niente
    ga_orologio = esp_timer_get_time;
#endif

    bt_input_begin();
    lcd.clear_fb_black();

    uint32_t fcount = 0;
    int64_t  start_premuto_da = 0;

    for (;;) {
        const int64_t t0 = esp_timer_get_time();

        // ⭐⭐⭐ L'ORDINE E' LA CURA: l'emulazione gira MENTRE il PPA sta ancora
        // scalando il quadro precedente. `ga_run_frame()` tocca sprram, tileram,
        // work RAM e palette — mai `fb` — quindi le due cose non si pestano, e
        // non serve un secondo framebuffer. L'attesa residua si paga solo se il
        // PPA e' piu' lento dell'emulazione.
        ga_read_inputs();
        ga_run_frame();
#if GA_PROF
        const int64_t t1 = esp_timer_get_time();
#endif
        ga_scale_attendi();     // da qui in poi `fb` e' di nuovo mio
#if GA_PROF
        // ⭐ L'attesa RESIDUA e' la misura che dice se la sovrapposizione ha
        //   funzionato: se scende a zero, il PPA finisce prima dell'emulazione.
        const int64_t ta = esp_timer_get_time();
#endif
        ga_render();
#if GA_PROF
        const int64_t t2 = esp_timer_get_time();
        ga_draw_prof();         // dentro fb, come la barra del volume
#endif
        ga_draw_vol_bar();      // sopra a tutto, ultima cosa dentro fb
        ga_scale();             // avvia il PPA e NON aspetta
        ga_flush();             // (solo nel ripiego non-diretto, ed e' sincrono)

#if GA_PROF
        // ⚠️ TUTTE le misure PRIMA dell'attesa di pacing: dopo, il totale e'
        // sempre FRAME_US e non dice niente.
        const int64_t t3 = esp_timer_get_time();
        // SCA = avvio del PPA + attesa RESIDUA di quello precedente. Se la
        // sovrapposizione rende, il secondo addendo tende a zero.
        ga_pf_cpu += t1 - t0; ga_pf_ren += t2 - ta; ga_pf_sca += (ta - t1) + (t3 - t2);
        ga_pf_att += ta - t1;
        const int64_t lavoro = t3 - t0;
        ga_pf_tot += lavoro;
        if (lavoro > ga_pf_picco) ga_pf_picco = lavoro;
        ga_pf_n++;
        if (t3 - ga_pf_t_ultimo >= 1000000) {
            const uint32_t n = ga_pf_n ? ga_pf_n : 1;
            // fps VERI: quadri contati su un secondo di orologio, non il nominale
            const uint32_t fps10 = (uint32_t)((int64_t)n * 10000000 / (t3 - ga_pf_t_ultimo));
            // ⭐ IL numero che decide: lavoro medio / FRAME_US. 60% = largo,
            //    95% = al limite, oltre 100 = quadri persi.
            const uint32_t car = (uint32_t)(ga_pf_tot * 100 / ((int64_t)n * GA_FRAME_US));
            // ⭐ `FB INT/PSR` sta nella PRIMA riga, non nella terza: e' il dato
            //   che decide la mossa successiva, e in tre referti la terza riga
            //   non e' mai arrivata. Il posto di un dato importante e' dove
            //   l'utente guarda gia' ([[feedback_dire_subito_cosa_fare]]).
            snprintf(ga_pf_r1, sizeof(ga_pf_r1), "FPS %lu.%lu CAR %lu%% PICCO %lu.%lu FB %s",
                     (unsigned long)(fps10 / 10), (unsigned long)(fps10 % 10),
                     (unsigned long)car,
                     (unsigned long)(ga_pf_picco / 1000), (unsigned long)((ga_pf_picco % 1000) / 100),
                     ga_fb_interno ? "INT" : "PSR");
            // ⭐ CPU scomposta in MCU e 68000: senza, «CPU 25.516 us» non dice
            //   di CHI sia il tempo, e la cura sarebbe un'ipotesi.
            snprintf(ga_pf_r2, sizeof(ga_pf_r2), "MCU %lu 68K %lu REN %lu SCA %lu ATT %lu",
                     (unsigned long)(ga_t_mcu / n), (unsigned long)(ga_t_68k / n),
                     (unsigned long)(ga_pf_ren / n), (unsigned long)(ga_pf_sca / n),
                     (unsigned long)(ga_pf_att / n));
            // ⚠️ Il blocco CONTIGUO massimo, non il totale sparso: e' quello che
            //   decide se `fb` entra in interna.
            // ⚠️ Con GA_SPIA_TASTI acceso questa riga viene riscritta dalla spia a
            //   ogni quadro: le due cose si contendono la riga 3, ed e' voluto.
            snprintf(ga_pf_r3, sizeof(ga_pf_r3), "TILERAM %s IRAM %luK MAX %luK",
                     ga_tileram_interna ? "INT" : "PSR",
                     (unsigned long)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                     (unsigned long)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
            ga_t_mcu = ga_t_68k = 0;
            ga_pf_n = 0; ga_pf_cpu = ga_pf_ren = ga_pf_sca = ga_pf_tot = ga_pf_att = 0;
            ga_pf_picco = 0; ga_pf_t_ultimo = t3;
        }
#endif

        fcount++;

        // USCITA: START TENUTO 3 SECONDI (START e' anche un pulsante del gioco)
        if (bt_get_buttons() & B_START) {
            if (!start_premuto_da) start_premuto_da = esp_timer_get_time();
            else if (esp_timer_get_time() - start_premuto_da >= 3000000) break;
        } else start_premuto_da = 0;

        const int64_t scadenza = t0 + GA_FRAME_US;
        int64_t resta = scadenza - esp_timer_get_time();
        if (resta > 2000) vTaskDelay(pdMS_TO_TICKS((resta - 1000) / 1000));
        while (esp_timer_get_time() < scadenza) { /* rifinitura */ }
        if ((fcount & 63) == 0) vTaskDelay(1);      // respiro per il watchdog
    }

    lcd.clear_fb_black();
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

void goldnaxe_start(void)
{
    // ⚠️ 16 KB di stack come gli altri 68000 del progetto, e l'esito della
    // create si CONTROLLA: senza, un fallimento diventa uno schermo fermo che
    // accusa il gioco ([[feedback_stack_task_prenotato_per_primo]]).
    if (xTaskCreatePinnedToCore(ga_task, "goldnaxe", 16384, nullptr, 5, nullptr, 1) != pdPASS) {
        lcd.clear_fb_black();
        ga_text_direct(60, 260, TR("GOLDEN AXE: TASK NON CREATO", "GOLDEN AXE: TASK NOT CREATED"), 0xF800, 3);
        char m[80];
        snprintf(m, sizeof(m), TR("RAM INTERNA LIBERA %u KB", "FREE INTERNAL RAM %u KB"),
                 (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
        ga_text_direct(60, 320, m, 0xFFFF, 2);
        vTaskDelay(pdMS_TO_TICKS(3000));
        esp_restart();
    }
}

// ============================================================================
// ⚠️ Il core MCS-51 e' un `.c` in una SOTTOCARTELLA, e l'IDE Arduino compila
// SOLO i `.cpp` di RADICE: se non lo si include qui dentro, in link mancano
// tutti i suoi simboli. Stessa scelta gia' fatta da `brubber.cpp` con
// `cpus/m6502/fake6502.c`. Sta in fondo perche' le dichiarazioni sono
// nell'header in testa al file.
// ============================================================================
#include "cpus/mcs51/mcs51.c"

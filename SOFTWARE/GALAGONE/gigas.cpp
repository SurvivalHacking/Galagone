// ============================================================================
// gigas.cpp — GIGAS (Sega / Nihon System 1986) sul CABINATONE, set «gigasb».
//
// ⭐⭐ L'EMULAZIONE e' la trascrizione di quella che gira su SPINNERINO PLUS
// (`BACKUP SPINNERINO PLUS\SPINNERINO\machines\gigas\`) — bus del Z80, doppia
// mappa degli opcode, blitter dei tile e degli sprite
// ([[feedback_porta_non_riprogettare]]). Ma **quattro cose sono state rifatte
// dalla FONTE**, e tre di esse erano difetti veri di quel porting.
//
// L'hardware, letto in `src/mame/misc/freekick.cpp` (master, scaricato e
// letto — non un riassunto, [[feedback_verify_against_source_not_copy]]):
//
//   void base_state::base(machine_config &config) {
//       Z80(config, m_maincpu, XTAL(12'000'000) / 4);                // 3 MHz
//       m_maincpu->set_periodic_int(FUNC(base_state::irq0_line_hold),
//                                   attotime::from_hz(120));
//       m_outlatch->q_out_cb<4>().set(FUNC(base_state::nmi_enable_w));
//       screen.set_raw(XTAL(12'000'000)/2, 768/2, 0, 512/2, 263, 0+16, 224+16);
//       PALETTE(config, m_palette, palette_device::RGB_444_PROMS, "proms", 0x200);
//       SN76489A(config, "sn1", XTAL(12'000'000) / 4) ... "sn2" "sn3" "sn4"
//   }
//   void gigas_state::gigas(machine_config &config) {
//       base(config);
//       m_maincpu->set_addrmap(AS_OPCODES, &gigas_state::decrypted_opcodes_map);
//       m_outlatch->q_out_cb<0>().set(FUNC(gigas_state::flip_screen_set)).invert();
//   }
//   GAME( 1986, gigasb, gigas, gigas, gigas, gigas_state, init_gigasb, ROT270, ...)
//
// ============================================================================
// ⛔⛔⛔ LE QUATTRO DIFFERENZE DAL PORTING SORGENTE, E PERCHE'
// ============================================================================
// 1) **IL DSW1 ERA SBAGLIATO, E SI PORTAVA DIETRO DUE TOPPE.**
//    SPINNERINO restituisce `0xFF` con il commento «bit 6=1 Upright, bit 7=1
//    Flip OFF». E' l'OPPOSTO di quello che dice il driver:
//        PORT_DIPNAME( 0x40, 0x00, DEF_STR( Cabinet ) )   0x00 = Upright
//        PORT_DIPNAME( 0x80, 0x00, DEF_STR( Flip_Screen ) ) 0x00 = Off
//    cioe' `0xFF` significa **COCKTAIL + FLIP ACCESO**: il gioco si ribaltava
//    da solo, e per rimetterlo dritto quel porting fa un **flip 180 gradi
//    software** dentro `render_row` (con tanto di commento «il driver hardware
//    non supporta il doppio flip»). Due errori che si annullano.
//    ✅ Qui il default di fabbrica e' calcolato dai `PORT_DIPNAME`:
//       lives 0x01 | bonus 0x06 | difficolta' 0x18 | continue 0x20 = **0x3F**,
//       con i bit 6 e 7 a ZERO. Il flip software **non c'e' piu'**.
//    ⚠️ Il flip resta implementato perche' e' hardware vero (lo comanda il bit
//       0 dell'outlatch, INVERTITO): se un giorno il DSW lo accende, si vede.
//
// 2) **L'IRQ A 120 Hz E' `irq0_line_hold`**, cioe' la linea si TIENE alzata
//    finche' non viene servita. Il sorgente chiama `IntZ80` e basta, quindi a
//    interrupt mascherati l'IRQ **si butta via**. Non da' un blocco: da' musica
//    e temporizzazioni piu' lente del dovuto ([[feedback_irq_di_livello_non_si_scarta]]).
//
// 3) **IL PASSO DEGLI SN76489A.** Il sorgente usa `sn_inc = 11`, che a 24 kHz
//    corrisponde a un clock di 4,224 MHz: non e' il clock di questo gioco. I
//    quattro chip stanno a **12 MHz / 4 = 3,000 MHz**, e il conto viene esatto:
//        passo = clock * 65536 / (16 * 32000) = **384000** in virgola fissa 16.16
//    Scritto come FORMULA e non come numero, cosi' resta giusto se un giorno
//    cambia il sample rate ([[feedback_costante_del_primo_caso]]).
//    ⚠️ Nel sorgente c'e' anche scritto che «gigas/gigas2/ladybug/mrdo hanno lo
//    stesso offset latente 32k-vs-24k»: era noto e non era stato corretto.
//
// 4) **GLI SPRITE NON HANNO PIU' IL `- 16` "EMPIRICO".** Il sorgente scrive
//    `sp.y = 240 - b2 - 16` spiegandolo come compensazione del clamp del
//    paddle. Non e' quello: MAME disegna a `240 - ypos` in un quadro le cui
//    righe VISIBILI partono dalla 16 (`set_raw(..., 263, 0+16, 224+16)`),
//    quindi in un framebuffer alto 224 che parte dalla riga 16 la formula e'
//    `224 - ypos`. Stesso numero, ragione diversa — e la ragione conta, perche'
//    e' la stessa dei tile (`+2` righe di tile) e vale anche per 1943 e Black
//    Tiger su questa console.
//
// ⭐ E una cosa TOLTA: la **maschera di BUTTON1 per 90 quadri** all'avvio. Su
//    SPINNERINO serviva perche' il pulsante FIRE e' il tasto dell'EC11, che
//    flottava e si leggeva premuto al boot -> il gioco entrava nella schermata
//    di collaudo. Qui i pulsanti arrivano dall'MCP23017 con i pull-up accesi e
//    a riposo leggono 1: la toppa curerebbe un difetto che questa console non
//    ha, e nasconderebbe il primo pulsante incollato ([[feedback_confronta_col_gemello_sano]]:
//    le compensazioni scritte per convivere con un guasto diventano loro il
//    guasto appena il guasto sparisce).
//    ⚠️ Se al primo flash comparisse la schermata di collaudo con le scritte
//    dei DIP, la causa e' quella: un tasto letto BASSO all'accensione.
//
// ⭐ E i dati stanno tutti sulla SD: vedi `gig_carica_sd()`.
// ============================================================================
// ⚡⚡ L'IDE compila a -Os e qui dentro passano l'interprete del Z80 (50.000
// cicli per quadro) e due blitter per pixel che riscrivono 256x224 punti a ogni
// quadro ([[m68k_ottimizzazioni_cabinatone]] punto 2).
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
  #define GIG_HAS_PPA 1
#else
  #define GIG_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "font8x8.h"
#include "audio_pce.h"
#include "ec11_mcp.h"
#include "sd_rom.h"
#include "gigas.h"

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
// `screen.set_raw(12MHz/2, 768/2, 0, 512/2, 263, 0+16, 224+16)` cioe'
// **256x224 visibili**, con le righe 0..15 di blanking, dentro una tilemap
// 32x32 tile da 8x8 (256x256). Il tubo sta girato: **ROT270**.
//
// ⭐⭐ IL BUFFER RESTA ORIZZONTALE e a girarlo ci pensa il PANNELLO
// motorizzato. Al PPA serve solo la SCALA. E' la stessa identica situazione di
// ARKANOID (256x224, quadro nativo orizzontale, pannello girato): le due scale
// sono le sue, e ci si arriva dallo stesso conto — perche' il giocatore veda un
// 3:4 esatto con 224 campioni in larghezza e 256 in altezza servono scale
// multiple di 1/16 con `(224a)/(256b) = 3/4`, e l'unica coppia che sta nel
// pannello e' a = 42, b = 49 -> **588 x 784**.
//
// ⛔⛔ MA LA ROTAZIONE DEL PPA E' **0**, NON 180 COME ARKANOID. La
// corrispondenza fra il ROT di MAME e il PPA e' gia' MISURATA su questa
// console, e i due Arkanoid stanno dalla parte opposta di questo gioco:
//     MAME ROT270 -> PPA 0     (BATSUGUN, RAIDEN, 1943, ARKANOID 2)
//     MAME ROT90  -> PPA 180   (MAZINGER Z, ARKANOID)
// Gigas e' **ROT270** -> **PPA 0**. E' esattamente la trappola
// [[feedback_costante_del_primo_caso]] (corollario Raiden): partendo dal guscio
// di un gioco vicino ci si porta dietro il suo verso.
#define GIG_W    256             // il quadro nativo, ORIZZONTALE
#define GIG_H    224
#define GIG_ROWS  28             // 28 strisce da 8 righe
#define GIG_COLS  32             // 32 colonne di caratteri

// Le righe 0..15 del quadro sono blanking: il primo tile row visibile e' il 2.
#define GIG_VBLANK_TILE_OFFSET 2

#define GIG_PANNELLO_GIRATO 1
#if GIG_PANNELLO_GIRATO
  #define GIG_ROT_PPA PPA_SRM_ROTATION_ANGLE_0
  #define GW    784                     // 256 x 3,0625 (49/16) — asse X del gioco
  #define GH    588                     // 224 x 2,625  (42/16) — asse Y del gioco
#else
  #define GIG_ROT_PPA PPA_SRM_ROTATION_ANGLE_0
  #define GW    768                     // 256 x 3,0
  #define GH    448                     // 224 x 2,0
#endif
#define GIG_OX ((LCD_H_RES - GW) / 2)   // 120
#define GIG_OY ((LCD_V_RES - GH) / 2)   // 6

#define FRAME_US 16667                  // 60 Hz, come tutti gli altri giochi

// ---------------------------------------------------------------- tempi
// Z80 a 12 MHz/4 = 3 MHz. Il quadro vero e' 384x263 = 100.992 cicli di pixel a
// 6 MHz, cioe' 59,41 Hz; qui il passo e' 60 Hz come per ogni altro gioco di
// questa console, quindi alla CPU si danno i cicli di UN SESSANTESIMO di
// secondo. Lo scarto e' lo 0,99%, lo stesso di tutti gli altri.
#define GIG_CYCLES_PER_FRAME 50000
// Righe visibili su totali: 224 su 263. Il NMI di vblank scatta li'.
#define GIG_CYCLES_VISIBILI  (GIG_CYCLES_PER_FRAME * 224 / 263)
// L'IRQ e' PERIODICO a 120 Hz, cioe' **due per quadro** e indipendente dal
// vblank: uno a inizio quadro e uno a meta'.
#define GIG_CYCLES_META      (GIG_CYCLES_PER_FRAME / 2)

// ── La memoria del gioco, stesso taglio del sorgente ──
//   0x0000  $C000-$CFFF  4 KB   RAM di lavoro
//   0x1000  $D000-$D7FF  2 KB   VRAM (0x000..0x3FF codici, 0x400..0x7FF attributi)
//   0x1800  $D800-$D8FF  256 B  sprite RAM (64 sprite da 4 byte)
//   0x1900  $D900-$DFFF  1,75KB RAM in piu'
#define GIG_MEM_RAM     0x0000
#define GIG_MEM_VRAM    0x1000
#define GIG_MEM_SPRRAM  0x1800
#define GIG_MEM_RAMHI   0x1900
#define GIG_MEM_SIZE    0x2000

// ── Le dimensioni dei file sulla SD (le stesse che scrive romconv_gigas.py) ──
#define GIG_CODE_SZ    0x18000      // regione "maincpu": dati sotto, opcode sopra
#define GIG_TILES_SZ   0x0C000      // regione "tiles":   3 piani da 16 KB
#define GIG_SPRITES_SZ 0x0C000      // regione "sprites": 3 piani da 16 KB
#define GIG_PROMS_SZ   0x00600      // regione "proms":   6 PROM da 256 byte

#define GIG_NUM_TILES    2048       // 16 KB per piano / 8 byte per tile
#define GIG_NUM_SPRITES   512       // 16 KB per piano / 32 byte per tile

// ---------------------------------------------------------------- stato
static Z80       cpu;
static uint8_t  *memory   = nullptr;   // GIG_MEM_SIZE
static uint8_t  *rom      = nullptr;   // GIG_CODE_SZ      (PSRAM)
static uint8_t  *gfx_tile = nullptr;   // GIG_TILES_SZ     (PSRAM)
static uint8_t  *gfx_spr  = nullptr;   // GIG_SPRITES_SZ   (PSRAM)
static uint16_t *palette  = nullptr;   // 512 colori RGB565 NATIVI (interna)

static uint16_t *fb       = nullptr;   // 256x224 RGB565
static uint16_t *gamebuf  = nullptr;   // GW x GH (ripiego se il PPA non scrive diretto)
static size_t    fb_sz = 0, gb_sz = 0;
static void     *panel_fb = nullptr;
#if GIG_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
static bool      ppa_ok = false;
#endif
static bool      ppa_direct = false;

static uint8_t   spinner_sel = 0;      // OUT 0x00 bit 0: quale dial si legge
static uint8_t   nmi_enable  = 0;      // outlatch bit 4
static uint8_t   flip_screen = 0;      // outlatch bit 0, INVERTITO
static uint8_t   dial_pos    = 0;      // il contatore a 8 bit che legge il gioco

// ⭐⭐ DUE GIOCHI, UN MODULO SOLO. GIGAS e GIGAS MARK II sono **lo stesso
// hardware**: in MAME condividono `machine_config gigas` e `init_gigasb`, e le
// sei PROM della tavolozza sono perfino gli stessi file. Quindi non esiste un
// `gigas2.cpp`: esiste questa variabile, che dice da quale cartella della SD
// leggere. Due copie dello stesso motore divergerebbero alla prima modifica —
// e' la trappola gia' pagata coi `.cpp` doppi e coi `.py` in due cartelle
// ([[feedback_full33_compiled_file_check]], [[feedback_python_converters]]).
// ⚠️ E' anche la forma giusta per [[feedback_costante_del_primo_caso]]: esporre
// il secondo caso non ha richiesto di toccare niente **perche' il primo era
// gia' scritto coi valori presi dalla fonte**, non con quelli di un gioco.
static const char *g_cartella = "gigas";
static const char *g_titolo   = "GIGAS";

// ============================================================ dati dalla SD
// ⭐ Un errore qui non deve essere silenzioso: senza i file il gioco non parte
// e «schermo nero» non dice quale file manca. La riga rossa nomina il file, e
// si legge GRANDE ([[feedback_overlay_caratteri_grandi]]).
static void gig_text_direct(int x, int y, const char *s, uint16_t fg, int SC);

static bool gig_carica_sd(char *err, size_t errlen)
{
    // I percorsi si compongono con la cartella del gioco (`gigas` o `gigas2`):
    // i due set hanno file con gli stessi nomi e le stesse dimensioni.
    static const char *NOMI[4] = { "code.bin", "tiles.bin", "sprites.bin", "proms.bin" };
    char percorsi[4][64];
    struct { const char *p; size_t n; } F[4];
    const size_t DIM[4] = { GIG_CODE_SZ, GIG_TILES_SZ, GIG_SPRITES_SZ, GIG_PROMS_SZ };
    for (int i = 0; i < 4; i++) {
        snprintf(percorsi[i], sizeof percorsi[i], "/sdcard/%s/%s", g_cartella, NOMI[i]);
        F[i].p = percorsi[i];
        F[i].n = DIM[i];
    }
    uint8_t **D[] = { &rom, &gfx_tile, &gfx_spr, nullptr };

    if (!sd_mount_ready()) { snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED")); return false; }

    // Le tre regioni grosse vanno in PSRAM: 192 KB che si leggono poco (i tile
    // una volta per pixel disegnato, la ROM a ogni fetch) ma che in RAM interna
    // toglierebbero il posto al framebuffer, che e' il buffer davvero caldo
    // ([[feedback_ottimizzare_contando_accessi]]).
    for (int i = 0; i < 3; i++) {
        *D[i] = (uint8_t *)heap_caps_malloc(F[i].n, MALLOC_CAP_SPIRAM);
        if (!*D[i]) { snprintf(err, errlen, TR("PSRAM ESAURITA (%s)", "PSRAM FULL (%s)"), F[i].p); return false; }
        if (sd_read_exact(F[i].p, *D[i], F[i].n) != F[i].n) {
            snprintf(err, errlen, TR("MANCA/ERRATO %s", "MISSING/BAD %s"), F[i].p);
            return false;
        }
    }

    // Le PROM servono solo a costruire la tavolozza: si leggono in un buffer
    // temporaneo e si buttano.
    uint8_t *proms = (uint8_t *)heap_caps_malloc(GIG_PROMS_SZ, MALLOC_CAP_SPIRAM);
    if (!proms) { snprintf(err, errlen, TR("PSRAM ESAURITA (proms)", "PSRAM FULL (proms)")); return false; }
    if (sd_read_exact(F[3].p, proms, GIG_PROMS_SZ) != GIG_PROMS_SZ) {
        snprintf(err, errlen, TR("MANCA/ERRATO %s", "MISSING/BAD %s"), F[3].p);
        heap_caps_free(proms);
        return false;
    }

    // ---- la tavolozza, con la formula di `palette_init_rgb_444_proms` ----
    //   (src/emu/emupal.cpp, letto verbatim)
    //     R = proms[i]          G = proms[i + 0x200]     B = proms[i + 0x400]
    //     componente = 0x0e*bit0 + 0x1f*bit1 + 0x43*bit2 + 0x8f*bit3
    //   cioe' i pesi dei resistori da 2,2k / 1k / 470 / 220 ohm.
    // ⛔ I colori restano **NATIVI**: il pannello DSI li vuole cosi'. L'header
    //    di SPINNERINO e' byte-swapped perche' quel progetto ha un display SPI
    //    — trappola gia' pagata su 1942, Bomb Jack, Burnin' Rubber, Nibbler e
    //    Arkanoid.
    // ⭐ La tavolozza sta in RAM INTERNA: 1 KB letto una volta per PIXEL
    //    disegnato, cioe' ~57.000 volte per quadro. E' il caso da manuale di
    //    [[feedback_ottimizzare_contando_accessi]].
    palette = (uint16_t *)heap_caps_malloc(512 * 2, MALLOC_CAP_INTERNAL);
    if (!palette) palette = (uint16_t *)heap_caps_malloc(512 * 2, MALLOC_CAP_SPIRAM);
    if (!palette) { snprintf(err, errlen, TR("RAM ESAURITA (palette)", "RAM FULL (palette)")); heap_caps_free(proms); return false; }
    for (int i = 0; i < 512; i++) {
        const uint8_t nr = proms[i]          & 0x0F;
        const uint8_t ng = proms[i + 0x200]  & 0x0F;
        const uint8_t nb = proms[i + 0x400]  & 0x0F;
        const int r = 0x0E * ((nr >> 0) & 1) + 0x1F * ((nr >> 1) & 1)
                    + 0x43 * ((nr >> 2) & 1) + 0x8F * ((nr >> 3) & 1);
        const int g = 0x0E * ((ng >> 0) & 1) + 0x1F * ((ng >> 1) & 1)
                    + 0x43 * ((ng >> 2) & 1) + 0x8F * ((ng >> 3) & 1);
        const int b = 0x0E * ((nb >> 0) & 1) + 0x1F * ((nb >> 1) & 1)
                    + 0x43 * ((nb >> 2) & 1) + 0x8F * ((nb >> 3) & 1);
        palette[i] = (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
    }
    heap_caps_free(proms);
    return true;
}

// ============================================================ bus del Z80
// ⭐⭐ LA DOPPIA MAPPA, che e' la cosa che rende questo set particolare.
//   void gigas_state::init_gigasb() {
//       membank("bank0d")->set_base(memregion("maincpu")->base() + 0xc000);
//       m_opbank->set_base(memregion("maincpu")->base() + 0x14000);
//   }
//   void pbillrd_state::decrypted_opcodes_map(address_map &map) {
//       map(0x0000, 0x7fff).bankr("bank0d");
//       map(0x8000, 0xbfff).bankr(m_opbank);
//   }
// Per Z sotto 0x8000 l'opcode sta a ROM[Z + 0xC000]; per Z fra 0x8000 e 0xBFFF
// sta a ROM[Z - 0x8000 + 0x14000] = ROM[Z + 0xC000]. **La stessa formula**: il
// bootleg tiene il programma in chiaro nella meta' alta della regione e i DATI
// nella meta' bassa. Il vettore di reset a PC=0 prende ROM[0xC000] = 0xAF
// (XOR A), che e' codice valido — senza la doppia mappa si leggerebbe un dato.
static uint8_t gig_op(uint16_t a)
{
    if (a < 0xC000) return rom[a + 0xC000];
    return 0xFF;                       // sopra c'e' RAM/IO: nessuno esegue li'
}

static uint8_t gig_rd(uint16_t a)
{
    if (a < 0xC000) return rom[a];                              // ROM (lato DATI)
    if (a < 0xD000) return memory[GIG_MEM_RAM    + (a - 0xC000)];
    if (a < 0xD800) return memory[GIG_MEM_VRAM   + (a - 0xD000)];
    if (a < 0xD900) return memory[GIG_MEM_SPRRAM + (a - 0xD800)];
    if (a < 0xE000) return memory[GIG_MEM_RAMHI  + (a - 0xD900)];

    // IN0 ($E000) — ATTIVO BASSO. Dal driver:
    //   PORT_BIT( 0x01, IP_ACTIVE_LOW, IPT_BUTTON1 )
    //   PORT_BIT( 0x02, IP_ACTIVE_LOW, IPT_BUTTON2 )
    //   PORT_BIT( 0x40, IP_ACTIVE_LOW, IPT_START1  )
    //   PORT_BIT( 0x80, IP_ACTIVE_LOW, IPT_COIN1   )
    // e per gigas: PORT_MODIFY("IN0") PORT_BIT( 0x3c, ..., IPT_UNUSED )
    // cioe' i bit 2..5 (le direzioni del joystick di Perfect Billiard) qui
    // **non esistono**: il gioco si comanda con la manopola.
    if (a == 0xE000) {
        const uint8_t b = bt_get_buttons();
        uint8_t v = 0xFF;
        if (b & B_FIRE)  v &= ~0x01;     // BUTTON1
        if (b & B_EXTRA) v &= ~0x02;     // BUTTON2
        if (b & B_START) v &= ~0x40;     // START1
        if (b & B_COIN)  v &= ~0x80;     // COIN1
        return v;
    }
    // IN1 ($E800): il lato cocktail. Nessun tasto premuto = tutti alti.
    if (a == 0xE800) return 0xFF;
    // DSW1 ($F000): il default DI FABBRICA, calcolato dai PORT_DIPNAME del
    // driver — NON 0xFF. Vedi il blocco in cima: 0xFF vorrebbe dire cocktail
    // con il flip acceso.
    //   0x01 = 3 vite | 0x06 = bonus 20k e 60k, poi ogni 60k
    //   0x18 = difficolta' Easy | 0x20 = Allow Continue: Yes
    //   0x40 = 0 -> UPRIGHT      | 0x80 = 0 -> FLIP SCREEN OFF
    if (a == 0xF000) return 0x3F;
    // DSW2 ($F800): 0x0f = Coin A 1C/1C, 0xf0 = Coin B 1C/1C -> 0xFF.
    if (a == 0xF800) return 0xFF;
    return 0xFF;
}

static void gig_wr(uint16_t a, uint8_t v)
{
    if (a < 0xC000) return;                                     // ROM: si ignora
    if (a < 0xD000) { memory[GIG_MEM_RAM    + (a - 0xC000)] = v; return; }
    if (a < 0xD800) { memory[GIG_MEM_VRAM   + (a - 0xD000)] = v; return; }
    if (a < 0xD900) { memory[GIG_MEM_SPRRAM + (a - 0xD800)] = v; return; }
    if (a < 0xE000) { memory[GIG_MEM_RAMHI  + (a - 0xD900)] = v; return; }

    // Outlatch LS259 a $E000-$E007: l'indirizzo sceglie il bit, il dato e' d0.
    //   bit 0 -> flip_screen, **INVERTITO** (`.invert()` nel machine_config)
    //   bit 2, 3 -> contatori dei gettoni (non ci servono)
    //   bit 4 -> abilitazione del NMI di vblank
    if (a < 0xE008) {
        const uint8_t bit = a & 0x07;
        const uint8_t d0  = v & 1;
        if      (bit == 0) flip_screen = !d0;
        else if (bit == 4) nmi_enable  = d0;
        return;
    }
    if (a == 0xF000) return;                       // `.nopw()` nel driver
    // I quattro SN76489A, uno per indirizzo ($FC00..$FC03).
    if (a >= 0xFC00 && a <= 0xFC03) { extern void gig_sn_write(int, uint8_t);
                                      gig_sn_write(a & 3, v); return; }
}

// I/O: una porta sola.
//   map(0x00, 0x00).rw(FUNC(spinner_r), FUNC(spinner_select_w));
//   uint8_t base_state::spinner_r() { return m_spinner[m_spinner_sel]->read(); }
//   void gigas_state::spinner_select_w(uint8_t data) { m_spinner_sel = data & 1; }
// IN2 e IN3 sono due `IPT_DIAL` a 8 bit con `PORT_REVERSE`; quello del 2P
// (cocktail) non e' collegato e riposa a **0x00**, che e' il suo valore di
// default nel driver (`PORT_BIT( 0xff, 0x00, IPT_DIAL )`).
static uint8_t gig_in(uint16_t p)
{
    p &= 0xFF;
    if (p == 0x00) return spinner_sel ? 0x00 : dial_pos;
    return 0xFF;                                   // 0x01 = `.nopr()` (DIP 3)
}

static void gig_out(uint16_t p, uint8_t v)
{
    p &= 0xFF;
    if (p == 0x00) spinner_sel = v & 1;
}

static const Z80Bus GIG_BUS = { gig_rd, gig_wr, gig_in, gig_out, gig_op };

// ============================================================ audio: 4x SN76489A
// ⭐ Il CABINATONE non aveva un SN76489: in `hyperspt` e' dichiarato stub
// («audio in fase 3»). Questo e' quindi un chip NUOVO per il progetto, scritto
// dal datasheet e da `sn76496.cpp` invece che copiato dall'approssimazione a
// onde quadre di SPINNERINO — che per giunta gira col passo di un altro clock.
//
// Il chip: 3 canali di tono + 1 di rumore, ognuno con 4 bit di attenuazione
// (0 = massimo, 15 = muto) e 10 bit di periodo.
//   f_tono = clock / (32 * periodo)
// Il contatore scala a clock/16 e l'uscita COMMUTA a ogni scadenza, cioe'
// un'onda intera ogni DUE scadenze — il fattore 2 che su MotoRace era costato
// un'ottava ([[feedback_adattare_il_ritmo_non_le_costanti]]).
//
// ⭐ IL PASSO COME FORMULA, non come numero:
//     passo16 = clock * 65536 / (16 * AUD_RATE)
//             = 3.000.000 * 65536 / (16 * 32.000) = 384000  (= 5,859375)
// Il fatto che venga un intero tondo e' una conferma, non una fortuna.
#define AUD_RATE    PCE_SAMPLERATE          // 32000, il clock dell'I2S/ES8311
#define AUD_CHUNK   64
#define SN_CLOCK    3000000                 // 12 MHz / 4, dal machine_config
#define SN_STEP16   ((int32_t)((int64_t)SN_CLOCK * 65536 / (16 * AUD_RATE)))

// Attenuazione a 2 dB per passo (0,794 per gradino), con il 15 a zero. Il
// fondo scala e' scelto perche' i **sedici** canali dei quattro chip sommati
// non possano tosare: 16 x 2000 = 32.000, dentro il campo di un int16.
static const int16_t SN_VOL[16] = {
    2000, 1588, 1261, 1002, 796, 632, 502, 399,
     317,  252,  200,  159, 126, 100,  79,   0
};

struct SN76489 {
    uint16_t period[4];      // 10 bit (il canale 3 usa i bit 0..2 come rumore)
    uint8_t  vol[4];         // 0..15, 15 = muto
    uint8_t  latch;          // ultimo registro selezionato (0..7)
    int32_t  cnt[4];         // contatore in virgola fissa 16.16
    int8_t   out[4];         // +1 / -1
    uint16_t lfsr;           // registro a scorrimento del rumore
};
static SN76489 sn[4];
static int32_t *snd_buf  = nullptr;
static int16_t *aud_out  = nullptr;
static bool     audio_ok = false;

// Scrittura: un byte solo, e il bit 7 dice se e' un LATCH o la CONTINUAZIONE.
//   1 cc t dddd  -> latch: canale cc, t=1 volume / t=0 periodo, 4 bit bassi
//   0 - dddddd   -> continuazione: i 6 bit ALTI del periodo appena latchato
void gig_sn_write(int chip, uint8_t data)
{
    SN76489 &c = sn[chip];
    if (data & 0x80) {
        c.latch = (data >> 4) & 0x07;
        const int ch = (c.latch >> 1) & 3;
        if (c.latch & 1) c.vol[ch] = data & 0x0F;
        else             c.period[ch] = (uint16_t)((c.period[ch] & 0x3F0) | (data & 0x0F));
    } else {
        const int ch = (c.latch >> 1) & 3;
        if (c.latch & 1) c.vol[ch] = data & 0x0F;
        else             c.period[ch] = (uint16_t)((c.period[ch] & 0x00F) | ((data & 0x3F) << 4));
    }
    // Scrivere il registro del rumore ricarica il registro a scorrimento: e'
    // quello che rende ripetibile il rumore fra una partita e l'altra.
    if ((data & 0x80) && ((data >> 4) & 0x07) == 6) c.lfsr = 0x4000;
}

static void gig_sn_reset(void)
{
    for (int i = 0; i < 4; i++) {
        for (int ch = 0; ch < 4; ch++) {
            sn[i].period[ch] = 0;
            sn[i].vol[ch]    = 0x0F;      // all'accensione i canali sono MUTI
            sn[i].cnt[ch]    = 0;
            sn[i].out[ch]    = 1;
        }
        sn[i].latch = 0;
        sn[i].lfsr  = 0x4000;
    }
}

// Un blocco di AUD_CHUNK campioni dai quattro chip sommati (sull'hardware vero
// finiscono tutti sullo stesso altoparlante mono).
static void gig_sn_render(int32_t *dst, int n)
{
    memset(dst, 0, (size_t)n * sizeof(int32_t));
    for (int i = 0; i < 4; i++) {
        SN76489 &c = sn[i];
        for (int s = 0; s < n; s++) {
            int32_t acc = 0;
            // --- i tre canali di tono ---
            for (int ch = 0; ch < 3; ch++) {
                const uint16_t p = c.period[ch];
                if (p == 0) {           // periodo 0: l'uscita resta alta
                    acc += SN_VOL[c.vol[ch]];
                    continue;
                }
                c.cnt[ch] -= SN_STEP16;
                while (c.cnt[ch] <= 0) {
                    c.cnt[ch] += (int32_t)p << 16;
                    c.out[ch] = -c.out[ch];
                }
                acc += c.out[ch] * SN_VOL[c.vol[ch]];
            }
            // --- il canale di rumore ---
            // I bit 0..1 del periodo scelgono la velocita' (/512, /1024, /2048
            // del clock); il valore 3 usa il periodo del terzo canale di tono.
            // Il bit 2 sceglie fra rumore bianco e periodico.
            {
                const uint16_t nreg = c.period[3];
                uint32_t np;
                switch (nreg & 3) {
                    case 0:  np = 0x10; break;
                    case 1:  np = 0x20; break;
                    case 2:  np = 0x40; break;
                    default: np = c.period[2] ? c.period[2] : 1; break;
                }
                c.cnt[3] -= SN_STEP16;
                while (c.cnt[3] <= 0) {
                    c.cnt[3] += (int32_t)np << 16;
                    // SN76489A: registro a 15 bit, maschera 0x4000, prese sui
                    // bit 0 e 1 per il rumore bianco (sn76496.cpp).
                    const uint16_t fb = (nreg & 0x04)
                        ? (uint16_t)(((c.lfsr & 0x01) ^ ((c.lfsr >> 1) & 0x01)) & 1)
                        : (uint16_t)(c.lfsr & 0x01);
                    c.lfsr = (uint16_t)((c.lfsr >> 1) | (fb << 14));
                    c.out[3] = (c.lfsr & 1) ? 1 : -1;
                }
                acc += c.out[3] * SN_VOL[c.vol[3]];
            }
            dst[s] += acc;
        }
    }
}

// un blocco: e' il pezzo che l'harness chiama direttamente per il WAV
static void gig_audio_block(void)
{
    gig_sn_render(snd_buf, AUD_CHUNK);
    for (int i = 0; i < AUD_CHUNK; i++) {
        int32_t v = snd_buf[i];
        if (v >  32767) v =  32767;
        if (v < -32768) v = -32768;
        aud_out[i * 2] = aud_out[i * 2 + 1] = (int16_t)v;   // mono su due canali
    }
    audio_pce_write(aud_out, AUD_CHUNK);
}

static void gig_audio_init(void)
{
    snd_buf = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_INTERNAL);
    aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!snd_buf || !aud_out) return;
    gig_sn_reset();
    audio_pce_begin();
    audio_ok = true;
}

static void gig_audio_task(void *arg) { (void)arg; for (;;) gig_audio_block(); }

// ============================================================ disegno
// ⭐ Il quadro NON viene ruotato qui: `fb` resta 256x224 come lo produce
// l'hardware, e ci pensano il PPA e il pannello.
//
// ⛔⛔ E NON C'E' NESSUN FLIP SOFTWARE. Il porting SPINNERINO ne fa uno di 180
// gradi dentro `render_row`: serviva a cancellare il flip che il gioco stesso
// accendeva per via del DSW1 sbagliato (vedi il blocco in cima). Qui il DSW1 e'
// quello di fabbrica, il gioco tiene il flip SPENTO, e il verso lo da' il
// pannello che gira.

// ── SFONDO: tilemap 32x32 di caratteri 8x8 a 3 piani, OPACHI.
//   TILE_GET_INFO_MEMBER(base_state::get_tile_info) {
//       int const tileno = m_videoram[tile_index]
//                        + ((m_videoram[tile_index + 0x400] & 0xe0) << 3);
//       int const palno  = m_videoram[tile_index + 0x400] & 0x1f;
//       tileinfo.set(0, tileno, palno, 0);
//   }
//   GFXDECODE_ENTRY( "tiles", 0, gfx_8x8x3_planar, 0x000, 32 )
// cioe' 11 bit di codice (2048 tile), 32 tavolozze da 8 colori, base 0x000.
//
// ⭐ I PIANI SI INDICIZZANO COME NEL DRIVER. `gfx_8x8x3_planar` e'
//   { RGN_FRAC(0,3), RGN_FRAC(1,3), RGN_FRAC(2,3) }, e la regione "tiles"
//   contiene g-4, g-5, g-6 in quest'ordine: quindi piano k = tiles + k*0x4000.
//   In MAME il piano **0 e' il bit PIU' significativo** del pixel.
#define GIG_TILE_PLANE(k)  (gfx_tile + (size_t)(k) * 0x4000)

static inline void gig_blit_tile(int row, int col)
{
    const unsigned vram_row  = (unsigned)(row + GIG_VBLANK_TILE_OFFSET);
    const unsigned idx       = vram_row * 32u + (unsigned)col;
    const uint8_t  code_lo   = memory[GIG_MEM_VRAM + idx];
    const uint8_t  attr      = memory[GIG_MEM_VRAM + 0x400 + idx];
    unsigned code = (unsigned)code_lo | (((unsigned)(attr & 0xE0)) << 3);
    if (code >= GIG_NUM_TILES) code &= (GIG_NUM_TILES - 1);
    const uint16_t *pal = &palette[(attr & 0x1F) * 8];

    const uint8_t *p0 = GIG_TILE_PLANE(0) + code * 8;
    const uint8_t *p1 = GIG_TILE_PLANE(1) + code * 8;
    const uint8_t *p2 = GIG_TILE_PLANE(2) + code * 8;

    uint16_t *ptr = fb + (size_t)row * 8 * GIG_W + col * 8;
    for (int r = 0; r < 8; r++, ptr += GIG_W) {
        const uint8_t b0 = p0[r], b1 = p1[r], b2 = p2[r];
        for (int x = 0; x < 8; x++) {
            const int sh = 7 - x;
            const uint8_t pix = (uint8_t)((((b2 >> sh) & 1) << 2)
                                        | (((b1 >> sh) & 1) << 1)
                                        |  ((b0 >> sh) & 1));
            ptr[x] = pal[pix];
        }
    }
}

// ── SPRITE: 16x16 a 3 piani, trasparenti sul pixel 0, tavolozza base 0x100.
//   void gigas_state::draw_sprites(...) {
//       for (int offs = 0; offs < m_spriteram.bytes(); offs += 4) {
//           int xpos = m_spriteram[offs + 3];
//           int ypos = m_spriteram[offs + 2];
//           int const code = m_spriteram[offs+0] | ((m_spriteram[offs+1] & 0x20) << 3);
//           int const color = m_spriteram[offs + 1] & 0x1f;
//           m_gfxdecode->gfx(1)->transpen(bitmap, cliprect, code, color,
//                                         flipx, flipy, xpos, 240 - ypos, 0);
//       }
//   }
// Niente flip in hardware (i due rami valgono solo con lo schermo ribaltato),
// niente sprite 32x32: quelli grossi il gioco li compone accostando 16x16.
//
// ⭐ `240 - ypos` e' nel quadro INTERO, le cui righe visibili partono dalla 16:
//   in un `fb` alto 224 che comincia proprio da li', la riga e' **224 - ypos**.
//
// ⭐ I PIANI, dal `gfx_layout`: { RGN_FRAC(0,3), RGN_FRAC(2,3), RGN_FRAC(1,3) }
//   cioe' piano0 = +0x0000, piano1 = +0x8000, piano2 = +0x4000. ⚠️ Nella
//   regione i file stanno in ordine **g-1, g-3, g-2**: e' per questo che
//   `romconv_gigas.py` la scrive cosi' e non "un file per piano".
#define GIG_SPR_PLANE0  (gfx_spr + 0x0000)
#define GIG_SPR_PLANE1  (gfx_spr + 0x8000)
#define GIG_SPR_PLANE2  (gfx_spr + 0x4000)

static void gig_draw_sprites(void)
{
    const uint8_t *sram = memory + GIG_MEM_SPRRAM;
    for (int offs = 0; offs < 256; offs += 4) {
        const uint8_t b0 = sram[offs + 0];
        const uint8_t b1 = sram[offs + 1];
        const uint8_t b2 = sram[offs + 2];
        const uint8_t b3 = sram[offs + 3];

        unsigned code = (unsigned)b0 | (((unsigned)(b1 & 0x20)) << 3);
        code &= (GIG_NUM_SPRITES - 1);
        const uint16_t *pal = &palette[0x100 + (b1 & 0x1F) * 8];

        const int sx = (int)b3;
        const int sy = 224 - (int)b2;          // vedi sopra: 240 - ypos - 16
        if (sy <= -16 || sy >= GIG_H) continue;
        if (sx <= -16 || sx >= GIG_W) continue;

        const uint8_t *q0 = GIG_SPR_PLANE0 + code * 32;
        const uint8_t *q1 = GIG_SPR_PLANE1 + code * 32;
        const uint8_t *q2 = GIG_SPR_PLANE2 + code * 32;

        for (int dy = 0; dy < 16; dy++) {
            const int y = sy + dy;
            if (y < 0 || y >= GIG_H) continue;
            uint16_t *ptr = fb + (size_t)y * GIG_W;
            for (int dx = 0; dx < 16; dx++) {
                const int x = sx + dx;
                if (x < 0 || x >= GIG_W) continue;
                // xoffset del gfx_layout: i primi 8 pixel nel byte `dy`, gli
                // altri otto nel byte `dy + 16` (128 bit piu' avanti).
                const int off = dy + ((dx >= 8) ? 16 : 0);
                const int sh  = 7 - (dx & 7);
                const uint8_t pix = (uint8_t)((((q2[off] >> sh) & 1) << 2)
                                            | (((q1[off] >> sh) & 1) << 1)
                                            |  ((q0[off] >> sh) & 1));
                if (pix == 0) continue;        // pixel 0 = trasparente
                ptr[x] = pal[pix];
            }
        }
    }
}

static void gig_render(void)
{
    for (int row = 0; row < GIG_ROWS; row++)
        for (int col = 0; col < GIG_COLS; col++)
            gig_blit_tile(row, col);
    gig_draw_sprites();

    // ⛔ Il FLIP e' hardware vero (outlatch bit 0, invertito) anche se col DSW
    // di fabbrica resta spento. In MAME ribalta la tilemap E gli sprite, cioe'
    // l'intero quadro: qui e' un mezzo giro del framebuffer, che e' la stessa
    // cosa e costa solo quando serve.
    if (flip_screen) {
        uint16_t *a = fb, *b = fb + (size_t)GIG_W * GIG_H - 1;
        while (a < b) { const uint16_t t = *a; *a++ = *b; *b-- = t; }
    }
}

// ============================================================ barra del volume
// Trascritta da arkanoid.cpp: stessa geometria, stessa banda, stesso
// «si ridisegna solo quando cambia» ([[feedback_barra_volume_player_autonomi]]).
static void gig_vol_bar_pannello(void)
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

// ============================================================ scala + blit
static void gig_scale(void)
{
#if GIG_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};
        op.in.buffer          = fb;
        op.in.pic_w           = GIG_W; op.in.pic_h   = GIG_H;
        op.in.block_w         = GIG_W; op.in.block_h = GIG_H;
        op.in.block_offset_x  = 0;     op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? GIG_OX : 0;
        op.out.block_offset_y = direct ? GIG_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = GIG_ROT_PPA;
        // ⭐ Con rotazione 0 gli assi NON si scambiano ([[ppa_srm_ordine_operazioni]]).
        op.scale_x            = (float)GW / (float)GIG_W;    // 784/256 = 3,0625
        op.scale_y            = (float)GH / (float)GIG_H;    // 588/224 = 2,625
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) { ppa_direct = direct; return; }
        ppa_ok = false;
    }
#endif
    // Ripiego software: nessuna rotazione. Serve solo a non restare al buio.
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)GIG_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)GIG_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)y * ystep) >> 16) * GIG_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void gig_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(GIG_OX, GIG_OY, GIG_OX + GW, GIG_OY + GH, gamebuf);
}

// ============================================================ esecuzione CPU
// ⛔⛔ `set_periodic_int(irq0_line_hold, 120 Hz)` e `screen_vblank -> NMI`:
// l'IRQ e' **di livello**, quindi la linea si alza e si TIENE finche' la CPU
// non la puo' servire ([[feedback_irq_di_livello_non_si_scarta]]). Il core di
// Marat, se si chiama `IntZ80` a interrupt mascherati, l'interrupt lo butta via.
static void gig_irq(word vettore)
{
    cpu.IRequest = vettore;                  // alza la linea e la TIENE
    if (cpu.IFF & IFF_1) IntZ80(&cpu, vettore);
}

// Il NMI non si maschera e non si tiene: e' un fronte, e il gioco lo abilita
// col bit 4 dell'outlatch. E' dentro il suo gestore che gira tutto il gioco —
// il programma principale a $0434 e' un `JR $` che aspetta.
static inline void gig_nmi(void)
{
    if (nmi_enable) IntZ80(&cpu, INT_NMI);
}

// ⭐ LA MANOPOLA. Il gioco legge un DIAL a 8 bit: non una posizione assoluta
// come il paddle di Arkanoid, ma un contatore che gira liberamente, di cui il
// programma prende la DIFFERENZA fra due letture. Per questo non si tosa mai a
// 0 o 255: con un valore tosato la differenza diventa zero e la nave si ferma
// contro un bordo che non esiste ([[spinnerino_paddle_dial_vs_clamp]]).
#define GIG_DIAL_PASSO16   32       // gamepad: mezza unita' per quadro per tasto
#define GIG_DIAL_INVERTE   1        // `PORT_REVERSE` nel driver

static void gig_dial_aggiorna(void)
{
    static int32_t acc16 = 0;          // posizione in SEDICESIMI di unita'

    int32_t d16 = 0;
    const uint8_t k = bt_get_buttons();
    if (k & B_LEFT)  d16 -= GIG_DIAL_PASSO16;
    if (k & B_RIGHT) d16 += GIG_DIAL_PASSO16;

    // ── ENCODER EC11 ──
    // ⚠️ Il conteggio e' MONOTONO: si tiene la propria copia e si fa la
    // differenza. Al primo giro si parte dal valore corrente, o gli scatti
    // accumulati durante il caricamento arriverebbero tutti insieme.
    static bool    avviato = false;
    static int32_t prec    = 0;
    const int32_t  ora     = ec11_conteggio();
    if (!avviato) { prec = ora; avviato = true; }
    // Il passo e' quello del menu IMPOSTAZIONI (`base16 * livello / 5`), letto
    // UNA volta: non puo' cambiare mentre si gioca e leggerlo a ogni quadro
    // vorrebbe dire toccare la NVS nel percorso caldo.
    static const int p16 = ec11_passo16(EC11_BASE16);
    d16 += (int32_t)(ora - prec) * p16;
    prec = ora;

#if GIG_DIAL_INVERTE
    d16 = -d16;
#endif
    acc16 += d16;
    // ⭐ Niente tosatura: si tiene il resto e si lascia girare il contatore.
    //    La divisione in C tronca verso zero, quindi si usa una maschera invece
    //    di una divisione con segno, che sui negativi perderebbe un passo.
    dial_pos = (uint8_t)((uint32_t)(acc16 >> 4) & 0xFF);
}

static void gig_run_frame(void)
{
    static int resto = 0;

    gig_dial_aggiorna();

    // Un quadro, nell'ordine in cui lo vede l'hardware:
    //   t = 0        IRQ periodico (120 Hz: uno ogni mezzo quadro)
    //   t = 1/2      IRQ periodico
    //   t = 224/263  inizio del vblank -> NMI (se abilitato)
    gig_irq(INT_RST38);
    resto = ExecZ80(&cpu, GIG_CYCLES_META + resto);
    gig_irq(INT_RST38);
    resto = ExecZ80(&cpu, (GIG_CYCLES_VISIBILI - GIG_CYCLES_META) + resto);
    gig_nmi();
    resto = ExecZ80(&cpu, (GIG_CYCLES_PER_FRAME - GIG_CYCLES_VISIBILI) + resto);
}

// ============================================================ testo/errori
static void gig_text_direct(int x, int y, const char *s, uint16_t fg, int SC)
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

// ============================================================ task
// ⭐ IL CONTO DELLA RAM INTERNA, scritto PRIMA di flashare
// ([[feedback_audio_muto_e_ram_interna]]): l'heap interno vero e' ~305 KB.
//     stack di questo task            16.384
//     stack del task audio             4.096
//     memory[] (RAM emulata)           8.192
//     palette (512 x 2)                1.024
//     snd_buf + aud_out                  512
//     fb (256x224x2)                 114.688   <- l'unico con ripiego in PSRAM
//     ------------------------------------------
//                                    144.896 byte su ~305.000
// ⭐ I 114 KB del framebuffer sono la taglia di BLACK TIGER, NIBBLER e
// ARKANOID, che su questa scheda girano a 60 fps proprio perche' ci stanno in
// RAM interna. ROM, tile e sprite (192 KB) stanno in PSRAM: si leggono tanto
// ma non quanto il framebuffer, che e' riscritto pixel per pixel a ogni quadro.
static void gig_task(void *arg)
{
    (void)arg;
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)GIG_W * GIG_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();
    // scritta di caricamento unica per tutti i giochi ARCADE, centrata:
    // "LOADING...SD" = 12 caratteri x 8 px x scala 6 = 576 px di larghezza
    // ⛔ Centrata sul PANNELLO (LCD_H_RES), non sulla finestra del gioco: e' una
    // scritta di sistema e deve stare dove sta in tutti gli altri giochi.
    gig_text_direct((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
                    TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    memory = (uint8_t *)heap_caps_calloc(1, GIG_MEM_SIZE, MALLOC_CAP_INTERNAL);
    if (!memory) esp_restart();

    spinner_sel = 0; nmi_enable = 0; flip_screen = 0; dial_pos = 0;

    // ---- i dati dalla microSD ----
    char err[96] = {0};
    if (!gig_carica_sd(err, sizeof err)) {
        char riga1[64], riga3[80];
        snprintf(riga1, sizeof riga1, TR("%s: DATI NON CARICATI", "%s: DATA NOT LOADED"), g_titolo);
        snprintf(riga3, sizeof riga3, TR("COPIA LA CARTELLA %s SULLA SD", "COPY THE %s FOLDER TO THE SD"), g_cartella);
        lcd.clear_fb_black();
        gig_text_direct(40, LCD_V_RES / 2 - 60, riga1, 0xF800, 3);
        gig_text_direct(40, LCD_V_RES / 2,      err,   0xFFE0, 3);
        gig_text_direct(40, LCD_V_RES / 2 + 60, riga3, 0xFFFF, 2);
        vTaskDelay(pdMS_TO_TICKS(6000));
        lcd.clear_fb_black();
        vTaskDelay(pdMS_TO_TICKS(100));
        esp_restart();
    }

#if GIG_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    z80_bus_set(&GIG_BUS);
    ResetZ80(&cpu);
    cpu.IAutoReset = 1;
    cpu.TrapBadOps = 0;
    // ⛔ `ResetZ80` mette SP a 0xF000, che qui **e' un registro di I/O** (DSW1),
    // non RAM: le PUSH finirebbero nel vuoto e la prima POP leggerebbe
    // spazzatura. Il gioco lo imposta da solo (`LD SP,$D000` a $0366), ma fra
    // il reset e quella riga c'e' del codice: si parte da cima alla RAM.
    cpu.SP.W = 0xCFFF;

    bt_input_begin();

    // ⛔⛔⛔ L'AUDIO PRIMA DEL FRAMEBUFFER ([[feedback_audio_muto_e_ram_interna]])
    gig_audio_init();
    if (audio_ok) {
        // ⚠️ La create si CONTROLLA ([[feedback_stack_task_prenotato_per_primo]]).
        if (xTaskCreatePinnedToCore(gig_audio_task, "gig_audio", 4096,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            audio_ok = false;
    }

    // ---- ENCODER EC11 -------------------------------------------------
    // Idempotente (l'ha gia' chiamata `bt_input_begin`), ma porta con se' il
    // ramo d'errore: senza manopola questo gioco non e' giocabile, e «non fa
    // niente» non distingue un filo staccato da un difetto del codice
    // ([[feedback_tasto_esiste_ma_non_arriva]] corollario 3).
    if (!ec11_begin()) {
        char m[96];
        snprintf(m, sizeof m, TR("EC11 KO - MCP23017 NON TROVATO (I2C SDA %d SCL %d)", "EC11 KO - MCP23017 NOT FOUND (I2C SDA %d SCL %d)"),
                 (int)I2C_SDA, (int)I2C_SCL);
        gig_text_direct(40, LCD_V_RES / 2 + 80, m, 0xF800, 2);
        vTaskDelay(pdMS_TO_TICKS(3000));
    }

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

        gig_run_frame();
        gig_render();
        gig_scale();
        gig_flush();
        if (ppa_direct) gig_vol_bar_pannello();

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

// ⭐ Le due voci di menu. L'unica differenza e' da quale cartella della SD si
// legge: il motore, i tempi, la tavolozza e la geometria sono gli stessi.
// ⚠️ Si esce da ogni gioco con `esp_restart()`, quindi `g_cartella` non e' uno
// stato da ripulire: al rientro il modulo riparte da capo
// ([[feedback_init_una_volta_sola_vs_rientro]]).
void gigas_start(void)
{
    g_cartella = "gigas";
    g_titolo   = "GIGAS";
    xTaskCreatePinnedToCore(gig_task, "gigas", 16384, nullptr, 5, nullptr, 1);
}

void gigas2_start(void)
{
    g_cartella = "gigas2";
    g_titolo   = "GIGAS 2";
    xTaskCreatePinnedToCore(gig_task, "gigas2", 16384, nullptr, 5, nullptr, 1);
}

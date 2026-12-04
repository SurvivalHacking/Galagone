// ============================================================================
// nibbler.cpp — NIBBLER (Rock-Ola, 1982) sul CABINATONE.
//
// ⭐⭐ NON E' UN PORTING NUOVO: e' la **trascrizione** di quello che gira su
// SPINNERINO PLUS (`BACKUP SPINNERINO PLUS\SPINNERINO\machines\nibbler\`), a sua
// volta venuto da Files_FULL33 e da GALAGONE P4 ([[feedback_porta_non_riprogettare]]).
// Bus del 6502, i due blitter (sfondo da ROM, primo piano da CGRAM) e il chip
// sonoro snk6502 sono presi VERBATIM, compresi i rappezzi gia' pagati la':
//   - il banco dei caratteri dello SFONDO **forzato a 1** (i tile 0..255 sono
//     riempimenti pieni, i disegni veri stanno da 256 in su);
//   - i **piani di bit SCAMBIATI** su TUTTI E DUE i livelli (`swapcharlayout`):
//     senza, il serpente esce bianco invece che rosso e i muri gialli;
//   - `irq6502_safe()` (non `irq6502()`) al vblank: il collaudo della RAM
//     all'accensione gira con SEI, e un IRQ consegnato a interrupt mascherati
//     lo fa saltare in aria. ⛔ Il core ha DUE api apposta perche' BURNIN'
//     RUBBER usa quella incondizionata per il latch del sonoro: non unificarle.
//
// L'hardware (MAME `src/mame/snk/snk6502.cpp`, letto alla fonte):
//   GAME( 1982, nibbler, 0, nibbler, nibbler, fantasy_state, empty_init, ROT90, ... )
//   void fantasy_state::nibbler(machine_config &config) {
//       fantasy(config);  NIBBLER_SOUND(config.replace(), "snk6502", 0);
//   }
//   e da vanguard(config):
//       M6502(config, m_maincpu, 11.289_MHz_XTAL / 8);            // 1,411 MHz
//       screen.set_raw(11.289_MHz_XTAL / 2, 360, 0, 256, 262, 0, 224);
//   -> un solo 6502, **nessuna CPU sonora** (il chip suona da solo leggendo una
//      ROM di note), quadro visibile **256x224** orizzontale, ROT90.
//   ⚠️ Il socket ic51 della musica sulla PCB vera e' **VUOTO**: Nibbler non ha
//      musica di sottofondo, solo effetti. Non e' un pezzo mancante del porting.
//
// ⛔ Le differenze rispetto al sorgente sono SOLO quelle che l'ambiente impone,
//    e sono CINQUE, tutte dichiarate:
//    1) ⛔⛔ **COLORI**: `nibbler_palette.h` di SPINNERINO ha i valori RGB565
//       **byte-swapped** per il suo display SPI (lo dice la sua intestazione).
//       Il pannello DSI li vuole NATIVI: l'header lo rigenera
//       `romconv_nibbler.py`, che prova lo scambio come UNICA differenza.
//       Stessa trappola di 1942, Bomb Jack e Burnin' Rubber;
//    2) **GEOMETRIA**: niente trasposizione software. Su SPINNERINO
//       `render_row()` ricopiava il quadro pixel per pixel per girarlo; qui lo
//       fa il PPA insieme alla scala. Vedi il blocco «geometria»;
//    3) ⛔⛔ **AUDIO — il passo del tono NON si tocca**, e il perche' e' scritto
//       per esteso nella sezione audio: la costante di SPINNERINO sembra
//       sbagliata e invece e' giusta. Cambia solo l'AVANZAMENTO delle note;
//    4) **CRUNCH** ricampionato 3:4 (24 -> 32 kHz), altrimenti uscirebbe corto
//       e acuto di un terzo;
//    5) INPUT: `bt_get_buttons()` al posto di `input->buttons_get()`.
//
// ⭐ ROM in FLASH: dalla SD arriva **solo il logo del menu**, che legge
//    arcade_menu.cpp. Questo modulo non apre nessun file.
// ============================================================================
// ⚡⚡ L'IDE compila a -Os e qui dentro ci sono l'interprete del 6502 (23.520
// cicli per quadro) e due blitter per pixel che ridisegnano 224x256 punti a ogni
// quadro ([[m68k_ottimizzazioni_cabinatone]] punto 2: la stessa svista era
// costata 10 fps su Batsugun).
#pragma GCC optimize("O2")

#include <Arduino.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_cache.h"
#if __has_include("driver/ppa.h")
  #include "driver/ppa.h"
  #define NIB_HAS_PPA 1
#else
  #define NIB_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "audio_pce.h"
#include "nibbler.h"

#include "machines/nibbler/nibbler_dipswitches.h"
#include "machines/nibbler/nibbler_rom.h"      // [36864]  $3000-$BFFF
#include "machines/nibbler/nibbler_gfx.h"      // [8192]   caratteri dello sfondo
#include "machines/nibbler/nibbler_snd_rom.h"  // [6144]   ROM delle NOTE (non campioni)
#include "machines/nibbler/nibbler_palette.h"  // 64 voci RGB565 NATIVE
#include "machines/nibbler/nibbler_crunch.h"   // campione a 32 kHz

extern jd9165_lcd lcd;

#define B_LEFT  0x01
#define B_RIGHT 0x02
#define B_UP    0x04
#define B_DOWN  0x08
#define B_FIRE  0x10
#define B_START 0x20
#define B_COIN  0x40
#define B_EXTRA 0x80

// ============================================================ core 6502
// ⭐⭐ IL CORE STA IN UN **namespace**, e non e' un vezzo: `fake6502.c`
// definisce simboli globali (`m6502_pc`, `clockticks6502`, `exec6502`, ...) ed
// e' gia' `#include`-ato dentro `brubber.cpp`, che lo possiede. Due copie a
// livello globale sarebbero venti simboli duplicati al link.
// Chiuderlo in `namespace nb6502` da' a questa copia un suo insieme di nomi
// senza toccare una riga di Burnin' Rubber, che funziona
// ([[feedback_una_modifica_per_flash]]: la modifica richiesta non deve
// riprogettare cio' che gira).
// ⚠️ Sta QUI, prima di tutto il resto, e non in mezzo al file: cosi' l'harness
// `mk_nibtest.py` puo' estrarre le sezioni del gioco e metterci in mezzo la
// propria SPIA sul bus, senza toccare una riga di questo file.
// ⚠️ `<stdio.h>` e `<stdint.h>` che il core include sono gia' entrati sopra:
// le loro guardie li rendono vuoti qui dentro, quindi nessun tipo di sistema
// finisce nel namespace.
static uint8_t nib_rd(uint16_t a);
static void    nib_wr(uint16_t a, uint8_t v);
static uint8_t nib_op(uint16_t a);

// ⛔⛔ E QUESTA COPIA NON VA IN IRAM. `fake6502.c` marca **75 funzioni** con
// `IRAM_ATTR`, e su questa scheda la IRAM esce dalla stessa RAM interna da
// ~305 KB che serve ai framebuffer e ai buffer DMA dell'audio: duplicarla
// sarebbe un prelievo permanente **a carico di TUTTI i giochi**, esattamente il
// difetto a orologeria di [[feedback_audio_muto_e_ram_interna]] (Ghouls e'
// ammutolito senza che il suo codice cambiasse). Nibbler ha UNA sola CPU a
// 1,4 MHz — 23.520 cicli per quadro contro i 20.833 delle DUE di Burnin'
// Rubber, che gia' gira — quindi l'interprete puo' stare in flash con la sua
// cache. Se un giorno servissero fps, e' questo `#define` da togliere.
//
// ⭐⭐ MISURATO, non stimato — e la misura ha corretto il modo di misurare.
// Compilando le due varianti e leggendo le SEZIONI dell'ELF
// (`riscv32-esp-elf-size -A`):
//        `.iram0.text`   senza IRAM_ATTR  80.948     con IRAM_ATTR  87.262
// cioe' **6.314 byte di RAM interna in meno, per sempre e per tutti**.
// ⛔⛔ La riga «Le variabili globali usano N byte» del compilatore da' lo
// STESSO numero (132.728) nei due casi: conta `.dram0/1.bss + .data` e **NON
// vede la IRAM**. Chi si fidasse solo di quella riga concluderebbe che
// `IRAM_ATTR` e' gratis. Non lo e': va guardata `.iram0.text`.
#undef IRAM_ATTR
#define IRAM_ATTR

// ⭐⭐ QUESTA COPIA DEL CORE LA USA ANCHE FANTASY (2026-09-27), stessa scheda
// snk6502. Una terza copia costerebbe ~48 byte di GLOBALI (le variabili della
// CPU), e i globali non devono salire ([[feedback_pce_lento_globali_soglia_vram]]).
// Il bus passa quindi da UN puntatore (4 byte), che per Nibbler punta alle SUE
// tre funzioni di sempre: il comportamento di Nibbler e' identico per
// costruzione. Fantasy lo reindirizza al proprio bus quando parte; fra un gioco
// e l'altro c'e' `esp_restart()`, quindi non c'e' nessuno stato da restituire.
// Dichiarazioni in `snk6502_cpu.h`.
#include "snk6502_cpu.h"
static const Snk6502Bus NIB_6502_BUS = { nib_rd, nib_wr, nib_op };
const Snk6502Bus *snk6502_bus = &NIB_6502_BUS;

namespace nb6502 {
uint8_t read6502(uint16_t a)             { return ::snk6502_bus->rd(a); }
void    write6502(uint16_t a, uint8_t v) { ::snk6502_bus->wr(a, v); }
uint8_t opread6502(uint16_t a)           { return ::snk6502_bus->op(a); }
#include "cpus/m6502/fake6502.c"
}

// ---------------------------------------------------------------- geometria
// Dalla fonte, non dal gioco accanto ([[feedback_costante_del_primo_caso]]):
//   screen.set_raw(11.289_MHz_XTAL / 2, 360, 0, 256, 262, 0, 224);
//   GAME( 1982, nibbler, ... ROT90 ... )
// cioe' visibile **256x224 orizzontale**, ROT90 -> **224x256 verticale**.
//
// ⭐ Il pixel NON e' quadro. Il tubo e' 4:3 e ci stanno 256 campioni in
// larghezza e 224 in altezza (256/224 = 1,143, non 1,333), quindi girato il
// giocatore vede un 3:4 con 224 campioni in larghezza e 256 in altezza.
// Servono **due scale diverse**, e il vincolo del PPA le determina in modo
// UNICO: le scale sono multipli di 1/16, e perche' il rapporto finale sia
// esattamente 3/4 serve (224a)/(256b) = 3/4 -> b = 7a/6, cioe' `a` multiplo
// di 6. Le uniche due possibilita' che stanno nel pannello sono:
//     a = 42 -> b = 49 :  588 x 784   <- scelta
//     a = 48 -> b = 56 :  672 x 896   -> 672 > 600, non ci sta
// Sono le stesse scale di COMMANDO e GYRUSS, ma qui NON sono copiate da li':
// ci si arriva dal `set_raw` di Nibbler. (Se fossero copiate senza il conto
// sarebbe la svista di MOTORACE, che ha 256x240 e vuole 37/16 e 53/16.)
#define NIB_W 224                // il quadro nativo, gia' VERTICALE
#define NIB_H 256
#define NIB_ROWS 32              // 32 strisce da 8 righe
#define NIB_COLS 28              // 28 colonne di caratteri

#define NIB_PANNELLO_GIRATO 1
#if NIB_PANNELLO_GIRATO
  #define NIB_ROT_PPA PPA_SRM_ROTATION_ANGLE_270
  #define GW    784                     // 256 x 3,0625 (49/16) — asse X del gioco
  #define GH    588                     // 224 x 2,625  (42/16) — asse Y del gioco
#else
  #define NIB_ROT_PPA PPA_SRM_ROTATION_ANGLE_0
  #define GW    448                     // 224 x 2,0
  #define GH    512                     // 256 x 2,0
#endif
#define NIB_OX ((LCD_H_RES - GW) / 2)
#define NIB_OY ((LCD_V_RES - GH) / 2)

#define FRAME_US 16667                  // 60 Hz

// 6502 a 11,289 MHz / 8 = 1.411.125 Hz, diviso 60 quadri.
#define NIB_CYCLES_PER_FRAME 23520

// ── La RAM del gioco: tutto lineare da $0000 a $1FFF, come nel sorgente ──
#define NIB_MEM_RAM     0x0000  // $0000-$03FF  1 KB  RAM di lavoro
#define NIB_MEM_VRAM2   0x0400  // $0400-$07FF  1 KB  codici del PRIMO PIANO
#define NIB_MEM_VRAM    0x0800  // $0800-$0BFF  1 KB  codici dello SFONDO
#define NIB_MEM_CRAM    0x0C00  // $0C00-$0FFF  1 KB  attributi di colore
#define NIB_MEM_CGRAM   0x1000  // $1000-$1FFF  4 KB  generatore di caratteri
#define NIB_MEM_TOTAL   0x2000

// ---------------------------------------------------------------- audio: costanti
// ⛔⛔⛔ IL PASSO DEL TONO NON SI TOCCA — ed e' la cosa piu' importante di
// questo file. La costante di SPINNERINO e' **698880** con accanto il commento
// «Output 24kHz: step = 32000*8*65536/24000». Sembra la classica costante del
// primo caso da ritarare per i 32 kHz ([[feedback_costante_del_primo_caso]]) —
// e invece NO:
//   · MAME fa `set_music_freq(43000)` -> `sample_rate = 43000*8/SR * 65536`,
//     cioe' la frequenza fisica e' **21500/(256-nota) Hz**;
//   · chi scrisse il blocco per FULL33 uso' **32000** al posto di 43000: a
//     24 kHz gli usciva 15.996/(256-nota), il **25% sotto**;
//   · SPINNERINO ha poi copiato la stessa costante su un'uscita a **32 kHz**,
//     cioe' l'ha alzata di 4/3 — e 43000/32000 e' 1,34375, quasi esattamente
//     4/3. **I due errori si annullano**: 21.328 contro 21.500, **-0,8%**
//     (13 centesimi di semitono, inudibile).
// 👉 «Correggere» il 698880 per i 32 kHz avrebbe sbagliato del 33%. E' la
//    trappola dei DUE errori che si compensano ([[feedback_no_debug_static_only]],
//    corollario Mazinger). Qui la costante e' scritta come la FORMULA della
//    fonte, cosi' resta giusta a qualunque sample rate e nessuno la ritocca piu'.
#define AUD_RATE    PCE_SAMPLERATE       // 32000, clock dell'I2S/ES8311
#define AUD_CHUNK   64

// MAME: sample_rate = double(freq * 8) / SAMPLE_RATE * FRAC_ONE, freq = 43000.
// A 32 kHz fa 704512; SPINNERINO aveva 698880, cioe' -0,8%.
#define NIB_STEP_SCALE ((uint32_t)((43000ULL * 8 * 65536) / AUD_RATE))

// ⭐ AVANZAMENTO DELLE NOTE — questo invece si corregge, con la fonte in mano.
// MAME `fantasy_sound_device::device_reset()` fa `set_music_clock(1 / 41.6)`,
// cioe' il passo lungo la ROM avanza **41,6 volte al secondo**. Il porting di
// partenza usa 60 Hz («compromesso storico», scritto nella memoria del progetto
// [[fantasy_port]] punto 7, dove per Fantasy erano gia' serviti i 41,6 esatti):
// gli effetti correvano il **44% troppo veloci**.
// A 32 kHz: 32000 / 41,6 = 769 campioni.
#define NIB_TONE_EXPIRE (AUD_RATE * 10 / 416)
#define NIB_TONE_EXPIRE_VECCHIO (AUD_RATE / 60)   // 533 = i 60 Hz di SPINNERINO

// Il rumore della "bomba" (bit 7 di $2100) e' un circuito discreto LM339+RC:
// qui e' rumore con inviluppo, lungo 250 ms come nel sorgente (che a 24 kHz
// contava 6000 campioni).
#define NIB_BOMB_LEN (AUD_RATE / 4)

// ⭐ GUADAGNO, MISURATO sul WAV dell'harness e non scelto a occhio: le tre voci
// sommate arrivano a poche centinaia di unita' (la forma d'onda e' +-240), e su
// questa console il volume lo fa il registro del DAC ES8311, non un
// moltiplicatore nel mix. Vedi `mk_nibtest.py tono`.
#define NIB_GAIN        12
#define NIB_CRUNCH_GAIN 40

// ── chip sonoro snk6502: tre voci a forma d'onda ──
#define NIB_NUM_VOICES 3
struct nibbler_voice {
    unsigned int base, offset, mask, sample_cur, sample_step;
    short form[16];
    bool  mute;
};

static uint8_t  *memory = nullptr;
static uint16_t *fb = nullptr, *gamebuf = nullptr;
static size_t    fb_sz = 0, gb_sz = 0;
static void     *panel_fb = nullptr;
#if NIB_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
static bool ppa_ok = false;
#endif
static bool ppa_direct = false;

// ---------------------------------------------------------- stato della scheda
static bool     coin_prev = false;
static uint8_t  coin_impulse = 0;   // PORT_IMPULSE(1): il bit resta alto 2 quadri
static uint8_t  scroll_x = 0;       // $2200 (Nibbler non lo usa, il sorgente si')
static uint8_t  scroll_y = 0;       // $2300
static uint8_t  ctrl_reg = 0;       // $2103: bit 0-2 colore di fondo, bit 3 banco,
                                    //        bit 4-6 voce 2, bit 7 ribaltamento
static uint8_t  game_started = 0;
static uint16_t *rt = nullptr;      // base della striscia in disegno

// ⚠️ Letti dal task AUDIO mentre il task del gioco li scrive: e' lo stesso
// schema del sorgente, che gira su hardware. Le scritture sono parole singole,
// quindi non ci sono stati a meta'. `crunch_pos` e' l'unico `volatile`: e' un
// innesco a un colpo che passa da un task all'altro, e il compilatore non deve
// tenerselo in un registro ([[spinnerino_volume_multicore_race]]).
static nibbler_voice   voices[NIB_NUM_VOICES];
static unsigned int    bomb_active = 0;
static bool            bomb_prev = false;
static bool            sound0_stop_on_rollover = false;
static volatile int    crunch_pos = -1;   // -1 = fermo

// ⭐ CONTATORE DI COLLAUDO, non di debug: dice se il gioco tocca MAI il bit 3
// di $2103 (il banco dei caratteri), che qui e' forzato a 1. Se restasse a
// zero, il rappezzo del sorgente e' provato equivalente all'hardware; se
// salisse, il forzamento e' sbagliato. Lo legge l'harness, non il device
// ([[feedback_chip_finto_risponde_bugia]]: uno stub va MISURATO, non creduto).
static unsigned long ctrl_bit3_alto = 0;

static void nib_build_waveform(int channel, int mask);

// ============================================================ bus 6502
static uint8_t nib_rd(uint16_t a)
{
    // RAM + VRAM + CRAM + CGRAM: tutto lineare fino a $1FFF
    if (a < 0x2000) return memory[a];

    // ⚠️ TUTTE le porte d'ingresso di Nibbler sono **ATTIVE ALTE** (MAME:
    // `PORT_BIT(0x10, IP_ACTIVE_HIGH, ...)`), a riposo 0x00. Metterle a 0xFF
    // come su quasi ogni altro arcade accenderebbe anche il bit 4 del DSW,
    // cioe' il MODO COLLAUDO, e il gioco non partirebbe mai.
    if (a >= 0x2104 && a <= 0x2107) {
        const uint8_t k = bt_get_buttons();
        switch (a) {
        case 0x2104: {                       // IN0: joystick a 4 direzioni
            uint8_t v = 0x00;
            if (k & B_DOWN)  v |= 0x10;
            if (k & B_UP)    v |= 0x20;
            if (k & B_RIGHT) v |= 0x40;
            if (k & B_LEFT)  v |= 0x80;
            return v;
        }
        case 0x2105: return 0x00;            // IN1: secondo giocatore (cocktail)
        case 0x2106: return NIBBLER_DSW;     // DSW: 0x00 = 3 vite, 1 gettone
        case 0x2107: {                       // IN2
            uint8_t v = 0x00;
            if (coin_impulse > 0)  v |= 0x02;   // COIN1, a impulso
            if (k & B_START)       v |= 0x80;   // START1
            return v;
        }
        }
    }

    if (a >= 0x3000 && a < 0xC000) return nibbler_rom[a - 0x3000];
    // ROM_RELOAD( 0xf000, 0x1000 ) di g-0960-53, che sta a 0x8000 nella regione
    // -> 0x8000 - 0x3000 = 0x5000 dentro il nostro array. Sono i vettori.
    if (a >= 0xF000)               return nibbler_rom[0x5000 + (a - 0xF000)];
    return 0xFF;
}

static void nib_wr(uint16_t a, uint8_t v)
{
    if (a < 0x2000) {
        memory[a] = v;
        if (a >= 0x0400 && a <= 0x0BFF) game_started = 1;
        return;
    }
    if (a <= 0x2001) return;      // MC6845: puro temporizzatore video, si ignora

    // ── chip sonoro (MAME `fantasy_sound_device::sound_w`, casi 0..3) ──
    if (a == 0x2100) {
        voices[0].base = (v & 0x07) << 8;
        voices[0].mask = 0xFF;
        sound0_stop_on_rollover = false;
        if (v & 0x08) voices[0].mute = false;
        else { voices[0].offset = voices[0].base; voices[0].mute = true; }
        if (v & 0x10) voices[2].mute = false;
        else { voices[2].offset = 0; voices[2].mute = true; }
        // bit 7: FANTASY_BOMB_EN, un circuito discreto -> rumore a inviluppo
        const bool bomb_now = (v & 0x80) != 0;
        if (bomb_now && !bomb_prev) bomb_active = NIB_BOMB_LEN;
        bomb_prev = bomb_now;
        return;
    }
    if (a == 0x2101) {
        const unsigned int nb = 0x0800 + ((v & 0x07) << 8);
        voices[1].base = nb;
        voices[1].mask = 0xFF;
        if (v & 0x08) {
            voices[1].mute = false;
            // ⭐ Il "crunch" (il serpente che mangia) e' un circuito DISCRETO che
            // MAME non emula: si suona un campione registrato, con lo stesso
            // innesco del porting P4 — sbloccaggio della voce 1 sul banco 1.
            if (nb == 0x0900) crunch_pos = 0;
        } else {
            voices[1].mute = true;
            voices[1].offset = 0;
        }
        return;
    }
    if (a == 0x2102) {
        // ⚠️ Per la voce 0 MAME rimescola i bit 1 e 2 prima di costruire l'onda.
        const int mask0 = (v & 0x9) | ((v & 2) << 1) | ((v & 4) >> 1);
        nib_build_waveform(0, mask0);
        nib_build_waveform(1, (v >> 4) & 0x0F);
        return;
    }
    if (a == 0x2103) {
        ctrl_reg = v;
        if (v & 0x08) ctrl_bit3_alto++;
        voices[2].base = 0x1000 + ((v & 0x70) << 4);
        voices[2].mask = 0xFF;
        return;
    }
    if (a == 0x2200) { scroll_x = v; return; }
    if (a == 0x2300) { scroll_y = v; return; }
    if (a == 0x2400) return;      // sintesi vocale: Nibbler non la usa
    // le scritture in ROM sono innocue sull'hardware vero
}

// Nibbler non ha gli opcode cifrati: il fetch e' una lettura normale.
static uint8_t nib_op(uint16_t a) { return nib_rd(a); }

// ============================================================ disegno
// ⭐ I due blitter sono presi VERBATIM dal sorgente. L'unica differenza e' che
// scrivono in `fb` (che QUI e' il quadro nativo, senza trasposizione a valle) e
// che `pgm_read_*` diventa un accesso diretto: sul P4 non c'e' PROGMEM.
//
// Rotazione ROT90, gia' cotta nei blitter (display 28 colonne x 32 righe,
// gioco 32 colonne x 28 righe):
//   x_gioco = riga_display          y_gioco = 27 - colonna_display
//   dentro il tile: gpx = dy        gpy = 7 - dx

// ── SFONDO: codici in VRAM $0800, disegno dalla ROM `nibbler_gfx`.
static void nib_blit_bg_tile(short row, int col)
{
    const int game_x = row;
    const int game_y = 27 - col;
    const int offs = game_y * 32 + game_x;

    // ⚠️ BANCO FORZATO A 1. MAME fa `code = videoram[i] + 256 * charbank`, col
    // banco dal bit 3 di $2103; i tile 0..255 di questa ROM sono riempimenti
    // pieni e i disegni veri stanno da 256 in su. Il sorgente che gira lo forza,
    // e `ctrl_bit3_alto` (letto dall'harness) dice se il gioco tocca mai quel
    // bit: finche' resta ZERO, il rappezzo e' provato equivalente.
    const int code = memory[NIB_MEM_VRAM + offs] + 256;
    const uint8_t attr = memory[NIB_MEM_CRAM + offs];
    const uint8_t bank = (attr >> 3) & 0x07;      // MAME: (colorram & 0x38) >> 3

    // ⛔ PIANI SCAMBIATI (`swapcharlayout`): bp0 dal secondo mezzo della ROM.
    // Senza lo scambio i muri escono gialli invece che bianchi.
    uint8_t bp0[8], bp1[8];
    for (int i = 0; i < 8; i++) {
        bp0[i] = nibbler_gfx[0x1000 + code * 8 + i];
        bp1[i] = nibbler_gfx[code * 8 + i];
    }

    const unsigned short *pal = &nibbler_palette[32 + bank * 4];
    uint16_t *p = rt + col * 8;
    for (int dy = 0; dy < 8; dy++, p += (NIB_W - 8)) {
        const int gpx = dy;
        for (int dx = 0; dx < 8; dx++, p++) {
            const int gpy = 7 - dx;
            const uint8_t pen = ((bp0[gpy] >> (7 - gpx)) & 1)
                              | (((bp1[gpy] >> (7 - gpx)) & 1) << 1);
            *p = pal[pen];
        }
    }
}

// ── PRIMO PIANO: codici in VRAM2 $0400, disegno dalla CGRAM (RAM, cambia a
//    ogni partita). Il pen 0 e' TRASPARENTE: sotto si vede lo sfondo.
static void nib_blit_fg_tile(short row, int col)
{
    const int game_x = row;
    const int game_y = 27 - col;
    const int offs = game_y * 32 + game_x;
    const uint8_t code = memory[NIB_MEM_VRAM2 + offs];
    const uint8_t attr = memory[NIB_MEM_CRAM + offs];
    const uint8_t bank = attr & 0x07;             // MAME: colorram & 0x07

    // ⛔ Anche qui i piani sono SCAMBIATI: bp0 dal secondo mezzo della CGRAM.
    // Senza lo scambio il serpente esce bianco invece che rosso.
    const uint8_t *bp0 = memory + NIB_MEM_CGRAM + 0x800 + code * 8;
    const uint8_t *bp1 = memory + NIB_MEM_CGRAM + code * 8;

    const unsigned short *pal = &nibbler_palette[bank * 4];
    uint16_t *p = rt + col * 8;
    for (int dy = 0; dy < 8; dy++, p += (NIB_W - 8)) {
        const int gpx = dy;
        for (int dx = 0; dx < 8; dx++, p++) {
            const int gpy = 7 - dx;
            const uint8_t pen = ((bp0[gpy] >> (7 - gpx)) & 1)
                              | (((bp1[gpy] >> (7 - gpx)) & 1) << 1);
            if (pen == 0) continue;               // trasparente
            *p = pal[pen];
        }
    }
}

// ⭐ Niente `memset(fb)` prima: il blitter dello SFONDO e' OPACO e copre
// esattamente 28 colonne x 32 righe x 8 px = 224x256, cioe' tutto il quadro.
// Il sorgente azzerava il buffer perche' li' serviva alla trasposizione; qui
// sarebbero 114 KB di scritture buttate a ogni quadro. Che la copertura sia
// completa non e' un ragionamento: e' provato dal confronto col titolo MAME,
// che darebbe 0 pixel diversi solo se ogni punto viene scritto.
static void nib_render(void)
{
    for (short srow = 0; srow < NIB_ROWS; srow++) {
        rt = fb + (size_t)srow * 8 * NIB_W;
        for (int col = 0; col < NIB_COLS; col++) nib_blit_bg_tile(srow, col);
        for (int col = 0; col < NIB_COLS; col++) nib_blit_fg_tile(srow, col);
    }
}

// ⛔⛔ La barra del volume va nella BANDA NERA del pannello, in pixel di
// PANNELLO e non di gioco. Stessa funzione e stesse misure di Time Pilot, 1942,
// MotoRace, Pac-Man, Bomb Jack, Commando e Burnin' Rubber.
static void nib_vol_bar_pannello(void)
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

// ============================================================ audio: snk6502
// Tre voci a forma d'onda che leggono una ROM di NOTE (non di campioni): ogni
// byte e' un divisore, il chip cammina lungo la ROM e cosi' nasce la melodia.
// Il porting e' quello di SPINNERINO, riga per riga.
//
// Le costanti stanno in testa al file, nel blocco «audio: costanti»: il passo
// del tono, l'avanzamento a 41,6 Hz, la durata della bomba e i due guadagni.
static bool     audio_ok = false;
static int16_t *aud_out = nullptr;

// build_waveform di MAME (snk6502_sound_device::build_waveform): da una maschera
// di 4 bit costruisce i 16 campioni di una forma d'onda.
static void nib_build_waveform(int channel, int mask)
{
    int bit0 = 0, bit1 = 0, bit2 = 0, bit3 = 0;
    if ((mask & 1) || (mask & 2))      bit3 = 8;
    else if (mask & 4)                 bit3 = 4;
    else if (mask & 8)                 bit3 = 2;
    if (mask & 4)                      bit2 = 8;
    else if ((mask & 2) || (mask & 8)) bit2 = 4;
    if (mask & 8)                      bit1 = 8;
    else if (mask & 4)                 bit1 = 4;
    else if (mask & 2)                 bit1 = 2;
    bit0 = bit1 >> 1;
    if (bit0 + bit1 + bit2 + bit3 < 16) { bit0 <<= 1; bit1 <<= 1; bit2 <<= 1; bit3 <<= 1; }
    const int base = (bit0 + bit1 + bit2 + bit3 + 1) / 2;
    for (int i = 0; i < 16; i++) {
        const int data = ((i & 1) ? bit0 : 0) + ((i & 2) ? bit1 : 0)
                       + ((i & 4) ? bit2 : 0) + ((i & 8) ? bit3 : 0);
        voices[channel].form[i] = (short)((data - base) * 16);
    }
}

static void nib_audio_reset(void)
{
    for (int i = 0; i < NIB_NUM_VOICES; i++) {
        voices[i].base = 0; voices[i].offset = 0; voices[i].mask = 0xFF;
        voices[i].sample_cur = 0; voices[i].sample_step = 0; voices[i].mute = true;
        for (int j = 0; j < 16; j++) voices[i].form[j] = 0;
    }
    // forme d'onda di riposo, o si resta muti finche' il gioco non scrive $2102
    nib_build_waveform(0, 0xF);
    nib_build_waveform(1, 0xF);
    nib_build_waveform(2, 0xF);
    bomb_active = 0; bomb_prev = false; sound0_stop_on_rollover = false;
    crunch_pos = -1;
}

// un blocco: e' il pezzo che l'harness chiama direttamente per il WAV
static void nib_audio_block(void)
{
    // MAME `validate_tone_channel`: il passo si rilegge dalla ROM a ogni giro.
    for (int v = 0; v < NIB_NUM_VOICES; v++) {
        unsigned int step = 0;
        if (!voices[v].mute) {
            const unsigned int idx = (voices[v].base + voices[v].offset) & 0x1FFF;
            if (idx < 6144) {
                const uint8_t nota = nibbler_snd_rom[idx];
                if (nota != 0xFF) {                      // 0xFF = silenzio
                    const int div = 256 - (int)nota;
                    if (div > 0) step = NIB_STEP_SCALE / (unsigned int)div;
                }
            }
        }
        voices[v].sample_step = step;
    }

    static int      avanzamento = 0;
    static uint32_t bomb_lfsr = 0x12345;

    for (int i = 0; i < AUD_CHUNK; i++) {
        int sum = 0;
        for (int v = 0; v < NIB_NUM_VOICES; v++) {
            if (voices[v].mute || !voices[v].sample_step) continue;
            voices[v].sample_cur += voices[v].sample_step;
            const unsigned int sc = voices[v].sample_cur;
            const int i0 = (sc >> 16) & 15, i1 = (i0 + 1) & 15;
            const int fr = sc & 0xFFFF;
            const int a = voices[v].form[i0], b = voices[v].form[i1];
            sum += (a * (65536 - fr) + b * fr) >> 16;
        }
        if (bomb_active > 0) {
            const uint32_t bit = ((bomb_lfsr >> 0) ^ (bomb_lfsr >> 3)) & 1;
            bomb_lfsr = (bomb_lfsr >> 1) | (bit << 16);
            const int decay = (int)(bomb_active * 800 / NIB_BOMB_LEN);
            sum += (bomb_lfsr & 1) ? decay : -decay;
            bomb_active--;
        }
        int v16 = sum * NIB_GAIN;
        if (crunch_pos >= 0 && crunch_pos < NIBBLER_CRUNCH_LEN) {
            v16 += (int)nibbler_crunch[crunch_pos] * NIB_CRUNCH_GAIN;
            crunch_pos++;
            if (crunch_pos >= NIBBLER_CRUNCH_LEN) crunch_pos = -1;
        }
        if (v16 >  32767) v16 =  32767;
        if (v16 < -32768) v16 = -32768;
        aud_out[i * 2] = aud_out[i * 2 + 1] = (int16_t)v16;    // il chip e' MONO
    }

    // il passo lungo la ROM delle note: 41,6 Hz (MAME set_music_clock(1/41.6))
    avanzamento += AUD_CHUNK;
    while (avanzamento >= NIB_TONE_EXPIRE) {
        avanzamento -= NIB_TONE_EXPIRE;
        for (int v = 0; v < NIB_NUM_VOICES; v++) {
            if (voices[v].mute) continue;
            voices[v].offset = (voices[v].offset + 1) & voices[v].mask;
            if (v == 0 && voices[v].offset == 0 && sound0_stop_on_rollover)
                voices[v].mute = true;
        }
    }

    audio_pce_write(aud_out, AUD_CHUNK);
}

static void nib_audio_init(void)
{
    aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!aud_out) return;
    nib_audio_reset();
    audio_pce_begin();
    audio_ok = true;
}

static void nib_audio_task(void *arg) { (void)arg; for (;;) nib_audio_block(); }

// ============================================================ scala + blit
static void nib_scale(void)
{
#if NIB_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};
        op.in.buffer          = fb;
        op.in.pic_w           = NIB_W; op.in.pic_h   = NIB_H;
        op.in.block_w         = NIB_W; op.in.block_h = NIB_H;
        op.in.block_offset_x  = 0;     op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? NIB_OX : 0;
        op.out.block_offset_y = direct ? NIB_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = NIB_ROT_PPA;
#if NIB_PANNELLO_GIRATO
        // ⚠️ Con la rotazione di 90/270 gli assi si SCAMBIANO: la scala X va
        // riferita a GH e la Y a GW ([[ppa_srm_ordine_operazioni]]).
        op.scale_x            = (float)GH / (float)NIB_W;    // 588/224 = 2,625
        op.scale_y            = (float)GW / (float)NIB_H;    // 784/256 = 3,0625
#else
        op.scale_x            = (float)GW / (float)NIB_W;
        op.scale_y            = (float)GH / (float)NIB_H;
#endif
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) { ppa_direct = direct; return; }
        ppa_ok = false;
    }
#endif
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)NIB_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)NIB_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)y * ystep) >> 16) * NIB_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void nib_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(NIB_OX, NIB_OY, NIB_OX + GW, NIB_OY + GH, gamebuf);
}

// ============================================================ esecuzione CPU
// ⭐ Una sola CPU. L'IRQ arriva all'inizio del ritorno di quadro (MAME mette il
// VBLANK dopo le righe visibili: 224 su 262 = 85,5% del quadro), l'NMI solo dal
// gettone, sul FRONTE.
// ⛔ `irq6502_safe()` e non `irq6502()`: il collaudo della RAM all'accensione
// gira mascherato (SEI/CLI) e un IRQ consegnato li' lo manderebbe fuori strada.
static void nib_run_frame(void)
{
    nb6502::clockticks6502 = 0;
    nb6502::clockgoal6502  = 0;

    const int visibili = (NIB_CYCLES_PER_FRAME * 224) / 262;   // ~20102
    const int ritorno  = NIB_CYCLES_PER_FRAME - visibili;      // ~3418

    nb6502::exec6502(visibili);
    nb6502::irq6502_safe();
    nb6502::exec6502(ritorno);

    // Gettone: PORT_IMPULSE(1) sul bit, piu' l'NMI sul fronte di discesa->salita.
    const uint8_t k = bt_get_buttons();
    if ((k & B_COIN) && !coin_prev) {
        nb6502::nmi6502();
        coin_impulse = 2;          // due quadri di margine sul rimbalzo
    }
    coin_prev = (k & B_COIN) != 0;
    if (coin_impulse > 0) coin_impulse--;
}

// ============================================================ task
// ⭐ IL CONTO DELLA RAM INTERNA, scritto PRIMA di flashare
// ([[feedback_audio_muto_e_ram_interna]]): l'heap interno vero e' ~305 KB.
//     stack di questo task            16.384
//     stack del task audio             4.096   (prenotato per PRIMO fra i due)
//     memory[] (RAM emulata)           8.192
//     aud_out                            256
//     fb (224x256x2)                 114.688   <- l'unico con ripiego in PSRAM
//     ------------------------------------------
//                                    143.616 byte su ~305.000
// ⭐ I 114 KB del framebuffer sono **la taglia di BLACK TIGER**, che su questa
// scheda gira a 60 fps proprio perche' ci sta in RAM interna: sopra i ~120 KB
// il quadro si paga due volte, a scriverlo e a riversarlo
// ([[feedback_ottimizzare_contando_accessi]], caso POPEYE).
//
// ⭐ COSTO MISURATO del porting sul binario intero (compilato prima e dopo):
//     flash            8.564.874 -> 8.643.806   (+78.932, 54% di 15 MB)
//     variabili globali  132.464 ->   132.728   (**+264 byte**)
//     `.iram0.text`       80.948 ->    80.948   (invariata, vedi il blocco IRAM)
// I 264 byte sono lo stato del modulo; i 79 KB di flash sono quasi tutti dati
// (ROM 36.864 + grafica 8.192 + note 6.144 + crunch 11.200).
static void nib_task(void *arg)
{
    (void)arg;
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)NIB_W * NIB_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();

    memory = (uint8_t *)heap_caps_calloc(1, NIB_MEM_TOTAL, MALLOC_CAP_INTERNAL);
    if (!memory) esp_restart();

    scroll_x = scroll_y = 0;
    ctrl_reg = 0; ctrl_bit3_alto = 0;
    coin_prev = false; coin_impulse = 0; game_started = 0;

#if NIB_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    nb6502::clockticks6502 = 0;
    nb6502::clockgoal6502  = 0;
    nb6502::reset6502();

    bt_input_begin();

    // ⛔⛔⛔ L'AUDIO PRIMA DEL FRAMEBUFFER ([[feedback_audio_muto_e_ram_interna]])
    nib_audio_init();
    if (audio_ok) {
        // ⚠️ La create si CONTROLLA ([[feedback_stack_task_prenotato_per_primo]]).
        if (xTaskCreatePinnedToCore(nib_audio_task, "nib_audio", 4096,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            audio_ok = false;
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

        nib_run_frame();
        nib_render();
        nib_scale();
        nib_flush();
        if (ppa_direct) nib_vol_bar_pannello();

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

void nibbler_start(void)
{
    xTaskCreatePinnedToCore(nib_task, "nibbler", 16384, nullptr, 5, nullptr, 1);
}

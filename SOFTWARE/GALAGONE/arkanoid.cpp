// ============================================================================
// arkanoid.cpp — ARKANOID (Taito 1986) sul CABINATONE, set bootleg «arkangc».
//
// ⭐⭐ NON E' UN PORTING NUOVO: e' la **trascrizione** di quello che gira su
// SPINNERINO PLUS (`BACKUP SPINNERINO PLUS\SPINNERINO\machines\arkanoid\`).
// Bus del Z80 e i due blitter (tile 8x8 a 3 piani, sprite 8x16 = due caratteri
// impilati) sono presi VERBATIM ([[feedback_porta_non_riprogettare]]), compresi
// i rappezzi gia' pagati la':
//   - `$D008` in LETTURA torna **0x00** (per arkangc MAME installa
//     `arkanoid_bootleg_d008_r`, e con `m_bootleg_cmd` sempre 0 la risposta e' 0);
//   - `$F000` e `$F002` tornano **0x00**, il resto di $F000-$FFFF e' bus aperto
//     (0xFF) — il commento di MAME dice che serve a non morire di colpo
//     all'ultimo livello;
//   - `$D00C` bit 6 fisso a 1 e bit 7 fisso a 0: sono i due semafori dell'MCU,
//     che nel bootleg non c'e'.
//
// L'hardware, letto alla FONTE (MAME `src/mame/taito/arkanoid.cpp`, master):
//   void arkanoid_state::arkanoid(machine_config &config) {
//       Z80(config, m_maincpu, 12_MHz_XTAL/2);                        // 6 MHz
//       m_screen->set_raw(12_MHz_XTAL/2, 384, 0, 256, 264, 16, 240);
//       m_screen->screen_vblank().set_inputline(m_maincpu, 0, HOLD_LINE);
//       PALETTE(config, m_palette, palette_device::RGB_444_PROMS, "proms", 512);
//       ym2149_device &aysnd(YM2149(config, "aysnd", 12_MHz_XTAL/4));  // 3 MHz
//       aysnd.set_flags(AY8910_SINGLE_OUTPUT | YM2149_PIN26_LOW);
//   }
//   void arkanoid_state::bootleg(machine_config &config) {
//       arkanoid(config);
//       m_maincpu->set_addrmap(AS_PROGRAM, &arkanoid_state::bootleg_map);
//       config.device_remove("mcu");            // <- toglie SOLO l'MCU 68705
//   }
// cioe' UN Z80 a 6 MHz, UNO YM2149 a 3 MHz, quadro visibile **256x224**
// (le righe 0..15 sono blanking: sono i 2 tile row che il renderer salta),
// e ROT90 (ADB `query_mame arkangc`: "256x224px R90", Vertical).
//
// ⛔ Le differenze rispetto al sorgente sono SOLO quelle che l'ambiente impone,
//    e sono CINQUE, tutte dichiarate:
//    1) ⛔⛔ **COLORI**: `arkanoid_palette.h` di SPINNERINO e' **byte-swapped**
//       per il suo display SPI (0x00F8 = il rosso scritto al contrario). Il
//       pannello DSI li vuole NATIVI: l'header lo rigenera
//       `romconv_arkanoid.py`, che in `--verifica` rimette lo scambio e prova
//       che e' l'UNICA differenza. Trappola gia' pagata su 1942, Bomb Jack,
//       Burnin' Rubber e Nibbler;
//    2) **GEOMETRIA**: il quadro resta ORIZZONTALE in `fb` e a girarlo ci pensa
//       il PPA insieme alla scala. Vedi il blocco «geometria»;
//    3) ⛔⛔⛔ **AUDIO**: il passo del tono e' rifatto dalla fonte. SPINNERINO
//       usa `AY_INC = 12` col commento «il bootleg sostituisce lo YM2149 con un
//       AY8910, divider /8»: nel driver di OGGI `bootleg()` NON tocca il chip
//       sonoro, e uno YM2149 col piedino SEL basso divide per 32, non per 16.
//       Erano **2,048x, cioe' un'ottava sopra**. Vedi il blocco audio;
//    4) **INTERRUPT**: `HOLD_LINE`, quindi la linea si TIENE alzata invece di
//       buttare l'IRQ quando la CPU ha gli interrupt mascherati
//       ([[feedback_irq_di_livello_non_si_scarta]]);
//    5) **INPUT**: `bt_get_buttons()` al posto di `input->buttons_get()`. Il
//       paddle viene dal gamepad E dall'EC11 (2026-08-26), che qui sta dietro un
//       MCP23017 su I2C: la quadratura si campiona in un task invece che in una
//       ISR, perche' un bus I2C non si legge da un interrupt — l'unica
//       differenza che l'hardware impone rispetto a SPINNERINO.
//
// ⛔ E una cosa TOLTA: il sorgente e' pieno di `Serial.printf` di collaudo (la
//    caccia al messaggio «BAD HARDWARE» di quando il porting nasceva). Su
//    questa scheda le raffiche per quadro affogano il task
//    ([[feedback_p4_no_serial]]) e comunque il difetto e' chiuso: via tutte.
//
// ⭐ ROM in FLASH: dalla SD arriva **solo il logo del menu**, che legge
//    spinner_menu.cpp. Questo modulo non apre nessun file.
// ============================================================================
// ⚡⚡ L'IDE compila a -Os e qui dentro ci sono l'interprete del Z80 (100.000
// cicli per quadro) e due blitter per pixel che riscrivono 256x224 punti a ogni
// quadro ([[m68k_ottimizzazioni_cabinatone]] punto 2: la stessa svista era
// costata 10 fps su Batsugun).
#pragma GCC optimize("O2")

#include <Arduino.h>
#include "lingua.h"   // TR(): messaggi in italiano / inglese
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_cache.h"
#if __has_include("driver/ppa.h")
  #include "driver/ppa.h"
  #define ARK_HAS_PPA 1
#else
  #define ARK_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "font8x8.h"
#include "audio_pce.h"
#include "ec11_mcp.h"
#include "arkanoid.h"

extern "C" {
#include "cpus/z80/Z80.h"
}
#include "z80_bus.h"

#include "machines/arkanoid/arkanoid_dipswitches.h"
#include "machines/arkanoid/arkanoid_rom.h"      // [65536] arkgc.1 + arkgc.2
#include "machines/arkanoid/arkanoid_tilemap.h"  // [4096][8] 4 bit per pixel
#include "machines/arkanoid/arkanoid_palette.h"  // 512 colori RGB565 NATIVI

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
// Dalla fonte, non dal gioco accanto ([[feedback_costante_del_primo_caso]]):
//   screen.set_raw(12_MHz_XTAL/2, 384, 0, 256, 264, 16, 240);
//   ADB query_mame arkangc: "256x224px @59.185606Hz R90", Vertical
// cioe' visibile **256x224 ORIZZONTALE**, e il tubo sta girato (ROT90).
//
// ⭐⭐ IL BUFFER RESTA ORIZZONTALE e a girarlo ci pensa il PANNELLO, che su
// questa console e' motorizzato. E' la scelta gia' fatta per BATSUGUN, RAIDEN e
// MAZINGER, che come questo hanno il quadro nativo orizzontale — al contrario
// di NIBBLER, FROGGER e COMMANDO, i cui blitter escono gia' verticali e per
// questo usano la PPA 270. Girare in piu' col PPA rimetterebbe il quadro
// coricato ([[feedback_costante_del_primo_caso]], contro-corollario Xevious:
// conta l'orientamento del NOSTRO buffer, non il ROT di MAME).
//
// ⭐ Quindi al PPA serve solo la SCALA (e mezzo giro, vedi sotto). Il pixel non
// e' quadro: 256/224 = 1,143 e non 1,333, quindi girato il giocatore vede un
// 3:4 con 224 campioni in larghezza e 256 in altezza. Le scale del PPA sono
// multipli di 1/16 e perche' il rapporto finale sia 3:4 esatto serve
// `(224a)/(256b) = 3/4` cioe' `b = 7a/6`, con `a` multiplo di 6:
//     a = 42 -> b = 49 :  588 x 784   <- scelta (588 <= 600, ci sta)
//     a = 48 -> b = 56 :  672 x 896   -> 672 > 600, non ci sta
// Sono le stesse di NIBBLER, COMMANDO e GYRUSS, ma ci si arriva da QUI: il
// `set_raw` di Arkanoid da' gli stessi 256x224.
//   asse X del gioco (256) -> 784 sul pannello = 49/16 = 3,0625
//   asse Y del gioco (224) -> 588 sul pannello = 42/16 = 2,625
//
// ⛔⛔ MEZZO GIRO, non un quarto. Con la rotazione a 0/180 gli assi NON si
// scambiano, quindi la scala X resta sull'asse X. Fra 0 e 180 decide il verso
// del ROT di MAME rispetto a come gira il pannello (`schermo.cpp`: 90 gradi in
// senso ANTIORARIO). Sulla console questa corrispondenza e' gia' MISURATA su
// tre giochi:
//     MAME ROT270 -> PPA 0     (BATSUGUN, RAIDEN)
//     MAME ROT90  -> PPA 180   (MAZINGER Z)
// Arkanoid e' **ROT90** -> **PPA 180**. Il confronto col titolo vero di MAME,
// ricomposto dall'harness passando per PPA e monitor, lo mostra invece di
// dedurlo ([[feedback_fps_a_passo_fisso_sono_ciechi]], «si guarda PRIMA di
// flashare»).
#define ARK_W    256             // il quadro nativo, ORIZZONTALE
#define ARK_H    224
#define ARK_ROWS  28             // 28 strisce da 8 righe
#define ARK_COLS  32             // 32 colonne di caratteri
#define ARK_MAX_SPRITES 16       // spriteram $E800-$E83F = 64 byte / 4

// Le righe 0..15 del quadro MAME sono blanking (`set_raw(..., 264, 16, 240)`):
// il primo tile row visibile e' il **2**. Gli sprite vanno spostati di 16 px.
#define ARK_VBLANK_TILE_OFFSET 2

#define ARK_PANNELLO_GIRATO 1
#if ARK_PANNELLO_GIRATO
  #define ARK_ROT_PPA PPA_SRM_ROTATION_ANGLE_180
  #define GW    784                     // 256 x 3,0625 (49/16) — asse X del gioco
  #define GH    588                     // 224 x 2,625  (42/16) — asse Y del gioco
#else
  #define ARK_ROT_PPA PPA_SRM_ROTATION_ANGLE_0
  #define GW    768                     // 256 x 3,0
  #define GH    448                     // 224 x 2,0
#endif
#define ARK_OX ((LCD_H_RES - GW) / 2)
#define ARK_OY ((LCD_V_RES - GH) / 2)

#define FRAME_US 16667                  // 60 Hz, come tutti gli altri giochi

// Z80 a 12 MHz/2 = 6 MHz. Il quadro vero e' 384x264 = 101.376 cicli a
// 59,1856 Hz; qui il passo del ciclo e' 60 Hz come per ogni altro gioco di
// questa console, quindi si danno alla CPU i cicli di UN SESSANTESIMO di
// secondo. Lo scarto e' l'1,3%, lo stesso di tutti gli altri.
#define ARK_CYCLES_PER_FRAME 100000
// Righe visibili su totali: 224 su 264. L'IRQ di vblank scatta li'.
#define ARK_CYCLES_VISIBILI (ARK_CYCLES_PER_FRAME * 224 / 264)

// ── La memoria del gioco, stesso taglio del sorgente ──
#define ARK_MEM_RAM     0x0000  // $C000-$C7FF  2 KB  RAM di lavoro
#define ARK_MEM_RAMX    0x0800  // $E840-$EFFF  ~2 KB RAM in piu'
#define ARK_MEM_VRAM    0x1000  // $E000-$E7FF  2 KB  VRAM (byte a coppie)
#define ARK_MEM_SPRRAM  0x1800  // $E800-$E83F  64 B  16 sprite da 4 byte
#define ARK_MEM_SIZE    0x2000

// ---------------------------------------------------------------- audio: costanti
// ⛔⛔⛔ QUI STA L'UNICA COSA CHE NON E' UNA TRASCRIZIONE, e vale un'ottava.
// SPINNERINO ha `AY_INC = 12` con questo commento:
//     «Arkanoid bootleg arkangc: 1x AY-3-8910 con pin clock = 12MHz/4 = 3 MHz
//      (MAME taito/arkanoid.cpp:1382 + bootleg() linea 1409 sostituisce con
//      AY8910). AY-3-8910 STANDARD ha divider interno /8.»
// Nel driver di OGGI `bootleg()` fa **solo** `arkanoid(config)` + cambio della
// mappa + `config.device_remove("mcu")`: **il chip sonoro non lo tocca**.
// Resta lo `YM2149(... 12_MHz_XTAL/4)` con `set_flags(... YM2149_PIN26_LOW)`,
// e in `ay8910.cpp`:
//     void ay8910_device::ay_set_clock(int clock) {
//         if (((m_feature & PSG_PIN26_IS_CLKSEL) && (m_flags & YM2149_PIN26_LOW))
//             || (m_feature & PSG_HAS_INTERNAL_DIVIDER))
//             m_channel->set_sample_rate(clock / 16);
//         else
//             m_channel->set_sample_rate(clock / 8);
//     }
// cioe' col piedino SEL basso il contatore gira a **clock/16**, e siccome
// l'uscita COMMUTA a ogni scadenza (una semionda per scadenza) la frequenza e'
//     f = clock / (32 * TP) = 93.750 / TP Hz
// contro i 192.000/TP che darebbe il conto di SPINNERINO: **2,048x**.
// E' la stessa firma di MOTORACE ([[feedback_adattare_il_ritmo_non_le_costanti]]):
// un fattore ~2 tondo su TUTTI i periodi punta al PRESCALER, non alla taratura.
// ⭐ Verificato con quattro periodi di frequenza NOTA nell'harness, non dichiarato.
#define AUD_RATE    PCE_SAMPLERATE       // 32000, clock dell'I2S/ES8311
#define AUD_CHUNK   64

#define AY_CLOCK    3000000              // 12 MHz XTAL / 4, dal driver
// ⛔ 32 e non 16: YM2149 col piedino SEL (26) BASSO. Un AY-3-8910 vorrebbe 16.
#define AY_DIV      32
// L'inviluppo segue lo stesso dimezzamento del piedino SEL: /512 invece di /256.
#define AY_DIV_ENV  512

// Guadagno: una sola AY, tre canali, picco teorico 3 x 15 x 546 = 24.570.
// Lasciato a 1/1 come su Frogger e misurato sul WAV dell'harness.
#define AY_GAIN_NUM 1
#define AY_GAIN_DEN 1

// ---------------------------------------------------------------- paddle
// Il paddle si accumula in `paddle_pos`, che il gioco legge come DIAL a 8 bit da
// `$D018`. Due sorgenti, che si SOMMANO nello stesso punto:
//   - il gamepad BLE (sinistra/destra), come dal 2026-08-22;
//   - ⭐ l'EC11 montato il 2026-08-26 su PB0/PB1 di un MCP23017 (vedi
//     ec11_mcp.cpp). Era gia' scritto qui che «il punto di innesto e' uno solo»:
//     e infatti e' bastato quello, nessun'altra funzione toccata.
#define ARK_PADDLE_PASSO 4       // unita' per quadro: 256/4 = 64 quadri = ~1,1 s
#define ARK_PADDLE_INVERTE 0     // 1 se sul cabinato la racchetta va al contrario

// Unita' di paddle per ogni step di quadratura, in SEDICESIMI, al livello di
// sensibilita' NEUTRO (5). Il livello scelto nel menu IMPOSTAZIONI la scala.
//
// ⛔ IL VALORE NON STA QUI: e' `EC11_BASE16` in `ec11_mcp.h`, perche' lo legge
// anche il menu IMPOSTAZIONI per scrivere il passo effettivo. Prima erano due
// letterali `4` in due file, ed e' proprio la duplicazione che si voleva
// togliere — vedi il commento sopra la #define, che contiene anche il conto.
// ⭐⭐ 2026-08-26: era 16 unita' per scatto al neutro (il valore del porting che
// gira, `EC11_PADDLE_STEP 4` di SPINNERINO); provando il cabinato l'utente ha
// scelto il livello 3, che ne dava 8, e ha chiesto che quello fosse il centro.
// Ora 256/8 = 32 scatti per attraversare lo schermo, poco piu' di un giro di un
// EC11 da 20 scatti.
#define ARK_EC11_PASSO16 EC11_BASE16
// 1 se sul cabinato la manopola muove la racchetta al contrario. ⚠️ E' una
// costante SEPARATA da ARK_PADDLE_INVERTE: il verso del gamepad e quello
// dell'encoder dipendono da due cose diverse (la mappa dei tasti e come sono
// cablate le due fasi), e legarli vorrebbe dire che sistemandone uno si rompe
// l'altro. Non e' deducibile da qui: si guarda e si scambia questo numero.
#define ARK_EC11_INVERTE 0

// ---------------------------------------------------------- stato della macchina
static Z80      cpu;
static uint8_t *memory  = nullptr;
static uint16_t *fb = nullptr, *gamebuf = nullptr;
static size_t    fb_sz = 0, gb_sz = 0;
static void     *panel_fb = nullptr;
#if ARK_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
static bool ppa_ok = false;
#endif
static bool ppa_direct = false;

static uint8_t  gfx_bank      = 0;   // $D008 bit 5
static uint8_t  palette_bank  = 0;   // $D008 bit 6
static uint8_t  paddle_select = 0;   // $D008 bit 2 (un giocatore solo: ignorato)
static uint8_t  ay_addr       = 0;   // ultimo registro selezionato sulla AY
static uint8_t  paddle_pos    = 128; // il DIAL che il gioco legge da $D018
static uint8_t  game_started  = 0;
static uint16_t *rt = nullptr;       // base della striscia in disegno

// sprite raccolti in prepare, disegnati per striscia
struct ark_sprite { short x, y; uint16_t code; uint8_t color; };
static ark_sprite sprite[ARK_MAX_SPRITES];
static uint8_t    active_sprites = 0;

// ⭐ CONTATORI DI COLLAUDO, non di debug: li legge l'harness sul PC, sul device
// non li guarda nessuno. Dicono se i rappezzi del sorgente sono davvero
// innocui ([[feedback_chip_finto_risponde_bugia]]: uno stub va MISURATO).
static unsigned long l_d008 = 0, l_d018 = 0, l_f000 = 0, l_dsw = 0;
static unsigned long spr_fuori = 0;

// definita nella sezione audio, in fondo: il bus la chiama a ogni scrittura
// sul registro dati della AY.
static void ark_ay_write(uint8_t reg, uint8_t val);

// ============================================================ bus Z80
// Trascritto alla lettera da rdZ80/wrZ80/opZ80 del sorgente. La mappa e'
// `bootleg_map` di MAME:
//   0x0000-0xBFFF  ROM (48 KB)          0xE000-0xE7FF  VRAM
//   0xC000-0xC7FF  RAM di lavoro        0xE800-0xE83F  sprite RAM
//   0xD000/0xD001  AY indirizzo/dato    0xE840-0xEFFF  RAM in piu'
//   0xD008 controllo · 0xD00C SYSTEM · 0xD010 tasti+watchdog · 0xD018 paddle
//   0xF000-0xFFFF  bus aperto
static uint8_t ark_rd(uint16_t a)
{
    if (a < 0xC000) return arkanoid_rom[a];

    if (a >= 0xC000 && a <= 0xC7FF) return memory[ARK_MEM_RAM + (a & 0x07FF)];

    switch (a) {
    case 0xD001:                              // dato letto dalla AY
        // I registri 14 e 15 sono le due porte: A = "UNUSED", B = i dip switch.
        // MAME: aysnd.port_a_read_callback().set_ioport("UNUSED");
        //       aysnd.port_b_read_callback().set_ioport("DSW");
        if (ay_addr == 0x0E) return 0xFF;
        if (ay_addr == 0x0F) { l_dsw++; return ARKANOID_DSW; }
        return 0x00;                          // gli altri non si rileggono
    case 0xD008:                              // arkanoid_bootleg_d008_r
        l_d008++;
        return 0x00;
    case 0xD00C: {                            // SYSTEM
        // MAME PORT_START("SYSTEM") del bootleg:
        //   bit 0 START1  (attivo BASSO)     bit 4 COIN1 (attivo ALTO)
        //   bit 1 START2  (attivo BASSO)     bit 5 COIN2 (attivo ALTO)
        //   bit 2 SERVICE (attivo BASSO)     bit 6 semaforo host (qui fisso 1)
        //   bit 3 TILT    (attivo BASSO)     bit 7 semaforo MCU  (qui fisso 0)
        const uint8_t k = bt_get_buttons();
        uint8_t v = 0xFF;
        v &= ~0x10; v &= ~0x20;               // i due gettoni a riposo sono 0
        if (k & B_COIN)  v |=  0x10;
        if (k & B_START) v &= ~0x01;
        v |=  0x40;
        v &= ~0x80;
        return v;
    }
    case 0xD010: {                            // BUTTONS
        const uint8_t k = bt_get_buttons();
        uint8_t v = 0xFF;
        if (k & B_FIRE) v &= ~0x01;           // BUTTON1, attivo BASSO
        return v;
    }
    case 0xD018:                              // input_mux_r -> il DIAL
        l_d018++;
        return paddle_pos;
    default: break;
    }

    if (a >= 0xE000 && a <= 0xE7FF) return memory[ARK_MEM_VRAM   + (a & 0x07FF)];
    if (a >= 0xE800 && a <= 0xE83F) return memory[ARK_MEM_SPRRAM + (a & 0x3F)];
    if (a >= 0xE840 && a <= 0xEFFF) return memory[ARK_MEM_RAMX + ((a - 0xE840) & 0x07FF)];

    // Per arkangc le letture di $F000 e $F002 hanno un gestore dedicato che
    // dipende da `m_bootleg_cmd`; per QUESTO set quel comando resta sempre 0,
    // quindi la risposta e' sempre 0x00. Il resto e' bus aperto: il commento
    // di MAME dice che il `nopr` evita la morte istantanea all'ultimo livello.
    if (a == 0xF000 || a == 0xF002) { l_f000++; return 0x00; }
    return 0xFF;
}

static void ark_wr(uint16_t a, uint8_t v)
{
    if (a >= 0xC000 && a <= 0xC7FF) { memory[ARK_MEM_RAM + (a & 0x07FF)] = v; return; }
    if (a >= 0xE000 && a <= 0xE7FF) { memory[ARK_MEM_VRAM + (a & 0x07FF)] = v;
                                      game_started = 1; return; }
    if (a >= 0xE800 && a <= 0xE83F) { memory[ARK_MEM_SPRRAM + (a & 0x3F)] = v; return; }
    if (a >= 0xE840 && a <= 0xEFFF) { memory[ARK_MEM_RAMX + ((a - 0xE840) & 0x07FF)] = v;
                                      return; }
    switch (a) {
    case 0xD000: ay_addr = v & 0x0F; break;
    case 0xD001:
        // ⚠️ I registri 14 e 15 sono porte di INGRESSO (A = inutilizzata,
        // B = i dip switch): scriverci sopra farebbe leggere spazzatura al
        // posto dei dip. Il sorgente ha la stessa guardia.
        if (ay_addr < 14) ark_ay_write(ay_addr, v);
        break;
    case 0xD008:
        // arkanoid_d008_w (MAME `taito/arkanoid_v.cpp`):
        //   bit 0 flipX · bit 1 flipY · bit 2 scelta del paddle ·
        //   bit 3 blocco gettoniera · bit 5 banco grafico ·
        //   bit 6 banco tavolozza · bit 7 reset dell'MCU (qui non c'e')
        gfx_bank      = (v >> 5) & 0x01;
        palette_bank  = (v >> 6) & 0x01;
        paddle_select = (v >> 2) & 0x01;
        break;
    case 0xD010: break;                       // watchdog
    case 0xD018: break;                       // sul bootleg la scrittura si ignora
    default: break;
    }
}

// Arkanoid non ha gli opcode cifrati: il fetch e' una lettura normale, ma la
// scorciatoia sulla ROM vale il 99% dei casi e salta tutta la catena di if.
static uint8_t ark_op(uint16_t a)
{
    if (a < 0xC000) return arkanoid_rom[a];
    return ark_rd(a);
}

static uint8_t ark_in(uint16_t p)            { (void)p; return 0xFF; }
static void    ark_out(uint16_t p, uint8_t v){ (void)p; (void)v; }

static const Z80Bus ARK_BUS = { ark_rd, ark_wr, ark_in, ark_out, ark_op };

// ============================================================ disegno
// ⭐ I due blitter sono presi VERBATIM dal sorgente. Le uniche differenze: il
// puntatore di destinazione e' `rt` (la base della striscia dentro il `fb`
// intero) invece del buffer a otto righe di SPINNERINO, e `pgm_read_*` diventa
// un accesso diretto — sul P4 non esiste PROGMEM.
//
// Il quadro NON viene ruotato qui: `fb` resta 256x224 come lo produce
// l'hardware, e ci pensano il PPA e il pannello. Vedi il blocco «geometria».

// ── SFONDO: caratteri 8x8 a 3 piani, OPACHI (coprono tutto il quadro).
//    Decodifica (MAME `arkanoid_v.cpp`, `get_bg_tile_info`):
//      offs = (riga*32 + colonna) * 2
//      videoram[offs]   : bit 0-2 = codice alto, bit 3-7 = colore (5 bit)
//      videoram[offs+1] : codice basso
//      code  = basso | (alto << 8) | (gfx_bank << 11)          -> 0..4095
//      color = colore | (palette_bank << 5)                    -> 0..63
static void ark_blit_tile(short row, int col)
{
    const unsigned int offs = (((row + ARK_VBLANK_TILE_OFFSET) * 32) + col) * 2;
    const uint8_t b0 = memory[ARK_MEM_VRAM + offs + 0];
    const uint8_t b1 = memory[ARK_MEM_VRAM + offs + 1];
    unsigned int code = (unsigned int)b1
                      | ((unsigned int)(b0 & 0x07) << 8)
                      | ((unsigned int)gfx_bank << 11);
    const unsigned int color = ((b0 & 0xF8) >> 3) | (palette_bank << 5);
    if (code >= ARKANOID_NUM_TILES) code &= (ARKANOID_NUM_TILES - 1);

    // ogni "color" indicizza 8 colori consecutivi (i caratteri sono a 3 bit)
    const unsigned short *colors = &arkanoid_palette[(color & 0x3F) * 8];

    uint16_t *ptr = rt + (col * 8);
    for (int r = 0; r < 8; r++, ptr += (ARK_W - 8)) {
        unsigned long pix_row = arkanoid_tilemap[code][r];
        for (int c = 0; c < 8; c++, pix_row >>= 4)
            *ptr++ = colors[pix_row & 0x07];
    }
}

// ── SPRITE 8x16 = DUE caratteri 8x8 IMPILATI (sopra 2*code, sotto 2*code+1).
//    MAME `draw_sprites`: il tile di sopra a (sx, sy-8), quello di sotto a
//    (sx, sy), con sy = 248 - spriteram[offs+1]. Il pen 0 e' TRASPARENTE.
//    ⚠️ Lo spostamento di 16 px in verticale e' il blanking (vedi geometria).
static void ark_blit_sprite(short strip_row, uint8_t s)
{
    const ark_sprite &sp = sprite[s];
    const short sx = sp.x;
    const short sy_top = sp.y - 8 - (ARK_VBLANK_TILE_OFFSET * 8);
    if (sx <= -8 || sx >= ARK_W) return;

    const short strip_y0 = strip_row * 8;
    if (sy_top + 16 <= strip_y0) return;
    if (sy_top      >= strip_y0 + 8) return;

    const unsigned int colbase = (sp.color & 0x1F) | (palette_bank << 5);
    const unsigned short *colors = &arkanoid_palette[(colbase & 0x3F) * 8];

    const unsigned int char_top = (sp.code * 2)     & (ARKANOID_NUM_TILES - 1);
    const unsigned int char_bot = (sp.code * 2 + 1) & (ARKANOID_NUM_TILES - 1);

    short cx_start = (sx < 0) ? -sx : 0;
    short cx_end   = 8;
    if (sx + 8 > ARK_W) cx_end = ARK_W - sx;
    if (cx_start >= cx_end) return;

    for (short y_in_strip = 0; y_in_strip < 8; y_in_strip++) {
        const short y_screen = strip_y0 + y_in_strip;
        if (y_screen < sy_top || y_screen >= sy_top + 16) continue;

        const short row_in_sprite = y_screen - sy_top;      // 0..15
        const unsigned int char_idx = (row_in_sprite < 8) ? char_top : char_bot;
        const short char_row = (row_in_sprite < 8) ? row_in_sprite : row_in_sprite - 8;

        unsigned long pix = arkanoid_tilemap[char_idx][char_row];
        pix >>= (cx_start * 4);
        uint16_t *base = rt + (size_t)y_in_strip * ARK_W + sx;
        for (short c = cx_start; c < cx_end; c++, pix >>= 4) {
            const uint8_t pen = pix & 0x07;
            if (pen) base[c] = colors[pen];
        }
    }
}

// Scansione della sprite RAM, una volta per quadro (come `prepare_frame`).
static void ark_prepare(void)
{
    const uint8_t *sram = memory + ARK_MEM_SPRRAM;
    active_sprites = 0;
    for (int i = 0; i < ARK_MAX_SPRITES; i++) {
        const int offs = i * 4;
        const uint8_t sx_b   = sram[offs + 0];
        const uint8_t sy_b   = sram[offs + 1];
        const uint8_t attr   = sram[offs + 2];
        const uint8_t codelo = sram[offs + 3];
        if ((attr | codelo | sx_b | sy_b) == 0) continue;   // slot spento

        ark_sprite &sp = sprite[active_sprites];
        sp.x     = (short)sx_b;
        sp.y     = (short)(248 - (int)sy_b);
        sp.code  = (uint16_t)codelo
                 | ((uint16_t)(attr & 0x03) << 8)
                 | ((uint16_t)gfx_bank << 10);
        sp.color = (attr >> 3) & 0x1F;
        if (sp.x > ARK_W - 8) spr_fuori++;
        active_sprites++;
    }
}

// ⭐ Niente `memset(fb)`: il blitter dello SFONDO e' OPACO e copre esattamente
// 32 colonne x 28 righe x 8 px = 256x224, cioe' tutto il quadro. Che la
// copertura sia completa non e' un ragionamento: lo prova il confronto col
// titolo di MAME, che darebbe 0 pixel diversi solo se ogni punto viene scritto.
static void ark_render(void)
{
    ark_prepare();
    for (short srow = 0; srow < ARK_ROWS; srow++) {
        rt = fb + (size_t)srow * 8 * ARK_W;
        for (int col = 0; col < ARK_COLS; col++) ark_blit_tile(srow, col);
        for (uint8_t s = 0; s < active_sprites; s++) ark_blit_sprite(srow, s);
    }
}

// ⛔⛔ La barra del volume va nella BANDA NERA del pannello, in pixel di
// PANNELLO e non di gioco. Stessa funzione e stesse misure di Time Pilot, 1942,
// MotoRace, Pac-Man, Bomb Jack, Commando, Burnin' Rubber, Nibbler e Frogger.
static void ark_vol_bar_pannello(void)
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

// ============================================================ audio: 1x YM2149
// ⭐ E' il blocco AY di FROGGER / BOMB JACK / MOTORACE / BURNIN' RUBBER, cioe'
// quello che su questa console suona gia' bene, con **due divisori cambiati** e
// il motivo scritto: il chip qui e' uno YM2149 col piedino SEL basso, che
// dimezza tutto rispetto a un AY-3-8910 (vedi il blocco «audio: costanti»).
struct AY {
    uint8_t  reg[16];
    float    phase[3], noise_ph, env_ph;
    uint32_t lfsr;
    uint8_t  noise_bit;
    int      env_pos, env_dir;
    bool     env_stop;
    float    clock;
};
static AY ay;
static bool audio_ok = false;
static int32_t *ay_buf = nullptr;
static int16_t *aud_out = nullptr;

static void ay_reset_chip(AY &A)
{
    memset(A.reg, 0, sizeof(A.reg));
    A.lfsr = 1; A.noise_bit = 0;
    A.phase[0] = A.phase[1] = A.phase[2] = 0.0f;
    A.noise_ph = A.env_ph = 0.0f;
    A.env_pos = 15; A.env_dir = -1; A.env_stop = false;
    A.clock = (float)AY_CLOCK;
}

static void ark_ay_write(uint8_t reg, uint8_t val)
{
    if (reg > 15) return;
    ay.reg[reg] = val;
    if (reg == 13) {
        ay.env_ph = 0; ay.env_stop = false;
        ay.env_dir = (val & 0x04) ? +1 : -1;
        ay.env_pos = (val & 0x04) ? 0 : 15;
    }
}

static void ay_render_add(AY &A, int32_t *dst, int n)
{
    // ⛔ /32 e non /16: YM2149 con SEL basso. Vedi «audio: costanti».
    const float step  = A.clock / (float)AY_DIV / (float)AUD_RATE;
    const float nstep = A.clock / (float)AY_DIV / (float)AUD_RATE;
    const float estep = A.clock / (float)AY_DIV_ENV / (float)AUD_RATE;

    for (int i = 0; i < n; i++) {
        A.noise_ph += nstep;
        const int nper = (A.reg[6] & 0x1F) ? (A.reg[6] & 0x1F) : 1;
        while (A.noise_ph >= (float)nper) {
            A.noise_ph -= (float)nper;
            A.lfsr = (A.lfsr >> 1) ^ ((A.lfsr & 1) ? 0x14000 : 0);
            A.noise_bit = A.lfsr & 1;
        }
        const int eper = (A.reg[11] | (A.reg[12] << 8)) ? (A.reg[11] | (A.reg[12] << 8)) : 1;
        A.env_ph += estep;
        while (A.env_ph >= (float)eper) {
            A.env_ph -= (float)eper;
            if (!A.env_stop) {
                A.env_pos += A.env_dir;
                if (A.env_pos < 0 || A.env_pos > 15) {
                    const uint8_t sh = A.reg[13] & 0x0F;
                    if (!(sh & 0x08)) { A.env_pos = 0; A.env_stop = true; }
                    else if (sh & 0x01) { A.env_pos = (sh & 0x02) ? ((A.env_dir > 0) ? 15 : 0)
                                                                  : ((A.env_dir > 0) ? 0 : 15);
                                          A.env_stop = true; }
                    else if (sh & 0x02) { A.env_dir = -A.env_dir; A.env_pos += A.env_dir; }
                    else A.env_pos = (A.env_dir > 0) ? 0 : 15;
                }
            }
        }

        int32_t out = 0;
        for (int c = 0; c < 3; c++) {
            const int per = A.reg[2 * c] | ((A.reg[2 * c + 1] & 0x0F) << 8);
            const int p = per ? per : 1;
            A.phase[c] += step;
            while (A.phase[c] >= (float)p) A.phase[c] -= (float)p;
            const int tone = (A.phase[c] < (float)p * 0.5f) ? 1 : 0;
            const bool t_on = !((A.reg[7] >> c) & 1);
            const bool n_on = !((A.reg[7] >> (c + 3)) & 1);
            const int lvl = (A.reg[8 + c] & 0x10) ? A.env_pos : (A.reg[8 + c] & 0x0F);
            if (!lvl) continue;
            if ((t_on ? tone : 1) & (n_on ? A.noise_bit : 1)) out += lvl * 546;
        }
        dst[i] += out;
    }
}

// un blocco: e' il pezzo che l'harness chiama direttamente per il WAV
static void ark_audio_block(void)
{
    memset(ay_buf, 0, AUD_CHUNK * sizeof(int32_t));
    ay_render_add(ay, ay_buf, AUD_CHUNK);
    for (int i = 0; i < AUD_CHUNK; i++) {
        int v = ay_buf[i] * AY_GAIN_NUM / AY_GAIN_DEN;
        if (v >  32767) v =  32767;
        if (v < -32768) v = -32768;
        aud_out[i * 2] = aud_out[i * 2 + 1] = (int16_t)v;    // la AY e' MONO
    }
    audio_pce_write(aud_out, AUD_CHUNK);
}

static void ark_audio_init(void)
{
    ay_buf  = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_INTERNAL);
    aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!ay_buf || !aud_out) return;
    ay_reset_chip(ay);
    audio_pce_begin();
    audio_ok = true;
}

static void ark_audio_task(void *arg) { (void)arg; for (;;) ark_audio_block(); }

// ============================================================ scala + blit
static void ark_scale(void)
{
#if ARK_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};
        op.in.buffer          = fb;
        op.in.pic_w           = ARK_W; op.in.pic_h   = ARK_H;
        op.in.block_w         = ARK_W; op.in.block_h = ARK_H;
        op.in.block_offset_x  = 0;     op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? ARK_OX : 0;
        op.out.block_offset_y = direct ? ARK_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = ARK_ROT_PPA;
        // ⭐ Con 0/180 gli assi NON si scambiano (al contrario di 90/270, dove
        // andrebbero incrociati: [[ppa_srm_ordine_operazioni]]): la scala X sta
        // sull'asse X del gioco e la Y sulla Y.
        op.scale_x            = (float)GW / (float)ARK_W;    // 784/256 = 3,0625
        op.scale_y            = (float)GH / (float)ARK_H;    // 588/224 = 2,625
        // ⚠️ Il PPA NON deve essere BLOCCANTE: aspettare l'acceleratore costa
        // millisecondi di quadro, ed e' una delle due leve che su Shinobi
        // valevano 6,6 ms ([[ricetta_ottimizzare_fps_cabinatone]]). Qui pero'
        // si scrive DIRETTAMENTE nel framebuffer del pannello, quindi il quadro
        // dopo non puo' partire prima che questo sia finito: resta BLOCCANTE,
        // come in tutti gli altri giochi di questa famiglia.
        op.mode               = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) { ppa_direct = direct; return; }
        ppa_ok = false;
    }
#endif
    // Ripiego software: nessuna rotazione (il PPA non c'e' o ha fallito), quindi
    // si vedrebbe coricato. Serve solo a non restare al buio.
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)ARK_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)ARK_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)y * ystep) >> 16) * ARK_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void ark_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(ARK_OX, ARK_OY, ARK_OX + GW, ARK_OY + GH, gamebuf);
}

// ============================================================ esecuzione CPU
// ⭐ UNA sola CPU. L'IRQ arriva all'inizio del ritorno di quadro: MAME
//     m_screen->screen_vblank().set_inputline(m_maincpu, 0, HOLD_LINE);
// e le righe visibili sono 224 su 264.
//
// ⛔⛔ **HOLD_LINE vuol dire linea TENUTA ALTA finche' non viene servita.** Il
// core di Marat, se si chiama `IntZ80` a interrupt mascherati, l'interrupt lo
// BUTTA VIA: e' il difetto di 1944, che si vede come musica lenta e non come
// blocco ([[feedback_irq_di_livello_non_si_scarta]]). Il sorgente SPINNERINO
// chiamava `IntZ80` e basta; qui si alza `IRequest` e la si serve appena IFF1
// lo consente — il core la ripesca da solo dopo la prima EI e `IAutoReset` la
// azzera. Stessa forma gia' usata da Commando su questa console.
static void ark_irq(word vettore)
{
    cpu.IRequest = vettore;                  // alza la linea e la TIENE
    if (cpu.IFF & IFF_1) IntZ80(&cpu, vettore);
}

// ⭐ IL PUNTO DI INNESTO DELL'ENCODER, e per ora l'unico ingresso del paddle.
// Oggi somma sinistra/destra del gamepad; quando ci sara' l'EC11 basta
// sommare qui il suo delta e non si tocca altro.
static void ark_paddle_aggiorna(void)
{
    const uint8_t k = bt_get_buttons();
    int d = 0;
    if (k & B_LEFT)  d -= ARK_PADDLE_PASSO;
    if (k & B_RIGHT) d += ARK_PADDLE_PASSO;
#if ARK_PADDLE_INVERTE
    d = -d;
#endif

    // ⭐ L'EC11 si somma qui. Il task di ec11_mcp.cpp campiona a 500 Hz e tiene
    // un conteggio MONOTONO; qui si guarda solo di quanto e' cresciuto dal
    // quadro prima. Nessuna sezione critica e nessuno scatto perso nella
    // finestra fra la lettura e un azzeramento — che infatti non c'e'.
    // ⚠️ `ec11_prec` si inizializza al PRIMO giro con il valore corrente: se
    // partisse da 0 mentre il conteggio e' gia' altrove, il primo quadro
    // riverserebbe tutti gli scatti accumulati durante il caricamento in un
    // colpo solo, e la racchetta salterebbe.
    static bool    ec11_avviato = false;
    static int32_t ec11_prec    = 0;
    const int32_t  ec11_ora     = ec11_conteggio();
    if (!ec11_avviato) { ec11_prec = ec11_ora; ec11_avviato = true; }
    // ⭐ Il passo NON e' la costante: e' quella scalata dal livello di
    // sensibilita' scelto nel menu IMPOSTAZIONI (`base16 * livello / 5`, 5 =
    // neutro). Si legge UNA volta all'avvio del gioco — il livello non puo'
    // cambiare mentre si gioca, e leggerlo a ogni quadro vorrebbe dire toccare
    // la NVS nel percorso caldo.
    // ⭐⭐ Dal 2026-08-26 e' in SEDICESIMI di unita' (`ec11_mcp.h`, EC11_BASE16):
    // era l'unico modo di mettere al livello 5 il comportamento che l'utente
    // aveva scelto al 3 senza appiattire la scala a quattro valori distinti.
    static const int ec11_p16 = ec11_passo16(ARK_EC11_PASSO16);
    // ⛔ IL RESTO SI ACCUMULA, non si butta. Un passo di 6/16 con uno scatto
    // solo darebbe `6/16 = 0`: la manopola girerebbe senza muovere niente ai
    // livelli bassi — lo stesso difetto che nella versione intera era tenuto
    // lontano dal clamp a 1. Tenendo la frazione fra un quadro e l'altro, la
    // racchetta si muove di uno appena la somma arriva a 16.
    // ⚠️ La divisione intera in C tronca VERSO ZERO e il resto conserva il
    // segno, quindi la stessa riga vale nei due versi senza casi particolari.
    static int32_t ec11_resto16 = 0;
    const int32_t tot16 = (int32_t)(ec11_ora - ec11_prec) * ec11_p16
                        + ec11_resto16;
    int de = (int)(tot16 / 16);
    ec11_resto16 = tot16 - (int32_t)de * 16;
    ec11_prec = ec11_ora;
#if ARK_EC11_INVERTE
    de = -de;
#endif
    d += de;

    int p = (int)paddle_pos + d;
    if (p < 0)   p = 0;
    if (p > 255) p = 255;
    paddle_pos = (uint8_t)p;
}

static void ark_run_frame(void)
{
    static int resto = 0;

    ark_paddle_aggiorna();

    // parte visibile del quadro, poi l'IRQ di vblank, poi il ritorno
    resto = ExecZ80(&cpu, ARK_CYCLES_VISIBILI + resto);
    ark_irq(INT_RST38);                      // IM 1 -> RST 38h
    resto = ExecZ80(&cpu, (ARK_CYCLES_PER_FRAME - ARK_CYCLES_VISIBILI) + resto);
}

// ============================================================ task
// ⭐ IL CONTO DELLA RAM INTERNA, scritto PRIMA di flashare
// ([[feedback_audio_muto_e_ram_interna]]): l'heap interno vero e' ~305 KB.
//     stack di questo task            16.384
//     stack del task audio             4.096   (prenotato per PRIMO fra i due)
//     memory[] (RAM emulata)           8.192
//     ay_buf + aud_out                    512
//     fb (256x224x2)                 114.688   <- l'unico con ripiego in PSRAM
//     ------------------------------------------
//                                    143.872 byte su ~305.000
// ⭐ I 114 KB del framebuffer sono **la taglia di BLACK TIGER e di NIBBLER**,
// che su questa scheda girano a 60 fps proprio perche' ci stanno in RAM
// interna: sopra i ~120 KB il quadro si paga due volte, a scriverlo e a
// riversarlo ([[feedback_ottimizzare_contando_accessi]], caso POPEYE).
// ============================================================ testo/errori
// Trascritta da `bt_text_direct()` di batsugun.cpp:1257 — stessa forma, stesso
// font, stessa `lcd_draw_bitmap`. Serve a rendere NON SILENZIOSO il guasto
// dell'encoder: senza, «la manopola non fa niente» non distingue un filo
// staccato da un indirizzo diverso da un difetto del codice, e la caccia
// ricomincerebbe da zero ([[feedback_tasto_esiste_ma_non_arriva]] corollario 3).
static void ark_text_direct(int x, int y, const char *s, uint16_t fg, int SC)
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

static void ark_task(void *arg)
{
    (void)arg;
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)ARK_W * ARK_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();

    memory = (uint8_t *)heap_caps_calloc(1, ARK_MEM_SIZE, MALLOC_CAP_INTERNAL);
    if (!memory) esp_restart();

    gfx_bank = palette_bank = paddle_select = 0;
    ay_addr = 0; paddle_pos = 128; game_started = 0;
    l_d008 = l_d018 = l_f000 = l_dsw = spr_fuori = 0;

#if ARK_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    panel_fb = lcd.get_frame_buffer();
#endif

    z80_bus_set(&ARK_BUS);
    ResetZ80(&cpu);
    cpu.IAutoReset = 1;
    cpu.TrapBadOps = 0;

    bt_input_begin();

    // ⛔⛔⛔ L'AUDIO PRIMA DEL FRAMEBUFFER ([[feedback_audio_muto_e_ram_interna]])
    ark_audio_init();
    if (audio_ok) {
        // ⚠️ La create si CONTROLLA ([[feedback_stack_task_prenotato_per_primo]]).
        if (xTaskCreatePinnedToCore(ark_audio_task, "ark_audio", 4096,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            audio_ok = false;
    }

    // ---- ENCODER EC11 (MCP23017, PB0/PB1) -------------------------------
    // ⭐ A QUESTO PUNTO IL PANNELLO E' GIA' PARTITO: da quando joystick e tasti
    // stanno sullo stesso MCP23017, `ec11_begin()` la chiama `bt_input_begin()`,
    // che ogni gioco e ogni menu invoca gia'. Questa chiamata e' rimasta perche'
    // e' idempotente e perche' porta con se' il ramo d'errore qui sotto, che ad
    // ARKANOID serve piu' che agli altri: senza manopola non e' giocabile.
    // ⚠️ Non dipende piu' dall'ordine con l'audio: il modulo PRENDE il bus se
    // c'e' e lo APRE se non c'e' (vedi il blocco in cima a ec11_mcp.h), e lo
    // stesso ramo e' stato messo in `audio_pce_begin()`. Chi arriva primo apre.
    // ⚠️ Resta SOLO il ramo d'errore. La riga VERDE di conferma («EC11 OK -
    // MCP23017 A 0x2?») serviva al primo collaudo e ha fatto il suo lavoro il
    // 2026-08-26: da allora l'encoder funziona, e tenerla vorrebbe dire 1,2
    // secondi di attesa a OGNI avvio del gioco per dire una cosa che ormai si
    // vede girando la manopola. Il ramo ROSSO invece resta per sempre: non e'
    // un debug, e' gestione d'errore — senza, un filo staccato si presenterebbe
    // come «la manopola non fa niente» e la caccia ricomincerebbe da zero
    // ([[feedback_tasto_esiste_ma_non_arriva]] corollario 3).
    if (!ec11_begin()) {
        char m[80];
        snprintf(m, sizeof m, TR("EC11 KO - MCP23017 NON TROVATO SU 0x20..0x27 (I2C SDA %d SCL %d)", "EC11 KO - MCP23017 NOT FOUND AT 0x20..0x27 (I2C SDA %d SCL %d)"),
                 (int)I2C_SDA, (int)I2C_SCL);
        ark_text_direct(40, LCD_V_RES / 2 + 80, m, 0xF800, 2);   // rosso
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

        ark_run_frame();
        ark_render();
        ark_scale();
        ark_flush();
        if (ppa_direct) ark_vol_bar_pannello();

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

void arkanoid_start(void)
{
    xTaskCreatePinnedToCore(ark_task, "arkanoid", 16384, nullptr, 5, nullptr, 1);
}

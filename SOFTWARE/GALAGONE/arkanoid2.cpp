// ============================================================================
// arkanoid2.cpp — ARKANOID 2, Revenge of Doh (Taito 1987) sul CABINATONE.
//                 Hardware TNZS, set bootleg «arknoid2b».
//
// ⭐⭐ NON E' UN PORTING NUOVO: e' la **trascrizione** di quello che gira su
// SPINNERINO PLUS (`BACKUP SPINNERINO PLUS\SPINNERINO\machines\arkanoid2\`).
// Il bus delle due CPU, lo stub dell'MCU 8042 e i due blitter del X1-001
// (sfondo e primo piano) sono presi VERBATIM ([[feedback_porta_non_riprogettare]]),
// comprese le calibrazioni che quel porting ha gia' pagato con le sue prove.
//
// L'hardware, letto alla FONTE (MAME `src/mame/taito/tnzs.cpp`, master):
//   void insectx_state::tnzs_base(machine_config &config) {
//       Z80(config, m_maincpu, XTAL(12'000'000)/2);          // 6 MHz
//       Z80(config, m_subcpu,  XTAL(12'000'000)/2);          // 6 MHz
//       m_maincpu->set_vblank_int("screen", irq0_line_hold);
//       m_subcpu ->set_vblank_int("screen", irq0_line_hold);
//       X1_001(config, m_spritegen, 12'000'000, m_palette, gfx_tnzs);
//       m_spritegen->set_fg_yoffsets( -0x12, 0x0e );
//       m_spritegen->set_bg_yoffsets( 0x1, -0x1 );
//       m_screen->set_size(32*8, 32*8);
//       m_screen->set_visarea(0*8, 32*8-1, 2*8, 30*8-1);     // 256x224
//       PALETTE(config, m_palette).set_format(palette_device::xRGB_555, 512);
//   }
//   template <bool L> void tnzs_mcu_state::tnzs_mcu(machine_config &config) {
//       ym2203_device &ymsnd(YM2203(config, "ymsnd", XTAL(12'000'000)/4));  // 3 MHz
//       ymsnd.port_a_read_callback().set_ioport("DSWA");
//       ymsnd.port_b_read_callback().set_ioport("DSWB");
//       ymsnd.add_route(ALL_OUTPUTS, "speaker", 0.3);        // ⚠️ NIENTE irq_handler
//   }
//   void arkanoid2_state::arknoid2(machine_config &config) {
//       plumppop(config);
//       m_maincpu->set_vblank_int("screen", FUNC(arkanoid2_state::mcu_interrupt));
//       m_subcpu->set_addrmap(AS_PROGRAM, &arkanoid2_state::arknoid2_sub_map);
//       m_mcu->set_disable();                                // l'8742 non c'e'
//   }
//   GAME( 1987, arknoid2b, arknoid2, arknoid2, arknid2u, arknoid2_state,
//         empty_init, ROT270, "bootleg",
//         "Arkanoid: Revenge of DOH (Japan bootleg)", MACHINE_SUPPORTS_SAVE )
//
// ⛔⛔⛔ **ROT270**, e questa riga e' stata letta col `grep` sul file scaricato,
// non chiesta a un riassunto. Al primo giro un riassunto aveva risposto «ROT0,
// Arkanoid 2 - Revenge of Doh!» — riga sbagliata E titolo sbagliato — e su
// quella base geometria e menu erano gia' stati scritti. L'ha smentito
// l'IMMAGINE dell'harness, prima del flash
// ([[feedback_verify_against_source_not_copy]]: la fonte si legge verbatim; e
// [[feedback_dump_framebuffer_first]]: l'orientamento si guarda).
//
// ⛔ Le differenze rispetto al sorgente sono SOLO quelle che l'ambiente impone
//    o che la FONTE corregge, e sono CINQUE, tutte dichiarate:
//
//  1) ⛔⛔ **COLORI**: `arkanoid2_palette.h` di SPINNERINO e' **byte-swapped**
//     per il suo display SPI. Il pannello DSI li vuole NATIVI: l'header lo
//     rigenera `romconv_arkanoid2.py`, che in `--verifica` rimette lo scambio e
//     prova che e' l'UNICA differenza (4 confronti su 4 identici). Trappola
//     gia' pagata su 1942, Bomb Jack, Burnin' Rubber, Nibbler e ARKANOID 1.
//
//  2) ⛔⛔⛔ **ORIENTAMENTO**: il sorgente, in `render_row()`, ribalta il quadro
//     di 180 gradi («*frame_scratch e' in orientamento MAME ROT270 originale,
//     che sul nostro display appare capovolto rispetto ad Arkanoid 1*»). Qui
//     **NON si ribalta niente**, e non e' una svista: quel giro sta nella loro
//     funzione di ADATTAMENTO AL PANNELLO — su SPINNERINO tutti i giochi
//     passano per la stessa cornice, e questo e' ROT270 mentre ARKANOID 1 e'
//     ROT90, cioe' esattamente 180 gradi di differenza. Su questa console il
//     quadro resta come lo fa MAME e a girarlo pensano il PPA e il pannello
//     motorizzato, come per BATSUGUN e RAIDEN (anche loro ROT270).
//     ⭐ **Verificato, non dedotto**: `mk_ark2test.py` fa girare il gioco sul PC
//     col codice VERO e il titolo, ruotato di 90 gradi come lo vede il
//     giocatore, e' **identico allo screenshot di MAME: 0 pixel diversi su
//     57.344** una volta quantizzato a RGB565 (l'unico scarto atteso).
//
//  3) ⛔⛔⛔ **AUDIO**: al posto della stima a onde quadre del sorgente (SSG
//     approssimata + FM finta a onde quadre + timer del chip simulato a mano)
//     si usa **UN YM2203 VERO**, il core `fm.c` che su questa console gira gia'
//     in Black Tiger, Commando e Ghosts'n Goblins. La fonte per l'ARCHITETTURA
//     di un porting e' il porting che gira **su questa scheda**
//     ([[feedback_porta_non_riprogettare]] punto 4), e per lo YM2203 quello e'
//     `commando.cpp`, da cui questo blocco e' trascritto riga per riga.
//     ⭐ Cade cosi' anche il timer A/B simulato a mano nel `run_frame` del
//     sorgente (83 e 5 tick per fetta, costanti stimate): **MAME non collega
//     nessun `irq_handler` al YM2203**, quindi sull'hardware vero quel chip non
//     interrompe nessuno e il tempo del driver sonoro lo da' il vblank.
//
//  4) **INTERRUPT**: `irq0_line_hold` / `HOLD_LINE` vuol dire linea TENUTA
//     ALTA finche' non viene servita. Il core di Marat, se si chiama `IntZ80`
//     a interrupt mascherati, l'interrupt lo BUTTA VIA — e' il difetto di 1944,
//     che si vede come musica lenta e non come blocco
//     ([[feedback_irq_di_livello_non_si_scarta]]). Il sorgente chiamava
//     `IntZ80` e basta; qui si alza `IRequest` e la si serve appena IFF1 lo
//     consente.
//
//  5) **INPUT**: `bt_get_buttons()` al posto di `input->buttons_get()`, e il
//     paddle dal gamepad **e** dall'EC11 dietro l'MCP23017 (la quadratura si
//     campiona in un task invece che in una ISR: un bus I2C non si legge da un
//     interrupt). Stessa forma di `arkanoid.cpp`.
//
// ⛔ E una cosa TOLTA: i `Serial.println` del sorgente. Su questa scheda le
//    raffiche per quadro affogano il task ([[feedback_p4_no_serial]]).
//
// ⭐ ROM, grafica, tavolozza E logo del menu stanno in FLASH: questo modulo non
//    apre nessun file sulla microSD.
// ============================================================================
// ⚡⚡ L'IDE compila a -Os e qui dentro ci sono DUE interpreti Z80 (33.600 passi
// per quadro) piu' due blitter per pixel su 256x224
// ([[m68k_ottimizzazioni_cabinatone]] punto 2: la stessa svista era costata 10
// fps su Batsugun).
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
  #define ARK2_HAS_PPA 1
#else
  #define ARK2_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "font8x8.h"
#include "audio_pce.h"
#include "ec11_mcp.h"
#include "arkanoid2.h"

extern "C" {
#include "cpus/z80/Z80.h"
}
#include "z80_bus.h"

// core FM di MAME (fm.c, versione vgmplay trimmata a solo YM2203). fm.h e' C
// puro e NON ha guardie __cplusplus: senza extern "C" i simboli verrebbero
// cercati decorati. Stessa nota di blktiger.cpp e commando.cpp.
extern "C" {
#include "fm.h"
}

#include "machines/arkanoid2/arkanoid2_dipswitches.h"
#include "machines/arkanoid2/arkanoid2_rom_main.h"   // [65536] boot.11c
#include "machines/arkanoid2/arkanoid2_rom_sub.h"    // [65536] b08_13.3e
#include "machines/arkanoid2/arkanoid2_gfx.h"        // [1 MB]  4096 tile 16x16
#include "machines/arkanoid2/arkanoid2_palette.h"    // [512]   RGB565 NATIVI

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
//   m_screen->set_size(32*8, 32*8);                       // 256x256
//   m_screen->set_visarea(0*8, 32*8-1, 2*8, 30*8-1);      // X 0..255, Y 16..239
// cioe' visibile **256x224 ORIZZONTALE**, e `GAME( ..., arknoid2b, ..., ROT270 )`:
// il tubo sta GIRATO, quindi il pannello motorizzato va messo in verticale
// (`verticale = true` nella tabella di spinner_menu.cpp).
//
// ⛔⛔⛔ ARKANOID 1 E' ROT90, QUESTO E' **ROT270**: girati nei versi OPPOSTI.
// Due giochi con lo stesso nome, lo stesso quadro 256x224 e la stessa manopola,
// e l'unica cosa che li distingue e' proprio quella che si copierebbe senza
// guardare ([[feedback_costante_del_primo_caso]]).
//
// ⭐⭐ IL BUFFER RESTA ORIZZONTALE e a girarlo pensa il PANNELLO, come per
// BATSUGUN, RAIDEN, MAZINGER e ARKANOID 1 — al contrario di NIBBLER, FROGGER e
// COMMANDO, i cui blitter escono gia' verticali.
//
// ⛔⛔ ROTAZIONE DEL PPA = **0**, e la corrispondenza e' gia' MISURATA su questa
// console, su tre giochi:
//     MAME ROT270 -> PPA 0     (BATSUGUN, RAIDEN)
//     MAME ROT90  -> PPA 180   (MAZINGER Z, ARKANOID 1)
// Arkanoid 2 e' ROT270 -> **PPA 0**. Con 0/180 gli assi NON si scambiano (al
// contrario di 90/270), quindi la scala X resta sull'asse X del gioco.
// ⭐ E non e' solo la tabella: l'harness fa girare il gioco sul PC e il titolo
// **ruotato di 90 gradi, cioe' come lo vede il giocatore, e' identico allo
// screenshot di MAME — 0 pixel diversi su 57.344**. Ruotandolo dall'altra parte
// ne cadono 15.650 nella sola maschera del nero. Guardato, non dedotto.
//
// ⭐ Al PPA serve quindi solo la SCALA. Il pixel non e' quadro: il tubo e' 4:3 e
// sta girato, quindi il giocatore vede un **3:4** con dentro 224 campioni in
// larghezza e 256 in altezza. Le scale del PPA sono multipli di 1/16 e perche'
// il rapporto finale sia 3:4 esatto serve `(224a)/(256b) = 3/4` cioe' `a/b = 6/7`:
//     a = 42, b = 49 :  588 x 784   <- scelta (588 <= 600, 784 <= 1024)
//     a = 48, b = 56 :  672 x 896   -> 672 > 600, non ci sta
// Sono le stesse 42/16 e 49/16 di ARKANOID 1, NIBBLER e GYRUSS, ma ci si arriva
// dal `set_visarea` di QUESTO gioco.
//   asse X del gioco (256) -> 784 nel framebuffer = 49/16 = 3,0625
//   asse Y del gioco (224) -> 588 nel framebuffer = 42/16 = 2,625
// e il pannello, girando, li presenta al giocatore come 588 x 784.
#define ARK2_W    256                    // il quadro nativo, ORIZZONTALE
#define ARK2_H    224

#define ARK2_ROT_PPA PPA_SRM_ROTATION_ANGLE_0
#define GW    784                        // 256 x 3,0625 (49/16)
#define GH    588                        // 224 x 2,625  (42/16)
#define ARK2_OX ((LCD_H_RES - GW) / 2)
#define ARK2_OY ((LCD_V_RES - GH) / 2)

#define FRAME_US 16667                   // 60 Hz, come tutti gli altri giochi

// ============================================================================
// ⚡ OVERLAY DELLE PRESTAZIONI — 1 = acceso, 0 = spento (e a costo zero).
// E' uno STRUMENTO DI MISURA PERMANENTE, messo una volta: **non** un flash
// diagnostico. [[feedback_no_debug_static_only]] vieta il ciclo
// misura->flash->misura->flash, ma chiede esattamente questo — un indicatore
// stabile da cui leggere la RIPARTIZIONE, per poi applicare tutti gli
// interventi insieme in UN solo flash.
// ⭐⭐⭐ Ed e' la regola che su questa console e' costata di piu' impararla:
// *«quando il difetto e' di PRESTAZIONI e non si sa quale sottosistema e' in
// ritardo, il primo flash e' lo STRUMENTO, non un tentativo di cura»*
// ([[feedback_una_modifica_per_flash]], dopo cinque flash di ipotesi sul PC
// Engine). Su SHINOBI ha poi impedito la mossa sbagliata al primo colpo.
// ⭐ Da spento non costa NIENTE: si verifica compilando due volte e
// confrontando la riga delle variabili globali
// ([[feedback_fps_a_passo_fisso_sono_ciechi]]).
// Si disegna nella BANDA NERA del pannello, mai dentro `fb`: vedi
// `ark2_perf_disegna()`.
// ============================================================================
// ⚡ SPENTO il 2026-08-27 a ottimizzazione conclusa, su richiesta dell'utente:
// serviva a DECIDERE dove intervenire, non a giocare. Ha fatto il suo lavoro in
// un colpo solo — il referto `FPS 42 · CAR 140% · CPU 13,6 · REN 4,4 · SCA 5,3`
// ha detto che il collo era la CPU e ha scagionato l'audio (`AUD 498` su 500) e
// la memoria (`FB INT`) senza spendere un flash per provarli.
// Da spento non costa NIENTE — misurato compilando due volte: **2.534 byte di
// flash e 168 di globali** fra le due versioni. Rimetterlo a 1 lo fa ricomparire
// tale e quale: misure, colori e posizione nella banda sono tutte ancora qui.
// ⏳ E resta la cosa da guardare per prima se un giorno sembrasse lento, perche'
// **il referto DOPO le due cure non e' mai stato letto**: la previsione era
// CPU ~7,6 · SCA ~0 -> CAR ~72%, e nessuno l'ha ancora confrontata coi numeri
// veri ([[feedback_tasto_esiste_ma_non_arriva]] corollario 3: la spia va letta
// prima di esultare — qui il sintomo e' sparito e la spia si e' spenta con lui).
#define ARK2_FPS_OVERLAY 0
// ============================================================================

// ⚠️ 4200 giri da 4 passi per CPU: e' `ARK2_MAIN_ITER_PER_FRAME` del sorgente,
// con la sua nota («*sub a ITER 4200 = ~100k cycles/frame = MAME-accurate;
// aumentare oltre saturerebbe la CPU del P4 -> il frame rate scende e la musica
// RALLENTA invece di accelerare*»). ⛔ Non e' una manopola di velocita': i due
// numeri muovono gioco E musica insieme.
#define ARK2_MAIN_ITER_PER_FRAME 4200
#define ARK2_SUB_ITER_PER_FRAME  4200
#define ARK2_INTERLEAVE          8
// La fetta in cui scatta il vblank (buffer flip del X1-001 + IRQ alle due CPU).
#define ARK2_SLICE_VBLANK        6

// ── la memoria del gioco, stesso taglio del sorgente ──
#define ARK2_MAIN_RAM_SZ   0x4000        // 16 KB, banchi 0 e 1 di 0x8000-0xBFFF
#define ARK2_SUB_RAM_SZ    0x1000        //  4 KB, sub 0xD000-0xDFFF
#define ARK2_SHARED_RAM_SZ 0x1000        //  4 KB, 0xE000-0xEFFF, condivisa
#define ARK2_SPRCODE_N     0x2000        // word: 8 KB visibili + 8 KB di scorta
#define ARK2_SPRYLOW_SZ    0x300         // 0xF000-0xF2FF (dentro c'e' lo scroll)

// ---------------------------------------------------------------- audio
// ⭐ UN YM2203 VERO (core `fm.c`), non la stima del sorgente: e' lo stesso chip
// di Black Tiger, Commando e GnG, e su questa console gira gia'. Cambia solo il
// clock: MAME `YM2203(config, "ymsnd", XTAL(12'000'000)/4)` -> **3.000.000 Hz**,
// contro gli 1.500.000 di Commando e i 3.579.545 di Black Tiger.
// La parte SSG la scala fm.c da sola e la consegna alle callback qui sotto.
//
// ⭐ TRAPPOLA gia' pagata su Bubble Bobble: le macro INTERNAL_TIMER_A/B di fm.c
// fanno avanzare il timer **SOLO se ST->timer_handler == NULL**. Qui il timer
// interno non serve — MAME non collega nessun `irq_handler` al chip, quindi
// sull'hardware vero il YM2203 non interrompe nessuno — ma **TimerHandler resta
// NULL** lo stesso, che e' la forma sicura, e **IRQHandler e' NULL** perche'
// quella e' la fonte.
#define AUD_RATE      PCE_SAMPLERATE     // 32000, clock dell'I2S/ES8311
#define YM_CLOCK      3000000            // XTAL 12 MHz / 4, dal driver
#define AUD_CHUNK     64
// GUADAGNO DEL MIX. Il chip esce a fondo scala +-32767 (fm.c fa Limit()) e la
// SSG ci si somma sopra: **serve attenuare**. MAME instrada l'unico chip a 0.30;
// 1/2 e' il compromesso di questa console (piu' forte di MAME perche'
// l'altoparlante e' piccolo, ma con margine prima della tosatura), la meta'
// dell'attenuazione di Commando e Black Tiger perche' li' i chip erano DUE.
// Se risultasse distorto, scendere a 1/3.
#define AUD_GAIN_NUM  1
#define AUD_GAIN_DEN  2

// ---------------------------------------------------------------- paddle
// ⛔⛔ NON E' IL DIAL A 8 BIT DI ARKANOID 1. Qui il sub legge un **uPD4701**
// (MAME: `map(0xf000, 0xf003).r(m_upd4701, FUNC(upd4701_device::read_xy))`),
// cioe' un contatore a **12 bit** che il gioco usa come ENCODER: guarda di
// quanto e' cambiato fra una lettura e l'altra. Da cui due conseguenze scritte
// nel sorgente e trascritte qui:
//   - **niente clamp** su `paddle_pos`: il sorgente aveva un `PADDLE_MAX 0x800`
//     e l'ha tolto, perche' a saturazione i delta nel verso opposto andavano
//     persi e «*alla 2a vita il paddle non poteva piu' andare a sinistra*»;
//   - il passo per scatto e' **il triplo** di quello di ARKANOID 1, e questo
//     rapporto NON e' inventato: sul porting che gira sono 12 unita' per
//     transizione di quadratura contro le 4 di Arkanoid 1 (`ARK2_EC11_STEP 2`
//     su un dial che avanza di 6, contro `EC11_PADDLE_STEP 4`). Qui la base per
//     transizione al livello NEUTRO e' `EC11_BASE16/16 = 2`, quindi 3x = 6.
// ⭐ Il livello di sensibilita' del menu IMPOSTAZIONI scala anche questo, con la
// stessa formula (`base16 * livello / 5`): il rapporto 3:1 fra i due Arkanoid
// resta vero a ogni livello.
#define ARK2_EC11_PASSO16  (EC11_BASE16 * 3)
#define ARK2_JOY_PASSO     8             // gamepad sinistra/destra, dal sorgente
// 1 se sul cabinato la racchetta va al contrario. ⚠️ DUE costanti separate: il
// verso del gamepad e quello dell'encoder dipendono da due cose diverse (la
// mappa dei tasti e come sono cablate le fasi), e legarli vorrebbe dire che
// sistemandone uno si rompe l'altro. Stessa scelta di arkanoid.cpp.
#define ARK2_PADDLE_INVERTE 0
#define ARK2_EC11_INVERTE   0

// ---------------------------------------------------------- stato della macchina
static Z80      cpu[2];
static int      current_cpu = 0;

static uint16_t *fb = nullptr, *gamebuf = nullptr;
static size_t    fb_sz = 0, gb_sz = 0;
static void     *panel_fb = nullptr;
#if ARK2_HAS_PPA
static ppa_client_handle_t ppa = nullptr;
static bool ppa_ok = false;
// ⚡⚡ PPA NON BLOCCANTE (2026-08-27, dopo il referto dal cabinato).
// Il PPA e' un acceleratore HARDWARE: con `PPA_TRANS_MODE_BLOCKING` il core 1
// restava fermo ad aspettarlo — **SCA 5,3 ms per quadro MISURATI con l'overlay**,
// cioe' il 23% del lavoro buttato in un'attesa. Avviandolo e basta, quel tempo si
// sovrappone all'emulazione del quadro DOPO e l'attesa vera diventa quasi zero.
// ⭐ Non e' una stima: e' **lo stesso identico numero** che RAIDEN aveva misurato
// prima di fare questa modifica, e li' e' gia' confermata sul cabinato.
// ⚠️ Il prezzo e' una regola di sequenza: finche' il PPA non ha finito, `fb` NON
// si tocca (lo sta leggendo) e la banda del pannello NEMMENO (le sincronizzazioni
// della cache lavorano su righe INTERE, che attraversano il rettangolo che il PPA
// sta scrivendo). Per questo nel ciclo l'attesa sta **subito prima** del disegno,
// e barra del volume e overlay vengono dopo di essa. Nessun buffer in piu':
// l'unica cosa che cambia e' l'ORDINE.
static SemaphoreHandle_t ppa_fatto = nullptr;
static volatile bool     ppa_in_corso = false;
static bool              ppa_async = false;   // spento se la registrazione fallisce

// gira in contesto di INTERRUZIONE: solo la Give, niente altro.
static bool IRAM_ATTR ark2_ppa_done(ppa_client_handle_t c, ppa_event_data_t *d, void *ud)
{
    (void)c; (void)d;
    BaseType_t sveglia = pdFALSE;
    xSemaphoreGiveFromISR((SemaphoreHandle_t)ud, &sveglia);
    return sveglia == pdTRUE;
}

// Aspetta che il PPA abbia finito. Da chiamare PRIMA di riscrivere `fb` o la
// banda del pannello. Se il PPA e' bloccante non fa niente.
static void ark2_ppa_attendi(void)
{
    if (!ppa_in_corso) return;
    // ⚠️ Timeout di sicurezza: un semaforo che non arriva non deve poter piantare
    // il gioco per sempre — al massimo si perde un quadro.
    xSemaphoreTake(ppa_fatto, pdMS_TO_TICKS(100));
    ppa_in_corso = false;
}
#else
static inline void ark2_ppa_attendi(void) {}
#endif
static bool ppa_direct = false;

static uint8_t  *main_ram   = nullptr;   // 16 KB
static uint8_t  *sub_ram    = nullptr;   //  4 KB
static uint8_t  *shared_ram = nullptr;   //  4 KB
static uint16_t *spritecode = nullptr;   // 0x2000 word
static uint8_t  *spriteylow = nullptr;   // 0x300 byte

static uint8_t  main_bank   = 2;         // bit 0..2 di 0xF600 (MAME parte da 2)
static uint8_t  sub_bank    = 0;         // 0..3, scritto a 0xA000 dal sub
static bool     sub_running = false;     // bit 4 di 0xF600

static uint8_t  sprite_ctrl[4] = { 0, 0, 0, 0 };   // 0xF300-0xF303
static uint8_t  sprite_bg_flag = 0;                // 0xF400

// ⭐ La tavolozza in RAM interna: e' letta UNA VOLTA PER PIXEL DISEGNATO
// (~57.000 volte per quadro nel caso peggiore) e sono solo 1.024 byte
// ([[feedback_ottimizzare_contando_accessi]]: non conta quanta memoria si
// sposta, conta quanti accessi la toccano).
static uint16_t ark2_pal[512];

// il paddle dell'uPD4701: un contatore, non una posizione. Vedi «paddle».
static int      paddle_pos = 0;

// ── stub dell'MCU 8042 (port da MAME `arknoid2_state`) ──
// Senza questo il main resta bloccato ad aspettare che l'MCU risponda
// all'handshake. Trascritto verbatim dal sorgente.
static int      mcu_initializing = 3;
static int      mcu_command      = 0;
static uint8_t  mcu_credits      = 0;
static int      mcu_readcredits  = 0;
static uint8_t  mcu_reportcoin   = 0;
static uint8_t  mcu_coinage[4]   = { 1, 1, 1, 1 };
static int      mcu_coinage_init = 0;
static uint8_t  mcu_coins_a      = 0;
static uint8_t  mcu_coins_b      = 0;
static uint8_t  mcu_insertcoin   = 0;

// ⭐ CONTATORI DI COLLAUDO, non di debug: li legge l'harness sul PC, sul device
// non li guarda nessuno ([[feedback_chip_finto_risponde_bugia]]: uno stub va
// MISURATO, non dichiarato innocuo).
static unsigned long l_paddle = 0, l_dsw = 0, l_mcu = 0;

// ⭐ Blocchi audio prodotti, per la riga AUD dell'overlay. Attesi
// **AUD_RATE/AUD_CHUNK = 500** al secondo: se scendono, il task audio non sta in
// pari — ed e' la firma di [[feedback_task_audio_indietro_watchdog]] (musica
// lenta e riavvii sono LO STESSO difetto). Senza questo numero non si
// distinguerebbe da un problema di emulazione.
// ⚠️ `volatile`: la scrive il task audio sul core 0 e la legge il ciclo del
// gioco sul core 1 ([[feedback_chi_disegna_su_quale_core]]).
static volatile uint32_t ark2_aud_blocchi = 0;
// dove e' finito il framebuffer: e' la prima cosa da guardare se e' lento
// ([[feedback_ottimizzare_contando_accessi]], caso POPEYE).
static bool fb_interno = false;

static void ark2_ym_write(int port, uint8_t v);      // sotto, sezione audio
static uint8_t ark2_ym_read(int port);

static void mcu_reset_state(void)
{
    mcu_initializing = 3;
    mcu_command      = 0;
    mcu_credits      = 0;
    mcu_readcredits  = 0;
    mcu_reportcoin   = 0;
    mcu_coinage_init = 0;
    mcu_coinage[0] = mcu_coinage[1] = mcu_coinage[2] = mcu_coinage[3] = 1;
    mcu_coins_a    = 0;
    mcu_coins_b    = 0;
    mcu_insertcoin = 0;
}

static void mcu_handle_coins(int coin)
{
    if (coin & 0x08) {
        mcu_reportcoin = coin;
    } else if (coin && coin != mcu_insertcoin) {
        if (coin & 0x01) {
            mcu_coins_a++;
            if (mcu_coins_a >= mcu_coinage[0]) {
                mcu_coins_a -= mcu_coinage[0];
                mcu_credits += mcu_coinage[1];
                if (mcu_credits >= 9) mcu_credits = 9;
            }
        }
        if (coin & 0x02) {
            mcu_coins_b++;
            if (mcu_coins_b >= mcu_coinage[2]) {
                mcu_coins_b -= mcu_coinage[2];
                mcu_credits += mcu_coinage[3];
                if (mcu_credits >= 9) mcu_credits = 9;
            }
        }
        if (coin & 0x04) mcu_credits++;
        mcu_reportcoin = coin;
    } else {
        mcu_reportcoin = 0;
    }
    mcu_insertcoin = coin;
}

// ============================================================ bus Z80
// Trascritto alla lettera da rdZ80/wrZ80/opZ80 del sorgente. La mappa e'
// `prompal_main_map` + `arknoid2_sub_map` di MAME:
//   MAIN  0x0000-0x7FFF ROM          0xE000-0xEFFF RAM condivisa
//         0x8000-0xBFFF banco        0xF000-0xF2FF spriteylow + scroll
//         0xC000-0xCFFF spritecode basso            0xF300-0xF303 controllo
//         0xD000-0xDFFF spritecode alto             0xF400 bandiera sfondo
//                                                   0xF600 banco + reset del sub
//   SUB   0x0000-0x7FFF ROM          0xC000-0xC001 MCU (dato / comando)
//         0x8000-0x9FFF banco        0xD000-0xDFFF RAM privata
//         0xA000 banco + reset MCU   0xE000-0xEFFF RAM condivisa
//         0xB000/0xB001 YM2203       0xF000-0xF003 uPD4701 (il paddle)
static uint8_t ark2_rd(uint16_t a)
{
    if (current_cpu == 1) {
        // ---- SUB ----
        if (a < 0x8000) return arkanoid2_rom_sub[a];
        if (a <= 0x9FFF) {
            const uint32_t off = 0x8000u + (uint32_t)(sub_bank & 0x03) * 0x2000u + (a - 0x8000u);
            return (off < 65536u) ? arkanoid2_rom_sub[off] : 0xFF;
        }
        if (a == 0xA000) return 0xFF;
        if (a == 0xB000) return ark2_ym_read(0);        // stato del chip
        if (a == 0xB001) { l_dsw++; return ark2_ym_read(1); }   // dato (dip su A/B)

        // MCU 8042: `mcu_r` di MAME, trascritta
        if (a == 0xC000) {
            l_mcu++;
            if (mcu_initializing) {
                static const uint8_t avvio[] = { 0x55, 0xAA, 0x5A };
                mcu_initializing--;
                return avvio[2 - mcu_initializing];
            }
            switch (mcu_command) {
            case 0x41: return mcu_credits;
            case 0xC1:
                if (mcu_readcredits == 0) {
                    mcu_readcredits = 1;
                    if (mcu_reportcoin & 0x08) { mcu_initializing = 3; return 0xEE; }  // tilt
                    return mcu_credits;
                }
                // IN0: bit 4 = BUTTON1, bit 7 = START1, tutti e due ATTIVI BASSI
                {
                    const uint8_t k = bt_get_buttons();
                    uint8_t v = 0xFF;
                    if (k & B_FIRE)  v &= ~(1 << 4);
                    if (k & B_START) v &= ~(1 << 7);
                    return v;
                }
            default: return 0xFF;
            }
        }
        if (a == 0xC001) {
            if (mcu_reportcoin & 0x08) return 0xE1;
            if (mcu_reportcoin & 0x01) return 0x11;
            if (mcu_reportcoin & 0x02) return 0x21;
            if (mcu_reportcoin & 0x04) return 0x31;
            return 0x01;
        }
        if (a >= 0xD000 && a <= 0xDFFF) return sub_ram[a - 0xD000];
        if (a >= 0xE000 && a <= 0xEFFF) return shared_ram[a - 0xE000];
        // uPD4701: X a 12 bit, Y non cablato
        if (a >= 0xF000 && a <= 0xF003) {
            l_paddle++;
            const int p = paddle_pos & 0x0FFF;
            switch (a) {
            case 0xF000: return (uint8_t)(p & 0xFF);
            case 0xF001: return (uint8_t)((p >> 8) & 0x0F);
            default:     return 0x00;              // asse Y: non usato
            }
        }
        return 0xFF;
    }

    // ---- MAIN ----
    if (a < 0x8000) return arkanoid2_rom_main[a];
    if (a <= 0xBFFF) {
        if (main_bank <= 1) return main_ram[a - 0x8000];
        const uint32_t off = (uint32_t)main_bank * 0x4000u + (a - 0x8000u);
        return (off < 65536u) ? arkanoid2_rom_main[off] : 0xFF;
    }
    if (a <= 0xCFFF) return (uint8_t)(spritecode[a - 0xC000] & 0xFF);
    if (a <= 0xDFFF) return (uint8_t)((spritecode[a - 0xD000] >> 8) & 0xFF);
    if (a <= 0xEFFF) return shared_ram[a - 0xE000];
    if (a <= 0xF2FF) return spriteylow[a - 0xF000];
    if (a <= 0xF3FF) return sprite_ctrl[a & 0x03];
    if (a == 0xF400) return sprite_bg_flag;
    // 0xF800-0xFBFF sarebbe la tavolozza: `map(0xf800, 0xfbff).nopw()`, cioe' su
    // questo hardware i colori stanno in PROM e la scrittura del gioco si butta.
    return 0xFF;
}

static void ark2_wr(uint16_t a, uint8_t v)
{
    if (current_cpu == 1) {
        // ---- SUB ----
        if (a < 0xA000) return;                         // ROM e banco: sola lettura
        if (a == 0xA000) {
            sub_bank = v & 0x03;
            if (v & 0x04) mcu_reset_state();            // bit 2 = reset dell'MCU
            return;
        }
        if (a == 0xB000) { ark2_ym_write(0, v); return; }
        if (a == 0xB001) { ark2_ym_write(1, v); return; }
        if (a == 0xC000) {                              // `mcu_w`, dato
            if (mcu_command == 0x41) mcu_credits = (uint8_t)(mcu_credits + v);
            return;
        }
        if (a == 0xC001) {                              // `mcu_w`, comando
            if (mcu_initializing && mcu_coinage_init < 4)
                mcu_coinage[mcu_coinage_init++] = v;
            if (v == 0xC1) mcu_readcredits = 0;
            if (v == 0x15 && mcu_credits) mcu_credits--;
            mcu_command = v;
            return;
        }
        if (a >= 0xD000 && a <= 0xDFFF) { sub_ram[a - 0xD000] = v; return; }
        if (a >= 0xE000 && a <= 0xEFFF) { shared_ram[a - 0xE000] = v; return; }
        return;
    }

    // ---- MAIN ----
    if (a < 0x8000) return;
    if (a <= 0xBFFF) {
        if (main_bank <= 1) main_ram[a - 0x8000] = v;   // banchi 2..7 = ROM
        return;
    }
    if (a <= 0xCFFF) {                                  // codice sprite, byte basso
        const unsigned off = a - 0xC000;
        spritecode[off] = (uint16_t)((spritecode[off] & 0xFF00) | v);
        return;
    }
    if (a <= 0xDFFF) {                                  // codice sprite, byte alto
        const unsigned off = a - 0xD000;
        spritecode[off] = (uint16_t)((spritecode[off] & 0x00FF) | ((uint16_t)v << 8));
        return;
    }
    if (a <= 0xEFFF) { shared_ram[a - 0xE000] = v; return; }
    if (a <= 0xF2FF) { spriteylow[a - 0xF000] = v; return; }
    if (a <= 0xF3FF) { sprite_ctrl[a & 0x03] = v; return; }
    if (a == 0xF400) { sprite_bg_flag = v; return; }
    if (a == 0xF600) {
        main_bank = v & 0x07;
        const bool nuovo = (v & 0x10) != 0;
        // ⚠️ Il sorgente resetta il sub sia sul fronte di salita sia quando la
        // linea torna bassa: trascritto com'e'. `current_cpu` va salvato, perche'
        // qui dentro sta girando il MAIN e ResetZ80 non deve far credere al bus
        // di essere sull'altra CPU ([[feedback_porta_non_riprogettare]]).
        if ((nuovo && !sub_running) || !nuovo) {
            const int salva = current_cpu;
            current_cpu = 1;
            ResetZ80(&cpu[1]);
            current_cpu = salva;
        }
        sub_running = nuovo;
        return;
    }
}

// Arkanoid 2 non ha opcode cifrati: il fetch e' una lettura normale (nel
// sorgente `opZ80` chiama `rdZ80`), ma la scorciatoia sulla ROM fissa vale il
// grosso dei casi e salta tutta la catena di if.
static uint8_t ark2_op(uint16_t a)
{
    if (a < 0x8000)
        return (current_cpu == 1) ? arkanoid2_rom_sub[a] : arkanoid2_rom_main[a];
    return ark2_rd(a);
}

static uint8_t ark2_in(uint16_t p)             { (void)p; return 0xFF; }
static void    ark2_out(uint16_t p, uint8_t v) { (void)p; (void)v; }

static const Z80Bus ARK2_BUS = { ark2_rd, ark2_wr, ark2_in, ark2_out, ark2_op };

// ============================================================ disegno
// ⭐ I due blitter del X1-001 sono presi VERBATIM dal sorgente, che a sua volta
// li ha portati da MAME `devices/video/x1_001.cpp`. L'unica differenza e' la
// destinazione: `fb` (256x224, il quadro intero) invece del loro `frame_scratch`
// — che e' esattamente la stessa cosa, con lo stesso taglio delle righe di
// blanking (MAME visibile y 16..239 -> qui 0..223).
//
// ⛔ E NIENTE ROTAZIONE: vedi il punto 2 in testa al file.

// La grafica e' gia' decodificata: 1 byte per pixel, 16x16 = 256 byte per tile.
static inline const uint8_t *ark2_tile(uint16_t tile)
{
    return &arkanoid2_gfx[(size_t)tile * 256];
}

static void ark2_blit_tile(uint16_t tile, int x, int y, uint8_t color_base,
                           bool flipx, bool flipy, uint8_t transpen)
{
    if (y >= ARK2_H || y + 16 <= 0) return;
    if (x >= ARK2_W || x + 16 <= 0) return;
    const uint8_t *tile_pix = ark2_tile(tile);
    const unsigned pal_off = ((unsigned)color_base << 4);
    const int dx_lo = (x < 0) ? -x : 0;
    const int dx_hi = (x + 16 > ARK2_W) ? (ARK2_W - x) : 16;
    for (int dy = 0; dy < 16; dy++) {
        const int sy = y + dy;
        if (sy < 0 || sy >= ARK2_H) continue;
        const int src_y = flipy ? (15 - dy) : dy;
        const uint8_t *row_pix = &tile_pix[src_y * 16];
        uint16_t *row = &fb[(size_t)sy * ARK2_W + x];
        if (!flipx) {
            for (int dx = dx_lo; dx < dx_hi; dx++) {
                const uint8_t pix = row_pix[dx];
                if (pix != transpen) row[dx] = ark2_pal[pal_off | pix];
            }
        } else {
            for (int dx = dx_lo; dx < dx_hi; dx++) {
                const uint8_t pix = row_pix[15 - dx];
                if (pix != transpen) row[dx] = ark2_pal[pal_off | pix];
            }
        }
    }
}

// `tnzs_eof` di MAME: scambio dei banchi a fine vblank (X1-001).
static void ark2_tnzs_eof(uint8_t ctrl2)
{
    if (~ctrl2 & 0x20) {
        if (ctrl2 & 0x40) {
            for (int i = 0; i < 0x400; i++) spritecode[i] = spritecode[0x0800 + i];
        } else {
            for (int i = 0; i < 0x400; i++) spritecode[0x0800 + i] = spritecode[i];
        }
        for (int i = 0; i < 0x400; i++) spritecode[0x0400 + i] = spritecode[0x0C00 + i];
    }
}

// `draw_foreground` di MAME:
//   screen_y_top = (max_y - (sy_raw + yoffs)) & 0xFF, con max_y = 256 e
//   yoffs = 0x0E (il secondo di `set_fg_yoffsets(-0x12, 0x0e)`, quello senza
//   flip) -> (242 - sy_raw) & 0xFF. Poi da MAME a noi: -16 righe di blanking.
static void ark2_draw_foreground(void)
{
    const uint8_t ctrl2 = sprite_ctrl[1];
    const uint16_t *char_ptr = &spritecode[0];
    const uint16_t *x_ptr    = &spritecode[0x200];
    if ((ctrl2 ^ (~ctrl2 << 1)) & 0x40) { char_ptr += 0x800; x_ptr += 0x800; }

    for (int i = 0x1FF; i >= 0; i--) {
        const uint16_t raw = char_ptr[i];
        if (raw == 0xFFFF) continue;
        const uint16_t code = raw & 0x3FFF;
        if (code >= 4096) continue;
        const uint16_t xraw  = x_ptr[i];
        const uint8_t  color = (uint8_t)((xraw >> 11) & 0x1F);
        const int sx_raw = (int)(xraw & 0x00FF) - (int)(xraw & 0x0100);   // 9 bit con segno
        const int sy_raw = spriteylow[i] & 0xFF;
        const bool flipx = (raw & 0x8000) != 0;
        const bool flipy = (raw & 0x4000) != 0;
        const int mame_y_top = (242 - sy_raw) & 0xFF;
        ark2_blit_tile(code, sx_raw, mame_y_top - 16, color, flipx, flipy, 0);
    }
}

// `draw_background` di MAME: numcol colonne da 0x20 voci, scroll per colonna,
// scambio dei banchi dal bit 6 di `sprite_ctrl[1]`.
//   `set_bg_yoffsets(0x1, -0x1)` -> yoffs = -1 senza flip, +1 con flip.
// ⚠️ Il registro «upper» (sprite_ctrl[2]/[3]) in arknoid2 e' sempre 0 e MAME
// non lo usa: come nel sorgente, qui non c'e'.
static void ark2_draw_background(void)
{
    const uint8_t ctrl  = sprite_ctrl[0];
    const uint8_t ctrl2 = sprite_ctrl[1];
    int numcol = ctrl2 & 0x0F;
    if (numcol == 1) numcol = 16;
    if (numcol == 0) return;

    int startcol = 0;
    if (ctrl & 0x01) startcol += 0x4;
    if (ctrl & 0x02) startcol += 0x8;

    const bool flip  = (ctrl & 0x40) != 0;
    const int  yoffs = flip ? +1 : -1;

    const uint16_t bank = ((ctrl2 ^ (~ctrl2 << 1)) & 0x40) ? 0x800 : 0;
    const uint8_t *scrollram = &spriteylow[0x200];
    const uint8_t  transpen  = (sprite_bg_flag & 0x80) ? 0xFF : 0;

    for (int col = 0; col < numcol; col++) {
        const int scrollx = scrollram[col * 0x10 + 4];
        const int scrolly = scrollram[col * 0x10];
        for (int offs = 0; offs < 0x20; offs++) {
            int sx = (scrollx + (offs & 1) * 16) & 0x1FF;         // 9 bit positivi
            int sy = (-(scrolly + yoffs) + (offs / 2) * 16) & 0xFF;

            const int i = ((col + startcol) & 0x0F) * 32 + offs;
            const uint16_t entry_code  = spritecode[(i + 0x400 + bank) & 0xFFF];
            const uint16_t entry_color = spritecode[(i + 0x600 + bank) & 0xFFF];
            if (entry_code == 0xFFFF) continue;
            const uint16_t code = entry_code & 0x3FFF;
            if (code >= 4096) continue;
            bool flipx = (entry_code & 0x8000) != 0;
            bool flipy = (entry_code & 0x4000) != 0;
            if (flip) { sy = 0xF0 - sy; flipx = !flipx; flipy = !flipy; }
            const uint8_t color = (uint8_t)((entry_color >> 11) & 0x1F);

            ark2_blit_tile(code, sx, sy - 16, color, flipx, flipy, transpen);
        }
    }
}

// ⛔⛔ LA BARRA DEL VOLUME VA NELLA BANDA NERA DEL PANNELLO, non dentro `fb`.
// Al primo giro l'avevo trascritta da BLACK TIGER — stesso quadro 256x224 — e
// disegnata dentro `fb`: e' giusto la', perche' quel gioco ha il pannello
// DRITTO. Qui il monitor e' GIRATO, quindi una barra dentro `fb` girerebbe col
// gioco e finirebbe misurata in pixel di GIOCO invece che di SCHERMO, diversa da
// quella di tutti gli altri ([[feedback_barra_volume_player_autonomi]]).
// ⭐ Trascritta da `ra_vol_bar_pannello()` di **RAIDEN**, e non e' una scelta
// di comodo: Raiden e' l'altro gioco `ROT270 -> PPA 0` di questa console e ha
// **lo stesso identico rettangolo** (784x588 a offset 120/6). Stesse misure di
// Arkanoid 1, Commando, Nibbler, Frogger e tutti gli altri: 525 x 24, margine 16.
// ⚠️ Si puo' scrivere li' perche' il PPA riscrive **solo** il rettangolo del
// gioco: la banda resta com'e' fra un quadro e l'altro, quindi basta ridisegnarla
// quando cambia qualcosa ([[feedback_vol_bar_no_flicker]], altra meta').
static void ark2_vol_bar_pannello(void)
{
    static int ultimo = -2;                    // -1 = spenta, >=0 = riempimento
    const bool acceso = bt_vol_mode();
    const int  fill = acceso ? bt_vol_pct() : -1;
    if (fill == ultimo) return;                // niente e' cambiato: non si tocca
    ultimo = fill;

    uint16_t *p = (uint16_t *)panel_fb;
    if (!p) return;

    const int MARG = 16, SPES = 24, LUNG = 525;
    const int fy0 = (LCD_V_RES - LUNG) / 2;
    const int fx1 = LCD_H_RES - 1 - MARG;
    const int fx0 = fx1 - SPES + 1;
    const int riemp = (fill > 0) ? LUNG * fill / 100 : 0;

    for (int i = 0; i < LUNG; i++) {
        uint16_t *riga = p + (size_t)(fy0 + i) * LCD_H_RES;
        for (int t = 0; t < SPES; t++) {
            uint16_t c = 0x0000;               // spenta: si cancella con nero
            if (acceso) {
                const bool bordo = (t < 2 || t >= SPES - 2 || i < 2 || i >= LUNG - 2);
                c = bordo ? 0xFFFF : (i < riemp ? 0x07E0 : 0x2104);
            }
            riga[fx0 + t] = c;
        }
    }
    // il pannello legge in DMA: senza questa la barra puo' non comparire
    esp_cache_msync(p + (size_t)fy0 * LCD_H_RES,
                    (size_t)LUNG * LCD_H_RES * 2, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
}

static void ark2_render(void)
{
    // Sfondo: il colore della voce 0x1F0 della tavolozza, come nel sorgente
    // (e' quello che MAME usa per riempire il quadro prima dei due livelli).
    const uint16_t bg = ark2_pal[0x1F0];
    uint16_t *p = fb;
    for (int i = 0; i < ARK2_W * ARK2_H; i++) p[i] = bg;

    ark2_draw_background();
    ark2_draw_foreground();
}

// ============================================================ audio: 1x YM2203
// ---------------------------------------------------------- sezione SSG (AY)
// ⭐ fm.c NON emula la parte SSG del YM2203: la delega a queste callback. Con
// callback vuote si perde TUTTA la parte a onde quadre. Trascritta da
// commando.cpp, che l'ha gia' collaudata su questa scheda.
// ⭐ Qui la SSG fa anche da PORTA DI INGRESSO: i registri 14 e 15 sono i due
// banchi di dip switch (MAME: `port_a_read_callback().set_ioport("DSWA")`).
struct AY {
    uint8_t  reg[16];
    uint8_t  latch;
    float    phase[3], noise_ph, env_ph;
    uint32_t lfsr;
    uint8_t  noise_bit;
    int      env_pos, env_dir;
    bool     env_stop;
    float    clock;
};
static AY ay;

// tabella volumi AY (~3 dB per passo, 16 livelli)
static const int16_t AY_LIV[16] = {
    0, 55, 78, 111, 158, 224, 316, 447, 632, 894, 1265, 1789, 2530, 3578, 5060, 7155 };

static void    *ym      = nullptr;
static int32_t *ym_buf  = nullptr;
static int16_t *aud_out = nullptr;
static bool     audio_ok = false;

static void ay_reset(AY &A)
{
    memset(A.reg, 0, sizeof(A.reg));
    A.latch = 0; A.lfsr = 1; A.noise_bit = 0;
    A.phase[0] = A.phase[1] = A.phase[2] = 0.0f;
    A.noise_ph = A.env_ph = 0.0f;
    A.env_pos = 15; A.env_dir = -1; A.env_stop = false;
    // ⛔ /2, NON /4. Il prescaler del YM2203 alla reset e' `ssg_pres[2] = 4` e
    // fm.c calcola `ST.clock * 2 / SSGpres` -> **master/2** = 1,5 MHz (lo stesso
    // dice ymfm: `scale = clock_prescale()*2/3` = 4 con prescale 6). Vale solo
    // come ripiego finche' `set_clock` non arriva, ma un ripiego sbagliato e' una
    // costante sbagliata che aspetta il suo turno
    // ([[feedback_adattare_il_ritmo_non_le_costanti]], corollario Commando).
    // ⭐ Da qui esce anche il passo del tono: f = 1.500.000 / (16 * TP) =
    // 93.750/TP — **lo stesso identico numero di ARKANOID 1**, dove pero' ci si
    // arriva per un'altra strada (YM2149 a 3 MHz col piedino SEL basso, /32).
    // Due catene indipendenti che danno lo stesso valore sono una conferma.
    if (A.clock < 1.0f) A.clock = (float)(YM_CLOCK / 2);
}

static void ay_reg_write(AY &A, uint8_t r, uint8_t v)
{
    if (r > 15) return;
    A.reg[r] = v;
    if (r == 13) {                          // shape -> riparte l'envelope
        A.env_ph = 0; A.env_stop = false;
        A.env_dir = (v & 0x04) ? +1 : -1;
        A.env_pos = (v & 0x04) ? 0 : 15;
    }
}

// SOMMA l'uscita dell'AY nel buffer (il FM ci ha gia' scritto sopra)
static void ay_render_add(AY &A, int32_t *dst, int n)
{
    const float Fs = (float)AUD_RATE, CK = A.clock;
    for (int i = 0; i < n; i++) {
        // rumore
        float nper = (float)(A.reg[6] & 0x1F); if (nper < 1) nper = 1;
        A.noise_ph += (CK / (16.0f * nper)) / Fs;
        while (A.noise_ph >= 1.0f) {        // while, non if: a periodo basso
            A.noise_ph -= 1.0f;             // servono piu' commutazioni per campione
            A.lfsr = (A.lfsr >> 1) ^ ((A.lfsr & 1) ? 0x12000u : 0u);   // x^17+x^14
            A.noise_bit = A.lfsr & 1;
        }
        // envelope
        float eper = (float)((A.reg[12] << 8) | A.reg[11]); if (eper < 1) eper = 1;
        A.env_ph += (CK / (256.0f * eper)) / Fs;
        while (A.env_ph >= 1.0f) {
            A.env_ph -= 1.0f;
            if (!A.env_stop) {
                A.env_pos += A.env_dir;
                if (A.env_pos < 0 || A.env_pos > 15) {
                    const uint8_t sh = A.reg[13] & 0x0F;
                    if (!(sh & 0x08)) { A.env_pos = 0; A.env_stop = true; }
                    else if (sh & 0x01) { A.env_pos = (sh & 0x04) ? 15 : 0; A.env_stop = true; }
                    else if (sh & 0x02) { A.env_dir = -A.env_dir; A.env_pos += A.env_dir; }
                    else A.env_pos = (A.env_dir > 0) ? 0 : 15;
                }
            }
        }
        const int env_v = A.env_pos & 0x0F;
        // 3 canali tono/rumore
        int32_t mix = 0;
        for (int ch = 0; ch < 3; ch++) {
            int period = ((A.reg[2 * ch + 1] & 0x0F) << 8) | A.reg[2 * ch];
            if (period < 1) period = 1;
            A.phase[ch] += (CK / (16.0f * period)) / Fs;
            while (A.phase[ch] >= 1.0f) A.phase[ch] -= 1.0f;
            const uint8_t tone = A.phase[ch] < 0.5f ? 1 : 0;
            const uint8_t ten  = !((A.reg[7] >> ch) & 1);        // 0 = abilitato
            const uint8_t nen  = !((A.reg[7] >> (ch + 3)) & 1);
            const uint8_t on   = (tone | !ten) & (A.noise_bit | !nen);
            const uint8_t vr   = A.reg[8 + ch];
            if (on) mix += AY_LIV[(vr & 0x10) ? env_v : (vr & 0x0F)];
        }
        // EFFETTI +50% rispetto alla musica FM, come su Black Tiger e Commando.
        dst[i] += mix + (mix >> 1);
    }
}

static void ark2_ssg_set_clock(void *p, int c) { (void)p; if (c > 0) ay.clock = (float)c; }
static void ark2_ssg_write(void *p, int a, int d)
{
    (void)p;
    if (a == 0) { ay.latch = (uint8_t)(d & 0x0F); return; }   // porta indirizzo
    ay_reg_write(ay, ay.latch, (uint8_t)d);                   // porta dato
}
// ⭐ I registri 14 e 15 NON sono registri: sono le due porte, e su questo
// hardware ci stanno i dip switch. Se si rispondesse con `A.reg[14/15]` il gioco
// leggerebbe cio' che ha scritto lui, cioe' **una bugia coerente**
// ([[feedback_chip_finto_risponde_bugia]]).
static int  ark2_ssg_read(void *p)
{
    (void)p;
    if (ay.latch == 0x0E) return ARKANOID2_DSWA;
    if (ay.latch == 0x0F) return ARKANOID2_DSWB;
    return ay.reg[ay.latch & 0x0F];
}
static void ark2_ssg_reset(void *p) { (void)p; ay_reset(ay); }
static const ssg_callbacks ARK2_SSG_CB = {
    ark2_ssg_set_clock, ark2_ssg_write, ark2_ssg_read, ark2_ssg_reset
};

// ⚠️ Le scritture arrivano dal bus del sub, cioe' dal task del GIOCO, mentre
// `ym2203_update_one` gira nel task AUDIO. E' esattamente quello che fanno gia'
// Commando, Black Tiger e GnG su questa console: le scritture sono byte su
// registri, non strutture, e il chip le assorbe al campione successivo.
static void ark2_ym_write(int port, uint8_t v) { if (ym) ym2203_write(ym, port, v); }
static uint8_t ark2_ym_read(int port)          { return ym ? (uint8_t)ym2203_read(ym, port) : 0xFF; }

static void ark2_audio_init(void)
{
    ym_buf  = (int32_t *)heap_caps_calloc(AUD_CHUNK, 4, MALLOC_CAP_INTERNAL);
    aud_out = (int16_t *)heap_caps_calloc(AUD_CHUNK * 2, 2, MALLOC_CAP_INTERNAL);
    if (!ym_buf || !aud_out) return;
    ay_reset(ay);
    // ⛔ TimerHandler NULL (cosi' il timer interno di fm.c avanza da solo) e
    // IRQHandler NULL (MAME non collega la linea IRQ di questo chip a nessuno).
    ym = ym2203_init(&ay, YM_CLOCK, AUD_RATE, nullptr, nullptr, &ARK2_SSG_CB);
    if (!ym) return;
    ym2203_reset_chip(ym);
    audio_pce_begin();
    audio_ok = true;
}

// un blocco: e' il pezzo che l'harness chiama direttamente per il WAV.
// `audio_pce_write` e' BLOCCANTE, quindi il task si autoregola a 32 kHz reali.
static void ark2_audio_block(void)
{
    if (!audio_ok) { vTaskDelay(pdMS_TO_TICKS(100)); return; }
    // ⚠️ DUE puntatori, non uno. `ym2203_update_one` (fm.c) fa
    //     FMSAMPLE *bufL = buffer[0];  FMSAMPLE *bufR = buffer[1];
    // e scrive **entrambi** anche se lo YM2203 e' mono: con un array di UN solo
    // elemento, buffer[1] legge oltre la fine e ci scrive dentro i campioni.
    int32_t *b[2] = { ym_buf, ym_buf };
    memset(ym_buf, 0, sizeof(int32_t) * AUD_CHUNK);
    ym2203_update_one(ym, (FMSAMPLE **)b, AUD_CHUNK);
    ay_render_add(ay, ym_buf, AUD_CHUNK);      // + la SSG, che fm.c non genera
    for (int i = 0; i < AUD_CHUNK; i++) {
        int32_t v = ym_buf[i] * AUD_GAIN_NUM / AUD_GAIN_DEN;
        if (v >  32767) v =  32767;
        else if (v < -32768) v = -32768;
        aud_out[i * 2] = aud_out[i * 2 + 1] = (int16_t)v;      // mono -> stereo
    }
    audio_pce_write(aud_out, AUD_CHUNK);
    ark2_aud_blocchi++;
}

static void ark2_audio_task(void *arg) { (void)arg; for (;;) ark2_audio_block(); }

// ============================================================ scala + blit
static void ark2_scale(void)
{
#if ARK2_HAS_PPA
    if (ppa_ok) {
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};
        op.in.buffer          = fb;
        op.in.pic_w           = ARK2_W; op.in.pic_h   = ARK2_H;
        op.in.block_w         = ARK2_W; op.in.block_h = ARK2_H;
        op.in.block_offset_x  = 0;      op.in.block_offset_y = 0;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? ARK2_OX : 0;
        op.out.block_offset_y = direct ? ARK2_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = ARK2_ROT_PPA;
        // ⭐ Rotazione 0: gli assi NON si scambiano, la scala X sta sull'asse X.
        op.scale_x            = (float)GW / (float)ARK2_W;   // 784/256 = 3,0625
        op.scale_y            = (float)GH / (float)ARK2_H;   // 588/224 = 2,625
        // ⚡ Si AVVIA e si torna subito: l'attesa la fa `ark2_ppa_attendi()` nel
        // ciclo, all'inizio del quadro dopo, quando il PPA ha gia' avuto tutta
        // l'emulazione per finire. Se la registrazione della callback e' fallita
        // si resta bloccanti come prima: piu' lento, ma sempre corretto.
        // ⛔ **Asincrono SOLO quando si scrive dritto sul pannello.** Sul ramo di
        // ripiego l'uscita e' `gamebuf`, che subito dopo `ark2_flush()` legge per
        // blittarlo: avviare e non aspettare vorrebbe dire blittare un buffer
        // ancora in scrittura. Non capita mai (`panel_fb` c'e' sempre), ma un
        // ramo d'errore che diventa sbagliato solo quando serve e' esattamente il
        // tipo di costante che aspetta il suo turno
        // ([[feedback_adattare_il_ritmo_non_le_costanti]], corollario Commando).
        const bool asincrono   = ppa_async && direct;
        op.mode               = asincrono ? PPA_TRANS_MODE_NON_BLOCKING
                                          : PPA_TRANS_MODE_BLOCKING;
        op.user_data          = ppa_fatto;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) {
            ppa_direct = direct;
            if (asincrono) ppa_in_corso = true;
            return;
        }
        ppa_ok = false;
    }
#endif
    // Ripiego software: stessa geometria, nessuna rotazione (non serve).
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)ARK2_W << 16) / GW;
    const uint32_t ystep = ((uint32_t)ARK2_H << 16) / GH;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = fb + (size_t)(((uint32_t)y * ystep) >> 16) * ARK2_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
}

static void ark2_flush(void)
{
    if (ppa_direct) return;
    esp_cache_msync(gamebuf, gb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(ARK2_OX, ARK2_OY, ARK2_OX + GW, ARK2_OY + GH, gamebuf);
}

#if ARK2_FPS_OVERLAY
// ============================================================ overlay prestazioni
// ⭐⭐ COSA MOSTRA, e perche' proprio questi numeri:
//
//   FPS  quadri completati nell'ultimo secondo.
//        ⛔ **Da solo non dice niente**, ed e' il motivo per cui c'e' il resto:
//        il ciclo di `ark2_task` e' a passo FISSO (aspetta fino a FRAME_US),
//        quindi finche' si sta in pari segna 60,0 comunque — sia che avanzi il
//        40% del tempo sia che ne avanzi l'1%. Dice QUANDO si e' rotto, mai
//        quanto margine resta ([[feedback_fps_a_passo_fisso_sono_ciechi]]).
//   CAR  il CARICO: lavoro medio per quadro in percentuale dei 16,7 ms. **E' il
//        numero che risponde a «si deve ottimizzare ancora?»**: 60 = largo,
//        95 = al limite, oltre 100 = si perdono quadri.
//   AUD  blocchi audio al secondo, attesi **500** (AUD_RATE/AUD_CHUNK).
//   CPU  i microsecondi dei due Z80 (`ark2_run_frame`), in ms.
//   REN  il disegno dentro `fb` (`ark2_render`).
//   SCA  la scala del PPA piu' il blit.
//   PIC  il PICCO di un singolo quadro nell'ultimo secondo, in ms. La MEDIA
//        NASCONDE IL PICCO ([[feedback_misurare_anche_cosa_non_cerchi]]): con
//        CAR 80 e PIC 20 si perdono quadri anche se la media dice che c'e' spazio.
//   DI   il budget del quadro (16,7 ms), per avere il metro accanto al numero.
//   FB   dove e' finito il framebuffer, INT o PSR: sopra i ~120 KB il quadro si
//        paga due volte e il costo si presenta come «il renderer e' lento»
//        ([[feedback_ottimizzare_contando_accessi]], caso POPEYE).
//
// ⭐ E IL CONTO DEVE CHIUDERE: CPU + REN + SCA deve fare CAR% di 16,7 ms. Se non
// torna, il primo sospetto e' lo STRUMENTO, non il gioco
// ([[feedback_ottimizzare_contando_accessi]], caso 7: tre volte di fila avevo
// misurato il termometro invece del paziente).
//
// ⚠️ NIENTE `%f`: su questa build `snprintf` non formatta i float e la stringa
// esce VUOTA — l'overlay non comparirebbe affatto e il sintomo non nominerebbe
// la causa ([[esp32_arduino_no_float_printf]]). I decimi si fanno a mano.
// ⚠️ Le righe hanno lunghezza FISSA: una piu' corta della precedente lascerebbe
// in fondo i caratteri di prima.
//
// ⛔⛔ DOVE, ed e' la parte che NON si calcola: il pannello e' GIRATO, quindi
// «in basso per il giocatore» non e' «in basso nel framebuffer». Le coordinate
// qui sotto sono quelle del GIOCATORE (schermo 600 x 1024) e `ark2_text_pannello`
// le rimappa. I numeri sono presi da **RAIDEN**, che e' l'altro `ROT270 -> PPA 0`
// di questa console e ha lo **stesso identico rettangolo di gioco**: 784x588 a
// offset 120/6, cioe' per il giocatore Y da 120 a 903. La banda bassa (904..1023)
// e' libera, e PF_Y=928 ci sta con margine.
// ⭐ Su Raiden la barra del volume era rimasta «calcolata, non vista» per mesi
// proprio perche' questo passaggio si fa a occhio: qui si e' trascritto il caso
// identico invece di rifare il conto ([[feedback_porta_non_riprogettare]]).
#define PF_SC   2
#define PF_X   20        // px del GIOCATORE (schermo 600 x 1024)
#define PF_Y  928        // banda BASSA: il gioco finisce a py 903
#define PF_DY  26

static int pf_fy_min = 0, pf_fy_max = 0;

// Scrive nella banda nera del pannello, in coordinate del GIOCATORE.
// ⚠️ Disegna anche lo SFONDO nero di ogni cella, cosi' il testo nuovo cancella
// il vecchio senza doverci passare sopra due volte.
static void ark2_text_pannello(int px, int py, const char *s, uint16_t fg)
{
    uint16_t *p = (uint16_t *)panel_fb;
    if (!p) return;
    for (int ci = 0; s[ci]; ci++) {
        char ch = s[ci];
        if (ch < 0x20 || ch > 0x7E) ch = 0x20;
        const uint8_t *g = FONT8X8[ch - 0x20];
        for (int row = 0; row < 8; row++) {
            const uint8_t bits = g[row];
            for (int col = 0; col < 8; col++) {
                const uint16_t c = (bits & (1 << col)) ? fg : 0x0000;
                for (int dy = 0; dy < PF_SC; dy++) {
                    for (int dx = 0; dx < PF_SC; dx++) {
                        const int X = px + (ci * 8 + col) * PF_SC + dx;
                        const int Y = py + row * PF_SC + dy;
                        // il pannello e' girato di 90 gradi in senso antiorario:
                        // la riga in ALTO del giocatore e' la COLONNA a fx
                        // massimo, e il suo asse orizzontale corre lungo fy.
                        // Stessa relazione di RAIDEN.
                        const int fx = LCD_H_RES - 1 - Y;
                        const int fy = X;
                        if (fx < 0 || fx >= LCD_H_RES || fy < 0 || fy >= LCD_V_RES) continue;
                        p[(size_t)fy * LCD_H_RES + fx] = c;
                        if (fy < pf_fy_min) pf_fy_min = fy;
                        if (fy > pf_fy_max) pf_fy_max = fy;
                    }
                }
            }
        }
    }
}

// accumulatori dell'intervallo (un secondo)
static uint32_t pf_cpu = 0, pf_ren = 0, pf_sca = 0;
static uint32_t pf_picco = 0, pf_quadri = 0, pf_aud0 = 0;
static int64_t  pf_t0 = 0;
// le tre righe pronte da disegnare, il loro colore e il flag «c'e' del nuovo».
// Sono qui e non dentro la funzione perche' chi MISURA e chi DISEGNA sono due
// momenti diversi del quadro.
static char     pf_r1[40] = "", pf_r2[40] = "", pf_r3[40] = "";
static uint16_t pf_colore = 0x07E0;
static bool     pf_da_disegnare = false;

// Chiamata a FINE QUADRO con i tre tempi in microsecondi. Accumula, e una volta
// al secondo formatta.
static void ark2_perf_tick(uint32_t us_cpu, uint32_t us_ren, uint32_t us_sca)
{
    const uint32_t us_tot = us_cpu + us_ren + us_sca;
    pf_cpu += us_cpu; pf_ren += us_ren; pf_sca += us_sca;
    if (us_tot > pf_picco) pf_picco = us_tot;
    pf_quadri++;

    const int64_t ora = esp_timer_get_time();
    if (pf_t0 == 0) { pf_t0 = ora; pf_aud0 = ark2_aud_blocchi; return; }
    const int64_t dt = ora - pf_t0;
    if (dt < 1000000) return;

    const uint32_t n     = pf_quadri ? pf_quadri : 1;
    const uint32_t fps10 = (uint32_t)((uint64_t)pf_quadri * 10000000ULL / (uint64_t)dt);
    const uint32_t med   = (pf_cpu + pf_ren + pf_sca) / n;
    uint32_t car         = (uint32_t)((uint64_t)med * 100ULL / (uint64_t)FRAME_US);
    uint32_t aud         = (uint32_t)((uint64_t)(ark2_aud_blocchi - pf_aud0) * 1000000ULL / (uint64_t)dt);
    uint32_t c10 = pf_cpu / n / 100, r10 = pf_ren / n / 100, s10 = pf_sca / n / 100;
    uint32_t p10 = pf_picco / 100;
    const uint32_t q10 = FRAME_US / 100;
    if (car > 999) car = 999;   if (aud > 9999) aud = 9999;
    if (c10 > 999) c10 = 999;   if (r10 > 999) r10 = 999;
    if (s10 > 999) s10 = 999;   if (p10 > 999) p10 = 999;

    pf_cpu = pf_ren = pf_sca = 0; pf_picco = 0; pf_quadri = 0;
    pf_t0  = ora; pf_aud0 = ark2_aud_blocchi;

    // lunghezza FISSA (28 caratteri)
    char n1[40], n2[40], n3[40];
    snprintf(n1, sizeof n1, "FPS %2lu.%lu  CAR %3lu%%  AUD %4lu",
             (unsigned long)(fps10 / 10), (unsigned long)(fps10 % 10),
             (unsigned long)car, (unsigned long)aud);
    snprintf(n2, sizeof n2, "CPU %2lu.%lu  REN %2lu.%lu  SCA %2lu.%lu",
             (unsigned long)(c10 / 10), (unsigned long)(c10 % 10),
             (unsigned long)(r10 / 10), (unsigned long)(r10 % 10),
             (unsigned long)(s10 / 10), (unsigned long)(s10 % 10));
    snprintf(n3, sizeof n3, "PIC %2lu.%lu  DI %2lu.%lu ms  %s",
             (unsigned long)(p10 / 10), (unsigned long)(p10 % 10),
             (unsigned long)(q10 / 10), (unsigned long)(q10 % 10),
             fb_interno ? "FB INT" : "FB PSR");

    if (!strcmp(n1, pf_r1) && !strcmp(n2, pf_r2) && !strcmp(n3, pf_r3)) return;
    strcpy(pf_r1, n1); strcpy(pf_r2, n2); strcpy(pf_r3, n3);
    // ⭐ verde quando c'e' margine, giallo sopra l'85%, rosso quando si perdono
    // quadri: il colore si legge da lontano, il numero no.
    pf_colore = (car >= 100) ? 0xF800 : (car >= 85 ? 0xFFE0 : 0x07E0);
    // ⚠️ QUI SI MISURA E BASTA: il disegno tocca il framebuffer del PANNELLO, e
    // lo si fa quando il PPA ha finito. Qui il PPA e' BLOCCANTE, quindi basta
    // chiamare `ark2_perf_disegna()` dopo `ark2_scale()` — ma la separazione
    // resta, perche' e' quella che ha tolto una corsa su RAIDEN e SHINOBI, dove
    // il PPA e' asincrono.
    pf_da_disegnare = true;
}

// Disegna l'overlay se c'e' qualcosa di nuovo. Da chiamare quando il pannello
// non e' in uso dal PPA.
static void ark2_perf_disegna(void)
{
    if (!pf_da_disegnare || !panel_fb) return;
    pf_da_disegnare = false;

    pf_fy_min = LCD_V_RES; pf_fy_max = -1;
    ark2_text_pannello(PF_X, PF_Y,             pf_r1, pf_colore);
    ark2_text_pannello(PF_X, PF_Y + PF_DY,     pf_r2, 0xFFFF);
    ark2_text_pannello(PF_X, PF_Y + 2 * PF_DY, pf_r3, 0x8C51);

    // il pannello legge in DMA: una sola sincronizzazione su tutte le righe
    // toccate, una volta al secondo.
    if (pf_fy_max >= pf_fy_min)
        esp_cache_msync((uint16_t *)panel_fb + (size_t)pf_fy_min * LCD_H_RES,
                        (size_t)(pf_fy_max - pf_fy_min + 1) * LCD_H_RES * 2,
                        ESP_CACHE_MSYNC_FLAG_DIR_C2M);
}
#endif  // ARK2_FPS_OVERLAY

// ============================================================ esecuzione CPU
// ⛔⛔ **HOLD_LINE vuol dire linea TENUTA ALTA finche' non viene servita.** Il
// core di Marat, se si chiama `IntZ80` a interrupt mascherati, l'interrupt lo
// BUTTA VIA: e' il difetto di 1944, che si vede come musica lenta e non come
// blocco ([[feedback_irq_di_livello_non_si_scarta]]). Il sorgente chiamava
// `IntZ80` e basta; qui si alza `IRequest` e la si serve appena IFF1 lo
// consente — il core la ripesca da solo dopo la prima EI e `IAutoReset` la
// azzera. Stessa forma gia' usata da Commando e ARKANOID 1 su questa console.
// ⚠️ Il controllo di IFF_1 va fatto FUORI da IntZ80, che toglie comunque la CPU
// dallo stato HALT prima di guardarlo.
static void ark2_irq(int c, word vettore)
{
    cpu[c].IRequest = vettore;                       // alza la linea e la TIENE
    if (cpu[c].IFF & IFF_1) {
        const int salva = current_cpu;
        current_cpu = c;
        IntZ80(&cpu[c], vettore);                    // servila subito se si puo'
        current_cpu = salva;
    }
}

// ⏳ LA VELOCITA' NON E' MAI STATA MISURATA SUL CABINATO, ma la leva e' gia'
// trovata — e per una delle due CPU e' anche gia' ESCLUSA. L'istogramma degli
// indirizzi eseguiti (harness, 1.500 quadri) dice:
//
//   MAIN  91,1% dei fetch su SEI indirizzi:
//       $2625  2A F9 E5   LD   HL,($E5F9)     <- CONTATORE, e lo SCRIVE
//       $2628  23         INC  HL
//       $2629  22 F9 E5   LD   ($E5F9),HL
//       $262C  3A 00 E0   LD   A,($E000)      <- RAM CONDIVISA col SUB
//       $262F  A7         AND  A
//       $2630  28 F3      JR   Z,$2625
//   SUB   88,1% dei fetch su UN indirizzo:
//       $0B71  18 FE      JR   $              <- dopo EI: aspetta l'interrupt
//
// ⛔⛔ SUL MAIN UN IDLE-SKIP SAREBBE SBAGLIATO, e per DUE motivi indipendenti:
// il ciclo **scrive memoria** ($E5F9 a ogni giro, quindi non e' equivalente
// saltarlo) e soprattutto aspetta **$E000, che lo sblocca L'ALTRA CPU**. Un
// idle-skip e' lecito solo su un'attesa che nessun altro puo' sbloccare dentro
// la fetta ([[feedback_ottimizzare_contando_accessi]], caso 8 — su Shinobi lo
// stesso errore avrebbe rotto l'handshake col Z80 sonoro).
// ✅ Sul SUB invece la firma e' quella di BUBBLE BOBBLE (caso 7): `EI ; JR $`,
// nessuna scrittura, e a sbloccarlo e' solo l'IRQ che consegniamo NOI fra una
// fetta e l'altra. Se un giorno il gioco andasse lento, e' li' che si guarda —
// **da solo, in un altro flash** ([[feedback_una_modifica_per_flash]]).
// ⚡⚡ IDLE-SKIP DEL Z80 SONORO. `ARK2_IDLE_SKIP 0` lo spegne; l'harness lo
// ridefinisce da fuori per costruire la variante di confronto, ed e' per questo
// che c'e' la guardia `#ifndef`.
#ifndef ARK2_IDLE_SKIP
#define ARK2_IDLE_SKIP 1
#endif

#if ARK2_IDLE_SKIP
// Il sub e' PARCHEGGIATO se l'istruzione sotto il suo PC e' `JR $` (18 FE), cioe'
// un salto a se' stessa: sta aspettando l'interrupt e non fara' altro fino ad
// allora.
// ⛔ Si guarda SOLO la ROM fissa (PC < 0x8000): sopra ci sono i banchi, e
// leggerli vorrebbe dire passare dal bus, che ha effetti collaterali (contatori,
// registri del chip sonoro). Il ciclo vero sta a **$0B71**, quindi la condizione
// stretta copre il caso reale senza toccare niente
// ([[feedback_ottimizzare_contando_accessi]], caso 8: un idle-skip non e' «conta
// le letture e salta», e' «riconosci QUELLA attesa»).
static inline bool ark2_sub_parcheggiato(void)
{
    const uint16_t pc = cpu[1].PC.W;
    if (pc >= 0x7FFF) return false;
    return arkanoid2_rom_sub[pc] == 0x18 && arkanoid2_rom_sub[pc + 1] == 0xFE;
}
#endif

static void ark2_run_frame(void)
{
    const int MAIN_PER_SLICE = ARK2_MAIN_ITER_PER_FRAME / ARK2_INTERLEAVE;
    const int SUB_PER_SLICE  = ARK2_SUB_ITER_PER_FRAME  / ARK2_INTERLEAVE;

    for (int slice = 0; slice < ARK2_INTERLEAVE; slice++) {
        current_cpu = 0;
        for (int i = 0; i < MAIN_PER_SLICE; i++) {
            StepZ80(&cpu[0]); StepZ80(&cpu[0]); StepZ80(&cpu[0]); StepZ80(&cpu[0]);
        }
        if (sub_running) {
            current_cpu = 1;
            for (int i = 0; i < SUB_PER_SLICE; i++) {
#if ARK2_IDLE_SKIP
                // ⭐ Il salto e' PROVABILMENTE EQUIVALENTE, e le tre condizioni si
                // verificano leggendo, non sperando:
                //   (a) il ciclo non scrive ne' memoria ne' I/O — e' `JR $`;
                //   (b) gli interrupt si consegnano solo FRA le fette (`ark2_irq`
                //       viene chiamata solo alla fetta del vblank);
                //   (c) chi li consegna cambia il PC all'istante (`IntZ80`).
                // ⛔ E lo stesso salto sul MAIN sarebbe SBAGLIATO: quel ciclo
                // scrive un contatore ($E5F9) e aspetta $E000, che lo sblocca
                // L'ALTRA CPU. Vedi il blocco sopra `ark2_run_frame`.
                if (ark2_sub_parcheggiato()) break;
#endif
                StepZ80(&cpu[1]); StepZ80(&cpu[1]); StepZ80(&cpu[1]); StepZ80(&cpu[1]);
            }
        }

        if (slice == ARK2_SLICE_VBLANK) {
            // fronte di salita del vblank: scambio dei banchi del X1-001,
            // gettoni all'MCU, IRQ a tutt'e due le CPU.
            ark2_tnzs_eof(sprite_ctrl[1]);

            // `mcu_interrupt` di MAME, trascritta:
            //   coin = ((coin1 & 1) << 0) | ((coin2 & 1) << 1) | ((in2 & 3) << 2);
            //   coin ^= 0x0c;
            // coin1/coin2 sono ATTIVI ALTI; in2 bit 0 = SERVICE, bit 1 = TILT,
            // tutt'e due attivi bassi, quindi a riposo valgono 1.
            const uint8_t k = bt_get_buttons();
            const int coin1_bit = (k & B_COIN) ? 1 : 0;
            const int coin2_bit = 0;
            const int in2_bits  = 0x03;
            int coin = (coin1_bit << 0) | (coin2_bit << 1) | (in2_bits << 2);
            coin ^= 0x0c;
            mcu_handle_coins(coin);

            ark2_irq(0, INT_IRQ);                    // IM 1 -> RST 38h
            if (sub_running) ark2_irq(1, INT_IRQ);
        }
    }
}

// ⭐ IL PUNTO DI INNESTO DEL PADDLE: gamepad ed EC11 si SOMMANO qui, come in
// arkanoid.cpp. La differenza e' cosa ne esce: li' una posizione 0..255 con il
// clamp, qui un CONTATORE senza fondo scala (vedi il blocco «paddle» in testa).
static void ark2_paddle_aggiorna(void)
{
    const uint8_t k = bt_get_buttons();
    int d = 0;
    if (k & B_LEFT)  d -= ARK2_JOY_PASSO;
    if (k & B_RIGHT) d += ARK2_JOY_PASSO;
#if ARK2_PADDLE_INVERTE
    d = -d;
#endif

    // ⚠️ `ec11_prec` si inizializza al PRIMO giro con il valore corrente: se
    // partisse da 0 mentre il conteggio e' gia' altrove, il primo quadro
    // riverserebbe tutti gli scatti accumulati durante il caricamento in un colpo
    // solo, e la racchetta salterebbe.
    static bool    ec11_avviato = false;
    static int32_t ec11_prec    = 0;
    const int32_t  ec11_ora     = ec11_conteggio();
    if (!ec11_avviato) { ec11_prec = ec11_ora; ec11_avviato = true; }
    // ⭐ Il passo NON e' la costante: e' quella scalata dal livello di
    // sensibilita' scelto nel menu IMPOSTAZIONI (`base16 * livello / 5`, 5 =
    // neutro). Si legge UNA volta all'avvio — il livello non puo' cambiare
    // mentre si gioca, e leggerlo a ogni quadro vorrebbe dire toccare la NVS nel
    // percorso caldo.
    static const int ec11_p16 = ec11_passo16(ARK2_EC11_PASSO16);
    // ⛔ IL RESTO SI ACCUMULA, non si butta: ai livelli bassi uno scatto singolo
    // muoverebbe di ZERO. Stessa riga (e stesso motivo) di arkanoid.cpp.
    static int32_t ec11_resto16 = 0;
    const int32_t tot16 = (int32_t)(ec11_ora - ec11_prec) * ec11_p16 + ec11_resto16;
    int de = (int)(tot16 / 16);
    ec11_resto16 = tot16 - (int32_t)de * 16;
    ec11_prec = ec11_ora;
#if ARK2_EC11_INVERTE
    de = -de;
#endif
    d += de;

    // ⛔ NIENTE CLAMP: l'uPD4701 e' un contatore, non una posizione. Il sorgente
    // ne aveva uno (`PADDLE_MAX 0x800`) e l'ha tolto dopo il difetto «alla 2a
    // vita la racchetta non va piu' a sinistra».
    paddle_pos += d;
}

// ============================================================ task
// ⭐ IL CONTO DELLA RAM INTERNA, scritto PRIMA di flashare, come chiede
// [[feedback_audio_muto_e_ram_interna]] (l'heap interno vero del P4 e' ~305 KB,
// e chi alloca per ultimo resta a secco senza nessun sintomo se non il silenzio):
//     stack di questo task            16.384
//     stack del task audio             8.192   (prenotato per PRIMO fra i due)
//     main_ram + sub_ram + shared      24.576
//     spritecode (0x2000 word)         16.384
//     spriteylow                          768
//     ym_buf + aud_out                    768
//     ark2_pal (globale, .bss)          1.024
//     fb (256x224x2)                  114.688   <- l'unico con ripiego in PSRAM
//     ------------------------------------------
//                                     182.784 byte su ~305.000
// ⭐ I 114 KB del framebuffer sono la taglia di BLACK TIGER, NIBBLER e ARKANOID
// 1, che su questa scheda girano a 60 fps proprio perche' ci stanno in RAM
// interna: sopra i ~120 KB il quadro si paga due volte, a scriverlo e a
// riversarlo ([[feedback_ottimizzare_contando_accessi]], caso POPEYE).
// ⭐ Il megabyte di grafica NON compare in questo conto: e' un `const` in
// `.rodata`, cioe' mappata da FLASH, e non costa un byte di DRAM.
static void ark2_task(void *arg)
{
    (void)arg;
    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)ARK2_W * ARK2_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();

    main_ram   = (uint8_t *)heap_caps_calloc(1, ARK2_MAIN_RAM_SZ,   MALLOC_CAP_INTERNAL);
    sub_ram    = (uint8_t *)heap_caps_calloc(1, ARK2_SUB_RAM_SZ,    MALLOC_CAP_INTERNAL);
    shared_ram = (uint8_t *)heap_caps_calloc(1, ARK2_SHARED_RAM_SZ, MALLOC_CAP_INTERNAL);
    spritecode = (uint16_t *)heap_caps_calloc(ARK2_SPRCODE_N, 2,    MALLOC_CAP_INTERNAL);
    spriteylow = (uint8_t *)heap_caps_calloc(1, ARK2_SPRYLOW_SZ,    MALLOC_CAP_INTERNAL);
    if (!main_ram || !sub_ram || !shared_ram || !spritecode || !spriteylow) esp_restart();

    // ⭐ Valori di partenza di MAME, dal sorgente: la tabella dei codici sprite
    // nasce a 0xFFFF (= slot spento) e le Y a 0xFF. Azzerarle vorrebbe dire
    // disegnare il tile 0 su tutto lo schermo al primo quadro.
    for (int i = 0; i < ARK2_SPRCODE_N; i++) spritecode[i] = 0xFFFF;
    memset(spriteylow, 0xFF, ARK2_SPRYLOW_SZ);
    memset(sprite_ctrl, 0, sizeof(sprite_ctrl));
    sprite_bg_flag = 0;

    for (int i = 0; i < 512; i++) ark2_pal[i] = arkanoid2_palette[i];

    // MAME parte col banco 2 (cioe' ROM) e il sub TENUTO IN RESET finche' il
    // main non scrive il bit 4 di 0xF600.
    main_bank   = 2;
    sub_bank    = 0;
    sub_running = false;
    paddle_pos  = 0;
    mcu_reset_state();
    l_paddle = l_dsw = l_mcu = 0;

#if ARK2_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    // basta UNA transazione in attesa: se ne avvia una per quadro e la si aspetta
    // prima di avviare la successiva.
    pc.max_pending_trans_num = 1;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    // ⚡ modo non bloccante: servono il semaforo E la callback. Se uno dei due non
    // si ottiene si resta bloccanti come prima — piu' lento, ma sempre corretto.
    if (ppa_ok) {
        ppa_fatto = xSemaphoreCreateBinary();
        if (ppa_fatto) {
            ppa_event_callbacks_t cbs = {};
            cbs.on_trans_done = ark2_ppa_done;
            ppa_async = (ppa_client_register_event_callbacks(ppa, &cbs) == ESP_OK);
        }
    }
    panel_fb = lcd.get_frame_buffer();
#endif

    z80_bus_set(&ARK2_BUS);
    for (int i = 0; i < 2; i++) {
        current_cpu = i;
        ResetZ80(&cpu[i]);
        cpu[i].IAutoReset = 1;
        cpu[i].TrapBadOps = 0;          // gli opcode non documentati sono NOP
    }
    current_cpu = 0;

    bt_input_begin();                   // porta con se' anche `ec11_begin()`

    // ⛔⛔⛔ L'AUDIO PRIMA DEL FRAMEBUFFER ([[feedback_audio_muto_e_ram_interna]]):
    // i buffer video si mangiano la RAM interna e chi alloca per ultimo resta a
    // secco, senza nessun sintomo se non il silenzio.
    ark2_audio_init();
    if (audio_ok) {
        // ⚠️ La create si CONTROLLA ([[feedback_stack_task_prenotato_per_primo]]).
        // Stack 8192 come Commando e Black Tiger: `ym2203_update_one` non e' leggero.
        if (xTaskCreatePinnedToCore(ark2_audio_task, "ark2_audio", 8192,
                                    nullptr, 5, nullptr, 0) != pdPASS)
            audio_ok = false;
    }

    fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    fb_interno = (fb != nullptr);        // lo dice l'overlay: e' la prima cosa da
                                         // guardare se il gioco e' lento
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
    if (!fb || !gamebuf) esp_restart();
    memset(fb, 0, fb_sz); memset(gamebuf, 0, gb_sz);

    lcd.clear_fb_black();

    uint32_t fcount = 0;
    int64_t start_held_since = 0;

    for (;;) {
        const int64_t t0 = esp_timer_get_time();

        ark2_paddle_aggiorna();
        ark2_run_frame();
#if ARK2_FPS_OVERLAY
        const int64_t t_cpu = esp_timer_get_time();
#endif
        // ⚡⚡ QUI si aspetta il PPA avviato alla FINE del quadro precedente. Ha
        // avuto tutto `ark2_run_frame()` per finire, quindi in pratica questa
        // attesa e' ZERO — ed e' esattamente il tempo che prima si buttava fermi
        // dentro `ark2_scale()`.
        // ⚠️ Sta PRIMA di ogni scrittura su `fb` e sul pannello, non dopo.
        ark2_ppa_attendi();
        // Ora il pannello non e' in uso: si puo' scrivere nella banda nera.
        if (ppa_direct) ark2_vol_bar_pannello();
#if ARK2_FPS_OVERLAY
        ark2_perf_disegna();
        // ⭐ L'attesa del PPA si conta in SCA insieme all'avvio, non in REN: cosi'
        // **SCA e' la misura di quanto il PPA costa DAVVERO al core**. Se la
        // sovrapposizione funziona deve crollare vicino a zero; se restasse alta
        // vorrebbe dire che il PPA e' piu' lento di un quadro di emulazione, e
        // allora il numero lo direbbe invece di lasciarlo indovinare.
        const int64_t t_pre = esp_timer_get_time();
#endif
        ark2_render();
#if ARK2_FPS_OVERLAY
        const int64_t t_ren = esp_timer_get_time();
#endif
        ark2_scale();          // ⚡ avvia il PPA e torna subito
        ark2_flush();          // no-op quando il PPA scrive sul pannello
#if ARK2_FPS_OVERLAY
        const int64_t t_sca = esp_timer_get_time();
        // ⚠️ Misurato QUI, PRIMA dell'attesa di pacing: quello che interessa e'
        // il LAVORO, non il tempo del quadro — che a passo fisso e' sempre
        // 16,7 ms finche' si sta in pari e non direbbe niente
        // ([[feedback_fps_a_passo_fisso_sono_ciechi]]).
        ark2_perf_tick((uint32_t)(t_cpu - t0),
                       (uint32_t)(t_ren - t_pre),
                       (uint32_t)((t_sca - t_ren) + (t_pre - t_cpu)));
#endif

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

    // ⚠️ Si esce solo a PPA fermo: qui sotto si azzera il framebuffer del
    // pannello, e farlo mentre il PPA ci sta ancora scrivendo dentro lascerebbe
    // sullo schermo l'ultimo rettangolo di gioco durante il riavvio.
    ark2_ppa_attendi();
    lcd.clear_fb_black();
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

void arkanoid2_start(void)
{
    xTaskCreatePinnedToCore(ark2_task, "arkanoid2", 16384, nullptr, 5, nullptr, 1);
}

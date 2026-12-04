// ============================================================================
// arcade_menu.cpp — voce 5 del menu boot: "GIOCHI ARCADE".
//
// STUB (2026-07-19). Struttura pronta per ospitare la griglia dei giochi:
// qui dentro andranno le tessere/logo dei singoli arcade e il dispatch al
// relativo emulatore. Per ora disegna una schermata "IN ARRIVO" e aspetta
// FIRE o START per tornare al menu boot (via esp_restart: il chooser salta
// lo splash perche' il reset non e' un POWERON).
// ============================================================================
#include <Arduino.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "chooser.h"            // menu_torna_al_boot(): «ATTENDI...» all'uscita
#include "input_bt.h"
#include "menu_volume.h"    // il volume si regola anche nei menu
#include "menu_ripeti.h"   // tenere premuto SU/GIU fa scorrere la lista
#include "sd_rom.h"
#include "font8x8.h"
#include "ble_icona.h"          // spia BLUETOOTH in alto a destra
#include "arcade_menu.h"
#include "rientro.h"
#include "fiera.h"              // MODALITA' FIERA: 30 s fermi -> un gioco a caso
#include "schermo.h"            // pannello motorizzato: le voci VERTICALI lo girano
#include "motorace.h"
#include "pacman.h"             // PAC-MAN e MS. PAC-MAN: un modulo, due voci
#include "bombjack.h"
#include "commando.h"
#include "brubber.h"
#include "nibbler.h"
#include "frogger.h"
#include "dkong.h"              // DONKEY KONG: ROM e grafica dalla SD (/dkong/)
#include "dkongjr.h"            // DONKEY KONG JR: idem, da /dkongjr/
#include "dkong3.h"             // DONKEY KONG 3: altro hardware, da /dkong3/
#include "supercobra.h"         // SUPER COBRA: stesso hardware di FROGGER, da /scobra/
// ⭐ I loghi di queste voci stanno in FLASH, non sulla SD: sono giochi
// interamente nel binario (ROM, grafica, colori) e il logo era l'unica cosa
// rimasta fuori. Stessa scelta gia' fatta per Galaga e Space Invaders.
#include "machines/motorace/motorace_menu_logo.h"
#include "machines/pacman/pacman_menu_logo.h"
#include "machines/mspacman/mspacman_menu_logo.h"
#include "machines/bombjack/bombjack_menu_logo.h"
#include "machines/commando/commando_menu_logo.h"
#include "machines/brubber/brubber_menu_logo.h"
#include "blktiger.h"
#include "popeye.h"
#include "hyperspt.h"
#include "hyprolym.h"
#include "gng.h"
#include "ghouls.h"
#include "outrun.h"
#include "boblbobl.h"
#include "cps1944.h"
#include "supxevs.h"
#include "shinobi.h"
#include "goldnaxe.h"
#include "strider.h"
#include "toki.h"
#include "cabal.h"              // CABAL: ROM da SD in /cabal/, sonoro Seibu
#include "opwolf.h"             // OPERATION WOLF: ROM da SD in /opwolf/, c-chip SIMULATO
#include "rbisland.h"           // RAINBOW ISLANDS: ROM da SD in /rbisland/, c-chip SIMULATO
#include "mpatrol.h"            // MOON PATROL: ROM da SD in /mpatrol/, scheda sonora Irem M52
#include "mario.h"              // MARIO BROS.: ROM da SD in /mario/, MCU sonora M58715
#include "gberet.h"             // GREEN BERET: ROM da SD in /gberet/, Konami 005849 + SN76489A
#include "ladybug.h"            // LADY BUG: ROM da SD in /ladybug/, due SN76489, verticale
#include "fantasy.h"            // FANTASY: ROM e voce da SD in /fantasy/, CPU di NIBBLER, verticale
#include "qbert.h"              // Q*BERT: ROM da SD in /qbert/, 8088 sul core NEC + Votrax, verticale
#include "polepos.h"            // POLE POSITION: ROM da SD in /polepos/, Z80 + 2 Z8002 + 4 custom Namco
#include "starwars.h"           // STAR WARS: ROM da SD in /starwars/, 2x 6809 + Math Box + AVG + 4 POKEY + TMS5220
#include "lingua.h"             // TR(): scritte in italiano / inglese

extern jd9165_lcd lcd;

// bit gamepad (come chooser.cpp / input_bt.cpp)
#define B_UP    0x04
#define B_DOWN  0x08
#define B_FIRE  0x10
#define B_START 0x20

// ---- testo font8x8 scalato, blittato direttamente sul pannello ----
//   Stessa tecnica di poc_text() in daphne_poc.cpp: un buffer temporaneo della
//   sola stringa, un solo lcd_draw_bitmap. Niente framebuffer intero: qui
//   disegniamo due righe su nero e basta.
static void am_text_center(int y, const char *s, uint16_t fg, uint16_t bg, int SC)
{
    if (SC < 1) SC = 1;
    int n = (int)strlen(s);
    if (n > 40) n = 40;
    const int W = n * 8 * SC, H = 8 * SC;
    if (W > LCD_H_RES) return;
    int x = (LCD_H_RES - W) / 2;

    uint16_t *buf = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_INTERNAL);
    if (!buf) buf = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_SPIRAM);
    if (!buf) return;
    for (int i = 0; i < W * H; i++) buf[i] = bg;

    for (int ci = 0; ci < n; ci++) {
        char c = s[ci];
        if (c < 0x20 || c > 0x7E) c = 0x20;
        const uint8_t *g = FONT8X8[c - 0x20];
        for (int row = 0; row < 8; row++) {
            uint8_t bits = g[row];
            for (int col = 0; col < 8; col++) {
                if (!(bits & (1 << col))) continue;
                int px0 = (ci * 8 + col) * SC, py0 = row * SC;
                for (int dy = 0; dy < SC; dy++)
                    for (int dx = 0; dx < SC; dx++)
                        buf[(py0 + dy) * W + (px0 + dx)] = fg;
            }
        }
    }
    lcd.lcd_draw_bitmap(x, y, x + W, y + H, buf);
    heap_caps_free(buf);
}

// ---------------------------------------------------------------- framebuffer
// Compongo logo + testo in un unico buffer PSRAM a schermo intero e lo blitto in
// un colpo solo, come fa draw_menu() del chooser: niente vincoli di allineamento
// sulle sotto-immagini e niente corse col DMA asincrono del pannello.
static uint16_t *g_fb = nullptr;

// SFONDO: foto della sala giochi (1024x600 RGB565) da /sdcard/arcade/menubg.scr,
// prodotta da make_arcade_bg.py (gia' SCURITA li' dentro: sopra ci va del testo).
// Caricata UNA VOLTA in arcade_menu_start e riusata a ogni ridisegno — rileggerla
// dalla SD a ogni movimento del cursore costerebbe 1.2 MB di lettura per tasto.
// Se manca il file, il menu resta com'era: fondo nero.
static uint16_t *g_bg = nullptr;
static int       g_bg_w = 0, g_bg_h = 0;

static void am_free_buffers(void)
{
    if (g_fb) { heap_caps_free(g_fb); g_fb = nullptr; }
    if (g_bg) { heap_caps_free(g_bg); g_bg = nullptr; g_bg_w = g_bg_h = 0; }
}

static void am_fb_text(int x, int y, const char *s, uint16_t fg, int SC)
{
    for (int ci = 0; s[ci]; ci++) {
        char c = s[ci];
        if (c < 0x20 || c > 0x7E) c = 0x20;
        const uint8_t *g = FONT8X8[c - 0x20];
        for (int row = 0; row < 8; row++) {
            uint8_t bits = g[row];
            for (int col = 0; col < 8; col++) {
                if (!(bits & (1 << col))) continue;
                for (int dy = 0; dy < SC; dy++) {
                    int py = y + row * SC + dy;
                    if (py < 0 || py >= LCD_V_RES) continue;
                    for (int dx = 0; dx < SC; dx++) {
                        int px = x + (ci * 8 + col) * SC + dx;
                        if (px < 0 || px >= LCD_H_RES) continue;
                        g_fb[(size_t)py * LCD_H_RES + px] = fg;
                    }
                }
            }
        }
    }
}

static void am_fb_text_center(int y, const char *s, uint16_t fg, int SC)
{
    int n = (int)strlen(s);
    int x = (LCD_H_RES - n * 8 * SC) / 2;
    if (x < 0) x = 0;
    am_fb_text(x, y, s, fg, SC);
}

// ---------------------------------------------------------------- griglia
// Elenco giochi ARCADE. Ogni voce: nome, funzione di avvio (crea il suo task e
// ritorna, come gli altri moduli), logo .scr opzionale su SD (nullptr o file
// mancante = solo testo, nessun fallback muto).
struct ArcadeGame {
    const char *name;
    void      (*start)(void);
    const char *logo_scr;
    // ⭐ Logo in FLASH, alternativa alla SD. Serve ai giochi che NON toccano la
    // scheda: se c'e', il .scr non viene nemmeno cercato. Sono gli stessi pixel
    // gia' scalati a 513x220, quindi il menu non deve fare niente di diverso.
    // (E' la stessa aggiunta gia' fatta in shmup_menu.cpp per Galaga.)
    const unsigned short *logo_flash;
    int logo_w, logo_h;
    // ⭐⭐ Il gioco vuole il monitor GIRATO. E' l'unica voce di questo menu che
    // lo fa: il pannello si gira PRIMA di lanciare, e al ritorno dal gioco
    // (long press = esp_restart) e' il menu di avvio a rimetterlo dritto, che
    // e' anche il posto giusto per farlo — cosi' vale per qualunque strada si
    // esca, non solo per questa. Vedi GALAGONE.ino.
    bool verticale;
};
// ⭐ ORDINE ALFABETICO per NOME VISUALIZZATO (richiesta dell'utente, 2026-08-01).
// I titoli che cominciano per cifra vengono prima delle lettere, come in ogni
// elenco. ⚠️ Un gioco nuovo va inserito al POSTO GIUSTO, non in fondo.
// L'ordine di questa tabella e' solo quello del menu: non e' legato a niente
// altro (la voce si lancia col puntatore a funzione, e la selezione non viene
// salvata da nessuna parte — si riparte sempre dalla prima).
//
// STORIA DEL LAYOUT, che serve quando si aggiunge una voce:
//  - OTTAVA voce (2026-07-28): il passo si sarebbe stretto a 17 px contro i
//    24 px di altezza del testo, cioe' righe SOVRAPPOSTE. Invece di
//    rimpicciolire il testo o rigenerare i loghi piu' bassi si e' guadagnato
//    spazio in alto: logo da y=150 a y=100 (sotto il titolo c'era un buco) e
//    lista da y=400 a y=340. Passo di nuovo 25 px, loghi invariati (max 240:
//    100+240 = 340, a filo), testo alla scala 3.
//  - NONA voce (2026-07-29): li' lo spazio in alto era finito davvero. Invece
//    di rimpicciolire il testo o passare a due colonne, la lista e' diventata
//    una FINESTRA SCORREVOLE (AM_VISIBILI voci per volta). Cosi' il passo resta
//    25 px e le voci successive non richiedono altro lavoro.
// ⛔ 2026-08-14: i SEI giochi a schermo VERTICALE (batsugun, dogyuun, gyruss,
// mazinger, raiden, xevious — quelli con `*_PANNELLO_GIRATO 1`) sono stati
// SPOSTATI nella nuova categoria «SHOOT'EM UP VERTICALI» (shmup_menu.cpp).
// Non sono doppioni: qui non ci sono piu'. Da 18 voci a 12.
// ⚠️ SUPER XEVIOUS resta QUI: nonostante il nome e' il set Nintendo VS. e il
// suo quadro e' orizzontale.
// ⭐⭐ 2026-08-18, MOTORACE USA: e' l'ECCEZIONE alla riga qui sopra. Il suo
// quadro e' VERTICALE (MAME: ROT270) e il monitor va girato, ma l'utente lo
// vuole in questo elenco e non fra i verticali — quindi la rotazione la fa
// questo menu, per la sola voce che ha `verticale = true`. Non e' una svista:
// se un domani ne arrivasse un secondo, basta metterci `true` e funziona.
static const ArcadeGame ARCADE_GAMES[] = {
    { "1944",             cps1944_start,  "/sdcard/arcade/1944.scr",     nullptr, 0, 0, false },
    // ⭐⭐ BOMB JACK: verticale come Pac-Man (224x288), tutto in flash.
    //    In ordine alfabetico sta fra 1944 e BLACK TIGER.
    { "BOMB JACK",        bombjack_start, nullptr,
      bombjack_menu_logo, BOMBJACK_MENU_LOGO_W, BOMBJACK_MENU_LOGO_H_PX, true },
    { "BLACK TIGER",      blktiger_start, "/sdcard/arcade/blktiger.scr", nullptr, 0, 0, false },
    { "BUBBLE BOBBLE",    boblbobl_start, "/sdcard/arcade/boblbobl.scr", nullptr, 0, 0, false },
    // ⭐⭐ BURNIN' RUBBER: verticale (MAME ROT270), tutto in flash — logo compreso.
    //    ⛔ Terza geometria diversa fra i verticali di questo menu: **240x256**
    //    (non 224x288 come Pac-Man/Bomb Jack, non 224x256 come Commando), con
    //    pixel non quadri -> scale 40/16 e 50/16 = 600x800, 4:3 esatto.
    //    ⚠️ Sul cabinato servono DUE pressioni del gettone per un credito: e' un
    //    limite che arriva col sorgente, non una regressione.
    { "BURNIN' RUBBER",   brubber_start,  nullptr,
      brubber_menu_logo, BRUBBER_MENU_LOGO_W, BRUBBER_MENU_LOGO_H_PX, true },
    // ⭐⭐ CABAL (TAD Corporation 1988, set `cabal` = World/Joystick): ROM dalla
    //    SD in /sdcard/cabal/ (2,5 MB), logo dalla SD come gli altri giochi che
    //    leggono da li'.
    //    ⛔ `verticale = false` ed e' preso dalla FONTE: MAME dichiara **ROT0**
    //    e `set_visarea(0*8, 32*8-1, 2*8, 30*8-1)` da' un quadro **256x224**,
    //    piu' largo che alto. Il pannello non si gira.
    //    ⭐ E' il TERZO gioco Seibu della console dopo RAIDEN e TOKI, e il
    //    modulo sonoro e' lo stesso — ma il chip FM no (YM2151, non YM3812) e
    //    i campioni sono due MSM5205, non un OKI6295. Vedi la testa di cabal.cpp.
    //    ⚠️ In ordine alfabetico CABAL viene dopo BURNIN' RUBBER e prima di
    //    COMMANDO.
    { "CABAL",            cabal_start,    "/sdcard/arcade/cabal.scr",    nullptr, 0, 0, false },
    // ⭐⭐ COMMANDO: verticale (MAME ROT270), tutto in flash — logo compreso.
    //    ⛔ La sua geometria NON e' quella di Pac-Man/Bomb Jack: il quadro e'
    //    224x256 con pixel NON quadri, quindi due scale diverse (le stesse di
    //    Gyruss). Sta scritto in commando.cpp, non si copia da qui accanto.
    { "COMMANDO",         commando_start, nullptr,
      commando_menu_logo, COMMANDO_MENU_LOGO_W, COMMANDO_MENU_LOGO_H_PX, true },
    // ⭐⭐ DONKEY KONG (Nintendo 1981): verticale, pannello girato. In ordine
    //    alfabetico sta fra COMMANDO e FROGGER.
    //    ⭐ Geometria IDENTICA a FROGGER e per la stessa ragione: e' lo schema
    //    galagino a 36 righe di tile (buffer 224x288, finestra 224x256 dalla
    //    riga 16, scale 42/16 e 49/16). Non e' copiata «perche' e' un altro
    //    verticale» — i due buffer sono proprio lo stesso oggetto, stesso
    //    `tileaddr` e stessi blitter. Il conto sta in testa a dkong.cpp.
    //    ⛔⛔ E' l'UNICO gioco galagino di questa console che tiene i dati
    //    sulla **microSD** (`/sdcard/dkong/`, 14 file, 121 KB, da
    //    `romconv_dkong.py`): richiesta esplicita dell'utente. Frogger,
    //    Nibbler, Pac-Man e Bomb Jack hanno tutto in flash.
    { "DONKEY KONG",      dkong_start,    "/sdcard/arcade/dkong.scr",    nullptr, 0, 0, true },
    // ⭐⭐ DONKEY KONG JR (Nintendo 1982): stesso hardware del padre, stessa
    //    geometria, stesse scale — ma **quasi tutte le altre costanti sono
    //    diverse**: ROM da 24 KB, 512 tile in due banchi, DMA da 1024 byte e
    //    formule degli sprite specchiate. L'elenco completo, preso dalla fonte,
    //    sta in testa a dkongjr.cpp: e' quello il lavoro di un secondo caso
    //    ([[feedback_costante_del_primo_caso]]), non il gioco nuovo.
    //    ⚠️ I versi degli effetti sono quelli di DONKEY KONG: lo dice il
    //    sorgente da cui viene («use Dkong sounds here to save flash memory»).
    { "DONKEY KONG JR",   dkongjr_start,  "/sdcard/arcade/dkongjr.scr",  nullptr, 0, 0, true },
    // ⭐⭐ DONKEY KONG 3 (Nintendo 1983): ⛔ **NON e' lo stesso hardware** dei
    //    due qui sopra, nonostante il nome. Il suono lo fanno DUE RP2A03 (6502
    //    + APU del NES) invece di un 8048, la tavolozza dei tile passa da una
    //    PROM di codici colore e la ROM del Z80 e' un'immagine da 64 KB con un
    //    buco in mezzo. Del padre resta solo lo schema galagino del video.
    //    ⭐ È l'unico dei tre con la ZIP in `ROMS/`: cinque regioni su sette
    //    sono ricavate da lei e PROVATE identiche al porting che gira.
    { "DONKEY KONG 3",    dkong3_start,   "/sdcard/arcade/dkong3.scr",   nullptr, 0, 0, true },
    // ⭐⭐ FANTASY (SNK / Rock-Ola 1981, set `fantasyu`): VERTICALE, MAME **ROT90**
    //    con quadro nativo 256x224 -> `verticale = true`. Stessa scheda di
    //    NIBBLER (e la stessa copia del 6502, vedi snk6502_cpu.h). Dati e VOCE
    //    sulla SD in /fantasy/ (romconv_fantasy.py). In ordine alfabetico sta
    //    fra DONKEY KONG 3 e FROGGER.
    { "FANTASY",          fantasy_start,  "/sdcard/arcade/fantasy.scr",  nullptr, 0, 0, true },
    // ⭐⭐ FROGGER (Konami 1981): verticale (MAME **ROT90**), pannello girato.
    //    ⛔ Primo gioco su hardware GALAXIAN di questa console. La sua
    //    risoluzione NON e' quella che dichiara l'ADB (768x224): quel 768 e'
    //    il clock a TRE punti per pixel — il quadro vero e' 256x224, cioe'
    //    224x256 girato. Il conto delle scale sta in testa a frogger.cpp.
    //    ⭐ ROM, caratteri, sprite e colori sono in FLASH: dalla SD arriva solo
    //    questo logo, come per NIBBLER.
    { "FROGGER",          frogger_start,  "/sdcard/arcade/frogger.scr",  nullptr, 0, 0, true },
    { "GHOSTS'N GOBLINS", gng_start,      "/sdcard/arcade/gng.scr",      nullptr, 0, 0, false },
    { "GHOULS'N GHOSTS",  ghouls_start,   "/sdcard/arcade/ghouls.scr",   nullptr, 0, 0, false },
    // ⭐⭐ GOLDEN AXE (Sega System 16B, 1989): ROM dalla SD in /sdcard/goldnaxe/.
    //    ⛔ `verticale = false` ed e' preso dalla FONTE, non dedotto: MAME
    //    dichiara **ROT0** per il set `goldnaxe` e `set_raw(..., 400, 0, 320,
    //    262, 0, 224)` da' un quadro **320x224**, piu' largo che alto. Il
    //    pannello non si gira.
    //    ⚠️ E' il secondo System 16 del progetto dopo SHINOBI, ma NON e' lo
    //    stesso hardware: qui la mappa di memoria del 68000 la programma un MCU
    //    i8751 (core MCS-51, il nono del progetto). Vedi la testa di goldnaxe.cpp.
    { "GOLDEN AXE",       goldnaxe_start, "/sdcard/arcade/goldnaxe.scr", nullptr, 0, 0, false },
    // ⭐ GREEN BERET (Konami 1985, set `gberet`): quadro ORIZZONTALE 256x224
    //    (MAME **ROT0**, `set_raw(..., 384, 0, 256, 264, 16, 240)`), monitor
    //    dritto -> `verticale = false`. Dati sulla SD in /gberet/
    //    (romconv_gberet.py). In ordine alfabetico GREEN viene dopo GOLDEN.
    { "GREEN BERET",      gberet_start,   "/sdcard/arcade/gberet.scr",   nullptr, 0, 0, false },
    { "HYPER OLYMPIC",    hyprolym_start, "/sdcard/arcade/hyprolym.scr", nullptr, 0, 0, false },
    { "HYPER SPORTS",     hyperspt_start, "/sdcard/arcade/hyperspt.scr", nullptr, 0, 0, false },
    // ⭐⭐ LADY BUG (Universal 1981, set `ladybug`): VERTICALE, MAME **ROT270**
    //    con quadro nativo 240x192 -> `verticale = true`, il pannello si gira
    //    da solo prima di lanciarlo (come MOTORACE USA, l'altra eccezione
    //    verticale di questo menu). Dati sulla SD in /ladybug/
    //    (romconv_ladybug.py). In ordine alfabetico LADY viene prima di MARIO.
    { "LADY BUG",         ladybug_start,  "/sdcard/arcade/ladybug.scr",  nullptr, 0, 0, true },
    // ⭐ MARIO BROS. (Nintendo 1983): quadro ORIZZONTALE 256x224 (ROT0), monitor
    //    dritto -> `verticale = false`. Dati sulla SD in /mario/
    //    (romconv_mario.py, set `mariof`). In ordine alfabetico MARIO viene prima
    //    di MOON.
    { "MARIO BROS.",      mario_start,    "/sdcard/arcade/mario.scr",    nullptr, 0, 0, false },
    // ⭐ MOON PATROL (Irem 1982): quadro ORIZZONTALE 240x252 (ROT0), monitor
    //    dritto -> `verticale = false`. Dati sulla SD in /mpatrol/
    //    (romconv_mpatrol.py). In ordine alfabetico MOON viene prima di MOTORACE.
    { "MOON PATROL",      mpatrol_start,  "/sdcard/arcade/mpatrol.scr",  nullptr, 0, 0, false },
    // ⭐⭐ MOTORACE USA: NON TOCCA LA SD PER NIENTE. ROM, ROM sonora, grafica e
    //    colori stanno negli header PROGMEM, e da qui anche il logo del menu.
    //    ⚠️ `logo_scr` e' apposta `nullptr`: se ci fosse un percorso, alla prima
    //    occasione qualcuno rimetterebbe il .scr sulla SD e i due si potrebbero
    //    sfasare. Il logo ha UNA sola sorgente ([[feedback_full33_compiled_file_check]]).
    //    ⭐ `verticale = true`: il pannello si gira da solo prima di lanciarlo.
    { "MOTORACE USA",     motorace_start, nullptr,
      motorace_menu_logo, MOTORACE_MENU_LOGO_W, MOTORACE_MENU_LOGO_H_PX, true },
    // ⭐⭐ MS. PAC-MAN e PAC-MAN: due voci, UN SOLO modulo (`pacman.cpp`) —
    //    Ms. Pac-Man e' la stessa scheda con una ROM di estensione. Anche loro
    //    verticali (224x288, come Galaga) e anche loro interamente in flash.
    //    ⚠️ In ordine alfabetico MS. viene prima di OUT RUN e dopo MOTORACE.
    { "MS. PAC-MAN",      mspacman_start, nullptr,
      mspacman_menu_logo, MSPACMAN_MENU_LOGO_W, MSPACMAN_MENU_LOGO_H_PX, true },
    // ⭐⭐ NIBBLER (Rock-Ola 1982): verticale (MAME **ROT90**), quindi il
    //    pannello si gira da solo prima di lanciarlo — `verticale = true`.
    //    ⛔ La sua geometria NON si copia dal vicino: `set_raw(11.289MHz/2, 360,
    //    0, 256, 262, 0, 224)` da' **256x224** con pixel non quadri, cioe' un
    //    buffer 224x256 e DUE scale (42/16 e 49/16 -> 588x784, 3:4 esatto).
    //    Il conto sta in testa a nibbler.cpp.
    //    ⭐ ROM, grafica, colori e suono sono in FLASH: dalla SD arriva **solo
    //    questo logo**. E' l'unico gioco «tutto in flash» del menu che ha il
    //    `.scr` invece del logo in flash, e non e' una svista: e' quello che ha
    //    chiesto l'utente. Se un domani lo si volesse in flash, basta un
    //    `convert_nibbler_logo.py` come per Pac-Man e togliere il percorso qui.
    { "NIBBLER",          nibbler_start,  "/sdcard/arcade/nibbler.scr",  nullptr, 0, 0, true },
    // ⭐⭐ OPERATION WOLF (Taito, 1987): ROM **dalla SD** in /sdcard/opwolf/
    //    (2,81 MB), logo dalla SD come gli altri giochi che leggono da li'.
    //    `verticale = false`: MAME dichiara **ROT0** per opwolf e per tutti i
    //    suoi cloni, e `set_visarea` da' 320x240 — 4:3 esatto.
    //    ⚠️ E' un gioco a PISTOLA: il mirino si muove col joystick, A spara,
    //    B lancia la granata. La sensibilita' e' la manopola `OW_MIRA_PASSO`
    //    in opwolf.cpp, e non c'e' in nessun altro posto.
    //    ⛔ Il c-chip di protezione e' **simulato** (MAME 0.200): senza, il
    //    gioco non conta i gettoni e non genera nemici. Vedi opwolf.cpp.
    { "OPERATION WOLF",   opwolf_start,   "/sdcard/arcade/opwolf.scr",   nullptr, 0, 0, false },
    { "OUT RUN",          outrun_start,   "/sdcard/arcade/outrun.scr",   nullptr, 0, 0, false },
    { "PAC-MAN",          pacman_start,   nullptr,
      pacman_menu_logo, PACMAN_MENU_LOGO_W, PACMAN_MENU_LOGO_H_PX, true },
    // ⭐⭐ POPEYE (Nintendo TPP2, 1982): ROM **dalla SD** in /sdcard/popeye/,
    //    logo dalla SD come gli altri giochi che leggono da li'.
    //    ⛔ `verticale = false`, ed e' MISURATO, non dedotto: MAME dichiara
    //    **ROT0** per popeye e per tutti e otto i suoi cloni, e la sua
    //    `set_visarea(0,511, 32,479)` da' un quadro **512x448**, piu' largo che
    //    alto. Sta anche nell'indice del progetto, sotto «ORIZZONTALI, 5
    //    (niente pannello da girare)». Girare il monitor lo mostrerebbe
    //    coricato E piu' piccolo. Il perche' per esteso e' in testa a popeye.cpp.
    // ⭐⭐ POLE POSITION (Namco 1982): ROM **dalla SD** in /sdcard/polepos/
    //    (324 KB), logo dalla SD. `verticale = false`: MAME dichiara **ROT0** per
    //    polepos e per tutti i suoi cloni, e `set_raw(..., 384, 0, 256, 264, 16,
    //    240)` da' un quadro **256x224** (lo stesso di CABAL: 784x588 a 120/6).
    //    ⚠️ Comandi: A acceleratore, B freno, sinistra/destra il volante,
    //    SU marcia alta, GIU' marcia bassa. Niente START: parte col gettone.
    //    ⚠️ In ordine alfabetico POLE viene prima di POPEYE (L < P).
    { "POLE POSITION",    polepos_start,  "/sdcard/arcade/polepos.scr",  nullptr, 0, 0, false },
    { "POPEYE",           popeye_start,   "/sdcard/arcade/popeye.scr",   nullptr, 0, 0, false },
    // ⭐⭐ Q*BERT (Gottlieb 1982): verticale (MAME **ROT270**) con quadro nativo
    //    256x240 -> `verticale = true`, il pannello si gira da solo. Stessa
    //    situazione di LADY BUG (buffer orizzontale, PPA 0). Dati sulla SD in
    //    /qbert/ (rom, snd, bg, spr, vox), logo in /arcade/qbert.scr.
    { "Q*BERT",           qbert_start,    "/sdcard/arcade/qbert.scr",    nullptr, 0, 0, true },
    // ⭐⭐ RAINBOW ISLANDS (Taito, 1987): ROM **dalla SD** in /sdcard/rbisland/
    //    (2,86 MB), logo dalla SD come gli altri giochi che leggono da li'.
    //    `verticale = false`: MAME dichiara **ROT0** per rbisland e per tutti i
    //    suoi cloni, e `set_visarea(0,319, 16,239)` da' un quadro **320x224** —
    //    lo stesso di SHINOBI, da cui viene la coppia di scale (39/16 e 42/16).
    //    ⚠️ Joystick a DUE direzioni: A salta, B spara l'arcobaleno, e la leva
    //    in ALTO fa saltare pure lei (manopola `RB_SU_SALTA` in rbisland.cpp).
    //    ⛔ Il c-chip di protezione e' **simulato** (MAME 0.180): senza, il
    //    gioco non legge nemmeno il joystick — tutti gli ingressi passano da li'.
    { "RAINBOW ISLANDS",  rbisland_start, "/sdcard/arcade/rbisland.scr", nullptr, 0, 0, false },
    { "SHINOBI",          shinobi_start,  "/sdcard/arcade/shinobi.scr",  nullptr, 0, 0, false },
    // ⭐⭐ STAR WARS (Atari 1983): VETTORIALE, ROM **dalla SD** in /sdcard/starwars/
    //    (74 KB), logo dalla SD. `verticale = false`: MAME dichiara **ROT0** e
    //    `vector.set_visarea(0, 250, 0, 280)` su un monitor 4:3 — i vettori si
    //    disegnano direttamente a 800x600 sul pannello dritto.
    //    ⚠️ Comandi: il joystick muove la cloche (torna al centro quando lo si
    //    molla), A spara (i due grilletti), B = i due pulsanti dei pollici.
    //    Niente START: dopo il gettone si parte col grilletto.
    //    ⚠️ In ordine alfabetico STAR viene prima di STRIDER (A < R).
    { "STAR WARS",        starwars_start, "/sdcard/arcade/starwars.scr", nullptr, 0, 0, false },
    { "STRIDER",          strider_start,  "/sdcard/arcade/strider.scr",  nullptr, 0, 0, false },
    // ⭐⭐ SUPER COBRA (Konami 1981): verticale (MAME **ROT90**), pannello girato.
    //    ⭐ SECONDO gioco su hardware GALAXIAN di questa console dopo FROGGER, e
    //    la geometria e' la SUA, non «quella di un altro verticale»: stesso chip
    //    video, stessa `set_raw()`, stesso buffer galagino a 36 righe di tile —
    //    quadro 256x224 (NON il 768x224 dell'ADB, che e' il clock a tre punti
    //    per pixel), finestra 224x256 dalla riga 16, scale 42/16 e 49/16.
    //    Il conto rifatto sta in testa a supercobra.cpp.
    //    ⛔ ROM, grafica e tavolozza stanno sulla **microSD** in `/scobra/`
    //    (52 KB, da `romconv_supercobra.py`): richiesta esplicita dell'utente,
    //    come per DONKEY KONG. Frogger invece ha tutto in flash.
    //    ⚠️ In ordine alfabetico SUPER COBRA viene prima di SUPER XEVIOUS.
    { "SUPER COBRA",      supercobra_start, "/sdcard/arcade/scobra.scr", nullptr, 0, 0, true },
    // ⚠️ SUPER XEVIOUS non e' un secondo Xevious: e' «Vs. Super Xevious», il
    //    set Nintendo VS. UniSystem (un NES da sala giochi). Emulatore diverso,
    //    ROM diverse — vedi supxevs.h. Sta qui perche' l'ordine e' ALFABETICO.
    { "SUPER XEVIOUS",    supxevs_start,  "/sdcard/arcade/supxevs.scr",  nullptr, 0, 0, false },
    // ⭐ TOKI: stesso modulo sonoro Seibu di RAIDEN (Z80 cifrato SEI80BU +
    //    YM3812 + OKI6295), ma CPU 68000 e schermo orizzontale.
    { "TOKI",             toki_start,     "/sdcard/arcade/toki.scr",     nullptr, 0, 0, false },
};
#define ARCADE_N ((int)(sizeof(ARCADE_GAMES) / sizeof(ARCADE_GAMES[0])))

// I pixel del logo del gioco `sel`, presi dalla FLASH o dalla SD.
// ⚠️ `*da_liberare` e' non-nullo SOLO quando il buffer viene dalla SD: il logo in
//    flash non si libera, o si darebbe della FLASH in pasto a `heap_caps_free`.
//    Stessa funzione (e stessa trappola) di `sm_logo()` in shmup_menu.cpp.
static const uint16_t *am_logo(int sel, int *w, int *h, uint16_t **da_liberare)
{
    *da_liberare = nullptr;
    if (ARCADE_GAMES[sel].logo_flash) {
        *w = ARCADE_GAMES[sel].logo_w;
        *h = ARCADE_GAMES[sel].logo_h;
        return (const uint16_t *)ARCADE_GAMES[sel].logo_flash;
    }
    if (!ARCADE_GAMES[sel].logo_scr) return nullptr;
    *da_liberare = sd_load_scr(ARCADE_GAMES[sel].logo_scr, w, h);
    return *da_liberare;
}

// Compone l'intera schermata (titolo + logo del selezionato + lista con cursore)
// in g_fb e la blitta. Menu, non hot-path: ridisegnare a ogni spostamento va bene.
static void am_draw_menu(int sel)
{
    // base: sfondo fotografico se c'e', altrimenti nero come prima
    if (g_bg && g_bg_w == LCD_H_RES && g_bg_h == LCD_V_RES)
        memcpy(g_fb, g_bg, (size_t)LCD_H_RES * LCD_V_RES * 2);
    else
        memset(g_fb, 0, (size_t)LCD_H_RES * LCD_V_RES * 2);
    am_fb_text_center(40, TR("GIOCHI ARCADE", "ARCADE GAMES"), 0xFFE0, 6);

    // logo del gioco selezionato: dalla flash se ce l'ha, altrimenti dalla SD
    int lw = 0, lh = 0;
    uint16_t *da_liberare = nullptr;
    const uint16_t *logo = am_logo(sel, &lw, &lh, &da_liberare);
    if (logo) {
        int lx = (LCD_H_RES - lw) / 2, ly = 100;   // 150 -> 100: spazio per l'8a voce
        if (lx < 0) lx = 0;
        int cw = (lw < LCD_H_RES) ? lw : LCD_H_RES;
        int ch = (ly + lh < LCD_V_RES) ? lh : (LCD_V_RES - ly);
        for (int r = 0; r < ch; r++)
            memcpy(g_fb + (size_t)(ly + r) * LCD_H_RES + lx,
                   logo + (size_t)r * lw, (size_t)cw * 2);
        if (da_liberare) heap_caps_free(da_liberare);
    }

    // lista voci con cursore. Il passo si stringe da solo quando le voci
    // aumentano: con 4 giochi il passo fisso di 46 px faceva finire l'ultima
    // riga SOTTO la riga dei comandi (y=545). Lo spazio utile va da y0 alla
    // riga comandi, meno l'altezza di una riga di testo (8*3 = 24 px).
    // y0 sceso da 400 a 340 con l'ottavo gioco: 8 righe da 24 px non stavano
    // piu' nei 121 px disponibili. Con 340 il passo calcolato e' 25 px.
    const int y0 = 340, y_cmd = 545, line_h = 24, step_max = 39;   // 19/11: 24 testo + 15 vuoto (utente)

    // ⭐ FINESTRA SCORREVOLE. Nello spazio utile (y0..riga comandi) ci stanno
    // AM_VISIBILI righe da line_h; oltre quel numero la lista SCORRE invece di
    // stringere il passo. E' lo stesso idiom del menu di avvio (chooser.cpp
    // win_center), girato in verticale: NON e' la selezione a stare sempre al
    // centro, e' una finestra. Tenendo il centro nell'intervallo
    // [meta, N-1-meta] la finestra e' sempre piena: la selezione si muove
    // DENTRO la finestra ai bordi e la trascina solo quando passa in mezzo.
    // ⚠️ Il clamp si fa sul PRIMO elemento, non sul "centro". Trascrivendo la
    // forma di chooser.cpp (`centro > N-1-meta`) si prende un difetto: quella
    // finestra e' DISPARI (3 tessere), dove i due modi coincidono; con una
    // finestra PARI il centro resta bloccato e l'ULTIMA voce non diventa mai
    // visibile — cioe' l'ultima della lista (oggi OUT RUN) non si sarebbe
    // potuta selezionare.
    const int AM_VISIBILI = (y_cmd - y0 - line_h) / step_max + 1;   // = 5 (19/11, passo 39)
    const int n_vis = (ARCADE_N < AM_VISIBILI) ? ARCADE_N : AM_VISIBILI;
    int primo = 0;
    if (ARCADE_N > n_vis) {
        primo = sel - n_vis / 2;
        if (primo < 0) primo = 0;
        if (primo > ARCADE_N - n_vis) primo = ARCADE_N - n_vis;
    }

    int step = step_max;
    if (n_vis > 1) {
        step = (y_cmd - y0 - line_h) / (n_vis - 1);
        if (step > step_max) step = step_max;
    }
    for (int k = 0; k < n_vis; k++) {
        const int i = primo + k;
        char line[48];
        // le frecce dicono che sopra o sotto c'e' dell'altro: senza, con una
        // lista che scorre non si capisce che esistono altri giochi
        const char *marca = (i == sel) ? ">" : " ";
        if (k == 0 && primo > 0)                          marca = "^";
        if (k == n_vis - 1 && primo + n_vis < ARCADE_N)   marca = "v";
        snprintf(line, sizeof(line), "%s %s", marca, ARCADE_GAMES[i].name);
        am_fb_text_center(y0 + k * step, line, (i == sel) ? 0xFFFF : 0x8C51, 3);
    }

    am_fb_text_center(545, TR("SU/GIU scegli   FIRE gioca   START menu", "UP/DOWN select   FIRE play   START menu"), 0x8C51, 2);

    ble_icona_disegna(g_fb, LCD_H_RES, LCD_V_RES);       // spia BLUETOOTH
    for (int k = 0; k < 3; k++)          // riempie tutti i framebuffer DPI
        lcd.lcd_draw_bitmap(0, 0, LCD_H_RES, LCD_V_RES, g_fb);
}

// ---------------------------------------------------------------- rotazione
// Serve alla sola voce VERTICALE (MOTORACE). E' la trascrizione LETTERALE di
// sm_annulla/sm_avviso/sm_ruota di shmup_menu.cpp: quel codice ha gia' pagato
// un difetto che qui si ripresenterebbe identico ([[feedback_porta_non_riprogettare]]).
//
// ⛔⛔ Freno d'emergenza: senza, se una camma non scattasse il pannello
// girerebbe all'infinito. MA il tasto e' lo STESSO con cui si esce dal menu, e
// si esce tenendolo premuto — quindi si annulla solo su una pressione NUOVA: lo
// stato del tasto viene fotografato quando la rotazione comincia, e finche'
// resta quello non conta.
static bool am_start_era_giu = false;

static bool am_annulla(void)
{
    const bool giu = (bt_get_buttons() & B_START) != 0;
    if (!giu) { am_start_era_giu = false; return false; }   // rilasciato: da qui vale
    return !am_start_era_giu;
}

// Messaggio a tutto schermo mentre il monitor gira: sono secondi in cui non
// succede nient'altro, e senza avviso la console sembra piantata.
static void am_avviso(const char *s)
{
    lcd.clear_fb_black();
    for (int k = 0; k < 3; k++)
        am_text_center(280, s, 0xFFE0, 0x0000, 3);
}

static void am_ruota(int orient, const char *msg)
{
    if (schermo_orientamento() == orient) return;
    am_start_era_giu = (bt_get_buttons() & B_START) != 0;   // il tasto di adesso non annulla
    am_avviso(msg);
    schermo_orienta(orient);
}

void arcade_menu_start(void)
{
    bt_input_begin();                 // idempotente (il chooser l'ha gia' chiamata)
    schermo_begin();                  // idempotente
    schermo_set_annulla(am_annulla);

    // ⭐⭐ IL PANNELLO VA RIMESSO DRITTO PRIMA DI DISEGNARE. Da quando uscendo da
    // un gioco si rientra QUI invece che nel menu di avvio, ci si puo' arrivare
    // col monitor ancora GIRATO — capita uscendo da una voce `verticale` (oggi
    // MOTORACE). Questa lista ha un layout SOLO orizzontale: senza raddrizzare
    // si leggerebbe di traverso. Prima non serviva perche' a rimetterlo dritto
    // ci pensava il menu di avvio, che adesso viene saltato.
    // ⚠️ `am_ruota` esce subito se il verso e' gia' quello: entrando dal menu di
    //    avvio non costa niente e non muove il motore.
    am_ruota(SCHERMO_ORIZZONTALE, TR("RIMETTO IL DISPLAY ORIZZONTALE...", "TURNING THE DISPLAY HORIZONTAL..."));

    lcd.clear_fb_black();

    g_fb = (uint16_t *)heap_caps_malloc((size_t)LCD_H_RES * LCD_V_RES * 2, MALLOC_CAP_SPIRAM);
    // sfondo: solo se il framebuffer c'e' (senza, non lo userebbe nessuno)
    if (g_fb) g_bg = sd_load_scr("/sdcard/arcade/menubg.scr", &g_bg_w, &g_bg_h);

    int sel = 0;
    if (g_fb) {
        am_draw_menu(sel);
    } else {
        // PSRAM esaurita: almeno il testo, blittato direttamente (niente logo/cursore)
        for (int k = 0; k < 3; k++) {
            am_text_center(120, TR("GIOCHI ARCADE", "ARCADE GAMES"), 0xFFE0, 0x0000, 5);
            am_text_center(260, "FIRE = BLACK TIGER", 0xFFFF, 0x0000, 3);   // uguale in inglese
            am_text_center(320, TR("(SU/GIU per gli altri)", "(UP/DOWN for the others)"), 0x8C51, 0x0000, 2);
            am_text_center(440, TR("START = torna al menu boot", "START = back to boot menu"), 0x8C51, 0x0000, 2);
        }
    }

    // Navigazione: SU/GIU muovono il cursore, FIRE lancia il selezionato (che
    // crea il suo task e ritorna: usciamo e setup() finisce, loop() a vuoto),
    // START torna al menu boot via esp_restart.
    uint8_t prev = bt_get_buttons();
    MenuRipeti am_rip = { 0, 0 };   // stato dello scorrimento tenendo premuto
    uint32_t fiera_t = fiera_menu_inizio();   // 0 = MODALITA' FIERA spenta
    for (;;) {
        // 30 s senza toccare niente -> parte un gioco a caso (non torna)
        fiera_menu_attesa(&fiera_t);
        uint8_t b = bt_get_buttons();
        uint8_t edge = b & ~prev;
        prev = b;
        // COIN tenuto 2 s = VOLUME: barra a schermo e giro saltato (menu_volume.h)
        if (menu_volume(false)) { vTaskDelay(pdMS_TO_TICKS(30)); continue; }
        // ⭐ SU/GIU passano da `menu_ripeti`: tenendo premuto la lista SCORRE
        //    invece di avanzare di una voce per pressione (le manopole
        //    stanno in menu_ripeti.h). FIRE e START restano sul FRONTE:
        //    un lancio non si deve ripetere.
        const uint8_t dirs = menu_ripeti(&am_rip, b, edge, B_UP | B_DOWN);
        if (dirs & B_UP)   { sel = (sel - 1 + ARCADE_N) % ARCADE_N; if (g_fb) am_draw_menu(sel); }
        if (dirs & B_DOWN) { sel = (sel + 1) % ARCADE_N;      if (g_fb) am_draw_menu(sel); }
        if (edge & B_FIRE) {
            am_free_buffers();            // la PSRAM serve all'emulatore
            // ⭐ Il monitor si gira DA SOLO prima di lanciare una voce
            // verticale, e l'ordine conta: prima la rotazione, poi il gioco —
            // che appena parte puo' mettersi a leggere dalla SD, e la SD non si
            // tocca mentre il motore assorbe (spunto 200-300 mA sulla stessa
            // rete 5V). MOTORACE dalla SD non legge niente, ma la regola resta
            // scritta qui per la prossima voce verticale.
            if (ARCADE_GAMES[sel].verticale)
                am_ruota(SCHERMO_VERTICALE, TR("GIRO IL DISPLAY IN VERTICALE...", "TURNING THE DISPLAY VERTICAL..."));
            rientro_arma(RIENTRO_ARCADE);   // all'uscita si torna a QUESTA lista
            lcd.clear_fb_black();
            ARCADE_GAMES[sel].start();
            return;
        }
        if (edge & B_START) break;
        vTaskDelay(pdMS_TO_TICKS(30));
    }

    am_free_buffers();
    menu_torna_al_boot();             // «ATTENDI...», pannello spento, riavvio (chooser.h)
}

// ---------------------------------------------------------------- FIERA
// Lo stesso lancio del FIRE qui sopra, senza la lista: lo chiama fiera.cpp
// appena dopo il riavvio. ⚠️ NON arma il rientro: uscendo a mano (START 3 s)
// si torna al menu di avvio, e da li' la fiera riparte dopo 30 s fermi.
// ⭐ Il display si raddrizza anche per le voci ORIZZONTALI: il gioco di prima
//    poteva essere un verticale.
int arcade_fiera_quanti(void) { return ARCADE_N; }
bool arcade_fiera_verticale(int i)
{
    return i >= 0 && i < ARCADE_N && ARCADE_GAMES[i].verticale;
}

void arcade_fiera_lancia(int i)
{
    if (i < 0 || i >= ARCADE_N) return;
    bt_input_begin();                 // idempotente
    schermo_begin();                  // idempotente
    schermo_set_annulla(am_annulla);
    if (ARCADE_GAMES[i].verticale)
        am_ruota(SCHERMO_VERTICALE,   TR("GIRO IL DISPLAY IN VERTICALE...", "TURNING THE DISPLAY VERTICAL..."));
    else
        am_ruota(SCHERMO_ORIZZONTALE, TR("RIMETTO IL DISPLAY ORIZZONTALE...", "TURNING THE DISPLAY HORIZONTAL..."));
    lcd.clear_fb_black();
    fiera_in_gioco();                 // 2 minuti, o 30 s dall'ultimo tasto
    ARCADE_GAMES[i].start();
}

// ============================================================================
// input_bt.cpp — gamepad Bluetooth via bridge UART dal C6 (sorgente SPINNERINO PLUS)
//
//   Il C6 (firmware C6_BLE_Bridge/) fa da BLE HID host, si connette a un
//   gamepad Bluetooth (Xbox / PS / 8BitDo...) e trasmette sul suo TX un pacchetto
//   di 4 byte:  [0xAA][buttons][flags][xor]   @115200 8N1
//     buttons: LEFT 0x01, RIGHT 0x02, UP 0x04, DOWN 0x08,
//              FIRE 0x10, START 0x20, COIN 0x40, EXTRA 0x80
//     flags:   bit0 = Y, bit1 = gamepad connesso
//     xor    = 0xAA ^ buttons ^ flags
//
//   CABLAGGIO: C6 pad TXD (GPIO16) o RXD (GPIO17) --ponticello--> P4 BT_RX_PIN.
//   (il C6 trasmette lo stesso stream su entrambi i pad)
// ============================================================================
#include <Arduino.h>
#include <Preferences.h>        // interruttore BLUETOOTH del menu IMPOSTAZIONI
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "board_config.h"
#include "input_bt.h"
#include "audio_pce.h"
#include "ec11_mcp.h"           // pannello del mobile (joystick + tasti su MCP23017)
#include "fiera.h"              // MODALITA' FIERA: il cronometro in gioco gira qui

#define BT_SYNC        0xAA
#define BT_PKT_LEN     4
// Byte `flags` del bridge V2. Il V1 usava solo i primi due bit; i tasti X/Y e
// i dorsali stanno nei bit che erano liberi, quindi il pacchetto resta di 4
// byte e questo parser non e' cambiato di una riga.
#define BT_FLAG_Y      0x01     // tasto Y  -> tasto di gioco (NeoGeo D, cambio marcia)
#define BT_FLAG_CONN   0x02
#define BT_FLAG_X      0x04     // tasto X  -> tasto di gioco (NeoGeo C, freno)
#define BT_FLAG_L1     0x08     // dorsali: sparano gia' via FIRE, qui solo per uso futuro
#define BT_FLAG_R1     0x10
#define BT_FLAG_L2     0x20     // L2 = CATTURA schermo (nel V1 stava su Y)
#define BT_FLAG_R2     0x40

// bit della maschera buttons (dal firmware C6)
#define B_UP           0x04
#define B_DOWN         0x08
#define B_START        0x20
#define B_COIN         0x40

// ⛔⛔ Il PANNELLO del mobile (MCP23017) si SOMMA a questa stessa maschera, e
// quindi deve usare gli stessi bit del ponte. Non e' una cosa da ricordarsi:
// e' un controllo di COMPILAZIONE. Se un giorno il firmware del C6 sposta un
// bit, qui esce un errore invece che un tasto che in gioco ne muove un altro
// ([[feedback_costante_del_primo_caso]]).
static_assert(PAN_UP     == B_UP,      "pannello e ponte C6 divergono su UP");
static_assert(PAN_DOWN   == B_DOWN,    "pannello e ponte C6 divergono su DOWN");
static_assert(PAN_START  == B_START,   "pannello e ponte C6 divergono su START");
static_assert(PAN_COIN   == B_COIN,    "pannello e ponte C6 divergono su COIN");
static_assert(PAN_FLAG_X == BT_FLAG_X, "pannello e ponte C6 divergono su X");
static_assert(PAN_FLAG_Y == BT_FLAG_Y, "pannello e ponte C6 divergono su Y");
// ⚠️ E il pannello non deve mai toccare il bit di CONNESSIONE: quello significa
// «c'e' un pad BLE appaiato», e un tasto del mobile non lo e'.
static_assert(((PAN_FLAG_X | PAN_FLAG_Y) & BT_FLAG_CONN) == 0,
              "il pannello scrive nel bit CONN");

// Comandi in gioco:
//   L2 (flag dedicato dal C6)               -> SCATTA la foto (pressione singola)
//   X della PLANCIA tenuto 4s                -> SCATTA la foto (una per pressione)
//   COIN da solo, VOL_HOLD_MS (2s)          -> modalita' VOLUME (su/giu regola)
//   START da solo, 3s                        -> torna al MENU
// ⚠️ La cattura stava su Y fino al bridge V1. E' stata spostata su L2 per
//    liberare Y come tasto di gioco: con soli FIRE+EXTRA il NeoGeo restava
//    senza D e la granata doveva rubare lo START.
#define VOL_HOLD_MS    2000     // COIN da solo 2s -> modalita' volume
#define VOL_REPEAT_MS  180      // auto-ripetizione su/giu
#define COIN_MASK_MS    400     // oltre questa durata di hold COIN non mando SELECT al gioco

static HardwareSerial BtSerial(1);              // UART1 del P4 (solo RX)
// ⭐ DUE sorgenti, UNA maschera. `g_uart_*` e' l'ultimo pacchetto arrivato dal
// C6; `g_bt_*` e' cio' che vedono i giochi e i menu, cioe' **gamepad OR
// pannello del mobile**, ricalcolato a ogni giro del task (2 ms).
// ⚠️ Il calcolo NON puo' stare dentro il ciclo di lettura della UART: se il C6
// non e' collegato non arriva nessun pacchetto, quel ciclo non gira mai, e i
// tasti del mobile non arriverebbero da nessuna parte. E' la trappola di
// [[feedback_tasto_esiste_ma_non_arriva]] vista dal lato di CHI SCRIVE il flag.
static volatile uint8_t  g_uart_buttons = 0;
static volatile uint8_t  g_uart_flags   = 0;
static volatile uint8_t  g_bt_buttons   = 0;
static volatile uint8_t  g_bt_flags     = 0;      // byte `flags` combinato
static volatile bool     g_bt_connected = false;
static volatile bool     g_vol_mode     = false;
static volatile bool     g_shot_request = false;  // richiesta cattura (consumo one-shot)
static volatile uint32_t g_coin_ms      = 0;       // durata hold COIN-da-solo (0 = no)
static volatile bool     g_dl_mode      = false;   // Dragon's Lair: input pulito (no combo PCE)

// --- CATTURA: fronte di salita di L2 -> scatta la foto (gira nel bt_task) ---
// ⭐ Dalla PLANCIA (che L2 non ce l'ha): X tenuto SHOT_HOLD_MS -> UNA foto, poi
// si riarma solo al rilascio. Si legge `pan_flags()` e non `g_bt_flags`: il
// tasto X del pad resta un tasto e basta. Il PC Engine X non lo usa, e la
// richiesta la consuma solo pce_glue (gli altri giochi la ignorano).
#define SHOT_HOLD_MS   4000
static void bt_shot_update(void)
{
    // ⚠️ UNA sola statica per tutti e due i comandi, per non far salire le
    // globali ([[feedback_pce_lento_globali_soglia_vram]]):
    //   bit 0      = L2 premuto al giro prima
    //   bit 1..15  = istante (passi da 8 ms) in cui X della plancia e' stato premuto;
    //                0 = non premuto, 0x7FFF = foto gia' scattata, attende il rilascio
    // ⚠️ 16 bit e non 32: un uint32_t in piu' costava +8 byte di globali.
    static uint16_t st = 0;
    bool l2 = (g_bt_flags & BT_FLAG_L2) != 0;
    if (l2 && !(st & 1)) g_shot_request = true;  // pressione singola di L2
    uint16_t x_t0 = st >> 1;

    // ⚠️ `pan_flags_tenuti()` e non `pan_flags()`: con l'AUTOFIRE su X (MAPPA
    // PULSANTI) il bit si spegnerebbe ogni 34 ms e i 4 s non arriverebbero mai.
    if (pan_flags_tenuti() & PAN_FLAG_X) {
        uint16_t now = (uint16_t)((millis() >> 3) & 0x7FFF);
        if (x_t0 == 0) x_t0 = now ? now : 1;
        if (x_t0 != 0x7FFF && ((uint16_t)(now - x_t0) & 0x7FFF) >= SHOT_HOLD_MS / 8) {
            g_shot_request = true; x_t0 = 0x7FFF;
        }
    } else {
        x_t0 = 0;
    }
    st = (uint16_t)((x_t0 << 1) | (l2 ? 1u : 0u));
}

// --- macchina a stati VOLUME: COIN da solo (gira nel bt_task) ---
static void bt_vol_update(void)
{
    static uint32_t coin_t0 = 0, rep_last = 0;
    // In Dragon's Lair il COIN e' un input di GIOCO (credito): niente modalita'
    // volume ne' mascheramento, altrimenti il credito non si inserisce.
    if (g_dl_mode) { g_vol_mode = false; g_coin_ms = 0; coin_t0 = 0; return; }
    uint32_t now = millis();
    bool coin_only = (g_bt_buttons & B_COIN) != 0 && (g_bt_buttons & B_START) == 0;

    if (coin_only) {
        if (coin_t0 == 0) coin_t0 = now ? now : 1;
        g_coin_ms = now - coin_t0;
        if (!g_vol_mode && (now - coin_t0) >= VOL_HOLD_MS) g_vol_mode = true;
    } else {
        if (g_vol_mode) { g_vol_mode = false; audio_pce_vol_save(); }   // esci volume + salva
        coin_t0 = 0; g_coin_ms = 0;
    }

    if (g_vol_mode) {
        bool up   = (g_bt_buttons & B_UP)   != 0;
        bool down = (g_bt_buttons & B_DOWN) != 0;
        if (up || down) {
            if (rep_last == 0 || (now - rep_last) >= VOL_REPEAT_MS) {
                rep_last = now;
                audio_pce_vol_step(up ? +1 : -1);
            }
        } else {
            rep_last = 0;
        }
    }
}

// "torna al menu boot": START DA SOLO tenuto 3s -> riavvio (sia in DL che in PCE).
static void bt_menu_combo(void)
{
    static uint32_t t0 = 0;
    uint32_t now = millis();
    // START avvia la partita con un TAP (fronte di salita); tenerlo 3s = uscita al menu.
    // In DL START serve solo in attract per iniziare -> tenerlo 3s durante il gioco e'
    // sempre un'uscita voluta. (COIN==0 per non confondersi con la regolazione volume.)
    bool held = (g_bt_buttons & B_START) != 0 && (g_bt_buttons & B_COIN) == 0;
    if (held) {
        if (t0 == 0) t0 = now ? now : 1;
        if ((now - t0) >= 3000) esp_restart();
    } else {
        t0 = 0;
    }
}

// ---------------------------------------------------- interruttore BLUETOOTH
// ⭐⭐ DUE variabili, non una, e la ragione e' un LOCK-OUT vero: se lo spegnimento
// avesse effetto a caldo, chi disabilita il Bluetooth dal menu IMPOSTAZIONI
// usando il gamepad si troverebbe senza piu' un tasto per uscire dal menu (la
// plancia del mobile potrebbe non esserci). Percio':
//   · `g_ble_scelta` e' cio' che l'utente ha scelto e che sta in NVS — la legge
//     e la scrive il menu;
//   · `g_ble_attivo` e' la FOTOGRAFIA presa in `bt_input_begin()`, e solo questa
//     comanda il ponte. Cambia solo al riavvio.
// E' [[feedback_init_una_volta_sola_vs_rientro]] usato al contrario: qui il
// «una volta sola» e' voluto, e va scritto perche' non sembri una dimenticanza.
// ⚠️ La UART resta APERTA anche col Bluetooth spento, e non e' una svista: il
// GPIO32 pilota l'ingresso UART del C6, e lasciarlo flottante gli scaricherebbe
// addosso una tempesta di interrupt ([[feedback_pin_da_uscita_a_ingresso]]).
// Si smette di ASCOLTARE, non si stacca il filo.
static int  g_ble_scelta = -1;              // -1 = non ancora letta dalla NVS
static volatile bool g_ble_attivo = true;   // fotografia all'avvio

bool ble_abilitato(void)
{
    if (g_ble_scelta < 0) {
        g_ble_scelta = 1;                   // acceso, com'era prima che l'interruttore esistesse
        Preferences p;
        if (p.begin("cabinatone", true)) {  // sola lettura, stesso namespace del volume
            g_ble_scelta = p.getUChar("ble", 1) ? 1 : 0;
            p.end();
        }
    }
    return g_ble_scelta != 0;
}

// ⚠️ PREZZO DICHIARATO, non coperto: col Bluetooth spento l'unico ingresso e' la
// plancia del mobile. Se un giorno l'MCP23017 non rispondesse, non ci sarebbe
// piu' modo di rientrare nel menu per riaccenderlo (resterebbero: cancellare la
// NVS, o riflashare). La rete di sicurezza — «senza plancia lo spegnimento non
// si applica» — vorrebbe l'esito di `ec11_begin()`, che oggi viene chiamata
// DOPO la creazione del task: e' una modifica al percorso comune di tutti i
// giochi, quindi va da sola in un altro flash ([[feedback_una_modifica_per_flash]]).
void ble_imposta(bool on)
{
    g_ble_scelta = on ? 1 : 0;
    Preferences p;
    if (p.begin("cabinatone", false)) { p.putUChar("ble", on ? 1 : 0); p.end(); }
    // ⛔ `g_ble_attivo` NON si tocca: vedi il lock-out qui sopra.
}

static void bt_task(void *arg)
{
    for (;;) {
        while (g_ble_attivo && BtSerial.available() > 0) {
            if ((uint8_t)BtSerial.peek() != BT_SYNC) { BtSerial.read(); continue; }
            if (BtSerial.available() < BT_PKT_LEN) break;   // attendi il resto
            BtSerial.read();                                // consuma 0xAA
            uint8_t b = BtSerial.read();
            uint8_t f = BtSerial.read();
            uint8_t x = BtSerial.read();
            if (x != (uint8_t)(BT_SYNC ^ b ^ f)) continue;  // checksum: scarta
            g_uart_buttons = b;
            g_uart_flags   = f;
            g_bt_connected = (f & BT_FLAG_CONN) != 0;
        }
        // Pannello del mobile: si SOMMA al gamepad, non lo sostituisce — i due
        // devono poter convivere (uno gioca col pad, uno alla plancia).
        // ⭐ Va fatto QUI, prima delle tre combo, non dentro `bt_get_buttons()`:
        // volume (COIN 2s) e uscita al menu (START 3s) leggono `g_bt_buttons`
        // direttamente, e altrimenti dalla plancia non funzionerebbero.
        g_bt_buttons = (uint8_t)(g_uart_buttons | pan_buttons());
        g_bt_flags   = (uint8_t)(g_uart_flags   | pan_flags());
        // ⚠️ `g_bt_connected` resta del solo gamepad: dice «c'e' un pad BLE
        // appaiato», e i menu ci scrivono sopra un avviso. Un tasto del mobile
        // non e' un pad connesso.
        bt_shot_update();
        bt_vol_update();
        bt_menu_combo();
        fiera_sorveglia();      // MODALITA' FIERA: 2 minuti e cambia gioco
        vTaskDelay(pdMS_TO_TICKS(2));
    }
}

// Vedi input_bt.h: la usa solo la programmazione del C6.
void bt_uart_rilascia(void)
{
    g_ble_attivo = false;        // il task smette di leggere la porta
    vTaskDelay(pdMS_TO_TICKS(50));
    BtSerial.end();              // e la porta si libera
}

void bt_input_begin(void)
{
    static bool started = false;        // idempotente: puo' essere chiamata da
    if (started) return;                // menu-di-scelta E dal percorso scelto
    started = true;

    // pull-up sull'RX: se il C6 non e' ancora attivo la linea non fluttua
    // (evita framing error che scartano tutto lo stream)
    pinMode(BT_RX_PIN, INPUT_PULLUP);
    // ⛔ IL TX VA PILOTATO, non lasciato a -1. Col bridge V2 il GPIO17 del C6 e'
    //    diventato un INGRESSO UART: se il P4 non pilota il GPIO32, quella linea
    //    resta FLOTTANTE e il C6 riceve rumore senza sosta, con una tempesta di
    //    interrupt UART addosso a NimBLE (che sul C6 gira su un core solo).
    //    E' la stessa identica trappola del pull-up sull'RX qui sopra, vista
    //    dall'altro capo del filo. Aprendo la UART in trasmissione il pin resta
    //    a riposo ALTO, che e' il livello di quiete di una UART.
    BtSerial.begin(BT_BAUD, SERIAL_8N1, BT_RX_PIN, BT_TX_PIN);

    // ⭐ LA FOTOGRAFIA dell'interruttore BLUETOOTH, presa qui e mai piu' toccata
    // (il perche' e' scritto sopra `ble_abilitato()`). Va presa PRIMA della
    // `xTaskCreate`, non dopo: il task parte subito e leggerebbe altrimenti il
    // valore di partenza invece di quello scelto dall'utente.
    g_ble_attivo = ble_abilitato();

    // ⭐ MODALITA' FIERA: il cronometro sta in RTC e sopravvive al riavvio. Si
    // spegne QUI, prima che bt_task parta, e lo riaccende solo un gioco lanciato
    // dalla fiera (fiera.h).
    fiera_azzera();

    xTaskCreatePinnedToCore(bt_task, "bt", 4096, nullptr, 4, nullptr, 0);

    // ⭐ IL PANNELLO DEL MOBILE SI ACCENDE QUI, e per una ragione precisa:
    // `bt_input_begin()` e' l'UNICO punto che TUTTI i giochi e TUTTI i menu
    // chiamano gia'. Attaccandocisi, joystick, COIN, START e i tre pulsanti
    // valgono ovunque **senza toccare un solo file di gioco** — che e' anche il
    // raggio d'azione piu' piccolo possibile per una funzione che, per sua
    // natura, deve esserci dappertutto ([[feedback_una_modifica_per_flash]]).
    // ⚠️ COSTO DICHIARATO: lo stack del task di polling e' 3072 byte di RAM
    // INTERNA, e qui viene preso PRIMA dell'audio e del framebuffer. Prima
    // c'era nel solo ARKANOID; ora c'e' in tutti i giochi, cioe' il margine di
    // interna scende di 3 KB per tutti ([[feedback_audio_muto_e_ram_interna]]).
    // ⚠️ Se l'MCP23017 non c'e', `ec11_begin()` torna false e non alloca niente:
    // il valore di ritorno non si guarda qui perche' la spia rossa esiste gia'
    // dove serve (arkanoid, che senza encoder non e' giocabile); per gli altri
    // giochi «niente plancia» vuol dire semplicemente «si gioca col pad».
    ec11_begin();
}

void bt_set_dl_mode(bool on) { g_dl_mode = on; }

uint8_t bt_get_buttons(void)
{
    uint8_t b = g_bt_buttons;
    if (g_dl_mode) return b;    // Dragon's Lair: input grezzo/pulito, nessuna maschera
    // in modalita' volume, SELECT/SU/GIU regolano il volume e NON vanno al gioco
    if (g_vol_mode) b &= ~(B_COIN | B_UP | B_DOWN);
    // durante l'hold di COIN (arming volume) non spammare SELECT al gioco
    else if (g_coin_ms > COIN_MASK_MS) b &= ~B_COIN;
    return b;
}
uint8_t bt_raw_buttons(void) { return g_bt_buttons; }
// ⚠️ Il bit CONN si toglie: dice «c'e' un pad appaiato», non «qualcuno tocca» —
//    contarlo terrebbe ferma la MODALITA' FIERA per sempre col pad acceso.
bool    bt_qualcosa_premuto(void)
{
    return g_bt_buttons != 0 || (g_bt_flags & (uint8_t)~BT_FLAG_CONN) != 0;
}
// ⭐ NESSUN GIOCO LA USA PIU' COME GUARDIA SULL'INPUT (2026-08-26).
// Gyruss, Xevious e Vs. Super Xevious scrivevano
// `k = bt_is_connected() ? bt_get_buttons() : 0`, cioe' usavano «c'e' un pad
// BLE appaiato?» per rispondere a «l'input di cui dispongo e' valido?». Con la
// plancia sul mobile le due domande hanno risposte diverse, e senza pad quei
// giochi erano CIECHI anche ai tasti fisici. Referto dell'utente su Gyruss:
// «non funziona il COIN della plancia». Filtro tolto in tutti e tre, come era
// gia' stato fatto su Out Run.
// ⛔ Percio' un gioco NUOVO non deve rimetterlo: se serve sapere se c'e' un
// pad (per un avviso a schermo, non per l'input) questa e' la funzione giusta;
// per decidere se leggere i tasti, si leggono e basta.
// ⚠️ Il ramo `: true` col Bluetooth spento resta comunque corretto — «non sto
// aspettando nessun pad, quello che arriva e' l'input buono» — ed e' la
// risposta giusta anche per i chiamanti futuri.
bool    bt_is_connected(void) { return g_ble_attivo ? g_bt_connected : true; }

// Tasti X e Y: stanno nel byte `flags`, non nella maschera `buttons`, quindi
// non passano dal mascheramento della modalita' volume (che riguarda solo
// COIN/SU/GIU). Nessun gioco li usa per navigare i menu, quindi va bene cosi'.
bool    bt_btn_x(void)  { return (g_bt_flags & BT_FLAG_X)  != 0; }
bool    bt_btn_y(void)  { return (g_bt_flags & BT_FLAG_Y)  != 0; }
bool    bt_btn_l1(void) { return (g_bt_flags & BT_FLAG_L1) != 0; }
bool    bt_btn_r1(void) { return (g_bt_flags & BT_FLAG_R1) != 0; }
bool    bt_btn_r2(void) { return (g_bt_flags & BT_FLAG_R2) != 0; }
uint8_t bt_raw_flags(void) { return g_bt_flags; }

bool    bt_vol_mode(void) { return g_vol_mode; }
int     bt_vol_pct(void)  { return audio_pce_vol_pct(); }

// true una sola volta quando l'utente ha richiesto la cattura (COIN nella finestra foto + rilascio)
bool     bt_take_shot(void)     { if (g_shot_request) { g_shot_request = false; return true; } return false; }
// durata (ms) dell'hold COIN corrente (0 = non premuto) — per il bordo "pronto foto"
uint32_t bt_coin_hold_ms(void)  { return g_coin_ms; }

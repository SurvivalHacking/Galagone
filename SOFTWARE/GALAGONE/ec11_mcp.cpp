// ============================================================================
// CABINATONE — EC11 dietro MCP23017 (I2C). Vedi ec11_mcp.h per il contratto.
//
// ⭐ COSA SI PORTA DA SPINNERINO E COSA NO
// Il porting che GIRA su hardware e' `SPINNERINO/.../SOFTWARE/SPINNERINO/
// input.cpp`, dove l'EC11 sta su GPIO diretti e la quadratura si decodifica
// dentro una ISR agganciata a CHANGE su entrambe le fasi.
//   - SI PORTA, alla lettera: la TABELLA di quadratura (QDEC_TABLE) e la forma
//     dello stato `cur = (A<<1)|B`, `key = (prev<<2)|cur`.
//   - NON SI PUO' PORTARE: la ISR. Dietro un expander I2C le fasi non sono
//     GPIO del P4, e un bus I2C non si legge da un contesto di interrupt.
// E' l'unico punto in cui l'hardware di destinazione impone la differenza, ed
// e' per questo che al suo posto c'e' un task che campiona
// ([[feedback_porta_non_riprogettare]] punto 2: le differenze si fanno solo
// dove l'hardware le impone, e si motivano per iscritto).
//
// ⭐⭐ PERCHE' 2 ms DI PERIODO BASTANO, contato invece che sperato
// Un EC11 ha 20 scatti per giro e 4 transizioni per scatto = 80 transizioni per
// giro. Per superare le 500 transizioni al secondo che questo task campiona
// servirebbero piu' di 6 giri al secondo, che a mano non si fanno. Il campione
// che conta non e' il tempo fra due letture ma il tempo fra due TRANSIZIONI, e
// quello sta sopra i 2 ms in ogni uso reale.
// Costo: una transazione da 2 byte a 400 kHz sono ~100 us ogni 2 ms, cioe' il 5%
// di questo task e nulla per il bus (a regime l'ES8311 non lo tocca piu': lo
// scrive solo `es_w()` durante l'init).
// ============================================================================
#include "ec11_mcp.h"

#include <Arduino.h>
#include <string.h>
#include <Preferences.h>
#include "driver/i2c_master.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"

// ---------------------------------------------------------------- MCP23017
// Registri con IOCON.BANK = 0 (il valore dopo un power-on reset).
#define MCP_IODIRA   0x00
#define MCP_IODIRB   0x01
#define MCP_GPINTENA 0x04
#define MCP_GPINTENB 0x05
#define MCP_IOCON    0x0A
#define MCP_GPPUA    0x0C
#define MCP_GPPUB    0x0D
#define MCP_GPIOA    0x12
#define MCP_GPIOB    0x13      // ⭐ adiacente a GPIOA: con SEQOP=0 una lettura
                               //    da 2 byte a partire da 0x12 li prende
                               //    ENTRAMBI, in una transazione sola.

#define MCP_ADDR_MIN 0x20      // A2/A1/A0 tutti a GND (default del modulo)
#define MCP_ADDR_MAX 0x27      // ...fino a tutti alti

#define EC11_PERIODO_MS 2
#define EC11_I2C_HZ     400000 // nominale del MCP23017; l'ES8311 resta a 100k
                               // (nella API nuova la velocita' e' del DEVICE,
                               //  non del bus, quindi non si tocca l'audio)

// ⭐⭐ ANTIRIMBALZO del pannello: un cambiamento si accetta solo dopo
// PAN_STABILI letture CONSECUTIVE identiche, cioe' 3 x 2 ms = **6 ms**.
// Non e' un ornamento: i timer di combo di input_bt.cpp (COIN tenuto 2 s =
// volume, START tenuto 3 s = uscita al menu) si AZZERANO su un singolo
// campione "rilasciato", e con un pull-up debole da 100k su un filo lungo di
// mobile un glitch isolato basta a non farli maturare mai — e' esattamente il
// difetto gia' pagato su SPINNERINO ([[feedback_volmode_fire_debounce]]).
// 6 ms stanno sotto il quadro (16,7 ms), quindi in gioco non si sente.
// ⚠️ Limite dichiarato: il filtro e' sull'INTERA maschera, non per tasto. Due
// contatti che cambiano a meno di 6 ms l'uno dall'altro ritardano insieme di
// qualche millisecondo. A mano non succede; scritto per non farlo riscoprire.
#define PAN_STABILI  3

// ------------------------------------------------------------------- stato
static i2c_master_dev_handle_t mcp_dev = nullptr;
static uint8_t  mcp_addr  = 0;
static volatile int32_t ec11_cnt = 0;
static uint8_t  ab_prev   = 0;
static volatile uint8_t pan_b = 0;      // maschera PAN_* accettata (1 = premuto)
static volatile uint8_t pan_f = 0;      // byte `flags` accettato
static volatile uint8_t pan_fis = 0;    // pulsanti FISICI accettati, prima della mappa
// MAPPA DEI PULSANTI: 3 bit per pulsante fisico (campo i = funzione PAN_FZ_*
// del pulsante PAN_P_i). 0xFFFF = non ancora letta dalla NVS — non e' una mappa
// possibile, perche' i campi usano 15 bit.
// ⭐ Un `uint16_t` solo, non un array: il task la legge a ogni giro mentre il
// menu la cambia, e una scrittura da 16 bit allineata arriva tutta insieme. Con
// un array il task potrebbe vedere uno scambio a meta' (due pulsanti con la
// stessa funzione per 2 ms). E costa 2 byte di globali invece di 5.
static volatile uint16_t pan_mappa = 0xFFFF;
// AUTOFIRE e SU/GIU INVERTITI (bit PAN_OPZ_*). 0xFF = non ancora letta dalla
// NVS: non e' un valore possibile, le opzioni usano 4 bit.
static volatile uint8_t pan_opz = 0xFF;
// ⭐ 22/10/2026: l'AUTOFIRE vale SOLO IN GIOCO. Nei menu un pulsante a raffica
// tenuto si ripremeva da solo (FIRE tenuto apriva una voce e subito quella
// dopo). Parte spento; lo accende GALAGONE.ino quando setup() ha finito, cioe'
// quando un gioco e' partito: qui tutti i menu girano DENTRO setup() e da ogni
// gioco si esce con esp_restart(), che lo rispegne.
static volatile bool pan_af_in_gioco = false;
void pan_autofire_in_gioco(bool on) { pan_af_in_gioco = on; }

// ⭐ AUTOFIRE: AF_MEZZO giri del task acceso e AF_MEZZO spento. Il task gira
// ogni ~2 ms, quindi 17 giri = ~34 ms per meta' = ~15 colpi al secondo: due
// quadri premuto e due rilasciato, cioe' il minimo che un gioco che legge
// l'ingresso una volta per quadro vede SEMPRE come pressione + rilascio. Piu'
// veloce, un gioco a 60 Hz potrebbe campionare due volte la stessa meta' e
// perdere colpi a caso.
#define AF_MEZZO 17
// Quale opzione AUTOFIRE vale per ogni pulsante FISICO (COIN e START: nessuna).
static const uint8_t FIS_AF[PAN_NFIS] = { 0, 0, PAN_OPZ_AF_A, PAN_OPZ_AF_B, PAN_OPZ_AF_X };

// Cosa manda ogni funzione: un bit della maschera `buttons` oppure dei `flags`.
// ⚠️ Otto voci per sette funzioni: un campo da 3 bit puo' valere 7, e la mappa
// letta dalla NVS viene validata — ma un indice fuori tabella in un ciclo che
// gira 500 volte al secondo non si lascia alla validazione.
static const uint8_t FZ_BUT[8] = { PAN_COIN, PAN_START, PAN_FIRE, PAN_EXTRA, 0, 0, 0, 0 };
static const uint8_t FZ_FLG[8] = { 0, 0, 0, 0, PAN_FLAG_X, PAN_FLAG_Y,
                                   (uint8_t)(PAN_FLAG_X | PAN_FLAG_Y), 0 };
#define MAPPA_CAMPO(m, i)  (((m) >> (3 * (i))) & 7)
// Di fabbrica: ogni pulsante fa cio' che e' scritto sopra, e X manda X e Y.
#define MAPPA_FABBRICA ((uint16_t)((PAN_FZ_COIN  << (3 * PAN_P_COIN))  | \
                                   (PAN_FZ_START << (3 * PAN_P_START)) | \
                                   (PAN_FZ_A     << (3 * PAN_P_A))     | \
                                   (PAN_FZ_B     << (3 * PAN_P_B))     | \
                                   (PAN_FZ_XY    << (3 * PAN_P_X))))

// Tabella di quadratura, TRASCRITTA da SPINNERINO input.cpp:82
//   new = (A<<1)|B ; key = (prev<<2)|new ; +1 = orario, -1 = antiorario,
//   0 = nessun cambiamento oppure salto illegale (due fasi cambiate insieme:
//   un rimbalzo, che va IGNORATO e non contato).
static const int8_t QDEC_TABLE[16] = {
     0, -1, +1,  0,
    +1,  0,  0, -1,
    -1,  0,  0, +1,
     0, +1, -1,  0
};

// --------------------------------------------------------------- accesso I2C
static bool mcp_w(uint8_t reg, uint8_t val)
{
    const uint8_t buf[2] = { reg, val };
    return i2c_master_transmit(mcp_dev, buf, 2, 50) == ESP_OK;
}

// Lettura sequenziale: `n` byte a partire da `reg`, che l'MCP auto-incrementa.
static bool mcp_r(uint8_t reg, uint8_t *val, size_t n)
{
    return i2c_master_transmit_receive(mcp_dev, &reg, 1, val, n, 50) == ESP_OK;
}

// ------------------------------------------------------- decodifica pannello
// Trasforma i due registri GREZZI nella maschera del ponte C6, e la accetta
// solo quando e' stabile (vedi PAN_STABILI).
// ⭐ 17/10/2026: in DUE passi. Prima si leggono i pulsanti FISICI (e il
// joystick), e l'antirimbalzo si fa su QUELLI; poi la MAPPA DEI PULSANTI dice
// che funzione ha ognuno. Con la mappa di fabbrica l'esito e' identico bit per
// bit a quello di prima (stessi contatti, stessi bit, stesso antirimbalzo da
// 6 ms) — e' scritta apposta per esserlo.
static void pan_decodifica(uint8_t a, uint8_t b)
{
    // A riposo la linea e' ALTA (pull-up interno) e il contatto la porta a GND:
    // **premuto = 0**. Da qui in poi si ragiona in positivo.
    uint8_t dir = 0, fis = 0;
    if (!(b & 0x10)) dir |= PAN_UP;     // PB4
    if (!(b & 0x20)) dir |= PAN_DOWN;   // PB5
    if (!(b & 0x40)) dir |= PAN_LEFT;   // PB6
    if (!(b & 0x80)) dir |= PAN_RIGHT;  // PB7
    // ⛔ Il joystick NON passa dalla mappa: l'utente ha chiesto i pulsanti.
    // ⇅ 19/10/2026: SU/GIU INVERTITI. Si scambiano QUI, prima dell'antirimbalzo,
    // e non dopo: piu' sotto, finche' il campione non e' stabile, si tiene il
    // joystick gia' ACCETTATO (`pan_b & 0x0F`), che e' gia' scambiato — e
    // scambiarlo una seconda volta lo ribalterebbe di nuovo per 6 ms.
    // ⚠️ 0xFF = «non letta» vale come nessuna opzione (il task parte comunque
    // dopo la lettura, vedi `ec11_begin()`).
    uint8_t opz = (pan_opz & 0x80) ? 0 : pan_opz;
    // nei menu niente raffica (vedi pan_af_in_gioco); SU/GIU invertiti invece si'
    if (!pan_af_in_gioco) opz &= (uint8_t)~(PAN_OPZ_AF_A | PAN_OPZ_AF_B | PAN_OPZ_AF_X);
    if (opz & PAN_OPZ_INV_SG) {
        const uint8_t sg = dir & (PAN_UP | PAN_DOWN);
        if (sg == PAN_UP || sg == PAN_DOWN) dir ^= (PAN_UP | PAN_DOWN);
    }
    if (!(b & 0x04)) fis |= 1u << PAN_P_COIN;    // PB2
    if (!(b & 0x08)) fis |= 1u << PAN_P_START;   // PB3
    if (!(a & 0x80)) fis |= 1u << PAN_P_A;       // PA7 = pulsante A
    if (!(a & 0x20)) fis |= 1u << PAN_P_B;       // PA5 = pulsante B  (⇄ scambiato con X)
    if (!(a & 0x40)) fis |= 1u << PAN_P_X;       // PA6 = pulsante X
    // PA6 = il TERZO tasto di gioco del mobile, e DI FABBRICA manda **X e Y
    // insieme** (funzione PAN_FZ_XY della mappa).
    // ⇄ 2026-08-26: X e B sono stati SCAMBIATI su richiesta dell'utente — il
    // terzo tasto e' passato da PA5 a PA6 e il secondo da PA6 a PA5. Sono due
    // sole righe qui dentro: il resto del firmware non sa nemmeno quale piedino
    // sia, perche' oltre questa funzione esistono solo i bit del ponte.
    // ⛔⛔ Non e' una scorciatoia: il pad ha QUATTRO tasti di gioco e la
    // plancia ne ha TRE, e ogni gioco ha scelto per il suo terzo tasto un flag
    // diverso, senza una regola:
    //     neogeo.cpp:1662  C = granata      -> **Y**   (X e' la D, che Metal
    //                                                   Slug non usa)
    //     outrun.cpp:1400  cambio marcia    -> **Y**
    //     shinobi.cpp:1512 ninjutsu         -> **X**
    //     goldnaxe.cpp:1937 magia           -> X **oppure** Y (gia' cosi')
    // Mandarne uno solo lascerebbe fuori meta' dei giochi: era il difetto
    // riportato («in Metal Slug non funziona la granata», 2026-08-26), e con
    // il solo X sarebbe toccato anche a Out Run.
    // ⭐ E non si perde niente che non fosse gia' perso: un gioco che vuole
    // QUATTRO tasti distinti non e' comunque raggiungibile da una plancia che
    // ne ha tre, qualunque bit si scelga.
    // ⚠️ PREZZO DICHIARATO: in un gioco che usasse X e Y per due azioni
    // DIVERSE, questo tasto le farebbe **tutte e due**. Oggi non ne esiste
    // nessuno (verificato sui quattro file qui sopra, gli unici che leggono X o
    // Y). Il primo candidato sarebbe un NeoGeo che usi davvero la D — Metal
    // Slug no, ma altri set si': la' il terzo tasto premerebbe C e D insieme
    // ([[feedback_tasto_esiste_ma_non_arriva]] corollario 1, visto da rovescio:
    // li' due tasti fisici in un bit, qui un tasto fisico in due bit).
    // ⭐ Con la MAPPA DEI PULSANTI l'utente puo' dargli anche X da solo o Y da
    // solo: e' la scelta giusta per chi gioca soprattutto a uno dei quattro.

    static uint8_t cand_d = 0, cand_p = 0, stabili = 0;
    if (dir == cand_d && fis == cand_p) {
        if (stabili < PAN_STABILI) stabili++;
    } else {
        cand_d = dir; cand_p = fis; stabili = 1;
    }
    // ⭐ Lo stato di partenza (niente premuto) e' anche il valore iniziale delle
    // variabili: nessuna inizializzazione speciale, e nei primi 6 ms il
    // pannello dice «nulla premuto», che e' la cosa giusta da dire.
    // Finche' non e' stabile si tiene il joystick ACCETTATO prima, che sta nei
    // quattro bit bassi di `pan_b` (PAN_LEFT..PAN_DOWN = 0x0F).
    const uint8_t d = (stabili >= PAN_STABILI) ? cand_d : (uint8_t)(pan_b & 0x0F);
    if (stabili >= PAN_STABILI) pan_fis = cand_p;

    // ⭐⭐ La mappa si applica a OGNI giro, non solo quando cambia un contatto:
    // cosi' una funzione cambiata dal menu arriva entro 2 ms anche col pulsante
    // gia' premuto, e non serve nessun «ricalcola» chiamato da fuori.
    const uint16_t m = pan_mappa;
    const uint8_t  p = pan_fis;
    // ⭐ AUTOFIRE: UN contatore per tutti e tre i pulsanti, che riparte da zero
    // quando nessuno di loro e' tenuto — cosi' il primo colpo parte nell'istante
    // della pressione, non al prossimo giro della raffica. Con due pulsanti a
    // raffica tenuti insieme sparano in fase, ed e' innocuo.
    static uint8_t af_giri = 0;
    const bool af_acceso = af_giri < AF_MEZZO;
    bool af_tenuto = false;
    uint8_t nb = d, nf = 0;
    for (int i = 0; i < PAN_NFIS; i++) {
        if (!(p & (1u << i))) continue;
        const int f = MAPPA_CAMPO(m, i);
        // ⛔ Solo le funzioni di GIOCO pulsano (il perche' sta in ec11_mcp.h)
        if ((opz & FIS_AF[i]) && f >= PAN_FZ_A) {
            af_tenuto = true;
            if (!af_acceso) continue;
        }
        nb |= FZ_BUT[f];
        nf |= FZ_FLG[f];
    }
    af_giri = af_tenuto ? (uint8_t)((af_giri + 1) % (2 * AF_MEZZO)) : 0;
    pan_b = nb;
    pan_f = nf;
}

// ------------------------------------------------------------------- task
static void ec11_task(void *arg)
{
    (void)arg;
    for (;;) {
        uint8_t ab[2];
        if (mcp_r(MCP_GPIOA, ab, 2)) {          // ab[0] = GPIOA, ab[1] = GPIOB
            const uint8_t b = ab[1];
            // PB0 = fase A, PB1 = fase B. Comune a GND + pull-up interni:
            // a riposo si legge 1, a contatto chiuso 0. Il VERSO non dipende da
            // questa polarita' (una quadratura invertita in entrambe le fasi da'
            // la stessa sequenza), quindi qui non c'e' niente da tarare.
            const uint8_t cur = (uint8_t)(((b & 0x01) << 1) | ((b >> 1) & 0x01));
            const uint8_t key = (uint8_t)((ab_prev << 2) | cur);
            const int8_t  d   = QDEC_TABLE[key & 0x0F];
            ab_prev = cur;
            if (d) ec11_cnt += d;

            // ⚠️ L'encoder NON passa dall'antirimbalzo: la sua tabella di
            // quadratura scarta gia' i salti illegali, ed e' quella la forma
            // provata sul cabinato. Il filtro riguarda solo i contatti nuovi.
            pan_decodifica(ab[0], b);
        }
        vTaskDelay(pdMS_TO_TICKS(EC11_PERIODO_MS));
    }
}

// ------------------------------------------------------- SENSIBILITA' (NVS)
// ⭐ Si legge UNA volta e si tiene in memoria: `ec11_passo16()` la chiama dal
// percorso caldo (una volta per quadro), e aprire la NVS li' dentro sarebbe la
// stessa svista gia' pagata coi menu ([[feedback_no_costly_calls_in_render]]).
static int sens_liv = -1;                    // -1 = non ancora letta

int ec11_sens_livello(void)
{
    if (sens_liv < 0) {
        sens_liv = EC11_SENS_DEFAULT;
        Preferences p;
        if (p.begin("ec11", true)) {         // sola lettura
            sens_liv = p.getInt("sens", EC11_SENS_DEFAULT);
            p.end();
        }
        if (sens_liv < EC11_SENS_MIN || sens_liv > EC11_SENS_MAX)
            sens_liv = EC11_SENS_DEFAULT;    // NVS vuota o valore fuori scala
    }
    return sens_liv;
}

void ec11_sens_imposta(int livello)
{
    if (livello < EC11_SENS_MIN) livello = EC11_SENS_MIN;
    if (livello > EC11_SENS_MAX) livello = EC11_SENS_MAX;
    sens_liv = livello;
    Preferences p;
    if (p.begin("ec11", false)) { p.putInt("sens", livello); p.end(); }
}

int ec11_passo16(int base16)
{
    // Stessa formula di `ec11_apply_sensitivity()` (SPINNERINO input.cpp:57):
    // cambia solo l'UNITA' in cui e' espressa la base — sedicesimi invece che
    // unita' intere. Il perche' sta in `ec11_mcp.h`, sopra EC11_BASE16.
    int v = (base16 * ec11_sens_livello()) / 5;
    return v < 1 ? 1 : v;
}
// ⭐ Il clamp a 1 resta, ma ora e' solo una rete: con base16 = 32 il livello
// piu' basso vale gia' 6 sedicesimi. Prima invece scattava davvero (livello 1
// dava zero), ed era l'unica cosa che impediva a una manopola di girare senza
// muovere niente.
// ✅ I dieci livelli danno ora DIECI passi distinti — 6, 12, 19, 25, 32, 38,
// 44, 51, 57, 64 — cioe' 1,5 .. 16,0 unita' per scatto. Il limite dichiarato
// della versione intera («5 e 6 coincidono, come 1 e 2») non c'e' piu'.

// ------------------------------------------------ MAPPA DEI PULSANTI (NVS)
// Il contratto sta in ec11_mcp.h. Qui le tre regole che lo tengono in piedi:
// ogni campo e' una funzione esistente, nessuna funzione sta su due pulsanti,
// e COIN, START e A ci sono sempre.
static bool mappa_valida(uint16_t m)
{
    if (m & 0x8000) return false;                // 0xFFFF = «non letta»
    uint8_t viste = 0;
    for (int i = 0; i < PAN_NFIS; i++) {
        const int f = MAPPA_CAMPO(m, i);
        if (f >= PAN_NFZ || (viste & (1u << f))) return false;
        viste |= (uint8_t)(1u << f);
    }
    const uint8_t serve = (1u << PAN_FZ_COIN) | (1u << PAN_FZ_START) | (1u << PAN_FZ_A);
    return (viste & serve) == serve;
}

// ⭐ Si legge UNA volta, come la sensibilita': il task la usa 500 volte al
// secondo e la NVS non si apre in quel giro ([[feedback_no_costly_calls_in_render]]).
// ⛔ Una mappa che non passa il controllo (NVS vuota, o un valore rovinato)
// diventa quella di FABBRICA: meglio i pulsanti di sempre che un COIN sparito.
static uint16_t mappa_get(void)
{
    if (pan_mappa == 0xFFFF) {
        uint16_t m = MAPPA_FABBRICA;
        Preferences p;
        if (p.begin("cabinatone", true)) {       // sola lettura
            m = p.getUShort("pmappa", MAPPA_FABBRICA);
            p.end();
        }
        pan_mappa = mappa_valida(m) ? m : MAPPA_FABBRICA;
    }
    return pan_mappa;
}

static void mappa_salva(uint16_t m)
{
    if (!mappa_valida(m) || m == mappa_get()) return;
    pan_mappa = m;                               // il task la vede al giro dopo
    Preferences p;
    if (p.begin("cabinatone", false)) { p.putUShort("pmappa", m); p.end(); }
}

int pan_mappa_funz(int fis)
{
    if (fis < 0 || fis >= PAN_NFIS) return PAN_FZ_COIN;
    return MAPPA_CAMPO(mappa_get(), fis);
}

void pan_mappa_cambia(int fis, int verso)
{
    if (fis < 0 || fis >= PAN_NFIS || verso == 0) return;
    uint16_t m = mappa_get();
    const int cur = MAPPA_CAMPO(m, fis);
    const bool indispensabile = (cur == PAN_FZ_COIN || cur == PAN_FZ_START ||
                                 cur == PAN_FZ_A);
    int f = cur;
    // Al massimo sei passi: uno per ogni ALTRA funzione. Ce n'e' sempre almeno
    // una accettabile — quella di un altro pulsante, con cui scambiarsi.
    for (int giro = 0; giro < PAN_NFZ - 1; giro++) {
        f = (f + (verso > 0 ? 1 : PAN_NFZ - 1)) % PAN_NFZ;
        int altro = -1;
        for (int q = 0; q < PAN_NFIS; q++)
            if (q != fis && MAPPA_CAMPO(m, q) == f) altro = q;
        if (altro >= 0) {
            // ⭐ SCAMBIO: l'altro pulsante prende la funzione di questo. E' cio'
            // che tiene ogni funzione su un pulsante solo.
            m &= (uint16_t)~((7u << (3 * altro)) | (7u << (3 * fis)));
            m |= (uint16_t)((cur << (3 * altro)) | (f << (3 * fis)));
            break;
        }
        // Funzione LIBERA: la si prende, ma solo se quella che si lascia non e'
        // indispensabile — altrimenti resterebbe senza pulsante. In quel caso
        // si salta avanti finche' non si trova un pulsante con cui scambiarsi.
        if (!indispensabile) {
            m &= (uint16_t)~(7u << (3 * fis));
            m |= (uint16_t)(f << (3 * fis));
            break;
        }
    }
    mappa_salva(m);
}

// ------------------------------------- AUTOFIRE e SU/GIU INVERTITI (NVS)
// Stessa forma della mappa: si legge UNA volta, prima che parta il task.
uint8_t pan_opzioni(void)
{
    if (pan_opz == 0xFF) {
        uint8_t o = 0;
        Preferences p;
        if (p.begin("cabinatone", true)) {       // sola lettura
            o = p.getUChar("popz", 0);
            p.end();
        }
        pan_opz = (uint8_t)(o & PAN_OPZ_TUTTE);  // un valore rovinato non accende bit inesistenti
    }
    return pan_opz;
}

void pan_opzioni_imposta(uint8_t opz)
{
    opz &= PAN_OPZ_TUTTE;
    if (opz == pan_opzioni()) return;
    pan_opz = opz;                               // il task la vede al giro dopo
    Preferences p;
    if (p.begin("cabinatone", false)) { p.putUChar("popz", opz); p.end(); }
}

// ⭐ Calcolata al momento da pulsanti fisici + mappa, invece di tenere un terzo
// byte aggiornato dal task: zero globali in piu'
// ([[feedback_pce_lento_globali_soglia_vram]]).
uint8_t pan_flags_tenuti(void)
{
    const uint16_t m = pan_mappa;
    if (m & 0x8000) return pan_f;                // mappa non ancora letta
    const uint8_t p = pan_fis;
    uint8_t nf = 0;
    for (int i = 0; i < PAN_NFIS; i++)
        if (p & (1u << i)) nf |= FZ_FLG[MAPPA_CAMPO(m, i)];
    return nf;
}

// ⭐ RIPRISTINA ORIGINALI rimette TUTTO come di fabbrica: mappa e opzioni.
void pan_mappa_ripristina(void) { mappa_salva(MAPPA_FABBRICA); pan_opzioni_imposta(0); }
bool pan_mappa_di_fabbrica(void) { return mappa_get() == MAPPA_FABBRICA; }

const char *pan_fis_nome(int fis)
{
    static const char *const N[PAN_NFIS] = { "COIN", "START", "A", "B", "X" };
    return (fis >= 0 && fis < PAN_NFIS) ? N[fis] : "?";
}

const char *pan_funz_nome(int f)
{
    static const char *const N[PAN_NFZ] = { "COIN", "START", "A", "B", "X", "Y", "X+Y" };
    return (f >= 0 && f < PAN_NFZ) ? N[f] : "?";
}

// ------------------------------------------------------------------- API
uint8_t ec11_indirizzo(void) { return mcp_addr; }
int32_t ec11_conteggio(void) { return ec11_cnt; }
uint8_t pan_buttons(void)    { return pan_b; }
uint8_t pan_flags(void)      { return pan_f; }
uint8_t pan_fisici(void)     { return pan_fis; }

bool ec11_begin(void)
{
    if (mcp_dev) return true;                    // gia' avviato

    // ⛔ SI PRENDE il bus se c'e' gia' (nei giochi lo apre `audio_pce_begin()`),
    // e lo si APRE solo se non c'e' — cioe' nei MENU, dove l'audio non parte
    // mai e senza questo ramo il joystick del mobile non funzionerebbe proprio
    // dove serve per scegliere il gioco. Il secondo che arriva PRENDE: vale in
    // tutti e due i sensi, ed e' per questo che lo stesso ramo sta anche in
    // `audio_pce_begin()`. Vedi il blocco in cima a ec11_mcp.h.
    i2c_master_bus_handle_t bus = nullptr;
    if (i2c_master_get_bus_handle((i2c_port_num_t)I2C_NUM_0, &bus) != ESP_OK || !bus) {
        i2c_master_bus_config_t bus_cfg = {};
        bus_cfg.i2c_port          = I2C_NUM_0;
        bus_cfg.sda_io_num        = (gpio_num_t)I2C_SDA;
        bus_cfg.scl_io_num        = (gpio_num_t)I2C_SCL;
        bus_cfg.clk_source        = I2C_CLK_SRC_DEFAULT;
        bus_cfg.glitch_ignore_cnt = 7;
        // ⚠️ Stessi identici parametri di audio_pce.cpp: se un giorno divergono,
        // il pannello e il codec si troverebbero su un bus configurato in modo
        // diverso a seconda di CHI e' partito per primo — cioe' a seconda che si
        // entri nel gioco dal menu o rientrandoci. Un difetto che dipende dal
        // percorso e' il peggiore da riprodurre.
        if (i2c_new_master_bus(&bus_cfg, &bus) != ESP_OK || !bus) return false;
    }

    // ⭐ L'indirizzo si CERCA invece di chiederlo: i ponticelli A0/A1/A2 del
    // modulo non sono leggibili dal firmware, e una scansione di otto indirizzi
    // costa qualche millisecondo una volta sola.
    i2c_device_config_t dev_cfg = {};
    dev_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    dev_cfg.scl_speed_hz    = EC11_I2C_HZ;

    for (uint8_t a = MCP_ADDR_MIN; a <= MCP_ADDR_MAX; a++) {
        if (i2c_master_probe(bus, a, 50) != ESP_OK) continue;
        dev_cfg.device_address = a;
        if (i2c_master_bus_add_device(bus, &dev_cfg, &mcp_dev) != ESP_OK) {
            mcp_dev = nullptr;
            continue;
        }
        mcp_addr = a;
        break;
    }
    if (!mcp_dev) return false;

    // ⭐⭐ PRIMA SCRITTURA: 0x05 <- 0x00, ed e' giusta in TUTTI E DUE i casi.
    // Su questa console si esce da ogni gioco con `esp_restart()`, che NON
    // toglie la corrente all'expander ([[feedback_reset_software_non_spegne_la_sd]]
    // vale per ogni periferica con uno stato proprio): l'MCP23017 si ritrova
    // configurato come l'aveva lasciato, e non si puo' dare per buono che
    // IOCON.BANK sia ancora 0.
    //   - se BANK = 1, l'indirizzo 0x05 E' IOCON: scriverci 0 riporta BANK a 0;
    //   - se BANK = 0, l'indirizzo 0x05 e' GPINTENB: scriverci 0 spegne
    //     l'interrupt-on-change della porta B, che e' comunque cio' che
    //     vogliamo (INTA/INTB non sono cablati).
    // Una scrittura sola, nessun ramo, nessuna ipotesi sullo stato di partenza.
    if (!mcp_w(MCP_GPINTENB, 0x00)) { mcp_dev = nullptr; mcp_addr = 0; return false; }
    mcp_w(MCP_IOCON,  0x00);        // ora BANK e' certamente 0: conferma
                                    // ⭐ e con BANK=0 e' anche SEQOP=0, cioe'
                                    // l'auto-incremento su cui si regge la
                                    // lettura in un colpo di GPIOA+GPIOB.
    mcp_w(MCP_GPINTENA, 0x00);      // niente interrupt-on-change nemmeno su A
    mcp_w(MCP_IODIRB, 0xFF);        // porta B tutta INGRESSI
    mcp_w(MCP_GPPUB,  0xFF);        // pull-up interni (100k) su tutta la porta B
    mcp_w(MCP_IODIRA, 0xFF);        // porta A tutta INGRESSI
    mcp_w(MCP_GPPUA,  0xFF);        // ⭐ pull-up su TUTTA la porta, non solo sui
                                    // tre piedini usati: un ingresso non usato e
                                    // senza pull-up FLOTTA e raccoglie rumore
                                    // ([[feedback_pin_da_uscita_a_ingresso]]).

    // Stato iniziale delle fasi: senza, il primo campione produrrebbe una
    // transizione finta e la racchetta partirebbe con uno scatto.
    uint8_t ab[2] = { 0xFF, 0xFF };
    if (!mcp_r(MCP_GPIOA, ab, 2)) { mcp_dev = nullptr; mcp_addr = 0; return false; }
    ab_prev = (uint8_t)(((ab[1] & 0x01) << 1) | ((ab[1] >> 1) & 0x01));
    ec11_cnt = 0;

    // ⛔ La MAPPA DEI PULSANTI va letta PRIMA che parta il task: finche' vale
    // 0xFFFF («non letta») ogni campo varrebbe 7, cioe' nessuna funzione, e i
    // primi giri darebbero i cinque pulsanti MORTI.
    mappa_get();
    pan_opzioni();                  // idem per autofire e SU/GIU invertiti

    // ⚠️ L'esito della create si CONTROLLA ([[feedback_stack_task_prenotato_per_primo]]):
    // una create fallita in silenzio si presenterebbe come «la manopola non
    // funziona» e accuserebbe il cablaggio.
    if (xTaskCreatePinnedToCore(ec11_task, "ec11", 3072, nullptr, 4, nullptr, 0) != pdPASS) {
        mcp_dev = nullptr;
        mcp_addr = 0;
        return false;
    }
    return true;
}

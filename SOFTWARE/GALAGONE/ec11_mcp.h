#pragma once
// ============================================================================
// CABINATONE — PANNELLO DEL MOBILE dietro un MCP23017 su I2C
//
//   PORTA B                    PORTA A
//     PB0  EC11 fase A           PA5  pulsante B   ⇄ scambiati il 2026-08-26
//     PB1  EC11 fase B           PA6  pulsante X   ⇄ su richiesta dell'utente
//     PB2  COIN                  PA7  pulsante A
//     PB3  START                 (le FUNZIONI dei cinque pulsanti si possono
//                                 cambiare dal menu: vedi MAPPA DEI PULSANTI)
//     PB4  JOY SU              Tutti i contatti hanno il COMUNE a GND e i
//     PB5  JOY GIU'            pull-up interni dell'MCP accesi: a riposo si
//     PB6  JOY SINISTRA        legge 1, a contatto chiuso 0.
//     PB7  JOY DESTRA          MCP23017 su I2C_NUM_0 (SDA=7 / SCL=8).
//
// ⭐ UNA SOLA LETTURA per tutto il pannello: con IOCON.BANK=0 e SEQOP=0 il
// puntatore dei registri si auto-incrementa, quindi una transazione da 2 byte
// a partire da GPIOA (0x12) restituisce **GPIOA e GPIOB insieme**. L'encoder e
// i nove contatti costano quanto costava il solo encoder: ~100 us ogni 2 ms.
//
// ⛔⛔ UN BUS, UN PROPRIETARIO — ma il proprietario non e' per forza l'audio.
// Nei MENU l'audio non parte mai, e senza bus il joystick del mobile non
// funzionerebbe proprio dove serve per scegliere il gioco. Percio' la regola
// qui e' simmetrica e vale nei due sensi: **si PRENDE il bus se esiste
// (`i2c_master_get_bus_handle`), lo si apre solo se non esiste**. Lo stesso
// ramo e' stato aggiunto in `audio_pce_begin()`, che prima apriva e basta:
// senza, il gioco lanciato dal menu (stesso boot, nessun riavvio in mezzo)
// avrebbe trovato il bus gia' aperto, la sua `i2c_new_master_bus()` sarebbe
// tornata ESP_ERR_INVALID_STATE e l'ES8311 sarebbe finito su un handle non
// inizializzato -> **audio muto in TUTTI i giochi**
// ([[feedback_bus_condiviso_un_solo_proprietario]]).
//
// ⚠️ Se l'MCP23017 non risponde su nessuno degli otto indirizzi, `ec11_begin()`
// torna false e non parte nessun task: si resta col solo gamepad. E' dichiarato,
// non un caso dimenticato.
// ============================================================================
#include <stdint.h>
#include <stdbool.h>

// Prende (o apre) il bus, cerca l'MCP23017 fra 0x20 e 0x27, configura le due
// porte e avvia il task di polling. true = pannello attivo.
// ⭐ E' idempotente e la chiama `bt_input_begin()`, che TUTTI i giochi e TUTTI
// i menu chiamano gia': cosi' joystick e pulsanti ci sono ovunque senza toccare
// un solo file di gioco. Chiamarla ancora (arkanoid lo fa) non costa nulla.
bool ec11_begin(void);

// Indirizzo I2C sul quale l'expander ha risposto (0 = nessuno trovato).
// Serve alla spia a schermo: senza, «la manopola non fa niente» non distingue
// un cablaggio sbagliato da un indirizzo diverso da un difetto del codice.
uint8_t ec11_indirizzo(void);

// --------------------------------------------------------- SENSIBILITA'
// Livello 1..10, **5 = neutro** (il passo resta quello di fabbrica). E' la
// stessa scala del menu IMPOSTAZIONI di SPINNERINO PLUS
// (`machineBase::ec11SensLevel`), portata con la sua formula.
// Persistita in NVS, namespace **"ec11"** — separato da "schermo" e
// "cabinatone" (il volume), cosi' non puo' disturbare cio' che gia' funziona.
#define EC11_SENS_MIN     1
#define EC11_SENS_MAX     10
#define EC11_SENS_DEFAULT 5

int  ec11_sens_livello(void);        // 1..10, letto da NVS al primo uso
void ec11_sens_imposta(int livello); // fissa e SALVA (si applica al gioco dopo)

// Passo effettivo, in SEDICESIMI di unita' di paddle per transizione.
//   passo16 = EC11_BASE16 * livello / 5      (5 = neutro)
//
// ⭐⭐⭐ PERCHE' IN SEDICESIMI, e non un intero come prima (2026-08-26).
// Richiesta dell'utente: *«il 3 deve essere il 5»* — cioe' portare al centro
// della scala il comportamento che prima si otteneva al livello 3, che e'
// quello che gli va bene. Ricentrare tenendo il passo INTERO era impossibile:
// il passo utile vale 2 unita', e attorno al 2 gli interi disponibili sono
// 1, 2 e 3. Il conto, fatto prima di scrivere il codice:
//   ricentrata a passo intero -> 1,1,1,1,2,2,2,3,3,4 = **4 valori su 10**
//   ricentrata in sedicesimi  -> 6,12,19,25,32,38,44,51,57,64 = **10 su 10**
// Con la prima, sei livelli su dieci non avrebbero fatto niente — cioe' avrei
// PEGGIORATO il difetto che il menu gia' dichiara («da 5 a 6 lo slider si
// muove e la racchetta no»). Quando ritoccare la costante non basta, si cambia
// l'UNITA' ([[feedback_adattare_il_ritmo_non_le_costanti]]).
//
// ⛔⛔ LA BASE STA QUI, IN UN POSTO SOLO, e non e' un dettaglio di stile: la
// usano DUE parti — il gioco, che muove la racchetta, e il menu IMPOSTAZIONI,
// che scrive il passo effettivo. Prima erano due letterali `4` uguali in due
// file diversi: cambiarne uno solo non da' nessun errore e fa mentire il menu
// ([[feedback_costante_del_primo_caso]], corollario Raiden — una grandezza
// espressa due volte va cambiata insieme, o non va espressa due volte).
//
// EC11_BASE16 = 32 non e' scelto a occhio: e' il valore che mette al livello 5
// le **8 unita' per scatto** che prima si ottenevano al livello 3 — quello che
// l'utente ha scelto provando il cabinato (32/16 = 2 unita' per transizione x 4
// transizioni per scatto). La scala che ne esce e' 1,5 .. 16,0 u/scatto: il
// massimo di oggi e' il NEUTRO di prima, ed e' esattamente cio' che dice la
// formula `x * livello / 5`. Chi rivuole la corsa di prima mette il livello 10.
#define EC11_BASE16 32
//
// ⛔ CHI LA USA DEVE ACCUMULARE IL RESTO: `delta * passo16 / 16` da solo
// perderebbe la frazione, e ai livelli bassi uno scatto singolo muoverebbe di
// ZERO. Vedi `ark_paddle_aggiorna()`, che tiene `ec11_resto16` fra un quadro e
// l'altro. E' lo stesso motivo per cui la versione intera aveva il clamp a 1.
int  ec11_passo16(int base16);

// Conteggio MONOTONO degli step di quadratura (4 per scatto dell'EC11), con
// segno. Solo il task di polling lo scrive.
// ⭐ E' un contatore che cresce, non un delta da azzerare: chi consuma tiene la
// propria copia e fa la differenza. Cosi' non serve nessuna sezione critica fra
// il task che campiona e il gioco che legge, e non si perde uno scatto nella
// finestra fra la lettura e l'azzeramento.
int32_t ec11_conteggio(void);

// ------------------------------------------------- PANNELLO (joystick + tasti)
// ⛔⛔ Questi bit DEVONO essere gli stessi del pacchetto del bridge C6, perche'
// il pannello viene messo in OR nella stessa maschera che leggono i giochi
// (`bt_get_buttons()`): un bit diverso qui significherebbe un tasto che nel
// gioco ne muove un altro. Non sono una convenzione nuova: sono la convenzione
// del ponte, ripetuta. La coincidenza e' verificata a COMPILAZIONE dagli
// `static_assert` in cima a input_bt.cpp — cosi' se un giorno il ponte cambia
// un bit, il compilatore lo dice invece di lasciarlo scoprire giocando
// ([[feedback_costante_del_primo_caso]]).
#define PAN_LEFT   0x01
#define PAN_RIGHT  0x02
#define PAN_UP     0x04
#define PAN_DOWN   0x08
#define PAN_FIRE   0x10     // pulsante A  (PA7) — 1o tasto di gioco
                            // ⚠️ L'unico posto che conosce i PIEDINI e'
                            // `pan_decodifica()`: qui e in tutto il resto del
                            // firmware esistono solo i bit del ponte. Per
                            // scambiare due tasti si toccano due righe la'.
#define PAN_START  0x20
#define PAN_COIN   0x40
#define PAN_EXTRA  0x80     // pulsante B  (PA5) — 2o tasto di gioco
// ⭐ Il TERZO tasto (PA6) manda X **e** Y: sono i due bit che i giochi usano —
// senza una regola comune fra loro — per il proprio terzo pulsante. Il perche',
// gioco per gioco, sta accanto al codice in `pan_decodifica()`.
#define PAN_FLAG_Y 0x01     // pulsante X (PA6) — stesso bit di BT_FLAG_Y
#define PAN_FLAG_X 0x04     // pulsante X (PA6) — stesso bit di BT_FLAG_X

// Stato DEBOUNCED del pannello, in POSITIVO (bit a 1 = premuto).
// Le scrive solo il task di polling; chi legge prende una fotografia coerente
// perche' sono due byte singoli, non una struttura.
// ⭐ Sono GIA' passati dalla MAPPA DEI PULSANTI (sotto): dicono la FUNZIONE
// (COIN, START, A...), non quale pulsante fisico e' stato premuto.
uint8_t pan_buttons(void);   // maschera PAN_* (stessa forma di bt_get_buttons)
uint8_t pan_flags(void);     // byte `flags`: PAN_FLAG_X | PAN_FLAG_Y

// ------------------------------------------ MAPPA DEI PULSANTI (17/10/2026)
// Voce MAPPA PULSANTI del menu IMPOSTAZIONI: ognuno dei cinque pulsanti FISICI
// della plancia si puo' assegnare a una FUNZIONE fra COIN, START, A, B, X, Y e
// X+Y. ⛔ SOLO LA PLANCIA, MAI IL GAMEPAD BLE (scelta dell'utente, la stessa
// dello scambio X/B del 26/08): la mappa si applica dentro `pan_decodifica()`,
// che e' l'unico punto del firmware che conosce i piedini — oltre quella
// funzione esistono solo i bit del ponte, e il percorso del pad non la vede.
// ⭐ X+Y esiste perche' e' cio' che il tasto X della plancia manda DI FABBRICA
// (il perche', gioco per gioco, sta in `pan_decodifica()`): la mappa di
// fabbrica deve dare un firmware IDENTICO a quello di prima.
// ⛔⛔ COIN, START e A non possono SPARIRE dalla plancia, si possono solo
// scambiare di posto: senza START non si esce dai giochi ne' dai menu, senza A
// non si apre una voce, senza COIN non si mette il credito. Col Bluetooth
// spento (menu IMPOSTAZIONI) la plancia e' l'unico ingresso, e una mappa che
// li togliesse chiuderebbe l'utente fuori dal menu che serve a rimediare.
// Salvata in NVS, namespace "cabinatone" (quello del volume e del BLE),
// chiave "pmappa": 3 bit per pulsante, 15 bit in tutto.
#define PAN_NFIS      5      // pulsanti fisici: indici PAN_P_*
#define PAN_P_COIN    0      // PB2
#define PAN_P_START   1      // PB3
#define PAN_P_A       2      // PA7
#define PAN_P_B       3      // PA5
#define PAN_P_X       4      // PA6
#define PAN_NFZ       7      // funzioni: indici PAN_FZ_*
#define PAN_FZ_COIN   0
#define PAN_FZ_START  1
#define PAN_FZ_A      2      // = FIRE, 1o tasto di gioco
#define PAN_FZ_B      3      // = EXTRA, 2o tasto di gioco
#define PAN_FZ_X      4
#define PAN_FZ_Y      5
#define PAN_FZ_XY     6      // X e Y insieme: la funzione di fabbrica del tasto X

// Pulsanti FISICI premuti, PRIMA della mappa: bit i = pulsante PAN_P_i.
// Serve alla schermata della mappa, che accende la riga del pulsante premuto.
uint8_t     pan_fisici(void);
int         pan_mappa_funz(int fis);              // funzione (PAN_FZ_*) del pulsante
// SX/DX sulla riga di un pulsante: passa alla funzione dopo (verso +1) o prima
// (-1). Se quella funzione e' gia' di un altro pulsante, i due si SCAMBIANO;
// COIN, START e A non vengono mai lasciati senza pulsante. Salva subito in NVS.
void        pan_mappa_cambia(int fis, int verso);
void        pan_mappa_ripristina(void);           // torna alla mappa di fabbrica
bool        pan_mappa_di_fabbrica(void);
const char *pan_fis_nome(int fis);                // "COIN" "START" "A" "B" "X"
const char *pan_funz_nome(int f);                 // ... "X" "Y" "X+Y"

// ------------------------------- AUTOFIRE e SU/GIU INVERTITI (19/10/2026)
// Altre quattro righe della schermata MAPPA PULSANTI, stessa regola: ⛔ SOLO LA
// PLANCIA, il gamepad BLE non cambia. SU/GIU vale OVUNQUE (giochi e menu);
// l'AUTOFIRE dal 22/10/2026 SOLO IN GIOCO: il punto che dice «ora si gioca» e'
// la fine di setup() (vedi pan_autofire_in_gioco qui sotto).
// - AUTOFIRE sui pulsanti FISICI A, B, X: tenuto premuto, il pulsante manda la
//   sua funzione a raffica (~15 colpi/s, il primo subito). ⛔ Solo se la sua
//   funzione e' un tasto di GIOCO (A B X Y X+Y): un pulsante a cui la mappa ha
//   dato COIN o START non pulsa mai, o «START tenuto 3 s» e «COIN tenuto 2 s»
//   (uscita e volume) non maturerebbero piu'.
// - SU/GIU INVERTITI: il joystick della plancia manda GIU quando lo si spinge in
//   su e viceversa. SX/DX non cambiano.
// Salvate in NVS, namespace "cabinatone", chiave "popz" (un byte). RIPRISTINA
// ORIGINALI le spegne insieme alla mappa.
#define PAN_OPZ_AF_A    0x01
#define PAN_OPZ_AF_B    0x02
#define PAN_OPZ_AF_X    0x04
#define PAN_OPZ_INV_SG  0x08
#define PAN_OPZ_TUTTE   0x0F
uint8_t pan_opzioni(void);                  // bit PAN_OPZ_*
void    pan_opzioni_imposta(uint8_t opz);   // fissa e SALVA (vale entro 2 ms)
// `pan_flags()` come sarebbe SENZA l'autofire: per chi conta quanto a lungo un
// tasto resta TENUTO (la foto del PC Engine, X tenuto 4 s), e a raffica vedrebbe
// un rilascio ogni 34 ms.
uint8_t pan_flags_tenuti(void);
// Accende l'autofire (spento all'avvio): lo chiama GALAGONE.ino quando setup()
// e' finito, cioe' a gioco partito. Nei menu un tasto tenuto conta UNA volta.
void    pan_autofire_in_gioco(bool on);

#pragma once
#include <stdint.h>
// ============================================================================
// schermo.h — pannello MOTORIZZATO: motore passo-passo 28BYJ-48 + ULN2003.
//
// Gira fisicamente il monitor di 90 gradi (ORIZZONTALE <-> VERTICALE) per i
// giochi verticali.
//
// ⛔⛔⛔ LA CAMMA DECIDE DOVE CI SI FERMA — SEMPRE.
// ⭐ 18/11/2026: DUE microswitch (ingranaggio «CAMME2», senza fermi meccanici):
//   MICRO H (GPIO 5, a destra)  premuto dalla sua mezzaluna dall'ORIZZONTALE in poi
//   MICRO V (GPIO 47, sotto)    premuto dalla sua mezzaluna dal VERTICALE in poi
//   in mezzo alla corsa sono liberi tutti e due; H+V insieme = ERRORE (mezzo
//   giro dalla parte sbagliata, o un filo staccato: col NC si legge «premuto»).
// Quindi il pin dice anche QUALE estremo, e «premuto» vuol dire «all'estremo o
// OLTRE»: se lo schermo e' oltre, prima ci si stacca tornando verso il centro e
// poi si rientra — l'ultimo avvicinamento e' SEMPRE dal lato della corsa.
// La ricerca gira finche' il micro non scatta e **non ha nessun limite di
// passi**. Ogni tetto espresso in passi (ce n'erano tre stesure di seguito) e'
// una misura della posizione fatta contando, e prima o poi ferma il motore dove
// dice il numero invece che dove dice la camma. Senza i fermi, la rete contro la
// corsa senza fine e' un limite di TEMPO (SCHERMO_TEMPO_MAX_MS), che non e' una
// posizione: non puo' fermare il pannello «a meta'» su una corsa che funziona.
//
// ⭐ IL RECUPERO DEL GIOCO (backlash) NON CONTRADDICE QUELLA REGOLA, e la
// differenza va tenuta chiara o la prossima stesura lo toglie di nuovo:
//   - la CAMMA dice dove ci si ferma  -> ricerca senza limite, come sopra;
//   - il RECUPERO e' una RIFINITURA che parte DA LI', a corsa gia' conclusa.
// Fra ingranaggio e pannello c'e' del gioco, quindi il punto in cui la levetta
// scatta non e' esattamente 0/90 gradi: il recupero e' il numero di mezzi passi
// da fare in piu' (o indietro, se negativo) DOPO lo scatto. Non puo' fermare
// la rotazione prima del contatto, perche' comincia quando il contatto e' gia'
// arrivato. A zero — il default — il comportamento e' identico a non averlo.
//
// ⚠️ Le impostazioni qui sotto NON sono posizioni: velocita', verso, coppia,
// interruttore del motore e recupero riguardano COME si muove e di quanto si
// rifinisce, non DOVE la meccanica decide che si e' arrivati.
//
// Collegamenti (board_config.h):
//   ULN2003 IN1..IN4 -> GPIO 1,2,3,4      micro H -> GPIO 5   micro V -> GPIO 47
//   Contatto **NC verso GND**: a riposo il pin legge BASSO; quando una camma lo
//   preme il contatto si APRE e il pull-up lo porta ALTO.
//
// ⚠️ Mai muovere il motore mentre si legge la microSD (spunto 200-300 mA sulla
//    stessa rete 5V: rischio di brownout).
// ============================================================================

#ifdef __cplusplus
extern "C" {
#endif

#define SCHERMO_ORIZZONTALE 0
#define SCHERMO_VERTICALE   1

#define SCHERMO_OK          0
#define SCHERMO_ERR_OFF     1   // motore disattivato dal menu
#define SCHERMO_ERR_SEMPRE  2   // contatto sempre premuto: filo staccato?
#define SCHERMO_ERR_ANNULLA 3   // fermato dall'utente con START
#define SCHERMO_ERR_DUE     4   // micro H e V premuti INSIEME: mezzo giro o filo staccato
#define SCHERMO_ERR_TEMPO   5   // il micro atteso non e' arrivato in SCHERMO_TEMPO_MAX_MS
#define SCHERMO_ERR_VERSO   6   // e' scattato il micro dell'estremo OPPOSTO: VERSO invertito?

// Rete contro la corsa senza fine (non ci sono fermi meccanici). ⚠️ E' un TEMPO,
// non un numero di passi: una corsa di 90 gradi dura secondi anche alla
// velocita' piu' bassa, 60 s non li raggiunge mai su un movimento sano.
#define SCHERMO_TEMPO_MAX_MS 60000

void schermo_begin(void);         // pin a riposo + impostazioni da NVS. NON muove.
void schermo_release(void);       // toglie corrente alle bobine

// Gira fino alla camma dell'estremo richiesto. Si ferma SOLO sul contatto,
// poi applica il recupero del gioco di quell'estremo (vedi sotto).
int  schermo_orienta(int orient); // SCHERMO_ORIZZONTALE / SCHERMO_VERTICALE

// Mezzi passi contati nell'ULTIMA ricerca della camma. ⚠️ E' un DATO, non un
// riferimento: serve a sapere quanto vale un passo in gradi (a 90 gradi ci sta
// tutta la corsa) per scegliere il recupero con un numero in mano invece che a
// tentativi. Nessuna decisione del driver lo legge. 0 = non si e' ancora mosso.
long schermo_ultima_corsa(void);

// Livello GREZZO del pin di un micro (SCHERMO_ORIZZONTALE = micro H,
// SCHERMO_VERTICALE = micro V): true = ALTO = contatto APERTO. ⭐ E' il fatto che
// si misura col tester, non la mia interpretazione: il menu lo mostra cosi'.
bool schermo_micro_aperto(int orient);
// true = la levetta di quel micro e' premuta dalla sua camma (estremo o oltre).
bool schermo_micro_premuto(int orient);
int  schermo_orientamento(void);  // ultimo estremo raggiunto (-1 = non si sa)

// Prova dei contatti: non li LEGGE soltanto, li fa CAMBIARE. Un contatto NC con
// un filo staccato si legge «premuto» per sempre, e da fermo e' identico a una
// camma: l'unico modo di distinguerli e' muoversi.
//   micro H premuto -> si va verso il verticale finche' H si stacca;
//   micro V premuto -> si va verso l'orizzontale finche' V si stacca;
//   nessuno premuto -> si va verso l'orizzontale finche' H scatta.
int  schermo_test_finecorsa(void);

// Freno d'emergenza: la rotazione non ha un limite di passi, quindi ci vuole un
// modo di fermarla. Chi comanda passa qui una funzione che dice «basta» (nel
// menu: il tasto START), controllata ogni 16 passi.
void schermo_set_annulla(bool (*f)(void));

// ---- impostazioni (salvate da sole in NVS, namespace "schermo") -----------
// VELOCITA': livello **1..10, 5 = neutro**, come la SENSIBILITA' SPINNER del
// menu IMPOSTAZIONI — due regolazioni della stessa console devono chiedere lo
// stesso gesto. Livello ALTO = PIU' VELOCE.
//
// ⛔⛔ PRIMA ERA IL TEMPO IN MICROSECONDI, e aveva tre difetti (verificati il
// 2026-08-26, nessuno dei quali si vedeva leggendo il codice di corsa):
//   1. la voce si chiama VELOCITA' ma il numero era un TEMPO: premere DESTRA
//      RALLENTAVA il motore, cioe' il contrario di quel che dice il nome;
//   2. passo lineare di 100 us su un tempo, mentre la velocita' e' 1/tempo: il
//      52% delle pressioni copriva il 4,7% dell'escursione, e dal default al
//      massimo servivano 180 pressioni (21,6 s tenendo premuto);
//   3. il minimo raggiungibile (900 us) cadeva nel ramo `delayMicroseconds`
//      di `passo_attesa()`, cioe' proprio all'estremo della scala spariva il
//      `vTaskDelay` che tiene lontano il task watchdog.
// ✅ La scala e' ora **GEOMETRICA** (~17% per scatto), cosi' ogni pressione
// cambia la velocita' della stessa frazione — che e' come la si percepisce.
// I dieci valori sono una TABELLA in chiaro in schermo.cpp: nessuna aritmetica
// a runtime, e si leggono senza doverli ricalcolare.
#define SCHERMO_VEL_MIN     1
#define SCHERMO_VEL_MAX     10
#define SCHERMO_VEL_DEFAULT 10        // = 900 us/passo (25/10/2026 utente; era 5 = 2000 us)
int      schermo_vel_livello(void);   void schermo_set_vel_livello(int liv);
// Tempo per mezzo passo del livello corrente. Lo usa il driver; il menu lo
// mostra accanto al livello, perche' «5» da solo non dice quanto ci mette.
uint32_t schermo_step_us(void);
bool     schermo_verso_inv(void);     void schermo_set_verso_inv(bool v);
bool     schermo_hold(void);          void schermo_set_hold(bool h);
bool     schermo_abilitato(void);     void schermo_set_abilitato(bool e);

// Recupero del gioco, uno per estremo: mezzi passi da fare DOPO lo scatto della
// camma. Positivo = prosegue nel verso di marcia, negativo = torna indietro.
int  schermo_recupero(int orient);
void schermo_set_recupero(int orient, int passi);

// Estremi FISICI della tabella delle velocita'. ⚠️ Il minimo non e' una scelta
// di gusto: sotto i 900 us il 28BYJ-48 perde passi, e un passo perso su un
// anello aperto vuol dire che il firmware non sa piu' dov'e' lo schermo.
#define SCHERMO_STEP_US_MIN   900
#define SCHERMO_STEP_US_MAX   3800
// Tetto del recupero. ⚠️ Non e' un limite di corsa (quello non esiste): e' la
// rete contro un dito tenuto premuto sul tasto, e vale per una RIFINITURA.
#define SCHERMO_REC_MAX       4000

#ifdef __cplusplus
}
#endif

// ============================================================================
// schermo.cpp — motore passo-passo 28BYJ-48 + ULN2003 che gira il pannello.
//
// ⛔⛔⛔ LA REGOLA DI QUESTO FILE, pagata con quattro stesure sbagliate:
// **la rotazione si ferma solo sul finecorsa meccanico.** La ricerca della
// camma non ha un limite di passi e non ne avra' mai uno. Fino al 17/11/2026 il
// mobile aveva UN microswitch e DUE camme; dal 18/11 (ingranaggio CAMME2) ha DUE
// microswitch, H e V, ognuno con la sua mezzaluna (vedi schermo.h). Ogni
// numero di passi che avevo messo DENTRO la ricerca — anche solo come «rete di
// sicurezza» — e' finito per decidere al posto della camma, e il pannello si
// fermava a meta' strada.
//
// ⭐ IL RECUPERO DEL GIOCO E' UN'ALTRA COSA, e la differenza e' tutta nel
// QUANDO: comincia a corsa gia' conclusa, cioe' quando la camma ha gia' detto
// dove ci si e' fermati. Serve perche' fra ingranaggio e pannello c'e' gioco e
// lo scatto della levetta non cade esattamente sui 90 gradi. Non puo' fermare
// la rotazione prima del contatto: quando parte, il contatto e' gia' arrivato.
// A zero — il default — non si muove di un passo e tutto e' come prima.
//
// ⚠️ Le impostazioni (velocita', verso, coppia, interruttore, recupero) non
// contraddicono la regola: dicono COME si muove e di quanto si rifinisce, non
// DOVE la meccanica decide che si e' arrivati.
// ============================================================================
#include <Arduino.h>
#include <Preferences.h>
#include "esp_system.h"          // esp_reset_reason(): accensione vera o riavvio software?
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "schermo.h"

#if !defined(SCHERMO_ENABLE) || !SCHERMO_ENABLE

// Modulo escluso da board_config.h: gusci vuoti, cosi' il resto del firmware
// compila identico su una console senza motore.
void schermo_begin(void) {}
void schermo_release(void) {}
int  schermo_orienta(int) { return SCHERMO_ERR_OFF; }
bool schermo_micro_aperto(int) { return false; }
bool schermo_micro_premuto(int) { return false; }
int  schermo_orientamento(void) { return -1; }
int  schermo_test_finecorsa(void) { return SCHERMO_ERR_OFF; }
void schermo_set_annulla(bool (*)(void)) {}
long schermo_ultima_corsa(void) { return 0; }
int  schermo_recupero(int) { return 0; }
void schermo_set_recupero(int, int) {}
uint32_t schermo_step_us(void) { return SCHERMO_STEP_US; }
int  schermo_vel_livello(void) { return SCHERMO_VEL_DEFAULT; }
void schermo_set_vel_livello(int) {}
bool schermo_verso_inv(void) { return false; }
void schermo_set_verso_inv(bool) {}
bool schermo_hold(void) { return false; }
void schermo_set_hold(bool) {}
bool schermo_abilitato(void) { return false; }
void schermo_set_abilitato(bool) {}

#else  // ======================= modulo attivo ==============================

// --- sequenza a MEZZI PASSI (8 fasi) ---------------------------------------
// bit 0 = IN1, bit 1 = IN2, bit 2 = IN3, bit 3 = IN4 (l'ordine dei fili sul
// ULN2003 e' quello del connettore del 28BYJ-48: blu, rosa, giallo, arancio).
static const uint8_t FASE[8] = { 0x1, 0x3, 0x2, 0x6, 0x4, 0xC, 0x8, 0x9 };
static const int PIN_IN[4] = { SCHERMO_IN1, SCHERMO_IN2, SCHERMO_IN3, SCHERMO_IN4 };

// --- VELOCITA': dieci livelli, tabella in chiaro ----------------------------
// ⭐ Scala GEOMETRICA, non lineare: ogni scatto cambia il tempo di ~17%, cioe'
// la velocita' della stessa FRAZIONE — che e' come la si percepisce. Con il
// passo lineare di prima meta' delle pressioni copriva il 4,7% dell'escursione.
// ⭐⭐ Il livello 5 vale **2000 us**, cioe' esattamente il valore che gia'
// girava sul mobile: il valore collaudato sta al CENTRO della scala, come si e'
// fatto lo stesso giorno per la sensibilita' dello spinner. Il livello 10 e'
// 900 us, il limite sotto il quale il 28BYJ-48 perde passi.
// ⚠️ L'indice e' `livello - 1`. La tabella e' scritta e non calcolata: dieci
// numeri leggibili valgono piu' di una potenza a runtime, e nessuno deve
// rifare il conto per sapere quanto ci mette.
static const uint32_t VEL_US[SCHERMO_VEL_MAX] = {
    3800, 3200, 2750, 2350, 2000, 1700, 1450, 1250, 1050, 900
};
static int g_vel = SCHERMO_VEL_DEFAULT;

// --- impostazioni (NVS) -----------------------------------------------------
static uint32_t g_step_us = SCHERMO_STEP_US;
static bool     g_inv     = SCHERMO_VERSO_INV;
static bool     g_hold    = false;
static bool     g_on      = true;
// recupero del gioco, indicizzato con SCHERMO_ORIZZONTALE/SCHERMO_VERTICALE
static int      g_rec[2]  = { 0, 0 };

// --- stato ------------------------------------------------------------------
static int  g_fase    = 0;        // indice nella tabella FASE
static int  g_estremo = -1;       // ultimo estremo raggiunto (-1 = non si sa)
static bool g_init    = false;
static bool g_annullato = false;
static bool (*g_annulla)(void) = nullptr;
// mezzi passi dell'ultima ricerca. ⚠️ Solo da leggere e mostrare: nessuna riga
// di questo file lo usa per decidere qualcosa, o sarebbe il conteggio che torna
// a fare da riferimento al posto della camma.
static long g_ultima_corsa = 0;

void schermo_set_annulla(bool (*f)(void)) { g_annulla = f; }

// ---------------------------------------------------------------------------
static inline void coils_write(uint8_t m)
{
    for (int i = 0; i < 4; i++) digitalWrite(PIN_IN[i], (m >> i) & 1);
}

void schermo_release(void)
{
    coils_write(0);               // bobine a riposo: niente calore, niente consumo
}

// Attesa fra un mezzo passo e l'altro. Una rotazione dura secondi e un'attesa
// attiva cosi' lunga affamerebbe l'idle -> task watchdog -> riavvio.
static inline void passo_attesa(void)
{
    const uint32_t us = g_step_us;
    if (us >= 1000) {
        vTaskDelay(pdMS_TO_TICKS(us / 1000));
        if (us % 1000) delayMicroseconds(us % 1000);
    } else {
        // ⛔⛔ SOTTO IL MILLISECONDO NON C'E' NESSUN `vTaskDelay`, e il livello
        // 10 della scala (900 us) cade proprio qui. Senza il respiro, tutta la
        // rotazione sarebbe attesa ATTIVA — e `vai_finche()` non ha limiti di
        // passi per scelta di progetto, quindi con la camma che non scatta
        // (filo staccato, motore che slitta) sarebbe un busy-wait SENZA FINE:
        // task watchdog e riavvio. E' lo stesso motivo per cui esiste il ramo
        // qui sopra — la rete c'era, ma si spegneva all'estremo della scala.
        // ⭐ 1 ms ogni 64 mezzi passi = +1,7% sul tempo di corsa a 900 us. Un
        // passo-passo tollera un'attesa PIU' LUNGA (perde passi solo se e' piu'
        // corta), quindi il respiro non puo' far perdere la posizione.
        static uint32_t respiro = 0;
        delayMicroseconds(us);
        if ((++respiro & 63) == 0) vTaskDelay(1);
    }
}

// I DUE MICRO, indicizzati con SCHERMO_ORIZZONTALE / SCHERMO_VERTICALE.
// PREMUTO = la levetta e' sulla mezzaluna = pin a SCHERMO_PREMUTO_LIVELLO (HIGH
// col contatto NC: premuto si apre e il pull-up lo porta alto).
static const int PIN_MICRO[2] = { SCHERMO_HOME_PIN, SCHERMO_V_PIN };

static inline bool premuto_grezzo(int o)
{
    return digitalRead(PIN_MICRO[o]) == SCHERMO_PREMUTO_LIVELLO;
}

// Stato CONFERMATO dei due micro.
// ⚠️ Due letture concordi a 300 us: i fili dei contatti passano vicino a quelli
// del motore, e le commutazioni delle bobine gli inducono sopra dei picchi. Un
// solo campione sporco fermerebbe la rotazione a meta'. Se le due letture di un
// micro NON concordano, vale lo stato confermato di prima (un picco non cambia
// niente, in nessuna delle due direzioni).
static bool g_prem[2] = { false, false };
static void leggi_micro(void)
{
    const bool h1 = premuto_grezzo(SCHERMO_ORIZZONTALE), v1 = premuto_grezzo(SCHERMO_VERTICALE);
    delayMicroseconds(300);
    const bool h2 = premuto_grezzo(SCHERMO_ORIZZONTALE), v2 = premuto_grezzo(SCHERMO_VERTICALE);
    if (h1 == h2) g_prem[SCHERMO_ORIZZONTALE] = h1;
    if (v1 == v2) g_prem[SCHERMO_VERTICALE]   = v1;
}

bool schermo_micro_premuto(int o)
{
    if (!g_init || (o != SCHERMO_ORIZZONTALE && o != SCHERMO_VERTICALE)) return false;
    leggi_micro();
    return g_prem[o];
}

bool schermo_micro_aperto(int o)
{
    if (!g_init || (o != SCHERMO_ORIZZONTALE && o != SCHERMO_VERTICALE)) return false;
    return digitalRead(PIN_MICRO[o]) == HIGH;    // pull-up: ALTO = contatto aperto
}

// ---------------------------------------------------------------------------
static void salva(void)
{
    Preferences p;
    if (!p.begin("schermo", false)) return;
    p.putInt  ("vel",    g_vel);
    p.putULong("stepus", g_step_us);   // ⚠️ tenuto: e' cio' che legge una
                                       // console tornata al firmware vecchio
    p.putBool ("inv",    g_inv);
    p.putBool ("hold",   g_hold);
    p.putBool ("on",     g_on);
    p.putInt  ("recH",   g_rec[SCHERMO_ORIZZONTALE]);
    p.putInt  ("recV",   g_rec[SCHERMO_VERTICALE]);
    p.end();
}

// ⭐ L'ORIENTAMENTO SI RICORDA fra un'accensione e l'altra.
// Serve perche' il pannello resta girato anche a console spenta. Con i DUE micro
// il lato lo dicono i pin, ma la memoria dice se ci si era ARRIVATI (e non
// fermati a meta' con START): al riavvio valgono solo se concordano.
static int g_estremo_nvs = -2;                        // -2 = non ancora letto

static void imposta_estremo(int e)
{
    g_estremo = e;
    if (e == g_estremo_nvs) return;
    Preferences p;
    if (!p.begin("schermo", false)) return;
    p.putInt("estremo", e);
    p.end();
    g_estremo_nvs = e;
}

void schermo_begin(void)
{
    if (g_init) return;
    // Prima cosa: bobine SPENTE. All'accensione i GPIO sono ingressi, e un
    // ingresso del ULN2003 lasciato flottante puo' tenere una fase eccitata.
    for (int i = 0; i < 4; i++) { pinMode(PIN_IN[i], OUTPUT); digitalWrite(PIN_IN[i], LOW); }
    pinMode(SCHERMO_HOME_PIN, INPUT_PULLUP);          // micro H
    pinMode(SCHERMO_V_PIN,    INPUT_PULLUP);          // micro V

    int salvato = SCHERMO_ORIZZONTALE;                // se non c'e' nulla in memoria
    Preferences p;
    if (p.begin("schermo", true)) {                   // sola lettura
        // ⭐ LA SCELTA DELL'UTENTE NON SI BUTTA. La velocita' si salva ora come
        // LIVELLO ("vel"); su una console che aveva gia' il menu vecchio in NVS
        // c'e' solo il tempo ("stepus"), e ripartire dal default gli farebbe
        // sparire la taratura senza dirglielo. Se il livello non c'e' ma il
        // tempo si', si sceglie il livello col tempo piu' VICINO.
        g_vel     = p.getInt  ("vel", 0);
        if (g_vel < SCHERMO_VEL_MIN || g_vel > SCHERMO_VEL_MAX) {
            const uint32_t vecchio = p.getULong("stepus", SCHERMO_STEP_US);
            g_vel = SCHERMO_VEL_DEFAULT;
            uint32_t scarto = 0xFFFFFFFFu;
            for (int i = 0; i < SCHERMO_VEL_MAX; i++) {
                const uint32_t d = (VEL_US[i] > vecchio) ? (VEL_US[i] - vecchio)
                                                         : (vecchio - VEL_US[i]);
                if (d < scarto) { scarto = d; g_vel = i + 1; }
            }
        }
        g_step_us = VEL_US[g_vel - 1];
        g_inv     = p.getBool ("inv",     SCHERMO_VERSO_INV);
        g_hold    = p.getBool ("hold",    false);
        g_on      = p.getBool ("on",      true);
        g_rec[SCHERMO_ORIZZONTALE] = p.getInt("recH", 0);
        g_rec[SCHERMO_VERTICALE]   = p.getInt("recV", 0);
        salvato   = p.getInt  ("estremo", SCHERMO_ORIZZONTALE);
        p.end();
    }
    if (salvato != SCHERMO_ORIZZONTALE && salvato != SCHERMO_VERTICALE) salvato = -1;
    g_estremo_nvs = salvato;
    // ⚠️ Ridondante da quando il tempo viene dalla tabella (i suoi valori sono
    // gia' dentro i due estremi per costruzione), ma resta come rete: se un
    // giorno la tabella venisse toccata, un valore fuori scala fermerebbe qui
    // invece che sul motore.
    if (g_step_us < SCHERMO_STEP_US_MIN) g_step_us = SCHERMO_STEP_US_MIN;
    if (g_step_us > SCHERMO_STEP_US_MAX) g_step_us = SCHERMO_STEP_US_MAX;
    for (int i = 0; i < 2; i++) {
        if (g_rec[i] >  SCHERMO_REC_MAX) g_rec[i] =  SCHERMO_REC_MAX;
        if (g_rec[i] < -SCHERMO_REC_MAX) g_rec[i] = -SCHERMO_REC_MAX;
    }

    g_init = true;

    // ⭐ DUE MICRO: all'accensione si riprende l'orientamento dalla memoria SOLO
    // se i micro dicono la stessa cosa (H premuto e V libero = orizzontale, e
    // viceversa). In ogni altro caso — pannello a meta' strada, mosso a mano
    // fino all'altro estremo, H+V insieme — la posizione e' «non nota» (-1) e chi
    // chiama fa una rotazione completa, con il rientro dal lato della corsa.
    // ⚠️ Perche' non basta il pin da solo: i micro dicono «estremo O OLTRE», e
    // un pannello fermo a meta' rotazione dopo uno START non deve sembrare a
    // posto. La memoria dice «ci sono ARRIVATO», il pin conferma il lato.
    // ⛔⛔ 18/11/2026 (utente): «da spento ruoto il display a mano di 30 gradi in
    // senso ORARIO e all'accensione non si mette in orizzontale; in ANTIORARIO
    // si'». Orario = OLTRE l'orizzontale: la mezzaluna H e' lunga apposta e il
    // micro H resta premuto, quindi memoria e pin concordavano e il pannello
    // veniva creduto a posto. Da fermi «all'estremo» e «oltre» sono lo STESSO pin.
    // ✅ Percio' la memoria vale SOLO dopo un riavvio SOFTWARE (uscita da un gioco
    // o da un menu: esp_restart, a console accesa nessuno lo ha girato a mano).
    // A un'accensione vera (o brownout, watchdog...) si riparte da «non noto»:
    // chi chiama fa la rotazione completa, che con H premuto si stacca verso il
    // verticale e rientra finche' H riscatta = orizzontale esatto.
    if (esp_reset_reason() != ESP_RST_SW) salvato = -1;

    delayMicroseconds(1000);                          // i pull-up si assestano
    leggi_micro();
    const bool h = g_prem[SCHERMO_ORIZZONTALE], v = g_prem[SCHERMO_VERTICALE];
    if      (salvato == SCHERMO_ORIZZONTALE && h && !v) g_estremo = SCHERMO_ORIZZONTALE;
    else if (salvato == SCHERMO_VERTICALE   && v && !h) g_estremo = SCHERMO_VERTICALE;
    else                                                g_estremo = -1;
}

// UN mezzo passo. ⚠️ Non toglie corrente alle bobine: lo fa chi chiama, alla
// fine del movimento. Rilasciarle fra un passo e l'altro farebbe perdere la
// coppia di tenuta e il rotore salterebbe indietro di mezza fase.
static inline void step_una(int dir)
{
    const int vdir = g_inv ? -dir : dir;
    g_fase = (g_fase + vdir + 8) & 7;
    coils_write(FASE[g_fase]);
    passo_attesa();
}

static inline void fine_movimento(void)
{
    if (!g_hold) schermo_release();
}

// controllato ogni 16 passi: chiamarlo a ogni passo costerebbe una lettura del
// ponte seriale ogni 2 ms senza cambiare niente per chi preme il tasto
static inline bool ferma_ora(long i)
{
    if ((i & 15) != 0 || !g_annulla) return false;
    if (!g_annulla()) return false;
    g_annullato = true;
    return true;
}

// ⭐ IL SOLO CICLO DI MOVIMENTO DEL FILE (con i due micro).
// Avanza in `dir` finche' il micro `o` non arriva nello stato `voglio_premuto`.
// Le uscite sono SOLO queste, e nessuna e' un numero di passi:
//   SCHERMO_OK          il micro e' arrivato dove si voleva
//   SCHERMO_ERR_DUE     H e V premuti insieme (mezzo giro, o un filo staccato)
//   SCHERMO_ERR_VERSO   e' scattato il micro `vietato` (-1 = nessuno): si sta
//                       andando dalla parte sbagliata, cioe' VERSO invertito
//   SCHERMO_ERR_TEMPO   SCHERMO_TEMPO_MAX_MS da `t0` (inizio del movimento INTERO,
//                       non di questa fase: passato da chi chiama, niente globale)
//   SCHERMO_ERR_ANNULLA START
// ⚠️ `i` CONTA i mezzi passi e finisce in `*passi` (-> ULTIMA CORSA), ma resta un
// TESTIMONE: non compare in nessuna condizione di uscita del ciclo.
// ⛔⛔ 26/11/2026 (utente): «ogni tanto uscendo da un gioco VERTICALE di GIOCHI
// ARCADE il display NON torna orizzontale; premo START e gira». Causa: il
// RIMBALZO della levetta V proprio sul bordo della sua mezzaluna. Fase 2 di
// schermo_orienta() (lascia V) finiva alla PRIMA lettura «V libero»; la fase 3
// partiva col V vietato, il rimbalzo lo rileggeva «premuto» -> ERR_VERSO dopo
// pochi passi, pannello ancora verticale, estremo -1. Lo START poi riavvia e il
// menu di avvio, che parte da -1, lo raddrizza.
// ✅ Il DISTACCO vale solo se dura SCHERMO_STACCO_CONFERMA mezzi passi di fila
//    (si continua a girare intanto: e' lontano dalla mezzaluna, non e' una
//    posizione); gli ERRORI (H+V, micro vietato) solo se durano
//    SCHERMO_ERR_CONFERMA letture di fila. Lo SCATTO del micro atteso resta
//    immediato: e' li' che la camma dice dove fermarsi.
#define SCHERMO_STACCO_CONFERMA 128   // ~0,12 s a 900 us: ben oltre il rimbalzo
#define SCHERMO_ERR_CONFERMA    16
static int vai_finche(uint32_t t0, int dir, int o, bool voglio_premuto, int vietato, long *passi)
{
    long i = 0;
    int esito = SCHERMO_OK;
    const int serve = voglio_premuto ? 1 : SCHERMO_STACCO_CONFERMA;
    int n_ok = 0, n_due = 0, n_vie = 0;
    for (;;) {
        leggi_micro();
        const bool h = g_prem[SCHERMO_ORIZZONTALE], v = g_prem[SCHERMO_VERTICALE];
        n_due = (h && v)                          ? n_due + 1 : 0;
        n_ok  = (g_prem[o] == voglio_premuto)     ? n_ok  + 1 : 0;
        n_vie = (vietato >= 0 && g_prem[vietato]) ? n_vie + 1 : 0;
        if (n_due >= SCHERMO_ERR_CONFERMA)            { esito = SCHERMO_ERR_DUE;   break; }
        if (n_ok  >= serve)                           break;
        if (n_vie >= SCHERMO_ERR_CONFERMA)            { esito = SCHERMO_ERR_VERSO; break; }
        if (millis() - t0 > SCHERMO_TEMPO_MAX_MS)     { esito = SCHERMO_ERR_TEMPO; break; }
        if (ferma_ora(i))                             { esito = SCHERMO_ERR_ANNULLA; break; }
        step_una(dir);
        i++;
    }
    if (passi) *passi = i;
    return esito;
}

// Recupero del gioco: i mezzi passi in piu' DOPO che la camma ha gia' deciso
// dove ci si e' fermati. Positivo = si prosegue nel verso di marcia, negativo =
// si torna indietro. ⚠️ Qui il numero di passi e' legittimo proprio perche' non
// e' una posizione: e' uno spostamento relativo a un riferimento meccanico che
// e' gia' stato raggiunto.
static bool recupera_gioco(int orient, int dir)
{
    int n = g_rec[orient];
    if (!n) return true;
    const int rdir = (n > 0) ? dir : -dir;
    if (n < 0) n = -n;
    for (long i = 0; i < n; i++) {
        if (ferma_ora(i)) return false;  // START ferma anche la rifinitura
        step_una(rdir);
    }
    return true;
}

// ⭐ LA ROTAZIONE CON DUE MICRO (disegno deciso il 16/11/2026).
// `dir` +1 = verso il VERTICALE (antiorario visto dall'alto, col VERSO di
// fabbrica), -1 = verso l'ORIZZONTALE. `mio` = micro dell'estremo richiesto,
// `altro` = quello dell'estremo opposto. Tre partenze possibili:
//   1. MIO premuto   -> si e' all'estremo o OLTRE: ci si stacca tornando verso il
//                       centro (-dir) e poi si rientra (dir) finche' MIO riscatta;
//   2. ALTRO premuto -> si e' all'altro estremo: si va in `dir` finche' ALTRO si
//                       stacca, poi si prosegue finche' MIO scatta;
//   3. nessuno       -> in mezzo: si va in `dir` finche' MIO scatta.
// ⭐ Cosi' l'ULTIMO avvicinamento al bordo della mezzaluna e' sempre nel verso di
// marcia `dir`: il gioco degli ingranaggi e' preso sempre dallo stesso lato, e
// il RECUPERO (recH/recV) vale lo stesso numero in tutti e tre i casi.
int schermo_orienta(int orient)
{
    if (!g_init || !g_on) return SCHERMO_ERR_OFF;
    if (orient != SCHERMO_ORIZZONTALE && orient != SCHERMO_VERTICALE) return SCHERMO_ERR_OFF;

    const int altro = (orient == SCHERMO_VERTICALE) ? SCHERMO_ORIZZONTALE : SCHERMO_VERTICALE;
    const int dir   = (orient == SCHERMO_VERTICALE) ? +1 : -1;
    g_annullato = false;
    const uint32_t t0 = millis();

    leggi_micro();
    const bool mio = g_prem[orient], suo = g_prem[altro];
    if (mio && suo) { fine_movimento(); imposta_estremo(-1); return SCHERMO_ERR_DUE; }

    // gia' fermi su quell'estremo (ci si era ARRIVATI): non si tocca niente
    if (g_estremo == orient && mio) return SCHERMO_OK;

    int e = SCHERMO_OK;
    if (mio)       e = vai_finche(t0, -dir, orient, false, altro, nullptr);  // 1. stacca
    else if (suo)  e = vai_finche(t0,  dir, altro,  false, -1,    nullptr);  // 2. lascia l'altro
    long corsa = 0;
    if (e == SCHERMO_OK) e = vai_finche(t0, dir, orient, true, altro, &corsa); // fino a MIO
    g_ultima_corsa = corsa;
    // ⚠️ Fermati prima di MIO (START, tempo, errore): il pannello e' a meta'
    // strada, e va scritto in memoria — altrimenti al riavvio si crederebbe
    // ancora dov'era prima.
    if (e != SCHERMO_OK) { fine_movimento(); imposta_estremo(-1); return e; }

    // Il micro e' scattato: da qui in poi si e' su quell'estremo, e la
    // rifinitura del gioco non lo rimette in discussione. Percio' l'estremo si
    // registra ANCHE se il recupero viene interrotto con START.
    const bool rec_ok = recupera_gioco(orient, dir);
    fine_movimento();
    imposta_estremo(orient);
    return rec_ok ? SCHERMO_OK : SCHERMO_ERR_ANNULLA;
}

int schermo_test_finecorsa(void)
{
    if (!g_init || !g_on) return SCHERMO_ERR_OFF;
    g_annullato = false;
    const uint32_t t0 = millis();
    imposta_estremo(-1);                 // dopo la prova non si sa piu' dove si e'

    leggi_micro();
    const bool h = g_prem[SCHERMO_ORIZZONTALE], v = g_prem[SCHERMO_VERTICALE];
    int e;
    if (h && v) e = SCHERMO_ERR_DUE;
    // premuto: deve STACCARSI tornando verso il centro (e non deve scattare l'altro)
    else if (h) e = vai_finche(t0, +1, SCHERMO_ORIZZONTALE, false, SCHERMO_VERTICALE,   nullptr);
    else if (v) e = vai_finche(t0, -1, SCHERMO_VERTICALE,   false, SCHERMO_ORIZZONTALE, nullptr);
    // in mezzo: deve SCATTARE il micro H andando verso l'orizzontale
    else        e = vai_finche(t0, -1, SCHERMO_ORIZZONTALE, true,  SCHERMO_VERTICALE,   nullptr);
    fine_movimento();
    return e;
}

int  schermo_orientamento(void) { return g_estremo; }
long schermo_ultima_corsa(void) { return g_ultima_corsa; }

// ---- impostazioni ----------------------------------------------------------
// ⭐ si salvano da sole: non c'e' una voce «SALVA» da ricordarsi di premere.
uint32_t schermo_step_us(void)   { return g_step_us; }
bool     schermo_verso_inv(void) { return g_inv; }
bool     schermo_hold(void)      { return g_hold; }
bool     schermo_abilitato(void) { return g_on; }

int schermo_vel_livello(void) { return g_vel; }

void schermo_set_vel_livello(int liv)
{
    if (liv < SCHERMO_VEL_MIN) liv = SCHERMO_VEL_MIN;
    if (liv > SCHERMO_VEL_MAX) liv = SCHERMO_VEL_MAX;
    if (liv == g_vel) return;
    g_vel     = liv;
    g_step_us = VEL_US[g_vel - 1];     // il tempo e' DERIVATO, mai impostato a mano
    salva();
}
void schermo_set_verso_inv(bool v)
{
    if (v == g_inv) return;
    g_inv = v;
    imposta_estremo(-1);                 // il verso e' cambiato: dove si e' non vale piu'
    salva();
}
void schermo_set_hold(bool h)
{
    if (h == g_hold) return;
    g_hold = h;
    if (!h) schermo_release();
    salva();
}
void schermo_set_abilitato(bool e)
{
    if (e == g_on) return;
    g_on = e;
    if (!e) { schermo_release(); imposta_estremo(-1); }
    salva();
}

int schermo_recupero(int orient)
{
    if (orient != SCHERMO_ORIZZONTALE && orient != SCHERMO_VERTICALE) return 0;
    return g_rec[orient];
}
void schermo_set_recupero(int orient, int passi)
{
    if (orient != SCHERMO_ORIZZONTALE && orient != SCHERMO_VERTICALE) return;
    if (passi >  SCHERMO_REC_MAX) passi =  SCHERMO_REC_MAX;
    if (passi < -SCHERMO_REC_MAX) passi = -SCHERMO_REC_MAX;
    if (passi == g_rec[orient]) return;
    g_rec[orient] = passi;
    // ⚠️ Niente imposta_estremo(-1) qui: cambiare la RIFINITURA non sposta il
    // pannello e non rimette in dubbio su quale camma ci si trova. (Il VERSO
    // invece lo fa, ed e' per questo che li' la posizione viene invalidata.)
    salva();
}

#endif // SCHERMO_ENABLE

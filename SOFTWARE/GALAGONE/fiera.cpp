// ============================================================================
// fiera.cpp — MODALITA' FIERA. Il contratto sta in fiera.h.
// ============================================================================
#include <Arduino.h>
#include <Preferences.h>
#include "esp_attr.h"        // RTC_NOINIT_ATTR
#include "esp_random.h"
#include "esp_system.h"      // esp_restart
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "jd9165_lcd.h"
#include "input_bt.h"
#include "rientro.h"
#include "sd_rom.h"          // sd_mount_ready: la SD si monta PRIMA del gioco
#include "arcade_menu.h"
#include "shmup_menu.h"
#include "audio_pce.h"       // volume basso della demo
#include "fiera.h"

extern jd9165_lcd lcd;

// ---------------------------------------------------------------- la scelta
// Stesso namespace del volume e del Bluetooth. Letta dalla NVS a ogni chiamata:
// la si chiede solo all'ingresso di un menu e quando si ridisegna IMPOSTAZIONI,
// e una variabile per tenerla in memoria sarebbe un globale in piu'.
bool fiera_attiva(void)
{
    bool on = false;                        // spenta di fabbrica
    Preferences p;
    if (p.begin("cabinatone", true)) {      // sola lettura
        on = p.getUChar("fiera", 0) != 0;
        p.end();
    }
    return on;
}

// ⭐ SPIA (25/10/2026): la scelta in RTC_NOINIT con la firma nel valore stesso
// (FR_SPIA_SI / FR_SPIA_NO), cosi' la spazzatura dell'accensione non vale
// niente e si rilegge la NVS. Una variabile `static` normale sarebbe un globale.
// `fiera_azzera()` la butta a ogni avvio: dopo un riavvio si riparte dalla NVS.
#define FR_SPIA_SI 0x53504931u              // "SPI1"
#define FR_SPIA_NO 0x53504930u              // "SPI0"
static RTC_NOINIT_ATTR uint32_t fr_spia;

void fiera_imposta(bool on)
{
    Preferences p;
    if (p.begin("cabinatone", false)) { p.putUChar("fiera", on ? 1 : 0); p.end(); }
    fr_spia = on ? FR_SPIA_SI : FR_SPIA_NO; // la spia segue l'interruttore all'istante
}

bool fiera_spia(void)
{
    if (fr_spia != FR_SPIA_SI && fr_spia != FR_SPIA_NO)
        fr_spia = fiera_attiva() ? FR_SPIA_SI : FR_SPIA_NO;
    return fr_spia == FR_SPIA_SI;
}

// ---------------------------------------------------------------- nei menu
uint32_t fiera_menu_inizio(void)
{
    if (!fiera_attiva()) return 0;
    const uint32_t t = millis();
    return t ? t : 1;                       // 0 vuol dire «spenta»
}

void fiera_menu_attesa(uint32_t *t_ultimo)
{
    if (*t_ultimo == 0) return;             // fiera spenta
    const uint32_t now = millis();
    // ⚠️ Si guarda la maschera GREZZA (pad + plancia, X/Y compresi): anche un
    //    COIN tenuto per il volume e' qualcuno davanti al mobile.
    if (bt_qualcosa_premuto()) { *t_ultimo = now ? now : 1; return; }
    if (now - *t_ultimo < FIERA_ATTESA_MS) return;

    // ⭐ Niente buffer da liberare: il riavvio li butta tutti.
    lcd.clear_fb_black();
    rientro_arma(RIENTRO_FIERA);
    vTaskDelay(pdMS_TO_TICKS(100));         // lascia uscire l'ultimo blit prima del reset
    esp_restart();
}

// ---------------------------------------------------------------- in gioco
// ⭐ Il cronometro lo guarda `bt_task` (input_bt.cpp), che gira gia' ogni 2 ms
// in TUTTI i giochi: niente task nuovo (vorrebbe uno stack in RAM INTERNA
// prenotato prima del gioco, [[feedback_stack_task_prenotato_per_primo]]).
// ⛔⛔ E niente esp_timer: provato il 17/10/2026, `esp_timer_create` non era mai
//     usato in questo binario e si e' tirato dietro le SUE variabili statiche
//     (s_timers, s_timer_lock, ...) = globali 154.832 -> 154.848. I timer di
//     FreeRTOS idem: non sono linkati.
// ⭐ Lo stato sta in RTC_NOINIT, che NON conta nei globali (misurato:
//     .rtc_noinit e' fuori da dram0/dram1). Siccome sopravvive al riavvio,
//     `fiera_azzera()` lo spegne a OGNI avvio da `bt_input_begin()` — il primo
//     passo di tutti i percorsi e l'unico che crea `bt_task` — e solo
//     `fiera_in_gioco()`, chiamata DOPO, lo riaccende. Senza, uscendo da un
//     gioco della fiera con START 3 s il cronometro di prima scatterebbe anche
//     nel menu o in un gioco scelto a mano.
#define FR_IN_GIOCO 0x47494F43u             // "GIOC": il cronometro e' acceso
static RTC_NOINIT_ATTR uint32_t fr_stato;
static RTC_NOINIT_ATTR uint32_t fr_t0;      // quando e' partito il gioco
static RTC_NOINIT_ATTR uint32_t fr_tasto;   // ultimo tasto (= fr_t0 se nessuno ha toccato)

// ⭐ VOLUME DELLA DEMO (20/10/2026): acceso da `fiera_in_gioco()`, spento dal
// primo tasto. In RTC_NOINIT come il cronometro (zero globali) e azzerato con
// lui a ogni avvio; la firma perche' all'accensione contiene spazzatura.
#define FR_VOL_BASSO 0x564F4C42u            // "VOLB"
static RTC_NOINIT_ATTR uint32_t fr_vol;

void fiera_azzera(void)
{
    fr_stato = 0;
    fr_vol   = 0;
    fr_spia  = 0;                           // la spia rilegge la NVS
}

bool fiera_volume_basso(void)
{
    return fr_vol == FR_VOL_BASSO;
}

void fiera_in_gioco(void)
{
    fr_t0 = fr_tasto = millis();
    fr_vol = FR_VOL_BASSO;
    // Di solito il codec qui non e' ancora acceso (lo apre il gioco, e
    // `audio_pce_begin()` guarda `fiera_volume_basso()`): allora non scrive
    // niente. Se invece fosse gia' acceso, il volume scende subito.
    audio_pce_vol_fisso_pct(FIERA_VOL_PCT);
    fr_stato = FR_IN_GIOCO;                 // per ultimo: bt_task lo legge in parallelo
}

void fiera_sorveglia(void)
{
    if (fr_stato != FR_IN_GIOCO) return;    // il caso di sempre: una lettura e via
    const uint32_t now = millis();
    if (bt_qualcosa_premuto()) {
        fr_tasto = now;
        // Qualcuno gioca: si torna al volume memorizzato, una volta sola.
        // ⚠️ Anche il COIN tenuto per il volume passa di qui PRIMA che la barra
        //    si apra (2 s): la regolazione parte gia' dal volume dell'utente.
        if (fr_vol == FR_VOL_BASSO) {
            fr_vol = 0;
            audio_pce_vol_utente();
        }
    }
    // Le due condizioni insieme = il PIU' TARDI fra «2 minuti dall'avvio» e
    // «30 s dall'ultimo tasto»: chi gioca non viene mai interrotto, e una demo
    // non dura mai meno di 2 minuti anche se qualcuno passa e tocca la leva.
    if (now - fr_t0 >= FIERA_DEMO_MS && now - fr_tasto >= FIERA_PAUSA_MS) {
        fr_stato = 0;
        rientro_arma(RIENTRO_FIERA);
        esp_restart();
    }
}

// ---------------------------------------------------------------- l'estrazione
// L'ultimo gioco estratto, per non ripeterlo due volte di fila. In RTC_NOINIT
// (sopravvive al riavvio software, non conta nei globali) con la firma, come i
// segni di rientro: all'accensione contiene spazzatura.
#define FR_FIRMA 0x46495241u                // "FIRA"
static RTC_NOINIT_ATTR uint32_t fr_firma;
static RTC_NOINIT_ATTR uint32_t fr_ultimo;
static RTC_NOINIT_ATTR uint32_t fr_turno;   // 0..FIERA_GIRO-1, vedi sotto

// ⭐ IL GIRO (richiesta utente 17/10/2026: «ogni 3 giochi arcade si avvia uno
// shoot em up cosi non ci sono troppe rotazioni»): tre giochi ORIZZONTALI, poi
// uno VERTICALE, e da capo. Scelta dell'utente: gli arcade verticali (Pac-Man,
// Donkey Kong, Frogger...) stanno nel turno VERTICALE insieme agli SHOOT'EM
// UP — altrimenti fra i «tre arcade» il display girerebbe lo stesso. Cosi' il
// motore gira 2 volte ogni 4 giochi.
// ⭐ Il primo turno dopo l'accensione e' orizzontale: il display parte dritto.
#define FIERA_GIRO 4                        // 3 orizzontali + 1 verticale

// Il gioco `k` (0..na-1 = GIOCHI ARCADE, poi gli SHOOT'EM UP) vuole il display girato?
static bool fr_verticale(int k, int na)
{
    return (k >= na) || arcade_fiera_verticale(k);
}

bool fiera_lancia(void)
{
    if (!fiera_attiva()) return false;      // spenta nel frattempo: menu di avvio
    const int na = arcade_fiera_quanti();
    const int ns = shmup_fiera_quanti();
    const int n  = na + ns;
    if (n <= 0) return false;

    const bool memoria = (fr_firma == FR_FIRMA);   // all'accensione e' spazzatura
    const int  turno   = memoria ? (int)(fr_turno % FIERA_GIRO) : 0;
    const bool vuole_v = (turno == FIERA_GIRO - 1);
    const int  ultimo  = (memoria && fr_ultimo < (uint32_t)n) ? (int)fr_ultimo : -1;

    // Quanti candidati ha il turno. ⭐ Si salta l'ultimo estratto: mai lo stesso
    // gioco due volte di fila — ma solo se resta almeno un altro candidato.
    int m = 0, m_tutti = 0;
    for (int k = 0; k < n; k++) {
        if (fr_verticale(k, na) != vuole_v) continue;
        m_tutti++;
        if (k != ultimo) m++;
    }
    const bool salta = (m > 0);
    if (!salta) m = m_tutti;

    int k = -1;
    if (m > 0) {
        int r = (int)(esp_random() % (uint32_t)m);
        for (k = 0; k < n; k++) {
            if (fr_verticale(k, na) != vuole_v) continue;
            if (salta && k == ultimo) continue;
            if (r-- == 0) break;
        }
    } else {
        // ⚠️ Un turno senza nessun gioco (lista tutta di un verso): si pesca
        //    fra tutti, invece di fermarsi.
        k = (int)(esp_random() % (uint32_t)n);
    }
    fr_firma  = FR_FIRMA;
    fr_ultimo = (uint32_t)k;
    fr_turno  = (uint32_t)((turno + 1) % FIERA_GIRO);

    // ⛔⛔ LA SD SI MONTA QUI, PRIMA DEL GIOCO (referto 17/10/2026: «durante
    //     attract mode ha dato errore a GOLDEN AXE ma normalmente funziona»).
    //     Dal menu la SD e' SEMPRE gia' montata quando il gioco parte (lo
    //     sfondo `menubg.scr` la monta), quindi il driver FAT/SDMMC si e' preso
    //     la sua RAM INTERNA quando ce n'era. Lanciato dalla fiera subito dopo il
    //     riavvio, invece, il gioco la montava da se' DENTRO il suo caricamento —
    //     cioe' DOPO aver preso fb, audio e RAM del 68000 in interna. Golden Axe
    //     e' il piu' affamato di interna, ed e' quello che cadeva.
    //     Qui si rifa' l'ordine del menu ([[feedback_stack_task_prenotato_per_primo]]:
    //     conta CHI si serve per primo). Prima della rotazione: mentre il motore
    //     assorbe la SD resta ferma.
    sd_mount_ready();

    if (k < na) arcade_fiera_lancia(k);
    else        shmup_fiera_lancia(k - na);
    return true;
}

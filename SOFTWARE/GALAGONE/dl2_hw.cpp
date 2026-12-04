// ============================================================================
// dl2_hw.cpp — Dragon's Lair II ROM-driven su ESP32-P4.  M1 BRING-UP.
//
// Tutto quello che c'e' qui e' stato prima VALIDATO OFFLINE su PC con
// LASERDISC_PACKS\dl2_sim\dl2_vxt.c (stesso core libvxt, stesso modello
// LDP-1450, stesso EEPROM): il ROM fa attract, accetta la moneta, avvia la
// partita con 9 vite e mostra i prompt delle mosse. Qui cambia solo il
// contorno (display, gamepad, SD).
// ============================================================================
#include <Arduino.h>
#include "lingua.h"   // TR(): scritta di caricamento in italiano / inglese
#include <esp_heap_caps.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/semphr.h>     // doppio buffer di lettura (vedi dl2_reader_task)
#include <stdio.h>
#include <stdlib.h>      // atoi() nel parser dei comandi LDP
#include <string.h>

// vxt.h e' C11 e usa _Static_assert, che in C++ non esiste (si chiama
// static_assert). Senza questo alias il file non compila: verificato offline.
#if defined(__cplusplus) && !defined(_Static_assert)
  #define _Static_assert static_assert
#endif
#include <vxt/vxt.h>
#include <vxt/vxtu.h>

#include "dl2_hw.h"
#include "dl2_rom.h"
#include "dl2_nvram.h"
#include "board_config.h"
#include "jd9165_lcd.h"
#include "font8x8.h"
#include "input_bt.h"
#include "sd_rom.h"
#include "audio_pce.h"           // ES8311 (M3 audio)

// Decoder JPEG hardware del P4 (serve IDF >= 5.3 / core esp32 >= 3.1), come in
// daphne_poc.cpp e ace_hw.cpp.
#if __has_include("driver/jpeg_decode.h")
  #include "driver/jpeg_decode.h"
  #include "esp_cache.h"
  #define DL2_HW_JPEG 1
#else
  #define DL2_HW_JPEG 0
#endif

extern jd9165_lcd lcd;

// Clock dell'8088 emulato. Il vero e' 10 MHz, ma OFFLINE e' stato verificato che
// il gioco funziona anche a 2.5 MHz (la logica e' agganciata all'IRQ 18.2 Hz del
// PIT e al disco, non al clock CPU): a 10 MHz il P4 non tiene, non cede mai la
// CPU e il watchdog resetta. Si parte basso e si alza solo se il P4 regge.
// ⭐ CLOCK EMULATO = QUELLO CHE IL P4 SOSTIENE DAVVERO, non quello che vorrei.
// Era 2500000, ma la scheda ne regge ~1.18M -> il disco (agganciato ai cicli
// emulati) avanzava a 1.18M/83417 = 14 fps invece di 29.97 = "video lento".
// MISURA: il boot del ROM costa un numero FISSO di cicli (~52M: 5.39s@10MHz =
// 40.45s@1.25MHz) -> cicli/s = 52e6 / secondi_di_boot_osservati. Con 43 s -> 1.18M.
// Allineando la costante alla realta', disco e IRQ 18.2Hz tornano in TEMPO REALE.
// Validato offline a 1.18 MHz: CREDIT, LEVEL 1->2->3, mosse, vite (77 mosse).
// ⚠️ PER RITARARLO: leggere i secondi sulla schermata di caricamento (che ora NON
// e' rallentata dal pacing, vedi sotto) e rifare 52e6/secondi. Alzare questa
// costante SOLO fino a quel valore: se la si mette sopra, il video torna lento.
#define DL2_CPU_HZ    1180000
#define DL2_ROM_BASE  0xF0000
#define DISC_FPS_N    30000         // numerazione frame del laserdisc: 29.97
#define DISC_FPS_D    1001

// ------------------------------------------------------------ parametri video M2
#define DL2_W          800          // 4:3 dentro il pannello 1024x600, centrato
#define DL2_H          600
#define DL2_H_ALLOC    608          // alloc arrotondata al MCU 16px del JPEG
// Frame piu' grande di tutto il pack: 69.7 KB (misurato su tutti i 35930 frame
// dei 212 .idx; media 20.4 KB). 128 KB e' abbondante, e ne servono DUE per il
// doppio buffer -> 256 KB in tutto, comunque MENO dei 512 KB del buffer singolo.
#define DL2_IN_BUF_MAX (128 * 1024)
#define DL2_SWAP       1            // byte-swap RGB565 in uscita dal JPEG HW
#define DL2_MAX_CLIPS  224          // dl2.meta ne ha 212 (misurati, non stimati)
#define DL2_OC_N       4            // handle .mjpg tenuti aperti (cache LRU)
// ⚠️ BISEZIONE. 0 = lettura SINCRONA, cioe' ESATTAMENTE la configurazione che ha
// dato 25 fps misurati. Il lettore asincrono a doppio buffer (=1) e' la modifica
// piu' complessa fatta finora e NON e' mai stata verificata sul device: il "va
// bene" dell'utente era il via libera per l'audio, non un referto di 30 fps.
// Quindi e' sospetta almeno quanto l'audio, e va esclusa insieme a quello.
#define DL2_ASYNC_READ 0
#define DL2_OVERLAY    0            // 1 = riga diagnostica LDP dentro il frame
#define DL2_TX_SCALE   3            // scala del font del text overlay LDP-1450

// ⭐ UNICO INTERRUTTORE DEL DEBUG. 0 = niente a schermo oltre al gioco.
// Con 1 tornano: tachimetro (FPS/EMU/LD/stato player/TO + tempi per stadio e
// contatori di errore EI/EX/ER/ED), messaggi "TAPPA n" all'avvio, riga con la
// memoria libera, e i secondi sulla schermata di caricamento.
// Vale la pena riaccenderlo prima di toccare le prestazioni: e' cio' che ha
// chiuso sia la lentezza sia il blocco in partita.
#define DL2_DEBUG      0
#define DL2_FPSMETER   DL2_DEBUG

// ------------------------------------------------------------ M3 — AUDIO
// Due sorgenti, come sul cabinato vero:
//   1. MUSICA/VOCE della scena = <clip>.pcm sulla SD (s16le stereo 32 kHz,
//      prodotto da build_dl2.py dall'.ogg di ogni clip)
//   2. PC SPEAKER = l'UNICO chip audio della scheda Leland (PIT ch2 + porta
//      0x61). Verificato sul simulatore: DL2 lo usa davvero — 137 accensioni in
//      200 s, a 500 e 880 Hz (bip di moneta/menu/eventi).
#define DL2_AUDIO      1
// ⚠️ BISEZIONE IN CORSO (2026-07-18). Col video gia' a ~30 fps, aggiungendo
// l'audio il gioco IN PARTITA e' crollato a 0.9 fps. Le due sorgenti hanno costi
// di natura OPPOSTA e vanno separate invece di indovinare:
//   PC SPEAKER  = solo aritmetica, NON tocca la SD
//   SCENA .pcm  = legge dalla SD, quindi CONTENDE col lettore video sul lock FATFS
// Con 0 resta il bip e sparisce ogni accesso a SD dell'audio:
//   torna a 30 fps -> il colpevole e' la contesa sulla SD (bersaglio stretto)
//   resta a 1 fps  -> NON e' la SD: e' il task audio in se' o altro ancora
// RIPRISTINATO a 1: la bisezione ha DIMOSTRATO che l'audio non c'entra (il
// difetto in partita resta anche senza). Non ha senso lasciarti senza audio.
#define DL2_AUDIO_SCENE 1
// Guadagni del mix in ottavi (x/8): unico posto da toccare per il bilanciamento.
// STORIA: partito con ampiezza 6000 e guadagno 2/8 = picco 1500 contro una scena
// che arriva a ~24000 -> gli effetti (moneta 1222 Hz, start 1441 Hz, mossa 880 Hz)
// si sentivano appena. Stessa strada gia' percorsa su Space Ace, dove gli effetti
// sono finiti a 14/8. Ora picco 12000*10/8 = 15000: ben udibile sopra la musica.
// ⚠️ Su una scena forte + bip la somma satura: e' VOLUTO, sono raffiche di ~80 ms
// e "da cabinato" devono staccare. Se serve piu' forte, alzare DL2_GAIN_SPK.
#define DL2_GAIN_SCENE 6
#define DL2_GAIN_SPK   10
#define DL2_SPK_AMP    12000       // ampiezza dell'onda quadra del PC speaker

// ⭐ VOLUME SEPARATO PER IL BIP DELLE MOSSE (richiesta utente 2026-07-19).
// Il PC speaker fa TUTTI gli effetti, ma a frequenze diverse — MISURATE sul
// simulatore, non dedotte (300 s di partita, vedi dl2_spk.txt):
//     881 Hz  x108  = il bip di OGNI MOSSA (102 mosse)   <- questo si abbassa
//    1441 Hz  x2    = START
//    1223 Hz  x1    = moneta
//    500/1000/440   = sequenza di avvio
// Essendo l'881 lontano da tutti gli altri, si abbassa da solo con una finestra
// larga: 840..930 lascia margine sia verso il 500 sotto sia verso il 1000 sopra
// (e assorbe l'arrotondamento: la nota vecchia diceva 880, il valore vero e' 881).
#define DL2_MOVE_HZ_LO 840
#define DL2_MOVE_HZ_HI 930
#define DL2_GAIN_MOVE  5           // meta' di DL2_GAIN_SPK: picco 7500 invece di 15000
                                   // (alzare/abbassare QUESTO per ritarare le mosse)

// ---------------------------------------------------------------- allocatore
// libvxt alloca tutto tramite questa callback: la RAM del PC (960 KB) NON puo'
// stare nella RAM interna del P4 (ne restano ~500 KB e servono al video), va in
// PSRAM. I blocchi piccoli restano interni.
// ⛔ NOTA DA NON PERDERE — profilo degli accessi (misurato sul simulatore, boot
// completo del ROM): dei 29.4 MILIONI di accessi alla memoria emulata il 100%
// cade in TRE blocchi da 64 KB (ROM 0xF0000 47.0%, RAM 0x00000 30.4%, RAM
// 0x10000 22.7%) e gli altri 832 KB ne ricevono DUE in tutto. Working set = 192 KB.
// Sembrava ovvio spostarli in RAM INTERNA: PROVATO SUL DEVICE, PEGGIORA
// (boot 43 -> 58 s). Non rifarlo senza prima capire perche'.
static void *dl2_alloc(void *ptr, size_t sz) {
    if (!sz) { if (ptr) heap_caps_free(ptr); return NULL; }
    void *p = heap_caps_realloc(ptr, sz,
                  sz >= 32768 ? MALLOC_CAP_SPIRAM : MALLOC_CAP_INTERNAL);
    if (!p) p = heap_caps_realloc(ptr, sz, MALLOC_CAP_SPIRAM);
    return p;
}

// -------------------------------------------------------------- ROM + patch
static uint8_t *dl2_ram_rom;        // copia scrivibile del ROM (per le patch)

static void dl2_patch_rom(uint8_t *r) {
    // Le due FIX obbligatorie di daphne (lair2::patch_roms, v3.19): bug del
    // compilatore Leland. Senza la seconda l'init del laserdisc non passa.
    #define OFF(a) ((a) - DL2_ROM_BASE)
    memmove(&r[OFF(0xF0B93)], &r[OFF(0xF0B92)], 85);
    static const int d1[] = {0xF0B9A,0xF0BA0,0xF0BA7,0xF0BB1,0xF0BBB,
                             0xF0BC5,0xF0BCC,0xF0BD6,0xF0BE0,0xF0BE6};
    for (int i = 0; i < 10; i++) r[OFF(d1[i])]--;
    r[OFF(0xF0B91)] = 0xFE; r[OFF(0xF0B92)] = 0xC0;   // INC AL non INC AX

    memmove(&r[OFF(0xF0C39)], &r[OFF(0xF0C38)], 17);
    r[OFF(0xF0C37)] = 0xFE; r[OFF(0xF0C38)] = 0xC0;
    static const int d2[] = {0xF0C3A,0xF0C40,0xF0C47,0xF0C49};
    for (int i = 0; i < 4; i++) r[OFF(d2[i])]--;

    // Cheat del ROM "hints for all levels": senza, i prompt delle mosse
    // escono SOLO al livello 1. L'utente li vuole accesi ovunque.
    r[OFF(0xF2804)] = 0x90;
    r[OFF(0xF2805)] = 0x90;
    #undef OFF
}

// ------------------------------------------------------------- LDP-1450
// Protocollo da daphne src/ldp-in/ldp1000.cpp: byte BINARI (non ASCII, tranne
// le cifre '0'..'9'), ACK = 0x0A.
enum { LDP_STOP, LDP_PLAY, LDP_PAUSE };

static struct {
    int   state;
    int   frame;          // frame laserdisc corrente
    int   seek_target;    // ultimo SEARCH richiesto (diagnostica)
    char  digits[16];
    int   ndigits;
    int   pending;        // 1 = search, 2 = repeat
    int   repeat_to;
    char  text[3][12];    // le 3 righe dell'overlay LDP-1450
    int   tmode, tline, tn;
    int   tn_total;       // caratteri RICEVUTI (non troncati): serve al clear-all
    int   tx, ty;         // posizione del blocco di testo (0x80 0x00 <X> <Y> <mode>)
    int   text_on;        // 0x81 / 0x82
    char  tbuf[24];
    char  last_cmd[24];
    struct vxt_peripheral *uart;
} ldp;

// --------------------------------- stato pubblicato al task VIDEO (altro core)
// REGOLA (lezione SPINNERINO, [[spinnerino_volume_multicore_race]]): ogni valore
// letto da un altro core DEVE essere volatile, e solo a 32 bit (niente int64
// cross-core: su RV32 si leggono "strappati").
//   g_ld_frame = -1  -> il ROM non ha ancora fatto il primo SEARCH: il video
//   mostra la schermata di caricamento invece del frame 1 (che sarebbe nero).
static volatile int      g_ld_frame = -1;
static volatile uint32_t g_text_seq = 0;   // ++ ad ogni modifica delle 3 righe

// ⭐ TACHIMETRO. Il task emulazione pubblica i cicli emulati in MIGLIAIA (32 bit:
// niente int64 cross-core, si leggerebbero "strappati" su RV32). Il task video
// calcola la velocita' da solo: (delta kcicli * 1000) / delta_ms = cicli/ms = kHz.
// ⚠️ Il tempo lo prende da millis(), MAI dalle variabili toccate dal pacing: e'
// esattamente l'errore del vecchio indicatore kHz dell'overlay M1, che usava lo
// stesso t0 spostato dal pacing e per costruzione riportava sempre il valore che
// mi aspettavo invece di quello vero.
static volatile uint32_t g_emu_kc = 0;

// ═══════════════════════════════ HUD stile Dragon's Lair ════════════════════
// Il ROM di DL2 scrive LEVEL / n LIVES / CREDIT n / il marquee "INSERT 1
// COIN(S) FOR n LIVES." come TESTO nell'overlay del player, sparso su 3 righe
// in mezzo al filmato. Qui quelle righe vengono INTERCETTATE (i valori finiscono
// nell'HUD in cima, come dl_draw_scoreboard di Dragon's Lair) e NON disegnate.
// Restano invece testo del ROM: titolo, tabella record e inserimento iniziali.
//
// ⭐ PUNTEGGIO: il ROM NON lo scrive mai a schermo durante la partita (solo a
// game over), quindi va letto dalla RAM emulata. Indirizzo trovato col
// simulatore offline e CONFERMATO su tre partite con punteggi diversi
// (1641/16414, 114/1148, 46/469): il valore tenuto e' il punteggio x10.
// ✅ CONFERMATO SUL DEVICE 2026-07-19 ("ok funziona"): HUD, vite da 10, score pieno.
#define DL2_HUD        1
#define DL2_SCORE_ADDR 0x156B0      // u16 LE = contatore punteggio del ROM
// ⭐ 2026-07-19: DIV portato da 10 a 1 (scelta utente, "lo score da' pochi punti
// rispetto a DL"). Il ROM tiene 16414 e a schermo scrive 1641 perche' il suo
// campo di testo e' largo 4 cifre: mostra il contatore TRONCATO, non diviso.
// Nel nostro HUD lo spazio c'e', quindi si mostra il valore pieno = 10x piu'
// grande e piu' fine. NB per il futuro: NON e' un fattore inventato, ma resta
// una scelta — il punteggio "ufficiale" di DL2 e' quello a 4 cifre (prova: i
// record salvati in EEPROM sono 99/60/55/50/30..., gia' troncati). Quindi la
// tabella dei record disegnata dal ROM resta a 4 cifre: incoerenza ACCETTATA.
#define DL2_SCORE_DIV  1
// ⭐ VITE: stessa storia del punteggio, e stessa struttura dati (4 byte prima).
// ⛔ BUG CORRETTO 2026-07-19 — "le vite sono a zero da subito": il ROM annuncia
// 'n    LIVES' **solo DOPO una morte** (misurato: LEVEL 1 a 86.5s, primo annuncio
// a 178.1s = 92 s dopo!), quindi prendere le vite dal TESTO le lascia a zero per
// tutta la prima vita. Lette dalla RAM sono giuste da subito.
// Indirizzo confermato: unico byte che combacia con TUTTI e 18 gli annunci del
// ROM (8,7,6,5,4,3,2,1,0) su una partita simulata, e vale 9 gia' a inizio
// partita. In piu' cala **2 s prima** dell'annuncio = HUD anche piu' reattivo.
// (Transitorio noto: nella mezza secondo fra LEVEL 1 e l'inizializzazione vale
// ancora 0. Invisibile: li' sta partendo la scena.)
#define DL2_LIVES_ADDR 0x156AC      // u8 = vite rimaste

// ⭐ DIFFICOLTA' (25/10/2026, utente: «nel gioco DL2 crea la modalita'
// difficolta' la stessa di DL»), scelta all'avvio come Dragon's Lair:
//   FACILE  = VITE INFINITE + AIUTI (freccia/spada del prompt del ROM)
//   NORMALE = 5 VITE, niente aiuti
// Le vite iniziali le da' l'EEPROM (word[10]/[11]); quelle infinite si fanno
// RIEMPIENDO il contatore in RAM appena cala (1..9 -> 10), 30 volte al
// secondo. ⚠️ Mai quando vale 0: e' attract / game over / l'attimo prima
// dell'inizializzazione, e un 10 li' falserebbe lo stato del ROM.
#define DL2_VITE_FACILE   10
#define DL2_VITE_NORMALE  5
static volatile bool g_dl2_facile = true;    // lo legge anche il task video

static volatile uint32_t g_hud_score  = 0;   // gia' diviso: quello da mostrare
static volatile int      g_hud_level  = 0;
static volatile int      g_hud_lives  = 0;   // letto dalla RAM, non dal testo
static volatile int      g_hud_credit = 0;
static volatile int      g_hud_ingame = 0;
static volatile int      g_hud_played = 0;   // almeno una partita giocata -> "GAME OVER"

enum { TL_ALTRO = 0, TL_LEVEL, TL_LIVES, TL_CREDIT, TL_MARQUEE };

// Classifica una riga dell'overlay. NIENTE effetti collaterali: la usano sia il
// core dell'emulazione (per aggiornare i valori) sia il task video (per sapere
// se saltare la riga), e devono essere sempre d'accordo.
static int dl2_text_class(const char *s, int *val)
{
    while (*s == ' ') s++;
    if (!*s) return TL_ALTRO;

    // --- marquee del game over ---
    // Scorre un carattere alla volta, quindi arriva in decine di frammenti
    // ('ERT 1 COIN', 'R  9 LIVES', 'LIVES.    ', ...): si riconoscono dai pezzi
    // di parola che NESSUNA riga buona contiene. ⚠️ Non basta cercare '.': lo
    // contengono anche ' BLUTH CO.' e '   CORP.  ' del titolo, che vanno tenuti.
    if (strstr(s, "INSERT") || strstr(s, "FOR")   || strstr(s, "(S)") ||
        strstr(s, "N(S")    || strstr(s, "IN(S")  || strstr(s, "OIN(S") ||
        strstr(s, "LIVES.") || strstr(s, "IVES.") || strstr(s, "VES.") ||
        strstr(s, "ES."))
        return TL_MARQUEE;
    // coda del marquee: frammenti cortissimi fatti solo di 'S' e '.'
    {
        int only_tail = 1, has_dot = 0;
        for (const char *p = s; *p; p++) {
            if (*p == '.') has_dot = 1;
            else if (*p != 'S' && *p != ' ') { only_tail = 0; break; }
        }
        if (only_tail && has_dot) return TL_MARQUEE;
    }

    if (!strncmp(s, "LEVEL", 5))  { if (val) *val = atoi(s + 5); return TL_LEVEL;  }
    if (!strncmp(s, "CREDIT", 6)) { if (val) *val = atoi(s + 6); return TL_CREDIT; }

    // "8    LIVES" / "1     LIFE" — la tabella record ('9 WBG   13') comincia
    // anch'essa con una cifra, ma non contiene LIVES/LIFE, quindi non collide.
    if (*s >= '0' && *s <= '9' && (strstr(s, "LIVES") || strstr(s, "LIFE"))) {
        if (val) *val = atoi(s);
        return TL_LIVES;
    }
    return TL_ALTRO;
}

// Aggiorna i valori dell'HUD. Gira sul core dell'emulazione, dentro ldp_write.
static void dl2_hud_on_text(const char *s)
{
#if DL2_HUD
    int v = 0;
    switch (dl2_text_class(s, &v)) {
    case TL_LEVEL:  g_hud_level = v; g_hud_ingame = 1; g_hud_played = 1; break;
    // le vite NON si prendono da qui (il ROM le annuncia solo dopo una morte):
    // il valore arriva dalla RAM. Questo caso serve solo a sapere che la partita
    // e' finita, e a far sopprimere la riga dal task video.
    case TL_LIVES:  if (!v) g_hud_ingame = 0;                            break;
    case TL_CREDIT: g_hud_credit = v;                                    break;
    default: break;
    }
#else
    (void)s;
#endif
}

// Coda RX verso il ROM. INDISPENSABILE: l'8250 ha UN SOLO registro di
// ricezione. Spedendo i 5 byte della Status Inquiry tutti insieme si
// sovrascrivono e il ROM stampa "FAULT AT / LOCATION / SONY: 9001".
// (Bug gia' preso e risolto nell'harness offline: non ripeterlo.)
static uint8_t  rxq[256];
static volatile uint16_t rxq_head, rxq_tail;

static void rx_flush(void) {
    while (rxq_head != rxq_tail && vxtu_uart_ready(ldp.uart))
        vxtu_uart_write(ldp.uart, rxq[rxq_head++ & 0xFF]);
}
static void ldp_tx(uint8_t b) { rxq[rxq_tail++ & 0xFF] = b; rx_flush(); }
static void ldp_ack(void)     { ldp_tx(0x0A); }

static void ldp_write(uint8_t v) {
    // --- text overlay (prefisso 0x80) ---
    if (ldp.tmode == 1) {
        if (v == 0x00)      ldp.tmode = 2;
        else if (v == 0x01) { ldp.tmode = 4; ldp.tn = 0; ldp.tn_total = 0; ldp.tline = 0; }
        else if (v == 0x02) ldp.tmode = 3;
        else                ldp.tmode = 0;
        return;
    }
    // 0x80 0x00 <X> <Y> <mode>: posizione del blocco di testo. In M1 i 3 byte
    // venivano buttati; servono per mettere il testo DOVE lo vuole il gioco
    // (titolo in alto, INSERT COIN / LEVEL / prompt mosse piu' in basso).
    if (ldp.tmode == 2) {
        static int n;
        if (n == 0)      ldp.tx = v;
        else if (n == 1) ldp.ty = v;
        if (++n >= 3) { n = 0; ldp.tmode = 0; }
        return;
    }
    if (ldp.tmode == 3) { ldp.tmode = 0; return; }
    if (ldp.tmode == 4) {
        if (v == 0x00 || v == 0x0A || v == 0x14) ldp.tline = v / 10;
        else if (v == 0x1A) {
            ldp.tbuf[ldp.tn] = 0;
            // CANCELLA TUTTE LE RIGHE: una stringa di piu' di 20 spazi non e' del
            // testo, e' il modo in cui il ROM pulisce l'overlay (daphne ldp1000.cpp).
            // ⚠️ SENZA QUESTO le righe restano incollate sopra il filmato: verificato
            // sul simulatore offline 2026-07-18, il ROM manda "TEXT ON" + 31 SPAZI
            // su riga 0 prima di ogni cambio schermata (attract, INSERT COIN, LEVEL).
            // Il conteggio va fatto sui byte RICEVUTI (tn_total), non su tbuf che e'
            // troncato a 23: 31 spazi troncati a 23 sono comunque > 20, ma il margine
            // non va lasciato al caso.
            bool all_spaces = true;
            for (int i = 0; i < ldp.tn; i++) if (ldp.tbuf[i] != ' ') { all_spaces = false; break; }
            if (all_spaces && ldp.tn_total > 20) {
                memset(ldp.text, 0, sizeof ldp.text);
            } else {
                int l = ldp.tline; if (l < 0 || l > 2) l = 0;
                strncpy(ldp.text[l], ldp.tbuf, sizeof(ldp.text[0]) - 1);
                ldp.text[l][sizeof(ldp.text[0]) - 1] = 0;
                // ⚠️ i valori si prendono da tbuf (la riga COMPLETA), non da
                // ldp.text[] che e' troncato a 11 caratteri: 'CREDIT   1' ci sta,
                // ma non c'e' margine e il numero e' proprio in fondo.
                dl2_hud_on_text(ldp.tbuf);
            }
            g_text_seq = g_text_seq + 1;        // sveglia il task video (no ++ su volatile)
            ldp.tmode = 0;
        } else if (v >= 0x20) {
            ldp.tn_total++;
            if (ldp.tn < (int)sizeof(ldp.tbuf) - 1) ldp.tbuf[ldp.tn++] = (char)v;
        }
        return;
    }

    if (v >= 0x30 && v <= 0x39) {                       // cifre
        if (ldp.ndigits < 15) ldp.digits[ldp.ndigits++] = (char)v;
        ldp_ack(); return;
    }
    switch (v) {
    case 0x80: ldp.tmode = 1; return;
    // NB (traccia offline): DL2 manda TEXT ON di continuo e TEXT OFF MAI — la
    // pulizia la fa con la stringa di spazi qui sopra. Gestiamo comunque 0x82.
    case 0x81: ldp.text_on = 1; strcpy(ldp.last_cmd, "TEXT ON");  return;
    case 0x82: ldp.text_on = 0; g_text_seq = g_text_seq + 1;
               strcpy(ldp.last_cmd, "TEXT OFF"); return;
    case 0x56: ldp.ndigits = 0; ldp.pending = 0; ldp.repeat_to = 0; ldp_ack();
               strcpy(ldp.last_cmd, "CLEAR"); return;
    case 0x43: ldp.pending = 1; ldp.ndigits = 0; ldp_ack();
               strcpy(ldp.last_cmd, "SEARCH"); return;
    case 0x44: ldp.pending = 2; ldp.ndigits = 0; ldp_ack();
               strcpy(ldp.last_cmd, "REPEAT"); return;
    case 0x3A: ldp.state = LDP_PLAY;  ldp_ack(); strcpy(ldp.last_cmd, "PLAY");  return;
    case 0x4F: ldp.state = LDP_PAUSE; ldp_ack(); strcpy(ldp.last_cmd, "STILL"); return;
    case 0x40:                                          // Enter = esegui
        ldp_ack();
        ldp.digits[ldp.ndigits] = 0;
        if (ldp.pending == 1 && ldp.ndigits) {
            ldp.frame = atoi(ldp.digits);
            ldp.seek_target = ldp.frame;
            ldp.state = LDP_PAUSE;
            // ⛔⛔ UNA SEARCH ANNULLA IL REPEAT PENDENTE. Sul player vero e' ovvio;
            // qui mancava, e azzeravo repeat_to SOLO quando il disco lo raggiungeva.
            // CONSEGUENZA (il bug "in partita 0.9 fps / FPS 0", 2026-07-18):
            // l'attract imposta REPEAT 2101; se si infila la MONETA prima che il
            // disco arrivi a 2101, repeat_to resta 2101. La partita fa SEARCH 2177
            // + PLAY e alla prima avanzata `2178 >= 2101` -> STOP IMMEDIATO: il
            // disco si pianta sul primo frame del gioco. L'attract funzionava
            // benissimo (li' il repeat serve davvero) -> "rotto solo in gameplay".
            // Provato sulla traccia del simulatore: REPEAT 02101 a 74.66s, moneta
            // a 77.46s col disco a ~805, poi SEARCH 2177 a 86.52s.
            ldp.repeat_to = 0;
            ldp_tx(0x01);                               // search completata
        } else if (ldp.pending == 2 && ldp.ndigits) {
            ldp.repeat_to = atoi(ldp.digits);
        }
        ldp.pending = 0; ldp.ndigits = 0;
        return;
    case 0x60: {                                        // Addr Inq
        char b[8]; snprintf(b, sizeof b, "%05d", ldp.frame);
        for (int i = 0; i < 5; i++) ldp_tx((uint8_t)b[i]);
        return;
    }
    case 0x67:                                          // Status Inq
        ldp_tx(0x80); ldp_tx(0x00); ldp_tx(0x10); ldp_tx(0x00);
        ldp_tx(ldp.state == LDP_PAUSE ? 0x20 : (ldp.state == LDP_PLAY ? 0x01 : 0x00));
        return;
    default:
        ldp_ack(); return;
    }
}

static void uart_data_cb(struct vxt_peripheral *p, vxt_byte data, void *ud) {
    (void)p; (void)ud; ldp_write(data);
}
static void uart_ready_cb(struct vxt_peripheral *p, void *ud) {
    (void)p; (void)ud; rx_flush();          // il ROM ha letto: manda il prossimo
}

// ------------------------------ porta 0x201 (input) e 0x202 (EEPROM + monete)
static volatile uint8_t in_201 = 0xFF;      // ATTIVO BASSO
static volatile uint8_t in_202 = 0x01;      // ATTIVO ALTO + bit0 = dato EEPROM
// latch della moneta: armato dalla pressione, azzerato quando il ROM la consuma
// (scrittura del bit 6 su 0x202). Dichiarato qui perche' serve gia' a io_out().
static bool coin_pending, coin_prev;
static uint16_t eeprom[0x100];

// ⭐ VOLUME (uguale a Dragon's Lair, vedi build_inputs() in daphne_poc.cpp).
// Finestra in cui l'overlay "VOLUME nn%" resta a schermo (0.9 s dall'ultima
// regolazione). Scritta dal core dell'emulazione (dl2_read_inputs), letta dal
// task video: volatile, come ogni stato condiviso fra i due core.
static volatile int64_t g_vol_show_us = 0;

// EEPROM National 9536: porting fedele di lair2::EEPROM_9536_write (daphne).
static uint8_t  nv_opcode = 0xFF, nv_old = 0;
static uint16_t nv_data = 0, nv_address = 0;
static int      nv_addr_count = 0, nv_bit_count = 0;

static void eeprom_write(uint8_t value) {
    const int org = 1;
    if (value & 0x04) {                                  // CS alto
        if ((value & 0x02) && !(nv_old & 0x02)) {        // fronte del clock
            if (nv_opcode == 0xFF) {
                nv_data = (uint16_t)((nv_data << 1) | (value & 1));
                if (nv_data & 0x04) nv_opcode = nv_data & 0x03;
            } else if (nv_addr_count < 9 - org) {
                nv_address = (uint16_t)(((nv_address << 1) | (value & 1)) & 0xFF);
                nv_addr_count++;
                in_202 = (uint8_t)((in_202 & ~1) | ((eeprom[nv_address] >> 15) & 1));
            } else if (nv_addr_count == 9 - org) {
                if (nv_opcode == 2) {                    // lettura
                    int sh = ((org + 1) * 8) - nv_bit_count - 1;
                    if (sh >= 0)
                        in_202 = (uint8_t)((in_202 & ~1) | ((eeprom[nv_address] >> sh) & 1));
                }
                if (nv_opcode == 1) {                    // scrittura
                    if (!nv_bit_count) eeprom[nv_address] = 0;
                    eeprom[nv_address] = (uint16_t)((eeprom[nv_address] << 1) | (value & 1));
                    in_202 |= 1;
                }
                nv_bit_count++;
            }
        }
    } else {
        nv_opcode = 0xFF; nv_address = 0; nv_data = 0;
        nv_bit_count = 0; nv_addr_count = 0;
    }
    nv_old = value;
}

struct dl2io { int unused; };

static vxt_byte io_in(struct dl2io *d, vxt_word port) {
    (void)d; return (port == 0x201) ? in_201 : in_202;
}
static void io_out(struct dl2io *d, vxt_word port, vxt_byte data) {
    (void)d;
    if (port != 0x202) return;
    if (data & 0x40) {                                   // il ROM consuma le monete
        in_202 &= (uint8_t)~0x3C;
        coin_pending = false;                            // latch servito: una sola moneta
    }
    eeprom_write(data);
}
static vxt_error io_install(struct dl2io *d, vxt_system *s) {
    vxt_system_install_io(s, VXT_GET_PERIPHERAL(d), 0x201, 0x202);
    return VXT_NO_ERROR;
}
static const char *io_name(struct dl2io *d) { (void)d; return "DL2 input + EEPROM"; }

static struct vxt_peripheral *dl2io_create(vxt_allocator *alloc)
VXT_PERIPHERAL_CREATE(alloc, dl2io, {
    PERIPHERAL->install = &io_install;
    PERIPHERAL->name    = &io_name;
    PERIPHERAL->io.in   = &io_in;
    PERIPHERAL->io.out  = &io_out;
})

// ------------------------------------------------------------------- input
// Gamepad -> porte DL2. Mappa da lair2.cpp: 0x201 attivo BASSO
//   b0 UP  b1 DOWN  b2 LEFT  b3 RIGHT  b4 START1  b5 START2  b6 SWORD  b7 SERVICE
// COIN sta invece su 0x202 bit2, attivo ALTO.
#define B_LEFT 0x01
#define B_RIGHT 0x02
#define B_UP   0x04
#define B_DOWN 0x08
#define B_FIRE 0x10
#define B_START 0x20
#define B_COIN 0x40

static uint32_t start_hold_until;

static void dl2_read_inputs(void) {
    uint8_t b = bt_get_buttons();
    uint32_t now = millis();
    uint8_t v = 0xFF;

    // ⭐ VOLUME: COIN + SU/GIU, esattamente come in Dragon's Lair
    // (daphne_poc.cpp:436). Anche qui il meccanismo generico "COIN tenuto 2 s"
    // di input_bt.cpp e' disattivato da bt_set_dl_mode(true), perche' su questi
    // due giochi il COIN e' un input di GIOCO (il credito) e non un modificatore.
    // Mentre si regola, SU/GIU non devono arrivare al ROM: sono le direzioni con
    // cui si muove Dirk, e una mossa involontaria in partita lo ammazza.
    bool coin = (b & B_COIN) != 0;
    static bool     coin_vol_used = false;
    static int64_t  vol_last = 0;
    if (coin && (b & (B_UP | B_DOWN))) {
        int64_t now_us = esp_timer_get_time();
        if (now_us - vol_last > 160000) {             // auto-ripetizione ~160 ms
            audio_pce_vol_step((b & B_UP) ? +1 : -1); // I2C ~1 ms: qui si puo',
            vol_last = now_us;                        // nel task audio NO (32 kHz)
        }
        coin_vol_used = true;
        g_vol_show_us = now_us + 900000;              // overlay per 0.9 s
        b &= (uint8_t)~(B_UP | B_DOWN);               // niente mossa mentre regoli
    } else if (!coin) {
        vol_last = 0;
    }

    if (b & B_UP)    v &= ~0x01;
    if (b & B_DOWN)  v &= ~0x02;
    if (b & B_LEFT)  v &= ~0x04;
    if (b & B_RIGHT) v &= ~0x08;
    if (b & B_FIRE)  v &= ~0x40;                 // SWORD

    // Anti-sfarfallio su START e COIN: il ROM li campiona su piu' letture
    // consecutive e un solo report perso del Bluetooth azzera il conteggio
    // (stessa lezione di Space Ace). START va tenuto ~1 s perche' il gioco
    // parta: verificato offline, con 0.3 s il ROM non lo registra.
    if (b & B_START) start_hold_until = now + 1200;
    if (now < start_hold_until) v &= ~0x10;      // START1

    // MONETA = LATCH, non un impulso a tempo. Prima la tenevo premuta 400 ms
    // fissi: sbagliato in due modi opposti.
    //  - se il ROM ci mette di piu' a leggerla, la moneta si PERDE;
    //  - se la legge subito (misurato: 0.03 s) io continuo a riasserire il bit
    //    per i restanti ~370 ms, e il ROM puo' contare PIU' monete con una sola
    //    pressione.
    // Il gettoniere vero arma un latch che il ROM legge e azzera: qui uguale.
    // Una pressione = esattamente una moneta, consegnata quando il ROM la vuole.
    // ⚠️ Il latch si arma sul RILASCIO, non piu' sulla pressione: il COIN e' anche
    // il modificatore del volume, e sul FRONTE non si puo' ancora sapere se sara'
    // un tap (credito) o un COIN+SU/GIU (regolazione). Stessa scelta di DL
    // (daphne_poc.cpp:452). Ritardo aggiuntivo = la durata della pressione.
    if (!coin && coin_prev) {
        if (coin_vol_used) audio_pce_vol_save();       // regolato: persisti in NVS
        else               coin_pending = true;        // tap secco = una moneta
        coin_vol_used = false;
    }
    coin_prev = coin;
    if (coin_pending) in_202 |= 0x04;                  // COIN1 (attivo alto)

    in_201 = v;
}

// ------------------------------------------------------------------ overlay
// REGOLA: ogni buffer scritto dalla CPU e letto in DMA dal pannello o sta in
// RAM INTERNA o vuole un esp_cache_msync. In PSRAM senza writeback il blit
// legge dati vecchi = righe che spariscono (lezione della schermata difficolta'
// di Space Ace). Qui si alloca INTERNA.
static void dl2_text(int x, int y, const char *s, uint16_t fg, int scale) {
    int len = strlen(s);
    if (len <= 0) return;
    int w = len * 8 * scale, h = 8 * scale;
    uint16_t *bm = (uint16_t *)heap_caps_malloc(w * h * 2, MALLOC_CAP_INTERNAL);
    if (!bm) return;
    memset(bm, 0, w * h * 2);
    for (int i = 0; i < len; i++) {
        unsigned c = (unsigned char)s[i];
        if (c < 0x20 || c > 0x7E) c = 0x20;
        const uint8_t *g = FONT8X8[c - 0x20];
        for (int ry = 0; ry < 8; ry++)
            for (int rx = 0; rx < 8; rx++)
                if (g[ry] & (1 << rx))
                    for (int sy = 0; sy < scale; sy++)
                        for (int sx = 0; sx < scale; sx++)
                            bm[(ry*scale+sy)*w + i*8*scale + rx*scale + sx] = fg;
    }
    lcd.lcd_draw_bitmap(x, y, x + w, y + h, bm);
    heap_caps_free(bm);
}

static void dl2_text_center(int y, const char *s, uint16_t fg, int scale)
{
    int n = (int)strlen(s);
    int x = (LCD_H_RES - n * 8 * scale) / 2; if (x < 0) x = 0;
    dl2_text(x, y, s, fg, scale);
}

// ============================================================ M2 — VIDEO
// Il ROM comanda il player (SEARCH/PLAY): noi mostriamo il frame laserdisc che
// il player "ha sotto la testina". I dati sono su SD in /sdcard/dl2/, un file
// per clip (<clip>.mjpg + .idx), esattamente come Dragon's Lair -> la pipeline
// e' copiata da daphne_poc.cpp (cache LRU di handle aperti), NON da ace_hw.cpp
// che usa segmenti a lunghezza fissa: DL2 e' per-clip.
//
// ⚠️ MAPPA FRAME -> CLIP: il pack ha TRE framerate diversi (misurati su tutti i
// 213 file, non dedotti): 209 clip a 23.976, 1 a 29.97 (l'ATTRACT!), 2 a 47.95.
// Il rapporto e' quindi PER CLIP: un rapporto globale 4/5 desincronizzerebbe
// proprio l'attract = la prima cosa che si vede accendendo il cabinato.
//   clip   = ultimo con ld_start <= frame_LD        (ricerca binaria su dl2.meta)
//   indice = round((frame_LD - ld_start) * (fps_n/fps_d) / (30000/1001))
// Formula gia' validata offline su 346 frame realmente cercati dal ROM (346/346).
#if DL2_HW_JPEG

typedef struct {
    int32_t   ld_start;      // primo frame laserdisc coperto da questo clip
    int32_t   nfr;           // frame nel .mjpg
    int32_t   fps_n, fps_d;  // framerate DI QUESTO clip
    char      name[16];      // "dl2-00721"
    uint32_t *pairs;         // nfr x (off,len) dentro <name>.mjpg — PSRAM, lazy
    uint8_t   bad;           // .idx mancante/corrotto: non ritentare mai
} dl2_clip_t;

static dl2_clip_t g_clip[DL2_MAX_CLIPS];
static int        g_nclip = 0;

static jpeg_decoder_handle_t g_jpgd    = nullptr;
static jpeg_decode_cfg_t     g_dcfg;
static uint8_t  *g_out_buf = nullptr;   // (l'ingresso e' il doppio buffer g_inbuf[])

#if DL2_FPSMETER
// ---- CRONOMETRO PER STADIO del pipeline video (microsecondi nel secondo) ----
// Dichiarati qui in alto perche' li scrivono DUE task: SK/RD il lettore, il resto
// il task video. esp_timer_get_time() legge un contatore hardware: costa
// pochissimo (≠ heap_caps_*, che invece non va MAI messa in un render).
static uint32_t g_t_sk, g_t_sd, g_t_jpg, g_t_swp, g_t_blt;
#endif
static size_t    g_out_alloc = 0;
static int       g_ox = 0, g_oy = 0;

// ---- dl2.meta: righe "frame_LD_iniziale clip nframes fps_num fps_den" ----
static bool dl2_load_meta(void)
{
    FILE *f = fopen("/sdcard/dl2/dl2.meta", "r");
    if (!f) return false;
    char line[128];
    while (g_nclip < DL2_MAX_CLIPS && fgets(line, sizeof line, f)) {
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') continue;
        dl2_clip_t c;
        memset(&c, 0, sizeof c);
        char nm[32];
        if (sscanf(line, "%d %31s %d %d %d",
                   (int *)&c.ld_start, nm, (int *)&c.nfr,
                   (int *)&c.fps_n, (int *)&c.fps_d) != 5) continue;
        if (c.nfr <= 0 || c.fps_n <= 0 || c.fps_d <= 0) continue;
        strncpy(c.name, nm, sizeof(c.name) - 1);
        g_clip[g_nclip++] = c;
    }
    fclose(f);
    return g_nclip > 0;
}

// ultimo clip con ld_start <= f (ricerca binaria; dl2.meta e' ordinata: verificato)
static int dl2_find_clip(int f)
{
    if (g_nclip <= 0 || f < g_clip[0].ld_start) return -1;
    int lo = 0, hi = g_nclip - 1;
    while (lo < hi) {
        int mid = (lo + hi + 1) >> 1;
        if (g_clip[mid].ld_start <= f) lo = mid; else hi = mid - 1;
    }
    return lo;
}

// frame laserdisc -> indice dentro il clip. int64: (2600 * 48000 * 1001) sfora i 32 bit.
static int dl2_local_index(const dl2_clip_t *c, int f)
{
    int64_t d = (int64_t)f - c->ld_start; if (d < 0) d = 0;
    int64_t num = d * c->fps_n * DISC_FPS_D;
    int64_t den = (int64_t)c->fps_d * DISC_FPS_N;
    int     ix  = (int)((num + den / 2) / den);          // round, non floor
    if (ix < 0) ix = 0;
    if (ix >= c->nfr) ix = c->nfr - 1;
    return ix;
}

// .idx caricato alla PRIMA richiesta del clip e tenuto per sempre (PSRAM).
// Tutti insieme sarebbero 35930*8 = 281 KB: caricarli al boot costerebbe 212
// fopen su una directory da 637 file, e l'avvio del ROM e' gia' lento di suo.
static bool dl2_clip_idx(dl2_clip_t *c)
{
    if (c->pairs) return true;
    if (c->bad)   return false;
    char p[64];
    snprintf(p, sizeof p, "/sdcard/dl2/%s.idx", c->name);
    FILE *f = fopen(p, "rb");
    if (!f) { c->bad = 1; return false; }
    uint32_t nfr = 0;
    if (fread(&nfr, 4, 1, f) != 1 || nfr == 0 || nfr > 4096) {
        fclose(f); c->bad = 1; return false;
    }
    uint32_t *pr = (uint32_t *)heap_caps_malloc((size_t)nfr * 8, MALLOC_CAP_SPIRAM);
    if (!pr || fread(pr, 8, nfr, f) != nfr) {
        if (pr) heap_caps_free(pr);
        fclose(f); c->bad = 1; return false;
    }
    fclose(f);
    if ((int)nfr < c->nfr) c->nfr = (int)nfr;   // l'.idx vero vince su dl2.meta
    c->pairs = pr;
    return true;
}

// ---- cache LRU di .mjpg APERTI ----
// Senza, ogni cambio clip rifa la fopen, che su SD scandisce la directory (637
// file in /dl2) = freeze di secondi. Stessa cura di DL (OpenCache) e Space Ace.
// VINCOLO: max_files = 12 in sd_rom.cpp; qui ne teniamo aperti 4 (audio = M3).
static FILE     *g_ocf[DL2_OC_N];
static int       g_ocw[DL2_OC_N];
static uint32_t  g_ocu[DL2_OC_N], g_octick;
// posizione corrente dentro il file, per NON rifare la fseek quando la lettura e'
// gia' sequenziale (vedi dl2_show). -1 = sconosciuta.
static long      g_ocoff[DL2_OC_N];

// ⚠️ CHIAMATA SOLO DAL TASK LETTORE. Le FILE* di questa cache non sono
// thread-safe: se il task video le usasse in parallelo si corromperebbe la
// posizione nel file. Tutto cio' che tocca la SD sta nel lettore.
// ritorna l'INDICE della slot (non il FILE*): serve anche g_ocoff. -1 = errore.
static int dl2_open_mjpg(int ci)
{
    g_octick++;
    for (int i = 0; i < DL2_OC_N; i++)
        if (g_ocf[i] && g_ocw[i] == ci) { g_ocu[i] = g_octick; return i; }
    int lru = 0;                                  // miss: slot libera, altrimenti LRU
    for (int i = 0; i < DL2_OC_N; i++) {
        if (!g_ocf[i]) { lru = i; break; }
        if (g_ocu[i] < g_ocu[lru]) lru = i;
    }
    if (g_ocf[lru]) fclose(g_ocf[lru]);
    char p[64];
    snprintf(p, sizeof p, "/sdcard/dl2/%s.mjpg", g_clip[ci].name);
    g_ocf[lru]   = fopen(p, "rb");
    g_ocw[lru]   = g_ocf[lru] ? ci : -1;
    g_ocu[lru]   = g_octick;
    g_ocoff[lru] = -1;                            // posizione ancora sconosciuta
    return g_ocf[lru] ? lru : -1;
}

// ============================ LETTORE ASINCRONO (doppio buffer)
// MISURATO: la lettura di un frame costa ~14 ms su un budget di 33, ma i frame
// pesano in media 20 KB = 0.63 MB/s a 29.97 fps, mentre la SD ne dà ~1.5 MB/s.
// LA BANDA BASTA: il problema era che i 14 ms stavano IN FILA con decodifica
// (5.2 ms) e byte-swap (11.6 ms), e durante la lettura la CPU aspetta il DMA
// senza fare niente. Leggendo il frame SUCCESSIVO mentre si decodifica quello
// corrente, il percorso critico diventa max(14, 17.6) invece della somma.
// Il lettore ha priorita' PIU' ALTA del task video ma sta quasi sempre bloccato
// sull'I/O, quindi non lo affama: parte, lancia la lettura, si blocca, e il task
// video riprende a decodificare.
static uint8_t          *g_inbuf[2];
static int               g_rd_slot;          // buffer che il lettore sta riempiendo
static volatile int      g_rd_ci, g_rd_ix;
static volatile uint32_t g_rd_len;           // byte letti (0 = errore)
static bool              g_rd_busy;          // c'e' una richiesta in volo
static SemaphoreHandle_t g_rd_go, g_rd_done;

// legge un frame dal .mjpg nel buffer indicato. SOLO dal task lettore.
static uint32_t dl2_read_frame(int ci, int ix, uint8_t *dst)
{
    if (ci < 0 || ci >= g_nclip) return 0;
    dl2_clip_t *c = &g_clip[ci];
    if (!c->pairs || ix < 0 || ix >= c->nfr) return 0;
    int sl = dl2_open_mjpg(ci);
    if (sl < 0) return 0;
    uint32_t off = c->pairs[2 * ix], len = c->pairs[2 * ix + 1];
    if (!len || len > DL2_IN_BUF_MAX) return 0;
#if DL2_FPSMETER
    int64_t t_a = esp_timer_get_time();
#endif
    // niente fseek se siamo gia' nel punto giusto: i frame sono CONTIGUI, quindi
    // in riproduzione normale la posizione e' gia' quella del frame successivo.
    if (g_ocoff[sl] != (long)off) fseek(g_ocf[sl], (long)off, SEEK_SET);
#if DL2_FPSMETER
    int64_t t_s = esp_timer_get_time(); g_t_sk += (uint32_t)(t_s - t_a);
#endif
    if (fread(dst, 1, len, g_ocf[sl]) != len) { g_ocoff[sl] = -1; return 0; }
    g_ocoff[sl] = (long)off + (long)len;
    esp_cache_msync(dst, len, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
#if DL2_FPSMETER
    g_t_sd += (uint32_t)(esp_timer_get_time() - t_s);
#endif
    return len;
}

static void dl2_reader_task(void *arg)
{
    (void)arg;
    for (;;) {
        xSemaphoreTake(g_rd_go, portMAX_DELAY);
        g_rd_len = dl2_read_frame(g_rd_ci, g_rd_ix, g_inbuf[g_rd_slot]);
        xSemaphoreGive(g_rd_done);
    }
}

static void dl2_rd_request(int ci, int ix, int slot)
{
    g_rd_ci = ci; g_rd_ix = ix; g_rd_slot = slot; g_rd_busy = true;
#if DL2_ASYNC_READ
    xSemaphoreGive(g_rd_go);
#else
    g_rd_len = dl2_read_frame(ci, ix, g_inbuf[slot]);   // sincrona: legge subito
#endif
}
// true  = la richiesta in volo e' COMPLETATA (g_rd_len valido)
// false = non c'era nulla in volo, oppure non e' ancora pronta.
//
// ⛔⛔ REGOLA CHE COSTA CARA SE SI SBAGLIA: in timeout la richiesta resta IN VOLO
// (g_rd_busy resta true) e il chiamante NON deve emetterne un'altra. La prima
// versione tornava e basta, il chiamante rilanciava, e i due semafori restavano
// sfasati PER SEMPRE: da li' in poi ogni frame andava in timeout = 2 attese per
// frame = **0.9 fps**, un freeze permanente causato proprio dalla rete di
// sicurezza messa per evitare un freeze. Misurato sul device 2026-07-18.
static uint32_t g_rd_timeouts = 0;

// ⭐ CONTATORI DI FALLIMENTO di dl2_show(). FPS esattamente 0 con emulazione a
// 1181 kHz, player in PLAY e task video vivo significa una cosa sola: dl2_show
// viene chiamata e RITORNA FALSE ogni volta. Ha quattro modi di fallire e a
// distanza non ho modo di sapere quale sia: quindi li conto tutti e li metto a
// schermo, invece di provarne uno a caso (ne ho gia' sbagliati troppi).
//   EI = .idx non caricabile (fopen/fread/malloc falliti -> clip marcato bad)
//   EX = indice frame fuori dal clip
//   ER = lettura del frame fallita (len 0)
//   ED = jpeg_decoder_process ha rifiutato il frame
static uint32_t g_e_idx, g_e_range, g_e_read, g_e_dec;

static bool dl2_rd_wait(void)
{
    if (!g_rd_busy) return false;
#if !DL2_ASYNC_READ
    g_rd_busy = false; return true;              // sincrona: il dato c'e' gia'
#else
    // timeout LARGO: e' solo una rete di emergenza (lettore mai partito o morto),
    // non un limite di prestazioni. Una fopen su /dl2 (637 file) puo' essere lenta
    // se casca insieme a quella dell'audio, e non deve contare come guasto.
    if (xSemaphoreTake(g_rd_done, pdMS_TO_TICKS(2000)) != pdTRUE) {
        g_rd_timeouts++;
        return false;                    // ⚠️ g_rd_busy RESTA true: ancora in volo
    }
    g_rd_busy = false;
    return true;
#endif
}

// ============================================ M3 — AUDIO
#if DL2_AUDIO
// ---- 1. PC SPEAKER ----
// libvxt chiama questa callback SOLO quando la porta 0x61 cambia stato (non per
// campione), passando la frequenza del canale 2 del PIT. Ce la teniamo e l'onda
// quadra la generiamo noi con un accumulatore INTERO: `vxtu_ppi_generate_sample`
// avrebbe fatto una divisione double PER OGNI CAMPIONE (32000 al secondo), e sul
// P4 i double sono software — vedi la lezione del PIT.
static volatile uint32_t g_spk_hz = 0;

static void dl2_speaker_cb(struct vxt_peripheral *p, double hz, void *ud)
{
    (void)p; (void)ud;
    g_spk_hz = (hz > 20.0 && hz < 20000.0) ? (uint32_t)hz : 0;
}

// ---- 2. MUSICA/VOCE DELLA SCENA (<clip>.pcm) ----
// Un .pcm per clip, s16le stereo 32 kHz. Il campione corrispondente al frame
// locale `ix` del clip si ricava dal FPS DI QUEL CLIP (il pack ne ha tre diversi):
//     sample = ix * fps_den * 32000 / fps_num
#define DL2_AC_N   4              // .pcm tenuti aperti (LRU)
#define DL2_APF_N  4096           // campioni di prefetch = 128 ms @32kHz = 16 KB

typedef struct { int ci; FILE *fp; long off; uint32_t lru; } dl2_aslot_t;
static dl2_aslot_t g_a[DL2_AC_N];
static uint32_t    g_a_tick;
static uint8_t     g_a_none[DL2_MAX_CLIPS];   // clip senza .pcm: non ritentare la fopen

static int16_t *g_apf;                        // buffer di prefetch
static int      g_apf_ci  = -1;               // clip a cui appartiene
static int64_t  g_apf_pos = -1;               // primo campione contenuto
static int      g_apf_len;

static inline int64_t dl2_frame_to_sample(const dl2_clip_t *c, int ix)
{
    if (ix < 0) ix = 0;
    return (int64_t)ix * c->fps_d * 32000 / c->fps_n;
}

// slot del .pcm del clip (aprendolo se serve). nullptr = niente audio per quel clip.
static dl2_aslot_t *dl2_apcm_get(int ci)
{
    if (ci < 0 || ci >= g_nclip || g_a_none[ci]) return nullptr;
    for (int i = 0; i < DL2_AC_N; i++)
        if (g_a[i].fp && g_a[i].ci == ci) { g_a[i].lru = ++g_a_tick; return &g_a[i]; }
    int vi = 0;
    for (int i = 0; i < DL2_AC_N; i++) {
        if (!g_a[i].fp) { vi = i; break; }
        if (g_a[i].lru < g_a[vi].lru) vi = i;
    }
    dl2_aslot_t *s = &g_a[vi];
    if (s->fp) { fclose(s->fp); s->fp = nullptr; }
    char p[64];
    snprintf(p, sizeof p, "/sdcard/dl2/%s.pcm", g_clip[ci].name);
    FILE *f = fopen(p, "rb");
    if (!f) { g_a_none[ci] = 1; return nullptr; }   // una fopen fallita costa uno
    s->fp = f; s->ci = ci; s->off = 0;              // scan directory: MAI in loop
    s->lru = ++g_a_tick;
    return s;
}

// ⚠️ BLOCCHI GROSSI, MAI 256 campioni per volta. Lezione di Space Ace: il task
// audio leggeva 1 KB ogni 8 ms e collideva col video sul lock FATFS -> underrun
// I2S (audio che gracchia) e video fermo. Il problema era la FREQUENZA degli
// accessi, non il volume. Qui si legge 16 KB ogni 128 ms: la SD si tocca 16
// volte meno e il buffer assorbe il jitter di una collisione col lettore video.
static void dl2_apcm_fetch(int ci, int64_t pos, int16_t *dst, int n)
{
    if (!g_apf) {
        g_apf = (int16_t *)heap_caps_malloc((size_t)DL2_APF_N * 4, MALLOC_CAP_INTERNAL);
        if (!g_apf) { memset(dst, 0, (size_t)n * 4); return; }
    }
    if (g_apf_ci != ci || g_apf_pos < 0 || pos < g_apf_pos || pos + n > g_apf_pos + g_apf_len) {
        dl2_aslot_t *s = dl2_apcm_get(ci);
        if (!s) { memset(dst, 0, (size_t)n * 4); return; }
        long off = (long)(pos * 4);
        if (off != s->off) { fseek(s->fp, off, SEEK_SET); s->off = off; }
        size_t got = fread(g_apf, 4, DL2_APF_N, s->fp);
        s->off += (long)got * 4;
        if (got < (size_t)DL2_APF_N)                       // oltre la fine del clip
            memset(&g_apf[2 * got], 0, ((size_t)DL2_APF_N - got) * 4);
        g_apf_ci = ci; g_apf_pos = pos; g_apf_len = DL2_APF_N;
    }
    int off = (int)(pos - g_apf_pos);
    memcpy(dst, &g_apf[2 * off], (size_t)n * 4);
}

static void dl2_audio_task(void *arg)
{
    (void)arg;
    audio_pce_begin();
    static int16_t buf[256 * 2];      // uscita mixata
    static int16_t sc[256 * 2];       // scena
    uint32_t spk_phase = 0;
    int64_t  pos = 0;
    int      pos_ci = -1;

    for (;;) {
        // --- scena: segue il frame che il ROM sta mostrando ---
        int f  = g_ld_frame;
        int ci = (f >= 0) ? dl2_find_clip(f) : -1;
        bool playing = (ldp.state == LDP_PLAY) && ci >= 0 && g_clip[ci].pairs;

#if !DL2_AUDIO_SCENE
        (void)playing; (void)pos; (void)pos_ci;
        memset(sc, 0, sizeof sc);              // bisezione: audio di scena escluso
#else
        if (!playing) {
            memset(sc, 0, sizeof sc);          // disco fermo = nessun audio di scena
            pos_ci = -1;                       // al riavvio si risincronizza
        } else {
            int64_t want = dl2_frame_to_sample(&g_clip[ci], dl2_local_index(&g_clip[ci], f));
            // risincronizza solo su cambio clip o salto vero (SEARCH); altrimenti
            // lettura sequenziale = nessun fseek per blocco
            int64_t d = pos - want; if (d < 0) d = -d;
            if (ci != pos_ci || d > 3200) { pos = want; pos_ci = ci; }
            dl2_apcm_fetch(ci, pos, sc, 256);
            pos += 256;
        }
#endif

        // --- PC speaker: onda quadra a g_spk_hz, tutto in interi ---
        uint32_t hz  = g_spk_hz;
        uint32_t inc = hz ? (uint32_t)(((uint64_t)hz << 16) / 32000) : 0;
        // il bip delle mosse (881 Hz) ha un guadagno suo, piu' basso degli altri
        // effetti. Deciso QUI, una volta per blocco da 256 campioni: dentro il
        // ciclo per-campione sarebbe lavoro ripetuto 32000 volte al secondo.
        const int32_t gain_spk = (hz >= DL2_MOVE_HZ_LO && hz <= DL2_MOVE_HZ_HI)
                                 ? DL2_GAIN_MOVE : DL2_GAIN_SPK;
        for (int i = 0; i < 256; i++) {
            int32_t spk = 0;
            if (inc) { spk_phase += inc;
                       spk = (spk_phase & 0x8000) ? DL2_SPK_AMP : -DL2_SPK_AMP; }
            // il bip e' mono (va su entrambi i canali), la scena resta STEREO
            for (int ch = 0; ch < 2; ch++) {
                int32_t v = ((int32_t)sc[2 * i + ch] * DL2_GAIN_SCENE
                             + spk * gain_spk) >> 3;
                if (v >  32767) v =  32767;
                if (v < -32768) v = -32768;
                buf[2 * i + ch] = (int16_t)v;
            }
        }
        audio_pce_write(buf, 256);        // bloccante: e' questo che scandisce i 32 kHz
    }
}
#endif // DL2_AUDIO

// ============================ AIUTI GRAFICI: FRECCIA / SPADA
// Sostituiscono il PROMPT TESTUALE che il ROM scrive ("LEFT", "SWORD"...) col
// simbolo corrispondente, nello stile di Dragon's Lair: SOLO IL CONTORNO bianco,
// niente riempimento ne' riquadro, cosi' non copre la grafica del filmato.
//
// Il ROM scrive esattamente 5 parole, sempre su riga 2 e riempite di spazi
// (misurato su una partita intera nel simulatore: SWORD 113, RIGHT 84, LEFT 70,
// DOWN 26, UP 20 su 313 mosse). NESSUNA DIAGONALE.
//
// ⚠️ La versione di DL (dl_arrow_in in daphne_poc.cpp) usa i `double` per
// normalizzare le diagonali. Qui le diagonali NON esistono, quindi e' tutto in
// INTERI: sul P4 i double sono software e questo si chiama ~18.600 volte per
// simbolo (61x61 pixel x 5 test) -> sarebbero millisecondi buttati a ogni frame.
#define DL2_MOVE_SYMBOLS 1
#if DL2_MOVE_SYMBOLS

enum { MV_NONE = 0, MV_UP, MV_DOWN, MV_LEFT, MV_RIGHT, MV_SWORD };

// la riga di testo e' una mossa? (confronto senza spazi)
static int dl2_move_of(const char *s)
{
    char w[12]; int n = 0;
    for (const char *c = s; *c && n < 11; c++) if (*c != ' ') w[n++] = *c;
    w[n] = 0;
    if (!strcmp(w, "UP"))    return MV_UP;
    if (!strcmp(w, "DOWN"))  return MV_DOWN;
    if (!strcmp(w, "LEFT"))  return MV_LEFT;
    if (!strcmp(w, "RIGHT")) return MV_RIGHT;
    if (!strcmp(w, "SWORD")) return MV_SWORD;
    return MV_NONE;
}

static inline void dl2_px(uint16_t *b, int x, int y, uint16_t c)
{ if ((unsigned)x < (unsigned)DL2_W && (unsigned)y < (unsigned)DL2_H) b[y * DL2_W + x] = c; }

// pieno della FRECCIA verso (dx,dy) — asta + punta triangolare, solo cardinali
static inline bool dl2_arrow_in(int x, int y, int R, int dx, int dy)
{
    int t = x * dx + y * dy;          // >0 = verso la punta
    int s = x * dy - y * dx;          // distanza dall'asse
    int a = s < 0 ? -s : s;
    if (t >= -R && t <= 0) return (4 * a < R);                 // asta (larga R/4)
    if (t > 0 && t <= R)   return (20 * a < 19 * (R - t));     // punta (0.95)
    return false;
}

// pieno della SPADA: lama verticale + guardia + impugnatura (come DL)
static inline bool dl2_sword_in(int x, int y, int R)
{
    if (x >= -3       && x <= 3       && y >= -R    && y <= R - 9) return true;
    if (x >= -(R - 8) && x <= (R - 8) && y >=  2    && y <= 7)     return true;
    if (x >= -6       && x <= 6       && y >= R - 9 && y <= R - 3) return true;
    return false;
}

// contorno ~2px: pixel interno che ha un vicino esterno entro 2px
static void dl2_symbol(uint16_t *b, int cx, int cy, int R, int mv, uint16_t col)
{
    int dx = 0, dy = 0;
    switch (mv) {
        case MV_UP:    dy = -1; break;
        case MV_DOWN:  dy =  1; break;
        case MV_LEFT:  dx = -1; break;
        case MV_RIGHT: dx =  1; break;
        case MV_SWORD: break;
        default: return;
    }
    for (int y = -R; y <= R; y++)
        for (int x = -R; x <= R; x++) {
            bool in = (mv == MV_SWORD) ? dl2_sword_in(x, y, R)
                                       : dl2_arrow_in(x, y, R, dx, dy);
            if (!in) continue;
            bool bd = false;
            for (int k = 1; k <= 2 && !bd; k++) {
                if (mv == MV_SWORD)
                    bd = !dl2_sword_in(x-k,y,R) || !dl2_sword_in(x+k,y,R) ||
                         !dl2_sword_in(x,y-k,R) || !dl2_sword_in(x,y+k,R);
                else
                    bd = !dl2_arrow_in(x-k,y,R,dx,dy) || !dl2_arrow_in(x+k,y,R,dx,dy) ||
                         !dl2_arrow_in(x,y-k,R,dx,dy) || !dl2_arrow_in(x,y+k,R,dx,dy);
            }
            if (bd) dl2_px(b, cx + x, cy + y, col);
        }
}
#endif // DL2_MOVE_SYMBOLS

// ---- testo font8x8 DENTRO il frame RGB565 (un solo blit, niente overlay a parte) ----
static void dl2_blit_text(uint16_t *dst, int x, int y, const char *s,
                          uint16_t fg, int SC)
{
    for (int ci = 0; s[ci]; ci++) {
        char c = s[ci]; if (c < 0x20 || c > 0x7E) c = 0x20;
        const uint8_t *g = FONT8X8[c - 0x20];
        for (int row = 0; row < 8; row++) {
            uint8_t bits = g[row];
            for (int col = 0; col < 8; col++) {
                if (!(bits & (1 << col))) continue;
                int bx = x + (ci * 8 + col) * SC, by = y + row * SC;
                for (int dy = 0; dy < SC; dy++)
                    for (int dx = 0; dx < SC; dx++) {
                        int px = bx + dx, py = by + dy;
                        if ((unsigned)px < (unsigned)DL2_W && (unsigned)py < (unsigned)DL2_H)
                            dst[py * DL2_W + px] = fg;
                    }
            }
        }
    }
}

// Posizione del text overlay: formula di daphne (ldp1000.cpp), che disegna su una
// superficie 640x480 -> qui il frame e' 800x600, cioe' 1.25x in entrambi gli assi.
//     x = 20 + TextXPos * 7
//     y = 20 + TextYPos * 5 + riga * 38
// Valori realmente usati da DL2 (misurati sul simulatore): X=0x20 sempre,
// Y=0x1E per il titolo e Y=0x2F per INSERT COIN / LEVEL / prompt delle mosse.
static inline int dl2_txt_x(void) { return (20 + ldp.tx * 7) * DL2_W / 640; }
static inline int dl2_txt_y(int line) { return (20 + ldp.ty * 5 + line * 38) * DL2_H / 480; }

#if DL2_FPSMETER
// ---- TACHIMETRO: FPS reali del video + velocita' reale dell'emulazione ----
// Aggiornato una volta al secondo dal task video. Entrambi i numeri sono
// misurati su millis(), quindi non possono mentire.
//   FPS  = frame davvero decodificati e mandati al pannello nell'ultimo secondo
//   kHz  = cicli 8088 emulati al millisecondo = migliaia di cicli al secondo
// Come si legge:
//   kHz  ~= DL2_CPU_HZ/1000 (=1180) -> la scheda tiene il clock: video a velocita' piena
//   kHz  molto sotto            -> l'emulazione non ce la fa: TUTTO rallenta in proporzione
//                                  e va abbassato DL2_CPU_HZ a quel valore
//   FPS  ~= 30 -> video a posto. FPS basso ma kHz alto -> collo di bottiglia nel VIDEO
//                                  (SD/JPEG/blit), non nell'emulazione: due cause diverse.
static char     g_meter[64] = "", g_meter2[80] = "";
static int      g_meter_frames = 0;
static uint32_t g_meter_ms = 0, g_meter_kc = 0;


static void dl2_meter_tick(bool drew)
{
    uint32_t now = millis();
    if (drew) g_meter_frames++;
    if (!g_meter_ms) { g_meter_ms = now; g_meter_kc = g_emu_kc; return; }
    uint32_t dms = now - g_meter_ms;
    if (dms < 1000) return;
    uint32_t dkc = g_emu_kc - g_meter_kc;                 // differenza a 32 bit: wrap-safe
    unsigned long khz = (unsigned long)((uint64_t)dkc * 1000 / dms);
    unsigned fps10 = (unsigned)((uint64_t)g_meter_frames * 10000 / dms);
    // millisecondi MEDI per frame di ciascuno stadio (0 se non e' passato nulla)
    int nf = g_meter_frames ? g_meter_frames : 1;
    // niente %f: sull'ESP32-Arduino le print con float restano VUOTE
    // decimi di ms: con l'arrotondamento agli interi si perdeva fino a 1 ms per
    // stadio, e su un budget di 33 ms erano 4 ms spariti dal conto
    // RIGA 1 = "chi e' fermo?". LD e lo stato del player dicono se il DISCO sta
    // avanzando: e' la domanda che separa "emulazione piantata" da "video
    // piantato", e finora non avevo modo di rispondere a distanza.
    //   EMU alto + LD che avanza + FPS basso -> guasto nel VIDEO
    //   EMU alto + LD FERMO                  -> il ROM non comanda il disco
    //   EMU basso                            -> emulazione piantata (causa a monte)
    // TO = timeout del lettore, DEVE restare 0.
    snprintf(g_meter, sizeof g_meter, " FPS %u.%u EMU%lu LD%d %s TO%lu ",
             fps10 / 10, fps10 % 10, khz, g_ld_frame,
             ldp.state == LDP_PLAY ? "PLAY" : (ldp.state == LDP_PAUSE ? "STILL" : "STOP"),
             (unsigned long)g_rd_timeouts);
    // RIGA 2 = tempi per stadio (decimi di ms) + PERCHE' dl2_show fallisce.
    // Con FPS 0 i tempi sono tutti a zero e conta solo il gruppo E*: quello che
    // cresce dice ESATTAMENTE dove si rompe, senza altri tentativi al buio.
    snprintf(g_meter2, sizeof g_meter2,
             " SK%lu RD%lu JPG%lu SW%lu BL%lu EI%lu EX%lu ER%lu ED%lu ",
             (unsigned long)(g_t_sk  / 100 / nf), (unsigned long)(g_t_sd  / 100 / nf),
             (unsigned long)(g_t_jpg / 100 / nf), (unsigned long)(g_t_swp / 100 / nf),
             (unsigned long)(g_t_blt / 100 / nf),
             (unsigned long)g_e_idx, (unsigned long)g_e_range,
             (unsigned long)g_e_read, (unsigned long)g_e_dec);
    g_meter_frames = 0; g_meter_ms = now; g_meter_kc = g_emu_kc;
    g_t_sk = g_t_sd = g_t_jpg = g_t_swp = g_t_blt = 0;
}
#endif

// decodifica il frame 'local' del clip 'ci' e lo manda al pannello
#if DL2_HUD
// La riga di stato in cima al frame: STESSA impaginazione di dl_draw_scoreboard
// in daphne_poc.cpp (x=8, y=6, scala 2, bianco), compreso il fatto che il
// VOLUME si prende la riga mentre lo stai regolando invece di sovrapporsi.
static void dl2_draw_hud(uint16_t *dst)
{
    char line[56];
    if (esp_timer_get_time() < g_vol_show_us) {
        snprintf(line, sizeof line, "VOLUME %d%%", audio_pce_vol_pct());
    } else if (g_hud_ingame) {
        snprintf(line, sizeof line, "SCORE %06lu   DIRK %d   CREDIT %02d",
                 (unsigned long)g_hud_score, g_hud_lives, g_hud_credit);
    } else if (g_hud_credit > 0) {
        snprintf(line, sizeof line, "CREDIT %02d   PRESS START", g_hud_credit);
    } else if (g_hud_played) {
        snprintf(line, sizeof line, "GAME OVER   CREDIT %02d   INSERT COIN", g_hud_credit);
    } else {
        snprintf(line, sizeof line, "CREDIT %02d   INSERT COIN", g_hud_credit);
    }
    dl2_blit_text(dst, 8, 6, line, 0xFFFF, 2);
}
#endif

static bool dl2_show(int ci, int local)
{
    if (ci < 0 || ci >= g_nclip) return false;
    dl2_clip_t *c = &g_clip[ci];
    if (!dl2_clip_idx(c))                  { g_e_idx++;   return false; }
    if (local < 0 || local >= c->nfr)      { g_e_range++; return false; }
    // ---- il frame lo porta il task lettore ----
    // Se il prefetch in volo e' proprio quello che serve, lo si aspetta (di solito
    // e' gia' finito, perche' e' stato letto mentre decodificavamo il precedente).
    // Se invece il ROM ha fatto un SEARCH e siamo saltati altrove, si butta via e
    // si rilegge: costa come prima, ma succede solo ai cambi di scena.
    // ⚠️ ORDINE OBBLIGATO: prima si porta a termine cio' che e' GIA' in volo, e
    // solo dopo si puo' chiedere altro. Mai due richieste pendenti insieme.
    int  cur  = 0;
    bool have = false;
    if (g_rd_busy) {
        int pend_ci = g_rd_ci, pend_ix = g_rd_ix, pend_slot = g_rd_slot;
        if (!dl2_rd_wait()) return false;        // non pronta: si riprova al giro dopo
        if (g_rd_len && pend_ci == ci && pend_ix == local) {
            cur = pend_slot; have = true;        // il prefetch era quello giusto
        }
    }
    if (!have) {                                 // SEARCH: il prefetch non serviva
        cur = 0;
        dl2_rd_request(ci, local, cur);
        if (!dl2_rd_wait()) return false;
    }
    uint32_t len = g_rd_len;
    if (!len) { g_e_read++; return false; }

    // Subito la richiesta del frame SUCCESSIVO nell'ALTRO buffer: da qui in poi
    // la SD lavora in parallelo alla decodifica e al byte-swap qui sotto.
    // In modalita' SINCRONA il prefetch e' dannoso (raddoppierebbe le letture),
    // quindi si salta: si torna esattamente al comportamento da 25 fps misurati.
#if DL2_ASYNC_READ
    if (local + 1 < c->nfr) dl2_rd_request(ci, local + 1, cur ^ 1);
#endif

#if DL2_FPSMETER
    int64_t t_b = esp_timer_get_time();      // la lettura ora la cronometra il lettore
#endif
    uint32_t out_len = 0;
    if (jpeg_decoder_process(g_jpgd, &g_dcfg, g_inbuf[cur], len,
                             g_out_buf, g_out_alloc, &out_len) != ESP_OK) {
        g_e_dec++; return false;
    }
    esp_cache_msync(g_out_buf, (size_t)DL2_W * DL2_H * 2, ESP_CACHE_MSYNC_FLAG_DIR_M2C);
#if DL2_FPSMETER
    int64_t t_c = esp_timer_get_time(); g_t_jpg += (uint32_t)(t_c - t_b);
#endif

    // ---- le 3 righe dell'overlay LDP-1450, disegnate DENTRO il frame ----
    // E' qui che DL2 mostra titolo, INSERT COIN, LEVEL/LIVES e — cosa che ci
    // interessa molto — il PROMPT DELLA MOSSA ("LEFT", "SWORD"...). Essendo
    // ROM-driven, le frecce-aiuto sono gratis: le disegna il gioco stesso.
    if (ldp.text_on) {
        char l[16];
        for (int i = 0; i < 3; i++) {
            strncpy(l, ldp.text[i], sizeof l - 1);   // copia locale: le scrive l'altro core
            l[sizeof l - 1] = 0;
            if (!l[0]) continue;
#if DL2_MOVE_SYMBOLS
            // se la riga E' una mossa, al suo posto va il SIMBOLO (stile DL).
            // Le altre righe (LEVEL, LIVES, CREDIT, titolo...) restano testo.
            // NORMALE: niente aiuti -> la riga-mossa non si disegna per niente.
            int mv = dl2_move_of(l);
            if (mv != MV_NONE) {
                if (g_dl2_facile)
                    dl2_symbol((uint16_t *)g_out_buf, DL2_W / 2, DL2_H - 74, 30, mv, 0xFFFF);
                continue;
            }
#endif
#if DL2_HUD
            // LEVEL / n LIVES / CREDIT n e il marquee "INSERT ... COIN(S)" non
            // si disegnano piu' in mezzo al filmato: quei valori sono nell'HUD.
            // Titolo, tabella record e iniziali (TL_ALTRO) restano come sono.
            if (dl2_text_class(l, NULL) != TL_ALTRO) continue;
#endif
            dl2_blit_text((uint16_t *)g_out_buf, dl2_txt_x(), dl2_txt_y(i),
                          l, 0xFFFF, DL2_TX_SCALE);
        }
    }
#if DL2_HUD
    dl2_draw_hud((uint16_t *)g_out_buf);
#endif
#if DL2_OVERLAY
    {
        char d[48];
        snprintf(d, sizeof d, "LD %d  %s  %s/%d", g_ld_frame,
                 ldp.state == LDP_PLAY ? "PLAY" : "STILL", c->name, local);
        dl2_blit_text((uint16_t *)g_out_buf, 8, 6, d, 0x07E0, 2);
    }
#endif
#if DL2_FPSMETER
    // in alto a sinistra, dentro il frame: un solo blit, nessun overlay a parte
    if (g_meter[0])  dl2_blit_text((uint16_t *)g_out_buf, 8,  6, g_meter,  0x07E0, 2);
    if (g_meter2[0]) dl2_blit_text((uint16_t *)g_out_buf, 8, 26, g_meter2, 0x07E0, 2);
#endif
    // NB: il VOLUME non si disegna piu' qui — se ne occupa dl2_draw_hud, che si
    // prende la riga in cima mentre lo regoli (identico a dl_draw_scoreboard).
#if !DL2_HUD
    if (esp_timer_get_time() < g_vol_show_us) {
        char vl[24];
        snprintf(vl, sizeof vl, "VOLUME %d%%", audio_pce_vol_pct());
        dl2_blit_text((uint16_t *)g_out_buf, 8, 6, vl, 0xFFFF, 2);
    }
#endif
#if DL2_FPSMETER
    int64_t t_d = esp_timer_get_time();
#endif
#if DL2_SWAP
    uint32_t *p32 = (uint32_t *)g_out_buf;
    const size_t n32 = ((size_t)DL2_W * DL2_H) / 2;
    for (size_t i = 0; i < n32; i++) {
        uint32_t v = p32[i];
        p32[i] = ((v >> 8) & 0x00FF00FFu) | ((v << 8) & 0xFF00FF00u);
    }
#endif
#if DL2_FPSMETER
    int64_t t_e = esp_timer_get_time(); g_t_swp += (uint32_t)(t_e - t_d);
#endif
    lcd.lcd_draw_bitmap(g_ox, g_oy, g_ox + DL2_W, g_oy + DL2_H, (uint16_t *)g_out_buf);
#if DL2_FPSMETER
    g_t_blt += (uint32_t)(esp_timer_get_time() - t_e);
#endif
    return true;
}

static bool dl2_video_init(void)
{
    jpeg_decode_engine_cfg_t eng = { .intr_priority = 0, .timeout_ms = 40 };
    if (jpeg_new_decoder_engine(&eng, &g_jpgd) != ESP_OK) return false;
    jpeg_decode_memory_alloc_cfg_t inc  = { .buffer_direction = JPEG_DEC_ALLOC_INPUT_BUFFER };
    jpeg_decode_memory_alloc_cfg_t outc = { .buffer_direction = JPEG_DEC_ALLOC_OUTPUT_BUFFER };
    size_t ina = 0;
    g_inbuf[0] = (uint8_t *)jpeg_alloc_decoder_mem(DL2_IN_BUF_MAX, &inc, &ina);
    g_inbuf[1] = (uint8_t *)jpeg_alloc_decoder_mem(DL2_IN_BUF_MAX, &inc, &ina);
    g_out_buf  = (uint8_t *)jpeg_alloc_decoder_mem((size_t)DL2_W * DL2_H_ALLOC * 2,
                                                   &outc, &g_out_alloc);
    if (!g_inbuf[0] || !g_inbuf[1] || !g_out_buf) return false;

    // lettore: priorita' 6 (sopra il task video, che e' 5) ma quasi sempre bloccato
    // sull'I/O -> non gli ruba tempo, gli anticipa solo il lavoro.
#if DL2_ASYNC_READ
    g_rd_go   = xSemaphoreCreateBinary();
    g_rd_done = xSemaphoreCreateBinary();
    if (!g_rd_go || !g_rd_done) return false;
    // stack 6144 e non 4096: fopen/fread FATFS+SDMMC consumano piu' di quanto
    // sembri, e uno sforamento qui sarebbe un crash che costa un flash per capirlo.
    xTaskCreatePinnedToCore(dl2_reader_task, "dl2_rd", 6144, NULL, 6, NULL, 0);
#endif
    g_dcfg.output_format = JPEG_DECODE_OUT_FORMAT_RGB565;
    g_dcfg.rgb_order     = JPEG_DEC_RGB_ELEMENT_ORDER_RGB;
    g_dcfg.conv_std      = JPEG_YUV_RGB_CONV_STD_BT601;
    g_ox = (LCD_H_RES - DL2_W) / 2;
    g_oy = (LCD_V_RES - DL2_H) / 2;
    for (int i = 0; i < DL2_OC_N; i++) { g_ocw[i] = -1; g_ocoff[i] = -1; }
    return true;
}

// Schermata di attesa: l'8088 emulato ci mette un po' prima del primo SEARCH.
// Senza questa, il cabinato resta nero e sembra rotto.
//
// ⭐ E' ANCHE IL TACHIMETRO ONESTO DELL'EMULAZIONE. I secondi mostrati qui sono
// tempo reale letto da millis(), MAI corretti dal pacing -> non possono mentire
// come faceva l'indicatore "kHz" dell'overlay M1 (che usava lo stesso t0 spostato
// dal pacing e per costruzione riportava sempre DL2_CPU_HZ/1000: misurava la mia
// aspettativa, non la realta').
// L'attesa di boot del ROM e' CICLO-dipendente e raddoppia esatta (misurato
// offline): SEARCH 722 a 5.4 s @10MHz / 10.3 @5 / 20.3 @2.5 / 40.5 @1.25.
// Quindi il numero letto qui dice direttamente la velocita' vera:
//     40 s = 1.25 MHz   20 s = 2.5 MHz   10 s = 5 MHz   5 s = 10 MHz
static void dl2_loading_screen(uint32_t t0)
{
    unsigned el = (millis() - t0) / 1000;
    char bar[34], sec[32];
    int  fill = (int)(el % 32);
    bar[0] = '['; for (int i = 0; i < 30; i++) bar[1 + i] = (i <= fill) ? '=' : ' ';
    bar[31] = ']'; bar[32] = 0;
#if DL2_DEBUG
    snprintf(sec, sizeof sec, "AVVIO DELLA SCHEDA... %u s ", el);   // vedi sopra: e' il tachimetro
#else
    (void)el;
    snprintf(sec, sizeof sec, "%s", TR("CARICAMENTO...", "LOADING..."));
#endif
    dl2_text_center(250, "DRAGON'S LAIR II", 0xFFE0, 4);
    dl2_text_center(320, sec, 0xFFFF, 2);
    dl2_text_center(370, bar, 0x07E0, 2);
#if DL2_FPSMETER
    // ⭐ velocita' dell'emulazione DURANTE IL BOOT. E' il numero che dice se la
    // scheda regge DL2_CPU_HZ, misurato mentre il video non sta ancora facendo
    // nulla -> separa il costo dell'emulazione da quello del video.
    if (g_meter[0]) dl2_text_center(420, g_meter, 0x07E0, 2);
#endif
}

static void dl2_video_task(void *arg)
{
    (void)arg;
    // La SD la monta il chooser al boot; qui ci si assicura solo che sia su.
    { static RomEntry dummy[1]; sd_list_roms(dummy, 1); }

    if (!dl2_video_init() || !dl2_load_meta()) {
        dl2_text(20, 300, TR(" VIDEO KO: /sdcard/dl2 assente? ", " VIDEO KO: /sdcard/dl2 missing? "), 0xF800, 3);
        for (;;) vTaskDelay(pdMS_TO_TICKS(1000));
    }

#if DL2_AUDIO
    // dopo dl2_load_meta(): il task audio usa g_clip[] per trovare il .pcm giusto.
    // Su core1 come l'emulazione (sta quasi sempre fermo dentro audio_pce_write,
    // che e' bloccante ed e' cio' che scandisce i 32 kHz), stessa scelta di ace.
    xTaskCreatePinnedToCore(dl2_audio_task, "dl2_aud", 4096, NULL, 6, NULL, 1);
#endif

    int      last_ci = -2, last_ix = -2, last_vol = -1;
    uint32_t last_seq = 0xFFFFFFFFu, t0 = millis(), last_load = 0, last_meter_draw = 0;
    (void)last_meter_draw;
    for (;;) {
        int f = g_ld_frame;
        if (f < 0) {                                  // ROM ancora in boot
#if DL2_FPSMETER
            dl2_meter_tick(false);                    // niente frame, ma misura i kHz
#endif
            if (millis() - last_load > 500) { last_load = millis(); dl2_loading_screen(t0); }
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        int ci = dl2_find_clip(f);
        int ix = (ci >= 0) ? dl2_local_index(&g_clip[ci], f) : -1;
        uint32_t seq = g_text_seq;
        // Ridisegna anche a frame FERMO se cambia il testo: il titolo e le schermate
        // LEVEL/LIVES stanno su un fermo-immagine e comparirebbero solo al frame dopo.
        // ⭐ ...e anche quando cambia il VOLUME o quando il suo overlay scade:
        // lo si regola quasi sempre su una schermata FERMA (INSERT COIN, LEVEL),
        // dove senza questo trigger non uscirebbe piu' nessun frame e il numero
        // non comparirebbe mai. -1 = overlay spento, 0..100 = acceso a quel valore.
        int vol = (esp_timer_get_time() < g_vol_show_us) ? audio_pce_vol_pct() : -1;
        bool drew = false;
        if (ci != last_ci || ix != last_ix || seq != last_seq || vol != last_vol) {
            if (dl2_show(ci, ix)) {
                last_ci = ci; last_ix = ix; last_seq = seq; last_vol = vol; drew = true;
            }
        }
#if DL2_FPSMETER
        // conta SOLO i frame nuovi: il ridisegno per cambio testo non e' un frame
        dl2_meter_tick(drew && ix != -1);
        if (drew) last_meter_draw = millis();
        // ⭐ TACHIMETRO DI EMERGENZA. Normalmente il riquadro viaggia DENTRO il
        // frame (un solo blit, niente sfarfallio). Ma proprio quando serve — video
        // piantato — di frame non ne esce piu' nessuno e il riquadro si CONGELA:
        // lo strumento si spegne esattamente nel guasto che deve misurare.
        // (E' quello che mi ha impedito di avere EMU durante la partita.)
        // Se per piu' di 1 s non e' uscito un frame, si scrive direttamente sul
        // pannello: cosi' EMU e TO restano leggibili anche a video fermo.
        else if (g_meter[0] && millis() - last_meter_draw > 1000) {
            last_meter_draw = millis();
            dl2_text(8,  8, g_meter,  0x07E0, 2);
            dl2_text(8, 28, g_meter2, 0x07E0, 2);
        }
#else
        (void)drew;
#endif
        // ⚠️ ATTESA ADATTIVA. Il budget per frame a 29.97 fps e' 33 ms: dormire
        // 8 ms FISSI dopo aver appena disegnato ne buttava via un quarto, e il
        // periodo diventava (decodifica + 8) invece di (decodifica).
        // Misurato sul device: 24 fps con l'attesa fissa, mentre l'emulazione
        // teneva gia' i 30 (EMU 1181 kHz = DL2_CPU_HZ) -> il ritardo NON era
        // dell'emulatore ma di questo sleep.
        // Se abbiamo disegnato, il frame dopo e' quasi dovuto: si ricontrolla
        // subito (1 tick, che cede comunque la CPU e tiene buono il watchdog).
        // Se non c'era niente da fare, si dorme un po' di piu' e non si scalda
        // il core per nulla.
        vTaskDelay(drew ? 1 : pdMS_TO_TICKS(6));
    }
}
#endif // DL2_HW_JPEG

// --------------------------------------------------------------------- task
static vxt_system *dl2_sys;

// Checkpoint visibili: ogni tappa scrive a schermo PRIMA di eseguire il pezzo
// rischioso, e resta li' finche' la tappa non e' superata. Se la scheda si
// resetta, l'ultima riga rimasta dice ESATTAMENTE dove e' morta -> un solo
// flash invece di dieci tentativi al buio.
static void dl2_step_msg(int n, const char *what) {
#if DL2_DEBUG
    char l[64];
    snprintf(l, sizeof l, " TAPPA %d: %-24s ", n, what);
    dl2_text(20, 200, l, 0xFFE0, 3);
    vTaskDelay(pdMS_TO_TICKS(350));      // tempo di leggerla se si resetta
#else
    (void)n; (void)what;                 // in produzione: anche 7x350ms in meno all'avvio
#endif
}

// ============================================ SCELTA DIFFICOLTA' (come DL)
// Stessa schermata di daphne_poc.cpp: SU = FACILE, GIU = NORMALE. Prima del
// boot del ROM, che poi tiene la sua schermata di caricamento.
static void dl2_select_difficulty(void)
{
    lcd.clear_fb_black();
    dl2_text_center( 80, "DRAGON'S LAIR II",                                  0xFFE0, 4);
    dl2_text_center(190, TR("SCEGLI DIFFICOLTA'", "CHOOSE DIFFICULTY"),       0xFFFF, 3);
    dl2_text_center(290, TR("SU  = FACILE  (VITE INFINITE + AIUTI)",
                            "UP   = EASY    (INFINITE LIVES + HINTS)"),       0xFFFF, 2);
    dl2_text_center(350, TR("GIU = NORMALE (5 VITE)", "DOWN = NORMAL  (5 LIVES)"), 0xFFFF, 2);
    for (;;) {
        uint8_t b = bt_get_buttons();
        if (b & B_UP)   { g_dl2_facile = true;
                          dl2_text_center(440, TR("> FACILE  <", "> EASY    <"), 0x07E0, 3); break; }
        if (b & B_DOWN) { g_dl2_facile = false;
                          dl2_text_center(440, TR("> NORMALE <", "> NORMAL  <"), 0x07E0, 3); break; }
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    vTaskDelay(pdMS_TO_TICKS(800));                   // mostra la scelta un attimo
    while (bt_get_buttons() & (B_UP | B_DOWN))        // attendi il rilascio
        vTaskDelay(pdMS_TO_TICKS(20));
    lcd.clear_fb_black();
}

static void dl2_task(void *arg) {
    (void)arg;
    dl2_step_msg(1, "task avviato");
#if DL2_DEBUG
    dl2_text(20, 20, " DRAGON'S LAIR II - avvio ROM ", 0xFFFF, 3);
#endif

    bt_input_begin();
    bt_set_dl_mode(true);          // input pulito: niente combo COIN del PCE

    dl2_select_difficulty();       // FACILE (vite infinite + aiuti) / NORMALE (5 vite)

    // EEPROM: immagine configurata (10 vite, 1 moneta = 1 partita), la STESSA
    // usata nella validazione offline. Con l'EEPROM azzerata il ROM legge
    // impostazioni spazzatura e si comporta diversamente da quanto validato.
    memset(eeprom, 0, sizeof eeprom);
    memcpy(eeprom, dl2_nvram_default, sizeof dl2_nvram_default);
    // NORMALE: 5 vite (word[10] e word[11], vedi dl2_nvram.h). FACILE resta a
    // 10 e le riempie in partita.
    if (!g_dl2_facile) eeprom[10] = eeprom[11] = DL2_VITE_NORMALE;

    // ROM: copia scrivibile (le patch vanno applicate prima di installarlo)
    dl2_step_msg(2, "alloco+patcho il ROM");
    dl2_ram_rom = (uint8_t *)heap_caps_malloc(0x10000, MALLOC_CAP_INTERNAL);
    if (!dl2_ram_rom) dl2_ram_rom = (uint8_t *)heap_caps_malloc(0x10000, MALLOC_CAP_SPIRAM);
    memcpy(dl2_ram_rom, dl2_rom, 0x10000);
    dl2_patch_rom(dl2_ram_rom);

    // La RAM del PC emulato e' 960 KB e DEVE stare in PSRAM. Se l'allocazione
    // fallisce si vede a schermo invece di crashare a vuoto.
#if DL2_DEBUG
    {
        char l[80];
        snprintf(l, sizeof l, " PSRAM libera %luK   INTERNA %luK ",
                 (unsigned long)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024),
                 (unsigned long)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
        dl2_text(20, 120, l, 0x07E0, 2);
    }
#endif
    // ⛔ NON spezzare la RAM ne' forzarla in RAM INTERNA: PROVATO SUL DEVICE E
    // PEGGIORA. Il profilo diceva che il 100% degli accessi cade in 192 KB, e
    // sembrava ovvio metterli in interna -> invece il boot e' passato da 43 a
    // 58 s (-25% di velocita'). Il motivo non e' chiarito (il dispatch e' una
    // page table O(1), quindi NON e' il numero di device; sospetto la L2 del P4,
    // che e' ritagliata dalla stessa L2MEM da cui si alloca la RAM interna).
    // Unico blocco, PSRAM, come nella configurazione che faceva 43 s.
    dl2_step_msg(3, "alloco RAM 960K in PSRAM");
    struct vxt_peripheral *ram  = vxtu_memory_create(&dl2_alloc, 0x0, 0xF0000, false);
    if (!ram) {
        dl2_text(20, 160, TR(" RAM 960K NON ALLOCATA (PSRAM?) ", " RAM 960K NOT ALLOCATED (PSRAM?) "), 0xF800, 3);
        vTaskDelete(NULL); return;
    }
    struct vxt_peripheral *prom = vxtu_memory_create(&dl2_alloc, DL2_ROM_BASE, 0x10000, true);
    dl2_step_msg(4, "creo le periferiche");
    struct vxt_peripheral *pic  = vxtu_pic_create(&dl2_alloc);
    struct vxt_peripheral *pit  = vxtu_pit_create(&dl2_alloc);
    struct vxt_peripheral *ppi  = vxtu_ppi_create(&dl2_alloc);
    struct vxt_peripheral *uart = vxtu_uart_create(&dl2_alloc, 0x2F8, 3);   // COM2/IRQ3
    struct vxt_peripheral *dl2  = dl2io_create(&dl2_alloc);

    vxtu_memory_device_fill(prom, dl2_ram_rom, 0x10000);
    // la copia sorgente del ROM ha finito il suo lavoro: liberarla restituisce
    // 64 KB di RAM INTERNA, che e' esattamente la risorsa contesa qui sopra.
    heap_caps_free(dl2_ram_rom);
    dl2_ram_rom = NULL;

#if DL2_AUDIO
    // PC speaker: libvxt avvisa quando la porta 0x61 cambia, passando la
    // frequenza del canale 2 del PIT. L'onda quadra la genera il task audio.
    vxtu_ppi_set_speaker_callback(ppi, &dl2_speaker_cb, NULL);
#endif

    ldp.uart = uart;
    ldp.frame = 1;
    ldp.state = LDP_STOP;
    static struct vxtu_uart_interface uif;
    uif.config = NULL; uif.data = &uart_data_cb; uif.ready = &uart_ready_cb; uif.udata = NULL;
    vxtu_uart_set_callbacks(uart, &uif);

    struct vxt_peripheral *devs[] = { ram, prom, pic, pit, ppi, uart, dl2, NULL };
    dl2_step_msg(5, "creo il sistema vxt");
    dl2_sys = vxt_system_create(&dl2_alloc, DL2_CPU_HZ, devs);
    if (!dl2_sys) {
        dl2_text(40, 40, TR("vxt_system_create FALLITO", "vxt_system_create FAILED"), 0xF800, 3);
        vTaskDelete(NULL); return;
    }
    if (vxt_system_initialize(dl2_sys) != VXT_NO_ERROR) {
        dl2_text(40, 40, TR("vxt init FALLITO", "vxt init FAILED"), 0xF800, 3);
        vTaskDelete(NULL); return;
    }
    dl2_step_msg(6, "reset CPU");
    vxt_system_reset(dl2_sys);

    // pacing: il disco avanza a 29.97 fps quando e' in PLAY
    int64_t cycles = 0, next_frame = DL2_CPU_HZ * (int64_t)DISC_FPS_D / DISC_FPS_N;
    const int64_t frame_cycles = next_frame;
    int64_t t0 = esp_timer_get_time();
    uint32_t last_ui = 0, start_down_since = 0;
    int yield_ctr = 0;
    bool     paced = false;          // il tempo reale conta solo dal primo SEARCH
    int64_t  pace_cycles0 = 0;

    dl2_step_msg(7, "avvio emulazione");

#if DL2_HW_JPEG
    // Video su core0: il ROM (core1) e' gia' al limite, la decodifica JPEG + il
    // blit non devono rubargli cicli. Si pulisce DOPO l'ultimo messaggio di
    // TAPPA, altrimenti resta a schermo intorno alla schermata di caricamento.
    lcd.clear_fb_black();
    xTaskCreatePinnedToCore(dl2_video_task, "dl2_vid", 8192, NULL, 5, NULL, 0);
#endif

    for (;;) {
        struct vxt_step st = vxt_system_step(dl2_sys, 2000);
        if (st.err != VXT_NO_ERROR) break;
        cycles += st.cycles;
        g_emu_kc = (uint32_t)(cycles / 1000);      // tachimetro (vedi g_emu_kc)
        rx_flush();

        // ⚠️ Il disco avanza sui CICLI EMULATI, non sul tempo reale. Il P4 regge
        // ~1.25 MHz invece dei 2.5 nominali, quindi il filmato gira a circa meta'
        // velocita' — ma ROM e disco restano agganciati fra loro, che e' l'unica
        // cosa che conta per la sincronia scene/mosse. Agganciare il disco a
        // esp_timer lo farebbe correre avanti rispetto al ROM: le scene
        // passerebbero oltre la finestra della mossa e il gioco sarebbe rotto.
        if (cycles >= next_frame) {
            next_frame += frame_cycles;
            if (ldp.state == LDP_PLAY) {
                ldp.frame++;
                if (ldp.repeat_to && ldp.frame >= ldp.repeat_to) {
                    ldp.state = LDP_PAUSE; ldp.repeat_to = 0;
                }
            }
#if DL2_HUD
            // ⭐ punteggio: il ROM non lo scrive mai a schermo in partita, si
            // legge dalla RAM emulata. Qui = 30 volte al secondo, agganciato
            // all'avanzamento del disco: NON per istruzione (sarebbe due letture
            // in mezzo al ciclo caldo dell'interprete, il costo che ci e' gia'
            // costato caro col PIT).
            uint32_t sc = (uint32_t)vxt_system_read_byte(dl2_sys, DL2_SCORE_ADDR) |
                          ((uint32_t)vxt_system_read_byte(dl2_sys, DL2_SCORE_ADDR + 1) << 8);
            g_hud_score = sc / DL2_SCORE_DIV;
            g_hud_lives = (int)vxt_system_read_byte(dl2_sys, DL2_LIVES_ADDR);
#endif
            // FACILE = vite infinite: il contatore appena cala torna pieno
            // (vedi DL2_VITE_FACILE). Stesso ritmo dell'HUD: 30 volte al secondo.
            if (g_dl2_facile) {
                const uint8_t v = vxt_system_read_byte(dl2_sys, DL2_LIVES_ADDR);
                if (v > 0 && v < DL2_VITE_FACILE)
                    vxt_system_write_byte(dl2_sys, DL2_LIVES_ADDR, DL2_VITE_FACILE);
            }
        }
        // pubblica il frame al task video (solo dopo il primo SEARCH: prima il
        // player e' a frame 1 e mostrerebbe nero invece della schermata di attesa)
        if (ldp.seek_target) g_ld_frame = ldp.frame;

        // ---- PACING: SOLO DOPO il primo SEARCH ----
        // Durante il boot del ROM non c'e' NIENTE da sincronizzare (il disco e'
        // fermo, il video mostra la schermata di attesa): frenare li' non serve e
        // allungherebbe l'avvio. Si lascia correre a piena velocita' e si parte a
        // impaginare il tempo reale da quando il gioco comincia a comandare il
        // disco. Cosi' i secondi mostrati sulla schermata di caricamento restano
        // una MISURA VERA della velocita' della scheda (52e6/secondi = cicli/s)
        // invece di riflettere il freno che ho impostato io.
        if (!paced && ldp.seek_target) {
            paced = true;
            pace_cycles0 = cycles;                 // il debito accumulato nel boot
            t0 = esp_timer_get_time();             // NON va recuperato: si riparte da qui
        }

        // ⚠️ CEDERE SEMPRE LA CPU, non solo quando siamo in anticipo.
        // Se il P4 non tiene il clock siamo SEMPRE in ritardo: senza uno yield
        // incondizionato il task non dorme mai, l'idle di core1 muore di fame e
        // il watchdog resetta la scheda (= schermo ciano + riavvio).
        int64_t want_us = (cycles - pace_cycles0) * 1000000LL / DL2_CPU_HZ;
        int64_t now_us  = esp_timer_get_time() - t0;
        if (paced && want_us > now_us + 2000) {
            vTaskDelay(pdMS_TO_TICKS((want_us - now_us) / 1000));   // in anticipo: aspetta
        } else if (++yield_ctr >= 8) {
            yield_ctr = 0;
            vTaskDelay(1);                                          // in ritardo: cedi comunque
        }
        // se siamo in ritardo cronico non si accumula debito all'infinito
        if (paced && now_us > want_us + 500000) { t0 = esp_timer_get_time() - want_us; }

        dl2_read_inputs();

        // uscita al menu: START tenuto 3 s (come DL e PCE)
        if (bt_get_buttons() & B_START) {
            if (!start_down_since) start_down_since = millis();
            else if (millis() - start_down_since > 3000) esp_restart();
        } else start_down_since = 0;

        // overlay diagnostico M1: con il VIDEO attivo va spento, altrimenti
        // questi blit diretti sbattono sopra il filmato. Se serve la diagnostica,
        // DL2_OVERLAY=1 la disegna DENTRO il frame (vedi dl2_show).
#if !DL2_HW_JPEG
        if (millis() - last_ui > 250) {
            last_ui = millis();
            char l[64];
            snprintf(l, sizeof l, " LDP %-7s  FRAME %-6d  SEEK %-6d ",
                     ldp.state == LDP_PLAY ? "PLAY" : (ldp.state == LDP_PAUSE ? "PAUSE" : "STOP"),
                     ldp.frame, ldp.seek_target);
            dl2_text(20, 20, l, 0xFFFF, 2);
            // velocita' REALE dell'emulazione: cicli/ms = kHz. Se e' molto sotto
            // DL2_CPU_HZ/1000 il P4 non tiene e il gioco andra' al rallentatore.
            int64_t el_ms = (esp_timer_get_time() - t0) / 1000;
            unsigned long khz = el_ms ? (unsigned long)(cycles / el_ms) : 0;
            snprintf(l, sizeof l, " CMD %-8s %lukHz  HEAP %luK ", ldp.last_cmd, khz,
                     (unsigned long)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
            dl2_text(20, 44, l, 0x07E0, 2);
            for (int i = 0; i < 3; i++) {
                snprintf(l, sizeof l, " %-11s ", ldp.text[i]);
                dl2_text(20, 80 + i * 24, l, 0xFFE0, 2);
            }
        }
#else
        (void)last_ui;
#endif
    }

    dl2_text(40, 300, TR("EMULAZIONE FERMATA", "EMULATION STOPPED"), 0xF800, 3);
    vTaskDelete(NULL);
}

extern "C" void dl2_hw_start(void) {
    // ⛔ NON usare lcd.fillScreen(): e' codice avanzato da un pannello 480x272,
    // chiede 261 KB di RAM INTERNA in un colpo e NON controlla il NULL -> se
    // l'allocazione fallisce fa memset su puntatore nullo e la scheda si
    // resetta prima di disegnare qualunque cosa (era questo il "schermo ciano
    // e riavvio"). Nel progetto NESSUN altro lo usa: tutti chiamano
    // clear_fb_black(), che azzera direttamente il framebuffer del pannello.
    lcd.clear_fb_black();

    // Come ace_hw_start(): qui si crea SOLO il task. Display, BT ed EEPROM si
    // inizializzano dentro il task, non dal contesto di setup().
    // stack 16 KB, non 8: i core emulati veri sforano (lezione SPINNERINO)
    xTaskCreatePinnedToCore(dl2_task, "dl2", 16384, NULL, 5, NULL, 1);
}

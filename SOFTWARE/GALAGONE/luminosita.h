#pragma once
// ============================================================================
// luminosita.h — regolazione della LUCE DEL PANNELLO (retroilluminazione).
//
// Il backlight del GUITION JC1060P470C sta sul GPIO 23 e finora era pilotato
// **acceso/spento** (`gpio_set_level` dentro `jd9165_lcd::begin()`): o piena
// luce o buio. Qui sopra quello stesso pin ci va un PWM (LEDC), e il livello
// 1..10 scelto dal menu IMPOSTAZIONI diventa il ciclo di lavoro.
//
// ⛔⛔ NON si passa dal registro 0x51 del controllore. Su questo tipo di
// pannelli il piedino di dimming del chip quasi mai e' cablato al driver dei
// LED — e' gia' stato pagato su un altro progetto di questa casa
// ([[feedback_micro_galagino]] punto 4: «i registri ST7789 0x53/0x51 non
// funzionano per la luminosita' su questo modulo, il backlight non e' collegato
// al CABC»). La via che funziona sempre e' il PWM sul GPIO.
//
// ⭐ Raggio d'azione ([[feedback_una_modifica_per_flash]]): `jd9165_lcd.cpp` —
// che e' il file del display, comune a tutti i 25 giochi — **non si tocca**.
// Il modulo prende il pin DOPO che il display l'ha acceso, con una sola riga
// in `GALAGONE.ino` subito dopo `lcd.begin()`. E siccome da questa console si
// esce da ogni gioco con `esp_restart()`, quella riga vale per i menu E per
// tutti i giochi, senza aprirne nemmeno uno.
//
// ⛔ Zero file sulla SD: il livello sta in NVS, come la sensibilita' della
// manopola e l'interruttore del Bluetooth
// ([[feedback_asset_dove_lo_incontra_l_utente]]).
// ============================================================================

// Scala del menu: dieci livelli, come la SENSIBILITA' SPINNER — cosi' lo slider
// del menu IMPOSTAZIONI resta quello (10 celle, `BAR_W` invariata).
#define LUM_MIN     1
#define LUM_MAX     10
// ⭐ Il valore di partenza e' il MASSIMO di proposito: chi non entra mai nel
// menu deve vedere ESATTAMENTE la luce di prima di questa modifica. Un default
// piu' basso sarebbe una regressione per chi non ha chiesto niente.
#define LUM_DEFAULT 10

// Attacca il PWM al pin del backlight e applica il livello salvato.
// Va chiamata UNA volta, subito dopo `lcd.begin()` (che accende il pin).
// ⚠️ Se il LEDC non parte non lascia lo schermo nero: rimette il pin acceso
// fisso e `lum_disponibile()` torna false.
void lum_begin(void);

int  lum_livello(void);        // 1..10, letto da NVS al primo uso
void lum_imposta(int livello); // fissa, SALVA e applica SUBITO (si vede mentre si regola)

// Percentuale del ciclo di lavoro corrispondente al livello attuale (8..100).
// Serve alla riga in fondo al menu: e' l'unico modo di vedere DOVE si e' sulla
// scala, visto che i passi non sono lineari (vedi il commento sulla tabella in
// `luminosita.cpp`).
int  lum_percento(void);

// false = il PWM non e' stato attivato e la regolazione non ha effetto (il
// pannello resta a piena luce). Va DETTO nel menu: un limite dichiarato non e'
// un difetto, lo stesso limite taciuto lo diventa.
bool lum_disponibile(void);

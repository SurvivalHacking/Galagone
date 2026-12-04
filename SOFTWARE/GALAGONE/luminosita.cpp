// ============================================================================
// luminosita.cpp — PWM sul pin del backlight (GPIO 23) + livello in NVS.
//
// Struttura trascritta da `ec11_mcp.cpp` (sensibilita' della manopola): valore
// letto UNA volta e tenuto in una statica, `Preferences` aperta solo quando si
// legge/scrive davvero, clamp ai due estremi, default se la NVS e' vuota o
// contiene un valore fuori scala. Di mio non c'e' nessuna architettura nuova
// ([[feedback_porta_non_riprogettare]]).
// ============================================================================
#include <Arduino.h>
#include <Preferences.h>
#include "driver/gpio.h"

#include "board_config.h"
#include "luminosita.h"

// Il pin e' quello del backlight dichiarato in `board_config.h`. ⚠️ Lo stesso
// numero e' scritto anche in `jd9165_lcd.cpp` come `EXAMPLE_PIN_NUM_BK_LIGHT`
// (GPIO_NUM_23): sono la STESSA grandezza detta in due posti, e se un giorno
// cambia il pannello vanno cambiati insieme ([[feedback_costante_del_primo_caso]],
// corollario Raiden: una grandezza espressa due volte si aggiorna in coppia).
#define LUM_PIN      PIN_LCD_BL

// ⚠️ FREQUENZA — e' l'unica cosa di questo file che non si puo' verificare
// staticamente, perche' dipende da COME e' fatto il driver dei LED sulla
// scheda. 1 kHz e' il compromesso:
//   · sopra i ~200 Hz non si vede ne' sfarfallio ne' effetto stroboscopico
//     (un retino a 30 Hz si vede eccome — [[feedback_retino_fa_flickerare_lcd]]);
//   · sotto i ~5 kHz i convertitori boost che accendono i LED riescono ancora
//     a seguire il PWM sul loro piedino di abilitazione. A frequenze piu' alte
//     alcuni non modulano affatto e la regolazione sembra non funzionare.
// Se sul mobile vero si vedesse sfarfallare ai livelli bassi, la manopola e'
// QUESTA costante — non la tabella qui sotto.
#define LUM_FREQ_HZ  1000
#define LUM_BIT      10                 // 0..1023

// ⭐⭐ LA SCALA E' GEOMETRICA, NON LINEARE, e non e' una scelta di gusto.
// L'occhio percepisce i RAPPORTI di luce, non le differenze (Weber-Fechner):
// con dieci passi lineari (10%, 20%, ... 100%) il salto 10->20 si vedrebbe
// enorme e 90->100 non si vedrebbe affatto, cioe' meta' della scala sarebbe
// sprecata. Qui ogni scatto moltiplica la luce per lo stesso fattore
// (1023/82 = 12,5 in nove passi -> 12,5^(1/9) = 1,324), e i dieci livelli si
// distinguono TUTTI. E' lo stesso criterio per cui la sensibilita' della
// manopola e' passata ai sedicesimi: dieci voci di menu che danno dieci
// risultati diversi, non dieci etichette su cinque effetti.
// ⛔ Il livello 1 e' l'8% e NON e' zero: una voce di menu non deve poter
// spegnere lo schermo da cui la si sta leggendo.
static const uint16_t LUM_DUTY[] = { 82, 108, 143, 190, 252, 333, 441, 583, 772, 1023 };
static_assert(sizeof(LUM_DUTY) / sizeof(LUM_DUTY[0]) == (LUM_MAX - LUM_MIN + 1),
              "LUM_DUTY deve avere una voce per livello");

#define LUM_DUTY_MAX 1023               // = (1 << LUM_BIT) - 1, il fondo scala

static int  lum_liv = -1;               // -1 = non ancora letto dalla NVS
static bool lum_pwm = false;            // il LEDC e' attaccato al pin?

// ---------------------------------------------------------------- NVS
int lum_livello(void)
{
    if (lum_liv < 0) {
        lum_liv = LUM_DEFAULT;
        Preferences p;
        if (p.begin("display", true)) {          // sola lettura
            lum_liv = p.getInt("lum", LUM_DEFAULT);
            p.end();
        }
        if (lum_liv < LUM_MIN || lum_liv > LUM_MAX)
            lum_liv = LUM_DEFAULT;               // NVS vuota o valore fuori scala
    }
    return lum_liv;
}

// ---------------------------------------------------------------- uscita
static void lum_applica(int livello)
{
    if (!lum_pwm) return;                        // ripiego: pannello a luce fissa
    ledcWrite(LUM_PIN, LUM_DUTY[livello - LUM_MIN]);
}

void lum_begin(void)
{
    const int liv = lum_livello();               // prima la NVS, poi il pin

    // ⭐ Il pin arriva qui gia' configurato in uscita e ACCESO da
    // `jd9165_lcd::begin()`; `ledcAttach` lo ridirige sulla matrice del LEDC.
    // Se fallisce non si tocca niente: resta acceso fisso, che e' esattamente
    // il comportamento di prima di questa modifica — mai uno schermo nero per
    // colpa di una regolazione ([[feedback_stack_task_prenotato_per_primo]]:
    // un'inizializzazione che puo' fallire si CONTROLLA, o il guasto si
    // presenta altrove e accusa la cosa sbagliata).
    lum_pwm = ledcAttach(LUM_PIN, LUM_FREQ_HZ, LUM_BIT);
    if (!lum_pwm) {
        gpio_set_level((gpio_num_t)LUM_PIN, 1);
        return;
    }
    lum_applica(liv);
}

void lum_imposta(int livello)
{
    if (livello < LUM_MIN) livello = LUM_MIN;
    if (livello > LUM_MAX) livello = LUM_MAX;
    lum_liv = livello;

    // ⭐ PRIMA si applica, POI si salva: cosi' la luce cambia sotto le dita
    // mentre si tiene premuto DESTRA, e la scrittura in NVS — che e' la parte
    // lenta — non si mette in mezzo fra il tasto e l'effetto.
    lum_applica(livello);

    Preferences p;
    if (p.begin("display", false)) { p.putInt("lum", livello); p.end(); }
}

// ---------------------------------------------------------------- API
int lum_percento(void)
{
    if (!lum_pwm) return 100;                    // luce fissa: e' al massimo
    const int d = LUM_DUTY[lum_livello() - LUM_MIN];
    return (d * 100 + LUM_DUTY_MAX / 2) / LUM_DUTY_MAX;   // arrotondato
}

bool lum_disponibile(void) { return lum_pwm; }

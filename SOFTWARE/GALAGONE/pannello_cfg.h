#pragma once
// ============================================================================
// pannello_cfg — quale dei due pannelli JC1060P470C e' montato su QUESTA scheda.
//
//   VECCHIO : reset display su GPIO 27, init e timing del demo Guition classico
//   NUOVO   : lotti 2026 ("New Panel", V2), reset su GPIO 0, init e timing del
//             driver Guition dedicato — sull'etichetta posteriore c'e' "V2"
//
// Le due schede sono identiche all'esterno e NON sono distinguibili via
// software (anche Guition ed ESPHome distribuiscono due configurazioni
// separate). La scelta quindi si fa UNA VOLTA SOLA e resta memorizzata nella
// flash della scheda, sopravvivendo a spegnimenti e riaggiornamenti.
//
// Come si cambia, in ordine di comodita':
//   1. CON COIN+START ALL'ACCENSIONE. Si tengono premuti i due tasti della
//      plancia mentre la scheda si avvia: la scelta si inverte, viene salvata e
//      la scheda si riavvia da sola. Funziona anche quando l'immagine e'
//      illeggibile, perche' i tasti non dipendono dal pannello.
//   2. Da codice, con pannello_imposta_variante().
//   3. A mano, mettendo JD9165_FORZA_VARIANTE a 1 o 2 in esp_lcd_jd9165.h:
//      cosi' si salta tutto il meccanismo.
//
// Alla prima accensione vale il PANNELLO VECCHIO, cioe' il comportamento
// originale di GALAGONE: chi ha la scheda vecchia non deve fare niente.
// Compilando per la scheda V3 (Chip Variant "v3.00 or newer") alla prima
// accensione vale invece il PANNELLO NUOVO, quello montato sulla V3.
// ============================================================================
#include "esp_lcd_jd9165.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Variante da usare adesso: legge la memoria e applica l'eventuale
 *  commutazione richiesta col dito all'accensione.
 *  @param[out] reset_gpio  pin di reset del display (puo' essere NULL) */
jd9165_variante_t pannello_variante_attiva(int *reset_gpio);

/** Variante memorizzata, senza controllare il touch. */
jd9165_variante_t pannello_variante_salvata(void);

/** Salva la variante nella flash (vale dal prossimo avvio). */
void pannello_imposta_variante(jd9165_variante_t v);

/** Pin di reset del display per una variante. */
int pannello_pin_reset(jd9165_variante_t v);

#ifdef __cplusplus
}
#endif

// ============================================================================
// rientro.cpp — vedi rientro.h.
// Trascrizione fedele del meccanismo gia' collaudato in shmup_menu.cpp
// (sm_arma_rientro / shmup_rientro_richiesto), con in piu' QUALE lista.
// ============================================================================
#include <Arduino.h>
#include "esp_attr.h"        // RTC_NOINIT_ATTR
#include "esp_system.h"      // esp_reset_reason
#include "rientro.h"

// "RNTR": senza firma, all'accensione a freddo queste due celle contengono
// spazzatura e il firmware salterebbe il menu di avvio a caso.
#define RI_FIRMA 0x524E5452u

static RTC_NOINIT_ATTR uint32_t ri_firma;
static RTC_NOINIT_ATTR uint32_t ri_quale;

void rientro_arma(int quale)
{
    ri_firma = RI_FIRMA;
    ri_quale = (uint32_t)quale;
}

int rientro_richiesto(void)
{
    const esp_reset_reason_t r = esp_reset_reason();
    // ⚠️ A FREDDO NO. Dopo un'accensione vera (o un brownout) la RAM RTC non e'
    //    attendibile, e comunque l'utente si aspetta di partire dal menu.
    const bool ok = (ri_firma == RI_FIRMA) &&
                    (ri_quale > RIENTRO_NESSUNO) && (ri_quale < RIENTRO__ULTIMO) &&
                    (r != ESP_RST_POWERON) && (r != ESP_RST_BROWNOUT);
    const int quale = ok ? (int)ri_quale : RIENTRO_NESSUNO;

    // si consuma SEMPRE, anche quando non vale: cosi' un riavvio successivo per
    // un altro motivo (watchdog, panico) non riporta dentro un segno vecchio.
    ri_firma = 0;
    ri_quale = RIENTRO_NESSUNO;
    return quale;
}

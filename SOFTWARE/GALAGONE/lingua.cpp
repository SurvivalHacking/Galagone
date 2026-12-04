// ============================================================================
// lingua.cpp — LINGUA dei menu. Il contratto sta in lingua.h.
// ============================================================================
#include <Arduino.h>
#include <Preferences.h>
#include "esp_attr.h"        // RTC_NOINIT_ATTR
#include "lingua.h"

// ⭐ Una FIRMA e non 0/1: all'accensione la RTC_NOINIT contiene spazzatura, e
// prima di `lingua_begin()` (o se qualcuno la dimenticasse) deve valere
// l'ITALIANO, cioe' il comportamento di sempre.
#define LG_INGLESE 0x454E474Cu              // "ENGL"
static RTC_NOINIT_ATTR uint32_t lg_stato;

static int lg_da_nvs(void)
{
    int v = LINGUA_IT;                      // italiano di fabbrica
    Preferences p;
    if (p.begin("cabinatone", true)) {      // sola lettura
        v = p.getUChar("lingua", LINGUA_IT) ? LINGUA_EN : LINGUA_IT;
        p.end();
    }
    return v;
}

void lingua_begin(void)
{
    lg_stato = (lg_da_nvs() == LINGUA_EN) ? LG_INGLESE : 0;
}

bool lingua_inglese(void)
{
    return lg_stato == LG_INGLESE;
}

int lingua_leggi(void)
{
    return lingua_inglese() ? LINGUA_EN : LINGUA_IT;
}

void lingua_imposta(int v)
{
    const bool en = (v == LINGUA_EN);
    Preferences p;
    if (p.begin("cabinatone", false)) { p.putUChar("lingua", en ? 1 : 0); p.end(); }
    lg_stato = en ? LG_INGLESE : 0;         // vale subito: il menu si ridisegna gia' tradotto
}

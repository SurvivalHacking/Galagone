// SEGNAPOSTO: rigeneralo con prepara (manca la zip di questo gioco)
// generato da convert_xevious_boom.py — NON modificare a mano
// Le due esplosioni di Xevious, prese da Super Xevious (NES).
// PCM 8 bit con segno, 16000 Hz. Vedi la testa del .py per come sono
// state estratte e perche' l'assegnazione e' provata e non intuita.
#pragma once
#include <stdint.h>

// BOOM_navetta_1.wav 16000 campioni = 1000 ms
#define XEV_BOOM_NAVETTA_LEN 16000
static const int8_t XEV_BOOM_NAVETTA[] PROGMEM = {0};

// BOOM_bersaglio.wav  8000 campioni = 500 ms
#define XEV_BOOM_BERSAGLIO_LEN 8000
static const int8_t XEV_BOOM_BERSAGLIO[] PROGMEM = {0};

#define XEV_BOOM_RATE 16000

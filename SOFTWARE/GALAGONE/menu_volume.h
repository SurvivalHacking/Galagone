#pragma once
// ============================================================================
// menu_volume.h — IL VOLUME SI REGOLA ANCHE NEI MENU (COIN tenuto 2 s + SU/GIU).
//
// Richiesta dell'utente (2026-10-03): *«voglio che il volume si possa regolare
// anche nei menu, con la barra verde nella stessa posizione dei giochi
// orizzontali»*.
//
// La macchina a stati del volume (`bt_vol_update()` in input_bt.cpp) girava GIA'
// anche nei menu: il registro del DAC cambiava e veniva salvato, ma non si
// vedeva niente. Mancava solo la BARRA.
//
// ⭐ UNA SOLA copia, condivisa da tutte le liste (come `menu_ripeti.h`).
//
// COME SI USA, dentro il ciclo di un menu, SUBITO DOPO aver aggiornato `prev`:
//     uint8_t b = bt_get_buttons();
//     uint8_t edge = b & ~prev;  prev = b;
//     if (menu_volume(false)) { vTaskDelay(pdMS_TO_TICKS(30)); continue; }
// Mentre la barra e' a schermo il menu SALTA il giro: niente navigazione e,
// soprattutto, niente ridisegni sotto la barra — al rilascio del COIN si rimette
// il riquadro salvato, che deve essere ancora quello vero.
//
// `verticale` = true SOLO per la lista dei giochi a schermo girato
// (SHOOT'EM UP VERTICALI): li' il pannello e' ruotato, e la barra va dove la
// mettono i giochi verticali, cioe' dove il giocatore la vede IN ALTO.
// ============================================================================
#include <stdbool.h>

bool menu_volume(bool verticale);

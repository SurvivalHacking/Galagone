// ============================================================================
// ble_icona.h — la spia BLUETOOTH in alto a destra dello schermo.
//
// Chiesta dall'utente il 2026-09-09: «visto che nel menu IMPOSTAZIONI c'e' la
// possibilita' di abilitare e disabilitare il bluetooth, aggiungi l'icona del
// bluetooth in alto a destra del display: quando e' di colore blu e' attivo,
// altrimenti non e' presente».
//
// ⭐ UNA SOLA IMPLEMENTAZIONE, non una copia per menu. I punti che la disegnano
// sono UNDICI: il menu di avvio nelle sue due forme (tema
// Magazine Madness e menu classico di ripiego), GIOCHI ARCADE, SHOOT'EM UP
// VERTICALI (nelle sue due versioni, monitor dritto e monitor girato), NEO GEO,
// LASER DISC, GIOCHI SPINNER, la ruota del PC ENGINE, CALIBRAZIONE DISPLAY,
// IMPOSTAZIONI e la sua schermata TEST PLANCIA. Undici copie divergerebbero al
// primo ritocco, ed e' esattamente il difetto gia' pagato sulla barra del volume
// dei player autonomi ([[feedback_barra_volume_player_autonomi]]).
//
// ⚠️ Si disegna nel buffer del CHIAMANTE, non nel framebuffer del pannello:
// il menu SHOOT'EM UP VERTICALI compone la sua schermata in un canvas 600x1024
// (le coordinate del GIOCATORE, monitor girato) e solo dopo la ruota dentro il
// pannello. Passandogli il suo canvas l'icona finisce in alto a destra **per
// chi guarda**, che e' cio' che e' stato chiesto — se la si disegnasse nel
// pannello finirebbe in un angolo diverso ([[feedback_barra_volume_player_autonomi]]
// corollario: il criterio non e' la risoluzione, e' come sta il monitor).
// ============================================================================
#pragma once
#include <stdint.h>

// Disegna la spia in alto a destra di `fb`, che e' largo `w` e alto `h` pixel
// (stride = w, RGB565 nativo come tutti i framebuffer di questa console).
// ⭐ Non fa NIENTE se il Bluetooth e' disabilitato: la condizione sta qui
// dentro, in un posto solo, cosi' nessuno dei chiamanti puo' dimenticarsela.
void ble_icona_disegna(uint16_t *fb, int w, int h);

// Le spie in alto a SINISTRA (25/10/2026): «AF» arancio se c'e' un AUTOFIRE
// acceso, «FIERA» verde se c'e' la MODALITA' FIERA. Non disegna niente se sono
// spenti tutti e due. ⛔ Solo nel MENU DI AVVIO (chooser.cpp), scelta utente.
void spie_sinistra_disegna(uint16_t *fb, int w, int h);

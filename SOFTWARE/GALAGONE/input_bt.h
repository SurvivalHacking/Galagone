#pragma once
#include <stdint.h>

// Ingresso gamepad Bluetooth tramite bridge UART dal C6 (firmware C6_BLE_Bridge).
// Il C6 fa da BLE HID host e invia [0xAA][buttons][flags][xor] @115200 8N1.
void    bt_input_begin(void);

// --- Interruttore BLUETOOTH (menu IMPOSTAZIONI, salvato in NVS) -------------
// ⭐ Su questa console lo stack BLE NON gira sul P4: gira sul C6, che fa da HID
// host e manda i tasti sulla UART. Da qui si spegne quindi il PONTE, non la
// radio: col Bluetooth «disabilitato» il cabinato IGNORA completamente il
// gamepad e si comanda solo dalla plancia del mobile. Per far tacere davvero la
// radio bisognerebbe toccare il firmware del C6, che sta in un altro chip
// ([[feedback_tasto_esiste_ma_non_arriva]] corollario 2).
// ⛔ Il valore si applica SOLO all'avvio (`bt_input_begin`), mai a caldo: chi lo
// spegnesse dal menu usando il pad resterebbe chiuso dentro il menu senza piu'
// un tasto per uscirne. Il menu esce con `esp_restart()`, quindi per l'utente
// l'effetto e' comunque immediato.
bool    ble_abilitato(void);
void    ble_imposta(bool on);   // fissa e SALVA; ha effetto al prossimo avvio

// Modalita' DRAGON'S LAIR: input PULITO (come Daphne). Disabilita le combo pensate
// per il PC Engine (COIN-hold=volume, mascheramento COIN>400ms) che impediscono di
// inserire il credito in DL -> senza credito il gioco resta in attract e "i tasti
// non funzionano". START tenuto 3s = torna al menu resta attivo. Chiamare PRIMA di
// avviare il ramo DL.
void    bt_set_dl_mode(bool on);
// ⚠️ CHIUDE la UART del gamepad e ferma la lettura dei pacchetti dal C6.
// Serve SOLO alla programmazione del C6 (c6_prog.h): quella usa la STESSA
// UART1 sugli stessi GPIO 32/33, e due padroni sulla stessa porta non
// possono stare. Non c'e' un ritorno indietro: chi la chiama riavvia la
// console quando ha finito.
void    bt_uart_rilascia(void);

uint8_t bt_get_buttons(void);   // maschera per il GIOCO (mascherata in vol mode)
uint8_t bt_raw_buttons(void);   // maschera grezza (per il menu)
// true se pad o plancia hanno QUALCOSA premuto (tasti, direzioni, X/Y, dorsali):
// il bit di connessione non conta. Serve alla MODALITA' FIERA (fiera.cpp).
bool    bt_qualcosa_premuto(void);
bool    bt_is_connected(void);

// Tasti X e Y (bridge V2): due tasti di gioco VERI, non piu' un fuoco ripetuto.
// Servono ai giochi che di pulsanti ne vogliono piu' di due — NeoGeo (C, D) e
// i giochi di guida (freno, cambio). Viaggiano nel byte `flags` del pacchetto,
// che era quasi tutto libero: il pacchetto e' rimasto di 4 byte.
bool    bt_btn_x(void);
bool    bt_btn_y(void);
bool    bt_btn_l1(void);        // L1/R1 sparano gia' via FIRE: qui per usi futuri
bool    bt_btn_r1(void);
bool    bt_btn_r2(void);        // libero
uint8_t bt_raw_flags(void);

// Comandi: L2 = CATTURA (pressione singola); COIN da solo = VOLUME; START 3s = MENU.
bool     bt_vol_mode(void);      // true mentre si regola il volume
int      bt_vol_pct(void);       // livello 0..100 (per overlay)
bool     bt_take_shot(void);     // true UNA volta dopo pressione di L2 (cattura)
uint32_t bt_coin_hold_ms(void);  // durata hold COIN (ms) — non piu' usata per la cattura

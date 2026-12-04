#pragma once
#include <stdint.h>

// ============================================================================
// FILE MANAGER WIFI — voce del menu IMPOSTAZIONI (12/10/2026).
//
// ⭐⭐ PORTATO DALLO SPINNERINO PLUS (wifi_fm.cpp di `NUOVO SPINNERINO PLUS
// DAVIDE`), dove funziona a 390-400 KB/s. Il protocollo (fm_link.h) e il
// servizio dei file sulla SD sono gli STESSI, riga per riga; cambia solo il
// disegno: li' strisce portrait 240x320, qui il framebuffer 1024x600 del menu.
//
// Mentre la schermata e' aperta:
//   - il P4 chiede al C6 di accendere la rete "CABINATONE" (FM_T_WIFI_ON ogni
//     secondo, vedi fm_link.h);
//   - il C6 serve la pagina web su http://192.168.4.1 e gira al P4 le richieste
//     del browser (elenco, carica, scarica, cancella, rinomina, nuova cartella)
//     sulla UART a 4 Mbit/s delle piste SDIO (P4 GPIO14/15 <-> C6 GPIO20/21);
//   - il P4 le esegue sulla microSD e risponde.
//
// ⛔ Serve il firmware NUOVO sul C6 (C6_BLE_Bridge_V2 col file manager, da
// scrivere con P4_C6_Programmer). Col firmware vecchio la schermata lo DICE:
// «C6 NON RISPONDE — AGGIORNA IL FIRMWARE C6».
//
// Tutto (UART, buffer, stato) si prende all'apertura e si rende all'uscita:
// fuori dalla schermata il file manager non costa un byte di RAM interna, e
// il C6 spegne il Wi-Fi da solo dopo FM_HEARTBEAT_MS.
//
// `fb` = framebuffer 1024x600 RGB565 del menu (lo stesso di IMPOSTAZIONI).
// Ritorna quando si tiene premuto START ~1 s (come TEST PLANCIA).
// ============================================================================
void wifi_fm_schermata(uint16_t *fb);

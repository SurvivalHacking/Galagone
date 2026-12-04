#pragma once
// ============================================================================
// c6_prog — PROGRAMMAZIONE DELL'ESP32-C6 dal GALAGONE, con i binari sulla SD.
//
// Porta dentro il mobile quello che faceva il programmatore stand-alone
// P4_C6_Programmer: il P4 parla col bootloader ROM del C6 via UART e gli
// riscrive la flash, senza PC e senza esptool. La differenza e' che il
// firmware NON sta compilato dentro lo sketch ma sulla microSD, cosi' per
// aggiornare il bridge basta sostituire i file sulla card.
//
// FILE SULLA SD (cartella /C6), due modi — vince il primo che si trova:
//
//   1. FILE UNICO:  /C6/firmware.bin   -> scritto tutto da 0x0
//      I firmware gia' pronti girano cosi': l'esp-hosted di ESPHome
//      (network_adapter_esp32c6.bin) e il JC-C6-slave di Guition. Dentro ci
//      sono gia' bootloader, partizioni e applicazione ai loro offset.
//      Deve cominciare con 0xE9 (il bootloader): se no viene rifiutato,
//      perche' la sola applicazione scritta a 0x0 lascia il C6 muto.
//
//   2. QUATTRO PEZZI, come li esporta Arduino IDE da C6_BLE_Bridge_V2 con
//      «Esporta binario compilato» (NON il file ..._merged.bin):
//          /C6/bootloader.bin    -> offset 0x0
//          /C6/partitions.bin    -> offset 0x8000
//          /C6/boot_app0.bin     -> offset 0xE000
//          /C6/app.bin           -> offset 0x10000
//
// ⚠️ Il gamepad Bluetooth del GALAGONE funziona SOLO col C6_BLE_Bridge_V2.
// Scrivendo un esp-hosted il pad smette di funzionare finche' non si rimette
// il bridge: sono due firmware diversi per due usi diversi.
//
// CABLAGGIO (lo stesso del programmatore stand-alone):
//     C6 pad TXD (GPIO16)  ->  P4 GPIO33   (gia' presente, e' BT_RX_PIN)
//     C6 pad RXD (GPIO17)  <-  P4 GPIO32   (filo)
//     C6 pad IO9           <-  P4 GPIO20   (filo, puo' restare collegato)
//     C6 EN                <-  P4 GPIO54   (gia' sulla scheda)
//
// ⚠️ Mentre programma, la UART del gamepad Bluetooth viene chiusa: e' la
// stessa (UART1, GPIO 32/33). A fine lavoro si riavvia la console, che e' il
// modo con cui GALAGONE rimette tutto a posto ovunque.
// ============================================================================

// Schermata della voce PROGRAMMA ESP32C6 del menu IMPOSTAZIONI.
// Chiede conferma, programma, mostra l'esito e torna al menu (o riavvia).
void c6_prog_schermata(void);

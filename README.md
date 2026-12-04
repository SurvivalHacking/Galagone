# GALAGONE

**Mobile arcade basato sulla scheda GUITION JC1060P470C (ESP32-P4 + ESP32-C6)**

Progetto di **Marco Prunca** e **Davide Gatti (Survival Hacking)**
Versione **1.1** — 13 novembre 2026

---

## Cos'è

GALAGONE è un mobile arcade completo che gira interamente su un microcontrollore ESP32-P4. Raccoglie diversi emulatori e giochi in un unico firmware, con un menu di scelta a scorrimento orizzontale, e usa un display da 7" (MIPI-DSI, 1024×600) montato su un **pannello motorizzato che ruota di 90°** per i giochi a schermo verticale.

### Sistemi e categorie di giochi

| Voce del menu | Contenuto |
|---|---|
| **PC Engine / TurboGrafx-16** | Emulatore PC Engine |
| **NEO GEO** | Metal Slug e altri titoli (ROM da microSD) |
| **LASER DISC** | 4 giochi laserdisc, tra cui Dragon's Lair e Space Ace |
| **GIOCHI ARCADE** | Giochi arcade a schermo orizzontale |
| **SHOOT'EM UP VERTICALI** | Sparatutto verticali: il pannello ruota automaticamente |
| **GIOCHI SPINNER** | Giochi a manopola (es. Arkanoid) con encoder EC11 |
| **GIOCHI NES** | Emulatore NES (motore nofrendo, ROM `.nes` da microSD) |
| **CALIBRAZIONE DISPLAY** | Controllo del motore che ruota il pannello |
| **IMPOSTAZIONI** | Lingua, luminosità, mappa pulsanti, autofire, sensibilità manopola, programmazione ESP32-C6 |

### Caratteristiche principali

- **Pannello rotante motorizzato** (motore passo-passo 28BYJ-48 + driver ULN2003) per passare da schermo orizzontale a verticale.
- **Ritorno intelligente ai menu**: uscendo da un gioco si torna alla lista da cui era stato lanciato, non al menu iniziale.
- **Modalità Fiera**: dopo 30 secondi di inattività nei menu parte un gioco a caso, ideale per esposizioni ed eventi.
- **Gamepad Bluetooth e WiFi** tramite l'ESP32-C6 integrato nella scheda.
- **Luminosità regolabile** (10 livelli, PWM sulla retroilluminazione), memorizzata tra un avvio e l'altro.
- **Menu in italiano e inglese**.
- **Autofire** configurabile, attivo solo durante il gioco.

---

## Novità della versione 1.1

- **Supporto ai due pannelli della JC1060P470C.** Dai lotti 2026 Guition monta un LCD diverso dietro lo stesso controller JD9165: cambiano sequenza di inizializzazione, timing video e pin di reset (GPIO 0 invece di 27). Con la configurazione sbagliata lo schermo mostra righe colorate o resta nero (vedi [Scelta del pannello](#scelta-del-pannello)).
- **Niente più lampo azzurro all'accensione**: il framebuffer viene azzerato prima di accendere la retroilluminazione.
- **Musica di benvenuto più bassa** (`SPLASH_VOL_PCT` in `chooser.cpp`).
- **Nuova voce IMPOSTAZIONI → PROGRAMMA ESP32C6**: riscrive il firmware del gamepad Bluetooth leggendolo dalla microSD.

---

## Requisiti per la compilazione (Arduino IDE)

| Opzione | Valore |
|---|---|
| Core | `esp32` di Espressif, versione **3.3.8** |
| Scheda | **ESP32P4 Dev Module** |
| Flash Size | **16MB (128Mb)** |
| Partition Scheme | **GALAGONE 15MB (15MB APP, no SPIFFS)** |
| PSRAM | **Enabled** |
| USB Mode | **Hardware CDC and JTAG** |

Tutte le altre opzioni restano al valore predefinito.

---

## Scelta del pannello

Le due versioni della scheda sono identiche all'esterno e **non si distinguono via software**: la scelta si fa una volta sola e resta in memoria. La scheda nuova si riconosce dalla sigla **"V2"** sull'etichetta posteriore.

- **Per cambiare pannello:** tenere premuti **COIN** e **START** mentre la scheda si accende. La scelta si inverte, viene salvata e resta valida anche dopo spegnimenti e nuovi caricamenti del firmware.
- Il **Monitor seriale (115200 baud)** indica sempre quale pannello è in uso.
- **In alternativa**, in `esp_lcd_jd9165.h` si può impostare `JD9165_FORZA_VARIANTE` a `1` (pannello vecchio) o `2` (pannello nuovo) per saltare del tutto il meccanismo. Vedi `pannello_cfg.h`.

---

## Programmazione dell'ESP32-C6

Il gamepad Bluetooth e il WiFi passano dall'ESP32-C6 montato sulla scheda, che ha un firmware proprio (**C6_BLE_Bridge_V2**). Dal menu **IMPOSTAZIONI → PROGRAMMA ESP32C6** il mobile lo riscrive da solo: senza PC, senza esptool e senza caricare un secondo programma sul P4.

Il firmware va messo sulla microSD, nella cartella `/C6`, in uno dei due modi seguenti.

**Modo 1 — un solo file**

```
/C6/firmware.bin   → scritto da 0x0
```

È il formato dei firmware già pronti (es. esp-hosted di ESPHome, JC-C6-slave di Guition).

**Modo 2 — i quattro file del bridge**

```
/C6/bootloader.bin   → offset 0x0
/C6/partitions.bin   → offset 0x8000
/C6/boot_app0.bin    → offset 0xE000
/C6/app.bin          → offset 0x10000
```

Sono i file esportati da Arduino IDE sul progetto C6_BLE_Bridge_V2 con **Sketch → Esporta binario compilato** (non il file `..._merged.bin`). Per aggiornare il bridge basta sostituirli sulla microSD, senza ricompilare GALAGONE.

**Cablaggio** (gli stessi fili del programmatore stand-alone):

| ESP32-C6 | | ESP32-P4 | Note |
|---|---|---|---|
| TXD (GPIO16) | → | GPIO33 | già presente (`BT_RX_PIN`) |
| RXD (GPIO17) | ← | GPIO32 | |
| IO9 | ← | GPIO20 | può restare collegato |
| EN | ← | GPIO54 | già sulla scheda |

La console confronta gli MD5: se il C6 ha già quel firmware non riscrive nulla. A fine lavoro si riavvia da sola. Dettagli in `c6_prog.h`.

---

## Comandi

| Dove | Comando | Azione |
|---|---|---|
| Menu | **SU / GIÙ / SX / DX** | Scorrono le voci (tenendo premuto la lista scorre) |
| Menu | **A** o **FIRE** | Apre la voce o avvia il gioco |
| Menu | **START** | Torna al menu precedente |
| Ovunque | **COIN** tenuto 2 s + **SU / GIÙ** | Regola il volume |
| In gioco | **START** tenuto 3 s | Esce e torna alla lista di partenza |
| All'accensione | **COIN + START** | Cambia il tipo di pannello |

---

## ROM e scheda microSD

I giochi **NEO GEO**, **NES** e **laserdisc** leggono le ROM dalla microSD, che va formattata in **FAT32**. Senza microSD il resto del mobile funziona comunque.

<div align="center">

# 🕹️ GALAGONE

**Mobile arcade da tavolo con schermo che ruota da solo, basato su ESP32-P4**

*Un progetto di **Marco Prunca** e **Davide Gatti** — [Survival Hacking](https://www.survivalhacking.it)*

![Versione](https://img.shields.io/badge/firmware-v1.1-orange)
![MCU](https://img.shields.io/badge/MCU-ESP32--P4%20%2B%20ESP32--C6-blue)
![Display](https://img.shields.io/badge/display-7%22%201024x600%20MIPI--DSI-green)
![Core](https://img.shields.io/badge/Arduino%20core%20esp32-3.3.8-red)

<img width="1109" height="1272" alt="OR" src="https://github.com/user-attachments/assets/ede6a36c-665c-4de4-b2dd-6083675b24f9" />
<img width="1928" height="2160" alt="Vert" src="https://github.com/user-attachments/assets/b4d092bd-b32e-4ec5-adaf-ee8388c0702c" /> 

</div>

---

## Cos'è

GALAGONE è un piccolo cabinato arcade stampato in 3D. Lo fa funzionare una sola scheda **GUITION JC1060P470C**, che monta un ESP32-P4, un ESP32-C6 e un display 7" da 1024×600. Evoluzione neaturale del Galagino e dello Spinnerino.

Lo schermo poggia su un **pannello motorizzato** che ruota di 90°. Con i giochi orizzontali resta in orizzontale; quando si lancia uno shoot'em up verticale, il motore lo gira da solo in verticale. Si gioca con joystick, pulsanti Sanwa e una manopola (encoder EC11) per i giochi a spinner. In più si può collegare un gamepad Bluetooth.

<div align="center">
<img width="1673" height="2160" alt="Vert1" src="https://github.com/user-attachments/assets/d145118b-3411-4d34-826c-7b162aaed6db" /> <img width="1674" height="2053" alt="Orizz1" src="https://github.com/user-attachments/assets/a11e1557-c5d5-424f-9f12-8b48078df71c" />

</div>

## Cosa fa girare

| Categoria | Contenuto |
|---|---|
| **PC Engine / TurboGrafx-16** | emulatore integrato |
| **NEO GEO** | Metal Slug e altri (ROM da microSD) |
| **NES** | motore *nofrendo*, ROM `.nes` da microSD |
| **Laser Disc** | Dragon's Lair, Space Ace e altri titoli laserdisc (dati da microSD) |
| **Giochi arcade** | giochi orizzontali classici |
| **Shoot'em up verticali** | lo schermo si gira da solo di 90° |
| **Giochi spinner** | giochi a manopola (es. Arkanoid) con l'encoder EC11 |

Il menu di avvio comprende anche:
- **CALIBRAZIONE DISPLAY**: comanda il motore che gira il pannello
- **IMPOSTAZIONI**: lingua (italiano/inglese), luminosità, mappa dei pulsanti, autofire, sensibilità della manopola, modalità fiera e programmazione dell'ESP32-C6

> ⚠️ **ROM:** il repository non contiene ROM né dati dei giochi. Ognuno deve usare solo ROM di cui ha il diritto d'uso.

---

## Comandi

| Dove | Comando | Azione |
|---|---|---|
| Menu | **SU / GIÙ / SX / DX** | scorrono le voci; tenendo premuto la lista scorre |
| Menu | **A** o **FIRE** | apre la voce o lancia il gioco |
| Menu | **START** | torna al menu precedente |
| Ovunque | **COIN** tenuto 2 s + **SU/GIÙ** | regola il volume |
| In gioco | **START** tenuto 3 s | esce dal gioco e torna alla sua lista |
| All'accensione | **COIN + START** tenuti | cambia la variante del pannello LCD (vedi sotto) |

**Modalità fiera** (si accende da IMPOSTAZIONI): se nei menu nessuno tocca niente per 30 secondi, parte un gioco a caso preso da GIOCHI ARCADE o SHOOT'EM UP.

---

## Hardware

### Distinta componenti (BOM)

| Componente | Amazon | AliExpress |
|---|---|---|
| Modulo ESP32-P4 **JC1060P470C-I-W-Y** (display 7") | — | [link](https://s.click.aliexpress.com/e/_c3zTX5Wx) |
| Espansore I/O **MCP23017** | [link](https://link.amazon/B02HHQQAh) | [link](https://s.click.aliexpress.com/e/_c4LjWfab) |
| Connettore USB 2.0 (USB-A) | [link](https://link.amazon/B06Dj2UPv) | [link](https://s.click.aliexpress.com/e/_c3B6D2WB) |
| Pulsanti **Sanwa 24 mm** | [link](https://link.amazon/B0dYB1wFA) | [link](https://s.click.aliexpress.com/e/_c35FPzEb) |
| Motore passo-passo **28BYJ-48 + driver ULN2003** | [link](https://link.amazon/B08DazVHP) | [link](https://s.click.aliexpress.com/e/_c30aZ4ll) |
| Joystick | [link](https://link.amazon/B04DQfMoL) | [link](https://s.click.aliexpress.com/e/_c3IKjEtz) |
| Assortimento viti M3 / M2 | [link (M3)](https://link.amazon/B0h1pxr9C) | [link (M2)](https://s.click.aliexpress.com/e/_c4pKjORt) |
| Microswitch con leva piegata (fine corsa, ×2) | [link](https://link.amazon/B0eJsK6WE) | [link](https://s.click.aliexpress.com/e/_c31xmxMX) |
| Encoder rotativo **EC11** | [link](https://link.amazon/B07W6b2Hl) | [link](https://s.click.aliexpress.com/e/_c4mOWMgx) |
| Connettori USB-C maschio (×2) | [link](https://link.amazon/B05VsOknj) | [link](https://s.click.aliexpress.com/e/_c3VZ4EAP) |
| Presa USB-C femmina a 6 fili | [link](https://link.amazon/B0ddG6zcZ) | [link](https://s.click.aliexpress.com/e/_c3mbz087) |
| Altoparlante 3070 | [link](https://amzn.to/48bumpJ) | [link](https://s.click.aliexpress.com/e/_c4NQslWX) |
| Connettori JST 1.25 mm, 2 poli, cavo 10 cm | — | [link](https://s.click.aliexpress.com/e/_DBzkKsz) |
| Cavo siliconato **28 AWG** | [link](https://link.amazon/B02q02WXp) | [link](https://s.click.aliexpress.com/e/_c3tGK7dZ) |
| Cavo siliconato **20 AWG** | [link](https://link.amazon/B03sq3T1N) | [link](https://s.click.aliexpress.com/e/_c3tGK7dZ) |
| Header femmina | [link](https://link.amazon/B0czeKnC4) | [link](https://s.click.aliexpress.com/e/_c4sftRzJ) |
| Assortimento guaina termorestringente | [link](https://link.amazon/B0bKNcuRt) | [link](https://s.click.aliexpress.com/e/_c37YmbT7) |
| Grasso PTFE (per gli ingranaggi) | [link](https://link.amazon/B0f4svxoP) | — |

*Alcuni link sono link affiliati: se compri da lì, sostieni il progetto senza spendere di più.*

### Schema elettrico

Lo schema pratico completo è in [`schema_elettrico_Galagone.pdf`](schema_elettrico_Galagone.pdf). Ha due pagine, una per ciascuna delle **due versioni del modulo MCP23017** che si trovano in commercio. Le due versioni hanno i pin disposti in modo diverso, quindi segui la pagina che corrisponde al modulo che hai.

<img width="2255" height="1600" alt="Screenshot 2026-12-05 alle 22 56 38" src="https://github.com/user-attachments/assets/922db091-09e0-4c2e-add6-b0ab10dd6673" />
<img width="2258" height="1594" alt="Screenshot 2026-12-05 alle 22 56 53" src="https://github.com/user-attachments/assets/5a233ef7-3010-458d-833b-256bd637e44f" />

Il cablaggio, in breve:

- **Display e scheda**: due spine USB-C maschio entrano nelle porte USB-C della JC1060P470C. Il connettore a pettine della scheda porta fuori I2C, i finecorsa (SWITCHES) e le fasi del motore (PHASE); l'altoparlante si collega al suo JST.
- **Perno rotante**: tutti i fili tra la base e lo schermo (USB-1, USB-2, I2C, SWITCHES, PHASE, SPEAKER) passano **nel foro centrale dell'ingranaggio che ruota**. Usa **cavo siliconato**: è morbido e regge le torsioni.
- **Base**: il joystick, i pulsanti A/B/X, COIN, START e l'encoder EC11 vanno al **MCP23017** (I2C). Il motore 28BYJ-48 è pilotato dall'**ULN2003**. Due **microswitch** (SWITCH 1 e SWITCH 2) fanno da fine corsa per la rotazione. L'alimentazione entra dalla **presa USB-C** posteriore, e c'è una **USB-A** sul pannello.

### Stampa 3D

Tutti i pezzi da stampare in 3D sono da farsi nei colori che meglio preferite, in PLA, tranne tutta la parte relativa agli ingranaggi o comunque parti meccaniche sollecitate che vanno fatte in ABS con risoluzione 0.16mm.
I Piedini di gomma ovviamente vanno fatti in TPU.
<img width="1105" height="1038" alt="Screenshot 2026-12-05 alle 23 06 40" src="https://github.com/user-attachments/assets/4c8d7147-a320-43d7-bc6b-e47a3188ff65" />

---

## Firmware

### Requisiti di Arduino IDE

| Voce | Valore |
|---|---|
| Core | **esp32** di Espressif, versione **3.3.8** |
| Scheda | **ESP32P4 Dev Module** |
| Flash Size | **16MB (128Mb)** |
| Partition Scheme | **GALAGONE 15MB (15MB APP, no SPIFFS)** |
| PSRAM | **Enabled** |
| USB Mode | **Hardware CDC and JTAG** |

Le altre voci restano al valore predefinito.

<!-- TODO: spiegare dove si trova e come si installa lo schema di partizione "GALAGONE 15MB" -->

### Scegliere il pannello LCD (schede V1 / V2)

Dai lotti 2026, Guition monta sulla JC1060P470C un LCD diverso, sempre dietro lo stesso controller **JD9165**. Cambiano la sequenza di inizializzazione, i timing video e il pin di reset (**GPIO 0** invece di **27**). Se la configurazione è sbagliata, lo schermo mostra righe colorate oppure resta nero.

Da fuori le due schede sono identiche e il software non riesce a distinguerle. Quella nuova ha la sigla **"V2"** sull'etichetta posteriore.

- **Per cambiare variante:** tieni premuti **COIN + START** mentre accendi. La scelta si inverte, viene salvata e resta valida anche dopo lo spegnimento e dopo un nuovo caricamento del firmware. Il Monitor seriale (115200 baud) dice sempre quale pannello è in uso.
- **In alternativa:** in `esp_lcd_jd9165.h` metti `JD9165_FORZA_VARIANTE` a `1` (pannello vecchio) o a `2` (nuovo). Così il meccanismo viene saltato del tutto. Vedi `pannello_cfg.h`.

### MicroSD

La scheda va formattata in **FAT32**. Le ROM NEO GEO e NES e i dati laserdisc si leggono da lì. Senza microSD il resto del mobile funziona comunque.

<!-- TODO: descrivere la struttura delle cartelle attesa sulla microSD -->

---

## ESP32-C6: gamepad Bluetooth e WiFi

Il gamepad Bluetooth e il WiFi passano dall'ESP32-C6 montato sulla scheda, che ha un suo firmware (**C6_BLE_Bridge_V2**). GALAGONE riesce a riprogrammarlo da solo: si va in **IMPOSTAZIONI → PROGRAMMA ESP32C6**, senza PC, senza esptool e senza caricare un secondo programma sul P4.

Il firmware va nella cartella **`/C6`** della microSD, in uno di questi due formati:

**Modo 1 — file unico**
```
/C6/firmware.bin        -> scritto da 0x0
```
È il formato dei firmware già pronti, come l'esp-hosted di ESPHome o il JC-C6-slave di Guition.

**Modo 2 — i quattro file del bridge**
```
/C6/bootloader.bin      -> 0x0
/C6/partitions.bin      -> 0x8000
/C6/boot_app0.bin       -> 0xE000
/C6/app.bin             -> 0x10000
```
Sono i file che Arduino IDE esporta da C6_BLE_Bridge_V2 con *Sketch → Esporta binario compilato*. **Non** usare il file `..._merged.bin`. Per aggiornare il bridge basta sostituirli sulla card, senza toccare GALAGONE.

Prima di scrivere, la console confronta gli MD5: se il C6 ha già quel firmware, non riscrive niente. Alla fine si riavvia da sola.

---

## Novità della v1.1 (13 novembre 2026)

- Supporto alle **due varianti di pannello** della JC1060P470C (V1 e V2)
- Niente più lampo azzurro all'accensione: il framebuffer viene azzerato prima di accendere la retroilluminazione
- Musica di benvenuto più bassa (`SPLASH_VOL_PCT` in `chooser.cpp`)
- Nuova voce **IMPOSTAZIONI → PROGRAMMA ESP32C6**

---

## La famiglia
SPINNERINO: https://youtu.be/w0VBSTasEfM
GALAGINO: https://youtu.be/Nz3LRrY3Ukw
SPINNERINO+: https://youtu.be/VE9SN8RUckk

<div align="center">
<img width="3461" height="1887" alt="GALAGINI" src="https://github.com/user-attachments/assets/a6abda95-2c0a-4d88-9530-fa97cf6fe616" />
</div>

---

## Autori

- **Marco Prunca**
- **Davide Gatti** — [Survival Hacking](https://www.survivalhacking.it)

## Licenza

Questo progetto è distribuito con licenza
**Creative Commons – Attribuzione – Non Commerciale 4.0 Internazionale (CC BY-NC 4.0)**.

Puoi condividerlo e modificarlo liberamente, **citando l’autore**
(Davide Gatti / [survivalhacking](https://github.com/survivalhacking)) e **senza scopi commerciali**.

🔗 [https://creativecommons.org/licenses/by-nc/4.0/](https://creativecommons.org/licenses/by-nc/4.0/)

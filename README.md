<div align="center">

# 🕹️ GALAGONE

### 🌍 Scegli la lingua / Choose your language

🇮🇹 **[Italiano](#italiano)** &nbsp;&nbsp;|&nbsp;&nbsp; 🇬🇧 **[English](#english)**

</div>

---

<a name="italiano"></a>

<div align="center">

# 🇮🇹 GALAGONE — Italiano

🇬🇧 *[Go to the English version](#english)*

**Mobile arcade da tavolo con schermo che ruota da solo, basato su ESP32-P4**

*Un progetto di **Marco Prunca** e **Davide Gatti** — [Survival Hacking](https://www.survivalhacking.it)*

🎬 **Video del progetto:** [DG028 - Galagone: Il cabinato arcade con schermo che ruota da solo !](https://youtu.be/mdvo5AykCnc)

<img width="1109" height="1272" alt="OR" src="https://github.com/user-attachments/assets/ede6a36c-665c-4de4-b2dd-6083675b24f9" />
<img width="1928" height="2160" alt="Vert" src="https://github.com/user-attachments/assets/b4d092bd-b32e-4ec5-adaf-ee8388c0702c" /> 

</div>

---

## Cos'è

GALAGONE è un piccolo cabinato arcade stampato in 3D. Lo fa funzionare una sola scheda **GUITION JC1060P470C**, che monta un ESP32-P4, un ESP32-C6 e un display 7" da 1024×600. È l'evoluzione naturale del Galagino e dello Spinnerino.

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
| Motore passo-passo **28BYJ-48 + driver ULN2003** | [link](https://link.amazon/B08DazVHP) | [link](https://s.click.aliexpress.com/e/_c3IKTcs9) |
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

---

### Schema elettrico

Lo schema pratico completo è in [`schema_elettrico_Galagone.pdf`](schema_elettrico_Galagone.pdf). Ha due pagine, una per ciascuna delle **due versioni del modulo MCP23017** che si trovano in commercio. Le due versioni hanno i pin disposti in modo diverso, quindi segui la pagina che corrisponde al modulo che hai.

<img width="2255" height="1600" alt="Screenshot 2026-12-05 alle 22 56 38" src="https://github.com/user-attachments/assets/922db091-09e0-4c2e-add6-b0ab10dd6673" />
<img width="2258" height="1594" alt="Screenshot 2026-12-05 alle 22 56 53" src="https://github.com/user-attachments/assets/5a233ef7-3010-458d-833b-256bd637e44f" />

Il cablaggio, in breve:

- **Display e scheda**: due spine USB-C maschio entrano nelle porte USB-C della JC1060P470C. Il connettore a pettine della scheda porta fuori I2C, i finecorsa (SWITCHES) e le fasi del motore (PHASE); l'altoparlante si collega al suo JST.
- **Perno rotante**: tutti i fili tra la base e lo schermo (USB-1, USB-2, I2C, SWITCHES, PHASE, SPEAKER) passano **nel foro centrale dell'ingranaggio che ruota**. Usa **cavo siliconato**: è morbido e regge le torsioni.
- **Base**: il joystick, i pulsanti A/B/X, COIN, START e l'encoder EC11 vanno al **MCP23017** (I2C). Il motore 28BYJ-48 è pilotato dall'**ULN2003**. Due **microswitch** (SWITCH 1 e SWITCH 2) fanno da fine corsa per la rotazione. L'alimentazione entra dalla **presa USB-C** posteriore, e c'è una **USB-A** sul pannello.

### Stampa 3D

Tutti i pezzi si stampano in **PLA**, nei colori che preferite.

Gli ingranaggi e le altre parti meccaniche sotto sforzo vanno stampati in **ABS** con risoluzione **0,16 mm**.

<img width="1105" height="1038" alt="Screenshot 2026-12-05 alle 23 06 40" src="https://github.com/user-attachments/assets/4c8d7147-a320-43d7-bc6b-e47a3188ff65" />

Anche le parti per la modifica del joystick vanno in **ABS**, con la normale risoluzione da **0,20 mm**.

<img width="804" height="351" alt="Screenshot 2026-12-05 alle 23 20 52" src="https://github.com/user-attachments/assets/38a9fad1-fbab-4585-bec4-4d77642f99a4" />

I piedini di gomma vanno ovviamente stampati in **TPU**.

<img width="293" height="238" alt="Screenshot 2026-12-05 alle 23 21 26" src="https://github.com/user-attachments/assets/6d90cd66-4c40-4fdf-acb9-650299ac288e" />

---

## Firmware

Il firmware **non si compila così com'è**: i giochi hanno bisogno dei dati delle ROM, convertiti nel formato che si aspetta il GALAGONE. La procedura completa è questa:

1. **Preparazione con Galagone Maker**: dalle tue ROM e dai tuoi pacchetti Daphne genera gli header del firmware e i file della microSD
2. **microSD**: copia i file generati su una scheda FAT32
3. **ESP32-C6**: carica il firmware del bridge Bluetooth
4. **Partizione**: installa lo schema "GALAGONE 15MB" nell'Arduino IDE
5. **Compilazione**: apri `GALAGONE/GALAGONE.ino` e carica

### 1. Preparazione: Galagone Maker

**Galagone Maker** è uno strumento con interfaccia grafica, uguale su Windows, Mac e Linux. Prende le tue ROM MAME e i tuoi pacchetti Daphne e li trasforma nei file che servono al firmware:

- gli **header** dentro `GALAGONE/`, per i giochi che hanno la ROM in flash
- i file della **microSD**, per i giochi che leggono la ROM dalla scheda, il Neo Geo e i quattro laserdisc

È l'adattamento al GALAGONE dello *Spinnerino Maker* di Alessandro Porcheddu. Le istruzioni dettagliate sono nel suo README; qui sotto c'è il riassunto.

**Metti i tuoi file nelle cartelle giuste**

| Cosa | Dove | Note |
|---|---|---|
| ROM MAME, una zip per gioco | `ROMS/` | Col nome di MAME (`galaga.zip`, `dkong.zip`...). L'elenco è in `ROMS/LEGGIMI.txt` |
| Pacchetti Daphne + `dl2_319.bin` | `VIDEO/` | Facoltativi. L'elenco è in `VIDEO/LEGGIMI.txt` |
| Giochi PC Engine (`.pce`) | `ROMS/PC ENGINE/` | Facoltativi. Il nome del file diventa il nome nel menu |
| Giochi NES (`.nes`) | `ROMS/NES/` | Facoltativi. Nel menu compare il nome senza le parti tra parentesi |

Non servono tutte le zip: il gioco che manca non parte, ma il progetto si compila lo stesso grazie a un header segnaposto vuoto.

**Avvia lo strumento**

- **Windows**: doppio clic su `prepara.bat`
- **Mac e Linux**: nel Terminale, `bash prepara.sh`

La prima volta ci mette un paio di minuti: scarica un Python portatile con Pillow e NumPy dentro la sua cartella. Non installa niente sul sistema.

**Premi Prova, poi Prepara**

- **Prova** controlla in pochi minuti, senza toccare niente, che tutto andrà bene. Se in fondo compare **PROVA SUPERATA**, si può procedere.
- **Prepara** fa la conversione vera. I laserdisc vengono convertiti per ultimi e possono richiedere molto tempo. Se i video li hai già fatti, spunta **Salta i laserdisc** oppure usa `prepara_senza_laserdisc`.

Servono le zip **esattamente del set MAME atteso**. Il firmware non è MAME: ogni gioco ha un emulatore scritto a mano e ogni convertitore conosce un solo set. Non si possono aggiungere giochi semplicemente aggiungendo zip.

### 2. MicroSD

La scheda va formattata in **FAT32**. Galagone Maker mette tutto in `DA COPIARE SU SD/`, e dalla sua finestra può anche formattare la scheda (etichetta `GALAGONE`) e copiarci i file. In alternativa copia a mano il contenuto della cartella nella radice della scheda.

Per aggiungere giochi PC Engine o NES in un secondo momento non serve rifare la preparazione: copia i `.pce` nella cartella `roms` della microSD e i `.nes` nella cartella `nes`.

Senza microSD il resto del mobile funziona comunque; mancano solo i giochi che leggono da lì.

### 3.0 Compilazione
## REQUISITI IDE 

- Core: "esp32" di Espressif, versione 3.3.8
- Scheda: "ESP32P4 Dev Module"
- Flash Size: "16MB (128Mb)"
- Partition: "GALAGONE 15MB (15MB APP, no SPIFFS)"
- PSRAM: "Enabled"
- USB Mode:  Hardware CDC and JTAG
- Le altre voci restano al loro default.

### SCELTA DEL PANNELLO
Le tre versioni di modulo sono identiche all'esterno e NON si distinguono via software, perciò è necessario intervenire diversamente.

Esistono due moduli il "V1" e il "V2" che montano il chip ESP32P4 di vecchia generazione < 3.0.  Per compilare correttamente è necessario nei tools selezionare il Chip Variant: Before v3.00 

PER CAMBIARE: si tengono premuti COIN e START mentre la scheda si accende.
La scelta si inverte, viene salvata e vale da subito, anche dopo spegnimenti e nuovi caricamenti del firmware. Il Monitor seriale (115200) dice sempre quale pannello e' in uso.

In alternativa, in esp_lcd_jd9165.h: JD9165_FORZA_VARIANTE a 1 (pannello vecchio) o 2 (nuovo) salta del tutto il meccanismo. Vedi pannello_cfg.h.
Esiste un nuovo modulo "V3" che monta il chip ESP32P4 di nuova generazione > 3.0. Per compilare correttamente è necessario nei tools selezionare il Chip Variant: v3.00 or newer 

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

## Software
**v1.0 (17 novembre 2026) - Prima Release
**V1.1 (19 dicembre 2026) - Aggiunto supporto per pannelli V3

---

## La famiglia

- **SPINNERINO**: https://youtu.be/w0VBSTasEfM
- **GALAGINO**: https://youtu.be/Nz3LRrY3Ukw
- **SPINNERINO+**: https://youtu.be/VE9SN8RUckk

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

<br>

<p align="center">⬆️ <a href="#italiano">Torna all'inizio</a> · 🇬🇧 <a href="#english">English version</a></p>

---
---

<a name="english"></a>

<div align="center">

# 🇬🇧 GALAGONE — English

🇮🇹 *[Vai alla versione italiana](#italiano)*

**Tabletop arcade cabinet with a self-rotating screen, based on ESP32-P4**

*A project by **Marco Prunca** and **Davide Gatti** — [Survival Hacking](https://www.survivalhacking.it)*

🎬 **Project video:** [DG028 - Galagone: Il cabinato arcade con schermo che ruota da solo !](https://youtu.be/mdvo5AykCnc) *(in Italian)*

<img width="1109" height="1272" alt="OR" src="https://github.com/user-attachments/assets/ede6a36c-665c-4de4-b2dd-6083675b24f9" />
<img width="1928" height="2160" alt="Vert" src="https://github.com/user-attachments/assets/b4d092bd-b32e-4ec5-adaf-ee8388c0702c" /> 

</div>

---

## What it is

GALAGONE is a small 3D-printed arcade cabinet. It runs on a single **GUITION JC1060P470C** board, which carries an ESP32-P4, an ESP32-C6 and a 7" 1024×600 display. It is the natural evolution of the Galagino and the Spinnerino.

The screen sits on a **motorized panel** that rotates by 90°. For horizontal games it stays horizontal; when you launch a vertical shoot'em up, the motor turns it to vertical by itself. You play with a joystick, Sanwa buttons and a knob (EC11 encoder) for spinner games. You can also connect a Bluetooth gamepad.

<div align="center">
<img width="1673" height="2160" alt="Vert1" src="https://github.com/user-attachments/assets/d145118b-3411-4d34-826c-7b162aaed6db" /> <img width="1674" height="2053" alt="Orizz1" src="https://github.com/user-attachments/assets/a11e1557-c5d5-424f-9f12-8b48078df71c" />

</div>

## What it runs

| Category | Content |
|---|---|
| **PC Engine / TurboGrafx-16** | built-in emulator |
| **NEO GEO** | Metal Slug and others (ROMs from microSD) |
| **NES** | *nofrendo* engine, `.nes` ROMs from microSD |
| **Laser Disc** | Dragon's Lair, Space Ace and other laserdisc titles (data from microSD) |
| **Arcade games** | classic horizontal games |
| **Vertical shoot'em ups** | the screen rotates 90° by itself |
| **Spinner games** | knob-controlled games (e.g. Arkanoid) using the EC11 encoder |

The main menu also includes:
- **DISPLAY CALIBRATION**: controls the motor that rotates the panel
- **SETTINGS**: language (Italian/English), brightness, button mapping, autofire, knob sensitivity, fair mode and ESP32-C6 programming

> ⚠️ **ROMs:** this repository contains no ROMs or game data. Only use ROMs you have the right to use.

---

## Controls

| Where | Control | Action |
|---|---|---|
| Menu | **UP / DOWN / LEFT / RIGHT** | move through the items; hold to scroll the list |
| Menu | **A** or **FIRE** | opens the item or launches the game |
| Menu | **START** | back to the previous menu |
| Anywhere | Hold **COIN** for 2 s + **UP/DOWN** | adjusts the volume |
| In game | Hold **START** for 3 s | quits the game and goes back to its list |
| At power-on | Hold **COIN + START** | switches the LCD panel variant |

**Fair mode** (turn it on in SETTINGS): if nobody touches anything in the menus for 30 seconds, a random game from ARCADE GAMES or SHOOT'EM UP starts.

---

## Hardware

### Bill of materials (BOM)

| Component | Amazon | AliExpress |
|---|---|---|
| ESP32-P4 module **JC1060P470C-I-W-Y** (7" display) | — | [link](https://s.click.aliexpress.com/e/_c3zTX5Wx) |
| **MCP23017** I/O expander | [link](https://link.amazon/B02HHQQAh) | [link](https://s.click.aliexpress.com/e/_c4LjWfab) |
| USB 2.0 connector (USB-A) | [link](https://link.amazon/B06Dj2UPv) | [link](https://s.click.aliexpress.com/e/_c3B6D2WB) |
| **Sanwa 24 mm** buttons | [link](https://link.amazon/B0dYB1wFA) | [link](https://s.click.aliexpress.com/e/_c35FPzEb) |
| **28BYJ-48** stepper motor **+ ULN2003 driver** | [link](https://link.amazon/B08DazVHP) | [link](https://s.click.aliexpress.com/e/_c30aZ4ll) |
| Joystick | [link](https://link.amazon/B04DQfMoL) | [link](https://s.click.aliexpress.com/e/_c3IKjEtz) |
| M3 / M2 screw assortment | [link (M3)](https://link.amazon/B0h1pxr9C) | [link (M2)](https://s.click.aliexpress.com/e/_c4pKjORt) |
| Bent-lever microswitch (end stop, ×2) | [link](https://link.amazon/B0eJsK6WE) | [link](https://s.click.aliexpress.com/e/_c31xmxMX) |
| **EC11** rotary encoder | [link](https://link.amazon/B07W6b2Hl) | [link](https://s.click.aliexpress.com/e/_c4mOWMgx) |
| USB-C male connectors (×2) | [link](https://link.amazon/B05VsOknj) | [link](https://s.click.aliexpress.com/e/_c3VZ4EAP) |
| 6-wire USB-C female socket | [link](https://link.amazon/B0ddG6zcZ) | [link](https://s.click.aliexpress.com/e/_c3mbz087) |
| 3070 speaker | [link](https://amzn.to/48bumpJ) | [link](https://s.click.aliexpress.com/e/_c4NQslWX) |
| JST 1.25 mm connectors, 2-pin, 10 cm cable | — | [link](https://s.click.aliexpress.com/e/_DBzkKsz) |
| **28 AWG** silicone wire | [link](https://link.amazon/B02q02WXp) | [link](https://s.click.aliexpress.com/e/_c3tGK7dZ) |
| **20 AWG** silicone wire | [link](https://link.amazon/B03sq3T1N) | [link](https://s.click.aliexpress.com/e/_c3tGK7dZ) |
| Female headers | [link](https://link.amazon/B0czeKnC4) | [link](https://s.click.aliexpress.com/e/_c4sftRzJ) |
| Heat-shrink tubing assortment | [link](https://link.amazon/B0bKNcuRt) | [link](https://s.click.aliexpress.com/e/_c37YmbT7) |
| PTFE grease (for the gears) | [link](https://link.amazon/B0f4svxoP) | — |

*Some links are affiliate links: buying through them supports the project at no extra cost to you.*

---

### Schematic

The full practical schematic is in [`schema_elettrico_Galagone.pdf`](schema_elettrico_Galagone.pdf). It has two pages, one for each of the **two versions of the MCP23017 module** you can find on the market. The two versions have different pin layouts, so follow the page that matches your module.

<img width="2255" height="1600" alt="Screenshot 2026-12-05 alle 22 56 38" src="https://github.com/user-attachments/assets/922db091-09e0-4c2e-add6-b0ab10dd6673" />
<img width="2258" height="1594" alt="Screenshot 2026-12-05 alle 22 56 53" src="https://github.com/user-attachments/assets/5a233ef7-3010-458d-833b-256bd637e44f" />

Wiring in short:

- **Display and board**: two male USB-C plugs go into the USB-C ports of the JC1060P470C. The board's pin header carries I2C, the end stops (SWITCHES) and the motor phases (PHASE); the speaker connects to its JST socket.
- **Rotating pivot**: all the wires between the base and the screen (USB-1, USB-2, I2C, SWITCHES, PHASE, SPEAKER) run **through the central hole of the rotating gear**. Use **silicone wire**: it's soft and handles twisting well.
- **Base**: the joystick, the A/B/X buttons, COIN, START and the EC11 encoder go to the **MCP23017** (I2C). The 28BYJ-48 motor is driven by the **ULN2003**. Two **microswitches** (SWITCH 1 and SWITCH 2) act as end stops for the rotation. Power comes in through the rear **USB-C socket**, and there's a **USB-A** port on the panel.

### 3D printing

All parts are printed in **PLA**, in whatever colours you like.

The gears and the other mechanical parts under stress must be printed in **ABS** at **0.16 mm** layer height.

<img width="1105" height="1038" alt="Screenshot 2026-12-05 alle 23 06 40" src="https://github.com/user-attachments/assets/4c8d7147-a320-43d7-bc6b-e47a3188ff65" />

The joystick modification parts also go in **ABS**, at the normal **0.20 mm** layer height.

<img width="804" height="351" alt="Screenshot 2026-12-05 alle 23 20 52" src="https://github.com/user-attachments/assets/38a9fad1-fbab-4585-bec4-4d77642f99a4" />

The rubber feet are, of course, printed in **TPU**.

<img width="293" height="238" alt="Screenshot 2026-12-05 alle 23 21 26" src="https://github.com/user-attachments/assets/6d90cd66-4c40-4fdf-acb9-650299ac288e" />

---

## Firmware

The firmware **does not compile as it is**: the games need the ROM data, converted into the format GALAGONE expects. The full procedure is:

1. **Preparation with Galagone Maker**: generates the firmware headers and the microSD files from your ROMs and Daphne packages
2. **microSD**: copy the generated files to a FAT32 card
3. **ESP32-C6**: flash the Bluetooth bridge firmware
4. **Partition**: install the "GALAGONE 15MB" partition scheme in the Arduino IDE
5. **Build**: open `GALAGONE/GALAGONE.ino` and upload

### 1. Preparation: Galagone Maker

**Galagone Maker** is a tool with a graphical interface that works the same on Windows, Mac and Linux. It takes your MAME ROMs and your Daphne packages and turns them into the files the firmware needs:

- the **headers** inside `GALAGONE/`, for the games whose ROM is stored in flash
- the **microSD** files, for the games that read their ROM from the card, the Neo Geo and the four laserdisc games

It is the GALAGONE adaptation of Alessandro Porcheddu's *Spinnerino Maker*. Detailed instructions are in its own README; here's a summary.

**Put your files in the right folders**

| What | Where | Notes |
|---|---|---|
| MAME ROMs, one zip per game | `ROMS/` | With their MAME name (`galaga.zip`, `dkong.zip`...). The list is in `ROMS/LEGGIMI.txt` |
| Daphne packages + `dl2_319.bin` | `VIDEO/` | Optional. The list is in `VIDEO/LEGGIMI.txt` |
| PC Engine games (`.pce`) | `ROMS/PC ENGINE/` | Optional. The file name becomes the menu name |
| NES games (`.nes`) | `ROMS/NES/` | Optional. The menu shows the name without the parts in brackets |

You don't need every zip: a missing game simply won't start, but the project still compiles thanks to an empty placeholder header.

**Start the tool**

- **Windows**: double-click `prepara.bat`
- **Mac and Linux**: in the Terminal, `bash prepara.sh`

The first time it takes a couple of minutes: it downloads a portable Python with Pillow and NumPy into its own folder. Nothing gets installed on your system.

**Press Prova, then Prepara**

- **Prova** (Test) checks in a few minutes, without changing anything, that everything will go well. If **PROVA SUPERATA** (test passed) appears at the end, you can go ahead.
- **Prepara** (Prepare) does the actual conversion. The laserdisc games are converted last and can take a long time. If you've already made the videos, tick **Salta i laserdisc** (skip laserdiscs) or use `prepara_senza_laserdisc`.

The zips must be **exactly the expected MAME set**. The firmware is not MAME: each game has a hand-written emulator and each converter knows only one set. You can't add games just by adding zips.

### 2. MicroSD

The card must be formatted **FAT32**. Galagone Maker puts everything in `DA COPIARE SU SD/` ("copy to SD"), and from its window it can also format the card (label `GALAGONE`) and copy the files onto it. Otherwise, copy the contents of that folder to the root of the card by hand.

To add PC Engine or NES games later you don't need to redo the preparation: copy the `.pce` files into the `roms` folder of the microSD and the `.nes` files into the `nes` folder.

Without a microSD the rest of the cabinet still works; only the games that read from it are missing.

### 3.0 Compilation
## IDE REQUIREMENTS
- Core: Espressif "esp32", version 3.3.8
- Board: "ESP32P4 Dev Module"
- Flash Size: "16MB (128Mb)"
- Partition: "GALAGONE 15MB (15MB APP, no SPIFFS)"
- PSRAM: "Enabled"
- USB Mode: Hardware CDC and JTAG
- All other settings remain at their default values.

### PANEL SELECTION
The three module versions are externally identical and CANNOT be distinguished via software, so different procedures are required.
There are two modules, "V1" and "V2", which feature an older-generation ESP32P4 chip (< 3.0). To compile correctly, you must select the following option under Tools: Chip Variant: Before v3.00

TO SWITCH: Hold down COIN and START while powering on the board.
The selection is toggled, saved, and takes effect immediately. It remains valid even after powering the board off and uploading new firmware.
The Serial Monitor (115200 baud) always reports which panel is currently in use.

Alternatively, in esp_lcd_jd9165.h, set JD9165_FORZA_VARIANTE to 1 (old panel) or 2 (new panel) to completely bypass this mechanism. See pannello_cfg.h.
A new module, "V3", is also available. It features a new-generation ESP32P4 chip (> 3.0). To compile correctly, you must select the following option under Tools: Chip Variant: v3.00 or newer

## ESP32-C6: Bluetooth gamepad and WiFi

The Bluetooth gamepad and WiFi go through the ESP32-C6 mounted on the board, which runs its own firmware (**C6_BLE_Bridge_V2**). GALAGONE can reprogram it by itself: go to **SETTINGS → PROGRAM ESP32C6**. No PC, no esptool, and no second sketch to load on the P4.

The firmware goes in the **`/C6`** folder of the microSD, in one of these two formats:

**Mode 1 — single file**
```
/C6/firmware.bin        -> written from 0x0
```
This is the format of ready-made firmware, such as ESPHome's esp-hosted or Guition's JC-C6-slave.

**Mode 2 — the four bridge files**
```
/C6/bootloader.bin      -> 0x0
/C6/partitions.bin      -> 0x8000
/C6/boot_app0.bin       -> 0xE000
/C6/app.bin             -> 0x10000
```
These are the files Arduino IDE exports from C6_BLE_Bridge_V2 with *Sketch → Export Compiled Binary*. Do **not** use the `..._merged.bin` file. To update the bridge, just replace them on the card, without touching GALAGONE.

Before writing, the console compares the MD5 checksums: if the C6 already has that firmware, nothing is rewritten. When it's done, it restarts by itself.

---

## Software
**v1.0 (17 november 2026) - Prima Release
**V1.1 (19 dicember 2026) - Add support for V3 guition panels

---

## The family

- **SPINNERINO**: https://youtu.be/w0VBSTasEfM
- **GALAGINO**: https://youtu.be/Nz3LRrY3Ukw
- **SPINNERINO+**: https://youtu.be/VE9SN8RUckk

<div align="center">
<img width="3461" height="1887" alt="GALAGINI" src="https://github.com/user-attachments/assets/a6abda95-2c0a-4d88-9530-fa97cf6fe616" />
</div>

---

## Authors

- **Marco Prunca**
- **Davide Gatti** — [Survival Hacking](https://www.survivalhacking.it)

## License

This project is released under the
**Creative Commons – Attribution – NonCommercial 4.0 International (CC BY-NC 4.0)** license.

You are free to share and adapt it, as long as you **credit the author**
(Davide Gatti / [survivalhacking](https://github.com/survivalhacking)) and **do not use it for commercial purposes**.

🔗 [https://creativecommons.org/licenses/by-nc/4.0/](https://creativecommons.org/licenses/by-nc/4.0/)

<br>

<p align="center">⬆️ <a href="#english">Back to top</a> · 🇮🇹 <a href="#italiano">Versione italiana</a></p>

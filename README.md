<div align="center">

# 🕹️ GALAGONE

**Mobile arcade da tavolo con schermo che ruota da solo, basato su ESP32-P4**

*Un progetto di **Marco Prunca** e **Davide Gatti** — [Survival Hacking](https://www.survivalhacking.it)*

🎬 **Video del progetto:** [DG028 - Galagone: Il cabinato arcade con schermo che ruota da solo !](https://youtu.be/mdvo5AykCnc)

![Versione](https://img.shields.io/badge/firmware-v1.0-orange)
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

Tutti i pezzi da stampare in 3D sono da farsi nei colori che meglio preferite, in PLA

Tutta la parte relativa agli ingranaggi o comunque parti meccaniche sollecitate che vanno fatte in ABS con risoluzione 0.16mm.
<img width="1105" height="1038" alt="Screenshot 2026-12-05 alle 23 06 40" src="https://github.com/user-attachments/assets/4c8d7147-a320-43d7-bc6b-e47a3188ff65" />

Le parti per la modifica del joystick anche loro vanno fatte in ABS con risluzione normale da 0.20mm
<img width="804" height="351" alt="Screenshot 2026-12-05 alle 23 20 52" src="https://github.com/user-attachments/assets/38a9fad1-fbab-4585-bec4-4d77642f99a4" />

I Piedini di gomma ovviamente vanno fatti in TPU.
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

## Software v1.0 (17 novembre 2026)
**Prima release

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

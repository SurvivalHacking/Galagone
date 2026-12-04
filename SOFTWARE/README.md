# PREPARA aka Galagone Maker

Uno strumento con finestra, uguale su **Windows**, **Mac** e **Linux**, che fa da solo la parte di *preparazione* del **GALAGONE**: prende le tue ROM MAME e i tuoi pacchetti Daphne e li trasforma nei file che servono al firmware.

Si avvia con `prepara.bat` (Windows) o `prepara.sh` (Mac e Linux) e mostra cosa c'è, cosa manca e cosa sta succedendo.

---

## Il progetto e i ringraziamenti

Il **GALAGONE** è un cabinato arcade basato su ESP32-P4 con schermo da 7" (GUITION JC1060P470C): decine di classici arcade, quattro laserdisc (Dragon's Lair, Space Ace, Dragon's Lair 2, Cliff Hanger), il Neo Geo, il PC Engine e il NES.

- **Marco Prunca** e **Davide Gatti** di **Survival Hacking** ([github.com/survivalhacking](https://github.com/survivalhacking)): il progetto GALAGONE.
- **Alessandro Porcheddu**: lo **Spinnerino Maker**, lo strumento con finestra scritto per lo Spinnerino Plus. Qui è lo stesso, adattato al GALAGONE.

Grazie anche a chi ha fatto le cose su cui ci si appoggia:

- **galagino** di Till Harbaum, da cui discendono molti convertitori di ROM;
- **DirkSimple** di Ryan C. Gordon, da cui vengono gli script di gioco di Dragon's Lair e Cliff Hanger;
- **MAME**, riferimento per ogni gioco portato;
- **python-build-standalone** (Astral), per il Python portatile;
- **FFmpeg**, con le build di BtbN (Windows) ed evermeet.cx (Mac);
- **Pillow** e **NumPy**.

### Licenza

Lo Spinnerino Maker è distribuito con licenza **Creative Commons Attribuzione - Non Commerciale 4.0 (CC BY-NC 4.0)**, e così questa sua versione per il GALAGONE.

<https://creativecommons.org/licenses/by-nc/4.0/>

---

## Cosa NON c'è in questo pacchetto

**Nessun dato delle ROM dei giochi e nessun video dei laserdisc.** Le ROM e i pacchetti Daphne te li procuri tu; questo pacchetto contiene solo il codice e i convertitori che, dai tuoi file, rifanno tutto quello che serve:

- gli **header** che il firmware si aspetta dentro `GALAGONE\` (i giochi che hanno la ROM in flash);
- i file della **microSD** (i giochi che leggono la ROM dalla scheda, il Neo Geo, i quattro laserdisc).

Nel pacchetto degli header di ROM resta solo la **forma vuota** (`CONVERTITORI\SEGNAPOSTO\`): serve a far compilare il progetto anche quando una zip non ce l'hai. Quel gioco, semplicemente, non parte.

---

## Come si usa

### 1. Metti i tuoi file

| Cosa | Dove | Note |
|---|---|---|
| ROM MAME, una zip per gioco | `ROMS\` | Col nome che hanno in MAME (`galaga.zip`, `dkong.zip`...). L'elenco è in `ROMS\LEGGIMI.txt`. |
| Pacchetti Daphne + `dl2_319.bin` | `VIDEO\` | Facoltativi. L'elenco è in `VIDEO\LEGGIMI.txt`. |
| Giochi PC Engine (`.pce`) | `ROMS\PC ENGINE\` | Facoltativi. Il nome del file è il nome nel menu. |
| Giochi NES (`.nes`) | `ROMS\NES\` | Facoltativi. Il nome del file, senza le parti tra parentesi, è il nome nel menu. Un gioco europeo va col nome che contiene `(Europe)`. |

Per aggiungere giochi PC Engine o NES **dopo**, non serve rifare niente: si copiano i `.pce` nella cartella `roms` della microSD e i `.nes` nella cartella `nes`.

Non servono tutte: i giochi di cui manca la zip semplicemente non vengono rigenerati.

### 2. Avvia

**Windows**: doppio clic su `prepara.bat`.

**Mac e Linux**: apri il Terminale, scrivi `bash` seguito da uno spazio, trascina `prepara.sh` dentro la finestra e premi Invio.

La prima volta ci vuole un paio di minuti, perché scarica e prepara l'ambiente (un Python tutto dentro questa cartella, con Pillow e NumPy). Dalla seconda parte subito.

### 3. Premi Prova, poi Prepara

**Prova** dice in pochi minuti se Prepara andrà bene, senza toccare niente. Fa girare tutti i convertitori delle ROM dentro una copia del pacchetto (la cartella `_PROVA`, cancellata alla fine). Dei laserdisc controlla ffmpeg, le quattro zip e lo spazio sul disco, e converte un solo clip di Dragon's Lair. Se in fondo c'è **PROVA SUPERATA**, premi **Prepara**. Gli errori completi finiscono in `prova_errori.txt`.

Per rifare tutto **tranne i laserdisc** c'è `prepara_senza_laserdisc.bat` (Windows, doppio clic) o `prepara_senza_laserdisc.sh` (Mac e Linux): è `prepara` con la casella **Salta i laserdisc** già spuntata.

Alla fine la riga di stato dice quanti convertitori sono andati bene, quanti non avevano la zip e quanti hanno dato errore. Se hai messo i pacchetti Daphne, i laserdisc vengono convertiti in coda: può volerci molto tempo.

---

## La finestra

### Materiale

| Riga | Cosa dice | Pulsante |
|---|---|---|
| **ROM MAME** | Quante delle zip attese sono in `ROMS\`. | Apri cartella |
| **Laserdisc** | Quanti dei quattro pacchetti Daphne sono in `VIDEO\`. | Apri cartella |
| **ffmpeg** | Se c'è. Serve ai laserdisc e ai suoni di Dragon's Lair. | Installa: lo scarica in `FFMPEG\`. |
| **Header firmware** | Quanti header sono pronti, sul totale di quelli che i convertitori generano. | Cosa manca... |
| **Ambiente** | Versione di Python e presenza di Pillow e NumPy. | |

### Opzioni

- **Salta i laserdisc**: non converte i video. Va spuntata quando aggiungi una ROM nuova e i video li hai già fatti.
- **Rifai anche i loghi**: di norma non serve. I loghi sono già nel pacchetto.
- **Solo il gioco**: scrivi un pezzo del nome (per esempio `galaga`) per lanciare soltanto quei convertitori.

### La microSD

La riga **microSD** copia `DA COPIARE SU SD` nella radice della scheda, se vuoi formattandola prima in FAT32 (etichetta `GALAGONE`). La copia salta i file già presenti uguali, e alla fine li ricontrolla tutti. Il GALAGONE vuole la scheda in **FAT32**.

Il pulsante **Formatta** formatta soltanto, senza copiare niente: la scheda scelta diventa FAT32 con etichetta `GALAGONE`. Prima chiede conferma e mostra quanti file ci sono sulla scheda. Non formatta niente che superi la misura massima di una microSD, né il disco da cui gira il programma.

---

## Cosa c'è nella cartella

```
prepara.bat            avvio su Windows
prepara.sh             avvio su Mac e Linux
prepara_senza_laserdisc.bat / .sh   come sopra, con "Salta i laserdisc" già spuntata
galagone_tool.py       lo strumento con la finestra
prepara.py             il motore: fa girare i convertitori in fila
LEGGIMI.txt            le istruzioni passo per passo
CONVERTITORI\          i convertitori, l'indice degli header, i segnaposto
GALAGONE\              il firmware: qui dentro arrivano gli header convertiti
P4_C6_Programmer\      lo sketch che programma l'ESP32-C6 del Bluetooth
installa_partizione_15mb.bat / .sh + galagone_15mb.csv   la partizione per l'IDE

ROMS\                  QUI le tue zip MAME (e i .pce / .nes)
VIDEO\                 QUI i tuoi pacchetti Daphne
DA COPIARE SU SD\      qui arrivano i file per la microSD

.venv\  .python\  FFMPEG\  log\     li crea lo strumento
```

Cancellata la cartella, sul computer non resta niente: nessun programma installato, nessuna voce nel PATH o nel registro.

---

## Come funziona sotto

`prepara.py` fa girare ogni convertitore in un processo suo, dentro un piccolo ambiente (`CONVERTITORI\_ambiente.py`) che porta ogni percorso al posto giusto del pacchetto: le zip in `ROMS\`, gli header dove dice `CONVERTITORI\INDICE_HEADER.txt`, i file della scheda in `DA COPIARE SU SD\`. Così i convertitori non hanno bisogno di sapere dove sta il pacchetto.

**La catena a due passi.** Sei giochi (Donkey Kong, Donkey Kong Jr, Donkey Kong 3, Bubble Bobble, Gyruss, Xevious) sono nati dal porting SPINNERINO PLUS: i loro convertitori leggono gli header di quel porting. Per questo `romconv_00_catena_spinnerino.py` rifà prima quegli header dalle tue zip, con i convertitori originali dello Spinnerino (in `CONVERTITORI\_spinnerino\`), dentro `CONVERTITORI\SPINNERINO\`; poi girano i convertitori del GALAGONE.

**I laserdisc** li fa `build_laserdisc.py`: dal pacchetto Daphne direttamente ai file della scheda, un gioco alla volta. Si può interrompere: al giro dopo salta i clip già fatti.

---

## Si possono usare altre ROM MAME?

**No, non aggiungendo zip.** Il firmware non è MAME: contiene un emulatore scritto a mano per ogni gioco. E ogni convertitore conosce un solo set: dentro c'è scritto il nome della zip e quello di ogni file al suo interno. Una zip che il firmware non conosce viene ignorata; una zip col nome giusto ma di un set diverso funziona solo se dentro i file hanno gli stessi nomi, altrimenti il convertitore dà errore e dice quale file non trova.

---

## Dopo la preparazione

1. La microSD: se non l'ha già fatta lo strumento, copia il contenuto di `DA COPIARE SU SD\` nella radice di una scheda FAT32.
2. Programma l'ESP32-C6 con `P4_C6_Programmer`.
3. Installa la partizione con `installa_partizione_15mb.bat` (Windows) o `installa_partizione_15mb.sh` (Mac/Linux).
4. Apri `GALAGONE\GALAGONE.ino` con l'Arduino IDE e compila: le impostazioni sono scritte in cima al file e in `LEGGIMI.txt`.

---

## Se qualcosa non torna

| Sintomo | Cosa fare |
|---|---|
| `prepara.bat` dice che non riesce a scaricare Python | Manca internet o un antivirus ha bloccato il download. Riprova. |
| Su Mac: "permission denied" su `prepara.sh` | Lancialo con `bash prepara.sh`. |
| `ERRORE` su un convertitore | Apri `prepara_errori.txt`: c'è l'errore intero, percorso compreso. |
| Un convertitore dice che non trova un file nella zip | La zip è di un set diverso da quello atteso. Serve quel set. |
| Un gioco dice "MANCA/ERRATO" sul GALAGONE | Il suo file sulla scheda non è quello giusto: rilancia prepara per quel gioco e ricopia la sua cartella. |
| Vuoi ripartire da zero | Cancella `.venv` e `.python` e rilancia. |

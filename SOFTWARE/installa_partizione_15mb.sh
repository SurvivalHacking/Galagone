#!/usr/bin/env bash
# ===========================================================================
#  installa_partizione_15mb.sh - schema "GALAGONE 15MB" (16 MB, 15 di APP)
#  Gemello per macOS e Linux di installa_partizione_15mb.bat (Windows).
#  ⚠️ I DUE VANNO TENUTI ALLINEATI: se si cambia il layout o il nome, si
#     cambiano tutti e due (stessa regola dei conv_all.bat/.sh dei converter).
#
#  FA TRE COSE:
#    1. copia galagone_15mb.csv nel core ESP32
#    2. registra la voce in boards.txt (tre righe in fondo)
#    3. SBLOCCA LA CACHE DELL'IDE, che e' il vero motivo per cui "la prima
#       volta non la trova"
#
#  ⚠️ PERCHE' IL PUNTO 3 SERVE: Arduino IDE 2.x tiene in cache COMPRESSA la
#     lista delle opzioni di scheda LEGATA AL PERCORSO DELLO SKETCH. Aggiungere
#     la voce a boards.txt non basta, e nemmeno riavviare l'IDE, perche' il
#     daemon arduino-cli resta vivo dopo la chiusura e tiene boards.txt in
#     memoria. Rinominare la cartella dello sketch "funziona" solo perche' crea
#     un percorso nuovo, senza cache: e' un giro largo, non il fix.
#
#  ⚠️ DA RILANCIARE DOPO OGNI AGGIORNAMENTO DEL CORE ESP32: l'aggiornamento
#     riscrive boards.txt e la cartella partitions, e la voce sparisce.
#
#  USO:  chmod +x installa_partizione_15mb.sh && ./installa_partizione_15mb.sh
# ===========================================================================
set -u

NOME="galagone_15mb"
QUI="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

echo
echo " ==== GALAGONE - installazione partizione 15 MB ===="
echo

# --- dove stanno le cose, secondo il sistema -------------------------------
case "$(uname -s)" in
  Darwin)
    CORE="$HOME/Library/Arduino15/packages/esp32/hardware/esp32"
    IDEDATA="$HOME/Library/Application Support/arduino-ide"
    IDEPROC="Arduino IDE"
    ;;
  Linux)
    CORE="$HOME/.arduino15/packages/esp32/hardware/esp32"
    IDEDATA="$HOME/.config/arduino-ide"
    IDEPROC="arduino-ide"
    ;;
  *)
    echo " ERRORE: sistema non riconosciuto ($(uname -s))."
    echo "         Su Windows usa installa_partizione_15mb.bat"
    exit 1
    ;;
esac

# --- l'IDE deve essere CHIUSO ----------------------------------------------
if pgrep -f "$IDEPROC" >/dev/null 2>&1; then
    echo " FERMO: l'Arduino IDE e' APERTO."
    echo "        Chiudilo del tutto e rilancia questo script."
    exit 1
fi

# --- 0. trova il core installato -------------------------------------------
if [ ! -d "$CORE" ]; then
    echo " ERRORE: non trovo il core ESP32 in"
    echo "         $CORE"
    echo "         Installalo dall'IDE (Gestore schede) e rilancia."
    exit 1
fi
VER="$(ls -1 "$CORE" | sort -V | tail -1)"
if [ -z "$VER" ]; then
    echo " ERRORE: nessuna versione del core in $CORE"
    exit 1
fi
DEST="$CORE/$VER"
echo " core ESP32 trovato: $VER"
echo

if [ ! -f "$QUI/$NOME.csv" ]; then
    echo " ERRORE: manca $QUI/$NOME.csv"
    echo "         Deve stare nella stessa cartella di questo script."
    exit 1
fi

# --- 1. tabella delle partizioni -------------------------------------------
cp -f "$QUI/$NOME.csv" "$DEST/tools/partitions/$NOME.csv" || {
    echo " ERRORE: non riesco a copiare il .csv."; exit 1; }
echo " [1/3] tabella copiata in tools/partitions/$NOME.csv"

# --- 2. registrazione in boards.txt ----------------------------------------
if grep -q "PartitionScheme\.$NOME=" "$DEST/boards.txt" 2>/dev/null; then
    echo " [2/3] la voce era gia' in boards.txt: non tocco niente"
else
    [ -f "$DEST/boards.txt.bak_prima_cabinatone15" ] || \
        cp "$DEST/boards.txt" "$DEST/boards.txt.bak_prima_cabinatone15"
    {
        echo
        echo "esp32p4.menu.PartitionScheme.$NOME=GALAGONE 15MB (15MB APP, no SPIFFS)"
        echo "esp32p4.menu.PartitionScheme.$NOME.build.partitions=$NOME"
        echo "esp32p4.menu.PartitionScheme.$NOME.upload.maximum_size=15728640"
    } >> "$DEST/boards.txt"
    echo " [2/3] voce aggiunta a boards.txt"
fi

# --- 3. il daemon e la cache della UI --------------------------------------
if pkill -f "arduino-cli" >/dev/null 2>&1; then
    echo " [3/3] daemon arduino-cli TERMINATO (teneva boards.txt in memoria)"
else
    echo " [3/3] daemon arduino-cli: non era in esecuzione"
fi

STAMP="$(date +%Y%m%d_%H%M)"
for C in "Local Storage" "Session Storage" "IndexedDB"; do
    if [ -d "$IDEDATA/$C" ]; then
        if mv "$IDEDATA/$C" "$IDEDATA/$C.bak_$STAMP" 2>/dev/null; then
            echo "       cache \"$C\" messa da parte"
        else
            echo "       ATTENZIONE: non riesco a spostare \"$C\" (IDE ancora aperto?)"
        fi
    fi
done

cat <<'FINE'

 ------------------------------------------------------------------
  FATTO.

  Ora riapri l'Arduino IDE: rigenera la cache da solo e trovera'
  la voce SENZA bisogno di rinominare la cartella del progetto.

  Strumenti > Partition Scheme > "GALAGONE 15MB"
  APP disponibile: 15.728.640 byte (15 MB)

  NOTA: le vecchie cache restano li' come .bak_... - l'IDE perde solo
  lo stato della finestra (schede aperte, recenti), non i progetti.
 ------------------------------------------------------------------

FINE

@echo off
setlocal
rem ===========================================================================
rem  installa_partizione_15mb.bat - schema "GALAGONE 15MB" (16 MB, 15 di APP)
rem
rem  FA TRE COSE:
rem    1. copia galagone_15mb.csv nel core ESP32
rem    2. registra la voce in boards.txt (tre righe in fondo)
rem    3. SBLOCCA LA CACHE DELL'IDE, che e' il vero motivo per cui "la prima
rem       volta non la trova"
rem
rem  !! PERCHE' IL PUNTO 3 SERVE (misurato, non dedotto):
rem     Arduino IDE 2.x tiene in cache COMPRESSA la lista delle opzioni di
rem     scheda LEGATA AL PERCORSO DELLO SKETCH, in %APPDATA%\arduino-ide\
rem     (Local Storage, Session Storage, IndexedDB). Aggiungere la voce a
rem     boards.txt non basta e NEMMENO riavviare l'IDE, perche' il daemon
rem     arduino-cli.exe resta vivo dopo la chiusura e tiene boards.txt in
rem     memoria. Rinominare la cartella dello sketch "funziona" solo perche'
rem     crea un percorso nuovo, senza cache: e' un giro largo, non il fix.
rem     Il fix e': chiudere l'IDE, uccidere il daemon, spostare le tre cartelle
rem     di cache. Al riavvio l'IDE le rigenera e la voce compare.
rem
rem  !! DA RILANCIARE DOPO OGNI AGGIORNAMENTO DEL CORE ESP32: l'aggiornamento
rem     riscrive boards.txt e la cartella partitions, e la voce sparisce.
rem
rem  !! QUESTO FILE VA TENUTO IN ASCII PURO. Con accenti o simboli cmd.exe
rem     interpreta i commenti come comandi e sputa decine di errori. Provato.
rem ===========================================================================

set "CORE=%LOCALAPPDATA%\Arduino15\packages\esp32\hardware\esp32"
set "NOME=galagone_15mb"
set "IDEDATA=%APPDATA%\arduino-ide"

echo.
echo  ==== GALAGONE - installazione partizione 15 MB ====
echo.

rem --- l'IDE deve essere CHIUSO -------------------------------------------
tasklist /fi "IMAGENAME eq Arduino IDE.exe" 2>nul | find /i "Arduino IDE.exe" >nul
if not errorlevel 1 (
    echo  FERMO: l'Arduino IDE e' APERTO.
    echo         Chiudilo del tutto e rilancia questo file.
    goto :fine
)

rem --- 0. trova il core installato ----------------------------------------
set "VER="
for /f "delims=" %%V in ('dir /b /ad "%CORE%" 2^>nul') do set "VER=%%V"
if "%VER%"=="" (
    echo  ERRORE: non trovo il core ESP32 in
    echo          %CORE%
    echo          Installalo dall'IDE ^(Gestore schede^) e rilancia.
    goto :fine
)
set "DEST=%CORE%\%VER%"
echo  core ESP32 trovato: %VER%
echo.

if not exist "%~dp0%NOME%.csv" (
    echo  ERRORE: manca "%~dp0%NOME%.csv"
    echo          Deve stare nella stessa cartella di questo .bat.
    goto :fine
)

rem --- 1. tabella delle partizioni -----------------------------------------
copy /y "%~dp0%NOME%.csv" "%DEST%\tools\partitions\%NOME%.csv" >nul
if errorlevel 1 (
    echo  ERRORE: non riesco a copiare il .csv.
    goto :fine
)
echo  [1/3] tabella copiata in tools\partitions\%NOME%.csv

rem --- 2. registrazione in boards.txt --------------------------------------
findstr /c:"PartitionScheme.%NOME%=" "%DEST%\boards.txt" >nul 2>&1
if not errorlevel 1 (
    echo  [2/3] la voce era gia' in boards.txt: non tocco niente
) else (
    if not exist "%DEST%\boards.txt.bak_prima_cabinatone15" (
        copy /y "%DEST%\boards.txt" "%DEST%\boards.txt.bak_prima_cabinatone15" >nul
    )
    >>"%DEST%\boards.txt" echo.
    >>"%DEST%\boards.txt" echo esp32p4.menu.PartitionScheme.%NOME%=GALAGONE 15MB ^(15MB APP, no SPIFFS^)
    >>"%DEST%\boards.txt" echo esp32p4.menu.PartitionScheme.%NOME%.build.partitions=%NOME%
    >>"%DEST%\boards.txt" echo esp32p4.menu.PartitionScheme.%NOME%.upload.maximum_size=15728640
    echo  [2/3] voce aggiunta a boards.txt
)

rem --- 3. il daemon e la cache della UI ------------------------------------
taskkill /f /im arduino-cli.exe >nul 2>&1
if errorlevel 1 (
    echo  [3/3] daemon arduino-cli: non era in esecuzione
) else (
    echo  [3/3] daemon arduino-cli TERMINATO ^(teneva boards.txt in memoria^)
)

set "STAMP=%DATE:~-4%%DATE:~3,2%%DATE:~0,2%_%TIME:~0,2%%TIME:~3,2%"
set "STAMP=%STAMP: =0%"
for %%C in ("Local Storage" "Session Storage" "IndexedDB") do (
    if exist "%IDEDATA%\%%~C" (
        move "%IDEDATA%\%%~C" "%IDEDATA%\%%~C.bak_%STAMP%" >nul 2>&1
        if errorlevel 1 (
            echo        ATTENZIONE: non riesco a spostare "%%~C" ^(IDE ancora aperto?^)
        ) else (
            echo        cache "%%~C" messa da parte
        )
    )
)

echo.
echo  ------------------------------------------------------------------
echo   FATTO.
echo.
echo   Ora riapri l'Arduino IDE: rigenera la cache da solo e trovera'
echo   la voce SENZA bisogno di rinominare la cartella del progetto.
echo.
echo   Strumenti ^> Partition Scheme ^> "GALAGONE 15MB"
echo   APP disponibile: 15.728.640 byte ^(15 MB^)
echo.
echo   NOTA: le vecchie cache restano li' come .bak_... - l'IDE perde
echo   solo lo stato della finestra (schede aperte, recenti), non i
echo   progetti. Si possono cancellare quando tutto funziona.
echo  ------------------------------------------------------------------

:fine
echo.
pause

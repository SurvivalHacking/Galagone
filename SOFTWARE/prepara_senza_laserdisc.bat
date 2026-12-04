@echo off
rem ===========================================================================
rem  GALAGONE - prepara_senza_laserdisc.bat   (Windows)
rem                                  gemello Mac/Linux: prepara_senza_laserdisc.sh
rem
rem  E' prepara.bat, con la casella "Salta i laserdisc" GIA' SPUNTATA.
rem  Le ROM si convertono tutte, i quattro laserdisc (ore di lavoro) no: i
rem  loro file gia' fatti in DA COPIARE SU SD restano come sono.
rem  Serve quando aggiungi o rifai una ROM e i video li hai gia'.
rem
rem  Senza finestra, nel terminale:
rem      prepara_senza_laserdisc.bat --terminale
rem
rem  ATTENZIONE: %* va PRIMA di --senza-video. prepara.bat guarda solo il
rem  primo argomento per sapere se lavorare nel terminale: messo dopo,
rem  --terminale finiva dentro una finestra invisibile.
rem ===========================================================================
call "%~dp0prepara.bat" %* --senza-video

#!/bin/bash
# ===========================================================================
#  GALAGONE - prepara_senza_laserdisc.sh   (Mac e Linux)
#                                  gemello Windows: prepara_senza_laserdisc.bat
#
#  E' prepara.sh, con la casella "Salta i laserdisc" GIA' SPUNTATA.
#  Le ROM si convertono tutte, i quattro laserdisc (ore di lavoro) no: i
#  loro file gia' fatti in DA COPIARE SU SD restano come sono.
#  Serve quando aggiungi o rifai una ROM e i video li hai gia'.
#
#  COME SI LANCIA: apri il Terminale, scrivi   bash   poi uno spazio,
#  trascina questo file dentro la finestra e premi Invio.
#  Senza finestra:   bash prepara_senza_laserdisc.sh --terminale
#
#  ATTENZIONE: "$@" va PRIMA di --senza-video. prepara.sh guarda solo il
#  primo argomento per sapere se lavorare nel terminale.
# ===========================================================================
cd "$(dirname "$0")" || exit 1
exec bash ./prepara.sh "$@" --senza-video

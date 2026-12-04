#!/usr/bin/env python3

# --- ancoraggio alla RADICE DEL PROGETTO ------------------------------------
import os as _os
def _project_root():
    d = _os.path.dirname(_os.path.abspath(__file__))
    for cand in (d, _os.path.dirname(d)):
        if _os.path.isfile(_os.path.join(cand, "GALAGONE.ino")):
            return cand
    return d
_os.chdir(_project_root())
# ----------------------------------------------------------------------------
# Genera i file `nof_mapNNN.c` di RADICE, uno per mapper del motore NES.
#
# ⛔⛔ PERCHE' UNO PER MAPPER, e non tutti insieme
# I 41 mapper di nofrendo sono scritti per essere compilati SEPARATAMENTE e
# usano tutti gli stessi nomi per le proprie variabili `static`: `latch`,
# `regs`, `irq_counter`. Messi nella stessa unita' di compilazione collidono —
# verificato provandoli a coppie: **41 mapper, 41 unita' necessarie**, nessuna
# coppia convive.
#
# ⛔ E non si possono nemmeno tenere solo i cinque che servono ai giochi di
# oggi (0, 1, 2, 3, 4): `nes/mmclist.c` li elenca TUTTI e 41 con un `extern`,
# quindi togliendone uno non lega piu'. Le due strade sarebbero: tagliare
# anche mmclist.c — ma allora il banco di prova offline e il firmware
# supporterebbero insiemi DIVERSI, cioe' si proverebbe una cosa e se ne
# spedirebbe un'altra ([[feedback_verify_against_source_not_copy]]) — oppure
# compilarli tutti. Si compilano tutti: sono CODICE, quindi stanno in flash e
# non tolgono un byte di RAM agli altri giochi.
#
# ⭐ Il vantaggio non e' solo di pulizia: con tutti i mapper dentro, una
# cartuccia nuova parte quasi sempre **senza toccare il firmware**.
#
# USO: python make_nofrendo_units.py         (rigenera; dice cosa cambia)
#      python make_nofrendo_units.py --pulisci   (li cancella tutti)
# ----------------------------------------------------------------------------
import glob
import sys

MAPPERS = "machines/nes/nofrendo/mappers"
PREFISSO = "nof_map"

TESTA = """/* ============================================================================
** %s — mapper %s del motore NES. FILE GENERATO da
** make_nofrendo_units.py: non modificarlo a mano, si rigenera.
**
** Sta da solo perche' ogni mapper di nofrendo usa gli stessi nomi per le sue
** variabili `static` (`latch`, `regs`, `irq_counter`) e nella stessa unita' di
** compilazione collidono. Vedi nofrendo_core.c per il quadro d'insieme.
** ==========================================================================*/
#include "%s"
"""


def nome_unita(src):
    return PREFISSO + os.path.basename(src)[3:]


import os


def main():
    pulisci = "--pulisci" in sys.argv
    vecchi = sorted(glob.glob(PREFISSO + "*.c"))

    if pulisci:
        for v in vecchi:
            os.remove(v)
        print("cancellati %d file" % len(vecchi))
        return

    srcs = sorted(glob.glob(os.path.join(MAPPERS, "*.c")))
    if not srcs:
        raise SystemExit("ERRORE: non trovo %s/ — sei nella cartella giusta?" % MAPPERS)

    voluti = set()
    nuovi = cambiati = uguali = 0
    for s in srcs:
        dst = nome_unita(s)
        voluti.add(dst)
        testo = TESTA % (dst, os.path.basename(s)[3:-2], s.replace("\\", "/"))
        if not os.path.exists(dst):
            nuovi += 1
        elif open(dst, "r", encoding="utf-8").read() != testo:
            cambiati += 1
        else:
            uguali += 1
            continue
        open(dst, "w", encoding="utf-8").write(testo)

    # ⭐ Gli ORFANI vanno tolti: un'unita' che nomina un mapper non piu'
    #    presente non compila, e un file generato che nessuno rigenera e' la
    #    spia di un rollback ([[feedback_harness_orfani_segnalano_rollback]]).
    orfani = [v for v in vecchi if v not in voluti]
    for o in orfani:
        os.remove(o)

    print("mapper trovati: %d" % len(srcs))
    print("  nuovi %d, aggiornati %d, gia' a posto %d, orfani rimossi %d"
          % (nuovi, cambiati, uguali, len(orfani)))


if __name__ == "__main__":
    main()

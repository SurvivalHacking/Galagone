# ============================================================================
# romconv_console_sd.py — i giochi delle due CONSOLE emulate dal GALAGONE.
#
# PC Engine e NES non hanno bisogno di conversione: il firmware legge i file
# .pce e .nes cosi' come sono, dalla microSD. Questo script li porta solo al
# posto giusto:
#     ROMS\PC ENGINE\*.pce  ->  DA COPIARE SU SD\roms\
#     ROMS\NES\*.nes        ->  DA COPIARE SU SD\nes\
# I nomi dei file diventano i nomi nel menu: chiamali come vuoi vederli.
# ============================================================================
import os, sys

QUI   = os.path.dirname(os.path.abspath(__file__))
RAD   = os.path.dirname(QUI)
ROMS  = os.path.join(RAD, "ROMS")
SD    = os.path.join(RAD, "DA COPIARE SU SD")
COPPIE = ((os.path.join(ROMS, "PC ENGINE"), ".pce", os.path.join(SD, "roms")),
          (os.path.join(ROMS, "NES"),       ".nes", os.path.join(SD, "nes")))


def main():
    totale = 0
    for src, est, dst in COPPIE:
        os.makedirs(src, exist_ok=True)        # cosi' la cartella si vede anche vuota
        n = 0
        for nome in sorted(os.listdir(src)):
            if not nome.lower().endswith(est):
                continue
            os.makedirs(dst, exist_ok=True)
            with open(os.path.join(src, nome), "rb") as a, \
                    open(os.path.join(dst, nome), "wb") as b:
                b.write(a.read())
            n += 1
        print("  %-10s %3d giochi %s" % (os.path.basename(src), n, est))
        totale += n
    if not totale:
        # facoltative: non e' un errore, prepara lo riporta come «niente»
        print("ROMS\\PC ENGINE\\ e ROMS\\NES\\ sono vuote (sono facoltative)")
    return 0


sys.exit(main())

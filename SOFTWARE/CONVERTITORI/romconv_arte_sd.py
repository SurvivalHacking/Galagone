# ============================================================================
# romconv_arte_sd.py — porta in DA COPIARE SU SD\ l'ARTE della microSD:
# le copertine dei giochi (arcade\*.scr, neogeo\*.scr), gli sfondi dei menu
# (menubg.scr, laserdisc_bg.scr, mm_bg.scr), le tessere del menu di avvio
# (chooser_*.scr) e il tema Magazine Madness (mm_*.mgi).
#
# Sono immagini fatte da noi (loghi, foto, volantini), NON dati delle ROM:
# viaggiano gia' pronte in CONVERTITORI\arte_sd\, come i loghi in flash.
# Non serve nessuna zip.
# ============================================================================
import os, sys

QUI = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(QUI, "arte_sd")
DST = os.path.join(os.path.dirname(QUI), "DA COPIARE SU SD")


def main():
    n = 0
    for r, _ds, fs in os.walk(SRC):
        for nome in fs:
            src = os.path.join(r, nome)
            dst = os.path.join(DST, os.path.relpath(src, SRC))
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            # ⚠️ niente shutil.copyfile: confronta sorgente e destinazione con
            # os.stat, e sotto lo shim lo stat di un file che non esiste ancora
            # puo' ritrovare la SORGENTE (SameFileError). Si legge e si scrive.
            with open(src, "rb") as a, open(dst, "wb") as b:
                b.write(a.read())
            n += 1
    print("  arte della SD: %d file" % n)
    return 0 if n else 1


sys.exit(main())

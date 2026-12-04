# ============================================================================
# romconv_pce_incorporata.py — il gioco PC Engine INCORPORATO nel firmware.
#
# Il PC Engine del GALAGONE legge i .pce dalla microSD (li porta li'
# romconv_console_sd.py). Se pero' sulla scheda non ne trova nessuno, parte
# il gioco incorporato in flash: GALAGONE\rtype_rom.h (sul GALAGONE originale
# e' R-Type). Quell'header e' una ROM, quindi qui non c'e': lo si rifa' da un
# .pce tuo, con pce_to_header.py.
#
# Ingresso : ROMS\PC ENGINE\*.pce  (si preferisce quello col nome «R-Type»,
#            altrimenti il primo in ordine alfabetico)
# Uscita   : GALAGONE\rtype_rom.h  (l'array si chiama comunque rtype_rom)
# Senza .pce resta il SEGNAPOSTO: il progetto compila, e il PC Engine senza
# giochi sulla scheda non parte.
# ============================================================================
import os, shutil, subprocess, sys, tempfile

QUI  = os.path.dirname(os.path.abspath(__file__))
RAD  = os.path.dirname(QUI)
SRC  = os.path.join(RAD, "ROMS", "PC ENGINE")
OUT  = os.path.join(RAD, "GALAGONE", "rtype_rom.h")


def main():
    os.makedirs(SRC, exist_ok=True)
    pce = sorted(n for n in os.listdir(SRC) if n.lower().endswith(".pce"))
    if not pce:
        print("manca ROMS\\PC ENGINE\\*.pce (facoltativo: resta il segnaposto)")
        return 1
    scelto = next((n for n in pce if "r-type" in n.lower() or "rtype" in n.lower()), pce[0])
    tmp = tempfile.mkdtemp(prefix="pce_")
    try:
        h = os.path.join(tmp, "rtype_rom.h")
        p = subprocess.run([sys.executable, os.path.join(QUI, "pce_to_header.py"),
                            os.path.join(SRC, scelto), h, "rtype"],
                           capture_output=True, text=True)
        if p.returncode != 0 or not os.path.isfile(h):
            print((p.stdout or "") + (p.stderr or ""))
            print("ERRORE: pce_to_header.py non ha scritto l'header")
            return 2
        with open(h, "rb") as a, open(OUT, "wb") as b:
            b.write(a.read())
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    print("  rtype_rom.h  <- %s" % scelto)
    return 0


sys.exit(main())

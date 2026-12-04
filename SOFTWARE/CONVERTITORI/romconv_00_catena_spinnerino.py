# ============================================================================
# romconv_00_catena_spinnerino.py — il PRIMO PASSO della catena a due passi.
#
# Sei giochi del GALAGONE sono nati dal porting SPINNERINO PLUS, e i loro
# convertitori (romconv_dkong.py, romconv_dkongjr.py, romconv_dkong3.py,
# romconv_boblbobl.py, romconv_gyruss.py, romconv_xevious_h2bin.py) non leggono
# la zip MAME: leggono gli HEADER di quel porting, che hanno la grafica gia'
# decodificata, ruotata e con le patch applicate.
#
# Questo script rifa' quegli header DALLE TUE ZIP, con i convertitori ORIGINALI
# del pacchetto SPINNERINO PLUS (copiati in _spinnerino\ senza toccarli), dentro
#     CONVERTITORI\SPINNERINO\machines\<gioco>\
# (e' la cartella dove quegli script calcolano da soli la loro uscita). Poi
# prepara lancia i sei convertitori del GALAGONE, che li' li ritrovano.
#
# ⚠️ Gira SENZA lo shim del GALAGONE (lo lancia prepara direttamente): ogni
# convertitore SPINNERINO parte col SUO shim, `_spinnerino\_lancia.py`.
#
# ⛔ TAVOLOZZA DI XEVIOUS: il convertitore SPINNERINO la fa con tinte
# approssimate (la tavolozza vera ha 31 livelli di rosso e le PROM a 4 bit ne
# danno 16: non si ricava dalle ROM). Il firmware del GALAGONE controlla il CRC
# di colors.bin, quindi qui si rimette quella vera, che viaggia gia' pronta in
# _spinnerino\PRONTI\ (come le altre tavolozze non ricavabili).
# ============================================================================
import os, shutil, subprocess, sys

QUI   = os.path.dirname(os.path.abspath(__file__))
INT   = os.path.join(QUI, "_spinnerino")
ROMS  = os.path.join(os.path.dirname(QUI), "ROMS")
MACH  = os.path.join(QUI, "SPINNERINO", "machines")

# (convertitore SPINNERINO, argomenti, zip senza la quale si salta)
LAVORI = [
    ("romconv_campioni.py",      [], None),
    ("romconv_dkong.py",         [], "dkong.zip"),
    ("romconv_dkongjr.py",       [os.path.join(ROMS, "dkongjrj.zip")], "dkongjrj.zip"),
    ("romconv_dkong3.py",        [], "dkong3.zip"),
    ("romconv_boblbobl.py",      [], "boblbobl.zip"),
    ("romconv_gyruss.py",        [os.path.join(ROMS, "gyruss.zip"), os.path.join(MACH, "gyruss")], "gyruss.zip"),
    ("romconv_xevious.py",       [], "xevious.zip"),
    ("romconv_xevious_bg2c.py",  [], "xevious.zip"),
    ("romconv_xevious_gfx.py",   [], "xevious.zip"),
    ("romconv_xevious_patch.py", [], "xevious.zip"),
    ("romconv_xevious_rom1.py",  [os.path.join(ROMS, "xevious.zip"),
                                  os.path.join(MACH, "xevious", "xevious_rom_cpu1.h")], "xevious.zip"),
]


def main():
    ok, saltati, guasti = 0, [], []
    for script, args, zip_nome in LAVORI:
        if zip_nome and not os.path.isfile(os.path.join(ROMS, zip_nome)):
            saltati.append("%s (manca %s)" % (script, zip_nome))
            continue
        p = subprocess.run([sys.executable, os.path.join(INT, "_lancia.py"), script] + args,
                           cwd=INT, capture_output=True, text=True,
                           encoding="utf-8", errors="replace")
        if p.returncode != 0:
            guasti.append((script, ((p.stdout or "") + (p.stderr or "")).strip()[-800:]))
        else:
            ok += 1
    # le tavolozze vere, sopra quelle approssimate
    pronti = os.path.join(INT, "PRONTI")
    for r, _d, fs in os.walk(pronti):
        for n in fs:
            rel = os.path.relpath(os.path.join(r, n), pronti)
            dst = os.path.join(QUI, "SPINNERINO", rel)
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            shutil.copyfile(os.path.join(r, n), dst)
    # le zip scompattate dai convertitori galagino (CONVERTITORI\ROMS\_estratte):
    # sono servite, e sono file di ROM sparsi fuori da ROMS\
    shutil.rmtree(os.path.join(QUI, "ROMS"), ignore_errors=True)
    print("catena a due passi: %d convertitori SPINNERINO ok" % ok)
    for s in saltati:
        print("   saltato %s" % s)
    for s, u in guasti:
        print("   ERRORE in %s:\n%s" % (s, u))
    return 1 if guasti else 0


sys.exit(main())

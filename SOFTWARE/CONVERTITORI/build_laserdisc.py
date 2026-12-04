# ============================================================================
# build_laserdisc.py — i video dei QUATTRO laserdisc del GALAGONE, dal
# pacchetto Daphne direttamente alla microSD.
#
#   pacchetto Daphne (.m2v + .ogg + framefile)
#   -> DA COPIARE SU SD\<gioco>\  clip MJPEG 800x600 + indice .idx + audio .pcm
#
# Il GALAGONE ha lo schermo grande: basta UN passo (lo SPINNERINO, col suo
# schermo piccolo, ne fa un secondo per ridurre a 176x240). Gli script del
# passo sono gli stessi del pacchetto SPINNERINO: provati sul GALAGONE con due
# clip per gioco, escono IDENTICI byte per byte ai file che girano sul cabinato.
#
# COSA TI SERVE in VIDEO\ :  dl_ntsc.zip  ·  "Space Ace.zip"
#                            ·  "Dragon's Lair 2.zip"  ·  "Cliff Hanger.zip"
# piu' ffmpeg (in FFMPEG\ dentro il pacchetto, oppure nel PATH).
#
# ⏳ E' LUNGO: dipende dal computer, da pochi minuti a qualche ora. E' ripartibile:
# se lo interrompi, al giro dopo salta i clip gia' fatti (Cliff Hanger no: lui
# e' un file solo e si rifa' tutto, ma ci mette pochi minuti).
#
# ⛔ Ogni gioco ha la SUA catena, non sono intercambiabili:
#   dl     build_all_dl.py      lavora dentro lo zip, un clip per scena
#   ace    build_ace_video.py   un solo .m2v da 58643 frame, tagliato a 1000
#        + build_ace_audio.py   e l'audio tagliato agli STESSI confini
#   dl2    build_dl2.py         un clip per scena, ognuno col suo frame rate
#   cliff  build_cliff_video.py un solo .m2v, pezzi da 20 s (versione restaurata
#                               CH_640x480_30i.m2v + cliff.ogg)
# ============================================================================
import os, shutil, subprocess, sys, zipfile

QUI       = os.path.dirname(os.path.abspath(__file__))
PACCHETTO = os.path.dirname(QUI)
VIDEO     = os.path.join(PACCHETTO, "VIDEO")
USCITA_SD = os.path.join(PACCHETTO, "DA COPIARE SU SD")
sys.path.insert(0, QUI)
import _ffmpeg

# gioco, zip, va scompattato?, script del passo (in ordine)
GIOCHI = [
    ("dl",    "dl_ntsc.zip",         False, ["build_all_dl.py"]),
    ("ace",   "Space Ace.zip",       True,  ["build_ace_video.py", "build_ace_audio.py"]),
    ("dl2",   "Dragon's Lair 2.zip", True,  ["build_dl2.py"]),
    ("cliff", "Cliff Hanger.zip",    True,  ["build_cliff_video.py"]),
]
# Cliff Hanger: lo zip e' 2,8 GB ma servono solo due file
SOLO = {"cliff": ("ch_640x480_30i.m2v", "cliff.ogg")}


def trova_pacchetto(nome_zip):
    if not os.path.isdir(VIDEO):
        return None
    for r, _d, fs in os.walk(VIDEO):
        for n in fs:
            if n.lower() == nome_zip.lower():
                return os.path.join(r, n)
    return None


def scompatta(zip_path, dove, solo=None):
    """Torna la cartella che contiene davvero i .m2v: gli zip Daphne hanno una
    cartella dentro (`ace.daphne\\`, `lair2.daphne\\`, `cliff.daphne\\`)."""
    if not (os.path.isdir(dove) and os.listdir(dove)):
        os.makedirs(dove, exist_ok=True)
        print("    scompatto (e' grosso, qualche minuto)...", flush=True)
        with zipfile.ZipFile(zip_path) as z:
            membri = [m for m in z.namelist()
                      if not solo or os.path.basename(m).lower() in solo]
            z.extractall(dove, membri)
    for r, _d, fs in os.walk(dove):
        if any(f.lower().endswith(".m2v") for f in fs):
            return r
    return dove


def main():
    prova = "--prova" in sys.argv
    if prova:
        print("PROVA: solo due clip per gioco (Cliff Hanger escluso), la SD non sara' giocabile\n")
    ff = _ffmpeg.ffmpeg()

    fatti, saltati = 0, []
    for gioco, nome_zip, va_scompattato, passi in GIOCHI:
        zip_path = trova_pacchetto(nome_zip)
        if not zip_path:
            saltati.append("%s (manca VIDEO\\%s)" % (gioco, nome_zip))
            continue
        if prova and gioco == "cliff":
            continue
        print("\n=== %s ===" % gioco.upper(), flush=True)
        sorgente = (scompatta(zip_path, os.path.join(VIDEO, "_pack_" + gioco), SOLO.get(gioco))
                    if va_scompattato else zip_path)
        dst = os.path.join(USCITA_SD, gioco)
        os.makedirs(dst, exist_ok=True)
        guasto = False
        for s in passi:
            if prova and s == "build_ace_audio.py":
                continue          # vuole ace.meta, che in prova non si scrive
            print("  %s ..." % s, flush=True)
            if s == "build_cliff_video.py":
                cmd = [sys.executable, os.path.join(QUI, s), sorgente,
                       "--uscita", dst, "--ffmpeg", ff]
            else:
                cmd = [sys.executable, os.path.join(QUI, s), sorgente, dst] + \
                      (["--limit", "2"] if prova else [])
            if subprocess.run(cmd, cwd=QUI).returncode != 0:
                print("  %s: %s fallito" % (gioco, s))
                guasto = True
                break
        if guasto or not any(f.endswith(".mjpg") for f in os.listdir(dst)):
            saltati.append("%s (senza risultato)" % gioco)
            continue
        # build_ace_audio lascia in <gioco>\_tmp l'audio grezzo intero: sulla
        # scheda non serve a niente, e son centinaia di MB
        if not prova:
            shutil.rmtree(os.path.join(dst, "_tmp"), ignore_errors=True)
            # il pacchetto scompattato (VIDEO\_pack_<gioco>) e' servito: via,
            # in VIDEO\ restano solo le zip. Se il gioco si e' fermato a meta'
            # non si arriva qui, e la cartella resta per il giro dopo.
            if va_scompattato:
                shutil.rmtree(os.path.join(VIDEO, "_pack_" + gioco), ignore_errors=True)
        fatti += 1
        print("  %s: fatto -> DA COPIARE SU SD\\%s" % (gioco, gioco))

    for s in saltati:
        print("  salto: %s" % s)
    if not fatti:
        print("nessun laserdisc convertito")
        return 1
    print("laserdisc convertiti: %d su %d" % (fatti, len(GIOCHI)))
    return 0


sys.exit(main())

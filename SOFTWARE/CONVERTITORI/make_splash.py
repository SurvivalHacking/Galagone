#!/usr/bin/env python3
import os as _os, sys as _sys
def _project_root():
    d = _os.path.dirname(_os.path.abspath(__file__))
    # lo script vive in DUE copie (radice e "ROM CONVERTER PY"): in entrambi i
    # casi si lavora dalla RADICE del progetto ([[feedback_python_converters]]).
    if _os.path.basename(d).upper() == "ROM CONVERTER PY":
        d = _os.path.dirname(d)
    return d
_os.chdir(_project_root())
# ----------------------------------------------------------------------------
# make_splash.py — la schermata di benvenuto del CABINATONE.
#
# `chooser.cpp:splash_cold_boot()` legge **/sdcard/splash.scr** e lo disegna a
# (0,0) per 4 secondi, SOLO su accensione vera (`ESP_RST_POWERON`): dopo un
# reset software — cioe' uscendo da un gioco — viene saltato.
#   .scr = magic 0x5343 + w,h + RGB565 **little-endian**, lo stesso formato dei
#   `chooser_*.scr` (nessun byte-swap: quello serve ai pannelli SPI, non al DSI).
#
# ⚠️ LA MISURA GIUSTA E' 1024x600 ESATTI. Il codice disegna
# `dw = min(w, 1024)`, `dh = min(h, 600)` partendo dall'angolo in alto a
# sinistra: un'immagine piu' grande verrebbe **tagliata**, una piu' piccola
# lascerebbe una banda di sporco a destra e in basso. Nessuno la riscala a bordo.
#
# ⚠️ La foto sorgente e' 1408x768 (rapporto 1,833) contro 1,707 del pannello:
# NON si puo' avere tutto. Si sceglie il RITAGLIO (`ImageOps.fit`, "cover")
# invece del bordo nero, perche' e' una schermata a piena pagina e il soggetto —
# il mobile con la marquee, lo schermo, la pulsantiera e la targhetta — sta al
# centro. Si perdono ~48 pixel per lato, cioe' un'unghia dei cabinati laterali.
#
# USO:  python make_splash.py [immagine]
# Uscita: DA COPIARE SU SD/splash.scr  +  _preview_splash.png (per guardarla)
# ⛔ Va COPIATO A MANO in **/splash.scr** sulla radice della SD: non lo porta il
#    flash. Non e' un problema come per gli altri asset, perche' lo splash lo si
#    incontra solo ACCENDENDO ([[feedback_asset_dove_lo_incontra_l_utente]]).
# ----------------------------------------------------------------------------
from PIL import Image, ImageOps
import struct

W, H = 1024, 600
SRC  = _sys.argv[1] if len(_sys.argv) > 1 else "LOGHI/splah galagone nuovo.jpeg"
OUT  = "DA COPIARE SU SD/splash.scr"
PREV = "_preview_splash.png"

def to_scr(img, path):
    img = img.convert("RGB")
    w, h = img.size
    px = img.tobytes()
    out = bytearray(struct.pack("<HHH", 0x5343, w, h))
    for i in range(0, len(px), 3):
        r, g, b = px[i], px[i + 1], px[i + 2]
        out += struct.pack("<H", ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3))
    open(path, "wb").write(out)
    return w, h, len(out)

def main():
    if not _os.path.isfile(SRC):
        _sys.exit("manca l'immagine: %s" % SRC)
    src = Image.open(SRC)
    print("sorgente: %s  %dx%d  (rapporto %.4f)" % (SRC, src.size[0], src.size[1],
                                                    src.size[0] / src.size[1]))
    print("pannello: %dx%d  (rapporto %.4f)" % (W, H, W / H))
    img = ImageOps.fit(src.convert("RGB"), (W, H), Image.LANCZOS, centering=(0.5, 0.5))
    _os.makedirs(_os.path.dirname(OUT), exist_ok=True)
    w, h, n = to_scr(img, OUT)
    img.save(PREV)
    atteso = 6 + W * H * 2
    print("scritto  %s: %dx%d, %d byte" % (OUT, w, h, n))
    print("atteso                       %d byte  ->  %s" % (atteso, "OK" if n == atteso else "⛔ DIVERSO"))
    print("anteprima %s (e' esattamente cio' che si vedra')" % PREV)
    if (w, h) != (W, H):
        _sys.exit("⛔ misura sbagliata: il codice non riscala, taglia.")

main()

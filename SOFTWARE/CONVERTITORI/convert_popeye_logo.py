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
# convert_popeye_logo.py - logo del menu GIOCHI ARCADE per POPEYE.
#
# ⭐ SORGENTE: il logo del porting che gira su **SPINNERINO PLUS**, cioe'
#    `machines/popeye/popeye_logo_FULL.h` -- la versione **al 100%**, non
#    `popeye_logo.h` che e' gia' stata rimpicciolita all'80% e sta dentro una
#    cornice nera (la "regola sambi" [[feedback_tft_logo_size]], che vale per
#    quel progetto e non per questo menu).
#    E' un array RLE 224x96 di RGB565 **BYTE-SWAPPED**.
#
# USCITA: DA COPIARE SU SD/arcade/popeye.scr
#    magic 0x5343 + w,h + RGB565 LE **NATIVO**, come tutti gli altri loghi di
#    questo menu (li produce make_arcade_logos.py).
#
# ⛔⛔ LA TRAPPOLA DI QUESTO SCRIPT: **lo scambio dei due byte**. Il logo di
# SPINNERINO e' salvato per un display **SPI**, che vuole i byte invertiti; il
# pannello del CABINATONE e' **DSI** e li vuole nativi. Copiando i valori cosi'
# come sono, il rosso di POPEYE diventerebbe un azzurro sporco. E' la stessa
# trappola che sta dentro `po_rgb()` in popeye.cpp, qui vista dal lato dei dati
# invece che del codice ([[feedback_costante_del_primo_caso]]).
#
# GEOMETRIA: i 224x96 dell'originale contengono l'insegna in **224x64** con due
# fasce nere sopra e sotto (bbox 0,16 - 224,80). Le fasce si tolgono: nel menu
# il logo e' gia' centrato dal firmware, e tenerle vorrebbe dire scalare aria.
# Poi si porta a **larghezza 513** come ogni altro logo di questo menu,
# **conservando l'aspetto** -> 513x147, cioe' fra ghouls.scr (513x151) e
# hyprolym. Nessuno stiramento: [[feedback_logo_stretch_fit]] chiede lo stretch
# per i logo FULLSCREEN, non per queste insegne.
# ----------------------------------------------------------------------------
import re
import struct
from pathlib import Path
from PIL import Image

SRC = (Path(__file__).resolve().parent / "SPINNERINO" / "machines" / "popeye"
       / "popeye_logo_FULL.h")
OUT = Path("DA COPIARE SU SD/arcade/popeye.scr")
ANTEPRIMA = Path("_verify_gfx/popeye_logo_check.png")

W, H = 224, 96          # dimensioni dichiarate nell'header di SPINNERINO
WANT_W = 513            # larghezza di tutti i loghi di questo menu


def rle_decode(stream, expected):
    """Prima voce = marcatore; poi [marcatore, run-1, colore] o pixel singolo."""
    marker = stream[0]
    out = []
    i = 1
    while i < len(stream) and len(out) < expected:
        v = stream[i]
        if v == marker and i + 2 < len(stream):
            out.extend([stream[i + 2]] * (stream[i + 1] + 1))
            i += 3
        else:
            out.append(v)
            i += 1
    return (out + [0] * expected)[:expected]


def leggi_header(path):
    testo = path.read_text(encoding="utf-8", errors="replace")
    m = re.search(r"\{(.*?)\}", testo, re.DOTALL)
    if not m:
        raise SystemExit("ERRORE: nessun array in %s" % path)
    return [int(t, 16) if t.lower().startswith("0x") else int(t)
            for t in re.findall(r"0x[0-9A-Fa-f]+|\d+", m.group(1))]


def to_scr(img, path):
    img = img.convert("RGB")
    w, h = img.size
    px = img.tobytes()
    out = bytearray(struct.pack("<HHH", 0x5343, w, h))
    for i in range(0, len(px), 3):
        r, g, b = px[i], px[i + 1], px[i + 2]
        out += struct.pack("<H", ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3))
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(out)
    print("  %s: %dx%d, %d byte" % (path, w, h, len(out)))


if not SRC.is_file():
    raise SystemExit("ERRORE: manca %s" % SRC)

print("=== POPEYE: logo del menu ARCADE ===")
print("  sorgente: %s" % SRC.name)

pixel = rle_decode(leggi_header(SRC), W * H)
im = Image.new("RGB", (W, H))
put = im.load()
for y in range(H):
    for x in range(W):
        v = pixel[y * W + x]
        # ⛔ QUI si disfa lo scambio dei byte: SPI -> DSI
        s = ((v & 0xFF) << 8) | ((v >> 8) & 0xFF)
        put[x, y] = ((((s >> 11) & 0x1F) << 3),
                     (((s >> 5) & 0x3F) << 2),
                     ((s & 0x1F) << 3))

bb = im.getbbox()                      # via le fasce nere sopra e sotto
if bb:
    im = im.crop(bb)
print("  ritagliato a %dx%d (bbox %s)" % (im.size[0], im.size[1], bb))

nh = max(1, round(im.size[1] * WANT_W / im.size[0]))
im = im.resize((WANT_W, nh), Image.LANCZOS)
print("  scalato a %dx%d (aspetto conservato)" % (WANT_W, nh))

to_scr(im, OUT)

ANTEPRIMA.parent.mkdir(parents=True, exist_ok=True)
im.save(ANTEPRIMA)
print("  anteprima: %s" % ANTEPRIMA)
print("\nFatto. Copiare in /arcade/ sulla SD.")

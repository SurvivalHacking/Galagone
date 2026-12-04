#!/usr/bin/env python3
import os as _os
def _project_root():
    d = _os.path.dirname(_os.path.abspath(__file__))
    for cand in (d, _os.path.dirname(d)):
        if _os.path.isfile(_os.path.join(cand, "GALAGONE.ino")):
            return cand
    return d
_os.chdir(_project_root())
# ----------------------------------------------------------------------------
# convert_galaga88_logo.py — logo di GALAGA '88 per il menu SHOOT'EM UP
# VERTICALI, in .scr (magic 0x5343 + w,h + RGB565 LE, come tutti i loghi del menu).
#
# Stessa ricetta di make_arcade_logos.py (le funzioni sono COPIATE da li', non
# riscritte): aspetto preservato, larghezza 513 come gli altri, altezza massima
# 240 (il logo sta a y=100 e la lista parte a y=340), e sfondo bianco annerito
# per RIEMPIMENTO DAI BORDI («flood», come GAPLUS): i riflessi chiari DENTRO il
# contorno restano.
#
# Ingresso : LOGHI/galaga 88 logo.jpeg  (il logo su fondo bianco; in LOGHI c'e'
#            anche il marquee blu, «galaga 88 marquee.jpeg», non usato qui)
# Uscita   : DA COPIARE SU SD/arcade/galaga88.scr
# ----------------------------------------------------------------------------
from PIL import Image
import os, struct

SRC = os.path.join("LOGHI", "galaga 88 logo.jpeg")
OUT = os.path.join("DA COPIARE SU SD", "arcade", "galaga88.scr")
WANT_W, MAX_H = 513, 240
WHITE_TH = 200


def is_white(p):
    return p[0] >= WHITE_TH and p[1] >= WHITE_TH and p[2] >= WHITE_TH


def flood_white_to_black(im):
    """Sfondo bianco -> nero, per RIEMPIMENTO dai bordi (4-vicini)."""
    im = im.convert('RGB')
    w, h = im.size
    px = im.load()
    stack = []
    for x in range(w):
        stack.append((x, 0)); stack.append((x, h - 1))
    for y in range(h):
        stack.append((0, y)); stack.append((w - 1, y))
    seen = bytearray(w * h)
    while stack:
        x, y = stack.pop()
        if x < 0 or y < 0 or x >= w or y >= h:
            continue
        i = y * w + x
        if seen[i]:
            continue
        seen[i] = 1
        if not is_white(px[x, y]):
            continue
        px[x, y] = (0, 0, 0)
        stack.append((x + 1, y)); stack.append((x - 1, y))
        stack.append((x, y + 1)); stack.append((x, y - 1))
    return im


def to_scr(img, path):
    img = img.convert('RGB')
    w, h = img.size
    px = img.tobytes()
    out = bytearray(struct.pack('<HHH', 0x5343, w, h))
    for i in range(0, len(px), 3):
        r, g, b = px[i], px[i+1], px[i+2]
        out += struct.pack('<H', ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3))
    os.makedirs(os.path.dirname(path), exist_ok=True)
    open(path, 'wb').write(out)
    print(f"  {path}: {w}x{h}, {len(out)} byte")


def main():
    im = flood_white_to_black(Image.open(SRC))
    w, h = im.size
    tw = WANT_W
    th = round(h * tw / w)
    if th > MAX_H:
        th = MAX_H
        tw = round(w * th / h)
    to_scr(im.resize((tw, th), Image.LANCZOS), OUT)


if __name__ == "__main__":
    main()

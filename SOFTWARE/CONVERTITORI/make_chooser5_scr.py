#!/usr/bin/env python3

# --- ancoraggio alla RADICE DEL PROGETTO (inserito 2026-07-19) ---------------
# Questo script usa percorsi relativi (immagini sorgente, "DA COPIARE SU SD/").
# Ne esiste una copia in "ROM CONVERTER PY/": senza questo blocco, lanciato da
# li' non troverebbe le immagini e scriverebbe gli output nella sottocartella.
# Ci si sposta sulla cartella che contiene GALAGONE.ino, cosi' il
# comportamento e' identico da qualunque delle due posizioni.
import os as _os
def _project_root():
    d = _os.path.dirname(_os.path.abspath(__file__))
    for cand in (d, _os.path.dirname(d)):
        if _os.path.isfile(_os.path.join(cand, "GALAGONE.ino")):
            return cand
    return d
_os.chdir(_project_root())
# ----------------------------------------------------------------------------
# Genera i 5 pannelli del menu boot in .scr (magic 0x5343 + w,h + RGB565 LE),
# stesso formato di splash.scr. Menu a 5 voci in fila:
#   0 PC Engine   1 Dragon's Lair   2 Space Ace   3 Dragon's Lair II   4 Cliff Hanger
# Tessere UNIFORMI 192x260: ogni logo e' contenuto INTERO (ImageOps.pad, bordo nero),
# cosi' loghi verticali (Cliff/Space Ace) e orizzontali (DL2) restano tutti leggibili.
from PIL import Image, ImageOps
import struct

TW, TH = 192, 260          # tessera (5*192=960 +4*16 gap = 1024 esatto)
BG = (0, 0, 0)

def to_scr(img, path):
    img = img.convert('RGB')
    w, h = img.size
    px = img.tobytes()
    out = bytearray(struct.pack('<HHH', 0x5343, w, h))
    for i in range(0, len(px), 3):
        r, g, b = px[i], px[i+1], px[i+2]
        v = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
        out += struct.pack('<H', v)
    open(path, 'wb').write(out)
    print(f'  {path}: {w}x{h}, {len(out)} byte')

def tile_pad(img):
    return ImageOps.pad(img.convert('RGB'), (TW, TH), Image.LANCZOS, color=BG)

def crop_white_border(img, inset=0.03):
    # per le copertine "sticker" con bordo bianco (DL, DL2): ritaglia al disegno.
    # inset = quanto rosicchiare dopo il bbox, per togliere i residui bianchi degli
    # angoli arrotondati (il bbox e' rettangolare, gli angoli restano bianchi).
    gray = img.convert("L")
    bbox = gray.point(lambda p: 255 if p < 232 else 0).getbbox()
    if bbox:
        img = img.crop(bbox)
    W, H = img.size
    ins = int(min(W, H) * inset)
    return img.crop((ins, ins, W - ins, H - ins))

# 0 PC Engine
pce = Image.open(r"LOGHI/Gemini_Generated_Image_xuo1u1xuo1u1xuo1.png")
to_scr(tile_pad(pce), "chooser_pce.scr")

# 1 Dragon's Lair (ritaglio bordo bianco poi pad)
dl = Image.open("dragon lair.jpeg").convert("RGB")
to_scr(tile_pad(crop_white_border(dl)), "chooser_dl.scr")

# 2 Space Ace
to_scr(tile_pad(Image.open("space ace.jpeg")), "chooser_ace.scr")

# 3 Dragon's Lair II  (copertina sostituita 2026-07-14 su richiesta utente:
# era "dragon liar warp.jpeg" 584x342 senza bordo -> ora "dragons liar 2.jpeg"
# 447x447, sticker con margine bianco -> serve crop_white_border come per DL)
dl2 = Image.open("dragons liar 2.jpeg").convert("RGB")
to_scr(tile_pad(crop_white_border(dl2)), "chooser_dl2.scr")

# 4 Cliff Hanger
to_scr(tile_pad(Image.open("cliff hanger.jpeg")), "chooser_cliff.scr")

print("Fatto: 5 pannelli 192x260. Copiare i 5 chooser_*.scr nella RADICE della SD.")

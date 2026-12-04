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
# Genera le 2 immagini del menu di scelta in formato .scr (magic 0x5343 + w,h + RGB565 LE),
# lo stesso di splash.scr. Pannelli 440x460 (cover-crop), pronti da mettere sulla SD.
from PIL import Image, ImageOps
import struct

PW, PH = 448, 464          # dimensione pannello (multipli di 16: il pannello DPI del
                           # P4 vuole le coordinate X allineate a 16px, altrimenti il
                           # blit viene scartato e l'immagine non compare)

def to_scr(img, path):
    img = img.convert('RGB')
    w, h = img.size
    px = img.tobytes()     # RGB sequenziale
    out = bytearray(struct.pack('<HHH', 0x5343, w, h))
    # RGB888 -> RGB565 LE
    for i in range(0, len(px), 3):
        r, g, b = px[i], px[i+1], px[i+2]
        v = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
        out += struct.pack('<H', v)
    open(path, 'wb').write(out)
    print(f'  {path}: {w}x{h}, {len(out)} byte')

# --- Dragon's Lair: RITAGLIO AUTOMATICO del bordo bianco (sticker) ---
dl = Image.open("dragon lair.jpeg").convert("RGB")
# maschera dei pixel NON bianchi -> bounding box del disegno vero
gray = dl.convert("L")
mask = gray.point(lambda p: 255 if p < 232 else 0)  # <232 = non-bianco
bbox = mask.getbbox()
if bbox:
    dl = dl.crop(bbox)
# piccolo inset extra per mangiare gli angoli arrotondati residui
W, H = dl.size
ins = int(min(W, H) * 0.03)
dl = dl.crop((ins, ins, W - ins, H - ins))
dl = ImageOps.fit(dl, (PW, PH), Image.LANCZOS)      # riempi pannello, crop centrato
to_scr(dl, "chooser_dl.scr")

# --- PC Engine: cover-crop nel pannello (console centrata) ---
pce = Image.open(r"LOGHI/Gemini_Generated_Image_xuo1u1xuo1u1xuo1.png")
pce = ImageOps.fit(pce, (PW, PH), Image.LANCZOS)
to_scr(pce, "chooser_pce.scr")

print("Fatto.")

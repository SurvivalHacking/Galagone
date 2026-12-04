import os as _os
def _project_root():
    d = _os.path.dirname(_os.path.abspath(__file__))
    for cand in (d, _os.path.dirname(d)):
        if _os.path.isfile(_os.path.join(cand, "GALAGONE.ino")):
            return cand
    return d
_os.chdir(_project_root())
# ----------------------------------------------------------------------------
# ============================================================================
# convert_1944_logo.py — il logo di 1944 per il menu GIOCHI ARCADE.
#
# SORGENTE: LOGHI/1944 logo.png  (405x171, sfondo blu scuro)
# USCITA:   DA COPIARE SU SD/arcade/1944.scr
#
# FORMATO .scr (sd_rom.h): uint16 magic 'SC', uint16 w, uint16 h, poi w*h
# pixel RGB565 little-endian — lo stesso del pannello.
#
# MISURA: **513 x 166**, le stesse di gng.scr (richiesta dell'utente). Gli altri
# loghi del menu sono tutti larghi 513 con l'altezza che segue il disegno.
#
# ⭐ NIENTE STRETCH, e nemmeno bande nere. Il sorgente ha rapporto 2,37 e il
# bersaglio 3,09: allargandolo a forza il logo verrebbe schiacciato del 30%.
# Invece si scala PRESERVANDO IL RAPPORTO fino ad altezza 166 e si riempiono i
# lati con **il colore di sfondo del logo stesso** (il blu preso dall'angolo).
# Il risultato e' a pieno campo e indistinguibile da un originale piu' largo:
# nessuna banda visibile, nessuna deformazione. E' com'e' fatto boblbobl.scr,
# che ha lo sfondo blu pieno.
# ⚠️ La regola dello stretch-fit ([[feedback_logo_stretch_fit]]) vale quando
# altrimenti resterebbero bande NERE che stonano. Qui il riempimento e' il
# colore del disegno, quindi non c'e' niente da nascondere.
#
# USO:  python convert_1944_logo.py
# ============================================================================
import struct, sys
from PIL import Image

SRC = _os.path.join("LOGHI", "1944 logo.png")
DST = _os.path.join("DA COPIARE SU SD", "arcade", "1944.scr")
W, H = 513, 166                      # come gng.scr

if not _os.path.isfile(SRC):
    sys.exit(f"ERRORE: manca {SRC}")

im = Image.open(SRC).convert("RGB")
sw, sh = im.size
print(f"sorgente {sw}x{sh} -> {W}x{H}")

# il colore di sfondo: l'angolo in alto a sinistra
sfondo = im.getpixel((0, 0))
print(f"colore di riempimento (dall'angolo del sorgente): {sfondo}")

# scala preservando il rapporto, dentro W x H
k = min(W / sw, H / sh)
nw, nh = max(1, int(round(sw * k))), max(1, int(round(sh * k)))
scalata = im.resize((nw, nh), Image.LANCZOS)
print(f"scalata a {nw}x{nh} (fattore {k:.3f}), riempimento ai lati {(W-nw)//2} px per parte")

out = Image.new("RGB", (W, H), sfondo)
out.paste(scalata, ((W - nw) // 2, (H - nh) // 2))

# RGB565 little-endian
px = out.load()
dati = bytearray()
for y in range(H):
    for x in range(W):
        r, g, b = px[x, y]
        dati += struct.pack("<H", ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3))

_os.makedirs(_os.path.dirname(DST), exist_ok=True)
with open(DST, "wb") as f:
    # ⚠️ il magic e' 0x5343 (sd_rom.cpp:184 ART_MAGIC, commentato 'CS'), non
    # 0x4353: scrivendolo al contrario il firmware scarta il file. Trovato
    # confrontando l'intestazione con gng.scr.
    f.write(struct.pack("<HHH", 0x5343, W, H))
    f.write(dati)
print(f"scritto {DST}  ({6 + len(dati)} byte)")

# controllo a occhio
prova = _os.path.join("_verify_gfx", "1944_logo_check.png")
_os.makedirs(_os.path.dirname(prova), exist_ok=True)
out.save(prova)
print(f"controllo: {prova}")

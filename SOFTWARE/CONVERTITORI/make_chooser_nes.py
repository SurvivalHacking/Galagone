#!/usr/bin/env python3

# --- ancoraggio alla RADICE DEL PROGETTO ------------------------------------
# Questo script usa percorsi relativi (immagine sorgente in ROMS/, uscita in
# "DA COPIARE SU SD/"). Ne esiste una copia in "ROM CONVERTER PY/": senza questo
# blocco, lanciato da li' non troverebbe l'immagine e scriverebbe l'uscita nella
# sottocartella sbagliata.
import os as _os
def _project_root():
    d = _os.path.dirname(_os.path.abspath(__file__))
    for cand in (d, _os.path.dirname(d)):
        if _os.path.isfile(_os.path.join(cand, "GALAGONE.ino")):
            return cand
    return d
_os.chdir(_project_root())
# ----------------------------------------------------------------------------
# Genera la tessera GIOCHI NES del menu di avvio:
#   DA COPIARE SU SD/chooser_nes.scr   (magic 0x5343 + w,h + RGB565 LE)
#
# ⭐ La tessera e' 320x432 (TW/TH di chooser.cpp:87-88), NON 160x216: quelle
#    erano le tessere del vecchio menu a 6 voci in fila. Il menu di oggi mostra
#    una FINESTRA SCORREVOLE di 3 tessere grandi, e chooser.cpp:41 dice in
#    chiaro che «la finestra scorrevole regge qualunque numero >= 3» — quindi
#    aggiungere la nona voce NON obbliga a rigenerare le altre otto.
#
# ⭐ STRETCH invece di pad: la copertina e' 665x900 = rapporto 0,7389 e la
#    tessera 320x432 = 0,7407. Lo scarto e' lo 0,24%, cioe' meno di un pixel su
#    432: un ImageOps.pad lascerebbe una riga nera per niente. Vale
#    feedback_logo_stretch_fit (l'utente vuole la tessera OCCUPATA), e qui la
#    deformazione non e' nemmeno misurabile.
#
# ⚠️ RGB565 LITTLE-ENDIAN SENZA byte-swap, come splash.scr e tutti gli altri
#    chooser_*.scr: il pannello del CABINATONE e' MIPI DSI e vuole i valori
#    nativi (il byte-swap serve allo ST7789 su SPI dello SPINNERINO).
from PIL import Image
import struct

SRC = "LOGHI/cover giochi NES (1).jpeg"
DST = "DA COPIARE SU SD/chooser_nes.scr"
TW, TH = 320, 432


def to_scr(img, path):
    img = img.convert("RGB")
    w, h = img.size
    px = img.tobytes()
    out = bytearray(struct.pack("<HHH", 0x5343, w, h))
    for i in range(0, len(px), 3):
        r, g, b = px[i], px[i + 1], px[i + 2]
        out += struct.pack("<H", ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3))
    _os.makedirs(_os.path.dirname(path), exist_ok=True)
    open(path, "wb").write(bytes(out))
    print("  %s: %dx%d, %d byte" % (path, w, h, len(out)))


def main():
    if not _os.path.isfile(SRC):
        raise SystemExit("MANCA: %s" % SRC)
    im = Image.open(SRC)
    print("  sorgente: %s %dx%d" % (SRC, im.size[0], im.size[1]))
    to_scr(im.resize((TW, TH), Image.LANCZOS), DST)
    atteso = 6 + TW * TH * 2
    got = _os.path.getsize(DST)
    print("  atteso %d byte -> %s" % (atteso, "OK" if got == atteso else "DISALLINEATO"))


if __name__ == "__main__":
    main()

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
# Menu boot a 3 CATEGORIE, tessere GRANDI (2026-07-25):
#   0 PC Engine   1 LASER DISC (contenitore)   2 GIOCHI ARCADE (contenitore)
# Con solo 3 voci le tessere sono molto piu' grandi: 320x432 (era 160x216 con 6).
# 3*320 + 2*22 gap = 1004 su 1024 (margine 10px per lato). Layout in chooser.cpp:
# TW=320 TH=432 TGAP=22. RIGENERARE dai sorgenti (non basta ingrandire i .scr).
#
# I 4 giochi laserdisc restano nel sottomenu (laserdisc_menu.cpp) con le tessere
# 160x216 chooser_dl/ace/dl2/cliff.scr (invariate).
#
# Tessere .scr = magic 0x5343 + w,h + RGB565 LE (come lo splash).
from PIL import Image, ImageOps
import struct

TW, TH = 320, 432
BG = (0, 0, 0)

def to_scr(img, path):
    img = img.convert('RGB')
    w, h = img.size
    px = img.tobytes()
    out = bytearray(struct.pack('<HHH', 0x5343, w, h))
    for i in range(0, len(px), 3):
        r, g, b = px[i], px[i+1], px[i+2]
        out += struct.pack('<H', ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3))
    open(path, 'wb').write(out)
    print(f'  {path}: {w}x{h}, {len(out)} byte')

def tile_pad(img):   # tutta l'immagine dentro la tessera (letterbox, bordo nero)
    return ImageOps.pad(img.convert('RGB'), (TW, TH), Image.LANCZOS, color=BG)

def tile_crop(img, cx=0.5):   # "cover": riempie ritagliando i lati
    return ImageOps.fit(img.convert('RGB'), (TW, TH), Image.LANCZOS, centering=(cx, 0.5))

import os

def build(src, dst, mode, cx=0.5):
    """Se la sorgente manca lo dice e NON tocca il .scr esistente: cosi' si puo'
    rigenerare una sola tessera senza avere sottomano le immagini delle altre."""
    if not os.path.isfile(src):
        print(f"  ATTENZIONE: manca '{src}' -> lascio {dst} com'e'")
        return
    im = Image.open(src).convert("RGB")
    to_scr(tile_pad(im) if mode == "pad" else tile_crop(im, cx), dst)

# 0 PC Engine — 2026-07-25: sostituita su richiesta utente (prima era un'immagine
# in Downloads, montata in "pad" con due fasce nere). La nuova sorgente e' quasi
# quadrata (448x464, aspetto 0.966 contro 0.741 della tessera): si usa "crop", che
# toglie ~11% di larghezza per lato — solo legno di sfondo, console e pad restano
# interi — e riempie tutta la tessera come le altre due. Verificato a occhio
# confrontando le due varianti prima di scegliere.
build(os.path.join("LOGHI", "PC Engine 320x432.png"), "chooser_pce.scr", "crop")

# 1 LASER DISC — cambiata piu' volte su richiesta utente: prima il banner largo
# "laser disc.jpeg" (in letterbox lasciava due grosse fasce nere), poi una
# verticale, infine il collage di copertine con la scritta al centro; l'ultima
# versione (2026-07-25 sera) e' 1075x1463, piu' definita della precedente.
# ⚠️ CONVENZIONE: la sorgente si chiama sempre "laser disc 320x432.png" — il
# nome indica la DESTINAZIONE (la tessera), non le dimensioni del file. Per
# cambiare immagine basta sovrascrivere QUESTO file e rilanciare lo script;
# se invece si aggiunge un file con un altro nome, lo script non lo vede e
# stampa "manca la sorgente, lascio il .scr com'e'".
# Aspetto 0.735 contro 0.741 della tessera -> "crop" (cover) taglia ~12 px in
# ALTEZZA (6 sopra e 6 sotto): la scritta al centro resta intera.
build(os.path.join("LOGHI", "laser disc 320x432.png"),
      "chooser_laserdisc.scr", "crop")

# 2 GIOCHI ARCADE — foto sala giochi landscape: crop sul cabinato (come make_chooser6, cx=0.58)
build("giochi arcade.png", "chooser_arcade.scr", "crop", cx=0.58)

# 3 SHOOT'EM UP VERTICALI — 2026-08-14. Copertina fatta dall'utente.
# ⚠️ 2026-08-21: sostituita, e le dimensioni sono CAMBIATE — da 665x900 a
# **651x865** (aspetto 0,7526 contro lo 0,7407 della tessera 320x432).
# Si usa "pad" come prima, e ora serve davvero: il letterbox passa da UN pixel a
# ~3 px sopra e 3 sotto, e non si taglia niente della scatola — che ha la costa
# scritta sul lato sinistro e il bollino in basso a destra, cioe' roba che un
# crop mangerebbe.
# ⚠️ Questa tessera serve solo al menu di RIPIEGO (quello a tessere), non al
# tema Magazine Madness, che usa mm_shmup*.mgi da make_chooser_magazine.py.
build(os.path.join("TEMA MAGAZINE MADNESS", "cover shootemup verticali.png"),
      "chooser_shmup.scr", "pad")

# 4 GIOCHI SPINNER — 2026-08-22. I giochi a manopola (per ora ARKANOID).
# Copertina fatta dall'utente, **665x900 esatti** cioe' aspetto 0,7389 contro
# lo 0,7407 della tessera 320x432: praticamente identici, quindi il "pad" mette
# UN pixel di letterbox e non taglia niente — ne' la costa scritta a sinistra
# ne' il codice a barre in basso a destra, che un crop mangerebbe.
# ⚠️ Questa tessera serve solo al menu di RIPIEGO (quello a tessere), non al
# tema Magazine Madness, che usa mm_spinner*.mgi da make_chooser_magazine.py.
# ⛔⛔ Ma va generata LO STESSO: se sulla SD manca anche UNA sola copertina del
# tema, `chooser.cpp` salta il carosello IN BLOCCO e ripiega sulle tessere
# ([[cabinatone_menu_shmup_verticali]]).
build(os.path.join("TEMA MAGAZINE MADNESS", "cover menu GIOCHI SPINNER.jpeg"),
      "chooser_spinner.scr", "pad")

print("Fatto: 5 tessere 320x432. Copiare chooser_pce/laserdisc/arcade/shmup/spinner.scr nella RADICE della SD.")

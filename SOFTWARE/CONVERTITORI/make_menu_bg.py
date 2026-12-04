#!/usr/bin/env python3

# --- ancoraggio alla RADICE DEL PROGETTO (come gli altri script) -------------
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
# make_menu_bg.py — SFONDI fotografici dei menu (formato .scr).
#   (era make_arcade_bg.py: da quando gli sfondi sono due, un solo script)
#
#   GIOCHI ARCADE -> "DA COPIARE SU SD/arcade/menubg.scr"   (arcade_menu.cpp)
#   LASER DISC    -> "laserdisc_bg.scr" nella RADICE        (laserdisc_menu.cpp)
#   (il .scr del laserdisc sta in radice come le sue tessere chooser_dl/ace/...)
#   NEO GEO       -> "DA COPIARE SU SD/neogeo/menubg.scr"   (neogeo_menu.cpp)
#
# ⚠️ La dimensione e' un parametro di ogni voce (`w`/`h`) e non piu' una costante
# globale: oggi sono tutti 1024x600, ma un menu che si disegna col pannello
# GIRATO vuole un canvas 600x1024 e la costante l'aveva gia' fatto sbagliare.
#
# ⭐ LE FOTO VANNO SCURITE, non messe cosi' come sono: sopra ci vanno titolo,
# tessere/logo e testo. Su una foto piena di neon e schermi accesi il testo
# bianco sparisce. Tre parametri per sfondo, tarati sull'anteprima PNG:
#   base   = fattore su tutta l'immagine
#   top    = fattore nella fascia alta (dove sta il TITOLO), fino a top_y
#   bot    = fattore al fondo, raggiunto con una rampa da ramp_y in giu'
#            (li' stanno la lista/le voci e la riga dei comandi)
# Formato .scr = magic 0x5343 + w,h + RGB565 little-endian (come splash/chooser).
# ============================================================================
from PIL import Image
import os, struct

W, H = 1024, 600     # risoluzione del pannello (board_config.h)
VERIFY_DIR = "_verify_gfx"

BGS = [
    # --- menu GIOCHI ARCADE: titolo y=40, logo y=150..390, lista y=400+, comandi y=545
    dict(name="GIOCHI ARCADE",
         src=os.path.join("LOGHI", "sala giochi anni 80.png"),
         dst=os.path.join("DA COPIARE SU SD", "arcade", "menubg.scr"),
         preview=os.path.join(VERIFY_DIR, "arcade_menubg_preview.png"),
         base=0.45, top=0.45, top_y=0, ramp_y=340, bot=0.22),

    # --- menu LASER DISC: titolo y=60, tessere y=192..408 (opache), comandi y=432
    #     La fascia alta e' scurita di piu' (0.30): li' la foto ha le insegne al
    #     neon accese e il titolo giallo ci si perderebbe dentro.
    dict(name="LASER DISC",
         src=os.path.join("LOGHI", "sfondo sala giochi laser disc.png"),
         dst="laserdisc_bg.scr",
         preview=os.path.join(VERIFY_DIR, "laserdisc_bg_preview.png"),
         base=0.45, top=0.30, top_y=110, ramp_y=408, bot=0.14),

    # --- menu NEO GEO: titolo y=40, logo y=110..412, lista y=440+, comandi y=545
    #     (NG_LOGO_Y / NG_LIST_Y0 / NG_Y_CMD in neogeo_menu.cpp)
    #     La foto e' una sala MVS con le insegne "SNK NEO-GEO" al neon e una
    #     quindicina di monitor accesi: e' la piu' luminosa delle tre, quindi
    #     `base` scende a 0.40. La fascia alta va scurita ancora di piu' (0.26)
    #     perche' proprio li' stanno le insegne rosse e il titolo giallo
    #     "NEO GEO" ci si perderebbe dentro; in fondo si arriva a 0.16, dove
    #     stanno la lista dei giochi e la riga dei comandi.
    dict(name="NEO GEO",
         src=os.path.join("LOGHI", "neo geo sfondo.png"),
         dst=os.path.join("DA COPIARE SU SD", "neogeo", "menubg.scr"),
         preview=os.path.join(VERIFY_DIR, "neogeo_menubg_preview.png"),
         base=0.40, top=0.26, top_y=110, ramp_y=412, bot=0.16),

    # --- menu GIOCHI NES: titolo y=40, lista y=300+, comandi y=545
    #     (y0 / y_cmd in nes_menu.cpp)
    # ⭐ Scurita con gli STESSI valori del menu GIOCHI ARCADE (base 0.45,
    #    top 0.45, bot 0.22): fino a ieri questo menu mostrava proprio quello
    #    sfondo, e la richiesta era «la stessa trasparenza di quella di adesso».
    # ⚠️ L'UNICO numero diverso e' `ramp_y`, **300 invece di 340**, e non e' una
    #    liberta': la rampa serve a scurire la fascia dove sta il TESTO, e la
    #    lista di questo menu comincia 100 px piu' in alto di quella degli
    #    arcade. Con 340 le prime voci resterebbero sul chiaro. Cosi' il testo
    #    poggia sulla stessa identica gradazione di prima.
    dict(name="GIOCHI NES",
         src=os.path.join("LOGHI", "sala giochi nintendo.jpeg"),
         dst=os.path.join("DA COPIARE SU SD", "nes", "menubg.scr"),
         preview=os.path.join(VERIFY_DIR, "nes_menubg_preview.png"),
         base=0.45, top=0.45, top_y=0, ramp_y=300, bot=0.22),

    # ⚠️ Lo sfondo del menu SHOOT'EM UP VERTICALI **non e' qui**: sta in FLASH,
    # non sulla SD, e lo fa `convert_shmup_bg.py`. Motivo: e' l'unico che si vede
    # RIENTRANDO da un gioco, e un file da copiare a mano vuol dire «dopo il
    # flash non c'e'» — successo davvero il 2026-08-20. Stessa scelta gia' fatta
    # per la CALIBRAZIONE ([[cabinatone_menu_shmup_verticali]]).
]


def cover_resize(im, w, h):
    """riempie w x h mantenendo l'aspetto (ritaglia l'eccesso, non deforma)"""
    sw, sh = im.size
    s = max(w / sw, h / sh)
    nw, nh = int(round(sw * s)), int(round(sh * s))
    im = im.resize((nw, nh), Image.LANCZOS)
    ox, oy = (nw - w) // 2, (nh - h) // 2
    return im.crop((ox, oy, ox + w, oy + h))


def darken(im, base, top, top_y, ramp_y, bot):
    px = im.load()
    w, h = im.size
    for y in range(h):
        if top_y and y < top_y:                          # fascia alta (titolo)
            t = y / float(top_y)
            f = top + (base - top) * t                   # sfuma verso `base`
        elif y >= ramp_y:                                # fascia bassa (testo)
            t = (y - ramp_y) / float(h - 1 - ramp_y)
            f = base + (bot - base) * t
        else:
            f = base
        for x in range(w):
            r, g, b = px[x, y]
            px[x, y] = (int(r * f), int(g * f), int(b * f))
    return im


def to_scr(img, path):
    img = img.convert('RGB')
    w, h = img.size
    data = img.tobytes()
    out = bytearray(struct.pack('<HHH', 0x5343, w, h))
    for i in range(0, len(data), 3):
        r, g, b = data[i], data[i + 1], data[i + 2]
        out += struct.pack('<H', ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3))
    open(path, 'wb').write(out)
    print(f"  {path}: {w}x{h}, {len(out)} byte")


def main():
    os.makedirs(VERIFY_DIR, exist_ok=True)
    for b in BGS:
        print(f"[{b['name']}]")
        if not os.path.isfile(b["src"]):
            print(f"  ATTENZIONE: manca '{b['src']}' -> salto (il .scr resta com'e')")
            continue
        d = os.path.dirname(b["dst"])
        if d:
            os.makedirs(d, exist_ok=True)
        # ⚠️ la dimensione e' PER VOCE: lo sfondo del menu verticale e' 600x1024
        w, h = b.get("w", W), b.get("h", H)
        im = Image.open(b["src"]).convert('RGB')
        print(f"  sorgente: {b['src']} {im.size} -> {w}x{h}")
        im = cover_resize(im, w, h)
        im = darken(im, b["base"], b["top"], b["top_y"], b["ramp_y"], b["bot"])
        to_scr(im, b["dst"])
        im.save(b["preview"])
        print(f"  anteprima: {b['preview']}")
    print("\nFatto. Copiare 'DA COPIARE SU SD/arcade/menubg.scr' in /arcade/ sulla SD")
    print("e 'laserdisc_bg.scr' nella RADICE della SD.")
    print("(lo sfondo del menu SHOOT'EM UP VERTICALI sta in FLASH: convert_shmup_bg.py)")


if __name__ == "__main__":
    main()

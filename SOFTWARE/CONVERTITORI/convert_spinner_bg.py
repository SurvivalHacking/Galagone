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
# ============================================================================
# convert_spinner_bg.py — i DUE sfondi del menu GIOCHI SPINNER
# (richiesta dell'utente 2026-10-04).
#
#   pannello DRITTO  -> DA COPIARE SU SD/arcade/spinnerbg.scr   1024x600
#   pannello GIRATO  -> machines/spinner/spinner_bg_vert.h       600x1024 FLASH
#
# ⭐⭐ Il VERTICALE in FLASH: lo si vede RIENTRANDO da un gioco col pannello
# girato, cioe' subito dopo un flash, e li' un file da copiare a mano vuol dire
# «dopo il flash non c'e'» ([[feedback_asset_dove_lo_incontra_l_utente]]).
# 1.228.800 byte di flash, ZERO di RAM (.rodata mappata).
# ⛔ L'ORIZZONTALE sulla SD: in flash non ci stavano tutti e due (vedi SFONDI).
# Se il .scr manca, il menu ripiega su `arcade/menubg.scr` (lo sfondo di prima).
# ⚠️ `arcade/menubg.scr` (lo sfondo di prima) NON si tocca: e' anche lo sfondo
# dei menu GIOCHI ARCADE e SHOOT'EM UP.
#
# ⭐ «LA TRASPARENZA DELL'IMMAGINE ATTUALE»: lo sfondo di prima era
# `arcade/menubg.scr`, scurito da make_menu_bg.py con base 0.45, fascia alta
# 0.45 e rampa da y=340 fino a 0.22 in fondo (dove stanno lista e comandi).
# L'orizzontale usa GLI STESSI numeri. Il verticale la stessa gradazione
# (0.45 -> 0.22) spostata sulla sua lista, che comincia a y=560: la rampa parte
# da 540, cosi' il testo poggia sullo stesso scuro dell'orizzontale.
#
# ⚠️ Il ritaglio e' COVER (scala al minimo che copre + ritaglio al centro), non
# stretch: e' una fotografia a tutto schermo.
# ⛔ RGB565 NATIVO (niente byte-swap): pannello DSI, `memcpy` diretta.
#
# USO: python convert_spinner_bg.py
# ============================================================================
import sys, struct

try:
    from PIL import Image
except ImportError:
    sys.exit("ERRORE: serve PIL")

SFONDI = [
    # ⛔ L'orizzontale va sulla SD come .scr, NON in flash: con tutti e due la
    #    build passava il limite della partizione (11.098.492 + 2.457.600 >
    #    13.107.200, misurato il 2026-10-04). Il verticale resta in flash perche'
    #    e' quello che si vede RIENTRANDO col pannello girato.
    dict(nome="ORIZZONTALE", w=1024, h=600,
         src=_os.path.join("LOGHI", "menu giochi spinner.jpeg"),
         scr=_os.path.join("DA COPIARE SU SD", "arcade", "spinnerbg.scr"),
         sym="spinner_bg_oriz",
         base=0.45, top=0.45, top_y=0, ramp_y=340, bot=0.22),
    dict(nome="VERTICALE", w=600, h=1024,
         src=_os.path.join("LOGHI", "menu giochi spinner verticale.jpeg"),
         hdr=_os.path.join("machines", "spinner", "spinner_bg_vert.h"),
         sym="spinner_bg_vert", guard="SPINNER_BG_VERT_H", pref="SPINNER_BG_V",
         base=0.45, top=0.45, top_y=0, ramp_y=540, bot=0.22),
]


def cover_resize(im, w, h):
    sw, sh = im.size
    s = max(w / sw, h / sh)
    nw, nh = int(round(sw * s)), int(round(sh * s))
    im = im.resize((nw, nh), Image.LANCZOS)
    ox, oy = (nw - w) // 2, (nh - h) // 2
    print("  scalata a %dx%d e ritagliata al centro (persi %d px in larghezza, %d in altezza)"
          % (nw, nh, nw - w, nh - h))
    return im.crop((ox, oy, ox + w, oy + h))


# copiata da make_menu_bg.py: e' la funzione che ha prodotto lo sfondo di prima
def darken(im, base, top, top_y, ramp_y, bot):
    px = im.load()
    w, h = im.size
    for y in range(h):
        if top_y and y < top_y:
            t = y / float(top_y)
            f = top + (base - top) * t
        elif y >= ramp_y:
            t = (y - ramp_y) / float(h - 1 - ramp_y)
            f = base + (bot - base) * t
        else:
            f = base
        for x in range(w):
            r, g, b = px[x, y]
            px[x, y] = (int(r * f), int(g * f), int(b * f))
    return im


_os.makedirs("_verify_gfx", exist_ok=True)
for s in SFONDI:
    print("[%s]" % s["nome"])
    if not _os.path.isfile(s["src"]):
        sys.exit("ERRORE: manca %s" % s["src"])
    im = Image.open(s["src"]).convert("RGB")
    print("  sorgente: %s %dx%d -> %dx%d" % (s["src"], im.size[0], im.size[1], s["w"], s["h"]))
    im = cover_resize(im, s["w"], s["h"])
    im = darken(im, s["base"], s["top"], s["top_y"], s["ramp_y"], s["bot"])

    px = [((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3) for r, g, b in im.getdata()]
    chk = _os.path.join("_verify_gfx", s["sym"] + "_check.png")
    im.save(chk)
    print("  controllo visivo: %s" % chk)
    if "scr" in s:
        # formato .scr = magic 0x5343 + w,h + RGB565 little-endian (make_menu_bg.py)
        _os.makedirs(_os.path.dirname(s["scr"]), exist_ok=True)
        with open(s["scr"], "wb") as f:
            f.write(struct.pack("<HHH", 0x5343, s["w"], s["h"]))
            f.write(struct.pack("<%dH" % len(px), *px))
        print("  -> %s (da copiare sulla SD)" % s["scr"])
        continue
    _os.makedirs(_os.path.dirname(s["hdr"]), exist_ok=True)
    with open(s["hdr"], "w", encoding="utf-8", newline="\r\n") as f:
        f.write("// Generato da convert_spinner_bg.py - NON modificare a mano.\n")
        f.write("// Sfondo del menu GIOCHI SPINNER, pannello %s: %dx%d (il CANVAS)\n"
                % (s["nome"], s["w"], s["h"]))
        f.write("// RGB565 NATIVO (DSI), gia' scurito (%.2f -> %.2f da y=%d).\n"
                % (s["base"], s["bot"], s["ramp_y"]))
        f.write("// In FLASH e non sulla SD: si vede anche RIENTRANDO da un gioco.\n")
        f.write("#ifndef %s\n#define %s\n" % (s["guard"], s["guard"]))
        f.write("#define %s_W %d\n#define %s_H_PX %d\n" % (s["pref"], s["w"], s["pref"], s["h"]))
        f.write("const unsigned short %s[%s_W * %s_H_PX] = {\n" % (s["sym"], s["pref"], s["pref"]))
        for i in range(0, len(px), 16):
            f.write("  " + ",".join("0x%04X" % v for v in px[i:i + 16]) +
                    ("," if i + 16 < len(px) else "") + "\n")
        f.write("};\n#endif\n")
    print("  -> %s: %d byte di flash" % (s["hdr"], len(px) * 2))
# ⚠️ ASCII PURO nei print: la console di Windows e' cp1252.

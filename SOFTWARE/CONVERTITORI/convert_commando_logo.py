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
# convert_commando_logo.py — il logo di COMMANDO per il menu GIOCHI ARCADE.
#
# ⭐ Nessun marquee da cercare in giro: il porting SPINNERINO PLUS si porta
# dietro `machines/commando/commando_logo.h`, cioe' il logo TFT 224x96 gia'
# ritagliato e approvato dall'utente. Qui si decodifica e si ingrandisce alla
# misura delle card del menu (513 px di larghezza, come tutte le altre).
#
# ⚠️ IL FORMATO E' **RLE**, non RAW: lo dice l'intestazione dell'header stesso
# («RGB565 byte-swapped, RLE») e va LETTA invece che indovinata — Galaga e
# Space Invaders erano RAW, Time Pilot, Bomb Jack e questo sono compressi
# ([[feedback_costante_del_primo_caso]]). Il decodificatore e' lo stesso di
# `convert_bombjack_logo.py`, cioe' la trascrizione di `menu_logo()` di
# SPINNERINO: il primo valore e' il MARCATORE, poi o un pixel letterale oppure
# marcatore + (lunghezza-1) + colore.
#
# ⛔⛔ I COLORI SONO **BYTE-SWAPPED** (SPINNERINO pilota un display SPI). Qui si
# raddrizzano in conversione, perche' il menu li blitta cosi' come sono: e' il
# contrario di quello che fanno i cmap del gioco, che restano scambiati e li
# raddrizza `COL()` a valle. Due strade diverse per due consumatori diversi.
#
# ⭐ USCITA in FLASH, non .scr sulla SD: Commando non legge NIENTE dalla scheda
# e il logo era l'ultima cosa che ce lo avrebbe costretto.
# ============================================================================
import re, sys

W, H = 224, 96
LARG = 513                    # la larghezza di tutti gli altri loghi del menu
ALT_MAX = 240

SRC = _os.path.join("machines", "commando", "commando_logo.h")
HDR = _os.path.join("machines", "commando", "commando_menu_logo.h")
PREF = "COMMANDO"


def leggi_header(path):
    txt = open(path, encoding="utf-8", errors="replace").read()
    corpo = txt.split("{", 1)[1].rsplit("}", 1)[0]
    return [int(x, 0) for x in re.findall(r"0[xX][0-9a-fA-F]+|\d+", corpo)]


def decodifica(v):
    """menu_logo() di SPINNERINO, trascritta."""
    marker = v[0]
    i, px = 1, []
    while len(px) < W * H and i < len(v):
        if v[i] != marker:
            px.append(v[i]); i += 1
        else:
            lung = v[i + 1] + 1
            col = v[i + 2]
            px.extend([col] * lung)
            i += 3
    return px[:W * H]


def swap565(c):
    """byte-swapped -> nativo"""
    return ((c & 0xFF) << 8) | (c >> 8)


def main():
    if not _os.path.isfile(SRC):
        sys.exit("ERRORE: manca %s" % SRC)
    val = leggi_header(SRC)
    px = decodifica(val)
    if len(px) != W * H:
        sys.exit("ERRORE: decodificati %d pixel invece di %d — il formato non e' "
                 "l'RLE atteso" % (len(px), W * H))

    try:
        from PIL import Image
    except ImportError:
        sys.exit("ERRORE: serve PIL")

    im = Image.new("RGB", (W, H))
    dati = []
    for c in px:
        n = swap565(c)
        dati.append((((n >> 11) & 31) << 3, ((n >> 5) & 63) << 2, (n & 31) << 3))
    im.putdata(dati)

    non_neri = sum(1 for d in dati if d != (0, 0, 0))
    print("COMMANDO: %d valori RLE -> %d pixel, %d non neri (%.1f%%)"
          % (len(val), len(px), non_neri, 100.0 * non_neri / len(px)))
    if non_neri < len(px) // 50:
        sys.exit("ERRORE: quasi tutto nero — la decodifica non ha funzionato")

    h = round(H * LARG / W)
    if h > ALT_MAX:
        h = ALT_MAX
        w = round(W * h / H)
    else:
        w = LARG
    im = im.resize((w, h), Image.LANCZOS)
    px565 = [((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3) for r, g, b in im.getdata()]

    with open(HDR, "w", encoding="utf-8", newline="\r\n") as f:
        f.write("// Generato da convert_commando_logo.py - NON modificare a mano.\n")
        f.write("// Logo del menu, %dx%d RGB565 NATIVO (pannello DSI), RAW.\n" % (w, h))
        f.write("// Stesso formato e stessa dimensione delle card .scr degli altri\n")
        f.write("// giochi, ma in FLASH: COMMANDO non legge NIENTE dalla microSD.\n")
        f.write("#ifndef %s_MENU_LOGO_H\n#define %s_MENU_LOGO_H\n" % (PREF, PREF))
        f.write("#define %s_MENU_LOGO_W %d\n#define %s_MENU_LOGO_H_PX %d\n"
                % (PREF, w, PREF, h))
        f.write("const unsigned short %s_menu_logo[%s_MENU_LOGO_W * "
                "%s_MENU_LOGO_H_PX] = {\n" % (PREF.lower(), PREF, PREF))
        for i in range(0, len(px565), 16):
            f.write("  " + ",".join("0x%04X" % v for v in px565[i:i + 16]) +
                    ("," if i + 16 < len(px565) else "") + "\n")
        f.write("};\n#endif\n")
    print("  -> %s: %dx%d, %d byte di flash" % (HDR, w, h, len(px565) * 2))

    _os.makedirs("_verify_gfx", exist_ok=True)
    chk = _os.path.join("_verify_gfx", "commando_logo_check.png")
    im.save(chk)
    print("  controllo visivo: %s" % chk)


if __name__ == "__main__":
    main()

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
# convert_brubber_logo.py — il logo di BURNIN' RUBBER per il menu GIOCHI ARCADE.
#
# ⭐ Il porting SPINNERINO PLUS si porta dietro `machines/brubber/brubber_logo.h`,
# cioe' il logo TFT gia' ritagliato e approvato. Qui si decodifica e si
# ingrandisce alla misura delle card del menu (513 px di larghezza).
#
# ⛔⛔ **NON E' 224x96**: l'intestazione dell'header dice **224x76**.
#     // Burnin' Rubber - TFT Logo (224x76, RGB565 byte-swapped, RLE)
# Bomb Jack e Commando erano 224x96 e la tentazione di copiare la costante era
# forte: con 96 la decodifica RLE finirebbe 4.480 pixel in anticipo e lo script
# si fermerebbe (o peggio, con un formato diverso, passerebbe storto). La misura
# si LEGGE dall'header, non si eredita dal gioco precedente
# ([[feedback_costante_del_primo_caso]]).
#
# ⚠️ Il formato e' **RLE**: primo valore = MARCATORE, poi o un pixel letterale
# oppure marcatore + (lunghezza-1) + colore. Decodificatore trascritto da
# `menu_logo()` di SPINNERINO, lo stesso di Time Pilot / Bomb Jack / Commando.
#
# ⛔⛔ I COLORI SONO **BYTE-SWAPPED** (display SPI): qui si raddrizzano in
# conversione, perche' il menu blitta i pixel cosi' come sono.
#
# ⭐ USCITA in FLASH, non .scr sulla SD: Burnin' Rubber non legge NIENTE dalla
# scheda.
# ============================================================================
import re, sys

LARG = 513                    # la larghezza di tutti gli altri loghi del menu
ALT_MAX = 240

SRC = _os.path.join("machines", "brubber", "brubber_logo.h")
HDR = _os.path.join("machines", "brubber", "brubber_menu_logo.h")
PREF = "BRUBBER"


def misura_dall_header(path):
    """⭐ La dimensione la DICHIARA l'header: la si legge, non si indovina."""
    testa = open(path, encoding="utf-8", errors="replace").read(400)
    m = re.search(r"\((\d+)x(\d+),", testa)
    if not m:
        sys.exit("ERRORE: non trovo «(LxA,» nell'intestazione di %s — controllare "
                 "il formato prima di procedere" % path)
    return int(m.group(1)), int(m.group(2))


def leggi_header(path):
    txt = open(path, encoding="utf-8", errors="replace").read()
    corpo = txt.split("{", 1)[1].rsplit("}", 1)[0]
    return [int(x, 0) for x in re.findall(r"0[xX][0-9a-fA-F]+|\d+", corpo)]


def decodifica(v, w, h):
    marker = v[0]
    i, px = 1, []
    while len(px) < w * h and i < len(v):
        if v[i] != marker:
            px.append(v[i]); i += 1
        else:
            lung = v[i + 1] + 1
            col = v[i + 2]
            px.extend([col] * lung)
            i += 3
    return px[:w * h]


def swap565(c):
    return ((c & 0xFF) << 8) | (c >> 8)


def main():
    if not _os.path.isfile(SRC):
        sys.exit("ERRORE: manca %s" % SRC)
    W, H = misura_dall_header(SRC)
    print("BURNIN' RUBBER: l'header dichiara %dx%d" % (W, H))

    val = leggi_header(SRC)
    px = decodifica(val, W, H)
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
    print("  %d valori RLE -> %d pixel, %d non neri (%.1f%%)"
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
    px565 = [((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
             for r, g, b in list(im.convert("RGB").getdata())]

    with open(HDR, "w", encoding="utf-8", newline="\r\n") as f:
        f.write("// Generato da convert_brubber_logo.py - NON modificare a mano.\n")
        f.write("// Logo del menu, %dx%d RGB565 NATIVO (pannello DSI), RAW.\n" % (w, h))
        f.write("// Stesso formato delle card .scr degli altri giochi, ma in FLASH:\n")
        f.write("// BURNIN' RUBBER non legge NIENTE dalla microSD.\n")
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
    chk = _os.path.join("_verify_gfx", "brubber_logo_check.png")
    im.save(chk)
    print("  controllo visivo: %s" % chk)


if __name__ == "__main__":
    main()

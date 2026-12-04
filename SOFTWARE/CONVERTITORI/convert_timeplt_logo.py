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
# converttimeplt_logo.py — il logo di TIME PILOT per il menu, DAL SORGENTE.
#
# ⭐ Non serve nessun marquee da cercare in giro: il porting SPINNERINO PLUS si
# porta dietro `machines/timeplt/timeplt_logo.h`, cioe' il logo TFT 224x96 gia'
# ritagliato dal gioco. Qui lo si decodifica e lo si ingrandisce per la card del
# menu ARCADE/SHOOT'EM UP. E' la stessa strada gia' usata per Ghosts'n Goblins.
#
# ⭐⭐ IL FORMATO, letto da `Menu::menu_logo()` di SPINNERINO (menu.cpp:195) e non
# indovinato:
#   logo[0]            = la parola MARCATORE
#   poi un flusso:  se data[0] != marcatore  -> UN pixel letterale, avanza di 1
#                   se data[0] == marcatore  -> run: lunghezza = data[1] + 1,
#                                               colore = data[2], avanza di 3
#   Immagine 224x96.
#
# ⛔⛔ I COLORI SONO **BYTE-SWAPPED**: SPINNERINO pilota un display SPI, che
# vuole l'RGB565 coi byte scambiati. Lo conferma la sua stessa
# `convert_RGB565_to_greyscale()`, che estrae r = (in>>3)&31 e b = (in>>8)&31 —
# posizioni che tornano solo sullo scambio. E' la stessa trappola che in
# `c1942.cpp` fa il retino verde/rosso sul mare: qui si scambia in conversione.
#
# Uscita: "DA COPIARE SU SD/arcade/1942.scr" (513x220, formato .scr come tutti
# gli altri loghi del menu).
# ============================================================================
import re, struct, sys

SRC = _os.path.join("machines", "timeplt", "timeplt_logo.h")
OUT = _os.path.join("DA COPIARE SU SD", "arcade", "timeplt.scr")
W, H = 224, 96
LARG = 513                    # la larghezza di tutti gli altri loghi del menu
ALT_MAX = 240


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
        sys.exit(f"ERRORE: manca {SRC}")
    v = leggi_header(SRC)
    px = decodifica(v)
    if len(px) != W * H:
        sys.exit(f"ERRORE: decodificati {len(px)} pixel invece di {W*H} — "
                 f"il formato RLE non e' quello atteso")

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

    # quanti pixel non neri? se sono pochissimi la decodifica e' andata storta
    non_neri = sum(1 for d in dati if d != (0, 0, 0))
    print(f"decodificati {len(px)} pixel, {non_neri} non neri "
          f"({100.0*non_neri/len(px):.1f}%)")
    if non_neri < len(px) // 50:
        sys.exit("ERRORE: quasi tutto nero — la decodifica non ha funzionato")

    h = round(H * LARG / W)
    if h > ALT_MAX:
        h = ALT_MAX
        w = round(W * h / H)
    else:
        w = LARG
    im = im.resize((w, h), Image.LANCZOS)

    _os.makedirs(_os.path.dirname(OUT), exist_ok=True)
    out = bytearray(struct.pack("<HHH", 0x5343, w, h))
    for r, g, b in im.getdata():
        out += struct.pack("<H", ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3))
    open(OUT, "wb").write(out)
    print(f"{OUT}: {w}x{h}, {len(out)} byte")
    im.save(_os.path.join("_verify_gfx", "timeplt_logo_check.png"))
    print("controllo visivo: _verify_gfx/timeplt_logo_check.png")


if __name__ == "__main__":
    main()

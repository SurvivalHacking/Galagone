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
# convert_pacman_logo.py — i loghi di PAC-MAN e MS. PAC-MAN per il menu,
# DAL SORGENTE. Uno script per tutti e due: stesso formato, stessa strada.
#
# ⭐ Nessun marquee da cercare in giro: il porting SPINNERINO PLUS si porta
# dietro `pacman_logo.h` e `mspacman_logo.h`, cioe' i logo TFT 224x96 gia'
# ritagliati. Qui si decodificano e si ingrandiscono per le card del menu
# GIOCHI ARCADE.
#
# ⚠️ IL FORMATO E' **RLE**, non RAW: lo dice l'intestazione dell'header stesso
# («RGB565 byte-swapped, RLE»), e va letto invece che indovinato — Galaga e
# Space Invaders erano RAW, Time Pilot e questi due sono compressi
# ([[feedback_costante_del_primo_caso]]). Il decodificatore e' quello di
# `convert_timeplt_logo.py`, cioe' la trascrizione di `menu_logo()` di
# SPINNERINO: il primo valore e' il MARCATORE, poi o un pixel letterale oppure
# marcatore + (lunghezza-1) + colore.
#
# ⛔⛔ I COLORI SONO **BYTE-SWAPPED**: SPINNERINO pilota un display SPI. Si
# scambiano qui, in conversione.
#
# ⭐ USCITA in FLASH, non .scr sulla SD: questi due giochi non leggono NIENTE
# dalla scheda e il logo era l'ultima cosa che ce li avrebbe costretti.
# ============================================================================
import re, sys

W, H = 224, 96
LARG = 513                    # la larghezza di tutti gli altri loghi del menu
ALT_MAX = 240

GIOCHI = [
    # (nome, header di partenza, header di arrivo, prefisso delle costanti)
    ("PAC-MAN",     _os.path.join("machines", "pacman", "pacman_logo.h"),
                    _os.path.join("machines", "pacman", "pacman_menu_logo.h"),
                    "PACMAN"),
    ("MS. PAC-MAN", _os.path.join("machines", "mspacman", "mspacman_logo.h"),
                    _os.path.join("machines", "mspacman", "mspacman_menu_logo.h"),
                    "MSPACMAN"),
]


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


def uno(nome, src, hdr, pref):
    if not _os.path.isfile(src):
        sys.exit(f"ERRORE: manca {src}")
    val = leggi_header(src)
    px = decodifica(val)
    if len(px) != W * H:
        sys.exit(f"ERRORE: {nome}: decodificati {len(px)} pixel invece di {W*H} "
                 f"— il formato non e' l'RLE atteso")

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
    print(f"{nome}: {len(val)} valori RLE -> {len(px)} pixel, "
          f"{non_neri} non neri ({100.0*non_neri/len(px):.1f}%)")
    if non_neri < len(px) // 50:
        sys.exit(f"ERRORE: {nome}: quasi tutto nero — la decodifica non ha funzionato")

    h = round(H * LARG / W)
    if h > ALT_MAX:
        h = ALT_MAX
        w = round(W * h / H)
    else:
        w = LARG
    im = im.resize((w, h), Image.LANCZOS)
    px565 = [((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3) for r, g, b in im.getdata()]

    with open(hdr, "w", encoding="utf-8", newline="\r\n") as f:
        f.write("// Generato da convert_pacman_logo.py - NON modificare a mano.\n")
        f.write(f"// Logo del menu, {w}x{h} RGB565 NATIVO (pannello DSI), RAW.\n")
        f.write("// Stesso formato e stessa dimensione delle card .scr degli altri\n")
        f.write(f"// giochi, ma in FLASH: {nome} non legge NIENTE dalla microSD.\n")
        f.write(f"#ifndef {pref}_MENU_LOGO_H\n#define {pref}_MENU_LOGO_H\n")
        f.write(f"#define {pref}_MENU_LOGO_W {w}\n#define {pref}_MENU_LOGO_H_PX {h}\n")
        f.write(f"const unsigned short {pref.lower()}_menu_logo[{pref}_MENU_LOGO_W * "
                f"{pref}_MENU_LOGO_H_PX] = {{\n")
        for i in range(0, len(px565), 16):
            f.write("  " + ",".join("0x%04X" % v for v in px565[i:i + 16]) +
                    ("," if i + 16 < len(px565) else "") + "\n")
        f.write("};\n#endif\n")
    print(f"  -> {hdr}: {w}x{h}, {len(px565)*2} byte di flash")

    _os.makedirs("_verify_gfx", exist_ok=True)
    chk = _os.path.join("_verify_gfx", f"{pref.lower()}_logo_check.png")
    im.save(chk)
    print(f"  controllo visivo: {chk}")


def main():
    for nome, src, hdr, pref in GIOCHI:
        uno(nome, src, hdr, pref)


if __name__ == "__main__":
    main()

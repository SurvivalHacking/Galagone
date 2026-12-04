#!/usr/bin/env python3
# -*- coding: utf-8 -*-

# --- ancoraggio alla RADICE DEL PROGETTO ------------------------------------
import os as _os
def _project_root():
    d = _os.path.dirname(_os.path.abspath(__file__))
    for cand in (d, _os.path.dirname(d)):
        if _os.path.isfile(_os.path.join(cand, "GALAGONE.ino")):
            return cand
    return d
_os.chdir(_project_root())
# ============================================================================
# convert_dkongjr_logo.py — il logo di DONKEY KONG JR per il menu GIOCHI ARCADE.
#
# ⭐ Nessun marquee da cercare in giro: il porting SPINNERINO PLUS si porta
# dietro `machines/dkong/dkong_logo.h`, cioe' il logo TFT 224x96 gia' ritagliato
# e approvato dall'utente. Qui si decodifica e si ingrandisce alla misura delle
# card del menu (513 px di larghezza, come tutte le altre).
#
# ⚠️ IL FORMATO E' **RLE**, come Time Pilot, Bomb Jack e Commando — non RAW come
# Galaga, Space Invaders e Arkanoid 2 ([[feedback_costante_del_primo_caso]]: il
# formato e' un dato del caso, non una proprieta' del progetto). Il
# decodificatore e' quello di `convert_commando_logo.py`, cioe' la trascrizione
# di `menu_logo()` di SPINNERINO: **il primo valore e' il MARCATORE**, poi o un
# pixel letterale oppure marcatore + (lunghezza-1) + colore.
# ⛔ Quel «-1» e' l'unica cosa che non si indovina: senza, la decodifica finisce
# con 20.700 pixel invece di 21.504 e sembra che il formato sia un altro.
# Il controllo che chiude la questione e' il CONTEGGIO: 224*96 = 21.504 esatti.
#
# ⛔⛔ I COLORI SONO **BYTE-SWAPPED** (SPINNERINO pilota un display SPI). Qui si
# raddrizzano in conversione, perche' il menu li blitta cosi' come sono. E'
# la stessa cosa che `romconv_dkong.py` fa sui cmap del gioco.
#
# ⭐ USCITA: `.scr` sulla microSD, **non** in flash. La ragione non e' la
# coerenza col file accanto ma il fatto che DONKEY KONG JR legge gia' 133 KB dalla
# scheda per le sue ROM: l'utente deve comunque copiare la cartella, e un file
# in piu' nella stessa copia non aggiunge un passaggio
# ([[feedback_asset_dove_lo_incontra_l_utente]]). I giochi che NON toccano la SD
# — Commando, Nibbler, Bomb Jack, Burnin' Rubber — hanno invece il logo in
# flash, e li' e' l'unica scelta giusta.
# ============================================================================
import re
import struct
import sys

W, H = 224, 96
LARG = 513                    # la larghezza di tutte le altre card del menu
ALT_MAX = 240                 # il logo sta a y=100 e la lista parte a y=340

SRC = _os.path.join("..", "SPINNERINO PLUS WIFI", "BACKUP SPINNERINO PLUS",
                    "SPINNERINO", "machines", "dkongjr", "dkongjr_logo.h")
OUT = _os.path.join("DA COPIARE SU SD", "arcade", "dkongjr.scr")


def leggi_header(path):
    if not _os.path.isfile(path):
        sys.exit("ERRORE: non trovo %s" % _os.path.abspath(path))
    txt = open(path, encoding="utf-8", errors="replace").read()
    corpo = txt.split("{", 1)[1].rsplit("}", 1)[0]
    return [int(x, 0) for x in re.findall(r"0[xX][0-9a-fA-F]+|\d+", corpo)]


def decodifica(v):
    """menu_logo() di SPINNERINO, trascritta (via convert_commando_logo.py)."""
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
    """byte-swapped (display SPI di SPINNERINO) -> nativo (pannello DSI)"""
    return ((c & 0xFF) << 8) | (c >> 8)


def main():
    val = leggi_header(SRC)
    px = decodifica(val)
    if len(px) != W * H:
        sys.exit("ERRORE: decodificati %d pixel invece di %d — il formato non e' "
                 "l'RLE atteso" % (len(px), W * H))

    try:
        from PIL import Image
    except ImportError:
        sys.exit("ERRORE: serve Pillow (pip install pillow)")

    nat = [swap565(c) for c in px]
    dati = [(((n >> 11) & 31) << 3, ((n >> 5) & 63) << 2, (n & 31) << 3) for n in nat]

    non_neri = sum(1 for d in dati if d != (0, 0, 0))
    print("DONKEY KONG JR: %d valori RLE -> %d pixel, %d non neri (%.1f%%)"
          % (len(val), len(px), non_neri, 100.0 * non_neri / len(px)))
    # ⭐ La rete che ha gia' salvato Commando e Bomb Jack: se la decodifica
    # sbaglia il formato il risultato e' quasi tutto nero, e senza questo
    # controllo uscirebbe un .scr vuoto che sembra un problema del menu.
    if non_neri < len(px) // 50:
        sys.exit("ERRORE: quasi tutto nero — la decodifica non ha funzionato")

    im = Image.new("RGB", (W, H))
    im.putdata(dati)

    # aspetto PRESERVATO, niente stretch: e' una card di menu
    h = int(round(H * LARG / float(W)))
    w = LARG
    if h > ALT_MAX:
        h = ALT_MAX
        w = int(round(W * ALT_MAX / float(H)))
    im = im.resize((w, h), Image.LANCZOS)

    _os.makedirs(_os.path.dirname(OUT), exist_ok=True)
    grezzi = im.tobytes()
    out = bytearray(struct.pack("<HHH", 0x5343, w, h))
    for i in range(0, len(grezzi), 3):
        r, g, b = grezzi[i], grezzi[i + 1], grezzi[i + 2]
        out += struct.pack("<H", ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3))
    open(OUT, "wb").write(out)
    print("scritto %s  (%dx%d, %d byte)" % (OUT, w, h, len(out)))

    # anteprima da GUARDARE prima di flashare: un logo si vede, non si deduce
    prev = _os.path.join("_verify_gfx", "dkongjr_logo_check.png")
    im.save(prev)
    print("anteprima %s" % prev)


if __name__ == "__main__":
    main()

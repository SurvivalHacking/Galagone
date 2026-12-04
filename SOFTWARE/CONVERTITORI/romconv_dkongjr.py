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
# romconv_dkongjr.py — DONKEY KONG JR (Nintendo 1982): dati per la microSD.
#
# ⭐⭐ E' IL SECONDO CASO, e il lavoro vero non e' il gioco nuovo: e' andare a
# riprendere TUTTE le costanti di DONKEY KONG rimaste dentro
# ([[feedback_costante_del_primo_caso]]). Ecco l'elenco, preso dalla FONTE
# (`machines/dkongjr/` di SPINNERINO) e non dedotto:
#
#   | dato         | dkong          | dkongjr        |
#   |--------------|----------------|----------------|
#   | ROM del Z80  | 16.384 (16 KB) | **24.576**     |
#   | ROM dell'8048| 4.096          | 4.096          |
#   | tile         | **256**        | **512** (due banchi, `gfx_bank`) |
#   | sprite       | [4][128][16]   | [4][128][16]   |
#   | tavolozze    | [4][256][4] + [4][16][4] | uguali |
#   | campioni PCM | 8 file propri  | **NON CE NE SONO** (vedi sotto) |
#
# ⛔⛔ I CAMPIONI SONO QUELLI DI DONKEY KONG, e non e' una svista mia: sta
# scritto nel sorgente, *«use Dkong sounds here to save flash memory, so the
# original DkongJr sounds are different»*. Qui vengono **duplicati** in
# `/dkongjr/` invece di far leggere il gioco dalla cartella dell'altro: 57 KB su
# una scheda da gigabyte non sono niente, e una dipendenza nascosta fra due
# cartelle e' esattamente il tipo di trappola che si paga mesi dopo, il giorno
# in cui qualcuno cancella `/dkong/`.
# ⚠️ Da dichiarare all'utente: **i versi degli effetti non sono quelli veri di
# Donkey Kong Jr**. E' un limite che arriva col sorgente, come i due gettoni per
# un credito di Burnin' Rubber.
#
# ⛔⛔⛔ LE TAVOLOZZE VANNO GIRATE, come per dkong: gli header di SPINNERINO
# sono RGB565 byte-swapped (display SPI), il pannello DSI vuole i valori nativi.
#
# Uso:
#   python romconv_dkongjr.py              scrive i .bin in DA COPIARE SU SD/dkongjr/
#   python romconv_dkongjr.py --verifica   non scrive: rilegge i .bin e li
#                                          riconverte, confrontando VALORE PER VALORE
# ============================================================================
import os
import re
import sys
import struct

SPIN = os.path.join("..", "SPINNERINO PLUS WIFI", "BACKUP SPINNERINO PLUS",
                    "SPINNERINO", "machines")
SRC_JR = os.path.join(SPIN, "dkongjr")
SRC_DK = os.path.join(SPIN, "dkong")          # solo per i campioni
OUT_DIR = os.path.join("DA COPIARE SU SD", "dkongjr")

VERIFICA = "--verifica" in sys.argv


def leggi_array(cartella, nome_file, nome_array):
    """Come in romconv_dkong.py: commenti via PRIMA (ce ne sono con dentro dei
    numeri), e si parte dalla graffa di QUELL'array — `dkongjr_cmap.h` ne
    contiene due."""
    testo = open(os.path.join(cartella, nome_file), encoding="utf-8",
                 errors="replace").read()
    testo = re.sub(r"/\*.*?\*/", " ", testo, flags=re.S)
    testo = re.sub(r"//[^\n]*", " ", testo)

    m = re.search(r"\b%s\s*(?:\[[^\]]*\])+\s*=\s*" % re.escape(nome_array), testo)
    if not m:
        sys.exit("ERRORE: non trovo l'array %s in %s" % (nome_array, nome_file))
    i = testo.index("{", m.end())
    liv, j = 0, i
    while j < len(testo):
        if testo[j] == "{":
            liv += 1
        elif testo[j] == "}":
            liv -= 1
            if liv == 0:
                break
        j += 1
    return [int(v, 0) for v in re.findall(r"0[xX][0-9A-Fa-f]+|\d+", testo[i:j + 1])]


def swap16(v):
    return ((v & 0xFF) << 8) | ((v >> 8) & 0xFF)


# (file .bin, cartella, header, array, formato, valori attesi, gira i byte)
TABELLA = [
    ("rom1.bin",    SRC_JR, "dkongjr_rom1.h",      "dkongjr_rom1",            "B", 24576, False),
    ("rom2.bin",    SRC_JR, "dkongjr_rom2.h",      "dkongjr_rom2",            "B",  4096, False),
    # ⛔ 512 tile, non 256: il gioco commuta il banco scrivendo a $7C80
    ("tiles.bin",   SRC_JR, "dkongjr_tilemap.h",   "dkongjr_tilemap",         "H",  4096, False),
    ("sprites.bin", SRC_JR, "dkongjr_spritemap.h", "dkongjr_sprites",         "I",  8192, False),
    ("cmap.bin",    SRC_JR, "dkongjr_cmap.h",      "dkongjr_colormap",        "H",  4096, True),
    ("cmaps.bin",   SRC_JR, "dkongjr_cmap.h",      "dkongjr_colormap_sprite", "H",   256, True),
    # ⛔ i campioni sono quelli di DONKEY KONG: vedi l'intestazione
    ("s_walk0.bin", SRC_DK, "dkong_sample_walk0.h",   "dkong_sample_walk0",   "B",  None, False),
    ("s_walk1.bin", SRC_DK, "dkong_sample_walk1.h",   "dkong_sample_walk1",   "B",  None, False),
    ("s_walk2.bin", SRC_DK, "dkong_sample_walk2.h",   "dkong_sample_walk2",   "B",  None, False),
    ("s_jump.bin",  SRC_DK, "dkong_sample_jump.h",    "dkong_sample_jump",    "B",  None, False),
    ("s_stomp.bin", SRC_DK, "dkong_sample_stomp.h",   "dkong_sample_stomp",   "B",  None, False),
    ("s_roar.bin",  SRC_DK, "dkong_sample_roar.h",    "dkong_sample_roar",    "B",  None, False),
    ("s_fall.bin",  SRC_DK, "dkong_sample_fall.h",    "dkong_sample_fall",    "B",  None, False),
    ("s_snap.bin",  SRC_DK, "dkong_sample_snapjaw.h", "dkong_sample_snapjaw", "B",  None, False),
]

PASSO = {"B": 1, "H": 2, "I": 4}


def main():
    if not os.path.isdir(SRC_JR):
        sys.exit("ERRORE: non trovo gli header di SPINNERINO in\n  %s"
                 % os.path.abspath(SRC_JR))
    if not VERIFICA:
        os.makedirs(OUT_DIR, exist_ok=True)

    ok = errori = 0
    totale = 0
    print("DONKEY KONG JR - dati per la microSD  (fonte: header SPINNERINO PLUS)")
    print("-" * 76)

    for bin_name, cart, hdr, arr, fmt, attesi, gira in TABELLA:
        vals = leggi_array(cart, hdr, arr)
        if attesi is not None and len(vals) != attesi:
            print("  %-12s ERRORE: %d valori invece di %d" % (bin_name, len(vals), attesi))
            errori += 1
            continue

        usciti = [swap16(v) for v in vals] if gira else vals
        dati = struct.pack("<%d%s" % (len(usciti), fmt), *usciti)
        percorso = os.path.join(OUT_DIR, bin_name)
        da_dkong = (cart == SRC_DK)

        if VERIFICA:
            if not os.path.isfile(percorso):
                print("  %-12s ERRORE: manca (lancia lo script senza --verifica)" % bin_name)
                errori += 1
                continue
            grezzi = open(percorso, "rb").read()
            if len(grezzi) != len(dati):
                print("  %-12s ERRORE: %d byte sul disco, %d attesi"
                      % (bin_name, len(grezzi), len(dati)))
                errori += 1
                continue
            riletti = list(struct.unpack("<%d%s" % (len(usciti), fmt), grezzi))
            indietro = [swap16(v) for v in riletti] if gira else riletti
            diversi = sum(1 for a, b in zip(indietro, vals) if a != b)
            if diversi:
                print("  %-12s ERRORE: %d valori diversi dall'header" % (bin_name, diversi))
                errori += 1
            else:
                print("  %-12s OK  %6d valori, %7d byte%s"
                      % (bin_name, len(vals), len(grezzi),
                         "  (byte girati)" if gira else
                         ("  (dai campioni di DKONG)" if da_dkong else "")))
                ok += 1
                totale += len(grezzi)
        else:
            open(percorso, "wb").write(dati)
            print("  %-12s scritto  %6d valori, %7d byte%s"
                  % (bin_name, len(vals), len(dati),
                     "  (byte girati)" if gira else
                     ("  (dai campioni di DKONG)" if da_dkong else "")))
            ok += 1
            totale += len(dati)

    print("-" * 76)
    print("%s: %d su %d   totale %d byte (%.1f KB)"
          % ("VERIFICA" if VERIFICA else "SCRITTI", ok, len(TABELLA), totale, totale / 1024.0))
    if not VERIFICA:
        print("Copia la cartella '%s' sulla SD come /dkongjr/" % OUT_DIR)
    if errori:
        sys.exit(1)


if __name__ == "__main__":
    main()

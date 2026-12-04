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
# romconv_dkong3.py — DONKEY KONG 3 (Nintendo 1983): dati per la microSD.
#
# ⭐⭐⭐ QUESTA VOLTA LA ZIP C'E' (`ROMS/dkong3.zip`, 16 file), e quattro
# regioni su sei sono ricavate DA LEI e provate identiche agli header del
# porting che gira. E' la verifica indipendente che manca a DONKEY KONG e a
# DONKEY KONG JR ([[feedback_verify_against_source_not_copy]]).
#
#   | regione        | fonte | prova |
#   |----------------|-------|-------|
#   | ROM del Z80    | ZIP   | ✅ ricostruita e IDENTICA all'header |
#   | 2 ROM sonore   | ZIP   | ✅ IDENTICHE all'header |
#   | PROM color codes | ZIP | ✅ IDENTICA all'header |
#   | 512 tile       | ZIP   | ✅ DECODIFICATI e identici all'header |
#   | 256 sprite x4  | header| ⛔ il layout non e' stato trovato (v. sotto) |
#   | 64 tavolozze   | header| ⛔ non ricavate dalle PROM |
#
# ⭐ LA MAPPA DELLA ROM DEL Z80 E' RICAVATA DAI DATI, non indovinata: le quattro
# ROM stanno a **0x0000, 0x2000, 0x4000 e 0x8000** — la quarta NON e' contigua —
# e tutto il resto dell'immagine da 64 KB e' 0xFF. Ricostruita cosi' dalla zip,
# combacia con l'header byte per byte.
#
# ⭐ LA DECODIFICA DEI TILE, anch'essa ricavata e poi PROVATA sui 4096 valori:
# `dk3v.3n` = piano 0, `dk3v.3p` = piano 1, bit MSB-first, il piano 0 e' quello
# meno significativo, tile **TRASPOSTO** e con le righe **invertite**. Il
# commento in cima all'header (`TILE_TRANSPOSE=True`) diceva meta' della storia:
# il resto e' uscito provando le 64 combinazioni e confrontando col risultato.
#
# ⛔ GLI SPRITE RESTANO PRESI DALL'HEADER. Sono state provate 3.072 combinazioni
# (ordine dei quattro blocchi 8x8, ordine dei piani, MSB/LSB, trasposizione, due
# flip) e nessuna li riproduce: il layout e' un altro. Non si tira a indovinare
# ([[feedback_no_debug_static_only]]): finche' non lo si trova, la fonte resta
# il porting che gira — dichiarato, non nascosto.
#
# ⛔⛔ LE TAVOLOZZE VANNO GIRATE (RGB565 byte-swapped di SPINNERINO -> nativo).
#
# Uso:
#   python romconv_dkong3.py              scrive i .bin in DA COPIARE SU SD/dkong3/
#   python romconv_dkong3.py --verifica   non scrive: confronta i .bin con gli
#                                         header E con la ZIP, valore per valore
# ============================================================================
import os
import re
import sys
import struct
import zipfile

SPIN = os.path.join("..", "SPINNERINO PLUS WIFI", "BACKUP SPINNERINO PLUS",
                    "SPINNERINO", "machines", "dkong3")
ZIP = os.path.join("ROMS", "dkong3.zip")
OUT_DIR = os.path.join("DA COPIARE SU SD", "dkong3")

VERIFICA = "--verifica" in sys.argv

# Mappa della ROM del Z80: la quarta ROM sta a 0x8000, non a 0x6000.
PROG = ((0x0000, "dk3c.7b"), (0x2000, "dk3c.7c"),
        (0x4000, "dk3c.7d"), (0x8000, "dk3c.7e"))
PROG_SZ = 0x10000


def leggi_array(nome_file, nome_array):
    testo = open(os.path.join(SPIN, nome_file), encoding="utf-8", errors="replace").read()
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


def rom_z80(z):
    """Immagine da 64 KB: 0xFF ovunque, le quattro ROM alle loro posizioni."""
    img = bytearray(b"\xFF" * PROG_SZ)
    for off, nome in PROG:
        r = z.read(nome)
        img[off:off + len(r)] = r
    return bytes(img)


def tiles_da_zip(z):
    """512 tile 8x8 a 2 bit, un uint16 per riga. Parametri RICAVATI e provati."""
    p0, p1 = z.read("dk3v.3n"), z.read("dk3v.3p")
    out = []
    for t in range(512):
        px = [[0] * 8 for _ in range(8)]
        for r in range(8):
            b0, b1 = p0[t * 8 + r], p1[t * 8 + r]
            for c in range(8):
                bit = 7 - c                      # MSB-first
                px[r][c] = ((b0 >> bit) & 1) | (((b1 >> bit) & 1) << 1)
        for i in range(8):                       # trasposto, righe invertite
            v = 0
            for jj in range(8):
                v |= px[7 - jj][i] << (2 * jj)
            out.append(v)
    return out


def main():
    if not os.path.isfile(ZIP):
        sys.exit("ERRORE: manca %s" % os.path.abspath(ZIP))
    if not os.path.isdir(SPIN):
        sys.exit("ERRORE: non trovo gli header in %s" % os.path.abspath(SPIN))
    z = zipfile.ZipFile(ZIP)
    if not VERIFICA:
        os.makedirs(OUT_DIR, exist_ok=True)

    print("DONKEY KONG 3 - dati per la microSD")
    print("  ROM: %s   header di riscontro: SPINNERINO PLUS" % ZIP)
    print("-" * 78)

    # (nome, dati in byte, com'e' stato ottenuto, prova contro l'header)
    lavori = []

    # --- dalla ZIP, con prova contro l'header --------------------------------
    img = rom_z80(z)
    hdr = leggi_array("dkong3_rom.h", "dkong3_rom_cpu")
    lavori.append(("rom1.bin", img, "ZIP (4 ROM: 0x0000/0x2000/0x4000/0x8000)",
                   bytes(hdr) == img))

    for nome_bin, f_zip, nome_hdr in (("snd_a.bin", "dk3c.5l", "dkong3_rom_sound_a"),
                                      ("snd_b.bin", "dk3c.6h", "dkong3_rom_sound_b")):
        dati = z.read(f_zip)
        h = leggi_array("dkong3_sound_roms.h", nome_hdr)
        lavori.append((nome_bin, dati, "ZIP (%s)" % f_zip, bytes(h) == dati))

    cc = z.read("dkc1-v.2n")
    h = leggi_array("dkong3_color_codes.h", "color_codes_prom")
    lavori.append(("ccodes.bin", cc, "ZIP (dkc1-v.2n)", bytes(h) == cc))

    tv = tiles_da_zip(z)
    h = leggi_array("dkong3_tilemap.h", "dkong3_tilemap")
    lavori.append(("tiles.bin", struct.pack("<%dH" % len(tv), *tv),
                   "ZIP (dk3v.3n/3p, decodificati)", h == tv))

    # --- dagli header (layout non ricavato) ----------------------------------
    sp = leggi_array("dkong3_spritemap.h", "dkong3_sprites")
    if len(sp) != 4 * 256 * 16:
        sys.exit("ERRORE: spritemap ha %d valori invece di %d" % (len(sp), 4 * 256 * 16))
    lavori.append(("sprites.bin", struct.pack("<%dI" % len(sp), *sp),
                   "header (layout non ricavato)", None))

    cm = leggi_array("dkong3_cmap.h", "dkong3_colormap_sprite")
    if len(cm) != 64 * 4:
        sys.exit("ERRORE: colormap ha %d valori invece di %d" % (len(cm), 64 * 4))
    cm_nat = [swap16(v) for v in cm]
    lavori.append(("cmap.bin", struct.pack("<%dH" % len(cm_nat), *cm_nat),
                   "header, byte GIRATI", None))

    # ------------------------------------------------------------------ esito
    ok = errori = 0
    totale = 0
    provati_da_zip = 0
    for nome, dati, fonte, prova in lavori:
        percorso = os.path.join(OUT_DIR, nome)
        if VERIFICA:
            if not os.path.isfile(percorso):
                print("  %-11s ERRORE: manca (lancia lo script senza --verifica)" % nome)
                errori += 1
                continue
            grezzi = open(percorso, "rb").read()
            if grezzi != dati:
                print("  %-11s ERRORE: il file sul disco non combacia" % nome)
                errori += 1
                continue
        else:
            open(percorso, "wb").write(dati)

        marchio = ("PROVATO == header" if prova is True else
                   "DIVERSO dall'header!" if prova is False else "non verificabile")
        if prova is False:
            errori += 1
        else:
            ok += 1
            totale += len(dati)
            if prova is True:
                provati_da_zip += 1
        print("  %-11s %7d byte  %-38s %s"
              % (nome, len(dati), fonte, marchio))

    print("-" * 78)
    print("%s: %d su %d   totale %d byte (%.1f KB)"
          % ("VERIFICA" if VERIFICA else "SCRITTI", ok, len(lavori), totale, totale / 1024.0))
    print("regioni ricavate dalla ZIP e provate identiche all'header: %d su %d"
          % (provati_da_zip, len(lavori)))
    if not VERIFICA:
        print("Copia la cartella '%s' sulla SD come /dkong3/" % OUT_DIR)
    if errori:
        sys.exit(1)


if __name__ == "__main__":
    main()

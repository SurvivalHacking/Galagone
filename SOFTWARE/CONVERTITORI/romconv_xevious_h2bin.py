# -*- coding: utf-8 -*-
"""
romconv_xevious_h2bin.py — Xevious per CABINATONE, dati presi ALLA LETTERA dal
porting che GIRA (SPINNERINO PLUS WIFI, machines/xevious/*.h).

Perche' non si riparte dallo zip MAME: il renderer di SPINNERINO legge tile e
sprite gia' PRE-RUOTATI e con le 4 varianti di flip pre-calcolate. Rigenerarli
da capo significherebbe riscrivere le decodifiche e riaprire la caccia agli
offset. Qui si estraggono i numeri dagli header che sull'hardware funzionano:
i dati sono identici bit per bit a quelli del porting di partenza.

  header SPINNERINO                       -> file su /sdcard/xevious/
  xevious_rom_cpu1[]      16384 byte      -> rom1.bin     (CPU main)
  xevious_rom_cpu2[]       8192           -> rom2.bin     (CPU sub)
  xevious_rom_cpu3[]       4096           -> rom3.bin     (CPU sound)
  xevious_bgdata_2a[]      4096           -> bg2a.bin     (terreno, xvi_9.2a)
  xevious_bgdata_2b[]      8192           -> bg2b.bin     (terreno, xvi_10.2b)
  xevious_bg_rom2c[]       4096           -> bg2c.bin     (terreno, xvi_11.2c)
  xevious_bgtiles[512][8]  uint16 LE      -> bgtiles.bin  (BG 2bpp, pre-ruotati)
  xevious_tilemap[512][8]  uint16 LE      -> chars.bin    (FG 2bpp, pre-ruotati)
  xevious_sprites[4][324][16] uint64 LE   -> sprites.bin  (16x16 3bpp, 4 flip)
  cmap_fg[64][4]+cmap_bg[128][4]+cmap_spr[64][8] uint16 LE -> colors.bin
  xevious_wavetable[8][32] int8           -> wave.bin     (WSG Namco)

⭐⭐ COME SI RIGENERA TUTTO (flusso IN USO dal 2026-08-02):

    python romconv_xevious.py            # scrive rom1.bin dal set PARENT NAMCO
                                         # (xevious.zip) + i 12 byte di bypass
    python romconv_xevious_h2bin.py --parent   # riscrive gli altri DIECI file
                                               # dagli header di SPINNERINO e
                                               # NON tocca rom1.bin

Il risultato e' quello che gira sul CABINATONE: **CPU del set originale NAMCO**
(nell'attract «© 1982 NAMCO LTD.» e il logo **namco** rosso) e **tutto il resto
da SPINNERINO** (grafica pre-ruotata, palette, wavetable). CRC attesi dal
firmware: rom1 **095A19DA**, gli altri li stampa questo script.

⚠️ Senza --parent, rom1 viene riscritta col set **xevios** (bootleg) + patch a
   0x3ed4 — quella che gira su SPINNERINO. Funziona identica, ma l'attract dice
   «© 1980 WATSON CO.». Se si usa quella, in `xev_load` va rimesso il CRC
   **BE8E2FCD**.
⚠️ La palette di SPINNERINO va bene per entrambi i set: il logo namco esce rosso
   lo stesso, non serve la palette ricavata dalle PROM.

⚠️ I colori restano RGB565 **byte-swapped** come negli header (erano per il TFT
   SPI): li de-swappa il firmware all'avvio, in xev_init_colors().
"""

import os
import re
import sys
import zlib


def _project_root():
    """Rende lo script eseguibile sia dalla radice sia da ROM CONVERTER PY."""
    here = os.path.dirname(os.path.abspath(__file__))
    for cand in (here, os.path.dirname(here)):
        if os.path.exists(os.path.join(cand, "GALAGONE.ino")):
            os.chdir(cand)
            return cand
    raise SystemExit("GALAGONE.ino non trovato: lancia lo script dentro il progetto")


ROOT = _project_root()

SPIN = os.path.join(
    os.path.dirname(ROOT),
    "SPINNERINO PLUS WIFI", "BACKUP SPINNERINO PLUS", "SPINNERINO",
    "machines", "xevious")

OUT = os.path.join(ROOT, "DA COPIARE SU SD", "xevious")

NUM = re.compile(r"-?0[xX][0-9a-fA-F]+|-?\d+")


def estrai(header, simbolo):
    """Tutti i numeri dell'inizializzatore di `simbolo` dentro `header`."""
    path = os.path.join(SPIN, header)
    with open(path, "r", encoding="latin-1") as f:
        testo = f.read()
    # la definizione: <tipo> <simbolo>[...] = {  ... };
    m = re.search(re.escape(simbolo) + r"\s*(\[[^=]*?\])?\s*=\s*\{", testo)
    if not m:
        raise SystemExit("simbolo %s non trovato in %s" % (simbolo, header))
    i = testo.index("{", m.end() - 1)
    # si scorre fino alla graffa che chiude, saltando i commenti
    livello, j = 0, i
    while j < len(testo):
        c = testo[j]
        if testo.startswith("//", j):
            j = testo.find("\n", j)
            if j < 0:
                break
            continue
        if testo.startswith("/*", j):
            j = testo.find("*/", j) + 2
            continue
        if c == "{":
            livello += 1
        elif c == "}":
            livello -= 1
            if livello == 0:
                break
        j += 1
    corpo = testo[i:j]
    corpo = re.sub(r"//[^\n]*", "", corpo)
    corpo = re.sub(r"/\*.*?\*/", "", corpo, flags=re.S)
    return [int(v, 0) for v in NUM.findall(corpo)]


def scrivi(nome, dati, larghezza, attesi):
    """larghezza = byte per elemento (1 con segno = int8)."""
    if len(dati) != attesi:
        raise SystemExit("%s: %d valori invece di %d" % (nome, len(dati), attesi))
    if larghezza == 1:
        b = bytes((v & 0xFF) for v in dati)
    else:
        b = b"".join(int(v & ((1 << (larghezza * 8)) - 1)).to_bytes(larghezza, "little")
                     for v in dati)
    p = os.path.join(OUT, nome)
    with open(p, "wb") as f:
        f.write(b)
    print("  %-12s %7d byte   CRC %08X" % (nome, len(b), zlib.crc32(b) & 0xFFFFFFFF))
    return zlib.crc32(b) & 0xFFFFFFFF


def main():
    parent = "--parent" in sys.argv
    if not os.path.isdir(SPIN):
        raise SystemExit("sorgente SPINNERINO non trovato:\n  " + SPIN)
    os.makedirs(OUT, exist_ok=True)

    print("Xevious: dati dal porting SPINNERINO PLUS")
    print("  da: %s" % SPIN)
    print("  a : %s\n" % OUT)

    crc = {}

    if parent:
        print("  rom1.bin     LASCIATA COM'E' (set parent originale, --parent)")
    else:
        crc["rom1"] = scrivi("rom1.bin",
                             estrai("xevious_rom_cpu1.h", "xevious_rom_cpu1"), 1, 0x4000)
    crc["rom2"] = scrivi("rom2.bin",
                         estrai("xevious_rom_cpu2.h", "xevious_rom_cpu2"), 1, 0x2000)
    crc["rom3"] = scrivi("rom3.bin",
                         estrai("xevious_rom_cpu3.h", "xevious_rom_cpu3"), 1, 0x1000)

    crc["bg2a"] = scrivi("bg2a.bin",
                         estrai("xevious_bgdata.h", "xevious_bgdata_2a"), 1, 0x1000)
    crc["bg2b"] = scrivi("bg2b.bin",
                         estrai("xevious_bgdata.h", "xevious_bgdata_2b"), 1, 0x2000)
    crc["bg2c"] = scrivi("bg2c.bin",
                         estrai("xevious_bg_rom2c.h", "xevious_bg_rom2c"), 1, 0x1000)

    crc["bgtiles"] = scrivi("bgtiles.bin",
                            estrai("xevious_bgtiles.h", "xevious_bgtiles"), 2, 512 * 8)
    crc["chars"] = scrivi("chars.bin",
                          estrai("xevious_tilemap.h", "xevious_tilemap"), 2, 512 * 8)
    crc["sprites"] = scrivi("sprites.bin",
                            estrai("xevious_spritemap.h", "xevious_sprites"), 8,
                            4 * 324 * 16)

    colori = (estrai("xevious_cmap.h", "xevious_cmap_fg")
              + estrai("xevious_cmap.h", "xevious_cmap_bg")
              + estrai("xevious_cmap.h", "xevious_cmap_sprites"))
    crc["colors"] = scrivi("colors.bin", colori, 2, 64 * 4 + 128 * 4 + 64 * 8)

    crc["wave"] = scrivi("wave.bin",
                         estrai("xevious_wavetable.h", "xevious_wavetable"), 1, 8 * 32)

    # sprmask non serve piu': il renderer di SPINNERINO usa "colore 0 =
    # trasparente" nella colormap sprite, come sull'hardware di partenza.
    vecchio = os.path.join(OUT, "sprmask.bin")
    if os.path.exists(vecchio):
        os.remove(vecchio)
        print("  sprmask.bin  RIMOSSO (non lo usa il renderer di SPINNERINO)")

    print("\nCRC da tenere allineati in xevious.cpp (xev_load):")
    for k in ("rom1", "rom2", "rom3", "bg2a", "bg2b", "bg2c",
              "chars", "bgtiles", "sprites", "wave", "colors"):
        if k in crc:
            print("    %-8s 0x%08X" % (k, crc[k]))


if __name__ == "__main__":
    main()

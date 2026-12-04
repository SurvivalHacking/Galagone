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
# romconv_goldnaxe.py - GOLDEN AXE (Sega System 16B, 1989) per CABINATONE.
#
# ROMS/goldnaxe.zip  ->  DA COPIARE SU SD/goldnaxe/*.bin
#
# ⭐ IL SET, verificato alla FONTE (MAME src/mame/sega/segas16b.cpp):
#     GAME( 1989, goldnaxe, 0, system16b_i8751_5797, goldnaxe, segas16b_state,
#           init_generic_5797, ROT0, "Sega",
#           "Golden Axe (set 6, US) (8751 317-123A)", 0 )
#   - **ROT0**: orizzontale, il pannello NON si gira.
#   - `init_generic_5797`: **NIENTE FD1094**, il programma 68000 e' in chiaro.
#     Era il rischio che poteva azzerare il porting: verificato per primo.
#   - `system16b_i8751_5797`: vuole pero' l'**MCU i8751 (317-123A)**, che nella
#     zip c'e' (4 KB). Vedi la nota in fondo: senza un core MCS-51 il gioco non
#     parte, perche' e' l'MCU a programmare il mappatore 315-5195.
#   - ROM board **171-5797**.
#
# I 14 file della zip corrispondono uno a uno a `ROM_START(goldnaxe)`, e ogni
# CRC32 e' controllato qui sotto: e' cosi' che si prova che la zip e' il set
# giusto senza doverlo scoprire sul cabinato.
#
# ⛔⛔ LA TRAPPOLA DI QUESTO SET: gli SPRITE non si concatenano.
# `ROM_LOAD16_BYTE` + `ROM_CONTINUE` significa che ognuno dei sei file da 256 KB
# e' **spezzato in due meta'**: la prima meta' va a `base`, la seconda a
# `base + 0x100000`. E i file vanno a coppie, uno sui byte PARI e uno sui
# DISPARI di una regione **big-endian**. Concatenarli in fila darebbe grafica
# sbagliata in modo non ovvio. Qui si riproduce la mappa del driver alla lettera,
# **buco compreso**: 0x0C0000-0x0FFFFF resta VUOTO (256 KB di zeri) dentro una
# regione da 0x1C0000.
# ----------------------------------------------------------------------------
import sys
import zlib
import zipfile
from pathlib import Path

ZIP = Path("ROMS/goldnaxe.zip")
OUT = Path("DA COPIARE SU SD/goldnaxe")

# CRC32 da ROM_START(goldnaxe) di segas16b.cpp
CRC = {
    "epr-12545.ic2": 0xa97c4e4d, "epr-12544.ic1": 0x5e38f668,
    "epr-12385.ic19": 0xb8a4e7e0, "epr-12386.ic20": 0x25d7d779,
    "epr-12387.ic21": 0xc7fcadf3,
    "mpr-12378.ic9": 0x119e5a82, "mpr-12379.ic12": 0x1a0e8c57,
    "mpr-12380.ic10": 0xbb2c0853, "mpr-12381.ic13": 0x81ba6ecc,
    "mpr-12382.ic11": 0x81601c6f, "mpr-12383.ic14": 0x5dbacf7a,
    "epr-12390.ic8": 0x399fc5f5, "mpr-12384.ic6": 0x6218d8e7,
    "317-0123a.c2": 0xcf19e7d4,
}


def leggi(z, nome):
    d = z.read(nome)
    c = zlib.crc32(d) & 0xFFFFFFFF
    if CRC[nome] != c:
        raise SystemExit("ERRORE: %s ha crc32 %08x, atteso %08x"
                         % (nome, c, CRC[nome]))
    return d


def costruisci():
    if not ZIP.is_file():
        raise SystemExit("ERRORE: manca %s" % ZIP)
    with zipfile.ZipFile(ZIP) as z:
        r = {}

        # --- 68000: ROM_LOAD16_BYTE, regione BIG-ENDIAN -------------------
        # ic2 all'offset 0 = byte PARI = meta' ALTA della word;
        # ic1 all'offset 1 = byte DISPARI = meta' BASSA.
        alto, basso = leggi(z, "epr-12545.ic2"), leggi(z, "epr-12544.ic1")
        main = bytearray(0x80000)
        for i in range(len(alto)):
            main[i * 2]     = alto[i]
            main[i * 2 + 1] = basso[i]
        r["main"] = bytes(main)

        # --- tile: tre file in fila, nessuna interlacciatura ---------------
        r["tiles"] = (leggi(z, "epr-12385.ic19") + leggi(z, "epr-12386.ic20")
                      + leggi(z, "epr-12387.ic21"))

        # --- sprite: interlacciati A COPPIE e SPEZZATI a meta' -------------
        # (dispari, pari, base) — l'ordine e' quello del ROM_START
        coppie = [("mpr-12378.ic9", "mpr-12379.ic12", 0x000000),
                  ("mpr-12380.ic10", "mpr-12381.ic13", 0x040000),
                  ("mpr-12382.ic11", "mpr-12383.ic14", 0x080000)]
        spr = bytearray(0x1C0000)          # ⚠️ piu' grande dei dati: c'e' un BUCO
        for f_disp, f_pari, base in coppie:
            d, p = leggi(z, f_disp), leggi(z, f_pari)
            for meta in (0, 1):            # ROM_LOAD16_BYTE poi ROM_CONTINUE
                dst = base + meta * 0x100000
                off = meta * 0x20000
                for i in range(0x20000):
                    spr[dst + i * 2]     = p[off + i]   # offset 0 = pari
                    spr[dst + i * 2 + 1] = d[off + i]   # offset 1 = dispari
        r["sprites"] = bytes(spr)

        # --- sonoro: Z80 + campioni uPD7759 --------------------------------
        r["snd"] = leggi(z, "epr-12390.ic8")     # 32 KB, codice Z80
        r["pcm"] = leggi(z, "mpr-12384.ic6")     # 128 KB, campioni uPD7759
        # --- MCU i8751 -----------------------------------------------------
        r["mcu"] = leggi(z, "317-0123a.c2")      # 4 KB
    return r


ATTESE = {"main": 0x80000, "tiles": 0x60000, "sprites": 0x1C0000,
          "snd": 0x8000, "pcm": 0x20000, "mcu": 0x1000}

NOTE = {
    "main":    "68000, gia' in chiaro (niente FD1094)",
    "tiles":   "3 piani di tile 8x8",
    "sprites": "interlacciati a coppie, buco 0x0C0000-0x0FFFFF",
    "snd":     "Z80 sonoro",
    "pcm":     "campioni uPD7759 (la voce)",
    "mcu":     "programma dell'i8751 317-123A",
}


def scrivi(reg):
    OUT.mkdir(parents=True, exist_ok=True)
    print("=== GOLDEN AXE (System 16B, set 6 US) -> %s/ ===" % OUT)
    tot = 0
    for nome in ("main", "tiles", "sprites", "snd", "pcm", "mcu"):
        d = reg[nome]
        if len(d) != ATTESE[nome]:
            raise SystemExit("ERRORE: %s e' %d byte, attesi %d"
                             % (nome, len(d), ATTESE[nome]))
        p = OUT / (nome + ".bin")
        p.write_bytes(d)
        tot += len(d)
        print("  %-12s %8d byte   %s" % (p.name, len(d), NOTE[nome]))
    # controllo del buco: se un giorno sparisse, la mappa degli sprite e'
    # cambiata e la grafica sarebbe sbagliata senza dirlo
    buco = reg["sprites"][0x0C0000:0x100000]
    print("\n  buco degli sprite 0x0C0000-0x0FFFFF: %s"
          % ("VUOTO, come nel driver" if not any(buco) else "⛔ NON vuoto!"))
    print("  totale %.2f MB. Copiare la cartella 'goldnaxe' nella RADICE della SD."
          % (tot / 1048576.0))


if __name__ == "__main__":
    regioni = costruisci()
    if "--verifica" in sys.argv:
        print("=== VERIFICA (nessun file scritto) ===")
        print("  14 CRC32 su 14 corrispondono a ROM_START(goldnaxe) di MAME")
        for k, n in ATTESE.items():
            print("  regione %-8s %8d byte  %s"
                  % (k, len(regioni[k]), "OK" if len(regioni[k]) == n else "ERRATA"))
        sys.exit(0)
    scrivi(regioni)

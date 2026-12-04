#!/usr/bin/env python3
import os as _os, sys as _sys
def _project_root():
    d = _os.path.dirname(_os.path.abspath(__file__))
    # lo script vive in DUE copie (radice e "ROM CONVERTER PY"): in entrambi i
    # casi si lavora dalla RADICE del progetto ([[feedback_python_converters]]).
    if _os.path.basename(d).upper() == "ROM CONVERTER PY":
        d = _os.path.dirname(d)
    return d
_os.chdir(_project_root())
# ----------------------------------------------------------------------------
# romconv_polepos.py — POLE POSITION (Namco 1982) per CABINATONE, dati su microSD.
#
# Set MAME **polepos** (driver `src/mame/namco/polepos.cpp`, riga
# `GAME( 1982, polepos, 0, polepos, poleposa, polepos_state, empty_init, ROT0,
# "Namco", "Pole Position (World)", ...)`). I CRC qui sotto sono quelli di
# `ROM_START( polepos )` + i quattro programmi dei custom Namco (51xx/52xx/53xx/
# 54xx.bin, dai `ROM_START( namco_5Nxx )` dei device), controllati file per file
# ([[feedback_set_rom_sbagliato_e_alias]]).
#
# Ingresso : ROMS/polepos.zip
# Uscita   : DA COPIARE SU SD/polepos/
#   main.bin     12288  programma Z80 $0000-$2FFF (pp3_9.6h + pp1_10b.5h)
#   sub1.bin     16384  programma Z8002 #1 $0000-$3FFF, byte nell'ORDINE DEGLI
#                       INDIRIZZI (big endian: il byte pari e' il bit 15-8).
#                       ROM_LOAD16_BYTE: pp3_2.8l ai byte PARI, pp3_1.8m ai DISPARI
#   sub2.bin     16384  idem Z8002 #2 (pp3_6.4l pari, pp3_5.4m dispari)
#   chars.bin    16384  256 caratteri 8x8 «alpha», UN BYTE PER PIXEL (pen 0..3)
#   tiles.bin    16384  256 caratteri 8x8 dello sfondo, idem
#   spr.bin      32768  128 sprite 16x16, un byte per pixel (pen 0..15)
#   bigspr.bin  131072  128 sprite 32x32, idem (le ultime 32 vuote: la regione
#                       e' 0x10000 ma le ROM caricate sono 0x6000 per meta')
#   road.bin     20480  le tre ROM della strada (controllo, bit 1, bit 2) grezze
#   scale.bin     4096  pp1_27.1l, la tabella dello zoom verticale degli sprite
#   proms.bin     4160  la regione "proms" di MAME (0x1040), byte per byte
#   wave.bin       256  pp1-5.3b, le forme d'onda del WSG Namco
#   engine.bin   16384  pp1_15.6a + pp1_16.5a, il suono del motore
#   voice.bin    32768  regione "52xx": pp2_11/12/13 (+ 8 KB vuoti, zoccolo vuoto)
#   mcu.bin       4096  51xx.bin, 52xx.bin, 53xx.bin, 54xx.bin in fila
#
# ⭐ La grafica si decodifica QUI, con la regola di gfx.cpp (bit b =
#   `byte[b/8] & (0x80 >> (b%8))`, il PRIMO piano e' il bit ALTO del pen) e i
#   layout del driver di oggi: `charlayout_2bpp`, `smallspritelayout`,
#   `bigspritelayout`.
#
# USO:  python romconv_polepos.py
#       python romconv_polepos.py --verifica   (non scrive: confronta byte per byte)
# ----------------------------------------------------------------------------
import zipfile, zlib

ZIP = "ROMS/polepos.zip"
OUT = "DA COPIARE SU SD/polepos"

# nome: (CRC32, dimensione) — da ROM_START( polepos ) del driver di oggi
ATTESI = {
    "pp3_9.6h":   (0xC0511173, 0x2000), "pp1_10b.5h": (0x7174BCB7, 0x1000),
    "pp3_1.8m":   (0x65C1C2C2, 0x2000), "pp3_2.8l":   (0xFAFB9049, 0x2000),
    "pp3_5.4m":   (0x46E5C99A, 0x2000), "pp3_6.4l":   (0xACC1EBC3, 0x2000),
    "pp3_28.1f":  (0x2E77187E, 0x1000), "pp1_29.1e":  (0x706E888A, 0x1000),
    "pp3_25.1n":  (0xB52C086B, 0x2000), "pp3_26.1m":  (0xD24A5707, 0x2000),
    "pp1_17.5n":  (0x2E134B46, 0x2000), "pp1_19.4n":  (0x43FF83E1, 0x2000),
    "pp1_21.3n":  (0x5F958EB4, 0x2000), "pp1_18.5m":  (0x6F9997D2, 0x2000),
    "pp1_20.4m":  (0xEC18075B, 0x2000), "pp1_22.3m":  (0x1D2F30B1, 0x2000),
    "pp1_30.3a":  (0xEE6B3315, 0x2000), "pp1_31.2a":  (0x6D1E7042, 0x2000),
    "pp1_32.1a":  (0x4E97F101, 0x1000), "pp1_27.1l":  (0xA61BFF15, 0x1000),
    "pp1-7.8l":   (0xF07FF2AD, 0x100),  "pp1-8.9l":   (0xADBDE7D7, 0x100),
    "pp1-9.10l":  (0xDDAC786A, 0x100),  "pp2-10.2h":  (0x1E8D0491, 0x100),
    "pp1-11.4d":  (0x0E4FE8A0, 0x100),  "pp1-15.9a":  (0x2D502464, 0x100),
    "pp1-16.10a": (0x027AA62C, 0x100),  "pp1-17.11a": (0x1F8D0DF3, 0x100),
    "pp1-12.3c":  (0x7AFC7CFC, 0x400),  "pp3-6.6m":   (0x63FB6057, 0x400),
    "pp1-13.8e":  (0x4330A51B, 0x20),   "pp1-14.9e":  (0x4330A51B, 0x20),
    "pp1-5.3b":   (0x8568DECC, 0x100),
    "pp1_15.6a":  (0xB5AD4D5F, 0x2000), "pp1_16.5a":  (0x8FDD2F6F, 0x2000),
    "pp2_11.2e":  (0x5B4CF05E, 0x2000), "pp2_12.2f":  (0x32B694C2, 0x2000),
    "pp2_13.1e":  (0x8842138A, 0x2000),
    "51xx.bin":   (0xC2F57EF8, 0x400),  "52xx.bin":   (0x3257D11E, 0x400),
    "53xx.bin":   (0xB326FECB, 0x400),  "54xx.bin":   (0xEE7357E0, 0x400),
}


def leggi_zip():
    z = zipfile.ZipFile(ZIP)
    per_crc = {}
    for n in z.namelist():
        d = z.read(n)
        per_crc[zlib.crc32(d) & 0xFFFFFFFF] = d
    roms = {}
    for nome, (crc, size) in ATTESI.items():
        if crc not in per_crc:
            _sys.exit("manca %s (CRC %08X) in %s: set sbagliato?" % (nome, crc, ZIP))
        d = per_crc[crc]
        if len(d) != size:
            _sys.exit("%s: dimensione %d invece di %d" % (nome, len(d), size))
        roms[nome] = d
    return roms


def bit(region, b):
    """readbit() di gfx.cpp: bit b della regione, MSB per primo."""
    return 1 if region[b >> 3] & (0x80 >> (b & 7)) else 0


def decodifica(region, n, w, h, planes, xoff, yoff, stride):
    """gfx_element::decode(): pen = somma dei piani, il PRIMO e' il bit alto.
    Ritorna n*w*h byte, un pen per byte, riga per riga."""
    out = bytearray(n * w * h)
    k = 0
    for c in range(n):
        base = c * stride
        for y in range(h):
            for x in range(w):
                pen = 0
                for p in planes:
                    pen = (pen << 1) | bit(region, base + p + yoff[y] + xoff[x])
                out[k] = pen
                k += 1
    return out


def interleave16(pari, dispari):
    """ROM_LOAD16_BYTE su CPU big endian: il file a offset 0 va ai byte PARI."""
    out = bytearray(len(pari) * 2)
    out[0::2] = pari
    out[1::2] = dispari
    return out


def costruisci():
    r = leggi_zip()
    f = {}
    f["main.bin"] = r["pp3_9.6h"] + r["pp1_10b.5h"]
    f["sub1.bin"] = bytes(interleave16(r["pp3_2.8l"], r["pp3_1.8m"]))
    f["sub2.bin"] = bytes(interleave16(r["pp3_6.4l"], r["pp3_5.4m"]))

    # charlayout_2bpp: 8x8, 2 piani {0,4}, x {0,1,2,3,64..67}, y 0..56 a passi di 8
    cx = [0, 1, 2, 3, 64, 65, 66, 67]
    cy = [i * 8 for i in range(8)]
    f["chars.bin"] = bytes(decodifica(r["pp3_28.1f"], 256, 8, 8, [0, 4], cx, cy, 128))
    f["tiles.bin"] = bytes(decodifica(r["pp1_29.1e"], 256, 8, 8, [0, 4], cx, cy, 128))

    # smallspritelayout: regione 0x4000, RGN_FRAC(1,2) -> meta' = 0x2000 byte
    sreg = r["pp3_25.1n"] + r["pp3_26.1m"]
    half = 0x2000 * 8
    sx = [0, 1, 2, 3, 8, 9, 10, 11, 16, 17, 18, 19, 24, 25, 26, 27]
    sy = [i * 32 for i in range(16)]
    f["spr.bin"] = bytes(decodifica(sreg, 128, 16, 16, [0, 4, half, half + 4], sx, sy, 16 * 32))

    # bigspritelayout: regione 0x10000 (ROM_REGION senza ERASE: il resto e' 0)
    breg = bytearray(0x10000)
    for nome, off in (("pp1_17.5n", 0x0000), ("pp1_19.4n", 0x2000), ("pp1_21.3n", 0x4000),
                      ("pp1_18.5m", 0x8000), ("pp1_20.4m", 0xA000), ("pp1_22.3m", 0xC000)):
        breg[off:off + 0x2000] = r[nome]
    half = 0x8000 * 8
    bx = [0, 1, 2, 3, 8, 9, 10, 11, 16, 17, 18, 19, 24, 25, 26, 27,
          32, 33, 34, 35, 40, 41, 42, 43, 48, 49, 50, 51, 56, 57, 58, 59]
    by = [i * 64 for i in range(32)]
    f["bigspr.bin"] = bytes(decodifica(bytes(breg), 128, 32, 32, [0, 4, half, half + 4], bx, by, 32 * 64))

    f["road.bin"] = r["pp1_30.3a"] + r["pp1_31.2a"] + r["pp1_32.1a"]
    f["scale.bin"] = r["pp1_27.1l"]

    pr = bytearray(0x1040)
    for nome, off in (("pp1-7.8l", 0x000), ("pp1-8.9l", 0x100), ("pp1-9.10l", 0x200),
                      ("pp2-10.2h", 0x300), ("pp1-11.4d", 0x400), ("pp1-15.9a", 0x500),
                      ("pp1-16.10a", 0x600), ("pp1-17.11a", 0x700), ("pp1-12.3c", 0x800),
                      ("pp3-6.6m", 0xC00), ("pp1-13.8e", 0x1000), ("pp1-14.9e", 0x1020)):
        pr[off:off + len(r[nome])] = r[nome]
    f["proms.bin"] = bytes(pr)

    f["wave.bin"] = r["pp1-5.3b"]
    f["engine.bin"] = r["pp1_15.6a"] + r["pp1_16.5a"]
    f["voice.bin"] = r["pp2_11.2e"] + r["pp2_12.2f"] + r["pp2_13.1e"] + bytes(0x2000)
    f["mcu.bin"] = r["51xx.bin"] + r["52xx.bin"] + r["53xx.bin"] + r["54xx.bin"]
    return f


def main():
    verifica = "--verifica" in _sys.argv
    f = costruisci()
    # prova che le due ROM dello Z8002 sono nell'ordine giusto: il vettore di
    # reset (FCW alla word 2, PC alla word 4) deve puntare dentro la ROM
    for n in ("sub1.bin", "sub2.bin"):
        d = f[n]
        fcw = (d[2] << 8) | d[3]
        pc = (d[4] << 8) | d[5]
        print("%s: FCW di reset %04X, PC di reset %04X" % (n, fcw, pc))
        if pc >= 0x4000:
            _sys.exit("%s: il PC di reset cade fuori dalla ROM: ordine dei byte sbagliato?" % n)
    tot = 0
    errori = 0
    for nome, dati in f.items():
        p = _os.path.join(OUT, nome)
        tot += len(dati)
        if verifica:
            if not _os.path.isfile(p):
                print("MANCA   %s" % p); errori += 1; continue
            old = open(p, "rb").read()
            if old != dati:
                print("DIVERSO %s" % p); errori += 1
            else:
                print("uguale  %s (%d)" % (nome, len(dati)))
        else:
            _os.makedirs(OUT, exist_ok=True)
            open(p, "wb").write(dati)
            print("scritto %s (%d byte)" % (p, len(dati)))
    print("totale %d byte in %d file" % (tot, len(f)))
    if verifica:
        print("VERIFICA: %s" % ("OK" if errori == 0 else "%d differenze" % errori))
        _sys.exit(1 if errori else 0)


if __name__ == "__main__":
    main()

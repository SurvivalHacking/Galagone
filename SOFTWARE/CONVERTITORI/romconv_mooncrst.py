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
# romconv_mooncrst.py — MOON CRESTA (Nichibutsu 1980) per CABINATONE, dati su SD.
#
# Set MAME **mooncrst** («Moon Cresta (Nichibutsu)», driver
# `src/mame/galaxian/galaxian.cpp`, riga `GAME( 1980, mooncrst, 0, mooncrst,
# mooncrst, galaxian_state, init_mooncrst, ROT90, "Nichibutsu", ... )`).
#
# Ingresso : ROMS/mooncrst.zip
# Uscita   : DA COPIARE SU SD/mooncrst/{rom.bin,tiles.bin,sprites.bin,cmap.bin}
#
# ⭐ E' `romconv_galaxian.py` (Galaxian chiuso al primo flash) con TRE differenze,
#    tutte lette nel driver di OGGI, non nel porting SPINNERINO:
#
# 1. **IL PROGRAMMA E' CIFRATO.** `init_mooncrst()` chiama
#    `decode_mooncrst(0x4000, ...)`, trascritta qui sotto riga per riga. Il
#    convertitore di SPINNERINO la faceva gia' (il suo header e' in chiaro), ma
#    la fonte e' il driver.
# 2. **LA GRAFICA E' DOPPIA**: regione "gfx1" di 0x2000 byte = **512 tile e
#    128 sprite** (Galaxian: 256 e 64). Ordine di caricamento del driver:
#    mcs_b@0000, mcs_d@0800, mcs_a@1000, mcs_c@1800. Il primo piano e' la prima
#    META' della regione (mcs_b+mcs_d), il secondo la seconda (mcs_a+mcs_c):
#    lo STESSO schema di Galaxian (1h.bin + 1k.bin), provato a zero pixel.
# 3. La tavolozza e' la stessa catena di Galaxian (PROM 32 voci, pesi del MAME
#    di oggi, RGB565 NATIVO senza byte-swap).
#
# USO:  python romconv_mooncrst.py
#       python romconv_mooncrst.py --verifica
#         non scrive niente: rigenera tutto in memoria e lo confronta **byte per
#         byte** con i file gia' in staging ([[feedback_python_converters]]).
# ----------------------------------------------------------------------------
import zipfile, struct

ZIP  = "ROMS/mooncrst.zip"
OUT  = "DA COPIARE SU SD/mooncrst"

# I CRC32 del set `mooncrst` come li dichiara il driver (ROM_START( mooncrst )).
ATTESI = {
    "mc1":        (0x7D954A7A, 2048),
    "mc2":        (0x44BB7CFA, 2048),
    "mc3":        (0x9C412104, 2048),
    "mc4":        (0x7E9B1AB5, 2048),
    "mc5.7r":     (0x16C759AF, 2048),
    "mc6.8d":     (0x69BCAFDB, 2048),
    "mc7.8e":     (0xB50DBC46, 2048),
    "mc8":        (0x18CA312B, 2048),
    "mcs_b":      (0xFB0F1F81, 2048),
    "mcs_d":      (0x13932A15, 2048),
    "mcs_a":      (0x631EBB5A, 2048),
    "mcs_c":      (0x24CFD145, 2048),
    "mmi6331.6l": (0x6A0C7D87,   32),
}

NUM_TILES   = 512
NUM_SPRITES = 128


# --- decode_mooncrst (galaxian.cpp), trascritta ------------------------------
def bitswap8(v, *bits):
    """bitswap<8>(v, b7..b0): il bit i dell'uscita e' il bit bits[7-i] dell'ingresso."""
    r = 0
    for i, b in enumerate(bits):
        r |= ((v >> b) & 1) << (7 - i)
    return r


def decode_mooncrst(rom):
    out = bytearray(len(rom))
    for offs, data in enumerate(rom):
        res = data
        if data & 0x02: res ^= 0x40
        if data & 0x20: res ^= 0x04
        if not (offs & 1):
            res = bitswap8(res, 7, 2, 5, 4, 3, 6, 1, 0)
        out[offs] = res
    return bytes(out)


# --- i pesi dei resistori, ricavati come li ricava MAME ----------------------
def compute_resistor_weights(minval, maxval, scaler, nets):
    """Trascrizione di `compute_resistor_weights` (src/emu/video/resnet.cpp).
    `nets` = lista di (resistenze, pulldown, pullup)."""
    w = []
    for (res, pd, pu) in nets:
        ww = []
        for n in range(len(res)):
            R0 = 1.0 / 1e12 if pd == 0 else 1.0 / pd
            R1 = 1.0 / 1e12 if pu == 0 else 1.0 / pu
            for j in range(len(res)):
                if j == n:
                    R1 += 1.0 / res[j]
                else:
                    R0 += 1.0 / res[j]
            R0, R1 = 1.0 / R0, 1.0 / R1
            Vout = (maxval - minval) * R0 / (R1 + R0) + minval
            ww.append(min(max(Vout, minval), maxval))
        w.append(ww)
    scale = (maxval / max(sum(x) for x in w)) if scaler < 0 else scaler
    return [[v * scale for v in net] for net in w]


RGB_MAXIMUM = 224                       # galaxian.h
_RES        = [1000, 470, 220]          # galaxian_v.cpp:galaxian_palette
_W = compute_resistor_weights(0, RGB_MAXIMUM, -1.0,
                              [(_RES, 470, 0),          # rosso  bit 0,1,2
                               (_RES, 470, 0),          # verde  bit 3,4,5
                               (_RES[1:], 470, 0)])     # blu    bit 6,7
RW, GW, BW = _W[0], _W[1], _W[2]


def prom_a_rgb565(prom):
    """32 voci: i tre componenti dai bit della PROM, poi RGB565 NATIVO."""
    fuori = []
    for i in range(32):
        b = prom[i]
        r = sum(RW[k] for k in range(3) if (b >> (0 + k)) & 1)
        g = sum(GW[k] for k in range(3) if (b >> (3 + k)) & 1)
        bl = sum(BW[k] for k in range(2) if (b >> (6 + k)) & 1)
        r, g, bl = int(round(r)), int(round(g)), int(round(bl))
        fuori.append(((r >> 3) << 11) | ((g >> 2) << 5) | (bl >> 3))
    return fuori


# --- tile 8x8 a 2 piani (identico a romconv_galaxian.py) ----------------------
def parse_chr_2(d0, d1):
    return [[(1 if d0[7 - x] & (0x80 >> y) else 0) + (2 if d1[7 - x] & (0x80 >> y) else 0)
             for x in range(8)] for y in range(8)]


def dump_chr(t):
    out = []
    for y in range(8):
        v = 0
        for x in range(8):
            v = (v >> 2) + (t[y][x] << 14)
        out.append(v)
    return out


def converti_tile(p0, p1):
    return [dump_chr(parse_chr_2(p0[t * 8:t * 8 + 8], p1[t * 8:t * 8 + 8]))
            for t in range(len(p0) // 8)]


# --- sprite 16x16 a 2 piani, nelle 4 combinazioni di specchiatura -----------
def parse_sprite(d0, d1):
    s = []
    for y in range(16):
        riga = []
        for x in range(16):
            ym = (y & 7) | ((x & 8) ^ 8)
            xm = (x & 7) | (y & 8)
            idx = (xm ^ 7) + ((ym & 8) << 1)
            msk = 0x80 >> (ym & 7)
            riga.append((1 if d0[idx] & msk else 0) + (2 if d1[idx] & msk else 0))
        s.append(riga)
    return s


def dump_sprite(s, flip_x, flip_y):
    out = []
    for y in (reversed(range(16)) if flip_y else range(16)):
        v = 0
        for x in range(16):
            if not flip_x:
                v = (v >> 2) + (s[y][x] << 30)
            else:
                v = (v << 2) + s[y][x]
        out.append(v)
    return out


def converti_sprite(p0, p1):
    base = [parse_sprite(p0[32 * s:32 * (s + 1)], p1[32 * s:32 * (s + 1)])
            for s in range(len(p0) // 32)]
    return [[dump_sprite(s, fx, fy) for s in base]
            for (fx, fy) in [(False, False), (False, True), (True, False), (True, True)]]


# --- costruzione dei quattro .bin -------------------------------------------
def costruisci():
    zf = zipfile.ZipFile(ZIP)
    dentro = {i.filename: i for i in zf.infolist()}
    dati = {}
    for nome, (crc, dim) in ATTESI.items():
        if nome not in dentro:
            _sys.exit("!! manca %s dentro %s" % (nome, ZIP))
        info = dentro[nome]
        if info.file_size != dim:
            _sys.exit("!! %s: %d byte invece di %d" % (nome, info.file_size, dim))
        if info.CRC != crc:
            _sys.exit("!! %s: CRC %08X invece di %08X -> NON e' il set mooncrst"
                      % (nome, info.CRC, crc))
        dati[nome] = zf.read(nome)
    print("  13 file su 13, dimensioni e CRC del set `mooncrst`: OK")

    # programma: 8 x 2 KB in fila = 16 KB, poi decifrato come init_mooncrst()
    cifrato = b"".join(dati[n] for n in ("mc1", "mc2", "mc3", "mc4",
                                         "mc5.7r", "mc6.8d", "mc7.8e", "mc8"))
    assert len(cifrato) == 0x4000
    prog = decode_mooncrst(cifrato)

    # regione gfx1 nell'ordine del driver; i due piani sono le due META'
    gfx = b"".join(dati[n] for n in ("mcs_b", "mcs_d", "mcs_a", "mcs_c"))
    p0, p1 = gfx[:0x1000], gfx[0x1000:]

    tiles = converti_tile(p0, p1)
    sprs  = converti_sprite(p0, p1)
    cmap  = prom_a_rgb565(dati["mmi6331.6l"])

    bin_tiles = b"".join(struct.pack("<H", v) for t in tiles for v in t)
    bin_sprs  = b"".join(struct.pack("<I", v) for o in sprs for s in o for v in s)
    bin_cmap  = b"".join(struct.pack("<H", c) for c in cmap)

    assert len(tiles) == NUM_TILES,     len(tiles)
    assert len(sprs[0]) == NUM_SPRITES, len(sprs[0])
    return {
        "rom.bin":     prog,
        "tiles.bin":   bin_tiles,
        "sprites.bin": bin_sprs,
        "cmap.bin":    bin_cmap,
    }


def main():
    verifica = "--verifica" in _sys.argv
    if not _os.path.isfile(ZIP):
        _sys.exit("manca la zip: %s" % ZIP)

    print("[romconv_mooncrst] %s" % ZIP)
    print("  pesi dei resistori dal driver di OGGI: R/G %s  B %s"
          % ([int(round(v)) for v in RW], [int(round(v)) for v in BW]))
    file = costruisci()

    if verifica:
        diversi = 0
        for nome, dato in file.items():
            p = _os.path.join(OUT, nome)
            if not _os.path.isfile(p):
                print("  %-12s MANCA in staging" % nome); diversi += 1; continue
            vecchio = open(p, "rb").read()
            if vecchio == dato:
                print("  %-12s identico (%d byte)" % (nome, len(dato)))
            else:
                n = sum(1 for a, b in zip(vecchio, dato) if a != b)
                print("  %-12s DIVERSO: %d byte differenti, %d contro %d di lunghezza"
                      % (nome, n, len(vecchio), len(dato)))
                diversi += 1
        print("OK" if diversi == 0 else "!! %d file non combaciano" % diversi)
        _sys.exit(0 if diversi == 0 else 1)

    _os.makedirs(OUT, exist_ok=True)
    tot = 0
    for nome, dato in file.items():
        open(_os.path.join(OUT, nome), "wb").write(dato)
        print("  scritto %-12s %6d byte" % (nome, len(dato)))
        tot += len(dato)
    print("  TOTALE sulla SD: %d byte in %s/" % (tot, OUT))
    print("Fatto.")


if __name__ == "__main__":
    main()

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
# romconv_ladybug.py — LADY BUG (Universal 1981) per CABINATONE, dati su microSD.
#
# Set MAME **ladybug** (driver `src/mame/universal/ladybug.cpp`, riga
# `GAME( 1981, ladybug, 0, ladybug, ladybug, ladybug_state, empty_init, ROT270,
# "Universal", "Lady Bug", MACHINE_SUPPORTS_SAVE )`). I 13 CRC qui sotto sono
# quelli di `ROM_START( ladybug )`, controllati file per file
# ([[feedback_set_rom_sbagliato_e_alias]]).
#
# Ingresso : ROMS/ladybug.zip
# Uscita   : DA COPIARE SU SD/ladybug/
#   rom.bin    24576  programma Z80 0000-5FFF (l1 .. l6)
#   chr.bin     8192  512 caratteri 8x8 a 2 bit: una uint16 per riga,
#                     pixel x nei bit 2x..2x+1 (x=0 = bit bassi)
#   s16.bin     8192  128 sprite 16x16 a 2 bit: una uint32 per riga
#   s8.bin      8192  512 sprite 8x8 a 2 bit (la stessa regione vista a 8x8)
#   pal.bin      192  96 colori RGB565 NATIVI: 0..31 i caratteri (colore*4+pen),
#                     32..95 gli sprite (idem, 16 colori da 4)
#
# ⭐ Tutto trascritto dal driver di OGGI, NON dal porting SPINNERINO:
#   - TAVOLOZZA: `ladybug_state::ladybug_palette()` con
#     `compute_resistor_weights(0, 255, -1.0, 2, {470, 220}, ..., 470, 0)`
#     (src/emu/video/resnet.cpp, trascritta qui sotto) e i bit INVERTITI della
#     PROM (sono pilotati da invertitori). Poi le due tabelle: caratteri
#     `((i << 3) & 0x18) | ((i >> 2) & 0x07)`, sprite `bitswap<4>(..., 0,1,2,3)`
#     sui due nibble della PROM `10-1.f4`.
#   - GRAFICA: `charlayout` (piani SEPARATI, `{ 0, 512*8*8 }`, x da 7 a 0),
#     `spritelayout` e `spritelayout2` (piani ACCOPPIATI, `{ 1, 0 }`), decodificati
#     con la regola di gfx.cpp: il bit b e' `byte[b/8] & (0x80 >> (b%8))` e il
#     PRIMO piano elencato e' il bit PIU' ALTO del pen.
#   ⛔ SPINNERINO scartava gli sprite 8x8 («Only 16x16 sprites supported»):
#     qui ci sono tutti e due i formati, come nel driver.
#
# USO:  python romconv_ladybug.py
#       python romconv_ladybug.py --verifica   (non scrive: confronta byte per byte)
# ----------------------------------------------------------------------------
import zipfile, struct

ZIP = "ROMS/ladybug.zip"
OUT = "DA COPIARE SU SD/ladybug"

ATTESI = {
    "l1.c4": (0xD09E0ADB, 0x1000), "l2.d4": (0x88BC4A0A, 0x1000),
    "l3.e4": (0x53E9EFCE, 0x1000), "l4.h4": (0xFFC424D7, 0x1000),
    "l5.j4": (0xAD6AF809, 0x1000), "l6.k4": (0xCF1ACCA4, 0x1000),
    "l9.f7": (0x77B1DA1E, 0x1000), "l0.h7": (0xAA82E00B, 0x1000),
    "l8.l7": (0x8B99910B, 0x1000), "l7.m7": (0x86A5B448, 0x1000),
    "10-2.k1": (0xDF091E52, 0x20), "10-1.f4": (0x40640D8F, 0x20),
    "10-3.c4": (0x27FA3A50, 0x20),
}


def bit(region, b):
    """readbit() di gfx.cpp: bit b della regione, MSB per primo."""
    return 1 if region[b >> 3] & (0x80 >> (b & 7)) else 0


def decodifica(region, n, w, h, planes, xoff, yoff, stride):
    """gfx_element::decode(): pen = somma dei piani, il PRIMO e' il bit alto."""
    out = []
    for c in range(n):
        base = c * stride
        tile = []
        for y in range(h):
            riga = []
            for x in range(w):
                pen = 0
                for p in planes:
                    pen = (pen << 1) | bit(region, base + p + yoff[y] + xoff[x])
                riga.append(pen)
            tile.append(riga)
        out.append(tile)
    return out


# --- resnet.cpp: compute_resistor_weights, trascritta ------------------------
def compute_resistor_weights(minval, maxval, scaler, nets):
    """nets = [(resistenze, pulldown, pullup), ...] -> una lista di pesi per rete."""
    w = []
    for res, pd, pu in nets:
        ww = []
        for n in range(len(res)):
            R0 = 1.0 / 1e12 if pd == 0 else 1.0 / pd
            R1 = 1.0 / 1e12 if pu == 0 else 1.0 / pu
            for j in range(len(res)):
                if j == n:
                    if res[j] != 0.0:
                        R1 += 1.0 / res[j]
                else:
                    if res[j] != 0.0:
                        R0 += 1.0 / res[j]
            R0 = 1.0 / R0
            R1 = 1.0 / R1
            vout = (maxval - minval) * R0 / (R1 + R0) + minval
            ww.append(min(max(vout, float(minval)), float(maxval)))
        w.append(ww)
    max_out = [sum(ww) for ww in w]
    j = max(range(len(w)), key=lambda i: max_out[i])
    scale = float(maxval) / max_out[j] if scaler < 0.0 else scaler
    return [[x * scale for x in ww] for ww in w]


def combine_weights(tab, *bits):
    """resnet.h: T(somma + 0.5), cioe' troncamento dopo +0,5."""
    return int(sum(t * b for t, b in zip(tab, bits)) + 0.5)


def rgb565(r, g, b):
    return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)


def bitswap4_0123(v):
    """bitswap<4>(v, 0,1,2,3): il bit 0 va in cima -> i 4 bit si ROVESCIANO."""
    return ((v & 1) << 3) | ((v & 2) << 1) | ((v & 4) >> 1) | ((v & 8) >> 3)


def tavolozza(prom_pal, prom_spr):
    """ladybug_state::ladybug_palette(), trascritta."""
    rw, gw, bw = compute_resistor_weights(0, 255, -1.0, [
        ([470, 220], 470, 0), ([470, 220], 470, 0), ([470, 220], 470, 0)])
    col = []
    for i in range(0x20):
        v = (~prom_pal[i]) & 0xFF
        r = combine_weights(rw, (v >> 0) & 1, (v >> 5) & 1)
        g = combine_weights(gw, (v >> 2) & 1, (v >> 6) & 1)
        b = combine_weights(bw, (v >> 4) & 1, (v >> 7) & 1)
        col.append(rgb565(r, g, b))
    pal = []
    for i in range(0x20):                                   # caratteri
        pal.append(col[((i << 3) & 0x18) | ((i >> 2) & 0x07)])
    spr = [0] * 0x40
    for i in range(0x20):                                   # sprite
        spr[i]        = col[bitswap4_0123(prom_spr[i] & 0x0F)]
        spr[i + 0x20] = col[bitswap4_0123((prom_spr[i] >> 4) & 0x0F)]
    return pal + spr


def impacchetta2(riga):
    v = 0
    for x, pen in enumerate(riga):
        v |= (pen & 3) << (2 * x)
    return v


def costruisci():
    zf = zipfile.ZipFile(ZIP)
    dentro = {i.filename: i for i in zf.infolist()}
    d = {}
    for nome, (crc, dim) in ATTESI.items():
        if nome not in dentro:
            _sys.exit("!! manca %s dentro %s" % (nome, ZIP))
        info = dentro[nome]
        if info.file_size != dim:
            _sys.exit("!! %s: %d byte invece di %d" % (nome, info.file_size, dim))
        if info.CRC != crc:
            _sys.exit("!! %s: CRC %08X invece di %08X -> NON e' il set ladybug"
                      % (nome, info.CRC, crc))
        d[nome] = zf.read(nome)
    print("  %d file su %d, dimensioni e CRC del set `ladybug`: OK" % (len(d), len(ATTESI)))

    rom = b"".join(d[n] for n in ("l1.c4", "l2.d4", "l3.e4", "l4.h4", "l5.j4", "l6.k4"))
    gfx1 = d["l9.f7"] + d["l0.h7"]
    gfx2 = d["l8.l7"] + d["l7.m7"]

    # charlayout: 512 caratteri, piani { 0, 512*8*8 }, x { 7..0 }, y passo 8
    chars = decodifica(gfx1, 512, 8, 8, [0, 512 * 8 * 8], list(range(7, -1, -1)),
                       [y * 8 for y in range(8)], 8 * 8)
    # spritelayout: 128 sprite 16x16, piani { 1, 0 }
    s16 = decodifica(gfx2, 128, 16, 16, [1, 0],
                     [0, 2, 4, 6, 8, 10, 12, 14,
                      8 * 16 + 0, 8 * 16 + 2, 8 * 16 + 4, 8 * 16 + 6,
                      8 * 16 + 8, 8 * 16 + 10, 8 * 16 + 12, 8 * 16 + 14],
                     [23 * 16, 22 * 16, 21 * 16, 20 * 16, 19 * 16, 18 * 16, 17 * 16, 16 * 16,
                      7 * 16, 6 * 16, 5 * 16, 4 * 16, 3 * 16, 2 * 16, 1 * 16, 0 * 16],
                     64 * 8)
    # spritelayout2: 512 sprite 8x8, piani { 1, 0 }
    s8 = decodifica(gfx2, 512, 8, 8, [1, 0], [0, 2, 4, 6, 8, 10, 12, 14],
                    [7 * 16, 6 * 16, 5 * 16, 4 * 16, 3 * 16, 2 * 16, 1 * 16, 0 * 16],
                    16 * 8)
    assert len(rom) == 0x6000

    pal = tavolozza(d["10-2.k1"], d["10-1.f4"])
    return {
        "rom.bin": rom,
        "chr.bin": b"".join(struct.pack("<H", impacchetta2(r)) for t in chars for r in t),
        "s16.bin": b"".join(struct.pack("<I", impacchetta2(r)) for t in s16 for r in t),
        "s8.bin":  b"".join(struct.pack("<H", impacchetta2(r)) for t in s8 for r in t),
        "pal.bin": b"".join(struct.pack("<H", c) for c in pal),
    }


def main():
    verifica = "--verifica" in _sys.argv
    if not _os.path.isfile(ZIP):
        _sys.exit("manca la zip: %s" % ZIP)
    print("[romconv_ladybug] %s" % ZIP)
    file = costruisci()

    if verifica:
        diversi = 0
        for nome, dato in file.items():
            p = _os.path.join(OUT, nome)
            if not _os.path.isfile(p):
                print("  %-8s MANCA in staging" % nome); diversi += 1; continue
            vecchio = open(p, "rb").read()
            if vecchio == dato:
                print("  %-8s identico (%d byte)" % (nome, len(dato)))
            else:
                print("  %-8s DIVERSO" % nome); diversi += 1
        print("OK" if diversi == 0 else "!! %d file non combaciano" % diversi)
        _sys.exit(0 if diversi == 0 else 1)

    _os.makedirs(OUT, exist_ok=True)
    tot = 0
    for nome, dato in file.items():
        open(_os.path.join(OUT, nome), "wb").write(dato)
        print("  scritto %-8s %6d byte" % (nome, len(dato)))
        tot += len(dato)
    print("  TOTALE sulla SD: %d byte in %s/" % (tot, OUT))
    print("Fatto.")


if __name__ == "__main__":
    main()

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
# romconv_galaxian.py — GALAXIAN (Namco 1979) per CABINATONE, dati su microSD.
#
# Set MAME **galaxian** («Galaxian (Namco set 1)», driver
# `src/mame/galaxian/galaxian.cpp`, riga `GAME( 1979, galaxian, 0, galaxian,
# galaxian, galaxian_state, init_galaxian, ROT90, "Namco", ... )`).
# I file stanno nella zip col nome del set genitore `galmidw`.
#
# Ingresso : ROMS/galaxian.zip
# Uscita   : DA COPIARE SU SD/galaxian/{rom.bin,tiles.bin,sprites.bin,cmap.bin}
#
# ⛔⛔⛔ DUE DIFFERENZE DAL CONVERTITORE DI SPINNERINO, e sono entrambe difetti
# suoi, non scelte di gusto:
#
# 1. **I PESI DELLA TAVOLOZZA.** Quello usa `0x21/0x47/0x97` (rosso e verde) e
#    `0x4F/0xA8` (blu), cioe' 33/71/151 e 79/168: sono i valori di un MAME
#    VECCHIO. Il driver di OGGI (`galaxian_v.cpp:galaxian_palette`) calcola i
#    pesi con `compute_resistor_weights(0, RGB_MAXIMUM=224, -1.0, 3,
#    {1000,470,220}, ..., pulldown 470)`, che da' **29/62/133** e **69/148**
#    (ricalcolati qui sotto con la formula di `src/emu/video/resnet.cpp`).
#    ⭐ Conferma indipendente: sono gli stessi numeri con cui FROGGER — stesso
#    hardware, stessa PROM a 32 voci — e' stato chiuso a zero pixel su questa
#    console ([[feedback_mame_driver_source]]).
#    👉 Ogni pixel ACCESO sarebbe stato diverso, e di poco: il difetto che
#    [[feedback_set_rom_sbagliato_e_alias]] chiama «quasi giusto».
#
# 2. **NIENTE BYTE-SWAP.** Su SPINNERINO la RGB565 va scambiata di byte perche'
#    il pannello e' SPI; qui il pannello e' **DSI** e vuole i valori nativi
#    ([[cabinatone_splash]]). E' la prima delle tre trappole di ogni porting
#    nuovo su questa console.
#
# USO:  python romconv_galaxian.py
#       python romconv_galaxian.py --verifica
#         non scrive niente: rigenera tutto in memoria e lo confronta **byte per
#         byte** con i file gia' in staging ([[feedback_python_converters]]).
# ----------------------------------------------------------------------------
import zipfile, struct

ZIP  = "ROMS/galaxian.zip"
OUT  = "DA COPIARE SU SD/galaxian"

# I CRC32 del set `galaxian`/`galmidw` come li dichiara il driver. Servono a
# non scoprire dopo un flash che la zip era di un ALTRO set o di un bootleg
# ([[feedback_set_rom_sbagliato_e_alias]]: un header «quasi giusto» e' il set).
ATTESI = {
    "galmidw.u": (0x745E2D61, 2048),
    "galmidw.v": (0x9C999A40, 2048),
    "galmidw.w": (0xB5894925, 2048),
    "galmidw.y": (0x6B3CA10B, 2048),
    "7l":        (0x1B933207, 2048),
    "1h.bin":    (0x39FB43A4, 2048),
    "1k.bin":    (0x7E3F56A2, 2048),
    "6l.bpr":    (0xC3AC9467,   32),
}

NUM_TILES   = 256
NUM_SPRITES = 64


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


RGB_MAXIMUM = 224                       # galaxian.h:229
_RES        = [1000, 470, 220]          # galaxian_v.cpp:241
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


# --- tile 8x8 a 2 piani (la decodifica di galagino, che gira) ----------------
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
            _sys.exit("!! %s: CRC %08X invece di %08X -> NON e' il set galaxian"
                      % (nome, info.CRC, crc))
        dati[nome] = zf.read(nome)
    print("  8 file su 8, dimensioni e CRC del set `galaxian`: OK")

    # programma: 5 x 2 KB in fila, riempito a 16 KB con 0xFF come fa il porting
    prog = b"".join(dati[n] for n in ("galmidw.u", "galmidw.v", "galmidw.w",
                                      "galmidw.y", "7l"))
    prog += b"\xFF" * (0x4000 - len(prog))

    tiles = converti_tile(dati["1h.bin"], dati["1k.bin"])
    sprs  = converti_sprite(dati["1h.bin"], dati["1k.bin"])
    cmap  = prom_a_rgb565(dati["6l.bpr"])

    bin_tiles = b"".join(struct.pack("<H", v) for t in tiles for v in t)
    bin_sprs  = b"".join(struct.pack("<I", v) for o in sprs for s in o for v in s)
    bin_cmap  = b"".join(struct.pack("<H", c) for c in cmap)

    assert len(tiles) == NUM_TILES,   len(tiles)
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

    print("[romconv_galaxian] %s" % ZIP)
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

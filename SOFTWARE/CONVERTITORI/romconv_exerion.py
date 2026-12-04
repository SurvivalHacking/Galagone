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
# romconv_exerion.py — EXERION (Jaleco 1983) per CABINATONE, dati su microSD.
#
# Set MAME **exerion** (il padre), driver `src/mame/jaleco/exerion.cpp`:
#   GAME( 1983, exerion, 0, exerion, exerion, exerion_state, init_exerion,
#         ROT90, "Jaleco", "Exerion", MACHINE_SUPPORTS_SAVE )
# Gioco MAI portato prima in nessun progetto: tutto viene dal driver di OGGI
# ([[feedback_mame_driver_source]]), niente da copiare da un porting vicino.
#
# Ingresso : ROMS/exerion.zip
# Uscita   : DA COPIARE SU SD/exerion/
#   main.bin     24576  programma del Z80 principale (exerion.07/.08/.09)
#   sub.bin       8192  programma del Z80 dello SFONDO (exerion.05)
#   chars.bin     8192  512 caratteri 8x8 x 2 bit, una uint16 LE per riga
#                       (pixel x nei bit 2x..2x+1), GIA' decodificati
#   sprites.bin  16384  256 sprite 16x16 x 2 bit, una uint32 LE per riga
#   bg.bin       32768  i 4 piani dello sfondo GREZZI, nell'ordine della
#                       regione `bgdata` (03, 04, 01, 02): il firmware li legge
#                       pixel per pixel come `video_start()` di MAME
#   pal.bin       2048  0x300 pen RGB565 NATIVE (niente byte-swap: il pannello
#                       e' DSI) + 256 flag «sprite trasparente» (pen 256..511)
#                       + i 256 byte della PROM del mixer (exerion.k4)
#
# Le due trasformazioni che non si indovinano, trascritte riga per riga:
#  1. `init_exerion()`: gli INDIRIZZI dei caratteri e degli sprite sono
#     rimescolati sulle ROM («n8-n7 n6 n5 n4-v2 v1 v0 n3-n2 n1 n0 h2» ...).
#  2. `gfx_layout` + `readbit()` di MAME: i bit si leggono **MSB-first**, e il
#     piano 0 (offset 0) e' il bit ALTO del pen ([[brubber_cabinatone_port]]).
# La tavolozza e' `exerion_state::palette()`: 32 colori dalla PROM e1 coi pesi
# di `compute_resistor_weights(0, 255, -1.0, {1000,470,220} / {470,220})`, poi
# le tre tabelle di pen (i8 caratteri, h10 sprite, i3 sfondo).
#
# USO:  python romconv_exerion.py
#       python romconv_exerion.py --verifica
#         non scrive niente: rigenera tutto in memoria e lo confronta **byte per
#         byte** con i file gia' in staging ([[feedback_python_converters]]).
# ----------------------------------------------------------------------------
import zipfile, struct

ZIP  = "ROMS/exerion.zip"
OUT  = "DA COPIARE SU SD/exerion"

# I CRC32 del set `exerion` come li dichiara il driver: una zip di un ALTRO set
# (exeriont, exerionb, irion...) si ferma qui, prima di un flash
# ([[feedback_set_rom_sbagliato_e_alias]]).
ATTESI = {
    "exerion.07":  (0x4C78D57D, 0x2000),
    "exerion.08":  (0xDCADC1DF, 0x2000),
    "exerion.09":  (0x34CC4D14, 0x2000),
    "exerion.05":  (0x32F6BFF5, 0x2000),
    "exerion.06":  (0x435A85A4, 0x2000),
    "exerion.11":  (0xF0633A09, 0x2000),
    "exerion.10":  (0x80312DE0, 0x2000),
    "exerion.03":  (0x790595B8, 0x2000),
    "exerion.04":  (0xD7ABD0B9, 0x2000),
    "exerion.01":  (0x5BB755CB, 0x2000),
    "exerion.02":  (0xA7ECBB70, 0x2000),
    "exerion.e1":  (0x2BEFCC20, 0x0020),
    "exerion.i8":  (0x31DB0E08, 0x0100),
    "exerion.h10": (0x63B4C555, 0x0100),
    "exerion.i3":  (0xFE72AB79, 0x0100),
    "exerion.k4":  (0xFFC2BA43, 0x0100),
}


# --- i pesi dei resistori, ricavati come li ricava MAME ----------------------
def compute_resistor_weights(minval, maxval, scaler, nets):
    """Trascrizione di `compute_resistor_weights` (src/emu/video/resnet.cpp),
    la stessa di romconv_galaxian.py. `nets` = lista di (resistenze, pd, pu)."""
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


# exerion.cpp: `compute_resistor_weights(0, 255, -1.0, 3, {1000,470,220},
# rweights, 0, 0, 3, ..., gweights, 0, 0, 2, {470,220}, bweights, 0, 0)`
_W = compute_resistor_weights(0, 255, -1.0,
                              [([1000, 470, 220], 0, 0),     # rosso  bit 0,1,2
                               ([1000, 470, 220], 0, 0),     # verde  bit 3,4,5
                               ([470, 220], 0, 0)])          # blu    bit 6,7
RW, GW, BW = _W[0], _W[1], _W[2]


def combine(w, bits):
    # `combine_weights` di resnet.h: somma dei pesi dei bit accesi + 0,5, troncata
    return int(sum(w[k] for k in range(len(w)) if bits[k]) + 0.5)


def colori_32(prom_e1):
    """Le 32 voci INDIRETTE della tavolozza, come terne (r, g, b) 0..255."""
    fuori = []
    for i in range(32):
        b = prom_e1[i]
        r = combine(RW, [(b >> 0) & 1, (b >> 1) & 1, (b >> 2) & 1])
        g = combine(GW, [(b >> 3) & 1, (b >> 4) & 1, (b >> 5) & 1])
        bl = combine(BW, [(b >> 6) & 1, (b >> 7) & 1])
        fuori.append((r, g, bl))
    return fuori


def rgb565(c):
    r, g, b = c
    return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)


def tavolozza(proms):
    """`exerion_state::palette()`: 0x300 pen -> voce indiretta -> colore.
    `proms` e' la regione «proms» di MAME: e1 (0x20) + i8 + h10 + i3."""
    ind = colori_32(proms[0x00:0x20])
    lut = proms[0x20:]                      # «color_prom += 0x20»
    pen_ind = []
    # caratteri e sprite: 0x200 pen
    for i in range(0x200):
        pen_ind.append(0x10 | (lut[(i & 0x1C0) | ((i & 3) << 4) | ((i >> 2) & 0x0F)] & 0x0F))
    # sfondo: 0x100 pen («this is not the full story... four layers mixed»)
    for i in range(0x200, 0x300):
        pen_ind.append(lut[i] & 0x0F)
    return ind, pen_ind


# --- init_exerion(): gli indirizzi rimescolati, riga per riga ----------------
def riordina_caratteri(src):
    dst = bytearray(len(src))
    for old in range(len(src)):
        new = ((old     ) & 0x1F00) | \
              ((old << 3) & 0x00F0) | \
              ((old >> 4) & 0x000E) | \
              ((old     ) & 0x0001)
        dst[new] = src[old]
    return bytes(dst)


def riordina_sprite(src):
    dst = bytearray(len(src))
    for old in range(len(src)):
        new = ((old << 1) & 0x3C00) | \
              ((old >> 4) & 0x0200) | \
              ((old << 4) & 0x01C0) | \
              ((old >> 3) & 0x003C) | \
              ((old     ) & 0xC003)
        dst[new] = src[old]
    return bytes(dst)


# --- gfx_layout di MAME --------------------------------------------------------
def readbit(data, bit):
    # src/emu/drawgfx.h: readbit = (src[bitnum / 8] << (bitnum % 8)) & 0x80
    return (data[bit >> 3] >> (7 - (bit & 7))) & 1


def decodifica(data, w, h, planes, xoffs, yoffs, charinc, n):
    """Ogni elemento -> h righe di w pen (0..3). Piano 0 = bit ALTO."""
    fuori = []
    for c in range(n):
        base = c * charinc
        el = []
        for y in range(h):
            riga = []
            for x in range(w):
                v = 0
                for p, po in enumerate(planes):
                    if readbit(data, base + po + yoffs[y] + xoffs[x]):
                        v |= 1 << (len(planes) - 1 - p)
                riga.append(v)
            el.append(riga)
        fuori.append(el)
    return fuori


CHAR_X = [3, 2, 1, 0, 8 + 3, 8 + 2, 8 + 1, 8 + 0]
CHAR_Y = [16 * i for i in range(8)]
SPR_X  = [3, 2, 1, 0, 8 + 3, 8 + 2, 8 + 1, 8 + 0,
          16 + 3, 16 + 2, 16 + 1, 16 + 0, 24 + 3, 24 + 2, 24 + 1, 24 + 0]
SPR_Y  = [32 * i for i in range(16)]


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
            _sys.exit("!! %s: CRC %08X invece di %08X -> NON e' il set exerion"
                      % (nome, info.CRC, crc))
        dati[nome] = zf.read(nome)
    print("  %d file su %d, dimensioni e CRC del set `exerion`: OK"
          % (len(dati), len(ATTESI)))

    main = dati["exerion.07"] + dati["exerion.08"] + dati["exerion.09"]
    sub  = dati["exerion.05"]

    chars_raw = riordina_caratteri(dati["exerion.06"])
    spr_raw   = riordina_sprite(dati["exerion.11"] + dati["exerion.10"])
    chars = decodifica(chars_raw, 8, 8, [0, 4], CHAR_X, CHAR_Y, 16 * 8, 512)
    sprs  = decodifica(spr_raw, 16, 16, [0, 4], SPR_X, SPR_Y, 64 * 8, 256)

    bin_chars = b"".join(struct.pack("<H", sum(p << (2 * x) for x, p in enumerate(r)))
                         for c in chars for r in c)
    bin_sprs  = b"".join(struct.pack("<I", sum(p << (2 * x) for x, p in enumerate(r)))
                         for s in sprs for r in s)

    # regione bgdata: exerion.03 a 0, .04 a 0x2000, .01 a 0x4000, .02 a 0x6000
    bg = dati["exerion.03"] + dati["exerion.04"] + dati["exerion.01"] + dati["exerion.02"]

    proms = dati["exerion.e1"] + dati["exerion.i8"] + dati["exerion.h10"] + dati["exerion.i3"]
    ind, pen_ind = tavolozza(proms)
    pal = b"".join(struct.pack("<H", rgb565(ind[p])) for p in pen_ind)
    # sprite: `transpen_mask(gfx, color, 0x10)` -> trasparente il pen la cui
    # voce indiretta vale 0x10
    trasp = bytes(1 if pen_ind[0x100 + i] == 0x10 else 0 for i in range(0x100))
    pal += trasp + dati["exerion.k4"]

    assert len(main) == 0x6000 and len(sub) == 0x2000
    assert len(bin_chars) == 8192 and len(bin_sprs) == 16384
    assert len(bg) == 0x8000 and len(pal) == 2048
    return {
        "main.bin":    main,
        "sub.bin":     sub,
        "chars.bin":   bin_chars,
        "sprites.bin": bin_sprs,
        "bg.bin":      bg,
        "pal.bin":     pal,
    }, ind


def main():
    verifica = "--verifica" in _sys.argv
    if not _os.path.isfile(ZIP):
        _sys.exit("manca la zip: %s" % ZIP)

    print("[romconv_exerion] %s" % ZIP)
    print("  pesi dei resistori dal driver di OGGI: R/G %s  B %s"
          % ([round(v, 2) for v in RW], [round(v, 2) for v in BW]))
    file, ind = costruisci()
    print("  32 colori indiretti: %s" % " ".join("%02X%02X%02X" % c for c in ind))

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

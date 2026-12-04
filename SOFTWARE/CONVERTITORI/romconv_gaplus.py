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
# romconv_gaplus.py — GAPLUS (Namco 1984) per CABINATONE, dati su microSD.
#
# Set MAME **gaplus** (driver `src/mame/namco/gaplus.cpp`, riga
# `GAME( 1984, gaplus, 0, gapluso, gapluso, gapluso_state, driver_init, ROT90,
# "Namco", "Gaplus (GP2 rev. B)", ...)`). I 19 CRC qui sotto sono quelli di
# `ROM_START( gaplus )`, controllati file per file
# ([[feedback_set_rom_sbagliato_e_alias]]).
# ⚠️ Il porting di partenza (Galagino 48 giochi di Claudio) usava un set IBRIDO
#    col programma di `galaga3` (gp3-*): qui c'e' il set PADRE, quello che
#    combacia con lo screenshot di riferimento di MAME. La mappa di memoria e i
#    chip I/O sono gli stessi (56XX a $6800, 58XX a $6810 in tutt'e due).
#
# Ingresso : ROMS/gaplus.zip  +  ROMS/gaplus_samples.zip (bang.wav, il campione
#            dell'esplosione: MAME lo carica dal set di samples «gaplus», non
#            sta nelle ROM)
# Uscita   : DA COPIARE SU SD/gaplus/
#   main.bin    24576  programma 6809 principale  $A000-$FFFF
#   sub.bin     24576  programma 6809 secondario  $A000-$FFFF
#   sub2.bin     8192  programma 6809 del suono   $E000-$FFFF
#   tiles.bin    8192  512 caratteri 8x8 a 2 bit GIA' RUOTATI nel verso del
#                      quadro verticale: una uint16 per riga, pixel x nei bit
#                      2x..2x+1 (x=0 = bit bassi)
#   sprites.bin 49152  384 sprite 16x16 a 3 bit, ruotati, NON specchiati: per
#                      riga due uint32, un nibble per pixel (x=0 = nibble basso)
#   cmap.bin     1668  tavolozze RGB565 NATIVE:
#                        [0]     64 x 4  colori dei caratteri       (512 B)
#                        [512]   64 x 8  colori degli sprite       (1024 B)
#                        [1536]  64      maschera trasparenze caratteri
#                        [1600]  64      maschera trasparenze sprite
#                        [1664]  colore del fondo (pen 0) + 2 byte a zero
#   wave.bin      256  8 forme d'onda x 32 campioni (nibble - 8), con segno
#   stars.bin    2002  numero di stelle (uint16) + 250 x {x,y,colore uint16,
#                      insieme uint8, 0}: le coordinate sono quelle di MAME
#   bang.bin    ~63 K  esplosione, int16 a 24 kHz (ricampionata da 44,1 kHz)
#
# ⭐ Tutto trascritto dal driver di OGGI (gaplus_v.cpp, gaplus.cpp):
#   - TAVOLOZZA: `gaplus_palette()` -> pesi 0x0e/0x1f/0x43/0x8f sui 4 bit;
#     caratteri = 0xF0 + lut, sprite = lut basso (6p) | lut alto (6n) << 4.
#   - TRASPARENZE: caratteri con `configure_groups(gfx(0), 0xff)`, sprite con
#     `transpen_mask(..., 0xff)` -> trasparente il pen il cui colore indiretto
#     e' 0xFF. Si scrive una MASCHERA, non un colore «marcatore» (il porting di
#     partenza sostituiva il nero vero con un quasi-nero per poterlo usare).
#   - FONDO: `bitmap.fill(0)` = pen 0 = colore indiretto 0xF0 + lut[0].
#   - GRAFICA: `driver_init()` (nibble alti dei caratteri, sprite di gp2-9
#     spostati di 4 bit), `charlayout` e `spritelayout` con la regola di gfx.cpp:
#     il bit b e' `byte[b/8] & (0x80 >> (b%8))` e il PRIMO piano e' il bit ALTO.
#   - STELLE: `starfield_init()` con lo stesso LFSR e la stessa risoluzione
#     288x224; il colore e' il pen 0x210..0x257 risolto nella tavolozza.
#
# USO:  python romconv_gaplus.py
#       python romconv_gaplus.py --verifica   (non scrive: confronta byte per byte)
# ----------------------------------------------------------------------------
import zipfile, struct, io, wave, zlib

ZIP = "ROMS/gaplus.zip"
ZIP_SAMPLES = "ROMS/gaplus_samples.zip"
OUT = "DA COPIARE SU SD/gaplus"

# nome: (CRC32, dimensione) — da ROM_START( gaplus ) del driver di oggi
ATTESI = {
    "gp2-4.8d":   (0xE525D75D, 0x2000), "gp2-3b.8c":  (0xD77840A4, 0x2000),
    "gp2-2b.8b":  (0xB3CB90DB, 0x2000),
    "gp2-8.11d":  (0x42B9FD7C, 0x2000), "gp2-7.11c":  (0x0621F7DF, 0x2000),
    "gp2-6.11b":  (0x75B18652, 0x2000),
    "gp2-1.4b":   (0xED8AA206, 0x2000),
    "gp2-5.8s":   (0xF3D19987, 0x2000),
    "gp2-11.11p": (0x57740FF9, 0x2000), "gp2-10.11n": (0x6CD8CE11, 0x2000),
    "gp2-12.11r": (0x7316A1F1, 0x2000), "gp2-9.11m":  (0xE6A9AE67, 0x2000),
    "gp2-3.1p":   (0xA5091352, 0x100),  "gp2-1.1n":   (0x8BC8022A, 0x100),
    "gp2-2.2n":   (0x8DABC20B, 0x100),  "gp2-7.6s":   (0x2FAA3E09, 0x100),
    "gp2-6.6p":   (0x6F99C2DA, 0x200),  "gp2-5.6n":   (0xC7D31657, 0x200),
    "gp2-4.3f":   (0x2D9FBDD8, 0x100),
}

BANG_RATE = 24000          # il ritmo della sintesi nel firmware
MAX_STARS = 250            # gaplus.h: MAX_STARS


def leggi_zip():
    z = zipfile.ZipFile(ZIP)
    per_crc = {}
    for n in z.namelist():
        d = z.read(n)
        per_crc[zlib.crc32(d) & 0xFFFFFFFF] = (n, d)
    roms = {}
    for nome, (crc, size) in ATTESI.items():
        if crc not in per_crc:
            _sys.exit("manca %s (CRC %08X) in %s: set sbagliato?" % (nome, crc, ZIP))
        n, d = per_crc[crc]
        if len(d) != size:
            _sys.exit("%s: dimensione %d invece di %d" % (nome, len(d), size))
        roms[nome] = d
    return roms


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


def ruota(tile):
    """Il quadro di MAME e' 288x224 e il gioco e' ROT90: il nostro framebuffer
    e' quello VERTICALE 224x288, cioe' px = 223 - y_mame, py = x_mame. Dentro
    il tile: out[y][x] = mame[N-1-x][y]."""
    n = len(tile)
    return [[tile[n - 1 - x][y] for x in range(n)] for y in range(n)]


def rgb565(r, g, b):
    return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)


def tavolozza(roms):
    def comp(v):
        return (0x0E * (v & 1) + 0x1F * ((v >> 1) & 1) +
                0x43 * ((v >> 2) & 1) + 0x8F * ((v >> 3) & 1))
    r, g, b = roms["gp2-3.1p"], roms["gp2-1.1n"], roms["gp2-2.2n"]
    return [rgb565(comp(r[i]), comp(g[i]), comp(b[i])) for i in range(256)]


def ricampiona_bang():
    if not _os.path.isfile(ZIP_SAMPLES):
        _sys.exit("manca %s (bang.wav)" % ZIP_SAMPLES)
    z = zipfile.ZipFile(ZIP_SAMPLES)
    w = wave.open(io.BytesIO(z.read("bang.wav")), "rb")
    nch, sw, fr, n = w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes()
    raw = w.readframes(n)
    if sw != 2:
        _sys.exit("bang.wav: attesi 16 bit, trovati %d" % (8 * sw))
    s = struct.unpack("<%dh" % (n * nch), raw)
    if nch > 1:
        s = [sum(s[i * nch:(i + 1) * nch]) // nch for i in range(n)]
    # interpolazione lineare 44100 -> 24000: il campione si suona alla velocita'
    # della sintesi (24 kHz) e poi passa dal ricampionatore 3:4 insieme al resto
    n_out = n * BANG_RATE // fr
    out = []
    for i in range(n_out):
        pos = i * fr / BANG_RATE
        k = int(pos)
        f = pos - k
        a = s[k]
        b = s[k + 1] if k + 1 < n else s[k]
        out.append(int(round(a + (b - a) * f)))
    return struct.pack("<%dh" % len(out), *out), fr


def stelle(pal, lut_lo, lut_hi):
    """starfield_init() di gaplus_v.cpp, con `generator` a 32 bit come l'int di
    MAME (lo scorrimento a sinistra butta i bit alti)."""
    W, H, CLIP = 288, 224, 16
    gen = 0
    sett = 0
    st = []
    for y in range(H):
        for x in range(W - CLIP * 2 - 1, -1, -1):
            gen = (gen << 1) & 0xFFFFFFFF
            bit1 = (~gen >> 17) & 1
            bit2 = (gen >> 5) & 1
            if bit1 ^ bit2:
                gen |= 1
            if ((~gen) >> 16) & 1 and (gen & 0xFF) == 0xFF:
                # `(~(generator >> 8)) % 7 + 1` su un int con segno: ~ di un
                # valore positivo e' NEGATIVO, e in C il resto ha il segno del
                # dividendo. Va rifatto cosi', non con il % di Python.
                g = gen if gen < 0x80000000 else gen - 0x100000000
                v = ~(g >> 8)
                resto = abs(v) % 7
                if v < 0:
                    resto = -resto
                color = resto + 1
                base = {0: 0x250, 1: 0x230, 2: 0x210}[sett]
                if color and len(st) < MAX_STARS:
                    pen = base + color - 256          # pen locale degli sprite
                    lut = (lut_lo[pen] & 0x0F) | ((lut_hi[pen] & 0x0F) << 4)
                    st.append((x + CLIP, y, pal[lut], sett))
                    sett = (sett + 1) % 3
    return st


def costruisci():
    roms = leggi_zip()
    pal = tavolozza(roms)

    # --- caratteri: driver_init, rom[i+0x2000] = rom[i] >> 4 -----------------
    g1 = bytearray(0x4000)
    g1[0:0x2000] = roms["gp2-5.8s"]
    for i in range(0x2000):
        g1[0x2000 + i] = roms["gp2-5.8s"][i] >> 4
    chars = decodifica(bytes(g1), 512, 8, 8, [4, 6],
                       [16*8, 16*8+1, 24*8, 24*8+1, 0, 1, 8*8, 8*8+1],
                       [y * 8 for y in range(8)], 32 * 8)
    chars = [ruota(t) for t in chars]

    # --- sprite: quattro ROM, poi rom[0x8000+i] = rom[0x6000+i] << 4 ---------
    g2 = bytearray(0xC000)
    g2[0x0000:0x2000] = roms["gp2-11.11p"]
    g2[0x2000:0x4000] = roms["gp2-10.11n"]
    g2[0x4000:0x6000] = roms["gp2-12.11r"]
    g2[0x6000:0x8000] = roms["gp2-9.11m"]
    for i in range(0x2000):
        g2[0x8000 + i] = (roms["gp2-9.11m"][i] << 4) & 0xFF
    half = 0xC000 * 8 // 2                               # RGN_FRAC(1,2)
    spr = decodifica(bytes(g2), 384, 16, 16, [half, 0, 4],
                     [0, 1, 2, 3, 8*8, 8*8+1, 8*8+2, 8*8+3,
                      16*8, 16*8+1, 16*8+2, 16*8+3, 24*8, 24*8+1, 24*8+2, 24*8+3],
                     [y * 8 for y in range(8)] + [32*8 + y * 8 for y in range(8)],
                     64 * 8)
    spr = [ruota(t) for t in spr]

    # --- tavolozze e trasparenze ---------------------------------------------
    clut = roms["gp2-7.6s"]
    lo, hi = roms["gp2-6.6p"], roms["gp2-5.6n"]
    ctile, ttm = [], []
    for gr in range(64):
        m = 0
        for p in range(4):
            ind = 0xF0 + (clut[gr * 4 + p] & 0x0F)
            ctile.append(pal[ind])
            if ind == 0xFF:
                m |= 1 << p
        ttm.append(m)
    cspr, stm = [], []
    for gr in range(64):
        m = 0
        for p in range(8):
            ind = (lo[gr * 8 + p] & 0x0F) | ((hi[gr * 8 + p] & 0x0F) << 4)
            cspr.append(pal[ind])
            if ind == 0xFF:
                m |= 1 << p
        stm.append(m)
    fondo = pal[0xF0 + (clut[0] & 0x0F)]

    tiles = b"".join(struct.pack("<H", sum(p << (2 * x) for x, p in enumerate(r)))
                     for t in chars for r in t)
    sprites = b"".join(struct.pack("<II",
                                   sum(p << (4 * x) for x, p in enumerate(r[:8])),
                                   sum(p << (4 * x) for x, p in enumerate(r[8:])))
                       for t in spr for r in t)
    cmap = (struct.pack("<256H", *ctile) + struct.pack("<512H", *cspr) +
            bytes(ttm) + bytes(stm) + struct.pack("<HH", fondo, 0))
    wav = bytes(((roms["gp2-4.3f"][i] & 0x0F) - 8) & 0xFF for i in range(256))

    st = stelle(pal, lo, hi)
    stars = struct.pack("<H", len(st))
    for (x, y, c, s) in st:
        stars += struct.pack("<HHHBB", x, y, c, s, 0)
    stars += bytes(8 * (MAX_STARS - len(st)))

    bang, fr = ricampiona_bang()
    print("  bang.wav: %d Hz -> %d Hz, %d campioni (%.3f s)"
          % (fr, BANG_RATE, len(bang) // 2, len(bang) / 2 / BANG_RATE))
    print("  stelle: %d" % len(st))

    main_rom = roms["gp2-4.8d"] + roms["gp2-3b.8c"] + roms["gp2-2b.8b"]
    sub_rom = roms["gp2-8.11d"] + roms["gp2-7.11c"] + roms["gp2-6.11b"]
    return {
        "main.bin": main_rom, "sub.bin": sub_rom, "sub2.bin": roms["gp2-1.4b"],
        "tiles.bin": tiles, "sprites.bin": sprites, "cmap.bin": cmap,
        "wave.bin": wav, "stars.bin": stars, "bang.bin": bang,
    }


def main():
    verifica = "--verifica" in _sys.argv
    if not _os.path.isfile(ZIP):
        _sys.exit("manca la zip: %s" % ZIP)
    print("[romconv_gaplus] %s" % ZIP)
    file = costruisci()

    if verifica:
        diversi = 0
        for nome, dato in file.items():
            p = _os.path.join(OUT, nome)
            if not _os.path.isfile(p):
                print("  %-11s MANCA in staging" % nome); diversi += 1; continue
            vecchio = open(p, "rb").read()
            if vecchio == dato:
                print("  %-11s identico (%d byte)" % (nome, len(dato)))
            else:
                print("  %-11s DIVERSO" % nome); diversi += 1
        print("OK" if diversi == 0 else "!! %d file non combaciano" % diversi)
        _sys.exit(0 if diversi == 0 else 1)

    _os.makedirs(OUT, exist_ok=True)
    tot = 0
    for nome, dato in file.items():
        open(_os.path.join(OUT, nome), "wb").write(dato)
        print("  scritto %-11s %6d byte" % (nome, len(dato)))
        tot += len(dato)
    print("  TOTALE sulla SD: %d byte in %s/" % (tot, OUT))
    print("Fatto.")


if __name__ == "__main__":
    main()

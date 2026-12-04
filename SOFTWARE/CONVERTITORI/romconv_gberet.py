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
# romconv_gberet.py — GREEN BERET (Konami 1985) per CABINATONE, dati su microSD.
#
# Set MAME **gberet** (driver `src/mame/konami/gberet.cpp`, riga
# `GAME( 1985, gberet, 0, gberet, gberet, gberet_state, empty_init, ROT0,
# "Konami", "Green Beret", MACHINE_SUPPORTS_SAVE )`). Gli 11 CRC qui sotto sono
# quelli di `ROM_START( gberet )`: il controllo e' file per file
# ([[feedback_set_rom_sbagliato_e_alias]]).
#
# Ingresso : ROMS/gberet.zip
# Uscita   : DA COPIARE SU SD/gberet/
#   rom.bin    49152  programma Z80 0000-BFFF (577l03, 577l02, 577l01)
#   tiles.bin  16384  512 tile 8x8 4 bit: una uint32 per riga,
#                     pixel x nei bit 4x..4x+3 (x=0 = bit bassi)
#   spr.bin    65536  512 sprite 16x16 4 bit: due uint32 per riga (x 0..7, 8..15)
#   pal.bin     1024  512 colori RGB565 NATIVI: 0..255 i tile (colore*16+pen),
#                     256..511 gli sprite (idem)
#   msk.bin       64  32 maschere a 16 bit, bit p = pen p TRASPARENTE:
#                     0..15 i tile (per il secondo passaggio, quello davanti agli
#                     sprite), 16..31 gli sprite
#
# ⭐ Tutto trascritto dal driver di OGGI:
#   - TAVOLOZZA: `gberet_base_state::palette()` — pesi 0x21/0x47/0x97 per rosso
#     e verde, 0x52/0xad per il blu, poi due tabelle di consultazione: tile
#     (`577h11.6f`, `| 0x10`) e sprite (`577h10.5f`). I colori restano NATIVI:
#     il pannello DSI non vuole i byte girati del display SPI di SPINNERINO.
#   - GRAFICA: `gfx_8x8x4_packed_msb` e `gfx_8x8x4_row_2x2_group_packed_msb`
#     (src/emu/video/generic.cpp), decodificati con la regola di gfx.cpp: il bit
#     b della regione e' `byte[b/8] & (0x80 >> (b%8))` e il PRIMO piano elencato
#     e' il bit PIU' ALTO del pen. Ne esce «nibble ALTO = pixel di sinistra»,
#     come dice il commento di generic.cpp.
#   - TRASPARENZE: gli sprite si disegnano con `transpen_mask(gfx, color, 0)`,
#     cioe' e' trasparente il pen la cui voce di tabella vale 0 (NON il pen 0);
#     il tilemap ha `configure_groups(gfx, 0x10)`, cioe' nel passaggio davanti
#     agli sprite e' trasparente il pen la cui voce vale 0x10.
#
# USO:  python romconv_gberet.py
#       python romconv_gberet.py --verifica   (non scrive: confronta byte per byte)
# ----------------------------------------------------------------------------
import zipfile, struct

ZIP = "ROMS/gberet.zip"
OUT = "DA COPIARE SU SD/gberet"

ATTESI = {
    "577l03.10c": (0xAE29E4FF, 0x4000), "577l02.8c": (0x240836A5, 0x4000),
    "577l01.7c":  (0x41FA3E1F, 0x4000),
    "577l07.3f":  (0x4DA7BD1B, 0x4000),
    "577l06.5e":  (0x0F1CB0CA, 0x4000), "577l05.4e": (0x523A8B66, 0x4000),
    "577l08.4f":  (0x883933A4, 0x4000), "577l04.3e": (0xCCECDA4C, 0x4000),
    "577h09.2f":  (0xC15E7C80, 0x0020),
    "577h11.6f":  (0x2A1A992B, 0x0100), "577h10.5f": (0xE9DE1E53, 0x0100),
}


def bit(region, b):
    """readbit() di gfx.cpp: bit b della regione, MSB per primo."""
    return 1 if region[b >> 3] & (0x80 >> (b & 7)) else 0


def decodifica(region, w, h, planes, xoff, yoff, stride):
    """gfx_element::decode(): pen = somma dei piani, il PRIMO e' il bit alto."""
    n = len(region) * 8 // stride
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


def step(start, delta, n):
    return [start + i * delta for i in range(n)]


def rgb565(r, g, b):
    return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)


def tavolozza(prom_pal, clut_tile, clut_spr):
    """gberet_base_state::palette(), trascritta."""
    col = []
    for i in range(0x20):
        v = prom_pal[i]
        r = 0x21 * ((v >> 0) & 1) + 0x47 * ((v >> 1) & 1) + 0x97 * ((v >> 2) & 1)
        g = 0x21 * ((v >> 3) & 1) + 0x47 * ((v >> 4) & 1) + 0x97 * ((v >> 5) & 1)
        b = 0x52 * ((v >> 6) & 1) + 0xAD * ((v >> 7) & 1)
        col.append(rgb565(r, g, b))
    pal, msk = [], []
    # tile: pen i -> voce (clut & 0x0f) | 0x10; nel secondo passaggio e'
    # trasparente la voce 0x10 (configure_groups(gfx(0), 0x10))
    for c in range(16):
        m = 0
        for p in range(16):
            e = (clut_tile[c * 16 + p] & 0x0F) | 0x10
            pal.append(col[e])
            if e == 0x10:
                m |= 1 << p
        msk.append(m)
    # sprite: pen 0x100 + i -> voce clut & 0x0f; trasparente la voce 0
    # (transpen_mask(gfx(1), color, 0))
    for c in range(16):
        m = 0
        for p in range(16):
            e = clut_spr[c * 16 + p] & 0x0F
            pal.append(col[e])
            if e == 0:
                m |= 1 << p
        msk.append(m)
    return pal, msk


def impacchetta4(riga):
    v = 0
    for x, pen in enumerate(riga):
        v |= (pen & 0x0F) << (4 * x)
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
            _sys.exit("!! %s: CRC %08X invece di %08X -> NON e' il set gberet"
                      % (nome, info.CRC, crc))
        d[nome] = zf.read(nome)
    print("  %d file su %d, dimensioni e CRC del set `gberet`: OK" % (len(d), len(ATTESI)))

    rom = d["577l03.10c"] + d["577l02.8c"] + d["577l01.7c"]
    tiles_rgn = d["577l07.3f"]
    spr_rgn = d["577l06.5e"] + d["577l05.4e"] + d["577l08.4f"] + d["577l04.3e"]

    # gfx_8x8x4_packed_msb
    tiles = decodifica(tiles_rgn, 8, 8, step(0, 1, 4), step(0, 4, 8),
                       step(0, 4 * 8, 8), 8 * 8 * 4)
    # gfx_8x8x4_row_2x2_group_packed_msb
    sprites = decodifica(spr_rgn, 16, 16, step(0, 1, 4),
                         step(0, 4, 8) + step(4 * 8 * 8, 4, 8),
                         step(0, 4 * 8, 8) + step(4 * 8 * 8 * 2, 4 * 8, 8),
                         16 * 16 * 4)
    assert len(rom) == 0xC000 and len(tiles) == 512 and len(sprites) == 512

    pal, msk = tavolozza(d["577h09.2f"], d["577h11.6f"], d["577h10.5f"])

    tb = b"".join(struct.pack("<I", impacchetta4(r)) for t in tiles for r in t)
    sb = b"".join(struct.pack("<II", impacchetta4(r[:8]), impacchetta4(r[8:]))
                  for s in sprites for r in s)
    return {
        "rom.bin":   rom,
        "tiles.bin": tb,
        "spr.bin":   sb,
        "pal.bin":   b"".join(struct.pack("<H", c) for c in pal),
        "msk.bin":   b"".join(struct.pack("<H", m) for m in msk),
    }


def main():
    verifica = "--verifica" in _sys.argv
    if not _os.path.isfile(ZIP):
        _sys.exit("manca la zip: %s" % ZIP)
    print("[romconv_gberet] %s" % ZIP)
    file = costruisci()

    if verifica:
        diversi = 0
        for nome, dato in file.items():
            p = _os.path.join(OUT, nome)
            if not _os.path.isfile(p):
                print("  %-9s MANCA in staging" % nome); diversi += 1; continue
            vecchio = open(p, "rb").read()
            if vecchio == dato:
                print("  %-9s identico (%d byte)" % (nome, len(dato)))
            else:
                print("  %-9s DIVERSO" % nome); diversi += 1
        print("OK" if diversi == 0 else "!! %d file non combaciano" % diversi)
        _sys.exit(0 if diversi == 0 else 1)

    _os.makedirs(OUT, exist_ok=True)
    tot = 0
    for nome, dato in file.items():
        open(_os.path.join(OUT, nome), "wb").write(dato)
        print("  scritto %-9s %6d byte" % (nome, len(dato)))
        tot += len(dato)
    print("  TOTALE sulla SD: %d byte in %s/" % (tot, OUT))
    print("Fatto.")


if __name__ == "__main__":
    main()

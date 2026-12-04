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
# romconv_qbert.py — Q*BERT (Gottlieb 1982) per CABINATONE, dati su microSD.
#
# Set MAME **qbert** (driver `src/mame/gottlieb/gottlieb.cpp`, riga
# `GAME( 1982, qbert, 0, qbert, qbert, gottlieb_state, init_qbert, ROT270,
# "Gottlieb", "Q*bert (US set 1)", ...)`). I CRC qui sotto sono quelli di
# `ROM_START( qbert )` piu' la ROM interna del Votrax SC-01-A
# (`ROM_START( votrax_sc01a )` in src/devices/sound/votrax.cpp), controllati
# file per file ([[feedback_set_rom_sbagliato_e_alias]]).
#
# Ingresso : ROMS/qbert.zip
# Uscita   : DA COPIARE SU SD/qbert/
#   rom.bin  24576  programma 8088 A000-FFFF (qb-rom2, qb-rom1, qb-rom0)
#   snd.bin   4096  programma 6502 7000-7FFF (qb-snd1, qb-snd2)
#   bg.bin    8192  256 caratteri 8x8 a 4 bit, 32 byte l'uno: 4 byte per riga,
#                   pixel pari nel nibble ALTO (gfx_8x8x4_packed_msb)
#   spr.bin  32768  256 sprite 16x16 a 4 bit, 128 byte l'uno: 8 byte per riga,
#                   pixel pari nel nibble ALTO (spr_layout, piani SEPARATI)
#   vox.bin    512  ROM interna del Votrax SC-01-A (sc01a.bin), cosi' com'e'
#
# ⭐ La grafica si DECODIFICA con la regola di gfx.cpp (il bit b e'
#   `byte[b/8] & (0x80 >> (b%8))`, il PRIMO piano elencato e' il bit PIU' ALTO
#   del pen) e poi si reimpacchetta a nibble: cosi' il formato su SD e' uno solo
#   per caratteri e sprite, e la decodifica e' quella del driver, non dedotta.
#   - caratteri: gfx_8x8x4_packed_msb = piani STEP4(0,1), x STEP8(0,4), y STEP8(0,32)
#   - sprite   : spr_layout = piani RGN_FRAC(0..3,4), x STEP16(0,1), y STEP16(0,16)
#     ⛔ fg3 (offset 0 della regione) e' il piano del bit ALTO, non del basso.
#
# USO:  python romconv_qbert.py
#       python romconv_qbert.py --verifica   (non scrive: confronta byte per byte)
# ----------------------------------------------------------------------------
import zipfile

ZIP = "ROMS/qbert.zip"
OUT = "DA COPIARE SU SD/qbert"

ATTESI = {
    "qb-rom2.bin": (0xFE434526, 0x2000), "qb-rom1.bin": (0x55635447, 0x2000),
    "qb-rom0.bin": (0x8E318641, 0x2000),
    "qb-snd1.bin": (0x15787C07, 0x0800), "qb-snd2.bin": (0x58437508, 0x0800),
    "qb-bg0.bin":  (0x7A9BA824, 0x1000), "qb-bg1.bin":  (0x22E5B891, 0x1000),
    "qb-fg3.bin":  (0xDD436D3A, 0x2000), "qb-fg2.bin":  (0xF69B9483, 0x2000),
    "qb-fg1.bin":  (0x224E8356, 0x2000), "qb-fg0.bin":  (0x2F695B85, 0x2000),
    "sc01a.bin":   (0xFC416227, 0x0200),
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


def a_nibble(tiles):
    """due pixel per byte, il pixel PARI nel nibble alto."""
    out = bytearray()
    for t in tiles:
        for r in t:
            for x in range(0, len(r), 2):
                out.append(((r[x] & 15) << 4) | (r[x + 1] & 15))
    return bytes(out)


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
            _sys.exit("!! %s: CRC %08X invece di %08X -> NON e' il set qbert"
                      % (nome, info.CRC, crc))
        d[nome] = zf.read(nome)
    print("  %d file su %d, dimensioni e CRC del set `qbert`: OK" % (len(d), len(ATTESI)))

    rom = d["qb-rom2.bin"] + d["qb-rom1.bin"] + d["qb-rom0.bin"]
    snd = d["qb-snd1.bin"] + d["qb-snd2.bin"]
    bgr = d["qb-bg0.bin"] + d["qb-bg1.bin"]
    spr = d["qb-fg3.bin"] + d["qb-fg2.bin"] + d["qb-fg1.bin"] + d["qb-fg0.bin"]
    assert len(rom) == 0x6000 and len(snd) == 0x1000

    # gfx_8x8x4_packed_msb: 256 caratteri (8 KB / 32 byte)
    bg = decodifica(bgr, 256, 8, 8, [0, 1, 2, 3], [x * 4 for x in range(8)],
                    [y * 32 for y in range(8)], 32 * 8)
    # spr_layout: RGN_FRAC(1,4) di 32 KB = 0x2000 byte = 0x10000 bit
    q = 0x2000 * 8
    sp = decodifica(spr, 256, 16, 16, [0, q, 2 * q, 3 * q], list(range(16)),
                    [y * 16 for y in range(16)], 32 * 8)

    bg_b = a_nibble(bg)
    # ⭐ prova incrociata: «packed_msb» vuol dire che la ROM E' GIA' in questo
    # formato. Se la decodifica non ridesse i byte d'ingresso, la regola dei
    # piani sarebbe trascritta male.
    if bg_b != bgr:
        _sys.exit("!! la decodifica dei caratteri non rida' la ROM: regola dei piani SBAGLIATA")
    print("  caratteri: decodifica == ROM d'ingresso (packed_msb confermato)")
    return {
        "rom.bin": rom,
        "snd.bin": snd,
        "bg.bin":  bg_b,
        "spr.bin": a_nibble(sp),
        "vox.bin": d["sc01a.bin"],
    }


def main():
    verifica = "--verifica" in _sys.argv
    if not _os.path.isfile(ZIP):
        _sys.exit("manca la zip: %s" % ZIP)
    print("[romconv_qbert] %s" % ZIP)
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

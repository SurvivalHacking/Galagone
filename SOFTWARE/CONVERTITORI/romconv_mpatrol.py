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
# romconv_mpatrol.py — MOON PATROL (Irem 1982) per CABINATONE, dati su microSD.
#
# Set MAME **mpatrol** (driver `src/mame/irem/m52.cpp`, riga
# `GAME(1982, mpatrol, 0, m52, mpatrol, m52_state, empty_init, ROT0, "Irem",
# "Moon Patrol", MACHINE_SUPPORTS_SAVE)`).
#
# Ingresso : ROMS/mpatrol.zip
# Uscita   : DA COPIARE SU SD/mpatrol/
#   rom.bin   16384  programma Z80 (0000-3FFF)
#   snd.bin    4096  programma M6803 (mp-s1.1a, a 0x7000 della regione sonora)
#   tx.bin     8192  512 caratteri 8x8, una uint16 per riga, 2 bit per pixel,
#                    pixel x nei bit 2x..2x+1 (x=0 = bit bassi)
#   sp.bin    16384  128 sprite 16x16, due uint32 per riga, 4 bit per pixel,
#                    pixel x nei bit 4(x%8).. della prima (x<8) o seconda parola
#   bg.bin    98304  i 3 fondali 256x128, UN byte per pixel (0..3)
#   pal.bin    1816  tx[512] + bg[12] + sp[256] in RGB565 NATIVO, poi
#                    sp_trasp[256] (1 = trasparente)
#
# ⭐ Tutto trascritto da `m52.cpp` di OGGI, non dal porting SPINNERINO:
#   - `init_palette()` / `init_sprite_palette()`: pesi dei resistori con
#     `compute_resistor_weights` (src/emu/video/resnet.cpp) e `combine_weights`;
#   - `gfx_8x8x2_planar` per i caratteri, `spritelayout` per gli sprite,
#     `bgcharlayout` per i fondali, con la regola di `gfx.cpp`: il PRIMO piano
#     elencato e' il bit PIU' ALTO del pen, e il bit b della regione e'
#     `byte[b/8] & (0x80 >> (b%8))`.
#   ⚠️ Il porting SPINNERINO legge i fondali col bit dei piani INVERTITO
#   rispetto a questa regola: lo decide il banco contro lo screenshot di MAME,
#   non la fiducia in uno dei due ([[spinner_cinque_porting_cabinatone]]).
#
# USO:  python romconv_mpatrol.py
#       python romconv_mpatrol.py --verifica   (non scrive: confronta byte per byte)
# ----------------------------------------------------------------------------
import zipfile, struct

ZIP = "ROMS/mpatrol.zip"
OUT = "DA COPIARE SU SD/mpatrol"

# ROM_START(mpatrol) del driver di oggi. La `mp_7621-5.7h` («unkprom») non
# serve al gioco e non e' nella zip: non si chiede.
ATTESI = {
    "mpa-1.3m": (0x5873A860, 4096), "mpa-2.3l": (0xF4B85974, 4096),
    "mpa-3.3k": (0x2E1A598C, 4096), "mpa-4.3j": (0xDD05B587, 4096),
    "mp-s1.1a": (0x561D3108, 4096),
    "mpe-4.3f": (0xCCA6D023, 4096), "mpe-5.3e": (0xE3EE7F75, 4096),
    "mpb-2.3m": (0x707ACE5E, 4096), "mpb-1.3n": (0x9B72133A, 4096),
    "mpe-1.3l": (0xC46A7F72, 4096), "mpe-2.3k": (0xC7AA1FB0, 4096),
    "mpe-3.3h": (0xA0919392, 4096),
    "mpc-4.2a": (0x07F99284,  512), "mpc-3.1m": (0x6A57EFF2,   32),
    "mpc-1.1f": (0x26979B13,   32), "mpc-2.2h": (0x7AE4CD97,  256),
}


def bit(region, b):
    """readbit() di gfx.cpp: bit b della regione, MSB per primo."""
    return 1 if region[b >> 3] & (0x80 >> (b & 7)) else 0


# --- resnet.cpp --------------------------------------------------------------
def compute_resistor_weights(minval, maxval, scaler, nets):
    """`nets` = lista di (resistenze, pulldown, pullup). Ritorna (pesi, scala)."""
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
    return [[v * scale for v in net] for net in w], scale


def combine(weights, *bits):
    """#define combine_weights: (int)(somma + 0.5)."""
    return int(sum(w * b for w, b in zip(weights, bits)) + 0.5)


def rgb565(r, g, b):
    return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)


def tavolozze(tx_prom, bg_prom, spr_prom, clut):
    R3, R2 = [1000, 470, 220], [470, 220]
    (wr, wg, wb), scale = compute_resistor_weights(0, 255, -1.0,
                                                   [(R3, 0, 0), (R3, 0, 0), (R2, 0, 0)])
    def b(v, n): return (v >> n) & 1

    tx = [rgb565(combine(wr, b(p, 0), b(p, 1), b(p, 2)),
                 combine(wg, b(p, 3), b(p, 4), b(p, 5)),
                 combine(wb, b(p, 6), b(p, 7))) for p in tx_prom]
    bg_ind = [rgb565(combine(wr, b(p, 0), b(p, 1), b(p, 2)),
                     combine(wg, b(p, 3), b(p, 4), b(p, 5)),
                     combine(wb, b(p, 6), b(p, 7))) for p in bg_prom]
    # set_pen_indirect del driver: montagne 0,4,8,12 · colline 0..3 · citta' 0,17,18,19
    bg = [bg_ind[i] for i in (0, 4, 8, 12, 0, 1, 2, 3, 0, 17, 18, 19)]

    (sr, sg, sb), _ = compute_resistor_weights(0, 255, scale,
                                               [(R2, 470, 0), (R3, 470, 0), (R3, 470, 0)])
    sp_ind = [rgb565(combine(sr, b(p, 6), b(p, 7)),
                     combine(sg, b(p, 3), b(p, 4), b(p, 5)),
                     combine(sb, b(p, 0), b(p, 1), b(p, 2))) for p in spr_prom]
    sp = [sp_ind[clut[i] & 0x1F] for i in range(256)]
    # transpen_mask(gfx, color, 0): trasparente il pen che punta al colore INDIRETTO 0
    trasp = [1 if clut[i] == 0 else 0 for i in range(256)]
    return tx, bg, sp, trasp


# --- gfx_8x8x2_planar: {RGN_FRAC(1,2), RGN_FRAC(0,2)}, STEP8(0,1), STEP8(0,8) --
def caratteri(region):
    meta = len(region) * 8 // 2                      # RGN_FRAC(1,2) in bit
    out = []
    for t in range(len(region) // 2 // 8):
        for y in range(8):
            v = 0
            for x in range(8):
                base = t * 64 + y * 8 + x
                pen = (bit(region, meta + base) << 1) | bit(region, base)
                v |= pen << (2 * x)
            out.append(v)
    return out


# --- spritelayout: 16x16, RGN_FRAC(1,3), piani {2/3, 0/3, 1/3} ----------------
def sprite(region):
    terzo = len(region) * 8 // 3
    piani = (2 * terzo, 0, terzo)
    xoff = list(range(8)) + [16 * 8 + i for i in range(8)]
    out = []
    for s in range(len(region) // 3 // 32):
        for y in range(16):
            parole = [0, 0]
            for x in range(16):
                base = s * 256 + y * 8 + xoff[x]
                pen = 0
                for k, p in enumerate(piani):
                    pen |= bit(region, p + base) << (2 - k)
                parole[x >> 3] |= pen << (4 * (x & 7))
            out.extend(parole)
    return out


# --- bgcharlayout: 256x128, 2 piani {4, 0} impacchettati nello stesso byte ----
def fondale(region):
    yoff = ([0x0000 + 0x200 * i for i in range(32)] + [0x4000 + 0x200 * i for i in range(32)] +
            [0x8000 + 0x200 * i for i in range(32)] + [0xC000 + 0x200 * i for i in range(32)])
    xoff = []
    for g in range(64):
        xoff += [g * 8 + i for i in range(4)]
    px = bytearray(256 * 128)
    for y in range(128):
        for x in range(256):
            b0 = yoff[y] + xoff[x]
            px[y * 256 + x] = (bit(region, 4 + b0) << 1) | bit(region, 0 + b0)
    return bytes(px)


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
            _sys.exit("!! %s: CRC %08X invece di %08X -> NON e' il set mpatrol"
                      % (nome, info.CRC, crc))
        d[nome] = zf.read(nome)
    print("  %d file su %d, dimensioni e CRC del set `mpatrol`: OK" % (len(d), len(ATTESI)))

    rom = b"".join(d[n] for n in ("mpa-1.3m", "mpa-2.3l", "mpa-3.3k", "mpa-4.3j"))
    tx_reg = d["mpe-4.3f"] + d["mpe-5.3e"]
    sp_reg = d["mpb-2.3m"] + d["mpb-1.3n"] + b"\x00" * 0x1000   # ROMREGION_ERASE00
    bgs = [d[n] + b"\xFF" * 0x1000 for n in ("mpe-1.3l", "mpe-2.3k", "mpe-3.3h")]  # ERASEFF

    tx, bg, sp, trasp = tavolozze(d["mpc-4.2a"], d["mpc-3.1m"], d["mpc-1.1f"], d["mpc-2.2h"])
    car = caratteri(tx_reg)
    spr = sprite(sp_reg)
    assert len(car) == 512 * 8 and len(spr) == 128 * 16 * 2

    return {
        "rom.bin": rom,
        "snd.bin": d["mp-s1.1a"],
        "tx.bin":  b"".join(struct.pack("<H", v) for v in car),
        "sp.bin":  b"".join(struct.pack("<I", v) for v in spr),
        "bg.bin":  b"".join(fondale(r) for r in bgs),
        "pal.bin": (b"".join(struct.pack("<H", c) for c in tx + bg + sp) + bytes(trasp)),
    }


def main():
    verifica = "--verifica" in _sys.argv
    if not _os.path.isfile(ZIP):
        _sys.exit("manca la zip: %s" % ZIP)
    print("[romconv_mpatrol] %s" % ZIP)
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

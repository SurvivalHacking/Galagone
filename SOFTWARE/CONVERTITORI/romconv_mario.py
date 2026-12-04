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
# romconv_mario.py — MARIO BROS. (Nintendo 1983) per CABINATONE, dati su microSD.
#
# Set MAME **mariof** (driver `src/mame/nintendo/mario.cpp`, riga
# `GAME(1983, mariof, mario, mario, mariof, mario_state, empty_init, ROT0,
# "Nintendo of America", "Mario Bros. (US, revision F)", MACHINE_SUPPORTS_SAVE)`).
# ⭐ La zip si chiama `mario.zip` ma i 15 CRC sono quelli di `mariof`, non del
# padre `mario` (revisione E): lo dice il controllo qui sotto, file per file
# ([[feedback_set_rom_sbagliato_e_alias]]).
#
# Ingresso : ROMS/mario.zip
# Uscita   : DA COPIARE SU SD/mario/
#   rom.bin   28672  programma Z80: 0000-5FFF, poi F000-FFFF
#   snd.bin    4096  ROM esterna del M58715 (tma1-c-6k_e.6k)
#   tx.bin     8192  512 caratteri 8x8, una uint16 per riga, 2 bit per pixel,
#                    pixel x nei bit 2x..2x+1 (x=0 = bit bassi)
#   sp.bin    32768  256 sprite 16x16, due uint32 per riga, 4 bit per pixel,
#                    pixel x nei bit 4(x%8).. della prima (x<8) o seconda parola
#   pal.bin     512  256 colori RGB565 NATIVI (il pannello DSI non vuole i byte
#                    girati del display SPI di SPINNERINO)
#
# ⭐ Tutto trascritto dal `mario.cpp` di OGGI, non dal convertitore SPINNERINO:
#   - la TAVOLOZZA con `compute_res_net_all` (src/emu/video/resnet.cpp) e
#     `mario_net_info` (monitor Nintendo), poi `normalize_range(0, 255)`
#     (src/lib/util/palette.cpp). SPINNERINO usava pesi fissi 0x21/0x47/0x97 e
#     «255 - x»: sbagliava ogni colore di poco, il difetto che
#     [[feedback_set_rom_sbagliato_e_alias]] chiama «quasi giusto».
#   - `charlayout` e `spritelayout` con la regola di gfx.cpp: il PRIMO piano
#     elencato e' il bit PIU' ALTO del pen, e il bit b della regione e'
#     `byte[b/8] & (0x80 >> (b%8))`. ⚠️ SPINNERINO leggeva i bit al contrario
#     (dal meno significativo) e poi ribaltava lo schermo intero per rimediare.
#
# USO:  python romconv_mario.py
#       python romconv_mario.py --verifica   (non scrive: confronta byte per byte)
# ----------------------------------------------------------------------------
import zipfile, struct

ZIP = "ROMS/mario.zip"
OUT = "DA COPIARE SU SD/mario"

# ROM_START(mariof) del driver di oggi. Il nome nella zip della PROM decoder e'
# «tma1-c-5p.5p» invece di «tma1-c-5b.5b»: stesso CRC, e al gioco non serve.
ATTESI = {
    "tma1-c-7f_f.7f": (0xC0C6E014, 8192), "tma1-c-7e_f.7e": (0x94FB60D6, 8192),
    "tma1-c-7d_f.7d": (0xDCCEB6C1, 8192), "tma1-c-7c_f.7c": (0x4A63D96B, 4096),
    "tma1-c-6k_e.6k": (0x06B9FF85, 4096),
    "tma1-v-3f.3f":   (0x28B0C42C, 4096), "tma1-v-3j.3j":   (0x0C8CC04D, 4096),
    "tma1-v-7m.7m":   (0x22B7372E, 4096), "tma1-v-7n.7n":   (0x4F3A1F47, 4096),
    "tma1-v-7p.7p":   (0x56BE6CCD, 4096), "tma1-v-7s.7s":   (0x56F1D613, 4096),
    "tma1-v-7t.7t":   (0x641F0008, 4096), "tma1-v-7u.7u":   (0x7BAF5309, 4096),
    "tma1-c-4p_1.4p": (0x8187D286,  512),
}


def bit(region, b):
    """readbit() di gfx.cpp: bit b della regione, MSB per primo."""
    return 1 if region[b >> 3] & (0x80 >> (b & 7)) else 0


# --- resnet.cpp: compute_res_net, trascritta ---------------------------------
TTL_VOL, TTL_VOH = 0.05, 4.0

def compute_res_net(inputs, amp, rbias, res):
    """`mario_net_info`: RES_NET_VCC_5V | RES_NET_VBIAS_5V | RES_NET_VIN_MB7052
    (= TTL_OUT) | RES_NET_MONITOR_SANYO_EZV20. Il canale dice l'amplificatore."""
    vcc, vbias = 5.0, 5.0
    vol, voh, ttlhres, opencol = TTL_VOL, TTL_VOH, 50.0, 0
    if amp == "darlington":
        minout, cut = 0.7, 0.0
    else:                                   # emitter
        minout, cut = 0.0, 0.7
    rtot, v = 0.0, 0.0
    for i, r in enumerate(res):             # prima i livelli BASSI
        if r and not ((inputs >> i) & 1):
            rtot += 1.0 / r
            v += vol / r
    rtot += 1.0 / rbias
    v += vbias / rbias
    if v / rtot > voh:                      # TTL «alto» ma sotto la tensione: aperto
        opencol = 1
    for i, r in enumerate(res):             # poi quelli ALTI
        if r and ((inputs >> i) & 1) and not opencol:
            rtot += 1.0 / (r + ttlhres)
            v += voh / (r + ttlhres)
    rtot = 1.0 / rtot
    v *= rtot
    v = max(minout, v - cut)
    # RES_NET_MONITOR_SANYO_EZV20
    v = vcc - v
    v = max(0.0, v - 0.7)
    v = min(v, vcc - 2 * 0.7)
    v = v / (vcc - 1.4)
    v = v * vcc
    return int(v * 255 / vcc + 0.4)


def cdiv(a, b):
    """Divisione intera del C (tronca verso lo zero), non quella di Python."""
    q = abs(a) // abs(b)
    return q if (a >= 0) == (b >= 0) else -q


def clamp(v):
    return 0 if v < 0 else (255 if v > 255 else v)


def normalize_range(cols, lum_min=0, lum_max=255):
    """palette_t::normalize_range di src/lib/util/palette.cpp, aritmetica C."""
    ys = [299 * r + 587 * g + 114 * b for (r, g, b) in cols]
    ymin, ymax = min(ys), max(ys)
    tmin, tmax = lum_min, lum_max
    out = []
    for (r, g, b), y in zip(cols, ys):
        u = cdiv((b - cdiv(y, 1000)) * 492, 1000)
        v = cdiv((r - cdiv(y, 1000)) * 877, 1000)
        target = tmin + cdiv((y - ymin) * (tmax - tmin + 1), (ymax - ymin))
        out.append((clamp(target + cdiv(1140 * v, 1000)),
                    clamp(target - cdiv(395 * u, 1000) - cdiv(581 * v, 1000)),
                    clamp(target + cdiv(2032 * u, 1000))))
    return out


def rgb565(r, g, b):
    return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)


def tavolozza(prom):
    """set_palette(0): monitor Nintendo, PRIMA meta' della PROM (0..255).
    `mario_decode_info`: R = bit 7-5, G = bit 4-2, B = bit 1-0 dello stesso byte."""
    cols = []
    for i in range(256):
        p = prom[i]
        r = compute_res_net((p >> 5) & 7, "darlington", 470, (1000, 470, 220))
        g = compute_res_net((p >> 2) & 7, "darlington", 470, (1000, 470, 220))
        b = compute_res_net(p & 3,        "emitter",    680, (470, 220))
        cols.append((r, g, b))
    return [rgb565(*c) for c in normalize_range(cols)]


def caratteri(region):
    """charlayout: 512 caratteri 8x8, piani {512*8*8, 0}, 8 byte per carattere."""
    out = []
    for t in range(512):
        for y in range(8):
            w = 0
            for x in range(8):
                b = t * 64 + y * 8 + x
                pen = (bit(region, 512 * 64 + b) << 1) | bit(region, b)
                w |= pen << (2 * x)
            out.append(w)
    return out


def sprite(region):
    """spritelayout: 256 sprite 16x16, piani {2*256*256, 256*256, 0}, la meta'
    destra a 256*16*8 bit, 16 byte per sprite."""
    xoffs = list(range(8)) + [256 * 16 * 8 + i for i in range(8)]
    piani = (2 * 256 * 16 * 16, 256 * 16 * 16, 0)
    out = []
    for s in range(256):
        for y in range(16):
            w0 = w1 = 0
            for x in range(16):
                b = s * 128 + y * 8 + xoffs[x]
                pen = (bit(region, piani[0] + b) << 2) | (bit(region, piani[1] + b) << 1) \
                      | bit(region, piani[2] + b)
                if x < 8: w0 |= pen << (4 * x)
                else:     w1 |= pen << (4 * (x - 8))
            out += [w0, w1]
    return out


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
            _sys.exit("!! %s: CRC %08X invece di %08X -> NON e' il set mariof"
                      % (nome, info.CRC, crc))
        d[nome] = zf.read(nome)
    print("  %d file su %d, dimensioni e CRC del set `mariof`: OK" % (len(d), len(ATTESI)))

    rom = (d["tma1-c-7f_f.7f"] + d["tma1-c-7e_f.7e"] + d["tma1-c-7d_f.7d"]
           + d["tma1-c-7c_f.7c"])
    gfx1 = d["tma1-v-3f.3f"] + d["tma1-v-3j.3j"]
    gfx2 = b"".join(d[n] for n in ("tma1-v-7m.7m", "tma1-v-7n.7n", "tma1-v-7p.7p",
                                   "tma1-v-7s.7s", "tma1-v-7t.7t", "tma1-v-7u.7u"))
    car = caratteri(gfx1)
    spr = sprite(gfx2)
    pal = tavolozza(d["tma1-c-4p_1.4p"])
    assert len(rom) == 0x7000 and len(car) == 512 * 8 and len(spr) == 256 * 32

    return {
        "rom.bin": rom,
        "snd.bin": d["tma1-c-6k_e.6k"],
        "tx.bin":  b"".join(struct.pack("<H", v) for v in car),
        "sp.bin":  b"".join(struct.pack("<I", v) for v in spr),
        "pal.bin": b"".join(struct.pack("<H", c) for c in pal),
    }


def main():
    verifica = "--verifica" in _sys.argv
    if not _os.path.isfile(ZIP):
        _sys.exit("manca la zip: %s" % ZIP)
    print("[romconv_mario] %s" % ZIP)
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

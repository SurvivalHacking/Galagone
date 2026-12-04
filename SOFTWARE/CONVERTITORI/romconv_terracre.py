#!/usr/bin/env python3

# --- ancoraggio alla RADICE DEL PROGETTO ------------------------------------
import os as _os
def _project_root():
    d = _os.path.dirname(_os.path.abspath(__file__))
    for cand in (d, _os.path.dirname(d)):
        if _os.path.isfile(_os.path.join(cand, "GALAGONE.ino")):
            return cand
    return d
_os.chdir(_project_root())
# ----------------------------------------------------------------------------
# ============================================================================
# romconv_terracre.py -- TERRA CRESTA (Nichibutsu, 1985) -> SD
#
# Set ROM: **terracre** ("Terra Cresta (YM3526 set 1)"), il parent. 19 file,
# verificati uno per uno (dimensione + CRC32) contro ROM_START(terracre) di
# src/mame/nichibutsu/terracre.cpp.
# ⚠️ Nella zip dell'utente i file si chiamano `bk1_1.4b`, `bk2_11.15b`...: sono
#   gli STESSI file del set, col prefisso delle schede BK-1/BK-2 (la revisione
#   del 1987, «contents is the same as other terracre sets»). Il CRC lo prova.
#   Per questo lo script cerca prima il nome MAME e poi quello col prefisso.
#
# HARDWARE (dal driver, non dedotto)
#   68000 @ 8 MHz (16/2)  -- IRQ 1 al vblank (irq1_line_hold)
#   Z80   @ 4 MHz (16/4)  -- IRQ 0 periodico a 4 MHz/512 = 7812,5 Hz
#   YM3526 @ 4 MHz + DUE DAC R2R a 8 bit (campioni)
#   video 256x256, **visibile 256x224** (righe 16..239), MAME **ROT270**
#
# COSA PRODUCE (in "DA COPIARE SU SD/terracre/"):
#   code.bin    128 KB  ROM 68000, gia' intrecciata (byte pari/dispari)
#   snd.bin      48 KB  ROM Z80 (0x0000-0xBFFF)
#   fg.bin       16 KB  256 tile 8x8   4 bit, DECODIFICATI (1 byte/pixel)
#   bg.bin      256 KB  1024 tile 16x16 4 bit, idem
#   spr.bin     128 KB  512 sprite 16x16 4 bit, idem
#   cmap.bin   8736 B   la tavolozza GIA' RISOLTA in RGB565: 16 voci del testo,
#                       256 del fondale (colore*16+pen), 4096 degli sprite
#                       (colore*16+pen) -- `terracre_state::palette()` trascritta
#   palbank.bin 256 B   PROM 5.4e: il banco colore degli sprite, letto A RUNTIME
#                       (dipende dal codice dello sprite, vedi draw_sprites)
#
# Uso:  python romconv_terracre.py [percorso/terracre.zip]
#       python romconv_terracre.py --verifica    (non scrive: rigenera e confronta)
# ============================================================================
import sys, zipfile, zlib

OUT_DIR = _os.path.join("DA COPIARE SU SD", "terracre")

# (nome MAME, dimensione, CRC32, offset nella regione)
ROM_MAIN_EVEN = [("3.4d", 0x8000, 0xcb36240e, 0x00000),     # ROM_LOAD16_BYTE pari
                 ("4.6d", 0x8000, 0x19387586, 0x10000)]
ROM_MAIN_ODD  = [("1.4b", 0x8000, 0x60932770, 0x00001),     # ROM_LOAD16_BYTE dispari
                 ("2.6b", 0x8000, 0x539352f2, 0x10001)]
ROM_SND  = [("11.15b", 0x4000, 0x604c3b11, 0x0000),
            ("12.17b", 0x4000, 0xaffc898d, 0x4000),
            ("13.18b", 0x4000, 0x302dc0ab, 0x8000)]
ROM_FG   = [("14.16g", 0x2000, 0x591a3804, 0x0000)]
ROM_BG   = [("5.15f",  0x8000, 0x984a597f, 0x0000),
            ("6.17f",  0x8000, 0x30e297ff, 0x8000)]
ROM_SPR  = [("7.6e",   0x4000, 0xbcf7740b, 0x0000),
            ("8.7e",   0x4000, 0xa70b565c, 0x4000),
            ("9.6g",   0x4000, 0x4a9ec3e6, 0x8000),
            ("10.7g",  0x4000, 0x450749fc, 0xc000)]
ROM_PROM = [("3.10f",  0x100, 0xce07c544, 0x000),   # rosso
            ("2.11f",  0x100, 0x566d323a, 0x100),   # verde
            ("1.12f",  0x100, 0x7ea63946, 0x200),   # blu
            ("4.2g",   0x100, 0x08609bad, 0x300)]   # lookup degli sprite
ROM_PALBANK = [("5.4e", 0x100, 0x2c43991f, 0x000)]  # banco palette sprite

MAIN_SIZE = 0x20000
SND_SIZE  = 0xC000


def _nomi(z):
    """nome MAME -> nome vero nella zip (col prefisso bk1_/bk2_ o senza)."""
    m = {}
    for n in z.namelist():
        base = n.split("/")[-1]
        m[base] = n
        for pre in ("bk1_", "bk2_"):
            if base.startswith(pre):
                m.setdefault(base[len(pre):], n)
    return m


def read_rom(z, nomi, spec):
    name, ln, crc, _off = spec
    vero = nomi.get(name)
    if vero is None:
        raise SystemExit("ERRORE: nello zip manca il file '%s'.\n"
                         "        Serve il set MAME 'terracre'." % name)
    data = z.read(vero)
    if len(data) != ln:
        raise SystemExit("ERRORE: '%s' e' lungo %d byte, ne servono %d." % (vero, len(data), ln))
    got = zlib.crc32(data) & 0xFFFFFFFF
    if got != crc:
        raise SystemExit("ERRORE: '%s' ha CRC %08X, atteso %08X.\n"
                         "        E' un altro set: questo porting vuole 'terracre'." % (vero, got, crc))
    return data


def carica(z, nomi, specs, size):
    reg = bytearray(size)
    for spec in specs:
        reg[spec[3]:spec[3] + spec[1]] = read_rom(z, nomi, spec)
    return reg


# ------------------------------------------------------- decodifica grafica --
# Trascrizione LETTERALE di come MAME legge un gfx_layout: l'indirizzo di ogni
# bit e' `charincrement*n + yoffset[y] + xoffset[x] + planeoffset[p]`, i byte
# si leggono MSB per primo, e il piano elencato per PRIMO e' il bit PIU' ALTO
# del pixel. E' la stessa funzione di romconv_1943.py.
def STEP(n, start, step):
    return [start + i * step for i in range(n)]


def decode(src, total, w, h, planeoffset, xoffset, yoffset, charincrement):
    addr = []
    for y in range(h):
        for x in range(w):
            addr.append([yoffset[y] + xoffset[x] + p for p in planeoffset])
    out = bytearray(total * w * h)
    o = 0
    for n in range(total):
        base = n * charincrement
        for bits in addr:
            v = 0
            for b in bits:
                a = base + b
                v = (v << 1) | ((src[a >> 3] >> (7 - (a & 7))) & 1)
            out[o] = v
            o += 1
    return out


# gfx_8x8x4_packed_lsb (src/emu/video/generic.cpp): nibble basso per primo
FG_PLANES = STEP(4, 0, 1)
FG_XOFF   = [1*4, 0*4, 3*4, 2*4, 5*4, 4*4, 7*4, 6*4]
FG_YOFF   = STEP(8, 0, 4 * 8)
FG_INC    = 8 * 8 * 4
# gfx_16x16x4_packed_lsb
BG_PLANES = STEP(4, 0, 1)
BG_XOFF   = [1*4, 0*4, 3*4, 2*4, 5*4, 4*4, 7*4, 6*4,
             9*4, 8*4, 11*4, 10*4, 13*4, 12*4, 15*4, 14*4]
BG_YOFF   = STEP(16, 0, 4 * 16)
BG_INC    = 16 * 16 * 4


def sprite_layout(region_bits):
    """sprite_layout del driver: 16x16, 4 bit, due meta' della regione."""
    h = region_bits // 2                         # RGN_FRAC(1,2)
    xoff = [4, 0, h + 4, h + 0,
            12, 8, h + 12, h + 8,
            20, 16, h + 20, h + 16,
            28, 24, h + 28, h + 24]
    yoff = STEP(16, 0, 32)
    return [0, 1, 2, 3], xoff, yoff, 32 * 16


# --------------------------------------------------------------- tavolozza --
# terracre_state::palette(), riga per riga. pal4bit(x) = (x << 4) | x.
def pal4bit(x):
    x &= 0x0f
    return (x << 4) | x


def rgb565(r, g, b):
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)


def build_cmap(prom):
    indirect = []
    for i in range(0x100):
        r = pal4bit(prom[i + 0x000])
        g = pal4bit(prom[i + 0x100])
        b = pal4bit(prom[i + 0x200])
        indirect.append(rgb565(r, g, b))
    lut = prom[0x300:0x400]          # color_prom += 0x300

    pens = [0] * (0x10 + 0x100 + 0x1000)
    # characters use colors 0-0x0f
    for i in range(0x10):
        pens[i] = indirect[i]
    # background tiles use colors 0xc0-0xff in four banks
    for i in range(0x100):
        sh = 2 if (i & 0x08) else 0
        ctab = 0xc0 | (i & 0x0f) | ((i >> sh) & 0x30)
        pens[0x10 + i] = indirect[ctab]
    # sprites use colors 128-191 in four banks
    for i in range(0x1000):
        sh = 2 if (i & 0x80) else 4
        ctab = 0x80 | ((i << sh) & 0x30) | (lut[i >> 4] & 0x0f)
        i_swapped = ((i & 0x0f) << 8) | ((i & 0xff0) >> 4)
        pens[0x110 + i_swapped] = indirect[ctab]

    out = bytearray()
    for p in pens:
        out += bytes((p & 0xFF, p >> 8))            # little-endian (P4 nativo)
    return out


def build(zip_path):
    with zipfile.ZipFile(zip_path) as z:
        nomi = _nomi(z)
        code = bytearray(MAIN_SIZE)
        for spec in ROM_MAIN_EVEN + ROM_MAIN_ODD:
            data = read_rom(z, nomi, spec)
            base = spec[3] & ~1
            par = spec[3] & 1
            for k, v in enumerate(data):
                code[base + 2 * k + par] = v
        snd  = carica(z, nomi, ROM_SND, SND_SIZE)
        rfg  = carica(z, nomi, ROM_FG,  0x2000)
        rbg  = carica(z, nomi, ROM_BG,  0x10000)
        rspr = carica(z, nomi, ROM_SPR, 0x10000)
        prom = carica(z, nomi, ROM_PROM, 0x400)
        pbnk = carica(z, nomi, ROM_PALBANK, 0x100)

    n_fg  = len(rfg) * 8 // FG_INC                 # 256
    n_bg  = len(rbg) * 8 // BG_INC                 # 1024
    sp_planes, sp_x, sp_y, sp_inc = sprite_layout(len(rspr) * 8)
    n_spr = (len(rspr) * 8 // 2) // sp_inc         # 512
    print("  decodifica: %d tile 8x8, %d tile 16x16, %d sprite 16x16" % (n_fg, n_bg, n_spr))

    fg  = decode(rfg,  n_fg,  8, 8,   FG_PLANES, FG_XOFF, FG_YOFF, FG_INC)
    bg  = decode(rbg,  n_bg,  16, 16, BG_PLANES, BG_XOFF, BG_YOFF, BG_INC)
    spr = decode(rspr, n_spr, 16, 16, sp_planes, sp_x, sp_y, sp_inc)

    return {"code.bin":    bytes(code),
            "snd.bin":     bytes(snd),
            "fg.bin":      bytes(fg),
            "bg.bin":      bytes(bg),
            "spr.bin":     bytes(spr),
            "cmap.bin":    bytes(build_cmap(prom)),
            "palbank.bin": bytes(pbnk)}


def main():
    args = sys.argv[1:]
    verifica = "--verifica" in args
    args = [a for a in args if not a.startswith("--")]
    zip_path = args[0] if args else _os.path.join("ROMS", "terracre.zip")
    if not _os.path.isfile(zip_path):
        raise SystemExit("ERRORE: non trovo '%s'." % zip_path)

    print("TERRA CRESTA (Nichibutsu 1985) - set 'terracre'")
    print("zip: %s" % zip_path)
    files = build(zip_path)

    if verifica:
        ok = diversi = mancanti = 0
        for name, data in files.items():
            p = _os.path.join(OUT_DIR, name)
            if not _os.path.isfile(p):
                print("  MANCA     %-12s" % name); mancanti += 1; continue
            if open(p, "rb").read() == data:
                print("  identico  %-12s %8d byte" % (name, len(data))); ok += 1
            else:
                print("  DIVERSO   %-12s" % name); diversi += 1
        print("VERIFICA: %d identici, %d diversi, %d mancanti" % (ok, diversi, mancanti))
        return 0 if (diversi == 0 and mancanti == 0) else 1

    if not _os.path.isdir(OUT_DIR):
        _os.makedirs(OUT_DIR)
    tot = 0
    for name, data in files.items():
        with open(_os.path.join(OUT_DIR, name), "wb") as f:
            f.write(data)
        print("  scritto   %-12s %8d byte" % (name, len(data)))
        tot += len(data)
    print("TOTALE: %d byte (%.2f MB) in %s" % (tot, tot / 1048576.0, OUT_DIR))
    print("Copiare la cartella 'terracre' nella radice della microSD.")
    return 0


if __name__ == "__main__":
    sys.exit(main())

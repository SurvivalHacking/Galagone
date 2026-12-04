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
# romconv_toki.py — TOKI (TAD Corporation, 1989) da toki.zip -> SD
#
# Set ROM: **toki** (World set 1), il parent. 15 file su 15 verificati contro
# ROM_START(toki) di src/mame/seibu/toki.cpp.
# ⛔ NON i bootleg `tokib`/`jujub`: quelli hanno un sonoro completamente diverso
#    (niente SEI80BU, MSM5205 al posto dell'OKI) e sarebbero un altro porting.
#
# HARDWARE
#   68000 @ 10 MHz (20 MHz / 2)              <- Musashi, gia' in casa
#   Z80 @ 3,579545 MHz con ROM cifrata SEI80BU
#   YM3812 @ 3,579545 + OKI MSM6295 @ 1 MHz / 132 (pin 7 alto)
#   video 256x224 ORIZZONTALE (MAME ROT0), palette xBGR444 da 1024 colori
#
# ⭐⭐ IL MOTIVO PER CUI QUESTO PORTING E' CORTO: il **modulo sonoro Seibu** e'
# lo STESSO di Raiden — stesso Z80, stesso SEI80BU, stesso YM3812, stesso OKI
# agli stessi clock. Cambia solo la CPU principale (68000 invece di due V30) e
# il video. Vedi raiden.cpp: il blocco del sonoro si trascrive quasi verbatim.
#
# DUE DIFFERENZE DA RAIDEN, prese dalla fonte e non dedotte:
#   1. **Il SEI80BU cifra solo i primi 8 KB** (`seibu_sound_init(0, 0x2000, …)`
#      in FBNeo; in MAME `map(0x0000,0x1fff).r(sei80bu…)`). Il banco a
#      0x8000-0xFFFF e' in CHIARO, sia per i dati sia per gli opcode
#      (`toki_audio_opcodes_map`: `bankr`, non sei80bu). In Raiden invece il
#      custom copriva tutto lo spazio. Da cui: `sndop.bin` e' di soli 8 KB.
#   2. **La ROM dei campioni OKI ha le linee di indirizzo rimescolate**
#      (init_toki di MAME / DrvInit di FBNeo): i bit 13-14-15 vanno permutati
#      in 13,14,15 -> 15,14,13. Tre righe, ma senza il gioco non ha voce.
#
# COSA PRODUCE (in "DA COPIARE SU SD/toki/"):
#   code.bin    384 KB  ROM 68000, big-endian, gia' interlacciata
#   snd.bin     128 KB  Z80: primi 8 KB DECIFRATI (dati), banco in chiaro
#   sndop.bin     8 KB  Z80: gli stessi 8 KB decifrati come OPCODE
#   chars.bin   256 KB  caratteri 8x8   GIA' DECODIFICATI (1 byte/pixel)
#   spr.bin       2 MB  sprite 16x16    idem
#   bg1.bin       1 MB  tile fondo 1    idem
#   bg2.bin       1 MB  tile fondo 2    idem
#   oki.bin     128 KB  campioni, con le linee di indirizzo gia' rimesse a posto
#   totale: 4,73 MB
#
# ⭐ PERCHE' QUI LA GRAFICA SI SPEDISCE GIA' DECODIFICATA (e in Raiden no):
# il formato di Toki e' a **4 PIANI DI BIT separati**, quindi ogni pixel costa
# quattro estrazioni di bit da quattro punti diversi — sono 4,5 milioni di pixel,
# cioe' ~18 milioni di estrazioni al caricamento. In Raiden invece bastava
# spacchettare dei nibble, che e' un decimo del lavoro. Sulla SD ci sono 9 GB
# liberi: si spendono 2 MB in piu' e si toglie un secondo di attesa a ogni
# avvio. ⚠️ In PSRAM occupano uguale nei due casi.
#
# Uso:  python romconv_toki.py [percorso/toki.zip]
# ============================================================================
import sys, zipfile

OUT_DIR    = _os.path.join("DA COPIARE SU SD", "toki")
VERIFY_DIR = "_verify_gfx"

# (nome nello zip, dimensione, CRC32) — da ROM_START(toki)
ROM_68K = [("6e.m10", 0x20000, 0x94015d91),    # byte PARI  (alto, big-endian)
           ("4e.k10", 0x20000, 0x531bd3ef),    # byte DISPARI
           ("5.m12",  0x10000, 0xd6a82808),    # a 0x40000, pari
           ("3.k12",  0x10000, 0xa01a5b10)]    #             dispari
ROM_Z80 = [("8.m3",   0x02000, 0x6c87c4c5),    # a 0x00000, CIFRATA
           ("7.m7",   0x10000, 0xa67969c4)]    # a 0x10000, banco in chiaro
ROM_CHR = [("1.c5",   0x10000, 0x8aa964a2),
           ("2.c3",   0x10000, 0x86e87e48)]
ROM_SPR = [("toki_obj1.c20", 0x80000, 0xa27a80ba),
           ("toki_obj2.c22", 0x80000, 0xfa687718)]
ROM_BG1 =  ("toki_bk1.cd8",  0x80000, 0xfdaa5f4b)
ROM_BG2 =  ("toki_bk2.ef8",  0x80000, 0xd86ac664)
ROM_OKI =  ("9.m1",          0x20000, 0xae7a6b8b)

CODE_SIZE = 0x60000
SND_SIZE  = 0x20000


def read_rom(z, spec):
    name, ln, crc = spec
    try:
        info = z.getinfo(name)
    except KeyError:
        sys.exit(f"ERRORE: manca '{name}' nello zip. Serve il set 'toki' (World set 1).")
    if info.CRC != crc:
        sys.exit(f"ERRORE: CRC di '{name}' = {info.CRC:08X}, atteso {crc:08X}.\n"
                 f"        Set sbagliato: serve 'toki' (World set 1), non un bootleg.")
    data = z.read(name)
    if len(data) != ln:
        sys.exit(f"ERRORE: '{name}' e' {len(data)} byte, attesi {ln}")
    return data


# ======================================================== cifratura del Z80
# SEI80BU: identico in MAME (sei80bu.cpp) e FBNeo (seibusnd.cpp), gia' usato per
# Raiden. Produce DUE flussi diversi dallo stesso byte: dati e opcode.
def _bit(a, n): return (a >> n) & 1


def _bitswap8(v, *order):
    r = 0
    for i, b in enumerate(order):
        if v & (1 << b):
            r |= 1 << (7 - i)
    return r


def sei80bu_data(a, src):
    if _bit(a, 9) & _bit(a, 8):                        src ^= 0x80
    if _bit(a, 11) & _bit(a, 4) & _bit(a, 1):          src ^= 0x40
    if _bit(a, 11) & (~_bit(a, 8) & 1) & _bit(a, 1):   src ^= 0x04
    if _bit(a, 13) & (~_bit(a, 6) & 1) & _bit(a, 4):   src ^= 0x02
    if (~_bit(a, 11) & 1) & _bit(a, 9) & _bit(a, 2):   src ^= 0x01
    if _bit(a, 13) & _bit(a, 4):  src = _bitswap8(src, 7, 6, 5, 4, 3, 2, 0, 1)
    if _bit(a, 8) & _bit(a, 4):   src = _bitswap8(src, 7, 6, 5, 4, 2, 3, 1, 0)
    return src


def sei80bu_opcode(a, src):
    if _bit(a, 9) & _bit(a, 8):                        src ^= 0x80
    if _bit(a, 11) & _bit(a, 4) & _bit(a, 1):          src ^= 0x40
    if (~_bit(a, 13) & 1) & _bit(a, 12):               src ^= 0x20
    if (~_bit(a, 6) & 1) & _bit(a, 1):                 src ^= 0x10
    if (~_bit(a, 12) & 1) & _bit(a, 2):                src ^= 0x08
    if _bit(a, 11) & (~_bit(a, 8) & 1) & _bit(a, 1):   src ^= 0x04
    if _bit(a, 13) & (~_bit(a, 6) & 1) & _bit(a, 4):   src ^= 0x02
    if (~_bit(a, 11) & 1) & _bit(a, 9) & _bit(a, 2):   src ^= 0x01
    if _bit(a, 13) & _bit(a, 4):  src = _bitswap8(src, 7, 6, 5, 4, 3, 2, 0, 1)
    if _bit(a, 8) & _bit(a, 4):   src = _bitswap8(src, 7, 6, 5, 4, 2, 3, 1, 0)
    if _bit(a, 12) & _bit(a, 9):  src = _bitswap8(src, 7, 6, 4, 5, 3, 2, 1, 0)
    if _bit(a, 11) & (~_bit(a, 6) & 1): src = _bitswap8(src, 6, 7, 5, 4, 3, 2, 1, 0)
    return src


# ======================================================== decodifica grafica
# GfxDecode() di FBNeo (e gfx_layout di MAME): per ogni pixel si prendono 4 bit
# da quattro posizioni date da `plane`, `xoff` e `yoff`, contate in BIT.
def gfx_decode(src, n_tiles, w, h, planes, xoff, yoff, modulo):
    dst = bytearray(n_tiles * w * h)
    o = 0
    for c in range(n_tiles):
        base = c * modulo
        for y in range(h):
            yb = base + yoff[y]
            for x in range(w):
                px = 0
                for p, pl in enumerate(planes):
                    b = yb + pl + xoff[x]
                    px |= ((src[b >> 3] >> (7 - (b & 7))) & 1) << (len(planes) - 1 - p)
                dst[o] = px
                o += 1
    return bytes(dst)


def step(start, n, inc):
    return [start + i * inc for i in range(n)]


# gli offset di d_toki.cpp, trascritti
PLANE_CHR = [4096 * 16 * 8 + 0, 4096 * 16 * 8 + 4, 0, 4]
PLANE_TIL = [2 * 4, 3 * 4, 0 * 4, 1 * 4]
XOFF_CHR  = step(3, 4, -1) + step(11, 4, -1)
YOFF_CHR  = step(0, 8, 16)
XOFF_TIL  = step(3, 4, -1) + step(19, 4, -1) + step(64 * 8 + 3, 4, -1) + step(64 * 8 + 16 + 3, 4, -1)
YOFF_TIL  = step(0, 16, 32)


# ---------------------------------------------------------------- anteprime
FAKE_PAL = [(0, 0, 0), (60, 60, 90), (90, 90, 130), (120, 120, 160),
            (150, 150, 190), (180, 180, 220), (210, 210, 240), (255, 255, 255),
            (80, 30, 30), (140, 50, 40), (200, 80, 40), (240, 140, 40),
            (40, 90, 40), (60, 140, 60), (90, 190, 90), (255, 240, 160)]


def dump_tiles(path, pixels, tw, th, n, cols, trasp=None):
    try:
        from PIL import Image
    except ImportError:
        print("  (PIL assente: niente anteprime)")
        return
    rows = (n + cols - 1) // cols
    im = Image.new("RGB", (cols * (tw + 1) + 1, rows * (th + 1) + 1), (25, 25, 35))
    px = im.load()
    per = tw * th
    for t in range(n):
        gx, gy = 1 + (t % cols) * (tw + 1), 1 + (t // cols) * (th + 1)
        for y in range(th):
            for x in range(tw):
                v = pixels[t * per + y * tw + x] & 15
                px[gx + x, gy + y] = (0, 0, 0) if (trasp is not None and v == trasp) else FAKE_PAL[v]
    _os.makedirs(VERIFY_DIR, exist_ok=True)
    im.save(_os.path.join(VERIFY_DIR, path))
    print(f"  anteprima {VERIFY_DIR}/{path}")


# ---------------------------------------------------------------------- main
def main():
    zip_path = sys.argv[1] if len(sys.argv) > 1 else _os.path.join("ROMS", "toki.zip")
    if not _os.path.isfile(zip_path):
        sys.exit(f"ERRORE: non trovo {zip_path}")
    z = zipfile.ZipFile(zip_path)
    _os.makedirs(OUT_DIR, exist_ok=True)
    print(f"toki.zip: {zip_path}")

    # ---- 68000 -------------------------------------------------------------
    # ⚠️ ORDINE DEI BYTE. MAME (region big-endian del 68000) mette "6e.m10" a
    # offset PARI e "4e.k10" a offset DISPARI; FBNeo li scrive al contrario
    # perche' il suo Sek tiene le ROM scambiate. Musashi legge big-endian
    # (m[a]<<8 | m[a+1]), quindi vale la disposizione di MAME.
    # ⭐ Non e' una deduzione: si verifica sul VETTORE DI RESET del 68000, che
    # sta nelle prime 8 byte — SSP e PC iniziali. Se l'ordine fosse sbagliato
    # uscirebbero due numeri senza senso.
    r6, r4, r5, r3 = (read_rom(z, s) for s in ROM_68K)
    code = bytearray(CODE_SIZE)
    code[0x00000:0x40000:2] = r6
    code[0x00001:0x40000:2] = r4
    code[0x40000:0x60000:2] = r5
    code[0x40001:0x60000:2] = r3
    ssp = int.from_bytes(code[0:4], "big")
    pc  = int.from_bytes(code[4:8], "big")
    print(f"  vettore di reset: SSP={ssp:06X}  PC={pc:06X}")
    if not (0x060000 <= ssp <= 0x070000 and pc < CODE_SIZE):
        sys.exit("ERRORE: vettore di reset assurdo -> l'ordine dei byte del 68000 e' sbagliato.\n"
                 f"        SSP dovrebbe stare nella RAM (0x060000-0x06FFFF) e PC dentro la ROM (<0x{CODE_SIZE:X}).")

    # ---- Z80 ---------------------------------------------------------------
    z8, z7 = (read_rom(z, s) for s in ROM_Z80)
    snd = bytearray(SND_SIZE)
    snd[0x00000:0x02000] = z8
    snd[0x10000:0x20000] = z7
    sndop = bytearray(0x2000)
    for i in range(0x2000):
        s = snd[i]
        sndop[i] = sei80bu_opcode(i, s)
        snd[i]   = sei80bu_data(i, s)

    # ---- grafica -----------------------------------------------------------
    print("decodifica grafica (4 piani di bit -> 1 byte per pixel):")
    chr_raw = bytearray(0x20000)
    c1, c2 = (read_rom(z, s) for s in ROM_CHR)
    chr_raw[0x00000:0x10000] = c1
    chr_raw[0x10000:0x20000] = c2
    chars = gfx_decode(chr_raw, 4096, 8, 8, PLANE_CHR, XOFF_CHR, YOFF_CHR, 0x080)
    print(f"  caratteri : {len(chars):8d} byte")

    spr_raw = bytearray(0x100000)
    s1, s2 = (read_rom(z, s) for s in ROM_SPR)
    spr_raw[0x00000:0x80000] = s1
    spr_raw[0x80000:0x100000] = s2
    spr = gfx_decode(spr_raw, 8192, 16, 16, PLANE_TIL, XOFF_TIL, YOFF_TIL, 0x400)
    print(f"  sprite    : {len(spr):8d} byte")

    bg1 = gfx_decode(read_rom(z, ROM_BG1), 4096, 16, 16, PLANE_TIL, XOFF_TIL, YOFF_TIL, 0x400)
    print(f"  fondo 1   : {len(bg1):8d} byte")
    bg2 = gfx_decode(read_rom(z, ROM_BG2), 4096, 16, 16, PLANE_TIL, XOFF_TIL, YOFF_TIL, 0x400)
    print(f"  fondo 2   : {len(bg2):8d} byte")

    # ---- OKI: linee di indirizzo rimescolate -------------------------------
    # init_toki(): rom[i] = buffer[bitswap24(i, …, 13,14,15, 12, …)], cioe' i
    # bit 13/14/15 dell'INDIRIZZO vanno letti nell'ordine 15,14,13.
    oki_raw = read_rom(z, ROM_OKI)
    oki = bytearray(0x20000)
    for i in range(0x20000):
        j = (i & ~0xE000) | ((i >> 2) & 0x2000) | (i & 0x4000) | ((i << 2) & 0x8000)
        oki[i] = oki_raw[j]
    print(f"  campioni OKI: linee di indirizzo 13/14/15 rimesse a posto")

    # ---- scrittura ---------------------------------------------------------
    files = (("code.bin", bytes(code)), ("snd.bin", bytes(snd)), ("sndop.bin", bytes(sndop)),
             ("chars.bin", chars), ("spr.bin", spr), ("bg1.bin", bg1), ("bg2.bin", bg2),
             ("oki.bin", bytes(oki)))
    print("scrittura:")
    for name, data in files:
        with open(_os.path.join(OUT_DIR, name), "wb") as f:
            f.write(data)
        print(f"  {name:10s} {len(data):8d} byte")
    tot = sum(len(d) for _, d in files)
    print(f"  TOTALE     {tot:8d} byte  ({tot/1048576:.2f} MB)  in {OUT_DIR}/")

    # ---- anteprime ---------------------------------------------------------
    # ⭐ Il colore 15 e' il trasparente (Render*_Mask con 0x0f in d_toki.cpp):
    # nelle anteprime si annerisce, altrimenti si vede un blocco pieno.
    dump_tiles("toki_chars.png", chars, 8, 8, 256, 32, trasp=15)
    dump_tiles("toki_spr.png",   spr,  16, 16, 128, 16, trasp=15)
    dump_tiles("toki_bg1.png",   bg1,  16, 16, 128, 16)
    dump_tiles("toki_bg2.png",   bg2,  16, 16, 128, 16, trasp=15)


if __name__ == "__main__":
    main()

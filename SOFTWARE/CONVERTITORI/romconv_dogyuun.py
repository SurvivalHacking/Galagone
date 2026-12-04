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
# romconv_dogyuun.py — DOGYUUN (Toaplan 1992) da dogyuun.zip -> SD
#
# Hardware TP-022: 68000 a 16 MHz + **NEC V25 CIFRATO** (TS-002-MACH) + **DUE**
# GP9001 + YM2151 + MSM6295. Schermo 320x240 verticale (ROT270).
# Fonti: MAME `src/mame/toaplan/dogyuun.cpp`, FBNeo `d_dogyuun.cpp`
# + `toaplan.cpp` (ToaLoadGP9001Tiles).
#
# ⛔⛔ NON E' «BATSUGUN CON ALTRE ROM». E' la stessa famiglia, ma quasi ogni
# costante e' diversa, e sono proprio quelle che non danno nessun errore e
# rompono in silenzio ([[feedback_costante_del_primo_caso]]). Le differenze che
# toccano QUESTO script:
#
#   |                    | BATSUGUN            | DOGYUUN               |
#   |--------------------|---------------------|-----------------------|
#   | grafica del chip 0 | 4 MB (4 file)       | **2 MB (2 file)**     |
#   | grafica del chip 1 | 2 MB (2 file)       | **4 MB (2 file)**     |
#   | ordine dei byte    | ROM_LOAD            | **ROM_LOAD16_WORD_SWAP** |
#   | decodifica tile    | nSwap = 0           | **nSwap = 2**         |
#
# ⭐ Le due misure della grafica sono **SCAMBIATE** fra i due giochi. E' il caso
# da manuale: un `4 MB` rimasto scritto dentro darebbe letture fuori dal buffer
# sul chip 0 e meta' grafica mancante sul chip 1, senza un solo errore.
#
# ⭐⭐ L'ORDINE DEI BYTE, e perche' non si tocca l'interlacciamento.
# In MAME le ROM grafiche di Dogyuun sono ROM_LOAD16_WORD_SWAP (Batsugun no).
# In FBNeo lo scambio non si fa in lettura: si fa nella DECODIFICA, passando
# `bSwap = true` a ToaLoadGP9001Tiles, che dentro diventa `nSwap = 2` e scambia
# a coppie i quattro piani del gruppo. Il risultato e' identico e
# l'interlacciamento resta quello di Batsugun.
#   piani con nSwap=0 (Batsugun): bit0<-p0  bit1<-p2  bit2<-p1  bit3<-p3
#   piani con nSwap=2 (Dogyuun):  bit0<-p2  bit1<-p0  bit2<-p3  bit3<-p1
#
# Set: **dogyuun** (World). Tutti e 6 i CRC verificati contro ROM_START(dogyuun)
# di MAME e dogyuunRomDesc[] di FBNeo: coincidono.
#
# ⭐ Come su Batsugun il V25 **non ha una ROM**: il programma glielo scrive
#    dentro il 68000. Qui pero' e' **CIFRATO** — la tabella di decifratura
#    (`nitro_decryption_table`) sta nel FIRMWARE, non qui: non e' un dato delle
#    ROM, e' un pezzo del chip.
#
# COSA PRODUCE (in "DA COPIARE SU SD/dogyuun/"), 6,94 MB in tutto:
#   code.bin    512 KB  68000 big-endian (ROM_LOAD16_WORD_SWAP -> byteswap)
#   gp0.bin       2 MB  grafica GP9001 #0, interlacciata e decodificata
#   gp1.bin       4 MB  grafica GP9001 #1, idem
#   oki.bin     256 KB  campioni ADPCM del MSM6295
#   attr0.bin    64 KB  opacita' per tile 8x8 di gp0.bin
#   attr1.bin   128 KB  idem per gp1.bin
#
# Uso:  python romconv_dogyuun.py [percorso/dogyuun.zip]
# ============================================================================
import sys, zipfile, zlib, struct

OUT_DIR    = _os.path.join("DA COPIARE SU SD", "dogyuun")
VERIFY_DIR = "_verify_gfx"

ROM_PRG = ("tp022_01.r16", 0x080000, 0x79eb2429)   # 68000, WORD_SWAP
ROM_OKI = ("tp022_2.w30",  0x040000, 0x043271b3)   # campioni MSM6295

# GP9001 #0 (2 MB): una sola coppia (byte pari, byte dispari)
ROM_GP0 = [(("tp022_3.w92", 0x100000, 0x191b595f),
            ("tp022_4.w93", 0x100000, 0xd58d29ca))]

# GP9001 #1 (4 MB): una sola coppia, ma file da 2 MB l'uno
ROM_GP1 = [(("tp022_5.w16", 0x200000, 0xd4c1db45),
            ("tp022_6.w17", 0x200000, 0xd48dc74f))]

GP0_SIZE = 0x200000        # ⚠️ 2 MB — su Batsugun era il chip 1 ad averli
GP1_SIZE = 0x400000        # ⚠️ 4 MB — su Batsugun era il chip 0 ad averli
NSWAP    = 2               # ⚠️ bSwap=true in ToaLoadGP9001Tiles (Batsugun: 0)


def check(z, name, size, crc):
    try:
        info = z.getinfo(name)
    except KeyError:
        sys.exit(f"ERRORE: manca '{name}' nello zip (serve il set 'dogyuun' World)")
    if info.file_size != size:
        sys.exit(f"ERRORE: '{name}' e' {info.file_size} byte, attesi {size}")
    if info.CRC != crc:
        sys.exit(f"ERRORE: CRC di '{name}' = {info.CRC:08X}, atteso {crc:08X}.\n"
                 f"        Set sbagliato: serve 'dogyuun' (World), non dogyuuna/dogyuunt.")
    return z.read(name)


def byteswap(data):
    out = bytearray(data)
    out[0::2], out[1::2] = data[1::2], data[0::2]
    return bytes(out)


def interleave(pairs):
    """ToaLoadGP9001Tiles: byte PARI dal primo file, DISPARI dal secondo."""
    import numpy as np
    blocks = []
    for even, odd in pairs:
        out = np.empty(len(even) + len(odd), dtype=np.uint8)
        out[0::2] = np.frombuffer(even, dtype=np.uint8)
        out[1::2] = np.frombuffer(odd,  dtype=np.uint8)
        blocks.append(out)
    return np.concatenate(blocks)


def decode_tiles(a, nswap):
    """toaplan.cpp:65-84, trascritta alla lettera e vettorizzata.
    `nswap` e' 0 o 2 e XORa l'indice del piano: e' il modo in cui FBNeo rende
    lo scambio di byte delle ROM WORD_SWAP."""
    import numpy as np
    g = a.reshape(-1, 4)
    p = [g[:, 0 ^ nswap], g[:, 1 ^ nswap], g[:, 2 ^ nswap], g[:, 3 ^ nswap]]
    out = np.empty_like(g)
    for n in range(4):
        m = 7 - (n << 1)
        lo = (((p[0] >> m) & 1)
              | (((p[2] >> m) & 1) << 1)
              | (((p[1] >> m) & 1) << 2)
              | (((p[3] >> m) & 1) << 3))
        hi = (((p[0] >> (m - 1)) & 1) << 4)
        hi |= (((p[2] >> (m - 1)) & 1) << 5)
        hi |= (((p[1] >> (m - 1)) & 1) << 6)
        hi |= (((p[3] >> (m - 1)) & 1) << 7)
        out[:, n] = lo | hi
    return out.reshape(-1)


def tile_attrib(a):
    """ToaInitGP9001: 0 = tutto trasparente, 1 = con trasparenza, 9 = opaco."""
    import numpy as np
    t = a.reshape(-1, 32)
    trasparente = (t == 0).all(axis=1)
    solido = ((t & 0xF0) != 0).all(axis=1) & ((t & 0x0F) != 0).all(axis=1)
    attr = np.ones(t.shape[0], dtype=np.uint8)
    attr[solido] = 9
    attr[trasparente] = 0
    return attr


def expand(a):
    import numpy as np
    out = np.empty(a.size * 2, dtype=np.uint8)
    out[0::2], out[1::2] = a & 15, a >> 4
    return out


def dump_sheet(path, px, first_tile16, n_tiles16, cols, titolo):
    try:
        from PIL import Image
    except ImportError:
        print("  (PIL assente: salto i PNG di verifica)")
        return
    import numpy as np
    rows = (n_tiles16 + cols - 1) // cols
    img = np.zeros((rows * 16, cols * 16), dtype=np.uint8)
    usati = 0
    for k in range(n_tiles16):
        base = (first_tile16 + k) * 4 * 64
        if base + 256 > px.size:
            break
        q = [px[base + i * 64: base + (i + 1) * 64].reshape(8, 8) for i in range(4)]
        blocco = np.zeros((16, 16), dtype=np.uint8)
        blocco[0:8, 0:8], blocco[0:8, 8:16] = q[0], q[1]
        blocco[8:16, 0:8], blocco[8:16, 8:16] = q[2], q[3]
        if blocco.max():
            usati += 1
        ty, tx = (k // cols) * 16, (k % cols) * 16
        img[ty:ty + 16, tx:tx + 16] = blocco
    Image.fromarray((img.astype(np.uint16) * 255 // 15).astype(np.uint8)).save(path)
    print(f"  {path}: {n_tiles16} {titolo}, {usati} non vuoti")


def main():
    zip_path = sys.argv[1] if len(sys.argv) > 1 else _os.path.join("ROMS", "dogyuun.zip")
    if not _os.path.isfile(zip_path):
        sys.exit(f"ERRORE: zip non trovato: {zip_path}")
    print(f"Sorgente: {zip_path}\n")
    _os.makedirs(OUT_DIR, exist_ok=True)
    _os.makedirs(VERIFY_DIR, exist_ok=True)
    z = zipfile.ZipFile(zip_path)

    print("ROM (6 CRC verificati contro MAME dogyuun.cpp e FBNeo d_dogyuun.cpp):")

    code = byteswap(check(z, *ROM_PRG))
    ssp, pc = struct.unpack(">II", code[0:8])
    print(f"  code.bin  {len(code):8d} byte   vettore RESET: SSP={ssp:08X} PC={pc:08X}", end="")
    # ⚠️ La work RAM di Dogyuun e' 0x100000-0x103FFF (16 KB), non 64 come
    #    Batsugun: lo stack parte quindi da 0x104000, non da 0x110000.
    if not (0x100000 < ssp <= 0x104000) or pc >= 0x80000:
        sys.exit("\n  <-- NON e' il vettore atteso: lo scambio dei byte e' sbagliato!")
    print("  (SSP in cima alla RAM 0x100000-0x103FFF, PC nella ROM: OK)")

    def build(pairs, size, nome):
        letti = [(check(z, *e), check(z, *o)) for e, o in pairs]
        raw = interleave(letti)
        if raw.size != size:
            sys.exit(f"ERRORE: {nome} e' {raw.size} byte, attesi {size}")
        dec = decode_tiles(raw, NSWAP)
        attr = tile_attrib(dec)
        n0 = int((attr == 0).sum()); n1 = int((attr == 1).sum()); n9 = int((attr == 9).sum())
        print(f"  {nome}   {dec.size:8d} byte   {attr.size} tile 8x8: "
              f"{n0} vuoti, {n1} con trasparenza, {n9} opachi")
        return dec, attr

    gp0, attr0 = build(ROM_GP0, GP0_SIZE, "gp0.bin")
    gp1, attr1 = build(ROM_GP1, GP1_SIZE, "gp1.bin")

    oki = check(z, *ROM_OKI)
    print(f"  oki.bin   {len(oki):8d} byte   (campioni ADPCM MSM6295)")

    files = [("code.bin", code), ("gp0.bin", gp0.tobytes()), ("gp1.bin", gp1.tobytes()),
             ("oki.bin", oki), ("attr0.bin", attr0.tobytes()), ("attr1.bin", attr1.tobytes())]
    print("\nScrittura:")
    tot = 0
    for nm, data in files:
        with open(_os.path.join(OUT_DIR, nm), "wb") as f:
            f.write(data)
        tot += len(data)
        print(f"  {_os.path.join(OUT_DIR, nm):42s} {len(data):9d} byte  "
              f"CRC32 {zlib.crc32(data) & 0xFFFFFFFF:08X}")

    print("\nFogli PNG di verifica (guardare le FORME, non i colori):")
    dump_sheet(_os.path.join(VERIFY_DIR, "dogyuun_gp0.png"),
               expand(gp0), 0, 256, 16, "tile 16x16 del GP9001 #0")
    dump_sheet(_os.path.join(VERIFY_DIR, "dogyuun_gp1.png"),
               expand(gp1), 0, 256, 16, "tile 16x16 del GP9001 #1")
    dump_sheet(_os.path.join(VERIFY_DIR, "dogyuun_gp1b.png"),
               expand(gp1), 4096, 256, 16, "tile 16x16 del GP9001 #1 (da 4096)")

    print(f"\nFatto. Totale su SD: {tot} byte ({tot/1024/1024:.2f} MB)")
    print(f"Copiare la cartella '{OUT_DIR}' in /dogyuun/ sulla SD.")


if __name__ == "__main__":
    main()

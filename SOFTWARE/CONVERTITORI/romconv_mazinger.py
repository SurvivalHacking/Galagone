#!/usr/bin/env python3

# --- ancoraggio alla RADICE DEL PROGETTO ------------------------------------
# Questo script usa percorsi relativi ("DA COPIARE SU SD/", "_verify_gfx/").
# Ne esiste una copia in "ROM CONVERTER PY/": senza questo blocco, lanciato da
# li' scriverebbe gli output nella sottocartella. Ci si sposta sulla cartella
# che contiene GALAGONE.ino, cosi' il comportamento e' identico da entrambe.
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
# romconv_mazinger.py — MAZINGER Z (Banpresto/Cave 1994) da mazinger.zip -> SD
#
# ⛔⛔ ATTENZIONE: **NON e' un gioco NEO GEO**. Il nome tradisce: `mazinger.zip`
# e' hardware **CAVE 1a generazione** (MAME `src/mame/atlus/cave.cpp`,
# FBNeo `src/burn/drv/cave/d_mazinger.cpp`): 68000 a 16 MHz + Z80 a 4 MHz +
# YM2203 + MSM6295, schermo **384x240 ROT90** (verticale), EEPROM 93C46.
# Va quindi nel sottomenu **GIOCHI ARCADE**, non in NEO GEO, e vuole un
# emulatore nuovo (il video Cave: 2 tilemap + sprite con zoom).
#
# Set: **mazinger** (World). Tutti e 9 i CRC verificati contro ROM_START(mazinger)
# di MAME (macro ROMS_MAZINGER) e contro mazingerRomDesc[] di FBNeo: coincidono.
#
# COSA PRODUCE (in "DA COPIARE SU SD/mazinger/"), 9,63 MB in tutto:
#   code.bin    1 MB    68000 **big-endian**: 0x00000-0x7FFFF = "maincpu"
#                       (mappata a 0x000000), 0x80000-0xFFFFF = "user1"
#                       (mappata a 0xD00000). Entrambe le ROM sono
#                       ROM_LOAD16_WORD_SWAP -> byte scambiati a coppie.
#   snd.bin   128 KB    Z80: 0x0000-0x3FFF fisso, 0x4000-0x7FFF a banchi (8)
#   spr.bin     4 MB    sprite **GIA' DESCRAMBLATI** (vedi sotto), ancora
#                       compattati a 2 pixel per byte
#   l0.bin      2 MB    tile del layer 0, grezzi (2 pixel per byte)
#   l1.bin      2 MB    tile del layer 1, **gia' rimpaccati** come fa FBNeo
#   oki.bin   512 KB    campioni ADPCM del MSM6295
#   eeprom.bin  128 B   contenuto di fabbrica della EEPROM 93C46 (regione World).
#                       ⚠️ NON e' facoltativo: FBNeo lo carica come `DefEEPROM` e
#                       lo usa se la EEPROM salvata non c'e'. Stessa faccenda di
#                       `sram.bin` per Metal Slug 2.
#
# ⭐ COSA FA IL FIRMWARE (una volta, dopo la lettura da SD), non questo script:
#   spr.bin 4 MB -> 8 MB   NibbleSwap1: byte b -> (b & 15), (b >> 4)
#   l0.bin  2 MB -> 4 MB   NibbleSwap2: byte b -> (b >> 4), (b & 15)   [ordine
#                          INVERTITO rispetto agli sprite: e' cosi' in FBNeo]
#   l1.bin  2 MB           si copia com'e' in un buffer da 4 MB (il resto a zero)
# Dopo l'espansione c'e' **un pixel per byte**: sprite = tile 16x16 da 256 byte
# (`address << 8` in cave_sprite.cpp), tile = 8x8 da 64 byte (`nTileNumber << 6`
# in cave_tile.cpp). L'espansione sta sul device perche' costa niente e tiene la
# SD a 9,63 MB invece di 15,6 — stessa scelta di romconv_strider.py con gfx.bin.
#
# ⭐⭐ LO SCRAMBLE DEGLI SPRITE, verificato su DUE fonti indipendenti
# La ROM sprite di Mazinger Z ha le linee di indirizzo rimescolate sulla scheda.
# La stessa identica formula compare in:
#   MAME  cave.cpp:5346 `mazinger_decrypt_cb()`
#         buffer[i ^ 0xdf88] = src[bitswap<24>(i,23,22,21,20,19,9,7,3,15,4,17,
#                                              14,18,2,16,5,11,8,6,13,1,10,12,0)]
#   FBNeo d_mazinger.cpp:541
#         CaveSpriteROM[i ^ 0xdf88] = pTemp[BITSWAP24(i, ...stessi bit...)]
# Sono uguali bit per bit, destinazione compresa: e' quindi un fatto, non una
# lettura di uno solo dei due ([[feedback_verify_against_source_not_copy]]).
# Si applica sui 4 MB **compattati**, PRIMA di espandere i nibble: in entrambe le
# fonti l'ordine e' questo, e invertirlo darebbe grafica sbagliata.
#
# ⚠️ Il riempimento della regione sprite oltre le ROM vere (2,5 MB su 4) e' 0x00
# come FBNeo (`BurnMalloc` azzera); MAME usa ROMREGION_ERASEFF, cioe' 0xFF.
# Si segue FBNeo perche' e' il driver da cui viene il porting. Quei byte
# diventano pixel del pen 0 = trasparenti: se un tile inesistente venisse
# disegnato non si vedrebbe nulla, invece di un rettangolo colorato.
#
# Uso:  python romconv_mazinger.py [percorso/mazinger.zip]
# ============================================================================
import sys, zipfile, struct, zlib

OUT_DIR    = _os.path.join("DA COPIARE SU SD", "mazinger")
VERIFY_DIR = "_verify_gfx"

# (nome nello zip, dimensione, CRC32) — l'ordine e' quello di mazingerRomDesc[]
ROM_PRG0   = ("mzp-0.u24",         0x080000, 0x43a4279f)   # 68000, a 0x000000
ROM_PRG1   = ("mzp-1.924",         0x080000, 0xdb40acba)   # 68000, a 0xD00000
ROM_Z80    = ("mzs.u21",           0x020000, 0xc5b4f7ed)
ROM_SPR    = [("bp943a-2.u56",     0x200000, 0x97e13959, 0x000000),
              ("bp943a-3.u55",     0x080000, 0x9c4957dd, 0x200000)]
ROM_L0     = ("bp943a-1.u60",      0x200000, 0x46327415)
ROM_L1     = ("bp943a-0.u63",      0x200000, 0xc1fed98a)
ROM_OKI    = ("bp943a-4.u64",      0x080000, 0x3fc7f29a)
ROM_EEP    = ("mazinger_world.nv", 0x000080, 0x4f6225c6)

SPR_SIZE  = 0x400000        # regione sprite compattata (in RAM diventa 8 MB)
CODE_SIZE = 0x100000

# BITSWAP24: il primo numero e' il bit 23 dell'uscita, l'ultimo il bit 0.
BITSWAP = [23, 22, 21, 20, 19, 9, 7, 3, 15, 4, 17, 14,
           18, 2, 16, 5, 11, 8, 6, 13, 1, 10, 12, 0]


def check(z, name, size, crc):
    try:
        info = z.getinfo(name)
    except KeyError:
        sys.exit(f"ERRORE: manca '{name}' nello zip (serve il set 'mazinger' World)")
    if info.file_size != size:
        sys.exit(f"ERRORE: '{name}' e' {info.file_size} byte, attesi {size}")
    if info.CRC != crc:
        sys.exit(f"ERRORE: CRC di '{name}' = {info.CRC:08X}, atteso {crc:08X}.\n"
                 f"        Set sbagliato: serve 'mazinger' (World), non mazingerj.")
    return z.read(name)


def byteswap(data):
    """ROM_LOAD16_WORD_SWAP: i byte del file vanno scambiati a coppie per
    ottenere il flusso big-endian che vede il 68000."""
    out = bytearray(data)
    out[0::2], out[1::2] = data[1::2], data[0::2]
    return bytes(out)


def descramble_sprites(raw):
    """dst[i ^ 0xDF88] = src[bitswap24(i)] su tutti i 4 MB.
    Vettorizzato con numpy (4,2 milioni di indici): in Python puro sarebbero
    decine di secondi, cosi' e' meno di un secondo."""
    import numpy as np
    i = np.arange(SPR_SIZE, dtype=np.uint32)
    src = np.zeros(SPR_SIZE, dtype=np.uint32)
    for pos, bit in enumerate(BITSWAP):
        out_bit = 23 - pos
        src |= ((i >> np.uint32(bit)) & np.uint32(1)) << np.uint32(out_bit)
    a = np.frombuffer(raw, dtype=np.uint8)
    out = np.zeros(SPR_SIZE, dtype=np.uint8)
    out[i ^ np.uint32(0xDF88)] = a[src]
    return out.tobytes()


def repack_layer1(raw):
    """Il rimpacchettamento del layer 1 (6 bit) di FBNeo, d_mazinger.cpp:551-557:
         dst[2i+1] = (src[2i] & 15) | ((src[2i+1] & 15) << 4)
         dst[2i+0] = (src[2i] >> 4)  | (src[2i+1] & 240)
    Trascritto alla lettera; con numpy e' una manciata di operazioni sull'intero
    blocco invece di un milione di giri di ciclo."""
    import numpy as np
    a = np.frombuffer(raw, dtype=np.uint8)
    lo, hi = a[0::2], a[1::2]                      # src[2i], src[2i+1]
    out = np.empty_like(a)
    out[1::2] = (lo & 15) | ((hi & 15) << 4)
    out[0::2] = (lo >> 4) | (hi & 240)
    return out.tobytes()


# ------------------------------------------------------- verifica VISIVA (PNG)
def expand_nibbles(data, low_first):
    """Le due espansioni del firmware, qui solo per generare i fogli PNG.
    low_first=True  -> NibbleSwap1 (sprite):  b -> (b & 15), (b >> 4)
    low_first=False -> NibbleSwap2 (tile):    b -> (b >> 4), (b & 15)"""
    import numpy as np
    a = np.frombuffer(data, dtype=np.uint8)
    out = np.empty(a.size * 2, dtype=np.uint8)
    if low_first:
        out[0::2], out[1::2] = a & 15, a >> 4
    else:
        out[0::2], out[1::2] = a >> 4, a & 15
    return out


def dump_sheet(path, pixels, first_tile, n_tiles, side, cols, title):
    """Foglio PNG dei tile (un pixel per byte, scala di grigi): serve a vedere le
    FORME. I colori veri stanno nella palette RAM del gioco, non qui."""
    try:
        from PIL import Image
    except ImportError:
        print("  (PIL assente: salto i PNG di verifica)")
        return
    import numpy as np
    tsz = side * side
    rows = (n_tiles + cols - 1) // cols
    img = np.zeros((rows * side, cols * side), dtype=np.uint8)
    used = 0
    for k in range(n_tiles):
        off = (first_tile + k) * tsz
        t = pixels[off:off + tsz]
        if t.size < tsz:
            break
        if t.max():
            used += 1
        ty, tx = (k // cols) * side, (k % cols) * side
        img[ty:ty + side, tx:tx + side] = t.reshape(side, side)
    mx = max(1, int(img.max()))
    Image.fromarray((img.astype(np.uint16) * 255 // mx).astype(np.uint8)).save(path)
    print(f"  {path}: {n_tiles} {title} da {side}x{side}, {used} non vuoti, pen max {mx}")


def main():
    zip_path = sys.argv[1] if len(sys.argv) > 1 else _os.path.join("ROMS", "mazinger.zip")
    if not _os.path.isfile(zip_path):
        sys.exit(f"ERRORE: zip non trovato: {zip_path}")
    print(f"Sorgente: {zip_path}\n")
    _os.makedirs(OUT_DIR, exist_ok=True)
    _os.makedirs(VERIFY_DIR, exist_ok=True)
    z = zipfile.ZipFile(zip_path)

    print("ROM (9 CRC verificati contro MAME cave.cpp e FBNeo d_mazinger.cpp):")

    # --- 68000: due ROM da 512 KB, entrambe WORD_SWAP -----------------------
    code = bytearray(CODE_SIZE)
    code[0x00000:0x80000] = byteswap(check(z, *ROM_PRG0))
    code[0x80000:0x100000] = byteswap(check(z, *ROM_PRG1))
    code = bytes(code)
    ssp, pc = struct.unpack(">II", code[0:8])
    print(f"  code.bin   {len(code):8d} byte   vettore RESET: SSP={ssp:08X} PC={pc:08X}", end="")
    if ssp != 0x00110000 or pc >= 0x80000:
        sys.exit("\n  <-- NON e' il vettore atteso: lo scambio dei byte e' sbagliato!")
    print("  (SSP in cima alla RAM 0x100000-0x10FFFF, PC nella ROM: OK)")

    snd = check(z, *ROM_Z80)
    print(f"  snd.bin    {len(snd):8d} byte   (Z80: 0x0000 fisso + 8 banchi da 16 KB)")

    raw_spr = bytearray(SPR_SIZE)          # 0x00 come BurnMalloc di FBNeo
    for name, size, crc, dest in ROM_SPR:
        raw_spr[dest:dest + size] = check(z, name, size, crc)
    spr = descramble_sprites(bytes(raw_spr))
    print(f"  spr.bin    {len(spr):8d} byte   (descramblati; sul device -> 8 MB)")

    l0 = check(z, *ROM_L0)
    print(f"  l0.bin     {len(l0):8d} byte   (layer 0 grezzo; sul device -> 4 MB)")

    l1 = repack_layer1(check(z, *ROM_L1))
    print(f"  l1.bin     {len(l1):8d} byte   (layer 1 rimpaccato, si usa com'e')")

    oki = check(z, *ROM_OKI)
    print(f"  oki.bin    {len(oki):8d} byte   (campioni MSM6295)")

    eep = check(z, *ROM_EEP)
    print(f"  eeprom.bin {len(eep):8d} byte   (93C46 di fabbrica, regione World)")

    files = [("code.bin", code), ("snd.bin", snd), ("spr.bin", spr),
             ("l0.bin", l0), ("l1.bin", l1), ("oki.bin", oki), ("eeprom.bin", eep)]
    print("\nScrittura:")
    tot = 0
    for nm, data in files:
        with open(_os.path.join(OUT_DIR, nm), "wb") as f:
            f.write(data)
        tot += len(data)
        print(f"  {_os.path.join(OUT_DIR, nm):40s} {len(data):9d} byte  CRC32 {zlib.crc32(data) & 0xFFFFFFFF:08X}")

    # --- fogli PNG: e' l'unica prova che lo scramble e' andato a buon fine ---
    print("\nFogli PNG di verifica (guardare le FORME, non i colori):")
    spr_px = expand_nibbles(spr, True)          # NibbleSwap1
    l0_px  = expand_nibbles(l0, False)          # NibbleSwap2
    dump_sheet(_os.path.join(VERIFY_DIR, "mazinger_sprites.png"),
               spr_px, 0, 256, 16, 32, "sprite 16x16")
    dump_sheet(_os.path.join(VERIFY_DIR, "mazinger_sprites2.png"),
               spr_px, 4096, 256, 16, 32, "sprite 16x16 (da 4096)")
    dump_sheet(_os.path.join(VERIFY_DIR, "mazinger_layer0.png"),
               l0_px, 0, 1024, 8, 64, "tile 8x8 del layer 0")

    print(f"\nFatto. Totale su SD: {tot} byte ({tot/1024/1024:.2f} MB)")
    print(f"Copiare la cartella '{OUT_DIR}' in /mazinger/ sulla SD.")


if __name__ == "__main__":
    main()

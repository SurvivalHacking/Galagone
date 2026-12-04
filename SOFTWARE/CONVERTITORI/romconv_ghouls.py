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
# romconv_ghouls.py — Ghouls'n Ghosts (Capcom 1988, CPS-1) da ghouls.zip -> SD
#
# FASE 1 del porting su CABINATONE (ESP32-P4). Set ROM: **ghouls** (World),
# tutti i 26 CRC verificati contro ROM_START(ghouls) di src/mame/capcom/cps1.cpp.
# ⚠️ NON e' il "Ghosts'n Goblins" del 1985 (gia' portato, romconv_gng.py):
#    qui l'hardware e' CPS-1 = 68000 + Z80 + YM2151.
#
# COSA PRODUCE (in "DA COPIARE SU SD/ghouls/"):
#   code.bin  1 MB   ROM 68000, region "maincpu" gia' interlacciata (big-endian)
#   snd.bin   96 KB  region "audiocpu": 0x0000-0x7fff fisso + 2 banchi da 16K
#   gfx.bin   3 MB   region "gfx" INTERLACCIATA come la vuole MAME, verbatim
#
# ⭐ PERCHE' gfx.bin resta "grezza" invece di essere espansa a 1 byte/pixel come
# negli altri porting (blktiger/gng): su CPS-1 la STESSA area di ROM serve a tre
# formati diversi (8x8, 16x16, 32x32) che si sovrappongono. Espandendo qui
# servirebbero 3 file da 6 MB. Invece la region ha una struttura uniforme:
#
#   ogni gruppo di 8 byte = UNA RIGA DA 16 PIXEL a 4 bit
#     byte 0 = piano 0 (bit meno significativo) dei pixel 0..7   (bit MSB-first)
#     byte 1 = piano 1, byte 2 = piano 2, byte 3 = piano 3 (bit piu' significativo)
#     byte 4..7 = idem per i pixel 8..15
#
#   da cui, con la sola aritmetica degli indici:
#     tile 16x16 n, riga y  -> riga (n*16 + y),      16 pixel
#     tile 8x8   n, riga y  -> riga (n*8  + y),      pixel 0..7 (set 0)
#                                                    pixel 8..15 (set 1)
#     tile 32x32 n, riga y  -> righe (n*64 + 2y) e (n*64 + 2y + 1)
#
#   Il firmware legge quindi 3 MB dalla SD e li espande UNA VOLTA in PSRAM a
#   6 MB (1 byte/pixel), tenendo la SD a 3 MB invece di 6 e senza casi speciali
#   nel renderer. Le tre formule qui sopra sono verificate dai PNG che questo
#   script genera in _verify_gfx/ (se le formule fossero sbagliate le forme
#   sarebbero irriconoscibili, non solo "di colore strano").
#
# Uso:  python romconv_ghouls.py [percorso/ghouls.zip]
# ============================================================================
import sys, zipfile, struct

OUT_DIR    = _os.path.join("DA COPIARE SU SD", "ghouls")
VERIFY_DIR = "_verify_gfx"

# --- region "maincpu" (CODE_SIZE, ghouls ne usa 0x100000) -------------------
# ROM_LOAD16_BYTE: passo 2 (pari = byte alto del word big-endian)
ROM_MAIN = [
    ("dme_29.10h", 0x00000, 0x20000, 2, 0x166a58a2),
    ("dme_30.10j", 0x00001, 0x20000, 2, 0x7ac8407a),
    ("dme_27.9h",  0x40000, 0x20000, 2, 0xf734b2be),
    ("dme_28.9j",  0x40001, 0x20000, 2, 0x03d3e714),
    ("dm-17.7j",   0x80000, 0x80000, 1, 0x3ea1b0f2),   # ROM_LOAD16_WORD
]
# --- region "audiocpu" 0x18000: 0x8000 fisso + ROM_CONTINUE a 0x10000 -------
ROM_SND = [("26.10a", 0x00000, 0x08000, 1, 0x3692f6e5),
           ("26.10a", 0x10000, 0x08000, 1, 0x3692f6e5)]   # seconda meta' del file
# --- region "gfx" 0x300000 --------------------------------------------------
# ROM_LOAD64_WORD: word a passo 8 byte (4 ROM da 512K -> 2 MB)
ROM_GFX_WORD = [
    ("dm-05.3a", 0x000000, 0x80000, 0x0ba9c0b0),
    ("dm-07.3f", 0x000002, 0x80000, 0x5d760ab9),
    ("dm-06.3c", 0x000004, 0x80000, 0x4ba90b59),
    ("dm-08.3g", 0x000006, 0x80000, 0x4bdee9de),
]
# ROM_LOAD64_BYTE: byte a passo 8 (16 ROM da 64K -> 1 MB)
ROM_GFX_BYTE = [
    ("09.4a", 0x200000, 0xae24bb19), ("18.7a", 0x200001, 0xd34e271a),
    ("13.4e", 0x200002, 0x3f70dd37), ("22.7e", 0x200003, 0x7e69e2e6),
    ("11.4c", 0x200004, 0x37c9b6c6), ("20.7c", 0x200005, 0x2f1345b4),
    ("15.4g", 0x200006, 0x3c2a212a), ("24.7g", 0x200007, 0x889aac05),
    ("10.4b", 0x280000, 0xbcc0f28c), ("19.7b", 0x280001, 0x2a40166a),
    ("14.4f", 0x280002, 0x20f85c03), ("23.7f", 0x280003, 0x8426144b),
    ("12.4d", 0x280004, 0xda088d61), ("21.7d", 0x280005, 0x17e11df0),
    ("16.4h", 0x280006, 0xf187ba1c), ("25.7h", 0x280007, 0x29f79c78),
]

def check_crc(z, name, crc):
    try:
        info = z.getinfo(name)
    except KeyError:
        sys.exit(f"ERRORE: manca '{name}' nello zip")
    if info.CRC != crc:
        sys.exit(f"ERRORE: CRC di '{name}' = {info.CRC:08X}, atteso {crc:08X}.\n"
                 f"        Set ROM sbagliato: serve il parent 'ghouls' (World).")

def build_main(z):
    buf = bytearray(b"\xff" * 0x100000)
    for name, off, ln, step, crc in ROM_MAIN:
        check_crc(z, name, crc)
        data = z.read(name)
        if len(data) != ln:
            sys.exit(f"ERRORE: '{name}' e' {len(data)} byte, attesi {ln}")
        if step == 1:
            buf[off:off+ln] = data
        else:
            buf[off:off+ln*2:2] = data
    return bytes(buf)

def build_snd(z):
    check_crc(z, "26.10a", 0x3692f6e5)
    data = z.read("26.10a")
    if len(data) != 0x10000:
        sys.exit(f"ERRORE: '26.10a' e' {len(data)} byte, attesi 65536")
    buf = bytearray(0x18000)
    buf[0x00000:0x08000] = data[0x0000:0x8000]   # ROM_LOAD    -> 0x0000
    buf[0x10000:0x18000] = data[0x8000:0x10000]  # ROM_CONTINUE-> 0x10000 (2 banchi)
    return bytes(buf)

def build_gfx(z):
    buf = bytearray(0x300000)
    for name, off, ln, crc in ROM_GFX_WORD:
        check_crc(z, name, crc)
        data = z.read(name)
        if len(data) != ln:
            sys.exit(f"ERRORE: '{name}' e' {len(data)} byte, attesi {ln}")
        # word a passo 8: dst[off + i*8], dst[off+1 + i*8]
        buf[off + 0:0x200000:8] = data[0::2]
        buf[off + 1:0x200000:8] = data[1::2]
    for name, off, crc in ROM_GFX_BYTE:
        check_crc(z, name, crc)
        data = z.read(name)
        if len(data) != 0x10000:
            sys.exit(f"ERRORE: '{name}' e' {len(data)} byte, attesi 65536")
        end = (off & ~7) + 0x80000
        buf[off:end:8] = data
    return bytes(buf)

# ---------------------------------------------------------------- decodifica
def rows_from_gfx(gfx, first_row, n_rows):
    """Espande n_rows righe da 16 pixel (8 byte ciascuna) a 1 byte/pixel."""
    out = []
    for r in range(first_row, first_row + n_rows):
        b = gfx[r*8:r*8+8]
        px = bytearray(16)
        for half in (0, 1):
            b0, b1, b2, b3 = b[half*4], b[half*4+1], b[half*4+2], b[half*4+3]
            for x in range(8):
                m = 0x80 >> x
                px[half*8 + x] = ((b3 & m and 8) or 0) | ((b2 & m and 4) or 0) | \
                                 ((b1 & m and 2) or 0) | ((b0 & m and 1) or 0)
        out.append(px)
    return out

def tiles16(gfx, first, n):
    out = []
    for t in range(first, first + n):
        rows = rows_from_gfx(gfx, t*16, 16)
        px = bytearray(16*16)
        for y in range(16): px[y*16:(y+1)*16] = rows[y]
        out.append(px)
    return out

def tiles8(gfx, first, n, half):
    out = []
    for t in range(first, first + n):
        rows = rows_from_gfx(gfx, t*8, 8)
        px = bytearray(8*8)
        for y in range(8): px[y*8:(y+1)*8] = rows[y][half*8:half*8+8]
        out.append(px)
    return out

def tiles32(gfx, first, n):
    out = []
    for t in range(first, first + n):
        rows = rows_from_gfx(gfx, t*64, 64)
        px = bytearray(32*32)
        for y in range(32):
            px[y*32:y*32+16]    = rows[2*y]
            px[y*32+16:(y+1)*32] = rows[2*y+1]
        out.append(px)
    return out

def dump_sheet(path, tiles, w, h, cols, title):
    """Foglio PNG per la verifica VISIVA offline (niente debug on-device).
    Scala di grigi: qui conta la FORMA, i colori veri stanno nella palette RAM."""
    try:
        from PIL import Image
    except ImportError:
        print("  (PIL assente: salto i PNG di verifica)")
        return
    n = len(tiles)
    rows = (n + cols - 1) // cols
    img = Image.new("L", (cols * w, rows * h), 0)
    mx = max(1, max(max(t) for t in tiles))
    for i, t in enumerate(tiles):
        sub = Image.new("L", (w, h)); sub.putdata([v * 255 // mx for v in t])
        img.paste(sub, ((i % cols) * w, (i // cols) * h))
    img.save(path)
    print(f"  {path}: {n} {title} ({w}x{h}), pixel max = {mx}")

def main():
    zip_path = sys.argv[1] if len(sys.argv) > 1 else _os.path.join("ROMS", "ghouls.zip")
    if not _os.path.isfile(zip_path):
        sys.exit(f"ERRORE: zip non trovato: {zip_path}")
    print(f"Sorgente: {zip_path}\n")
    _os.makedirs(OUT_DIR, exist_ok=True)
    _os.makedirs(VERIFY_DIR, exist_ok=True)
    z = zipfile.ZipFile(zip_path)

    print("ROM (CRC verificati contro ROM_START(ghouls) di MAME):")
    main_rom = build_main(z); print(f"  maincpu   {len(main_rom):8d} byte (68000, big-endian)")
    snd_rom  = build_snd(z);  print(f"  audiocpu  {len(snd_rom):8d} byte (Z80 + 2 banchi)")
    gfx      = build_gfx(z);  print(f"  gfx       {len(gfx):8d} byte (interlacciata)")

    # vettori del 68000: prova che l'interlacciamento pari/dispari e' giusto
    ssp, pc = struct.unpack(">II", main_rom[0:8])
    print(f"\n  vettore RESET: SSP={ssp:08X}  PC={pc:08X}", end="")
    if ssp >> 16 != 0x00ff or pc >= 0x100000:
        sys.exit("  <-- NON e' un vettore 68000 valido: interlacciamento sbagliato!")
    print("  (SSP nella RAM 0xFF0000, PC dentro la ROM: OK)")

    for nm, data in (("code.bin", main_rom), ("snd.bin", snd_rom), ("gfx.bin", gfx)):
        with open(_os.path.join(OUT_DIR, nm), "wb") as f:
            f.write(data)
        print(f"  {_os.path.join(OUT_DIR, nm)}: {len(data)} byte")

    print("\nFogli PNG di verifica (guardare le FORME):")
    dump_sheet(_os.path.join(VERIFY_DIR, "ghouls_chars.png"),
               tiles8(gfx, 0x1000, 256, 0), 8, 8, 32, "caratteri 8x8 (set 0)")
    dump_sheet(_os.path.join(VERIFY_DIR, "ghouls_sprites.png"),
               tiles16(gfx, 0, 256), 16, 16, 32, "sprite/tile 16x16")
    dump_sheet(_os.path.join(VERIFY_DIR, "ghouls_tiles32.png"),
               tiles32(gfx, 0x400, 64), 32, 32, 16, "tile 32x32")

    tot = len(main_rom) + len(snd_rom) + len(gfx)
    print(f"\nFatto. Totale su SD: {tot} byte ({tot/1024/1024:.2f} MB)")
    print(f"Copiare la cartella '{OUT_DIR}' in /ghouls/ sulla SD.")

if __name__ == "__main__":
    main()

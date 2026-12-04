#!/usr/bin/env python3

# --- ancoraggio alla RADICE DEL PROGETTO (inserito 2026-07-19) ---------------
# Questo script usa percorsi relativi (immagini sorgente, "DA COPIARE SU SD/").
# Ne esiste una copia in "ROM CONVERTER PY/": senza questo blocco, lanciato da
# li' non troverebbe le immagini e scriverebbe gli output nella sottocartella.
# Ci si sposta sulla cartella che contiene GALAGONE.ino, cosi' il
# comportamento e' identico da qualunque delle due posizioni.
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
# romconv_blktiger.py — Black Tiger (Capcom 1987) da blktiger.zip -> file per SD
#
# FASE 1 del porting su CABINATONE (ESP32-P4). Gira OFFLINE su PC: decodifica
# qui tutta la grafica (bitplane -> 1 byte per pixel) cosi' il firmware fa solo
# letture lineari, niente deinterleave per-pixel a runtime.
#
# Layout gfx presi VERBATIM da src/mame/capcom/blktiger.cpp (MAME master):
#
#   static const gfx_layout charlayout = {
#       8,8, RGN_FRAC(1,1), 2, { 4, 0 },
#       { 0, 1, 2, 3, 8+0, 8+1, 8+2, 8+3 },
#       { 0*16, 1*16, 2*16, 3*16, 4*16, 5*16, 6*16, 7*16 },
#       16*8 };
#
#   static const gfx_layout spritelayout = {
#       16,16, RGN_FRAC(1,2), 4, { RGN_FRAC(1,2)+4, RGN_FRAC(1,2)+0, 4, 0 },
#       { 0,1,2,3, 8+0,8+1,8+2,8+3,
#         16*16+0, 16*16+1, 16*16+2, 16*16+3, 16*16+8+0, 16*16+8+1, 16*16+8+2, 16*16+8+3 },
#       { 0*16,1*16,...,15*16 },
#       32*16 };
#
#   GFXDECODE: chars -> charlayout ; tiles E sprites -> spritelayout (lo stesso!)
#
# NB: la PALETTE NON si converte qui — su Black Tiger e' in RAM (0xd800 basso /
# 0xdc00 alto, formato xBRG_444), quindi la calcola il firmware a runtime.
# Le 4 PROM bd01..bd04 sono priorita'/timing e MAME stesso NON le legge: ignorate.
#
# Uso:  python romconv_blktiger.py [percorso/blktiger.zip]
# Output in "DA COPIARE SU SD/blktiger/" + fogli PNG di verifica in _verify_gfx/
# ============================================================================
import os, sys, zipfile, struct

OUT_DIR    = os.path.join("DA COPIARE SU SD", "blktiger")
VERIFY_DIR = "_verify_gfx"

# --- ROM attese: nome -> (offset nella region, lunghezza, CRC32 da MAME) -----
ROM_MAIN = [   # region "maincpu" 0x50000: 0x00000 fisso, 0x10000.. = banchi
    ("bdu-01a.5e", 0x00000, 0x08000, 0xa8f98f22),
    ("bdu-02a.6e", 0x10000, 0x10000, 0x7bef96e8),
    ("bdu-03a.8e", 0x20000, 0x10000, 0x4089e157),
    ("bd-04.9e",   0x30000, 0x10000, 0xed6af6ec),
    ("bd-05.10e",  0x40000, 0x10000, 0xae59b72e),
]
ROM_SND  = [("bd-06.1l", 0x0000, 0x8000, 0x2cf54274)]
ROM_CHAR = [("bd-15.2n", 0x00000, 0x08000, 0x70175d78)]
ROM_TILE = [   # region "tiles" 0x40000
    ("bd-12.5b", 0x00000, 0x10000, 0xc4524993),
    ("bd-11.4b", 0x10000, 0x10000, 0x7932c86f),
    ("bd-14.9b", 0x20000, 0x10000, 0xdc49593a),
    ("bd-13.8b", 0x30000, 0x10000, 0x7ed7a122),
]
ROM_SPR  = [   # region "sprites" 0x40000
    ("bd-08.5a", 0x00000, 0x10000, 0xe2f17438),
    ("bd-07.4a", 0x10000, 0x10000, 0x5fccbd27),
    ("bd-10.9a", 0x20000, 0x10000, 0xfc33ccc6),
    ("bd-09.8a", 0x30000, 0x10000, 0xf449de01),
]

def load_region(z, spec, size, label):
    """Assembla una region MAME dai file dello zip, verificando i CRC."""
    buf = bytearray(size)
    for name, off, ln, crc in spec:
        try:
            info = z.getinfo(name)
        except KeyError:
            sys.exit(f"ERRORE: manca '{name}' nello zip (region {label})")
        if info.CRC != crc:
            sys.exit(f"ERRORE: CRC di '{name}' = {info.CRC:08X}, atteso {crc:08X}. "
                     f"Set ROM sbagliato o corrotto.")
        data = z.read(name)
        if len(data) != ln:
            sys.exit(f"ERRORE: '{name}' e' {len(data)} byte, attesi {ln}")
        buf[off:off+ln] = data
    print(f"  region {label:9s} {size:7d} byte  ({len(spec)} ROM, CRC OK)")
    return bytes(buf)

def readbit(data, bitnum):
    """Lettura bit stile MAME: MSB-first dentro ogni byte."""
    return (data[bitnum >> 3] >> (7 - (bitnum & 7))) & 1

def decode_gfx(data, width, height, total, planeoffset, xoffset, yoffset, charinc):
    """Decoder gfx_layout MAME generico -> lista di bytearray (1 byte/pixel).

    Convenzione MAME (decodegfx): il piano di INDICE 0 e' il bit PIU'
    significativo del pixel -> shift (nplanes-1-p). Sbagliare questo produce
    grafica con i colori permutati, non illeggibile: e' il classico errore che
    passa inosservato finche' non si guardano i PNG.
    """
    np = len(planeoffset)
    out = []
    for n in range(total):
        base = n * charinc
        px = bytearray(width * height)
        for y in range(height):
            yo = yoffset[y]
            row = y * width
            for x in range(width):
                xo = xoffset[x]
                v = 0
                for p in range(np):
                    v |= readbit(data, base + planeoffset[p] + yo + xo) << (np - 1 - p)
                px[row + x] = v
        out.append(px)
    return out

def write_gfx(path, tiles, w, h):
    with open(path, "wb") as f:
        for t in tiles:
            f.write(t)
    print(f"  {path}: {len(tiles)} elementi {w}x{h} = {len(tiles)*w*h} byte")

def dump_sheet(path, tiles, w, h, cols, maxn, title):
    """Foglio PNG per la verifica VISIVA offline (niente debug on-device).
    Palette finta a scala di grigi: serve a giudicare la FORMA, non i colori."""
    try:
        from PIL import Image
    except ImportError:
        print("  (PIL assente: salto i PNG di verifica)")
        return
    n = min(len(tiles), maxn)
    rows = (n + cols - 1) // cols
    img = Image.new("L", (cols * w, rows * h), 0)
    npix = max(1, max(max(t) for t in tiles[:n]))
    for i in range(n):
        t = tiles[i]
        sub = Image.new("L", (w, h))
        sub.putdata([v * 255 // npix for v in t])
        img.paste(sub, ((i % cols) * w, (i // cols) * h))
    img.save(path)
    print(f"  {path}: {n} {title} ({w}x{h}), max pixel value = {npix}")

def main():
    zip_path = sys.argv[1] if len(sys.argv) > 1 else \
               os.path.join("ROMS", "blktiger.zip")
    if not os.path.isfile(zip_path):
        sys.exit(f"ERRORE: zip non trovato: {zip_path}")
    print(f"Sorgente: {zip_path}\n")

    os.makedirs(OUT_DIR, exist_ok=True)
    os.makedirs(VERIFY_DIR, exist_ok=True)
    z = zipfile.ZipFile(zip_path)

    print("ROM (CRC verificati contro MAME):")
    main_rom = load_region(z, ROM_MAIN, 0x50000, "maincpu")
    snd_rom  = load_region(z, ROM_SND,  0x08000, "audiocpu")
    char_rom = load_region(z, ROM_CHAR, 0x08000, "chars")
    tile_rom = load_region(z, ROM_TILE, 0x40000, "tiles")
    spr_rom  = load_region(z, ROM_SPR,  0x40000, "sprites")

    # --- codice: 32K fisso (0x0000-0x7fff) + 256K bancati (16 x 16K) ---------
    # MAME: configure_entries(0, 16, base + 0x10000, 0x4000). Il buco
    # 0x08000-0x0ffff della region non serve: non lo scrivo su SD.
    print("\nCodice:")
    with open(os.path.join(OUT_DIR, "code.bin"), "wb") as f:
        f.write(main_rom[0x00000:0x08000])
    print(f"  code.bin: 32768 byte (ROM fissa 0x0000-0x7fff)")
    with open(os.path.join(OUT_DIR, "bank.bin"), "wb") as f:
        f.write(main_rom[0x10000:0x50000])
    print(f"  bank.bin: 262144 byte (16 banchi x 16K, finestra 0x8000-0xbfff)")
    with open(os.path.join(OUT_DIR, "snd.bin"), "wb") as f:
        f.write(snd_rom[0x0000:0x8000])
    print(f"  snd.bin:  32768 byte (Z80 sonoro)")

    # --- chars: 8x8, 2bpp -----------------------------------------------------
    print("\nGrafica decodificata (1 byte per pixel):")
    chars = decode_gfx(
        char_rom, 8, 8, 0x8000 * 8 // (16 * 8),
        planeoffset=[4, 0],
        xoffset=[0, 1, 2, 3, 8 + 0, 8 + 1, 8 + 2, 8 + 3],
        yoffset=[i * 16 for i in range(8)],
        charinc=16 * 8)
    write_gfx(os.path.join(OUT_DIR, "chars.bin"), chars, 8, 8)

    # --- tiles e sprites: 16x16, 4bpp, RGN_FRAC(1,2) --------------------------
    # planeoffset {RGN_FRAC(1,2)+4, RGN_FRAC(1,2)+0, 4, 0}: meta' dei piani sta
    # nella seconda meta' della region. RGN_FRAC(1,2) in BIT = 0x40000*8/2.
    HALF = 0x40000 * 8 // 2
    SPR_X = [0, 1, 2, 3, 8 + 0, 8 + 1, 8 + 2, 8 + 3,
             16 * 16 + 0, 16 * 16 + 1, 16 * 16 + 2, 16 * 16 + 3,
             16 * 16 + 8 + 0, 16 * 16 + 8 + 1, 16 * 16 + 8 + 2, 16 * 16 + 8 + 3]
    SPR_Y = [i * 16 for i in range(16)]
    NTILE = HALF // (32 * 16)        # = 2048

    tiles = decode_gfx(tile_rom, 16, 16, NTILE,
                       planeoffset=[HALF + 4, HALF + 0, 4, 0],
                       xoffset=SPR_X, yoffset=SPR_Y, charinc=32 * 16)
    write_gfx(os.path.join(OUT_DIR, "tiles.bin"), tiles, 16, 16)

    sprites = decode_gfx(spr_rom, 16, 16, NTILE,
                         planeoffset=[HALF + 4, HALF + 0, 4, 0],
                         xoffset=SPR_X, yoffset=SPR_Y, charinc=32 * 16)
    write_gfx(os.path.join(OUT_DIR, "sprites.bin"), sprites, 16, 16)

    # --- verifica visiva offline ---------------------------------------------
    print("\nFogli PNG di verifica (guardare le FORME, non i colori):")
    dump_sheet(os.path.join(VERIFY_DIR, "blktiger_chars.png"),   chars,   8,  8, 64, 1024, "caratteri")
    dump_sheet(os.path.join(VERIFY_DIR, "blktiger_tiles.png"),   tiles,   16, 16, 32, 512, "tile")
    dump_sheet(os.path.join(VERIFY_DIR, "blktiger_sprites.png"), sprites, 16, 16, 32, 512, "sprite")

    tot = 32768 + 262144 + 32768 + len(chars)*64 + len(tiles)*256 + len(sprites)*256
    print(f"\nFatto. Totale su SD: {tot} byte ({tot/1024/1024:.2f} MB)")
    print(f"Copiare la cartella '{OUT_DIR}' in /blktiger/ sulla SD.")

if __name__ == "__main__":
    main()

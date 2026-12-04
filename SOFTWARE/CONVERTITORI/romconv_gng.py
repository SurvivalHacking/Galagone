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
# romconv_gng.py — Ghosts'n Goblins (Capcom 1985) da gng.zip -> file per SD
#
# FASE 1 del porting su CABINATONE (ESP32-P4). Gira OFFLINE su PC: decodifica
# qui tutta la grafica (bitplane -> 1 byte per pixel) cosi' il firmware fa solo
# letture lineari, niente deinterleave per-pixel a runtime.
#
# SET ROM: quello dell'utente e' **gngb** (i file gg1..gg17), NON il parent
# "gng" (che ha mm_c_03/04/05). Tutti e 20 i CRC sono verificati qui sotto
# contro ROM_START(gngb) di src/mame/capcom/gng.cpp (MAME master).
#
# Layout gfx presi VERBATIM da src/mame/capcom/gng.cpp:
#
#   charlayout   = { 8,8, RGN_FRAC(1,1), 2, { 4, 0 },
#                    { 0,1,2,3, 8+0,8+1,8+2,8+3 },
#                    { 0*16,...,7*16 }, 16*8 };
#
#   tilelayout   = { 16,16, RGN_FRAC(1,3), 3,
#                    { RGN_FRAC(2,3), RGN_FRAC(1,3), RGN_FRAC(0,3) },
#                    { 0..7, 16*8+0..16*8+7 },
#                    { 0*8,...,15*8 }, 32*8 };
#
#   spritelayout = { 16,16, RGN_FRAC(1,2), 4,
#                    { RGN_FRAC(1,2)+4, RGN_FRAC(1,2)+0, 4, 0 },
#                    { 0,1,2,3, 8+0..8+3, 32*8+0..32*8+3, 33*8+0..33*8+3 },
#                    { 0*16,...,15*16 }, 64*8 };
#
# NB1: la PALETTE NON si converte qui — su GnG sta in RAM lato CPU (0x3800
# alto / 0x3900 basso, formato RGBx_444), quindi la calcola il firmware.
# Le 2 PROM (tbp24s10.14k, 63s141.2e) MAME le marca "not used": ignorate.
#
# NB2: la region "sprites" e' dichiarata **ROMREGION_ERASEFF**, e ha due buchi
# da 16K (0x0c000 e 0x1c000). Vanno riempiti di **0xFF**, non di zeri: con FF i
# 256 sprite alti risultano tutti pen 15 = TRASPARENTE, con zeri sarebbero pen
# 0 = nero opaco. (Il converter del porting sambi usava zeri.)
#
# Uso:  python romconv_gng.py [percorso/gng.zip]
# Output in "DA COPIARE SU SD/gng/" + fogli PNG di verifica in _verify_gfx/
# ============================================================================
import os, sys, zipfile

OUT_DIR    = os.path.join("DA COPIARE SU SD", "gng")
VERIFY_DIR = "_verify_gfx"

# --- ROM attese: nome -> (offset nella region, lunghezza, CRC32 da MAME) -----
# ROM_START( gngb ), src/mame/capcom/gng.cpp
ROM_MAIN = [   # region "maincpu" 0x18000
    ("gg4.bin", 0x04000, 0x4000, 0x66606beb),   # 0x4000-0x5fff = banco 4
    ("gg3.bin", 0x08000, 0x8000, 0x9e01c65e),
    ("gg5.bin", 0x10000, 0x8000, 0xd6397b2b),   # banchi 0,1,2,3
]
ROM_SND  = [("gg2.bin", 0x00000, 0x8000, 0x615f5b6f)]           # region 0x10000
ROM_CHAR = [("gg1.bin", 0x00000, 0x4000, 0xecfccf07)]           # region 0x04000
ROM_TILE = [   # region "tiles" 0x18000 — 3 piani da 0x8000
    ("gg11.bin", 0x00000, 0x4000, 0xddd56fa9),
    ("gg10.bin", 0x04000, 0x4000, 0x7302529d),
    ("gg9.bin",  0x08000, 0x4000, 0x20035bda),
    ("gg8.bin",  0x0c000, 0x4000, 0xf12ba271),
    ("gg7.bin",  0x10000, 0x4000, 0xe525207d),
    ("gg6.bin",  0x14000, 0x4000, 0x2d77e9b2),
]
ROM_SPR  = [   # region "sprites" 0x20000, ERASEFF: buchi a 0x0c000 e 0x1c000
    ("gg17.bin", 0x00000, 0x4000, 0x93e50a8f),
    ("gg16.bin", 0x04000, 0x4000, 0x06d7e5ca),
    ("gg15.bin", 0x08000, 0x4000, 0xbc1fe02d),
    ("gg14.bin", 0x10000, 0x4000, 0x6aaf12f9),
    ("gg13.bin", 0x14000, 0x4000, 0xe80c3fca),
    ("gg12.bin", 0x18000, 0x4000, 0x7780a925),
]

def load_region(z, spec, size, label, fill=0x00):
    """Assembla una region MAME dai file dello zip, verificando i CRC."""
    buf = bytearray([fill]) * size
    for name, off, ln, crc in spec:
        try:
            info = z.getinfo(name)
        except KeyError:
            sys.exit(f"ERRORE: manca '{name}' nello zip (region {label})")
        if info.CRC != crc:
            sys.exit(f"ERRORE: CRC di '{name}' = {info.CRC:08X}, atteso {crc:08X}. "
                     f"Set ROM sbagliato o corrotto (serve il set 'gngb').")
        data = z.read(name)
        if len(data) != ln:
            sys.exit(f"ERRORE: '{name}' e' {len(data)} byte, attesi {ln}")
        buf[off:off+ln] = data
    print(f"  region {label:9s} {size:7d} byte  ({len(spec)} ROM, CRC OK, "
          f"riempimento 0x{fill:02X})")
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
    zip_path = sys.argv[1] if len(sys.argv) > 1 else os.path.join("ROMS", "gng.zip")
    if not os.path.isfile(zip_path):
        sys.exit(f"ERRORE: zip non trovato: {zip_path}")
    print(f"Sorgente: {zip_path}\n")

    os.makedirs(OUT_DIR, exist_ok=True)
    os.makedirs(VERIFY_DIR, exist_ok=True)
    z = zipfile.ZipFile(zip_path)

    print("ROM (CRC verificati contro ROM_START(gngb) di MAME):")
    main_rom = load_region(z, ROM_MAIN, 0x18000, "maincpu")
    snd_rom  = load_region(z, ROM_SND,  0x08000, "audiocpu")
    char_rom = load_region(z, ROM_CHAR, 0x04000, "chars")
    tile_rom = load_region(z, ROM_TILE, 0x18000, "tiles")
    spr_rom  = load_region(z, ROM_SPR,  0x20000, "sprites", fill=0xFF)

    # --- codice: 40K fisso (CPU 0x6000-0xffff) + 5 banchi da 8K --------------
    # MAME machine_start():
    #   configure_entries(0, 4, &rombase[0x10000], 0x2000);  banchi 0..3
    #   configure_entry(4, &rombase[0x4000]);                banco 4
    # La finestra bancata e' 0x4000-0x5fff. Su SD i 5 banchi vanno CONSECUTIVI,
    # cosi' il firmware indicizza con bank*0x2000 senza casi speciali.
    print("\nCodice:")
    with open(os.path.join(OUT_DIR, "code.bin"), "wb") as f:
        f.write(main_rom[0x6000:0x10000])
    print(f"  code.bin: {0x10000-0x6000} byte (ROM fissa CPU 0x6000-0xffff)")
    with open(os.path.join(OUT_DIR, "bank.bin"), "wb") as f:
        f.write(main_rom[0x10000:0x18000])   # banchi 0,1,2,3
        f.write(main_rom[0x04000:0x06000])   # banco 4
    print(f"  bank.bin: {0x8000+0x2000} byte (5 banchi x 8K, finestra 0x4000-0x5fff)")
    with open(os.path.join(OUT_DIR, "snd.bin"), "wb") as f:
        f.write(snd_rom[0x0000:0x8000])
    print(f"  snd.bin:  32768 byte (Z80 sonoro)")

    # vettore di RESET del 6809 (0xfffe/0xffff, big-endian): controllo che il
    # taglio della ROM fissa sia quello giusto prima ancora di compilare.
    fixed = main_rom[0x6000:0x10000]
    reset_vec = (fixed[-2] << 8) | fixed[-1]
    print(f"  vettore RESET 6809 = 0x{reset_vec:04X}", end="")
    if reset_vec < 0x6000:
        sys.exit("  <-- FUORI dalla ROM fissa: taglio sbagliato!")
    print("  (dentro la ROM fissa, OK)")

    # --- chars: 8x8, 2bpp, 1024 elementi -------------------------------------
    print("\nGrafica decodificata (1 byte per pixel):")
    chars = decode_gfx(
        char_rom, 8, 8, 0x4000 * 8 // (16 * 8),
        planeoffset=[4, 0],
        xoffset=[0, 1, 2, 3, 8 + 0, 8 + 1, 8 + 2, 8 + 3],
        yoffset=[i * 16 for i in range(8)],
        charinc=16 * 8)
    write_gfx(os.path.join(OUT_DIR, "chars.bin"), chars, 8, 8)

    # --- tiles: 16x16, 3bpp, RGN_FRAC(1,3) -----------------------------------
    THIRD = 0x18000 * 8 // 3          # 262144 bit = 1/3 della region
    tiles = decode_gfx(
        tile_rom, 16, 16, THIRD // (32 * 8),
        planeoffset=[2 * THIRD, 1 * THIRD, 0],
        xoffset=[0, 1, 2, 3, 4, 5, 6, 7,
                 16*8+0, 16*8+1, 16*8+2, 16*8+3, 16*8+4, 16*8+5, 16*8+6, 16*8+7],
        yoffset=[i * 8 for i in range(16)],
        charinc=32 * 8)
    write_gfx(os.path.join(OUT_DIR, "tiles.bin"), tiles, 16, 16)

    # --- sprites: 16x16, 4bpp, RGN_FRAC(1,2) ---------------------------------
    HALF = 0x20000 * 8 // 2           # 524288 bit
    sprites = decode_gfx(
        spr_rom, 16, 16, HALF // (64 * 8),
        planeoffset=[HALF + 4, HALF + 0, 4, 0],
        xoffset=[0, 1, 2, 3, 8 + 0, 8 + 1, 8 + 2, 8 + 3,
                 32*8+0, 32*8+1, 32*8+2, 32*8+3, 33*8+0, 33*8+1, 33*8+2, 33*8+3],
        yoffset=[i * 16 for i in range(16)],
        charinc=64 * 8)
    write_gfx(os.path.join(OUT_DIR, "sprites.bin"), sprites, 16, 16)

    # --- verifica visiva offline ---------------------------------------------
    print("\nFogli PNG di verifica (guardare le FORME, non i colori):")
    dump_sheet(os.path.join(VERIFY_DIR, "gng_chars.png"),   chars,   8,  8, 64, 1024, "caratteri")
    dump_sheet(os.path.join(VERIFY_DIR, "gng_tiles.png"),   tiles,   16, 16, 32, 512, "tile")
    dump_sheet(os.path.join(VERIFY_DIR, "gng_sprites.png"), sprites, 16, 16, 32, 512, "sprite")

    tot = (0x10000 - 0x6000) + (0x8000 + 0x2000) + 32768 \
        + len(chars) * 64 + len(tiles) * 256 + len(sprites) * 256
    print(f"\nFatto. Totale su SD: {tot} byte ({tot/1024/1024:.2f} MB)")
    print(f"Copiare la cartella '{OUT_DIR}' in /gng/ sulla SD.")

if __name__ == "__main__":
    main()

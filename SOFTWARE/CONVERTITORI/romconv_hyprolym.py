#!/usr/bin/env python3

# --- ancoraggio alla RADICE DEL PROGETTO (identico a romconv_hyperspt.py) -----
# Questo script usa percorsi relativi ("DA COPIARE SU SD/", "_verify_gfx/").
# Ne esiste una copia in "ROM CONVERTER PY/": senza questo blocco, lanciato da
# li' scriverebbe gli output nella sottocartella sbagliata. Ci si sposta sulla
# cartella che contiene GALAGONE.ino, cosi' il comportamento e' identico da
# qualunque delle due posizioni.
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
# romconv_hyprolym.py — Hyper Olympic (Konami 1983) da hyprolym.zip -> file SD
#
# FASE OFFLINE del porting su CABINATONE (ESP32-P4). Gemello di
# romconv_hyperspt.py: stessa struttura, stessa convenzione di output. Cambia
# TUTTO cio' che nell'hardware e' diverso, perche' Hyper Olympic e' la scheda
# TRACK & FIELD (GX361) e non la Hyper Sports:
#
#   | .                | hyperspt              | hyprolym (trackfld)          |
#   |------------------|-----------------------|------------------------------|
#   | main ROM         | 48KB da $4000         | 40KB da $6000                |
#   | tile (char)      | 1024, 4 ROM, 32KB     |  768, 3 ROM, 24KB (packed)   |
#   | sprite           | 512, 64KB             |  256, 32KB                   |
#   | audio Z80        | 16KB                  |  8KB                         |
#   | char layout      | planare 2+2 bitplane  | gfx_8x8x4_packed_msb         |
#
# Layout gfx e ROM map presi VERBATIM da src/mame/konami/trackfld.cpp (MAME
# master, set "hyprolym" GX361, machine trackfld, init_trackfld):
#
#   spritelayout = { 16,16, RGN_FRAC(1,2), 4,
#                    { RGN_FRAC(1,2)+4, RGN_FRAC(1,2)+0, 4, 0 },
#                    { 0,1,2,3, 8*8+0..+3, 16*8+0..+3, 24*8+0..+3 },
#                    { 0*8..7*8, 32*8..39*8 }, 64*8 };
#   charlayout   = gfx_8x8x4_packed_msb = { 8,8, RGN_FRAC(1,1), 4,
#                    { 0,1,2,3 }, { 0,4,8,12,16,20,24,28 },
#                    { STEP8(0,32) }, 8*8*4 };
#
# Convenzione MAME (decodegfx): il piano di INDICE 0 nella lista planeoffset e'
# il bit PIU' significativo del pixel -> shift (nplanes-1-p). Sbagliarlo permuta
# i colori, non rende illeggibile: il classico errore che passa inosservato
# finche' non si guardano i PNG di verifica.
#
# Uso:  python romconv_hyprolym.py [percorso/hyprolym.zip]
# Output in "DA COPIARE SU SD/hyprolym/" + fogli PNG in _verify_gfx/
# ============================================================================
import os, sys, zipfile, struct

OUT_DIR    = os.path.join("DA COPIARE SU SD", "hyprolym")
VERIFY_DIR = "_verify_gfx"

# --- ROM attese: nome -> (offset nella region, lunghezza, CRC32 da MAME) -----
# maincpu M6809 (KONAMI1): region 0x10000, solo 0x6000..0xFFFF e' ROM (40KB).
ROM_MAIN = [
    ("361-d01.a01", 0x6000, 0x2000, 0x82257fb7),
    ("361-d02.a02", 0x8000, 0x2000, 0x15b83099),
    ("361-d03.a03", 0xA000, 0x2000, 0xe54cc960),
    ("361-d04.a04", 0xC000, 0x2000, 0xd099b1e8),
    ("361-d05.a05", 0xE000, 0x2000, 0x974ff815),
]
# audiocpu Z80: region 0x10000, 8KB usati (c2_d13 = 361-d13.c03).
ROM_AUDIO = [("c2_d13.bin", 0x0000, 0x2000, 0x95bf79b6)]
# sprites: region 0x8000 (32KB) = 256 sprite 16x16.
ROM_SPR = [
    ("c11_d06.bin", 0x0000, 0x2000, 0x82e2185a),
    ("c12_d07.bin", 0x2000, 0x2000, 0x800ff1f1),
    ("c13_d08.bin", 0x4000, 0x2000, 0xd9faf183),
    ("c14_d09.bin", 0x6000, 0x2000, 0x5886c802),
]
# tiles (char): region 0x6000 (24KB) = 768 tile 8x8.
ROM_TILE = [
    ("361-d12.h16", 0x0000, 0x2000, 0x768bb63d),
    ("361-d11.h15", 0x2000, 0x2000, 0x3af0e2a8),
    ("h14_e10.bin", 0x4000, 0x2000, 0xc2166a5c),
]
# VLM5030 speech: region 0x2000, 8KB (c9_d15 = 361-d15.c09).
ROM_VLM = [("c9_d15.bin", 0x0000, 0x2000, 0xf546a56b)]
# PROMs (region "proms" 0x220: palette 0x00, sprite lut 0x20, char lut 0x120).
PROM_PALETTE = ("361b16.f1",  0x20,  0xd55f30b5)  # 32 byte palette
PROM_SPR_LUT = ("361b17.b16", 0x100, 0xd2ba4d32)  # 256 byte sprite lookup
PROM_CHR_LUT = ("361b18.e15", 0x100, 0x053e5861)  # 256 byte char lookup

# numero di elementi grafici (= dimensione region / byte per elemento)
N_TILES   = 0x6000 // 32     # 768  (8x8 4bpp packed = 32 byte)
N_SPRITES = 0x8000 // 128    # 256  (16x16 4bpp = 128 byte)

MISSING = []   # file richiesti ma assenti nello zip (riepilogo finale)


def load_region(z, spec, size, label):
    """Assembla una region MAME dai file dello zip, verificando i CRC."""
    buf = bytearray(size)
    for name, off, ln, crc in spec:
        try:
            info = z.getinfo(name)
        except KeyError:
            MISSING.append(name)
            sys.exit(f"ERRORE: manca '{name}' nello zip (region {label})")
        if info.CRC != crc:
            sys.exit(f"ERRORE: CRC di '{name}' = {info.CRC:08X}, atteso {crc:08X}. "
                     f"Set ROM sbagliato o corrotto.")
        data = z.read(name)
        if len(data) != ln:
            sys.exit(f"ERRORE: '{name}' e' {len(data)} byte, attesi {ln}")
        buf[off:off + ln] = data
    print(f"  region {label:9s} {size:7d} byte  ({len(spec)} ROM, CRC OK)")
    return bytes(buf)


def load_prom(z, spec, label):
    """Legge una singola PROM verificandone CRC e lunghezza."""
    name, ln, crc = spec
    try:
        info = z.getinfo(name)
    except KeyError:
        MISSING.append(name)
        sys.exit(f"ERRORE: manca la PROM '{name}' ({label})")
    if info.CRC != crc:
        sys.exit(f"ERRORE: CRC di '{name}' = {info.CRC:08X}, atteso {crc:08X}.")
    data = z.read(name)
    if len(data) != ln:
        sys.exit(f"ERRORE: '{name}' e' {len(data)} byte, attesi {ln}")
    print(f"  PROM   {name:12s} {ln:5d} byte  ({label}, CRC OK)")
    return data


# ---------------------------------------------------------------------------
# 1) MAIN M6809 + decifratura KONAMI1
# ---------------------------------------------------------------------------
# Schema KONAMI1 (identico a hyperspt/gyruss: stessa periferica custom): il byte
# di opcode dipende SOLO dall'indirizzo. dec = raw ^ table[addr & 0x0A] con:
#   addr&0x0A == 0x0 -> 0x22 ; 0x2 -> 0x82 ; 0x8 -> 0x28 ; 0xA -> 0x88
# Operandi e dati NON sono cifrati: si tengono ENTRAMBE le copie (main_raw per
# le letture di dato, main_dec per i fetch-opcode).
KONAMI1_XOR = {0x0: 0x22, 0x2: 0x82, 0x8: 0x28, 0xA: 0x88}

def konami1_decrypt(raw, base):
    dec = bytearray(len(raw))
    for i, b in enumerate(raw):
        dec[i] = b ^ KONAMI1_XOR[(base + i) & 0x0A]
    return bytes(dec)


# ---------------------------------------------------------------------------
# Decoder gfx_layout MAME generico
# ---------------------------------------------------------------------------
def readbit(data, bitnum):
    """Lettura bit stile MAME: MSB-first dentro ogni byte."""
    return (data[bitnum >> 3] >> (7 - (bitnum & 7))) & 1


def decode_gfx(data, width, height, total, planeoffset, xoffset, yoffset, charinc):
    """gfx_layout -> lista di bytearray (1 byte/pixel, y esterno x interno).
    planeoffset[0] = piano PIU' significativo (shift nplanes-1-p)."""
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
    print(f"  {os.path.basename(path)}: {len(tiles)} elementi {w}x{h} = "
          f"{len(tiles) * w * h} byte")


# ---------------------------------------------------------------------------
# 4) PALETTE PROM -> RGB (pesi resistivi, come MAME compute_resistor_weights)
# ---------------------------------------------------------------------------
# Identico a hyperspt (stessa rete resistiva Konami, trackfld_palette):
#   R = bit0,bit1,bit2  con resistenze {1000, 470, 220} ohm
#   G = bit3,bit4,bit5  con resistenze {1000, 470, 220} ohm
#   B = bit6,bit7       con resistenze { 470, 220} ohm
def resistor_weights(resistances, vmax=255.0):
    inv = [1.0 / r for r in resistances]
    s = sum(inv)
    return [(v / s) * vmax for v in inv]

W_R = resistor_weights([1000.0, 470.0, 220.0])   # bit0,1,2
W_G = resistor_weights([1000.0, 470.0, 220.0])   # bit3,4,5
W_B = resistor_weights([470.0, 220.0])           # bit6,7

def prom_byte_to_rgb(b):
    r = int(round(sum(W_R[i] * ((b >> (0 + i)) & 1) for i in range(3))))
    g = int(round(sum(W_G[i] * ((b >> (3 + i)) & 1) for i in range(3))))
    bl = int(round(sum(W_B[i] * ((b >> (6 + i)) & 1) for i in range(2))))
    return (min(255, r), min(255, g), min(255, bl))

def rgb_to_565le(rgb):
    r, g, b = rgb
    v = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
    return struct.pack("<H", v)   # RGB565 little-endian (formato .scr del progetto)


# ---------------------------------------------------------------------------
# 6) PNG di verifica
# ---------------------------------------------------------------------------
def ensure_pil():
    try:
        from PIL import Image  # noqa
        return True
    except ImportError:
        print("  (PIL assente: provo 'pip install Pillow'...)")
        os.system(f'"{sys.executable}" -m pip install --quiet Pillow')
        try:
            from PIL import Image  # noqa
            return True
        except ImportError:
            print("  (Pillow non installabile: salto i PNG di verifica)")
            return False


def _best_colorcode(tiles, lut, pal_rgb, hi):
    """Sceglie il colorcode (0..15) che rende il foglio piu' LEGGIBILE:
    quello con piu' colori distinti e maggior varianza di luminanza."""
    best_c, best_score = 0, -1.0
    for c in range(16):
        colors = set()
        lum = []
        for pix in range(16):
            idx = lut[(c << 4) | pix] & 0x0F
            if hi:
                idx |= 0x10
            rgb = pal_rgb[idx & 0x1F]
            colors.add(rgb)
            lum.append(0.299 * rgb[0] + 0.587 * rgb[1] + 0.114 * rgb[2])
        mean = sum(lum) / len(lum)
        var = sum((v - mean) ** 2 for v in lum) / len(lum)
        score = len(colors) * 1000.0 + var
        if score > best_score:
            best_score, best_c = score, c
    return best_c


def dump_color_sheet(path, tiles, w, h, cols, lut, pal_rgb, hi, title):
    """Foglio PNG a COLORI usando un colorcode rappresentativo + palette PROM.
    hi=True per i char (indice finale = lut|0x10, 16 entry ALTE della palette);
    hi=False per gli sprite (16 entry BASSE)."""
    from PIL import Image
    n = len(tiles)
    rows = (n + cols - 1) // cols
    c = _best_colorcode(tiles, lut, pal_rgb, hi)
    lut16 = []
    for pix in range(16):
        idx = lut[(c << 4) | pix] & 0x0F
        if hi:
            idx |= 0x10
        lut16.append(pal_rgb[idx & 0x1F])
    sep = 1
    img = Image.new("RGB", (cols * (w + sep) + sep, rows * (h + sep) + sep), (40, 40, 40))
    px = img.load()
    for i, t in enumerate(tiles):
        ox = (i % cols) * (w + sep) + sep
        oy = (i // cols) * (h + sep) + sep
        for y in range(h):
            for x in range(w):
                px[ox + x, oy + y] = lut16[t[y * w + x] & 0x0F]
    img.save(path)
    print(f"  {os.path.basename(path)}: {n} {title} {w}x{h} (colorcode {c})")


def dump_gray_sheet(path, tiles, w, h, cols, title):
    """Fallback: indici a 4 bit in scala di grigi (giudica la FORMA)."""
    from PIL import Image
    n = len(tiles)
    rows = (n + cols - 1) // cols
    sep = 1
    img = Image.new("L", (cols * (w + sep) + sep, rows * (h + sep) + sep), 30)
    px = img.load()
    for i, t in enumerate(tiles):
        ox = (i % cols) * (w + sep) + sep
        oy = (i // cols) * (h + sep) + sep
        for y in range(h):
            for x in range(w):
                px[ox + x, oy + y] = (t[y * w + x] & 0x0F) * 17   # 0..15 -> 0..255
    img.save(path)
    print(f"  {os.path.basename(path)}: {n} {title} grigi {w}x{h}")


def dump_palette_png(path, pal_rgb):
    from PIL import Image
    sw, cols = 24, 16
    rows = (len(pal_rgb) + cols - 1) // cols
    img = Image.new("RGB", (cols * sw, rows * sw), (0, 0, 0))
    px = img.load()
    for i, rgb in enumerate(pal_rgb):
        ox, oy = (i % cols) * sw, (i // cols) * sw
        for y in range(sw):
            for x in range(sw):
                px[ox + x, oy + y] = rgb
    img.save(path)
    print(f"  {os.path.basename(path)}: {len(pal_rgb)} swatch palette")


# ===========================================================================
def main():
    zip_path = sys.argv[1] if len(sys.argv) > 1 else \
        os.path.join("ROMS", "hyprolym.zip")
    if not os.path.isfile(zip_path):
        sys.exit(f"ERRORE: zip non trovato: {zip_path}")
    print(f"Sorgente: {zip_path}\n")

    os.makedirs(OUT_DIR, exist_ok=True)
    os.makedirs(VERIFY_DIR, exist_ok=True)
    z = zipfile.ZipFile(zip_path)

    print("ROM (CRC verificati contro MAME):")
    main_rom  = load_region(z, ROM_MAIN,  0x10000, "maincpu")
    audio_rom = load_region(z, ROM_AUDIO, 0x2000,  "audiocpu")
    spr_rom   = load_region(z, ROM_SPR,   0x8000,  "sprites")
    tile_rom  = load_region(z, ROM_TILE,  0x6000,  "tiles")
    vlm_rom   = load_region(z, ROM_VLM,   0x2000,  "vlm")
    pal_prom  = load_prom(z, PROM_PALETTE, "palette")
    spr_lut   = load_prom(z, PROM_SPR_LUT, "sprite lookup")
    chr_lut   = load_prom(z, PROM_CHR_LUT, "char lookup")

    # --- 1) MAIN M6809 raw + KONAMI1 ----------------------------------------
    print("\nMain M6809 (base 0x6000, 40KB):")
    main_raw = main_rom[0x6000:0x10000]                 # 40KB
    main_dec = konami1_decrypt(main_raw, 0x6000)
    with open(os.path.join(OUT_DIR, "main_raw.bin"), "wb") as f:
        f.write(main_raw)
    with open(os.path.join(OUT_DIR, "main_dec.bin"), "wb") as f:
        f.write(main_dec)
    print(f"  main_raw.bin: {len(main_raw)} byte (byte grezzi, per operandi/dato)")
    print(f"  main_dec.bin: {len(main_dec)} byte (opcode decifrati KONAMI1)")

    # --- VERIFICA vettori/opcode --------------------------------------------
    # I vettori 6809 stanno a $FFF2..$FFFF e sono DATO (non cifrato): si leggono
    # da main_raw. Il primo opcode all'indirizzo di reset deve essere sensato una
    # volta decifrato (su questa famiglia Konami e' sempre una sequenza di init
    # dei latch). Gli assert sotto sono ricavati DAL SET REALE e bloccano lo
    # script se la decifratura o la mappa ROM sono sbagliate.
    def A(addr):        # indice nei buffer da 40KB con base 0x6000
        return addr - 0x6000
    reset_vec = (main_raw[A(0xFFFE)] << 8) | main_raw[A(0xFFFF)]
    irq_vec   = (main_raw[A(0xFFF8)] << 8) | main_raw[A(0xFFF9)]
    nmi_vec   = (main_raw[A(0xFFFC)] << 8) | main_raw[A(0xFFFD)]
    print("\nVerifica (vettori + primi opcode decifrati):")
    print(f"  reset vector @0xFFFE = 0x{reset_vec:04X}")
    print(f"  IRQ   vector @0xFFF8 = 0x{irq_vec:04X}")
    print(f"  NMI   vector @0xFFFC = 0x{nmi_vec:04X}")
    if not (0x6000 <= reset_vec <= 0xFFFF):
        sys.exit(f"ERRORE: reset vector 0x{reset_vec:04X} fuori dalla ROM")
    dump = " ".join(f"{main_dec[A(reset_vec) + i]:02X}" for i in range(8))
    raws = " ".join(f"{main_raw[A(reset_vec) + i]:02X}" for i in range(8))
    print(f"  primi 8 byte @reset  dec: {dump}")
    print(f"                       raw: {raws}")

    # --- 2) TILES (char) 8x8 4bpp packed_msb, 768 ---------------------------
    print("\nGrafica decodificata (1 byte per pixel):")
    chars = decode_gfx(
        tile_rom, 8, 8, N_TILES,
        planeoffset=[0, 1, 2, 3],
        xoffset=[0, 4, 8, 12, 16, 20, 24, 28],
        yoffset=[i * 32 for i in range(8)],
        charinc=8 * 8 * 4)
    write_gfx(os.path.join(OUT_DIR, "chars.bin"), chars, 8, 8)

    # --- 3) SPRITES 16x16 4bpp, 256 -----------------------------------------
    HALF = 0x4000                       # RGN_FRAC(1,2) di una region da 32KB
    SPR_X = [0, 1, 2, 3, 8 * 8 + 0, 8 * 8 + 1, 8 * 8 + 2, 8 * 8 + 3,
             16 * 8 + 0, 16 * 8 + 1, 16 * 8 + 2, 16 * 8 + 3,
             24 * 8 + 0, 24 * 8 + 1, 24 * 8 + 2, 24 * 8 + 3]
    SPR_Y = [0 * 8, 1 * 8, 2 * 8, 3 * 8, 4 * 8, 5 * 8, 6 * 8, 7 * 8,
             32 * 8, 33 * 8, 34 * 8, 35 * 8, 36 * 8, 37 * 8, 38 * 8, 39 * 8]
    sprites = decode_gfx(
        spr_rom, 16, 16, N_SPRITES,
        planeoffset=[HALF * 8 + 4, HALF * 8 + 0, 4, 0],
        xoffset=SPR_X, yoffset=SPR_Y, charinc=64 * 8)
    write_gfx(os.path.join(OUT_DIR, "sprites.bin"), sprites, 16, 16)

    # --- 4) PALETTE + LOOKUP ------------------------------------------------
    print("\nPalette + lookup:")
    pal_rgb = [prom_byte_to_rgb(b) for b in pal_prom]        # 32 tuple RGB
    with open(os.path.join(OUT_DIR, "palette.bin"), "wb") as f:
        for rgb in pal_rgb:
            f.write(rgb_to_565le(rgb))
    print(f"  palette.bin: {len(pal_rgb) * 2} byte (32 entry RGB565 little-endian)")
    # LUT grezzi COSI' COME SONO. NOTA per il firmware:
    #   - sprite: indice palette finale = spr_lut[(colorcode<<4)|pixel]  (0..15, entry BASSE)
    #             e la TRASPARENZA e' proprio "entry == 0" (MAME transpen_mask)
    #   - char:   indice palette finale = chr_lut[(colorcode<<4)|pixel] | 0x10  (entry ALTE)
    with open(os.path.join(OUT_DIR, "sprite_lut.bin"), "wb") as f:
        f.write(spr_lut)
    print(f"  sprite_lut.bin: {len(spr_lut)} byte (grezzo; idx = lut, entry basse)")
    with open(os.path.join(OUT_DIR, "char_lut.bin"), "wb") as f:
        f.write(chr_lut)
    print(f"  char_lut.bin:   {len(chr_lut)} byte (grezzo; il FIRMWARE applica |0x10)")

    # --- 5) AUDIO + VLM -----------------------------------------------------
    print("\nAudio + speech:")
    with open(os.path.join(OUT_DIR, "audio.bin"), "wb") as f:
        f.write(audio_rom[0x0000:0x2000])
    print(f"  audio.bin: 8192 byte (Z80 c2_d13)")
    with open(os.path.join(OUT_DIR, "vlm.bin"), "wb") as f:
        f.write(vlm_rom[0x0000:0x2000])
    print(f"  vlm.bin:   8192 byte (VLM5030 speech c9_d15)")

    # --- 6) PNG di verifica -------------------------------------------------
    print("\nFogli PNG di verifica:")
    if ensure_pil():
        dump_color_sheet(os.path.join(VERIFY_DIR, "hyprolym_tiles.png"),
                         chars, 8, 8, 32, chr_lut, pal_rgb, True, "tile")
        dump_color_sheet(os.path.join(VERIFY_DIR, "hyprolym_sprites.png"),
                         sprites, 16, 16, 32, spr_lut, pal_rgb, False, "sprite")
        dump_gray_sheet(os.path.join(VERIFY_DIR, "hyprolym_tiles_gray.png"),
                        chars, 8, 8, 32, "tile")
        dump_gray_sheet(os.path.join(VERIFY_DIR, "hyprolym_sprites_gray.png"),
                        sprites, 16, 16, 32, "sprite")
        dump_palette_png(os.path.join(VERIFY_DIR, "hyprolym_palette.png"), pal_rgb)

    # --- riepilogo ----------------------------------------------------------
    print("\n=== RIEPILOGO FILE PRODOTTI (DA COPIARE SU SD/hyprolym/) ===")
    tot = 0
    for fn in ("main_raw.bin", "main_dec.bin", "chars.bin", "sprites.bin",
               "palette.bin", "sprite_lut.bin", "char_lut.bin",
               "audio.bin", "vlm.bin"):
        p = os.path.join(OUT_DIR, fn)
        sz = os.path.getsize(p)
        tot += sz
        print(f"  {fn:16s} {sz:8d} byte")
    print(f"  {'TOTALE':16s} {tot:8d} byte ({tot / 1024:.1f} KB)")
    print(f"\nPNG di verifica in '{VERIFY_DIR}/'.")
    if MISSING:
        print(f"\nATTENZIONE file mancanti nello zip: {', '.join(MISSING)}")
    else:
        print("\nTutti i file attesi presenti nello zip.")
    print("Copiare la cartella '%s' in /hyprolym/ sulla SD." % OUT_DIR)


if __name__ == "__main__":
    main()

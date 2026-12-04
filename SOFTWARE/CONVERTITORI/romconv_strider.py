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
# romconv_strider.py — Strider (Capcom 1989, CPS-1) da strider.zip -> SD
#
# FASE 1 del porting su CABINATONE (ESP32-P4). Set ROM: **strider**
# (USA, B-Board 89624B-2), tutti i 16 CRC verificati contro ROM_START(strider)
# di src/mame/capcom/cps1.cpp (MAME master).
#
# ⭐ STESSO HARDWARE DI GHOULS'N GHOSTS (romconv_ghouls.py), con TRE differenze:
#   1. il mapper della grafica e' **ST24M1** invece di DM620
#      (cps1_v.cpp: {"strider", CPS_B_01, mapper_ST24M1}) -> banchi 0x8000+0x8000
#      invece di 0x8000+0x2000+0x2000, e la region "gfx" e' di **4 MB** non 3;
#   2. la ROM grande del 68000 e' **ROM_LOAD16_WORD_SWAP** (in ghouls era
#      ROM_LOAD16_WORD), quindi i suoi byte vanno scambiati a coppie — vedi la
#      nota su build_main();
#   3. c'e' l'**OKI6295** con 256 KB di campioni (18.11c + 19.12c): ghouls non
#      aveva ROM di campioni, qui servono e vanno sulla SD.
#
# COSA PRODUCE (in "DA COPIARE SU SD/strider/"):
#   code.bin  1 MB    ROM 68000, region "maincpu" gia' interlacciata (big-endian)
#   snd.bin   96 KB   region "audiocpu": 0x0000-0x7fff fisso + 2 banchi da 16K
#   gfx.bin   4 MB    region "gfx" INTERLACCIATA come la vuole MAME, verbatim
#   oki.bin   256 KB  region "oki": campioni ADPCM del MSM6295
#
# ⭐ PERCHE' gfx.bin resta "grezza" invece di essere espansa a 1 byte/pixel: su
# CPS-1 la STESSA area di ROM serve a tre formati diversi (8x8, 16x16, 32x32)
# che si sovrappongono. La region ha pero' struttura uniforme:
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
#   Il firmware legge 4 MB dalla SD e li espande UNA VOLTA in PSRAM a 8 MB
#   (1 byte/pixel), tenendo la SD a 4 MB e senza casi speciali nel renderer.
#
# Uso:  python romconv_strider.py [percorso/strider.zip]
# ============================================================================
import sys, zipfile, struct

OUT_DIR    = _os.path.join("DA COPIARE SU SD", "strider")
VERIFY_DIR = "_verify_gfx"

# --- region "maincpu" (CODE_SIZE, strider ne usa 0x100000) ------------------
# ROM_LOAD16_BYTE: passo 2 (offset pari = byte ALTO del word big-endian)
# ROM_LOAD16_WORD_SWAP: il file va scritto con i byte scambiati a coppie.
ROM_MAIN_BYTE = [
    ("30.11f", 0x00000, 0x20000, 0xda997474),
    ("35.11h", 0x00001, 0x20000, 0x5463aaa3),
    ("31.12f", 0x40000, 0x20000, 0xd20786db),
    ("36.12h", 0x40001, 0x20000, 0x21aa2863),
]
ROM_MAIN_WORD_SWAP = [
    ("st-14.8h", 0x80000, 0x80000, 0x9b3cfc08),      # nello zoccolo "32"
]
# --- region "audiocpu" 0x18000: 0x8000 fisso + ROM_CONTINUE a 0x10000 -------
SND_NAME, SND_CRC = "09.12b", 0x2ed403bc
# --- region "oki" 0x40000: campioni ADPCM del MSM6295 -----------------------
ROM_OKI = [
    ("18.11c", 0x00000, 0x20000, 0x4386bc80),
    ("19.12c", 0x20000, 0x20000, 0x444536d7),
]
# --- region "gfx" 0x400000 --------------------------------------------------
# ROM_LOAD64_WORD: word (2 byte) a passo 8 byte. Otto ROM da 512K = 4 MB pieni.
# ⚠️ L'ORDINE NON E' QUELLO DEI NOMI: e' quello degli zoccoli sulla scheda B.
ROM_GFX_WORD = [
    ("st-2.8a",   0x000000, 0x4eee9aea),   # zoccolo "6"
    ("st-11.10a", 0x000002, 0x2d7f21e4),   # zoccolo "8"
    ("st-5.4a",   0x000004, 0x7705aa46),   # zoccolo "2"
    ("st-9.6a",   0x000006, 0x5b18b722),   # zoccolo "4"
    ("st-1.7a",   0x200000, 0x005f000b),   # zoccolo "5"
    ("st-10.9a",  0x200002, 0xb9441519),   # zoccolo "7"
    ("st-4.3a",   0x200004, 0xb7d04e8b),   # zoccolo "1"
    ("st-8.5a",   0x200006, 0x6b4713b4),   # zoccolo "3"
]

GFX_SIZE  = 0x400000
CODE_SIZE = 0x100000
SND_SIZE  = 0x18000
OKI_SIZE  = 0x40000


def check_crc(z, name, crc):
    try:
        info = z.getinfo(name)
    except KeyError:
        sys.exit(f"ERRORE: manca '{name}' nello zip")
    if info.CRC != crc:
        sys.exit(f"ERRORE: CRC di '{name}' = {info.CRC:08X}, atteso {crc:08X}.\n"
                 f"        Set ROM sbagliato: serve il parent 'strider'\n"
                 f"        (USA, B-Board 89624B-2), non striderua/striderj/striderjr.")


def read_sized(z, name, ln):
    data = z.read(name)
    if len(data) != ln:
        sys.exit(f"ERRORE: '{name}' e' {len(data)} byte, attesi {ln}")
    return data


def build_main(z):
    buf = bytearray(b"\xff" * CODE_SIZE)
    for name, off, ln, crc in ROM_MAIN_BYTE:
        check_crc(z, name, crc)
        buf[off:off + ln * 2:2] = read_sized(z, name, ln)
    for name, off, ln, crc in ROM_MAIN_WORD_SWAP:
        check_crc(z, name, crc)
        data = read_sized(z, name, ln)
        # ⭐ ROM_LOAD16_WORD_**SWAP**: i byte del file vanno scambiati a coppie
        # per ottenere il flusso big-endian che vede il 68000. In ghouls la ROM
        # equivalente era ROM_LOAD16_WORD (nessuno scambio): e' l'unica
        # differenza fra i due converter su questa region, e non e' un
        # dettaglio — sbagliandola il gioco parte e poi impazzisce sui dati.
        # VERIFICATO sui byte, non dedotto: nelle tabelle di st-14.8h ci sono
        # sequenze ASCII crescenti ("...23456789...", "...LMNOP...") che si
        # leggono in ordine SOLO con lo scambio; senza, escono a coppie
        # trasposte ("3254 7638 94").
        sw = bytearray(data)
        sw[0::2], sw[1::2] = data[1::2], data[0::2]
        buf[off:off + ln] = sw
    return bytes(buf)


def build_snd(z):
    check_crc(z, SND_NAME, SND_CRC)
    data = read_sized(z, SND_NAME, 0x10000)
    buf = bytearray(SND_SIZE)
    buf[0x00000:0x08000] = data[0x0000:0x8000]   # ROM_LOAD     -> 0x0000 (fisso)
    buf[0x10000:0x18000] = data[0x8000:0x10000]  # ROM_CONTINUE -> 0x10000 (2 banchi)
    return bytes(buf)


def build_oki(z):
    buf = bytearray(OKI_SIZE)
    for name, off, ln, crc in ROM_OKI:
        check_crc(z, name, crc)
        buf[off:off + ln] = read_sized(z, name, ln)
    return bytes(buf)


def build_gfx(z):
    buf = bytearray(GFX_SIZE)
    for name, off, crc in ROM_GFX_WORD:
        check_crc(z, name, crc)
        data = read_sized(z, name, 0x80000)
        end = (off & ~7) + 0x200000        # 0x40000 word x 8 byte = 2 MB di span
        buf[off + 0:end:8] = data[0::2]
        buf[off + 1:end:8] = data[1::2]
    return bytes(buf)


# ---------------------------------------------------------------- decodifica
def rows_from_gfx(gfx, first_row, n_rows):
    """Espande n_rows righe da 16 pixel (8 byte ciascuna) a 1 byte/pixel."""
    out = []
    for r in range(first_row, first_row + n_rows):
        b = gfx[r * 8:r * 8 + 8]
        px = bytearray(16)
        for half in (0, 1):
            b0, b1, b2, b3 = b[half * 4], b[half * 4 + 1], b[half * 4 + 2], b[half * 4 + 3]
            for x in range(8):
                m = 0x80 >> x
                px[half * 8 + x] = ((b3 & m and 8) or 0) | ((b2 & m and 4) or 0) | \
                                   ((b1 & m and 2) or 0) | ((b0 & m and 1) or 0)
        out.append(px)
    return out


def tiles16(gfx, first, n):
    out = []
    for t in range(first, first + n):
        rows = rows_from_gfx(gfx, t * 16, 16)
        px = bytearray(16 * 16)
        for y in range(16):
            px[y * 16:(y + 1) * 16] = rows[y]
        out.append(px)
    return out


def tiles8(gfx, first, n, half):
    out = []
    for t in range(first, first + n):
        rows = rows_from_gfx(gfx, t * 8, 8)
        px = bytearray(8 * 8)
        for y in range(8):
            px[y * 8:(y + 1) * 8] = rows[y][half * 8:half * 8 + 8]
        out.append(px)
    return out


def tiles32(gfx, first, n):
    out = []
    for t in range(first, first + n):
        rows = rows_from_gfx(gfx, t * 64, 64)
        px = bytearray(32 * 32)
        for y in range(32):
            px[y * 32:y * 32 + 16] = rows[2 * y]
            px[y * 32 + 16:(y + 1) * 32] = rows[2 * y + 1]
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
        sub = Image.new("L", (w, h))
        sub.putdata([v * 255 // mx for v in t])
        img.paste(sub, ((i % cols) * w, (i // cols) * h))
    img.save(path)
    print(f"  {path}: {n} {title} ({w}x{h}), pixel max = {mx}")


def main():
    zip_path = sys.argv[1] if len(sys.argv) > 1 else _os.path.join("ROMS", "strider.zip")
    if not _os.path.isfile(zip_path):
        sys.exit(f"ERRORE: zip non trovato: {zip_path}")
    print(f"Sorgente: {zip_path}\n")
    _os.makedirs(OUT_DIR, exist_ok=True)
    _os.makedirs(VERIFY_DIR, exist_ok=True)
    z = zipfile.ZipFile(zip_path)

    print("ROM (CRC verificati contro ROM_START(strider) di MAME):")
    main_rom = build_main(z); print(f"  maincpu   {len(main_rom):8d} byte (68000, big-endian)")
    snd_rom  = build_snd(z);  print(f"  audiocpu  {len(snd_rom):8d} byte (Z80 + 2 banchi)")
    oki_rom  = build_oki(z);  print(f"  oki       {len(oki_rom):8d} byte (campioni MSM6295)")
    gfx      = build_gfx(z);  print(f"  gfx       {len(gfx):8d} byte (interlacciata)")

    # vettori del 68000: prova che l'interlacciamento pari/dispari e' giusto
    ssp, pc = struct.unpack(">II", main_rom[0:8])
    print(f"\n  vettore RESET: SSP={ssp:08X}  PC={pc:08X}", end="")
    if ssp >> 16 != 0x00ff or pc >= CODE_SIZE:
        sys.exit("  <-- NON e' un vettore 68000 valido: interlacciamento sbagliato!")
    print("  (SSP nella RAM 0xFF0000, PC dentro la ROM: OK)")

    for nm, data in (("code.bin", main_rom), ("snd.bin", snd_rom),
                     ("oki.bin", oki_rom), ("gfx.bin", gfx)):
        with open(_os.path.join(OUT_DIR, nm), "wb") as f:
            f.write(data)
        print(f"  {_os.path.join(OUT_DIR, nm)}: {len(data)} byte")

    # ⭐ I fogli PNG vanno presi DOVE IL MAPPER MANDA I TILE, non a offset 0:
    # con ST24M1 i caratteri 8x8 dello scroll1 stanno nel banco 1, cioe' agli
    # indici 0xF000+ (codice 0x7000-0x7fff -> 0x8000 + (code & 0x7fff)).
    print("\nFogli PNG di verifica (guardare le FORME):")
    dump_sheet(_os.path.join(VERIFY_DIR, "strider_chars.png"),
               tiles8(gfx, 0xF000, 256, 0), 8, 8, 32, "caratteri 8x8 (set 0, banco 1)")
    # ⚠️ i primi 256 tile 16x16 sono riempitivo a righe: gli sprite veri
    # (macchinari, soldati, il rampino) cominciano da 0x1000.
    dump_sheet(_os.path.join(VERIFY_DIR, "strider_sprites.png"),
               tiles16(gfx, 0x1000, 256), 16, 16, 32, "sprite 16x16")
    dump_sheet(_os.path.join(VERIFY_DIR, "strider_tiles32.png"),
               tiles32(gfx, 0x400, 64), 32, 32, 16, "tile 32x32 (scroll3)")

    tot = len(main_rom) + len(snd_rom) + len(oki_rom) + len(gfx)
    print(f"\nFatto. Totale su SD: {tot} byte ({tot/1024/1024:.2f} MB)")
    print(f"Copiare la cartella '{OUT_DIR}' in /strider/ sulla SD.")


if __name__ == "__main__":
    main()

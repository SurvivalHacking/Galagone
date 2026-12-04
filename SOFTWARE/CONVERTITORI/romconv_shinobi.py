#!/usr/bin/env python3

# --- ancoraggio alla RADICE DEL PROGETTO -------------------------------------
# Come gli altri romconv_*.py: ne esiste una copia in "ROM CONVERTER PY/" e senza
# questo blocco, lanciata da li', non troverebbe ROMS/ e scriverebbe gli output
# nella sottocartella. Ci si sposta sulla cartella che contiene GALAGONE.ino.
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
# romconv_shinobi.py — Shinobi (Sega, 1987) -> binari per la SD del CABINATONE.
#
# ⭐ IL SET E' `shinobi` = **System 16A, set 6, NON PROTETTO**.
#    Verificato su src/mame/sega/segas16a.cpp (MAME master):
#      GAME(1987, shinobi, 0, system16a, shinobi, segas16a_state, init_generic, ...
#           "Shinobi (set 6, System 16A) (unprotected)")
#    cioe' machine `system16a` (NON `system16a_fd1094`) e `init_generic` (NON
#    init_shinobi*_5358): **niente FD1094, niente MC-8123, niente chiave**.
#    ⚠️ NON confondere col parent di segas16b.cpp: gli altri Shinobi (set 1..5)
#    sono cifrati o sono System 16B. La firma che distingue il 16A dal 16B in
#    questo zip e' l'audio: **7751.bin + epr-11268** (N7751 + DAC) invece
#    dell'uPD7759 del 16B.
#
# Region cosi' come le costruisce ROM_START(shinobi), senza espandere le tile:
# su SD va il formato NATIVO e l'espansione la fa il firmware in PSRAM al boot
# (stessa scelta di ghouls/outrun: la SD e' lenta, la PSRAM no).
#
# ⚠️ DUE dettagli che NON sono come negli altri porting:
#   1. gli sprite usano ROM_LOAD16_BYTE **con ROM_CONTINUE**: ogni ROM da 64K si
#      spezza in due meta' da 32K, la prima a 0x0N000 e la seconda a 0x4N000.
#      Sbagliando questo, la meta' alta di ogni banco resta vuota e mancano
#      la meta' dei fotogrammi di animazione.
#   2. la region sprite e' ROM_REGION16_BE, ma il renderer la legge a WORD.
#      Qui la scriviamo gia' **little-endian** (byte basso per primo) cosi' il
#      firmware fa una lettura `uint16_t` diretta: e' la stessa lezione del
#      latch oggetti di ghouls, dove leggere big-endian come se fosse nativo
#      mandava tutti gli sprite fuori schermo.
# ============================================================================
import sys, zipfile, zlib, struct, hashlib

OUT_DIR    = _os.path.join("DA COPIARE SU SD", "shinobi")
VERIFY_DIR = "_verify_gfx"

# ----------------------------------------------------------------------------
# ROM_START(shinobi) di segas16a.cpp: nome -> CRC32 atteso. Ogni byte estratto
# viene confrontato, cosi' un set sbagliato si ferma qui invece che sul device.
CRC = {
    # 68000 (0x40000)
    "epr-12010.43": 0x7df7f4a2, "epr-12008.26": 0xf5ae64cd,
    "epr-12011.42": 0x9d46e707, "epr-12009.25": 0x7961d07e,
    # tiles (3 bitplane da 0x10000)
    "epr-11264.95": 0x46627e7d, "epr-11265.94": 0x87d0f321,
    "epr-11266.93": 0xefb4af87,
    # sprites (0x80000)
    "epr-11290.10": 0x611f413a, "epr-11294.11": 0x5eb00fc1,
    "epr-11291.17": 0x3c0797c0, "epr-11295.18": 0x25307ef8,
    "epr-11292.23": 0xc29ac34e, "epr-11296.24": 0x04a437f8,
    "epr-11293.29": 0x41f41063, "epr-11297.30": 0xb6e1fd72,
    # audio
    "epr-11267.12": 0xdd50b745,      # Z80 sonoro
    "7751.bin":     0x6a9534fc,      # ROM interna dell'N7751 (MCS-48)
    "epr-11268.1":  0x6d7966da,      # campioni letti dall'N7751
}

_z = None
def rd(name):
    """Legge un file dallo zip e ne verifica il CRC contro MAME."""
    d = _z.read(name)
    c = zlib.crc32(d) & 0xFFFFFFFF
    if c != CRC[name]:
        sys.exit(f"ERRORE: {name} CRC {c:08x}, atteso {CRC[name]:08x}")
    return d

# ----------------------------------------------------------------------------
def build_68k():
    """ROM_LOAD16_BYTE: il file 'even' (offset 0) da' il byte ALTO, l'altro il
    basso. Il 68000 e' big-endian, quindi cosi' esce gia' nell'ordine giusto e
    il firmware puo' leggerlo con (rom[a]<<8)|rom[a+1] senza altri giri."""
    out = bytearray(b'\xff' * 0x40000)
    for even, odd, base in (("epr-12010.43", "epr-12008.26", 0x00000),
                            ("epr-12011.42", "epr-12009.25", 0x20000)):
        e, o = rd(even), rd(odd)
        assert len(e) == len(o) == 0x10000
        out[base     : base + 2*len(e) : 2] = e
        out[base + 1 : base + 2*len(o) : 2] = o
    return bytes(out)

def build_tiles():
    """gfx1 = gfx_8x8x3_planar: 3 bitplane da 0x10000, uno per ROM.
    Il pixel (x,y) del tile n ha il bit del piano p in rom[p*0x10000 + n*8 + y],
    bit (7-x). 0x10000/8 = **8192 tile**, che e' esattamente l'ampiezza
    dell'indice a 13 bit del formato tile System 16A
    (code = ((data>>1)&0x1000) | (data&0xfff))."""
    out = rd("epr-11264.95") + rd("epr-11265.94") + rd("epr-11266.93")
    assert len(out) == 0x30000
    return out

def build_sprites():
    """ROM_REGION16_BE 0x80000 + ROM_LOAD16_BYTE/ROM_CONTINUE.

    Ogni coppia di ROM riempie 32K di word in DUE tranche (ROM_CONTINUE):
      byte pari (word alta) <- epr-1129{4,5,6,7}, byte dispari <- epr-1129{0,1,2,3}
      prima meta' del file  -> 0x0N000,  seconda meta' -> 0x4N000

    OUTPUT: word gia' in **little-endian** (basso, alto) — vedi l'intestazione.
    Ogni word = 4 pixel da 4 bit, dal nibble ALTO in giu' (il renderer di
    sega16sp.cpp legge >>12, >>8, >>4, >>0)."""
    out = bytearray(b'\x00' * 0x80000)
    pairs = (("epr-11290.10", "epr-11294.11", 0x00000),   # odd(low), even(high), base
             ("epr-11291.17", "epr-11295.18", 0x10000),
             ("epr-11292.23", "epr-11296.24", 0x20000),
             ("epr-11293.29", "epr-11297.30", 0x30000))
    for lo_name, hi_name, base in pairs:
        lo, hi = rd(lo_name), rd(hi_name)
        assert len(lo) == len(hi) == 0x10000
        # ROM_LOAD (prima meta' del file) e ROM_CONTINUE (seconda meta', +0x40000)
        for half, dst in ((0, base), (1, base + 0x40000)):
            src = slice(half * 0x8000, (half + 1) * 0x8000)
            l, h = lo[src], hi[src]
            out[dst     : dst + 0x10000 : 2] = l      # byte basso della word
            out[dst + 1 : dst + 0x10000 : 2] = h      # byte alto
    return bytes(out)

# ----------------------------------------------------------------------------
def tiles_8x8(gfx, first, count):
    """Decodifica tile 8x8 a 3 bitplane -> liste di 64 valori 0..7."""
    res = []
    for n in range(first, first + count):
        t = []
        for y in range(8):
            b0 = gfx[0x00000 + n*8 + y]
            b1 = gfx[0x10000 + n*8 + y]
            b2 = gfx[0x20000 + n*8 + y]
            for x in range(8):
                m = 1 << (7 - x)
                t.append(((b0 & m) and 1 or 0) |
                         ((b1 & m) and 2 or 0) |
                         ((b2 & m) and 4 or 0))
        res.append(t)
    return res

def sprite_strip(spr, word_first, rows, px_per_row=64):
    """Gli sprite System 16A non sono tile a dimensione fissa: sono sequenze di
    word (4 pixel da 4 bit) con pitch per riga deciso dalla tabella in RAM. Per
    la verifica li srotolo come una striscia larga px_per_row: basta a vedere se
    i pixel hanno struttura (forme, contorni) invece che rumore."""
    out = []
    w_per_row = px_per_row // 4
    for r in range(rows):
        row = []
        for c in range(w_per_row):
            off = (word_first + r*w_per_row + c) * 2
            if off + 2 > len(spr):
                row += [0]*4
                continue
            d = struct.unpack_from('<H', spr, off)[0]
            for s in (12, 8, 4, 0):
                row.append((d >> s) & 0xF)
        out.append(row)
    return out

def dump_sheet(path, tiles, w, h, cols, title):
    """Foglio PNG per la verifica VISIVA offline (niente debug on-device)."""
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

def dump_rows(path, rows, title):
    try:
        from PIL import Image
    except ImportError:
        return
    h, w = len(rows), len(rows[0])
    img = Image.new("L", (w, h), 0)
    img.putdata([v * 255 // 15 for r in rows for v in r])
    img.save(path)
    print(f"  {path}: {w}x{h} {title}")

# ----------------------------------------------------------------------------
def main():
    global _z
    zip_path = sys.argv[1] if len(sys.argv) > 1 else _os.path.join("ROMS", "shinobi.zip")
    if not _os.path.isfile(zip_path):
        sys.exit(f"ERRORE: zip non trovato: {zip_path}")
    print(f"Sorgente: {zip_path}\n")
    _os.makedirs(OUT_DIR, exist_ok=True)
    _os.makedirs(VERIFY_DIR, exist_ok=True)
    _z = zipfile.ZipFile(zip_path)

    print("Region (ogni file verificato per CRC contro ROM_START(shinobi)):")
    code   = build_68k()
    tiles  = build_tiles()
    spr    = build_sprites()
    snd    = rd("epr-11267.12")
    mcu    = rd("7751.bin")
    pcm    = rd("epr-11268.1")

    # I vettori sono la prova che l'interlacciamento pari/dispari e' giusto:
    # SSP deve cadere nella RAM di lavoro e PC dentro la ROM. Se si invertono i
    # file, esce spazzatura.
    # ⚠️ Il valore grezzo e' SSP=FFFFFF00 e NON e' un errore: il 68000 ha un bus
    # di 24 bit (-> 0xFFFF00) e la work RAM di system16a_map e'
    #   map(0xc70000, 0xc73fff).mirror(0x38c000)
    # cioe' e' RIPETUTA su tutti gli indirizzi che hanno quei bit di mirror.
    # Togliendoli: 0xFFFF00 & ~0x38C000 = **0xC73F00** = cima dei 16 KB di RAM.
    # Il controllo va quindi fatto DOPO aver applicato la maschera del mirror,
    # altrimenti si scambia un vettore giusto per un converter rotto.
    ssp, pc = struct.unpack(">II", code[0:8])
    ssp24 = ssp & 0xFFFFFF
    ssp_eff = ssp24 & ~0x38C000
    print(f"  maincpu  {len(code):8d} byte   RESET: SSP={ssp:08X} (-> {ssp_eff:06X}) PC={pc:08X}", end="")
    if not (0xc70000 <= ssp_eff <= 0xc73fff and pc % 2 == 0 and pc < 0x40000):
        sys.exit("  <-- vettore NON valido: interlacciamento sbagliato!")
    print("  (SSP nella work RAM, PC in ROM: OK)")
    print(f"  tiles    {len(tiles):8d} byte   3 bitplane da 0x10000 = 8192 tile 8x8")
    print(f"  sprites  {len(spr):8d} byte   word LE, 4 pixel da 4 bit, 8 banchi da 0x8000 word")
    print(f"  soundcpu {len(snd):8d} byte   Z80 @ 4 MHz")
    print(f"  n7751    {len(mcu):8d} byte   ROM interna MCS-48")
    print(f"  pcm      {len(pcm):8d} byte   campioni letti dall'N7751")

    print("\nFile su SD:")
    tot = 0
    for nm, data in (("code.bin", code), ("tiles.bin", tiles), ("sprites.bin", spr),
                     ("snd.bin", snd), ("mcu.bin", mcu), ("pcm.bin", pcm)):
        p = _os.path.join(OUT_DIR, nm)
        with open(p, "wb") as f:
            f.write(data)
        tot += len(data)
        print(f"  {p:44s} {len(data):8d} byte  MD5 {hashlib.md5(data).hexdigest()}")

    print("\nFogli PNG di verifica (guardare le FORME, i colori stanno nella palette RAM):")
    dump_sheet(_os.path.join(VERIFY_DIR, "shinobi_tiles.png"),
               tiles_8x8(tiles, 0, 1024), 8, 8, 64, "tile 8x8 3bpp")
    dump_rows(_os.path.join(VERIFY_DIR, "shinobi_sprites.png"),
              sprite_strip(spr, 0, 256), "sprite srotolati (banco 0)")

    print(f"\nFatto. Totale su SD: {tot} byte ({tot/1024/1024:.2f} MB)")
    print(f"Copiare la cartella '{OUT_DIR}' in /shinobi/ sulla SD.")

if __name__ == "__main__":
    main()

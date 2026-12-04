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
# romconv_batsugun.py — BATSUGUN (Toaplan 1993) da batsugun.zip -> SD
#
# Hardware TP-030: 68000 a 16 MHz + **NEC V25** sonoro (TS-007-SPY) +
# **DUE** chip video **GP9001** + YM2151 + MSM6295. Schermo 320x240 ruotato
# di 90 gradi (verticale, `TOA_ROTATE_GRAPHICS_CCW` in FBNeo, ROT270 in MAME).
# Fonti: MAME `src/mame/toaplan/batsugun.cpp`, FBNeo `src/burn/drv/toaplan/
# d_batsugun.cpp` + `toaplan.cpp` (ToaLoadGP9001Tiles) + `toa_gp9001.cpp`.
#
# ⭐ Il V25 sonoro NON ha una ROM propria: il programma glielo **scrive dentro
#    il 68000** nella RAM condivisa (ShareRAM). Per questo nello zip non c'e'
#    nessun file "audiocpu" e non ne manca nessuno.
#
# Set: **batsugun** (set 1, tp030_1a). Tutti i CRC verificati contro
# ROM_START(batsugun) di MAME e batsugunRomDesc[] di FBNeo: coincidono.
#
# COSA PRODUCE (in "DA COPIARE SU SD/batsugun/"), 6,94 MB in tutto:
#   code.bin    512 KB  68000 **big-endian**: tp030_1a e' ROM_LOAD16_WORD_SWAP,
#                       quindi i byte del file vanno scambiati a coppie.
#                       Mappata a 0x000000-0x07FFFF.
#   gp0.bin       4 MB  grafica del GP9001 **#0**, gia' INTERLACCIATA e
#                       DECODIFICATA (vedi sotto)
#   gp1.bin       2 MB  grafica del GP9001 **#1**, idem
#   oki.bin     256 KB  campioni ADPCM del MSM6295 (tp030_2.bin)
#   attr0.bin   128 KB  una tabella di OPACITA' per ogni tile 8x8 di gp0.bin
#   attr1.bin    64 KB  idem per gp1.bin
#
# ⭐⭐ L'INTERLACCIAMENTO, trascritto da ToaLoadGP9001Tiles (toaplan.cpp:47)
#   ToaLoadGP9001Tiles(GP9001ROM[0], 1, 4, 0x400000) con la lista ROM
#   [1]=3l [2]=3h [3]=4l [4]=4h produce:
#       0x000000..0x1FFFFF : byte PARI da tp030_3l, byte DISPARI da tp030_4l
#       0x200000..0x3FFFFF : byte PARI da tp030_3h, byte DISPARI da tp030_4h
#   ToaLoadGP9001Tiles(GP9001ROM[1], 5, 2, 0x200000) con [5]=5 [6]=6:
#       0x000000..0x1FFFFF : byte PARI da tp030_5,  byte DISPARI da tp030_6
#
# ⭐⭐ LA DECODIFICA DEI TILE, trascritta da toaplan.cpp:65-84 (identica alla
#   `DecodeTiles()` di d_batsugun.cpp:343, che il driver usa per il set coreano).
#   Lavora su gruppi di 4 byte = 8 pixel a 4 piani e li rimpacchetta a
#   **2 pixel per byte** (nibble BASSO = pixel piu' a sinistra), che e'
#   esattamente il formato che il renderer si aspetta:
#   `nColour = *pTileData++` legge 4 byte e plotta `nColour & 0x0F`, poi `>>4`...
#   Ogni tile 8x8 occupa quindi **32 byte**; un tile 16x16 sono 4 tile 8x8
#   consecutivi (`nTileNumber << 2`), uno sprite 8x8 e' `nSpriteNumber << 5`.
#
#   La decodifica sta QUI e non sul device perche' non cambia di un byte la
#   dimensione (e' in posto) e sul P4 costerebbe ~1,5 milioni di giri di
#   ciclo a ogni avvio del gioco. Stessa scelta di romconv_mazinger.py con lo
#   scramble degli sprite.
#
# ⭐ LE TABELLE DI OPACITA' (attr0/attr1), da ToaInitGP9001 (toa_gp9001.cpp:521)
#   Per ogni tile 8x8 (32 byte) FBNeo calcola una volta sola:
#       0 = tutti i pixel sono il pen 0  -> il tile non si disegna affatto
#       1 = ha del trasparente           -> render con test sul pen
#       9 = nessun pixel e' il pen 0     -> render OPACO (piu' veloce)
#   Sono 0x400000>>5 = 131.072 e 0x200000>>5 = 65.536 byte. Precalcolarle qui
#   evita al device di scorrere 6 MB di PSRAM a ogni avvio, e sono dati
#   derivati: se si rigenera la grafica si rigenerano da sole.
#   ⚠️ La correzione dei "rubbish tiles" del 1° livello (nMode==3:
#   GP9001TileAttrib[1][(0x225C<<2)+i] = 0 per i<16) NON e' qui: la applica il
#   firmware in bt_load_roms(), dove si vede accanto al codice che la spiega.
#
# Uso:  python romconv_batsugun.py [percorso/batsugun.zip]
# ============================================================================
import sys, zipfile, zlib, struct

OUT_DIR    = _os.path.join("DA COPIARE SU SD", "batsugun")
VERIFY_DIR = "_verify_gfx"

# (nome nello zip, dimensione, CRC32)
ROM_PRG = ("tp030_1a.bin", 0x080000, 0xcb1d4554)   # 68000, WORD_SWAP
ROM_OKI = ("tp030_2.bin",  0x040000, 0x276146f5)   # campioni MSM6295

# GP9001 #0 (4 MB): coppie (pari, dispari) per ciascuna meta' da 2 MB
ROM_GP0 = [(("tp030_3l.bin", 0x100000, 0x3024b793),      # pari  0x000000
            ("tp030_4l.bin", 0x100000, 0xfedb9861)),     # disp. 0x000000
           (("tp030_3h.bin", 0x100000, 0xed75730b),      # pari  0x200000
            ("tp030_4h.bin", 0x100000, 0xd482948b))]     # disp. 0x200000

# GP9001 #1 (2 MB)
ROM_GP1 = [(("tp030_5.bin",  0x100000, 0xbcf5ba05),      # pari
            ("tp030_6.bin",  0x100000, 0x0666fecd))]     # dispari

ROM_GAL = ("tp030_u19_gal16v8b-15.bin", 0x117, 0xf71669e8)   # facoltativa

GP0_SIZE = 0x400000
GP1_SIZE = 0x200000


def check(z, name, size, crc):
    try:
        info = z.getinfo(name)
    except KeyError:
        sys.exit(f"ERRORE: manca '{name}' nello zip (serve il set 'batsugun', set 1)")
    if info.file_size != size:
        sys.exit(f"ERRORE: '{name}' e' {info.file_size} byte, attesi {size}")
    if info.CRC != crc:
        sys.exit(f"ERRORE: CRC di '{name}' = {info.CRC:08X}, atteso {crc:08X}.\n"
                 f"        Set sbagliato: serve 'batsugun' (set 1, tp030_1a.bin),\n"
                 f"        non batsuguna / batsugunb (coreano) / batsugunsp.")
    return z.read(name)


def byteswap(data):
    """ROM_LOAD16_WORD_SWAP: byte scambiati a coppie -> flusso big-endian 68000."""
    out = bytearray(data)
    out[0::2], out[1::2] = data[1::2], data[0::2]
    return bytes(out)


def interleave(pairs):
    """ToaLoadGP9001Tiles: per ogni coppia, byte PARI dal primo file e byte
    DISPARI dal secondo, in blocchi consecutivi da 2 x len(file)."""
    import numpy as np
    blocks = []
    for even, odd in pairs:
        out = np.empty(len(even) + len(odd), dtype=np.uint8)
        out[0::2] = np.frombuffer(even, dtype=np.uint8)
        out[1::2] = np.frombuffer(odd,  dtype=np.uint8)
        blocks.append(out)
    return np.concatenate(blocks)


def decode_tiles(a):
    """toaplan.cpp:65-84, trascritta alla lettera e vettorizzata.

    Gruppi di 4 byte (p0,p1,p2,p3 = i quattro piani di 8 pixel). Per n=0..3,
    con m = 7-2n, il byte n dell'uscita contiene DUE pixel:
      pixel pari (bit m)  : b0<-p0 b1<-p2 b2<-p1 b3<-p3   -> nibble BASSO
      pixel disp. (bit m-1): stessi piani                 -> nibble ALTO
    """
    import numpy as np
    g = a.reshape(-1, 4)
    p0, p1, p2, p3 = g[:, 0], g[:, 1], g[:, 2], g[:, 3]
    out = np.empty_like(g)
    for n in range(4):
        m = 7 - (n << 1)
        lo = (((p0 >> m) & 1)                                    # bit 0
              | (((p2 >> m) & 1) << 1)                           # bit 1
              | (((p1 >> m) & 1) << 2)                           # bit 2
              | (((p3 >> m) & 1) << 3))                          # bit 3
        hi = (((p0 >> (m - 1)) & 1) << 4)                        # bit 4
        hi |= (((p2 >> (m - 1)) & 1) << 5)                       # bit 5
        hi |= (((p1 >> (m - 1)) & 1) << 6)                       # bit 6
        hi |= (((p3 >> (m - 1)) & 1) << 7)                       # bit 7
        out[:, n] = lo | hi
    return out.reshape(-1)


def tile_attrib(a):
    """ToaInitGP9001 (toa_gp9001.cpp:521-542): 0 / 1 / 9 per ogni tile 8x8."""
    import numpy as np
    t = a.reshape(-1, 32)
    trasparente = (t == 0).all(axis=1)                  # nessun pixel acceso
    solido = ((t & 0xF0) != 0).all(axis=1) & ((t & 0x0F) != 0).all(axis=1)
    attr = np.ones(t.shape[0], dtype=np.uint8)
    attr[solido] = 9
    attr[trasparente] = 0
    return attr


# ------------------------------------------------------- verifica VISIVA (PNG)
def expand(a):
    """2 pixel per byte -> 1 pixel per byte (nibble basso = pixel di sinistra)."""
    import numpy as np
    out = np.empty(a.size * 2, dtype=np.uint8)
    out[0::2], out[1::2] = a & 15, a >> 4
    return out


def dump_sheet(path, px, first_tile16, n_tiles16, cols, titolo):
    """Foglio PNG di tile **16x16** (= 4 tile 8x8 in ordine TL,TR,BL,BR, che e'
    l'ordine in cui li disegna RenderTileQueue). Scala di grigi: si guardano le
    FORME, i colori veri stanno nella palette RAM del gioco."""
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
        base = (first_tile16 + k) * 4 * 64        # 4 tile 8x8 da 64 pixel
        if base + 256 > px.size:
            break
        q = [px[base + i * 64: base + (i + 1) * 64].reshape(8, 8) for i in range(4)]
        blocco = np.zeros((16, 16), dtype=np.uint8)
        blocco[0:8, 0:8], blocco[0:8, 8:16] = q[0], q[1]     # TL, TR
        blocco[8:16, 0:8], blocco[8:16, 8:16] = q[2], q[3]   # BL, BR
        if blocco.max():
            usati += 1
        ty, tx = (k // cols) * 16, (k % cols) * 16
        img[ty:ty + 16, tx:tx + 16] = blocco
    Image.fromarray((img.astype(np.uint16) * 255 // 15).astype(np.uint8)).save(path)
    print(f"  {path}: {n_tiles16} {titolo}, {usati} non vuoti")


def main():
    zip_path = sys.argv[1] if len(sys.argv) > 1 else _os.path.join("ROMS", "batsugun.zip")
    if not _os.path.isfile(zip_path):
        sys.exit(f"ERRORE: zip non trovato: {zip_path}")
    print(f"Sorgente: {zip_path}\n")
    _os.makedirs(OUT_DIR, exist_ok=True)
    _os.makedirs(VERIFY_DIR, exist_ok=True)
    z = zipfile.ZipFile(zip_path)
    import numpy as np

    print("ROM (CRC verificati contro MAME batsugun.cpp e FBNeo d_batsugun.cpp):")

    # --- 68000 --------------------------------------------------------------
    code = byteswap(check(z, *ROM_PRG))
    ssp, pc = struct.unpack(">II", code[0:8])
    print(f"  code.bin  {len(code):8d} byte   vettore RESET: SSP={ssp:08X} PC={pc:08X}", end="")
    if ssp != 0x00110000 or pc >= 0x80000:
        sys.exit("\n  <-- NON e' il vettore atteso: lo scambio dei byte e' sbagliato!")
    print("  (SSP in cima alla RAM 0x100000-0x10FFFF, PC nella ROM: OK)")

    # --- GP9001 #0 e #1: interlaccia + decodifica ---------------------------
    def build(pairs, size, nome):
        letti = [(check(z, *e), check(z, *o)) for e, o in pairs]
        raw = interleave(letti)
        if raw.size != size:
            sys.exit(f"ERRORE: {nome} e' {raw.size} byte, attesi {size}")
        dec = decode_tiles(raw)
        attr = tile_attrib(dec)
        n0 = int((attr == 0).sum()); n1 = int((attr == 1).sum()); n9 = int((attr == 9).sum())
        print(f"  {nome}   {dec.size:8d} byte   {attr.size} tile 8x8: "
              f"{n0} vuoti, {n1} con trasparenza, {n9} opachi")
        return dec, attr

    gp0, attr0 = build(ROM_GP0, GP0_SIZE, "gp0.bin")
    gp1, attr1 = build(ROM_GP1, GP1_SIZE, "gp1.bin")

    oki = check(z, *ROM_OKI)
    print(f"  oki.bin   {len(oki):8d} byte   (campioni ADPCM MSM6295)")

    # la GAL non serve all'emulazione (e' la logica di mixaggio fra i due
    # GP9001, che qui e' scritta nel renderer): si verifica e basta.
    check(z, *ROM_GAL)
    print(f"  (tp030_u19_gal16v8b-15.bin verificata, non serve sulla SD)")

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

    # --- fogli PNG: l'unica prova che l'interlacciamento e la decodifica -----
    #     siano andati a buon fine e' GUARDARE i tile.
    print("\nFogli PNG di verifica (guardare le FORME, non i colori):")
    dump_sheet(_os.path.join(VERIFY_DIR, "batsugun_gp0.png"),
               expand(gp0), 0, 256, 16, "tile 16x16 del GP9001 #0")
    dump_sheet(_os.path.join(VERIFY_DIR, "batsugun_gp0b.png"),
               expand(gp0), 4096, 256, 16, "tile 16x16 del GP9001 #0 (da 4096)")
    dump_sheet(_os.path.join(VERIFY_DIR, "batsugun_gp1.png"),
               expand(gp1), 0, 256, 16, "tile 16x16 del GP9001 #1")

    print(f"\nFatto. Totale su SD: {tot} byte ({tot/1024/1024:.2f} MB)")
    print(f"Copiare la cartella '{OUT_DIR}' in /batsugun/ sulla SD.")


if __name__ == "__main__":
    main()

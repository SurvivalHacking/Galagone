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
# romconv_raiden.py — RAIDEN (Seibu Kaihatsu 1990) da raiden.zip -> SD
#
# FASE 1 del porting su CABINATONE (ESP32-P4). Set ROM: **raidenj** (Japan),
# 13 CRC su 13 verificati contro ROM_START(raidenj) di src/mame/seibu/raiden.cpp.
# ⚠️ Lo zip contiene "4j.u023" (CRC 505c4c5d): e' il set GIAPPONESE, clone di
#    "raiden" (World set 1, che ha "4.u023" CRC 6bdfd416). Stesso hardware,
#    stesso codice: cambia il byte di regione. Il firmware si chiama comunque
#    raiden.cpp perche' l'hardware e' quello.
#
# HARDWARE (dal commento di MAME e dalla scheda):
#   2 x NEC V30 @ 10 MHz (main + sub, memoria condivisa)   <- CPU NUOVA nel progetto
#   Z80A @ 3,579545 MHz con ROM CIFRATA dal custom SEI80BU
#   YM3812 + OKI M6295  (modulo "Seibu sound system")
#   Schermo VERTICALE 224x256 (MAME ROT270), 3 piani + sprite
#
# ⭐⭐ LE DUE CIFRATURE, ENTRAMBE VERIFICATE CONTRO DUE FONTI INDIPENDENTI
# 1. **ROM dei V30**: MAME (init_decryption, a WORD: xor a 16 bit + bitswap16) e
#    FBNeo (common_decrypt, a BYTE: xor da tabella + ^0xff + rimescolo di bit)
#    scrivono la stessa cosa in due modi diversi. Implementate tutte e due e
#    confrontate sui byte veri: **0 differenze su 655.360**. Qui sotto e'
#    tenuta la forma di FBNeo (e' quella che si porta), ma il fatto e' provato
#    dal confronto, non da una copia. Prova di sanita' che vale piu' di ogni
#    altra: dopo la decifratura, il vettore di reset del V30 (0xFFFF0) contiene
#    **EA** = JMP FAR, che e' esattamente cio' che ci deve stare. Cifrato non lo
#    sarebbe.
# 2. **ROM del Z80 (SEI80BU)**: `sei80bu.cpp` di MAME e `seibusnd.cpp` di FBNeo
#    sono identici riga per riga. Produce DUE flussi diversi dallo stesso byte:
#    uno per i DATI e uno per gli OPCODE (il custom sniffa /M1). Vanno tenuti
#    separati, da cui snd.bin + sndop.bin.
#
# COSA PRODUCE (in "DA COPIARE SU SD/raiden/"):
#   code0.bin  384 KB  V30 principale, DECIFRATA, gia' interlacciata.
#                      Il firmware la mappa a 0xA0000-0xFFFFF.
#   code1.bin  256 KB  V30 secondaria, DECIFRATA. Mappata a 0xC0000-0xFFFFF.
#   snd.bin    128 KB  Z80, flusso DATI decifrato, gia' nella disposizione a
#                      banchi (0x0000 fisso, 0x10000/0x18000 = i due banchi).
#   sndop.bin  128 KB  Z80, flusso OPCODE decifrato (stessa disposizione).
#   txt.bin     64 KB  caratteri 8x8 GREZZI ("9" a 0x0000, "10" a 0x8000).
#   bg.bin     512 KB  sei420, tile 16x16 del fondo, GREZZA.
#   fg.bin     512 KB  sei430, tile 16x16 del piano intermedio, GREZZA.
#   spr.bin    512 KB  sei440, sprite 16x16, GREZZA.
#   oki.bin     64 KB  campioni ADPCM del MSM6295.
#   totale: 2,5 MB
#
# ⭐ PERCHE' LA GRAFICA RESTA GREZZA: il formato di Seibu e' a 4 piani
# interlacciati e va espanso a 1 byte/pixel per essere disegnato in fretta.
# L'espansione RADDOPPIA i byte (1,6 MB -> 3,1 MB): farla sul device costa
# qualche decimo di secondo al caricamento e tiene la SD piccola. E' la stessa
# scelta gia' fatta per Strider (gfx.bin 4 MB -> 8 MB in PSRAM) e per Mazinger.
# Le formule di espansione (decode_gfx_1 / decode_gfx_2 di FBNeo) sono pero'
# implementate ANCHE qui, e servono a produrre le anteprime PNG in
# _verify_gfx/: cosi' la decodifica e' provata su immagini vere PRIMA che il
# firmware esista, e il .cpp puo' limitarsi a trascriverle.
#
# Uso:  python romconv_raiden.py [percorso/raiden.zip]
# ============================================================================
import sys, zipfile

OUT_DIR    = _os.path.join("DA COPIARE SU SD", "raiden")
VERIFY_DIR = "_verify_gfx"

# ---------------------------------------------------------------- il set ROM
# (nome nello zip, dimensione, CRC32) — da ROM_START(raidenj)
ROM_MAIN = [("1.u0253", 0x10000, 0xa4b12785),    # region "maincpu": byte PARI
            ("2.u0252", 0x10000, 0x17640bd5),    #                   byte DISPARI
            ("3.u022",  0x20000, 0xf6af09d0),    # (a 0x20000, cifrate)
            ("4j.u023", 0x20000, 0x505c4c5d)]
ROM_SUB  = [("5.u042",  0x20000, 0xed03562e),    # region "sub" (cifrate)
            ("6.u043",  0x20000, 0xa19d5b5d)]
ROM_SND  =  ("8.u212",  0x10000, 0xcbe055c7)     # Z80, cifrata SEI80BU
ROM_TXT  = [("9",       0x08000, 0x1922b25e),    # caratteri 8x8
            ("10",      0x08000, 0x5f90786a)]
ROM_BG   =  ("sei420",  0x80000, 0xda151f0b)
ROM_FG   =  ("sei430",  0x80000, 0xac1f57ac)
ROM_SPR  =  ("sei440",  0x80000, 0x946d7bde)
ROM_OKI  =  ("7.u203",  0x10000, 0x8f927822)

CODE0_SIZE = 0x60000
CODE1_SIZE = 0x40000
SND_SIZE   = 0x20000


def read_rom(z, spec):
    """Legge una ROM dallo zip verificando NOME, DIMENSIONE e CRC."""
    name, ln, crc = spec
    try:
        info = z.getinfo(name)
    except KeyError:
        sys.exit(f"ERRORE: manca '{name}' nello zip.\n"
                 f"        Serve il set 'raidenj' (Raiden, Japan).")
    if info.CRC != crc:
        sys.exit(f"ERRORE: CRC di '{name}' = {info.CRC:08X}, atteso {crc:08X}.\n"
                 f"        Set ROM sbagliato: serve 'raidenj' (Japan).")
    data = z.read(name)
    if len(data) != ln:
        sys.exit(f"ERRORE: '{name}' e' {len(data)} byte, attesi {ln}")
    return data


def interleave(even, odd):
    """ROM_LOAD16_BYTE: offset PARI = ROM 'even', offset DISPARI = ROM 'odd'.
    Il V30 e' little-endian, quindi il byte pari e' quello BASSO del word."""
    out = bytearray(len(even) + len(odd))
    out[0::2] = even
    out[1::2] = odd
    return out


# ======================================================== cifratura dei V30
# Trascrizione LETTERALE di common_decrypt() (FBNeo d_raiden.cpp).
# Verificata contro init_decryption() di MAME: 0 byte diversi. Vedi in testa.
XOR_TABLE = [
    [0xF1, 0xF9, 0xF5, 0xFD, 0xF1, 0xF1, 0x3D, 0x3D,     # rom 3 (main, pari)
     0x73, 0xFB, 0x77, 0xFF, 0x73, 0xF3, 0x3F, 0x3F],
    [0xDF, 0xFF, 0xFF, 0xFF, 0xDB, 0xFF, 0xFB, 0xFF,     # rom 4 (main, dispari)
     0xFF, 0xFF, 0xFF, 0xFF, 0xFB, 0xFF, 0xFB, 0xFF],
    [0x7F, 0x7F, 0xBB, 0x77, 0x77, 0x77, 0xBE, 0xF6,     # rom 5 (sub, pari)
     0x7F, 0x7F, 0xBB, 0x77, 0x77, 0x77, 0xBE, 0xF6],
    [0xFF, 0xFF, 0xFD, 0xFD, 0xFD, 0xFD, 0xEF, 0xEF,     # rom 6 (sub, dispari)
     0xFF, 0xFF, 0xFD, 0xFD, 0xFD, 0xFD, 0xEF, 0xEF],
]


def decrypt_main(buf):
    """Decifra la region "maincpu" da 0x20000 a 0x5FFFF (ROM 3 e 4).
    ⚠️ Le ROM 1 e 2 (0x00000-0x1FFFF) NON sono cifrate: non si toccano."""
    b = bytearray(buf)
    for i in range(0x20000, 0x60000, 2):
        a = b[i] ^ XOR_TABLE[0][(i // 2) & 0x0f] ^ 0xff
        b[i] = ((a & 0x31) | ((a << 1) & 0x04) | ((a >> 5) & 0x02) |
                ((a << 4) & 0x40) | ((a << 4) & 0x80) | ((a >> 4) & 0x08)) & 0xff
    for i in range(0x20001, 0x60000, 2):
        a = b[i] ^ XOR_TABLE[1][(i // 2) & 0x0f] ^ 0xff
        b[i] = ((a & 0xdb) | ((a >> 3) & 0x04) | ((a << 3) & 0x20)) & 0xff
    return bytes(b)


def decrypt_sub(buf):
    """Decifra tutta la region "sub" (ROM 5 e 6)."""
    b = bytearray(buf)
    for i in range(0x00000, 0x40000, 2):
        a = b[i] ^ XOR_TABLE[2][(i // 2) & 0x0f] ^ 0xff
        b[i] = ((a & 0x32) | ((a >> 1) & 0x04) | ((a >> 4) & 0x08) |
                ((a << 5) & 0x80) | ((a >> 6) & 0x01) | ((a << 6) & 0x40)) & 0xff
    for i in range(0x00001, 0x40000, 2):
        a = b[i] ^ XOR_TABLE[3][(i // 2) & 0x0f] ^ 0xff
        b[i] = ((a & 0xed) | ((a >> 3) & 0x02) | ((a << 3) & 0x10)) & 0xff
    return bytes(b)


# ======================================================== cifratura del Z80
# SEI80BU: identico in MAME (sei80bu.cpp) e FBNeo (seibusnd.cpp).
def _bit(a, n):
    return (a >> n) & 1


def _bitswap8(v, *order):
    """order[0] = bit piu' significativo del risultato."""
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


def build_snd(rom):
    """Disposizione a banchi + le due decifrature.
    MAME:  ROM_LOAD(8.u212, 0x00000, 0x8000) + ROM_CONTINUE(0x10000, 0x8000)
           + ROM_COPY(0x00000 -> 0x18000, 0x8000)
    FBNeo: carica i 64 KB a 0, poi copia 0x8000->0x10000 e 0x0000->0x18000.
    Le due descrizioni coincidono. Il Z80 vede 0x0000-0x7FFF fisso e
    0x8000-0xFFFF commutabile fra il banco a 0x10000 e quello a 0x18000."""
    buf = bytearray(SND_SIZE)
    buf[0x00000:0x10000] = rom                       # 64 KB grezzi
    buf[0x10000:0x18000] = rom[0x8000:0x10000]       # banco 1
    buf[0x18000:0x20000] = rom[0x0000:0x8000]        # banco 0
    data = bytearray(SND_SIZE)
    opco = bytearray(SND_SIZE)
    for i in range(SND_SIZE):
        s = buf[i]
        data[i] = sei80bu_data(i, s)
        opco[i] = sei80bu_opcode(i, s)
    return bytes(data), bytes(opco)


# ======================================================== decodifica grafica
# decode_gfx_1 / decode_gfx_2 di FBNeo, trascritte per le ANTEPRIME.
# Il firmware fara' la stessa cosa in C al caricamento.
def decode_gfx_1(src, n_groups=0x10000 // 32):
    """Caratteri 8x8: 64 KB -> 128 KB (1 byte/pixel, 4 bit usati).
    I due piani stanno a distanza 0x8000 l'uno dall'altro.
    `n_groups` serve solo alle anteprime: decodificare tutto in Python e' lento
    e per un PNG di 256 caratteri bastano i primi gruppi."""
    dst = bytearray(n_groups * 64)
    o = 0
    s = 0
    for _ in range(n_groups):
        for _ in range(8):
            for k in range(2):
                b0, b1 = src[s + k], src[s + k + 0x8000]
                for x in range(4):
                    sh = 7 - x
                    dst[o + k * 4 + x] = ((((b0 >> sh) & 1) << 2) |
                                          (((b0 >> (sh - 4)) & 1) << 3) |
                                          (((b1 >> sh) & 1) << 0) |
                                          (((b1 >> (sh - 4)) & 1) << 1))
            s += 2
            o += 8
    return bytes(dst)


def decode_gfx_2(src, n_tiles=0x80000 // 128):
    """Tile 16x16 (fondo, piano intermedio, sprite): 512 KB -> 1 MB.
    Una riga da 16 pixel viene da 4 byte, e le due meta' del tile (righe 0-7 e
    8-15) stanno a 64 byte di distanza: da cui il salto di 64 a fine gruppo.
    `n_tiles` serve solo alle anteprime (vedi decode_gfx_1)."""
    dst = bytearray(n_tiles * 256)
    o = 0
    s = 0
    for _ in range(n_tiles):
        for _ in range(16):
            for half, (ia, ib) in enumerate(((1, 0), (3, 2), (65, 64), (67, 66))):
                a, b = src[s + ia], src[s + ib]
                for x in range(4):
                    sh = 7 - x
                    dst[o + half * 4 + x] = ((((a >> sh) & 1) << 2) |
                                             (((a >> (sh - 4)) & 1) << 3) |
                                             (((b >> sh) & 1) << 0) |
                                             (((b >> (sh - 4)) & 1) << 1))
            s += 4
            o += 16
        s += 64
    return bytes(dst)


# ---------------------------------------------------------------- anteprime
# Palette finta a 16 grigi/colori: serve solo a far VEDERE che i tile sono
# tile e non rumore. I colori veri li mette il gioco a runtime.
FAKE_PAL = [(0, 0, 0), (60, 60, 90), (90, 90, 130), (120, 120, 160),
            (150, 150, 190), (180, 180, 220), (210, 210, 240), (255, 255, 255),
            (80, 30, 30), (140, 50, 40), (200, 80, 40), (240, 140, 40),
            (40, 90, 40), (60, 140, 60), (90, 190, 90), (255, 240, 160)]


def dump_tiles(path, pixels, tile_w, tile_h, n_tiles, cols, title):
    """Griglia di tile in PNG. `pixels` e' 1 byte/pixel, tile per tile."""
    try:
        from PIL import Image
    except ImportError:
        print("  (PIL assente: niente anteprime PNG)")
        return
    rows = (n_tiles + cols - 1) // cols
    W, H = cols * (tile_w + 1) + 1, rows * (tile_h + 1) + 1
    im = Image.new("RGB", (W, H), (25, 25, 35))
    px = im.load()
    per = tile_w * tile_h
    for t in range(n_tiles):
        gx = 1 + (t % cols) * (tile_w + 1)
        gy = 1 + (t // cols) * (tile_h + 1)
        base = t * per
        for y in range(tile_h):
            for x in range(tile_w):
                px[gx + x, gy + y] = FAKE_PAL[pixels[base + y * tile_w + x] & 15]
    _os.makedirs(VERIFY_DIR, exist_ok=True)
    im.save(_os.path.join(VERIFY_DIR, path))
    print(f"  anteprima {VERIFY_DIR}/{path}  ({title})")


# ---------------------------------------------------------------------- main
def main():
    zip_path = sys.argv[1] if len(sys.argv) > 1 else _os.path.join("ROMS", "raiden.zip")
    if not _os.path.isfile(zip_path):
        sys.exit(f"ERRORE: non trovo {zip_path}")
    z = zipfile.ZipFile(zip_path)
    _os.makedirs(OUT_DIR, exist_ok=True)
    print(f"raiden.zip: {zip_path}")

    # ---- V30 principale ----------------------------------------------------
    r1, r2, r3, r4 = (read_rom(z, s) for s in ROM_MAIN)
    code0 = bytearray(CODE0_SIZE)
    code0[0x00000:0x20000] = interleave(r1, r2)      # NON cifrate
    code0[0x20000:0x60000] = interleave(r3, r4)      # cifrate
    code0 = decrypt_main(code0)

    # ---- V30 secondaria ----------------------------------------------------
    r5, r6 = (read_rom(z, s) for s in ROM_SUB)
    code1 = decrypt_sub(interleave(r5, r6))

    # ⭐ PROVA DI SANITA' DELLA DECIFRATURA, non un'ipotesi: all'accensione il
    # V30 parte da 0xFFFF0, che nelle due region cade sull'ultimo blocco. Li'
    # ci deve stare un JMP FAR (opcode 0xEA). Se la decifratura fosse sbagliata
    # uscirebbe un byte qualsiasi e il gioco non partirebbe mai.
    for nome, buf, off in (("code0", code0, CODE0_SIZE - 0x10),
                           ("code1", code1, CODE1_SIZE - 0x10)):
        if buf[off] != 0xEA:
            sys.exit(f"ERRORE: {nome}: il vettore di reset non e' un JMP FAR "
                     f"(0x{buf[off]:02X} invece di 0xEA). Decifratura sbagliata.")
    print(f"  vettori di reset: code0 -> {code0[CODE0_SIZE-0x10:CODE0_SIZE-0xb].hex(' ')}"
          f" | code1 -> {code1[CODE1_SIZE-0x10:CODE1_SIZE-0xb].hex(' ')}  (EA = JMP FAR, ok)")

    # ---- Z80 sonoro --------------------------------------------------------
    snd, sndop = build_snd(read_rom(z, ROM_SND))

    # ---- grafica e campioni (grezzi) ---------------------------------------
    txt = bytearray(0x10000)
    t9, t10 = (read_rom(z, s) for s in ROM_TXT)
    txt[0x0000:0x8000] = t9                          # come li vuole decode_gfx_1:
    txt[0x8000:0x10000] = t10                        # secondo piano a +0x8000
    bg  = read_rom(z, ROM_BG)
    fg  = read_rom(z, ROM_FG)
    spr = read_rom(z, ROM_SPR)
    oki = read_rom(z, ROM_OKI)

    # ---- scrittura ---------------------------------------------------------
    for name, data in (("code0.bin", code0), ("code1.bin", code1),
                       ("snd.bin", snd), ("sndop.bin", sndop),
                       ("txt.bin", bytes(txt)), ("bg.bin", bg),
                       ("fg.bin", fg), ("spr.bin", spr), ("oki.bin", oki)):
        with open(_os.path.join(OUT_DIR, name), "wb") as f:
            f.write(data)
        print(f"  {name:10s} {len(data):8d} byte")
    tot = sum(len(d) for d in (code0, code1, snd, sndop, txt, bg, fg, spr, oki))
    print(f"  TOTALE     {tot:8d} byte  ({tot/1048576:.2f} MB)  in {OUT_DIR}/")

    # ---- anteprime: la decodifica grafica provata su immagini ---------------
    print("decodifica grafica (le stesse formule che andranno nel .cpp):")
    dump_tiles("raiden_chars.png", decode_gfx_1(bytes(txt), 256), 8, 8, 256, 32,
               "caratteri 8x8: qui si devono leggere lettere e cifre")
    dump_tiles("raiden_bg.png",  decode_gfx_2(bg,  128), 16, 16, 128, 16, "tile del fondo")
    dump_tiles("raiden_fg.png",  decode_gfx_2(fg,  128), 16, 16, 128, 16, "tile intermedi")
    dump_tiles("raiden_spr.png", decode_gfx_2(spr, 128), 16, 16, 128, 16, "sprite")


if __name__ == "__main__":
    main()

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
# romconv_opwolf.py -- OPERATION WOLF (Taito, 1987) da opwolf.zip -> SD
#
# Set ROM: **opwolf** (World, rev 2, set 1), il parent. 8 file su 8 verificati
# contro ROM_START(opwolf) di src/mame/taito/opwolf.cpp.
#
# ============================================================================
# ⛔⛔⛔ IL C-CHIP NON STA NELLA ZIP, ED E' VOLUTO
# ============================================================================
# Il set di MAME chiede un NONO file, `b20-18.73` (2 KB): e' l'EPROM interna
# del **Taito TC0030CMD "c-chip"**, il microcontrollore di protezione. La zip
# dell'utente non ce l'ha, e non e' un problema da risolvere procurandosela:
# questo porting NON emula il c-chip, lo **SIMULA**.
#
# La simulazione e' quella di **MAME 0.200, src/mame/machine/opwolf.cpp**
# (Bryan McPhail), 43 KB ricavati dal prototipo NON protetto e dall'osservazione
# della PCB vera; l'autore la dichiara «100% accurate gameplay». Gira
# esattamente con le ROM che ci sono qui.
# ⚠️ Percio' questo script NON cerca il c-chip e NON si lamenta se manca: se un
#    giorno lo si volesse emulare per davvero servirebbe un core uPD78C11 E
#    quel dump, cioe' un altro lavoro. Scritto qui perche' un domani «manca un
#    file» non sembri una svista ([[feedback_esistere_non_e_funzionare]]).
#
# HARDWARE (dal driver, non dedotto)
#   68000 @ 8 MHz (16 MHz / 2), IRQ **5** di livello a ogni vblank
#   Z80 @ 4 MHz (8 MHz / 2), banco a 0x4000-0x7FFF (4 banchi da 16 KB)
#   YM2151 @ 4 MHz -- IRQ sulla linea 0 del Z80, e la porta di uscita del chip
#     e' il **bankswitch** (`sound_bankswitch_w`, data & 3)
#   2x MSM5205 @ 384 kHz, prescaler S48_4B -> 8 kHz
#   PC060HA "ciu": il latch dei comandi fra 68000 e Z80
#   video: PC080SN (due tilemap 8x8 con scroll) + PC090OJ (sprite 16x16)
#   schermo 320x256, **visibile 320x240** (set_visarea 0..319, 8..247), 60 Hz
#   palette 2048 colori **xxxxRRRRGGGGBBBB**
#   MAME: **ROT0** (orizzontale)
#
# ⭐ GEOMETRIA: 320x240 e' **4:3 esatto**. Sul pannello 1024x600 va a scala
#   **2,5 su ENTRAMBI gli assi** (800x600), blit a x=112, y=0. Nessun pixel
#   non quadro, nessuna scala da ricavare -- il caso piu' pulito del progetto
#   ([[feedback_costante_del_primo_caso]], corollario MotoRace: qui il conto
#   torna da solo e va scritto proprio perche' NON e' sempre cosi').
#
# ⭐⭐ PERCHE' QUESTO PORTING E' CORTO: il gemello e' **CABAL**. Stessa coppia
#   YM2151 + DUE MSM5205, stesso schema "puntatore / fine / mezzo-byte dentro
#   la ROM". Il decoder ADPCM si trascrive da `cabal.cpp` cambiando **un solo
#   numero** (375000 -> 384000): il prescaler e' lo stesso S48_4B.
#   ⚠️ Il latch dei comandi invece NON e' quello di Cabal (li' era il modulo
#   Seibu): qui e' il **PC060HA** di Taito, che e' un'altra cosa e sta in
#   `audio/taitosnd.cpp`.
#
# COSA PRODUCE (in "DA COPIARE SU SD/opwolf/"):
#   code.bin    256 KB  ROM 68000, big-endian, gia' interlacciata pari/dispari
#   snd.bin      64 KB  ROM del Z80 sonoro, in chiaro (non e' cifrata)
#   scr.bin       1 MB  16384 tile 8x8 a 4 bit, GIA' DECODIFICATI (1 byte/px)
#   spr.bin       1 MB   4096 sprite 16x16 a 4 bit, idem
#   adpcm.bin   512 KB  campioni MSM5205, grezzi (li legge il decoder)
#   totale: 2,81 MB
#
# ⭐ La grafica si spedisce DECODIFICATA (come Cabal e Toki): il formato e' a
#   nibble impacchettati con i byte scambiati a word, quindi ogni pixel costa
#   uno swap piu' due estrazioni. Sono 2,1 milioni di pixel a ogni avvio. Sulla
#   SD c'e' spazio: si spende 1 MB in piu' e si toglie l'attesa alla partenza.
#   ⚠️ In PSRAM occupano uguale nei due casi (1 byte per pixel in memoria).
#
# ⛔ LA DECODIFICA, e perche' NON e' quella che si legge in MAME 0.200.
#   Le due versioni di MAME dicono la stessa cosa in due posti diversi:
#     0.200     ROM_LOAD (niente swap)  + xoffset {2*4,3*4,0*4,1*4,...}
#     di OGGI   ROM_LOAD16_WORD_SWAP    + gfx_8x8x4_packed_msb (standard)
#   Cioe' lo scambio dei due byte di ogni word e' fatto **o al caricamento o
#   dentro il layout**, e il risultato e' identico. Si segue il driver di OGGI
#   ([[feedback_mame_driver_source]]): **word-swap sulla ROM**, poi nibble
#   impacchettati MSB-first, pixel pari = nibble ALTO.
#
# Uso:  python romconv_opwolf.py [percorso/opwolf.zip]
#       python romconv_opwolf.py --verifica    (non scrive: rigenera e confronta)
# ============================================================================
import sys, zipfile, zlib

OUT_DIR = _os.path.join("DA COPIARE SU SD", "opwolf")

# (nome nello zip, dimensione, CRC32) -- da ROM_START(opwolf)
ROM_68K = [("b20-05-02.40", 0x10000, 0x3ffbfe3a),   # 0x00000 byte PARI (alto, big-endian)
           ("b20-03-02.30", 0x10000, 0xfdabd8a5),   # 0x00001 byte DISPARI
           ("b20-04.39",    0x10000, 0x216b4838),   # 0x20000 pari
           ("b20-20.29",    0x10000, 0xd244431a)]   # 0x20001 dispari
ROM_Z80 =  ("b20-07.10",    0x10000, 0x45c7ace3)
ROM_SCR =  ("b20-13.13",    0x80000, 0xf6acdab1)    # "pc080sn" -- tile 8x8
ROM_SPR =  ("b20-14.72",    0x80000, 0x89f889e5)    # "pc090oj" -- sprite 16x16
ROM_ADP =  ("b20-08.21",    0x80000, 0xf3e19c64)    # "adpcm"

CODE_SIZE = 0x40000      # ROM 68000 mappata a 0x000000-0x03FFFF
SND_SIZE  = 0x10000      # spazio del Z80 sonoro (16 KB fissi + 4 banchi)
GFX_SIZE  = 0x80000

N_SCR = GFX_SIZE * 2 // (8 * 8)      # 16384 tile 8x8   (2 pixel per byte)
N_SPR = GFX_SIZE * 2 // (16 * 16)    #  4096 sprite 16x16


def read_rom(z, spec):
    """Estrae un file dalla zip controllandone dimensione e CRC32.

    ⭐ Il controllo del CRC non e' un lusso: con un set sbagliato il porting
    parte lo stesso e sbaglia di poco, che e' il difetto piu' difficile da
    riconoscere ([[feedback_set_rom_sbagliato_e_alias]]).
    """
    name, ln, crc = spec
    try:
        info = z.getinfo(name)
    except KeyError:
        raise SystemExit("ERRORE: nello zip manca il file '%s'.\n"
                         "        Serve il set MAME 'opwolf' (World, rev 2, set 1)." % name)
    data = z.read(name)
    if len(data) != ln:
        raise SystemExit("ERRORE: '%s' e' lungo %d byte, ne servono %d." % (name, len(data), ln))
    got = zlib.crc32(data) & 0xFFFFFFFF
    if got != crc:
        raise SystemExit("ERRORE: '%s' ha CRC %08X, atteso %08X.\n"
                         "        E' un altro set: questo porting vuole 'opwolf'." % (name, got, crc))
    return bytearray(data)


def word_swap(data):
    """Scambia i due byte di ogni word -- il ROM_LOAD16_WORD_SWAP del driver."""
    out = bytearray(len(data))
    out[0::2] = data[1::2]
    out[1::2] = data[0::2]
    return out


def decode_4bpp(src, n_tiles, side):
    """Nibble impacchettati MSB-first -> un byte per pixel.

    `side` pixel per lato; ogni riga occupa side/2 byte e il pixel PARI sta nel
    nibble ALTO. Le righe sono consecutive, i tile pure.
    """
    row_bytes = side // 2
    out = bytearray(n_tiles * side * side)
    o = 0
    for t in range(n_tiles):
        base = t * row_bytes * side
        for y in range(side):
            r = base + y * row_bytes
            for b in range(row_bytes):
                v = src[r + b]
                out[o]     = v >> 4
                out[o + 1] = v & 0x0F
                o += 2
    return out


def build(zip_path):
    """Costruisce i cinque file. Ritorna un dict nome -> bytes."""
    with zipfile.ZipFile(zip_path) as z:
        # --- 68000: quattro ROM da 64 KB interlacciate a byte -----------------
        # ROM_LOAD16_BYTE mette la prima all'offset PARI: su big-endian e' il
        # byte ALTO di ogni word. Il core legge la ROM cosi' com'e'.
        code = bytearray(CODE_SIZE)
        for i, spec in enumerate(ROM_68K):
            d = read_rom(z, spec)
            base = 0x00000 if i < 2 else 0x20000
            disp = i & 1                  # 0 = byte pari (alto), 1 = dispari
            code[base + disp : base + 0x20000 : 2] = d

        # --- Z80 sonoro: in chiaro, nessuna cifratura -------------------------
        snd = read_rom(z, ROM_Z80)

        # --- grafica: word-swap, poi nibble -> byte ---------------------------
        scr = decode_4bpp(word_swap(read_rom(z, ROM_SCR)), N_SCR, 8)
        spr = decode_4bpp(word_swap(read_rom(z, ROM_SPR)), N_SPR, 16)

        # --- campioni ADPCM: grezzi, li sgrana il decoder MSM5205 -------------
        adp = read_rom(z, ROM_ADP)

    return {"code.bin": bytes(code), "snd.bin": bytes(snd),
            "scr.bin": bytes(scr),  "spr.bin": bytes(spr),
            "adpcm.bin": bytes(adp)}


def main():
    args = [a for a in sys.argv[1:]]
    verifica = "--verifica" in args
    args = [a for a in args if not a.startswith("--")]
    zip_path = args[0] if args else _os.path.join("ROMS", "opwolf.zip")

    if not _os.path.isfile(zip_path):
        raise SystemExit("ERRORE: non trovo '%s'." % zip_path)

    print("OPERATION WOLF (Taito 1987) - set 'opwolf' (World, rev 2, set 1)")
    print("zip: %s" % zip_path)
    files = build(zip_path)

    if verifica:
        # ⭐ --verifica non scrive NIENTE: rigenera e confronta con cio' che c'e'
        # gia' sulla SD di staging, byte per byte. Serve a provare che lo script
        # e i file consegnati dicono la stessa cosa dopo una modifica -- e'
        # quello che sostituisce un flash ([[feedback_verify_against_source_not_copy]]).
        ok = diversi = mancanti = 0
        for name, data in files.items():
            p = _os.path.join(OUT_DIR, name)
            if not _os.path.isfile(p):
                print("  MANCA     %-12s (%d byte da produrre)" % (name, len(data)))
                mancanti += 1
                continue
            old = open(p, "rb").read()
            if old == data:
                print("  identico  %-12s %8d byte" % (name, len(data)))
                ok += 1
            else:
                n = sum(1 for a, b in zip(old, data) if a != b)
                print("  DIVERSO   %-12s %d byte diversi, lunghezze %d / %d"
                      % (name, n + abs(len(old) - len(data)), len(old), len(data)))
                diversi += 1
        print("VERIFICA: %d identici, %d diversi, %d mancanti" % (ok, diversi, mancanti))
        return 0 if (diversi == 0 and mancanti == 0) else 1

    if not _os.path.isdir(OUT_DIR):
        _os.makedirs(OUT_DIR)
    tot = 0
    for name, data in files.items():
        p = _os.path.join(OUT_DIR, name)
        with open(p, "wb") as f:
            f.write(data)
        print("  scritto   %-12s %8d byte" % (name, len(data)))
        tot += len(data)
    print("TOTALE: %d byte (%.2f MB) in %s" % (tot, tot / 1048576.0, OUT_DIR))
    print("Copiare la cartella 'opwolf' nella radice della microSD.")
    return 0


if __name__ == "__main__":
    sys.exit(main())

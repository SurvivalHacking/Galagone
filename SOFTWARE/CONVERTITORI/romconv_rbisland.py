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
# romconv_rbisland.py -- RAINBOW ISLANDS (Taito, 1987) da rbisland.zip -> SD
#
# Set ROM: **rbisland** (rev 1), il parent. 11 file su 11 verificati contro
# ROM_START(rbisland) di src/mame/taito/rbisland.cpp.
# ⚠️ NON e' la "Extra Version" (set `rbislande`, ROM b39-*): quella e' un altro
#    set con altre ROM e altri dati nel c-chip. Il logo del menu puo' essere
#    quello che si vuole, ma il gioco che parte e' Rainbow Islands rev 1.
#
# ============================================================================
# ⛔⛔⛔ IL C-CHIP NON STA NELLA ZIP, ED E' VOLUTO -- come su OPERATION WOLF
# ============================================================================
# Il set di MAME di OGGI chiede un DODICESIMO file, `cchip_b22-15.53` (8 KB):
# l'EPROM interna del **Taito TC0030CMD**. Nella zip non c'e', e non serve:
# questo porting NON emula il c-chip, lo **SIMULA**, esattamente come fa
# [[opwolf_cabinatone_port]].
# La simulazione e' quella di **MAME 0.180, src/mame/machine/rbisland.cpp**
# (Robert Gallagher, 2002): i dati furono ricavati inserendo un romset di
# servizio in una PCB vera e fotografando cio' che il c-chip rispondeva —
# «none of the data present has been 'made up', everything has been verified
# with real hardware».
# Le tabelle le estrae `romconv_rbisland_cchip.py` in
# `machines/rbisland/rbisland_cchip_data.h`: questo script non se ne occupa.
#
# HARDWARE (dal driver, non dedotto)
#   68000 @ 8 MHz (16 MHz / 2) -- **IRQ 4** (HOLD_LINE) a ogni vblank
#   Z80 @ 4 MHz (16 MHz / 4), banco a 0x4000-0x7FFF
#   YM2151 @ 4 MHz -- IRQ sulla linea 0 del Z80, e la sua porta di uscita e' il
#     **bankswitch** del Z80 (`port_write_handler().set_membank(...).mask(0x03)`)
#   PC060HA "ciu": il latch dei comandi 68000 <-> Z80, con NMI
#   PC080SN: due tilemap 64x64 di tile 8x8, scroll + rowscroll
#   PC090OJ: 256 sprite 16x16
#   schermo 320x256, **visibile 320x224** (`set_visarea(0, 319, 2*8, 30*8-1)`)
#   palette 2048 colori **xBGR_555** (R nei bit BASSI!), 60 Hz, MAME **ROT0**
#   ⛔ NIENTE ADPCM: qui il sonoro e' il solo YM2151 (Operation Wolf aveva in
#      piu' due MSM5205, e quel pezzo qui NON si porta).
#
# ⭐ GEOMETRIA: il gemello e' **SHINOBI**, che ha lo stesso identico quadro
#   320x224 e sta gia' su questa console: 780x588 a offset (122, 6), cioe'
#   scala **39/16** in orizzontale e **42/16** in verticale. Non si ricava di
#   nuovo e non si copia da un gioco "qualsiasi": si copia da quello che ha la
#   STESSA geometria ([[feedback_costante_del_primo_caso]], corollario MotoRace:
#   «e' un altro orizzontale» descrive il mobile, non il segnale).
#
# COSA PRODUCE (in "DA COPIARE SU SD/rbisland/"):
#   code.bin    512 KB  ROM 68000, big-endian, gia' interlacciata pari/dispari
#   snd.bin     112 KB  ROM del Z80 sonoro, nel layout della REGIONE di MAME
#   scr.bin       1 MB  16384 tile 8x8 a 4 bit, GIA' DECODIFICATI (1 byte/px)
#   spr.bin    1,25 MB   5120 sprite 16x16 a 4 bit, idem
#   totale: 2,88 MB
#
# ⛔ IL LAYOUT DI snd.bin NON E' IL FILE: e' la REGIONE.
#   `ROM_LOAD("b22-14.43", 0x00000, 0x4000) + ROM_CONTINUE(0x10000, 0xc000)`,
#   e i banchi sono `configure_entries(0, 4, &rom[0xc000], 0x4000)`. Quindi la
#   regione e' 0x1c000: i primi 16 KB del file a 0x0000, i restanti 48 KB a
#   0x10000, e in mezzo un buco di zeri. Spedire il file "liscio" farebbe
#   leggere al Z80 i banchi sbagliati.
#   ⭐ Verificato contro FBNeo, che fa la stessa cosa scritta in un altro modo
#   (`TaitoZ80Bank = (Data - 1) & 3` su un ROM lineare): per i valori che il
#   gioco usa davvero (1, 2, 3) le due mappe COINCIDONO byte per byte.
#
# ⛔ LA DECODIFICA della grafica e' quella di OPERATION WOLF, e per lo stesso
#   motivo: le due versioni di MAME dicono la stessa cosa in due posti diversi
#     0.180     ROM_LOAD (niente swap) + xoffset { 8, 12, 0, 4, 24, 28, 16, 20 }
#     di OGGI   ROM_LOAD16_WORD_SWAP   + gfx_8x8x4_packed_msb (standard)
#   Si segue il driver di OGGI ([[feedback_mame_driver_source]]): **word-swap**
#   sulla ROM, poi nibble impacchettati MSB-first, pixel pari = nibble ALTO.
#   ⚠️⚠️ MA GLI SPRITE SONO DI DUE FAMIGLIE: i primi 512 KB arrivano con
#   `ROM_LOAD16_WORD_SWAP`, gli ultimi 128 KB con `ROM_LOAD16_BYTE` (cioe'
#   INTERLACCIATI). Trattare tutta la regione allo stesso modo sporcherebbe
#   **solo l'ultimo quinto** della grafica -- il difetto che «sembra quasi
#   giusto» ([[feedback_set_rom_sbagliato_e_alias]]).
#
# Uso:  python romconv_rbisland.py [percorso/rbisland.zip]
#       python romconv_rbisland.py --verifica   (non scrive: rigenera e confronta)
# ============================================================================
import sys, zipfile, zlib

OUT_DIR = _os.path.join("DA COPIARE SU SD", "rbisland")

# (nome nello zip, dimensione, CRC32) -- da ROM_START(rbisland)
ROM_68K = [("b22-10-1.19", 0x10000, 0xe34a50ca),   # 0x00000 byte PARI (alto)
           ("b22-11-1.20", 0x10000, 0x6a31a093),   # 0x00001 byte DISPARI
           ("b22-08-1.21", 0x10000, 0x15d6e17a),   # 0x20000 pari
           ("b22-09-1.22", 0x10000, 0x454e66bc),   # 0x20001 dispari
           ("b22-03.23",   0x20000, 0x3ebb0fb8),   # 0x40000 pari
           ("b22-04.24",   0x20000, 0x91625e7f)]   # 0x40001 dispari
ROM_Z80 =  ("b22-14.43",   0x10000, 0x113c1a5b)
ROM_SCR =  ("b22-01.2",    0x80000, 0xb76c9168)    # "pc080sn" -- tile 8x8
ROM_SPRA = ("b22-02.5",    0x80000, 0x1b87ecf0)    # "pc090oj" 0x00000, WORD_SWAP
ROM_SPRB = ("b22-13.6",    0x10000, 0x2fda099f)    #           0x80000, byte PARI
ROM_SPRC = ("b22-12.7",    0x10000, 0x67a76dc6)    #           0x80001, byte DISPARI

CODE_SIZE = 0x80000      # ROM 68000 mappata a 0x000000-0x07FFFF
SND_SIZE  = 0x1c000      # la REGIONE "audiocpu", non il file
SCR_SIZE  = 0x80000      # ROM tile
SPR_SIZE  = 0xa0000      # ROM sprite (512 KB + 128 KB)

N_SCR = SCR_SIZE * 2 // (8 * 8)       # 16384 tile 8x8     (2 pixel per byte)
N_SPR = SPR_SIZE * 2 // (16 * 16)     #  5120 sprite 16x16


def read_rom(z, spec):
    """Estrae un file dalla zip controllandone dimensione e CRC32.

    ⭐ Il controllo del CRC non e' un lusso: con un set sbagliato il porting
    parte lo stesso e sbaglia di poco, che e' il difetto piu' difficile da
    riconoscere ([[feedback_set_rom_sbagliato_e_alias]]).
    """
    name, ln, crc = spec
    try:
        z.getinfo(name)
    except KeyError:
        raise SystemExit("ERRORE: nello zip manca il file '%s'.\n"
                         "        Serve il set MAME 'rbisland' (Rainbow Islands rev 1)." % name)
    data = z.read(name)
    if len(data) != ln:
        raise SystemExit("ERRORE: '%s' e' lungo %d byte, ne servono %d." % (name, len(data), ln))
    got = zlib.crc32(data) & 0xFFFFFFFF
    if got != crc:
        raise SystemExit("ERRORE: '%s' ha CRC %08X, atteso %08X.\n"
                         "        E' un altro set: questo porting vuole 'rbisland'.\n"
                         "        (la Extra Version e' 'rbislande' e ha ROM b39-*)" % (name, got, crc))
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
    """Costruisce i quattro file. Ritorna un dict nome -> bytes."""
    with zipfile.ZipFile(zip_path) as z:
        # --- 68000: sei ROM interlacciate a byte ------------------------------
        # ROM_LOAD16_BYTE mette la prima all'offset PARI: su big-endian e' il
        # byte ALTO di ogni word. Il core legge la ROM cosi' com'e'.
        code = bytearray(CODE_SIZE)
        for i, spec in enumerate(ROM_68K):
            d = read_rom(z, spec)
            base = (0x00000, 0x00000, 0x20000, 0x20000, 0x40000, 0x40000)[i]
            disp = i & 1                  # 0 = byte pari (alto), 1 = dispari
            code[base + disp : base + disp + 2 * len(d) : 2] = d

        # --- Z80 sonoro: LAYOUT DELLA REGIONE, non del file -------------------
        # ROM_LOAD(0x0000, 0x4000) + ROM_CONTINUE(0x10000, 0xc000)
        f = read_rom(z, ROM_Z80)
        snd = bytearray(SND_SIZE)
        snd[0x00000:0x04000] = f[0x0000:0x4000]
        snd[0x10000:0x1c000] = f[0x4000:0x10000]

        # --- tile: word-swap, poi nibble -> byte ------------------------------
        scr = decode_4bpp(word_swap(read_rom(z, ROM_SCR)), N_SCR, 8)

        # --- sprite: DUE famiglie di caricamento nella stessa regione ---------
        spr_raw = bytearray(SPR_SIZE)
        spr_raw[0x00000:0x80000] = word_swap(read_rom(z, ROM_SPRA))
        b = read_rom(z, ROM_SPRB)          # ROM_LOAD16_BYTE 0x80000 (pari)
        c = read_rom(z, ROM_SPRC)          # ROM_LOAD16_BYTE 0x80001 (dispari)
        spr_raw[0x80000:0xa0000:2] = b
        spr_raw[0x80001:0xa0000:2] = c
        spr = decode_4bpp(spr_raw, N_SPR, 16)

    return {"code.bin": bytes(code), "snd.bin": bytes(snd),
            "scr.bin": bytes(scr),  "spr.bin": bytes(spr)}


def main():
    args = [a for a in sys.argv[1:]]
    verifica = "--verifica" in args
    args = [a for a in args if not a.startswith("--")]
    zip_path = args[0] if args else _os.path.join("ROMS", "rbisland.zip")

    if not _os.path.isfile(zip_path):
        raise SystemExit("ERRORE: non trovo '%s'." % zip_path)

    print("RAINBOW ISLANDS (Taito 1987) - set 'rbisland' (rev 1)")
    print("zip: %s" % zip_path)
    files = build(zip_path)

    if verifica:
        # ⭐ --verifica non scrive NIENTE: rigenera e confronta con cio' che c'e'
        # gia' sulla SD di staging, byte per byte. E' quello che sostituisce un
        # flash ([[feedback_verify_against_source_not_copy]]).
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
        with open(p, "wb") as fp:
            fp.write(data)
        print("  scritto   %-12s %8d byte" % (name, len(data)))
        tot += len(data)
    print("TOTALE: %d byte (%.2f MB) in %s" % (tot, tot / 1048576.0, OUT_DIR))
    print("Copiare la cartella 'rbisland' nella radice della microSD.")
    return 0


if __name__ == "__main__":
    sys.exit(main())

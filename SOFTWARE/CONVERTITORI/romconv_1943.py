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
# romconv_1943.py -- 1943: THE BATTLE OF MIDWAY (Capcom, 1987) -> SD
#
# Set ROM: **1943** (Euro), il parent. 36 file su 37 verificati uno per uno
# (dimensione + CRC32) contro ROM_START(1943) di src/mame/capcom/1943.cpp.
# Il 37esimo e' il micro di protezione e NON c'e': vedi qui sotto.
#
# ============================================================================
# ⛔⛔⛔ L'8751 NON STA NELLA ZIP, ED E' PREVISTO
# ============================================================================
# Il set di MAME chiede un file in piu', `bm.7k` (4 KB): la ROM interna del
# **C8751H-88**, il microcontrollore di protezione. Nella zip dell'utente ci
# sono **36 file su 36 col CRC giusto** e quello no. E' la stessa situazione
# del c-chip di OPERATION WOLF ([[opwolf_cabinatone_port]]).
#
# ⭐ Qui pero' se ne esce a buon mercato, e lo dice il driver stesso:
#     "The MCU is actually hooked up to a lot more than it actually uses.
#      It can potentially communicate with the audio CPU, read the current
#      vertical line and has a vblank counter. All this isn't used by the MCU
#      program, **it only exchanges a value with the main CPU**."
#   Cioe' tutta la protezione e' UN byte in -> UN byte out: il gioco scrive in
#   0xC807 e rilegge la risposta da 0xC007.
#
# ⭐⭐ La tabella delle risposte e' gia' stata ricavata da chi il dump ce
#   l'aveva: **FBNeo, src/burn/drv/pre90s/d_1943.cpp**, funzione
#   `Drv1943ProtRead()` — 32 coppie, col commento che dice da dove vengono
#   ("a table at $21a containing 64 entries, even is case, odd is return
#   value"). In FBNeo `bm.7k` e' marcato **BRF_OPT**, cioe' opzionale: quel
#   driver fa girare questo stesso set senza l'MCU, da anni.
#   👉 Le 32 coppie stanno in `1943.cpp` (`ow`-style: dati citati con la loro
#   fonte), NON in questo script: sono 32 numeri, non una tabella da generare.
#
# ⚠️ Percio' questo script **non cerca `bm.7k` e non si lamenta se manca**.
#   Se un domani si volesse emulare l'MCU per davvero servirebbe quel dump —
#   il core MCS-51 in `cpus/mcs51/` c'e' gia' (l'ha portato GOLDEN AXE).
#   Scritto qui perche' «manca un file» non sembri una svista
#   ([[feedback_esistere_non_e_funzionare]]).
#
# HARDWARE (dal driver, non dedotto)
#   Z80 main  @ 6 MHz (24/4)   -- 2 IRQ per quadro, alle righe 144 e 240
#   Z80 sound @ 3 MHz (24/8)   -- 4 IRQ per quadro (ogni 64 righe, sulla 32)
#   I8751     @ 3 MHz (24/8)   -- SIMULATO (vedi sopra)
#   2x YM2203 @ 1,5 MHz (24/16) -- gli stessi due di COMMANDO e BLACK TIGER
#   video 384x262, **visibile 256x224** (set_raw: X 0..255, Y **16..239**)
#   MAME: **ROT270** -> menu SHOOT'EM UP VERTICALI, monitor girato
#
# ⛔⛔ LE RIGHE VISIBILI PARTONO DALLA **16**, non da 0. E' la trappola gia'
#   pagata su BLACK TIGER ([[feedback_no_debug_static_only]]: «inquadratura
#   sbagliata -> set_raw(...,262,16,240)»). Sta scritta qui perche' il
#   convertitore non la puo' sbagliare, ma il .cpp si'.
#
# I QUATTRO BANCHI DI GRAFICA (gfx_1943 del driver)
#   gfx1 "chars"   8x8   2 bit, 2048 tile   -- il piano dei testi
#   gfx2 "bg"      32x32 4 bit,  512 tile   -- sfondo scorrevole 1 (SCR)
#   gfx3 "fg"      32x32 4 bit,  128 tile   -- sfondo scorrevole 2 (SCR2)
#   gfx4 "sprites" 16x16 4 bit, 2048 sprite -- OBJ
# ⚠️ gfx2/3/4 hanno i piani a **RGN_FRAC(1,2)**: i due bit alti di ogni pixel
#   stanno nella seconda META' della regione. Non e' un dettaglio di formato:
#   sbagliarlo da' un'immagine riconoscibile ma coi colori a metа' — cioe' il
#   difetto che sembra «palette sbagliata» e non lo e'.
#
# COSA PRODUCE (in "DA COPIARE SU SD/1943/"):
#   code.bin     192 KB  ROM Z80 principale (32 KB fissi + 5 banchi da 16 KB)
#   snd.bin       32 KB  ROM del Z80 sonoro, in chiaro
#   chars.bin    128 KB  2048 tile 8x8 a 2 bit, GIA' DECODIFICATI (1 byte/px)
#   bg.bin       512 KB   512 tile 32x32 a 4 bit, idem
#   fg.bin       128 KB   128 tile 32x32 a 4 bit, idem
#   spr.bin      512 KB  2048 sprite 16x16 a 4 bit, idem
#   tilerom.bin   64 KB  le due mappe degli sfondi (codice+attributo per tile)
#   proms.bin      3 KB  le 12 PROM, GREZZE
#   totale: 1,53 MB
#
# ⭐ La grafica si spedisce DECODIFICATA (come CABAL, TOKI e OPERATION WOLF):
#   il formato a bitplane sparsi costa 4 estrazioni di bit per pixel, e sono
#   1,3 milioni di pixel a ogni avvio. Sulla SD lo spazio c'e'.
#   ⚠️ In PSRAM occupano uguale nei due casi (1 byte per pixel in memoria).
#
# ⭐ Le PROM si spediscono GREZZE perche' il .cpp ne usa una **anche a
#   runtime**: la priorita' sprite/sfondo legge `proms[0x900 + c + color*16]`
#   dentro il ciclo di disegno (`_1943_drawgfx` di MAME). Precalcolare la sola
#   tavolozza e buttare il resto avrebbe tolto quel dato.
#
# Uso:  python romconv_1943.py [percorso/1943.zip]
#       python romconv_1943.py --verifica    (non scrive: rigenera e confronta)
# ============================================================================
import sys, zipfile, zlib

OUT_DIR = _os.path.join("DA COPIARE SU SD", "1943")

# ---------------------------------------------------------------- le ROM ----
# (nome nello zip, dimensione, CRC32, offset nella regione) -- da ROM_START(1943)
ROM_MAIN = [("bme01.12d", 0x8000, 0x55fd447e, 0x00000),   # 0000-7FFF fissi
            ("bme02.13d", 0x10000, 0x073fc57c, 0x10000),  # banchi 0-1
            ("bme03.14d", 0x10000, 0x835822c2, 0x20000)]  # banchi 2-3
ROM_SND  = [("bm05.4k",   0x8000, 0xee2bd2d7, 0x0000)]

ROM_CHAR = [("bm04.5h",   0x8000, 0x46cb9d3d, 0x0000)]

ROM_BG   = [("bm15.10f",  0x8000, 0x6b1a0443, 0x00000),
            ("bm16.11f",  0x8000, 0x23c908c2, 0x08000),
            ("bm17.12f",  0x8000, 0x46bcdd07, 0x10000),
            ("bm18.14f",  0x8000, 0xe6ae7ba0, 0x18000),
            ("bm19.10j",  0x8000, 0x868ababc, 0x20000),
            ("bm20.11j",  0x8000, 0x0917e5d4, 0x28000),
            ("bm21.12j",  0x8000, 0x9bfb0d89, 0x30000),
            ("bm22.14j",  0x8000, 0x04f3c274, 0x38000)]

ROM_FG   = [("bm24.14k",  0x8000, 0x11134036, 0x0000),
            ("bm25.14l",  0x8000, 0x092cf9c1, 0x8000)]

ROM_SPR  = [("bm06.10a",  0x8000, 0x97acc8af, 0x00000),
            ("bm07.11a",  0x8000, 0xd78f7197, 0x08000),
            ("bm08.12a",  0x8000, 0x1a626608, 0x10000),
            ("bm09.14a",  0x8000, 0x92408400, 0x18000),
            ("bm10.10c",  0x8000, 0x8438a44a, 0x20000),
            ("bm11.11c",  0x8000, 0x6c69351d, 0x28000),
            ("bm12.12c",  0x8000, 0x5e7efdb7, 0x30000),
            ("bm13.14c",  0x8000, 0x1143829a, 0x38000)]

ROM_TILE = [("bm14.5f",   0x8000, 0x4d3c6401, 0x0000),    # mappa dello SCR
            ("bm23.8k",   0x8000, 0xa52aecbd, 0x8000)]    # mappa dello SCR2

# Le 12 PROM, NELL'ORDINE della regione "proms": l'ordine E' il formato, perche'
# il .cpp le indirizza per offset (0x000 rosso, 0x300 char, 0x900 priorita'...).
ROM_PROM = [("bm1.12a",  0x100, 0x74421f18, 0x000),   # rosso
            ("bm2.13a",  0x100, 0xac27541f, 0x100),   # verde
            ("bm3.14a",  0x100, 0x251fb6ff, 0x200),   # blu
            ("bm5.7f",   0x100, 0x206713d0, 0x300),   # lookup dei char
            ("bm10.7l",  0x100, 0x33c2491c, 0x400),   # lookup fg
            ("bm9.6l",   0x100, 0xaeea4af7, 0x500),   # banco di palette fg
            ("bm12.12m", 0x100, 0xc18aa136, 0x600),   # lookup bg
            ("bm11.12l", 0x100, 0x405aae37, 0x700),   # banco di palette bg
            ("bm8.8c",   0x100, 0xc2010a9e, 0x800),   # lookup sprite
            ("bm7.7c",   0x100, 0xb56f30c3, 0x900),   # banco palette sprite
            ("bm4.12c",  0x100, 0x91a8a2e1, 0xa00),   # priorita' (MAME: non usata)
            ("bm6.4b",   0x100, 0x0eaf5158, 0xb00)]   # timing video (non usata)

MAIN_SIZE = 0x30000
SND_SIZE  = 0x10000      # la regione e' 64 KB anche se la ROM e' 32
PROM_SIZE = 0x0c00


def read_rom(z, spec):
    """Estrae un file dalla zip controllandone dimensione e CRC32.

    ⭐ Il controllo del CRC non e' un lusso: con un set sbagliato il porting
    parte lo stesso e sbaglia di poco, che e' il difetto piu' difficile da
    riconoscere ([[feedback_set_rom_sbagliato_e_alias]]).
    ⚠️ `bme01.12d` e' marcato BAD_DUMP in MAME ("this rom was hacked, we need a
    dump of an original"): il CRC atteso e' quello del file hackerato, che e'
    l'unico che esista. Non e' un errore nostro ed e' cio' che MAME stessa usa.
    """
    name, ln, crc, _off = spec
    try:
        z.getinfo(name)
    except KeyError:
        raise SystemExit("ERRORE: nello zip manca il file '%s'.\n"
                         "        Serve il set MAME '1943' (Euro)." % name)
    data = z.read(name)
    if len(data) != ln:
        raise SystemExit("ERRORE: '%s' e' lungo %d byte, ne servono %d." % (name, len(data), ln))
    got = zlib.crc32(data) & 0xFFFFFFFF
    if got != crc:
        raise SystemExit("ERRORE: '%s' ha CRC %08X, atteso %08X.\n"
                         "        E' un altro set: questo porting vuole '1943' (Euro)." % (name, got, crc))
    return data


def carica(z, specs, size=None):
    """Monta una regione mettendo ogni ROM al suo offset."""
    tot = size if size is not None else max(o + l for (_n, l, _c, o) in specs)
    reg = bytearray(tot)
    for spec in specs:
        reg[spec[3]:spec[3] + spec[1]] = read_rom(z, spec)
    return reg


# ------------------------------------------------------- decodifica grafica --
# Trascrizione LETTERALE di come MAME legge un gfx_layout: l'indirizzo di ogni
# bit e' `charincrement*n + yoffset[y] + xoffset[x] + planeoffset[p]`, i byte si
# leggono MSB per primo, e il piano elencato per PRIMO e' il bit PIU' ALTO del
# pixel ([[feedback_verify_against_source_not_copy]]: si trascrive, non si
# reinventa il formato).
def STEP(n, start, step):
    return [start + i * step for i in range(n)]


def decode(src, total, w, h, planeoffset, xoffset, yoffset, charincrement):
    planes = len(planeoffset)
    # indirizzi di bit (relativi all'inizio del tile) precalcolati una volta
    addr = []
    for y in range(h):
        for x in range(w):
            addr.append([yoffset[y] + xoffset[x] + p for p in planeoffset])
    out = bytearray(total * w * h)
    o = 0
    for n in range(total):
        base = n * charincrement
        for bits in addr:
            v = 0
            for b in bits:
                a = base + b
                v = (v << 1) | ((src[a >> 3] >> (7 - (a & 7))) & 1)
            out[o] = v
            o += 1
    return out


# charlayout del driver: 8x8, 2 bit, piani {4,0}
CHAR_XOFF = STEP(4, 0, 1) + STEP(4, 4 * 2, 1)
CHAR_YOFF = STEP(8, 0, 4 * 2 * 2)
CHAR_INC  = 16 * 8

# tilelayout del driver: 32x32, 4 bit -- i due bit alti nella seconda meta'
TILE_XOFF = (STEP(4, 0, 1)                + STEP(4, 4 * 2, 1) +
             STEP(4, 4 * 2 * 2 * 32, 1)   + STEP(4, 4 * 2 * 2 * 32 + 4 * 2, 1) +
             STEP(4, 4 * 2 * 2 * 64, 1)   + STEP(4, 4 * 2 * 2 * 64 + 4 * 2, 1) +
             STEP(4, 4 * 2 * 2 * 96, 1)   + STEP(4, 4 * 2 * 2 * 96 + 4 * 2, 1))
TILE_YOFF = STEP(32, 0, 4 * 2 * 2)
TILE_INC  = 256 * 8

# spritelayout del driver: 16x16, 4 bit, stessa struttura
SPR_XOFF = (STEP(4, 0, 1)              + STEP(4, 4 * 2, 1) +
            STEP(4, 4 * 2 * 2 * 16, 1) + STEP(4, 4 * 2 * 2 * 16 + 4 * 2, 1))
SPR_YOFF = STEP(16, 0, 4 * 2 * 2)
SPR_INC  = 64 * 8


def build(zip_path):
    """Costruisce gli otto file. Ritorna un dict nome -> bytes."""
    with zipfile.ZipFile(zip_path) as z:
        code = carica(z, ROM_MAIN, MAIN_SIZE)
        snd  = carica(z, ROM_SND,  SND_SIZE)
        prom = carica(z, ROM_PROM, PROM_SIZE)
        tile = carica(z, ROM_TILE)

        rchar = carica(z, ROM_CHAR)
        rbg   = carica(z, ROM_BG)
        rfg   = carica(z, ROM_FG)
        rspr  = carica(z, ROM_SPR)

    # RGN_FRAC(1,2): meta' regione, IN BIT (i planeoffset sono indirizzi di bit)
    half_bg  = len(rbg)  * 8 // 2
    half_fg  = len(rfg)  * 8 // 2
    half_spr = len(rspr) * 8 // 2

    n_char = len(rchar) * 8 // CHAR_INC          # 2048
    n_bg   = (len(rbg)  * 8 // 2) // TILE_INC    #  512
    n_fg   = (len(rfg)  * 8 // 2) // TILE_INC    #  128
    n_spr  = (len(rspr) * 8 // 2) // SPR_INC     # 2048

    print("  decodifica: %d char 8x8, %d tile BG 32x32, %d tile FG 32x32, %d sprite 16x16"
          % (n_char, n_bg, n_fg, n_spr))

    chars = decode(rchar, n_char, 8, 8, [4, 0], CHAR_XOFF, CHAR_YOFF, CHAR_INC)
    bg    = decode(rbg,  n_bg,  32, 32, [half_bg + 4,  half_bg,  4, 0], TILE_XOFF, TILE_YOFF, TILE_INC)
    fg    = decode(rfg,  n_fg,  32, 32, [half_fg + 4,  half_fg,  4, 0], TILE_XOFF, TILE_YOFF, TILE_INC)
    spr   = decode(rspr, n_spr, 16, 16, [half_spr + 4, half_spr, 4, 0], SPR_XOFF,  SPR_YOFF,  SPR_INC)

    return {"code.bin":    bytes(code),
            "snd.bin":     bytes(snd),
            "chars.bin":   bytes(chars),
            "bg.bin":      bytes(bg),
            "fg.bin":      bytes(fg),
            "spr.bin":     bytes(spr),
            "tilerom.bin": bytes(tile),
            "proms.bin":   bytes(prom)}


def main():
    args = [a for a in sys.argv[1:]]
    verifica = "--verifica" in args
    args = [a for a in args if not a.startswith("--")]
    zip_path = args[0] if args else _os.path.join("ROMS", "1943.zip")

    if not _os.path.isfile(zip_path):
        raise SystemExit("ERRORE: non trovo '%s'." % zip_path)

    print("1943: THE BATTLE OF MIDWAY (Capcom 1987) - set '1943' (Euro)")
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
    print("Copiare la cartella '1943' nella radice della microSD.")
    return 0


if __name__ == "__main__":
    sys.exit(main())

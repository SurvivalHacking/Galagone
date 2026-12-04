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
# romconv_galaga.py — da `ROMS/galaga.zip` agli header PROGMEM di
#                     `machines/galaga/`.
#
# ⭐⭐ E' LA TRASCRIZIONE, IN UN FILE SOLO, DELLA CATENA DI GALAGINO
# (`romconv/conv_galaga.bat`: unpack + romconv + tileconv + spriteconv +
# cmapconv + audioconv). Gli algoritmi sono copiati alla lettera da quegli
# script — bit per bit, compresa la formattazione del testo prodotto.
#
# ⭐ PERCHE' LA FORMATTAZIONE CONTA: cosi' l'uscita si puo' confrontare
# **byte per byte** con gli header che vengono dal porting SPINNERINO PLUS, che
# gira su hardware vero. E' la verifica che rende il convertitore attendibile
# senza doverlo provare sul cabinato ([[feedback_verify_against_source_not_copy]]):
# non si confrontano due mie copie, si confronta la mia contro quella collaudata.
#     python romconv_galaga.py --verifica     -> confronta e basta, non scrive
#     python romconv_galaga.py                -> confronta e RISCRIVE gli header
#
# ⚠️ TRE header di `machines/galaga/` NON si generano da qui, e non e' una
# dimenticanza — non vengono dalla ROM del gioco:
#   · `galaga_starseed.h`   il campo di stelle e' generato da un circuito, non
#                           dalla ROM: la tabella e' ricavata dall'hardware
#                           (romconv/starsets.py di Galagino, dati fissi);
#   · `galaga_sample_boom.h` il campione dell'esplosione (il 54XX non e'
#                           emulato: si suona un campione);
#   · `galaga_logo.h`       il marquee per il menu (da `convert_galaga_logo.py`).
# ============================================================================
import sys, zipfile, io, difflib

ZIP  = _os.path.join("ROMS", "galaga.zip")
DEST = _os.path.join("machines", "galaga")

# I file del set MAME `galaga` (parent, revisione B) e il loro CRC32: se la zip
# fosse un altro set i dati sarebbero diversi senza che nulla lo segnali.
ATTESI = {
    "gg1_1b.3p":  (4096, 0xAB036C9F), "gg1_2b.3m":  (4096, 0xD9232240),
    "gg1_3.2m":   (4096, 0x753CE503), "gg1_4b.2l":  (4096, 0x499FCC76),
    "gg1_5b.3f":  (4096, 0xBB5CAAE3), "gg1_7b.2c":  (4096, 0xD016686B),
    "gg1_9.4l":   (4096, 0x58B2F47C), "gg1_11.4d":  (4096, 0xAD447C80),
    "gg1_10.4f":  (4096, 0xDD6F1AFC),
    "prom-1.1d":   (256, 0x7A2815B4), "prom-3.1c":   (256, 0x4A04BB6B),
    "prom-4.2n":   (256, 0x59B6EDAB), "prom-5.5n":    (32, 0x54603C6B),
}


# ---------------------------------------------------------------- romconv.py
# Le patch alla ROM principale: saltano il test della RAM dei tile, riducono il
# test della RAM a un giro solo e saltano il test delle ROM. Sono di Galagino
# (romconv/romconv.py, dizionario PATCHES) e servono a non far aspettare il
# collaudo a ogni accensione.
PATCHES = [
    (0x3382, 0x06, 0xc3), (0x3383, 0x0a, 0x35), (0x3384, 0xd9, 0x34),
    (0x348a, 0x1e, 0x01), (0x352b, 0xe5, 0xc9),
]


def genera_rom(nome, blocchi, patch=False):
    out = io.StringIO()
    offset = 0
    out.write("const unsigned char " + nome + "[] = {\n  ")
    for bi, dati in enumerate(blocchi):
        dati = list(dati)
        if patch:
            for a, atteso, nuovo in PATCHES:
                if a - offset < len(dati):
                    if dati[a - offset] != atteso:
                        sys.exit(f"ERRORE: patch a {hex(a)}: trovato "
                                 f"{hex(dati[a-offset])} invece di {hex(atteso)}")
                    dati[a - offset] = nuovo
        offset += len(dati)
        for i, b in enumerate(dati):
            out.write("0x{:02X}".format(b))
            if i != len(dati) - 1 or bi != len(blocchi) - 1:
                out.write(",")
                if i & 15 == 15:
                    out.write("\n  ")
            else:
                out.write("\n")
    out.write("};\n")
    return out.getvalue()


# ---------------------------------------------------------------- tileconv.py
def parse_chr(data):
    """8x8 a 2 bit/pixel, formato Galaga/Pac-Man."""
    char = []
    for y in range(8):
        row = []
        for x in range(8):
            byte = data[15 - x - 2 * (y & 4)]
            c0 = 1 if byte & (0x08 >> (y & 3)) else 0
            c1 = 2 if byte & (0x80 >> (y & 3)) else 0
            row.append(c0 + c1)
        char.append(row)
    return char


def dump_chr(data):
    hexs = []
    for y in range(8):
        val = 0
        for x in range(8):
            val = (val >> 2) + (data[y][x] << (16 - 2))
        hexs.append(hex(val))
    return ",".join(hexs)


def genera_tilemap(nome, dati):
    if len(dati) != 4096:
        sys.exit("ERRORE: la ROM dei tile non e' da 4096 byte")
    chars = [parse_chr(dati[16 * c:16 * (c + 1)]) for c in range(256)]
    righe = [" { " + dump_chr(c) + " }" for c in chars]
    return ("const unsigned short " + nome + "[][8] = {\n" +
            ",\n".join(righe) + "\n};\n")


# -------------------------------------------------------------- spriteconv.py
def parse_sprite(data):
    sprite = []
    for y in range(16):
        row = []
        for x in range(16):
            idx = ((y & 8) << 1) + (((x & 8) ^ 8) << 2) + (7 - (x & 7)) + 2 * (y & 4)
            c0 = 1 if data[idx] & (0x08 >> (y & 3)) else 0
            c1 = 2 if data[idx] & (0x80 >> (y & 3)) else 0
            row.append(c0 + c1)
        sprite.append(row)
    return sprite


def dump_sprite(data, flip_x, flip_y):
    hexs = []
    for y in (range(16) if not flip_y else reversed(range(16))):
        val = 0
        for x in range(16):
            if not flip_x:
                val = (val >> 2) + (data[y][x] << (32 - 2))
            else:
                val = (val << 2) + data[y][x]
        hexs.append(hex(val))
    return ",".join(hexs)


def genera_spritemap(nome, rom_a, rom_b):
    sprites = []
    for dati in (rom_a, rom_b):
        if len(dati) != 4096:
            sys.exit("ERRORE: una ROM degli sprite non e' da 4096 byte")
        for s in range(64):
            sprites.append(parse_sprite(dati[64 * s:64 * (s + 1)]))

    out = io.StringIO()
    out.write("const unsigned long " + nome + "[][" + str(len(sprites)) + "][16] = {\n")
    # ⭐ le quattro varianti di flip sono PRECALCOLATE: la flash abbonda, il
    #    tempo per quadro no. L'ORDINE (nessuno, Y, X, XY) e' quello che il
    #    renderer indicizza con `flags & 3`: non si tocca.
    for fx, fy in ((False, False), (False, True), (True, False), (True, True)):
        out.write(" {\n")
        out.write(",\n".join("  { " + dump_sprite(s, fx, fy) + " }" for s in sprites))
        out.write("\n }\n" if (fx and fy) else "\n },\n")
    out.write("};\n")
    return out.getvalue()


# ---------------------------------------------------------------- cmapconv.py
def parse_palette(dati):
    """32 valori bbgggrrr -> RGB565 **byte-swapped** (display SPI)."""
    palette = []
    for c in dati:
        b = 31 * ((c >> 6) & 0x3) // 3
        g = 63 * ((c >> 3) & 0x7) // 7
        r = 31 * ((c >> 0) & 0x7) // 7
        rgb = (r << 11) + (g << 5) + b
        palette.append(((rgb & 0xff00) >> 8) + ((rgb & 0xff) << 8))
    return palette


def genera_colormap(nome, dati, palette):
    if len(dati) != 256:
        sys.exit("ERRORE: una PROM di colormap non e' da 256 byte")
    colori = []
    for idx in range(64):
        c = dati[4 * idx:4 * (idx + 1)]
        for v in c:
            if v > 15:
                sys.exit("ERRORE: indice di colore fuori intervallo")
        colori.append("{" + ",".join(hex(palette[a]) for a in c) + "}")
    return ("const unsigned short " + nome + "[][4] = {\n" +
            ",\n".join(colori) + "\n};\n")


# --------------------------------------------------------------- audioconv.py
def genera_wavetable(nome, sorgente, dati):
    if len(dati) != 256:
        sys.exit("ERRORE: la PROM delle onde non e' da 256 byte")
    out = io.StringIO()
    out.write("const signed char " + nome + "[][32] = {\n")
    for w in range(8):
        out.write("// " + sorgente + " wave #{:d}\n".format(w))
        # il disegnino della forma d'onda: e' nel sorgente, e serve a vederla
        for y in range(8):
            out.write("//")
            for s in range(32):
                if dati[32 * w + s] == 15 - 2 * y:
                    out.write("---")
                elif dati[32 * w + s] == 15 - (2 * y + 1):
                    out.write("___")
                else:
                    out.write("   ")
            out.write("\n")
        out.write(" {")
        for s in range(32):
            out.write("{:2d}".format(dati[32 * w + s] - 7))
            if s != 31:
                out.write(",")
            elif w != 7:
                out.write("},\n")
            else:
                out.write("}\n")
        out.write("\n")
    out.write("};\n")
    return out.getvalue()


# ============================================================================
def main():
    verifica_soltanto = "--verifica" in sys.argv

    if not _os.path.isfile(ZIP):
        sys.exit(f"ERRORE: manca {ZIP}")
    z = zipfile.ZipFile(ZIP)
    rom = {}
    for nome, (dim, crc) in ATTESI.items():
        if nome not in z.namelist():
            sys.exit(f"ERRORE: {ZIP} non contiene {nome} — set sbagliato?")
        info = z.getinfo(nome)
        if info.file_size != dim or info.CRC != crc:
            sys.exit(f"ERRORE: {nome} e' {info.file_size} byte CRC {info.CRC:08X}, "
                     f"attesi {dim} byte CRC {crc:08X}")
        rom[nome] = z.read(nome)
    print(f"{ZIP}: {len(rom)} file, dimensioni e CRC verificati")

    palette = parse_palette(rom["prom-5.5n"])

    generati = {
        "galaga_rom1.h": genera_rom("galaga_rom_cpu1",
                                    [rom["gg1_1b.3p"], rom["gg1_2b.3m"],
                                     rom["gg1_3.2m"],  rom["gg1_4b.2l"]], patch=True),
        "galaga_rom2.h": genera_rom("galaga_rom_cpu2", [rom["gg1_5b.3f"]]),
        "galaga_rom3.h": genera_rom("galaga_rom_cpu3", [rom["gg1_7b.2c"]]),
        "galaga_tilemap.h": genera_tilemap("galaga_tilemap", rom["gg1_9.4l"]),
        "galaga_spritemap.h": genera_spritemap("galaga_sprites",
                                               rom["gg1_11.4d"], rom["gg1_10.4f"]),
        # ⚠️ sprite = prime 16 voci della palette, tile = seconde 16
        "galaga_cmap_sprites.h": genera_colormap("galaga_colormap_sprites",
                                                 rom["prom-3.1c"], palette[0:16]),
        "galaga_cmap_tiles.h":   genera_colormap("galaga_colormap_tiles",
                                                 rom["prom-4.2n"], palette[16:32]),
        "galaga_wavetable.h": genera_wavetable("galaga_wavetable",
                                               "prom-1.1d", rom["prom-1.1d"]),
    }

    uguali = diversi = 0
    for nome, testo in generati.items():
        p = _os.path.join(DEST, nome)
        vecchio = None
        if _os.path.isfile(p):
            # ⚠️ gli header di SPINNERINO sono a CRLF (generati su Windows col
            #    modo testo predefinito di Python): il confronto si fa sul testo
            #    NORMALIZZATO, o "identico" diventerebbe "diverso" per i soli
            #    fine-riga — e la riscrittura li rimette a CRLF, cosi' una
            #    rigenerazione non produce un diff finto su 8 file.
            vecchio = open(p, encoding="utf-8", errors="replace",
                           newline="").read().replace("\r\n", "\n")
        if vecchio == testo:
            print(f"  {nome:24s} IDENTICO all'header del porting che gira "
                  f"({len(testo)} byte)")
            uguali += 1
        else:
            diversi += 1
            if vecchio is None:
                print(f"  {nome:24s} NUOVO ({len(testo)} byte)")
            else:
                d = list(difflib.unified_diff(vecchio.splitlines(),
                                              testo.splitlines(), n=0))
                print(f"  {nome:24s} DIVERSO!: {len(d)} righe di differenza")
                for r in d[:8]:
                    print("      " + r[:110])
        if not verifica_soltanto:
            with open(p, "w", encoding="utf-8", newline="\r\n") as f:
                f.write(testo)

    print(f"\n{uguali} identici, {diversi} diversi.")
    if diversi == 0:
        print("OK: il convertitore riproduce ESATTAMENTE gli header del porting "
              "SPINNERINO PLUS: la zip in ROMS/ e' il set giusto e la catena di\n"
              "   conversione e' quella di Galagino, bit per bit.")
    if not verifica_soltanto:
        print(f"({DEST} riscritto)")
    return 0 if diversi == 0 else 1


if __name__ == "__main__":
    sys.exit(main())

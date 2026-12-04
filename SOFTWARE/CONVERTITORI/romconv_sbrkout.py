#!/usr/bin/env python3
import os as _os, sys as _sys
def _project_root():
    d = _os.path.dirname(_os.path.abspath(__file__))
    # lo script vive in DUE copie (radice e "ROM CONVERTER PY"): in entrambi i
    # casi si lavora dalla RADICE del progetto ([[feedback_python_converters]]).
    if _os.path.basename(d).upper() == "ROM CONVERTER PY":
        d = _os.path.dirname(d)
    return d
_os.chdir(_project_root())
# ----------------------------------------------------------------------------
# romconv_sbrkout.py — SUPER BREAKOUT (Atari 1978, set MAME «sbrkout», rev 04)
#                      per CABINATONE, ROM in FLASH.
#
# Trascritto da `romconv_sbrkout.py` di SPINNERINO PLUS, dove il gioco gira sul
# device: stessi file, stessa disposizione, stessi header. Cambia solo da dove
# legge e dove scrive (dentro il progetto, mai un percorso di questo PC:
# [[feedback_mai_percorsi_del_mio_pc]]), e in piu' controlla le CRC.
#
# Driver MAME `src/mame/atari/sbrkout.cpp` (master), riga
#   GAMEL( 1978, sbrkout, 0, sbrkout, sbrkout, sbrkout_state, empty_init,
#          ROT270, "Atari", "Super Breakout (rev 04)", ... )
# CRC di `ROM_START( sbrkout )`, controllate file per file
# ([[feedback_set_rom_sbagliato_e_alias]]). Le due PROM (sync e memory mapper)
# non servono: il quadro e' monocromatico e la mappa e' scritta nel .cpp.
# Nemmeno la ROM della palla (033282.k6) finisce in un header: sbrkout.cpp
# disegna la palla come un blocco 6x6 (scelta dello SPINNERINO, vedi la'), ma
# la sua CRC si controlla lo stesso, perche' dice che lo zip e' il set giusto.
#
# Ingresso : ROMS/sbrkout.zip
# Uscita   : machines/sbrkout/
#   sbrkout_rom_cpu.h    16384 byte = la regione "maincpu" intera ($0000-$3FFF,
#                        ROM a $2800-$3FFF, il resto 0xFF), indicizzata con
#                        l'indirizzo del 6502 come sullo SPINNERINO
#   sbrkout_gfx_char.h    1024 byte = regione "gfx1" (033280.p4 + 033281.r4)
#
# USO:  python romconv_sbrkout.py
#       python romconv_sbrkout.py --verifica
#             (non scrive: confronta i VALORI coi due header gia' presenti)
#       python romconv_sbrkout.py --contro-header <cartella>
#             (non scrive: confronta coi due header del porting SPINNERINO,
#              sbrkout_rom_cpu.h e sbrkout_gfx_char.h, nella cartella data)
# ----------------------------------------------------------------------------
import zipfile, zlib, re

ZIP = _os.path.join("ROMS", "sbrkout.zip")
OUT = _os.path.join("machines", "sbrkout")

# (file nello zip, indirizzo nella regione, lunghezza, CRC di MAME)
CPU = [
    ("033453.c1", 0x2800, 0x800, 0xa35d00e3),
    ("033454.d1", 0x3000, 0x800, 0xd42ea79a),
    ("033455.e1", 0x3800, 0x800, 0xe0a6871c),
]
CHAR = [
    ("033280.p4", 0x000, 0x200, 0x5a69ce85),
    ("033281.r4", 0x200, 0x200, 0x066bd624),
]
BALL = ("033282.k6", 0x20, 0x6228736b)


def leggi(z, nome, lung, crc):
    nomi = {n.lower(): n for n in z.namelist()}
    if nome.lower() not in nomi:
        _sys.exit("ERRORE: manca %s in %s" % (nome, ZIP))
    d = z.read(nomi[nome.lower()])
    if len(d) != lung:
        _sys.exit("ERRORE: %s e' lungo %d byte, attesi %d" % (nome, len(d), lung))
    if (zlib.crc32(d) & 0xffffffff) != crc:
        _sys.exit("ERRORE: %s ha CRC %08x, atteso %08x (set sbagliato?)"
                  % (nome, zlib.crc32(d) & 0xffffffff, crc))
    return d


def costruisci():
    if not _os.path.isfile(ZIP):
        _sys.exit("ERRORE: manca %s (metti sbrkout.zip nella cartella ROMS)" % ZIP)
    with zipfile.ZipFile(ZIP) as z:
        rom = bytearray([0xFF] * 0x4000)
        for nome, ind, lung, crc in CPU:
            rom[ind:ind + lung] = leggi(z, nome, lung, crc)
        char = bytearray(0x400)
        for nome, off, lung, crc in CHAR:
            char[off:off + lung] = leggi(z, nome, lung, crc)
        leggi(z, BALL[0], BALL[1], BALL[2])
    # controllo: il bus e' a 14 bit, quindi i vettori $FFFA-$FFFF del 6502 si
    # leggono a $3FFA-$3FFF, dentro la ROM
    rst = rom[0x3FFC] | rom[0x3FFD] << 8
    nmi = rom[0x3FFA] | rom[0x3FFB] << 8
    irq = rom[0x3FFE] | rom[0x3FFF] << 8
    print("  reset $%04X  nmi $%04X  irq $%04X" % (rst, nmi, irq))
    for v in (rst, nmi, irq):
        if not (0x2800 <= (v & 0x3FFF) <= 0x3FFF):
            _sys.exit("ERRORE: vettore $%04X fuori dalla ROM" % v)
    return {"sbrkout_rom_cpu.h": ("sbrkout_rom_cpu", bytes(rom)),
            "sbrkout_gfx_char.h": ("sbrkout_gfx_char", bytes(char))}


def scrivi_header(percorso, nome_var, data):
    with open(percorso, "w", newline="\n") as f:
        f.write("// Generato da romconv_sbrkout.py (CABINATONE) da ROMS/sbrkout.zip\n")
        f.write("// %s  size=%d bytes\n" % (_os.path.basename(percorso), len(data)))
        f.write("#include <stdint.h>\n\n")
        f.write("const uint8_t %s[%d] PROGMEM = {\n" % (nome_var, len(data)))
        for i in range(0, len(data), 16):
            f.write("  " + ", ".join("0x%02X" % b for b in data[i:i + 16]) + ",\n")
        f.write("};\n")


# header -> byte (righe "0x12, 0x34, ..."): si confrontano i VALORI, non il
# testo (gli header dello SPINNERINO sono a CRLF e hanno un altro commento)
def leggi_header(percorso):
    testo = open(percorso, "r").read()
    corpo = testo[testo.index("{") + 1:testo.rindex("}")]
    return bytes(int(h, 16) for h in re.findall(r"0x([0-9A-Fa-f]{2})", corpo))


def confronta(f, cartella):
    diversi = 0
    for nome, (_, d) in f.items():
        p = _os.path.join(cartella, nome)
        if not _os.path.isfile(p):
            print("  MANCA    %s" % p)
            diversi += 1
            continue
        v = leggi_header(p)
        esito = "IDENTICO" if v == d else "DIVERSO"
        if v != d:
            diversi += 1
        print("  %-8s %-20s %6d byte" % (esito, nome, len(d)))
    print("verifica: %d file su %d identici" % (len(f) - diversi, len(f)))
    _sys.exit(1 if diversi else 0)


def main():
    f = costruisci()
    if "--verifica" in _sys.argv:
        confronta(f, OUT)
    if "--contro-header" in _sys.argv:
        i = _sys.argv.index("--contro-header")
        if i + 1 >= len(_sys.argv):
            _sys.exit("uso: --contro-header <cartella con sbrkout_rom_cpu.h>")
        confronta(f, _sys.argv[i + 1])
    _os.makedirs(OUT, exist_ok=True)
    for nome, (var, d) in f.items():
        scrivi_header(_os.path.join(OUT, nome), var, d)
        print("  %-20s %6d byte" % (nome, len(d)))
    print("scritti %d header in %s" % (len(f), OUT))


if __name__ == "__main__":
    main()

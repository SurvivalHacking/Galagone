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
# romconv_tempest.py — TEMPEST (Atari 1981) per CABINATONE, dati su microSD.
#
# Trascritto da `CONVERTITORI/romconv_tempest.py` di SPINNERINO PLUS, dove il
# gioco gira sul device (08/10): stessi file, stessi CRC, stessa disposizione.
# Cambia solo l'USCITA: la' due header in flash, qui due .bin sulla SD
# (richiesta dell'utente: «TEMPEST su SD»).
#
# Set MAME **tempest3** (driver `src/mame/atari/tempest.cpp`, riga
# `GAME( 1980, tempest3, tempest, tempest, tempest, tempest_state, empty_init,
# ROT270, "Atari", "Tempest (rev 3)", ...)`): dieci ROM di programma da 2 KB.
# I CRC sono quelli di `ROM_START( tempest3 )`, controllati file per file
# ([[feedback_set_rom_sbagliato_e_alias]]). Lo zip NON contiene le PROM (AVG
# 136002-125, Math Box 126..132): il porting non le usa (AVG e Math Box sono
# emulati per funzioni, come il MAME storico e atari/mathbox.cpp).
#
# Ingresso : ROMS/tempest.zip
# Uscita   : DA COPIARE SU SD/tempest/
#   cpu.bin      20480 byte = $9000-$DFFF (il gioco mappa anche $F800-$FFFF su
#                $D800, il ROM_RELOAD di MAME; $F000-$F7FF in tempest3 e' VUOTO)
#   vector.bin    4096 byte = $3000-$3FFF (136002-123 + 136002-124)
#
# USO:  python romconv_tempest.py
#       python romconv_tempest.py --verifica
#             (non scrive: confronta byte per byte coi .bin gia' presenti)
#       python romconv_tempest.py --contro-header <cartella>
#             (non scrive: confronta coi due header del porting che gira,
#              tempest_rom_cpu.h e tempest_vector_rom.h, nella cartella data)
# ----------------------------------------------------------------------------
import zipfile, zlib, re

ZIP = _os.path.join("ROMS", "tempest.zip")
OUT = _os.path.join("DA COPIARE SU SD", "tempest")

# (file nello zip, indirizzo, CRC di MAME ROM_START(tempest3))
CPU = [
    ("136002.113", 0x9000, 0x65d61fe7),
    ("136002.114", 0x9800, 0x11077375),
    ("136002.115", 0xA000, 0xf3e2827a),
    ("136002.316", 0xA800, 0xaeb0f7e9),
    ("136002.217", 0xB000, 0xef2eb645),
    ("136002.118", 0xB800, 0xbeb352ab),
    ("136002.119", 0xC000, 0xa4de050f),
    ("136002.120", 0xC800, 0x35619648),
    ("136002.121", 0xD000, 0x73d38e47),
    ("136002.222", 0xD800, 0x707bd5c3),
]
VEC = [
    ("136002.123", 0x000, 0x29f7e937),     # "May be labeled 136002-111, same data"
    ("136002.124", 0x800, 0xc16ec351),     # "May be labeled 136002-112, same data"
]
# nomi alternativi con cui gli stessi file compaiono negli zip MAME recenti
ALIAS = {"136002.113": ["136002-113.d1"], "136002.114": ["136002-114.e1"],
         "136002.115": ["136002-115.f1"], "136002.316": ["136002-316.h1"],
         "136002.217": ["136002-217.j1"], "136002.118": ["136002-118.k1"],
         "136002.119": ["136002-119.lm1"], "136002.120": ["136002-120.mn1"],
         "136002.121": ["136002-121.p1"], "136002.222": ["136002-222.r1"],
         "136002.123": ["136002-123.np3", "136002.111", "136002-111.np3"],
         "136002.124": ["136002-124.r3", "136002.112", "136002-112.r3"]}


def leggi(z, nome, crc):
    nomi = {n.lower(): n for n in z.namelist()}
    for cand in [nome] + ALIAS.get(nome, []):
        if cand.lower() in nomi:
            d = z.read(nomi[cand.lower()])
            if len(d) != 0x800:
                _sys.exit("ERRORE: %s e' lungo %d byte, attesi 2048" % (cand, len(d)))
            if (zlib.crc32(d) & 0xffffffff) != crc:
                _sys.exit("ERRORE: %s ha CRC %08x, atteso %08x (set sbagliato?)"
                          % (cand, zlib.crc32(d) & 0xffffffff, crc))
            return d
    _sys.exit("ERRORE: manca %s in %s" % (nome, ZIP))


def costruisci():
    if not _os.path.isfile(ZIP):
        _sys.exit("ERRORE: manca %s (metti tempest.zip nella cartella ROMS)" % ZIP)
    with zipfile.ZipFile(ZIP) as z:
        cpu = bytearray(0x5000)
        for nome, ind, crc in CPU:
            off = ind - 0x9000
            cpu[off:off + 0x800] = leggi(z, nome, crc)
        vec = bytearray(0x1000)
        for nome, off, crc in VEC:
            vec[off:off + 0x800] = leggi(z, nome, crc)
    # controllo: vettori del 6502 letti da $F800 = $D800 (ROM_RELOAD)
    rst = cpu[0x4FFC] | cpu[0x4FFD] << 8
    irq = cpu[0x4FFE] | cpu[0x4FFF] << 8
    print("  reset $%04X  irq $%04X  (attesi $D93F e $D704)" % (rst, irq))
    if (rst, irq) != (0xD93F, 0xD704):
        _sys.exit("ERRORE: vettori inattesi")
    return {"cpu.bin": bytes(cpu), "vector.bin": bytes(vec)}


# header del porting SPINNERINO -> byte (righe "0x12, 0x34, ...")
def leggi_header(percorso):
    testo = open(percorso, "r").read()
    corpo = testo[testo.index("{") + 1:testo.rindex("}")]
    return bytes(int(h, 16) for h in re.findall(r"0x([0-9A-Fa-f]{2})", corpo))


def confronta(f, dove):
    diversi = 0
    for nome, d in f.items():
        p = dove[nome]
        if not _os.path.isfile(p):
            print("  MANCA    %s" % p)
            diversi += 1
            continue
        v = leggi_header(p) if p.endswith(".h") else open(p, "rb").read()
        esito = "IDENTICO" if v == d else "DIVERSO"
        if v != d:
            diversi += 1
        print("  %-8s %-11s %6d byte  <- %s" % (esito, nome, len(d), _os.path.basename(p)))
    print("verifica: %d file su %d identici" % (len(f) - diversi, len(f)))
    _sys.exit(1 if diversi else 0)


def main():
    f = costruisci()
    if "--verifica" in _sys.argv:
        confronta(f, {n: _os.path.join(OUT, n) for n in f})
    if "--contro-header" in _sys.argv:
        i = _sys.argv.index("--contro-header")
        if i + 1 >= len(_sys.argv):
            _sys.exit("uso: --contro-header <cartella con tempest_rom_cpu.h>")
        cart = _sys.argv[i + 1]
        confronta(f, {"cpu.bin": _os.path.join(cart, "tempest_rom_cpu.h"),
                      "vector.bin": _os.path.join(cart, "tempest_vector_rom.h")})
    _os.makedirs(OUT, exist_ok=True)
    tot = 0
    for nome, d in f.items():
        open(_os.path.join(OUT, nome), "wb").write(d)
        tot += len(d)
        print("  %-11s %6d byte" % (nome, len(d)))
    print("scritti %d file, %d byte, in %s" % (len(f), tot, OUT))


if __name__ == "__main__":
    main()

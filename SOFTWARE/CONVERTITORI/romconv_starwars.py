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
# romconv_starwars.py — STAR WARS (Atari 1983) per CABINATONE, dati su microSD.
#
# Set MAME **starwars** (driver `src/mame/atari/starwars.cpp`, riga
# `GAME( 1983, starwars, 0, starwars, starwars, starwars_state, init_starwars,
# ROT0, "Atari", "Star Wars (Atari, set 1)", 0 ) // newest`). I CRC qui sotto
# sono quelli di `ROM_START( starwars )`, controllati file per file
# ([[feedback_set_rom_sbagliato_e_alias]]): si cerca per CRC, non per nome.
#
# ⚠️ Le quattro PROM della Math Box nello zip hanno CRC DIVERSI da MAME
# (01061762/2E619B70/6CFA3544/03F6ACB2 contro 810E040E/AE69881C/ECF22628/
# 83FEBFDE): sono dump vecchi con il NIBBLE ALTO sporco. Il nibble BASSO, cioe'
# l'unico che il circuito usa (`starwars_mproc_init` fa `& 0x000f` su ogni
# PROM), ha esattamente i CRC di MAME: si accettano le due forme e si scrive
# sempre il solo nibble basso.
#
# Ingresso : ROMS/starwars.zip
# Uscita   : DA COPIARE SU SD/starwars/
#   main.bin     49152  regione "maincpu" da $6000 a $11FFF di MAME:
#                         0x0000-0x1FFF = $6000-$7FFF banco 0 (136021.214 prima meta')
#                         0x2000-0x9FFF = $8000-$FFFF fisso (102, 203, 104, 206)
#                         0xA000-0xBFFF = banco 1 ($10000, 136021.214 seconda meta')
#   vector.bin    4096  136021-105.1l, la ROM vettoriale ($3000-$3FFF)
#   sound.bin    16384  136021-107 ($4000 e $C000) + 136021-208 ($6000 e $E000)
#   avgprom.bin    256  136021-109.4b, la PROM della macchina a stati dell'AVG
#   mathprom.bin  4096  136021-110/111/112/113 (PROM 0..3), solo nibble basso
#
# USO:  python romconv_starwars.py
#       python romconv_starwars.py --verifica   (non scrive: confronta byte per byte)
# ----------------------------------------------------------------------------
import zipfile, zlib

ZIP = "ROMS/starwars.zip"
OUT = "DA COPIARE SU SD/starwars"

# nome MAME: (CRC32 accettati, dimensione) — da ROM_START( starwars )
ATTESI = {
    "136021.214.1f":  ((0x04F1876E,), 0x4000),
    "136021.102.1hj": ((0xF725E344,), 0x2000),
    "136021.203.1jk": ((0xF6DA0A00,), 0x2000),
    "136021.104.1kl": ((0x7E406703,), 0x2000),
    "136021.206.1m":  ((0xC7E51237,), 0x2000),
    "136021-105.1l":  ((0x538E7D2F,), 0x1000),     # ROM vettoriale
    "136021-107.1jk": ((0xDBF3AEA2,), 0x2000),     # suono 0
    "136021-208.1h":  ((0xE38070A8,), 0x2000),     # suono 1
    "136021-109.4b":  ((0x82FC3EB2,), 0x0100),     # PROM dell'AVG
    # PROM della Math Box: CRC di MAME (nibble pulito) oppure del dump vecchio
    "136021-110.7h":  ((0x810E040E, 0x01061762), 0x0400),
    "136021-111.7j":  ((0xAE69881C, 0x2E619B70), 0x0400),
    "136021-112.7k":  ((0xECF22628, 0x6CFA3544), 0x0400),
    "136021-113.7l":  ((0x83FEBFDE, 0x03F6ACB2), 0x0400),
}
# CRC del solo nibble basso, uguale per le due forme (= i CRC di MAME)
NIBBLE_MAME = {"136021-110.7h": 0x810E040E, "136021-111.7j": 0xAE69881C,
               "136021-112.7k": 0xECF22628, "136021-113.7l": 0x83FEBFDE}


def leggi_zip():
    z = zipfile.ZipFile(ZIP)
    per_crc = {}
    for n in z.namelist():
        d = z.read(n)
        per_crc[zlib.crc32(d) & 0xFFFFFFFF] = d
    roms = {}
    for nome, (crcs, size) in ATTESI.items():
        d = None
        for c in crcs:
            if c in per_crc:
                d = per_crc[c]
                break
        if d is None:
            _sys.exit("manca %s (CRC %s) in %s: set sbagliato?"
                      % (nome, "/".join("%08X" % c for c in crcs), ZIP))
        if len(d) != size:
            _sys.exit("%s: dimensione %d invece di %d" % (nome, len(d), size))
        roms[nome] = d
    for nome, crc in NIBBLE_MAME.items():
        basso = bytes(b & 0x0F for b in roms[nome])
        if (zlib.crc32(basso) & 0xFFFFFFFF) != crc:
            _sys.exit("%s: il nibble basso non ha il CRC di MAME %08X" % (nome, crc))
        roms[nome] = basso
    return roms


def costruisci():
    r = leggi_zip()
    f = {}
    # ROM_LOAD( "136021.214.1f", 0x6000, 0x2000 ) + ROM_CONTINUE( 0x10000, 0x2000 )
    main = bytearray(0xC000)
    p214 = r["136021.214.1f"]
    main[0x0000:0x2000] = p214[0x0000:0x2000]          # $6000 (banco 0)
    main[0xA000:0xC000] = p214[0x2000:0x4000]          # $10000 (banco 1)
    for nome, ind in (("136021.102.1hj", 0x8000), ("136021.203.1jk", 0xA000),
                      ("136021.104.1kl", 0xC000), ("136021.206.1m", 0xE000)):
        o = ind - 0x6000
        main[o:o + 0x2000] = r[nome]
    f["main.bin"] = bytes(main)
    f["vector.bin"] = r["136021-105.1l"]
    # $4000-$5FFF = 107, $6000-$7FFF = 208 (e i ROM_RELOAD a $C000 / $E000)
    f["sound.bin"] = r["136021-107.1jk"] + r["136021-208.1h"]
    f["avgprom.bin"] = r["136021-109.4b"]
    # regione "user2": PROM 0 a 0x000, 1 a 0x400, 2 a 0x800, 3 a 0xC00
    f["mathprom.bin"] = (r["136021-110.7h"] + r["136021-111.7j"] +
                         r["136021-112.7k"] + r["136021-113.7l"])
    return f


def main():
    verifica = "--verifica" in _sys.argv
    f = costruisci()
    if verifica:
        diversi = 0
        for nome, d in f.items():
            p = _os.path.join(OUT, nome)
            if not _os.path.isfile(p):
                print("  MANCA   %s" % p)
                diversi += 1
                continue
            v = open(p, "rb").read()
            esito = "IDENTICO" if v == d else "DIVERSO"
            if v != d:
                diversi += 1
            print("  %-8s %-14s %6d byte" % (esito, nome, len(d)))
        print("verifica: %d file su %d identici" % (len(f) - diversi, len(f)))
        _sys.exit(1 if diversi else 0)
    _os.makedirs(OUT, exist_ok=True)
    tot = 0
    for nome, d in f.items():
        open(_os.path.join(OUT, nome), "wb").write(d)
        tot += len(d)
        print("  %-14s %6d byte" % (nome, len(d)))
    print("scritti %d file, %d byte, in %s" % (len(f), tot, OUT))


if __name__ == "__main__":
    main()

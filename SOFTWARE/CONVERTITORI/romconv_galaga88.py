#!/usr/bin/env python3
import os as _os, sys as _sys
def _project_root():
    d = _os.path.dirname(_os.path.abspath(__file__))
    # lo script puo' stare in radice o in "ROM CONVERTER PY": si lavora sempre
    # dalla RADICE del progetto (quella con GALAGONE.ino) ([[feedback_python_converters]]).
    for cand in (d, _os.path.dirname(d)):
        if _os.path.isfile(_os.path.join(cand, "GALAGONE.ino")):
            return cand
    return d
_os.chdir(_project_root())
# ----------------------------------------------------------------------------
# romconv_galaga88.py — GALAGA '88 (Namco 1987, Namco System 1) per GALAGONE,
# dati su microSD.
#
# Set MAME **galaga88** (driver `src/mame/namco/namcos1.cpp`:
# `GAME( 1987, galaga88, 0, ns1, galaga88, namcos1_state, init_galaga88,
# ROT270, "Namco", "Galaga '88", ...)`). Gli SHA1 qui sotto sono quelli di
# `ROM_START( galaga88 )`. ⚠️ Nei dump vecchi p6/p7 si chiamano g8x_p6.bin /
# g8x_p7.bin invece di g82_p6.bin / g82_p7.bin: si cercano PER SHA1, non per nome.
#
# Ingresso : ROMS/galaga88.zip (o il percorso passato come argomento)
# Uscita   : DA COPIARE SU SD/galaga88/
#   prg.bin   524288  regione "mainrom" compattata: 8 chip da 64 KB (ROM_LOAD_512
#                     li ripete 8 volte in 512 KB: basta una copia). Chip 0 = p0,
#                     1 = p1, 2-4 VUOTI (zeri), 5 = p5, 6 = p6, 7 = p7.
#                     driver_init() scambia le due meta' da 64 KB di PRG7 dove il
#                     bit 16 e' a 0: con la ROM ripetuta e' l'identita'.
#   snd.bin   131072  regione "audiocpu": s0 + s1
#   mcu.bin     4096  ROM interna del 63701 (cus64-64a1.mcu)
#   voice.bin 393216  v0..v5 da 64 KB (ROM_LOAD_HS li ripete a +0x10000: una copia)
#   chr.bin   524288  chr-0..3: 8192 caratteri 8x8 a 8 bit, un byte per pixel
#                     (gfx_8x8x8_raw); la meta' alta della regione e' vuota
#   mask.bin  131072  chr-8: una maschera a 1 bit per carattere, 8 byte, bit 0x80 = x 0
#   obj.bin   786432  obj-0..5: 1536 sprite 32x32 a 4 bit, COME NELLE ROM
#                     (spritelayout: 4 quadranti 16x16, +128 a destra, +256 sotto,
#                     8 byte per riga, nibble ALTO = pixel pari)
#
# USO:  python romconv_galaga88.py [zip]
#       python romconv_galaga88.py --verifica   rigenera in memoria e confronta coi
#                                                file gia' in DA COPIARE SU SD
# ----------------------------------------------------------------------------
import hashlib, zipfile

OUT = _os.path.join("DA COPIARE SU SD", "galaga88")

ROMS = {   # sha1 -> nome MAME
    "d7b026f6a617bb444e3bce80cec2cbb4772cb533": "g81_s0.bin",
    "a0d6f6ad4a68c9e10f2662e940ffaee691cafcac": "g81_s1.bin",
    "17cc03c6ff138cf947dafe05dc0759ff968a399e": "g81_p0.bin",
    "1087c0d9a53f3a4d238f19d479856b502bde7b77": "g81_p1.bin",
    "40d8dadc0a36b4c1886778cfc8d380a34aea2505": "g81_p5.bin",
    "86109087b10c4fbcc940df6a84f7546de56303d2": "g82_p6.bin",
    "cb810e7ba05bd8e873559e529e25a99adbf6307d": "g82_p7.bin",
    "7a38c0cc2553c627f4ec507fb6e807cf7d537c02": "cus64-64a1.mcu",
    "7048fd5b6ed5f4ddf6788958c30604418a6613ff": "g81_v0.bin",
    "6f3c82dc83290426068acef0b8fabba452421e8f": "g81_v1.bin",
    "353c06e0e7c8dd9d609f8b341663bbf0ca60f6b5": "g81_v2.bin",
    "560090a335dfd345a6ae0eef8f1fd4d8098881f3": "g81_v3.bin",
    "8d25292eec9953516fc5d25a94e30acc8159b360": "g81_v4.bin",
    "26590b77a0c386dc076a8f8eccf6244c7e5a1e10": "g81_v5.bin",
    "4cae42bbfa434c7dce63fdceaa569fcb28768420": "g8_chr-8.bin",
    "28f6284acbf1fc263c2d38ae464ee77f367b0af5": "g8_chr-0.bin",
    "0db9f37cf6e06013b402df23e615b0ab0d32b9ee": "g8_chr-1.bin",
    "e52723647a8fe6db0b9c5e11c02486b20a549506": "g8_chr-2.bin",
    "3d098b8219de4a7729ec95547eebff17c9b505b9": "g8_chr-3.bin",
    "476f9e1b636b257e517fc789508dac923d05ef67": "g8_obj-0.bin",
    "84a68c27aaae27c0540f68f9c7d490a416c8f027": "g8_obj-1.bin",
    "9c5f39bcfe28abe1faa67bbe829a61fbcec98ec8": "g8_obj-2.bin",
    "5404aed795536ce6b37b8292d6a4446222bb50bf": "g8_obj-3.bin",
    "61d7306325103c6a03def619c21877faadf12699": "g8_obj-4.bin",
    "e55dc9bd532b6bd821b7bf6994c35175600c317c": "g8_obj-5.bin",
}


def carica(zpath):
    z = zipfile.ZipFile(zpath)
    trovati = {}
    for n in z.namelist():
        d = z.read(n)
        h = hashlib.sha1(d).hexdigest()
        if h in ROMS:
            trovati[ROMS[h]] = d
    manca = [v for v in ROMS.values() if v not in trovati]
    if manca:
        _sys.exit("ERRORE: in %s mancano (per SHA1) %s" % (zpath, ", ".join(manca)))
    return trovati


def genera(r):
    out = {}
    vuoto = bytes(0x10000)
    out["prg.bin"] = (r["g81_p0.bin"] + r["g81_p1.bin"] + vuoto + vuoto + vuoto +
                      r["g81_p5.bin"] + r["g82_p6.bin"] + r["g82_p7.bin"])
    out["snd.bin"] = r["g81_s0.bin"] + r["g81_s1.bin"]
    out["mcu.bin"] = r["cus64-64a1.mcu"]
    out["voice.bin"] = b"".join(r["g81_v%d.bin" % k] for k in range(6))
    out["chr.bin"] = b"".join(r["g8_chr-%d.bin" % k] for k in range(4))
    out["mask.bin"] = r["g8_chr-8.bin"]
    out["obj.bin"] = b"".join(r["g8_obj-%d.bin" % k] for k in range(6))
    attese = {"prg.bin": 0x80000, "snd.bin": 0x20000, "mcu.bin": 0x1000,
              "voice.bin": 0x60000, "chr.bin": 0x80000, "mask.bin": 0x20000,
              "obj.bin": 0xC0000}
    for k, n in attese.items():
        if len(out[k]) != n:
            _sys.exit("ERRORE: %s e' %d byte invece di %d" % (k, len(out[k]), n))
    return out


def main():
    args = [a for a in _sys.argv[1:] if not a.startswith("--")]
    verifica = "--verifica" in _sys.argv
    zpath = args[0] if args else _os.path.join("ROMS", "galaga88.zip")
    if not _os.path.isfile(zpath):
        _sys.exit("ERRORE: non trovo %s (metti galaga88.zip in ROMS/ o passalo come argomento)" % zpath)
    out = genera(carica(zpath))
    if verifica:
        diversi = 0
        for k, d in out.items():
            p = _os.path.join(OUT, k)
            ok = _os.path.isfile(p) and open(p, "rb").read() == d
            print("%-10s %s" % (k, "IDENTICO" if ok else "DIVERSO/MANCANTE"))
            diversi += (not ok)
        _sys.exit(1 if diversi else 0)
    _os.makedirs(OUT, exist_ok=True)
    for k, d in out.items():
        with open(_os.path.join(OUT, k), "wb") as f:
            f.write(d)
        print("%-10s %7d byte" % (k, len(d)))
    print("Fatto: copia la cartella galaga88 nella radice della microSD.")


if __name__ == "__main__":
    main()

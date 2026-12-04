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
# romconv_gigas2.py -- GIGAS MARK II (Sega / Nihon System, 1986) -> microSD
#
# Set ROM: **gigasm2b**, il bootleg (il parent `gigasm2` e' cifrato MC-8123).
#
# ⭐⭐ E' LO STESSO IDENTICO HARDWARE DI GIGAS: in MAME i due set condividono
# `machine_config gigas` e `init_gigasb`, e le SEI PROM della tavolozza sono
# perfino gli STESSI FILE (stessi CRC). Percio' `gigas.cpp` fa girare tutti e
# due senza una riga di differenza: cambia solo la cartella sulla SD
# ([[feedback_costante_del_primo_caso]]: esporre il secondo caso non ha
# richiesto di riscrivere niente perche' il primo era gia' scritto con i valori
# presi dalla fonte e non dal gioco).
#
# ⛔ L'UNICA differenza vera sta QUI, nel montaggio della ROM principale:
#     GIGAS      g-7 (32K) + g-8 (64K)     -> due ROM_LOAD con ROM_CONTINUE
#     GIGAS 2    8.rom + 7.rom + 9.rom     -> TRE ROM da 32K, ognuna spezzata
#                (32K ciascuna)               in due meta' da 16K
#   ROM_START( gigasm2b ):
#     ROM_LOAD( "8.rom", 0x0c000, 0x4000 )  ROM_CONTINUE( 0x00000, 0x4000 )
#     ROM_LOAD( "7.rom", 0x10000, 0x4000 )  ROM_CONTINUE( 0x04000, 0x4000 )
#     ROM_LOAD( "9.rom", 0x14000, 0x4000 )  ROM_CONTINUE( 0x08000, 0x4000 )
#   ⭐ Da notare l'ordine: **8, 7, 9** -- non 7, 8, 9. Prenderlo "per numero"
#   e' esattamente il tipo di svista che produce un header «quasi giusto»
#   ([[feedback_set_rom_sbagliato_e_alias]]).
#
# ⚠️ E anche negli sprite l'ordine della regione non e' quello dei nomi:
#     1.rom @0x0000, **3.rom** @0x4000, **2.rom** @0x8000
#   come su GIGAS (g-1, g-3, g-2). I piani si scelgono con i RGN_FRAC del
#   `gfx_layout`, non col nome del file: vedi il commento in `gigas.cpp`.
#
# Tutto il resto -- tempi, tavolozza, geometria, ordine dei piani -- sta in
# `romconv_gigas.py` e in `gigas.cpp`, dove e' spiegato con la riga del driver
# accanto. Qui non si ripete: si ripeterebbe per divergere.
#
# USO
#   python romconv_gigas2.py                scrive DA COPIARE SU SD\gigas2\
#   python romconv_gigas2.py --verifica     non scrive: confronta con la SD
#   python romconv_gigas2.py --contro-sorgente "<...>\SPINNERINO\machines\gigas2"
# ============================================================================
import sys
import zipfile
import binascii
import re

OUT_DIR = _os.path.join("DA COPIARE SU SD", "gigas2")

# ROM_START( gigasm2b ) -- nome nella zip, dimensione, CRC32.
ROMS = {
    "8.rom": (0x8000, 0xC00A4A6C),
    "7.rom": (0x8000, 0x92BD9045),
    "9.rom": (0x8000, 0xA3EF809C),
    "4.rom": (0x4000, 0x20B3405F),
    "5.rom": (0x4000, 0xD04ECFA8),
    "6.rom": (0x4000, 0x33776801),
    "1.rom": (0x4000, 0xF64CBD1E),
    "2.rom": (0x4000, 0xA6AD9CE2),
    "3.rom": (0x4000, 0xC228DF19),
    "1.pr":  (0x100,  0xA784E71F),
    "2.pr":  (0x100,  0x5796CC4A),
    "3.pr":  (0x100,  0x28B5EE4C),
    "4.pr":  (0x100,  0xFE201A4E),
    "5.pr":  (0x100,  0x4EDFF5BD),
    "6.pr":  (0x100,  0x376DF30C),
}


def leggi(zf, nome):
    """Come in romconv_gigas.py: si accetta il nome corto o con suffisso, e a
    decidere sono DIMENSIONE e CRC32. Un file che c'e' ma e' di un altro set e'
    il difetto che poi si presenta come «header quasi giusto»."""
    atteso_len, atteso_crc = ROMS[nome]
    cand = None
    for n in zf.namelist():
        base = _os.path.basename(n)
        if base == nome or base.startswith(nome + "."):
            cand = n
            break
    if cand is None:
        raise SystemExit("ERRORE: manca '%s' nella zip." % nome)
    dati = zf.read(cand)
    if len(dati) != atteso_len:
        raise SystemExit("ERRORE: '%s' e' %d byte, ne servono %d."
                         % (cand, len(dati), atteso_len))
    crc = binascii.crc32(dati) & 0xFFFFFFFF
    if crc != atteso_crc:
        raise SystemExit("ERRORE: '%s' ha CRC %08X, atteso %08X (set sbagliato?)"
                         % (cand, crc, atteso_crc))
    return dati


def build_code(r8, r7, r9):
    """Regione "maincpu", 0x18000 byte. Ogni ROM da 32K si spezza: la PRIMA
    meta' va nella zona degli OPCODE (0x0C000 in su), la SECONDA in quella dei
    DATI (0x00000 in su). E' la doppia mappa di `init_gigasb`, identica a
    GIGAS: solo che qui i pezzi sono tre invece di due."""
    rom = bytearray(0x18000)
    rom[0x0C000:0x10000] = r8[0x0000:0x4000]
    rom[0x00000:0x04000] = r8[0x4000:0x8000]
    rom[0x10000:0x14000] = r7[0x0000:0x4000]
    rom[0x04000:0x08000] = r7[0x4000:0x8000]
    rom[0x14000:0x18000] = r9[0x0000:0x4000]
    rom[0x08000:0x0C000] = r9[0x4000:0x8000]
    return bytes(rom)


def pal_componente(nibble):
    """palette_init_rgb_444_proms di src/emu/emupal.cpp, verbatim."""
    b0 = (nibble >> 0) & 1
    b1 = (nibble >> 1) & 1
    b2 = (nibble >> 2) & 1
    b3 = (nibble >> 3) & 1
    return 0x0E * b0 + 0x1F * b1 + 0x43 * b2 + 0x8F * b3


def build_palette(proms, byteswap):
    out = []
    for i in range(0x200):
        r = pal_componente(proms[i] & 0x0F)
        g = pal_componente(proms[i + 0x200] & 0x0F)
        b = pal_componente(proms[i + 0x400] & 0x0F)
        c = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)
        if byteswap:
            c = ((c >> 8) & 0xFF) | ((c & 0xFF) << 8)
        out.append(c)
    return out


def build(zip_path):
    zf = zipfile.ZipFile(zip_path)
    r = {nome: leggi(zf, nome) for nome in ROMS}
    print("  ROM verificate: %d su %d (dimensione + CRC32)" % (len(r), len(ROMS)))

    code = build_code(r["8.rom"], r["7.rom"], r["9.rom"])
    tiles = r["4.rom"] + r["5.rom"] + r["6.rom"]
    sprites = r["1.rom"] + r["3.rom"] + r["2.rom"]     # <- 1, 3, 2 come il driver
    proms = (r["1.pr"] + r["6.pr"] + r["5.pr"]
             + r["4.pr"] + r["2.pr"] + r["3.pr"])

    return {"code.bin":    code,
            "tiles.bin":   tiles,
            "sprites.bin": sprites,
            "proms.bin":   proms}


def valori_header(path):
    testo = open(path, "r", errors="replace").read()
    i = testo.find("{")
    if i < 0:
        raise SystemExit("ERRORE: '%s' non sembra un header di dati." % path)
    return [int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]+)", testo[i:])]


def contro_sorgente(zip_path, dir_sorgente):
    zf = zipfile.ZipFile(zip_path)
    r = {nome: leggi(zf, nome) for nome in ROMS}
    code = build_code(r["8.rom"], r["7.rom"], r["9.rom"])
    proms = (r["1.pr"] + r["6.pr"] + r["5.pr"]
             + r["4.pr"] + r["2.pr"] + r["3.pr"])
    attesi = [
        ("gigas2_rom_cpu.h",     list(code)),
        ("gigas2_gfx_tile_p0.h", list(r["4.rom"])),
        ("gigas2_gfx_tile_p1.h", list(r["5.rom"])),
        ("gigas2_gfx_tile_p2.h", list(r["6.rom"])),
        ("gigas2_gfx_spr_p0.h",  list(r["1.rom"])),
        ("gigas2_gfx_spr_p1.h",  list(r["2.rom"])),
        ("gigas2_gfx_spr_p2.h",  list(r["3.rom"])),
        ("gigas2_palette.h",     build_palette(proms, byteswap=True)),
    ]
    ok = diversi = mancanti = 0
    for nome, atteso in attesi:
        p = _os.path.join(dir_sorgente, nome)
        if not _os.path.isfile(p):
            print("  MANCA     %-22s" % nome)
            mancanti += 1
            continue
        letti = valori_header(p)
        if letti == atteso:
            print("  identico  %-22s %6d valori" % (nome, len(atteso)))
            ok += 1
        else:
            n = sum(1 for a, b in zip(letti, atteso) if a != b)
            n += abs(len(letti) - len(atteso))
            print("  DIVERSO   %-22s %d valori diversi (%d contro %d)"
                  % (nome, n, len(letti), len(atteso)))
            diversi += 1
    print("CONTRO IL PORTING CHE GIRA: %d identici, %d diversi, %d mancanti"
          % (ok, diversi, mancanti))
    return 0 if (diversi == 0 and mancanti == 0) else 1


def main():
    args = sys.argv[1:]
    verifica = "--verifica" in args
    dir_sorgente = None
    if "--contro-sorgente" in args:
        i = args.index("--contro-sorgente")
        if i + 1 >= len(args):
            raise SystemExit("ERRORE: --contro-sorgente vuole la cartella "
                             "machines/gigas2 del porting SPINNERINO.")
        dir_sorgente = args[i + 1]
        del args[i:i + 2]
    args = [a for a in args if not a.startswith("--")]
    zip_path = args[0] if args else _os.path.join("ROMS", "gigasm2b.zip")

    if not _os.path.isfile(zip_path):
        raise SystemExit("ERRORE: non trovo '%s'." % zip_path)

    print("GIGAS MARK II (Sega / Nihon System 1986) - set 'gigasm2b' (bootleg)")
    print("zip: %s" % zip_path)

    if dir_sorgente is not None:
        return contro_sorgente(zip_path, dir_sorgente)

    files = build(zip_path)

    if verifica:
        ok = diversi = mancanti = 0
        for nome, dati in files.items():
            p = _os.path.join(OUT_DIR, nome)
            if not _os.path.isfile(p):
                print("  MANCA     %-12s (%d byte da produrre)" % (nome, len(dati)))
                mancanti += 1
                continue
            vecchio = open(p, "rb").read()
            if vecchio == dati:
                print("  identico  %-12s %8d byte" % (nome, len(dati)))
                ok += 1
            else:
                n = sum(1 for a, b in zip(vecchio, dati) if a != b)
                print("  DIVERSO   %-12s %d byte diversi, lunghezze %d / %d"
                      % (nome, n + abs(len(vecchio) - len(dati)), len(vecchio), len(dati)))
                diversi += 1
        print("VERIFICA: %d identici, %d diversi, %d mancanti" % (ok, diversi, mancanti))
        return 0 if (diversi == 0 and mancanti == 0) else 1

    if not _os.path.isdir(OUT_DIR):
        _os.makedirs(OUT_DIR)
    tot = 0
    for nome, dati in files.items():
        with open(_os.path.join(OUT_DIR, nome), "wb") as f:
            f.write(dati)
        print("  scritto   %-12s %8d byte" % (nome, len(dati)))
        tot += len(dati)
    print("TOTALE: %d byte (%.1f KB) in %s" % (tot, tot / 1024.0, OUT_DIR))
    print("Copiare la cartella 'gigas2' nella radice della microSD.")
    return 0


if __name__ == "__main__":
    sys.exit(main())

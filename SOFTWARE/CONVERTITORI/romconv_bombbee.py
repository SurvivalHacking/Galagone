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
# romconv_bombbee.py -- BOMB BEE (Namco, 1979) -> microSD
#
# Set ROM: **bombbee**. Driver: src/mame/namco/warpwarp.cpp.
# E' il gioco piu' piccolo del progetto: 10 KB in tutto.
#
# ⭐ TUTTO VA SULLA SD: /sdcard/bombbee/*.bin. Sono dieci kilobyte e in flash ci
# starebbero comodamente — ma la regola di questa console e' che i dati dei
# giochi stanno sulla scheda, e un'eccezione «tanto e' piccolo» sarebbe la prima
# riga di un pacchetto che poi non si puo' piu' pubblicare senza ROM.
#
# ============================================================================
# ⛔⛔ LA ZIP DELL'UTENTE NON HA I NOMI DI MAME — e va bene lo stesso
# ============================================================================
# MAME oggi chiede DUE file da 4 KB:
#     ROM_LOAD( "tmm333.2k", 0x0000, 0x1000, CRC(a442f22b) )
#     ROM_LOAD( "tmm333.1k", 0x1000, 0x1000, CRC(81f805b3) )
# la zip qui ne ha UNO da 8 KB, `bombbee.1k` (un impacchettamento piu' vecchio).
# ⭐ Non si decide dal NOME: si controlla il CRC32 delle **due meta'**, e
# combaciano una per una con i due file di MAME. Cosi' «il file si chiama
# diverso» non diventa «il set e' sbagliato», e neppure il contrario
# ([[feedback_set_rom_sbagliato_e_alias]] · [[feedback_esistere_non_e_funzionare]]).
# Lo script accetta tutt'e due gli impacchettamenti.
#
# ============================================================================
# L'HARDWARE, LETTO ALLA FONTE
# ============================================================================
#   I8080(config, m_maincpu, MASTER_CLOCK/9);          // 18,432 MHz / 9 = 2,048
#   screen.set_raw(MASTER_CLOCK/3, 384, 0, 272, 264, 0, 224);   // 272x224 da y=0
#   PALETTE(config, m_palette, FUNC(warpwarp_palette), 2*256+1);
#   WARPWARP_SOUND(config, m_warpwarp_sound, MASTER_CLOCK);
#   GAME( 1979, bombbee, 0, bombbee, bombbee, ..., ROT90, "Namco", "Bomb Bee" )
#
# ⭐ **Niente PROM per i colori**: la tavolozza la genera una rete di resistori
# (`warpwarp_palette`), quindi non c'e' nessun file da convertire — la calcola
# `bombbee.cpp` all'avvio. Per questo qui escono solo DUE file.
# ⭐ E il quadro **parte dalla riga 0**, non dalla 16 come Gigas e Goindol: la
# `set_raw` lo dice, e copiarlo dal gioco accanto avrebbe tagliato 16 righe.
#
# USO
#   python romconv_bombbee.py                scrive DA COPIARE SU SD\bombbee\
#   python romconv_bombbee.py --verifica     non scrive: confronta con la SD
#   python romconv_bombbee.py --contro-sorgente "<...>\SPINNERINO\machines\bombbee"
# ============================================================================
import sys
import zipfile
import binascii
import re

OUT_DIR = _os.path.join("DA COPIARE SU SD", "bombbee")

CRC_PROG_LO = 0xA442F22B      # tmm333.2k  (0x0000-0x0FFF)
CRC_PROG_HI = 0x81F805B3      # tmm333.1k  (0x1000-0x1FFF)
CRC_GFX     = 0x5F37D569      # tmm334.4c  (2 KB)


def cerca(zf, *nomi):
    for n in zf.namelist():
        base = _os.path.basename(n).lower()
        for cand in nomi:
            if base == cand or base.startswith(cand + "."):
                return zf.read(n)
    return None


def build(zip_path):
    zf = zipfile.ZipFile(zip_path)

    # --- il programma: o un file da 8 KB, o i due da 4 KB di MAME ---
    prog = cerca(zf, "bombbee.1k", "bombbee")
    if prog is not None and len(prog) == 0x2000:
        print("  programma: un file unico da 8 KB (impacchettamento vecchio)")
    else:
        lo = cerca(zf, "tmm333.2k")
        hi = cerca(zf, "tmm333.1k")
        if lo is None or hi is None:
            raise SystemExit("ERRORE: nella zip non trovo ne' un programma da 8 KB "
                             "ne' la coppia tmm333.2k + tmm333.1k.")
        if len(lo) != 0x1000 or len(hi) != 0x1000:
            raise SystemExit("ERRORE: tmm333.2k/1k non sono da 4 KB.")
        prog = lo + hi
        print("  programma: i due file da 4 KB di MAME")

    # ⭐ Il controllo che vale: il CRC delle DUE META', non il nome del file.
    c_lo = binascii.crc32(prog[:0x1000]) & 0xFFFFFFFF
    c_hi = binascii.crc32(prog[0x1000:]) & 0xFFFFFFFF
    if c_lo != CRC_PROG_LO or c_hi != CRC_PROG_HI:
        raise SystemExit("ERRORE: il programma non e' quello del set 'bombbee'.\n"
                         "        meta' bassa CRC %08X (attesa %08X)\n"
                         "        meta' alta  CRC %08X (attesa %08X)"
                         % (c_lo, CRC_PROG_LO, c_hi, CRC_PROG_HI))
    print("  CRC delle due meta' del programma: %08X + %08X, giusti" % (c_lo, c_hi))

    # --- la grafica dei caratteri (2 KB) ---
    gfx = cerca(zf, "bombbee.4c", "tmm334.4c")
    if gfx is None:
        raise SystemExit("ERRORE: manca la ROM grafica (bombbee.4c / tmm334.4c).")
    if len(gfx) != 0x800:
        raise SystemExit("ERRORE: la ROM grafica e' %d byte, ne servono 2048." % len(gfx))
    c_g = binascii.crc32(gfx) & 0xFFFFFFFF
    if c_g != CRC_GFX:
        raise SystemExit("ERRORE: la ROM grafica ha CRC %08X, atteso %08X." % (c_g, CRC_GFX))
    print("  CRC della grafica: %08X, giusto" % c_g)

    return {"prog.bin": bytes(prog), "gfx.bin": bytes(gfx)}


def valori_header(path):
    testo = open(path, "r", errors="replace").read()
    i = testo.find("{")
    if i < 0:
        raise SystemExit("ERRORE: '%s' non sembra un header di dati." % path)
    return [int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]+)", testo[i:])]


def contro_sorgente(zip_path, dir_sorgente):
    files = build(zip_path)
    attesi = [("bombbee_rom.h", list(files["prog.bin"])),
              ("bombbee_gfx.h", list(files["gfx.bin"]))]
    ok = diversi = mancanti = 0
    for nome, atteso in attesi:
        p = _os.path.join(dir_sorgente, nome)
        if not _os.path.isfile(p):
            print("  MANCA     %-20s" % nome)
            mancanti += 1
            continue
        letti = valori_header(p)
        if letti == atteso:
            print("  identico  %-20s %6d valori" % (nome, len(atteso)))
            ok += 1
        else:
            n = sum(1 for a, b in zip(letti, atteso) if a != b)
            n += abs(len(letti) - len(atteso))
            print("  DIVERSO   %-20s %d valori diversi (%d contro %d)"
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
                             "machines/bombbee del porting SPINNERINO.")
        dir_sorgente = args[i + 1]
        del args[i:i + 2]
    args = [a for a in args if not a.startswith("--")]
    zip_path = args[0] if args else _os.path.join("ROMS", "bombbee.zip")

    if not _os.path.isfile(zip_path):
        raise SystemExit("ERRORE: non trovo '%s'." % zip_path)

    print("BOMB BEE (Namco 1979) - set 'bombbee'")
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
    print("Copiare la cartella 'bombbee' nella radice della microSD.")
    return 0


if __name__ == "__main__":
    sys.exit(main())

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
# romconv_pang.py -- PANG (Mitchell, 1989) -> microSD
#
# Set ROM: **pang** (World). Driver: src/mame/capcom/mitchell.cpp.
# 9 file su 9 verificati uno per uno (dimensione + CRC32) contro ROM_START.
#
# ⭐ TUTTO VA SULLA SD: /sdcard/pang/*.bin, **1,19 MB** — il piu' grosso dei
# cinque giochi a manopola, e l'unico che in flash non ci starebbe comodo.
#
# ============================================================================
# ⛔⛔⛔ IL PROGRAMMA E' CIFRATO: KABUKI
# ============================================================================
# Lo Z80 di Pang e' un **KABUKI**, cioe' un Z80 con la decodifica dentro il
# chip: gli OPCODE e i DATI si leggono in modo DIVERSO dalla stessa ROM. MAME
# non emula il chip, lo **decifra all'avvio** (`mitchell_decode` in
# `src/mame/capcom/kabuki.cpp`) e presenta al core due spazi separati
# (`AS_OPCODES` e `AS_PROGRAM`).
#
# Qui la decifratura si fa **una volta sola, sul PC**, e sulla SD finiscono
# quattro file gia' pronti: `op_fixed` / `data_fixed` per i primi 32 KB e
# `op_banks` / `data_banks` per gli otto banchi da 16 KB. Il firmware non deve
# decifrare niente.
#
# Le chiavi di Pang (da `kabuki.cpp`, `pang_decode`):
#     swap_key1 = 0x01234567   swap_key2 = 0x76543210
#     addr_key  = 0x6548       xor_key   = 0x24
# ⭐ Il decodificatore qui sotto e' la trascrizione di `kabuki.cpp` ed e' lo
# stesso che gira nel porting SPINNERINO, dove era gia' stato verificato
# byte-identico contro l'header che quel gioco usa.
#
# ============================================================================
# ⭐ LA GRAFICA: la regione di MAME ha DUE BUCHI, e qui si compatta
# ============================================================================
# ROM_START( pang ) mette i caratteri in una regione da **1 MB** con dentro due
# vuoti (`ROMREGION_ERASEFF`):
#     pwe_02 @0x000000   pw_03 @0x020000   [vuoto 0x40000-0x7FFFF]
#     pwe_04 @0x080000   pw_05 @0x0A0000   [vuoto 0xC0000-0xFFFFF]
# e il `gfx_layout` prende i quattro piani a
#     { 32768*16*8+4, 32768*16*8+0, 4, 0 }  =  { 0x80004, 0x80000, 4, 0 }
# cioe' i due piani ALTI stanno mezzo megabyte piu' avanti.
#
# ⭐ I vuoti non contengono niente, quindi sulla SD si scrivono solo i **512 KB
# utili**, in due meta' da 256 KB: la prima e' `pwe_02 + pw_03`, la seconda
# `pwe_04 + pw_05`. Il blitter somma `PANG_CHARS_HALF = 0x40000` invece di
# 0x80000 ed e' **esattamente equivalente** — con 512 KB di SD e di PSRAM
# risparmiati.
# ⚠️ Chi tocca quel `#define` deve toccare anche questo file: e' la stessa
# grandezza scritta in due posti ([[feedback_costante_del_primo_caso]]).
#
# ============================================================================
# L'HARDWARE, LETTO ALLA FONTE
# ============================================================================
#   Z80(config, m_maincpu, XTAL(16'000'000) / 2);            // 8 MHz
#   TIMER(config, "scantimer").configure_scanline(FUNC(mitchell_irq), ...);
#   EEPROM_93C46_16BIT(config, m_eeprom);
#   screen.set_refresh_hz(57.42);
#   screen.set_visarea(8*8, (64-8)*8-1, 1*8, 31*8-1);         // 384x240
#   PALETTE(config, m_palette).set_format(palette_device::xRGB_444, 2048);
#   OKIM6295(config, m_oki, XTAL(16'000'000)/16, PIN7_HIGH);  // 1 MHz
#   YM2413(config, "ymsnd", XTAL(16'000'000) / 4);            // 4 MHz
#   GAME( 1989, pang, 0, pang, pang, ..., ROT0, "Mitchell", "Pang (World)" )
#
# ⭐ **ROT0**: e' l'unico ORIZZONTALE dei cinque giochi a manopola — il pannello
# NON si gira. E la tavolozza non ha PROM: la scrive il gioco in RAM.
#
# USO
#   python romconv_pang.py                scrive DA COPIARE SU SD\pang\
#   python romconv_pang.py --verifica     non scrive: confronta con la SD
#   python romconv_pang.py --contro-sorgente "<...>\SPINNERINO\machines\pang"
# ============================================================================
import sys
import zipfile
import binascii
import re

OUT_DIR = _os.path.join("DA COPIARE SU SD", "pang")

# ROM_START( pang ): nome di MAME oggi, nome nella zip dell'utente, dimensione, CRC32.
ROMS = [
    ("pwe_06.11h", "pang6.bin",   0x08000, 0x68BE52CD),   # programma, blocco fisso
    ("pwe_07.13h", "pang7.bin",   0x20000, 0x4A2E70F6),   # programma, otto banchi
    ("pwe_02.1e",  "pang_09.bin", 0x20000, 0x3A5883F5),   # caratteri, piani bassi
    ("pw_03.2e",   "bb3.bin",     0x20000, 0x79A8ED08),
    ("pwe_04.1g",  "pang_11.bin", 0x20000, 0x166A16AE),   # caratteri, piani alti
    ("pw_05.2g",   "bb5.bin",     0x20000, 0x2FB3DB6C),
    ("pw_10.2k",   "bb10.bin",    0x20000, 0xFDBA4F6E),   # sprite
    ("pw_9.1k",    "bb9.bin",     0x20000, 0x39F47A63),
    ("pw_01.1d",   "bb1.bin",     0x20000, 0xC52E5B8E),   # campioni OKI6295
]

# chiavi KABUKI di Pang (kabuki.cpp::pang_decode -> mitchell_decode)
SK1, SK2, ADDR_KEY, XOR_KEY = 0x01234567, 0x76543210, 0x6548, 0x24


def leggi(zf, nome_mame, nome_zip, atteso_len, atteso_crc):
    """⭐ Si accettano tutt'e due i nomi (quello di MAME oggi e quello piu'
    vecchio della zip dell'utente) e a decidere e' il **CRC32**: un file che c'e'
    ma e' di un altro set e' il difetto che poi si presenta come «quasi giusto»
    ([[feedback_set_rom_sbagliato_e_alias]])."""
    cand = None
    for n in zf.namelist():
        base = _os.path.basename(n).lower()
        if base in (nome_mame.lower(), nome_zip.lower()):
            cand = n
            break
    if cand is None:
        raise SystemExit("ERRORE: manca '%s' (o '%s') nella zip." % (nome_zip, nome_mame))
    dati = zf.read(cand)
    if len(dati) != atteso_len:
        raise SystemExit("ERRORE: '%s' e' %d byte, ne servono %d."
                         % (cand, len(dati), atteso_len))
    crc = binascii.crc32(dati) & 0xFFFFFFFF
    if crc != atteso_crc:
        raise SystemExit("ERRORE: '%s' ha CRC %08X, atteso %08X (set sbagliato?)"
                         % (cand, crc, atteso_crc))
    return dati


# ---------------------------------------------------------------- KABUKI
# Trascrizione di src/mame/capcom/kabuki.cpp.
def bitswap1(src, key, select):
    if select & (1 << ((key >> 0) & 7)):  src = (src & 0xfc) | ((src & 0x01) << 1) | ((src & 0x02) >> 1)
    if select & (1 << ((key >> 4) & 7)):  src = (src & 0xf3) | ((src & 0x04) << 1) | ((src & 0x08) >> 1)
    if select & (1 << ((key >> 8) & 7)):  src = (src & 0xcf) | ((src & 0x10) << 1) | ((src & 0x20) >> 1)
    if select & (1 << ((key >> 12) & 7)): src = (src & 0x3f) | ((src & 0x40) << 1) | ((src & 0x80) >> 1)
    return src


def bitswap2(src, key, select):
    if select & (1 << ((key >> 12) & 7)): src = (src & 0xfc) | ((src & 0x01) << 1) | ((src & 0x02) >> 1)
    if select & (1 << ((key >> 8) & 7)):  src = (src & 0xf3) | ((src & 0x04) << 1) | ((src & 0x08) >> 1)
    if select & (1 << ((key >> 4) & 7)):  src = (src & 0xcf) | ((src & 0x10) << 1) | ((src & 0x20) >> 1)
    if select & (1 << ((key >> 0) & 7)):  src = (src & 0x3f) | ((src & 0x40) << 1) | ((src & 0x80) >> 1)
    return src


def _rol(src):
    return ((src & 0x7f) << 1) | ((src & 0x80) >> 7)


def bytedecode(src, sk1, sk2, xor_key, select):
    src = bitswap1(src, sk1 & 0xffff, select & 0xff)
    src = _rol(src)
    src = bitswap2(src, sk1 >> 16, select & 0xff)
    src ^= xor_key
    src = _rol(src)
    src = bitswap2(src, sk2 & 0xffff, select >> 8)
    src = _rol(src)
    src = bitswap1(src, sk2 >> 16, select >> 8)
    return src & 0xff


def kabuki_decode(src, dst_op, dst_data, so, doo, ddo, base, length):
    """⭐ La cosa da capire: lo STESSO byte della ROM si decodifica in DUE modi.
    Con `sel = indirizzo + addr_key` esce l'OPCODE; con
    `sel = (indirizzo ^ 0x1fc0) + addr_key + 1` escono i DATI. E' per questo che
    servono due file e non uno."""
    for A in range(length):
        sel = (A + base) + ADDR_KEY
        dst_op[doo + A] = bytedecode(src[so + A], SK1, SK2, XOR_KEY, sel)
        sel = ((A + base) ^ 0x1fc0) + ADDR_KEY + 1
        dst_data[ddo + A] = bytedecode(src[so + A], SK1, SK2, XOR_KEY, sel)


def mitchell_decode(prog_fixed, prog_banks):
    """Replica `mitchell_decode`: la regione "maincpu" e' [fisso 0x8000][vuoto]
    [banchi @0x10000]. Il blocco fisso si decodifica con base 0x0000, ogni banco
    con base **0x8000** — l'indirizzo che quella finestra ha nella mappa della
    CPU, non la sua posizione nella ROM."""
    size = 0x10000 + len(prog_banks)
    src = bytearray(size)
    src[0x0000:0x8000] = prog_fixed
    src[0x10000:0x10000 + len(prog_banks)] = prog_banks
    dst = bytearray(size)
    kabuki_decode(src, dst, src, 0, 0, 0, 0x0000, 0x8000)
    numbanks = (size - 0x10000) // 0x4000
    for i in range(numbanks):
        off = 0x10000 + i * 0x4000
        kabuki_decode(src, dst, src, off, off, off, 0x8000, 0x4000)
    return (bytes(dst[0:0x8000]), bytes(src[0:0x8000]),
            bytes(dst[0x10000:size]), bytes(src[0x10000:size]))


def build(zip_path):
    zf = zipfile.ZipFile(zip_path)
    r = {}
    for nome_mame, nome_zip, n, crc in ROMS:
        r[nome_zip] = leggi(zf, nome_mame, nome_zip, n, crc)
    print("  ROM verificate: %d su %d (dimensione + CRC32)" % (len(r), len(ROMS)))

    print("  decifro il KABUKI (opcode e dati, 0x28000 byte)...")
    op_fixed, data_fixed, op_banks, data_banks = mitchell_decode(
        r["pang6.bin"], r["pang7.bin"])

    # ⭐ Le due meta' dei caratteri, compattate: i vuoti della regione di MAME
    #    non contengono niente (vedi il blocco in cima).
    chars   = (r["pang_09.bin"] + r["bb3.bin"]          # piani bassi,  256 KB
             + r["pang_11.bin"] + r["bb5.bin"])         # piani alti,   256 KB
    sprites = r["bb10.bin"] + r["bb9.bin"]              # 2 x 128 KB
    oki     = r["bb1.bin"]                              # 128 KB

    assert len(op_fixed) == 0x8000 and len(op_banks) == 0x20000
    assert len(chars) == 0x80000 and len(sprites) == 0x40000 and len(oki) == 0x20000

    return {"op_fixed.bin":   op_fixed,
            "data_fixed.bin": data_fixed,
            "op_banks.bin":   op_banks,
            "data_banks.bin": data_banks,
            "chars.bin":      chars,
            "sprites.bin":    sprites,
            "oki.bin":        oki}


def valori_header(path):
    testo = open(path, "r", errors="replace").read()
    i = testo.find("{")
    if i < 0:
        raise SystemExit("ERRORE: '%s' non sembra un header di dati." % path)
    return [int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]+)", testo[i:])]


def valori_array(path, nome):
    """L'header di SPINNERINO contiene SETTE array in un file solo: si taglia
    quello che interessa fra la sua graffa aperta e il `};`."""
    testo = open(path, "r", errors="replace").read()
    i = testo.find(nome + "[")
    if i < 0:
        return None
    i = testo.find("{", i)
    j = testo.find("};", i)
    if i < 0 or j < 0:
        return None
    return [int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]+)", testo[i:j])]


def contro_sorgente(zip_path, dir_sorgente):
    files = build(zip_path)
    p = _os.path.join(dir_sorgente, "pang_rom_assets.h")
    if not _os.path.isfile(p):
        print("  MANCA %s" % p)
        return 1
    coppie = [("pang_op_fixed", "op_fixed.bin"), ("pang_data_fixed", "data_fixed.bin"),
              ("pang_op_banks", "op_banks.bin"), ("pang_data_banks", "data_banks.bin"),
              ("pang_chars", "chars.bin"), ("pang_sprites", "sprites.bin"),
              ("pang_oki", "oki.bin")]
    ok = diversi = mancanti = 0
    for nome, f in coppie:
        letti = valori_array(p, nome)
        if letti is None:
            print("  MANCA     %-18s nell'header" % nome)
            mancanti += 1
            continue
        atteso = list(files[f])
        if letti == atteso:
            print("  identico  %-18s %7d valori" % (nome, len(atteso)))
            ok += 1
        else:
            n = sum(1 for a, b in zip(letti, atteso) if a != b)
            n += abs(len(letti) - len(atteso))
            print("  DIVERSO   %-18s %d valori diversi (%d contro %d)"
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
                             "machines/pang del porting SPINNERINO.")
        dir_sorgente = args[i + 1]
        del args[i:i + 2]
    args = [a for a in args if not a.startswith("--")]
    zip_path = args[0] if args else _os.path.join("ROMS", "pang.zip")

    if not _os.path.isfile(zip_path):
        raise SystemExit("ERRORE: non trovo '%s'." % zip_path)

    print("PANG (Mitchell 1989) - set 'pang' (World)")
    print("zip: %s" % zip_path)

    if dir_sorgente is not None:
        return contro_sorgente(zip_path, dir_sorgente)

    files = build(zip_path)

    if verifica:
        ok = diversi = mancanti = 0
        for nome, dati in files.items():
            p = _os.path.join(OUT_DIR, nome)
            if not _os.path.isfile(p):
                print("  MANCA     %-16s (%d byte da produrre)" % (nome, len(dati)))
                mancanti += 1
                continue
            vecchio = open(p, "rb").read()
            if vecchio == dati:
                print("  identico  %-16s %8d byte" % (nome, len(dati)))
                ok += 1
            else:
                n = sum(1 for a, b in zip(vecchio, dati) if a != b)
                print("  DIVERSO   %-16s %d byte diversi, lunghezze %d / %d"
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
        print("  scritto   %-16s %8d byte" % (nome, len(dati)))
        tot += len(dati)
    print("TOTALE: %d byte (%.2f MB) in %s" % (tot, tot / 1048576.0, OUT_DIR))
    print("Copiare la cartella 'pang' nella radice della microSD.")
    return 0


if __name__ == "__main__":
    sys.exit(main())

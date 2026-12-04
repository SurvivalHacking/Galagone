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
# romconv_goindol.py -- GOINDOL (SunA Electronics, 1987) -> microSD
#
# Set ROM: **goindol** (World), il parent. Driver: src/mame/suna/goindol.cpp.
# 13 file su 13 verificati uno per uno (dimensione + CRC32) contro ROM_START.
#
# ⭐ TUTTO VA SULLA SD: /sdcard/goindol/*.bin (321 KB). In flash niente.
#
# ============================================================================
# L'HARDWARE, LETTO ALLA FONTE
# ============================================================================
#   Z80(config, m_maincpu, XTAL(12'000'000) / 2);          // 6 MHz, IRQ a vblank
#   z80_device &audiocpu(Z80(config, "audiocpu", XTAL(12'000'000) / 2));
#   audiocpu.set_periodic_int(..., attotime::from_hz(4*60));   // 240 Hz
#   screen.set_size(32*8, 32*8);
#   screen.set_visarea(0*8, 32*8-1, 2*8, 30*8-1);          // 256x224 da y=16
#   PALETTE(..., palette_device::RGB_444_PROMS, "proms", 256);
#   YM2203(config, "ymsnd", XTAL(12'000'000) / 8);         // 1,5 MHz
#   GAME( 1987, goindol, 0, goindol, goindol, ..., ROT90, "SunA", ... )
#
# ⚠️ Il quadro e' **256x224 con le righe che partono dalla 16**, come GIGAS,
# 1943 e BLACK TIGER. Ma il verso e' **ROT90**, cioe' l'OPPOSTO di GIGAS
# (ROT270): sul CABINATONE questo vuol dire PPA **180** invece di 0.
#
# ============================================================================
# ⛔⛔⛔ LE TREDICI PATCH DELLA PROTEZIONE — SENZA, IL GIOCO NON PARTE
# ============================================================================
# Goindol ha un blocco resinato accanto allo Z80 e MAME lo marca
# `MACHINE_UNEMULATED_PROTECTION`: invece di emularlo, **corregge la ROM**.
# `init_goindol()` scrive tredici byte, e questo script fa esattamente quelli,
# nello stesso ordine e con gli stessi valori:
#
#   rom[0x18e9] = 0x18;   // ROM 1 check
#   rom[0x1964] = 0x00;   // ROM 9 error (MCU?)
#   rom[0x1965] = 0x00;
#   rom[0x1966] = 0x00;
#   rom[0x063f] = 0x18;   // ->fc55
#   rom[0x0b30] = 0x00;   // verify code at 0601-064b
#   rom[0x1bdf] = 0x18;   // ->fc49
#   rom[0x04a7] = 0xc9;
#   rom[0x0831] = 0xc9;
#   rom[0x3365] = 0x00;   // verify code at 081d-0876
#   rom[0x0c13] = 0xc9;
#   rom[0x134e] = 0xc9;
#   rom[0x333d] = 0xc9;
#
# ⭐ Cadono TUTTE sotto 0x8000, cioe' nella ROM FISSA: nessuna tocca i banchi.
# ⚠️ Le patch **non bastano da sole**: restano quattro scritture di protezione
# ($FC44/$FD99/$FC66/$FCB0) che il gioco fa e che `goindol.cpp` traduce in
# altrettante correzioni della RAM di lavoro, esattamente come MAME. Le due
# meta' vanno insieme.
#
# ============================================================================
# LE REGIONI
# ============================================================================
#   "maincpu"   0x20000 : r1w @0x00000 (codice)   r2 @0x10000  r3 @0x18000
#                         -> `fixed.bin` = r1w PATCHATA (32 KB)
#                            `bank.bin`  = r2 + r3 (64 KB) = QUATTRO banchi da
#                            16 KB, scelti dai bit 0-1 di $C810
#   "audiocpu"  0x10000 : r10 @0 -> `audio.bin` (32 KB)
#   "fg_chars"  0x18000 : r4, r5, r6  -> `fg.bin` (96 KB)
#   "bg_chars"  0x18000 : r7, r8, r9  -> `bg.bin` (96 KB)
#   "proms"     0x0300  : pr1 (rosso), pr2 (verde), pr3 (blu) -> `proms.bin`
#
# ⭐⭐ L'ORDINE DEI PIANI E' L'OPPOSTO DI GIGAS, e stavolta il driver lo scrive
# per esteso invece di usare una macro:
#     static const gfx_layout charlayout = { 8,8, RGN_FRAC(1,3), 3,
#         { RGN_FRAC(0,3), RGN_FRAC(1,3), RGN_FRAC(2,3) }, ... };
# cioe' piano[0] = PRIMO file = bit **piu'** significativo del pixel. Su GIGAS
# (che usa la macro `gfx_8x8x3_planar`) e' il contrario, ed e' stato PROVATO col
# confronto pixel per pixel contro MAME. Due giochi dello stesso produttore, due
# ordini diversi: e' esattamente il motivo per cui l'ordine dei piani non si
# copia dal gioco accanto ([[feedback_costante_del_primo_caso]]).
#
# ⚠️ La tavolozza qui ha **256 voci e TRE PROM** (una per componente), non 512 e
# sei come GIGAS: `palette_init_rgb_444_proms` legge R=prom[i],
# G=prom[i+entries], B=prom[i+2*entries] e `entries` vale 256.
#
# USO
#   python romconv_goindol.py                scrive DA COPIARE SU SD\goindol\
#   python romconv_goindol.py --verifica     non scrive: confronta con la SD
#   python romconv_goindol.py --contro-sorgente "<...>\SPINNERINO\machines\goindol"
# ============================================================================
import sys
import zipfile
import binascii
import re

OUT_DIR = _os.path.join("DA COPIARE SU SD", "goindol")

ROMS = {
    "r1w": (0x8000, 0xDF77C502),
    "r2":  (0x8000, 0x1FF6E3A2),
    "r3":  (0x8000, 0xE9EEC24A),
    "r10": (0x8000, 0x72E1ADD1),
    "r4":  (0x8000, 0x1AB84225),
    "r5":  (0x8000, 0x4997D469),
    "r6":  (0x8000, 0x752904B0),
    "r7":  (0x8000, 0x362F2A27),
    "r8":  (0x8000, 0x9FC7946E),
    "r9":  (0x8000, 0xE6212FE4),
    "am27s21.pr1": (0x100, 0x361F0868),
    "am27s21.pr2": (0x100, 0xE355DA4D),
    "am27s21.pr3": (0x100, 0x8534CFB5),
}

# init_goindol(), verbatim e nello stesso ordine.
PATCH = [
    (0x18e9, 0x18), (0x1964, 0x00), (0x1965, 0x00), (0x1966, 0x00),
    (0x063f, 0x18), (0x0b30, 0x00), (0x1bdf, 0x18),
    (0x04a7, 0xc9), (0x0831, 0xc9), (0x3365, 0x00),
    (0x0c13, 0xc9), (0x134e, 0xc9), (0x333d, 0xc9),
]


def leggi(zf, nome):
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


def build_fixed(r1w):
    """La ROM fissa con le tredici patch della protezione.
    ⭐ Si CONTA quanti byte cambiano davvero: una patch che cade su un byte che
    ha gia' quel valore non si vedrebbe, e sarebbe il segnale che si sta
    patchando il set sbagliato ([[feedback_heredoc_escape_rompe_il_codice]]
    corollario: dopo una sostituzione si verifica il NUMERO)."""
    rom = bytearray(r1w)
    cambiati = 0
    for indirizzo, valore in PATCH:
        if rom[indirizzo] != valore:
            cambiati += 1
        rom[indirizzo] = valore
    print("  patch della protezione: %d byte su %d hanno cambiato valore"
          % (cambiati, len(PATCH)))
    return bytes(rom)


def pal_componente(nibble):
    """palette_init_rgb_444_proms di src/emu/emupal.cpp, verbatim."""
    b0 = (nibble >> 0) & 1
    b1 = (nibble >> 1) & 1
    b2 = (nibble >> 2) & 1
    b3 = (nibble >> 3) & 1
    return 0x0E * b0 + 0x1F * b1 + 0x43 * b2 + 0x8F * b3


def build_palette(proms, byteswap):
    """256 voci. ⚠️ `entries` = 256, quindi G sta a +0x100 e B a +0x200."""
    out = []
    for i in range(0x100):
        r = pal_componente(proms[i] & 0x0F)
        g = pal_componente(proms[i + 0x100] & 0x0F)
        b = pal_componente(proms[i + 0x200] & 0x0F)
        c = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)
        if byteswap:
            c = ((c >> 8) & 0xFF) | ((c & 0xFF) << 8)
        out.append(c)
    return out


def build(zip_path):
    zf = zipfile.ZipFile(zip_path)
    r = {nome: leggi(zf, nome) for nome in ROMS}
    print("  ROM verificate: %d su %d (dimensione + CRC32)" % (len(r), len(ROMS)))

    return {"fixed.bin": build_fixed(r["r1w"]),
            "bank.bin":  r["r2"] + r["r3"],
            "audio.bin": r["r10"],
            "fg.bin":    r["r4"] + r["r5"] + r["r6"],
            "bg.bin":    r["r7"] + r["r8"] + r["r9"],
            "proms.bin": r["am27s21.pr1"] + r["am27s21.pr2"] + r["am27s21.pr3"]}


def valori_header(path):
    testo = open(path, "r", errors="replace").read()
    i = testo.find("{")
    if i < 0:
        raise SystemExit("ERRORE: '%s' non sembra un header di dati." % path)
    return [int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]+)", testo[i:])]


def contro_sorgente(zip_path, dir_sorgente):
    zf = zipfile.ZipFile(zip_path)
    r = {nome: leggi(zf, nome) for nome in ROMS}
    proms = r["am27s21.pr1"] + r["am27s21.pr2"] + r["am27s21.pr3"]
    attesi = [
        ("goindol_rom_fixed.h",  list(build_fixed(r["r1w"]))),
        ("goindol_rom_bank.h",   list(r["r2"] + r["r3"])),
        ("goindol_rom_audio.h",  list(r["r10"])),
        ("goindol_gfx_fg_p0.h",  list(r["r4"])),
        ("goindol_gfx_fg_p1.h",  list(r["r5"])),
        ("goindol_gfx_fg_p2.h",  list(r["r6"])),
        ("goindol_gfx_bg_p0.h",  list(r["r7"])),
        ("goindol_gfx_bg_p1.h",  list(r["r8"])),
        ("goindol_gfx_bg_p2.h",  list(r["r9"])),
        ("goindol_palette.h",    build_palette(proms, byteswap=True)),
    ]
    ok = diversi = mancanti = 0
    for nome, atteso in attesi:
        p = _os.path.join(dir_sorgente, nome)
        if not _os.path.isfile(p):
            print("  MANCA     %-24s" % nome)
            mancanti += 1
            continue
        letti = valori_header(p)
        if letti == atteso:
            print("  identico  %-24s %6d valori" % (nome, len(atteso)))
            ok += 1
        else:
            n = sum(1 for a, b in zip(letti, atteso) if a != b)
            n += abs(len(letti) - len(atteso))
            print("  DIVERSO   %-24s %d valori diversi (%d contro %d)"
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
                             "machines/goindol del porting SPINNERINO.")
        dir_sorgente = args[i + 1]
        del args[i:i + 2]
    args = [a for a in args if not a.startswith("--")]
    zip_path = args[0] if args else _os.path.join("ROMS", "goindol.zip")

    if not _os.path.isfile(zip_path):
        raise SystemExit("ERRORE: non trovo '%s'." % zip_path)

    print("GOINDOL (SunA Electronics 1987) - set 'goindol' (World)")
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
    print("Copiare la cartella 'goindol' nella radice della microSD.")
    return 0


if __name__ == "__main__":
    sys.exit(main())

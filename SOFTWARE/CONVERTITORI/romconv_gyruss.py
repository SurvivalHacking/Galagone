#!/usr/bin/env python3
# ----------------------------------------------------------------------------
# Funziona sia dalla radice del progetto sia da "ROM CONVERTER PY/": si sposta
# da solo sulla cartella che contiene GALAGONE.ino (convenzione del progetto).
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
# romconv_gyruss.py — prepara i file di GYRUSS per la microSD del CABINATONE.
#
# FONTE: gli header .h del porting SPINNERINO PLUS (machines/gyruss), che sono
# gia' il prodotto **verificato** del converter di li' (`romconv_gyruss.py` in
# SPINNERINO/FILE ROMCONV PY): ROM Z80/M6809, opcode Konami-1 gia' decifrati,
# tile espanse, sprite nelle 4 varianti di flip, palette dalle PROM.
# Rifare qui la decodifica dalla gyruss.zip significherebbe riscrivere quella
# logica e poterla sbagliare; da questi header il contenuto e' identico a quello
# con cui l'attract mode e' gia' stato reso correttamente sul PC.
#
# USO:  python romconv_gyruss.py [cartella_header] [cartella_uscita]
#       default: . -> DA COPIARE SU SD/gyruss
#
# Stampa i CRC32 da incastonare in gyruss.cpp (gy_load li verifica a ogni avvio:
# una copia troncata sulla SD deve dare un errore leggibile, non uno schermo
# nero).
# ============================================================================
import os, re, sys, zlib, struct

def leggi_array(testo, nome):
    """estrae i valori numerici dell'array `nome` dall'header .h"""
    i = testo.index(nome)
    i = testo.index("{", i)
    # conta le graffe per fermarsi alla fine dell'array (anche se annidato)
    liv, j = 0, i
    while True:
        if testo[j] == "{": liv += 1
        elif testo[j] == "}":
            liv -= 1
            if liv == 0: break
        j += 1
    return [int(v, 0) for v in re.findall(r"0[xX][0-9a-fA-F]+|\b\d+\b", testo[i:j])]

def carica(dirin, file, nome):
    t = open(os.path.join(dirin, file), encoding="utf-8", errors="replace").read()
    return leggi_array(t, nome)

def main():
    dirin  = sys.argv[1] if len(sys.argv) > 1 else "."
    dirout = sys.argv[2] if len(sys.argv) > 2 else os.path.join("DA COPIARE SU SD", "gyruss")
    os.makedirs(dirout, exist_ok=True)

    # (file di uscita, header, nome array, byte per valore, lunghezza attesa)
    tabella = [
        ("main.bin",    "gyruss_rom_main.h",   "gyruss_rom_main[]",         1, 0x6000),
        ("sub_raw.bin", "gyruss_rom_sub.h",    "gyruss_rom_sub_raw[]",      1, 0x2000),
        ("sub_dec.bin", "gyruss_rom_sub.h",    "gyruss_rom_sub_decrypt[]",  1, 0x2000),
        ("audio.bin",   "gyruss_rom_audio.h",  "gyruss_rom_audio[]",        1, 0x4000),
        ("i8039.bin",   "gyruss_rom_i8039.h",  "gyruss_rom_i8039[4096]",    1, 0x1000),
        ("tiles.bin",   "gyruss_tilemap.h",    "gyruss_tilemap[][8]",       2, 512 * 8 * 2),
        ("sprites.bin", "gyruss_spritemap.h",  "gyruss_sprites[][512][16]", 4, 4 * 512 * 16 * 4),
    ]

    print("GYRUSS -> %s\n" % dirout)
    crc = {}
    for nomefile, header, array, bpe, atteso in tabella:
        v = carica(dirin, header, array)
        fmt = {1: "<%dB", 2: "<%dH", 4: "<%dI"}[bpe] % len(v)
        dati = struct.pack(fmt, *v)
        if len(dati) != atteso:
            print("  ERRORE: %-12s %d byte invece di %d - NON scritto" % (nomefile, len(dati), atteso))
            return 1
        open(os.path.join(dirout, nomefile), "wb").write(dati)
        crc[nomefile] = zlib.crc32(dati) & 0xFFFFFFFF
        print("  %-12s %7d byte   CRC32 %08X" % (nomefile, len(dati), crc[nomefile]))

    # ---- colori: palette + le due colormap in un unico file
    # ⚠️ Restano come negli header, cioe' RGB565 **byte-swapped** (il converter di
    #    SPINNERINO li scambia per il suo TFT SPI). Il de-swap lo fa il firmware
    #    all'avvio, una volta sola: cosi' questi .bin restano confrontabili con
    #    gli header di partenza e la conversione non si sdoppia in due posti.
    t = open(os.path.join(dirin, "gyruss_palette.h"), encoding="utf-8", errors="replace").read()
    pal  = leggi_array(t, "gyruss_palette[]")
    spr  = leggi_array(t, "gyruss_sprite_colormap[][16]")
    chr_ = leggi_array(t, "gyruss_char_colormap[][4]")
    if len(pal) != 32 or len(spr) != 16 * 16 or len(chr_) != 16 * 4:
        print("  ERRORE: colors.bin: %d/%d/%d valori inattesi" % (len(pal), len(spr), len(chr_)))
        return 1
    dati = struct.pack("<%dH" % (len(pal) + len(spr) + len(chr_)), *(pal + spr + chr_))
    open(os.path.join(dirout, "colors.bin"), "wb").write(dati)
    crc["colors.bin"] = zlib.crc32(dati) & 0xFFFFFFFF
    print("  %-12s %7d byte   CRC32 %08X   (32 palette + 256 sprite + 64 char)"
          % ("colors.bin", len(dati), crc["colors.bin"]))

    tot = sum(os.path.getsize(os.path.join(dirout, f)) for f in crc)
    print("\ntotale %d byte (%.0f KB)" % (tot, tot / 1024.0))
    print("\nDa incollare in gyruss.cpp (gy_load):")
    for f in ("main.bin", "sub_raw.bin", "sub_dec.bin", "audio.bin",
              "i8039.bin", "tiles.bin", "sprites.bin", "colors.bin"):
        print('    { "/sdcard/gyruss/%-11s 0x%08X },' % (f + '",', crc[f]))
    return 0

if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3

# --- ancoraggio alla RADICE DEL PROGETTO -------------------------------------
# Questo script usa percorsi relativi (ROMS/, "DA COPIARE SU SD/"). Ne esiste una
# copia in "ROM CONVERTER PY/": senza questo blocco, lanciato da li' scriverebbe
# gli output nella sottocartella. Ci si sposta sulla cartella che contiene
# GALAGONE.ino, cosi' il comportamento e' identico dalle due posizioni.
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
# romconv_supxevs.py — Vs. Super Xevious (Namco 1986, Nintendo VS. UniSystem)
#                      -> file .bin per la microSD del CABINATONE.
#
# ⚠️ NON E' L'XEVIOUS ARCADE. Il set `supxevs` gira su un **NES da sala giochi**
#    (CPU RP2A03 + PPU RP2C04-0001), non sull'hardware Namco a 3x Z80 di
#    `xevious`. Driver MAME: src/mame/nintendo/vsnes.cpp. Il «Super Xevious»
#    arcade Namco sarebbe un terzo set ancora (`sxevious`).
#
# CONTENUTO DELLO ZIP (dimensioni e CRC32 di ROM_START(supxevs), verificati qui):
#   prg2  64 KB  -> PRG $00000
#   prg1  64 KB  -> PRG $10000        (128 KB in totale = 16 banchi da 8 KB)
#   cha   32 KB  -> CHR (pattern table PPU, 32 banchi da 1 KB)
#   rp2c04-0001.pal  192 byte -> 64 colori, **3 bit per canale**
#
# ⛔ L'ORDINE prg2-poi-prg1 NON E' UN REFUSO: e' quello di ROM_START(supxevs).
#    Invertirlo sposta tutti i banchi e il gioco non parte.
#
# OUTPUT (in "DA COPIARE SU SD/supxevs/"):
#   prg.bin  131072 byte
#   chr.bin   32768 byte
#   pal.bin     128 byte = 64 x uint16 RGB565 **NATIVO little-endian**
#
# ⭐ DIFFERENZA VOLUTA CON SPINNERINO: li' la palette e' RGB565 **byte-swapped**
#    perche' il pannello e' un ST7789 su SPI big-endian; qui il pannello e' MIPI
#    DSI e vuole i valori nativi. E' l'unica trasformazione diversa — PRG e CHR
#    sono identici bit per bit (lo prova `--verifica-spinnerino`).
#
# USO:
#   python romconv_supxevs.py                      genera i .bin
#   python romconv_supxevs.py --verifica-spinnerino  confronta anche con gli
#                                                    header del porting che GIRA
# ============================================================================
import os
import re
import sys
import zlib
import struct
import zipfile

ZIP_IN = os.path.join("ROMS", "supxevs.zip")
OUT_DIR = os.path.join("DA COPIARE SU SD", "supxevs")

# La copia VIVA del porting SPINNERINO PLUS da cui questo gioco e' portato.
# ⚠️ "BACKUP SPINNERINO PLUS\SPINNERINO", non "SPINNERINO": la cartella di primo
#    livello e' una copia vecchia.
SPINNERINO = os.path.join(
    "..", "SPINNERINO PLUS WIFI", "BACKUP SPINNERINO PLUS", "SPINNERINO",
    "machines", "supxevs")

# nome nello zip -> (dimensione attesa, CRC32 atteso da ROM_START(supxevs))
ATTESI = {
    "prg1":            (0x10000, 0xFF762CEB),
    "prg2":            (0x10000, 0x645669F0),
    "cha":             (0x08000, 0xE27C7434),
    "rp2c04-0001.pal": (0x000C0, 0xA6293FAA),
}


def pal3bit(v):
    """⛔ La PROM del 2C04 tiene **3 BIT per canale** (0..7), NON RGB888: lo dice
    `pal3bit(m_palette_data[color_num * 3 + n])` in
    ppu2c0x_rgb_device::init_palette_tables(). Prendere quei byte per RGB888
    darebbe un'immagine quasi nera (7/255 di rosso invece di 255/255)."""
    v &= 7
    return (v << 5) | (v << 2) | (v >> 1)


def rgb565(r, g, b):
    """RGB888 -> RGB565 NATIVO (il DSI vuole i valori diritti, non swappati)."""
    return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)


def leggi(z, nome):
    dati = None
    try:
        dati = z.read(nome)
    except KeyError:
        for n in z.namelist():
            if os.path.basename(n).lower() == nome.lower():
                dati = z.read(n)
                break
    if dati is None:
        raise SystemExit("ERRORE: '%s' non trovato nello zip" % nome)

    atteso_len, atteso_crc = ATTESI[nome]
    if len(dati) != atteso_len:
        raise SystemExit("ERRORE: '%s' e' %d byte invece di %d"
                         % (nome, len(dati), atteso_len))
    crc = zlib.crc32(dati) & 0xFFFFFFFF
    if crc != atteso_crc:
        raise SystemExit("ERRORE: '%s' ha CRC %08X invece di %08X: non e' il set supxevs"
                         % (nome, crc, atteso_crc))
    print("  %-16s %6d byte  CRC=%08X ok" % (nome, len(dati), crc))
    return dati


def scrivi(path, dati):
    with open(path, "wb") as f:
        f.write(dati)
    crc = zlib.crc32(dati) & 0xFFFFFFFF
    print("  %-40s %7d byte  CRC=%08X" % (path, len(dati), crc))
    return crc


def array_da_header(path, nome_array):
    """Estrae i numeri di un array C da un header PROGMEM. Serve solo alla
    verifica: si confronta il .bin appena scritto con i DATI DEL PORTING CHE
    GIRA, invece di fidarsi di due decodifiche entrambe mie."""
    txt = open(path, "r", encoding="utf-8", errors="replace").read()
    i = txt.index(nome_array)
    i = txt.index("{", i) + 1
    j = txt.index("}", i)
    return [int(x, 0) for x in re.findall(r"0x[0-9a-fA-F]+", txt[i:j])]


def verifica_spinnerino(prg, cha, colori):
    base = os.path.abspath(SPINNERINO)
    if not os.path.isdir(base):
        print("  (verifica saltata: %s non c'e')" % base)
        return
    ok = True

    h_prg = array_da_header(os.path.join(base, "supxevs_prg.h"), "supxevs_prg")
    ok &= (bytes(h_prg) == prg)
    print("  PRG contro supxevs_prg.h: %s (%d byte)"
          % ("IDENTICO" if bytes(h_prg) == prg else "⛔ DIVERSO", len(h_prg)))

    h_chr = array_da_header(os.path.join(base, "supxevs_chr.h"), "supxevs_chr")
    ok &= (bytes(h_chr) == cha)
    print("  CHR contro supxevs_chr.h: %s (%d byte)"
          % ("IDENTICO" if bytes(h_chr) == cha else "⛔ DIVERSO", len(h_chr)))

    # La palette di SPINNERINO e' byte-swapped: si confronta dopo averla
    # raddrizzata. Se coincide, la nostra e' la stessa palette in formato DSI.
    h_pal = array_da_header(os.path.join(base, "supxevs_pal.h"), "supxevs_pal")
    raddrizzata = [((v >> 8) & 0xFF) | ((v & 0xFF) << 8) for v in h_pal]
    ok &= (raddrizzata == colori)
    print("  PAL contro supxevs_pal.h (de-swappata): %s (%d colori)"
          % ("IDENTICA" if raddrizzata == colori else "⛔ DIVERSA", len(h_pal)))

    if not ok:
        raise SystemExit("⛔ i dati NON coincidono col porting di partenza")


def main():
    if not os.path.isfile(ZIP_IN):
        raise SystemExit("ERRORE: zip non trovato: %s" % os.path.abspath(ZIP_IN))
    os.makedirs(OUT_DIR, exist_ok=True)

    print("zip: %s" % os.path.abspath(ZIP_IN))
    z = zipfile.ZipFile(ZIP_IN, "r")
    prg1 = leggi(z, "prg1")
    prg2 = leggi(z, "prg2")
    cha = leggi(z, "cha")
    pal = leggi(z, "rp2c04-0001.pal")
    z.close()

    prg = prg2 + prg1                      # ROM_START(supxevs)
    colori = [rgb565(pal3bit(pal[i * 3]), pal3bit(pal[i * 3 + 1]), pal3bit(pal[i * 3 + 2]))
              for i in range(64)]
    pal_bin = struct.pack("<64H", *colori)

    print("\nscritti:")
    crc_prg = scrivi(os.path.join(OUT_DIR, "prg.bin"), prg)
    crc_chr = scrivi(os.path.join(OUT_DIR, "chr.bin"), cha)
    crc_pal = scrivi(os.path.join(OUT_DIR, "pal.bin"), pal_bin)

    if "--verifica-spinnerino" in sys.argv:
        print("\nverifica contro il porting SPINNERINO PLUS (quello che gira):")
        verifica_spinnerino(prg, cha, colori)

    print("\n⭐ CRC da tenere allineati con supxevs.cpp (sup_load):")
    print("   prg.bin 0x%08X" % crc_prg)
    print("   chr.bin 0x%08X" % crc_chr)
    print("   pal.bin 0x%08X" % crc_pal)


if __name__ == "__main__":
    main()

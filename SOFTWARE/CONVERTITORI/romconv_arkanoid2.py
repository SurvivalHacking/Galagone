#!/usr/bin/env python3

# --- ancoraggio alla RADICE DEL PROGETTO --------------------------------------
# Questo script usa percorsi relativi (ROMS/, machines/). Ne esiste una copia in
# "ROM CONVERTER PY/": senza questo blocco, lanciato da li' non troverebbe la zip
# e scriverebbe gli header nella sottocartella.
import os as _os
def _project_root():
    d = _os.path.dirname(_os.path.abspath(__file__))
    for cand in (d, _os.path.dirname(d)):
        if _os.path.isfile(_os.path.join(cand, "GALAGONE.ino")):
            return cand
    return d
_os.chdir(_project_root())
# ------------------------------------------------------------------------------
# ============================================================================
# romconv_arkanoid2.py - ARKANOID 2, Revenge of Doh (Taito 1987, hardware TNZS)
#                        da ROMS/arknoid2.zip agli header di machines/arkanoid2/.
#
# Hardware, letto alla FONTE (MAME src/mame/taito/tnzs.cpp, branch master):
#   void insectx_state::tnzs_base(machine_config &config) {
#       Z80(config, m_maincpu, XTAL(12'000'000)/2);            // 6 MHz
#       Z80(config, m_subcpu,  XTAL(12'000'000)/2);            // 6 MHz
#       X1_001(config, m_spritegen, 12'000'000, m_palette, gfx_tnzs);
#       m_spritegen->set_fg_yoffsets( -0x12, 0x0e );
#       m_spritegen->set_bg_yoffsets( 0x1, -0x1 );
#       m_screen->set_size(32*8, 32*8);
#       m_screen->set_visarea(0*8, 32*8-1, 2*8, 30*8-1);       // 256x224
#       PALETTE(config, m_palette).set_format(palette_device::xRGB_555, 512);
#   }
#   template <bool LockoutLevel> void tnzs_mcu_state::tnzs_mcu(...) {
#       ym2203_device &ymsnd(YM2203(config, "ymsnd", XTAL(12'000'000)/4));  // 3 MHz
#       ymsnd.port_a_read_callback().set_ioport("DSWA");
#       ymsnd.port_b_read_callback().set_ioport("DSWB");
#       ymsnd.add_route(ALL_OUTPUTS, "speaker", 0.3);          // NIENTE irq_handler
#   }
#   void tnzs_mcu_state::extrmatn(...) { ...  m_palette->set_init(prompalette); }
#   GAME( 1987, arknoid2b, arknoid2, arknoid2, arknid2u, arknoid2_state,
#         empty_init, ROT270, "bootleg", "Arkanoid: Revenge of DOH (Japan bootleg)" )
#
# ⛔⛔ **ROT270**: verticale come ARKANOID 1, ma girato DALL'ALTRA PARTE (quello
# e' ROT90). La geometria non si copia dal gioco accanto
# ([[feedback_costante_del_primo_caso]]), e la riga del `GAME(...)` si legge col
# grep sul driver scaricato, non si chiede a un riassunto: al primo giro un
# riassunto aveva risposto «ROT0» ([[feedback_verify_against_source_not_copy]]).
#
# ⭐ La tavolozza e' in PROM, NON in RAM: il main map e' `prompal_main_map`, dove
# `map(0xf800, 0xfbff).nopw();` — il gioco ci scrive sopra e MAME butta via.
# Sono quindi 512 colori FISSI, decodificati qui una volta per tutte.
#
# ============================================================================
# TRE MODI, e il secondo sostituisce un flash di verifica
#
#   python romconv_arkanoid2.py                genera machines/arkanoid2/*.h
#   python romconv_arkanoid2.py --verifica     NON scrive: riproduce gli header
#                                              del porting SPINNERINO che GIRA e
#                                              li confronta valore per valore
#
# Il confronto di `--verifica` prova TRE cose insieme
# ([[feedback_verify_against_source_not_copy]]): che ROMS/arknoid2.zip e' il set
# giusto, che ogni passaggio di decodifica e' trascritto bene, e che i dati che
# finiscono nel binario sono **gli stessi che girano su hardware**.
#
# ⛔⛔ L'UNICA differenza voluta rispetto a SPINNERINO e' la TAVOLOZZA:
# `arkanoid2_palette.h` di la' e' **byte-swapped** per il display SPI dell'ESP32.
# Il pannello DSI del CABINATONE vuole i valori NATIVI. `--verifica` rimette lo
# scambio apposta, cosi' dimostra che lo scambio e' l'unica cosa cambiata e non
# un secondo errore nascosto sotto. Trappola gia' pagata su 1942, Bomb Jack,
# Burnin' Rubber, Nibbler e ARKANOID 1.
# ============================================================================
import sys, os, re

ZIP     = os.path.join("ROMS", "arknoid2.zip")
OUT_DIR = os.path.join("machines", "arkanoid2")

# Il porting che GIRA, da cui questo e' la trascrizione.
SORGENTE = os.path.join(
    "..", "SPINNERINO PLUS WIFI", "BACKUP SPINNERINO PLUS", "SPINNERINO",
    "machines", "arkanoid2")

import zipfile

# ⭐ Il set e' `arknoid2b` (la variante col main gia' decifrato in `boot.11c`):
# e' quello che usa il porting SPINNERINO, e la zip li contiene tutti insieme.
ROM_MAIN  = "boot.11c"          # 64 KB, Z80 principale
ROM_SUB   = "b08_13.3e"         # 64 KB, Z80 sonoro / I/O
GFX       = ["b08-01.13a", "b08-02.10a", "b08-03.7a", "b08-04.4a"]   # 128 KB l'una
PROM_HI   = "b08-08.15f"        # 512 B
PROM_LO   = "b08-07.16f"        # 512 B


# ---------------------------------------------------------------- lettura zip
def leggi(zf, nome, atteso=None):
    if nome not in set(zf.namelist()):
        raise SystemExit("ERRORE: manca %s dentro %s" % (nome, ZIP))
    d = zf.read(nome)
    if atteso is not None and len(d) != atteso:
        raise SystemExit("ERRORE: %s e' %d byte, attesi %d" % (nome, len(d), atteso))
    return d


# ------------------------------------------------------------------- decodifica
# `tnzs_charlayout` di MAME (gfx_tnzs):
#   16,16, RGN_FRAC(1,4), 4,
#   { RGN_FRAC(3,4), RGN_FRAC(2,4), RGN_FRAC(1,4), RGN_FRAC(0,4) },
#   { STEP8(0,1), STEP8(8*8,1) }, { STEP8(0,8), STEP8(16*8,8) }, 8*8*2
#
# ⚠️ L'ordine dei piani e' DECRESCENTE: il primo elemento (bit piu' alto) e'
# l'ultimo quarto della regione, cioe' b08-04 -> bit 3, e b08-01 -> bit 0.
# ⚠️ Le righe: per la riga y il byte sinistro sta a `y + (8 se y>=8)` e quello
# destro 8 byte piu' avanti — e' lo `STEP8(0,8), STEP8(16*8,8)` di sopra.
#
# Uscita: 4096 tile x 256 byte = 1 MB, UN BYTE PER PIXEL (0..15). E' il formato
# che usa il porting che gira: le letture diventano sequenziali di 16 byte per
# riga, cioe' una linea di cache invece di quattro accessi sparsi in quattro ROM
# ([[feedback_ottimizzare_contando_accessi]]).
def decodifica_gfx(p0, p1, p2, p3):
    out = bytearray(4096 * 256)
    for tile in range(4096):
        base = tile * 32
        for y in range(16):
            byte_l = y + (8 if y >= 8 else 0)
            byte_r = byte_l + 8
            p0L, p1L, p2L, p3L = p0[base+byte_l], p1[base+byte_l], p2[base+byte_l], p3[base+byte_l]
            p0R, p1R, p2R, p3R = p0[base+byte_r], p1[base+byte_r], p2[base+byte_r], p3[base+byte_r]
            riga = tile * 256 + y * 16
            for i in range(8):
                s = 7 - i
                sx = ((p0L >> s) & 1) | (((p1L >> s) & 1) << 1) \
                   | (((p2L >> s) & 1) << 2) | (((p3L >> s) & 1) << 3)
                dx = ((p0R >> s) & 1) | (((p1R >> s) & 1) << 1) \
                   | (((p2R >> s) & 1) << 2) | (((p3R >> s) & 1) << 3)
                out[riga + i]     = sx
                out[riga + i + 8] = dx
    return bytes(out)


def pal5(x):
    x &= 0x1F
    return (x << 3) | (x >> 2)          # 5 bit -> 8 bit, come `pal5bit` di MAME


# `prompalette`: le due PROM danno insieme una word xRGB_555.
def decodifica_tavolozza(hi, lo, byteswap):
    n = min(len(hi), len(lo))
    fuori = []
    for i in range(n):
        col = (hi[i] << 8) | lo[i]
        r, g, b = pal5(col >> 10), pal5(col >> 5), pal5(col)
        c = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)
        fuori.append((((c & 0xFF) << 8) | (c >> 8)) if byteswap else c)
    return fuori


def costruisci():
    if not os.path.isfile(ZIP):
        raise SystemExit("ERRORE: manca %s" % ZIP)
    zf = zipfile.ZipFile(ZIP, "r")
    main_ = leggi(zf, ROM_MAIN, atteso=0x10000)
    sub_  = leggi(zf, ROM_SUB,  atteso=0x10000)
    pl    = [leggi(zf, n, atteso=0x20000) for n in GFX]
    hi    = leggi(zf, PROM_HI, atteso=512)
    lo    = leggi(zf, PROM_LO, atteso=512)
    print("  decodifica di 4096 tile 16x16 a 4 piani (1 MB)...")
    return {
        "main":    bytearray(main_),
        "sub":     bytearray(sub_),
        "gfx":     decodifica_gfx(pl[0], pl[1], pl[2], pl[3]),
        "pal_nat": decodifica_tavolozza(hi, lo, byteswap=False),
        "pal_swp": decodifica_tavolozza(hi, lo, byteswap=True),
    }


# ------------------------------------------------- la prova che il set e' giusto
# Il vettore di RESET del Z80 e' l'istruzione a 0x0000. Se la zip fosse un altro
# set, o le due ROM fossero scambiate, questo non tornerebbe. Costa niente e non
# dipende dal CRC del file (che una zip ricompressa cambia).
def controlla_reset(main_, sub_):
    ok = True
    for nome, rom, atteso in (
            ("main", main_, bytes([0xF3, 0xED, 0x56, 0x00, 0x00, 0xC3])),   # DI ; IM 1 ; NOP NOP ; JP
            ("sub",  sub_,  bytes([0xF3]))):                                # DI
        buono = bytes(rom[0:len(atteso)]) == atteso
        ok = ok and buono
        print("  vettore di avvio %-4s 0x0000: %s  (%s)" %
              (nome, " ".join("%02X" % b for b in rom[0:8]), "OK" if buono else "DIVERSO"))
    return ok


# ------------------------------------------------------------------- scrittura
INTESTAZIONE = ("// Generato da romconv_arkanoid2.py da ROMS/arknoid2.zip.\n"
                "// NON modificare a mano: si rigenera con lo script.\n")

def scrivi_byte(path, nome, dati, nota=""):
    with open(path, "w", newline="\n") as f:
        f.write(INTESTAZIONE)
        if nota:
            f.write("// %s\n" % nota)
        f.write("const unsigned int %s_size = %d;\n" % (nome, len(dati)))
        f.write("const unsigned char %s[] = {\n" % nome)
        for i in range(0, len(dati), 16):
            f.write("  " + ", ".join("0x%02X" % b for b in dati[i:i + 16]) + ",\n")
        f.write("};\n")
    print("  scritto %s  (%d byte)" % (path, len(dati)))

def scrivi_word(path, nome, words, nota=""):
    with open(path, "w", newline="\n") as f:
        f.write(INTESTAZIONE)
        if nota:
            f.write("// %s\n" % nota)
        f.write("const unsigned int %s_count = %d;\n" % (nome, len(words)))
        f.write("const unsigned short %s[] = {\n" % nome)
        for i in range(0, len(words), 8):
            f.write("  " + ", ".join("0x%04X" % w for w in words[i:i + 8]) + ",\n")
        f.write("};\n")
    print("  scritto %s  (%d valori)" % (path, len(words)))


# -------------------------------------------------------------------- verifica
# Si confrontano i VALORI, non il testo: gli header di SPINNERINO hanno
# un'impaginazione piu' vecchia, i CRLF e la parola PROGMEM
# ([[feedback_python_converters]]).
def numeri(path):
    if not os.path.isfile(path):
        return None
    with open(path, "r", errors="ignore") as f:
        testo = f.read()
    corpo = testo[testo.index("{"):] if "{" in testo else testo
    return [int(m, 16) for m in re.findall(r"0[xX]([0-9a-fA-F]+)", corpo)]

def confronta(nome, mio, suo):
    if suo is None:
        print("  %-38s SORGENTE ASSENTE" % nome)
        return False
    if len(mio) != len(suo):
        print("  %-38s DIVERSO: %d valori contro %d" % (nome, len(mio), len(suo)))
        return False
    for i, (a, b) in enumerate(zip(mio, suo)):
        if a != b:
            print("  %-38s DIVERSO: primo scarto all'indice %d (0x%X contro 0x%X)"
                  % (nome, i, a, b))
            return False
    print("  %-38s IDENTICO  (%d valori)" % (nome, len(mio)))
    return True

def verifica(d):
    print("[verifica] confronto con il porting che gira:")
    print("           %s" % SORGENTE)
    ok = tot = 0
    tot += 1; ok += confronta("arkanoid2_rom_main    (65536 B)", list(d["main"]),
                              numeri(os.path.join(SORGENTE, "arkanoid2_rom_main.h")))
    tot += 1; ok += confronta("arkanoid2_rom_sub     (65536 B)", list(d["sub"]),
                              numeri(os.path.join(SORGENTE, "arkanoid2_rom_sub.h")))
    tot += 1; ok += confronta("arkanoid2_gfx_decoded (1 MB)", list(d["gfx"]),
                              numeri(os.path.join(SORGENTE, "arkanoid2_gfx_decoded.h")))
    # ⭐ Lo scambio dei byte RIMESSO: se anche solo questo confronto torna, e'
    # provato che fra le due tavolozze non c'e' NIENT'ALTRO di diverso.
    tot += 1; ok += confronta("arkanoid2_palette (scambio rimesso)", d["pal_swp"],
                              numeri(os.path.join(SORGENTE, "arkanoid2_palette.h")))
    print("[verifica] %d confronti su %d identici" % (ok, tot))
    return ok == tot


# ------------------------------------------------------------------------ main
def main():
    modo = sys.argv[1] if len(sys.argv) > 1 else ""
    print("[arkanoid2] set arknoid2b, da %s" % ZIP)
    d = costruisci()
    controlla_reset(d["main"], d["sub"])
    if modo == "--verifica":
        sys.exit(0 if verifica(d) else 1)
    os.makedirs(OUT_DIR, exist_ok=True)
    scrivi_byte(os.path.join(OUT_DIR, "arkanoid2_rom_main.h"), "arkanoid2_rom_main",
                d["main"], nota="boot.11c - Z80 principale (0x0000-0x7FFF fissi, 0x8000+ a banchi).")
    scrivi_byte(os.path.join(OUT_DIR, "arkanoid2_rom_sub.h"), "arkanoid2_rom_sub",
                d["sub"], nota="b08_13.3e - Z80 sonoro/I-O (0x0000-0x7FFF fissi, 0x8000+ a banchi).")
    scrivi_byte(os.path.join(OUT_DIR, "arkanoid2_gfx.h"), "arkanoid2_gfx", d["gfx"],
                nota="4096 tile 16x16 gia' decodificati, UN BYTE PER PIXEL (0..15).")
    scrivi_word(os.path.join(OUT_DIR, "arkanoid2_palette.h"), "arkanoid2_palette",
                d["pal_nat"],
                nota="512 colori RGB565 NATIVI (niente byte-swap: il pannello e' DSI).")
    print("[arkanoid2] fatto.")

if __name__ == "__main__":
    main()

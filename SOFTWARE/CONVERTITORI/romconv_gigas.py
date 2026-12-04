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
# romconv_gigas.py -- GIGAS (Sega / Nihon System, 1986) -> microSD
#
# Set ROM: **gigasb**, il bootleg. Non e' una scelta di comodo: il parent
# `gigas` ha il programma cifrato dal modulo **MC-8123 (317-5002)** e vuole la
# chiave; il bootleg ha lo stesso gioco con le ROM gia' in chiaro, e MAME lo
# fa girare con la STESSA `machine_config` del parent (`gigas`), cambiando solo
# l'`init`. Le 14 ROM della zip sono state verificate una per una (dimensione +
# CRC32) contro ROM_START(gigasb) di src/mame/misc/freekick.cpp: 14 su 14.
#
# ⭐ TUTTO VA SULLA SD, niente in flash: /sdcard/gigas/*.bin (193,5 KB).
#
# ============================================================================
# L'HARDWARE, LETTO ALLA FONTE (src/mame/misc/freekick.cpp, master)
# ============================================================================
#   void base_state::base(machine_config &config) {
#       Z80(config, m_maincpu, XTAL(12'000'000) / 4);                   // 3 MHz
#       m_maincpu->set_periodic_int(FUNC(base_state::irq0_line_hold),
#                                   attotime::from_hz(120));            // IRQ
#       m_outlatch->q_out_cb<4>().set(FUNC(base_state::nmi_enable_w));
#       screen.set_raw(XTAL(12'000'000)/2, 768/2, 0, 512/2, 263, 0+16, 224+16);
#       PALETTE(config, m_palette, palette_device::RGB_444_PROMS, "proms", 0x200);
#       SN76489A(config, "sn1", XTAL(12'000'000) / 4) ... x4             // 3 MHz
#   }
#   GAME( 1986, gigasb, gigas, gigas, gigas, gigas_state, init_gigasb, ROT270, ...)
#
# Cioe': UN Z80 a 3 MHz, QUATTRO SN76489A a 3 MHz, quadro visibile **256x224**
# con le righe che partono dalla **16** (le prime 16 sono blanking), tavolozza
# a 512 voci da 6 PROM, e **ROT270**.
#
# ⛔⛔ Tre numeri del porting SPINNERINO sono SBAGLIATI, e vanno corretti qui:
#   1. il clock del Z80 non e' 3,072 MHz ma 3,000 (12/4);
#   2. il clock degli SN76489A non e' implicito 4,224 MHz (`sn_inc=11` a 24 kHz)
#      ma 3,000 MHz -- il passo giusto sta in gigas.cpp, scritto come FORMULA;
#   3. l'IRQ a 120 Hz e' `irq0_line_hold`, cioe' la linea si TIENE alzata
#      finche' non viene servita ([[feedback_irq_di_livello_non_si_scarta]]).
# Nessuno dei tre tocca questo script: sono scritti qui perche' e' il posto
# dove si e' letta la fonte.
#
# ============================================================================
# ⭐ PERCHE' I FILE SONO NELL'ORDINE DELLA *REGIONE*, non "un file per piano"
# ============================================================================
# Il porting SPINNERINO spezza la grafica in sei header gia' assegnati ai piani
# (`_p0`, `_p1`, `_p2`). Qui invece `tiles.bin` e `sprites.bin` sono la REGIONE
# di MAME copiata tale e quale, e a scegliere i piani ci pensa il blitter con
# gli stessi `RGN_FRAC` del driver:
#
#   static const gfx_layout spritelayout = { 16,16, RGN_FRAC(1,3), 3,
#       { RGN_FRAC(0,3), RGN_FRAC(2,3), RGN_FRAC(1,3) }, ... };
#   GFXDECODE_ENTRY( "tiles",   0, gfx_8x8x3_planar, 0x000, 32 )
#   GFXDECODE_ENTRY( "sprites", 0, spritelayout,     0x100, 32 )
#
# cioe' per gli sprite plane[0]=+0x0000, plane[1]=+0x8000, plane[2]=+0x4000
# (i file nella regione stanno in ordine g-1, g-3, g-2!), e per i tile
# plane[k] = +k*0x4000. Cosi' **l'ordine dei piani esiste in UN posto solo** e
# si legge accanto alla citazione del driver, invece di essere congelato nel
# nome di sei file ([[feedback_verify_against_source_not_copy]]).
#
# ⚠️ Non e' un dettaglio di stile: sul porting SPINNERINO tile e sprite usano
# ordini di piano OPPOSTI (`p0` LSB per i tile, `p0` MSB per gli sprite), il
# che non puo' essere giusto per tutti e due. Lo decide il confronto con lo
# screenshot di MAME, non questo file.
#
# ============================================================================
# LA TAVOLOZZA: 6 PROM da 256 byte, e la formula e' quella di OGGI
# ============================================================================
# La regione "proms" e' lunga 0x600 e MAME la carica cosi':
#     1.pr @0x000  6.pr @0x100  5.pr @0x200  4.pr @0x300  2.pr @0x400  3.pr @0x500
# e `palette_init_rgb_444_proms` (src/emu/emupal.cpp, letto e non riassunto)
# legge, per i da 0 a 0x1FF:
#     R = colors[i]   G = colors[i + 0x200]   B = colors[i + 0x400]
#     componente = 0x0e*bit0 + 0x1f*bit1 + 0x43*bit2 + 0x8f*bit3
# (i pesi dei resistori da 2,2k / 1k / 470 / 220 ohm).
# Quindi R = 1.pr+6.pr, G = 5.pr+4.pr, B = 2.pr+3.pr.
#
# ⭐ `proms.bin` viaggia **GREZZA**, 1.536 byte: la tavolozza la costruisce
# `gigas.cpp` all'avvio, dove la formula sta accanto alla riga del driver da cui
# viene. Cosi' non c'e' nessun numero "cotto" in un file binario che poi nessuno
# sa piu' da dove esca.
# ⛔ E i colori NON vanno byte-swapped: l'header di SPINNERINO lo e', perche'
# quel progetto ha un display SPI; il pannello DSI del CABINATONE li vuole
# NATIVI. E' la trappola gia' pagata su 1942, Bomb Jack, Burnin' Rubber,
# Nibbler e Arkanoid.
#
# ============================================================================
# USO
# ============================================================================
#   python romconv_gigas.py                    scrive DA COPIARE SU SD\gigas\
#   python romconv_gigas.py --verifica         non scrive: confronta con la SD
#   python romconv_gigas.py --contro-sorgente "<...>\SPINNERINO\machines\gigas"
#                                              non scrive: rigenera i SETTE
#                                              header del porting che GIRA e li
#                                              confronta valore per valore
#
# L'ultimo e' quello che sostituisce un flash: se questo script riproduce
# byte per byte i dati del porting collaudato, allora la zip e' il set giusto e
# ogni passaggio di ricostruzione e' trascritto bene.
# ============================================================================
import sys
import zipfile
import binascii
import re

OUT_DIR = _os.path.join("DA COPIARE SU SD", "gigas")

# ROM_START( gigasb ) -- nome nella zip dell'utente, dimensione, CRC32.
# ⚠️ Nella zip i nomi sono quelli CORTI (g-1 .. g-8): MAME oggi li chiama
# g-1.3t, g-7.r8 eccetera. Si accettano tutti e due, e a decidere e' il CRC.
ROMS = {
    "g-7":  (0x8000,  0xDAF4E88D),
    "g-8":  (0x10000, 0x4AB4C1F1),
    "g-4":  (0x4000,  0x8ED78981),
    "g-5":  (0x4000,  0x0645EC2D),
    "g-6":  (0x4000,  0x99E9CB27),
    "g-1":  (0x4000,  0xD78FAE6E),
    "g-2":  (0x4000,  0x3A46E354),
    "g-3":  (0x4000,  0x37DF4A4C),
    "1.pr": (0x100,   0xA784E71F),
    "2.pr": (0x100,   0x5796CC4A),
    "3.pr": (0x100,   0x28B5EE4C),
    "4.pr": (0x100,   0xFE201A4E),
    "5.pr": (0x100,   0x4EDFF5BD),
    "6.pr": (0x100,   0x376DF30C),
}


def leggi(zf, nome):
    """Prende una ROM dalla zip accettando sia 'g-7' sia 'g-7.r8', e CONTROLLA
    dimensione e CRC32. Un file che c'e' ma e' di un altro set e' il difetto
    che poi si presenta come 'header quasi giusto'."""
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


def build_code(g7, g8):
    """Regione "maincpu", 2*0xc000 = 0x18000 byte, montata con i ROM_CONTINUE
    di MAME:
        ROM_LOAD( "g-7.r8", 0x0c000, 0x4000 )   ROM_CONTINUE( 0x00000, 0x4000 )
        ROM_LOAD( "g-8.t8", 0x10000, 0x8000 )   ROM_CONTINUE( 0x04000, 0x8000 )
    ⭐ La meta' alta (0x0C000..0x17FFF) e' il codice che il Z80 vede come
    OPCODE, la meta' bassa e' quello che vede come DATI: e' la doppia mappa di
    `init_gigasb`, non una stranezza dell'assemblaggio."""
    rom = bytearray(0x18000)
    rom[0x0C000:0x10000] = g7[0x0000:0x4000]
    rom[0x00000:0x04000] = g7[0x4000:0x8000]
    rom[0x10000:0x18000] = g8[0x0000:0x8000]
    rom[0x04000:0x0C000] = g8[0x8000:0x10000]
    return bytes(rom)


def pal_componente(nibble):
    """palette_init_rgb_444_proms di src/emu/emupal.cpp, verbatim."""
    b0 = (nibble >> 0) & 1
    b1 = (nibble >> 1) & 1
    b2 = (nibble >> 2) & 1
    b3 = (nibble >> 3) & 1
    return 0x0E * b0 + 0x1F * b1 + 0x43 * b2 + 0x8F * b3


def build_palette(proms, byteswap):
    """Le 512 voci RGB565 a partire dalla regione "proms" grezza.
    Serve solo al confronto con l'header di SPINNERINO: sulla SD ci va la
    regione grezza e la tavolozza la costruisce gigas.cpp."""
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
    r = {}
    for nome in ROMS:
        r[nome] = leggi(zf, nome)
    print("  ROM verificate: %d su %d (dimensione + CRC32)" % (len(r), len(ROMS)))

    code = build_code(r["g-7"], r["g-8"])
    # regione "tiles": g-4 @0x0000, g-5 @0x4000, g-6 @0x8000
    tiles = r["g-4"] + r["g-5"] + r["g-6"]
    # regione "sprites": g-1 @0x0000, g-3 @0x4000, g-2 @0x8000  <- NON g-1,g-2,g-3
    sprites = r["g-1"] + r["g-3"] + r["g-2"]
    # regione "proms": 1,6,5,4,2,3
    proms = (r["1.pr"] + r["6.pr"] + r["5.pr"]
             + r["4.pr"] + r["2.pr"] + r["3.pr"])

    return {"code.bin":    code,
            "tiles.bin":   tiles,
            "sprites.bin": sprites,
            "proms.bin":   proms}


# ----------------------------------------------------------------------------
# --contro-sorgente: rigenera i SETTE header del porting SPINNERINO e li
# confronta valore per valore. E' la prova che sostituisce un flash.
# ----------------------------------------------------------------------------
def valori_header(path):
    """Tutti i letterali esadecimali dopo la prima graffa. Funziona sia sugli
    header a byte (0xAB) sia su quello della tavolozza (0xABCD)."""
    testo = open(path, "r", errors="replace").read()
    i = testo.find("{")
    if i < 0:
        raise SystemExit("ERRORE: '%s' non sembra un header di dati." % path)
    return [int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]+)", testo[i:])]


def contro_sorgente(zip_path, dir_sorgente):
    zf = zipfile.ZipFile(zip_path)
    r = {nome: leggi(zf, nome) for nome in ROMS}
    code = build_code(r["g-7"], r["g-8"])
    proms = (r["1.pr"] + r["6.pr"] + r["5.pr"]
             + r["4.pr"] + r["2.pr"] + r["3.pr"])

    # ⚠️ La tavolozza di SPINNERINO e' BYTE-SWAPPED (display SPI). Rimettendo
    # lo scambio si prova che quella e' l'UNICA differenza fra le due copie.
    attesi = [
        ("gigas_rom_cpu.h",      list(code)),
        ("gigas_gfx_tile_p0.h",  list(r["g-4"])),
        ("gigas_gfx_tile_p1.h",  list(r["g-5"])),
        ("gigas_gfx_tile_p2.h",  list(r["g-6"])),
        ("gigas_gfx_spr_p0.h",   list(r["g-1"])),
        ("gigas_gfx_spr_p1.h",   list(r["g-2"])),
        ("gigas_gfx_spr_p2.h",   list(r["g-3"])),
        ("gigas_palette.h",      build_palette(proms, byteswap=True)),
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
                             "machines/gigas del porting SPINNERINO.")
        dir_sorgente = args[i + 1]
        del args[i:i + 2]
    args = [a for a in args if not a.startswith("--")]
    zip_path = args[0] if args else _os.path.join("ROMS", "gigasb.zip")

    if not _os.path.isfile(zip_path):
        raise SystemExit("ERRORE: non trovo '%s'." % zip_path)

    print("GIGAS (Sega / Nihon System 1986) - set 'gigasb' (bootleg)")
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
    print("Copiare la cartella 'gigas' nella radice della microSD.")
    return 0


if __name__ == "__main__":
    sys.exit(main())

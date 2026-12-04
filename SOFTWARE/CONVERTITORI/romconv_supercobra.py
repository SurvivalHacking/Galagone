#!/usr/bin/env python3

# --- ancoraggio alla RADICE DEL PROGETTO ------------------------------------
# Come tutti gli script di questo progetto: ne esiste una copia in
# "ROM CONVERTER PY/" e deve funzionare da entrambe le posizioni
# ([[feedback_python_converters]]).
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
# romconv_supercobra.py - SUPER COBRA (Konami 1981, set MAME `scobra`):
#                         da `ROMS/scobra.zip` ai file .bin per la microSD.
#
# Driver di riferimento: `src/mame/galaxian/galaxian.cpp` (MAME di oggi), riga
#     GAME( 1981, scobra, 0, scobra, scobra, galaxian_state, init_scobra,
#           ROT90, "Konami", "Super Cobra", MACHINE_SUPPORTS_SAVE )
# ROM_START e CRC copiati riga per riga dalla fonte, non dedotti.
#
# ⭐ I DATI VANNO SULLA microSD (richiesta dell'utente), non in flash: qui non
#    si scrivono header PROGMEM ma cinque `.bin` in `DA COPIARE SU SD/scobra/`,
#    che `supercobra.cpp` legge con `sd_read_exact()`. Stessa scelta di DONKEY
#    KONG, POPEYE e GOLDEN AXE.
#
# ⭐⭐ COME SI VERIFICA (e perche' vale un flash):
#     python romconv_supercobra.py --verifica
# non scrive niente: ricostruisce dagli stessi dati gli header del porting
# **SPINNERINO PLUS**, che gira su hardware vero, e li confronta VALORE PER
# VALORE. Un solo confronto prova TRE cose insieme: che la zip e' il set
# giusto, che ogni passaggio di decodifica e' trascritto bene, e che i byte che
# finiranno sulla SD del CABINATONE sono quelli gia' visti girare
# ([[feedback_verify_against_source_not_copy]]).
#
# ⛔⛔ UNA sola tabella non puo' essere identica, ed e' dichiarato:
#   · la TAVOLOZZA. Su SPINNERINO i valori RGB565 sono **BYTE-SWAPPED** (quel
#     progetto scrive su un display SPI); il pannello DSI del CABINATONE li
#     vuole NATIVI. E' la prima delle tre trappole di ogni porting nuovo, gia'
#     pagata su 1942, Bomb Jack, Burnin' Rubber, Nibbler e Frogger.
#     ⭐ In piu' cambiano i PESI dei resistori: il converter di galagino usa
#     0x21/0x47/0x97 e 0x4F/0xA8, che sono i pesi di un MAME vecchio. Qui si
#     usano quelli di OGGI, calcolati come `galaxian_v.cpp::galaxian_palette`
#     -> `compute_resistor_weights(0, RGB_MAXIMUM=224, -1.0, {1000,470,220},
#     pull-down 470)`: **29/62/133** per R e G, **69/148** per il blu. Sono gli
#     stessi gia' usati da `romconv_frogger.py`, che e' lo stesso hardware.
#     ⭐ La verifica c'e' lo stesso ed e' piu' forte di un confronto diretto: si
#     RIAPPLICANO i pesi vecchi PIU' lo scambio e si confronta con SPINNERINO.
#     Se combacia, la decodifica dalla PROM e' identica e le uniche due
#     differenze sono quelle volute, isolate una alla volta.
#
# ⚠️ Il logo del menu NON si genera da qui: lo fa `convert_supercobra_logo.py`
#    (decodifica il logo 224x96 del porting SPINNERINO) e poi
#    `make_arcade_logos.py` -> `DA COPIARE SU SD/arcade/scobra.scr`.
# ============================================================================
import os
import re
import sys
import struct
import zipfile
import binascii

ZIP     = os.path.join("ROMS", "scobra.zip")
OUT_DIR = os.path.join("DA COPIARE SU SD", "scobra")
SPIN    = os.path.join("..", "SPINNERINO PLUS WIFI", "BACKUP SPINNERINO PLUS",
                       "SPINNERINO", "machines", "supercobra")

VERIFICA = "--verifica" in sys.argv

# ---------------------------------------------------------------- ROM_START
# src/mame/galaxian/galaxian.cpp, ROM_START( scobra ). (nome, dimensione, CRC32)
MAINCPU = [("epr1265.2c", 0x1000, 0xA0744B3F),
           ("2e",         0x1000, 0x8E7245CD),
           ("epr1267.2f", 0x1000, 0x47A4E6FB),
           ("2h",         0x1000, 0x7244F21C),
           ("epr1269.2j", 0x1000, 0xE1F8A801),
           ("2l",         0x1000, 0xD52AFFDE)]
AUDIOCPU = [("5c", 0x0800, 0xD4346959),
            ("5d", 0x0800, 0xCC025D95),
            ("5e", 0x0800, 0x1628C53F)]
# ⚠️ L'ordine e' quello di MAME: `epr1274.5h` a 0x0000 (piano 0) e `epr1273.5f`
# a 0x0800 (piano 1). E' anche quello che il converter di SPINNERINO passa ai
# suoi decodificatori — `convert_tiles(rom_5h, rom_5f)` — quindi le due strade
# concordano; la verifica lo prova invece di darlo per buono.
GFX  = [("epr1274.5h", 0x0800, 0x64D113B4),
        ("epr1273.5f", 0x0800, 0xA96316D3)]
PROM = ("82s123.6e", 0x0020, 0x9B87F90D)

# Dimensioni delle regioni, come le vede il firmware.
MAIN_SIZE  = 0x6000     # 24 KB di programma (6 x 4 KB)
AUDIO_SIZE = 0x2000     # 8 KB, di cui usati 0x1800 — il resto e' 0xFF
NUM_TILES  = 256
NUM_SPRITE = 64


def leggi(z, nome, ln, crc):
    try:
        d = z.read(nome)
    except KeyError:
        sys.exit("ERRORE: manca %s dentro %s" % (nome, ZIP))
    if len(d) != ln:
        sys.exit("ERRORE: %s e' %d byte, ne servono %d" % (nome, len(d), ln))
    c = binascii.crc32(d) & 0xFFFFFFFF
    if c != crc:
        sys.exit("ERRORE: %s ha CRC %08X, atteso %08X (set sbagliato)"
                 % (nome, c, crc))
    return d


# ================================================================ caratteri
# Trascritto da `parse_chr_2` + `dump_chr` (galagino, e identico nel converter
# di SPINNERINO). Due ROM da 2 KB, un piano di bit ciascuno.
def parse_chr_2(d0, d1):
    car = []
    for y in range(8):
        riga = []
        for x in range(8):
            c0 = 1 if d0[7 - x] & (0x80 >> y) else 0
            c1 = 2 if d1[7 - x] & (0x80 >> y) else 0
            riga.append(c0 + c1)
        car.append(riga)
    return car


def dump_chr(car):
    out = []
    for y in range(8):
        v = 0
        for x in range(8):
            v = (v >> 2) + (car[y][x] << (16 - 2))
        out.append(v)
    return out


def genera_tilemap(p0, p1):
    return [dump_chr(parse_chr_2(p0[8 * t:8 * (t + 1)], p1[8 * t:8 * (t + 1)]))
            for t in range(NUM_TILES)]


# ================================================================== sprite
# `parse_sprite_galaxian` + `dump_sprite`. ⚠️ NIENTE scambio D0/D1: quello e'
# una particolarita' di FROGGER (`init_frogger` -> `decode_frogger_gfx`), e
# `init_scobra` non fa nessuna decodifica della grafica.
def parse_sprite_galaxian(d0, d1):
    spr = []
    for y in range(16):
        riga = []
        for x in range(16):
            ym = (y & 7) | ((x & 8) ^ 8)
            xm = (x & 7) | (y & 8)
            idx = (xm ^ 7) + ((ym & 8) << 1)
            bit = 0x80 >> (ym & 7)
            c0 = 1 if d0[idx] & bit else 0
            c1 = 2 if d1[idx] & bit else 0
            riga.append(c0 + c1)
        spr.append(riga)
    return spr


def dump_sprite(s, flip_x, flip_y):
    out = []
    for y in (range(16) if not flip_y else reversed(range(16))):
        v = 0
        for x in range(16):
            if not flip_x:
                v = (v >> 2) + (s[y][x] << (32 - 2))
            else:
                v = (v << 2) + s[y][x]
        out.append(v)
    return out


def genera_spritemap(p0, p1):
    """Ritorna i QUATTRO orientamenti, nell'ordine di galagino:
       0 = dritto, 1 = specchiato in Y, 2 = in X, 3 = tutti e due."""
    base = [parse_sprite_galaxian(p0[32 * s:32 * (s + 1)], p1[32 * s:32 * (s + 1)])
            for s in range(NUM_SPRITE)]
    out = []
    for fx, fy in ((False, False), (False, True), (True, False), (True, True)):
        out.append([dump_sprite(s, fx, fy) for s in base])
    return out


# =============================================================== tavolozza
# La PROM ha 32 voci a 8 bit nel formato bbgggrrr.
RGB_MAXIMUM = 224.0


def _pesi(res, pulldown):
    g = [1.0 / r for r in res]
    tot = sum(g) + (1.0 / pulldown if pulldown else 0.0)
    return [x / tot for x in g]


_RG = _pesi([1000, 470, 220], 470)
_BL = _pesi([470, 220], 470)
_SCALA = RGB_MAXIMUM / sum(_RG)        # scaler = -1.0: normalizza sul massimo
RW = [w * _SCALA for w in _RG]         # -> 29, 62, 133   (somma 224)
BW = [w * _SCALA for w in _BL]         # -> 69, 148       (somma 217)


def prom_a_rgb565(c, swap, pesi="mame"):
    if pesi == "galagino":
        # i pesi del converter di partenza: quelli di un MAME piu' vecchio
        r8 = 0x21 * ((c >> 0) & 1) + 0x47 * ((c >> 1) & 1) + 0x97 * ((c >> 2) & 1)
        g8 = 0x21 * ((c >> 3) & 1) + 0x47 * ((c >> 4) & 1) + 0x97 * ((c >> 5) & 1)
        b8 = 0x4F * ((c >> 6) & 1) + 0xA8 * ((c >> 7) & 1)
        v = (((r8 >> 3) & 0x1F) << 11) | (((g8 >> 2) & 0x3F) << 5) | ((b8 >> 3) & 0x1F)
    else:
        # MAME di oggi: combine_weights = int(somma + 0.5) su 8 bit, poi RGB565
        r8 = int(sum(RW[i] for i in range(3) if (c >> i) & 1) + 0.5)
        g8 = int(sum(RW[i] for i in range(3) if (c >> (3 + i)) & 1) + 0.5)
        b8 = int(sum(BW[i] for i in range(2) if (c >> (6 + i)) & 1) + 0.5)
        v = ((r8 * 31 // 255) << 11) + ((g8 * 63 // 255) << 5) + (b8 * 31 // 255)
    if swap:
        v = ((v & 0xFF00) >> 8) + ((v & 0xFF) << 8)
    return v


def genera_cmap(prom, swap, pesi="mame"):
    return [prom_a_rgb565(c, swap, pesi) for c in prom]


# --------------------------------------------------- confronto con SPINNERINO
def valori(txt):
    """Tutti i letterali numerici dentro le graffe, in ordine. Si confrontano i
    VALORI, non il testo: gli header di SPINNERINO hanno un'impaginazione
    diversa e sono a CRLF ([[feedback_python_converters]])."""
    corpo = txt[txt.find("{"):]
    corpo = re.sub(r"/\*.*?\*/", " ", corpo, flags=re.S)
    corpo = re.sub(r"//[^\n]*", " ", corpo)
    return [int(t, 0) for t in
            re.findall(r"0[xX][0-9a-fA-F]+|(?<![\w.])\d+(?![\w.])", corpo)]


def confronta(nome, miei, file_spin):
    p = os.path.join(SPIN, file_spin)
    if not os.path.isfile(p):
        print("  %-38s SPINNERINO non trovato, salto" % nome)
        return None
    loro = valori(open(p, "r", encoding="utf-8", errors="replace").read())
    if len(miei) != len(loro):
        print("  %-38s DIVERSO: %d valori contro %d" % (nome, len(miei), len(loro)))
        return False
    diff = [k for k in range(len(miei)) if miei[k] != loro[k]]
    if diff:
        print("  %-38s DIVERSO: %d valori su %d (primo all'indice %d: %s vs %s)"
              % (nome, len(diff), len(miei), diff[0],
                 hex(miei[diff[0]]), hex(loro[diff[0]])))
        return False
    print("  %-38s IDENTICO (%d valori)" % (nome, len(miei)))
    return True


# --------------------------------------------------------------------- main
def main():
    if not os.path.isfile(ZIP):
        sys.exit("ERRORE: manca %s" % ZIP)
    z = zipfile.ZipFile(ZIP)

    main_cpu = b"".join(leggi(z, n, l, c) for n, l, c in MAINCPU)      # 0x6000
    audio    = b"".join(leggi(z, n, l, c) for n, l, c in AUDIOCPU)     # 0x1800
    audio   += b"\xFF" * (AUDIO_SIZE - len(audio))                     # -> 0x2000
    p0   = leggi(z, *GFX[0])                                           # epr1274.5h
    p1   = leggi(z, *GFX[1])                                           # epr1273.5f
    prom = leggi(z, *PROM)                                             # 32 byte

    tiles   = genera_tilemap(p0, p1)                    # 256 x 8   uint16
    sprites = genera_spritemap(p0, p1)                  # 4 x 64 x 16 uint32
    cmap    = genera_cmap(prom, swap=False, pesi="mame")   # 32       uint16

    # ---- la verifica contro il porting che GIRA ----------------------------
    print("Confronto con il porting SPINNERINO PLUS (che gira su hardware):")
    ok = True
    ok &= confronta("supercobra_main_rom.h", list(main_cpu),
                    "supercobra_main_rom.h") is not False
    ok &= confronta("supercobra_audio_rom.h", list(audio),
                    "supercobra_audio_rom.h") is not False
    ok &= confronta("supercobra_tilemap.h", [v for t in tiles for v in t],
                    "supercobra_tilemap.h") is not False
    ok &= confronta("supercobra_spritemap.h",
                    [v for orient in sprites for s in orient for v in s],
                    "supercobra_spritemap.h") is not False
    # ⭐ la tavolozza si confronta rimettendo i pesi vecchi E lo scambio: se i 32
    #    valori combaciano, la decodifica dalla PROM e' identica e le uniche
    #    differenze sono le due volute.
    ok &= confronta("supercobra_cmap.h (pesi galagino + scambio)",
                    genera_cmap(prom, swap=True, pesi="galagino"),
                    "supercobra_cmap.h") is not False

    if VERIFICA:
        print("\n--verifica: nessun file scritto.")
        return 0 if ok else 1

    # ---- i cinque .bin per la microSD --------------------------------------
    os.makedirs(OUT_DIR, exist_ok=True)
    da_scrivere = [
        ("rom1.bin",    main_cpu),
        ("rom2.bin",    audio),
        ("tiles.bin",   struct.pack("<%dH" % (NUM_TILES * 8),
                                    *[v for t in tiles for v in t])),
        ("sprites.bin", struct.pack("<%dI" % (4 * NUM_SPRITE * 16),
                                    *[v for o in sprites for s in o for v in s])),
        ("cmap.bin",    struct.pack("<32H", *cmap)),
    ]
    print()
    tot = 0
    for nome, dati in da_scrivere:
        p = os.path.join(OUT_DIR, nome)
        open(p, "wb").write(dati)
        tot += len(dati)
        print("scritto %s (%d byte)" % (p, len(dati)))
    print("totale sulla SD: %d byte (%.1f KB)" % (tot, tot / 1024.0))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())

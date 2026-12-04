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
# romconv_commando.py — da `ROMS/commando.zip` agli header di COMMANDO
# (Capcom 1985, driver MAME `src/mame/capcom/commando.cpp`).
#
# ⭐⭐ COME SI VERIFICA: con `--verifica` non scrive niente e confronta i VALORI
# che produce con quelli degli header gia' nel progetto — che sono la copia di
# `BACKUP SPINNERINO PLUS\SPINNERINO\machines\commando\`, cioe' del porting
# **che gira su hardware** ([[feedback_verify_against_source_not_copy]]).
# Un solo confronto prova tre cose insieme: che la zip in ROMS/ e' il set
# giusto, che ogni passaggio di decodifica e' trascritto bene, e che i dati nel
# firmware sono davvero quelli che l'utente ha gia' visto funzionare.
# ⚠️ Si confrontano i NUMERI, non il testo: gli header di SPINNERINO hanno una
# loro intestazione e vanno a capo ogni 16 (o 8) valori.
#
# LE COSE CHE NON SI INDOVINANO
# 1. **Gli opcode sono CIFRATI** (bitswap Capcom) e servono DUE immagini della
#    stessa ROM: `commando_rom_cpu1` per i dati e `commando_rom_cpu1_op` per il
#    fetch. Il primo byte NON e' cifrato (MAME `init_commando`).
# 2. Le tre famiglie di grafica hanno **rotazioni DIVERSE** nei dati:
#    caratteri e sprite ruotati di 90 in senso ANTIorario, i tile 16x16 di 90 in
#    senso ORARIO. Non e' un capriccio: i tre blitter di `commando.cpp` leggono
#    i dati in modi diversi (quello dei tile ricampiona `riga = px`, gli altri
#    no). E' la stessa trappola gia' pagata su Bomb Jack, dove i caratteri erano
#    pre-ruotati e sfondo e sprite no.
# 3. Gli sprite sono memorizzati **quattro volte**, una per combinazione di
#    ribaltamento (4 x 768), e il ribaltamento si applica **DOPO** la rotazione:
#    e' per questo che in `commando.cpp` il flip ORIZZONTALE del gioco diventa
#    il bit 1 (verticale) dell'orientamento e viceversa.
# 4. La tavolozza sta in tre PROM da 256 x 4 bit con i pesi delle resistenze
#    **0x0E / 0x1F / 0x43 / 0x8F**, e le tre cmap partono da indici diversi:
#    tile 0, sprite 128, caratteri 192.
# 5. ⛔⛔ I colori escono **BYTE-SWAPPED**, come su tutti gli header che vengono
#    da SPINNERINO (display SPI). Si LASCIANO cosi': il pannello DSI li
#    raddrizza a valle con la macro `COL()` di `commando.cpp`, esattamente come
#    fanno 1942, Time Pilot, Galaga, MotoRace e Pac-Man. Cambiarli qui
#    romperebbe il confronto con gli header che girano.
#
# USO:  python romconv_commando.py            (rigenera gli header)
#       python romconv_commando.py --verifica (non scrive: confronta e basta)
# ============================================================================
import os, re, sys, zipfile

VERIFICA = "--verifica" in sys.argv

ZIP = _os.path.join("ROMS", "commando.zip")
OUT = _os.path.join("machines", "commando")

# nome nella zip -> dimensione attesa (MAME ROM_START(commando))
ATTESI = {
    "cm04.9m": 32768, "cm03.8m": 16384,          # CPU principale (48 KB)
    "cm02.9f": 16384,                            # CPU sonora
    "vt01.5d": 16384,                            # caratteri 8x8 2 piani
    "vt11.5a": 16384, "vt12.6a": 16384, "vt13.7a": 16384,   # tile 16x16 3 piani
    "vt14.8a": 16384, "vt15.9a": 16384, "vt16.10a": 16384,
    "vt05.7e": 16384, "vt06.8e": 16384, "vt07.9e": 16384,   # sprite 16x16 4 piani
    "vt08.7h": 16384, "vt09.8h": 16384, "vt10.9h": 16384,
    "vtb1.1d": 256, "vtb2.2d": 256, "vtb3.3d": 256,         # PROM rosso/verde/blu
}

if not _os.path.exists(ZIP):
    sys.exit("ERRORE: manca %s" % ZIP)
z = zipfile.ZipFile(ZIP)
dentro = {n.lower(): n for n in z.namelist()}
manca = [n for n in ATTESI if n.lower() not in dentro]
if manca:
    sys.exit("ERRORE: nella zip mancano: %s" % ", ".join(sorted(manca)))


def load(nome):
    d = z.read(dentro[nome.lower()])
    if len(d) != ATTESI[nome]:
        sys.exit("ERRORE: %s e' %d byte, ne servono %d" % (nome, len(d), ATTESI[nome]))
    return d


print("%s: %d file, dimensioni verificate" % (ZIP, len(ATTESI)))

# ======================================================== 1. le due CPU Z80
cpu1 = load("cm04.9m") + load("cm03.8m")          # 0x0000-0xBFFF
cpu2 = load("cm02.9f")                            # 0x0000-0x3FFF

# ⭐ Prova indipendente che la zip sia il set giusto: il Z80 principale parte da
# 0x0000 e li' MAME dice che il primo byte NON e' cifrato. La ROM comincia con
# `3E 04` = LD A,4 — un avvio plausibile. Se fosse 0xFF non sarebbe codice.
if cpu1[0] == 0xFF or cpu2[0] == 0xFF:
    sys.exit("ERRORE: una delle due ROM comincia con FF: la zip non e' il set giusto.")

# ---- opcode decifrati (MAME init_commando, trascritto riga per riga) --------
#   m_decrypted_opcodes[0] = rom[0];                       // il primo NON e' cifrato
#   m_decrypted_opcodes[A] = (src & 0x11) | ((src & 0xe0) >> 4) | ((src & 0x0e) << 4);
op = bytearray(len(cpu1))
op[0] = cpu1[0]
for a in range(1, len(cpu1)):
    s = cpu1[a]
    op[a] = (s & 0x11) | ((s & 0xE0) >> 4) | ((s & 0x0E) << 4)
op = bytes(op)
print("  CPU principale %d B (+ %d B di opcode decifrati), CPU sonora %d B"
      % (len(cpu1), len(op), len(cpu2)))


# ======================================================== 2. decodifica grafica
def get_bit(rom, bit_offset):
    bi = bit_offset >> 3
    if bi >= len(rom):
        return 0
    return 1 if (rom[bi] & (0x80 >> (bit_offset & 7))) else 0


def decode_gfx(rom, num_tiles, width, height, planes_bit, xoffs, yoffs, stride_bits):
    """La `gfx_layout` di MAME messa in Python: per ogni pixel si pescano i bit
    dei piani agli scostamenti dichiarati. Il piano ELENCATO PER PRIMO e' il bit
    PIU' ALTO del pixel."""
    nplanes = len(planes_bit)
    tiles = []
    for t in range(num_tiles):
        base = t * stride_bits
        rows = []
        for y in range(height):
            row = []
            for x in range(width):
                pix = 0
                for p_idx, p_off in enumerate(planes_bit):
                    if get_bit(rom, base + yoffs[y] + xoffs[x] + p_off):
                        pix |= 1 << (nplanes - 1 - p_idx)
                row.append(pix)
            rows.append(row)
        tiles.append(rows)
    return tiles


def rotate_ccw(tile):
    N = len(tile)
    return [[tile[x][N - 1 - y] for x in range(N)] for y in range(N)]


def rotate_cw(tile):
    N = len(tile)
    return [[tile[N - 1 - x][y] for x in range(N)] for y in range(N)]


def pack_char_2bpp(tile):
    """8 pixel a 2 bit in una ushort, il pixel 0 nei bit bassi."""
    out = []
    for row in tile:
        v = 0
        for x, p in enumerate(row):
            v |= (p & 3) << (2 * x)
        out.append(v & 0xFFFF)
    return out


def pack_tile_4bpp(tile):
    """16 pixel a 4 bit in due ulong: i primi 8 in `lo`, gli altri 8 in `hi`."""
    out = []
    for row in tile:
        lo = hi = 0
        for x in range(8):
            lo |= (row[x] & 0x0F) << (4 * x)
        for x in range(8):
            hi |= (row[x + 8] & 0x0F) << (4 * x)
        out.append((lo & 0xFFFFFFFF, hi & 0xFFFFFFFF))
    return out


def sprite_orient(rows, orient):
    """⚠️ Applicato DOPO la rotazione, quindi qui il bit 2 e' il ribaltamento
    VERTICALE nello spazio gia' ruotato e il bit 1 quello ORIZZONTALE. In
    `commando.cpp` il flipx del gioco finisce percio' sul bit 1 e il flipy sul
    bit 0 — non e' uno scambio sbagliato, e' questa rotazione."""
    if orient & 2:
        rows = rows[::-1]
    if orient & 1:
        rows = [row[::-1] for row in rows]
    return rows


# ---- caratteri: 1024 x 8x8, 2 piani ----------------------------------------
chars_rom = load("vt01.5d")
chars = decode_gfx(chars_rom, 1024, 8, 8,
                   [4, 0],                                 # piani
                   [0, 1, 2, 3, 8, 9, 10, 11],             # xoffs
                   [i * 16 for i in range(8)],             # yoffs
                   16 * 8)                                 # stride in bit
charvals = []
for ch in chars:
    charvals += pack_char_2bpp(rotate_ccw(ch))             # ⚠️ ANTIorario
print("  caratteri: 1024 x 8x8 2bpp -> %d ushort" % len(charvals))

# ---- tile di sfondo: 1024 x 16x16, 3 piani ---------------------------------
tile_rom = b"".join(load(n) for n in
                    ("vt11.5a", "vt12.6a", "vt13.7a", "vt14.8a", "vt15.9a", "vt16.10a"))
tpb = len(tile_rom) // 3                                   # byte per piano
tiles = decode_gfx(tile_rom, 1024, 16, 16,
                   [0, tpb * 8, 2 * tpb * 8],
                   [0, 1, 2, 3, 4, 5, 6, 7, 128, 129, 130, 131, 132, 133, 134, 135],
                   [i * 8 for i in range(16)],
                   32 * 8)
tilevals = []
for t in tiles:
    for lo, hi in pack_tile_4bpp(rotate_cw(t)):            # ⚠️ ORARIO
        tilevals.append(lo)
        tilevals.append(hi)
print("  tile: 1024 x 16x16 3bpp -> %d ulong" % len(tilevals))

# ---- sprite: 768 x 16x16, 4 piani, x4 orientamenti -------------------------
spr_rom = b"".join(load(n) for n in
                   ("vt05.7e", "vt06.8e", "vt07.9e", "vt08.7h", "vt09.8h", "vt10.9h"))
shb = (len(spr_rom) // 2) * 8                              # meta' alta, in bit
sprites = decode_gfx(spr_rom, 768, 16, 16,
                     [shb + 4, shb + 0, 4, 0],
                     [0, 1, 2, 3, 8, 9, 10, 11,
                      32 * 8 + 0, 32 * 8 + 1, 32 * 8 + 2, 32 * 8 + 3,
                      33 * 8 + 0, 33 * 8 + 1, 33 * 8 + 2, 33 * 8 + 3],
                     [i * 16 for i in range(16)],
                     64 * 8)
sprvals = []
for orient in range(4):
    for s in sprites:
        for lo, hi in pack_tile_4bpp(sprite_orient(rotate_ccw(s), orient)):
            sprvals.append(lo)
            sprvals.append(hi)
print("  sprite: 4 orientamenti x 768 x 16x16 4bpp -> %d ulong" % len(sprvals))


# ======================================================== 3. tavolozza e cmap
def rgb565swap(r, g, b):
    """⛔ Byte SCAMBIATI: e' il formato del display SPI di SPINNERINO. Si tiene,
    e `commando.cpp` lo raddrizza con COL() per il pannello DSI."""
    val = (((r >> 3) & 0x1F) << 11) | (((g >> 2) & 0x3F) << 5) | ((b >> 3) & 0x1F)
    return ((val & 0xFF) << 8) | ((val >> 8) & 0xFF)


PESI = [0x0E, 0x1F, 0x43, 0x8F]        # le quattro resistenze di ogni canale

prom_r, prom_g, prom_b = load("vtb1.1d"), load("vtb2.2d"), load("vtb3.3d")
palette = []
for i in range(256):
    r = sum(PESI[b] for b in range(4) if prom_r[i] & (1 << b))
    g = sum(PESI[b] for b in range(4) if prom_g[i] & (1 << b))
    b = sum(PESI[b] for b in range(4) if prom_b[i] & (1 << b))
    palette.append((min(r, 255), min(g, 255), min(b, 255)))


def build_cmap(base, groups, colors):
    out = []
    for g in range(groups):
        for c in range(colors):
            pi = base + g * colors + c
            r, gg, b = palette[pi] if pi < len(palette) else (0, 0, 0)
            out.append(rgb565swap(r, gg, b))
    return out


cmap_chars   = build_cmap(192, 16, 4)
cmap_tiles   = build_cmap(0, 16, 8)
cmap_sprites = build_cmap(128, 4, 16)
print("  tavolozza: 256 colori dalle 3 PROM -> cmap %d/%d/%d"
      % (len(cmap_chars), len(cmap_tiles), len(cmap_sprites)))


# ======================================================== 4. scrittura header
# Stesso impaginato degli header che girano su SPINNERINO: valori DECIMALI,
# 16 per riga (8 per gli ulong, che sono lunghi), suffisso `u` sugli ulong.
def t_byte(sym, dati):
    r = ["// Auto-generato da romconv_commando.py (CABINATONE) - %d byte\n" % len(dati),
         "const unsigned char %s[] = {\n" % sym]
    for i in range(0, len(dati), 16):
        r.append("  " + ",".join(str(b) for b in dati[i:i + 16]) + ",\n")
    r.append("};\n")
    return "".join(r)


def t_ushort(sym, vals):
    r = ["// Auto-generato da romconv_commando.py (CABINATONE) - %d ushort\n" % len(vals),
         "const unsigned short %s[] = {\n" % sym]
    for i in range(0, len(vals), 16):
        r.append("  " + ",".join(str(v) for v in vals[i:i + 16]) + ",\n")
    r.append("};\n")
    return "".join(r)


def t_ulong(sym, vals):
    r = ["// Auto-generato da romconv_commando.py (CABINATONE) - %d ulong\n" % len(vals),
         "const unsigned long %s[] = {\n" % sym]
    for i in range(0, len(vals), 8):
        r.append("  " + ",".join("%du" % v for v in vals[i:i + 8]) + ",\n")
    r.append("};\n")
    return "".join(r)


FILE = [
    ("commando_rom_cpu1.h",    t_byte("commando_rom_cpu1", cpu1)),
    ("commando_rom_cpu1_op.h", t_byte("commando_rom_cpu1_op", op)),
    ("commando_rom_cpu2.h",    t_byte("commando_rom_cpu2", cpu2)),
    ("commando_charmap.h",     t_ushort("commando_charmap", charvals)),
    ("commando_tilemap.h",     t_ulong("commando_tilemap", tilevals)),
    ("commando_spritemap.h",   t_ulong("commando_spritemap", sprvals)),
    ("commando_cmap_chars.h",  t_ushort("commando_cmap_chars", cmap_chars)),
    ("commando_cmap_tiles.h",  t_ushort("commando_cmap_tiles", cmap_tiles)),
    ("commando_cmap_sprites.h", t_ushort("commando_cmap_sprites", cmap_sprites)),
]


def valori(testo):
    """Tutti i numeri DOPO la prima graffa, saltati i commenti. Decimali o
    esadecimali, con o senza il suffisso `u`: si confrontano i VALORI, non
    l'impaginato (gli header di SPINNERINO hanno un'intestazione diversa)."""
    i = testo.find("{")
    corpo = re.sub(r"//[^\n]*", " ", testo[i:])
    corpo = re.sub(r"/\*.*?\*/", " ", corpo, flags=re.S)
    return [int(x, 0) for x in re.findall(r"0[xX][0-9a-fA-F]+|\d+", corpo)]


if VERIFICA:
    uguali = diversi = 0
    for nome, corpo in FILE:
        p = _os.path.join(OUT, nome)
        if not _os.path.exists(p):
            print("  %-26s MANCA nel progetto" % nome)
            diversi += 1
            continue
        mio = valori(corpo)
        suo = valori(open(p, encoding="utf-8", errors="replace").read())
        if mio == suo:
            print("  %-26s IDENTICO all'header del porting che gira (%d valori)"
                  % (nome, len(mio)))
            uguali += 1
        else:
            n = min(len(mio), len(suo))
            primo = next((k for k in range(n) if mio[k] != suo[k]), n)
            print("  %-26s DIVERSO: %d valori contro %d, primo scarto all'indice "
                  "%d (mio %d, suo %d)"
                  % (nome, len(mio), len(suo), primo,
                     mio[primo] if primo < len(mio) else -1,
                     suo[primo] if primo < len(suo) else -1))
            diversi += 1
    print("\n%d identici, %d diversi." % (uguali, diversi))
    sys.exit(1 if diversi else 0)

os.makedirs(OUT, exist_ok=True)
for nome, corpo in FILE:
    with open(_os.path.join(OUT, nome), "w", encoding="utf-8") as f:
        f.write(corpo)
    print("  scritto %s" % nome)
print("\nFatto. Il logo del menu si rifa' con convert_commando_logo.py.")

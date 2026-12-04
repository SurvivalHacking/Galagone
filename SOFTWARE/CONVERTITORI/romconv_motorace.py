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
# romconv_motorace.py — da `ROMS/motorace.zip` agli header PROGMEM di MOTORACE
# USA (Irem 1983, driver MAME `src/mame/irem/travrusa.cpp`).
#
# ⭐⭐ COME SI VERIFICA, senza flashare e senza fidarsi di se stessi
# ([[feedback_verify_against_source_not_copy]]): con `--verifica` lo script NON
# scrive niente e confronta cio' che produce con gli header che stanno gia' nel
# progetto — quelli copiati dal porting **che gira** su SPINNERINO PLUS. Se
# tornano uguali byte per byte, un solo confronto prova TRE cose insieme:
#   1. che `ROMS/motorace.zip` e' il set giusto,
#   2. che ogni passaggio di decodifica qui dentro e' trascritto bene,
#   3. che i dati compilati nel firmware sono davvero quelli collaudati.
#
# ⚠️ Il confronto e' sui VALORI, non sul testo: gli header di SPINNERINO PLUS
# sono stati scritti da una stesura piu' vecchia di questo convertitore e hanno
# un'impaginazione diversa (`motorace_rom[]` senza dimensione, virgole senza
# spazio). Confrontare le stringhe direbbe «diverso» per motivi che non
# riguardano i dati. Su Galaga e Space Invaders l'impaginazione coincideva e li'
# il confronto era testuale.
#
# La catena di conversione, dal driver MAME:
#   - CPU ROM 32 KB: i primi 8 KB (`mr.cpu`) sono CIFRATI — `init_motorace()`
#     rimescola le linee di indirizzo e quelle di dato; gli altri 24 KB in chiaro
#   - ROM sonora `mr10.1a` 4 KB, che sulla scheda M52 sta a 0xF000
#   - tile   8x8   a 3 piani, 1024 pezzi (mr7/mr8/mr9)
#   - sprite 16x16 a 3 piani, 256 pezzi (mr4/mr5/mr6), pre-espansi nelle 4
#     combinazioni di specchio
#   - colori da tre PROM: 128 per i tile, 16 base per gli sprite + una tavola di
#     ricerca da 256 byte. ⛔ Il risultato e' RGB565 **byte-swapped**: e' il
#     formato del display SPI di SPINNERINO. Il pannello DSI del CABINATONE li
#     vuole nativi e li rigira lui, con `COL()` in motorace.cpp — gli header
#     restano identici a quelli del porting che gira, e la differenza sta in una
#     riga sola invece che in 256 valori.
#
# USO:  python romconv_motorace.py            (rigenera gli header)
#       python romconv_motorace.py --verifica (non scrive: confronta e basta)
# ============================================================================
import os, re, sys, zipfile

VERIFICA = "--verifica" in sys.argv

ZIP    = _os.path.join("ROMS", "motorace.zip")
OUTDIR = _os.path.join("machines", "motorace")

# Il set `motorace` di MAME: nome del file dentro la zip -> dimensione attesa.
ATTESI = {
    "mr.cpu":       0x2000,   # CPU 0x0000-0x1FFF, CIFRATA
    "mr1.3l":       0x2000,   # CPU 0x2000-0x3FFF
    "mr2.3k":       0x2000,   # CPU 0x4000-0x5FFF
    "mr3.3j":       0x2000,   # CPU 0x6000-0x7FFF
    "mr10.1a":      0x1000,   # ROM sonora M6803
    "mr7.3e":       0x2000,   # tile, piano 0
    "mr8.3c":       0x2000,   # tile, piano 1
    "mr9.3a":       0x2000,   # tile, piano 2
    "mr4.3n":       0x2000,   # sprite, piano 0
    "mr5.3m":       0x2000,   # sprite, piano 1
    "mr6.3k":       0x2000,   # sprite, piano 2
    "mmi6349.ij":   0x0200,   # PROM colori dei tile (usati i primi 128)
    "tbp18s.2":     0x0020,   # PROM colori base degli sprite (16)
    "tbp24s10.3":   0x0100,   # tavola di ricerca degli sprite
}

if not _os.path.exists(ZIP):
    sys.exit("ERRORE: manca %s" % ZIP)

z = zipfile.ZipFile(ZIP)
dentro = {n.lower(): n for n in z.namelist()}
mancanti = [n for n in ATTESI if n.lower() not in dentro]
if mancanti:
    sys.exit("ERRORE: nella zip mancano: %s" % ", ".join(mancanti))


def load(name):
    d = z.read(dentro[name.lower()])
    if len(d) != ATTESI[name]:
        sys.exit("ERRORE: %s e' %d byte, ne servono %d" % (name, len(d), ATTESI[name]))
    return d


print("%s: %d file, dimensioni verificate" % (ZIP, len(ATTESI)))

# ---------------------------------------------------------------- 1. CPU ROM
def bitswap16(val, *bits):
    r = 0
    for i, b in enumerate(bits):
        if val & (1 << b):
            r |= 1 << (15 - i)
    return r


def bitswap8(val, *bits):
    r = 0
    for i, b in enumerate(bits):
        if val & (1 << b):
            r |= 1 << (7 - i)
    return r


def decifra(data):
    """MAME init_motorace(): linee di indirizzo E di dato rimescolate sui
    primi 8 KB. Trascritto dal driver, non dedotto."""
    out = bytearray(0x2000)
    for A in range(0x2000):
        j = bitswap16(A, 15, 14, 13, 9, 7, 5, 3, 1, 12, 10, 8, 6, 4, 2, 0, 11) & 0x1FFF
        out[j] = bitswap8(data[A], 2, 7, 4, 1, 6, 3, 0, 5)
    return bytes(out)


cpu_rom = decifra(load("mr.cpu")) + load("mr1.3l") + load("mr2.3k") + load("mr3.3j")

# ---- prova indipendente della decifratura: il vettore di reset -------------
# Il Z80 parte da 0x0000. Con la cifratura sbagliata li' ci sarebbe spazzatura;
# il porting che gira comincia con `00 00 F3 31 00 E8` (NOP NOP DI LD SP,$E800).
if cpu_rom[2:6] != bytes((0xF3, 0x31, 0x00, 0xE8)):
    sys.exit("ERRORE: dopo la decifratura il codice a 0x0002 non e' 'DI / LD SP,$E800' "
             "(trovato %s): la zip o il rimescolamento non sono quelli giusti."
             % " ".join("%02X" % b for b in cpu_rom[2:6]))
print("  CPU ROM: %d byte, primi 8 KB decifrati (reset 'DI / LD SP,$E800' OK)" % len(cpu_rom))

# ------------------------------------------------------------- 2. ROM sonora
# Sulla scheda M52 la ROM del M6803 sta a 0xF000. L'array parte da 0xC000
# (motorace.cpp legge `motorace_snd_rom[addr - 0xC000]`), quindi 0x3000 byte di
# riempimento davanti.
snd_rom = b"\xff" * 0x3000 + load("mr10.1a")
print("  ROM sonora: 4096 byte a 0xF000 (array da 0xC000: %d byte)" % len(snd_rom))

# -------------------------------------------------------------------- 3. tile
t0, t1, t2 = load("mr7.3e"), load("mr8.3c"), load("mr9.3a")
N_TILE = len(t0) // 8


def riga_tile(t, row):
    b0, b1, b2 = t0[t * 8 + row], t1[t * 8 + row], t2[t * 8 + row]
    v = 0
    for bit in range(8):                      # bit 0 = pixel 0 (xoffsets di MAME)
        px = ((b0 >> bit) & 1) | (((b1 >> bit) & 1) << 1) | (((b2 >> bit) & 1) << 2)
        v |= (px & 7) << ((7 - bit) * 4)      # pixel 0 nel nibble ALTO
    return v


tiles = [[riga_tile(t, r) for r in range(8)] for t in range(N_TILE)]
print("  tile: %d da 8x8 a 3 piani" % N_TILE)

# ------------------------------------------------------------------ 4. sprite
s0, s1, s2 = load("mr4.3n"), load("mr5.3m"), load("mr6.3k")
N_SPR = len(s0) // 32


def sprite_pixel(s):
    """16 righe x 16 pixel. MAME spritelayout: la meta' sinistra sta nei byte
    0..15, la destra in quelli 16..31."""
    base = s * 32
    righe = []
    for row in range(16):
        px = []
        for off in (0, 16):
            b0 = s0[base + off + row]
            b1 = s1[base + off + row]
            b2 = s2[base + off + row]
            for bit in range(8):
                px.append(((b0 >> bit) & 1) | (((b1 >> bit) & 1) << 1) | (((b2 >> bit) & 1) << 2))
        righe.append(px)
    return righe


def specchia(righe, fx, fy):
    out = []
    for r in range(16):
        riga = righe[15 - r] if fy else righe[r]
        out.append(list(reversed(riga)) if fx else riga)
    return out


def impacchetta(px16):
    w0 = w1 = 0
    for i in range(8):
        w0 |= (px16[i] & 7) << ((7 - i) * 4)
        w1 |= (px16[8 + i] & 7) << ((7 - i) * 4)
    return w0, w1


# ⚠️ L'ordine delle quattro varianti e' quello che motorace.cpp indicizza con
# `flags = (flipy ? 1 : 0) | (flipx ? 2 : 0)`: niente, flipY, flipX, entrambi.
grezzi = [sprite_pixel(s) for s in range(N_SPR)]
sprites = []
for fx, fy in ((False, False), (False, True), (True, False), (True, True)):
    sprites.append([[impacchetta(r) for r in specchia(grezzi[s], fx, fy)] for s in range(N_SPR)])
print("  sprite: %d da 16x16, 4 orientamenti" % N_SPR)

# ------------------------------------------------------------------ 5. colori
char_prom  = load("mmi6349.ij")
spr_prom   = load("tbp18s.2")
spr_lookup = load("tbp24s10.3")


def prom_rgb(v):
    """travrusa_palette() di MAME: rosso su 2 bit (rete 470/220 ohm),
    verde e blu su 3 bit (1K/470/220)."""
    r = 0x52 * ((v >> 6) & 1) + 0xAD * ((v >> 7) & 1)
    g = 0x21 * ((v >> 3) & 1) + 0x47 * ((v >> 4) & 1) + 0x97 * ((v >> 5) & 1)
    b = 0x21 * ((v >> 0) & 1) + 0x47 * ((v >> 1) & 1) + 0x97 * ((v >> 2) & 1)
    return min(r, 255), min(g, 255), min(b, 255)


def rgb565_swap(r, g, b):
    """RGB565 con i byte SCAMBIATI: e' il formato del display SPI di
    SPINNERINO. Sul CABINATONE li rigira COL() dentro motorace.cpp."""
    val = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
    return ((val & 0xFF) << 8) | (val >> 8)


char_col = [rgb565_swap(*prom_rgb(char_prom[i])) for i in range(128)]
spr_base = [rgb565_swap(*prom_rgb(spr_prom[i])) for i in range(16)]

char_cmap = [[char_col[pal * 8 + px] for px in range(8)] for pal in range(16)]
spr_cmap  = [[spr_base[spr_lookup[pal * 8 + px] & 0x0F] for px in range(8)] for pal in range(16)]

# ------------------------------------------------------- 6. scrittura/verifica
INTESTAZIONI = {
    "motorace_rom.h": ("// MotoRace USA - CPU ROM (32KB, first 8KB decrypted)\n"
                       "// Auto-generated by romconv_motorace.py\n\n"),
    "motorace_snd_rom.h": ("// MotoRace USA - Sound ROM (4KB at offset 0x7000)\n"
                           "// Auto-generated by romconv_motorace.py\n\n"),
    "motorace_tilemap.h": ("// MotoRace USA - Tilemap: 1024 tiles, 8x8, 3bpp, pixel-order fixed\n"
                           "// 4 bits per pixel packed in unsigned long (8 pixels per row)\n"
                           "// Auto-generated by romconv_motorace.py\n\n"),
    "motorace_spritemap.h": ("// MotoRace USA - Spritemap: 256 sprites, 16x16, 3bpp, 4 orientations\n"
                             "// Two unsigned longs per row (8+8 pixels), 4 bits per pixel\n"
                             "// Auto-generated by romconv_motorace.py\n\n"),
    "motorace_cmap.h": ("// MotoRace USA - Color maps (RGB565 byte-swapped for ESP32 SPI)\n"
                        "// Auto-generated by romconv_motorace.py\n\n"),
}


def testo_byte(nome_array, dati):
    r = ["const unsigned char %s[%d] PROGMEM = {\n" % (nome_array, len(dati))]
    for i in range(0, len(dati), 16):
        r.append("  " + ", ".join("0x%02x" % b for b in dati[i:i + 16]) + ",\n")
    r.append("};\n")
    return "".join(r)


def testo_tile():
    r = ["const unsigned long motorace_tilemap[%d][8] PROGMEM = {\n" % N_TILE]
    for t in range(N_TILE):
        r.append("  { " + ", ".join("0x%08x" % v for v in tiles[t]) + " },\n")
    r.append("};\n")
    return "".join(r)


def testo_sprite():
    r = ["const unsigned long motorace_spritemap[4][%d][32] PROGMEM = {\n" % N_SPR]
    for ori in range(4):
        r.append("  {\n")
        for s in range(N_SPR):
            vals = []
            for w0, w1 in sprites[ori][s]:
                vals.append("0x%08x" % w0)
                vals.append("0x%08x" % w1)
            r.append("    { " + ", ".join(vals) + " },\n")
        r.append("  },\n")
    r.append("};\n")
    return "".join(r)


def testo_cmap():
    r = ["// Character colormap: 16 palettes x 8 colors\n",
         "const unsigned short motorace_char_cmap[16][8] PROGMEM = {\n"]
    for pal in range(16):
        r.append("  { " + ", ".join("0x%04x" % c for c in char_cmap[pal]) + " },\n")
    r.append("};\n\n")
    r.append("// Sprite colormap: 16 palettes x 8 colors\n")
    r.append("const unsigned short motorace_spr_cmap[16][8] PROGMEM = {\n")
    for pal in range(16):
        r.append("  { " + ", ".join("0x%04x" % c for c in spr_cmap[pal]) + " },\n")
    r.append("};\n")
    return "".join(r)


DIPSW = ("// MotoRace USA - DIP switch defaults\n"
         "// Auto-generated by romconv_motorace.py\n\n"
         "// DSW1: coinage, fuel, continue\n"
         "#define MOTORACE_DSW1 0xF3  // 1C1C, low fuel consumption, allow continue\n"
         "// DSW2: no flip, upright, coin mode 1, mph\n"
         "#define MOTORACE_DSW2 0xFF  // all defaults\n")

FILE = [
    ("motorace_rom.h",       testo_byte("motorace_rom", cpu_rom)),
    ("motorace_snd_rom.h",   testo_byte("motorace_snd_rom", snd_rom)),
    ("motorace_tilemap.h",   testo_tile()),
    ("motorace_spritemap.h", testo_sprite()),
    ("motorace_cmap.h",      testo_cmap()),
]


def valori(testo):
    """Tutti i numeri esadecimali DOPO la prima graffa: e' il contenuto vero,
    indipendente da come e' impaginato."""
    i = testo.find("{")
    return [int(v, 16) for v in re.findall(r"0[xX][0-9a-fA-F]+", testo[i:])]


if VERIFICA:
    uguali = diversi = 0
    for nome, corpo in FILE:
        p = _os.path.join(OUTDIR, nome)
        if not _os.path.exists(p):
            print("  %-24s MANCA nel progetto" % nome)
            diversi += 1
            continue
        mio  = valori(corpo)
        suo  = valori(open(p, encoding="utf-8", errors="replace").read())
        if mio == suo:
            print("  %-24s IDENTICO all'header del porting che gira (%d valori)"
                  % (nome, len(mio)))
            uguali += 1
        else:
            n = min(len(mio), len(suo))
            primo = next((k for k in range(n) if mio[k] != suo[k]), n)
            print("  %-24s DIVERSO: %d valori contro %d, primo scarto all'indice %d"
                  % (nome, len(mio), len(suo), primo))
            diversi += 1
    print("\n%d identici, %d diversi." % (uguali, diversi))
    if diversi:
        sys.exit(1)
    print("OK: il convertitore riproduce ESATTAMENTE i dati del porting SPINNERINO PLUS:\n"
          "   la zip in ROMS/ e' il set giusto e la catena di conversione e' quella\n"
          "   collaudata, valore per valore.")
    sys.exit(0)

os.makedirs(OUTDIR, exist_ok=True)
for nome, corpo in FILE:
    with open(_os.path.join(OUTDIR, nome), "w", encoding="utf-8") as f:
        f.write(INTESTAZIONI[nome])
        f.write(corpo)
    print("  scritto %s" % nome)
with open(_os.path.join(OUTDIR, "motorace_dipswitches.h"), "w", encoding="utf-8") as f:
    f.write(DIPSW)
print("  scritto motorace_dipswitches.h")
print("\nFatto. Il logo del menu si rifa' con convert_motorace_logo.py.")

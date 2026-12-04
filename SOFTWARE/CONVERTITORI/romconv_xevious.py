#!/usr/bin/env python3
# ⛔⛔ NON E' PIU' IL CONVERTER IN USO (2026-08-02).
# Questo genera i .bin in orientamento NATIVO, per il renderer ricostruito su
# MAME. Il firmware ora monta il renderer di SPINNERINO PLUS, che vuole i dati
# PRE-RUOTATI e le 4 varianti di flip: quelli li fa **romconv_xevious_h2bin.py**.
# Lanciare questo sovrascriverebbe la cartella della SD con file che il firmware
# rifiuta (CRC diversi) — in particolare sprites.bin da 41 KB invece di 162 KB.
# Tenuto perche' e' l'unico che parte dallo zip MAME (serve se si torna al set
# parent originale).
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
# romconv_xevious.py - prepara i file di XEVIOUS per la microSD del CABINATONE.
#
# ⭐ FONTE: **ROMS/xevious.zip**, il set PARENT originale Namco. Le decodifiche
#    (tile FG/BG, sprite 3bpp pre-ruotati, palette dalle PROM, wavetable del
#    WSG) sono trascritte dal converter di GALAGONE PAOLO ULTIMO
#    (`romconv/romconv_xevious.py`), cioe' proprio quello che ha prodotto la
#    grafica gia' verificata su hardware: byte per byte danno lo stesso
#    risultato (controllato).
#
# ⚠️ LA SOLA COSA CHE NON SI PUO' PRENDERE COM'E' E' LA ROM PRINCIPALE.
#    Xevious ha quattro microcontrollori Namco (50XX protezione, 51XX I/O,
#    54XX rumore, 06XX bus) che questo porting NON emula: li simula
#    rispondendo ai comandi. Il POST del set originale li interroga davvero e,
#    non ricevendo le risposte giuste, si ferma sulla schermata
#    "RAM OK / ROM OK / SOUND n". Il set bootleg `xevios` gira ovunque proprio
#    perche' ha quei controlli tolti.
#    Qui si parte dalla ROM ORIGINALE e si applicano SOLO i **12 byte** che il
#    bootleg cambia nel CODICE (i suoi altri 112 byte di differenza sono il
#    testo del copyright: quello resta l'originale «© 1982 NAMCO LTD.»).
#    Ogni bypass e' stato ricavato dal confronto fra i due set, non indovinato,
#    ed e' verificato dagli harness in _verify_gfx/xevious_harness/.
#
# USO:  python romconv_xevious.py [xevious.zip] [cartella_uscita]
#       default: ROMS/xevious.zip -> DA COPIARE SU SD/xevious
#
# Stampa i CRC32 da incastonare in xevious.cpp (xev_load li verifica a ogni
# avvio: una copia troncata sulla SD deve dare un errore leggibile, non uno
# schermo nero).
# ============================================================================
import os, sys, zipfile, zlib, struct

# --- i 12 bypass sulla ROM principale (indirizzo: valore) ---------------------
# Ricavati dal diff con il set xevios, che li ha gia' applicati. Sono tutti
# controlli che aspettano o verificano le custom Namco:
BYPASS = {
    0x0261: 0x00, 0x0262: 0x00,   # JR NZ,+15   -> NOP NOP
    0x02AF: 0x18,                 # JR C        -> JR (incondizionato)
    0x0313: 0x00, 0x0314: 0x00,   # JR Z,-7 (attesa di un bit dalla custom) -> NOP
    0x0469: 0x1F, 0x046A: 0x00,
    0x0994: 0xC9,                 # RET: chiude qui la routine di POST
    0x09E8: 0xC9,                 # RET
    0x13E0: 0x00, 0x13E1: 0x00, 0x13E2: 0x00,   # JP NZ,0000 (reset su checksum) -> NOP
}

def load(z, name, expected=None, alternates=None):
    """Legge una ROM dallo zip: nome esatto, poi senza distinzione di maiuscole,
    poi gli alias noti del set."""
    names_lc = {n.lower(): n for n in z.namelist()}
    candidati = [name, names_lc.get(name.lower(), name)]
    for alt in (alternates or []):
        candidati.append(alt)
        candidati.append(names_lc.get(alt.lower(), alt))
    for c in candidati:
        try:
            d = z.read(c)
        except KeyError:
            continue
        if expected and len(d) != expected:
            print("  ATTENZIONE: %s e' di %d byte invece di %d" % (c, len(d), expected))
        return d
    print("  ERRORE: %s non trovato nello zip" % name)
    sys.exit(1)

def read_bit(data, pos):
    return (data[pos >> 3] >> (7 - (pos & 7))) & 1

def rgb565_swap(r, g, b):
    """RGB888 -> RGB565 **byte-swapped**: e' il formato degli header di
    partenza, e il firmware lo de-swappa una volta all'avvio (xev_init_colors).
    Tenerlo qui significa non avere due conversioni diverse in giro."""
    c = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
    return ((c >> 8) & 0xFF) | ((c & 0xFF) << 8)

def decode_palette(prom_r, prom_g, prom_b):
    """128 colori da tre PROM da 4 bit (una per cannone).
    Pesi della rete resistiva: 220, 470, 1K, 2.2K ohm -> 0x0e, 0x1f, 0x43, 0x8f."""
    pal = []
    for i in range(128):
        rv, gv, bv = prom_r[i] & 0x0F, prom_g[i] & 0x0F, prom_b[i] & 0x0F
        def gun(v):
            return 0x0e * (v & 1) + 0x1f * ((v >> 1) & 1) + 0x43 * ((v >> 2) & 1) + 0x8f * ((v >> 3) & 1)
        pal.append((gun(rv), gun(gv), gun(bv)))
    return pal

# ============================================================================
# ⭐⭐ ORIENTAMENTO NATIVO — la grafica NON viene piu' pre-ruotata.
#
# Il porting di partenza girava tile e sprite dentro il converter, e il
# renderer li rileggeva con gli assi scambiati. Quella doppia inversione,
# sommata a offset di scroll aggiustati a mano, rendeva impossibile dire dove
# "davvero" finisse un pixel: e' li' che si e' rotto l'allineamento fra il
# terreno e le basi a terra.
# Ora i dati escono nell'orientamento del driver MAME — riga = Y nativa,
# pixel 0 = X nativa 0, a sinistra — e la rotazione ROT90 la fa il renderer,
# una volta sola e scritta in chiaro.
# Effetto collaterale gradito: gli sprite non vanno piu' salvati nelle 4
# varianti di flip (il renderer legge al contrario), da 162 KB a 41 KB.
# ============================================================================

def decode_fg_chars(gfx1):
    """512 char 8x8 1bpp -> 2bpp (0 = trasparente, 3 = colorato).
    ⚠️ `xoffs = {STEP8(0,1)}` di MAME conta i bit dal PIU' SIGNIFICATIVO: il
    pixel 0, quello a SINISTRA, e' il **bit 7** del byte (`readbit` fa
    `>> (7 - bitnum % 8)`). Prenderlo dal bit 0 specchia ogni tile di 8 px —
    difetto che si vede come disegno "sfrangiato", non come immagine riflessa.
    Una word per riga, pixel 0 nei bit 0-1."""
    out = bytearray()
    for t in range(512):
        for r in range(8):
            b = gfx1[t * 8 + r]
            v = 0
            for x in range(8):
                if (b >> (7 - x)) & 1:
                    v |= 3 << (x * 2)
            out += struct.pack("<H", v)
    return bytes(out)

def decode_bg_tiles(p0, p1):
    """512 tile 8x8 2bpp, xoffset {0..7} come sopra.
    ⚠️ p0 = xvi_14.3d e p1 = xvi_13.3c: i due piani vanno SCAMBIATI rispetto
    all'ordine di caricamento delle ROM. Verificato byte per byte contro la
    grafica gia' funzionante (con l'ordine diretto: 4385 byte diversi su 8192
    e i colori del terreno sbagliati)."""
    out = bytearray()
    for t in range(512):
        for r in range(8):
            b0, b1 = p0[t * 8 + r], p1[t * 8 + r]
            v = 0
            for x in range(8):     # bit 7 = pixel a sinistra, come readbit di MAME
                v |= (((b0 >> (7 - x)) & 1) | (((b1 >> (7 - x)) & 1) << 1)) << (x * 2)
            out += struct.pack("<H", v)
    return bytes(out)

def decode_sprites(gfx3, num_sprites):
    """spritelayout_xevious: 16x16 3bpp, piani {RGN_FRAC(1,2)+4, 0, 4},
    xoffs a gruppi di 4, yoffs su due blocchi. Ogni riga -> (parola sinistra,
    parola destra) da 8 pixel ciascuna."""
    half_bits = (len(gfx3) // 2) * 8
    plane_off = [half_bits + 4, 0, 4]           # MSB, MID, LSB
    xoffs = [0, 1, 2, 3, 64, 65, 66, 67, 128, 129, 130, 131, 192, 193, 194, 195]
    yoffs = [0, 8, 16, 24, 32, 40, 48, 56, 256, 264, 272, 280, 288, 296, 304, 312]
    sprites = []
    for s in range(num_sprites):
        base = s * 512
        righe = []
        for y in range(16):
            lw = rw = 0
            for x in range(16):
                px = 0
                bp = base + yoffs[y] + xoffs[x]
                for p in range(3):
                    a = bp + plane_off[p]
                    if (a >> 3) < len(gfx3) and (gfx3[a >> 3] >> (7 - (a & 7))) & 1:
                        px |= 1 << (2 - p)
                if x < 8: lw |= px << (x * 3)
                else:     rw |= px << ((x - 8) * 3)
            righe.append((lw, rw))
        sprites.append(righe)
    return sprites

def impacchetta(sprites):
    """Una riga = 16 pixel x 3 bit in un uint64, pixel 0 (a SINISTRA nel
    disegno nativo) nei bit 0-2. Nessuna rotazione e nessuna variante di flip:
    li fa il renderer, come in MAME."""
    out = bytearray()
    for s in sprites:
        out += struct.pack("<16Q", *[(rw << 24) | lw for (lw, rw) in s])
    return bytes(out)

def main():
    zippath = sys.argv[1] if len(sys.argv) > 1 else os.path.join("ROMS", "xevious.zip")
    dirout  = sys.argv[2] if len(sys.argv) > 2 else os.path.join("DA COPIARE SU SD", "xevious")
    if not os.path.isfile(zippath):
        print("ERRORE: non trovo %s" % zippath); return 1
    os.makedirs(dirout, exist_ok=True)
    z = zipfile.ZipFile(zippath)
    print("XEVIOUS  %s -> %s\n" % (zippath, dirout))

    # ---- CPU
    cpu1 = bytearray(load(z, 'xvi_1.3p', 4096) + load(z, 'xvi_2.3m', 4096)
                   + load(z, 'xvi_3.2m', 4096) + load(z, 'xvi_4.2l', 4096))
    for a, v in BYPASS.items():
        cpu1[a] = v
    cpu2 = load(z, 'xvi_5.3f', 4096) + load(z, 'xvi_6.3j', 4096)
    cpu3 = load(z, 'xvi_7.2c', 4096)

    # ---- grafica
    chars   = decode_fg_chars(load(z, 'xvi_12.3b', 4096))
    bgtiles = decode_bg_tiles(load(z, 'xvi_14.3d', 4096), load(z, 'xvi_13.3c', 4096))

    gfx3 = bytearray(0xA000)
    gfx3[0x0000:0x2000] = load(z, 'xvi_15.4m', 8192)
    gfx3[0x2000:0x4000] = load(z, 'xvi_17.4p', 8192)
    gfx3[0x4000:0x5000] = load(z, 'xvi_16.4n', 4096)
    gfx3[0x5000:0x7000] = load(z, 'xvi_18.4r', 8192)
    for i in range(0x5000, 0x7000):             # init_xevious(): nibble alto del piano 2
        gfx3[i + 0x2000] = gfx3[i] >> 4
    n_spr = (0xA000 // 2) // 64                 # 320
    sprites = bytearray(impacchetta(decode_sprites(gfx3, n_spr)))
    sprites += b"\x00" * ((324 - n_spr) * 16 * 8)          # riempimento fino a 324

    # ---- terreno (letto dalla CPU a 0xF000, xevious_bb_r)
    bg2a = load(z, 'xvi_9.2a', 4096)
    bg2b = load(z, 'xvi_10.2b', 8192)
    bg2c = load(z, 'xvi_11.2c', 4096)

    # ---- colori
    pal = decode_palette(load(z, 'xvi-8.6a', 256), load(z, 'xvi-9.6d', 256),
                         load(z, 'xvi-10.6e', 256))
    bgl, bgh = load(z, 'xvi-7.4h', 512), load(z, 'xvi-6.4f', 512)
    spl, sph = load(z, 'xvi-4.3l', 512), load(z, 'xvi-5.3m', 512)
    fg_c, bg_c, sp_c = [], [], []
    for c in range(64):                          # FG: 1bpp, pen 0 trasparente
        v = rgb565_swap(*pal[c])
        fg_c += [0x0000, v, v, v]
    for c in range(128):                         # BG: opaco, indice a 8 bit dalle due PROM
        for p in range(4):
            i = (bgl[c * 4 + p] & 0x0F) | ((bgh[c * 4 + p] & 0x0F) << 4)
            bg_c.append(rgb565_swap(*pal[i]) if i < 128 else 0x0000)
    # ⭐⭐ SPRITE: la trasparenza NON e' il pen 0. Nel driver la PROM di lookup
    #    da' un indice a 8 bit e vale
    #        (c & 0x80) ? (c & 0x7f) : 0x80        [0x80 = colore trasparente]
    #    cioe' **il bit 7 e' il flag di opacita'**, e vale pen per pen. Un pen
    #    "nero" opaco esiste ed e' diverso da un pen trasparente: per questo
    #    serve una maschera a parte, `sprmask.bin` (un byte per gruppo, bit p =
    #    pen p opaco). Senza, gli sprite mangiano il terreno o mostrano bordi
    #    neri.
    sp_mask = bytearray(64)
    for c in range(64):
        m = 0
        for p in range(8):
            i = (spl[c * 8 + p] & 0x0F) | ((sph[c * 8 + p] & 0x0F) << 4)
            if i & 0x80:
                m |= 1 << p
                sp_c.append(rgb565_swap(*pal[i & 0x7F]))
            else:
                sp_c.append(0x0000)
        sp_mask[c] = m
    colors = struct.pack("<%dH" % (len(fg_c) + len(bg_c) + len(sp_c)), *(fg_c + bg_c + sp_c))

    # ---- forme d'onda del WSG (8 x 32 campioni da 4 bit con segno)
    wp = load(z, 'xvi-2.7n', 256)
    wave = bytearray()
    for w in range(8):
        for s in range(32):
            v = wp[w * 32 + s] & 0x0F
            wave.append((v - 16) & 0xFF if v >= 8 else v)

    z.close()

    tabella = [
        ("rom1.bin",    bytes(cpu1), "Z80 main ORIGINALE + %d byte di bypass" % len(BYPASS)),
        ("rom2.bin",    bytes(cpu2), "Z80 sub"),
        ("rom3.bin",    bytes(cpu3), "Z80 sound"),
        ("bg2a.bin",    bytes(bg2a), "terreno xvi_9.2a"),
        ("bg2b.bin",    bytes(bg2b), "terreno xvi_10.2b"),
        ("bg2c.bin",    bytes(bg2c), "terreno xvi_11.2c"),
        ("chars.bin",   chars,       "512 char FG 8x8"),
        ("bgtiles.bin", bgtiles,     "512 tile BG 8x8"),
        ("sprites.bin", bytes(sprites), "324 sprite 16x16 3bpp, orientamento nativo"),
        ("wave.bin",    bytes(wave), "8 forme d'onda del WSG"),
        ("colors.bin",  colors,      "64 FG + 128 BG + 64 sprite"),
        ("sprmask.bin", bytes(sp_mask), "opacita' dei pen degli sprite (bit 7 della PROM)"),
    ]
    crc = {}
    for nome, dati, nota in tabella:
        open(os.path.join(dirout, nome), "wb").write(dati)
        crc[nome] = zlib.crc32(dati) & 0xFFFFFFFF
        print("  %-12s %7d byte   CRC32 %08X   %s" % (nome, len(dati), crc[nome], nota))

    tot = sum(len(d) for _, d, _ in tabella)
    print("\ntotale %d byte (%.0f KB)" % (tot, tot / 1024.0))
    print("\nDa incollare in xevious.cpp (xev_load):")
    for nome, _, _ in tabella:
        print('    { "/sdcard/xevious/%-13s 0x%08X },' % (nome + '",', crc[nome]))
    return 0

if __name__ == "__main__":
    sys.exit(main())

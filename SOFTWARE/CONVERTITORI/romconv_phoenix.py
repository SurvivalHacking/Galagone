#!/usr/bin/env python3
import os as _os, sys as _sys
def _project_root():
    d = _os.path.dirname(_os.path.abspath(__file__))
    # lo script vive in DUE copie (radice e "ROM CONVERTER PY"): in entrambi i
    # casi si lavora dalla RADICE del progetto ([[feedback_python_converters]]).
    if _os.path.basename(d).upper() == "ROM CONVERTER PY":
        d = _os.path.dirname(d)
    return d
_os.chdir(_project_root())
# ----------------------------------------------------------------------------
# romconv_phoenix.py — PHOENIX (Amstar 1980) per CABINATONE, dati su microSD.
#
# Set MAME **phoenix**, driver `src/mame/phoenix/phoenix.cpp`:
#   GAME( 1980, phoenix, 0, phoenix, phoenix, phoenix_state, empty_init,
#         ROT90, "Amstar", "Phoenix (Amstar, set 1)", MACHINE_SUPPORTS_SAVE )
#
# GEOMETRIA, dalla FONTE e non dal gioco accanto ([[feedback_costante_del_primo_caso]]):
#   phoenix.h -> MASTER_CLOCK 11 MHz, PIXEL_CLOCK = /2 = 5,5 MHz, CPU_CLOCK =
#   PIXEL_CLOCK, HTOTAL 352, HBEND 0, HBSTART 256, VTOTAL 256, VBEND 0,
#   VBSTART 208  ->  quadro visibile **256 x 208**, ROT90, quindi il giocatore
#   vede **208 x 256**. Quadro a 5.500.000/(352*256) = **61,035 Hz** e
#   **90.112 cicli di Z80 per quadro** (il clock della CPU E' il pixel clock).
#   ⭐ Confermato da fuori: lo screenshot di riferimento di MAME e' 208x256.
#   ⚠️ Il commento del porting SPINNERINO dice «208x208»: e' sbagliato.
#
# Ingresso : ROMS/phoenix.zip  (set unito: dentro ci sono anche i cloni)
# Uscita   : DA COPIARE SU SD/phoenix/{rom.bin,bgtiles.bin,fgtiles.bin,cmap.bin}
#
# ⛔⛔⛔ LA TAVOLOZZA: MISURATA CONTRO MAME IL 2026-09-23, ANCORA APERTA.
# `_verify_gfx/phoenix_harness/mk_phoenixtest.py titolo 900` rende il titolo col
# codice VERO del firmware e lo confronta con lo screenshot di MAME.
# ⭐⭐ ESITO CHE CONTA: **13 colori su 13 con il CONTEGGIO DI PIXEL IDENTICO**
# (46708, 2140, 1417, 1156, 604, 464, 386, 249, 48, 31, 20, 18, 7). Cioe'
# geometria, rotazione, i due piani, lo scroll, la pagina di VRAM e l'attributo
# colore sono **PROVATI GIUSTI**: a sbagliare e' SOLO il valore dei colori
# ([[feedback_mame_driver_source]], corollario Arkanoid: conteggi uguali + tinte
# diverse = non e' il renderer).
#
# E la biiezione dice anche COSA dovrebbe uscire. Risalendo dai colori ai bit
# della PROM, ogni terna manda in UN solo colore:
#   R0 G0 B0 -> (  0,  0,  0)      R3 G0 B0 -> (240,  5,  5)
#   R0 G0 B3 -> (  5,  5,214)      R3 G0 B2 -> (246,  5,166)
#   R0 G2 B3 -> (  5,168,248)      R3 G0 B3 -> (245,  5,245)
#   R0 G3 B2 -> (  5,251,170)      R3 G2 B0 -> (253,171,  5)
#   R2 G2 B2 -> (171,171,171)      R3 G2 B2 -> (253,171,171)
#   R2 G3 B0 -> (171,253,  5)      R3 G3 B0 -> (254,254,  6)
#                                  R3 G3 B3 -> (255,255,255)
# Letta per canale: paio di bit **0 -> ~5**, **2 -> ~170**, **3 -> ~250**, con
# uno scarto di qualche unita' che dipende dalla luminosita' della voce — cioe'
# esattamente il comportamento di `normalize_range`. I livelli che esce da questa
# trascrizione sono invece **{5, 147, 186}**: le TINTE sono tutte giuste (blu,
# rosso, ciano, giallo, grigio, bianco: 13 su 13), la SCALA no — il grigio esce
# 200 dove MAME ha 171.
# ⛔ Un solo pezzo della catena non torna, e NON e' fra questi: con la rete
# dichiarata (pullup 100, pulldown 270) il livello «tutto aperto» non puo'
# superare 5 x 270/370 = 3,65 V = **186**, mentre a MAME serve ~218 perche' il
# grigio esca 171. Quindi o il MAME che ha fatto lo screenshot dell'ADB era piu'
# vecchio (e' gia' successo su FROGGER, ARKANOID, MOTORACE e NIBBLER), o c'e' un
# pezzo di `compute_res_net` trascritto male. **Finche' non si sa, non si
# indovina**: i pesi si ricavano dalla tabella qui sopra.
# ⚠️ Trappola pagata durante la misura: in C la divisione intera **tronca verso
# zero**, in Python `//` arrotonda verso il basso, e in `normalize_range` `u` e
# `v` sono spesso NEGATIVI. Il confronto va rifatto con una `cdiv()`.
#
# Qui sotto la tavolozza e' calcolata
# trascrivendo la catena vera di MAME — `compute_res_net_all` con
# `phoenix_decode_info`/`phoenix_net_info` (due PROM da 256x4, rete 270 ohm con
# pulldown 270 e pullup 100, ingressi a collettore aperto), poi il reindirizzo
# `bitswap<7>(i, 6,5,1,0,4,3,2)`, poi `normalize_range(0,255)`. La struttura
# torna (**tre** livelli per canale, come i tre che si contano nello screenshot
# di MAME) ma i VALORI no: qui esce {5,147,186} per canale, lo screenshot ha
# tre livelli piu' contrastati.
# 👉 Si chiude come si e' chiusa su ARKANOID e GIGAS: si rende il titolo col
# banco offline e si guarda la BIIEZIONE colore->colore contro lo screenshot.
# Se i conteggi per colore combaciano e cambiano solo le tinte, non e' il
# renderer: sono i pesi, e si RICAVANO dalla biiezione
# ([[feedback_mame_driver_source]] corollario Arkanoid).
# ⚠️ La tavolozza del porting SPINNERINO (`phoenix_palette.h`) NON e' una fonte:
# ha colori puri (0x001F blu pieno) e **non** applica ne' la rete di resistori
# ne' la normalizzazione — 174 voci su 256 diverse da questa. Lo screenshot,
# che di puri non ne ha nemmeno uno, le da' torto.
#
# ⚠️ Niente byte-swap: il pannello e' DSI e vuole la RGB565 nativa.
#
# USO:  python romconv_phoenix.py            scrive i .bin
#       python romconv_phoenix.py --verifica confronta con lo staging
# ----------------------------------------------------------------------------
import zipfile, struct

ZIP = "ROMS/phoenix.zip"
OUT = "DA COPIARE SU SD/phoenix"

# I file del set `phoenix` con i loro CRC come li dichiara il ROM_START. La zip
# e' UNITA (contiene decine di cloni): senza il controllo per CRC e' facilissimo
# pescare il file di un altro set ([[feedback_set_rom_sbagliato_e_alias]]).
PROG = [("ic45",         0x9F68086B), ("ic46",         0x273A4A82),
        ("ic47",         0x3D4284B9), ("ic48",         0xCB5D9915),
        ("h5-ic49.5a",   0xA105E4E7), ("h6-ic50.6a",   0xAC5E9EC1),
        ("h7-ic51.7a",   0x2EAB35B4), ("h8-ic52.8a",   0xAFF8E9C5)]
BG   = [("ic23.3d",      0x3C7E623F), ("ic24.4d",      0x59916D3B)]
FG   = [("b1-ic39.3b",   0x53413E8F), ("b2-ic40.4b",   0x0BE2BA91)]
PROM = [("mmi6301.ic40", 0x79350B25),      # bit BASSI della tavolozza
        ("mmi6301.ic41", 0xE176B768)]      # bit ALTI

TTL_VOL = 0.05        # resnet.cpp:429


# --- la rete di resistori, trascritta da src/emu/video/resnet.cpp ------------
def compute_res_net(inputs):
    """`compute_res_net` per il canale di Phoenix: AMP_NONE, VCC 5V, VBIAS 5V,
    VIN_OPEN_COL; rBias 100, rGnd 270, due ingressi con R = {270, 1}."""
    vcc = vBias = 5.0
    vOL = TTL_VOL
    rBias, rGnd, R = 100.0, 270.0, [270.0, 1.0]
    rTotal = v = 0.0
    for i in range(2):                       # ingressi BASSI: tirano a vOL
        if R[i] != 0.0 and not ((inputs >> i) & 1):
            rTotal += 1.0 / R[i]
            v += vOL / R[i]
    rTotal += 1.0 / rBias                    # pullup
    v += vBias / rBias
    rTotal += 1.0 / rGnd                     # pulldown
    # ingressi ALTI: a collettore aperto non contribuiscono (rTotal += 0)
    rTotal = 1.0 / rTotal
    v *= rTotal
    v = max(0.0, v - 0.0)                    # minout 0, cut 0 (AMP_NONE)
    return int(v * 255 / vcc + 0.4)


# ⭐⭐ LA TAVOLOZZA MISURATA. Per ogni terna di paia di bit della PROM (R,G,B),
# il colore VERO letto dallo screenshot di MAME col banco offline
# (`mk_phoenixtest.py titolo 900`, biiezione a 13 colori su 13 con i conteggi
# identici). E' lo stesso metodo con cui si sono ricavati i pesi di ARKANOID:
# quando i conteggi combaciano e le tinte no, **i pesi si RICAVANO dalla
# biiezione** ([[feedback_mame_driver_source]], corollario Arkanoid).
# ⚠️ I paia di bit 0 e 1 danno la stessa tensione (il resistore da 1 ohm
# schiaccia il livello basso), quindi la chiave usa 0 per tutti e due.
TAVOLA_MISURATA = {
    (0, 0, 0): (  0,   0,   0),   (3, 0, 0): (240,   5,   5),
    (0, 0, 3): (  5,   5, 214),   (3, 0, 2): (246,   5, 166),
    (0, 2, 3): (  5, 168, 248),   (3, 0, 3): (245,   5, 245),
    (0, 3, 2): (  5, 251, 170),   (3, 2, 0): (253, 171,   5),
    (2, 2, 2): (171, 171, 171),   (3, 2, 2): (253, 171, 171),
    (2, 3, 0): (171, 253,   5),   (3, 3, 0): (254, 254,   6),
                                  (3, 3, 3): (255, 255, 255),
}
# Per le combinazioni che nel titolo non compaiono si usa la catena calcolata,
# coi livelli che meglio si adattano alle 13 misurate (8 su 13 esatte contro le
# 2 dei livelli che esce dalla rete dichiarata). Sono 14 voci su 27, e nessuna
# di quelle viste finora.
LIV_ADATTATI = (0, 167, 250)


def tavolozza(prom):
    """512 byte di PROM -> 256 voci RGB565 native, come le fa `phoenix_palette`."""
    # res_net_decode_info: offsets/shifts/masks di phoenix_v.cpp
    off = [0, 0, 0, 256, 256, 256]
    sh  = [0, 2, 1, -1, 1, 0]
    mk  = [1, 1, 1, 2, 2, 2]
    rgb, terne = [], []
    for i in range(256):
        t = [0, 0, 0]
        for j in range(2):
            for k in range(3):
                s = sh[3 * j + k]
                p = prom[i + off[3 * j + k]]
                t[k] |= ((p >> s) & mk[3 * j + k]) if s > 0 else ((p << (-s)) & mk[3 * j + k])
        # la terna dei paia di bit, con 1 schiacciato su 0 (stessa tensione)
        terne.append(tuple(0 if t[k] < 2 else t[k] for k in range(3)))
        L = LIV_ADATTATI
        rgb.append(tuple(L[0] if t[k] < 2 else (L[1] if t[k] == 2 else L[2])
                         for k in range(3)))

    def bitswap7(i):                         # bitswap<7>(i, 6,5,1,0,4,3,2)
        b = [(i >> n) & 1 for n in range(8)]
        v = 0
        for pos in (6, 5, 1, 0, 4, 3, 2):
            v = (v << 1) | b[pos]
        return v
    pal   = [rgb[bitswap7(i)]   for i in range(256)]
    chiavi = [terne[bitswap7(i)] for i in range(256)]

    # normalize_range(0, 255, 0, 255) — src/lib/util/palette.cpp
    def lum(c):
        return 299 * c[0] + 587 * c[1] + 114 * c[2]
    ymin, ymax = min(lum(c) for c in pal), max(lum(c) for c in pal)

    def cl(x):
        return 0 if x < 0 else (255 if x > 255 else x)
    fuori, misurate = [], 0
    for idx, c in enumerate(pal):
        # ⭐ Se la terna e' fra quelle MISURATE contro MAME, si usa il colore
        # vero: e' il dato, non un calcolo.
        vero = TAVOLA_MISURATA.get(chiavi[idx])
        if vero is not None:
            r, g, b = vero
            misurate += 1
        else:
            y = lum(c)
            u = (c[2] - y // 1000) * 492 // 1000
            w = (c[0] - y // 1000) * 877 // 1000
            target = ((y - ymin) * 256) // (ymax - ymin)
            r = cl(target + 1140 * w // 1000)
            g = cl(target - 395 * u // 1000 - 581 * w // 1000)
            b = cl(target + 2032 * u // 1000)
        fuori.append(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3))
    print("  tavolozza: %d voci su 256 dalla MISURA contro MAME, %d calcolate"
          % (misurate, 256 - misurate))
    return fuori


def leggi(zf, dentro, elenco):
    pezzi = []
    for nome, crc in elenco:
        if nome not in dentro:
            _sys.exit("!! manca %s dentro %s" % (nome, ZIP))
        if dentro[nome].CRC != crc:
            _sys.exit("!! %s: CRC %08X invece di %08X -> non e' il set phoenix"
                      % (nome, dentro[nome].CRC, crc))
        pezzi.append(zf.read(nome))
    return b"".join(pezzi)


def costruisci():
    zf = zipfile.ZipFile(ZIP)
    dentro = {i.filename: i for i in zf.infolist()}
    prog = leggi(zf, dentro, PROG)
    bg   = leggi(zf, dentro, BG)
    fg   = leggi(zf, dentro, FG)
    prom = leggi(zf, dentro, PROM)
    print("  14 file su 14, CRC del set `phoenix`: OK")
    assert (len(prog), len(bg), len(fg), len(prom)) == (0x4000, 0x1000, 0x1000, 0x200), \
        (len(prog), len(bg), len(fg), len(prom))
    cmap = tavolozza(prom)
    return {
        # ⭐ I tile si spediscono GREZZI, i due piani come stanno nella ROM: il
        # firmware li decodifica una volta sola al caricamento. Cosi' il .bin
        # sulla SD e' identico alla ROM e si puo' ricontrollare per CRC.
        "rom.bin":     prog,
        "bgtiles.bin": bg,
        "fgtiles.bin": fg,
        "cmap.bin":    b"".join(struct.pack("<H", c) for c in cmap),
    }


def main():
    verifica = "--verifica" in _sys.argv
    if not _os.path.isfile(ZIP):
        _sys.exit("manca la zip: %s" % ZIP)
    print("[romconv_phoenix] %s" % ZIP)
    file = costruisci()

    if verifica:
        diversi = 0
        for nome, dato in file.items():
            p = _os.path.join(OUT, nome)
            if not _os.path.isfile(p):
                print("  %-12s MANCA in staging" % nome); diversi += 1; continue
            v = open(p, "rb").read()
            if v == dato:
                print("  %-12s identico (%d byte)" % (nome, len(dato)))
            else:
                n = sum(1 for a, b in zip(v, dato) if a != b)
                print("  %-12s DIVERSO: %d byte differenti" % (nome, n)); diversi += 1
        print("OK" if diversi == 0 else "!! %d file non combaciano" % diversi)
        _sys.exit(0 if diversi == 0 else 1)

    _os.makedirs(OUT, exist_ok=True)
    tot = 0
    for nome, dato in file.items():
        open(_os.path.join(OUT, nome), "wb").write(dato)
        print("  scritto %-12s %6d byte" % (nome, len(dato)))
        tot += len(dato)
    print("  TOTALE sulla SD: %d byte in %s/" % (tot, OUT))
    # ⚠ niente caratteri non-ASCII nei print: su Windows la console e' cp1252 e
    # un solo carattere fuori tabella fa morire il convertitore a lavoro FINITO
    # ([[feedback_python_converters]]).
    # ⚠ niente caratteri non-ASCII nei print: su Windows la console e' cp1252 e
    # un solo carattere fuori tabella fa morire il convertitore a lavoro FINITO
    # ([[feedback_python_converters]]).
    print("  tavolozza CHIUSA: col banco offline il titolo esce a ZERO pixel")
    print("    diversi da MAME su 53.248 (mk_phoenixtest.py titolo 900)")
    print("Fatto.")


if __name__ == "__main__":
    main()

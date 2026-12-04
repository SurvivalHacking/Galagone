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
# romconv_cabal.py — CABAL (TAD Corporation, 1988) da cabal.zip -> SD
#
# Set ROM: **cabal** (World, Joystick), il parent. 24 file su 24 verificati
# contro ROM_START(cabal) di src/mame/seibu/cabal.cpp.
# ⛔ NON i bootleg `cabalbl`/`cabalbl2` ne' le versioni TRACKBALL
#    (`cabalus`/`cabalus2`/`cabaluk`): il bootleg ha DUE Z80 al posto del
#    modulo Seibu, e le trackball leggono da due uPD4701 che qui non ci sono.
#    Il CRC di ogni file lo verifica: con un set sbagliato lo script si ferma.
#
# HARDWARE (dal driver, non dedotto)
#   68000 @ 10 MHz (20 MHz / 2)                 <- Musashi, gia' in casa
#   Z80A @ 3,579545 MHz con ROM cifrata SEI80BU (solo i primi 8 KB)
#   YM2151 @ 3,579545 MHz + DUE MSM5205 @ 375 kHz (12 MHz/32), prescaler
#     S48_4B -> 7812,5 Hz, pilotati dai due "Seibu ADPCM"
#   video 256x224 ORIZZONTALE (MAME ROT0, visarea y 16..239), 59,60 Hz
#   palette xBGR444, 1024 colori
#
# ⭐⭐ IL MOTIVO PER CUI QUESTO PORTING E' CORTO: il **modulo sonoro Seibu**
# (latch a due byte, RST10/RST18, porte 0x4000-0x401b, gettone letto dal Z80)
# e' lo STESSO di TOKI e RAIDEN, che su questa console girano gia'. Il blocco
# si trascrive da toki.cpp — copiato e NON condiviso di proposito, come Toki
# aveva fatto con Raiden: quei due sono chiusi e non si toccano per far posto a
# un gioco nuovo.
#
# ⛔⛔ LE QUATTRO DIFFERENZE DA TOKI, prese dalla fonte e non dedotte:
#   1. **Chip FM diverso**: YM2151, non YM3812. Qui c'e' gia' `ym2151.c`
#      (ghouls/shinobi/outrun), e l'IRQ del timer si legge dal REGISTRO DI
#      STATO come fa ghouls.cpp — in questo core la callback e' commentata via.
#   2. **Campioni ADPCM, non OKI6295**: due MSM5205 alimentati dai due "Seibu
#      ADPCM", che sono poco piu' di un puntatore + un contatore dentro la ROM.
#      Sono 40 righe, non un chip.
#   3. **Niente banco sul Z80**: la ROM sonora e' 8 KB cifrati a 0x0000 +
#      32 KB in chiaro a 0x8000, e basta (in Toki c'era il banco a 0x8000).
#   4. **Niente scroll e niente effetti raster**: il fondale e' UNA tilemap
#      16x16 di tile 16x16 che copre lo schermo, disegnata OPACA. Quindi qui si
#      disegna a fine quadro, non riga per riga come su Toki.
#
# COSA PRODUCE (in "DA COPIARE SU SD/cabal/"):
#   code.bin    256 KB  ROM 68000, big-endian, gia' interlacciata
#   snd.bin      64 KB  Z80: primi 8 KB DECIFRATI (dati), 0x8000+ in chiaro
#   sndop.bin     8 KB  Z80: gli stessi 8 KB decifrati come OPCODE
#   chars.bin    64 KB  1024 caratteri 8x8 a 2 bit  GIA' DECODIFICATI
#   bg.bin        1 MB  4096 tile 16x16 a 4 bit     idem
#   spr.bin       1 MB  4096 sprite 16x16 a 4 bit   idem
#   adpcm1.bin   64 KB  campioni MSM5205 #1, linee di dato gia' rimesse a posto
#   adpcm2.bin   64 KB  campioni MSM5205 #2, idem
#   totale: 2,51 MB
#
# ⭐ PERCHE' LA GRAFICA SI SPEDISCE GIA' DECODIFICATA (come Toki, non come
# Raiden): il formato e' a **piani di bit separati**, quindi ogni pixel costa
# quattro estrazioni da quattro punti diversi — sono 2,1 milioni di pixel,
# cioe' ~8 milioni di estrazioni a ogni avvio. Sulla SD ci sono giga liberi: si
# spende 1 MB in piu' e si toglie mezzo secondo di attesa a ogni partenza.
# ⚠️ In PSRAM occupano uguale nei due casi (1 byte per pixel in memoria).
#
# Uso:  python romconv_cabal.py [percorso/cabal.zip]
#       python romconv_cabal.py --verifica     (non scrive niente: solo i conti)
# ============================================================================
import sys, zipfile

OUT_DIR    = _os.path.join("DA COPIARE SU SD", "cabal")
VERIFY_DIR = "_verify_gfx"

# (nome nello zip, dimensione, CRC32) — da ROM_START(cabal)
ROM_68K = [("13.7h", 0x10000, 0x00abbe0c),   # 0x00000 byte PARI (alto, big-endian)
           ("11.6h", 0x10000, 0x44736281),   # 0x00001 byte DISPARI
           ("12.7j", 0x10000, 0xd763a47c),   # 0x20000 pari
           ("10.6j", 0x10000, 0x96d5e8af)]   # 0x20001 dispari
ROM_Z80 = [("4-3n",  0x02000, 0x4038eff2),   # 0x0000, CIFRATA dal SEI80BU
           ("3-3p",  0x08000, 0xd9defcbf)]   # 0x8000, in chiaro
ROM_CHR =  ("5-6s",  0x04000, 0x6a76955a)
# tiles e sprites: otto ROM da 64 KB ciascuno, a coppie pari/dispari
ROM_BG  = [("bg_rom1.bin", 0x10000, 0x1023319b), ("bg_rom2.bin", 0x10000, 0x3b6d2b09),
           ("bg_rom3.bin", 0x10000, 0x420b0801), ("bg_rom4.bin", 0x10000, 0x77bc7a60),
           ("bg_rom5.bin", 0x10000, 0x543fcb37), ("bg_rom6.bin", 0x10000, 0x0bc50075),
           ("bg_rom7.bin", 0x10000, 0xd28d921e), ("bg_rom8.bin", 0x10000, 0x67e4fe47)]
ROM_SPR = [("sp_rom1.bin", 0x10000, 0x34d3cac8), ("sp_rom2.bin", 0x10000, 0x4e49c28e),
           ("sp_rom3.bin", 0x10000, 0x7065e840), ("sp_rom4.bin", 0x10000, 0x6a0e739d),
           ("sp_rom5.bin", 0x10000, 0x0e1ec30e), ("sp_rom6.bin", 0x10000, 0x581a50c1),
           ("sp_rom7.bin", 0x10000, 0x55c44764), ("sp_rom8.bin", 0x10000, 0x702735c9)]
ROM_AD1 =  ("2-1s", 0x10000, 0x850406b4)     # "adpcm1"
ROM_AD2 =  ("1-1u", 0x10000, 0x8b3e0789)     # "adpcm2"

CODE_SIZE  = 0x40000     # ROM 68000 mappata a 0x000000-0x03FFFF
SND_SIZE   = 0x10000     # spazio del Z80 sonoro
SNDOP_SIZE = 0x02000     # solo la parte cifrata ha un flusso opcode diverso
GFX_SIZE   = 0x80000     # tiles e sprites, prima della decodifica
CHR_SIZE   = 0x04000

N_CHARS = CHR_SIZE * 8 // (2 * 8 * 8)     # 1024 caratteri 8x8 a 2 bit
N_TILES = GFX_SIZE * 8 // (4 * 16 * 16)   # 4096 tile 16x16 a 4 bit


def read_rom(z, spec):
    name, ln, crc = spec
    try:
        info = z.getinfo(name)
    except KeyError:
        sys.exit(f"ERRORE: manca '{name}' nello zip. Serve il set 'cabal' (World, Joystick).")
    if info.CRC != crc:
        sys.exit(f"ERRORE: CRC di '{name}' = {info.CRC:08X}, atteso {crc:08X}.\n"
                 f"        Set sbagliato: serve 'cabal' (World, Joystick), non un bootleg\n"
                 f"        ne' una versione trackball.")
    data = z.read(name)
    if len(data) != ln:
        sys.exit(f"ERRORE: '{name}' e' {len(data)} byte, attesi {ln}")
    return data


def interlace(pezzi, total):
    """ROM_LOAD16_BYTE a coppie: il primo di ogni coppia va agli offset PARI,
    il secondo ai DISPARI, e ogni coppia occupa 2*len byte consecutivi."""
    out = bytearray(total)
    base = 0
    for i in range(0, len(pezzi), 2):
        pari, dispari = pezzi[i], pezzi[i + 1]
        n = len(pari) * 2
        out[base + 0:base + n:2] = pari
        out[base + 1:base + n:2] = dispari
        base += n
    return bytes(out)


# ======================================================== cifratura del Z80
# SEI80BU: identico in MAME (sei80bu.cpp) e FBNeo (seibusnd.cpp). E' lo stesso
# blocco gia' usato per Raiden e Toki su questa console — trascritto, non
# riscritto ([[feedback_porta_non_riprogettare]]).
def _bit(a, n): return (a >> n) & 1


def _bitswap8(v, *order):
    r = 0
    for i, b in enumerate(order):
        if v & (1 << b):
            r |= 1 << (7 - i)
    return r


def sei80bu_data(a, src):
    if _bit(a, 9) & _bit(a, 8):                        src ^= 0x80
    if _bit(a, 11) & _bit(a, 4) & _bit(a, 1):          src ^= 0x40
    if _bit(a, 11) & (~_bit(a, 8) & 1) & _bit(a, 1):   src ^= 0x04
    if _bit(a, 13) & (~_bit(a, 6) & 1) & _bit(a, 4):   src ^= 0x02
    if (~_bit(a, 11) & 1) & _bit(a, 9) & _bit(a, 2):   src ^= 0x01
    if _bit(a, 13) & _bit(a, 4):  src = _bitswap8(src, 7, 6, 5, 4, 3, 2, 0, 1)
    if _bit(a, 8) & _bit(a, 4):   src = _bitswap8(src, 7, 6, 5, 4, 2, 3, 1, 0)
    return src


def sei80bu_opcode(a, src):
    if _bit(a, 9) & _bit(a, 8):                        src ^= 0x80
    if _bit(a, 11) & _bit(a, 4) & _bit(a, 1):          src ^= 0x40
    if (~_bit(a, 13) & 1) & _bit(a, 12):               src ^= 0x20
    if (~_bit(a, 6) & 1) & _bit(a, 1):                 src ^= 0x10
    if (~_bit(a, 12) & 1) & _bit(a, 2):                src ^= 0x08
    if _bit(a, 11) & (~_bit(a, 8) & 1) & _bit(a, 1):   src ^= 0x04
    if _bit(a, 13) & (~_bit(a, 6) & 1) & _bit(a, 4):   src ^= 0x02
    if (~_bit(a, 11) & 1) & _bit(a, 9) & _bit(a, 2):   src ^= 0x01
    if _bit(a, 13) & _bit(a, 4):  src = _bitswap8(src, 7, 6, 5, 4, 3, 2, 0, 1)
    if _bit(a, 8) & _bit(a, 4):   src = _bitswap8(src, 7, 6, 5, 4, 2, 3, 1, 0)
    if _bit(a, 12) & _bit(a, 9):  src = _bitswap8(src, 7, 6, 4, 5, 3, 2, 1, 0)
    if _bit(a, 11) & (~_bit(a, 6) & 1): src = _bitswap8(src, 6, 7, 5, 4, 3, 2, 1, 0)
    return src


# ======================================================== decodifica grafica
# Per ogni pixel si prendono N bit da N posizioni date da `plane`, `xoff` e
# `yoff`, contate in BIT. Stessa funzione di romconv_toki.py.
def gfx_decode(src, n_tiles, w, h, planes, xoff, yoff, modulo):
    dst = bytearray(n_tiles * w * h)
    o = 0
    nb = len(planes)
    for c in range(n_tiles):
        base = c * modulo
        for y in range(h):
            yb = base + yoff[y]
            for x in range(w):
                px = 0
                for p, pl in enumerate(planes):
                    b = yb + pl + xoff[x]
                    px |= ((src[b >> 3] >> (7 - (b & 7))) & 1) << (nb - 1 - p)
                dst[o] = px
                o += 1
    return bytes(dst)


def step(start, n, inc):
    return [start + i * inc for i in range(n)]


# --- gli offset di cabal.cpp, trascritti riga per riga -----------------------
# static const gfx_layout text_layout = { 8,8, RGN_FRAC(1,1), 2, {0,4},
#     {3,2,1,0, 8+3,8+2,8+1,8+0}, {0*16,...,7*16}, 16*8 };
PLANE_CHR = [0, 4]
XOFF_CHR  = [3, 2, 1, 0, 11, 10, 9, 8]
YOFF_CHR  = step(0, 8, 16)
MOD_CHR   = 16 * 8

# static const gfx_layout tile_layout = { 16,16, RGN_FRAC(1,1), 4, {8,12,0,4},
#     {3,2,1,0, 16+3,..,16+0, 32*16+3,..,32*16+0, 33*16+3,..,33*16+0},
#     {0*32,...,15*32}, 64*16 };
PLANE_TIL = [8, 12, 0, 4]
XOFF_TIL  = ([3, 2, 1, 0] + [16 + 3, 16 + 2, 16 + 1, 16 + 0] +
             [32 * 16 + 3, 32 * 16 + 2, 32 * 16 + 1, 32 * 16 + 0] +
             [33 * 16 + 3, 33 * 16 + 2, 33 * 16 + 1, 33 * 16 + 0])
YOFF_TIL  = step(0, 16, 32)
MOD_TIL   = 64 * 16

# static const gfx_layout sprite_layout = { 16,16, RGN_FRAC(1,1), 4, {8,12,0,4},
#     {3,2,1,0, 16+3..16+0, 32+3..32+0, 48+3..48+0},
#     {30*32, 28*32, ... , 2*32, 0*32}, 64*16 };
# ⛔⛔ LE RIGHE SONO IN ORDINE INVERSO (la riga 0 sta a bit 30*32, l'ultima a 0)
#     e gli x-offset NON sono quelli dei tile: qui i quattro gruppi distano 16
#     bit, li' il terzo e il quarto saltano a 32*16. Due layout che si
#     somigliano e non sono uguali — copiarne uno per l'altro compila,
#     gira, e da' sprite illeggibili ([[feedback_costante_del_primo_caso]]).
PLANE_SPR = [8, 12, 0, 4]
XOFF_SPR  = ([3, 2, 1, 0] + [16 + 3, 16 + 2, 16 + 1, 16 + 0] +
             [32 + 3, 32 + 2, 32 + 1, 32 + 0] + [48 + 3, 48 + 2, 48 + 1, 48 + 0])
YOFF_SPR  = [(30 - 2 * i) * 32 for i in range(16)]
MOD_SPR   = 64 * 16


# ---------------------------------------------------------------- anteprime
FAKE_PAL = [(0, 0, 0), (60, 60, 90), (90, 90, 130), (120, 120, 160),
            (150, 150, 190), (180, 180, 220), (210, 210, 240), (255, 255, 255),
            (80, 30, 30), (140, 50, 40), (200, 80, 40), (240, 140, 40),
            (40, 90, 40), (60, 140, 60), (90, 190, 90), (255, 240, 160)]


def dump_tiles(path, pixels, tw, th, n, cols, trasp=None):
    try:
        from PIL import Image
    except ImportError:
        print("  (PIL assente: niente anteprime)")
        return
    rows = (n + cols - 1) // cols
    im = Image.new("RGB", (cols * (tw + 1) + 1, rows * (th + 1) + 1), (25, 25, 35))
    px = im.load()
    per = tw * th
    for t in range(n):
        gx, gy = 1 + (t % cols) * (tw + 1), 1 + (t // cols) * (th + 1)
        for y in range(th):
            for x in range(tw):
                v = pixels[t * per + y * tw + x] & 15
                px[gx + x, gy + y] = (0, 0, 0) if (trasp is not None and v == trasp) else FAKE_PAL[v]
    _os.makedirs(VERIFY_DIR, exist_ok=True)
    im.save(_os.path.join(VERIFY_DIR, path))
    print(f"  anteprima {VERIFY_DIR}/{path}")


# ---------------------------------------------------------------------- main
def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    verifica = "--verifica" in sys.argv
    zip_path = args[0] if args else _os.path.join("ROMS", "cabal.zip")
    if not _os.path.isfile(zip_path):
        sys.exit(f"ERRORE: non trovo {zip_path}")
    z = zipfile.ZipFile(zip_path)
    print(f"cabal.zip: {zip_path}")

    # ---- 68000 -------------------------------------------------------------
    # ⚠️ ORDINE DEI BYTE. MAME (region big-endian del 68000) mette "13.7h" agli
    # offset PARI e "11.6h" ai DISPARI. Musashi legge big-endian
    # (m[a]<<8 | m[a+1]), quindi vale la disposizione di MAME senza scambi.
    # ⭐ Non e' una deduzione: si controlla sul VETTORE DI RESET, che sta nelle
    # prime 8 byte. Con l'ordine sbagliato uscirebbero due numeri senza senso.
    code = interlace([read_rom(z, s) for s in ROM_68K], CODE_SIZE)
    ssp = int.from_bytes(code[0:4], "big")
    pc  = int.from_bytes(code[4:8], "big")
    print(f"  vettore di reset: SSP={ssp:06X}  PC={pc:06X}")
    if not (0x040000 <= ssp <= 0x050000 and pc < CODE_SIZE):
        sys.exit("ERRORE: vettore di reset assurdo -> l'ordine dei byte del 68000 e' sbagliato.\n"
                 f"        SSP deve stare nella RAM (0x040000-0x04FFFF) e PC dentro la ROM (<0x{CODE_SIZE:X}).")

    # ---- Z80 ---------------------------------------------------------------
    # 0x0000-0x1FFF cifrato dal SEI80BU (due flussi: dati e opcode),
    # 0x8000-0xFFFF in chiaro. In mezzo non c'e' niente (RAM e porte).
    z4, z3 = (read_rom(z, s) for s in ROM_Z80)
    snd = bytearray(SND_SIZE)
    snd[0x0000:0x2000] = z4
    snd[0x8000:0x10000] = z3
    sndop = bytearray(SNDOP_SIZE)
    for i in range(SNDOP_SIZE):
        s = snd[i]
        sndop[i] = sei80bu_opcode(i, s)
        snd[i]   = sei80bu_data(i, s)

    # ---- grafica -----------------------------------------------------------
    print("decodifica grafica (piani di bit -> 1 byte per pixel):")
    chars = gfx_decode(read_rom(z, ROM_CHR), N_CHARS, 8, 8,
                       PLANE_CHR, XOFF_CHR, YOFF_CHR, MOD_CHR)
    print(f"  caratteri : {len(chars):8d} byte  ({N_CHARS} da 8x8 a 2 bit)")

    bg_raw = interlace([read_rom(z, s) for s in ROM_BG], GFX_SIZE)
    bg = gfx_decode(bg_raw, N_TILES, 16, 16, PLANE_TIL, XOFF_TIL, YOFF_TIL, MOD_TIL)
    print(f"  fondale   : {len(bg):8d} byte  ({N_TILES} da 16x16 a 4 bit)")

    spr_raw = interlace([read_rom(z, s) for s in ROM_SPR], GFX_SIZE)
    spr = gfx_decode(spr_raw, N_TILES, 16, 16, PLANE_SPR, XOFF_SPR, YOFF_SPR, MOD_SPR)
    print(f"  sprite    : {len(spr):8d} byte  ({N_TILES} da 16x16 a 4 bit)")

    # ---- campioni ADPCM: le linee di DATO sono rimescolate ------------------
    # seibu_adpcm_device::decrypt() -> bitswap<8>(v, 7,5,3,1,6,4,2,0), chiamata
    # da init_cabal() su ENTRAMBE le ROM. Non e' protezione: e' il cablaggio
    # della scheda. Senza, i campioni sono rumore.
    def ad_decrypt(src):
        tab = bytes((((v >> 7) & 1) << 7) | (((v >> 5) & 1) << 6) |
                    (((v >> 3) & 1) << 5) | (((v >> 1) & 1) << 4) |
                    (((v >> 6) & 1) << 3) | (((v >> 4) & 1) << 2) |
                    (((v >> 2) & 1) << 1) | (v & 1) for v in range(256))
        return bytes(tab[b] for b in src)

    ad1 = ad_decrypt(read_rom(z, ROM_AD1))
    ad2 = ad_decrypt(read_rom(z, ROM_AD2))
    print(f"  campioni ADPCM: linee di dato rimesse a posto (2 x {len(ad1)} byte)")

    files = (("code.bin", code), ("snd.bin", bytes(snd)), ("sndop.bin", bytes(sndop)),
             ("chars.bin", chars), ("bg.bin", bg), ("spr.bin", spr),
             ("adpcm1.bin", ad1), ("adpcm2.bin", ad2))

    if verifica:
        print("--verifica: non scrivo niente. Dimensioni attese:")
        for name, data in files:
            print(f"  {name:11s} {len(data):8d} byte")
        return

    _os.makedirs(OUT_DIR, exist_ok=True)
    print("scrittura:")
    for name, data in files:
        with open(_os.path.join(OUT_DIR, name), "wb") as f:
            f.write(data)
        print(f"  {name:11s} {len(data):8d} byte")
    tot = sum(len(d) for _, d in files)
    print(f"  TOTALE      {tot:8d} byte  ({tot/1048576:.2f} MB)  in {OUT_DIR}/")

    # ---- anteprime ---------------------------------------------------------
    # ⭐ I due colori trasparenti sono DIVERSI e vengono dal driver:
    #    testo  -> set_transparent_pen(3)   (il layout e' a 2 bit: pen 0..3)
    #    sprite -> transpen(..., 0xf)
    #    fondale-> disegnato OPACO, quindi nessuna trasparenza da mostrare.
    dump_tiles("cabal_chars.png", chars, 8, 8, 256, 32, trasp=3)
    dump_tiles("cabal_bg.png",    bg,   16, 16, 128, 16)
    dump_tiles("cabal_spr.png",   spr,  16, 16, 128, 16, trasp=15)


if __name__ == "__main__":
    main()

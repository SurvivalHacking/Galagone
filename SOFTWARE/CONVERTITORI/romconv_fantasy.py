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
# romconv_fantasy.py — FANTASY (SNK / Rock-Ola 1981) per CABINATONE, dati su SD.
#
# Set MAME **fantasyu** (driver `src/mame/snk/snk6502.cpp`, riga
# `GAME( 1981, fantasyu, 0, fantasy, fantasyu, fantasy_state, empty_init, ROT90,
# "SNK (Rock-Ola license)", "Fantasy (US)", MACHINE_IMPERFECT_SOUND | ...)`).
# I 19 CRC qui sotto sono quelli di `ROM_START( fantasyu )`, file per file
# ([[feedback_set_rom_sbagliato_e_alias]]). ⚠️ Le zip `fantasy.zip` e
# `fantasyu.zip` di SPINNERINO sono IDENTICHE: e' `fantasyu` in tutt'e due.
#
# Ingresso : ROMS/fantasyu.zip
#            ROMS/fantasy_samples.zip (i 12 WAV della voce, ft_voi-0 .. ft_voi-b:
#            MAME non sintetizza l'HD38880, suona questi campioni)
# Uscita   : DA COPIARE SU SD/fantasy/
#   rom.bin    36864  programma 6502 $3000-$BFFF (ic12, ic07 .. ic17)
#   bg.bin      8192  512 caratteri dello SFONDO 8x8 a 2 bit: una uint16 per
#                     riga, pixel x nei bit 2x..2x+1 (x=0 = bit bassi)
#   snd.bin     6144  la ROM delle NOTE del chip snk6502 (fs_b, fs_a, fs_c)
#   pal.bin      128  64 colori RGB565 NATIVI: 0..31 primo piano, 32..63 sfondo
#   voce.bin          12 x (inizio, lunghezza) in campioni, poi i campioni a
#                     16 bit, ricampionati da 44,1 a 32 kHz (lineare)
#
# ⭐ Tutto trascritto dal driver di OGGI:
#   - TAVOLOZZA: `snk6502_state::snk6502_palette()` — pesi 0x21/0x47/0x97 per
#     rosso e verde, 0x52/0xad per il blu, 64 voci (ic7 primo piano, ic6 sfondo).
#     Il pen 0 dello sfondo lo sostituisce il firmware col colore di fondo
#     (`m_backcolor`, bit 0..2 di $2103): qui si scrive la tavola COMPLETA.
#   - SFONDO: `charlayout`, piani `{ 0, RGN_FRAC(1,2) }`, x da 0 a 7, con la
#     regola di gfx.cpp: il PRIMO piano e' il bit ALTO del pen e il bit b e'
#     `byte[b/8] & (0x80 >> (b%8))`.
#
# USO:  python romconv_fantasy.py
#       python romconv_fantasy.py --verifica   (non scrive: confronta byte per byte)
# ----------------------------------------------------------------------------
import zipfile, struct, wave, io

ZIP = "ROMS/fantasyu.zip"
ZIP_VOCE = "ROMS/fantasy_samples.zip"
OUT = "DA COPIARE SU SD/fantasy"
RATE = 32000                     # il clock dell'I2S del CABINATONE

ATTESI = {
    "ic12.cpu": (0x22CB2249, 0x1000), "ic07.cpu": (0x0E2880B6, 0x1000),
    "ic08.cpu": (0x4C331317, 0x1000), "ic09.cpu": (0x6AC1DBFC, 0x1000),
    "ic10.cpu": (0xC796A406, 0x1000), "ic14.cpu": (0x6F1F0698, 0x1000),
    "ic15.cpu": (0x5534D57E, 0x1000), "ic16.cpu": (0x6C2AEB6E, 0x1000),
    "ic17.cpu": (0xF6AA5DE1, 0x1000),
    "fs10ic50.bin": (0x86A801C3, 0x1000), "fs11ic51.bin": (0x9DFFF71C, 0x1000),
    "fantasy.ic7": (0x361A5E99, 0x20), "fantasy.ic6": (0x33D974F7, 0x20),
    "fs_b_51.bin": (0x48094EC5, 0x800), "fs_a_52.bin": (0x1D0316E8, 0x800),
    "fs_c_53.bin": (0x49FD4AE8, 0x800),
    "fs_d_7.bin": (0xA7EF4CC6, 0x800), "fs_e_8.bin": (0x19B8FB3E, 0x800),
    "fs_f_11.bin": (0x3A352E1F, 0x800),
}
# I nomi dei campioni nell'ordine di `fantasy_sample_names[]` (MAME): l'indice
# e' quello che la voce sceglie da `fantasy_table[]`.
VOCI = ["ft_voi-%x.wav" % i for i in range(12)]


def bit(region, b):
    """readbit() di gfx.cpp: bit b della regione, MSB per primo."""
    return 1 if region[b >> 3] & (0x80 >> (b & 7)) else 0


def rgb565(r, g, b):
    return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)


def tavolozza(prom):
    """snk6502_state::snk6502_palette(), trascritta (m_palette_val)."""
    out = []
    for v in prom:
        r = 0x21 * ((v >> 0) & 1) + 0x47 * ((v >> 1) & 1) + 0x97 * ((v >> 2) & 1)
        g = 0x21 * ((v >> 3) & 1) + 0x47 * ((v >> 4) & 1) + 0x97 * ((v >> 5) & 1)
        b = 0x52 * ((v >> 6) & 1) + 0xAD * ((v >> 7) & 1)
        out.append(rgb565(r, g, b))
    return out


def sfondo(region):
    """charlayout: 512 caratteri (RGN_FRAC(1,2) di 8 KB), piani { 0, RGN_FRAC(1,2) }."""
    meta = len(region) * 8 // 2
    righe = []
    for c in range(512):
        for y in range(8):
            v = 0
            for x in range(8):
                b = c * 64 + y * 8 + x
                pen = (bit(region, b) << 1) | bit(region, meta + b)
                v |= pen << (2 * x)
            righe.append(v)
    return righe


def ricampiona(campioni, da, a):
    """Lineare, da `da` Hz ad `a` Hz."""
    n = (len(campioni) * a) // da
    out = []
    for i in range(n):
        p = i * da / a
        k = int(p)
        f = p - k
        s0 = campioni[k]
        s1 = campioni[k + 1] if k + 1 < len(campioni) else s0
        out.append(int(round(s0 + (s1 - s0) * f)))
    return out


def voce():
    zf = zipfile.ZipFile(ZIP_VOCE)
    testa, dati, pos = [], [], 0
    for nome in VOCI:
        w = wave.open(io.BytesIO(zf.read(nome)))
        if w.getnchannels() != 1 or w.getsampwidth() != 2:
            _sys.exit("!! %s: serve mono a 16 bit" % nome)
        grezzi = w.readframes(w.getnframes())
        s = list(struct.unpack("<%dh" % (len(grezzi) // 2), grezzi))
        r = ricampiona(s, w.getframerate(), RATE)
        r = [max(-32768, min(32767, v)) for v in r]
        testa.append((pos, len(r)))
        dati.extend(r)
        pos += len(r)
    blob = b"".join(struct.pack("<II", a, b) for a, b in testa)
    blob += struct.pack("<%dh" % len(dati), *dati)
    print("  voce: 12 campioni, %d a 32 kHz (%.2f s)" % (len(dati), len(dati) / RATE))
    return blob


def costruisci():
    zf = zipfile.ZipFile(ZIP)
    dentro = {i.filename: i for i in zf.infolist()}
    d = {}
    for nome, (crc, dim) in ATTESI.items():
        if nome not in dentro:
            _sys.exit("!! manca %s dentro %s" % (nome, ZIP))
        info = dentro[nome]
        if info.file_size != dim:
            _sys.exit("!! %s: %d byte invece di %d" % (nome, info.file_size, dim))
        if info.CRC != crc:
            _sys.exit("!! %s: CRC %08X invece di %08X -> NON e' il set fantasyu"
                      % (nome, info.CRC, crc))
        d[nome] = zf.read(nome)
    print("  %d file su %d, dimensioni e CRC del set `fantasyu`: OK" % (len(d), len(ATTESI)))

    rom = b"".join(d[n] for n in ("ic12.cpu", "ic07.cpu", "ic08.cpu", "ic09.cpu", "ic10.cpu",
                                  "ic14.cpu", "ic15.cpu", "ic16.cpu", "ic17.cpu"))
    assert len(rom) == 0x9000
    bg = sfondo(d["fs10ic50.bin"] + d["fs11ic51.bin"])
    pal = tavolozza(d["fantasy.ic7"] + d["fantasy.ic6"])
    snd = d["fs_b_51.bin"] + d["fs_a_52.bin"] + d["fs_c_53.bin"]
    return {
        "rom.bin":  rom,
        "bg.bin":   b"".join(struct.pack("<H", v) for v in bg),
        "snd.bin":  snd,
        "pal.bin":  b"".join(struct.pack("<H", c) for c in pal),
        "voce.bin": voce(),
    }


def main():
    verifica = "--verifica" in _sys.argv
    for z in (ZIP, ZIP_VOCE):
        if not _os.path.isfile(z):
            _sys.exit("manca la zip: %s" % z)
    print("[romconv_fantasy] %s + %s" % (ZIP, ZIP_VOCE))
    file = costruisci()

    if verifica:
        diversi = 0
        for nome, dato in file.items():
            p = _os.path.join(OUT, nome)
            if not _os.path.isfile(p):
                print("  %-9s MANCA in staging" % nome); diversi += 1; continue
            vecchio = open(p, "rb").read()
            if vecchio == dato:
                print("  %-9s identico (%d byte)" % (nome, len(dato)))
            else:
                print("  %-9s DIVERSO" % nome); diversi += 1
        print("OK" if diversi == 0 else "!! %d file non combaciano" % diversi)
        _sys.exit(0 if diversi == 0 else 1)

    _os.makedirs(OUT, exist_ok=True)
    tot = 0
    for nome, dato in file.items():
        open(_os.path.join(OUT, nome), "wb").write(dato)
        print("  scritto %-9s %7d byte" % (nome, len(dato)))
        tot += len(dato)
    print("  TOTALE sulla SD: %d byte in %s/" % (tot, OUT))
    print("Fatto.")


if __name__ == "__main__":
    main()

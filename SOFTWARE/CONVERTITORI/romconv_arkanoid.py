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
# romconv_arkanoid.py - ARKANOID (set bootleg "arkangc", Game Corporation 1986)
#                       da ROMS/arkangc.zip agli header di machines/arkanoid/.
#
# Hardware, letto dalla FONTE (MAME src/mame/taito/arkanoid.cpp, branch master):
#   void arkanoid_state::arkanoid(machine_config &config) {
#       Z80(config, m_maincpu, 12_MHz_XTAL/2);                    // 6 MHz
#       ARKANOID_68705P5(config, m_mcuintf, 12_MHz_XTAL / 4);
#       m_screen->set_raw(12_MHz_XTAL/2, 384, 0, 256, 264, 16, 240);
#       PALETTE(config, m_palette, palette_device::RGB_444_PROMS, "proms", 512);
#       ym2149_device &aysnd(YM2149(config, "aysnd", 12_MHz_XTAL/4));  // 3 MHz
#       aysnd.set_flags(AY8910_SINGLE_OUTPUT | YM2149_PIN26_LOW);
#   }
#   void arkanoid_state::bootleg(machine_config &config) {
#       arkanoid(config);
#       m_maincpu->set_addrmap(AS_PROGRAM, &arkanoid_state::bootleg_map);
#       config.device_remove("mcu");                 // <- toglie SOLO l'MCU
#   }
# cioe' il bootleg tiene lo YM2149, e il quadro visibile e' 256x224 (Y da 16 a
# 239: le 16 righe di blanking sono i 2 tile row che il renderer salta).
# ADB (adb.arcadeitalia.net, query_mame arkangc): "256x224px R90", Vertical.
#
# ============================================================================
# ⭐⭐ TRE MODI, e il secondo e' quello che sostituisce un flash di verifica
#
#   python romconv_arkanoid.py                 genera machines/arkanoid/*.h
#   python romconv_arkanoid.py --verifica      NON scrive: riproduce gli header
#                                              del porting SPINNERINO che GIRA e
#                                              li confronta valore per valore
#   python romconv_arkanoid.py --sd            solo il .scr del logo per la SD
#
# Il confronto di `--verifica` prova TRE cose insieme
# ([[feedback_verify_against_source_not_copy]]): che ROMS/arkangc.zip e' il set
# giusto, che ogni passaggio di decodifica e' trascritto bene, e che i dati che
# finiscono nel binario sono **gli stessi che girano su hardware**.
#
# ⛔⛔ L'UNICA differenza voluta rispetto a SPINNERINO e' la TAVOLOZZA:
# `arkanoid_palette.h` di la' e' **byte-swapped** per il display SPI dell'ESP32
# (0x00F8 = rosso scritto al contrario). Il pannello DSI del CABINATONE vuole i
# valori NATIVI. `--verifica` rimette lo scambio apposta, cosi' dimostra che lo
# scambio e' l'unica cosa cambiata e non un secondo errore nascosto sotto.
# Stessa trappola gia' pagata su 1942, Bomb Jack, Burnin' Rubber e Nibbler.
# ============================================================================
import sys, os, re, zipfile, struct

ZIP      = os.path.join("ROMS", "arkangc.zip")
OUT_DIR  = os.path.join("machines", "arkanoid")

# Il porting che GIRA, da cui questo e' la trascrizione.
SORGENTE = os.path.join(
    "..", "SPINNERINO PLUS WIFI", "BACKUP SPINNERINO PLUS", "SPINNERINO",
    "machines", "arkanoid")

# logo del menu: il .scr che legge spinner_menu.cpp dalla SD
SD_DIR   = os.path.join("DA COPIARE SU SD", "arcade")


# ---------------------------------------------------------------- lettura zip
def leggi(zf, *nomi, atteso=None):
    disponibili = set(zf.namelist())
    for n in nomi:
        if n in disponibili:
            d = zf.read(n)
            if atteso is not None and len(d) != atteso:
                raise SystemExit("ERRORE: %s e' %d byte, attesi %d" % (n, len(d), atteso))
            return d
    raise SystemExit("ERRORE: nessuno fra %s dentro %s" % (nomi, ZIP))


# ------------------------------------------------------------------- decodifica
# charlayout di MAME (gfx_arkanoid): 4096 caratteri 8x8 a 3 piani di bit, un
# piano per ROM da 32 KB, MSB per primo dentro ogni byte.
#   static const gfx_layout charlayout = {
#       8,8, RGN_FRAC(1,3), 3,
#       { 2*RGN_FRAC(1,3), RGN_FRAC(1,3), 0 },
#       { STEP8(0,1) }, { STEP8(0,8) }, 8*8
#   };
# ⚠️ L'ordine dei piani NON e' 0,1,2: MAME mette per PRIMO (bit piu' alto) il
# terzo terzo della regione. Nel nostro impacchettamento il bit 0 e' `p0`.
def decodifica_tile(p0, p1, p2):
    n = len(p0) // 8
    fuori = []
    for t in range(n):
        for riga in range(8):
            b0 = p0[t * 8 + riga]
            b1 = p1[t * 8 + riga]
            b2 = p2[t * 8 + riga]
            v = 0
            for i, bit in enumerate(range(7, -1, -1)):
                px = ((b0 >> bit) & 1) | (((b1 >> bit) & 1) << 1) | (((b2 >> bit) & 1) << 2)
                v |= (px & 7) << (i * 4)      # 4 bit per pixel, pixel 0 nei bit bassi
            fuori.append(v)
    return fuori


# RGB_444_PROMS di MAME: ogni PROM da' 4 bit di intensita' nel nibble basso,
# espansi a 8 bit con `x * 0x11` (cioe' il nibble ripetuto).
def decodifica_tavolozza(pr, pg, pb, byteswap):
    n = min(len(pr), len(pg), len(pb))
    fuori = []
    for i in range(n):
        r4, g4, b4 = pr[i] & 0x0F, pg[i] & 0x0F, pb[i] & 0x0F
        r8, g8, b8 = (r4 << 4) | r4, (g4 << 4) | g4, (b4 << 4) | b4
        c = ((r8 & 0xF8) << 8) | ((g8 & 0xFC) << 3) | (b8 >> 3)
        fuori.append((((c & 0xFF) << 8) | (c >> 8)) if byteswap else c)
    return fuori


def costruisci():
    if not os.path.isfile(ZIP):
        raise SystemExit("ERRORE: manca %s" % ZIP)
    zf = zipfile.ZipFile(ZIP, "r")
    rom = leggi(zf, "arkgc.1", atteso=32768) + leggi(zf, "arkgc.2", atteso=32768)
    p0  = leggi(zf, "a75-03.rom", "a75-03.bin", atteso=32768)
    p1  = leggi(zf, "a75-04.rom", "a75-04.bin", atteso=32768)
    p2  = leggi(zf, "a75-05.rom", "a75-05.bin", atteso=32768)
    pr  = leggi(zf, "a75-07.bpr", atteso=512)
    pg  = leggi(zf, "a75-08.bpr", atteso=512)
    pb  = leggi(zf, "a75-09.bpr", atteso=512)
    return {
        "rom":     bytearray(rom),
        "tilemap": decodifica_tile(p0, p1, p2),
        "pal_nat": decodifica_tavolozza(pr, pg, pb, byteswap=False),
        "pal_swp": decodifica_tavolozza(pr, pg, pb, byteswap=True),
    }


# ------------------------------------------------- la prova che il set e' giusto
# Il vettore di RESET del Z80 e' l'istruzione a 0x0000. Se la zip fosse un altro
# set, o i due banchi fossero scambiati, questo non tornerebbe. Costa niente e
# non dipende dal CRC del file (che una zip ricompressa cambia).
def controlla_reset(rom):
    # arkgc.1 comincia con F3 ED 56 00 00 C3 A7 17 = DI ; IM 1 ; NOP NOP ; JP 17A7
    atteso = bytes([0xF3, 0xED, 0x56, 0x00, 0x00, 0xC3])
    ok = bytes(rom[0:6]) == atteso
    print("  vettore di avvio 0x0000: %s  (%s)" %
          (" ".join("%02X" % b for b in rom[0:8]), "OK" if ok else "DIVERSO"))
    return ok


# ------------------------------------------------------------------- scrittura
INTESTAZIONE = ("// Generato da romconv_arkanoid.py da ROMS/arkangc.zip.\n"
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

def scrivi_tile(path, nome, longs, per_tile=8):
    n = len(longs) // per_tile
    with open(path, "w", newline="\n") as f:
        f.write(INTESTAZIONE)
        f.write("// 4096 caratteri 8x8 a 3 piani, impacchettati 4 bit per pixel.\n")
        f.write("#define ARKANOID_NUM_TILES %d\n" % n)
        f.write("const unsigned long %s[%d][%d] = {\n" % (nome, n, per_tile))
        for t in range(n):
            r = longs[t * per_tile:(t + 1) * per_tile]
            f.write("  { " + ", ".join("0x%08XUL" % w for w in r) + " },\n")
        f.write("};\n")
    print("  scritto %s  (%d tile x %d righe)" % (path, n, per_tile))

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
# un'impaginazione piu' vecchia, i CRLF e la parola PROGMEM ([[feedback_python_converters]]).
def numeri(path, pattern=r"0[xX]([0-9a-fA-F]+)"):
    if not os.path.isfile(path):
        return None
    with open(path, "r", errors="ignore") as f:
        testo = f.read()
    corpo = testo[testo.index("{"):] if "{" in testo else testo
    return [int(m, 16) for m in re.findall(pattern, corpo)]

def confronta(nome, mio, suo):
    if suo is None:
        print("  %-34s SORGENTE ASSENTE" % nome)
        return False
    if len(mio) != len(suo):
        print("  %-34s DIVERSO: %d valori contro %d" % (nome, len(mio), len(suo)))
        return False
    for i, (a, b) in enumerate(zip(mio, suo)):
        if a != b:
            print("  %-34s DIVERSO: primo scarto all'indice %d (0x%X contro 0x%X)"
                  % (nome, i, a, b))
            return False
    print("  %-34s IDENTICO  (%d valori)" % (nome, len(mio)))
    return True

def verifica(d):
    print("[verifica] confronto con il porting che gira:")
    print("           %s" % SORGENTE)
    ok = 0
    tot = 0
    tot += 1; ok += confronta("arkanoid_rom_cpu   (65536 B)", list(d["rom"]),
                              numeri(os.path.join(SORGENTE, "arkanoid_rom_cpu.h")))
    tot += 1; ok += confronta("arkanoid_tilemap   (32768 L)", d["tilemap"],
                              numeri(os.path.join(SORGENTE, "arkanoid_tilemap.h")))
    # ⭐ Lo scambio dei byte RIMESSO: se anche solo questo confronto torna, e'
    # provato che fra le due tavolozze non c'e' NIENT'ALTRO di diverso.
    tot += 1; ok += confronta("arkanoid_palette   (scambio rimesso)", d["pal_swp"],
                              numeri(os.path.join(SORGENTE, "arkanoid_palette.h")))
    print("[verifica] %d confronti su %d identici" % (ok, tot))
    return ok == tot


# ------------------------------------------------------------- logo per la SD
# ⭐ Il logo del menu «GIOCHI SPINNER» sta sulla SD, come per Nibbler: e' la
# scelta dell'utente. La sorgente e' il logo TFT del porting SPINNERINO
# (`arkanoid_logo.h`, 224x96 RGB565 **byte-swapped**), decodificato e ingrandito.
# ⚠️ Ripiego dichiarato: 224x96 ingrandito a 513 px di larghezza viene MORBIDO.
# La stessa cosa era stata fatta per Ghosts'n Goblins e poi sostituita col
# marquee vero appena l'utente ne ha fornito uno. Se arriva un'immagine di
# ARKANOID, la si mette in ROMS/ e la si aggiunge a make_arcade_logos.py.
LOGO_SRC  = os.path.join(SORGENTE, "arkanoid_logo.h")
SCR_W     = 513          # la larghezza di tutte le card del menu

def scrivi_scr(path, w, h, pixels):
    with open(path, "wb") as f:
        f.write(struct.pack("<HHH", 0x5343, w, h))
        f.write(struct.pack("<%dH" % (w * h), *pixels))
    print("  scritto %s  (%dx%d, %d byte)" % (path, w, h, 6 + w * h * 2))

def logo_sd():
    vals = numeri(LOGO_SRC)
    if not vals:
        raise SystemExit("ERRORE: non leggo %s" % LOGO_SRC)
    lw, lh = 224, 96
    if len(vals) != lw * lh:
        raise SystemExit("ERRORE: il logo ha %d valori, attesi %d" % (len(vals), lw * lh))
    # ⛔ byte-swap TOLTO: quello serviva al display SPI dello SPINNERINO.
    nat = [((v & 0xFF) << 8) | (v >> 8) for v in vals]
    sc  = SCR_W / float(lw)
    ow, oh = SCR_W, int(round(lh * sc))
    out = [0] * (ow * oh)
    for y in range(oh):
        sy = min(lh - 1, int(y / sc))
        riga = sy * lw
        for x in range(ow):
            out[y * ow + x] = nat[riga + min(lw - 1, int(x / sc))]
    os.makedirs(SD_DIR, exist_ok=True)
    scrivi_scr(os.path.join(SD_DIR, "arkanoid.scr"), ow, oh, out)


# ------------------------------------------------------------------------ main
def main():
    modo = sys.argv[1] if len(sys.argv) > 1 else ""
    if modo == "--sd":
        print("[arkanoid] logo per la SD")
        logo_sd()
        return
    print("[arkanoid] set bootleg arkangc, da %s" % ZIP)
    d = costruisci()
    controlla_reset(d["rom"])
    if modo == "--verifica":
        sys.exit(0 if verifica(d) else 1)
    os.makedirs(OUT_DIR, exist_ok=True)
    scrivi_byte(os.path.join(OUT_DIR, "arkanoid_rom.h"), "arkanoid_rom", d["rom"],
                nota="arkgc.1 + arkgc.2. Il Z80 vede solo 0x0000-0xBFFF.")
    scrivi_tile(os.path.join(OUT_DIR, "arkanoid_tilemap.h"), "arkanoid_tilemap",
                d["tilemap"])
    scrivi_word(os.path.join(OUT_DIR, "arkanoid_palette.h"), "arkanoid_palette",
                d["pal_nat"],
                nota="512 colori RGB565 NATIVI (niente byte-swap: il pannello e' DSI).")
    logo_sd()
    print("[arkanoid] fatto.")

if __name__ == "__main__":
    main()

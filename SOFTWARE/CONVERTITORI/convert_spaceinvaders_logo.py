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
# convert_spaceinvaders_logo.py — il logo di SPACE INVADERS per il menu, DAL SORGENTE.
#
# ⭐ Nessun marquee da cercare in giro: il porting SPINNERINO PLUS si porta
# dietro `machines/spaceinvaders/spaceinvaders_logo.h`, cioe' il logo TFT 224x96 gia'
# ritagliato. Qui lo si decodifica e lo si ingrandisce per la card del menu
# SHOOT'EM UP VERTICALI. Stessa strada di GALAGA, Time Pilot e 1942.
#
# ⚠️ IL FORMATO E' DIVERSO DA QUELLO DI TIME PILOT, e va letto invece che
# indovinato ([[feedback_costante_del_primo_caso]]): `timeplt_logo.h` e' RLE con
# parola marcatore, `spaceinvaders_logo.h` e' **RAW** — lo dice la sua stessa
# intestazione, generata da convert_galagino_logos.py:
#     // 224x96 RGB565 byte-swap (ESP32 SPI BE), RAW format
#     const unsigned short spaceinvaders_logo[224*96] PROGMEM = { ... }
# Quindi 21.504 valori, uno per pixel, senza compressione.
#
# ⛔⛔ I COLORI SONO **BYTE-SWAPPED**: SPINNERINO pilota un display SPI, che
# vuole l'RGB565 coi byte scambiati. E' la stessa trappola che in `c1942.cpp`
# faceva il retino verde/rosso sul mare: qui si scambia in conversione.
#
# ⭐ USCITA: "machines/spaceinvaders/spaceinvaders_menu_logo.h" — 513x220 (la
# dimensione delle card degli altri giochi) **in FLASH**, non un .scr sulla SD:
# SPACE INVADERS non legge nulla dalla scheda, e il logo era l'ultima cosa che
# ce lo avrebbe costretto. Stessa scelta di GALAGA.
# ============================================================================
import re, sys

SRC = _os.path.join("machines", "spaceinvaders", "spaceinvaders_logo.h")
# ⛔ niente .scr: il logo va in FLASH (vedi il blocco in fondo a main())
HDR = _os.path.join("machines", "spaceinvaders", "spaceinvaders_menu_logo.h")
W, H = 224, 96
LARG = 513                    # la larghezza di tutti gli altri loghi del menu
ALT_MAX = 240


def leggi_header(path):
    txt = open(path, encoding="utf-8", errors="replace").read()
    # ⚠️ si parte dalla PRIMA graffa dopo il '=' dell'array: prima ci sono i
    #    #define della dimensione, che non fanno parte dei dati.
    corpo = txt.split("=", 1)[1]
    corpo = corpo.split("{", 1)[1].rsplit("}", 1)[0]
    return [int(x, 0) for x in re.findall(r"0[xX][0-9a-fA-F]+|\d+", corpo)]


def swap565(c):
    """byte-swapped -> nativo"""
    return ((c & 0xFF) << 8) | (c >> 8)


def main():
    if not _os.path.isfile(SRC):
        sys.exit(f"ERRORE: manca {SRC}")
    px = leggi_header(SRC)
    if len(px) != W * H:
        sys.exit(f"ERRORE: letti {len(px)} valori invece di {W*H} — "
                 f"il formato non e' il RAW atteso")

    try:
        from PIL import Image
    except ImportError:
        sys.exit("ERRORE: serve PIL")

    im = Image.new("RGB", (W, H))
    dati = []
    for c in px:
        n = swap565(c)
        dati.append((((n >> 11) & 31) << 3, ((n >> 5) & 63) << 2, (n & 31) << 3))
    im.putdata(dati)

    # quanti pixel non neri? se sono pochissimi la lettura e' andata storta
    non_neri = sum(1 for d in dati if d != (0, 0, 0))
    print(f"letti {len(px)} pixel, {non_neri} non neri "
          f"({100.0*non_neri/len(px):.1f}%)")
    if non_neri < len(px) // 50:
        sys.exit("ERRORE: quasi tutto nero — la lettura non ha funzionato")

    h = round(H * LARG / W)
    if h > ALT_MAX:
        h = ALT_MAX
        w = round(W * h / H)
    else:
        w = LARG
    im = im.resize((w, h), Image.LANCZOS)

    px565 = [((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3) for r, g, b in im.getdata()]

    # ⭐ IL LOGO VA IN FLASH. Space Invaders non tocca la SD per nulla — ROM,
    #    grafica e suoni stanno tutti negli header — e il logo del menu era
    #    l'unica cosa rimasta fuori. Messo in flash, il gioco e' completo nel
    #    binario e non c'e' NIENTE da copiare sulla scheda.
    #    ⚠️ Il formato e' quello del .scr degli altri giochi, gia' scalato a
    #    513x220: il menu lo disegna con lo stesso memcpy, senza scalare niente.
    #    ⛔ NON si scrive piu' nessun .scr in «DA COPIARE SU SD»: un file che
    #    nessuno legge in quella cartella e' un file ORFANO, cioe' proprio il
    #    segnale che nel progetto significa «qualcosa e' stato sostituito»
    #    ([[feedback_harness_orfani_segnalano_rollback]]). Se un giorno servisse
    #    tornare alla SD, basta rimettere qui la scrittura del .scr e togliere
    #    `logo_flash` dalla riga di SPACE INVADERS in shmup_menu.cpp.
    with open(HDR, "w", encoding="utf-8", newline="\r\n") as f:
        f.write("// Generato da convert_spaceinvaders_logo.py — NON modificare a mano.\n")
        f.write(f"// Logo del menu, {w}x{h} RGB565 NATIVO (pannello DSI), RAW.\n")
        f.write("// Stesso formato e stessa dimensione delle card .scr degli altri\n")
        f.write("// giochi, ma in FLASH: SPACE INVADERS non legge NIENTE dalla microSD.\n")
        f.write("#ifndef SPACEINVADERS_MENU_LOGO_H\n#define SPACEINVADERS_MENU_LOGO_H\n")
        f.write(f"#define SPACEINVADERS_MENU_LOGO_W {w}\n#define SPACEINVADERS_MENU_LOGO_H_PX {h}\n")
        f.write("const unsigned short spaceinvaders_menu_logo[SPACEINVADERS_MENU_LOGO_W * "
                "SPACEINVADERS_MENU_LOGO_H_PX] = {\n")
        for i in range(0, len(px565), 16):
            f.write("  " + ",".join("0x%04X" % v for v in px565[i:i + 16]) +
                    ("," if i + 16 < len(px565) else "") + "\n")
        f.write("};\n#endif\n")
    print(f"{HDR}: {w}x{h}, {len(px565)*2} byte di flash")

    _os.makedirs("_verify_gfx", exist_ok=True)
    im.save(_os.path.join("_verify_gfx", "spaceinvaders_logo_check.png"))
    print("controllo visivo: _verify_gfx/spaceinvaders_logo_check.png")


if __name__ == "__main__":
    main()

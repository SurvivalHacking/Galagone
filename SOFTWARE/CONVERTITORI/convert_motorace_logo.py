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
# convert_motorace_logo.py — il logo di MOTORACE USA per il menu, DAL SORGENTE.
#
# ⭐ Nessun marquee da cercare in giro: il porting SPINNERINO PLUS si porta
# dietro `machines/motorace/motorace_logo.h`, cioe' il logo TFT 224x96 gia'
# ritagliato. Qui lo si decodifica e lo si ingrandisce per la card del menu
# GIOCHI ARCADE. Stessa strada di Galaga, Space Invaders, Time Pilot e 1942.
#
# Il formato lo dice l'intestazione dell'header stesso, e si legge invece di
# indovinarlo ([[feedback_costante_del_primo_caso]]):
#     // 224x96 RGB565 byte-swap (ESP32 SPI BE), RAW format
#     const unsigned short motorace_logo[224*96] PROGMEM = { ... }
# cioe' 21.504 valori, uno per pixel, senza compressione — come Galaga (mentre
# `timeplt_logo.h`, per dire, e' RLE con parola marcatore).
#
# ⛔⛔ I COLORI SONO **BYTE-SWAPPED**: SPINNERINO pilota un display SPI, che
# vuole l'RGB565 coi byte scambiati. E' la stessa trappola che in `c1942.cpp`
# faceva il retino verde/rosso sul mare: qui si scambia in conversione.
#
# ⭐ USCITA: "machines/motorace/motorace_menu_logo.h" — 513 px di larghezza (la
# dimensione delle card degli altri giochi) **in FLASH**, non un .scr sulla SD:
# MOTORACE non legge nulla dalla scheda, e il logo era l'ultima cosa che ce lo
# avrebbe costretto.
# ============================================================================
import re, sys

SRC = _os.path.join("machines", "motorace", "motorace_logo.h")
# ⛔ niente .scr: il logo va in FLASH (vedi il blocco in fondo a main())
HDR = _os.path.join("machines", "motorace", "motorace_menu_logo.h")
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

    # ⭐ IL LOGO VA IN FLASH. MOTORACE non tocca la SD per nulla — ROM, ROM
    #    sonora, grafica e colori stanno tutti negli header — e il logo del menu
    #    era l'unica cosa rimasta fuori. Messo in flash, il gioco e' completo nel
    #    binario e non c'e' NIENTE da copiare sulla scheda.
    #    ⚠️ Il formato e' quello del .scr degli altri giochi, gia' scalato: il
    #    menu lo disegna con lo stesso memcpy, senza scalare niente.
    #    ⛔ NON si scrive nessun .scr in «DA COPIARE SU SD»: un file che nessuno
    #    legge in quella cartella e' un file ORFANO, cioe' proprio il segnale che
    #    in questo progetto significa «qualcosa e' stato sostituito»
    #    ([[feedback_harness_orfani_segnalano_rollback]]).
    with open(HDR, "w", encoding="utf-8", newline="\r\n") as f:
        f.write("// Generato da convert_motorace_logo.py - NON modificare a mano.\n")
        f.write(f"// Logo del menu, {w}x{h} RGB565 NATIVO (pannello DSI), RAW.\n")
        f.write("// Stesso formato e stessa dimensione delle card .scr degli altri\n")
        f.write("// giochi, ma in FLASH: MOTORACE non legge NIENTE dalla microSD.\n")
        f.write("#ifndef MOTORACE_MENU_LOGO_H\n#define MOTORACE_MENU_LOGO_H\n")
        f.write(f"#define MOTORACE_MENU_LOGO_W {w}\n#define MOTORACE_MENU_LOGO_H_PX {h}\n")
        f.write("const unsigned short motorace_menu_logo[MOTORACE_MENU_LOGO_W * "
                "MOTORACE_MENU_LOGO_H_PX] = {\n")
        for i in range(0, len(px565), 16):
            f.write("  " + ",".join("0x%04X" % v for v in px565[i:i + 16]) +
                    ("," if i + 16 < len(px565) else "") + "\n")
        f.write("};\n#endif\n")
    print(f"{HDR}: {w}x{h}, {len(px565)*2} byte di flash")

    _os.makedirs("_verify_gfx", exist_ok=True)
    im.save(_os.path.join("_verify_gfx", "motorace_logo_check.png"))
    print("controllo visivo: _verify_gfx/motorace_logo_check.png")


if __name__ == "__main__":
    main()

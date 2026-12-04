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
# convert_arkanoid2_logo.py - il logo di ARKANOID 2 per il menu GIOCHI SPINNER.
#
# ⭐ Nessun marquee da cercare in giro: il porting SPINNERINO PLUS si porta
# dietro `machines/arkanoid2/arkanoid2_logo.h`, cioe' il logo TFT 224x96 gia'
# ritagliato e approvato dall'utente. Qui si decodifica e si ingrandisce alla
# misura delle card del menu (513 px di larghezza, come tutte le altre).
#
# ⚠️ IL FORMATO E' **RAW**, non RLE: lo dice l'intestazione dell'header stesso
# («RGB565 byte-swap (ESP32 SPI BE), RAW format») e va LETTA invece che
# indovinata — Galaga e Space Invaders erano RAW, Time Pilot, Bomb Jack e
# Commando sono compressi ([[feedback_costante_del_primo_caso]]). Il controllo
# che chiude la questione e' il CONTEGGIO: 224*96 = 21.504 valori esatti.
#
# ⛔⛔ I COLORI SONO **BYTE-SWAPPED** (SPINNERINO pilota un display SPI). Qui si
# raddrizzano in conversione, perche' il menu li blitta cosi' come sono.
#
# ⭐⭐ USCITA in FLASH, non .scr sulla SD, e la ragione NON e' la coerenza con
# il file accanto: ARKANOID 1 ha il suo logo sulla SD, ma quel file l'utente
# l'ha gia' copiato il 2026-08-22. Questo e' NUOVO, e la lista GIOCHI SPINNER si
# incontra anche RIENTRANDO da un gioco, cioe' subito dopo un flash: un logo su
# SD vorrebbe dire «dopo il flash non c'e'»
# ([[feedback_asset_dove_lo_incontra_l_utente]]). Il campo `logo_flash` della
# tabella di spinner_menu.cpp esisteva gia' apposta e finora non lo usava
# nessuno.
# ⭐ Costo: 513 x 220 x 2 = 225.720 byte di FLASH, ZERO di RAM interna (e' un
# `const` in `.rodata`, mappata da flash - verificato con `nm` su calib_bg).
# ============================================================================
import re, sys

W, H     = 224, 96                       # il logo TFT di SPINNERINO
LARG     = 513                           # la larghezza di tutti gli altri loghi
SRC      = _os.path.join("..", "SPINNERINO PLUS WIFI", "BACKUP SPINNERINO PLUS",
                         "SPINNERINO", "machines", "arkanoid2", "arkanoid2_logo.h")
HDR      = _os.path.join("machines", "arkanoid2", "arkanoid2_menu_logo.h")
PREF     = "ARKANOID2"


def leggi_header(path):
    if not _os.path.isfile(path):
        raise SystemExit("ERRORE: non trovo %s" % path)
    txt = open(path, encoding="utf-8", errors="replace").read()
    corpo = txt.split("{", 1)[1].rsplit("}", 1)[0]
    return [int(x, 0) for x in re.findall(r"0[xX][0-9a-fA-F]+", corpo)]


def main():
    v = leggi_header(SRC)
    if len(v) != W * H:
        raise SystemExit("ERRORE: il logo ha %d valori, attesi %d (RAW 224x96)"
                         % (len(v), W * H))
    # ⛔ byte-swap TOLTO: serviva al display SPI dello SPINNERINO.
    nat = [((x & 0xFF) << 8) | (x >> 8) for x in v]

    sc     = LARG / float(W)
    ow, oh = LARG, int(round(H * sc))
    out    = [0] * (ow * oh)
    for y in range(oh):
        riga = min(H - 1, int(y / sc)) * W
        for x in range(ow):
            out[y * ow + x] = nat[riga + min(W - 1, int(x / sc))]

    with open(HDR, "w", newline="\n") as f:
        f.write("// Generato da convert_arkanoid2_logo.py - NON modificare a mano.\n")
        f.write("// Logo del menu, %dx%d RGB565 NATIVO (pannello DSI), RAW.\n" % (ow, oh))
        f.write("// Stesso formato e stessa dimensione delle card .scr degli altri\n")
        f.write("// giochi, ma in FLASH: ARKANOID 2 non legge NIENTE dalla microSD.\n")
        f.write("#ifndef %s_MENU_LOGO_H\n#define %s_MENU_LOGO_H\n" % (PREF, PREF))
        f.write("#define %s_MENU_LOGO_W %d\n" % (PREF, ow))
        f.write("#define %s_MENU_LOGO_H_PX %d\n" % (PREF, oh))
        f.write("const unsigned short %s_menu_logo[%s_MENU_LOGO_W * %s_MENU_LOGO_H_PX] = {\n"
                % (PREF.lower(), PREF, PREF))
        for i in range(0, len(out), 16):
            f.write("  " + ",".join("0x%04X" % c for c in out[i:i + 16]) + ",\n")
        f.write("};\n#endif\n")
    print("scritto %s  (%dx%d, %d valori)" % (HDR, ow, oh, len(out)))


if __name__ == "__main__":
    main()

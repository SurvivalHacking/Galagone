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
# convert_supercobra_logo.py — il logo di SUPER COBRA per il menu GIOCHI ARCADE.
#
# ⭐ LA SORGENTE E' IL PORTING SPINNERINO, come ha chiesto l'utente:
#    `machines/supercobra/supercobra_logo.h`, cioe' il logo 224x96 del carosello
#    di quel progetto. Qui si DECODIFICA e si salva come
#    `LOGHI/supercobra logo.png`, che poi `make_arcade_logos.py` ingrandisce a
#    513x220 e scrive in `DA COPIARE SU SD/arcade/scobra.scr`.
#    E' la stessa strada gia' usata per FROGGER (`LOGHI/frogger logo.png`).
#
# ---------------------------------------------------------------- il formato
# L'header non e' un'immagine grezza: e' un **RLE a marcatore**, e le due cose
# che non si indovinano sono queste.
#   · Il PRIMO valore dell'array e' il MARCATORE (qui 1).
#   · Poi si scorre: un valore diverso dal marcatore e' un pixel; il marcatore
#     introduce una tripletta `marcatore, n, valore` che vale **n+1 pixel**
#     uguali — non n.
# ⭐ Il «+1» non e' stato dedotto, e' stato MISURATO: con `n` si ottengono
#    20.447 pixel invece dei 224x96 = 21.504 attesi, e la differenza (1.057) e'
#    esattamente il numero di triplette. Con `n+1` il conto torna esatto.
# ⭐⭐ E la prova vera e' un CONFRONTO CON UNA FONTE INDIPENDENTE, non col
#    proprio ragionamento ([[feedback_verify_against_source_not_copy]]):
#    l'immagine decodificata e' confrontata con `logos/supercobra.png` di
#    galagino-main — il PNG da cui l'header fu generato — e viene **0 pixel
#    diversi su 21.504**. Due strade indipendenti che danno lo stesso risultato.
#
# ⛔⛔ E i valori dell'header sono **RGB565 BYTE-SWAPPED**: SPINNERINO scrive su
#    un display SPI. Qui si rigirano prima di ricostruire i colori — la solita
#    prima trappola di ogni porting da quel progetto.
#
# USO:  python convert_supercobra_logo.py
#       poi:  python make_arcade_logos.py   (che produce lo .scr per la SD)
# ============================================================================
import os
import re
import sys

try:
    from PIL import Image
except ImportError:
    sys.exit("ERRORE: serve Pillow (pip install pillow)")

SPIN_H = os.path.join("..", "SPINNERINO PLUS WIFI", "BACKUP SPINNERINO PLUS",
                      "SPINNERINO", "machines", "supercobra", "supercobra_logo.h")
# il PNG originale di galagino-main, usato SOLO come controprova
RIF = os.path.join("..", "SPECK OILER PROJECT", "galagino-main",
                   "logos", "supercobra.png")

OUT_PNG   = os.path.join("LOGHI", "supercobra logo.png")
OUT_CHECK = os.path.join("_verify_gfx", "supercobra_logo_check.png")

LOGO_W, LOGO_H = 224, 96


def valori(path):
    txt = open(path, encoding="utf-8", errors="replace").read()
    txt = re.sub(r"/\*.*?\*/", " ", txt, flags=re.S)
    txt = re.sub(r"//[^\n]*", " ", txt)
    corpo = txt[txt.find("{"):]
    return [int(t, 0) for t in
            re.findall(r"0[xX][0-9a-fA-F]+|(?<![\w.])\d+(?![\w.])", corpo)]


def srotola(v):
    """RLE a marcatore -> lista di pixel. La tripletta vale n+1, vedi sopra."""
    marcatore = v[0]
    out, i, triplette = [], 1, 0
    while i < len(v):
        if v[i] == marcatore:
            n, val = v[i + 1], v[i + 2]
            out.extend([val] * (n + 1))
            i += 3
            triplette += 1
        else:
            out.append(v[i])
            i += 1
    return out, marcatore, triplette


def a_immagine(pixel):
    im = Image.new("RGB", (LOGO_W, LOGO_H))
    px = im.load()
    for k, c in enumerate(pixel):
        c = ((c & 0xFF) << 8) | ((c >> 8) & 0xFF)          # via il byte-swap SPI
        r = ((c >> 11) & 31) * 255 // 31
        g = ((c >> 5) & 63) * 255 // 63
        b = (c & 31) * 255 // 31
        px[k % LOGO_W, k // LOGO_W] = (r, g, b)
    return im


def main():
    if not os.path.isfile(SPIN_H):
        sys.exit("ERRORE: non trovo %s" % SPIN_H)

    v = valori(SPIN_H)
    pixel, marcatore, triplette = srotola(v)
    print("header: %d valori, marcatore %d, %d triplette RLE"
          % (len(v), marcatore, triplette))
    print("srotolato: %d pixel (attesi %d)  %s"
          % (len(pixel), LOGO_W * LOGO_H,
             "OK" if len(pixel) == LOGO_W * LOGO_H else "<<< NON TORNA"))
    if len(pixel) != LOGO_W * LOGO_H:
        sys.exit(1)

    im = a_immagine(pixel)

    # ---- la controprova contro la fonte esterna ---------------------------
    if os.path.isfile(RIF):
        rif = Image.open(RIF).convert("RGB")
        if rif.size != (LOGO_W, LOGO_H):
            print("  (il PNG di riferimento e' %dx%d, salto il confronto)" % rif.size)
        else:
            a, b = im.load(), rif.load()
            diversi = sum(1 for y in range(LOGO_H) for x in range(LOGO_W)
                          if max(abs(a[x, y][k] - b[x, y][k]) for k in range(3)) > 10)
            print("confronto con logos/supercobra.png di galagino-main: "
                  "%d pixel diversi su %d  %s"
                  % (diversi, LOGO_W * LOGO_H, "OK" if diversi == 0 else "<<< GUARDARE"))
    else:
        print("  (galagino-main non trovato: niente controprova esterna)")

    os.makedirs(os.path.dirname(OUT_PNG), exist_ok=True)
    im.save(OUT_PNG)
    print("scritto %s (%dx%d)" % (OUT_PNG, LOGO_W, LOGO_H))

    # un ingrandimento a occhio nudo, per guardarlo prima di copiare sulla SD
    os.makedirs(os.path.dirname(OUT_CHECK), exist_ok=True)
    im.resize((LOGO_W * 3, LOGO_H * 3), Image.NEAREST).save(OUT_CHECK)
    print("scritto %s (anteprima 3x)" % OUT_CHECK)
    return 0


if __name__ == "__main__":
    sys.exit(main())

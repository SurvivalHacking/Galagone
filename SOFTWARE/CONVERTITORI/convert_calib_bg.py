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
# convert_calib_bg.py — lo sfondo DEDICATO del menu CALIBRAZIONE DISPLAY,
# da JPEG a header C in FLASH.
#
# ⭐ PERCHE' IN FLASH e non un `.scr` sulla SD accanto a `menubg.scr`: il menu
# della calibrazione comanda il MOTORE, e il suo sorgente dice esplicitamente
# che «la SD si legge SOLO all'ingresso, prima di qualunque movimento». Mettendo
# lo sfondo nel binario quella lettura sparisce del tutto — una dipendenza in
# meno proprio nel menu che muove il pannello — e all'utente non resta niente da
# copiare. Prezzo: **1.228.800 byte di flash** (1024x600x2), su 15 MB di
# partizione.
#
# ⚠️ Il ritaglio e' **COVER, non stretch**: la foto e' 1344x784 (1,714) e il
# pannello 1024x600 (1,707) — praticamente lo stesso rapporto, quindi si perde
# meno dell'1% su un lato e NIENTE si deforma. Su un logo la regola del progetto
# e' lo stretch ([[feedback_logo_stretch_fit]]), ma qui e' una FOTOGRAFIA a tutto
# schermo: deformarla si vedrebbe subito sui cabinati verticali.
#
# ⛔ RGB565 **NATIVO** (niente byte-swap): il pannello e' DSI, e il menu fa una
# `memcpy` diretta in `g_fb`. E' il contrario dei dati dei giochi, che vengono da
# SPINNERINO e sono scambiati.
#
# USO: python convert_calib_bg.py
# ============================================================================
import sys

W, H = 1024, 600
SRC = _os.path.join("LOGHI", "sfondo per menu calibrazione display.jpeg")
HDR = _os.path.join("machines", "calib", "calib_bg.h")

try:
    from PIL import Image
except ImportError:
    sys.exit("ERRORE: serve PIL")

if not _os.path.isfile(SRC):
    sys.exit("ERRORE: manca %s" % SRC)

im = Image.open(SRC).convert("RGB")
print("sorgente: %dx%d (rapporto %.4f), pannello %dx%d (%.4f)"
      % (im.size[0], im.size[1], im.size[0] / im.size[1], W, H, W / H))

# --- COVER: si scala al minimo che copre, poi si ritaglia al centro ---------
s = max(W / im.size[0], H / im.size[1])
nw, nh = int(round(im.size[0] * s)), int(round(im.size[1] * s))
im = im.resize((nw, nh), Image.LANCZOS)
ox, oy = (nw - W) // 2, (nh - H) // 2
im = im.crop((ox, oy, ox + W, oy + H))
print("  scalata a %dx%d e ritagliata al centro -> %dx%d "
      "(persi %d px in larghezza, %d in altezza)" % (nw, nh, W, H, nw - W, nh - H))

px = [((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
      for r, g, b in list(im.convert("RGB").getdata())]

_os.makedirs(_os.path.dirname(HDR), exist_ok=True)
with open(HDR, "w", encoding="utf-8", newline="\r\n") as f:
    f.write("// Generato da convert_calib_bg.py - NON modificare a mano.\n")
    f.write("// Sfondo del menu CALIBRAZIONE DISPLAY, %dx%d RGB565 NATIVO (DSI).\n" % (W, H))
    f.write("// In FLASH: questo menu comanda il motore e non deve dipendere dalla SD.\n")
    f.write("#ifndef CALIB_BG_H\n#define CALIB_BG_H\n")
    f.write("#define CALIB_BG_W %d\n#define CALIB_BG_H_PX %d\n" % (W, H))
    f.write("const unsigned short calib_bg[CALIB_BG_W * CALIB_BG_H_PX] = {\n")
    for i in range(0, len(px), 16):
        f.write("  " + ",".join("0x%04X" % v for v in px[i:i + 16]) +
                ("," if i + 16 < len(px) else "") + "\n")
    f.write("};\n#endif\n")
print("  -> %s: %d byte di flash" % (HDR, len(px) * 2))

_os.makedirs("_verify_gfx", exist_ok=True)
chk = _os.path.join("_verify_gfx", "calib_bg_check.png")
im.save(chk)
print("  controllo visivo: %s" % chk)
# ⚠️ ASCII PURO nei print: su Windows la console e' cp1252 e un carattere come
# la stella FA CRASHARE lo script (`UnicodeEncodeError: charmap`) DOPO aver gia'
# scritto l'header — sembra riuscito e invece esce con errore.
# [[feedback_python_converters]], e ci sono ricascato scrivendo proprio questo file.
print("\nOra `python _verify_gfx/mk_calib_sfondo.py` per vedere la schermata "
      "completa ai vari livelli di attenuazione.")

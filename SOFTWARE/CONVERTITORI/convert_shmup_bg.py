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
# convert_shmup_bg.py — lo sfondo del menu SHOOT'EM UP VERTICALI nel layout
# COL PANNELLO GIRATO, da JPEG a header C in FLASH.
#
# ⭐⭐ PERCHE' IN FLASH e non un .scr sulla SD accanto a `menubg.scr`: questo
# sfondo si vede in UN caso solo — quando si ESCE da un gioco verticale e si
# rientra nella lista col monitor ancora girato. E' quindi l'unico che l'utente
# incontra "di ritorno", quando l'ultima cosa che ha fatto e' stata un FLASH:
# un file da copiare a mano a parte significa esattamente il referto del
# 2026-08-20, «dopo il flash non c'e'». In flash non c'e' niente da copiare e
# non c'e' modo di sbagliare. E' la stessa scelta gia' fatta, per una ragione
# parente, dallo sfondo della CALIBRAZIONE ([[convert_calib_bg.py]]).
# Prezzo: **1.228.800 byte di flash** (600x1024x2) su 15 MB di partizione.
# ⭐ In piu' si risparmia una lettura da SD di 1,2 MB all'ingresso nel menu.
#
# ⚠️ LA GEOMETRIA E' 600x1024, NON 1024x600. `sm_draw_vert()` compone su un
# canvas VERTICALE — il quadro come lo vede il giocatore — e solo dopo lo ruota
# dentro il framebuffer del pannello. Prendere la misura dal menu orizzontale
# accanto e' esattamente [[feedback_costante_del_primo_caso]].
#
# ⚠️ Il ritaglio e' **COVER, non stretch**: la foto e' 784x1344 (0,583) e il
# canvas 600x1024 (0,586) — praticamente lo stesso rapporto, si perdono 5 px in
# altezza e NIENTE si deforma. Lo stretch e' la regola dei LOGO
# ([[feedback_logo_stretch_fit]]), non di una fotografia a tutto schermo.
#
# ⭐ ATTENUAZIONE UNIFORME AL 30% (chiesta dall'utente), COTTA QUI DENTRO e non
# applicata dal firmware come fa `CB_SFONDO_PCT` in calib_menu.cpp: questo menu
# ridisegna 614.400 pixel a ogni pressione di tasto, e attenuarli a runtime
# costerebbe ~2,4 MB di traffico per ridisegno — quasi quanto la rotazione a
# blocchi che si e' appena ottimizzata
# ([[feedback_passo_potenza_di_due_azzera_la_cache]]). Cotta nell'header, il
# ridisegno resta una `memcpy` e basta.
# ⚠️ Niente RAMPE come negli altri sfondi (make_menu_bg.py): li' i testi stanno
# in due fasce, qui coprono TUTTA l'altezza — titolo y=40/90, logo y=190, lista
# da y=560, comandi y=940 e 970. Una rampa scurirebbe proprio la fascia che
# regge la lista.
#
# ⛔ RGB565 **NATIVO** (niente byte-swap): il pannello e' DSI e il menu fa una
# `memcpy` diretta nel canvas. E' il contrario dei dati dei giochi, che vengono
# da SPINNERINO e sono scambiati.
#
# USO: python convert_shmup_bg.py
#      poi `python "ROM CONVERTER PY/mk_shmup_sfondo.py"` per vedere la
#      schermata completa prima di flashare.
# ============================================================================
import sys

W, H = 600, 1024                 # il CANVAS verticale (LCD_V_RES x LCD_H_RES)
PCT  = 30                        # quanto RESTA della foto, in percentuale
SRC  = _os.path.join("LOGHI", "sfondo menu shmup verticali.jpeg")
HDR  = _os.path.join("machines", "shmup", "shmup_bg_vert.h")

try:
    from PIL import Image
except ImportError:
    sys.exit("ERRORE: serve PIL")

if not _os.path.isfile(SRC):
    sys.exit("ERRORE: manca %s" % SRC)

im = Image.open(SRC).convert("RGB")
print("sorgente: %dx%d (rapporto %.4f), canvas %dx%d (%.4f)"
      % (im.size[0], im.size[1], im.size[0] / im.size[1], W, H, W / H))

# --- COVER: si scala al minimo che copre, poi si ritaglia al centro ---------
s = max(W / im.size[0], H / im.size[1])
nw, nh = int(round(im.size[0] * s)), int(round(im.size[1] * s))
im = im.resize((nw, nh), Image.LANCZOS)
ox, oy = (nw - W) // 2, (nh - H) // 2
im = im.crop((ox, oy, ox + W, oy + H))
print("  scalata a %dx%d e ritagliata al centro -> %dx%d "
      "(persi %d px in larghezza, %d in altezza)" % (nw, nh, W, H, nw - W, nh - H))

# --- attenuazione uniforme, PRIMA di scendere a RGB565 ---------------------
if PCT < 100:
    im = im.point(lambda v: (v * PCT) // 100)
    print("  attenuata al %d%% (uniforme, nessuna rampa)" % PCT)

px = [((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
      for r, g, b in list(im.convert("RGB").getdata())]

_os.makedirs(_os.path.dirname(HDR), exist_ok=True)
with open(HDR, "w", encoding="utf-8", newline="\r\n") as f:
    f.write("// Generato da convert_shmup_bg.py - NON modificare a mano.\n")
    f.write("// Sfondo del menu SHOOT'EM UP VERTICALI nel layout COL PANNELLO\n")
    f.write("// GIRATO: %dx%d (il CANVAS, non il pannello) RGB565 NATIVO (DSI),\n" % (W, H))
    f.write("// gia' attenuato al %d%%.\n" % PCT)
    f.write("// In FLASH e non sulla SD: e' lo sfondo che si vede RIENTRANDO da un\n")
    f.write("// gioco, cioe' subito dopo un flash - un file da copiare a mano si\n")
    f.write("// traduce in \"dopo il flash non c'e'\".\n")
    f.write("#ifndef SHMUP_BG_VERT_H\n#define SHMUP_BG_VERT_H\n")
    f.write("#define SHMUP_BG_W %d\n#define SHMUP_BG_H_PX %d\n" % (W, H))
    f.write("const unsigned short shmup_bg_vert[SHMUP_BG_W * SHMUP_BG_H_PX] = {\n")
    for i in range(0, len(px), 16):
        f.write("  " + ",".join("0x%04X" % v for v in px[i:i + 16]) +
                ("," if i + 16 < len(px) else "") + "\n")
    f.write("};\n#endif\n")
print("  -> %s: %d byte di flash" % (HDR, len(px) * 2))

_os.makedirs("_verify_gfx", exist_ok=True)
chk = _os.path.join("_verify_gfx", "shmup_bg_vert_check.png")
im.save(chk)
print("  controllo visivo: %s" % chk)
# ⚠️ ASCII PURO nei print: la console di Windows e' cp1252 e un carattere fuori
# tabella FA CRASHARE lo script DOPO aver gia' scritto l'header - sembra
# riuscito e invece esce con errore ([[feedback_python_converters]]).
print("\nOra `python \"ROM CONVERTER PY/mk_shmup_sfondo.py\"` per vedere la "
      "schermata completa prima di flashare.")

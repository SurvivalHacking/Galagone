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
# TEMA "MAGAZINE MADNESS" per il menu principale (2026-07-31).
#
# Riproduce il carosello del tema EmulationStation di Dwayne Hurst
# (github.com/RetroHursty69/es-theme-magazinemadness) sul menu di boot del
# CABINATONE: fondale di legno con i faretti, tre copertine di rivista in fila,
# quella SELEZIONATA al centro e piu' grande (nel tema: logoScale 1.5).
#
# Corrispondenza categorie CABINATONE -> sistemi del tema (i .png sono i suoi):
#   PC Engine     -> pcengine     NEO GEO       -> neogeo
#   LASER DISC    -> daphne       GIOCHI ARCADE -> arcade
# La copertina "daphne" del tema mostra proprio Dragon's Lair / Space Ace /
# Cliff Hanger / DL2, cioe' i quattro laserdisc del sottomenu.
#
# Sorgenti in "TEMA MAGAZINE MADNESS/" (scaricate dal repo del tema).
# Uscite in "DA COPIARE SU SD/" -> vanno nella RADICE della microSD.
#
# DUE formati di file:
#   .scr  = magic 0x5343 + w,h + RGB565 LE            (gia' usato da splash e
#           tessere: qui solo per il fondale, che e' opaco)
#   .mgi  = magic 0x474D ("MG") + w,h + RGB565 LE + w*h byte di ALPHA
#           Serve per copertine e titoli: le PNG del tema hanno il bordo
#           antialiasato e l'OMBRA sfumata sotto la rivista (3% di pixel a
#           trasparenza intermedia). Con un semplice color-key l'ombra
#           sparirebbe e i bordi verrebbero seghettati; il firmware fa invece
#           alpha-blend sul fondale (costa solo al cambio di selezione).
# ----------------------------------------------------------------------------
from PIL import Image, ImageDraw, ImageFont
import struct, os

SRC = "TEMA MAGAZINE MADNESS"
OUT = "DA COPIARE SU SD"

# --- geometria: DEVE combaciare con chooser.cpp -----------------------------
LCD_W, LCD_H = 1024, 600
BIG_H,   SMALL_H = 450, 300      # altezze copertina selezionata / laterale
COVER_AR = 665 / 900             # aspetto delle system.png del tema
BIG_W   = 332                    # round(450 * 665/900) = 332
SMALL_W = 222                    # round(300 * 665/900) = 222
TITLE_PX = 40                    # corpo del font per il nome categoria

CATS = [                         # (nome file uscita, png del tema, titolo)
    ("pce",       "system_pcengine.png", "PC ENGINE"),
    ("neogeo",    "system_neogeo.png",   "NEO GEO"),
    ("laserdisc", "system_daphne.png",   "LASER DISC"),
    ("arcade",    "system_arcade.png",   "GIOCHI ARCADE"),
    # ⭐ QUINTA categoria (2026-08-14): i giochi a schermo VERTICALE, quelli per
    # cui il monitor va girato fisicamente di 90 gradi. La copertina non viene
    # dal tema di Dwayne Hurst — l'ha fatta l'utente.
    # ⚠️ 2026-08-21: sostituita, e NON e' piu' 665x900 come la prima versione:
    # ora e' **651x865** (aspetto 0,7526 contro lo 0,7389 delle copertine del
    # tema). La `resize` qui sotto la porta comunque a BIG_W/BIG_H e SMALL_W/
    # SMALL_H, quindi la schiaccia in orizzontale dell'**1,8%** — sotto la
    # soglia visibile, e in cambio non taglia niente della scatola (la costa
    # scritta a sinistra, il bollino "limited edition" in basso a destra).
    # 👉 Il formato della sorgente NON e' garantito: se cambia di nuovo, e' qui
    # che va riletto, non nel commento di ieri.
    ("shmup",     "cover shootemup verticali.png", "SHOOT'EM UP VERTICALI"),
    # ⭐ SESTA voce (2026-08-17): CALIBRAZIONE DISPLAY, l'utilita' che comanda il
    # pannello motorizzato. Anche la sua copertina l'ha fatta l'utente ed e' gia'
    # portata a **665x900 RGBA opaca** come quella degli shmup verticali: nessun
    # caso speciale qui dentro.
    # ⚠️ Finche' questi tre file non sono sulla SD, la copertina se la DISEGNA il
    # firmware (mm_synth_cover in chooser.cpp): sono opzionali, e la loro assenza
    # non fa cadere il tema. Copiati sulla SD, hanno la precedenza.
    ("calib",     "cover calibrazione display.png", "CALIBRAZIONE DISPLAY"),
    # ⭐ SETTIMA voce (2026-08-22): «GIOCHI SPINNER», i giochi a manopola —
    # per ora ARKANOID. Copertina fatta dall'utente.
    # ⚠️ MISURATA PRIMA di scriverla qui, che e' la trappola gia' morsa con gli
    # shmup verticali (il commento «e' 665x900» era diventato falso in DUE
    # script): questa e' **665x900 esatti**, aspetto 0,7389, cioe' gia' il
    # formato delle copertine del tema. La `resize` a 332x450 / 222x300 non
    # deforma di niente.
    ("spinner",   "cover menu GIOCHI SPINNER.jpeg", "GIOCHI SPINNER"),
    # ⭐ OTTAVA voce (2026-08-26): «IMPOSTAZIONI», le regolazioni del mobile.
    # Copertina fatta dall'utente. MISURATA prima di scriverlo qui, che e' la
    # trappola gia' morsa con gli shmup verticali: **665x900 esatti**, aspetto
    # 0,7389 — cioe' gia' il formato del tema, la resize a 332x450 / 222x300 non
    # deforma e non taglia niente.
    # ⭐ Stando in questa lista il suo titolo esce col **font del tema**
    # (SF Slapstick Comic Bold) come tutti gli altri: e' la sezione 3 qui sotto
    # a farlo, e non c'e' nessun caso particolare da scrivere.
    # ⚠️ Come per calib e spinner i tre file sono OPZIONALI: finche' non sono
    # sulla SD la copertina e il titolo se li disegna il firmware (mm_synth_cover
    # / mm_synth_title, ramo IDX_IMPOST) col font 8x8, e il tema NON cade.
    # Copiati sulla SD, hanno la precedenza.
    ("impostazioni", "cover menu IMPOSTAZIONI.jpeg", "IMPOSTAZIONI"),
    # ⛔⛔⛔ NONA voce (2026-09-21): «GIOCHI NES». Qui i tre file NON sono
    # opzionali, al contrario di calib/spinner/impostazioni: quelle sono voci
    # di SERVIZIO e il firmware sa disegnarsele da solo (`mm_synth_cover`,
    # ramo IDX_IMPOST). Il NES e' una categoria di GIOCHI, quindi se i suoi
    # .mgi non stanno sulla SD **il tema Magazine Madness cade INTERO** sul
    # menu di ripiego: l'ok di `chooser_magazine_run` e' una AND su tutte le
    # voci.
    # ⚠️ Copertina MISURATA prima di scriverla qui — e' la trappola gia' morsa
    # due volte in questo stesso file: **665x900 esatti**, aspetto 0,7389,
    # cioe' gia' il formato del tema. La resize a 332x450 / 222x300 non
    # deforma e non taglia niente.
    ("nes",       "cover menu GIOCHI NES.jpeg", "GIOCHI NES"),
]

def rgb565(im):
    """RGB -> bytes RGB565 little endian."""
    px = im.convert("RGB").tobytes()
    out = bytearray(len(px) // 3 * 2)
    for i in range(0, len(px), 3):
        v = ((px[i] >> 3) << 11) | ((px[i+1] >> 2) << 5) | (px[i+2] >> 3)
        out[i//3*2] = v & 0xFF
        out[i//3*2+1] = v >> 8
    return bytes(out)

def write_scr(im, path):
    w, h = im.size
    data = struct.pack("<HHH", 0x5343, w, h) + rgb565(im)
    open(path, "wb").write(data)
    print("  %-34s %4dx%-4d %8d byte" % (os.path.basename(path), w, h, len(data)))

def write_mgi(im, path):
    """im RGBA -> magic 'MG' + w,h + RGB565 + alpha."""
    im = im.convert("RGBA")
    w, h = im.size
    data = (struct.pack("<HHH", 0x474D, w, h)
            + rgb565(im.convert("RGB"))
            + im.getchannel("A").tobytes())
    open(path, "wb").write(data)
    print("  %-34s %4dx%-4d %8d byte" % (os.path.basename(path), w, h, len(data)))

def cover(im, w, h):
    """riempie w x h ritagliando (qui l'aspetto e' quasi identico: taglia ~1%)."""
    sw, sh = im.size
    s = max(w / sw, h / sh)
    im = im.resize((max(w, int(sw*s+0.5)), max(h, int(sh*s+0.5))), Image.LANCZOS)
    x = (im.size[0] - w) // 2
    y = (im.size[1] - h) // 2
    return im.crop((x, y, x + w, y + h))

os.makedirs(OUT, exist_ok=True)
print("TEMA MAGAZINE MADNESS -> %s/" % OUT)

# --- 1. fondale: 1280x720 del tema -> 1024x600 (cover, niente deformazione) --
bg = Image.open(os.path.join(SRC, "backgroundmenu.png")).convert("RGB")
bg = cover(bg, LCD_W, LCD_H)
write_scr(bg, os.path.join(OUT, "mm_bg.scr"))

# --- 2. copertine: due scale per categoria ----------------------------------
# L'ombra sfumata attorno alla rivista sta DENTRO la png: si ridimensiona con
# lei (LANCZOS su RGBA conserva l'alpha) e resta proporzionata alle due scale.
for name, png, _ in CATS:
    src = os.path.join(SRC, png)
    if not os.path.isfile(src):
        print("  ATTENZIONE: manca '%s' -> salto %s" % (src, name))
        continue
    im = Image.open(src).convert("RGBA")
    write_mgi(im.resize((BIG_W,   BIG_H),   Image.LANCZOS), os.path.join(OUT, "mm_%s.mgi"   % name))
    write_mgi(im.resize((SMALL_W, SMALL_H), Image.LANCZOS), os.path.join(OUT, "mm_%s_s.mgi" % name))

# --- 3. titoli col font del tema (SF Slapstick Comic Bold) ------------------
# Bianco con contorno nero: il fondale di legno e' chiaro sotto i faretti e
# scuro in basso, il contorno tiene il testo leggibile su entrambi.
fpath = os.path.join(SRC, "SF_Slapstick_Comic_Bold.ttf")
font = ImageFont.truetype(fpath, TITLE_PX) if os.path.isfile(fpath) else None
if font is None:
    print("  ATTENZIONE: manca il font %s -> niente titoli" % fpath)
else:
    for name, _, title in CATS:
        bb = font.getbbox(title)
        pad = 6
        w = bb[2] - bb[0] + 2*pad
        h = bb[3] - bb[1] + 2*pad
        im = Image.new("RGBA", (w, h), (0, 0, 0, 0))
        d = ImageDraw.Draw(im)
        d.text((pad - bb[0], pad - bb[1]), title, font=font,
               fill=(255, 255, 255, 255), stroke_width=3, stroke_fill=(0, 0, 0, 255))
        write_mgi(im, os.path.join(OUT, "mm_t_%s.mgi" % name))

# --- 3-bis. tessera del MENU CLASSICO per CALIBRAZIONE DISPLAY --------------
# Il menu di ripiego (chooser_classic_run) usa tessere .scr 320x432 e per questa
# voce ne disegna una a mano. Avendo la copertina, tanto vale dargli la stessa
# immagine: `chooser_calib.scr` e' gia' previsto in SCR_PATH[5] come opzionale,
# quindi il file e' additivo e la tessera disegnata resta il ripiego del ripiego.
TILE_W, TILE_H = 320, 432                 # TW/TH di chooser.cpp
_calib = os.path.join(SRC, "cover calibrazione display.png")
if os.path.isfile(_calib):
    write_scr(cover(Image.open(_calib).convert("RGB"), TILE_W, TILE_H),
              os.path.join(OUT, "chooser_calib.scr"))

# --- 4. anteprima PNG del menu (come lo vedra' il pannello) -----------------
# Stesse coordinate di chooser.cpp: passo 324 px (= 0.95*1024/3 del carosello
# del tema), selezionata al centro, laterali piu' piccole.
STEP = 324
CX, CY = LCD_W // 2, 285
TITLE_CY = 560

def anteprima(sel, path):
    prev = Image.open(os.path.join(SRC, "backgroundmenu.png")).convert("RGB")
    prev = cover(prev, LCD_W, LCD_H).convert("RGBA")
    order = [(sel - 1) % len(CATS), sel, (sel + 1) % len(CATS)]
    for slot, idx in enumerate(order):
        big = (slot == 1)
        im = Image.open(os.path.join(SRC, CATS[idx][1])).convert("RGBA")
        w, h = (BIG_W, BIG_H) if big else (SMALL_W, SMALL_H)
        im = im.resize((w, h), Image.LANCZOS)
        prev.alpha_composite(im, (CX + (slot - 1) * STEP - w // 2, CY - h // 2))
    if font is not None:
        bb = font.getbbox(CATS[sel][2])
        t = Image.new("RGBA", (bb[2]-bb[0]+12, bb[3]-bb[1]+12), (0, 0, 0, 0))
        ImageDraw.Draw(t).text((6-bb[0], 6-bb[1]), CATS[sel][2], font=font,
                               fill=(255,255,255,255), stroke_width=3, stroke_fill=(0,0,0,255))
        prev.alpha_composite(t, (CX - t.size[0]//2, TITLE_CY - t.size[1]//2))
    prev.convert("RGB").save(path)
    print("  anteprima: %s" % path)

anteprima(0, "_preview_mm_menu.png")            # com'e' all'accensione
# ⭐ e le voci fatte dall'utente al centro, per vederle PRIMA di copiare la SD
# invece che dedurle: una copertina si GUARDA. Una riga per voce, cosi' quando
# se ne aggiunge un'altra basta metterla in questa lista.
for _i, (_n, _p, _t) in enumerate(CATS):
    if _n in ("calib", "shmup", "spinner", "impostazioni"):
        anteprima(_i, "_preview_mm_%s.png" % _n)

print("\nFatto. Copiare i file mm_*.scr / mm_*.mgi di '%s' nella RADICE della SD." % OUT)

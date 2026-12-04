#!/usr/bin/env python3

# --- ancoraggio alla RADICE DEL PROGETTO (inserito 2026-07-19) ---------------
# Questo script usa percorsi relativi (immagini sorgente, "DA COPIARE SU SD/").
# Ne esiste una copia in "ROM CONVERTER PY/": senza questo blocco, lanciato da
# li' non troverebbe le immagini e scriverebbe gli output nella sottocartella.
# Ci si sposta sulla cartella che contiene GALAGONE.ino, cosi' il
# comportamento e' identico da qualunque delle due posizioni.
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
# make_arcade_logos.py — loghi dei giochi dei sottomenu, in .scr
# (stesso formato di splash.scr / chooser_*.scr: magic 0x5343 + w,h + RGB565 LE).
#
# Due destinazioni, una per sottomenu:
#   GIOCHI ARCADE -> /arcade/  sulla SD   (arcade_menu.cpp)
#   NEO GEO       -> /neogeo/  sulla SD   (neogeo_menu.cpp, dove stanno gia' le ROM)
# Non in radice: le liste cresceranno con i giochi.
#
# ASPECT RATIO PRESERVATO, niente stretch: e' un logo di menu, e su questa
# superficie l'utente ha gia' chiesto in passato l'aspetto originale centrato
# (card "GIOCHI LASERDISC" dello SPINNERINO PLUS). Lo stretch vale per i logo
# fullscreen in-game / flyer, non per le card di menu.
# ============================================================================
from PIL import Image
import os, struct

OUT_DIR = os.path.join("DA COPIARE SU SD", "arcade")
OUT_DIR_NEOGEO = os.path.join("DA COPIARE SU SD", "neogeo")
TARGET_W = 800          # 1024 - margini; l'altezza segue l'aspect ratio

# Ogni voce: (sorgente, destinazione, altezza max, pulizia sfondo [, larghezza])
#   larghezza   : opzionale. Se manca si usa TARGET_W (800) e poi si limita
#                 l'altezza a max_h. Serve per i marquee molto panoramici, dove
#                 imporre l'altezza li renderebbe piu' larghi di tutti gli altri.
#   altezza max : il logo sta a y=100 e la lista dei giochi parte a y=340
#                 (arcade_menu.cpp), quindi <=240 px non ci finisce sopra.
#                 ⚠️ Con l'OTTAVO gioco (Bubble Bobble) la lista si e' dovuta
#                 alzare da 400 a 340 e il logo da 150 a 100: il tetto di 240
#                 resta valido, ma non c'e' piu' margine per alzarlo.
#                 None = larghezza 800 e altezza libera (nessuno lo usa piu':
#                 anche Black Tiger e' passato a 240 per uniformita', prima a
#                 800x374 finiva SOTTO le voci della lista).
#   sfondo      : None    = immagine gia' su fondo nero
#                 "crop"  = ritaglia il bordo bianco attorno all'immagine
#                 "flood" = riempie di nero lo SFONDO bianco partendo dai bordi
#                           (riempimento connesso: i bianchi INTERNI al disegno,
#                           tipo le stelle della H, restano bianchi)
#                 "flood+white" = come "flood", poi annerisce anche il bianco
#                           PIENO rimasto (>=HARD_WHITE_TH su tutti i canali).
#                           Serve quando lo sfondo e' RACCHIUSO dal disegno e il
#                           riempimento dai bordi non ci arriva: nel logo di
#                           Metal Slug il buco fra la L e la U di SLUG restava
#                           una macchia bianca in mezzo al logo. La soglia alta
#                           (240, non 200) tocca solo il bianco vero: i grigi
#                           chiari dei fianchi 3D delle lettere restano.
LOGOS = [
    # ⭐ Questi TRE erano gli unici alti 240 px (e Hyper Sports era largo 731, il
    # piu' largo del menu). Su richiesta dell'utente (2026-07-31) sono stati
    # rimpiccioliti alla **misura di Bubble Bobble, 513x181**: la coppia
    # (larghezza 513, altezza max 181) li fa STARE DENTRO quel riquadro con
    # l'aspetto preservato, quindi nessuno dei tre supera piu' boblbobl.scr.
    # Chi e' meno panoramico viene limitato dall'altezza (esce piu' stretto di
    # 513), Hyper Sports dalla larghezza.
    ("black tiger logo.png",   "blktiger.scr", 181,  None,    513),
    ("Hyper sports logo.png",  "hyperspt.scr", 181,  "crop",  513),
    ("hyper olympic logo.png", "hyprolym.scr", 181,  "flood", 513),
    # Ghosts'n Goblins: foto del marquee vero (570x185, ROMS\il_570xN...jpg),
    # sostituita 2026-07-25 al ripiego precedente (il logo TFT 224x96 dei porting
    # galagino, decodificato dal .h e ingrandito 4.5x, che veniva morbido).
    # ⭐ Larghezza forzata a 513 = **la stessa di Black Tiger**, su richiesta
    # dell'utente: il marquee e' 3.08:1, quindi imporgli l'altezza 240 come agli
    # altri lo renderebbe largo 739 px, il piu' largo del menu.
    ("ghosts n goblins logo.png", "gng.scr", 240, None, 513),
    # Ghouls'n Ghosts: marquee vero fornito dall'utente (1020x301, 3.39:1).
    # ⭐ Larghezza 513 = **la stessa di Ghosts'n Goblins e Black Tiger**, su
    # richiesta ("delle stesse dimensioni di quello di ghost and goblin"): con
    # l'aspetto preservato viene 513x151, cioe' identico in larghezza a gng.scr
    # (513x166) e appena piu' basso perche' il marquee e' piu' panoramico.
    # NON si stira all'altezza di gng: le card di menu non si deformano (vedi
    # l'intestazione di questo file), e 15 px di differenza non si notano.
    ("ghouls n ghosts logo.jpeg", "ghouls.scr", 240, None, 513),
    # Out Run: marquee vero fornito dall'utente (570x177, 3.22:1), gia' su fondo
    # nero ai bordi (angoli misurati ~(0,0,0)) quindi nessuna pulizia sfondo.
    # ⭐ Larghezza 513 = **la stessa di Ghosts'n Goblins**, su richiesta ("con le
    # stesse dimensioni di GNG"): con l'aspetto preservato viene 513x159, cioe'
    # identico in larghezza a gng.scr (513x166) e appena piu' basso perche' il
    # marquee e' leggermente piu' panoramico. Stessa scelta fatta per ghouls.scr:
    # le card di menu non si deformano, 7 px di differenza non si notano.
    ("outrun logo.jpg", "outrun.scr", 240, None, 513),
    # Shinobi: marquee vero fornito dall'utente (1061x289, 3,67:1). I quattro
    # angoli misurano quasi nero — (21,14,0) (11,13,0) (0,3,19) (0,2,0) — quindi
    # il fondo e' gia' scuro e NON va toccato: un "flood" qui mangerebbe il
    # giallo e il blu della grafica, che arrivano fino al bordo.
    # ⭐ Larghezza 513 come tutti gli altri: con l'aspetto preservato viene
    # 513x140, il piu' basso del gruppo (gng 166, outrun 159) perche' il marquee
    # e' il piu' panoramico. Le card di menu non si stirano.
    ("LOGHI/shinobi logo.jpeg", "shinobi.scr", 240, None, 513),
    # Gyruss: marquee vero fornito dall'utente (2560x788, 3.25:1), gia' su fondo
    # nero — i quattro angoli misurano (0,0,0), quindi nessuna pulizia sfondo.
    # ⭐ Larghezza 513 = **la stessa di GNG**, su richiesta ("con le stesse
    # dimensioni di GNG"): con l'aspetto preservato viene 513x158, in mezzo a
    # gng.scr (513x166) e outrun.scr (513x159). Come per gli altri NON si stira
    # all'altezza di gng: le card del menu non si deformano.
    ("LOGHI/gyruss_marquee-scaled.jpg", "gyruss.scr", 240, None, 513),
    # Bubble Bobble: marquee vero (738x261, 2.83:1) gia' usato dal porting
    # SPINNERINO ("logo bubble.jpeg"), copiato qui in ROMS/. Lo sfondo e' BLU
    # pieno e fa parte del marquee -> nessuna pulizia (ne' crop ne' flood: il
    # flood cerca il BIANCO e qui mangerebbe le bolle bianche del disegno).
    # ⭐ Larghezza 513 come tutti gli altri; con l'aspetto preservato viene
    # 513x181, il piu' alto del gruppo (gng 166) perche' il marquee e' il meno
    # panoramico. Sta comodo: il logo parte da y=100 e la lista da y=340.
    ("LOGHI/bubble bobble logo.jpeg", "boblbobl.scr", 240, None, 513),
    # Xevious: logo fornito dall'utente (600x246, 2,44:1) su fondo BIANCO.
    # ⭐ "flood" e non "crop": il fondo va tolto davvero, ma il flood parte dai
    # BORDI e le lettere sono cerchiate di NERO — quindi il "ghiaccio" bianco in
    # cima alle lettere, che sta DENTRO quel contorno, non e' raggiungibile e
    # resta. (Se lo mangiasse si vedrebbe subito nel PNG di controllo
    # _verify_gfx/xevious_logo_check.png, che va guardato prima di copiare.)
    # ⭐ Larghezza 513 come tutti gli altri; con l'aspetto preservato viene
    # 513x210, fra boblbobl (181) e il tetto di 240.
    ("LOGHI/xevious logo.jpeg", "xevious.scr", 240, "flood", 513),
    # Super Xevious (Vs. Super Xevious, NES da sala giochi): ⭐ il logo NON viene
    # da un'immagine esterna, e' **ritagliato dalla schermata del titolo generata
    # dall'emulatore** (_verify_gfx/supxevs_harness, quadro 200: la finestra
    # x 16..230, y 92..203 contiene «SUPER XEVIOUS» + «ガンプの謎»), col fondo
    # azzurro del titolo sostituito da nero. E' la stessa tecnica usata sullo
    # SPINNERINO (convert_supxevs_grid_logo.py) e ha due vantaggi: sono i pixel
    # VERI del gioco, e il logo esiste anche senza chiedere un marquee in giro.
    # ⚠️ Se si vuole usare un marquee fotografico, basta sovrascrivere
    #    LOGHI/super xevious logo.png e rilanciare questo script: il resto non
    #    cambia.
    # ⭐ Altezza 210, la stessa di xevious.scr: questo logo e' molto meno
    # panoramico degli altri (1,92:1) e con la larghezza 513 verrebbe alto 267,
    # cioe' SOPRA la lista dei giochi (logo a y=100, lista a y=340). Limitando
    # l'altezza viene 403x210 — le card di menu non si deformano.
    ("LOGHI/super xevious logo.png", "supxevs.scr", 210, None, 513),
    # Strider: marquee vero fornito dall'utente (1200x642), gia' su fondo nero ma
    # con due BANDE NERE sopra e sotto (letterbox della sorgente): l'immagine
    # utile e' 1200x470, cioe' 2,55:1, e il resto e' riempimento.
    # ⛔ Senza toglierle, con la larghezza 513 il file verrebbe 513x274 — sopra il
    #    tetto di 240, e il disegno vero occuperebbe solo 513x201 dentro un
    #    rettangolo nero piu' grande di tutti gli altri loghi del menu.
    # ⭐ Percio' "cropblack": e' il gemello di "crop" (che toglie la cornice
    #    BIANCA) per le sorgenti su fondo nero. Dopo il ritaglio, con l'aspetto
    #    preservato, viene 513x201 — fra ghouls.scr (513x151) e xevious.scr
    #    (513x210), quindi in famiglia con gli altri.
    ("LOGHI/Strider logo.png", "strider.scr", 240, "cropblack", 513),
    # Mazinger Z (Banpresto/Cave 1994): banner fornito dall'utente (400x110,
    # 3,64:1) su fondo CHIARO, col disegno che arriva fino al bordo DESTRO (i
    # due angoli di destra misurano (86,98,74) e (81,82,71), cioe' gia' scuri).
    # ⭐ "flood" e non "crop": il fondo chiaro va annerito davvero, e partendo
    #    dai bordi il riempimento non puo' entrare dentro il disegno (che e'
    #    contornato di scuro). "cropblack" qui non c'entra: non ci sono bande.
    # ⭐ Larghezza 513 come tutti gli altri del menu ARCADE; con l'aspetto
    #    preservato viene 513x141, il piu' basso del gruppo (ghouls 151) perche'
    #    il banner e' il piu' panoramico. Sta comodo: logo a y=100, lista a 340.
    ("LOGHI/Mazinger z logo.png", "mazinger.scr", 240, "flood", 513),
    # Raiden (Seibu Kaihatsu 1990): logo fornito dall'utente, 6000x3287 PNG a
    # PALETTE con TRASPARENZA (non su fondo bianco ne' nero). Il ramo alpha di
    # build() lo appoggia gia' sul nero — copre anche il caso "P + transparency",
    # che e' esattamente questo — e "cropblack" toglie i ~30 px di margine
    # trasparente-quindi-nero attorno al disegno.
    # ⭐ ALTEZZA 210 e non 240: il disegno utile e' 5943x3227, cioe' **1,84:1**,
    #    fra i meno panoramici del menu. Con la larghezza 513 degli altri
    #    verrebbe alto 279, cioe' SOPRA la lista dei giochi (logo a y=100, lista
    #    a y=340). Limitando l'altezza esce **387x210**: stessa altezza di
    #    supxevs.scr (403x210) e stessa larghezza di blktiger.scr (387x181),
    #    quindi in famiglia con gli altri invece che il piu' grande di tutti.
    ("LOGHI/Raiden logo.png", "raiden.scr", 210, "cropblack", 513),
    # Toki (TAD 1989): illustrazione a fondo pieno fornita dall'utente
    # (460x215, 2,14:1) — non un logo su fondo bianco o nero, quindi **nessuna
    # pulizia**: "crop"/"flood" qui mangerebbero pezzi del disegno.
    # ⭐ Altezza 215 e non 240: con la larghezza 513 degli altri verrebbe alto
    #    240, il piu' grande del menu. Limitandola a 215 esce **460x215**, cioe'
    #    ESATTAMENTE la misura nativa dell'immagine — nessun ricampionamento, e
    #    la stessa altezza di xevious.scr (513x215).
    ("LOGHI/Toki logo.jpg", "toki.scr", 215, None, 513),
    # Cabal (TAD 1988): il marquee vero fornito dall'utente, 2560x788 (3,25:1).
    # ⭐ "cropblack" come Strider: i quattro angoli e tutto il bordo alto e
    #    basso misurano (0,0,0) PIENO — sono le bande del letterbox della
    #    scansione, non il disegno (il cielo azzurro e le palme arrivano fino ai
    #    lati, quindi un "crop" bianco o un "flood" qui non c'entrano nulla).
    #    Il disegno utile e' 2560x715, cioe' 3,58:1.
    # ⛔ Senza toglierle, con la larghezza 513 il file verrebbe 513x158 con
    #    dentro un disegno alto 143 e due bande nere: la stessa cosa gia' vista
    #    su Strider.
    # ⭐ Larghezza 513 come quasi tutti gli altri: dopo il ritaglio, con
    #    l'aspetto preservato, viene **513x143** — fra mazinger.scr (513x141) e
    #    ghouls.scr (513x151), quindi in famiglia. Sta comodo sotto il tetto di
    #    240 (il logo parte da y=100 e la lista da y=340).
    ("LOGHI/cabal_marquee-scaled.jpg", "cabal.scr", 240, "cropblack", 513),
    # Batsugun (Toaplan 1993): illustrazione a fondo pieno fornita dall'utente
    # (460x215, 2,14:1) — gli angoli misurano (22,58,134) (49,43,43) (24,78,164)
    # (35,106,124), cioe' il cielo e il mare del disegno arrivano fino al bordo:
    # **nessuna pulizia** (un "flood"/"crop" qui mangerebbe l'immagine).
    # ⭐ Altezza 215 e sorgente 460x215: **le stesse identiche misure di Toki**,
    #    quindi come li' esce **460x215 nativi, senza ricampionamento**.
    ("LOGHI/Batsugun logo.jpg", "batsugun.scr", 215, None, 513),
    # Dogyuun (Toaplan 1992): marquee vero fornito dall'utente (400x145, 2,76:1),
    # con il fondo BLU del disegno che arriva fino ai bordi — i quattro angoli
    # misurano (15,38,105) (5,33,117) (70,78,153) (13,43,133), cioe' azzurro
    # pieno: **nessuna pulizia** (un "flood" cerca il BIANCO e qui mangerebbe le
    # lettere bianche di «Dogyuun», un "cropblack" non troverebbe bande nere).
    # ⭐ Larghezza 513 come quasi tutti gli altri: con l'aspetto preservato viene
    #    513x186, fra boblbobl (181) e strider (187).
    ("LOGHI/dogyuun logo.jpg", "dogyuun.scr", 240, None, 513),
    # Golden Axe (Sega 1989, System 16B): il marquee vero, 3374x1157 (2,92:1),
    # fornito dall'utente. Il fondo e' il DISEGNO stesso (rosso in alto, grigio
    # in basso) e arriva ai bordi: **nessuna pulizia** — un "flood" cerca il
    # bianco e qui mangerebbe i riflessi bianchi sul guerriero, un "cropblack"
    # non troverebbe bande nere perche' non ce ne sono.
    # ⭐ Larghezza 513 come tutti gli altri; con l'aspetto preservato viene
    #    **513x176**, fra hyprolym e blktiger (181). Nessuno stiramento: qui
    #    [[feedback_logo_stretch_fit]] NON si applica (vale per i logo
    #    fullscreen, non per queste insegne del menu).
    ("LOGHI/golden-axe_marquee.jpg", "goldnaxe.scr", 240, None, 513),
    # Nibbler (Rock-Ola 1982): il marquee «ROCK-OLA'S NIBBLER» (393x128, 3,07:1)
    # gia' usato dai porting galagino, copiato qui in ROMS/. E' gia' su fondo
    # NERO — i quattro angoli misurano (4,4,4) (10,10,10) (8,8,8) (29,29,31) —
    # quindi **nessuna pulizia**: un "flood" cerca il bianco e qui mangerebbe le
    # lettere bianche di ROCK-OLA'S, un "cropblack" non ha bande da togliere.
    # ⭐ Larghezza 513 come tutti gli altri; con l'aspetto preservato viene
    #    **513x167**, praticamente la misura di gng.scr (513x166).
    # ⚠️ Questo logo sta sulla SD (`/sdcard/arcade/nibbler.scr`) ed e' l'UNICA
    #    cosa che Nibbler prende da li': ROM, grafica, colori e suono stanno in
    #    flash. Lo si incontra entrando dal menu di avvio, non rientrando da un
    #    gioco, quindi la SD e' il supporto giusto
    #    ([[feedback_asset_dove_lo_incontra_l_utente]]).
    ("LOGHI/nibbler logo.jpeg", "nibbler.scr", 240, None, 513),
    # Operation Wolf (Taito 1987): marquee vero fornito dall'utente (831x240,
    # 3,46:1), gia' pieno fino ai bordi. **Nessuna pulizia, e qui NON e' una
    # scelta di comodo**: il fondo di questo marquee non e' ne' bianco ne' nero
    # (cielo azzurro in alto, sabbia in basso — misurati i quattro angoli:
    # (21,139,201) (27,156,222) (247,221,194) (253,233,198)), quindi un "flood"
    # o un "cropblack" mangerebbero il disegno invece dello sfondo.
    # ⭐ Larghezza 513 come tutti gli altri: con l'aspetto preservato viene
    #    **513x148**, cioe' la misura di cabal.scr (513x143) — che e' anche il
    #    gioco da cui viene meta' di questo porting.
    ("LOGHI/operation wolf marquee.jpeg", "opwolf.scr", 240, None, 513),
    # 1943: The Battle of Midway (Capcom 1987): marquee vero fornito
    # dall'utente (1199x369, 3,25:1), gia' pieno fino ai bordi.
    # ⛔ **Nessuna pulizia, ed e' obbligatorio**: i quattro angoli sono CIELO —
    # (178,251,255) e (172,255,255) in alto, (0,196,248) e (4,194,244) in basso.
    # Il primo e' quasi bianco, quindi un "flood" partirebbe proprio da li' e si
    # mangerebbe le NUVOLE; un "cropblack" non ha bande nere da togliere.
    # ⭐ Larghezza 513 come tutti gli altri: con l'aspetto preservato viene
    #    **513x158**, fra cabal.scr (143) e opwolf.scr (148). Sotto il tetto
    #    di 240, quindi non tocca la lista dei giochi.
    # ⚠️ Il PNG e' RGBA: lo appoggia sul nero `build()` prima del LANCZOS —
    #    gia' previsto, non serve toccarlo.
    ("LOGHI/1943 logo.png", "1943.scr", 240, None, 513),
    # Rainbow Islands (Taito 1987): marquee fornito dall'utente.
    # ⛔ **Nessuna pulizia, ed e' obbligatorio**: lo sfondo e' CELESTE PIENO fino
    # ai bordi (e' parte del disegno, insieme agli arcobaleni e alle stelle). Un
    # "flood" cercherebbe il bianco e si mangerebbe le nuvole e i contorni
    # bianchi delle lettere; un "cropblack" non ha bande nere da togliere. E'
    # lo stesso caso di 1943 e di OPERATION WOLF, qui sopra.
    # ⭐ Larghezza 513 come tutti gli altri del menu ARCADE: con l'aspetto
    #    preservato il marquee (molto panoramico) resta ben sotto il tetto di
    #    240 px, quindi non tocca la lista dei giochi.
    # ⚠️ Se il file non c'e', questo script lo SALTA con un avviso e il menu
    #    mostra la tessera segnaposto: il gioco parte lo stesso.
    # ⚠️ Il nome del file e' quello con cui l'ha salvato l'utente
    #    (`raimbow island logo.jpg`): lo script segue il FILE che c'e', non
    #    un nome "giusto" — rinominarlo avrebbe rotto la sua copia.
    ("LOGHI/raimbow island logo.jpg", "rbisland.scr", 240, None, 513),
    # Frogger (Konami 1981): il logo dei porting galagino (224x96, 2,33:1) su
    # fondo NERO, copiato qui in ROMS/. **Nessuna pulizia**: un "flood" cerca
    # il bianco e qui non ce n'e', un "cropblack" mangerebbe il contorno rosso
    # delle lettere, che arriva quasi al bordo.
    # ⭐ Larghezza 513 come tutti gli altri: viene **513x220**, la stessa
    #    altezza della card di Galaga. Sta sotto il tetto di 240.
    # ⚠️ E' il piu' INGRANDITO del menu (2,3x da una sorgente 224x96): non
    #    esiste un marquee piu' grande di Frogger in questo disco — l'unica
    #    alternativa era il flyer 284x76, che pero' e' meta' pneumatico.
    #    Se un giorno arriva un marquee vero, basta sovrascrivere il file.
    ("LOGHI/frogger logo.png", "frogger.scr", 240, None, 513),
    # Super Cobra (Konami 1981, set `scobra`): come Frogger il logo NON viene da
    # un marquee fotografico ma dal **porting SPINNERINO** — e' il logo 224x96
    # del suo carosello (`machines/supercobra/supercobra_logo.h`), decodificato
    # da `convert_supercobra_logo.py` in `LOGHI/supercobra logo.png` (RLE a
    # marcatore + byte-swap SPI, provato a 0 pixel diversi dal PNG originale di
    # galagino-main). E' la sorgente che ha indicato l'utente.
    # **Nessuna pulizia**: il fondo e' gia' nero, e un "flood" cerca il BIANCO —
    # qui mangerebbe i riflessi chiari in cima alle lettere di SUPER.
    # ⭐ Larghezza 513 come tutti gli altri: viene **513x220**, esattamente la
    #    misura di frogger.scr (stessa sorgente 224x96, stesso ingrandimento).
    ("LOGHI/supercobra logo.png", "scobra.scr", 240, None, 513),
    # ---------------------------------------------------------------------
    # GIOCHI SPINNER (spinner_menu.cpp) — vanno nella STESSA cartella /arcade/
    # sulla SD, perche' quel menu e' `arcade_menu.cpp` trascritto e cerca li'
    # i suoi `.scr` (vedi il campo `logo_scr` della sua tabella).
    # ---------------------------------------------------------------------
    # Gigas (Sega / Nihon System 1986): logo dato dall'utente
    # (`PROGETTI SH\SPINNERINO\LOGHI\Gigas.jpeg`, 373x135), copiato qui in
    # ROMS/ perche' **niente di cio' che si consegna puo' puntare fuori dal
    # progetto** ([[feedback_mai_percorsi_del_mio_pc]]).
    # Il fondo e' BIANCO (angoli sinistri e bordo alto), mentre a destra il
    # disegno arriva fino al bordo: quindi "flood" (il bianco CONNESSO ai bordi
    # diventa nero) e non "crop", che taglierebbe via mezzo logo.
    # ⭐ Larghezza 513 come tutti gli altri -> **513x186**, fra gng.scr (166) e
    #    strider.scr (201). Sotto il tetto di 240: non tocca la lista.
    ("LOGHI/gigas logo.jpeg", "gigas.scr", 240, "flood", 513),
    # Gigas Mark II: il marquee riempie tutto il riquadro (i quattro angoli sono
    # gia' BLU, non fondo), quindi **nessuna pulizia**: un "flood" cerca il
    # bianco e qui non ce n'e', un "crop" mangerebbe il disegno.
    # ⭐ 513x159, in mezzo a gng.scr (166) e outrun.scr (159).
    ("LOGHI/gigas2 logo.jpeg", "gigas2.scr", 240, None, 513),
    # Goindol: marquee su fondo GRIGIO (160,170,177 ai quattro angoli). Non e'
    # ne' bianco ne' nero, quindi nessuna delle tre pulizie lo tocca — e va
    # bene cosi': il grigio e' parte della foto, non un bordo da togliere.
    # ⭐ 513x190.
    ("LOGHI/goindol logo.png", "goindol.scr", 240, None, 513),
    # Bomb Bee: immagine grande (3840x1046, si RIMPICCIOLISCE), **nessuna
    # pulizia**. Gli angoli in basso sono bianchi, ma quel bianco non e' un
    # bordo: sono le NUVOLE del marquee. Provato col "flood" e guardato:
    # diventavano macchie nere ([[feedback_dump_framebuffer_first]] — il logo
    # si guarda, non si deduce dagli angoli).
    # 👉 Regola: la pulizia serve quando il logo **galleggia** su un fondo; un
    #    marquee che riempie il suo rettangolo non si pulisce, si ridimensiona.
    # ⭐ 513x140, il piu' panoramico del gruppo.
    ("LOGHI/bombbee logo.jpg", "bombbee.scr", 240, None, 513),
    # Pang: logo su fondo tutto BIANCO -> "flood".
    # ⚠️ E' un PNG a TAVOLOZZA (mode "P"): lo converte `build()` prima del
    #    LANCZOS, gia' previsto.
    # ⭐ 513x225, il piu' alto del gruppo ma sotto il tetto di 240.
    ("LOGHI/pang logo.png", "pang.scr", 240, "flood", 513),
    # --- menu SHOOT'EM UP VERTICALI (2026-09-23) ---------------------------
    # Phoenix (Amstar 1980): logo indicato dall'utente, 400x141 RGBA con i
    # quattro angoli GIA' neri -> **nessuna pulizia** (un "flood" cercherebbe il
    # bianco e qui mangerebbe le lettere chiare).
    # ⚠️ E' l'unico del gruppo che va INGRANDITO (400 -> 513): ne esce piu'
    #    morbido, ma la larghezza 513 e' quella di tutti gli altri e una card
    #    piu' piccola delle vicine si nota piu' della morbidezza.
    # ⭐ Con l'aspetto preservato viene **513x181**, la stessa altezza esatta di
    #    boblbobl.scr: in famiglia, e sotto il tetto di 240.
    ("LOGHI/phoenix tft.png", "phoenix.scr", 240, None, 513),
    # Galaxian (Namco 1979): 284x76 RGBA, angoli neri -> nessuna pulizia.
    # ⚠️ Il piu' panoramico di tutto il menu (3,74:1): a 513 di larghezza esce
    #    **513x137**, il piu' basso del gruppo. ⏳ Il `.scr` si genera da subito
    #    anche se il motore del gioco non c'e' ancora: sulla SD non fa danno e
    #    quando la voce si accende il logo e' gia' al suo posto.
    ("LOGHI/Galaxian_logo.svg.png", "galaxian.scr", 240, None, 513),
    # Moon Cresta (Nichibutsu 1980): logo indicato dall'utente, 352x140 su fondo
    # GIA' nero (guardato, non dedotto) -> nessuna pulizia. 513x204.
    ("LOGHI/moon cresta tft.jpg", "mooncrst.scr", 240, None, 513),
    # Terra Cresta (Nichibutsu 1985, 2026-09-25): marquee 1199x369 su fondo GIA'
    # nero, che riempie il suo rettangolo (guardato) -> nessuna pulizia.
    ("LOGHI/terra cresta logo.jpg", "terracre.scr", 240, None, 513),
    # --- menu GIOCHI ARCADE (2026-09-25) -----------------------------------
    # Moon Patrol (Irem 1982): marquee 284x76 che riempie il suo rettangolo
    # (il fondo e' parte del disegno) -> nessuna pulizia. 513x137, come Galaxian.
    ("LOGHI/moon patrol flyer.jpg", "mpatrol.scr", 240, None, 513),
    # Mario Bros. (Nintendo 1983, 2026-09-26): marquee 300x168 su fondo nero con
    # bande nere attorno alla cornice (guardato) -> "cropblack", cosi' la card
    # non entra piu' piccola delle vicine.
    ("LOGHI/mario bross tft.jpg", "mario.scr", 240, "cropblack", 513),
    # Green Beret (Konami 1985, 2026-09-27): marquee 500x178 GIA' su fondo nero
    # che riempie il suo rettangolo (guardato) -> nessuna pulizia. 513x183.
    ("LOGHI/green-beret-50779.jpg", "gberet.scr", 240, None, 513),
    # Lady Bug (Universal 1981, 2026-09-27): scritta 427x118 su fondo BIANCO,
    # PNG a tavolozza senza trasparenza, con del bianco CHIUSO dentro le lettere
    # (occhielli di a, d, B, g) -> "flood+white", come i loghi del NEO GEO.
    # Il giallo del riempimento sta sotto la soglia 240 e resta. 513x142.
    ("LOGHI/lady bug.png", "ladybug.scr", 240, "flood+white", 513),
    # Fantasy (SNK / Rock-Ola 1981, 2026-09-27): marquee 433x116 col fondo BLU
    # che fa parte del disegno e riempie il rettangolo (guardato) -> nessuna
    # pulizia. 513x137.
    ("LOGHI/fantasy tft.jpeg", "fantasy.scr", 240, None, 513),
    # Gaplus (Namco 1984, 2026-10-03, menu SHOOT'EM UP): scritta 399x159 su fondo
    # BIANCO senza trasparenza, col bordo interno bianco delle lettere RACCHIUSO
    # dal contorno rosso -> "flood" (solo il bianco connesso ai bordi), NON
    # "flood+white", che si mangerebbe quel bordo. 513x204.
    ("LOGHI/Gaplus logo.png", "gaplus.scr", 240, "flood", 513),
    # Q*bert (Gottlieb 1982, 2026-10-04, menu GIOCHI ARCADE): marquee 1080x221
    # indicato dall'utente (PNG/qbert.png del GALAGONE), GIA' su fondo nero che
    # riempie il rettangolo (angoli misurati (0..3)) -> nessuna pulizia.
    # ⚠️ Molto panoramico (4,9:1): a 513 di larghezza esce 513x105, il piu'
    #    basso del menu, ma con la stessa larghezza di tutti gli altri.
    ("LOGHI/qbert.png", "qbert.scr", 240, None, 513),
    # Pole Position (Namco 1982, 2026-10-05, menu GIOCHI ARCADE): marquee
    # 1199x369 indicato dall'utente (LOGHI/pole-position_marquee.jpg), con BANDE
    # NERE sopra (41 px) e sotto (50 px) attorno alla cornice bianca (misurate)
    # -> "cropblack", come CABAL. Esce 513x121.
    ("LOGHI/pole-position_marquee.jpg", "polepos.scr", 240, "cropblack", 513),
    # Star Wars (Atari 1983, 2026-10-09, menu GIOCHI ARCADE): marquee 1199x369
    # indicato dall'utente (LOGHI/star-wars_marquee.jpg), con BANDE NERE sopra
    # (66 px), sotto (71 px) e ai lati (50/55 px) attorno al pannello blu e
    # alle righe bianche (misurate: pixel oltre la soglia solo in righe 66..297,
    # colonne 50..1143) -> "cropblack", come POLE POSITION. Esce 513x109.
    ("LOGHI/star-wars_marquee.jpg", "starwars.scr", 240, "cropblack", 513),
    # Exerion (Jaleco 1983, 2026-10-12, menu SHOOT'EM UP): marquee 603x192
    # indicato dall'utente (LOGHI/exerion logo.jpeg), col disegno che riempie
    # tutto il rettangolo fino ai bordi (guardato: niente bande ne' fondo da
    # togliere) -> nessuna pulizia. Esce 513x163.
    ("LOGHI/exerion logo.jpeg", "exerion.scr", 240, None, 513),
    # Tempest (Atari 1981, 2026-10-14, menu GIOCHI SPINNER): logo indicato
    # dall'utente (LOGHI/tempest logo.jpeg, lo stesso file dello SPINNERINO), su
    # fondo BIANCO con le lettere rosse/gialle chiuse da un contorno viola e i
    # riflessi chiari DENTRO il contorno -> "flood" come GAPLUS (solo il bianco
    # connesso ai bordi), NON "flood+white", che si mangerebbe i riflessi.
    ("LOGHI/tempest logo.jpeg", "tempest.scr", 240, "flood", 513),
    # Super Breakout (Atari 1978, 2026-10-17, menu GIOCHI SPINNER): marquee
    # 350x102 indicato dall'utente (LOGHI/super-breakout.jpg, lo stesso dello
    # SPINNERINO), col fondo GIALLO del disegno che riempie il rettangolo fino ai
    # bordi (angoli misurati (161,169,92) (200,195,75) (172,162,30) (201,205,144))
    # -> nessuna pulizia: un "flood" cerca il BIANCO e qui non c'e' fondo da
    # togliere.
    ("LOGHI/super-breakout.jpg", "sbrkout.scr", 240, None, 513),
]

# --- loghi del sottomenu NEO GEO (neogeo_menu.cpp) -> /neogeo/ sulla SD ------
# Qui il tetto d'altezza NON serve: nel menu NEO GEO il logo sta a y=110 e la
# lista parte a y=440, quindi ci stanno 330 px (nel menu ARCADE erano 240).
NEOGEO_LOGOS = [
    # Metal Slug: logo fornito dall'utente (582x343, 1.70:1), su fondo BIANCO ->
    # "flood" dai bordi (i chiari INTERNI al disegno restano).
    # ⭐ Larghezza 513 = **la stessa di Ghosts'n Goblins**, su richiesta ("con la
    # stessa dimensione del logo GNG"): con l'aspetto preservato viene 513x302.
    # E' piu' alto degli altri (gng 166) solo perche' questo logo e' molto meno
    # panoramico; NON si stira all'altezza di gng — le card di menu non si
    # deformano, vedi l'intestazione di questo file.
    ("LOGHI/metal slug logo.jpeg", "mslug.scr", None, "flood+white", 513),

    # Metal Slug 2: logo fornito dall'utente (612x326, 1.88:1), anch'esso su
    # fondo BIANCO. ⭐ Larghezza 513, **la stessa di Metal Slug** su richiesta
    # ("con le stesse dimensioni di metal slug che c'e' gia'"): con l'aspetto
    # preservato viene 513x273. Piu' basso di mslug.scr (513x302) soltanto
    # perche' questo marquee e' piu' panoramico — la larghezza, che e' cio' che
    # si vede allineato nel menu, e' identica. Il layout regge: il logo sta a
    # y=110 e la lista parte a 440, quindi ci sono 330 px.
    ("LOGHI/metal slug 2 logo.jpeg", "mslug2.scr", None, "flood+white", 513),

    # Art of Fighting 2: logo fornito dall'utente (399x227, 1.76:1), fondo BIANCO.
    # ⭐ "flood" e NON "flood+white" come i due Metal Slug: qui il bianco pieno
    # RACCHIUSO dal disegno NON e' sfondo — sono le luci del "2" e il contorno
    # bianco di "of". Generate e confrontate le due versioni
    # (_verify_gfx/aof2_flood.png e aof2_flood_white.png): la seconda BUCA il "2".
    # Il flood dai bordi basta: solo l'1,5% dei pixel chiari resta racchiuso
    # (occhielli delle lettere) e a video non si distingue.
    # ⭐ Larghezza 513 come mslug e mslug2: con l'aspetto preservato viene
    # 513x292, e fra il logo (y=110) e la lista (y=440) ci sono 330 px.
    ("LOGHI/art of fighter 2.jpeg", "aof2.scr", None, "flood", 513),

    # Aero Fighters 2 (set `sonicwi2`): logo fornito dall'utente (237x186,
    # 1,27:1), **gia' su fondo NERO** — i quattro angoli misurano (0,0,0) e il
    # 51,5% dei pixel e' quasi-nero: nessuna pulizia (ne' crop ne' flood).
    # ⛔ Qui la larghezza 513 degli altri tre NON si puo' usare: questo marquee e'
    # molto meno panoramico degli altri e a 513 verrebbe alto **403 px**, cioe'
    # finirebbe SOPRA la lista dei giochi (logo a y=110, lista a y=440: 330 px).
    # Si limita l'ALTEZZA a 300 e la larghezza scende da sola a 382 con l'aspetto
    # preservato — le card di menu non si deformano (vedi l'intestazione).
    # Cosi' il logo finisce a y=410, 30 px prima della lista.
    ("LOGHI/aerofighters2_logo.png", "sonicwi2.scr", 300, None, 513),

    # Metal Slug 5: ⭐ il logo e' **ritagliato dalla schermata del titolo
    # generata dall'emulatore** (_verify_gfx/neogeo_harness, quadro 800: la
    # finestra x 55..300, y 30..150), col gradiente viola scuro del fondo
    # annerito sotto soglia. Sono i pixel VERI del gioco, e il logo esiste senza
    # dover cercare un marquee in giro. Stessa tecnica usata per SUPER XEVIOUS.
    # ⚠️ Per usare un marquee fotografico basta sovrascrivere
    #    LOGHI/metal slug 5 logo.png e rilanciare questo script.
    # ⭐ Larghezza 513 come tutti gli altri Metal Slug; con l'aspetto preservato
    # (2,04:1) viene 513x251, fra mslug3 (241) e mslug4 (307). Il logo sta a
    # y=110 e la lista parte a 440: ci sono 330 px, quindi entra comodo.
    ("LOGHI/metal slug 5 logo.png", "mslug5.scr", None, None, 513),

    # Blazing Star: ⭐ come Metal Slug 5, il logo e' **ritagliato dalla schermata
    # del titolo generata dall'emulatore** (_verify_gfx/neogeo_harness, quadro
    # 4800: finestra x 20..330, y 10..115), col fondo stellato annerito solo
    # dove e' molto scuro — i pianeti dietro le lettere restano.
    # ⚠️ Per usare il marquee fotografico basta sovrascrivere
    #    LOGHI/blazing star logo.png e rilanciare questo script.
    # ⭐ Larghezza 513 come tutti gli altri; con l'aspetto preservato (2,95:1)
    # viene 513x174, il piu' basso del sottomenu — sta comodo (logo a y=110,
    # lista a y=440).
    ("LOGHI/blazing star logo.png", "blazstar.scr", None, None, 513),

    # Puzzle Bobble: ⭐ logo **ritagliato dalla schermata del titolo generata
    # dall'emulatore** (quadro 2400, finestra x 28..310 y 18..166: la nuvola
    # gialla piu' i due draghetti ai lati), fondo stellato annerito sotto soglia.
    # ⚠️ Il marquee mandato in chat il 2026-08-05 era quello di **BUBBLE
    #    BOBBLE**, che e' un altro gioco (sta gia' nel menu ARCADE): non e'
    #    stato usato. Per metterne uno vero basta salvarlo come
    #    LOGHI/puzzle bobble logo.png e rilanciare questo script.
    # ⭐ Larghezza 513; con l'aspetto preservato (1,91:1) viene 513x269, sotto i
    # 330 px che ci sono fra il logo (y=110) e la lista (y=440).
    ("LOGHI/puzzle bobble logo.png", "pbobblen.scr", None, None, 513),

    # View Point (Sammy/Aicom 1992): **marquee vero fornito dall'utente**
    # (480x206, 2,33:1). Ha sostituito il ripiego della prima ora, che era un
    # ritaglio della schermata del titolo prodotta dal nostro emulatore (quello
    # resta in _verify_gfx/viewpoin_ritaglio_check.png).
    # ATTENZIONE: **nessuna pulizia**. I quattro angoli sono quasi neri (12..19)
    # perche' il fondo del marquee E' nero, ma la grafica colorata arriva fino ai
    # bordi in basso: un "cropblack" mangerebbe i palazzi e i fuochi d'artificio.
    # Larghezza 513 come tutti gli altri: con l'aspetto preservato viene 513x220,
    # il piu' alto del sottomenu NEO GEO. Ci sta: li' il logo parte da y=110 e la
    # lista dei giochi da y=440, quindi ci sono 330 px.
    ("LOGHI/viewpoint logo.jpg", "viewpoin.scr", None, None, 513),

    # Metal Slug X: marquee fornito dall'utente (725x359, 2,02:1), fondo BIANCO.
    # ⭐ Sostituisce il ritaglio della schermata del titolo che si era usato come
    #   ripiego finche' il marquee non c'era (_verify_gfx/neogeo_harness, quadro
    #   1800, finestra x 126..228 y 20..90 — se un giorno servisse di nuovo, il
    #   PNG e' ancora in LOGHI/metal slug x logo.png).
    # ⭐ "flood+white" come Metal Slug e Metal Slug 2, e qui e' la scelta GIUSTA
    #   proprio per il motivo per cui su Art of Fighting 2 era sbagliata: i
    #   bianchi racchiusi dal disegno non sono luci, sono i GRAFFI dentro le
    #   lettere di METAL e SLUG — nel marquee si vede lo sfondo attraverso, e su
    #   fondo nero devono diventare NERI. Col solo "flood" restano macchie
    #   bianche in mezzo alle lettere. Verificato guardando le due versioni
    #   (_verify_gfx/msx_flood.png e msx_flood_white.png): la seconda passata
    #   tocca lo 0,53% dei pixel e sono tutti graffi — la X metallica e i suoi
    #   rivetti non cambiano di un pixel.
    # ⭐ Larghezza 513 come tutti gli altri Metal Slug: con l'aspetto preservato
    #   viene 513x254, sotto i 330 px che ci sono fra il logo (y=110) e la lista
    #   (y=440). Niente tetto d'altezza, a differenza del ritaglio di prima che
    #   era poco panoramico.
    ("LOGHI/metal slug x2.jpg", "mslugx.scr", None, "flood+white", 513),

    # Metal Slug 3: logo fornito dall'utente (952x448), **PNG con TRASPARENZA** —
    # i quattro angoli hanno alpha 0. Nessuna pulizia da fare: basta appoggiarlo
    # sul NERO (lo fa build(), vedi sotto) e lo sfondo sparisce da solo.
    # ⭐ Larghezza 513 come gli altri Metal Slug. Questo marquee e' il piu'
    # panoramico del gruppo (2,13:1) quindi viene 513x241, il piu' BASSO: fra il
    # logo (y=110) e la lista (y=440) di px ce ne sono 330, quindi ci sta largo.
    ("LOGHI/metal slug 3 logo.png", "mslug3.scr", None, None, 513),

    # Metal Slug 4: logo fornito dall'utente (800x478, 1,67:1).
    # ⛔ A differenza di Metal Slug 3 questo e' un **JPEG**, e il JPEG non ha
    #    trasparenza: la SCACCHIERA di sfondo e' finita DENTRO l'immagine (gli
    #    angoli alternano 255,255,255 e 221,221,221). Appoggiarlo sul nero come
    #    mslug3 lascerebbe la scacchiera bene in vista.
    # ⭐ Si usa "flood": WHITE_TH e' 200, quindi ENTRAMBI i grigi della scacchiera
    #    contano come sfondo, e la scacchiera tocca tutti e quattro i bordi ->
    #    il riempimento connesso la mangia tutta.
    # ⭐ "flood" e NON "flood+white", per lo stesso motivo di Art of Fighting 2:
    #    le lettere cromate hanno lampi BIANCHI PIENI dentro il disegno, e la
    #    soglia dura (240) li bucherebbe.
    # ⭐ Larghezza 513 come tutti gli altri Metal Slug: con l'aspetto preservato
    #    viene 513x306, praticamente identico a mslug.scr (513x302). Fra il logo
    #    (y=110) e la lista (y=440) ci sono 330 px, quindi ci sta.
    ("LOGHI/metal-slug-4.jpg", "mslug4.scr", None, "flood", 513),

    # "Metal Slug 6" (set `mslug3b6`, l'hack su cartuccia Metal Slug 3): logo
    # fornito dall'utente (600x372, 1,61:1). E' un ritaglio di schermata su
    # fondo SCURO — i quattro angoli misurano (42,39,30) (18,18,16) (31,32,26)
    # (16,11,8) — quindi NESSUNA pulizia: un "flood" cerca il BIANCO e qui non
    # troverebbe niente, un "cropblack" (soglia 40) mangerebbe mezzo sfondo.
    # ⭐ Larghezza 513 come tutti gli altri Metal Slug; con l'aspetto preservato
    # viene 513x318, il piu' alto del sottomenu (mslug4 307) ma sotto i 330 px
    # che ci sono fra il logo (y=110) e la lista (y=440).
    ("LOGHI/Metal slug 6 logo.jpg", "mslug3b6.scr", None, None, 513),
]

# Soglia "e' bianco" su tutti e tre i canali. 200 e non 230: il marquee di Hyper
# Sports ha un bordo GRIGIO CHIARO (~220) che con 230 restava dentro il ritaglio e
# si vedeva come una riga chiara sotto il logo. Alzarla e' sicuro: nel "crop" cambia
# solo il bounding box (i bianchi INTERNI al disegno non vengono toccati) e nel
# "flood" si parte dai bordi (le stelle dentro la H non sono raggiungibili).
WHITE_TH = 200

# Soglia del bianco PIENO, usata solo da "flood+white" (vedi sopra): 240 lascia
# stare i grigi chiari del disegno e prende solo lo sfondo rimasto.
HARD_WHITE_TH = 240

# Soglia "e' nero", usata solo da "cropblack": le bande del marquee di Strider
# misurano 14 (JPEG/PNG non danno mai 0 pieno), il disegno parte molto piu' su.
BLACK_TH = 40



def alza_rosso(im, dy=6):
    """Alza di `dy` pixel la parte ROSSA del disegno (richiesta dell'utente sul
    logo di Xevious: nel file sorgente il riempimento rosso e' piu' basso del
    contorno). Si sposta la banda rossa prendendo, per i pixel interessati, il
    colore da `dy` righe piu' in basso: cosi' il rosso sale e non lascia buchi."""
    im = im.convert('RGB')
    w, h = im.size
    src = im.load()
    out = Image.new('RGB', (w, h))
    dst = out.load()
    def rosso(p):
        return p[0] > 110 and p[1] < 90 and p[2] < 90
    for y in range(h):
        for x in range(w):
            giu = src[x, y + dy] if y + dy < h else src[x, h - 1]
            dst[x, y] = giu if (rosso(giu) or rosso(src[x, y])) else src[x, y]
    return out

def is_white(p):
    return p[0] >= WHITE_TH and p[1] >= WHITE_TH and p[2] >= WHITE_TH


def crop_white_border(im):
    """Ritaglia la cornice bianca (bounding box dei pixel NON bianchi)."""
    im = im.convert('RGB')
    w, h = im.size
    px = im.load()
    x0, y0, x1, y1 = w, h, -1, -1
    for y in range(h):
        for x in range(w):
            if not is_white(px[x, y]):
                if x < x0: x0 = x
                if y < y0: y0 = y
                if x > x1: x1 = x
                if y > y1: y1 = y
    if x1 < x0 or y1 < y0:
        return im                      # tutta bianca: lascia stare
    return im.crop((x0, y0, x1 + 1, y1 + 1))


def crop_black_border(im):
    """Ritaglia la cornice NERA (bounding box dei pixel NON quasi-neri). Gemello
    di crop_white_border per i marquee fotografici gia' su fondo nero che pero'
    arrivano con le bande del letterbox: senza toglierle, il logo entra piu'
    piccolo degli altri dentro un rettangolo nero piu' grande.
    La soglia e' generosa (il nero del JPEG non e' mai 0,0,0: sul marquee di
    Strider le bande misurano 14) ma resta ben sotto qualunque dettaglio scuro
    del disegno."""
    im = im.convert('RGB')
    w, h = im.size
    px = im.load()
    x0, y0, x1, y1 = w, h, -1, -1
    for y in range(h):
        for x in range(w):
            p = px[x, y]
            if p[0] > BLACK_TH or p[1] > BLACK_TH or p[2] > BLACK_TH:
                if x < x0: x0 = x
                if y < y0: y0 = y
                if x > x1: x1 = x
                if y > y1: y1 = y
    if x1 < x0 or y1 < y0:
        return im                      # tutta nera: lascia stare
    return im.crop((x0, y0, x1 + 1, y1 + 1))


def flood_white_to_black(im):
    """Sfondo bianco -> nero, per RIEMPIMENTO dai bordi (4-vicini). Cosi' i
    bianchi interni al disegno (stelle, contorni) NON vengono mangiati."""
    im = im.convert('RGB')
    w, h = im.size
    px = im.load()
    stack = []
    for x in range(w):
        stack.append((x, 0)); stack.append((x, h - 1))
    for y in range(h):
        stack.append((0, y)); stack.append((w - 1, y))
    seen = bytearray(w * h)
    while stack:
        x, y = stack.pop()
        if x < 0 or y < 0 or x >= w or y >= h:
            continue
        i = y * w + x
        if seen[i]:
            continue
        seen[i] = 1
        if not is_white(px[x, y]):
            continue
        px[x, y] = (0, 0, 0)
        stack.append((x + 1, y)); stack.append((x - 1, y))
        stack.append((x, y + 1)); stack.append((x, y - 1))
    return im

def hard_white_to_black(im):
    """Annerisce OGNI pixel di bianco pieno rimasto, ovunque si trovi. Da usare
    dopo flood_white_to_black, per lo sfondo racchiuso dal disegno."""
    im = im.convert('RGB')
    w, h = im.size
    px = im.load()
    for y in range(h):
        for x in range(w):
            p = px[x, y]
            if p[0] >= HARD_WHITE_TH and p[1] >= HARD_WHITE_TH and p[2] >= HARD_WHITE_TH:
                px[x, y] = (0, 0, 0)
    return im


def to_scr(img, path):
    img = img.convert('RGB')
    w, h = img.size
    px = img.tobytes()
    out = bytearray(struct.pack('<HHH', 0x5343, w, h))
    for i in range(0, len(px), 3):
        r, g, b = px[i], px[i+1], px[i+2]
        out += struct.pack('<H', ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3))
    open(path, 'wb').write(out)
    print(f"  {path}: {w}x{h}, {len(out)} byte")

def build(entries, out_dir):
    os.makedirs(out_dir, exist_ok=True)
    for entry in entries:
        src, dst, max_h, bg = entry[:4]
        want_w = entry[4] if len(entry) > 4 else None
        if not os.path.isfile(src):
            print(f"  ATTENZIONE: manca '{src}', salto")
            continue
        im = Image.open(src)
        # PNG con canale alpha (Metal Slug 3): si appoggia sul NERO prima di
        # tutto il resto. Senza questo, il ridimensionamento LANCZOS lavora sui
        # pixel trasparenti come se fossero pieni e sui bordi restano aloni.
        if im.mode in ("RGBA", "LA") or (im.mode == "P" and "transparency" in im.info):
            im = im.convert("RGBA")
            fondo = Image.new("RGBA", im.size, (0, 0, 0, 255))
            im = Image.alpha_composite(fondo, im).convert("RGB")
        if dst == "xevious.scr":
            im = alza_rosso(im, 6)      # ⭐ richiesta dell'utente
        if bg == "crop":
            im = crop_white_border(im)
        elif bg == "cropblack":
            im = crop_black_border(im)
        elif bg == "flood":
            im = flood_white_to_black(im)
        elif bg == "flood+white":
            im = hard_white_to_black(flood_white_to_black(im))
        w, h = im.size
        tw = want_w if want_w else TARGET_W
        th = round(h * tw / w)                # aspect ratio preservato
        if max_h and th > max_h:              # limita l'altezza (non copre la lista)
            th = max_h
            tw = round(w * th / h)
        im = im.resize((tw, th), Image.LANCZOS)
        to_scr(im, os.path.join(out_dir, dst))


def main():
    print("[GIOCHI ARCADE]")
    build(LOGOS, OUT_DIR)
    print("[NEO GEO]")
    build(NEOGEO_LOGOS, OUT_DIR_NEOGEO)
    print(f"Fatto. Copiare '{OUT_DIR}' in /arcade/ e '{OUT_DIR_NEOGEO}' in /neogeo/ sulla SD.")

if __name__ == "__main__":
    main()

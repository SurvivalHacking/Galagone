#!/usr/bin/env python3
# -*- coding: utf-8 -*-

# --- ancoraggio alla RADICE DEL PROGETTO ------------------------------------
# Come tutti gli script di questo progetto: ne esiste una copia in
# "ROM CONVERTER PY/" e deve funzionare da entrambe le posizioni
# ([[feedback_python_converters]]).
import os as _os
def _project_root():
    d = _os.path.dirname(_os.path.abspath(__file__))
    for cand in (d, _os.path.dirname(d)):
        if _os.path.isfile(_os.path.join(cand, "GALAGONE.ino")):
            return cand
    return d
_os.chdir(_project_root())
# ============================================================================
# romconv_dkong.py — DONKEY KONG (Nintendo 1981): dati per la microSD.
#
# ⛔⛔ LA FONTE NON E' LA ZIP MAME, ED E' UNA SCELTA DICHIARATA.
# `ROMS/dkong.zip` **non c'e'** (ne' qui ne' in "ROM SPINNERINO"): l'unica fonte
# disponibile sono gli header del porting SPINNERINO PLUS, che e' codice **che
# gira su hardware**. E' la fonte giusta per l'ARCHITETTURA e per i dati gia'
# decodificati ([[feedback_porta_non_riprogettare]]), ma NON e' una verifica
# indipendente: se un domani arriva la zip, si aggiunge qui il ramo di decodifica
# e `--verifica` diventa la prova completa che il progetto usa per tutti gli
# altri giochi ([[feedback_verify_against_source_not_copy]]).
#
# ⛔⛔⛔ LE TAVOLOZZE DI SPINNERINO SONO BYTE-SWAPPED e qui vanno GIRATE.
# Quel progetto scrive su un display SPI che vuole RGB565 a byte invertiti; il
# pannello DSI del CABINATONE vuole i valori nativi. E' la prima delle tre
# trappole di ogni porting nuovo, gia' pagata su 1942 («il titolo sembrava
# giusto e in partita il mare era un retino verde/rosso») e su NIBBLER.
# Verifica che sia davvero cosi', senza indovinare: `0x00F8` girato e' `0xF800`,
# cioe' ROSSO PIENO, e `0x1F00` girato e' `0x001F`, BLU PIENO — i due colori di
# cui Donkey Kong e' fatto. Senza girarli sarebbero un grigio-blu e un verde
# scuro. La prova vera resta il confronto del titolo con lo screenshot MAME,
# che fa l'harness.
#
# Uso:
#   python romconv_dkong.py              scrive i .bin in DA COPIARE SU SD/dkong/
#   python romconv_dkong.py --verifica   non scrive: rilegge i .bin e ricostruisce
#                                        gli header, confrontandoli VALORE PER
#                                        VALORE con quelli di SPINNERINO
# ============================================================================
import os
import re
import sys
import struct

SPIN = os.path.join("..", "SPINNERINO PLUS WIFI", "BACKUP SPINNERINO PLUS",
                    "SPINNERINO", "machines", "dkong")
OUT_DIR = os.path.join("DA COPIARE SU SD", "dkong")

VERIFICA = "--verifica" in sys.argv


# ------------------------------------------------------------------ parser
def leggi_array(nome_file, nome_array):
    """Estrae i valori numerici di un array C da un header.

    ⚠️ I COMMENTI VANNO TOLTI PRIMA: negli header generati ce ne sono con dentro
    dei numeri, e contarli come dati sposta TUTTO di qualche posizione senza dare
    nessun errore. E' la stessa svista gia' pagata sul parser del font
    ([[feedback_no_debug_static_only]] punto 5: prima di accusare i dati si
    verifica lo strumento).
    ⚠️ E si parte dalla graffa che segue l'`=` di QUELL'array: `dkong_cmap.h`
    ne contiene DUE (`dkong_colormap` e `dkong_colormap_sprite`) e leggere fino
    a fine file li fonderebbe.
    """
    testo = open(os.path.join(SPIN, nome_file), encoding="utf-8",
                 errors="replace").read()
    testo = re.sub(r"/\*.*?\*/", " ", testo, flags=re.S)
    testo = re.sub(r"//[^\n]*", " ", testo)

    m = re.search(r"\b%s\s*(?:\[[^\]]*\])+\s*=\s*" % re.escape(nome_array), testo)
    if not m:
        sys.exit("ERRORE: non trovo l'array %s in %s" % (nome_array, nome_file))

    # dalla prima graffa aperta fino alla sua chiusura, contando le graffe
    i = testo.index("{", m.end())
    liv, j = 0, i
    while j < len(testo):
        if testo[j] == "{":
            liv += 1
        elif testo[j] == "}":
            liv -= 1
            if liv == 0:
                break
        j += 1
    corpo = testo[i:j + 1]
    return [int(v, 0) for v in re.findall(r"0[xX][0-9a-fA-F]+|\d+", corpo)]


def swap16(v):
    """RGB565 di SPINNERINO (byte invertiti) -> nativo del pannello DSI."""
    return ((v & 0xFF) << 8) | ((v >> 8) & 0xFF)


# ------------------------------------------------------------------ i dati
# Ogni voce: (file .bin, header, array, formato, quanti valori attesi, gira i byte)
#   'B' = 1 byte · 'H' = 2 byte little-endian · 'I' = 4 byte little-endian
TABELLA = [
    ("rom1.bin",    "dkong_rom1.h",           "dkong_rom_cpu1",         "B", 16384, False),
    ("rom2.bin",    "dkong_rom2.h",           "dkong_rom_cpu2",         "B",  4096, False),
    ("tiles.bin",   "dkong_tilemap.h",        "dkong_tilemap",          "H",  2048, False),
    ("sprites.bin", "dkong_spritemap.h",      "dkong_sprites",          "I",  8192, False),
    # ⛔ le due sole tabelle in cui i byte vanno GIRATI: sono COLORI
    ("cmap.bin",    "dkong_cmap.h",           "dkong_colormap",         "H",  4096, True),
    ("cmaps.bin",   "dkong_cmap.h",           "dkong_colormap_sprite",  "H",   256, True),
    ("s_walk0.bin", "dkong_sample_walk0.h",   "dkong_sample_walk0",     "B",  None, False),
    ("s_walk1.bin", "dkong_sample_walk1.h",   "dkong_sample_walk1",     "B",  None, False),
    ("s_walk2.bin", "dkong_sample_walk2.h",   "dkong_sample_walk2",     "B",  None, False),
    ("s_jump.bin",  "dkong_sample_jump.h",    "dkong_sample_jump",      "B",  None, False),
    ("s_stomp.bin", "dkong_sample_stomp.h",   "dkong_sample_stomp",     "B",  None, False),
    ("s_roar.bin",  "dkong_sample_roar.h",    "dkong_sample_roar",      "B",  None, False),
    ("s_fall.bin",  "dkong_sample_fall.h",    "dkong_sample_fall",      "B",  None, False),
    ("s_snap.bin",  "dkong_sample_snapjaw.h", "dkong_sample_snapjaw",   "B",  None, False),
]

PASSO = {"B": 1, "H": 2, "I": 4}


def main():
    if not os.path.isdir(SPIN):
        sys.exit("ERRORE: non trovo gli header di SPINNERINO in\n  %s"
                 % os.path.abspath(SPIN))
    if not VERIFICA:
        os.makedirs(OUT_DIR, exist_ok=True)

    ok = errori = 0
    totale = 0
    print("DONKEY KONG - dati per la microSD  (fonte: header SPINNERINO PLUS)")
    print("-" * 74)

    for bin_name, hdr, arr, fmt, attesi, gira in TABELLA:
        vals = leggi_array(hdr, arr)
        if attesi is not None and len(vals) != attesi:
            print("  %-12s ERRORE: %d valori invece di %d" % (bin_name, len(vals), attesi))
            errori += 1
            continue

        usciti = [swap16(v) for v in vals] if gira else vals
        dati = struct.pack("<%d%s" % (len(usciti), fmt), *usciti)
        percorso = os.path.join(OUT_DIR, bin_name)

        if VERIFICA:
            # ⭐ Il giro COMPLETO: si rilegge il .bin dalla cartella di staging e
            # si ricostruiscono i valori dell'header, girando indietro i byte
            # dove erano stati girati. Se combaciano tutti, il file sulla SD
            # contiene esattamente cio' che il porting che GIRA ha in flash.
            if not os.path.isfile(percorso):
                print("  %-12s ERRORE: manca (lancia lo script senza --verifica)" % bin_name)
                errori += 1
                continue
            grezzi = open(percorso, "rb").read()
            if len(grezzi) != len(dati):
                print("  %-12s ERRORE: %d byte sul disco, %d attesi"
                      % (bin_name, len(grezzi), len(dati)))
                errori += 1
                continue
            riletti = list(struct.unpack("<%d%s" % (len(usciti), fmt), grezzi))
            indietro = [swap16(v) for v in riletti] if gira else riletti
            diversi = sum(1 for a, b in zip(indietro, vals) if a != b)
            if diversi:
                print("  %-12s ERRORE: %d valori diversi dall'header" % (bin_name, diversi))
                errori += 1
            else:
                print("  %-12s OK  %6d valori, %7d byte%s"
                      % (bin_name, len(vals), len(grezzi),
                         "  (byte girati)" if gira else ""))
                ok += 1
                totale += len(grezzi)
        else:
            open(percorso, "wb").write(dati)
            print("  %-12s scritto  %6d valori, %7d byte%s"
                  % (bin_name, len(vals), len(dati),
                     "  (byte girati)" if gira else ""))
            ok += 1
            totale += len(dati)

    print("-" * 74)
    print("%s: %d su %d   totale %d byte (%.1f KB)"
          % ("VERIFICA" if VERIFICA else "SCRITTI", ok, len(TABELLA), totale, totale / 1024.0))
    if not VERIFICA:
        print("Copia la cartella '%s' sulla SD come /dkong/" % OUT_DIR)
    if errori:
        sys.exit(1)


if __name__ == "__main__":
    main()

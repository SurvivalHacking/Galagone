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
# romconv_rbisland_cchip.py -- i dati del c-chip di RAINBOW ISLANDS
#
# Produce  machines/rbisland/rbisland_cchip_data.h  a partire dal sorgente MAME
# **0.180**, `src/mame/machine/rbisland.cpp` (Robert Gallagher, 2002).
#
# ⭐⭐ PERCHE' UNO SCRIPT E NON UN COPIA-INCOLLA
# Sono **migliaia di valori**: i percorsi degli arcobaleni, le sequenze di
# animazione dei mostri, le altezze e gli indirizzi dei 50 quadri, le
# coordinate delle porte di uscita. Un refuso non darebbe nessun errore di
# compilazione: produrrebbe un mostro sbagliato in UN mondo solo, scoperto da
# chi ci gioca settimane dopo ([[feedback_verify_against_source_not_copy]]).
#
# ⭐ I CONTROLLI CHE RENDONO LA TRASCRIZIONE UNA PROVA (non una speranza).
# Non basta «lo script e' girato»: ogni struttura ha un numero che DEVE tornare,
# e sono numeri che vengono dal GIOCO, non dal parser:
#   · 10 tabelle BANK4 + 10 BANK5 + 10 BANK7  -> i dieci MONDI;
#   · 50 altezze e 50 indirizzi di quadro     -> i cinquanta QUADRI
#                                                (40 normali + 10 segreti);
#   · 15 x 6 coordinate di "goal in"          -> le 15 varianti della porta;
#   · 10 x 8 valori di patch per la Extra Version;
#   · nessuna tabella puo' superare **1022 byte**: i banchi del c-chip sono da
#     1 KB e le BANK4/5/6/7 vengono copiate a partire dall'offset 2
#     (`memcpy(m_CRAM[4] + 2, ...)`). Se una sforasse, scriverebbe nel banco di
#     qualcun altro — che e' un difetto a orologeria, non un errore.
#
# ⭐⭐ SI PORTANO ANCHE I DATI DELLA "EXTRA VERSION" pur girando il set normale.
# Sono 10x8 word di patch e una tabella di 320 byte: costano pochissimo e sono
# l'intera differenza fra i due set dal lato del c-chip. Non si pota una tabella
# perche' oggi se ne espone un caso solo ([[feedback_porta_non_riprogettare]],
# punto 4) — e qui c'e' un motivo in piu': se un giorno arrivasse
# `rbislande.zip`, il lavoro sul c-chip sarebbe gia' fatto.
#
# ⛔ Il sorgente NON sta nel pacchetto: e' un file di MAME. Va scaricato da
#    https://raw.githubusercontent.com/mamedev/mame/mame0180/src/mame/machine/rbisland.cpp
#    e passato a questo script. Serve solo a RIGENERARE l'header, che nel
#    progetto c'e' gia': non e' un passo dell'installazione.
#
# Uso:  python romconv_rbisland_cchip.py <percorso/machine_rbisland.cpp>
#       python romconv_rbisland_cchip.py <sorgente> --verifica
# ============================================================================
import sys, re

OUT = _os.path.join("machines", "rbisland", "rbisland_cchip_data.h")

MAX_BANK = 0x400            # un banco del c-chip: 1 KB


def numeri(body):
    return [int(x, 16) if x.lower().startswith("0x") else int(x)
            for x in re.findall(r"0x[0-9a-fA-F]+|\b\d+\b", body)]


def array8(src, nome):
    m = re.search(r"static const uint8_t %s\[\]\s*=\s*\{(.*?)\};" % nome, src, re.S)
    if not m:
        raise SystemExit("ERRORE: non trovo la tabella '%s'.\n"
                         "        E' il sorgente giusto? Serve MAME 0.180 "
                         "machine/rbisland.cpp." % nome)
    return numeri(m.group(1))


def estrai(path):
    src = open(path, encoding="utf-8", errors="replace").read()
    t = {}

    # --- i banchi a byte --------------------------------------------------
    nomi = ["CROM_BANK1", "CROM_BANK2", "CROM_BANK6", "CROM_BANK6_EXTRA"]
    for w in range(10):
        nomi += ["CROM_BANK4_WORLD%d" % w, "CROM_BANK5_WORLD%d" % w,
                 "CROM_BANK7_WORLD%d" % w]
    for n in nomi:
        t[n] = array8(src, n)

    # --- cchip_extra_patch[][8] : word ------------------------------------
    m = re.search(r"static const uint16_t cchip_extra_patch\[\]\[8\]\s*=\s*\{(.*?)\n\};", src, re.S)
    if not m:
        raise SystemExit("ERRORE: non trovo cchip_extra_patch.")
    patch = [numeri(r) for r in re.findall(r"\{([^{}]*)\}", m.group(1))]

    # --- cchip_goalin[15][6] : byte ---------------------------------------
    m = re.search(r"static const uint8_t cchip_goalin\[15\]\[6\]\s*=\s*\{(.*?)\n\};", src, re.S)
    if not m:
        raise SystemExit("ERRORE: non trovo cchip_goalin.")
    goalin = [numeri(r) for r in re.findall(r"\{([^{}]*)\}", m.group(1))]

    # --- altezze e indirizzi dei quadri -----------------------------------
    m = re.search(r"static const uint16_t cchip_round_height\[\]\s*=\s*\{(.*?)\};", src, re.S)
    if not m:
        raise SystemExit("ERRORE: non trovo cchip_round_height.")
    height = numeri(m.group(1))
    m = re.search(r"static const uint32_t cchip_round_address\[\]\s*=\s*\{(.*?)\};", src, re.S)
    if not m:
        raise SystemExit("ERRORE: non trovo cchip_round_address.")
    address = numeri(m.group(1))

    # ================== I CONTROLLI CHE VALGONO QUANTO I DATI ==============
    if len(patch) != 10 or any(len(r) != 8 for r in patch):
        raise SystemExit("ERRORE: cchip_extra_patch deve essere 10 mondi x 8 valori, "
                         "letto %d x %s." % (len(patch), [len(r) for r in patch]))
    if len(goalin) != 15 or any(len(r) != 6 for r in goalin):
        raise SystemExit("ERRORE: cchip_goalin deve essere 15 x 6, letto %d x %s."
                         % (len(goalin), [len(r) for r in goalin]))
    if len(height) != 50:
        raise SystemExit("ERRORE: cchip_round_height ha %d voci, ne servono 50 "
                         "(40 quadri + 10 stanze segrete)." % len(height))
    if len(address) != 50:
        raise SystemExit("ERRORE: cchip_round_address ha %d voci, ne servono 50."
                         % len(address))
    for n, v in t.items():
        # le BANK4/5/6/7 vengono copiate a partire dall'offset 2 del banco
        limite = MAX_BANK - 2 if not n.endswith(("BANK1", "BANK2")) else MAX_BANK
        if len(v) > limite:
            raise SystemExit("ERRORE: %s e' lunga %d byte, il banco del c-chip ne "
                             "tiene %d." % (n, len(v), limite))
        if not v:
            raise SystemExit("ERRORE: %s e' vuota." % n)
    return t, patch, goalin, height, address


def riga_valori(vals, per_riga, fmt):
    out = []
    for i in range(0, len(vals), per_riga):
        out.append("    " + " ".join(fmt % v for v in vals[i:i + per_riga]))
    return "\n".join(out)


def componi(t, patch, goalin, height, address, sorgente):
    L = []
    A = L.append
    A("// " + "=" * 74)
    A("// rbisland_cchip_data.h -- GENERATO da romconv_rbisland_cchip.py")
    A("// NON MODIFICARE A MANO: si rigenera dal sorgente MAME 0.180")
    A("//   src/mame/machine/rbisland.cpp  (Robert Gallagher, 2002)")
    A("//")
    A("// Sono i dati che il Taito TC0030CMD (\"c-chip\") restituisce al 68000:")
    A("// percorsi degli arcobaleni, sequenze dei mostri di ogni mondo, altezza e")
    A("// indirizzo dei 50 quadri, coordinate della porta di uscita.")
    A("// Non sono \"protezione\": senza, il gioco non sa com'e' fatto un livello.")
    A("// " + "=" * 74)
    A("#pragma once")
    A("#include <stdint.h>")
    A("")
    tot = 0
    for n in sorted(t.keys()):
        v = t[n]
        tot += len(v)
        A("static const uint8_t %s[%d] = {" % (n, len(v)))
        A(riga_valori(v, 12, "0x%02X,"))
        A("};")
    A("")
    A("// puntatore + dimensione, un record per MONDO (0..9)")
    A("struct CBANK { const uint8_t *data; uint16_t size; };")
    for b in (4, 5, 7):
        A("static const CBANK CROM_BANK%d[10] = {" % b)
        for w in range(10):
            n = "CROM_BANK%d_WORLD%d" % (b, w)
            A("    { CROM_BANK%d_WORLD%d, %d }," % (b, w, len(t[n])))
        A("};")
    A("")
    A("// le differenze della EXTRA VERSION (set rbislande): non si usano col set")
    A("// rbisland, ma si portano lo stesso -- sono l'intera differenza fra i due")
    A("// dal lato del c-chip.")
    A("static const uint16_t cchip_extra_patch[10][8] = {")
    for r in patch:
        A("    { " + " ".join("0x%04X," % v for v in r) + " },")
    A("};")
    A("")
    A("// le 15 varianti delle coordinate Y della porta di uscita: il c-chip vero")
    A("// ne sceglie una A CASO a ogni quadro, e il porting fa lo stesso.")
    A("static const uint8_t cchip_goalin[15][6] = {")
    for r in goalin:
        A("    { " + " ".join("0x%02X," % v for v in r) + " },")
    A("};")
    A("")
    A("static const uint16_t cchip_round_height[50] = {")
    A(riga_valori(height, 8, "0x%04X,"))
    A("};")
    A("")
    A("static const uint32_t cchip_round_address[50] = {")
    A(riga_valori(address, 8, "0x%06X,"))
    A("};")
    A("")
    tot_tot = tot + 10 * 8 * 2 + 15 * 6 + 50 * 2 + 50 * 4
    A("// byte di dati in questo header: %d nei banchi + %d nelle tabelle = %d"
      % (tot, tot_tot - tot, tot_tot))
    A("// (stanno tutti in .rodata, cioe' in FLASH: non costano RAM)")
    return "\n".join(L) + "\n"


def main():
    args = [a for a in sys.argv[1:]]
    verifica = "--verifica" in args
    args = [a for a in args if not a.startswith("--")]
    if not args:
        raise SystemExit(__doc__ or
                         "Uso: python romconv_rbisland_cchip.py <machine/rbisland.cpp di MAME 0.180>")
    sorgente = args[0]
    if not _os.path.isfile(sorgente):
        raise SystemExit("ERRORE: non trovo '%s'." % sorgente)

    t, patch, goalin, height, address = estrai(sorgente)
    testo = componi(t, patch, goalin, height, address, sorgente)

    print("RAINBOW ISLANDS - dati del c-chip (MAME 0.180)")
    for n in sorted(t.keys()):
        print("  %-22s %5d byte" % (n, len(t[n])))
    print("  round_height/address    50 + 50 voci")
    print("  goalin 15x6 - extra_patch 10x8")

    if verifica:
        if not _os.path.isfile(OUT):
            print("VERIFICA: %s NON ESISTE" % OUT)
            return 1
        old = open(OUT, encoding="utf-8").read()
        if old == testo:
            print("VERIFICA: %s identico" % OUT)
            return 0
        print("VERIFICA: %s DIVERSO da quello che si rigenera ora" % OUT)
        return 1

    d = _os.path.dirname(OUT)
    if d and not _os.path.isdir(d):
        _os.makedirs(d)
    open(OUT, "w", encoding="utf-8").write(testo)
    print("scritto %s (%d byte)" % (OUT, len(testo)))
    return 0


if __name__ == "__main__":
    sys.exit(main())

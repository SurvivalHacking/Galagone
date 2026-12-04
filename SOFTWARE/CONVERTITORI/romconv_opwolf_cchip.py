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
# romconv_opwolf_cchip.py -- le tabelle dei livelli del c-chip di OPERATION WOLF
#
# Produce  machines/opwolf/opwolf_cchip_data.h  a partire dal sorgente MAME
# **0.200**, `src/mame/machine/opwolf.cpp` (Bryan McPhail).
#
# ⭐⭐ PERCHE' UNO SCRIPT E NON UN COPIA-INCOLLA
# Sono **1822 valori esadecimali**. Un refuso non darebbe nessun errore di
# compilazione e nemmeno un sintomo riconoscibile: produrrebbe un nemico nel
# posto sbagliato, in UN livello solo, scoperto mesi dopo da chi ci gioca. Con
# lo script la trascrizione e' verificabile e ripetibile
# ([[feedback_verify_against_source_not_copy]]).
#
# ⭐ E il controllo che la rende una PROVA e non una speranza: ogni tabella
# **deve** finire con 0xffff, perche' e' cosi' che il c-chip sa dove fermarsi
# (`while level_data[i] != 0xffff`). Dieci tabelle su dieci che finiscono col
# terminatore giusto dicono che il parsing non ha perso ne' aggiunto valori.
#
# ⛔ Il sorgente NON sta nel pacchetto: e' un file di MAME. Va scaricato da
#    https://raw.githubusercontent.com/mamedev/mame/mame0200/src/mame/machine/opwolf.cpp
#    e passato a questo script. Serve solo a RIGENERARE l'header, che nel
#    progetto c'e' gia': non e' un passo dell'installazione.
#
# Uso:  python romconv_opwolf_cchip.py <percorso/machine_opwolf.cpp>
#       python romconv_opwolf_cchip.py <sorgente> --verifica
# ============================================================================
import sys, re

OUT = _os.path.join("machines", "opwolf", "opwolf_cchip_data.h")


def estrai(path):
    src = open(path, encoding="utf-8", errors="replace").read()
    tabs = []
    for m in re.finditer(r'static const uint16_t (level_data_\d\d)\[\]\s*=\s*\{(.*?)\};', src, re.S):
        name, body = m.groups()
        vals = [int(x, 16) if x.lower().startswith('0x') else int(x)
                for x in re.findall(r'0x[0-9a-fA-F]+|\b\d+\b', body)]
        tabs.append((name, vals))
    if len(tabs) != 10:
        raise SystemExit("ERRORE: attese 10 tabelle level_data_NN, trovate %d.\n"
                         "        E' il sorgente giusto? Serve MAME 0.200 machine/opwolf.cpp."
                         % len(tabs))
    for name, vals in tabs:
        if not vals or vals[-1] != 0xffff:
            raise SystemExit("ERRORE: %s non finisce con 0xffff (ultimo: 0x%04x).\n"
                             "        Il c-chip si fermerebbe fuori dalla tabella."
                             % (name, vals[-1] if vals else 0))
    return tabs


def componi(tabs):
    tot = sum(len(v) for _, v in tabs)
    o = []
    o.append("#pragma once")
    o.append("// ============================================================================")
    o.append("// opwolf_cchip_data.h -- le dieci tabelle di dati dei livelli del c-chip.")
    o.append("//")
    o.append("// ⛔ FILE GENERATO da romconv_opwolf_cchip.py: non si modifica a mano.")
    o.append("// Fonte: MAME 0.200, src/mame/machine/opwolf.cpp (Bryan McPhail).")
    o.append("// Sono %d valori: ricopiarli a mano significa un refuso che non da'" % tot)
    o.append("// nessun errore e produce un nemico nel posto sbagliato, in un livello solo.")
    o.append("//")
    o.append("// Ogni tabella e' una serie di TERNE di word chiusa da 0xffff; il c-chip la")
    o.append("// riversa in cchip_ram+0x200 sdoppiando ogni word nei suoi due byte.")
    o.append("// ============================================================================")
    o.append("#include <stdint.h>")
    o.append("")
    for name, vals in tabs:
        o.append("static const uint16_t %s[] = {" % name)
        for i in range(0, len(vals), 12):
            o.append("    " + " ".join("0x%04x," % v for v in vals[i:i + 12]))
        o.append("};")
        o.append("")
    o.append("static const uint16_t *const level_data_lookup[10] = {")
    o.append("    " + ", ".join(n for n, _ in tabs))
    o.append("};")
    o.append("")
    return "\n".join(o)


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    verifica = "--verifica" in sys.argv[1:]
    if not args:
        raise SystemExit("Uso: python romconv_opwolf_cchip.py <machine_opwolf.cpp> [--verifica]")

    tabs = estrai(args[0])
    testo = componi(tabs)

    print("OPERATION WOLF -- tabelle dei livelli del c-chip")
    for n, v in tabs:
        print("   %-16s %4d valori, termina con 0x%04x" % (n, len(v), v[-1]))
    print("   totale: %d valori" % sum(len(v) for _, v in tabs))

    if verifica:
        if not _os.path.isfile(OUT):
            print("VERIFICA: %s non c'e' ancora." % OUT)
            return 1
        old = open(OUT, encoding="utf-8").read()
        if old == testo:
            print("VERIFICA: %s e' IDENTICO a quello che produrrebbe la fonte." % OUT)
            return 0
        print("VERIFICA: %s DIVERSO dalla fonte." % OUT)
        return 1

    d = _os.path.dirname(OUT)
    if d and not _os.path.isdir(d):
        _os.makedirs(d)
    open(OUT, "w", encoding="utf-8").write(testo)
    print("scritto %s" % OUT)
    return 0


if __name__ == "__main__":
    sys.exit(main())

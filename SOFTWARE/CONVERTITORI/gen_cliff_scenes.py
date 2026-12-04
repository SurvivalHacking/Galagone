#!/usr/bin/env python3
import os as _os, sys as _sys
def _project_root():
    d = _os.path.dirname(_os.path.abspath(__file__))
    # lo script vive in DUE copie (radice e "ROM CONVERTER PY"): in entrambi i
    # casi si lavora dalla RADICE del progetto ([[feedback_python_converters]]).
    if _os.path.basename(d).upper() == "ROM CONVERTER PY":
        d = _os.path.dirname(d)
    return d
_os.chdir(_project_root())
# ----------------------------------------------------------------------------
# gen_cliff_scenes.py — CLIFF HANGER (Stern 1983): tabella delle scene -> header C.
#
# Ingresso : dirksimple_cliff.lua  (data/games/cliff/game.lua di DirkSimple,
#            https://github.com/icculus/DirkSimple, licenza zlib, Ryan C. Gordon;
#            la tabella viene da https://www.jeffsromhack.com/code/cliffhanger.htm)
# Uscita   : cliff_scenes.h        (const in FLASH: zero byte di RAM)
#
# Dal lua si prende SOLO la tabella `scenes = { ... }` (8 scene, 232 mosse); la
# logica (tick_game, kill_player, tick_death_scene...) e' trascritta a mano in
# cliff_game.cpp. Ogni mossa diventa:
#   start_frame / end_frame          finestra in FOTOGRAMMI del disco (29,97 fps)
#   death_start / death_end          spezzone della morte
#   correct / incorrect              maschere CM_* (UP DOWN LEFT RIGHT HANDS FEET)
#   hint                             la PRIMA mossa giusta (quella che l'aiuto disegna)
#   restart                          sequenza da cui si riparte dopo la morte (1-based)
# L'ordine delle mosse giuste conta solo per l'aiuto: move_was_made() del lua le
# prova in ordine ma il punteggio (5000) e l'esito sono gli stessi per tutte.
#
# Uso: python gen_cliff_scenes.py            (scrive cliff_scenes.h)
#      python gen_cliff_scenes.py --verifica (non scrive: confronta col file esistente)
# ----------------------------------------------------------------------------
import re

LUA = "dirksimple_cliff.lua"
OUT = "cliff_scenes.h"

CM = {"up": 0x01, "down": 0x02, "left": 0x04, "right": 0x08, "hands": 0x10, "feet": 0x20}

# ---------------------------------------------------------------- mini parser lua
TOK = re.compile(r'\s+|--[^\n]*|"(?:[^"\\]|\\.)*"|\'(?:[^\'\\]|\\.)*\'|-?\d+(?:\.\d+)?|[A-Za-z_]\w*|[{}=,]')

def tokens(s):
    pos = 0
    while pos < len(s):
        m = TOK.match(s, pos)
        if not m:
            raise SystemExit("token sconosciuto alla posizione %d: %r" % (pos, s[pos:pos + 20]))
        t = m.group(0)
        pos = m.end()
        if t.strip() == "" or t.startswith("--"):
            continue
        yield t

class Toks:
    def __init__(self, s): self.t, self.i = list(tokens(s)), 0
    def peek(self, k=0): return self.t[self.i + k]
    def take(self):
        v = self.t[self.i]; self.i += 1; return v

def parse_value(tk):
    t = tk.take()
    if t == "{":
        return parse_table(tk)
    if t[0] in "\"'":
        return t[1:-1]
    if re.fullmatch(r"-?\d+", t):
        return int(t)
    if re.fullmatch(r"-?\d+\.\d+", t):
        return float(t)
    if t in ("true", "false"):
        return t == "true"
    if t == "nil":
        return None
    raise SystemExit("valore inatteso: %r" % t)

def parse_table(tk):                        # chiamata DOPO aver consumato la '{'
    arr, rec = [], {}
    while tk.peek() != "}":
        if re.fullmatch(r"[A-Za-z_]\w*", tk.peek()) and tk.peek(1) == "=":
            key = tk.take(); tk.take()      # campo con nome: chiave = valore
            rec[key] = parse_value(tk)
        else:                               # elemento posizionale
            arr.append(parse_value(tk))
        if tk.peek() == ",":
            tk.take()
    tk.take()                               # la '}'
    if rec and arr:
        raise SystemExit("tabella mista non prevista")
    return rec if rec else arr

def load_scenes():
    src = open(LUA, encoding="utf-8").read()
    m = re.search(r"^scenes = \{", src, re.M)
    if not m:
        raise SystemExit("tabella 'scenes = {' non trovata in " + LUA)
    return parse_table(Toks(src[m.end():]))

def mask(lst):
    v = 0
    for x in lst:
        if x not in CM:
            raise SystemExit("mossa sconosciuta: %r" % x)
        v |= CM[x]
    return v

# ---------------------------------------------------------------- uscita C
def render(scenes):
    L = []
    L.append("#pragma once")
    L.append("// ============================================================================")
    L.append("// cliff_scenes.h — CLIFF HANGER: tabella delle scene (GENERATO, non modificare)")
    L.append("//   da gen_cliff_scenes.py <- dirksimple_cliff.lua (DirkSimple, zlib, R.C. Gordon)")
    L.append("//   Fotogrammi del DISCO a 29,97 fps. Tutto const = in flash.")
    L.append("// ============================================================================")
    L.append("#include <stdint.h>")
    L.append("")
    for k in ("up", "down", "left", "right", "hands", "feet"):
        L.append("#define CM_%-6s 0x%02X" % (k.upper(), CM[k]))
    L.append("")
    L.append("typedef struct {")
    L.append("    int32_t start_frame, end_frame;     // finestra della mossa")
    L.append("    int32_t death_start, death_end;     // spezzone della morte")
    L.append("    uint8_t correct, incorrect;         // maschere CM_*")
    L.append("    uint8_t hint;                       // prima mossa giusta (CM_*), 0 = nessuna")
    L.append("    uint8_t restart;                    // sequenza di ripartenza (1-based)")
    L.append("} ch_move_t;")
    L.append("")
    L.append("typedef struct {")
    L.append("    const char *name;")
    L.append("    int32_t     start_frame, end_frame;")
    L.append("    uint16_t    first_move, n_moves;    // in CH_MOVES[]")
    L.append("} ch_scene_t;")
    L.append("")
    moves, sc = [], []
    for s in scenes:
        first = len(moves)
        for mv in s["moves"]:
            cor = mv["correct_moves"]
            moves.append((mv["start_frame"], mv["end_frame"], mv["death_start_frame"],
                          mv["death_end_frame"], mask(cor), mask(mv["incorrect_moves"]),
                          CM[cor[0]] if cor else 0, mv["restart_move"], mv.get("name")))
        sc.append((s["scene_name"], s["start_frame"], s["end_frame"], first, len(s["moves"])))
    L.append("#define CH_N_MOVES  %d" % len(moves))
    L.append("#define CH_N_SCENES %d" % len(sc))
    L.append("")
    L.append("static const ch_move_t CH_MOVES[CH_N_MOVES] = {")
    for i, m in enumerate(moves):
        com = ("  // " + m[8]) if m[8] else ""
        L.append("    { %5d, %5d, %5d, %5d, 0x%02X, 0x%02X, 0x%02X, %2d },%s"
                 % (m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7], com))
    L.append("};")
    L.append("")
    L.append("static const ch_scene_t CH_SCENES[CH_N_SCENES] = {")
    for s in sc:
        L.append('    { "%s", %5d, %5d, %3d, %3d },' % s)
    L.append("};")
    L.append("")
    return "\n".join(L)

def main():
    scenes = load_scenes()
    # controlli di coerenza: ogni ripartenza deve cadere DENTRO la sua scena
    for si, s in enumerate(scenes):
        n = len(s["moves"])
        for mi, mv in enumerate(s["moves"]):
            if not (1 <= mv["restart_move"] <= n):
                raise SystemExit("scena %d mossa %d: restart_move %d fuori da 1..%d"
                                 % (si + 1, mi + 1, mv["restart_move"], n))
    txt = render(scenes)
    nm = sum(len(s["moves"]) for s in scenes)
    if "--verifica" in _sys.argv:
        old = open(OUT, encoding="utf-8").read() if _os.path.exists(OUT) else ""
        print("IDENTICO" if old.replace("\r\n", "\n") == txt else "DIVERSO", OUT)
        return
    with open(OUT, "w", encoding="utf-8", newline="\n") as f:
        f.write(txt)
    print("scritto %s: %d scene, %d mosse" % (OUT, len(scenes), nm))

if __name__ == "__main__":
    main()

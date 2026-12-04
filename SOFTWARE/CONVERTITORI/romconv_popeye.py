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
# romconv_popeye.py - POPEYE (Nintendo TPP2, 1982) per CABINATONE.
#
# ROMS/popeye.zip  ->  DA COPIARE SU SD/popeye/*.bin
#
# A differenza degli ultimi porting (GALAGA, PAC-MAN, COMMANDO, BURNIN' RUBBER)
# qui le ROM vanno **sulla SD**, non in flash: e' la scelta chiesta dall'utente.
# Sono 69 KB in tutto, quindi ci starebbero larghe anche nel binario: se un
# giorno si volesse spostarle, basta far scrivere a questo script degli header
# invece dei .bin -- la decodifica non cambia di una riga.
#
# I FILE PRODOTTI (nella RADICE della SD, cartella popeye/):
#   main.bin    32768   programma Z80, gia' DECIFRATO (vedi decrypt_tpp2_main)
#   video.bin   36864   4 ROM sprite da 8K (1e,1f,1j,1k) + ROM caratteri 5n (4K)
#   prom3a.bin     32   colori dei caratteri
#   prom4a.bin     32   colori dello sfondo
#   prom5a.bin    256   colori sprite, nibble ALTO
#   prom5b.bin    256   colori sprite, nibble BASSO
#
# ⚠️ `tpp2-v.7j` (PROM di temporizzazione, 256 byte) NON viene scritta: il
# porting non la legge mai. Sta nell'header di SPINNERINO solo perche' il
# converter di allora la generava; metterla sulla SD sarebbe un file orfano
# ([[feedback_harness_orfani_segnalano_rollback]]). La verifica qui sotto la
# controlla lo stesso, cosi' se un domani servisse si sa che il dato c'e'.
#
# ⭐ MODO --verifica: NON scrive niente e ricostruisce i SEI header di
# SPINNERINO PLUS (`machines/popeye/popeye_rom_*.h`, `popeye_prom_*.h`)
# confrontandoli **valore per valore** con quelli che girano davvero su quella
# scheda. Un solo confronto prova tre cose insieme: che ROMS/popeye.zip e' il
# set giusto, che la decifratura e' trascritta bene, e che i byte che finiranno
# sulla SD sono ESATTAMENTE quelli gia' visti funzionare.
# ⚠️ Si confrontano i VALORI, non il testo: gli header di SPINNERINO sono a
# CRLF e con un'impaginazione piu' vecchia ([[feedback_python_converters]]).
# ----------------------------------------------------------------------------
import re
import sys
import zlib
import zipfile
from pathlib import Path

ZIP = Path("ROMS/popeye.zip")
OUT = Path("DA COPIARE SU SD/popeye")

# Sorgente di verita' del confronto: il porting che GIRA su SPINNERINO PLUS.
# ⭐ Non una nostra copia: il file di quel progetto, letto dove sta
# ([[feedback_verify_against_source_not_copy]]).
SPIN = Path(__file__).resolve().parent / "SPINNERINO" / "machines" / "popeye"

# CRC32 attesi del set `popeye` (revision D) -- presi da MAME src/mame/nintendo/popeye.cpp.
# Servono a distinguere il parent dai cloni: la zip e' un set UNITO e contiene
# anche popeyeb2/popeyeb3/popeyebl/popeyef/popeyej/popeyejo/popeyeu.
CRC = {
    "tpp2-c.7a": 0x9af7c821, "tpp2-c.7b": 0xc3704958,
    "tpp2-c.7c": 0x5882ebf9, "tpp2-c.7e": 0xef8649ca,
    "tpp2-v.1e": 0x0f2cd853, "tpp2-v.1f": 0x888f3474,
    "tpp2-v.1j": 0x7e864668, "tpp2-v.1k": 0x49e1d170,
    "tpp2-v.5n": 0xcca61ddd,
    "tpp2-c.3a": 0xe950bea1, "tpp2-c.4a": 0x375e1602,
    "tpp2-c.5a": 0xc576afba, "tpp2-c.5b": 0xc5826883,
    "tpp2-v.7j": 0xa4655e2e,
}


def bitswap(v, order):
    r = 0
    for b in order:
        r = (r << 1) | ((v >> b) & 1)
    return r


def decrypt_tpp2_main(raw):
    """MAME tpp2_state::decrypt_rom -- rimescolo dell'INDIRIZZO (piu' XOR 0x3F)
    e rimescolo del DATO. Trascritta dal converter di SPINNERINO PLUS, che a
    sua volta la prende dal driver: le due liste NON si indovinano, e un solo
    bit fuori posto da' un programma che non parte."""
    out = bytearray(len(raw))
    for i in range(len(raw)):
        src = bitswap(i, [15, 14, 13, 12, 11, 10, 8, 7, 6, 3, 9, 5, 4, 2, 1, 0]) ^ 0x3F
        out[i] = bitswap(raw[src], [3, 4, 2, 5, 1, 6, 0, 7])
    return bytes(out)


def leggi(z, nomi):
    """Concatena i file della zip nell'ordine dato, controllando ogni CRC32."""
    dati = b""
    for fn in nomi:
        d = z.read(fn)
        c = zlib.crc32(d) & 0xFFFFFFFF
        atteso = CRC.get(fn)
        if atteso is not None and c != atteso:
            raise SystemExit("ERRORE: %s ha crc32 %08x, atteso %08x" % (fn, c, atteso))
        dati += d
    return dati


def costruisci():
    """Ritorna {nome_regione: bytes}. E' l'UNICO punto in cui si decide cosa
    contiene ogni regione: lo usano sia la scrittura sulla SD sia --verifica,
    cosi' non possono divergere."""
    if not ZIP.is_file():
        raise SystemExit("ERRORE: manca %s" % ZIP)
    with zipfile.ZipFile(ZIP) as z:
        r = {}
        r["main"] = decrypt_tpp2_main(
            leggi(z, ["tpp2-c.7a", "tpp2-c.7b", "tpp2-c.7c", "tpp2-c.7e"]))
        # ⭐ L'ORDINE non e' libero: popeye.cpp legge gli sprite a 0x0000,
        # 0x2000, 0x4000, 0x6000 (i due piani, meta' destra e sinistra) e i
        # caratteri a 0x8800. Il "+0x800" dei caratteri e' perche' la prima
        # meta' della 5n e' vuota in questo dump.
        r["video"] = leggi(z, ["tpp2-v.1e", "tpp2-v.1f",
                               "tpp2-v.1j", "tpp2-v.1k", "tpp2-v.5n"])
        r["prom3a"] = leggi(z, ["tpp2-c.3a"])
        r["prom4a"] = leggi(z, ["tpp2-c.4a"])
        r["prom5a"] = leggi(z, ["tpp2-c.5a"])
        r["prom5b"] = leggi(z, ["tpp2-c.5b"])
        r["prom7j"] = leggi(z, ["tpp2-v.7j"])   # non va sulla SD: solo verifica
    return r


ATTESE = {"main": 32768, "video": 36864, "prom3a": 32, "prom4a": 32,
          "prom5a": 256, "prom5b": 256, "prom7j": 256}

# regione -> header di SPINNERINO PLUS con cui confrontarla
HEADER = {
    "main":   ("popeye_rom_main.h",  "popeye_rom_main"),
    "video":  ("popeye_rom_video.h", "popeye_rom_video"),
    "prom3a": ("popeye_prom_3a.h",   "popeye_prom_3a"),
    "prom4a": ("popeye_prom_4a.h",   "popeye_prom_4a"),
    "prom5a": ("popeye_prom_5a.h",   "popeye_prom_5a"),
    "prom5b": ("popeye_prom_5b.h",   "popeye_prom_5b"),
    "prom7j": ("popeye_prom_7j.h",   "popeye_prom_7j"),
}


def valori_header(path):
    """Estrae i BYTE dall'array C di un header, senza guardare l'impaginazione."""
    testo = path.read_text(encoding="utf-8", errors="replace")
    m = re.search(r"\{(.*?)\}", testo, re.DOTALL)
    if not m:
        raise SystemExit("ERRORE: nessun array in %s" % path)
    return bytes(int(t, 16) if t.lower().startswith("0x") else int(t)
                 for t in re.findall(r"0x[0-9A-Fa-f]+|\d+", m.group(1)))


def verifica(reg):
    print("=== VERIFICA contro il porting che gira su SPINNERINO PLUS ===")
    print("    %s" % SPIN)
    if not SPIN.is_dir():
        raise SystemExit("ERRORE: cartella non trovata (progetto spostato?)")
    ok = 0
    for nome in ("main", "video", "prom3a", "prom4a", "prom5a", "prom5b", "prom7j"):
        fn, _sym = HEADER[nome]
        p = SPIN / fn
        mio = reg[nome]
        if not p.is_file():
            print("  %-8s ASSENTE  %s" % (nome, fn))
            continue
        suo = valori_header(p)
        if mio == suo:
            print("  %-8s IDENTICO  %6d byte  (%s)" % (nome, len(mio), fn))
            ok += 1
        else:
            n = min(len(mio), len(suo))
            primo = next((i for i in range(n) if mio[i] != suo[i]), n)
            print("  %-8s DIVERSO   mio %d byte, suo %d byte, 1a differenza a 0x%X"
                  % (nome, len(mio), len(suo), primo))
    print("\n  %d header su %d identici" % (ok, len(HEADER)))
    return ok == len(HEADER)


def scrivi(reg):
    OUT.mkdir(parents=True, exist_ok=True)
    print("=== POPEYE -> %s/ ===" % OUT)
    for nome in ("main", "video", "prom3a", "prom4a", "prom5a", "prom5b"):
        d = reg[nome]
        if len(d) != ATTESE[nome]:
            raise SystemExit("ERRORE: %s e' %d byte, attesi %d"
                             % (nome, len(d), ATTESE[nome]))
        p = OUT / (nome + ".bin")
        p.write_bytes(d)
        print("  %-12s %6d byte" % (p.name, len(d)))
    print("\nFatto. Copiare la cartella 'popeye' nella RADICE della SD.")


if __name__ == "__main__":
    regioni = costruisci()
    for k, n in ATTESE.items():
        if len(regioni[k]) != n:
            raise SystemExit("ERRORE: regione %s = %d byte, attesi %d"
                             % (k, len(regioni[k]), n))
    if "--verifica" in sys.argv:
        sys.exit(0 if verifica(regioni) else 1)
    scrivi(regioni)

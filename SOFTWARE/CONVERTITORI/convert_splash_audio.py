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
# convert_splash_audio.py — la musica della schermata di benvenuto.
#
# `chooser.cpp:splash_cold_boot()` disegna /sdcard/splash.scr e poi riversa
# QUESTO pcm sull'I2S: lo splash resta a schermo **finche' la musica non e'
# finita**, perche' la durata non e' una costante ma il numero di campioni.
#
# Uscita: splash_audio.h in RADICE (PCM signed 16-bit MONO @ 32000 Hz).
# ⭐ Il meccanismo e' quello gia' collaudato su SPINNERINO PLUS
#   (`splash_audio.h` + `Audio::melody_render_buffer`): stesso formato, stesso
#   sample rate, stessa normalizzazione ([[feedback_porta_non_riprogettare]]).
#
# ⚠️ 32000 Hz NON e' una scelta: e' `PCE_SAMPLERATE` di board_config.h, cioe' il
#   clock con cui l'ES8311 e' tarato. Un numero diverso qui fa suonare la musica
#   piu' acuta o piu' grave ([[feedback_adattare_il_ritmo_non_le_costanti]]).
#
# ⚠️ Va in FLASH, non sulla SD: dopo aver flashato la scheda riparte come
#   accensione vera, quindi lo splash e' la PRIMA cosa che l'utente incontra
#   **subito dopo un flash** — un file da copiare a mano li' si leggerebbe come
#   «il lavoro non e' arrivato» ([[feedback_asset_dove_lo_incontra_l_utente]]).
#   Costa ~415 KB di `.rodata`, che il linker mappa da flash: le variabili
#   globali (RAM) NON cambiano di un byte.
#
# Dipendenze: miniaudio (decodifica + ricampionamento, niente ffmpeg), numpy.
#     python -m pip install miniaudio numpy
#
# USO:  python convert_splash_audio.py [audio] [taglia_inizio_s] [taglia_fine_s]
#       python convert_splash_audio.py --verifica
#         non scrive niente: ridecodifica il sorgente e lo confronta col .h che
#         sta nel progetto, valore per valore ([[feedback_python_converters]]).
# ----------------------------------------------------------------------------
import re
import numpy as np
import miniaudio

SRC_DEFAULT = "ROMS/music splash.mp3"
OUT         = "splash_audio.h"

RATE = 32000     # = PCE_SAMPLERATE (board_config.h): il clock dell'I2S/ES8311
PEAK = 0.88      # normalizzazione di picco, con un po' di margine


def decodifica(src, t0, t1):
    # decode_file non regge i percorsi non-ASCII su Windows (fopen): leggo i
    # byte e decodifico in memoria, cosi' il nome del file non c'entra nulla.
    with open(src, "rb") as fh:
        dati = fh.read()
    dec = miniaudio.decode(dati,
                           output_format=miniaudio.SampleFormat.SIGNED16,
                           nchannels=1, sample_rate=RATE)
    pcm = np.frombuffer(memoryview(dec.samples), dtype=np.int16).astype(np.float32)
    print("  decodificato: %d campioni = %.2f s mono @ %d Hz"
          % (len(pcm), len(pcm) / RATE, RATE))

    a = int(max(0.0, t0) * RATE)
    b = int(t1 * RATE) if t1 is not None else len(pcm)
    b = min(b, len(pcm))
    if a > 0 or b < len(pcm):
        pcm = pcm[a:b]
        print("  taglio -> %.2f s" % (len(pcm) / RATE))

    picco = float(np.max(np.abs(pcm))) if len(pcm) else 0.0
    if picco > 1.0:
        pcm = pcm * (PEAK * 32767.0 / picco)
    return np.clip(np.round(pcm), -32768, 32767).astype(np.int16)


def rileggi_header(path):
    """Rilegge splash_audio.h come lo leggera' il compilatore: LEN dichiarata +
    i valori dentro le graffe. Serve alla --verifica."""
    with open(path, "r", encoding="utf-8") as f:
        testo = f.read()
    m = re.search(r"#define\s+SPLASH_AUDIO_LEN\s+(\d+)", testo)
    if not m:
        _sys.exit("!! %s: manca SPLASH_AUDIO_LEN" % path)
    dichiarata = int(m.group(1))
    corpo = testo.split("= {", 1)[1].rsplit("}", 1)[0]
    valori = np.array([int(v) for v in corpo.replace("\n", "").split(",") if v.strip()],
                      dtype=np.int16)
    return dichiarata, valori


def scrivi_header(pcm, sorgente):
    n = len(pcm)
    with open(OUT, "w", encoding="utf-8") as f:
        f.write("// Generato da convert_splash_audio.py - NON modificare a mano\n")
        f.write("// Sorgente: %s\n" % _os.path.basename(sorgente))
        f.write("// Formato: PCM signed 16-bit MONO @ %d Hz (I2S / ES8311)\n" % RATE)
        f.write("// Durata: %.2f s -- e' questa che decide quanto dura lo splash.\n" % (n / RATE))
        f.write("#ifndef _SPLASH_AUDIO_H_\n#define _SPLASH_AUDIO_H_\n\n")
        f.write("#include <stdint.h>\n\n")
        f.write("#define SPLASH_AUDIO_RATE %d\n" % RATE)
        f.write("#define SPLASH_AUDIO_LEN  %d\n\n" % n)
        f.write("const int16_t splash_audio[%d] = {\n" % n)
        riga = []
        for s in pcm:
            riga.append(str(int(s)))
            if len(riga) == 16:
                f.write("  " + ",".join(riga) + ",\n")
                riga = []
        if riga:
            f.write("  " + ",".join(riga) + ",\n")
        f.write("};\n\n#endif // _SPLASH_AUDIO_H_\n")


def main():
    argomenti = [a for a in _sys.argv[1:] if a != "--verifica"]
    verifica  = "--verifica" in _sys.argv

    src = argomenti[0] if len(argomenti) > 0 else SRC_DEFAULT
    t0  = float(argomenti[1]) if len(argomenti) > 1 else 0.0
    t1  = float(argomenti[2]) if len(argomenti) > 2 else None

    if not _os.path.isfile(src):
        _sys.exit("manca l'audio: %s" % src)

    print("[convert_splash_audio] %s" % src)
    pcm = decodifica(src, t0, t1)
    n = len(pcm)

    if verifica:
        if not _os.path.isfile(OUT):
            _sys.exit("!! non c'e' %s da verificare" % OUT)
        dichiarata, dentro = rileggi_header(OUT)
        print("  %s: LEN dichiarata %d, valori trovati %d" % (OUT, dichiarata, len(dentro)))
        # ⛔ La LUNGHEZZA dichiarata e il NUMERO di valori sono la stessa cosa
        # detta in due posti: se il secondo e' minore, il C++ azzera in silenzio
        # la coda e nessun compilatore protesta ([[feedback_costante_del_primo_caso]]).
        if dichiarata != len(dentro):
            _sys.exit("!! LEN dichiarata %d ma i valori sono %d" % (dichiarata, len(dentro)))
        if len(dentro) != n:
            _sys.exit("!! l'header ha %d campioni, il sorgente ne da' %d" % (len(dentro), n))
        diversi = int(np.count_nonzero(dentro != pcm))
        print("  confronto valore per valore: %d diversi su %d" % (diversi, n))
        print("OK" if diversi == 0 else "!! NON combacia")
        _sys.exit(0 if diversi == 0 else 1)

    scrivi_header(pcm, src)
    print("  scritto %s: %d campioni, %.2f s, %.0f KB di flash (.rodata)"
          % (OUT, n, n / RATE, n * 2 / 1024.0))
    print("  lo splash durera' %.2f s ([[cabinatone_splash]])" % (n / RATE))
    print("Fatto.")


if __name__ == "__main__":
    main()

# ============================================================================
# romconv_dl_sfx.py — i tre suoni di DRAGON'S LAIR (mossa giusta, mossa
# sbagliata, gettone) per il GALAGONE: dl_sfx.h.
#
# Ingresso: VIDEO\dl_ntsc.zip (il pacchetto Daphne), cartella sound\:
#           dl_accept.wav, dl_buzz.wav, dl_credit.wav
# Uscita  : dl_sfx.h  (PCM s16 mono a 32 kHz, in flash)
#
# ⭐ Gira DOPO romconv_dl_header.py (ordine alfabetico) e ne riscrive dl_sfx.h:
# quello ricampiona in Python e da' valori un po' diversi da quelli del
# GALAGONE; ricampionando con ffmpeg (`-ac 1 -ar 32000`), come e' stato fatto
# la prima volta, i 12.017 campioni escono IDENTICI a quelli che girano sul
# cabinato (verificato valore per valore, 18/10/2026).
# Serve ffmpeg, che e' lo stesso dei laserdisc.
# ============================================================================
import os, struct, subprocess, sys, tempfile, zipfile

QUI = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, QUI)
import _ffmpeg

SUONI = (("SFX_ACCEPT", "dl_accept.wav"), ("SFX_BUZZ", "dl_buzz.wav"),
         ("SFX_CREDIT", "dl_credit.wav"))


def main():
    zp = os.path.join("VIDEO", "dl_ntsc.zip")
    if not os.path.isfile(zp):
        print("manca dl_ntsc.zip (il pacchetto Daphne di Dragon's Lair, in VIDEO)")
        return 1
    ff = _ffmpeg.ffmpeg()
    righe = ["#pragma once",
             "// Campioni sonori ORIGINALI Dragon's Lair (dl_ntsc.zip/sound/*.wav) a 32kHz mono s16.",
             "#include <stdint.h>", ""]
    with zipfile.ZipFile(zp) as z, tempfile.TemporaryDirectory() as tmp:
        nomi = {os.path.basename(n).lower(): n for n in z.namelist()}
        for simbolo, wav in SUONI:
            if wav not in nomi:
                print("ERRORE: in dl_ntsc.zip manca sound/%s" % wav)
                return 1
            src = os.path.join(tmp, wav)
            with open(src, "wb") as f:
                f.write(z.read(nomi[wav]))
            raw = os.path.join(tmp, wav + ".raw")
            subprocess.run([ff, "-hide_banner", "-loglevel", "error", "-y", "-i", src,
                            "-ac", "1", "-ar", "32000", "-f", "s16le", raw], check=True)
            d = open(raw, "rb").read()
            v = struct.unpack("<%dh" % (len(d) // 2), d)
            righe.append("static const int16_t %s[%d] = {" % (simbolo, len(v)))
            for i in range(0, len(v), 16):
                righe.append("  " + ",".join(str(x) for x in v[i:i + 16]) + ",")
            righe.append("};")
            righe.append("static const int %s_LEN = %d;" % (simbolo, len(v)))
            righe.append("")
            print("  %-10s %6d campioni" % (simbolo, len(v)))
    with open("dl_sfx.h", "w", encoding="ascii", newline="\n") as f:
        f.write("\n".join(righe) + "\n")
    print("  dl_sfx.h scritto")
    return 0


sys.exit(main())

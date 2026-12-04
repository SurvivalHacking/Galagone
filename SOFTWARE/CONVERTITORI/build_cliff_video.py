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
# build_cliff_video.py — CLIFF HANGER: disco Daphne -> pezzi per il player del P4.
#
# Ingresso : la cartella "cliff.daphne" del pacchetto Daphne (zip "Cliff Hanger"):
#              CH_640x480_30i.m2v   restauro 2009 (D. Hirschler) dai Blu-ray,
#                                   allineato fotogramma per fotogramma al disco
#              cliff.ogg            audio (uno solo per tutte le versioni)
#            Il framefile del pacchetto dice «6 cliff.m2v»: il fotogramma 0 del
#            file e' il fotogramma 6 del DISCO. Il motore (cliff_game.cpp) ragiona
#            in fotogrammi del disco e chiede al player il tempo del FILE in ms:
#                ms = (fotogramma_disco - 6) / 29,97 * 1000   (seek_laserdisc_to del lua)
# Uscita   : DA COPIARE SU SD/cliff/cNNN.mjpg / cNNN.idx / cNNN.pcm
#            un pezzo ogni CHUNK_S = 20 s di FILE:
#              .mjpg  MJPEG 800x600, 25 fps, q6 -> 500 fotogrammi per pezzo
#              .idx   uint32 nframes + nframes x (uint32 off, uint32 len) LE
#              .pcm   s16le stereo 32 kHz (mono duplicato) -> 640.000 campioni
#            Il player trova il pezzo con ms / 20000 e il fotogramma locale con
#            (ms % 20000) * 25 / 1000: nessun indice globale da tenere in RAM.
#            File piccoli = fseek corti (la lezione di Dragon's Lair: un file
#            unico da 1 GB rallentava il gioco).
#
# Video: il disco e' un film a 24 fps portato a 30i (pulldown). `fieldmatch +
# decimate` ricompone i fotogrammi originali (senza: righe da interlacciato),
# `yadif` solo sui pochi che restano mescolati. Il `setpts` IN TESTA fissa il
# fotogramma n del file all'istante n/29,97: l'm2v grezzo non ha tempi propri.
#
# Uso: python build_cliff_video.py "<cartella cliff.daphne>" [--ffmpeg <ffmpeg.exe>]
#                                   [--uscita <cartella>]
#      senza argomenti cerca ../../LASERDISC_PACKS/cliff.daphne (accanto ai progetti)
#      --uscita: dove scrivere i pezzi (di norma DA COPIARE SU SD/cliff; il
#      regista dei laserdisc del pacchetto per l'amico la passa lui)
# ----------------------------------------------------------------------------
import glob, shutil, struct, subprocess

CHUNK_S   = 20
FPS_OUT   = 25
AUD_RATE  = 32000
FR_CHUNK  = CHUNK_S * FPS_OUT                 # 500
PCM_CHUNK = CHUNK_S * AUD_RATE * 4            # byte (stereo s16)
OUT_DIR   = _os.path.join("DA COPIARE SU SD", "cliff")

def trova_ffmpeg():
    if "--ffmpeg" in _sys.argv:
        return _sys.argv[_sys.argv.index("--ffmpeg") + 1]
    w = shutil.which("ffmpeg")
    if w:
        return w
    for p in glob.glob(_os.path.join("..", "..", "LASERDISC_PACKS", "ffmpeg", "*", "bin", "ffmpeg*")):
        if _os.path.basename(p).lower() in ("ffmpeg", "ffmpeg.exe"):
            return p
    raise SystemExit("ffmpeg non trovato: passalo con --ffmpeg <percorso>")

def trova_pack():
    args = [a for a in _sys.argv[1:] if not a.startswith("--")]
    for opz in ("--ffmpeg", "--uscita"):
        if opz in _sys.argv:
            args = [a for a in args if a != _sys.argv[_sys.argv.index(opz) + 1]]
    pack = args[0] if args else _os.path.join("..", "..", "LASERDISC_PACKS", "cliff.daphne")
    m2v = _os.path.join(pack, "CH_640x480_30i.m2v")
    ogg = _os.path.join(pack, "cliff.ogg")
    for f in (m2v, ogg):
        if not _os.path.exists(f):
            raise SystemExit("manca %s (estrarlo dallo zip 'Cliff Hanger')" % f)
    return m2v, ogg

def scrivi_pezzo(k, frames):
    base = _os.path.join(OUT_DIR, "c%03d" % k)
    off, idx = 0, []
    with open(base + ".mjpg", "wb") as f:
        for j in frames:
            f.write(j); idx.append((off, len(j))); off += len(j)
    with open(base + ".idx", "wb") as f:
        f.write(struct.pack("<I", len(idx)))
        for o, l in idx:
            f.write(struct.pack("<II", o, l))

def video(ff, m2v):
    vf = ("setpts=N*1001/30000/TB,fieldmatch=order=tff,yadif=deint=interlaced,decimate,"
          "scale=800:600:flags=lanczos,fps=%d" % FPS_OUT)
    p = subprocess.Popen([ff, "-hide_banner", "-loglevel", "error", "-i", m2v, "-vf", vf,
                          "-c:v", "mjpeg", "-q:v", "6", "-f", "mjpeg", "pipe:1"],
                         stdout=subprocess.PIPE)
    buf, frames, k, tot = b"", [], 0, 0
    while True:
        data = p.stdout.read(1 << 20)
        if data:
            buf += data
        while True:                                   # un JPEG = da FFD8 a FFD9
            s = buf.find(b"\xff\xd8")
            if s < 0:
                buf = b""; break
            e = buf.find(b"\xff\xd9", s + 2)
            if e < 0:
                buf = buf[s:]; break
            frames.append(buf[s:e + 2]); buf = buf[e + 2:]; tot += 1
            if len(frames) == FR_CHUNK:
                scrivi_pezzo(k, frames); k += 1; frames = []
                print("  video pezzo %d (%d s)" % (k, k * CHUNK_S), flush=True)
        if not data:
            break
    if p.wait() != 0:
        raise SystemExit("ffmpeg video in errore")
    if frames:
        scrivi_pezzo(k, frames); k += 1
    return k, tot

def audio(ff, ogg, nchunk):
    p = subprocess.Popen([ff, "-hide_banner", "-loglevel", "error", "-i", ogg, "-vn",
                          "-af", "pan=stereo|FL=0.5*FL+0.5*FR|FR=0.5*FL+0.5*FR",
                          "-ar", str(AUD_RATE), "-f", "s16le", "pipe:1"], stdout=subprocess.PIPE)
    k, tot = 0, 0
    while True:
        blk = p.stdout.read(PCM_CHUNK)
        if not blk:
            break
        while len(blk) < PCM_CHUNK:                    # una read di pipe puo' tornare corta
            more = p.stdout.read(PCM_CHUNK - len(blk))
            if not more:
                break
            blk += more
        with open(_os.path.join(OUT_DIR, "c%03d.pcm" % k), "wb") as f:
            f.write(blk)
        k += 1; tot += len(blk)
    if p.wait() != 0:
        raise SystemExit("ffmpeg audio in errore")
    for j in range(k, nchunk):                         # video piu' lungo dell'audio: pezzi muti
        open(_os.path.join(OUT_DIR, "c%03d.pcm" % j), "wb").close()
    return k, tot

def main():
    global OUT_DIR
    if "--uscita" in _sys.argv:
        OUT_DIR = _sys.argv[_sys.argv.index("--uscita") + 1]
    ff = trova_ffmpeg()
    m2v, ogg = trova_pack()
    _os.makedirs(OUT_DIR, exist_ok=True)
    for old in glob.glob(_os.path.join(OUT_DIR, "c[0-9][0-9][0-9].*")):
        _os.remove(old)
    print("video: %s" % m2v, flush=True)
    nv, nfr = video(ff, m2v)
    print("audio: %s" % ogg, flush=True)
    na, nb = audio(ff, ogg, nv)
    print("FATTO: %d pezzi video (%d fotogrammi = %.1f s), %d pezzi audio (%.1f s) in %s"
          % (nv, nfr, nfr / FPS_OUT, na, nb / 4.0 / AUD_RATE, OUT_DIR))

if __name__ == "__main__":
    main()

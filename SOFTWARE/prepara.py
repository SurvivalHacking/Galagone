# ============================================================================
# prepara.py — rigenera tutto il progetto a partire dalle TUE ROM e dai TUOI
# pacchetti Daphne. Si lancia da qui:
#
#     python prepara.py              tutto
#     python prepara.py galaga       solo i convertitori che parlano di galaga
#     python prepara.py --elenco     dice solo cosa manca, senza fare niente
#
# Cosa fa, in ordine:
#   1. controlla Python e Pillow;
#   2. fa girare i convertitori delle ROM (romconv_*, *_rom_convert, bin2h_*);
#   3. poi quelli dei loghi (convert_*);
#   4. poi quelli dei video Daphne (build_*), se in VIDEO\ c'e' qualcosa;
#   5. per ogni header che nessun convertitore ha prodotto, mette il
#      SEGNAPOSTO: il progetto COMPILA lo stesso e quel gioco non parte.
#
# Niente caratteri strani nelle stampe: su Windows la console e' cp1252 e un
# carattere fuori tavolozza fa morire lo script a meta' lavoro.
# ============================================================================
import os, subprocess, sys, shutil, time, textwrap

# ⛔ Alcuni convertitori stampano caratteri fuori dalla tavolozza della console
# di Windows (cp1252): senza questa riga muoiono ALLA FINE, dopo aver scritto
# tutto, con UnicodeEncodeError (romconv_supxevs.py). I figli ereditano
# l'ambiente: cosi' il carattere esce come \uXXXX invece di fermare il lavoro.
os.environ.setdefault("PYTHONIOENCODING", ":backslashreplace")

QUI    = os.path.dirname(os.path.abspath(__file__))
CONV   = os.path.join(QUI, "CONVERTITORI")
SEGNA  = os.path.join(CONV, "SEGNAPOSTO")
PROG   = os.path.join(QUI, "GALAGONE")
ROMS   = os.path.join(QUI, "ROMS")
VIDEO  = os.path.join(QUI, "VIDEO")
LANCIA = os.path.join(CONV, "_lancia.py")
# ⭐ GALAGONE: la cartella di lavoro della CATENA A DUE PASSI (gli header del
# porting SPINNERINO da cui sono nati sei giochi). Conta come «prodotto».
INTERMEDI = os.path.join(CONV, "SPINNERINO")
# ⭐ Il primo passo della catena gira SENZA lo shim del GALAGONE: ogni
# convertitore SPINNERINO che lancia ha il SUO (`_spinnerino\_lancia.py`), e due
# shim uno dentro l'altro dirotterebbero i percorsi due volte.
SENZA_SHIM = {"romconv_00_catena_spinnerino.py"}

SENZA_NUMPY = False      # lo mette controlla_ambiente(); riletto nel RIEPILOGO

TEMPO_MAX = 900          # secondi per convertitore
# ⛔ I laserdisc non stanno in 15 minuti: sono ~5 ore di video da decodificare
# e ricodificare DUE volte. Col tempo massimo degli altri venivano ammazzati a
# meta' strada e il referto diceva «tempo scaduto», che sembra un guasto.
TEMPO_MAX_VIDEO = 24 * 3600

# Qualche convertitore non legge la ZIP: vuole i file di ROM SCIOLTI in una
# cartella, e il suo percorso dalla riga di comando. Non si riscrive il
# convertitore: gli si prepara la cartella scompattando la zip.
#   nome script -> (zip da scompattare, cartella di uscita)
VOGLIONO_CARTELLA = {}
# romconv_neogeo.py fa UN gioco per volta: prepara lo lancia una volta per
# ognuno (vedi il ramo dedicato piu' sotto). romconv_gyruss.py legge gli header
# fatti dal primo passo della catena.
ARGOMENTI = {
    "romconv_neogeo.py": ["mslug", "mslug2", "mslug3", "mslug3b6", "mslug4",
                          "mslug5", "mslugx", "aof2", "blazstar", "pbobblen",
                          "sonicwi2", "viewpoin"],
    "romconv_gyruss.py": [os.path.join(INTERMEDI, "machines", "gyruss")],
}

# ⚠️ I convertitori di galagino (`*_rom_convert.py`) NON aprono la zip: si
# aspettano i file di ROM SCIOLTI in una cartella. Senza, escono in silenzio
# senza scrivere niente — sembrano rotti e invece non trovano gli ingressi.
# Qui si scompatta la zip in ROMS\_estratte\, dove _ambiente.py la ritrova
# cercando per nome.
VOGLIONO_SCIOLTE = {
    "timeplt_rom_convert.py":    "timeplt",
}

# Convertitori che la zip non la aprono LORO, e quindi senza di lei non dicono
# «manca x.zip» ma inciampano piu' avanti (i sei della catena a due passi
# leggono gli header intermedi, che senza zip non ci sono). Si guarda PRIMA:
# se manca il file (in ROMS\ o in VIDEO\), e' «zip mancante», non un errore.
VOGLIONO_IL_FILE = {
    "romconv_dkong.py":          ["dkong.zip"],
    "romconv_dkongjr.py":        ["dkongjrj.zip"],
    "romconv_dkong3.py":         ["dkong3.zip"],
    "romconv_boblbobl.py":       ["boblbobl.zip"],
    "romconv_gyruss.py":         ["gyruss.zip"],
    "romconv_xevious_h2bin.py":  ["xevious.zip", "xevios.zip"],
    "romconv_dl2rom.py":         ["dl2_319.bin"],
}

# ⛔⛔⛔ Convertitori di UN ALTRO PROGETTO, finiti qui dentro. Il nome dice
# `romconv_`, quindi sarebbero «ROM da lanciare sempre» — ma scrivono i valori
# della LORO scheda sopra header che questo pacchetto porta GIUSTI. Non e' un
# guasto che si vede: compila lo stesso e si scopre a schermo.
#   nome script -> perche' non deve girare qui
# ⚠️ Il testo viene STAMPATO: solo ASCII, o su Windows il print muore con
# UnicodeEncodeError (cp1252) e sembra un guasto di prepara.
FUORI_POSTO = {
    "romconv_xevious.py":
        "fa i file di Xevious nel formato VECCHIO (sprites.bin da 41 KB piu' "
        "sprmask.bin). Il firmware di oggi vuole quello nato dal porting "
        "SPINNERINO (sprites.bin da 162 KB, 4 varianti di flip) e ne "
        "controlla il CRC: lo fa romconv_xevious_h2bin.py.",
    "romconv_opwolf_cchip.py":
        "vuole il sorgente di MAME (machine/opwolf.cpp). I dati del C-chip "
        "vengono da li', non dalle ROM, e viaggiano gia' pronti in "
        "opwolf_cchip_data.h.",
    "romconv_rbisland_cchip.py":
        "vuole il sorgente di MAME 0.180 (machine/rbisland.cpp). I dati del "
        "C-chip vengono da li', non dalle ROM, e viaggiano gia' pronti in "
        "rbisland_cchip_data.h.",
    "pce_to_header.py":
        "e' un attrezzo: mette un gioco PC Engine dentro il firmware. I giochi "
        "PC Engine vanno su SD: mettili in ROMS\\PC ENGINE\\.",
}


def scompatta_per(nome):
    import zipfile
    gioco = VOGLIONO_SCIOLTE[nome]
    for cand in (gioco + ".zip", nome.split("_")[0] + ".zip"):
        z = os.path.join(ROMS, cand)
        if os.path.isfile(z):
            d = os.path.join(ROMS, "_estratte", gioco)
            os.makedirs(d, exist_ok=True)
            with zipfile.ZipFile(z) as a:
                a.extractall(d)
            return True
    return False


def prepara_cartella_rom(nome):
    """Scompatta la zip di quel gioco e restituisce gli argomenti da passare
    allo script. None se la zip non c'e'.
    ⚠️ Si scompatta DENTRO il pacchetto, non in una cartella temporanea di
    sistema: i file di ROM hanno estensioni che _ambiente.py dirotta, e da
    fuori venivano portati altrove - galaxian diceva «1h.bin non trovato»
    con il file appena estratto sotto il naso."""
    import zipfile
    zip_nome, uscita = VOGLIONO_CARTELLA[nome]
    percorso_zip = os.path.join(ROMS, zip_nome)
    if not os.path.isfile(percorso_zip):
        return None
    d = os.path.join(ROMS, "_estratte", os.path.splitext(zip_nome)[0])
    os.makedirs(d, exist_ok=True)
    with zipfile.ZipFile(percorso_zip) as z:
        z.extractall(d)
    return [d, os.path.join(PROG, uscita)]


def titolo(t):
    print("")
    print("=" * 70)
    print(t)
    print("=" * 70)


# ⚠️ Non tutti i .py qui dentro sono convertitori da lanciare in fila:
#   ROM      i convertitori veri: dalla zip MAME all'header.  SEMPRE.
#   LOGHI    rifanno i loghi dalle immagini ORIGINALI, che NON sono nel
#            pacchetto: i loro header ci sono gia' pronti, quindi si saltano.
#            Si lanciano solo con --loghi, e solo se hai tu le immagini.
#   VIDEO    i pacchetti Daphne: solo se in VIDEO\ c'e' qualcosa.
#   ATTREZZI banchi di prova e utilita' che vogliono argomenti a mano.
#            Lanciarli in fila produce solo errori che sembrano guasti.
def famiglia(nome):
    n = nome.lower()
    # ⛔ Prima di ogni altra cosa: quelli di un altro progetto non girano qui.
    # Va messo in TESTA, o il prefisso `romconv_` li fa passare per ROM.
    if nome in FUORI_POSTO:
        return "ATTREZZI"
    if n.startswith(("romconv_", "bin2h_")) or n.endswith(
            ("_rom_convert.py", "_h2bin.py")):
        return "ROM"
    # ⛔ Dei `build_*` ne parte UNO SOLO: `build_laserdisc.py`, che e' il regista
    # e chiama gli altri nell'ordine giusto e con i percorsi giusti. Gli altri
    # sono i suoi due passi: lanciati in fila da soli fallivano tutti e quattro,
    # perche' il passo 2 cerca i file 800x600 che il passo 1 non ha ancora fatto.
    if n == "build_laserdisc.py":
        return "VIDEO"
    if n.startswith("build_"):
        return "ATTREZZI"
    if n.startswith("mk_") or n.startswith("export_"):
        return "ATTREZZI"
    # ⚠️ Non tutti i `convert_*` sono loghi: `convert_xevious_boom.py` e
    # `convert_si_samples.py` producono CAMPIONI audio, e venivano saltati
    # insieme ai loghi lasciando due giochi col segnaposto. Si guarda cosa
    # dice il nome, non solo il prefisso.
    # ⚠️ Quasi tutti i `convert_*` fanno GRAFICA (loghi, copertine, schermate)
    # e si saltano. Le due eccezioni fanno CAMPIONI AUDIO e vanno lanciate:
    # si elencano per nome, perche' dedurlo dal nome ha gia' sbagliato due
    # volte in due direzioni opposte.
    if n.startswith("convert_") or "__convert_" in n:
        if n in ("convert_xevious_boom.py",):
            return "ROM"
        return "LOGHI"
    # GALAGONE: `make_*` fanno la grafica dei menu (tessere, sfondi, splash)
    if n.startswith("make_"):
        return "LOGHI"
    return "ATTREZZI"


ORDINE = {"ROM": 0, "LOGHI": 1, "VIDEO": 2, "ATTREZZI": 3}


def elenca_convertitori(filtro, con_loghi, con_video):
    fuori, saltati = [], {"LOGHI": 0, "VIDEO": 0, "ATTREZZI": 0}
    for nome in sorted(os.listdir(CONV)):
        if not nome.endswith(".py") or nome.startswith("_"):
            continue
        # ⭐ chi chiede uno dei sei giochi della catena a due passi si porta
        # dietro anche il PRIMO passo, o il secondo non trova i suoi header
        catena = nome in SENZA_SHIM and filtro and any(
            g in filtro.lower() for g in ("dkong", "boblbobl", "gyruss", "xevious", "nibbler"))
        if filtro and filtro.lower() not in nome.lower() and not catena:
            continue
        f = famiglia(nome)
        if f == "ATTREZZI" or (f == "LOGHI" and not con_loghi) \
                or (f == "VIDEO" and not con_video):
            saltati[f] = saltati.get(f, 0) + 1
            continue
        fuori.append(nome)
    fuori.sort(key=lambda n: (ORDINE[famiglia(n)], n))
    return fuori, saltati


def header_attesi():
    """Dai segnaposto: nome del file -> dove va dentro SPINNERINO\\."""
    attesi = {}
    for radice, _d, files in os.walk(SEGNA):
        for nome in files:
            if nome.endswith(".h"):
                rel = os.path.relpath(os.path.join(radice, nome), SEGNA)
                attesi[rel] = os.path.join(SEGNA, rel)
    return attesi


# Le due librerie che servono ai convertitori. Se mancano si INSTALLANO da
# sole: chi riceve il pacchetto non deve sapere cos'e' pip.
# ⚠️ L'installazione si fa QUI, in prepara.py, e non dentro un convertitore:
# li' _ambiente.py ha gia' agganciato os.stat e i percorsi sono dirottati, e
# pip lavora proprio sui file delle librerie ([[feedback_bus_condiviso...]] e
# il commento in _ambiente.py: un dirottatore troppo largo aveva gia' rotto
# numpy una volta).
def assicura(modulo, pacchetto, senza_cosa):
    """True se alla fine il modulo c'e'. Se manca prova a installarlo."""
    try:
        __import__(modulo)
        return True
    except ImportError:
        pass
    # ⚠️ flush: pip scrive sui suoi canali senza passare da qui, e senza il
    # flush i suoi «ERROR:» comparivano PRIMA della riga che li spiega —
    # sembrava che prepara fosse esploso.
    print("")
    print("Manca %s: provo a installarlo da solo (serve internet)..."
          % pacchetto, flush=True)
    for extra in ([], ["--user"]):
        codice = -1
        try:
            p = subprocess.run([sys.executable, "-m", "pip", "install",
                                "--disable-pip-version-check", "-q",
                                pacchetto] + extra, timeout=900)
            codice = p.returncode
        except Exception as e:
            print("   pip non e' partito: %s" % str(e)[:60])
        if codice != 0:
            continue
        # ⚠️ Un pacchetto installato ADESSO puo' non essere visibile a questo
        # processo: le cartelle site-packages si leggono all'avvio. Con
        # --user serve rileggere i .pth, e in ogni caso la cache degli import.
        import importlib
        try:
            import site
            site.main()
        except Exception:
            pass
        importlib.invalidate_caches()
        try:
            __import__(modulo)
            print("   %s installato." % pacchetto)
            return True
        except ImportError:
            print("   %s installato, ma questo giro non lo vede:" % pacchetto)
            print("   CHIUDI questa finestra e rilancia prepara.bat.")
            return False
    print("   non ci sono riuscito. Apri una finestra CMD e scrivi:")
    print("      pip install %s" % pacchetto)
    print("   %s" % senza_cosa)
    return False


def controlla_ambiente():
    global SENZA_NUMPY
    if sys.version_info < (3, 8):
        sys.exit("Serve Python 3.8 o piu' recente (trovato %d.%d)"
                 % sys.version_info[:2])
    if not assicura("PIL", "pillow", "senza Pillow non si rigenera NIENTE."):
        sys.exit("Manca Pillow. Installalo con:   pip install pillow")
    # ⛔ numpy non serve "solo al Neo Geo", come diceva il messaggio di prima:
    # lo vogliono romconv_1944.py, romconv_neogeo.py e convert_xevious_boom.py
    # (e, con --loghi, convert_laserdisc_card.py). Il messaggio nomina i
    # GIOCHI che restano indietro, non uno solo.
    SENZA_NUMPY = not assicura(
        "numpy", "numpy",
        "senza numpy restano col segnaposto 1944, NEO GEO e le esplosioni"
        " di XEVIOUS.")
    for c in (ROMS, VIDEO):
        os.makedirs(c, exist_ok=True)
    zip_trovate = [f for f in os.listdir(ROMS) if f.lower().endswith(".zip")]
    print("Python %d.%d.%d - Pillow ok - numpy %s"
          % (sys.version_info[:3] + ("MANCA" if SENZA_NUMPY else "ok",)))
    print("zip in ROMS\\ ........ %d" % len(zip_trovate))
    print("roba in VIDEO\\ ...... %d elementi" % len(os.listdir(VIDEO)))
    if not zip_trovate:
        print("")
        print("!! ROMS\\ e' vuota: senza zip non si rigenera niente.")
        print("   Metti li' le tue zip MAME e rilancia.")
    return zip_trovate


# ================================================================== PROVA
# ⭐ (08/11) `--prova`: si sa in pochi minuti se Prepara andra' bene, PRIMA di
# rigenerare. Non e' un controllo a parte che indovina: e' QUESTO prepara.py,
# con gli stessi convertitori, fatto girare dentro una COPIA del pacchetto
# (la cartella _PROVA), che alla fine si butta via.
#   copiati      prepara.py, CONVERTITORI\, GALAGONE\   (circa 130 MB)
#   collegati    ROMS\ e VIDEO\: si leggono dove sono (VIDEO pesa GB)
#   vuota        DA COPIARE SU SD\: i convertitori scrivono li', nella copia
# Il progetto vero e i file della SD veri non si toccano. Unica eccezione,
# la stessa di Prepara: ROMS\_estratte\, la cartella di lavoro dove si
# scompattano le zip che un convertitore vuole sciolte.
# I laserdisc NON si convertono (sono ore): si controlla che ffmpeg giri, che
# le quattro zip si aprano e abbiano dentro i file giusti, lo spazio sul
# disco, e si converte DAVVERO il primo clip di Dragon's Lair.
# ⛔⛔⛔ ROMS e VIDEO dentro _PROVA sono COLLEGAMENTI alle cartelle vere: prima
# di cancellare _PROVA si staccano, e se uno non si stacca _PROVA NON si
# cancella. Una cancellazione che li seguisse cancellerebbe ROM e laserdisc.
PROVA_DIR    = os.path.join(QUI, "_PROVA")
IN_PROVA     = os.environ.get("GALAGONE_IN_PROVA") == "1"
ERRORI_PROVA = os.path.join(QUI, "prova_errori.txt")
SD_VERA      = os.path.join(QUI, "DA COPIARE SU SD")

# i quattro laserdisc, come in build_laserdisc.py:
#   gioco, zip, file che devono esserci dentro, va scompattato per lavorare?
LASERDISC = [
    ("dl",    "dl_ntsc.zip",         (".m2v", ".ogg"), False),
    ("ace",   "Space Ace.zip",       (".m2v", ".ogg"), True),
    ("dl2",   "Dragon's Lair 2.zip", (".m2v", ".ogg"), True),
    ("cliff", "Cliff Hanger.zip",    ("ch_640x480_30i.m2v", "cliff.ogg"), True),
]


def _e_collegamento(p):
    """Collegamento simbolico (Mac/Linux) o giunzione (Windows)."""
    if os.path.islink(p):
        return True
    try:
        st = os.lstat(p)
    except OSError:
        return False
    return bool(getattr(st, "st_file_attributes", 0) & 0x400)   # REPARSE_POINT


def _collega(sorgente, dest):
    """Una cartella che dentro _PROVA punta a quella vera. Su Windows una
    GIUNZIONE (non chiede di essere amministratore), altrove un symlink."""
    try:
        if os.name == "nt":
            r = subprocess.run(["cmd", "/c", "mklink", "/J", dest, sorgente],
                               capture_output=True, text=True)
            return r.returncode == 0 and _e_collegamento(dest)
        os.symlink(sorgente, dest, target_is_directory=True)
        return True
    except Exception:
        return False


def togli_prova():
    """Cancella _PROVA. True se non c'e' piu'."""
    if not os.path.lexists(PROVA_DIR):
        return True
    for n in ("ROMS", "VIDEO"):
        p = os.path.join(PROVA_DIR, n)
        if _e_collegamento(p):
            try:
                # rmdir su una giunzione toglie la giunzione, non il contenuto
                os.rmdir(p) if os.name == "nt" else os.unlink(p)
            except OSError as e:
                print("   non riesco a staccare _PROVA\\%s: %s" % (n, str(e)[:60]))
    for n in ("ROMS", "VIDEO"):
        if _e_collegamento(os.path.join(PROVA_DIR, n)):
            print("!! _PROVA\\%s e' ancora collegata alla cartella vera: NON" % n)
            print("   cancello _PROVA. Togli a mano SOLO il collegamento.")
            return False

    def sblocca(funzione, percorso, _errore):
        import stat
        os.chmod(percorso, stat.S_IWRITE)      # i file in sola lettura
        funzione(percorso)
    if sys.version_info >= (3, 12):
        shutil.rmtree(PROVA_DIR, onexc=sblocca)
    else:
        shutil.rmtree(PROVA_DIR, onerror=sblocca)
    return not os.path.exists(PROVA_DIR)


def _trova_laserdisc(nome_zip):
    for r, _d, fs in os.walk(VIDEO):
        if os.path.basename(r).startswith("_pack_"):
            continue
        for n in fs:
            if n.lower() == nome_zip.lower():
                return os.path.join(r, n)
    return None


def prova_laserdisc():
    """Controllo veloce dei laserdisc. Torna la lista dei PROBLEMI."""
    import zipfile
    titolo("LASERDISC (controllo veloce: la conversione vera dura ore)")
    problemi = []
    sys.path.insert(0, CONV)
    ff = None
    try:
        import _ffmpeg
        ff = _ffmpeg.ffmpeg()
    except SystemExit as e:
        problemi.append("ffmpeg non trovato: %s" % str(e).strip()[:120])
    except Exception as e:
        problemi.append("ffmpeg: %s" % str(e)[:120])
    if ff:
        try:
            r = subprocess.run([ff, "-hide_banner", "-version"],
                               capture_output=True, text=True, timeout=60)
            if r.returncode == 0 and "ffmpeg version" in (r.stdout or ""):
                print("ffmpeg ........ ok  (%s)" % (r.stdout.split("\n")[0][:50]))
            else:
                problemi.append("ffmpeg c'e' ma non parte: %s" % ff)
                ff = None
        except Exception as e:
            problemi.append("ffmpeg c'e' ma non parte: %s" % str(e)[:80])
            ff = None

    serve, zip_dl = 0, None
    for gioco, nome_zip, attesi, scompattare in LASERDISC:
        z = _trova_laserdisc(nome_zip)
        if not z:
            print("%-6s ........ manca VIDEO\\%s (facoltativo: quel gioco"
                  " restera' senza video)" % (gioco, nome_zip))
            continue
        try:
            with zipfile.ZipFile(z) as a:
                membri = a.infolist()
                mancano = [x for x in attesi
                           if not any(m.filename.lower().endswith(x.lower())
                                      for m in membri)]
                if mancano:
                    problemi.append("%s: dentro %s manca %s - e' il pacchetto"
                                    " Daphne giusto?" % (gioco, nome_zip,
                                                         ", ".join(mancano)))
                    continue
                # una zip scaricata a meta' a volte si apre lo stesso: si
                # LEGGE davvero il primo MB del video piu' grande
                video = max((m for m in membri
                             if m.filename.lower().endswith(".m2v")),
                            key=lambda m: m.file_size)
                with a.open(video) as f:
                    f.read(1 << 20)
                dentro = sum(m.file_size for m in membri
                             if gioco != "cliff" or
                             os.path.basename(m.filename).lower() in attesi)
        except Exception as e:
            problemi.append("%s: %s non si legge (%s) - download interrotto?"
                            % (gioco, nome_zip, str(e)[:60]))
            continue
        print("%-6s ........ ok  (%s, %.1f GB)"
              % (gioco, nome_zip, os.path.getsize(z) / 1e9))
        if gioco == "dl":
            zip_dl = z
        # spazio: l'uscita pesa circa quanto la zip, e mentre lavora il
        # pacchetto scompattato sta in VIDEO\_pack_<gioco>
        uscita = os.path.join(SD_VERA, gioco)
        fatto = os.path.isdir(uscita) and any(
            f.endswith(".mjpg") for f in os.listdir(uscita))
        if not fatto:
            serve += os.path.getsize(z)
        if scompattare and not os.path.isdir(os.path.join(VIDEO, "_pack_" + gioco)):
            serve += dentro

    # la prova VERA: un clip di Dragon's Lair dall'inizio alla fine, ffmpeg
    # compreso. Lavora dentro lo zip, niente da scompattare: pochi secondi.
    if ff and zip_dl:
        out = os.path.join(PROVA_DIR, "_video_dl")
        print("converto davvero il primo clip di Dragon's Lair ...", flush=True)
        t0 = time.time()
        try:
            r = subprocess.run([sys.executable, os.path.join(CONV, "build_all_dl.py"),
                                zip_dl, out, "--limit", "1"],
                               cwd=CONV, capture_output=True, text=True, timeout=900)
            uscita = (r.stdout or "") + (r.stderr or "")
        except subprocess.TimeoutExpired:
            uscita = "tempo scaduto (900 s)"
        fatti = [f for f in (os.listdir(out) if os.path.isdir(out) else [])
                 if f.endswith(".mjpg")
                 and os.path.getsize(os.path.join(out, f)) > 0
                 and os.path.isfile(os.path.join(out, f[:-5] + ".idx"))]
        if fatti:
            print("clip di prova . ok  (%s, %.0f s): la catena dei video funziona"
                  % (fatti[0], time.time() - t0))
        else:
            ultima = [x for x in uscita.strip().splitlines() if x.strip()]
            problemi.append("il clip di prova di Dragon's Lair non e' venuto: %s"
                            % (ultima[-1].strip()[:90] if ultima else "nessun messaggio"))

    if serve:
        libero = shutil.disk_usage(QUI).free
        bisogno = serve * 1.1
        if libero < bisogno:
            problemi.append("spazio sul disco: liberi %.1f GB, ai laserdisc ne"
                            " servono circa %.1f" % (libero / 1e9, bisogno / 1e9))
        else:
            print("spazio ........ ok  (liberi %.1f GB, ne servono circa %.1f)"
                  % (libero / 1e9, bisogno / 1e9))
    return problemi


def prova(filtro, con_loghi, salta_video):
    import locale, re
    t0 = time.time()
    titolo("PROVA: tutto come Prepara, ma dentro una COPIA (_PROVA)")
    print("Il progetto e i file per la SD veri NON vengono toccati.")
    if not togli_prova():
        print("!! c'e' ancora la _PROVA di un giro interrotto e non riesco a")
        print("   toglierla: guarda il messaggio qui sopra.")
        return 2
    codice = 3
    try:
        os.makedirs(PROVA_DIR)
        print("copio convertitori e progetto in _PROVA ...", flush=True)
        via = shutil.ignore_patterns("__pycache__", "_scarto")
        shutil.copy2(os.path.join(QUI, "prepara.py"), PROVA_DIR)
        shutil.copytree(CONV, os.path.join(PROVA_DIR, "CONVERTITORI"), ignore=via)
        shutil.copytree(PROG, os.path.join(PROVA_DIR, "GALAGONE"), ignore=via)
        os.makedirs(os.path.join(PROVA_DIR, "DA COPIARE SU SD"))
        for n, vera in (("ROMS", ROMS), ("VIDEO", VIDEO)):
            dest = os.path.join(PROVA_DIR, n)
            if _collega(vera, dest):
                continue
            # ⚠️ niente collegamento (disco FAT/exFAT, disco di rete): ROMS si
            # copia (centinaia di MB), di VIDEO solo i file piccoli. Allora
            # i due suoni di Dragon's Lair, che leggono dl_ntsc.zip, in prova
            # risultano «zip mancante»: lo si dice.
            print("   %s: collegamento non riuscito, copio" % n, flush=True)
            if n == "ROMS":
                shutil.copytree(vera, dest, ignore=shutil.ignore_patterns("_estratte"))
            else:
                os.makedirs(dest)
                for f in os.listdir(vera):
                    q = os.path.join(vera, f)
                    if os.path.isfile(q) and os.path.getsize(q) < 200 * 1024 * 1024:
                        shutil.copy2(q, dest)
                print("   (romconv_dl_header e romconv_dl_sfx qui diranno zip"
                      " mancante: e' la prova, non Prepara)")
        if os.path.isfile(ERRORI_PROVA):
            os.remove(ERRORI_PROVA)

        # ---- i convertitori delle ROM: il prepara della copia, per intero
        amb = dict(os.environ, GALAGONE_IN_PROVA="1",
                   GALAGONE_PROVA_ERRORI=ERRORI_PROVA)
        arg = ["--senza-video"] + (["--loghi"] if con_loghi else []) + \
              ([filtro] if filtro else [])
        p = subprocess.Popen([sys.executable, "-u",
                              os.path.join(PROVA_DIR, "prepara.py")] + arg,
                             cwd=PROVA_DIR, env=amb, stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL)
        # si passa a schermo cosi' com'e', a pezzi: la riga del convertitore
        # in corso non ha l'a-capo finche' non ha finito
        pezzi, fd = [], p.stdout.fileno()
        uscita = getattr(sys.stdout, "buffer", None)
        sys.stdout.flush()
        while True:
            b = os.read(fd, 4096)
            if not b:
                break
            pezzi.append(b)
            if uscita:
                uscita.write(b)
                uscita.flush()
        figlio = p.wait()
        testo = b"".join(pezzi).decode(
            locale.getpreferredencoding(False) or "utf-8", errors="replace")
        sys.stdout.flush()

        errori, vuoti, manca = [], [], []
        for riga in testo.replace("\r", "").splitlines():
            m = re.match(r"^\[\s*\d+/\d+\]\s+(\S+\.py)\s+(.*)$", riga)
            if not m:
                continue
            nome, coda = m.group(1), m.group(2).strip()
            if coda.startswith("ERRORE"):
                errori.append((nome, coda[6:].strip()))
            elif coda.startswith("NON HA PRODOTTO"):
                vuoti.append(nome)
            elif coda.startswith("zip mancante"):
                manca.append(nome)

        # ---- i laserdisc
        problemi_ld = []
        ci_sono = os.path.isdir(VIDEO) and any(
            n.lower().endswith(".zip") for n in os.listdir(VIDEO))
        if salta_video:
            print("\nlaserdisc: saltati, l'hai chiesto tu (Salta i laserdisc)")
        elif not ci_sono:
            print("\nlaserdisc: VIDEO\\ non ha pacchetti Daphne, niente da provare")
        else:
            problemi_ld = prova_laserdisc()

        # ---- il verdetto
        titolo("ESITO DELLA PROVA")
        if figlio != 0:
            print("!! il prepara della prova si e' fermato (codice %s):" % figlio)
            print("   guarda le righe qui sopra.")
        for nome, perche in errori:
            print("ERRORE      %-40s %s" % (nome, perche[:60]))
        for nome in vuoti:
            print("NIENTE      %-40s uscito bene ma non ha scritto niente" % nome)
        for x in problemi_ld:
            print("LASERDISC   %s" % x)
        for nome in manca:
            print("senza zip   %s" % nome)
        if errori and os.path.isfile(ERRORI_PROVA):
            print("")
            print("Gli errori INTERI sono in  %s" % ERRORI_PROVA)
        print("")
        superata = figlio == 0 and not errori and not vuoti and not problemi_ld
        if superata:
            print("PROVA SUPERATA: puoi premere Prepara.")
            if manca:
                print("   %d convertitori non hanno la loro zip: quei giochi avranno"
                      " il segnaposto (non partono)." % len(manca))
            codice = 0
        else:
            print("PROVA NON SUPERATA: sistema le righe qui sopra prima di Prepara.")
        print("durata della prova: %d s" % (time.time() - t0))
    finally:
        sys.stdout.flush()
        if togli_prova():
            print("copia _PROVA cancellata.")
        else:
            codice = 2
    return codice


def main():
    filtro, solo_elenco, con_loghi = None, False, False
    salta_video, in_prova = False, False
    for a in sys.argv[1:]:
        if a in ("--elenco", "-l"):
            solo_elenco = True
        elif a == "--loghi":
            con_loghi = True
        elif a == "--senza-video":
            salta_video = True
        elif a == "--prova":
            in_prova = True
        elif not a.startswith("-"):
            filtro = a

    titolo("GALAGONE - PROVA nella copia _PROVA" if IN_PROVA
           else "GALAGONE - preparazione")
    controlla_ambiente()
    if in_prova and not IN_PROVA:
        sys.exit(prova(filtro, con_loghi, salta_video))
    # la _PROVA di un giro interrotto con Ferma: via, prima di lavorare
    if not IN_PROVA and os.path.lexists(PROVA_DIR):
        togli_prova()

    # ⭐ I laserdisc sono ORE di lavoro. Rilanciando prepara per un solo gioco
    # nuovo, ripartivano da capo: `--senza-video` li lascia stare.
    con_video = bool(os.listdir(VIDEO)) and not salta_video
    conv, saltati = elenca_convertitori(filtro, con_loghi, con_video)
    attesi = header_attesi()
    print("convertitori da lanciare %d" % len(conv))
    print("header attesi ........... %d" % len(attesi))
    if saltati.get("LOGHI"):
        print("saltati %d convertitori di LOGHI: gli header ci sono gia'."
              % saltati["LOGHI"])
        print("   (--loghi per rifarli, ma servono le immagini originali)")
    if saltati.get("VIDEO"):
        print("saltati %d convertitori VIDEO: %s."
              % (saltati["VIDEO"],
                 "l'hai chiesto tu con --senza-video" if salta_video
                 else "VIDEO\\ e' vuota"))
    if saltati.get("ATTREZZI"):
        print("saltati %d attrezzi (banchi di prova, utilita' a mano)."
              % saltati["ATTREZZI"])
    # ⭐ Un'esclusione MUTA e' peggio di un errore: nessuno la va a cercare.
    # Questi si nominano uno per uno, con il perche'.
    for nome, perche in sorted(FUORI_POSTO.items()):
        if os.path.isfile(os.path.join(CONV, nome)):
            print("NON lanciato %s:" % nome)
            for riga in textwrap.wrap(perche, 66):
                print("   %s" % riga)

    if solo_elenco:
        mancano = [r for r in sorted(attesi)
                   if not os.path.isfile(os.path.join(PROG, r))]
        titolo("HEADER ANCORA MANCANTI: %d" % len(mancano))
        for r in mancano:
            print("   %s" % r)
        return

    # ⚠️ I segnaposto del giro PRECEDENTE vanno via PRIMA, o al secondo giro
    # risultano «header gia' presenti» e il referto dice «tutto rigenerato»
    # mentre meta' del progetto e' vuota. Un conto disonesto e' peggio di un
    # errore: non lo si va a controllare.
    puliti, esistono, guai = 0, 0, []
    for rel in attesi:
        p = os.path.join(PROG, rel)
        if not os.path.isfile(p):
            continue
        esistono += 1
        try:
            with open(p, "r", encoding="latin-1") as f:
                prima = f.readline()
            if "SEGNAPOSTO" in prima:
                os.remove(p);  puliti += 1
        except Exception as e:
            guai.append((rel, str(e)[:60]))
    print("header gia' presenti %d, di cui segnaposto tolti %d"
          % (esistono, puliti))
    for rel, e in guai[:5]:
        print("   non riesco a leggere %s: %s" % (rel, e))

    SD_USCITA = os.path.join(QUI, "DA COPIARE SU SD")

    def foto_header():
        """Istantanea di quali header esistono e quando sono stati scritti:
        serve a capire se un convertitore ha davvero fatto qualcosa."""
        f = {}
        for rel in attesi:
            p = os.path.join(PROG, rel)
            try:
                f[rel] = os.path.getmtime(p)
            except OSError:
                f[rel] = None
        # ⚠️ Non bastano gli header: 1944, Ghouls, Out Run e Neo Geo non ne
        # producono NESSUNO — scrivono i .bin della microSD. Guardando i soli
        # header risultavano «non ha prodotto niente» mentre avevano lavorato.
        for radice, _d, files in os.walk(SD_USCITA):
            for nome in files:
                q = os.path.join(radice, nome)
                f["SD:" + os.path.relpath(q, SD_USCITA)] = os.path.getmtime(q)
        # GALAGONE: anche gli header del primo passo della catena a due passi
        for radice, _d, files in os.walk(INTERMEDI):
            for nome in files:
                q = os.path.join(radice, nome)
                f["INT:" + os.path.relpath(q, INTERMEDI)] = os.path.getmtime(q)
        return f

    prima_foto = foto_header()
    ok, falliti, vuoti = [], [], []
    titolo("CONVERTITORI")
    for i, nome in enumerate(conv, 1):
        print("[%3d/%d] %-46s " % (i, len(conv), nome), end="", flush=True)
        # con --loghi la protezione dell'arte si toglie, e i convertitori dei
        # loghi possono riscrivere i loro header
        os.environ["PACCHETTO_RIFAI_LOGHI"] = "1" if con_loghi else "0"
        if nome in VOGLIONO_SCIOLTE and not scompatta_per(nome):
            print("zip mancante")
            vuoti.append((nome, "manca la zip di %s" % VOGLIONO_SCIOLTE[nome]))
            continue
        senza = [z for z in VOGLIONO_IL_FILE.get(nome, [])
                 if not any(os.path.isfile(os.path.join(d, z)) for d in (ROMS, VIDEO))]
        if senza:
            print("zip mancante")
            vuoti.append((nome, "manca %s" % ", ".join(senza)))
            continue
        if nome == "romconv_pce_incorporata.py" and not any(
                n.lower().endswith(".pce")
                for n in (os.listdir(os.path.join(ROMS, "PC ENGINE"))
                          if os.path.isdir(os.path.join(ROMS, "PC ENGINE")) else [])):
            print("niente .pce (facoltativo)")
            vuoti.append((nome, "manca ROMS\\PC ENGINE\\*.pce (facoltativo)"))
            continue
        extra = ARGOMENTI.get(nome, [])
        if nome in VOGLIONO_CARTELLA:
            extra = prepara_cartella_rom(nome)
            if extra is None:
                print("zip mancante")
                vuoti.append((nome, "manca %s" % VOGLIONO_CARTELLA[nome][0]))
                continue
        t0 = time.time()
        # ⭐ I video durano ORE: il loro avanzamento si LASCIA PASSARE a schermo,
        # altrimenti si guarda una riga ferma senza sapere se sta lavorando o
        # se e' piantato.
        e_video = famiglia(nome) == "VIDEO"
        try:
            if e_video:
                print("(ore di lavoro, l'avanzamento esce qui sotto)", flush=True)
                # ⛔⛔ Qui prima c'era `uscita = ""`: l'avanzamento passava a
                # schermo e NON veniva raccolto. Se poi il convertitore usciva
                # male, il referto diventava `ERRORE` seguito dal VUOTO — un
                # errore che non dice niente e che non si puo' nemmeno
                # classificare come «zip mancante», perche' la frase che nomina
                # la zip era stata buttata via. Ora si fa tutt'e due: si stampa
                # riga per riga E si tiene.
                righe = []
                p = subprocess.Popen([sys.executable, LANCIA, nome] + extra,
                                     cwd=QUI, text=True, bufsize=1,
                                     stdout=subprocess.PIPE,
                                     stderr=subprocess.STDOUT)
                for riga in p.stdout:
                    sys.stdout.write(riga)
                    sys.stdout.flush()
                    righe.append(riga)
                    if time.time() - t0 > TEMPO_MAX_VIDEO:
                        p.kill()
                        raise subprocess.TimeoutExpired(nome, TEMPO_MAX_VIDEO)
                p.stdout.close()
                esito, uscita = p.wait(), "".join(righe)

            else:
                if nome == "romconv_neogeo.py" and isinstance(extra, list):
                    uscita_totale = ""
                    esito = 0
                    for gioco_neo in extra:
                        p = subprocess.run([sys.executable, LANCIA, nome, gioco_neo],
                                           cwd=QUI, capture_output=True, text=True,
                                           timeout=TEMPO_MAX)
                        uscita_totale += (p.stdout or "") + (p.stderr or "")
                        if p.returncode != 0:
                            esito = p.returncode
                    uscita = uscita_totale
                else:
                    # SENZA_SHIM: il primo passo della catena ha i suoi shim
                    lancio = [os.path.join(CONV, nome)] if nome in SENZA_SHIM \
                        else [LANCIA, nome]
                    p = subprocess.run([sys.executable] + lancio + extra,
                                       cwd=QUI, capture_output=True, text=True,
                                       timeout=TEMPO_MAX)
                    esito, uscita = p.returncode, (p.stdout or "") + (p.stderr or "")
        except subprocess.TimeoutExpired:
            esito, uscita = -9, "tempo scaduto (%d s)" % (
                TEMPO_MAX_VIDEO if e_video else TEMPO_MAX)
        dt = time.time() - t0

        # ⚠️ Un convertitore puo' uscire con SUCCESSO e non aver scritto NIENTE
        # (quattro dei galagino lo fanno quando non trovano le ROM). Un «ok»
        # falso e' peggio di un errore: nessuno va a controllarlo. Quindi non
        # si crede al codice d'uscita, si guarda se qualche header e' cambiato.
        dopo = foto_header()
        cambiati = [r for r in dopo if dopo[r] != prima_foto.get(r)]
        prima_foto = dopo

        # ⚠️ E il contrario: un convertitore puo' uscire con codice DIVERSO da
        # zero e aver fatto tutto (romconv_galaga confronta con gli header di
        # un altro progetto e si lamenta della differenza di formato). Se ha
        # scritto e non e' esploso, e' andata bene: si dice che c'e' un avviso.
        esploso = "Traceback" in uscita if esito else False
        if esito != 0 and cambiati and not esploso:
            print("ok    %5.1fs  (%d header, con avvisi)" % (dt, len(cambiati)))
            ok.append(nome)
            continue

        if esito == 0 and cambiati:
            print("ok    %5.1fs  (%d header)" % (dt, len(cambiati)))
            ok.append(nome)
        elif esito == 0:
            print("NON HA PRODOTTO NIENTE")
            vuoti.append((nome, "uscito bene ma non ha scritto nessun header"))
        else:
            # ⛔⛔⛔ 2026-09-14: questo `[:60]` ha nascosto la causa di un
            # guasto per due giri di referti. L'amico mandava
            #   `ERRORE  PermissionError: [Errno 13] Permission denied: 'C:\U`
            # e quella riga finisce **esattamente al 60esimo carattere**: il
            # percorso — cioe' l'unica cosa che serviva — era tagliato via
            # DA NOI, non dal suo terminale. Il taglio resta (una riga sola a
            # schermo e' leggibile) ma l'uscita INTERA finisce in un file.
            breve = ""
            for riga in reversed(uscita.strip().splitlines()):
                if riga.strip():
                    breve = riga.strip()[:60]
                    break
            if not breve:
                breve = "uscito col codice %s e NESSUN messaggio" % esito
            # ⚠️ «manca la zip» ogni convertitore lo dice a modo suo: «manca»,
            # «non trovato», «not found», «Place invaders.zip in...», «Oppure:
            # python romconv_x.py <path/scobra.zip>», Errno 2. Inseguire le
            # FRASI e' una corsa che non finisce: si guarda il FATTO.
            # Regola: se nel messaggio compare il nome di una zip che in ROMS\
            # non c'e', il convertitore non e' rotto - gli manca la ROM.
            import re as _re
            zip_citate = set(_re.findall(r"[\w\-\.]+\.zip", uscita, _re.I))
            # ⚠️ Non solo ROMS\: i pacchetti Daphne stanno in VIDEO\, e
            # cercandoli solo fra le ROM un convertitore che li usa risultava
            # «zip mancante» con la zip al suo posto.
            def _c_e(z):
                b = os.path.basename(z)
                return any(os.path.isfile(os.path.join(d, b))
                           for d in (ROMS, VIDEO))
            assenti = [z for z in zip_citate if not _c_e(z)]
            if assenti:
                print("zip mancante")
                vuoti.append((nome, breve))
            else:
                print("ERRORE  %s" % breve)
                falliti.append((nome, breve, uscita))

    # ------------------------------------------------------------ scarti
    # ⛔⛔ Alcuni convertitori lasciano dentro il progetto roba che il firmware
    # NON include mai: sono DATI DI ROM e grafica estratta dalle ROM, cioe'
    # proprio quello che da questo pacchetto deve restare fuori. Nessuno se ne
    # accorge, perche' il progetto compila lo stesso.
    #   scramble_*_rom.h   150 KB, li scrive scramble_rom_convert.py (viene da
    #                      CABINATONE, dove servivano). Qui: zero #include.
    #   _verify_gfx\       immagini di controllo di Ghouls e Out Run.
    #   logo\ e flyer\     .bin di logo/copertina PER LA SD. Su GALAGONE/sambi
    #                      i loghi stanno sulla scheda; su SPINNERINO stanno in
    #                      FLASH, negli header *_logo.h / *_grid_logo.h che
    #                      boot_menu.cpp include. Verificato: il firmware non
    #                      nomina MAI "logo/" ne' "flyer/" (zero occorrenze) e
    #                      la SD vera ha solo 1944 ace dl dl2 ghouls neogeo
    #                      outrun. Li scrivono romconv_mariobros.py e
    #                      romconv_xevious.py, portati da quell'altro porting.
    n = 0
    for rel in ("scramble_main_rom.h", "scramble_audio_rom.h"):
        p = os.path.join(PROG, rel)
        if os.path.isfile(p):
            os.remove(p)
            n += 1
    vg = os.path.join(PROG, "_verify_gfx")
    if os.path.isdir(vg):
        for f in os.listdir(vg):
            os.remove(os.path.join(vg, f))
            n += 1
        os.rmdir(vg)
    for nome_c in ("logo", "flyer"):
        c = os.path.join(QUI, nome_c)
        if not os.path.isdir(c):
            continue
        for f in os.listdir(c):
            if f.lower().endswith(".bin"):
                os.remove(os.path.join(c, f))
                n += 1
        if not os.listdir(c):
            os.rmdir(c)
    if n:
        print("\ntolti %d file di scarto dei convertitori (dati di ROM che il"
              " firmware non usa)" % n)

    # ------------------------------------------------------------ segnaposto
    titolo("SEGNAPOSTO per cio' che non e' stato rigenerato")
    messi = 0
    for rel in sorted(attesi):
        dst = os.path.join(PROG, rel)
        if os.path.isfile(dst):
            continue
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copyfile(attesi[rel], dst)
        messi += 1
    print("segnaposto messi ........ %d" % messi)
    print("header veri ............. %d" % (len(attesi) - messi))

    # ---------------------------------------------------------------- fine
    titolo("RIEPILOGO")
    print("convertitori andati bene  %d" % len(ok))
    print("zip mancanti .............. %d" % len(vuoti))
    print("convertitori in errore .... %d" % len(falliti))
    if falliti:
        print("")
        print("Da guardare:")
        for nome, breve, _u in falliti:
            print("   %-42s %s" % (nome, breve))
        # in prova il file va FUORI dalla copia, che a fine prova si cancella
        file_errori = os.environ.get("GALAGONE_PROVA_ERRORI") if IN_PROVA \
            else None
        file_errori = file_errori or os.path.join(QUI, "prepara_errori.txt")
        with open(file_errori, "w", encoding="utf-8") as f:
            for nome, breve, uscita in falliti:
                f.write("=" * 70 + "\n" + nome + "\n" + "=" * 70 + "\n")
                f.write(uscita + "\n\n")
        print("")
        print("   ^ questa riga e' TAGLIATA a 60 caratteri.")
        print("   L'errore INTERO (percorso compreso) e' nel file")
        print("      %s" % file_errori)
        print("   Se chiedi aiuto, manda QUEL file: la riga qui sopra non basta.")
    print("")
    if IN_PROVA:
        pass        # niente «compila»: il verdetto lo da' la prova, qui sotto
    elif messi == 0:
        print("TUTTO RIGENERATO: apri GALAGONE\\GALAGONE.ino e compila.")
    else:
        print("Puoi gia' compilare: i %d giochi col segnaposto non partiranno." % messi)
    # ⭐ L'avviso di numpy sta in cima, prima di 65 righe di convertitori: li'
    # non lo legge nessuno. Si ripete ALLA FINE, che e' dove si guarda.
    if SENZA_NUMPY:
        print("")
        print("!! numpy NON e' installato: 1944, NEO GEO e le esplosioni di")
        print("   XEVIOUS non sono state rigenerate. Apri una finestra CMD,")
        print("   scrivi   pip install numpy   e rilancia prepara.bat.")


main()

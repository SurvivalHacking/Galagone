// ============================================================================
// neogeo.cpp — NEO GEO (SNK, 1990) su CABINATONE. Gioco: METAL SLUG.
//
// FASE 2: emulazione vera. Il motore (68000 + video + fix layer + sprite +
// calendario uPD4990A) NON e' stato riprogettato qui: e' PORTATO ALLA LETTERA
// dall'harness `_verify_gfx/neogeo_harness/mk_ngtest.py`, che gira sul PC con
// lo stesso Musashi del CABINATONE, legge gli stessi .bin della SD e rende
// Metal Slug in PNG. Ogni funzione del bus e del disegno e' quella, riga per
// riga; qui intorno c'e' solo l'involucro (SD -> PSRAM, PPA, task, pacing,
// input, uscita), copiato da blktiger.cpp / boblbobl.cpp.
// ⚠️ Se qualcosa non si vede: si riproduce PRIMA nell'harness sul PC, non a
// tentativi sul device.
//
// ── COSA C'E' SULLA SD (romconv_neogeo.py) ─────────────────────────────────
//   /neogeo/mslug/  p.bin 2M · m.bin 128K · s.bin 128K · v.bin 8M
//                   c.ctile 16M (sprite gia' convertiti) · c.cusage 32K
//   /neogeo/bios/   sp.bin · sfix.bin · lo.bin · sm1.bin  (comuni a tutti)
//
// ── TRE COSE DA NON SBAGLIARE (verificate sul sorgente, gia' costate tempo) ─
// 1. Il bus del NeoGeo si legge in **LITTLE-ENDIAN NATIVO** (word = byte[0] |
//    byte[1]<<8, byte con indirizzo XOR 1). Leggendolo big-endian, come
//    verrebbe naturale per un 68000, lo stack iniziale esce 0x100000F3 invece
//    di 0x0010F300 e la CPU non scrive nulla.
// 2. `m68k_set_tables()` va chiamata PRIMA di `m68k_init()` (come outrun.cpp):
//    nel Musashi del progetto le tabelle da 576 KB le alloca il chiamante, e
//    init e' quello che costruisce la tabella dei salti.
// 3. Il calendario uPD4990A deve rispondere davvero (pd4990a.c in root): se il
//    Time Pulse non alterna o i bit dei dati sono tutti a 1 il BIOS si ferma
//    su "CALENDAR ERROR" e non arriva mai al gioco.
// ============================================================================
// ⭐⭐ L'IDE compila a **-Os**. Questo file ha SIA i cicli per pixel (il blit
// degli sprite e il fix layer) SIA i gestori del bus del 68000 e del Z80
// (ng_r8/ng_r16/ng_w8/ng_w16, ~35.000 chiamate per frame): sono esattamente i
// due casi per cui `outrun.cpp`, `cps1944.cpp`, `m68k_bus.cpp` e `m68k_core.c`
// hanno gia' il pragma. Qui mancava. Vedi [[m68k_ottimizzazioni_cabinatone]]:
// su 1944 la stessa mancanza faceva diventare una `memcpy` di 8 byte una
// CHIAMATA A LIBC ~50.000 volte per frame. Non cambia una riga di logica.
// ⭐ MISURATO, non supposto: il `.text` di questo file passa da 13.224 byte
// (-Os) a 15.280 (-O2), cioe' +15,5% di codice generato — il pragma sta
// davvero mordendo. Sul binario intero sono 1.792 byte in piu' su 13 MB.
#pragma GCC optimize("O2")

#include <Arduino.h>
#include "lingua.h"   // TR(): scritta di caricamento in italiano / inglese
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_cache.h"
#if __has_include("driver/ppa.h")
  #include "driver/ppa.h"
  #define NG_HAS_PPA 1
#else
  #define NG_HAS_PPA 0
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "sd_rom.h"
#include "gfx_cache.h"     // cache a banchi da SD: serve ai set > 16 MB di sprite
#include "input_bt.h"
#include "font8x8.h"
#include "neogeo.h"

// Musashi e il calendario sono C puro: senza extern "C" i simboli verrebbero
// cercati decorati. pd4990a.h ha gia' le sue guardie, annidarle non fa danno.
extern "C" {
#include "cpus/m68k/m68k.h"
#include "cpus/m68k/m68kops.h"      // m68k_set_tables()
#include "pd4990a.h"
}
#include "m68k_bus.h"                // smistamento dei callback GLOBALI di Musashi

extern jd9165_lcd lcd;

// bit del gamepad, come li manda il bridge C6 (vedi input_bt.cpp)
#define B_LEFT  0x01
#define B_RIGHT 0x02
#define B_UP    0x04
#define B_DOWN  0x08
#define B_FIRE  0x10
#define B_START 0x20
#define B_COIN  0x40
#define B_EXTRA 0x80

// ---------------------------------------------------------------- schermo
// ⭐ geometria VERA di gngeo (esp32_platform.c:770-807): si disegna dentro un
// quadro 352x256 e lo schermo del NeoGeo e' il rettangolo che parte da (16,16).
// Il margine di 16 px serve agli sprite che entrano da sinistra: con una stride
// di 320 le colonne di destra sfondavano sulla riga successiva (era quello a far
// sembrare il testo "in colonne").
#define NG_W    352                  // stride del framebuffer interno
#define NG_H    256
#define NG_VX   16                   // origine dello schermo dentro il quadro
#define NG_VY   16
#define NG_VW   320                  // ⭐ 320, non i 304 di gngeo: vedi sotto
#define NG_VH   224

// Scala del PPA: passo di 1/16, valori non rappresentabili vengono TRONCATI.
//   320 -> 780 = 39/16 = 2,4375   ·   224 -> 588 = 42/16 = 2,625
// Sono entrambi esatti, ed e' la stessa finestra che usa outrun.cpp.
// ⚠️ gngeo ritaglia 304x224 (nasconde le ultime 16 colonne, che sul cabinato
// vero stanno sotto la cornice). Qui si mostrano tutte e 320: 780/304 = 2,5658
// NON e' un multiplo di 1/16, il PPA lo troncherebbe a 41/16 lasciando una
// colonna di pixel stantii. Per tornare al ritaglio di gngeo basta NG_VW 304 e
// GW 779 (= 304 * 41/16, esatto).
#define GW      780
#define GH      588
#define NG_OX   ((LCD_H_RES - GW) / 2)     // 122
#define NG_OY   ((LCD_V_RES - GH) / 2)     // 6

// ---------------------------------------------------------------- timing
// 264 linee x 758 cicli = 200.112 cicli per frame (il 68000 vero a 12 MHz ne
// farebbe 202.752: 758 e' il valore usato — e verificato — dall'harness).
// ⚠️ Le fette devono restare 264: il contatore raster (0x3C0006) deve avanzare
// DENTRO il frame, altrimenti il busy-wait del BIOS non finisce mai.
#define NG_LINES     264
#define NG_CYC_LINE  758
#define NG_CYC_VBL   1000            // fetta dopo aver alzato l'IRQ1 di vblank
#define NG_SPEED_PCT 100             // >100 = piu' veloce del vero
// ⚡⚡⚡ 60,0 Hz ESATTI, NON i 59,1856 del NeoGeo vero — ed e' la cura del
// «lampeggio» di VIEW POINT (2026-09-20).
// Il pannello ha **UN SOLO framebuffer** e lo scandisce a **60 Hz**; il PPA
// scrive il gioco DENTRO quel framebuffer mentre lui lo legge, quindi c'e'
// sempre un fronte di scrittura che insegue la scansione. Finche' i due ritmi
// COINCIDONO quel fronte resta **fermo** in un punto e non si vede: e' il
// motivo per cui opwolf, rbisland e shinobi — tutti a `FRAME_US 16667` — sono
// puliti. A 16897 il fronte **scorre** di 0,81 giri al secondo, e con lo sfondo
// in movimento si legge come una banda che lampeggia.
// ⭐ L'ha trovata il confronto col GEMELLO SANO, che andava fatto per primo:
// sulla stessa console, con lo stesso pannello e lo stesso PPA, quattro giochi
// non hanno il difetto — e la differenza era UNA riga
// ([[feedback_confronta_col_gemello_sano]]).
// ⚠️ PREZZO DICHIARATO: l'emulazione gira **l'1,4% piu' veloce** del NeoGeo
// vero (60 invece di 59,1856). Non tocca l'audio, che ha il suo task e drena a
// 32 kHz per conto proprio. Per tornare fedeli basta rimettere 16897 — e la
// banda torna.
#define FRAME_US     (16667 * 100 / NG_SPEED_PCT)   // 60,0 Hz = il refresh del pannello
// ⚠️⚠️ NOTA ONESTA (2026-09-20, a caso chiuso): questo 60,0 Hz **NON era la
// causa** del lampeggio di View Point — quella era la lista sprite fotografata
// a meta' riscrittura, curata spezzando il quadro al vblank (vedi piu' sotto).
// Il valore FEDELE sarebbe 16897 = 59,1856 Hz, il ritmo del Neo Geo vero.
// Resta 16667 per due motivi, non per dimenticanza:
//   1. e' il binario che l'utente ha provato e approvato («ok risolto»), e non
//      si cambia cio' che ha appena funzionato senza che lo chieda;
//   2. coincide col refresh del pannello, quindi il fronte di scrittura del PPA
//      resta FERMO invece di scorrere — la stessa scelta di opwolf, rbisland e
//      shinobi, che stanno tutti a 16667.
// Per tornare fedeli basta rimettere 16897: il gioco rallenta dell'1,4% e il
// lampeggio NON torna (la causa e' un'altra ed e' curata).

// Video a frame alterni: l'emulazione resta a 59,19 Hz, si aggiorna lo schermo
// meno spesso. Da accendere SOLO se il render non sta nel frame (si misura).
#define NG_VIDEO_HALF_RATE 0

// La .cusage dice quali tile sono completamente trasparenti: saltarli e' esatto
// (pen 0 non scrive nulla) e toglie lavoro inutile. A 0 si ignora il file.
#define NG_USE_CUSAGE 1

// AUDIO: Z80 sonoro + YM2610 (FM 4ch + SSG 3ch + ADPCM-A 6ch), sul core 0.
// A 0 il gioco resta muto e non si caricano m.bin/v.bin (8,1 MB di PSRAM in
// meno e qualche secondo di SD in meno all'avvio).
#define NG_AUDIO 1

// Le ROM del sonoro (m.bin 128K, v.bin 8M) servono solo con l'audio acceso.
// ⛔ lo.bin (LUT di zoom) e sm1.bin (BIOS sonoro) NON si caricano: la prima la
// usa solo il rendering per scanline di MAME, il secondo serve ai giochi SENZA
// M1 — Metal Slug ce l'ha. Sono 256 KB di PSRAM risparmiati.
#define NG_LOAD_AUDIO_ROMS NG_AUDIO

// ---------------------------------------------------------------- memoria
#define BIOS_SZ     0x020000
// ⛔ la fix del BIOS e' 128 KB per definizione (sfix.sfix), quella del GIOCO no:
// Metal Slug 3 ne ha 512 (romsize[6] del .drv). Erano la stessa costante.
#define FIXBIOS_SZ  0x020000
#define FIXROM_SZ   (G->fix_sz)
#define MROM_SZ     (G->mrom_sz)

// ---- I GIOCHI --------------------------------------------------------------
// Le misure NON sono uguali per tutti e vengono dal .drv (le stampa
// romconv_neogeo.py). Erano costanti scritte nel codice, cioe' i valori di
// Metal Slug: con Metal Slug 2 il clamp del bank switch avrebbe tagliato il
// terzo MB di programma e la guardia sui tile avrebbe respinto META' degli
// sprite. ⚠️ Aggiungendo un gioco si aggiunge una riga QUI e una in
// neogeo_menu.cpp, nient'altro.
struct NgGame {
    const char *dir;                       // sottocartella su /neogeo/ della SD
    uint32_t    prom_sz, ctile_sz;         // p.bin e c.ctile
    // ⛔ Anche la V-ROM cambia da gioco a gioco (romsize[3] del .drv): Metal Slug
    // 1 e 2 hanno 8 MB, Art of Fighting 2 ne ha **5**. Era una costante 0x800000
    // in DUE posti (il caricamento e YM2610Init) e con aof2 il primo dava
    // "MANCA/ERRATO .../v.bin" — cioe' la schermata d'errore che consiglia di
    // lanciare il .py, quando il file sulla SD era perfetto. Il secondo era
    // peggio: avrebbe fatto leggere all'ADPCM 3 MB OLTRE il buffer.
    uint32_t    vrom_sz;                   // v.bin (campioni ADPCM-A)
    // ⛔ terza volta che una misura "uguale per tutti" non lo era: Metal Slug 3
    // ha fix e M1 da 512 KB invece di 128. Ora stanno qui come le altre.
    uint32_t    fix_sz;                    // s.bin  (romsize[6] del .drv)
    uint32_t    mrom_sz;                   // m.bin  (romsize[1] del .drv)
    uint32_t    crc_p, crc_s, crc_c, crc_u, crc_m, crc_v;
    bool        spr_cache;                 // .ctile troppo grande per la PSRAM
    bool        pcm_cache;                 // anche v.bin resta sulla SD
    // ---- set con chip SMA (kof99, garou, mslug3, kof2000) ------------------
    // La P-ROM e' gia' decifrata dal converter; a runtime resta il BANK SWITCH
    // speciale: la scrittura word all'indirizzo il cui byte basso vale
    // `bksw_scr[0]` porta un numero di banco coi bit MESCOLATI, e la tabella
    // `bksw_off` dice a che offset corrisponde (memory.c:909-920).
    const uint8_t  *bksw_scr;              // 7 byte: indirizzo + 6 posizioni di bit
    const uint32_t *bksw_off;              // 64 offset relativi a 0x100000
    // fix layer a banchi: 0 = no, 1 = stile Garou/Metal Slug 3 (video.c:382)
    uint8_t     fix_bank_type;
    // ---- famiglia NEO-PVC (mslug5, svc, kof2003) ---------------------------
    // ⛔ E' l'unica protezione NeoGeo che gngeo NON emula: in gngeo/roms.c la
    // riga `install_pvc_protection(r)` dentro init_mslug5() e' **commentata**,
    // cioe' li' il gioco non parte. Non c'e' quindi un porting da copiare — le
    // funzioni piu' sotto sono trascritte da MAME
    // src/devices/bus/neogeo/prot_pvc.cpp, riga per riga.
    bool        pvc;
    // ---- Metal Slug X: chip ALTERA sulla NEO-MVS PROGEOP ------------------
    // Finestra 0x2FFFE0-0x2FFFEF: le scritture compongono un comando, le
    // letture rendono UN BIT alla volta preso dalla P-ROM. Anche questa non c'e'
    // in gngeo (la voce {"mslugx",init_mslugx} della tabella e' commentata, e
    // quella init RATTOPPA la P-ROM con dei NOP invece di emulare il chip):
    // la fonte e' MAME src/devices/bus/neogeo/prot_mslugx.cpp.
    bool        prot_mslugx;
};

// ---- tabelle SMA di Metal Slug 3 (gngeo/roms.c:121-137) --------------------
// bksw_scr[0] = 0xE4 e' il BYTE BASSO dell'indirizzo su cui il gioco scrive il
// banco (quindi 0x2FFFE4); gli altri sei dicono da quale bit del dato viene
// ciascun bit del numero di banco. La tabella degli offset ha 49 voci vere: le
// restanti restano a zero come in gngeo (array [64] inizializzato a meta').
static const uint8_t  SMA_SCR_MSLUG3[7] = { 0xE4, 14, 12, 15, 6, 3, 9 };
static const uint32_t SMA_OFF_MSLUG3[64] = {
    0x000000, 0x020000, 0x040000, 0x060000,   // 00
    0x070000, 0x090000, 0x0b0000, 0x0d0000,   // 04
    0x0e0000, 0x0f0000, 0x120000, 0x130000,   // 08
    0x140000, 0x150000, 0x180000, 0x190000,   // 12
    0x1a0000, 0x1b0000, 0x1e0000, 0x1f0000,   // 16
    0x200000, 0x210000, 0x240000, 0x250000,   // 20
    0x260000, 0x270000, 0x2a0000, 0x2b0000,   // 24
    0x2c0000, 0x2d0000, 0x300000, 0x310000,   // 28
    0x320000, 0x330000, 0x360000, 0x370000,   // 32
    0x380000, 0x390000, 0x3c0000, 0x3d0000,   // 36
    0x400000, 0x410000, 0x440000, 0x450000,   // 40
    0x460000, 0x470000, 0x4a0000, 0x4b0000,   // 44
    0x4c0000,                                 // 48 (le altre non sono usate)
};

static const NgGame NG_GAMES[] = {
    // Metal Slug: 26,25 MB in tutto, ci sta comodo in PSRAM.
    { "mslug",  0x200000, 0x1000000, 0x800000, 0x20000, 0x20000,
      0x4952089B, 0x2F55958D, 0x470385AC, 0x597EAA92, 0xC28B3253, 0x14CF8459,
      false, false, nullptr, nullptr, 0 },
    // ⛔ Metal Slug 2: 43,25 MB, NON entra nei 32 MB di PSRAM. I 32 MB di
    // sprite restano sulla SD e si leggono a banchi (gfx_cache), come fa
    // gngeo sull'ESP32 e come gia' fa 1944 in questo stesso firmware.
    { "mslug2", 0x300000, 0x2000000, 0x800000, 0x20000, 0x20000,
      0x5E8C6AA0, 0xF3D32F0F, 0xDC5BDC85, 0xBFA110B6, 0x94520EBD, 0xD19E4594,
      true,  false, nullptr, nullptr, 0 },
    // Art of Fighting 2 (SNK 1994, NGH-056, set `aof2`): 23,28 MB — MENO di
    // Metal Slug 1, quindi tutto in PSRAM come lui, niente cache da SD.
    // ⭐ p.bin e' 2 MB perche' la regione del .drv e' 0x200000, ma il programma
    // vero e' 1 MB solo: il secondo MB e' zeri e il gioco non lo legge mai (non
    // fa bank switch). E' esattamente cio' che fa gngeo, non una scelta nostra.
    // ADPCM-A 5 MB, ADPCM-B assente (romsize[4]=0) come nei Metal Slug.
    // ROM NON cifrate: verificato sui dati (vettori 10 00 00 F3 C0 00 02 04 =
    // SSP 0x0010F300 / PC 0x00C00402, s1 col 27,3% di byte a zero, m1 che parte
    // col solito stub SNK `F3 C3 B0 00`). Nessun CMC42/CMC50 da applicare.
    { "aof2",   0x200000, 0x1000000, 0x500000, 0x20000, 0x20000,
      0xDD04D1FC, 0x8B02638E, 0x77BF75B4, 0x5F587FB2, 0xF27E9D52, 0xD28AD285,
      false, false, nullptr, nullptr, 0 },
    // Sonic Wings 2 / Aero Fighters 2 (Video System 1994, NGH-075, set
    // `sonicwi2`): **13,27 MB**, il piu' leggero dei quattro — meta' degli
    // sprite di Art of Fighting 2 (8 MB = 65.536 tile) e 3 MB di ADPCM-A.
    // Tutto in PSRAM, niente cache da SD.
    // ⚠️ P-ROM da 2 MB con le DUE META' SCAMBIATE, come Metal Slug 1 (il .drv
    // dice src 0x000000 -> dest 0x100000 e viceversa): per questo il CRC di
    // p.bin non e' quello di 075-p1.
    // ROM NON cifrate: vettori `10 00 00 F3 C0 00 02 04` = SSP 0x0010F300 /
    // PC 0x00C00402 come gli altri, s1 col 46% di byte a zero.
    { "sonicwi2", 0x200000, 0x800000, 0x300000, 0x20000, 0x20000,
      0x346C9B58, 0xC9EEC367, 0xCF439D64, 0x12E375C8, 0xBB828DF1, 0x310843E1,
      false, false, nullptr, nullptr, 0 },
    // ---- Metal Slug 3 (SNK 2000, NGH-2560, set `mslug3`) -------------------
    // Il piu' pesante del gruppo e l'unico CIFRATO: 90,13 MB sulla SD contro i
    // 43 di Metal Slug 2. Le tre protezioni sono gia' sciolte dal converter
    // (CMC42 sulla grafica con chiave 0xAD, fix ricavata dalla C-ROM, P-ROM
    // descramblata dall'SMA); a runtime restano solo il BANK SWITCH dell'SMA e
    // il FIX A BANCHI, qui sotto.
    //   sprite  64 MB = 524.288 tile (15,3% invisibili)  -> cache da SD
    //   ADPCM-A 16 MB                                     -> cache da SD
    //   P-ROM    9 MB (0xC0000 di parte fissa + 256 KB di SMA + 8 MB bancati)
    //   fix e M1 512 KB ciascuno, NON 128 come tutti gli altri
    // ⚠️ 64+16 MB non entrano nei 32 di PSRAM in nessun modo: e' l'unico set
    //    che tiene DUE cache da SD. Vedi NG_SPR_CACHE / NG_PCM_CACHE.
    { "mslug3", 0x900000, 0x4000000, 0x1000000, 0x80000, 0x80000,
      0xD015D8AD, 0x2628D663, 0xABC863AC, 0xC66F744D, 0xEAEEC116, 0x644B999C,
      true,  true,  SMA_SCR_MSLUG3, SMA_OFF_MSLUG3, 1 },
    // ---- Metal Slug 4 (Mega/Playmore 2002, NGH-263, set `mslug4`) ----------
    // 69,72 MB sulla SD. Cifrato come Metal Slug 3 ma con protezioni DIVERSE,
    // tutte gia' sciolte dal converter:
    //   grafica  CMC50 con chiave 0x31   (Metal Slug 3 e' CMC42 con 0xAD)
    //   fix      ricavata dalla C-ROM    (come tutti i set CMC)
    //   M1       CIFRATO: sta nella regione 2 del .drv, non nella 1, e si
    //            ottiene con cmc50_m1_decrypt. Senza, il gioco sarebbe MUTO.
    //   campioni NEO-PCM2 (blocchi da 8 byte con le word permutate)
    //   P-ROM    IN CHIARO: niente SMA -> nessun bank switch speciale
    // ⚠️ La C-ROM e' 48 MB = 0x3000000, che NON e' potenza di due: e' il caso
    //    speciale del clamp nella decrittazione (vedi romconv_neogeo.py).
    //   sprite  48 MB = 393.216 tile (6,2% invisibili) -> cache da SD
    //   ADPCM-A 16 MB                                  -> cache da SD
    // ⚠️ i campioni vanno in cache come Metal Slug 3: da soli sarebbero 16 MB
    //    che, con i 16 della cache sprite e i 5 di programma, sforerebbero i 32
    //    di PSRAM. Con le due cache si sta sui ~26 MB, meno di Metal Slug 3.
    { "mslug4", 0x500000, 0x3000000, 0x1000000, 0x80000, 0x20000,
      0xC6DBDFF1, 0x1EAA05E0, 0x6D9B4F2C, 0x5A668BBC, 0xEF5DB532, 0x3BF11F09,
      true,  true,  nullptr, nullptr, 1, false },
    // ---- Metal Slug 5 (Playmore 2003, NGH-268, set `mslug5`) ---------------
    // 88,75 MB sulla SD: il piu' grosso del gruppo. Famiglia **NEO-PVC**, che
    // porta DUE cose che gli altri non hanno:
    //   P-ROM    8 MB **cifrata** (mslug5_decrypt_68k) e, nel .drv, assemblata
    //            INTERLACCIATA a word (p1 a dest 0x0, p2 a dest 0x2): le fa
    //            entrambe il converter. Il 68000 la vede in chiaro.
    //   PVC      protezione a RUNTIME: 8 KB di RAM di cartuccia a 0x2FE000 con
    //            pack/unpack dei colori e un bank switch tutto suo. E' qui
    //            sotto (ng_pvc_*), perche' gngeo non ce l'ha.
    //   campioni NEO-PCM2 variante **swap** (non snk_1999 come Metal Slug 4)
    //   grafica  CMC50 con chiave 0x19 · M1 cifrato nella regione 2 · fix
    //            ricavata dalla C-ROM · fix_bank_type 1 (init_mslug5)
    // ⚠️ DUE CACHE da SD come Metal Slug 3 e 4: 64 MB di sprite e 16 di campioni
    //    non entrano nei 32 di PSRAM nemmeno da soli.
    { "mslug5", 0x800000, 0x4000000, 0x1000000, 0x20000, 0x80000,
      0x3B0C2E7D, 0x64952683, 0x396C6768, 0x7A57E410, 0x39F3CBBA, 0x4182838B,
      true,  true,  nullptr, nullptr, 1, true },
    // ---- Blazing Star (Yumekobo 1998, NGH-239, set `blazstar`) -------------
    // 43,31 MB: la stessa taglia di Metal Slug 2, quindi la STESSA scelta —
    // sprite (32 MB) a banchi dalla SD, campioni (8 MB) in PSRAM.
    // ⭐ Set **NON cifrato**, e non e' una supposizione: i tre oracoli del
    //    progetto tornano tutti. Vettori del 68000 `10 00 00 F3 C0 00 02 04` =
    //    SSP 0x0010F300 / PC 0x00C00402 come gli altri set in chiaro; `m.bin`
    //    comincia con lo stub SNK **F3 C3 D0 00**; `s.bin` ha il **42%** di byte
    //    a zero (una fix cifrata sta sotto il 5%). Niente CMC, niente SMA,
    //    niente PCM2: il converter non applica nessuna decrittazione.
    // ⚠️ P-ROM da 3 MB in due pezzi ACCODATI (p1 a 0x000000, p2 a 0x100000):
    //    niente scambio di meta' e niente interlacciamento — il .drv e' pulito.
    { "blazstar", 0x300000, 0x2000000, 0x800000, 0x20000, 0x20000,
      0x635B1487, 0xD56CB498, 0x392D1B3A, 0xC179C26C, 0xD31A3AEA, 0x79544C10,
      true,  false, nullptr, nullptr, 0, false },
    // ---- Puzzle Bobble / Bust-A-Move (Taito 1994, NGH-083, set `pbobblen`) --
    // **9,76 MB: il piu' leggero di tutti** (Aero Fighters 2 ne fa 13,27) —
    // tutto in PSRAM, nessuna cache da SD.
    // ⭐ Set NON cifrato, provato con i tre oracoli: vettori `10 00 00 F3
    //    C0 00 02 04`, `m.bin` con lo stub SNK **F3 C3 D0 00**, `s.bin` col
    //    **49,8%** di byte a zero.
    // ⚠️ p.bin e' 1 MB perche' la regione del .drv e' 0x100000, ma il programma
    //    vero e' **512 KB**: la seconda meta' e' tutta a zero (verificato) e il
    //    gioco non la legge mai, perche' non fa bank switch. E' esattamente il
    //    caso gia' visto con Art of Fighting 2, ed e' cio' che fa gngeo.
    // ⚠️ Sprite in TRE coppie di misura DIVERSA (2+2+1 MB): il ciclo che le
    //    interlaccia le appaia per `dest`, quindi regge — ma e' il primo set del
    //    gruppo che non ha coppie tutte uguali.
    { "pbobblen", 0x100000, 0x500000, 0x380000, 0x20000, 0x20000,
      0x1C89D23E, 0x9CAAE538, 0x0F073E89, 0xFFF8FFED, 0xF424368A, 0xF864513F,
      false, false, nullptr, nullptr, 0, false },
    // ---- Metal Slug X (SNK 1999, NGH-2500, set `mslugx`) -------------------
    // 63,34 MB sulla SD. ⭐ Set **NON cifrato**, e i tre oracoli del progetto
    // tornano tutti: vettori del 68000 `10 00 00 F3 C0 00 02 04` = SSP
    // 0x0010F300 / PC 0x00C00402, `m.bin` che comincia con 0xF3 (DI), `s.bin`
    // col **48,7%** di byte a zero (una fix cifrata sta sotto il 5%).
    // Niente CMC, niente SMA, niente PCM2: il converter non decifra nulla.
    //   P-ROM   5 MB in due pezzi ACCODATI (p1 a 0, p2 a 0x100000): bank switch
    //           NORMALE a 0x2FFFF0, 4 banchi utili sui 4 MB della p2.
    //   sprite 48 MB = 393.216 tile (solo lo 0,2% invisibile) -> cache da SD
    //   ADPCM-A 10 MB                                          -> cache da SD
    //   S1 / M1 128 KB, fix layer NON a banchi (fix_bank_type 0)
    // ⚠️ DUE cache come Metal Slug 3/4: con i campioni in PSRAM resterebbero
    //    5 (p) + 10 (v) = 15 MB occupati e alla cache sprite ne avanzerebbero
    //    ~16 su 32 di PSRAM, cioe' il limite esatto — troppo tirato. Con la
    //    cache ADPCM si sta sui 25 MB, come Metal Slug 4.
    // ⛔ L'unica cosa che questo set ha in piu' e' la PROTEZIONE del chip
    //    ALTERA a 0x2FFFE0 (ng_mslugx_*): ultimo campo della riga.
    { "mslugx", 0x500000, 0x3000000, 0xA00000, 0x20000, 0x20000,
      0x5E92F38B, 0xFB6F441D, 0x5A4B0D88, 0xB8AA2BA5, 0xFD42A842, 0x3A0D8E6A,
      true,  true,  nullptr, nullptr, 0, false, true },
    // ---- "Metal Slug 6" (BOOTLEG di Metal Slug 3, set `mslug3b6`) -----------
    // ⚠️ Il vero Metal Slug 6 e' un gioco Atomiswave: questo e' l'hack che gira
    // su cartuccia Metal Slug 3, ed e' quello che MAME chiama `mslug3b6`.
    // ⭐ E' un CLONE: nel suo zip ci sono solo le due P-ROM e la S1, tutto il
    // resto (64 MB di sprite, 16 di campioni, l'M1) viene da `mslug3.zip`. Si
    // vede nei CRC: **c.ctile, c.cusage, m.bin e v.bin sono IDENTICI a quelli
    // di Metal Slug 3** qui sopra — un controllo incrociato gratis.
    // Differenze rispetto al parent, tutte gia' sciolte dal converter:
    //   P-ROM   5 MB **IN CHIARO**: il bootleg ha tolto l'SMA, quindi niente
    //           bank switch speciale (bksw = nullptr) e nessun fix a banchi.
    //   fix     la S1 **esiste come file** (128 KB, non 512 come mslug3) e va
    //           solo srotolata: sx_decrypt tipo 2 di MAME, un bitswap per byte.
    //           NON si ricava dalla C-ROM come nei set CMC.
    //   grafica CMC42 con la chiave di Metal Slug 3 (0xAD), le C-ROM sono le sue.
    // ⚠️ 85,75 MB: DUE CACHE da SD come Metal Slug 3 (64 di sprite + 16 di
    //    campioni non entrano nei 32 MB di PSRAM nemmeno da soli).
    { "mslug3b6", 0x500000, 0x4000000, 0x1000000, 0x20000, 0x80000,
      0xDCE39F91, 0x39F1A271, 0xABC863AC, 0xC66F744D, 0xEAEEC116, 0x644B999C,
      true,  true,  nullptr, nullptr, 0, false, false },
    // ---- View Point (Sammy/Aicom 1992, NGH-051, set `viewpoin`) ------------
    // **11,26 MB: il secondo piu' leggero dopo Puzzle Bobble** — tutto in
    // PSRAM, nessuna cache da SD.
    // ⭐ Set NON cifrato, provato con i tre oracoli: vettori `10 00 00 F3 C0 00
    //    02 04` (= SSP 0x0010F300 / PC 0x00C00402 a word scambiate), `m.bin`
    //    con lo stub SNK **F3 C3 D0 00**, `s.bin` col **9,7%** di byte a zero
    //    (una fix cifrata sta sotto il 5%). Niente CMC, niente SMA, niente PCM2.
    // ⛔⛔⛔ LA SUA PARTICOLARITA' STA NELLE C-ROM, ed e' la prima volta che
    //    capita qui: i due file da 2 MB **non riempiono la regione da 6 MB in
    //    modo continuo**, ognuno si divide in DUE pezzi da 1 MB che vanno a
    //    0x000000 e a 0x400000 (`ROM_LOAD16_BYTE` + `ROM_CONTINUE`). In mezzo
    //    restano **2 MB di ZERI**, ed e' giusto cosi': MAME fa lo stesso.
    //    ⭐ Il conto lo conferma da solo: 16.398 tile invisibili su 49.152, e
    //    2 MB / 128 byte per tile fa esattamente 16.384 — il buco.
    //    ⚠️ Nel .drv di gngeo il secondo pezzo ha `src 0x200000`, che su un file
    //    di 0x200000 byte sarebbe la FINE: quel numero e' in byte di REGIONE
    //    interlacciata, cioe' il doppio dell'offset nel file. Il converter ora
    //    lo divide per due, e la fonte che lo dice e' il `ROM_CONTINUE` di MAME.
    { "viewpoin", 0x100000, 0x600000, 0x400000, 0x20000, 0x20000,
      0x17AA899D, 0x9FEA5758, 0xCA03486D, 0x1B680250, 0x8E69F29A, 0x77F9135D,
      false, false, nullptr, nullptr, 0, false, false },
};
#define NG_NGAMES ((int)(sizeof(NG_GAMES) / sizeof(NG_GAMES[0])))
static const NgGame *G = &NG_GAMES[0];     // gioco scelto dal menu

#define PROM_SZ    (G->prom_sz)
#define CTILE_SZ   (G->ctile_sz)
#define VROM_SZ    (G->vrom_sz)
// .cusage: 4 byte di magic + 2 bit per tile (16 tile per dword)
#define CUSAGE_SZ  (4 + ((CTILE_SZ >> 7) >> 4) * 4)

// ---- cache degli sprite da SD ---------------------------------------------
// Banchi da 4096 byte = 32 tile: un tile (128 byte) non sta MAI a cavallo di
// due banchi. Tetto 12 MB come RetroESP32-P4; gfx_cache_init dimezza da solo
// se la PSRAM non basta.
#define NG_SPR_BANK   4096
#define NG_SPR_SHIFT  12                   // log2(NG_SPR_BANK): shift, non divisione
// ⭐ 16 MB invece di 12: ogni miss e' una LETTURA DA SD, ed e' l'unico costo che
// Metal Slug 1 non paga (lui tiene i 16 MB di sprite tutti in PSRAM). Si passa
// dal 38% al 50% di sprite residenti. Il bilancio regge: mslug2 con 12 MB di
// cache usa ~24,4 MB di PSRAM, mslug ne usa ~27,4 e gira. Se non entrasse,
// gfx_cache_init scende da sola per gradi.
#define NG_SPR_CACHE  (16 * 1024 * 1024)
static GfxCache spr_cache;
static bool     spr_cache_on = false;

// ---- cache dei CAMPIONI ADPCM da SD ---------------------------------------
// Serve solo a Metal Slug 3: 16 MB di v.bin PIU' 9 MB di programma non
// lasciano alla cache degli sprite abbastanza spazio da reggere gli fps (su 64
// MB di grafica resterebbe residente il 7%). Con i campioni sulla SD la cache
// sprite torna a 16 MB, cioe' il 25%.
// ⭐ Costa pochissimo: l'ADPCM-A si legge in SEQUENZA, un byte ogni due
// campioni per canale — a 18,5 kHz un banco da 4 KB dura circa mezzo secondo,
// quindi si parla di una decina di letture da SD al secondo, non per frame.
// La cache e' la stessa `gfx_cache` gia' usata per gli sprite e per 1944.
#define NG_PCM_BANK   4096
#define NG_PCM_SHIFT  12
#define NG_PCM_CACHE  (4 * 1024 * 1024)
static GfxCache pcm_cache;
static bool     pcm_cache_on = false;
// memo dell'ultimo banco chiesto (vedi draw_sprite_tile)
static uint32_t       ng_last_bank = 0xFFFFFFFFu;
static const uint8_t *ng_last_ptr  = nullptr;
#define RAM_SZ      0x010000
#define VRAM_SZ     0x020000
#define SRAM_SZ     0x010000
#define PALRAM_SZ   0x004000         // 2 banchi da 0x2000
#define FIXUSE_B_SZ (FIXBIOS_SZ >> 5)   // un byte per tile: BIOS, sempre 4096
#define FIXUSE_G_SZ (FIXROM_SZ  >> 5)   // gioco: 4096, oppure 16384 su mslug3
#define VECTOR_SZ   0x80

#define M68K_JUMP_SIZE (0x10000 * sizeof(void *))
#define M68K_CYC_SIZE  (5 * 0x10000)

// tutto a runtime: in questo binario convivono 9 emulatori, un array statico
// occuperebbe RAM anche quando gira un altro gioco
static uint8_t  *prom = nullptr, *bios = nullptr;
static uint8_t  *fix_bios = nullptr, *fix_game = nullptr;
static uint8_t  *gfx = nullptr;              // la .ctile: sprite gia' convertiti
static uint8_t  *cusage_raw = nullptr;
static const uint32_t *tile_usage = nullptr; // dentro cusage_raw, dopo il magic
static uint8_t  *ram = nullptr, *vram = nullptr, *sram = nullptr;
static uint16_t *palram = nullptr;
static uint16_t *pal_lut = nullptr;          // LUT palette->RGB565 (vedi piu' avanti)
static inline void ng_pal_touch(int bank, int idx);   // usata dalle scritture, definita dopo
static uint8_t  *fix_usage_b = nullptr, *fix_usage_g = nullptr;
static uint8_t  *game_vector = nullptr;      // i vettori originali del gioco
static void     *m68k_jump = nullptr, *m68k_cyc = nullptr;
#if NG_LOAD_AUDIO_ROMS
static uint8_t  *mrom = nullptr;             // m.bin: programma del Z80 sonoro
static uint8_t  *vrom = nullptr;             // v.bin: campioni ADPCM-A (8 MB)
#endif

// ---- registri video / stato macchina (nomi e valori iniziali dell'harness) --
static uint16_t vptr = 0, rbuf = 0;
static int16_t  vmodulo = 1;                 // ⭐ video.c:1118 — con 0 la VRAM non avanza
static uint32_t bank_base = 0x100000;
// RAM di cartuccia della protezione NEO-PVC: 0x1000 word a 0x2FE000-0x2FFFFF.
// Allocata solo per i giochi che ce l'hanno (G->pvc); per gli altri resta NULL
// e nessuno dei controlli qui sotto costa niente.
static uint16_t *pvc_ram = nullptr;
#define PVC_WORDS 0x1000
static int      pal_bank = 0;
static int      fix_from_bios = 1;           // 0x3a000b/0x3a001b commutano fix e palette
static int      sram_lock = 0;
static int      cur_line = 0, frame_cnt = 0, anim_div = 0;

// ---- PERCHE' QUI NON C'E' IL WATCHDOG (2026-07-31) -------------------------
// ⛔ Provato e RIMOSSO: un watchdog che resetta dopo 8 frame senza scritture a
// $300001 (gngeo emu.c:788-794) sul PC si comporta benissimo — Metal Slug 2
// supera la protezione con UN solo reset e Metal Slug 1 non ne fa nessuno in
// 1200 frame — ma **sul device resetta in ciclo ENTRAMBI i giochi**.
// La causa della differenza non e' stata dimostrata, quindi non si tiene.
// ⭐ La strada giusta e' un'altra ed e' piu' fedele all'hardware: sul NeoGeo la
// backup RAM e' TAMPONATA A BATTERIA, quindi non e' mai "il primo avvio". Era
// quello a far scattare la protezione (NeoGeo Dev Wiki, Slot check security:
// al primo avvio il gioco forza un reset del watchdog e, se non arriva, mostra
// "ORIGINAL SNK BOARDS ONLY" e si blocca). Si carica dalla SD una backup RAM
// gia' "vissuta" e il gioco parte senza alcun reset: vedi sram.bin in ng_task.
static int      fc_speed = 8, irq2control = 0, anim_disabled = 0;

// ---- ingressi (attivi BASSI), aggiornati una volta per frame ---------------
static uint8_t  in_p1    = 0xFF;             // $300000: UP DOWN LEFT RIGHT A B C D
static uint8_t  in_start = 0xFF;             // $380000: bit0-3 START/SELECT
static uint8_t  in_coin  = 0x3F;             // $320001: bit0 = COIN1

// ---- video / PPA ----------------------------------------------------------
static uint16_t *fb = nullptr;               // 352x256 RGB565 (render nativo)
static uint16_t *gamebuf = nullptr;          // solo se il PPA non scrive diretto
static size_t   fb_sz = 0, gb_sz = 0;
#if NG_HAS_PPA                               // il tipo esiste solo con driver/ppa.h
static ppa_client_handle_t ppa = nullptr;
// ⚡⚡ PPA NON BLOCCANTE (2026-09-20). Prima era bloccante: il core restava
// fermo ad aspettare l'acceleratore, e l'overlay sul cabinato ha detto quanto
// costava — **SCA 6,7 ms su 16,9 di budget**, piu' del render (5,6) e quasi
// TRE VOLTE l'emulazione (2,4). Con quei numeri il PICCO arrivava a 18,1 ms,
// cioe' sopra il quadro: si perdevano quadri, e su un gioco che alterna gli
// sprite un quadro perso E' il lampeggio ([[feedback_flicker_intenzionale_60hz]]).
// ⭐ Non e' una trovata nuova: e' lo schema che opwolf, cabal, toki, shinobi e
// rbisland usano gia' su questa console ([[feedback_porta_non_riprogettare]]).
// ⚠️ Il prezzo e' una regola di sequenza: finche' il PPA non ha finito, `fb`
// NON si tocca, perche' lo sta LEGGENDO. Di qui `ng_ppa_attendi()` prima del
// render.
static SemaphoreHandle_t ppa_fatto = nullptr;
static volatile bool     ppa_in_corso = false;
static bool              ppa_async = false;

static bool IRAM_ATTR ng_ppa_done(ppa_client_handle_t c, ppa_event_data_t *d, void *ud)
{
    (void)c; (void)d;
    BaseType_t sveglia = pdFALSE;
    xSemaphoreGiveFromISR((SemaphoreHandle_t)ud, &sveglia);
    return sveglia == pdTRUE;
}

static void ng_ppa_attendi(void)
{
    if (!ppa_in_corso) return;
    xSemaphoreTake(ppa_fatto, pdMS_TO_TICKS(100));
    ppa_in_corso = false;
}
#else
static inline void ng_ppa_attendi(void) {}
#endif
static bool     ppa_ok = false;
static bool     ppa_direct = false;          // il PPA ha scritto nel pannello
static bool     ng_sw_scaled = false;        // gamebuf riempito dalla CPU?
static void    *panel_fb = nullptr;

// ============================================================ allocazione
// Preferisce la RAM INTERNA (il render legge VRAM e palette a ogni pixel) ma
// solo finche' ne resta abbastanza per il resto del sistema: stack, driver DSI,
// buffer del bridge. Sotto la riserva si passa alla PSRAM senza far fallire
// nulla. L'ordine delle chiamate e' l'ordine di priorita'.
#define NG_INT_RESERVE (96 * 1024)

static void *ng_alloc(size_t n, bool prefer_internal)
{
    void *p = nullptr;
    if (prefer_internal &&
        heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > n + NG_INT_RESERVE)
        p = heap_caps_calloc(1, n, MALLOC_CAP_INTERNAL);
    if (!p) p = heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM);
    return p;
}

// ============================================================ calendario
// read_neo_control() — memory.c:85-121:
//   (scan << 7) | (conf.pal << 3) | (frame_counter & 7),  scan = linea + 0xF8
static uint16_t neo_control(void)
{
    const int scan = cur_line + 0xF8;
    return (uint16_t)((scan << 7) | (frame_cnt & 0x0007));
}

// ---- il latch del sonoro, visto dal lato 68000 -----------------------------
// Le definizioni stanno nella sezione "suono", piu' in basso: qui servono solo
// al bus. Con l'audio spento valgono i due valori inerti di gngeo con
// `conf.sound == 0` (memory.c:453: la lettura pari e' la costante 0x01).
#if NG_AUDIO
static inline uint8_t ng_sound_result(void);
static inline void    ng_sound_command(uint8_t code);
#else
static inline uint8_t ng_sound_result(void) { return 0x01; }
static inline void    ng_sound_command(uint8_t code) { (void)code; }
#endif

// ============================================================ bus del 68000
// Mappa per pagina (addr>>16), da musashi_interf.c di gngeo. COPIATA
// DALL'HARNESS: le uniche aggiunte sono i tre registri di ingresso.
static long r_io = 0, w_video = 0, w_pal = 0, w_ram = 0;

// ============================================================ NEO-PVC
// Protezione della famiglia mslug5 / svc / kof2003. Il gioco ci parla
// attraverso 8 KB di RAM sulla cartuccia, mappati a **0x2FE000-0x2FFFFF**:
// scrive dei parametri in certe celle e ne rilegge il risultato dalle celle
// accanto. Tre servizi, tutti dentro protection_w():
//   0xff0        converte un colore NeoGeo "impacchettato" nei suoi componenti
//   0xff4/0xff5  fa l'operazione inversa
//   0xff8/0xff9  BANK SWITCH della finestra 0x200000-0x2FFFFF
//
// ⛔ NON e' il bank switch dell'SMA di Metal Slug 3, che sta qualche riga piu'
//    giu': li' il valore scritto e' un INDICE coi bit mescolati da rimettere in
//    ordine e da cercare in una tabella; qui e' un INDIRIZZO assoluto, e la
//    lettura ha per giunta un effetto collaterale (rimette a posto due celle).
//    Confonderli farebbe eseguire al 68000 il megabyte sbagliato.
//
// ⭐ Trascritte da MAME src/devices/bus/neogeo/prot_pvc.cpp. gngeo NON le ha
//    (in roms.c `install_pvc_protection` e' commentata), quindi qui non c'e' un
//    porting funzionante da copiare: la fonte e' MAME e basta.
static void ng_pvc_unpack_color(void)
{
    const uint16_t pen = pvc_ram[0xff0];
    const uint8_t b = (uint8_t)(((pen & 0x000f) << 1) | ((pen & 0x1000) >> 12));
    const uint8_t g = (uint8_t)(((pen & 0x00f0) >> 3) | ((pen & 0x2000) >> 13));
    const uint8_t r = (uint8_t)(((pen & 0x0f00) >> 7) | ((pen & 0x4000) >> 14));
    const uint8_t s = (uint8_t)((pen & 0x8000) >> 15);
    pvc_ram[0xff1] = (uint16_t)((g << 8) | b);
    pvc_ram[0xff2] = (uint16_t)((s << 8) | r);
}

static void ng_pvc_pack_color(void)
{
    const uint16_t gb = pvc_ram[0xff4];
    const uint16_t sr = pvc_ram[0xff5];
    pvc_ram[0xff6] = (uint16_t)(((gb & 0x001e) >>  1) | ((gb & 0x1e00) >>  5) |
                                ((sr & 0x001e) <<  7) | ((gb & 0x0001) << 12) |
                                ((gb & 0x0100) <<  5) | ((sr & 0x0001) << 14) |
                                ((sr & 0x0100) <<  7));
}

// get_bank_base() di MAME: legge l'indirizzo dalle due celle, poi le RIMETTE A
// POSTO — l'effetto collaterale fa parte del protocollo, non e' pulizia.
static void ng_pvc_bankswitch(void)
{
    uint32_t b = (uint32_t)((pvc_ram[0xff8] >> 8) | (pvc_ram[0xff9] << 8));
    pvc_ram[0xff8] = (uint16_t)((pvc_ram[0xff8] & 0xfe00) | 0x00a0);
    pvc_ram[0xff9] &= 0x7fff;
    b += 0x100000;
    /* ⚠️ rete di sicurezza come per gli altri set: la finestra bancata e' di
       1 MB, quindi l'ultimo byte letto e' b + 0xFFFFF e deve stare dentro la
       p.bin. Senza, un valore sporco leggerebbe fuori dal buffer. */
    if (b + 0x100000 > PROM_SZ) b = 0x100000;
    bank_base = b;
}

// Vero se l'indirizzo cade nella finestra della RAM di cartuccia.
static inline bool ng_pvc_hit(unsigned int a)
{
    return pvc_ram && ((a & 0xFFFFFF) >= 0x2FE000) && ((a & 0xFFFFFF) <= 0x2FFFFF);
}

// offset in WORD dentro la RAM di cartuccia (e' cosi' che MAME indicizza)
static inline unsigned ng_pvc_off(unsigned int a) { return ((a & 0x1FFF) >> 1); }

// Parte comune di protection_w: scrive la word e fa scattare i tre servizi.
static void ng_pvc_store(unsigned off, uint16_t val)
{
    pvc_ram[off] = val;
    if (off == 0xff0)                     ng_pvc_unpack_color();
    else if (off >= 0xff4 && off <= 0xff5) ng_pvc_pack_color();
    else if (off >= 0xff8)                 ng_pvc_bankswitch();
}

// ---- MSLUGX: la protezione di Metal Slug X ---------------------------------
// Scheda NEO-MVS PROGEOP (1999.2.2), chip ALTERA EPM7128SQC100-15 legato alla
// 250-P1. Sta nella finestra **0x2FFFE0-0x2FFFEF** (MAME neogeo.cpp:1439-1440,
// case NEOGEO_MSLUGX): le scritture compongono un COMANDO, e ogni lettura
// restituisce **un solo BIT**, preso da un blocco di 0x1000 byte che sta nella
// P-ROM a 0xDEDD2. Il gioco lo usa come "firma": se i bit non tornano si ferma.
//
// ⛔ gngeo NON la emula: nella tabella di roms.c la voce {"mslugx",init_mslugx}
//    e' COMMENTATA, e quella init_mslugx non e' nemmeno un'emulazione — cerca
//    nel programma la sequenza `andi.w #1,D3 / bne` e ci scrive sopra dei NOP,
//    cioe' BUCA il controllo. Qui si e' scelto di emulare il chip: la fonte e'
//    MAME src/devices/bus/neogeo/prot_mslugx.cpp, trascritta riga per riga.
//
// ⭐ Le due letture passano da ng_r8/ng_r16, cioe' dagli stessi accessi del bus
//    del 68000 — e' quello che fa MAME con space.read_byte()/read_word(), e
//    cosi' ci si porta dietro gratis la convenzione little-endian nativa di
//    gngeo (byte = indirizzo XOR 1). Riscrivere gli accessi a mano qui sarebbe
//    la solita seconda copia che si da' ragione da sola.
static unsigned int ng_r8(unsigned int a);
static unsigned int ng_r16(unsigned int a);

static int      mslugx_prot    = 0;   // acceso in ng_task solo per questo set
static uint16_t mslugx_counter = 0;   // m_counter di MAME (uint16_t)
static uint16_t mslugx_command = 0;   // m_command

static inline bool ng_mslugx_hit(unsigned int a)
{
    return mslugx_prot && ((a & 0xFFFFFF) >= 0x2FFFE0) && ((a & 0xFFFFFF) <= 0x2FFFEF);
}

// protection_w(). `offset` in MAME e' l'indice in WORD dentro la finestra,
// quindi i suoi `case 0x2/2` qui diventano (a & 0xF) >> 1.
static void ng_mslugx_w(unsigned int a, uint16_t d)
{
    switch ((a & 0xF) >> 1) {
    case 0x0 / 2:  mslugx_command = 0; break;              /* start new read? */
    case 0x2 / 2:                                          /* comando: pulsato */
    case 0x4 / 2:  mslugx_command |= d; break;             /*   col dato, poi 0 */
    case 0x6 / 2:  break;                                  /* finished? */
    case 0xa / 2:  mslugx_counter = 0; mslugx_command = 0; break;   /* init? */
    default:       break;
    }
}

// protection_r(): un BIT per lettura. I due comandi sono quelli veri del gioco.
static uint16_t ng_mslugx_r(void)
{
    uint16_t res = 0;
    switch (mslugx_command) {
    case 0x0001:                    /* $3bdc(?) e $3c30 — registro D7 */
        res = (uint16_t)((ng_r8(0xdedd2 + ((mslugx_counter >> 3) & 0xfff))
                          >> (~mslugx_counter & 0x07)) & 1);
        mslugx_counter++;
        break;
    case 0x0fff: {                  /* tutti gli altri accessi — registro D2 */
        /* il selettore sta in RAM a 0x10F00A; il -1 e' di MAME, che ci mette
           accanto un "How should this be calculated?": e' comunque cio' che il
           gioco si aspetta, e non si inventa una formula diversa. */
        const int32_t select = (int32_t)ng_r16(0x10f00a) - 1;
        res = (uint16_t)((ng_r8(0xdedd2 + ((select >> 3) & 0x0fff))
                          >> (~select & 0x07)) & 1);
        break; }
    default: break;
    }
    return res;
}

static unsigned int ng_r8(unsigned int a)
{
    unsigned int pg = (a >> 16) & 0xFF;
    if (pg <= 0x0F) return prom[(a & 0xFFFFF) ^ 1];
    if (pg == 0x10) return ram[(a & 0xFFFF) ^ 1];
    /* ⚠️ PRIMA della finestra bancata: la RAM di cartuccia PVC sta dentro la
       pagina 0x2F, quindi se la si controllasse dopo non verrebbe mai letta. */
    if (ng_pvc_hit(a)) {
        const uint16_t w = pvc_ram[ng_pvc_off(a)];
        return (a & 1) ? (w & 0xFF) : (w >> 8);   /* 68000: byte pari = alto */
    }
    /* stessa ragione: la finestra della protezione di Metal Slug X sta DENTRO
       la pagina 0x2F e va vista prima del banco. MAME installa un gestore a 16
       bit, quindi una lettura a byte prende comunque il bit e poi ne mostra la
       meta' che le tocca (il byte pari e' quello alto). */
    if (ng_mslugx_hit(a)) {
        const uint16_t w = ng_mslugx_r();
        return (a & 1) ? (w & 0xFF) : (w >> 8);
    }
    if (pg >= 0x20 && pg <= 0x2F) return prom[(bank_base + (a & 0xFFFFF)) ^ 1];
    if (pg == 0xC0 || pg == 0xC1) return bios[(a & 0x1FFFF) ^ 1];
    if (pg >= 0xD0 && pg <= 0xDF) return sram[(a & 0xFFFF) ^ 1];
    if (pg == 0x30) {
        r_io++;
        // $300000 (byte PARI: il registro sta sul byte alto del bus) = P1.
        // Il byte dispari e' il DIP switch, tutto a 1 = nessuna opzione.
        if (!(a & 1)) return in_p1;
        return ((a & 0xFFFF) == 0x0081) ? 0xBF : 0xFF;
    }
    if (pg == 0x32) {   /* memory.c:425: intern_coin ^ (TP<<6) ^ (data<<7) */
        r_io++;
        if (!(a & 1)) return ng_sound_result(); /* pari: codice risultato suono */
        // ⭐ il bit 6 (Time Pulse) e il bit 7 (dato) vengono dal calendario: se
        // restano fermi il BIOS dice CALENDAR ERROR.
        return (Uint8)(in_coin ^ (read_4990_testbit() << 6)
                               ^ (read_4990_databit() << 7));
    }
    if (pg == 0x34) { r_io++; return 0xFF; }    /* P2: nessun secondo giocatore */
    if (pg == 0x38) { r_io++; return (a & 1) ? 0xFF : in_start; }
    if (pg == 0x40) return ((uint8_t *)palram)[((pal_bank << 13) | (a & 0x1FFF)) ^ 1];
    return 0xFF;
}

static unsigned int ng_r16(unsigned int a)
{
    unsigned int pg = (a >> 16) & 0xFF;
    if (pg <= 0x0F) { const uint8_t *p = prom + (a & 0xFFFFF); return (p[1] << 8) | p[0]; }
    if (pg == 0x10) { const uint8_t *p = ram + (a & 0xFFFF);   return (p[1] << 8) | p[0]; }
    if (ng_pvc_hit(a)) return pvc_ram[ng_pvc_off(a)];   /* prima della finestra bancata */
    if (ng_mslugx_hit(a)) return ng_mslugx_r();         /* idem: sta nella pagina 0x2F */
    if (pg >= 0x20 && pg <= 0x2F) { const uint8_t *p = prom + bank_base + (a & 0xFFFFF); return (p[1] << 8) | p[0]; }
    if (pg == 0xC0 || pg == 0xC1) { const uint8_t *p = bios + (a & 0x1FFFF); return (p[1] << 8) | p[0]; }
    if (pg >= 0xD0 && pg <= 0xDF) { const uint8_t *p = sram + (a & 0xFFFF); return (p[1] << 8) | p[0]; }
    if (pg == 0x3C) {                       /* registri video */
        switch (a & 0x7) {
        case 0x0: case 0x2: return rbuf;
        case 0x4: return (uint16_t)vmodulo;
        case 0x6: return neo_control();     /* ⭐ contatore raster: senza, il
                                               BIOS resta in busy-wait */
        default:  return 0;
        }
    }
    if (pg == 0x40) { const uint8_t *p = (uint8_t *)palram + (pal_bank << 13) + (a & 0x1FFF); return (p[1] << 8) | p[0]; }
    /* ⭐⭐ musashi_interf.c:157-168: le letture WORD dell'I/O vanno ai gestori,
       non a 0xFFFF. Con 0xFFFF il BIOS leggeva bit7=1 e bit6=1 SEMPRE, cioe'
       ogni bit del calendario a 1 e il Time Pulse fermo -> CALENDAR ERROR.
       memory.c:458: word = (byte_pari << 8) | byte_dispari. */
    if (pg == 0x30 || pg == 0x32 || pg == 0x34 || pg == 0x38)
        return (ng_r8(a & ~1u) << 8) | ng_r8(a | 1u);
    return 0xFFFF;
}

static unsigned int ng_r32(unsigned int a)
{
    return (ng_r16(a) << 16) | ng_r16(a + 2);
}

static void store_video(unsigned int a, uint16_t d)
{
    w_video++;
    switch (a & 0xF) {
    case 0x0: vptr = d & 0xFFFF; rbuf = (vram[(vptr << 1) + 1] << 8) | vram[vptr << 1]; break;
    case 0x2:
        vram[vptr << 1]       = d & 0xFF;
        vram[(vptr << 1) + 1] = d >> 8;
        /* l'avanzamento del puntatore e' quello di mem68k_store_video_word */
        vptr = (vptr & 0x8000) + ((vptr + vmodulo) & 0x7FFF);
        rbuf = (vram[(vptr << 1) + 1] << 8) | vram[vptr << 1];
        break;
    case 0x4: vmodulo = (int16_t)d; break;
    case 0x6:   /* write_neo_control (memory.c:123-127) */
        fc_speed      = ((d >> 8) & 0xFF) + 1;   /* velocita' auto-animazione */
        irq2control   = d & 0xFF;
        anim_disabled = (d >> 3) & 1;            /* neogeo_v.cpp:222 */
        break;
    default: break;                          /* 0x8/0xa irq2pos, 0xc ACK IRQ */
    }
}

static void ng_w8(unsigned int a, unsigned int v)
{
    unsigned int pg = (a >> 16) & 0xFF;
    /* memory.c:679 mem68k_store_z80_byte — comando al sonoro */
    if ((a & 0xFFFFFF) == 0x320000) { ng_sound_command((uint8_t)v); return; }
    if (pg == 0x38) { write_4990_control_w(a, v); return; }  /* memory.c:666 */
    if (pg == 0x10) { ram[(a & 0xFFFF) ^ 1] = v; w_ram++; return; }
    /* NEO-PVC: scrittura di un solo byte = COMBINE_DATA con mem_mask a meta'.
       Si ricompone la word e si passa dal solito ng_pvc_store, cosi' i tre
       servizi scattano anche se il gioco scrive a byte. */
    if (ng_pvc_hit(a)) {
        const unsigned off = ng_pvc_off(a);
        const uint16_t old = pvc_ram[off];
        ng_pvc_store(off, (a & 1) ? (uint16_t)((old & 0xFF00) | (v & 0xFF))
                                  : (uint16_t)((old & 0x00FF) | ((v & 0xFF) << 8)));
        return;
    }
    /* Metal Slug X scrive il comando a WORD; questa e' solo la rete di
       sicurezza. Il dato si mette nella corsia che gli spetta, esattamente come
       farebbe il gestore a 16 bit di MAME davanti a una scrittura a byte. */
    if (ng_mslugx_hit(a)) { ng_mslugx_w(a, (uint16_t)((a & 1) ? (v & 0xFF) : ((v & 0xFF) << 8))); return; }
    if (pg >= 0xD0 && pg <= 0xDF) { sram[(a & 0xFFFF) ^ 1] = v; return; }
    if (pg == 0x40) {
        const int off = (a & 0x1FFF);
        ((uint8_t *)palram)[((pal_bank << 13) | off) ^ 1] = v;
        ng_pal_touch(pal_bank, off >> 1);        /* tiene allineata la LUT */
        w_pal++; return;
    }
    if (pg == 0x3A) {
        /* ⭐ mappa VERA (memory.c:744-794): non e' un registro a bit, e' un
           dispatch su indirizzi ESATTI dispari. 0x3A000x = modo BIOS/sistema,
           0x3A001x = modo gioco. */
        switch (a & 0xFFFF) {
        case 0x0003: memcpy(prom, bios, VECTOR_SZ); break;        /* vettori BIOS  */
        case 0x0013: memcpy(prom, game_vector, VECTOR_SZ); break; /* vettori gioco */
        case 0x000B: fix_from_bios = 1; break;               /* fix del BIOS  */
        case 0x001B: fix_from_bios = 0; break;               /* fix del gioco */
        case 0x000D: sram_lock = 1; break;
        case 0x001D: sram_lock = 0; break;
        case 0x000F: pal_bank = 1; break;                    /* palette banco 1 */
        case 0x001F: pal_bank = 0; break;                    /* palette banco 0 */
        }
        return;
    }
    if (pg == 0x2F) {                       /* memory.c:874-888 */
        if ((a & 0xFFFFFF) < 0x2FFFF0) return;      /* solo il latch a 0x2FFFF0 */
        uint32_t b = 0x100000 + ((v & 0x7) << 20);
        /* ⛔⭐ Il clamp va sulla dimensione VERA della p.bin, non su 2 MB: con
           Metal Slug 2 (3 MB) il banco 0x200000 e' legittimo e riportarlo a
           0x100000 fa eseguire al 68000 il megabyte SBAGLIATO — sprite assenti
           e schermo nero, col fix layer del BIOS ancora visibile. Era rimasta
           la costante di Metal Slug (per cui PROM_SZ vale 0x200000: nessun
           cambiamento). Anche MAME confronta con la dimensione della regione. */
        if (b >= PROM_SZ) b = 0x100000;
        bank_base = b; return;
    }
}

static void ng_w16(unsigned int a, unsigned int v)
{
    unsigned int pg = (a >> 16) & 0xFF;
    /* memory.c:709 mem68k_store_z80_word: qui il codice sta nel byte ALTO
       ("tpgolf usa la scrittura word per il suono") */
    if ((a & 0xFFFFFF) == 0x320000) { ng_sound_command((uint8_t)(v >> 8)); return; }
    if (pg == 0x38) { write_4990_control_w(a, v); return; }
    if (pg == 0x10) { ram[a & 0xFFFF] = v & 0xFF; ram[(a & 0xFFFF) + 1] = v >> 8; w_ram++; return; }
    if (pg == 0x3C) { store_video(a, v); return; }
    if (pg == 0x40) {
        const int woff = (a & 0x1FFF);
        uint8_t *p = (uint8_t *)palram + (pal_bank << 13) + woff;
        p[0] = v & 0xFF; p[1] = v >> 8;
        ng_pal_touch(pal_bank, woff >> 1);       /* tiene allineata la LUT */
        w_pal++; return;
    }
    if (pg >= 0xD0 && pg <= 0xDF) { sram[a & 0xFFFF] = v & 0xFF; sram[(a & 0xFFFF) + 1] = v >> 8; return; }
    if (pg == 0x3A) { ng_w8(a | 1, v); return; }   /* word -> registro dispari (memory.c:796) */
    /* NEO-PVC: e' la strada normale (il gioco scrive word). Sta PRIMA del ramo
       0x2F qui sotto, che altrimenti se la prenderebbe come bank switch. */
    if (ng_pvc_hit(a)) { ng_pvc_store(ng_pvc_off(a), (uint16_t)v); return; }
    /* protezione di Metal Slug X: 0x2FFFE0-0x2FFFEF. Sta PRIMA del ramo 0x2F
       (il bank switch normale resta al suo posto, a 0x2FFFF0). */
    if (ng_mslugx_hit(a)) { ng_mslugx_w(a, (uint16_t)v); return; }
    if (pg == 0x2F) {                       /* memory.c:874-888 */
        /* ⭐ SET CON SMA (Metal Slug 3): il banco NON e' un numero da 0 a 7
           scritto a 0x2FFFF0, e' un valore coi BIT MESCOLATI scritto a un
           indirizzo tutto suo (0x2FFFE4 per mslug3). Si rimettono in ordine i
           sei bit e si legge l'offset dalla tabella — mem68k_store_bk_normal_word,
           memory.c:909-920, dove la condizione e' esattamente questa:
           (addr & 0xFF) == bksw_unscramble[0]. Nessun clamp: gli offset della
           tabella arrivano a 0x4C0000 e con la finestra da 1 MB il byte piu'
           alto letto e' 0x6BFFFF, dentro i 9 MB di p.bin. */
        if (G->bksw_scr && (a & 0xFF) == G->bksw_scr[0]) {
            const uint8_t *s = G->bksw_scr;
            uint32_t d = (((v >> s[1]) & 1) << 0) | (((v >> s[2]) & 1) << 1) |
                         (((v >> s[3]) & 1) << 2) | (((v >> s[4]) & 1) << 3) |
                         (((v >> s[5]) & 1) << 4) | (((v >> s[6]) & 1) << 5);
            bank_base = 0x100000 + G->bksw_off[d & 63];
            return;
        }
        if ((a & 0xFFFFFF) < 0x2FFFF0) return;      /* solo il latch a 0x2FFFF0 */
        uint32_t b = 0x100000 + ((v & 0x7) << 20);
        /* ⛔⭐ Il clamp va sulla dimensione VERA della p.bin, non su 2 MB: con
           Metal Slug 2 (3 MB) il banco 0x200000 e' legittimo e riportarlo a
           0x100000 fa eseguire al 68000 il megabyte SBAGLIATO — sprite assenti
           e schermo nero, col fix layer del BIOS ancora visibile. Era rimasta
           la costante di Metal Slug (per cui PROM_SZ vale 0x200000: nessun
           cambiamento). Anche MAME confronta con la dimensione della regione. */
        if (b >= PROM_SZ) b = 0x100000;
        bank_base = b; return;
    }
}

static void ng_w32(unsigned int a, unsigned int v)
{
    ng_w16(a, v >> 16);
    ng_w16(a + 2, v & 0xFFFF);
}

static long n_irq = 0;
static int ng_iack(int level)
{
    (void)level;
    n_irq++;
    m68k_set_irq(0);            /* neogeo_int_ack: la linea si abbassa QUI */
    return M68K_INT_ACK_AUTOVECTOR;
}
static const M68kBus NG_BUS = { ng_r8, ng_r16, ng_r32, ng_w8, ng_w16, ng_w32, ng_iack };

// ============================================================ palette
// ⭐⭐ La conversione NeoGeo->RGB565 si fa in SCRITTURA, non in lettura.
// `pal_rgb()` era chiamata **per ogni pixel** disegnato (sprite, fix, backdrop):
// ~150.000 volte per frame, ognuna con due letture, la ricomposizione della word,
// tre estrazioni di bit e il packing. Le scritture alla palette RAM sono invece
// ~50 per frame. Precalcolando in una LUT si passa da ~2 milioni di operazioni
// per frame a un singolo accesso a tabella per pixel.
// La LUT sta in RAM INTERNA (2 banchi x 4096 voci x 2 byte = 16 KB): e' letta
// per ogni pixel, quindi e' il dato piu' caldo che ci sia.
// (Stesso schema di `bb_update_palette` in boblbobl.cpp.)
static inline uint16_t ng_pal_conv(uint16_t c)
{
    /* NeoGeo: bit 15..12 = "dark" bits di R,G,B (qui il bit basso in piu') */
    const int r = (((c >> 8) & 0xF) << 1) | ((c >> 14) & 1);
    const int g = (((c >> 4) & 0xF) << 1) | ((c >> 13) & 1);
    const int b = (( c       & 0xF) << 1) | ((c >> 12) & 1);
    return (uint16_t)(((r & 0x1F) << 11) | ((g & 0x1F) << 6) | (b & 0x1F));
}

// ricalcola UNA voce della LUT dopo una scrittura in palette RAM
static inline void ng_pal_touch(int bank, int idx)
{
    const uint8_t *p = (const uint8_t *)palram + (bank << 13) + idx * 2;
    pal_lut[(bank << 12) | idx] = ng_pal_conv((uint16_t)((p[1] << 8) | p[0]));
}

// il colore di un indice: un solo accesso, nessun calcolo
static inline uint16_t pal_rgb(int idx)
{
    return pal_lut[(pal_bank << 12) | (idx & 0xFFF)];
}

static void clear_backdrop(void)
{
    /* video.c:647: SDL_FillRect(buffer, NULL, current_pc_pal[4095]) — il fondo
       e' il BACKDROP, l'ultimo colore della palette attiva, non il nero. */
    /* due pixel per scrittura: 45.056 store invece di 90.112 (fb e' allineato) */
    const uint16_t bd = pal_rgb(4095);
    const uint32_t bd2 = ((uint32_t)bd << 16) | bd;
    // ⭐ Si riempie SOLO la finestra visibile (320x224), non tutto il quadro
    // 352x256: la scala legge da `fb + NG_VY*NG_W + NG_VX` esattamente quella
    // finestra (e il PPA usa gli stessi block_offset), quindi il bordo del
    // buffer non lo guarda nessuno. Da 45.056 a 35.840 store per frame, a
    // parita' ESATTA di immagine. Gli sprite possono scrivere fuori dalla
    // finestra (il blit clippa a 352x256): quei pixel restano li' e non
    // vengono mai letti.
    // ⚠️ NG_VX e NG_VW sono pari, quindi le righe restano allineate a 4 byte.
    for (int y = NG_VY; y < NG_VY + NG_VH; y++) {
        uint32_t *p = (uint32_t *)(fb + (size_t)y * NG_W + NG_VX);
        for (int i = 0; i < NG_VW / 2; i++) *p++ = bd2;
    }
}

// ============================================================ sprite
/* draw_screen() di video.c. Struttura in VRAM (indici word):
     SCB1  offs = count<<6   -> coppie (tileno, tileatr) della colonna
     SCB2  0x10000 + count   -> t3: zoom X (bit 8-11), zoom Y (bit 0-7)
     SCB3  0x10400 + count   -> t1: bit6 = "attaccato al precedente", bit0-5 =
                                numero di tile, bit7+ = posizione Y
     SCB4  0x10800 + count   -> t2: posizione X (bit 7+)
   ⚠️ Per gli sprite il nibble ALTO e' il pixel SINISTRO — convenzione OPPOSTA
   al fix layer (roms.c:1604: `dw |= pen << ((7-x)<<2)`). */
static inline uint16_t rd16v(unsigned off)   /* VRAM little-endian nativa */
{
    return (uint16_t)((vram[off + 1] << 8) | vram[off]);
}

// ---------------------------------------------------------------- zoom
// Tabelle trascritte VERBATIM da gngeo video.c:84-101 e 132.
// `ddaxskip[zx]` e' la maschera dei 16 pixel sorgente in ordine di
// DESTINAZIONE: ne restano accesi esattamente zx+1, e sono quelli emessi.
// ⭐ La riga 15 e' tutta di 1 e da' 16 pixel: quindi il ramo "zx==15" di gngeo
// (che salta la tabella) e' lo STESSO risultato di usare ddaxskip[15], e
// `rzx = (zx != 15) ? zx+1 : 16` si riduce a `rzx = zx + 1`.
static const uint8_t ddaxskip[16][16] = {
    { 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0 },
    { 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0 },
    { 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0 },
    { 0, 0, 1, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0 },
    { 0, 0, 1, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0 },
    { 0, 0, 1, 0, 1, 0, 1, 0, 1, 0, 0, 0, 1, 0, 1, 0 },
    { 0, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0 },
    { 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0 },
    { 1, 0, 1, 0, 1, 0, 1, 0, 1, 1, 1, 0, 1, 0, 1, 0 },
    { 1, 0, 1, 1, 1, 0, 1, 0, 1, 1, 1, 0, 1, 0, 1, 0 },
    { 1, 0, 1, 1, 1, 0, 1, 0, 1, 1, 1, 0, 1, 0, 1, 1 },
    { 1, 0, 1, 1, 1, 0, 1, 1, 1, 1, 1, 0, 1, 0, 1, 1 },
    { 1, 0, 1, 1, 1, 0, 1, 1, 1, 1, 1, 0, 1, 1, 1, 1 },
    { 1, 1, 1, 1, 1, 0, 1, 1, 1, 1, 1, 0, 1, 1, 1, 1 },
    { 1, 1, 1, 1, 1, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 },
    { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 },
};
// quante righe SORGENTE saltare prima di disegnare la riga di destinazione l.
// Senza zoom e' l'identita' (la prima riga non salta nulla).
static const uint8_t full_y_skip[16] = { 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 };
static uint8_t dda_y_skip[17];

/* video_template.h: `zx`=rzx e `zy`=yskip sono le dimensioni di DESTINAZIONE.
   - riga: `gfxdata += l_y_skip[l] << 1` avviene PRIMA di disegnare la riga l
     (2 dword = 1 riga sorgente), quindi la riga sorgente e' la somma corrente.
   - colonna: `br++` sta DENTRO l'if della maschera, quindi escono rzx pixel
     CONTIGUI; l'indice della maschera e' in ordine di destinazione, per cui
     con xflip l'indice 0 corrisponde al pixel sorgente 15.
   - yflip: le righe SORGENTE restano crescenti e si scrive DAL BASSO
     (`br` parte da `((zy-1)+sy)` e decrementa) — con lo zoom NON equivale a
     invertire la sorgente, per questo il flip e' sulla destinazione. */
static void draw_sprite_tile(uint32_t tileno, int sx, int sy, int rzx, int yskip,
                             const uint8_t *lys, const uint8_t *dxs,
                             int pal, int flipx, int flipy)
{
    /* ⭐ la .ctile e' 16 MB = 131.072 tile: con un limite di 8192 tutti gli
       sprite dei banchi alti (ta & 0x10/0x20/0x40) sarebbero respinti */
    if ((size_t)tileno >= (CTILE_SZ >> 7)) return;
#if NG_USE_CUSAGE
    /* tile interamente trasparente: il converter lo ha marcato, saltarlo non
       cambia un pixel (pen 0 non scrive) e toglie 128 byte di PSRAM da leggere */
    if (tile_usage && ((tile_usage[tileno >> 4] >> ((tileno & 15) * 2)) & 1)) return;
#endif
    /* I 128 byte del tile: dalla PSRAM se il gioco ci sta tutto, altrimenti dal
       banco di cache letto da SD. ⚠️ TRAPPOLA di gfx_cache: dopo la chiamata
       l'indice e' LOCALE al banco — tutto cio' che serve sull'indice GLOBALE
       (qui il .cusage) va calcolato PRIMA, ed e' fatto sopra.
       Un tile sta sempre dentro un solo banco: 4096 = 32 x 128, allineati. */
    const uint8_t *t;
    if (spr_cache_on) {
        const uint32_t off = (uint32_t)tileno << 7;
        const uint32_t bk  = off >> NG_SPR_SHIFT;
        /* ⭐ memo dell'ULTIMO banco: gli sprite NeoGeo usano tile CONSECUTIVI
           (una colonna e' fino a 32 tile = esattamente un banco da 4096 B),
           quindi chiamate di fila chiedono lo stesso banco. Cosi' si risparmia
           l'accesso alla tabella `ptr[]` in PSRAM su gran parte delle ~1.300
           chiamate per frame.
           ⚠️ Sicuro: lo sfratto avviene SOLO dentro gfx_cache_miss, che si
           raggiunge solo da gfx_cache_bank — fra due chiamate consecutive con
           lo stesso banco non puo' esserci uno sfratto, e appena il banco
           cambia la memo viene riscritta. */
        const uint8_t *b;
        if (bk == ng_last_bank) {
            b = ng_last_ptr;
        } else {
            b = gfx_cache_bank(&spr_cache, off);
            ng_last_bank = bk; ng_last_ptr = b;
        }
        t = b + (off & (NG_SPR_BANK - 1));
    } else {
        t = gfx + ((size_t)tileno << 7);                 /* 128 byte per tile */
    }
    /* la riga di palette e' la stessa per tutti i 256 pixel del tile: si calcola
       una volta sola invece che a ogni pixel. pal <= 0xFF -> base+pen <= 4095,
       quindi l'indice non esce mai dal banco e il mascheramento e' superfluo. */
    const uint16_t *prow = pal_lut + (pal_bank << 12) + pal * 16;

    /* ---- caso comune: nessuno zoom (rzx=16, yskip=16) ----------------------
       E' il ramo gia' verificato byte per byte, ed e' quello che decide gli fps:
       in Metal Slug la stragrande maggioranza degli sprite ha zx=15 e rzy=255.
       Con la maschera tutta accesa e i salti tutti a 1, il ramo zoom qui sotto
       darebbe gli stessi pixel, ma pagando un test per pixel. */
    if (rzx == 16 && yskip == 16) {
        /* ⚠️ `px` NON puo' uscire dal quadro, quindi il confronto per pixel e'
           un ramo morto: il chiamante ammette solo `sx >= -16 && sx+15 < 336`,
           cioe' sx in [-16, 320], e passa sx+NG_VX = sx+16 in [0, 336]; da li'
           px = sx+16 + 0..15 sta in [0, 351] e NG_W e' 352.
           `py` invece va controllato davvero: sy puo' valere -15..255. */
        const int passo  = flipx ? -1 : 1;              /* invariante per tile */
        const int inizio = flipx ? 15 : 0;
        for (int y = 0; y < 16; y++) {
            const int py = sy + y;
            if (py < 0 || py >= NG_H) continue;
            const int ty = flipy ? (15 - y) : y;
            /* t e' allineato a 128 e l'offset e' multiplo di 4: la lettura a 32
               bit e' lecita e su little-endian da' lo stesso identico valore
               della ricomposizione byte per byte — 1 accesso alla PSRAM su 4. */
            const uint32_t *q = (const uint32_t *)(t + ty * 8);
            const uint32_t d0 = q[0], d1 = q[1];
            /* riga tutta trasparente: la salta anche gngeo (video_template.h:45,
               `if (gfxdata[1] || gfxdata[0])`). Sui tile veri capita spesso. */
            if (!(d0 | d1)) continue;
            uint16_t *d = fb + (size_t)py * NG_W + sx + inizio;
            uint32_t w = d0;
            for (int half = 0; half < 2; half++) {
                for (int x = 0; x < 8; x++) {
                    const int pen = (int)(w >> 28);     /* nibble ALTO = pixel sinistro */
                    w <<= 4;
                    if (pen) *d = prow[pen];
                    d += passo;
                }
                w = d1;
            }
        }
        return;
    }

    /* ---- sprite scalato ---------------------------------------------------
       ⚠️ `srcrow` non puo' uscire dal tile: il DDA distribuisce ESATTAMENTE 16
       righe sorgente sulle voci 0..yskip di dda_y_skip, e il blit ne usa solo
       0..yskip-1, quindi la somma si ferma a 16 - dda_y_skip[yskip] <= 15.
       Per full_y_skip la somma e' 15. Nessun clamp da aggiungere. */
    int srcrow = 0;
    for (int l = 0; l < yskip; l++) {
        srcrow += lys[l];
        const int py = flipy ? (sy + yskip - 1 - l) : (sy + l);
        if (py < 0 || py >= NG_H) continue;
        const uint32_t *q = (const uint32_t *)(t + srcrow * 8);
        const uint32_t d0 = q[0], d1 = q[1];
        /* ⭐ riga tutta trasparente: la salta gngeo stesso (video_template.h:45,
           `if (gfxdata[1] || gfxdata[0])`) e la saltava gia' il ramo veloce qui
           sopra — mancava SOLO qui. Equivalenza: con d0|d1 == 0 ogni pen e' 0,
           quindi il ciclo non scriveva niente comunque; `dx` e' locale alla riga
           e `srcrow` e' gia' stato avanzato. Zero pixel di differenza. */
        if (!(d0 | d1)) continue;
        uint16_t *drow = fb + (size_t)py * NG_W + sx;
        /* ⚠️ `sx + dx` NON puo' uscire dal quadro, quindi il confronto per pixel
           era un ramo morto — la stessa dimostrazione del ramo veloce: il
           chiamante ammette solo `sx >= -16 && sx+15 < 336` e passa `sx+NG_VX`,
           cioe' [0, 336]; `dx` arriva al massimo a rzx-1 <= 15 perche' le voci
           non nulle di `ddaxskip[zx]` sono ESATTAMENTE zx+1 = rzx. Quindi
           l'indice sta in [0, 351] e NG_W e' 352. */
        int dx = 0;
        /* ⭐ `flipx` deciso UNA VOLTA per riga invece che a ogni pixel: prima
           costava due ternari e uno shift a distanza variabile per pixel. Qui
           il nibble esce da un registro che scorre, come nel ramo veloce.
           senza flip: dword 0 = meta' sinistra, nibble ALTO = pixel sinistro;
           con flip si parte dalla dword 1 e i nibble si leggono al contrario
           (video_template.h:227-245 contro :290-309). */
        if (!flipx) {
            uint32_t w = d0;
            for (int i = 0; i < 16; i++) {
                const int pen = (int)(w >> 28);
                w <<= 4;
                if (i == 7) w = d1;
                if (dxs[i]) {                      /* 0 = pixel sorgente scartato */
                    if (pen) drow[dx] = prow[pen];
                    dx++;                          /* avanza anche se trasparente */
                }
            }
        } else {
            uint32_t w = d1;
            for (int i = 0; i < 16; i++) {
                const int pen = (int)(w & 0xF);
                w >>= 4;
                if (i == 7) w = d0;
                if (dxs[i]) {
                    if (pen) drow[dx] = prow[pen];
                    dx++;
                }
            }
        }
    }
}

static void draw_sprites(void)
{
    int sx = 0, sy = 0, oy = 0, my = 0, zx = 1, rzy = 1, rzx = 16, fullmode = 0;
    int dday = 0, yskip = 16;
    for (unsigned count = 0; count < 0x300; count += 2) {
        const uint16_t t3 = rd16v(0x10000 + count);
        const uint16_t t1 = rd16v(0x10400 + count);
        const uint16_t t2 = rd16v(0x10800 + count);

        if (t1 & 0x40) {                 /* colonna attaccata alla precedente */
            /* ⚠️ `sx` avanza della larghezza della colonna PRECEDENTE: lo zoom
               nuovo si legge DOPO (video.c:662-670). Con rzx fisso a 16 le
               colonne attaccate di uno sprite ristretto si scollavano. */
            sx += rzx;
            zx = (t3 >> 8) & 0x0f;
            sy = oy;
        } else {
            zx  = (t3 >> 8) & 0x0f;
            rzy = t3 & 0xff;
            if (rzy == 0) continue;
            sx = t2 >> 7;
            my = t1 & 0x3f;
            fullmode = (my == 0x20) ? 1 : ((my >= 0x21) ? 2 : 0);
            sy = 0x200 - (t1 >> 7);
            if (sy > 0x110) sy -= 0x200;
            if (fullmode == 2 || (fullmode == 1 && rzy == 0xff))
                while (sy < 0) sy += ((rzy + 1) << 1);
            oy = sy;
            if (rzy < 0xff && my < 0x10 && my) { my = my * 255 / rzy; if (my > 0x10) my = 0x10; }
            if (my > 0x20) my = 0x20;
        }
        if (my == 0) continue;

        /* zoom X (video.c:719-724). ddaxskip[15] e' tutta di 1 e vale 16 pixel,
           quindi copre anche il ramo "niente zoom" senza un caso a parte. */
        const uint8_t *dxs = ddaxskip[zx];
        rzx = zx + 1;

        if (sx >= 0x1F0) sx -= 0x200;
        if (sx >= 320) continue;

        /* zoom Y (video.c:730-734): `dday` si azzera UNA VOLTA per colonna e si
           porta dietro la fase da un tile all'altro dello strip. */
        if (rzy == 255) yskip = 16; else dday = 0;

        unsigned offs = count << 6;
        for (int y = 0; y < my; y++) {
            uint32_t tileno  = rd16v(offs);     offs += 2;
            const uint16_t ta = rd16v(offs);    offs += 2;
            /* MAME neogeo_spr.cpp:375: code = ((attr<<12)&0xf0000)|tile -> 20 bit.
               ⚠️ gngeo usa solo 0x10/0x20/0x40 e IGNORA il bit 7 (video.c:525-531):
               serve ai giochi con C-ROM >= 64 MB (KOF2003, Metal Slug 5, SVC). */
            tileno |= ((uint32_t)(ta & 0xF0) << 12);
            /* ⭐ MAME (neogeo_spr.cpp:378-384) SOSTITUISCE i bit bassi; gngeo li
               SOMMA (video.c:533). Coincidono solo se il tile base e' allineato:
               l'hardware sostituisce. Priorita' al bit 3 sul bit 2. */
            if (!anim_disabled) {
                if (ta & 0x8)      tileno = (tileno & ~7u) | (frame_cnt & 7);
                else if (ta & 0x4) tileno = (tileno & ~3u) | (frame_cnt & 3);
            }

            if (fullmode == 2 || (fullmode == 1 && rzy == 0xff)) {
                if (sy >= 248) sy -= ((rzy + 1) << 1);
            } else if (fullmode == 1) {
                if (y == 0x10) sy -= ((rzy + 1) << 1);
            } else if (sy > 0x110) sy -= 0x200;

            /* DDA verticale, uno per TILE (video.c:777-795). Le 16 righe
               sorgente si distribuiscono su `yskip` righe di destinazione. */
            if (rzy != 255) {
                yskip = 0;
                dda_y_skip[0] = 0;
                for (int i = 0; i < 16; i++) {
                    dda_y_skip[i + 1] = 0;
                    dday -= (rzy + 1);
                    if (dday <= 0) { dday += 256; yskip++; dda_y_skip[yskip]++; }
                    else dda_y_skip[yskip]++;
                }
            }

            if (sx >= -16 && sx + 15 < 336 && sy > -16 && sy < 256)   /* il blit clippa per riga */
                draw_sprite_tile(tileno, sx + NG_VX, sy, rzx, yskip,
                                 /* video_template.h:29-32 sceglie in base a zy,
                                    non a rzy: con yskip=16 vale l'identita'. */
                                 (yskip == 16) ? full_y_skip : dda_y_skip,
                                 dxs, ta >> 8, ta & 0x01, ta & 0x02);
            /* ⚠️ `sy += yskip`, non 16: e' l'altezza EFFETTIVA appena disegnata
               (video.c:872). Con 16 fisso gli sprite scalati si sfilacciavano. */
            sy += yskip;
        }
    }
}

// ============================================================ fix layer
/* draw_fix_char() di video.c: VRAM word a 0xE000+((y+(x<<5))<<1),
   bit0-11 = tile, bit12-15 = palette. Tile = 8 uint32, un nibble per pixel,
   dal piu' alto (pixel 7) al piu' basso (pixel 0). Pen 0 = trasparente. */
static void draw_fix(int fill)
{
    const uint8_t *fixrom = fix_from_bios ? fix_bios : fix_game;
    const uint8_t *usage  = fix_from_bios ? fix_usage_b : fix_usage_g;
    if (fill) clear_backdrop();

    /* ⭐ FIX A BANCHI (Metal Slug 3, Garou) — video.c:380-395.
       La fix del gioco e' 512 KB = 16.384 tile, ma il codice nella VRAM ha
       solo 12 bit (4096). Il banco lo sceglie il GIOCO scrivendo una coppia di
       marcatori nella VRAM: la word a 0xEA00 vale 0x0200 e quella a 0xEB00 ha
       il byte alto 0xFF; i due bit bassi di quest'ultima sono il banco, e vale
       da quella riga in giu'. Senza questo, tre quarti dei caratteri di Metal
       Slug 3 sarebbero quelli sbagliati.
       ⚠️ 33 voci e non 32: in gngeo il ramo che trova il marcatore incrementa
       `y` DUE volte, quindi all'ultimo giro scrive una posizione oltre la fine
       del suo array. Qui c'e' spazio, cosi' il comportamento resta identico
       senza scrivere fuori. */
    int garou[33];
    const int fix_banked = (!fix_from_bios && G->fix_bank_type == 1 &&
                            FIXROM_SZ > 0x1000);
    if (fix_banked) {
        int banco = 0, k = 0, y = 0;
        while (y < 32) {
            const int a = 0xEA00 + (k << 1), b = 0xEB00 + (k << 1);
            const uint16_t wa = (uint16_t)((vram[a + 1] << 8) | vram[a]);
            const uint16_t wb = (uint16_t)((vram[b + 1] << 8) | vram[b]);
            if (wa == 0x0200 && (wb & 0xFF00) == 0xFF00) {
                banco = wb & 3;
                garou[y++] = banco;
            }
            garou[y++] = banco;
            k += 2;
        }
    }

    const uint32_t n_fix_tiles = FIXROM_SZ >> 5;
    for (int y = 1; y < 31; y++)
        for (int x = 1; x < 39; x++) {
            int off = 0xE000 + ((y + (x << 5)) << 1);
            uint16_t w = (vram[off + 1] << 8) | vram[off];
            int code = w & 0xFFF, pl = w >> 12;
            /* il banco vale per la riga: video.c:420, con lo XOR 3 */
            if (fix_banked) code += 0x1000 * (garou[(y - 2) & 31] ^ 3);
            if ((uint32_t)code >= n_fix_tiles) continue;   /* video.c:428 */
            if (!usage[code]) continue;      /* tile vuoto */
            const uint8_t *g = fixrom + (code << 5);
            /* ⭐ la riga di palette e' la stessa per tutti i 64 pixel del tile:
               si calcola UNA volta, non a ogni pixel. E' lo stesso guadagno che
               sugli sprite ha risolto gli fps (pal_rgb girava ~150.000 volte per
               frame). `pl` e' 4 bit -> pl*16+col <= 255: non esce dal banco. */
            const uint16_t *prow = pal_lut + (pal_bank << 12) + pl * 16;
            /* ⚠️ rami morti tolti, con la prova: y sta in [1,30] -> py = 8..247,
               e NG_H e' 256; x sta in [1,38] -> px = 8*38+7+16 = 327 al massimo,
               e NG_W e' 352. Nessuno dei due confronti poteva scattare. */
            uint16_t *drow = fb + (size_t)(y * 8) * NG_W + (x * 8 + NG_VX);
            for (int yy = 0; yy < 8; yy++, drow += NG_W) {
                uint32_t mw = *(const uint32_t *)(g + yy * 4);   /* allineato: vedi draw_sprite_tile */
                if (!mw) continue;           /* riga tutta trasparente */
                for (int xx = 0; xx < 8; xx++) {
                    const int col = (int)(mw & 0xF);   /* qui il nibble BASSO e'
                                                          il pixel SINISTRO:
                                                          convenzione OPPOSTA
                                                          agli sprite */
                    mw >>= 4;
                    if (col) drow[xx] = prow[col];
                }
            }
        }
}

// Ordine di gngeo (video.c:880): fondo, poi sprite, poi il fix SOPRA. E' la
// "PROVA B" dell'harness, quella che ha prodotto neogeo_frame.png.
// ⭐ Le COLONNE DI BORDO vanno coperte col fondo.
// gngeo mostra 304 pixel di larghezza su 320 perche' le colonne ai due estremi
// sull'arcade vero stanno **sotto la cornice del cabinato**: li' i giochi
// lasciano entrare e uscire gli sprite mezzi disegnati. Noi mostriamo tutte e
// 320 (e' l'unica larghezza con una scala esatta per il PPA, 39/16), quindi
// quelle colonne si vedono: comparivano come due bande verticali che
// LAMPEGGIANO al passaggio del personaggio.
// Si coprono col backdrop **dentro `fb`, come ultima cosa del frame**, cosi'
// passano per la scala insieme all'immagine e non possono sfarfallare — stessa
// regola della barra del volume.
// ⚠️ NERO, non il backdrop: quelle bande ERANO il backdrop (ciano in quel
// livello) che restava scoperto ai due estremi. Ridipingerle col backdrop non
// avrebbe cambiato un pixel — vanno spente. Vale per TUTTI i giochi NeoGeo:
// e' una caratteristica dell'hardware, non del singolo gioco.
#define NG_BORDO 8                       // colonne mascherate per lato
static void ng_mask_borders(void)
{
    const uint16_t bd = 0x0000;          // nero = cornice del cabinato
    for (int y = NG_VY; y < NG_VY + NG_VH; y++) {
        uint16_t *row = fb + (size_t)y * NG_W;
        for (int x = 0; x < NG_BORDO; x++) {
            row[NG_VX + x]                    = bd;   // bordo sinistro
            row[NG_VX + NG_VW - 1 - x]        = bd;   // bordo destro
        }
    }
}

static void ng_render(void)
{
    clear_backdrop();
    draw_sprites();
    draw_fix(0);
    ng_mask_borders();               // ultima cosa: vedi sopra
}

// ============================================================ conversione S-ROM
/* convert_all_char() di roms.c: la S-ROM va riordinata prima di poterla usare.
   Per ogni tile (32 byte) 8 gruppi da 4 byte presi dagli offset 16,24,0,8.
   L'OR dei byte da' l'usage: 0 = tile vuoto, si salta. */
static bool converti_fix(uint8_t *p, int taille, uint8_t *usage)
{
    uint8_t *src = (uint8_t *)heap_caps_malloc(taille, MALLOC_CAP_SPIRAM);
    if (!src) return false;
    memcpy(src, p, taille);
    uint8_t *s = src, *d = p;
    for (int i = taille; i > 0; i -= 32) {
        uint8_t u = 0;
        for (int j = 0; j < 8; j++) {
            *d++ = s[16]; u |= s[16];
            *d++ = s[24]; u |= s[24];
            *d++ = s[0];  u |= s[0];
            *d++ = s[8];  u |= s[8];
            s++;
        }
        s += 24;
        *usage++ = u;
    }
    heap_caps_free(src);
    return true;
}

// ============================================================ barra volume
// Disegnata DENTRO fb come ultima cosa del frame, cosi' passa per la scala e il
// blit insieme all'immagine. Disegnarla dopo, sul framebuffer del pannello, la
// farebbe lampeggiare (vedi boblbobl.cpp).
static void ng_draw_vol_bar(void)
{
    if (!bt_vol_mode()) return;
    const int BW = 200, BH = 9;
    const int BX = NG_VX + (NG_VW - BW) / 2, BY = NG_VY + 4;
    const int vfill = BW * bt_vol_pct() / 100;
    for (int y = 0; y < BH; y++) {
        uint16_t *row = fb + (size_t)(BY + y) * NG_W + BX;
        for (int x = 0; x < BW; x++) {
            const bool bordo = (y < 1 || y >= BH - 1 || x < 1 || x >= BW - 1);
            row[x] = bordo ? 0xFFFF : (x < vfill ? 0x07E0 : 0x2104);
        }
    }
}

// ============================================================ scala + blit
// ⭐⭐⭐ PROVA CHE DIVIDE IL CAMPO IN DUE (2026-09-20, caso «banda scura»).
// A 1 si salta del tutto il PPA e la scala la fa la CPU, riga per riga, in
// `gamebuf`; poi il quadro arriva al pannello con `lcd_draw_bitmap`.
// E' LENTO (mezzo milione di pixel a mano per quadro) e non e' una cura: serve
// a rispondere a UNA domanda che nessuna misura offline puo' dare, perche' il
// fenomeno vive nel pannello —
//     **la banda c'e' anche senza l'acceleratore?**
//   · se SPARISCE -> e' il PPA: come scrive, in che ordine, o la sincronia
//     della cache del buffer che legge;
//   · se RESTA -> il PPA e' innocente e il difetto sta a monte (il quadro che
//     produciamo) o a valle (il pannello).
// ⚠️ Da rimettere a 0 in ogni caso: qui gli fps crollano per costruzione.
#define NG_SCALA_SW 0

static void ng_scale(void)
{
#if NG_HAS_PPA
    if (ppa_ok && !NG_SCALA_SW) {
        // il PPA legge fb via DMA: prima va scritta indietro la cache (l'ha
        // riempito la CPU). ⚠️ mai C2M su un buffer riempito dal PPA.
        esp_cache_msync(fb, fb_sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        ppa_srm_oper_config_t op = {};       // ⚠️ azzerarla: un rotation_angle
                                             // spazzatura fa abort() nel driver
        op.in.buffer          = fb;
        op.in.pic_w           = NG_W;   op.in.pic_h   = NG_H;
        // ⭐ il ritaglio dello schermo dentro il quadro 352x256 lo fa il PPA
        // stesso con block_offset: nessuna copia intermedia
        op.in.block_w         = NG_VW;  op.in.block_h = NG_VH;
        op.in.block_offset_x  = NG_VX;  op.in.block_offset_y = NG_VY;
        op.in.srm_cm          = PPA_SRM_COLOR_MODE_RGB565;
        // uscita DIRETTA nel framebuffer del pannello: il gioco viene scritto
        // gia' al suo posto e si salta del tutto la copia intermedia
        const bool direct = (panel_fb != nullptr);
        op.out.buffer         = direct ? panel_fb : gamebuf;
        op.out.buffer_size    = direct ? (size_t)LCD_H_RES * LCD_V_RES * 2 : gb_sz;
        op.out.pic_w          = direct ? LCD_H_RES : GW;
        op.out.pic_h          = direct ? LCD_V_RES : GH;
        op.out.block_offset_x = direct ? NG_OX : 0;
        op.out.block_offset_y = direct ? NG_OY : 0;
        op.out.srm_cm         = PPA_SRM_COLOR_MODE_RGB565;
        op.rotation_angle     = PPA_SRM_ROTATION_ANGLE_0;
        op.scale_x            = (float)GW / (float)NG_VW;   // 2.4375 = 39/16
        op.scale_y            = (float)GH / (float)NG_VH;   // 2.625  = 42/16
        op.mode               = ppa_async ? PPA_TRANS_MODE_NON_BLOCKING
                                          : PPA_TRANS_MODE_BLOCKING;
        op.user_data          = ppa_fatto;
        if (ppa_do_scale_rotate_mirror(ppa, &op) == ESP_OK) {
            ppa_direct = direct;
            ppa_in_corso = ppa_async;      // da qui `fb` e' in lettura dal DMA
            ng_sw_scaled = false;          // a scrivere e' stato il DMA del PPA
            return;
        }
        ppa_ok = false;                    // fallito: da qui in poi software
    }
#endif
    // ripiego software: nearest-neighbour a virgola fissa, sulla stessa finestra
    ppa_direct = false;
    if (!gamebuf) return;
    const uint32_t xstep = ((uint32_t)NG_VW << 16) / GW;
    const uint32_t ystep = ((uint32_t)NG_VH << 16) / GH;
    const uint16_t *base = fb + (size_t)NG_VY * NG_W + NG_VX;
    for (int y = 0; y < GH; y++) {
        const uint16_t *src = base + (size_t)(((uint32_t)y * ystep) >> 16) * NG_W;
        uint16_t *dst = gamebuf + (size_t)y * GW;
        uint32_t ux = 0;
        for (int x = 0; x < GW; x++) { dst[x] = src[ux >> 16]; ux += xstep; }
    }
    ng_sw_scaled = true;
}

static void ng_flush(void)
{
    if (ppa_direct) return;                // il PPA ha gia' scritto nel pannello
    if (!gamebuf) return;
    // ⚠️ La direzione del sync dipende da CHI ha riempito gamebuf. Fare C2M su un
    // buffer appena scritto dal PPA (che scrive in DMA) riversa la cache STANTIA
    // sopra i dati freschi e cancella il frame: e' il bug che e' costato 4 flash
    // su Out Run (fermo-immagine con emulazione perfetta).
    esp_cache_msync(gamebuf, gb_sz, ng_sw_scaled ? ESP_CACHE_MSYNC_FLAG_DIR_C2M
                                                 : ESP_CACHE_MSYNC_FLAG_DIR_M2C);
    lcd.lcd_draw_bitmap(NG_OX, NG_OY, NG_OX + GW, NG_OY + GH, gamebuf);
}

// ============================================================ testo / errori
static void ng_text(int x, int y, const char *s, uint16_t fg, int SC)
{
    const int n = (int)strlen(s);
    const int W = n * 8 * SC, H = 8 * SC;
    if (W <= 0 || x + W > LCD_H_RES) return;
    uint16_t *buf = (uint16_t *)heap_caps_malloc((size_t)W * H * 2, MALLOC_CAP_INTERNAL);
    if (!buf) return;
    memset(buf, 0, (size_t)W * H * 2);
    for (int ci = 0; ci < n; ci++) {
        char c = s[ci];
        if (c < 0x20 || c > 0x7E) c = 0x20;
        const uint8_t *g = FONT8X8[c - 0x20];
        for (int row = 0; row < 8; row++) {
            const uint8_t bits = g[row];
            for (int col = 0; col < 8; col++) {
                if (!(bits & (1 << col))) continue;
                for (int dy = 0; dy < SC; dy++)
                    for (int dx = 0; dx < SC; dx++)
                        buf[(size_t)(row * SC + dy) * W + (ci * 8 + col) * SC + dx] = fg;
            }
        }
    }
    lcd.lcd_draw_bitmap(x, y, x + W, y + H, buf);
    heap_caps_free(buf);
}

// ============================================================ overlay prestazioni
// ⭐⭐ STRUMENTO PERMANENTE dietro un `#define`, non codice di debug: a 0 costa
// zero e si riaccende con un 1. E' la forma che le regole del progetto
// PRESCRIVONO quando il difetto e' di prestazioni e non si sa quale sottosistema
// e' in ritardo: **il primo flash e' lo strumento, non un tentativo di cura**
// ([[feedback_una_modifica_per_flash]] corollario del 2026-08-20,
//  [[feedback_fps_a_passo_fisso_sono_ciechi]]: con un ciclo a passo fisso gli fps
//  segnano il nominale finche' non si e' gia' rotto, quindi serve il CARICO).
// ⛔ Vale per tutti e 12 i giochi NEO GEO, non per uno: e' nel modulo comune.
// ⭐⭐⭐ I CARATTERI SI FANNO GRANDI: chi legge e' in piedi davanti al mobile, a
// un metro ([[feedback_overlay_caratteri_grandi]]). Scala 2 = 16 px, sette
// caratteri per riga = 112 px, cioe' la banda nera a sinistra del gioco
// (NG_OX = 122).
// ⭐⭐ SPENTO a caso chiuso (2026-09-20). Resta qui come strumento permanente:
// si rimette 1 e basta. Ha guadagnato il suo posto — e' l'overlay che ha detto
// «SCA 6,7 ms» e ha portato a rendere il PPA asincrono (-6 ms per tutti i 12
// giochi NeoGeo), e poi ha dato i numeri per attribuire ogni tentativo
// successivo ([[feedback_una_modifica_per_flash]]).
#define NG_PROF 0
#if NG_PROF
#define NGP_N   7
#define NGP_X   0
#define NGP_Y   16
#define NGP_DY  22
#define NGP_SC  2
static uint32_t ngp_emu = 0, ngp_ren = 0, ngp_sca = 0, ngp_picco = 0, ngp_quadri = 0;
static int64_t  ngp_t0 = 0;
static char     ngp_riga[NGP_N][12];
static uint16_t ngp_col[NGP_N];
static bool     ngp_da_disegnare = false;
static uint32_t ngp_lib_kb = 0;
static uint32_t ngp_vbl_us = 0;   // cicli del vblank, contati al giro dopo

static void ng_perf_tick(uint32_t us_emu, uint32_t us_ren, uint32_t us_sca)
{
    const uint32_t tot = us_emu + us_ren + us_sca;
    ngp_emu += us_emu; ngp_ren += us_ren; ngp_sca += us_sca;
    if (tot > ngp_picco) ngp_picco = tot;
    ngp_quadri++;

    const int64_t ora = esp_timer_get_time();
    if (ngp_t0 == 0) { ngp_t0 = ora; return; }
    const int64_t dt = ora - ngp_t0;
    if (dt < 1000000) return;                      // una volta al secondo

    const uint32_t n = ngp_quadri ? ngp_quadri : 1;
    const uint32_t fps10 = (uint32_t)((uint64_t)ngp_quadri * 10000000ULL / (uint64_t)dt);
    const uint32_t med = (ngp_emu + ngp_ren + ngp_sca) / n;
    uint32_t car = (uint32_t)((uint64_t)med * 100ULL / (uint64_t)FRAME_US);
    uint32_t e10 = ngp_emu / n / 100, r10 = ngp_ren / n / 100;
    uint32_t s10 = ngp_sca / n / 100, p10 = ngp_picco / 100;
    if (car > 999) car = 999;
    if (e10 > 999) e10 = 999;  if (r10 > 999) r10 = 999;
    if (s10 > 999) s10 = 999;  if (p10 > 999) p10 = 999;

    ngp_emu = ngp_ren = ngp_sca = 0; ngp_picco = 0; ngp_quadri = 0; ngp_t0 = ora;

    // verde con margine, giallo sopra l'85%, rosso quando si perdono quadri:
    // il colore si legge da lontano, il numero no.
    const uint16_t c = (car >= 100) ? 0xF800 : (car >= 85 ? 0xFFE0 : 0x07E0);
    char n0[12], n1[12], n2[12], n3[12], n4[12], n5[12], n6[12];
    snprintf(n0, sizeof n0, "FPS%2lu.%lu", (unsigned long)(fps10 / 10), (unsigned long)(fps10 % 10));
    snprintf(n1, sizeof n1, "CAR%3lu%%",   (unsigned long)car);
    snprintf(n2, sizeof n2, "PIC%2lu.%lu", (unsigned long)(p10 / 10), (unsigned long)(p10 % 10));
    snprintf(n3, sizeof n3, "EMU%2lu.%lu", (unsigned long)(e10 / 10), (unsigned long)(e10 % 10));
    // ⭐ REN e' la riga che conta per VIEW POINT: il suo sfondo passa per l'85%
    //   dal ramo ZOOM degli sprite, che e' il lento. Gli altri giochi NeoGeo
    //   usano quasi sempre il ramo veloce (zx=15, rzy=255).
    snprintf(n4, sizeof n4, "REN%2lu.%lu", (unsigned long)(r10 / 10), (unsigned long)(r10 % 10));
    snprintf(n5, sizeof n5, "SCA%2lu.%lu", (unsigned long)(s10 / 10), (unsigned long)(s10 % 10));
    snprintf(n6, sizeof n6, "MEM%4lu",     (unsigned long)(ngp_lib_kb > 9999 ? 9999 : ngp_lib_kb));

    const char *nuove[NGP_N] = { n0, n1, n2, n3, n4, n5, n6 };
    const uint16_t colori[NGP_N] = { c, c, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFE0 };
    for (int i = 0; i < NGP_N; i++) {
        if (!strcmp(nuove[i], ngp_riga[i]) && ngp_col[i] == colori[i]) continue;
        strncpy(ngp_riga[i], nuove[i], sizeof ngp_riga[i] - 1);
        ngp_col[i] = colori[i];
        ngp_da_disegnare = true;
    }
}

static void ng_perf_disegna(void)
{
    if (!ngp_da_disegnare) return;
    ngp_da_disegnare = false;
    for (int i = 0; i < NGP_N; i++)
        if (ngp_riga[i][0])
            ng_text(NGP_X, NGP_Y + i * NGP_DY, ngp_riga[i], ngp_col[i], NGP_SC);
}
#endif

static void ng_fatal(const char *msg)
{
    lcd.clear_fb_black();
    ng_text(60, 200, TR("NEO GEO - ERRORE", "NEO GEO - ERROR"), 0xF800, 4);
    ng_text(60, 280, msg, 0xFFFF, 2);
    ng_text(60, 340, TR("Lanciare romconv_neogeo.py e copiare", "Run romconv_neogeo.py and copy"), 0x8C51, 2);
    ng_text(60, 370, TR("la cartella neogeo sulla SD.", "the neogeo folder to the SD."), 0x8C51, 2);
    ng_text(60, 430, TR("FIRE o START = torna al menu", "FIRE or START = back to menu"), 0xFFE0, 2);
    uint8_t prev = bt_get_buttons();
    for (;;) {
        const uint8_t b = bt_get_buttons(), e = b & ~prev; prev = b;
        if (e & (B_FIRE | B_START)) break;
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    esp_restart();
}

// ============================================================ caricamento SD
static uint32_t ng_crc32(const uint8_t *p, size_t n)
{
    // ⚠️ LOCALE, non statica: 1 KB di RAM interna occupato per sempre in un
    // binario con 9 emulatori, per una tabella che serve solo al caricamento.
    uint32_t tab[256];
    bool init = false;
    if (!init) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            tab[i] = c;
        }
        init = true;
    }
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) c = tab[(c ^ p[i]) & 0xff] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

// CRC32 stampati da romconv_neogeo.py: una copia troncata sulla SD deve dare un
// errore leggibile, non uno schermo nero. ⚠️ sd_read_exact() PRETENDE che il
// file sia lungo esattamente `len` (sd_rom.cpp): non si puo' leggerne un pezzo.
struct NgFile { const char *path; size_t len; uint32_t crc; uint8_t **dst; const char *what; };

// I percorsi dipendono dal gioco scelto nel menu, quindi la tabella si compone
// a runtime invece di essere una costante. I CRC stanno in NG_GAMES.
#define NG_MAXFILES 8
static char ng_paths[NG_MAXFILES][48];

static bool ng_load(char *err, size_t errlen)
{
    if (!sd_mount_ready()) { snprintf(err, errlen, TR("SD NON MONTATA", "SD NOT MOUNTED")); return false; }

    NgFile NG_FILES[NG_MAXFILES];
    int n = 0;
    #define NGF(fmt, arg, len_, crc_, dst_, what_)                              \
        do { snprintf(ng_paths[n], sizeof(ng_paths[0]), fmt, arg);              \
             NG_FILES[n].path = ng_paths[n]; NG_FILES[n].len = (len_);          \
             NG_FILES[n].crc = (crc_); NG_FILES[n].dst = (dst_);                \
             NG_FILES[n].what = (what_); n++; } while (0)

    NGF("%s", "/sdcard/neogeo/bios/sp.bin",   BIOS_SZ,   0x9036D879, &bios,     "BIOS");
    NGF("%s", "/sdcard/neogeo/bios/sfix.bin", FIXBIOS_SZ, 0x354029FC, &fix_bios, "BIOS fix layer");
    NGF("/sdcard/neogeo/%s/p.bin",    G->dir, PROM_SZ,   G->crc_p, &prom,       TR("programma 68000", "68000 program"));
    NGF("/sdcard/neogeo/%s/s.bin",    G->dir, FIXROM_SZ, G->crc_s, &fix_game,   "fix layer");
    // ⭐ la .ctile si CARICA solo se il gioco entra in PSRAM; altrimenti resta
    // sulla SD e la legge gfx_cache a banchi (il suo CRC lo ha gia' verificato
    // il converter, e 32 MB di CRC all'avvio sarebbero secondi di attesa).
    if (!G->spr_cache)
        NGF("/sdcard/neogeo/%s/c.ctile", G->dir, CTILE_SZ, G->crc_c, &gfx,      "sprite");
    NGF("/sdcard/neogeo/%s/c.cusage", G->dir, CUSAGE_SZ, G->crc_u, &cusage_raw, TR("mappa tile vuoti", "empty tile map"));
#if NG_LOAD_AUDIO_ROMS
    NGF("/sdcard/neogeo/%s/m.bin",    G->dir, MROM_SZ,   G->crc_m, &mrom,       TR("programma Z80", "Z80 program"));
    // ⭐ come la .ctile: i 16 MB di campioni di Metal Slug 3 restano sulla SD e
    // li legge la cache. Il loro CRC lo ha gia' verificato il converter.
    if (!G->pcm_cache)
        NGF("/sdcard/neogeo/%s/v.bin", G->dir, VROM_SZ, G->crc_v, &vrom, TR("campioni ADPCM", "ADPCM samples"));
#endif
    #undef NGF

    // Nessuna riga di avanzamento a schermo: durante il caricamento si vede solo
    // "LOADING...SD" centrata, come in tutti i giochi ARCADE. I messaggi di
    // ERRORE (sotto, via ng_fatal) restano.
    for (int i = 0; i < n; i++) {
        const NgFile &f = NG_FILES[i];

        if (!*f.dst) {
            *f.dst = (uint8_t *)heap_caps_malloc(f.len, MALLOC_CAP_SPIRAM);
            if (!*f.dst) { snprintf(err, errlen, TR("PSRAM ESAURITA (%s)", "PSRAM FULL (%s)"), f.path); return false; }
        }
        if (sd_read_exact(f.path, *f.dst, f.len) != f.len) {
            snprintf(err, errlen, TR("MANCA/ERRATO %s", "MISSING/BAD %s"), f.path);
            return false;
        }
        const uint32_t c = ng_crc32(*f.dst, f.len);
        if (c != f.crc) {
            snprintf(err, errlen, TR("CRC %s: %08lX invece di %08lX", "CRC %s: %08lX instead of %08lX"),
                     f.what, (unsigned long)c, (unsigned long)f.crc);
            return false;
        }
    }
    return true;
}

// RAM emulata: allocata a runtime, azzerata come lo era il .bss. L'ordine e'
// quello di PRIORITA' per la RAM interna: la palette si legge a OGNI pixel
// disegnato (pal_rgb), la work RAM a ogni accesso del 68000, la SRAM di backup
// quasi mai. Chi non ci sta finisce in PSRAM senza far fallire nulla.
static bool ng_alloc_ram(char *err, size_t errlen)
{
    struct { void **dst; size_t n; bool interna; const char *what; } R[] = {
        { (void **)&palram,      PALRAM_SZ, true,  "palette"      },
        { (void **)&pal_lut,     2 * 4096 * 2, true, "LUT palette" },  /* 16 KB, letta per pixel */
        { (void **)&fix_usage_b, FIXUSE_B_SZ, true, "usage BIOS"  },
        { (void **)&fix_usage_g, FIXUSE_G_SZ, true, "usage gioco" },
        { (void **)&ram,         RAM_SZ,    true,  "work RAM"     },
        { (void **)&vram,        VRAM_SZ,   true,  "VRAM"         },
        { (void **)&sram,        SRAM_SZ,   false, "SRAM backup"  },
        { (void **)&game_vector, VECTOR_SZ, true,  "vettori"      },
    };
    for (unsigned i = 0; i < sizeof(R) / sizeof(R[0]); i++) {
        if (*R[i].dst) { memset(*R[i].dst, 0, R[i].n); continue; }
        *R[i].dst = ng_alloc(R[i].n, R[i].interna);
        if (!*R[i].dst) { snprintf(err, errlen, TR("MEMORIA ESAURITA (%s)", "OUT OF MEMORY (%s)"), R[i].what); return false; }
    }
    // ⭐ RAM di cartuccia della protezione NEO-PVC (8 KB): solo per i giochi che
    //    ce l'hanno. Va in RAM INTERNA perche' il gioco ci parla in continuazione
    //    (ogni conversione di colore passa di qui), ed e' comunque poca roba.
    if (G->pvc && !pvc_ram) {
        pvc_ram = (uint16_t *)ng_alloc(PVC_WORDS * 2, true);
        if (!pvc_ram) { snprintf(err, errlen, TR("MEMORIA ESAURITA (RAM cartuccia PVC)", "OUT OF MEMORY (RAM cartuccia PVC)")); return false; }
    }
    if (pvc_ram) memset(pvc_ram, 0, PVC_WORDS * 2);

    // tabelle di Musashi (576 KB): non stanno nella DRAM interna, vanno in PSRAM
    if (!m68k_jump) m68k_jump = heap_caps_malloc(M68K_JUMP_SIZE, MALLOC_CAP_SPIRAM);
    if (!m68k_cyc)  m68k_cyc  = heap_caps_malloc(M68K_CYC_SIZE,  MALLOC_CAP_SPIRAM);
    if (!m68k_jump || !m68k_cyc) { snprintf(err, errlen, TR("MEMORIA: tabelle 68000", "MEMORY: 68000 tables")); return false; }
    memset(m68k_jump, 0, M68K_JUMP_SIZE);
    memset(m68k_cyc,  0, M68K_CYC_SIZE);
    return true;
}

// ============================================================ input
// $300000 (REG_P1CNT) e' "DCBArldu" ATTIVO BASSO — bit0 su' … bit3 destra,
// bit4 A, bit5 B, bit6 C, bit7 D (NeoGeo Development Wiki, "Memory mapped
// registers"). Metal Slug usa TRE tasti: A spara, B salta, C granata; D non
// e' usato dal gioco.
// ⭐ Col bridge C6 **V2** i quattro tasti del NeoGeo ci sono tutti davvero:
//      A = FIRE (spara) · B = EXTRA (salta) · C = **Y** (granata) · D = X
//    X e Y arrivano nel byte `flags` del pacchetto UART, che era quasi tutto
//    inutilizzato; il pacchetto e' rimasto di 4 byte.
// ⚠️ COM'ERA PRIMA (bridge V1): il bridge dava un solo pulsante di fuoco piu'
//    EXTRA, cosi' la granata doveva stare su START e contava sul fatto che il
//    gioco legge START1 solo fuori dalla partita. Quel trucco non serve piu':
//    START torna a fare **solo** START1 ($380000 bit0), e la D — che Metal Slug
//    non usa ma altri giochi si' — non e' piu' irraggiungibile.
// ⚠️ START TENUTO 3 s resta l'uscita al menu (ng_task).
static void ng_read_inputs(void)
{
    const uint8_t b = bt_get_buttons();
    uint8_t p1 = 0xFF;
    if (b & B_UP)    p1 &= ~0x01;
    if (b & B_DOWN)  p1 &= ~0x02;
    if (b & B_LEFT)  p1 &= ~0x04;
    if (b & B_RIGHT) p1 &= ~0x08;
    if (b & B_FIRE)  p1 &= ~0x10;      // A — spara
    if (b & B_EXTRA) p1 &= ~0x20;      // B — salta
    if (bt_btn_y())  p1 &= ~0x40;      // C — granata
    if (bt_btn_x())  p1 &= ~0x80;      // D
    in_p1 = p1;

    uint8_t st = 0xFF;
    if (b & B_START) st &= ~0x01;      // START1 (SELECT = bit1, non mappato)
    in_start = st;

    // $320001: 0x3F e' il valore che il BIOS vede a riposo (memory.c / emu.c),
    // i bit 6 e 7 li mette il calendario dentro ng_r8.
    uint8_t coin = 0x3F;
    if (b & B_COIN) coin &= ~0x01;     // COIN1
    in_coin = coin;
}

// ============================================================ suono (YM2610)
#if NG_AUDIO
// ⚠️ gli include stanno QUI e non in cima: NG_AUDIO e' definito piu' sopra, e
// cosi' con l'audio spento non si tira dentro nulla del sonoro.
extern "C" {
#include "ng_ym2610.h"
#include "cpus/z80/Z80.h"
}
#include "z80_bus.h"
#include "audio_pce.h"

// Portato da gngeo: Z80 sonoro + YM2610, con la struttura del suo port ESP32
// (esp32_platform.c z80_sound_task): 16 fette di Z80 per frame, `my_timer()`
// dopo ognuna, poi UNA generazione di campioni per frame.
//
// ⭐ PERCHE' QUI IL SONORO PUO' STARE SU UN ALTRO CORE (a differenza di Bubble
// Bobble, dove spostarlo fu un errore): lo spazio di memoria del Z80 sonoro e'
// COMPLETAMENTE DISGIUNTO da quello del 68000 — un array piatto di 64 KB piu' i
// registri del YM2610. L'unico punto in comune e' il latch dei comandi, che e'
// un byte. Su Bubble Bobble invece i tre Z80 condividevano il bus, ed e' li' che
// il parallelismo faceva danno.
//
// L'orologio e' `audio_pce_write`, che e' BLOCCANTE: consegnando 541 campioni
// per volta a 32 kHz il task si autoregola a 59,15 Hz senza semafori. E' lo
// stesso schema di boblbobl.cpp e blktiger.cpp.

#define NG_SND_RATE    PCE_SAMPLERATE               // 32000, il clock dell'ES8311
#define NG_SND_FRAME   (NG_SND_RATE * 100 / 5919)   // 541 campioni a 59,1856 Hz
#define NG_Z80_HZ      4000000
#define NG_Z80_SLICES  16                           // = z80_nb_interlace di gngeo
#define NG_Z80_CYC     (73333 / NG_Z80_SLICES)      // cpu_z80_timeslice, emu.c:363
#define NG_SND_GAIN_NUM 1
#define NG_SND_GAIN_DEN 1

// ---- memoria per il core (mai statica: nel binario stanno 9 emulatori) -----
extern "C" void *ng_snd_alloc(size_t n)
{
    void *p = heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM);
    if (!p) p = heap_caps_calloc(1, n, MALLOC_CAP_INTERNAL);
    return p;
}
extern "C" void *ng_snd_alloc_caldo(size_t n)
{
    // tl_tab e' letta per operatore per campione: se c'e' posto va in interna.
    // Se non c'e', si ripiega sulla PSRAM invece di fallire (regola imparata
    // sulle tabelle dell'OPL di Bubble Bobble).
    void *p = nullptr;
    if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > n + NG_INT_RESERVE)
        p = heap_caps_calloc(1, n, MALLOC_CAP_INTERNAL);
    if (!p) p = heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM);
    return p;
}
extern "C" void ng_snd_free(void *p) { if (p) heap_caps_free(p); }

// I campioni ADPCM-A dalla SD, quando il v.bin non entra in PSRAM (Metal Slug
// 3). La macro ADPCM_READ_A del core chiama qui solo se `adpcm_cacheA.active`.
// ⚠️ NON e' un path per pixel: sono ~55.000 chiamate al secondo in tutto (sei
// canali che leggono un byte ogni due campioni), quindi non serve nessun memo
// del banco — gfx_cache_bank sul colpo buono e' uno shift e un confronto.
extern "C" u8 adpcm_cache_read(adpcm_cache_t *c, u32 addr)
{
    (void)c;
    if (addr >= VROM_SZ) return 0;      /* fuori dalla ROM: silenzio, non crash */
    const uint8_t *b = gfx_cache_bank(&pcm_cache, addr);
    return b[addr & (NG_PCM_BANK - 1)];
}

// dove YM2610Update_stream scrive: lo punta ng_audio_task prima di ogni giro
extern "C" Uint16 *play_buffer = nullptr;

// ---- il temporizzatore di gngeo (timer.c), portato tale e quale ------------
// Tre posti fissi, nessuna allocazione. `ng_timer_count` e' in SECONDI e
// avanza di 1/59,19/16 a ogni fetta di Z80.
#define NG_MAX_TIMER 3
extern "C" double ng_timer_count = 0.0;
static ng_timer_struct ng_timers[NG_MAX_TIMER];
static double ng_timer_inc = 0.0;

extern "C" double ng_timer_get_time(void) { return ng_timer_count; }

extern "C" ng_timer_struct *ng_insert_timer(double duration, int param, void (*func)(int))
{
    for (int i = 0; i < NG_MAX_TIMER; i++)
        if (ng_timers[i].del_it) {
            ng_timers[i].time  = ng_timer_count + duration;
            ng_timers[i].param = param;
            ng_timers[i].func  = func;
            ng_timers[i].del_it = 0;
            return &ng_timers[i];
        }
    return nullptr;                       /* gngeo: "No timer free!" */
}
extern "C" void ng_del_timer(ng_timer_struct *ts) { if (ts) ts->del_it = 1; }
extern "C" void ng_free_all_timer(void)
{
    for (int i = 0; i < NG_MAX_TIMER; i++) ng_timers[i].del_it = 1;
}
extern "C" void ng_timer_reset(int nb_interlace)
{
    ng_timer_count = 0.0;
    ng_timer_inc   = 0.01666 / (double)nb_interlace;   /* timer.c:my_timer */
    ng_free_all_timer();
}
extern "C" void ng_my_timer(void)
{
    ng_timer_count += ng_timer_inc;
    for (int i = 0; i < NG_MAX_TIMER; i++)
        if (!ng_timers[i].del_it && ng_timer_count >= ng_timers[i].time) {
            if (ng_timers[i].func) ng_timers[i].func(ng_timers[i].param);
            ng_timers[i].del_it = 1;
        }
}

// ---- il latch dei comandi fra 68000 (core 1) e Z80 (core 0) ---------------
// ⚠️ FIFO, non un latch singolo: se il 68000 manda due comandi ravvicinati, un
// byte solo ne perde uno. E' la lezione pagata su Out Run, dove il latch
// singolo perdeva il 48% dei comandi sonori.
#define NG_CMD_FIFO 64
static volatile uint8_t  ng_cmd[NG_CMD_FIFO];
static volatile uint32_t ng_cmd_w = 0, ng_cmd_r = 0;
static volatile uint8_t  sound_code = 0, pending_command = 0, result_code = 0;

static inline void ng_sound_command(uint8_t code)      // dal bus del 68000
{
    const uint32_t w = ng_cmd_w;
    if ((uint32_t)(w - ng_cmd_r) >= NG_CMD_FIFO) return;    /* piena: si scarta */
    ng_cmd[w & (NG_CMD_FIFO - 1)] = code;
    ng_cmd_w = w + 1;
}

// memory.c:439-455 — il byte PARI di $320000 e' il codice di risposta del Z80.
// ⚠️ Con l'audio spento era la costante 0x01; appena il Z80 gira bisogna dare
// TUTTO il protocollo, altrimenti quello 0x01 fisso diventa un blocco.
static inline uint8_t ng_sound_result(void)
{
    uint8_t res = result_code;
    if (pending_command) res &= 0x7F;
    return res;
}

// ---- il Z80 sonoro ---------------------------------------------------------
static Z80      snd_cpu;
static uint8_t *z80mem = nullptr;            // 64 KB piatti (mame_z80mem)
static uint16_t z80_bank_reg[4] = { 0x8000, 0xC000, 0xE000, 0xF000 };

// mamez80_interf.c cpu_z80_switchbank: il banco si COPIA nell'immagine piatta.
// ⚠️ la memcpy e' protetta dal confronto con la dimensione della ROM: con m.bin
// da 128 KB gli indici alti uscirebbero dal buffer.
static void ng_z80_switchbank(uint8_t bank, uint16_t port)
{
    if (bank > 3) return;
    z80_bank_reg[bank] = port;
    const size_t sz = MROM_SZ;    /* m.bin: 128 KB, ma 512 su Metal Slug 3 —
                                     con la costante vecchia i banchi alti del
                                     suo driver sonoro non venivano mai copiati
                                     e la musica sarebbe stata quella sbagliata */
    size_t off, dst, len;
    switch (bank) {
    case 0: off = 0x4000 * ((port >> 8) & 0x0F); dst = 0x8000; len = 0x4000; break;
    case 1: off = 0x2000 * ((port >> 8) & 0x1F); dst = 0xC000; len = 0x2000; break;
    case 2: off = 0x1000 * ((port >> 8) & 0x3F); dst = 0xE000; len = 0x1000; break;
    default:off = 0x0800 * ((port >> 8) & 0x7F); dst = 0xF000; len = 0x0800; break;
    }
    if (off < sz) memcpy(z80mem + dst, mrom + off, len);
}

static uint8_t ng_z80_rd(uint16_t a)            { return z80mem[a]; }
static uint8_t ng_z80_op(uint16_t a)            { return z80mem[a]; }
static void    ng_z80_wr(uint16_t a, uint8_t v)
{
    /* la sola RAM del sonoro e' 0xF800-0xFFFF (memory map di gngeo) */
    if (a >= 0xF800) z80mem[a] = v;
}

// memory.c:139-220 — le porte. ⚠️ i banchi si commutano IN LETTURA (0x08-0x0B).
static uint8_t ng_z80_in(uint16_t port)
{
    switch (port & 0xFF) {
    case 0x00: pending_command = 0; return sound_code;
    case 0x04: return YM2610Read(0);          /* stato A   */
    case 0x05: return YM2610Read(1);          /* porta dati*/
    case 0x06: return YM2610Read(2);          /* stato B   */
    case 0x08: ng_z80_switchbank(3, port); return 0;
    case 0x09: ng_z80_switchbank(2, port); return 0;
    case 0x0A: ng_z80_switchbank(1, port); return 0;
    case 0x0B: ng_z80_switchbank(0, port); return 0;
    }
    return 0;
}
static void ng_z80_out(uint16_t port, uint8_t v)
{
    switch (port & 0xFF) {
    case 0x04: YM2610Write(0, v); break;      /* controllo A */
    case 0x05: YM2610Write(1, v); break;      /* dati A      */
    case 0x06: YM2610Write(2, v); break;      /* controllo B */
    case 0x07: YM2610Write(3, v); break;      /* dati B      */
    case 0x0C: result_code = v;   break;
    }
}
static const Z80Bus NG_Z80_BUS = { ng_z80_rd, ng_z80_wr, ng_z80_in, ng_z80_out, ng_z80_op };

// ---- i due agganci che il core YM2610 chiama -------------------------------
static ng_timer_struct *ng_fm_timer[2] = { nullptr, nullptr };

extern "C" void ng_timer_callback_2610(int param)   /* 2610intf.c */
{
    ng_fm_timer[param] = nullptr;
    YM2610TimerOver(param);
}
static void ng_fm_timer_handler(int c, int count, double stepTime)
{
    if (count == 0) {                       /* ferma il timer */
        if (ng_fm_timer[c]) { ng_del_timer(ng_fm_timer[c]); ng_fm_timer[c] = nullptr; }
    } else if (ng_fm_timer[c] == nullptr) { /* avvialo */
        ng_fm_timer[c] = ng_insert_timer((double)count * stepTime, c, ng_timer_callback_2610);
    }
}
// memory.c:74 neogeo_sound_irq — linea di LIVELLO, non impulso.
static volatile int ng_snd_irq = 0;
static void ng_fm_irq_handler(int irq) { ng_snd_irq = irq ? 1 : 0; }

// ---- il task audio (core 0) ------------------------------------------------
static int16_t *ng_snd_buf = nullptr;         // NG_SND_FRAME coppie L/R
static volatile bool ng_snd_run = false;
static TaskHandle_t ng_snd_task_h = nullptr;

// Un giro = un frame sonoro. E' una funzione a se' perche' cosi' il banco di
// prova sul PC (`_verify_gfx/neogeo_harness/mk_ngsnd.py`) puo' chiamare QUESTO
// codice, invece di una sua copia: e' la regola del verificare contro il
// sorgente e non contro una propria copia.
static void ng_audio_step(void)
{
    {
        // 1) i comandi arrivati dal 68000: uno per volta, come fa il task Z80 di
        //    gngeo (NMI + 300 cicli per digerirlo)
        while (ng_cmd_r != ng_cmd_w && ng_snd_run) {
            sound_code = ng_cmd[ng_cmd_r & (NG_CMD_FIFO - 1)];
            ng_cmd_r++;
            pending_command = 1;
            IntZ80(&snd_cpu, INT_NMI);
            ExecZ80(&snd_cpu, 300);
        }

        // 2) un frame di Z80 in 16 fette, col temporizzatore fra una e l'altra
        for (int i = 0; i < NG_Z80_SLICES; i++) {
            // la linea IRQ del YM2610 e' di LIVELLO: si ripropone finche' resta
            // alta e la CPU ha gli interrupt abilitati (idiom di blktiger)
            if (ng_snd_irq && (snd_cpu.IFF & IFF_1)) IntZ80(&snd_cpu, INT_RST38);
            ExecZ80(&snd_cpu, NG_Z80_CYC);
            ng_my_timer();
        }

        // 3) i campioni del frame, scritti direttamente nel buffer di uscita
        play_buffer = (Uint16 *)ng_snd_buf;
        YM2610Update_stream(NG_SND_FRAME);
#if (NG_SND_GAIN_NUM != NG_SND_GAIN_DEN)
        for (int i = 0; i < NG_SND_FRAME * 2; i++) {
            int s = ng_snd_buf[i] * NG_SND_GAIN_NUM / NG_SND_GAIN_DEN;
            if (s >  32767) s =  32767;
            if (s < -32768) s = -32768;
            ng_snd_buf[i] = (int16_t)s;
        }
#endif
        // 4) BLOCCANTE: e' questo a dare il tempo al task
        audio_pce_write(ng_snd_buf, NG_SND_FRAME);
    }
}

static void ng_audio_task(void *arg)
{
    (void)arg;
    while (ng_snd_run) ng_audio_step();
    ng_snd_task_h = nullptr;
    vTaskDelete(nullptr);
}

// avvio/arresto: chiamati da ng_task
static bool ng_sound_begin(char *err, size_t errlen)
{
    if (!z80mem)    z80mem    = (uint8_t *)ng_snd_alloc(0x10000);
    if (!ng_snd_buf) ng_snd_buf = (int16_t *)ng_snd_alloc(NG_SND_FRAME * 2 * sizeof(int16_t));
    if (!z80mem || !ng_snd_buf || !ng_ym2610_alloc()) {
        snprintf(err, errlen, TR("MEMORIA ESAURITA (audio)", "OUT OF MEMORY (audio)"));
        return false;
    }

    // ---- Z80: immagine piatta = i primi 0xF800 byte della M1, poi i banchi --
    memcpy(z80mem, mrom, 0xF800);
    z80_bank_reg[0] = 0x8000; z80_bank_reg[1] = 0xC000;
    z80_bank_reg[2] = 0xE000; z80_bank_reg[3] = 0xF000;
    z80_bus_set(&NG_Z80_BUS);
    ResetZ80(&snd_cpu);
    snd_cpu.IRequest = INT_NONE;
    snd_cpu.IAutoReset = 1;

    // ---- YM2610: 8 MHz, ADPCM-A = v.bin.
    // ⛔⛔ QUI C'ERA IL BUG DELLA MUSICA MANCANTE (trovato con Metal Slug 4).
    //     Il commento diceva "Metal Slug NON ha ADPCM-B: nel .drv la regione 4
    //     e' vuota". La regione 4 vuota NON vuol dire che il gioco non usi il
    //     Delta-T: vuol dire che il Delta-T legge dalle STESSE V-ROM. gngeo lo
    //     scrive nero su bianco (roms.c:1475-1478):
    //         if (r->adpcmb.size == 0) { r->adpcmb.p = r->adpcma.p;
    //                                    r->adpcmb.size = r->adpcma.size; }
    //     Passando `nullptr, 0` il canale Delta-T restava spento per TUTTI i
    //     giochi: sul NeoGeo e' il canale singolo di qualita' alta su cui sta
    //     la MUSICA, mentre i 6 canali ADPCM-A fanno percussioni ed effetti.
    //     Sintomo: effetti perfetti, musica assente.
    // ⚠️ La misura e' VROM_SZ, non una costante: Art of Fighting 2 ha 5 MB di
    //    ADPCM-A e non 8, e passarne una piu' grande del buffer farebbe leggere
    //    l'ADPCM fuori dalla PSRAM.
    ng_timer_reset(NG_Z80_SLICES);
    for (int i = 0; i < 2; i++) ng_fm_timer[i] = nullptr;
    ng_snd_irq = 0;
    ng_cmd_w = ng_cmd_r = 0;
    sound_code = pending_command = result_code = 0;
    // ⭐ con la cache attiva `vrom` e' NULL apposta e i byte arrivano da
    //    adpcm_cache_read(); `VROM_SZ` deve restare la dimensione VERA, perche'
    //    il core ci confronta start/end dei campioni.
    adpcm_cacheA.active = pcm_cache_on ? 1 : 0;
    // ⭐ stessa V-ROM e stessa cache per il Delta-T: `adpcm_cache_read` ignora
    //    il puntatore alla cache e legge da `pcm_cache`, che e' corretto
    //    proprio perche' A e B condividono il file.
    adpcm_cacheB.active = pcm_cache_on ? 1 : 0;
    YM2610Init(8000000, NG_SND_RATE, vrom, VROM_SZ, vrom, VROM_SZ,
               ng_fm_timer_handler, ng_fm_irq_handler);
    YM2610Reset();

    audio_pce_begin();               // codec ES8311 + I2S a 32 kHz
    ng_snd_run = true;
    // ⚠️ stack 16384: dentro ci girano il Z80 e YM2610Update_stream, che ha
    // parecchie variabili locali. I core FM reali sforano gli stack piccoli —
    // e' gia' successo su Bubble Bobble (reboot dopo pochi secondi di musica).
    xTaskCreatePinnedToCore(ng_audio_task, "ng_audio", 16384, nullptr, 5,
                            &ng_snd_task_h, 0);   // core 0: il 68000 sta sull'1
    return true;
}

static void ng_sound_end(void)
{
    ng_snd_run = false;
    for (int i = 0; i < 50 && ng_snd_task_h; i++) vTaskDelay(pdMS_TO_TICKS(10));
    ng_ym2610_free();
}
#endif  // NG_AUDIO

// ============================================================ esecuzione
// ⛔⛔⛔ IL QUADRO SI SPEZZA AL VBLANK, NON ALLA FINE — ed e' la cura della
// «banda scura che lampeggia» di VIEW POINT (2026-09-20).
//
// Sul Neo Geo vero il chip video legge la lista degli sprite **mentre disegna
// le 224 righe visibili**, e il gioco la riscrive **nel vblank**: cosi' il
// quadro mostrato e' sempre coerente. Noi invece eseguivamo tutte e 264 le
// linee — vblank compreso — e disegnavamo DOPO: cioe' fotografavamo la lista
// **a meta' riscrittura**.
// ⭐ Il numero che l'ha provato, dal banco offline: in un quadro «buono» le
// colonne di sfondo sono tre gruppi (8 + 13 + 21 colonne); nel quadro «scuro»
// il primo gruppo ne ha **21** perche' le colonne successive risultano ancora
// marcate ATTACCATE a lui, e la catena `sx += rzx` le porta **fuori schermo**
// (da x=196 fino a oltre 512, con l'avvolgimento a 0x200). Sparisce una fetta
// verticale di sfondo: la banda.
// ⭐⭐ E' lo stesso difetto gia' pagato su OPERATION WOLF, dove produceva un
// lampo ciano a quadri alterni: li' la cura fu identica, spezzare il quadro al
// vblank ([[opwolf_cabinatone_port]]). Il modulo NeoGeo era rimasto indietro.
// ⚠️ Le 264 linee si eseguono TUTTE lo stesso, nello stesso ordine e con lo
// stesso numero di cicli: cambia solo DOVE si fotografa il quadro. Il
// contatore raster continua ad avanzare dentro il frame, quindi il busy-wait
// del BIOS su 0x3C0006 non ne risente.
#define NG_LINE_VBL 224          // le righe visibili: da qui parte il vblank

static void ng_run_attivo(void)
{
    for (cur_line = 0; cur_line < NG_LINE_VBL; cur_line++) m68k_execute(NG_CYC_LINE);
}

static void ng_run_vblank(void)
{
    for (; cur_line < NG_LINES; cur_line++) m68k_execute(NG_CYC_LINE);
    pd4990a_addretrace();            // il calendario avanza di un frame
    // emu.c:228 — il bit 3 di irq2control blocca il contatore di animazione
    if (!(irq2control & 0x8) && (++anim_div % (fc_speed ? fc_speed : 8)) == 0) frame_cnt++;
    m68k_set_irq(1);                 // vblank: la abbassa l'ack (ng_iack), non noi
    m68k_execute(NG_CYC_VBL);
}

// ============================================================ task
static void ng_task(void *arg)
{
    (void)arg;
    char err[96] = { 0 };

    #define ALIGN_UP(v, a) (((v) + (a) - 1) & ~((size_t)(a) - 1))
    fb_sz = ALIGN_UP((size_t)NG_W * NG_H * 2, 128);
    gb_sz = ALIGN_UP((size_t)GW * GH * 2, 128);

    lcd.clear_fb_black();
    // scritta di caricamento unica per tutti i giochi ARCADE, centrata:
    // "LOADING...SD" = 12 caratteri x 8 px x scala 6 = 576 px di larghezza
    ng_text((LCD_H_RES - 12 * 8 * 6) / 2, (LCD_V_RES - 8 * 6) / 2,
            TR("CARICO DA SD", "LOADING...SD"), 0xFFFF, 6);

    // fb: 176 KB, ed e' il buffer PIU' CALDO di tutti — ~240.000 scritture per
    // frame (90.112 del backdrop + ~148.000 pixel di sprite) contro le ~15.000
    // letture di VRAM e work RAM messe insieme. Per questo si serve per PRIMO
    // sulla RAM interna; se non ce n'e' abbastanza (con la riserva per stack,
    // DSI e bridge) va in PSRAM e il resto se la prende.
    // ⚠️ allineato a 128: sotto c'e' esp_cache_msync, che pretende indirizzo e
    // dimensione multipli della linea di cache.
    if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > fb_sz + NG_INT_RESERVE)
        fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_INTERNAL);
    if (!fb) fb = (uint16_t *)heap_caps_aligned_alloc(128, fb_sz, MALLOC_CAP_SPIRAM);
    if (!fb) ng_fatal(TR("MEMORIA ESAURITA (framebuffer)", "OUT OF MEMORY (framebuffer)"));
    memset(fb, 0, fb_sz);

    if (!ng_alloc_ram(err, sizeof(err))) ng_fatal(err);
    if (!ng_load(err, sizeof(err)))      ng_fatal(err);

    // ⭐⭐⭐ BACKUP RAM "TAMPONATA A BATTERIA" (file opzionale sulla SD).
    // Sul NeoGeo la backup RAM e' alimentata da una batteria e conserva i dati
    // fra un'accensione e l'altra: per il gioco non e' MAI il primo avvio.
    // Da noi partiva azzerata ogni volta, ed e' esattamente questo a far
    // scattare la protezione dei giochi SNK (NeoGeo Dev Wiki, Slot check
    // security): al primo avvio il gioco forza un reset del watchdog e, non
    // arrivando, mostra "ORIGINAL SNK BOARDS ONLY" e si blocca per sempre.
    // Metal Slug 2 faceva esattamente questo. Con una backup RAM gia' "vissuta"
    // parte al primo colpo, senza bisogno di emulare il watchdog.
    // Il file lo produce l'harness sul PC (mk_ngtest.py con NG_SRAMOUT).
    // Se manca non succede nulla: si parte azzerati, come prima.
    {
        char sp[56];
        snprintf(sp, sizeof(sp), "/sdcard/neogeo/%s/sram.bin", G->dir);
        sd_read_exact(sp, sram, SRAM_SZ);      // manca il file -> sram resta a 0
    }

    // ⛔ NIENTE scambio di meta' sul BIOS: gngeo lo carica tale e quale dallo zip
    // (roms.c usa gn_unzip_file_malloc diretto). Lo scambio vale solo per la
    // P-ROM, ed e' il .drv a prescriverlo (lo fa gia' romconv_neogeo.py).
    // ⚠️ La conversione della S-ROM va fatta PRIMA delle cache: si appoggia a
    // una copia temporanea in PSRAM (512 KB con Metal Slug 3) e le cache, che
    // prendono tutto lo spazio che trovano, gliela farebbero fallire.
    if (!converti_fix(fix_bios, FIXBIOS_SZ, fix_usage_b) ||
        !converti_fix(fix_game, FIXROM_SZ,  fix_usage_g))
        ng_fatal(TR("PSRAM ESAURITA (conversione S-ROM)", "PSRAM FULL (S-ROM conversion)"));

    // ⭐ sprite da SD per i set che non entrano in PSRAM (Metal Slug 2: 32 MB).
    // ⚠️ il percorso e' FATFS, senza il prefisso /sdcard che vuole sd_read_exact.
    // ⚠️ PRIMA i campioni, POI gli sprite, e non e' un dettaglio di stile: la
    // cache ADPCM chiede 4 MB e basta, quella degli sprite si prende tutto
    // quello che trova e, se non basta, scende da sola per gradi. Nell'ordine
    // opposto la seconda si ritroverebbe le briciole.
    if (G->pcm_cache) {
        char vp[48];
        snprintf(vp, sizeof(vp), "/neogeo/%s/v.bin", G->dir);
        if (!gfx_cache_init(&pcm_cache, vp, NG_PCM_BANK, NG_PCM_CACHE))
            ng_fatal(TR("CACHE ADPCM: v.bin non leggibile da SD", "ADPCM CACHE: v.bin unreadable from SD"));
        pcm_cache_on = true;
    }
    if (G->spr_cache) {
        char cp[48];
        snprintf(cp, sizeof(cp), "/neogeo/%s/c.ctile", G->dir);
        if (!gfx_cache_init(&spr_cache, cp, NG_SPR_BANK, NG_SPR_CACHE))
            ng_fatal(TR("CACHE SPRITE: c.ctile non leggibile da SD", "SPRITE CACHE: c.ctile unreadable from SD"));
        spr_cache_on = true;
    }

#if NG_USE_CUSAGE
    // magic 'C U 0 9' scritto little-endian dal converter: se non torna si
    // ignora la mappa e si disegna tutto (piu' lento, mai sbagliato).
    {
        const uint32_t magic = (uint32_t)cusage_raw[0] | ((uint32_t)cusage_raw[1] << 8) |
                               ((uint32_t)cusage_raw[2] << 16) | ((uint32_t)cusage_raw[3] << 24);
        tile_usage = (magic == 0x43553039u) ? (const uint32_t *)(cusage_raw + 4) : nullptr;
    }
#endif

    memcpy(game_vector, prom, VECTOR_SZ);   // i vettori del gioco, da ripristinare
    memcpy(prom, bios, VECTOR_SZ);          // all'avvio valgono quelli del BIOS

#if NG_HAS_PPA
    ppa_client_config_t pc = {};
    pc.oper_type = PPA_OPERATION_SRM;
    pc.max_pending_trans_num = 1;
    ppa_ok = (ppa_register_client(&pc, &ppa) == ESP_OK);
    // ⚡ la callback di fine trasferimento: se non si registra si resta col
    // modo bloccante di prima, che funziona — solo piu' lento.
    if (ppa_ok) {
        ppa_fatto = xSemaphoreCreateBinary();
        if (ppa_fatto) {
            ppa_event_callbacks_t cbs = {};
            cbs.on_trans_done = ng_ppa_done;
            ppa_async = (ppa_client_register_event_callbacks(ppa, &cbs) == ESP_OK);
        }
    }
    // ⭐⭐⭐ L'INTERRUTTORE CHE DISCRIMINA (2026-09-20, caso «banda scura che
    // lampeggia in VIEW POINT»).
    //   1 = il PPA scrive **DENTRO il framebuffer che il pannello sta leggendo**
    //       (veloce: nessuna copia, ma nessuna protezione dalla scansione)
    //   0 = il PPA scrive in `gamebuf` e poi ci pensa `lcd_draw_bitmap`, cioe'
    //       **la stessa strada del MENU**
    // ⭐ Il referto dice che **nel menu non c'e' nessun problema** e che la banda
    // compare solo in gioco: fra le due situazioni questa e' LA differenza, ed
    // e' l'unica cosa che le distingue ([[feedback_una_modifica_per_flash]]:
    // quando un difetto colpisce alcuni casi e non altri, la cura sta in cio'
    // che li DISTINGUE).
    // ⚠️ Con 0 si paga una copia da 917 KB per quadro: se la banda sparisce ma
    // gli fps crollano, la causa e' provata e la cura definitiva e' il DOPPIO
    // framebuffer del pannello (che qui e' uno solo: `num_fbs = 1`).
    #define NG_PPA_DIRETTO 1
#if NG_PPA_DIRETTO
    panel_fb = lcd.get_frame_buffer();
#else
    panel_fb = nullptr;              // il gamebuf viene allocato qui sotto
#endif
#endif
    // il gamebuf serve SOLO se il PPA non scrive diretto nel pannello
    // ⚠️ ...e ANCHE quando si scavalca il PPA con NG_SCALA_SW: senza, la scala
    // software scriverebbe in un puntatore nullo. E' il tipo di dettaglio che
    // trasforma una prova diagnostica in uno schermo nero, cioe' in un flash
    // buttato ([[feedback_esistere_non_e_funzionare]]: l'interruttore c'e', ma
    // funziona?).
    if (!ppa_ok || !panel_fb || NG_SCALA_SW) {
        gamebuf = (uint16_t *)heap_caps_aligned_alloc(128, gb_sz, MALLOC_CAP_SPIRAM);
        if (gamebuf) memset(gamebuf, 0, gb_sz);
    }

    // ---- reset dello stato (il modulo deve poter ripartire pulito) ----
    vptr = rbuf = 0; vmodulo = 1;
    bank_base = 0x100000; pal_bank = 0; fix_from_bios = 1; sram_lock = 0;
    /* la RAM di cartuccia PVC riparte azzerata, come device_reset() di MAME */
    if (pvc_ram) memset(pvc_ram, 0, PVC_WORDS * 2);
    /* protezione di Metal Slug X: si accende solo per il suo set, e riparte col
       contatore e il comando a zero (il costruttore di mslugx_prot_device). */
    mslugx_prot = G->prot_mslugx ? 1 : 0;
    mslugx_counter = mslugx_command = 0;
    cur_line = frame_cnt = anim_div = 0;
    fc_speed = 8; irq2control = 0; anim_disabled = 0;
    r_io = w_video = w_pal = w_ram = n_irq = 0;

    /* la LUT parte allineata alla palette RAM (azzerata dall'allocazione):
       da qui in poi la tengono aggiornata le scritture, voce per voce */
    for (int b = 0; b < 2; b++) for (int i = 0; i < 4096; i++) ng_pal_touch(b, i);

    pd4990a_init();                  // orologio: prende data e ora dal sistema

    // ⚠️ m68k_set_tables() PRIMA di m68k_init(): e' init a costruire la tabella
    // dei salti, e senza puntatori validi scriverebbe a indirizzo 0.
    m68k_bus_set(&NG_BUS);
    m68k_set_tables(m68k_jump, m68k_cyc);
    m68k_init();
    m68k_set_cpu_type(M68K_CPU_TYPE_68000);
    m68k_pulse_reset();              // SP e PC arrivano dai vettori del BIOS

#if NG_AUDIO
    // dopo il reset del 68000: il Z80 sonoro parte con la sua CPU gia' pronta a
    // ricevere il primo comando, e il task sul core 0 comincia a scandire il
    // tempo con audio_pce_write
    if (!ng_sound_begin(err, sizeof(err))) ng_fatal(err);
#endif

#if NG_PROF
    // campionata UNA VOLTA: heap_caps_get_free_size prende il lock dell'heap e
    // non va in un ciclo di disegno ([[feedback_no_costly_calls_in_render]]).
    ngp_lib_kb = (uint32_t)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024);
#endif
    // ⚡ si registra l'evento di fine scansione del pannello: serve al
    // sincronismo che toglie il tearing (vedi la nota dentro il ciclo).
    // Se il pannello non lo offre, vsync_wait() torna subito e non cambia nulla.
    lcd.vsync_begin();
    bt_input_begin();
    lcd.clear_fb_black();            // toglie le scritte di caricamento

    int64_t start_held_since = 0;
    uint32_t fcount = 0;

    for (;;) {
        const int64_t t0 = esp_timer_get_time();

        ng_read_inputs();
#if NG_PROF
        // ⚠️ I tempi si prendono QUI, prima dell'attesa di pacing in fondo al
        // ciclo: dopo, il totale sarebbe sempre FRAME_US e non direbbe niente.
        const int64_t p_a = esp_timer_get_time();
#endif
        ng_run_attivo();            // le 224 righe VISIBILI: non tocca `fb`
#if NG_PROF
        const int64_t p_b = esp_timer_get_time();
#endif
        // ⚡ QUI si aspetta l'acceleratore, non prima: l'emulazione del quadro si
        // e' gia' sovrapposta al suo lavoro. Da questa riga in poi `fb` e il
        // pannello tornano nostri.
        ng_ppa_attendi();
#if NG_PROF
        ng_perf_disegna();          // ora il pannello e' libero davvero
        const int64_t p_c = esp_timer_get_time();
#endif
#if NG_VIDEO_HALF_RATE
        if ((fcount & 1) == 0)
#endif
        {
            ng_render();
            ng_draw_vol_bar();
#if NG_PROF
            const int64_t p_d = esp_timer_get_time();
#endif
            // ⚡⚡⚡ SINCRONISMO COL PANNELLO — la cura del TEARING (2026-09-20).
            // Il pannello ha UN SOLO framebuffer e il PPA ci scrive DENTRO
            // mentre lui lo scandisce: dove i due si incrociano resta una riga
            // di strappo. Finche' il gioco gira a 60 Hz tondi quella riga sta
            // ferma e non si nota; il Neo Geo pero' gira a **59,1856 Hz**, e la
            // differenza fa SCORRERE lo strappo lungo lo schermo ~0,8 volte al
            // secondo. Con lo sfondo in movimento l'utente lo vede come un
            // lampeggio — ed e' esattamente il referto: «solo con oggetti in
            // movimento».
            // ⭐ Aspettando il «refresh done» si scrive quando il pannello e'
            // appena ripartito dall'alto: il PPA riempie 588 righe in ~6 ms
            // contro le 600 in 16,7 ms della scansione, cioe' va tre volte piu'
            // veloce e da li' in poi non viene mai raggiunto.
            // ⚠️ Costa al massimo un'attesa breve e ha un timeout: se il
            // pannello non offrisse l'evento, `vsync_wait()` torna subito.
#if NG_PROF
            const int64_t p_v0 = esp_timer_get_time();
#endif
            // ⛔⛔ REVOCATA (2026-09-20, stesso giorno): l'attesa del pannello
            // ha fatto scendere gli fps da 58 a **54** e il lampeggio e'
            // rimasto identico. Due referti dicono che non era quella la causa:
            // il difetto sono **bande VERTICALI**, e il tearing da' una riga
            // ORIZZONTALE. Una cura che peggiora si toglie, non si tiene
            // "perche' e' comunque piu' corretta"
            // ([[feedback_ottimizzare_contando_accessi]] caso 3: revocata).
            // ⭐ Il meccanismo resta vero e il codice del driver resta li'
            // (`lcd.vsync_begin()` / `vsync_wait()`): se un giorno servisse
            // contro un tearing VERO, basta togliere il commento a questa riga.
            // lcd.vsync_wait();
#if NG_PROF
            // ⚠️ L'attesa del pannello NON e' lavoro: e' tempo in cui il core
            // sta fermo, e prima lo passava comunque nel pacing in fondo al
            // ciclo. Contarla dentro SCA farebbe schizzare CAR al 100% e
            // renderebbe l'overlay illeggibile proprio mentre serve
            // ([[feedback_fps_a_passo_fisso_sono_ciechi]]: la misura deve dire
            // quanto MANCA a rompersi, non quanto si e' aspettato apposta).
            const int64_t p_vsync = esp_timer_get_time() - p_v0;
#else
            const int64_t p_vsync = 0;
#endif
            ng_scale();
            ng_flush();
#if NG_PROF
            // ⭐ L'ATTESA del PPA (p_c - p_b) finisce in **SCA** insieme al suo
            // avvio: cosi' SCA misura quanto il PPA costa DAVVERO al core, non
            // quanto ci mette il chip. Se ora SCA crolla, il tempo speso prima
            // era attesa pura — ed e' proprio cio' che si sta verificando.
            ng_perf_tick((uint32_t)(p_b - p_a) + ngp_vbl_us, (uint32_t)(p_d - p_c),
                         (uint32_t)((esp_timer_get_time() - p_d - p_vsync) + (p_c - p_b)));
#endif
        }
        // ⭐⭐⭐ I CICLI DEL VBLANK GIRANO **DOPO** IL DISEGNO.
        // E' qui che il gioco riscrive la lista degli sprite: se li eseguissimo
        // prima di disegnare — com'era fino al 2026-09-20 — fotograferemmo la
        // lista a meta' riscrittura, e le colonne dello sfondo resterebbero
        // agganciate al gruppo sbagliato finendo fuori schermo. E' la banda.
#if NG_PROF
        const int64_t p_g = esp_timer_get_time();
#endif
        ng_run_vblank();
#if NG_PROF
        // ⚠️ Il vblank e' emulazione a tutti gli effetti, ma gira DOPO la
        // misura del quadro: si mette da parte e si somma a EMU al giro
        // successivo, o il bilancio dell'overlay non chiuderebbe piu' — e il
        // primo controllo di un profilatore e' proprio che il bilancio chiuda
        // ([[feedback_ottimizzare_contando_accessi]] caso 7).
        ngp_vbl_us = (uint32_t)(esp_timer_get_time() - p_g);
#endif

        // USCITA: START TENUTO 3 SECONDI (START serve anche al gioco, quindi
        // conta la durata). Stessa convenzione di Black Tiger / Bubble Bobble.
        if (bt_get_buttons() & B_START) {
            if (!start_held_since) start_held_since = esp_timer_get_time();
            else if (esp_timer_get_time() - start_held_since >= 3000000) break;
        } else start_held_since = 0;

        // pacing a 59,1856 Hz
        const int64_t due = t0 + FRAME_US;
        int64_t left = due - esp_timer_get_time();
        if (left > 2000) vTaskDelay(pdMS_TO_TICKS((left - 1000) / 1000));
        while (esp_timer_get_time() < due) { /* rifinitura */ }
        // ⚠️ Respiro per il watchdog: vTaskDelay(1), non taskYIELD() (che NON
        // alimenta il task IDLE). Ogni 8 frame: il busy-wait del pacing tiene il
        // core occupato e cedere di rado non basta.
        if ((++fcount & 7) == 0) vTaskDelay(1);
    }

#if NG_AUDIO
    ng_sound_end();                  // ferma il task del core 0 prima di uscire
#endif
    // ⚠️ USCITA: si aspetta l'ultimo trasferimento prima di ripulire lo schermo.
    // Col PPA non bloccante c'e' sempre una strada di uscita che lo lascia in
    // volo, e pulire il pannello mentre lui ci scrive lascerebbe l'ultimo quadro
    // a meta' ([[feedback_init_una_volta_sola_vs_rientro]]: una modifica che
    // cambia uno stato condiviso non e' finita finche' non si scrive anche
    // l'uscita).
    ng_ppa_attendi();
    lcd.clear_fb_black();
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

// Il gioco si sceglie PRIMA di creare il task: il task legge G una volta sola,
// all'avvio, e da li' in poi non cambia piu' (si esce con esp_restart).
static void ng_start_game(int idx)
{
    if (idx < 0 || idx >= NG_NGAMES) idx = 0;
    G = &NG_GAMES[idx];
    // core 1, stack generoso: qui girano il 68000 e tutto il render
    xTaskCreatePinnedToCore(ng_task, "neogeo", 16384, nullptr, 5, nullptr, 1);
}

void neogeo_start(void)   { ng_start_game(0); }   // Metal Slug
void neogeo2_start(void)  { ng_start_game(1); }   // Metal Slug 2
void aof2_start(void)     { ng_start_game(2); }   // Art of Fighting 2
void sonicwi2_start(void) { ng_start_game(3); }   // Sonic Wings 2 / Aero Fighters 2
void mslug3_start(void)   { ng_start_game(4); }   // Metal Slug 3
void mslug4_start(void)   { ng_start_game(5); }   // Metal Slug 4
void mslug5_start(void)   { ng_start_game(6); }   // Metal Slug 5 (NEO-PVC)
void blazstar_start(void) { ng_start_game(7); }   // Blazing Star
void pbobblen_start(void) { ng_start_game(8); }   // Puzzle Bobble
void mslugx_start(void)   { ng_start_game(9); }   // Metal Slug X (protezione ALTERA)
void mslug3b6_start(void) { ng_start_game(10); }  // "Metal Slug 6" (bootleg di MS3)
void viewpoin_start(void) { ng_start_game(11); }  // View Point (Sammy/Aicom 1992)

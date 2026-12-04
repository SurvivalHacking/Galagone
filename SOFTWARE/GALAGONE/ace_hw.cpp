// ============================================================================
// ace_hw.cpp — Space Ace ROM-driven, MILESTONE 1 (bring-up).
//
// Emula l'hardware Cinematronics di Space Ace = STESSO di Dragon's Lair:
//   Z80 @4MHz + LD-V1000. Mappa memoria (da Daphne lair.cpp, classi ace/sae):
//     0x0000-0x9FFF ROM (sa_a3_u1..u5)   0xA000-0xAFFF RAM
//     READ  C008 = joystick / query SKILL (Space Ace)   C010 = fire/coin + strobe
//           C020 = LD-V1000 status/dati
//     WRITE E000 = sound data (ignor.)   E010 = sound latch + select dip (0x0E->A,0x0F->B a C000)
//           E020 = comando LD-V1000       E030-E03F = LED scoreboard (ignor. in M1)
//   LD-V1000 (da Daphne ldv1000.cpp): comandi 0xF7 SEARCH, 0xFD PLAY, 0xC2 GET-FRAME,
//   cifre codificate (0x3F=0..0x5F=9), ready = bit7 di 'out'; strobe status(0x40)/
//   command(0x80) su C010 temporizzati nel campo.
//
// Guida a slice con ExecZ80 (EXECZ80 in Z80.h); IRQ di campo iniettato a mano
// (IntZ80 INT_RST38 se IFF_1) — modello della M1 di DL, gia' riuscita.
// ============================================================================
#include <Arduino.h>
#include "lingua.h"   // TR(): scelta della difficolta' in italiano / inglese
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_system.h"           // esp_restart (uscita al menu)
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "font8x8.h"
#include "input_bt.h"
#include "audio_pce.h"            // audio_pce_begin / audio_pce_write (ES8311)
#include "ace_hw.h"
#include "ace_rom.h"

extern "C" {
#include "cpus/z80/Z80.h"
}
// FUORI dall'extern "C": z80_bus.h e' C++ (usa la struct Z80Bus). Includendolo
// dentro il blocco, ace_hw chiedeva al linker il simbolo NON decorato
// `z80_bus_set` mentre z80_bus.cpp ne definisce quello decorato
// `_Z11z80_bus_setPK6Z80Bus` -> undefined reference.
#include "z80_bus.h"

// Decoder JPEG hardware del P4 (M3 video)
#if __has_include("driver/jpeg_decode.h")
  #include "driver/jpeg_decode.h"
  #include "esp_cache.h"
  #define ACE_HW_JPEG 1
#else
  #define ACE_HW_JPEG 0
#endif

// ---- parametri video (come daphne_poc) ----
#define ACE_W          800
#define ACE_H          600
#define ACE_H_ALLOC    608         // altezza alloc arrotondata al MCU 16px del JPEG
#define ACE_IN_BUF_MAX (512 * 1024)
#define ACE_SWAP       1           // byte-swap RGB565 in uscita dal JPEG HW
#define ACE_OVERLAY    0           // 1 = overlay diagnostico (M2); 0 = video pulito (M3)
#define ACE_FASTBOOT   1           // 1 = salta la diagnosi di boot del ROM (~31s) -> attract subito
#define ACE_ONE_COIN   1           // 1 = patch ROM: 1 moneta = 1 credito (il ROM vuole min. 2)

// Guadagni del MIX audio, in ottavi (x/8). Unico posto da toccare per il bilanciamento.
// Storia: gli effetti erano a 4/8 (troppo bassi), poi 8/8, ora 14/8 su richiesta.
// L'AY satura a ~21465 su 3 canali: 14/8 -> ~37564, quindi i picchi degli effetti
// clippano un po' (sono raffiche brevi: mossa/coin/energize -> e' voluto, "da cabinato").
// La scena scende a 5/8 per lasciargli spazio senza schiacciare musica e voce.
#define ACE_GAIN_SFX   14          // effetti AY-3-8910 (mosse) — ALZARE QUI se ancora bassi
#define ACE_GAIN_SCENE 5           // musica/voce dal disco

extern jd9165_lcd lcd;

// ---- memoria Z80 (64KB) — PUNTATORE allocato solo all'avvio di Space Ace, MAI in
// .bss permanente: un array statico da 64KB ruberebbe RAM interna al PCE/DL anche
// quando non servono (regressione nota della M1 di DL, FIX#6). OpZ80_INL lo deref.
extern "C" uint8_t *ace_z80mem;
uint8_t            *ace_z80mem = nullptr;

static Z80 cpu;

// ============================================ LD-V1000 (minimale, da ldv1000.cpp)
static uint8_t  ldv_out   = 0xFC;      // PARK + READY (bit7 = ready)
static uint8_t  ldv_stack[16];
static int      ldv_sp    = 0;
static char     ldv_digits[8];         // frame in ascii accumulato dalle cifre
static volatile int ldv_seek = 0;      // ultimo frame cercato (letto anche dal video/diag)
static volatile int ldv_cur = 0;       // frame corrente del disco (letto cross-core dal video)
static int      ldv_acc   = 0;         // accumulatore fps (23.976 su campi 60Hz)
static int      ldv_spd_n = 1, ldv_spd_d = 1;   // velocita' di riproduzione (0xA1..0xA7)
static int      ldv_autostop = 0;      // frame di AUTO STOP (0xF3); 0 = nessuno
static volatile bool ldv_play = false; // in play (letto anche dal diag)
static char     ldv_cmd[12] = "---";   // ultimo comando (per overlay)
static uint32_t ldv_cmdcnt = 0;

// dip / input / misc
// DIP (ACTIVE LOW). Valori ricavati DAL ROM disassemblato, vedi ace_select_difficulty().
// (Le vecchie note "switchB=0xFE = 5 vite" e "0x22 = credito facile" erano SBAGLIATE:
//  le vite stanno su DIP-A bit1 e 0x22 aveva bit0=0 = 3 monete/credito. Rimosse.)
//   DIP-A (A010) bit0: COINAGE (1A48). Il ROM fa A = (bit0?0:1)+1 e da' il credito quando
//                      monete > A -> bit0=1 = 2 monete/credito, bit0=0 = 3 monete/credito.
//                      **bit0 DEVE stare a 1**: con ACE_ONE_COIN (INC A -> NOP) diventa
//                      A=0 = 1 moneta/credito. Con bit0=0 resterebbero 2 monete.
//   DIP-A        bit1: 0 = 5 vite / 1 = 3 vite   (era 0x22 -> bit1=1 = 3 vite per sbaglio!)
//   DIP-B (A011) bit5: 0 = vite infinite (il ROM salta il DEC a 1520) / 1 = vite calano
//   DIP-B        bit4: 0 = FREE PLAY (1A38: salta la coinage). Noi lo teniamo a 1.
//   DIP-B        bit0: 0 = LD-V1000 (il player che emuliamo). NON toccare.
// Sovrascritti da ace_select_difficulty() secondo FACILE/NORMALE.
static uint8_t sw_a     = 0x21;        // bit0=1 coinage minima + bit1=0 -> 5 vite
static uint8_t sw_b     = 0xFE;        // bit5=1 -> vite calano (NORMALE), bit4=1 -> no free play
static uint8_t snd_latch= 0;
static uint8_t joyskill = 0xFF;        // C008 idle (active-low): UP0/DOWN1/LEFT2/RIGHT3/FIRE4 + skill5/6/7
static uint8_t g_ace_skill = 0x40;     // skill scelta a inizio: Captain0x40 / Cadet0x20 / Ace0x80 (bit C008)
static volatile uint8_t misc_val    = 0x3F; // C010: start0/1, coin2/3 (active-low) + strobe6/7
static volatile uint8_t misc_inputs = 0x3F; // parte non-strobe di C010, composta dal gamepad ogni campo

// scoreboard catturato dai LED E030-E03F (feedback reale: credito sale con la moneta)
// overlay volume (COIN+SU/GIU). SOLO 32bit volatile: li scrive il task input (core1) e li
// legge il task video (core0) -> niente int64 cross-core (lezione DL: letture "strappate").
static volatile int      g_vol_pct      = 0;
static volatile uint32_t g_vol_until_ms = 0;

static volatile uint8_t sb_cred_t = 0, sb_cred_u = 0, sb_lives = 0;
static char sb_score[8] = "000000";

// bit gamepad (come daphne_poc / input_bt)
#define ABT_LEFT  0x01
#define ABT_RIGHT 0x02
#define ABT_UP    0x04
#define ABT_DOWN  0x08
#define ABT_FIRE  0x10
#define ABT_START 0x20
#define ABT_COIN  0x40

static int ldv_digit_of(uint8_t v)
{
    switch (v) {
        case 0x3F: return 0; case 0x0F: return 1; case 0x8F: return 2; case 0x4F: return 3;
        case 0x2F: return 4; case 0xAF: return 5; case 0x6F: return 6; case 0x1F: return 7;
        case 0x9F: return 8; case 0x5F: return 9;
    }
    return -1;
}
static void ldv_add_digit(int d)       // shift-in come nel LD-V1000 (5 cifre)
{
    for (int i = 0; i < 4; i++) ldv_digits[i] = ldv_digits[i + 1];
    ldv_digits[4] = (char)('0' + d);
    ldv_digits[5] = 0;
}
static void ldv_clear(void)   { memset(ldv_digits, 0, sizeof(ldv_digits)); }
static void ldv_push(uint8_t v){ if (ldv_sp < 15) ldv_stack[ldv_sp++] = v; }

static uint8_t ldv_read(void)          // C020: pop dallo stack o stato corrente
{
    if (ldv_sp > 0) return ldv_stack[--ldv_sp];
    return ldv_out;
}

static void ldv_write(uint8_t v)       // E020: comando al LD-V1000
{
    if (ldv_out & 0x80) {              // ready -> accetta comando
        ldv_out &= 0x7F;              // ricevuto un comando -> non piu' ready
        int d = ldv_digit_of(v);
        if (d >= 0) { ldv_add_digit(d); strcpy(ldv_cmd, "DIGIT"); return; }
        switch (v) {
            case 0xF7:                 // SEARCH (instant seek, come DL)
                ldv_seek = atoi(ldv_digits);
                ldv_cur  = ldv_seek; ldv_play = false; ldv_acc = 0;
                ldv_spd_n = 1; ldv_spd_d = 1; ldv_autostop = 0;
                ldv_out  = 0xD0;       // search succeeded
                ldv_clear(); strcpy(ldv_cmd, "SEARCH"); ldv_cmdcnt++;
                break;
            case 0xFD:                 // PLAY
                ldv_play = true; ldv_spd_n = 1; ldv_spd_d = 1;
                ldv_out = 0x64; strcpy(ldv_cmd, "PLAY"); ldv_cmdcnt++;
                break;
            // AUTO STOP: riproduci FINO al frame nei digit, poi fermati da solo.
            // NB: **Space Ace NON lo usa** (verificato: la tabella comandi del ROM a 0x1100
            // non contiene F3; il "LD A,F3" che avevo trovato a 0x2192 era un byte di DATI
            // letto per errore come istruzione). Implementato lo stesso perche' e' un comando
            // vero del LD-V1000 (daphne ldv1000.cpp) e costa nulla, ma NON e' la causa del
            // taglio dell'attract: quello e' a TEMPO, deciso dal ROM (vedi ace_run_field).
            // Da daphne: prende il frame bufferizzato, AVVIA il play, status 0x54; poi a ogni
            // vsync, se frame_corrente >= autostop -> pausa + status 0x65.
            case 0xF3:
                ldv_autostop = atoi(ldv_digits);
                ldv_clear();
                ldv_play = true; ldv_spd_n = 1; ldv_spd_d = 1;
                ldv_out  = 0x54;       // autostop attivo
                strcpy(ldv_cmd, "AUTOSTP"); ldv_cmdcnt++;
                break;
            // play a velocita' variabile (0xA1..0xA7). Il ROM usa A3 (1X) e A6 (4X).
            // A3: se il disco e' fermo, FORWARD 1X lo avvia (status 0x2E), come daphne.
            case 0xA3:
                if (!ldv_play) { ldv_play = true; ldv_out = 0x2E; }
                ldv_spd_n = 1; ldv_spd_d = 1; strcpy(ldv_cmd, "FWD1X");
                break;
            case 0xA1: ldv_spd_n = 1; ldv_spd_d = 4; strcpy(ldv_cmd, "FWD1/4"); break;
            case 0xA2: ldv_spd_n = 1; ldv_spd_d = 2; strcpy(ldv_cmd, "FWD1/2"); break;
            case 0xA4: ldv_spd_n = 2; ldv_spd_d = 1; strcpy(ldv_cmd, "FWD2X");  break;
            case 0xA5: ldv_spd_n = 3; ldv_spd_d = 1; strcpy(ldv_cmd, "FWD3X");  break;
            case 0xA6: ldv_spd_n = 4; ldv_spd_d = 1; strcpy(ldv_cmd, "FWD4X");  break;
            case 0xA7: ldv_spd_n = 5; ldv_spd_d = 1; strcpy(ldv_cmd, "FWD5X");  break;
            case 0xF9:                 // REJECT: park (daphne non ferma davvero il disco)
                ldv_out = 0x7C; strcpy(ldv_cmd, "REJECT");
                break;
            case 0xA0: case 0xFB: case 0xFE:  // pause / stop
                ldv_play = false; ldv_out = 0x65; strcpy(ldv_cmd, "PAUSE");
                break;
            case 0xC2: {               // GET CURRENT FRAME -> 5 cifre (alta popata per prima)
                char s[8]; snprintf(s, sizeof(s), "%05d", ldv_cur);
                ldv_push(s[4]); ldv_push(s[3]); ldv_push(s[2]); ldv_push(s[1]); ldv_push(s[0]);
                strcpy(ldv_cmd, "GETFR");
                break;
            }
            case 0xBF: ldv_clear(); strcpy(ldv_cmd, "CLEAR"); break;
            case 0xFF: ldv_out |= 0x80; break;      // no-entry -> ready
            default:   strcpy(ldv_cmd, "?");        break;
        }
    } else {                           // non-ready: solo 0xFF ci riporta ready
        if (v == 0xFF) ldv_out |= 0x80; else ldv_out &= 0x7F;
    }
}

// ============================================ LAYOUT ASSET SD (/sdcard/ace/)
// ace.meta = "SEG_FRAMES nframes ld_start" (scritto dai converter build_ace_video2.py /
// build_ace_audio.py). Serve sia al video (segNNN.mjpg) sia all'audio (segNNN.pcm),
// quindi sta FUORI da ACE_HW_JPEG.
static int      ace_seg_frames = 1000, ace_nframes = 0, ace_ld_start = 2;

static bool ace_load_meta(void)
{
    FILE *f = fopen("/sdcard/ace/ace.meta", "r");
    if (!f) return false;
    int sf = 0, nf = 0, ls = 2;
    int n = fscanf(f, "%d %d %d", &sf, &nf, &ls);
    fclose(f);
    if (n != 3 || sf <= 0 || nf <= 0) return false;
    ace_seg_frames = sf; ace_nframes = nf; ace_ld_start = ls;
    return true;
}

// ============================================ AUDIO DI SCENA (musica/voce dal disco)
// /sdcard/ace/segNNN.pcm = s16le STEREO 32kHz, segmentati come i .mjpg (stesso
// SEG_FRAMES). File separati e non un unico da 182MB: su FAT il seek profondo in un
// file enorme e' lentissimo (lezione Dragon's Lair, che con dl.mjpg da 1.1GB rallentava).
//
// MAPPING LINEARE (verificato offline 2026-07-14, vedi build_ace_audio.py):
//   ace.m2v ha 58643 frame ma il CONTENUTO finisce al ~34108: dopo c'e' solo nero
//   (24533 frame duplicati). ace.ogg dura 1422.74s == i 34110 frame vivi @23.976.
//   => sample(f) = f / (24000/1001) * 32000 = f*4004/3   (esatto in interi)
// Il "mapping non lineare" sospettato era solo la coda nera che gonfiava la durata.
// I segmenti >= 35 non hanno .pcm (video nero) -> silenzio, senza ritentare la fopen
// (una fopen fallita su SD costa uno scan directory: mai in loop).
// Cache LRU anche qui, per lo STESSO motivo del video (vedi ace_get_segment): l'attract
// alterna seg0/seg1 di continuo e con una slot sola ogni salto era una fopen su una
// directory da 154 file = freeze. 4 slot audio + 4 video = 8 < max_files 12.
#define ACE_AC_N 4
typedef struct {
    int    seg;        // valido solo se fp != nullptr
    FILE  *fp;
    long   off;        // offset corrente nel file (evita fseek in lettura sequenziale)
    uint32_t lru;
} ace_aslot_t;
static ace_aslot_t ace_a[ACE_AC_N];       // zero-init: fp=nullptr => nessun falso hit su seg 0
static uint32_t    ace_a_tick = 0;
static bool    ace_apcm_none[64];         // segmento senza .pcm -> non ritentare

// ---- LD frame (numerazione del disco) -> frame del rip ace.m2v/.mjpg ----
// E' 1:1. VERIFICATO SU DAPHNE (game/lair.cpp): `m_disc_fps = 23.976` e ace::ace() NON lo
// sovrascrive -> il disco di Space Ace e' numerato/avanza a 23.976 fps, come l'fps nativo
// di ace.m2v; il framefile ace.txt ("2  ace.m2v") mappa LD 2 -> primo frame del file.
// NB (2026-07-14): avevo provato un ratio 4/5 ipotizzando un rip inverse-telecined da un
// disco a 29.97 -> SBAGLIATO, rompeva anche coin/start. Il sospetto nasceva dalle tabelle
// frame del ROM che arrivano a ~39824 mentre il rip ha contenuto solo fino a ~34110: la
// causa vera NON e' la mappa ma il RIP INCOMPLETO (vedi nota "CODA NERA" sopra).
// Tenere UN SOLO punto di conversione per video e audio, o si desincronizzano tra loro.
static inline int ace_ld_to_mjpg(int ld_frame)
{
    int d = ld_frame - ace_ld_start;
    return (d < 0) ? 0 : d;
}

static inline int64_t ace_frame_to_sample(int mjpg_frame)
{
    if (mjpg_frame < 0) mjpg_frame = 0;
    return (int64_t)mjpg_frame * 4004 / 3;
}
static inline int64_t ace_seg_start_sample(int seg)
{
    return (int64_t)seg * ace_seg_frames * 4004 / 3;   // STESSA formula del converter
}
// segmento che contiene il sample globale p (la stima puo' sbagliare di 1 per il floor)
static int ace_seg_of_sample(int64_t p)
{
    int seg = (int)(p * 3 / (4004LL * ace_seg_frames));
    while (seg > 0 && ace_seg_start_sample(seg) > p) seg--;
    while (ace_seg_start_sample(seg + 1) <= p)       seg++;
    return seg;
}

// slot audio del segmento (aprendolo se serve, sfrattando la meno usata). nullptr = niente audio.
static ace_aslot_t *ace_apcm_get(int seg)
{
    if (seg < 0 || seg >= 64 || ace_apcm_none[seg]) return nullptr;
    for (int i = 0; i < ACE_AC_N; i++)                   // hit: nessun accesso a SD
        if (ace_a[i].fp && ace_a[i].seg == seg) { ace_a[i].lru = ++ace_a_tick; return &ace_a[i]; }

    int vi = 0;                                           // miss: slot libera, altrimenti LRU
    for (int i = 0; i < ACE_AC_N; i++) {
        if (!ace_a[i].fp) { vi = i; break; }
        if (ace_a[i].lru < ace_a[vi].lru) vi = i;
    }
    ace_aslot_t *s = &ace_a[vi];
    if (s->fp) { fclose(s->fp); s->fp = nullptr; }
    char p[64];
    snprintf(p, sizeof(p), "/sdcard/ace/seg%03d.pcm", seg);
    FILE *f = fopen(p, "rb");
    if (!f) { ace_apcm_none[seg] = true; return nullptr; }   // niente .pcm: non ritentare mai
    s->fp = f; s->seg = seg; s->off = 0; s->lru = ++ace_a_tick;
    return s;
}

// legge n sample-frame stereo dal sample GLOBALE pos; cio' che manca = silenzio.
// NB: tocca la SD -> NON chiamarla direttamente dal task audio, usare ace_apcm_fetch().
static void ace_apcm_read(int64_t pos, int16_t *dst, int n)
{
    int done = 0;
    while (done < n) {
        int64_t p   = pos + done;
        int     seg = ace_seg_of_sample(p);
        int64_t s0  = ace_seg_start_sample(seg), s1 = ace_seg_start_sample(seg + 1);
        int chunk = (int)(s1 - p);
        if (chunk > n - done || chunk <= 0) chunk = n - done;
        ace_aslot_t *as = ace_apcm_get(seg);
        if (!as) {                                       // niente audio qui -> silenzio
            memset(&dst[2 * done], 0, (size_t)chunk * 4);
            done += chunk; continue;
        }
        long off = (long)((p - s0) * 4);
        if (off != as->off) { fseek(as->fp, off, SEEK_SET); as->off = off; }
        size_t got = fread(&dst[2 * done], 4, (size_t)chunk, as->fp);
        as->off += (long)got * 4;
        if (got < (size_t)chunk)                          // oltre la fine del contenuto
            memset(&dst[2 * (done + got)], 0, (size_t)(chunk - got) * 4);
        done += chunk;
    }
}

// ---- PREFETCH: la SD si legge a BLOCCHI GROSSI, mai 256 campioni per volta ----
// CAUSA DEI FREEZE (2026-07-14): il task audio leggeva 1KB dalla SD OGNI 8ms (256 campioni).
// Il task video legge ~30KB per frame a 24fps: le due letture si contendono il lock FATFS e
// ogni tanto quella audio sforava il budget di 8ms -> **underrun I2S (audio che gracchia) e
// video fermo**. Frame e banda sono a posto (misurati: ~30KB medi, max 50KB, 0.8 MB/s): il
// problema era la FREQUENZA degli accessi, non il volume.
// Dragon's Lair non ne soffre perche' il suo task audio legge UN FRAME INTERO (1334 campioni
// = 41ms) per accesso. Qui prefetchiamo 4096 campioni = 128ms: la SD si tocca 16 volte meno,
// e i 128ms in RAM assorbono il jitter di una collisione col video.
#define ACE_APF_N 4096                  // campioni stereo nel buffer (128 ms @32kHz = 16KB)
static int16_t *ace_apf     = nullptr;  // buffer di prefetch
static int64_t  ace_apf_pos = -1;       // sample globale del 1o campione nel buffer
static int      ace_apf_len = 0;        // campioni validi nel buffer

// serve n campioni dal sample globale pos, ricaricando dalla SD solo quando serve
static void ace_apcm_fetch(int64_t pos, int16_t *dst, int n)
{
    if (!ace_apf) {                                  // alloc pigra (16KB, RAM interna)
        ace_apf = (int16_t *)heap_caps_malloc((size_t)ACE_APF_N * 4, MALLOC_CAP_INTERNAL);
        if (!ace_apf) { memset(dst, 0, (size_t)n * 4); return; }
    }
    if (ace_apf_pos < 0 || pos < ace_apf_pos || pos + n > ace_apf_pos + ace_apf_len) {
        ace_apcm_read(pos, ace_apf, ACE_APF_N);      // UNA lettura grossa (128ms di audio)
        ace_apf_pos = pos; ace_apf_len = ACE_APF_N;
    }
    int off = (int)(pos - ace_apf_pos);
    memcpy(dst, &ace_apf[2 * off], (size_t)n * 4);
}

// ============================================ AY-3-8910 (effetti: coin/energize/mosse)
// Il ROM scrive: E010 = indirizzo registro (latch), E000 = dato -> ay_write(latch, dato).
// Clock 2MHz (LAIR_CPU_HZ/2). 3 canali tono + noise + envelope. Generato a 32kHz e
// mixato sull'ES8311 (audio_pce_write). Fedele q.b. per gli effetti (non la musica scene).
static uint8_t ay_reg[16];
static float   ay_phase[3] = {0, 0, 0};
static float   ay_noise_ph = 0;
static uint32_t ay_lfsr = 1;
static uint8_t ay_noise_bit = 0;
static float   ay_env_ph = 0;
static int     ay_env_pos = 15, ay_env_dir = -1;
static bool    ay_env_stop = false;

// tabella volumi AY (~3dB/passo, 16 livelli), scalata per 3 canali senza clip
static const int16_t AY_VOL[16] = {
    0, 55, 78, 111, 158, 224, 316, 447, 632, 894, 1265, 1789, 2530, 3578, 5060, 7155 };

static void ay_write(uint8_t r, uint8_t v)
{
    if (r > 15) return;
    ay_reg[r] = v;
    if (r == 13) {                        // scrittura shape -> reset envelope
        ay_env_ph = 0; ay_env_stop = false;
        ay_env_dir = (v & 0x04) ? +1 : -1;      // bit attack -> sale
        ay_env_pos = (v & 0x04) ? 0 : 15;
    }
}

static void ay_render(int16_t *out, int n)
{
    const float Fs = 32000.0f, CK = 2000000.0f;
    for (int i = 0; i < n; i++) {
        // --- noise ---
        float nper = (float)(ay_reg[6] & 0x1F); if (nper < 1) nper = 1;
        ay_noise_ph += (CK / (16.0f * nper)) / Fs;
        while (ay_noise_ph >= 1.0f) {
            ay_noise_ph -= 1.0f;
            ay_lfsr = (ay_lfsr >> 1) ^ ((ay_lfsr & 1) ? 0x12000u : 0u);  // 17-bit x^17+x^14
            ay_noise_bit = ay_lfsr & 1;
        }
        // --- envelope ---
        float eper = (float)(((ay_reg[12] << 8) | ay_reg[11])); if (eper < 1) eper = 1;
        ay_env_ph += (CK / (256.0f * eper)) / Fs;
        while (ay_env_ph >= 1.0f) {
            ay_env_ph -= 1.0f;
            if (!ay_env_stop) {
                ay_env_pos += ay_env_dir;
                if (ay_env_pos < 0 || ay_env_pos > 15) {
                    uint8_t sh = ay_reg[13] & 0x0F;
                    if (!(sh & 0x08)) { ay_env_pos = 0; ay_env_stop = true; }      // decay singolo
                    else if (sh & 0x01) { ay_env_pos = (sh & 0x04) ? 15 : 0; ay_env_stop = true; } // hold
                    else if (sh & 0x02) { ay_env_dir = -ay_env_dir; ay_env_pos += ay_env_dir; }    // alternate
                    else ay_env_pos = (ay_env_dir > 0) ? 0 : 15;                    // repeat
                }
            }
        }
        int env_v = ay_env_pos & 0x0F;
        // --- 3 canali ---
        int32_t mix = 0;
        for (int ch = 0; ch < 3; ch++) {
            int period = ((ay_reg[2 * ch + 1] & 0x0F) << 8) | ay_reg[2 * ch]; if (period < 1) period = 1;
            ay_phase[ch] += (CK / (16.0f * period)) / Fs;
            while (ay_phase[ch] >= 1.0f) ay_phase[ch] -= 1.0f;
            uint8_t tone = ay_phase[ch] < 0.5f ? 1 : 0;
            uint8_t ten  = !((ay_reg[7] >> ch) & 1);        // tono abilitato se bit basso
            uint8_t nen  = !((ay_reg[7] >> (ch + 3)) & 1);  // noise abilitato se bit basso
            uint8_t on   = (tone | !ten) & (ay_noise_bit | !nen);
            uint8_t vr   = ay_reg[8 + ch];
            int vol = (vr & 0x10) ? env_v : (vr & 0x0F);
            if (on) mix += AY_VOL[vol];
        }
        if (mix > 32767) mix = 32767;
        out[2 * i] = out[2 * i + 1] = (int16_t)mix;
    }
}

// Audio = 2 sorgenti mixate: (1) musica/voce della SCENA dal disco (segNNN.pcm,
// indicizzata da ldv_cur) + (2) effetti AY-3-8910 generati dal ROM. Il disco fermo
// (STILL/PAUSE) non produce audio, come il laserdisc vero.
static void ace_audio_task(void *arg)
{
    (void)arg;
    audio_pce_begin();
    static int16_t buf[256 * 2];      // AY -> poi mix in-place
    static int16_t sc[256 * 2];       // scena
    int64_t pos = 0;                  // sample globale che stiamo per suonare
    for (;;) {
        ay_render(buf, 256);

        // posizione voluta dal disco (LD -> frame del rip -> sample; stessa mappa del video)
        int64_t want = ace_frame_to_sample(ace_ld_to_mjpg((int)ldv_cur));
        if (!ldv_play) {
            memset(sc, 0, sizeof(sc));               // disco fermo = nessun audio di scena
            pos = want;
        } else {
            // risincronizza SOLO su salto vero (SEARCH) o deriva > ~0.1s; altrimenti
            // lettura sequenziale = nessun fseek per blocco (SD contenta)
            int64_t d = pos - want; if (d < 0) d = -d;
            if (d > 3200) pos = want;
            ace_apcm_fetch(pos, sc, 256);   // dal buffer: la SD si tocca 1 volta su 16
            pos += 256;
        }
        // MIX: scena + effetti, guadagni in ottavi (vedi ACE_GAIN_* in cima al file).
        for (int i = 0; i < 256 * 2; i++) {
            int32_t v = ((int32_t)sc[i]  * ACE_GAIN_SCENE +
                         (int32_t)buf[i] * ACE_GAIN_SFX) >> 3;
            if (v > 32767) v = 32767; else if (v < -32768) v = -32768;
            buf[i] = (int16_t)v;
        }
        audio_pce_write(buf, 256);        // bloccante = scandisce 32kHz
    }
}

// ============================================ callback memoria/IO del core Z80
//   NON sono piu' le globali RdZ80/WrZ80/...: quelle stanno in z80_bus.cpp e
//   smistano qui tramite z80_bus_set(&ace_bus) (vedi ace_task). Serviva perche'
//   anche blktiger.cpp vuole le sue -> due definizioni globali = link error.
//   La logica sotto e' invariata rispetto alla versione che gira sul device.
static uint8_t ace_rd(uint16_t Addr)
{
    if (Addr < 0xC000) return ace_z80mem[Addr];
    switch (Addr) {
        case 0xC008: return joyskill;         // joystick / query SKILL (M2)
        case 0xC010: return misc_val;         // fire/coin + strobe LD-V1000
        case 0xC020: return ldv_read();       // LD-V1000 status/dati
        default:     return ace_z80mem[Addr];
    }
}
static void ace_wr(uint16_t Addr, uint8_t V)
{
    if (Addr < 0xA000) return;                // ROM: ignora
    if (Addr < 0xB000) { ace_z80mem[Addr] = V; return; }   // RAM A000-AFFF
    switch (Addr) {
        case 0xE000: ay_write(snd_latch, V); break;   // dato al chip sonoro AY-3-8910
        case 0xE010:                           // sound latch (reg AY) + select dip -> C000
            snd_latch = V;
            if (V == 0x0E) ace_z80mem[0xC000] = sw_a;
            else if (V == 0x0F) ace_z80mem[0xC000] = sw_b;
            break;
        case 0xE020: ldv_write(V); break;      // comando LD-V1000
        // scoreboard LED (E030-E03F): catturiamo credito/vite/punteggio per l'overlay
        // PUNTEGGIO = E038 (cifra piu' significativa) .. E03D (unita').
        // **NON E030-E035**: quello e' l'ALTRO scoreboard (2o giocatore) e il ROM lo scrive
        // solo all'accensione (test LED + blank), MAI in partita -> lo score restava fermo.
        // Individuato col simulatore offline (log del PC che scrive) -> routine a 1D05:
        //   1D05: LD B,03            ; 3 byte = 6 cifre
        //   1D08: LD HL,A02C         ; punteggio in RAM: 3 byte BCD (A02C..A02E)
        //   1D0B: LD A,(HL) / LD (DE),A      ; nibble BASSO   (DE parte da E03D)
        //   1D0D: CALL 1C58 (A>>=4) / DEC DE / LD (DE),A      ; nibble ALTO
        //   1D12: DEC DE / INC HL / DJNZ 1D0B
        // => E03D=A02C basso, E03C=A02C alto, E03B=A02D basso, ... E038=A02E alto.
        // Il LED usa solo i 4 bit bassi; il prefisso alto varia (0xC0 all'avvio, 0x80 in
        // partita) quindi si guarda SOLO il nibble. **0x0A = cifra SPENTA** (blanking degli
        // zeri iniziali, vedi 11F4 `LD A,0A / CP B / JR C`): renderla come '0'+10 = ':'
        // riempiva lo score di spazzatura.
        case 0xE038: case 0xE039: case 0xE03A:
        case 0xE03B: case 0xE03C: case 0xE03D: {
            if (V != 0xCC) {
                uint8_t d = V & 0x0F;
                sb_score[Addr - 0xE038] = (d <= 9) ? (char)('0' + d) : ' ';
            }
            break;
        }
        case 0xE036: if ((V & 0x0F) <= 9) sb_cred_t = V & 0x0F; break;   // crediti: decine
        case 0xE037: if ((V & 0x0F) <= 9) sb_cred_u = V & 0x0F; break;   // crediti: unita'
        case 0xE03E:                                                     // vite P1
            if (V != 0xCC && (V & 0x0F) <= 9) sb_lives = V & 0x0F;
            break;
        default: break;                        // E000 sound data, resto LED: ignor.
    }
}
static uint8_t ace_in(uint16_t P)             { (void)P; return 0xFF; }
static void    ace_out(uint16_t P, uint8_t V) { (void)P; (void)V; }
static uint8_t ace_op(uint16_t Addr)          { return ace_z80mem[Addr]; }

// tabella passata a z80_bus_set() prima del ResetZ80 (LoopZ80/PatchZ80 stanno
// in z80_bus.cpp: l'IRQ di campo lo iniettiamo a mano con IntZ80).
static const Z80Bus ace_bus = { ace_rd, ace_wr, ace_in, ace_out, ace_op };

// ============================================ input gamepad -> C008 (joyskill) + C010
// active-low (0 = premuto). START = skill CAPTAIN (avvia la partita a difficolta' media).
static void ace_read_inputs(void)
{
    uint8_t b = bt_get_buttons();          // in dl_mode = RAW

    // ---- VOLUME: COIN tenuto + SU/GIU (come DL, build_inputs in daphne_poc.cpp) ----
    // Mentre regoli: le direzioni NON vanno al ROM e il COIN NON conta come moneta.
    // Al rilascio del COIN: se e' stato usato per il volume -> salva su NVS; se era un
    // semplice tap -> prosegue come moneta (via lo stretch anti-flicker qui sotto).
    static int64_t vol_last = 0;
    static bool    vol_used = false, prev_coin = false;
    bool coin_now = (b & ABT_COIN) != 0;
    if (coin_now && (b & (ABT_UP | ABT_DOWN))) {
        int64_t now = esp_timer_get_time();
        if (now - vol_last > 160000) {                 // auto-ripetizione ~160ms (come DL)
            audio_pce_vol_step((b & ABT_UP) ? +1 : -1);
            vol_last = now;
        }
        vol_used = true;
        g_vol_pct      = audio_pce_vol_pct();
        g_vol_until_ms = millis() + 900;               // overlay nel frame per 0.9s
        b &= ~(ABT_UP | ABT_DOWN);                     // niente movimento mentre regoli
    } else if (!coin_now) {
        vol_last = 0;
    }
    if (!coin_now && prev_coin) {
        if (vol_used) audio_pce_vol_save();            // persisti il volume in NVS
        vol_used = false;
    }
    prev_coin = coin_now;
    if (vol_used) b &= ~ABT_COIN;                      // COIN in uso per il volume: non e' moneta

    // ANTI-FLICKER per COIN/START: la routine credito del ROM (0x18E0) conta 3 frame
    // CONSECUTIVI premuti + 3 rilasciati; un solo frame di "sfarfallio" del Bluetooth
    // azzera il debounce -> credito che "fa fatica". Teniamo il tasto premuto per
    // STRETCH campi dopo l'ultimo report -> 3 frame consecutivi garantiti.
    static int coin_hold = 0, start_hold = 0;
    const int STRETCH = 8;
    if (b & ABT_COIN)  coin_hold  = STRETCH; else if (coin_hold  > 0) coin_hold--;
    if (b & ABT_START) start_hold = STRETCH; else if (start_hold > 0) start_hold--;

    uint8_t js = 0xFF;
    if (b & ABT_UP)    js &= ~0x01;        // direzioni/FIRE NON stretchate (timing mosse)
    if (b & ABT_DOWN)  js &= ~0x02;
    if (b & ABT_LEFT)  js &= ~0x04;
    if (b & ABT_RIGHT) js &= ~0x08;
    if (b & ABT_FIRE)  js &= ~0x10;        // ENERGIZE / azione
    if (start_hold > 0) js &= ~g_ace_skill; // START (stretchato) -> skill scelta = avvia
    joyskill = js;

    uint8_t mi = 0x3F;                      // start/coin rilasciati
    if (coin_hold  > 0) mi &= ~0x04;       // coin1 (bit2) stretchato
    if (start_hold > 0) mi &= ~0x01;       // START1 (bit0) stretchato
    misc_inputs = mi;
}

// ============================================ un CAMPO (60Hz): strobe + slice Z80
// TIMING REALE, dal driver Daphne (game/lair.cpp + lair.h), Space Ace = classe ace : lair:
//   cpu.hz          = LAIR_CPU_HZ = 4000000
//   cpu.irq_period[0] = LAIR_IRQ_PERIOD = 32.768 ms  -> IRQ ogni 131072 cicli (= 30.5 Hz)
//   cpu.nmi_period  = 1000/60 ms  ("no NMI: lo usiamo per temporizzare gli strobe LD-V1000")
//   m_disc_fps      = 23.976
// => STROBE per CAMPO (60Hz) ma IRQ a 30.5Hz: sono DUE cadenze diverse, non una.
// BUG STORICO (M1..M4, corretto 2026-07-14): sparavamo l'IRQ UNA VOLTA PER CAMPO = 60Hz,
// cioe' 2x troppo veloce. La logica di gioco del ROM gira nell'IRQ -> correva al doppio
// rispetto al disco = scene fuori sync con le mosse; e la routine credito (0x18E0, conta
// 3 IRQ consecutivi) aveva la finestra di debounce dimezzata = "il coin fa fatica".
// Finestre strobe: 500us dopo il vsync, status 26us, command 25us (ldp-in/ldv1000.cpp)
// -> @4MHz: 2108 cicli, durata 104 / 100 cicli. Combaciano coi valori collaudati in M1.
#define FIELD_CYCLES  66666        // 16.67 ms @4MHz = 1 campo (strobe + avanzamento disco)
#define IRQ_CYCLES    131072       // 32.768 ms @4MHz = LAIR_IRQ_PERIOD (2^17, divisore netto)
#define STATUS_START  2108
#define STATUS_END    2212
#define CMD_START     2428
#define CMD_END       2528

static uint32_t irq_acc = 0;       // cicli accumulati verso il prossimo IRQ (non per campo!)

static void ace_run_field(void)
{
    int done = 0;
    while (done < FIELD_CYCLES) {
        uint8_t m = misc_inputs & 0x3F;             // start/coin dal gamepad, azzera strobe
        if (done >= STATUS_START && done < STATUS_END) m |= 0x40;   // status strobe
        if (done >= CMD_START    && done < CMD_END)    m |= 0x80;   // command strobe
        misc_val = m;
        ExecZ80(&cpu, 32);
        done += 32;

        irq_acc += 32;                              // IRQ a 30.5Hz, indipendente dal campo
        if (irq_acc >= IRQ_CYCLES) {
            irq_acc -= IRQ_CYCLES;
            if (cpu.IFF & IFF_1) IntZ80(&cpu, INT_RST38);   // IM1 -> RST38
        }
    }
    // Il disco avanza a 23.976 fps sui campi 60Hz (= m_disc_fps di daphne lair.cpp),
    // scalato dalla velocita' impostata coi comandi 0xA1..0xA7 (default 1X).
    if (ldv_play) {
        ldv_acc += (23976 * ldv_spd_n) / ldv_spd_d;
        while (ldv_acc >= 60000) { ldv_acc -= 60000; ldv_cur++; }
    }

    // AUTO STOP (0xF3): il player si ferma DA SOLO al frame richiesto. Daphne fa questo
    // controllo a ogni vsync (ldv1000.cpp) -> qui a ogni campo. Il confronto e' sullo
    // status 0x54 ignorando il bit ready (0x80), e la pausa lo PRESERVA.
    if ((ldv_out & 0x7F) == 0x54 && ldv_cur >= ldv_autostop) {
        ldv_play = false;
        ldv_out  = (uint8_t)((ldv_out & 0x80) | 0x65);   // preserva ready, status = paused
        ldv_autostop = 0;
        strcpy(ldv_cmd, "AS-STOP");
    }
}

// ============================================ VIDEO (M3): mostra il frame a CUR
// Il ROM (LD-V1000) sceglie il frame laserdisc; il video mostra ace_ld_to_mjpg(CUR) = 1:1
// (confermato da daphne: m_disc_fps=23.976 = fps nativo di ace.m2v). Segmenti seekabili su
// SD /ace/segNNN.mjpg (+ .idx). Decoder JPEG HW del P4 (come daphne_poc).
static void ace_text(int x, int y, const char *s, uint16_t fg);   // fwd (def piu' sotto)
#if ACE_HW_JPEG
static jpeg_decoder_handle_t ace_jpgd = nullptr;
static jpeg_decode_cfg_t     ace_dcfg;
static uint8_t *ace_in_buf = nullptr, *ace_out_buf = nullptr;
static size_t   ace_out_alloc = 0;
static int      ace_ox = 0, ace_oy = 0;
// (ace_seg_frames / ace_nframes / ace_ld_start + ace_load_meta stanno piu' in alto:
//  servono anche all'audio di scena, che non dipende dal decoder JPEG)
//
// ---- CACHE LRU DI SEGMENTI APERTI (video) ----
// Prima c'era UNA sola slot: bastava alternare due segmenti per rifare ogni volta
// fclose + fopen + malloc + fread di 8KB di .idx. E la fopen su SD scandisce la
// directory (/ace ha 154 file) -> **FREEZE di qualche secondo**.
// L'attract lo fa di continuo (verificato col simulatore offline del ROM):
//   SEARCH 148 (seg0) -> il film attraversa il confine a mjpg 1000 (seg1) -> arriva a 1212
//   -> SEARCH 44 = slate "insert coin" (seg0) -> SEARCH 1148 = slate titolo (seg1)
//   -> SEARCH 148 (seg0) e si ricomincia   = ~5 cambi di segmento OGNI GIRO (~61 s)
// e lo stesso vale per l'audio -> ~10 fopen per giro. In gioco idem, a ogni cambio scena.
// Stessa causa e stessa cura di Dragon's Lair (OpenCache LRU, vedi daphne_poc.cpp):
// con 4 slot l'attract tiene aperti seg0 e seg1 e non riapre piu' nulla.
// VINCOLO: video(4) + audio(4) = 8 handle aperti insieme < mcfg.max_files = 12 (sd_rom.cpp).
// Costo: 4 x 8KB di .idx in PSRAM.
#define ACE_OC_N 4

typedef struct {
    int       seg;      // segmento in questa slot (valida solo se fp != nullptr)
    FILE     *fp;       // .mjpg aperto
    uint32_t *idx;      // (off,len)*nfr in PSRAM
    uint32_t  nfr;
    uint32_t  lru;      // ultimo uso (tick crescente)
} ace_vslot_t;

static ace_vslot_t ace_v[ACE_OC_N];      // zero-init: fp=nullptr => nessun falso hit su seg 0
static uint32_t    ace_v_tick = 0;

// ritorna la slot del segmento (aprendolo se serve, sfrattando la meno usata). nullptr = errore.
static ace_vslot_t *ace_get_segment(int seg)
{
    for (int i = 0; i < ACE_OC_N; i++)                  // hit: nessun accesso a SD
        if (ace_v[i].fp && ace_v[i].seg == seg) { ace_v[i].lru = ++ace_v_tick; return &ace_v[i]; }

    int vi = 0;                                          // miss: slot libera, altrimenti LRU
    for (int i = 0; i < ACE_OC_N; i++) {
        if (!ace_v[i].fp) { vi = i; break; }
        if (ace_v[i].lru < ace_v[vi].lru) vi = i;
    }
    ace_vslot_t *s = &ace_v[vi];
    if (s->fp)  { fclose(s->fp); s->fp = nullptr; }
    if (s->idx) { heap_caps_free(s->idx); s->idx = nullptr; }

    char p[64];
    snprintf(p, sizeof(p), "/sdcard/ace/seg%03d.idx", seg);
    FILE *fi = fopen(p, "rb");
    if (!fi) return nullptr;
    uint32_t nfr = 0;
    if (fread(&nfr, 4, 1, fi) != 1 || nfr == 0 || nfr > 2000) { fclose(fi); return nullptr; }
    s->idx = (uint32_t *)heap_caps_malloc((size_t)nfr * 8, MALLOC_CAP_SPIRAM);
    if (!s->idx || fread(s->idx, 8, nfr, fi) != nfr) {
        if (s->idx) { heap_caps_free(s->idx); s->idx = nullptr; }
        fclose(fi); return nullptr;
    }
    fclose(fi);
    snprintf(p, sizeof(p), "/sdcard/ace/seg%03d.mjpg", seg);
    s->fp = fopen(p, "rb");
    if (!s->fp) { heap_caps_free(s->idx); s->idx = nullptr; return nullptr; }
    s->seg = seg; s->nfr = nfr; s->lru = ++ace_v_tick;
    return s;
}

// scrive testo font8x8 DENTRO il frame RGB565 (bianco su nero = swap-invariante,
// un solo blit) — usato per lo scoreboard stile cabinato (CREDIT/SCORE/ACE).
static void ace_blit_text(uint16_t *dst, int W, int H, int x, int y,
                          const char *s, uint16_t fg, uint16_t bg, int SC)
{
    for (int ci = 0; s[ci]; ci++) {
        char c = s[ci]; if (c < 0x20 || c > 0x7E) c = 0x20;
        const uint8_t *g = FONT8X8[c - 0x20];
        for (int row = 0; row < 8; row++) {
            uint8_t bits = g[row];
            for (int col = 0; col < 8; col++) {
                uint16_t color = (bits & (1 << col)) ? fg : bg;
                int bx = x + (ci * 8 + col) * SC, by = y + row * SC;
                for (int dy = 0; dy < SC; dy++)
                    for (int dx = 0; dx < SC; dx++) {
                        int px = bx + dx, py = by + dy;
                        if ((unsigned)px < (unsigned)W && (unsigned)py < (unsigned)H)
                            dst[py * W + px] = color;
                    }
            }
        }
    }
}

static void ace_show_frame(int mjpg_frame)
{
    if (mjpg_frame < 0) mjpg_frame = 0;
    if (mjpg_frame >= ace_nframes) mjpg_frame = ace_nframes - 1;
    int seg = mjpg_frame / ace_seg_frames, local = mjpg_frame % ace_seg_frames;
    ace_vslot_t *sl = ace_get_segment(seg);              // cache LRU: niente fopen se gia' aperto
    if (!sl || (uint32_t)local >= sl->nfr) return;
    uint32_t off = sl->idx[2 * local], len = sl->idx[2 * local + 1];
    if (!len || len > ACE_IN_BUF_MAX) return;
    fseek(sl->fp, (long)off, SEEK_SET);
    if (fread(ace_in_buf, 1, len, sl->fp) != len) return;
    esp_cache_msync(ace_in_buf, len, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    uint32_t out_len = 0;
    if (jpeg_decoder_process(ace_jpgd, &ace_dcfg, ace_in_buf, len,
                             ace_out_buf, ace_out_alloc, &out_len) != ESP_OK) return;
    esp_cache_msync(ace_out_buf, (size_t)ACE_W * ACE_H * 2, ESP_CACHE_MSYNC_FLAG_DIR_M2C);
    // scoreboard stile cabinato (bianco su nero, dentro il frame prima del byte-swap).
    // Mentre regoli il volume la riga DIVENTA "VOLUME n%" al posto del punteggio:
    // identico a DL (dl_draw_scoreboard), stessa posizione e scala, non un riquadro a parte.
    {
        char sb[48];
        if ((int32_t)(millis() - g_vol_until_ms) < 0)
            snprintf(sb, sizeof(sb), "VOLUME %d%%", g_vol_pct);
        else
            // ordine argomenti = ordine nel formato: score, VITE (ACE), CREDITI.
            // (Erano invertiti: cambiando l'ordine nella stringa non avevo scambiato gli
            //  argomenti -> "ACE" mostrava i crediti e "CREDIT" le vite.)
            snprintf(sb, sizeof(sb), " SCORE %s   ACE %d   CREDIT %02d ",
                     sb_score, sb_lives, sb_cred_t * 10 + sb_cred_u);
        ace_blit_text((uint16_t *)ace_out_buf, ACE_W, ACE_H, 16, 8, sb, 0xFFFF, 0x0000, 2);
    }
#if ACE_SWAP
    uint32_t *p32 = (uint32_t *)ace_out_buf;
    const size_t n32 = ((size_t)ACE_W * ACE_H) / 2;
    for (size_t i = 0; i < n32; i++) {
        uint32_t v = p32[i];
        p32[i] = ((v >> 8) & 0x00FF00FFu) | ((v << 8) & 0xFF00FF00u);
    }
#endif
    lcd.lcd_draw_bitmap(ace_ox, ace_oy, ace_ox + ACE_W, ace_oy + ACE_H, (uint16_t *)ace_out_buf);
}

static bool ace_video_init(void)
{
    jpeg_decode_engine_cfg_t eng = { .intr_priority = 0, .timeout_ms = 40 };
    if (jpeg_new_decoder_engine(&eng, &ace_jpgd) != ESP_OK) return false;
    jpeg_decode_memory_alloc_cfg_t inc  = { .buffer_direction = JPEG_DEC_ALLOC_INPUT_BUFFER };
    jpeg_decode_memory_alloc_cfg_t outc = { .buffer_direction = JPEG_DEC_ALLOC_OUTPUT_BUFFER };
    size_t ina = 0;
    ace_in_buf  = (uint8_t *)jpeg_alloc_decoder_mem(ACE_IN_BUF_MAX, &inc, &ina);
    ace_out_buf = (uint8_t *)jpeg_alloc_decoder_mem((size_t)ACE_W * ACE_H_ALLOC * 2, &outc, &ace_out_alloc);
    if (!ace_in_buf || !ace_out_buf) return false;
    ace_dcfg.output_format = JPEG_DECODE_OUT_FORMAT_RGB565;
    ace_dcfg.rgb_order     = JPEG_DEC_RGB_ELEMENT_ORDER_RGB;
    ace_dcfg.conv_std      = JPEG_YUV_RGB_CONV_STD_BT601;
    ace_ox = (LCD_H_RES - ACE_W) / 2;
    ace_oy = (LCD_V_RES - ACE_H) / 2;
    return ace_nframes > 0;        // ace.meta gia' caricata da ace_task
}

static void ace_video_task(void *arg)
{
    (void)arg;
    if (!ace_video_init()) {
        lcd.clear_fb_black();
        for (;;) vTaskDelay(pdMS_TO_TICKS(1000));   // niente video (SD /ace/seg* mancante?)
    }
    int shown = -1;
    for (;;) {
        int mf = ace_ld_to_mjpg((int)ldv_cur);      // frame laserdisc del ROM -> frame mjpg
        if (mf != shown) { ace_show_frame(mf); shown = mf; }
        vTaskDelay(pdMS_TO_TICKS(8));               // ~fino a 60fps di refresh, cap naturale del disco
    }
}
#endif // ACE_HW_JPEG

// ============================================ overlay testo (font8x8, scala 2)
static void ace_text(int x, int y, const char *s, uint16_t fg)
{
    const int SC = 2;
    char buf[41]; snprintf(buf, sizeof(buf), "%-40s", s);   // pad a 40 col (cancella la riga)
    int n = 40;
    int W = n * 8 * SC, H = 8 * SC;
    const size_t sz = (size_t)W * H * 2;
    bool psram = false;                       // vedi ace_text_ex: PSRAM cached + blit DMA
    uint16_t *bm = (uint16_t *)heap_caps_malloc(sz, MALLOC_CAP_INTERNAL);
    if (!bm) { bm = (uint16_t *)heap_caps_malloc(sz, MALLOC_CAP_SPIRAM); psram = true; }
    if (!bm) return;
    for (int i = 0; i < W * H; i++) bm[i] = 0x0000;
    for (int ci = 0; ci < n; ci++) {
        char c = buf[ci]; if (c < 0x20 || c > 0x7E) c = 0x20;
        const uint8_t *g = FONT8X8[c - 0x20];
        for (int row = 0; row < 8; row++) {
            uint8_t bits = g[row];
            for (int col = 0; col < 8; col++) {
                if (!(bits & (1 << col))) continue;
                int px0 = (ci * 8 + col) * SC, py0 = row * SC;
                for (int dy = 0; dy < SC; dy++)
                    for (int dx = 0; dx < SC; dx++)
                        bm[(py0 + dy) * W + (px0 + dx)] = fg;
            }
        }
    }
    if (psram) esp_cache_msync(bm, sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(x, y, x + W, y + H, bm);
    heap_caps_free(bm);
}

// testo a scala libera per le SCHERMATE (niente padding a 40 col, si centra da solo).
// NB: colori DIRETTI, senza byte-swap — come poc_text di DL: sul pannello DSI il colore
// va scritto com'e'; il byte-swap serve SOLO all'uscita del decoder JPEG (ACE_SWAP).
static void ace_text_ex(int x, int y, const char *s, uint16_t fg, int SC)
{
    if (SC < 1) SC = 1;
    int n = (int)strlen(s);
    if (n < 1) return;
    if (x < 0) x = 0;
    if (x + n * 8 * SC > LCD_H_RES) n = (LCD_H_RES - x) / (8 * SC);
    if (n < 1) return;
    const int W = n * 8 * SC, H = 8 * SC;
    const size_t sz = (size_t)W * H * 2;
    // RAM INTERNA per prima, come poc_text di DL (che funziona). La PSRAM e' CACHED:
    // la CPU scrive i pixel in cache e il blit del pannello li rilegge in DMA -> senza
    // writeback legge dati vecchi = riga NERA/mancante, e in modo intermittente (dipende
    // da quando la cache viene sfrattata). Era il bug della riga "SU = FACILE" sparita.
    bool psram = false;
    uint16_t *bm = (uint16_t *)heap_caps_malloc(sz, MALLOC_CAP_INTERNAL);
    if (!bm) { bm = (uint16_t *)heap_caps_malloc(sz, MALLOC_CAP_SPIRAM); psram = true; }
    if (!bm) return;
    for (int i = 0; i < W * H; i++) bm[i] = 0x0000;
    for (int ci = 0; ci < n; ci++) {
        char c = s[ci]; if (c < 0x20 || c > 0x7E) c = 0x20;
        const uint8_t *g = FONT8X8[c - 0x20];
        for (int row = 0; row < 8; row++) {
            uint8_t bits = g[row];
            for (int col = 0; col < 8; col++) {
                if (!(bits & (1 << col))) continue;
                int px0 = (ci * 8 + col) * SC, py0 = row * SC;
                for (int dy = 0; dy < SC; dy++)
                    for (int dx = 0; dx < SC; dx++)
                        bm[(py0 + dy) * W + (px0 + dx)] = fg;
            }
        }
    }
    // se siamo finiti in PSRAM: forza il writeback prima che il pannello legga
    if (psram) esp_cache_msync(bm, sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    lcd.lcd_draw_bitmap(x, y, x + W, y + H, bm);
    heap_caps_free(bm);
}
static void ace_text_center(int y, const char *s, uint16_t fg, int SC)
{
    int n = (int)strlen(s);
    ace_text_ex((LCD_H_RES - n * 8 * SC) / 2, y, s, fg, SC);
}

// ============================================ SCELTA DIFFICOLTA' (prima di giocare)
// Stessa impaginazione di dl_select_difficulty() (daphne_poc.cpp): titolo scala 4,
// "SCEGLI DIFFICOLTA'" scala 3, le due voci scala 2, conferma scala 3.
//
// DIFFERENZA IMPORTANTE vs DL: in DL le vite le gestisce il nostro software
// (dl_game_set_lives), qui le gestisce il ROM via DIP. Valori RICAVATI DAL ROM
// (disassemblato 2026-07-14, non da tabelle di terzi):
//   0x1192: LD HL,A010 / BIT 1,(HL) / JR Z,11A0 / LD A,C3 ... 11A0: LD A,C5 -> LD (A015),A
//           => DIP-A bit1 = 1 -> A015=0xC3 = 3 vite ; bit1 = 0 -> A015=0xC5 = 5 vite
//           (A015 -> E03E = scoreboard vite, vedi 0x1348. I DIP sono ACTIVE LOW.)
//   0x1512: LD A,(A011) / BIT 5,A / JR Z,1521 ...  1520: DEC (HL)  [= vite--]
//           => DIP-B bit5 = 0 -> il DEC viene SALTATO = VITE INFINITE
// Space Ace NON ha un DIP "10 vite" (solo 3 o 5): per FACILE si usa l'unlimited vero.
// NB: sw_a era 0x22 (bit1=1) = giocavamo a 3 vite senza saperlo; ora 0x20 = 5 vite.
static void ace_select_difficulty(void)
{
    // attendi il RILASCIO del tasto con cui hai scelto Space Ace nel menu (era FIRE):
    // altrimenti "trascina" e sceglie da solo (come DL, che usa solo SU/GIU).
    while (bt_get_buttons()) vTaskDelay(pdMS_TO_TICKS(20));
    lcd.clear_fb_black();
    ace_text_center( 80, "SPACE ACE",                     0xFFE0, 4);
    ace_text_center(190, TR("SCEGLI DIFFICOLTA'", "CHOOSE DIFFICULTY"),                0xFFFF, 3);
    ace_text_center(290, TR("SU  = FACILE  (VITE INFINITE)",
                            "UP   = EASY    (INFINITE LIVES)"),                         0xFFFF, 2);
    ace_text_center(350, TR("GIU = NORMALE (5 VITE)", "DOWN = NORMAL  (5 LIVES)"),     0xFFFF, 2);

    for (;;) {                                   // attendi SU o GIU (come DL)
        uint8_t b = bt_get_buttons();
        if (b & ABT_UP)   { g_ace_skill = 0x20;  // skill CADET = la piu' facile
                            sw_a = 0x21;         // bit1=0 -> 5 vite (display)
                            sw_b = 0xDE;         // bit5=0 -> DEC saltato = infinite
                            ace_text_center(440, TR("> FACILE  <", "> EASY    <"), 0x07E0, 3); break; }
        if (b & ABT_DOWN) { g_ace_skill = 0x40;  // skill CAPTAIN = medio
                            sw_a = 0x21;         // bit1=0 -> 5 vite
                            sw_b = 0xFE;         // bit5=1 -> vite calano
                            ace_text_center(440, TR("> NORMALE <", "> NORMAL  <"), 0x07E0, 3); break; }
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    vTaskDelay(pdMS_TO_TICKS(800));                            // mostra la scelta un attimo
    while (bt_get_buttons() & (ABT_UP | ABT_DOWN))             // debounce: attendi il rilascio
        vTaskDelay(pdMS_TO_TICKS(20));
    while (bt_get_buttons()) vTaskDelay(pdMS_TO_TICKS(20));    // rilascio prima di partire
}

// ============================================ TASK principale (ROM + input)
static void ace_task(void *arg)
{
    ace_z80mem = (uint8_t *)heap_caps_malloc(0x10000, MALLOC_CAP_INTERNAL);
    if (!ace_z80mem) { ace_text(24, 24, "ACE: alloc 64KB Z80 KO", 0xF800);
                       for (;;) vTaskDelay(pdMS_TO_TICKS(1000)); }
    memset(ace_z80mem, 0, 0x10000);
    memcpy(ace_z80mem, ACE_ROM, ACE_ROM_SIZE);      // ROM 0x0000-0x9FFF

#if ACE_FASTBOOT
    // Salta la SCHERMATA DI DIAGNOSI di avvio (~31s: due attese da 15.7s) e va dritto
    // all'attract. E' il "fastboot" di daphne — `ace::patch_roms()` con m_fastboot:
    //     m_cpumem[0x121b] = 0x00;  m_cpumem[0x123a] = 0x00;
    // (per Dragon's Lair sono 0x121b/0x1235: indirizzi diversi, sono per-gioco.)
    // I due byte NON sono istruzioni: sono l'OPERANDE di `LD A,F0`
    //     121A: 3E F0   LD A,F0      1239: 3E F0   LD A,F0
    //     121C: CD 6C 1C CALL 1C6C   123B: CD 6C 1C CALL 1C6C
    // e la routine 1C6C fa: HL=0 / LD L,A / ADD HL,HL -> LD (A05E),HL, poi attende che il
    // contatore 16bit (decrementato dall'IRQ) torni a zero. A=0xF0 -> 480 tick -> 15.7s
    // a 30.52Hz. Con A=0x00 -> HL=0 -> i due CP 00 passano subito -> RET immediato.
    // NESSUN wrap a 256: il contatore e' scritto a 16bit, non decrementato da A.
    ace_z80mem[0x121B] = 0x00;
    ace_z80mem[0x123A] = 0x00;
#endif

#if ACE_ONE_COIN
    // 1 MONETA = 1 CREDITO. Il ROM non lo prevede: la coinage a 1A48 calcola
    //     1A4B: LD A,01 / 1A4D: AND (HL)   ; A = DIP-A bit0
    //     1A4E: XOR 01                     ; inverte
    //     1A50: 3C  INC A                  ; +1     -> A = 1 (bit0=1) o 2 (bit0=0)
    //     1A51: LD L,19 (HL=A019 monete) / 1A53: CP (HL) / 1A54: JR NC,1A67
    //     1A56: LD L,09 (HL=A009 crediti) / 1A58: INC (HL)
    // cioe' il credito scatta quando monete > A -> minimo 2 monete/credito (bit0=1),
    // 3 con bit0=0 (Space Ace era un gioco da 50 cent). Con `INC A` -> NOP e sw_a
    // bit0=1: A=0 -> credito con monete > 0 = LA PRIMA MONETA.
    // Resta coerente: a 1A59 il ROM fa INC A / LD B,A / SUB B su A019, quindi
    // sottrae esattamente 1 moneta (A=0 -> INC -> 1). Con 0 monete: CP (HL) da'
    // 0-0 -> NC -> salta a 1A67 = nessun credito fantasma.
    ace_z80mem[0x1A50] = 0x00;              // era 0x3C (INC A)
#endif
    z80_bus_set(&ace_bus);                  // aggancia le callback di QUESTO gioco
    ResetZ80(&cpu);
    cpu.IRequest   = INT_NONE;
    cpu.IAutoReset = 1;
    cpu.TrapBadOps = 0;                             // niente printf su opcode illegali
    cpu.Trace      = 0;

    lcd.clear_fb_black();
    bt_input_begin();
    bt_set_dl_mode(true);

    // ace.meta PRIMA dei task: serve a video (segNNN.mjpg) e audio (segNNN.pcm)
    ace_load_meta();

    ace_select_difficulty();                    // FACILE (vite infinite) / NORMALE (5 vite)

#if ACE_HW_JPEG
    xTaskCreatePinnedToCore(ace_video_task, "ace_vid", 8192, nullptr, 5, nullptr, 0);  // video su core0
#endif
    xTaskCreatePinnedToCore(ace_audio_task, "ace_aud", 4096, nullptr, 6, nullptr, 1);  // audio AY su core1
#if ACE_OVERLAY
    ace_text(24, 24, "SPACE ACE - DIAG", 0xFFE0);
    char line[48];
#endif

    uint32_t field = 0;
    int64_t  exit_hold = 0;
    int64_t  next_us = esp_timer_get_time();
    for (;;) {
        ace_read_inputs();                          // gamepad -> C008/C010
        ace_run_field();
        field++;

        // uscita al menu: COIN + START tenuti ~2s -> reboot
        uint8_t bb = bt_get_buttons();
        if ((bb & ABT_COIN) && (bb & ABT_START)) {
            if (exit_hold == 0) exit_hold = esp_timer_get_time();
            else if (esp_timer_get_time() - exit_hold > 2000000) esp_restart();
        } else exit_hold = 0;

#if ACE_OVERLAY
        if ((field % 15) == 0) {
            snprintf(line, sizeof(line), "LDV %-6s SEEK=%05d CUR=%05d %s",
                     ldv_cmd, ldv_seek, ldv_cur, ldv_play ? "PLAY" : "STILL");
            ace_text(24, 70, line, 0x07E0);
            snprintf(line, sizeof(line), "CREDIT %d  LIVES %d",
                     sb_cred_t * 10 + sb_cred_u, sb_lives);
            ace_text(24, 100, line, 0xFFE0);
        }
#endif
        // pacing ~60 campi/sec (tempo reale). Se un campo e' piu' lento, non accumula.
        next_us += 16667;
        int64_t now = esp_timer_get_time();
        if (next_us > now) vTaskDelay(pdMS_TO_TICKS((int)((next_us - now) / 1000) + 1));
        else { next_us = now; taskYIELD(); }
    }
}

extern "C" void ace_hw_start(void)
{
    xTaskCreatePinnedToCore(ace_task, "ace_m1", 16384, nullptr, 5, nullptr, 1);
}

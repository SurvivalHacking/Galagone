#pragma once
#include <stdint.h>
#include <stddef.h>

// Esito ultimo accesso SD (diagnostica)
enum {
    SD_ST_NONE = 0,
    SD_ST_OK,
    SD_ST_LDO_FAIL,
    SD_ST_MOUNT_FAIL,
    SD_ST_NO_PCE,
    SD_ST_READ_FAIL,
};

#define SD_MAX_ROMS 32

struct RomEntry {
    char path[256];   // percorso completo del file .pce
    char name[64];    // nome per il menu (basename senza estensione)
};

// Monta la microSD ed elenca i .pce (in /roms, poi in root). Ritorna quanti ne
// ha trovati (0 = nessuno / SD assente), riempie out[0..n) e li ordina per nome.
int sd_list_roms(RomEntry *out, int maxn);

// Legge una ROM specifica in RAM (heap_caps; la proprieta' passa a LoadCard).
// ATTENZIONE: NON monta la SD da sola — chiamare prima sd_ensure_mounted().
uint8_t *sd_read_rom(const char *path, size_t *out_size);

// Monta la SD se non lo e' gia'. true = montata. Idempotente.
// Serve ai moduli che leggono file propri (es. blktiger) senza passare da
// sd_list_roms/sd_load_scr, che montano internamente.
// NB: NON chiamarla sd_ensure_mounted — daphne_poc.cpp ha gia' una static con
// quel nome e i due simboli confliggono in compilazione.
bool sd_mount_ready(void);

// Legge un file binario dentro un buffer GIA' allocato dal chiamante (cosi' chi
// chiama decide PSRAM vs interna). Ritorna i byte letti, 0 se errore.
// Pretende che il file sia esattamente lungo `len`: un file troncato o piu'
// lungo del previsto e' un errore, non una lettura parziale silenziosa.
size_t sd_read_exact(const char *path, void *dst, size_t len);

int sd_status(void);

// Quante volte, in QUESTO avvio, la card e' stata spenta e riaccesa per riuscire
// a montarla. 0 = tutto normale, mount al primo colpo. > 0 = la microSD era
// rimasta impuntata dal reset software con cui si esce dai giochi ed e' stata
// recuperata: e' il difetto delle «copertine sparite dal menu di avvio».
// Vedi il commento lungo sopra `sd_mount()` in sd_rom.cpp.
int sd_riaccensioni(void);

// true = in QUESTO avvio la microSD non si e' montata nemmeno spegnendola e
// riaccendendola (di norma: non e' inserita). Da li' in poi `sd_mount` risponde
// subito «no» senza riprovare: si rimette la card e si riaccende.
bool sd_assente(void);

// ----------------------------------------------------------------------------
// SCREENSHOT / ARTWORK  (menu boot)
//   Immaginette per-gioco salvate su SD in /art/<nome>.scr:
//     header: uint16 magic, uint16 w, uint16 h   poi w*h pixel RGB565 (LE)
//   Stesso formato RGB565 usato dal pannello: colori coerenti col rendering.
// ----------------------------------------------------------------------------

// true se esiste gia' uno screenshot salvato per questo gioco.
bool art_exists(const char *name);

// Salva uno screenshot (px = RGB565 wxh). Crea /art se manca. false se fallisce.
bool art_save(const char *name, const uint16_t *px, int w, int h);

// Carica uno screenshot in un buffer PSRAM appena allocato (il chiamante lo
// libera con heap_caps_free). Ritorna nullptr se assente/errore; riempie w,h.
uint16_t *art_load(const char *name, int *w, int *h);

// Carica un .scr (magic+w+h+RGB565) da un percorso qualsiasi (es. splash).
uint16_t *sd_load_scr(const char *path, int *w, int *h);

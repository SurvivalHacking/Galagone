// ============================================================================
// sd_rom.cpp — caricamento ROM PC Engine (.pce) da microSD
//   Metodo IDF collaudato sul GUITION (come il demo ufficiale):
//     SDMMC SLOT 0 (IO-MUX, pin fissi 39..44) + alimentazione card via
//     sd_pwr_ctrl_new_on_chip_ldo (LDO interno canale 4). NON la lib Arduino
//     SD_MMC (che usa lo slot 1 GPIO-matrix e non pilota il pwr_ctrl).
//   Il file .pce viene letto in RAM (interna se ci sta, altrimenti PSRAM) e
//   passato a LoadCard, che gestisce l'eventuale header da 512 byte.
// ============================================================================
#include <Arduino.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"          // vTaskDelay per la riaccensione della card
#include <dirent.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <stdlib.h>

#include <sys/stat.h>

#include "esp_heap_caps.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"
#include "driver/sdmmc_host.h"
#include "sd_pwr_ctrl_by_on_chip_ldo.h"

#include "board_config.h"
#include "sd_rom.h"

#define SD_MOUNT_POINT "/sdcard"

static int g_status = SD_ST_NONE;
int sd_status(void) { return g_status; }

// Quante volte, in questo avvio, la card ha dovuto essere SPENTA e RIACCESA per
// riuscire a montarla (vedi sd_mount). 0 = mount riuscito al primo colpo, cioe'
// il caso normale. Serve a far dire al referto QUALE cosa e' successa invece di
// far sparire il sintomo in silenzio.
// ⭐ 14/11/2026: -1 = «SD NON C'E'»: il mount e' fallito anche dopo lo
// spegni-e-riaccendi, e non si riprova piu' fino al prossimo avvio (vedi
// sd_mount). ⛔ Codificato QUI e non in una variabile nuova: i GLOBALI non
// devono salire ([[feedback_pce_lento_globali_soglia_vram]]).
static int g_riaccensioni = 0;
// ⚠️ Solo le riaccensioni RIUSCITE: prima il contatore saliva PRIMA del secondo
// tentativo, quindi senza SD inserita il menu diceva «SD RECUPERATA».
int  sd_riaccensioni(void) { return g_riaccensioni > 0 ? g_riaccensioni : 0; }
bool sd_assente(void)      { return g_riaccensioni < 0; }

static sdmmc_card_t        *s_card = nullptr;
static sd_pwr_ctrl_handle_t  s_pwr = nullptr;

static uint8_t *afast(size_t n)
{
    uint8_t *p = (uint8_t *)heap_caps_malloc(n, MALLOC_CAP_INTERNAL);
    if (!p) p = (uint8_t *)heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
    return p;
}

static bool try_mount(int width, int freq_khz)
{
    esp_vfs_fat_sdmmc_mount_config_t mcfg = {};
    mcfg.format_if_mount_failed = false;
    // DL tiene 2 cache LRU di handle aperti (OC_N=4 per il VIDEO .mjpg + OC_N=4 per
    // l'AUDIO .pcm = fino a 8 file aperti insieme). Con max_files troppo basso la fopen
    // fallisce quando il working-set supera il limite -> video fermo + audio muto per
    // qualche secondo (freeze attract/in-game). Tenere >= 2*OC_N + margine.
    mcfg.max_files              = 12;
    mcfg.allocation_unit_size   = 16 * 1024;

    sdmmc_host_t host   = SDMMC_HOST_DEFAULT();
    host.slot           = SDMMC_HOST_SLOT_0;      // IO-MUX (pin fissi 39..44)
    host.max_freq_khz   = freq_khz;
    host.pwr_ctrl_handle = s_pwr;                 // alimentazione card via LDO

    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = width;
    slot.cd    = SDMMC_SLOT_NO_CD;
    slot.wp    = SDMMC_SLOT_NO_WP;

    return esp_vfs_fat_sdmmc_mount(SD_MOUNT_POINT, &host, &slot, &mcfg, &s_card) == ESP_OK;
}

// controllo alimentazione della card tramite LDO interno (obbligatorio sul P4).
// Ritorna false solo se il canale LDO non si riesce ad acquisire.
static bool ldo_accendi(void)
{
    if (s_pwr) return true;
    sd_pwr_ctrl_ldo_config_t ldo = {};
    ldo.ldo_chan_id = SD_LDO_CHAN;            // 4
    if (sd_pwr_ctrl_new_on_chip_ldo(&ldo, &s_pwr) != ESP_OK) {
        s_pwr = nullptr;
        g_status = SD_ST_LDO_FAIL;
        return false;
    }
    return true;
}

// ⛔⛔⛔ TOGLIE DAVVERO LA CORRENTE ALLA CARD, non e' un modo di dire.
// `sd_pwr_ctrl_del_on_chip_ldo()` chiama `esp_ldo_release_channel()`, che quando
// il conteggio dei riferimenti arriva a zero fa `ldo_ll_enable(unit, false)`
// (esp-idf 5.5, esp_hw_support/ldo/esp_ldo_regulator.c:131). Sul P4 LDO_VO4
// alimenta SIA la card SIA il rail VDD_IO_5 dei suoi piedini, quindi spegnendolo
// cade anche l'alimentazione parassita dai pull-up: la card si scarica per
// davvero e alla riaccensione riparte da zero, come dopo uno spegnimento.
static void ldo_spegni(void)
{
    if (!s_pwr) return;
    sd_pwr_ctrl_del_on_chip_ldo(s_pwr);
    s_pwr = nullptr;
}

// 4-bit HS -> 4-bit default -> 1-bit default (robustezza card/cablaggio)
static bool prova_le_tre_andature(void)
{
    return try_mount(4, 40000) || try_mount(4, 20000) || try_mount(1, 20000);
}

// ============================================================================
// ⛔⛔⛔ PERCHE' C'E' UN SECONDO GIRO CON LA CARD SPENTA E RIACCESA
//
//   In questo firmware si esce da OGNI gioco con `esp_restart()` (~30 punti), e
//   la microSD non viene MAI smontata prima. Il reset software azzera il P4 ma
//   NON toglie la corrente alla card, perche' l'LDO interno resta acceso: la
//   card si ritrova al boot successivo esattamente nello stato in cui l'ha
//   lasciata il gioco — e diversi giochi leggono da SD MENTRE si gioca (NeoGeo,
//   1944, i laserdisc, la cache sprite), quindi il reset la coglie a meta' di
//   un trasferimento a blocchi.
//
//   `sdmmc_card_init()` NON accende ne' spegne niente: imposta solo la tensione
//   e poi parla alla card (CMD52, CMD0, CMD8, ACMD41). L'esp-idf tollera
//   l'errore di CRC del CMD52 e lo dice in chiaro nel commento di
//   `sdmmc_io_reset()`: «CRC errors are also allowed ... especially after ESP32
//   restart WITHOUT POWER CYCLING the SD card». Ma i passi dopo non sono
//   tolleranti: una card impuntata fa fallire `send_op_cond` (0x107) o l'init
//   dell'host (0x103), ed e' documentato che da li' **si esce solo togliendo la
//   corrente** (esp-idf #10294, #14000, arduino-esp32 #7743).
//
//   Le tre andature del primo giro NON servono a niente in quel caso: partono
//   tutte dallo stesso CMD0 sulla stessa card impuntata. L'unica leva vera e'
//   spegnerla. Da qui il sintomo che si vedeva: dopo qualche giro di
//   entra-gioco/esci-gioco il menu di avvio non trovava piu' NIENTE sulla SD e
//   mostrava le tessere segnaposto al posto delle copertine.
//
//   ⭐ Il secondo giro gira SOLO se il primo e' fallito: su una scheda sana
//   questo codice non viene mai eseguito e non costa un microsecondo.
// ============================================================================
static bool sd_mount(void)
{
    if (s_card) return true;
    // ⭐ 14/11/2026: SD gia' data per assente in questo avvio -> «no» SUBITO.
    // Prima ogni lettura (splash, 2 del tema, 9 tessere del menu classico...)
    // rifaceva tre andature + spegni/riaccendi + altre tre: ~13 giri e secondi
    // di schermo nero all'accensione senza microSD.
    if (g_riaccensioni < 0) { g_status = SD_ST_MOUNT_FAIL; return false; }

    if (!ldo_accendi()) return false;              // g_status = SD_ST_LDO_FAIL

    if (prova_le_tre_andature()) { g_status = SD_ST_OK; return true; }

    // Primo giro fallito: la card e' impuntata. Spegnerla e riaccenderla.
    ldo_spegni();
    vTaskDelay(pdMS_TO_TICKS(250));                // scarica: la spec SD ne vuole
                                                   // 1 ms, 250 e' abbondanza gratis
    if (!ldo_accendi()) return false;
    vTaskDelay(pdMS_TO_TICKS(50));                 // rampa dell'LDO prima del CMD0

    if (prova_le_tre_andature()) {
        g_riaccensioni++;                          // contata SOLO se ha funzionato
        g_status = SD_ST_OK;
        return true;
    }

    g_riaccensioni = -1;                           // SD assente: non si riprova piu'
    g_status = SD_ST_MOUNT_FAIL;
    return false;
}

static bool is_pce(const char *name)
{
    size_t l = strlen(name);
    return l > 4 && strcasecmp(name + l - 4, ".pce") == 0;
}

static void basename_noext(const char *fname, char *out, size_t outsz)
{
    size_t l = strlen(fname);
    if (l > 4) l -= 4;                 // togli ".pce"
    if (l >= outsz) l = outsz - 1;
    memcpy(out, fname, l);
    out[l] = 0;
}

static void scan_into(const char *dirpath, RomEntry *out, int maxn, int *count)
{
    DIR *d = opendir(dirpath);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != nullptr && *count < maxn) {
        if (is_pce(e->d_name)) {
            RomEntry *r = &out[*count];
            snprintf(r->path, sizeof(r->path), "%s/%s", dirpath, e->d_name);
            basename_noext(e->d_name, r->name, sizeof(r->name));
            (*count)++;
        }
    }
    closedir(d);
}

static int cmp_entry(const void *a, const void *b)
{
    return strcasecmp(((const RomEntry *)a)->name, ((const RomEntry *)b)->name);
}

int sd_list_roms(RomEntry *out, int maxn)
{
    g_status = SD_ST_NONE;
    if (!sd_mount()) return 0;          // g_status gia' impostato (LDO/MOUNT)

    int count = 0;
    scan_into(SD_MOUNT_POINT "/roms", out, maxn, &count);
    if (count == 0) scan_into(SD_MOUNT_POINT, out, maxn, &count);

    if (count > 1) qsort(out, count, sizeof(RomEntry), cmp_entry);
    g_status = (count > 0) ? SD_ST_OK : SD_ST_NO_PCE;
    return count;
}

bool sd_mount_ready(void)
{
    return sd_mount();                  // sd_mount e' gia' idempotente
}

size_t sd_read_exact(const char *path, void *dst, size_t len)
{
    if (!sd_mount() || !dst || !len) return 0;
    FILE *fp = fopen(path, "rb");
    if (!fp) { g_status = SD_ST_READ_FAIL; return 0; }
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz != (long)len) {              // lunghezza sbagliata = converter non
        fclose(fp);                     // rilanciato o file a meta': dirlo subito
        g_status = SD_ST_READ_FAIL;
        return 0;
    }
    size_t got = fread(dst, 1, len, fp);
    fclose(fp);
    if (got != len) { g_status = SD_ST_READ_FAIL; return 0; }
    return got;
}

uint8_t *sd_read_rom(const char *path, size_t *out_size)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) { g_status = SD_ST_READ_FAIL; return nullptr; }
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz < 0x2000 || sz > 0x1000000) { fclose(fp); g_status = SD_ST_READ_FAIL; return nullptr; }

    uint8_t *buf = afast(sz);
    if (!buf) { fclose(fp); g_status = SD_ST_READ_FAIL; return nullptr; }
    size_t got = fread(buf, 1, sz, fp);
    fclose(fp);
    if (got != (size_t)sz) { free(buf); g_status = SD_ST_READ_FAIL; return nullptr; }

    *out_size = sz;
    return buf;
}

// ============================================================ SCREENSHOT I/O
#define ART_DIR    SD_MOUNT_POINT "/art"
#define ART_MAGIC  0x5343              // 'CS' (Cabinatone Screenshot)

static void art_path(const char *name, char *out, size_t n)
{
    snprintf(out, n, "%s/%s.scr", ART_DIR, name);
}

bool art_exists(const char *name)
{
    if (!sd_mount()) return false;
    char p[320]; art_path(name, p, sizeof(p));
    struct stat st;
    return stat(p, &st) == 0 && st.st_size > 6;
}

bool art_save(const char *name, const uint16_t *px, int w, int h)
{
    if (!sd_mount() || w < 8 || h < 8) return false;
    mkdir(ART_DIR, 0777);                       // no-op se esiste gia'
    char p[320]; art_path(name, p, sizeof(p));
    FILE *f = fopen(p, "wb");
    if (!f) return false;
    uint16_t hdr[3] = { ART_MAGIC, (uint16_t)w, (uint16_t)h };
    bool ok = fwrite(hdr, sizeof(uint16_t), 3, f) == 3 &&
              fwrite(px, sizeof(uint16_t), (size_t)w * h, f) == (size_t)w * h;
    fclose(f);
    if (!ok) remove(p);                          // niente file mezzo scritto
    return ok;
}

// Carica un file .scr (magic+w+h+RGB565) da un percorso qualsiasi in un buffer
// PSRAM appena allocato (il chiamante lo libera). nullptr se assente/errore.
uint16_t *sd_load_scr(const char *path, int *ow, int *oh)
{
    if (!sd_mount()) return nullptr;
    FILE *f = fopen(path, "rb");
    if (!f) return nullptr;
    uint16_t hdr[3];
    if (fread(hdr, sizeof(uint16_t), 3, f) != 3 || hdr[0] != ART_MAGIC) { fclose(f); return nullptr; }
    int w = hdr[1], h = hdr[2];
    if (w < 8 || h < 8 || w > 1024 || h > 1024) { fclose(f); return nullptr; }
    uint16_t *buf = (uint16_t *)heap_caps_malloc((size_t)w * h * 2, MALLOC_CAP_SPIRAM);
    if (!buf) { fclose(f); return nullptr; }
    size_t got = fread(buf, sizeof(uint16_t), (size_t)w * h, f);
    fclose(f);
    if (got != (size_t)w * h) { heap_caps_free(buf); return nullptr; }
    *ow = w; *oh = h;
    return buf;
}

uint16_t *art_load(const char *name, int *ow, int *oh)
{
    if (!sd_mount()) return nullptr;
    char p[320]; art_path(name, p, sizeof(p));
    return sd_load_scr(p, ow, oh);
}

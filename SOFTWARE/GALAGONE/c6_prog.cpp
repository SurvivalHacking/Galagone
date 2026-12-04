// c6_prog.cpp — vedi c6_prog.h
#include <Arduino.h>
#include <string.h>
#include <sys/stat.h>

#include "esp_heap_caps.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_loader.h"
#include "esp_loader_stubs.h"
#include "esp32_port.h"
#include "md5_hash.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "font8x8.h"
#include "sd_rom.h"
#include "input_bt.h"
#include "lingua.h"
#include "c6_prog.h"

// bit dei tasti, come negli altri menu (chooser.cpp, impostazioni_menu.cpp)
#define B_FIRE  0x10
#define B_START 0x20

extern jd9165_lcd lcd;            // l'oggetto display del GALAGONE (GALAGONE.ino)

// ---------------------------------------------------------------- cablaggio
#define C6_PIN_VERSO_RXD  32      // P4 trasmette qui (va all'RXD del C6)
#define C6_PIN_DA_TXD     33      // P4 riceve qui   (viene dal TXD del C6)
#define C6_PIN_EN         54      // reset del C6, gia' sulla scheda
#define C6_PIN_BOOT       20      // IO9 del C6
#define C6_UART           UART_NUM_1
#define C6_BAUD_CONNECT   115200  // baud del bootloader ROM (fisso)
#define C6_BAUD_FLASH     921600  // baud dopo aver agganciato lo stub

// ------------------------------------------------- cosa si scrive nel C6
// Due modi, e il primo che si trova vince:
//
//   1. FILE UNICO  /C6/firmware.bin  -> scritto tutto a partire da 0x0.
//      E' il formato in cui girano i firmware gia' pronti, per esempio
//      l'esp-hosted di ESPHome (network_adapter_esp32c6.bin) o il
//      JC-C6-slave di Guition: dentro ci sono gia' bootloader, tabella
//      delle partizioni e applicazione ai loro posti.
//
//   2. QUATTRO PEZZI, come li esporta Arduino IDE dal progetto
//      C6_BLE_Bridge_V2 con «Esporta binario compilato».
//
// ⚠️ Un file unico va scritto a 0x0 SOLO se e' un'immagine completa. Si
// riconosce dal primo byte, 0xE9, che e' l'inizio del bootloader del C6: se
// manca, quasi sicuramente e' la sola applicazione (andrebbe a 0x10000) e
// scriverla a 0x0 lascerebbe il C6 muto. Per questo il controllo c'e'.
#define C6_DIR "/sdcard/C6"
#define C6_FILE_UNICO C6_DIR "/firmware.bin"

struct Pezzo { uint32_t offset; const char *file; const char *nome; };
static const Pezzo PEZZI_4[] = {
    { 0x0UL,     C6_DIR "/bootloader.bin", "BOOTLOADER" },
    { 0x8000UL,  C6_DIR "/partitions.bin", "PARTITIONS" },
    { 0xE000UL,  C6_DIR "/boot_app0.bin",  "BOOT_APP0"  },
    { 0x10000UL, C6_DIR "/app.bin",        "APP"        },
};
static const Pezzo PEZZO_UNICO[] = {
    { 0x0UL, C6_FILE_UNICO, "FIRMWARE" },
};
#define NPEZZI_MAX 4

static const Pezzo *PEZZI  = PEZZI_4;    // deciso all'apertura della schermata
static int          NPEZZI = 4;
static bool         s_unico = false;

static uint32_t s_dim[NPEZZI_MAX];             // dimensioni lette dalla SD
static char     s_md5[NPEZZI_MAX][33];         // MD5 dei file sulla SD
static uint32_t s_totale = 0;

// ---------------------------------------------------------------- schermo
#define SW 1024
#define SH 600
#define HEADER_H 150
#define C_NERO   0x0000
#define C_BLU    0x000F
#define C_VERDE  0x03E0
#define C_ROSSO  0xF800
#define C_LIME   0x07E0
#define C_GIALLO 0xFFE0
#define C_BIANCO 0xFFFF

static uint16_t *s_fb = nullptr;

static void riquadro(int x, int y, int w, int h, uint16_t c)
{
    if (!s_fb) return;
    for (int py = y; py < y + h; py++) {
        if (py < 0 || py >= SH) continue;
        for (int px = x; px < x + w; px++) {
            if (px < 0 || px >= SW) continue;
            s_fb[(size_t)py * SW + px] = c;
        }
    }
}

static void cornice(int x, int y, int w, int h, uint16_t c)
{
    riquadro(x, y, w, 2, c);  riquadro(x, y + h - 2, w, 2, c);
    riquadro(x, y, 2, h, c);  riquadro(x + w - 2, y, 2, h, c);
}

static void testo(int x, int y, const char *s, int n, int sc, uint16_t c)
{
    if (!s_fb) return;
    for (int i = 0; i < n && s[i]; i++) {
        char ch = s[i];
        if (ch < 0x20 || ch > 0x7E) ch = 0x20;
        const uint8_t *g = FONT8X8[ch - 0x20];
        for (int r = 0; r < 8; r++)
            for (int col = 0; col < 8; col++)
                if (g[r] & (1 << col))
                    riquadro(x + (i * 8 + col) * sc, y + r * sc, sc, sc, c);
    }
}

static int centrato(const char *s, int y, int sc, uint16_t c)
{
    const char *p = s;
    for (;;) {
        const char *a_capo = strchr(p, '\n');
        int n = a_capo ? (int)(a_capo - p) : (int)strlen(p);
        int s2 = sc;
        while (s2 > 2 && n * 8 * s2 > SW - 16) s2--;
        int x = (SW - n * 8 * s2) / 2;
        if (x < 0) x = 0;
        testo(x, y, p, n, s2, c);
        y += 8 * s2 + 4 * s2;
        if (!a_capo) break;
        p = a_capo + 1;
    }
    return y;
}

static void mostra(void) { if (s_fb) lcd.lcd_draw_bitmap(0, 0, SW, SH, s_fb); }

static void intestazione(void)
{
    riquadro(0, 0, SW, HEADER_H, C_BLU);
    centrato(TR("PROGRAMMA ESP32C6", "ESP32C6 PROGRAMMING"), 24, 4, C_GIALLO);
    centrato(TR("firmware del gamepad Bluetooth, dalla SD",
                "Bluetooth gamepad firmware, from the SD"), 88, 2, C_BIANCO);
    riquadro(0, HEADER_H - 3, SW, 3, C_GIALLO);
}

static void corpo_pulito(void) { riquadro(0, HEADER_H, SW, SH - HEADER_H, C_NERO); }

static void stato(const char *msg, uint16_t c)
{
    riquadro(0, HEADER_H + 20, SW, 44, C_NERO);
    testo(30, HEADER_H + 28, msg, (int)strlen(msg), 3, c);
    mostra();
}

static void avanzamento(int pct)
{
    const int x = 40, y = HEADER_H + 110, w = SW - 80, h = 64;
    cornice(x, y, w, h, C_BIANCO);
    riquadro(x + 4, y + 4, w - 8, h - 8, C_NERO);
    int pieno = (w - 8) * pct / 100;
    if (pieno > 0) riquadro(x + 4, y + 4, pieno, h - 8, C_LIME);
    char buf[8];
    snprintf(buf, sizeof(buf), "%3d%%", pct);
    riquadro(0, y + h + 18, SW, 52, C_NERO);
    centrato(buf, y + h + 20, 5, C_BIANCO);
    mostra();
}

static void messaggione(uint16_t sfondo, const char *titolo, const char *r1, const char *r2)
{
    riquadro(0, HEADER_H, SW, SH - HEADER_H, sfondo);
    int y = centrato(titolo, HEADER_H + 40, 7, C_BIANCO) + 10;
    if (r1 && r1[0]) y = centrato(r1, y, 3, C_BIANCO);
    if (r2 && r2[0]) centrato(r2, y, 3, C_BIANCO);
    mostra();
}

// ---------------------------------------------------------------- tasti
// Aspetta che si lascino tutti i tasti, poi la prima pressione.
static uint8_t attendi_tasto(uint8_t maschera)
{
    while (bt_raw_buttons() & maschera) vTaskDelay(pdMS_TO_TICKS(30));
    for (;;) {
        uint8_t b = bt_raw_buttons() & maschera;
        if (b) return b;
        vTaskDelay(pdMS_TO_TICKS(30));
    }
}

// ---------------------------------------------------------------- SD
static bool md5_del_file(const char *path, uint32_t *dim, char *md5_out)
{
    FILE *f = fopen(path, "rb");
    if (!f) return false;

    uint8_t *buf = (uint8_t *)malloc(4096);
    if (!buf) { fclose(f); return false; }

    struct MD5Context ctx;
    MD5Init(&ctx);
    uint32_t tot = 0;
    size_t n;
    while ((n = fread(buf, 1, 4096, f)) > 0) {
        MD5Update(&ctx, buf, (unsigned)n);
        tot += (uint32_t)n;
    }
    uint8_t d[16];
    MD5Final(d, &ctx);
    free(buf);
    fclose(f);

    for (int i = 0; i < 16; i++) snprintf(md5_out + i * 2, 3, "%02x", d[i]);
    *dim = tot;
    return tot > 0;
}

// Primo byte del file: 0xE9 = immagine che comincia col bootloader.
static bool comincia_con_bootloader(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    int primo = fgetc(f);
    fclose(f);
    return primo == 0xE9;
}

static bool esiste(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && st.st_size > 0;
}

// Sceglie il modo (file unico o quattro pezzi) e misura dimensione e MD5 di
// quello che andra' scritto. Messaggio d'errore se qualcosa non torna.
static bool prepara_dalla_sd(char *errore, size_t n_err)
{
    if (!sd_mount_ready()) {
        snprintf(errore, n_err, TR("microSD non leggibile.", "microSD not readable."));
        return false;
    }

    s_unico = esiste(C6_FILE_UNICO);
    if (s_unico) {
        if (!comincia_con_bootloader(C6_FILE_UNICO)) {
            snprintf(errore, n_err,
                     TR("/C6/firmware.bin non e' un'immagine completa\n(non comincia col bootloader).",
                        "/C6/firmware.bin is not a full image\n(it does not start with the bootloader)."));
            return false;
        }
        PEZZI = PEZZO_UNICO;
        NPEZZI = 1;
    } else {
        PEZZI = PEZZI_4;
        NPEZZI = 4;
    }

    s_totale = 0;
    for (int i = 0; i < NPEZZI; i++) {
        stato(PEZZI[i].file + 8, C_GIALLO);          // mostra "/C6/xxx.bin"
        if (!md5_del_file(PEZZI[i].file, &s_dim[i], s_md5[i])) {
            snprintf(errore, n_err, TR("manca o non si legge:\n%s", "missing or unreadable:\n%s"),
                     PEZZI[i].file + 8);
            return false;
        }
        s_totale += s_dim[i];
    }
    return true;
}

// ---------------------------------------------------------------- loader
static esp32_port_t s_porta;
static esp_loader_t s_loader;

static const esp_stub_t *stub_c6(esp_loader_t *l, target_chip_t chip, void *ctx)
{
    (void)l; (void)ctx;
    return (chip == ESP32C6_CHIP) ? &esp_stub_esp32c6 : NULL;
}

static bool apri_porta(void)
{
    s_porta.port.ops    = &esp32_uart_ops;
    s_porta.baud_rate   = C6_BAUD_CONNECT;
    s_porta.uart_port   = C6_UART;
    s_porta.uart_rx_pin = (gpio_num_t)C6_PIN_DA_TXD;
    s_porta.uart_tx_pin = (gpio_num_t)C6_PIN_VERSO_RXD;
    s_porta.reset_pin   = (gpio_num_t)C6_PIN_EN;
    s_porta.boot_pin    = (gpio_num_t)C6_PIN_BOOT;
    return esp_loader_init_serial(&s_loader, &s_porta.port) == ESP_LOADER_SUCCESS;
}

static bool collega(void)
{
    esp_loader_connect_args_t args = ESP_LOADER_CONNECT_DEFAULT();
    esp_loader_error_t e = esp_loader_connect_with_stub_provider(&s_loader, &args, stub_c6, NULL);
    printf("[C6] connect_with_stub -> %d\n", (int)e);
    return e == ESP_LOADER_SUCCESS;
}

// Il C6 ha gia' esattamente questi quattro pezzi?
static bool gia_aggiornato(void)
{
    for (int i = 0; i < NPEZZI; i++)
        if (esp_loader_flash_verify_known_md5(&s_loader, PEZZI[i].offset, s_dim[i],
                                              (const uint8_t *)s_md5[i]) != ESP_LOADER_SUCCESS)
            return false;
    return true;
}

// Scrive un pezzo leggendolo dalla SD a blocchi di 4 KB.
static bool scrivi_pezzo(int i, uint32_t *fatti)
{
    FILE *f = fopen(PEZZI[i].file, "rb");
    if (!f) return false;

    uint8_t *buf = (uint8_t *)malloc(4096);
    if (!buf) { fclose(f); return false; }

    esp_loader_flash_cfg_t cfg = {};
    cfg.offset      = PEZZI[i].offset;
    cfg.image_size  = s_dim[i];
    cfg.block_size  = 4096;
    cfg.skip_verify = true;                    // la verifica si fa alla fine

    bool ok = esp_loader_flash_start(&s_loader, &cfg) == ESP_LOADER_SUCCESS;
    int ultimo = -1;
    uint32_t scritti = 0;
    while (ok && scritti < cfg.image_size) {
        size_t n = fread(buf, 1, 4096, f);
        if (n == 0) { ok = false; break; }
        if (esp_loader_flash_write(&s_loader, &cfg, buf, (uint32_t)n) != ESP_LOADER_SUCCESS) {
            ok = false;
            break;
        }
        scritti += (uint32_t)n;
        *fatti  += (uint32_t)n;
        int pct = (int)((uint64_t)(*fatti) * 100 / (s_totale ? s_totale : 1));
        if (pct != ultimo) { avanzamento(pct); ultimo = pct; }
    }
    if (ok) ok = esp_loader_flash_finish(&s_loader, &cfg) == ESP_LOADER_SUCCESS;

    free(buf);
    fclose(f);
    return ok;
}

// ---------------------------------------------------------------- schermata
void c6_prog_schermata(void)
{
    s_fb = (uint16_t *)heap_caps_malloc((size_t)SW * SH * 2, MALLOC_CAP_SPIRAM);
    if (!s_fb) return;                          // niente PSRAM: si torna al menu

    riquadro(0, 0, SW, SH, C_NERO);
    intestazione();

    char err[160];
    centrato(TR("Leggo i file dalla microSD...", "Reading the files from the microSD..."),
             HEADER_H + 30, 3, C_BIANCO);
    mostra();

    if (!prepara_dalla_sd(err, sizeof(err))) {
        messaggione(C_ROSSO, TR("ERRORE", "ERROR"), err,
                    TR("START per tornare al menu", "START to go back"));
        attendi_tasto(B_START | B_FIRE);
        free(s_fb); s_fb = nullptr;
        return;
    }

    // conferma
    corpo_pulito();
    char riga[96];
    snprintf(riga, sizeof(riga),
             s_unico ? TR("/C6/firmware.bin: %lu byte", "/C6/firmware.bin: %lu bytes")
                     : TR("4 file in /C6: %lu byte", "4 files in /C6: %lu bytes"),
             (unsigned long)s_totale);
    int y = centrato(riga, HEADER_H + 40, 3, C_BIANCO) + 20;
    y = centrato(TR("A = programma il C6", "A = program the C6"), y, 4, C_LIME) + 10;
    centrato(TR("START = torna al menu", "START = back to the menu"), y, 3, C_BIANCO);
    mostra();

    if (attendi_tasto(B_FIRE | B_START) & B_START) {
        free(s_fb); s_fb = nullptr;
        return;
    }

    // ⚠️ Da qui in avanti la UART del gamepad e' nostra: il bridge usa la
    // STESSA UART1 sugli stessi GPIO 32/33. La si chiude prima di aprire il
    // loader, e a fine lavoro si riavvia la console.
    bt_uart_rilascia();

    corpo_pulito();
    stato(TR("Collegamento al C6...", "Connecting to the C6..."), C_GIALLO);

    bool ok = false;
    if (!apri_porta()) {
        messaggione(C_ROSSO, TR("ERRORE", "ERROR"),
                    TR("UART verso il C6 non apribile.", "cannot open the UART to the C6."), nullptr);
    } else if (!collega()) {
        messaggione(C_ROSSO, TR("ERRORE", "ERROR"),
                    TR("il C6 non risponde.\nControlla i fili GPIO 32, 33 e 20.",
                       "the C6 does not answer.\nCheck the GPIO 32, 33 and 20 wires."), nullptr);
    } else if (gia_aggiornato()) {
        ok = true;
        messaggione(C_BLU, TR("GIA' AGGIORNATO", "ALREADY UP TO DATE"),
                    TR("il C6 ha gia' questo firmware.", "the C6 already has this firmware."), nullptr);
    } else {
        esp_loader_change_transmission_rate(&s_loader, C6_BAUD_FLASH);
        uint32_t fatti = 0;
        ok = true;
        for (int i = 0; i < NPEZZI && ok; i++) {
            char buf[64];
            snprintf(buf, sizeof(buf), TR("Scrittura %s...", "Writing %s..."), PEZZI[i].nome);
            stato(buf, C_GIALLO);
            ok = scrivi_pezzo(i, &fatti);
        }
        if (ok) {
            stato(TR("Verifica finale...", "Final check..."), C_GIALLO);
            ok = collega() && gia_aggiornato();
            if (ok) messaggione(C_VERDE, "OK",
                                TR("firmware scritto e verificato.", "firmware written and verified."),
                                nullptr);
            else    messaggione(C_ROSSO, TR("ERRORE", "ERROR"),
                                TR("scritto, ma la verifica non torna.", "written, but the check failed."),
                                nullptr);
        } else {
            messaggione(C_ROSSO, TR("ERRORE", "ERROR"),
                        TR("scrittura interrotta.", "writing stopped."), nullptr);
        }
    }

    esp_loader_reset_target(&s_loader);         // lascia partire il C6

    centrato(TR("START: riavvia la console", "START: restart the console"), SH - 60, 3, C_BIANCO);
    mostra();
    attendi_tasto(B_START | B_FIRE);

    free(s_fb); s_fb = nullptr;
    // La UART del gamepad e' chiusa e il C6 e' stato resettato: il modo pulito
    // di rimettere tutto a posto e' lo stesso che usa il resto di GALAGONE.
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

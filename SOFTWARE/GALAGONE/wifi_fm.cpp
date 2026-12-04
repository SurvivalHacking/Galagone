// ============================================================================
// wifi_fm.cpp — FILE MANAGER WIFI, lato P4: schermata + server dei file su SD
//
// ⭐⭐ E' il wifi_fm.cpp dello SPINNERINO PLUS (versione del 07/10 con l'OK
// anticipato e pump() fra un blit e l'altro, quella da 390-400 KB/s) portato
// sul CABINATONE. handle(), pump(), make_path(), rm_tree() e il ritmo di
// update() sono gli STESSI, riga per riga ([[feedback_porta_non_riprogettare]]).
// Cambia solo:
//   - il disegno: framebuffer 1024x600 (come IMPOSTAZIONI) invece delle
//     strisce portrait 240x320; FONT8X8 ha gia' le minuscole, quindi la
//     password "galagone" si legge cosi' com'e' senza il LOWER8 dello
//     SPINNERINO;
//   - l'ingresso: bt_raw_buttons() (plancia + gamepad) invece di Input;
//   - la SD: sd_mount_ready() di sd_rom.cpp invece di sd_mount();
//   - l'uscita: START TENUTO 1,2 s, come TEST PLANCIA (a 3 s bt_menu_combo()
//     riavvierebbe la scheda).
//
// Il Wi-Fi e la pagina web stanno sul C6 (C6_BLE_Bridge_V2/fm_wifi.cpp). Il P4
// non ha rete: riceve dal C6 richieste gia' masticate ("apri questo file",
// "scrivi questi 8 KB all'offset X", "dammi l'elenco di /roms") sulla UART
// veloce delle piste SDIO e le esegue sulla microSD. Protocollo: fm_link.h.
//
// ⛔⛔⛔ GLOBALI: un solo puntatore. Lo stato (classe intera), i buffer e la
// UART si prendono all'apertura e si rendono all'uscita
// ([[feedback_pce_lento_globali_soglia_vram]]).
// ============================================================================
#include <Arduino.h>
#include <new>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <errno.h>
#include <sys/stat.h>

#include "driver/uart.h"
#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "font8x8.h"
#include "ble_icona.h"
#include "sd_rom.h"
#include "fm_link.h"
#include "wifi_fm.h"
#include "lingua.h"     // TR(): scritte a schermo in italiano / inglese

extern jd9165_lcd lcd;

#define SD_MOUNT_POINT "/sdcard"         // = sd_rom.cpp

#define FM_UART        UART_NUM_2        // UART1 = gamepad BT (input_bt.cpp)
#define FM_UART_RX_BUF 20480             // > DUE pacchetti WRITE interi: il C6 ne tiene 2 in viaggio
#define FM_UART_TX_BUF 12288             // > un pacchetto di risposta READ

#define WF_START       0x20              // bit START di bt_raw_buttons()
#define WF_USCITA_MS   1200              // come TEST PLANCIA (impostazioni_menu.cpp)
#define WF_RILASCIO_MS 600

// ---------------------------------------------------------------------------
// Disegno sul framebuffer 1024x600 (stesse primitive di impostazioni_menu.cpp)
// ---------------------------------------------------------------------------
static uint16_t *s_fb = nullptr;

static void wf_text(int x, int y, const char *s, uint16_t fg, int SC)
{
  for (int ci = 0; s[ci]; ci++) {
    char c = s[ci];
    if (c < 0x20 || c > 0x7E) c = 0x20;
    const uint8_t *g = FONT8X8[c - 0x20];
    for (int row = 0; row < 8; row++) {
      uint8_t bits = g[row];
      for (int col = 0; col < 8; col++) {
        if (!(bits & (1 << col))) continue;
        for (int dy = 0; dy < SC; dy++) {
          int py = y + row * SC + dy;
          if (py < 0 || py >= LCD_V_RES) continue;
          for (int dx = 0; dx < SC; dx++) {
            int px = x + (ci * 8 + col) * SC + dx;
            if (px < 0 || px >= LCD_H_RES) continue;
            s_fb[(size_t)py * LCD_H_RES + px] = fg;
          }
        }
      }
    }
  }
}

static void wf_text_c(int y, const char *s, uint16_t fg, int SC)
{
  int x = (LCD_H_RES - (int)strlen(s) * 8 * SC) / 2;
  if (x < 0) x = 0;
  wf_text(x, y, s, fg, SC);
}

static void wf_rect(int x, int y, int w, int h, uint16_t c)
{
  for (int yy = y; yy < y + h; yy++) {
    if (yy < 0 || yy >= LCD_V_RES) continue;
    for (int xx = x; xx < x + w; xx++) {
      if (xx < 0 || xx >= LCD_H_RES) continue;
      s_fb[(size_t)yy * LCD_H_RES + xx] = c;
    }
  }
}

static void barra(int y, uint32_t fatti, uint32_t tot, uint16_t bordo, uint16_t pieno)
{
  const int BW = 700, BH = 24, BX = (LCD_H_RES - BW) / 2;
  int n = tot ? (int)((uint64_t)fatti * (BW - 4) / tot) : 0;
  if (n > BW - 4) n = BW - 4;
  wf_rect(BX, y, BW, 2, bordo);
  wf_rect(BX, y + BH - 2, BW, 2, bordo);
  wf_rect(BX, y, 2, BH, bordo);
  wf_rect(BX + BW - 2, y, 2, BH, bordo);
  if (n > 0) wf_rect(BX + 2, y + 2, n, BH - 4, pieno);
}

// "12.3 MB" / "456 KB" / "78 B"
static void fmt_size(char *o, size_t n, uint32_t b)
{
  if (b >= 1024u * 1024u)
    snprintf(o, n, "%lu.%lu MB", (unsigned long)(b >> 20), (unsigned long)(((b & 0xFFFFF) * 10) >> 20));
  else if (b >= 1024u)
    snprintf(o, n, "%lu KB", (unsigned long)(b >> 10));
  else
    snprintf(o, n, "%lu B", (unsigned long)b);
}

// ---------------------------------------------------------------------------
// Operazioni sulla SD (identiche allo SPINNERINO)
// ---------------------------------------------------------------------------
// percorsi di lavoro: ne' sullo stack ne' fra i globali (RAM interna), si
// prende in PSRAM con la schermata e si rende all'uscita
#define S_TMP_N (FM_MAX_PATH + 300)
static char *s_tmp = nullptr;

// crea tutte le cartelle che mancano lungo `full` (escluso l'ultimo pezzo)
static void mkdirs_parent(char *full)
{
  const size_t base = strlen(SD_MOUNT_POINT);
  for (char *p = full + base + 1; *p; p++) {
    if (*p != '/') continue;
    *p = 0;
    mkdir(full, 0775);                   // EEXIST va benissimo
    *p = '/';
  }
}

// Cancella file o cartella con tutto il contenuto. `path` viene allungato e
// riaccorciato sul posto: niente nomi sullo stack, la ricorsione resta leggera.
static bool rm_tree(char *path, size_t cap, int depth)
{
  struct stat st;
  if (stat(path, &st) != 0) return false;
  if (!S_ISDIR(st.st_mode)) return unlink(path) == 0;
  if (depth > 16) return false;
  const size_t L = strlen(path);
  for (;;) {
    DIR *d = opendir(path);
    if (!d) return false;
    bool trovato = false;
    struct dirent *e;
    while ((e = readdir(d)) != nullptr) {
      if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
      if (L + 2 + strlen(e->d_name) > cap) { closedir(d); return false; }
      path[L] = '/';
      strcpy(path + L + 1, e->d_name);
      trovato = true;
      break;
    }
    closedir(d);                         // si cancella a cartella CHIUSA
    if (!trovato) break;
    bool r = rm_tree(path, cap, depth + 1);
    path[L] = 0;
    if (!r) return false;
  }
  return rmdir(path) == 0;
}

// ---------------------------------------------------------------------------
// WifiFileMenu — la classe dello SPINNERINO, con il disegno rifatto
// ---------------------------------------------------------------------------
class WifiFileMenu {
public:
  void init();
  void update();        // serve la UART del C6 per ~30 ms
  void render();        // ridisegna al massimo ogni 250 ms, e solo se cambia
  void close();         // libera UART e buffer (uscita dalla schermata)

private:
  bool            _open;

  // collegamento col C6
  FmRx            _rx;
  uint8_t        *_rxbuf;          // FM_MAX_PAYLOAD (PSRAM)
  uint8_t        *_txbuf;          // FM_MAX_PAYLOAD (PSRAM)
  uint8_t        *_tmp;            // 1024 byte di lettura UART (PSRAM: lo stack del loop e' corto)
  uint8_t         _seq;
  unsigned long   _hb_t;           // ultimo FM_T_WIFI_ON spedito
  unsigned long   _st_t;           // ultimo FM_T_STATUS ricevuto (0 = mai)
  FmStatus        _st;
  unsigned long   _render_t;
  uint32_t        _impronta;       // stato disegnato l'ultima volta
  bool            _sd;             // esito dell'ultimo sd_mount_ready()

  // file in scrittura (upload dal browser)
  int             _wfd;
  uint32_t        _wpos, _wsize;
  // file in lettura (download verso il browser)
  int             _rfd;
  uint32_t        _rsize, _rpos;

  // cosa mostrare
  char           *_path;                    // file in viaggio (PSRAM, FM_MAX_PATH+1)
  bool            _upload;                  // true = arriva, false = parte
  bool            _wfail;                   // scrittura SD fallita DOPO l'OK: si dice al prossimo WRITE/CLOSE
  unsigned long   _op_t;                    // ultimo pezzo trasferito
  unsigned long   _speed_t0;
  uint32_t        _speed_b0;
  uint32_t        _kbs;                     // KB/s misurati
  int             _n_in, _n_out, _n_del;
  char            _err[40];
  unsigned long   _err_t;

  bool sd_ok() { _sd = sd_mount_ready(); return _sd; }
  void send(uint8_t type, uint8_t seq, const uint8_t *data, uint16_t len);
  void ok(const uint8_t *data = nullptr, uint16_t len = 0);
  void fail(const char *msg);
  void handle();
  void pump();          // legge quello che c'e' sulla UART, senza aspettare
  bool make_path(const uint8_t *p, int n, char *out, bool allow_root = false);
  void close_w(bool remove_it);
  void close_r();
  void draw();
};

void WifiFileMenu::init()
{
  _seq = 0; _hb_t = 0; _st_t = 0; _render_t = 0; _impronta = 0;
  memset(&_st, 0, sizeof _st);
  _wfd = -1; _rfd = -1; _wpos = _wsize = _rsize = _rpos = 0;
  _upload = true; _wfail = false; _op_t = 0;
  _speed_t0 = millis(); _speed_b0 = 0; _kbs = 0;
  _n_in = _n_out = _n_del = 0;
  _err[0] = 0; _err_t = 0;

  sd_ok();

  _rxbuf = (uint8_t *)heap_caps_malloc(FM_MAX_PAYLOAD, MALLOC_CAP_SPIRAM);
  _txbuf = (uint8_t *)heap_caps_malloc(FM_MAX_PAYLOAD, MALLOC_CAP_SPIRAM);
  _tmp   = (uint8_t *)heap_caps_malloc(1024, MALLOC_CAP_SPIRAM);
  s_tmp  = (char *)heap_caps_malloc(S_TMP_N, MALLOC_CAP_SPIRAM);
  _path  = (char *)heap_caps_malloc(FM_MAX_PATH + 1, MALLOC_CAP_SPIRAM);
  if (_path) _path[0] = 0;
  _rx.buf = _rxbuf;
  _rx.reset();

  uart_config_t cfg = {};
  cfg.baud_rate  = FM_LINK_BAUD;
  cfg.data_bits  = UART_DATA_8_BITS;
  cfg.parity     = UART_PARITY_DISABLE;
  cfg.stop_bits  = UART_STOP_BITS_1;
  cfg.flow_ctrl  = UART_HW_FLOWCTRL_DISABLE;
  cfg.source_clk = UART_SCLK_DEFAULT;
  bool uart_ok = uart_driver_install(FM_UART, FM_UART_RX_BUF, FM_UART_TX_BUF, 0, NULL, 0) == ESP_OK;
  if (uart_ok) {
    uart_param_config(FM_UART, &cfg);
    uart_set_pin(FM_UART, FM_P4_TX_PIN, FM_P4_RX_PIN, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    gpio_pullup_en((gpio_num_t)FM_P4_RX_PIN);   // C6 non ancora pronto = linea a riposo
    uart_flush_input(FM_UART);
  }
  _open = uart_ok && _rxbuf && _txbuf && _tmp && s_tmp && _path;
  if (!_open) snprintf(_err, sizeof _err, "%s", TR("ERRORE: MEMORIA O UART", "ERROR: MEMORY OR UART"));
}

void WifiFileMenu::close()
{
  close_w(true);                         // upload interrotto: niente file a meta'
  close_r();
  if (uart_is_driver_installed(FM_UART)) uart_driver_delete(FM_UART);
  gpio_reset_pin((gpio_num_t)FM_P4_TX_PIN);
  gpio_reset_pin((gpio_num_t)FM_P4_RX_PIN);
  if (_rxbuf) { heap_caps_free(_rxbuf); _rxbuf = nullptr; }
  if (_txbuf) { heap_caps_free(_txbuf); _txbuf = nullptr; }
  if (_tmp)   { heap_caps_free(_tmp);   _tmp   = nullptr; }
  if (s_tmp)  { heap_caps_free(s_tmp);  s_tmp  = nullptr; }
  if (_path)  { heap_caps_free(_path);  _path  = nullptr; }
  _open = false;
}

void WifiFileMenu::send(uint8_t type, uint8_t seq, const uint8_t *data, uint16_t len)
{
  uint8_t hdr[FM_HDR_LEN], tail[2];
  fm_frame(type, seq, data, len, hdr, tail);
  uart_write_bytes(FM_UART, (const char *)hdr, FM_HDR_LEN);
  if (len) uart_write_bytes(FM_UART, (const char *)data, len);
  uart_write_bytes(FM_UART, (const char *)tail, 2);
}

void WifiFileMenu::ok(const uint8_t *data, uint16_t len) { send(FM_T_OK, _rx.seq, data, len); }

void WifiFileMenu::fail(const char *msg)
{
  send(FM_T_ERR, _rx.seq, (const uint8_t *)msg, strlen(msg));
  strlcpy(_err, msg, sizeof _err);
  _err_t = millis();
}

// Percorso dal C6 ("/roms/x.zip", senza terminatore) -> "/sdcard/roms/x.zip".
// Rifiuta "..", caratteri vietati dalla FAT e la radice (salvo allow_root).
bool WifiFileMenu::make_path(const uint8_t *p, int n, char *out, bool allow_root)
{
  if (n < 1 || n > FM_MAX_PATH || p[0] != '/') return false;
  while (n > 1 && p[n - 1] == '/') n--;  // "/roms/" -> "/roms"
  if (n == 1 && !allow_root) return false;
  for (int i = 0; i < n; i++) {
    uint8_t c = p[i];
    if (c < 0x20 || c == '\\' || c == ':' || c == '*' || c == '?' ||
        c == '"' || c == '<' || c == '>' || c == '|') return false;
    if (c == '/' && i + 1 < n && p[i + 1] == '/') return false;
    if (c == '.' && p[i - 1] == '/' && i + 1 < n && p[i + 1] == '.' &&
        (i + 2 == n || p[i + 2] == '/')) return false;
  }
  const size_t base = strlen(SD_MOUNT_POINT);
  memcpy(out, SD_MOUNT_POINT, base);
  memcpy(out + base, p, n);
  out[base + n] = 0;
  if (n == 1) out[base] = 0;             // radice = "/sdcard"
  return true;
}

void WifiFileMenu::close_w(bool remove_it)
{
  if (_wfd < 0) return;
  ::close(_wfd);
  _wfd = -1;
  if (remove_it && _path && _path[0]) {
    char full[FM_MAX_PATH + 16];
    if (make_path((const uint8_t *)_path, strlen(_path), full)) unlink(full);
  }
}

void WifiFileMenu::close_r()
{
  if (_rfd < 0) return;
  ::close(_rfd);
  _rfd = -1;
}

void WifiFileMenu::handle()
{
  const uint8_t *p = _rxbuf;
  const uint16_t n = _rx.len;
  char full[FM_MAX_PATH + 16];

  switch (_rx.type) {
    case FM_T_STATUS:
      if (n >= sizeof(FmStatus)) memcpy(&_st, p, sizeof(FmStatus));
      _st_t = millis();
      return;

    case FM_T_INFO: {
      if (!sd_ok()) { fail("SD NON PRESENTE"); return; }
      uint64_t tot = 0, lib = 0;
      if (esp_vfs_fat_info(SD_MOUNT_POINT, &tot, &lib) != ESP_OK) { fail("SD ILLEGGIBILE"); return; }
      uint8_t o[8];
      fm_put_u32(o, (uint32_t)(tot >> 10));
      fm_put_u32(o + 4, (uint32_t)(lib >> 10));
      ok(o, 8);
      return;
    }

    case FM_T_LIST: {
      if (n < 3 || !make_path(p + 2, n - 2, full, true)) { fail("PERCORSO NON VALIDO"); return; }
      if (!sd_ok()) { fail("SD NON PRESENTE"); return; }
      const uint16_t primo = fm_get_u16(p);
      DIR *d = opendir(full);
      if (!d) { fail("CARTELLA INESISTENTE"); return; }
      uint8_t *o = _txbuf;
      int pos = 1, idx = 0;
      o[0] = 0;                           // "altri": 1 se l'elenco continua
      const size_t fl = strlen(full);
      struct dirent *e;
      while ((e = readdir(d)) != nullptr) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (idx++ < primo) continue;
        const bool dir = (e->d_type == DT_DIR);
        uint32_t size = 0;
        if (!dir && fl + 2 + strlen(e->d_name) < S_TMP_N) {
          struct stat st;
          snprintf(s_tmp, S_TMP_N, "%s/%s", full, e->d_name);
          if (stat(s_tmp, &st) == 0) size = (uint32_t)st.st_size;
        }
        char riga[300];
        int l = snprintf(riga, sizeof riga, "%c\t%lu\t%s\n", dir ? 'D' : 'F',
                         (unsigned long)size, e->d_name);
        if (l <= 0 || l >= (int)sizeof riga) continue;
        if (pos + l > FM_MAX_DATA) { o[0] = 1; break; }   // il resto alla prossima
        memcpy(o + pos, riga, l);
        pos += l;
      }
      closedir(d);
      ok(o, pos);
      return;
    }

    case FM_T_OPEN_W: {
      if (n < 6 || !make_path(p + 4, n - 4, full)) { fail("PERCORSO NON VALIDO"); return; }
      if (!sd_ok()) { fail("SD NON PRESENTE"); return; }
      close_w(true);                      // un upload precedente rimasto a meta'
      mkdirs_parent(full);
      _wfd = ::open(full, O_WRONLY | O_CREAT | O_TRUNC, 0664);
      if (_wfd < 0) { fail("IMPOSSIBILE CREARE IL FILE"); return; }
      _wsize = fm_get_u32(p);
      _wpos  = 0;
      _wfail = false;
      memcpy(_path, p + 4, n - 4); _path[n - 4] = 0;
      _upload = true;
      _op_t = millis(); _speed_t0 = _op_t; _speed_b0 = 0; _kbs = 0;
      ok();
      return;
    }

    case FM_T_WRITE: {
      if (_wfail) { fail("SD PIENA O ERRORE SCRITTURA"); return; }
      if (_wfd < 0 || n < 4) { fail("NESSUN FILE APERTO"); return; }
      const uint32_t off = fm_get_u32(p);
      const uint32_t len = n - 4;
      if (off + len <= _wpos && off < _wpos) { ok(); return; }  // pezzo ripetuto: c'e' gia'
      // In anticipo: un pezzo prima di questo si e' perso sul filo (il C6 ne
      // tiene 2 in viaggio). Niente risposta: il C6 non riceve l'OK del pezzo
      // perso, va in timeout e li rispedisce tutti e due in ordine.
      if (off > _wpos) return;
      if (off != _wpos) { fail("PEZZO FUORI POSTO"); close_w(true); return; }
      // OK SUBITO, la SD dopo: il C6 spedisce il pezzo seguente e i suoi
      // ~20 ms sul filo passano mentre la SD scrive questo (il driver lo
      // raccoglie nel buffer di ricezione, ci stanno due pezzi). _rxbuf
      // resta intatto: il prossimo feed() arriva solo dopo questo return.
      // Se la scrittura fallisce lo si dice al WRITE o al CLOSE seguente,
      // e il file a meta' si cancella.
      ok();
      if (::write(_wfd, p + 4, len) != (ssize_t)len) {
        _wfail = true;
        strlcpy(_err, "SD PIENA O ERRORE SCRITTURA", sizeof _err);
        _err_t = millis();
        close_w(true);
        return;
      }
      _wpos += len;
      _op_t = millis();
      return;
    }

    case FM_T_CLOSE_W: {
      if (_wfail) { fail("SD PIENA O ERRORE SCRITTURA"); return; }
      if (_wfd < 0) { fail("NESSUN FILE APERTO"); return; }
      const bool giusto = (_wpos == _wsize);
      if (::fsync(_wfd) != 0 || ::close(_wfd) != 0) {
        _wfd = -1;
        fail("ERRORE IN CHIUSURA");
        return;
      }
      _wfd = -1;
      if (!giusto) {
        if (make_path((const uint8_t *)_path, strlen(_path), full)) unlink(full);
        fail("FILE INCOMPLETO");
        return;
      }
      _n_in++;
      ok();
      return;
    }

    case FM_T_ABORT_W:
      close_w(true);
      ok();
      return;

    case FM_T_OPEN_R: {
      if (!make_path(p, n, full)) { fail("PERCORSO NON VALIDO"); return; }
      if (!sd_ok()) { fail("SD NON PRESENTE"); return; }
      close_r();
      struct stat st;
      if (stat(full, &st) != 0 || S_ISDIR(st.st_mode)) { fail("FILE INESISTENTE"); return; }
      _rfd = ::open(full, O_RDONLY);
      if (_rfd < 0) { fail("IMPOSSIBILE APRIRE IL FILE"); return; }
      _rsize = (uint32_t)st.st_size;
      _rpos  = 0;
      memcpy(_path, p, n); _path[n] = 0;
      _upload = false;
      _op_t = millis(); _speed_t0 = _op_t; _speed_b0 = 0; _kbs = 0;
      uint8_t o[4];
      fm_put_u32(o, _rsize);
      ok(o, 4);
      return;
    }

    case FM_T_READ: {
      if (_rfd < 0 || n < 6) { fail("NESSUN FILE APERTO"); return; }
      const uint32_t off = fm_get_u32(p);
      uint32_t quanti = fm_get_u16(p + 4);
      if (quanti > FM_MAX_DATA) quanti = FM_MAX_DATA;
      if (lseek(_rfd, off, SEEK_SET) < 0) { fail("ERRORE DI LETTURA"); return; }
      ssize_t r = ::read(_rfd, _txbuf, quanti);
      if (r < 0) { fail("ERRORE DI LETTURA"); return; }
      _rpos = off + r;
      _op_t = millis();
      if (_rpos >= _rsize && r > 0) _n_out++;
      ok(_txbuf, (uint16_t)r);
      return;
    }

    case FM_T_CLOSE_R:
      close_r();
      ok();
      return;

    case FM_T_DELETE: {
      if (!make_path(p, n, full)) { fail("PERCORSO NON VALIDO"); return; }
      if (!sd_ok()) { fail("SD NON PRESENTE"); return; }
      strlcpy(s_tmp, full, S_TMP_N);
      if (!rm_tree(s_tmp, S_TMP_N - 1, 0)) { fail("CANCELLAZIONE NON RIUSCITA"); return; }
      _n_del++;
      ok();
      return;
    }

    case FM_T_MKDIR: {
      if (!make_path(p, n, full)) { fail("PERCORSO NON VALIDO"); return; }
      if (!sd_ok()) { fail("SD NON PRESENTE"); return; }
      mkdirs_parent(full);
      if (mkdir(full, 0775) != 0 && errno != EEXIST) { fail("CARTELLA NON CREATA"); return; }
      ok();
      return;
    }

    case FM_T_RENAME: {
      const uint8_t *z = (const uint8_t *)memchr(p, 0, n);
      if (!z) { fail("PERCORSO NON VALIDO"); return; }
      const int n1 = z - p;
      char full2[FM_MAX_PATH + 16];
      if (!make_path(p, n1, full) || !make_path(z + 1, n - n1 - 1, full2)) {
        fail("PERCORSO NON VALIDO");
        return;
      }
      if (!sd_ok()) { fail("SD NON PRESENTE"); return; }
      struct stat st;
      if (stat(full2, &st) == 0) { fail("NOME GIA USATO"); return; }
      if (rename(full, full2) != 0) { fail("RINOMINA NON RIUSCITA"); return; }
      ok();
      return;
    }

    default:
      return;                             // tipo sconosciuto: si ignora
  }
}

void WifiFileMenu::pump()
{
  size_t avail = 0;
  while (uart_get_buffered_data_len(FM_UART, &avail) == ESP_OK && avail) {
    const int n = uart_read_bytes(FM_UART, _tmp, avail < 1024 ? avail : 1024, 0);
    if (n <= 0) break;
    for (int i = 0; i < n; i++)
      if (_rx.feed(_tmp[i])) handle();
  }
}

void WifiFileMenu::update()
{
  if (!_open) { vTaskDelay(pdMS_TO_TICKS(16)); return; }

  const unsigned long t0 = millis();
  if (t0 - _hb_t >= 1000) {
    _hb_t = t0;
    send(FM_T_WIFI_ON, _seq++, nullptr, 0);
  }

  while (millis() - t0 < 30) {
    size_t avail = 0;
    uart_get_buffered_data_len(FM_UART, &avail);
    int n;
    if (avail == 0) n = uart_read_bytes(FM_UART, _tmp, 1, pdMS_TO_TICKS(2));
    else n = uart_read_bytes(FM_UART, _tmp, avail < 1024 ? avail : 1024, 0);
    for (int i = 0; i < n; i++)
      if (_rx.feed(_tmp[i])) handle();
  }

  // velocita': media sull'ultimo secondo
  const uint32_t fatti = _upload ? _wpos : _rpos;
  const unsigned long dt = millis() - _speed_t0;
  if (dt >= 1000) {
    _kbs = (fatti >= _speed_b0) ? (uint32_t)((uint64_t)(fatti - _speed_b0) * 1000 / dt / 1024) : 0;
    _speed_b0 = fatti;
    _speed_t0 = millis();
  }
}

// Geometria, contata sui 1024x600 come impostazioni_menu.cpp:
//   titolo SC5            20..60
//   "collegati alla rete" SC2  90..106     GALAGONE SC4    112..144
//   "password"            SC2 160..176     galagone SC4    182..214
//   "e apri nel browser"  SC2 230..246     192.168.4.1 SC4 252..284
//   stato C6 SC3          310..334         seconda riga SC2 342..358
//   SD SC2                366..382
//   RICEVO/INVIO SC2      400..416         nome SC3 422..446
//   barra 700x24          452..476         "a / b   KB/S" SC2 486..502
//   contatori SC2         520..536         errore SC2 544..560
//   uscita SC2            572..588         <- 600 e' il fondo
void WifiFileMenu::draw()
{
  memset(s_fb, 0, (size_t)LCD_H_RES * LCD_V_RES * 2);
  const uint16_t BIANCO = 0xFFFF, AMBRA = 0xFE60, VERDE = 0x07E0,
                 GRIGIO = 0x8C51, CIANO = 0x07FF, ROSSO = 0xF800, GIALLO = 0xFFE0;
  const unsigned long ora = millis();

  wf_text_c(20, "FILE MANAGER WIFI", GIALLO, 5);

  wf_text_c(90,  TR("collegati alla rete", "connect to the network"), CIANO, 2);
  wf_text_c(112, FM_AP_SSID, BIANCO, 4);
  wf_text_c(160, "password", CIANO, 2);
  wf_text_c(182, FM_AP_PASS, BIANCO, 4);
  wf_text_c(230, TR("e apri nel browser", "and open in the browser"), CIANO, 2);
  wf_text_c(252, FM_AP_IP, BIANCO, 4);

  // ---- stato del C6
  const char *s1; uint16_t c1;
  // ⚠️ 48 e non 40 (23/10/2026): «AGGIORNA IL FIRMWARE C6 (P4_C6_Programmer)»
  //    sono 42 caratteri + lo zero, e la `strcpy` scriveva 3 byte oltre la fine.
  char s2[48] = "";
  if (!_open) { s1 = _err; c1 = ROSSO; }
  else if (_st_t == 0 || ora - _st_t > 3500) {
    if (ora - _hb_t < 3000 && _st_t == 0 && _seq < 4) { s1 = TR("AVVIO RETE...", "STARTING NETWORK..."); c1 = AMBRA; }
    else {
      s1 = TR("C6 NON RISPONDE", "C6 NOT RESPONDING"); c1 = ROSSO;
      strcpy(s2, TR("AGGIORNA IL FIRMWARE C6 (P4_C6_Programmer)",
                    "UPDATE THE C6 FIRMWARE (P4_C6_Programmer)"));
    }
  } else if (_st.version != FM_PROTO_VERSION) {
    s1 = TR("FIRMWARE C6 DIVERSO", "C6 FIRMWARE MISMATCH"); c1 = ROSSO;
    strcpy(s2, TR("RIPROGRAMMA IL C6", "REFLASH THE C6"));
  } else if (!_st.ap_on) { s1 = TR("ACCENSIONE RETE...", "TURNING NETWORK ON..."); c1 = AMBRA; }
  else {
    s1 = TR("RETE ACCESA", "NETWORK ON"); c1 = VERDE;
    if (_st.clients == 0) strcpy(s2, TR("NESSUN DISPOSITIVO", "NO DEVICES"));
    else snprintf(s2, sizeof s2, TR("DISPOSITIVI COLLEGATI: %d", "CONNECTED DEVICES: %d"), _st.clients);
  }
  wf_text_c(310, s1, c1, 3);
  if (s2[0]) wf_text_c(342, s2, c1 == ROSSO ? ROSSO : BIANCO, 2);
  wf_text_c(366, _sd ? TR("SD PRONTA", "SD READY") : TR("SD NON PRESENTE", "NO SD CARD"),
            _sd ? VERDE : ROSSO, 2);

  // ---- trasferimento in corso (o l'ultimo)
  const bool attivo = (_wfd >= 0) || (_rfd >= 0 && ora - _op_t < 2000);
  if (_path && _path[0]) {
    wf_text_c(400,
              attivo ? (_upload ? TR("RICEVO", "RECEIVING") : TR("INVIO", "SENDING"))
                     : (_upload ? TR("ULTIMO RICEVUTO", "LAST RECEIVED") : TR("ULTIMO INVIATO", "LAST SENT")),
              attivo ? AMBRA : GRIGIO, 2);
    // solo il nome, senza cartelle; se e' lungo se ne tiene la FINE
    const char *nome = strrchr(_path, '/');
    nome = nome ? nome + 1 : _path;
    const int maxc = LCD_H_RES / 24 - 2;
    const int l = strlen(nome);
    wf_text_c(422, l > maxc ? nome + (l - maxc) : nome, BIANCO, 3);
    const uint32_t fatti = _upload ? _wpos : _rpos;
    const uint32_t tot   = _upload ? _wsize : _rsize;
    barra(452, fatti, tot, BIANCO, attivo ? VERDE : GRIGIO);
    char a[16], b[16], riga[64];
    fmt_size(a, sizeof a, fatti);
    fmt_size(b, sizeof b, tot);
    if (attivo) snprintf(riga, sizeof riga, "%s / %s   %lu KB/S", a, b, (unsigned long)_kbs);
    else        snprintf(riga, sizeof riga, "%s / %s", a, b);
    wf_text_c(486, riga, attivo ? CIANO : BIANCO, 2);
  } else {
    wf_text_c(422, TR("IN ATTESA DI FILE", "WAITING FOR FILES"), GRIGIO, 3);
  }

  char cnt[48];
  snprintf(cnt, sizeof cnt, TR("RICEVUTI %d   INVIATI %d   CANCELLATI %d",
                               "RECEIVED %d   SENT %d   DELETED %d"), _n_in, _n_out, _n_del);
  wf_text_c(520, cnt, GRIGIO, 2);
  if (_err[0] && _open && ora - _err_t < 15000) wf_text_c(544, _err, ROSSO, 2);

  wf_text_c(572, TR("tieni START ~1 s e torni a IMPOSTAZIONI",
                    "hold START ~1 s to go back to SETTINGS"), GRIGIO, 2);

  ble_icona_disegna(s_fb, LCD_H_RES, LCD_V_RES);
}

void WifiFileMenu::render()
{
  const unsigned long ora = millis();
  // ⛔ Durante un trasferimento si ridisegna ogni 1000 ms, fuori ogni 250.
  // Ogni ridisegno (3 copie da 1,2 MB nel pannello) tiene ferme le
  // interruzioni abbastanza da far traboccare la FIFO della UART a 4 Mbit/s:
  // si perde un pezzo e il C6 lo rispedisce (C6_BLE_Bridge_V2/fm_wifi.cpp,
  // wait_oldest). Ogni 250 ms = quasi ogni pezzo perso = 27 KB/s.
  const bool in_corso = (_wfd >= 0) || (_rfd >= 0 && ora - _op_t < 2000);
  if (_render_t && ora - _render_t < (in_corso ? 1000u : 250u)) return;
  _render_t = ora ? ora : 1;

  // ⭐ Si ridisegna SOLO se cambia qualcosa che si vede: un ridisegno e' un
  // memset da 1,2 MB piu' tre blit, e intanto la UART aspetta (come TEST
  // PLANCIA in impostazioni_menu.cpp).
  const bool c6_ok  = _st_t && ora - _st_t <= 3500;
  const bool attivo = (_wfd >= 0) || (_rfd >= 0 && ora - _op_t < 2000);
  const bool err_on = _err[0] && ora - _err_t < 15000;
  const bool avvio  = ora - _hb_t < 3000 && _st_t == 0 && _seq < 4;
  uint32_t f = 2166136261u;
  #define WF_MIX(v) f = (f ^ (uint32_t)(v)) * 16777619u
  WF_MIX(_open); WF_MIX(c6_ok); WF_MIX(avvio); WF_MIX(_st.version); WF_MIX(_st.ap_on);
  WF_MIX(_st.clients); WF_MIX(_sd); WF_MIX(attivo); WF_MIX(_upload);
  WF_MIX(_upload ? _wpos : _rpos); WF_MIX(_upload ? _wsize : _rsize); WF_MIX(_kbs);
  WF_MIX(_n_in); WF_MIX(_n_out); WF_MIX(_n_del); WF_MIX(err_on); WF_MIX(_err_t);
  WF_MIX(_path && _path[0] ? strlen(_path) : 0);
  WF_MIX(ble_abilitato()); WF_MIX(bt_is_connected());
  #undef WF_MIX
  if (_impronta && f == _impronta) return;
  _impronta = f ? f : 1;

  draw();
  for (int k = 0; k < 3; k++) {          // 3 blit: come gli altri menu del progetto
    lcd.lcd_draw_bitmap(0, 0, LCD_H_RES, LCD_V_RES, s_fb);
    if (_open) pump();                   // un OK in attesa parte subito, non a fine schermo
  }
}

// ---------------------------------------------------------------------------
// pubblico
// ---------------------------------------------------------------------------
void wifi_fm_schermata(uint16_t *fb)
{
  if (!fb) return;
  s_fb = fb;

  // ⛔ La classe NON e' un globale: si costruisce in PSRAM all'apertura
  void *mem = heap_caps_calloc(1, sizeof(WifiFileMenu), MALLOC_CAP_SPIRAM);
  if (!mem) return;
  WifiFileMenu *fm = new (mem) WifiFileMenu;
  fm->init();

  uint32_t start_t0 = 0;
  for (;;) {
    fm->update();
    fm->render();

    // uscita: START TENUTO (vedi WF_USCITA_MS)
    if (bt_raw_buttons() & WF_START) {
      const uint32_t now = millis();
      if (start_t0 == 0) start_t0 = now ? now : 1;
      if ((now - start_t0) >= WF_USCITA_MS) break;
    } else {
      start_t0 = 0;
    }
  }

  fm->close();
  fm->~WifiFileMenu();
  heap_caps_free(mem);

  // ⛔ Si aspetta il RILASCIO di START prima di tornare (come TEST PLANCIA),
  // con un tetto sotto i 3 s di bt_menu_combo(), che riavvierebbe la scheda.
  const uint32_t t0 = millis();
  while ((bt_raw_buttons() & WF_START) && (millis() - t0) < WF_RILASCIO_MS)
    vTaskDelay(pdMS_TO_TICKS(20));
}

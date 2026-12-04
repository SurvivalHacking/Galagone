// ============================================================================
// audio_pce.cpp — audio PC Engine su CABINATONE
//   Codec ES8311 (I2C) + amplificatore + I2S TX  — init portato da SPINNERINO PLUS
//   (stesso codec del GUITION). Alimentato dal PSG del core via psg_update().
//
//   L'audio gira in un TASK dedicato (core 1) che campiona il PSG di continuo a
//   chunk piccoli mentre l'emulazione procede: cattura le variazioni dei registri
//   a meta' frame -> qualita' vicina all'originale. La write I2S bloccante pace l'audio.
// ============================================================================
#include <Arduino.h>
#include <Preferences.h>
#include "esp_timer.h"
#include "driver/i2s_std.h"
#include "driver/i2c_master.h"

#include "board_config.h"
#include "audio_pce.h"
#include "fiera.h"             // volume basso della demo della MODALITA' FIERA

extern "C" {
  #include "psg.h"             // psg_update()
}

// L'audio viene generato SUL CORE DELL'EMULAZIONE (osd_vsync -> audio_pce_pump),
// cosi' non c'e' accesso incrociato tra core allo stato PSG (che causava stalli di
// cache e crollo dell'emulazione). La write I2S e' NON-BLOCCANTE: l'emu non attende
// mai. Il numero di campioni per pump e' calcolato sul TEMPO reale trascorso, cosi'
// l'audio resta a 32kHz reali qualunque sia il frame-rate del gioco.
#define AUD_MAX  1024           // cap campioni (frame stereo) per pump

static i2c_master_dev_handle_t es8311_dev   = nullptr;
static i2s_chan_handle_t       i2s_tx_handle = nullptr;

// --- volume (registro DAC 0x32) ---
#define VOL_REG_MIN   0x30      // sotto questo e' praticamente muto
#define VOL_REG_MAX   0xFF
#define VOL_REG_STEP  0x08
// ⛔⛔ 0 = «NON ANCORA LETTO dalla NVS» (e' sotto VOL_REG_MIN, quindi non puo'
// essere un volume vero). Prima partiva da 0xBF e la NVS la leggeva solo
// `audio_pce_begin()`, cioe' solo il GIOCO: nei menu — dove l'audio non si apre
// e il COIN tenuto 2 s regola comunque il volume — la barra partiva da 0xBF e,
// al rilascio, `audio_pce_vol_save()` SOVRASCRIVEVA il valore scelto dall'utente.
// Ora ogni funzione del volume passa da `vol_carica()`. Nessun byte di globali
// in piu': la sentinella sta nella stessa variabile.
static uint8_t   g_vol_reg = 0;
static Preferences g_prefs;

static void vol_carica(void)
{
    if (g_vol_reg) return;              // gia' letto
    g_prefs.begin("cabinatone", true);
    g_vol_reg = g_prefs.getUChar("vol", 0xBF);
    g_prefs.end();
    if (g_vol_reg < VOL_REG_MIN) g_vol_reg = VOL_REG_MIN;   // mai la sentinella
}

static inline void es_w(uint8_t reg, uint8_t val)
{
    if (!es8311_dev) return;           // codec non ancora inizializzato
    uint8_t buf[2] = { reg, val };
    i2c_master_transmit(es8311_dev, buf, 2, 100);
}

// Sequenza registri ES8311 (identica a SPINNERINO PLUS, driver GALAGONE 4.3 P4)
static void es8311_codec_init(void)
{
    es_w(0x00, 0x1F); delay(20);          // reset
    es_w(0x00, 0x00); delay(20);
    es_w(0x01, 0x30);                     // clock manager (slave, MCLK 256xfs)
    es_w(0x02, 0x00); es_w(0x03, 0x10);
    es_w(0x04, 0x10); es_w(0x05, 0x00);
    es_w(0x06, 0x03);
    es_w(0x07, 0x00); es_w(0x08, 0xFF);
    es_w(0x09, 0x00);                     // SDP_IN  (16 bit)
    es_w(0x0A, 0x00);                     // SDP_OUT (16 bit)
    es_w(0x0B, 0x00);
    es_w(0x0C, 0x00);
    es_w(0x10, 0x1F);                     // CHIP_PWR
    es_w(0x11, 0x7F); delay(10);          // ANALOG_PWR
    es_w(0x00, 0x80); delay(10);          // power up
    es_w(0x0D, 0x01);                     // SYSTEM (DAC on)
    es_w(0x0E, 0x02);
    es_w(0x12, 0x00);
    es_w(0x13, 0x10);
    es_w(0x14, 0x1A);                     // ADC ctrl
    es_w(0x01, 0x3F);                     // clock manager full on
    es_w(0x32, 0xBF);                     // DAC volume
}

void audio_pce_begin(void)
{
    // ⛔⛔⛔ UNA VOLTA SOLA PER ACCENSIONE. Da quando lo splash suona la sua
    // musica (`chooser.cpp:splash_cold_boot()`), questa funzione non la chiama
    // piu' soltanto il task audio del gioco: la chiama anche il MENU DI AVVIO,
    // e i due vivono nello STESSO boot. Una seconda `i2s_new_channel()` su
    // I2S_NUM_0 fallisce perche' il canale e' gia' preso, e una seconda
    // `i2c_master_bus_add_device()` aggiungerebbe un doppione dell'ES8311: il
    // risultato sarebbe **audio muto in TUTTI i giochi**, cioe' un guasto
    // lontanissimo dalla causa ([[feedback_bus_condiviso_un_solo_proprietario]]).
    // ⚠️ La guardia «una volta sola» e' lecita QUI perche' niente viene mai
    // liberato: da questa console si esce da ogni gioco con `esp_restart()`,
    // quindi la statica riparte da zero e il caso «rientro con la risorsa
    // cambiata sotto» non esiste ([[feedback_init_una_volta_sola_vs_rientro]]).
    // ⚠️ E non c'e' corsa fra task: quando suona lo splash il task audio del
    // gioco non esiste ancora (i giochi si lanciano DOPO il menu).
    //
    // ⛔⛔ 25/09 — la guardia ora e' sul CANALE I2S, non su un flag.
    // Lo splash, finita la musica, chiude il suo canale con `audio_pce_end()`:
    // i DMA dell'I2S (~6 KB di RAM INTERNA) presi PRIMA del gioco spingevano la
    // VRAM del PC Engine sotto la soglia di `pce_alloc_calda()` -> VRAM in PSRAM
    // -> **giochi PC Engine rallentati**, solo nell'avvio con lo splash. Il gioco
    // lanciato dopo riapre qui il canale, nel SUO ordine di sempre.
    // Il resto e' gia' ripetibile: PA e bus si riprendono uguali, e il codec si
    // aggancia al bus UNA volta sola (`!es8311_dev` qui sotto), mai il doppione.
    if (i2s_tx_handle) return;          // canale gia' aperto: niente da fare

    // amplificatore ON (piloto entrambi i candidati: pin PA ambiguo sul GUITION)
    pinMode(PA_EN, OUTPUT);      digitalWrite(PA_EN, HIGH);
#ifdef PA_EN_ALT
    pinMode(PA_EN_ALT, OUTPUT);  digitalWrite(PA_EN_ALT, HIGH);
#endif

    // --- bus I2C master + device ES8311 ---
    // ⛔⛔ SI PRENDE IL BUS SE C'E' GIA'. Da quando il pannello del mobile
    // (ec11_mcp.cpp, joystick + tasti su MCP23017) parte anche NEI MENU — dove
    // l'audio non gira e quindi il bus lo apre lui — questo non e' piu' il
    // primo ad arrivare: il gioco lanciato dal menu vive nello STESSO boot, e
    // trova I2C_NUM_0 gia' aperto. Una seconda `i2c_new_master_bus()` torna
    // ESP_ERR_INVALID_STATE e — se non si guarda l'esito, come faceva la riga
    // di prima — lascia `i2c_bus` NON INIZIALIZZATO: l'ES8311 finirebbe su un
    // handle di spazzatura e sarebbe **audio muto in TUTTI i giochi**, un
    // guasto lontanissimo dalla causa ([[feedback_bus_condiviso_un_solo_proprietario]]).
    // ⚠️ I parametri qui sotto devono restare identici a quelli di ec11_mcp.cpp:
    // a seconda di chi apre per primo, il bus e' configurato da uno dei due.
    i2c_master_bus_handle_t i2c_bus = nullptr;
    if (i2c_master_get_bus_handle((i2c_port_num_t)I2C_NUM_0, &i2c_bus) != ESP_OK || !i2c_bus) {
        i2c_master_bus_config_t bus_cfg = {};
        bus_cfg.i2c_port          = I2C_NUM_0;
        bus_cfg.sda_io_num        = (gpio_num_t)I2C_SDA;
        bus_cfg.scl_io_num        = (gpio_num_t)I2C_SCL;
        bus_cfg.clk_source        = I2C_CLK_SRC_DEFAULT;
        bus_cfg.glitch_ignore_cnt = 7;
        if (i2c_new_master_bus(&bus_cfg, &i2c_bus) != ESP_OK) i2c_bus = nullptr;
    }

    i2c_device_config_t dev_cfg = {};
    dev_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    dev_cfg.device_address  = ES8311_I2C_ADDR;
    dev_cfg.scl_speed_hz    = 100000;
    if (i2c_bus && !es8311_dev) i2c_master_bus_add_device(i2c_bus, &dev_cfg, &es8311_dev);

    // --- I2S TX (nuova API IDF v5, obbligatoria su P4) ---
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num  = 6;
    chan_cfg.dma_frame_num = 256;
    i2s_new_channel(&chan_cfg, &i2s_tx_handle, NULL);

    i2s_std_config_t std_cfg = {
        .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(PCE_SAMPLERATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = (gpio_num_t)I2S_MCLK,
            .bclk = (gpio_num_t)I2S_BCLK,
            .ws   = (gpio_num_t)I2S_LRCK,
            .dout = (gpio_num_t)I2S_DOUT,
            .din  = I2S_GPIO_UNUSED,
            .invert_flags = { .mclk_inv = false, .bclk_inv = false, .ws_inv = false },
        },
    };
    std_cfg.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
    i2s_channel_init_std_mode(i2s_tx_handle, &std_cfg);
    i2s_channel_enable(i2s_tx_handle);
    delay(10);

    // il codec va inizializzato DOPO che l'I2S genera gia' l'MCLK
    es8311_codec_init();

    // volume salvato (NVS), applicato al DAC
    vol_carica();
    if (fiera_volume_basso()) {
        // ⭐ Demo della MODALITA' FIERA che nessuno ha toccato: volume fisso.
        audio_pce_vol_fisso_pct(FIERA_VOL_PCT);
        // ⚠️ Il primo tasto (bt_task) puo' arrivare fra il controllo e la
        //    scrittura qui sopra: se e' gia' arrivato, vince il volume dell'utente.
        if (!fiera_volume_basso()) es_w(0x32, g_vol_reg);
    } else {
        es_w(0x32, g_vol_reg);
    }
}

// Chiude il canale I2S e ne restituisce i DMA (RAM interna). La chiama lo splash
// a musica FINITA: nessuno deve essere dentro una `audio_pce_write()`.
void audio_pce_end(void)
{
    if (!i2s_tx_handle) return;
    i2s_channel_disable(i2s_tx_handle);
    i2s_del_channel(i2s_tx_handle);
    i2s_tx_handle = nullptr;
}

void audio_pce_vol_step(int dir)
{
    vol_carica();
    int v = (int)g_vol_reg + (dir > 0 ? VOL_REG_STEP : -VOL_REG_STEP);
    if (v < VOL_REG_MIN) v = VOL_REG_MIN;
    if (v > VOL_REG_MAX) v = VOL_REG_MAX;
    g_vol_reg = (uint8_t)v;
    es_w(0x32, g_vol_reg);
}

int audio_pce_vol_pct(void)
{
    vol_carica();
    int span = VOL_REG_MAX - VOL_REG_MIN;
    int v = (int)g_vol_reg - VOL_REG_MIN;
    if (v < 0) v = 0;
    return (v * 100) / span;
}

void audio_pce_vol_save(void)
{
    vol_carica();
    g_prefs.begin("cabinatone", false);
    g_prefs.putUChar("vol", g_vol_reg);
    g_prefs.end();
}

// Il volume dell'utente (`g_vol_reg`) resta com'e': il gioco lanciato dopo lo
// riscrive sul DAC dentro `audio_pce_begin()`, e la barra continua a mostrarlo.
void audio_pce_vol_fisso_pct(int pct)
{
    if (pct < 0)   pct = 0;
    if (pct > 100) pct = 100;
    es_w(0x32, (uint8_t)(VOL_REG_MIN + ((VOL_REG_MAX - VOL_REG_MIN) * pct) / 100));
}

void audio_pce_vol_utente(void)
{
    vol_carica();
    es_w(0x32, g_vol_reg);
}

void audio_pce_write(const int16_t *stereo, int frames)
{
    if (!i2s_tx_handle || frames <= 0) return;
    size_t written = 0;
    // BLOCCANTE (portMAX_DELAY): aspetta spazio nel DMA -> pacing a tempo reale.
    i2s_channel_write(i2s_tx_handle, stereo, (size_t)frames * 2 * sizeof(int16_t),
                      &written, portMAX_DELAY);
}

void audio_pce_pump(void)
{
    // campioni da generare = tempo reale trascorso * samplerate (audio a 32kHz reali)
    static int64_t last = 0;
    int64_t now = esp_timer_get_time();
    if (last == 0) { last = now; return; }
    int frames = (int)((now - last) * (int64_t)PCE_SAMPLERATE / 1000000);
    if (frames <= 0) return;
    last = now;
    if (frames > AUD_MAX) frames = AUD_MAX;

    static int16_t abuf[AUD_MAX * 2];
    psg_update(abuf, frames, 0x3F);                 // 6 canali PSG
    size_t written = 0;
    // NON-BLOCCANTE (timeout 0): l'emu non aspetta mai; il DMA I2S assorbe/smussa.
    i2s_channel_write(i2s_tx_handle, abuf, (size_t)frames * 2 * 2, &written, 0);
}

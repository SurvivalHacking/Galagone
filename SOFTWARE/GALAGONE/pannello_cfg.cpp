// pannello_cfg.cpp — vedi pannello_cfg.h
#include "pannello_cfg.h"

#include <Preferences.h>
#include "driver/i2c_master.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

// --- memoria permanente (stesso meccanismo usato da schermo.cpp e fiera.cpp) --
#define NVS_SPAZIO   "display"
#define NVS_CHIAVE   "variante"

// Pannello usato finche' nella scheda non c'e' scritto niente. La GUITION V3
// (chip rev 3.x, "Chip Variant: v3.00 or newer") monta il pannello NUOVO.
#if CONFIG_ESP32P4_SELECTS_REV_LESS_V3
#define VARIANTE_PREDEFINITA JD9165_PANNELLO_VECCHIO
#else
#define VARIANTE_PREDEFINITA JD9165_PANNELLO_NUOVO
#endif

jd9165_variante_t pannello_variante_salvata(void)
{
    Preferences p;
    if (!p.begin(NVS_SPAZIO, true)) return VARIANTE_PREDEFINITA;
    int v = p.getInt(NVS_CHIAVE, (int)VARIANTE_PREDEFINITA);
    p.end();
    return (v == (int)JD9165_PANNELLO_NUOVO) ? JD9165_PANNELLO_NUOVO
                                             : JD9165_PANNELLO_VECCHIO;
}

void pannello_imposta_variante(jd9165_variante_t v)
{
    Preferences p;
    if (!p.begin(NVS_SPAZIO, false)) return;
    p.putInt(NVS_CHIAVE, (int)v);
    p.end();
    printf("PANNELLO: salvato: %s\n", jd9165_nome_variante(v));
}

int pannello_pin_reset(jd9165_variante_t v)
{
    return (v == JD9165_PANNELLO_NUOVO) ? JD9165_RST_NUOVO : JD9165_RST_VECCHIO;
}

// --- plancia pulsanti (MCP23017 sul bus I2C) --------------------------------
// COIN = PB2, START = PB3. Si legge direttamente l'expander, senza avviare
// ec11_begin(): qui siamo prima di tutto il resto del firmware.
#define I2C_SDA_PIN      GPIO_NUM_7
#define I2C_SCL_PIN      GPIO_NUM_8
#define MCP_ADDR_MIN     0x20
#define MCP_ADDR_MAX     0x27
#define MCP_REG_IOCON_B1 0x05      // con BANK=1 qui c'e' IOCON: scriverci 0 lo azzera
#define MCP_REG_IODIRB   0x01
#define MCP_REG_GPPUB    0x0D
#define MCP_REG_GPIOB    0x13
#define MCP_PB2_COIN     0x04
#define MCP_PB3_START    0x08
#define LETTURE_TASTI    4         // letture ravvicinate: una istantanea, non un'attesa

// Il bus I2C potrebbe essere gia' aperto da un altro pezzo del firmware: in
// quel caso si riusa, altrimenti lo si apre qui con gli stessi parametri.
static bool bus_i2c(i2c_master_bus_handle_t *bus)
{
    if (i2c_master_get_bus_handle(I2C_NUM_0, bus) == ESP_OK && *bus) return true;

    i2c_master_bus_config_t cfg = {};
    cfg.i2c_port = I2C_NUM_0;
    cfg.sda_io_num = I2C_SDA_PIN;
    cfg.scl_io_num = I2C_SCL_PIN;
    cfg.clk_source = I2C_CLK_SRC_DEFAULT;
    cfg.glitch_ignore_cnt = 7;
    return i2c_new_master_bus(&cfg, bus) == ESP_OK;
}

static bool mcp_scrivi(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t val)
{
    const uint8_t b[2] = { reg, val };
    return i2c_master_transmit(dev, b, 2, 100) == ESP_OK;
}

static bool mcp_leggi(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t *val)
{
    return i2c_master_transmit_receive(dev, &reg, 1, val, 1, 100) == ESP_OK;
}

// Istantanea dei tasti all'accensione: vero se COIN e START risultano premuti
// INSIEME. Non aspetta e non blocca l'avvio: legge e basta.
static bool coin_e_start_premuti(void)
{
    i2c_master_bus_handle_t bus = NULL;
    if (!bus_i2c(&bus)) return false;

    i2c_master_dev_handle_t dev = NULL;
    i2c_device_config_t dcfg = {};
    dcfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    dcfg.scl_speed_hz = 100000;
    for (uint8_t a = MCP_ADDR_MIN; a <= MCP_ADDR_MAX; a++) {
        if (i2c_master_probe(bus, a, 50) != ESP_OK) continue;
        dcfg.device_address = a;
        if (i2c_master_bus_add_device(bus, &dcfg, &dev) == ESP_OK) {
            printf("PANNELLO: plancia pulsanti a 0x%02X\n", a);
            break;
        }
        dev = NULL;
    }
    if (!dev) { printf("PANNELLO: plancia non trovata, COIN+START non disponibile\n"); return false; }

    // porta B in ingresso con i pull-up: a riposo i pin leggono 1, premuto 0
    mcp_scrivi(dev, MCP_REG_IOCON_B1, 0x00);      // se BANK era 1, lo riporta a 0
    mcp_scrivi(dev, MCP_REG_IODIRB, 0xFF);
    mcp_scrivi(dev, MCP_REG_GPPUB, 0xFF);
    vTaskDelay(pdMS_TO_TICKS(10));

    bool premuti = false;
    for (int i = 0; i < LETTURE_TASTI && !premuti; i++) {
        uint8_t b = 0xFF;
        if (mcp_leggi(dev, MCP_REG_GPIOB, &b)) {
            printf("PANNELLO: tasti (GPIOB) = 0x%02X  COIN=%d START=%d\n",
                   b, !(b & MCP_PB2_COIN), !(b & MCP_PB3_START));
            if (!(b & MCP_PB2_COIN) && !(b & MCP_PB3_START)) premuti = true;
        } else {
            printf("PANNELLO: lettura tasti fallita\n");
        }
        if (!premuti) vTaskDelay(pdMS_TO_TICKS(10));
    }
    i2c_master_bus_rm_device(dev);
    return premuti;
}

// ---------------------------------------------------------------- scelta
jd9165_variante_t pannello_variante_attiva(int *reset_gpio)
{
    jd9165_variante_t v;

#if JD9165_FORZA_VARIANTE == 1
    v = JD9165_PANNELLO_VECCHIO;
    printf("PANNELLO: variante forzata a mano in esp_lcd_jd9165.h\n");
#elif JD9165_FORZA_VARIANTE == 2
    v = JD9165_PANNELLO_NUOVO;
    printf("PANNELLO: variante forzata a mano in esp_lcd_jd9165.h\n");
#else
    v = pannello_variante_salvata();
    printf("PANNELLO: in memoria: %s\n", jd9165_nome_variante(v));
    printf("PANNELLO: per cambiare, tieni premuti COIN+START mentre la scheda si accende\n");

    if (coin_e_start_premuti()) {
        v = (v == JD9165_PANNELLO_NUOVO) ? JD9165_PANNELLO_VECCHIO : JD9165_PANNELLO_NUOVO;
        pannello_imposta_variante(v);
        printf("PANNELLO: COIN+START premuti, da ora uso il %s\n", jd9165_nome_variante(v));
    }
#endif

    if (reset_gpio) *reset_gpio = pannello_pin_reset(v);
    return v;
}

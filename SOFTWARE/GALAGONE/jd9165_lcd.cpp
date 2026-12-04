#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_timer.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_panel_io.h"
#include "esp_ldo_regulator.h"
#include "esp_cache.h"
#include "driver/gpio.h"
#include "esp_err.h"
#include "esp_log.h"
#include "Arduino.h"

#include "esp_lcd_jd9165.h"
#include "pannello_cfg.h"
#include "jd9165_lcd.h"

#define LCD_H_RES 1024
#define LCD_V_RES 600

#define MIPI_DPI_PX_FORMAT (LCD_COLOR_PIXEL_FORMAT_RGB565)
#define LCD_BIT_PER_PIXEL (16)

// “VDD_MIPI_DPHY”应供电 2.5V，可从内部 LDO 稳压器或外部 LDO 芯片获取电源
#define EXAMPLE_MIPI_DSI_PHY_PWR_LDO_CHAN 3 // LDO_VO3 连接至 VDD_MIPI_DPHY
#define EXAMPLE_MIPI_DSI_PHY_PWR_LDO_VOLTAGE_MV 2500
#define EXAMPLE_LCD_BK_LIGHT_ON_LEVEL 1
#define EXAMPLE_LCD_BK_LIGHT_OFF_LEVEL !EXAMPLE_LCD_BK_LIGHT_ON_LEVEL
#define EXAMPLE_PIN_NUM_BK_LIGHT GPIO_NUM_23

static const char *TAG = "example";
esp_lcd_panel_handle_t panel_handle = NULL;
esp_lcd_panel_io_handle_t io_handle = NULL;

jd9165_lcd::jd9165_lcd(int8_t lcd_rst)
{
    _lcd_rst = lcd_rst;
}

void jd9165_lcd::example_bsp_enable_dsi_phy_power()
{
    // 打开 MIPI DSI PHY 的电源，使其从“无电”状态进入“关机”状态
    esp_ldo_channel_handle_t ldo_mipi_phy = NULL;
#ifdef EXAMPLE_MIPI_DSI_PHY_PWR_LDO_CHAN
    esp_ldo_channel_config_t ldo_mipi_phy_config = {
        .chan_id = EXAMPLE_MIPI_DSI_PHY_PWR_LDO_CHAN,
        .voltage_mv = EXAMPLE_MIPI_DSI_PHY_PWR_LDO_VOLTAGE_MV,
    };
    ESP_ERROR_CHECK(esp_ldo_acquire_channel(&ldo_mipi_phy_config, &ldo_mipi_phy));
    ESP_LOGI(TAG, "MIPI DSI PHY Powered on");
#endif
}

void jd9165_lcd::example_bsp_init_lcd_backlight()
{
#if EXAMPLE_PIN_NUM_BK_LIGHT >= 0
    gpio_config_t bk_gpio_config = {
        .pin_bit_mask = 1ULL << EXAMPLE_PIN_NUM_BK_LIGHT,
        .mode = GPIO_MODE_OUTPUT
        };
    ESP_ERROR_CHECK(gpio_config(&bk_gpio_config));
#endif
}

void jd9165_lcd::example_bsp_set_lcd_backlight(uint32_t level)
{
#if EXAMPLE_PIN_NUM_BK_LIGHT >= 0
    gpio_set_level(EXAMPLE_PIN_NUM_BK_LIGHT, level);
#endif
}

void jd9165_lcd::begin()
{   
    example_bsp_enable_dsi_phy_power();
    example_bsp_init_lcd_backlight();
    example_bsp_set_lcd_backlight(EXAMPLE_LCD_BK_LIGHT_OFF_LEVEL);

    // 首先创建 MIPI DSI 总线，它还将初始化 DSI PHY
    esp_lcd_dsi_bus_handle_t mipi_dsi_bus;
    esp_lcd_dsi_bus_config_t bus_config = JD9165_PANEL_BUS_DSI_2CH_CONFIG();
    ESP_ERROR_CHECK(esp_lcd_new_dsi_bus(&bus_config, &mipi_dsi_bus));

    ESP_LOGI(TAG, "Install MIPI DSI LCD control panel");
    // 我们使用DBI接口发送LCD命令和参数
    esp_lcd_dbi_io_config_t dbi_config = JD9165_PANEL_IO_DBI_CONFIG();

    ESP_ERROR_CHECK(esp_lcd_new_panel_io_dbi(mipi_dsi_bus, &dbi_config, &io_handle));

    // ⭐ Quale pannello e' montato (vedi pannello_cfg.h): dalla memoria della
    //    scheda escono il pin di reset, la sequenza di init e i timing.
    int rst_auto = _lcd_rst;
    jd9165_variante_t variante = pannello_variante_attiva(&rst_auto);
    if (_lcd_rst >= 0 && _lcd_rst != rst_auto)
        ESP_LOGW(TAG, "reset display: uso il GPIO %d riconosciuto, non il %d richiesto",
                 rst_auto, (int)_lcd_rst);

    esp_lcd_dpi_panel_config_t dpi_vecchio = JD9165_1024_600_PANEL_60HZ_DPI_CONFIG(MIPI_DPI_PX_FORMAT);
    esp_lcd_dpi_panel_config_t dpi_nuovo   = JD9165_1024_600_PANEL_NUOVO_DPI_CONFIG(MIPI_DPI_PX_FORMAT);
    const bool e_vecchio = (variante == JD9165_PANNELLO_VECCHIO);
    esp_lcd_dpi_panel_config_t dpi_config = e_vecchio ? dpi_vecchio : dpi_nuovo;

    jd9165_vendor_config_t vendor_config = {
        .init_cmds      = e_vecchio ? jd9165_init_vecchio   : jd9165_init_nuovo,
        .init_cmds_size = e_vecchio ? jd9165_init_vecchio_n : jd9165_init_nuovo_n,
        .mipi_config = {
            .dsi_bus = mipi_dsi_bus,
            .dpi_config = &dpi_config,
        },
    };
    const esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = rst_auto,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = LCD_BIT_PER_PIXEL,
        .vendor_config = &vendor_config,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_jd9165(io_handle, &panel_config, &panel_handle));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel_handle));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel_handle));

    // ⭐ Framebuffer a NERO PRIMA di accendere il backlight: appena creato
    //    contiene quello che c'era in PSRAM (di solito un azzurro sporco), e
    //    accendendo la luce prima di pulirlo si vedeva un lampo a ogni avvio.
    clear_fb_black();

    // 打开背光
    example_bsp_set_lcd_backlight(EXAMPLE_LCD_BK_LIGHT_ON_LEVEL);
}

void jd9165_lcd::lcd_draw_bitmap(uint16_t x_start, uint16_t y_start, uint16_t x_end, uint16_t y_end, uint16_t *color_data)
{
    esp_lcd_panel_draw_bitmap(panel_handle, x_start, y_start, x_end, y_end, color_data);
}

// ============================================================ sincronismo col pannello
// ⭐⭐ Contro il TEARING: il pannello ha UN SOLO framebuffer e lo scandisce a
// 60 Hz senza sosta, quindi chi ci scrive dentro mentre lui legge lascia una
// riga di strappo. Allineandosi al «refresh done» si scrive quando il pannello
// riparte dall'alto, e il PPA — circa TRE volte piu' veloce della scansione
// (588 righe in ~6 ms contro 600 in 16,7) — non viene piu' raggiunto.
// ⚠️ Il semaforo e' BINARIO e si prende con un timeout: se l'evento non
// arrivasse, il gioco continua a girare (piu' brutto, mai bloccato).
static SemaphoreHandle_t s_vsync_sem = nullptr;

static IRAM_ATTR bool jd_on_refresh_done(esp_lcd_panel_handle_t p,
                                         esp_lcd_dpi_panel_event_data_t *e, void *ud)
{
    (void)p; (void)e; (void)ud;
    BaseType_t sveglia = pdFALSE;
    if (s_vsync_sem) xSemaphoreGiveFromISR(s_vsync_sem, &sveglia);
    return sveglia == pdTRUE;
}

bool jd9165_lcd::vsync_begin()
{
    if (s_vsync_sem) return true;                  // gia' pronto: idempotente
    s_vsync_sem = xSemaphoreCreateBinary();
    if (!s_vsync_sem) return false;
    esp_lcd_dpi_panel_event_callbacks_t cbs = {};
    cbs.on_refresh_done = jd_on_refresh_done;
    if (esp_lcd_dpi_panel_register_event_callbacks(panel_handle, &cbs, nullptr) != ESP_OK) {
        vSemaphoreDelete(s_vsync_sem);
        s_vsync_sem = nullptr;
        return false;
    }
    return true;
}

void jd9165_lcd::vsync_wait(uint32_t timeout_ms)
{
    if (!s_vsync_sem) return;                      // il pannello non lo offre
    xSemaphoreTake(s_vsync_sem, 0);                // scarta un evento gia' vecchio
    xSemaphoreTake(s_vsync_sem, pdMS_TO_TICKS(timeout_ms));
}

void *jd9165_lcd::get_frame_buffer()
{
    void *fb0 = nullptr;
    if (esp_lcd_dpi_panel_get_frame_buffer(panel_handle, 1, &fb0) != ESP_OK) return nullptr;
    return fb0;
}

// Azzera direttamente in memoria TUTTI i framebuffer del pannello DPI (fino a 3),
// con sync della cache: il nero persiste (i bordi non mostrano piu' residui del menu).
void jd9165_lcd::clear_fb_black()
{
    void *fb0 = nullptr, *fb1 = nullptr, *fb2 = nullptr;
    const size_t sz = (size_t)LCD_H_RES * LCD_V_RES * 2;
    // prova 3, poi 2, poi 1 (num_fbs reale sconosciuto)
    if (esp_lcd_dpi_panel_get_frame_buffer(panel_handle, 3, &fb0, &fb1, &fb2) != ESP_OK)
        if (esp_lcd_dpi_panel_get_frame_buffer(panel_handle, 2, &fb0, &fb1) != ESP_OK)
            esp_lcd_dpi_panel_get_frame_buffer(panel_handle, 1, &fb0);
    void *fbs[3] = { fb0, fb1, fb2 };
    for (int i = 0; i < 3; i++) {
        if (!fbs[i]) continue;
        memset(fbs[i], 0, sz);
        esp_cache_msync(fbs[i], sz, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    }
}

// 14/11/2026: vedi jd9165_lcd.h. Se il pannello non c'e' o il comando non passa
// non succede niente di peggio di prima (schermo ciano durante il riavvio).
void jd9165_lcd::spegni_per_riavvio()
{
    if (panel_handle) esp_lcd_panel_disp_on_off(panel_handle, false);
}

void jd9165_lcd::draw16bitbergbbitmap(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t *color_data)
{
    uint16_t x_start = x;
    uint16_t y_start = y;
    uint16_t x_end = w + x;
    uint16_t y_end = h + y;

    esp_lcd_panel_draw_bitmap(panel_handle, x_start, y_start, x_end, y_end, color_data);
}

void jd9165_lcd::fillScreen(uint16_t color)
{
    uint16_t *color_data = (uint16_t *)heap_caps_malloc(480 * 272 * 2, MALLOC_CAP_INTERNAL);
    memset(color_data, color, 480 * 272 * 2);
    draw16bitbergbbitmap(0, 0, 480, 272, color_data);
    free(color_data);
}

void jd9165_lcd::te_on()
{
    uint8_t d = 0x00;
    esp_lcd_panel_io_tx_param(io_handle, 0x35, &d, 1);
}

void jd9165_lcd::te_off()
{
    uint8_t d = 0x00;
    esp_lcd_panel_io_tx_param(io_handle, 0x34, &d, 0);
}

uint16_t jd9165_lcd::width()
{
    return LCD_H_RES;
}

uint16_t jd9165_lcd::height()
{
    return LCD_V_RES;
}

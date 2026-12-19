/*
 * Driver JD9165 per GUITION JC1060P470C — riconoscimento AUTOMATICO del pannello.
 *
 * Esistono due varianti della scheda, esteticamente identiche:
 *
 *   PANNELLO_VECCHIO : reset del display su GPIO 27, sequenza di init e timing
 *                      del demo Guition "classico" (56 MHz).
 *   PANNELLO_NUOVO   : lotti 2026 ("New Panel", V2), reset su GPIO 0, sequenza
 *                      diversa e timing 52 MHz. Con la sequenza sbagliata il
 *                      pannello mostra righe colorate o resta nero.
 *
 * Le due schede NON sono distinguibili via software: quale sia montata e'
 * scritto nella memoria permanente della scheda. Vedi pannello_cfg.h.
 *
 * SPDX-FileCopyrightText: 2024 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdint.h>
#include "sdkconfig.h"
#include "soc/soc_caps.h"

#if SOC_MIPI_DSI_SUPPORTED
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_panel_io.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ varianti */

typedef enum {
    JD9165_PANNELLO_SCONOSCIUTO = 0,
    JD9165_PANNELLO_VECCHIO,            /* reset su GPIO 27, 56 MHz */
    JD9165_PANNELLO_NUOVO,              /* reset su GPIO 0,  52 MHz ("New Panel") */
} jd9165_variante_t;

/* Forzatura manuale: 1 = sempre vecchio, 2 = sempre nuovo. Con 0 (normale)
 * vale quanto memorizzato nella scheda, vedi pannello_cfg.h. */
#ifndef JD9165_FORZA_VARIANTE
#define JD9165_FORZA_VARIANTE 0
#endif

/* Pin di reset usati dalle due varianti. */
#define JD9165_RST_VECCHIO 27
#define JD9165_RST_NUOVO    0

/**
 * @brief LCD panel initialization commands.
 */
typedef struct {
    int cmd;                /*<! The specific LCD command */
    const void *data;       /*<! Buffer that holds the command specific data */
    size_t data_bytes;      /*<! Size of `data` in memory, in bytes */
    unsigned int delay_ms;  /*<! Delay in milliseconds after this command */
} jd9165_lcd_init_cmd_t;

/**
 * @brief LCD panel vendor configuration.
 *
 * @note  This structure needs to be passed to the `vendor_config` field in `esp_lcd_panel_dev_config_t`.
 */
typedef struct {
    const jd9165_lcd_init_cmd_t *init_cmds;         /*!< Sequenza di init; NULL = quella predefinita */
    uint16_t init_cmds_size;                        /*<! Numero di comandi nella sequenza */
    struct {
        esp_lcd_dsi_bus_handle_t dsi_bus;               /*!< MIPI-DSI bus configuration */
        const esp_lcd_dpi_panel_config_t *dpi_config;   /*!< MIPI-DPI panel configuration */
    } mipi_config;
} jd9165_vendor_config_t;

/* Le due sequenze di inizializzazione, con le rispettive lunghezze. */
extern const jd9165_lcd_init_cmd_t jd9165_init_vecchio[];
extern const uint16_t              jd9165_init_vecchio_n;
extern const jd9165_lcd_init_cmd_t jd9165_init_nuovo[];
extern const uint16_t              jd9165_init_nuovo_n;


/** @brief Nome leggibile della variante (per i messaggi di log). */
const char *jd9165_nome_variante(jd9165_variante_t v);

/**
 * @brief Create LCD panel for model JD9165
 */
esp_err_t esp_lcd_new_panel_jd9165(const esp_lcd_panel_io_handle_t io, const esp_lcd_panel_dev_config_t *panel_dev_config,
                                   esp_lcd_panel_handle_t *ret_panel);

/* ------------------------------------------------------------------- bus/IO */

/* Clock di riferimento del PHY MIPI: dipende dalla revisione del chip ESP32-P4.
 * In Arduino IDE la sceglie il menu "Chip Variant":
 *   "Before v3.00"   -> schede V1/V2 (chip rev 1.x): PLL_F20M, come sempre
 *   "v3.00 or newer" -> scheda V3 (chip rev 3.x): quarzo XTAL. Li' PLL_F20M
 *                       non e' ammesso e il firmware si blocca all'avvio. */
#if CONFIG_ESP32P4_SELECTS_REV_LESS_V3
#define GALAGONE_DSI_PHY_CLK MIPI_DSI_PHY_CLK_SRC_DEFAULT
#else
#define GALAGONE_DSI_PHY_CLK MIPI_DSI_PHY_PLLREF_CLK_SRC_DEFAULT
#endif

#define JD9165_PANEL_BUS_DSI_2CH_CONFIG()                \
    {                                                    \
        .bus_id = 0,                                     \
        .num_data_lanes = 2,                             \
        .phy_clk_src = GALAGONE_DSI_PHY_CLK,             \
        .lane_bit_rate_mbps = 750,                       \
    }

#define JD9165_PANEL_IO_DBI_CONFIG()  \
    {                                 \
        .virtual_channel = 0,         \
        .lcd_cmd_bits = 8,            \
        .lcd_param_bits = 8,          \
    }

/* ------------------------------------------------------------------ timing */
/* refresh = dpi_clock_freq_mhz*1e6 / (h_res+hsync_*) / (v_res+vsync_*) */

/* Pannello VECCHIO: timing del demo Guition classico. */
#define JD9165_1024_600_PANEL_60HZ_DPI_CONFIG(px_format) \
    {                                                    \
        .virtual_channel = 0,                            \
        .dpi_clk_src = MIPI_DSI_DPI_CLK_SRC_DEFAULT,     \
        .dpi_clock_freq_mhz = 56,                        \
        .pixel_format = px_format,                       \
        .num_fbs = 1,                                    \
        .video_timing = {                                \
            .h_size = 1024,                              \
            .v_size = 600,                               \
            .hsync_pulse_width = 40,                     \
            .hsync_back_porch = 160,                     \
            .hsync_front_porch = 160,                    \
            .vsync_pulse_width = 10,                     \
            .vsync_back_porch = 23,                      \
            .vsync_front_porch = 12,                     \
        },                                               \
        .flags = { .use_dma2d = true },                  \
    }

/* Pannello NUOVO ("New Panel", V2): timing del driver Guition dedicato. */
#define JD9165_1024_600_PANEL_NUOVO_DPI_CONFIG(px_format) \
    {                                                     \
        .virtual_channel = 0,                             \
        .dpi_clk_src = MIPI_DSI_DPI_CLK_SRC_DEFAULT,      \
        .dpi_clock_freq_mhz = 52,                         \
        .pixel_format = px_format,                        \
        .num_fbs = 1,                                     \
        .video_timing = {                                 \
            .h_size = 1024,                               \
            .v_size = 600,                                \
            .hsync_pulse_width = 24,                      \
            .hsync_back_porch = 136,                      \
            .hsync_front_porch = 160,                     \
            .vsync_pulse_width = 2,                       \
            .vsync_back_porch = 21,                       \
            .vsync_front_porch = 12,                      \
        },                                                \
        .flags = { .use_dma2d = true },                   \
    }

#ifdef __cplusplus
}
#endif

#endif

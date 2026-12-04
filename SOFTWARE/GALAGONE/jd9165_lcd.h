#ifndef _JD9165_LCD_H
#define _JD9165_LCD_H
#include <stdio.h>

class jd9165_lcd
{
public:
    jd9165_lcd(int8_t lcd_rst);

    void begin();
    void example_bsp_enable_dsi_phy_power();
    void example_bsp_init_lcd_backlight();
    void example_bsp_set_lcd_backlight(uint32_t level);
    void lcd_draw_bitmap(uint16_t x_start, uint16_t y_start,
                         uint16_t x_end, uint16_t y_end, uint16_t *color_data);
    void clear_fb_black();   // azzera direttamente il/ i framebuffer del pannello
    // DISPLAY OFF (0x28) al pannello, da chiamare SUBITO PRIMA di esp_restart():
    // durante il riavvio il P4 smette di mandare il video e il pannello, ancora
    // acceso, mostrava lo schermo CIANO. Spento resta nero; `begin()` al riavvio
    // lo resetta col suo pin e lo riaccende con la tabella di init (0x11, 0x29).
    void spegni_per_riavvio();
    // Puntatore al framebuffer del pannello (num_fbs=1, vedi esp_lcd_jd9165.h).
    // Serve a chi vuole scriverci DENTRO direttamente — es. il PPA che scala il
    // gioco al suo posto — risparmiando una copia da 458KB per frame.
    // nullptr se non disponibile.
    void *get_frame_buffer();
    // ⭐⭐ SINCRONISMO COL PANNELLO (aggiunto il 2026-09-20 per il TEARING).
    // Il pannello ha **UN SOLO framebuffer** e lo scandisce a 60 Hz senza sosta:
    // chi ci scrive dentro mentre lui legge (il PPA che mette il gioco al suo
    // posto) lascia una riga di strappo. Se il gioco non gira ESATTAMENTE a
    // 60 Hz — il Neo Geo sta a 59,1856 — quella riga **scorre** lentamente, e
    // con lo sfondo in movimento si vede come un lampeggio.
    // `vsync_begin()` registra l'evento «ho finito di riversare il quadro»
    // (`on_refresh_done` del driver DPI) e `vsync_wait()` ci si allinea: si
    // scrive subito DOPO, quando il pannello riparte dall'alto. Il PPA e' circa
    // tre volte piu' veloce della scansione, quindi da li' in poi non viene mai
    // raggiunto.
    // ⚠️ Tutte e due tornano senza far niente se il pannello non offre
    // l'evento: chi le usa non deve controllare nulla.
    bool vsync_begin();          // una volta, prima del ciclo di gioco
    void vsync_wait(uint32_t timeout_ms = 25);
    void draw16bitbergbbitmap(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t *color_data);
    void fillScreen(uint16_t color);
    void te_on();
    void te_off();
    uint16_t width();
    uint16_t height();

private:
    int8_t _lcd_rst;
};
#endif

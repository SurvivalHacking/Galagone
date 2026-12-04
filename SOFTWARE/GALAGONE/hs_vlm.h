#pragma once
// ============================================================================
// hs_vlm.h — Sanyo VLM5030 (sintetizzatore vocale LPC) portato da MAME.
//
// Porting FEDELE di src/devices/sound/vlm5030.cpp (+ tabelle LPC vlm5030_coeff
// da tms5110r.hxx), autore originale Tatsuyuki Satoh, license BSD-3-Clause.
// Rimosse TUTTE le dipendenze dal device-framework MAME (niente emu.h): solo
// <stdint.h>/<string.h> e le tabelle costanti (in flash). La classe MAME e'
// espansa in funzioni C con prefisso hsvlm_ e stato statico (unica istanza).
//
// Usato in Hyper Sports (Konami 1984) per la VOCE delle gare ("New record"...).
// La VLM genera al suo rate nativo (clock/440 = 3.579545MHz/440 ~= 8135 Hz);
// hsvlm_render_add ricampiona a out_rate (32000) e SOMMA nel mix mono.
// ============================================================================
#include <stdint.h>

// rom      = SPEECH ROM (vlm.bin, 8192 byte)   rom_len = 8192
// out_rate = rate del mix audio del gioco (32000)
void hsvlm_init(const uint8_t *rom, int rom_len, int out_rate);

// $A000: latch del byte di controllo (numero/indirizzo frase o mode-param).
void hsvlm_data_w(uint8_t v);

// pin ST (start): fronte come da MAME (salita = setup+BSY, discesa = start).
void hsvlm_st(int state);

// pin RST (reset): discesa = latch mode-param, salita = reset (se BSY).
void hsvlm_rst(int state);

// pin BSY: 1 mentre la VLM sta "parlando" (il ROM sonoro lo polla).
int  hsvlm_busy(void);

// SOMMA n campioni mono a out_rate dentro dst (ricampionamento incluso).
void hsvlm_render_add(int32_t *dst, int n);

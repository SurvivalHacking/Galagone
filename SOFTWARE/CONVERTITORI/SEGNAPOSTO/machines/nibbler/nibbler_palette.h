// SEGNAPOSTO: rigeneralo con prepara (manca la zip di questo gioco)
// Nibbler palette: 2x32B PROM + RGB565 precalcolati (NATIVI, come li vuole il pannello DSI)
// ic7 (foreground) 0..31, ic6 (background) 32..63
// Scala a resistori da MAME snk6502_v.cpp: R,G = 0x21/0x47/0x97, B = 0x52/0xAD

const unsigned char nibbler_palette_raw[64] PROGMEM = {0};

const unsigned short nibbler_palette[64] PROGMEM = {0};

// ============================================================================
// goindol.h — GOINDOL (SunA Electronics 1987, set «goindol» World) per il
//             sottomenu «GIOCHI SPINNER».
//
// ⭐ Schermo VERTICALE (MAME: **ROT90**) — il verso OPPOSTO a GIGAS, che e'
// ROT270. Da questa tabella non si vede (il pannello fa lo stesso mezzo giro),
// si vede in `goindol.cpp`: PPA **180** contro lo **0** di Gigas.
//
// ⭐ TUTTI I DATI SULLA microSD, in **/sdcard/goindol/** (321 KB):
// `fixed.bin`, `bank.bin`, `audio.bin`, `fg.bin`, `bg.bin`, `proms.bin`,
// prodotti da `romconv_goindol.py` da `ROMS/goindol.zip`.
//
// ⭐ DUE Z80 (principale + sonoro) e uno **YM2203 VERO** (fm.c + la sezione SSG
// scritta a mano), cioe' lo stesso blocco audio di 1943 e BLACK TIGER.
//
// ⭐ La MANOPOLA e' un dial a 8 bit free-running su $C820, come Gigas; qui pero'
// c'e' ANCHE il joystick, che il gioco legge da $C830.
// ============================================================================
#ifndef GOINDOL_H
#define GOINDOL_H

void goindol_start(void);

#endif // GOINDOL_H

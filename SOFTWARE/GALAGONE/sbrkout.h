// ============================================================================
// sbrkout.h — SUPER BREAKOUT (Atari 1978, set MAME «sbrkout» rev 04) per il
//             sottomenu «GIOCHI SPINNER».
//
// ⭐ PORTATO DA SPINNERINO PLUS, dove gira sul device (`machines/sbrkout/`,
// «adesso funziona» il 06/06): bus del 6502, IRQ di livello tenuto fino
// all'ack, NMI del paddle latchato, alias zero-page/VRAM, overlay colorato.
// Le sole differenze sono d'AMBIENTE e stanno scritte in testa a sbrkout.cpp.
//
// ⭐ Gioco VERTICALE (MAME: **ROT270**, come GIGAS): `verticale = true` in
// spinner_menu.cpp e PPA a 0; quadro nativo 256x224 dalla riga 0
// (`set_raw(12.096MHz/2, 384, 0, 256, 262, 0, 224)`), scale 49/16 e 42/16.
//
// ⭐ ROM in FLASH (`machines/sbrkout/`, da `romconv_sbrkout.py`); dalla SD
// arriva solo il logo del menu, `/sdcard/arcade/sbrkout.scr`
// (make_arcade_logos.py, da `LOGHI/super-breakout.jpg`).
//
// ⭐ LA MANOPOLA e' un paddle ASSOLUTO 0..255 (il pot): EC11 e gamepad
// (sinistra/destra) si sommano in `sb_manopola()`.
//
// `sbrkout_start()` crea il task e ritorna, come tutti.
// ============================================================================
#ifndef SBRKOUT_H
#define SBRKOUT_H

void sbrkout_start(void);

#endif // SBRKOUT_H

#pragma once
// ============================================================================
// POPEYE (Nintendo, 1982 — scheda TPP2 "revision D") per CABINATONE.
//
// Emulazione trascritta dal porting che GIRA su SPINNERINO PLUS
// (`machines/popeye/popeye.cpp`): Z80 a 4 MHz, AY-3-8910, sfondo a bitmap,
// sprite con line-buffer, caratteri 8x8 raddoppiati.
//
// ⭐ ORIZZONTALE. MAME dichiara **ROT0** per popeye e per tutti e otto i suoi
//    cloni, e la sua `set_visarea` da' un quadro **512x448** (piu' largo che
//    alto). Nel menu la voce ha quindi `verticale = false`: il pannello NON si
//    gira. Non e' una svista rispetto alla richiesta — vedi il commento in
//    testa a popeye.cpp.
//
// ROM: **dalla SD**, in `/sdcard/popeye/` (le produce `romconv_popeye.py`).
//
// START tenuto 3 s = torna alla lista GIOCHI ARCADE.
// ============================================================================
void popeye_start(void);

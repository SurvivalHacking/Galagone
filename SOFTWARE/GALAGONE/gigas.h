// ============================================================================
// gigas.h — GIGAS (Sega / Nihon System 1986, set bootleg «gigasb») per il
//           sottomenu «GIOCHI SPINNER».
//
// ⭐ Gioco a schermo VERTICALE (MAME: **ROT270**), quindi il pannello va
// GIRATO: ci pensa spinner_menu.cpp con `verticale = true`, come per i due
// ARKANOID.
//
// ⭐ TUTTI I DATI STANNO SULLA microSD, in **/sdcard/gigas/** (193,5 KB):
// `code.bin`, `tiles.bin`, `sprites.bin`, `proms.bin`, prodotti da
// `romconv_gigas.py` da `ROMS/gigasb.zip`. In flash non c'e' un byte di ROM.
// Dalla SD arriva anche il logo del menu (`/sdcard/arcade/gigas.scr`), che
// legge spinner_menu.cpp — non questo modulo.
//
// ⭐ LA MANOPOLA e' l'ingresso principale: il gioco legge un **dial a 8 bit
// free-running** (non un paddle assoluto come Arkanoid). Le due sorgenti si
// sommano nella stessa funzione, `gig_dial_aggiorna()`: l'ENCODER EC11 (su
// PB0/PB1 dell'MCP23017) e il gamepad (sinistra/destra).
//
// ⭐⭐ QUESTO MODULO FA GIRARE **DUE GIOCHI**: GIGAS e GIGAS MARK II (set
// `gigasm2b`). Non c'e' nessun `gigas2.cpp`, e non e' pigrizia: in MAME i due
// set condividono la STESSA `machine_config` e lo stesso `init`, e le sei PROM
// della tavolozza sono perfino gli stessi file. L'unica differenza e' la
// cartella sulla microSD — `/sdcard/gigas/` o `/sdcard/gigas2/`.
// ⛔ Due copie dello stesso motore divergerebbero alla prima correzione: e' la
// trappola gia' pagata coi `.cpp` doppi ([[feedback_full33_compiled_file_check]]).
//
// `gigas_start()` / `gigas2_start()` creano il task e ritornano, come tutti.
// ============================================================================
#ifndef GIGAS_H
#define GIGAS_H

void gigas_start(void);
void gigas2_start(void);

#endif // GIGAS_H

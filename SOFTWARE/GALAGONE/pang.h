// ============================================================================
// pang.h — PANG / Buster Bros (Mitchell 1989, set «pang» World) per il
//          sottomenu «GIOCHI SPINNER».
//
// ⭐⭐ E' l'UNICO ORIZZONTALE dei cinque giochi a manopola: MAME lo dichiara
// **ROT0**, quindi il pannello motorizzato **non si gira** e la voce di menu ha
// `verticale = false`. Tutti gli altri (i due Arkanoid, i due Gigas, Goindol,
// Bomb Bee) sono verticali.
//
// ⭐ Il quadro nativo e' **384x240** e sul pannello viene **720x540**, cioe' un
// 4:3 ESATTO: e' l'unico dei cinque in cui le due scale vengono precise al
// sedicesimo senza compromessi.
//
// ⭐ TUTTI I DATI SULLA microSD, in **/sdcard/pang/** — **1,19 MB**, il piu'
// grosso dei cinque. Sette file, prodotti da `romconv_pang.py`.
//
// ⛔⛔ Il programma e' cifrato **KABUKI**: opcode e dati si leggono in modo
// diverso dalla stessa ROM. La decifratura si fa **sul PC, una volta sola** — da
// qui arrivano gia' separati (`op_*.bin` e `data_*.bin`) e il firmware non
// decifra niente.
//
// ⭐ Audio: **OKI6295** (campioni ADPCM) + **YM2413/OPLL** (musica). Il core
// dell'OPLL e' `machines/pang/ym2413.h`, portato per l'occasione: sul
// CABINATONE non c'era.
// ============================================================================
#ifndef PANG_H
#define PANG_H

void pang_start(void);

#endif // PANG_H

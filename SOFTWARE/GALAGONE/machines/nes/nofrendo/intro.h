/* ============================================================================
** intro.h — SOSTITUZIONE della ROM dimostrativa incorporata di nofrendo.
**
** ⭐ L'originale (intro.c, 64 KB) contiene una piccola ROM NES di cortesia che
**    parte quando non si passa nessun file. Nel CABINATONE la ROM arriva SEMPRE
**    dalla SD e il nome lo sceglie il menu, quindi quel ramo non viene mai
**    eseguito: qui resta solo la firma, con un corpo che dichiara «non ce l'ho».
**
** ⚠️ Le due funzioni NON possono sparire: `nes/nes_rom.c` le chiama nel ramo
**    `fp == NULL` (file non trovato). Con questo stub quel caso diventa un
**    errore pulito — «ROM non trovata» — invece di far partire una demo che
**    sul mobile non vuole nessuno.
** ==========================================================================*/

#ifndef _INTRO_H_
#define _INTRO_H_

#include "nes/nes_rom.h"

#ifdef __cplusplus
extern "C" {
#endif

extern void intro_get_header(rominfo_t *rominfo);
extern int  intro_get_rom(rominfo_t *rominfo);

#ifdef __cplusplus
}
#endif

#endif /* !_INTRO_H_ */

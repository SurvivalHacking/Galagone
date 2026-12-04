/* ============================================================================
** nes_region.h — NTSC / PAL scelto a TEMPO DI ESECUZIONE.
**
** ⛔ PERCHE' ESISTE QUESTO FILE
** Nofrendo *dichiara* il PAL (`nes.h:41`, `#ifdef PAL` -> NES_REFRESH_RATE 50)
** ma **non lo implementa**: il ciclo di quadro ha il numero di righe scritto a
** mano (`nes.c:305`, `while (262 != nes.scanline)`), il divisore del clock e'
** una `#define` fissa a 12, e la riga di pre-render della PPU e' inchiodata a
** 261 (`nes_ppu.c:1085`). Con il solo `#ifdef PAL` un gioco europeo girerebbe
** con **312 righe di logica dentro un quadro da 262**: sbagliato due volte.
**
** In piu' quel `#ifdef` e' di COMPILAZIONE, quindi non potrebbe convivere con
** un binario che ha sia giochi PAL sia giochi NTSC — ed e' esattamente il
** nostro caso: Super Mario Bros. 3 e' giapponese (NTSC), gli altri tre sono
** europei (PAL).
**
** ⭐ I NUMERI, e da dove vengono (NESdev Wiki, "Cycle reference chart" e
**    "PPU frame timing"): NON sono stimati.
**
**                      NTSC                        PAL
**   master clock       21,477272 MHz (236250000/11) 26,601712 MHz (26601712.5)
**   divisore CPU       /12                          /16
**   CPU                1.789.773 Hz                 1.662.607 Hz
**   divisore PPU       /4                           /5
**   punti per riga     341                          341
**   -> master per riga 341*4 = 1364                 341*5 = 1705
**   -> cicli CPU/riga  1364/12 = 113,667            1705/16 = 106,5625
**   righe per quadro   262                          312
**   riga di pre-render 261                          311
**   inizio del vblank  riga 241                     riga 241 (uguale)
**   quadri al secondo  60                           50
**
** ⚠️ L'inizio del vblank resta 241 in tutti e due i casi: a cambiare e' la
**    DURATA del vblank (20 righe contro 70), che viene da sola dal numero
**    totale di righe. Non e' una svista.
**
** ⚠️ La regione va scelta PRIMA di `nes_create()`, perche' li' dentro
**    `apu_create()` costruisce le tabelle dell'APU sul clock e sul refresh.
** ==========================================================================*/

#ifndef _NES_REGION_H_
#define _NES_REGION_H_

#ifdef __cplusplus
extern "C" {
#endif

typedef struct nes_region_s
{
   int    pal;                  /* 0 = NTSC, 1 = PAL */
   int    total_scanlines;      /* 262 / 312 — limite del ciclo di quadro */
   int    prerender_scanline;   /* 261 / 311 — riga che abbassa il flag vblank */
   int    refresh_rate;         /* 60 / 50   — quadri al secondo */
   float  scanline_cycles;      /* cicli CPU per riga */
   double cpu_clock;            /* Hz: alimenta le tabelle dell'APU */
   int    fiq_period;           /* cicli CPU fra due frame IRQ */
   const char *nome;            /* "NTSC" / "PAL", per i log e l'overlay */
} nes_region_t;

extern nes_region_t nes_region;

/* pal = 0 -> NTSC, pal != 0 -> PAL. Da chiamare PRIMA di nes_create(). */
extern void nes_region_set(int pal);

#ifdef __cplusplus
}
#endif

#endif /* _NES_REGION_H_ */

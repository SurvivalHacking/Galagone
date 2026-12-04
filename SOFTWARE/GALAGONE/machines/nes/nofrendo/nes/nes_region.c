/* ============================================================================
** nes_region.c — vedi nes_region.h per i numeri e da dove vengono.
** ==========================================================================*/

#include "nes_region.h"

/* Si parte NTSC: e' il comportamento che nofrendo aveva prima di questa
** aggiunta, quindi chi non chiama nes_region_set() non cambia di una virgola
** ([[feedback_porta_non_riprogettare]]). */
nes_region_t nes_region = {
   0,                      /* pal                */
   262,                    /* total_scanlines    */
   261,                    /* prerender_scanline */
   60,                     /* refresh_rate       */
   1364.0f / 12.0f,        /* scanline_cycles = 113,6667 */
   (236250000.0 / 11.0) / 12.0,  /* cpu_clock = 1.789.772,7 Hz */
   (int)((236250000.0 / 11.0) / 12.0 / 60.0),  /* fiq_period */
   "NTSC"
};

void nes_region_set(int pal)
{
   if (pal)
   {
      nes_region.pal                = 1;
      nes_region.total_scanlines    = 312;
      nes_region.prerender_scanline = 311;
      nes_region.refresh_rate       = 50;
      nes_region.scanline_cycles    = 1705.0f / 16.0f;      /* 106,5625 */
      nes_region.cpu_clock          = 26601712.5 / 16.0;    /* 1.662.607,0 Hz */
      nes_region.fiq_period         = (int)(26601712.5 / 16.0 / 50.0);
      nes_region.nome               = "PAL";
   }
   else
   {
      nes_region.pal                = 0;
      nes_region.total_scanlines    = 262;
      nes_region.prerender_scanline = 261;
      nes_region.refresh_rate       = 60;
      nes_region.scanline_cycles    = 1364.0f / 12.0f;      /* 113,6667 */
      nes_region.cpu_clock          = (236250000.0 / 11.0) / 12.0;
      nes_region.fiq_period         = (int)((236250000.0 / 11.0) / 12.0 / 60.0);
      nes_region.nome               = "NTSC";
   }
}

/* ============================================================================
** intro_stub.c — corpo vuoto della ROM dimostrativa. Vedi intro.h.
** ==========================================================================*/

#include <string.h>

#include "noftypes.h"
#include "intro.h"
#include "gui.h"
#include "nes/nes_rom.h"

/* Chiamata solo quando il file della ROM non si e' aperto. Si lascia
** l'intestazione azzerata: cosi' `mmc_peek(0)` passa, ma subito dopo
** intro_get_rom() fallisce e nes_insertcart() esce con l'errore giusto. */
void intro_get_header(rominfo_t *rominfo)
{
   if (NULL == rominfo)
      return;
   rominfo->mapper_number = 0;
   rominfo->rom_banks     = 0;
   rominfo->vrom_banks    = 0;
   strncpy(rominfo->filename, "(nessuna ROM)", sizeof(rominfo->filename) - 1);
}

int intro_get_rom(rominfo_t *rominfo)
{
   UNUSED(rominfo);
   gui_sendmsg(GUI_RED, "ROM non trovata: questa build non ha la demo interna");
   return -1;
}

/* ============================================================================
** gui_stub.c — corpi VUOTI della GUI di nofrendo. Vedi gui.h per il perche'.
**
** L'unica che fa ancora qualcosa e' gui_sendmsg: inoltra al log. I messaggi
** che passano di li' sono quelli che servono davvero — «NES <set> powered on»,
** «Mapper N not yet implemented», «ROM non trovata» — e senza di essi una ROM
** che non parte non direbbe perche'.
** ==========================================================================*/

#include <stdarg.h>
#include <stdio.h>

#include "noftypes.h"
#include "gui.h"
#include "log.h"

/* Trascritta VERBATIM da gui.c dell'originale: `nes_ppu.c:543` la copia nelle
** voci 192..205 della tavolozza della PPU, quindi e' un dato del formato
** dell'immagine, non un ornamento della GUI che abbiamo tolto. */
const rgb_t gui_pal[GUI_TOTALCOLORS] =
{
   {0x00, 0x00, 0x00}, /* nero          */
   {0x3F, 0x3F, 0x3F}, /* grigio scuro  */
   {0x7F, 0x7F, 0x7F}, /* grigio        */
   {0xBF, 0xBF, 0xBF}, /* grigio chiaro */
   {0xFF, 0xFF, 0xFF}, /* bianco        */
   {0xFF, 0x00, 0x00}, /* rosso         */
   {0x00, 0xFF, 0x00}, /* verde         */
   {0x00, 0x00, 0xFF}, /* blu           */
   {0xFF, 0xFF, 0x00}, /* giallo        */
   {0xFF, 0xAF, 0x00}, /* arancio       */
   {0xFF, 0x00, 0xFF}, /* viola         */
   {0x3F, 0x7F, 0x7F}, /* verdazzurro   */
   {0x00, 0x2A, 0x00}, /* verde scuro   */
   {0x00, 0x00, 0x3F}  /* blu scuro     */
};

void gui_tick(int ticks)           { UNUSED(ticks); }
void gui_setrefresh(int frequency) { UNUSED(frequency); }

void gui_sendmsg(int color, char *format, ...)
{
   char buf[MAX_MSG_LENGTH];
   va_list ap;
   UNUSED(color);

   va_start(ap, format);
   vsnprintf(buf, sizeof(buf), format, ap);
   va_end(ap);

   nofrendo_log_printf("%s\n", buf);
}

int  gui_init(void)     { return 0; }
void gui_shutdown(void) { }

void gui_frame(bool draw) { UNUSED(draw); }

void gui_togglefps(void)     { }
void gui_togglegui(void)     { }
void gui_togglewave(void)    { }
void gui_togglepattern(void) { }
void gui_toggleoam(void)     { }

void gui_decpatterncol(void) { }
void gui_incpatterncol(void) { }

void gui_savesnap(void)              { }
void gui_togglesprites(void)         { }
void gui_togglefs(void)              { }
void gui_displayinfo()               { }
void gui_toggle_chan(int chan)       { UNUSED(chan); }
void gui_setfilter(int filter_type)  { UNUSED(filter_type); }

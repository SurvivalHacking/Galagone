/* ============================================================================
** gui.h — CABINATONE: intestazione della GUI di nofrendo, **trascritta
** verbatim dall'originale**. A cambiare non e' questa, e' il .c: al posto di
** gui.c (20K) + gui_elem.c (12K) + intro.c (64K) + pcx.c c'e' `gui_stub.c`,
** con i corpi vuoti.
**
** ⭐ PERCHE' L'INTESTAZIONE RESTA IDENTICA
** 1. `nes_ppu.c:543` copia `gui_pal[]` nelle voci 192..205 della tavolozza
**    della PPU: GUI_FIRSTENTRY e il numero di colori sono parte del FORMATO
**    dell'immagine, non decorazione.
** 2. `event.c` e `nes.c` legano contro queste firme esatte. Riscriverle "a
**    senso" (una `gui_init` void invece che int, un `const char*` al posto di
**    `char*`) rompe la compilazione o, peggio, lega male
**    ([[feedback_porta_non_riprogettare]]: si trascrive, non si riprogetta).
**
** Su un mobile arcade il menu di nofrendo non serve — ce l'ha gia' il
** CABINATONE — e costerebbe ~84 KB di flash piu' un font.
** ==========================================================================*/

#ifndef _GUI_H_
#define _GUI_H_

/* GUI colors - the last 64 of a 256-color palette */

#define GUI_FIRSTENTRY 192

enum
{
   GUI_BLACK = GUI_FIRSTENTRY,
   GUI_DKGRAY,
   GUI_GRAY,
   GUI_LTGRAY,
   GUI_WHITE,
   GUI_RED,
   GUI_GREEN,
   GUI_BLUE,
   GUI_YELLOW,
   GUI_ORANGE,
   GUI_PURPLE,
   GUI_TEAL,
   GUI_DKGREEN,
   GUI_DKBLUE,
   GUI_LASTENTRY
};

#define GUI_TOTALCOLORS (GUI_LASTENTRY - GUI_FIRSTENTRY)

/* TODO: bleh */
#include "bitmap.h"
extern const rgb_t gui_pal[GUI_TOTALCOLORS];   /* CABINATONE: const = flash */

#define MAX_MSG_LENGTH 256

typedef struct message_s
{
   int ttl;
   char text[MAX_MSG_LENGTH];
   uint8 color;
} message_t;

extern void gui_tick(int ticks);
extern void gui_setrefresh(int frequency);

extern void gui_sendmsg(int color, char *format, ...);

extern int gui_init(void);
extern void gui_shutdown(void);

extern void gui_frame(bool draw);

extern void gui_togglefps(void);
extern void gui_togglegui(void);
extern void gui_togglewave(void);
extern void gui_togglepattern(void);
extern void gui_toggleoam(void);

extern void gui_decpatterncol(void);
extern void gui_incpatterncol(void);

extern void gui_savesnap(void);
extern void gui_togglesprites(void);
extern void gui_togglefs(void);
extern void gui_displayinfo();
extern void gui_toggle_chan(int chan);
extern void gui_setfilter(int filter_type);

#endif /* _GUI_H_ */

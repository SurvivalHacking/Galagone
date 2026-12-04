/*
** Nofrendo (c) 1998-2000 Matthew Conte (matt@conte.com)
**
**
** This program is free software; you can redistribute it and/or
** modify it under the terms of version 2 of the GNU Library General 
** Public License as published by the Free Software Foundation.
**
** This program is distributed in the hope that it will be useful, 
** but WITHOUT ANY WARRANTY; without even the implied warranty of
** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU 
** Library General Public License for more details.  To obtain a 
** copy of the GNU Library General Public License, write to the Free 
** Software Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
**
** Any permitted reproduction of these routines, in whole or in part,
** must bear this legend.
**
**
** memguard.h
**
** memory allocation wrapper routines
** $Id: memguard.h,v 1.1.1.1 2001/04/27 07:03:54 neil Exp $
*/

#ifndef _MEMGUARD_H_
#define _MEMGUARD_H_

#include <stdbool.h>

#include "noftypes.h"

#ifdef NOFRENDO_DEBUG

#define NOFRENDO_MALLOC(s) _my_malloc((s), __FILE__, __LINE__)
#define NOFRENDO_FREE(d) _my_free((void **)&(d), __FILE__, __LINE__)
#define NOFRENDO_STRDUP(s) _my_strdup((s), __FILE__, __LINE__)

extern void *_my_malloc(int size, char *file, int line);
extern void _my_free(void **data, char *file, int line);
extern char *_my_strdup(const char *string, char *file, int line);

#else /* !NOFRENDO_DEBUG */

/* Non-debugging versions of calls */
#define NOFRENDO_MALLOC(s) _my_malloc((s))
#define NOFRENDO_FREE(d) _my_free((void **)&(d))
#define NOFRENDO_STRDUP(s) _my_strdup((s))

extern void *_my_malloc(int size);
extern void _my_free(void **data);
extern char *_my_strdup(const char *string);

#endif /* !NOFRENDO_DEBUG */

extern void mem_cleanup(void);
extern void mem_checkblocks(void);
extern void mem_checkleaks(void);

extern bool mem_debug;

/* ============================================================================
** ⭐⭐ CABINATONE — nofrendo e' codice C del 1998 e assegna il `void*` di
** malloc direttamente a puntatori tipizzati, decine di volte. In C e' legale;
** in C++ e' un ERRORE, non un avviso.
**
** Qui i `.c` del motore vengono per forza compilati come **C++**, perche'
** l'IDE Arduino compila solo i `.cpp` di radice e quindi i sorgenti sono
** inclusi da `nofrendo_all.cpp` — la stessa regola con cui girano gia'
** `cpus/mcs51/mcs51.c` e `cpus/m6502/fake6502.c` in questo progetto.
**
** ⛔ La cura NON e' mettere un cast su ogni malloc: sarebbero centinaia di
** modifiche sparse in 60 file, ognuna un'occasione di sbagliare, e il codice
** divergerebbe dall'originale ([[feedback_porta_non_riprogettare]]).
** La cura e' UN involucro che si converte da solo nel puntatore richiesto —
** cioe' esattamente quello che faceva il `void*` del C. Il codice del motore
** resta identico byte per byte.
**
** ⚠️ Attivo SOLO sotto C++: il banco di prova offline compila gli stessi file
** come C, e li' questa parte non esiste nemmeno.
** ==========================================================================*/
#ifdef __cplusplus
/* ⚠️ `extern "C++"`: questo header viene incluso anche da dentro un blocco
** `extern "C" { ... }` (lo fa `nes.cpp`, perche' le unita' del motore sono
** compilate come C e i loro simboli hanno linkage C). Un template con linkage
** C non e' ammesso e il compilatore lo rifiuta: qui si rimette esplicitamente
** il linkage C++ per le sole righe che lo richiedono. */
extern "C++" {
struct nof_ptr_t {
   void *p;
   template <class T> operator T *() const { return (T *)p; }
   operator bool() const { return p != 0; }
};
static inline nof_ptr_t nof_wrap(void *p) { nof_ptr_t w; w.p = p; return w; }
}
#undef NOFRENDO_MALLOC
#undef NOFRENDO_STRDUP
#ifdef NOFRENDO_DEBUG
#define NOFRENDO_MALLOC(s) nof_wrap(_my_malloc((s), __FILE__, __LINE__))
#define NOFRENDO_STRDUP(s) _my_strdup((s), __FILE__, __LINE__)
#else
#define NOFRENDO_MALLOC(s) nof_wrap(_my_malloc((s)))
#define NOFRENDO_STRDUP(s) _my_strdup((s))
#endif
#endif /* __cplusplus */

#endif /* _MEMGUARD_H_ */

/*
** $Log: memguard.h,v $
** Revision 1.1.1.1  2001/04/27 07:03:54  neil
** initial
**
** Revision 1.11  2000/10/28 03:55:46  neil
** strdup redefined, previous definition here
**
** Revision 1.10  2000/10/25 13:41:29  matt
** added strdup
**
** Revision 1.9  2000/10/10 13:58:13  matt
** stroustrup squeezing his way in the door
**
** Revision 1.8  2000/07/31 04:28:46  matt
** one million cleanups
**
** Revision 1.7  2000/07/17 01:52:27  matt
** made sure last line of all source files is a newline
**
** Revision 1.6  2000/07/06 17:20:52  matt
** block manager space itself wasn't being freed - d'oh!
**
** Revision 1.5  2000/06/26 04:54:48  matt
** simplified and made more robust
**
** Revision 1.4  2000/06/09 15:12:25  matt
** initial revision
**
*/

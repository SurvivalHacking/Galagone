/* ============================================================================
** nofrendo_core.c — nucleo del motore NES (unita' 1 di 4).
**
** ⭐ PERCHE' DEI `.c` DI RADICE E NON UN `.cpp`
** L'IDE Arduino compila solo i file che stanno nella RADICE dello sketch; i
** sorgenti nelle sottocartelle vanno inclusi da li'. In questo progetto lo si
** fa gia' (`goldnaxe.cpp` con `cpus/mcs51/mcs51.c`, `nibbler.cpp` con
** `fake6502.c`). Qui pero' i file sono ~60 e la scelta del LINGUAGGIO conta:
**
**   - inclusi da un `.cpp` verrebbero compilati come **C++**, e nofrendo e'
**     codice C del 1998: assegna il `void*` di malloc a puntatori tipizzati,
**     usa `register`, e inizializza campi `uint32` con `-1`. Sono centinaia di
**     errori, tutti di linguaggio e nessuno di logica;
**   - inclusi da un `.c` si compilano come **C**, che e' la lingua in cui sono
**     scritti, e non serve toccare una riga ([[feedback_porta_non_riprogettare]]).
**
** ⛔ PERCHE' QUATTRO UNITA' E NON UNA
** Nofrendo e' fatto di file pensati per essere compilati SEPARATAMENTE, e piu'
** di uno usa gli stessi nomi per le proprie variabili `static`. Messi in
** un'unica unita' collidono:
**     `mem_trash`   -> nes/nes.c  e  nes/nes_ppu.c
**     `vbl_length`  -> sndhrdw/nes_apu.c  e  sndhrdw/mmc5_snd.c
** e ogni mapper ha i suoi `latch`, `regs`, `irq_counter`.
** La divisione qui sotto tiene separate le coppie che sbattono. **Non e' una
** scelta di gusto: e' l'unico motivo per cui i file stanno divisi cosi'.**
** Spostando un `#include` da un'unita' all'altra si rischia di far ricomparire
** una collisione — il compilatore lo dice subito, ma va saputo.
** ==========================================================================*/

#include "machines/nes/nofrendo/bitmap.c"
#include "machines/nes/nofrendo/config.c"
#include "machines/nes/nofrendo/event.c"
#include "machines/nes/nofrendo/gui_stub.c"
#include "machines/nes/nofrendo/intro_stub.c"
#include "machines/nes/nofrendo/log.c"
#include "machines/nes/nofrendo/memguard.c"
#include "machines/nes/nofrendo/nofrendo.c"
#include "machines/nes/nofrendo/vid_drv.c"
#include "machines/nes/nofrendo/cpu/nes6502.c"
#include "machines/nes/nofrendo/nes/mmclist.c"
#include "machines/nes/nofrendo/nes/nes.c"          /* ha `mem_trash` */
#include "machines/nes/nofrendo/nes/nes_mmc.c"
#include "machines/nes/nofrendo/nes/nes_pal.c"
#include "machines/nes/nofrendo/nes/nes_region.c"
#include "machines/nes/nofrendo/nes/nes_rom.c"
#include "machines/nes/nofrendo/nes/nesinput.c"
#include "machines/nes/nofrendo/nes/nesstate.c"
#include "machines/nes/nofrendo/libsnss/libsnss.c"

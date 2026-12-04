/* ============================================================================
** nofrendo_snd_ext.c — chip sonori delle cartucce speciali (unita' 4 di 4).
** Non servono ai quattro giochi di oggi (MMC5 = Castlevania III, VRC6 =
** Akumajou Densetsu, FDS = Famicom Disk System), ma `nes/nes_mmc.c` li nomina
** e senza non lega. Sono ~10 KB di flash.
** ==========================================================================*/
#include "machines/nes/nofrendo/sndhrdw/mmc5_snd.c"
#include "machines/nes/nofrendo/sndhrdw/vrcvisnd.c"
#include "machines/nes/nofrendo/sndhrdw/fds_snd.c"

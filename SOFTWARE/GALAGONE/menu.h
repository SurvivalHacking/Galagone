#pragma once
#include "sd_rom.h"

// Mostra il menu di scelta gioco e ritorna l'indice scelto (0..count-1).
// Bloccante: va chiamato prima di avviare l'emulazione (usa il display + gamepad).
int menu_run(const RomEntry *games, int count);

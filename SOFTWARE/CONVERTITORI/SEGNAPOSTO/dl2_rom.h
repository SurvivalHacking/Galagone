// SEGNAPOSTO: rigeneralo con prepara (manca la zip di questo gioco)
#pragma once
// dl2_rom.h - Dragon's Lair II (Leland 1991) ROM v3.19, 64 KB.
// Sorgente: dl2_319.bin, CRC32 E9453A1B (verificato). Mappato a 0xF0000;
// reset a 0xFFFF0 = EA 8D E3 00 F0 -> JMP F000:E38D.
// ROM GREZZO: le due patch obbligatorie di daphne si applicano a RUNTIME in
// dl2_hw.cpp (dl2_patch_rom), cosi' restano leggibili invece che cotte qui.
#include <stdint.h>

static const uint8_t dl2_rom[0x10000] = {0};
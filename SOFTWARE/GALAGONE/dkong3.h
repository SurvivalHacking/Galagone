// ============================================================================
// dkong3.h — DONKEY KONG 3 (Nintendo, 1983) per il sottomenu GIOCHI ARCADE.
//
// ⛔⛔⛔ NON E' IL TERZO CASO DELLO STESSO HARDWARE. Donkey Kong e Donkey Kong
// Jr condividono Z80 + MB8884 (un 8048) e differiscono per costanti; **Donkey
// Kong 3 e' un'altra macchina**: il suono lo fanno **DUE RP2A03**, cioe' due
// 6502 con l'APU del NES, e il video ha una PROM di codici colore che gli altri
// due non hanno. Del padre resta solo lo schema galagino del video
// ([[feedback_costante_del_primo_caso]]: la parentela nel nome non e' una
// parentela nell'hardware).
//
// ⭐ Gioco a schermo VERTICALE: il pannello lo gira arcade_menu.cpp con
// `verticale = true`.
//
// ⭐⭐ QUI LA ZIP C'E' (`ROMS/dkong3.zip`): cinque regioni su sette sono
// ricavate da lei e provate identiche agli header del porting che gira. E' la
// verifica indipendente che manca a DONKEY KONG e a DONKEY KONG JR.
// Dati sulla microSD in `/sdcard/dkong3/` (7 file, 153 KB), da
// `romconv_dkong3.py`; logo in `/sdcard/arcade/dkong3.scr`.
//
// `dkong3_start()` crea il suo task e ritorna, come tutti gli altri moduli.
// ============================================================================
#ifndef DKONG3_H
#define DKONG3_H

void dkong3_start(void);

#endif // DKONG3_H

// ============================================================================
// tempest.h — TEMPEST (Atari 1981, set MAME «tempest3») per il sottomenu
//             «GIOCHI SPINNER».
//
// ⭐ PORTATO DA SPINNERINO PLUS, dove gira sul device (08/10, «ok funziona»):
// il MOTORE (CPU 6502, IRQ, watchdog, 2 POKEY, EAROM, AVG, Math Box) e' la
// copia di quei file in `machines/tempest/`, con le sole differenze d'ambiente
// scritte in testa a `tempest_core.h`.
//
// ⭐ Gioco VERTICALE (MAME: **ROT270**), vettoriale: i vettori si disegnano alle
// coordinate NATIVE del tubo direttamente a 800x600 (il 4:3 del monitor, come
// STAR WARS) e il pannello motorizzato fa la rotazione — `verticale = true` in
// spinner_menu.cpp, PPA 0 come GIGAS e RAIDEN (MAME ROT270 -> PPA 0).
//
// ⭐ DATI SULLA microSD, in **/sdcard/tempest/** (24 KB): `cpu.bin` e
// `vector.bin`, prodotti da `romconv_tempest.py` da `ROMS/tempest.zip`. Il logo
// del menu e' `/sdcard/arcade/tempest.scr` (make_arcade_logos.py).
//
// ⭐ LA MANOPOLA e' un dial a 4 bit che gira libero: EC11 e gamepad
// (sinistra/destra) si sommano in `tpc_manopola()`.
//
// `tempest_start()` crea il task e ritorna, come tutti.
// ============================================================================
#ifndef TEMPEST_H
#define TEMPEST_H

void tempest_start(void);

#endif // TEMPEST_H

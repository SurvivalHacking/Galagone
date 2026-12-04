#pragma once

// 1944: The Loop Master (CPS-2, set MAME 1944u).
// Crea il suo task e ritorna, come gli altri moduli del menu ARCADE.
//
// ⚠️ FASE 1: per ora NON emula nulla. Carica le ROM dalla SD, verifica i CRC,
// accende la cache GFX su gfx.bin (20 MB, che in PSRAM non ci starebbero) e
// mostra a schermo il bilancio della memoria. Serve a provare SUL DEVICE VERO
// il rischio che decide il porting: se i 31 MB stanno o non stanno.
void cps1944_start(void);

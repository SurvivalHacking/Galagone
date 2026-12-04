#pragma once
// ============================================================================
// NES — emulatore Nintendo Entertainment System per CABINATONE (ESP32-P4).
//
// ⚠️ NON E' `supxevs.cpp`. Quello e' un **Nintendo VS. UniSystem** (un NES da
//    sala giochi) con un motore scritto apposta, `nes_vs.cpp`: un mapper solo
//    (il 108), nametable a quattro schermate fisse, niente DMC, e la tavolozza
//    della PROM RP2C04. Serve per quel set e resta com'e'.
//    Questo modulo e' il NES **da casa**, con le cartucce vere: mapper
//    qualsiasi, mirroring comandato dal mapper, DMC, tavolozza NTSC.
//
// ⭐⭐ MOTORE: nofrendo (Matthew Conte, 1998-2000), portato in
//    `machines/nes/nofrendo/`. Non e' stato riscritto niente: 41 mapper gia'
//    collaudati, fra cui l'MMC3 col suo IRQ di scanline, che e' quello che
//    serve a Super Mario Bros. 2/3 e a Kirby's Adventure.
//    Le modifiche al motore sono QUATTRO, tutte marcate «CABINATONE» nel
//    codice e tutte motivate sul posto:
//      1. `nes/nes_region.c/.h` — NTSC/PAL scelto a TEMPO DI ESECUZIONE.
//         Nofrendo lo dichiarava (`#ifdef PAL`) ma non lo implementava: il
//         numero di righe era scritto a mano nel ciclo di quadro. E a noi serve
//         per forza a tempo di esecuzione, perche' SMB3 e' giapponese (NTSC) e
//         gli altri tre sono europei (PAL).
//      2. `nes/nes.c` — `nes_startframes()` / `nes_frame()`: esecuzione UN
//         QUADRO PER VOLTA. Il ciclo originale gira per conto suo e decide da
//         solo i quadri da saltare; qui il ritmo lo detta il guscio, come in
//         tutti gli altri 30 giochi di questa console.
//      3. `bitmap.c` — un puntatore troncato a 32 bit (innocuo sul P4, fatale
//         sul PC: senza, il banco di prova offline non parte).
//      4. `vid_drv.c` — il buffer della PPU senza margine: `draw_background()`
//         traccia 34 tile = 272 pixel su un quadro largo 256 e sbordava.
//
// ROM DALLA microSD: `/sdcard/nes/<nome>.nes`, file iNES **originali**, non
// convertiti. L'intestazione da sola dice mapper, dimensioni e mirroring, per
// cui aggiungere un gioco non richiede ne' un convertitore ne' una
// ricompilazione. Cio' che l'intestazione NON dice (regione, batteria, titolo)
// sta in `machines/nes/nes_giochi.h`.
//
// ⭐ LA CHR STA IN PSRAM, ed e' una scelta MISURATA, non una speranza: il banco
//    offline conta **~16.000 byte di CHR per quadro** (meno di 1 milione al
//    secondo) su tutti e quattro i giochi, Kirby compreso coi suoi 256 KB. Per
//    confronto, la tavolozza del NeoGeo di questa console faceva 150.000
//    accessi per quadro. Non serve nessuna cache in RAM interna.
//
// START tenuto 3s = torna al menu (esp_restart), come gli altri moduli.
// ============================================================================
// ⭐ 18/10: riceve la VOCE, non l'indice: la lista la costruisce `nes_menu.cpp`
//    leggendo `/sdcard/nes/` (vedi li'), e la tabella del firmware e' solo una
//    parte di quella lista. La voce deve restare viva per tutta la partita.
#include "machines/nes/nes_giochi.h"
void nes_start(const nes_gioco_t *voce);

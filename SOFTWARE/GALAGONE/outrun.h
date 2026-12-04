#pragma once
// ============================================================================
// Out Run (Sega 1986, hardware "Sega Out Run") — 6a voce di GIOCHI ARCADE.
//
// EMULATORE (2026-07-26): DUE 68000 @ 10 MHz (main + sub), video 320x224
// (tilemap + strada + sprite scalati + testo) scalato a 780x588 dal PPA.
// ⚠️ Ancora SENZA AUDIO: il Z80 + YM2151 + SegaPCM sono la fase successiva.
// ⚠️ La logica del gioco gira a 30 Hz (com'era sull'originale): si disegna un
//    frame ogni due vblank, mentre le CPU restano cadenzate a 60 vblank/s.
//
// Mappa, formati grafici e ordine di composizione dei livelli sono stati
// verificati OFFLINE con l'harness in _verify_gfx\outrun_harness\, che rende in
// PNG l'attract mode vero.
//
// ROM da SD in /outrun/: main.bin, sub.bin, tiles.bin, sprites.bin, road.bin
// (snd.bin e pcm.bin serviranno all'audio) — prodotte da romconv_outrun.py.
//
// USCITA: START tenuto 3 secondi, come gli altri moduli.
// ============================================================================
void outrun_start(void);

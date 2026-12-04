#pragma once
// ============================================================================
// GOLDEN AXE (Sega, 1989 — System 16B, ROM board 171-5797) per CABINATONE.
//
// Stessa convenzione degli altri emulatori del progetto: la funzione crea il
// suo task e ritorna subito (chi la chiama esce e lascia girare il task).
//
// ✅ Mappatore 315-5195 + MCU i8751 (core MCS-51) + 68000 + video completo
//    (tilemap, testo, tavolozza, sprite).
// ⏳ MANCA L'AUDIO: Z80 + YM2151 + uPD7759 (la voce «Golden Axe!»). Il gioco
//    e' giocabile e MUTO. `snd.bin` e `pcm.bin` si caricano gia' dalla SD.
//
// ROM: dalla SD, in `/sdcard/goldnaxe/` (le produce `romconv_goldnaxe.py`).
// ORIZZONTALE (MAME: ROT0), 320x224 -> 780x588 sul pannello.
// ============================================================================
void goldnaxe_start(void);

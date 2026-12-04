#pragma once
// ============================================================================
// daphne_poc.h — Player Dragon's Lair (MJPEG + decoder JPEG hardware del P4)
//
//   Player multi-scena con macchina a stati (bivi): riproduce le scene .mjpg da
//   SD (streaming) con audio .pcm sincronizzato e input gamepad.
//   Scelto a runtime dal menu di avvio (chooser.cpp): ramo "Dragon's Lair".
// ============================================================================

#ifdef __cplusplus
extern "C" {
#endif

// Avvia il player Dragon's Lair: monta SD, init decoder/audio, lancia il task.
void daphne_poc_start(void);

// Avvia il player INTRO in loop di un gioco laserdisc (dir = "ace" / "dl2" / "cliff"):
// riproduce /sdcard/<dir>/intro.mjpg + .idx + .pcm a schermo pieno. START ~2s = menu.
void daphne_intro_start(const char *dir);

#ifdef __cplusplus
}
#endif

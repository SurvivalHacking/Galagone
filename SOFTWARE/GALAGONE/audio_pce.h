#pragma once

// Audio PC Engine: codec ES8311 + I2S (init da SPINNERINO PLUS) alimentato da psg_update().
void audio_pce_begin(void);   // avvia codec/I2S (ripetibile: riapre l'I2S se chiuso)
void audio_pce_end(void);     // chiude l'I2S e libera i suoi DMA (lo usa lo splash)
void audio_pce_pump(void);    // genera audio (chiamata da osd_vsync sul core emu, non-bloccante)

// Scrive PCM stereo 16-bit grezzo (a PCE_SAMPLERATE) sull'I2S, BLOCCANTE: la write
// aspetta che il DMA consumi -> puo' essere usata come clock di riproduzione
// (es. player MJPEG Daphne, che scandisce il video sull'audio). frames = coppie L/R.
void audio_pce_write(const int16_t *stereo, int frames);

// Volume (registro DAC ES8311 0x32). Regolabile dal gamepad, persistito in NVS.
void    audio_pce_vol_step(int dir);   // dir>0 alza, dir<0 abbassa
int     audio_pce_vol_pct(void);       // livello attuale 0..100
void    audio_pce_vol_save(void);      // persiste su NVS
// Volume FISSO, nella stessa scala 0..100 della barra: scrive solo il registro
// del DAC, non tocca il volume dell'utente ne' la NVS (lo usa lo splash).
void    audio_pce_vol_fisso_pct(int pct);
// Rimette sul DAC il volume dell'utente dopo un volume fisso (fiera.cpp).
void    audio_pce_vol_utente(void);

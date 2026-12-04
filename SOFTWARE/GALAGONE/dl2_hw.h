#pragma once
// ============================================================================
// dl2_hw.h — Dragon's Lair II: Time Warp (Leland 1991) ROM-driven.
//
//   La scheda del DL2 e' un PC/XT: Intel 8088 @10 MHz + 8259 + 8253 + 8255 +
//   UART 8250 verso il player laserdisc Sony LDP-1450. Niente hardware video
//   (il video E' il laserdisc) e niente chip audio (solo il PC speaker).
//   Emulato con libvxt (cpus/vxt/, wrapper vxt_*.c in root).
//
//   M1 BRING-UP: il ROM parte, dialoga col player e comanda il disco; un
//   overlay diagnostico mostra stato LDP, frame cercato, testo dell'overlay
//   LDP-1450 e crediti. Il VIDEO arriva in M2 (i clip sono gia' su SD in
//   /dl2/, vedi dl2.meta).
// ============================================================================
#ifdef __cplusplus
extern "C" {
#endif

void dl2_hw_start(void);   // avvia il task M1 (emulazione + overlay)

#ifdef __cplusplus
}
#endif

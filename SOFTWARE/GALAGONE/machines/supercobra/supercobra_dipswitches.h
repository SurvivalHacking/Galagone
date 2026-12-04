#ifndef SUPERCOBRA_DIPSWITCHES_H
#define SUPERCOBRA_DIPSWITCHES_H
// ============================================================================
// SUPER COBRA (set MAME `scobra`) — valori a riposo delle tre porte d'ingresso.
//
// Trascritto dal porting SPINNERINO PLUS
// (`machines/supercobra/supercobra_dipswitches.h`) e ricontrollato riga per
// riga contro `INPUT_PORTS_START( scobra )` di
// `src/mame/galaxian/galaxian.cpp`. Tutti gli ingressi sono ATTIVI BASSI: a
// riposo il bit vale 1, premuto vale 0.
//
//   IN0 ($9800, PPI0 porta A)
//     bit0 SU (cocktail) · bit1 BUTTON2 «bomba» · bit2 SERVICE1
//     bit3 BUTTON1 «laser» · bit4 DESTRA · bit5 SINISTRA
//     bit6 GETTONE 2 · bit7 GETTONE 1
//
//   IN1 ($9801, PPI0 porta B)
//     bit0 continua · bit1 vite · bit2..5 comandi del 2o giocatore (cocktail)
//     bit6 START2 · bit7 START1
//
//   IN2 ($9802, PPI0 porta C)
//     bit0 GIU' (cocktail) · bit1-2 monete · bit3 mobile · bit4 SU
//     bit6 GIU'   ⚠️ bit5 e bit7 in MAME sono IPT_UNUSED: qui li pilota la
//                    PROTEZIONE (vedi `sc_protezione_scrivi` in supercobra.cpp),
//                    ed e' cosi' nel porting che gira sul cabinato SPINNERINO.
// ============================================================================

#define SUPERCOBRA_IN0_IDLE 0b11111111

#define SUPERCOBRA_IN1_IDLE       0b11111100
#define SUPERCOBRA_IN1_CONTINUE_0 0b00000000
#define SUPERCOBRA_IN1_CONTINUE_4 0b00000001
#define SUPERCOBRA_IN1_3_LIVES    0b00000000
#define SUPERCOBRA_IN1_4_LIVES    0b00000010

// I due valori di IN2 differiscono SOLO nei bit 5 e 7, che sono l'uscita della
// protezione: la si sceglie in lettura secondo il bit 7 del suo risultato.
#define SUPERCOBRA_IN2_IDLE0 0b01010001
#define SUPERCOBRA_IN2_IDLE1 0b11110001

#define SUPERCOBRA_IN2_1C_1C    0b00000010
#define SUPERCOBRA_IN2_1C_2C    0b00000100
#define SUPERCOBRA_IN2_4C_3C    0b00000110
#define SUPERCOBRA_IN2_FREE_99C 0b00000000
#define SUPERCOBRA_IN2_UPRIGHT  0b00000000
#define SUPERCOBRA_IN2_COCKTAIL 0b00001000

// La configurazione scelta: 4 vite, «continua» concesso 4 volte, 1 gettone = 1
// credito, mobile verticale. Sono le stesse del porting SPINNERINO.
#define SUPERCOBRA_IN0_VALUE  (SUPERCOBRA_IN0_IDLE)
#define SUPERCOBRA_IN1_VALUE  (SUPERCOBRA_IN1_IDLE | SUPERCOBRA_IN1_CONTINUE_4 | SUPERCOBRA_IN1_4_LIVES)
#define SUPERCOBRA_IN2_VALUE0 (SUPERCOBRA_IN2_IDLE0 | SUPERCOBRA_IN2_1C_1C | SUPERCOBRA_IN2_UPRIGHT)
#define SUPERCOBRA_IN2_VALUE1 (SUPERCOBRA_IN2_IDLE1 | SUPERCOBRA_IN2_1C_1C | SUPERCOBRA_IN2_UPRIGHT)

#endif // SUPERCOBRA_DIPSWITCHES_H

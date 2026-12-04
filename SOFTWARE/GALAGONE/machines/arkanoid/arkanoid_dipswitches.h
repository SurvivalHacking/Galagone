// ============================================================================
// arkanoid_dipswitches.h — il byte che il gioco legge dalla porta B della AY.
//
// MAME `src/mame/taito/arkanoid.cpp`, `INPUT_PORTS_START(arkanoid)`:
//     aysnd.port_b_read_callback().set_ioport("DSW");
// e il set **arkangc** cambia il solo bit 0 (da «Allow Continue» a «Ball Speed»).
// Qui sotto il valore di RIPOSO di ogni interruttore, cioe' il secondo
// parametro di ogni PORT_DIPNAME: sommati danno **0xFF**.
//
//   bit 0  0x01  Ball Speed        1 = Normal      (0 = Faster)   [SW1:8]
//   bit 1  0x02  Flip Screen       1 = Off         (0 = On)       [SW1:7]
//   bit 2  0x04  SERVICE MODE      1 = spento      (0 = ACCESO)   [SW1:6]
//   bit 3  0x08  Difficolta'       1 = Easy        (0 = Hard)     [SW1:5]
//   bit 4  0x10  Vita in piu'      1 = 20K/60K/60K+ (0 = solo 20K)[SW1:4]
//   bit 5  0x20  Vite              1 = 3           (0 = 5)        [SW1:3]
//   bit 6-7 0xC0 Gettoni           11 = 1C/1C   (01=2C/1C, 10=1C/2C, 00=1C/6C)
//
// ⛔⛔ IL BIT 2 E' UNA TRAPPOLA CONOSCIUTA: e' `PORT_SERVICE_DIPLOC(0x04,
// IP_ACTIVE_LOW, ...)`, cioe' ATTIVO BASSO. Metterlo a zero manda il gioco nel
// MENU DI COLLAUDO e sembra che il porting non parta. E' successo davvero sul
// porting GALAGONE, dove un 0xFA al posto di 0xFE apriva il test menu.
// ============================================================================
#pragma once

#define ARKANOID_DSW  0xFF

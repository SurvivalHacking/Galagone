// ============================================================================
// arkanoid2_dipswitches.h — i due byte che il gioco legge dalle PORTE della
//                           sezione SSG del YM2203.
//
// MAME `src/mame/taito/tnzs.cpp`:
//     ymsnd.port_a_read_callback().set_ioport("DSWA");
//     ymsnd.port_b_read_callback().set_ioport("DSWB");
// cioe' i registri 14 e 15 della SSG. Il commento del driver dice anche dove
// finiscono: «0xb001 (CPU1) port 0 -> 0xe001 (shared RAM)».
//
// ⚠️ Il porting SPINNERINO da cui questo modulo e' trascritto **non le
// implementa affatto**: la lettura di 0xB001 torna 0xFF, quindi il gioco vede
// 0xFF su tutt'e due. Qui invece ci sono i valori di RIPOSO veri, cioe' il
// secondo parametro di ogni PORT_DIPNAME di `INPUT_PORTS_START(arknoid2)`.
// Non e' «riprogettare»: e' fornire un dato che li' mancava, e l'unico che
// cambia davvero comportamento e' il bit 7 di DSWB (vedi sotto).
//
// DSWA = TAITO_MACHINE_COCKTAIL_LOC(SWA) + TAITO_COINAGE_WORLD_LOC(SWA)
//   bit 0  0x01  Cabinet        1 = Upright     (0 = Cocktail)   [SWA:1]
//   bit 1  0x02  Flip Screen    1 = Off         (0 = On)         [SWA:2]
//   bit 2  0x04  SERVICE MODE   1 = spento      (0 = ACCESO)     [SWA:3]
//   bit 3  0x08  Demo Sounds    1 = On          (0 = Off)        [SWA:4]
//   bit 4-5 0x30 Coin A         11 = 1C/1C                       [SWA:5,6]
//   bit 6-7 0xC0 Coin B         11 = 1C/2C                       [SWA:7,8]
//                                                        somma -> 0xFF
//
// ⛔⛔ IL BIT 2 E' LA SOLITA TRAPPOLA: `PORT_SERVICE_DIPLOC(0x04, IP_ACTIVE_LOW)`.
// Metterlo a zero manda il gioco nel MENU DI COLLAUDO e sembra che il porting
// non parta. Stessa nota di `arkanoid_dipswitches.h`.
//
// DSWB = TAITO_DIFFICULTY_LOC(SWB) + i quattro di questo gioco
//   bit 0-1 0x03 Difficolta'    11 = Medium                      [SWB:1,2]
//   bit 2-3 0x0C Vita in piu'   11 = 100k 200k 200k+             [SWB:3,4]
//   bit 4-5 0x30 Vite           11 = 3                           [SWB:5,6]
//   bit 6   0x40 non usato      1  (PORT_DIPUNUSED, attivo basso)[SWB:7]
//   bit 7   0x80 Allow Continue **0 = Yes**  (1 = No)            [SWB:8]
//                                                        somma -> 0x7F
//
// ⭐ Il bit 7 e' l'UNICO con il riposo a ZERO in tutto il gioco, ed e' anche
// l'unico che si nota giocando: con 0xFF (quello che vede il porting
// SPINNERINO) la partita **non si puo' continuare**. Seguire la fonte qui costa
// un bit e restituisce il comportamento di fabbrica.
// ============================================================================
#pragma once

#define ARKANOID2_DSWA  0xFF
#define ARKANOID2_DSWB  0x7F

// ============================================================================
// arkanoid2.h — ARKANOID 2, Revenge of Doh (Taito 1987, hardware TNZS, set
//               «arknoid2b») per il sottomenu «GIOCHI SPINNER».
//
// ⛔⛔ E' VERTICALE COME ARKANOID 1, MA GIRATO DALL'ALTRA PARTE. Arkanoid 1 e'
// `ROT90`, questo e' **`ROT270`** (MAME: `GAME( 1987, arknoid2b, ..., ROT270,
// "bootleg", "Arkanoid: Revenge of DOH (Japan bootleg)" )`). Il pannello
// motorizzato va quindi in verticale (`verticale = true` in spinner_menu.cpp),
// ma la rotazione del PPA e' **0** invece di 180 — la corrispondenza
// ROT -> PPA e' quella gia' misurata su BATSUGUN, RAIDEN e MAZINGER.
// ⚠️ Al primo giro un riassunto del driver aveva risposto «ROT0»: l'ha smentito
// l'immagine dell'harness, prima del flash. La riga del `GAME(...)` va letta
// verbatim ([[feedback_verify_against_source_not_copy]]).
//
// Trascrizione del porting che gira su SPINNERINO PLUS
// (`BACKUP SPINNERINO PLUS\SPINNERINO\machines\arkanoid2\`)
// ([[feedback_porta_non_riprogettare]]). I dati sono gli STESSI: il converter
// `romconv_arkanoid2.py --verifica` li riproduce da `ROMS/arknoid2.zip` e li
// confronta con quel porting **valore per valore, 4 su 4 identici** (ROM
// principale, ROM sonora, 1 MB di grafica decodificata, tavolozza).
//
// ⭐ ROM, grafica, tavolozza **e logo del menu** stanno in FLASH: questo gioco
// non tocca la microSD, nemmeno per il logo. La ragione non e' la coerenza col
// gioco accanto (ARKANOID 1 il suo logo ce l'ha su SD): e' che la lista GIOCHI
// SPINNER si incontra anche RIENTRANDO da una partita, cioe' subito dopo un
// flash, e un file da copiare a mano li' vuol dire «dopo il flash non c'e'»
// ([[feedback_asset_dove_lo_incontra_l_utente]]).
//
// ⭐ IL PADDLE ha le stesse DUE sorgenti di ARKANOID 1, sommate nella stessa
// funzione: il gamepad (sinistra/destra) e l'encoder EC11 su PB0/PB1 del
// MCP23017. Qui pero' il gioco legge un uPD4701, cioe' un contatore a 12 bit
// senza fondo scala, non un DIAL a 8 bit: vedi il blocco «paddle» nel .cpp.
// ============================================================================
#ifndef ARKANOID2_H
#define ARKANOID2_H

void arkanoid2_start(void);

#endif // ARKANOID2_H

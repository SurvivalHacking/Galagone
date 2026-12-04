// ============================================================================
// dkongjr.h — DONKEY KONG JR (Nintendo, 1982) per il sottomenu GIOCHI ARCADE.
//
// ⭐ Gioco a schermo VERTICALE: il pannello lo gira arcade_menu.cpp con
// `verticale = true`, come per DONKEY KONG e gli altri.
//
// Trascrizione del porting che gira su SPINNERINO PLUS
// (`BACKUP SPINNERINO PLUS\SPINNERINO\machines\dkongjr\`).
//
// ⛔⛔ **E' IL SECONDO CASO DELLO STESSO HARDWARE**, e li' sta il lavoro vero:
// non nel gioco nuovo, ma nelle costanti di DONKEY KONG rimaste dentro
// ([[feedback_costante_del_primo_caso]]). Quelle che cambiano davvero, prese
// dalla fonte e non dedotte, sono elencate in testa a `dkongjr.cpp` — la piu'
// insidiosa e' che i **tile sono 512 in DUE banchi**, non 256.
//
// ⛔ ROM, grafica, tavolozze e campioni stanno sulla **microSD**, in
// `/sdcard/dkongjr/` — 133 KB in 14 file, generati da `romconv_dkongjr.py`.
// Dalla SD arriva anche il logo del menu (`/sdcard/arcade/dkongjr.scr`), che
// pero' legge arcade_menu.cpp e non questo modulo.
//
// `dkongjr_start()` crea il suo task e ritorna, come tutti gli altri moduli.
// ============================================================================
#ifndef DKONGJR_H
#define DKONGJR_H

void dkongjr_start(void);

#endif // DKONGJR_H

// ============================================================================
// bombbee.h — BOMB BEE (Namco 1979, set «bombbee») per il sottomenu
//             «GIOCHI SPINNER».
//
// ⭐ Schermo VERTICALE (MAME: **ROT90**, come Goindol e Arkanoid) -> PPA 180.
// ⭐ Quadro **272x224** e le righe partono dalla **0**, non dalla 16 come Gigas
//    e Goindol: `set_raw(..., 384, 0, 272, 264, 0, 224)`.
//
// ⭐ E' l'unico dei cinque giochi a manopola in cui il paddle e' **ASSOLUTO**
//    (una posizione fra $14 e $AC, al contrario) e non un dial che gira libero.
//
// ⭐ TUTTI I DATI SULLA microSD, in **/sdcard/bombbee/** — appena 10 KB:
//    `prog.bin` (8 KB) e `gfx.bin` (2 KB). Niente PROM: i colori li genera una
//    rete di resistori, e li calcola questo modulo all'avvio.
//
// ⛔ CPU **Intel 8080** emulato sul core Z80, con la **parita' 8080** accesa
//    (`Z80_i8080 = 1`): senza, la fisica della pallina diverge e si impunta sui
//    bumper. Il motivo per esteso sta in cima a Z80.c.
// ============================================================================
#ifndef BOMBBEE_H
#define BOMBBEE_H

void bombbee_start(void);

#endif // BOMBBEE_H

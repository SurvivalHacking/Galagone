// ============================================================================
// shmup_menu.h — voce 5 del menu di avvio: "SHOOT'EM UP VERTICALI".
//
// Sottomenu dei giochi a schermo VERTICALE (monitor girato di 90 gradi in senso
// antiorario). Come laserdisc_menu / neogeo_menu / arcade_menu: si chiama da
// GALAGONE.ino e ritorna quando il gioco scelto ha creato il suo task.
// ============================================================================
#ifndef SHMUP_MENU_H
#define SHMUP_MENU_H

void shmup_menu_start(void);

// ⭐ true se questo avvio arriva dall'USCITA DA UN GIOCO VERTICALE (long press):
// in quel caso si rientra qui invece che nel menu di avvio, e il monitor resta
// girato. Da chiamare UNA VOLTA in setup(): il segno si consuma leggendolo.
bool shmup_rientro_richiesto(void);

// MODALITA' FIERA (fiera.cpp): quanti giochi ha la lista, e lancia il gioco
// `i` girando il display in verticale. Non arma il rientro in questa lista.
int  shmup_fiera_quanti(void);
void shmup_fiera_lancia(int i);

#endif // SHMUP_MENU_H

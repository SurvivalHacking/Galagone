// ============================================================================
// GALAGONE — mobile arcade su GUITION JC1060P470C (ESP32-P4 + ESP32-C6)
//
//   Progetto di Marco Prunca e Davide Gatti SH
//   Versione 1.1 — 13 novembre 2026
//
// Emulatori: PC Engine / TurboGrafx-16, NEO GEO, NES, laserdisc (Dragon's Lair,
// Space Ace), giochi arcade orizzontali, shoot'em up verticali e giochi a
// manopola. Display 7" MIPI-DSI 1024x600 montato su un pannello motorizzato che
// ruota di 90 gradi per i giochi verticali.
//
// ============================ NOVITA' DI QUESTA VERSIONE ====================
//
//   - Supporto ai DUE pannelli della JC1060P470C. Dai lotti 2026 Guition monta
//     un LCD diverso dietro lo stesso controller JD9165: cambiano la sequenza di
//     inizializzazione, i timing video e il pin di reset (GPIO 0 invece di 27).
//     Con la configurazione sbagliata lo schermo mostra righe colorate o resta
//     nero. Vedi "SCELTA DEL PANNELLO" qui sotto.
//   - Niente piu' lampo azzurro all'accensione: il framebuffer viene azzerato
//     prima di accendere la retroilluminazione.
//   - Musica di benvenuto piu' bassa (SPLASH_VOL_PCT in chooser.cpp).
//   - Nuova voce IMPOSTAZIONI: PROGRAMMA ESP32C6, che riscrive il
//     firmware del gamepad Bluetooth leggendolo dalla microSD.
//
// ============================ REQUISITI IDE =================================
//
//   Core ......... "esp32" di Espressif, versione 3.3.8
//   Scheda ....... "ESP32P4 Dev Module"
//   Flash Size ... "16MB (128Mb)"
//   Partition .... "GALAGONE 15MB (15MB APP, no SPIFFS)"
//   PSRAM ........ "Enabled"
//   USB Mode......  Hardware CDC and JTAG
//   Le altre voci restano al loro default.
//
// ============================ SCELTA DEL PANNELLO ===========================
//
//   Le due versioni di scheda sono identiche all'esterno e NON si distinguono
//   via software, percio' la scelta si fa una volta sola e resta in memoria.
//
//   Sulla scheda nuova si riconosce la sigla "V2" sull'etichetta posteriore.
//
//   PER CAMBIARE: si tengono premuti COIN e START mentre la scheda si accende.
//   La scelta si inverte, viene salvata e vale da subito, anche dopo
//   spegnimenti e nuovi caricamenti del firmware. Il Monitor seriale (115200)
//   dice sempre quale pannello e' in uso.
//
//   In alternativa, in esp_lcd_jd9165.h: JD9165_FORZA_VARIANTE a 1 (pannello
//   vecchio) o 2 (nuovo) salta del tutto il meccanismo. Vedi pannello_cfg.h.
//
// ============================ PROGRAMMAZIONE DELL'ESP32-C6 ==================
//
//   Il gamepad Bluetooth e il WiFi passano dall'ESP32-C6 montato sulla scheda,
//   che ha un firmware suo (C6_BLE_Bridge_V2). Dal menu IMPOSTAZIONI, voce
//   PROGRAMMA ESP32C6, il mobile lo riscrive da solo: senza PC, senza
//   esptool e senza caricare un secondo programma sul P4.
//
//   Il firmware sta sulla microSD, nella cartella /C6, in uno dei due modi.
//
//   MODO 1 - UN FILE SOLO:  /C6/firmware.bin
//   E' il formato dei firmware gia' pronti (l'esp-hosted di ESPHome, il
//   JC-C6-slave di Guition): contiene gia' tutto e viene scritto da 0x0.
//
//   MODO 2 - I QUATTRO PEZZI del bridge:
//       /C6/bootloader.bin    -> offset 0x0
//       /C6/partitions.bin    -> offset 0x8000
//       /C6/boot_app0.bin     -> offset 0xE000
//       /C6/app.bin           -> offset 0x10000
//   Questi quattro sono i file esportati da Arduino IDE su C6_BLE_Bridge_V2 con
//   «Sketch -> Esporta binario compilato» (NON il file ..._merged.bin). Per
//   aggiornare il bridge basta sostituirli sulla card: GALAGONE non si tocca.
//
//   CABLAGGIO (tre fili, gli stessi del programmatore stand-alone):
//       C6 pad TXD (GPIO16)  ->  P4 GPIO33   (gia' presente, e' BT_RX_PIN)
//       C6 pad RXD (GPIO17)  <-  P4 GPIO32
//       C6 pad IO9           <-  P4 GPIO20   (puo' restare collegato)
//       C6 EN                <-  P4 GPIO54   (gia' sulla scheda)
//
//   La console confronta gli MD5 e, se il C6 ha gia' quel firmware, non
//   riscrive niente. A fine lavoro si riavvia da sola. Vedi c6_prog.h.
//
// ============================ COMANDI DELLA PLANCIA =========================
//
//   Nei menu     SU/GIU/SX/DX  scorrono le voci (tenendo premuto la lista scorre)
//                A o FIRE      apre la voce o lancia il gioco
//                START         torna al menu precedente
//                COIN tenuto 2 s + SU/GIU    regola il VOLUME
//   Nei giochi   START tenuto 3 s            esce e torna alla lista di partenza
//                COIN tenuto 2 s + SU/GIU    regola il VOLUME
//
//   MODALITA' FIERA (si accende da IMPOSTAZIONI): dopo 30 secondi di inattivita'
//   nei menu parte un gioco a caso.
//
//   Dal menu si raggiungono anche CALIBRAZIONE DISPLAY, che comanda il motore
//   del pannello, e IMPOSTAZIONI, dove stanno lingua, luminosita', mappa dei
//   pulsanti, autofire e sensibilita' della manopola.
//
// ============================ ROM E SCHEDA SD ===============================
//
//   I giochi NEO GEO, NES e laserdisc leggono le ROM dalla microSD. La scheda va
//   formattata FAT32. Senza SD il resto del mobile funziona lo stesso.
//
// ============================================================================
#include "board_config.h"
#include "jd9165_lcd.h"
#include "chooser.h"
#include "daphne_poc.h"
#include "ace_hw.h"
#include "dl2_hw.h"
#include "arcade_menu.h"
#include "laserdisc_menu.h"     // sottomenu LASER DISC (i 4 giochi laserdisc)
#include "neogeo_menu.h"        // sottomenu NEO GEO (Metal Slug, ROM da SD)
#include "shmup_menu.h"         // sottomenu SHOOT'EM UP VERTICALI (schermo girato)
#include "calib_menu.h"         // CALIBRAZIONE DISPLAY (pannello motorizzato)
#include "spinner_menu.h"       // sottomenu GIOCHI SPINNER (i giochi a manopola)
#include "impostazioni_menu.h"  // IMPOSTAZIONI (sensibilita' della manopola EC11)
#include "nes_menu.h"           // sottomenu GIOCHI NES (motore nofrendo, ROM .nes da SD)
#include "schermo.h"            // motore passo-passo 28BYJ-48 + ULN2003
#include "rientro.h"            // «uscendo da un gioco si torna alla SUA lista»
#include "luminosita.h"         // PWM sul backlight: la luce del pannello 1..10
#include "fiera.h"              // MODALITA' FIERA: giochi a caso dopo 30 s fermi
#include "ec11_mcp.h"           // pan_autofire_in_gioco(): autofire solo in gioco
#include "lingua.h"             // LINGUA dei menu: italiano / inglese

// oggetto display globale (usato anche da pce_glue.cpp)
jd9165_lcd lcd(PIN_LCD_RST);

// avvio emulatore PC Engine (definito in pce_glue.cpp)
extern "C" void cabinatone_pce_start(void);

// Tutto l'avvio: menu, liste e lancio del gioco. Era setup(); sta in una
// funzione a parte perche' ha tanti `return` (i rientri) e setup() qui sotto
// deve fare una cosa DOPO, qualunque strada abbia preso.
static void avvio()
{
    // ⭐ PRIMA COSA: bobine del motore SPENTE. All'accensione i GPIO 1..4 sono
    // ingressi, e un ingresso del ULN2003 lasciato flottante puo' tenere una
    // fase eccitata — motore che scalda e coppia che si oppone alla rotazione a
    // mano. Non muove niente: mette i pin a riposo e legge la configurazione.
    schermo_begin();

    // il display DSI: PHY power, bus 2-lane, pannello JD9165, backlight ON
    lcd.begin();

    // ⭐ SUBITO DOPO, e PRIMA dei rientri: il backlight passa dall'acceso/spento
    // al PWM e prende la luminosita' salvata (menu IMPOSTAZIONI, 1..10).
    // Sta qui e in nessun altro posto perche' da questa console si esce da ogni
    // gioco con `esp_restart()`: una riga in setup() copre i menu E tutti i 25
    // giochi senza aprirne nemmeno uno ([[feedback_una_modifica_per_flash]]).
    // ⚠️ Deve stare SOPRA i due `return` del rientro, o uscendo da un gioco per
    // tornare alla sua lista il pannello resterebbe a piena luce.
    lum_begin();

    // LINGUA dei menu (IMPOSTAZIONI): dalla NVS alla RTC_NOINIT, a OGNI avvio
    // e sopra i rientri, perche' anche le liste dei giochi la usano.
    lingua_begin();

    // Splash + MENU DI SCELTA (8 voci): 0=PC Engine 1=NEO GEO 2=LASER DISC
    // 3=GIOCHI ARCADE 4=SHOOT'EM UP VERTICALI 5=CALIBRAZIONE DISPLAY (che non e'
    // una categoria di giochi: comanda il motore che gira il pannello)
    // 6=GIOCHI SPINNER (i giochi a manopola, per ora ARKANOID)
    // 7=IMPOSTAZIONI (le regolazioni del mobile: oggi la sensibilita' dell'EC11).
    // ⚠️ La settima voce e' stata aggiunta IN FONDO apposta: cosi' `SEL_INIZIALE`
    // di chooser.cpp e tutti i `case` qui sotto restano quelli di prima. Questi
    // numeri, gli array di chooser.cpp e SEL_INIZIALE sono LA STESSA cosa detta
    // in tre posti: se un giorno si sposta una voce, vanno rifatti insieme
    // ([[feedback_costante_del_primo_caso]]).
    // Il menu SCORRE in orizzontale.
    // Tutte tranne PC Engine aprono un sottomenu coi rispettivi giochi (NEO GEO:
    // Metal Slug e gli altri; i 4 laserdisc; gli arcade orizzontali; e i giochi
    // a schermo VERTICALE, per cui il monitor va girato di 90 gradi). Ogni gioco
    // crea il suo task e ritorna: setup() finisce qui.
    // ⭐ Uscita da un gioco VERTICALE col long press: si rientra nella lista dei
    // giochi verticali invece che nel menu di avvio, e il monitor resta girato.
    // Da li' un altro long press (START) riporta al menu di avvio rimettendo il
    // pannello dritto. Il segno sta in RTC_NOINIT e si consuma leggendolo.
    if (shmup_rientro_richiesto()) {
        shmup_menu_start();
        return;
    }

    // ⭐ Stessa cosa per le altre tre categorie: uscendo da un gioco col long
    // press si rientra nella LISTA da cui era stato lanciato, non qui. Da quella
    // lista, START riporta al menu di avvio. Il segno sta in RTC_NOINIT e si
    // consuma leggendolo, quindi vale una volta sola e mai a freddo.
    switch (rientro_richiesto()) {
        case RIENTRO_PCE:    cabinatone_pce_start(); return;
        case RIENTRO_ARCADE: arcade_menu_start();    return;
        case RIENTRO_NEOGEO: neogeo_menu_start();    return;
        case RIENTRO_SPINNER: spinner_menu_start(); return;
        case RIENTRO_NES:     nes_menu_start();     return;
        case RIENTRO_LASERDISC: laserdisc_menu_start(); return;
        // MODALITA' FIERA: un gioco a caso da GIOCHI ARCADE o SHOOT'EM UP.
        // Se nel frattempo e' stata spenta torna false e si va al menu.
        case RIENTRO_FIERA:   if (fiera_lancia()) return; break;
        default: break;
    }

    int choice = boot_chooser_run();

    switch (choice) {
        case 1: neogeo_menu_start();       break;   // NEO GEO (sottomenu)
        case 2: laserdisc_menu_start();    break;   // LASER DISC (sottomenu 4 giochi)
        case 3: arcade_menu_start();       break;   // GIOCHI ARCADE (sottomenu)
        case 4: shmup_menu_start();        break;   // SHOOT'EM UP VERTICALI (sottomenu)
        case 5: calib_menu_start();        break;   // CALIBRAZIONE DISPLAY (motore)
        case 6: spinner_menu_start();      break;   // GIOCHI SPINNER (sottomenu)
        case 7: impostazioni_menu_start(); break;   // IMPOSTAZIONI (sensibilita' EC11)
        case 8: nes_menu_start();          break;   // GIOCHI NES (sottomenu)
        default: cabinatone_pce_start();   break;   // 0 = PC Engine (emulatore)
    }
}

void setup()
{
    avvio();
    // ⭐ 22/10/2026: qui un gioco e' PARTITO (tutti i menu, anche la lista del
    // PC Engine, girano dentro avvio()). Solo da adesso l'AUTOFIRE della MAPPA
    // PULSANTI vale: nei menu un pulsante a raffica tenuto si ripremeva da solo
    // e apriva la voce dopo. Il riavvio all'uscita dal gioco lo rispegne.
    pan_autofire_in_gioco(true);
}

void loop()
{
    // tutto gira nel task "pce"; qui non serve fare nulla
    vTaskDelay(pdMS_TO_TICKS(1000));
}

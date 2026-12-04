#pragma once
// ============================================================================
// nes_giochi.h — i giochi NES della console: cosa c'e' sulla SD, e le tre cose
// che NON si possono ricavare dal file .nes.
//
// ⛔⛔ PERCHE' UNA TABELLA E NON L'INTESTAZIONE DEL FILE
// L'intestazione iNES (16 byte) dice mapper, dimensioni e mirroring, e quelli
// si leggono da li'. Ma NON dice in modo affidabile:
//
//   1. LA REGIONE (NTSC o PAL). Il bit 0 del byte 9 esiste, ed e' sbagliato o
//      a zero in quasi tutti i dump in circolazione. Sbagliarla non e' un
//      dettaglio: un gioco PAL fatto girare col tempo NTSC va il **20% piu'
//      veloce, con la musica piu' acuta** — e' la stessa famiglia di difetto
//      gia' pagata su Goindol e Pang ([[feedback_multi_step_emulation]]).
//   2. SE SERVE IL SALVATAGGIO. Il bit 1 del byte 6 c'e', ma qui serve anche
//      sapere DOVE scriverlo, e comunque questa console si riavvia a ogni
//      uscita (`esp_restart()`), quindi senza scriverlo su SD il salvataggio
//      di Kirby sparisce a ogni spegnimento.
//   3. IL TITOLO da mostrare nel menu.
//
// ⭐ Il CRC32 non e' ornamento: e' il controllo che il dump sulla SD sia quello
//    giusto, come gia' fa `supxevs.cpp:356` sui suoi tre file. Un dump di un
//    altro set, o troncato, darebbe grafica sbagliata o schermo nero **senza
//    nessun avviso** ([[feedback_set_rom_sbagliato_e_alias]]).
//    ⚠️ E' il CRC di PRG+CHR, cioe' del file **SENZA i 16 byte** di
//    intestazione. Calcolato qui sui file veri dello zip, non copiato da un
//    database.
//
// ⚠️ Se il CRC non corrisponde il gioco parte LO STESSO, con un avviso: un
//    dump di una revisione diversa e' legittimo. A non essere negoziabile e'
//    la REGIONE, che in quel caso si prende dal nome del file.
// ============================================================================
#include <stdint.h>

typedef struct {
    const char *file;     // nome del .nes dentro /sdcard/nes/
    const char *titolo;   // come compare nel menu
    const char *cover;    // .scr della copertina, oppure nullptr
    uint32_t    crc32;    // di PRG+CHR, senza i 16 byte di intestazione
    uint8_t     pal;      // 1 = PAL (50 Hz, 312 righe), 0 = NTSC (60 Hz, 262)
    uint8_t     sram;     // 1 = ha la batteria: il salvataggio va scritto su SD
} nes_gioco_t;

// ⭐ Ordine ALFABETICO, come le altre liste di questa console (arcade_menu.cpp).
// ⚠️ L'ordine si puo' cambiare senza paura: il menu passa a `nes_start()`
//    l'INDICE di questa tabella e nessuno lo conserva altrove (il segno di
//    rientro dice solo «torna alla lista NES», non quale gioco).
static const nes_gioco_t NES_GIOCHI[] = {
    // ⭐⭐ CASTLEVANIA e CONTRA (21/09) sono i primi due **mapper 2 (UxROM)**
    //    della lista, e portano dentro un caso che i quattro Mario/Kirby non
    //    avevano: **CHR RAM**. `CHR 0K` non vuol dire «senza grafica» — vuol
    //    dire che la cartuccia non ha ROM di caratteri e il gioco se li scrive
    //    da solo in 8 KB di RAM. E' un percorso diverso dentro la PPU, per
    //    questo sono stati provati nel banco prima di consegnarli.
    // Castlevania e' EUROPEO (PAL, 50 Hz), Contra AMERICANO (NTSC, 60).
    { "Castlevania (Europe).nes",           "CASTLEVANIA",
      nullptr,                              0xA93527E2, 1, 0 },

    { "Contra (USA).nes",                   "CONTRA",
      nullptr,                              0xF6035030, 0, 0 },

    // Kirby's Adventure — il gioco NES su licenza piu' grande che esista:
    // 512K PRG + 256K CHR = 768 KB, tutti in PSRAM. MMC3 (TKROM).
    // ⛔ HA LA BATTERIA: senza scrivere la SRAM su SD, i salvataggi si perdono
    //    a ogni uscita dal gioco, perche' qui si esce con esp_restart().
    { "Kirby's Adventure (Europe).nes",     "KIRBY'S ADVENTURE",
      nullptr,                              0x2C088DC5, 1, 1 },

    // Super Mario Bros. — NROM: 32K PRG + 8K CHR, niente banchi, niente IRQ.
    // E' il caso piu' semplice possibile: se non gira questo, non gira niente.
    { "Super Mario Bros. (Europe) (Rev A).nes", "SUPER MARIO BROS.",
      nullptr             ,                0x9A2DB086, 1, 0 },

    // Super Mario Bros. 2 — MMC3, 128K + 128K, mirroring comandato dal mapper.
    // ⚠️ La revisione europea NON ha la batteria (quella americana TSROM si').
    { "Super Mario Bros. 2 (Europe).nes",   "SUPER MARIO BROS. 2",
      nullptr              ,               0xE94E883D, 1, 0 },

    // Super Mario Bros. 3 — MMC3, 256K + 128K. ⭐ L'UNICO NTSC dei quattro:
    // e' il dump GIAPPONESE. E' anche il motivo per cui la regione doveva
    // diventare una scelta a tempo di esecuzione e non un #ifdef.
    { "Super Mario Bros. 3 (Japan) (Rev A).nes", "SUPER MARIO BROS. 3",
      nullptr              ,               0x52E2B5E0, 0, 0 },
};

#define NES_GIOCHI_N ((int)(sizeof(NES_GIOCHI) / sizeof(NES_GIOCHI[0])))

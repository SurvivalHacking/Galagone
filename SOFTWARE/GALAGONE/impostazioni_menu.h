#pragma once
// ============================================================================
// Voce 8 del menu di avvio: "IMPOSTAZIONI".
// Regolazioni che valgono per il mobile, non per un gioco:
//   1. SENSIBILITA' della manopola EC11 (ec11_mcp.cpp), livello 1..10;
//   2. BLUETOOTH GAMEPAD acceso/spento (input_bt.cpp) — spegne il PONTE verso
//      il C6, cioe' il cabinato smette di ascoltare il pad e si comanda dalla
//      plancia del mobile. ⛔ Ha effetto dal riavvio (che qui e' l'uscita dal
//      menu): il perche' — un lock-out vero — sta scritto in `input_bt.h`.
//   3. LUMINOSITA' SCHERMO (luminosita.cpp), livello 1..10;
//   4. TEST PLANCIA — ⭐ non una regolazione ma un'AZIONE: si apre con FUOCO e
//      mostra in tempo reale joystick, pulsanti e spinner del mobile; si chiude
//      tenendo START ~1 s. Serve a vedere se un comando arriva davvero al
//      firmware **e da DOVE** arriva: verde = dalla PLANCIA (MCP23017), ambra =
//      solo dal gamepad BLE. Su questa console i due ingressi finiscono in OR
//      nella stessa maschera (`input_bt.cpp`), quindi senza quella distinzione
//      un test direbbe «il tasto funziona» anche con la plancia morta
//      ([[feedback_tasto_esiste_ma_non_arriva]]).
//      L'anteprima offline delle due schermate:
//        `_verify_gfx/mk_impostazioni_prev.py`   (il menu, 4 voci)
//        `_verify_gfx/mk_test_plancia_prev.py`   (la schermata di prova)
//      ⚠️ Le funzioni della schermata hanno il prefisso `tp_`, lo stesso di
//      Time Pilot (`timeplt.cpp`): non c'e' conflitto perche' sono tutte
//      `static` e i nomi non si ripetono, ma va saputo prima di renderne una
//      globale ([[feedback_prefisso_macro_collide_con_enum]]).
//   5. FILE MANAGER WIFI (12/10/2026) — seconda AZIONE, portata dallo
//      SPINNERINO PLUS: il C6 accende la rete "CABINATONE" (password
//      "cabinatone") e su http://192.168.4.1 si caricano/scaricano i file della
//      microSD. Tutto in `wifi_fm.cpp`; si chiude tenendo START ~1 s.
//      ⛔ Serve il firmware NUOVO sul C6 (C6_BLE_Bridge_V2 + P4_C6_Programmer).
//   6. MAPPA PULSANTI (17/10/2026) — terza AZIONE: i cinque pulsanti FISICI
//      della plancia (COIN START A B X) si assegnano alle funzioni COIN, START,
//      A, B, X, Y o X+Y. ⛔ Solo la plancia: il gamepad BLE non cambia.
//      COIN, START e A non spariscono mai (si scambiano di posto). Regole e
//      salvataggio in `ec11_mcp.cpp`; si chiude tenendo START ~1 s.
//      Anteprima: `_verify_gfx/mk_mappa_pulsanti_prev.py`.
//   7. MODALITA' FIERA (17/10/2026) — interruttore come il BLUETOOTH: accesa,
//      dopo 30 s fermi nel menu di avvio o nelle liste GIOCHI ARCADE / SHOOT'EM
//      UP parte un gioco a caso di quelle due liste, 2 minuti l'uno (30 s
//      dall'ultimo tasto se qualcuno gioca). Tutto in `fiera.cpp`.
//   9. INFO (27/10/2026) — quarta AZIONE, come quella dello SPINNERINO PLUS
//      NUOVO MENU: versione del software (SW_VERSIONE / SW_DATA qui sotto) e
//      autori del progetto. FUOCO o START tornano all'elenco.
//      (La LINGUA, 23/10/2026, e' la voce 0, messa in cima.)
//
// ⭐ E' modellata sul `SettingsMenu` di SPINNERINO PLUS (boot_menu.cpp:693):
// una riga per voce, slider a 10 celle, livello 1..10 con 5 = neutro, SINISTRA
// e DESTRA cambiano il valore. Cambiano solo il disegno (li' e' a strisce in
// coordinate portrait, qui e' un framebuffer 1024x600) e il fatto che il
// salvataggio e' IMMEDIATO invece che alla pressione di START — che e' la
// convenzione di CALIBRAZIONE DISPLAY su questa console, dove le voci «si
// salvano da sole: non c'e' una voce SALVA da ricordarsi di premere»
// (schermo.cpp:334). Due menu della stessa console non devono chiedere gesti
// diversi per la stessa cosa.
//
// Esce con `esp_restart()`, come tutti gli altri sottomenu: si torna al menu di
// avvio. Non arma nessun rientro — da qui non si lancia nessun gioco.
// ============================================================================

// ============================================================================
// VERSIONE SOFTWARE mostrata nella schermata INFO (27/10/2026).
// ⛔ Va ALZATA A MANO a ogni modifica del codice (+0.1), con la data del giorno:
// __DATE__ non basta, l'IDE non ricompila i file non toccati e la data
// resterebbe quella vecchia.
// ============================================================================
#define SW_VERSIONE  "1.1"
#define SW_DATA      "04/11/2026"

void impostazioni_menu_start(void);

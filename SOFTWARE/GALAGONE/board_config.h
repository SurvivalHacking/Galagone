#pragma once
// ============================================================================
// CABINATONE — GUITION JC1060P470C-I-W-Y
//   ESP32-P4 (dual RISC-V 360MHz, 32MB PSRAM, 16MB Flash) + ESP32-C6 (SDIO)
//   Display 7" MIPI-DSI 1024x600, driver JD9165
//   Touch GT911 (I2C)  ·  Audio ES8311 + ampli (I2S)
//   Emulatore: PC Engine / TurboGrafx-16 (core pce-go, fork HuExpress)
// Pin dal driver ufficiale Guition (pins_config.h del demo Arduino).
// ============================================================================

// --- Display (gestito interamente dal driver jd9165_lcd) ---
#define LCD_H_RES        1024
#define LCD_V_RES        600
// ⭐ -1 = riconoscimento automatico della variante di pannello (vedi
//    esp_lcd_jd9165.h). Mettere 27 o 0 per forzare a mano il pin di reset.
#define PIN_LCD_RST      -1
#define PIN_LCD_BL       23      // backlight (il driver lo pilota da solo)

// --- Audio ES8311 (I2S) — FASE 1b, non ancora usato ---
#define I2C_SDA          7
#define I2C_SCL          8
#define ES8311_I2C_ADDR  0x18
#define I2S_MCLK         13
#define I2S_BCLK         12
#define I2S_LRCK         10
#define I2S_DOUT         9
#define I2S_DIN          48
// enable ampli (HIGH = ON). Pin ambiguo sul GUITION: fonte board dice 11, BSP P4 dice 20.
// Li piloto ENTRAMBI HIGH: quello giusto accende l'ampli, l'altro e' innocuo.
#define PA_EN            11
#define PA_EN_ALT        20

// --- Touch GT911 (input, FASE 1c) ---
#define TP_I2C_SDA       7
#define TP_I2C_SCL       8
#define TP_RST           22
#define TP_INT           21

// --- microSD (SDMMC 4-bit, slot 0, pin IO-MUX; VDD via LDO interno canale 4) ---
#define SD_ENABLE        1
#define SD_CLK           43
#define SD_CMD           44
#define SD_D0            39
#define SD_D1            40
#define SD_D2            41
#define SD_D3            42
#define SD_LDO_CHAN      4       // LDO on-chip che alimenta la card (3.3V)

// --- SCHERMO MOTORIZZATO: 28BYJ-48 + ULN2003 (schermo.cpp) ------------------
//   Gira il pannello di 90 gradi in senso ANTIORARIO per i giochi verticali.
//   ULN2003 IN1..IN4 sui GPIO 1..4 in sequenza; microswitch di finecorsa sul
//   GPIO 5 (micro H) e sul GPIO 47 (micro V) con il contatto **NC verso GND**
//   (a riposo il pin legge BASSO; premuto, il contatto si apre e il pull-up
//   interno lo porta ALTO).
//   ⚠️ Nessuno di questi e' un pin di strapping del P4 (quelli sono 34..38) e
//   nessuno e' usato altrove in questo firmware: display, audio, touch, SD e
//   ponte C6 stanno tutti sopra il 7.
//   ⚠️ Alimentare il ULN2003 con un 5V SEPARATO: lo spunto del motore
//   (200-300 mA) sulla stessa rete del P4 puo' farlo resettare per brownout.
#define SCHERMO_ENABLE   1
#define SCHERMO_IN1      1
#define SCHERMO_IN2      2
#define SCHERMO_IN3      3
#define SCHERMO_IN4      4
#define SCHERMO_HOME_PIN 5       // MICRO H (orizzontale), a DESTRA
// ⭐ 18/11/2026 SECONDO MICROSWITCH (ingranaggio «CAMME2»): MICRO V (verticale),
// SOTTO. Stesso cablaggio del micro H: contatto **NC verso GND**, pull-up interno.
// ⚠️ NON il GPIO 33: e' la RX dal C6 (gamepad Bluetooth e programmatore C6).
#define SCHERMO_V_PIN    47
// ⛔⛔⛔ LIVELLO DEL PIN CON LA LEVETTA PREMUTA DAL LOBO. Con l'ingranaggio
// vecchio (tacche) il micro H stava LIBERO in orizzontale (contatto chiuso, LOW).
// Con CAMME2 e' il contrario: ogni micro e' PREMUTO dalla sua mezzaluna di 137°
// dall'estremo IN POI (estremo o oltre) e libero in mezzo alla corsa.
// Contatto NC: premuto -> si APRE -> il pull-up porta il pin ALTO.
// ⭐ Vantaggio del NC: un filo staccato si legge «premuto», cioe' FERMO — e un
// filo staccato con l'altro micro premuto da' «H+V insieme» = errore, non una corsa.
// ⚠️ Se la riga di stato del menu CALIBRAZIONE mostra il contrario del tester
// (es. in orizzontale «MICRO H CHIUSO»), i micro sono cablati sul contatto NA:
// si mette LOW qui e si ricompila.
#define SCHERMO_PREMUTO_LIVELLO  HIGH
// Velocita' e verso: due numeri fissi, non ci sono voci di menu per cambiarli.
// ⚠️ Se «VAI IN ORIZZONTALE» porta il pannello in verticale e viceversa, il
// verso e' invertito: si mette 1 qui e si ricompila. Non e' una taratura, e'
// come sono cablate le quattro bobine.
// ⭐ 25/10/2026 utente: di fabbrica VELOCITA' 10 e VERSO INVERTITO. Valgono solo
// se la NVS "schermo" e' vuota: la scelta salvata dal menu vince sempre.
#define SCHERMO_STEP_US  900     // microsecondi per mezzo passo (= livello 10, era 2000)
#define SCHERMO_VERSO_INV 1      // 1 = inverte il verso di rotazione (era 0)

// ============================================================================
// OPZIONI EMULATORE / RENDER
// ============================================================================
// --- Gamepad Bluetooth via bridge UART dal C6 (sorgente SPINNERINO PLUS) ---
//   Richiede: C6 flashato con C6_BLE_Bridge/ + filo C6 TXD(GPIO16)/RXD(GPIO17) -> BT_RX_PIN
#define BT_ENABLE        1
#define BT_RX_PIN        33      // P4 GPIO che riceve dal C6 (filo: C6 TXD -> P4 GPIO33)
#define BT_TX_PIN        32      // P4 GPIO che trasmette al C6 (filo: P4 GPIO32 -> C6 RXD)
#define BT_BAUD          115200

#define AUDIO_ENABLE     1       // audio ES8311 (generato sul core emu, non-bloccante)
#define SCREEN_ROT       0       // rotazione ORARIA dell'immagine: 0 / 90 / 180 / 270
                                 //   (una sola manopola: se serve un altro quarto di
                                 //    giro, metti 0/90/180/270 e basta)
#define PCE_SAMPLERATE   32000   // = clock I2S (ES8311 tarato a 32kHz stereo)

// ROM PC Engine incorporata in flash (generata da pce_to_header.py)
//   array: rtype_rom[]  lunghezza: rtype_rom_len
#define ROM_HEADER       "rtype_rom.h"
#define ROM_ARRAY        rtype_rom
#define ROM_ARRAY_LEN    rtype_rom_len

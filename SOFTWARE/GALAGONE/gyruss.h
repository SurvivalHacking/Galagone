#pragma once
// ============================================================================
// Gyruss (Konami 1983) — CABINATONE, FASE 1: involucro + ROM + percorso video.
//
// Portato dal sorgente di SPINNERINO PLUS (machines/gyruss), dove il gioco gira
// gia' completo e TARATO (drums i8039, velocita', mix audio). Li' pero' il video
// esce su un ST7789 SPI a strisce di 8 righe; qui si disegna il framebuffer
// intero e lo scala il PPA, come Black Tiger e Out Run.
//
// ⭐ SCHERMO VERTICALE, ma SENZA rotazione: il framebuffer nativo `gyr_full` e'
//    gia' 224x256 verticale (la trasposizione che fa SPINNERINO in render_row
//    serviva solo al suo pannello quadrato). Quindi al PPA basta la SCALA.
//    Parametri verificati offline contro i controlli di ppa_srm.c (IDF 5.5):
//      224x256 --scala 2,0 x 2,3125--> 448x592, centrato a (288, 4) su 1024x600
//      rapporto 448/592 = 0,757 ~ 3:4, cioe' il 4:3 del monitor montato ruotato.
//
// FASE 1 = questo file NON emula ancora nulla: verifica che le ROM siano
// linkate e integre e che la catena framebuffer->PPA->pannello sia giusta.
// Le quattro CPU (Z80 main, M6809 sub, Z80 audio, i8039 drums) e i cinque
// AY-3-8910 arrivano nelle fasi 2 e 3.
//
// START tenuto 3s = torna al menu boot (esp_restart), come gli altri moduli.
// ============================================================================
void gyruss_start(void);

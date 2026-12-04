// ============================================================================
// menu.cpp — MENU BOOT "CABINATONE" stile FUTURISTICO (landscape 1024x600)
//
//   Layout:
//     - TITOLO grande NEON in alto (nome gioco al centro della ruota)
//     - SINISTRA/CENTRO : grande cornice con lo screenshot del gioco
//                         (SD /art/<nome>.scr; placeholder al 1o avvio)
//     - DESTRA          : RUOTA a ventaglio curvo di card neon che GIRA
//                         (animazione con easing quando cambi gioco)
//     - BASSO           : barra legenda tasti
//
//   Font "futuristico": glifi 8x8 resi in CORSIVO (shear) con BAGLIORE neon.
//   Tutto renderizzato in un buffer PSRAM full-screen e mandato al pannello.
// ============================================================================
#include <Arduino.h>
#include <string.h>
#include <math.h>
#include "esp_heap_caps.h"

#include "board_config.h"
#include "jd9165_lcd.h"
#include "input_bt.h"
#include "menu_volume.h"    // il volume si regola anche nei menu
#include "font8x8.h"
#include "ble_icona.h"    // spia BLUETOOTH in alto a destra
#include "menu.h"
#include "sd_rom.h"
#include "lingua.h"       // TR(): scritte in italiano / inglese

extern jd9165_lcd lcd;   // oggetto display (definito nel .ino)

#define MW LCD_H_RES      // 1024
#define MH LCD_V_RES      // 600

// bit gamepad (bt_raw_buttons)
#define G_UP    0x04
#define G_DOWN  0x08
#define G_FIRE  0x10
#define G_START 0x20

// costruzione RGB565 da componenti 8 bit
#define RGB(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))

// colori neon di sistema
#define NEON_CYAN  RGB(0, 220, 255)
#define NEON_DIM   RGB(0, 110, 170)
#define NEON_GOLD  RGB(255, 210, 40)

static uint16_t *mbuf = nullptr;
static uint16_t *g_bg = nullptr;   // sfondo da SD (/menubg.scr), nullptr = gradiente

// ---------------------------------------------------------- primitive base
static void mrect(int x, int y, int w, int h, uint16_t c)
{
    for (int py = y; py < y + h; py++) {
        if (py < 0 || py >= MH) continue;
        uint16_t *r = mbuf + py * MW;
        for (int px = x; px < x + w; px++)
            if (px >= 0 && px < MW) r[px] = c;
    }
}

static uint16_t mix(uint16_t c, uint16_t d, int a)
{
    int r  = (c >> 11) & 31, g  = (c >> 5) & 63, b  = c & 31;
    int r2 = (d >> 11) & 31, g2 = (d >> 5) & 63, b2 = d & 31;
    r += (r2 - r) * a / 255; g += (g2 - g) * a / 255; b += (b2 - b) * a / 255;
    return (uint16_t)((r << 11) | (g << 5) | b);
}
#define LIGHTEN(c, a) mix((c), 0xFFFF, (a))
#define DARKEN(c, a)  mix((c), 0x0000, (a))

// rettangolo con angoli arrotondati (raggio r)
static void mround(int x, int y, int w, int h, int r, uint16_t c)
{
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    for (int py = y; py < y + h; py++) {
        if (py < 0 || py >= MH) continue;
        int dy = 0;
        if (py < y + r)            dy = (y + r) - py;
        else if (py >= y + h - r)  dy = py - (y + h - 1 - r);
        int cut = 0;
        if (dy > 0) {
            int rr = r * r - dy * dy;
            cut = (rr <= 0) ? r : (r - (int)sqrtf((float)rr));
        }
        uint16_t *row = mbuf + py * MW;
        for (int px = x + cut; px < x + w - cut; px++)
            if (px >= 0 && px < MW) row[px] = c;
    }
}

// rettangolo arrotondato con GRADIENTE verticale (ctop in alto -> cbot in basso)
static void mround_grad(int x, int y, int w, int h, int r, uint16_t ctop, uint16_t cbot)
{
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    for (int py = y; py < y + h; py++) {
        if (py < 0 || py >= MH) continue;
        int t = (h > 1) ? (py - y) * 255 / (h - 1) : 0;
        uint16_t c = mix(ctop, cbot, t);
        int dy = 0;
        if (py < y + r)            dy = (y + r) - py;
        else if (py >= y + h - r)  dy = py - (y + h - 1 - r);
        int cut = 0;
        if (dy > 0) { int rr = r * r - dy * dy; cut = (rr <= 0) ? r : (r - (int)sqrtf((float)rr)); }
        uint16_t *row = mbuf + py * MW;
        for (int px = x + cut; px < x + w - cut; px++)
            if (px >= 0 && px < MW) row[px] = c;
    }
}

// ------------------------------------------------------------ FONT NEON
// glifo 8x8 reso in corsivo (shear) — 'sh' = pixel di scorrimento tra base e cima
static void mchar_s(int x, int y, char ch, uint16_t col, int scale, int sh)
{
    if (ch < 32 || ch > 126) ch = ' ';
    const uint8_t *g = FONT8X8[ch - 32];
    for (int row = 0; row < 8; row++) {
        int slant = sh * (7 - row) / 7;          // cima spostata a destra
        uint8_t bits = g[row];
        for (int cx = 0; cx < 8; cx++) {
            if (!(bits & (1 << cx))) continue;
            for (int dy = 0; dy < scale; dy++) {
                int py = y + row * scale + dy;
                if (py < 0 || py >= MH) continue;
                uint16_t *r = mbuf + py * MW;
                for (int dx = 0; dx < scale; dx++) {
                    int px = x + cx * scale + dx + slant;
                    if (px >= 0 && px < MW) r[px] = col;
                }
            }
        }
    }
}

static void mtext_s(int x, int y, const char *s, uint16_t col, int scale, int sh)
{
    for (; *s; s++) { mchar_s(x, y, *s, col, scale, sh); x += 8 * scale; }
}

static int twidth(const char *s, int scale) { return (int)strlen(s) * 8 * scale; }

// testo NEON: alone colorato + nucleo brillante, in corsivo
static void mtext_neon(int x, int y, const char *s, uint16_t glow, uint16_t core, int scale, int sh)
{
    for (int oy = -2; oy <= 2; oy++)
        for (int ox = -2; ox <= 2; ox++) {
            if (ox * ox + oy * oy > 5 || (!ox && !oy)) continue;   // alone ~circolare
            mtext_s(x + ox, y + oy, s, glow, scale, sh);
        }
    mtext_s(x, y, s, core, scale, sh);
}

// testo con semplice ombra (per etichette piccole)
static void mtext_sh(int x, int y, const char *s, uint16_t col, uint16_t oc, int scale, int sh)
{
    mtext_s(x + 1, y + 2, s, oc, scale, sh);
    mtext_s(x, y, s, col, scale, sh);
}

// hash deterministico (FNV-1a): da qui derivano i colori di ogni card
static uint32_t hstr(const char *s)
{
    uint32_t h = 2166136261u;
    for (; *s; s++) { h ^= (uint8_t)*s; h *= 16777619u; }
    return h;
}

static int wrapi(long i, int n) { i %= n; if (i < 0) i += n; return (int)i; }

// palette neon vivace per le card
static const uint16_t PAL[16] = {
    RGB(255,  60,  90), RGB(255, 140,  30), RGB(255, 220,  40), RGB(150, 230,  50),
    RGB( 50, 230, 130), RGB( 40, 230, 230), RGB( 60, 160, 255), RGB(120, 110, 255),
    RGB(190,  90, 255), RGB(255,  80, 200), RGB(255, 100, 120), RGB( 90, 230, 200),
    RGB(255, 170,  60), RGB( 80, 200, 255), RGB(210, 240,  70), RGB(120, 150, 255),
};

// ------------------------------------------------------------------ LOGO
// Font BITMAP custom 8x14 "futuristico": lettere GROSSE (tratto 2px) con gli
// angoli SMUSSATI (bevel) in alto e in basso. Alone neon cyan + nucleo bianco.
// La 'O' e' resa piu' grande. Glifi = 14 righe di 8 char ('#'/'.').
static const char *LG_C[14] = {
    ".#####..", "#######.", "##......", "##......", "##......", "##......",
    "##......", "##......", "##......", "##......", "##......", "##......",
    "#######.", ".#####.." };
static const char *LG_A[14] = {
    "..###...", ".#####..", "##...##.", "##...##.", "##...##.", "#######.",
    "#######.", "##...##.", "##...##.", "##...##.", "##...##.", "##...##.",
    "##...##.", "##...##." };
static const char *LG_B[14] = {
    "#####...", "######..", "##...##.", "##...##.", "##...##.", "######..",
    "######..", "##...##.", "##...##.", "##...##.", "##...##.", "##...##.",
    "######..", "#####..." };
static const char *LG_I[14] = {
    ".#####..", "#######.", "..###...", "..###...", "..###...", "..###...",
    "..###...", "..###...", "..###...", "..###...", "..###...", "..###...",
    "#######.", ".#####.." };
static const char *LG_N[14] = {
    "##...##.", "###..##.", "####.##.", "####.##.", "##.####.", "##.####.",
    "##..###.", "##..###.", "##...##.", "##...##.", "##...##.", "##...##.",
    "##...##.", "##...##." };
static const char *LG_O[14] = {
    ".#####..", "#######.", "##...##.", "##...##.", "##...##.", "##...##.",
    "##...##.", "##...##.", "##...##.", "##...##.", "##...##.", "##...##.",
    "#######.", ".#####.." };
static const char *LG_T[14] = {
    ".#####..", "#######.", "..###...", "..###...", "..###...", "..###...",
    "..###...", "..###...", "..###...", "..###...", "..###...", "..###...",
    "..###...", "..###..." };
static const char *LG_E[14] = {
    ".#####..", "#######.", "##......", "##......", "##......", "######..",
    "######..", "##......", "##......", "##......", "##......", "##......",
    "#######.", ".#####.." };

static const char *const *logo_glyph(char ch)
{
    switch (ch) {
        case 'C': return LG_C; case 'A': return LG_A; case 'B': return LG_B;
        case 'I': return LG_I; case 'N': return LG_N; case 'O': return LG_O;
        case 'T': return LG_T; case 'E': return LG_E; default: return nullptr;
    }
}

static void logo_glyph_draw(int x, int y, char ch, uint16_t col, int scale)
{
    const char *const *g = logo_glyph(ch);
    if (!g) return;
    for (int row = 0; row < 14; row++) {
        const char *rw = g[row];
        for (int c = 0; c < 8; c++) {
            if (rw[c] != '#') continue;
            for (int dy = 0; dy < scale; dy++) {
                int py = y + row * scale + dy;
                if (py < 0 || py >= MH) continue;
                uint16_t *r = mbuf + py * MW;
                for (int dx = 0; dx < scale; dx++) {
                    int px = x + c * scale + dx;
                    if (px >= 0 && px < MW) r[px] = col;
                }
            }
        }
    }
}

static int draw_logo(int x, int y, int base, int big)
{
    const char *t = "CABINATONE";
    int cyc = y + 14 * big / 2;               // linea centrale (riferita alla 'O')
    int cx = x;
    for (const char *p = t; *p; p++) {
        int sc = (*p == 'O') ? big : base;
        int gy = cyc - 14 * sc / 2;           // centrata verticalmente
        for (int oy = -2; oy <= 2; oy++)      // alone neon
            for (int ox = -2; ox <= 2; ox++) {
                if (ox * ox + oy * oy > 5 || (!ox && !oy)) continue;
                logo_glyph_draw(cx + ox, gy + oy, *p, NEON_CYAN, sc);
            }
        logo_glyph_draw(cx, gy, *p, 0xFFFF, sc);
        cx += 8 * sc + 1;
    }
    return cx;
}

// ---------------------------------------------------------- sfondo
static void bg(void)
{
    if (g_bg) {
        memcpy(mbuf, g_bg, (size_t)MW * MH * 2);       // foto di sfondo (gia' scurita)
    } else {
        for (int y = 0; y < MH; y++) {                 // fallback: gradiente
            int t = y * 255 / MH;
            uint16_t c = RGB( 8 + 12 * (255 - t) / 255,
                             10 + 16 * (255 - t) / 255,
                             26 + 44 * (255 - t) / 255);
            uint16_t *row = mbuf + y * MW;
            for (int x = 0; x < MW; x++) row[x] = c;
        }
    }
    // "brackets" neon agli angoli (cornice futuristica)
    const int L = 34, T = 3;
    mrect(6, 6, L, T, NEON_DIM);          mrect(6, 6, T, L, NEON_DIM);
    mrect(MW - 6 - L, 6, L, T, NEON_DIM); mrect(MW - 6 - T, 6, T, L, NEON_DIM);
    mrect(6, MH - 9, L, T, NEON_DIM);     mrect(6, MH - 6 - L, T, L, NEON_DIM);
    mrect(MW - 6 - L, MH - 9, L, T, NEON_DIM); mrect(MW - 6 - T, MH - 6 - L, T, L, NEON_DIM);
}

// ------------------------------------------------------- screenshot centrale
static void blit_fit(int fx, int fy, int fw, int fh, const uint16_t *img, int iw, int ih)
{
    float s = fminf((float)fw / iw, (float)fh / ih);
    int ow = (int)(iw * s), oh = (int)(ih * s);
    if (ow < 1 || oh < 1) return;
    int ox = fx + (fw - ow) / 2, oy = fy + (fh - oh) / 2;
    for (int y = 0; y < oh; y++) {
        int dy = oy + y;
        if (dy < 0 || dy >= MH) continue;
        int sy = y * ih / oh;
        const uint16_t *sr = img + (size_t)sy * iw;
        uint16_t *dr = mbuf + dy * MW;
        for (int x = 0; x < ow; x++) {
            int dx = ox + x;
            if (dx >= 0 && dx < MW) dr[dx] = sr[x * iw / ow];
        }
    }
}

static void draw_screen_frame(int fx, int fy, int fw, int fh,
                              const uint16_t *img, int iw, int ih)
{
    // bezel scuro con bordo NEON cyan
    mround(fx - 12, fy - 12, fw + 24, fh + 24, 16, RGB(14, 18, 30));
    mround(fx - 8,  fy - 8,  fw + 16, fh + 16, 12, NEON_DIM);
    mround(fx - 5,  fy - 5,  fw + 10, fh + 10, 10, NEON_CYAN);
    mround(fx - 2,  fy - 2,  fw + 4,  fh + 4,   8, RGB(6, 8, 14));
    mrect(fx, fy, fw, fh, 0x0000);
    if (img && iw > 0 && ih > 0) {
        blit_fit(fx, fy, fw, fh, img, iw, ih);
    } else {
        // placeholder: griglia tech + testo neon
        for (int y = 0; y < fh; y += 6)  mrect(fx, fy + y, fw, 1, RGB(14, 26, 40));
        for (int x = 0; x < fw; x += 32) mrect(fx + x, fy, 1, fh, RGB(14, 26, 40));
        const char *a = TR("NESSUNA FOTO", "NO PICTURE");
        // ⛔ diceva «COIN 2s IN GIOCO»: COIN 2s e' il VOLUME. La foto e' X 4 s.
        const char *b = TR("X 4s IN GIOCO", "X 4s IN GAME");
        mtext_neon(fx + (fw - twidth(a, 3)) / 2, fy + fh / 2 - 34, a, NEON_DIM, NEON_CYAN, 3, 5);
        mtext_neon(fx + (fw - twidth(b, 3)) / 2, fy + fh / 2 + 4,  b, NEON_DIM, NEON_CYAN, 3, 5);
    }
    // riflesso diagonale in alto a sinistra
    for (int y = 0; y < fh / 3; y++) {
        int dy = fy + y;
        if (dy < 0 || dy >= MH) continue;
        uint16_t *dr = mbuf + dy * MW;
        int wlim = (fh / 3 - y);
        for (int x = 0; x < wlim && x < fw; x++)
            if (fx + x < MW) dr[fx + x] = LIGHTEN(dr[fx + x], 22);
    }
}

// disegna una riga di testo card (neon se selezionata, con ombra altrimenti)
static void card_line(int tx, int ty, const char *s, int sc, int sh, bool sel, uint16_t base)
{
    if (sel) mtext_neon(tx, ty, s, base, 0xFFFF, sc, sh);
    else     mtext_sh(tx, ty, s, LIGHTEN(base, 160), RGB(0, 0, 0), sc, sh);
}

// Scrive il nome del gioco INTERO dentro la card (box bx..+bw, centrato su cy):
// prova sc2 1 riga -> sc2 2 righe -> sc1 1 riga -> sc1 2 righe, per farci stare tutto.
static void draw_card_text(const char *name, int bx, int cy, int bw, int bh, bool sel, uint16_t base)
{
    char up[40];
    int n = (int)strlen(name); if (n > 38) n = 38;
    for (int i = 0; i < n; i++) { char c = name[i]; up[i] = (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }
    up[n] = 0;

    // spezzatura allo spazio piu' vicino al centro (per l'eventuale 2 righe)
    int mid = n / 2, best = -1;
    for (int i = 0; i < n; i++)
        if (up[i] == ' ' && (best < 0 || abs(i - mid) < abs(best - mid))) best = i;
    char l1[40], l2[40];
    if (best > 0) { memcpy(l1, up, best); l1[best] = 0; strcpy(l2, up + best + 1); }
    else          { memcpy(l1, up, mid);  l1[mid]  = 0; strcpy(l2, up + mid); }

    for (int sc = 2; sc >= 1; sc--) {
        int sh = sc * 2, lh = 8 * sc;
        if (twidth(up, sc) + sh <= bw) {                                  // 1 riga
            card_line(bx + (bw - twidth(up, sc)) / 2 - sh / 2, cy - lh / 2, up, sc, sh, sel, base);
            return;
        }
        if (bh >= 2 * lh + 4 && twidth(l1, sc) + sh <= bw && twidth(l2, sc) + sh <= bw) {  // 2 righe
            card_line(bx + (bw - twidth(l1, sc)) / 2 - sh / 2, cy - lh - 1, l1, sc, sh, sel, base);
            card_line(bx + (bw - twidth(l2, sc)) / 2 - sh / 2, cy + 1,      l2, sc, sh, sel, base);
            return;
        }
    }
    // fallback estremo: sc1 2 righe comunque
    card_line(bx + (bw - twidth(l1, 1)) / 2 - 1, cy - 9, l1, 1, 2, sel, base);
    card_line(bx + (bw - twidth(l2, 1)) / 2 - 1, cy + 1, l2, 1, 2, sel, base);
}

// ------------------------------------------------------------ card ruota
static void draw_card(int cx, int cy, int w, int h, const char *name, bool sel)
{
    uint16_t base = PAL[hstr(name) & 15];
    uint16_t neon = sel ? LIGHTEN(base, 90) : LIGHTEN(base, 20);
    int x = cx - w / 2, y = cy - h / 2, r = h / 4;

    if (sel) {                                                    // alone neon esterno
        mround(x - 7, y - 7, w + 14, h + 14, r + 6, DARKEN(base, 130));
        mround(x - 3, y - 3, w + 6,  h + 6,  r + 3, DARKEN(base, 70));
    }
    mround(x + 4, y + 6, w, h, r, RGB(0, 0, 0));                  // ombra netta
    mround(x, y, w, h, r, neon);                                  // bordo neon esterno
    mround(x + 2, y + 2, w - 4, h - 4, r - 1, RGB(4, 6, 12));     // stacco scuro
    mround_grad(x + 3, y + 3, w - 6, h - 6, r - 1,                // pannello con gradiente
                DARKEN(base, 120), RGB(8, 10, 18));
    mrect(x + 8, y + 4, w - 16, 1, LIGHTEN(base, 150));           // riga luce in alto

    draw_card_text(name, x + 10, cy, w - 20, h - 8, sel, base);   // nome INTERO, adattato
}

// interpolazione lineare dimensione card in base alla distanza |d| (0..4)
static const int KW[6] = { 256, 226, 190, 152, 120, 120 };
static const int KH[6] = {  74,  60,  48,  40,  32,  32 };
static int lerpK(const int *K, float ad)
{
    if (ad < 0) ad = 0;
    if (ad > 4) ad = 4;
    int i = (int)ad; float f = ad - i;
    return (int)(K[i] + (K[i + 1] - K[i]) * f + 0.5f);
}

// ------------------------------------------------------ titolo (1 o 2 righe)
// Disegna il nome del gioco INTERO nel riquadro (areaX..+areaW, areaY..+areaH),
// centrato: prova su 1 riga alla scala piu' grande che ci sta; se troppo lungo
// va a capo su 2 righe (spezza allo spazio piu' vicino al centro).
#define TITLE_SC 5                                     // dimensione FISSA (uguale per tutti)
static void draw_title(const char *name, int areaX, int areaY, int areaW, int areaH)
{
    char up[40];
    int n = (int)strlen(name); if (n > 38) n = 38;
    for (int i = 0; i < n; i++) { char c = name[i]; up[i] = (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }
    up[n] = 0;
    const int s = TITLE_SC, sh = s * 2, lh = 8 * s;
    const int maxW = areaW - 24;

    if (twidth(up, s) <= maxW) {                        // 1 riga
        int tx = areaX + (areaW - twidth(up, s)) / 2 - sh / 2;
        int ty = areaY + (areaH - lh) / 2;
        mtext_neon(tx, ty, up, NEON_CYAN, 0xFFFF, s, sh);
        return;
    }

    // 2 righe (STESSA scala): spezza allo spazio piu' vicino al centro
    int mid = n / 2, best = -1;
    for (int i = 0; i < n; i++)
        if (up[i] == ' ' && (best < 0 || abs(i - mid) < abs(best - mid))) best = i;
    char l1[40], l2[40];
    if (best > 0) { memcpy(l1, up, best); l1[best] = 0; strcpy(l2, up + best + 1); }
    else          { memcpy(l1, up, mid);  l1[mid]  = 0; strcpy(l2, up + mid); }

    int totH = 2 * lh + 8, y0 = areaY + (areaH - totH) / 2;
    mtext_neon(areaX + (areaW - twidth(l1, s)) / 2 - sh / 2, y0,           l1, NEON_CYAN, 0xFFFF, s, sh);
    mtext_neon(areaX + (areaW - twidth(l2, s)) / 2 - sh / 2, y0 + lh + 8,  l2, NEON_CYAN, 0xFFFF, s, sh);
}

// ------------------------------------------------------------------ scena
// posf = posizione (frazionaria) della ruota. La card centrata sull'arco e'
// quella con distanza ~0; il titolo/screenshot seguono round(posf).
static void draw(const RomEntry *games, int count, float posf,
                 const uint16_t *img, int iw, int ih)
{
    bg();

    long base  = lroundf(posf);
    int  shown = wrapi(base, count);

    // (logo "CABINATONE / PC ENGINE" rimosso su richiesta: c'e' gia' lo sfondo)

    // --- titolo NEON (nome gioco INTERO, scala fissa, 1 o 2 righe) sopra lo screenshot ---
    draw_title(games[shown].name, 0, 82, 700, 94);

    // --- screenshot grande a sinistra/centro ---
    draw_screen_frame(52, 188, 596, 346, img, iw, ih);

    // --- ruota a ventaglio curvo a destra (posizione continua = spin) ---
    const float CX = 1310.0f, CY = 300.0f, R = 520.0f, ASTEP = 0.27f;
    // ordine di disegno: dal piu' esterno al centro (la centrale finisce sopra)
    static const int order[9] = { -4, 4, -3, 3, -2, 2, -1, 1, 0 };
    for (int oi = 0; oi < 9; oi++) {
        int  o  = order[oi];
        long iu = base + o;
        int  gi = wrapi(iu, count);
        float d  = (float)iu - posf;         // distanza frazionaria dal centro
        float ad = fabsf(d);
        if (ad > 4.2f) continue;
        float a  = d * ASTEP;
        int cx = (int)(CX - R * cosf(a));
        int cy = (int)(CY + R * sinf(a));
        draw_card(cx, cy, lerpK(KW, ad), lerpK(KH, ad), games[gi].name, ad < 0.5f);
    }

    // --- barra legenda in basso ---
    mrect(0, 560, MW, 40, RGB(6, 8, 16));
    mrect(0, 557, MW, 2, NEON_DIM);
    mrect(0, 559, MW, 1, NEON_CYAN);
    // ⛔ 23/10/2026: diceva «START: GIOCA  SELECT+START: MENU IN GIOCO», due cose
    //    false. Il ciclo qui sotto lancia con FIRE e torna al menu di avvio con
    //    START, e un menu in gioco NON esiste (in gioco START da solo 3 s torna
    //    al menu: `bt_menu_combo()`, input_bt.cpp; SELECT+START arriva al gioco
    //    come SELECT+RUN e basta).
    const char *foot = TR("SU/GIU: SCEGLI     FIRE: GIOCA     START: MENU",
                          "UP/DOWN: SELECT     FIRE: PLAY     START: MENU");
    mtext_s((MW - twidth(foot, 2)) / 2, 563, foot, RGB(140, 200, 230), 2, 0);
    // 14/11/2026: come si fa la foto copertina. Dalla PLANCIA e' X tenuto
    // SHOT_HOLD_MS (4 s, input_bt.cpp); la richiesta la consuma solo pce_glue,
    // quindi vale IN GIOCO. ⛔ Non citare L2 del pad (scelta utente 24/10).
    const char *foto = TR("IN GIOCO: TIENI PREMUTO X 4 SECONDI = FOTO COPERTINA",
                          "IN GAME: HOLD X FOR 4 SECONDS = COVER PHOTO");
    mtext_s((MW - twidth(foto, 2)) / 2, 582, foto, RGB(230, 200, 120), 2, 0);

    // spia BLUETOOTH, come in tutte le altre schermate del mobile.
    // ⚠️ Prezzo dichiarato, l'unico del progetto: qui in alto a destra passa la
    // RUOTA delle card. A ruota ferma la card piu' esterna arriva a x=959 e
    // l'icona parte da x=960 — non si toccano; DURANTE lo spin, per una frazione
    // di giro, quella card sale fino a ~x=970 e l'icona le copre una decina di
    // pixel dell'angolo. E' una card che in quell'istante e' gia' per meta'
    // fuori dallo schermo (y da -14 a 32), quindi si e' preferito questo alla
    // sola schermata senza spia.
    ble_icona_disegna(mbuf, MW, MH);
    lcd.lcd_draw_bitmap(0, 0, MW, MH, mbuf);
}

// ------------------------------------------------------ caricamento art
static uint16_t *g_img = nullptr;
static int g_iw = 0, g_ih = 0;

static void load_art(const RomEntry *games, int sel)
{
    if (g_img) { heap_caps_free(g_img); g_img = nullptr; }
    g_iw = g_ih = 0;
    g_img = art_load(games[sel].name, &g_iw, &g_ih);   // nullptr = placeholder
}

// ================================================================== run
int menu_run(const RomEntry *games, int count)
{
    if (count <= 0) return 0;
    mbuf = (uint16_t *)heap_caps_malloc((size_t)MW * MH * 2, MALLOC_CAP_SPIRAM);
    if (!mbuf) return 0;   // niente RAM: avvia il primo

    // sfondo da SD (opzionale): /menubg.scr, scurito (top/bottom di piu') per leggibilita'
    int bw = 0, bh = 0;
    g_bg = sd_load_scr("/sdcard/menubg.scr", &bw, &bh);
    if (g_bg && (bw != MW || bh != MH)) { heap_caps_free(g_bg); g_bg = nullptr; }
    if (g_bg) {
        for (int y = 0; y < MH; y++) {
            int dk = (y < 178) ? 135 : (y > 545 ? 120 : 70);
            uint16_t *row = g_bg + y * MW;
            for (int x = 0; x < MW; x++) row[x] = DARKEN(row[x], dk);
        }
    }

    long  target = 0;      // selezione bersaglio (contatore, wrap via modulo)
    float posf   = 0.0f;   // posizione animata della ruota
    int   loaded = -1;
    g_img = nullptr; g_iw = g_ih = 0;

    uint8_t prev = 0;
    uint32_t rep = 0, idle0 = millis();
    bool need = true;
    bool indietro = false;            // START premuto -> si torna al menu di avvio
    for (;;) {
        uint8_t b = bt_raw_buttons();
        uint32_t now = millis();
        // COIN tenuto 2 s = VOLUME: barra a schermo e giro saltato (menu_volume.h).
        // ⛔ Qui serve DI PIU' che nelle altre liste: si leggono i tasti GREZZI,
        // che in modo volume NON mascherano SU/GIU' — senza questa riga la ruota
        // girava mentre si alzava il volume. `idle0` si rinfresca perche' i 60 s
        // senza input non lancino un gioco mentre l'utente regola.
        if (menu_volume(false)) { prev = b; idle0 = now; delay(16); continue; }
        bool up = b & G_UP, down = b & G_DOWN;

        if (up || down) {
            if (!(prev & (G_UP | G_DOWN)) || (now - rep) >= 170) {
                rep = now; idle0 = now;
                if (up)   target--;
                if (down) target++;
            }
        }

        // animazione: la ruota insegue 'target' con easing -> effetto spin
        float dd = (float)target - posf;
        if (fabsf(dd) > 0.002f) {
            posf += dd * 0.30f;
            if (fabsf((float)target - posf) < 0.02f) posf = (float)target;
            need = true;
        }

        // carica lo screenshot solo quando la ruota si e' fermata (no thrash SD)
        int sel = wrapi(target, count);
        if (fabsf((float)target - posf) < 0.02f && loaded != sel) {
            load_art(games, sel);
            loaded = sel;
            need = true;
        }

        if (need) { draw(games, count, posf, g_img, g_iw, g_ih); need = false; }

        // ⭐ FIRE conferma, START torna al MENU DI AVVIO — le stesse due regole
        // delle liste ARCADE, NEO GEO e SHOOT'EM UP. Prima confermavano
        // entrambi; da qui in poi START ha il significato che ha ovunque.
        const bool fi = (b & G_FIRE)  != 0, pfi = (prev & G_FIRE)  != 0;
        const bool st = (b & G_START) != 0, pst = (prev & G_START) != 0;
        if (fi && !pfi) break;                          // conferma
        if (st && !pst) { indietro = true; break; }     // -> menu di avvio
        if (b) idle0 = now;
        if ((now - idle0) > 60000) break;   // 60s senza input -> avvia il selezionato

        prev = b;
        delay(16);
    }

    if (g_img) { heap_caps_free(g_img); g_img = nullptr; }
    if (g_bg)  { heap_caps_free(g_bg);  g_bg  = nullptr; }
    heap_caps_free(mbuf);
    mbuf = nullptr;
    // ⚠️ -1 = «torna al menu di avvio». Il chiamante DEVE controllarlo prima di
    //    usarlo come indice.
    return indietro ? -1 : wrapi(target, count);
}

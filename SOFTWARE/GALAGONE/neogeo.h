#ifndef NEOGEO_H
#define NEOGEO_H

// ============================================================================
// NEO GEO (SNK, 1990) su CABINATONE — seconda voce del menu boot.
// ROM e BIOS NON sono nel firmware: stanno su SD in /neogeo/, prodotti offline
// da romconv_neogeo.py (sprite gia' convertiti nel formato veloce .ctile).
// Crea il suo task e ritorna, come gli altri moduli.
// ============================================================================

void neogeo_start(void);    // Metal Slug   (26,25 MB, tutto in PSRAM)
void neogeo2_start(void);   // Metal Slug 2 (43,25 MB: gli sprite restano su SD)
void aof2_start(void);      // Art of Fighting 2 (23,28 MB, tutto in PSRAM)
void sonicwi2_start(void);  // Sonic Wings 2 / Aero Fighters 2 (13,27 MB)
void mslug3_start(void);    // Metal Slug 3 (90,13 MB: sprite E campioni su SD)
void mslug4_start(void);    // Metal Slug 4 (69,72 MB: sprite E campioni su SD)
void mslug5_start(void);    // Metal Slug 5 (88,75 MB: sprite E campioni su SD, NEO-PVC)
void blazstar_start(void);  // Blazing Star (43,31 MB: gli sprite restano su SD)
void pbobblen_start(void);  // Puzzle Bobble (9,76 MB, il piu' leggero: tutto in PSRAM)
void mslugx_start(void);    // Metal Slug X (63,34 MB: sprite E campioni su SD, prot. ALTERA)
void mslug3b6_start(void);  // "Metal Slug 6" (85,75 MB: bootleg di Metal Slug 3, set mslug3b6)
void viewpoin_start(void);  // View Point (11,26 MB, tutto in PSRAM)

#endif // NEOGEO_H

#ifndef _MCS51_H_
#define _MCS51_H_
// ============================================================================
// MCS-51 (Intel 8051 / 8751) — core per CABINATONE.
//
// Scritto per l'**MCU 8751 di GOLDEN AXE** (Sega System 16B, 317-123A), dove
// non e' un accessorio: e' il chip che **programma la mappa di memoria del
// 68000** attraverso i registri del mappatore 315-5195, e che la **cambia
// mentre il gioco gira** ([[goldnaxe_cabinatone_port]]).
//
// ⚠️ NON confondere con `cpus/i8048` (MCS-48, usato da Shinobi e Gyruss): stessa
// famiglia di nome, istruzioni completamente diverse.
//
// COSA C'E' DENTRO
//   - i 256 opcode, banchi di registri, indirizzamento a BIT, DA A, MUL/DIV;
//   - RAM interna 256 byte + SFR separati (l'8751 ha 256 byte di RAM, e sopra
//     0x7F l'indirizzamento DIRETTO va agli SFR mentre quello INDIRETTO va alla
//     RAM: sono due spazi diversi che condividono i numeri);
//   - timer 0 e 1 nei modi 0/1/2 (il programma di Golden Axe usa il timer 1);
//   - interrupt INT0/INT1/T0/T1 con le due priorita';
//   - bus esterno (MOVX) e porte, via callback del chiamante.
//
// CONVENZIONE DEI TEMPI: `mcs51_run(n)` esegue almeno `n` CICLI MACCHINA (un
// ciclo macchina = 12 colpi di clock) e ritorna quanti ne ha eseguiti davvero.
// ============================================================================
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// ---- bit del PSW -----------------------------------------------------------
#define MCS51_CY 0x80
#define MCS51_AC 0x40
#define MCS51_F0 0x20
#define MCS51_RS1 0x10
#define MCS51_RS0 0x08
#define MCS51_OV 0x04
#define MCS51_P  0x01

// ---- indirizzi degli SFR usati ---------------------------------------------
#define SFR_P0   0x80
#define SFR_SP   0x81
#define SFR_DPL  0x82
#define SFR_DPH  0x83
#define SFR_PCON 0x87
#define SFR_TCON 0x88
#define SFR_TMOD 0x89
#define SFR_TL0  0x8A
#define SFR_TL1  0x8B
#define SFR_TH0  0x8C
#define SFR_TH1  0x8D
#define SFR_P1   0x90
#define SFR_SCON 0x98
#define SFR_SBUF 0x99
#define SFR_P2   0xA0
#define SFR_IE   0xA8
#define SFR_P3   0xB0
#define SFR_IP   0xB8
#define SFR_PSW  0xD0
#define SFR_ACC  0xE0
#define SFR_B    0xF0

// ---- callback verso il mondo esterno ---------------------------------------
// `movx_*` = bus dati esterno. ⚠️ Su Golden Axe l'MCU lo usa SOLO a 8 bit
// (`MOVX @Ri`), e il mappatore risponde su 0x00-0x1F: l'indirizzo arriva
// completo (16 bit) e il chiamante lo maschera come crede.
typedef uint8_t (*mcs51_rd_fn)(uint16_t addr);
typedef void    (*mcs51_wr_fn)(uint16_t addr, uint8_t val);
// porte: `in` legge il piedino (di solito AND col latch), `out` notifica il latch
typedef uint8_t (*mcs51_pin_fn)(int port);
typedef void    (*mcs51_pout_fn)(int port, uint8_t val);

typedef struct {
    // --- stato architetturale ---
    uint8_t  ram[256];        // RAM interna (indirizzamento INDIRETTO su 0x80-0xFF)
    uint8_t  sfr[128];        // SFR 0x80-0xFF (indirizzamento DIRETTO)
    uint16_t pc;
    int32_t  cicli;           // cicli macchina eseguiti nella fetta corrente

    const uint8_t *rom;       // memoria PROGRAMMA
    uint32_t rom_mask;

    // --- callback ---
    mcs51_rd_fn   movx_r;
    mcs51_wr_fn   movx_w;
    mcs51_pin_fn  port_r;
    mcs51_pout_fn port_w;

    // --- interrupt ---
    uint8_t  int0_line, int1_line;   // livello sui piedini (1 = attivo)
    uint8_t  int0_prec, int1_prec;   // livello precedente (per il fronte)
    uint8_t  in_irq;                 // 0 = nessuno, 1 = bassa prio, 2 = alta
    uint8_t  fermo;                  // idle/power-down (PCON)
} mcs51_t;

// Azzera tutto e mette il PC a 0. `rom` e' la memoria programma (4 KB per
// l'8751), `rom_size` deve essere una potenza di due.
void    mcs51_reset(mcs51_t *c, const uint8_t *rom, uint32_t rom_size);

// Esegue almeno `cicli` cicli macchina; ritorna quanti ne ha fatti.
int     mcs51_run(mcs51_t *c, int cicli);

// Piedini di interrupt esterni. Su Golden Axe **INT0 = il vblank dello schermo**.
void    mcs51_set_int0(mcs51_t *c, int alto);
void    mcs51_set_int1(mcs51_t *c, int alto);

#ifdef __cplusplus
}
#endif
#endif

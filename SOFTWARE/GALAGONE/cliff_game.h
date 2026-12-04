#pragma once
// ============================================================================
// cliff_game.h — Motore CLIFF HANGER (macchina a stati, niente ROM).
//   Trascrizione della logica di DirkSimple data/games/cliff/game.lua (zlib,
//   Ryan C. Gordon): tick_game / kill_player / tick_death_scene /
//   tick_scene_start / game_over. Dati in cliff_scenes.h (gen_cliff_scenes.py).
//   Il motore ragiona in FOTOGRAMMI DEL DISCO (29,97 fps) e chiede al player:
//     ch_cb_seek(ms)  -> riproduci dal tempo `ms` del FILE video
//     ch_cb_halt()    -> ferma il disco (schermo/testo, orologio riparte da 0)
//   VERSIONE LEGGERA: l'attract e' il solo filmato del disco in loop; niente
//   logo animato, crediti, classifica, inserimento nome, «continua?».
// ============================================================================
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// bit di ingresso (stessi valori delle maschere CM_* di cliff_scenes.h)
#define CHI_UP     0x01
#define CHI_DOWN   0x02
#define CHI_LEFT   0x04
#define CHI_RIGHT  0x08
#define CHI_HANDS  0x10
#define CHI_FEET   0x20
#define CHI_START  0x40

typedef struct {
    uint8_t pressed;          // CHI_*: fronte di salita in questo giro
} ch_inputs_t;

// schermate di testo (al posto del video) che il player deve disegnare
enum { CH_SCR_NONE = 0, CH_SCR_START, CH_SCR_FAIL, CH_SCR_GAMEOVER, CH_SCR_WON };

enum { CH_SND_ACCEPT = 0 };

// --- callback fornite dal player (cliff.cpp) ---
void ch_cb_seek(int32_t file_ms);
void ch_cb_halt(void);
void ch_cb_sound(int snd);

// --- API del motore ---
// alloca lo stato (false = niente RAM). Va chiamata PER PRIMA: lo stato del motore
// custodisce anche il puntatore del player (ch_game_user), cosi' fra i due moduli
// c'e' UN solo puntatore di globali.
bool  ch_game_init(void);
void  ch_game_set_user(void *p);
void *ch_game_user(void);
// difficolta': lives = vite iniziali; grace_frames = tolleranza in fondo a ogni
// finestra (0 = come il cabinato; FACILE la allunga). Riparte dall'attract.
// infinite = la morte non toglie vite (FACILE, 25/10/2026: come SPACE ACE e DL).
void  ch_game_config(int lives, int grace_frames, bool infinite);
// ticks_ms = ms dall'ultimo seek (fermo finche' il video non e' pronto) o dall'ultimo halt
void ch_game_tick(uint32_t ticks_ms, const ch_inputs_t *in);

int  ch_game_in_attract(void);
int  ch_game_gameover(void);      // 1 = ultima partita persa (scoreboard: GAME OVER)
int  ch_game_score(void);
int  ch_game_lives(void);
int  ch_game_screen(void);        // CH_SCR_*
int  ch_game_fail_hint(void);     // in CH_SCR_FAIL: CM_* della mossa giusta da scrivere (0 = «YOU'VE BLOWN IT»)
int  ch_game_hint(void);          // aiuto: CM_* della mossa da fare ORA (0 = nessuno)
int  ch_game_halted(void);        // 1 = disco fermo

#ifdef __cplusplus
}
#endif

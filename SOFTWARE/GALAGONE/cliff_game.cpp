// ============================================================================
// cliff_game.cpp — Motore CLIFF HANGER. Trascrizione di DirkSimple
//   data/games/cliff/game.lua (zlib, Ryan C. Gordon). I nomi delle funzioni e
//   dei campi sono quelli del lua, cosi' si confronta riga per riga.
//
//   Lo stato sta in UNA struct allocata a runtime (un puntatore di globali):
//   tutti i giochi stanno nello stesso binario e ogni byte di .bss lo pagano
//   anche gli altri ([[feedback_pce_lento_globali_soglia_vram]]).
//
//   Cosa NON c'e' rispetto al lua (VERSIONE LEGGERA, scelta dell'utente):
//   - attract: niente logo/crediti/classifica/istruzioni, solo il filmato del
//     disco 6..1546 in loop (lo stato 2 del lua);
//   - game over: niente «continua?» (allow_buy_in) ne' inserimento iniziali;
//     restano le schermate «YOUR GAME IS NOW OVER» e «CONGRATULATIONS» con i
//     loro TEMPI, poi si torna all'attract.
//   Le schermate di testo (inizio scena, «YOU'VE BLOWN IT») restano perche'
//   scandiscono la partita (2 s ciascuna); le disegna il player col suo font.
// ============================================================================
#include <string.h>
#include "esp_heap_caps.h"
#include "cliff_game.h"
#include "cliff_scenes.h"

// ------- cvar del lua (default di DirkSimple) -------
#define SHOW_HANGING_SCENE     0     // false: l'impiccagione dopo ogni morte non si vede
#define SHOW_SHOULD_HAVE_HINT  3     // «SHOULD HAVE ...» dopo 3 errori di fila sulla stessa mossa
// aiuto a schermo: compare quando la finestra si APRE, non prima. Un tasto premuto
// prima della finestra il lua lo IGNORA (move_was_made si guarda solo da start_frame):
// con un anticipo, chi preme appena vede il simbolo perderebbe la mossa e morirebbe.
#define HINT_LEAD_FRAMES       0

typedef struct {
    int      starting_lives;
    bool     infinite_lives;         // FACILE (25/10/2026): la morte non toglie vite
    bool     accepted;               // accepted_input ~= nil
    int      attract_mode_state;
    int      death_mode_state;
    int      scene_start_state;
    int32_t  scene_start_tick_offset;
    int      game_over_state;        // 0 / 1 vinto (congratulazioni) / 5 game over
    bool     last_game_lost;
    int      lives_left;
    int32_t  current_score;
    int      last_failed_scene, last_failed_sequence, failures_in_a_row;
    bool     halted;                 // last_seek == -1
    int32_t  seek_frame;             // fotogramma del disco dell'ultimo seek
    int      current_scene_num;      // 1-based, 0 = nessuna
    int      current_sequence_num;   // 1-based, 0 = nessuna
    int32_t  current_scene_ticks;
    int64_t  fx;                     // laserdisc_frame * 100000 (intero, niente float)
    int      screen;                 // CH_SCR_* da disegnare (LETTO dal task video, altro core)
    int      scr_next;               // quella che si sta decidendo in questo tick: si
                                     // pubblica in `screen` una volta sola, a fine tick,
                                     // o il video vedrebbe lo zero intermedio (sfarfallio)
    int      fail_hint;
    // Fotogrammi di TOLLERANZA in fondo a ogni finestra (solo FACILE). Il DIP «move
    // time» della ROM (tabelle L0B67/L0CE8) puo' solo STRINGERE le finestre: 0 = il
    // valore piu' largo del cabinato = NORMALE. Il margine minimo fra l'ultima mossa e
    // la fine della sua scena e' 76 fotogrammi (The Getaway): non lo raggiunge mai.
    int      end_grace;
    void    *user;                   // stato del player (cliff.cpp): niente secondo globale
} ch_state_t;

static ch_state_t *S = nullptr;      // l'UNICO globale del motore

// ---------------------------------------------------------------- utilita'
static inline const ch_scene_t *cur_scene(void)
{
    return (S->current_scene_num >= 1 && S->current_scene_num <= CH_N_SCENES)
           ? &CH_SCENES[S->current_scene_num - 1] : nullptr;
}
// scene_manager.current_sequence: nil se oltre l'ultima mossa della scena
static inline const ch_move_t *cur_sequence(void)
{
    const ch_scene_t *sc = cur_scene();
    if (!sc || S->current_sequence_num < 1 || S->current_sequence_num > sc->n_moves) return nullptr;
    return &CH_MOVES[sc->first_move + S->current_sequence_num - 1];
}
// laserdisc_frame >= f   (frame = seek_frame + ticks*29,97/1000, come DirkSimple.tick)
static inline bool frame_ge(int32_t f) { return !S->halted && S->fx >= (int64_t)f * 100000; }

// prima mossa (in ordine del lua) fra quelle della maschera premute ora
static inline bool move_was_made(const ch_inputs_t *in, uint8_t mask)
{
    return in && (in->pressed & mask) != 0;
}

static void seek_laserdisc_to(int32_t frame)
{
    S->halted = false;
    S->seek_frame = frame;
    // last_seek = laserdisc_frame_to_ms(frame - 6): il fotogramma 6 del disco e' il primo del file
    ch_cb_seek((int32_t)(((int64_t)(frame - 6) * 100000) / 2997));
}

static void halt_laserdisc(void)
{
    S->halted = true;
    ch_cb_halt();
}

static void setup_scene_manager(void)
{
    int sl = S->starting_lives, gr = S->end_grace;   // impostazioni: sopravvivono
    bool inf = S->infinite_lives;
    bool lost = S->last_game_lost;
    void *us = S->user;
    memset(S, 0, sizeof(*S));
    S->starting_lives = sl;
    S->infinite_lives = inf;
    S->end_grace = gr;
    S->user = us;
    S->last_game_lost = lost;
    S->lives_left = sl;
    S->halted = true;
}

// ---------------------------------------------------------------- scene
static void start_scene(int scenenum, int sequencenum)
{
    bool start_of_scene = (sequencenum == 0);
    if (start_of_scene) sequencenum = 1;
    S->current_scene_num    = scenenum;
    S->current_sequence_num = sequencenum;
    S->accepted = false;
    S->scene_start_state = start_of_scene ? 1 : 2;
}

static void start_game(void)
{
    setup_scene_manager();
    S->last_game_lost = false;
    halt_laserdisc();
    start_scene(1, 0);
}

// stato 2 del lua: il filmato dell'attract (fotogrammi 6..1546), qui in loop
static void start_attract_mode(void)
{
    setup_scene_manager();
    S->attract_mode_state = 2;
    seek_laserdisc_to(6);
}

static void tick_attract_mode(const ch_inputs_t *in)
{
    if (frame_ge(1546)) seek_laserdisc_to(6);          // ricomincia il giro
    if (in && (in->pressed & CHI_START)) start_game();
}

static void game_over(bool won)
{
    S->accepted = false;
    halt_laserdisc();                                  // fotogramma nero, tick a zero
    if (won) { S->game_over_state = 1; }
    else     { S->game_over_state = 5; S->last_game_lost = true; }
}

// ---------------------------------------------------------------- morte
static void kill_player(void)
{
    if (!S->infinite_lives) S->lives_left--;           // FACILE: vite infinite
    if (S->last_failed_scene == S->current_scene_num && S->last_failed_sequence == S->current_sequence_num) {
        S->failures_in_a_row++;
    } else {
        S->failures_in_a_row = 1;
        S->last_failed_scene = S->current_scene_num;
        S->last_failed_sequence = S->current_sequence_num;
    }
    S->death_mode_state = 1;
    halt_laserdisc();       // tick a zero; la morte parte dopo la scritta (tick_death_scene)
}

static void tick_death_scene(void)
{
    const ch_move_t *seq = cur_sequence();
    int32_t ticks = S->current_scene_ticks;
    if (S->death_mode_state == 1) {                    // «YOU'VE BLOWN IT»
        S->scr_next = CH_SCR_FAIL;
        S->fail_hint = 0;
        if (seq && seq->correct && SHOW_SHOULD_HAVE_HINT > 0 && S->failures_in_a_row >= SHOW_SHOULD_HAVE_HINT)
            S->fail_hint = seq->hint;                  // actions[1] del lua
        if (ticks >= 2000) {
            S->death_mode_state = 2;
            S->scr_next = CH_SCR_NONE;
            if (seq) seek_laserdisc_to(seq->death_start);
        }
    } else if (S->death_mode_state == 2) {             // spezzone della morte sul disco
        int32_t end_frame = seq ? seq->death_end : 0;
        if (!SHOW_HANGING_SCENE) end_frame -= 260;
        if (frame_ge(end_frame)) {
            S->death_mode_state = 0;
            if (S->lives_left == 0) {
                game_over(false);
            } else {
                // il lua NON ferma il disco qui: l'audio della morte suona sotto la schermata
                start_scene(S->current_scene_num, seq ? seq->restart : 1);
                S->scene_start_tick_offset = ticks;
            }
        }
    }
}

// ---------------------------------------------------------------- partita
static void tick_game(const ch_inputs_t *in)
{
    const ch_scene_t *sc = cur_scene();
    const ch_move_t *sequence = cur_sequence();

    // e' ora di passare alla sequenza successiva?
    if (sequence && frame_ge(sequence->end_frame + (sequence->correct ? S->end_grace : 0))) {
        if (!S->accepted && sequence->correct != 0) {  // non ha fatto niente: morto
            kill_player();
            return;
        }
        S->accepted = false;
        S->current_sequence_num++;
        sequence = cur_sequence();
    }

    // sequenza SENZA mossa (serve da punto di ripartenza): come la ROM (L0BA2 «No move,
    // so skip ahead» -> RET) si esce appena si apre, invece di tenerla fino all'end_frame
    // come il lua, che rubava tempo alla mossa dopo (scena 3: 13866-13906 vuota, poi
    // SINISTRA 13888-13918 -> restavano 0,4 s). Le 38 vuote hanno tutte incorrect = 0.
    while (sequence && sequence->correct == 0 && frame_ge(sequence->start_frame)) {
        S->current_sequence_num++;
        sequence = cur_sequence();
    }

    // siamo nella finestra delle mosse di questa sequenza?
    if (sequence && !S->accepted && frame_ge(sequence->start_frame)) {
        if (move_was_made(in, sequence->incorrect)) {
            kill_player();
            return;
        }
        if (sequence->correct != 0) {
            S->accepted = move_was_made(in, sequence->correct);
            if (S->accepted) {
                S->current_score += 5000;
                ch_cb_sound(CH_SND_ACCEPT);
                // ⛔ QUI ci si scosta da DirkSimple, e si segue la ROM del cabinato:
                // il lua tiene la sequenza fino al suo end_frame, ma nel listato
                // commentato di J. Kulczycki (jeffsromhack.com, cliffhangercode1.htm)
                // la mossa giusta fa GoodBeep + 5000 punti e poi `L0C1D: ... RET` ->
                // `DJNZ L0873`: si passa SUBITO alla mossa dopo, che aspetta la sua
                // start_frame (L0AED). Con il ritardo del lua le finestre che si
                // sovrappongono (es. scena 4: SU 22494-22524 e MANI 22500-22530)
                // lasciavano alla seconda mossa 6 fotogrammi = 0,2 s.
                S->accepted = false;
                S->current_sequence_num++;
            }
        }
    }

    // la scena intera e' finita?
    if (sc && frame_ge(sc->end_frame)) {
        S->current_score += 10000;
        if (S->current_scene_num >= CH_N_SCENES) {     // finite le scene: vinto!
            game_over(true);
        } else {
            halt_laserdisc();
            start_scene(S->current_scene_num + 1, 0);
        }
    }
}

static void tick_scene_start(void)
{
    int32_t ticks = S->current_scene_ticks - S->scene_start_tick_offset;
    S->scr_next = CH_SCR_START;
    if (ticks > 2000) {
        S->scr_next = CH_SCR_NONE;
        const ch_move_t *seq = cur_sequence();
        if (S->scene_start_state == 1 || !seq) seek_laserdisc_to(cur_scene()->start_frame);
        else                                   seek_laserdisc_to(seq->start_frame);
        S->scene_start_state = 0;
        S->scene_start_tick_offset = 0;
    }
}

static void tick_game_over(void)
{
    int32_t ticks = S->current_scene_ticks;
    if (S->game_over_state == 1) {                     // vinto: CONGRATULATIONS
        S->scr_next = CH_SCR_WON;
        if (ticks >= ((96 * 64) + (32 * 30)) + 2000) {
            halt_laserdisc();
            S->game_over_state = 5;                    // (3/4 classifica: non in questa versione)
        }
    } else if (S->game_over_state == 5) {              // YOUR GAME IS NOW OVER
        S->scr_next = CH_SCR_GAMEOVER;
        if (ticks >= (160 * 18) + 2000) {              // 18 = #game_over_flash_colors
            start_attract_mode();                      // (6 classifica: non in questa versione)
        }
    }
}

// ---------------------------------------------------------------- API
bool ch_game_init(void)
{
    if (!S) S = (ch_state_t *)heap_caps_calloc(1, sizeof(ch_state_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!S) S = (ch_state_t *)heap_caps_calloc(1, sizeof(ch_state_t), MALLOC_CAP_SPIRAM);
    if (!S) return false;
    ch_game_config(6, 0, false);                   // 6 = starting_lives del lua (massimo dei DIP)
    return true;
}

void  ch_game_set_user(void *p) { if (S) S->user = p; }
void *ch_game_user(void)        { return S ? S->user : nullptr; }

void ch_game_config(int lives, int grace_frames, bool infinite)
{
    if (!S) return;
    S->starting_lives = (lives > 0) ? lives : 6;
    S->end_grace      = (grace_frames > 0) ? grace_frames : 0;
    S->infinite_lives = infinite;
    S->last_game_lost = false;
    setup_scene_manager();                         // current_scene 0 -> il primo tick va in attract
}

void ch_game_tick(uint32_t ticks_ms, const ch_inputs_t *in)
{
    if (!S) return;
    S->current_scene_ticks = (int32_t)ticks_ms;
    S->fx = S->halted ? -1 : (int64_t)S->seek_frame * 100000 + (int64_t)ticks_ms * 2997;
    S->scr_next = CH_SCR_NONE;

    if (S->attract_mode_state != 0)      tick_attract_mode(in);
    else if (S->death_mode_state != 0)   tick_death_scene();
    else if (S->scene_start_state != 0)  tick_scene_start();
    else if (S->game_over_state != 0)    tick_game_over();
    else if (S->current_scene_num == 0)  start_attract_mode();
    else                                 tick_game(in);
    S->screen = S->scr_next;                       // UNA scrittura a 32 bit: il video la vede intera
}

int ch_game_in_attract(void) { return (!S || S->attract_mode_state != 0) ? 1 : 0; }
int ch_game_gameover(void)   { return (S && S->last_game_lost) ? 1 : 0; }
int ch_game_score(void)      { return S ? (int)S->current_score : 0; }
int ch_game_lives(void)      { return S ? S->lives_left : 0; }
int ch_game_screen(void)     { return S ? S->screen : CH_SCR_NONE; }
int ch_game_fail_hint(void)  { return S ? S->fail_hint : 0; }
int ch_game_halted(void)     { return S ? (S->halted ? 1 : 0) : 1; }

// Aiuto (solo FACILE): la mossa giusta della sequenza CORRENTE, da poco prima che
// la finestra si apra fino alla sua chiusura o alla mossa fatta. Solo la corrente:
// un tasto premuto mentre la sequenza prima e' ancora aperta (gia' riuscita) il
// lua lo IGNORA, quindi mostrare in anticipo la successiva farebbe sbagliare.
int ch_game_hint(void)
{
    if (!S || S->attract_mode_state || S->death_mode_state || S->scene_start_state ||
        S->game_over_state || S->current_scene_num == 0 || S->halted) return 0;
    const ch_move_t *seq = cur_sequence();
    if (!seq || !seq->correct || S->accepted) return 0;
    if (S->fx < (int64_t)(seq->start_frame - HINT_LEAD_FRAMES) * 100000) return 0;
    if (S->fx >= (int64_t)(seq->end_frame + S->end_grace) * 100000) return 0;
    return seq->hint;
}

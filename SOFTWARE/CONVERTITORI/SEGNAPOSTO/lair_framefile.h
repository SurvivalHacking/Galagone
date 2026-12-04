// SEGNAPOSTO: rigeneralo con prepara (manca la zip di questo gioco)
#pragma once
// ============================================================================
// lair_framefile.h — Mappa "frame laserdisc -> clip video" per Dragon's Lair
//
//   IDENTICO A DAPHNE: generato dal framefile UFFICIALE del DVD-ROM Dragon's Lair
//   (dl_ntsc.zip: framefile/dlcdrom.TXT). Prima colonna = frame laserdisc dove
//   INIZIA quel file .m2v; ogni file copre [ld_start, ld_start_successivo).
//   Il ROM cerca il frame laserdisc N -> si prende la voce con ld_start<=N e si
//   riproduce dal frame locale (N-ld_start). Include scene principali, varianti
//   "b" (reversed) e le morti "dN". NIENTE piu' assegnazioni indovinate.
//
//   NB: i clip devono stare su SD come /sdcard/dl/<clip>.mjpg + .idx + .pcm,
//   convertiti dai file DLCDROM omonimi (build_scenes.py per TUTTI i file).
//   ld_len e' informativo (dl_framefile_find usa solo ld_start).
// ============================================================================

typedef struct {
    int         ld_start;    // frame laserdisc dove inizia il clip (23.976fps)
    int         ld_len;      // ampiezza regione (informativa)
    const char *clip;        // file su SD: /sdcard/dl/<clip>.mjpg
} dl_frame_entry_t;

static const dl_frame_entry_t DL_FRAMEFILE[] = {0};

static const int DL_FRAMEFILE_N = (int)(sizeof(DL_FRAMEFILE) / sizeof(DL_FRAMEFILE[0]));

// Trova l'indice della voce che contiene 'ldframe' (o la piu' vicina sotto; -1
// se il frame e' prima della prima voce). Lista ordinata per ld_start.
static inline int dl_framefile_find(int ldframe)
{
    int best = -1;
    for (int i = 0; i < DL_FRAMEFILE_N; i++) {
        if (DL_FRAMEFILE[i].ld_start <= ldframe) best = i;
        else break;
    }
    return best;
}

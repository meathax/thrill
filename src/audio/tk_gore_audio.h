/*
 * tk_gore_audio.h — bounded cue queue and voice pool for Ultra Gore.
 *
 * Every sound is synthesised by this module at start-up; there are no sampled
 * or game-derived assets (see docs/GORE_AUDIO_PROVENANCE.md). post() is called
 * by the emulation thread, mix() by the PCM callback. mix() performs no file
 * access, allocation or locking.
 */
#ifndef TK_GORE_AUDIO_H
#define TK_GORE_AUDIO_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum TkGoreSound {
    TK_GORE_SND_IMPACT = 0, TK_GORE_SND_SPRAY, TK_GORE_SND_SPLASH_STONE, TK_GORE_SND_SPLASH_METAL,
    TK_GORE_SND_DRIP, TK_GORE_SND_STEP, TK_GORE_SND_SLIDE, TK_GORE_SND_CLOTH, TK_GORE_SND_CHAIN, TK_GORE_SND_STEAM,
    TK_GORE_SND_CRACK, TK_GORE_SND_RIP, TK_GORE_SND_PLOP,     /* bone, flesh tearing, an organ landing */
    TK_GORE_SND_COUNT
} TkGoreSound;

typedef struct TkGoreCue {
    uint64_t event;        /* committed ledger ID, 0 = surface sound          */
    uint32_t occurrence;
    uint8_t sound;         /* TkGoreSound                                     */
    int8_t slot;           /* victim, for reserved impact voices, or -1       */
    uint8_t bright;        /* 0 dull .. 255 bright, from the receiver         */
    uint8_t wet_tail;      /* 0 .. 255 reflected level for the arena          */
    uint32_t delay;        /* samples from the next block                     */
    float gain;            /* linear, distance already applied                */
    float pan;             /* -1 left .. +1 right                             */
} TkGoreCue;

typedef struct TkGoreAudioStats {
    uint64_t posted, duplicate, started, stolen, dropped, flushed, blocks_mixed;
    uint32_t active, peak;
    uint64_t cursor;       /* 44.1 kHz frames processed                       */
} TkGoreAudioStats;

#define TK_GORE_VOICES 32
#define TK_GORE_QUEUE 256

/* Synthesise the bank once. Returns 1 when ready. */
int  tk_gore_audio_init(void);
int  tk_gore_audio_ready(void);
/* 0 = duplicate or queue full. */
int  tk_gore_audio_post(const TkGoreCue *cue);
/* Silences everything, pending cues included, from the next block on. */
void tk_gore_audio_flush(void);
/* 1 while something will sound: lets callers keep their exact bypass. */
int  tk_gore_audio_busy(void);
/* Adds into interleaved stereo floats (full scale 32768). */
void tk_gore_audio_mix(float *stereo, uint32_t frames, float gain);
void tk_gore_audio_stats(TkGoreAudioStats *out);
/* Decoded bank access for tests: mono floats, about +-1. */
const float *tk_gore_audio_sample(int sound, int variation, uint32_t *frames);

#ifdef __cplusplus
}
#endif
#endif /* TK_GORE_AUDIO_H */

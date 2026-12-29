#include "tk_menu_sound.h"

#include <math.h>
#include <string.h>

#if defined(__has_include)
#if __has_include(<SDL3/SDL.h>)
#include <SDL3/SDL.h>
#define TK_MS_HAS_SDL3 1
#endif
#endif

#define RATE 48000.0f
#define LONGEST 24000u          /* half a second */
#define VOICES 6
#define TAU 6.2831853f

typedef struct { float pcm[LONGEST]; uint32_t frames; } Sample;
typedef struct { const Sample *s; double at; float rate, gain; } Voice;

static Sample g_bank[TK_MENU_SND_COUNT];
static bool g_ready;
static Voice g_voice[VOICES];
static float g_gain = 1, g_now = 1;             /* wanted; what the mixer has glided to */
static uint32_t g_rng = 0x5EED1998u;
static uint32_t g_played[TK_MENU_SND_COUNT];

/* --- the bank ------------------------------------------------------------- */
static float rnd(uint32_t *r) { *r ^= *r << 13; *r ^= *r >> 17; *r ^= *r << 5; return (float)(*r >> 8) * (1.0f / 8388608.0f) - 1.0f; }

typedef struct { float a, b; } Svf;             /* state-variable filter, band output */
static float band(Svf *f, float x, float hz, float q) {
    const float g = tanf(TAU / 2 * fminf(hz, 20000.0f) / RATE), k = 1.0f / q, a = 1.0f / (1.0f + g * (g + k));
    const float v1 = a * (f->a + g * (x - f->b)), v2 = f->b + g * v1;
    f->a = 2 * v1 - f->a; f->b = 2 * v2 - f->b;
    return v1 * k;
}
/* Iron struck: partials that belong to no chord, the high ones gone first. */
static void ring(float *o, float at, const float *hz, const float *decay, const float *gain, int n) {
    const uint32_t from = (uint32_t)(at * RATE);
    for (int p = 0; p < n; ++p)
        for (uint32_t i = from; i < LONGEST; ++i) {
            const float t = (float)(i - from) / RATE, e = expf(-t / decay[p]);
            if (e < .0006f) break;
            o[i] += gain[p] * e * fminf(1.0f, t * 3000.0f) * sinf(TAU * hz[p] * t + (float)p * 1.7f);
        }
}
static void hiss(float *o, uint32_t *r, float at, float hz0, float hz1, float q, float attack, float decay, float gain) {
    const uint32_t from = (uint32_t)(at * RATE);
    Svf f = {0, 0};
    for (uint32_t i = from; i < LONGEST; ++i) {
        const float t = (float)(i - from) / RATE, e = expf(-t / decay);
        if (e < .0006f) break;
        o[i] += gain * e * fminf(1.0f, t / attack) * band(&f, rnd(r), hz1 + (hz0 - hz1) * e, q);
    }
}
static void thump(float *o, float at, float hz0, float hz1, float drop, float decay, float gain) {
    const uint32_t from = (uint32_t)(at * RATE);
    float ph = 0;
    for (uint32_t i = from; i < LONGEST; ++i) {
        const float t = (float)(i - from) / RATE, e = expf(-t / decay);
        if (e < .0006f) break;
        ph += TAU * (hz1 + (hz0 - hz1) * expf(-t / drop)) / RATE;
        o[i] += gain * e * fminf(1.0f, t * 900.0f) * sinf(ph);
    }
}
/* Dull: what a wall of iron plates leaves of a bright sound. */
static void dull(float *o, float hz) {
    const float k = 1.0f - expf(-TAU * hz / RATE);
    float a = 0, b = 0;
    for (uint32_t i = 0; i < LONGEST; ++i) { a += k * (o[i] - a); b += k * (a - b); o[i] = b; }
}
static void finish(Sample *s, float seconds, float peak) {
    const uint32_t n = (uint32_t)(seconds * RATE), fade = (uint32_t)(.012f * RATE);
    float mean = 0, top = 0;
    s->frames = n < LONGEST ? n : LONGEST;
    for (uint32_t i = 0; i < s->frames; ++i) mean += s->pcm[i];
    mean /= (float)s->frames;
    for (uint32_t i = 0; i < s->frames; ++i) {
        float x = s->pcm[i] - mean;
        if (i < 24) x *= (float)i / 24.0f;                              /* no step at its start */
        if (s->frames - i <= fade) x *= (float)(s->frames - i - 1) / (float)fade;
        s->pcm[i] = x; top = fmaxf(top, fabsf(x));
    }
    for (uint32_t i = 0; i < s->frames; ++i) s->pcm[i] *= peak / fmaxf(top, 1e-6f);
}
static void build(void) {
    if (g_ready) return;
    uint32_t r = 0xC01DC0DEu;
    float *o;
    memset(g_bank, 0, sizeof g_bank);

    o = g_bank[TK_MENU_SND_MOVE].pcm;           /* a hook knocks against a plate */
    { const float hz[] = {587, 1391, 2243}, d[] = {.020f, .013f, .008f}, g[] = {.55f, .40f, .22f}; ring(o, 0, hz, d, g, 3); }
    hiss(o, &r, 0, 2100, 1500, 1.6f, .0004f, .0045f, 1.1f);
    dull(o, 3400);
    finish(&g_bank[TK_MENU_SND_MOVE], .09f, .26f);

    o = g_bank[TK_MENU_SND_CHANGE].pcm;         /* the pawl falls behind the next tooth */
    { const float hz[] = {1873, 3121, 4507}, d[] = {.007f, .006f, .004f}, g[] = {.35f, .42f, .25f}; ring(o, 0, hz, d, g, 3); }
    hiss(o, &r, 0, 3600, 2800, 2.2f, .0002f, .0028f, 1.5f);
    { const float hz[] = {1223, 2411}, d[] = {.014f, .009f}, g[] = {.50f, .34f}; ring(o, .017f, hz, d, g, 2); }
    hiss(o, &r, .017f, 2300, 1700, 1.8f, .0003f, .0040f, 1.3f);
    dull(o, 6800);
    finish(&g_bank[TK_MENU_SND_CHANGE], .10f, .30f);

    o = g_bank[TK_MENU_SND_ACCEPT].pcm;         /* a bolt goes home in an iron door */
    thump(o, 0, 128, 64, .030f, .085f, 1.15f);
    { const float hz[] = {293, 467, 811, 1277, 1949, 2843}, d[] = {.150f, .120f, .085f, .060f, .036f, .020f}, g[] = {.55f, .50f, .40f, .30f, .20f, .12f}; ring(o, 0, hz, d, g, 6); }
    hiss(o, &r, 0, 1500, 600, 1.1f, .0004f, .012f, 1.8f);
    { const float hz[] = {349, 1033, 2213}, d[] = {.070f, .036f, .016f}, g[] = {.26f, .22f, .12f}; ring(o, .058f, hz, d, g, 3); }
    hiss(o, &r, .058f, 1900, 1100, 1.4f, .0004f, .007f, .7f);
    dull(o, 5200);
    finish(&g_bank[TK_MENU_SND_ACCEPT], .45f, .50f);

    o = g_bank[TK_MENU_SND_BACK].pcm;           /* the hook is dragged off the plate */
    {
        Svf low = {0, 0}, high = {0, 0};
        float grain = 0, want = .5f;
        const uint32_t n = (uint32_t)(.17f * RATE);
        for (uint32_t i = 0; i < n; ++i) {
            const float t = (float)i / (float)n;
            if (i % 430 == 0) want = .30f + .70f * (.5f + .5f * rnd(&r));       /* it judders, 110 times a second */
            grain += (want - grain) * .012f;
            const float e = fminf(1.0f, t * 9.0f) * (1.0f - t) * (1.0f - t * .4f) * grain, x = rnd(&r);
            o[i] += e * (4.2f * band(&low, x, 1250.0f - 560.0f * t, 2.4f) + 2.0f * band(&high, x, 2900.0f - 1100.0f * t, 3.2f));
        }
    }
    { const float hz[] = {433, 1049}, d[] = {.026f, .014f}, g[] = {.34f, .18f}; ring(o, .135f, hz, d, g, 2); }
    dull(o, 4600);
    finish(&g_bank[TK_MENU_SND_BACK], .24f, .30f);

    o = g_bank[TK_MENU_SND_REFUSE].pcm;         /* a fist on a locked door */
    thump(o, 0, 104, 57, .022f, .052f, 1.0f);
    hiss(o, &r, 0, 420, 230, 1.0f, .0006f, .018f, 1.5f);
    { const float hz[] = {181, 307}, d[] = {.034f, .020f}, g[] = {.30f, .16f}; ring(o, 0, hz, d, g, 2); }
    dull(o, 1100);
    finish(&g_bank[TK_MENU_SND_REFUSE], .22f, .46f);
    g_ready = true;
}

/* --- playing --------------------------------------------------------------- */
static float g_cut;

static void start_voice(TkMenuSound id) {
    Voice *v = &g_voice[0];
    double least_left = 1e18;
    for (int i = 0; i < VOICES; ++i) {
        if (!g_voice[i].s) { v = &g_voice[i]; least_left = -1.0; break; }
        const double left = (double)g_voice[i].s->frames - g_voice[i].at;
        if (left < least_left) { least_left = left; v = &g_voice[i]; }   /* none free: fewest remaining frames */
    }
    if (v->s) {
        const uint32_t at = (uint32_t)v->at;
        if (at < v->s->frames) g_cut += v->gain * v->s->pcm[at];         /* de-click stolen voice */
    }
    v->s = &g_bank[id]; v->at = 0;
    /* A held button is no machine gun: every stroke falls a little differently. */
    v->rate = 1.0f + .035f * rnd(&g_rng);
    v->gain = 1.0f + .12f * rnd(&g_rng);
}
uint32_t tk_menu_sound_mix(float *out, uint32_t frames) {
    uint32_t left = 0;
    memset(out, 0, frames * sizeof(float));
    for (int i = 0; i < VOICES; ++i) {
        Voice *v = &g_voice[i];
        if (!v->s) continue;
        for (uint32_t f = 0; f < frames; ++f) {
            const uint32_t at = (uint32_t)v->at;
            if (at + 1 >= v->s->frames) { v->s = NULL; break; }
            const float k = (float)(v->at - at);
            out[f] += v->gain * (v->s->pcm[at] * (1 - k) + v->s->pcm[at + 1] * k);
            v->at += v->rate;
        }
        if (v->s) ++left;
    }
    for (uint32_t f = 0; f < frames; ++f) {
        if (g_cut != 0.0f) {
            out[f] += g_cut;
            g_cut *= .98f;
            if (fabsf(g_cut) < 1e-5f) g_cut = 0.0f;
        }
        const float diff = g_gain - g_now;
        g_now = fabsf(diff) < 1e-5f ? g_gain : g_now + diff * .004f;    /* the volume glides, no zipper */
        out[f] = fmaxf(-1.0f, fminf(1.0f, out[f] * g_now));
    }
    return left;
}
const float *tk_menu_sound_pcm(TkMenuSound id, uint32_t *frames) {
    build();
    if ((unsigned)id >= TK_MENU_SND_COUNT) { if (frames) *frames = 0; return NULL; }
    if (frames) *frames = g_bank[id].frames;
    return g_bank[id].pcm;
}
uint32_t tk_menu_sound_played(TkMenuSound id) { return (unsigned)id < TK_MENU_SND_COUNT ? g_played[id] : 0; }

#if defined(TK_MS_HAS_SDL3)
static SDL_AudioStream *g_stream;
static SDL_AudioDeviceID g_open_dev;
static SDL_AtomicInt g_sounding;
static bool g_closing, g_system;                /* the menu is closed; we started SDL's audio */
static uint64_t g_last_ns[TK_MENU_SND_COUNT];

static void SDLCALL feed(void *user, SDL_AudioStream *stream, int more, int total) {
    float buf[512];
    (void)user; (void)total;
    for (int need = more / (int)sizeof(float); need > 0;) {
        const int n = need < 512 ? need : 512;
        SDL_SetAtomicInt(&g_sounding, (int)tk_menu_sound_mix(buf, (uint32_t)n));
        if (!SDL_PutAudioStreamData(stream, buf, n * (int)sizeof(float))) return;
        need -= n;
    }
}
static SDL_AudioDeviceID find_device(const char *name) {
    SDL_AudioDeviceID found = SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    int n = 0;
    SDL_AudioDeviceID *all = (name && name[0]) ? SDL_GetAudioPlaybackDevices(&n) : NULL;
    for (int i = 0; all && i < n; ++i) {
        const char *is = SDL_GetAudioDeviceName(all[i]);
        if (is && strcmp(is, name) == 0) { found = all[i]; break; }
    }
    SDL_free(all);
    return found;
}
static void drop_stream(void) {
    if (g_stream) SDL_DestroyAudioStream(g_stream);
    g_stream = NULL; g_open_dev = 0; g_closing = false; g_cut = 0.0f;
    memset(g_voice, 0, sizeof g_voice);
    SDL_SetAtomicInt(&g_sounding, 0);
}
bool tk_menu_sound_open(const char *device) {
    build();
#if defined(THRILL_KILL_TESTING)
    drop_stream();
    (void)device; (void)find_device; (void)feed;
    return false;                               /* the tests are silent and need no sound card */
#else
    if (!SDL_WasInit(SDL_INIT_AUDIO)) {
        if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) return false;
        g_system = true;
    }
    const SDL_AudioDeviceID target = find_device(device);
    /* Reuse an already-open stream on the same device (including cancelling a
     * pending drain close) so unrelated audio hotplug events never click/cut. */
    if (g_stream && g_open_dev == target && SDL_GetAudioStreamDevice(g_stream) != 0) {
        g_closing = false;
        return true;
    }
    drop_stream();
    const SDL_AudioSpec spec = {SDL_AUDIO_F32, 1, TK_MENU_SND_RATE};
    g_now = g_gain;
    SDL_AudioDeviceID opened = target;
    g_stream = SDL_OpenAudioDeviceStream(target, &spec, feed, NULL);
    if (!g_stream && target != SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK) {
        opened = SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
        g_stream = SDL_OpenAudioDeviceStream(opened, &spec, feed, NULL);
    }
    if (!g_stream) return false;
    if (!SDL_ResumeAudioStreamDevice(g_stream)) { drop_stream(); return false; }
    g_open_dev = opened;
    return true;
#endif
}
bool tk_menu_sound_is_open(void) { return g_stream != NULL && !g_closing; }
void tk_menu_sound_gain(float gain) {
    if (!(gain >= 0)) gain = 0;
    const float clamped = gain < 1 ? gain : 1;
    if (g_stream) SDL_LockAudioStream(g_stream);
    g_gain = clamped;
    /* Snap immediately while silent so the first menu open never blasts at 1.0. */
    if (!SDL_GetAtomicInt(&g_sounding)) g_now = clamped;
    if (g_stream) SDL_UnlockAudioStream(g_stream);
}
void tk_menu_sound_play(TkMenuSound id) {
    if ((unsigned)id >= TK_MENU_SND_COUNT) return;
    ++g_played[id];
#if defined(THRILL_KILL_TESTING)
    build(); start_voice(id);                   /* no device: a test mixes it itself */
#endif
    if (!g_stream || g_gain <= 0) return;
    const uint64_t now = SDL_GetTicksNS();
    if (g_last_ns[id] != 0 && now - g_last_ns[id] < 30000000ull) return;  /* two at once are one, only louder */
    g_last_ns[id] = now;
    SDL_LockAudioStream(g_stream);
    start_voice(id);
    SDL_SetAtomicInt(&g_sounding, 1);
    SDL_UnlockAudioStream(g_stream);
}
void tk_menu_sound_close(void) { if (g_stream) g_closing = true; }
void tk_menu_sound_tick(void) {
    /* Mixed to its end is not heard to its end: what is queued has to leave the device first. */
    static uint64_t quiet;
    if (!g_stream || !g_closing) { quiet = 0; return; }
    const uint64_t now = SDL_GetTicksNS();
    if (SDL_GetAtomicInt(&g_sounding)) { quiet = now; return; }
    if (!quiet) quiet = now;
    const uint64_t elapsed = now - quiet;
    const int queued = SDL_GetAudioStreamQueued(g_stream);
    if ((queued <= 0 && elapsed > 150000000ull) || elapsed > 500000000ull) { drop_stream(); quiet = 0; }
}
void tk_menu_sound_shutdown(void) {
    drop_stream();
    memset(g_last_ns, 0, sizeof g_last_ns);
    if (g_system) { SDL_QuitSubSystem(SDL_INIT_AUDIO); g_system = false; }
}
#else
bool tk_menu_sound_open(const char *device) { (void)device; build(); return false; }
bool tk_menu_sound_is_open(void) { return false; }
void tk_menu_sound_gain(float gain) { g_gain = gain < 0 ? 0 : gain > 1 ? 1 : gain; }
void tk_menu_sound_play(TkMenuSound id) { if ((unsigned)id < TK_MENU_SND_COUNT) { ++g_played[id]; start_voice(id); } }
void tk_menu_sound_close(void) {}
void tk_menu_sound_tick(void) {}
void tk_menu_sound_shutdown(void) {}
#endif

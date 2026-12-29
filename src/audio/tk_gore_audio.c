#include "tk_gore_audio.h"

#include <math.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#define RATE 44100.0f
#define VARIATIONS 4
#define IMPACT_VOICES 4         /* one reserved per victim slot */
#define TAIL 6151u              /* reflected tail delay lines, coprime lengths */
#define TAIL2 8009u

typedef struct { float *pcm; uint32_t frames; float peak_gain; } Sample;
typedef struct {
    const Sample *s;
    double pos;
    float rate, l, r, wet, lp, damp, wet_side;
    uint32_t wait;
    bool foreground;
    float loud;                 /* for stealing */
    int8_t slot;
} Voice;

static Sample g_bank[TK_GORE_SND_COUNT][VARIATIONS];
static atomic_int g_ready;

/* Single producer (emulation thread), single consumer (PCM callback). */
static TkGoreCue g_ring[TK_GORE_QUEUE];
static atomic_uint g_head, g_tail;
static atomic_uint g_generation;                 /* bumped by flush */
static uint32_t g_ring_gen[TK_GORE_QUEUE];
static atomic_int g_sounding;

static uint64_t g_seen[1024];                    /* producer side */
static uint32_t g_seen_at;

static Voice g_voice[TK_GORE_VOICES];            /* consumer side */
static atomic_uint g_mixed_generation;
static float g_line1[TAIL], g_line2[TAIL2];
static uint32_t g_t1, g_t2;
static float g_focus, g_reduction;
static float g_tail_level, g_t1_lp, g_t2_lp;
static float g_cut_l, g_cut_r;                   /* what a replaced voice was putting out */

static atomic_ullong st_posted, st_dup, st_started, st_stolen, st_dropped, st_flushed, st_blocks, st_cursor;
static atomic_uint st_active, st_peak;

/* --- bank: everything is generated here from noise and resonators --------- */
typedef struct { uint32_t s; } Rng;
static float rnd(Rng *r) { r->s ^= r->s << 13; r->s ^= r->s >> 17; r->s ^= r->s << 5; return (float)(r->s >> 8) * (1.0f / 8388608.0f) - 1.0f; }
static float uni(Rng *r, float a, float b) { return a + (b - a) * (.5f * rnd(r) + .5f); }

typedef struct { float ic1, ic2; } Svf;          /* state-variable filter, band output */
static float svf_band(Svf *f, float x, float hz, float q) {
    const float g = tanf(3.14159265f * fminf(hz, 18000.0f) / RATE), k = 1.0f / q, a = 1.0f / (1.0f + g * (g + k));
    const float v1 = a * (f->ic1 + g * (x - f->ic2)), v2 = f->ic2 + g * v1;
    f->ic1 = 2 * v1 - f->ic1; f->ic2 = 2 * v2 - f->ic2;
    return v1 * k;
}
/* A liquid blob: a short resonance whose pitch glides monotonically as its cavity moves. */
static void blob(float *o, uint32_t n, float at, float hz, float rise, float decay, float gain) {
    const uint32_t start = (uint32_t)(at * RATE);
    float ph = 0;
    for (uint32_t i = start; i < n; ++i) {
        const float t = (float)(i - start) / RATE, e = expf(-t / decay);
        if (e < .001f) break;
        const float mult = rise < 0.0f ? expf(rise * t / decay) : (1.0f + rise * t / decay);
        ph += 6.2831853f * hz * mult / RATE;
        o[i] += gain * e * fminf(1.0f, t * 1400.0f) * sinf(ph);
    }
}
static void noise(float *o, uint32_t n, Rng *r, float at, float hz0, float hz1, float q, float attack, float decay, float gain) {
    const uint32_t start = (uint32_t)(at * RATE);
    Svf f = {0, 0};
    for (uint32_t i = start; i < n; ++i) {
        const float t = (float)(i - start) / RATE, e = expf(-t / decay);
        if (e < .001f) break;
        const float hz = hz1 + (hz0 - hz1) * expf(-t / (decay * .8f));
        o[i] += gain * e * fminf(1.0f, t / attack) * svf_band(&f, rnd(r), hz, q);
    }
}
static void ring(float *o, uint32_t n, float at, const float *hz, int count, float decay, float gain) {
    for (int k = 0; k < count; ++k) blob(o, n, at, hz[k], 0, decay / (1.0f + .35f * (float)k), gain / (1.0f + .6f * (float)k));
}
static void build(int snd, int var) {
    static const float seconds[TK_GORE_SND_COUNT] = {.42f, .55f, .34f, .5f, .22f, .26f, .42f, .3f, .7f, 1.1f, .32f, .55f, .40f};
    const uint32_t n = (uint32_t)(seconds[snd] * RATE);
    float *o = (float *)calloc(n, sizeof *o);
    if (!o) return;
    Rng r = {0x9E3779B9u ^ (uint32_t)(snd * 7919 + var * 104729 + 1)};
    const float v = uni(&r, .92f, 1.09f);
    switch (snd) {
    case TK_GORE_SND_IMPACT:
        blob(o, n, 0, 74 * v, -.35f, .075f, 1.0f);
        noise(o, n, &r, 0, 1500 * v, 260, .8f, .0008f, .028f, 1.5f);
        noise(o, n, &r, .006f, 620, 190, 1.1f, .003f, .07f, 1.1f);
        break;
    case TK_GORE_SND_SPRAY:
        noise(o, n, &r, 0, 3400 * v, 900, .7f, .004f, .085f, 1.0f);
        for (int i = 0; i < 16; ++i) { const float t = uni(&r, .0f, .3f); blob(o, n, t, uni(&r, 420, 1500), uni(&r, .2f, .9f), uni(&r, .006f, .018f), .34f * (1.0f - 2.2f * t)); }
        break;
    case TK_GORE_SND_SPLASH_STONE:
        noise(o, n, &r, 0, 2600 * v, 700, .7f, .0012f, .04f, 1.1f);
        for (int i = 0; i < 9; ++i) { const float t = uni(&r, .004f, .16f); blob(o, n, t, uni(&r, 500, 1700), uni(&r, .3f, 1.1f), uni(&r, .005f, .015f), .4f * (1.0f - 4.0f * t)); }
        break;
    case TK_GORE_SND_SPLASH_METAL: {
        const float hz[] = {1130 * v, 1890 * v, 2710 * v, 4170 * v};
        noise(o, n, &r, 0, 4200 * v, 1500, .7f, .0008f, .025f, .8f);
        ring(o, n, 0, hz, 4, .09f, .3f);
        for (int i = 0; i < 7; ++i) blob(o, n, uni(&r, .01f, .2f), uni(&r, 900, 2600), .5f, uni(&r, .004f, .01f), .22f);
        break; }
    case TK_GORE_SND_DRIP:
        noise(o, n, &r, 0, 5200 * v, 3000, .9f, .0004f, .004f, .5f);
        blob(o, n, .004f, 760 * v, .7f, .02f, 1.0f);
        blob(o, n, .035f, 1180 * v, .5f, .01f, .3f);
        break;
    case TK_GORE_SND_STEP:
        blob(o, n, 0, 96 * v, -.2f, .035f, .8f);
        noise(o, n, &r, .002f, 1100 * v, 420, 1.0f, .004f, .045f, 1.2f);
        noise(o, n, &r, .09f, 2100, 3200, 1.3f, .02f, .025f, .45f);     /* sole peeling off */
        break;
    case TK_GORE_SND_SLIDE:
        for (uint32_t i = 0; i < 9; ++i) noise(o, n, &r, .035f * (float)i, uni(&r, 700, 1500) * v, 600, 1.4f, .012f, .03f, .55f);
        break;
    case TK_GORE_SND_CLOTH:
        noise(o, n, &r, 0, 1500 * v, 700, .6f, .01f, .06f, 1.0f);
        noise(o, n, &r, .07f, 900, 420, .8f, .02f, .05f, .6f);
        break;
    case TK_GORE_SND_CHAIN:
        for (int i = 0; i < 13; ++i) {
            const float b = uni(&r, 1900, 3900), hz[] = {b, b * 1.52f, b * 2.31f};
            ring(o, n, uni(&r, 0, .42f), hz, 3, uni(&r, .02f, .06f), uni(&r, .12f, .34f));
        }
        break;
    case TK_GORE_SND_STEAM:
        noise(o, n, &r, 0, 7400 * v, 4600, .5f, .03f, .3f, 1.0f);
        noise(o, n, &r, .02f, 3000, 2000, .6f, .05f, .18f, .4f);
        break;
    case TK_GORE_SND_CRACK:                                /* a green branch: a few hard snaps close together, a knock under each, splinters after */
        for (int i = 0; i < 5; ++i) {
            const float t = i ? uni(&r, .004f, .060f) : 0, g = i ? uni(&r, .35f, .8f) : 1.0f;
            noise(o, n, &r, t, uni(&r, 2600, 4600) * v, 1500, .9f, .0002f, uni(&r, .0025f, .006f), 1.7f * g);
            blob(o, n, t, uni(&r, 210, 430) * v, -.3f, uni(&r, .008f, .016f), .8f * g);
        }
        blob(o, n, 0, 118 * v, -.3f, .03f, .7f);
        for (int i = 0; i < 9; ++i) { const float t = uni(&r, .07f, .22f); noise(o, n, &r, t, uni(&r, 2200, 5200), 2000, 1.2f, .0002f, .002f, .5f * (1.0f - 3.6f * (t - .02f))); }
        break;
    case TK_GORE_SND_RIP:                                  /* fibres giving way one after the other, faster and faster, and wet */
        for (int i = 0; i < 38; ++i) {
            const float u = (float)i / 38.0f, t = .34f * sqrtf(u) + uni(&r, 0, .008f), g = .35f + .65f * u;
            noise(o, n, &r, t, uni(&r, 700, 2500) * v * (.8f + .5f * u), 480, 1.3f, .0006f, uni(&r, .005f, .014f), .9f * g);
            if (i % 3 == 0) blob(o, n, t, uni(&r, 240, 780), uni(&r, .3f, 1.0f), uni(&r, .008f, .02f), .42f * g);
        }
        noise(o, n, &r, .34f, 900 * v, 260, .8f, .001f, .045f, 1.3f);
        break;
    case TK_GORE_SND_PLOP:                                 /* heavy, soft and wet, and once more, smaller */
        for (int k = 0; k < 2; ++k) {
            const float t = k ? .13f * v : 0, g = k ? .4f : 1.0f;
            blob(o, n, t, 104 * v, -.35f, .045f, 1.0f * g);
            noise(o, n, &r, t, 780 * v, 190, .8f, .0012f, .045f, 1.5f * g);
            for (int i = 0; i < 6; ++i) blob(o, n, t + uni(&r, .008f, .10f), uni(&r, 260, 900), uni(&r, .3f, 1.0f), uni(&r, .008f, .02f), .3f * g);
        }
        break;
    default: break;
    }
    float peak = 1e-6f, dc = 0;
    for (uint32_t i = 0; i < n; ++i) dc += o[i];
    dc /= (float)n;
    for (uint32_t i = 0; i < n; ++i) { o[i] -= dc * fminf(1.0f, (float)i / 64.0f); peak = fmaxf(peak, fabsf(o[i])); }
    for (uint32_t i = 0; i < n; ++i) o[i] *= .9f / peak * fminf(1.0f, (float)(n - 1 - i) / 400.0f);
    g_bank[snd][var].pcm = o;
    g_bank[snd][var].frames = n;
}

int tk_gore_audio_init(void) {
    if (atomic_load(&g_ready)) return 1;
    for (int s = 0; s < TK_GORE_SND_COUNT; ++s) for (int v = 0; v < VARIATIONS; ++v) {
        if (!g_bank[s][v].pcm) build(s, v);
        if (!g_bank[s][v].pcm) return 0;
    }
    atomic_store(&g_ready, 1);
    return 1;
}
int tk_gore_audio_ready(void) { return atomic_load(&g_ready); }
const float *tk_gore_audio_sample(int s, int v, uint32_t *frames) {
    if (s < 0 || s >= TK_GORE_SND_COUNT || v < 0 || v >= VARIATIONS) return NULL;
    if (frames) *frames = g_bank[s][v].frames;
    return g_bank[s][v].pcm;
}

int tk_gore_audio_post(const TkGoreCue *c) {
    if (!c || !atomic_load(&g_ready) || c->sound >= TK_GORE_SND_COUNT || !isfinite(c->gain) || !isfinite(c->pan) || c->gain <= .004f) return 0;
    uint64_t k = 0;
    if (c->event) {
        k = c->event * 0x9E3779B97F4A7C15ull ^ ((uint64_t)c->sound << 56) ^ ((uint64_t)c->occurrence * 0xC2B2AE3D27D4EB4Full);
        if (!k) k = 1;
        for (int i = 0; i < 1024; ++i) if (g_seen[i] == k) { atomic_fetch_add(&st_dup, 1); return 0; }
    }
    const unsigned h = atomic_load_explicit(&g_head, memory_order_relaxed), t = atomic_load_explicit(&g_tail, memory_order_acquire);
    if (h - t >= TK_GORE_QUEUE) { atomic_fetch_add(&st_dropped, 1); return 0; }
    if (k) g_seen[g_seen_at++ & 1023u] = k;
    g_ring[h % TK_GORE_QUEUE] = *c;
    g_ring_gen[h % TK_GORE_QUEUE] = atomic_load(&g_generation);
    atomic_store_explicit(&g_head, h + 1, memory_order_release);
    atomic_fetch_add(&st_posted, 1);
    return 1;
}
void tk_gore_audio_flush(void) {
    memset(g_seen, 0, sizeof g_seen);
    atomic_fetch_add(&g_generation, 1);
    atomic_fetch_add(&st_flushed, 1);
}
int tk_gore_audio_busy(void) {
    return atomic_load(&g_sounding) || atomic_load(&g_head) != atomic_load(&g_tail) ||
           atomic_load(&g_generation) != atomic_load(&g_mixed_generation);
}

static bool featured(unsigned sound) {
    return sound == TK_GORE_SND_IMPACT || sound == TK_GORE_SND_CRACK || sound == TK_GORE_SND_RIP;
}

static void start(const TkGoreCue *c) {
    int best = IMPACT_VOICES;
    const float clamped_gain = fminf(1.5f, c->gain);
    /* The first four voices belong to the four victims' impacts. */
    if (c->sound == TK_GORE_SND_IMPACT && c->slot >= 0 && c->slot < IMPACT_VOICES) best = c->slot;
    else {
        float quiet = 1e9f;
        for (int i = IMPACT_VOICES; i < TK_GORE_VOICES; ++i) {
            if (!g_voice[i].s) { best = i; quiet = -1; break; }
            const float left = g_voice[i].s->frames > 0u
                ? fmaxf(0.05f, 1.0f - (float)(g_voice[i].pos / (double)g_voice[i].s->frames))
                : 0.05f;
            // Preserve the attack of a fracture or tear under sustained spray.
            if (!featured(c->sound) && g_voice[i].foreground && g_voice[i].pos < RATE * .08f) continue;
            const float score = g_voice[i].loud * left;
            if (score < quiet) { quiet = score; best = i; }
        }
        if (quiet >= 0) {
            if (quiet == 1e9f || (quiet > clamped_gain && !featured(c->sound) && c->sound != TK_GORE_SND_SPRAY)) { atomic_fetch_add(&st_dropped, 1); return; }
            atomic_fetch_add(&st_stolen, 1);
        }
    }
    const uint64_t mix = (c->event ^ ((uint64_t)c->occurrence << 17) ^ (uint64_t)c->sound * 131) * 0x9E3779B97F4A7C15ull;
    static const float level[TK_GORE_SND_COUNT] = {.62f, .42f, .4f, .36f, .3f, .34f, .26f, .24f, .34f, .3f, .50f, .44f, .46f};
    Voice *v = &g_voice[best];
    const float pan = fmaxf(-1.0f, fminf(1.0f, c->pan)), a = (pan + 1.0f) * .78539816f, g = clamped_gain * level[c->sound] * 32768.0f;
    if (v->s && !v->wait) { g_cut_l += v->lp * v->l; g_cut_r += v->lp * v->r; }
    v->s = &g_bank[c->sound][mix >> 62];
    v->pos = 0;
    v->rate = .94f + .12f * (float)((mix >> 40) & 1023u) / 1023.0f;
    v->l = g * cosf(a) ; v->r = g * sinf(a);       /* equal power */
    v->wet = (v->l + v->r) * ((float)c->wet_tail / 255.0f * .35f);
    v->wet_side = v->wet * pan * .35f;
    v->damp = .18f + .82f * (float)c->bright / 255.0f;
    v->lp = 0;
    v->wait = c->delay > 44100u ? 44100u : c->delay;
    v->foreground = featured(c->sound);
    v->loud = clamped_gain;
    v->slot = c->slot;
    atomic_fetch_add(&st_started, 1);
}

void tk_gore_audio_mix(float *out, uint32_t frames, float gain) {
    unsigned t = atomic_load_explicit(&g_tail, memory_order_relaxed);
    const unsigned h = atomic_load_explicit(&g_head, memory_order_acquire);
    /* A cue published just after a flush must never be consumed against the old generation. */
    const unsigned gen = atomic_load(&g_generation);
    if (gen != atomic_load_explicit(&g_mixed_generation, memory_order_relaxed)) {
        memset(g_voice, 0, sizeof g_voice);
        memset(g_line1, 0, sizeof g_line1); memset(g_line2, 0, sizeof g_line2);
        g_focus = g_reduction = 0;
        g_tail_level = g_t1_lp = g_t2_lp = g_cut_l = g_cut_r = 0;
        atomic_store_explicit(&g_mixed_generation, gen, memory_order_release);
    }
    for (; t != h; ++t) if (g_ring_gen[t % TK_GORE_QUEUE] == gen) start(&g_ring[t % TK_GORE_QUEUE]);
    atomic_store_explicit(&g_tail, t, memory_order_release);
    // The active list is fixed for a callback. Empty slots cost nothing per sample.
    Voice *voices[TK_GORE_VOICES];
    int count = 0;
    for (int k = 0; k < TK_GORE_VOICES; ++k) if (g_voice[k].s) voices[count++] = &g_voice[k];
    float send_peak = 0;
    for (uint32_t i = 0; i < frames; ++i) {
        float l = g_cut_l, r = g_cut_r, send = 0, side = 0;     /* run out over 5 ms, no click */
        float bed_l = 0, bed_r = 0;
        g_cut_l *= .98f; g_cut_r *= .98f;
        if (fabsf(g_cut_l) < 1e-6f) g_cut_l = 0;
        if (fabsf(g_cut_r) < 1e-6f) g_cut_r = 0;
        for (int k = 0; k < count; ++k) {
            Voice *v = voices[k];
            if (!v->s) continue;
            if (v->wait) { --v->wait; continue; }
            const uint32_t p = (uint32_t)v->pos;
            if (p + 1 >= v->s->frames) { v->s = NULL; continue; }
            const float f = (float)(v->pos - p), x = v->s->pcm[p] + (v->s->pcm[p + 1] - v->s->pcm[p]) * f;
            v->lp += (x - v->lp) * v->damp;
            if (v->foreground) {
                l += v->lp * v->l; r += v->lp * v->r;
            } else {
                bed_l += v->lp * v->l; bed_r += v->lp * v->r;
            }
            send += v->lp * v->wet;
            side += v->lp * v->wet_side;
            v->pos += v->rate;
        }
        const float d1 = g_line1[g_t1], d2 = g_line2[g_t2];
        g_t1_lp += (d1 - g_t1_lp) * .35f; g_t2_lp += (d2 - g_t2_lp) * .3f;
        if (fabsf(g_t1_lp) < 1e-6f) g_t1_lp = 0;
        if (fabsf(g_t2_lp) < 1e-6f) g_t2_lp = 0;
        g_line1[g_t1] = send - side + g_t2_lp * .42f;
        g_line2[g_t2] = (send + side) * .8f + g_t1_lp * .42f;
        if (fabsf(g_line1[g_t1]) < 1e-6f) g_line1[g_t1] = 0;
        if (fabsf(g_line2[g_t2]) < 1e-6f) g_line2[g_t2] = 0;
        if (++g_t1 == TAIL) g_t1 = 0;
        if (++g_t2 == TAIL2) g_t2 = 0;
        send_peak = fmaxf(send_peak, fabsf(send) + fabsf(side));
        /* Make space for impacts in the added effects only. The detector
         * follows audible samples, including delayed cues, across callbacks. */
        const float hit = fminf(1.f, fmaxf(fabsf(l), fabsf(r)) / 9000.f);
        g_focus += (hit - g_focus) * (hit > g_focus ? .025f : .00032f);
        const float bed = 1.f - .38f * g_focus;
        l += (bed_l + d1 * .5f) * bed;
        r += (bed_r + d2 * .5f) * bed;
        /* Linked soft knee. Pass quiet cues unchanged and leave headroom for
         * the game's voices and music even with all 32 voices playing. */
        const float peak = fmaxf(fabsf(l), fabsf(r));
        const float over = fmaxf(0.f, peak - 12000.f);
        const float cut = over > 0 ? 1.f - (12000.f + over / (1.f + over / 10000.f)) / peak : 0.f;
        g_reduction = fmaxf(cut, g_reduction * .9996f);
        const float level = gain * (1.f - g_reduction);
        out[i * 2] += l * level;
        out[i * 2 + 1] += r * level;
    }
    /* The tail is over once a full round trip stayed below half an LSB. */
    g_tail_level = fmaxf(g_tail_level * powf(.42f, (float)frames / 7000.0f), send_peak);
    if (g_tail_level < .5f && g_tail_level > 0) { memset(g_line1, 0, sizeof g_line1); memset(g_line2, 0, sizeof g_line2); g_tail_level = g_t1_lp = g_t2_lp = 0; }
    unsigned active = 0;
    for (int k = 0; k < TK_GORE_VOICES; ++k) active += g_voice[k].s != NULL;
    if (!active && g_tail_level == 0) g_focus = g_reduction = 0;
    atomic_store(&g_sounding, active || g_tail_level > 0);
    atomic_store(&st_active, active);
    if (active > atomic_load(&st_peak)) atomic_store(&st_peak, active);
    atomic_fetch_add(&st_blocks, 1);
    atomic_fetch_add(&st_cursor, frames);
}
void tk_gore_audio_stats(TkGoreAudioStats *o) {
    if (!o) return;
    o->posted = atomic_load(&st_posted); o->duplicate = atomic_load(&st_dup); o->started = atomic_load(&st_started);
    o->stolen = atomic_load(&st_stolen); o->dropped = atomic_load(&st_dropped); o->flushed = atomic_load(&st_flushed);
    o->blocks_mixed = atomic_load(&st_blocks); o->active = atomic_load(&st_active); o->peak = atomic_load(&st_peak);
    o->cursor = atomic_load(&st_cursor);
}

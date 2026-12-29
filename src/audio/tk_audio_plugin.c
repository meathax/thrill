#include "tk_audio_plugin.h"
#include "../ui/tk_settings.h"

#include "cdrom.h"
#include "mod_plugins.h"
#include "mod_runtime.h"
#include "spu.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <pthread.h>
#endif

#ifdef _WIN32
static INIT_ONCE g_aud_lock_once = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION g_aud_cs;
static BOOL CALLBACK aud_init_cs_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once; (void)param; (void)ctx;
    InitializeCriticalSection(&g_aud_cs);
    return TRUE;
}
static void aud_lock(void) {
    InitOnceExecuteOnce(&g_aud_lock_once, aud_init_cs_cb, NULL, NULL);
    EnterCriticalSection(&g_aud_cs);
}
static void aud_unlock(void) {
    LeaveCriticalSection(&g_aud_cs);
}
#else
static pthread_once_t g_aud_lock_once = PTHREAD_ONCE_INIT;
static pthread_mutex_t g_aud_mtx;
static void aud_init_mtx_cb(void) {
    pthread_mutexattr_t attr;
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&g_aud_mtx, &attr);
    pthread_mutexattr_destroy(&attr);
}
static void aud_lock(void) {
    pthread_once(&g_aud_lock_once, aud_init_mtx_cb);
    pthread_mutex_lock(&g_aud_mtx);
}
static void aud_unlock(void) {
    pthread_mutex_unlock(&g_aud_mtx);
}
#endif

/* =========================================================================
 * Host-only audio plugin state (never serialized into guest savestates)
 * ========================================================================= */

typedef struct TkAudioPluginState {
    bool             initialized;
    bool             spu_overlay_attached;
    bool             pcm_plugin_active;
    bool             bus_block_pending; /* Enhanced Sound already mixed the next PCM overlay */
    bool             reattach_pending;
    bool             window_focused;
    bool             mute_on_focus_loss;

    TkAudioMixer     mixer;

    uint64_t         vblank_count;
    uint64_t         pcm_overlay_blocks;
    uint64_t         pcm_frames_seen;
    uint64_t         host_frames_consumed;
    uint32_t         host_queued_frames;
    bool             have_host_consumed;
    uint64_t         last_spu_overflow_drops;

    /* CD-DA & STR tracking */
    uint8_t          current_track;
    uint32_t         current_lba;
    bool             current_in_pregap;
    bool             current_playing;
    const char      *current_str_path;
    bool             xa_stream_active;
    bool             have_observed_lba;
    uint64_t         track2_pregap_hits;
    uint64_t         str_stream_hits;
    int              mod_cdda_override_tracks;
    TkCdVerifyReport last_verify;

    TkAudioCddaEvent cdda_ring[TK_AUDIO_CDDA_LOG_CAP];
    uint64_t         cdda_ring_seq;
} TkAudioPluginState;

static TkAudioPluginState g_aud;

/* =========================================================================
 * Internal helpers
 * ========================================================================= */

static void tk_audio_sync_focus_mute(void) {
    const bool should_focus_mute = (!g_aud.window_focused && g_aud.mute_on_focus_loss);
    tk_audio_mixer_set_focus_mute(&g_aud.mixer, should_focus_mute);
}

static void tk_audio_record_cdda_event(uint32_t lba,
                                       uint32_t file_frame,
                                       uint8_t track,
                                       bool in_pregap,
                                       bool playing,
                                       bool xa_active,
                                       bool using_override,
                                       const char *str_path) {
    TkAudioCddaEvent *ev = &g_aud.cdda_ring[g_aud.cdda_ring_seq % TK_AUDIO_CDDA_LOG_CAP];
    memset(ev, 0, sizeof(*ev));
    ev->seq = ++g_aud.cdda_ring_seq;
    ev->vblank = (uint32_t)g_aud.vblank_count;
    ev->lba = lba;
    ev->file_frame = file_frame;
    ev->track_number = track;
    ev->in_track2_pregap = in_pregap;
    ev->playing = playing;
    ev->xa_active = xa_active;
    ev->using_mod_override = using_override;
    ev->str_stream_path = str_path;

    (void)tk_cdda_sector_to_msf(lba, TK_CD_MSF_ABSOLUTE_DISC, &ev->abs_disc_msf);
    if (!in_pregap && file_frame != UINT32_MAX) {
        (void)tk_cdda_sector_to_msf(file_frame, TK_CD_MSF_FILE_RELATIVE, &ev->file_rel_msf);
    }

    if (in_pregap) {
        g_aud.track2_pregap_hits++;
        psx_mod_counter_add("tk_audio.track2_pregap_visit", 1u);
    }
    if (str_path) {
        g_aud.str_stream_hits++;
        psx_mod_counter_add("tk_audio.str_stream_visit", 1u);
    }
    psx_mod_counter_add("tk_audio.cdda_transition", 1u);
}

/* =========================================================================
 * Lifecycle & SPU overlay hook wiring
 * ========================================================================= */

bool tk_audio_plugin_init(void) {
    aud_lock();
    if (g_aud.initialized) {
        aud_unlock();
        return true;
    }
    memset(&g_aud, 0, sizeof(g_aud));

    TkAudioMixerConfig cfg;
    tk_audio_mixer_default_config(&cfg);
    cfg.pause_fade_ms = TK_AUDIO_DEFAULT_PAUSE_FADE_MS;
    cfg.limiter_enabled = false;
    if (tk_audio_mixer_init(&g_aud.mixer, &cfg) != 0) {
        aud_unlock();
        return false;
    }

    g_aud.window_focused = true;
    g_aud.mute_on_focus_loss = false;
    g_aud.initialized = true;

    (void)tk_audio_plugin_verify_runtime_cdda(&g_aud.last_verify);
    aud_unlock();
    return true;
}

void tk_audio_plugin_reset(void) {
    aud_lock();
    if (!g_aud.initialized) {
        (void)tk_audio_plugin_init();
        aud_unlock();
        return;
    }

    /* Preserve user-configured gains/mutes/rates/limiter/focus-mute policy across
     * session resets, while clearing transient fade/drift/CD-DA session counters. */
    const uint32_t host_rate = g_aud.mixer.host_sample_rate;
    const uint32_t guest_rate = g_aud.mixer.guest_sample_rate;
    const float master_gain = tk_audio_mixer_get_master_gain(&g_aud.mixer);
    const float spu_gain = tk_audio_mixer_get_bus_gain(&g_aud.mixer, TK_AUDIO_BUS_SPU);
    const float cdda_gain = tk_audio_mixer_get_bus_gain(&g_aud.mixer, TK_AUDIO_BUS_CDDA);
    const float xa_gain = tk_audio_mixer_get_bus_gain(&g_aud.mixer, TK_AUDIO_BUS_XA_MOVIE);
    const bool spu_muted = tk_audio_mixer_get_bus_mute(&g_aud.mixer, TK_AUDIO_BUS_SPU);
    const bool cdda_muted = tk_audio_mixer_get_bus_mute(&g_aud.mixer, TK_AUDIO_BUS_CDDA);
    const bool xa_muted = tk_audio_mixer_get_bus_mute(&g_aud.mixer, TK_AUDIO_BUS_XA_MOVIE);
    const bool muted = tk_audio_mixer_get_mute(&g_aud.mixer);
    const bool lim_en = tk_audio_mixer_get_limiter_enabled(&g_aud.mixer);
    const float lim_th = tk_audio_mixer_get_limiter_threshold(&g_aud.mixer);
    const float fade_ms = g_aud.mixer.pause_fade_ms;
    const bool mute_focus = g_aud.mute_on_focus_loss;
    const bool focused = g_aud.window_focused;
    const bool attached = g_aud.spu_overlay_attached;
    const bool pcm_active = g_aud.pcm_plugin_active;

    TkAudioMixerConfig cfg;
    tk_audio_mixer_default_config(&cfg);
    cfg.host_sample_rate = host_rate;
    cfg.guest_sample_rate = guest_rate;
    cfg.master_gain = master_gain;
    cfg.bus_gains[TK_AUDIO_BUS_SPU] = spu_gain;
    cfg.bus_gains[TK_AUDIO_BUS_CDDA] = cdda_gain;
    cfg.bus_gains[TK_AUDIO_BUS_XA_MOVIE] = xa_gain;
    cfg.limiter_enabled = lim_en;
    cfg.limiter_threshold = lim_th;
    cfg.pause_fade_ms = fade_ms;

    memset(&g_aud, 0, sizeof(g_aud));
    (void)tk_audio_mixer_init(&g_aud.mixer, &cfg);
    (void)tk_audio_mixer_set_bus_mute(&g_aud.mixer, TK_AUDIO_BUS_SPU, spu_muted);
    (void)tk_audio_mixer_set_bus_mute(&g_aud.mixer, TK_AUDIO_BUS_CDDA, cdda_muted);
    (void)tk_audio_mixer_set_bus_mute(&g_aud.mixer, TK_AUDIO_BUS_XA_MOVIE, xa_muted);
    tk_audio_mixer_set_mute(&g_aud.mixer, muted);
    tk_audio_mixer_snap_paused(&g_aud.mixer, false);
    g_aud.window_focused = focused;
    g_aud.mute_on_focus_loss = mute_focus;
    g_aud.spu_overlay_attached = attached;
    g_aud.pcm_plugin_active = pcm_active;
    g_aud.initialized = true;
    tk_audio_sync_focus_mute();
    (void)tk_audio_plugin_verify_runtime_cdda(&g_aud.last_verify);
    aud_unlock();
}

static void tk_spu_overlay_trampoline(int16_t *stereo, uint32_t frames) {
    /* If mod_runtime already drives us via psx_mod_register_pcm_plugin, avoid
     * running the post-mix pipeline twice on the same block. */
    aud_lock();
    const bool skip = g_aud.pcm_plugin_active;
    aud_unlock();
    if (skip) {
        return;
    }
    tk_audio_plugin_process_pcm(stereo, frames);
}

static void tk_mod_pcm_trampoline(int16_t *stereo, uint32_t frames) {
    aud_lock();
    g_aud.pcm_plugin_active = true;
    g_aud.reattach_pending = false;
    aud_unlock();
    tk_audio_plugin_process_pcm(stereo, frames);
}

void tk_audio_plugin_attach_spu_overlay(void) {
    aud_lock();
    if (!g_aud.initialized) {
        (void)tk_audio_plugin_init();
    }
    spu_set_pcm_overlay(tk_spu_overlay_trampoline);
    g_aud.spu_overlay_attached = true;
    aud_unlock();
}

/* =========================================================================
 * Live settings, pause fade, focus mute, limiter controls
 * ========================================================================= */

static void (*g_set_enhanced)(int on);
static int g_enhanced = 1;
void tk_audio_plugin_set_enhanced_hook(void (*set_enhanced)(int on)) {
    aud_lock();
    g_set_enhanced = set_enhanced;
    if (g_set_enhanced) {
        g_set_enhanced(g_enhanced);
    }
    aud_unlock();
}

void tk_audio_plugin_apply_settings(const struct TkAudioSettings *settings) {
    if (!settings) {
        return;
    }
    aud_lock();
    if (!g_aud.initialized) {
        (void)tk_audio_plugin_init();
    }

    tk_audio_mixer_set_master_gain(&g_aud.mixer, (float)settings->master_volume / 100.0f);
    (void)tk_audio_mixer_set_bus_gain(&g_aud.mixer, TK_AUDIO_BUS_SPU,
                                      (float)settings->spu_volume / 100.0f);
    (void)tk_audio_mixer_set_bus_gain(&g_aud.mixer, TK_AUDIO_BUS_CDDA,
                                      (float)settings->cdda_volume / 100.0f);
    (void)tk_audio_mixer_set_bus_gain(&g_aud.mixer, TK_AUDIO_BUS_XA_MOVIE,
                                      (float)settings->movie_volume / 100.0f);
    tk_audio_mixer_set_mute(&g_aud.mixer, settings->mute);
    tk_audio_mixer_set_limiter(&g_aud.mixer,
                               settings->limiter,
                               tk_audio_mixer_get_limiter_threshold(&g_aud.mixer));
    g_aud.mute_on_focus_loss = settings->mute_on_focus_loss;
    tk_audio_sync_focus_mute();
    g_enhanced = settings->enhanced ? 1 : 0;
    if (!g_enhanced) {
        g_aud.bus_block_pending = false;
    }
    if (g_set_enhanced) {
        g_set_enhanced(g_enhanced);
    }
    aud_unlock();
}

void tk_audio_plugin_set_paused(bool paused) {
    aud_lock();
    if (!g_aud.initialized) {
        (void)tk_audio_plugin_init();
    }
    tk_audio_mixer_set_paused(&g_aud.mixer, paused);
    aud_unlock();
}

void tk_audio_plugin_set_window_focused(bool focused) {
    aud_lock();
    if (!g_aud.initialized) {
        (void)tk_audio_plugin_init();
    }
    g_aud.window_focused = focused;
    tk_audio_sync_focus_mute();
    aud_unlock();
}

void tk_audio_plugin_set_mute_on_focus_loss(bool enabled) {
    aud_lock();
    if (!g_aud.initialized) {
        (void)tk_audio_plugin_init();
    }
    g_aud.mute_on_focus_loss = enabled;
    tk_audio_sync_focus_mute();
    aud_unlock();
}

void tk_audio_plugin_set_limiter(bool enabled, float threshold) {
    aud_lock();
    if (!g_aud.initialized) {
        (void)tk_audio_plugin_init();
    }
    tk_audio_mixer_set_limiter(&g_aud.mixer, enabled, threshold);
    aud_unlock();
}

void tk_audio_plugin_set_master_gain(float gain) {
    aud_lock();
    if (!g_aud.initialized) {
        (void)tk_audio_plugin_init();
    }
    tk_audio_mixer_set_master_gain(&g_aud.mixer, gain);
    aud_unlock();
}

void tk_audio_plugin_set_mute(bool muted) {
    aud_lock();
    if (!g_aud.initialized) {
        (void)tk_audio_plugin_init();
    }
    tk_audio_mixer_set_mute(&g_aud.mixer, muted);
    aud_unlock();
}

/* =========================================================================
 * Post-Mix SPU PCM Hook & Separable 3-Bus Mix Path
 * ========================================================================= */

#define TK_EXTRA_BLOCK 1024u
static TkAudioExtraBusyFn g_extra_busy;
static TkAudioExtraMixFn g_extra_mix;
void tk_audio_plugin_set_extra(TkAudioExtraBusyFn busy, TkAudioExtraMixFn mix) {
    aud_lock();
    g_extra_busy = busy;
    g_extra_mix = mix;
    aud_unlock();
}

/* Only advance voices through the audible part of a pause fade. The first
 * block after resume starts at zero gain but ramps up within that block. */
static bool tk_mix_extra(float *extra, uint32_t frames, float gain) {
    const TkAudioMixer *m = &g_aud.mixer;
    uint32_t n = frames;
    if (m->paused_target) {
        const double ramp = (double)m->pause_fade_ms * m->host_sample_rate / 1000.0;
        if (ramp < 1.0 || m->pause_env <= 0.0) return false;
        const double left = ceil(m->pause_env * ramp);
        if (left < frames) n = (uint32_t)left;
    }
    memset(extra, 0, sizeof(float) * 2u * frames);
    g_extra_mix(extra, n, gain);
    return true;
}

void tk_audio_plugin_mix_buses(const float *effects, const float *music, const float *film,
                               float *out, uint32_t frames) {
    if (!effects || !music || !film || !out || frames == 0u) {
        return;
    }
    aud_lock();
    if (!g_aud.initialized) {
        (void)tk_audio_plugin_init();
    }
    const bool more = g_extra_mix && g_extra_busy && g_extra_busy();
    static float extra[2u * TK_EXTRA_BLOCK];
    for (uint32_t at = 0; at < frames;) {
        const uint32_t n = frames - at < TK_EXTRA_BLOCK ? frames - at : TK_EXTRA_BLOCK;
        const size_t o = (size_t)at * 2u;
        const bool mixed = more && tk_mix_extra(extra, n, 1.0f);
        if (mixed) {
            for (uint32_t i = 0; i < 2u * n; ++i) {
                extra[i] *= 1.0f / 32768.0f;
            }
        }
        const TkAudioBusBuffersF32 in = { { effects + o, music + o, film + o } };
        (void)tk_audio_mixer_mix_open_f32(&g_aud.mixer, &in, mixed ? extra : NULL, n, out + o);
        at += n;
    }
    if (g_aud.spu_overlay_attached || g_aud.pcm_plugin_active) {
        g_aud.bus_block_pending = true;
    }
    aud_unlock();
}

void tk_audio_plugin_process_pcm(int16_t *stereo, uint32_t frames) {
    if (!stereo || frames == 0u) {
        return;
    }
    aud_lock();
    if (!g_aud.initialized) {
        (void)tk_audio_plugin_init();
    }
    if (g_aud.bus_block_pending) {          /* volumes, fades and gore are in it */
        g_aud.bus_block_pending = false;
        g_aud.pcm_overlay_blocks++;
        g_aud.pcm_frames_seen += (uint64_t)frames;
        aud_unlock();
        return;
    }

    /* On psxrecomp's post-mix SPU hook, all active SPU voices + CD-DA + XA
     * have already been summed by the canonical PS1 SPU hardware mix. Apply
     * master gain, 15 ms pause fade envelope, focus-loss mute, and optional
     * soft-knee limiter strictly outside guest state without mutating per-bus
     * gain/mute settings. */
    if (g_extra_mix && g_extra_busy && g_extra_busy()) {
        const float gain = tk_audio_mixer_get_bus_mute(&g_aud.mixer, TK_AUDIO_BUS_SPU) ? 0.0f : tk_audio_mixer_get_bus_gain(&g_aud.mixer, TK_AUDIO_BUS_SPU);
        static float extra[2u * TK_EXTRA_BLOCK];
        for (uint32_t at = 0; at < frames;) {
            const uint32_t n = frames - at < TK_EXTRA_BLOCK ? frames - at : TK_EXTRA_BLOCK;
            int16_t *pcm = stereo + (size_t)at * 2u;
            if (!tk_mix_extra(extra, n, gain)) {
                (void)tk_audio_mixer_process_postmix_i16(&g_aud.mixer, pcm, frames - at);
                break;
            }
            /* Fit under the native mix so the addition never clips it. */
            for (uint32_t i = 0; i < 2u * n; ++i) {
                const float room = 32700.0f - (float)abs((int)pcm[i]);
                const float lim = room > 0.0f ? room : 0.0f, x = extra[i];
                extra[i] = x > lim * .6f || x < -lim * .6f ? (x < 0 ? -1.0f : 1.0f) * lim * (.6f + .4f * tanhf((fabsf(x) - lim * .6f) / (lim * .4f + 1e-3f))) : x;
            }
            (void)tk_audio_mixer_process_postmix_add_i16(&g_aud.mixer, pcm, extra, n);
            at += n;
        }
    } else (void)tk_audio_mixer_process_postmix_i16(&g_aud.mixer, stereo, (size_t)frames);

    g_aud.pcm_overlay_blocks++;
    g_aud.pcm_frames_seen += (uint64_t)frames;
    aud_unlock();
}

/* =========================================================================
 * CD-DA Track 1..14 / Track 2 Virtual Pregap Logging & Runtime TOC Verification
 * ========================================================================= */

void tk_audio_plugin_observe_cdda_lba(uint32_t lba, bool playing) {
    aud_lock();
    if (!g_aud.initialized) {
        (void)tk_audio_plugin_init();
    }

    const TkCdTrackEntry *tracks = NULL;
    size_t track_count = 0u;
    tk_cdda_get_canonical_tracks(&tracks, &track_count);

    uint8_t track = 0u;
    bool in_pregap = false;
    (void)tk_cdda_find_track_for_lba(tracks, track_count, lba, &track, &in_pregap);

    uint32_t file_frame = UINT32_MAX;
    bool in_virt_pregap = false;
    if (tk_cdda_disc_lba_to_file_frame(tracks, track_count, lba,
                                       &file_frame, &in_virt_pregap) != 0) {
        file_frame = UINT32_MAX;
    }

    const TkStrStreamEntry *str = tk_cdda_find_str_stream_by_lba(lba);
    const char *str_path = str ? str->path : NULL;
    const int mod_tracks = mod_runtime_cdda_track_count();
    const bool using_override = (mod_tracks > 0);
    g_aud.mod_cdda_override_tracks = mod_tracks;

    const bool eff_pregap = in_pregap || in_virt_pregap;
    const bool changed = !g_aud.have_observed_lba ||
                         track != g_aud.current_track ||
                         eff_pregap != g_aud.current_in_pregap ||
                         playing != g_aud.current_playing ||
                         str_path != g_aud.current_str_path;

    g_aud.have_observed_lba = true;
    g_aud.current_lba = lba;
    g_aud.current_track = track;
    g_aud.current_in_pregap = eff_pregap;
    g_aud.current_playing = playing;
    g_aud.current_str_path = str_path;

    if (changed) {
        tk_audio_record_cdda_event(lba, file_frame, track, eff_pregap, playing,
                                   g_aud.xa_stream_active, using_override,
                                   str_path);
    }
    aud_unlock();
}

TkCdVerifyStatus tk_audio_plugin_verify_runtime_cdda(TkCdVerifyReport *out_report) {
    aud_lock();
    if (!g_aud.initialized) {
        (void)tk_audio_plugin_init();
    }

    const TkCdTrackEntry *canon = NULL;
    size_t canon_count = 0u;
    tk_cdda_get_canonical_tracks(&canon, &canon_count);

    TkCdTrackEntry effective[TK_CDDA_TRACK_COUNT];
    memcpy(effective, canon, sizeof(effective));

    /* If a mod runtime CD-DA playlist override is active, inspect its reported
     * track count (14) and Track 2..14 logical disc INDEX 01 LBAs against the
     * verified canonical TOC (catching any +150 double-pregap or -150 missing
     * virtual PREGAP 00:02:00 shift on Track 2: file 125616 -> disc 125766). */
    const int override_tracks = mod_runtime_cdda_track_count();
    g_aud.mod_cdda_override_tracks = override_tracks;

    size_t check_count = canon_count;
    if (override_tracks > 0) {
        check_count = (size_t)override_tracks;
        if (check_count == TK_CDDA_TRACK_COUNT) {
            const uint32_t leadout = mod_runtime_cdda_track_start(0);
            for (int t = 2; t <= (int)TK_CDDA_TRACK_COUNT; ++t) {
                const uint32_t start = mod_runtime_cdda_track_start(t);
                effective[t - 1].has_index00 = false;
                effective[t - 1].virtual_pregap_frames = canon[t - 1].virtual_pregap_frames;
                effective[t - 1].file_start_frame = canon[t - 1].file_start_frame;
                effective[t - 1].index01_lba = start;
                if (t == 2) {
                    /* Preserve Track 2's virtual pregap start (125616, immediately after Track 1)
                     * so both +150 double-pregap (125916) and -150 missing-pregap (125616)
                     * are caught explicitly against canonical disc LBA 125766. */
                    effective[t - 1].index00_lba = canon[1].index00_lba;
                } else {
                    effective[t - 1].index00_lba = start;
                }
            }
            for (int t = 2; t <= (int)TK_CDDA_TRACK_COUNT; ++t) {
                const uint32_t cur_begin = effective[t - 1].index01_lba;
                const uint32_t next_begin = (t < (int)TK_CDDA_TRACK_COUNT)
                    ? effective[t].index01_lba
                    : leadout;
                effective[t - 1].frames = (next_begin > cur_begin)
                    ? (next_begin - cur_begin)
                    : 0u;
            }
        }
    }

    TkCdVerifyReport rep;
    const TkCdVerifyStatus st = tk_cdda_verify_track_table(
        effective,
        check_count,
        TK_CDDA_LEADIN_SECTORS,
        &rep);
    g_aud.last_verify = rep;

    if (out_report) {
        *out_report = rep;
    }
    aud_unlock();
    return st;
}

size_t tk_audio_plugin_get_cdda_log(TkAudioCddaEvent *out,
                                    size_t max_events,
                                    uint64_t *out_total_events) {
    aud_lock();
    if (out_total_events) {
        *out_total_events = g_aud.cdda_ring_seq;
    }
    if (!out || max_events == 0u || g_aud.cdda_ring_seq == 0u) {
        aud_unlock();
        return 0u;
    }
    const uint64_t total = g_aud.cdda_ring_seq;
    const size_t avail = (total < TK_AUDIO_CDDA_LOG_CAP)
        ? (size_t)total
        : (size_t)TK_AUDIO_CDDA_LOG_CAP;
    const size_t take = (avail < max_events) ? avail : max_events;
    const uint64_t start_seq = total - (uint64_t)take;
    for (size_t i = 0u; i < take; ++i) {
        out[i] = g_aud.cdda_ring[(start_seq + i) % TK_AUDIO_CDDA_LOG_CAP];
    }
    aud_unlock();
    return take;
}

/* =========================================================================
 * VBlank & Host Drift Telemetry
 * ========================================================================= */

void tk_audio_plugin_note_host_consumed(uint64_t host_frames_consumed,
                                        uint32_t host_queued_frames,
                                        uint32_t underrun_frames) {
    aud_lock();
    if (!g_aud.initialized) {
        (void)tk_audio_plugin_init();
    }
    g_aud.host_frames_consumed = host_frames_consumed;
    g_aud.host_queued_frames = host_queued_frames;
    g_aud.have_host_consumed = true;
    if (underrun_frames > 0u) {
        tk_audio_mixer_record_underrun(&g_aud.mixer, underrun_frames);
        psx_mod_counter_add("tk_audio.host_underrun", 1u);
    }

    SpuDebugInfo sdi;
    memset(&sdi, 0, sizeof(sdi));
    spu_debug_info(&sdi);
    const uint64_t guest_frames = (sdi.render_frames > g_aud.pcm_frames_seen)
        ? sdi.render_frames
        : g_aud.pcm_frames_seen;

    tk_audio_mixer_update_drift(&g_aud.mixer,
                                guest_frames,
                                g_aud.host_frames_consumed,
                                g_aud.host_queued_frames);
    aud_unlock();
}

void tk_audio_plugin_on_vblank(void) {
    aud_lock();
    if (!g_aud.initialized) {
        (void)tk_audio_plugin_init();
    }
    if (g_aud.reattach_pending && !g_aud.pcm_plugin_active) {
        tk_audio_plugin_attach_spu_overlay();
        g_aud.reattach_pending = false;
    }
    g_aud.vblank_count++;

    /* Observe CD-ROM streaming / CD-DA LBA & XA activity. */
    g_aud.xa_stream_active = (cdrom_xa_stream_active() != 0);
    const int delivered = cdrom_get_delivered_lba();
    const int setloc = cdrom_get_setloc_lba();
    const int active_lba = (delivered >= 0) ? delivered : setloc;

    CDROMDebugState cd_dbg;
    memset(&cd_dbg, 0, sizeof(cd_dbg));
    cdrom_debug_snapshot(&cd_dbg);
    if (active_lba >= 0) {
        tk_audio_plugin_observe_cdda_lba((uint32_t)active_lba, cd_dbg.reading != 0);
    }

    /* Sample SPU production & overflow drops (tracked separately from host underruns). */
    SpuDebugInfo sdi;
    memset(&sdi, 0, sizeof(sdi));
    spu_debug_info(&sdi);

    const uint64_t drops = spu_output_overflow_drops();
    if (drops > g_aud.last_spu_overflow_drops) {
        g_aud.last_spu_overflow_drops = drops;
        psx_mod_counter_add("tk_audio.spu_overflow_drop", 1u);
    }

    const uint32_t queued = g_aud.have_host_consumed
        ? g_aud.host_queued_frames
        : spu_output_available();
    const uint64_t guest_frames = (sdi.render_frames > g_aud.pcm_frames_seen)
        ? sdi.render_frames
        : g_aud.pcm_frames_seen;
    const uint64_t host_consumed = g_aud.have_host_consumed
        ? g_aud.host_frames_consumed
        : ((guest_frames > (uint64_t)queued) ? (guest_frames - (uint64_t)queued) : 0u);

    tk_audio_mixer_update_drift(&g_aud.mixer, guest_frames, host_consumed, queued);
    aud_unlock();
}

void tk_audio_plugin_get_telemetry(TkAudioPluginTelemetry *out) {
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    aud_lock();
    if (!g_aud.initialized) {
        (void)tk_audio_plugin_init();
    }

    out->initialized = g_aud.initialized;
    out->spu_overlay_attached = g_aud.spu_overlay_attached || g_aud.pcm_plugin_active;
    out->window_focused = g_aud.window_focused;
    out->mute_on_focus_loss = g_aud.mute_on_focus_loss;
    out->paused_target = g_aud.mixer.paused_target;
    out->fade_state = tk_audio_mixer_get_fade_state(&g_aud.mixer);
    out->pause_gain = tk_audio_mixer_get_pause_gain(&g_aud.mixer);
    out->limiter_enabled = tk_audio_mixer_get_limiter_enabled(&g_aud.mixer);
    out->limiter_threshold = tk_audio_mixer_get_limiter_threshold(&g_aud.mixer);

    out->current_track = g_aud.current_track;
    out->current_lba = g_aud.current_lba;
    out->current_in_pregap = g_aud.current_in_pregap;
    out->xa_stream_active = g_aud.xa_stream_active;
    out->cdda_event_count = g_aud.cdda_ring_seq;
    out->track2_pregap_hits = g_aud.track2_pregap_hits;
    out->str_stream_hits = g_aud.str_stream_hits;
    out->mod_cdda_override_tracks = g_aud.mod_cdda_override_tracks;
    out->last_cdda_verify_status = g_aud.last_verify.status;
    (void)snprintf(out->last_cdda_verify_msg, sizeof(out->last_cdda_verify_msg),
                   "%s", g_aud.last_verify.message);

    out->vblank_count = g_aud.vblank_count;
    out->pcm_overlay_blocks = g_aud.pcm_overlay_blocks;
    out->spu_overflow_drops = g_aud.last_spu_overflow_drops;
    tk_audio_mixer_get_telemetry(&g_aud.mixer, &out->mixer);
    aud_unlock();
}

bool tk_audio_plugin_format_status_json(char *buf,
                                        size_t buf_cap,
                                        size_t *out_len) {
    TkAudioPluginTelemetry t;
    tk_audio_plugin_get_telemetry(&t);

    const size_t safe_cap = buf ? buf_cap : 0u;
    int n = snprintf(buf, safe_cap,
        "{\"plugin\":\"%s\",\"spu_overlay\":%s,\"focused\":%s,\"focus_mute\":%s,"
        "\"paused\":%s,\"fade_state\":%u,\"pause_gain\":%.4f,\"limiter\":%s,"
        "\"track\":%u,\"lba\":%u,\"in_pregap\":%s,\"track2_pregap_hits\":%llu,"
        "\"xa_active\":%s,\"cdda_verify\":\"%s\","
        "\"guest_frames\":%llu,\"host_frames\":%llu,\"queued_frames\":%u,"
        "\"drift_ms\":%.3f,\"max_abs_drift_ms\":%.3f,"
        "\"clipped\":%llu,\"limiter_engaged\":%llu,\"underruns\":%llu,"
        "\"spu_overflow_drops\":%llu}",
        TK_PLUGIN_ID_AUDIO,
        t.spu_overlay_attached ? "true" : "false",
        t.window_focused ? "true" : "false",
        t.mute_on_focus_loss ? "true" : "false",
        t.paused_target ? "true" : "false",
        (unsigned)t.fade_state,
        (double)t.pause_gain,
        t.limiter_enabled ? "true" : "false",
        (unsigned)t.current_track,
        t.current_lba,
        t.current_in_pregap ? "true" : "false",
        (unsigned long long)t.track2_pregap_hits,
        t.xa_stream_active ? "true" : "false",
        tk_cdda_verify_status_str(t.last_cdda_verify_status),
        (unsigned long long)t.mixer.guest_frames_produced,
        (unsigned long long)t.mixer.host_frames_consumed,
        t.mixer.host_queued_frames,
        t.mixer.drift_ms,
        t.mixer.max_abs_drift_ms,
        (unsigned long long)t.mixer.clipped_samples,
        (unsigned long long)t.mixer.limiter_engaged_samples,
        (unsigned long long)t.mixer.host_underrun_events,
        (unsigned long long)t.spu_overflow_drops);

    if (n < 0) {
        return false;
    }
    if (out_len) {
        *out_len = (size_t)n;
    }
    return buf && buf_cap > (size_t)n;
}

TkAudioMixer *tk_audio_plugin_mixer(void) {
    aud_lock();
    if (!g_aud.initialized) {
        (void)tk_audio_plugin_init();
    }
    aud_unlock();
    return &g_aud.mixer;
}

/* =========================================================================
 * Plugin lifecycle & PSX_MOD_CONSTRUCTOR registration
 * ========================================================================= */

static void tk_audio_on_session_reset(void) {
    aud_lock();
    tk_audio_plugin_reset();
    g_aud.pcm_plugin_active = false;
    /* Defer SPU overlay reattach until first VBlank: if mod_runtime activates
     * plugins (installing mix_plugin_pcm), tk_audio_on_activation clears
     * reattach_pending so we never clobber mod_runtime's mix_plugin_pcm chain. */
    g_aud.reattach_pending = true;
    aud_unlock();
}

static void tk_audio_on_activation(void) {
    aud_lock();
    if (!g_aud.initialized) {
        (void)tk_audio_plugin_init();
    }
    /* mod_runtime_activate_plugins() wires mix_plugin_pcm right before invoking
     * activation callbacks; keep it intact instead of overwriting spu_set_pcm_overlay. */
    g_aud.reattach_pending = false;
    (void)tk_audio_plugin_verify_runtime_cdda(&g_aud.last_verify);
    aud_unlock();
}

static void tk_audio_on_savestate_loaded(void) {
    aud_lock();
    if (!g_aud.initialized) {
        (void)tk_audio_plugin_init();
    }
    /* Re-anchor host-only drift baseline after savestate load; never touch guest SPU. */
    tk_audio_mixer_reset_telemetry(&g_aud.mixer);
    g_aud.bus_block_pending = false;
    g_aud.have_observed_lba = false;
    g_aud.current_str_path = NULL;
    g_aud.host_frames_consumed = 0u;
    g_aud.host_queued_frames = 0u;
    if (!g_aud.pcm_plugin_active && g_aud.spu_overlay_attached) {
        tk_audio_plugin_attach_spu_overlay();
    }
    aud_unlock();
}

static int tk_cmd_audio_cb(const char *args, char *reply, int cap) {
    (void)args;
    if (!reply || cap <= 0) {
        return -1;
    }
    reply[0] = '\0';
    const bool ok = tk_audio_plugin_format_status_json(reply, (size_t)cap, NULL);
    reply[cap - 1] = '\0';
    return ok ? 0 : -1;
}

PSX_MOD_CONSTRUCTOR(tk_audio_plugin_register) {
    (void)tk_audio_plugin_init();
    tk_audio_plugin_attach_spu_overlay();

    (void)psx_mod_register_session_reset_plugin(TK_PLUGIN_ID_AUDIO,
                                                tk_audio_on_session_reset);
    (void)psx_mod_register_activation_plugin(TK_PLUGIN_ID_AUDIO,
                                             tk_audio_on_activation);
    (void)psx_mod_register_vblank_plugin(TK_PLUGIN_ID_AUDIO,
                                         tk_audio_plugin_on_vblank);
    (void)psx_mod_register_pcm_plugin(TK_PLUGIN_ID_AUDIO,
                                      tk_mod_pcm_trampoline);
    (void)psx_mod_register_savestate_plugin(TK_PLUGIN_ID_AUDIO,
                                            tk_audio_on_savestate_loaded);
    (void)psx_mod_register_command(TK_CMD_AUDIO_STATUS, tk_cmd_audio_cb);
}

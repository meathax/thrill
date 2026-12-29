#include "tk_audio_mixer.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define TK_AUDIO_MAX_PAUSE_FADE_MS 5000.0f

#ifndef TK_PI
#define TK_PI 3.14159265358979323846
#endif

/* =========================================================================
 * Verified canonical disc tables for tk-us-19981013-uncensored (SLUS-00752)
 * Derived from work/uncensored-probe/disc-profile-uncensored.json and
 * THRILL_KILL.CUE (14 tracks: 1 MODE2/2352 + 13 AUDIO, Track 2 VIRTUAL
 * PREGAP 00:02:00 [150 disc frames, 0 stored .BIN frames], 266,149 stored
 * sectors, 266,299 logical disc sectors, 14 .STR streams).
 * ========================================================================= */

static const TkCdTrackEntry k_canonical_tracks[TK_CDDA_TRACK_COUNT] = {
    /* num, mode,                  frames, has_i00, index00_lba, index01_lba, virt_pregap, file_start */
    {  1u, TK_CD_TRACK_MODE2_2352, 125616u, false,          0u,          0u,          0u,          0u },
    {  2u, TK_CD_TRACK_AUDIO,       10218u, false,     125616u,     125766u,        150u,     125616u },
    {  3u, TK_CD_TRACK_AUDIO,       11237u, false,     135984u,     135984u,          0u,     135834u },
    {  4u, TK_CD_TRACK_AUDIO,        8261u, false,     147221u,     147221u,          0u,     147071u },
    {  5u, TK_CD_TRACK_AUDIO,       10836u, false,     155482u,     155482u,          0u,     155332u },
    {  6u, TK_CD_TRACK_AUDIO,       12032u, false,     166318u,     166318u,          0u,     166168u },
    {  7u, TK_CD_TRACK_AUDIO,       12292u, false,     178350u,     178350u,          0u,     178200u },
    {  8u, TK_CD_TRACK_AUDIO,       13301u, false,     190642u,     190642u,          0u,     190492u },
    {  9u, TK_CD_TRACK_AUDIO,       11593u, false,     203943u,     203943u,          0u,     203793u },
    { 10u, TK_CD_TRACK_AUDIO,        9777u, false,     215536u,     215536u,          0u,     215386u },
    { 11u, TK_CD_TRACK_AUDIO,       13717u, false,     225313u,     225313u,          0u,     225163u },
    { 12u, TK_CD_TRACK_AUDIO,        3362u, false,     239030u,     239030u,          0u,     238880u },
    { 13u, TK_CD_TRACK_AUDIO,        4346u, false,     242392u,     242392u,          0u,     242242u },
    { 14u, TK_CD_TRACK_AUDIO,       19561u, false,     246738u,     246738u,          0u,     246588u }
};

static const TkStrStreamEntry k_canonical_str_streams[TK_STR_STREAM_COUNT] = {
    { "PSXDATA/TORTURE/TOR_NTSC.STR",   3077u, 18145280u,  8860u },
    { "PSXDATA/JESTER/ODD_NTSC.STR",   12351u,  9828352u,  4799u },
    { "PSXDATA/DOCTOR/DOC_NTSC.STR",   17528u,  9172992u,  4479u },
    { "PSXDATA/DOMINA/DOM_NTSC.STR",   22396u, 17408000u,  8500u },
    { "PSXDATA/APE/APE_NTSC.STR",      31277u,  8970240u,  4380u },
    { "PSXDATA/CANIBAL/CAN_NTSC.STR",  36052u, 13074432u,  6384u },
    { "PSXDATA/CONTORT/EVE_NTSC.STR",  42819u, 10752000u,  5250u },
    { "PSXDATA/FIRE/FIR_NTSC.STR",     48642u,  7127040u,  3480u },
    { "PSXDATA/HAFF/HAF_NTSC.STR",     52414u,  8060928u,  3936u },
    { "PSXDATA/IMP/IMP_NTSC.STR",      56734u, 11190272u,  5464u },
    { "PSXDATA/FRONT/VIRGIN.STR",      63972u,  5140480u,  2510u },
    { "PSXDATA/FRONT/PARADOX.STR",     66482u,  5685248u,  2776u },
    { "PSXDATA/FRONT/CREDITS.STR",     69258u, 92938240u, 45380u },
    { "PSXDATA/FRONT/KRIS.STR",       114638u, 18432000u,  9000u }
};

/* =========================================================================
 * Internal helpers
 * ========================================================================= */

static float tk_clamp_gain(float g) {
    if (!isfinite(g) || g < 0.0f) {
        return 0.0f;
    }
    if (g > TK_AUDIO_MAX_GAIN) {
        return TK_AUDIO_MAX_GAIN;
    }
    return g;
}

static float tk_clamp_threshold(float t) {
    if (!isfinite(t)) {
        return TK_AUDIO_DEFAULT_LIMITER_KNEE;
    }
    if (t < 0.10f) {
        return 0.10f;
    }
    if (t > 0.99f) {
        return 0.99f;
    }
    return t;
}

static double tk_pause_env_to_gain(double env) {
    if (env <= 0.0) {
        return 0.0;
    }
    if (env >= 1.0) {
        return 1.0;
    }
    /* C1-smooth raised-cosine half-cycle: zero slope at both 0 and 1. */
    return 0.5 * (1.0 - cos(TK_PI * env));
}

static double tk_advance_pause_envelope(TkAudioMixer *mixer) {
    const double cur_gain = tk_pause_env_to_gain(mixer->pause_env);
    const double target = mixer->paused_target ? 0.0 : 1.0;

    if (mixer->pause_env == target) {
        mixer->fade_state = mixer->paused_target
            ? TK_AUDIO_FADE_PAUSED
            : TK_AUDIO_FADE_PLAYING;
        return cur_gain;
    }

    double ramp_frames = ((double)mixer->pause_fade_ms * (double)mixer->host_sample_rate) / 1000.0;
    if (ramp_frames < 1.0) {
        mixer->pause_env = target;
        mixer->fade_state = mixer->paused_target
            ? TK_AUDIO_FADE_PAUSED
            : TK_AUDIO_FADE_PLAYING;
        return tk_pause_env_to_gain(mixer->pause_env);
    }

    const double step = 1.0 / ramp_frames;
    if (mixer->paused_target) {
        mixer->pause_env -= step;
        if (mixer->pause_env <= 0.0) {
            mixer->pause_env = 0.0;
            mixer->fade_state = TK_AUDIO_FADE_PAUSED;
        } else {
            mixer->fade_state = TK_AUDIO_FADE_RAMPING_DOWN;
        }
    } else {
        mixer->pause_env += step;
        if (mixer->pause_env >= 1.0) {
            mixer->pause_env = 1.0;
            mixer->fade_state = TK_AUDIO_FADE_PLAYING;
        } else {
            mixer->fade_state = TK_AUDIO_FADE_RAMPING_UP;
        }
    }
    return cur_gain;
}

static double tk_apply_soft_limiter(double x, double threshold, bool *engaged) {
    const double ax = fabs(x);
    if (ax <= threshold) {
        *engaged = false;
        return x;
    }
    *engaged = true;
    const double headroom = 1.0 - threshold;
    const double excess = ax - threshold;
    const double compressed = threshold + headroom * tanh(excess / headroom);
    double out = (x < 0.0) ? -compressed : compressed;
    /* Guard extreme magnitudes where tanh saturates to 1.0 in IEEE-754. */
    if (out > 1.0) {
        out = 1.0;
    } else if (out < -1.0) {
        out = -1.0;
    }
    return out;
}

static int16_t tk_f64_to_i16(double s) {
    const long long q = llround(s * 32767.0);
    if (q > 32767LL) {
        return 32767;
    }
    if (q < -32768LL) {
        return -32768;
    }
    return (int16_t)q;
}

static double tk_process_channel_sample(TkAudioMixer *mixer, double acc) {
    if (!isfinite(acc)) {
        acc = 0.0;
    }

    const float pre_abs = (float)fabs(acc);
    if (pre_abs > mixer->telemetry.peak_pre_limiter) {
        mixer->telemetry.peak_pre_limiter = pre_abs;
    }

    double sample = acc;
    if (mixer->limiter_enabled) {
        bool engaged = false;
        sample = tk_apply_soft_limiter(sample, (double)mixer->limiter_threshold, &engaged);
        if (engaged) {
            mixer->telemetry.limiter_engaged_samples++;
        }
    }

    if (sample > 1.0) {
        mixer->telemetry.clipped_samples++;
        sample = 1.0;
    } else if (sample < -1.0) {
        mixer->telemetry.clipped_samples++;
        sample = -1.0;
    }

    const float post_abs = (float)fabs(sample);
    if (post_abs > mixer->telemetry.peak_post_limiter) {
        mixer->telemetry.peak_post_limiter = post_abs;
    }

    return sample;
}

/* =========================================================================
 * Mixer lifecycle & configuration
 * ========================================================================= */

void tk_audio_mixer_default_config(TkAudioMixerConfig *out_cfg) {
    if (!out_cfg) {
        return;
    }
    memset(out_cfg, 0, sizeof(*out_cfg));
    out_cfg->host_sample_rate = TK_AUDIO_GUEST_SAMPLE_RATE;
    out_cfg->guest_sample_rate = TK_AUDIO_GUEST_SAMPLE_RATE;
    out_cfg->master_gain = 1.0f;
    for (int i = 0; i < TK_AUDIO_BUS_COUNT; ++i) {
        out_cfg->bus_gains[i] = 1.0f;
    }
    out_cfg->limiter_enabled = false;
    out_cfg->limiter_threshold = TK_AUDIO_DEFAULT_LIMITER_KNEE;
    out_cfg->pause_fade_ms = TK_AUDIO_DEFAULT_PAUSE_FADE_MS;
}

int tk_audio_mixer_init(TkAudioMixer *mixer, const TkAudioMixerConfig *cfg) {
    if (!mixer) {
        return -1;
    }
    TkAudioMixerConfig eff;
    if (cfg) {
        eff = *cfg;
    } else {
        tk_audio_mixer_default_config(&eff);
    }

    const uint32_t host_rate = eff.host_sample_rate ? eff.host_sample_rate : TK_AUDIO_GUEST_SAMPLE_RATE;
    const uint32_t guest_rate = eff.guest_sample_rate ? eff.guest_sample_rate : TK_AUDIO_GUEST_SAMPLE_RATE;
    if (host_rate < 8000u || host_rate > 384000u ||
        guest_rate < 8000u || guest_rate > 384000u) {
        return -1;
    }

    memset(mixer, 0, sizeof(*mixer));
    mixer->host_sample_rate = host_rate;
    mixer->guest_sample_rate = guest_rate;

    mixer->master_gain = tk_clamp_gain(eff.master_gain);
    for (int i = 0; i < TK_AUDIO_BUS_COUNT; ++i) {
        mixer->buses[i].gain = tk_clamp_gain(eff.bus_gains[i]);
        mixer->buses[i].muted = false;
    }

    mixer->mute = false;
    mixer->focus_mute = false;
    mixer->limiter_enabled = eff.limiter_enabled;
    mixer->limiter_threshold = tk_clamp_threshold(eff.limiter_threshold);

    if (isfinite(eff.pause_fade_ms) && eff.pause_fade_ms >= 0.0f) {
        mixer->pause_fade_ms = (eff.pause_fade_ms > TK_AUDIO_MAX_PAUSE_FADE_MS)
            ? TK_AUDIO_MAX_PAUSE_FADE_MS
            : eff.pause_fade_ms;
    } else {
        mixer->pause_fade_ms = TK_AUDIO_DEFAULT_PAUSE_FADE_MS;
    }
    mixer->pause_env = 1.0;
    mixer->paused_target = false;
    mixer->fade_state = TK_AUDIO_FADE_PLAYING;
    return 0;
}

int tk_audio_mixer_set_bus_gain(TkAudioMixer *mixer, TkAudioBus bus, float gain) {
    if (!mixer || bus < 0 || bus >= TK_AUDIO_BUS_COUNT) {
        return -1;
    }
    mixer->buses[bus].gain = tk_clamp_gain(gain);
    return 0;
}

float tk_audio_mixer_get_bus_gain(const TkAudioMixer *mixer, TkAudioBus bus) {
    if (!mixer || bus < 0 || bus >= TK_AUDIO_BUS_COUNT) {
        return 0.0f;
    }
    return mixer->buses[bus].gain;
}

int tk_audio_mixer_set_bus_mute(TkAudioMixer *mixer, TkAudioBus bus, bool muted) {
    if (!mixer || bus < 0 || bus >= TK_AUDIO_BUS_COUNT) {
        return -1;
    }
    mixer->buses[bus].muted = muted;
    return 0;
}

bool tk_audio_mixer_get_bus_mute(const TkAudioMixer *mixer, TkAudioBus bus) {
    if (!mixer || bus < 0 || bus >= TK_AUDIO_BUS_COUNT) {
        return true;
    }
    return mixer->buses[bus].muted;
}

void tk_audio_mixer_set_master_gain(TkAudioMixer *mixer, float gain) {
    if (!mixer) {
        return;
    }
    mixer->master_gain = tk_clamp_gain(gain);
}

float tk_audio_mixer_get_master_gain(const TkAudioMixer *mixer) {
    return mixer ? mixer->master_gain : 0.0f;
}

void tk_audio_mixer_set_mute(TkAudioMixer *mixer, bool muted) {
    if (!mixer) {
        return;
    }
    mixer->mute = muted;
}

bool tk_audio_mixer_get_mute(const TkAudioMixer *mixer) {
    return mixer ? mixer->mute : true;
}

void tk_audio_mixer_set_focus_mute(TkAudioMixer *mixer, bool focus_muted) {
    if (!mixer) {
        return;
    }
    mixer->focus_mute = focus_muted;
}

void tk_audio_mixer_set_limiter(TkAudioMixer *mixer, bool enabled, float threshold) {
    if (!mixer) {
        return;
    }
    mixer->limiter_enabled = enabled;
    mixer->limiter_threshold = tk_clamp_threshold(threshold);
}

bool tk_audio_mixer_get_limiter_enabled(const TkAudioMixer *mixer) {
    return mixer ? mixer->limiter_enabled : false;
}

float tk_audio_mixer_get_limiter_threshold(const TkAudioMixer *mixer) {
    return mixer ? mixer->limiter_threshold : TK_AUDIO_DEFAULT_LIMITER_KNEE;
}

void tk_audio_mixer_set_paused(TkAudioMixer *mixer, bool paused) {
    if (!mixer) {
        return;
    }
    mixer->paused_target = paused;
    if (paused) {
        if (mixer->pause_env <= 0.0) {
            mixer->pause_env = 0.0;
            mixer->fade_state = TK_AUDIO_FADE_PAUSED;
        } else {
            mixer->fade_state = TK_AUDIO_FADE_RAMPING_DOWN;
        }
    } else {
        if (mixer->pause_env >= 1.0) {
            mixer->pause_env = 1.0;
            mixer->fade_state = TK_AUDIO_FADE_PLAYING;
        } else {
            mixer->fade_state = TK_AUDIO_FADE_RAMPING_UP;
        }
    }
}

void tk_audio_mixer_snap_paused(TkAudioMixer *mixer, bool paused) {
    if (!mixer) {
        return;
    }
    mixer->paused_target = paused;
    mixer->pause_env = paused ? 0.0 : 1.0;
    mixer->fade_state = paused ? TK_AUDIO_FADE_PAUSED : TK_AUDIO_FADE_PLAYING;
}

TkAudioFadeState tk_audio_mixer_get_fade_state(const TkAudioMixer *mixer) {
    return mixer ? mixer->fade_state : TK_AUDIO_FADE_PAUSED;
}

float tk_audio_mixer_get_pause_gain(const TkAudioMixer *mixer) {
    return mixer ? (float)tk_pause_env_to_gain(mixer->pause_env) : 0.0f;
}

bool tk_audio_mixer_is_pause_silent(const TkAudioMixer *mixer) {
    return mixer && mixer->fade_state == TK_AUDIO_FADE_PAUSED && mixer->pause_env <= 0.0;
}

/* =========================================================================
 * Multi-bus float64/float32 mixing & resampling
 * ========================================================================= */

size_t tk_audio_mixer_mix_f32(TkAudioMixer *mixer,
                              const TkAudioBusBuffersF32 *inputs,
                              size_t frame_count,
                              float *out_f32,
                              int16_t *out_i16) {
    if (!mixer || frame_count == 0u || (!out_f32 && !out_i16)) {
        return 0u;
    }
    mixer->live_gain_valid = false;

    double bus_gain[TK_AUDIO_BUS_COUNT];
    const float *bus_ptr[TK_AUDIO_BUS_COUNT];
    for (int b = 0; b < TK_AUDIO_BUS_COUNT; ++b) {
        bus_ptr[b] = inputs ? inputs->bus[b] : NULL;
        bus_gain[b] = (bus_ptr[b] && !mixer->buses[b].muted)
            ? (double)mixer->buses[b].gain
            : 0.0;
    }

    const double master_scale = (mixer->mute || mixer->focus_mute)
        ? 0.0
        : (double)mixer->master_gain;

    for (size_t i = 0u; i < frame_count; ++i) {
        const double pause_gain = tk_advance_pause_envelope(mixer);
        const double frame_scale = master_scale * pause_gain;
        const size_t idx_l = i * 2u;
        const size_t idx_r = idx_l + 1u;

        double acc_l = 0.0;
        double acc_r = 0.0;
        if (frame_scale > 0.0) {
            for (int b = 0; b < TK_AUDIO_BUS_COUNT; ++b) {
                if (bus_gain[b] > 0.0 && bus_ptr[b]) {
                    const float sl = bus_ptr[b][idx_l];
                    const float sr = bus_ptr[b][idx_r];
                    if (isfinite(sl)) {
                        acc_l += (double)sl * bus_gain[b];
                    }
                    if (isfinite(sr)) {
                        acc_r += (double)sr * bus_gain[b];
                    }
                }
            }
            acc_l *= frame_scale;
            acc_r *= frame_scale;
        }

        const double out_l = tk_process_channel_sample(mixer, acc_l);
        const double out_r = tk_process_channel_sample(mixer, acc_r);

        if (out_f32) {
            out_f32[idx_l] = (float)out_l;
            out_f32[idx_r] = (float)out_r;
        }
        if (out_i16) {
            out_i16[idx_l] = tk_f64_to_i16(out_l);
            out_i16[idx_r] = tk_f64_to_i16(out_r);
        }
    }

    mixer->telemetry.total_frames_mixed += (uint64_t)frame_count;
    return frame_count;
}

size_t tk_audio_mixer_mix_open_f32(TkAudioMixer *mixer,
                                   const TkAudioBusBuffersF32 *inputs,
                                   const float *extra,
                                   size_t frame_count,
                                   float *out_f32) {
    if (!mixer || !inputs || !out_f32 || frame_count == 0u) {
        return 0u;
    }
    double target[TK_AUDIO_BUS_COUNT];
    const double master = (mixer->mute || mixer->focus_mute) ? 0.0 : (double)mixer->master_gain;
    for (int b = 0; b < TK_AUDIO_BUS_COUNT; ++b) {
        target[b] = mixer->buses[b].muted ? 0.0 : (double)mixer->buses[b].gain * master;
        if (!mixer->live_gain_valid) {
            mixer->live_gain[b] = target[b];
        }
    }
    mixer->live_gain_valid = true;

    const double sr = (mixer->host_sample_rate > 0u) ? (double)mixer->host_sample_rate : 44100.0;
    const double alpha = 1.0 - exp(-1.0 / (0.004535 * sr)); /* ~0.005 at 44.1 kHz */

    for (size_t i = 0u; i < frame_count; ++i) {
        const double pause_gain = tk_advance_pause_envelope(mixer);
        double acc[2] = { 0.0, 0.0 };
        for (int b = 0; b < TK_AUDIO_BUS_COUNT; ++b) {
            const double left = target[b] - mixer->live_gain[b];
            mixer->live_gain[b] = fabs(left) < 1e-5 ? target[b] : mixer->live_gain[b] + left * alpha;
            const double g = mixer->live_gain[b] * pause_gain;
            for (int c = 0; c < 2; ++c) {
                const double base_s = inputs->bus[b] ? (double)inputs->bus[b][i * 2u + (size_t)c] : 0.0;
                const double ext_s = (extra && b == TK_AUDIO_BUS_SPU) ? (double)extra[i * 2u + (size_t)c] : 0.0;
                const double s = (isfinite(base_s) ? base_s : 0.0) + (isfinite(ext_s) ? ext_s : 0.0);
                acc[c] += s * g;
            }
        }
        for (int c = 0; c < 2; ++c) {
            const float pre = (float)fabs(acc[c]);
            if (pre > mixer->telemetry.peak_pre_limiter) {
                mixer->telemetry.peak_pre_limiter = pre;
            }
            out_f32[i * 2u + (size_t)c] = (float)acc[c];
        }
    }
    mixer->telemetry.total_frames_mixed += (uint64_t)frame_count;
    return frame_count;
}

size_t tk_audio_mixer_mix_i16(TkAudioMixer *mixer,
                              const TkAudioBusBuffersI16 *inputs,
                              size_t frame_count,
                              float *out_f32,
                              int16_t *out_i16) {
    if (!mixer || frame_count == 0u || (!out_f32 && !out_i16)) {
        return 0u;
    }
    mixer->live_gain_valid = false;

    const double inv_i16 = 1.0 / 32768.0;
    double bus_gain[TK_AUDIO_BUS_COUNT];
    const int16_t *bus_ptr[TK_AUDIO_BUS_COUNT];
    for (int b = 0; b < TK_AUDIO_BUS_COUNT; ++b) {
        bus_ptr[b] = inputs ? inputs->bus[b] : NULL;
        bus_gain[b] = (bus_ptr[b] && !mixer->buses[b].muted)
            ? (double)mixer->buses[b].gain
            : 0.0;
    }

    const double master_scale = (mixer->mute || mixer->focus_mute)
        ? 0.0
        : (double)mixer->master_gain;

    for (size_t i = 0u; i < frame_count; ++i) {
        const double pause_gain = tk_advance_pause_envelope(mixer);
        const double frame_scale = master_scale * pause_gain;
        const size_t idx_l = i * 2u;
        const size_t idx_r = idx_l + 1u;

        double acc_l = 0.0;
        double acc_r = 0.0;
        if (frame_scale > 0.0) {
            for (int b = 0; b < TK_AUDIO_BUS_COUNT; ++b) {
                if (bus_gain[b] > 0.0 && bus_ptr[b]) {
                    acc_l += ((double)bus_ptr[b][idx_l] * inv_i16) * bus_gain[b];
                    acc_r += ((double)bus_ptr[b][idx_r] * inv_i16) * bus_gain[b];
                }
            }
            acc_l *= frame_scale;
            acc_r *= frame_scale;
        }

        const double out_l = tk_process_channel_sample(mixer, acc_l);
        const double out_r = tk_process_channel_sample(mixer, acc_r);

        if (out_f32) {
            out_f32[idx_l] = (float)out_l;
            out_f32[idx_r] = (float)out_r;
        }
        if (out_i16) {
            out_i16[idx_l] = tk_f64_to_i16(out_l);
            out_i16[idx_r] = tk_f64_to_i16(out_r);
        }
    }

    mixer->telemetry.total_frames_mixed += (uint64_t)frame_count;
    return frame_count;
}

size_t tk_audio_mixer_process_postmix_i16(TkAudioMixer *mixer,
                                          int16_t *stereo,
                                          size_t frame_count) {
    return tk_audio_mixer_process_postmix_add_i16(mixer, stereo, NULL, frame_count);
}

size_t tk_audio_mixer_process_postmix_add_i16(TkAudioMixer *mixer,
                                              int16_t *stereo,
                                              const float *extra,
                                              size_t frame_count) {
    if (!mixer || !stereo || frame_count == 0u) {
        return 0u;
    }
    mixer->live_gain_valid = false;

    const double inv_i16 = 1.0 / 32768.0;
    const double master_scale = (mixer->mute || mixer->focus_mute)
        ? 0.0
        : (double)mixer->master_gain;

    for (size_t i = 0u; i < frame_count; ++i) {
        const double pause_gain = tk_advance_pause_envelope(mixer);
        const double frame_scale = master_scale * pause_gain;
        const size_t idx_l = i * 2u;
        const size_t idx_r = idx_l + 1u;

        double acc_l = 0.0;
        double acc_r = 0.0;
        if (frame_scale > 0.0) {
            const double el = (extra && isfinite(extra[idx_l])) ? (double)extra[idx_l] : 0.0;
            const double er = (extra && isfinite(extra[idx_r])) ? (double)extra[idx_r] : 0.0;
            acc_l = ((double)stereo[idx_l] + el) * inv_i16 * frame_scale;
            acc_r = ((double)stereo[idx_r] + er) * inv_i16 * frame_scale;
        }

        const double out_l = tk_process_channel_sample(mixer, acc_l);
        const double out_r = tk_process_channel_sample(mixer, acc_r);
        /* At unity leave the original PCM untouched, including -32768.
         * Keep the envelope and peak telemetry above active in bypass. */
        if (extra || frame_scale != 1.0 || mixer->limiter_enabled) {
            stereo[idx_l] = tk_f64_to_i16(out_l);
            stereo[idx_r] = tk_f64_to_i16(out_r);
        }
    }

    mixer->telemetry.total_frames_mixed += (uint64_t)frame_count;
    return frame_count;
}

size_t tk_audio_mixer_resample_stereo_f32(const float *in_stereo,
                                          size_t in_frames,
                                          uint32_t in_rate,
                                          float *out_stereo,
                                          size_t out_capacity_frames,
                                          uint32_t out_rate) {
    if (!in_stereo || !out_stereo || in_frames == 0u ||
        out_capacity_frames == 0u || in_rate == 0u || out_rate == 0u) {
        return 0u;
    }

    if (in_rate == out_rate) {
        const size_t n = (in_frames < out_capacity_frames) ? in_frames : out_capacity_frames;
        for (size_t i = 0u; i < n * 2u; ++i) {
            out_stereo[i] = isfinite(in_stereo[i]) ? in_stereo[i] : 0.0f;
        }
        return n;
    }

    const double ratio = (double)in_rate / (double)out_rate;
    const double target_d = ((double)in_frames * (double)out_rate) / (double)in_rate;
    size_t target = out_capacity_frames;
    if (isfinite(target_d) && target_d > 0.0 && target_d < (double)out_capacity_frames) {
        target = (size_t)llround(target_d);
        if (target == 0u) {
            target = 1u;
        }
    }
    const size_t out_frames = (target < out_capacity_frames) ? target : out_capacity_frames;

    if (in_frames == 1u) {
        const float l0 = isfinite(in_stereo[0]) ? in_stereo[0] : 0.0f;
        const float r0 = isfinite(in_stereo[1]) ? in_stereo[1] : 0.0f;
        for (size_t i = 0u; i < out_frames; ++i) {
            out_stereo[i * 2u] = l0;
            out_stereo[i * 2u + 1u] = r0;
        }
        return out_frames;
    }

    for (size_t i = 0u; i < out_frames; ++i) {
        const double src_pos = (double)i * ratio;
        size_t i0 = (size_t)src_pos;
        if (i0 >= in_frames) {
            i0 = in_frames - 1u;
        }
        const size_t i1 = (i0 + 1u < in_frames) ? (i0 + 1u) : i0;
        const double frac = (i0 == i1) ? 0.0 : (src_pos - (double)i0);
        const double w0 = 1.0 - frac;

        const double l0 = isfinite(in_stereo[i0 * 2u]) ? (double)in_stereo[i0 * 2u] : 0.0;
        const double l1 = isfinite(in_stereo[i1 * 2u]) ? (double)in_stereo[i1 * 2u] : 0.0;
        const double r0 = isfinite(in_stereo[i0 * 2u + 1u]) ? (double)in_stereo[i0 * 2u + 1u] : 0.0;
        const double r1 = isfinite(in_stereo[i1 * 2u + 1u]) ? (double)in_stereo[i1 * 2u + 1u] : 0.0;

        out_stereo[i * 2u] = (float)(l0 * w0 + l1 * frac);
        out_stereo[i * 2u + 1u] = (float)(r0 * w0 + r1 * frac);
    }
    return out_frames;
}

/* =========================================================================
 * Underrun & host-vs-guest drift telemetry
 * ========================================================================= */

void tk_audio_mixer_record_underrun(TkAudioMixer *mixer, uint32_t missing_frames) {
    if (!mixer) {
        return;
    }
    mixer->telemetry.host_underrun_events++;
    mixer->telemetry.host_underrun_frames += (uint64_t)missing_frames;
}

void tk_audio_mixer_update_drift(TkAudioMixer *mixer,
                                 uint64_t guest_frames_produced,
                                 uint64_t host_frames_consumed,
                                 uint32_t host_queued_frames) {
    if (!mixer || mixer->guest_sample_rate == 0u || mixer->host_sample_rate == 0u) {
        return;
    }

    TkAudioTelemetry *t = &mixer->telemetry;
    t->guest_frames_produced = guest_frames_produced;
    t->host_frames_consumed = host_frames_consumed;
    t->host_queued_frames = host_queued_frames;

    const double guest_sec = (double)guest_frames_produced / (double)mixer->guest_sample_rate;
    const double host_sec = (double)host_frames_consumed / (double)mixer->host_sample_rate;
    const double drift_sec = guest_sec - host_sec;

    t->drift_ms = drift_sec * 1000.0;
    t->drift_samples = drift_sec * (double)mixer->guest_sample_rate;
    t->queued_ms = ((double)host_queued_frames * 1000.0) / (double)mixer->host_sample_rate;

    const double abs_ms = fabs(t->drift_ms);
    if (!t->drift_initialized) {
        t->min_drift_ms = t->drift_ms;
        t->max_drift_ms = t->drift_ms;
        t->max_abs_drift_ms = abs_ms;
        t->drift_initialized = true;
    } else {
        if (t->drift_ms < t->min_drift_ms) {
            t->min_drift_ms = t->drift_ms;
        }
        if (t->drift_ms > t->max_drift_ms) {
            t->max_drift_ms = t->drift_ms;
        }
        if (abs_ms > t->max_abs_drift_ms) {
            t->max_abs_drift_ms = abs_ms;
        }
    }
}

void tk_audio_mixer_get_telemetry(const TkAudioMixer *mixer, TkAudioTelemetry *out) {
    if (!out) {
        return;
    }
    if (!mixer) {
        memset(out, 0, sizeof(*out));
        return;
    }
    *out = mixer->telemetry;
}

void tk_audio_mixer_reset_telemetry(TkAudioMixer *mixer) {
    if (!mixer) {
        return;
    }
    memset(&mixer->telemetry, 0, sizeof(mixer->telemetry));
}

/* =========================================================================
 * CD-DA MSF / LBA & Track Table Verification
 * ========================================================================= */

int tk_cdda_bcd_to_bin(uint8_t bcd, uint8_t *out_bin) {
    if (!out_bin) {
        return -1;
    }
    const uint8_t hi = (uint8_t)(bcd >> 4);
    const uint8_t lo = (uint8_t)(bcd & 0x0Fu);
    if (hi > 9u || lo > 9u) {
        return -1;
    }
    *out_bin = (uint8_t)(hi * 10u + lo);
    return 0;
}

int tk_cdda_bin_to_bcd(uint8_t bin, uint8_t *out_bcd) {
    if (!out_bcd || bin > 99u) {
        return -1;
    }
    *out_bcd = (uint8_t)(((bin / 10u) << 4) | (bin % 10u));
    return 0;
}

int tk_cdda_msf_to_sector(TkCdMsf msf, TkCdMsfKind kind, uint32_t *out_sector) {
    if (!out_sector) {
        return -1;
    }
    if (msf.second >= 60u || msf.frame >= TK_CDDA_FRAMES_PER_SEC) {
        return -1;
    }
    const uint32_t total_frames =
        (uint32_t)msf.minute * (60u * TK_CDDA_FRAMES_PER_SEC) +
        (uint32_t)msf.second * TK_CDDA_FRAMES_PER_SEC +
        (uint32_t)msf.frame;

    if (kind == TK_CD_MSF_ABSOLUTE_DISC) {
        if (total_frames < TK_CDDA_LEADIN_SECTORS) {
            return -1;
        }
        *out_sector = total_frames - TK_CDDA_LEADIN_SECTORS;
        return 0;
    }
    if (kind == TK_CD_MSF_FILE_RELATIVE) {
        *out_sector = total_frames;
        return 0;
    }
    return -1;
}

int tk_cdda_sector_to_msf(uint32_t sector, TkCdMsfKind kind, TkCdMsf *out_msf) {
    if (!out_msf) {
        return -1;
    }
    uint32_t total_frames = sector;
    if (kind == TK_CD_MSF_ABSOLUTE_DISC) {
        if (sector > UINT32_MAX - TK_CDDA_LEADIN_SECTORS) {
            return -1;
        }
        total_frames = sector + TK_CDDA_LEADIN_SECTORS;
    } else if (kind != TK_CD_MSF_FILE_RELATIVE) {
        return -1;
    }

    const uint32_t minutes = total_frames / (60u * TK_CDDA_FRAMES_PER_SEC);
    if (minutes > 255u) {
        return -1;
    }
    const uint32_t rem = total_frames % (60u * TK_CDDA_FRAMES_PER_SEC);
    out_msf->minute = (uint8_t)minutes;
    out_msf->second = (uint8_t)(rem / TK_CDDA_FRAMES_PER_SEC);
    out_msf->frame = (uint8_t)(rem % TK_CDDA_FRAMES_PER_SEC);
    return 0;
}

void tk_cdda_get_canonical_tracks(const TkCdTrackEntry **out_tracks, size_t *out_count) {
    if (out_tracks) {
        *out_tracks = k_canonical_tracks;
    }
    if (out_count) {
        *out_count = TK_CDDA_TRACK_COUNT;
    }
}

void tk_cdda_get_canonical_str_streams(const TkStrStreamEntry **out_streams, size_t *out_count) {
    if (out_streams) {
        *out_streams = k_canonical_str_streams;
    }
    if (out_count) {
        *out_count = TK_STR_STREAM_COUNT;
    }
}

static void tk_cd_set_report(TkCdVerifyReport *r,
                             TkCdVerifyStatus status,
                             uint8_t failing_track,
                             uint32_t expected_lba,
                             uint32_t actual_lba,
                             uint32_t expected_total,
                             uint32_t actual_total,
                             const char *msg) {
    if (!r) {
        return;
    }
    memset(r, 0, sizeof(*r));
    r->status = status;
    r->failing_track = failing_track;
    r->expected_lba = expected_lba;
    r->actual_lba = actual_lba;
    const int64_t diff = (int64_t)actual_lba - (int64_t)expected_lba;
    if (diff > (int64_t)INT32_MAX) {
        r->delta_sectors = INT32_MAX;
    } else if (diff < (int64_t)INT32_MIN) {
        r->delta_sectors = INT32_MIN;
    } else {
        r->delta_sectors = (int32_t)diff;
    }
    r->expected_total_sectors = expected_total;
    r->actual_total_sectors = actual_total;
    if (msg) {
        (void)snprintf(r->message, sizeof(r->message), "%s", msg);
    }
}

static bool tk_is_pregap_shift_delta(int64_t delta) {
    return delta == 150 || delta == -150 || delta == 300 || delta == -300;
}

TkCdVerifyStatus tk_cdda_verify_track_table(const TkCdTrackEntry *tracks,
                                            size_t track_count,
                                            uint32_t leadin_sectors,
                                            TkCdVerifyReport *out_report) {
    char msg[256];

    if (!tracks) {
        tk_cd_set_report(out_report, TK_CD_VERIFY_ERR_INVALID_ARG, 0u, 0u, 0u,
                         TK_CDDA_TOTAL_SECTORS, 0u, "NULL track table");
        return TK_CD_VERIFY_ERR_INVALID_ARG;
    }

    /* Independently verify the 2-second (150-sector) CD-ROM lead-in convention. */
    if (leadin_sectors != TK_CDDA_LEADIN_SECTORS) {
        const TkCdVerifyStatus st = (leadin_sectors == 2u * TK_CDDA_LEADIN_SECTORS || leadin_sectors == 0u)
            ? TK_CD_VERIFY_ERR_DOUBLE_PREGAP_SHIFT
            : TK_CD_VERIFY_ERR_LEADIN_CONVENTION;
        (void)snprintf(msg, sizeof(msg),
                       "Invalid lead-in convention: expected %u sectors (00:02:00), got %u",
                       TK_CDDA_LEADIN_SECTORS, leadin_sectors);
        tk_cd_set_report(out_report, st, 0u, TK_CDDA_LEADIN_SECTORS, leadin_sectors,
                         TK_CDDA_TOTAL_SECTORS, 0u, msg);
        return st;
    }

    if (track_count != TK_CDDA_TRACK_COUNT) {
        (void)snprintf(msg, sizeof(msg),
                       "Track count mismatch for %s: expected %u (1 data + 13 audio), got %zu",
                       TK_CDDA_REVISION_KEY, TK_CDDA_TRACK_COUNT, track_count);
        tk_cd_set_report(out_report, TK_CD_VERIFY_ERR_TRACK_COUNT, 0u,
                         TK_CDDA_TRACK_COUNT, (uint32_t)track_count,
                         TK_CDDA_TOTAL_SECTORS, 0u, msg);
        return TK_CD_VERIFY_ERR_TRACK_COUNT;
    }

    uint32_t running_file_end = 0u;
    uint32_t running_disc_end = 0u;
    for (size_t i = 0u; i < TK_CDDA_TRACK_COUNT; ++i) {
        const TkCdTrackEntry *got = &tracks[i];
        const TkCdTrackEntry *exp = &k_canonical_tracks[i];

        if (got->number != exp->number) {
            (void)snprintf(msg, sizeof(msg),
                           "Track slot %zu has number %u, expected %u",
                           i, got->number, exp->number);
            tk_cd_set_report(out_report, TK_CD_VERIFY_ERR_TRACK_NUMBER, exp->number,
                             exp->index01_lba, got->index01_lba,
                             TK_CDDA_TOTAL_SECTORS, running_file_end, msg);
            return TK_CD_VERIFY_ERR_TRACK_NUMBER;
        }

        if (got->mode != exp->mode) {
            (void)snprintf(msg, sizeof(msg),
                           "Track %u mode mismatch: expected %s",
                           exp->number,
                           exp->mode == TK_CD_TRACK_MODE2_2352 ? "MODE2/2352" : "AUDIO");
            tk_cd_set_report(out_report, TK_CD_VERIFY_ERR_TRACK_MODE, exp->number,
                             exp->index01_lba, got->index01_lba,
                             TK_CDDA_TOTAL_SECTORS, running_file_end, msg);
            return TK_CD_VERIFY_ERR_TRACK_MODE;
        }

        /* Catch double-counting pregap as BOTH stored INDEX 00 and virtual PREGAP. */
        if (got->has_index00 && got->virtual_pregap_frames != 0u) {
            const uint64_t shifted64 = (uint64_t)got->index01_lba + (uint64_t)got->virtual_pregap_frames;
            const uint32_t shifted = (shifted64 > (uint64_t)UINT32_MAX) ? UINT32_MAX : (uint32_t)shifted64;
            (void)snprintf(msg, sizeof(msg),
                           "Track %u sets both stored INDEX 00 and %u virtual PREGAP frames "
                           "(double-counting pregap by +%u sectors)",
                           exp->number, got->virtual_pregap_frames, got->virtual_pregap_frames);
            tk_cd_set_report(out_report, TK_CD_VERIFY_ERR_DOUBLE_PREGAP_SHIFT, exp->number,
                             exp->index01_lba, shifted,
                             TK_CDDA_TOTAL_SECTORS, running_file_end, msg);
            return TK_CD_VERIFY_ERR_DOUBLE_PREGAP_SHIFT;
        }

        /* Verify stored vs virtual pregap model: SLUS-00752 uses VIRTUAL PREGAP 00:02:00
         * on Track 2 (0 stored .BIN frames, +150 logical disc frames), NOT stored INDEX 00. */
        if (got->has_index00 != exp->has_index00) {
            (void)snprintf(msg, sizeof(msg),
                           "Track %u pregap storage mismatch: expected virtual PREGAP (has_index00=false), "
                           "got stored INDEX 00 (%u -> %u)",
                           exp->number, got->index00_lba, got->index01_lba);
            tk_cd_set_report(out_report, TK_CD_VERIFY_ERR_PREGAP_MISMATCH, exp->number,
                             exp->index00_lba, got->index00_lba,
                             TK_CDDA_TOTAL_SECTORS, running_file_end, msg);
            return TK_CD_VERIFY_ERR_PREGAP_MISMATCH;
        }

        if (got->virtual_pregap_frames != exp->virtual_pregap_frames) {
            const int64_t delta = (int64_t)got->virtual_pregap_frames - (int64_t)exp->virtual_pregap_frames;
            const TkCdVerifyStatus st = (delta > 0 && tk_is_pregap_shift_delta(delta))
                ? TK_CD_VERIFY_ERR_DOUBLE_PREGAP_SHIFT
                : TK_CD_VERIFY_ERR_PREGAP_MISMATCH;
            (void)snprintf(msg, sizeof(msg),
                           "Track %u virtual PREGAP mismatch: expected %u frames, got %u (delta %+lld)",
                           exp->number, exp->virtual_pregap_frames, got->virtual_pregap_frames,
                           (long long)delta);
            tk_cd_set_report(out_report, st, exp->number,
                             exp->virtual_pregap_frames, got->virtual_pregap_frames,
                             TK_CDDA_TOTAL_SECTORS, running_file_end, msg);
            return st;
        }

        /* Verify stored .BIN file_start_frame (virtual PREGAP adds 0 stored file frames!). */
        if (got->file_start_frame != exp->file_start_frame) {
            const int64_t delta = (int64_t)got->file_start_frame - (int64_t)exp->file_start_frame;
            const TkCdVerifyStatus st = tk_is_pregap_shift_delta(delta)
                ? TK_CD_VERIFY_ERR_DOUBLE_PREGAP_SHIFT
                : TK_CD_VERIFY_ERR_BOUNDARY_MISMATCH;
            (void)snprintf(msg, sizeof(msg),
                           "Track %u stored file_start_frame mismatch: expected %u, got %u (delta %+lld sectors)",
                           exp->number, exp->file_start_frame, got->file_start_frame, (long long)delta);
            tk_cd_set_report(out_report, st, exp->number,
                             exp->file_start_frame, got->file_start_frame,
                             TK_CDDA_TOTAL_SECTORS, running_file_end, msg);
            return st;
        }

        if (got->file_start_frame != running_file_end) {
            (void)snprintf(msg, sizeof(msg),
                           "Track %u stored .BIN stream non-contiguous: starts at %u, previous ended at %u",
                           exp->number, got->file_start_frame, running_file_end);
            tk_cd_set_report(out_report, TK_CD_VERIFY_ERR_BOUNDARY_MISMATCH, exp->number,
                             running_file_end, got->file_start_frame,
                             TK_CDDA_TOTAL_SECTORS, running_file_end, msg);
            return TK_CD_VERIFY_ERR_BOUNDARY_MISMATCH;
        }

        /* Verify Track 2's virtual pregap start (index00_lba == 125616) and INDEX 01 (125766). */
        if (got->index00_lba != exp->index00_lba) {
            const int64_t delta = (int64_t)got->index00_lba - (int64_t)exp->index00_lba;
            const TkCdVerifyStatus st = tk_is_pregap_shift_delta(delta)
                ? TK_CD_VERIFY_ERR_DOUBLE_PREGAP_SHIFT
                : TK_CD_VERIFY_ERR_PREGAP_MISMATCH;
            (void)snprintf(msg, sizeof(msg),
                           "Track %u pregap/start LBA mismatch: expected %u, got %u (delta %+lld)",
                           exp->number, exp->index00_lba, got->index00_lba, (long long)delta);
            tk_cd_set_report(out_report, st, exp->number,
                             exp->index00_lba, got->index00_lba,
                             TK_CDDA_TOTAL_SECTORS, running_file_end, msg);
            return st;
        }

        if (got->index01_lba != exp->index01_lba) {
            const int64_t delta = (int64_t)got->index01_lba - (int64_t)exp->index01_lba;
            const TkCdVerifyStatus st = tk_is_pregap_shift_delta(delta)
                ? TK_CD_VERIFY_ERR_DOUBLE_PREGAP_SHIFT
                : TK_CD_VERIFY_ERR_BOUNDARY_MISMATCH;
            (void)snprintf(msg, sizeof(msg),
                           "Track %u logical disc INDEX 01 LBA mismatch: expected %u, got %u (delta %+lld sectors)",
                           exp->number, exp->index01_lba, got->index01_lba, (long long)delta);
            tk_cd_set_report(out_report, st, exp->number,
                             exp->index01_lba, got->index01_lba,
                             TK_CDDA_TOTAL_SECTORS, running_file_end, msg);
            return st;
        }

        if (got->index00_lba != running_disc_end ||
            (uint64_t)got->index01_lba != (uint64_t)running_disc_end + (uint64_t)got->virtual_pregap_frames) {
            const uint64_t exp_disc64 = (uint64_t)running_disc_end + (uint64_t)got->virtual_pregap_frames;
            const uint32_t exp_disc = (exp_disc64 > (uint64_t)UINT32_MAX) ? UINT32_MAX : (uint32_t)exp_disc64;
            (void)snprintf(msg, sizeof(msg),
                           "Track %u logical disc span non-contiguous: expected %u (+%u pregap), got %u -> %u",
                           exp->number, running_disc_end, got->virtual_pregap_frames,
                           got->index00_lba, got->index01_lba);
            tk_cd_set_report(out_report, TK_CD_VERIFY_ERR_BOUNDARY_MISMATCH, exp->number,
                             exp_disc, got->index01_lba,
                             TK_CDDA_TOTAL_SECTORS, running_file_end, msg);
            return TK_CD_VERIFY_ERR_BOUNDARY_MISMATCH;
        }

        if (got->frames != exp->frames) {
            (void)snprintf(msg, sizeof(msg),
                           "Track %u stored length mismatch: expected %u frames, got %u",
                           exp->number, exp->frames, got->frames);
            tk_cd_set_report(out_report, TK_CD_VERIFY_ERR_LENGTH_MISMATCH, exp->number,
                             exp->frames, got->frames,
                             TK_CDDA_TOTAL_SECTORS, running_file_end, msg);
            return TK_CD_VERIFY_ERR_LENGTH_MISMATCH;
        }

        /* Round-trip check BOTH file-relative MSF <-> file_start_frame AND
         * absolute disc MSF <-> logical disc index01_lba (single 150 lead-in). */
        TkCdMsf file_msf, abs_msf;
        uint32_t rt_file = 0u, rt_disc = 0u;
        if (tk_cdda_sector_to_msf(got->file_start_frame, TK_CD_MSF_FILE_RELATIVE, &file_msf) != 0 ||
            tk_cdda_msf_to_sector(file_msf, TK_CD_MSF_FILE_RELATIVE, &rt_file) != 0 ||
            rt_file != got->file_start_frame ||
            tk_cdda_sector_to_msf(got->index01_lba, TK_CD_MSF_ABSOLUTE_DISC, &abs_msf) != 0 ||
            tk_cdda_msf_to_sector(abs_msf, TK_CD_MSF_ABSOLUTE_DISC, &rt_disc) != 0 ||
            rt_disc != got->index01_lba) {
            tk_cd_set_report(out_report, TK_CD_VERIFY_ERR_LEADIN_CONVENTION, exp->number,
                             got->index01_lba, rt_disc,
                             TK_CDDA_TOTAL_SECTORS, running_file_end,
                             "MSF <-> LBA round-trip failed");
            return TK_CD_VERIFY_ERR_LEADIN_CONVENTION;
        }

        if ((uint64_t)running_file_end + (uint64_t)got->frames > (uint64_t)UINT32_MAX ||
            (uint64_t)got->index01_lba + (uint64_t)got->frames > (uint64_t)UINT32_MAX) {
            tk_cd_set_report(out_report, TK_CD_VERIFY_ERR_TOTAL_SECTORS, exp->number,
                             TK_CDDA_TOTAL_SECTORS, UINT32_MAX,
                             TK_CDDA_TOTAL_SECTORS, UINT32_MAX, "Track sector sum overflow");
            return TK_CD_VERIFY_ERR_TOTAL_SECTORS;
        }
        running_file_end += got->frames;
        running_disc_end = got->index01_lba + got->frames;
    }

    if (running_file_end != TK_CDDA_TOTAL_SECTORS ||
        running_disc_end != TK_CDDA_TOTAL_DISC_SECTORS) {
        (void)snprintf(msg, sizeof(msg),
                       "Total sector count mismatch: expected %u stored / %u disc, got %u stored / %u disc",
                       TK_CDDA_TOTAL_SECTORS, TK_CDDA_TOTAL_DISC_SECTORS,
                       running_file_end, running_disc_end);
        tk_cd_set_report(out_report, TK_CD_VERIFY_ERR_TOTAL_SECTORS, 0u,
                         TK_CDDA_TOTAL_SECTORS, running_file_end,
                         TK_CDDA_TOTAL_SECTORS, running_file_end, msg);
        return TK_CD_VERIFY_ERR_TOTAL_SECTORS;
    }

    tk_cd_set_report(out_report, TK_CD_VERIFY_OK, 0u,
                     0u, 0u, TK_CDDA_TOTAL_SECTORS, running_file_end,
                     "Verified 14 tracks, 150-sector lead-in, Track 2 virtual PREGAP 00:02:00 "
                     "(file 125616 -> disc 125766, abs 27:58:66), 266149 stored sectors");
    return TK_CD_VERIFY_OK;
}

TkCdVerifyStatus tk_cdda_verify_track_abs_msf(uint8_t track_number,
                                              TkCdMsf abs_msf,
                                              TkCdVerifyReport *out_report) {
    char msg[256];
    if (track_number < 1u || track_number > TK_CDDA_TRACK_COUNT) {
        tk_cd_set_report(out_report, TK_CD_VERIFY_ERR_TRACK_NUMBER, track_number,
                         0u, 0u, TK_CDDA_TOTAL_SECTORS, TK_CDDA_TOTAL_SECTORS,
                         "Track number out of range (expected 1..14)");
        return TK_CD_VERIFY_ERR_TRACK_NUMBER;
    }

    uint32_t actual_lba = 0u;
    if (tk_cdda_msf_to_sector(abs_msf, TK_CD_MSF_ABSOLUTE_DISC, &actual_lba) != 0) {
        tk_cd_set_report(out_report, TK_CD_VERIFY_ERR_LEADIN_CONVENTION, track_number,
                         k_canonical_tracks[track_number - 1u].index01_lba, 0u,
                         TK_CDDA_TOTAL_SECTORS, TK_CDDA_TOTAL_SECTORS,
                         "Invalid absolute disc MSF (must be >= 00:02:00 with SS<60, FF<75)");
        return TK_CD_VERIFY_ERR_LEADIN_CONVENTION;
    }

    const uint32_t expected_lba = k_canonical_tracks[track_number - 1u].index01_lba;
    if (actual_lba != expected_lba) {
        const int64_t delta = (int64_t)actual_lba - (int64_t)expected_lba;
        const bool is_shift = tk_is_pregap_shift_delta(delta);
        const TkCdVerifyStatus st = is_shift
            ? TK_CD_VERIFY_ERR_DOUBLE_PREGAP_SHIFT
            : TK_CD_VERIFY_ERR_BOUNDARY_MISMATCH;
        (void)snprintf(msg, sizeof(msg),
                       "Track %u abs MSF %02u:%02u:%02u resolves to disc LBA %u, expected %u "
                       "(delta %+lld sectors%s)",
                       track_number, abs_msf.minute, abs_msf.second, abs_msf.frame,
                       actual_lba, expected_lba, (long long)delta,
                       is_shift ? " -- lead-in/virtual-pregap shift!" : "");
        tk_cd_set_report(out_report, st, track_number,
                         expected_lba, actual_lba,
                         TK_CDDA_TOTAL_SECTORS, TK_CDDA_TOTAL_SECTORS, msg);
        return st;
    }

    (void)snprintf(msg, sizeof(msg),
                   "Track %u abs MSF %02u:%02u:%02u verified at disc LBA %u (file frame %u)",
                   track_number, abs_msf.minute, abs_msf.second, abs_msf.frame,
                   actual_lba, k_canonical_tracks[track_number - 1u].file_start_frame);
    tk_cd_set_report(out_report, TK_CD_VERIFY_OK, track_number,
                     expected_lba, actual_lba,
                     TK_CDDA_TOTAL_SECTORS, TK_CDDA_TOTAL_SECTORS, msg);
    return TK_CD_VERIFY_OK;
}

int tk_cdda_find_track_for_lba(const TkCdTrackEntry *tracks,
                               size_t track_count,
                               uint32_t lba,
                               uint8_t *out_track,
                               bool *out_in_pregap) {
    if (!tracks || track_count == 0u) {
        return -1;
    }
    for (size_t i = 0u; i < track_count; ++i) {
        const TkCdTrackEntry *t = &tracks[i];
        const bool has_pregap = t->has_index00 || (t->virtual_pregap_frames > 0u);
        const uint64_t start = has_pregap ? (uint64_t)t->index00_lba : (uint64_t)t->index01_lba;
        const uint64_t end = t->has_index00
            ? ((uint64_t)t->index00_lba + (uint64_t)t->frames)
            : ((uint64_t)t->index01_lba + (uint64_t)t->frames);
        if ((uint64_t)lba >= start && (uint64_t)lba < end) {
            if (out_track) {
                *out_track = t->number;
            }
            if (out_in_pregap) {
                *out_in_pregap = (has_pregap && lba < t->index01_lba);
            }
            return 0;
        }
    }
    return -1;
}

int tk_cdda_disc_lba_to_file_frame(const TkCdTrackEntry *tracks,
                                   size_t track_count,
                                   uint32_t disc_lba,
                                   uint32_t *out_file_frame,
                                   bool *out_in_virtual_pregap) {
    if (!tracks || track_count == 0u) {
        return -1;
    }
    for (size_t i = 0u; i < track_count; ++i) {
        const TkCdTrackEntry *t = &tracks[i];
        const bool has_virt = (t->virtual_pregap_frames > 0u);
        const bool has_pregap = t->has_index00 || has_virt;
        const uint64_t start = has_pregap ? (uint64_t)t->index00_lba : (uint64_t)t->index01_lba;
        const uint64_t end = t->has_index00
            ? ((uint64_t)t->index00_lba + (uint64_t)t->frames)
            : ((uint64_t)t->index01_lba + (uint64_t)t->frames);
        if ((uint64_t)disc_lba >= start && (uint64_t)disc_lba < end) {
            if (has_virt && disc_lba < t->index01_lba) {
                if (out_in_virtual_pregap) {
                    *out_in_virtual_pregap = true;
                }
                if (out_file_frame) {
                    *out_file_frame = UINT32_MAX;
                }
                return 0;
            }
            if (out_in_virtual_pregap) {
                *out_in_virtual_pregap = false;
            }
            if (out_file_frame) {
                if (t->has_index00) {
                    *out_file_frame = t->file_start_frame + (disc_lba - t->index00_lba);
                } else {
                    *out_file_frame = t->file_start_frame + (disc_lba - t->index01_lba);
                }
            }
            return 0;
        }
    }
    return -1;
}

const TkStrStreamEntry *tk_cdda_find_str_stream_by_lba(uint32_t lba) {
    for (size_t i = 0u; i < TK_STR_STREAM_COUNT; ++i) {
        const TkStrStreamEntry *s = &k_canonical_str_streams[i];
        const uint64_t end = (uint64_t)s->lba + (uint64_t)s->sector_count;
        if ((uint64_t)lba >= (uint64_t)s->lba && (uint64_t)lba < end) {
            return s;
        }
    }
    return NULL;
}

const char *tk_cdda_verify_status_str(TkCdVerifyStatus status) {
    switch (status) {
        case TK_CD_VERIFY_OK:                      return "OK";
        case TK_CD_VERIFY_ERR_INVALID_ARG:         return "INVALID_ARG";
        case TK_CD_VERIFY_ERR_LEADIN_CONVENTION:   return "LEADIN_CONVENTION";
        case TK_CD_VERIFY_ERR_TRACK_COUNT:         return "TRACK_COUNT";
        case TK_CD_VERIFY_ERR_TRACK_NUMBER:        return "TRACK_NUMBER";
        case TK_CD_VERIFY_ERR_TRACK_MODE:          return "TRACK_MODE";
        case TK_CD_VERIFY_ERR_DOUBLE_PREGAP_SHIFT: return "DOUBLE_PREGAP_SHIFT";
        case TK_CD_VERIFY_ERR_PREGAP_MISMATCH:     return "PREGAP_MISMATCH";
        case TK_CD_VERIFY_ERR_BOUNDARY_MISMATCH:   return "BOUNDARY_MISMATCH";
        case TK_CD_VERIFY_ERR_LENGTH_MISMATCH:     return "LENGTH_MISMATCH";
        case TK_CD_VERIFY_ERR_TOTAL_SECTORS:       return "TOTAL_SECTORS";
        default:                                   return "UNKNOWN";
    }
}

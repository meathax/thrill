#ifndef TK_AUDIO_PLUGIN_H
#define TK_AUDIO_PLUGIN_H

#include "tk_audio_mixer.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct TkAudioSettings;

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * Thrill Kill (tk-us-19981013-uncensored / SLUS-00752) Runtime Audio Plugin
 *
 * Wires TkAudioMixer onto psxrecomp's post-mix SPU/CD-DA hooks:
 *   - spu_set_pcm_overlay / psx_mod_register_pcm_plugin (post-mix 44.1 kHz S16)
 *   - mod_runtime_cdda_* (14-track MSF / Track 2 virtual PREGAP 00:02:00:
 *     stored file frame 125616 -> logical disc LBA 125766, abs 27:58:66;
 *     14 .STR movie streams)
 *   - psx_mod_register_vblank_plugin (CD-DA / XA / drift telemetry)
 *   - psx_mod_register_session_reset_plugin (host-only clean reset)
 *
 * Strictly outside guest SPU/CD-ROM simulation state: NEVER modifies guest
 * clocks, ADPCM voices, ADSR envelopes, reverb RAM, or simulation speed.
 * ========================================================================= */

#define TK_PLUGIN_ID_AUDIO          "thrillkill.audio-plugin"
#define TK_CMD_AUDIO_STATUS         "tk_audio"
#define TK_AUDIO_CDDA_LOG_CAP       64u

typedef struct TkAudioCddaEvent {
    uint64_t    seq;
    uint32_t    vblank;
    uint32_t    lba;              /* logical disc LBA (0..266298) */
    uint32_t    file_frame;       /* stored .BIN frame (0..266148), UINT32_MAX in virtual PREGAP */
    uint8_t     track_number;     /* 1..14, or 0 if unmapped */
    bool        in_track2_pregap; /* true when lba in [125616, 125766) (virtual PREGAP 00:02:00) */
    bool        playing;
    bool        xa_active;
    bool        using_mod_override;
    TkCdMsf     abs_disc_msf;     /* +150 lead-in convention from logical disc LBA */
    TkCdMsf     file_rel_msf;     /* 0-based stored .BIN frame MSF ({0,0,0} in virtual PREGAP) */
    const char *str_stream_path;  /* non-NULL if LBA matches one of 14 STR streams */
} TkAudioCddaEvent;

typedef struct TkAudioPluginTelemetry {
    bool             initialized;
    bool             spu_overlay_attached;
    bool             window_focused;
    bool             mute_on_focus_loss;
    bool             paused_target;
    TkAudioFadeState fade_state;
    float            pause_gain;
    bool             limiter_enabled;
    float            limiter_threshold;

    /* CD-DA & Track 2 pregap audit state */
    uint8_t          current_track;
    uint32_t         current_lba;
    bool             current_in_pregap;
    bool             xa_stream_active;
    uint64_t         cdda_event_count;
    uint64_t         track2_pregap_hits;
    uint64_t         str_stream_hits;
    int              mod_cdda_override_tracks;
    TkCdVerifyStatus last_cdda_verify_status;
    char             last_cdda_verify_msg[256];

    /* Guest-vs-host timing & mixer stats (observational only) */
    uint64_t         vblank_count;
    uint64_t         pcm_overlay_blocks;
    uint64_t         spu_overflow_drops;
    TkAudioTelemetry mixer;
} TkAudioPluginTelemetry;

/* Lifecycle & wiring */
bool tk_audio_plugin_init(void);
void tk_audio_plugin_reset(void);
void tk_audio_plugin_attach_spu_overlay(void);

/* Live PC SETTINGS & window/pause state controls */
void tk_audio_plugin_apply_settings(const struct TkAudioSettings *settings);

/* The high quality renderer of the engine (tk_audio_hq.c connects them): it
 * gives effects, music and film sound separately, so each has its own volume,
 * and process_pcm() leaves the block it rendered alone. set_enhanced gets the
 * player's choice whenever settings apply. */
void tk_audio_plugin_mix_buses(const float *effects, const float *music, const float *film,
                               float *out, uint32_t frames);
void tk_audio_plugin_set_enhanced_hook(void (*set_enhanced)(int on));
void tk_audio_plugin_set_paused(bool paused);
void tk_audio_plugin_set_window_focused(bool focused);
void tk_audio_plugin_set_mute_on_focus_loss(bool enabled);
void tk_audio_plugin_set_limiter(bool enabled, float threshold);
void tk_audio_plugin_set_master_gain(float gain);
void tk_audio_plugin_set_mute(bool muted);

/* Post-mix SPU overlay callback & optional separable-bus mix path */
void   tk_audio_plugin_process_pcm(int16_t *stereo, uint32_t frames);
/* One extra source mixed on the already-mixed path only. busy() == 0 keeps the
 * bit-exact bypass. mix() adds interleaved floats, full scale 32768. */
typedef int  (*TkAudioExtraBusyFn)(void);
typedef void (*TkAudioExtraMixFn)(float *stereo, uint32_t frames, float gain);
void   tk_audio_plugin_set_extra(TkAudioExtraBusyFn busy, TkAudioExtraMixFn mix);

/* VBlank observer, CD-DA Track 1..14 / Track 2 virtual pregap logging & TOC verification */
void             tk_audio_plugin_on_vblank(void);
void             tk_audio_plugin_observe_cdda_lba(uint32_t lba, bool playing);
TkCdVerifyStatus tk_audio_plugin_verify_runtime_cdda(TkCdVerifyReport *out_report);
size_t           tk_audio_plugin_get_cdda_log(TkAudioCddaEvent *out,
                                              size_t max_events,
                                              uint64_t *out_total_events);

/* Host-side audio drain & drift telemetry feed (observational only) */
void tk_audio_plugin_note_host_consumed(uint64_t host_frames_consumed,
                                        uint32_t host_queued_frames,
                                        uint32_t underrun_frames);

/* Introspection & diagnostics */
void          tk_audio_plugin_get_telemetry(TkAudioPluginTelemetry *out);
bool          tk_audio_plugin_format_status_json(char *buf,
                                                 size_t buf_cap,
                                                 size_t *out_len);
TkAudioMixer *tk_audio_plugin_mixer(void);

#ifdef __cplusplus
}
#endif

#endif /* TK_AUDIO_PLUGIN_H */

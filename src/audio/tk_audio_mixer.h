#ifndef TK_AUDIO_MIXER_H
#define TK_AUDIO_MIXER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * Thrill Kill (tk-us-19981013-uncensored / SLUS-00752) Host Audio Bus Mixer
 * & CD-DA Verifier
 *
 * Architectural contract (THRILL_KILL_PC_PLAN.md Section 10):
 * - Sits strictly OUTSIDE guest SPU, CD-ROM, XA, and MDEC state.
 * - Never modifies simulation speed or guest clocks to correct audio drift.
 * - Separable buses: SPU (effects/voices/VH+VB), CD-DA (13 audio tracks,
 *   Tracks 2..14), and XA/STR interleaved movie audio (14 .STR streams).
 * - Accumulates in float64/float32 headroom before optional soft-knee limiter
 *   and int16 conversion; counts clipped samples and host underruns separately.
 * - Smooth 15 ms pause fade envelope on PC SETTINGS pause/resume to eliminate
 *   clicks, pops, and audio bursts.
 * - CD-DA MSF <-> LBA verification enforces the 150-sector (2-second) CD
 *   lead-in convention (00:02:00) independently of Track 2's VIRTUAL
 *   PREGAP 00:02:00 (+150 logical disc frames, 0 stored .BIN frames:
 *   file_start_frame = 125616 -> logical disc INDEX 01 LBA = 125766 ->
 *   absolute disc MSF = 27:58:66), catching any missing or double-150 shift.
 * ========================================================================= */

#define TK_AUDIO_GUEST_SAMPLE_RATE      44100u
#define TK_AUDIO_CHANNELS               2u
#define TK_AUDIO_DEFAULT_PAUSE_FADE_MS  15.0f
#define TK_AUDIO_DEFAULT_LIMITER_KNEE   0.85f
#define TK_AUDIO_MAX_GAIN               4.0f

#define TK_CDDA_REVISION_KEY            "tk-us-19981013-uncensored"
#define TK_CDDA_FRAMES_PER_SEC          75u
#define TK_CDDA_LEADIN_SECTORS          150u
#define TK_CDDA_TRACK2_VIRTUAL_PREGAP   150u
#define TK_CDDA_TRACK2_STORED_PREGAP    0u
#define TK_CDDA_TRACK_COUNT             14u
#define TK_CDDA_AUDIO_TRACK_COUNT       13u
#define TK_CDDA_TOTAL_SECTORS           266149u /* stored .BIN sectors (625,982,448 / 2352) */
#define TK_CDDA_TOTAL_DISC_SECTORS      266299u /* logical disc sectors incl. 150 virtual PREGAP */
#define TK_STR_STREAM_COUNT             14u

typedef enum TkAudioBus {
    TK_AUDIO_BUS_SPU      = 0, /* Guest SPU voices, effects, VH/VB banks */
    TK_AUDIO_BUS_CDDA     = 1, /* Red Book CD-DA music (Tracks 2..14)    */
    TK_AUDIO_BUS_XA_MOVIE = 2, /* Interleaved XA/STR movie audio         */
    TK_AUDIO_BUS_COUNT    = 3
} TkAudioBus;

typedef enum TkAudioFadeState {
    TK_AUDIO_FADE_PLAYING      = 0,
    TK_AUDIO_FADE_RAMPING_DOWN = 1,
    TK_AUDIO_FADE_PAUSED       = 2,
    TK_AUDIO_FADE_RAMPING_UP   = 3
} TkAudioFadeState;

typedef struct TkAudioBusState {
    float gain;
    bool  muted;
} TkAudioBusState;

typedef struct TkAudioMixerConfig {
    uint32_t host_sample_rate;   /* 0 -> defaults to 44100 Hz              */
    uint32_t guest_sample_rate;  /* 0 -> defaults to 44100 Hz              */
    float    master_gain;        /* default 1.0f                           */
    float    bus_gains[TK_AUDIO_BUS_COUNT];
    bool     limiter_enabled;    /* optional, default false (transparent)  */
    float    limiter_threshold;  /* soft-knee start in [0.1, 0.99], def 0.85 */
    float    pause_fade_ms;      /* default 15.0f ms                       */
} TkAudioMixerConfig;

typedef struct TkAudioBusBuffersF32 {
    /* Interleaved stereo L/R float32 buffers of length (frame_count * 2).
     * Any bus pointer may be NULL to represent silence on that bus. */
    const float *bus[TK_AUDIO_BUS_COUNT];
} TkAudioBusBuffersF32;

typedef struct TkAudioBusBuffersI16 {
    /* Interleaved stereo L/R signed 16-bit PCM buffers (frame_count * 2).
     * Any bus pointer may be NULL to represent silence on that bus. */
    const int16_t *bus[TK_AUDIO_BUS_COUNT];
} TkAudioBusBuffersI16;

typedef struct TkAudioTelemetry {
    uint64_t total_frames_mixed;
    uint64_t clipped_samples;         /* hard-clipped channel samples (>1.0) */
    uint64_t limiter_engaged_samples; /* channel samples compressed by knee  */
    uint64_t host_underrun_events;    /* counted separately from clipping    */
    uint64_t host_underrun_frames;    /* total silence frames inserted       */
    float    peak_pre_limiter;        /* peak abs sample before limiter      */
    float    peak_post_limiter;       /* peak abs sample after limiter       */

    /* Host-vs-guest drift telemetry (observational only; NEVER alters sim). */
    uint64_t guest_frames_produced;
    uint64_t host_frames_consumed;
    uint32_t host_queued_frames;
    double   drift_ms;                /* (guest_time - host_time) in ms      */
    double   drift_samples;           /* drift expressed in guest samples    */
    double   min_drift_ms;
    double   max_drift_ms;
    double   max_abs_drift_ms;
    double   queued_ms;
    bool     drift_initialized;
} TkAudioTelemetry;

typedef struct TkAudioMixer {
    uint32_t         host_sample_rate;
    uint32_t         guest_sample_rate;
    TkAudioBusState  buses[TK_AUDIO_BUS_COUNT];
    float            master_gain;
    bool             mute;
    bool             focus_mute;
    bool             limiter_enabled;
    float            limiter_threshold;

    /* Pause fade envelope state (smooth raised-cosine 15 ms ramp). */
    float            pause_fade_ms;
    double           pause_env;       /* linear progress in [0.0, 1.0]       */
    double           live_gain[TK_AUDIO_BUS_COUNT]; /* bus * master gains on their way, for mix_open */
    bool             live_gain_valid;
    bool             paused_target;
    TkAudioFadeState fade_state;

    TkAudioTelemetry telemetry;
} TkAudioMixer;

/* Return sensible defaults (44.1 kHz, unity gains, 15 ms pause fade, limiter off). */
void tk_audio_mixer_default_config(TkAudioMixerConfig *out_cfg);

/* Initialize mixer; cfg may be NULL for defaults. Returns 0 on success. */
int tk_audio_mixer_init(TkAudioMixer *mixer, const TkAudioMixerConfig *cfg);

/* Per-bus and master gain / mute controls. */
int   tk_audio_mixer_set_bus_gain(TkAudioMixer *mixer, TkAudioBus bus, float gain);
float tk_audio_mixer_get_bus_gain(const TkAudioMixer *mixer, TkAudioBus bus);
int   tk_audio_mixer_set_bus_mute(TkAudioMixer *mixer, TkAudioBus bus, bool muted);
bool  tk_audio_mixer_get_bus_mute(const TkAudioMixer *mixer, TkAudioBus bus);

void  tk_audio_mixer_set_master_gain(TkAudioMixer *mixer, float gain);
float tk_audio_mixer_get_master_gain(const TkAudioMixer *mixer);
void  tk_audio_mixer_set_mute(TkAudioMixer *mixer, bool muted);
bool  tk_audio_mixer_get_mute(const TkAudioMixer *mixer);
void  tk_audio_mixer_set_focus_mute(TkAudioMixer *mixer, bool focus_muted);

/* Optional soft-knee limiter (strictly outside guest state). */
void  tk_audio_mixer_set_limiter(TkAudioMixer *mixer, bool enabled, float threshold);
bool  tk_audio_mixer_get_limiter_enabled(const TkAudioMixer *mixer);
float tk_audio_mixer_get_limiter_threshold(const TkAudioMixer *mixer);

/* Smooth pause fade envelope controls (PC SETTINGS pause/resume). */
void             tk_audio_mixer_set_paused(TkAudioMixer *mixer, bool paused);
void             tk_audio_mixer_snap_paused(TkAudioMixer *mixer, bool paused);
TkAudioFadeState tk_audio_mixer_get_fade_state(const TkAudioMixer *mixer);
float            tk_audio_mixer_get_pause_gain(const TkAudioMixer *mixer);
bool             tk_audio_mixer_is_pause_silent(const TkAudioMixer *mixer);

/* Mix separable float32 stereo buses into float32 and/or int16 stereo output.
 * Either out_f32 or out_i16 (or both) may be non-NULL.
 * Returns number of stereo frames mixed, or 0 on invalid arguments. */
size_t tk_audio_mixer_mix_f32(TkAudioMixer *mixer,
                              const TkAudioBusBuffersF32 *inputs,
                              size_t frame_count,
                              float *out_f32,
                              int16_t *out_i16);

/* The three buses with their own volumes, master gain, mutes and pause fade, in
 * float and without clipping: out may exceed 1.0 and the caller limits it (the optional
 * soft limiter stays out of it: two in a row only bend the loud blows).
 * `extra` (interleaved, full scale 1.0, may be NULL) joins the SPU bus. Volume
 * changes glide over about 10 ms. */
size_t tk_audio_mixer_mix_open_f32(TkAudioMixer *mixer,
                                   const TkAudioBusBuffersF32 *inputs,
                                   const float *extra,
                                   size_t frame_count,
                                   float *out_f32);

/* Mix separable int16 stereo buses (guest SPU/CDDA/XA PCM) with double headroom. */
size_t tk_audio_mixer_mix_i16(TkAudioMixer *mixer,
                              const TkAudioBusBuffersI16 *inputs,
                              size_t frame_count,
                              float *out_f32,
                              int16_t *out_i16);

/* Process an already-mixed stereo int16 stream in-place (master gain, mute,
 * focus mute, pause fade envelope, optional soft-knee limiter) without
 * touching per-bus gain or mute state. */
/* As below, adding `extra` (interleaved, full scale 32768, may be NULL) before
 * master gain, pause envelope, focus mute and limiter. */
size_t tk_audio_mixer_process_postmix_add_i16(TkAudioMixer *mixer,
                                              int16_t *stereo,
                                              const float *extra,
                                              size_t frame_count);
size_t tk_audio_mixer_process_postmix_i16(TkAudioMixer *mixer,
                                          int16_t *stereo,
                                          size_t frame_count);

/* Single-pass linear stereo resampler for 44.1 kHz -> 48 kHz (or arbitrary) host output.
 * Returns number of output stereo frames written. */
size_t tk_audio_mixer_resample_stereo_f32(const float *in_stereo,
                                          size_t in_frames,
                                          uint32_t in_rate,
                                          float *out_stereo,
                                          size_t out_capacity_frames,
                                          uint32_t out_rate);

/* Host underrun & host-vs-guest drift telemetry (never changes sim speed). */
void tk_audio_mixer_record_underrun(TkAudioMixer *mixer, uint32_t missing_frames);
void tk_audio_mixer_update_drift(TkAudioMixer *mixer,
                                 uint64_t guest_frames_produced,
                                 uint64_t host_frames_consumed,
                                 uint32_t host_queued_frames);
void tk_audio_mixer_get_telemetry(const TkAudioMixer *mixer, TkAudioTelemetry *out);
void tk_audio_mixer_reset_telemetry(TkAudioMixer *mixer);

/* =========================================================================
 * CD-DA MSF / LBA & Track Table Verification (tk-us-19981013-uncensored)
 * ========================================================================= */

typedef struct TkCdMsf {
    uint8_t minute;
    uint8_t second;
    uint8_t frame;
} TkCdMsf;

typedef enum TkCdMsfKind {
    /* Red Book / PS1 drive absolute disc MSF: logical disc LBA 0 == 00:02:00
     * (+150 CD lead-in sectors). */
    TK_CD_MSF_ABSOLUTE_DISC = 0,
    /* CUE concatenated raw-image MSF: stored .BIN frame 0 == 00:00:00
     * (0-based file frame, excluding virtual PREGAP and CD lead-in). */
    TK_CD_MSF_FILE_RELATIVE = 1
} TkCdMsfKind;

typedef enum TkCdTrackMode {
    TK_CD_TRACK_MODE2_2352 = 0,
    TK_CD_TRACK_AUDIO      = 1
} TkCdTrackMode;

typedef struct TkCdTrackEntry {
    uint8_t       number;                /* 1..14                                         */
    TkCdTrackMode mode;                  /* MODE2/2352 or AUDIO                           */
    uint32_t      frames;                /* stored frames in .BIN (excl. virtual PREGAP)  */
    bool          has_index00;           /* false: Track 2 pregap is virtual, not stored  */
    uint32_t      index00_lba;           /* logical disc LBA of pregap start (125616 T2)  */
    uint32_t      index01_lba;           /* logical disc LBA of INDEX 01 (125766 T2)      */
    uint32_t      virtual_pregap_frames; /* 150 for Track 2 (PREGAP 00:02:00), 0 others   */
    uint32_t      file_start_frame;      /* 0-based stored frame in .BIN (125616 T2)      */
} TkCdTrackEntry;

typedef struct TkStrStreamEntry {
    const char *path;
    uint32_t    lba;
    uint32_t    directory_size;
    uint32_t    sector_count; /* directory_size / 2048 */
} TkStrStreamEntry;

typedef enum TkCdVerifyStatus {
    TK_CD_VERIFY_OK                       = 0,
    TK_CD_VERIFY_ERR_INVALID_ARG          = 1,
    TK_CD_VERIFY_ERR_LEADIN_CONVENTION    = 2,
    TK_CD_VERIFY_ERR_TRACK_COUNT          = 3,
    TK_CD_VERIFY_ERR_TRACK_NUMBER         = 4,
    TK_CD_VERIFY_ERR_TRACK_MODE           = 5,
    TK_CD_VERIFY_ERR_DOUBLE_PREGAP_SHIFT  = 6,
    TK_CD_VERIFY_ERR_PREGAP_MISMATCH      = 7,
    TK_CD_VERIFY_ERR_BOUNDARY_MISMATCH    = 8,
    TK_CD_VERIFY_ERR_LENGTH_MISMATCH      = 9,
    TK_CD_VERIFY_ERR_TOTAL_SECTORS        = 10
} TkCdVerifyStatus;

typedef struct TkCdVerifyReport {
    TkCdVerifyStatus status;
    uint8_t          failing_track;
    uint32_t         expected_lba;
    uint32_t         actual_lba;
    int32_t          delta_sectors;
    uint32_t         expected_total_sectors;
    uint32_t         actual_total_sectors;
    char             message[256];
} TkCdVerifyReport;

/* BCD helpers for PS1 CD-ROM commands (Setloc, GetTD, Play). */
int     tk_cdda_bcd_to_bin(uint8_t bcd, uint8_t *out_bin);
int     tk_cdda_bin_to_bcd(uint8_t bin, uint8_t *out_bcd);

/* Convert MSF <-> sector index.
 * - TK_CD_MSF_ABSOLUTE_DISC applies the 150-sector CD lead-in convention ONCE
 *   between absolute disc MSF and logical disc LBA:
 *     00:02:00 <-> disc LBA 0 (Track 1 INDEX 01)
 *     27:56:66 <-> disc LBA 125616 (Track 2 virtual PREGAP start)
 *     27:58:66 <-> disc LBA 125766 (Track 2 INDEX 01 = 125616 + 150 virtual PREGAP)
 *     54:51:63 <-> disc LBA 246738 (Track 14 INDEX 01 = 246588 + 150 virtual PREGAP)
 * - TK_CD_MSF_FILE_RELATIVE maps CUE file-relative MSF directly to stored .BIN frames:
 *     00:00:00 <-> file frame 0 (Track 1)
 *     27:54:66 <-> file frame 125616 (Track 2 stored audio start)
 *     54:47:63 <-> file frame 246588 (Track 14 stored audio start)
 * Returns 0 on success, -1 on invalid MSF or out-of-range lead-in. */
int tk_cdda_msf_to_sector(TkCdMsf msf, TkCdMsfKind kind, uint32_t *out_sector);
int tk_cdda_sector_to_msf(uint32_t sector, TkCdMsfKind kind, TkCdMsf *out_msf);

/* Access verified canonical tables for tk-us-19981013-uncensored (SLUS-00752). */
void tk_cdda_get_canonical_tracks(const TkCdTrackEntry **out_tracks, size_t *out_count);
void tk_cdda_get_canonical_str_streams(const TkStrStreamEntry **out_streams, size_t *out_count);

/* Verify a 14-track table and lead-in convention against tk-us-19981013-uncensored.
 * Explicitly verifies leadin_sectors == 150 independently of Track 2's VIRTUAL
 * PREGAP 00:02:00 (150 disc frames, 0 stored .BIN frames: file_start_frame 125616,
 * logical disc INDEX 01 LBA 125766), flagging missing or double-150 shifts distinctly. */
TkCdVerifyStatus tk_cdda_verify_track_table(const TkCdTrackEntry *tracks,
                                            size_t track_count,
                                            uint32_t leadin_sectors,
                                            TkCdVerifyReport *out_report);

/* Verify a drive-reported absolute disc MSF for a given 1-based track (1..14)
 * against the canonical logical disc INDEX 01 LBA, catching +/-150 and +/-300
 * lead-in/virtual-pregap shifts. */
TkCdVerifyStatus tk_cdda_verify_track_abs_msf(uint8_t track_number,
                                              TkCdMsf abs_msf,
                                              TkCdVerifyReport *out_report);

/* Locate which track (1..14) contains logical disc `lba` (0..266298) and whether
 * `lba` falls inside Track 2's virtual PREGAP (125616..125765). Returns 0 if found, -1 else. */
int tk_cdda_find_track_for_lba(const TkCdTrackEntry *tracks,
                               size_t track_count,
                               uint32_t lba,
                               uint8_t *out_track,
                               bool *out_in_pregap);

/* Map a logical disc LBA (0..266298, post-lead-in, incl. Track 2 virtual PREGAP)
 * to a 0-based stored .BIN file frame (0..266148).
 * - For Track 2's virtual PREGAP (125616..125765), returns 0, sets
 *   *out_in_virtual_pregap = true and *out_file_frame = UINT32_MAX (0 stored frames).
 * - For stored sectors (Track 1: frame == disc_lba; Tracks 2..14 audio:
 *   frame == disc_lba - 150), returns 0, sets *out_in_virtual_pregap = false.
 * - Returns -1 if disc_lba is out of range or arguments are invalid. */
int tk_cdda_disc_lba_to_file_frame(const TkCdTrackEntry *tracks,
                                   size_t track_count,
                                   uint32_t disc_lba,
                                   uint32_t *out_file_frame,
                                   bool *out_in_virtual_pregap);

/* Locate a verified STR stream covering `lba`, or NULL if none matches. */
const TkStrStreamEntry *tk_cdda_find_str_stream_by_lba(uint32_t lba);

const char *tk_cdda_verify_status_str(TkCdVerifyStatus status);

#ifdef __cplusplus
}
#endif

#endif /* TK_AUDIO_MIXER_H */

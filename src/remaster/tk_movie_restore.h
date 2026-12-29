/*
 * tk_movie_restore.h — Thrill Kill Remaster (M9.4)
 *                      14-Stream STR Movie Registry, Original/Remaster Dual Path,
 *                      Deterministic MDEC 4:2:0 Chroma Deblocking, Edge-Preserving
 *                      EASU/Lanczos Enlargement, Industrial Border Framing, and
 *                      Strict XA Audio Sync / Skip-Window / End-Callback Engine
 *
 * Target Disc:
 *   Thrill Kill (U) [SLUS-00752] · Full Uncensored · 1998-10-13 14:57:08
 *   Revision key: tk-us-19981013-uncensored (probe key: tk-us-uncensored-slus00752)
 *
 * Design invariants (per remaster.md Section "M9 · 4. Finish the presentation"):
 *   1. Indexes ALL 14 .STR streams independently of the 14 disc tracks (1 data +
 *      13 CD-DA audio tracks). All 14 .STR files live in Track 1 ISO9660:
 *        - 4 FRONT streams: VIRGIN (320x240), PARADOX (320x144),
 *                           KRIS (320x240), CREDITS (320x144)
 *        - 10 character-directory streams (320x176, y_offset=32):
 *            TOR_NTSC, ODD_NTSC, DOM_NTSC, DOC_NTSC, IMP_NTSC,
 *            EVE_NTSC, APE_NTSC, CAN_NTSC, FIR_NTSC, HAF_NTSC
 *      Explicitly preserves that 10 character streams != 11 fighters (Marukka /
 *      char_id 4 has no .STR ending file on disc).
 *   2. Original vs Remaster strict dual path:
 *        - Original: 100% bit-faithful native MDEC decode at source 15 fps
 *          cadence, 4:3 display aspect, and timing. Zero chroma filtering, zero
 *          synthetic borders.
 *        - Remaster: deterministic BT.601 4:2:0 luma-guided chroma deblocking
 *          (removes 8x8/16x16 macroblock chroma bleed without inventing detail)
 *          + conservative 8x8 luma seam filter + directional edge-preserving
 *          EASU/Lanczos-2 enlargement with strict 2x2 min/max anti-ringing
 *          clamp (zero ringing overshoot, zero NaN/Inf) + matching Thrill Kill
 *          industrial Cinema-Steel border framing for 4:3, 16:9, 21:9, 32:9,
 *          and Fit.
 *   3. Zero stretched faces/logos, zero cropped active pixels, zero blur-fill,
 *      zero synthesized offscreen footage, zero XA audio desync (<= 0.5 ms),
 *      strict shot-boundary history reset, fade preservation, and exact
 *      skip-window (VIRGIN unskippable flags=0x0; all other 13 flags=0x10001)
 *      and end-callback preservation.
 *
 * Self-contained C/C++17 header with zero external link dependencies.
 */

#ifndef TK_REMASTER_MOVIE_RESTORE_H
#define TK_REMASTER_MOVIE_RESTORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * 1. Verified Disc & Stream Constants (tk-us-19981013-uncensored)
 * ========================================================================= */

#define TK_MOVIE_REVISION_KEY             "tk-us-19981013-uncensored"
#define TK_MOVIE_DISC_PROBE_KEY           "tk-us-uncensored-slus00752"

/* 14 .STR streams indexed strictly independently of the 14 disc tracks. */
#define TK_MOVIE_STREAM_COUNT             14u
#define TK_MOVIE_FRONT_STREAM_COUNT       4u
#define TK_MOVIE_ENDING_STREAM_COUNT      10u
#define TK_MOVIE_DISC_TRACK_COUNT         14u

/* Verified SLUS_007.52 movie dispatcher and descriptor table addresses. */
#define TK_MOVIE_BOOT_PLAY_FN_VA          0x801AEAD8u
#define TK_MOVIE_BOOT_TABLE_VA            0x801D3444u
#define TK_MOVIE_BOOT_DESC_BASE_VA        0x801D3284u
#define TK_MOVIE_BOOT_DESC_STRIDE         0x20u

/* Empirically verified PS1 2x CD-ROM STR / XA interleaving parameters. */
#define TK_MOVIE_ISO_SECTOR_BYTES         2048u
#define TK_MOVIE_FORM2_SECTOR_BYTES       2336u
#define TK_MOVIE_RAW_SECTOR_BYTES         2352u
#define TK_MOVIE_CD_SECTORS_PER_SEC       150u
#define TK_MOVIE_SECTORS_PER_VIDEO_FRAME  10u
#define TK_MOVIE_VIDEO_SECTORS_PER_FRAME  9u
#define TK_MOVIE_NATIVE_FPS_NUM           15u
#define TK_MOVIE_NATIVE_FPS_DEN           1u
#define TK_MOVIE_NTSC_VBLANKS_PER_FRAME   4u

/* PS1 CD-XA stereo 37.8 kHz 4-bit ADPCM: 1 audio sector every 8 sectors
 * (2016 stereo sample frames/sector -> 2520 stereo samples per 15fps frame). */
#define TK_MOVIE_XA_SAMPLE_RATE_HZ        37800u
#define TK_MOVIE_XA_CHANNELS              2u
#define TK_MOVIE_XA_ADPCM_BITS            4u
#define TK_MOVIE_XA_SAMPLES_PER_SECTOR    2016u
#define TK_MOVIE_XA_SECTOR_STRIDE         8u
#define TK_MOVIE_XA_SAMPLES_PER_FRAME     2520u
#define TK_MOVIE_XA_MAX_SYNC_DELTA_MS     0.5

/* Native PS1 24bpp MDEC display dimensions. */
#define TK_MOVIE_DISPLAY_W                320u
#define TK_MOVIE_DISPLAY_H                240u

/* Character ID that has NO ending .STR file on disc (Marukka / DEMON). */
#define TK_MOVIE_CHAR_ID_NO_ENDING        4

/* Guest movie descriptor flags word values from SLUS_007.52 g_boot_movie_table. */
#define TK_MOVIE_FLAGS_UNSKIPPABLE        0x00000000u
#define TK_MOVIE_FLAGS_SKIPPABLE_STD      0x00010001u

/* Standard guest skip button mask (Start / Cross / Circle / Square / Triangle). */
#define TK_MOVIE_SKIP_BTN_START           (1u << 3)
#define TK_MOVIE_SKIP_BTN_TRIANGLE        (1u << 12)
#define TK_MOVIE_SKIP_BTN_CIRCLE          (1u << 13)
#define TK_MOVIE_SKIP_BTN_CROSS           (1u << 14)
#define TK_MOVIE_SKIP_BTN_SQUARE          (1u << 15)
#define TK_MOVIE_SKIP_BTN_STD_MASK        (TK_MOVIE_SKIP_BTN_START    | \
                                           TK_MOVIE_SKIP_BTN_TRIANGLE | \
                                           TK_MOVIE_SKIP_BTN_CIRCLE   | \
                                           TK_MOVIE_SKIP_BTN_CROSS    | \
                                           TK_MOVIE_SKIP_BTN_SQUARE)

/* Thrill Kill Cinema-Steel industrial border palette (RGBA8888, matches tk_ws_layout.c). */
#define TK_MOVIE_BORDER_CINEMA_BG_RGBA    0x0E0D0FFFu
#define TK_MOVIE_BORDER_CINEMA_BEVEL_RGBA 0x262428FFu
#define TK_MOVIE_BORDER_CINEMA_ACCENT_RGBA 0x3A1115FFu

/* =========================================================================
 * 2. Core Enumerations
 * ========================================================================= */

/* Matches g_boot_movie_table[0..13] in SLUS_007.52 (100% independent of CD tracks). */
typedef enum TkMovieId {
    TK_MOVIE_INVALID  = -1,
    TK_MOVIE_VIRGIN   = 0,  /* PSXDATA/FRONT/VIRGIN.STR      (320x240, unskippable) */
    TK_MOVIE_PARADOX  = 1,  /* PSXDATA/FRONT/PARADOX.STR     (320x144, y=48) */
    TK_MOVIE_KRIS     = 2,  /* PSXDATA/FRONT/KRIS.STR        (320x240, y=0) */
    TK_MOVIE_CREDITS  = 3,  /* PSXDATA/FRONT/CREDITS.STR     (320x144, y=48) */
    TK_MOVIE_TOR_NTSC = 4,  /* PSXDATA/TORTURE/TOR_NTSC.STR  (320x176, y=32, Tormentor) */
    TK_MOVIE_ODD_NTSC = 5,  /* PSXDATA/JESTER/ODD_NTSC.STR   (320x176, y=32, Oddball) */
    TK_MOVIE_DOM_NTSC = 6,  /* PSXDATA/DOMINA/DOM_NTSC.STR   (320x176, y=32, Belladonna) */
    TK_MOVIE_DOC_NTSC = 7,  /* PSXDATA/DOCTOR/DOC_NTSC.STR   (320x176, y=32, Dr. Faustus) */
    TK_MOVIE_IMP_NTSC = 8,  /* PSXDATA/IMP/IMP_NTSC.STR      (320x176, y=32, The Imp) */
    TK_MOVIE_EVE_NTSC = 9,  /* PSXDATA/CONTORT/EVE_NTSC.STR  (320x176, y=32, Violet) */
    TK_MOVIE_APE_NTSC = 10, /* PSXDATA/APE/APE_NTSC.STR      (320x176, y=32, Mammoth) */
    TK_MOVIE_CAN_NTSC = 11, /* PSXDATA/CANIBAL/CAN_NTSC.STR  (320x176, y=32, Cleetus) */
    TK_MOVIE_FIR_NTSC = 12, /* PSXDATA/FIRE/FIR_NTSC.STR     (320x176, y=32, Cain) */
    TK_MOVIE_HAF_NTSC = 13, /* PSXDATA/HAFF/HAF_NTSC.STR     (320x176, y=32, Judas) */
    TK_MOVIE_COUNT    = 14
} TkMovieId;

typedef enum TkMovieKind {
    TK_MOVIE_KIND_INTRO_LOGO       = 0,
    TK_MOVIE_KIND_INTRO_FMV        = 1,
    TK_MOVIE_KIND_CREDITS          = 2,
    TK_MOVIE_KIND_CHARACTER_ENDING = 3
} TkMovieKind;

typedef enum TkMovieNextTarget {
    TK_MOVIE_NEXT_PARADOX                = 0, /* VIRGIN -> PARADOX */
    TK_MOVIE_NEXT_KRIS                   = 1, /* PARADOX -> KRIS */
    TK_MOVIE_NEXT_FRONT_MENU             = 2, /* KRIS / CREDITS -> Front loading banner -> Main Menu */
    TK_MOVIE_NEXT_CREDITS_OR_MOVIES_MENU = 3  /* Ending -> CREDITS (Arcade) or Character Movies menu */
} TkMovieNextTarget;

/* Strictly two player-facing presentations (Original vs Remaster). */
typedef enum TkMoviePresentationMode {
    TK_MOVIE_PRES_ORIGINAL = 0,
    TK_MOVIE_PRES_REMASTER = 1
} TkMoviePresentationMode;

/* Matches TkAspectMode in tk_settings.h without symbol collision. */
typedef enum TkMovieAspectMode {
    TK_MOVIE_ASPECT_4_3   = 0,
    TK_MOVIE_ASPECT_16_9  = 1,
    TK_MOVIE_ASPECT_21_9  = 2,
    TK_MOVIE_ASPECT_32_9  = 3,
    TK_MOVIE_ASPECT_FIT   = 4,
    TK_MOVIE_ASPECT_COUNT = 5
} TkMovieAspectMode;

typedef enum TkMovieBorderStyle {
    TK_MOVIE_BORDER_NONE         = 0,
    TK_MOVIE_BORDER_MATTE_BLACK  = 1,
    TK_MOVIE_BORDER_CINEMA_STEEL = 2
} TkMovieBorderStyle;

typedef enum TkMovieEndReason {
    TK_MOVIE_END_NONE      = 0,
    TK_MOVIE_END_COMPLETED = 1,
    TK_MOVIE_END_SKIPPED   = 2,
    TK_MOVIE_END_ABORTED   = 3
} TkMovieEndReason;

typedef enum TkMovieGpuPassMode {
    TK_MOVIE_GPU_PASS_DEBLOCK       = 0, /* Pass 0: src_mdec (rgba8) -> cleaned (rgba16f) */
    TK_MOVIE_GPU_PASS_UPSCALE_FRAME = 1, /* Pass 1: cleaned (rgba16f) -> output (rgba16f) */
    TK_MOVIE_GPU_PASS_COMBINED      = 2  /* Single-pass combined deblock + upscale + border */
} TkMovieGpuPassMode;

/* Bitflags for TkMovieRestoreGpuParams.out_dims[3]. */
enum TkMovieGpuFlags {
    TK_MOVIE_GPU_FLAG_REMASTER      = 1u << 0,
    TK_MOVIE_GPU_FLAG_CINEMA_BORDER = 1u << 1,
    TK_MOVIE_GPU_FLAG_FADE_COUPLING = 1u << 2,
    TK_MOVIE_GPU_FLAG_OUTPUT_DITHER = 1u << 3
};

/* =========================================================================
 * 3. Data Structures
 * ========================================================================= */

typedef struct TkMovieRectI {
    int32_t x;
    int32_t y;
    int32_t w;
    int32_t h;
} TkMovieRectI;

/* Immutable verified metadata for each of the 14 .STR streams on disc. */
typedef struct TkMovieStreamDesc {
    TkMovieId          id;
    uint32_t           table_index;            /* 0..13 in g_boot_movie_table */
    TkMovieKind        kind;
    const char        *stem;                   /* e.g. "APE_NTSC", "VIRGIN" */
    const char        *disc_path;              /* e.g. "PSXDATA/APE/APE_NTSC.STR" */
    const char        *character_name;         /* NULL for FRONT/ streams */
    int32_t            character_id;           /* -1 for FRONT/, 0..10 (no 4) for endings */
    uint32_t           file_id;                /* ISO9660/SLUS_007.52 FID */
    uint32_t           descriptor_va;          /* SLUS_007.52 VA of MovieDesc */
    uint32_t           iso_lba;                /* Exact verified ISO9660 LBA */
    uint32_t           directory_size;         /* Exact ISO9660 directory_size (2048B/sec) */
    uint32_t           sector_count;           /* directory_size / 2048 */
    uint32_t           form2_size;             /* sector_count * 2336 (g_boot_file_sizes) */
    uint32_t           coded_width;            /* 320 */
    uint32_t           coded_height;           /* 240, 176, or 144 */
    uint32_t           display_width;          /* 320 */
    uint32_t           display_height;         /* 240 */
    uint32_t           vram_y_offset;          /* 0, 32, or 48 */
    TkMovieRectI       active_crop;            /* {0, vram_y_offset, coded_width, coded_height} */
    double             intended_active_aspect; /* coded_width / coded_height (square NTSC PAR) */
    double             native_display_aspect;  /* 4.0 / 3.0 */
    uint32_t           native_fps_num;         /* 15 */
    uint32_t           native_fps_den;         /* 1 */
    uint32_t           sectors_per_frame;      /* 10 */
    uint32_t           end_frame;              /* Exact frame count from SLUS_007.52 */
    uint32_t           flags_word;             /* 0x00000000 or 0x00010001 */
    uint32_t           volume;                 /* 127 */
    bool               has_xa_audio;           /* true */
    uint32_t           xa_sample_rate_hz;      /* 37800 */
    uint32_t           xa_channels;            /* 2 */
    uint32_t           xa_sector_stride;       /* 8 */
    bool               skippable;              /* false for VIRGIN, true for others */
    uint32_t           skip_min_frame;         /* 0 when skippable, UINT32_MAX otherwise */
    uint32_t           skip_button_mask;       /* 0 when unskippable, STD_MASK otherwise */
    TkMovieNextTarget  next_target;
} TkMovieStreamDesc;

/* Computed framing geometry for any output size and aspect mode. */
typedef struct TkMovieFramingLayout {
    TkMovieId               stream_id;
    TkMoviePresentationMode presentation;
    TkMovieAspectMode       aspect_mode;
    TkMovieBorderStyle      border_style;

    uint32_t                out_width;
    uint32_t                out_height;
    uint32_t                src_width;
    uint32_t                src_height;
    TkMovieRectI            src_active_crop;

    /* Aspect canvas inside output surface, and active video rect inside canvas. */
    TkMovieRectI            canvas_rect;
    TkMovieRectI            video_dest_rect;

    /* Industrial side wings and top/bottom matte regions strictly inside canvas. */
    TkMovieRectI            left_wing;
    TkMovieRectI            right_wing;
    TkMovieRectI            top_matte;
    TkMovieRectI            bottom_matte;

    /* Seam bevels and oxblood trim rails strictly inside side wings (0px video overlap). */
    TkMovieRectI            left_bevel;
    TkMovieRectI            right_bevel;
    TkMovieRectI            left_top_rail;
    TkMovieRectI            left_bottom_rail;
    TkMovieRectI            right_top_rail;
    TkMovieRectI            right_bottom_rail;

    /* Outer display black bars outside canvas_rect (if display != canvas aspect). */
    TkMovieRectI            outer_pillar_left;
    TkMovieRectI            outer_pillar_right;
    TkMovieRectI            outer_letter_top;
    TkMovieRectI            outer_letter_bottom;

    /* Scale and distortion audit fields. */
    double                  scale_x;
    double                  scale_y;
    double                  active_aspect_expected;
    double                  active_aspect_actual;
    double                  aspect_distortion_ratio; /* scale_x / scale_y == 1.0 */

    /* Border color tokens (RGBA8888). */
    uint32_t                wing_bg_rgba;
    uint32_t                bevel_rgba;
    uint32_t                accent_rgba;

    /* Hard presentation guarantees. */
    bool                    preserves_full_active_source;
    bool                    uses_stretch;
    bool                    synthesizes_offscreen_footage;
    bool                    uses_blur_fill;
    bool                    border_overlaps_video;
} TkMovieFramingLayout;

/* Configuration for CPU reference and GPU shader restoration pipeline. */
typedef struct TkMovieRestoreConfig {
    TkMoviePresentationMode presentation;
    TkMovieAspectMode       aspect_mode;
    bool                    crop_letterbox_in_remaster;  /* Cleanly scale 320x176 / 320x144 active area */
    bool                    enable_industrial_border;    /* Cinema-steel wings in Remaster */
    bool                    enable_fade_border_coupling; /* Gently dim border accents on black fades */
    bool                    enable_output_dither;        /* Deterministic 0.5-LSB display dither */
    float                   chroma_deblock_strength;     /* [0..1], default 0.85 */
    float                   luma_edge_sigma;             /* [0.01..0.30], default 0.075 */
    float                   chroma_seam_boost;           /* [1.0..3.0], default 1.75 */
    float                   luma_deblock_thresh;         /* [0.0..0.15], default 0.055 */
    float                   edge_anisotropy;             /* [0.0..1.0], default 0.80 */
    float                   sharpness_lobe;              /* [0.0..1.0], default 1.00 */
    float                   border_brightness;           /* [0.0..1.5], default 1.00 */
    float                   shot_cut_mad_threshold;      /* default 0.22 */
    float                   shot_cut_hist_threshold;     /* default 0.45 */
} TkMovieRestoreConfig;

/* Per-frame restoration quality and safety telemetry. */
typedef struct TkMovieFrameMetrics {
    uint32_t frame_index;
    double   mean_luma_in;
    double   mean_luma_out;
    double   luma_mad_vs_prev;
    double   hist_l1_vs_prev;
    bool     shot_boundary_detected;
    bool     fade_detected;
    float    fade_level;                /* 0.0 = black, 1.0 = normal exposure */
    uint32_t nan_or_inf_count;          /* Invariant: always 0 */
    uint32_t ringing_overshoot_pixels;  /* Invariant: always 0 */
    double   max_ringing_overshoot;     /* Invariant: always 0.0 */
    double   chroma_seam_energy_before; /* Mean abs chroma jump across 8x8/16x16 seams before cleanup */
    double   chroma_seam_energy_after;  /* Mean abs chroma jump across 8x8/16x16 seams after cleanup */
    bool     bit_identical_original;    /* True when Original path ran bit-exact passthrough */
} TkMovieFrameMetrics;

/* XA audio / video synchronization report. */
typedef struct TkMovieXaSyncStatus {
    uint32_t stream_frame_index;
    uint64_t xa_samples_played;
    double   xa_audio_pts_ms;
    double   video_frame_pts_ms;
    double   presented_pts_ms;
    double   sync_delta_ms;          /* presented_pts_ms - xa_audio_pts_ms */
    double   max_abs_sync_delta_ms;
    bool     within_budget;          /* fabs(sync_delta_ms) <= 0.5 ms */
    uint32_t host_present_repeats;   /* Repeated host vblanks holding same movie frame */
    uint32_t pipeline_frame_delay;   /* Invariant: always 0 (zero lookahead buffering!) */
} TkMovieXaSyncStatus;

/* Guest end-of-movie callback (invoked strictly once on completion or valid skip). */
typedef void (*TkMovieEndCallback)(TkMovieId id,
                                   TkMovieEndReason reason,
                                   uint32_t final_frame,
                                   TkMovieNextTarget next_target,
                                   void *user_data);

/* Stateful movie session tracking active stream, XA sync, skip window,
 * end callback, fade curve, and shot-boundary history (host-side only). */
typedef struct TkMovieSession {
    bool                    active;
    TkMovieId               stream_id;
    TkMovieRestoreConfig    config;

    /* Guest playback timing & XA synchronization. */
    uint32_t                current_frame;
    uint32_t                last_processed_frame;
    bool                    has_prev_frame;
    uint64_t                xa_samples_played;
    double                  presented_pts_ms;
    double                  max_abs_sync_delta_ms;
    uint32_t                host_present_repeats;

    /* Skip window & end-callback preservation (never mutated by presentation toggle). */
    bool                    end_fired;
    TkMovieEndReason        end_reason;
    uint32_t                end_frame_reached;
    uint32_t                rejected_skip_attempts;
    TkMovieEndCallback      on_end;
    void                   *on_end_user;

    /* Host-only shot-boundary & fade state (auto-reset on cut or mode switch). */
    uint64_t                shot_epoch;
    uint64_t                history_reset_count;
    double                  prev_mean_luma;
    float                   prev_luma_hist[16];
    uint32_t                fade_ramp_streak;
    float                   smoothed_fade_level;
    uint8_t                 prev_luma_thumb[64 * 48]; /* Compact downsampled luma for shot-cut MAD */
    bool                    prev_thumb_valid;
} TkMovieSession;

/* Exact std140 UBO mirror for src/render/shaders/tk_movie_restore.comp (160 bytes). */
typedef struct TkMovieRestoreGpuParams {
    uint32_t src_crop[4];       /* x, y, active_w, active_h */
    uint32_t out_dims[4];       /* out_w, out_h, pass_mode, flags */
    int32_t  canvas_rect[4];    /* x, y, w, h */
    int32_t  dest_rect[4];      /* x, y, w, h */
    float    deblock_params[4]; /* chroma_strength, luma_edge_sigma, chroma_seam_boost, luma_deblock_thresh */
    float    scale_params[4];   /* edge_anisotropy, sharpness_lobe, fade_level, border_brightness */
    float    border_bg[4];      /* rgba linear/srgb 0..1 */
    float    border_bevel[4];   /* rgba 0..1 */
    float    border_accent[4];  /* rgba 0..1 */
    float    border_geom[4];    /* bevel_w, rail_h, rail_inset_y, frame_index */
} TkMovieRestoreGpuParams;

/* =========================================================================
 * 4. 14-Stream STR Registry API (Independent of 14 Disc Tracks)
 * ========================================================================= */

size_t                   tk_movie_stream_count(void);
const TkMovieStreamDesc *tk_movie_get_desc(TkMovieId id);
const TkMovieStreamDesc *tk_movie_get_desc_by_index(size_t index);
const TkMovieStreamDesc *tk_movie_find_by_lba(uint32_t iso_lba);
const TkMovieStreamDesc *tk_movie_find_by_lba_range(uint32_t sector_lba);
const TkMovieStreamDesc *tk_movie_find_by_path(const char *path_or_stem);
const TkMovieStreamDesc *tk_movie_find_by_file_id(uint32_t file_id);
const TkMovieStreamDesc *tk_movie_find_by_char_id(int32_t char_id); /* Returns NULL for char_id=4 (Marukka)! */

/* Helper converting packed 24bpp PS1 MDEC DMA output (RGB888) <-> RGBA8888. */
bool tk_movie_unpack_rgb24_to_rgba8(const uint8_t *src_rgb24,
                                    uint32_t width,
                                    uint32_t height,
                                    uint8_t *dst_rgba8);
bool tk_movie_pack_rgba8_to_rgb24(const uint8_t *src_rgba8,
                                  uint32_t width,
                                  uint32_t height,
                                  uint8_t *dst_rgb24);

/* =========================================================================
 * 5. Configuration & Aspect Framing API
 * ========================================================================= */

void tk_movie_default_config(TkMoviePresentationMode presentation,
                             TkMovieAspectMode aspect_mode,
                             TkMovieRestoreConfig *out_cfg);

bool tk_movie_compute_framing(TkMovieId stream_id,
                              uint32_t src_width,
                              uint32_t src_height,
                              uint32_t out_width,
                              uint32_t out_height,
                              const TkMovieRestoreConfig *cfg,
                              TkMovieFramingLayout *out_layout);

/* Populate std140 UBO parameters for src/render/shaders/tk_movie_restore.comp. */
bool tk_movie_build_gpu_params(const TkMovieFramingLayout *layout,
                               const TkMovieRestoreConfig *cfg,
                               TkMovieGpuPassMode pass_mode,
                               float fade_level,
                               uint32_t frame_index,
                               TkMovieRestoreGpuParams *out_params);

/* =========================================================================
 * 6. Session Lifecycle, Presentation Switch, Skip Window & XA Sync API
 * ========================================================================= */

bool tk_movie_session_begin(TkMovieSession *session,
                            TkMovieId stream_id,
                            const TkMovieRestoreConfig *cfg,
                            TkMovieEndCallback on_end,
                            void *on_end_user);

void tk_movie_session_reset_history(TkMovieSession *session);

/* Hot-switch Original <-> Remaster mid-movie without altering frame index,
 * XA sample clock, skip window, or end callback state. */
bool tk_movie_session_set_presentation(TkMovieSession *session,
                                       TkMoviePresentationMode mode);

/* Advance session strictly locked to the authoritative XA audio clock.
 * Computes exact movie frame from XA sample count, enforces <= 0.5 ms sync
 * delta, and fires on_end(COMPLETED) once when end_frame is reached. */
bool tk_movie_session_advance_xa_clock(TkMovieSession *session,
                                       uint64_t total_xa_samples_played,
                                       double host_present_time_ms,
                                       TkMovieXaSyncStatus *out_sync);

/* Evaluate a guest skip input press (PS1 digital pad mask, active-high bits).
 * Respects VIRGIN's unskippable flags=0x0 and fires on_end(SKIPPED) at most once. */
bool tk_movie_session_try_skip(TkMovieSession *session,
                               uint32_t pressed_button_mask);

/* =========================================================================
 * 7. Deterministic Restoration Pipeline (CPU Reference Matching GPU Shader)
 * ========================================================================= */

/* Stage B standalone: deterministic BT.601 4:2:0 luma-guided chroma deblocking
 * + conservative 8x8 luma seam filter on an active-region RGBA8 buffer. */
bool tk_movie_deblock_chroma_rgba8(const uint8_t *src_rgba8,
                                   uint32_t width,
                                   uint32_t height,
                                   const TkMovieRestoreConfig *cfg,
                                   uint8_t *dst_rgba8,
                                   double *out_seam_before,
                                   double *out_seam_after);

/* Full Dual-Path Frame Processor:
 *   - Original: bit-faithful native MDEC output (exact memcpy when 1:1, or
 *     bit-preserving nearest in centered 4:3 with black pillarbox).
 *   - Remaster: shot-boundary & fade detection -> chroma/luma deblocking ->
 *     directional edge-preserving EASU/Lanczos-2 enlargement (strict 2x2
 *     anti-ringing clamp, zero overshoot, zero NaN) -> industrial Cinema-Steel
 *     border framing.
 * session may be NULL for stateless single-frame evaluation. */
bool tk_movie_restore_frame_rgba8(TkMovieSession *session,
                                  TkMovieId stream_id,
                                  uint32_t frame_index,
                                  const uint8_t *src_rgba8,
                                  uint32_t src_width,
                                  uint32_t src_height,
                                  const TkMovieRestoreConfig *cfg,
                                  uint8_t *dst_rgba8,
                                  uint32_t out_width,
                                  uint32_t out_height,
                                  TkMovieFramingLayout *out_layout,
                                  TkMovieFrameMetrics *out_metrics);

#ifdef __cplusplus
}
#endif

#endif /* TK_REMASTER_MOVIE_RESTORE_H */

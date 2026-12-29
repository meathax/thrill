/*
 * tk_pathtrace.h — Thrill Kill Remaster (M8 + M9 Presentation)
 *                  Path-Traced Lighting, Progressive Reference,
 *                  SVGF / NRD / DLSS-RR Denoising & HDR/SDR Grading
 *
 * Implements the M8 lighting architecture and M9 HDR/SDR/Photo-Mode finish
 * described in remaster.md under the single player-facing "Remaster"
 * presentation (never adding a third presentation choice):
 *   - Checkpoint 1 (TK_PT_MODE_HYBRID_GI):
 *       Raster primary visibility + ray-traced area shadows, rough specular,
 *       and path-traced indirect diffuse.
 *   - Checkpoint 2 (TK_PT_MODE_FULL_PT):
 *       Full multi-bounce path tracing with stratified camera rays, closest
 *       visible material hits, explicit NEE + BSDF continuation combined with
 *       Multiple Importance Sampling (zero double-counting), and compensated
 *       Russian roulette.
 *   - Developer-Only Progressive Reference (TK_PT_MODE_PROGRESSIVE_REF):
 *       Frozen linear HDR accumulation from 256+ SPP doubling to convergence
 *       with ZERO temporal reuse, ZERO denoiser, ZERO aggressive clamps,
 *       ZERO upscaling, and automatic reset on any snapshot/pose/lighting/
 *       particle/material/camera/exposure change. Also powers paused Photo Mode.
 *   - Portable SVGF / A-trous Spatio-Temporal Denoiser + NRD (REBLUR/RELAX/
 *       SIGMA) & DLSS Ray Reconstruction guide-buffer packing, strict
 *       reprojection rejection gates, zero-boil held-frame invariance, and
 *       strict HUD/UI exemption.
 *   - Linear HDR10 (PQ/Rec.2020) / scRGB negotiation, calibrated SDR reference
 *       tone mapping, locked per-arena exposure, restrained bloom, display-
 *       linear UI compositing before final encoding, and paused Photo Mode
 *       Original|Remaster wipe.
 *
 * Self-contained C/C++17 header with zero external dependencies.
 */

#ifndef TK_REMASTER_PATHTRACE_H
#define TK_REMASTER_PATHTRACE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * Constants & Limits
 * ========================================================================= */

#define TK_PT_PROGRESSIVE_BASE_SPP          256u
#define TK_PT_DEFAULT_REALTIME_BOUNCES      2u
#define TK_PT_DEFAULT_PROGRESSIVE_BOUNCES   8u
#define TK_PT_MAX_BOUNCES                   16u
#define TK_PT_MAX_ATROUS_ITERATIONS         5u
#define TK_PT_DEFAULT_MOVING_SHADOW_HIST    4u
#define TK_PT_DEFAULT_MAX_HISTORY           32u
#define TK_PT_PAPER_WHITE_NITS_DEFAULT      203.0f
#define TK_PT_PEAK_NITS_HDR_DEFAULT         1000.0f
#define TK_PT_PEAK_NITS_SDR_DEFAULT         100.0f
#define TK_PT_SCRGB_UNIT_NITS               80.0f
#define TK_PT_PQ_MAX_NITS                   10000.0f

/* =========================================================================
 * Presentation Discipline & Internal M8 Lighting Modes
 * ========================================================================= */

/* Exactly two player-facing presentations (remaster.md: "Exactly two presentation choices"). */
typedef enum TkPtPresentationChoice {
    TK_PT_PRESENTATION_ORIGINAL = 0,
    TK_PT_PRESENTATION_REMASTER = 1
} TkPtPresentationChoice;

/* Internal M8 checkpoints & developer reference — ALL live under Remaster. */
typedef enum TkPtLightingMode {
    TK_PT_MODE_HYBRID_GI       = 0, /* Raster primary + RT shadows/spec + PT indirect diffuse */
    TK_PT_MODE_FULL_PT         = 1, /* Full multi-bounce world path tracing */
    TK_PT_MODE_PROGRESSIVE_REF = 2  /* Developer-only / Paused Photo Mode frozen HDR reference */
} TkPtLightingMode;

/* MIS weighting heuristic. */
typedef enum TkPtMisHeuristic {
    TK_PT_MIS_BALANCE = 0, /* w(a,b) = a / (a + b) */
    TK_PT_MIS_POWER2  = 1  /* w(a,b) = a^2 / (a^2 + b^2) (Veach power heuristic, beta=2) */
} TkPtMisHeuristic;

/* Denoiser / reconstruction backend (mutually exclusive — never stacked!). */
typedef enum TkPtDenoiserBackend {
    TK_PT_DENOISER_NONE          = 0, /* Raw / progressive reference */
    TK_PT_DENOISER_SVGF_PORTABLE = 1, /* Portable demodulated SVGF + A-trous */
    TK_PT_DENOISER_NRD_REBLUR    = 2, /* NVIDIA NRD REBLUR */
    TK_PT_DENOISER_NRD_RELAX     = 3, /* NVIDIA NRD RELAX */
    TK_PT_DENOISER_NRD_SIGMA     = 4, /* NVIDIA NRD SIGMA (shadow penumbra) */
    TK_PT_DENOISER_DLSS_RR       = 5  /* NVIDIA DLSS Ray Reconstruction (replaces denoiser) */
} TkPtDenoiserBackend;

/* Transport flags used to enforce zero stacking of AO + probe GI + traced GI
 * and full removal of blob/static shadows when path tracing is active. */
enum TkPtTransportBits {
    TK_PT_TRANSPORT_NONE           = 0u,
    TK_PT_TRANSPORT_DIRECT_RT      = 1u << 0,
    TK_PT_TRANSPORT_SSAO           = 1u << 1,
    TK_PT_TRANSPORT_PROBE_GI       = 1u << 2,
    TK_PT_TRANSPORT_TRACED_GI      = 1u << 3,
    TK_PT_TRANSPORT_RT_SPEC        = 1u << 4,
    TK_PT_TRANSPORT_PROBES_REF     = 1u << 5,
    TK_PT_TRANSPORT_BLOB_SHADOWS   = 1u << 6, /* Stock PS1 blob/contact shadow decals */
    TK_PT_TRANSPORT_STATIC_SHADOWS = 1u << 7  /* Static/baked shadow patches */
};

typedef struct TkPtTransportPolicy {
    uint32_t requested_mask;
    uint32_t effective_mask;
    uint32_t suppressed_mask;
    TkPtDenoiserBackend requested_denoiser;
    TkPtDenoiserBackend effective_denoiser;
    bool     denoiser_stacking_prevented;
    bool     player_visible_mode;          /* False for TK_PT_MODE_PROGRESSIVE_REF */
    bool     suppress_blob_static_shadows; /* True when path tracing casts all shadows */
} TkPtTransportPolicy;

/* =========================================================================
 * Basic Math & Scene Primitives (CPU Reference Verifier + GPU Mirror)
 * ========================================================================= */

typedef struct TkPtVec3 {
    float x;
    float y;
    float z;
} TkPtVec3;

typedef struct TkPtVec2 {
    float x;
    float y;
} TkPtVec2;

enum TkPtMaterialFlags {
    TK_PT_MAT_NONE                 = 0u,
    TK_PT_MAT_TWO_SIDED            = 1u << 0,
    TK_PT_MAT_ALPHA_CUTOUT         = 1u << 1,
    TK_PT_MAT_PROTECTED_DARK       = 1u << 2,
    TK_PT_MAT_PURE_LAMBERT         = 1u << 3, /* Forces dielectric F0=0 (exact analytical Lambertian) */
    TK_PT_MAT_SHADOW_BLOB          = 1u << 4, /* Stock PS1 blob shadow decal — excluded in path tracing */
    TK_PT_MAT_STATIC_SHADOW        = 1u << 5, /* Static/baked shadow patch — excluded in path tracing */
    TK_PT_MAT_HIGH_DETAIL_CASTER   = 1u << 6, /* High-detail caster (grates/chains/fighter contact) -> adaptive NEE */
    TK_PT_MAT_EXCLUDED_SHADOW_MASK = TK_PT_MAT_SHADOW_BLOB | TK_PT_MAT_STATIC_SHADOW
};

typedef struct TkPtMaterial {
    TkPtVec3 albedo;          /* Linear diffuse reflectance [0..1] */
    TkPtVec3 emission;        /* Linear emissive radiance >= 0 */
    float    roughness;       /* Perceptual roughness [0.02..1.0], alpha = roughness^2 */
    float    metallic;        /* [0..1] */
    float    ior;             /* Dielectric IOR (default 1.5 -> F0 ~ 0.04) */
    float    blood_wetness;   /* Fresh blood film wetness [0..1] */
    float    blood_thickness; /* Fresh blood absorption thickness [0..1] */
    uint32_t flags;           /* Bitmask of TkPtMaterialFlags */
    float    alpha_cutoff;    /* Alpha-cutout threshold (default 0.5f when <= 0) */
    uint64_t cutout_mask_8x8; /* Optional 8x8 bitmask: bit (iy*8+ix) for tiled UV; 0 = solid opaque */
} TkPtMaterial;

typedef struct TkPtTriangle {
    TkPtVec3 v0;
    TkPtVec3 v1;
    TkPtVec3 v2;
    TkPtVec3 n0;              /* Shading normals (auto-filled from face normal if zero) */
    TkPtVec3 n1;
    TkPtVec3 n2;
    uint32_t material_id;
    uint32_t instance_id;
    uint32_t face_id;
    float    blood_coverage;  /* Receiver surface blood coverage [0..1] */
    TkPtVec2 uv0;             /* Optional per-vertex UVs for alpha-cutout masks (zero-init compatible) */
    TkPtVec2 uv1;
    TkPtVec2 uv2;
} TkPtTriangle;

typedef struct TkPtCamera {
    TkPtVec3 position;
    TkPtVec3 forward;         /* Unit forward vector */
    TkPtVec3 right;           /* Unit right vector */
    TkPtVec3 up;              /* Unit up vector */
    float    vfov_radians;    /* Vertical field of view */
    float    aspect;          /* width / height */
    float    near_z;
    float    far_z;
} TkPtCamera;

typedef struct TkPtScene {
    const TkPtTriangle *triangles;
    uint32_t            triangle_count;
    const TkPtMaterial *materials;
    uint32_t            material_count;
    bool                sealed_room;    /* True: miss rays ALWAYS return 0 (never add sky!) */
    bool                allow_sky_env;  /* Only active when !sealed_room */
    TkPtVec3            env_radiance;   /* Used strictly when allow_sky_env && !sealed_room */
} TkPtScene;

typedef struct TkPtPrimaryHitInput {
    bool     valid;
    TkPtVec3 position;
    TkPtVec3 geom_normal;
    TkPtVec3 shading_normal;
    TkPtVec3 view_dir;        /* Unit vector pointing toward camera */
    float    linear_depth;
    uint32_t material_id;
    uint32_t instance_id;
    uint32_t face_id;
    float    blood_coverage;
} TkPtPrimaryHitInput;

/* =========================================================================
 * Path Tracer Configuration & Telemetry
 * ========================================================================= */

typedef struct TkPtConfig {
    TkPtLightingMode    mode;
    TkPtMisHeuristic    mis_heuristic;
    TkPtDenoiserBackend denoiser;
    uint32_t            spp;                  /* Samples per pixel for this dispatch */
    uint32_t            sample_offset;        /* Starting sample index in Sobol/R2 sequence */
    uint32_t            max_bounces;          /* Indirect bounce cap (0 = direct-only) */
    uint32_t            rr_start_bounce;      /* Bounce index to begin compensated Russian roulette */
    float               rr_min_survival;      /* Floor for survival probability (e.g. 0.05) */
    float               radiance_clamp;       /* >0 clamps indirect fireflies in RT modes; 0 = disabled */
    bool                enable_nee;           /* Explicit Next-Event Estimation (default true) */
    bool                enable_bsdf_emitter;  /* BSDF continuation hits on emitters (default true) */
    bool                use_russian_roulette; /* Compensated Russian roulette (default true) */
    bool                enable_ris_di;        /* Unbiased RIS emitter resampling (default true in FULL_PT) */
    uint32_t            ris_candidates;       /* RIS candidate count M (default 4 in FULL_PT) */
    uint32_t            contact_nee_samples;  /* Adaptive bounce-0 NEE samples for contact/detail (default 2 in FULL_PT) */
    uint32_t            requested_transports; /* Bitmask of TkPtTransportBits */
} TkPtConfig;

typedef struct TkPtTelemetry {
    uint64_t            primary_rays;
    uint64_t            visibility_rays;
    uint64_t            continuation_rays;
    uint64_t            total_rays;
    uint64_t            pixels_shaded;
    uint64_t            cutout_alpha_rejects;
    uint64_t            nee_samples_traced;
    double              direct_contribution_lum;
    double              bounce_contribution_lum;
    double              total_contribution_lum;
    double              direct_rgb_mean[3];
    double              bounce_rgb_mean[3];
    uint32_t            active_spp;
    double              convergence_delta;
    double              mean_pixel_variance;
    TkPtLightingMode    active_mode;
    TkPtDenoiserBackend active_denoiser;
    uint32_t            suppressed_transport_mask;
    uint32_t            effective_max_bounces;
    uint32_t            excluded_shadow_triangles;
    bool                suppress_blob_static_shadows;
} TkPtTelemetry;

typedef struct TkPtPixelOutput {
    TkPtVec3 total_radiance;
    TkPtVec3 direct_radiance;
    TkPtVec3 indirect_radiance;
    TkPtVec3 demod_diffuse;
    TkPtVec3 demod_specular;
    TkPtVec3 albedo_diffuse;
    TkPtVec3 albedo_specular;
    TkPtVec3 normal;
    float    roughness;
    float    linear_depth;
    float    diffuse_hit_dist;
    float    specular_hit_dist;
    uint32_t instance_id;
    uint32_t face_id;
    uint32_t material_id;
    float    blood_coverage;
    uint8_t  hit_valid;
    uint8_t  visibility_bits;
} TkPtPixelOutput;

/* =========================================================================
 * Progressive Frozen Reference Controller (Developer / Paused Photo Mode)
 * ========================================================================= */

enum TkPtResetReasonBits {
    TK_PT_RESET_NONE       = 0u,
    TK_PT_RESET_SNAPSHOT   = 1u << 0,
    TK_PT_RESET_POSE       = 1u << 1,
    TK_PT_RESET_LIGHTING   = 1u << 2,
    TK_PT_RESET_PARTICLES  = 1u << 3,
    TK_PT_RESET_MATERIALS  = 1u << 4,
    TK_PT_RESET_CAMERA     = 1u << 5,
    TK_PT_RESET_EXPOSURE   = 1u << 6,
    TK_PT_RESET_RESOLUTION = 1u << 7
};

typedef struct TkPtSceneSignature {
    uint64_t snapshot_epoch;
    uint64_t pose_hash;
    uint64_t lighting_hash;
    uint64_t particle_hash;
    uint64_t material_hash;
    uint64_t camera_hash;
    float    exposure_ev;
} TkPtSceneSignature;

typedef struct TkPtProgressiveAccumPixel {
    double   sum_rgb[3];
    double   sum_sq_lum;
    double   prev_checkpoint_rgb[3];
} TkPtProgressiveAccumPixel;

typedef struct TkPtProgressiveRef {
    uint32_t                   width;
    uint32_t                   height;
    uint32_t                   accum_spp;
    uint32_t                   next_checkpoint_spp; /* Starts at 256, then 512, 1024, ... */
    uint32_t                   last_checkpoint_spp;
    uint32_t                   max_bounces;
    double                     convergence_delta;
    double                     mean_pixel_variance;
    double                     target_convergence_tol;
    bool                       converged;
    bool                       signature_valid;
    TkPtSceneSignature         frozen_signature;
    uint32_t                   reset_count;
    uint32_t                   last_reset_reason;
    TkPtProgressiveAccumPixel *pixels; /* Owned heap array [width * height] */
} TkPtProgressiveRef;

/* =========================================================================
 * SVGF / A-trous Denoiser & NRD / DLSS-RR Guide Buffers
 * ========================================================================= */

enum TkSvgfRejectBits {
    TK_SVGF_REJECT_NONE          = 0u,
    TK_SVGF_REJECT_OUT_OF_BOUNDS = 1u << 0,
    TK_SVGF_REJECT_DEPTH         = 1u << 1,
    TK_SVGF_REJECT_NORMAL        = 1u << 2,
    TK_SVGF_REJECT_ROUGHNESS     = 1u << 3,
    TK_SVGF_REJECT_IDENTITY      = 1u << 4,
    TK_SVGF_REJECT_VISIBILITY    = 1u << 5,
    TK_SVGF_REJECT_DISOCCLUSION  = 1u << 6,
    TK_SVGF_REJECT_BLOOD_MASK    = 1u << 7,
    TK_SVGF_REJECT_NEWLY_LIT      = 1u << 8,
    TK_SVGF_REJECT_CUT_OR_RESET   = 1u << 9,
    TK_SVGF_REJECT_MOVING_BLOCKER = 1u << 10
};

enum TkSvgfPixelFlagBits {
    TK_SVGF_PIX_NONE           = 0u,
    TK_SVGF_PIX_DISOCCLUDED    = 1u << 0,
    TK_SVGF_PIX_MOVING_SHADOW  = 1u << 1,
    TK_SVGF_PIX_COMBAT_FLASH   = 1u << 2,
    TK_SVGF_PIX_CONTACT_EDGE   = 1u << 3,
    TK_SVGF_PIX_HUD_UI         = 1u << 4, /* STRICTLY exempt from filtering/reconstruction! */
    TK_SVGF_PIX_BLOCKER_MOTION = 1u << 5  /* Moving shadow blocker detected on receiver surface */
};

typedef struct TkSvgfInputPixel {
    TkPtVec3 demod_diffuse;
    TkPtVec3 demod_specular;
    TkPtVec3 albedo_diffuse;
    TkPtVec3 albedo_specular;
    TkPtVec3 normal;
    float    linear_depth;
    float    roughness;
    float    blood_coverage;
    float    diffuse_hit_dist;
    float    specular_hit_dist;
    float    motion_px[2];      /* Pixel offset from current to previous pixel (prev = cur + motion) */
    uint32_t instance_id;
    uint32_t face_id;
    uint32_t material_id;
    uint8_t  visibility_bits;
    uint32_t flags;             /* Bitmask of TkSvgfPixelFlagBits */
    float    prev_visibility_mean; /* Previous-frame local shadow visibility mean [0..1] (0 if unused) */
    float    curr_visibility_mean; /* Current-frame local shadow visibility mean [0..1] (0 if unused) */
    float    shadow_blocker_dist;  /* Optional shadow blocker hit distance for NRD SIGMA (0 => diffuse_hit_dist) */
} TkSvgfInputPixel;

typedef struct TkSvgfConfig {
    float    depth_rel_thresh;          /* Default 0.05 (5% relative linear Z) */
    float    normal_cos_thresh;         /* Default 0.90 */
    float    roughness_thresh;          /* Default 0.15 */
    float    blood_mask_thresh;         /* Default 0.05 */
    float    newly_lit_dark_eps;        /* Default 0.01 */
    float    newly_lit_bright_thresh;   /* Default 0.15 */
    float    newly_lit_ratio_thresh;    /* Default 6.0 */
    float    temporal_alpha_min;        /* Default 0.05 (steady state blend weight) */
    float    moments_alpha_min;         /* Default 0.20 */
    float    neighborhood_clamp_sigma;  /* Default 1.75 (conservative variance clip) */
    uint32_t max_history_len;           /* Default 32 */
    uint32_t moving_shadow_max_history; /* Default 4 */
    uint32_t atrous_iterations;         /* Default 3 (max 5) */
    float    phi_depth;                 /* Default 1.0 */
    float    phi_normal;                /* Default 128.0 */
    float    phi_luminance;             /* Default 4.0 */
    bool     raw_debug_view;            /* Bypass filtering and output raw combined radiance */
} TkSvgfConfig;

typedef struct TkSvgfHistoryPixel {
    TkPtVec3 diff_accum;
    TkPtVec3 spec_accum;
    float    moments[2];                /* First & second luminance moments (mean, mean_sq) */
    TkPtVec3 filtered_out;              /* Last final output (returned verbatim on held frames) */
    TkPtVec3 normal;
    float    linear_depth;
    float    roughness;
    float    blood_coverage;
    uint32_t instance_id;
    uint32_t face_id;
    uint32_t material_id;
    uint8_t  visibility_bits;
    uint32_t history_len;
    uint32_t last_reject_mask;
    uint8_t  valid;
} TkSvgfHistoryPixel;

typedef struct TkSvgfFrameControl {
    bool     is_distinct_sample;        /* False on held/repeated frames -> ZERO boil! */
    bool     global_reset;              /* True on M5 cut, teleport, light-pack/scale/lens change */
    uint64_t frame_pose_hash;
} TkSvgfFrameControl;

typedef struct TkSvgfState {
    uint32_t            width;
    uint32_t            height;
    bool                has_prev_frame;
    uint64_t            last_pose_hash;
    uint64_t            distinct_frames_accumulated;
    uint64_t            held_frames_skipped;
    uint64_t            global_reset_count;
    TkSvgfHistoryPixel *prev_pixels;    /* Owned [width * height] */
    TkSvgfHistoryPixel *curr_pixels;    /* Owned [width * height] */
    TkPtVec3           *scratch_a;      /* Owned [width * height] */
    TkPtVec3           *scratch_b;      /* Owned [width * height] */
    float              *variance_buf;   /* Owned [width * height] */
} TkSvgfState;

/* NRD (REBLUR / RELAX / SIGMA) guide-buffer descriptor pixel. */
typedef struct TkPtNrdGuidePixel {
    float    diff_radiance_hitdist[4];  /* RGB + normalized hit distance */
    float    spec_radiance_hitdist[4];  /* RGB + normalized hit distance */
    float    normal_roughness[4];       /* Unit normal XYZ + linear roughness */
    float    linear_view_z;
    float    motion_vec[3];             /* Pixel/screen motion XY + Z delta, jitter removed */
    float    sigma_penumbra;            /* Shadow blocker distance for NRD SIGMA */
    float    disocclusion_threshold_mix;
    uint8_t  ui_exempt;                 /* 1 => pixel belongs to HUD/UI, NEVER denoised */
} TkPtNrdGuidePixel;

/* DLSS Ray Reconstruction guide-buffer descriptor pixel. */
typedef struct TkPtDlssRrGuidePixel {
    float    diffuse_albedo[3];
    float    specular_albedo[3];
    float    normal_roughness[4];
    float    linear_depth;
    float    motion_vec[2];             /* Jitter-free motion vector */
    float    jitter_offset[2];
    float    exposure;
    float    specular_hit_dist;
    uint8_t  reset_flag;
    uint8_t  ui_exempt;                 /* 1 => pixel belongs to HUD/UI, NEVER reconstructed */
} TkPtDlssRrGuidePixel;

/* =========================================================================
 * HDR10 / scRGB Negotiation, Calibrated SDR Grading & Photo Mode Wipe
 * ========================================================================= */

typedef enum TkHdrOutputFormat {
    TK_OUTPUT_SDR_SRGB     = 0, /* Calibrated SDR Rec.709 / sRGB OETF */
    TK_OUTPUT_HDR10_PQ     = 1, /* Rec.2020 + SMPTE ST 2084 PQ (10-bit) */
    TK_OUTPUT_SCRGB_LINEAR = 2  /* Extended linear Rec.709 FP16 (1.0 = 80 nits) */
} TkHdrOutputFormat;

typedef enum TkHdrFallbackReason {
    TK_HDR_FALLBACK_NONE                = 0,
    TK_HDR_FALLBACK_USER_DISABLED       = 1,
    TK_HDR_FALLBACK_DISPLAY_UNSUPPORTED = 2,
    TK_HDR_FALLBACK_SURFACE_UNSUPPORTED = 3
} TkHdrFallbackReason;

typedef enum TkArenaGradeId {
    TK_ARENA_GRADE_SEWER_OF_STYX       = 0,
    TK_ARENA_GRADE_DANTES_CAGE         = 1,
    TK_ARENA_GRADE_HOMICIDE_AVENUE     = 2,
    TK_ARENA_GRADE_THE_LAVATORY        = 3,
    TK_ARENA_GRADE_SACRIFICIAL_RUINS   = 4,
    TK_ARENA_GRADE_CHAMBER_OF_ANGUISH  = 5,
    TK_ARENA_GRADE_SINNERS_CELL        = 6,
    TK_ARENA_GRADE_SLAUGHTERHOUSE      = 7,
    TK_ARENA_GRADE_THE_CREMATORIUM     = 8,
    TK_ARENA_GRADE_INSANE_ASYLUM       = 9,
    TK_ARENA_GRADE_PRACTICE            = 10
} TkArenaGradeId;

typedef struct TkHdrDisplayCaps {
    bool  display_hdr_capable;
    bool  surface_supports_hdr10_pq;
    bool  surface_supports_scrgb;
    float display_min_nits;
    float display_max_nits;
} TkHdrDisplayCaps;

typedef struct TkHdrRequest {
    bool              hdr_requested;
    TkHdrOutputFormat preferred_hdr_format; /* HDR10_PQ or SCRGB_LINEAR */
    float             black_level_nits;     /* Default 0.005 */
    float             paper_white_nits;     /* Default 203.0 */
    float             peak_nits;            /* Clamped to display_max_nits */
    float             ui_nits;              /* Default 203.0 */
} TkHdrRequest;

typedef struct TkHdrNegotiatedOutput {
    TkHdrOutputFormat   format;
    TkHdrFallbackReason fallback_reason;
    float               black_level_nits;
    float               paper_white_nits;
    float               peak_nits;
    float               ui_nits;
} TkHdrNegotiatedOutput;

typedef struct TkArenaGradePreset {
    TkArenaGradeId arena_id;
    float          exposure_ev;       /* Locked per-arena exposure in stops */
    float          bloom_threshold;   /* Linear threshold (high so only glints/sparks/fire bloom) */
    float          bloom_strength;    /* Restrained bloom weight [0..0.25] */
    float          shadow_toe;        /* Preserves dark detail without crushing */
    float          contrast;          /* Subtle S-curve contrast around middle gray */
    float          saturation;        /* Preserves original Thrill Kill palette */
    float          tint[3];           /* Subtle authored color balance */
} TkArenaGradePreset;

typedef struct TkPhotoModeConfig {
    bool  paused_photo_mode;
    bool  wipe_enabled;               /* Original | Remaster vertical wipe */
    float wipe_position;              /* [0..1]: < wipe_position = Original, >= = Remaster */
    bool  hide_hud;                   /* Optional HUD hiding in paused Photo Mode */
    bool  show_wipe_divider;          /* Thin crisp divider line at wipe_position */
} TkPhotoModeConfig;

typedef struct TkTonemapInputPixel {
    TkPtVec3 scene_hdr;               /* Linear scene radiance from PT/denoiser */
    TkPtVec3 bloom_hdr;               /* Linear pre-filtered bloom contribution */
    float    ui_linear_rgba[4];       /* Display-linear UI/HUD (straight alpha, 0..1) */
    float    original_srgb[3];        /* Original presentation pixel for Photo Mode wipe */
} TkTonemapInputPixel;

typedef struct TkTonemapOutputPixel {
    float    encoded_rgb[3];          /* Encoded SDR sRGB, HDR10 PQ Rec.2020, or scRGB FP16 */
    float    display_linear_rgb[3];   /* Pre-OETF display-linear RGB (for verification) */
    uint8_t  from_original_wipe;      /* 1 if left side of Photo Mode wipe */
    uint8_t  ui_composited;           /* 1 if UI had alpha > 0 and was composited */
} TkTonemapOutputPixel;

/* =========================================================================
 * Public API
 * ========================================================================= */

/* ---- Policy & Defaults ---- */

void tk_pt_config_default(TkPtConfig *cfg, TkPtLightingMode mode);
void tk_pt_resolve_transport_policy(TkPtLightingMode mode,
                                    uint32_t requested_transports,
                                    TkPtDenoiserBackend requested_denoiser,
                                    TkPtTransportPolicy *out_policy);
bool tk_pt_is_player_presentation_valid(TkPtPresentationChoice choice);
TkPtPresentationChoice tk_pt_presentation_for_mode(TkPtLightingMode mode);

/* ---- Reproducible Low-Discrepancy Sampler (Owen-Scrambled Sobol + R2) ---- */

uint32_t tk_pt_hash_pixel(uint32_t pixel_x, uint32_t pixel_y, uint32_t salt);
TkPtVec2 tk_pt_sample_sobol_2d(uint32_t pixel_x, uint32_t pixel_y,
                               uint32_t sample_index, uint32_t dim_pair);
TkPtVec2 tk_pt_sample_r2(uint32_t pixel_x, uint32_t pixel_y, uint32_t sample_index);

/* ---- MIS & Physically-Based Material / Fresh-Blood Wetness BSDF ---- */

float tk_pt_mis_weight(TkPtMisHeuristic heuristic, float pdf_a, float pdf_b);

void tk_pt_eval_effective_material(const TkPtMaterial *mat,
                                   float surface_blood_coverage,
                                   TkPtVec3 *out_albedo,
                                   float *out_roughness,
                                   float *out_metallic,
                                   TkPtVec3 *out_f0);

TkPtVec3 tk_pt_bsdf_eval(const TkPtMaterial *mat,
                         float surface_blood_coverage,
                         TkPtVec3 n,
                         TkPtVec3 v,
                         TkPtVec3 l);

float tk_pt_bsdf_pdf(const TkPtMaterial *mat,
                     float surface_blood_coverage,
                     TkPtVec3 n,
                     TkPtVec3 v,
                     TkPtVec3 l);

bool tk_pt_bsdf_sample(const TkPtMaterial *mat,
                       float surface_blood_coverage,
                       TkPtVec3 n,
                       TkPtVec3 v,
                       float u_lobe,
                       TkPtVec2 u_dir,
                       TkPtVec3 *out_l,
                       TkPtVec3 *out_f,
                       float *out_pdf,
                       bool *out_is_specular);

/* ---- Integrator (Hybrid GI, Full Multi-Bounce PT & Progressive Reference) ---- */

bool tk_pt_render_frame(const TkPtScene *scene,
                        const TkPtCamera *camera,
                        const TkPtConfig *cfg,
                        uint32_t width,
                        uint32_t height,
                        const TkPtPrimaryHitInput *hybrid_gbuffer, /* Required iff mode == HYBRID_GI */
                        TkPtPixelOutput *out_pixels,
                        TkPtTelemetry *out_telemetry);

/* ---- Progressive Frozen Reference Controller ---- */

bool tk_pt_progressive_init(TkPtProgressiveRef *ref,
                            uint32_t width,
                            uint32_t height,
                            uint32_t max_bounces,
                            double target_convergence_tol);

void tk_pt_progressive_destroy(TkPtProgressiveRef *ref);

uint32_t tk_pt_progressive_check_reset(TkPtProgressiveRef *ref,
                                       const TkPtSceneSignature *sig);

bool tk_pt_progressive_accumulate_batch(TkPtProgressiveRef *ref,
                                        const TkPtScene *scene,
                                        const TkPtCamera *camera,
                                        const TkPtSceneSignature *sig,
                                        uint32_t batch_spp,
                                        TkPtPixelOutput *out_resolved_pixels,
                                        TkPtTelemetry *out_telemetry);

/* ---- Portable SVGF / A-trous Denoiser & NRD / DLSS-RR Guide Packing ---- */

void tk_svgf_config_default(TkSvgfConfig *cfg);

bool tk_svgf_init(TkSvgfState *state, uint32_t width, uint32_t height);
void tk_svgf_destroy(TkSvgfState *state);

bool tk_svgf_denoise_frame(TkSvgfState *state,
                           const TkSvgfConfig *cfg,
                           const TkSvgfFrameControl *ctrl,
                           const TkSvgfInputPixel *inputs,
                           TkPtVec3 *out_filtered_rgb);

void tk_pt_pack_nrd_guides(const TkSvgfInputPixel *inputs,
                           uint32_t count,
                           TkPtDenoiserBackend backend,
                           TkPtNrdGuidePixel *out_guides);

void tk_pt_pack_dlss_rr_guides(const TkSvgfInputPixel *inputs,
                               uint32_t count,
                               float jitter_x,
                               float jitter_y,
                               float exposure,
                               bool global_reset,
                               TkPtDlssRrGuidePixel *out_guides);

/* Returns true iff zero HUD/UI pixels were allowed into denoiser/RR guide buffers. */
bool tk_pt_verify_ui_exemption(const TkSvgfInputPixel *inputs,
                               const TkPtNrdGuidePixel *nrd_guides,
                               const TkPtDlssRrGuidePixel *rr_guides,
                               uint32_t count);

/* ---- HDR10 / scRGB Negotiation, Calibrated SDR Grading & Photo Mode Wipe ---- */

void tk_hdr_negotiate_output(const TkHdrDisplayCaps *caps,
                             const TkHdrRequest *req,
                             TkHdrNegotiatedOutput *out);

void tk_hdr_arena_preset(TkArenaGradeId arena_id, TkArenaGradePreset *out);

float tk_hdr_linear_to_srgb(float x);
float tk_hdr_srgb_to_linear(float x);
float tk_hdr_linear_to_pq(float nits);
float tk_hdr_pq_to_linear(float pq);
void  tk_hdr_rec709_to_rec2020(const float rgb709[3], float out_rgb2020[3]);
void  tk_hdr_rec2020_to_rec709(const float rgb2020[3], float out_rgb709[3]);

void tk_hdr_tonemap_and_composite(const TkTonemapInputPixel *inputs,
                                  uint32_t width,
                                  uint32_t height,
                                  const TkArenaGradePreset *grade,
                                  const TkHdrNegotiatedOutput *output_cfg,
                                  const TkPhotoModeConfig *photo_cfg,
                                  TkTonemapOutputPixel *outputs);

#ifdef __cplusplus
}
#endif

#endif /* TK_REMASTER_PATHTRACE_H */

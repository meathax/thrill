#ifndef TK_REMASTER_NEXTGEN_GFX_H
#define TK_REMASTER_NEXTGEN_GFX_H

#include "../ui/tk_settings.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * Thrill Kill PC — Real-Time Next-Gen Multi-Pass GPU Graphics Pipeline
 *
 * Drives the live OpenGL 3.3 post-effect executor (gl_postfx.inc) with:
 *   - 15-pass Remaster Next-Gen pipeline (`tk_nextgen.pfx`):
 *       1. gbuf         (full-res RGBA16F: zero-halo PGXP view-space normals,
 *                        Sobel micro-relief bump, material/wetness/blood rough)
 *       2. emitters     (1/32 scale area light colour and depth)
 *       3. gtao_gi      (half-res geometry shadows and diffuse bounce, or GTAO + SSGI)
 *       4. ssr_trace    (half-res RGBA16F: view-space glossy floor/metal SSR)
 *       5. denoise_h    (half-res RGBA16F: depth/normal/mask bilateral H)
 *       6. denoise_v    (half-res RGBA16F: depth/normal/mask bilateral V)
 *       7. pbr_lit      (full-res RGBA16F: masked 3D Cook-Torrance GGX PBR,
 *                        per-arena dual animated lights, clearcoat, fighter rim,
 *                        SSR composite, volumetric arena haze & scattering)
 *       8. bloom_bright (quarter-res RGBA16F: Karis-averaged HDR threshold)
 *       9-12. bloom_h1/v1/h2/v2 (quarter-res RGBA16F wide separable Gaussian)
 *       13. final_present (full-res window: CAS sharpening, selectable ACES /
 *                        Neutral / Noir / Vivid HDR tone-map, per-arena grade,
 *                        strict 2D HUD exemption, Trinitron Aperture Grille /
 *                        Scanlines CRT, and IGN anti-banding dither)
 *   - Lightweight 1-pass CRT-only pipeline (`tk_crt_only.pfx`) when Original
 *     presentation enables Scanlines or Aperture Grille (zero 3D alteration).
 *   - All 11 authored per-arena lighting / atmosphere / color-grade profiles
 *     from `profiles/tk-us-19981013-uncensored/remaster/arenas/<arena>.json`, synced
 *     live every VBlank from guest RAM stage_id (g_ipc_params+0x38 @ 0x800BE720) & finisher state.
 * ============================================================================ */

#define TK_NEXTGEN_MAX_ARENAS 12u

typedef struct TkNextGenArenaProfile {
    int32_t stage_id;
    char arena_id[48];
    char display_name[64];

    /* Primary & secondary directional arena lights (view-space direction + RGB + intensity) */
    float key_color[3];
    float key_intensity;
    float key_dir[3];
    float key_flicker_hz;
    float key_flicker_amp;

    float fill_color[3];
    float fill_intensity;
    float fill_dir[3];

    /* Volumetric atmosphere & indirect probe bounce */
    float fog_color[3];
    float fog_density;
    float gi_color[3];
    float min_floor_roughness;

    /* Authored exposure, HDR bloom & filmic color grade */
    float exposure_ev;
    float bloom_threshold;
    float bloom_clamp_max;
    float lift[3];
    float gain[3];
    float saturation;
    float contrast;
    float max_ambient_lift;
} TkNextGenArenaProfile;

typedef enum TkNextGenChainMode {
    TK_NEXTGEN_CHAIN_NONE = 0,
    TK_NEXTGEN_CHAIN_CRT_ONLY = 1,
    TK_NEXTGEN_CHAIN_REMASTER = 2
} TkNextGenChainMode;

typedef struct TkNextGenStatus {
    TkNextGenChainMode active_chain;
    bool remaster_active;
    bool depth_required;
    bool mask_required;
    int32_t active_stage_id;
    char active_arena_id[48];
    bool finisher_active;
    float smoothed_finisher_boost;
    uint32_t apply_count;
    uint32_t uniform_push_count;
    bool vblank_synced;
} TkNextGenStatus;

/* Applies all live Graphics + Display color/filter settings to the OpenGL
 * renderer, PGXP, GTE/GPU correction, and the in-memory Next-Gen shader chain.
 * When `push_internal_scale` is false, preserves the game.toml boot scale
 * until the user changes Internal Render Scale or loads saved settings. */
void tk_nextgen_gfx_apply_settings(const TkSettings *settings,
                                   bool faithful_mode,
                                   bool push_internal_scale);

/* Per-VBlank live arena & finisher uniform synchronization (smoothly blends
 * per-arena lighting/fog/grade uniforms into the active GPU shader chain). */
void tk_nextgen_gfx_on_vblank(const TkSettings *settings,
                              bool faithful_mode,
                              int32_t stage_id,
                              int32_t game_mode,
                              int32_t active_killer_slot);

/* Resets internal state (for session reset or unit tests). */
void tk_nextgen_gfx_reset(void);

/* Queries current status for diagnostics & unit tests. */
void tk_nextgen_gfx_get_status(TkNextGenStatus *out_status);

/* Looks up the authored arena lighting profile by guest stage_id (returns
 * fallback gothic arena profile when stage_id is 0 or unknown). */
const TkNextGenArenaProfile *tk_nextgen_gfx_lookup_arena(int32_t stage_id);

/* Exposes the in-memory `.pfx` preset and named GLSL bodies for validation
 * tests (e.g. direct `pfx_chain_parse` checks without an OpenGL context). */
const char *tk_nextgen_gfx_remaster_pfx(void);
const char *tk_nextgen_gfx_crt_only_pfx(void);
int         tk_nextgen_gfx_shader_table(const char *const **out_names,
                                        const char *const **out_bodies);

#ifdef __cplusplus
}
#endif

#endif /* TK_REMASTER_NEXTGEN_GFX_H */

/*
 * tk_vk_scene.h — Thrill Kill Remaster (M2 & M3)
 * Native-Resolution Vulkan Scene Renderer, Artifact-Free Geometry Reconstruction,
 * Palette-Aware Texture/Atlas Pipeline, Full G-Buffer & Ordered Compositor.
 *
 * Implements remaster.md:
 *   - M2: One Vulkan presenter for every frame (native 100% drawable resolution
 *         including odd sizes like 1919x1079, independent world/GI/output dims,
 *         ordered display-space compositing, preserved native guest VRAM,
 *         bounded staging/fence/generation lifecycle, clean Original fallback).
 *   - M3: Wobble-free continuous FP64/FP32 geometry with shared vertex_key
 *         (without welding independent joints), homogeneous pre-division near
 *         clipping with canonical edge-intersection caching, T-junction split,
 *         PGXP all-corner W-provenance validation, perspective-correct UV,
 *         CLUT/ABGR1555 decode, texture windows, 255->0 UV wrap, padded gutter
 *         dilation & coverage-preserving mips, floating-point reversed-Z with
 *         selective OT-protected coplanar decal groups, PS1 semi-transparency
 *         modes 0..3, depth-exempt HUD/fades, HUD-exempt SMAA, and previous-
 *         displayed-pose jitter-free motion vectors.
 *
 * Self-contained: compiles cleanly with C++17 even without Vulkan SDK headers
 * installed (dynamically probes vulkan-1.dll / libvulkan.so.1 at runtime), and
 * includes a bit-accurate CPU reference evaluator mirroring every GLSL shader
 * in src/render/shaders/.
 */

#ifndef TK_VK_SCENE_H
#define TK_VK_SCENE_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace tk {
namespace remaster {

/* =========================================================================
 * Constants & Enumerations
 * ========================================================================= */

inline constexpr uint32_t kVramWidth  = 1024u;
inline constexpr uint32_t kVramHeight = 512u;
inline constexpr uint32_t kVramPixels = kVramWidth * kVramHeight;
inline constexpr uint32_t kMaxInFlightFrames = 3u;
inline constexpr uint32_t kMaxVramSnapshots  = 8u;

/* Strictly two player-facing presentation choices (remaster.md). */
enum class PresentationMode : uint32_t {
    Original = 0u,
    Remaster = 1u
};

/* Deterministic M2 ordered display-space compositing stages. */
enum class CompositeStage : uint32_t {
    Background        = 0u,
    OpaqueWorld       = 1u,
    Cutouts           = 2u,
    OtProtectedGroups = 3u,
    TransparentWorld  = 4u,
    Hud               = 5u,
    Fades             = 6u,
    Count             = 7u
};

/* Effective lighting path reported as read-only status (M2 item 5). */
enum class LightingTier : uint32_t {
    OriginalFallback = 0u,
    RasterOnly       = 1u,
    HardwareRt       = 2u,
    PathTracing      = 3u
};

/* Output colour space for VkSwapchain / target handoff (M2 item 1). */
enum class ColorSpace : uint32_t {
    SrgbNonlinear = 0u,
    ExtendedSrgb  = 1u,
    Hdr10St2084   = 2u
};

/* PS1 texture bit depths. */
enum class TexDepth : uint32_t {
    Clut4Bit   = 0u,
    Clut8Bit   = 1u,
    Direct15Bit = 2u,
    Untextured = 3u
};

/* Remaster texture filtering modes (Nearest always selectable per M3). */
enum class TexFilterMode : uint32_t {
    Nearest        = 0u,
    Bilinear       = 1u,
    TrilinearAniso = 2u
};

/* PS1 semi-transparency blending modes (exact hardware formulas). */
enum class SemiMode : int32_t {
    Opaque         = -1,
    Average50_50   = 0,  /* 0.5 * B + 0.5 * F */
    Additive       = 1,  /* B + F */
    Subtractive    = 2,  /* B - F */
    QuarterAdd     = 3   /* B + 0.25 * F */
};

/* Explicit motion vector unit/direction adapters per consumer (M2 item 4). */
enum class MotionVectorConvention : uint32_t {
    UvCurrMinusPrev = 0u,  /* (curr_ndc - prev_ndc) * 0.5 */
    UvPrevMinusCurr = 1u,  /* (prev_ndc - curr_ndc) * 0.5 (reprojection lookup) */
    PxCurrMinusPrev = 2u,  /* pixel delta curr - prev */
    PxPrevMinusCurr = 3u   /* pixel delta prev - curr */
};

/* Material draw flags (bit-compatible with tk_world.frag). */
enum MaterialFlags : uint32_t {
    kMatFlagNone               = 0u,
    kMatFlagTextured           = 1u << 0u,
    kMatFlagRawTexture         = 1u << 1u,
    kMatFlagMaskSet            = 1u << 2u,
    kMatFlagWrapU              = 1u << 3u,
    kMatFlagWrapV              = 1u << 4u,
    kMatFlagAnimPalette        = 1u << 5u,
    kMatFlagMaskCheck          = 1u << 6u,
    kMatFlagShadowBlob         = 1u << 7u, /* Stock PS1 floor blob shadow decal */
    kMatFlagStaticShadow       = 1u << 8u, /* Static/baked shadow patch */
    kMatFlagBlobOrStaticShadow = kMatFlagShadowBlob | kMatFlagStaticShadow
};

/* Bridge helper mapping captured TkMaterialDrawFlags / TkTextureRole / TkDrawClass
 * into TkVkSceneRenderer MaterialFlags. Maps TK_TEX_ROLE_SHADOW_BLOB (10) or
 * TK_DRAW_CLASS_STOCK_SHADOW (4) to kMatFlagShadowBlob so captured stock shadows
 * are automatically stripped when Path Tracing suppression is active. */
uint32_t tk_vk_material_flags_from_capture(uint32_t capture_draw_flags,
                                           uint32_t texture_role,
                                           uint32_t draw_class);

/* Fallback classification when Vulkan cannot run or loses device. */
enum class FallbackReason : uint32_t {
    None                 = 0u,
    VulkanLibraryMissing = 1u,
    NoPhysicalDevice     = 2u,
    MissingRequiredFeat  = 3u,
    ValidationFailure    = 4u,
    DeviceLost           = 5u,
    FeedbackUnsupported  = 6u
};

/* =========================================================================
 * Basic Math Types (FP64 for authoritative geometry, FP32 for GPU mirrors)
 * ========================================================================= */

struct Vec2f {
    float x = 0.0f;
    float y = 0.0f;
};

struct Vec3f {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct Vec4f {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 0.0f;
};

struct Vec2d {
    double x = 0.0;
    double y = 0.0;
};

struct Vec3d {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

struct Vec4d {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
    double w = 0.0;
};

/* Column-major 4x4 matrix (m[col * 4 + row], matches GLSL mat4 directly). */
struct Mat4d {
    double m[16] = {
        1.0, 0.0, 0.0, 0.0,
        0.0, 1.0, 0.0, 0.0,
        0.0, 0.0, 1.0, 0.0,
        0.0, 0.0, 0.0, 1.0
    };

    static Mat4d identity();
    static Mat4d translation(double tx, double ty, double tz);
    static Mat4d scale(double sx, double sy, double sz);
    static Mat4d rotation_x(double rad);
    static Mat4d rotation_y(double rad);
    static Mat4d rotation_z(double rad);
    /* Compose Euler ZYX rotation from PS1 Q12 angles (4096 = 2*pi rad). */
    static Mat4d from_ps1_fixed_pose(int32_t rx_q12, int32_t ry_q12, int32_t rz_q12,
                                     double tx, double ty, double tz,
                                     double sx = 1.0, double sy = 1.0, double sz = 1.0);

    double at(int row, int col) const { return m[col * 4 + row]; }
    double &at(int row, int col) { return m[col * 4 + row]; }

    Mat4d operator*(const Mat4d &rhs) const;
    Vec4d mul_vec4(const Vec4d &v) const;
    Vec3d mul_point(const Vec3d &p) const;
    Vec3d mul_dir(const Vec3d &d) const;
    /* Upper 3x3 inverse-transpose for normal transformation under non-uniform scale. */
    Mat4d normal_matrix() const;
    /* General 4x4 rigid/affine inverse. */
    bool inverse(Mat4d &out) const;
};

struct Mat4f {
    float m[16] = {
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f
    };

    static Mat4f from_double(const Mat4d &d);
    Vec4f mul_vec4(const Vec4f &v) const;
};

/* Vector & colour utilities mirroring GLSL shaders verbatim. */
Vec3d vec3d_add(const Vec3d &a, const Vec3d &b);
Vec3d vec3d_sub(const Vec3d &a, const Vec3d &b);
Vec3d vec3d_scale(const Vec3d &a, double s);
double vec3d_dot(const Vec3d &a, const Vec3d &b);
Vec3d vec3d_cross(const Vec3d &a, const Vec3d &b);
double vec3d_length(const Vec3d &a);
Vec3d vec3d_normalize(const Vec3d &a);

Vec3f srgb_to_linear(const Vec3f &srgb);
Vec3f linear_to_srgb(const Vec3f &lin);
Vec3f remaster_tonemap(const Vec3f &hdr, float exposure);
float interleaved_gradient_noise(float px, float py, uint32_t frame_index);
Vec2f oct_encode(const Vec3f &n);
Vec3f oct_decode(const Vec2f &e);

/* =========================================================================
 * GPU Struct Mirrors (std140 / std430 / push-constant layout verified)
 * ========================================================================= */

struct alignas(16) GpuCameraUbo {
    Mat4f view_proj_jittered;
    Mat4f view_proj_unjittered;
    Mat4f prev_disp_view_proj_unjittered;
    Mat4f view_matrix;
    float viewport_and_jitter[4]; /* world_w, world_h, jitter_px_x, jitter_px_y */
    float depth_params[4];        /* near_z, far_z, base_bias, frame_flags */
};
static_assert(sizeof(GpuCameraUbo) == 288u, "GpuCameraUbo std140 size mismatch");

struct alignas(16) GpuInstancePose {
    Mat4f    model_curr;
    Mat4f    model_prev_disp;
    Mat4f    normal_matrix;
    uint32_t instance_flags[4];
};
static_assert(sizeof(GpuInstancePose) == 208u, "GpuInstancePose std430 size mismatch");

struct alignas(16) GpuMaterialRecord {
    int32_t  tpage_clut[4];
    int32_t  tex_window[4];
    int32_t  uv_limits[4];
    float    atlas_uv_rect[4];
    float    surface_params[4];
    uint32_t flags[4];
};
static_assert(sizeof(GpuMaterialRecord) == 96u, "GpuMaterialRecord std430 size mismatch");

struct GpuWorldPush {
    uint32_t stage_id;
    uint32_t ot_group_id;
    float    depth_bias;
    uint32_t filter_mode;
    uint32_t semipass;
    uint32_t diag_flags;
};
static_assert(sizeof(GpuWorldPush) == 24u, "GpuWorldPush size mismatch");

struct GpuCompositePush {
    float    fade_color[4];
    float    orig_rect[4];
    float    output_size[2];
    float    exposure;
    float    split_wipe_x;
    uint32_t presentation_mode;
    uint32_t flags;
    uint32_t frame_index;
    uint32_t dither_bits;
};
static_assert(sizeof(GpuCompositePush) == 64u, "GpuCompositePush size mismatch");

struct GpuSmaaPush {
    float    inv_resolution[2];
    float    edge_threshold;
    float    depth_threshold;
    uint32_t max_search_steps;
    uint32_t enable_smaa;
};
static_assert(sizeof(GpuSmaaPush) == 24u, "GpuSmaaPush size mismatch");

/* =========================================================================
 * M2 Native-Resolution Ownership, Target Dimensions & Frame Handoff
 * ========================================================================= */

struct RenderDimensions {
    uint32_t drawable_width      = 1920u;
    uint32_t drawable_height     = 1080u;
    float    world_scale_percent = 100.0f; /* Default 100% (dynamic scaling OFF) */
    float    gi_scale_percent    = 50.0f;  /* Independently tracked GI scale */
    bool     dynamic_scaling     = false;

    uint32_t world_width         = 1920u;
    uint32_t world_height        = 1080u;
    uint32_t gi_width            = 960u;
    uint32_t gi_height           = 540u;
    uint32_t output_width        = 1920u;
    uint32_t output_height       = 1080u;

    void recompute();
    bool is_minimized() const { return drawable_width == 0u || drawable_height == 0u; }
    bool world_matches_drawable_exact() const {
        return world_width == drawable_width && world_height == drawable_height;
    }
    double drawable_aspect() const {
        return (drawable_height > 0u)
            ? static_cast<double>(drawable_width) / static_cast<double>(drawable_height)
            : (4.0 / 3.0);
    }
};

/* M2 single-owner target descriptor (aligns with remaster.md M2 item 1). */
struct VulkanFrameTarget {
    uint64_t         frame_serial          = 0u;
    uint64_t         scene_epoch           = 0u;
    uint64_t         cut_epoch             = 0u;
    uint64_t         buffer_serial         = 0u;
    uint32_t         width                 = 0u;
    uint32_t         height                = 0u;
    ColorSpace       color_space           = ColorSpace::SrgbNonlinear;
    uint32_t         image_layout          = 0u;
    uint64_t         ready_semaphore       = 0u;
    uint64_t         ready_fence           = 0u;
    uint64_t         release_token         = 0u;
    bool             is_repeated_buffer    = false;
    bool             is_intermediate_sample = false;
    PresentationMode requested_mode        = PresentationMode::Remaster;
};

/* Retained immutable guest VRAM snapshot (never mutates guest VRAM). */
struct VramSnapshot {
    uint64_t              version  = 0u;
    uint32_t              refcount = 0u;
    uint64_t              last_fence_serial = 0u;
    std::vector<uint16_t> words; /* 1024 * 512 raw ABGR1555 guest VRAM */
};

class VramSnapshotPool {
public:
    uint64_t capture(const uint16_t *vram_words, size_t word_count, uint64_t fence_serial);
    bool     retain(uint64_t version);
    void     release(uint64_t version);
    void     retire_completed(uint64_t completed_fence_serial);
    void     invalidate_all();
    const VramSnapshot *find(uint64_t version) const;
    size_t   active_count() const;

private:
    uint64_t next_version_ = 1u;
    std::vector<VramSnapshot> slots_;
};

/* Bounded staging ring & fence retirement tracker (M2 item 2). */
struct StagingRing {
    uint64_t capacity_bytes = 16u * 1024u * 1024u;
    uint64_t write_offset   = 0u;
    uint64_t peak_used      = 0u;
    uint64_t alloc_count    = 0u;
    uint64_t wrap_count     = 0u;

    bool allocate(uint64_t bytes, uint64_t alignment, uint64_t &out_offset);
    void reset_frame();
};

/* =========================================================================
 * M2 Dynamic Vulkan Runtime Probe (Zero Link Dependency on vulkan-1.dll)
 * ========================================================================= */

struct VulkanDeviceReport {
    bool        library_loaded        = false;
    bool        instance_created      = false;
    bool        device_found          = false;
    bool        validation_layer_avail = false;
    bool        supports_d32_sfloat   = false;
    bool        supports_anisotropy   = false;
    bool        supports_dual_src     = false;
    bool        supports_stencil_exp  = false;
    bool        supports_rt_pipeline  = false;
    bool        supports_ray_query    = false;
    bool        supports_accel_struct = false;
    bool        supports_bda          = false;
    uint32_t    instance_api_version  = 0u;
    uint32_t    device_api_version    = 0u;
    uint32_t    vendor_id             = 0u;
    uint32_t    device_id             = 0u;
    std::string device_name;
    LightingTier recommended_tier     = LightingTier::OriginalFallback;
    FallbackReason fallback_reason    = FallbackReason::None;
    std::string status_message;
};

/* Dynamically loads vulkan-1.dll / libvulkan.so.1, creates a headless probe
 * instance, queries physical device features/extensions, and destroys it. */
VulkanDeviceReport probe_vulkan_device(bool request_validation_check = true);

/* =========================================================================
 * M3 Wobble-Free Geometry, Shared Position Identity & Clipping
 * ========================================================================= */

/* Shared position identity: shares coordinates across split UV/material corners
 * within the SAME (instance_id, limb_id), WITHOUT welding independent joints! */
struct VertexKey {
    uint64_t instance_id = 0u;
    uint32_t limb_id     = 0u;
    uint32_t position_id = 0u;

    bool operator==(const VertexKey &o) const {
        return instance_id == o.instance_id &&
               limb_id == o.limb_id &&
               position_id == o.position_id;
    }
    bool operator!=(const VertexKey &o) const { return !(*this == o); }
    bool operator<(const VertexKey &o) const {
        if (instance_id != o.instance_id) return instance_id < o.instance_id;
        if (limb_id != o.limb_id) return limb_id < o.limb_id;
        return position_id < o.position_id;
    }
};

struct VertexKeyHash {
    size_t operator()(const VertexKey &k) const noexcept {
        uint64_t h = k.instance_id * 11400714819323198485ull;
        h ^= (static_cast<uint64_t>(k.limb_id) << 32u) | k.position_id;
        h ^= (h >> 33u);
        h *= 0xff51afd7ed558ccdull;
        h ^= (h >> 33u);
        return static_cast<size_t>(h);
    }
};

struct CameraParams {
    Mat4d  view_matrix;           /* world -> view (+X right, +Y down, +Z forward) */
    double focal_x     = 450.0;   /* PS1 GTE projection H scaled by horizontal factor */
    double focal_y     = 450.0;   /* vertical focal length in virtual screen units */
    double center_x    = 256.0;   /* virtual screen center X (e.g. 512/2) */
    double center_y    = 120.0;   /* virtual screen center Y (e.g. 240/2) */
    double vp_left     = 0.0;     /* virtual viewport left */
    double vp_top      = 0.0;     /* virtual viewport top */
    double vp_right    = 512.0;   /* virtual viewport right */
    double vp_bottom   = 240.0;   /* virtual viewport bottom */
    double near_z      = 16.0;    /* view-space near clip plane (> 0) */
    double far_z       = 65536.0; /* view-space far plane (<= 0 for infinite reversed-Z) */
    double jitter_px_x = 0.0;     /* subpixel camera jitter X in output pixels */
    double jitter_px_y = 0.0;     /* subpixel camera jitter Y in output pixels */

    /* Build camera from vertical FOV & exact drawable dimensions (supports wide/odd sizes). */
    static CameraParams from_fov_aspect(const Mat4d &view,
                                        double vfov_radians,
                                        uint32_t width,
                                        uint32_t height,
                                        double near_z,
                                        double far_z,
                                        double jitter_x = 0.0,
                                        double jitter_y = 0.0);

    /* Expand horizontal viewport from base 4:3 to target drawable aspect keeping
     * vertical framing and center unchanged: tan(hFOV/2) = tan(vFOV/2) * aspect. */
    void apply_aspect_expansion(double base_aspect, double target_aspect);

    /* Build reversed-Z Vulkan clip projection matrix [1.0 near -> 0.0 far]. */
    Mat4d build_projection(uint32_t target_w, uint32_t target_h, bool include_jitter) const;
    Mat4d build_view_proj(uint32_t target_w, uint32_t target_h, bool include_jitter) const;

    /* Recover exact linear view-space Z from reversed-Z device depth [1..0]. */
    double linearize_reversed_z(double z_ndc) const;
};

/* Validate recovered continuous FP64 pose matrix against a quantized PS1 Q12 matrix. */
struct FixedPointValidation {
    bool   valid           = false;
    double max_rot_error   = 0.0; /* max abs diff vs Q12/4096 rotation entries */
    double max_trans_error = 0.0;
};

FixedPointValidation validate_fixed_point_matrix_endpoint(
    const Mat4d &continuous_pose,
    const int16_t ps1_rot_q12[9],
    const int32_t ps1_trans[3],
    double rot_tolerance = (2.0 / 4096.0),
    double trans_tolerance = 1.0);

/* =========================================================================
 * M3 Legacy PGXP W-Provenance Validation Gate (Never on Reconstructed Geo!)
 * ========================================================================= */

enum class PgxpProvenanceSource : uint32_t {
    GteNclipValid    = 0u, /* Direct GTE -> CPU -> RAM tracked vertex */
    Missing          = 1u,
    InferredFromOtz  = 2u, /* FORBIDDEN per M3 */
    InferredFromXy   = 3u  /* FORBIDDEN per M3 */
};

struct PgxpCorner {
    bool                 has_valid_xy     = false;
    bool                 has_valid_w      = false;
    bool                 packed_match     = false;
    bool                 generation_match = false;
    PgxpProvenanceSource source           = PgxpProvenanceSource::Missing;
    double               screen_x         = 0.0;
    double               screen_y         = 0.0;
    double               w                = 0.0; /* must be finite and > min_w */
};

struct PgxpTriangleInput {
    uint32_t   group_id         = 0u;
    bool       is_reconstructed = false; /* Must NEVER apply PGXP on reconstructed geo */
    PgxpCorner corners[3];
};

struct PgxpValidationStats {
    uint32_t accepted_tris             = 0u;
    uint32_t missing_source_xy         = 0u;
    uint32_t missing_depth_w           = 0u;
    uint32_t group_fallbacks           = 0u;
    uint32_t rejected_inferred_otz_xy  = 0u;
    uint32_t rejected_on_reconstructed = 0u;
};

/* Validates PGXP triangles requiring valid W at EVERY corner for the coherent group.
 * out_use_pgxp[i] is true ONLY if triangle i and its entire coherent group passed. */
PgxpValidationStats validate_pgxp_groups(const std::vector<PgxpTriangleInput> &tris,
                                         std::vector<bool> &out_use_pgxp,
                                         double min_valid_w = 1e-3);

/* =========================================================================
 * M3 Palette-Aware Texture / UV Island Atlas & Coverage-Preserving Mips
 * ========================================================================= */

struct TextureWindow {
    int32_t mask_x = 0;
    int32_t mask_y = 0;
    int32_t off_x  = 0;
    int32_t off_y  = 0;
};

struct SceneMaterial {
    uint32_t      material_id    = 0u;
    uint64_t      vram_version   = 0u;
    int32_t       tpage_x        = 0;
    int32_t       tpage_y        = 0;
    int32_t       clut_x         = 0;
    int32_t       clut_y         = 0;
    TexDepth      depth          = TexDepth::Direct15Bit;
    TextureWindow tex_window;
    int32_t       uv_limits[4]   = {0, 0, 255, 255}; /* inclusive [u0, v0, u1, v1] */
    uint32_t      flags          = kMatFlagTextured;
    SemiMode      semi_mode      = SemiMode::Opaque;
    TexFilterMode filter_mode    = TexFilterMode::Bilinear;
    float         roughness      = 0.65f;
    float         cutout_ref     = 0.5f;
    int32_t       island_id      = -1; /* >=0 to sample padded gutter-dilated atlas island */
};

struct DecodedTexel {
    float r   = 0.0f; /* sRGB [0..1] */
    float g   = 0.0f;
    float b   = 0.0f;
    float a   = 0.0f; /* 0.0 for raw == 0x0000 transparent cutout, 1.0 otherwise */
    uint8_t stp = 0u; /* PS1 bit 15 */
    uint16_t raw = 0u;
};

/* Unwrap face UVs across 255->0 page seam before interpolation (M3). */
void unwrap_face_uvs(Vec2d uvs[3], bool wrap_u, bool wrap_v);

/* Exact PS1 raw VRAM decode (4-bit CLUT, 8-bit CLUT, 15-bit direct, tex window). */
DecodedTexel decode_ps1_vram_texel(const uint16_t *vram,
                                   const SceneMaterial &mat,
                                   int32_t u,
                                   int32_t v);

/* Isolated per-face UV island with padded gutter dilation & coverage-preserving mips. */
struct TextureIslandMip {
    uint32_t width  = 0u; /* inner width (excluding gutter) */
    uint32_t height = 0u; /* inner height (excluding gutter) */
    uint32_t gutter = 0u; /* padded gutter on all 4 sides */
    uint32_t full_w = 0u; /* width + 2 * gutter */
    uint32_t full_h = 0u; /* height + 2 * gutter */
    std::vector<DecodedTexel> pixels; /* row-major full_w * full_h */

    const DecodedTexel &at_full(int32_t fx, int32_t fy) const;
    float opaque_coverage(float alpha_ref = 0.5f) const;
    /* Bilinear alpha-test coverage (4x4 sub-texel grid per texel, matching GPU
     * filtered cutout rendering — Castano coverage-preserving mip metric). */
    float bilinear_coverage(float alpha_ref = 0.5f, bool wrap_u = false, bool wrap_v = false) const;
};

struct TextureIsland {
    int32_t  u_min    = 0;
    int32_t  v_min    = 0;
    int32_t  u_max    = 0;
    int32_t  v_max    = 0;
    uint32_t gutter   = 4u;
    bool     wrap_u   = false;
    bool     wrap_v   = false;
    std::vector<TextureIslandMip> mips;

    /* Extract from raw 1024x512 VRAM, dilate transparent edges + padded gutters,
     * and build isolated coverage-preserving mip chain. */
    void build_from_vram(const uint16_t *vram,
                         const SceneMaterial &mat,
                         uint32_t gutter_px = 4u,
                         uint32_t max_mip_levels = 6u);

    /* Sample island at unwrapped source texel UV with explicit screen-space derivatives. */
    DecodedTexel sample(double u_texel,
                        double v_texel,
                        TexFilterMode filter,
                        Vec2d duv_dx = {1.0, 0.0},
                        Vec2d duv_dy = {0.0, 1.0}) const;
};

/* =========================================================================
 * Scene Input Structures (Instances, Triangles, HUD & Fades)
 * ========================================================================= */

struct SceneInstance {
    uint64_t instance_id     = 0u;
    uint32_t limb_id         = 0u;
    Mat4d    model_curr;
    Mat4d    model_prev_disp; /* Previous DISPLAYED pose (M2 item 4) */
    bool     history_valid   = true;
    uint32_t reactive_flags  = 0u;
};

struct SourceVertex {
    VertexKey key;
    Vec3d     local_pos;     /* Unsnapped source local position (fixed-point preserved) */
    Vec3d     local_normal;  /* Split-edge or smooth normal */
    Vec4f     local_tangent = {1.0f, 0.0f, 0.0f, 1.0f};
    Vec2d     uv;            /* Source texel UV [0..255] (auto-unwrapped on wrap faces) */
    Vec4f     color         = {0.5f, 0.5f, 0.5f, 1.0f}; /* PS1 0x80 = neutral 0.5 */
};

struct SceneTriangle {
    uint32_t       face_id      = 0u;
    uint32_t       material_id  = 0u;
    CompositeStage stage        = CompositeStage::OpaqueWorld;
    uint32_t       ot_group_id  = 0u; /* Non-zero for coplanar decals/shells */
    int32_t        ot_order     = 0;  /* Explicit back-to-front draw order within stage/group */
    float          depth_bias   = 0.0f; /* Reversed-Z positive bias for OT decals */
    bool           force_affine = false; /* Diagnostic affine comparison only */
    SourceVertex   v[3];
};

/* Output-resolution HUD sprite/rect (strictly depth-exempt & SMAA-exempt). */
struct HudRect {
    int32_t x = 0;
    int32_t y = 0;
    int32_t w = 0;
    int32_t h = 0;
    Vec4f   color_srgb = {1.0f, 1.0f, 1.0f, 1.0f};
    int32_t ot_order   = 0;
};

/* Full-frame FADES stage (strictly depth-exempt, composited over HUD). */
struct FadeState {
    Vec3f color_srgb = {0.0f, 0.0f, 0.0f};
    float alpha      = 0.0f;
    bool  additive   = false;
};

/* =========================================================================
 * Transformed & Clipped Triangle Representation (For Verification & GPU Upload)
 * ========================================================================= */

struct ClippedVertex {
    VertexKey key;
    bool      is_clip_generated = false;
    Vec3d     world_pos;
    Vec3d     view_pos;
    Vec3d     shading_normal;
    Vec4d     clip_jit;       /* Jittered reversed-Z clip space (pre-divide) */
    Vec4d     clip_curr_unj;  /* Unjittered current clip space (motion vectors) */
    Vec4d     clip_prev_unj;  /* Unjittered previous-displayed clip space */
    Vec2d     screen_px;      /* Continuous output pixel coordinate (post-divide) */
    double    z_ndc      = 0.0; /* Reversed-Z [1.0 near -> 0.0 far] */
    double    inv_w      = 1.0; /* 1.0 / clip_jit.w */
    Vec2d     uv;             /* Perspective-exact UV carried through clip */
    Vec4f     color;
};

struct ClippedTriangle {
    uint32_t       face_id      = 0u;
    uint32_t       material_id  = 0u;
    uint64_t       instance_id  = 0u;
    uint32_t       limb_id      = 0u;
    CompositeStage stage        = CompositeStage::OpaqueWorld;
    uint32_t       ot_group_id  = 0u;
    int32_t        ot_order     = 0;
    float          depth_bias   = 0.0f;
    bool           force_affine = false;
    bool           history_valid = true;
    uint32_t       reactive_flags = 0u;
    Vec3d          geo_normal;
    ClippedVertex  v[3];
};

/* =========================================================================
 * Full G-Buffer & Display Output Buffers (M2 item 4)
 * ========================================================================= */

struct GBufferPixel {
    Vec4f    hdr_color        = {0.0f, 0.0f, 0.0f, 0.0f}; /* Linear FP32 HDR RGBA */
    float    linear_view_depth = 0.0f;                    /* View-space Z (0 on BG) */
    float    device_depth     = 0.0f;                     /* Reversed-Z [1..0], 0=far */
    Vec3f    geo_normal       = {0.0f, 0.0f, 0.0f};       /* Unit geometric normal */
    Vec3f    shading_normal   = {0.0f, 0.0f, 0.0f};       /* Unit shading normal */
    Vec2f    oct_geo_normal   = {0.0f, 0.0f};             /* Octahedral packed geo N */
    Vec2f    oct_shade_normal = {0.0f, 0.0f};             /* Octahedral packed shade N */
    Vec3f    albedo           = {0.0f, 0.0f, 0.0f};       /* Linear albedo */
    float    roughness        = 0.0f;
    uint32_t material_id      = 0u;
    uint64_t instance_id      = 0u;
    uint32_t face_id          = 0u;
    uint32_t stage_id         = 0u;
    uint32_t ot_group_id      = 0u;
    Vec2f    motion_uv        = {0.0f, 0.0f};             /* Jitter-free prev->curr UV */
    float    reactive_mask    = 0.0f;                     /* [0..1] temporal reactive */
    Vec2d    sampled_uv       = {0.0, 0.0};               /* Exact interpolated UV (diag) */
    bool     covered          = false;
};

struct DisplayPixel {
    Vec4f color_srgb = {0.0f, 0.0f, 0.0f, 1.0f};
    float hud_mask   = 0.0f; /* 1.0 where HUD or Original mode owns pixel (SMAA-exempt) */
};

struct FrameDiagnostics {
    uint64_t       frame_serial            = 0u;
    uint64_t       generation_id           = 0u;
    uint32_t       world_width             = 0u;
    uint32_t       world_height            = 0u;
    uint32_t       gi_width                = 0u;
    uint32_t       gi_height               = 0u;
    uint32_t       output_width            = 0u;
    uint32_t       output_height           = 0u;
    uint32_t       unique_vertices_cached  = 0u;
    uint32_t       vertex_cache_hits       = 0u;
    uint32_t       edge_clip_cache_hits    = 0u;
    uint32_t       t_junctions_split       = 0u;
    uint32_t       input_triangles           = 0u;
    uint32_t       clipped_triangles         = 0u;
    uint32_t       suppressed_shadow_triangles = 0u;
    uint32_t       stage_draw_counts[7]      = {0u, 0u, 0u, 0u, 0u, 0u, 0u};
    bool           minimized_skipped       = false;
    bool           used_original_fallback  = false;
    bool           feedback_preserved_orig = false;
    PresentationMode effective_mode        = PresentationMode::Remaster;
    LightingTier   effective_tier          = LightingTier::RasterOnly;
    FallbackReason fallback_reason         = FallbackReason::None;
};

/* =========================================================================
 * Composite & SMAA Configuration
 * ========================================================================= */

struct CompositeConfig {
    Vec3f    background_linear       = {0.0f, 0.0f, 0.0f};
    float    exposure                = 1.0f;
    float    split_wipe_x            = -1.0f; /* <0 = off; [0..1] = Orig left / Remaster right */
    bool     enable_display_dither   = true;
    uint32_t dither_bits             = 8u;
    bool     enable_smaa             = true;
    float    smaa_edge_threshold     = 0.08f;
    float    smaa_depth_threshold    = 0.08f;
    uint32_t smaa_max_search_steps   = 8u;
    bool     has_feedback_dependency = false;
    bool     can_reconstruct_feedback = false;
};

/* =========================================================================
 * Main M2/M3 Vulkan Scene Renderer & Deterministic Reference Evaluator
 * ========================================================================= */

class TkVkSceneRenderer {
public:
    TkVkSceneRenderer();

    /* Probe host Vulkan runtime & initialize backend capabilities.
     * Falls back cleanly to Original if Vulkan is unavailable or fails. */
    VulkanDeviceReport initialize(bool probe_host_vulkan = true);

    /* Explicit fault injection / recovery hooks (M2 item 5). */
    void report_device_lost(const std::string &detail);
    void report_validation_failure(const std::string &detail);
    void attempt_recovery(bool probe_host_vulkan = true);

    /* M2 presentation & resolution ownership. */
    void set_presentation_mode(PresentationMode mode);
    void set_effective_lighting_tier(LightingTier tier);
    PresentationMode requested_presentation_mode() const { return requested_mode_; }
    PresentationMode effective_presentation_mode() const { return effective_mode_; }
    LightingTier effective_lighting_tier() const { return effective_tier_; }
    bool suppress_blob_static_shadows() const {
        return effective_mode_ == PresentationMode::Remaster &&
               effective_tier_ == LightingTier::PathTracing &&
               fallback_reason_ == FallbackReason::None;
    }
    FallbackReason fallback_reason() const { return fallback_reason_; }
    const std::string &fallback_detail() const { return fallback_detail_; }

    /* Resize/configure drawable dimensions (supports odd sizes, 0x0 minimize).
     * Bumps resource generation and retires fenced resources cleanly. */
    void configure_dimensions(uint32_t drawable_w,
                              uint32_t drawable_h,
                              float world_scale_percent = 100.0f,
                              float gi_scale_percent = 50.0f,
                              bool dynamic_scaling = false);
    const RenderDimensions &dimensions() const { return dims_; }
    uint64_t resource_generation() const { return resource_generation_; }

    /* Guest VRAM snapshot retention (immutable, never mutates guest VRAM). */
    VramSnapshotPool &vram_pool() { return vram_pool_; }
    const VramSnapshotPool &vram_pool() const { return vram_pool_; }

    /* Texture island atlas management (M3). */
    int32_t register_texture_island(const uint16_t *vram,
                                    const SceneMaterial &mat,
                                    uint32_t gutter_px = 4u,
                                    uint32_t max_mips = 6u);
    void clear_texture_islands();
    const TextureIsland *get_texture_island(int32_t island_id) const;

    /* T-junction splitting pre-pass within matching (instance_id, limb_id). */
    uint32_t split_t_junctions(std::vector<SceneTriangle> &triangles,
                               double collinear_eps = 1e-4) const;

    /* Geometry reconstruction stage (shared vertex_key transform + homogeneous
     * near-plane clipping with canonical edge-intersection caching). */
    std::vector<ClippedTriangle> reconstruct_geometry(
        const CameraParams &curr_cam,
        const CameraParams &prev_disp_cam,
        const std::unordered_map<uint64_t, SceneInstance> &instances,
        const std::vector<SceneTriangle> &input_triangles,
        const std::vector<SceneMaterial> &materials,
        FrameDiagnostics *out_diag = nullptr) const;

    /* Full M2/M3 frame execution:
     *   1. Single-owner target validation (native, repeated, intermediate)
     *   2. Geometry reconstruction + near-plane clipping
     *   3. Ordered reversed-Z + OT-group + semi-transparent G-buffer pass
     *   4. Display-space compositor (HUD + Fades + subtle dither + split wipe)
     *   5. HUD-exempt SMAA pass
     *   6. Updates previous-displayed camera/pose tracking cleanly */
    bool render_frame(const VulkanFrameTarget &target,
                      const CameraParams &curr_cam,
                      const std::unordered_map<uint64_t, SceneInstance> &instances,
                      const std::vector<SceneTriangle> &triangles,
                      const std::vector<SceneMaterial> &materials,
                      const uint16_t *vram_words,
                      const std::vector<HudRect> &hud_rects,
                      const FadeState &fade,
                      const CompositeConfig &comp_cfg,
                      const std::vector<Vec4f> *original_43_frame = nullptr);

    /* Explicit motion vector consumer adapter (M2 item 4). */
    Vec2f query_motion_vector(uint32_t x, uint32_t y, MotionVectorConvention conv) const;

    /* Build GPU-ready uniform/push structs for live Vulkan submission. */
    GpuCameraUbo build_camera_ubo(const CameraParams &curr_cam,
                                  const CameraParams &prev_disp_cam) const;

    /* Access rendered G-buffer, pre-SMAA composite, final post-SMAA display, and diagnostics. */
    const std::vector<GBufferPixel> &gbuffer() const { return gbuffer_; }
    const std::vector<DisplayPixel> &composited() const { return composited_; }
    const std::vector<DisplayPixel> &final_output() const { return final_output_; }
    const FrameDiagnostics &last_diagnostics() const { return last_diag_; }
    const VulkanDeviceReport &device_report() const { return device_report_; }
    const StagingRing &staging_ring() const { return staging_ring_; }

    const GBufferPixel &gbuffer_at(uint32_t x, uint32_t y) const;
    const DisplayPixel &composited_at(uint32_t x, uint32_t y) const;
    const DisplayPixel &final_at(uint32_t x, uint32_t y) const;

    /* Reset temporal history cleanly (on cuts, mode switches, resizes, device loss). */
    void invalidate_history();

private:
    void apply_fallback(FallbackReason reason, const std::string &detail);
    void rasterize_triangle(const ClippedTriangle &tri,
                            const SceneMaterial &mat,
                            const uint16_t *vram_words,
                            uint32_t w,
                            uint32_t h);
    void run_compositor(const VulkanFrameTarget &target,
                        const std::vector<HudRect> &hud_rects,
                        const FadeState &fade,
                        const CompositeConfig &comp_cfg,
                        const std::vector<Vec4f> *original_43_frame);
    void run_smaa(const CompositeConfig &comp_cfg);

    PresentationMode   requested_mode_      = PresentationMode::Remaster;
    PresentationMode   effective_mode_      = PresentationMode::Remaster;
    LightingTier       effective_tier_      = LightingTier::RasterOnly;
    FallbackReason     fallback_reason_     = FallbackReason::None;
    std::string        fallback_detail_;
    VulkanDeviceReport device_report_;

    RenderDimensions   dims_;
    uint64_t           resource_generation_ = 1u;
    uint64_t           last_scene_epoch_    = 0u;
    uint64_t           last_cut_epoch_      = 0u;
    bool               has_prev_disp_cam_   = false;
    CameraParams       prev_disp_cam_;

    VramSnapshotPool   vram_pool_;
    StagingRing        staging_ring_;
    std::vector<TextureIsland> islands_;

    std::vector<GBufferPixel> gbuffer_;
    std::vector<DisplayPixel> composited_;
    std::vector<DisplayPixel> final_output_;
    FrameDiagnostics          last_diag_;
};

} /* namespace remaster */
} /* namespace tk */

#endif /* TK_VK_SCENE_H */

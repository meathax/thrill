/*
 * src/remaster/tk_vk_rt.h — Thrill Kill Remaster M7 Hardware Ray Tracing
 *
 * Vulkan Ray Query capability negotiation, hierarchical BLAS/TLAS lifecycle
 * manager, synchronization barrier planner, fenced scratch/instance allocator,
 * geometric-normal precision ray-origin biasing, and deterministic CPU
 * BVH/ray-query reference evaluator mirroring tk_rt_shadows.comp and
 * tk_rt_reflections.comp.
 *
 * Compile-time configuration:
 *   - TK_RT_ENABLED=1 (default): Full Vulkan RT negotiation, BLAS/TLAS manager,
 *     and ray-query reference path.
 *   - TK_RT_ENABLED=0: Raster-only compile variant with zero RT instructions;
 *     capability negotiation cleanly selects TK_LIGHTING_PATH_RASTER_FALLBACK
 *     without preventing startup.
 *   - TK_RT_USE_VULKAN_HEADERS: Auto-detected via __has_include(<vulkan/vulkan.h>)
 *     when TK_RT_ENABLED=1; enables real Vulkan VkPhysicalDevice/VkDevice
 *     feature-chain assembly and dynamic KHR proc loading (VK_NO_PROTOTYPES).
 */

#ifndef TK_VK_RT_H
#define TK_VK_RT_H

#include <cstddef>
#include <cstdint>
#include <vector>

#ifndef TK_RT_ENABLED
#define TK_RT_ENABLED 1
#endif

#ifndef TK_RT_USE_VULKAN_HEADERS
#if TK_RT_ENABLED && defined(__has_include)
#if __has_include(<vulkan/vulkan.h>)
#define TK_RT_USE_VULKAN_HEADERS 1
#else
#define TK_RT_USE_VULKAN_HEADERS 0
#endif
#else
#define TK_RT_USE_VULKAN_HEADERS 0
#endif
#endif

#if TK_RT_ENABLED && TK_RT_USE_VULKAN_HEADERS
#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <vulkan/vulkan.h>
#endif

namespace tk_rt {

/* =========================================================================
 * Vulkan API & Extension Constants (M7 Ray Queries)
 * ========================================================================= */

inline constexpr uint32_t make_vk_api_version(uint32_t variant,
                                              uint32_t major,
                                              uint32_t minor,
                                              uint32_t patch) noexcept {
    return (variant << 29u) | (major << 22u) | (minor << 12u) | patch;
}

inline constexpr uint32_t kVkApi1_1 = make_vk_api_version(0u, 1u, 1u, 0u);
inline constexpr uint32_t kVkApi1_2 = make_vk_api_version(0u, 1u, 2u, 0u);
inline constexpr uint32_t kVkApi1_3 = make_vk_api_version(0u, 1u, 3u, 0u);

inline constexpr const char *kExtBufferDeviceAddress    = "VK_KHR_buffer_device_address";
inline constexpr const char *kExtAccelerationStructure  = "VK_KHR_acceleration_structure";
inline constexpr const char *kExtDeferredHostOperations = "VK_KHR_deferred_host_operations";
inline constexpr const char *kExtRayQuery               = "VK_KHR_ray_query";
inline constexpr const char *kExtSpirv1_4               = "VK_KHR_spirv_1_4";
inline constexpr const char *kExtShaderFloatControls    = "VK_KHR_shader_float_controls";
inline constexpr const char *kExtDescriptorIndexing     = "VK_EXT_descriptor_indexing";
inline constexpr const char *kExtMemoryBudget           = "VK_EXT_memory_budget";
inline constexpr const char *kExtSynchronization2       = "VK_KHR_synchronization2";

inline constexpr uint32_t kMaxFramesInFlight            = 3u;
inline constexpr uint32_t kDefaultAsBufferAlignment     = 256u;
inline constexpr uint32_t kDefaultInstanceAlignment     = 16u;
inline constexpr uint32_t kDefaultMinScratchAlignment   = 128u;
inline constexpr uint64_t kDefaultMinRtBudgetBytes      = 64ull * 1024ull * 1024ull;
inline constexpr uint32_t kInvalidId                    = 0xFFFFFFFFu;

/* Ray visibility masks (exact match with GLSL shaders) */
inline constexpr uint8_t kRayMaskPrimary          = 0x01u;
inline constexpr uint8_t kRayMaskShadow           = 0x02u;
inline constexpr uint8_t kRayMaskReflection       = 0x04u;
inline constexpr uint8_t kRayMaskGi               = 0x08u;
inline constexpr uint8_t kRayMaskLightBlocker     = 0x10u;
inline constexpr uint8_t kRayMaskHighDetailShadow = 0x20u;
inline constexpr uint8_t kRayMaskAllVisible       = 0x0Fu;

/* =========================================================================
 * Lightweight 3D Math Types (shared across BLAS/TLAS & Shader Parity CPU)
 * ========================================================================= */

struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;
};

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct Vec4 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 0.0f;
};

/* Row-major 3x4 affine transform matching VkTransformMatrixKHR. */
struct Transform3x4 {
    float m[3][4] = {
        {1.0f, 0.0f, 0.0f, 0.0f},
        {0.0f, 1.0f, 0.0f, 0.0f},
        {0.0f, 0.0f, 1.0f, 0.0f},
    };

    static Transform3x4 identity() noexcept;
    static Transform3x4 translation(float tx, float ty, float tz) noexcept;
    static Transform3x4 rotation_y_translation(float yaw_rad, float tx, float ty, float tz) noexcept;
};

struct Aabb {
    Vec3 min_pt = { 1e30f,  1e30f,  1e30f};
    Vec3 max_pt = {-1e30f, -1e30f, -1e30f};

    void expand(const Vec3 &p) noexcept;
    void expand(const Aabb &other) noexcept;
    float surface_area() const noexcept;
    Vec3 centroid() const noexcept;
    bool valid() const noexcept;
};

/* =========================================================================
 * 1. Vulkan RT Capability Negotiation & Feature-Chain Descriptors
 * ========================================================================= */

enum class LightingPath : uint32_t {
    RasterFallback = 0,
    RtRayQuery     = 1,
};

enum class FallbackReason : uint32_t {
    None                     = 0,
    CompiledOut              = 1,
    DisabledAtDeviceCreation = 2,
    ApiVersionTooOld         = 3,
    MissingExtension         = 4,
    MissingFeature           = 5,
    UnsupportedFormat        = 6,
    InsufficientMemoryBudget = 7,
    InvalidLimits            = 8,
    FunctionLoadFailed       = 9,
};

struct DeviceProbe {
    uint32_t api_version = kVkApi1_3;

    const char *const *available_extensions = nullptr;
    uint32_t available_extension_count = 0u;

    /* Probed Vulkan 1.2/1.3 & KHR RT features */
    bool feat_buffer_device_address   = false;
    bool feat_acceleration_structure  = false;
    bool feat_ray_query               = false;
    bool feat_descriptor_indexing     = false;
    bool feat_runtime_descriptor_arr  = false;
    bool feat_scalar_block_layout     = false;
    bool feat_synchronization2        = false;
    bool feat_shader_int64            = false;

    /* Probed VkPhysicalDeviceAccelerationStructurePropertiesKHR & limits */
    uint32_t min_accel_scratch_offset_alignment    = 128u;
    uint32_t storage_buffer_offset_alignment       = 64u;
    uint64_t max_geometry_count                    = 16777215ull;
    uint64_t max_instance_count                    = 16777215ull;
    uint64_t max_primitive_count                   = 536870911ull;
    uint32_t max_per_stage_descriptor_accel_struct = 16u;
    uint32_t max_per_stage_descriptor_sampled_img  = 4096u;

    /* Required storage/vertex format capabilities */
    bool fmt_rgba16f_storage          = false;
    bool fmt_rg16f_storage            = false;
    bool fmt_rgb32f_accel_vertex      = false;

    /* Memory budget (from VK_EXT_memory_budget or device-local heap size) */
    bool     has_memory_budget_ext       = false;
    uint64_t device_local_budget_bytes   = 0ull;
    uint64_t device_local_usage_bytes    = 0ull;
    uint64_t min_required_rt_budget_bytes = kDefaultMinRtBudgetBytes;

    /* Explicit device-creation toggle (M7 exit test: verify RT disabled) */
    bool disable_rt_at_device_creation = false;
};

struct FeatureChainDesc {
    bool enable_buffer_device_address  = false;
    bool enable_acceleration_structure = false;
    bool enable_ray_query              = false;
    bool enable_descriptor_indexing    = false;
    bool enable_synchronization2       = false;
    bool enable_scalar_block_layout    = false;
    uint32_t chain_node_count          = 0u;
    /* Vulkan VkStructureType numeric IDs in exact pNext order */
    uint32_t chain_stypes[8]           = {};
};

struct FunctionTableStatus {
    bool has_get_buffer_device_address         = false;
    bool has_create_accel_struct               = false;
    bool has_destroy_accel_struct              = false;
    bool has_get_accel_struct_build_sizes      = false;
    bool has_get_accel_struct_device_address   = false;
    bool has_cmd_build_accel_structs           = false;
    bool has_cmd_copy_accel_struct             = false;
    bool has_cmd_write_accel_struct_properties = false;
};

struct NegotiationResult {
    bool           startup_ok              = true; /* Never false on missing optional RT */
    bool           rt_enabled              = false;
    LightingPath   effective_path          = LightingPath::RasterFallback;
    FallbackReason fallback_reason         = FallbackReason::None;
    char           fallback_detail[256]    = {};

    const char    *enabled_extensions[12]  = {};
    uint32_t       enabled_extension_count = 0u;

    FeatureChainDesc feature_chain{};

    uint32_t scratch_alignment         = kDefaultMinScratchAlignment;
    uint32_t instance_alignment        = kDefaultInstanceAlignment;
    uint32_t as_buffer_alignment       = kDefaultAsBufferAlignment;
    uint64_t available_rt_budget_bytes = 0ull;
    bool     use_synchronization2      = false;
};

/* Negotiate Vulkan RT capabilities. Missing optional extensions never fail startup. */
NegotiationResult negotiate_rt_capabilities(const DeviceProbe &probe) noexcept;

/* Verify loaded KHR device function pointers; downgrades result cleanly to raster on failure. */
bool validate_rt_function_table(NegotiationResult &negotiation,
                                const FunctionTableStatus &funcs) noexcept;

/* Helper for standard RT-capable Vulkan 1.3 probe (convenience for tools & tests). */
DeviceProbe make_reference_rt_capable_probe() noexcept;

/* Align a byte size or offset up to a power-of-two alignment. */
uint64_t align_up(uint64_t value, uint64_t alignment) noexcept;

#if TK_RT_ENABLED && TK_RT_USE_VULKAN_HEADERS
/* Real Vulkan header interop (VK_NO_PROTOTYPES, zero link-time dependency on vulkan-1). */
struct VulkanRtFeatureChain {
    VkPhysicalDeviceBufferDeviceAddressFeatures       bda{};
    VkPhysicalDeviceAccelerationStructureFeaturesKHR  accel{};
    VkPhysicalDeviceRayQueryFeaturesKHR               ray_query{};
    VkPhysicalDeviceSynchronization2Features          sync2{};
    VkPhysicalDeviceDescriptorIndexingFeatures        desc_indexing{};
    void *pNext_head = nullptr;
};

struct VulkanRtDispatch {
    PFN_vkGetBufferDeviceAddress                  get_buffer_device_address = nullptr;
    PFN_vkCreateAccelerationStructureKHR          create_accel_struct = nullptr;
    PFN_vkDestroyAccelerationStructureKHR         destroy_accel_struct = nullptr;
    PFN_vkGetAccelerationStructureBuildSizesKHR   get_accel_struct_build_sizes = nullptr;
    PFN_vkGetAccelerationStructureDeviceAddressKHR get_accel_struct_device_address = nullptr;
    PFN_vkCmdBuildAccelerationStructuresKHR       cmd_build_accel_structs = nullptr;
    PFN_vkCmdCopyAccelerationStructureKHR         cmd_copy_accel_struct = nullptr;
    PFN_vkCmdWriteAccelerationStructuresPropertiesKHR cmd_write_accel_struct_props = nullptr;
};

void build_vulkan_feature_chain(const NegotiationResult &neg,
                                VulkanRtFeatureChain &out_chain,
                                void *existing_pNext = nullptr) noexcept;

FunctionTableStatus load_vulkan_rt_dispatch(VkDevice device,
                                            PFN_vkGetDeviceProcAddr get_device_proc_addr,
                                            VulkanRtDispatch &out_dispatch) noexcept;
#endif /* TK_RT_ENABLED && TK_RT_USE_VULKAN_HEADERS */

/* =========================================================================
 * 2. Materials, Textures & Geometry Descriptors (Parity with Rasterization)
 * ========================================================================= */

enum class AlphaMode : uint32_t {
    Opaque = 0,
    Cutout = 1, /* Alpha-tested grates, chains, fence bars (non-opaque BLAS range) */
};

enum class SurfaceClass : uint32_t {
    MatteStone = 0,
    GlazedTile = 1,
    WetTile    = 2,
    MetalGrate = 3,
    FreshBlood = 4,
    Skin       = 5,
    Fabric     = 6,
    Chain      = 7,
    Emissive   = 8,
};

enum class GeometryClass : uint32_t {
    StaticArena     = 0, /* Built once per arena load, opaque/cutout separated */
    RigidLimb       = 1, /* Immutable BLAS shared across instances; transform-only updates */
    DeformingMesh   = 2, /* Skinned per pose; fast refit + auto-rebuild on topo/degradation */
    LightBlocker    = 3, /* Reviewed invisible backface/set-leak blocker */
    ParticleDroplet = 4, /* Strictly EXCLUDED from BLAS/TLAS */
    ThinMist        = 5, /* Strictly EXCLUDED from BLAS/TLAS */
    EffectBillboard = 6, /* Strictly EXCLUDED from BLAS/TLAS */
    StockShadowBlob = 7, /* Strictly EXCLUDED from BLAS/TLAS (blob shadow decal) */
    StaticShadow    = 8, /* Strictly EXCLUDED from BLAS/TLAS (static/baked shadow patch) */
};

struct Texture2D {
    uint32_t texture_id      = 0u;
    uint64_t image_version   = 1ull;
    uint64_t palette_version = 1ull;
    uint32_t width           = 0u;
    uint32_t height          = 0u;
    /* Mip chain: mips[0] is full resolution RGBA8 (width * height * 4 bytes). */
    std::vector<std::vector<uint8_t>> mips;

    void build_mip_chain_from_base(uint32_t w, uint32_t h, const std::vector<uint8_t> &rgba8);
    Vec4 sample_lod(float u, float v, float lod) const noexcept;
    float sample_alpha_cutout(float u, float v) const noexcept;
};

struct Material {
    uint32_t     material_id     = 0u;
    uint64_t     image_version   = 1ull;
    uint64_t     palette_version = 1ull;
    AlphaMode    alpha_mode      = AlphaMode::Opaque;
    SurfaceClass surface_class   = SurfaceClass::MatteStone;
    float        alpha_cutoff    = 0.5f;
    Vec3         base_color      = {0.5f, 0.5f, 0.5f};
    float        roughness       = 0.8f;
    float        metallic        = 0.0f;
    float        wetness         = 0.0f;
    Vec3         emission        = {0.0f, 0.0f, 0.0f};
    uint32_t     texture_id      = kInvalidId;
};

struct Vertex {
    Vec3 pos;
    Vec3 normal;
    Vec2 uv;
};

/* Sub-range inside a mesh separating OPAQUE vs CUTOUT geometries. */
struct GeometryRange {
    uint32_t  first_index = 0u;
    uint32_t  index_count = 0u;
    uint32_t  material_id = 0u;
    AlphaMode alpha_mode  = AlphaMode::Opaque;
};

struct MeshData {
    uint64_t                   mesh_key         = 0ull; /* Stable (model_digest, part) or arena key */
    uint32_t                   topology_version = 1u;
    std::vector<Vertex>        vertices;
    std::vector<uint32_t>      indices;
    std::vector<GeometryRange> ranges;
};

/* =========================================================================
 * 3. Synchronization Barrier Plan & Fenced Scratch/Instance Allocator
 * ========================================================================= */

enum class BarrierStage : uint32_t {
    SkinningToBlas       = 0,
    BlasToTlas           = 1,
    InstanceUploadToTlas = 2,
    TlasToRayRead        = 3,
};

struct SyncBarrier {
    BarrierStage stage            = BarrierStage::TlasToRayRead;
    /* Vulkan VkPipelineStageFlags2 / VkAccessFlags2 bit values */
    uint64_t     src_stage_mask2  = 0ull;
    uint64_t     src_access_mask2 = 0ull;
    uint64_t     dst_stage_mask2  = 0ull;
    uint64_t     dst_access_mask2 = 0ull;
    /* Legacy Vulkan 1.0/1.2 VkPipelineStageFlags / VkAccessFlags fallback */
    uint32_t     src_stage_mask1  = 0u;
    uint32_t     src_access_mask1 = 0u;
    uint32_t     dst_stage_mask1  = 0u;
    uint32_t     dst_access_mask1 = 0u;
};

struct BarrierPlan {
    SyncBarrier barriers[4] = {};
    uint32_t    count       = 0u;
};

struct FrameFenceSlot {
    uint64_t fence_value           = 0ull;
    bool     in_flight             = false;
    uint64_t scratch_bytes_used    = 0ull;
    uint64_t instance_bytes_used   = 0ull;
    uint64_t tlas_bytes_used       = 0ull;
    uint32_t blas_builds_this_pose = 0u;
    uint32_t blas_refits_this_pose = 0u;
};

/* =========================================================================
 * 4. Hierarchical BLAS / TLAS Lifecycle Manager + CPU BVH
 * ========================================================================= */

enum class BlasUpdateAction : uint32_t {
    Reused             = 0,
    BuiltFresh         = 1,
    Refitted           = 2,
    RebuiltTopology    = 3,
    RebuiltDegradation = 4,
};

struct BvhNode {
    Aabb     bounds;
    uint32_t left_first = 0u; /* If tri_count > 0: first tri index; else left child node index */
    uint32_t tri_count  = 0u;
};

struct BlasTriangle {
    uint32_t  v0          = 0u;
    uint32_t  v1          = 0u;
    uint32_t  v2          = 0u;
    uint32_t  material_id = 0u;
    AlphaMode alpha_mode  = AlphaMode::Opaque;
    uint32_t  range_index = 0u;
};

struct BlasRecord {
    uint64_t      blas_id                 = 0ull;
    uint64_t      mesh_key                = 0ull;
    GeometryClass geom_class              = GeometryClass::StaticArena;
    uint32_t      topology_version        = 0u;
    uint32_t      opaque_range_count      = 0u;
    uint32_t      cutout_range_count      = 0u;
    uint32_t      opaque_prim_count       = 0u;
    uint32_t      cutout_prim_count       = 0u;
    bool          allow_update            = false;
    uint32_t      ref_count               = 0u;
    uint32_t      refit_count             = 0u;
    uint32_t      rebuild_count           = 0u;
    uint32_t      consecutive_refits      = 0u;
    float         initial_sah_area        = 0.0f;
    float         current_sah_area        = 0.0f;
    float         baseline_nodes_per_ray  = 0.0f;
    uint64_t      measured_rays           = 0ull;
    uint64_t      measured_node_visits    = 0ull;
    uint64_t      as_buffer_bytes         = 0ull;
    uint64_t      build_scratch_bytes     = 0ull;
    uint64_t      update_scratch_bytes    = 0ull;
    uint64_t      retired_at_fence        = 0ull;
    bool          pending_retire          = false;
    BlasUpdateAction last_action          = BlasUpdateAction::BuiltFresh;

    /* CPU BVH geometry mirror (exact parity with GPU BLAS) */
    std::vector<Vertex>       vertices;
    std::vector<BlasTriangle> triangles;
    std::vector<uint32_t>     tri_indices;
    std::vector<BvhNode>      nodes;
    Aabb                      local_bounds;
};

struct InstanceInput {
    uint64_t      instance_id           = 0ull; /* Stable across frames (actor+gen+part) */
    uint32_t      actor_slot            = 0u;
    uint32_t      spawn_generation      = 0u;
    uint32_t      part_index            = 0u;
    GeometryClass geom_class            = GeometryClass::RigidLimb;
    uint64_t      mesh_key              = 0ull;
    uint32_t      topology_version      = 1u;
    Transform3x4  world_transform       = Transform3x4::identity();
    bool          visible_in_world      = true;  /* False for hidden/severed limbs -> EXCLUDED */
    bool          in_camera_frustum     = true;  /* False for off-camera -> STILL INCLUDED */
    bool          is_moving             = false;
    bool          is_high_detail_caster = false; /* Grate bars, hands, feet */
    uint8_t       ray_mask              = kRayMaskAllVisible;
    const MeshData *mesh                = nullptr; /* Required for StaticArena/Deforming or first RigidLimb */
};

struct TlasInstance {
    uint64_t      instance_id           = 0ull;
    uint64_t      blas_id               = 0ull;
    uint32_t      custom_index          = 0u; /* Matches GLSL gl_InstanceCustomIndexEXT */
    GeometryClass geom_class            = GeometryClass::RigidLimb;
    Transform3x4  world_transform       = Transform3x4::identity();
    Transform3x4  inv_world_transform   = Transform3x4::identity();
    Aabb          world_bounds;
    uint8_t       ray_mask              = kRayMaskAllVisible;
    bool          in_camera_frustum     = true;
    bool          is_moving             = false;
    bool          is_high_detail_caster = false;
};

struct PoseBuildInput {
    uint64_t pose_serial = 1ull;
    uint64_t arena_id    = 1ull;
    uint32_t scene_epoch = 1u;
    uint32_t cut_epoch   = 1u;
    uint64_t fence_value = 1ull;
    std::vector<InstanceInput> instances;
};

struct TlasBuildReport {
    bool        rt_active                  = false;
    uint64_t    pose_serial                = 0ull;
    uint32_t    active_instance_count      = 0u;
    uint32_t    off_camera_included_count  = 0u;
    uint32_t    excluded_hidden_limb_count = 0u;
    uint32_t    excluded_droplet_count       = 0u;
    uint32_t    excluded_mist_count          = 0u;
    uint32_t    excluded_billboard_count     = 0u;
    uint32_t    excluded_shadow_blob_count   = 0u;
    uint32_t    excluded_static_shadow_count = 0u;
    uint32_t    arena_blas_built_count     = 0u;
    uint32_t    rigid_blas_built_count     = 0u;
    uint32_t    rigid_blas_shared_hits     = 0u;
    uint32_t    deform_blas_refit_count    = 0u;
    uint32_t    deform_blas_topo_rebuilds  = 0u;
    uint32_t    deform_blas_deg_rebuilds   = 0u;
    uint64_t    scratch_bytes_aligned      = 0ull;
    uint64_t    instance_bytes_aligned     = 0ull;
    uint64_t    tlas_bytes_aligned         = 0ull;
    uint32_t    visible_parts_hash         = 0u;
    uint32_t    fence_slot_index           = 0u;
    BarrierPlan barrier_plan{};
};

struct Ray {
    Vec3  origin;
    Vec3  dir;   /* Unit length */
    float t_min = 0.0f;
    float t_max = 1e30f;
};

struct RayHit {
    bool      hit                 = false;
    float     t                   = 0.0f;
    float     u                   = 0.0f;
    float     v                   = 0.0f;
    uint64_t  instance_id         = 0ull;
    uint32_t  custom_index        = 0u;
    uint32_t  primitive_id        = 0u;
    uint32_t  material_id         = 0u;
    Vec3      world_pos           = {};
    Vec3      geom_normal         = {};
    Vec3      shading_normal      = {};
    Vec2      uv                  = {};
    float     tri_world_area      = 0.0f;
    float     tri_uv_area         = 0.0f;
    bool      front_face          = true;
    bool      is_moving_instance  = false;
    bool      is_high_detail_hit  = false;
    uint32_t  node_visits         = 0u;
    uint32_t  tri_tests           = 0u;
    uint32_t  cutout_alpha_tests  = 0u;
};

/* =========================================================================
 * 5. Area-Light Shadow & Rough Reflection Parity Contracts
 * ========================================================================= */

enum class AreaLightKind : uint32_t {
    Sphere      = 0,
    Disk        = 1,
    Directional = 2,
};

struct AreaLight {
    uint32_t      light_id             = 0u;
    AreaLightKind kind                 = AreaLightKind::Sphere;
    Vec3          position             = {0.0f, 5.0f, 0.0f}; /* Or direction for Directional */
    Vec3          direction            = {0.0f, -1.0f, 0.0f};
    float         radius               = 0.35f; /* World radius (Sphere/Disk) or sin(halfAngle) */
    Vec3          color                = {1.0f, 1.0f, 1.0f};
    float         intensity            = 1.0f;
    float         max_distance         = 50.0f;
    uint8_t       shadow_mask          = kRayMaskShadow;
};

struct SurfaceSample {
    Vec3         world_pos             = {};
    Vec3         geom_normal           = {0.0f, 1.0f, 0.0f};
    Vec3         shading_normal        = {0.0f, 1.0f, 0.0f};
    Vec3         view_dir              = {0.0f, 0.0f, 1.0f}; /* Surface -> Camera */
    Vec3         albedo                = {0.5f, 0.5f, 0.5f};
    float        roughness             = 0.5f;
    float        metallic              = 0.0f;
    float        wetness               = 0.0f;
    SurfaceClass surface_class         = SurfaceClass::MatteStone;
    uint64_t     instance_id           = 0ull;
    bool         is_high_detail_region = false; /* Bars, hands, feet */
    float        pixel_cone_spread_rad = 0.002f;
};

struct ShadowConfig {
    uint32_t base_samples          = 2u;   /* M7: budget 1-2 samples initially */
    uint32_t detail_extra_samples  = 4u;   /* Extra samples on bars/hands/feet & penumbra */
    float    max_history_static    = 8.0f;
    float    max_history_moving    = 2.0f; /* Aggressive <= 2-frame cap for moving blockers */
    float    variance_reject_scale = 2.2f;
    float    reproj_pos_tolerance  = 0.12f;
};

struct ShadowHistoryPixel {
    bool     valid               = false;
    float    visibility_mean     = 1.0f;
    float    visibility_m2       = 0.0f;
    float    blocker_distance    = 0.0f;
    float    penumbra_radius     = 0.0f;
    float    history_len         = 0.0f;
    uint64_t surface_instance_id = 0ull;
    uint64_t blocker_instance_id = 0ull;
    bool     blocker_was_moving  = false;
    Vec3     world_pos           = {};
    uint32_t scene_epoch         = 0u;
    uint32_t cut_epoch           = 0u;
    uint32_t visible_parts_hash  = 0u;
};

struct ShadowResult {
    bool     used_rt                 = false;
    bool     history_was_reset       = false;
    bool     moving_blocker_rej      = false;
    bool     moving_blocker_detected = false; /* Moving blocker crossing/vacating receiver */
    bool     disoccluded             = false; /* Flagged for NRD SIGMA / SVGF history rejection */
    float    raw_visibility          = 1.0f;
    float    filtered_visibility     = 1.0f;
    float    mean_blocker_dist       = 0.0f;
    float    blocker_distance        = 0.0f; /* Clean NRD SIGMA blocker hit distance */
    float    penumbra_radius         = 0.0f; /* Clean NRD SIGMA world-space penumbra width */
    float    history_len             = 0.0f;
    uint32_t samples_taken           = 0u;
    uint32_t cutout_tests            = 0u;
    uint64_t primary_blocker_id      = 0ull;
};

struct ReflectionProbe {
    Vec3 zenith_color  = {0.06f, 0.12f, 0.08f};
    Vec3 horizon_color = {0.10f, 0.14f, 0.11f};
    Vec3 ground_color  = {0.04f, 0.04f, 0.04f};
    Vec3 evaluate(const Vec3 &dir, float roughness) const noexcept;
};

struct ReflectionConfig {
    float    roughness_cutoff        = 0.45f; /* Skip broad matte areas above cutoff */
    float    max_reflection_distance = 18.0f; /* Bounded trace distance */
    uint32_t samples_per_pixel       = 1u;
    float    max_history_static      = 6.0f;
    float    max_history_moving      = 2.0f;
    float    reproj_pos_tolerance    = 0.12f;
};

struct ReflectionHistoryPixel {
    bool     valid               = false;
    Vec3     radiance            = {};
    float    hit_distance        = 0.0f;
    float    history_len         = 0.0f;
    uint64_t surface_instance_id = 0ull;
    uint64_t hit_instance_id     = 0ull;
    Vec3     world_pos           = {};
    uint32_t scene_epoch         = 0u;
    uint32_t cut_epoch           = 0u;
    uint32_t visible_parts_hash  = 0u;
};

struct ReflectionResult {
    bool     used_rt              = false;
    bool     skipped_matte        = false;
    bool     used_probe_fallback  = false;
    bool     hit_geometry         = false;
    bool     history_was_reset    = false;
    Vec3     raw_radiance         = {};
    Vec3     filtered_radiance    = {};
    float    effective_roughness  = 1.0f;
    float    hit_distance         = 0.0f;
    float    selected_mip_level   = 0.0f;
    float    history_len          = 0.0f;
    uint64_t hit_instance_id      = 0ull;
    uint32_t hit_material_id      = kInvalidId;
};

/* =========================================================================
 * 6. Ray-Origin Biasing & Material Helpers (Exact Parity with GLSL)
 * ========================================================================= */

/* Precision-scaled geometric-normal offset (Wachter & Binder, RT Gems).
 * Prevents self-intersection without erasing foot contact shadows. */
Vec3 offset_ray_origin(const Vec3 &world_pos, const Vec3 &geom_normal) noexcept;

/* Effective roughness accounting for surface wetness (fresh blood / wet tile). */
float compute_effective_roughness(float roughness, float wetness) noexcept;

/* Ray-cone mip level from hit footprint and triangle UV/world density. */
float compute_ray_cone_mip(float cone_width_at_hit,
                           float abs_ndotr,
                           float tri_world_area,
                           float tri_uv_area,
                           uint32_t tex_width,
                           uint32_t tex_height,
                           uint32_t mip_count) noexcept;

/* =========================================================================
 * 7. RtSceneManager — Full M7 Acceleration Structure & Ray-Query Engine
 * ========================================================================= */

struct ManagerConfig {
    float    sah_degradation_ratio   = 1.85f; /* Rebuild deforming BLAS when SAH area inflates */
    float    visit_degradation_ratio = 2.0f;  /* Rebuild when avg node visits double baseline */
    uint32_t max_consecutive_refits  = 64u;   /* Safety periodic rebuild cap */
};

struct ManagerStats {
    uint64_t total_arena_blas_builds    = 0ull;
    uint64_t total_rigid_blas_builds    = 0ull;
    uint64_t total_rigid_blas_reuses    = 0ull;
    uint64_t total_deform_blas_builds   = 0ull;
    uint64_t total_deform_blas_refits   = 0ull;
    uint64_t total_deform_topo_rebuilds = 0ull;
    uint64_t total_deform_deg_rebuilds  = 0ull;
    uint64_t total_tlas_builds          = 0ull;
    uint64_t total_blas_retired_freed   = 0ull;
    uint64_t total_rays_traced          = 0ull;
};

class RtSceneManager {
public:
    RtSceneManager();
    ~RtSceneManager();

    /* Initialize with negotiated capabilities (safe even when rt_enabled == false). */
    bool initialize(const NegotiationResult &negotiation,
                    const ManagerConfig &config = ManagerConfig{});

    void reset_arena();

    bool is_rt_active() const noexcept { return negotiation_.rt_enabled; }
    LightingPath effective_lighting_path() const noexcept { return negotiation_.effective_path; }
    const NegotiationResult &negotiation() const noexcept { return negotiation_; }
    const ManagerStats &stats() const noexcept { return stats_; }

    /* Material & Texture registry (shared with rasterization generation IDs). */
    void register_material(const Material &mat);
    void register_texture(const Texture2D &tex);
    const Material *find_material(uint32_t material_id) const noexcept;
    const Texture2D *find_texture(uint32_t texture_id) const noexcept;

    /* Static Arena BLAS: built once per arena_id, separating OPAQUE & CUTOUT ranges. */
    uint64_t register_static_arena(uint64_t arena_id, const MeshData &arena_mesh);

    /* Immutable Rigid Limb BLAS: shared across instances by mesh_key. */
    uint64_t register_or_get_rigid_limb(const MeshData &limb_mesh, bool *out_was_reused = nullptr);

    /* Build/update TLAS and any deforming BLASes for a distinct visible pose. */
    TlasBuildReport build_pose(const PoseBuildInput &pose);

    /* Signal GPU fence completion to recycle scratch/instance slots & free retired BLASes. */
    uint32_t signal_frame_complete(uint64_t completed_fence);

    /* Record measured GPU/CPU traversal visits on a deforming BLAS (for degradation rebuild). */
    void note_blas_traversal_sample(uint64_t blas_id, uint32_t node_visits);

    /* Inspect BLAS/TLAS records for verification & telemetry. */
    const BlasRecord *find_blas(uint64_t blas_id) const noexcept;
    const BlasRecord *find_deforming_blas_for_instance(uint64_t instance_id) const noexcept;
    const std::vector<TlasInstance> &active_tlas_instances() const noexcept { return tlas_instances_; }
    const FrameFenceSlot &fence_slot(uint32_t idx) const noexcept {
        return fence_slots_[idx % kMaxFramesInFlight];
    }
    uint32_t pending_retired_blas_count() const noexcept;
    uint32_t current_scene_epoch() const noexcept { return current_scene_epoch_; }
    uint32_t current_cut_epoch() const noexcept { return current_cut_epoch_; }
    uint32_t current_visible_parts_hash() const noexcept { return current_visible_parts_hash_; }

    /* Hardware-parity ray query traversal (supports OPAQUE + alpha-cutout candidate testing). */
    RayHit trace_closest(const Ray &ray, uint8_t cull_mask) const noexcept;
    bool   trace_any_hit(const Ray &ray,
                         uint8_t cull_mask,
                         RayHit *out_hit = nullptr) const noexcept;

    /* Parity evaluator mirroring src/render/shaders/tk_rt_shadows.comp. */
    ShadowResult evaluate_area_shadow(const SurfaceSample &surface,
                                      const AreaLight &light,
                                      uint32_t pixel_x,
                                      uint32_t pixel_y,
                                      uint32_t frame_index,
                                      const ShadowConfig &cfg,
                                      ShadowHistoryPixel *history = nullptr) const noexcept;

    /* Parity evaluator mirroring src/render/shaders/tk_rt_reflections.comp. */
    ReflectionResult evaluate_reflection(const SurfaceSample &surface,
                                         const AreaLight *lights,
                                         uint32_t light_count,
                                         const ReflectionProbe &probe,
                                         uint32_t pixel_x,
                                         uint32_t pixel_y,
                                         uint32_t frame_index,
                                         const ReflectionConfig &cfg,
                                         ReflectionHistoryPixel *history = nullptr) const noexcept;

private:
    NegotiationResult negotiation_{};
    ManagerConfig     config_{};
    mutable ManagerStats stats_{};

    uint64_t next_blas_id_               = 1ull;
    uint64_t active_arena_id_            = 0ull;
    uint64_t active_arena_blas_id_       = 0ull;
    uint64_t last_pose_serial_           = 0ull;
    uint32_t current_scene_epoch_        = 0u;
    uint32_t current_cut_epoch_          = 0u;
    uint32_t current_visible_parts_hash_ = 0u;

    std::vector<Material>     materials_;
    std::vector<Texture2D>    textures_;
    std::vector<BlasRecord>   blas_pool_;
    std::vector<TlasInstance> tlas_instances_;
    std::vector<BvhNode>      tlas_nodes_;
    std::vector<uint32_t>     tlas_inst_indices_;
    FrameFenceSlot            fence_slots_[kMaxFramesInFlight]{};

    struct DeformingBinding {
        uint64_t instance_id = 0ull;
        uint64_t blas_id     = 0ull;
    };
    std::vector<DeformingBinding> deform_bindings_;

    BlasRecord *find_blas_mut(uint64_t blas_id) noexcept;
    BlasRecord *find_rigid_blas_by_key_mut(uint64_t mesh_key) noexcept;
    void build_blas_bvh(BlasRecord &blas, const MeshData &mesh);
    void refit_blas_bvh(BlasRecord &blas, const MeshData &mesh);
    void build_tlas_bvh();
    bool evaluate_cutout_candidate(const BlasRecord &blas,
                                   const BlasTriangle &tri,
                                   float u,
                                   float v) const noexcept;
    bool intersect_blas(const BlasRecord &blas,
                        const TlasInstance &inst,
                        const Ray &world_ray,
                        bool terminate_on_first_hit,
                        float &io_closest_t,
                        RayHit &io_hit) const noexcept;
};

} /* namespace tk_rt */

#endif /* TK_VK_RT_H */

#version 460
/*
 * tk_world.vert — Thrill Kill Remaster (M2/M3) Unsnapped Reversed-Z World Vertex Shader
 *
 * Transforms original source local-space geometry through an unsnapped floating-point
 * world -> view -> reversed-Z projection chain, generating:
 *   - Jittered reversed-Z clip position [1.0 near -> 0.0 far] for rasterization
 *   - Unjittered current & previous-displayed clip positions for jitter-free motion vectors
 *   - Sharp split-edge inverse-transpose shading normals & orthonormal tangent frame
 *   - Perspective-correct UV coordinates (carried via hardware 1/W interpolation)
 *   - Full G-buffer instance / face / material identity passthrough
 */

layout(location = 0) in vec3  a_local_pos;
layout(location = 1) in vec3  a_local_normal;
layout(location = 2) in vec4  a_local_tangent;   /* xyz = tangent, w = handedness (+/-1) */
layout(location = 3) in vec2  a_uv;              /* unwrapped source texel UVs */
layout(location = 4) in vec4  a_color;           /* high-precision Gouraud vertex colour */
layout(location = 5) in uvec4 a_meta;            /* x=instance, y=face, z=material, w=flags */

layout(set = 0, binding = 0, std140) uniform FrameCameraUBO {
    mat4 view_proj_jittered;
    mat4 view_proj_unjittered;
    mat4 prev_disp_view_proj_unjittered;
    mat4 view_matrix;
    vec4 viewport_and_jitter;   /* xy = world_w, world_h; zw = jitter_px_x, jitter_px_y */
    vec4 depth_params;          /* x = near_z, y = far_z, z = base_bias, w = frame_flags */
} u_cam;

struct InstancePose {
    mat4  model_curr;
    mat4  model_prev_disp;      /* previous DISPLAYED pose (never skipped intermediate) */
    mat4  normal_matrix;        /* inverse-transpose of model_curr upper 3x3 */
    uvec4 instance_flags;       /* x=history_valid, y=pass_mask, z=ot_group, w=reactive_flags */
};

layout(set = 0, binding = 1, std430) readonly buffer InstancePoseBuffer {
    InstancePose poses[];
} b_instances;

layout(push_constant) uniform WorldPush {
    uint  stage_id;             /* 0=BG, 1=OPAQUE, 2=CUTOUT, 3=OT_PROTECTED, 4=TRANSPARENT */
    uint  ot_group_id;          /* active OT group (non-zero for coplanar decals/shells) */
    float depth_bias;           /* reversed-Z positive depth bias for OT decals */
    uint  filter_mode;          /* 0=nearest, 1=bilinear, 2=trilinear_aniso */
    uint  semipass;             /* 0=all, 1=STP0_opaque, 2=STP1_semi */
    uint  diag_flags;           /* bit 0 = force affine UV diagnostic */
} pc;

layout(location = 0) smooth        out vec3  v_world_pos;
layout(location = 1) smooth        out vec3  v_view_pos;
layout(location = 2) smooth        out vec3  v_shading_normal;
layout(location = 3) smooth        out vec4  v_tangent;
layout(location = 4) smooth        out vec2  v_uv_persp;
layout(location = 5) noperspective out vec2  v_uv_affine;
layout(location = 6) smooth        out vec4  v_color;
layout(location = 7) smooth        out vec4  v_curr_clip_unjit;
layout(location = 8) smooth        out vec4  v_prev_clip_unjit;
layout(location = 9) flat          out uvec4 v_ids;
layout(location = 10) flat         out uvec2 v_history_reactive;

void main() {
    uint inst_idx = a_meta.x;
    InstancePose inst = b_instances.poses[inst_idx];

    vec4 local_h = vec4(a_local_pos, 1.0);
    vec4 world_curr = inst.model_curr * local_h;
    vec4 world_prev = inst.model_prev_disp * local_h;

    vec4 clip_jit       = u_cam.view_proj_jittered * world_curr;
    vec4 clip_curr_unj  = u_cam.view_proj_unjittered * world_curr;
    vec4 clip_prev_unj  = u_cam.prev_disp_view_proj_unjittered * world_prev;

    /* Reversed-Z positive depth bias pushes OT-protected coplanar decals slightly
     * toward the near plane (1.0) in clip space, scaled by W for uniform NDC offset. */
    if (pc.depth_bias != 0.0) {
        clip_jit.z += pc.depth_bias * clip_jit.w;
    }

    gl_Position = clip_jit;

    v_world_pos = world_curr.xyz;
    v_view_pos  = (u_cam.view_matrix * world_curr).xyz;

    /* Inverse-transpose normal matrix preserves perpendicularity under non-uniform scale
     * and respects pre-split sharp edges (never averaging across hard PS1 facets). */
    mat3 nmat = mat3(inst.normal_matrix);
    vec3 n_w = nmat * a_local_normal;
    float n_len = length(n_w);
    v_shading_normal = (n_len > 1e-6) ? (n_w / n_len) : vec3(0.0, -1.0, 0.0);

    vec3 t_w = mat3(inst.model_curr) * a_local_tangent.xyz;
    float t_len = length(t_w);
    vec3 t_unit = (t_len > 1e-6) ? (t_w / t_len) : vec3(1.0, 0.0, 0.0);
    /* Re-orthogonalize tangent against shading normal via Gram-Schmidt. */
    t_unit = t_unit - v_shading_normal * dot(v_shading_normal, t_unit);
    float t_ortho_len = length(t_unit);
    v_tangent = vec4((t_ortho_len > 1e-6) ? (t_unit / t_ortho_len) : vec3(1.0, 0.0, 0.0),
                     a_local_tangent.w);

    v_uv_persp  = a_uv;
    v_uv_affine = a_uv;
    v_color     = a_color;

    v_curr_clip_unjit = clip_curr_unj;
    v_prev_clip_unjit = clip_prev_unj;

    /* Pack stage & OT group cleanly into ids.w: upper 16 = stage, lower 16 = ot_group. */
    uint packed_stage_ot = ((pc.stage_id & 0xFFFFu) << 16u) | (pc.ot_group_id & 0xFFFFu);
    v_ids = uvec4(a_meta.z, inst_idx, a_meta.y, packed_stage_ot);

    /* Combine per-instance history validity with per-vertex/material reactive flags. */
    uint hist_ok = inst.instance_flags.x & 1u;
    uint react_bits = inst.instance_flags.w | (a_meta.w & 0xFFFFu);
    v_history_reactive = uvec2(hist_ok, react_bits);
}

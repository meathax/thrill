#version 460
/*
 * tk_world.frag — Thrill Kill Remaster (M2/M3) Perspective-Correct G-Buffer Fragment Shader
 *
 * Implements:
 *   - Hardware perspective-correct UV interpolation (applied once; affine diag toggleable)
 *   - PS1 4-bit / 8-bit CLUT & 15-bit direct ABGR1555 decode from retained raw R16_UINT VRAM
 *   - Texture window masking, 255->0 wrap after interpolation, transparent-0 cutout & STP bit 15
 *   - Padded gutter-dilated per-island atlas sampling with explicit derivatives (zero atlas bleed)
 *   - Selectable Nearest, Bilinear (cutout-aware), and Trilinear/Anisotropic filtering
 *   - Full G-buffer MRT outputs: linear HDR colour, linear albedo + roughness, octahedral
 *     geometric & shading normals, jitter-free previous-displayed-pose motion vectors,
 *     linear view depth, reactive mask, and (material, instance, face, stage/OT) IDs.
 */

layout(location = 0) smooth        in vec3  v_world_pos;
layout(location = 1) smooth        in vec3  v_view_pos;
layout(location = 2) smooth        in vec3  v_shading_normal;
layout(location = 3) smooth        in vec4  v_tangent;
layout(location = 4) smooth        in vec2  v_uv_persp;
layout(location = 5) noperspective in vec2  v_uv_affine;
layout(location = 6) smooth        in vec4  v_color;
layout(location = 7) smooth        in vec4  v_curr_clip_unjit;
layout(location = 8) smooth        in vec4  v_prev_clip_unjit;
layout(location = 9) flat          in uvec4 v_ids;
layout(location = 10) flat         in uvec2 v_history_reactive;

layout(set = 0, binding = 0, std140) uniform FrameCameraUBO {
    mat4 view_proj_jittered;
    mat4 view_proj_unjittered;
    mat4 prev_disp_view_proj_unjittered;
    mat4 view_matrix;
    vec4 viewport_and_jitter;
    vec4 depth_params;
} u_cam;

struct MaterialRecord {
    ivec4 tpage_clut;       /* xy = tpage base (VRAM px), zw = clut base (VRAM px) */
    ivec4 tex_window;       /* x=mask_x, y=mask_y, z=off_x, w=off_y (8-texel units) */
    ivec4 uv_limits;        /* inclusive source UV island bounds [u0, v0, u1, v1] */
    vec4  atlas_uv_rect;    /* xy = atlas origin (norm), zw = atlas inner size (norm) */
    vec4  surface_params;   /* x = roughness, y = alpha_cutout_ref, z = wrap_mask, w = pad */
    uvec4 flags;            /* x = depth_mode (0=4b,1=8b,2=15b,3=untex), y = draw_flags,
                             * z = semi_mode (0..3, 0xFFFF=opaque), w = use_atlas */
};

layout(set = 1, binding = 0) uniform usampler2D u_vram_raw;
layout(set = 1, binding = 1) uniform sampler2D  u_atlas_albedo;
layout(set = 1, binding = 2) uniform sampler2D  u_atlas_material;
layout(set = 1, binding = 3, std430) readonly buffer MaterialTable {
    MaterialRecord mats[];
} b_materials;

layout(push_constant) uniform WorldPush {
    uint  stage_id;
    uint  ot_group_id;
    float depth_bias;
    uint  filter_mode;      /* 0=nearest, 1=bilinear, 2=trilinear_aniso */
    uint  semipass;         /* 0=all, 1=STP0_opaque, 2=STP1_semi */
    uint  diag_flags;       /* bit 0 = affine UV diagnostic, bit 1 = raw_unlit */
} pc;

/* Full G-Buffer MRT outputs (device reversed-Z depth written automatically to D32_SFLOAT). */
layout(location = 0) out vec4  o_hdr_color;        /* Linear HDR RGBA */
layout(location = 1) out vec4  o_albedo_roughness; /* Linear RGB albedo, A = roughness */
layout(location = 2) out vec4  o_normals;          /* xy = oct(geoN), zw = oct(shadeN) */
layout(location = 3) out vec4  o_motion_depth;     /* xy = motion UV, z = viewZ, w = reactive */
layout(location = 4) out uvec4 o_ids;              /* material, instance, face, stage|ot */

/* Draw flag bits matching TkMaterialFlags in tk_vk_scene.h */
const uint MAT_FLAG_TEXTURED    = 1u << 0u;
const uint MAT_FLAG_RAW_TEX     = 1u << 1u;
const uint MAT_FLAG_MASK_SET    = 1u << 2u;
const uint MAT_FLAG_WRAP_U      = 1u << 3u;
const uint MAT_FLAG_WRAP_V      = 1u << 4u;
const uint MAT_FLAG_ANIM_PAL    = 1u << 5u;

/* Exact sRGB -> Linear conversion for high-precision Remaster colour pipeline. */
vec3 srgb_to_linear(vec3 c) {
    bvec3 cutoff = lessThanEqual(c, vec3(0.04045));
    vec3 lo = c / 12.92;
    vec3 hi = pow(max((c + vec3(0.055)) / 1.055, vec3(0.0)), vec3(2.4));
    return mix(hi, lo, cutoff);
}

/* Unit vector -> Octahedral [-1, 1]^2 encoding (Cigolle et al., JCGT 2014). */
vec2 oct_encode(vec3 n) {
    float l1 = abs(n.x) + abs(n.y) + abs(n.z);
    vec2 p = (l1 > 1e-6) ? (n.xy / l1) : vec2(0.0);
    if (n.z < 0.0) {
        vec2 s = vec2(p.x >= 0.0 ? 1.0 : -1.0, p.y >= 0.0 ? 1.0 : -1.0);
        p = (1.0 - abs(p.yx)) * s;
    }
    return p;
}

int vram_fetch_raw(int x, int y) {
    return int(texelFetch(u_vram_raw, ivec2(x & 1023, y & 511), 0).r);
}

/* Exact PS1 texel address & CLUT lookup with texture window + island clamp. */
int ps1_fetch_texel(MaterialRecord mat, int u, int v) {
    if ((mat.tex_window.x | mat.tex_window.y) != 0) {
        u = u & 255;
        v = v & 255;
        u = (u & ~(mat.tex_window.x * 8)) | ((mat.tex_window.z & mat.tex_window.x) * 8);
        v = (v & ~(mat.tex_window.y * 8)) | ((mat.tex_window.w & mat.tex_window.y) * 8);
    } else {
        /* Clamp in the base page BEFORE modulo-256 wrap so negative / >255 UVs
         * (e.g. -0.001 -> -1 at u0==0 or 256 at u1==255) clamp to u0/u1 instead
         * of wrapping across 255<->0 to the opposite island edge. */
        if ((mat.flags.y & MAT_FLAG_WRAP_U) == 0u) {
            u = clamp(u, mat.uv_limits.x, mat.uv_limits.z);
        }
        if ((mat.flags.y & MAT_FLAG_WRAP_V) == 0u) {
            v = clamp(v, mat.uv_limits.y, mat.uv_limits.w);
        }
        u = u & 255;
        v = v & 255;
    }

    uint depth_mode = mat.flags.x;
    if (depth_mode == 0u) {
        int word = vram_fetch_raw(mat.tpage_clut.x + (u >> 2), mat.tpage_clut.y + v);
        int idx  = (word >> ((u & 3) * 4)) & 0xF;
        return vram_fetch_raw(mat.tpage_clut.z + idx, mat.tpage_clut.w);
    } else if (depth_mode == 1u) {
        int word = vram_fetch_raw(mat.tpage_clut.x + (u >> 1), mat.tpage_clut.y + v);
        int idx  = (word >> ((u & 1) * 8)) & 0xFF;
        return vram_fetch_raw(mat.tpage_clut.z + idx, mat.tpage_clut.w);
    }
    return vram_fetch_raw(mat.tpage_clut.x + u, mat.tpage_clut.y + v);
}

vec3 unpack_abgr1555(int raw) {
    return vec3(float(raw & 31),
                float((raw >> 5) & 31),
                float((raw >> 10) & 31)) / 31.0;
}

int clamp_island_neighbour(MaterialRecord mat, ivec2 base, ivec2 p) {
    if ((mat.tex_window.x | mat.tex_window.y) == 0) {
        if ((mat.flags.y & MAT_FLAG_WRAP_U) == 0u) {
            p.x = clamp(p.x, mat.uv_limits.x, mat.uv_limits.z);
        }
        if ((mat.flags.y & MAT_FLAG_WRAP_V) == 0u) {
            p.y = clamp(p.y, mat.uv_limits.y, mat.uv_limits.w);
        }
    }
    return ps1_fetch_texel(mat, p.x, p.y);
}

void main() {
    uint mat_id = v_ids.x;
    MaterialRecord mat = b_materials.mats[mat_id];

    vec2 uv_texel = ((pc.diag_flags & 1u) != 0u) ? v_uv_affine : v_uv_persp;
    vec2 duv_dx   = dFdx(uv_texel);
    vec2 duv_dy   = dFdy(uv_texel);

    vec3  tex_srgb = vec3(1.0);
    float alpha_out = 1.0;
    int   stp_bit = 0;
    float roughness = mat.surface_params.x;

    bool is_textured = ((mat.flags.y & MAT_FLAG_TEXTURED) != 0u) && (mat.flags.x < 3u);

    if (is_textured) {
        if (mat.flags.w != 0u && pc.filter_mode >= 1u) {
            /* Sample isolated padded gutter-dilated UV island from pre-decoded RGBA atlas
             * using explicit derivatives (textureGrad) clamped strictly inside the inner
             * island half-texel domain so neighbouring atlas islands can NEVER bleed. */
            vec2 island_min = vec2(mat.uv_limits.xy);
            vec2 island_size = max(vec2(mat.uv_limits.zw - mat.uv_limits.xy + ivec2(1)), vec2(1.0));
            vec2 local_uv = uv_texel - island_min;
            if ((mat.flags.y & MAT_FLAG_WRAP_U) != 0u) {
                local_uv.x = mod(local_uv.x, island_size.x);
            } else {
                local_uv.x = clamp(local_uv.x, 0.5, island_size.x - 0.5);
            }
            if ((mat.flags.y & MAT_FLAG_WRAP_V) != 0u) {
                local_uv.y = mod(local_uv.y, island_size.y);
            } else {
                local_uv.y = clamp(local_uv.y, 0.5, island_size.y - 0.5);
            }
            vec2 norm_local = local_uv / island_size;
            vec2 atlas_uv = mat.atlas_uv_rect.xy + norm_local * mat.atlas_uv_rect.zw;
            vec2 atlas_dx = (duv_dx / island_size) * mat.atlas_uv_rect.zw;
            vec2 atlas_dy = (duv_dy / island_size) * mat.atlas_uv_rect.zw;

            vec4 sampled = textureGrad(u_atlas_albedo, atlas_uv, atlas_dx, atlas_dy);
            vec4 mat_smp = textureGrad(u_atlas_material, atlas_uv, atlas_dx, atlas_dy);
            float cutout_ref = (mat.surface_params.y > 0.0) ? mat.surface_params.y : 0.5;
            if (sampled.a < cutout_ref) {
                discard;
            }
            tex_srgb = sampled.rgb;
            alpha_out = sampled.a;
            roughness = clamp(mat_smp.g > 0.0 ? mat_smp.g : roughness, 0.04, 1.0);
            stp_bit = (mat_smp.a >= 0.5) ? 1 : 0;
        } else if (pc.filter_mode == 0u) {
            /* Crisp Nearest PS1 CLUT/1555 lookup — always selectable in Remaster. */
            int raw = ps1_fetch_texel(mat, int(floor(uv_texel.x)), int(floor(uv_texel.y)));
            if (raw == 0) {
                discard;
            }
            tex_srgb = unpack_abgr1555(raw);
            stp_bit = (raw >> 15) & 1;
        } else {
            /* Palette-decoded cutout-aware bilinear filter directly over raw VRAM.
             * Base nearest texel is cutout authority; transparent neighbours get 0 weight
             * so alpha edges never develop dark/neighbour halos. */
            int iu = int(floor(uv_texel.x));
            int iv = int(floor(uv_texel.y));
            float fx = uv_texel.x - float(iu) - 0.5;
            float fy = uv_texel.y - float(iv) - 0.5;
            int sx = (fx < 0.0) ? -1 : 1;
            int sy = (fy < 0.0) ? -1 : 1;
            fx = abs(fx);
            fy = abs(fy);

            int c00 = ps1_fetch_texel(mat, iu, iv);
            if (c00 == 0) {
                discard;
            }
            ivec2 base_uv = ivec2(iu, iv);
            int c10 = clamp_island_neighbour(mat, base_uv, ivec2(iu + sx, iv));
            int c01 = clamp_island_neighbour(mat, base_uv, ivec2(iu, iv + sy));
            int c11 = clamp_island_neighbour(mat, base_uv, ivec2(iu + sx, iv + sy));

            float w00 = (1.0 - fx) * (1.0 - fy);
            float w10 = (c10 == 0 ? 0.0 : 1.0) * fx * (1.0 - fy);
            float w01 = (c01 == 0 ? 0.0 : 1.0) * (1.0 - fx) * fy;
            float w11 = (c11 == 0 ? 0.0 : 1.0) * fx * fy;
            float wsum = max(w00 + w10 + w01 + w11, 1e-6);

            tex_srgb = (unpack_abgr1555(c00) * w00 +
                        unpack_abgr1555(c10) * w10 +
                        unpack_abgr1555(c01) * w01 +
                        unpack_abgr1555(c11) * w11) / wsum;
            float stpf = (float((c00 >> 15) & 1) * w00 +
                          float((c10 >> 15) & 1) * w10 +
                          float((c01 >> 15) & 1) * w01 +
                          float((c11 >> 15) & 1) * w11) / wsum;
            stp_bit = (stpf >= 0.5) ? 1 : 0;
        }
    } else {
        /* Untextured flat/Gouraud primitive. */
        tex_srgb = vec3(1.0);
        stp_bit = (mat.flags.z != 0xFFFFu) ? 1 : 0;
    }

    /* Enforce STP pass split so opaque (STP=0) and semi-transparent (STP=1) texels
     * honor exact PS1 semi-transparency semantics and depth write rules. */
    if (pc.semipass == 1u && stp_bit != 0) discard;
    if (pc.semipass == 2u && stp_bit == 0) discard;

    /* High-precision PS1 *2-around-0x80 modulation (no 5-bit banding truncation). */
    vec3 modulated_srgb = tex_srgb;
    if (!is_textured) {
        modulated_srgb = v_color.rgb;
    } else if ((mat.flags.y & MAT_FLAG_RAW_TEX) == 0u) {
        modulated_srgb = clamp(tex_srgb * v_color.rgb * 2.0, 0.0, 1.0);
    }

    vec3 linear_albedo = srgb_to_linear(tex_srgb);
    vec3 linear_hdr    = srgb_to_linear(modulated_srgb);

    /* Geometric normal from world-space screen derivatives (exact flat facet normal). */
    vec3 dpdx = dFdx(v_world_pos);
    vec3 dpdy = dFdy(v_world_pos);
    vec3 geo_cross = cross(dpdx, dpdy);
    float geo_len = length(geo_cross);
    vec3 geo_n = (geo_len > 1e-8) ? (geo_cross / geo_len) : normalize(v_shading_normal);
    vec3 shade_n = normalize(v_shading_normal);
    if (dot(geo_n, shade_n) < 0.0) {
        geo_n = -geo_n;
    }

    /* Jitter-free motion vector from previous DISPLAYED pose -> current pose.
     * Both clip positions were computed with UNJITTERED view-projection matrices, so
     * static geometry yields strictly (0.0, 0.0) regardless of subpixel camera jitter. */
    vec2 motion_uv = vec2(0.0);
    bool hist_valid = (v_history_reactive.x != 0u) &&
                      (abs(v_curr_clip_unjit.w) > 1e-6) &&
                      (abs(v_prev_clip_unjit.w) > 1e-6);
    if (hist_valid) {
        vec2 curr_ndc = v_curr_clip_unjit.xy / v_curr_clip_unjit.w;
        vec2 prev_ndc = v_prev_clip_unjit.xy / v_prev_clip_unjit.w;
        motion_uv = (curr_ndc - prev_ndc) * 0.5;
    }

    /* Reactive mask for temporal reconstructors/denoisers:
     * high on cuts/invalid history, transparent world, cutouts, animated palettes. */
    float reactive = 0.0;
    if (!hist_valid) reactive = 1.0;
    if (pc.stage_id == 4u) reactive = max(reactive, 0.85);   /* TRANSPARENT_WORLD */
    if (pc.stage_id == 2u) reactive = max(reactive, 0.50);   /* CUTOUTS */
    if ((mat.flags.y & MAT_FLAG_ANIM_PAL) != 0u) reactive = max(reactive, 0.75);
    if ((v_history_reactive.y & 1u) != 0u) reactive = 1.0;

    float linear_view_z = v_view_pos.z;

    bool mask_bit = (stp_bit != 0) || ((mat.flags.y & MAT_FLAG_MASK_SET) != 0u);
    o_hdr_color        = vec4(linear_hdr, (pc.stage_id == 4u) ? alpha_out : (mask_bit ? 1.0 : 1.0));
    o_albedo_roughness = vec4(linear_albedo, roughness);
    o_normals          = vec4(oct_encode(geo_n), oct_encode(shade_n));
    o_motion_depth     = vec4(motion_uv, linear_view_z, reactive);
    o_ids              = v_ids;
}

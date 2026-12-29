#version 460
/*
 * tk_composite.frag — Thrill Kill Remaster (M2/M3) Ordered Display-Space Compositor FS
 *
 * Merges layers strictly in display space following M2's deterministic stage order:
 *   BACKGROUND -> OPAQUE_WORLD -> CUTOUTS -> OT_PROTECTED_GROUPS ->
 *   TRANSPARENT_WORLD -> (optional legacy feedback/OT layer) -> HUD -> FADES
 *
 * Guarantees:
 *   - HUD/UI is composited at exact output resolution and never sampled twice
 *   - Outputs explicit o_hud_mask so downstream SMAA strictly exempts HUD text
 *   - Subtle final display dither (Interleaved Gradient Noise) in Remaster ONLY
 *     (Original preserves native PS1 quantization/ordered dither — zero double dither)
 *   - Supports Original/Remaster presentation selection & developer split wipe
 */

layout(location = 0) in vec2 v_uv;

layout(set = 0, binding = 0) uniform sampler2D u_world_hdr;       /* Linear HDR world target */
layout(set = 0, binding = 1) uniform sampler2D u_legacy_ot_layer; /* Protected legacy/feedback */
layout(set = 0, binding = 2) uniform sampler2D u_hud_layer;       /* Output-res crisp 2D HUD */
layout(set = 0, binding = 3) uniform sampler2D u_original_vram;   /* Native 4:3 Original VRAM */

layout(push_constant) uniform CompositePush {
    vec4  fade_color;         /* rgb = fade colour (sRGB), a = fade strength [0..1] */
    vec4  orig_rect;          /* xy = origin, zw = size of 4:3 Original crop in output UV */
    vec2  output_size;        /* exact drawable pixels (supports odd sizes e.g. 1919x1079) */
    float exposure;           /* linear exposure multiplier (default 1.0) */
    float split_wipe_x;       /* < 0.0 = off; [0..1] = Original left / Remaster right */
    uint  presentation_mode;  /* 0 = ORIGINAL, 1 = REMASTER */
    uint  flags;              /* bit0=enable_dither, bit1=has_legacy_ot, bit2=hdr_output,
                               * bit3=fade_additive, bit4=feedback_fallback_original */
    uint  frame_index;        /* monotonic frame serial for temporal-safe IGN dither */
    uint  dither_bits;        /* output quantization bits (8 or 10) */
} pc;

layout(location = 0) out vec4  o_color;
layout(location = 1) out float o_hud_mask;

const uint COMP_FLAG_DITHER          = 1u << 0u;
const uint COMP_FLAG_LEGACY_OT       = 1u << 1u;
const uint COMP_FLAG_HDR_OUTPUT      = 1u << 2u;
const uint COMP_FLAG_FADE_ADDITIVE   = 1u << 3u;
const uint COMP_FLAG_FEEDBACK_ORIG   = 1u << 4u;

vec3 linear_to_srgb(vec3 c) {
    c = max(c, vec3(0.0));
    bvec3 cutoff = lessThanEqual(c, vec3(0.0031308));
    vec3 lo = c * 12.92;
    vec3 hi = 1.055 * pow(c, vec3(1.0 / 2.4)) - vec3(0.055);
    return mix(hi, lo, cutoff);
}

/* Gentle shoulder roll-off that stays 1:1 linear over [0..0.85] to preserve Thrill Kill's
 * dark Sewer/Cage contrast and painted costume palette while compressing HDR flashes. */
vec3 remaster_tonemap(vec3 hdr) {
    vec3 x = max(hdr * pc.exposure, vec3(0.0));
    const float knee = 0.85;
    vec3 excess = max(x - vec3(knee), vec3(0.0));
    vec3 compressed = vec3(knee) + (1.0 - knee) * (excess / (excess + vec3(1.0 - knee)));
    return mix(x, compressed, greaterThan(x, vec3(knee)));
}

/* Jorge Jimenez Interleaved Gradient Noise (subtle +/-0.5 LSB display dither). */
float interleaved_gradient_noise(vec2 pixel_pos, uint frame_idx) {
    vec2 p = pixel_pos + vec2(float(frame_idx & 63u) * 5.588238);
    return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

vec3 sample_original_43(vec2 uv) {
    vec2 rel = (uv - pc.orig_rect.xy) / max(pc.orig_rect.zw, vec2(1e-5));
    if (rel.x < 0.0 || rel.x > 1.0 || rel.y < 0.0 || rel.y > 1.0) {
        return vec3(0.0);
    }
    return texture(u_original_vram, rel).rgb;
}

void main() {
    vec2 px = floor(gl_FragCoord.xy);
    bool show_original = (pc.presentation_mode == 0u) ||
                         ((pc.flags & COMP_FLAG_FEEDBACK_ORIG) != 0u);

    bool is_split_divider = false;
    if (pc.split_wipe_x >= 0.0) {
        float wipe_px = floor(pc.split_wipe_x * pc.output_size.x);
        if (abs(px.x - wipe_px) < 0.75) {
            is_split_divider = true;
        } else if (v_uv.x < pc.split_wipe_x) {
            show_original = true;
        } else {
            show_original = false;
        }
    }

    if (is_split_divider) {
        o_color = vec4(1.0, 1.0, 1.0, 1.0);
        o_hud_mask = 1.0;
        return;
    }

    if (show_original) {
        /* Original presentation: exact guest 4:3 picture, no extra dither or AA. */
        vec3 orig_rgb = sample_original_43(v_uv);
        o_color = vec4(orig_rgb, 1.0);
        o_hud_mask = 1.0;
        return;
    }

    /* 1. Linear HDR world (already contains BACKGROUND -> OPAQUE -> CUTOUTS ->
     *    OT_PROTECTED_GROUPS -> TRANSPARENT_WORLD). */
    vec4 world_hdr = texture(u_world_hdr, v_uv);
    vec3 display_rgb = ((pc.flags & COMP_FLAG_HDR_OUTPUT) != 0u)
                       ? max(world_hdr.rgb * pc.exposure, vec3(0.0))
                       : linear_to_srgb(remaster_tonemap(world_hdr.rgb));

    /* 2. Optional legacy OT-protected / feedback layer composited in display space. */
    if ((pc.flags & COMP_FLAG_LEGACY_OT) != 0u) {
        vec4 leg = texture(u_legacy_ot_layer, v_uv);
        display_rgb = mix(display_rgb, leg.rgb, clamp(leg.a, 0.0, 1.0));
    }

    /* 3. Subtle final display dither on world gradients (before crisp HUD overlay). */
    if ((pc.flags & COMP_FLAG_DITHER) != 0u && ((pc.flags & COMP_FLAG_HDR_OUTPUT) == 0u)) {
        float levels = (pc.dither_bits >= 10u) ? 1023.0 : 255.0;
        float ign = interleaved_gradient_noise(px, pc.frame_index) - 0.5;
        display_rgb = clamp(display_rgb + vec3(ign / levels), 0.0, 1.0);
    }

    /* 4. Output-resolution HUD/UI (strictly depth-exempt, never sampled twice). */
    vec4 hud = texture(u_hud_layer, v_uv);
    float hud_a = clamp(hud.a, 0.0, 1.0);
    display_rgb = mix(display_rgb, hud.rgb, hud_a);

    /* 5. Full-frame FADES stage (exempt from depth, applied over world and HUD). */
    float fade_a = clamp(pc.fade_color.a, 0.0, 1.0);
    if (fade_a > 0.0) {
        if ((pc.flags & COMP_FLAG_FADE_ADDITIVE) != 0u) {
            display_rgb = clamp(display_rgb + pc.fade_color.rgb * fade_a, 0.0, 1.0);
        } else {
            display_rgb = mix(display_rgb, pc.fade_color.rgb, fade_a);
        }
    }

    o_color = vec4(display_rgb, 1.0);
    o_hud_mask = (hud_a > 0.01) ? 1.0 : 0.0;
}

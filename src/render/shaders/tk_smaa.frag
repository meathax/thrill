#version 460
/*
 * tk_smaa.frag — Thrill Kill Remaster (M3) HUD-Exempt Edge-Aware Post-Process AA (SMAA)
 *
 * Smooths jagged world silhouettes, drain bars, and high-contrast edges without
 * temporal ghosting, while STRICTLY EXEMPTING HUD text, fighter names, and meters
 * via the compositor's u_hud_mask attachment.
 */

layout(location = 0) in vec2 v_uv;

layout(set = 0, binding = 0) uniform sampler2D u_color;        /* Composited display image */
layout(set = 0, binding = 1) uniform sampler2D u_hud_mask;     /* 1.0 = HUD/Original exempt */
layout(set = 0, binding = 2) uniform sampler2D u_depth_linear; /* Linear view depth (world) */

layout(push_constant) uniform SmaaPush {
    vec2  inv_resolution;     /* 1.0 / output_width, 1.0 / output_height */
    float edge_threshold;     /* default 0.08 (luma/chroma edge detection threshold) */
    float depth_threshold;    /* relative depth discontinuity threshold (default 0.08) */
    uint  max_search_steps;   /* directional edge search radius (default 8, max 16) */
    uint  enable_smaa;        /* 0 = exact passthrough, 1 = active */
} pc;

layout(location = 0) out vec4 o_color;

float perceptual_luma(vec3 rgb) {
    return dot(rgb, vec3(0.2126, 0.7152, 0.0722));
}

float max_chroma_delta(vec3 a, vec3 b) {
    vec3 d = abs(a - b);
    return max(max(d.r, d.g), d.b);
}

bool is_hud_protected(vec2 uv, vec2 px) {
    /* Protect center pixel AND immediate 4-neighbourhood so world AA never bleeds
     * into or out of crisp HUD text / health-bar pixels. */
    float m0 = texture(u_hud_mask, uv).r;
    if (m0 > 0.01) return true;
    float m_l = texture(u_hud_mask, uv + vec2(-px.x, 0.0)).r;
    float m_r = texture(u_hud_mask, uv + vec2( px.x, 0.0)).r;
    float m_u = texture(u_hud_mask, uv + vec2(0.0, -px.y)).r;
    float m_d = texture(u_hud_mask, uv + vec2(0.0,  px.y)).r;
    return max(max(m_l, m_r), max(m_u, m_d)) > 0.01;
}

float search_span(vec2 origin, vec2 step_uv, vec2 perp_uv, float thresh, int max_steps) {
    float dist = 0.0;
    for (int i = 1; i <= 16; ++i) {
        if (i > max_steps) break;
        vec2 p = origin + step_uv * float(i);
        if (texture(u_hud_mask, p).r > 0.01) break;
        vec3 ca = texture(u_color, p).rgb;
        vec3 cb = texture(u_color, p + perp_uv).rgb;
        if (max_chroma_delta(ca, cb) < thresh * 0.5) break;
        dist = float(i);
    }
    return dist;
}

void main() {
    vec4 center = texture(u_color, v_uv);
    if (pc.enable_smaa == 0u) {
        o_color = center;
        return;
    }

    vec2 px = pc.inv_resolution;
    if (is_hud_protected(v_uv, px)) {
        /* Exact bit-preserving bypass for HUD text, meters, and Original mode. */
        o_color = center;
        return;
    }

    vec3 c_c = center.rgb;
    vec3 c_l = texture(u_color, v_uv + vec2(-px.x, 0.0)).rgb;
    vec3 c_r = texture(u_color, v_uv + vec2( px.x, 0.0)).rgb;
    vec3 c_u = texture(u_color, v_uv + vec2(0.0, -px.y)).rgb;
    vec3 c_d = texture(u_color, v_uv + vec2(0.0,  px.y)).rgb;

    float d_l = max_chroma_delta(c_c, c_l);
    float d_r = max_chroma_delta(c_c, c_r);
    float d_u = max_chroma_delta(c_c, c_u);
    float d_d = max_chroma_delta(c_c, c_d);

    /* Enhance edge detection on geometric silhouettes via linear view depth discontinuities. */
    float z_c = max(texture(u_depth_linear, v_uv).r, 1e-4);
    float z_l = max(texture(u_depth_linear, v_uv + vec2(-px.x, 0.0)).r, 1e-4);
    float z_r = max(texture(u_depth_linear, v_uv + vec2( px.x, 0.0)).r, 1e-4);
    float z_u = max(texture(u_depth_linear, v_uv + vec2(0.0, -px.y)).r, 1e-4);
    float z_d = max(texture(u_depth_linear, v_uv + vec2(0.0,  px.y)).r, 1e-4);

    float dz_h = max(abs(z_c - z_l), abs(z_c - z_r)) / z_c;
    float dz_v = max(abs(z_c - z_u), abs(z_c - z_d)) / z_c;

    float thresh = max(pc.edge_threshold, 0.01);
    float max_h = max(d_l, d_r);
    float max_v = max(d_u, d_d);
    bool edge_h = (max_v >= thresh) || (dz_v >= pc.depth_threshold);
    bool edge_v = (max_h >= thresh) || (dz_h >= pc.depth_threshold);

    if (!edge_h && !edge_v) {
        o_color = center;
        return;
    }

    int steps = int(clamp(pc.max_search_steps, 1u, 16u));
    vec3 result = c_c;
    float weight_acc = 0.0;
    vec3 blend_acc = vec3(0.0);

    if (edge_h) {
        vec2 perp = (d_u >= d_d) ? vec2(0.0, -px.y) : vec2(0.0, px.y);
        vec3 opp  = (d_u >= d_d) ? c_u : c_d;
        float span_neg = search_span(v_uv, vec2(-px.x, 0.0), perp, thresh, steps);
        float span_pos = search_span(v_uv, vec2( px.x, 0.0), perp, thresh, steps);
        float total = span_neg + span_pos + 1.0;
        float dist_near = min(span_neg, span_pos);
        float coverage = clamp(0.5 - dist_near / max(total, 1.0), 0.0, 0.5);
        /* Local contrast attenuation preserves crisp texture interior detail. */
        float contrast_w = clamp((max_v - thresh * 0.5) / max(thresh, 0.05), 0.0, 1.0);
        float w = coverage * contrast_w;
        blend_acc += mix(c_c, opp, w);
        weight_acc += 1.0;
    }

    if (edge_v) {
        vec2 perp = (d_l >= d_r) ? vec2(-px.x, 0.0) : vec2(px.x, 0.0);
        vec3 opp  = (d_l >= d_r) ? c_l : c_r;
        float span_neg = search_span(v_uv, vec2(0.0, -px.y), perp, thresh, steps);
        float span_pos = search_span(v_uv, vec2(0.0,  px.y), perp, thresh, steps);
        float total = span_neg + span_pos + 1.0;
        float dist_near = min(span_neg, span_pos);
        float coverage = clamp(0.5 - dist_near / max(total, 1.0), 0.0, 0.5);
        float contrast_w = clamp((max_h - thresh * 0.5) / max(thresh, 0.05), 0.0, 1.0);
        float w = coverage * contrast_w;
        blend_acc += mix(c_c, opp, w);
        weight_acc += 1.0;
    }

    if (weight_acc > 0.0) {
        result = blend_acc / weight_acc;
    }

    /* Subtle luma-safe clamp against overshoot. */
    float luma_min = min(perceptual_luma(c_c),
                         min(min(perceptual_luma(c_l), perceptual_luma(c_r)),
                             min(perceptual_luma(c_u), perceptual_luma(c_d))));
    float luma_max = max(perceptual_luma(c_c),
                         max(max(perceptual_luma(c_l), perceptual_luma(c_r)),
                             max(perceptual_luma(c_u), perceptual_luma(c_d))));
    float luma_res = perceptual_luma(result);
    if (luma_res < luma_min || luma_res > luma_max) {
        result = mix(c_c, result, 0.5);
    }

    o_color = vec4(result, center.a);
}

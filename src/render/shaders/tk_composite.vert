#version 460
/*
 * tk_composite.vert — Thrill Kill Remaster (M2/M3) Fullscreen Display-Space Compositor VS
 *
 * Emits a single oversized fullscreen triangle from gl_VertexIndex (0..2),
 * requiring zero vertex buffers and covering exact drawable dimensions
 * including odd window sizes (e.g. 1919x1079).
 */

layout(location = 0) out vec2 v_uv;

void main() {
    vec2 pos = vec2((gl_VertexIndex == 1) ? 3.0 : -1.0,
                    (gl_VertexIndex == 2) ? 3.0 : -1.0);
    v_uv = pos * 0.5 + 0.5;
    gl_Position = vec4(pos, 0.0, 1.0);
}

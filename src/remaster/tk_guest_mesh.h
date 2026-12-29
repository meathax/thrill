/*
 * tk_guest_mesh.h — reads the game's models out of guest RAM, for the layers
 * that redraw them (Ultra Gore, path traced lighting). Reads only; the
 * emulation thread owns every call. World frame as in tk_gore_frame.h.
 */
#ifndef TK_GUEST_MESH_H
#define TK_GUEST_MESH_H

#include "tk_gore_frame.h"
#include "tk_gore_guest.h"
#include "psx_memory.h"

namespace tkguest {
using tkgore::V3; using tkgore::Pose; using tkgore::kUnitsPerMetre;

inline uint32_t rd32(uint32_t a) { return psx_host_read_word(a); }
inline int32_t rs32(uint32_t a) { return (int32_t)psx_host_read_word(a); }
inline int16_t rs16(uint32_t a) { return (int16_t)psx_host_read_half(a); }
inline bool ram(uint32_t a, uint32_t n) { return a >= 0x80010000u && a < 0x80200000u && n <= 0x80200000u - a && !(a & 3); }
inline uint32_t fighter(int p) { return TKG_FIGHTER_BASE + (uint32_t)p * TKG_FIGHTER_STRIDE; }
inline bool drawn(uint32_t fighter_at) { return (rs16(fighter_at + TKG_F_HIDDEN) & 0xFF) == 0; }
inline V3 world(float x, float y, float z) { return {x / kUnitsPerMetre, -y / kUnitsPerMetre, -z / kUnitsPerMetre}; }

struct Mat { double m[9]; double t[3]; };   /* guest units, column vectors */
inline bool read_matrix(uint32_t a, Mat &o) {
    if (!ram(a, 32)) return false;
    for (int i = 0; i < 9; ++i) o.m[i] = rs16(a + (uint32_t)i * 2) / 4096.0;
    for (int i = 0; i < 3; ++i) o.t[i] = rs32(a + 20u + (uint32_t)i * 4);
    return true;
}
inline Mat mul(const Mat &a, const Mat &b) {
    Mat o;
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) o.m[r * 3 + c] = a.m[r * 3] * b.m[c] + a.m[r * 3 + 1] * b.m[3 + c] + a.m[r * 3 + 2] * b.m[6 + c];
        o.t[r] = a.m[r * 3] * b.t[0] + a.m[r * 3 + 1] * b.t[1] + a.m[r * 3 + 2] * b.t[2] + a.t[r];
    }
    return o;
}
/* Walks GsCOORDINATE2 parents exactly like FUN_80079200, without its cache. */
inline bool coord_world(uint32_t coord, Mat &o) {
    if (!ram(coord, 0x50) || !read_matrix(coord + 4, o)) return false;
    for (int depth = 0; depth < 24; ++depth) {
        coord = rd32(coord + TKG_COORD_SUPER);
        if (!coord) return true;
        Mat up;
        if (!ram(coord, 0x50) || !read_matrix(coord + 4, up)) return false;
        o = mul(up, o);
    }
    return false;
}
inline Pose to_pose(const Mat &a) {
    static const double f[3] = {1, -1, -1};
    Pose p;
    for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) p.r[r * 3 + c] = (float)(f[r] * a.m[r * 3 + c] * f[c]);
    p.t = world((float)a.t[0], (float)a.t[1], (float)a.t[2]);
    return p;
}
inline V3 apply(const Pose &q, V3 l) {
    return {q.r[0] * l.x + q.r[1] * l.y + q.r[2] * l.z + q.t.x, q.r[3] * l.x + q.r[4] * l.y + q.r[5] * l.z + q.t.y, q.r[6] * l.x + q.r[7] * l.y + q.r[8] * l.z + q.t.z};
}

/* Reads one model part's triangles in part-local metres, game winding kept. */
struct LTri {
    V3 v[3];
    uint16_t tpage = 0, clut = 0;
    uint8_t uv[3][2] = {}, rgb[3][3] = {}, textured = 0, semi = 0, type = 0;
    uint32_t rec = 0;             /* where the triangle's packets are */
};
/* Texture place and colours of one record: t.rec and t.type are set. */
inline void read_look(LTri &t) {
    /* Two copies of the draw packet, one per display buffer, come first. */
    const uint32_t pk = t.rec + 4u, col = rd32(pk + 4);
    t.textured = (col >> 26) & 1; t.semi = (col >> 25) & 1;
    const bool shaded = (col >> 28) & 1;
    for (uint32_t k = 0; k < 3; ++k) {
        const uint32_t step = 4u + (t.textured ? 4u : 0u) + (shaded ? 4u : 0u), at = pk + 4u + (shaded ? k * step : 4u + k * step);
        const uint32_t rgb = shaded ? rd32(at) : col;
        for (int c = 0; c < 3; ++c) t.rgb[k][c] = (uint8_t)(rgb >> (8 * c));
        if (!t.textured) continue;
        const uint32_t uv = rd32(at + (shaded ? 8u : 4u));
        t.uv[k][0] = (uint8_t)uv; t.uv[k][1] = (uint8_t)(uv >> 8);
        if (k == 0) t.clut = (uint16_t)(uv >> 16); else if (k == 1) t.tpage = (uint16_t)(uv >> 16);
    }
}
inline bool read_part(uint32_t part, std::vector<LTri> &out) {
    const int blocks = rs16(part);
    const uint32_t list = rd32(part + 4), verts = rd32(part + 0xC), count = rd32(part + 0x10);
    if (blocks <= 0 || blocks > 4 || !ram(list, (uint32_t)blocks * 4) || !count || count > 1024 || !ram(verts, count * 8)) return false;
    const auto vertex = [&](uint32_t p, V3 &v) {
        if (p >= 0x1F800000u && p < 0x1F800400u) p = verts + (p - 0x1F800000u);
        if (!ram(p, 8)) return false;
        v = world(rs16(p), rs16(p + 2), rs16(p + 4));
        return true;
    };
    for (int b = 0; b < blocks; ++b) {
        const uint32_t base = rd32(list + (uint32_t)b * 4);
        if (!ram(base, 4)) return false;
        const uint32_t head = rd32(base), n = head & 0xFFFFu, type = (head >> 16) & 15u;
        const uint32_t stride = type == 6 ? 0x44u : type == 0 ? 0x4Cu : type == 2 ? 0x5Cu : 0u;
        if (!stride || n > 2048 || !ram(base, n * stride)) return false;
        const uint32_t vofs = stride - 8u;    /* three pointers end each record */
        for (uint32_t i = 0; i < n; ++i) {
            const uint32_t rec = base + i * stride;
            LTri t{};
            t.rec = rec; t.type = (uint8_t)type;
            bool ok = true;
            for (int k = 0; k < 3 && ok; ++k) ok = vertex(rd32(rec + vofs + (uint32_t)k * 4), t.v[k]);
            if (!ok) return false;
            read_look(t);
            out.push_back(t);
        }
    }
    return true;
}

} // namespace tkguest
#endif /* TK_GUEST_MESH_H */

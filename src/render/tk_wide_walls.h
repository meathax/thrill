/*
 * tk_wide_walls.h — which walls the game leaves out, in wide pictures.
 *
 * Some parts of a set are marker walls: while one is drawn, 0x80078FFC asks on
 * which side of its first triangle the camera stands and notes the answer in
 * 0x800CFD40[part]. Next frame 0x8002D5B4 hides whole groups of walls by it.
 * The PS1 asks with screen corners cut off at 1024, so on a very wide picture
 * the answer is now and then wrong and a wall in plain sight is missing. Asked
 * again here in space, where nothing is cut off, before the answers are used.
 * Only the drawing code reads them. An online match keeps the console's answers.
 */
#ifndef TK_WIDE_WALLS_H
#define TK_WIDE_WALLS_H
#include "../remaster/tk_guest_mesh.h"
#include "mod_plugins.h"

namespace tkwide {
constexpr uint32_t kBehind = 0x800CFD40u;

/* 1 the camera stands behind the marker's first triangle, 0 before it, -1 no marker. */
inline int behind(const tkguest::Mat &view, uint32_t skel, uint32_t part_at, uint32_t part) {
    using namespace tkguest;
    const uint32_t list = rd32(part_at + 4), verts = rd32(part_at + 0xC), count = rd32(part_at + 0x10);
    if (rs16(part_at) <= 0 || !ram(list, 4) || !count || count > 1024 || !ram(verts, count * 8)) return -1;
    const uint32_t rec = rd32(list);
    if (!ram(rec, 0x60) || (rd32(rec) >> 16 & 7u) != 2u) return -1;
    Mat m;
    if (!coord_world(rd32(skel + part * 16 + 4), m)) return -1;
    m = mul(view, m);
    double v[3][3];
    for (uint32_t k = 0; k < 3; ++k) {
        uint32_t p = rd32(rec + 0x54u + k * 4);
        if (p >= 0x1F800000u && p < 0x1F800400u) p = verts + (p - 0x1F800000u);
        if (!ram(p, 8)) return -1;
        const double l[3] = {(double)rs16(p), (double)rs16(p + 2), (double)rs16(p + 4)};
        for (int r = 0; r < 3; ++r) v[k][r] = m.m[r * 3] * l[0] + m.m[r * 3 + 1] * l[1] + m.m[r * 3 + 2] * l[2] + m.t[r];
    }
    const double side = v[0][0] * (v[1][1] * v[2][2] - v[1][2] * v[2][1]) - v[0][1] * (v[1][0] * v[2][2] - v[1][2] * v[2][0]) + v[0][2] * (v[1][0] * v[2][1] - v[1][1] * v[2][0]);
    return side > 0 ? 0 : 1;
}

/* At the flip: camera and hidden parts are still those of the picture the answers came from. */
inline int correct() {
    using namespace tkguest;
    const uint32_t skel = rd32(TKG_MODELS), parts = rd32(TKG_MODELS + 0x10), off = rd32(TKG_MODELS + 0x2B8);
    const int count = rs32(TKG_MODELS + 4);
    Mat view;
    if (count <= 0 || count > 50 || !ram(skel, (uint32_t)count * 16) || !ram(parts, (uint32_t)count * 0x44) || !read_matrix(TKG_CAMERA_VIEW, view)) return 0;
    int changed = 0;
    for (uint32_t p = 0; p < (uint32_t)count; ++p) {
        if ((p < 32 && (off >> p & 1u)) || psx_mod_read_byte(TKG_SET_HIDDEN + p)) continue;      /* not drawn: the console did not ask either */
        const int is = behind(view, skel, parts + p * 0x44, p);
        if (is >= 0 && psx_mod_read_byte(kBehind + p) != is) { psx_mod_write_byte(kBehind + p, (uint8_t)is); ++changed; }
    }
    return changed;
}
} // namespace tkwide
#endif

/*
 * tk_gore_raster.h — GL-free half of the Ultra Gore renderer: projection,
 * coating layout and the instance streams. Shared by tk_gore_render.cpp and
 * tests/test_gore_render.cpp, so buffer layouts are checked without a GPU.
 */
#ifndef TK_GORE_RASTER_H
#define TK_GORE_RASTER_H

#include "tk_gore_frame.h"

#include <algorithm>
#include <cstddef>
#include <vector>

namespace tkgore {

/* Every part owns six box faces; 14 x 13 cells hold 30 parts. */
constexpr int kCoatCols = 14, kCoatRows = 13;
struct CoatCell { float x0, y0, x1, y1; };                       /* pixels, inner rect  */
CoatCell coat_cell(int part, int face, float atlas);
/* face: 0 +x 1 -x 2 +y 3 -y 4 +z 5 -z. Returns pixels in the atlas. */
void coat_map(const PartShape &q, int part, int face, V3 local, float atlas, float out[2]);

/* One persistent mark, stamped once into an atlas. Matches the vertex layout. */
struct Stamp {
    float cx, cy;                      /* centre, atlas px                    */
    float ux, uy, vx, vy;              /* unit disc -> px, along and across   */
    float mm, seed, kind, stretch;     /* mean thickness in millimetres       */
    float clip[4];                     /* chart or cell rect, px              */
};
static_assert(sizeof(Stamp) == 14 * sizeof(float), "stamp stride");

/* A bead (axis 0) or a capsule between two linked nodes. Negative k lets
 * a continuous jet retain its physical width in the fluid shader. */
struct Splat { float p[3], r, axis[3], k; };
static_assert(sizeof(Splat) == 8 * sizeof(float), "splat stride");
/* GPU particle, std430 compatible, drawn through the same vertex layout. */
struct FineParticle { float p[3], r, v[3], life; };
static_assert(sizeof(FineParticle) == 32, "std430 particle stride");

/* Write the whole batch, including the tail that wraps to the front. */
template<class Write>
void append_particles(uint32_t &head, uint32_t &high, uint32_t capacity, size_t count, Write write) {
    if (!capacity) return;
    for (size_t from = 0; from < count;) {
        const uint32_t n = (uint32_t)std::min<size_t>(capacity - head, count - from);
        write(head, from, n);
        high = std::max(high, head + n);
        head = (head + n) % capacity;
        from += n;
    }
}

struct MistSprite { float p[3], radius, density, seed; };   /* negative seed: steam */
static_assert(sizeof(MistSprite) == 24, "mist stride");

/* Half seconds in the green of a body's layer, 1..255. The count starts again every 64 seconds, then everything there is taken back
 * by as much, so a mark reads the same whether it was stamped as it fell or all at once after a rewind. */
constexpr int32_t kMomentTicks = 15, kMomentSpan = 128;
inline int32_t moment_block(int32_t tick) { return std::max(0, tick) / (kMomentTicks * kMomentSpan); }
inline float moment(int32_t tick, int32_t block) { return std::max(1.f, std::min(255.f, (float)tick / (float)kMomentTicks - (float)((block - 1) * kMomentSpan))); }

/* False when the mark does not belong to this arena or face. */
bool arena_stamp(const ArenaMesh &a, const Paint &p, Stamp &out);
/* The same mark on another chart that goes on where its own ends, nearly in one plane; false if it does not get there. */
bool arena_spill(const ArenaMesh &a, const Paint &p, int chart, Stamp &out);
int  coat_stamps(const SkinMesh &m, const Paint &p, float atlas, Stamp out[6]);

/* alpha 0..1 between the previous and the current tick. */
struct LiquidVertex { V3 p, n; };
static_assert(sizeof(LiquidVertex) == 6 * sizeof(float), "liquid surface stride");
void build_liquid(const Frame &f, float alpha, std::vector<LiquidVertex> &out);
void build_splats(const Frame &f, float alpha, std::vector<Splat> &out);
void build_mist(const Frame &f, float alpha, std::vector<MistSprite> &out);

/* Blend only the view. On a cut use b's view. Liquid stays in b in either case. */
bool between(const FrameView &a, const FrameView &b, float t, FrameView &out);
/* World -> clip exactly like the game: sx = 256 + h X/Z, sy = 120 + h Y/Z.
 * width is the displayed span in guest pixels (512 for 4:3). Column major. */
void clip_matrix(const Frame &f, float width, float far_m, float out[16]);
bool project(const Frame &f, float width, V3 p, float ndc[2], float *z);

} // namespace tkgore
#endif /* TK_GORE_RASTER_H */

/*
 * tk_light_scene.h — GL-free half of the path traced lighting: world-space
 * triangles, shading normals, the ray tracing tree and the light rigs. Shared
 * by tk_light_render.cpp and tests/test_light_scene.cpp.
 */
#ifndef TK_LIGHT_SCENE_H
#define TK_LIGHT_SCENE_H

#include "tk_light_live.h"

#include <cstddef>
#include <vector>

namespace tklight {

/* --- posed triangles ------------------------------------------------------ */
/* Corners of every visible triangle of an actor, in world metres. Hidden parts
 * collapse to one point, so a corner keeps its index from frame to frame. */
void pose_actor(const Actor &a, std::vector<V3> &out);
/* `out` = camera and poses at t between a and b. False (out = b) on a cut. */
bool between(const LightFrame &a, const LightFrame &b, float t, LightFrame &out);
/* World -> clip exactly like the game; see tkgore::clip_matrix. */
void clip_matrix(const LightFrame &f, float width, float far_m, float out[16]);
/* eye, and M so that world = eye + M * (ndc.x * z, ndc.y * z, z). */
void camera_rays(const LightFrame &f, float width, float eye[3], float m[9]);

/* One normal per corner: faces that meet at the same spot blend unless the
 * edge between them is sharper than the crease. */
void smooth_normals(const std::vector<V3> &corners, float crease_cos, std::vector<V3> &out);

/* --- ray tracing tree (std430 layouts) ------------------------------------ */
/* Child >= 0: inner node. Child < 0: leaf, ~child = first * 8 + count. */
struct Node { float lo0[3]; int32_t c0; float hi0[3]; int32_t c1; float lo1[3]; float pad0; float hi1[3]; float pad1; };
static_assert(sizeof(Node) == 64 && offsetof(Node, c0) == 12 && offsetof(Node, c1) == 28, "std430 node");
/* Matches RayTri in k_trace. Keep the two packed words out of floating point. */
struct RayTri { V3 origin; uint32_t info; V3 edge; uint32_t rgb; V3 other; float pad; };
static_assert(sizeof(RayTri) == 48 && offsetof(RayTri, info) == 12 && offsetof(RayTri, rgb) == 28, "std430 triangle");
inline RayTri ray_triangle(const V3 *c, uint32_t info, uint32_t rgb) {
    return {c[0], info, c[1] - c[0], rgb, c[2] - c[0], 0};
}
struct Tree { std::vector<Node> nodes; std::vector<uint32_t> order; };
void build_tree(const std::vector<V3> &corners, Tree &out);
/* Same triangles, moved: new boxes on the old shape. */
void refit_tree(const std::vector<V3> &corners, Tree &t);
/* Many trees under one roof. Each is sorted already, its `order` counts from `base`: what hangs together, a limb or
 * a buckle, keeps its shape, so a picture only moves the boxes and sorts the trees. */
struct Limb { uint32_t base; const Tree *tree; };
void join_trees(const std::vector<V3> &corners, const std::vector<Limb> &limbs, Tree &out);
/* Reference traversal for the tests. */
bool trace(const Tree &t, const std::vector<V3> &corners, V3 o, V3 d, float &dist, uint32_t &tri);

/* --- lights ---------------------------------------------------------------- */
enum class Flicker : uint8_t { Steady, Flame, Tube, Pulse, Dying };
struct Light {
    V3 pos; float radius;                 /* metres; a bigger lamp is a softer shadow */
    float rgb[3]; float power;            /* irradiance / pi at one metre             */
    V3 dir; float outer, inner;           /* cosines; outer <= -1 shines all around   */
    float range;                          /* fades to nothing here                    */
    float haze;                           /* how much of it the air shows             */
    Flicker flicker;
};
constexpr int kMaxLights = 24;
struct Rig {
    int stage;
    const Light *lights; int count;
    float ambient[3];                     /* what an escaping ray sees                */
    float fog[3]; float density, fog_height;
    float emission;                       /* brightness of glowing texels             */
    float exposure;                       /* multiplier after adaptation              */
    float adapt;                          /* 0 fixed .. 1 fully adapted               */
    float baked;                          /* how much of the painted light stays      */
    float reflect;                        /* what the set reflects on average         */
    float gain[3]; float saturation, contrast;
    float wet;                            /* damp floor: 0 dry .. 1 puddles           */
    float rim[3];                         /* light from behind that lifts the fighters */
    float fire[3] = {.8f, 1.5f, 0};       /* its flames: metres across and up, how far apart two of them stand */
};
const Rig &rig_for(int stage);
/* 0..~1.3 multiplier for one lamp at a time; `calm` holds it near 1. */
float flicker(const Light &l, int index, double seconds, bool calm);

} // namespace tklight
#endif /* TK_LIGHT_SCENE_H */

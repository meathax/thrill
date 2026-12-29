/*
 * tk_light_edges.h — where a set simply stops.
 *
 * A stage of 1998 is a few walls and a floor in the void: where a wall ends, or
 * its neighbour is left out for the camera, stone stops at a ruler's edge
 * before black. find_edges() looks those lines up in the mesh and tells how far
 * every place is from the nearest one; the light goes out towards them.
 */
#ifndef TK_LIGHT_EDGES_H
#define TK_LIGHT_EDGES_H
#include "tk_light_scene.h"
#include <cstdint>
#include <vector>

namespace tklight {
struct EdgeField {
    int n[3] = {0, 0, 0};
    float cell = .25f;                 /* metres between two samples              */
    V3 lo{};                           /* the first sample                        */
    std::vector<uint8_t> away;         /* kReach metres = 255, x runs fastest     */
    float ms = 0;                      /* what the search took */
    int lines = 0;                     /* pieces of edge found                    */
    static constexpr float kReach = 3.f;
};
/* p: three corners a triangle; shown: per triangle, 0 what is hidden or no surface. */
/* niches: a fire in each. While the wall stands on both sides of one, the set does not end there. */
EdgeField find_edges(const std::vector<V3> &p, const std::vector<uint8_t> &shown, const std::vector<V3> &niches);
} // namespace tklight
#endif

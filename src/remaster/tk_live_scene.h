#pragma once

#include "../title/psx_title_lighting.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace tk_live {

/* Stackless BVH in RGBA32F texels. Each box stores the index just beyond
 * its subtree and a leaf count. Leaf triangles are origin, edge 1, edge 2.
 * Keep the fighters first so a shadow ray can skip the room entirely. */
class Scene {
    static constexpr int capacity = 4096;
    using Point = std::array<float, 3>;
    struct Triangle {
        Point v[3];
        bool fighter;
    };
    struct Page {
        std::array<Triangle, capacity> tris;
        int size = 0;
        bool consumed = false;
    } pages[2];
    // Even a tree of single-triangle leaves needs fewer than 7 texels per triangle.
    static_assert(TK_LIGHT_ROW * TK_LIGHT_ROWS >= 7 * capacity);
    std::array<float, TK_LIGHT_ROW * TK_LIGHT_ROWS * 4> data;
    int cursor = 0;
    void put(const Point &p, int w = 0) {
        for (int i = 0; i < 3; ++i) data[cursor * 4 + i] = p[i];
        data[cursor++ * 4 + 3] = static_cast<float>(w);
    }
    void build(Triangle *begin, Triangle *end) {
        const int n = static_cast<int>(end - begin);
        if (!n) return;
        Point lo = begin->v[0], hi = lo;
        for (auto t = begin; t != end; ++t)
            for (const auto &v : t->v)
                for (int i = 0; i < 3; ++i) {
                    lo[i] = std::min(lo[i], v[i]);
                    hi[i] = std::max(hi[i], v[i]);
                }
        const int box = cursor;
        put(lo);
        put(hi, n <= 4 ? n : 0);
        if (n <= 4) {
            for (auto t = begin; t != end; ++t) {
                put(t->v[0]);
                for (int j = 1; j <= 2; ++j) {
                    Point edge;
                    for (int i = 0; i < 3; ++i) edge[i] = t->v[j][i] - t->v[0][i];
                    put(edge);
                }
            }
        } else {
            int axis = 0;
            for (int i = 1; i < 3; ++i)
                if (hi[i] - lo[i] > hi[axis] - lo[axis]) axis = i;
            auto mid = begin + n / 2;
            auto center = [axis](const Triangle &t) {
                return t.v[0][axis] + t.v[1][axis] + t.v[2][axis];
            };
            std::nth_element(begin, mid, end, [&](const Triangle &a, const Triangle &b) {
                return center(a) < center(b);
            });
            build(begin, mid);
            build(mid, end);
        }
        data[box * 4 + 3] = static_cast<float>(cursor);
    }

public:
    void clear(int page) {
        if (page == 0 || page == 1) {
            pages[page].size = 0;
            pages[page].consumed = false;
        }
    }
    void add(int page, bool fighter, const float *x, const float *y, const float *sz) {
        if (page != 0 && page != 1) return;
        Page &p = pages[page];
        if (p.consumed) { p.size = 0; p.consumed = false; }
        if (p.size >= capacity) return;
        auto &t = p.tris[p.size];
        t.fighter = fighter;
        for (int i = 0; i < 3; ++i) {
            if (!(std::abs(x[i]) < 4096 && std::abs(y[i]) < 4096 &&
                  sz[i] > 0 && sz[i] < 65536)) return;
            t.v[i] = {x[i], y[i], sz[i]};
        }
        ++p.size;
    }
    TkLightScene present(int page, float focal) {
        if ((page != 0 && page != 1) || !(focal > 0)) return {};
        Page &p = pages[page];
        if (!p.size) return {};
        if (p.consumed) return {nullptr, TK_LIGHT_REPEAT, 0, 0};
        p.consumed = true;
        Triangle *first = p.tris.data(), *end = first + p.size;
        auto room = std::partition(first, end, [](const Triangle &t) { return t.fighter; });
        if (room == first) return {};  // Menus and non-combat scenes.
        for (auto t = first; t != end; ++t)
            for (auto &v : t->v) {
                const float scale = v[2] / focal;
                v = {(v[0] - 256.f) * (320.f / 512.f) * scale,
                     (120.f + page * 256.f - v[1]) * scale, -v[2]};
            }
        cursor = 0;
        build(first, room);
        const int split = cursor;
        build(room, end);
        return {data.data(), (cursor + TK_LIGHT_ROW - 1) / TK_LIGHT_ROW, split, cursor};
    }
};

}  // namespace tk_live

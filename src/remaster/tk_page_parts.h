/* What the files that draw whole pages have in common: tk_front_pages.cpp, tk_words_pages.cpp,
 * tk_online_pages.cpp. Not for anybody else. */
#ifndef TK_PAGE_PARTS_H
#define TK_PAGE_PARTS_H
#include <algorithm>
#include <cmath>

#include "tk_front_pages.h"

namespace tkpages {
using namespace tkkit;
constexpr float kSignY = 236, kHintY = 2010, kMid = 1130;

inline float since(const Kit &k, double at) { return (float)std::clamp(k.now() - at, 0.0, 1e6); }
inline float gleam(const Kit &k) { const float t = (float)std::fmod(k.now(), 9.0) / 1.2f; return t < 1 ? t : -1; }
inline float press(const Kit &k, const Motion &m) { const float t = since(k, m.pressed_at); return t < .35f ? 1 - t / .35f : 0; }
inline float push(const Kit &k, const Motion &m) { const float t = since(k, m.pushed_at); return t < .22f ? m.push * (1 - t / .22f) : 0; }
inline void start(const Kit &k, Motion &m, int sel) {
    if (m.fresh) { m.fresh = false; m.born = k.now(); m.wheel = (float)sel; for (size_t i = 0; i < m.on.size(); ++i) m.on[i] = (int)i == sel; }
    if (sel != m.sel) { m.sel = sel; m.sel_at = k.now(); }
}
inline void light(Motion &m, int sel, float dt) { for (size_t i = 0; i < m.on.size(); ++i) m.on[i] = follow(m.on[i], (int)i == sel ? 1.f : 0.f, dt, .045f); }
inline void foot(Kit &k, const std::vector<Hint> &h) { hints(k, k.W() / 2, kHintY, h); }
/* A picture in an iron frame; the frame's window is `s` square. */
void framed(Kit &k, Pic p, float cx, float cy, float s, float light_ = 1, float grey = 0, float alpha = 1, float heat = 0);
} // namespace tkpages
#endif

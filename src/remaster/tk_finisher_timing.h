#pragma once

// Original animation frames at 30 Hz. A flourish, grab or transformation
// before contact is not a hit. The short eliminations start on the blow.
namespace tkfinish {
// retired is the first frame on which a destroyed victim uses move 260
// instead of the paired reaction (15). The Imp hides the body a tick early.
struct Timing { int id, hit, accent, retired = -1; };
inline constexpr Timing moves[] = {
    {0,34,51}, {1,32,70}, {2,50,148}, {3,-1,-1}, {4,21,215,216},
    {10,34,148}, {11,29,85}, {12,13,90}, {13,-1,-1}, {14,7,219},
    {20,38,165}, {21,38,65}, {22,8,232}, {23,11,81}, {24,-1,-1},
    {29,87,151,151}, {30,-1,-1}, {31,10,228,230}, {32,213,293}, {33,-1,-1},
    {38,125,168}, {39,125,168}, {40,125,168}, {41,98,155},
    {42,104,121}, {43,29,132}, {44,-1,-1},
    {50,22,134}, {51,22,134}, {52,247,338,246}, {53,201,218,200}, {54,9,227}, {55,-1,-1},
    {62,34,122}, {63,36,197}, {64,86,137}, {65,7,151}, {66,-1,-1},
    {71,141,231}, {72,68,88}, {73,7,105,224}, {74,-1,-1},
    {78,11,249}, {79,124,177}, {80,127,222}, {81,9,247}, {82,-1,-1},
    {87,16,206}, {88,13,208}, {89,224,263}, {90,6,197}, {91,-1,-1},
    {97,25,95}, {98,257,330}, {99,126,264}, {100,7,257}, {101,-1,-1},
    {200,0,35}, {201,0,16}, {202,0,-1}, {203,0,33}
};
constexpr Timing timing(int id) {
    for (const auto &m : moves) if (m.id == id) return m;
    return {-1,-1,-1};
}
// A short key light on contact, then a softer lift on the signature pose.
// No flash on a dance, in reduced-flash mode, or during anticipation.
inline float key(int id, int frame, bool calm) {
    const Timing m = timing(id);
    if (calm || m.hit < 0 || frame < m.hit) return 0;
    const auto pulse = [frame](int at, int span) {
        if (at < 0 || frame < at || frame >= at + span) return 0.f;
        const float k = 1.f - float(frame - at) / span;
        return k * k;
    };
    return .30f * pulse(m.hit, 9) + .20f * pulse(m.accent, 14);
}
} // namespace tkfinish

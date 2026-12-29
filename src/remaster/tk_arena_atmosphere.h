#pragma once

#include <cstdint>

namespace tkroom {
// World-space drift in metres per second, low mist weight, and the amount
// of secondary sound reflected back into the room (0..255).
struct Atmosphere {
    float x, rise, z, low;
    uint8_t reflections;
};

constexpr Atmosphere atmosphere(int stage) {
    switch (stage) {
    case  4: return { .06f, .06f, -.04f,  .85f, 112}; // Flesh
    case  5: return {-.08f, .09f,  .02f,  .72f,  94}; // Anguish
    case  6: return { .04f, .32f,  .01f,  .40f, 121}; // Crematorium
    case  8: return {-.03f, .14f, -.06f, 1.20f, 155}; // Lavatory
    case  9: return { .02f, .01f, -.01f,  .35f,  38}; // padded Asylum
    case 10: return {-.18f, .02f,  .06f, 1.18f, 171}; // Sewer
    case 11: return { .02f, .04f,  .09f,  .93f, 129}; // Cell
    case 12: return { .11f, .02f, -.02f,  .86f, 104}; // Homicide
    case 13: return { .24f, .03f,  .14f,  .68f,  52}; // Ruins
    case 14: return {-.12f, .25f,  .03f,  .53f,  76}; // Cage
    case 15: return { .03f, .02f,  .01f,  .45f,  65}; // Practice
    default: return {-.09f, .05f, -.06f, 1.00f,  90};
    }
}
} // namespace tkroom

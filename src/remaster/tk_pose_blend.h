#pragma once
#include "tk_gore_sim.h"

namespace tkgore {
// Restore the lengths and perpendicular axes lost in a matrix crossfade.
// Preserve deliberate scaling and the original handedness, including mirrors.
inline void blend_axes(const float *a, const float *b, float t, float *out) {
    if (t <= 0 || t >= 1) {
        for (int i = 0; i < 9; ++i) out[i] = t <= 0 ? a[i] : b[i];
        return;
    }
    V3 row[3];
    float size[3];
    for (int i = 0; i < 3; ++i) {
        const int j = 3*i;
        V3 x{a[j],a[j+1],a[j+2]}, y{b[j],b[j+1],b[j+2]};
        row[i] = x + (y-x)*t;
        size[i] = length(x)*(1-t) + length(y)*t;
    }
    {
        const V3 z = cross(row[0], row[1]);
        const float det = dot(z, row[2]);
        if (std::fabs(det) > 1e-5f) {
            const V3 x = normalize(row[0]), n = normalize(z);
            row[0] = x*size[0];
            row[1] = cross(n,x)*size[1];
            row[2] = n*(det < 0 ? -size[2] : size[2]);
        } else {
            // Never collapse a limb when two rotations are opposite.
            for (int i = 0; i < 9; ++i) out[i] = b[i];
            return;
        }
    }
    for (int i = 0; i < 3; ++i) {
        out[3*i] = row[i].x; out[3*i+1] = row[i].y; out[3*i+2] = row[i].z;
    }
}

template<class Frame>
bool view_origin(const Frame &f, V3 &at) {
    const auto axis = [&](int i) { return V3{f.view[i], f.view[i+1], f.view[i+2]}; };
    const V3 x = axis(0), y = axis(3), z = axis(6);
    const float det = dot(x, cross(y,z));
    if (std::fabs(det) < 1e-6f) return false;
    at = (cross(y,z)*f.view_t[0] + cross(z,x)*f.view_t[1] + cross(x,y)*f.view_t[2]) * (-1.f/det);
    return true;
}

// Blend the eye in world space. Mixing view-space translations directly
// makes the lens drift off the subjects when the camera turns.
template<class Frame>
bool blend_view(const Frame &a, const Frame &b, float t, Frame &out) {
    // The first row includes the guest's horizontal projection scale.
    const auto axis = [](const Frame &f, int i) {
        return V3{f.view[i], f.view[i+1], f.view[i+2]};
    };
    V3 ea{}, eb{};
    if (!view_origin(a,ea) || !view_origin(b,eb)) return false;
    const float look = dot(normalize(axis(a,6)),normalize(axis(b,6)));
    const float roll = dot(normalize(axis(a,0)),normalize(axis(b,0)));
    if (look < .94f || roll < .94f || dot(ea-eb,ea-eb) > 1.f ||
        a.h > b.h*1.25f || b.h > a.h*1.25f) return false;
    blend_axes(a.view,b.view,t,out.view);
    const V3 eye = ea + (eb-ea)*t;
    for (int i = 0; i < 3; ++i) {
        const int j = i*3;
        out.view_t[i] = t <= 0 ? a.view_t[i] : t >= 1 ? b.view_t[i] :
            -dot(eye, {out.view[j],out.view[j+1],out.view[j+2]});
    }
    out.h = a.h + (b.h-a.h)*t;
    return true;
}
} // namespace tkgore

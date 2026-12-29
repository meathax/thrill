/* src/render/tk_motion_interp.c
 *
 * Clean C11 implementation of the Thrill Kill Original Clock & Uncapped Motion
 * Interpolation Engine.
 */

#include "tk_motion_interp.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* =========================================================================
 * Internal integer rational & 128-bit arithmetic helpers
 * ========================================================================= */

static uint64_t tk_gcd64(uint64_t a, uint64_t b) {
    while (b != 0u) {
        uint64_t t = a % b;
        a = b;
        b = t;
    }
    return a ? a : 1u;
}

/* Compute exact quotient and remainder of (a * b) / den without 64-bit overflow. */
static void tk_mul_div_u64(uint64_t a,
                           uint64_t b,
                           uint64_t den,
                           uint64_t *out_quot,
                           uint64_t *out_rem) {
    if (den == 0u) {
        if (out_quot) *out_quot = 0u;
        if (out_rem)  *out_rem  = 0u;
        return;
    }
#if defined(__SIZEOF_INT128__)
    __uint128_t prod = (__uint128_t)a * (__uint128_t)b;
    __uint128_t q128 = prod / den;
    if (out_quot) *out_quot = (q128 > UINT64_MAX) ? UINT64_MAX : (uint64_t)q128;
    if (out_rem)  *out_rem  = (uint64_t)(prod % den);
#else
    /* Portable 64x64->128 multiply + binary long division fallback. */
    uint64_t a_lo = a & 0xFFFFFFFFu;
    uint64_t a_hi = a >> 32;
    uint64_t b_lo = b & 0xFFFFFFFFu;
    uint64_t b_hi = b >> 32;

    uint64_t p0 = a_lo * b_lo;
    uint64_t p1 = a_lo * b_hi;
    uint64_t p2 = a_hi * b_lo;
    uint64_t p3 = a_hi * b_hi;

    uint64_t mid = (p0 >> 32) + (p1 & 0xFFFFFFFFu) + (p2 & 0xFFFFFFFFu);
    uint64_t lo  = (p0 & 0xFFFFFFFFu) | (mid << 32);
    uint64_t hi  = p3 + (p1 >> 32) + (p2 >> 32) + (mid >> 32);

    uint64_t q = 0u;
    uint64_t r = 0u;
    bool overflow = false;
    for (int i = 127; i >= 0; --i) {
        uint64_t bit = (i >= 64) ? ((hi >> (i - 64)) & 1u) : ((lo >> i) & 1u);
        int carry = (r >> 63) != 0u;
        r = (r << 1) | bit;
        if (carry || r >= den) {
            r -= den;
            if (i < 64) {
                q |= (UINT64_C(1) << i);
            } else {
                overflow = true;
            }
        }
    }
    if (out_quot) *out_quot = overflow ? UINT64_MAX : q;
    if (out_rem)  *out_rem  = r;
#endif
}

/* Overflow-safe rational step: (whole, rem) += (add_whole, add_rem) mod den. */
static void tk_rational_add_inplace(uint64_t *whole,
                                    uint64_t *rem,
                                    uint64_t add_whole,
                                    uint64_t add_rem,
                                    uint64_t den) {
    *whole += add_whole;
    if (*rem >= den - add_rem) {
        *rem -= (den - add_rem);
        *whole += 1u;
    } else {
        *rem += add_rem;
    }
}

/* Reduce (scale * num) / den into exact (quot, rem, reduced_den). */
static bool tk_rational_from_scaled(uint64_t scale,
                                    uint64_t num,
                                    uint64_t den,
                                    uint64_t *out_quot,
                                    uint64_t *out_rem,
                                    uint64_t *out_den) {
    if (num == 0u || den == 0u || scale == 0u) {
        return false;
    }
    uint64_t g1 = tk_gcd64(num, den);
    num /= g1;
    den /= g1;

    uint64_t g2 = tk_gcd64(scale, den);
    scale /= g2;
    den /= g2;

    uint64_t q = 0u;
    uint64_t r = 0u;
    tk_mul_div_u64(scale, num, den, &q, &r);

    if (r == 0u) {
        den = 1u;
    } else {
        uint64_t g3 = tk_gcd64(r, den);
        r /= g3;
        den /= g3;
    }
    if (q == 0u && r == 0u) {
        return false;
    }
    *out_quot = q;
    *out_rem  = r;
    *out_den  = den;
    return true;
}

static bool tk_vec3_is_finite(TkVec3 v) {
    return isfinite(v.x) && isfinite(v.y) && isfinite(v.z);
}

static TkVec3 tk_vec3_lerp(TkVec3 a, TkVec3 b, double t) {
    if (t <= 0.0) return a;
    if (t >= 1.0) return b;
    double inv = 1.0 - t;
    TkVec3 out = {
        a.x * inv + b.x * t,
        a.y * inv + b.y * t,
        a.z * inv + b.z * t
    };
    return out;
}

static double tk_vec3_dist(TkVec3 a, TkVec3 b) {
    double dx = b.x - a.x;
    double dy = b.y - a.y;
    double dz = b.z - a.z;
    return sqrt(dx * dx + dy * dy + dz * dz);
}

/* =========================================================================
 * Quaternion & 3x3 matrix math
 * ========================================================================= */

TkQuat tk_quat_identity(void) {
    TkQuat q = { 1.0, 0.0, 0.0, 0.0 };
    return q;
}

bool tk_quat_normalize(TkQuat q, TkQuat *out) {
    if (!out) return false;
    if (!isfinite(q.w) || !isfinite(q.x) || !isfinite(q.y) || !isfinite(q.z)) {
        return false;
    }
    double n2 = q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z;
    if (!isfinite(n2) || n2 < 1e-24) {
        return false;
    }
    double inv_n = 1.0 / sqrt(n2);
    out->w = q.w * inv_n;
    out->x = q.x * inv_n;
    out->y = q.y * inv_n;
    out->z = q.z * inv_n;
    return true;
}

double tk_quat_dot(TkQuat a, TkQuat b) {
    return a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z;
}

double tk_quat_angle_rad(TkQuat a, TkQuat b) {
    TkQuat na, nb;
    if (!tk_quat_normalize(a, &na) || !tk_quat_normalize(b, &nb)) {
        return NAN;
    }
    double d = fabs(tk_quat_dot(na, nb));
    if (!isfinite(d)) return NAN;
    if (d > 1.0) d = 1.0;
    return 2.0 * acos(d);
}

TkQuat tk_quat_slerp(TkQuat a, TkQuat b, double alpha) {
    TkQuat na, nb;
    if (!tk_quat_normalize(a, &na)) na = tk_quat_identity();
    if (!tk_quat_normalize(b, &nb)) nb = tk_quat_identity();

    if (!isfinite(alpha) || alpha <= 0.0) return na;
    if (alpha >= 1.0) return nb;

    double dot = tk_quat_dot(na, nb);
    /* Shortest-arc hemisphere alignment: negate b if dot < 0 to avoid spinning
     * the long way (> 180 deg) around SO(3). */
    if (dot < 0.0) {
        nb.w = -nb.w;
        nb.x = -nb.x;
        nb.y = -nb.y;
        nb.z = -nb.z;
        dot = -dot;
    }
    if (dot > 1.0) dot = 1.0;

    double wa, wb;
    if (dot > 0.999995) {
        wa = 1.0 - alpha;
        wb = alpha;
    } else {
        double theta = acos(dot);
        double sin_theta = sin(theta);
        wa = sin((1.0 - alpha) * theta) / sin_theta;
        wb = sin(alpha * theta) / sin_theta;
    }

    TkQuat res = {
        wa * na.w + wb * nb.w,
        wa * na.x + wb * nb.x,
        wa * na.y + wb * nb.y,
        wa * na.z + wb * nb.z
    };
    TkQuat unit;
    if (!tk_quat_normalize(res, &unit)) {
        return nb;
    }
    return unit;
}

TkQuat tk_quat_from_axis_angle(TkVec3 axis, double angle_rad) {
    if (!tk_vec3_is_finite(axis) || !isfinite(angle_rad)) {
        return tk_quat_identity();
    }
    double len = sqrt(axis.x * axis.x + axis.y * axis.y + axis.z * axis.z);
    if (len < 1e-12) {
        return tk_quat_identity();
    }
    double half = 0.5 * angle_rad;
    double s = sin(half) / len;
    TkQuat q = { cos(half), axis.x * s, axis.y * s, axis.z * s };
    TkQuat unit;
    return tk_quat_normalize(q, &unit) ? unit : tk_quat_identity();
}

void tk_quat_to_mat3(TkQuat q, double out_m[9]) {
    if (!out_m) return;
    TkQuat n;
    if (!tk_quat_normalize(q, &n)) {
        n = tk_quat_identity();
    }
    double xx = n.x * n.x;
    double yy = n.y * n.y;
    double zz = n.z * n.z;
    double xy = n.x * n.y;
    double xz = n.x * n.z;
    double yz = n.y * n.z;
    double wx = n.w * n.x;
    double wy = n.w * n.y;
    double wz = n.w * n.z;

    out_m[0] = 1.0 - 2.0 * (yy + zz);
    out_m[1] = 2.0 * (xy - wz);
    out_m[2] = 2.0 * (xz + wy);

    out_m[3] = 2.0 * (xy + wz);
    out_m[4] = 1.0 - 2.0 * (xx + zz);
    out_m[5] = 2.0 * (yz - wx);

    out_m[6] = 2.0 * (xz - wy);
    out_m[7] = 2.0 * (yz + wx);
    out_m[8] = 1.0 - 2.0 * (xx + yy);
}

TkVec3 tk_quat_rotate_vec3(TkQuat q, TkVec3 v) {
    TkQuat n;
    if (!tk_quat_normalize(q, &n) || !tk_vec3_is_finite(v)) {
        return v;
    }
    double tx = 2.0 * (n.y * v.z - n.z * v.y);
    double ty = 2.0 * (n.z * v.x - n.x * v.z);
    double tz = 2.0 * (n.x * v.y - n.y * v.x);

    TkVec3 out = {
        v.x + n.w * tx + (n.y * tz - n.z * ty),
        v.y + n.w * ty + (n.z * tx - n.x * tz),
        v.z + n.w * tz + (n.x * ty - n.y * tx)
    };
    return out;
}

bool tk_mat3_to_quat(const double m[9], TkQuat *out_q, TkVec3 *out_scale) {
    if (!m || !out_q) return false;
    for (unsigned i = 0u; i < 9u; ++i) {
        if (!isfinite(m[i])) return false;
    }

    const bool rigid = (out_scale == NULL);
    double r[9];
    double scale[3];

    for (unsigned col = 0u; col < 3u; ++col) {
        double c0 = m[col];
        double c1 = m[3u + col];
        double c2 = m[6u + col];
        double len = sqrt(c0 * c0 + c1 * c1 + c2 * c2);
        if (!isfinite(len) || len < 1e-12) return false;
        /* Rigid mode tolerates PS1 Q12 fixed-point normalization roundoff. */
        if (rigid && fabs(len - 1.0) > 16.0 / 4096.0) return false;
        scale[col] = rigid ? 1.0 : len;
        r[col]      = c0 / len;
        r[3u + col] = c1 / len;
        r[6u + col] = c2 / len;
    }

    /* Reject sheared / non-orthogonal basis columns. */
    for (unsigned a = 0u; a < 3u; ++a) {
        for (unsigned b = a + 1u; b < 3u; ++b) {
            double d = r[a] * r[b] + r[3u + a] * r[3u + b] + r[6u + a] * r[6u + b];
            if (fabs(d) > 0.01) return false;
        }
    }

    double det = r[0] * (r[4] * r[8] - r[5] * r[7])
               - r[1] * (r[3] * r[8] - r[5] * r[6])
               + r[2] * (r[3] * r[7] - r[4] * r[6]);
    if (!isfinite(det) || fabs(det) < 0.95) return false;
    if (det < 0.0) {
        if (rigid) return false;
        scale[0] = -scale[0];
        r[0] = -r[0];
        r[3] = -r[3];
        r[6] = -r[6];
    }

    /* Shepperd's 4-branch stable conversion from proper rotation matrix to quat. */
    TkQuat q;
    double trace = r[0] + r[4] + r[8];
    if (trace > 0.0) {
        double arg = trace + 1.0;
        if (!isfinite(arg) || arg <= 0.0) return false;
        double s = 2.0 * sqrt(arg);
        if (!isfinite(s) || s < 1e-12) return false;
        q.w = 0.25 * s;
        q.x = (r[7] - r[5]) / s;
        q.y = (r[2] - r[6]) / s;
        q.z = (r[3] - r[1]) / s;
    } else if (r[0] >= r[4] && r[0] >= r[8]) {
        double arg = 1.0 + r[0] - r[4] - r[8];
        if (!isfinite(arg) || arg <= 0.0) return false;
        double s = 2.0 * sqrt(arg);
        if (!isfinite(s) || s < 1e-12) return false;
        q.w = (r[7] - r[5]) / s;
        q.x = 0.25 * s;
        q.y = (r[1] + r[3]) / s;
        q.z = (r[2] + r[6]) / s;
    } else if (r[4] >= r[8]) {
        double arg = 1.0 + r[4] - r[0] - r[8];
        if (!isfinite(arg) || arg <= 0.0) return false;
        double s = 2.0 * sqrt(arg);
        if (!isfinite(s) || s < 1e-12) return false;
        q.w = (r[2] - r[6]) / s;
        q.x = (r[1] + r[3]) / s;
        q.y = 0.25 * s;
        q.z = (r[5] + r[7]) / s;
    } else {
        double arg = 1.0 + r[8] - r[0] - r[4];
        if (!isfinite(arg) || arg <= 0.0) return false;
        double s = 2.0 * sqrt(arg);
        if (!isfinite(s) || s < 1e-12) return false;
        q.w = (r[3] - r[1]) / s;
        q.x = (r[2] + r[6]) / s;
        q.y = (r[5] + r[7]) / s;
        q.z = 0.25 * s;
    }

    if (!tk_quat_normalize(q, out_q)) {
        return false;
    }
    if (out_scale) {
        out_scale->x = scale[0];
        out_scale->y = scale[1];
        out_scale->z = scale[2];
    }
    return true;
}

bool tk_gte_mat3_to_quat(const int16_t gte_m[9], TkQuat *out_q, TkVec3 *out_scale) {
    if (!gte_m) return false;
    double m[9];
    for (unsigned i = 0u; i < 9u; ++i) {
        m[i] = (double)gte_m[i] / 4096.0;
    }
    return tk_mat3_to_quat(m, out_q, out_scale);
}

/* =========================================================================
 * 1. Rational Authoritative Guest Clock (TkGuestClock)
 * ========================================================================= */

static bool tk_guest_clock_finish_init(TkGuestClock *clk,
                                       uint64_t quot_ns,
                                       uint64_t rem_ns,
                                       uint64_t den,
                                       uint64_t start_host_ns) {
    memset(clk, 0, sizeof(*clk));
    clk->period_quot_ns = quot_ns;
    clk->period_rem_ns  = rem_ns;
    clk->period_den     = den;
    clk->start_host_ns  = start_host_ns;
    clk->last_host_ns   = start_host_ns;
    clk->next_tick_host_ns  = start_host_ns;
    clk->next_tick_host_rem = 0u;
    tk_rational_add_inplace(&clk->next_tick_host_ns,
                            &clk->next_tick_host_rem,
                            quot_ns, rem_ns, den);
    return true;
}

bool tk_guest_clock_init_rational_hz(TkGuestClock *clk,
                                     uint64_t freq_num,
                                     uint64_t freq_den,
                                     uint64_t start_host_ns) {
    if (!clk) return false;
    uint64_t q = 0u, r = 0u, d = 1u;
    /* period_ns = 1,000,000,000 * freq_den / freq_num */
    if (!tk_rational_from_scaled(UINT64_C(1000000000), freq_den, freq_num, &q, &r, &d)) {
        return false;
    }
    return tk_guest_clock_finish_init(clk, q, r, d, start_host_ns);
}

bool tk_guest_clock_init_rational_period_ms(TkGuestClock *clk,
                                            uint64_t period_num_ms,
                                            uint64_t period_den,
                                            uint64_t start_host_ns) {
    if (!clk) return false;
    uint64_t q = 0u, r = 0u, d = 1u;
    /* 1 ms = 1,000,000 ns */
    if (!tk_rational_from_scaled(UINT64_C(1000000), period_num_ms, period_den, &q, &r, &d)) {
        return false;
    }
    return tk_guest_clock_finish_init(clk, q, r, d, start_host_ns);
}

bool tk_guest_clock_init_preset(TkGuestClock *clk,
                                TkClockPreset preset,
                                uint64_t start_host_ns) {
    switch (preset) {
    case TK_CLOCK_NTSC_BROADCAST:
        /* 60000 / 1001 Hz = 59.94005994005994... Hz */
        return tk_guest_clock_init_rational_hz(clk, UINT64_C(60000), UINT64_C(1001), start_host_ns);
    case TK_CLOCK_NTSC_PS1_NONINTERLACED:
        /* 53,693,175 Hz / (263 * 3412.5 dots) = 107,386,350 / 1,794,975 Hz = 59.8260978565... Hz */
        return tk_guest_clock_init_rational_hz(clk, UINT64_C(107386350), UINT64_C(1794975), start_host_ns);
    case TK_CLOCK_NTSC_PSXRECOMP_60:
        /* 33,868,800 / 564,480 = 60 / 1 Hz */
        return tk_guest_clock_init_rational_hz(clk, UINT64_C(33868800), UINT64_C(564480), start_host_ns);
    case TK_CLOCK_NTSC_GPU_RATIONAL_MS:
        /* 53,203,425 / 3,188,730 ms per frame */
        return tk_guest_clock_init_rational_period_ms(clk, UINT64_C(53203425), UINT64_C(3188730), start_host_ns);
    case TK_CLOCK_PAL_PS1_HW:
        /* 53,203,425 Hz / (314 * 3406 dots) = 49.746817... Hz */
        return tk_guest_clock_init_rational_hz(clk, UINT64_C(53203425), UINT64_C(1069484), start_host_ns);
    default:
        return false;
    }
}

void tk_guest_clock_step_one_exact(TkGuestClock *clk) {
    if (!clk || clk->period_den == 0u) return;
    clk->vblank_count += 1u;
    tk_rational_add_inplace(&clk->guest_time_ns,
                            &clk->guest_time_rem,
                            clk->period_quot_ns,
                            clk->period_rem_ns,
                            clk->period_den);
    tk_rational_add_inplace(&clk->next_tick_host_ns,
                            &clk->next_tick_host_rem,
                            clk->period_quot_ns,
                            clk->period_rem_ns,
                            clk->period_den);
}

uint32_t tk_guest_clock_step_due(TkGuestClock *clk,
                                 uint64_t host_now_ns,
                                 uint32_t max_ticks,
                                 bool drop_excess_debt) {
    if (!clk || clk->period_den == 0u || clk->paused) {
        return 0u;
    }
    if (host_now_ns < clk->last_host_ns) {
        /* Defensive guard against non-monotonic host clock inputs. */
        return 0u;
    }
    clk->last_host_ns = host_now_ns;

    uint32_t stepped = 0u;
    /* A tick is due once host_now_ns >= ceil(next_tick_host_ns + rem/den)
     * or >= floor: using next_tick_host_ns <= host_now_ns ensures exact long-run
     * rational spacing because rem carries into next_tick_host_ns on overflow. */
    while (host_now_ns >= clk->next_tick_host_ns) {
        if (max_ticks > 0u && stepped >= max_ticks) {
            if (drop_excess_debt) {
                /* Reset accumulated host debt cleanly without burst. */
                clk->next_tick_host_ns  = host_now_ns;
                clk->next_tick_host_rem = 0u;
                tk_rational_add_inplace(&clk->next_tick_host_ns,
                                        &clk->next_tick_host_rem,
                                        clk->period_quot_ns,
                                        clk->period_rem_ns,
                                        clk->period_den);
            }
            break;
        }
        tk_guest_clock_step_one_exact(clk);
        stepped += 1u;
    }
    return stepped;
}

void tk_guest_clock_pause(TkGuestClock *clk, uint64_t host_now_ns) {
    if (!clk || clk->paused) return;
    clk->paused = true;
    clk->pause_start_host_ns = (host_now_ns >= clk->last_host_ns) ? host_now_ns : clk->last_host_ns;
}

void tk_guest_clock_resume(TkGuestClock *clk, uint64_t host_now_ns) {
    if (!clk || !clk->paused) return;
    if (host_now_ns >= clk->pause_start_host_ns) {
        clk->total_paused_ns += (host_now_ns - clk->pause_start_host_ns);
    }
    clk->paused = false;
    clk->last_host_ns = host_now_ns;
    /* Reset accumulated host time debt cleanly: zero catch-up burst on resume. */
    clk->next_tick_host_ns  = host_now_ns;
    clk->next_tick_host_rem = 0u;
    tk_rational_add_inplace(&clk->next_tick_host_ns,
                            &clk->next_tick_host_rem,
                            clk->period_quot_ns,
                            clk->period_rem_ns,
                            clk->period_den);
}

void tk_guest_clock_note_host_present(TkGuestClock *clk) {
    if (!clk) return;
    /* Intentionally NEVER mutates vblank_count, guest_time_ns, or deadlines. */
    clk->host_present_polls += 1u;
}

uint64_t tk_guest_clock_next_deadline_ns(const TkGuestClock *clk) {
    return clk ? clk->next_tick_host_ns : 0u;
}

uint64_t tk_guest_clock_exact_tick_ns(const TkGuestClock *clk,
                                      uint64_t tick_index,
                                      uint64_t *out_rem) {
    if (!clk || clk->period_den == 0u) {
        if (out_rem) *out_rem = 0u;
        return 0u;
    }
    uint64_t carry_q = 0u;
    uint64_t rem = 0u;
    tk_mul_div_u64(tick_index, clk->period_rem_ns, clk->period_den, &carry_q, &rem);
    if (out_rem) *out_rem = rem;
    return tick_index * clk->period_quot_ns + carry_q;
}

double tk_guest_clock_period_ns_f64(const TkGuestClock *clk) {
    if (!clk || clk->period_den == 0u) return 0.0;
    return (double)clk->period_quot_ns + (double)clk->period_rem_ns / (double)clk->period_den;
}

double tk_guest_clock_exact_guest_ns_f64(const TkGuestClock *clk) {
    if (!clk || clk->period_den == 0u) return 0.0;
    return (double)clk->guest_time_ns + (double)clk->guest_time_rem / (double)clk->period_den;
}

/* =========================================================================
 * 2. Immutable Scene Snapshot System (TkSceneSnapshot / TkSnapshotPair)
 * ========================================================================= */

static bool tk_camera_validate_and_copy(const TkCameraSnapshot *src, TkCameraSnapshot *dst) {
    if (!src || !dst) return false;
    if (!tk_vec3_is_finite(src->pos)) return false;
    TkQuat norm_q;
    if (!tk_quat_normalize(src->rot_quat, &norm_q)) return false;
    if (!isfinite(src->fov_y_deg) || src->fov_y_deg <= 0.0 || src->fov_y_deg >= 180.0) return false;
    if (!isfinite(src->aspect_ratio) || src->aspect_ratio <= 0.0) return false;
    if (!isfinite(src->focal_x) || !isfinite(src->focal_y)) return false;
    if (!isfinite(src->center_x) || !isfinite(src->center_y)) return false;
    if (!isfinite(src->near_z) || !isfinite(src->far_z)) return false;
    if (src->has_proj_matrix) {
        for (unsigned i = 0u; i < 16u; ++i) {
            if (!isfinite(src->proj[i])) return false;
        }
    }
    *dst = *src;
    dst->rot_quat = norm_q;
    return true;
}

void tk_snapshot_begin(TkSceneSnapshot *snap,
                       uint64_t epoch,
                       uint64_t guest_vblank,
                       uint64_t guest_timestamp_ns,
                       uint32_t scene_id,
                       uint32_t overlay_gen,
                       uint32_t context_gen,
                       const TkCameraSnapshot *camera) {
    if (!snap) return;
    memset(snap, 0, sizeof(*snap));
    snap->epoch              = epoch;
    snap->guest_vblank       = guest_vblank;
    snap->guest_timestamp_ns = guest_timestamp_ns;
    snap->scene_id           = scene_id;
    snap->overlay_gen        = overlay_gen;
    snap->context_gen        = context_gen;
    snap->valid              = true;
    snap->sealed             = false;
    snap->poisoned           = false;

    if (!tk_camera_validate_and_copy(camera, &snap->camera)) {
        snap->poisoned = true;
    }
}

bool tk_snapshot_add_object(TkSceneSnapshot *snap,
                            const TkObjectSnapshot *obj,
                            const TkLocalVertex *verts,
                            uint32_t vert_count,
                            const TkBoneTransform *bones,
                            uint32_t bone_count) {
    if (!snap || !snap->valid || snap->sealed || snap->poisoned || !obj) {
        return false;
    }
    if (obj->object_id == 0u || snap->object_count >= TK_MOTION_MAX_OBJECTS) {
        snap->poisoned = true;
        return false;
    }
    if ((vert_count > 0u && !verts) || (bone_count > 0u && !bones)) {
        snap->poisoned = true;
        return false;
    }
    if (vert_count > TK_MOTION_MAX_LOCAL_VERTS - snap->local_vert_count ||
        bone_count > TK_MOTION_MAX_BONES - snap->bone_count) {
        snap->poisoned = true;
        return false;
    }
    if (!tk_vec3_is_finite(obj->pos) || !tk_vec3_is_finite(obj->scale)) {
        snap->poisoned = true;
        return false;
    }
    TkQuat norm_q;
    if (!tk_quat_normalize(obj->rot_quat, &norm_q)) {
        snap->poisoned = true;
        return false;
    }

    /* Duplicate object_id within the same snapshot violates unambiguous identity. */
    for (uint32_t i = 0u; i < snap->object_count; ++i) {
        if (snap->objects[i].object_id == obj->object_id) {
            snap->poisoned = true;
            return false;
        }
    }

    uint32_t v_off = snap->local_vert_count;
    for (uint32_t i = 0u; i < vert_count; ++i) {
        if (!isfinite(verts[i].x) || !isfinite(verts[i].y) || !isfinite(verts[i].z) ||
            !isfinite(verts[i].u) || !isfinite(verts[i].v)) {
            snap->poisoned = true;
            return false;
        }
        snap->local_verts[v_off + i] = verts[i];
    }

    uint32_t b_off = snap->bone_count;
    for (uint32_t i = 0u; i < bone_count; ++i) {
        TkQuat bq;
        if (!tk_vec3_is_finite(bones[i].pos) ||
            !tk_vec3_is_finite(bones[i].scale) ||
            !tk_quat_normalize(bones[i].rot_quat, &bq)) {
            snap->poisoned = true;
            return false;
        }
        snap->bones[b_off + i] = bones[i];
        snap->bones[b_off + i].rot_quat = bq;
    }

    TkObjectSnapshot *dst = &snap->objects[snap->object_count++];
    *dst = *obj;
    dst->rot_quat      = norm_q;
    dst->vertex_offset = v_off;
    dst->vertex_count  = vert_count;
    dst->bone_offset   = b_off;
    dst->bone_count    = bone_count;

    snap->local_vert_count += vert_count;
    snap->bone_count       += bone_count;
    return true;
}

bool tk_snapshot_add_discrete(TkSceneSnapshot *snap, const TkDiscreteItem *item) {
    if (!snap || !snap->valid || snap->sealed || snap->poisoned || !item) {
        return false;
    }
    if (snap->discrete_count >= TK_MOTION_MAX_DISCRETE) {
        snap->poisoned = true;
        return false;
    }
    if (!isfinite(item->value_f64) ||
        !tk_vec3_is_finite(item->bounds_min) ||
        !tk_vec3_is_finite(item->bounds_max)) {
        snap->poisoned = true;
        return false;
    }
    snap->discrete_items[snap->discrete_count++] = *item;
    return true;
}

bool tk_snapshot_seal(TkSceneSnapshot *snap) {
    if (!snap || !snap->valid || snap->poisoned) {
        return false;
    }
    snap->sealed = true;
    return true;
}

TkSnapshotPair *tk_snapshot_pair_create(void) {
    TkSnapshotPair *pair = (TkSnapshotPair *)calloc(1u, sizeof(*pair));
    if (pair) {
        tk_snapshot_pair_init(pair);
    }
    return pair;
}

void tk_snapshot_pair_destroy(TkSnapshotPair *pair) {
    free(pair);
}

void tk_snapshot_pair_init(TkSnapshotPair *pair) {
    if (!pair) return;
    memset(pair, 0, sizeof(*pair));
    pair->prev_idx = 0u;
    pair->curr_idx = 1u;
}

bool tk_snapshot_pair_push(TkSnapshotPair *pair, const TkSceneSnapshot *snap) {
    if (!pair || !snap || !snap->valid || !snap->sealed || snap->poisoned) {
        return false;
    }
    if (pair->has_curr) {
        const TkSceneSnapshot *curr = &pair->slots[pair->curr_idx];
        /* Within the same epoch & context, snapshots must advance monotonically. */
        if (snap->epoch == curr->epoch && snap->context_gen == curr->context_gen) {
            if (snap->guest_vblank <= curr->guest_vblank ||
                snap->guest_timestamp_ns <= curr->guest_timestamp_ns) {
                return false;
            }
        }
        /* Rotate double buffer: old curr becomes prev, new snap fills old prev slot. */
        uint32_t next_idx = pair->prev_idx;
        pair->slots[next_idx] = *snap;
        pair->prev_idx = pair->curr_idx;
        pair->curr_idx = next_idx;
        pair->has_prev = true;
        pair->has_curr = true;
    } else {
        pair->curr_idx = 0u;
        pair->prev_idx = 1u;
        pair->slots[0] = *snap;
        pair->has_curr = true;
        pair->has_prev = false;
    }
    return true;
}

const TkSceneSnapshot *tk_snapshot_pair_prev(const TkSnapshotPair *pair) {
    if (!pair || !pair->has_prev) return NULL;
    return &pair->slots[pair->prev_idx];
}

const TkSceneSnapshot *tk_snapshot_pair_curr(const TkSnapshotPair *pair) {
    if (!pair || !pair->has_curr) return NULL;
    return &pair->slots[pair->curr_idx];
}

bool tk_snapshot_pair_has_bracket(const TkSnapshotPair *pair) {
    return pair && pair->has_prev && pair->has_curr &&
           pair->slots[pair->prev_idx].sealed &&
           pair->slots[pair->curr_idx].sealed;
}

/* =========================================================================
 * 3. Quaternion & Pose Sampler + Discontinuity Detection (tk_motion_sample)
 * ========================================================================= */

void tk_sampler_config_default(TkSamplerConfig *cfg) {
    if (!cfg) return;
    cfg->camera_jump_pos_threshold = 512.0;
    cfg->camera_jump_angle_rad     = 0.7853981633974483; /* pi / 4 = 45 degrees */
    cfg->camera_jump_fov_deg       = 5.0;
    cfg->object_teleport_threshold = 256.0;
    cfg->max_pair_span_ns          = UINT64_C(200000000); /* 200 ms */
    cfg->max_staleness_ns          = UINT64_C(200000000); /* 200 ms */
}

static void tk_count_cut(TkMotionCounters *counters, TkCutReason reason) {
    if (!counters) return;
    switch (reason) {
    case TK_CUT_SCENE_CHANGE:      counters->cut_scene_change += 1u;      break;
    case TK_CUT_OVERLAY_REUSE:     counters->cut_overlay_reuse += 1u;     break;
    case TK_CUT_CAMERA_JUMP:       counters->cut_camera_jump += 1u;       break;
    case TK_CUT_TELEPORT:          counters->cut_teleport += 1u;          break;
    case TK_CUT_TOPOLOGY_MISMATCH: counters->cut_topology_mismatch += 1u; break;
    case TK_CUT_HITSTOP_HOLD:      counters->cut_hitstop_hold += 1u;      break;
    case TK_CUT_DISCRETE_SCREEN:   counters->cut_discrete_screen += 1u;   break;
    case TK_CUT_STALE_PAIR:        counters->cut_stale_pair += 1u;        break;
    case TK_CUT_CONTEXT_LOST:      counters->cut_context_lost += 1u;      break;
    case TK_CUT_NONE:
    default:
        break;
    }
}

static bool tk_scale_valid_for_lerp(TkVec3 a, TkVec3 b) {
    if (!tk_vec3_is_finite(a) || !tk_vec3_is_finite(b)) return false;
    if (fabs(a.x) < 1e-12 || fabs(a.y) < 1e-12 || fabs(a.z) < 1e-12) return false;
    if (fabs(b.x) < 1e-12 || fabs(b.y) < 1e-12 || fabs(b.z) < 1e-12) return false;
    /* Sign flip implies reflection discontinuity crossing zero scale. */
    if ((a.x < 0.0) != (b.x < 0.0) ||
        (a.y < 0.0) != (b.y < 0.0) ||
        (a.z < 0.0) != (b.z < 0.0)) {
        return false;
    }
    return true;
}

static const TkObjectSnapshot *tk_find_object_by_id(const TkSceneSnapshot *snap,
                                                    uint64_t object_id) {
    if (!snap) return NULL;
    for (uint32_t i = 0u; i < snap->object_count; ++i) {
        if (snap->objects[i].object_id == object_id) {
            return &snap->objects[i];
        }
    }
    return NULL;
}

static bool tk_snapshot_counts_in_bounds(const TkSceneSnapshot *snap) {
    if (!snap) return false;
    if (snap->object_count > TK_MOTION_MAX_OBJECTS ||
        snap->local_vert_count > TK_MOTION_MAX_LOCAL_VERTS ||
        snap->bone_count > TK_MOTION_MAX_BONES ||
        snap->discrete_count > TK_MOTION_MAX_DISCRETE) {
        return false;
    }
    return true;
}

static bool tk_object_pools_in_bounds(const TkSceneSnapshot *snap,
                                      const TkObjectSnapshot *obj) {
    if (!snap || !obj) return false;
    if (snap->local_vert_count > TK_MOTION_MAX_LOCAL_VERTS ||
        snap->bone_count > TK_MOTION_MAX_BONES) {
        return false;
    }
    if (obj->vertex_offset > snap->local_vert_count ||
        obj->vertex_count > snap->local_vert_count - obj->vertex_offset) {
        return false;
    }
    if (obj->bone_offset > snap->bone_count ||
        obj->bone_count > snap->bone_count - obj->bone_offset) {
        return false;
    }
    return true;
}

static bool tk_camera_is_discontinuous(const TkCameraSnapshot *a,
                                       const TkCameraSnapshot *b,
                                       const TkSamplerConfig *cfg) {
    if (b->cut_flag) return true;
    if (!tk_vec3_is_finite(a->pos) || !tk_vec3_is_finite(b->pos)) return true;
    double dist = tk_vec3_dist(a->pos, b->pos);
    if (!isfinite(dist) || dist > cfg->camera_jump_pos_threshold) return true;
    double ang = tk_quat_angle_rad(a->rot_quat, b->rot_quat);
    if (!isfinite(ang) || ang > cfg->camera_jump_angle_rad) return true;
    double dfov = fabs(b->fov_y_deg - a->fov_y_deg);
    if (!isfinite(dfov) || dfov > cfg->camera_jump_fov_deg) return true;
    double dar = fabs(b->aspect_ratio - a->aspect_ratio);
    if (!isfinite(dar) || dar > 1e-4) return true;
    double dcx = fabs(b->center_x - a->center_x);
    double dcy = fabs(b->center_y - a->center_y);
    if (!isfinite(dcx) || !isfinite(dcy) || dcx > 8.0 || dcy > 8.0) return true;
    if (a->has_proj_matrix != b->has_proj_matrix) return true;
    return false;
}

static void tk_emit_snapped_scene(const TkSceneSnapshot *prev,
                                  const TkSceneSnapshot *curr,
                                  uint64_t target_time_ns,
                                  TkCutReason reason,
                                  TkSampledScene *out) {
    memset(out, 0, sizeof(*out));
    out->target_time_ns     = target_time_ns;
    out->source_vblank_prev = prev ? prev->guest_vblank : curr->guest_vblank;
    out->source_vblank_curr = curr->guest_vblank;
    out->alpha              = 1.0;
    out->interpolated       = false;
    out->snapped            = true;
    out->wide_extent_valid  = curr->wide_extent_valid;
    out->cut_reason         = reason;
    out->camera             = curr->camera;

    uint32_t obj_n  = (curr->object_count <= TK_MOTION_MAX_OBJECTS)
                    ? curr->object_count : TK_MOTION_MAX_OBJECTS;
    uint32_t vert_n = (curr->local_vert_count <= TK_MOTION_MAX_LOCAL_VERTS)
                    ? curr->local_vert_count : TK_MOTION_MAX_LOCAL_VERTS;
    uint32_t bone_n = (curr->bone_count <= TK_MOTION_MAX_BONES)
                    ? curr->bone_count : TK_MOTION_MAX_BONES;
    uint32_t disc_n = (curr->discrete_count <= TK_MOTION_MAX_DISCRETE)
                    ? curr->discrete_count : TK_MOTION_MAX_DISCRETE;

    out->object_count     = obj_n;
    out->local_vert_count = vert_n;
    out->bone_count       = bone_n;

    if (vert_n > 0u) {
        memcpy(out->local_verts, curr->local_verts,
               vert_n * sizeof(TkLocalVertex));
    }
    if (bone_n > 0u) {
        memcpy(out->bones, curr->bones,
               bone_n * sizeof(TkBoneTransform));
    }
    for (uint32_t i = 0u; i < obj_n; ++i) {
        const TkObjectSnapshot *src = &curr->objects[i];
        TkSampledObject *dst = &out->objects[i];
        dst->object_id        = src->object_id;
        dst->topology_hash    = src->topology_hash;
        dst->lifetime_gen     = src->lifetime_gen;
        dst->clut_version     = src->clut_version;
        dst->tpage            = src->tpage;
        dst->draw_group_index = src->draw_group_index;
        dst->flags            = src->flags;
        dst->pos              = src->pos;
        dst->rot_quat         = src->rot_quat;
        dst->scale            = src->scale;
        if (src->vertex_offset <= vert_n &&
            src->vertex_count <= vert_n - src->vertex_offset) {
            dst->vertex_offset = src->vertex_offset;
            dst->vertex_count  = src->vertex_count;
        } else {
            dst->vertex_offset = 0u;
            dst->vertex_count  = 0u;
        }
        if (src->bone_offset <= bone_n &&
            src->bone_count <= bone_n - src->bone_offset) {
            dst->bone_offset = src->bone_offset;
            dst->bone_count  = src->bone_count;
        } else {
            dst->bone_offset = 0u;
            dst->bone_count  = 0u;
        }
        dst->interpolated     = false;
        dst->cut_reason       = reason;
    }

    out->discrete_count = disc_n;
    if (disc_n > 0u) {
        memcpy(out->discrete_items, curr->discrete_items,
               disc_n * sizeof(TkDiscreteItem));
    }
}

bool tk_motion_sample(const TkSceneSnapshot *prev,
                      const TkSceneSnapshot *curr,
                      uint64_t target_time_ns,
                      const TkSamplerConfig *cfg,
                      TkSampledScene *out,
                      TkMotionCounters *counters) {
    if (!out) return false;
    if (!curr || !curr->valid || !curr->sealed || curr->poisoned ||
        !tk_snapshot_counts_in_bounds(curr)) {
        if (counters) {
            counters->total_samples += 1u;
            counters->snapped_samples += 1u;
            counters->cut_stale_pair += 1u;
        }
        return false;
    }

    TkSamplerConfig default_cfg;
    if (!cfg) {
        tk_sampler_config_default(&default_cfg);
        cfg = &default_cfg;
    }

    if (counters) {
        counters->total_samples += 1u;
    }

    /* Scene-level discontinuity checks (strict priority order). */
    TkCutReason scene_cut = TK_CUT_NONE;
    if (curr->context_gen == 0u ||
        (prev && prev->valid && prev->context_gen != curr->context_gen)) {
        scene_cut = TK_CUT_CONTEXT_LOST;
    } else if (!prev || !prev->valid || !prev->sealed || prev->poisoned ||
               !tk_snapshot_counts_in_bounds(prev)) {
        scene_cut = TK_CUT_STALE_PAIR;
    } else if (curr->guest_vblank <= prev->guest_vblank ||
               curr->guest_timestamp_ns <= prev->guest_timestamp_ns) {
        scene_cut = TK_CUT_STALE_PAIR;
    } else {
        uint64_t span_ns = curr->guest_timestamp_ns - prev->guest_timestamp_ns;
        if ((cfg->max_pair_span_ns > 0u && span_ns > cfg->max_pair_span_ns) ||
            (cfg->max_staleness_ns > 0u &&
             target_time_ns > curr->guest_timestamp_ns &&
             (target_time_ns - curr->guest_timestamp_ns) > cfg->max_staleness_ns)) {
            scene_cut = TK_CUT_STALE_PAIR;
        } else if (curr->is_discrete_only || prev->is_discrete_only) {
            scene_cut = TK_CUT_DISCRETE_SCREEN;
        } else if (curr->is_hitstop) {
            scene_cut = TK_CUT_HITSTOP_HOLD;
        } else if (prev->overlay_gen != curr->overlay_gen) {
            scene_cut = TK_CUT_OVERLAY_REUSE;
        } else if (prev->scene_id != curr->scene_id || prev->epoch != curr->epoch) {
            scene_cut = TK_CUT_SCENE_CHANGE;
        } else if (prev->wide_extent_valid != curr->wide_extent_valid ||
                   tk_camera_is_discontinuous(&prev->camera, &curr->camera, cfg)) {
            scene_cut = TK_CUT_CAMERA_JUMP;
        }
    }

    if (scene_cut != TK_CUT_NONE) {
        tk_emit_snapped_scene(prev, curr, target_time_ns, scene_cut, out);
        tk_count_cut(counters, scene_cut);
        if (counters) {
            counters->snapped_samples += 1u;
        }
        return true;
    }

    /* Compute clamped alpha in [0, 1] without extrapolation. */
    uint64_t t0 = prev->guest_timestamp_ns;
    uint64_t t1 = curr->guest_timestamp_ns;
    double alpha = 0.0;
    if (target_time_ns <= t0) {
        alpha = 0.0;
    } else if (target_time_ns >= t1) {
        alpha = 1.0;
    } else {
        alpha = (double)(target_time_ns - t0) / (double)(t1 - t0);
        if (alpha < 0.0) alpha = 0.0;
        if (alpha > 1.0) alpha = 1.0;
    }

    memset(out, 0, sizeof(*out));
    out->target_time_ns     = target_time_ns;
    out->source_vblank_prev = prev->guest_vblank;
    out->source_vblank_curr = curr->guest_vblank;
    out->alpha              = alpha;
    out->interpolated       = true;
    out->snapped            = false;
    out->wide_extent_valid  = curr->wide_extent_valid;
    out->cut_reason         = TK_CUT_NONE;

    /* Interpolate camera pose & smooth small projection adjustments. */
    out->camera = curr->camera;
    out->camera.pos      = tk_vec3_lerp(prev->camera.pos, curr->camera.pos, alpha);
    out->camera.rot_quat = tk_quat_slerp(prev->camera.rot_quat, curr->camera.rot_quat, alpha);
    out->camera.fov_y_deg = prev->camera.fov_y_deg * (1.0 - alpha) + curr->camera.fov_y_deg * alpha;
    out->camera.focal_x   = prev->camera.focal_x * (1.0 - alpha) + curr->camera.focal_x * alpha;
    out->camera.focal_y   = prev->camera.focal_y * (1.0 - alpha) + curr->camera.focal_y * alpha;
    out->camera.center_x  = prev->camera.center_x * (1.0 - alpha) + curr->camera.center_x * alpha;
    out->camera.center_y  = prev->camera.center_y * (1.0 - alpha) + curr->camera.center_y * alpha;
    out->camera.near_z    = prev->camera.near_z * (1.0 - alpha) + curr->camera.near_z * alpha;
    out->camera.far_z     = prev->camera.far_z * (1.0 - alpha) + curr->camera.far_z * alpha;
    if (curr->camera.has_proj_matrix && prev->camera.has_proj_matrix) {
        for (unsigned i = 0u; i < 16u; ++i) {
            out->camera.proj[i] = prev->camera.proj[i] * (1.0 - alpha)
                                + curr->camera.proj[i] * alpha;
        }
    }

    /* Emit objects in exact curr draw order, pairing strictly by object_id. */
    uint32_t out_obj_cursor = 0u;
    uint32_t out_v_cursor = 0u;
    uint32_t out_b_cursor = 0u;
    bool pool_overflow = false;

    for (uint32_t i = 0u; i < curr->object_count; ++i) {
        const TkObjectSnapshot *oc = &curr->objects[i];
        const TkObjectSnapshot *op = tk_find_object_by_id(prev, oc->object_id);

        /* Discrete objects step strictly at t1 (zero-order hold):
         * newly spawned discrete objects wait until target_time_ns >= t1. */
        if ((oc->flags & TK_OBJ_FLAG_DISCRETE) != 0u) {
            if (target_time_ns < t1 && (!op || (op->flags & TK_OBJ_FLAG_DISCRETE) == 0u)) {
                continue;
            }
            const TkObjectSnapshot *chosen = (target_time_ns < t1 && op) ? op : oc;
            const TkSceneSnapshot *chosen_snap = (chosen == op) ? prev : curr;
            if (!tk_object_pools_in_bounds(chosen_snap, chosen) ||
                out_obj_cursor >= TK_MOTION_MAX_OBJECTS ||
                chosen->vertex_count > TK_MOTION_MAX_LOCAL_VERTS - out_v_cursor ||
                chosen->bone_count > TK_MOTION_MAX_BONES - out_b_cursor) {
                pool_overflow = true;
                break;
            }
            TkSampledObject *dst = &out->objects[out_obj_cursor++];
            dst->object_id        = chosen->object_id;
            dst->topology_hash    = chosen->topology_hash;
            dst->lifetime_gen     = chosen->lifetime_gen;
            dst->clut_version     = chosen->clut_version;
            dst->tpage            = chosen->tpage;
            dst->draw_group_index = chosen->draw_group_index;
            dst->flags            = chosen->flags;
            dst->pos              = chosen->pos;
            dst->rot_quat         = chosen->rot_quat;
            dst->scale            = chosen->scale;
            dst->vertex_offset    = out_v_cursor;
            dst->vertex_count     = chosen->vertex_count;
            dst->bone_offset      = out_b_cursor;
            dst->bone_count       = chosen->bone_count;
            dst->interpolated     = false;
            dst->cut_reason       = TK_CUT_NONE;
            if (chosen->vertex_count > 0u) {
                memcpy(&out->local_verts[out_v_cursor],
                       &chosen_snap->local_verts[chosen->vertex_offset],
                       chosen->vertex_count * sizeof(TkLocalVertex));
                out_v_cursor += chosen->vertex_count;
            }
            if (chosen->bone_count > 0u) {
                memcpy(&out->bones[out_b_cursor],
                       &chosen_snap->bones[chosen->bone_offset],
                       chosen->bone_count * sizeof(TkBoneTransform));
                out_b_cursor += chosen->bone_count;
            }
            continue;
        }

        if (!tk_object_pools_in_bounds(curr, oc) ||
            out_obj_cursor >= TK_MOTION_MAX_OBJECTS ||
            oc->vertex_count > TK_MOTION_MAX_LOCAL_VERTS - out_v_cursor ||
            oc->bone_count > TK_MOTION_MAX_BONES - out_b_cursor) {
            pool_overflow = true;
            break;
        }

        TkSampledObject *dst = &out->objects[out_obj_cursor++];
        dst->object_id        = oc->object_id;
        dst->topology_hash    = oc->topology_hash;
        dst->lifetime_gen     = oc->lifetime_gen;
        dst->clut_version     = oc->clut_version;
        dst->tpage            = oc->tpage;
        dst->draw_group_index = oc->draw_group_index;
        dst->flags            = oc->flags;
        dst->vertex_offset    = out_v_cursor;
        dst->vertex_count     = oc->vertex_count;
        dst->bone_offset      = out_b_cursor;
        dst->bone_count       = oc->bone_count;

        TkCutReason obj_cut = TK_CUT_NONE;
        bool can_interp = false;

        if (!op) {
            /* Newly spawned object in curr: snap without error. */
            can_interp = false;
        } else if ((op->flags & TK_OBJ_FLAG_DISCRETE) != 0u ||
                   !tk_object_pools_in_bounds(prev, op)) {
            can_interp = false;
        } else if (op->lifetime_gen != oc->lifetime_gen ||
                   op->topology_hash != oc->topology_hash ||
                   op->vertex_count != oc->vertex_count ||
                   op->bone_count != oc->bone_count ||
                   (((op->flags | oc->flags) & TK_OBJ_FLAG_VALID_SCALE) != 0u &&
                    !tk_scale_valid_for_lerp(op->scale, oc->scale))) {
            obj_cut = TK_CUT_TOPOLOGY_MISMATCH;
            tk_count_cut(counters, obj_cut);
            can_interp = false;
        } else if ((oc->flags & TK_OBJ_FLAG_TELEPORT) != 0u ||
                   !tk_vec3_is_finite(op->pos) || !tk_vec3_is_finite(oc->pos) ||
                   tk_vec3_dist(op->pos, oc->pos) > cfg->object_teleport_threshold) {
            obj_cut = TK_CUT_TELEPORT;
            tk_count_cut(counters, obj_cut);
            can_interp = false;
        } else {
            can_interp = true;
        }

        if (!can_interp) {
            dst->pos          = oc->pos;
            dst->rot_quat     = oc->rot_quat;
            dst->scale        = oc->scale;
            dst->interpolated = false;
            dst->cut_reason   = obj_cut;
            if (oc->vertex_count > 0u) {
                memcpy(&out->local_verts[out_v_cursor],
                       &curr->local_verts[oc->vertex_offset],
                       oc->vertex_count * sizeof(TkLocalVertex));
                out_v_cursor += oc->vertex_count;
            }
            if (oc->bone_count > 0u) {
                memcpy(&out->bones[out_b_cursor],
                       &curr->bones[oc->bone_offset],
                       oc->bone_count * sizeof(TkBoneTransform));
                out_b_cursor += oc->bone_count;
            }
            continue;
        }

        /* Interpolate object transform. */
        dst->pos      = tk_vec3_lerp(op->pos, oc->pos, alpha);
        dst->rot_quat = tk_quat_slerp(op->rot_quat, oc->rot_quat, alpha);
        if (((op->flags & TK_OBJ_FLAG_VALID_SCALE) != 0u) &&
            ((oc->flags & TK_OBJ_FLAG_VALID_SCALE) != 0u) &&
            tk_scale_valid_for_lerp(op->scale, oc->scale)) {
            dst->scale = tk_vec3_lerp(op->scale, oc->scale, alpha);
        } else {
            dst->scale = oc->scale;
        }
        dst->interpolated = true;
        dst->cut_reason   = TK_CUT_NONE;

        /* Interpolate matching local vertices (positions only; keep curr UV/RGBA). */
        for (uint32_t v = 0u; v < oc->vertex_count; ++v) {
            const TkLocalVertex *vp = &prev->local_verts[op->vertex_offset + v];
            const TkLocalVertex *vc = &curr->local_verts[oc->vertex_offset + v];
            TkLocalVertex *vo = &out->local_verts[out_v_cursor + v];
            vo->x    = vp->x * (1.0 - alpha) + vc->x * alpha;
            vo->y    = vp->y * (1.0 - alpha) + vc->y * alpha;
            vo->z    = vp->z * (1.0 - alpha) + vc->z * alpha;
            vo->u    = vc->u;
            vo->v    = vc->v;
            vo->rgba = vc->rgba;
        }
        out_v_cursor += oc->vertex_count;

        /* Interpolate matching joint/bone transforms via shortest-arc SLERP. */
        for (uint32_t b = 0u; b < oc->bone_count; ++b) {
            const TkBoneTransform *bp = &prev->bones[op->bone_offset + b];
            const TkBoneTransform *bc = &curr->bones[oc->bone_offset + b];
            TkBoneTransform *bo = &out->bones[out_b_cursor + b];
            bo->pos      = tk_vec3_lerp(bp->pos, bc->pos, alpha);
            bo->rot_quat = tk_quat_slerp(bp->rot_quat, bc->rot_quat, alpha);
            bo->scale    = tk_scale_valid_for_lerp(bp->scale, bc->scale)
                         ? tk_vec3_lerp(bp->scale, bc->scale, alpha)
                         : bc->scale;
        }
        out_b_cursor += oc->bone_count;
    }

    /* Hold discrete objects that existed in prev and despawn at t1 until t1. */
    if (!pool_overflow && target_time_ns < t1) {
        for (uint32_t i = 0u; i < prev->object_count; ++i) {
            const TkObjectSnapshot *op = &prev->objects[i];
            if ((op->flags & TK_OBJ_FLAG_DISCRETE) == 0u) continue;
            if (tk_find_object_by_id(curr, op->object_id) != NULL) continue;
            if (!tk_object_pools_in_bounds(prev, op) ||
                out_obj_cursor >= TK_MOTION_MAX_OBJECTS ||
                op->vertex_count > TK_MOTION_MAX_LOCAL_VERTS - out_v_cursor ||
                op->bone_count > TK_MOTION_MAX_BONES - out_b_cursor) {
                pool_overflow = true;
                break;
            }
            TkSampledObject *dst = &out->objects[out_obj_cursor++];
            dst->object_id        = op->object_id;
            dst->topology_hash    = op->topology_hash;
            dst->lifetime_gen     = op->lifetime_gen;
            dst->clut_version     = op->clut_version;
            dst->tpage            = op->tpage;
            dst->draw_group_index = op->draw_group_index;
            dst->flags            = op->flags;
            dst->pos              = op->pos;
            dst->rot_quat         = op->rot_quat;
            dst->scale            = op->scale;
            dst->vertex_offset    = out_v_cursor;
            dst->vertex_count     = op->vertex_count;
            dst->bone_offset      = out_b_cursor;
            dst->bone_count       = op->bone_count;
            dst->interpolated     = false;
            dst->cut_reason       = TK_CUT_NONE;
            if (op->vertex_count > 0u) {
                memcpy(&out->local_verts[out_v_cursor],
                       &prev->local_verts[op->vertex_offset],
                       op->vertex_count * sizeof(TkLocalVertex));
                out_v_cursor += op->vertex_count;
            }
            if (op->bone_count > 0u) {
                memcpy(&out->bones[out_b_cursor],
                       &prev->bones[op->bone_offset],
                       op->bone_count * sizeof(TkBoneTransform));
                out_b_cursor += op->bone_count;
            }
        }
    }

    if (pool_overflow) {
        tk_emit_snapped_scene(prev, curr, target_time_ns, TK_CUT_TOPOLOGY_MISMATCH, out);
        tk_count_cut(counters, TK_CUT_TOPOLOGY_MISMATCH);
        if (counters) {
            counters->snapped_samples += 1u;
        }
        return true;
    }

    out->object_count     = out_obj_cursor;
    out->local_vert_count = out_v_cursor;
    out->bone_count       = out_b_cursor;

    /* Discrete items step strictly at exact native timestamps (zero-order hold):
     * while target_time_ns < t1, present exact prev discrete items; at >= t1,
     * step atomically to exact curr discrete items. Never interpolate. */
    const TkSceneSnapshot *disc_src = (target_time_ns < t1) ? prev : curr;
    uint32_t disc_n = (disc_src->discrete_count <= TK_MOTION_MAX_DISCRETE)
                    ? disc_src->discrete_count : TK_MOTION_MAX_DISCRETE;
    out->discrete_count = disc_n;
    if (disc_n > 0u) {
        memcpy(out->discrete_items, disc_src->discrete_items,
               disc_n * sizeof(TkDiscreteItem));
    }

    if (counters) {
        counters->interpolated_samples += 1u;
    }
    return true;
}

bool tk_motion_sample_pair(const TkSnapshotPair *pair,
                           uint64_t target_time_ns,
                           const TkSamplerConfig *cfg,
                           TkSampledScene *out,
                           TkMotionCounters *counters) {
    if (!pair) return false;
    return tk_motion_sample(tk_snapshot_pair_prev(pair),
                            tk_snapshot_pair_curr(pair),
                            target_time_ns,
                            cfg,
                            out,
                            counters);
}

/* =========================================================================
 * 4. True Uncapped & Fixed-Cap Presentation Scheduler (TkPresentScheduler)
 * ========================================================================= */

void tk_present_config_default(TkPresentConfig *cfg) {
    if (!cfg) return;
    cfg->policy                    = TK_POLICY_UNCAPPED;
    cfg->fixed_cap_fps             = 60u;
    cfg->max_queue_depth           = 2u;
    cfg->guest_deadline_reserve_ns = UINT64_C(500000);  /* 0.5 ms headroom */
    cfg->sample_expiry_ns          = UINT64_C(4000000); /* 4.0 ms */
    cfg->vsync_requested           = true;
}

int tk_present_config_swap_interval(const TkPresentConfig *cfg) {
    if (!cfg) return 1;
    if (cfg->policy == TK_POLICY_UNCAPPED) {
        return 0; /* True uncapped always requests VSync off. */
    }
    return cfg->vsync_requested ? 1 : 0;
}

static void tk_scheduler_configure_cap_interval(TkPresentScheduler *sched) {
    sched->cap_quot_ns = 0u;
    sched->cap_rem_ns  = 0u;
    sched->cap_den     = 1u;

    if (sched->cfg.policy == TK_POLICY_FIXED_CAP) {
        uint32_t fps = sched->cfg.fixed_cap_fps ? sched->cfg.fixed_cap_fps : 60u;
        (void)tk_rational_from_scaled(UINT64_C(1000000000), UINT64_C(1), (uint64_t)fps,
                                      &sched->cap_quot_ns, &sched->cap_rem_ns, &sched->cap_den);
    }
}

static uint32_t tk_scheduler_purge_stale_optional(TkPresentScheduler *sched,
                                                  uint64_t host_now_ns,
                                                  bool drop_all_optional);

void tk_present_scheduler_set_config(TkPresentScheduler *sched, const TkPresentConfig *cfg) {
    if (!sched) return;
    if (cfg) {
        sched->cfg = *cfg;
    } else {
        tk_present_config_default(&sched->cfg);
    }
    if (sched->cfg.max_queue_depth < 1u) {
        sched->cfg.max_queue_depth = 1u;
    } else if (sched->cfg.max_queue_depth > TK_PRESENT_MAX_QUEUE) {
        sched->cfg.max_queue_depth = TK_PRESENT_MAX_QUEUE;
    }
    if (sched->cfg.policy == TK_POLICY_UNCAPPED) {
        sched->cfg.vsync_requested = false;
    } else if (sched->cfg.policy == TK_POLICY_ORIGINAL) {
        (void)tk_scheduler_purge_stale_optional(sched, UINT64_MAX, true);
    }
    tk_scheduler_configure_cap_interval(sched);
    sched->cap_armed = false;
}

void tk_present_scheduler_init(TkPresentScheduler *sched, const TkPresentConfig *cfg) {
    if (!sched) return;
    memset(sched, 0, sizeof(*sched));
    sched->next_job_id = 1u;
    tk_present_scheduler_set_config(sched, cfg);
}

static uint32_t tk_scheduler_recount_queue(TkPresentScheduler *sched) {
    uint32_t count = 0u;
    for (uint32_t i = 0u; i < TK_PRESENT_MAX_QUEUE; ++i) {
        if (sched->queue[i].active) count += 1u;
    }
    sched->telemetry.queue_depth = count;
    if (count > sched->telemetry.peak_queue_depth) {
        sched->telemetry.peak_queue_depth = count;
    }
    return count;
}

static uint32_t tk_scheduler_purge_stale_optional(TkPresentScheduler *sched,
                                                  uint64_t host_now_ns,
                                                  bool drop_all_optional) {
    uint32_t dropped = 0u;
    for (uint32_t i = 0u; i < TK_PRESENT_MAX_QUEUE; ++i) {
        TkPresentJob *job = &sched->queue[i];
        if (!job->active || job->is_native) continue;
        if (drop_all_optional || host_now_ns >= job->expires_host_ns) {
            job->active = false;
            dropped += 1u;
        }
    }
    if (dropped > 0u) {
        sched->telemetry.dropped_samples += dropped;
        tk_scheduler_recount_queue(sched);
    }
    return dropped;
}

static uint64_t tk_scheduler_enqueue_job(TkPresentScheduler *sched,
                                         uint64_t host_now_ns,
                                         uint64_t sample_guest_ns,
                                         bool is_native) {
    if (tk_scheduler_recount_queue(sched) >= sched->cfg.max_queue_depth) {
        return 0u;
    }
    for (uint32_t i = 0u; i < TK_PRESENT_MAX_QUEUE; ++i) {
        if (!sched->queue[i].active) {
            TkPresentJob *job = &sched->queue[i];
            job->job_id          = sched->next_job_id++;
            job->submit_host_ns  = host_now_ns;
            job->expires_host_ns = host_now_ns + (sched->cfg.sample_expiry_ns
                                                  ? sched->cfg.sample_expiry_ns
                                                  : UINT64_C(4000000));
            job->sample_guest_ns = sample_guest_ns;
            job->is_native       = is_native;
            job->active          = true;
            tk_scheduler_recount_queue(sched);
            return job->job_id;
        }
    }
    return 0u;
}

static void tk_scheduler_record_present(TkPresentScheduler *sched,
                                        uint64_t host_now_ns,
                                        uint64_t sample_guest_ns,
                                        bool is_interpolated) {
    if (sched->has_presented_once && host_now_ns > sched->last_present_host_ns) {
        uint64_t interval = host_now_ns - sched->last_present_host_ns;
        sched->telemetry.last_present_interval_ns = interval;
        sched->hist_ns[sched->hist_head] = interval;
        sched->hist_head = (sched->hist_head + 1u) % TK_PRESENT_HIST_CAP;
        if (sched->hist_count < TK_PRESENT_HIST_CAP) {
            sched->hist_count += 1u;
        }
    }
    sched->has_presented_once    = true;
    sched->last_present_host_ns  = host_now_ns;
    sched->telemetry.presented_frames += 1u;

    if (is_interpolated) {
        if (!sched->has_sampled_guest || sample_guest_ns != sched->last_sampled_guest_ns) {
            sched->telemetry.unique_interpolated_samples += 1u;
        }
        sched->last_sampled_guest_ns = sample_guest_ns;
        sched->has_sampled_guest     = true;
    }

    /* Update added latency estimate vs Original:
     *   Original: queue delay only (0 extra interpolation lag).
     *   Interpolated: (curr_guest_ts_ns - sample_guest_ns) + queue_depth * avg_gpu_cost_ns. */
    uint64_t queue_delay = (uint64_t)sched->telemetry.queue_depth * sched->telemetry.avg_gpu_cost_ns;
    if (is_interpolated && sched->has_curr_native && sched->curr_guest_ts_ns >= sample_guest_ns) {
        sched->telemetry.added_latency_estimate_ns =
            (sched->curr_guest_ts_ns - sample_guest_ns) + queue_delay;
    } else {
        sched->telemetry.added_latency_estimate_ns = queue_delay;
    }
}

void tk_present_scheduler_pause(TkPresentScheduler *sched) {
    if (!sched) return;
    sched->paused = true;
    (void)tk_scheduler_purge_stale_optional(sched, UINT64_MAX, true);
}

void tk_present_scheduler_resume(TkPresentScheduler *sched, uint64_t host_now_ns) {
    if (!sched) return;
    sched->paused = false;
    /* Reset pacing anchors so resume produces zero catch-up burst and does not
     * pollute frame-time percentiles with pause wall duration. */
    sched->has_presented_once   = false;
    sched->last_present_host_ns = host_now_ns;
    sched->curr_native_host_ns  = host_now_ns;
    sched->cap_armed            = false;
    sched->next_cap_host_ns     = host_now_ns;
    sched->next_cap_host_rem    = 0u;
    (void)tk_scheduler_purge_stale_optional(sched, host_now_ns, true);
}

void tk_present_scheduler_on_guest_frame(TkPresentScheduler *sched,
                                         uint64_t host_now_ns,
                                         uint64_t guest_vblank,
                                         uint64_t guest_timestamp_ns) {
    if (!sched) return;
    /* Any optional intermediate samples queued for the previous pair are now stale. */
    (void)tk_scheduler_purge_stale_optional(sched, host_now_ns, true);

    if (sched->has_curr_native) {
        sched->prev_guest_ts_ns = sched->curr_guest_ts_ns;
        sched->has_prev_native  = true;
        if (guest_timestamp_ns > sched->curr_guest_ts_ns) {
            sched->last_native_interval_ns = guest_timestamp_ns - sched->curr_guest_ts_ns;
        }
    }
    sched->curr_guest_ts_ns       = guest_timestamp_ns;
    sched->curr_native_host_ns    = host_now_ns;
    sched->curr_native_vblank     = guest_vblank;
    sched->has_curr_native        = true;
    sched->has_unpresented_native = true;
    sched->telemetry.native_frames += 1u;
}

bool tk_present_scheduler_retire_job(TkPresentScheduler *sched,
                                     uint64_t job_id,
                                     uint64_t gpu_cost_ns) {
    if (!sched) return false;

    int found = -1;
    if (job_id != 0u) {
        for (uint32_t i = 0u; i < TK_PRESENT_MAX_QUEUE; ++i) {
            if (sched->queue[i].active && sched->queue[i].job_id == job_id) {
                found = (int)i;
                break;
            }
        }
    } else {
        uint64_t oldest_id = UINT64_MAX;
        for (uint32_t i = 0u; i < TK_PRESENT_MAX_QUEUE; ++i) {
            if (sched->queue[i].active && sched->queue[i].job_id < oldest_id) {
                oldest_id = sched->queue[i].job_id;
                found = (int)i;
            }
        }
    }
    if (found < 0) return false;

    sched->queue[found].active = false;
    if (gpu_cost_ns > 0u) {
        if (sched->telemetry.avg_gpu_cost_ns == 0u) {
            sched->telemetry.avg_gpu_cost_ns = gpu_cost_ns;
        } else {
            /* Overflow-safe 7/8 EWMA dampens single spikes while adapting to load. */
            uint64_t avg = sched->telemetry.avg_gpu_cost_ns;
            uint64_t qa = avg / 8u, ra = avg % 8u;
            uint64_t qg = gpu_cost_ns / 8u, rg = gpu_cost_ns % 8u;
            sched->telemetry.avg_gpu_cost_ns = (qa * 7u) + qg + ((ra * 7u + rg) / 8u);
        }
    }
    tk_scheduler_recount_queue(sched);
    return true;
}

static bool tk_scheduler_compute_sample_time(const TkPresentScheduler *sched,
                                             uint64_t host_now_ns,
                                             uint64_t *out_sample_guest_ns,
                                             double *out_alpha) {
    if (!sched->has_prev_native || !sched->has_curr_native ||
        sched->curr_guest_ts_ns <= sched->prev_guest_ts_ns) {
        return false;
    }
    uint64_t guest_span = sched->curr_guest_ts_ns - sched->prev_guest_ts_ns;
    uint64_t host_elapsed = (host_now_ns >= sched->curr_native_host_ns)
                          ? (host_now_ns - sched->curr_native_host_ns) : 0u;
    if (host_elapsed > guest_span) {
        host_elapsed = guest_span;
    }
    *out_sample_guest_ns = sched->prev_guest_ts_ns + host_elapsed;
    *out_alpha = (double)host_elapsed / (double)guest_span;
    return true;
}

static uint64_t tk_min_wakeup_ns(uint64_t cap_ns, uint64_t guest_dl_ns) {
    if (guest_dl_ns == 0u) return cap_ns;
    if (cap_ns == 0u) return guest_dl_ns;
    return (cap_ns < guest_dl_ns) ? cap_ns : guest_dl_ns;
}

/* Advance cap grid past host_now_ns in O(1) bounded time even after huge clock jumps/sleep. */
static void tk_scheduler_advance_cap_past(TkPresentScheduler *sched, uint64_t host_now_ns) {
    if (sched->cap_den == 0u || (sched->cap_quot_ns == 0u && sched->cap_rem_ns == 0u)) {
        return;
    }
    if (sched->next_cap_host_ns > host_now_ns) {
        return;
    }
    uint64_t lag = host_now_ns - sched->next_cap_host_ns;
    uint64_t period_floor = (sched->cap_quot_ns > 0u) ? sched->cap_quot_ns : 1u;
    if (lag / period_floor > 8u) {
        sched->next_cap_host_ns  = host_now_ns;
        sched->next_cap_host_rem = 0u;
        tk_rational_add_inplace(&sched->next_cap_host_ns,
                                &sched->next_cap_host_rem,
                                sched->cap_quot_ns,
                                sched->cap_rem_ns,
                                sched->cap_den);
        if (sched->next_cap_host_ns <= host_now_ns) {
            sched->next_cap_host_ns = host_now_ns + 1u;
        }
        return;
    }
    for (uint32_t step = 0u; step < 16u && sched->next_cap_host_ns <= host_now_ns; ++step) {
        tk_rational_add_inplace(&sched->next_cap_host_ns,
                                &sched->next_cap_host_rem,
                                sched->cap_quot_ns,
                                sched->cap_rem_ns,
                                sched->cap_den);
    }
    if (sched->next_cap_host_ns <= host_now_ns) {
        sched->next_cap_host_ns  = host_now_ns + 1u;
        sched->next_cap_host_rem = 0u;
    }
}

void tk_present_scheduler_poll(TkPresentScheduler *sched,
                               uint64_t host_now_ns,
                               uint64_t next_guest_deadline_ns,
                               bool gpu_fence_ready,
                               TkPresentDecision *out_decision) {
    if (!sched || !out_decision) return;
    memset(out_decision, 0, sizeof(*out_decision));
    out_decision->present_host_ns = host_now_ns;
    out_decision->next_wakeup_ns  = next_guest_deadline_ns;

    if (sched->paused) {
        out_decision->action = TK_PRESENT_IDLE;
        return;
    }

    /* 1. Always purge stale optional jobs first. */
    out_decision->dropped_stale_jobs =
        tk_scheduler_purge_stale_optional(sched, host_now_ns, false);

    /* 2. Imminent guest VBlank deadline ALWAYS takes priority over presentation. */
    if (next_guest_deadline_ns > 0u && host_now_ns >= next_guest_deadline_ns) {
        out_decision->action = TK_PRESENT_YIELD_GUEST_DEADLINE;
        out_decision->next_wakeup_ns = next_guest_deadline_ns;
        return;
    }

    uint64_t time_to_guest_ns = (next_guest_deadline_ns > host_now_ns)
                              ? (next_guest_deadline_ns - host_now_ns) : UINT64_MAX;
    uint64_t reserve_ns = sched->cfg.guest_deadline_reserve_ns;
    if (sched->telemetry.avg_gpu_cost_ns > reserve_ns) {
        reserve_ns = sched->telemetry.avg_gpu_cost_ns;
    }

    /* 3. Policy: TK_POLICY_ORIGINAL (native guest frames only). */
    if (sched->cfg.policy == TK_POLICY_ORIGINAL) {
        if (!sched->has_curr_native || !sched->has_unpresented_native) {
            out_decision->action = TK_PRESENT_IDLE;
            return;
        }
        if (!gpu_fence_ready || sched->telemetry.queue_depth >= sched->cfg.max_queue_depth) {
            out_decision->action = TK_PRESENT_WAIT_GPU_FENCE;
            return;
        }
        uint64_t jid = tk_scheduler_enqueue_job(sched, host_now_ns, sched->curr_guest_ts_ns, true);
        sched->has_unpresented_native = false;
        tk_scheduler_record_present(sched, host_now_ns, sched->curr_guest_ts_ns, false);
        out_decision->action          = TK_PRESENT_NATIVE_FRAME;
        out_decision->job_id          = jid;
        out_decision->sample_guest_ns = sched->curr_guest_ts_ns;
        out_decision->estimated_alpha = 1.0;
        return;
    }

    /* 4. Policy: TK_POLICY_UNCAPPED (no numeric ceiling; never spins on same timestamp). */
    if (sched->cfg.policy == TK_POLICY_UNCAPPED) {
        /* Never spin on identical (or backward) timestamps. */
        if (sched->has_presented_once && host_now_ns <= sched->last_present_host_ns) {
            out_decision->action = TK_PRESENT_IDLE;
            out_decision->next_wakeup_ns = host_now_ns + 1u;
            return;
        }
        if (!sched->has_curr_native) {
            out_decision->action = TK_PRESENT_IDLE;
            return;
        }

        uint64_t sample_guest_ns = sched->curr_guest_ts_ns;
        double alpha = 1.0;
        bool has_pair = tk_scheduler_compute_sample_time(sched, host_now_ns, &sample_guest_ns, &alpha);

        /* If no bracketing pair yet, present initial native frame once. */
        if (!has_pair) {
            if (!sched->has_unpresented_native) {
                out_decision->action = TK_PRESENT_IDLE;
                return;
            }
            if (!gpu_fence_ready || sched->telemetry.queue_depth >= sched->cfg.max_queue_depth) {
                out_decision->action = TK_PRESENT_WAIT_GPU_FENCE;
                return;
            }
            uint64_t jid = tk_scheduler_enqueue_job(sched, host_now_ns, sched->curr_guest_ts_ns, true);
            sched->has_unpresented_native = false;
            tk_scheduler_record_present(sched, host_now_ns, sched->curr_guest_ts_ns, false);
            out_decision->action          = TK_PRESENT_NATIVE_FRAME;
            out_decision->job_id          = jid;
            out_decision->sample_guest_ns = sched->curr_guest_ts_ns;
            out_decision->estimated_alpha = 1.0;
            return;
        }

        /* Avoid spinning when already clamped at curr_guest_ts_ns with no new guest frame. */
        if (sched->has_sampled_guest && sample_guest_ns == sched->last_sampled_guest_ns &&
            !sched->has_unpresented_native) {
            out_decision->action = TK_PRESENT_IDLE;
            return;
        }

        /* Protect imminent guest VBlank deadline:
         * - Inside the normal guard window: yield cleanly to the guest VBlank.
         * - Outside the guard window but inside avg_gpu_cost_ns: GPU is
         *   overloaded, so drop this optional sample before delaying guest/audio. */
        if (time_to_guest_ns <= sched->cfg.guest_deadline_reserve_ns) {
            out_decision->action = TK_PRESENT_YIELD_GUEST_DEADLINE;
            out_decision->next_wakeup_ns = next_guest_deadline_ns;
            return;
        }
        if (time_to_guest_ns <= reserve_ns) {
            sched->telemetry.dropped_samples += 1u;
            out_decision->action = TK_PRESENT_DROPPED_OVERLOAD;
            out_decision->next_wakeup_ns = next_guest_deadline_ns;
            return;
        }

        /* Under GPU overload (fence busy or queue saturated): drop stale/superseded
         * optional samples instead of blocking the guest timeline. */
        if (!gpu_fence_ready || sched->telemetry.queue_depth >= sched->cfg.max_queue_depth) {
            uint32_t freed = tk_scheduler_purge_stale_optional(sched, host_now_ns, true);
            out_decision->dropped_stale_jobs += freed;
            if (!gpu_fence_ready || sched->telemetry.queue_depth >= sched->cfg.max_queue_depth) {
                if (time_to_guest_ns <= reserve_ns * 2u || !gpu_fence_ready) {
                    sched->telemetry.dropped_samples += 1u;
                    out_decision->action = TK_PRESENT_DROPPED_OVERLOAD;
                } else {
                    out_decision->action = TK_PRESENT_WAIT_GPU_FENCE;
                }
                return;
            }
        }

        uint64_t jid = tk_scheduler_enqueue_job(sched, host_now_ns, sample_guest_ns, false);
        sched->has_unpresented_native = false;
        tk_scheduler_record_present(sched, host_now_ns, sample_guest_ns, true);
        out_decision->action          = TK_PRESENT_INTERPOLATED_SAMPLE;
        out_decision->job_id          = jid;
        out_decision->sample_guest_ns = sample_guest_ns;
        out_decision->estimated_alpha = alpha;
        out_decision->next_wakeup_ns  = host_now_ns + 1u;
        return;
    }

    /* 5. TK_POLICY_FIXED_CAP. */
    if (!sched->has_curr_native) {
        out_decision->action = TK_PRESENT_IDLE;
        return;
    }
    if (!sched->cap_armed) {
        sched->next_cap_host_ns  = host_now_ns;
        sched->next_cap_host_rem = 0u;
        sched->cap_armed         = true;
    }
    if (host_now_ns < sched->next_cap_host_ns) {
        out_decision->action = TK_PRESENT_IDLE;
        out_decision->next_wakeup_ns =
            tk_min_wakeup_ns(sched->next_cap_host_ns, next_guest_deadline_ns);
        return;
    }

    if (time_to_guest_ns <= sched->cfg.guest_deadline_reserve_ns) {
        out_decision->action = TK_PRESENT_YIELD_GUEST_DEADLINE;
        out_decision->next_wakeup_ns = next_guest_deadline_ns;
        return;
    }
    if (time_to_guest_ns <= reserve_ns) {
        /* GPU cost exceeds remaining time outside normal guard window: overload drop. */
        tk_scheduler_advance_cap_past(sched, host_now_ns);
        sched->telemetry.dropped_samples += 1u;
        out_decision->action = TK_PRESENT_DROPPED_OVERLOAD;
        out_decision->next_wakeup_ns = next_guest_deadline_ns;
        return;
    }

    /* Advance cap grid cleanly past host_now_ns (no burst on lag, O(1) after sleep). */
    tk_scheduler_advance_cap_past(sched, host_now_ns);

    uint64_t sample_guest_ns = sched->curr_guest_ts_ns;
    double alpha = 1.0;
    bool has_pair = tk_scheduler_compute_sample_time(sched, host_now_ns, &sample_guest_ns, &alpha);

    if (gpu_fence_ready && sched->telemetry.queue_depth >= sched->cfg.max_queue_depth) {
        uint32_t freed = tk_scheduler_purge_stale_optional(sched, host_now_ns, true);
        out_decision->dropped_stale_jobs += freed;
    }

    if (!gpu_fence_ready || sched->telemetry.queue_depth >= sched->cfg.max_queue_depth) {
        sched->telemetry.dropped_samples += 1u;
        out_decision->action = TK_PRESENT_DROPPED_OVERLOAD;
        out_decision->next_wakeup_ns =
            tk_min_wakeup_ns(sched->next_cap_host_ns, next_guest_deadline_ns);
        return;
    }

    if (has_pair) {
        uint64_t jid = tk_scheduler_enqueue_job(sched, host_now_ns, sample_guest_ns, false);
        sched->has_unpresented_native = false;
        tk_scheduler_record_present(sched, host_now_ns, sample_guest_ns, true);
        out_decision->action          = TK_PRESENT_INTERPOLATED_SAMPLE;
        out_decision->job_id          = jid;
        out_decision->sample_guest_ns = sample_guest_ns;
        out_decision->estimated_alpha = alpha;
    } else {
        uint64_t jid = tk_scheduler_enqueue_job(sched, host_now_ns, sched->curr_guest_ts_ns, true);
        sched->has_unpresented_native = false;
        tk_scheduler_record_present(sched, host_now_ns, sched->curr_guest_ts_ns, false);
        out_decision->action          = TK_PRESENT_NATIVE_FRAME;
        out_decision->job_id          = jid;
        out_decision->sample_guest_ns = sched->curr_guest_ts_ns;
        out_decision->estimated_alpha = 1.0;
    }
    out_decision->next_wakeup_ns =
        tk_min_wakeup_ns(sched->next_cap_host_ns, next_guest_deadline_ns);
}

static int tk_u64_cmp(const void *a, const void *b) {
    uint64_t va = *(const uint64_t *)a;
    uint64_t vb = *(const uint64_t *)b;
    return (va > vb) - (va < vb);
}

static uint64_t tk_percentile_sorted(const uint64_t *sorted, uint32_t n, uint32_t pct) {
    if (n == 0u) return 0u;
    uint32_t idx = (uint32_t)(((uint64_t)(n - 1u) * (uint64_t)pct + 50u) / 100u);
    if (idx >= n) idx = n - 1u;
    return sorted[idx];
}

bool tk_present_scheduler_get_percentiles(const TkPresentScheduler *sched,
                                          TkFrameTimePercentiles *out) {
    if (!sched || !out) return false;
    memset(out, 0, sizeof(*out));
    uint32_t n = sched->hist_count;
    if (n == 0u) return false;

    uint64_t sorted[TK_PRESENT_HIST_CAP];
    uint64_t sum = 0u;
    for (uint32_t i = 0u; i < n; ++i) {
        sorted[i] = sched->hist_ns[i];
        sum += sorted[i];
    }
    qsort(sorted, n, sizeof(uint64_t), tk_u64_cmp);

    out->sample_count = n;
    out->min_ns       = sorted[0];
    out->p50_ns       = tk_percentile_sorted(sorted, n, 50u);
    out->p95_ns       = tk_percentile_sorted(sorted, n, 95u);
    out->p99_ns       = tk_percentile_sorted(sorted, n, 99u);
    out->max_ns       = sorted[n - 1u];
    out->mean_ns      = sum / n;
    out->measured_fps = (out->mean_ns > 0u) ? (1e9 / (double)out->mean_ns) : 0.0;
    return true;
}

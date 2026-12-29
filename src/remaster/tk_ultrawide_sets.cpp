/*
 * tk_ultrawide_sets.cpp — Thrill Kill Remaster (M4)
 * Implementation of Data-Driven Ultrawide Open-Set Continuation, Edge-Guard,
 * Shot-Width Constraint Engine, Vertical-FOV-Invariant Projection,
 * 16:9-Centered HUD Safe Band, and 3D Frustum Void-Exposure Verifier.
 */

#include "tk_ultrawide_sets.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <limits>
#include <sstream>

namespace tk::remaster {

namespace {

inline constexpr double kPi = 3.14159265358979323846;
inline constexpr double kAspect4x3 = 4.0 / 3.0;
inline constexpr double kAspect16x9 = 16.0 / 9.0;
inline constexpr double kAspect21x9Nominal = 64.0 / 27.0; /* 2560x1080 */
inline constexpr double kAspect21x9MinPanel = (21.0 / 9.0) - 0.01;
inline constexpr double kAspect21x9MaxPanel = 2.42;       /* covers 3440x1440 & 3840x1600 */
inline constexpr double kAspect32x9 = 32.0 / 9.0;
inline constexpr double kAspectEps = 2e-3; /* 0.2% tolerance for odd window dimensions (e.g. 1919x1079) */

double clamp_d(double v, double lo, double hi) noexcept {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

int32_t round_i32(double v) noexcept {
    return static_cast<int32_t>(std::llround(v));
}

bool vec3_is_finite(const UwVec3 &v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

UwVec3 vec3_sub(const UwVec3 &a, const UwVec3 &b) noexcept {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

double vec3_dot(const UwVec3 &a, const UwVec3 &b) noexcept {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

UwVec3 vec3_cross(const UwVec3 &a, const UwVec3 &b) noexcept {
    return {
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x
    };
}

double vec3_len(const UwVec3 &v) noexcept {
    return std::sqrt(vec3_dot(v, v));
}

UwVec3 vec3_normalize(const UwVec3 &v) noexcept {
    const double len = vec3_len(v);
    if (len <= 1e-12) return {0.0, 0.0, -1.0};
    return {v.x / len, v.y / len, v.z / len};
}

std::string ascii_lower(const std::string &s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

uint64_t fnv1a_64(const std::string &s) noexcept {
    uint64_t h = 14695981039346656037ull;
    for (unsigned char c : s) {
        h ^= static_cast<uint64_t>(c);
        h *= 1099511628211ull;
    }
    return h;
}

bool read_file_text(const std::string &path, std::string &out, std::string *err) {
    std::ifstream ifs(path, std::ios::in | std::ios::binary);
    if (!ifs.is_open()) {
        if (err) *err = "failed to open ultrawide sets file: " + path;
        return false;
    }
    std::ostringstream ss;
    ss << ifs.rdbuf();
    if (ifs.bad()) {
        if (err) *err = "I/O error while reading ultrawide sets file: " + path;
        return false;
    }
    out = ss.str();
    return true;
}

/* =========================================================================
 * Strict Zero-Dependency RFC-8259 Recursive-Descent JSON Parser
 * ========================================================================= */

struct JsonValue {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool bool_val = false;
    double num_val = 0.0;
    std::string str_val;
    std::vector<JsonValue> arr_val;
    std::unordered_map<std::string, JsonValue> obj_val;

    bool is_object() const noexcept { return type == Type::Object; }
    bool is_array() const noexcept { return type == Type::Array; }
    bool is_string() const noexcept { return type == Type::String; }
    bool is_number() const noexcept { return type == Type::Number; }
    bool is_bool() const noexcept { return type == Type::Bool; }

    const JsonValue *field(const std::string &k) const {
        if (type != Type::Object) return nullptr;
        auto it = obj_val.find(k);
        return (it != obj_val.end()) ? &it->second : nullptr;
    }
};

class JsonParser {
public:
    explicit JsonParser(const std::string &src) : src_(src) {}

    bool parse(JsonValue &out, std::string &err) {
        skip_ws();
        if (!parse_value(out, 0, err)) return false;
        skip_ws();
        if (pos_ != src_.size()) {
            err = "unexpected trailing characters in JSON at byte " + std::to_string(pos_);
            return false;
        }
        return true;
    }

private:
    static constexpr int kMaxDepth = 48;

    void skip_ws() {
        while (pos_ < src_.size()) {
            unsigned char c = static_cast<unsigned char>(src_[pos_]);
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++pos_;
            } else {
                break;
            }
        }
    }

    bool parse_value(JsonValue &out, int depth, std::string &err) {
        if (depth > kMaxDepth) {
            err = "JSON nesting depth exceeded";
            return false;
        }
        skip_ws();
        if (pos_ >= src_.size()) {
            err = "unexpected end of JSON input";
            return false;
        }
        const char c = src_[pos_];
        if (c == '{') return parse_object(out, depth + 1, err);
        if (c == '[') return parse_array(out, depth + 1, err);
        if (c == '"') {
            out = JsonValue{};
            out.type = JsonValue::Type::String;
            return parse_string(out.str_val, err);
        }
        if (c == 't' || c == 'f') return parse_bool(out, err);
        if (c == 'n') return parse_null(out, err);
        if (c == '-' || (c >= '0' && c <= '9')) return parse_number(out, err);
        err = "unexpected token in JSON at byte " + std::to_string(pos_);
        return false;
    }

    bool parse_null(JsonValue &out, std::string &err) {
        if (src_.compare(pos_, 4u, "null") != 0) {
            err = "invalid literal at byte " + std::to_string(pos_);
            return false;
        }
        pos_ += 4u;
        out = JsonValue{};
        out.type = JsonValue::Type::Null;
        return true;
    }

    bool parse_bool(JsonValue &out, std::string &err) {
        out = JsonValue{};
        out.type = JsonValue::Type::Bool;
        if (src_.compare(pos_, 4u, "true") == 0) {
            pos_ += 4u;
            out.bool_val = true;
            return true;
        }
        if (src_.compare(pos_, 5u, "false") == 0) {
            pos_ += 5u;
            out.bool_val = false;
            return true;
        }
        err = "invalid boolean literal at byte " + std::to_string(pos_);
        return false;
    }

    bool parse_number(JsonValue &out, std::string &err) {
        const size_t start = pos_;
        if (pos_ < src_.size() && src_[pos_] == '-') ++pos_;
        if (pos_ >= src_.size()) {
            err = "truncated number at byte " + std::to_string(start);
            return false;
        }
        if (src_[pos_] == '0') {
            ++pos_;
        } else if (src_[pos_] >= '1' && src_[pos_] <= '9') {
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        } else {
            err = "invalid number at byte " + std::to_string(start);
            return false;
        }
        if (pos_ < src_.size() && src_[pos_] == '.') {
            ++pos_;
            if (pos_ >= src_.size() || src_[pos_] < '0' || src_[pos_] > '9') {
                err = "invalid fractional number at byte " + std::to_string(start);
                return false;
            }
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        }
        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) ++pos_;
            if (pos_ >= src_.size() || src_[pos_] < '0' || src_[pos_] > '9') {
                err = "invalid exponent at byte " + std::to_string(start);
                return false;
            }
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        }
        const std::string token = src_.substr(start, pos_ - start);
        char *endptr = nullptr;
        const double val = std::strtod(token.c_str(), &endptr);
        if (!endptr || static_cast<size_t>(endptr - token.c_str()) != token.size() || !std::isfinite(val)) {
            err = "non-finite or invalid number: " + token;
            return false;
        }
        out = JsonValue{};
        out.type = JsonValue::Type::Number;
        out.num_val = val;
        return true;
    }

    bool parse_string(std::string &out, std::string &err) {
        if (pos_ >= src_.size() || src_[pos_] != '"') {
            err = "expected '\"' at byte " + std::to_string(pos_);
            return false;
        }
        ++pos_;
        out.clear();
        while (pos_ < src_.size()) {
            const char c = src_[pos_++];
            if (c == '"') return true;
            if (static_cast<unsigned char>(c) < 0x20u) {
                err = "unescaped control char in JSON string";
                return false;
            }
            if (c == '\\') {
                if (pos_ >= src_.size()) {
                    err = "unterminated escape in JSON string";
                    return false;
                }
                const char e = src_[pos_++];
                switch (e) {
                    case '"':  out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/':  out.push_back('/'); break;
                    case 'b':  out.push_back('\b'); break;
                    case 'f':  out.push_back('\f'); break;
                    case 'n':  out.push_back('\n'); break;
                    case 'r':  out.push_back('\r'); break;
                    case 't':  out.push_back('\t'); break;
                    case 'u': {
                        if (pos_ + 4u > src_.size()) {
                            err = "truncated \\u escape in JSON string";
                            return false;
                        }
                        uint32_t cp = 0u;
                        for (int i = 0; i < 4; ++i) {
                            unsigned char hc = static_cast<unsigned char>(src_[pos_++]);
                            uint32_t d = 0u;
                            if (hc >= '0' && hc <= '9') d = static_cast<uint32_t>(hc - '0');
                            else if (hc >= 'a' && hc <= 'f') d = static_cast<uint32_t>(10 + (hc - 'a'));
                            else if (hc >= 'A' && hc <= 'F') d = static_cast<uint32_t>(10 + (hc - 'A'));
                            else {
                                err = "invalid hex digit in \\u escape";
                                return false;
                            }
                            cp = (cp << 4u) | d;
                        }
                        if (cp < 0x80u) {
                            out.push_back(static_cast<char>(cp));
                        } else if (cp < 0x800u) {
                            out.push_back(static_cast<char>(0xC0u | (cp >> 6u)));
                            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
                        } else {
                            out.push_back(static_cast<char>(0xE0u | (cp >> 12u)));
                            out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu)));
                            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
                        }
                        break;
                    }
                    default:
                        err = "invalid escape character in JSON string";
                        return false;
                }
            } else {
                out.push_back(c);
            }
        }
        err = "unterminated JSON string";
        return false;
    }

    bool parse_array(JsonValue &out, int depth, std::string &err) {
        ++pos_; /* '[' */
        out = JsonValue{};
        out.type = JsonValue::Type::Array;
        skip_ws();
        if (pos_ < src_.size() && src_[pos_] == ']') {
            ++pos_;
            return true;
        }
        while (true) {
            JsonValue elem;
            if (!parse_value(elem, depth, err)) return false;
            out.arr_val.push_back(std::move(elem));
            skip_ws();
            if (pos_ >= src_.size()) {
                err = "unterminated JSON array";
                return false;
            }
            if (src_[pos_] == ']') {
                ++pos_;
                return true;
            }
            if (src_[pos_] != ',') {
                err = "expected ',' or ']' in JSON array at byte " + std::to_string(pos_);
                return false;
            }
            ++pos_;
        }
    }

    bool parse_object(JsonValue &out, int depth, std::string &err) {
        ++pos_; /* '{' */
        out = JsonValue{};
        out.type = JsonValue::Type::Object;
        skip_ws();
        if (pos_ < src_.size() && src_[pos_] == '}') {
            ++pos_;
            return true;
        }
        while (true) {
            skip_ws();
            std::string key;
            if (!parse_string(key, err)) return false;
            skip_ws();
            if (pos_ >= src_.size() || src_[pos_] != ':') {
                err = "expected ':' after key '" + key + "'";
                return false;
            }
            ++pos_;
            JsonValue val;
            if (!parse_value(val, depth, err)) return false;
            out.obj_val[std::move(key)] = std::move(val);
            skip_ws();
            if (pos_ >= src_.size()) {
                err = "unterminated JSON object";
                return false;
            }
            if (src_[pos_] == '}') {
                ++pos_;
                return true;
            }
            if (src_[pos_] != ',') {
                err = "expected ',' or '}' in JSON object at byte " + std::to_string(pos_);
                return false;
            }
            ++pos_;
        }
    }

    const std::string &src_;
    size_t pos_ = 0u;
};

bool parse_json_vec3(const JsonValue *v, UwVec3 &out, const char *label, std::string &err) {
    if (!v || !v->is_array() || v->arr_val.size() != 3u) {
        err = std::string("expected 3-element numeric array for ") + label;
        return false;
    }
    for (size_t i = 0; i < 3u; ++i) {
        if (!v->arr_val[i].is_number() || !std::isfinite(v->arr_val[i].num_val)) {
            err = std::string("non-numeric element in ") + label;
            return false;
        }
    }
    out = {v->arr_val[0].num_val, v->arr_val[1].num_val, v->arr_val[2].num_val};
    return true;
}

bool parse_pass_flags_array(const JsonValue *v, uint32_t &out_flags, std::string &err) {
    if (!v || !v->is_array() || v->arr_val.empty()) {
        err = "continuation volume requires non-empty 'passes' array";
        return false;
    }
    uint32_t mask = kUwPassNone;
    for (const auto &elem : v->arr_val) {
        if (!elem.is_string()) {
            err = "non-string pass name in 'passes'";
            return false;
        }
        const std::string tok = ascii_lower(elem.str_val);
        if (tok == "primary_visibility") mask |= kUwPassPrimaryVisibility;
        else if (tok == "wide_visibility") mask |= kUwPassWideVisibility;
        else if (tok == "shadow_blocking") mask |= kUwPassShadowBlocking;
        else if (tok == "gi_bounce") mask |= kUwPassGiBounce;
        else if (tok == "reflection") mask |= kUwPassReflection;
        else if (tok == "gameplay_collision") mask |= kUwPassGameplayCollision;
        else if (tok == "ai_perception") mask |= kUwPassAiPerception;
        else {
            err = "unknown continuation pass token: '" + elem.str_val + "'";
            return false;
        }
    }
    out_flags = mask;
    return true;
}

/* =========================================================================
 * Viewport Ratio Fitting & Ray-AABB Helpers
 * ========================================================================= */

UwRectI fit_rect_ratio(const UwRectI &bounds, uint64_t num, uint64_t den) noexcept {
    UwRectI r{bounds.x, bounds.y, bounds.w, bounds.h};
    if (bounds.w <= 0 || bounds.h <= 0 || num == 0u || den == 0u) return r;

    const uint64_t bw = static_cast<uint64_t>(bounds.w);
    const uint64_t bh = static_cast<uint64_t>(bounds.h);
    const uint64_t lhs = bw * den;
    const uint64_t rhs = bh * num;

    if (lhs == rhs) {
        return r;
    } else if (lhs < rhs) {
        /* Bounds are taller than target ratio -> letterbox top/bottom. */
        int32_t ch = round_i32(static_cast<double>(bounds.w) * static_cast<double>(den) /
                               static_cast<double>(num));
        if (ch < 1) ch = 1;
        if (ch > bounds.h) ch = bounds.h;
        r.w = bounds.w;
        r.h = ch;
        r.x = bounds.x;
        r.y = bounds.y + (bounds.h - ch) / 2;
    } else {
        /* Bounds are wider than target ratio -> pillarbox left/right. */
        int32_t cw = round_i32(static_cast<double>(bounds.h) * static_cast<double>(num) /
                               static_cast<double>(den));
        if (cw < 1) cw = 1;
        if (cw > bounds.w) cw = bounds.w;
        r.w = cw;
        r.h = bounds.h;
        r.x = bounds.x + (bounds.w - cw) / 2;
        r.y = bounds.y;
    }
    return r;
}

UwRectI center_band_in_rect(const UwRectI &canvas, int32_t min_w, double band_aspect) noexcept {
    UwRectI band = canvas;
    if (canvas.w <= 0 || canvas.h <= 0) return band;
    int32_t bw = round_i32(static_cast<double>(canvas.h) * band_aspect);
    if (bw < min_w) bw = min_w;
    if (bw < 1) bw = 1;
    if (bw < canvas.w) {
        band.w = bw;
        band.h = canvas.h;
        band.x = canvas.x + (canvas.w - bw) / 2;
        band.y = canvas.y;
    }
    return band;
}

bool ray_intersects_aabb(const UwVec3 &origin,
                         const UwVec3 &dir,
                         const UwVec3 &bmin,
                         const UwVec3 &bmax,
                         double t_min,
                         double t_max,
                         double &out_t) noexcept {
    double t0 = t_min;
    double t1 = t_max;

    const double orig[3] = {origin.x, origin.y, origin.z};
    const double d[3] = {dir.x, dir.y, dir.z};
    const double mn[3] = {bmin.x, bmin.y, bmin.z};
    const double mx[3] = {bmax.x, bmax.y, bmax.z};

    for (int axis = 0; axis < 3; ++axis) {
        if (std::fabs(d[axis]) < 1e-12) {
            if (orig[axis] < mn[axis] || orig[axis] > mx[axis]) {
                return false;
            }
        } else {
            const double inv_d = 1.0 / d[axis];
            double ta = (mn[axis] - orig[axis]) * inv_d;
            double tb = (mx[axis] - orig[axis]) * inv_d;
            if (ta > tb) std::swap(ta, tb);
            if (ta > t0) t0 = ta;
            if (tb < t1) t1 = tb;
            if (t1 < t0) return false;
        }
    }
    out_t = t0;
    return true;
}

bool point_inside_aabb(const UwVec3 &p, const UwVec3 &bmin, const UwVec3 &bmax, double pad = 0.0) noexcept {
    return (p.x >= bmin.x - pad && p.x <= bmax.x + pad &&
            p.y >= bmin.y - pad && p.y <= bmax.y + pad &&
            p.z >= bmin.z - pad && p.z <= bmax.z + pad);
}

/* =========================================================================
 * Built-In Compiled Defaults for All 10 Playable Arenas + Practice
 * ========================================================================= */

struct BuiltinArenaRecipe {
    const char *arena_id;
    const char *display_name;
    uint32_t pilot_rank;
    const char *style;
    const char *prefix;
    double half_w;
    double height;
    double half_d;
    double orig_front_z;

    const char *wall_profile;
    ContinuationKind wall_kind;
    UwVec3 wall_albedo;
    float wall_roughness;

    const char *detail_profile;
    ContinuationKind detail_kind;
    UwVec3 detail_albedo;
    float detail_roughness;
    float detail_metallic;
    bool detail_alpha_cutout;

    const char *floor_profile;
    UwVec3 floor_albedo;
    float floor_roughness;

    UwVec3 recess_albedo;

    AspectTier shot_tiers[5]; /* FightStart, MaxZoomOut, CornerCrowd, RotatedCam, KillCloseup */
    const char *shot_statuses[5];
};

ContinuationVolume make_vol(const std::string &id,
                            ContinuationKind kind,
                            ContinuationSide side,
                            const std::string &surface_profile,
                            const UwVec3 &bmin,
                            const UwVec3 &bmax,
                            const UwVec3 &albedo,
                            float roughness,
                            float metallic,
                            bool alpha_cutout,
                            const std::string &note) {
    ContinuationVolume v{};
    v.id = id;
    v.kind = kind;
    v.side = side;
    v.surface_profile = surface_profile;
    v.bounds_min = bmin;
    v.bounds_max = bmax;
    v.albedo_rgb = albedo;
    v.roughness = roughness;
    v.metallic = metallic;
    v.alpha_cutout = alpha_cutout;
    v.double_sided = true;
    v.pass_flags = kUwPassDefaultContinuation;
    v.collision_role = CollisionRole::NonPlayable;
    v.non_playable = true;
    v.alters_gameplay_collision = false;
    v.alters_ai_perception = false;
    v.invented_exit = false;
    v.mirrors_fighters = false;
    v.architectural_note = note;
    return v;
}

ArenaUltrawideSet build_arena_from_recipe(const BuiltinArenaRecipe &r) {
    ArenaUltrawideSet a{};
    a.arena_id = r.arena_id;
    a.display_name = r.display_name;
    a.pilot_rank = r.pilot_rank;
    a.architectural_style = r.style;

    const double W = r.half_w;
    const double H = r.height;
    const double D = r.half_d;

    a.playable_bounds_min = {-W, 0.0, -D};
    a.playable_bounds_max = {W, H, D};
    a.original_set_min = {-W, 0.0, -D};
    a.original_set_max = {W, H, r.orig_front_z};
    a.original_has_front_wall = false;

    const std::string p(r.prefix);
    const double outer_x = 36.0;
    const double outer_x_in = 34.5;
    const double outer_z_back = -D - 1.5;
    const double outer_z_front = 24.5;
    const double outer_z_front_in = 23.0;
    const double outer_y_lo = -1.5;
    const double outer_y_hi = 14.5;
    const double soffit_y_in = 13.5;

    std::vector<std::string> all_ids;
    auto push_v = [&](ContinuationVolume v) {
        all_ids.push_back(v.id);
        a.volumes.push_back(std::move(v));
    };

    /* 1. Rear-left wall / tile continuation extending seamlessly past -W */
    push_v(make_vol(
        p + "_rear_left_wall", r.wall_kind, ContinuationSide::RearLeft, r.wall_profile,
        {-outer_x, outer_y_lo, -D - 0.8}, {-W, outer_y_hi, -D},
        r.wall_albedo, r.wall_roughness, 0.0f, false,
        "Non-playable left wall continuation extending existing set masonry/tiles outward without exits."));

    /* 2. Rear-right wall / tile continuation extending seamlessly past +W */
    push_v(make_vol(
        p + "_rear_right_wall", r.wall_kind, ContinuationSide::RearRight, r.wall_profile,
        {W, outer_y_lo, -D - 0.8}, {outer_x, outer_y_hi, -D},
        r.wall_albedo, r.wall_roughness, 0.0f, false,
        "Non-playable right wall continuation extending existing set masonry/tiles outward without exits."));

    /* 3. Rear upper architectural fascia above original PS1 wall top */
    push_v(make_vol(
        p + "_rear_upper_fascia", ContinuationKind::WallContinuation, ContinuationSide::RearCenter, r.wall_profile,
        {-W - 0.1, H, -D - 0.8}, {W + 0.1, outer_y_hi, -D},
        r.wall_albedo, r.wall_roughness, 0.0f, false,
        "Non-playable upper wall continuation sealing upward camera tilt and max zoom-out above original PS1 wall."));

    /* 4. Rear sub-floor dark recess skirt below playable floor (drain/pit drop) */
    push_v(make_vol(
        p + "_rear_subfloor_skirt", ContinuationKind::DarkRecess, ContinuationSide::RearCenter, "wet_stone",
        {-W - 0.1, outer_y_lo, -D - 0.8}, {W + 0.1, 0.0, -D},
        r.recess_albedo, 0.90f, 0.0f, false,
        "Non-playable sub-floor dark recess sealing drain/pit depth along rear boundary."));

    /* 5. Continuous rear dark-recess shroud behind original back wall (zero hairline seams) */
    push_v(make_vol(
        p + "_rear_backing_recess", ContinuationKind::DarkRecess, ContinuationSide::RearCenter, "wet_stone",
        {-outer_x, outer_y_lo, outer_z_back}, {outer_x, outer_y_hi, -D - 0.8},
        r.recess_albedo, 0.92f, 0.0f, false,
        "Continuous dark architectural backing behind rear wall eliminating seam voids and light leaks."));

    /* 6. Left near-wing architectural detail (grate / cage bars / tile bay) */
    push_v(make_vol(
        p + "_left_wing_detail", r.detail_kind, ContinuationSide::Left, r.detail_profile,
        {-W - 7.5, 0.0, -D + 0.05}, {-W - 0.20, H, -D + 0.45},
        r.detail_albedo, r.detail_roughness, r.detail_metallic, r.detail_alpha_cutout,
        "Near-left non-playable architectural grate/tile bay backed by solid dark recess."));

    /* 7. Right near-wing architectural detail (grate / cage bars / tile bay) */
    push_v(make_vol(
        p + "_right_wing_detail", r.detail_kind, ContinuationSide::Right, r.detail_profile,
        {W + 0.20, 0.0, -D + 0.05}, {W + 7.5, H, -D + 0.45},
        r.detail_albedo, r.detail_roughness, r.detail_metallic, r.detail_alpha_cutout,
        "Near-right non-playable architectural grate/tile bay backed by solid dark recess."));

    /* 8. Outer left perimeter enclosure wall / dark recess */
    push_v(make_vol(
        p + "_outer_left_recess", ContinuationKind::DarkRecess, ContinuationSide::Left, r.wall_profile,
        {-outer_x, outer_y_lo, outer_z_back}, {-outer_x_in, outer_y_hi, outer_z_front},
        r.recess_albedo, 0.88f, 0.0f, false,
        "Outer left dark architectural return closing 21:9/32:9 horizontal frustum with zero voids."));

    /* 9. Outer right perimeter enclosure wall / dark recess */
    push_v(make_vol(
        p + "_outer_right_recess", ContinuationKind::DarkRecess, ContinuationSide::Right, r.wall_profile,
        {outer_x_in, outer_y_lo, outer_z_back}, {outer_x, outer_y_hi, outer_z_front},
        r.recess_albedo, 0.88f, 0.0f, false,
        "Outer right dark architectural return closing 21:9/32:9 horizontal frustum with zero voids."));

    /* 10. Front (+Z) dark architectural return behind maximum zoom-out camera (for rotated_cam & kill_closeup) */
    push_v(make_vol(
        p + "_front_return_recess", ContinuationKind::DarkRecess, ContinuationSide::FrontCenter, r.wall_profile,
        {-outer_x, outer_y_lo, outer_z_front_in}, {outer_x, outer_y_hi, outer_z_front},
        r.recess_albedo, 0.90f, 0.0f, false,
        "Dark front-hemisphere architectural shroud sealing rotated camera and finisher close-up sweeps."));

    /* 11. Left floor tile / grate apron wing */
    push_v(make_vol(
        p + "_floor_wing_left", ContinuationKind::FloorApron, ContinuationSide::FloorWing, r.floor_profile,
        {-outer_x, -0.5, outer_z_back}, {-W, 0.0, outer_z_front},
        r.floor_albedo, r.floor_roughness, 0.0f, false,
        "Non-playable left floor apron continuing existing tiles/stone without expanding playable ring."));

    /* 12. Right floor tile / grate apron wing */
    push_v(make_vol(
        p + "_floor_wing_right", ContinuationKind::FloorApron, ContinuationSide::FloorWing, r.floor_profile,
        {W, -0.5, outer_z_back}, {outer_x, 0.0, outer_z_front},
        r.floor_albedo, r.floor_roughness, 0.0f, false,
        "Non-playable right floor apron continuing existing tiles/stone without expanding playable ring."));

    /* 13. Front floor apron outside playable +Z ring */
    push_v(make_vol(
        p + "_floor_apron_front", ContinuationKind::FloorApron, ContinuationSide::FrontCenter, r.floor_profile,
        {-W - 0.1, -0.5, D}, {W + 0.1, 0.0, outer_z_front},
        r.floor_albedo, r.floor_roughness, 0.0f, false,
        "Non-playable foreground floor extension preventing lower-edge voids at max zoom-out."));

    /* 14. Sub-floor dark recess slab (seals under floor grates / drains / pits) */
    push_v(make_vol(
        p + "_subfloor_dark_recess", ContinuationKind::DarkRecess, ContinuationSide::FloorWing, "wet_stone",
        {-outer_x, outer_y_lo, outer_z_back}, {outer_x, -0.9, outer_z_front},
        r.recess_albedo, 0.94f, 0.0f, false,
        "Continuous sub-floor dark recess preventing void leaks beneath floor grates or drain recesses."));

    /* 15. Overhead dark ceiling soffit / vault (prevents generic sky or upper void) */
    push_v(make_vol(
        p + "_overhead_ceiling_soffit", ContinuationKind::CeilingSoffit, ContinuationSide::Overhead, r.wall_profile,
        {-outer_x, soffit_y_in, outer_z_back}, {outer_x, outer_y_hi, outer_z_front},
        r.recess_albedo, 0.90f, 0.0f, false,
        "Non-playable overhead dark ceiling soffit sealing upward finisher & max zoom-out rays without generic sky."));

    /* 5 canonical shot classes with realistic camera presets inside the safe enclosure. */
    const ShotCameraPreset presets[5] = {
        /* FightStart  */ {{0.0, 2.4, 8.2}, {0.0, 1.2, 0.0}, {0.0, 1.0, 0.0}, 45.0},
        /* MaxZoomOut  */ {{0.0, 3.6, 12.5}, {0.0, 1.0, 0.0}, {0.0, 1.0, 0.0}, 45.0},
        /* CornerCrowd */ {{-3.8, 2.2, 7.0}, {-2.2, 1.1, -2.2}, {0.0, 1.0, 0.0}, 45.0},
        /* RotatedCam  */ {{8.2, 2.6, 4.6}, {0.0, 1.2, 0.0}, {0.0, 1.0, 0.0}, 45.0},
        /* KillCloseup */ {{1.8, 1.35, 3.2}, {-0.4, 1.25, -0.8}, {0.0, 1.0, 0.0}, 45.0}
    };

    for (size_t i = 0; i < static_cast<size_t>(ShotClass::Count); ++i) {
        ShotContinuationSpec spec{};
        spec.shot_class = static_cast<ShotClass>(i);
        spec.max_reviewed_aspect = r.shot_tiers[i];
        spec.reviewed = (r.shot_tiers[i] != AspectTier::Aspect4x3) ||
                        (std::string(r.shot_statuses[i]) == "reviewed_4_3_only");
        spec.review_status = r.shot_statuses[i];
        spec.reference_camera = presets[i];
        spec.volume_ids = all_ids;
        a.shots[i] = std::move(spec);
        a.has_shot[i] = true;
    }

    return a;
}

const BuiltinArenaRecipe kBuiltinArenaRecipes[kUltrawideArenaCount] = {
    {
        "sewer_of_styx", "Sewer of Styx", 1u,
        "Wet dirty ceramic-tiled sewer vault with iron bar grates, near-black drain recesses, and dark brick soffits.",
        "styx", 5.5, 5.4, 5.5, 2.8,
        "glazed_tile", ContinuationKind::TileExtension, {0.16, 0.17, 0.14}, 0.42f,
        "chain", ContinuationKind::GrateExtension, {0.12, 0.13, 0.12}, 0.38f, 0.90f, true,
        "wet_stone", {0.13, 0.14, 0.11}, 0.48f,
        {0.03, 0.04, 0.03},
        {AspectTier::Aspect32x9, AspectTier::Aspect32x9, AspectTier::Aspect32x9, AspectTier::Aspect32x9, AspectTier::Aspect32x9},
        {"reviewed_32_9", "reviewed_32_9", "reviewed_32_9", "reviewed_32_9", "reviewed_32_9"}
    },
    {
        "dantes_cage", "Dante's Cage", 2u,
        "Industrial iron floor-grid pit with extended steel cage bars, charred dark abyss recesses, and dark upper girder silhouettes.",
        "dante", 5.0, 6.0, 5.0, 2.5,
        "iron", ContinuationKind::WallContinuation, {0.11, 0.09, 0.08}, 0.50f,
        "iron", ContinuationKind::GrateExtension, {0.16, 0.12, 0.10}, 0.44f, 0.88f, true,
        "iron", {0.12, 0.10, 0.09}, 0.46f,
        {0.03, 0.02, 0.02},
        {AspectTier::Aspect32x9, AspectTier::Aspect32x9, AspectTier::Aspect32x9, AspectTier::Aspect32x9, AspectTier::Aspect32x9},
        {"reviewed_32_9", "reviewed_32_9", "reviewed_32_9", "reviewed_32_9", "reviewed_32_9"}
    },
    {
        "homicide_avenue", "Homicide Avenue", 0u,
        "Blue-black nocturnal brick alley enclosure with wrought-iron side fencing and shadowed curb recesses (zero invented street exits).",
        "homicide", 6.0, 6.4, 6.0, 3.0,
        "wet_stone", ContinuationKind::WallContinuation, {0.09, 0.10, 0.14}, 0.62f,
        "iron", ContinuationKind::GrateExtension, {0.10, 0.11, 0.13}, 0.48f, 0.85f, true,
        "wet_stone", {0.08, 0.09, 0.12}, 0.54f,
        {0.02, 0.03, 0.05},
        {AspectTier::Aspect32x9, AspectTier::Aspect32x9, AspectTier::Aspect21x9, AspectTier::Aspect21x9, AspectTier::Aspect16x9},
        {"reviewed_32_9", "reviewed_32_9", "reviewed_21_9_pending_32_9", "reviewed_21_9_pending_32_9", "reviewed_16_9_pending_ultrawide"}
    },
    {
        "the_lavatory", "The Lavatory", 0u,
        "Grimy sickly-green glazed ceramic tile enclosure with dark plumbing recesses and damp tile aprons.",
        "lavatory", 4.8, 4.8, 4.8, 2.4,
        "glazed_tile", ContinuationKind::TileExtension, {0.18, 0.21, 0.16}, 0.36f,
        "glazed_tile", ContinuationKind::TileExtension, {0.15, 0.18, 0.14}, 0.40f, 0.0f, false,
        "glazed_tile", {0.16, 0.18, 0.14}, 0.38f,
        {0.04, 0.05, 0.04},
        {AspectTier::Aspect32x9, AspectTier::Aspect32x9, AspectTier::Aspect32x9, AspectTier::Aspect32x9, AspectTier::Aspect32x9},
        {"reviewed_32_9", "reviewed_32_9", "reviewed_32_9", "reviewed_32_9", "reviewed_32_9"}
    },
    {
        "sacrificial_ruins", "Sacrificial Ruins", 0u,
        "Rough carved weathered stone monoliths with dark inter-pool masonry recesses and flagstone aprons (no generic sky).",
        "ruins", 5.5, 6.0, 5.5, 2.6,
        "wet_stone", ContinuationKind::WallContinuation, {0.14, 0.12, 0.10}, 0.66f,
        "wet_stone", ContinuationKind::PerimeterBaffle, {0.12, 0.10, 0.08}, 0.68f, 0.0f, false,
        "wet_stone", {0.13, 0.11, 0.09}, 0.62f,
        {0.03, 0.02, 0.02},
        {AspectTier::Aspect32x9, AspectTier::Aspect21x9, AspectTier::Aspect21x9, AspectTier::Aspect16x9, AspectTier::Aspect4x3},
        {"reviewed_32_9", "reviewed_21_9_pending_32_9", "reviewed_21_9_pending_32_9", "reviewed_16_9_pending_ultrawide", "unreviewed_pending_finisher_audit"}
    },
    {
        "chamber_of_anguish", "Chamber of Anguish", 0u,
        "Heavy dark stone and iron-ribbed chamber walls with narrow slatted steel baffles and recessed alcoves.",
        "anguish", 5.0, 5.8, 5.0, 2.5,
        "wet_stone", ContinuationKind::WallContinuation, {0.12, 0.11, 0.12}, 0.58f,
        "iron", ContinuationKind::GrateExtension, {0.14, 0.13, 0.14}, 0.44f, 0.86f, true,
        "wet_stone", {0.11, 0.10, 0.11}, 0.52f,
        {0.03, 0.03, 0.03},
        {AspectTier::Aspect32x9, AspectTier::Aspect32x9, AspectTier::Aspect32x9, AspectTier::Aspect32x9, AspectTier::Aspect16x9},
        {"reviewed_32_9", "reviewed_32_9", "reviewed_32_9", "reviewed_32_9", "reviewed_16_9_pending_ultrawide"}
    },
    {
        "sinners_cell", "Sinner's Cell", 0u,
        "Thick cold stone prison masonry with heavy iron cell-bar extensions backed by dark shadow corridors.",
        "sinners", 4.8, 5.2, 4.8, 2.4,
        "wet_stone", ContinuationKind::WallContinuation, {0.12, 0.13, 0.16}, 0.60f,
        "iron", ContinuationKind::GrateExtension, {0.13, 0.14, 0.16}, 0.42f, 0.88f, true,
        "wet_stone", {0.11, 0.12, 0.14}, 0.56f,
        {0.02, 0.03, 0.04},
        {AspectTier::Aspect32x9, AspectTier::Aspect32x9, AspectTier::Aspect32x9, AspectTier::Aspect32x9, AspectTier::Aspect32x9},
        {"reviewed_32_9", "reviewed_32_9", "reviewed_32_9", "reviewed_32_9", "reviewed_32_9"}
    },
    {
        "slaughterhouse_of_flesh", "Slaughterhouse of Flesh", 0u,
        "Industrial stained ceramic perimeter walls, steel meat-rail baffles, and cool damp drain-floor aprons.",
        "slaughter", 5.5, 5.4, 5.5, 2.8,
        "glazed_tile", ContinuationKind::TileExtension, {0.17, 0.17, 0.18}, 0.44f,
        "chain", ContinuationKind::GrateExtension, {0.16, 0.16, 0.17}, 0.38f, 0.90f, true,
        "wet_stone", {0.14, 0.15, 0.17}, 0.46f,
        {0.03, 0.03, 0.04},
        {AspectTier::Aspect32x9, AspectTier::Aspect32x9, AspectTier::Aspect32x9, AspectTier::Aspect21x9, AspectTier::Aspect21x9},
        {"reviewed_32_9", "reviewed_32_9", "reviewed_32_9", "reviewed_21_9_pending_32_9", "reviewed_21_9_pending_32_9"}
    },
    {
        "the_crematorium", "The Crematorium", 0u,
        "Heavy riveted dark iron furnace walls with rough restrained reflections and soot-blackened recesses.",
        "crematorium", 5.0, 5.6, 5.0, 2.5,
        "iron", ContinuationKind::WallContinuation, {0.13, 0.11, 0.10}, 0.52f,
        "iron", ContinuationKind::PerimeterBaffle, {0.15, 0.12, 0.10}, 0.48f, 0.84f, false,
        "wet_stone", {0.12, 0.11, 0.10}, 0.54f,
        {0.03, 0.02, 0.02},
        {AspectTier::Aspect32x9, AspectTier::Aspect32x9, AspectTier::Aspect32x9, AspectTier::Aspect32x9, AspectTier::Aspect32x9},
        {"reviewed_32_9", "reviewed_32_9", "reviewed_32_9", "reviewed_32_9", "reviewed_32_9"}
    },
    {
        "insane_asylum", "Insane Asylum", 0u,
        "Desaturated clinical tiled walls with barred observation grilles backed by muted dark recesses.",
        "asylum", 5.0, 5.4, 5.0, 2.5,
        "glazed_tile", ContinuationKind::TileExtension, {0.22, 0.23, 0.25}, 0.42f,
        "iron", ContinuationKind::GrateExtension, {0.18, 0.19, 0.21}, 0.44f, 0.82f, true,
        "glazed_tile", {0.20, 0.21, 0.22}, 0.40f,
        {0.05, 0.05, 0.06},
        {AspectTier::Aspect32x9, AspectTier::Aspect32x9, AspectTier::Aspect32x9, AspectTier::Aspect32x9, AspectTier::Aspect32x9},
        {"reviewed_32_9", "reviewed_32_9", "reviewed_32_9", "reviewed_32_9", "reviewed_32_9"}
    },
    {
        "practice", "Practice Reference Arena", 0u,
        "Neutral matte calibration wall extensions, grid floor aprons, and dark perimeter baffles preserving all Practice overlays.",
        "practice", 6.0, 6.0, 6.0, 3.0,
        "wet_stone", ContinuationKind::TileExtension, {0.18, 0.18, 0.18}, 0.55f,
        "wet_stone", ContinuationKind::PerimeterBaffle, {0.16, 0.16, 0.16}, 0.58f, 0.0f, false,
        "wet_stone", {0.17, 0.17, 0.17}, 0.52f,
        {0.04, 0.04, 0.04},
        {AspectTier::Aspect32x9, AspectTier::Aspect32x9, AspectTier::Aspect32x9, AspectTier::Aspect32x9, AspectTier::Aspect32x9},
        {"reviewed_32_9", "reviewed_32_9", "reviewed_32_9", "reviewed_32_9", "reviewed_32_9"}
    }
};

} /* namespace */

/* =========================================================================
 * Enum / String Helpers & Exact M4 Math Utilities
 * ========================================================================= */

const char *shot_class_to_string(ShotClass shot) noexcept {
    switch (shot) {
        case ShotClass::FightStart:  return "fight_start";
        case ShotClass::MaxZoomOut:  return "max_zoom_out";
        case ShotClass::CornerCrowd: return "corner_crowd";
        case ShotClass::RotatedCam:  return "rotated_cam";
        case ShotClass::KillCloseup: return "kill_closeup";
        default:                     return "unknown";
    }
}

bool parse_shot_class(const std::string &token, ShotClass &out) noexcept {
    const std::string t = ascii_lower(token);
    if (t == "fight_start")  { out = ShotClass::FightStart;  return true; }
    if (t == "max_zoom_out") { out = ShotClass::MaxZoomOut;  return true; }
    if (t == "corner_crowd") { out = ShotClass::CornerCrowd; return true; }
    if (t == "rotated_cam")  { out = ShotClass::RotatedCam;  return true; }
    if (t == "kill_closeup") { out = ShotClass::KillCloseup; return true; }
    return false;
}

const char *aspect_tier_to_string(AspectTier tier) noexcept {
    switch (tier) {
        case AspectTier::Aspect4x3:  return "4:3";
        case AspectTier::Aspect16x9: return "16:9";
        case AspectTier::Aspect21x9: return "21:9";
        case AspectTier::Aspect32x9: return "32:9";
        default:                     return "4:3";
    }
}

bool parse_aspect_tier(const std::string &token, AspectTier &out) noexcept {
    const std::string t = ascii_lower(token);
    if (t == "4:3"  || t == "4x3")  { out = AspectTier::Aspect4x3;  return true; }
    if (t == "16:9" || t == "16x9") { out = AspectTier::Aspect16x9; return true; }
    if (t == "21:9" || t == "21x9") { out = AspectTier::Aspect21x9; return true; }
    if (t == "32:9" || t == "32x9") { out = AspectTier::Aspect32x9; return true; }
    return false;
}

double aspect_tier_nominal_ratio(AspectTier tier) noexcept {
    switch (tier) {
        case AspectTier::Aspect4x3:  return kAspect4x3;
        case AspectTier::Aspect16x9: return kAspect16x9;
        case AspectTier::Aspect21x9: return kAspect21x9Nominal;
        case AspectTier::Aspect32x9: return kAspect32x9;
        default:                     return kAspect4x3;
    }
}

double aspect_tier_max_permitted_ratio(AspectTier tier) noexcept {
    switch (tier) {
        case AspectTier::Aspect4x3:  return kAspect4x3 + kAspectEps;
        case AspectTier::Aspect16x9: return kAspect16x9 + kAspectEps;
        case AspectTier::Aspect21x9: return kAspect21x9MaxPanel;
        case AspectTier::Aspect32x9: return kAspect32x9 + kAspectEps;
        default:                     return kAspect4x3 + kAspectEps;
    }
}

bool aspect_exceeds_tier(double aspect_ratio, AspectTier max_tier) noexcept {
    if (!std::isfinite(aspect_ratio) || aspect_ratio <= 0.0) return true;
    return aspect_ratio > aspect_tier_max_permitted_ratio(max_tier);
}

const char *display_aspect_request_to_string(DisplayAspectRequest req) noexcept {
    switch (req) {
        case DisplayAspectRequest::Aspect4x3:  return "4:3";
        case DisplayAspectRequest::Aspect16x9: return "16:9";
        case DisplayAspectRequest::Aspect21x9: return "21:9";
        case DisplayAspectRequest::Aspect32x9: return "32:9";
        case DisplayAspectRequest::Fit:        return "Fit";
        default:                               return "4:3";
    }
}

const char *continuation_kind_to_string(ContinuationKind kind) noexcept {
    switch (kind) {
        case ContinuationKind::WallContinuation: return "wall_continuation";
        case ContinuationKind::GrateExtension:   return "grate_extension";
        case ContinuationKind::TileExtension:    return "tile_extension";
        case ContinuationKind::DarkRecess:       return "dark_recess";
        case ContinuationKind::FloorApron:       return "floor_apron";
        case ContinuationKind::CeilingSoffit:    return "ceiling_soffit";
        case ContinuationKind::PerimeterBaffle:  return "perimeter_baffle";
        default:                                 return "wall_continuation";
    }
}

bool parse_continuation_kind(const std::string &token, ContinuationKind &out) noexcept {
    const std::string t = ascii_lower(token);
    if (t == "wall_continuation") { out = ContinuationKind::WallContinuation; return true; }
    if (t == "grate_extension")   { out = ContinuationKind::GrateExtension;   return true; }
    if (t == "tile_extension")    { out = ContinuationKind::TileExtension;    return true; }
    if (t == "dark_recess")       { out = ContinuationKind::DarkRecess;       return true; }
    if (t == "floor_apron")       { out = ContinuationKind::FloorApron;       return true; }
    if (t == "ceiling_soffit")    { out = ContinuationKind::CeilingSoffit;    return true; }
    if (t == "perimeter_baffle")  { out = ContinuationKind::PerimeterBaffle;  return true; }
    return false;
}

const char *continuation_side_to_string(ContinuationSide side) noexcept {
    switch (side) {
        case ContinuationSide::Left:        return "left";
        case ContinuationSide::Right:       return "right";
        case ContinuationSide::RearLeft:    return "rear_left";
        case ContinuationSide::RearRight:   return "rear_right";
        case ContinuationSide::RearCenter:  return "rear_center";
        case ContinuationSide::FrontLeft:   return "front_left";
        case ContinuationSide::FrontRight:  return "front_right";
        case ContinuationSide::FrontCenter: return "front_center";
        case ContinuationSide::FloorWing:   return "floor_wing";
        case ContinuationSide::Overhead:    return "overhead";
        default:                            return "left";
    }
}

bool parse_continuation_side(const std::string &token, ContinuationSide &out) noexcept {
    const std::string t = ascii_lower(token);
    if (t == "left")         { out = ContinuationSide::Left;        return true; }
    if (t == "right")        { out = ContinuationSide::Right;       return true; }
    if (t == "rear_left")    { out = ContinuationSide::RearLeft;    return true; }
    if (t == "rear_right")   { out = ContinuationSide::RearRight;   return true; }
    if (t == "rear_center")  { out = ContinuationSide::RearCenter;  return true; }
    if (t == "front_left")   { out = ContinuationSide::FrontLeft;   return true; }
    if (t == "front_right")  { out = ContinuationSide::FrontRight;  return true; }
    if (t == "front_center") { out = ContinuationSide::FrontCenter; return true; }
    if (t == "floor_wing")   { out = ContinuationSide::FloorWing;   return true; }
    if (t == "overhead")     { out = ContinuationSide::Overhead;    return true; }
    return false;
}

const char *collision_role_to_string(CollisionRole role) noexcept {
    switch (role) {
        case CollisionRole::NonPlayable: return "NON_PLAYABLE";
        default:                         return "NON_PLAYABLE";
    }
}

bool parse_collision_role(const std::string &token, CollisionRole &out) noexcept {
    const std::string t = ascii_lower(token);
    if (t == "non_playable") {
        out = CollisionRole::NonPlayable;
        return true;
    }
    return false;
}

double compute_hfov_rad(double vfov_rad, double effective_aspect) noexcept {
    if (!std::isfinite(vfov_rad) || vfov_rad <= 0.0 || vfov_rad >= kPi ||
        !std::isfinite(effective_aspect) || effective_aspect <= 0.0) {
        return 0.0;
    }
    return 2.0 * std::atan(std::tan(vfov_rad * 0.5) * effective_aspect);
}

double compute_vfov_from_hfov_rad(double hfov_rad, double effective_aspect) noexcept {
    if (!std::isfinite(hfov_rad) || hfov_rad <= 0.0 || hfov_rad >= kPi ||
        !std::isfinite(effective_aspect) || effective_aspect <= 0.0) {
        return 0.0;
    }
    return 2.0 * std::atan(std::tan(hfov_rad * 0.5) / effective_aspect);
}

double compute_vfov_from_ps1_geom_h(uint32_t guest_ref_height, double geom_h) noexcept {
    if (guest_ref_height == 0u || !std::isfinite(geom_h) || geom_h <= 0.0) {
        return 0.0;
    }
    return 2.0 * std::atan((static_cast<double>(guest_ref_height) * 0.5) / geom_h);
}

HudSafeBandResult compute_hud_safe_band(const UwRectI &effective_canvas,
                                        HudSafeBandPolicy policy,
                                        double hud_inset_norm) noexcept {
    HudSafeBandResult out{};
    out.full_canvas_fx_bounds = effective_canvas;
    if (effective_canvas.w <= 0 || effective_canvas.h <= 0) {
        return out;
    }

    const double inset = std::isfinite(hud_inset_norm)
                             ? clamp_d(hud_inset_norm, 0.0, kMaxHudInsetNorm)
                             : 0.0;

    const UwRectI safe_43 = center_band_in_rect(effective_canvas, 1, kAspect4x3);
    out.safe_169_band = center_band_in_rect(effective_canvas, safe_43.w, kAspect16x9);
    out.safe_169_band_f = {
        static_cast<double>(out.safe_169_band.x),
        static_cast<double>(out.safe_169_band.y),
        static_cast<double>(out.safe_169_band.w),
        static_cast<double>(out.safe_169_band.h)
    };

    switch (policy) {
        case HudSafeBandPolicy::Safe4x3:
            out.hud_safe_band = safe_43;
            break;
        case HudSafeBandPolicy::Safe21x9:
            out.hud_safe_band = center_band_in_rect(effective_canvas, safe_43.w, kAspect21x9Nominal);
            break;
        case HudSafeBandPolicy::FullCanvas:
            out.hud_safe_band = effective_canvas;
            break;
        case HudSafeBandPolicy::Safe16x9:
        default:
            out.hud_safe_band = out.safe_169_band;
            break;
    }

    out.hud_safe_band_f = {
        static_cast<double>(out.hud_safe_band.x),
        static_cast<double>(out.hud_safe_band.y),
        static_cast<double>(out.hud_safe_band.w),
        static_cast<double>(out.hud_safe_band.h)
    };

    out.centered_169_active = (policy == HudSafeBandPolicy::Safe16x9) &&
                              (out.safe_169_band.w < effective_canvas.w);

    const double canvas_cx = static_cast<double>(effective_canvas.x) +
                             static_cast<double>(effective_canvas.w) * 0.5;
    const double band_cx = static_cast<double>(out.hud_safe_band.x) +
                           static_cast<double>(out.hud_safe_band.w) * 0.5;
    out.center_offset_error_px = std::fabs(band_cx - canvas_cx);

    /* Four fighter names + kill meters in one top row anchored inside hud_safe_band
     * (remaster.md M4 #5: preserve player order and fill ratios down to 1 px). */
    const int32_t inset_x = round_i32(inset * static_cast<double>(out.hud_safe_band.w));
    const int32_t inset_y = round_i32(inset * 0.5 * static_cast<double>(effective_canvas.h));
    const int32_t pad_x = std::max<int32_t>(4, round_i32(static_cast<double>(out.hud_safe_band.w) * 0.015));
    const int32_t top_margin = std::max<int32_t>(4, round_i32(static_cast<double>(effective_canvas.h) * 0.025));
    const int32_t row_h = std::max<int32_t>(16, round_i32(static_cast<double>(effective_canvas.h) * 0.11));

    const int32_t rx = out.hud_safe_band.x + inset_x + pad_x;
    const int32_t rw = std::max<int32_t>(16, out.hud_safe_band.w - 2 * (inset_x + pad_x));
    const int32_t ry = out.hud_safe_band.y + inset_y + top_margin;
    out.top_meter_row = {rx, ry, rw, row_h};

    const int32_t gutter = std::max<int32_t>(4, round_i32(static_cast<double>(rw) * 0.016));
    const int32_t slot_w = std::max<int32_t>(4, (rw - 3 * gutter) / 4);
    const int32_t used_w = 4 * slot_w + 3 * gutter;
    const int32_t start_x = rx + (rw - used_w) / 2;

    for (size_t i = 0; i < 4u; ++i) {
        out.player_meter_slots[i] = {
            start_x + static_cast<int32_t>(i) * (slot_w + gutter),
            ry,
            slot_w,
            row_h
        };
    }

    return out;
}

bool project_world_point_px(const ShotCameraPreset &cam,
                            double vfov_rad,
                            double effective_aspect,
                            const UwRectI &effective_canvas,
                            const UwVec3 &world_pt,
                            double &out_px,
                            double &out_py,
                            double &out_ndc_x,
                            double &out_ndc_y) noexcept {
    if (effective_canvas.w <= 0 || effective_canvas.h <= 0 ||
        !std::isfinite(vfov_rad) || vfov_rad <= 0.0 || vfov_rad >= kPi ||
        !std::isfinite(effective_aspect) || effective_aspect <= 0.0) {
        return false;
    }
    const UwVec3 fwd = vec3_normalize(vec3_sub(cam.target, cam.eye));
    const UwVec3 right = vec3_normalize(vec3_cross(fwd, cam.up));
    const UwVec3 up = vec3_cross(right, fwd);

    const UwVec3 rel = vec3_sub(world_pt, cam.eye);
    const double view_z = vec3_dot(rel, fwd);
    if (view_z <= 1e-6) return false;

    const double view_x = vec3_dot(rel, right);
    const double view_y = vec3_dot(rel, up);

    const double tan_half_v = std::tan(vfov_rad * 0.5);
    const double tan_half_h = tan_half_v * effective_aspect;

    out_ndc_x = view_x / (view_z * tan_half_h);
    out_ndc_y = view_y / (view_z * tan_half_v);

    out_px = static_cast<double>(effective_canvas.x) +
             (out_ndc_x * 0.5 + 0.5) * static_cast<double>(effective_canvas.w);
    out_py = static_cast<double>(effective_canvas.y) +
             (0.5 - out_ndc_y * 0.5) * static_cast<double>(effective_canvas.h);
    return true;
}

bool aabb_intrudes_playable_interior(const UwVec3 &vol_min,
                                     const UwVec3 &vol_max,
                                     const UwVec3 &play_min,
                                     const UwVec3 &play_max,
                                     double eps) noexcept {
    const double ox = std::min(vol_max.x, play_max.x) - std::max(vol_min.x, play_min.x);
    const double oy = std::min(vol_max.y, play_max.y) - std::max(vol_min.y, play_min.y);
    const double oz = std::min(vol_max.z, play_max.z) - std::max(vol_min.z, play_min.z);
    return (ox > eps) && (oy > eps) && (oz > eps);
}

bool validate_continuation_volume(const ContinuationVolume &vol,
                                  const UwVec3 &playable_min,
                                  const UwVec3 &playable_max,
                                  std::string *err_out) {
    if (vol.id.empty()) {
        if (err_out) *err_out = "continuation volume has empty id";
        return false;
    }
    if (!vec3_is_finite(vol.bounds_min) || !vec3_is_finite(vol.bounds_max)) {
        if (err_out) *err_out = "non-finite bounds on continuation volume '" + vol.id + "'";
        return false;
    }
    if (vol.bounds_min.x >= vol.bounds_max.x ||
        vol.bounds_min.y >= vol.bounds_max.y ||
        vol.bounds_min.z >= vol.bounds_max.z) {
        if (err_out) *err_out = "degenerate AABB on continuation volume '" + vol.id + "'";
        return false;
    }
    if (!vec3_is_finite(vol.albedo_rgb) ||
        vol.albedo_rgb.x < 0.0 || vol.albedo_rgb.y < 0.0 || vol.albedo_rgb.z < 0.0 ||
        vol.albedo_rgb.x > 1.0 || vol.albedo_rgb.y > 1.0 || vol.albedo_rgb.z > 1.0) {
        if (err_out) *err_out = "out-of-range albedo_rgb on continuation volume '" + vol.id + "'";
        return false;
    }
    if (!std::isfinite(vol.roughness) || vol.roughness < 0.05f || vol.roughness > 1.0f ||
        !std::isfinite(vol.metallic) || vol.metallic < 0.0f || vol.metallic > 1.0f) {
        if (err_out) *err_out = "invalid PBR roughness/metallic on continuation volume '" + vol.id + "'";
        return false;
    }
    if (!vol.non_playable || vol.collision_role != CollisionRole::NonPlayable) {
        if (err_out) *err_out = "continuation volume '" + vol.id + "' MUST be strictly NON_PLAYABLE";
        return false;
    }
    if (vol.alters_gameplay_collision || (vol.pass_flags & kUwPassGameplayCollision) != 0u) {
        if (err_out) *err_out = "continuation volume '" + vol.id + "' must NEVER alter gameplay collision";
        return false;
    }
    if (vol.alters_ai_perception || (vol.pass_flags & kUwPassAiPerception) != 0u) {
        if (err_out) *err_out = "continuation volume '" + vol.id + "' must NEVER alter AI perception";
        return false;
    }
    if (vol.invented_exit) {
        if (err_out) *err_out = "continuation volume '" + vol.id + "' violates M4 #4 (invented exit forbidden)";
        return false;
    }
    if (vol.mirrors_fighters) {
        if (err_out) *err_out = "continuation volume '" + vol.id + "' violates M4 #4 (mirrored fighters forbidden)";
        return false;
    }
    if ((vol.pass_flags & kUwPassRequiredOpticalMask) != kUwPassRequiredOpticalMask) {
        if (err_out) {
            *err_out = "continuation volume '" + vol.id +
                       "' must participate in visibility, shadow blocking, and GI bounce";
        }
        return false;
    }
    if (aabb_intrudes_playable_interior(vol.bounds_min, vol.bounds_max, playable_min, playable_max, 1e-4)) {
        if (err_out) {
            *err_out = "continuation volume '" + vol.id +
                       "' intrudes into playable combat bounds";
        }
        return false;
    }
    return true;
}

ContinuationMesh build_volume_mesh(const ContinuationVolume &vol) {
    ContinuationMesh mesh{};
    mesh.volume_id = vol.id;
    mesh.kind = vol.kind;
    mesh.surface_profile = vol.surface_profile;
    mesh.pass_flags = vol.pass_flags & ~kUwPassForbiddenGameplayMask;
    mesh.collision_role = CollisionRole::NonPlayable;
    mesh.non_playable = true;
    mesh.alters_gameplay_collision = false;
    mesh.alters_ai_perception = false;
    mesh.bounds_min = vol.bounds_min;
    mesh.bounds_max = vol.bounds_max;
    mesh.albedo_rgb = vol.albedo_rgb;
    mesh.roughness = vol.roughness;
    mesh.metallic = vol.metallic;
    mesh.alpha_cutout = vol.alpha_cutout;

    const float x0 = static_cast<float>(vol.bounds_min.x);
    const float y0 = static_cast<float>(vol.bounds_min.y);
    const float z0 = static_cast<float>(vol.bounds_min.z);
    const float x1 = static_cast<float>(vol.bounds_max.x);
    const float y1 = static_cast<float>(vol.bounds_max.y);
    const float z1 = static_cast<float>(vol.bounds_max.z);
    const float sx = std::max(0.001f, x1 - x0);
    const float sy = std::max(0.001f, y1 - y0);
    const float sz = std::max(0.001f, z1 - z0);

    mesh.vertices.reserve(24u);
    mesh.indices.reserve(36u);

    auto add_face = [&](const float p0[3], const float p1[3], const float p2[3], const float p3[3],
                        float nx, float ny, float nz, float u_span, float v_span) {
        const uint32_t base = static_cast<uint32_t>(mesh.vertices.size());
        mesh.vertices.push_back({{p0[0], p0[1], p0[2]}, {nx, ny, nz}, {0.0f, 0.0f}});
        mesh.vertices.push_back({{p1[0], p1[1], p1[2]}, {nx, ny, nz}, {u_span, 0.0f}});
        mesh.vertices.push_back({{p2[0], p2[1], p2[2]}, {nx, ny, nz}, {u_span, v_span}});
        mesh.vertices.push_back({{p3[0], p3[1], p3[2]}, {nx, ny, nz}, {0.0f, v_span}});
        mesh.indices.push_back(base + 0u);
        mesh.indices.push_back(base + 1u);
        mesh.indices.push_back(base + 2u);
        mesh.indices.push_back(base + 0u);
        mesh.indices.push_back(base + 2u);
        mesh.indices.push_back(base + 3u);
    };

    const float c000[3] = {x0, y0, z0};
    const float c100[3] = {x1, y0, z0};
    const float c110[3] = {x1, y1, z0};
    const float c010[3] = {x0, y1, z0};
    const float c001[3] = {x0, y0, z1};
    const float c101[3] = {x1, y0, z1};
    const float c111[3] = {x1, y1, z1};
    const float c011[3] = {x0, y1, z1};

    add_face(c001, c101, c111, c011,  0.0f,  0.0f,  1.0f, sx, sy); /* +Z */
    add_face(c100, c000, c010, c110,  0.0f,  0.0f, -1.0f, sx, sy); /* -Z */
    add_face(c000, c001, c011, c010, -1.0f,  0.0f,  0.0f, sz, sy); /* -X */
    add_face(c101, c100, c110, c111,  1.0f,  0.0f,  0.0f, sz, sy); /* +X */
    add_face(c011, c111, c110, c010,  0.0f,  1.0f,  0.0f, sx, sz); /* +Y */
    add_face(c000, c100, c101, c001,  0.0f, -1.0f,  0.0f, sx, sz); /* -Y */

    return mesh;
}

ContinuationOccluder build_volume_occluder(const ContinuationVolume &vol) {
    ContinuationOccluder occ{};
    occ.volume_id = vol.id;
    occ.kind = vol.kind;
    occ.bounds_min = vol.bounds_min;
    occ.bounds_max = vol.bounds_max;
    occ.pass_flags = vol.pass_flags & ~kUwPassForbiddenGameplayMask;
    occ.collision_role = CollisionRole::NonPlayable;
    occ.alpha_cutout = vol.alpha_cutout;
    occ.blocks_visibility = (occ.pass_flags & (kUwPassPrimaryVisibility | kUwPassWideVisibility)) != 0u;
    occ.blocks_shadows = (occ.pass_flags & kUwPassShadowBlocking) != 0u;
    occ.blocks_gi_leaks = (occ.pass_flags & kUwPassGiBounce) != 0u;
    occ.non_playable = true;
    occ.alters_gameplay_collision = false;
    occ.alters_ai_perception = false;
    return occ;
}

/* =========================================================================
 * UltrawideSetRegistry Implementation
 * ========================================================================= */

UltrawideSetRegistry::UltrawideSetRegistry() {
    load_builtin_defaults();
}

void UltrawideSetRegistry::load_builtin_defaults() {
    arenas_.clear();
    index_by_arena_.clear();
    arenas_.reserve(kUltrawideArenaCount);

    std::string digest_acc = "builtin:tk_ultrawide_sets:v1";
    for (uint32_t i = 0; i < kUltrawideArenaCount; ++i) {
        ArenaUltrawideSet arena = build_arena_from_recipe(kBuiltinArenaRecipes[i]);
        digest_acc += "|" + arena.arena_id;
        index_by_arena_[arena.arena_id] = arenas_.size();
        arenas_.push_back(std::move(arena));
    }
    loaded_from_json_ = false;
    content_hash_ = fnv1a_64(digest_acc);
}

bool UltrawideSetRegistry::load_from_json_file(const std::string &path, std::string *err_out) {
    std::string text;
    if (!read_file_text(path, text, err_out)) {
        return false;
    }
    return load_from_json_string(text, err_out);
}

bool UltrawideSetRegistry::load_from_json_string(const std::string &json_text, std::string *err_out) {
    auto fail = [&](const std::string &msg) {
        if (err_out) *err_out = msg;
        return false;
    };

    JsonValue root;
    std::string parse_err;
    JsonParser parser(json_text);
    if (!parser.parse(root, parse_err)) {
        return fail("JSON parse error: " + parse_err);
    }
    if (!root.is_object()) {
        return fail("ultrawide_sets.json root must be a JSON object");
    }

    const JsonValue *sv = root.field("schema_version");
    if (!sv || !sv->is_number() || static_cast<uint32_t>(sv->num_val) != kUltrawideSetsSchemaVersion) {
        return fail("schema_version mismatch (expected 1)");
    }
    const JsonValue *pt = root.field("pack_type");
    if (!pt || !pt->is_string() || pt->str_val != kUltrawidePackType) {
        return fail("pack_type mismatch (expected ultrawide_open_set_continuations)");
    }
    const JsonValue *rk = root.field("revision_key");
    if (!rk || !rk->is_string() || rk->str_val != kUltrawideRevisionKey) {
        return fail("revision_key mismatch (expected tk-us-19981013-uncensored)");
    }
    const JsonValue *dpk = root.field("disc_probe_key");
    if (!dpk || !dpk->is_string() || dpk->str_val != kUltrawideDiscProbeKey) {
        return fail("disc_probe_key mismatch (expected tk-us-uncensored-slus00752)");
    }
    const JsonValue *rdf = root.field("required_disc_fp");
    if (rdf && (!rdf->is_string() || rdf->str_val != kUltrawideRequiredDiscFp)) {
        return fail("required_disc_fp mismatch (expected canonical runtime TOC fp 26c072b6...)");
    }
    const JsonValue *rtf = root.field("runtime_toc_fp");
    if (rtf && (!rtf->is_string() || rtf->str_val != kUltrawideRuntimeTocFp)) {
        return fail("runtime_toc_fp mismatch (expected canonical runtime TOC fp 26c072b6...)");
    }

    const JsonValue *policy = root.field("policy");
    if (policy) {
        if (!policy->is_object()) {
            return fail("'policy' must be a JSON object");
        }
        auto check_policy_bool = [&](const char *key, bool expected) -> bool {
            const JsonValue *f = policy->field(key);
            if (!f) return true;
            return f->is_bool() && f->bool_val == expected;
        };
        if (!check_policy_bool("non_playable_only", true) ||
            !check_policy_bool("allow_invented_exits", false) ||
            !check_policy_bool("allow_mirrored_fighters", false) ||
            !check_policy_bool("allow_exposed_voids", false) ||
            !check_policy_bool("allow_gameplay_collision_changes", false) ||
            !check_policy_bool("allow_ai_perception_changes", false) ||
            !check_policy_bool("preserve_guest_width_0x8009F7A8", true)) {
            return fail("ultrawide_sets.json top-level 'policy' violates M4 #2/#4 safety invariants");
        }
    }

    const JsonValue *arenas_arr = root.field("arenas");
    if (!arenas_arr || !arenas_arr->is_array() || arenas_arr->arr_val.empty()) {
        return fail("missing or empty 'arenas' array");
    }

    auto parse_volume_obj = [&](const JsonValue &vj,
                                const UwVec3 &play_min,
                                const UwVec3 &play_max,
                                ContinuationVolume &out_vol,
                                std::string &verr) -> bool {
        if (!vj.is_object()) {
            verr = "volume entry must be an object";
            return false;
        }
        const JsonValue *id_v = vj.field("id");
        const JsonValue *kind_v = vj.field("kind");
        const JsonValue *side_v = vj.field("side");
        const JsonValue *prof_v = vj.field("surface_profile");
        if (!id_v || !id_v->is_string() || id_v->str_val.empty()) {
            verr = "volume missing string 'id'";
            return false;
        }
        out_vol.id = id_v->str_val;

        if (!kind_v || !kind_v->is_string() || !parse_continuation_kind(kind_v->str_val, out_vol.kind)) {
            verr = "invalid 'kind' on volume '" + out_vol.id + "'";
            return false;
        }
        if (!side_v || !side_v->is_string() || !parse_continuation_side(side_v->str_val, out_vol.side)) {
            verr = "invalid 'side' on volume '" + out_vol.id + "'";
            return false;
        }
        out_vol.surface_profile = (prof_v && prof_v->is_string() && !prof_v->str_val.empty())
                                      ? prof_v->str_val
                                      : "wet_stone";

        if (!parse_json_vec3(vj.field("bounds_min"), out_vol.bounds_min, "bounds_min", verr)) return false;
        if (!parse_json_vec3(vj.field("bounds_max"), out_vol.bounds_max, "bounds_max", verr)) return false;
        if (!parse_json_vec3(vj.field("albedo_rgb"), out_vol.albedo_rgb, "albedo_rgb", verr)) return false;

        const JsonValue *rough_v = vj.field("roughness");
        const JsonValue *metal_v = vj.field("metallic");
        out_vol.roughness = (rough_v && rough_v->is_number()) ? static_cast<float>(rough_v->num_val) : 0.70f;
        out_vol.metallic = (metal_v && metal_v->is_number()) ? static_cast<float>(metal_v->num_val) : 0.0f;

        const JsonValue *cut_v = vj.field("alpha_cutout");
        const JsonValue *ds_v = vj.field("double_sided");
        out_vol.alpha_cutout = (cut_v && cut_v->is_bool()) ? cut_v->bool_val : false;
        out_vol.double_sided = (ds_v && ds_v->is_bool()) ? ds_v->bool_val : true;

        const JsonValue *role_v = vj.field("collision_role");
        if (!role_v || !role_v->is_string() || !parse_collision_role(role_v->str_val, out_vol.collision_role)) {
            verr = "volume '" + out_vol.id + "' must declare collision_role = \"NON_PLAYABLE\"";
            return false;
        }

        const JsonValue *np_v = vj.field("non_playable");
        const JsonValue *gc_v = vj.field("alters_gameplay_collision");
        const JsonValue *ai_v = vj.field("alters_ai_perception");
        const JsonValue *ex_v = vj.field("invented_exit");
        const JsonValue *mf_v = vj.field("mirrors_fighters");

        if (!np_v || !np_v->is_bool()) {
            verr = "volume '" + out_vol.id + "' missing boolean 'non_playable'";
            return false;
        }
        out_vol.non_playable = np_v->bool_val;
        out_vol.alters_gameplay_collision = (gc_v && gc_v->is_bool()) ? gc_v->bool_val : false;
        out_vol.alters_ai_perception = (ai_v && ai_v->is_bool()) ? ai_v->bool_val : false;
        out_vol.invented_exit = (ex_v && ex_v->is_bool()) ? ex_v->bool_val : false;
        out_vol.mirrors_fighters = (mf_v && mf_v->is_bool()) ? mf_v->bool_val : false;

        if (!parse_pass_flags_array(vj.field("passes"), out_vol.pass_flags, verr)) {
            return false;
        }

        const JsonValue *note_v = vj.field("note");
        if (note_v && note_v->is_string()) {
            out_vol.architectural_note = note_v->str_val;
        }

        return validate_continuation_volume(out_vol, play_min, play_max, &verr);
    };

    std::vector<ArenaUltrawideSet> parsed_arenas;
    std::unordered_map<std::string, size_t> parsed_index;
    parsed_arenas.reserve(arenas_arr->arr_val.size());

    for (const auto &aj : arenas_arr->arr_val) {
        if (!aj.is_object()) return fail("arena entry must be a JSON object");

        ArenaUltrawideSet arena{};
        const JsonValue *aid = aj.field("arena_id");
        const JsonValue *dname = aj.field("display_name");
        if (!aid || !aid->is_string() || aid->str_val.empty()) {
            return fail("arena entry missing 'arena_id'");
        }
        arena.arena_id = aid->str_val;
        if (parsed_index.find(arena.arena_id) != parsed_index.end()) {
            return fail("duplicate arena_id in ultrawide_sets.json: " + arena.arena_id);
        }
        arena.display_name = (dname && dname->is_string()) ? dname->str_val : arena.arena_id;

        const JsonValue *pr = aj.field("pilot_rank");
        if (pr && pr->is_number() && pr->num_val >= 0.0) {
            arena.pilot_rank = static_cast<uint32_t>(pr->num_val);
        }
        const JsonValue *st = aj.field("architectural_style");
        if (st && st->is_string()) arena.architectural_style = st->str_val;

        const JsonValue *pb = aj.field("playable_bounds");
        if (!pb || !pb->is_object()) {
            return fail("arena '" + arena.arena_id + "' missing 'playable_bounds'");
        }
        std::string verr;
        if (!parse_json_vec3(pb->field("min"), arena.playable_bounds_min, "playable_bounds.min", verr)) {
            return fail(verr);
        }
        if (!parse_json_vec3(pb->field("max"), arena.playable_bounds_max, "playable_bounds.max", verr)) {
            return fail(verr);
        }

        const JsonValue *osb = aj.field("original_set_bounds");
        if (osb && osb->is_object()) {
            if (!parse_json_vec3(osb->field("min"), arena.original_set_min, "original_set_bounds.min", verr)) {
                return fail(verr);
            }
            if (!parse_json_vec3(osb->field("max"), arena.original_set_max, "original_set_bounds.max", verr)) {
                return fail(verr);
            }
            const JsonValue *hfw = osb->field("has_front_wall");
            arena.original_has_front_wall = (hfw && hfw->is_bool()) ? hfw->bool_val : false;
        } else {
            arena.original_set_min = arena.playable_bounds_min;
            arena.original_set_max = {arena.playable_bounds_max.x, arena.playable_bounds_max.y,
                                      arena.playable_bounds_max.z * 0.5};
            arena.original_has_front_wall = false;
        }

        /* Volumes catalog */
        const JsonValue *vols = aj.field("volumes");
        if (!vols || !vols->is_array()) {
            return fail("arena '" + arena.arena_id + "' missing 'volumes' array");
        }
        std::unordered_map<std::string, size_t> vol_idx;
        arena.volumes.reserve(vols->arr_val.size());
        for (const auto &vj : vols->arr_val) {
            ContinuationVolume cv{};
            if (!parse_volume_obj(vj, arena.playable_bounds_min, arena.playable_bounds_max, cv, verr)) {
                return fail("arena '" + arena.arena_id + "': " + verr);
            }
            if (vol_idx.find(cv.id) != vol_idx.end()) {
                return fail("arena '" + arena.arena_id + "' duplicate volume id '" + cv.id + "'");
            }
            vol_idx[cv.id] = arena.volumes.size();
            arena.volumes.push_back(std::move(cv));
        }

        /* Per-shot specifications keyed by shot_class */
        const JsonValue *shots_obj = aj.field("shots");
        if (!shots_obj || !shots_obj->is_object()) {
            return fail("arena '" + arena.arena_id + "' missing 'shots' object");
        }
        for (const auto &kv : shots_obj->obj_val) {
            ShotClass sc{};
            if (!parse_shot_class(kv.first, sc)) {
                return fail("arena '" + arena.arena_id + "' unknown shot_class '" + kv.first + "'");
            }
            const JsonValue &sj = kv.second;
            if (!sj.is_object()) {
                return fail("arena '" + arena.arena_id + "' shot '" + kv.first + "' must be an object");
            }

            ShotContinuationSpec spec{};
            spec.shot_class = sc;

            const JsonValue *mra = sj.field("max_reviewed_aspect");
            if (!mra || !mra->is_string() || !parse_aspect_tier(mra->str_val, spec.max_reviewed_aspect)) {
                return fail("arena '" + arena.arena_id + "' shot '" + kv.first +
                            "' invalid 'max_reviewed_aspect'");
            }
            const JsonValue *rev = sj.field("reviewed");
            spec.reviewed = (rev && rev->is_bool()) ? rev->bool_val : false;
            const JsonValue *rst = sj.field("review_status");
            spec.review_status = (rst && rst->is_string()) ? rst->str_val : "unreviewed";

            const JsonValue *cam = sj.field("reference_camera");
            if (cam && cam->is_object()) {
                if (!parse_json_vec3(cam->field("eye"), spec.reference_camera.eye, "reference_camera.eye", verr)) {
                    return fail(verr);
                }
                if (!parse_json_vec3(cam->field("target"), spec.reference_camera.target, "reference_camera.target", verr)) {
                    return fail(verr);
                }
                if (cam->field("up")) {
                    if (!parse_json_vec3(cam->field("up"), spec.reference_camera.up, "reference_camera.up", verr)) {
                        return fail(verr);
                    }
                }
                const JsonValue *vf = cam->field("vfov_deg");
                if (vf && vf->is_number() && vf->num_val > 5.0 && vf->num_val < 170.0) {
                    spec.reference_camera.vfov_deg = vf->num_val;
                }
            }

            const JsonValue *vids = sj.field("volume_ids");
            if (vids) {
                if (!vids->is_array()) {
                    return fail("arena '" + arena.arena_id + "' shot '" + kv.first +
                                "' 'volume_ids' must be an array");
                }
                for (const auto &vid_v : vids->arr_val) {
                    if (!vid_v.is_string() || vol_idx.find(vid_v.str_val) == vol_idx.end()) {
                        return fail("arena '" + arena.arena_id + "' shot '" + kv.first +
                                    "' references unknown volume_id");
                    }
                    spec.volume_ids.push_back(vid_v.str_val);
                }
            }

            const JsonValue *inlines = sj.field("inline_volumes");
            if (inlines) {
                if (!inlines->is_array()) {
                    return fail("arena '" + arena.arena_id + "' shot '" + kv.first +
                                "' 'inline_volumes' must be an array");
                }
                for (const auto &ivj : inlines->arr_val) {
                    ContinuationVolume cv{};
                    if (!parse_volume_obj(ivj, arena.playable_bounds_min, arena.playable_bounds_max, cv, verr)) {
                        return fail("arena '" + arena.arena_id + "' inline volume: " + verr);
                    }
                    spec.inline_volumes.push_back(std::move(cv));
                }
            }

            const size_t sidx = static_cast<size_t>(sc);
            arena.shots[sidx] = std::move(spec);
            arena.has_shot[sidx] = true;
        }

        parsed_index[arena.arena_id] = parsed_arenas.size();
        parsed_arenas.push_back(std::move(arena));
    }

    /* Atomic swap on full validation pass. */
    arenas_ = std::move(parsed_arenas);
    index_by_arena_ = std::move(parsed_index);
    loaded_from_json_ = true;
    content_hash_ = fnv1a_64(json_text);
    return true;
}

std::vector<std::string> UltrawideSetRegistry::arena_ids() const {
    std::vector<std::string> ids;
    ids.reserve(arenas_.size());
    for (const auto &a : arenas_) {
        ids.push_back(a.arena_id);
    }
    return ids;
}

const ArenaUltrawideSet *UltrawideSetRegistry::find_arena(const std::string &arena_id) const {
    auto it = index_by_arena_.find(arena_id);
    if (it == index_by_arena_.end()) return nullptr;
    return &arenas_[it->second];
}

const ShotContinuationSpec *UltrawideSetRegistry::find_shot(const std::string &arena_id,
                                                            ShotClass shot) const {
    const ArenaUltrawideSet *a = find_arena(arena_id);
    const size_t idx = static_cast<size_t>(shot);
    if (!a || idx >= static_cast<size_t>(ShotClass::Count) || !a->has_shot[idx]) {
        return nullptr;
    }
    return &a->shots[idx];
}

ResolvedUltrawideComposition UltrawideSetRegistry::resolve(const CompositionRequest &req) {
    ResolvedUltrawideComposition res{};
    res.arena_id = req.arena_id;
    res.shot_class = req.shot_class;

    if (req.out_width == 0u || req.out_height == 0u ||
        req.guest_ref_width == 0u || req.guest_ref_height == 0u ||
        !std::isfinite(req.vfov_rad) || req.vfov_rad <= 0.0 || req.vfov_rad >= kPi) {
        res.valid = false;
        return res;
    }

    res.valid = true;
    res.drawable_rect = {0, 0, static_cast<int32_t>(req.out_width), static_cast<int32_t>(req.out_height)};
    res.drawable_aspect = static_cast<double>(req.out_width) / static_cast<double>(req.out_height);
    res.vfov_rad = req.vfov_rad;
    res.hfov_43_rad = compute_hfov_rad(req.vfov_rad, kAspect4x3);
    res.guest_width_untouched = true; /* Guest 0x8009F7A8 is NEVER mutated. */

    /* Step 1: Determine requested composition canvas before shot-width clamping. */
    UwRectI requested_canvas = res.drawable_rect;
    double requested_aspect = kAspect4x3;

    if (!req.remaster_enabled) {
        requested_canvas = fit_rect_ratio(res.drawable_rect, 4ull, 3ull);
        requested_aspect = kAspect4x3;
    } else {
        switch (req.aspect_request) {
            case DisplayAspectRequest::Aspect4x3:
                requested_canvas = fit_rect_ratio(res.drawable_rect, 4ull, 3ull);
                requested_aspect = kAspect4x3;
                break;

            case DisplayAspectRequest::Aspect16x9:
                requested_canvas = fit_rect_ratio(res.drawable_rect, 16ull, 9ull);
                requested_aspect = kAspect16x9;
                break;

            case DisplayAspectRequest::Aspect21x9:
                if (res.drawable_aspect >= kAspect21x9MinPanel &&
                    res.drawable_aspect <= kAspect21x9MaxPanel) {
                    requested_canvas = res.drawable_rect;
                    requested_aspect = res.drawable_aspect;
                } else {
                    requested_canvas = fit_rect_ratio(res.drawable_rect, 64ull, 27ull);
                    requested_aspect = kAspect21x9Nominal;
                }
                break;

            case DisplayAspectRequest::Aspect32x9:
                requested_canvas = fit_rect_ratio(res.drawable_rect, 32ull, 9ull);
                requested_aspect = kAspect32x9;
                break;

            case DisplayAspectRequest::Fit:
                /* Preserve full 4:3 composition on displays narrower than 4:3;
                 * expand horizontally on 4:3 and wider displays. */
                if (static_cast<uint64_t>(req.out_width) * 3ull <
                    static_cast<uint64_t>(req.out_height) * 4ull) {
                    requested_canvas = fit_rect_ratio(res.drawable_rect, 4ull, 3ull);
                    requested_aspect = kAspect4x3;
                } else {
                    requested_canvas = res.drawable_rect;
                    requested_aspect = res.drawable_aspect;
                }
                break;

            default:
                requested_canvas = fit_rect_ratio(res.drawable_rect, 4ull, 3ull);
                requested_aspect = kAspect4x3;
                break;
        }
    }
    res.requested_aspect = requested_aspect;

    /* Step 2: Look up arena & shot review status. */
    const ArenaUltrawideSet *arena = find_arena(req.arena_id);
    const ShotContinuationSpec *shot = nullptr;
    if (arena) {
        res.arena_found = true;
        const size_t sidx = static_cast<size_t>(req.shot_class);
        if (sidx < static_cast<size_t>(ShotClass::Count) && arena->has_shot[sidx]) {
            shot = &arena->shots[sidx];
            res.shot_reviewed = shot->reviewed;
            res.max_reviewed_aspect = shot->reviewed ? shot->max_reviewed_aspect : AspectTier::Aspect4x3;
        } else {
            res.shot_reviewed = false;
            res.max_reviewed_aspect = AspectTier::Aspect4x3;
        }
    } else {
        res.arena_found = false;
        res.shot_reviewed = false;
        res.max_reviewed_aspect = AspectTier::Aspect4x3;
    }

    /* Step 3: Enforce M4 #4 shot-width constraint if requested width exceeds
     * the last reviewed aspect tier for this (arena, shot_class). */
    UwRectI effective_canvas = requested_canvas;
    double effective_aspect = requested_aspect;

    if (req.remaster_enabled && aspect_exceeds_tier(requested_aspect, res.max_reviewed_aspect)) {
        res.clamped_to_reviewed_width = true;
        ++incomplete_coverage_fallbacks_;
        const std::string key = req.arena_id + ":" + shot_class_to_string(req.shot_class);
        ++fallbacks_by_key_[key];
        res.incomplete_coverage_fallback_seq = incomplete_coverage_fallbacks_;

        switch (res.max_reviewed_aspect) {
            case AspectTier::Aspect4x3:
                effective_canvas = fit_rect_ratio(requested_canvas, 4ull, 3ull);
                effective_aspect = kAspect4x3;
                break;
            case AspectTier::Aspect16x9:
                effective_canvas = fit_rect_ratio(requested_canvas, 16ull, 9ull);
                effective_aspect = kAspect16x9;
                break;
            case AspectTier::Aspect21x9:
                effective_canvas = fit_rect_ratio(requested_canvas, 64ull, 27ull);
                effective_aspect = kAspect21x9Nominal;
                break;
            case AspectTier::Aspect32x9:
                effective_canvas = fit_rect_ratio(requested_canvas, 32ull, 9ull);
                effective_aspect = kAspect32x9;
                break;
        }

        if (!res.arena_found) {
            res.clamp_reason = "unknown_arena_clamped_to_4:3";
        } else if (!res.shot_reviewed) {
            res.clamp_reason = "unreviewed_shot_clamped_to_4:3";
        } else {
            res.clamp_reason = std::string("requested_aspect_exceeds_max_reviewed_") +
                               aspect_tier_to_string(res.max_reviewed_aspect);
        }
    } else {
        res.clamped_to_reviewed_width = false;
        res.incomplete_coverage_fallback_seq = incomplete_coverage_fallbacks_;
        effective_aspect = (effective_canvas.h > 0)
                               ? (static_cast<double>(effective_canvas.w) /
                                  static_cast<double>(effective_canvas.h))
                               : kAspect4x3;
    }

    res.effective_canvas = effective_canvas;
    res.effective_canvas_f = {
        static_cast<double>(effective_canvas.x),
        static_cast<double>(effective_canvas.y),
        static_cast<double>(effective_canvas.w),
        static_cast<double>(effective_canvas.h)
    };
    res.effective_aspect = effective_aspect;

    /* Step 4: Vertical-FOV-invariant horizontal FOV & central 4:3 crop metrics. */
    res.hfov_effective_rad = compute_hfov_rad(res.vfov_rad, res.effective_aspect);
    res.reveal_factor = std::max(1.0, res.effective_aspect / kAspect4x3);

    res.safe_43_rect = (res.effective_aspect > kAspect4x3 + kAspectEps)
                           ? center_band_in_rect(effective_canvas, 1, kAspect4x3)
                           : effective_canvas;

    const int32_t wl = res.safe_43_rect.x - effective_canvas.x;
    const int32_t rx = res.safe_43_rect.x + res.safe_43_rect.w;
    const int32_t wr = (effective_canvas.x + effective_canvas.w) - rx;
    res.wing_left = {effective_canvas.x, effective_canvas.y, std::max<int32_t>(0, wl), wl > 0 ? effective_canvas.h : 0};
    res.wing_right = {rx, effective_canvas.y, std::max<int32_t>(0, wr), wr > 0 ? effective_canvas.h : 0};

    if (effective_canvas.x > 0) {
        res.constraint_pillar_left = {0, 0, effective_canvas.x, static_cast<int32_t>(req.out_height)};
        const int32_t prx = effective_canvas.x + effective_canvas.w;
        res.constraint_pillar_right = {prx, 0, static_cast<int32_t>(req.out_width) - prx,
                                       static_cast<int32_t>(req.out_height)};
    }
    if (effective_canvas.y > 0) {
        res.outer_letter_top = {0, 0, static_cast<int32_t>(req.out_width), effective_canvas.y};
        const int32_t lby = effective_canvas.y + effective_canvas.h;
        res.outer_letter_bottom = {0, lby, static_cast<int32_t>(req.out_width),
                                   static_cast<int32_t>(req.out_height) - lby};
    }

    res.guest_par = kAspect4x3 / (static_cast<double>(req.guest_ref_width) /
                                  static_cast<double>(req.guest_ref_height));
    const double exact_safe_43_w = res.effective_canvas_f.h * kAspect4x3;
    res.central_43_scale_x = exact_safe_43_w / static_cast<double>(req.guest_ref_width);
    res.central_43_scale_y = res.effective_canvas_f.h / static_cast<double>(req.guest_ref_height);
    res.circle_aspect_ratio = (res.central_43_scale_x / res.guest_par) / res.central_43_scale_y;

    /* Step 5: Compute centered 16:9 HUD safe band & 4-player meter row. */
    res.hud = compute_hud_safe_band(effective_canvas, req.hud_policy, req.hud_inset_norm);

    /* Step 6: Resolve non-playable continuation meshes & occluders (Remaster only). */
    if (req.remaster_enabled && arena && shot) {
        std::unordered_map<std::string, const ContinuationVolume *> by_id;
        by_id.reserve(arena->volumes.size());
        for (const auto &v : arena->volumes) {
            by_id[v.id] = &v;
        }

        auto append_volume = [&](const ContinuationVolume &v) {
            if (!validate_continuation_volume(v, arena->playable_bounds_min, arena->playable_bounds_max, nullptr)) {
                return;
            }
            res.active_volumes.push_back(v);
            res.meshes.push_back(build_volume_mesh(v));
            res.occluders.push_back(build_volume_occluder(v));
        };

        for (const auto &vid : shot->volume_ids) {
            auto it = by_id.find(vid);
            if (it != by_id.end()) {
                append_volume(*it->second);
            }
        }
        for (const auto &iv : shot->inline_volumes) {
            append_volume(iv);
        }
    }

    /* Step 7: Summarize enforced M4 #4 safety invariants. */
    res.all_non_playable = true;
    res.zero_gameplay_collision_mutation = true;
    res.zero_ai_perception_mutation = true;
    res.zero_invented_exits = true;
    res.zero_mirrored_fighters = true;
    for (const auto &v : res.active_volumes) {
        if (!v.non_playable || v.collision_role != CollisionRole::NonPlayable) {
            res.all_non_playable = false;
        }
        if (v.alters_gameplay_collision || (v.pass_flags & kUwPassGameplayCollision) != 0u) {
            res.zero_gameplay_collision_mutation = false;
        }
        if (v.alters_ai_perception || (v.pass_flags & kUwPassAiPerception) != 0u) {
            res.zero_ai_perception_mutation = false;
        }
        if (v.invented_exit) res.zero_invented_exits = false;
        if (v.mirrors_fighters) res.zero_mirrored_fighters = false;
    }

    return res;
}

VoidExposureReport UltrawideSetRegistry::verify_void_exposure(
    const ResolvedUltrawideComposition &comp,
    const ShotCameraPreset &camera,
    bool include_continuations,
    uint32_t grid_cols,
    uint32_t grid_rows) const {
    VoidExposureReport report{};
    if (!comp.valid || grid_cols < 2u || grid_rows < 2u) {
        return report;
    }

    const ArenaUltrawideSet *arena = find_arena(comp.arena_id);
    if (!arena) {
        return report;
    }

    report.grid_cols = grid_cols;
    report.grid_rows = grid_rows;

    /* Check none of the resolved continuation volumes intrudes into playable space. */
    for (const auto &v : comp.active_volumes) {
        if (aabb_intrudes_playable_interior(v.bounds_min, v.bounds_max,
                                            arena->playable_bounds_min,
                                            arena->playable_bounds_max, 1e-4)) {
            report.continuation_intrudes_playable_zone = true;
            break;
        }
    }

    /* Construct original open-set PS1 arena slabs (floor + back wall + partial side returns). */
    struct Slab {
        UwVec3 bmin;
        UwVec3 bmax;
    };
    std::vector<Slab> orig_slabs;
    const UwVec3 &omin = arena->original_set_min;
    const UwVec3 &omax = arena->original_set_max;
    /* Playable floor */
    orig_slabs.push_back({{arena->playable_bounds_min.x, -0.05, arena->playable_bounds_min.z},
                          {arena->playable_bounds_max.x,  0.0,  arena->playable_bounds_max.z}});
    /* Original back wall (-Z) */
    orig_slabs.push_back({{omin.x, omin.y, omin.z - 0.15}, {omax.x, omax.y, omin.z}});
    /* Original partial left side wall (-X) */
    orig_slabs.push_back({{omin.x - 0.15, omin.y, omin.z}, {omin.x, omax.y, omax.z}});
    /* Original partial right side wall (+X) */
    orig_slabs.push_back({{omax.x, omin.y, omin.z}, {omax.x + 0.15, omax.y, omax.z}});
    if (arena->original_has_front_wall) {
        orig_slabs.push_back({{omin.x, omin.y, omax.z}, {omax.x, omax.y, omax.z + 0.15}});
    }

    const UwVec3 fwd = vec3_normalize(vec3_sub(camera.target, camera.eye));
    const UwVec3 right = vec3_normalize(vec3_cross(fwd, camera.up));
    const UwVec3 up = vec3_cross(right, fwd);

    const double half_h = std::tan(comp.vfov_rad * 0.5);
    const double half_w = std::tan(comp.hfov_effective_rad * 0.5);
    const double half_w_43 = std::tan(comp.hfov_43_rad * 0.5);

    constexpr double kRayTMin = 1e-4;
    constexpr double kRayTMax = 1e4;

    for (uint32_t row = 0u; row < grid_rows; ++row) {
        const double v = -0.995 + 1.99 * (static_cast<double>(row) / static_cast<double>(grid_rows - 1u));
        for (uint32_t col = 0u; col < grid_cols; ++col) {
            const double u = -0.995 + 1.99 * (static_cast<double>(col) / static_cast<double>(grid_cols - 1u));
            ++report.total_rays;

            const bool is_wing = (std::fabs(u) * half_w) > (half_w_43 + 1e-6);
            if (is_wing) ++report.wing_rays;

            const UwVec3 ray_dir = vec3_normalize({
                fwd.x + u * half_w * right.x + v * half_h * up.x,
                fwd.y + u * half_w * right.y + v * half_h * up.y,
                fwd.z + u * half_w * right.z + v * half_h * up.z
            });

            double best_orig = kRayTMax;
            bool hit_orig = false;
            for (const auto &slab : orig_slabs) {
                double t = kRayTMax;
                if (ray_intersects_aabb(camera.eye, ray_dir, slab.bmin, slab.bmax, kRayTMin, best_orig, t)) {
                    hit_orig = true;
                    best_orig = t;
                }
            }

            double best_cont = kRayTMax;
            bool hit_cont = false;
            if (include_continuations) {
                for (const auto &occ : comp.occluders) {
                    /* Alpha-cutout grates do NOT mask voids by themselves: rays must hit
                     * an opaque backing wall / dark recess behind them! */
                    if (!occ.blocks_visibility || occ.alpha_cutout) continue;
                    double t = kRayTMax;
                    if (ray_intersects_aabb(camera.eye, ray_dir, occ.bounds_min, occ.bounds_max,
                                            kRayTMin, best_cont, t)) {
                        hit_cont = true;
                        best_cont = t;
                    }
                }
            }

            if (hit_orig && (!hit_cont || best_orig <= best_cont)) {
                ++report.hit_playable_set_rays;
            } else if (hit_cont) {
                ++report.hit_continuation_rays;
            } else {
                ++report.exposed_void_rays;
                if (is_wing) ++report.wing_void_rays;
            }
        }
    }

    report.void_fraction = (report.total_rays > 0u)
                               ? (static_cast<double>(report.exposed_void_rays) /
                                  static_cast<double>(report.total_rays))
                               : 1.0;
    report.void_free = (report.exposed_void_rays == 0u) && !report.continuation_intrudes_playable_zone;
    return report;
}

bool UltrawideSetRegistry::verify_camera_unobstructed(const ResolvedUltrawideComposition &comp,
                                                      const ShotCameraPreset &camera) const {
    const UwVec3 delta = vec3_sub(camera.target, camera.eye);
    const double dist = vec3_len(delta);
    if (dist <= 1e-6) return false;
    const UwVec3 dir = {delta.x / dist, delta.y / dist, delta.z / dist};

    for (const auto &occ : comp.occluders) {
        if (point_inside_aabb(camera.eye, occ.bounds_min, occ.bounds_max, 0.05)) {
            return false;
        }
        double t = 0.0;
        if (ray_intersects_aabb(camera.eye, dir, occ.bounds_min, occ.bounds_max, 1e-4, dist - 1e-3, t)) {
            return false;
        }
    }
    return true;
}

uint64_t UltrawideSetRegistry::incomplete_coverage_fallbacks_for(const std::string &arena_id,
                                                                 ShotClass shot) const {
    const std::string key = arena_id + ":" + shot_class_to_string(shot);
    auto it = fallbacks_by_key_.find(key);
    return (it != fallbacks_by_key_.end()) ? it->second : 0u;
}

void UltrawideSetRegistry::reset_fallback_counters() noexcept {
    incomplete_coverage_fallbacks_ = 0u;
    fallbacks_by_key_.clear();
}

CoverageSummary UltrawideSetRegistry::coverage_summary() const {
    CoverageSummary s{};
    s.total_arenas = static_cast<uint32_t>(arenas_.size());
    s.incomplete_coverage_fallbacks = incomplete_coverage_fallbacks_;
    for (const auto &a : arenas_) {
        for (size_t i = 0; i < static_cast<size_t>(ShotClass::Count); ++i) {
            ++s.total_shot_slots;
            if (!a.has_shot[i] || !a.shots[i].reviewed) {
                ++s.unreviewed;
                continue;
            }
            switch (a.shots[i].max_reviewed_aspect) {
                case AspectTier::Aspect32x9: ++s.reviewed_32_9; break;
                case AspectTier::Aspect21x9: ++s.reviewed_21_9; break;
                case AspectTier::Aspect16x9: ++s.reviewed_16_9; break;
                case AspectTier::Aspect4x3:  ++s.reviewed_4_3;  break;
            }
        }
    }
    return s;
}

} /* namespace tk::remaster */

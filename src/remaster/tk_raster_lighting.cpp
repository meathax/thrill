#include "tk_raster_lighting.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <sstream>

namespace tk::remaster {

namespace {

inline constexpr float kPi = 3.14159265358979323846f;
inline constexpr float kDegToRad = kPi / 180.0f;

float clampf(float v, float lo, float hi) {
    return std::max(lo, std::min(hi, v));
}

bool is_finite_f(double v) {
    return std::isfinite(v);
}

uint64_t fnv1a_64(const std::string &s) {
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
        if (err) *err = "failed to open file: " + path;
        return false;
    }
    std::ostringstream ss;
    ss << ifs.rdbuf();
    if (ifs.bad()) {
        if (err) *err = "failed while reading file: " + path;
        return false;
    }
    out = ss.str();
    return true;
}

bool is_valid_hex_sha256(const std::string &s) {
    if (s.size() != 64u) return false;
    for (unsigned char c : s) {
        if (!std::isxdigit(c)) return false;
    }
    return true;
}

bool parse_hex_u32(const std::string &s, uint32_t &out) {
    if (s.size() < 3u || s[0] != '0' || (s[1] != 'x' && s[1] != 'X')) {
        return false;
    }
    uint64_t acc = 0u;
    for (size_t i = 2; i < s.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        uint32_t d = 0u;
        if (c >= '0' && c <= '9') d = static_cast<uint32_t>(c - '0');
        else if (c >= 'a' && c <= 'f') d = static_cast<uint32_t>(10 + (c - 'a'));
        else if (c >= 'A' && c <= 'F') d = static_cast<uint32_t>(10 + (c - 'A'));
        else return false;
        acc = (acc << 4u) | d;
        if (acc > 0xFFFFFFFFull) return false;
    }
    out = static_cast<uint32_t>(acc);
    return true;
}

/* =========================================================================
 * Strict RFC-8259 Recursive-Descent JSON Parser (Zero External Deps)
 * ========================================================================= */

struct JsonValue {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool bool_val = false;
    double num_val = 0.0;
    std::string str_val;
    std::vector<JsonValue> arr_val;
    std::unordered_map<std::string, JsonValue> obj_val;

    bool is_object() const { return type == Type::Object; }
    bool is_array() const { return type == Type::Array; }
    bool is_string() const { return type == Type::String; }
    bool is_number() const { return type == Type::Number; }
    bool is_bool() const { return type == Type::Bool; }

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
    static constexpr int kMaxDepth = 64;

    void skip_ws() {
        while (pos_ < src_.size()) {
            char c = src_[pos_];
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
        char c = src_[pos_];
        if (c == '{') return parse_object(out, depth + 1, err);
        if (c == '[') return parse_array(out, depth + 1, err);
        if (c == '"') {
            out = JsonValue{};
            out.type = JsonValue::Type::String;
            return parse_string(out.str_val, err);
        }
        if (c == 't' && src_.compare(pos_, 4, "true") == 0) {
            pos_ += 4;
            out = JsonValue{};
            out.type = JsonValue::Type::Bool;
            out.bool_val = true;
            return true;
        }
        if (c == 'f' && src_.compare(pos_, 5, "false") == 0) {
            pos_ += 5;
            out = JsonValue{};
            out.type = JsonValue::Type::Bool;
            out.bool_val = false;
            return true;
        }
        if (c == 'n' && src_.compare(pos_, 4, "null") == 0) {
            pos_ += 4;
            out = JsonValue{};
            out.type = JsonValue::Type::Null;
            return true;
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            return parse_number(out, err);
        }
        err = std::string("unexpected token '") + c + "' at byte " + std::to_string(pos_);
        return false;
    }

    bool parse_object(JsonValue &out, int depth, std::string &err) {
        out = JsonValue{};
        out.type = JsonValue::Type::Object;
        ++pos_; /* '{' */
        skip_ws();
        if (pos_ < src_.size() && src_[pos_] == '}') {
            ++pos_;
            return true;
        }
        while (true) {
            skip_ws();
            if (pos_ >= src_.size() || src_[pos_] != '"') {
                err = "expected object key string at byte " + std::to_string(pos_);
                return false;
            }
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
                err = "expected ',' or '}' in object at byte " + std::to_string(pos_);
                return false;
            }
            ++pos_;
        }
    }

    bool parse_array(JsonValue &out, int depth, std::string &err) {
        out = JsonValue{};
        out.type = JsonValue::Type::Array;
        ++pos_; /* '[' */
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
                err = "expected ',' or ']' in array at byte " + std::to_string(pos_);
                return false;
            }
            ++pos_;
        }
    }

    bool parse_string(std::string &out, std::string &err) {
        out.clear();
        ++pos_; /* '"' */
        while (pos_ < src_.size()) {
            char c = src_[pos_++];
            if (c == '"') return true;
            if (static_cast<unsigned char>(c) < 0x20u) {
                err = "unescaped control character in JSON string";
                return false;
            }
            if (c == '\\') {
                if (pos_ >= src_.size()) {
                    err = "unterminated escape in JSON string";
                    return false;
                }
                char esc = src_[pos_++];
                switch (esc) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        if (pos_ + 4u > src_.size()) {
                            err = "truncated \\uXXXX escape";
                            return false;
                        }
                        uint32_t cp = 0u;
                        for (int i = 0; i < 4; ++i) {
                            unsigned char hc = static_cast<unsigned char>(src_[pos_++]);
                            cp <<= 4u;
                            if (hc >= '0' && hc <= '9') cp |= static_cast<uint32_t>(hc - '0');
                            else if (hc >= 'a' && hc <= 'f') cp |= static_cast<uint32_t>(10 + hc - 'a');
                            else if (hc >= 'A' && hc <= 'F') cp |= static_cast<uint32_t>(10 + hc - 'A');
                            else {
                                err = "invalid hex digit in \\uXXXX escape";
                                return false;
                            }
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

    bool parse_number(JsonValue &out, std::string &err) {
        const size_t start = pos_;
        if (src_[pos_] == '-') ++pos_;
        if (pos_ >= src_.size() || !std::isdigit(static_cast<unsigned char>(src_[pos_]))) {
            err = "invalid JSON number";
            return false;
        }
        if (src_[pos_] == '0') {
            ++pos_;
        } else {
            while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) {
                ++pos_;
            }
        }
        if (pos_ < src_.size() && src_[pos_] == '.') {
            ++pos_;
            if (pos_ >= src_.size() || !std::isdigit(static_cast<unsigned char>(src_[pos_]))) {
                err = "invalid fractional JSON number";
                return false;
            }
            while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) {
                ++pos_;
            }
        }
        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) ++pos_;
            if (pos_ >= src_.size() || !std::isdigit(static_cast<unsigned char>(src_[pos_]))) {
                err = "invalid exponent in JSON number";
                return false;
            }
            while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) {
                ++pos_;
            }
        }
        const std::string sub = src_.substr(start, pos_ - start);
        char *endp = nullptr;
        double v = std::strtod(sub.c_str(), &endp);
        if (!endp || *endp != '\0' || !is_finite_f(v)) {
            err = "non-finite or malformed JSON number: " + sub;
            return false;
        }
        out = JsonValue{};
        out.type = JsonValue::Type::Number;
        out.num_val = v;
        return true;
    }

    const std::string &src_;
    size_t pos_ = 0u;
};

/* JSON extraction helpers with strict type & bounds checking */
bool req_string(const JsonValue &obj, const char *key, std::string &out, std::string &err) {
    const JsonValue *v = obj.field(key);
    if (!v || !v->is_string()) {
        err = std::string("missing or non-string field '") + key + "'";
        return false;
    }
    out = v->str_val;
    return true;
}

bool req_bool(const JsonValue &obj, const char *key, bool &out, std::string &err) {
    const JsonValue *v = obj.field(key);
    if (!v || !v->is_bool()) {
        err = std::string("missing or non-bool field '") + key + "'";
        return false;
    }
    out = v->bool_val;
    return true;
}

bool req_float(const JsonValue &obj, const char *key, float &out, std::string &err) {
    const JsonValue *v = obj.field(key);
    if (!v || !v->is_number() || !is_finite_f(v->num_val)) {
        err = std::string("missing or non-finite number field '") + key + "'";
        return false;
    }
    out = static_cast<float>(v->num_val);
    return true;
}

bool req_u32(const JsonValue &obj, const char *key, uint32_t &out, std::string &err) {
    const JsonValue *v = obj.field(key);
    if (!v || !v->is_number() || !is_finite_f(v->num_val) || v->num_val < 0.0 ||
        v->num_val > static_cast<double>(0xFFFFFFFFu)) {
        err = std::string("missing or invalid uint32 field '") + key + "'";
        return false;
    }
    out = static_cast<uint32_t>(std::llround(v->num_val));
    return true;
}

bool req_vec2(const JsonValue &obj, const char *key, TkVec2 &out, std::string &err) {
    const JsonValue *v = obj.field(key);
    if (!v || !v->is_array() || v->arr_val.size() != 2u ||
        !v->arr_val[0].is_number() || !v->arr_val[1].is_number()) {
        err = std::string("missing or invalid vec2 field '") + key + "'";
        return false;
    }
    out.x = static_cast<float>(v->arr_val[0].num_val);
    out.y = static_cast<float>(v->arr_val[1].num_val);
    return true;
}

bool req_vec3(const JsonValue &obj, const char *key, TkVec3 &out, std::string &err) {
    const JsonValue *v = obj.field(key);
    if (!v || !v->is_array() || v->arr_val.size() != 3u ||
        !v->arr_val[0].is_number() || !v->arr_val[1].is_number() || !v->arr_val[2].is_number()) {
        err = std::string("missing or invalid vec3 field '") + key + "'";
        return false;
    }
    out.x = static_cast<float>(v->arr_val[0].num_val);
    out.y = static_cast<float>(v->arr_val[1].num_val);
    out.z = static_cast<float>(v->arr_val[2].num_val);
    return true;
}

bool parse_emitter_type(const std::string &s, TkEmitterType &out) {
    if (s == "area_rect") { out = TkEmitterType::AreaRect; return true; }
    if (s == "area_strip") { out = TkEmitterType::AreaStrip; return true; }
    if (s == "spot") { out = TkEmitterType::Spot; return true; }
    if (s == "point") { out = TkEmitterType::Point; return true; }
    if (s == "directional") { out = TkEmitterType::Directional; return true; }
    return false;
}

bool parse_arena_json(const JsonValue &root, TkArenaLightingPack &out, std::string &err) {
    if (!root.is_object()) {
        err = "arena pack root is not a JSON object";
        return false;
    }
    std::string pack_type;
    if (!req_u32(root, "schema_version", out.schema_version, err)) return false;
    if (out.schema_version != 1u) {
        err = "unsupported arena pack schema_version";
        return false;
    }
    if (!req_string(root, "pack_type", pack_type, err) || pack_type != "arena_lighting") {
        err = "pack_type must be 'arena_lighting'";
        return false;
    }
    if (!req_string(root, "revision_key", out.revision_key, err) ||
        out.revision_key != kCanonicalRevisionKey) {
        err = "revision_key mismatch (expected tk-us-19981013-uncensored)";
        return false;
    }
    if (!req_string(root, "disc_probe_key", out.disc_probe_key, err)) return false;
    if (!req_string(root, "arena_id", out.arena_id, err) || out.arena_id.empty()) {
        err = "arena_id must be non-empty";
        return false;
    }
    if (!req_string(root, "display_name", out.display_name, err)) return false;
    if (!req_u32(root, "pilot_rank", out.pilot_rank, err)) return false;
    if (!req_string(root, "status", out.status, err)) return false;

    /* Exposure */
    const JsonValue *exp = root.field("exposure");
    if (!exp || !exp->is_object()) { err = "missing exposure object"; return false; }
    if (!req_bool(*exp, "locked", out.exposure.locked, err)) return false;
    if (!req_float(*exp, "ev100", out.exposure.ev100, err)) return false;
    if (!req_float(*exp, "min_ev", out.exposure.min_ev, err)) return false;
    if (!req_float(*exp, "max_ev", out.exposure.max_ev, err)) return false;
    if (!req_float(*exp, "reference_irradiance", out.exposure.reference_irradiance, err)) return false;
    if (!req_float(*exp, "bloom_threshold", out.exposure.bloom_threshold, err)) return false;
    if (!req_float(*exp, "bloom_intensity", out.exposure.bloom_intensity, err)) return false;
    if (!req_float(*exp, "bloom_clamp_max", out.exposure.bloom_clamp_max, err)) return false;
    if (!req_float(*exp, "hdr_paper_white_nits", out.exposure.hdr_paper_white_nits, err)) return false;
    if (!req_float(*exp, "hdr_peak_nits", out.exposure.hdr_peak_nits, err)) return false;
    if (out.exposure.reference_irradiance <= 0.0f || out.exposure.min_ev > out.exposure.max_ev ||
        out.exposure.bloom_clamp_max < 0.0f) {
        err = "invalid exposure bounds";
        return false;
    }

    /* Colour grade */
    const JsonValue *cg = root.field("colour_grade");
    if (!cg || !cg->is_object()) { err = "missing colour_grade object"; return false; }
    if (!req_vec3(*cg, "lift", out.colour_grade.lift, err)) return false;
    if (!req_vec3(*cg, "gamma", out.colour_grade.gamma, err)) return false;
    if (!req_vec3(*cg, "gain", out.colour_grade.gain, err)) return false;
    if (!req_float(*cg, "saturation", out.colour_grade.saturation, err)) return false;
    if (!req_float(*cg, "contrast", out.colour_grade.contrast, err)) return false;
    if (!req_bool(*cg, "preserve_stage_vs_blood_red", out.colour_grade.preserve_stage_vs_blood_red, err)) return false;

    /* Probe grid */
    const JsonValue *pg = root.field("probe_grid");
    if (!pg || !pg->is_object()) { err = "missing probe_grid object"; return false; }
    if (!req_vec3(*pg, "origin", out.probe_grid.origin, err)) return false;
    if (!req_vec3(*pg, "cell_size", out.probe_grid.cell_size, err)) return false;
    const JsonValue *cnts = pg->field("counts");
    if (!cnts || !cnts->is_array() || cnts->arr_val.size() != 3u) {
        err = "invalid probe_grid.counts";
        return false;
    }
    for (int i = 0; i < 3; ++i) {
        if (!cnts->arr_val[i].is_number() || cnts->arr_val[i].num_val < 2.0 || cnts->arr_val[i].num_val > 64.0) {
            err = "probe_grid.counts must be in [2, 64]";
            return false;
        }
        out.probe_grid.counts[i] = static_cast<uint32_t>(std::llround(cnts->arr_val[i].num_val));
    }
    if (out.probe_grid.cell_size.x <= 0.0f || out.probe_grid.cell_size.y <= 0.0f ||
        out.probe_grid.cell_size.z <= 0.0f) {
        err = "probe_grid.cell_size must be positive";
        return false;
    }
    if (!req_float(*pg, "indirect_scale", out.probe_grid.indirect_scale, err)) return false;
    if (!req_float(*pg, "wall_leak_bias", out.probe_grid.wall_leak_bias, err)) return false;
    if (!req_vec3(*pg, "pt_color_target_rgb", out.probe_grid.pt_color_target_rgb, err)) return false;
    if (!req_float(*pg, "sky_contribution", out.probe_grid.sky_contribution, err)) return false;

    /* Emitters */
    const JsonValue *em_arr = root.field("emitters");
    if (!em_arr || !em_arr->is_array() || em_arr->arr_val.empty()) {
        err = "emitters must be a non-empty array";
        return false;
    }
    out.emitters.clear();
    std::unordered_map<std::string, bool> seen_ids;
    for (const JsonValue &ev : em_arr->arr_val) {
        if (!ev.is_object()) { err = "emitter element is not an object"; return false; }
        TkEmitterDesc em;
        std::string type_str;
        if (!req_string(ev, "id", em.id, err) || em.id.empty()) { err = "emitter id missing"; return false; }
        if (seen_ids.count(em.id)) { err = "duplicate emitter id: " + em.id; return false; }
        seen_ids[em.id] = true;
        if (!req_string(ev, "type", type_str, err) || !parse_emitter_type(type_str, em.type)) {
            err = "invalid emitter type: " + type_str;
            return false;
        }
        const JsonValue *tr = ev.field("transform");
        if (!tr || !tr->is_object()) { err = "emitter missing transform"; return false; }
        if (!req_vec3(*tr, "position", em.position, err)) return false;
        if (!req_vec3(*tr, "direction", em.direction, err)) return false;
        if (!req_vec3(*tr, "up", em.up, err)) return false;
        em.direction = vec3_normalize(em.direction);
        em.up = vec3_normalize(em.up);
        if (!req_string(ev, "bone_attachment", em.bone_attachment, err)) return false;
        if (!req_vec2(ev, "extent", em.extent, err)) return false;
        if (!req_vec3(ev, "color_rgb", em.color_rgb, err)) return false;
        if (!req_float(ev, "intensity", em.intensity, err)) return false;
        if (!req_float(ev, "falloff_radius", em.falloff_radius, err)) return false;
        if (!req_float(ev, "falloff_exponent", em.falloff_exponent, err)) return false;
        if (!req_float(ev, "inner_cone_deg", em.inner_cone_deg, err)) return false;
        if (!req_float(ev, "outer_cone_deg", em.outer_cone_deg, err)) return false;
        if (em.intensity < 0.0f || em.falloff_radius <= 0.0f || em.falloff_exponent <= 0.0f ||
            em.extent.x <= 0.0f || em.extent.y <= 0.0f) {
            err = "invalid emitter physical bounds for " + em.id;
            return false;
        }
        const JsonValue *layers = ev.field("affected_layers");
        if (!layers || !layers->is_array()) { err = "emitter missing affected_layers"; return false; }
        em.affected_layers = TK_LAYER_NONE;
        for (const JsonValue &lv : layers->arr_val) {
            if (!lv.is_string()) { err = "non-string layer entry"; return false; }
            if (lv.str_val == "arena") em.affected_layers |= TK_LAYER_ARENA;
            else if (lv.str_val == "fighters") em.affected_layers |= TK_LAYER_FIGHTERS;
            else if (lv.str_val == "blood") em.affected_layers |= TK_LAYER_BLOOD;
            else if (lv.str_val == "props") em.affected_layers |= TK_LAYER_PROPS;
            else { err = "unknown layer: " + lv.str_val; return false; }
        }
        if (!req_bool(ev, "casts_shadows", em.casts_shadows, err)) return false;
        if (!req_u32(ev, "shadow_priority", em.shadow_priority, err)) return false;
        if (!req_u32(ev, "shadow_resolution", em.shadow_resolution, err)) return false;
        if (!req_float(ev, "shadow_bias_normal", em.shadow_bias_normal, err)) return false;
        if (!req_float(ev, "shadow_bias_slope", em.shadow_bias_slope, err)) return false;
        if (!req_bool(ev, "alpha_aware_caster", em.alpha_aware_caster, err)) return false;
        const JsonValue *ts = ev.field("time_signal");
        if (!ts || !ts->is_object()) { err = "emitter missing time_signal"; return false; }
        if (!req_string(*ts, "mode", em.time_signal.mode, err)) return false;
        if (!req_float(*ts, "frequency_hz", em.time_signal.frequency_hz, err)) return false;
        if (!req_float(*ts, "amplitude", em.time_signal.amplitude, err)) return false;
        if (!req_u32(*ts, "seed", em.time_signal.seed, err)) return false;
        out.emitters.push_back(std::move(em));
    }

    /* Fog volumes */
    const JsonValue *fogs = root.field("fog_volumes");
    if (!fogs || !fogs->is_array()) { err = "missing fog_volumes array"; return false; }
    out.fog_volumes.clear();
    for (const JsonValue &fv : fogs->arr_val) {
        if (!fv.is_object()) { err = "fog volume element not an object"; return false; }
        TkFogVolumeDesc fog;
        if (!req_string(fv, "id", fog.id, err) || fog.id.empty()) return false;
        if (!req_vec3(fv, "bounds_min", fog.bounds_min, err)) return false;
        if (!req_vec3(fv, "bounds_max", fog.bounds_max, err)) return false;
        if (!req_float(fv, "density", fog.density, err)) return false;
        if (!req_vec3(fv, "scattering_rgb", fog.scattering_rgb, err)) return false;
        if (!req_float(fv, "extinction", fog.extinction, err)) return false;
        if (!req_float(fv, "anisotropy_g", fog.anisotropy_g, err)) return false;
        if (!req_float(fv, "height_falloff", fog.height_falloff, err)) return false;
        if (!req_string(fv, "source_emitter_id", fog.source_emitter_id, err)) return false;
        if (fog.bounds_min.x >= fog.bounds_max.x || fog.bounds_min.y >= fog.bounds_max.y ||
            fog.bounds_min.z >= fog.bounds_max.z || fog.density < 0.0f) {
            err = "invalid fog bounds or density for " + fog.id;
            return false;
        }
        out.fog_volumes.push_back(std::move(fog));
    }

    /* Rejection guards */
    const JsonValue *rg = root.field("rejection_guards");
    if (!rg || !rg->is_object()) { err = "missing rejection_guards object"; return false; }
    if (!req_float(*rg, "max_skin_green_shift", out.rejection_guards.max_skin_green_shift, err)) return false;
    if (!req_float(*rg, "min_floor_roughness", out.rejection_guards.min_floor_roughness, err)) return false;
    if (!req_float(*rg, "max_bloom_luma", out.rejection_guards.max_bloom_luma, err)) return false;
    if (!req_float(*rg, "max_ambient_lift", out.rejection_guards.max_ambient_lift, err)) return false;
    if (!req_float(*rg, "min_hud_contrast_ratio", out.rejection_guards.min_hud_contrast_ratio, err)) return false;
    if (!req_float(*rg, "preserve_baked_darks_threshold", out.rejection_guards.preserve_baked_darks_threshold, err)) return false;
    const JsonValue *rules = rg->field("rules");
    if (!rules || !rules->is_array()) { err = "missing rejection_guards.rules"; return false; }
    out.rejection_guards.rules.clear();
    for (const JsonValue &rv : rules->arr_val) {
        if (!rv.is_string()) { err = "non-string rejection rule"; return false; }
        out.rejection_guards.rules.push_back(rv.str_val);
    }

    /* Per-arena calibrated defaults for Path Tracing baked-shadow lift (100% backward compatible). */
    if (out.arena_id == "sewer_of_styx") {
        out.pt_albedo_floor = 0.055f;
        out.pt_baked_shadow_lift = 0.18f;
    } else if (out.arena_id == "dantes_cage") {
        out.pt_albedo_floor = 0.050f;
        out.pt_baked_shadow_lift = 0.14f;
    } else if (out.arena_id == "the_crematorium" || out.arena_id == "chamber_of_anguish" ||
               out.arena_id == "sacrificial_ruins" || out.arena_id == "sinners_cell" ||
               out.arena_id == "slaughterhouse_of_flesh") {
        out.pt_albedo_floor = 0.045f;
        out.pt_baked_shadow_lift = 0.11f;
    } else {
        out.pt_albedo_floor = 0.040f;
        out.pt_baked_shadow_lift = 0.08f;
    }

    if (const JsonValue *v = root.field("pt_albedo_floor")) {
        if (!v->is_number() || !is_finite_f(v->num_val) || v->num_val < 0.0 || v->num_val > 0.25) {
            err = "invalid pt_albedo_floor (must be in [0.0, 0.25])";
            return false;
        }
        out.pt_albedo_floor = static_cast<float>(v->num_val);
    }
    if (const JsonValue *v = root.field("pt_baked_shadow_lift")) {
        if (!v->is_number() || !is_finite_f(v->num_val) || v->num_val < 0.0 || v->num_val > 1.0) {
            err = "invalid pt_baked_shadow_lift (must be in [0.0, 1.0])";
            return false;
        }
        out.pt_baked_shadow_lift = static_cast<float>(v->num_val);
    }

    return true;
}

bool parse_materials_json(const JsonValue &root, TkMaterialProfileLibrary &out, std::string &err) {
    if (!root.is_object()) { err = "material profiles root not object"; return false; }
    std::string pack_type;
    if (!req_u32(root, "schema_version", out.schema_version, err) || out.schema_version != 1u) {
        err = "invalid material profiles schema_version";
        return false;
    }
    if (!req_string(root, "pack_type", pack_type, err) || pack_type != "material_surface_profiles") {
        err = "pack_type must be material_surface_profiles";
        return false;
    }
    if (!req_string(root, "revision_key", out.revision_key, err) ||
        out.revision_key != kCanonicalRevisionKey) {
        err = "material profiles revision_key mismatch";
        return false;
    }
    if (!req_string(root, "fallback_policy", out.fallback_policy, err)) return false;
    const JsonValue *profs = root.field("profiles");
    if (!profs || !profs->is_array() || profs->arr_val.empty()) {
        err = "missing profiles array";
        return false;
    }
    out.profiles.clear();
    out.index_by_id.clear();
    for (const JsonValue &pv : profs->arr_val) {
        if (!pv.is_object()) { err = "profile item not object"; return false; }
        TkSurfaceProfile p;
        if (!req_string(pv, "id", p.id, err) || p.id.empty()) return false;
        if (!req_string(pv, "display_name", p.display_name, err)) return false;
        if (!req_float(pv, "roughness_base", p.roughness_base, err)) return false;
        if (!req_float(pv, "roughness_min", p.roughness_min, err)) return false;
        if (!req_float(pv, "roughness_max", p.roughness_max, err)) return false;
        if (!req_float(pv, "metallic", p.metallic, err)) return false;
        if (!req_float(pv, "specular_f0", p.specular_f0, err)) return false;
        if (!req_vec3(pv, "specular_f0_rgb", p.specular_f0_rgb, err)) return false;
        if (!req_float(pv, "normal_relief_scale", p.normal_relief_scale, err)) return false;
        if (!req_bool(pv, "protect_painted_detail", p.protect_painted_detail, err)) return false;
        if (!req_bool(pv, "alpha_cutout_aware", p.alpha_cutout_aware, err)) return false;

        if (p.roughness_min < 0.0f || p.roughness_max > 1.0f ||
            p.roughness_min > p.roughness_base || p.roughness_base > p.roughness_max ||
            p.metallic < 0.0f || p.metallic > 1.0f || p.specular_f0 < 0.0f || p.specular_f0 > 1.0f) {
            err = "out-of-range PBR parameters in surface profile " + p.id;
            return false;
        }

        const JsonValue *disp = pv.field("displacement");
        if (!disp || !disp->is_object()) { err = "missing displacement in " + p.id; return false; }
        if (!req_bool(*disp, "enabled", p.displacement_enabled, err)) return false;
        if (!req_float(*disp, "max_height_units", p.displacement_max_height, err)) return false;
        if (!req_float(*disp, "min_height_units", p.displacement_min_height, err)) return false;
        if (!req_float(*disp, "fade_start_distance", p.displacement_fade_start, err)) return false;
        if (!req_float(*disp, "fade_end_distance", p.displacement_fade_end, err)) return false;
        if (!req_bool(*disp, "fade_zero_at_joints_and_edges", p.displacement_fade_zero_at_joints, err)) return false;

        const JsonValue *irb = pv.field("irradiance_ratio_bounds");
        if (!irb || !irb->is_object()) { err = "missing irradiance_ratio_bounds in " + p.id; return false; }
        if (!req_float(*irb, "min_ratio", p.irradiance_ratio_min, err)) return false;
        if (!req_float(*irb, "max_ratio", p.irradiance_ratio_max, err)) return false;
        if (!req_float(*irb, "baked_highlight_suppress_luma", p.baked_highlight_suppress_luma, err)) return false;
        if (!req_float(*irb, "baked_dark_protect_luma", p.baked_dark_protect_luma, err)) return false;
        if (!req_string(*irb, "albedo_recovery_mode", p.albedo_recovery_mode, err)) return false;
        if (p.irradiance_ratio_min <= 0.0f || p.irradiance_ratio_min > p.irradiance_ratio_max) {
            err = "invalid irradiance_ratio_bounds in " + p.id;
            return false;
        }

        const JsonValue *wet = pv.field("wetness_response");
        if (!wet || !wet->is_object()) { err = "missing wetness_response in " + p.id; return false; }
        if (!req_float(*wet, "wet_roughness_floor", p.wet_roughness_floor, err)) return false;
        if (!req_float(*wet, "wet_darken_factor", p.wet_darken_factor, err)) return false;
        if (!req_vec3(*wet, "absorption_rgb", p.wet_absorption_rgb, err)) return false;
        if (!req_float(*wet, "clearcoat_weight", p.clearcoat_weight, err)) return false;

        p.pt_baked_shadow_lift_scale = (p.id == "fresh_blood") ? 0.25f : 1.0f;
        if (const JsonValue *v = pv.field("pt_baked_shadow_lift_scale")) {
            if (!v->is_number() || !is_finite_f(v->num_val) || v->num_val < 0.0 || v->num_val > 2.0) {
                err = "invalid pt_baked_shadow_lift_scale in " + p.id;
                return false;
            }
            p.pt_baked_shadow_lift_scale = static_cast<float>(v->num_val);
        }

        out.index_by_id[p.id] = out.profiles.size();
        out.profiles.push_back(std::move(p));
    }
    return true;
}

bool parse_finishers_json(const JsonValue &root, TkFinisherBeatLibrary &out, std::string &err) {
    if (!root.is_object()) { err = "finisher beats root not object"; return false; }
    std::string pack_type;
    if (!req_u32(root, "schema_version", out.schema_version, err) || out.schema_version != 1u) {
        err = "invalid finisher beats schema_version";
        return false;
    }
    if (!req_string(root, "pack_type", pack_type, err) || pack_type != "finisher_beat_profiles") {
        err = "pack_type must be finisher_beat_profiles";
        return false;
    }
    if (!req_string(root, "revision_key", out.revision_key, err) ||
        out.revision_key != kCanonicalRevisionKey) {
        err = "finisher beats revision_key mismatch";
        return false;
    }
    std::string base_hex, max_end_hex;
    if (!req_string(root, "shared_overlay_base", base_hex, err) ||
        !parse_hex_u32(base_hex, out.shared_overlay_base) ||
        out.shared_overlay_base != kSharedOverlayLoadBase) {
        err = "shared_overlay_base must be 0x800EEC90";
        return false;
    }
    if (!req_string(root, "shared_region_max_end_exclusive", max_end_hex, err) ||
        !parse_hex_u32(max_end_hex, out.shared_region_max_end_exclusive) ||
        out.shared_region_max_end_exclusive != kMaxFinisherEndExclusive) {
        err = "shared_region_max_end_exclusive must be 0x800F44C0";
        return false;
    }

    const JsonValue *pg = root.field("practice_overlay_conflict_guard");
    if (!pg || !pg->is_object()) { err = "missing practice_overlay_conflict_guard"; return false; }
    std::string prac_end_hex;
    if (!req_string(*pg, "disc_path", out.practice_disc_path, err)) return false;
    if (!req_u32(*pg, "file_bytes", out.practice_file_bytes, err)) return false;
    if (!req_string(*pg, "end_exclusive", prac_end_hex, err) ||
        !parse_hex_u32(prac_end_hex, out.practice_end_exclusive) ||
        out.practice_end_exclusive != kSharedOverlayLoadBase + out.practice_file_bytes) {
        err = "practice_overlay_conflict_guard byte bounds mismatch";
        return false;
    }
    if (!req_string(*pg, "file_sha256", out.practice_file_sha256, err) ||
        !is_valid_hex_sha256(out.practice_file_sha256)) {
        err = "invalid practice_file_sha256";
        return false;
    }

    const JsonValue *ovls = root.field("overlays");
    if (!ovls || !ovls->is_array() || ovls->arr_val.empty()) {
        err = "missing overlays array";
        return false;
    }
    out.overlays.clear();
    out.index_by_id.clear();
    for (const JsonValue &ov : ovls->arr_val) {
        if (!ov.is_object()) { err = "overlay item not object"; return false; }
        TkFinisherOverlayProfile p;
        std::string lb_hex, end_hex, hw_hex;
        if (!req_string(ov, "overlay_id", p.overlay_id, err) || p.overlay_id.empty()) return false;
        if (!req_string(ov, "killer_folder", p.killer_folder, err)) return false;
        if (!req_string(ov, "killer_name", p.killer_name, err)) return false;
        if (!req_string(ov, "disc_path", p.disc_path, err)) return false;
        if (!req_u32(ov, "lba", p.lba, err)) return false;
        if (!req_u32(ov, "file_bytes", p.file_bytes, err) || p.file_bytes < 8u) return false;
        if (!req_string(ov, "load_base", lb_hex, err) || !parse_hex_u32(lb_hex, p.load_base) ||
            p.load_base != kSharedOverlayLoadBase) {
            err = "overlay " + p.overlay_id + " load_base != 0x800EEC90";
            return false;
        }
        if (!req_string(ov, "end_exclusive", end_hex, err) || !parse_hex_u32(end_hex, p.end_exclusive) ||
            p.end_exclusive != p.load_base + p.file_bytes ||
            p.end_exclusive > out.shared_region_max_end_exclusive) {
            err = "overlay " + p.overlay_id + " end_exclusive bounds mismatch";
            return false;
        }
        if (!req_string(ov, "file_sha256", p.file_sha256, err) || !is_valid_hex_sha256(p.file_sha256)) {
            err = "overlay " + p.overlay_id + " invalid file_sha256";
            return false;
        }
        if (!req_u32(ov, "code_offset", p.code_offset, err)) return false;
        if (!req_u32(ov, "code_size", p.code_size, err) || p.code_size + p.code_offset != p.file_bytes) {
            err = "overlay " + p.overlay_id + " code_size + code_offset != file_bytes";
            return false;
        }
        if (!req_string(ov, "code_sha256", p.code_sha256, err) || !is_valid_hex_sha256(p.code_sha256)) {
            err = "overlay " + p.overlay_id + " invalid code_sha256";
            return false;
        }
        if (!req_string(ov, "header_word", hw_hex, err) || !parse_hex_u32(hw_hex, p.header_word)) {
            err = "overlay " + p.overlay_id + " invalid header_word";
            return false;
        }
        if (!req_string(ov, "observation_status", p.observation_status, err)) return false;

        const JsonValue *beats = ov.field("beats");
        if (!beats || !beats->is_array() || beats->arr_val.empty()) {
            err = "overlay " + p.overlay_id + " missing beats";
            return false;
        }
        for (const JsonValue &bv : beats->arr_val) {
            if (!bv.is_object()) { err = "beat not object"; return false; }
            TkFinisherBeat b;
            if (!req_string(bv, "beat_id", b.beat_id, err) || b.beat_id.empty()) return false;
            const JsonValue *att = bv.field("attachment");
            if (!att || !att->is_object()) { err = "beat missing attachment"; return false; }
            if (!req_string(*att, "actor", b.attachment_actor, err)) return false;
            if (!req_string(*att, "bone_anchor", b.bone_anchor, err)) return false;
            if (!req_vec3(*att, "local_offset", b.local_offset, err)) return false;
            if (!req_string(*att, "space", b.attachment_space, err)) return false;

            const JsonValue *fs = bv.field("frame_span");
            if (!fs || !fs->is_object()) { err = "beat missing frame_span"; return false; }
            if (!req_u32(*fs, "start_tick", b.start_tick, err)) return false;
            if (!req_u32(*fs, "end_tick", b.end_tick, err)) return false;
            if (!req_u32(*fs, "cadence_hz", b.cadence_hz, err)) return false;
            if (b.end_tick <= b.start_tick || b.cadence_hz == 0u) {
                err = "invalid beat frame_span in " + b.beat_id;
                return false;
            }
            if (!req_vec3(bv, "release_velocity", b.release_velocity, err)) return false;

            const JsonValue *bc = bv.field("burst_curve");
            if (!bc || !bc->is_object()) { err = "beat missing burst_curve"; return false; }
            if (!req_string(*bc, "shape", b.burst_shape, err)) return false;
            if (!req_u32(*bc, "peak_tick_offset", b.peak_tick_offset, err)) return false;
            if (!req_float(*bc, "decay_tau_ticks", b.decay_tau_ticks, err)) return false;
            if (!req_u32(*bc, "ribbon_count", b.ribbon_count, err)) return false;
            if (!req_u32(*bc, "droplet_count", b.droplet_count, err)) return false;
            if (!req_u32(*bc, "fragment_count", b.fragment_count, err)) return false;
            if (!req_float(*bc, "spread_deg", b.spread_deg, err)) return false;

            const JsonValue *dm = bv.field("damage_mask");
            if (!dm || !dm->is_object()) { err = "beat missing damage_mask"; return false; }
            if (!req_string(*dm, "region", b.damage_region, err)) return false;
            if (!req_string(*dm, "aux_uv_channel", b.aux_uv_channel, err)) return false;
            if (!req_float(*dm, "wound_depth", b.wound_depth, err)) return false;
            if (!req_bool(*dm, "requires_cut_cap", b.requires_cut_cap, err)) return false;
            if (!req_string(*dm, "hidden_part_guard", b.hidden_part_guard, err)) return false;

            const JsonValue *sr = bv.field("surface_response");
            if (!sr || !sr->is_object()) { err = "beat missing surface_response"; return false; }
            if (!req_string(*sr, "material_profile", b.surface_material_profile, err)) return false;
            if (!req_float(*sr, "pool_radius", b.pool_radius, err)) return false;
            if (!req_bool(*sr, "drip_advect_enabled", b.drip_advect_enabled, err)) return false;
            if (!req_float(*sr, "wet_glint_boost", b.wet_glint_boost, err)) return false;

            const JsonValue *csd = bv.field("camera_safe_density");
            if (!csd || !csd->is_object()) { err = "beat missing camera_safe_density"; return false; }
            if (!req_float(*csd, "min_camera_distance", b.min_camera_distance, err)) return false;
            if (!req_float(*csd, "close_up_density_scale", b.close_up_density_scale, err)) return false;
            if (!req_float(*csd, "max_screen_occlusion_ratio", b.max_screen_occlusion_ratio, err)) return false;
            if (!req_bool(*csd, "suppress_lens_splatter", b.suppress_lens_splatter, err)) return false;

            const JsonValue *ce = bv.field("cleanup_event");
            if (!ce || !ce->is_object()) { err = "beat missing cleanup_event"; return false; }
            if (!req_string(*ce, "trigger", b.cleanup_trigger, err)) return false;
            if (!req_bool(*ce, "preserve_surviving_actor_stains", b.preserve_surviving_actor_stains, err)) return false;
            if (!req_bool(*ce, "invalidate_finisher_attachments", b.invalidate_finisher_attachments, err)) return false;

            p.beats.push_back(std::move(b));
        }

        out.index_by_id[p.overlay_id] = out.overlays.size();
        out.overlays.push_back(std::move(p));
    }
    return true;
}

std::string fmt_vec3(const TkVec3 &v) {
    char buf[96];
    std::snprintf(buf, sizeof(buf), "[%.3f, %.3f, %.3f]",
                  static_cast<double>(v.x), static_cast<double>(v.y), static_cast<double>(v.z));
    return std::string(buf);
}

std::string fmt_float(float v) {
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%.4f", static_cast<double>(v));
    return std::string(buf);
}

} // namespace

/* =========================================================================
 * Math Implementations
 * ========================================================================= */

float vec3_dot(const TkVec3 &a, const TkVec3 &b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

TkVec3 vec3_cross(const TkVec3 &a, const TkVec3 &b) {
    return {
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x
    };
}

float vec3_length(const TkVec3 &v) {
    return std::sqrt(vec3_dot(v, v));
}

TkVec3 vec3_normalize(const TkVec3 &v) {
    float len = vec3_length(v);
    if (len < 1e-7f) return {0.0f, -1.0f, 0.0f};
    return v * (1.0f / len);
}

float rgb_luma(const TkVec3 &rgb) {
    return 0.2126f * rgb.x + 0.7152f * rgb.y + 0.0722f * rgb.z;
}

TkMat4 mat4_mul(const TkMat4 &a, const TkMat4 &b) {
    TkMat4 out{};
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k) {
                sum += a.at(k, row) * b.at(col, k);
            }
            out.at(col, row) = sum;
        }
    }
    return out;
}

TkVec4 mat4_mul_vec4(const TkMat4 &m, const TkVec4 &v) {
    return {
        m.at(0, 0) * v.x + m.at(1, 0) * v.y + m.at(2, 0) * v.z + m.at(3, 0) * v.w,
        m.at(0, 1) * v.x + m.at(1, 1) * v.y + m.at(2, 1) * v.z + m.at(3, 1) * v.w,
        m.at(0, 2) * v.x + m.at(1, 2) * v.y + m.at(2, 2) * v.z + m.at(3, 2) * v.w,
        m.at(0, 3) * v.x + m.at(1, 3) * v.y + m.at(2, 3) * v.z + m.at(3, 3) * v.w
    };
}

/* =========================================================================
 * Library Lookups & Pack Manager
 * ========================================================================= */

const TkSurfaceProfile *TkMaterialProfileLibrary::find(const std::string &id) const {
    auto it = index_by_id.find(id);
    if (it == index_by_id.end() || it->second >= profiles.size()) return nullptr;
    return &profiles[it->second];
}

const TkFinisherOverlayProfile *TkFinisherBeatLibrary::find(const std::string &overlay_id) const {
    auto it = index_by_id.find(overlay_id);
    if (it == index_by_id.end() || it->second >= overlays.size()) return nullptr;
    return &overlays[it->second];
}

void TkRemasterPackManager::activate_original_fallback(const std::string &reason) {
    fallback_.fallback_to_original_art = true;
    fallback_.use_original_texture_and_palette = true;
    fallback_.reason = reason;
}

bool TkRemasterPackManager::load_arena_pack(const std::string &json_path, std::string *err_out) {
    std::string text;
    std::string err;
    if (!read_file_text(json_path, text, &err)) {
        arena_loaded_ = false;
        activate_original_fallback("missing_or_unreadable_arena_pack: " + err);
        if (err_out) *err_out = err;
        return false;
    }
    JsonValue root;
    JsonParser parser(text);
    if (!parser.parse(root, err)) {
        arena_loaded_ = false;
        activate_original_fallback("corrupt_arena_json: " + err);
        if (err_out) *err_out = err;
        return false;
    }
    TkArenaLightingPack parsed;
    if (!parse_arena_json(root, parsed, err)) {
        arena_loaded_ = false;
        activate_original_fallback("invalid_arena_schema: " + err);
        if (err_out) *err_out = err;
        return false;
    }
    arena_path_ = json_path;
    parsed.content_hash = fnv1a_64(text);
    parsed.generation = ++arena_generation_;
    arena_pack_ = std::move(parsed);
    arena_loaded_ = true;
    if (materials_loaded_) {
        fallback_.fallback_to_original_art = false;
        fallback_.use_original_texture_and_palette = false;
        fallback_.reason = "ok";
    }
    return true;
}

bool TkRemasterPackManager::load_material_profiles(const std::string &json_path, std::string *err_out) {
    std::string text;
    std::string err;
    if (!read_file_text(json_path, text, &err)) {
        materials_loaded_ = false;
        activate_original_fallback("missing_or_unreadable_material_profiles: " + err);
        if (err_out) *err_out = err;
        return false;
    }
    JsonValue root;
    JsonParser parser(text);
    if (!parser.parse(root, err)) {
        materials_loaded_ = false;
        activate_original_fallback("corrupt_material_profiles_json: " + err);
        if (err_out) *err_out = err;
        return false;
    }
    TkMaterialProfileLibrary parsed;
    if (!parse_materials_json(root, parsed, err)) {
        materials_loaded_ = false;
        activate_original_fallback("invalid_material_profiles_schema: " + err);
        if (err_out) *err_out = err;
        return false;
    }
    materials_ = std::move(parsed);
    materials_loaded_ = true;
    if (arena_loaded_) {
        fallback_.fallback_to_original_art = false;
        fallback_.use_original_texture_and_palette = false;
        fallback_.reason = "ok";
    }
    return true;
}

bool TkRemasterPackManager::load_finisher_beats(const std::string &json_path, std::string *err_out) {
    std::string text;
    std::string err;
    if (!read_file_text(json_path, text, &err)) {
        finishers_loaded_ = false;
        if (err_out) *err_out = err;
        return false;
    }
    JsonValue root;
    JsonParser parser(text);
    if (!parser.parse(root, err)) {
        finishers_loaded_ = false;
        if (err_out) *err_out = err;
        return false;
    }
    TkFinisherBeatLibrary parsed;
    if (!parse_finishers_json(root, parsed, err)) {
        finishers_loaded_ = false;
        if (err_out) *err_out = err;
        return false;
    }
    finishers_ = std::move(parsed);
    finishers_loaded_ = true;
    return true;
}

bool TkRemasterPackManager::hot_reload_arena_if_changed(bool *reloaded_out, std::string *err_out) {
    if (reloaded_out) *reloaded_out = false;
    if (arena_path_.empty()) {
        activate_original_fallback("no_arena_pack_path_for_reload");
        if (err_out) *err_out = "no arena pack path";
        return false;
    }
    std::string text;
    std::string err;
    if (!read_file_text(arena_path_, text, &err)) {
        arena_loaded_ = false;
        activate_original_fallback("hot_reload_missing: " + err);
        if (err_out) *err_out = err;
        return false;
    }
    const uint64_t new_hash = fnv1a_64(text);
    if (arena_loaded_ && new_hash == arena_pack_.content_hash) {
        return true;
    }
    bool ok = load_arena_pack(arena_path_, err_out);
    if (ok && reloaded_out) *reloaded_out = true;
    return ok;
}

/* =========================================================================
 * Texel-Snapped Per-Light Shadow Atlas Allocator
 * ========================================================================= */

TkShadowAtlasAllocator::TkShadowAtlasAllocator(uint32_t atlas_size, uint32_t guard_band_texels)
    : atlas_size_(atlas_size), guard_band_texels_(guard_band_texels) {}

TkShadowTileAllocation TkShadowAtlasAllocator::build_texel_snapped_projection(
    const TkEmitterDesc &emitter,
    uint32_t emitter_index,
    uint32_t atlas_x,
    uint32_t atlas_y,
    uint32_t tile_size,
    uint32_t atlas_size,
    uint32_t guard_band_texels,
    const TkVec3 &fight_focus_world,
    float fight_area_radius) {

    TkShadowTileAllocation alloc{};
    alloc.emitter_id = emitter.id;
    alloc.emitter_index = emitter_index;
    alloc.atlas_x = atlas_x;
    alloc.atlas_y = atlas_y;
    alloc.tile_size = tile_size;
    alloc.guard_band_texels = guard_band_texels;
    alloc.usable_resolution = (tile_size > 2u * guard_band_texels)
                                  ? (tile_size - 2u * guard_band_texels)
                                  : tile_size;
    alloc.alpha_aware_caster = emitter.alpha_aware_caster;

    const float inv_atlas = 1.0f / static_cast<float>(atlas_size);
    alloc.uv_min[0] = static_cast<float>(atlas_x + guard_band_texels) * inv_atlas;
    alloc.uv_min[1] = static_cast<float>(atlas_y + guard_band_texels) * inv_atlas;
    alloc.uv_max[0] = static_cast<float>(atlas_x + tile_size - guard_band_texels) * inv_atlas;
    alloc.uv_max[1] = static_cast<float>(atlas_y + tile_size - guard_band_texels) * inv_atlas;

    /* Stable orthonormal light basis anchored at world origin so sub-texel focus
     * shifts snap cleanly to integer multiples of world_units_per_texel. */
    const TkVec3 forward = vec3_normalize(emitter.direction);
    TkVec3 ref_up = vec3_normalize(emitter.up);
    if (std::fabs(vec3_dot(forward, ref_up)) > 0.99f) {
        ref_up = (std::fabs(forward.z) < 0.9f) ? TkVec3{0.0f, 0.0f, 1.0f} : TkVec3{1.0f, 0.0f, 0.0f};
    }
    const TkVec3 right = vec3_normalize(vec3_cross(forward, ref_up));
    const TkVec3 up = vec3_normalize(vec3_cross(right, forward));

    const float half_ext = std::max(1.0f, fight_area_radius);
    const float texel_world = (2.0f * half_ext) / static_cast<float>(alloc.usable_resolution);
    alloc.ortho_half_extent = half_ext;
    alloc.world_units_per_texel = texel_world;
    alloc.scene_normal_bias = texel_world * (1.0f + emitter.shadow_bias_normal * 40.0f);
    alloc.scene_slope_bias = texel_world * emitter.shadow_bias_slope;

    /* Project fight focus into fixed world-origin light basis and snap XY to texel grid. */
    const float focus_lx = vec3_dot(fight_focus_world, right);
    const float focus_ly = vec3_dot(fight_focus_world, up);
    const float focus_lz = vec3_dot(fight_focus_world, forward);

    const float snap_x = std::floor(focus_lx / texel_world + 0.5f) * texel_world;
    const float snap_y = std::floor(focus_ly / texel_world + 0.5f) * texel_world;

    const float depth_span = std::max(2.0f * half_ext, emitter.falloff_radius * 1.5f);
    const float z_near = focus_lz - depth_span * 0.5f;
    const float z_far = focus_lz + depth_span * 0.5f;
    alloc.depth_near = z_near;
    alloc.depth_far = z_far;

    /* View matrix: transforms world P -> light-space (dot(P,right), dot(P,up), dot(P,forward)) */
    TkMat4 view{};
    view.at(0, 0) = right.x;   view.at(1, 0) = right.y;   view.at(2, 0) = right.z;   view.at(3, 0) = 0.0f;
    view.at(0, 1) = up.x;      view.at(1, 1) = up.y;      view.at(2, 1) = up.z;      view.at(3, 1) = 0.0f;
    view.at(0, 2) = forward.x; view.at(1, 2) = forward.y; view.at(2, 2) = forward.z; view.at(3, 2) = 0.0f;
    view.at(0, 3) = 0.0f;      view.at(1, 3) = 0.0f;      view.at(2, 3) = 0.0f;      view.at(3, 3) = 1.0f;

    /* Orthographic projection [l, r] x [b, t] x [z_near, z_far] -> NDC [-1, 1] x [-1, 1] x [0, 1] */
    const float l = snap_x - half_ext;
    const float r = snap_x + half_ext;
    const float b = snap_y - half_ext;
    const float t = snap_y + half_ext;

    TkMat4 proj{};
    proj.at(0, 0) = 2.0f / (r - l);
    proj.at(1, 1) = 2.0f / (t - b);
    proj.at(2, 2) = 1.0f / (z_far - z_near);
    proj.at(3, 0) = -(r + l) / (r - l);
    proj.at(3, 1) = -(t + b) / (t - b);
    proj.at(3, 2) = -z_near / (z_far - z_near);
    proj.at(3, 3) = 1.0f;

    alloc.light_view = view;
    alloc.light_proj = proj;
    alloc.light_view_proj = mat4_mul(proj, view);
    return alloc;
}

std::vector<TkShadowTileAllocation> TkShadowAtlasAllocator::allocate_for_pack(
    const TkArenaLightingPack &pack,
    const TkVec3 &fight_focus_world,
    float fight_area_radius) const {

    struct Candidate {
        uint32_t emitter_idx;
        uint32_t priority;
        uint32_t requested_res;
    };
    std::vector<Candidate> cands;
    for (uint32_t i = 0; i < pack.emitters.size(); ++i) {
        const auto &e = pack.emitters[i];
        if (!e.casts_shadows || e.shadow_resolution == 0u) continue;
        cands.push_back({i, e.shadow_priority == 0u ? 99u : e.shadow_priority, e.shadow_resolution});
    }
    std::sort(cands.begin(), cands.end(), [](const Candidate &a, const Candidate &b) {
        if (a.priority != b.priority) return a.priority < b.priority;
        if (a.requested_res != b.requested_res) return a.requested_res > b.requested_res;
        return a.emitter_idx < b.emitter_idx;
    });

    std::vector<TkShadowTileAllocation> result;
    uint32_t cursor_x = 0u;
    uint32_t cursor_y = 0u;
    uint32_t shelf_h = 0u;

    for (const Candidate &c : cands) {
        uint32_t res = std::min(c.requested_res, atlas_size_);
        if (res < 2u * guard_band_texels_ + 16u) res = 2u * guard_band_texels_ + 16u;
        if (cursor_x + res > atlas_size_) {
            cursor_x = 0u;
            cursor_y += shelf_h;
            shelf_h = 0u;
        }
        if (cursor_y + res > atlas_size_) {
            /* Graceful downgrade to half-res if atlas shelf is tight */
            res /= 2u;
            if (cursor_x + res > atlas_size_) {
                cursor_x = 0u;
                cursor_y += shelf_h;
                shelf_h = 0u;
            }
            if (res < 64u || cursor_y + res > atlas_size_) continue;
        }
        const float radius = (c.priority == 1u) ? fight_area_radius : (fight_area_radius * 1.25f);
        result.push_back(build_texel_snapped_projection(
            pack.emitters[c.emitter_idx],
            c.emitter_idx,
            cursor_x,
            cursor_y,
            res,
            atlas_size_,
            guard_band_texels_,
            fight_focus_world,
            radius));
        cursor_x += res;
        shelf_h = std::max(shelf_h, res);
    }
    return result;
}

/* =========================================================================
 * PCSS Blocker Search & Penumbra Evaluator
 * ========================================================================= */

void TkShadowDepthMap::resize(uint32_t w, uint32_t h, float clear_depth, float clear_opacity) {
    width = w;
    height = h;
    depth.assign(static_cast<size_t>(w) * h, clear_depth);
    opacity.assign(static_cast<size_t>(w) * h, clear_opacity);
}

void TkShadowDepthMap::sample_nearest(float u, float v, float *out_depth, float *out_opacity) const {
    if (width == 0u || height == 0u) {
        *out_depth = 1.0f;
        *out_opacity = 0.0f;
        return;
    }
    const int ix = std::max(0, std::min(static_cast<int>(width) - 1,
                                        static_cast<int>(std::floor(u * static_cast<float>(width)))));
    const int iy = std::max(0, std::min(static_cast<int>(height) - 1,
                                        static_cast<int>(std::floor(v * static_cast<float>(height)))));
    const size_t idx = static_cast<size_t>(iy) * width + static_cast<size_t>(ix);
    *out_depth = depth[idx];
    *out_opacity = opacity[idx];
}

TkPcssResult TkPcssEvaluator::evaluate(
    const TkShadowDepthMap &map,
    float receiver_u,
    float receiver_v,
    float receiver_depth,
    float light_world_size,
    float world_units_per_texel,
    float depth_span_world,
    float light_distance_world,
    float bias_depth,
    bool alpha_aware_caster,
    uint32_t guard_band_texels,
    uint32_t sample_count) {

    TkPcssResult out{};
    if (map.width == 0u || map.height == 0u || world_units_per_texel <= 1e-7f) {
        return out;
    }

    const float inv_w = 1.0f / static_cast<float>(map.width);
    const float inv_h = 1.0f / static_cast<float>(map.height);
    const float uv_pad_u = static_cast<float>(guard_band_texels) * inv_w;
    const float uv_pad_v = static_cast<float>(guard_band_texels) * inv_h;
    const float max_filter_texels = std::max(8.0f, static_cast<float>(guard_band_texels) * 4.0f);

    const float biased_recv = receiver_depth - bias_depth;
    const uint32_t taps = std::max(8u, sample_count);
    const float golden_angle = 2.39996323f;

    /* 1. Blocker search */
    const float search_texels = clampf(
        (light_world_size / world_units_per_texel) * 0.5f, 1.5f, max_filter_texels);

    float blocker_depth_sum = 0.0f;
    uint32_t blocker_cnt = 0u;
    for (uint32_t i = 0; i < taps; ++i) {
        const float r = std::sqrt((static_cast<float>(i) + 0.5f) / static_cast<float>(taps));
        const float theta = static_cast<float>(i) * golden_angle;
        const float du = std::cos(theta) * r * search_texels * inv_w;
        const float dv = std::sin(theta) * r * search_texels * inv_h;
        const float su = clampf(receiver_u + du, uv_pad_u, 1.0f - uv_pad_u);
        const float sv = clampf(receiver_v + dv, uv_pad_v, 1.0f - uv_pad_v);

        float sd = 1.0f, sop = 0.0f;
        map.sample_nearest(su, sv, &sd, &sop);
        const bool blocks = (!alpha_aware_caster || sop >= 0.5f) && (sd < biased_recv);
        if (blocks) {
            blocker_depth_sum += sd;
            ++blocker_cnt;
        }
    }

    out.blocker_count = blocker_cnt;
    if (blocker_cnt == 0u) {
        out.visibility = 1.0f;
        out.avg_blocker_depth = 1.0f;
        out.penumbra_texels = 0.0f;
        return out;
    }

    /* 2. Penumbra width estimation (tight at contact, monotonically softer with distance) */
    const float avg_blocker = blocker_depth_sum / static_cast<float>(blocker_cnt);
    out.avg_blocker_depth = avg_blocker;

    const float blocker_sep_world = std::max(0.0f, (receiver_depth - avg_blocker) * depth_span_world);
    const float denom = std::max(0.25f, light_distance_world - blocker_sep_world);
    const float penumbra_world = light_world_size * (blocker_sep_world / denom);
    const float penumbra_texels = clampf(penumbra_world / world_units_per_texel, 0.35f, max_filter_texels);
    out.penumbra_texels = penumbra_texels;

    /* 3. Variable-radius PCF */
    float lit = 0.0f;
    for (uint32_t i = 0; i < taps; ++i) {
        const float r = std::sqrt((static_cast<float>(i) + 0.5f) / static_cast<float>(taps));
        const float theta = static_cast<float>(i) * golden_angle + 0.7f;
        const float du = std::cos(theta) * r * penumbra_texels * inv_w;
        const float dv = std::sin(theta) * r * penumbra_texels * inv_h;
        const float su = clampf(receiver_u + du, uv_pad_u, 1.0f - uv_pad_u);
        const float sv = clampf(receiver_v + dv, uv_pad_v, 1.0f - uv_pad_v);

        float sd = 1.0f, sop = 0.0f;
        map.sample_nearest(su, sv, &sd, &sop);
        const bool occluded = (!alpha_aware_caster || sop >= 0.5f) && (sd < biased_recv);
        if (!occluded) {
            lit += 1.0f;
        }
    }
    out.visibility = lit / static_cast<float>(taps);
    return out;
}

/* =========================================================================
 * Visibility-Weighted Static Directional Irradiance Probes
 * ========================================================================= */

bool TkIrradianceProbeVolume::segment_intersects_aabb(
    const TkVec3 &a,
    const TkVec3 &b,
    const TkWallOccluder &box) {

    const TkVec3 d = b - a;
    float tmin = 0.0f;
    float tmax = 1.0f;

    const float a_arr[3] = {a.x, a.y, a.z};
    const float d_arr[3] = {d.x, d.y, d.z};
    const float bmin[3] = {box.bounds_min.x, box.bounds_min.y, box.bounds_min.z};
    const float bmax[3] = {box.bounds_max.x, box.bounds_max.y, box.bounds_max.z};

    for (int i = 0; i < 3; ++i) {
        if (std::fabs(d_arr[i]) < 1e-7f) {
            if (a_arr[i] < bmin[i] || a_arr[i] > bmax[i]) return false;
        } else {
            const float inv = 1.0f / d_arr[i];
            float t1 = (bmin[i] - a_arr[i]) * inv;
            float t2 = (bmax[i] - a_arr[i]) * inv;
            if (t1 > t2) std::swap(t1, t2);
            tmin = std::max(tmin, t1);
            tmax = std::min(tmax, t2);
            if (tmin > tmax) return false;
        }
    }
    return tmax >= 0.0f && tmin <= 1.0f;
}

size_t TkIrradianceProbeVolume::probe_index(uint32_t ix, uint32_t iy, uint32_t iz) const {
    return (static_cast<size_t>(iz) * config_.counts[1] + iy) * config_.counts[0] + ix;
}

TkVec3 TkIrradianceProbeVolume::eval_ambient_cube(const TkDirectionalProbe &p, const TkVec3 &n) {
    const TkVec3 nn = vec3_normalize(n);
    const float nx2 = nn.x * nn.x;
    const float ny2 = nn.y * nn.y;
    const float nz2 = nn.z * nn.z;
    const TkVec3 cx = (nn.x >= 0.0f) ? p.face_irradiance[0] : p.face_irradiance[1];
    const TkVec3 cy = (nn.y >= 0.0f) ? p.face_irradiance[2] : p.face_irradiance[3];
    const TkVec3 cz = (nn.z >= 0.0f) ? p.face_irradiance[4] : p.face_irradiance[5];
    return cx * nx2 + cy * ny2 + cz * nz2;
}

void TkIrradianceProbeVolume::rebake(
    const TkArenaLightingPack &pack,
    const std::vector<TkWallOccluder> &walls) {

    config_ = pack.probe_grid;
    const size_t total = static_cast<size_t>(config_.counts[0]) * config_.counts[1] * config_.counts[2];
    probes_.assign(total, TkDirectionalProbe{});

    static const TkVec3 kFaceDirs[6] = {
        { 1.0f,  0.0f,  0.0f},
        {-1.0f,  0.0f,  0.0f},
        { 0.0f,  1.0f,  0.0f},
        { 0.0f, -1.0f,  0.0f},
        { 0.0f,  0.0f,  1.0f},
        { 0.0f,  0.0f, -1.0f}
    };

    for (uint32_t iz = 0; iz < config_.counts[2]; ++iz) {
        for (uint32_t iy = 0; iy < config_.counts[1]; ++iy) {
            for (uint32_t ix = 0; ix < config_.counts[0]; ++ix) {
                TkDirectionalProbe &probe = probes_[probe_index(ix, iy, iz)];
                probe.position = {
                    config_.origin.x + static_cast<float>(ix) * config_.cell_size.x,
                    config_.origin.y + static_cast<float>(iy) * config_.cell_size.y,
                    config_.origin.z + static_cast<float>(iz) * config_.cell_size.z
                };
                probe.valid = true;

                /* Check if probe lies strictly inside a solid wall */
                for (const auto &w : walls) {
                    if (probe.position.x > w.bounds_min.x && probe.position.x < w.bounds_max.x &&
                        probe.position.y > w.bounds_min.y && probe.position.y < w.bounds_max.y &&
                        probe.position.z > w.bounds_min.z && probe.position.z < w.bounds_max.z) {
                        probe.valid = false;
                        break;
                    }
                }

                for (int f = 0; f < 6; ++f) {
                    /* Sealed arenas keep zero generic sky unless explicitly authored */
                    probe.face_irradiance[f] = config_.pt_color_target_rgb * (config_.sky_contribution * 0.25f);
                }
                if (!probe.valid) continue;

                for (const TkEmitterDesc &em : pack.emitters) {
                    TkVec3 to_light = em.position - probe.position;
                    float dist = vec3_length(to_light);
                    TkVec3 light_dir = (em.type == TkEmitterType::Directional)
                                           ? (vec3_normalize(em.direction) * -1.0f)
                                           : vec3_normalize(to_light);

                    /* Line-of-sight check from probe to emitter rejects wall-blocked light */
                    bool blocked = false;
                    const TkVec3 ray_end = (em.type == TkEmitterType::Directional)
                                               ? (probe.position + light_dir * 30.0f)
                                               : em.position;
                    for (const auto &w : walls) {
                        if (segment_intersects_aabb(probe.position, ray_end, w)) {
                            blocked = true;
                            break;
                        }
                    }
                    if (blocked) continue;

                    float atten = 1.0f;
                    if (em.type != TkEmitterType::Directional) {
                        if (dist >= em.falloff_radius) continue;
                        const float ratio = clampf(dist / em.falloff_radius, 0.0f, 1.0f);
                        const float win = std::pow(1.0f - ratio * ratio, 2.0f);
                        atten = win / std::pow(1.0f + dist * 0.35f, em.falloff_exponent);
                    }
                    /* Directional cone attenuation for spot / directed area lights */
                    if (em.type == TkEmitterType::Spot || em.type == TkEmitterType::AreaRect ||
                        em.type == TkEmitterType::AreaStrip) {
                        const float cos_theta = vec3_dot(vec3_normalize(probe.position - em.position),
                                                         vec3_normalize(em.direction));
                        const float cos_outer = std::cos(em.outer_cone_deg * kDegToRad);
                        const float cos_inner = std::cos(em.inner_cone_deg * kDegToRad);
                        const float spot_t = clampf(
                            (cos_theta - cos_outer) / std::max(1e-4f, cos_inner - cos_outer),
                            0.0f, 1.0f);
                        atten *= spot_t * spot_t;
                    }

                    const TkVec3 bounce_color = (em.color_rgb * 0.65f + config_.pt_color_target_rgb * 0.35f);
                    const TkVec3 contrib = bounce_color * (em.intensity * atten * config_.indirect_scale);
                    for (int f = 0; f < 6; ++f) {
                        const float ndotl = std::max(0.0f, vec3_dot(kFaceDirs[f], light_dir));
                        probe.face_irradiance[f] = probe.face_irradiance[f] + contrib * (0.25f + 0.75f * ndotl);
                    }
                }
            }
        }
    }

    baked_generation_ = pack.generation;
    baked_ = true;
}

TkVec3 TkIrradianceProbeVolume::sample_visibility_weighted(
    const TkVec3 &world_pos,
    const TkVec3 &world_normal,
    const std::vector<TkWallOccluder> &walls) const {

    if (!baked_ || probes_.empty()) return {0.0f, 0.0f, 0.0f};
    const TkVec3 n = vec3_normalize(world_normal);
    const TkVec3 biased_pos = world_pos + n * config_.wall_leak_bias;

    const float gx = clampf((world_pos.x - config_.origin.x) / config_.cell_size.x,
                            0.0f, static_cast<float>(config_.counts[0] - 1u) - 1e-4f);
    const float gy = clampf((world_pos.y - config_.origin.y) / config_.cell_size.y,
                            0.0f, static_cast<float>(config_.counts[1] - 1u) - 1e-4f);
    const float gz = clampf((world_pos.z - config_.origin.z) / config_.cell_size.z,
                            0.0f, static_cast<float>(config_.counts[2] - 1u) - 1e-4f);

    const uint32_t x0 = static_cast<uint32_t>(std::floor(gx));
    const uint32_t y0 = static_cast<uint32_t>(std::floor(gy));
    const uint32_t z0 = static_cast<uint32_t>(std::floor(gz));
    const float fx = gx - static_cast<float>(x0);
    const float fy = gy - static_cast<float>(y0);
    const float fz = gz - static_cast<float>(z0);

    TkVec3 accum{0.0f, 0.0f, 0.0f};
    float weight_sum = 0.0f;

    for (uint32_t dz = 0; dz < 2u; ++dz) {
        const float wz = dz ? fz : (1.0f - fz);
        const uint32_t iz = std::min(config_.counts[2] - 1u, z0 + dz);
        for (uint32_t dy = 0; dy < 2u; ++dy) {
            const float wy = dy ? fy : (1.0f - fy);
            const uint32_t iy = std::min(config_.counts[1] - 1u, y0 + dy);
            for (uint32_t dx = 0; dx < 2u; ++dx) {
                const float wx = dx ? fx : (1.0f - fx);
                const uint32_t ix = std::min(config_.counts[0] - 1u, x0 + dx);

                const TkDirectionalProbe &p = probes_[probe_index(ix, iy, iz)];
                if (!p.valid) continue;

                /* Wall visibility test from biased receiver to probe rejects cross-wall leaks */
                bool occluded = false;
                for (const auto &w : walls) {
                    if (segment_intersects_aabb(biased_pos, p.position, w)) {
                        occluded = true;
                        break;
                    }
                }
                if (occluded) continue;

                const TkVec3 to_probe = p.position - world_pos;
                const float dist = vec3_length(to_probe);
                float normal_weight = 1.0f;
                if (dist > 1e-4f) {
                    const float ndot = vec3_dot(n, to_probe * (1.0f / dist));
                    /* Backface smooth-step rejection prevents thin-wall bleed even without wall AABB */
                    const float wrap = clampf((ndot + 0.15f) / 1.15f, 0.0f, 1.0f);
                    normal_weight = wrap * wrap;
                }

                const float w = wx * wy * wz * normal_weight;
                if (w > 1e-6f) {
                    accum = accum + eval_ambient_cube(p, n) * w;
                    weight_sum += w;
                }
            }
        }
    }

    if (weight_sum <= 1e-6f) {
        return {0.0f, 0.0f, 0.0f};
    }
    return accum * (1.0f / weight_sum);
}

TkVec3 TkIrradianceProbeVolume::sample_naive_trilinear(
    const TkVec3 &world_pos,
    const TkVec3 &world_normal) const {

    if (!baked_ || probes_.empty()) return {0.0f, 0.0f, 0.0f};
    const TkVec3 n = vec3_normalize(world_normal);

    const float gx = clampf((world_pos.x - config_.origin.x) / config_.cell_size.x,
                            0.0f, static_cast<float>(config_.counts[0] - 1u) - 1e-4f);
    const float gy = clampf((world_pos.y - config_.origin.y) / config_.cell_size.y,
                            0.0f, static_cast<float>(config_.counts[1] - 1u) - 1e-4f);
    const float gz = clampf((world_pos.z - config_.origin.z) / config_.cell_size.z,
                            0.0f, static_cast<float>(config_.counts[2] - 1u) - 1e-4f);

    const uint32_t x0 = static_cast<uint32_t>(std::floor(gx));
    const uint32_t y0 = static_cast<uint32_t>(std::floor(gy));
    const uint32_t z0 = static_cast<uint32_t>(std::floor(gz));
    const float fx = gx - static_cast<float>(x0);
    const float fy = gy - static_cast<float>(y0);
    const float fz = gz - static_cast<float>(z0);

    TkVec3 accum{0.0f, 0.0f, 0.0f};
    for (uint32_t dz = 0; dz < 2u; ++dz) {
        const float wz = dz ? fz : (1.0f - fz);
        const uint32_t iz = std::min(config_.counts[2] - 1u, z0 + dz);
        for (uint32_t dy = 0; dy < 2u; ++dy) {
            const float wy = dy ? fy : (1.0f - fy);
            const uint32_t iy = std::min(config_.counts[1] - 1u, y0 + dy);
            for (uint32_t dx = 0; dx < 2u; ++dx) {
                const float wx = dx ? fx : (1.0f - fx);
                const uint32_t ix = std::min(config_.counts[0] - 1u, x0 + dx);
                accum = accum + eval_ambient_cube(probes_[probe_index(ix, iy, iz)], n) * (wx * wy * wz);
            }
        }
    }
    return accum;
}

/* =========================================================================
 * Stock Ground Shadow-Patch Replacement Gate
 * ========================================================================= */

TkGroundShadowDecision TkGroundShadowGate::evaluate(
    const TkStockGroundPatch &patch,
    const TkValidatedContactShadow *contact,
    bool remaster_lighting_active,
    bool fallback_active,
    bool path_tracing_active) const {

    TkGroundShadowDecision d{};
    if (!remaster_lighting_active) {
        d.render_stock_patch = true;
        d.render_new_contact_shadow = false;
        d.reason = TkShadowGateReason::OriginalMode;
        return d;
    }
    if (fallback_active) {
        d.render_stock_patch = true;
        d.render_new_contact_shadow = false;
        d.reason = TkShadowGateReason::FallbackActive;
        return d;
    }
    if (path_tracing_active) {
        /* Path tracing is active: remove all blob/static/contact shadow patches
         * so path-traced lighting casts all shadows directly in the environment. */
        d.render_stock_patch = false;
        d.render_new_contact_shadow = false;
        d.reason = TkShadowGateReason::PathTracingActive;
        return d;
    }
    if (!contact) {
        d.render_stock_patch = true;
        d.render_new_contact_shadow = false;
        d.reason = TkShadowGateReason::NoMatchingContact;
        return d;
    }
    if (contact->actor_slot != patch.actor_slot ||
        contact->actor_generation != patch.actor_generation) {
        d.render_stock_patch = true;
        d.render_new_contact_shadow = false;
        d.reason = TkShadowGateReason::GenerationMismatch;
        return d;
    }
    if (contact->discontinuity_reset) {
        d.render_stock_patch = true;
        d.render_new_contact_shadow = false;
        d.reason = TkShadowGateReason::DiscontinuityReset;
        return d;
    }
    if (!contact->shadow_tile_valid) {
        d.render_stock_patch = true;
        d.render_new_contact_shadow = false;
        d.reason = TkShadowGateReason::InvalidShadowTile;
        return d;
    }
    if (!std::isfinite(contact->coverage) || contact->coverage < min_coverage_threshold_) {
        d.render_stock_patch = true;
        d.render_new_contact_shadow = false;
        d.reason = TkShadowGateReason::LowCoverage;
        return d;
    }

    /* Strictly mutually exclusive: validated contact shadow replaces stock patch! */
    d.render_stock_patch = false;
    d.render_new_contact_shadow = true;
    d.reason = TkShadowGateReason::ValidatedContactReplaced;
    return d;
}

/* =========================================================================
 * Path-Tracing Baked-Shadow Lift & Albedo Floor Calibration
 * ========================================================================= */

TkVec3 tk_calibrate_pt_albedo(
    const TkVec3 &painted_linear_rgb,
    const TkSurfaceProfile &profile,
    const TkArenaLightingPack &pack,
    bool path_tracing_active) {

    if (!path_tracing_active) {
        return painted_linear_rgb;
    }

    const TkVec3 rgb{
        std::max(0.0f, painted_linear_rgb.x),
        std::max(0.0f, painted_linear_rgb.y),
        std::max(0.0f, painted_linear_rgb.z)
    };
    const float max_c = std::max(rgb.x, std::max(rgb.y, rgb.z));
    const float luma = rgb_luma(rgb);

    /* Never lift pure-black intentional mask/void texels below a tiny epsilon. */
    constexpr float kVoidEpsilon = 1e-4f;
    constexpr float kMaxLinearAlbedo = 0.92f;
    if (luma <= kVoidEpsilon || max_c <= kVoidEpsilon) {
        return painted_linear_rgb;
    }

    const float floor_val = clampf(pack.pt_albedo_floor, 0.0f, 0.25f);
    const float lift = clampf(pack.pt_baked_shadow_lift * profile.pt_baked_shadow_lift_scale, 0.0f, 1.0f);

    float scale = 1.0f;
    if (lift > 0.0f && floor_val > kVoidEpsilon && luma < floor_val) {
        const float void_ramp = clampf((luma - kVoidEpsilon) / (4.0f * kVoidEpsilon), 0.0f, 1.0f);
        const float target_luma = luma + (floor_val - luma) * lift * void_ramp;
        scale = clampf(target_luma / luma, 1.0f, 4.0f);
    }

    TkVec3 out = rgb * scale;

    /* Enforce physical linear albedo ceiling <= 0.92 while preserving hue. */
    const float out_max = std::max(out.x, std::max(out.y, out.z));
    if (out_max > kMaxLinearAlbedo) {
        out = out * (kMaxLinearAlbedo / out_max);
    }
    return out;
}

/* =========================================================================
 * Calibrated Irradiance Ratio & Baked-Lighting Protection Evaluator
 * ========================================================================= */

TkShadingOutput TkMaterialShadingEvaluator::evaluate(
    const TkShadingInput &in,
    const TkSurfaceProfile &profile,
    const TkArenaLightingPack &pack,
    bool fallback_to_original_art,
    TkInspectSoloMode solo_mode) {

    TkShadingOutput out{};

    if (fallback_to_original_art || solo_mode == TkInspectSoloMode::PaintedBaseOnly) {
        out.final_linear_rgb = in.painted_base_rgb;
        out.effective_irradiance_ratio = 1.0f;
        out.effective_roughness = profile.roughness_base;
        out.original_passthrough = fallback_to_original_art;
        return out;
    }

    const TkVec3 calibrated_base_rgb =
        tk_calibrate_pt_albedo(in.painted_base_rgb, profile, pack, in.path_tracing_active);

    const float wetness = clampf(in.wetness, 0.0f, 1.0f);
    float rough = (in.roughness_override >= 0.0f) ? in.roughness_override : profile.roughness_base;
    rough = clampf(rough, profile.roughness_min, profile.roughness_max);
    rough = rough * (1.0f - wetness) + profile.wet_roughness_floor * wetness;
    if (in.is_floor_surface && profile.id != "fresh_blood") {
        /* Reject mirror-like floors per arena rejection guard */
        rough = std::max(rough, pack.rejection_guards.min_floor_roughness);
    }
    out.effective_roughness = rough;

    const TkVec3 N = vec3_normalize(in.world_normal);
    const TkVec3 V = vec3_normalize(in.view_dir);
    const TkVec3 L = vec3_normalize(in.light_dir);
    const float ndotl = std::max(0.0f, vec3_dot(N, L));
    const float ndotv = std::max(1e-4f, vec3_dot(N, V));

    const float ref_irr = std::max(1e-4f, pack.exposure.reference_irradiance);
    const TkVec3 direct_irr = in.direct_irradiance_rgb * (ndotl * clampf(in.shadow_visibility, 0.0f, 1.0f));
    const TkVec3 indirect_irr = in.indirect_probe_rgb;

    /* Baked dark protection: cap indirect ambient lift on authored near-black surfaces */
    const float base_luma = rgb_luma(calibrated_base_rgb);
    const float dark_thresh = std::max(profile.baked_dark_protect_luma,
                                       pack.rejection_guards.preserve_baked_darks_threshold);
    float dark_ambient_scale = 1.0f;
    if (base_luma < dark_thresh && dark_thresh > 1e-4f) {
        const float t = clampf(base_luma / dark_thresh, 0.0f, 1.0f);
        dark_ambient_scale = 0.15f + 0.85f * (t * t);
    }
    TkVec3 protected_indirect = indirect_irr * dark_ambient_scale;

    /* Skin green-cast rejection guard (e.g., Sewer of Styx: reject fluorescent green skin!) */
    TkVec3 total_irr = direct_irr + protected_indirect;
    if (profile.id == "skin") {
        const float rb_avg = 0.5f * (total_irr.x + total_irr.z);
        const float max_g = rb_avg + pack.rejection_guards.max_skin_green_shift * std::max(ref_irr, rb_avg);
        if (total_irr.y > max_g) {
            total_irr.y = max_g;
        }
    }

    /* Calibrated irradiance ratio bounded per material, with baked-highlight compression */
    const float total_luma = rgb_luma(total_irr);
    float ratio = clampf(total_luma / ref_irr, profile.irradiance_ratio_min, profile.irradiance_ratio_max);

    if (base_luma > profile.baked_highlight_suppress_luma && ratio > 1.0f) {
        /* Smoothly suppress additional brightening on already baked highlights */
        const float hi_t = clampf(
            (base_luma - profile.baked_highlight_suppress_luma) /
                std::max(0.05f, 1.0f - profile.baked_highlight_suppress_luma),
            0.0f, 1.0f);
        const float compressed = 1.0f + (ratio - 1.0f) * (1.0f - 0.85f * hi_t);
        ratio = std::min(ratio, compressed);
    }
    out.effective_irradiance_ratio = ratio;

    /* Preserve chromaticity of lighting while scaling by calibrated ratio */
    const TkVec3 irr_chroma = (total_luma > 1e-5f)
                                  ? (total_irr * (1.0f / total_luma))
                                  : TkVec3{1.0f, 1.0f, 1.0f};
    const float direct_frac = (total_luma > 1e-5f)
                                  ? clampf(rgb_luma(direct_irr) / total_luma, 0.0f, 1.0f)
                                  : 0.0f;

    /* Wetness darkens diffuse porosity before specular clearcoat */
    const TkVec3 wet_albedo = calibrated_base_rgb * (1.0f - wetness * (1.0f - profile.wet_darken_factor));
    const float diffuse_energy = 1.0f - profile.metallic * 0.85f;
    const TkVec3 diffuse_total = wet_albedo * irr_chroma * (ratio * diffuse_energy);

    out.direct_component = diffuse_total * direct_frac;
    out.indirect_component = diffuse_total * (1.0f - direct_frac);

    /* Energy-conserving GGX specular */
    const TkVec3 H = vec3_normalize(L + V);
    const float ndoth = std::max(0.0f, vec3_dot(N, H));
    const float vdoth = std::max(0.0f, vec3_dot(V, H));
    const float alpha = std::max(0.02f, rough * rough);
    const float alpha2 = alpha * alpha;
    const float d_denom = (ndoth * ndoth * (alpha2 - 1.0f) + 1.0f);
    const float D = alpha2 / std::max(1e-5f, kPi * d_denom * d_denom);
    const float k = (rough + 1.0f) * (rough + 1.0f) / 8.0f;
    const float gv = ndotv / (ndotv * (1.0f - k) + k);
    const float gl = ndotl / (ndotl * (1.0f - k) + k);
    const float G = gv * gl;
    const float fresnel_pow = std::pow(1.0f - vdoth, 5.0f);
    const TkVec3 F = {
        profile.specular_f0_rgb.x + (1.0f - profile.specular_f0_rgb.x) * fresnel_pow,
        profile.specular_f0_rgb.y + (1.0f - profile.specular_f0_rgb.y) * fresnel_pow,
        profile.specular_f0_rgb.z + (1.0f - profile.specular_f0_rgb.z) * fresnel_pow
    };
    const float spec_denom = std::max(1e-4f, 4.0f * ndotv * std::max(ndotl, 1e-4f));
    TkVec3 spec = F * (D * G / spec_denom) * direct_irr;
    /* Suppress doubling specular on already-baked highlights */
    if (base_luma > profile.baked_highlight_suppress_luma) {
        const float hi_t = clampf(
            (base_luma - profile.baked_highlight_suppress_luma) /
                std::max(0.05f, 1.0f - profile.baked_highlight_suppress_luma),
            0.0f, 1.0f);
        spec = spec * (1.0f - 0.55f * hi_t);
    }
    out.specular_component = spec;

    switch (solo_mode) {
        case TkInspectSoloMode::DirectOnly:
            out.final_linear_rgb = out.direct_component;
            break;
        case TkInspectSoloMode::IndirectOnly:
            out.final_linear_rgb = out.indirect_component;
            break;
        case TkInspectSoloMode::SpecularOnly:
            out.final_linear_rgb = out.specular_component;
            break;
        case TkInspectSoloMode::VisibilityOnly: {
            const float v = clampf(in.shadow_visibility, 0.0f, 1.0f);
            out.final_linear_rgb = {v, v, v};
            break;
        }
        case TkInspectSoloMode::MaterialOnly:
            out.final_linear_rgb = {rough, profile.metallic, profile.specular_f0};
            break;
        case TkInspectSoloMode::None:
        case TkInspectSoloMode::PaintedBaseOnly:
        default:
            out.final_linear_rgb = out.direct_component + out.indirect_component + out.specular_component;
            break;
    }

    return out;
}

/* =========================================================================
 * Developer-Only Frozen-Scene Lighting Inspector
 * ========================================================================= */

void TkLightInspector::begin_frozen_session(const TkArenaLightingPack &baseline_pack) {
    baseline_ = baseline_pack;
    working_ = baseline_pack;
    undo_stack_.clear();
    redo_stack_.clear();
    solo_mode_ = TkInspectSoloMode::None;
    selected_emitter_id_ = working_.emitters.empty() ? std::string() : working_.emitters[0].id;
    active_ = true;
}

bool TkLightInspector::select_emitter(const std::string &emitter_id) {
    if (!active_) return false;
    for (const auto &e : working_.emitters) {
        if (e.id == emitter_id) {
            selected_emitter_id_ = emitter_id;
            return true;
        }
    }
    return false;
}

TkEmitterDesc *TkLightInspector::find_selected_mut() {
    if (!active_ || selected_emitter_id_.empty()) return nullptr;
    for (auto &e : working_.emitters) {
        if (e.id == selected_emitter_id_) return &e;
    }
    return nullptr;
}

void TkLightInspector::push_undo_snapshot() {
    if (undo_stack_.size() >= kMaxUndoDepth) {
        undo_stack_.erase(undo_stack_.begin());
    }
    undo_stack_.push_back(working_);
    redo_stack_.clear();
    working_.generation += 1u;
}

bool TkLightInspector::move_selected(const TkVec3 &new_position) {
    TkEmitterDesc *e = find_selected_mut();
    if (!e) return false;
    push_undo_snapshot();
    e = find_selected_mut();
    e->position = new_position;
    return true;
}

bool TkLightInspector::set_selected_direction(const TkVec3 &new_direction) {
    TkEmitterDesc *e = find_selected_mut();
    if (!e) return false;
    push_undo_snapshot();
    e = find_selected_mut();
    e->direction = vec3_normalize(new_direction);
    return true;
}

bool TkLightInspector::set_selected_color(const TkVec3 &new_color_rgb) {
    TkEmitterDesc *e = find_selected_mut();
    if (!e) return false;
    push_undo_snapshot();
    e = find_selected_mut();
    e->color_rgb = {
        std::max(0.0f, new_color_rgb.x),
        std::max(0.0f, new_color_rgb.y),
        std::max(0.0f, new_color_rgb.z)
    };
    return true;
}

bool TkLightInspector::set_selected_intensity(float new_intensity) {
    if (!std::isfinite(new_intensity) || new_intensity < 0.0f) return false;
    TkEmitterDesc *e = find_selected_mut();
    if (!e) return false;
    push_undo_snapshot();
    e = find_selected_mut();
    e->intensity = new_intensity;
    return true;
}

bool TkLightInspector::set_selected_extent(const TkVec2 &new_extent) {
    if (!std::isfinite(new_extent.x) || !std::isfinite(new_extent.y) ||
        new_extent.x <= 0.0f || new_extent.y <= 0.0f) {
        return false;
    }
    TkEmitterDesc *e = find_selected_mut();
    if (!e) return false;
    push_undo_snapshot();
    e = find_selected_mut();
    e->extent = new_extent;
    return true;
}

bool TkLightInspector::set_selected_casts_shadows(bool casts_shadows) {
    TkEmitterDesc *e = find_selected_mut();
    if (!e) return false;
    push_undo_snapshot();
    e = find_selected_mut();
    e->casts_shadows = casts_shadows;
    return true;
}

bool TkLightInspector::set_exposure_lock(bool locked) {
    if (!active_) return false;
    push_undo_snapshot();
    working_.exposure.locked = locked;
    return true;
}

bool TkLightInspector::set_exposure_ev(float ev100) {
    if (!active_ || !std::isfinite(ev100)) return false;
    push_undo_snapshot();
    working_.exposure.ev100 = clampf(ev100, working_.exposure.min_ev, working_.exposure.max_ev);
    return true;
}

float TkLightInspector::resolve_effective_exposure(float proposed_auto_ev) const {
    if (working_.exposure.locked) {
        return working_.exposure.ev100;
    }
    return clampf(proposed_auto_ev, working_.exposure.min_ev, working_.exposure.max_ev);
}

bool TkLightInspector::undo() {
    if (!active_ || undo_stack_.empty()) return false;
    const uint64_t next_gen = working_.generation + 1u;
    redo_stack_.push_back(working_);
    working_ = undo_stack_.back();
    undo_stack_.pop_back();
    working_.generation = next_gen;
    return true;
}

bool TkLightInspector::redo() {
    if (!active_ || redo_stack_.empty()) return false;
    const uint64_t next_gen = working_.generation + 1u;
    undo_stack_.push_back(working_);
    working_ = redo_stack_.back();
    redo_stack_.pop_back();
    working_.generation = next_gen;
    return true;
}

std::vector<TkInspectorDiffEntry> TkLightInspector::compute_live_diff() const {
    std::vector<TkInspectorDiffEntry> diff;
    if (!active_) return diff;

    if (baseline_.exposure.locked != working_.exposure.locked) {
        diff.push_back({"exposure", "locked",
                        baseline_.exposure.locked ? "true" : "false",
                        working_.exposure.locked ? "true" : "false"});
    }
    if (std::fabs(baseline_.exposure.ev100 - working_.exposure.ev100) > 1e-4f) {
        diff.push_back({"exposure", "ev100",
                        fmt_float(baseline_.exposure.ev100),
                        fmt_float(working_.exposure.ev100)});
    }

    const size_t n = std::min(baseline_.emitters.size(), working_.emitters.size());
    for (size_t i = 0; i < n; ++i) {
        const auto &b = baseline_.emitters[i];
        const auto &w = working_.emitters[i];
        if (vec3_length(b.position - w.position) > 1e-4f) {
            diff.push_back({w.id, "position", fmt_vec3(b.position), fmt_vec3(w.position)});
        }
        if (vec3_length(b.direction - w.direction) > 1e-4f) {
            diff.push_back({w.id, "direction", fmt_vec3(b.direction), fmt_vec3(w.direction)});
        }
        if (vec3_length(b.color_rgb - w.color_rgb) > 1e-4f) {
            diff.push_back({w.id, "color_rgb", fmt_vec3(b.color_rgb), fmt_vec3(w.color_rgb)});
        }
        if (std::fabs(b.intensity - w.intensity) > 1e-4f) {
            diff.push_back({w.id, "intensity", fmt_float(b.intensity), fmt_float(w.intensity)});
        }
        if (b.casts_shadows != w.casts_shadows) {
            diff.push_back({w.id, "casts_shadows",
                            b.casts_shadows ? "true" : "false",
                            w.casts_shadows ? "true" : "false"});
        }
    }
    return diff;
}

/* =========================================================================
 * GPU Buffer Packing (Matches src/render/shaders/tk_pcss_lighting.comp)
 * ========================================================================= */

void pack_gpu_buffers(
    const TkArenaLightingPack &pack,
    const TkMaterialProfileLibrary &materials,
    const std::vector<TkShadowTileAllocation> &tiles,
    const TkIrradianceProbeVolume &probes,
    std::vector<TkGpuLight> *out_lights,
    std::vector<TkGpuSurfaceProfile> *out_profiles,
    std::vector<TkGpuIrradianceProbe> *out_probes,
    std::vector<TkGpuFogVolume> *out_fogs) {

    if (out_lights) {
        out_lights->clear();
        std::unordered_map<uint32_t, const TkShadowTileAllocation *> tile_map;
        for (const auto &t : tiles) {
            tile_map[t.emitter_index] = &t;
        }
        for (uint32_t i = 0; i < pack.emitters.size(); ++i) {
            const TkEmitterDesc &e = pack.emitters[i];
            TkGpuLight gl{};
            const auto it = tile_map.find(i);
            if (it != tile_map.end()) {
                const TkShadowTileAllocation *t = it->second;
                for (int k = 0; k < 16; ++k) gl.light_view_proj[k] = t->light_view_proj.m[k];
                gl.atlas_rect_uv[0] = t->uv_min[0];
                gl.atlas_rect_uv[1] = t->uv_min[1];
                gl.atlas_rect_uv[2] = t->uv_max[0];
                gl.atlas_rect_uv[3] = t->uv_max[1];
                gl.shadow_params[0] = t->scene_normal_bias;
                gl.shadow_params[1] = t->scene_slope_bias;
                gl.shadow_params[2] = t->depth_far - t->depth_near;
                gl.shadow_params[3] = t->world_units_per_texel;
                gl.flags[1] = 1u;
            } else {
                TkMat4 ident{};
                for (int k = 0; k < 16; ++k) gl.light_view_proj[k] = ident.m[k];
                gl.flags[1] = 0u;
            }
            gl.position_radius[0] = e.position.x;
            gl.position_radius[1] = e.position.y;
            gl.position_radius[2] = e.position.z;
            gl.position_radius[3] = e.falloff_radius;

            gl.direction_exponent[0] = e.direction.x;
            gl.direction_exponent[1] = e.direction.y;
            gl.direction_exponent[2] = e.direction.z;
            gl.direction_exponent[3] = e.falloff_exponent;

            gl.color_intensity[0] = e.color_rgb.x;
            gl.color_intensity[1] = e.color_rgb.y;
            gl.color_intensity[2] = e.color_rgb.z;
            gl.color_intensity[3] = e.intensity;

            gl.extent_cones[0] = e.extent.x;
            gl.extent_cones[1] = e.extent.y;
            gl.extent_cones[2] = std::cos(e.inner_cone_deg * kDegToRad);
            gl.extent_cones[3] = std::cos(e.outer_cone_deg * kDegToRad);

            gl.flags[0] = static_cast<uint32_t>(e.type);
            gl.flags[2] = e.alpha_aware_caster ? 1u : 0u;
            gl.flags[3] = e.affected_layers;
            out_lights->push_back(gl);
        }
    }

    if (out_profiles) {
        out_profiles->clear();
        for (const auto &p : materials.profiles) {
            TkGpuSurfaceProfile gp{};
            gp.pbr_params[0] = p.roughness_base;
            gp.pbr_params[1] = p.roughness_min;
            gp.pbr_params[2] = p.roughness_max;
            gp.pbr_params[3] = p.metallic;

            gp.f0_relief[0] = p.specular_f0_rgb.x;
            gp.f0_relief[1] = p.specular_f0_rgb.y;
            gp.f0_relief[2] = p.specular_f0_rgb.z;
            gp.f0_relief[3] = p.normal_relief_scale;

            gp.ratio_bounds[0] = p.irradiance_ratio_min;
            gp.ratio_bounds[1] = p.irradiance_ratio_max;
            gp.ratio_bounds[2] = p.baked_highlight_suppress_luma;
            gp.ratio_bounds[3] = p.baked_dark_protect_luma;

            gp.wet_params[0] = p.wet_roughness_floor;
            gp.wet_params[1] = p.wet_darken_factor;
            gp.wet_params[2] = p.clearcoat_weight;
            gp.wet_params[3] = p.protect_painted_detail ? 1.0f : 0.0f;
            out_profiles->push_back(gp);
        }
    }

    if (out_probes) {
        out_probes->clear();
        for (const auto &pr : probes.probes()) {
            TkGpuIrradianceProbe gp{};
            gp.pos_valid[0] = pr.position.x;
            gp.pos_valid[1] = pr.position.y;
            gp.pos_valid[2] = pr.position.z;
            gp.pos_valid[3] = pr.valid ? 1.0f : 0.0f;

            auto copy_face = [](float dst[4], const TkVec3 &src) {
                dst[0] = src.x; dst[1] = src.y; dst[2] = src.z; dst[3] = 0.0f;
            };
            copy_face(gp.face_pos_x, pr.face_irradiance[0]);
            copy_face(gp.face_neg_x, pr.face_irradiance[1]);
            copy_face(gp.face_pos_y, pr.face_irradiance[2]);
            copy_face(gp.face_neg_y, pr.face_irradiance[3]);
            copy_face(gp.face_pos_z, pr.face_irradiance[4]);
            copy_face(gp.face_neg_z, pr.face_irradiance[5]);
            out_probes->push_back(gp);
        }
    }

    if (out_fogs) {
        out_fogs->clear();
        for (const auto &f : pack.fog_volumes) {
            TkGpuFogVolume gf{};
            gf.bounds_min_density[0] = f.bounds_min.x;
            gf.bounds_min_density[1] = f.bounds_min.y;
            gf.bounds_min_density[2] = f.bounds_min.z;
            gf.bounds_min_density[3] = f.density;

            gf.bounds_max_ext[0] = f.bounds_max.x;
            gf.bounds_max_ext[1] = f.bounds_max.y;
            gf.bounds_max_ext[2] = f.bounds_max.z;
            gf.bounds_max_ext[3] = f.extinction;

            gf.scatter_aniso[0] = f.scattering_rgb.x;
            gf.scatter_aniso[1] = f.scattering_rgb.y;
            gf.scatter_aniso[2] = f.scattering_rgb.z;
            gf.scatter_aniso[3] = f.anisotropy_g;

            gf.height_pad[0] = f.height_falloff;
            out_fogs->push_back(gf);
        }
    }
}

} // namespace tk::remaster

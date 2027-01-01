#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "tk_build_worker.h"
#include "tk_disc_verify.h"
#include "lzma/LzmaDec.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <thread>
#include <tuple>

namespace fs = std::filesystem;

namespace tk::host {

namespace {

constexpr int kExpectedTracks = 14;
constexpr uint64_t kCanonicalSingleBinSize = 625982448ULL;
constexpr const char* kExpectedBootLoadAddr = "0x801A0000";
constexpr const char* kExpectedBootEntryPc = "0x801B1F34";
constexpr const char* kExpectedBootTextSize = "0x00047000";
constexpr const char* kExpectedBootStackBase = "0x801FFFF0";
constexpr uint32_t kExpectedGameExeLoadAddr = 0x80010000u;
constexpr uint32_t kExpectedGameExeEntryPc = 0x800665E0u;
constexpr uint32_t kExpectedGameExePayloadSize = 0x0008F800u;
constexpr const char* kExpectedDiscFp =
    "26c072b61ea27ed27bc2ddfea7d9f9f7a901a37b072914d72a60249460d22222";
constexpr const char* kDiscAllowlistRelPath =
    "profiles/tk-us-19981013-uncensored/disc_allowlist.json";
constexpr const char* kPromptRegionsRelPath =
    "profiles/tk-us-19981013-uncensored/prompt_regions.json";
constexpr const char* kRemasterPackRelDir =
    "profiles/tk-us-19981013-uncensored/remaster";

// Win32 CommandLineToArgvW-compatible argument quoting (never uses cmd.exe).
std::wstring quote_win32_arg(const std::wstring& arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
        return arg;
    }
    std::wstring out;
    out.push_back(L'"');
    for (auto it = arg.begin();; ++it) {
        size_t backslashes = 0;
        while (it != arg.end() && *it == L'\\') {
            ++it;
            ++backslashes;
        }
        if (it == arg.end()) {
            out.append(backslashes * 2, L'\\');
            break;
        }
        if (*it == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            out.push_back(L'"');
        } else {
            out.append(backslashes, L'\\');
            out.push_back(*it);
        }
    }
    out.push_back(L'"');
    return out;
}

std::wstring build_command_line(const fs::path& exe_path, const std::vector<std::string>& args) {
    std::wstring cmd = quote_win32_arg(exe_path.wstring());
    for (const auto& a : args) {
        cmd.push_back(L' ');
        cmd += quote_win32_arg(utf8_to_wide(a));
    }
    return cmd;
}

struct Win32CaseInsensitiveLess {
    bool operator()(const std::wstring& a, const std::wstring& b) const {
        return _wcsicmp(a.c_str(), b.c_str()) < 0;
    }
};

// Builds a sorted UTF-16 environment block inheriting current env + overrides.
std::vector<wchar_t> build_environment_block(const std::map<std::string, std::string>& overrides) {
    std::map<std::wstring, std::wstring, Win32CaseInsensitiveLess> env_map;
    if (LPWCH raw = GetEnvironmentStringsW()) {
        const wchar_t* p = raw;
        while (*p) {
            std::wstring entry(p);
            p += entry.size() + 1;
            size_t eq = entry.find(L'=');
            if (eq != std::wstring::npos && eq > 0) {
                env_map[entry.substr(0, eq)] = entry.substr(eq + 1);
            }
        }
        FreeEnvironmentStringsW(raw);
    }
    for (const auto& [k, v] : overrides) {
        env_map[utf8_to_wide(k)] = utf8_to_wide(v);
    }

    std::vector<wchar_t> block;
    for (const auto& [k, v] : env_map) {
        block.insert(block.end(), k.begin(), k.end());
        block.push_back(L'=');
        block.insert(block.end(), v.begin(), v.end());
        block.push_back(L'\0');
    }
    if (block.empty()) block.push_back(L'\0');
    block.push_back(L'\0');
    return block;
}

// Builds a strictly isolated UTF-16 environment block containing ONLY the kit tool
// directories (if any) + Windows System32/Windows in PATH, with ZERO leakage of
// host dev tools (CMake, Ninja, Python, MSYS2, Git).
std::vector<wchar_t> build_isolated_environment_block(const std::vector<fs::path>& prepend_path_dirs) {
    std::map<std::wstring, std::wstring, Win32CaseInsensitiveLess> env_map;
    static const wchar_t* kKeepVars[] = {
        L"SYSTEMROOT", L"SystemRoot", L"WINDIR", L"TEMP", L"TMP",
        L"NUMBER_OF_PROCESSORS", L"OS", L"COMSPEC",
        L"LOCALAPPDATA", L"APPDATA", L"USERPROFILE", L"PSX_RESIDENT_CACHE"
    };
    wchar_t buf[32768];
    for (const wchar_t* name : kKeepVars) {
        DWORD n = GetEnvironmentVariableW(name, buf, 32768);
        if (n > 0 && n < 32768) {
            env_map[name] = std::wstring(buf, n);
        }
    }

    std::wstring win_root = L"C:\\Windows";
    auto sr_it = env_map.find(L"SystemRoot");
    if (sr_it != env_map.end() && !sr_it->second.empty()) {
        win_root = sr_it->second;
    }

    std::wstring path_val;
    auto append_path = [&](const std::wstring& seg) {
        if (seg.empty()) return;
        if (!path_val.empty()) path_val.push_back(L';');
        path_val += seg;
    };
    for (const auto& d : prepend_path_dirs) {
        if (!d.empty()) append_path(d.wstring());
    }
    append_path((fs::path(win_root) / L"System32").wstring());
    append_path(win_root);
    env_map[L"PATH"] = path_val;

    std::vector<wchar_t> block;
    for (const auto& [k, v] : env_map) {
        block.insert(block.end(), k.begin(), k.end());
        block.push_back(L'=');
        block.insert(block.end(), v.begin(), v.end());
        block.push_back(L'\0');
    }
    if (block.empty()) block.push_back(L'\0');
    block.push_back(L'\0');
    return block;
}

bool read_binary_file(const fs::path& src, std::vector<uint8_t>& out, size_t max_bytes, std::string* err) {
    HANDLE hf = CreateFileW(src.c_str(), GENERIC_READ,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (hf == INVALID_HANDLE_VALUE) {
        if (err) *err = "Cannot open file: " + path_to_utf8(src);
        return false;
    }
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(hf, &sz) || sz.QuadPart < 0 || (uint64_t)sz.QuadPart > (uint64_t)max_bytes) {
        CloseHandle(hf);
        if (err) *err = "File size out of bounds: " + path_to_utf8(src);
        return false;
    }
    out.resize((size_t)sz.QuadPart);
    size_t off = 0;
    while (off < out.size()) {
        DWORD chunk = (DWORD)std::min<size_t>(out.size() - off, 1024 * 1024);
        DWORD got = 0;
        if (!ReadFile(hf, out.data() + off, chunk, &got, nullptr) || got == 0) {
            CloseHandle(hf);
            if (err) *err = "Read failed for: " + path_to_utf8(src);
            return false;
        }
        off += got;
    }
    CloseHandle(hf);
    return true;
}

bool read_text_file(const fs::path& src, std::string& out, size_t max_bytes, std::string* err) {
    std::vector<uint8_t> raw;
    if (!read_binary_file(src, raw, max_bytes, err)) return false;
    out.assign(reinterpret_cast<const char*>(raw.data()), raw.size());
    return true;
}

std::string ascii_lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

std::string ascii_upper(std::string s) {
    for (char& c : s) c = (char)std::toupper((unsigned char)c);
    return s;
}

std::string trim_ascii(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace((unsigned char)s[a])) ++a;
    size_t b = s.size();
    while (b > a && std::isspace((unsigned char)s[b - 1])) --b;
    return s.substr(a, b - a);
}

std::string hex8_upper(uint32_t v) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%08X", v);
    return buf;
}

std::string hex32_0x(uint32_t v) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "0x%08X", v);
    return buf;
}

std::string hex_min_upper(uint32_t v) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%X", v);
    return buf;
}

inline uint32_t read_le32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

inline bool is_word_char(char c) {
    return std::isalnum((unsigned char)c) || c == '_';
}

bool parse_hex8(const char* p, uint32_t& out) {
    uint32_t v = 0;
    for (int i = 0; i < 8; ++i) {
        char c = p[i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= (uint32_t)(c - '0');
        else if (c >= 'a' && c <= 'f') v |= (uint32_t)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= (uint32_t)(c - 'A' + 10);
        else return false;
    }
    out = v;
    return true;
}

// ===========================================================================
// Minimal Self-Contained RFC 8259 JSON DOM Parser (overlays.json / kit_manifest)
// ===========================================================================

struct JsonVal {
    enum class Type { Null, Bool, Int, Double, String, Array, Object };
    Type type = Type::Null;
    bool bool_val = false;
    int64_t int_val = 0;
    double double_val = 0.0;
    std::string str_val;
    std::vector<JsonVal> arr_val;
    std::map<std::string, JsonVal> obj_val;

    const JsonVal* find(const std::string& key) const {
        if (type != Type::Object) return nullptr;
        auto it = obj_val.find(key);
        return (it == obj_val.end()) ? nullptr : &it->second;
    }

    std::string as_string(const std::string& def = "") const {
        return (type == Type::String) ? str_val : def;
    }

    bool as_u64(uint64_t& out) const {
        if (type == Type::Int && int_val >= 0) {
            out = (uint64_t)int_val;
            return true;
        }
        if (type == Type::String) {
            std::string t = trim_ascii(str_val);
            if (t.empty()) return false;
            char* end = nullptr;
            unsigned long long v = std::strtoull(t.c_str(), &end, 0);
            if (end && *end == '\0') {
                out = (uint64_t)v;
                return true;
            }
        }
        return false;
    }

    bool as_u32(uint32_t& out) const {
        uint64_t v = 0;
        if (!as_u64(v) || v > 0xFFFFFFFFULL) return false;
        out = (uint32_t)v;
        return true;
    }
};

struct JsonDomParser {
    const std::string& s;
    size_t pos = 0;
    int depth = 0;

    void skip_ws() {
        while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\t' ||
                                  s[pos] == '\r' || s[pos] == '\n')) {
            ++pos;
        }
    }

    bool parse_string_raw(std::string& out) {
        skip_ws();
        if (pos >= s.size() || s[pos] != '"') return false;
        ++pos;
        out.clear();
        while (pos < s.size()) {
            char c = s[pos++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos >= s.size()) return false;
                char esc = s[pos++];
                switch (esc) {
                    case '"':  out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/':  out.push_back('/'); break;
                    case 'b':  out.push_back('\b'); break;
                    case 'f':  out.push_back('\f'); break;
                    case 'n':  out.push_back('\n'); break;
                    case 'r':  out.push_back('\r'); break;
                    case 't':  out.push_back('\t'); break;
                    case 'u': {
                        if (pos + 4 > s.size()) return false;
                        unsigned code = 0;
                        for (int i = 0; i < 4; ++i) {
                            char h = s[pos++];
                            code <<= 4;
                            if (h >= '0' && h <= '9') code |= (unsigned)(h - '0');
                            else if (h >= 'a' && h <= 'f') code |= (unsigned)(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') code |= (unsigned)(h - 'A' + 10);
                            else return false;
                        }
                        if (code < 0x80u) {
                            out.push_back((char)code);
                        } else if (code < 0x800u) {
                            out.push_back((char)(0xC0u | (code >> 6)));
                            out.push_back((char)(0x80u | (code & 0x3Fu)));
                        } else {
                            out.push_back((char)(0xE0u | (code >> 12)));
                            out.push_back((char)(0x80u | ((code >> 6) & 0x3Fu)));
                            out.push_back((char)(0x80u | (code & 0x3Fu)));
                        }
                        break;
                    }
                    default: return false;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool parse_value(JsonVal& out) {
        if (depth > 64) return false;
        skip_ws();
        if (pos >= s.size()) return false;
        char c = s[pos];
        if (c == '"') {
            out.type = JsonVal::Type::String;
            return parse_string_raw(out.str_val);
        }
        if (c == '{') {
            ++pos;
            ++depth;
            out.type = JsonVal::Type::Object;
            skip_ws();
            if (pos < s.size() && s[pos] == '}') {
                ++pos;
                --depth;
                return true;
            }
            for (;;) {
                std::string key;
                if (!parse_string_raw(key)) { --depth; return false; }
                skip_ws();
                if (pos >= s.size() || s[pos] != ':') { --depth; return false; }
                ++pos;
                JsonVal val;
                if (!parse_value(val)) { --depth; return false; }
                out.obj_val[std::move(key)] = std::move(val);
                skip_ws();
                if (pos >= s.size()) { --depth; return false; }
                if (s[pos] == '}') { ++pos; --depth; return true; }
                if (s[pos] != ',') { --depth; return false; }
                ++pos;
            }
        }
        if (c == '[') {
            ++pos;
            ++depth;
            out.type = JsonVal::Type::Array;
            skip_ws();
            if (pos < s.size() && s[pos] == ']') {
                ++pos;
                --depth;
                return true;
            }
            for (;;) {
                JsonVal item;
                if (!parse_value(item)) { --depth; return false; }
                out.arr_val.push_back(std::move(item));
                skip_ws();
                if (pos >= s.size()) { --depth; return false; }
                if (s[pos] == ']') { ++pos; --depth; return true; }
                if (s[pos] != ',') { --depth; return false; }
                ++pos;
            }
        }
        if (s.compare(pos, 4, "true") == 0) {
            pos += 4;
            out.type = JsonVal::Type::Bool;
            out.bool_val = true;
            return true;
        }
        if (s.compare(pos, 5, "false") == 0) {
            pos += 5;
            out.type = JsonVal::Type::Bool;
            out.bool_val = false;
            return true;
        }
        if (s.compare(pos, 4, "null") == 0) {
            pos += 4;
            out.type = JsonVal::Type::Null;
            return true;
        }
        if (c == '-' || std::isdigit((unsigned char)c)) {
            size_t start = pos;
            if (s[pos] == '-') ++pos;
            bool is_float = false;
            if (pos >= s.size() || !std::isdigit((unsigned char)s[pos])) return false;
            while (pos < s.size() && std::isdigit((unsigned char)s[pos])) ++pos;
            if (pos < s.size() && s[pos] == '.') {
                is_float = true;
                ++pos;
                if (pos >= s.size() || !std::isdigit((unsigned char)s[pos])) return false;
                while (pos < s.size() && std::isdigit((unsigned char)s[pos])) ++pos;
            }
            if (pos < s.size() && (s[pos] == 'e' || s[pos] == 'E')) {
                is_float = true;
                ++pos;
                if (pos < s.size() && (s[pos] == '+' || s[pos] == '-')) ++pos;
                if (pos >= s.size() || !std::isdigit((unsigned char)s[pos])) return false;
                while (pos < s.size() && std::isdigit((unsigned char)s[pos])) ++pos;
            }
            std::string num_str = s.substr(start, pos - start);
            if (is_float) {
                out.type = JsonVal::Type::Double;
                out.double_val = std::strtod(num_str.c_str(), nullptr);
            } else {
                out.type = JsonVal::Type::Int;
                out.int_val = std::strtoll(num_str.c_str(), nullptr, 10);
            }
            return true;
        }
        return false;
    }
};

bool parse_json_text(const std::string& text, JsonVal& out, std::string* err) {
    JsonDomParser p{text, 0, 0};
    if (!p.parse_value(out)) {
        if (err) *err = "JSON parse error at offset " + std::to_string(p.pos);
        return false;
    }
    p.skip_ws();
    if (p.pos != text.size()) {
        if (err) *err = "Unexpected trailing JSON content at offset " + std::to_string(p.pos);
        return false;
    }
    return true;
}

std::vector<std::string> default_runtime_contract_defines() {
    return {
        "PSX_DIRECT_GUEST_MEMORY=0",
        "PSX_ENABLE_BLOCK_CYCLES=1",
        "PSX_EXECUTION_COUNTS=1",
        "PSX_GL_BATCH_HLE=1",
        "PSX_HAS_DIAGNOSTIC_RINGS=0",
        "PSX_HAS_GAME_CODEGEN=1",
        "PSX_HAS_GAME_DISPATCH=1",
        "PSX_HAS_LOBBY_CLIENT=1",
        "PSX_HAS_OVERLAY_DISPATCH=1",
        "PSX_HAS_RECOMP_NET=1",
        "PSX_HAS_TCP_DEBUG=0",
        "PSX_MAX_PLAYERS=5",
        "PSX_MEMCARD_SLOTS=2",
        "PSX_MOD_SESSION_RESOURCES=0",
        "PSX_NATIVE_BUILD=1",
        "PSX_NATIVE_CAPTURE_JOBS=1",
        "PSX_NATIVE_CPU_SPANS=1",
        "PSX_NATIVE_FRAME_SUBMISSION=1",
        "PSX_NATIVE_HOST_PACING=1",
        "PSX_NATIVE_PRECISION_SLICES=0",
        "PSX_NATIVE_RESIDENT_PREPARATION=1",
        "PSX_NATIVE_STATIC_CALLS=0",
        "PSX_NATIVE_TAIL_CHAINS=0",
        "PSX_NO_DEBUG_TOOLS=1",
        "PSX_OVERLAY_FLAVOR=2",
        "PSX_PGXP=1",
        "PSX_PGXP_DATAFLOW=0",
        "PSX_PGXP_DEMAND_REGIONS=0",
        "PSX_PGXP_OPERATIONS=0",
        "PSX_SHARED_PRESENT_IMAGES=1",
        "NDEBUG"
    };
}

// ===========================================================================
// Strategy A Static Overlay Transform, Ranges CRC32, & Dispatcher Emitter
// (Mirrors packaging/kit_compile_recipe.py --mode static-overlays)
// ===========================================================================

uint32_t zlib_crc32_update(uint32_t prev_crc, const uint8_t* data, size_t len) {
    static const auto kTable = []() {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256u; ++i) {
            uint32_t c = i;
            for (int b = 0; b < 8; ++b) {
                c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            }
            t[i] = c;
        }
        return t;
    }();
    uint32_t c = prev_crc ^ 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        c = kTable[(c ^ data[i]) & 0xFFu] ^ (c >> 8);
    }
    return c ^ 0xFFFFFFFFu;
}

struct OverlayExcludedRange {
    uint32_t start = 0;
    uint32_t end = 0;
    std::string sha256;
};

struct OverlayBuildSpec {
    bool is_psx_exe = false;
    std::string iso_file;
    uint64_t file_offset = 0;
    uint32_t base = 0;
    uint32_t address = 0;
    uint32_t size = 0;
    uint32_t load_addr = 0;
    std::string expected_sha256;
    std::vector<std::string> entries;
    std::vector<OverlayExcludedRange> excluded_ranges;
};

struct StaticOverlayVariant {
    uint32_t addr = 0;
    uint32_t crc = 0;
    std::vector<std::pair<uint32_t, uint32_t>> ranges;
    std::string symbol;
    std::string range_sym;
};

bool load_overlays_json(const fs::path& overlays_path,
                        std::vector<OverlayBuildSpec>& out_specs,
                        std::string* err) {
    out_specs.clear();
    std::string text;
    if (!read_text_file(overlays_path, text, 8 * 1024 * 1024, err)) return false;

    JsonVal root;
    if (!parse_json_text(text, root, err)) return false;

    const JsonVal* images = root.find("images");
    if (!images || images->type != JsonVal::Type::Array) {
        if (err) *err = "aot/overlays.json is missing required 'images' array.";
        return false;
    }

    for (const auto& img : images->arr_val) {
        if (img.type != JsonVal::Type::Object) continue;
        const JsonVal* method_v = img.find("method");
        std::string method = method_v ? method_v->as_string() : "";
        if (method == "psx_exe") {
            const JsonVal* files = img.find("files");
            if (!files || files->type != JsonVal::Type::Array) {
                if (err) *err = "aot/overlays.json psx_exe entry missing 'files' array.";
                return false;
            }
            std::vector<std::string> entries;
            if (const JsonVal* ev = img.find("entries"); ev && ev->type == JsonVal::Type::Array) {
                for (const auto& e : ev->arr_val) {
                    if (e.type == JsonVal::Type::String && !e.str_val.empty()) {
                        entries.push_back(e.str_val);
                    }
                }
            }
            std::vector<OverlayExcludedRange> excl;
            if (const JsonVal* xv = img.find("excluded_ranges"); xv && xv->type == JsonVal::Type::Array) {
                for (const auto& er : xv->arr_val) {
                    OverlayExcludedRange r;
                    const JsonVal* sv = er.find("start");
                    const JsonVal* ev2 = er.find("end");
                    const JsonVal* shv = er.find("sha256");
                    if (!sv || !ev2 || !sv->as_u32(r.start) || !ev2->as_u32(r.end)) {
                        if (err) *err = "Malformed excluded_ranges entry in aot/overlays.json.";
                        return false;
                    }
                    if (shv && shv->type == JsonVal::Type::String) {
                        r.sha256 = ascii_lower(shv->str_val);
                    }
                    excl.push_back(std::move(r));
                }
            }
            for (const auto& fv : files->arr_val) {
                if (fv.type != JsonVal::Type::String || fv.str_val.empty()) continue;
                OverlayBuildSpec spec;
                spec.is_psx_exe = true;
                spec.iso_file = fv.str_val;
                spec.entries = entries;
                spec.excluded_ranges = excl;
                out_specs.push_back(std::move(spec));
            }
        } else if (method == "fixed_address_extents") {
            const JsonVal* extents = img.find("extents");
            if (!extents || extents->type != JsonVal::Type::Array) {
                if (err) *err = "aot/overlays.json fixed_address_extents entry missing 'extents' array.";
                return false;
            }
            for (const auto& ext : extents->arr_val) {
                OverlayBuildSpec spec;
                spec.is_psx_exe = false;
                const JsonVal* fv = ext.find("file");
                const JsonVal* foff = ext.find("file_offset");
                const JsonVal* bv = ext.find("base");
                const JsonVal* av = ext.find("address");
                const JsonVal* szv = ext.find("size");
                const JsonVal* shv = ext.find("sha256");
                const JsonVal* lav = ext.find("load_addr");
                const JsonVal* ev = ext.find("entries");

                if (!fv || fv->type != JsonVal::Type::String || fv->str_val.empty() ||
                    !av || !av->as_u32(spec.address) ||
                    !szv || !szv->as_u32(spec.size) ||
                    !lav || !lav->as_u32(spec.load_addr)) {
                    if (err) *err = "Malformed extent entry in aot/overlays.json.";
                    return false;
                }
                spec.iso_file = fv->str_val;
                if (foff) foff->as_u64(spec.file_offset);
                if (bv) bv->as_u32(spec.base);
                if (shv && shv->type == JsonVal::Type::String) {
                    spec.expected_sha256 = ascii_lower(shv->str_val);
                }
                if (ev && ev->type == JsonVal::Type::Array) {
                    for (const auto& e : ev->arr_val) {
                        if (e.type == JsonVal::Type::String && !e.str_val.empty()) {
                            spec.entries.push_back(e.str_val);
                        }
                    }
                }
                out_specs.push_back(std::move(spec));
            }
        } else {
            if (err) *err = "Unsupported aot/overlays.json image method: " + method;
            return false;
        }
    }
    return true;
}

std::map<std::string, std::string> load_allowlist_iso_hashes(const fs::path& allowlist_path) {
    std::map<std::string, std::string> out;
    if (allowlist_path.empty()) return out;
    std::string text;
    if (!read_text_file(allowlist_path, text, 4 * 1024 * 1024, nullptr)) return out;
    JsonVal root;
    if (!parse_json_text(text, root, nullptr)) return out;
    const JsonVal* files = root.find("iso_files");
    if (!files || files->type != JsonVal::Type::Array) return out;
    for (const auto& item : files->arr_val) {
        const JsonVal* pv = item.find("path");
        const JsonVal* shv = item.find("sha256");
        if (pv && shv && pv->type == JsonVal::Type::String && shv->type == JsonVal::Type::String) {
            std::string key = ascii_upper(pv->str_val);
            std::replace(key.begin(), key.end(), '\\', '/');
            out[key] = ascii_lower(shv->str_val);
        }
    }
    return out;
}

/* The generated C leaves a function at each call and the dispatcher then asks for
 * the address behind the call. Without an entry there the interpreter runs until
 * the next call, which was a quarter of all guest instructions. So every case of a
 * body's resume switch gets one. out_resume: entry, function whose code it lies in.
 * Same as add_resume_entries() in packaging/kit_compile_recipe.py. */
void add_resume_entries(const std::string& ns,
                        const std::vector<uint32_t>& func_addrs,
                        std::string& src,
                        std::vector<std::pair<uint32_t, uint32_t>>& out_resume) {
    const std::set<uint32_t> funcs(func_addrs.begin(), func_addrs.end());
    std::set<uint32_t> known = funcs;
    const std::string heads[2] = {"void " + ns + "_func_", "void " + ns + "_alias_body_"};
    const std::string tails[2] = {"(CPUState* cpu)", "(CPUState* cpu, uint32_t entry)"};
    std::string more;
    uint32_t host = 0;
    int kind = 0;
    bool inside = false;
    out_resume.clear();
    for (size_t pos = 0; pos < src.size();) {
        size_t nl = src.find('\n', pos);
        if (nl == std::string::npos) nl = src.size();
        const char* line = src.data() + pos;
        const size_t len = nl - pos;
        pos = nl + 1;
        if (len > 5 && std::memcmp(line, "void ", 5) == 0) {
            host = 0;
            inside = false;
            for (int k = 0; k < 2; ++k) {
                uint32_t va = 0;
                if (len == heads[k].size() + 8 + tails[k].size() &&
                    std::memcmp(line, heads[k].data(), heads[k].size()) == 0 &&
                    std::memcmp(line + heads[k].size() + 8, tails[k].data(), tails[k].size()) == 0 &&
                    parse_hex8(line + heads[k].size(), va) && funcs.count(va)) {
                    host = va;
                    kind = k;
                }
            }
            continue;
        }
        if (!host) continue;
        size_t i = 0;
        while (i < len && line[i] == ' ') ++i;
        if (len - i == 16 && std::memcmp(line + i, "switch (_cont) {", 16) == 0) {
            inside = true;   /* a jump table has cases of the same form */
            continue;
        }
        if (len - i >= 9 && std::memcmp(line + i, "default: ", 9) == 0) inside = false;
        if (!inside) continue;
        uint32_t entry = 0;
        if (len - i >= 23 && std::memcmp(line + i, "case 0x", 7) == 0 &&
            std::memcmp(line + i + 15, "u: goto ", 8) == 0 &&
            parse_hex8(line + i + 7, entry) && known.insert(entry).second) {
            out_resume.emplace_back(entry, host);
            const std::string at = "0x" + hex8_upper(entry) + "u";
            more += "\nvoid " + ns + "_func_" + hex8_upper(entry) + "(CPUState* cpu)\n{\n    cpu->pc = " + at + ";\n    " +
                    heads[kind].substr(5) + hex8_upper(host) + (kind ? "(cpu, " + at + ");\n}\n" : "(cpu);\n}\n");
        }
    }
    src += more;
}

bool parse_ranges_manifest(const fs::path& ranges_path,
                           std::map<uint32_t, std::vector<std::pair<uint32_t, uint32_t>>>& out,
                           std::string* err) {
    out.clear();
    std::string text;
    if (!read_text_file(ranges_path, text, 128 * 1024 * 1024, err)) return false;

    bool has_entry = false;
    uint32_t cur_entry = 0;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        size_t end = (nl == std::string::npos) ? text.size() : nl;
        std::string line = text.substr(pos, end - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        pos = (nl == std::string::npos) ? text.size() : (nl + 1);

        std::string trimmed = trim_ascii(line);
        if (trimmed.empty() || trimmed[0] == '#') continue;

        std::istringstream iss(trimmed);
        std::string tag;
        iss >> tag;
        if (tag == "F") {
            std::string addr_s;
            if (iss >> addr_s) {
                cur_entry = (uint32_t)std::strtoul(addr_s.c_str(), nullptr, 16);
                has_entry = true;
                out[cur_entry]; // ensure key exists
            }
        } else if (tag == "R" && has_entry) {
            std::string lo_s, len_s;
            if (iss >> lo_s >> len_s) {
                uint32_t lo = (uint32_t)std::strtoul(lo_s.c_str(), nullptr, 16);
                uint32_t len = (uint32_t)std::strtoul(len_s.c_str(), nullptr, 16);
                out[cur_entry].emplace_back(lo, len);
            }
        }
    }
    return true;
}

bool compute_ranges_crc32(const std::vector<uint8_t>& payload,
                          uint32_t load_addr,
                          const std::vector<std::pair<uint32_t, uint32_t>>& ranges,
                          uint32_t& out_crc,
                          std::string* err) {
    const uint32_t base_phys = load_addr & 0x1FFFFFFFu;
    uint32_t crc = 0u;
    for (const auto& [lo, length] : ranges) {
        const uint32_t lo_phys = lo & 0x1FFFFFFFu;
        if (lo_phys < base_phys) {
            if (err) {
                *err = "Range " + hex32_0x(lo) + " precedes payload load address " + hex32_0x(load_addr);
            }
            return false;
        }
        const uint64_t off = (uint64_t)(lo_phys - base_phys);
        if (off + (uint64_t)length > (uint64_t)payload.size()) {
            if (err) {
                *err = "Range " + hex32_0x(lo) + "+0x" + hex_min_upper(length) +
                       " outside payload [" + hex32_0x(load_addr) + ", +0x" +
                       hex_min_upper((uint32_t)payload.size()) + ")";
            }
            return false;
        }
        crc = zlib_crc32_update(crc, payload.data() + off, (size_t)length);
    }
    out_crc = crc;
    return true;
}

void transform_overlay_to_static_tu(const std::string& raw_src,
                                    const std::string& ns,
                                    uint32_t load_addr,
                                    uint32_t payload_size,
                                    std::string& out_src,
                                    std::vector<uint32_t>& out_func_addrs) {
    const uint32_t ov_lo = load_addr & 0x1FFFFFFFu;
    const uint32_t ov_hi = ov_lo + payload_size;
    const uint32_t image_seg = load_addr & 0xE0000000u;

    auto in_overlay = [ov_lo, ov_hi](uint32_t addr) -> bool {
        uint32_t p = addr & 0x1FFFFFFFu;
        return p >= ov_lo && p < ov_hi;
    };

    // Pass 1: Normalize CRLF -> LF, drop out-of-range forward declarations,
    // replace out-of-range direct calls with call_by_address, and collect
    // in-overlay function definitions.
    std::string pass1;
    pass1.reserve(raw_src.size() + raw_src.size() / 16);
    std::set<uint32_t> func_set;

    size_t pos = 0;
    while (pos < raw_src.size()) {
        size_t nl = raw_src.find('\n', pos);
        bool has_nl = (nl != std::string::npos);
        size_t line_end = has_nl ? nl : raw_src.size();
        size_t eff_end = line_end;
        if (eff_end > pos && raw_src[eff_end - 1] == '\r') --eff_end;
        const size_t line_len = eff_end - pos;
        const char* line_ptr = raw_src.data() + pos;
        pos = has_nl ? (nl + 1) : raw_src.size();

        // Check "^void func_([0-9A-Fa-f]{8})\(CPUState\* cpu\);\n"
        if (has_nl && line_len == 34 &&
            std::memcmp(line_ptr, "void func_", 10) == 0 &&
            std::memcmp(line_ptr + 18, "(CPUState* cpu);", 16) == 0) {
            uint32_t addr = 0;
            if (parse_hex8(line_ptr + 10, addr) && !in_overlay(addr)) {
                continue; // Drop out-of-range forward declaration
            }
        }

        // Check "^void func_([0-9A-Fa-f]{8})\(CPUState\* cpu\)$"
        if (line_len == 33 &&
            std::memcmp(line_ptr, "void func_", 10) == 0 &&
            std::memcmp(line_ptr + 18, "(CPUState* cpu)", 15) == 0) {
            uint32_t addr = 0;
            if (parse_hex8(line_ptr + 10, addr) && in_overlay(addr)) {
                func_set.insert(image_seg | (addr & 0x1FFFFFFFu));
            }
        }

        // Replace "\bfunc_([0-9A-Fa-f]{8})\(cpu\)" when !in_overlay(addr)
        size_t i = 0;
        while (i < line_len) {
            if ((i == 0 || !is_word_char(line_ptr[i - 1])) &&
                i + 18 <= line_len &&
                std::memcmp(line_ptr + i, "func_", 5) == 0 &&
                std::memcmp(line_ptr + i + 13, "(cpu)", 5) == 0) {
                uint32_t addr = 0;
                if (parse_hex8(line_ptr + i + 5, addr) && !in_overlay(addr)) {
                    pass1 += "call_by_address(cpu, 0x";
                    pass1 += hex8_upper(addr);
                    pass1 += "u)";
                    i += 18;
                    continue;
                }
            }
            pass1.push_back(line_ptr[i]);
            ++i;
        }
        if (has_nl) pass1.push_back('\n');
    }

    out_func_addrs.assign(func_set.begin(), func_set.end());

    // Pass 2: Namespace psx_lwl/lwr/swl/swr helpers, in-overlay func_XXXXXXXX,
    // and in-overlay psx_alias_body_XXXXXXXX using exact \b...\b word boundaries.
    out_src.clear();
    out_src.reserve(pass1.size() + pass1.size() / 8);

    size_t i = 0;
    const size_t n = pass1.size();
    while (i < n) {
        if (!is_word_char(pass1[i])) {
            out_src.push_back(pass1[i]);
            ++i;
            continue;
        }
        size_t start = i;
        while (i < n && is_word_char(pass1[i])) ++i;
        const size_t len = i - start;
        const char* tok = pass1.data() + start;

        if (len == 7 &&
            (std::memcmp(tok, "psx_lwl", 7) == 0 ||
             std::memcmp(tok, "psx_lwr", 7) == 0 ||
             std::memcmp(tok, "psx_swl", 7) == 0 ||
             std::memcmp(tok, "psx_swr", 7) == 0)) {
            out_src += ns;
            out_src.push_back('_');
            out_src.append(tok, len);
        } else if (len == 13 && std::memcmp(tok, "func_", 5) == 0) {
            uint32_t raw = 0;
            if (parse_hex8(tok + 5, raw)) {
                uint32_t va = image_seg | (raw & 0x1FFFFFFFu);
                if (func_set.count(va)) {
                    out_src += ns;
                    out_src += "_func_";
                    out_src += hex8_upper(va);
                    continue;
                }
            }
            out_src.append(tok, len);
        } else if (len == 23 && std::memcmp(tok, "psx_alias_body_", 15) == 0) {
            uint32_t raw = 0;
            if (parse_hex8(tok + 15, raw)) {
                uint32_t va = image_seg | (raw & 0x1FFFFFFFu);
                if (func_set.count(va)) {
                    out_src += ns;
                    out_src += "_alias_body_";
                    out_src += hex8_upper(va);
                    continue;
                }
            }
            out_src.append(tok, len);
        } else {
            out_src.append(tok, len);
        }
    }
}

std::string emit_static_overlay_dispatch_c(const std::vector<StaticOverlayVariant>& variants) {
    using RangeVec = std::vector<std::pair<uint32_t, uint32_t>>;
    using DedupKey = std::tuple<uint32_t, uint32_t, RangeVec>;

    std::vector<StaticOverlayVariant> unique;
    std::set<DedupKey> seen;
    for (const auto& v : variants) {
        if (v.addr == 0u || v.ranges.empty()) continue;
        RangeVec norm;
        norm.reserve(v.ranges.size());
        for (const auto& [lo, len] : v.ranges) {
            norm.emplace_back(lo & 0x1FFFFFFFu, len);
        }
        DedupKey key{v.addr, v.crc, norm};
        if (!seen.insert(key).second) continue;
        StaticOverlayVariant item = v;
        item.ranges = std::move(norm);
        unique.push_back(std::move(item));
    }

    std::sort(unique.begin(), unique.end(),
              [](const StaticOverlayVariant& a, const StaticOverlayVariant& b) {
                  return std::tie(a.addr, a.crc, a.ranges, a.symbol) <
                         std::tie(b.addr, b.crc, b.ranges, b.symbol);
              });

    std::map<uint32_t, std::vector<size_t>> by_addr;
    for (size_t idx = 0; idx < unique.size(); ++idx) {
        char sym[40];
        std::snprintf(sym, sizeof(sym), "psx_ov_static_ranges_%05zu", idx);
        unique[idx].range_sym = sym;
        by_addr[unique[idx].addr].push_back(idx);
    }

    std::ostringstream os;
    os << "/* Auto-generated offline by ThrillKill.exe (Strategy A static overlay dispatch). */\n"
       << "#include \"cpu_state.h\"\n"
       << "#include <stdint.h>\n\n"
       << "extern int psx_overlay_static_code_matches(const uint32_t *lo_len_pairs,\n"
       << "                                           uint32_t count,\n"
       << "                                           uint32_t expected_crc);\n\n";

    for (const auto& v : unique) {
        os << "extern void " << v.symbol << "(CPUState *cpu);\n";
    }
    os << "\n"
       << "static uint64_t psx_ov_static_checks = 0;\n"
       << "static uint64_t psx_ov_static_hits = 0;\n"
       << "static uint64_t psx_ov_static_variant_misses = 0;\n"
       << "static uint64_t psx_ov_static_address_misses = 0;\n\n";

    for (const auto& v : unique) {
        os << "static const uint32_t " << v.range_sym << "[] = { ";
        for (size_t i = 0; i < v.ranges.size(); ++i) {
            if (i > 0) os << ", ";
            os << "0x" << hex8_upper(v.ranges[i].first) << "u, 0x"
               << hex_min_upper(v.ranges[i].second) << "u";
        }
        os << " };\n";
    }

    const size_t n_entries = by_addr.size();
    unsigned bits = 4;
    while ((1u << bits) < std::max<size_t>(n_entries, 1u) * 2u) {
        ++bits;
    }
    const uint32_t table_size = 1u << bits;
    const uint32_t mask = table_size - 1u;

    std::vector<uint32_t> table_addr(table_size, 0u);
    std::vector<uint32_t> table_idx(table_size, 0u);
    std::vector<size_t> flat_variant_indices;
    std::vector<std::tuple<uint32_t, uint32_t, uint32_t>> entry_rows;

    uint32_t ei = 0;
    for (const auto& [addr, idxs] : by_addr) {
        uint32_t h = (addr >> 2) * 0x9E3779B1u;
        h ^= h >> 15;
        uint32_t slot = h & mask;
        while (table_addr[slot] != 0u) {
            slot = (slot + 1u) & mask;
        }
        table_addr[slot] = addr;
        table_idx[slot] = ei;
        entry_rows.emplace_back(addr, (uint32_t)flat_variant_indices.size(), (uint32_t)idxs.size());
        flat_variant_indices.insert(flat_variant_indices.end(), idxs.begin(), idxs.end());
        ++ei;
    }

    os << "\n"
       << "typedef void (*PsxOvFn)(CPUState *cpu);\n"
       << "typedef struct { const uint32_t *ranges; uint32_t count; uint32_t crc; PsxOvFn fn; } PsxOvVariant;\n"
       << "typedef struct { uint32_t addr; uint32_t first; uint32_t n; } PsxOvEntry;\n\n";

    if (!flat_variant_indices.empty()) {
        os << "static const PsxOvVariant psx_ov_variants[" << flat_variant_indices.size() << "] = {\n";
        for (size_t vi : flat_variant_indices) {
            const auto& v = unique[vi];
            os << "    { " << v.range_sym << ", " << v.ranges.size() << "u, 0x"
               << hex8_upper(v.crc) << "u, " << v.symbol << " },\n";
        }
        os << "};\n";

        os << "static const PsxOvEntry psx_ov_entries[" << n_entries << "] = {\n";
        for (const auto& [addr, first, cnt] : entry_rows) {
            os << "    { 0x" << hex8_upper(addr) << "u, " << first << "u, " << cnt << "u },\n";
        }
        os << "};\n";

        auto emit_u32_table = [&](const char* name, const std::vector<uint32_t>& vals) {
            os << "static const uint32_t " << name << "[" << vals.size() << "] = {\n";
            for (size_t i = 0; i < vals.size(); i += 8) {
                os << "    ";
                for (size_t j = 0; j < 8 && (i + j) < vals.size(); ++j) {
                    if (j > 0) os << ", ";
                    os << "0x" << hex8_upper(vals[i + j]) << "u";
                }
                os << ",\n";
            }
            os << "};\n";
        };
        emit_u32_table("psx_ov_hash_addr", table_addr);
        emit_u32_table("psx_ov_hash_idx", table_idx);

        os << "static uint16_t psx_ov_last_hit[" << n_entries << "];\n"
           << "static uint64_t psx_ov_entry_hits[" << n_entries << "];\n";
    }

    os << "#define PSX_OV_HASH_MASK 0x" << hex_min_upper(mask) << "u\n"
       << "static inline uint32_t psx_ov_hash_slot(uint32_t key) {\n"
       << "    uint32_t h = (key >> 2) * 0x9E3779B1u;\n"
       << "    h ^= h >> 15;\n"
       << "    return h & PSX_OV_HASH_MASK;\n"
       << "}\n"
       << "void psx_overlay_static_get_stats(uint64_t *checks, uint64_t *hits,\n"
       << "                                  uint64_t *variant_misses, uint64_t *address_misses) {\n"
       << "    if (checks) *checks = psx_ov_static_checks;\n"
       << "    if (hits) *hits = psx_ov_static_hits;\n"
       << "    if (variant_misses) *variant_misses = psx_ov_static_variant_misses;\n"
       << "    if (address_misses) *address_misses = psx_ov_static_address_misses;\n"
       << "}\n"
       << "static uint32_t psx_ov_found_entry = 0;\n"
       << "static const PsxOvVariant *psx_overlay_static_find_variant(uint32_t addr) {\n"
       << "    if ((addr & 0xE0000000u) != 0x80000000u) { psx_ov_static_address_misses++; return 0; }\n";

    if (flat_variant_indices.empty()) {
        os << "    (void)psx_ov_found_entry; psx_ov_static_address_misses++; return 0;\n"
           << "}\n"
           << "int psx_overlay_static_can_dispatch(uint32_t addr) { return psx_overlay_static_find_variant(addr) != 0; }\n"
           << "int psx_overlay_dispatch(CPUState *cpu, uint32_t addr) { (void)cpu; return psx_overlay_static_find_variant(addr) != 0 ? 0 : 0; }\n"
           << "uint32_t psx_overlay_static_entry_count(void) { return 0u; }\n"
           << "int psx_overlay_static_entry_stats(uint32_t i, uint32_t *a, uint32_t *v, uint64_t *h) { (void)i;(void)a;(void)v;(void)h; return 0; }\n";
        return os.str();
    }

    os << "    uint32_t slot = psx_ov_hash_slot(addr);\n"
       << "    for (;;) {\n"
       << "        uint32_t slot_addr = psx_ov_hash_addr[slot];\n"
       << "        if (slot_addr == 0u) { psx_ov_static_address_misses++; return 0; }\n"
       << "        if (slot_addr == addr) break;\n"
       << "        slot = (slot + 1u) & PSX_OV_HASH_MASK;\n"
       << "    }\n"
       << "    const uint32_t ei = psx_ov_hash_idx[slot];\n"
       << "    const PsxOvEntry *e = &psx_ov_entries[ei];\n"
       << "    const PsxOvVariant *base = &psx_ov_variants[e->first];\n"
       << "    const uint32_t n = e->n;\n"
       << "    uint32_t memo = psx_ov_last_hit[ei];\n"
       << "    if (memo >= n) memo = 0u;\n"
       << "    if (n > 1u) {\n"
       << "        const PsxOvVariant *v = base + memo;\n"
       << "        psx_ov_static_checks++;\n"
       << "        if (psx_overlay_static_code_matches(v->ranges, v->count, v->crc)) {\n"
       << "            psx_ov_found_entry = ei; return v;\n"
       << "        }\n"
       << "        psx_ov_static_variant_misses++;\n"
       << "    }\n"
       << "    for (uint32_t i = 0; i < n; ++i) {\n"
       << "        const PsxOvVariant *v = base + i;\n"
       << "        if (n > 1u && i == memo) continue;\n"
       << "        psx_ov_static_checks++;\n"
       << "        if (psx_overlay_static_code_matches(v->ranges, v->count, v->crc)) {\n"
       << "            psx_ov_last_hit[ei] = (uint16_t)i; psx_ov_found_entry = ei; return v;\n"
       << "        }\n"
       << "        psx_ov_static_variant_misses++;\n"
       << "    }\n"
       << "    return 0;\n"
       << "}\n"
       << "int psx_overlay_static_can_dispatch(uint32_t addr) { return psx_overlay_static_find_variant(addr) != 0; }\n"
       << "int psx_overlay_dispatch(CPUState *cpu, uint32_t addr) {\n"
       << "    const PsxOvVariant *v = psx_overlay_static_find_variant(addr);\n"
       << "    if (!v) return 0;\n"
       << "    psx_ov_static_hits++;\n"
       << "    psx_ov_entry_hits[psx_ov_found_entry]++;\n"
       << "    v->fn(cpu);\n"
       << "    return 1;\n"
       << "}\n"
       << "uint32_t psx_overlay_static_entry_count(void) { return " << n_entries << "u; }\n"
       << "int psx_overlay_static_entry_stats(uint32_t index, uint32_t *addr, uint32_t *variants, uint64_t *hits) {\n"
       << "    if (index >= " << n_entries << "u) return 0;\n"
       << "    if (addr) *addr = psx_ov_entries[index].addr;\n"
       << "    if (variants) *variants = psx_ov_entries[index].n;\n"
       << "    if (hits) *hits = psx_ov_entry_hits[index];\n"
       << "    return 1;\n"
       << "}\n";
    return os.str();
}

// ===========================================================================
// Runtime Asset Staging (bios, controller DB, assets/, mods/bundled/)
// ===========================================================================

// The movies, menu pictures and textures of a full package lie in data\\assets beside ThrillKill.exe. The player's data
// folder is another one under a launcher, with --data-dir or without portable.txt; what is in that folder comes first.
fs::path local_assets_dir(const HostPaths& paths, const wchar_t* name) {
    std::error_code ec;
    const fs::path own = paths.data_root / L"assets" / name;
    const fs::path packed = paths.install_dir / L"data" / L"assets" / name;
    return !fs::is_directory(own, ec) && fs::is_directory(packed, ec) ? packed : own;
}

bool copy_single_file_checked(const fs::path& src, const fs::path& dst, std::string* err) {
    std::error_code ec;
    fs::create_directories(dst.parent_path(), ec);
    if (ec) {
        if (err) *err = "Cannot create directory for " + path_to_utf8(dst) + ": " + ec.message();
        return false;
    }
    fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
    if (ec) {
        if (err) *err = "Cannot copy " + path_to_utf8(src.filename()) + " to runtime dir: " + ec.message();
        return false;
    }
    return true;
}

bool copy_tree_checked(const fs::path& src_root,
                       const fs::path& dst_root,
                       size_t& copied_count,
                       std::string* err) {
    std::error_code ec;
    if (src_root.empty() || !fs::is_directory(src_root, ec)) return true;
    for (fs::recursive_directory_iterator it(src_root, ec), end; it != end; it.increment(ec)) {
        if (ec) {
            if (err) *err = "Error walking directory " + path_to_utf8(src_root) + ": " + ec.message();
            return false;
        }
        if (it->is_symlink(ec) || !it->is_regular_file(ec)) continue;
        if (!is_path_within(src_root, it->path())) continue;
        fs::path rel = it->path().lexically_relative(src_root);
        fs::path dst = dst_root / rel;
        if (!copy_single_file_checked(it->path(), dst, err)) return false;
        ++copied_count;
    }
    if (ec) {       // a failed step ends the walk as well
        if (err) *err = "Error walking directory " + path_to_utf8(src_root) + ": " + ec.message();
        return false;
    }
    return true;
}

bool stage_runtime_files(const KitProbeResult& kit,
                         const HostPaths& paths,
                         const fs::path& previous_build_dir,
                         const fs::path& out_dir,
                         HostLogger* logger,
                         std::string* err) {
    size_t staged_count = 0;

    if (!kit.openbios_bin.empty()) {
        if (!copy_single_file_checked(kit.openbios_bin, out_dir / L"bios" / L"openbios.bin", err)) {
            return false;
        }
        ++staged_count;
    }
    if (!kit.openbios_license.empty()) {
        if (!copy_single_file_checked(kit.openbios_license, out_dir / L"bios" / L"OpenBIOS.LICENSE", err)) {
            return false;
        }
        ++staged_count;
    }
    if (!kit.controller_db.empty()) {
        if (!copy_single_file_checked(
                kit.controller_db, out_dir / L"SDL_GameControllerDB" / L"gamecontrollerdb.txt", err)) {
            return false;
        }
        ++staged_count;
        // Also place at runtime root where psxrecomp checks first on startup.
        if (!copy_single_file_checked(kit.controller_db, out_dir / L"gamecontrollerdb.txt", err)) {
            return false;
        }
        ++staged_count;
    }
    if (!kit.assets_dir.empty()) {
        if (!copy_tree_checked(kit.assets_dir, out_dir / L"assets", staged_count, err)) {
            return false;
        }
        // Mirror kit_manifest.json runtime_staging_files window icon target.
        std::error_code ec;
        const fs::path branding_png = out_dir / L"assets" / L"branding" / L"ThrillKill.png";
        const fs::path runtime_icon_png = out_dir / L"assets" / L"psxrecomp.png";
        if (fs::is_regular_file(branding_png, ec) && !fs::is_regular_file(runtime_icon_png, ec)) {
            if (!copy_single_file_checked(branding_png, runtime_icon_png, err)) return false;
            ++staged_count;
        }
    }
    if (!kit.assets_shaders_dir.empty() &&
        (kit.assets_dir.empty() || !is_path_within(kit.assets_dir, kit.assets_shaders_dir))) {
        if (!copy_tree_checked(kit.assets_shaders_dir, out_dir / L"assets" / L"shaders", staged_count, err)) {
            return false;
        }
    }
    if (!kit.mods_bundled_dir.empty()) {
        if (!copy_tree_checked(kit.mods_bundled_dir, out_dir / L"mods" / L"bundled", staged_count, err)) {
            return false;
        }
    }
    if (!kit.prompt_regions_json.empty()) {
        if (!copy_single_file_checked(
                kit.prompt_regions_json, out_dir / path_from_utf8(kPromptRegionsRelPath), err)) {
            return false;
        }
        ++staged_count;
    }
    if (!kit.remaster_pack_dir.empty()) {
        if (!copy_tree_checked(
                kit.remaster_pack_dir, out_dir / path_from_utf8(kRemasterPackRelDir), staged_count, err)) {
            return false;
        }
    }
    // Honor any remaining kit_manifest.json compile_recipe.runtime_staging_files entries
    // (strictly confined to kit_root -> out_dir, skipping symlinks and already-staged targets).
    if (!kit.kit_manifest_json.empty() && !kit.kit_root.empty()) {
        std::string mtext;
        if (read_text_file(kit.kit_manifest_json, mtext, 16 * 1024 * 1024, nullptr)) {
            JsonVal mroot;
            if (parse_json_text(mtext, mroot, nullptr)) {
                const JsonVal* cr = mroot.find("compile_recipe");
                const JsonVal* rsf = cr ? cr->find("runtime_staging_files") : nullptr;
                if (rsf && rsf->type == JsonVal::Type::Array) {
                    std::error_code ec;
                    for (const auto& entry : rsf->arr_val) {
                        if (entry.type != JsonVal::Type::Object) continue;
                        const JsonVal* src_v = entry.find("src");
                        const JsonVal* dst_v = entry.find("dst");
                        if (!src_v || !dst_v ||
                            src_v->type != JsonVal::Type::String ||
                            dst_v->type != JsonVal::Type::String ||
                            src_v->str_val.empty() || dst_v->str_val.empty()) {
                            continue;
                        }
                        const fs::path src_p = (kit.kit_root / path_from_utf8(src_v->str_val)).lexically_normal();
                        const fs::path dst_p = (out_dir / path_from_utf8(dst_v->str_val)).lexically_normal();
                        if (!is_path_within(kit.kit_root, src_p) || !is_path_within(out_dir, dst_p)) {
                            continue;
                        }
                        const fs::file_status st = fs::symlink_status(src_p, ec);
                        if (ec || !fs::is_regular_file(st)) continue;
                        if (fs::is_regular_file(dst_p, ec)) continue;
                        if (!copy_single_file_checked(src_p, dst_p, err)) {
                            return false;
                        }
                        ++staged_count;
                    }
                }
            }
        }
    }

    // Preserve private widescreen menu wing atlases cleanly from data_root/assets/widescreen_menus/
    // (or from previous_build_dir/assets/widescreen_menus/ on --rebuild) into out_dir/assets/widescreen_menus/
    // without ever touching or deleting the source files in data_root/assets/widescreen_menus/.
    {
        std::error_code ws_ec;
        size_t ws_wings_staged = 0;
        const fs::path data_wings_dir = local_assets_dir(paths, L"widescreen_menus");
        const fs::path out_wings_dir = out_dir / L"assets" / L"widescreen_menus";
        if (fs::is_directory(data_wings_dir, ws_ec)) {
            if (!copy_tree_checked(data_wings_dir, out_wings_dir, ws_wings_staged, err)) {
                return false;
            }
        } else if (!previous_build_dir.empty()) {
            const fs::path prev_wings_dir = previous_build_dir / L"assets" / L"widescreen_menus";
            if (is_path_within(paths.builds_root, prev_wings_dir) &&
                fs::is_directory(prev_wings_dir, ws_ec)) {
                if (!copy_tree_checked(prev_wings_dir, out_wings_dir, ws_wings_staged, err)) {
                    return false;
                }
            }
        }
        staged_count += ws_wings_staged;
        if (logger && ws_wings_staged > 0) {
            logger->log("INFO", "stage",
                        "Preserved " + std::to_string(ws_wings_staged) +
                            " widescreen menu wing asset(s) into runtime assets/widescreen_menus/.");
        }
    }

    // Preserve local HD FMV replacements from data_root/assets/fmv/ (or previous build)
    // using hardlinks when on the same volume so hundreds of MB of MP4s stage instantly.
    {
        std::error_code fmv_ec;
        size_t fmv_staged = 0;
        const fs::path data_fmv_dir = local_assets_dir(paths, L"fmv");
        const fs::path out_fmv_dir = out_dir / L"assets" / L"fmv";
        fs::path src_fmv_dir;
        if (fs::is_directory(data_fmv_dir, fmv_ec)) {
            src_fmv_dir = data_fmv_dir;
        } else if (!previous_build_dir.empty()) {
            const fs::path prev_fmv_dir = previous_build_dir / L"assets" / L"fmv";
            if (is_path_within(paths.builds_root, prev_fmv_dir) && fs::is_directory(prev_fmv_dir, fmv_ec)) {
                src_fmv_dir = prev_fmv_dir;
            }
        }
        if (!src_fmv_dir.empty()) {
            fs::create_directories(out_fmv_dir, fmv_ec);
            for (const auto& entry : fs::directory_iterator(src_fmv_dir, fmv_ec)) {
                if (fmv_ec) break;
                if (!entry.is_regular_file(fmv_ec)) continue;
                const fs::path dst_p = out_fmv_dir / entry.path().filename();
                std::error_code ln_ec;
                fs::remove(dst_p, ln_ec);
                ln_ec.clear();
                fs::create_hard_link(entry.path(), dst_p, ln_ec);
                if (ln_ec) {
                    if (!copy_single_file_checked(entry.path(), dst_p, err)) return false;
                }
                ++fmv_staged;
            }
            staged_count += fmv_staged;
            if (logger && fmv_staged > 0) {
                logger->log("INFO", "stage",
                            "Preserved " + std::to_string(fmv_staged) +
                                " HD FMV asset(s) into runtime assets/fmv/.");
            }
        }
    }

    if (logger) {
        logger->log("INFO", "stage",
                    "Staged " + std::to_string(staged_count) +
                        " clean-kit runtime asset(s) (bios, controller DB, assets/shaders, bundled mods, prompt/remaster packs).");
    }
    return true;
}

// Brings what the player keeps below mods/ into the new build: installed packs and mods, and which of them are on.
// Linked, not copied: a texture pack has hundreds of megabytes. The old build stays complete until the new one is in place.
bool carry_over_player_mods(const fs::path& previous_build_dir, const fs::path& out_dir,
                            HostLogger* logger, std::string* err) {
    std::error_code ec;
    const fs::path from = previous_build_dir / L"mods";
    const fs::path to = out_dir / L"mods";
    if (!fs::is_directory(from, ec)) return true;
    size_t files = 0;
    for (auto it = fs::recursive_directory_iterator(from, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        const fs::path rel = it->path().lexically_relative(from);
        std::error_code st_ec;
        const fs::file_status st = it->symlink_status(st_ec);
        if (fs::is_directory(st)) {
            if (it.depth() == 0 && (rel == L"bundled" || rel == L".staging")) it.disable_recursion_pending();
            continue;
        }
        if (!fs::is_regular_file(st) || it.depth() == 0) continue;
        const fs::path dst = to / rel;
        fs::create_directories(dst.parent_path(), st_ec);
        if (!CreateHardLinkW(dst.c_str(), it->path().c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS &&
            !copy_single_file_checked(it->path(), dst, err)) {
            return false;
        }
        ++files;
    }
    if (ec) {
        if (err) *err = "Cannot read the installed texture packs and mods: " + ec.message();
        return false;
    }
    const fs::path state = from / L"state.toml";
    if (fs::is_regular_file(state, ec)) {
        fs::remove(to / L"state.toml", ec);
        if (!copy_single_file_checked(state, to / L"state.toml", err)) return false;
    }
    if (logger && files > 0) {
        logger->log("INFO", "stage", "Kept " + std::to_string(files) + " file(s) of installed texture packs and mods.");
    }
    return true;
}

// A package can bring the remaster's texture pack in assets/texture-packs/, beside the movies and the menu pictures.
// A first install has no older build to take it from. A pack that came over from the older build stays as it is.
bool install_data_texture_packs(const HostPaths& paths, const fs::path& out_dir, HostLogger* logger, std::string* err) {
    std::error_code ec;
    const fs::path from = local_assets_dir(paths, L"texture-packs") / L"SLUS-00752";
    const fs::path to = out_dir / L"mods" / L"texture-packs" / L"SLUS-00752";
    if (!fs::is_regular_file(from / L"catalog.json", ec) || fs::is_regular_file(to / L"catalog.json", ec)) return true;
    size_t files = 0;
    ec.clear();
    for (auto it = fs::recursive_directory_iterator(from, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        std::error_code st_ec;
        if (!fs::is_regular_file(it->symlink_status(st_ec))) continue;
        const fs::path dst = to / it->path().lexically_relative(from);
        fs::create_directories(dst.parent_path(), st_ec);
        if (!CreateHardLinkW(dst.c_str(), it->path().c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS &&
            !copy_single_file_checked(it->path(), dst, err)) {
            return false;
        }
        ++files;
    }
    if (ec) {
        if (err) *err = "Cannot read the texture pack of this package: " + ec.message();
        return false;
    }
    if (logger) logger->log("INFO", "stage", "Installed the texture pack of this package: " + std::to_string(files) + " file(s).");
    return true;
}

bool write_binary_file(const fs::path& dst, const void* data, size_t size, std::string* err);

// The remaster's texture pack is installed, but the list of what is on does not know it, is missing or was damaged
// (a power cut): switches it on. A pack the player switched off is in the list as "enabled = false" and stays off.
void switch_on_unlisted_hd_pack(const fs::path& build_dir, HostLogger* logger) {
    const fs::path mods = build_dir / L"mods";
    std::error_code ec;
    if (!fs::is_regular_file(mods / L"texture-packs" / L"SLUS-00752" / L"catalog.json", ec)) return;
    const fs::path state = mods / L"state.toml";
    std::string text;
    if (fs::is_regular_file(state, ec) && !read_text_file(state, text, 4 * 1024 * 1024, nullptr)) return;
    const size_t feature = text.find("id = \"hd-textures\"");
    if (text.find("format_version") == std::string::npos) {
        text = "format_version = 2\n\n[[feature]]\npackage_id = \"psx.enhancement.hd-textures\"\nid = \"hd-textures\"\nenabled = true\n";
    } else if (feature != std::string::npos) {
        const size_t next_sec = text.find("\n[", feature);
        const size_t sec_end = (next_sec == std::string::npos) ? text.size() : next_sec;
        const size_t en_pos = text.find("enabled =", feature);
        if (en_pos != std::string::npos && en_pos < sec_end) {
            return;
        }
        std::string insert = (!text.empty() && sec_end > 0 && text[sec_end - 1] != '\n')
                                 ? "\nenabled = true\n"
                                 : "enabled = true\n";
        text.insert(sec_end, insert);
    } else {
        if (!text.empty() && text.back() != '\n') text.push_back('\n');
        text += "\n[[feature]]\npackage_id = \"psx.enhancement.hd-textures\"\nid = \"hd-textures\"\nenabled = true\n";
    }
    std::string err;
    const fs::path fresh = mods / L"state.toml.new";
    bool ok = write_binary_file(fresh, text.data(), text.size(), &err);
    if (ok && !MoveFileExW(fresh.c_str(), state.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        err = "Could not replace mods/state.toml (Win32 error " + std::to_string(GetLastError()) + ")";
        ok = false;
    }
    if (!ok) {
        std::error_code rm_ec;
        fs::remove(fresh, rm_ec);
    }
    if (logger) logger->log(ok ? "INFO" : "WARN", "launch", ok ? "HD texture pack switched on." : err);
}

// Virus scanners and Explorer hold a fresh folder for a moment.
bool move_dir_patiently(const fs::path& from, const fs::path& to, DWORD patience_ms) {
    const ULONGLONG start = GetTickCount64();
    while (!MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_WRITE_THROUGH)) {
        if (GetTickCount64() - start >= patience_ms) return false;
        Sleep(250);
    }
    return true;
}

// A small package brings the largest files of its kit as NAME.lzma. kit/packed.txt lists them, one "SHA-256 size path" a line.
// They are unpacked where they belong and the packed ones go, the list last: what was cut off starts again. Unpacking a newer
// package over this one brings the list back, and then its files take the place of the old ones.
bool unpack_kit(const fs::path& root, HostLogger* logger, std::string* err) {
    const fs::path list = root / L"packed.txt";
    std::error_code ec;
    if (!fs::is_regular_file(list, ec)) return true;
    struct Item { std::string sha; uint64_t size = 0; fs::path to; std::string why; };
    std::vector<Item> items;
    std::string text;
    if (!read_text_file(list, text, 1024 * 1024, err)) return false;
    std::istringstream lines(text);
    for (std::string line; std::getline(lines, line);) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.empty()) continue;
        std::istringstream words(line);
        Item it;
        std::string rel;
        words >> it.sha >> it.size >> std::ws;
        std::getline(words, rel);
        it.to = (root / path_from_utf8(rel)).lexically_normal();
        if (it.sha.size() != 64 || it.size == 0 || it.size > (512ull << 20) || rel.empty() || !is_path_within(root, it.to)) {
            if (err) *err = "The list of packed files (kit\\packed.txt) is damaged. Unpack the package again.";
            return false;
        }
        items.push_back(std::move(it));
    }
    const ULONGLONG start = GetTickCount64();
    std::atomic<size_t> next{0};
    const auto one = [](Item& it) {
        std::error_code e;
        fs::path packed = it.to;
        packed += L".lzma";
        if (!fs::is_regular_file(packed, e)) {      // done before the last run was cut off
            if (Sha256::hash_file(it.to) != it.sha) it.why = "is missing or damaged";
            return;
        }
        std::ifstream f(packed, std::ios::binary);
        std::vector<Byte> in((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        f.close();
        constexpr size_t kHead = LZMA_PROPS_SIZE + 8;
        if (in.size() <= kHead) { it.why = "is damaged"; return; }
        std::vector<Byte> out((size_t)it.size);
        SizeT got = out.size(), used = in.size() - kHead;
        ELzmaStatus status;
        static const ISzAlloc heap = {[](ISzAllocPtr, size_t n) -> void* { return std::malloc(n); }, [](ISzAllocPtr, void* p) { std::free(p); }};
        if (LzmaDecode(out.data(), &got, in.data() + kHead, &used, in.data(), LZMA_PROPS_SIZE, LZMA_FINISH_ANY, &status, &heap) != SZ_OK ||
            got != out.size() || Sha256::hash_bytes(out.data(), out.size()) != it.sha) {
            it.why = "is damaged";
            return;
        }
        fs::path fresh = it.to;
        fresh += L".new" + std::to_wstring(GetCurrentProcessId());
        std::string e2;
        if (!write_binary_file(fresh, out.data(), out.size(), &e2)) {
            it.why = "could not be written: " + e2;
        } else if (!MoveFileExW(fresh.c_str(), it.to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            it.why = "could not be replaced (Win32 error " + std::to_string(GetLastError()) + ")";
        } else {
            fs::remove(packed, e);
            return;
        }
        fs::remove(fresh, e);
    };
    const auto work = [&] {
        for (size_t i; (i = next.fetch_add(1)) < items.size();) {
            try { one(items[i]); } catch (const std::exception& x) { items[i].why = std::string("could not be unpacked: ") + x.what(); }
        }
    };
    {
        std::vector<std::thread> crew;
        const unsigned n = std::min(4u, std::max(1u, std::thread::hardware_concurrency()));
        for (unsigned i = 1; i < n; ++i) crew.emplace_back(work);
        work();
        for (std::thread& t : crew) t.join();
    }
    for (const Item& it : items) {
        if (it.why.empty()) continue;
        if (err) *err = path_to_utf8(it.to.lexically_relative(root)) + " " + it.why + ". Unpack the package again, into a folder you may write to with 1 GB free";
        return false;
    }
    fs::remove(list, ec);
    if (logger) logger->log("INFO", "kit", "Unpacked " + std::to_string(items.size()) + " file(s) of the kit in " + std::to_string(GetTickCount64() - start) + " ms.");
    return true;
}

// Names and hashes of the kit's files, without the build time that stands beside them.
std::string kit_files_digest(const fs::path& kit_manifest_json) {
    std::string text;
    JsonVal root;
    if (kit_manifest_json.empty() || !read_text_file(kit_manifest_json, text, 16 * 1024 * 1024, nullptr) ||
        !parse_json_text(text, root, nullptr)) {
        return {};
    }
    const JsonVal* files = root.find("files");
    if (!files || files->type != JsonVal::Type::Array || files->arr_val.empty()) return {};
    Sha256 h;
    for (const JsonVal& f : files->arr_val) {
        const JsonVal* path = f.find("path");
        const JsonVal* sha = f.find("sha256");
        if (path && sha) h.update_field(path->as_string(), sha->as_string());
    }
    return h.final_hex();
}

// The game says why it would not start in its run report; it opens no box of its own when the launcher started it.
std::string read_start_refusal(const fs::path& build_dir, fs::file_time_type launched_at) {
    std::error_code ec;
    const fs::path report = build_dir / L"psx_last_run_report.json";
    const fs::file_time_type written = fs::last_write_time(report, ec);
    if (ec || written < launched_at) return {};
    std::string text;
    JsonVal root;
    if (!read_text_file(report, text, 4 * 1024 * 1024, nullptr) || !parse_json_text(text, root, nullptr)) return {};
    const JsonVal* r = root.find("start_refused");
    if (!r || r->type != JsonVal::Type::Object) return {};
    const JsonVal* title = r->find("title");
    const JsonVal* message = r->find("message");
    std::string out = title ? title->as_string() : "";
    const std::string body = message ? message->as_string() : "";
    if (!out.empty() && !body.empty()) out += ": ";
    return out + body;
}

// The next start writes psx_last_run_report.json anew, so a crash's is kept as logs\crash.json. Returns where it
// happened ("nvoglv64.dll+0x1234, ending the game"), or nothing when the game left no crash report.
std::string keep_crash_report(const fs::path& build_dir, const fs::path& logs_dir, fs::file_time_type launched_at) {
    std::error_code ec;
    const fs::path report = build_dir / L"psx_last_run_report.json";
    const fs::file_time_type written = fs::last_write_time(report, ec);
    if (ec || written < launched_at) return {};
    fs::create_directories(logs_dir, ec);
    fs::copy_file(report, logs_dir / L"crash.json", fs::copy_options::overwrite_existing, ec);
    std::string text;
    JsonVal root;
    if (!read_text_file(report, text, 4 * 1024 * 1024, nullptr) || !parse_json_text(text, root, nullptr)) return {};
    const JsonVal* seh = root.find("seh");
    if (!seh || seh->type != JsonVal::Type::Object) return {};
    const JsonVal* module = seh->find("module");
    const JsonVal* offset = seh->find("module_offset");
    const JsonVal* origin = root.find("exit_origin");
    std::string out = module ? module->as_string() : "";
    out = out.substr(out.find_last_of("\\/") + 1);   // npos + 1 is 0
    if (out.empty() || out == "?") out = "an unknown module";
    if (offset) out += "+" + offset->as_string();
    if (origin && !origin->as_string().empty() && origin->as_string() != "unknown") out += ", ending the game";
    return out;
}

bool write_binary_file(const fs::path& dst, const void* data, size_t size, std::string* err) {
    std::error_code ec;
    fs::create_directories(dst.parent_path(), ec);
    HANDLE hf = CreateFileW(dst.c_str(), GENERIC_WRITE, 0, nullptr,
                            CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) {
        if (err) *err = "Cannot create output file: " + path_to_utf8(dst);
        return false;
    }
    const auto* p = static_cast<const uint8_t*>(data);
    size_t off = 0;
    while (off < size) {
        DWORD chunk = (DWORD)std::min<size_t>(size - off, 1024 * 1024);
        DWORD written = 0;
        if (!WriteFile(hf, p + off, chunk, &written, nullptr) || written != chunk) {
            CloseHandle(hf);
            if (err) *err = "Write failed for: " + path_to_utf8(dst);
            return false;
        }
        off += written;
    }
    FlushFileBuffers(hf);
    CloseHandle(hf);
    return true;
}

// Validates that a compiled binary is a real Windows x64 PE executable.
bool validate_pe_x64_binary(const fs::path& exe_path, std::string* err) {
    HANDLE hf = CreateFileW(exe_path.c_str(), GENERIC_READ,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) {
        if (err) *err = "Compiled runtime executable cannot be opened.";
        return false;
    }
    uint8_t header[4096]{};
    DWORD got = 0;
    BOOL ok = ReadFile(hf, header, sizeof(header), &got, nullptr);
    CloseHandle(hf);
    if (!ok || got < 0x100) {
        if (err) *err = "Compiled runtime executable is truncated.";
        return false;
    }
    if (header[0] != 'M' || header[1] != 'Z') {
        if (err) *err = "Compiled runtime executable lacks valid MZ header.";
        return false;
    }
    uint32_t pe_off = 0;
    std::memcpy(&pe_off, header + 0x3C, sizeof(pe_off));
    if (pe_off + 24 > got) {
        if (err) *err = "Compiled runtime PE header offset is out of range.";
        return false;
    }
    if (std::memcmp(header + pe_off, "PE\0\0", 4) != 0) {
        if (err) *err = "Compiled runtime lacks valid PE signature.";
        return false;
    }
    uint16_t machine = 0;
    std::memcpy(&machine, header + pe_off + 4, sizeof(machine));
    if (machine != IMAGE_FILE_MACHINE_AMD64) {
        if (err) *err = "Compiled runtime architecture is not Windows x64 (AMD64).";
        return false;
    }
    return true;
}

// Runs a short probe command silently with CREATE_NO_WINDOW and returns its captured stdout/stderr.
std::string capture_tool_stdout(const fs::path& exe_path, const std::vector<std::string>& args) {
    if (exe_path.empty()) return {};
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE h_read = nullptr;
    HANDLE h_write = nullptr;
    if (!CreatePipe(&h_read, &h_write, &sa, 0)) return {};
    SetHandleInformation(h_read, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = h_write;
    si.hStdError = h_write;
    si.hStdInput = INVALID_HANDLE_VALUE;

    PROCESS_INFORMATION pi{};
    std::wstring cmd = build_command_line(exe_path, args);
    std::vector<wchar_t> cmd_mut(cmd.begin(), cmd.end());
    cmd_mut.push_back(L'\0');

    BOOL created = CreateProcessW(exe_path.c_str(), cmd_mut.data(),
                                  nullptr, nullptr, TRUE,
                                  CREATE_NO_WINDOW,
                                  nullptr, nullptr, &si, &pi);
    CloseHandle(h_write);
    if (!created) {
        CloseHandle(h_read);
        return {};
    }

    std::string out;
    char buf[4096];
    // A busy PC can take many seconds to start a tool. An empty answer changes
    // the cache key and forces a rebuild, so only give up on a real hang.
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    for (;;) {
        DWORD avail = 0;
        if (PeekNamedPipe(h_read, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            DWORD to_read = std::min<DWORD>(avail, (DWORD)sizeof(buf));
            DWORD got = 0;
            if (ReadFile(h_read, buf, to_read, &got, nullptr) && got > 0) {
                if (out.size() < 65536) out.append(buf, got);
            }
        } else {
            DWORD w = WaitForSingleObject(pi.hProcess, 20);
            if (w == WAIT_OBJECT_0) {
                while (PeekNamedPipe(h_read, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
                    DWORD to_read = std::min<DWORD>(avail, (DWORD)sizeof(buf));
                    DWORD got = 0;
                    if (!ReadFile(h_read, buf, to_read, &got, nullptr) || got == 0) break;
                    if (out.size() < 65536) out.append(buf, got);
                }
                break;
            }
            if (std::chrono::steady_clock::now() > deadline) {
                TerminateProcess(pi.hProcess, 1);
                break;
            }
        }
    }
    CloseHandle(h_read);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return out;
}

fs::path first_existing_file(const std::vector<fs::path>& candidates) {
    std::error_code ec;
    for (const auto& c : candidates) {
        if (!c.empty() && fs::is_regular_file(c, ec)) return c.lexically_normal();
    }
    return {};
}

fs::path first_existing_dir(const std::vector<fs::path>& candidates) {
    std::error_code ec;
    for (const auto& c : candidates) {
        if (!c.empty() && fs::is_directory(c, ec)) return c.lexically_normal();
    }
    return {};
}

struct TomlSectionBlock {
    std::string name;
    std::vector<std::string> lines;
};

bool parse_toml_table_header(const std::string& line, std::string& out_name) {
    std::string t = trim_ascii(line);
    if (t.size() < 3 || t[0] != '[') return false;
    size_t close = t.find(']');
    if (close == std::string::npos || close <= 1) return false;
    std::string name = trim_ascii(t.substr(1, close - 1));
    if (name.empty()) return false;
    for (unsigned char c : name) {
        if (!std::isalnum(c) && c != '_' && c != '-' && c != '.') return false;
    }
    std::string tail = trim_ascii(t.substr(close + 1));
    if (!tail.empty() && tail[0] != '#') return false;
    out_name = name;
    return true;
}

std::vector<TomlSectionBlock> parse_toml_sections(const std::string& text) {
    std::vector<TomlSectionBlock> sections;
    std::istringstream iss(text);
    std::string raw;
    while (std::getline(iss, raw)) {
        if (!raw.empty() && raw.back() == '\r') raw.pop_back();
        std::string hdr;
        if (parse_toml_table_header(raw, hdr)) {
            sections.push_back(TomlSectionBlock{hdr, {}});
        } else if (!sections.empty()) {
            sections.back().lines.push_back(raw);
        }
    }
    for (auto& sec : sections) {
        while (!sec.lines.empty() && trim_ascii(sec.lines.back()).empty()) {
            sec.lines.pop_back();
        }
    }
    return sections;
}

bool toml_line_matches_key(const std::string& line, const std::string& key, std::string* out_rhs = nullptr) {
    std::string t = trim_ascii(line);
    if (t.empty() || t[0] == '#') return false;
    if (t.size() <= key.size() || t.compare(0, key.size(), key) != 0) return false;
    size_t p = key.size();
    while (p < t.size() && (t[p] == ' ' || t[p] == '\t')) ++p;
    if (p >= t.size() || t[p] != '=') return false;
    if (out_rhs) *out_rhs = trim_ascii(t.substr(p + 1));
    return true;
}

std::string extract_toml_string_key(const std::vector<std::string>& lines, const std::string& key) {
    for (const auto& ln : lines) {
        std::string rhs;
        if (!toml_line_matches_key(ln, key, &rhs)) continue;
        if (rhs.size() >= 2 && rhs[0] == '"') {
            std::string val;
            for (size_t i = 1; i < rhs.size(); ++i) {
                if (rhs[i] == '\\' && i + 1 < rhs.size()) {
                    val.push_back(rhs[++i]);
                } else if (rhs[i] == '"') {
                    return val;
                } else {
                    val.push_back(rhs[i]);
                }
            }
        }
    }
    return {};
}

bool toml_section_has_key(const std::vector<std::string>& lines, const std::string& key) {
    for (const auto& ln : lines) {
        if (toml_line_matches_key(ln, key)) return true;
    }
    return false;
}

std::vector<std::string> extract_toml_array_assignment(const std::vector<std::string>& lines,
                                                       const std::string& key) {
    std::vector<std::string> out;
    bool capturing = false;
    for (const auto& ln : lines) {
        if (!capturing) {
            std::string rhs;
            if (toml_line_matches_key(ln, key, &rhs)) {
                out.push_back(ln);
                size_t comment = rhs.find('#');
                std::string code = (comment == std::string::npos) ? rhs : rhs.substr(0, comment);
                if (code.find('[') != std::string::npos && code.find(']') == std::string::npos) {
                    capturing = true;
                } else {
                    break;
                }
            }
        } else {
            out.push_back(ln);
            size_t comment = ln.find('#');
            std::string code = (comment == std::string::npos) ? ln : ln.substr(0, comment);
            if (code.find(']') != std::string::npos) {
                break;
            }
        }
    }
    return out;
}

std::string build_runtime_game_toml(const fs::path& disc_cue_path,
                                    const std::string& boot_exe_name,
                                    const fs::path& memcards_dir,
                                    const fs::path& gen_dir,
                                    const fs::path& seeds_file,
                                    const std::string& disc_fp,
                                    const fs::path& game_toml_template) {
    auto esc_str = [](const std::string& s) {
        std::string out;
        for (char c : s) {
            if (c == '"' || c == '\\') out.push_back('\\');
            out.push_back(c);
        }
        return out;
    };
    auto esc = [&](const fs::path& p) {
        return esc_str(path_to_forward_utf8(p));
    };

    std::vector<TomlSectionBlock> tpl_sections;
    if (!game_toml_template.empty()) {
        std::string tpl_text;
        if (read_text_file(game_toml_template, tpl_text, 1024 * 1024, nullptr)) {
            tpl_sections = parse_toml_sections(tpl_text);
        }
    }
    auto find_section = [&](const std::string& name) -> const TomlSectionBlock* {
        for (const auto& sec : tpl_sections) {
            if (sec.name == name) return &sec;
        }
        return nullptr;
    };

    const TomlSectionBlock* tpl_recomp = find_section("recompiler");
    const TomlSectionBlock* tpl_video = find_section("video");
    const TomlSectionBlock* tpl_ws = find_section("widescreen");
    const TomlSectionBlock* tpl_ctrl = find_section("controller");
    const TomlSectionBlock* tpl_audio = find_section("audio");

    std::string video_renderer = "opengl";
    std::string video_aspect = "16:9";
    if (tpl_video) {
        std::string r_val = extract_toml_string_key(tpl_video->lines, "renderer");
        if (!r_val.empty()) video_renderer = r_val;
        // Only adopt template aspect_ratio when template carries [widescreen] defaults
        // so an older pre-widescreen kit template cannot silently downgrade to 4:3.
        if (tpl_ws) {
            std::string a_val = extract_toml_string_key(tpl_video->lines, "aspect_ratio");
            if (!a_val.empty()) video_aspect = a_val;
        }
    }

    const std::string effective_fp = disc_fp.empty() ? std::string(kExpectedDiscFp) : disc_fp;

    std::ostringstream os;
    os << "# Private generated runtime configuration (managed by ThrillKill.exe)\n"
       << "# Target revision: " << kDefaultRevisionId << " (USA Full Uncensored, 14 tracks)\n"
       << "[game]\n"
       << "name = \"Thrill Kill\"\n"
       << "id = \"SLUS-00752\"\n"
       << "players = 4\n"
       << "exe = \"" << esc_str(boot_exe_name) << "\"\n"
       << "disc = \"" << esc(disc_cue_path) << "\"\n"
       << "load_address = \"" << kExpectedBootLoadAddr << "\"\n"
       << "entry_pc = \"" << kExpectedBootEntryPc << "\"\n"
       << "text_size = \"" << kExpectedBootTextSize << "\"\n"
       << "stack_base = \"" << kExpectedBootStackBase << "\"\n\n"
       << "[recompiler]\n"
       << "seeds = \"" << esc(seeds_file) << "\"\n"
       << "out_dir = \"" << esc(gen_dir) << "\"\n"
       << "strict = true\n";
    if (tpl_recomp) {
        auto mod_entries = extract_toml_array_assignment(tpl_recomp->lines, "mod_function_entry_funcs");
        for (const auto& ln : mod_entries) {
            os << ln << "\n";
        }
    }
    os << "\n"
       << "[runtime]\n"
       << "window_title = \"Thrill Kill\"\n"
       << "memcard_dir = \"" << esc(memcards_dir) << "\"\n"
       << "openbios = true\n"
       << "overlay_cache = true\n\n"
       << "[video]\n"
       << "renderer = \"" << esc_str(video_renderer) << "\"\n"
       << "aspect_ratio = \"" << esc_str(video_aspect) << "\"\n";
    if (tpl_video) {
        for (const auto& ln : tpl_video->lines) {
            std::string trimmed = trim_ascii(ln);
            if (trimmed.empty() || trimmed[0] == '#') continue;
            if (toml_line_matches_key(ln, "renderer") ||
                toml_line_matches_key(ln, "aspect_ratio")) {
                continue;
            }
            if (toml_line_matches_key(ln, "pgxp_seam") &&
                extract_toml_string_key({ln}, "pgxp_seam") == "on") {
                os << "pgxp_seam = \"fine\"\n";
                continue;
            }
            os << ln << "\n";
        }
    }
    struct VideoDefault {
        const char* key;
        const char* value;
    };
    static constexpr VideoDefault kVideoDefaults[] = {
        {"internal_resolution", "\"4x\""},
        {"geometry_correction", "true"},
        {"perspective_texturing", "true"},
        {"pgxp_preserve_projection", "true"},
        {"pgxp_cpu_mode", "true"},
        {"pgxp_depth_buffer", "true"},
        {"pgxp_color_correction", "true"},
        {"pgxp_seam", "\"fine\""},
        {"texture_filtering", "\"stable\""},
        {"texture_lod", "\"mipmap\""},
        {"anisotropic_filtering", "16"},
        {"dithering", "\"off\""},
        {"upscaler", "\"fsr1\""},
        {"fsr_sharpness", "62"},
        {"fmv_filter", "\"bicubic\""},
        {"fmv_chroma_smoothing", "true"},
        {"accurate_blending", "true"},
    };
    for (const auto& kv : kVideoDefaults) {
        if (!tpl_video || !toml_section_has_key(tpl_video->lines, kv.key)) {
            os << kv.key << " = " << kv.value << "\n";
        }
    }
    os << "\n";

    if (tpl_ws) {
        os << "[widescreen]\n";
        for (const auto& ln : tpl_ws->lines) {
            os << ln << "\n";
        }
        if (!toml_section_has_key(tpl_ws->lines, "native_wide")) {
            os << "native_wide = true\n";
        }
        if (!toml_section_has_key(tpl_ws->lines, "gte_game_mode")) {
            os << "gte_game_mode = true\n";
        }
        os << "\n";
        for (const auto& sec : tpl_sections) {
            if (sec.name.size() > 11 && sec.name.compare(0, 11, "widescreen.") == 0) {
                os << "[" << sec.name << "]\n";
                for (const auto& ln : sec.lines) {
                    os << ln << "\n";
                }
                os << "\n";
            }
        }
    } else {
        os << "[widescreen]\n"
           << "native_wide = true\n"
           << "gte_game_mode = true\n\n"
           << "[widescreen.cull]\n"
           << "branch_keep_sites = [\n"
           << "  \"0x80076A60\", \"0x80076A8C\", \"0x80076B94\", \"0x80076BBC\",\n"
           << "  \"0x80076D84\", \"0x80076DB0\", \"0x80076EB8\", \"0x80076EE0\",\n"
           << "  \"0x800785AC\", \"0x800785D8\", \"0x800786E0\", \"0x80078708\",\n"
           << "]\n\n";
    }

    if (tpl_ctrl && !tpl_ctrl->lines.empty()) {
        os << "[controller]\n";
        for (const auto& ln : tpl_ctrl->lines) {
            os << ln << "\n";
        }
        os << "\n";
    } else {
        os << "[controller]\n"
           << "default_mode = \"digital\"\n"
           << "lock_mode = true\n"
           << "multitap = true\n"
           << "multitap_port = 1\n"
           << "multitap_analog = false\n"
           << "select_shortcuts = false\n\n";
    }

    os << "[audio]\n";
    if (tpl_audio && !tpl_audio->lines.empty()) {
        for (const auto& ln : tpl_audio->lines) {
            os << ln << "\n";
        }
        os << "\n";
    } else {
        os << "buffer_ms = 100\n\n";
    }

    os << "[netplay]\n"
       << "require_cue = true\n"
       << "required_tracks = " << kExpectedTracks << "\n"
       << "required_disc_fp = \"" << esc_str(effective_fp) << "\"\n";
    return os.str();
}

// Verified executable / overlay payloads to carve from the private normalized disc.
struct DiscExtractItem {
    const char* iso_path;
    const char* rel_out;
    bool required;
};

constexpr DiscExtractItem kExtractItems[] = {
    { "SLUS_007.52",                     "SLUS_007.52",               true  },
    { "GAME.EXE",                        "GAME.EXE",                  true  },
    { "PSXDATA/PRACTICE.BIN",            "overlays/PRACTICE.BIN",     true  },
    { "PSXDATA/KILLS/APE/KAPE.BIN",      "overlays/KAPE.BIN",         true  },
    { "PSXDATA/KILLS/CANIBAL/KCAN.BIN",  "overlays/KCAN.BIN",         true  },
    { "PSXDATA/KILLS/CONTORT/KCNT.BIN",  "overlays/KCNT.BIN",         true  },
    { "PSXDATA/KILLS/DEMON/KDMN.BIN",    "overlays/KDMN.BIN",         true  },
    { "PSXDATA/KILLS/DOCTOR/KDOC.BIN",   "overlays/KDOC.BIN",         true  },
    { "PSXDATA/KILLS/DOMINA/KDOM.BIN",   "overlays/KDOM.BIN",         true  },
    { "PSXDATA/KILLS/FIRE/KFIR.BIN",     "overlays/KFIR.BIN",         true  },
    { "PSXDATA/KILLS/HAFFHAFF/KHAF.BIN", "overlays/KHAF.BIN",         true  },
    { "PSXDATA/KILLS/IMP/KIMP.BIN",      "overlays/KIMP.BIN",         true  },
    { "PSXDATA/KILLS/JESTER/KJES.BIN",   "overlays/KJES.BIN",         true  },
    { "PSXDATA/KILLS/TORTURE/KTOR.BIN",  "overlays/KTOR.BIN",         true  },
};

} // namespace

// ===========================================================================
// Stage labels & job concurrency sizing
// ===========================================================================

const char* build_stage_name(BuildStage stage) {
    switch (stage) {
        case BuildStage::Idle:                  return "Idle";
        case BuildStage::CheckingDisk:          return "Checking disk space";
        case BuildStage::VerifyingTracks:       return "Verify tracks";
        case BuildStage::PreparingDisc:         return "Prepare disc";
        case BuildStage::ExtractingExecutables: return "Extract executables";
        case BuildStage::GeneratingCode:        return "Generate C";
        case BuildStage::CompilingUnits:        return "Compile C units";
        case BuildStage::LinkingRuntime:        return "Link runtime";
        case BuildStage::SmokeCheck:            return "Smoke check";
        case BuildStage::Committing:            return "Commit build";
        case BuildStage::Completed:             return "Completed";
        case BuildStage::Cancelled:             return "Cancelled";
        case BuildStage::Failed:                return "Failed";
    }
    return "Unknown";
}

unsigned BuildWorker::compute_parallel_jobs(int user_cap) {
    unsigned cores = std::thread::hardware_concurrency();
    if (cores == 0) cores = 2;

    // Reserve 1 GiB for OS/UI and budget ~512 MiB peak RAM per clang.exe process.
    unsigned ram_jobs = cores;
    MEMORYSTATUSEX mem{};
    mem.dwLength = sizeof(mem);
    if (GlobalMemoryStatusEx(&mem)) {
        constexpr uint64_t kReserveBytes = 1024ULL * 1024ULL * 1024ULL;
        constexpr uint64_t kPerJobBytes = 512ULL * 1024ULL * 1024ULL;
        if (mem.ullAvailPhys <= kReserveBytes + kPerJobBytes) {
            ram_jobs = 1;
        } else {
            uint64_t usable = mem.ullAvailPhys - kReserveBytes;
            ram_jobs = (unsigned)std::max<uint64_t>(1ULL, usable / kPerJobBytes);
        }
    }

    unsigned jobs = std::min(cores, ram_jobs);
    if (jobs > 16) jobs = 16;
    if (jobs < 1) jobs = 1;
    if (user_cap > 0 && (unsigned)user_cap < jobs) {
        jobs = (unsigned)user_cap;
    }
    return jobs;
}

// ===========================================================================
// Kit discovery & cache key derivation
// ===========================================================================

KitProbeResult BuildWorker::probe_kit(const HostPaths& paths, HostLogger* logger) {
    KitProbeResult k;
    k.kit_root = paths.kit_dir;

    const fs::path& r = k.kit_root;
    const fs::path& inst = paths.install_dir;
    std::string unpack_err;
    if (!unpack_kit(k.kit_root, logger, &unpack_err)) {
        if (logger) logger->log("ERROR", "kit", unpack_err);
        k.can_verify_and_prepare = true;
        k.missing_summary = unpack_err;
        return k;       // nothing of half a kit is started
    }

    k.kit_manifest_json = first_existing_file({
        r / L"kit_manifest.json",
        inst / L"kit" / L"kit_manifest.json"
    });

    k.psxrecomp_game_exe = first_existing_file({
        r / L"tools" / L"psxrecomp-game.exe",
        r / L"tools" / L"psxrecomp-win64" / L"psxrecomp-game.exe",
        inst / L"kit" / L"tools" / L"psxrecomp-game.exe",
        inst / L"tools" / L"psxrecomp-win64" / L"psxrecomp-game.exe"
    });

    k.libchdr_dll = first_existing_file({
        r / L"tools" / L"libchdr.dll",
        r / L"tools" / L"psxrecomp-win64" / L"libchdr.dll",
        inst / L"libchdr.dll",
        inst / L"kit" / L"tools" / L"libchdr.dll",
        inst / L"tools" / L"psxrecomp-win64" / L"libchdr.dll"
    });

    k.clang_exe = first_existing_file({
        r / L"compiler" / L"bin" / L"clang.exe",
        r / L"tools" / L"retcomm-win64" / L"bin" / L"clang.exe",
        inst / L"kit" / L"compiler" / L"bin" / L"clang.exe"
    });

    k.clangxx_exe = first_existing_file({
        r / L"compiler" / L"bin" / L"clang++.exe",
        r / L"tools" / L"retcomm-win64" / L"bin" / L"clang++.exe",
        inst / L"kit" / L"compiler" / L"bin" / L"clang++.exe"
    });

    k.lld_exe = first_existing_file({
        r / L"compiler" / L"bin" / L"ld.lld.exe",
        r / L"tools" / L"retcomm-win64" / L"bin" / L"ld.lld.exe",
        inst / L"kit" / L"compiler" / L"bin" / L"ld.lld.exe"
    });

    k.bios_profile_toml = first_existing_file({
        r / L"bios" / L"SCPH1001.toml",
        r / L"psxrecomp" / L"bios" / L"SCPH1001.toml",
        inst / L"kit" / L"bios" / L"SCPH1001.toml"
    });

    k.openbios_bin = first_existing_file({
        r / L"bios" / L"openbios.bin",
        r / L"psxrecomp" / L"bios" / L"openbios.bin",
        inst / L"kit" / L"bios" / L"openbios.bin"
    });

    k.openbios_license = first_existing_file({
        r / L"bios" / L"OpenBIOS.LICENSE",
        r / L"psxrecomp" / L"bios" / L"OpenBIOS.LICENSE",
        inst / L"kit" / L"bios" / L"OpenBIOS.LICENSE"
    });

    k.controller_db = first_existing_file({
        r / L"SDL_GameControllerDB" / L"gamecontrollerdb.txt",
        r / L"vendor" / L"SDL_GameControllerDB" / L"gamecontrollerdb.txt",
        inst / L"kit" / L"SDL_GameControllerDB" / L"gamecontrollerdb.txt",
        inst / L"vendor" / L"SDL_GameControllerDB" / L"gamecontrollerdb.txt"
    });

    k.assets_dir = first_existing_dir({
        r / L"assets",
        inst / L"kit" / L"assets"
    });

    k.assets_shaders_dir = first_existing_dir({
        r / L"assets" / L"shaders",
        inst / L"kit" / L"assets" / L"shaders"
    });

    k.mods_bundled_dir = first_existing_dir({
        r / L"mods" / L"bundled",
        r / L"psxrecomp" / L"mods" / L"builtin" / L"packages",
        inst / L"kit" / L"mods" / L"bundled"
    });

    k.prompt_regions_json = first_existing_file({
        r / path_from_utf8(kPromptRegionsRelPath),
        inst / L"kit" / path_from_utf8(kPromptRegionsRelPath)
    });

    k.remaster_pack_dir = first_existing_dir({
        r / path_from_utf8(kRemasterPackRelDir),
        inst / L"kit" / path_from_utf8(kRemasterPackRelDir)
    });

    k.disc_allowlist_json = first_existing_file({
        r / path_from_utf8(kDiscAllowlistRelPath),
        inst / L"kit" / path_from_utf8(kDiscAllowlistRelPath)
    });

    k.runtime_include_dir = first_existing_dir({
        r / L"runtime" / L"include",
        r / L"psxrecomp" / L"runtime" / L"include"
    });

    k.runtime_lib_dir = first_existing_dir({
        r / L"runtime" / L"lib",
        inst / L"kit" / L"runtime" / L"lib"
    });

    k.prebuilt_runtime_lib = first_existing_file({
        k.runtime_lib_dir / L"libpsxrecomp_runtime.a",
        r / L"runtime" / L"lib" / L"libpsxrecomp_runtime.a"
    });

    k.prebuilt_title_hooks_lib = first_existing_file({
        k.runtime_lib_dir / L"libtk_title_hooks.a",
        r / L"runtime" / L"lib" / L"libtk_title_hooks.a"
    });

    k.prebuilt_openbios_lib = first_existing_file({
        k.runtime_lib_dir / L"libopenbios.a",
        k.runtime_lib_dir / L"libpsxrecomp_openbios.a",
        r / L"runtime" / L"lib" / L"libopenbios.a"
    });

    k.prebuilt_openbios_full_obj = first_existing_file({
        k.runtime_lib_dir / L"OpenBIOS_full.o",
        r / L"runtime" / L"lib" / L"OpenBIOS_full.o"
    });

    k.prebuilt_openbios_dispatch_obj = first_existing_file({
        k.runtime_lib_dir / L"OpenBIOS_dispatch.o",
        r / L"runtime" / L"lib" / L"OpenBIOS_dispatch.o"
    });

    k.prebuilt_res_obj = first_existing_file({
        k.runtime_lib_dir / L"thrillkill_res.o",
        r / L"runtime" / L"lib" / L"thrillkill_res.o"
    });

    k.prebuilt_sdl3_lib = first_existing_file({
        k.runtime_lib_dir / L"libSDL3.a",
        r / L"tools" / L"retcomm-win64" / L"deps" / L"lib" / L"libSDL3.a"
    });

    k.prebuilt_zlib_lib = first_existing_file({
        k.runtime_lib_dir / L"libz.a",
        r / L"tools" / L"retcomm-win64" / L"deps" / L"lib" / L"libz.a"
    });

    k.runtime_link_rsp_template = first_existing_file({
        k.runtime_lib_dir / L"link_args.txt",
        r / L"runtime" / L"link_args.txt"
    });

    k.seeds_dir = first_existing_dir({
        r / L"seeds",
        r / L"title" / L"seeds",
        inst / L"kit" / L"seeds"
    });

    k.aot_dir = first_existing_dir({
        r / L"aot",
        r / L"title" / L"aot",
        inst / L"kit" / L"aot"
    });

    k.overlays_json = first_existing_file({
        k.aot_dir / L"overlays.json",
        r / L"aot" / L"overlays.json",
        inst / L"kit" / L"aot" / L"overlays.json"
    });

    k.title_hooks_dir = first_existing_dir({
        r / L"title" / L"hooks",
        r / L"src" / L"title"
    });

    k.game_toml_template = first_existing_file({
        r / L"title" / L"game.toml",
        r / L"game.toml",
        inst / L"kit" / L"title" / L"game.toml"
    });

    // Synchronize runtime contract preprocessor defines with kit_manifest.json when present.
    k.contract_defines = default_runtime_contract_defines();
    if (!k.kit_manifest_json.empty()) {
        std::string mtext;
        if (read_text_file(k.kit_manifest_json, mtext, 16 * 1024 * 1024, nullptr)) {
            JsonVal mroot;
            if (parse_json_text(mtext, mroot, nullptr)) {
                const JsonVal* cr = mroot.find("compile_recipe");
                const JsonVal* defs = cr ? cr->find("runtime_contract_defines") : nullptr;
                if (defs && defs->type == JsonVal::Type::Array && !defs->arr_val.empty()) {
                    std::vector<std::string> parsed_defs;
                    for (const auto& dv : defs->arr_val) {
                        if (dv.type == JsonVal::Type::String && !dv.str_val.empty()) {
                            parsed_defs.push_back(dv.str_val);
                        }
                    }
                    if (!parsed_defs.empty()) {
                        k.contract_defines = std::move(parsed_defs);
                    }
                }
            }
        }
    }

    if (!k.clang_exe.empty()) {
        std::string ver = capture_tool_stdout(k.clang_exe, {"--version"});
        size_t nl = ver.find_first_of("\r\n");
        k.compiler_version_line = (nl == std::string::npos) ? ver : ver.substr(0, nl);
        k.compiler_binary_hash = Sha256::hash_file(k.clang_exe);
    }

    if (!k.psxrecomp_game_exe.empty()) {
        k.psxrecomp_game_hash = Sha256::hash_file(k.psxrecomp_game_exe);
    }
    if (!k.seeds_dir.empty()) {
        k.seeds_hash = Sha256::hash_directory_tree(k.seeds_dir);
    }
    if (!k.aot_dir.empty()) {
        k.overlays_hash = Sha256::hash_directory_tree(k.aot_dir);
    }
    {
        Sha256 hh;
        bool any_hook = false;
        if (!k.title_hooks_dir.empty()) {
            std::string dir_h = Sha256::hash_directory_tree(k.title_hooks_dir);
            if (!dir_h.empty()) {
                hh.update_field("hooks_dir", dir_h);
                any_hook = true;
            }
        }
        if (!k.prebuilt_title_hooks_lib.empty()) {
            std::string lib_h = Sha256::hash_file(k.prebuilt_title_hooks_lib);
            if (!lib_h.empty()) {
                hh.update_field("libtk_title_hooks", lib_h);
                any_hook = true;
            }
        }
        if (!k.prebuilt_res_obj.empty()) {
            std::string res_h = Sha256::hash_file(k.prebuilt_res_obj);
            if (!res_h.empty()) {
                hh.update_field("thrillkill_res", res_h);
                any_hook = true;
            }
        }
        if (!k.game_toml_template.empty()) {
            std::string toml_h = Sha256::hash_file(k.game_toml_template);
            if (!toml_h.empty()) {
                hh.update_field("game_toml_template", toml_h);
                any_hook = true;
            }
        }
        // The engine library, headers and art have no field of their own: the kit's list of files covers them all.
        const std::string files_h = kit_files_digest(k.kit_manifest_json);
        if (!files_h.empty()) {
            hh.update_field("kit_files", files_h);
            any_hook = true;
        }
        if (any_hook) k.hooks_hash = hh.final_hex();
    }

    // Engine & UI revision identifiers pinned from kit manifests / headers.
    k.engine_revision = "psxrecomp-76458d9698:" + k.psxrecomp_game_hash.substr(0, 16);
    k.ui_revision = "tk-host-0.2.0";

    k.can_verify_and_prepare = true; // CUE/BIN works even without libchdr; CHD requires libchdr_dll.
    k.can_generate_c = !k.psxrecomp_game_exe.empty();
    k.can_compile_c = !k.clang_exe.empty() && !k.runtime_include_dir.empty();
    k.can_link_runtime = k.can_generate_c && k.can_compile_c &&
                         (!k.prebuilt_runtime_lib.empty() || !k.runtime_link_rsp_template.empty());

    std::vector<std::string> missing;
    if (k.libchdr_dll.empty()) missing.push_back("libchdr.dll (required for .chd images)");
    if (k.psxrecomp_game_exe.empty()) missing.push_back("psxrecomp-game.exe");
    if (k.clang_exe.empty()) missing.push_back("clang.exe");
    if (k.runtime_include_dir.empty()) missing.push_back("runtime/include headers");
    if (k.prebuilt_runtime_lib.empty() && k.runtime_link_rsp_template.empty()) {
        missing.push_back("prebuilt generic runtime archive (kit/runtime/lib/libpsxrecomp_runtime.a)");
    }

    for (size_t i = 0; i < missing.size(); ++i) {
        if (i > 0) k.missing_summary += ", ";
        k.missing_summary += missing[i];
    }

    if (logger) {
        logger->log("INFO", "kit",
                    "Probed kit at " + path_to_utf8(k.kit_root) +
                        " | generate=" + (k.can_generate_c ? "yes" : "no") +
                        " compile=" + (k.can_compile_c ? "yes" : "no") +
                        " link=" + (k.can_link_runtime ? "yes" : "no") +
                        " overlays=" + (!k.overlays_json.empty() ? "static-a" : "boot-only") +
                        " res=" + (!k.prebuilt_res_obj.empty() ? "yes" : "no") +
                        " hooks_lib=" + (!k.prebuilt_title_hooks_lib.empty() ? "yes" : "no") +
                        " shaders=" + (!k.assets_shaders_dir.empty() ? "yes" : "no") +
                        " remaster=" + (!k.remaster_pack_dir.empty() ? "yes" : "no") +
                        (k.missing_summary.empty() ? "" : (" | missing: " + k.missing_summary)));
    }
    return k;
}

CacheKeyInputs BuildWorker::build_cache_key_inputs(const KitProbeResult& kit,
                                                   const std::string& revision_id,
                                                   const std::string& disc_digest,
                                                   const std::string& toc_fingerprint) {
    CacheKeyInputs in;
    in.revision_id = revision_id.empty() ? std::string(kDefaultRevisionId) : revision_id;
    in.disc_digest = disc_digest;
    in.toc_fingerprint = toc_fingerprint;
    in.profile_version = "2";
    in.engine_revision = kit.engine_revision;
    in.ui_revision = kit.ui_revision;
    in.hook_revision = kit.hooks_hash;
    in.compiler_version = kit.compiler_version_line + "|" + kit.compiler_binary_hash.substr(0, 16);
    {
        Sha256 fh;
        fh.update_field("base", "-O2 -std=c11 -fzero-initialized-in-bss -ffp-contract=off -fno-strict-aliasing");
        for (const auto& d : kit.contract_defines) {
            fh.update_field("D", d);
        }
        in.compiler_flags = "c11-contract:" + fh.final_hex().substr(0, 24);
    }
    in.seed_recipe_hash = kit.seeds_hash;
    in.overlay_recipe_hash = kit.overlays_hash;
    in.bios_backend = "OpenBIOS";
    in.target_abi = kDefaultTargetAbi;
    in.codegen_options = !kit.overlays_json.empty()
                             ? "strict=1;openbios=1;overlay_cache=1;static_overlays=1;resume_entries=1"
                             : "strict=1;openbios=1;overlay_cache=1;static_overlays=0";
    if (!kit.game_toml_template.empty()) {
        in.codegen_options += ";boot_ws_config=1";
    }
    return in;
}

std::string BuildWorker::expected_cache_key(const KitProbeResult& kit,
                                            const std::string& revision_id,
                                            const std::string& disc_digest,
                                            const std::string& toc_fingerprint) {
    // A compiler that cannot run gives no version: the key would differ, and a finished game would be rebuilt in vain.
    if (!kit.can_link_runtime || kit.compiler_version_line.empty()) return {};
    return compute_cache_key(build_cache_key_inputs(kit, revision_id, disc_digest, toc_fingerprint));
}

// ===========================================================================
// Runtime Launcher (ThrillKillRuntime.exe)
// ===========================================================================

// The process that took the place of an ended runtime, or null.
static HANDLE restarted_runtime(HANDLE job, DWORD ended, const fs::path& exe) {
    struct { JOBOBJECT_BASIC_PROCESS_ID_LIST list; ULONG_PTR more[63]; } ids{};
    if (!job || !QueryInformationJobObject(job, JobObjectBasicProcessIdList, &ids, sizeof(ids), nullptr)) return nullptr;
    for (DWORD i = 0; i < ids.list.NumberOfProcessIdsInList; ++i) {
        if (ids.list.ProcessIdList[i] == ended) continue;
        HANDLE p = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE,
                               (DWORD)ids.list.ProcessIdList[i]);
        if (!p) continue;
        std::vector<wchar_t> name(32768);
        DWORD n = (DWORD)name.size();
        std::error_code ec;
        if (QueryFullProcessImageNameW(p, 0, name.data(), &n) &&
            fs::equivalent(fs::path(std::wstring(name.data(), n)), exe, ec)) return p;
        CloseHandle(p);
    }
    return nullptr;
}

RuntimeLaunchResult launch_private_runtime(const RuntimeLaunchRequest& req, HostLogger* logger) {
    RuntimeLaunchResult res;

    const fs::path exe_path = resolve_manifest_path(req.paths, req.manifest.runtime_exe_path);
    const fs::path build_dir = resolve_manifest_path(req.paths, req.manifest.build_dir);
    const fs::path disc_cue_path = resolve_manifest_path(req.paths, req.manifest.disc_cue_path);
    const fs::path game_toml_path = resolve_manifest_path(req.paths, req.manifest.game_toml_path);
    std::error_code ec;
    if (!is_path_within(req.paths.builds_root, exe_path) ||
        !is_path_within(req.paths.builds_root, build_dir) ||
        !fs::is_regular_file(exe_path, ec)) {
        res.error_message = "Private runtime executable is missing or outside managed builds folder.";
        if (logger) logger->log("ERROR", "launch", res.error_message);
        return res;
    }
    if (!is_path_within(req.paths.imports_root, disc_cue_path) ||
        !fs::is_regular_file(disc_cue_path, ec)) {
        res.error_message = "Private imported disc image is missing or outside managed imports folder.";
        if (logger) logger->log("ERROR", "launch", res.error_message);
        return res;
    }
    if (!game_toml_path.empty() &&
        (!is_path_within(req.paths.builds_root, game_toml_path) ||
         !fs::is_regular_file(game_toml_path, ec))) {
        res.error_message = "Compiled runtime game.toml is missing or outside managed builds folder.";
        if (logger) logger->log("ERROR", "launch", res.error_message);
        return res;
    }

    // Ensure host process environment also carries TK_DATA_DIR before spawning child runtime.
    SetEnvironmentVariableW(L"TK_DATA_DIR", req.paths.data_root.wstring().c_str());

    std::vector<std::string> args;
    args.push_back("--no-launcher");
    if (!game_toml_path.empty()) {
        args.push_back("--game");
        args.push_back(path_to_utf8(game_toml_path));
    }
    args.push_back("--disc");
    args.push_back(path_to_utf8(disc_cue_path));
    args.push_back("--memcard-dir");
    args.push_back(path_to_utf8(req.paths.memcards_dir()));
    args.push_back("--window-title");
    args.push_back("Thrill Kill");
    if (req.safe_start) {
        args.push_back("--renderer");
        args.push_back("opengl");
    } else if (!req.renderer_name.empty()) {
        args.push_back("--renderer");
        args.push_back(req.renderer_name);
    }

    // Window mode, monitor and safe start stay out of the environment: "Restart Game" hands it on to the new process,
    // where the values of this launch would undo what the player has changed in PC SETTINGS since. A safe start is in
    // the settings file already.
    std::map<std::string, std::string> env_overrides = {
        {"TK_DATA_DIR", path_to_utf8(req.paths.data_root)},
        {"TK_PROFILE", req.paths.profile_name},
        {"TK_SETTINGS_PATH", path_to_utf8(req.paths.settings_path())},
        {"TK_SAFE_START", "0"}
    };

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE h_err_read = nullptr;
    HANDLE h_err_write = nullptr;
    if (!CreatePipe(&h_err_read, &h_err_write, &sa, 0)) {
        res.error_message = "Failed to create diagnostic pipe for runtime.";
        return res;
    }
    SetHandleInformation(h_err_read, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdError = h_err_write;
    si.hStdOutput = h_err_write;
    si.hStdInput = INVALID_HANDLE_VALUE;

    PROCESS_INFORMATION pi{};
    std::wstring cmd = build_command_line(exe_path, args);
    std::vector<wchar_t> cmd_mut(cmd.begin(), cmd.end());
    cmd_mut.push_back(L'\0');
    std::vector<wchar_t> env_block = build_environment_block(env_overrides);

    if (logger) {
        logger->log("INFO", "launch",
                    "Launching private runtime: " + path_to_utf8(exe_path) +
                        " (safe_start=" + (req.safe_start ? "1" : "0") + ")");
    }

    // Explicit lpApplicationName, CREATE_NO_WINDOW prevents stray console windows,
    // CREATE_UNICODE_ENVIRONMENT passes full UTF-16 paths and forwarded settings.
    switch_on_unlisted_hd_pack(build_dir, logger);
    const fs::file_time_type launched_at = fs::file_time_type::clock::now() - std::chrono::seconds(2);
    BOOL created = CreateProcessW(exe_path.c_str(),
                                  cmd_mut.data(),
                                  nullptr, nullptr, TRUE,
                                  CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT,
                                  env_block.data(),
                                  build_dir.c_str(),
                                  &si, &pi);
    CloseHandle(h_err_write);

    if (!created) {
        DWORD code = GetLastError();
        CloseHandle(h_err_read);
        res.error_message = "Failed to start ThrillKillRuntime.exe (Win32 error " +
                            std::to_string(code) + ").";
        if (logger) logger->log("ERROR", "launch", res.error_message);
        return res;
    }

    res.launched = true;

    // "Restart Game" lets the game start itself anew and end. The job knows that
    // new process: the host stays with it, and with it the lock and the error page.
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job && !AssignProcessToJobObject(job, pi.hProcess)) {
        CloseHandle(job);
        job = nullptr;
    }

    // Drain runtime stderr/stdout while waiting for exit so pipe never blocks.
    std::string captured;
    char buf[4096];
    for (;;) {
        DWORD avail = 0;
        if (PeekNamedPipe(h_err_read, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            DWORD to_read = std::min<DWORD>(avail, (DWORD)sizeof(buf));
            DWORD got = 0;
            if (ReadFile(h_err_read, buf, to_read, &got, nullptr) && got > 0) {
                captured.append(buf, got);
                if (captured.size() > 65536) {
                    captured.erase(0, captured.size() - 65536);
                }
            }
        } else {
            DWORD w = WaitForSingleObject(pi.hProcess, 50);
            if (w == WAIT_OBJECT_0) {
                DWORD code = 1;
                HANDLE next = GetExitCodeProcess(pi.hProcess, &code) && code == 0
                                  ? restarted_runtime(job, GetProcessId(pi.hProcess), exe_path) : nullptr;
                if (next) {
                    CloseHandle(pi.hProcess);
                    pi.hProcess = next;
                    if (logger) logger->log("INFO", "launch", "The game restarted itself.");
                    continue;
                }
                while (PeekNamedPipe(h_err_read, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
                    DWORD to_read = std::min<DWORD>(avail, (DWORD)sizeof(buf));
                    DWORD got = 0;
                    if (!ReadFile(h_err_read, buf, to_read, &got, nullptr) || got == 0) break;
                    captured.append(buf, got);
                    if (captured.size() > 65536) {
                        captured.erase(0, captured.size() - 65536);
                    }
                }
                break;
            }
        }
    }

    DWORD exit_code = 0;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    if (job) CloseHandle(job);
    CloseHandle(h_err_read);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    res.exit_code = (uint32_t)exit_code;
    if (exit_code != 0) {
        res.error_message = read_start_refusal(build_dir, launched_at);
        res.refused = !res.error_message.empty();
        if (!res.refused) {
            const std::string where = keep_crash_report(build_dir, req.paths.logs_root, launched_at);
            res.error_message = "ThrillKillRuntime.exe exited with code " + std::to_string(exit_code) +
                                (where.empty() ? "." : " in " + where + ".");
        }
    }

    if (logger) {
        logger->log(exit_code == 0 ? "INFO" : "ERROR", "launch",
                    "Private runtime exited with code " + std::to_string(exit_code) +
                        (exit_code ? ": " + res.error_message : ""));
        if (!captured.empty() && exit_code != 0) {
            logger->log("ERROR", "runtime", captured);
        }
    }
    return res;
}

// ===========================================================================
// BuildWorker lifecycle & Job Object process isolation
// ===========================================================================

BuildWorker::BuildWorker() = default;

BuildWorker::~BuildWorker() {
    request_cancel();
    join();
}

bool BuildWorker::create_job_object(std::string* err) {
    std::lock_guard<std::mutex> lock(job_mutex_);
    if (job_handle_) {
        CloseHandle(static_cast<HANDLE>(job_handle_));
        job_handle_ = nullptr;
    }

    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (!job) {
        if (err) *err = "CreateJobObjectW failed (Win32 error " + std::to_string(GetLastError()) + ").";
        return false;
    }

    // Strict JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE without breakaway so closing
    // or terminating the job unconditionally terminates the entire worker tree.
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
    info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &info, sizeof(info))) {
        DWORD code = GetLastError();
        CloseHandle(job);
        if (err) *err = "SetInformationJobObject failed (Win32 error " + std::to_string(code) + ").";
        return false;
    }

    job_handle_ = job;
    return true;
}

void BuildWorker::terminate_and_close_job() {
    std::lock_guard<std::mutex> lock(job_mutex_);
    if (job_handle_) {
        TerminateJobObject(static_cast<HANDLE>(job_handle_), 1);
        CloseHandle(static_cast<HANDLE>(job_handle_));
        job_handle_ = nullptr;
    }
}

void BuildWorker::request_cancel() {
    cancel_requested_.store(true, std::memory_order_release);
    terminate_and_close_job();
}

void BuildWorker::join() {
    if (worker_thread_.joinable()) {
        worker_thread_.join();
    }
}

BuildProgress BuildWorker::snapshot() const {
    std::lock_guard<std::mutex> lock(progress_mutex_);
    return progress_;
}

void BuildWorker::update_progress(BuildStage stage,
                                  const std::string& headline,
                                  const std::string& detail,
                                  float fraction) {
    std::lock_guard<std::mutex> lock(progress_mutex_);
    progress_.stage = stage;
    progress_.headline = headline;
    if (!detail.empty()) progress_.detail = detail;
    progress_.stage_fraction = fraction;
}

void BuildWorker::update_tracks(int current_track, int total_tracks, const std::string& detail) {
    std::lock_guard<std::mutex> lock(progress_mutex_);
    progress_.current_track = current_track;
    progress_.total_tracks = total_tracks;
    if (!detail.empty()) progress_.detail = detail;
}

void BuildWorker::update_units(int done, int total, const std::string& detail) {
    std::lock_guard<std::mutex> lock(progress_mutex_);
    progress_.units_done = done;
    progress_.units_total = total;
    if (total > 0) {
        progress_.stage_fraction = std::clamp((float)done / (float)total, 0.0f, 1.0f);
    }
    if (!detail.empty()) progress_.detail = detail;
}

void BuildWorker::fail(BuildStage stage,
                       const std::string& file,
                       const std::string& message,
                       HostLogger* logger) {
    {
        std::lock_guard<std::mutex> lock(progress_mutex_);
        progress_.stage = BuildStage::Failed;
        progress_.running = false;
        progress_.succeeded = false;
        progress_.failed_stage = stage;
        progress_.error_stage = build_stage_name(stage);
        progress_.error_file = file;
        progress_.error_message = message;
        progress_.headline = std::string(build_stage_name(stage)) + " failed";
        progress_.detail = message;
    }
    if (logger) {
        logger->log("ERROR", "worker",
                    "Stage [" + std::string(build_stage_name(stage)) + "] failed" +
                        (file.empty() ? "" : (" on " + file)) + ": " + message);
    }
}

BuildWorker::ProcessResult BuildWorker::run_process(
    const fs::path& exe_path,
    const std::vector<std::string>& args,
    const fs::path& working_dir,
    uint32_t timeout_ms,
    bool low_priority,
    bool isolate_env,
    const std::vector<fs::path>& extra_path_dirs) {
    ProcessResult res;
    if (cancel_requested_.load(std::memory_order_acquire)) {
        res.cancelled = true;
        return res;
    }

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE h_read = nullptr;
    HANDLE h_write = nullptr;
    if (!CreatePipe(&h_read, &h_write, &sa, 0)) {
        res.launch_error = "CreatePipe failed.";
        return res;
    }
    SetHandleInformation(h_read, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = h_write;
    si.hStdError = h_write;
    si.hStdInput = INVALID_HANDLE_VALUE;

    PROCESS_INFORMATION pi{};
    std::wstring cmd = build_command_line(exe_path, args);
    std::vector<wchar_t> cmd_mut(cmd.begin(), cmd.end());
    cmd_mut.push_back(L'\0');

    DWORD flags = CREATE_NO_WINDOW | CREATE_SUSPENDED;
    if (low_priority) flags |= BELOW_NORMAL_PRIORITY_CLASS;

    std::vector<wchar_t> env_block;
    void* env_ptr = nullptr;
    if (isolate_env) {
        env_block = build_isolated_environment_block(extra_path_dirs);
        flags |= CREATE_UNICODE_ENVIRONMENT;
        env_ptr = env_block.data();
    }

    const wchar_t* cwd_w = working_dir.empty() ? nullptr : working_dir.c_str();
    BOOL created = CreateProcessW(exe_path.c_str(), cmd_mut.data(),
                                  nullptr, nullptr, TRUE,
                                  flags, env_ptr, cwd_w, &si, &pi);
    CloseHandle(h_write);

    if (!created) {
        DWORD code = GetLastError();
        CloseHandle(h_read);
        res.launch_error = "CreateProcessW failed for '" + path_to_utf8(exe_path.filename()) +
                           "' (Win32 error " + std::to_string(code) + ").";
        return res;
    }

    // Assign to Job Object BEFORE resuming the primary thread so zero child
    // processes can escape cancellation.
    {
        std::lock_guard<std::mutex> lock(job_mutex_);
        if (cancel_requested_.load(std::memory_order_acquire) || !job_handle_) {
            TerminateProcess(pi.hProcess, 1);
            CloseHandle(h_read);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            res.cancelled = true;
            return res;
        }
        if (!AssignProcessToJobObject(static_cast<HANDLE>(job_handle_), pi.hProcess)) {
            DWORD code = GetLastError();
            TerminateProcess(pi.hProcess, 1);
            CloseHandle(h_read);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            res.launch_error = "AssignProcessToJobObject failed (Win32 error " +
                               std::to_string(code) + ").";
            return res;
        }
    }

    ResumeThread(pi.hThread);
    res.started = true;

    const auto start_tp = std::chrono::steady_clock::now();
    char buf[4096];
    for (;;) {
        if (cancel_requested_.load(std::memory_order_acquire)) {
            TerminateProcess(pi.hProcess, 1);
            res.cancelled = true;
            break;
        }
        if (timeout_ms > 0) {
            auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                               std::chrono::steady_clock::now() - start_tp)
                               .count();
            if (elapsed >= (int64_t)timeout_ms) {
                TerminateProcess(pi.hProcess, 1);
                res.launch_error = "Process timed out after " + std::to_string(timeout_ms) + " ms.";
                break;
            }
        }

        DWORD avail = 0;
        if (PeekNamedPipe(h_read, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            DWORD to_read = std::min<DWORD>(avail, (DWORD)sizeof(buf));
            DWORD got = 0;
            if (ReadFile(h_read, buf, to_read, &got, nullptr) && got > 0) {
                res.output.append(buf, got);
                if (res.output.size() > 256 * 1024) {
                    res.output.erase(0, res.output.size() - 256 * 1024);
                }
            }
        } else {
            DWORD w = WaitForSingleObject(pi.hProcess, 25);
            if (w == WAIT_OBJECT_0) {
                while (PeekNamedPipe(h_read, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
                    DWORD to_read = std::min<DWORD>(avail, (DWORD)sizeof(buf));
                    DWORD got = 0;
                    if (!ReadFile(h_read, buf, to_read, &got, nullptr) || got == 0) break;
                    res.output.append(buf, got);
                    if (res.output.size() > 256 * 1024) {
                        res.output.erase(0, res.output.size() - 256 * 1024);
                    }
                }
                break;
            }
        }
    }

    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    res.exit_code = (uint32_t)code;
    CloseHandle(h_read);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return res;
}

bool BuildWorker::start(const HostPaths& paths, const BuildJobRequest& req, HostLogger* logger) {
    if (running_.load(std::memory_order_acquire)) return false;
    join();

    cancel_requested_.store(false, std::memory_order_release);
    running_.store(true, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(progress_mutex_);
        progress_ = BuildProgress{};
        progress_.stage = BuildStage::CheckingDisk;
        progress_.running = true;
        progress_.headline = "Preparing local build...";
    }

    worker_thread_ = std::thread(&BuildWorker::worker_main, this, paths, req, logger);
    return true;
}

bool BuildWorker::run_sync(const HostPaths& paths,
                           const BuildJobRequest& req,
                           HostLogger* logger,
                           BuildProgress* out_final) {
    if (!start(paths, req, logger)) return false;
    join();
    BuildProgress fin = snapshot();
    if (out_final) *out_final = fin;
    return fin.succeeded;
}

// ===========================================================================
// End-to-End Local Build Pipeline
// Verify -> Prepare -> Extract -> Generate C -> Compile -> Link -> Smoke -> Commit
// ===========================================================================

void BuildWorker::worker_main(HostPaths paths, BuildJobRequest req, HostLogger* logger) {
    auto finish_running = [&]() {
        terminate_and_close_job();
        {
            std::lock_guard<std::mutex> lock(progress_mutex_);
            progress_.running = false;
        }
        running_.store(false, std::memory_order_release);
    };

    std::string dir_err;
    if (!paths.ensure_base_directories(&dir_err)) {
        fail(BuildStage::CheckingDisk, "", dir_err, logger);
        finish_running();
        return;
    }

    // Exclusive build lock preventing two competing builds from mutating builds/ or manifests.
    ExclusiveLock build_lock;
    std::string lock_err;
    auto lock_rc = build_lock.try_acquire(paths.build_lock_path(), "build", &lock_err);
    if (lock_rc == ExclusiveLock::Result::AlreadyLocked) {
        fail(BuildStage::CheckingDisk, "",
             "Another Thrill Kill build or verification is already running for this data directory.",
             logger);
        finish_running();
        return;
    } else if (lock_rc == ExclusiveLock::Result::Error) {
        fail(BuildStage::CheckingDisk, "", lock_err, logger);
        finish_running();
        return;
    }

    std::string job_err;
    if (!create_job_object(&job_err)) {
        fail(BuildStage::CheckingDisk, "", job_err, logger);
        finish_running();
        return;
    }

    const KitProbeResult kit = probe_kit(paths, logger);
    const std::string libchdr_utf8 = kit.libchdr_dll.empty() ? std::string() : path_to_utf8(kit.libchdr_dll);
    const char* libchdr_cstr = libchdr_utf8.empty() ? nullptr : libchdr_utf8.c_str();

    // Progress bridge for tk_disc_normalize_and_verify
    struct DiscProgressBridge {
        BuildWorker* self;
        BuildStage stage;
    };
    auto disc_progress_cb = [](void* ud, int track_idx, int track_count,
                               uint64_t bytes_done, uint64_t bytes_total,
                               const char* stage_label) -> bool {
        auto* bridge = static_cast<DiscProgressBridge*>(ud);
        if (bridge->self->cancel_requested_.load(std::memory_order_acquire)) {
            return false;
        }
        float frac = (bytes_total > 0)
                         ? std::clamp((float)((double)bytes_done / (double)bytes_total), 0.0f, 1.0f)
                         : -1.0f;
        std::string head = stage_label && *stage_label
                               ? std::string(stage_label)
                               : std::string(build_stage_name(bridge->stage));
        if (track_count > 0 && track_idx > 0) {
            head += " (Track " + std::to_string(track_idx) + "/" + std::to_string(track_count) + ")";
        }
        bridge->self->update_progress(bridge->stage, head, "", frac);
        bridge->self->update_tracks(track_idx, track_count > 0 ? track_count : kExpectedTracks);
        return true;
    };

    // -----------------------------------------------------------------------
    // Mode: VerifyInstalledOnly
    // -----------------------------------------------------------------------
    if (req.mode == BuildJobRequest::Mode::VerifyInstalledOnly) {
        update_progress(BuildStage::VerifyingTracks, "Verifying installed game & tracks...", "", -1.0f);
        auto manifest = load_active_or_fallback_manifest(paths);
        if (!manifest.has_value()) {
            fail(BuildStage::VerifyingTracks, "", "No installed game manifest found to verify.", logger);
            finish_running();
            return;
        }
        const fs::path installed_cue = resolve_manifest_path(paths, manifest->disc_cue_path);
        const std::string installed_cue_utf8 = path_to_utf8(installed_cue);
        if (!is_path_within(paths.imports_root, installed_cue)) {
            fail(BuildStage::VerifyingTracks, manifest->disc_cue_path,
                 "Stored disc path escapes the managed imports directory.", logger);
            finish_running();
            return;
        }
        TkDiscVerifyResult vr{};
        DiscProgressBridge bridge{this, BuildStage::VerifyingTracks};
        TkDiscStatus ds = tk_disc_normalize_and_verify(installed_cue_utf8.c_str(),
                                                       nullptr,
                                                       libchdr_cstr,
                                                       disc_progress_cb,
                                                       &bridge,
                                                       &vr);
        if (ds == TK_DISC_ERR_CANCELLED || cancel_requested_.load()) {
            {
                std::lock_guard<std::mutex> lock(progress_mutex_);
                progress_.stage = BuildStage::Cancelled;
                progress_.cancelled = true;
                progress_.headline = "Verification cancelled";
            }
            finish_running();
            return;
        }
        if (ds != TK_DISC_OK) {
            std::string detail = vr.error_detail[0] ? std::string(vr.error_detail)
                                                    : std::string(tk_disc_status_string(ds));
            if (vr.failing_track > 0) {
                detail = "Track " + std::to_string(vr.failing_track) + "/" +
                         std::to_string(kExpectedTracks) + " failed: " + detail;
            }
            fail(BuildStage::VerifyingTracks, manifest->disc_cue_path, detail, logger);
            finish_running();
            return;
        }
        const std::string expected_key = expected_cache_key(kit, vr.title_key, vr.disc_sha256, vr.toc_fp);
        ManifestValidation mv = validate_installed_manifest(paths, *manifest, expected_key, true);
        if (!mv.valid) {
            fail(BuildStage::SmokeCheck, manifest->runtime_exe_path, mv.reason, logger);
            finish_running();
            return;
        }
        {
            std::lock_guard<std::mutex> lock(progress_mutex_);
            progress_.stage = BuildStage::Completed;
            progress_.succeeded = true;
            progress_.stage_fraction = 1.0f;
            progress_.headline = "Installed game verified";
            progress_.detail = "All 14 tracks, executables, and runtime SHA-256 match.";
            progress_.result_manifest = *manifest;
        }
        if (logger) logger->log("INFO", "verify", "Full installed verification succeeded.");
        finish_running();
        return;
    }

    // -----------------------------------------------------------------------
    // Mode: VerifyInputOnly (no writes to imports/ or builds/)
    // -----------------------------------------------------------------------
    if (req.mode == BuildJobRequest::Mode::VerifyInputOnly) {
        const std::string input_utf8 = path_to_utf8(req.input_path);
        update_progress(BuildStage::VerifyingTracks, "Inspecting disc image...", path_to_utf8(req.input_path.filename()), -1.0f);
        TkDiscVerifyResult vr{};
        TkDiscStatus pre = tk_disc_inspect_readonly(input_utf8.c_str(), libchdr_cstr, &vr);
        if (pre != TK_DISC_OK) {
            std::string detail = vr.error_detail[0] ? std::string(vr.error_detail)
                                                    : std::string(tk_disc_status_string(pre));
            fail(BuildStage::VerifyingTracks, path_to_utf8(req.input_path.filename()), detail, logger);
            finish_running();
            return;
        }
        DiscProgressBridge bridge{this, BuildStage::VerifyingTracks};
        TkDiscStatus full = tk_disc_normalize_and_verify(input_utf8.c_str(),
                                                         nullptr,
                                                         libchdr_cstr,
                                                         disc_progress_cb,
                                                         &bridge,
                                                         &vr);
        if (full == TK_DISC_ERR_CANCELLED || cancel_requested_.load()) {
            {
                std::lock_guard<std::mutex> lock(progress_mutex_);
                progress_.stage = BuildStage::Cancelled;
                progress_.cancelled = true;
                progress_.headline = "Verification cancelled";
            }
            finish_running();
            return;
        }
        if (full != TK_DISC_OK) {
            std::string detail = vr.error_detail[0] ? std::string(vr.error_detail)
                                                    : std::string(tk_disc_status_string(full));
            if (vr.failing_track > 0) {
                detail = "Track " + std::to_string(vr.failing_track) + "/" +
                         std::to_string(kExpectedTracks) + " failed: " + detail;
            }
            fail(BuildStage::VerifyingTracks, path_to_utf8(req.input_path.filename()), detail, logger);
            finish_running();
            return;
        }
        {
            std::lock_guard<std::mutex> lock(progress_mutex_);
            progress_.stage = BuildStage::Completed;
            progress_.succeeded = true;
            progress_.stage_fraction = 1.0f;
            progress_.headline = "Disc image verified successfully";
            progress_.detail = std::string("Matched ") + vr.title_key + " (all 14 tracks + executables verified).";
        }
        if (logger) {
            logger->log("INFO", "verify",
                        std::string("Input verified OK: ") + vr.title_key + " sha256=" + vr.disc_sha256);
        }
        finish_running();
        return;
    }

    // -----------------------------------------------------------------------
    // Stage 1: Free Disk Space Check (peak scratch + final + margin; what is installed already lies on the disk,
    // and packs, mods and films are linked into the new build)
    // -----------------------------------------------------------------------
    update_progress(BuildStage::CheckingDisk, "Checking available disk space...", "", -1.0f);
    DiskSpaceEstimate space_est{};
    space_est.peak_scratch_bytes = (req.mode == BuildJobRequest::Mode::ImportAndBuild)
                                       ? (kCanonicalSingleBinSize + 384ULL * 1024ULL * 1024ULL)
                                       : (384ULL * 1024ULL * 1024ULL);
    space_est.final_game_bytes = (req.mode == BuildJobRequest::Mode::ImportAndBuild)
                                     ? (kCanonicalSingleBinSize + 48ULL * 1024ULL * 1024ULL)
                                     : (48ULL * 1024ULL * 1024ULL);
    space_est.safety_margin_bytes = 512ULL * 1024ULL * 1024ULL;

    DiskSpaceResult space_res = check_free_disk_space(paths.data_root, space_est);
    {
        std::lock_guard<std::mutex> lock(progress_mutex_);
        progress_.required_disk_bytes = space_res.required_bytes;
        progress_.available_disk_bytes = space_res.available_bytes;
    }
    if (!space_res.ok) {
        fail(BuildStage::CheckingDisk, "", space_res.message, logger);
        finish_running();
        return;
    }
    if (logger) logger->log("INFO", "worker", space_res.message);

    // Create isolated same-volume transaction directory for staging.
    std::string stage_err;
    const fs::path staging_dir = paths.create_staging_dir(&stage_err);
    if (staging_dir.empty()) {
        fail(BuildStage::CheckingDisk, "", stage_err, logger);
        finish_running();
        return;
    }

    // RAII cleanup of staging dir on cancellation or success (kept briefly or logged on failure).
    auto cleanup_staging = [&]() {
        std::error_code rm_ec;
        if (is_path_within(paths.staging_root, staging_dir)) {
            fs::remove_all(staging_dir, rm_ec);
        }
    };

    // -----------------------------------------------------------------------
    // Stage 2 & 3: Verify Tracks + Prepare Canonical Local Disc Copy
    // -----------------------------------------------------------------------
    std::string revision_id = kDefaultRevisionId;
    std::string disc_sha256;
    std::string toc_fp;
    fs::path final_import_dir;
    fs::path final_disc_cue;
    fs::path final_disc_bin;

    if (req.mode == BuildJobRequest::Mode::RebuildFromStored) {
        auto existing = load_active_or_fallback_manifest(paths);
        if (!existing.has_value()) {
            cleanup_staging();
            fail(BuildStage::VerifyingTracks, "",
                 "No previously imported disc image is stored; please choose your CHD or CUE first.",
                 logger);
            finish_running();
            return;
        }
        const fs::path stored_import_dir = resolve_manifest_path(paths, existing->import_dir);
        const fs::path stored_disc_cue = resolve_manifest_path(paths, existing->disc_cue_path);
        const fs::path stored_disc_bin = resolve_manifest_path(paths, existing->disc_bin_path);
        if (!is_path_within(paths.imports_root, stored_import_dir) ||
            !is_path_within(paths.imports_root, stored_disc_cue) ||
            !is_path_within(paths.imports_root, stored_disc_bin)) {
            cleanup_staging();
            fail(BuildStage::VerifyingTracks, existing->disc_cue_path,
                 "Stored disc path escapes the managed imports directory.", logger);
            finish_running();
            return;
        }
        const std::string stored_disc_cue_utf8 = path_to_utf8(stored_disc_cue);
        update_progress(BuildStage::VerifyingTracks, "Verifying stored private disc before rebuild...", "", -1.0f);
        TkDiscVerifyResult vr{};
        DiscProgressBridge bridge{this, BuildStage::VerifyingTracks};
        TkDiscStatus ds = tk_disc_normalize_and_verify(stored_disc_cue_utf8.c_str(),
                                                       nullptr,
                                                       libchdr_cstr,
                                                       disc_progress_cb,
                                                       &bridge,
                                                       &vr);
        if (ds == TK_DISC_ERR_CANCELLED || cancel_requested_.load()) {
            cleanup_staging();
            {
                std::lock_guard<std::mutex> lock(progress_mutex_);
                progress_.stage = BuildStage::Cancelled;
                progress_.cancelled = true;
                progress_.headline = "Rebuild cancelled";
            }
            finish_running();
            return;
        }
        if (ds != TK_DISC_OK) {
            cleanup_staging();
            std::string detail = vr.error_detail[0] ? std::string(vr.error_detail)
                                                    : std::string(tk_disc_status_string(ds));
            fail(BuildStage::VerifyingTracks, existing->disc_cue_path,
                 "Stored disc failed verification: " + detail, logger);
            finish_running();
            return;
        }
        revision_id = vr.title_key[0] ? std::string(vr.title_key) : existing->revision_id;
        disc_sha256 = vr.disc_sha256;
        toc_fp = vr.toc_fp;
        final_import_dir = stored_import_dir;
        final_disc_cue = stored_disc_cue;
        final_disc_bin = stored_disc_bin;
    } else {
        // ImportAndBuild: fast read-only inspect first, then normalize & verify into staging.
        const std::string input_utf8 = path_to_utf8(req.input_path);
        const std::string input_name = path_to_utf8(req.input_path.filename());
        update_progress(BuildStage::VerifyingTracks, "Inspecting disc image...", input_name, -1.0f);

        const auto refuse_input = [this](TkDiscStatus why) {
            std::lock_guard<std::mutex> lock(progress_mutex_);
            progress_.input_refused = why != TK_DISC_ERR_IO && why != TK_DISC_ERR_LIBCHDR_MISSING;
        };
        TkDiscVerifyResult vr{};
        TkDiscStatus pre = tk_disc_inspect_readonly(input_utf8.c_str(), libchdr_cstr, &vr);
        if (pre != TK_DISC_OK) {
            cleanup_staging();
            refuse_input(pre);
            std::string detail = vr.error_detail[0] ? std::string(vr.error_detail)
                                                    : std::string(tk_disc_status_string(pre));
            if (vr.failing_track > 0) {
                detail = "Expected 14 tracks; Track " + std::to_string(vr.failing_track) + "/14 failed: " + detail;
            }
            fail(BuildStage::VerifyingTracks, input_name, detail, logger);
            finish_running();
            return;
        }

        const fs::path staged_disc_dir = staging_dir / L"disc";
        std::error_code ec;
        fs::create_directories(staged_disc_dir, ec);

        update_progress(BuildStage::PreparingDisc, "Verifying & preparing local disc copy...", input_name, 0.0f);
        DiscProgressBridge bridge{this, BuildStage::PreparingDisc};
        TkDiscStatus ds = tk_disc_normalize_and_verify(input_utf8.c_str(),
                                                       path_to_utf8(staged_disc_dir).c_str(),
                                                       libchdr_cstr,
                                                       disc_progress_cb,
                                                       &bridge,
                                                       &vr);
        if (ds == TK_DISC_ERR_CANCELLED || cancel_requested_.load()) {
            cleanup_staging();
            {
                std::lock_guard<std::mutex> lock(progress_mutex_);
                progress_.stage = BuildStage::Cancelled;
                progress_.cancelled = true;
                progress_.headline = "Import cancelled";
                progress_.detail = "Previous installation and saves remain untouched.";
            }
            finish_running();
            return;
        }
        if (ds != TK_DISC_OK) {
            cleanup_staging();
            refuse_input(ds);
            std::string detail = vr.error_detail[0] ? std::string(vr.error_detail)
                                                    : std::string(tk_disc_status_string(ds));
            if (vr.failing_track > 0) {
                detail = "Expected 14 tracks; Track " + std::to_string(vr.failing_track) + "/14 failed: " + detail;
            }
            fail(BuildStage::VerifyingTracks, input_name, detail, logger);
            finish_running();
            return;
        }

        revision_id = vr.title_key[0] ? std::string(vr.title_key) : std::string(kDefaultRevisionId);
        disc_sha256 = vr.disc_sha256;
        toc_fp = vr.toc_fp;

        fs::path staged_bin = staged_disc_dir / L"game.bin";
        fs::path staged_cue = staged_disc_dir / L"game.cue";
        if (!fs::is_regular_file(staged_bin, ec) || !fs::is_regular_file(staged_cue, ec)) {
            cleanup_staging();
            fail(BuildStage::PreparingDisc, "game.bin",
                 "Disc normalization did not produce expected game.bin and game.cue.", logger);
            finish_running();
            return;
        }

        // Publish canonical disc copy atomically on the same volume into imports/<rev>/<digest>/.
        final_import_dir = paths.import_dir(revision_id, disc_sha256);
        final_disc_bin = final_import_dir / L"game.bin";
        final_disc_cue = final_import_dir / L"game.cue";
        fs::create_directories(final_import_dir.parent_path(), ec);

        if (fs::is_regular_file(final_disc_bin, ec) && fs::is_regular_file(final_disc_cue, ec) &&
            fs::file_size(final_disc_bin, ec) == fs::file_size(staged_bin, ec) &&
            Sha256::hash_file(final_disc_cue) == Sha256::hash_file(staged_cue) &&
            Sha256::hash_file(final_disc_bin) == disc_sha256) {
            // Identical verified import already exists; keep existing atomically and drop duplicate.
            fs::remove_all(staged_disc_dir, ec);
        } else {
            fs::remove_all(final_import_dir, ec);
            if (!move_dir_patiently(staged_disc_dir, final_import_dir, 10000)) {
                cleanup_staging();
                fail(BuildStage::PreparingDisc, "imports",
                     "Unable to commit normalized disc to private imports directory.", logger);
                finish_running();
                return;
            }
        }
        if (logger) {
            logger->log("INFO", "prepare",
                        "Verified local disc committed: rev=" + revision_id +
                            " sha256=" + disc_sha256.substr(0, 16) + "...");
        }
    }

    // -----------------------------------------------------------------------
    // Stage 4: Extract Verified Executables & Overlays from Local Private BIN
    // (Reads ONLY from the verified private local copy to prevent source-change race)
    // -----------------------------------------------------------------------
    update_progress(BuildStage::ExtractingExecutables,
                    "Extracting verified game executables...", "", 0.0f);
    const fs::path inputs_dir = staging_dir / L"inputs";
    {
        std::error_code ec;
        fs::create_directories(inputs_dir, ec);
    }

    const std::string local_bin_utf8 = path_to_utf8(final_disc_bin);
    const std::map<std::string, std::string> allowlist_hashes =
        load_allowlist_iso_hashes(kit.disc_allowlist_json);
    std::map<std::string, fs::path> extracted_iso_paths;

    auto extract_iso_to_inputs = [&](const std::string& iso_rel,
                                     const fs::path& dst_path,
                                     std::string* err_out) -> bool {
        uint8_t* buf = nullptr;
        size_t sz = 0;
        char err_buf[256]{};
        TkDiscStatus ex = tk_disc_extract_iso_file(local_bin_utf8.c_str(),
                                                   iso_rel.c_str(),
                                                   &buf, &sz,
                                                   err_buf, sizeof(err_buf));
        if (ex != TK_DISC_OK || !buf || sz == 0) {
            if (buf) std::free(buf);
            if (err_out) {
                *err_out = err_buf[0] ? std::string(err_buf) : std::string(tk_disc_status_string(ex));
            }
            return false;
        }

        std::string key = ascii_upper(iso_rel);
        std::replace(key.begin(), key.end(), '\\', '/');
        auto hit = allowlist_hashes.find(key);
        if (hit != allowlist_hashes.end() && !hit->second.empty()) {
            std::string actual = Sha256::hash_bytes(buf, sz);
            if (actual != hit->second) {
                std::free(buf);
                if (err_out) {
                    *err_out = "SHA-256 mismatch against disc_allowlist.json for " + iso_rel +
                               " (got " + actual.substr(0, 16) + "..., expected " +
                               hit->second.substr(0, 16) + "...).";
                }
                return false;
            }
        }

        std::string write_err;
        bool wrote = write_binary_file(dst_path, buf, sz, &write_err);
        std::free(buf);
        if (!wrote) {
            if (err_out) *err_out = write_err;
            return false;
        }
        extracted_iso_paths[key] = dst_path;
        return true;
    };

    const int total_extracts = (int)(sizeof(kExtractItems) / sizeof(kExtractItems[0]));
    for (int i = 0; i < total_extracts; ++i) {
        if (cancel_requested_.load(std::memory_order_acquire)) {
            cleanup_staging();
            {
                std::lock_guard<std::mutex> lock(progress_mutex_);
                progress_.stage = BuildStage::Cancelled;
                progress_.cancelled = true;
                progress_.headline = "Build cancelled";
            }
            finish_running();
            return;
        }
        const auto& item = kExtractItems[i];
        update_progress(BuildStage::ExtractingExecutables,
                        "Extracting verified executables...",
                        item.iso_path,
                        (float)i / (float)total_extracts);

        std::string ex_err;
        if (!extract_iso_to_inputs(item.iso_path, inputs_dir / path_from_utf8(item.rel_out), &ex_err)) {
            if (item.required) {
                cleanup_staging();
                fail(BuildStage::ExtractingExecutables, item.iso_path, ex_err, logger);
                finish_running();
                return;
            }
        }
    }

    // -----------------------------------------------------------------------
    // Compute Cache Key
    // -----------------------------------------------------------------------
    const CacheKeyInputs cache_inputs = build_cache_key_inputs(kit, revision_id, disc_sha256, toc_fp);
    const std::string cache_key = compute_cache_key(cache_inputs);
    if (logger) {
        logger->log("INFO", "worker", "Computed build cache key: " + cache_key);
    }

    // -----------------------------------------------------------------------
    // Stage 5: Generate C via psxrecomp-game.exe (Boot + Strategy A Overlays)
    // (100% offline, zero shell/Python/CMake, strictly inside Job Object)
    // -----------------------------------------------------------------------
    if (!kit.can_generate_c) {
        cleanup_staging();
        fail(BuildStage::GeneratingCode, "psxrecomp-game.exe",
             "Offline code generator kit is incomplete. Missing: " + kit.missing_summary,
             logger);
        finish_running();
        return;
    }

    const std::vector<fs::path> kit_tool_path_dirs = {
        kit.clang_exe.empty() ? fs::path() : kit.clang_exe.parent_path(),
        kit.psxrecomp_game_exe.parent_path()
    };

    const fs::path gen_root_dir = staging_dir / L"gen";
    const fs::path gen_boot_dir = gen_root_dir / L"boot";
    const fs::path gen_ov_dir = gen_root_dir / L"overlays";
    const fs::path obj_dir = staging_dir / L"obj";
    const fs::path out_dir = staging_dir / L"out";
    {
        std::error_code ec;
        fs::create_directories(gen_boot_dir, ec);
        fs::create_directories(gen_ov_dir, ec);
        fs::create_directories(obj_dir, ec);
        fs::create_directories(out_dir, ec);
    }

    update_progress(BuildStage::GeneratingCode,
                    "Generating native C translation units...",
                    "psxrecomp-game.exe -> SLUS_007.52",
                    0.0f);

    const fs::path boot_exe_local = inputs_dir / L"SLUS_007.52";
    const fs::path seeds_file = kit.seeds_dir.empty() ? fs::path() : (kit.seeds_dir / L"ghidra_funcs.txt");

    std::vector<std::string> gen_args = {
        path_to_forward_utf8(boot_exe_local),
        "--out-dir", path_to_forward_utf8(gen_boot_dir),
        "--strict",
        "--project-root", path_to_forward_utf8(kit.kit_root)
    };
    {
        std::error_code ec;
        if (!seeds_file.empty() && fs::is_regular_file(seeds_file, ec)) {
            gen_args.push_back("--seeds");
            gen_args.push_back(path_to_forward_utf8(seeds_file));
        }
        if (!kit.game_toml_template.empty() && fs::is_regular_file(kit.game_toml_template, ec)) {
            gen_args.push_back("--ws-config");
            gen_args.push_back(path_to_forward_utf8(kit.game_toml_template));
        }
        if (!kit.bios_profile_toml.empty() && fs::is_regular_file(kit.bios_profile_toml, ec)) {
            gen_args.push_back("--bios-profile");
            gen_args.push_back(path_to_forward_utf8(kit.bios_profile_toml));
        }
    }

    ProcessResult gen_res = run_process(
        kit.psxrecomp_game_exe, gen_args, staging_dir, 0, true, true, kit_tool_path_dirs);
    if (gen_res.cancelled || cancel_requested_.load()) {
        cleanup_staging();
        {
            std::lock_guard<std::mutex> lock(progress_mutex_);
            progress_.stage = BuildStage::Cancelled;
            progress_.cancelled = true;
            progress_.headline = "Code generation cancelled";
        }
        finish_running();
        return;
    }
    if (!gen_res.started || gen_res.exit_code != 0) {
        std::string msg = !gen_res.launch_error.empty()
                              ? gen_res.launch_error
                              : ("psxrecomp-game.exe exited with code " +
                                 std::to_string(gen_res.exit_code) + ".");
        if (logger && !gen_res.output.empty()) logger->log("ERROR", "codegen", gen_res.output);
        cleanup_staging();
        fail(BuildStage::GeneratingCode, "SLUS_007.52", msg, logger);
        finish_running();
        return;
    }

    struct CompileUnitJob {
        fs::path src;
        fs::path obj;
        fs::path include_gen_dir;
    };
    std::vector<CompileUnitJob> compile_jobs;
    {
        std::error_code ec;
        std::vector<fs::path> boot_c_files;
        for (const auto& entry : fs::directory_iterator(gen_boot_dir, ec)) {
            if (entry.is_regular_file(ec) && entry.path().extension() == L".c") {
                boot_c_files.push_back(entry.path());
            }
        }
        std::sort(boot_c_files.begin(), boot_c_files.end(),
                  [](const fs::path& a, const fs::path& b) {
                      return a.filename().wstring() < b.filename().wstring();
                  });
        for (const auto& cf : boot_c_files) {
            std::string stem = path_to_utf8(cf.stem());
            compile_jobs.push_back(CompileUnitJob{
                cf,
                obj_dir / path_from_utf8("boot_" + stem + ".o"),
                gen_boot_dir
            });
        }

        // Only compile title hook C sources if prebuilt libtk_title_hooks.a is not staged in kit.
        if (kit.prebuilt_title_hooks_lib.empty() &&
            !kit.title_hooks_dir.empty() && fs::is_directory(kit.title_hooks_dir, ec)) {
            std::vector<fs::path> hook_c_files;
            for (const auto& entry : fs::directory_iterator(kit.title_hooks_dir, ec)) {
                if (entry.is_regular_file(ec) && entry.path().extension() == L".c") {
                    hook_c_files.push_back(entry.path());
                }
            }
            std::sort(hook_c_files.begin(), hook_c_files.end(),
                      [](const fs::path& a, const fs::path& b) {
                          return a.filename().wstring() < b.filename().wstring();
                      });
            for (const auto& cf : hook_c_files) {
                std::string stem = path_to_utf8(cf.stem());
                compile_jobs.push_back(CompileUnitJob{
                    cf,
                    obj_dir / path_from_utf8("hook_" + stem + ".o"),
                    gen_boot_dir
                });
            }
        }
    }

    // Stage 5b: Strategy A Full Static Overlays (GAME.EXE + 12 PSXDATA/*.BIN extents)
    if (!kit.overlays_json.empty()) {
        std::vector<OverlayBuildSpec> overlay_specs;
        std::string ov_parse_err;
        if (!load_overlays_json(kit.overlays_json, overlay_specs, &ov_parse_err)) {
            cleanup_staging();
            fail(BuildStage::GeneratingCode, "aot/overlays.json", ov_parse_err, logger);
            finish_running();
            return;
        }

        if (logger) {
            logger->log("INFO", "codegen",
                        "Generating " + std::to_string(overlay_specs.size()) +
                            " Strategy A static overlay image(s) from aot/overlays.json.");
        }

        std::vector<StaticOverlayVariant> static_overlay_variants;
        const size_t total_ov = overlay_specs.size();
        for (size_t idx = 0; idx < total_ov; ++idx) {
            if (cancel_requested_.load(std::memory_order_acquire)) {
                cleanup_staging();
                {
                    std::lock_guard<std::mutex> lock(progress_mutex_);
                    progress_.stage = BuildStage::Cancelled;
                    progress_.cancelled = true;
                    progress_.headline = "Overlay code generation cancelled";
                }
                finish_running();
                return;
            }

            const auto& spec = overlay_specs[idx];
            update_progress(
                BuildStage::GeneratingCode,
                "Generating static overlays (" + std::to_string(idx + 1) + "/" +
                    std::to_string(total_ov) + ")...",
                spec.iso_file,
                (float)(idx + 1) / (float)(total_ov + 1));

            std::string iso_key = ascii_upper(spec.iso_file);
            std::replace(iso_key.begin(), iso_key.end(), '\\', '/');
            fs::path extracted_path;
            auto ex_it = extracted_iso_paths.find(iso_key);
            if (ex_it != extracted_iso_paths.end()) {
                extracted_path = ex_it->second;
            } else {
                std::string flat_name = spec.iso_file;
                std::replace(flat_name.begin(), flat_name.end(), '/', '_');
                std::replace(flat_name.begin(), flat_name.end(), '\\', '_');
                extracted_path = inputs_dir / L"extra" / path_from_utf8(flat_name);
                std::string ex_err;
                if (!extract_iso_to_inputs(spec.iso_file, extracted_path, &ex_err)) {
                    cleanup_staging();
                    fail(BuildStage::GeneratingCode, spec.iso_file, ex_err, logger);
                    finish_running();
                    return;
                }
            }

            std::vector<uint8_t> raw_blob;
            std::string read_err;
            if (!read_binary_file(extracted_path, raw_blob, 16 * 1024 * 1024, &read_err)) {
                cleanup_staging();
                fail(BuildStage::GeneratingCode, spec.iso_file, read_err, logger);
                finish_running();
                return;
            }

            std::string stem_low = ascii_lower(path_to_utf8(path_from_utf8(spec.iso_file).stem()));
            char tag_buf[64];
            std::snprintf(tag_buf, sizeof(tag_buf), "ov%02zu_%s", idx, stem_low.c_str());
            const std::string img_tag = tag_buf;
            const fs::path img_gen_dir = gen_ov_dir / path_from_utf8(img_tag);
            {
                std::error_code ec;
                fs::create_directories(img_gen_dir, ec);
            }

            std::vector<uint8_t> payload;
            uint32_t load_addr = 0;
            std::string entry_addr_str;
            const fs::path seed_file = img_gen_dir / L"seeds.txt";

            if (spec.is_psx_exe) {
                if (raw_blob.size() < 0x800u || std::memcmp(raw_blob.data(), "PS-X EXE", 8) != 0) {
                    cleanup_staging();
                    fail(BuildStage::GeneratingCode, spec.iso_file,
                         "Invalid PS-X EXE header in " + spec.iso_file, logger);
                    finish_running();
                    return;
                }
                const uint32_t entry_pc = read_le32(raw_blob.data() + 0x10);
                load_addr = read_le32(raw_blob.data() + 0x18);
                const uint32_t text_size = read_le32(raw_blob.data() + 0x1C);
                if (0x800ULL + (uint64_t)text_size > (uint64_t)raw_blob.size()) {
                    cleanup_staging();
                    fail(BuildStage::GeneratingCode, spec.iso_file,
                         "PS-X EXE text_size exceeds file bounds in " + spec.iso_file, logger);
                    finish_running();
                    return;
                }
                if (iso_key == "GAME.EXE" && revision_id == kDefaultRevisionId) {
                    if (load_addr != kExpectedGameExeLoadAddr ||
                        entry_pc != kExpectedGameExeEntryPc ||
                        text_size != kExpectedGameExePayloadSize) {
                        cleanup_staging();
                        fail(BuildStage::GeneratingCode, spec.iso_file,
                             "GAME.EXE header mismatch for " + std::string(kDefaultRevisionId) +
                                 " (got load=" + hex32_0x(load_addr) +
                                 " pc=" + hex32_0x(entry_pc) +
                                 " size=" + hex32_0x(text_size) +
                                 ", expected load=" + hex32_0x(kExpectedGameExeLoadAddr) +
                                 " pc=" + hex32_0x(kExpectedGameExeEntryPc) +
                                 " size=" + hex32_0x(kExpectedGameExePayloadSize) + ").",
                             logger);
                        finish_running();
                        return;
                    }
                }

                std::vector<uint8_t> full_text(
                    raw_blob.begin() + 0x800, raw_blob.begin() + 0x800 + (ptrdiff_t)text_size);
                payload = full_text;

                std::vector<OverlayExcludedRange> excl = spec.excluded_ranges;
                std::sort(excl.begin(), excl.end(),
                          [](const OverlayExcludedRange& a, const OverlayExcludedRange& b) {
                              return std::tie(a.start, a.end) < std::tie(b.start, b.end);
                          });
                for (const auto& ex : excl) {
                    if (ex.start < load_addr || ex.end < ex.start ||
                        (uint64_t)(ex.end - load_addr) > (uint64_t)full_text.size()) {
                        cleanup_staging();
                        fail(BuildStage::GeneratingCode, spec.iso_file,
                             "Excluded range out of bounds in " + spec.iso_file, logger);
                        finish_running();
                        return;
                    }
                    if (!ex.sha256.empty()) {
                        std::string actual_ex = Sha256::hash_bytes(
                            full_text.data() + (ex.start - load_addr), ex.end - ex.start);
                        if (actual_ex != ex.sha256) {
                            cleanup_staging();
                            fail(BuildStage::GeneratingCode, spec.iso_file,
                                 "Excluded range SHA-256 mismatch in " + spec.iso_file + ": " +
                                     hex32_0x(ex.start) + ".." + hex32_0x(ex.end),
                                 logger);
                            finish_running();
                            return;
                        }
                    }
                }
                for (auto rit = excl.rbegin(); rit != excl.rend(); ++rit) {
                    if (rit->end == load_addr + (uint32_t)payload.size()) {
                        payload.resize(rit->start - load_addr);
                    }
                }

                // Merge game_exe_seeds.txt + aot/overlays.json entries + entry_pc, filtered to payload.
                std::vector<std::string> raw_seed_lines;
                if (iso_key == "GAME.EXE" && !kit.seeds_dir.empty()) {
                    const fs::path game_seeds = kit.seeds_dir / L"game_exe_seeds.txt";
                    std::string sdata;
                    if (read_text_file(game_seeds, sdata, 4 * 1024 * 1024, nullptr)) {
                        std::istringstream iss(sdata);
                        std::string ln;
                        while (std::getline(iss, ln)) raw_seed_lines.push_back(ln);
                    }
                }
                for (const auto& e : spec.entries) raw_seed_lines.push_back(e);

                std::set<uint32_t> filtered_vas;
                filtered_vas.insert(entry_pc);
                for (const auto& line : raw_seed_lines) {
                    std::string t = trim_ascii(line);
                    if (t.empty() || t[0] == '#') continue;
                    std::istringstream tok_is(t);
                    std::string tok;
                    if (!(tok_is >> tok)) continue;
                    char* endp = nullptr;
                    unsigned long va_ul = std::strtoul(tok.c_str(), &endp, 16);
                    if (!endp || *endp != '\0') continue;
                    uint32_t va = (uint32_t)va_ul;
                    if (va >= load_addr && va < load_addr + (uint32_t)payload.size()) {
                        filtered_vas.insert(va);
                    }
                }

                std::ostringstream seed_os;
                for (uint32_t va : filtered_vas) {
                    seed_os << hex32_0x(va) << "\n";
                }
                std::string seed_txt = seed_os.str();
                std::string sw_err;
                if (!write_binary_file(seed_file, seed_txt.data(), seed_txt.size(), &sw_err)) {
                    cleanup_staging();
                    fail(BuildStage::GeneratingCode, spec.iso_file, sw_err, logger);
                    finish_running();
                    return;
                }
                entry_addr_str = hex32_0x(entry_pc);
            } else {
                const int64_t addr_delta = (int64_t)spec.address - (int64_t)spec.base;
                if (addr_delta < 0 ||
                    spec.file_offset + (uint64_t)addr_delta + (uint64_t)spec.size >
                        (uint64_t)raw_blob.size()) {
                    cleanup_staging();
                    fail(BuildStage::GeneratingCode, spec.iso_file,
                         "Extent offset/size out of bounds for " + spec.iso_file, logger);
                    finish_running();
                    return;
                }
                const size_t off = (size_t)(spec.file_offset + (uint64_t)addr_delta);
                payload.assign(raw_blob.begin() + (ptrdiff_t)off,
                               raw_blob.begin() + (ptrdiff_t)(off + spec.size));
                if (payload.size() != spec.size ||
                    (!spec.expected_sha256.empty() &&
                     Sha256::hash_bytes(payload.data(), payload.size()) != spec.expected_sha256)) {
                    cleanup_staging();
                    fail(BuildStage::GeneratingCode, spec.iso_file,
                         "Extent SHA-256/size mismatch for " + spec.iso_file, logger);
                    finish_running();
                    return;
                }
                if (spec.entries.empty()) {
                    cleanup_staging();
                    fail(BuildStage::GeneratingCode, spec.iso_file,
                         "Extent entry list is empty for " + spec.iso_file, logger);
                    finish_running();
                    return;
                }
                load_addr = spec.load_addr;
                entry_addr_str = spec.entries[0];

                std::ostringstream seed_os;
                for (const auto& e : spec.entries) seed_os << e << "\n";
                std::string seed_txt = seed_os.str();
                std::string sw_err;
                if (!write_binary_file(seed_file, seed_txt.data(), seed_txt.size(), &sw_err)) {
                    cleanup_staging();
                    fail(BuildStage::GeneratingCode, spec.iso_file, sw_err, logger);
                    finish_running();
                    return;
                }
            }

            const fs::path raw_payload_file = img_gen_dir / path_from_utf8(img_tag + ".bin");
            std::string pw_err;
            if (!write_binary_file(raw_payload_file, payload.data(), payload.size(), &pw_err)) {
                cleanup_staging();
                fail(BuildStage::GeneratingCode, spec.iso_file, pw_err, logger);
                finish_running();
                return;
            }

            std::vector<std::string> ov_args = {
                path_to_forward_utf8(raw_payload_file),
                "--overlay",
                "--raw-module-base", hex32_0x(load_addr),
                "--raw-module-entry", entry_addr_str,
                "--seeds", path_to_forward_utf8(seed_file)
            };
            {
                std::error_code ec;
                if (!kit.game_toml_template.empty() && fs::is_regular_file(kit.game_toml_template, ec)) {
                    ov_args.push_back("--ws-config");
                    ov_args.push_back(path_to_forward_utf8(kit.game_toml_template));
                }
                if (!kit.bios_profile_toml.empty() && fs::is_regular_file(kit.bios_profile_toml, ec)) {
                    ov_args.push_back("--bios-profile");
                    ov_args.push_back(path_to_forward_utf8(kit.bios_profile_toml));
                }
            }
            ov_args.push_back("--project-root");
            ov_args.push_back(path_to_forward_utf8(kit.kit_root));
            ov_args.push_back("--out-dir");
            ov_args.push_back(path_to_forward_utf8(img_gen_dir));

            ProcessResult ov_res = run_process(
                kit.psxrecomp_game_exe, ov_args, staging_dir, 0, true, true, kit_tool_path_dirs);
            if (ov_res.cancelled || cancel_requested_.load()) {
                cleanup_staging();
                {
                    std::lock_guard<std::mutex> lock(progress_mutex_);
                    progress_.stage = BuildStage::Cancelled;
                    progress_.cancelled = true;
                    progress_.headline = "Overlay code generation cancelled";
                }
                finish_running();
                return;
            }
            if (!ov_res.started || ov_res.exit_code != 0) {
                std::string msg = !ov_res.launch_error.empty()
                                      ? ov_res.launch_error
                                      : ("psxrecomp-game.exe --overlay exited with code " +
                                         std::to_string(ov_res.exit_code) + ".");
                if (logger && !ov_res.output.empty()) logger->log("ERROR", "codegen", ov_res.output);
                cleanup_staging();
                fail(BuildStage::GeneratingCode, spec.iso_file, msg, logger);
                finish_running();
                return;
            }

            // Locate generated *_full.c and *.ranges files in img_gen_dir.
            std::vector<fs::path> full_c_list;
            std::vector<fs::path> ranges_list;
            {
                std::error_code ec;
                for (const auto& entry : fs::directory_iterator(img_gen_dir, ec)) {
                    if (!entry.is_regular_file(ec)) continue;
                    std::string fn = path_to_utf8(entry.path().filename());
                    if (fn.size() >= 7 && fn.compare(fn.size() - 7, 7, "_full.c") == 0) {
                        full_c_list.push_back(entry.path());
                    } else if (fn.size() >= 7 && fn.compare(fn.size() - 7, 7, ".ranges") == 0) {
                        ranges_list.push_back(entry.path());
                    }
                }
                std::sort(full_c_list.begin(), full_c_list.end());
                std::sort(ranges_list.begin(), ranges_list.end());
            }
            if (full_c_list.empty() || ranges_list.empty()) {
                cleanup_staging();
                fail(BuildStage::GeneratingCode, spec.iso_file,
                     "Overlay codegen missing _full.c or .ranges for " + spec.iso_file, logger);
                finish_running();
                return;
            }

            std::string full_c_src;
            std::string fc_err;
            if (!read_text_file(full_c_list[0], full_c_src, 512 * 1024 * 1024, &fc_err)) {
                cleanup_staging();
                fail(BuildStage::GeneratingCode, spec.iso_file, fc_err, logger);
                finish_running();
                return;
            }

            char ns_buf[32];
            std::snprintf(ns_buf, sizeof(ns_buf), "psx_ov_%02zu", idx);
            const std::string ns(ns_buf);

            std::string patched_src;
            std::vector<uint32_t> func_addrs;
            transform_overlay_to_static_tu(
                full_c_src, ns, load_addr, (uint32_t)payload.size(), patched_src, func_addrs);
            std::vector<std::pair<uint32_t, uint32_t>> entries;   // and the function whose ranges guard it
            add_resume_entries(ns, func_addrs, patched_src, entries);

            char tu_name[48];
            std::snprintf(tu_name, sizeof(tu_name), "tk_ov_table_%04zu", idx);
            const fs::path static_tu = gen_ov_dir / path_from_utf8(std::string(tu_name) + ".c");
            std::string tu_err;
            if (!write_binary_file(static_tu, patched_src.data(), patched_src.size(), &tu_err)) {
                cleanup_staging();
                fail(BuildStage::GeneratingCode, spec.iso_file, tu_err, logger);
                finish_running();
                return;
            }
            compile_jobs.push_back(CompileUnitJob{
                static_tu,
                obj_dir / path_from_utf8(std::string(tu_name) + ".o"),
                gen_ov_dir
            });

            std::map<uint32_t, std::vector<std::pair<uint32_t, uint32_t>>> ranges_map;
            std::string rng_err;
            if (!parse_ranges_manifest(ranges_list[0], ranges_map, &rng_err)) {
                cleanup_staging();
                fail(BuildStage::GeneratingCode, spec.iso_file, rng_err, logger);
                finish_running();
                return;
            }
            for (uint32_t va : func_addrs) entries.emplace_back(va, va);
            for (const auto& [va, owner] : entries) {
                auto rit = ranges_map.find(owner);
                if (rit == ranges_map.end() || rit->second.empty()) continue;
                uint32_t crc = 0;
                std::string crc_err;
                if (!compute_ranges_crc32(payload, load_addr, rit->second, crc, &crc_err)) {
                    cleanup_staging();
                    fail(BuildStage::GeneratingCode, spec.iso_file, crc_err, logger);
                    finish_running();
                    return;
                }
                StaticOverlayVariant v;
                v.addr = va;
                v.crc = crc;
                v.ranges = rit->second;
                v.symbol = ns + "_func_" + hex8_upper(va);
                static_overlay_variants.push_back(std::move(v));
            }
        }

        const fs::path dispatch_c = gen_ov_dir / L"tk_ov_table.c";
        const std::string dispatch_src = emit_static_overlay_dispatch_c(static_overlay_variants);
        std::string disp_err;
        if (!write_binary_file(dispatch_c, dispatch_src.data(), dispatch_src.size(), &disp_err)) {
            cleanup_staging();
            fail(BuildStage::GeneratingCode, "tk_ov_table.c", disp_err, logger);
            finish_running();
            return;
        }
        compile_jobs.push_back(CompileUnitJob{
            dispatch_c,
            obj_dir / L"tk_ov_table.o",
            gen_ov_dir
        });

        if (logger) {
            logger->log("INFO", "codegen",
                        "Generated tk_ov_table.c covering " +
                            std::to_string(static_overlay_variants.size()) +
                            " function variants across " + std::to_string(total_ov) +
                            " overlay images (all 14 guest images native).");
        }
    }

    if (compile_jobs.empty()) {
        cleanup_staging();
        fail(BuildStage::GeneratingCode, "gen",
             "Code generation produced zero C translation units.", logger);
        finish_running();
        return;
    }

    // Sort largest files first so parallel clang workers balance cleanly.
    std::sort(compile_jobs.begin(), compile_jobs.end(),
              [](const CompileUnitJob& a, const CompileUnitJob& b) {
                  std::error_code ea, eb;
                  uint64_t sa = fs::file_size(a.src, ea);
                  uint64_t sb = fs::file_size(b.src, eb);
                  if (sa != sb) return sa > sb;
                  return a.src.filename().wstring() < b.src.filename().wstring();
              });

    // -----------------------------------------------------------------------
    // Stage 6: Compile C Translation Units in Parallel via clang.exe
    // -----------------------------------------------------------------------
    if (!kit.can_compile_c) {
        cleanup_staging();
        fail(BuildStage::CompilingUnits, "clang.exe",
             "Offline compiler kit is incomplete. Missing: " + kit.missing_summary,
             logger);
        finish_running();
        return;
    }

    const unsigned parallel_jobs = compute_parallel_jobs(req.max_jobs);
    const int total_units = (int)compile_jobs.size();
    update_progress(BuildStage::CompilingUnits,
                    "Compiling native game code (" + std::to_string(parallel_jobs) + " workers)...",
                    "0 / " + std::to_string(total_units) + " units",
                    0.0f);
    update_units(0, total_units);

    if (logger) {
        logger->log("INFO", "compile",
                    "Compiling " + std::to_string(total_units) + " C units using " +
                        std::to_string(parallel_jobs) + " parallel clang workers.");
    }

    std::vector<fs::path> object_files(compile_jobs.size());
    std::atomic<size_t> next_index{0};
    std::atomic<int> done_count{0};
    std::atomic<bool> compile_failed{false};
    std::mutex err_mutex;
    std::string failed_unit;
    std::string failed_msg;

    std::vector<std::string> base_cc_flags = {
        "-c", "-O2", "-std=c11",
        "-fzero-initialized-in-bss",
        "-ffp-contract=off",
        "-fno-strict-aliasing",
        "-w",
        "-ffile-prefix-map=" + path_to_forward_utf8(staging_dir) + "=/private",
        "-ffile-prefix-map=" + path_to_forward_utf8(kit.kit_root) + "=/kit",
        "-I" + path_to_forward_utf8(kit.runtime_include_dir)
    };
    for (const auto& def : kit.contract_defines) {
        base_cc_flags.push_back("-D" + def);
    }

    auto compile_worker_fn = [&]() {
        for (;;) {
            if (cancel_requested_.load(std::memory_order_acquire) ||
                compile_failed.load(std::memory_order_acquire)) {
                break;
            }
            size_t idx = next_index.fetch_add(1, std::memory_order_relaxed);
            if (idx >= compile_jobs.size()) break;

            const CompileUnitJob& job = compile_jobs[idx];
            const std::string stem = path_to_utf8(job.src.filename());
            object_files[idx] = job.obj;

            std::vector<std::string> args = base_cc_flags;
            args.push_back("-I" + path_to_forward_utf8(job.include_gen_dir));
            args.push_back("-ffile-prefix-map=" + path_to_forward_utf8(job.include_gen_dir) + "=/gen");
            args.push_back("-o");
            args.push_back(path_to_forward_utf8(job.obj));
            args.push_back(path_to_forward_utf8(job.src));

            ProcessResult cr = run_process(
                kit.clang_exe, args, staging_dir, 0, true, true, kit_tool_path_dirs);
            if (cr.cancelled || cancel_requested_.load(std::memory_order_acquire)) {
                break;
            }
            if (!cr.started || cr.exit_code != 0) {
                bool expected = false;
                if (compile_failed.compare_exchange_strong(expected, true)) {
                    std::lock_guard<std::mutex> lk(err_mutex);
                    failed_unit = stem;
                    failed_msg = !cr.launch_error.empty()
                                     ? cr.launch_error
                                     : ("clang.exe exited with code " + std::to_string(cr.exit_code));
                    if (logger && !cr.output.empty()) {
                        logger->log("ERROR", "clang", stem + ": " + cr.output);
                    }
                }
                break;
            }

            int d = done_count.fetch_add(1, std::memory_order_acq_rel) + 1;
            update_units(d, total_units,
                         "Compiled " + std::to_string(d) + " / " + std::to_string(total_units) +
                             " (" + stem + ")");
        }
    };

    {
        std::vector<std::thread> pool;
        pool.reserve(parallel_jobs);
        for (unsigned t = 0; t < parallel_jobs; ++t) {
            pool.emplace_back(compile_worker_fn);
        }
        for (auto& t : pool) t.join();
    }

    if (cancel_requested_.load(std::memory_order_acquire)) {
        cleanup_staging();
        {
            std::lock_guard<std::mutex> lock(progress_mutex_);
            progress_.stage = BuildStage::Cancelled;
            progress_.cancelled = true;
            progress_.headline = "Compilation cancelled";
            progress_.detail = "All compiler worker processes were terminated cleanly.";
        }
        finish_running();
        return;
    }

    if (compile_failed.load(std::memory_order_acquire)) {
        cleanup_staging();
        fail(BuildStage::CompilingUnits, failed_unit, failed_msg, logger);
        finish_running();
        return;
    }

    // Deterministic object ordering before link.rsp emission.
    std::sort(object_files.begin(), object_files.end(),
              [](const fs::path& a, const fs::path& b) {
                  return a.filename().wstring() < b.filename().wstring();
              });

    // -----------------------------------------------------------------------
    // Stage 7: Link ThrillKillRuntime.exe via response file (@link.rsp)
    // -----------------------------------------------------------------------
    if (!kit.can_link_runtime) {
        cleanup_staging();
        fail(BuildStage::LinkingRuntime, "libpsxrecomp_runtime.a",
             "All " + std::to_string(total_units) +
                 " game C units compiled cleanly, but the prebuilt generic runtime link archive is not staged in kit yet (" +
                 kit.missing_summary + ").",
             logger);
        finish_running();
        return;
    }

    update_progress(BuildStage::LinkingRuntime,
                    "Linking private ThrillKillRuntime.exe...",
                    "Preparing linker response file",
                    -1.0f);

    const fs::path link_rsp = staging_dir / L"link.rsp";
    const fs::path staged_runtime_exe = out_dir / L"ThrillKillRuntime.exe";
    {
        std::vector<std::string> rsp_prefix_flags;
        std::vector<std::string> rsp_extra_libs;
        bool has_stack_flag = false;
        bool has_no_timestamp = false;
        bool has_static_gcc = false;
        bool has_static_stdcxx = false;

        if (!kit.runtime_link_rsp_template.empty()) {
            std::string link_args_txt;
            if (read_text_file(kit.runtime_link_rsp_template, link_args_txt, 1024 * 1024, nullptr)) {
                std::istringstream iss(link_args_txt);
                std::string raw_line;
                while (std::getline(iss, raw_line)) {
                    std::string line = trim_ascii(raw_line);
                    if (line.empty() || line[0] == '#') continue;
                    if (line.find("--stack") != std::string::npos) has_stack_flag = true;
                    if (line == "-Wl,--no-insert-timestamp") has_no_timestamp = true;
                    if (line == "-static-libgcc") has_static_gcc = true;
                    if (line == "-static-libstdc++") has_static_stdcxx = true;
                    if (line.size() >= 2 && line[0] == '-' && line[1] == 'l') {
                        rsp_extra_libs.push_back(line);
                    } else {
                        rsp_prefix_flags.push_back(line);
                    }
                }
            }
        }

        std::ostringstream rsp;
        if (!has_stack_flag) rsp << "-Wl,--stack,67108864\n";
        // Every player builds this program on his own PC, and an online match compares its SHA-256:
        // the linker must not write the time into it.
        if (!has_no_timestamp) rsp << "-Wl,--no-insert-timestamp\n";
        if (!has_static_gcc) rsp << "-static-libgcc\n";
        if (!has_static_stdcxx) rsp << "-static-libstdc++\n";
        for (const auto& f : rsp_prefix_flags) {
            rsp << f << "\n";
        }

        // Player-compiled boot + Strategy A overlay objects come FIRST so
        // tk_ov_table.o overrides the 0-entry fallback archive cleanly.
        for (const auto& obj : object_files) {
            rsp << '"' << path_to_forward_utf8(obj) << "\"\n";
        }

        // Prebuilt object files: OpenBIOS objects (if both present) + thrillkill_res.o
        const bool use_openbios_objs =
            !kit.prebuilt_openbios_full_obj.empty() && !kit.prebuilt_openbios_dispatch_obj.empty();
        if (use_openbios_objs) {
            rsp << '"' << path_to_forward_utf8(kit.prebuilt_openbios_full_obj) << "\"\n";
            rsp << '"' << path_to_forward_utf8(kit.prebuilt_openbios_dispatch_obj) << "\"\n";
        }
        if (!kit.prebuilt_res_obj.empty()) {
            rsp << '"' << path_to_forward_utf8(kit.prebuilt_res_obj) << "\"\n";
        }

        // Static libraries wrapped in --start-group / --end-group for clean resolution.
        rsp << "-Wl,--start-group\n";
        if (!kit.prebuilt_runtime_lib.empty()) {
            rsp << '"' << path_to_forward_utf8(kit.prebuilt_runtime_lib) << "\"\n";
        }
        if (!kit.prebuilt_title_hooks_lib.empty()) {
            rsp << '"' << path_to_forward_utf8(kit.prebuilt_title_hooks_lib) << "\"\n";
        }
        if (!use_openbios_objs && !kit.prebuilt_openbios_lib.empty()) {
            rsp << '"' << path_to_forward_utf8(kit.prebuilt_openbios_lib) << "\"\n";
        }
        if (!kit.prebuilt_sdl3_lib.empty()) {
            rsp << '"' << path_to_forward_utf8(kit.prebuilt_sdl3_lib) << "\"\n";
        }
        if (!kit.prebuilt_zlib_lib.empty()) {
            rsp << '"' << path_to_forward_utf8(kit.prebuilt_zlib_lib) << "\"\n";
        }
        rsp << "-Wl,--end-group\n";

        // Deduplicated Windows system libraries (keeping -lpthread / -lwinpthread / -lm last).
        const std::vector<std::string> base_sys_libs = {
            "-lopengl32", "-lwinmm", "-limm32", "-lole32", "-loleaut32",
            "-lversion", "-luuid", "-ladvapi32", "-lsetupapi", "-lshell32",
            "-ldinput8", "-lgdi32", "-luser32", "-lkernel32", "-lws2_32", "-liphlpapi"
        };
        std::vector<std::string> ordered_libs;
        std::set<std::string> seen_libs;
        auto push_lib = [&](const std::string& lib) {
            std::string low = ascii_lower(lib);
            if (low == "-lpthread" || low == "-lwinpthread" || low == "-lm") return;
            if (seen_libs.insert(low).second) ordered_libs.push_back(lib);
        };
        for (const auto& l : rsp_extra_libs) push_lib(l);
        for (const auto& l : base_sys_libs) push_lib(l);
        for (const auto& l : ordered_libs) rsp << l << "\n";
        rsp << "-lpthread\n-lwinpthread\n-lm\n";

        std::string rsp_text = rsp.str();
        std::string rsp_err;
        if (!write_binary_file(link_rsp, rsp_text.data(), rsp_text.size(), &rsp_err)) {
            cleanup_staging();
            fail(BuildStage::LinkingRuntime, "link.rsp", rsp_err, logger);
            finish_running();
            return;
        }
    }

    const fs::path linker_driver = !kit.clangxx_exe.empty() ? kit.clangxx_exe : kit.clang_exe;
    std::vector<std::string> link_args = {
        "-fuse-ld=lld",
        "-mwindows",
        "-static",
        "-o", path_to_forward_utf8(staged_runtime_exe),
        "@" + path_to_forward_utf8(link_rsp)
    };

    ProcessResult lr = run_process(
        linker_driver, link_args, staging_dir, 0, true, true, kit_tool_path_dirs);
    if (lr.cancelled || cancel_requested_.load()) {
        cleanup_staging();
        {
            std::lock_guard<std::mutex> lock(progress_mutex_);
            progress_.stage = BuildStage::Cancelled;
            progress_.cancelled = true;
            progress_.headline = "Linking cancelled";
        }
        finish_running();
        return;
    }
    if (!lr.started || lr.exit_code != 0) {
        if (logger && !lr.output.empty()) logger->log("ERROR", "link", lr.output);
        cleanup_staging();
        fail(BuildStage::LinkingRuntime, "ThrillKillRuntime.exe",
             !lr.launch_error.empty()
                 ? lr.launch_error
                 : ("Linker failed with exit code " + std::to_string(lr.exit_code) + "."),
             logger);
        finish_running();
        return;
    }

    // Write runtime game.toml alongside staged ThrillKillRuntime.exe.
    fs::path final_build_dir = paths.build_dir(cache_key);
    fs::path previous_build_dir = final_build_dir;
    if (auto installed = load_active_or_fallback_manifest(paths)) {
        const fs::path dir = resolve_manifest_path(paths, installed->build_dir);
        std::error_code prev_ec;
        if (is_path_within(paths.builds_root, dir) && fs::is_directory(dir, prev_ec)) previous_build_dir = dir;
    }
    const fs::path staged_game_toml = out_dir / L"game.toml";
    {
        std::string toml = build_runtime_game_toml(final_disc_cue,
                                                   "SLUS_007.52",
                                                   paths.memcards_dir(),
                                                   gen_boot_dir,
                                                   seeds_file,
                                                   toc_fp,
                                                   kit.game_toml_template);
        std::string toml_err;
        if (!write_binary_file(staged_game_toml, toml.data(), toml.size(), &toml_err)) {
            cleanup_staging();
            fail(BuildStage::LinkingRuntime, "game.toml", toml_err, logger);
            finish_running();
            return;
        }
    }

    // Stage clean-kit runtime data (OpenBIOS, SDL_GameControllerDB, assets/, mods/bundled/)
    // and preserve any data_root/assets/widescreen_menus/ into out_dir BEFORE SmokeCheck & Commit.
    {
        std::string rt_stage_err;
        if (!stage_runtime_files(kit, paths, previous_build_dir, out_dir, logger, &rt_stage_err)) {
            cleanup_staging();
            fail(BuildStage::LinkingRuntime, "runtime_staging", rt_stage_err, logger);
            finish_running();
            return;
        }
    }

    // -----------------------------------------------------------------------
    // Stage 8: Bounded Private Smoke Check
    // Uses --hidden-window --renderer software --no-launcher --exit-at-frame 15
    // (NOT --headless, because psxrecomp only arms --exit-at-frame when !g_headless).
    // -----------------------------------------------------------------------
    update_progress(BuildStage::SmokeCheck,
                    "Checking compiled private runtime...",
                    "Validating x64 PE binary & bounded 15-frame startup probe",
                    -1.0f);

    std::string pe_err;
    if (!validate_pe_x64_binary(staged_runtime_exe, &pe_err)) {
        cleanup_staging();
        fail(BuildStage::SmokeCheck, "ThrillKillRuntime.exe", pe_err, logger);
        finish_running();
        return;
    }

    bool smoke_ok = false;
    if (!req.skip_smoke_check) {
        const fs::path smoke_cards = staging_dir / L"smoke_cards";
        std::error_code ec;
        fs::create_directories(smoke_cards, ec);

        std::vector<std::string> smoke_args = {
            "--hidden-window",
            "--renderer", "software",
            "--no-launcher",
            "--exit-at-frame", "15",
            "--game", path_to_utf8(staged_game_toml),
            "--disc", path_to_utf8(final_disc_cue),
            "--memcard-dir", path_to_utf8(smoke_cards)
        };
        // Strictly isolated Windows-only PATH (zero toolchain dirs) to verify runtime portability.
        ProcessResult sr = run_process(
            staged_runtime_exe, smoke_args, out_dir, 60000, false, true, {});
        if (sr.cancelled || cancel_requested_.load()) {
            cleanup_staging();
            {
                std::lock_guard<std::mutex> lock(progress_mutex_);
                progress_.stage = BuildStage::Cancelled;
                progress_.cancelled = true;
                progress_.headline = "Smoke check cancelled";
            }
            finish_running();
            return;
        }
        if (!sr.started || sr.exit_code != 0) {
            if (logger && !sr.output.empty()) logger->log("ERROR", "smoke", sr.output);
            cleanup_staging();
            fail(BuildStage::SmokeCheck, "ThrillKillRuntime.exe",
                 !sr.launch_error.empty()
                     ? sr.launch_error
                     : ("Bounded startup smoke probe failed (exit code " +
                        std::to_string(sr.exit_code) + ")."),
                 logger);
            finish_running();
            return;
        }
        smoke_ok = true;
    }

    // -----------------------------------------------------------------------
    // Stage 9: Atomic Same-Volume Publish & Manifest Swap
    // -----------------------------------------------------------------------
    update_progress(BuildStage::Committing, "Finalizing private installation...", "", 0.95f);

    std::string hash_err;
    const std::string runtime_sha = Sha256::hash_file(staged_runtime_exe, &hash_err);
    std::error_code ec;
    const uint64_t runtime_size = fs::file_size(staged_runtime_exe, ec);
    const uint64_t disc_bin_size = fs::file_size(final_disc_bin, ec);
    if (runtime_sha.empty() || runtime_size == 0) {
        cleanup_staging();
        fail(BuildStage::Committing, "ThrillKillRuntime.exe",
             "Cannot compute runtime SHA-256: " + hash_err, logger);
        finish_running();
        return;
    }

    // Only now: the smoke check starts faster without the pack, and writes a state.toml of its own.
    {
        std::string carry_err;
        if (!carry_over_player_mods(previous_build_dir, out_dir, logger, &carry_err) ||
            !install_data_texture_packs(paths, out_dir, logger, &carry_err)) {
            cleanup_staging();
            fail(BuildStage::Committing, "mods", carry_err, logger);
            finish_running();
            return;
        }
    }

    // Publish builds/<cacheKey>/ atomically on the same volume.
    fs::create_directories(paths.builds_root, ec);
    const fs::path backup_build_dir = paths.builds_root /
                                      path_from_utf8("old-" + random_hex_id(4));
    bool moved_existing = false;
    if (fs::exists(final_build_dir, ec)) {
        moved_existing = move_dir_patiently(final_build_dir, backup_build_dir, 2000);
        // An Explorer window or another program holds the old folder: leave it alone and publish beside it.
        if (!moved_existing) final_build_dir += path_from_utf8("-" + random_hex_id(4));
    }

    if (!move_dir_patiently(out_dir, final_build_dir, 10000)) {
        if (moved_existing) {
            move_dir_patiently(backup_build_dir, final_build_dir, 10000);
        }
        cleanup_staging();
        fail(BuildStage::Committing, path_to_utf8(final_build_dir),
             "The finished game could not be moved into place. Another program, for example a virus scanner, "
             "has the folder open. Close it and try again.", logger);
        finish_running();
        return;
    }

    if (moved_existing) {
        fs::remove_all(backup_build_dir, ec);
    }

    // Rewrite committed final_build_dir/game.toml with portable relative paths so
    // moving a portable ready/ folder leaves zero stale drive-letter paths behind.
    {
        const std::string rel_disc_from_data = to_manifest_portable_path(paths, final_disc_cue);
        const std::string rel_cards_from_data = to_manifest_portable_path(paths, paths.memcards_dir());
        auto make_portable_from_build = [](const std::string& p) -> fs::path {
            fs::path fp = path_from_utf8(p);
            if (fp.is_absolute() || fp.has_root_name() || fp.has_root_directory()) return fp;
            return path_from_utf8("../../" + p);
        };
        const fs::path portable_disc = make_portable_from_build(rel_disc_from_data);
        const fs::path portable_cards = make_portable_from_build(rel_cards_from_data);
        std::string portable_toml = build_runtime_game_toml(portable_disc,
                                                            "SLUS_007.52",
                                                            portable_cards,
                                                            fs::path(L"generated"),
                                                            fs::path(L"seeds/ghidra_funcs.txt"),
                                                            toc_fp,
                                                            kit.game_toml_template);
        std::string toml_err;
        // Beside the good one first: a full disk must not leave half a file.
        const fs::path toml = final_build_dir / L"game.toml", fresh = final_build_dir / L"game.toml.new";
        bool written = write_binary_file(fresh, portable_toml.data(), portable_toml.size(), &toml_err);
        if (written && !MoveFileExW(fresh.c_str(), toml.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            toml_err = "error " + std::to_string(GetLastError());
            written = false;
        }
        if (!written) {
            std::error_code gone;
            fs::remove(fresh, gone);
            if (logger) logger->log("WARN", "commit", "Could not update portable game.toml: " + toml_err);
        }
    }

    InstallManifest manifest;
    manifest.schema_version = kManifestSchemaVersion;
    manifest.revision_id = revision_id;
    manifest.disc_digest = disc_sha256;
    manifest.toc_fingerprint = toc_fp;
    manifest.cache_key = cache_key;
    manifest.disc_layout = "single_bin";
    manifest.import_dir = to_manifest_portable_path(paths, final_import_dir);
    manifest.disc_cue_path = to_manifest_portable_path(paths, final_disc_cue);
    manifest.disc_bin_path = to_manifest_portable_path(paths, final_disc_bin);
    manifest.disc_bin_size = disc_bin_size;
    manifest.build_dir = to_manifest_portable_path(paths, final_build_dir);
    manifest.runtime_exe_path = to_manifest_portable_path(paths, final_build_dir / L"ThrillKillRuntime.exe");
    manifest.runtime_exe_sha256 = runtime_sha;
    manifest.runtime_exe_size = runtime_size;
    manifest.game_toml_path = to_manifest_portable_path(paths, final_build_dir / L"game.toml");
    manifest.target_abi = cache_inputs.target_abi;
    manifest.compiler_version = kit.compiler_version_line;
    manifest.bios_backend = cache_inputs.bios_backend;
    manifest.built_utc_iso = current_utc_iso8601();
    manifest.smoke_verified = smoke_ok;

    std::string man_err;
    if (!write_manifest_atomic(paths, manifest, &man_err)) {
        cleanup_staging();
        fail(BuildStage::Committing, "active_manifest.json", man_err, logger);
        finish_running();
        return;
    }

    // Prune older disposable builds while preserving active + last_good (NEVER touches profiles/).
    fs::path last_good_dir;
    if (auto lg = read_manifest_file(paths.last_good_manifest_path())) {
        last_good_dir = resolve_manifest_path(paths, lg->build_dir);
    }
    prune_unused_builds(paths, final_build_dir, last_good_dir, logger);
    cleanup_staging();

    {
        std::lock_guard<std::mutex> lock(progress_mutex_);
        progress_.stage = BuildStage::Completed;
        progress_.succeeded = true;
        progress_.stage_fraction = 1.0f;
        progress_.headline = "Ready to play";
        progress_.detail = "Private game compiled and verified.";
        progress_.result_manifest = manifest;
    }
    if (logger) {
        logger->log("INFO", "worker",
                    "Local build committed successfully (cache_key=" + cache_key.substr(0, 16) + "...)");
    }
    finish_running();
}

} // namespace tk::host

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "tk_host_paths.h"

#include <windows.h>
#include <knownfolders.h>
#include <objbase.h>
#include <shlobj.h>
#include <shlwapi.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace fs = std::filesystem;

namespace tk::host {

// ===========================================================================
// UTF-8 / UTF-16 helpers
// ===========================================================================

std::wstring utf8_to_wide(const std::string& utf8) {
    if (utf8.empty()) return {};
    int needed = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), (int)utf8.size(), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out((size_t)needed, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), (int)utf8.size(), out.data(), needed);
    return out;
}

std::string wide_to_utf8(const std::wstring& wide) {
    if (wide.empty()) return {};
    int needed = WideCharToMultiByte(CP_UTF8, 0, wide.data(), (int)wide.size(),
                                     nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out((size_t)needed, '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), (int)wide.size(),
                        out.data(), needed, nullptr, nullptr);
    return out;
}

fs::path path_from_utf8(const std::string& utf8) {
    return fs::path(utf8_to_wide(utf8));
}

std::string path_to_utf8(const fs::path& p) {
    return wide_to_utf8(p.wstring());
}

std::string path_to_forward_utf8(const fs::path& p) {
    std::string s = path_to_utf8(p);
    std::replace(s.begin(), s.end(), '\\', '/');
    return s;
}

static std::string win32_error_text(DWORD code) {
    wchar_t* msg = nullptr;
    DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                  FORMAT_MESSAGE_IGNORE_INSERTS;
    DWORD len = FormatMessageW(flags, nullptr, code, 0,
                               reinterpret_cast<LPWSTR>(&msg), 0, nullptr);
    std::string result;
    if (len > 0 && msg) {
        std::wstring ws(msg, len);
        while (!ws.empty() && (ws.back() == L'\r' || ws.back() == L'\n' || ws.back() == L' '))
            ws.pop_back();
        result = wide_to_utf8(ws);
        LocalFree(msg);
    } else {
        char buf[48];
        std::snprintf(buf, sizeof(buf), "Win32 error %lu", (unsigned long)code);
        result = buf;
    }
    return result;
}

fs::path get_executable_dir() {
    std::wstring buf(32768, L'\0');
    DWORD len = GetModuleFileNameW(nullptr, buf.data(), (DWORD)buf.size());
    if (len == 0 || len >= buf.size()) {
        return fs::current_path();
    }
    buf.resize(len);
    fs::path exe_path(buf);
    return exe_path.parent_path();
}

static fs::path known_folder_path(REFKNOWNFOLDERID rfid) {
    PWSTR raw = nullptr;
    HRESULT hr = SHGetKnownFolderPath(rfid, KF_FLAG_CREATE, nullptr, &raw);
    if (FAILED(hr) || !raw) {
        if (raw) CoTaskMemFree(raw);
        return {};
    }
    fs::path p(raw);
    CoTaskMemFree(raw);
    return p;
}

bool is_portable_mode_enabled() {
    std::error_code ec;
    const fs::path marker = get_executable_dir() / L"portable.txt";
    return fs::is_regular_file(marker, ec) && !ec;
}

fs::path launcher_data_dir() {
    wchar_t buf[32768];
    const DWORD n = GetEnvironmentVariableW(L"RECOMPLAUNCHER_DATA", buf, 32768);
    return n > 0 && n < 32768 ? fs::path(std::wstring(buf, n)) : fs::path();
}

fs::path resolve_data_root(const std::string& override_data_dir) {
    if (!override_data_dir.empty()) {
        std::error_code ec;
        fs::path p = path_from_utf8(override_data_dir);
        fs::path abs_p = fs::absolute(p, ec);
        return (ec ? p : abs_p).lexically_normal();
    }
    if (const fs::path given = launcher_data_dir(); !given.empty()) {
        std::error_code ec;
        const fs::path abs_p = fs::absolute(given, ec);
        return (ec ? given : abs_p).lexically_normal();
    }
    if (is_portable_mode_enabled()) {
        std::error_code ec;
        fs::path p = get_executable_dir() / L"data";
        fs::path abs_p = fs::absolute(p, ec);
        return (ec ? p : abs_p).lexically_normal();
    }
    fs::path local_app = known_folder_path(FOLDERID_LocalAppData);
    if (!local_app.empty()) {
        return (local_app / L"ThrillKill").lexically_normal();
    }
    // Fallback if SHGetKnownFolderPath somehow fails
    wchar_t env_buf[32768];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", env_buf, 32768);
    if (n > 0 && n < 32768) {
        return (fs::path(std::wstring(env_buf, n)) / L"ThrillKill").lexically_normal();
    }
    return (get_executable_dir() / L"ThrillKillData").lexically_normal();
}

static std::wstring normalize_slashes_wide(std::wstring s) {
    for (wchar_t& ch : s) {
        if (ch == L'/') ch = L'\\';
    }
    while (s.size() > 3 && s.back() == L'\\') s.pop_back();
    return s;
}

static std::wstring unicode_lower_wide(const std::wstring& s) {
    if (s.empty()) return {};
    int needed = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE,
                               s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr, 0);
    if (needed <= 0) {
        std::wstring fb = s;
        for (wchar_t& ch : fb) ch = (wchar_t)towlower(ch);
        return fb;
    }
    std::wstring out((size_t)needed, L'\0');
    int written = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE,
                                s.data(), (int)s.size(), out.data(), needed, nullptr, nullptr, 0);
    if (written <= 0) return s;
    out.resize((size_t)written);
    return out;
}

bool is_path_within(const fs::path& parent, const fs::path& child) {
    if (parent.empty() || child.empty()) return false;
    std::error_code ec1, ec2;
    fs::path p = fs::weakly_canonical(parent, ec1);
    if (ec1) p = fs::absolute(parent, ec1).lexically_normal();
    fs::path c = fs::weakly_canonical(child, ec2);
    if (ec2) c = fs::absolute(child, ec2).lexically_normal();

    std::wstring ps = normalize_slashes_wide(p.wstring());
    std::wstring cs = normalize_slashes_wide(c.wstring());
    if (cs.size() < ps.size()) return false;
    if (CompareStringOrdinal(cs.data(), (int)ps.size(), ps.data(), (int)ps.size(), TRUE) != CSTR_EQUAL) {
        return false;
    }
    if (cs.size() == ps.size()) return true;
    return cs[ps.size()] == L'\\' || (!ps.empty() && ps.back() == L'\\');
}

std::string to_manifest_portable_path(const HostPaths& paths, const fs::path& target) {
    if (target.empty()) return {};
    std::error_code ec1, ec2;
    fs::path root = fs::weakly_canonical(paths.data_root, ec1);
    if (ec1) root = fs::absolute(paths.data_root, ec1).lexically_normal();
    fs::path child = fs::weakly_canonical(target, ec2);
    if (ec2) child = fs::absolute(target, ec2).lexically_normal();

    std::wstring rs = normalize_slashes_wide(root.wstring());
    std::wstring cs_orig = normalize_slashes_wide(child.wstring());

    if (cs_orig.size() > rs.size() &&
        CompareStringOrdinal(cs_orig.data(), (int)rs.size(), rs.data(), (int)rs.size(), TRUE) == CSTR_EQUAL) {
        size_t pos = rs.size();
        if (cs_orig[pos] == L'\\' || (!rs.empty() && rs.back() == L'\\')) {
            while (pos < cs_orig.size() && cs_orig[pos] == L'\\') ++pos;
            if (pos < cs_orig.size()) {
                std::string rel = wide_to_utf8(cs_orig.substr(pos));
                std::replace(rel.begin(), rel.end(), '\\', '/');
                return rel;
            }
        }
    }
    return path_to_utf8(target);
}

fs::path resolve_manifest_path(const HostPaths& paths, const std::string& raw_path) {
    if (raw_path.empty()) return {};
    fs::path p = path_from_utf8(raw_path);
    if (!p.is_absolute() && !p.has_root_name() && !p.has_root_directory()) {
        return (paths.data_root / p).lexically_normal();
    }
    return p.lexically_normal();
}

// ===========================================================================
// Standalone RFC 6234 SHA-256
// ===========================================================================

namespace {

constexpr uint32_t kSha256K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
    0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
    0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
    0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
    0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

inline uint32_t rotr32(uint32_t x, unsigned n) {
    return (x >> n) | (x << (32u - n));
}

} // namespace

Sha256::Sha256() {
    state_[0] = 0x6a09e667u;
    state_[1] = 0xbb67ae85u;
    state_[2] = 0x3c6ef372u;
    state_[3] = 0xa54ff53au;
    state_[4] = 0x510e527fu;
    state_[5] = 0x9b05688cu;
    state_[6] = 0x1f83d9abu;
    state_[7] = 0x5be0cd19u;
    bit_count_ = 0;
    buffer_len_ = 0;
}

void Sha256::transform(const uint8_t block[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; ++i) {
        w[i] = ((uint32_t)block[i * 4] << 24) |
               ((uint32_t)block[i * 4 + 1] << 16) |
               ((uint32_t)block[i * 4 + 2] << 8) |
               ((uint32_t)block[i * 4 + 3]);
    }
    for (int i = 16; i < 64; ++i) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    uint32_t a = state_[0];
    uint32_t b = state_[1];
    uint32_t c = state_[2];
    uint32_t d = state_[3];
    uint32_t e = state_[4];
    uint32_t f = state_[5];
    uint32_t g = state_[6];
    uint32_t h = state_[7];

    for (int i = 0; i < 64; ++i) {
        uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t temp1 = h + S1 + ch + kSha256K[i] + w[i];
        uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = S0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }

    state_[0] += a;
    state_[1] += b;
    state_[2] += c;
    state_[3] += d;
    state_[4] += e;
    state_[5] += f;
    state_[6] += g;
    state_[7] += h;
}

void Sha256::update(const void* data, size_t len) {
    if (len == 0 || !data) return;
    const auto* bytes = static_cast<const uint8_t*>(data);
    bit_count_ += (uint64_t)len * 8ULL;

    if (buffer_len_ > 0) {
        size_t take = std::min(len, 64 - buffer_len_);
        std::memcpy(buffer_ + buffer_len_, bytes, take);
        buffer_len_ += take;
        bytes += take;
        len -= take;
        if (buffer_len_ == 64) {
            transform(buffer_);
            buffer_len_ = 0;
        }
    }

    while (len >= 64) {
        transform(bytes);
        bytes += 64;
        len -= 64;
    }

    if (len > 0) {
        std::memcpy(buffer_, bytes, len);
        buffer_len_ = len;
    }
}

void Sha256::update(const std::string& s) {
    update(s.data(), s.size());
}

void Sha256::update_field(const std::string& key, const std::string& value) {
    update(key);
    char sep[32];
    int n = std::snprintf(sep, sizeof(sep), "=%zu:", value.size());
    update(sep, (size_t)n);
    update(value);
    const char nl = '\n';
    update(&nl, 1);
}

void Sha256::finalize(uint8_t out[32]) {
    uint8_t pad = 0x80;
    uint64_t total_bits = bit_count_;

    buffer_[buffer_len_++] = pad;
    if (buffer_len_ > 56) {
        std::memset(buffer_ + buffer_len_, 0, 64 - buffer_len_);
        transform(buffer_);
        buffer_len_ = 0;
    }
    std::memset(buffer_ + buffer_len_, 0, 56 - buffer_len_);
    for (int i = 0; i < 8; ++i) {
        buffer_[56 + i] = (uint8_t)((total_bits >> (56 - i * 8)) & 0xffu);
    }
    transform(buffer_);
    buffer_len_ = 0;

    for (int i = 0; i < 8; ++i) {
        out[i * 4]     = (uint8_t)((state_[i] >> 24) & 0xffu);
        out[i * 4 + 1] = (uint8_t)((state_[i] >> 16) & 0xffu);
        out[i * 4 + 2] = (uint8_t)((state_[i] >> 8) & 0xffu);
        out[i * 4 + 3] = (uint8_t)(state_[i] & 0xffu);
    }
}

std::string Sha256::final_hex() {
    uint8_t digest[32];
    finalize(digest);
    static const char kHex[] = "0123456789abcdef";
    std::string out(64, '0');
    for (int i = 0; i < 32; ++i) {
        out[i * 2]     = kHex[(digest[i] >> 4) & 0xf];
        out[i * 2 + 1] = kHex[digest[i] & 0xf];
    }
    return out;
}

std::string Sha256::hash_bytes(const void* data, size_t len) {
    Sha256 h;
    h.update(data, len);
    return h.final_hex();
}

std::string Sha256::hash_string(const std::string& s) {
    return hash_bytes(s.data(), s.size());
}

std::string Sha256::hash_file(const fs::path& p, std::string* err) {
    HANDLE hf = CreateFileW(p.c_str(), GENERIC_READ,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (hf == INVALID_HANDLE_VALUE) {
        if (err) *err = "Cannot open file for hashing: " + win32_error_text(GetLastError());
        return {};
    }
    Sha256 h;
    std::vector<uint8_t> buf(256 * 1024);
    DWORD read_bytes = 0;
    for (;;) {
        if (!ReadFile(hf, buf.data(), (DWORD)buf.size(), &read_bytes, nullptr)) {
            if (err) *err = "Read error while hashing file: " + win32_error_text(GetLastError());
            CloseHandle(hf);
            return {};
        }
        if (read_bytes == 0) break;
        h.update(buf.data(), read_bytes);
    }
    CloseHandle(hf);
    return h.final_hex();
}

std::string Sha256::hash_directory_tree(const fs::path& root, std::string* err) {
    std::error_code ec;
    if (!fs::exists(root, ec) || !fs::is_directory(root, ec)) {
        return {};
    }
    std::vector<fs::path> files;
    for (fs::recursive_directory_iterator it(root, ec), end; it != end; it.increment(ec)) {
        if (ec) {
            if (err) *err = "Error iterating directory tree: " + ec.message();
            return {};
        }
        if (it->is_regular_file(ec)) {
            files.push_back(it->path());
        }
    }
    std::sort(files.begin(), files.end(), [&](const fs::path& a, const fs::path& b) {
        return path_to_forward_utf8(a.lexically_relative(root)) <
               path_to_forward_utf8(b.lexically_relative(root));
    });

    Sha256 h;
    for (const auto& f : files) {
        std::string rel = path_to_forward_utf8(f.lexically_relative(root));
        std::string fhash = hash_file(f, err);
        if (fhash.empty()) return {};
        h.update_field("file", rel);
        h.update_field("sha256", fhash);
    }
    return h.final_hex();
}

// ===========================================================================
// HostPaths
// ===========================================================================

static std::string sanitize_profile_segment(const std::string& raw) {
    std::string out;
    for (unsigned char c : raw) {
        if (std::isalnum(c) || c == '-' || c == '_') out.push_back((char)c);
    }
    return out.empty() ? std::string(kDefaultProfileName) : out;
}

HostPaths HostPaths::create(const std::string& override_data_dir,
                            const std::string& override_kit_dir,
                            const std::string& profile) {
    HostPaths hp;
    hp.install_dir = get_executable_dir().lexically_normal();
    if (!override_kit_dir.empty()) {
        std::error_code ec;
        fs::path k = path_from_utf8(override_kit_dir);
        fs::path abs_k = fs::absolute(k, ec);
        hp.kit_dir = (ec ? k : abs_k).lexically_normal();
    } else {
        // Default kit layout beside ThrillKill.exe, falling back to clean-kit or repo root if in work/host-build.
        std::error_code ec;
        if (fs::is_directory(hp.install_dir / L"kit", ec)) {
            hp.kit_dir = (hp.install_dir / L"kit").lexically_normal();
        } else if (fs::is_regular_file(hp.install_dir / L"kit_manifest.json", ec)) {
            hp.kit_dir = hp.install_dir;
        } else if (fs::is_regular_file(hp.install_dir.parent_path() / L"clean-kit" / L"kit_manifest.json", ec)) {
            hp.kit_dir = (hp.install_dir.parent_path() / L"clean-kit").lexically_normal();
        } else if (fs::is_directory(hp.install_dir / L"tools" / L"retcomm-win64", ec)) {
            hp.kit_dir = hp.install_dir;
        } else if (fs::is_directory(hp.install_dir.parent_path().parent_path() / L"tools" / L"retcomm-win64", ec)) {
            hp.kit_dir = hp.install_dir.parent_path().parent_path().lexically_normal();
        } else {
            hp.kit_dir = (hp.install_dir / L"kit").lexically_normal();
        }
    }

    hp.portable_mode = override_data_dir.empty() && launcher_data_dir().empty() && is_portable_mode_enabled();
    hp.data_root = resolve_data_root(override_data_dir);
    hp.imports_root = hp.data_root / L"imports";
    hp.builds_root = hp.data_root / L"builds";
    hp.profiles_root = hp.data_root / L"profiles";
    hp.staging_root = hp.data_root / L"staging";
    hp.logs_root = hp.data_root / L"logs";
    hp.profile_name = sanitize_profile_segment(profile);
    return hp;
}

bool HostPaths::ensure_base_directories(std::string* err) const {
    const fs::path dirs[] = {
        data_root, imports_root, builds_root, profiles_root,
        profile_dir(), memcards_dir(), saves_dir(), data_root / L"saves",
        staging_root, logs_root
    };
    std::error_code ec;
    for (const auto& d : dirs) {
        fs::create_directories(d, ec);
        if (ec) {
            if (err) *err = "Failed to create managed directory '" + path_to_utf8(d) + "': " + ec.message();
            return false;
        }
    }
    return true;
}

fs::path HostPaths::profile_dir() const {
    return profiles_root / path_from_utf8(profile_name);
}

fs::path HostPaths::settings_path() const {
    return profile_dir() / L"settings.toml";
}

fs::path HostPaths::memcards_dir() const {
    return profile_dir() / L"cards";
}

fs::path HostPaths::saves_dir() const {
    return profile_dir() / L"saves";
}

fs::path HostPaths::import_dir(const std::string& revision_id,
                               const std::string& disc_digest) const {
    std::string rev = sanitize_profile_segment(revision_id);
    std::string dig = sanitize_profile_segment(disc_digest.substr(0, 32));
    return imports_root / path_from_utf8(rev) / path_from_utf8(dig);
}

fs::path HostPaths::build_dir(const std::string& cache_key) const {
    std::string key = sanitize_profile_segment(cache_key.substr(0, 32));
    return builds_root / path_from_utf8(key);
}

fs::path HostPaths::create_staging_dir(std::string* err) const {
    std::error_code ec;
    fs::create_directories(staging_root, ec);
    if (ec) {
        if (err) *err = "Failed to create staging root: " + ec.message();
        return {};
    }
    for (int attempt = 0; attempt < 16; ++attempt) {
        fs::path candidate = staging_root / path_from_utf8("tx-" + random_hex_id(8));
        if (fs::create_directory(candidate, ec) && !ec) {
            return candidate;
        }
    }
    if (err) *err = "Unable to create unique staging transaction directory.";
    return {};
}

fs::path HostPaths::active_manifest_path() const {
    return data_root / L"active_manifest.json";
}

fs::path HostPaths::last_good_manifest_path() const {
    return data_root / L"last_good_manifest.json";
}

fs::path HostPaths::profile_lock_path() const {
    return profile_dir() / L".instance.lock";
}

fs::path HostPaths::build_lock_path() const {
    return builds_root / L".build.lock";
}

fs::path HostPaths::current_log_path() const {
    return logs_root / L"host.log";
}

// ===========================================================================
// Cache Key computation
// ===========================================================================

std::string compute_cache_key(const CacheKeyInputs& in) {
    Sha256 h;
    h.update_field("schema", "tk-cache-key-v1");
    h.update_field("revision_id", in.revision_id);
    h.update_field("disc_digest", in.disc_digest);
    h.update_field("toc_fingerprint", in.toc_fingerprint);
    h.update_field("profile_version", in.profile_version);
    h.update_field("engine_revision", in.engine_revision);
    h.update_field("ui_revision", in.ui_revision);
    h.update_field("hook_revision", in.hook_revision);
    h.update_field("compiler_version", in.compiler_version);
    h.update_field("compiler_flags", in.compiler_flags);
    h.update_field("seed_recipe_hash", in.seed_recipe_hash);
    h.update_field("overlay_recipe_hash", in.overlay_recipe_hash);
    h.update_field("bios_backend", in.bios_backend);
    h.update_field("target_abi", in.target_abi);
    h.update_field("codegen_options", in.codegen_options);
    return h.final_hex();
}

// ===========================================================================
// Atomic file write & JSON serialization for InstallManifest
// ===========================================================================

namespace {

bool write_file_atomic_win32(const fs::path& target, const std::string& bytes, std::string* err) {
    fs::path tmp = target;
    tmp += L".tmp." + utf8_to_wide(random_hex_id(4));

    HANDLE hf = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr,
                            CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) {
        if (err) *err = "Cannot create temp file: " + win32_error_text(GetLastError());
        return false;
    }

    size_t offset = 0;
    while (offset < bytes.size()) {
        DWORD chunk = (DWORD)std::min<size_t>(bytes.size() - offset, 1024 * 1024);
        DWORD written = 0;
        if (!WriteFile(hf, bytes.data() + offset, chunk, &written, nullptr) || written != chunk) {
            DWORD code = GetLastError();
            CloseHandle(hf);
            DeleteFileW(tmp.c_str());
            if (err) *err = "Write failed: " + win32_error_text(code);
            return false;
        }
        offset += written;
    }

    if (!FlushFileBuffers(hf)) {
        DWORD code = GetLastError();
        CloseHandle(hf);
        DeleteFileW(tmp.c_str());
        if (err) *err = "Flush failed: " + win32_error_text(code);
        return false;
    }
    CloseHandle(hf);

    if (!MoveFileExW(tmp.c_str(), target.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DWORD code = GetLastError();
        DeleteFileW(tmp.c_str());
        if (err) *err = "Atomic rename failed: " + win32_error_text(code);
        return false;
    }
    return true;
}

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", (unsigned)c);
                    out += buf;
                } else {
                    out.push_back((char)c);
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

std::string serialize_manifest(const InstallManifest& m) {
    std::ostringstream os;
    os << "{\n"
       << "  \"schema_version\": " << m.schema_version << ",\n"
       << "  \"revision_id\": " << json_escape(m.revision_id) << ",\n"
       << "  \"disc_digest\": " << json_escape(m.disc_digest) << ",\n"
       << "  \"toc_fingerprint\": " << json_escape(m.toc_fingerprint) << ",\n"
       << "  \"cache_key\": " << json_escape(m.cache_key) << ",\n"
       << "  \"disc_layout\": " << json_escape(m.disc_layout) << ",\n"
       << "  \"import_dir\": " << json_escape(m.import_dir) << ",\n"
       << "  \"disc_cue_path\": " << json_escape(m.disc_cue_path) << ",\n"
       << "  \"disc_bin_path\": " << json_escape(m.disc_bin_path) << ",\n"
       << "  \"disc_bin_size\": " << m.disc_bin_size << ",\n"
       << "  \"build_dir\": " << json_escape(m.build_dir) << ",\n"
       << "  \"runtime_exe_path\": " << json_escape(m.runtime_exe_path) << ",\n"
       << "  \"runtime_exe_sha256\": " << json_escape(m.runtime_exe_sha256) << ",\n"
       << "  \"runtime_exe_size\": " << m.runtime_exe_size << ",\n"
       << "  \"game_toml_path\": " << json_escape(m.game_toml_path) << ",\n"
       << "  \"target_abi\": " << json_escape(m.target_abi) << ",\n"
       << "  \"compiler_version\": " << json_escape(m.compiler_version) << ",\n"
       << "  \"bios_backend\": " << json_escape(m.bios_backend) << ",\n"
       << "  \"built_utc_iso\": " << json_escape(m.built_utc_iso) << ",\n"
       << "  \"smoke_verified\": " << (m.smoke_verified ? "true" : "false") << "\n"
       << "}\n";
    return os.str();
}

// Minimal strict flat-object JSON parser for InstallManifest.
struct JsonParser {
    const std::string& src;
    size_t pos = 0;

    void skip_ws() {
        while (pos < src.size() && (src[pos] == ' ' || src[pos] == '\t' ||
                                    src[pos] == '\r' || src[pos] == '\n')) {
            ++pos;
        }
    }

    bool consume(char ch) {
        skip_ws();
        if (pos < src.size() && src[pos] == ch) {
            ++pos;
            return true;
        }
        return false;
    }

    bool parse_string(std::string& out) {
        skip_ws();
        if (pos >= src.size() || src[pos] != '"') return false;
        ++pos;
        out.clear();
        while (pos < src.size()) {
            char c = src[pos++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos >= src.size()) return false;
                char esc = src[pos++];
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
                        if (pos + 4 > src.size()) return false;
                        unsigned code = 0;
                        for (int i = 0; i < 4; ++i) {
                            char h = src[pos++];
                            code <<= 4;
                            if (h >= '0' && h <= '9') code |= (unsigned)(h - '0');
                            else if (h >= 'a' && h <= 'f') code |= (unsigned)(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') code |= (unsigned)(h - 'A' + 10);
                            else return false;
                        }
                        if (code < 0x80) out.push_back((char)code);
                        else if (code < 0x800) {
                            out.push_back((char)(0xC0 | (code >> 6)));
                            out.push_back((char)(0x80 | (code & 0x3F)));
                        } else {
                            out.push_back((char)(0xE0 | (code >> 12)));
                            out.push_back((char)(0x80 | ((code >> 6) & 0x3F)));
                            out.push_back((char)(0x80 | (code & 0x3F)));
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

    bool parse_uint64(uint64_t& out) {
        skip_ws();
        if (pos >= src.size() || !std::isdigit((unsigned char)src[pos])) return false;
        uint64_t v = 0;
        while (pos < src.size() && std::isdigit((unsigned char)src[pos])) {
            uint64_t digit = (uint64_t)(src[pos++] - '0');
            if (v > (UINT64_MAX - digit) / 10ULL) return false;
            v = v * 10ULL + digit;
        }
        out = v;
        return true;
    }

    bool parse_bool(bool& out) {
        skip_ws();
        if (src.compare(pos, 4, "true") == 0) { pos += 4; out = true; return true; }
        if (src.compare(pos, 5, "false") == 0) { pos += 5; out = false; return true; }
        return false;
    }

    bool skip_unknown_value(int depth = 0) {
        if (depth > 16) return false;
        skip_ws();
        if (pos >= src.size()) return false;
        if (src[pos] == '"') { std::string dummy; return parse_string(dummy); }
        if (src[pos] == 't' || src[pos] == 'f') { bool dummy; return parse_bool(dummy); }
        if (src.compare(pos, 4, "null") == 0) { pos += 4; return true; }
        if (src[pos] == '{') {
            ++pos;
            bool first = true;
            while (true) {
                skip_ws();
                if (consume('}')) return true;
                if (!first && !consume(',')) return false;
                first = false;
                std::string k;
                if (!parse_string(k) || !consume(':')) return false;
                if (!skip_unknown_value(depth + 1)) return false;
            }
        }
        if (src[pos] == '[') {
            ++pos;
            bool first = true;
            while (true) {
                skip_ws();
                if (consume(']')) return true;
                if (!first && !consume(',')) return false;
                first = false;
                if (!skip_unknown_value(depth + 1)) return false;
            }
        }
        if (src[pos] == '-' || std::isdigit((unsigned char)src[pos])) {
            ++pos;
            while (pos < src.size() && (std::isdigit((unsigned char)src[pos]) ||
                   src[pos] == '.' || src[pos] == 'e' || src[pos] == 'E' ||
                   src[pos] == '+' || src[pos] == '-')) ++pos;
            return true;
        }
        return false;
    }
};

} // namespace

bool write_manifest_atomic(const HostPaths& paths, const InstallManifest& manifest,
                           std::string* err) {
    if (!paths.ensure_base_directories(err)) return false;

    const fs::path active = paths.active_manifest_path();
    const fs::path last_good = paths.last_good_manifest_path();

    // Preserve valid previous active manifest as last_good_manifest.json before swapping,
    // only when switching to a distinct cache key so rebuilding/rewriting the same build
    // does not clobber the last known-good rollback manifest.
    std::error_code ec;
    if (fs::is_regular_file(active, ec)) {
        auto existing = read_manifest_file(active);
        if (existing.has_value() && !existing->cache_key.empty() &&
            !existing->runtime_exe_path.empty() &&
            existing->cache_key != manifest.cache_key) {
            std::string prev_json = serialize_manifest(*existing);
            write_file_atomic_win32(last_good, prev_json, nullptr);
        }
    }

    std::string payload = serialize_manifest(manifest);
    return write_file_atomic_win32(active, payload, err);
}

std::optional<InstallManifest> read_manifest_file(const fs::path& file_path,
                                                  std::string* err) {
    HANDLE hf = CreateFileW(file_path.c_str(), GENERIC_READ,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) {
        if (err) *err = "Manifest not found: " + path_to_utf8(file_path);
        return std::nullopt;
    }
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(hf, &sz) || sz.QuadPart <= 0 || sz.QuadPart > 1024 * 1024) {
        CloseHandle(hf);
        if (err) *err = "Manifest file size invalid.";
        return std::nullopt;
    }
    std::string text((size_t)sz.QuadPart, '\0');
    DWORD got = 0;
    BOOL ok = ReadFile(hf, text.data(), (DWORD)text.size(), &got, nullptr);
    CloseHandle(hf);
    if (!ok || got != text.size()) {
        if (err) *err = "Failed reading manifest file.";
        return std::nullopt;
    }

    size_t start_pos = 0;
    if (text.size() >= 3 && (unsigned char)text[0] == 0xEF &&
        (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF) {
        start_pos = 3;
    }
    JsonParser p{text, start_pos};
    if (!p.consume('{')) {
        if (err) *err = "Malformed manifest JSON (missing '{').";
        return std::nullopt;
    }

    InstallManifest m;
    bool first = true;
    while (true) {
        p.skip_ws();
        if (p.consume('}')) break;
        if (!first && !p.consume(',')) {
            if (err) *err = "Malformed manifest JSON (expected ',').";
            return std::nullopt;
        }
        first = false;

        std::string key;
        if (!p.parse_string(key) || !p.consume(':')) {
            if (err) *err = "Malformed manifest JSON key.";
            return std::nullopt;
        }

        uint64_t uval = 0;
        bool bval = false;
        if (key == "schema_version") {
            if (!p.parse_uint64(uval)) return std::nullopt;
            m.schema_version = (int)uval;
        } else if (key == "revision_id")        { if (!p.parse_string(m.revision_id)) return std::nullopt; }
        else if (key == "disc_digest")          { if (!p.parse_string(m.disc_digest)) return std::nullopt; }
        else if (key == "toc_fingerprint")      { if (!p.parse_string(m.toc_fingerprint)) return std::nullopt; }
        else if (key == "cache_key")            { if (!p.parse_string(m.cache_key)) return std::nullopt; }
        else if (key == "disc_layout")          { if (!p.parse_string(m.disc_layout)) return std::nullopt; }
        else if (key == "import_dir")           { if (!p.parse_string(m.import_dir)) return std::nullopt; }
        else if (key == "disc_cue_path")        { if (!p.parse_string(m.disc_cue_path)) return std::nullopt; }
        else if (key == "disc_bin_path")        { if (!p.parse_string(m.disc_bin_path)) return std::nullopt; }
        else if (key == "disc_bin_size")        { if (!p.parse_uint64(m.disc_bin_size)) return std::nullopt; }
        else if (key == "build_dir")            { if (!p.parse_string(m.build_dir)) return std::nullopt; }
        else if (key == "runtime_exe_path")     { if (!p.parse_string(m.runtime_exe_path)) return std::nullopt; }
        else if (key == "runtime_exe_sha256")   { if (!p.parse_string(m.runtime_exe_sha256)) return std::nullopt; }
        else if (key == "runtime_exe_size")     { if (!p.parse_uint64(m.runtime_exe_size)) return std::nullopt; }
        else if (key == "game_toml_path")       { if (!p.parse_string(m.game_toml_path)) return std::nullopt; }
        else if (key == "target_abi")           { if (!p.parse_string(m.target_abi)) return std::nullopt; }
        else if (key == "compiler_version")     { if (!p.parse_string(m.compiler_version)) return std::nullopt; }
        else if (key == "bios_backend")         { if (!p.parse_string(m.bios_backend)) return std::nullopt; }
        else if (key == "built_utc_iso")        { if (!p.parse_string(m.built_utc_iso)) return std::nullopt; }
        else if (key == "smoke_verified")       { if (!p.parse_bool(bval)) return std::nullopt; m.smoke_verified = bval; }
        else {
            if (!p.skip_unknown_value()) {
                if (err) *err = "Malformed manifest JSON value for key: " + key;
                return std::nullopt;
            }
        }
    }

    if (m.schema_version != kManifestSchemaVersion || m.revision_id.empty()) {
        if (err) *err = "Unsupported or incomplete manifest schema.";
        return std::nullopt;
    }
    return m;
}

std::optional<InstallManifest> load_active_or_fallback_manifest(const HostPaths& paths,
                                                                bool* used_fallback,
                                                                std::string* err) {
    if (used_fallback) *used_fallback = false;
    auto active = read_manifest_file(paths.active_manifest_path(), err);
    if (active.has_value()) return active;
    auto fallback = read_manifest_file(paths.last_good_manifest_path(), nullptr);
    if (fallback.has_value()) {
        if (used_fallback) *used_fallback = true;
        return fallback;
    }
    return std::nullopt;
}

ManifestValidation validate_installed_manifest(const HostPaths& paths,
                                               const InstallManifest& m,
                                               const std::string& expected_cache_key,
                                               bool verify_full_disc_hash) {
    ManifestValidation v;
    if (m.schema_version != kManifestSchemaVersion) {
        v.needs_import = true;
        v.reason = "Manifest schema version mismatch.";
        return v;
    }
    if (m.disc_digest.size() != 64 || m.disc_cue_path.empty() || m.disc_bin_path.empty()) {
        v.needs_import = true;
        v.reason = "Manifest is missing verified disc paths or digest.";
        return v;
    }

    std::error_code ec;
    const fs::path import_dir = resolve_manifest_path(paths, m.import_dir);
    const fs::path disc_cue = resolve_manifest_path(paths, m.disc_cue_path);
    const fs::path disc_bin = resolve_manifest_path(paths, m.disc_bin_path);
    const fs::path build_dir = resolve_manifest_path(paths, m.build_dir);
    const fs::path runtime_exe = resolve_manifest_path(paths, m.runtime_exe_path);

    // Confinement check: only load managed files under data_root.
    if (!is_path_within(paths.imports_root, import_dir) ||
        !is_path_within(paths.imports_root, disc_cue) ||
        !is_path_within(paths.imports_root, disc_bin)) {
        v.needs_import = true;
        v.reason = "Stored disc path escapes the managed imports directory.";
        return v;
    }

    if (!fs::is_regular_file(disc_cue, ec) || !fs::is_regular_file(disc_bin, ec)) {
        v.needs_import = true;
        v.reason = "Private imported disc files are missing.";
        return v;
    }

    const uint64_t actual_bin_size = fs::file_size(disc_bin, ec);
    if (ec || m.disc_bin_size == 0 || actual_bin_size != m.disc_bin_size) {
        v.needs_import = true;
        v.reason = "Private imported disc image size does not match verified manifest.";
        return v;
    }

    if (verify_full_disc_hash) {
        std::string hash_err;
        std::string actual_disc_hash = Sha256::hash_file(disc_bin, &hash_err);
        if (actual_disc_hash.empty() || actual_disc_hash != m.disc_digest) {
            v.needs_import = true;
            v.reason = actual_disc_hash.empty()
                           ? ("Failed to hash stored disc: " + hash_err)
                           : "Stored disc image failed full SHA-256 verification.";
            return v;
        }
    }

    // Stored disc is valid! Now check the compiled private runtime and cache key.
    if (!expected_cache_key.empty() && m.cache_key != expected_cache_key) {
        v.needs_rebuild = true;
        v.reason = "Toolchain, engine, or recipe updated (cache key changed); automatic rebuild required.";
        return v;
    }

    if (m.runtime_exe_path.empty() || !is_path_within(paths.builds_root, build_dir) ||
        !is_path_within(paths.builds_root, runtime_exe)) {
        v.needs_rebuild = true;
        v.reason = "Cached runtime path is invalid or outside managed builds directory.";
        return v;
    }

    if (!fs::is_regular_file(runtime_exe, ec)) {
        v.needs_rebuild = true;
        v.reason = "Compiled private runtime executable is missing.";
        return v;
    }

    const uint64_t actual_exe_size = fs::file_size(runtime_exe, ec);
    if (ec || actual_exe_size == 0 || m.runtime_exe_size == 0 ||
        actual_exe_size != m.runtime_exe_size) {
        v.needs_rebuild = true;
        v.reason = "Compiled private runtime size mismatch (possible corruption or tampering).";
        return v;
    }

    if (m.runtime_exe_sha256.size() != 64) {
        v.needs_rebuild = true;
        v.reason = "Compiled private runtime SHA-256 digest is missing or malformed in manifest.";
        return v;
    }
    {
        std::string hash_err;
        std::string actual_exe_hash = Sha256::hash_file(runtime_exe, &hash_err);
        if (actual_exe_hash != m.runtime_exe_sha256) {
            v.needs_rebuild = true;
            v.reason = "Compiled private runtime failed SHA-256 integrity verification.";
            return v;
        }
    }

    if (m.game_toml_path.empty()) {
        v.needs_rebuild = true;
        v.reason = "Compiled runtime game.toml path is missing in manifest.";
        return v;
    }
    {
        const fs::path game_toml = resolve_manifest_path(paths, m.game_toml_path);
        if (!is_path_within(paths.builds_root, game_toml) || !fs::is_regular_file(game_toml, ec)) {
            v.needs_rebuild = true;
            v.reason = "Compiled runtime game.toml is missing or invalid.";
            return v;
        }
    }

    v.valid = true;
    v.reason = "OK";
    return v;
}

// ===========================================================================
// ExclusiveLock (Win32 named mutex + exclusive OS lockfile)
// ===========================================================================

ExclusiveLock::~ExclusiveLock() {
    release();
}

ExclusiveLock::ExclusiveLock(ExclusiveLock&& other) noexcept
    : mutex_handle_(other.mutex_handle_), file_handle_(other.file_handle_) {
    other.mutex_handle_ = nullptr;
    other.file_handle_ = nullptr;
}

ExclusiveLock& ExclusiveLock::operator=(ExclusiveLock&& other) noexcept {
    if (this != &other) {
        release();
        mutex_handle_ = other.mutex_handle_;
        file_handle_ = other.file_handle_;
        other.mutex_handle_ = nullptr;
        other.file_handle_ = nullptr;
    }
    return *this;
}

ExclusiveLock::Result ExclusiveLock::try_acquire(const fs::path& lock_file_path,
                                                 const std::string& mutex_scope_tag,
                                                 std::string* err) {
    release();

    std::error_code ec;
    fs::create_directories(lock_file_path.parent_path(), ec);

    // 1. Scoped kernel mutex hashed from normalized lock path + scope tag
    //    so concurrent tests with different --data-dir never collide, using
    //    invariant Unicode case-folding to match NTFS path equivalence.
    fs::path canon_lock = fs::weakly_canonical(lock_file_path, ec);
    if (ec) canon_lock = fs::absolute(lock_file_path, ec).lexically_normal();
    std::wstring norm_w = unicode_lower_wide(normalize_slashes_wide(canon_lock.wstring()));
    std::string key_input = mutex_scope_tag + "|" + wide_to_utf8(norm_w);
    std::string digest = Sha256::hash_string(key_input);
    std::wstring mutex_name = L"Local\\ThrillKillHost_" + utf8_to_wide(digest.substr(0, 32));

    HANDLE h_mutex = CreateMutexW(nullptr, FALSE, mutex_name.c_str());
    if (!h_mutex) {
        if (err) *err = "CreateMutexW failed: " + win32_error_text(GetLastError());
        return Result::Error;
    }
    DWORD wait_rc = WaitForSingleObject(h_mutex, 0);
    if (wait_rc == WAIT_TIMEOUT) {
        CloseHandle(h_mutex);
        return Result::AlreadyLocked;
    }
    if (wait_rc != WAIT_OBJECT_0 && wait_rc != WAIT_ABANDONED) {
        DWORD code = GetLastError();
        CloseHandle(h_mutex);
        if (err) *err = "Mutex wait failed: " + win32_error_text(code);
        return Result::Error;
    }

    // A folder copied back from a disc or a read-only share brings the mark along.
    const DWORD attrs = GetFileAttributesW(lock_file_path.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_READONLY)) {
        SetFileAttributesW(lock_file_path.c_str(), attrs & ~(DWORD)FILE_ATTRIBUTE_READONLY);
    }

    // 2. Exclusive file handle + OS byte-range lock on the lockfile.
    HANDLE h_file = CreateFileW(lock_file_path.c_str(),
                                GENERIC_READ | GENERIC_WRITE,
                                0, // Zero sharing prevents concurrent opening.
                                nullptr,
                                OPEN_ALWAYS,
                                FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_TEMPORARY,
                                nullptr);
    if (h_file == INVALID_HANDLE_VALUE) {
        DWORD code = GetLastError();
        ReleaseMutex(h_mutex);
        CloseHandle(h_mutex);
        if (code == ERROR_SHARING_VIOLATION || code == ERROR_LOCK_VIOLATION) {
            return Result::AlreadyLocked;
        }
        if (err) *err = "Cannot acquire lockfile: " + win32_error_text(code);
        return Result::Error;
    }

    OVERLAPPED ov{};
    if (!LockFileEx(h_file, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY,
                    0, MAXDWORD, MAXDWORD, &ov)) {
        DWORD code = GetLastError();
        CloseHandle(h_file);
        ReleaseMutex(h_mutex);
        CloseHandle(h_mutex);
        if (code == ERROR_LOCK_VIOLATION) {
            return Result::AlreadyLocked;
        }
        if (err) *err = "LockFileEx failed: " + win32_error_text(code);
        return Result::Error;
    }

    // Write current PID for diagnostics.
    char pid_buf[64];
    int n = std::snprintf(pid_buf, sizeof(pid_buf), "pid=%lu\n", (unsigned long)GetCurrentProcessId());
    DWORD written = 0;
    SetFilePointer(h_file, 0, nullptr, FILE_BEGIN);
    WriteFile(h_file, pid_buf, (DWORD)n, &written, nullptr);
    SetEndOfFile(h_file);

    mutex_handle_ = h_mutex;
    file_handle_ = h_file;
    return Result::Acquired;
}

void ExclusiveLock::release() {
    if (file_handle_) {
        OVERLAPPED ov{};
        UnlockFileEx(static_cast<HANDLE>(file_handle_), 0, MAXDWORD, MAXDWORD, &ov);
        CloseHandle(static_cast<HANDLE>(file_handle_));
        file_handle_ = nullptr;
    }
    if (mutex_handle_) {
        ReleaseMutex(static_cast<HANDLE>(mutex_handle_));
        CloseHandle(static_cast<HANDLE>(mutex_handle_));
        mutex_handle_ = nullptr;
    }
}

// ===========================================================================
// Free disk space check
// ===========================================================================

DiskSpaceResult check_free_disk_space(const fs::path& target_dir,
                                      const DiskSpaceEstimate& est) {
    DiskSpaceResult r;
    r.required_bytes = est.peak_scratch_bytes + est.final_game_bytes + est.safety_margin_bytes;

    // Walk up until an existing directory is found for GetDiskFreeSpaceExW.
    fs::path probe = target_dir;
    std::error_code ec;
    while (!probe.empty() && !fs::exists(probe, ec)) {
        fs::path parent = probe.parent_path();
        if (parent == probe) break;
        probe = parent;
    }
    if (probe.empty()) probe = fs::current_path(ec);

    ULARGE_INTEGER free_avail{};
    ULARGE_INTEGER total_bytes{};
    ULARGE_INTEGER total_free{};
    if (!GetDiskFreeSpaceExW(probe.c_str(), &free_avail, &total_bytes, &total_free)) {
        r.ok = false;
        r.message = "Unable to query free disk space: " + win32_error_text(GetLastError());
        return r;
    }

    r.available_bytes = free_avail.QuadPart;
    if (r.available_bytes < r.required_bytes) {
        r.ok = false;
        r.shortage_bytes = r.required_bytes - r.available_bytes;
        r.message = "Not enough free disk space. Need " + format_bytes_human(r.required_bytes) +
                    " (available: " + format_bytes_human(r.available_bytes) +
                    ", short by " + format_bytes_human(r.shortage_bytes) + ").";
    } else {
        r.ok = true;
        r.message = "Disk space OK: " + format_bytes_human(r.available_bytes) +
                    " available, " + format_bytes_human(r.required_bytes) + " estimated peak required.";
    }
    return r;
}

// ===========================================================================
// Sanitized size-limited rolling diagnostics logger
// ===========================================================================

static void add_redaction_env(std::vector<HostLogger::RedactionRule>& out,
                              const wchar_t* var, const std::string& token,
                              bool token_boundary = false) {
    wchar_t buf[32768];
    DWORD n = GetEnvironmentVariableW(var, buf, 32768);
    if (n > 0 && n < 32768) {
        std::string v = wide_to_utf8(std::wstring(buf, n));
        if (v.size() >= 3) {
            out.push_back({v, token, token_boundary});
            std::string fwd = v;
            std::replace(fwd.begin(), fwd.end(), '\\', '/');
            if (fwd != v) out.push_back({fwd, token, token_boundary});
        }
    }
}

void HostLogger::init(const HostPaths& paths) {
    std::lock_guard<std::mutex> lock(mutex_);
    logs_dir_ = paths.logs_root;
    log_path_ = paths.current_log_path();
    std::error_code ec;
    fs::create_directories(logs_dir_, ec);

    redactions_.clear();
    auto push_path = [&](const fs::path& p, const std::string& token) {
        std::string native = path_to_utf8(p);
        if (native.size() >= 3) {
            redactions_.push_back({native, token, false});
            std::string fwd = native;
            std::replace(fwd.begin(), fwd.end(), '\\', '/');
            if (fwd != native) redactions_.push_back({fwd, token, false});
        }
    };
    push_path(paths.data_root, "<DATA_DIR>");
    push_path(paths.install_dir, "<INSTALL_DIR>");
    push_path(paths.kit_dir, "<KIT_DIR>");
    add_redaction_env(redactions_, L"LOCALAPPDATA", "<LOCALAPPDATA>");
    add_redaction_env(redactions_, L"APPDATA", "<APPDATA>");
    add_redaction_env(redactions_, L"USERPROFILE", "<USER>");
    add_redaction_env(redactions_, L"TEMP", "<TEMP>");
    add_redaction_env(redactions_, L"USERNAME", "<USERNAME>", true);

    // Longest patterns first so specific paths match before shorter prefixes.
    std::sort(redactions_.begin(), redactions_.end(),
              [](const auto& a, const auto& b) { return a.needle.size() > b.needle.size(); });
}

std::string HostLogger::sanitize(const std::string& text) const {
    std::wstring wout = utf8_to_wide(text);
    if (wout.empty() && !text.empty()) {
        return text;
    }
    auto is_word_ch = [](wchar_t ch) {
        return std::iswalnum(static_cast<wint_t>(ch)) != 0 || ch == L'_';
    };
    auto boundary_ok = [&](const std::wstring& s, size_t pos, size_t len) {
        const bool left_ok = (pos == 0) || !is_word_ch(s[pos - 1]);
        const bool right_ok = (pos + len >= s.size()) || !is_word_ch(s[pos + len]);
        return left_ok && right_ok;
    };
    auto replace_ci_w = [&](std::wstring& s, const std::wstring& needle,
                            const std::wstring& repl, bool token_boundary) {
        if (needle.empty() || s.size() < needle.size()) return;
        std::wstring lower_s = unicode_lower_wide(s);
        std::wstring lower_n = unicode_lower_wide(needle);
        if (lower_s.size() == s.size() && lower_n.size() == needle.size()) {
            size_t pos = 0;
            while ((pos = lower_s.find(lower_n, pos)) != std::wstring::npos) {
                if (!token_boundary || boundary_ok(s, pos, needle.size())) {
                    s.replace(pos, needle.size(), repl);
                    lower_s.replace(pos, needle.size(), unicode_lower_wide(repl));
                    pos += repl.size();
                } else {
                    pos += 1;
                }
            }
            return;
        }
        size_t pos = 0;
        while (pos + needle.size() <= s.size()) {
            if (CompareStringOrdinal(s.data() + pos, (int)needle.size(),
                                     needle.data(), (int)needle.size(), TRUE) == CSTR_EQUAL &&
                (!token_boundary || boundary_ok(s, pos, needle.size()))) {
                s.replace(pos, needle.size(), repl);
                pos += repl.size();
            } else {
                ++pos;
            }
        }
    };
    for (const auto& rule : redactions_) {
        replace_ci_w(wout, utf8_to_wide(rule.needle), utf8_to_wide(rule.repl), rule.token_boundary);
    }
    return wide_to_utf8(wout);
}

void HostLogger::rotate_if_needed() {
    std::error_code ec;
    if (!fs::is_regular_file(log_path_, ec)) return;
    if (fs::file_size(log_path_, ec) < kMaxLogBytes || ec) return;

    for (int i = kMaxRotatedFiles; i >= 1; --i) {
        fs::path dst = logs_dir_ / path_from_utf8("host." + std::to_string(i) + ".log");
        fs::path src = (i == 1)
                           ? log_path_
                           : (logs_dir_ / path_from_utf8("host." + std::to_string(i - 1) + ".log"));
        if (i == kMaxRotatedFiles) {
            fs::remove(dst, ec);
        }
        if (fs::exists(src, ec)) {
            MoveFileExW(src.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING);
        }
    }
}

void HostLogger::log(const char* level, const char* component, const std::string& message) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (log_path_.empty()) return;
    rotate_if_needed();

    std::string line = "[" + current_utc_iso8601() + "] [" +
                       (level ? level : "INFO") + "] [" +
                       (component ? component : "host") + "] " +
                       sanitize(message) + "\n";

    HANDLE hf = CreateFileW(log_path_.c_str(), FILE_APPEND_DATA,
                            FILE_SHARE_READ | FILE_SHARE_WRITE,
                            nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(hf, line.data(), (DWORD)line.size(), &written, nullptr);
        CloseHandle(hf);
    }
}

// ===========================================================================
// Managed storage cleanup (NEVER touches profiles/)
// ===========================================================================

void cleanup_stale_staging(const HostPaths& paths, HostLogger* logger) {
    std::error_code ec;
    if (!fs::is_directory(paths.staging_root, ec)) return;
    // Only sweep staging if no build (e.g. from another profile) currently holds the build lock.
    ExclusiveLock build_lock;
    if (build_lock.try_acquire(paths.build_lock_path(), "build", nullptr) !=
        ExclusiveLock::Result::Acquired) {
        if (logger) {
            logger->log("INFO", "storage",
                        "Skipped stale staging sweep: active build lock is held by another instance.");
        }
        return;
    }
    for (const auto& entry : fs::directory_iterator(paths.staging_root, ec)) {
        if (ec) break;
        if (is_path_within(paths.staging_root, entry.path())) {
            std::error_code rm_ec;
            fs::remove_all(entry.path(), rm_ec);
            if (logger) {
                logger->log("INFO", "storage",
                            "Cleaned stale staging entry: " + path_to_utf8(entry.path().filename()));
            }
        }
    }
}

void prune_unused_builds(const HostPaths& paths,
                         const fs::path& keep_active_dir,
                         const fs::path& keep_last_good_dir,
                         HostLogger* logger) {
    std::error_code ec;
    if (!fs::is_directory(paths.builds_root, ec)) return;

    auto leaf_name_w = [](const fs::path& p) -> std::wstring {
        if (p.empty()) return {};
        const std::wstring norm = normalize_slashes_wide(p.wstring());
        return fs::path(norm).filename().wstring();
    };
    auto eq_ci_w = [](const std::wstring& a, const std::wstring& b) -> bool {
        return !b.empty() && a.size() == b.size() &&
               CompareStringOrdinal(a.data(), (int)a.size(), b.data(), (int)b.size(), TRUE) == CSTR_EQUAL;
    };

    const std::wstring keep1 = leaf_name_w(keep_active_dir);
    const std::wstring keep2 = leaf_name_w(keep_last_good_dir);

    for (const auto& entry : fs::directory_iterator(paths.builds_root, ec)) {
        if (ec) break;
        if (!entry.is_directory(ec)) continue;
        const std::wstring entry_leaf = leaf_name_w(entry.path());
        if (eq_ci_w(entry_leaf, keep1) || eq_ci_w(entry_leaf, keep2)) continue;
        const std::string name = wide_to_utf8(entry_leaf);
        if (is_path_within(paths.builds_root, entry.path()) &&
            !is_path_within(paths.profiles_root, entry.path())) {
            std::error_code rm_ec;
            fs::remove_all(entry.path(), rm_ec);
            if (logger) {
                logger->log("INFO", "storage", "Pruned obsolete build cache: " + name);
            }
        }
    }
}

// ===========================================================================
// Utilities
// ===========================================================================

std::string current_utc_iso8601() {
    SYSTEMTIME st{};
    GetSystemTime(&st);
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%04u-%02u-%02uT%02u:%02u:%02uZ",
                  (unsigned)st.wYear, (unsigned)st.wMonth, (unsigned)st.wDay,
                  (unsigned)st.wHour, (unsigned)st.wMinute, (unsigned)st.wSecond);
    return buf;
}

std::string random_hex_id(size_t num_bytes) {
    if (num_bytes == 0) return {};
    static const char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(num_bytes * 2);
    while (out.size() < num_bytes * 2) {
        GUID g{};
        if (FAILED(CoCreateGuid(&g))) {
            LARGE_INTEGER qpc{};
            QueryPerformanceCounter(&qpc);
            uint64_t mix = (uint64_t)qpc.QuadPart ^ ((uint64_t)GetCurrentProcessId() << 32) ^
                           (uint64_t)GetTickCount64();
            std::memcpy(&g, &mix, sizeof(mix));
        }
        const auto* bytes = reinterpret_cast<const uint8_t*>(&g);
        for (size_t i = 0; i < sizeof(g) && out.size() < num_bytes * 2; ++i) {
            out.push_back(kHex[(bytes[i] >> 4) & 0xf]);
            out.push_back(kHex[bytes[i] & 0xf]);
        }
    }
    return out;
}

std::string format_bytes_human(uint64_t bytes) {
    char buf[64];
    constexpr double kKiB = 1024.0;
    constexpr double kMiB = 1024.0 * 1024.0;
    constexpr double kGiB = 1024.0 * 1024.0 * 1024.0;
    if (bytes >= (uint64_t)kGiB) {
        std::snprintf(buf, sizeof(buf), "%.2f GiB", (double)bytes / kGiB);
    } else if (bytes >= (uint64_t)kMiB) {
        std::snprintf(buf, sizeof(buf), "%.1f MiB", (double)bytes / kMiB);
    } else if (bytes >= (uint64_t)kKiB) {
        std::snprintf(buf, sizeof(buf), "%.1f KiB", (double)bytes / kKiB);
    } else {
        std::snprintf(buf, sizeof(buf), "%llu B", (unsigned long long)bytes);
    }
    return buf;
}

} // namespace tk::host

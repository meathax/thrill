#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace tk::host {

inline constexpr const char* kDefaultRevisionId = "tk-us-19981013-uncensored";
inline constexpr const char* kDefaultProfileName = "default";
inline constexpr const char* kDefaultTargetAbi = "win64-x86_64-ucrt-abi1";
inline constexpr int kManifestSchemaVersion = 1;

// ---------------------------------------------------------------------------
// UTF-8 / UTF-16 Windows path helpers
// ---------------------------------------------------------------------------
std::wstring utf8_to_wide(const std::string& utf8);
std::string wide_to_utf8(const std::wstring& wide);
std::filesystem::path path_from_utf8(const std::string& utf8);
std::string path_to_utf8(const std::filesystem::path& p);
std::string path_to_forward_utf8(const std::filesystem::path& p);

// Returns the directory containing the currently running ThrillKill.exe.
std::filesystem::path get_executable_dir();

// Returns true if an opt-in portable.txt marker file exists right next to ThrillKill.exe.
bool is_portable_mode_enabled();

// The data folder RecompLauncher gives the game (RECOMPLAUNCHER_DATA), empty without it.
std::filesystem::path launcher_data_dir();

// override_data_dir, else launcher_data_dir(), else <exe_dir>\data when portable.txt exists
// beside ThrillKill.exe, else %LOCALAPPDATA%\ThrillKill.
std::filesystem::path resolve_data_root(const std::string& override_data_dir = "");

// Checks that child resolves strictly within parent (no traversal / escape).
bool is_path_within(const std::filesystem::path& parent, const std::filesystem::path& child);

// Converts a managed path under paths.data_root into a portable forward-slash relative path
// (for active_manifest.json / last_good_manifest.json so portable ready/ folders can move freely).
std::string to_manifest_portable_path(const struct HostPaths& paths,
                                      const std::filesystem::path& target);

// Resolves a manifest path field (portable relative path under paths.data_root, or legacy absolute path).
std::filesystem::path resolve_manifest_path(const struct HostPaths& paths,
                                            const std::string& raw_path);

// ---------------------------------------------------------------------------
// Standalone SHA-256 (RFC 6234, zero external dependencies)
// ---------------------------------------------------------------------------
class Sha256 {
public:
    Sha256();
    void update(const void* data, size_t len);
    void update(const std::string& s);
    void update_field(const std::string& key, const std::string& value);
    void finalize(uint8_t out[32]);
    std::string final_hex();

    static std::string hash_bytes(const void* data, size_t len);
    static std::string hash_string(const std::string& s);
    static std::string hash_file(const std::filesystem::path& p, std::string* err = nullptr);
    static std::string hash_directory_tree(const std::filesystem::path& root, std::string* err = nullptr);

private:
    void transform(const uint8_t block[64]);
    uint32_t state_[8];
    uint64_t bit_count_;
    uint8_t buffer_[64];
    size_t buffer_len_;
};

// ---------------------------------------------------------------------------
// Managed directory layout under %LOCALAPPDATA%\ThrillKill\ (or --data-dir)
// ---------------------------------------------------------------------------
struct HostPaths {
    std::filesystem::path install_dir;   // Read-only install directory (beside ThrillKill.exe)
    std::filesystem::path kit_dir;       // Local compiler/runtime kit directory
    std::filesystem::path data_root;     // %LOCALAPPDATA%\ThrillKill (or --data-dir)
    std::filesystem::path imports_root;  // data_root\imports
    std::filesystem::path builds_root;   // data_root\builds
    std::filesystem::path profiles_root; // data_root\profiles
    std::filesystem::path staging_root;  // data_root\staging
    std::filesystem::path logs_root;     // data_root\logs

    std::string profile_name = kDefaultProfileName;
    bool portable_mode = false;          // True when resolved via portable.txt beside ThrillKill.exe

    static HostPaths create(const std::string& override_data_dir = "",
                            const std::string& override_kit_dir = "",
                            const std::string& profile = kDefaultProfileName);

    bool ensure_base_directories(std::string* err = nullptr) const;

    std::filesystem::path profile_dir() const;
    std::filesystem::path settings_path() const;
    std::filesystem::path memcards_dir() const;
    std::filesystem::path saves_dir() const;

    std::filesystem::path import_dir(const std::string& revision_id,
                                     const std::string& disc_digest) const;
    std::filesystem::path build_dir(const std::string& cache_key) const;
    std::filesystem::path create_staging_dir(std::string* err = nullptr) const;

    std::filesystem::path active_manifest_path() const;
    std::filesystem::path last_good_manifest_path() const;
    std::filesystem::path profile_lock_path() const;
    std::filesystem::path build_lock_path() const;
    std::filesystem::path current_log_path() const;
};

// ---------------------------------------------------------------------------
// Cache Key computation (excludes runtime-only settings like resolution/volume)
// ---------------------------------------------------------------------------
struct CacheKeyInputs {
    std::string revision_id = kDefaultRevisionId;
    std::string disc_digest;          // Normalized raw disc SHA-256
    std::string toc_fingerprint;      // PSXRecomp TOC fingerprint
    std::string profile_version = "1";
    std::string engine_revision;      // Pinned psxrecomp revision / kit digest
    std::string ui_revision;          // Pinned UI/host revision
    std::string hook_revision;        // Hash of title hooks / patches
    std::string compiler_version;     // First line of clang --version + binary hash
    std::string compiler_flags;       // Exact codegen/compile flags
    std::string seed_recipe_hash;     // Hash of seeds/
    std::string overlay_recipe_hash;  // Hash of aot/overlays.json or overlay recipes
    std::string bios_backend = "OpenBIOS";
    std::string target_abi = kDefaultTargetAbi;
    std::string codegen_options;      // Strict mode, static overlays, etc.
};

std::string compute_cache_key(const CacheKeyInputs& in);

// ---------------------------------------------------------------------------
// Active / Last-Good Manifest (atomic same-volume swap)
// ---------------------------------------------------------------------------
struct InstallManifest {
    int schema_version = kManifestSchemaVersion;
    std::string revision_id;
    std::string disc_digest;
    std::string toc_fingerprint;
    std::string cache_key;
    std::string disc_layout;          // "single_bin" | "split_bin" | "chd"
    std::string import_dir;           // UTF-8 path under imports_root
    std::string disc_cue_path;        // UTF-8 path to normalized .cue (or .chd)
    std::string disc_bin_path;        // UTF-8 path to primary data .bin (or .chd)
    uint64_t disc_bin_size = 0;
    std::string build_dir;            // UTF-8 path under builds_root
    std::string runtime_exe_path;     // UTF-8 path to ThrillKillRuntime.exe
    std::string runtime_exe_sha256;   // SHA-256 of compiled runtime binary
    uint64_t runtime_exe_size = 0;
    std::string game_toml_path;       // UTF-8 path to runtime game.toml
    std::string target_abi;
    std::string compiler_version;
    std::string bios_backend;
    std::string built_utc_iso;
    bool smoke_verified = false;
};

struct ManifestValidation {
    bool valid = false;
    bool needs_rebuild = false;  // Stored disc is good, but cache key/runtime changed or tampered
    bool needs_import = false;   // No valid stored disc import
    std::string reason;
};

bool write_manifest_atomic(const HostPaths& paths, const InstallManifest& manifest,
                           std::string* err = nullptr);
std::optional<InstallManifest> read_manifest_file(const std::filesystem::path& file_path,
                                                  std::string* err = nullptr);
std::optional<InstallManifest> load_active_or_fallback_manifest(const HostPaths& paths,
                                                                bool* used_fallback = nullptr,
                                                                std::string* err = nullptr);

// Validates manifest paths, managed directory confinement, runtime EXE integrity
// (and optionally full 597 MiB disc digest when verify_full_disc_hash is true).
ManifestValidation validate_installed_manifest(const HostPaths& paths,
                                               const InstallManifest& m,
                                               const std::string& expected_cache_key,
                                               bool verify_full_disc_hash = false);

// ---------------------------------------------------------------------------
// Exclusive per-profile / build lock (Win32 named mutex + exclusive lockfile)
// ---------------------------------------------------------------------------
class ExclusiveLock {
public:
    ExclusiveLock() = default;
    ~ExclusiveLock();
    ExclusiveLock(const ExclusiveLock&) = delete;
    ExclusiveLock& operator=(const ExclusiveLock&) = delete;
    ExclusiveLock(ExclusiveLock&& other) noexcept;
    ExclusiveLock& operator=(ExclusiveLock&& other) noexcept;

    enum class Result {
        Acquired,
        AlreadyLocked,
        Error
    };

    Result try_acquire(const std::filesystem::path& lock_file_path,
                       const std::string& mutex_scope_tag,
                       std::string* err = nullptr);
    void release();

private:
    void* mutex_handle_ = nullptr;
    void* file_handle_ = nullptr;
};

// ---------------------------------------------------------------------------
// Free disk space check (GetDiskFreeSpaceExW)
// ---------------------------------------------------------------------------
struct DiskSpaceEstimate {
    uint64_t peak_scratch_bytes = 0;
    uint64_t final_game_bytes = 0;
    uint64_t safety_margin_bytes = 512ULL * 1024ULL * 1024ULL;
};

struct DiskSpaceResult {
    bool ok = false;
    uint64_t available_bytes = 0;
    uint64_t required_bytes = 0;
    uint64_t shortage_bytes = 0;
    std::string message;
};

DiskSpaceResult check_free_disk_space(const std::filesystem::path& target_dir,
                                      const DiskSpaceEstimate& est);

// ---------------------------------------------------------------------------
// Sanitized size-limited rolling diagnostics logger
// ---------------------------------------------------------------------------
class HostLogger {
public:
    struct RedactionRule {
        std::string needle;
        std::string repl;
        bool token_boundary = false;
    };
    static constexpr size_t kMaxLogBytes = 512 * 1024;
    static constexpr int kMaxRotatedFiles = 4;

    HostLogger() = default;
    void init(const HostPaths& paths);
    void log(const char* level, const char* component, const std::string& message);
    std::string sanitize(const std::string& text) const;
    std::filesystem::path log_path() const { return log_path_; }

private:
    void rotate_if_needed();
    std::filesystem::path logs_dir_;
    std::filesystem::path log_path_;
    std::vector<RedactionRule> redactions_;
    mutable std::mutex mutex_;
};

// ---------------------------------------------------------------------------
// Managed storage cleanup (NEVER touches profiles/)
// ---------------------------------------------------------------------------
void cleanup_stale_staging(const HostPaths& paths, HostLogger* logger = nullptr);
void prune_unused_builds(const HostPaths& paths,
                         const std::filesystem::path& keep_active_dir,
                         const std::filesystem::path& keep_last_good_dir,
                         HostLogger* logger = nullptr);

// Utility: UTC ISO-8601 timestamp & random hex token
std::string current_utc_iso8601();
std::string random_hex_id(size_t num_bytes = 8);
std::string format_bytes_human(uint64_t bytes);

} // namespace tk::host

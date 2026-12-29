#pragma once

#include "tk_host_paths.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace tk::host {

enum class BuildStage {
    Idle = 0,
    CheckingDisk,
    VerifyingTracks,
    PreparingDisc,
    ExtractingExecutables,
    GeneratingCode,
    CompilingUnits,
    LinkingRuntime,
    SmokeCheck,
    Committing,
    Completed,
    Cancelled,
    Failed
};

const char* build_stage_name(BuildStage stage);

struct BuildProgress {
    BuildStage stage = BuildStage::Idle;
    int current_track = 0;
    int total_tracks = 14;
    int units_done = 0;
    int units_total = 0;          // 0 => unknown/indeterminate (show spinner)
    float stage_fraction = -1.0f; // < 0 => indeterminate spinner
    std::string headline;
    std::string detail;
    BuildStage failed_stage = BuildStage::Idle;
    std::string error_stage;
    std::string error_file;
    std::string error_message;
    bool running = false;
    bool cancelled = false;
    bool succeeded = false;
    bool input_refused = false;   // the player's disc image is not one this game takes
    uint64_t required_disk_bytes = 0;
    uint64_t available_disk_bytes = 0;
    InstallManifest result_manifest;
};

struct KitProbeResult {
    std::filesystem::path kit_root;
    std::filesystem::path kit_manifest_json;
    std::filesystem::path psxrecomp_game_exe;
    std::filesystem::path libchdr_dll;
    std::filesystem::path clang_exe;
    std::filesystem::path clangxx_exe;
    std::filesystem::path lld_exe;
    std::filesystem::path bios_profile_toml;
    std::filesystem::path openbios_bin;
    std::filesystem::path openbios_license;
    std::filesystem::path controller_db;
    std::filesystem::path assets_dir;
    std::filesystem::path assets_shaders_dir;
    std::filesystem::path mods_bundled_dir;
    std::filesystem::path prompt_regions_json;
    std::filesystem::path remaster_pack_dir;
    std::filesystem::path disc_allowlist_json;
    std::filesystem::path runtime_include_dir;
    std::filesystem::path runtime_lib_dir;
    std::filesystem::path runtime_link_rsp_template;
    std::filesystem::path seeds_dir;
    std::filesystem::path aot_dir;
    std::filesystem::path overlays_json;
    std::filesystem::path title_hooks_dir;
    std::filesystem::path game_toml_template;
    std::filesystem::path prebuilt_runtime_lib;
    std::filesystem::path prebuilt_title_hooks_lib;
    std::filesystem::path prebuilt_openbios_lib;
    std::filesystem::path prebuilt_openbios_full_obj;
    std::filesystem::path prebuilt_openbios_dispatch_obj;
    std::filesystem::path prebuilt_res_obj;
    std::filesystem::path prebuilt_sdl3_lib;
    std::filesystem::path prebuilt_zlib_lib;

    std::vector<std::string> contract_defines;

    std::string compiler_version_line;
    std::string compiler_binary_hash;
    std::string psxrecomp_game_hash;
    std::string seeds_hash;
    std::string overlays_hash;
    std::string hooks_hash;
    std::string engine_revision;
    std::string ui_revision;

    bool can_verify_and_prepare = false;
    bool can_generate_c = false;
    bool can_compile_c = false;
    bool can_link_runtime = false;
    std::string missing_summary;
};

struct BuildJobRequest {
    enum class Mode {
        ImportAndBuild = 0,
        RebuildFromStored,
        VerifyInputOnly,
        VerifyInstalledOnly
    };

    Mode mode = Mode::ImportAndBuild;
    std::filesystem::path input_path;   // CHD or CUE (for ImportAndBuild / VerifyInputOnly)
    bool skip_smoke_check = false;
    int max_jobs = 0;                   // 0 => auto (CPU cores & available RAM)
};

// Launches the private compiled ThrillKillRuntime.exe synchronously (host waits until exit).
// Caller MUST release SDL audio/gamepad/video devices before invoking this.
struct RuntimeLaunchRequest {
    HostPaths paths;
    InstallManifest manifest;
    bool safe_start = false;
    std::string renderer_name;          // "opengl", "software", "vulkan", or empty for default
};

struct RuntimeLaunchResult {
    bool launched = false;
    uint32_t exit_code = 0;
    bool refused = false;               // error_message is the game's own reason for not starting
    std::string error_message;
};

RuntimeLaunchResult launch_private_runtime(const RuntimeLaunchRequest& req,
                                           HostLogger* logger = nullptr);

// Background offline local build & verification worker driven by Windows Job Object
// (JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE) with CREATE_NO_WINDOW and explicit CreateProcessW.
class BuildWorker {
public:
    BuildWorker();
    ~BuildWorker();

    BuildWorker(const BuildWorker&) = delete;
    BuildWorker& operator=(const BuildWorker&) = delete;

    static unsigned compute_parallel_jobs(int user_cap = 0);
    static KitProbeResult probe_kit(const HostPaths& paths, HostLogger* logger = nullptr);
    static CacheKeyInputs build_cache_key_inputs(const KitProbeResult& kit,
                                                 const std::string& revision_id,
                                                 const std::string& disc_digest,
                                                 const std::string& toc_fingerprint);
    // The key an up-to-date installation has; empty when this kit cannot tell.
    static std::string expected_cache_key(const KitProbeResult& kit,
                                          const std::string& revision_id,
                                          const std::string& disc_digest,
                                          const std::string& toc_fingerprint);

    bool start(const HostPaths& paths, const BuildJobRequest& req, HostLogger* logger = nullptr);
    void request_cancel();
    void join();
    bool is_running() const { return running_.load(std::memory_order_acquire); }
    BuildProgress snapshot() const;

    // Synchronous entry for headless / CLI automation (--import, --verify-only, --rebuild).
    bool run_sync(const HostPaths& paths,
                  const BuildJobRequest& req,
                  HostLogger* logger = nullptr,
                  BuildProgress* out_final = nullptr);

private:
    struct ProcessResult {
        bool started = false;
        bool cancelled = false;
        uint32_t exit_code = 0;
        std::string output;
        std::string launch_error;
    };

    void worker_main(HostPaths paths, BuildJobRequest req, HostLogger* logger);
    bool create_job_object(std::string* err);
    void terminate_and_close_job();

    ProcessResult run_process(const std::filesystem::path& exe_path,
                              const std::vector<std::string>& args,
                              const std::filesystem::path& working_dir,
                              uint32_t timeout_ms = 0,
                              bool low_priority = true,
                              bool isolate_env = false,
                              const std::vector<std::filesystem::path>& extra_path_dirs = {});

    void update_progress(BuildStage stage,
                         const std::string& headline,
                         const std::string& detail = "",
                         float fraction = -1.0f);
    void update_tracks(int current_track, int total_tracks, const std::string& detail = "");
    void update_units(int done, int total, const std::string& detail = "");
    void fail(BuildStage stage,
              const std::string& file,
              const std::string& message,
              HostLogger* logger);

    mutable std::mutex progress_mutex_;
    BuildProgress progress_;

    mutable std::mutex job_mutex_;
    void* job_handle_ = nullptr;

    std::atomic<bool> running_{false};
    std::atomic<bool> cancel_requested_{false};
    std::thread worker_thread_;
};

} // namespace tk::host

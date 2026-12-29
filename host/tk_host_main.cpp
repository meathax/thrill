#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "tk_build_worker.h"
#include "tk_host_paths.h"
#include "tk_import_ui.h"
#include "../src/ui/tk_settings.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <windows.h>
#include <objbase.h>
#include <shellapi.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

namespace tk::host {

namespace {

struct CliOptions {
    std::string data_dir;
    std::string kit_dir;
    std::string profile = kDefaultProfileName;
    std::string import_path;
    std::string renderer;
    bool prepare = false;
    bool no_launch = false;
    bool verify_only = false;
    bool rebuild = false;
    bool safe_start = false;
    bool headless = false;
    bool force_gui = false;
    bool show_help = false;
    std::string parse_error;
};

std::string normalize_renderer_name(std::string raw) {
    for (char& c : raw) {
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    }
    if (raw == "vulkan" || raw == "opengl" || raw == "software") {
        return raw;
    }
    return {};
}

std::string resolve_renderer_override(const CliOptions& cli) {
    if (cli.safe_start) return "opengl";
    if (!cli.renderer.empty()) {
        return normalize_renderer_name(cli.renderer);
    }
    wchar_t buf[64]{};
    DWORD n = GetEnvironmentVariableW(L"TK_RENDERER", buf, (DWORD)(sizeof(buf) / sizeof(buf[0])));
    if (n > 0 && n < (DWORD)(sizeof(buf) / sizeof(buf[0]))) {
        return normalize_renderer_name(wide_to_utf8(std::wstring(buf, n)));
    }
    return {};
}

std::vector<std::string> get_utf8_argv(int fallback_argc, char** fallback_argv) {
    std::vector<std::string> out;
    int wargc = 0;
    LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
    if (wargv && wargc > 0) {
        out.reserve((size_t)wargc);
        for (int i = 0; i < wargc; ++i) {
            out.push_back(wide_to_utf8(wargv[i]));
        }
        LocalFree(wargv);
        return out;
    }
    for (int i = 0; i < fallback_argc; ++i) {
        out.emplace_back(fallback_argv[i] ? fallback_argv[i] : "");
    }
    return out;
}

bool is_disc_image_name(const std::string& name) {
    if (name.size() < 5 || name[0] == '-') return false;
    std::string end = name.substr(name.size() - 4);
    for (char& c : end) {
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    }
    return end == ".cue" || end == ".chd";
}

// Windows' own setting and this program's manifest together.
bool long_paths_enabled() {
    using Ask = BOOLEAN(NTAPI*)();
    const HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    const FARPROC at = nt ? GetProcAddress(nt, "RtlAreLongPathsEnabled") : nullptr;
    Ask ask = nullptr;
    static_assert(sizeof(ask) == sizeof(at), "function pointers");
    std::memcpy(&ask, &at, sizeof(ask));
    return ask && ask();
}

CliOptions parse_cli(const std::vector<std::string>& args) {
    CliOptions o;
    for (size_t i = 1; i < args.size(); ++i) {
        const std::string& a = args[i];
        auto need_val = [&](const char* flag, std::string& dst) -> bool {
            if (i + 1 >= args.size()) {
                o.parse_error = std::string("Missing value for ") + flag;
                return false;
            }
            dst = args[++i];
            return true;
        };

        if (a == "--help" || a == "-h") {
            o.show_help = true;
        } else if (a == "--data-dir") {
            if (!need_val("--data-dir", o.data_dir)) break;
        } else if (a == "--kit-dir") {
            if (!need_val("--kit-dir", o.kit_dir)) break;
        } else if (a == "--profile") {
            if (!need_val("--profile", o.profile)) break;
        } else if (a == "--import") {
            if (!need_val("--import", o.import_path)) break;
        } else if (a.rfind("--import=", 0) == 0) {
            o.import_path = a.substr(9);
        } else if (a == "--prepare") {
            o.prepare = o.headless = o.no_launch = true;
        } else if (a == "--renderer") {
            if (!need_val("--renderer", o.renderer)) break;
            std::string norm = normalize_renderer_name(o.renderer);
            if (norm.empty() && o.renderer != "auto" && o.renderer != "AUTO") {
                o.parse_error = "Invalid value for --renderer (expected vulkan, opengl, software, or auto): " + o.renderer;
                break;
            }
            o.renderer = norm;
        } else if (a == "--no-launch") {
            o.no_launch = true;
        } else if (a == "--verify-only") {
            o.verify_only = true;
            if (i + 1 < args.size() && !args[i + 1].empty() && args[i + 1][0] != '-' &&
                o.import_path.empty()) {
                o.import_path = args[++i];
            }
        } else if (a == "--rebuild") {
            o.rebuild = true;
        } else if (a == "--safe-start") {
            o.safe_start = true;
        } else if (a == "--headless") {
            o.headless = true;
        } else if (a == "--gui") {
            o.force_gui = true;
        } else if (o.import_path.empty() && is_disc_image_name(a)) {
            o.import_path = a;      // a disc image dropped on the program
        } else {
            o.parse_error = "Unknown argument: " + a;
            break;
        }
    }
    // The rest was not read: an automated call must still get no message box.
    if (!o.parse_error.empty()) {
        for (const std::string& a : args) {
            o.headless |= a == "--headless" || a == "--prepare";
            o.no_launch |= a == "--no-launch";
            o.verify_only |= a == "--verify-only";
        }
    }
    return o;
}

void print_usage() {
    std::fprintf(stdout,
        "Thrill Kill Standalone PC Host & Local Importer\n"
        "Usage: ThrillKill.exe [options]\n\n"
        "Options:\n"
        "  --data-dir <dir>   Override managed user data directory (default: RECOMPLAUNCHER_DATA when set, <exe_dir>\\data with portable.txt, or %%LOCALAPPDATA%%\\ThrillKill)\n"
        "  --kit-dir <dir>    Override offline compiler/runtime kit directory\n"
        "  --profile <name>   Select player profile (default: default)\n"
        "  --import <path>    Import and compile from the given .chd or .cue disc image\n"
        "  --prepare          Set the game up without a window for a launcher: prints progress lines, builds only what is not up to date\n"
        "  --renderer <name>  Select runtime renderer backend (vulkan, opengl, software, or auto)\n"
        "  --verify-only [p]  Verify the given disc path/--import disc (or existing install) without writing/launching\n"
        "  --rebuild          Rebuild private runtime from stored verified disc image\n"
        "  --no-launch        Do not launch ThrillKillRuntime.exe after validation/build\n"
        "  --safe-start       Reset display/renderer settings to safe defaults (preserves saves/controls)\n"
        "  --headless         Run CLI operations without creating any UI window\n"
        "  --gui              Show the import window even when --no-launch is specified\n"
        "  --help, -h         Show this help text\n");
}

// Where a stage lies in the whole setup, 0 to 1. Compiling takes most of the time.
double setup_fraction(const BuildProgress& p) {
    double from = 0.0, to = 0.0;
    switch (p.stage) {
        case BuildStage::VerifyingTracks:       from = 0.01; to = 0.03; break;
        case BuildStage::PreparingDisc:         from = 0.03; to = 0.10; break;
        case BuildStage::ExtractingExecutables: from = 0.10; to = 0.11; break;
        case BuildStage::GeneratingCode:        from = 0.11; to = 0.20; break;
        case BuildStage::CompilingUnits:        from = 0.20; to = 0.92; break;
        case BuildStage::LinkingRuntime:        from = to = 0.92; break;
        case BuildStage::SmokeCheck:            from = to = 0.96; break;
        case BuildStage::Committing:            from = to = 0.98; break;
        case BuildStage::Completed:             from = to = 1.0; break;
        default: break;
    }
    return p.stage_fraction > 0.0f ? from + (to - from) * p.stage_fraction : from;
}

BuildProgress build_with_progress(const HostPaths& paths, const BuildJobRequest& req, HostLogger& logger) {
    BuildWorker worker;
    worker.start(paths, req, &logger);
    std::string last;
    double shown = 0.0;
    while (worker.is_running()) {
        const BuildProgress p = worker.snapshot();
        shown = std::max(shown, setup_fraction(p));
        char number[16];
        std::snprintf(number, sizeof(number), "%.2f", shown);
        const std::string line = std::string("progress ") + number + " " + p.headline;
        if (p.running && !p.headline.empty() && line != last) {
            std::fprintf(stdout, "%s\n", line.c_str());
            std::fflush(stdout);
            last = line;
        }
        SDL_Delay(200);
    }
    worker.join();
    return worker.snapshot();
}

// The setup step of a launcher (recomplauncher.json). It runs again after every release, so what is
// up to date stays, and the disc kept in the data folder is used before the player's own copy.
int run_prepare(const HostPaths& paths, const CliOptions& cli, const TkSettings& settings, HostLogger& logger) {
    // A launcher edits single lines of this file, and the game reads only a complete one.
    std::error_code ec;
    if (!std::filesystem::exists(paths.settings_path(), ec) &&
        !tk_settings_save(path_to_utf8(paths.settings_path()).c_str(), &settings, nullptr)) {
        logger.log("WARN", "settings", "Could not write the first settings file.");
    }

    bool stored_disc = false;
    if (const auto manifest = load_active_or_fallback_manifest(paths)) {
        const std::string key = BuildWorker::expected_cache_key(
            BuildWorker::probe_kit(paths, &logger), manifest->revision_id, manifest->disc_digest, manifest->toc_fingerprint);
        const ManifestValidation mv = validate_installed_manifest(paths, *manifest, key, false);
        if (mv.valid && !key.empty()) {
            std::fprintf(stdout, "progress 1 Already built\n");
            return 0;
        }
        stored_disc = !mv.needs_import;
    }

    BuildProgress fin;
    if (stored_disc) {
        BuildJobRequest req;
        req.mode = BuildJobRequest::Mode::RebuildFromStored;
        fin = build_with_progress(paths, req, logger);
        stored_disc = fin.succeeded || fin.failed_stage != BuildStage::VerifyingTracks;   // else the kept disc is damaged
    }
    if (!stored_disc) {
        if (cli.import_path.empty()) {
            std::fprintf(stderr, "Choose your disc image of Thrill Kill (USA, SLUS-00752) again: no usable copy of it is kept here.\n");
            return 1;
        }
        BuildJobRequest req;
        req.mode = BuildJobRequest::Mode::ImportAndBuild;
        req.input_path = path_from_utf8(cli.import_path);
        fin = build_with_progress(paths, req, logger);
    }
    if (fin.succeeded) {
        std::fprintf(stdout, "progress 1 Ready to play\n");
        return 0;
    }
    std::string why = fin.error_message.empty() ? "The setup was stopped." : fin.error_message;
    for (char& c : why) {
        if (c == '\n' || c == '\r') c = ' ';
    }
    if (fin.input_refused) std::fprintf(stdout, "wrong-input game %s\n", why.c_str());
    else std::fprintf(stderr, "%s: %s\n", fin.error_stage.empty() ? "Setup" : fin.error_stage.c_str(), why.c_str());
    return 1;
}

} // namespace

int run_host_main(int argc, char** argv) {
    HRESULT com_hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const bool com_init = SUCCEEDED(com_hr);
    struct ComGuard {
        bool active;
        ~ComGuard() { if (active) CoUninitialize(); }
    } com_guard{com_init};

    const std::vector<std::string> args = get_utf8_argv(argc, argv);
    const CliOptions cli = parse_cli(args);

    if (cli.show_help) {
        print_usage();
        return 0;
    }
    // A program started by a double click has no console: what stops it needs a box.
    const auto show_error = [&cli](const std::string& msg) {
        std::fprintf(stderr, "ThrillKill: %s\n", msg.c_str());
        if (!cli.headless && !cli.no_launch && !cli.verify_only) {
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Thrill Kill", msg.c_str(), nullptr);
        }
    };

    if (!cli.parse_error.empty()) {
        show_error(cli.parse_error + "\n\nTo import your disc, start the game without options or drop its .cue or .chd file on it.");
        print_usage();
        return 2;
    }

    const HostPaths paths = HostPaths::create(cli.data_dir, cli.kit_dir, cli.profile);
    const std::string writable_hint = "\n\nThrill Kill keeps your game and saves in " + path_to_utf8(paths.data_root) +
                                      " and must be allowed to write there. Move the game to a folder of your own, "
                                      "for example C:\\Games.";
    std::string dir_err;
    if (!paths.ensure_base_directories(&dir_err)) {
        show_error(dir_err + writable_hint);
        return 1;
    }
    // Windows starts no program with a longer path, whatever its long path setting says.
    // The files of a build lie deeper: up to 124 characters below the data folder. Those may be longer where Windows allows it.
    constexpr size_t kDeepestFile = 130;
    if ((paths.build_dir(std::string(32, '0')) / L"ThrillKillRuntime.exe").native().size() >= MAX_PATH ||
        (paths.data_root.native().size() + kDeepestFile >= MAX_PATH && !long_paths_enabled())) {
        show_error("The folder of the game has too long a name for Windows:\n" + path_to_utf8(paths.data_root) +
                   "\n\nMove the game to a shorter path, for example C:\\Games.");
        return 1;
    }

    // Bind TK_DATA_DIR in the host process environment so child runtime launches
    // always resolve native PC saves ($TK_DATA_DIR/saves/slot1.tksave), widescreen
    // menu wings ($TK_DATA_DIR/assets/widescreen_menus/*_wings.png), and settings
    // portably inside paths.data_root (never leaking to %LOCALAPPDATA% in portable mode).
    SetEnvironmentVariableW(L"TK_DATA_DIR", paths.data_root.wstring().c_str());

    // Under RecompLauncher the runtime's disc cache stays in the game's folder too, not in %LOCALAPPDATA%.
    if (!launcher_data_dir().empty()) {
        SetEnvironmentVariableW(L"PSX_RESIDENT_CACHE", (paths.data_root / L"cache").c_str());
    }

    HostLogger logger;
    logger.init(paths);
    logger.log("INFO", "host",
               "ThrillKill host started (profile=" + paths.profile_name +
                   ", portable=" + (paths.portable_mode ? "1" : "0") +
                   ", safe_start=" + (cli.safe_start ? "1" : "0") + ")");

    // Exclusive per-profile lock prevents double launch and competing builds.
    ExclusiveLock profile_lock;
    std::string lock_err;
    auto lock_rc = profile_lock.try_acquire(paths.profile_lock_path(), "profile", &lock_err);
    if (lock_rc == ExclusiveLock::Result::AlreadyLocked) {
        const std::string msg =
            "Thrill Kill is already running for this profile. Close the active window before launching again.";
        logger.log("WARN", "host", msg);
        std::fprintf(stderr, "ThrillKill: %s\n", msg.c_str());
        if (!cli.headless && !cli.no_launch && !cli.verify_only) {
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "Thrill Kill", msg.c_str(), nullptr);
        }
        return 3;
    }
    if (lock_rc == ExclusiveLock::Result::Error) {
        logger.log("ERROR", "host", "Lock failure: " + lock_err);
        show_error(lock_err + writable_hint);
        return 1;
    }

    cleanup_stale_staging(paths, &logger);

    // Load shared PC settings (auto-recovers from .bak if primary is corrupt).
    TkSettings settings{};
    TkSettingsIoResult io_res{};
    tk_settings_load(path_to_utf8(paths.settings_path()).c_str(), &settings, &io_res);
    if (io_res.recovered_from_backup) {
        logger.log("WARN", "settings",
                   std::string("Recovered settings from backup: ") + io_res.message);
    }
    if (cli.safe_start) {
        // The saved file carries the name of the profile selected with --profile.
        std::snprintf(settings.system.profile_name, sizeof(settings.system.profile_name),
                      "%s", paths.profile_name.c_str());
        tk_settings_validate(&settings);
        tk_settings_apply_safe_start(&settings);
        tk_settings_save(path_to_utf8(paths.settings_path()).c_str(), &settings, nullptr);
        logger.log("INFO", "settings", "Applied --safe-start display/renderer baseline.");
    }

    const std::string selected_renderer = resolve_renderer_override(cli);

    // -----------------------------------------------------------------------
    // Headless / Automated CLI Mode (--verify-only, --headless, or --import/--rebuild + --no-launch)
    // -----------------------------------------------------------------------
    const bool run_cli_sync =
        cli.headless ||
        cli.verify_only ||
        (!cli.force_gui && cli.no_launch && (!cli.import_path.empty() || cli.rebuild));

    if (cli.prepare) return run_prepare(paths, cli, settings, logger);

    if (run_cli_sync) {
        if (cli.verify_only) {
            BuildWorker worker;
            BuildJobRequest req;
            if (!cli.import_path.empty()) {
                req.mode = BuildJobRequest::Mode::VerifyInputOnly;
                req.input_path = path_from_utf8(cli.import_path);
            } else {
                req.mode = BuildJobRequest::Mode::VerifyInstalledOnly;
            }
            BuildProgress fin;
            bool ok = worker.run_sync(paths, req, &logger, &fin);
            if (ok) {
                std::fprintf(stdout, "VERIFY OK: %s\n", fin.detail.c_str());
                return 0;
            }
            std::fprintf(stderr, "VERIFY FAILED [%s]: %s\n",
                         fin.error_stage.c_str(), fin.error_message.c_str());
            return 1;
        }

        if (!cli.import_path.empty() || cli.rebuild) {
            BuildWorker worker;
            BuildJobRequest req;
            req.mode = cli.rebuild ? BuildJobRequest::Mode::RebuildFromStored
                                   : BuildJobRequest::Mode::ImportAndBuild;
            req.input_path = path_from_utf8(cli.import_path);

            BuildProgress fin;
            bool ok = worker.run_sync(paths, req, &logger, &fin);
            if (!ok) {
                std::fprintf(stderr, "BUILD FAILED [%s%s%s]: %s\n",
                             fin.error_stage.c_str(),
                             fin.error_file.empty() ? "" : " / ",
                             fin.error_file.c_str(),
                             fin.error_message.c_str());
                return 1;
            }
            const std::string resolved_exe =
                path_to_utf8(resolve_manifest_path(paths, fin.result_manifest.runtime_exe_path));
            std::fprintf(stdout, "BUILD OK: %s\n", resolved_exe.c_str());
            if (cli.no_launch) return 0;

            SetEnvironmentVariableW(L"TK_DATA_DIR", paths.data_root.wstring().c_str());
            RuntimeLaunchRequest lreq;
            lreq.paths = paths;
            lreq.manifest = fin.result_manifest;
            lreq.safe_start = cli.safe_start;
            lreq.renderer_name = selected_renderer;
            RuntimeLaunchResult lres = launch_private_runtime(lreq, &logger);
            return lres.launched ? (int)lres.exit_code : 1;
        }

        // Headless warm-start check
        const KitProbeResult kit = BuildWorker::probe_kit(paths, &logger);
        bool used_fallback = false;
        auto manifest = load_active_or_fallback_manifest(paths, &used_fallback);
        if (!manifest.has_value()) {
            std::fprintf(stderr, "NO_INSTALL: No active manifest found in %s\n",
                         path_to_utf8(paths.data_root).c_str());
            return 4;
        }
        const std::string expected_key = BuildWorker::expected_cache_key(
            kit, manifest->revision_id, manifest->disc_digest, manifest->toc_fingerprint);
        ManifestValidation mv = validate_installed_manifest(paths, *manifest, expected_key, false);
        if (!mv.valid) {
            std::fprintf(stderr, "INVALID_INSTALL: %s\n", mv.reason.c_str());
            if (!expected_key.empty()) std::fprintf(stderr, "Cache key of this kit: %s\n", expected_key.c_str());
            return 5;
        }
        const std::string resolved_exe =
            path_to_utf8(resolve_manifest_path(paths, manifest->runtime_exe_path));
        std::fprintf(stdout, "WARM_START_OK: %s\n", resolved_exe.c_str());
        if (cli.no_launch) return 0;

        SetEnvironmentVariableW(L"TK_DATA_DIR", paths.data_root.wstring().c_str());
        RuntimeLaunchRequest lreq;
        lreq.paths = paths;
        lreq.manifest = *manifest;
        lreq.safe_start = cli.safe_start;
        lreq.renderer_name = selected_renderer;
        RuntimeLaunchResult lres = launch_private_runtime(lreq, &logger);
        return lres.launched ? (int)lres.exit_code : 1;
    }

    // -----------------------------------------------------------------------
    // Double click: an imported game starts at once. The import window comes only when there is none.
    // -----------------------------------------------------------------------
    HostUiLaunchOptions ui_opts;
    ui_opts.paths = paths;
    ui_opts.logger = &logger;
    ui_opts.input_path = cli.import_path;
    ui_opts.rebuild = cli.rebuild;

    std::optional<InstallManifest> ready;
    if (cli.import_path.empty() && !cli.rebuild) {
        if (auto manifest = load_active_or_fallback_manifest(paths)) {
            const KitProbeResult kit = BuildWorker::probe_kit(paths, &logger);
            const std::string expected_key = BuildWorker::expected_cache_key(
                kit, manifest->revision_id, manifest->disc_digest, manifest->toc_fingerprint);
            const ManifestValidation mv = validate_installed_manifest(paths, *manifest, expected_key, false);
            if (mv.valid) {
                logger.log("INFO", "host", "Warm start validated cleanly (launching runtime).");
                ready = manifest;
            } else if (mv.needs_rebuild) {
                logger.log("INFO", "host", "Warm start needs automatic rebuild: " + mv.reason);
                ui_opts.rebuild = true;
                // An installation of an older kit may still be played: only its own files have to be right.
                if (validate_installed_manifest(paths, *manifest, "", false).valid) ui_opts.keep_playing = manifest;
            } else {
                logger.log("WARN", "host", "Warm start requires re-import: " + mv.reason);
                ui_opts.notice = "Please select your game file again: " + mv.reason;
            }
        }
    }

    for (;;) {
        if (!ready) {
            HostImportUi ui;
            const HostUiResult res = ui.run(ui_opts);
            if (res.outcome == HostUiOutcome::ExitRequested) return 0;
            if (res.outcome == HostUiOutcome::Error) {
                logger.log("ERROR", "ui", res.error_message);
                show_error(res.error_message);
                return 1;
            }
            ready = res.manifest_to_launch;
        }
        if (cli.no_launch) return 0;

        RuntimeLaunchRequest lreq;
        lreq.paths = paths;
        lreq.manifest = *ready;
        lreq.safe_start = cli.safe_start;
        lreq.renderer_name = selected_renderer;
        const RuntimeLaunchResult lres = launch_private_runtime(lreq, &logger);
        if (lres.launched && lres.exit_code == 0) return 0;

        // The game's own reason (a graphics driver, a full disk) is not cured by building it again.
        if (lres.refused) {
            show_error(lres.error_message);
            return 1;
        }
        const std::string msg = "The game closed unexpectedly: " + lres.error_message +
                                "\n\nStart it again. If this keeps happening, Repair builds the game again from your imported disc; "
                                "your settings and saves stay.";
        std::fprintf(stderr, "ThrillKill: %s\n", msg.c_str());
        const SDL_MessageBoxButtonData buttons[] = {
            { 0, 1, "Repair" },
            { SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Close" },
        };
        const SDL_MessageBoxData box{ SDL_MESSAGEBOX_ERROR, nullptr, "Thrill Kill", msg.c_str(), 2, buttons, nullptr };
        int pressed = 0;
        if (!SDL_ShowMessageBox(&box, &pressed) || pressed != 1) return 1;
        ready.reset();
        ui_opts = HostUiLaunchOptions{};
        ui_opts.paths = paths;
        ui_opts.logger = &logger;
        ui_opts.rebuild = true;
    }
}

} // namespace tk::host

int main(int argc, char** argv) {
    return tk::host::run_host_main(argc, argv);
}

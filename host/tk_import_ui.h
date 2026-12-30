#pragma once

#include "tk_build_worker.h"
#include "tk_host_paths.h"
#include "tk_launcher_art.h"
#include "../src/ui/tk_theme.h"

#include <SDL3/SDL.h>

#include <filesystem>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace tk::host {

enum class HostUiOutcome {
    ExitRequested = 0,
    LaunchRuntime,
    Error
};

struct HostUiLaunchOptions {
    HostPaths paths;
    HostLogger* logger = nullptr;
    std::string notice;                             // shown under the button: why the game has to be selected again
    std::string input_path;                         // --import: starts at once
    bool rebuild = false;                           // builds again from the stored disc: starts at once
    std::optional<InstallManifest> keep_playing;    // a whole older installation, started when that rebuild fails
};

struct HostUiResult {
    HostUiOutcome outcome = HostUiOutcome::ExitRequested;
    InstallManifest manifest_to_launch;
    std::string error_message;
};

// The only window of ThrillKill.exe, on the wall of the game's title: one button to select the disc image, then a progress bar, then the game.
// Nobody sees it again once the game is imported. Everything to set up lies in the game's own PC SETTINGS.
class HostImportUi {
public:
    HostImportUi() = default;
    ~HostImportUi();

    HostImportUi(const HostImportUi&) = delete;
    HostImportUi& operator=(const HostImportUi&) = delete;

    // Returns when the game is ready to start or the window was closed. SDL is shut down by then.
    HostUiResult run(const HostUiLaunchOptions& options);

private:
    struct PickerResult {
        bool ready = false;
        bool cancelled = false;
        bool had_error = false;
        std::string path_utf8;
        std::string error_text;
    };

    bool init_sdl_window(std::string* err);
    void shutdown_sdl();
    void apply_window_icon_win32();
    void measure_window();

    void open_picker();
    void poll_picker();
    static void SDLCALL on_file_dialog_callback(void* userdata, const char* const* filelist, int filter);

    void start(BuildJobRequest::Mode mode, const std::filesystem::path& path);
    void launch(const InstallManifest& manifest);
    void process_events();

    void render(double now_sec);
    void draw_wall(double now_sec);
    void fill_rect(TkRect r, SDL_Color c);
    void fade_rect(TkRect r, SDL_Color top, SDL_Color bottom);
    void frame_rect(TkRect r, float thickness, SDL_Color c);
    void draw_line(float y, const std::string& text, LauncherFace face, float cap, SDL_Color top, SDL_Color bottom);
    std::vector<std::string> wrap(const std::string& text, float cap) const;
    void forget_words();

    HostUiLaunchOptions opts_;
    HostUiResult result_;
    SDL_Window* window_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    SDL_Texture* wall_ = nullptr;
    SDL_Cursor* hand_ = nullptr;
    bool hand_shown_ = false;
    std::future<LauncherArt> art_loading_;
    LauncherArt art_;
    std::map<std::string, LauncherWord> words_;      // painted lines, until the window changes its size
    double wall_since_ = 0.0;
    float w_ = 960.0f, h_ = 540.0f, s_ = 1.0f, mouse_scale_ = 1.0f;
    float mouse_x_ = -1.0f, mouse_y_ = -1.0f, bar_ = 0.0f;
    double compile_start_ = 0.0;
    TkRect button_{};
    bool running_ = false, working_ = false, drop_hover_ = false, picker_open_ = false;
    std::string notice_;

    struct PickerShared {
        std::mutex mutex;
        PickerResult result;
    };

    std::shared_ptr<PickerShared> picker_shared_ = std::make_shared<PickerShared>();

    BuildWorker worker_;
    BuildProgress progress_;
};

} // namespace tk::host

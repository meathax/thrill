#pragma once

#include "tk_build_worker.h"
#include "tk_host_paths.h"
#include "../src/ui/tk_theme.h"

#include <SDL3/SDL.h>

#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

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

// The only window of ThrillKill.exe: one button to select the disc image, then a progress bar, then the game.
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
    void render_tk_monogram(float cx, float cy, float radius);
    void set_draw_color(TkColor c);
    void fill_rect(TkRect r, TkColor c);
    void stroke_rect(TkRect r, float thickness, TkColor c);
    float measure_text_width(const std::string& text, float px_size) const;
    void draw_text(float x, float y, const std::string& text, float px_size, TkColor color, float max_width = 0.0f);
    float draw_centered(float y, const std::string& text, float px_size, TkColor color);      // wraps; returns the next line's y

    HostUiLaunchOptions opts_;
    HostUiResult result_;
    SDL_Window* window_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    TkTheme theme_{};
    float w_ = 800.0f, h_ = 480.0f, s_ = 1.0f, mouse_scale_ = 1.0f;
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

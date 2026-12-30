#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "tk_import_ui.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <sstream>

namespace fs = std::filesystem;

namespace tk::host {

namespace {

// SDL reads the filters until the dialog closes.
const SDL_DialogFileFilter kDiscDialogFilters[] = {
    { "PlayStation Disc Images (*.chd;*.cue)", "chd;cue" },
};

const char* const kPickerWaits = "Windows is still opening the file window. If it does not appear, drop the disc image onto this window instead.";

constexpr SDL_Color kIvory{ 236, 228, 212, 255 }, kBone{ 190, 178, 160, 255 }, kWarn{ 255, 190, 96, 255 };
constexpr SDL_Color kHotTop{ 255, 240, 190, 255 }, kHotBottom{ 255, 142, 44, 255 };      // the chosen row of the game's menu

constexpr float kWidth = 960.0f, kHeight = 540.0f;      // the window, before the scaling of Windows

bool rect_contains(TkRect r, float x, float y) {
    return x >= r.x && x <= (r.x + r.w) && y >= r.y && y <= (r.y + r.h);
}

bool has_disc_extension(const fs::path& p) {
    std::wstring ext = p.extension().wstring();
    for (wchar_t& c : ext) c = (wchar_t)towlower(c);
    return ext == L".chd" || ext == L".cue";
}

// How far the whole import is. The shares are what the stages take on an ordinary PC; compiling is most of it.
float overall_fraction(const BuildProgress& p, double compiling_sec) {
    float from = 0.0f, to = 0.0f;
    switch (p.stage) {
        case BuildStage::Idle:
        case BuildStage::CheckingDisk:          from = 0.00f; to = 0.01f; break;
        case BuildStage::VerifyingTracks:       from = 0.01f; to = 0.12f; break;
        case BuildStage::PreparingDisc:         from = 0.12f; to = 0.18f; break;
        case BuildStage::ExtractingExecutables: from = 0.18f; to = 0.20f; break;
        case BuildStage::GeneratingCode:        from = 0.20f; to = 0.35f; break;
        case BuildStage::CompilingUnits:        from = 0.35f; to = 0.92f; break;
        case BuildStage::LinkingRuntime:        from = 0.92f; to = 0.95f; break;
        case BuildStage::SmokeCheck:            from = 0.95f; to = 0.99f; break;
        case BuildStage::Committing:
        case BuildStage::Completed:             return 1.0f;
        default:                                return 0.0f;
    }
    float part = p.stage_fraction;
    if (p.stage == BuildStage::CompilingUnits && p.units_total > 0) {
        // Most units are small and done within seconds, a few large ones take the rest of the time: the count alone would stand at the end for a minute.
        part = std::min((float)p.units_done / (float)p.units_total, 1.0f - std::exp((float)(-compiling_sec / 30.0)));
    }
    return from + (to - from) * std::clamp(part, 0.0f, 1.0f);
}

} // namespace

HostImportUi::~HostImportUi() {
    worker_.request_cancel();
    worker_.join();
    shutdown_sdl();
}

void HostImportUi::apply_window_icon_win32() {
    if (!window_) return;
    SDL_PropertiesID props = SDL_GetWindowProperties(window_);
    HWND hwnd = static_cast<HWND>(
        SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
    if (!hwnd) return;

    HINSTANCE hinst = GetModuleHandleW(nullptr);
    int big_w = GetSystemMetrics(SM_CXICON);
    int big_h = GetSystemMetrics(SM_CYICON);
    int sml_w = GetSystemMetrics(SM_CXSMICON);
    int sml_h = GetSystemMetrics(SM_CYSMICON);

    HICON h_big = static_cast<HICON>(
        LoadImageW(hinst, MAKEINTRESOURCEW(1), IMAGE_ICON, big_w, big_h, LR_DEFAULTCOLOR | LR_SHARED));
    HICON h_small = static_cast<HICON>(
        LoadImageW(hinst, MAKEINTRESOURCEW(1), IMAGE_ICON, sml_w, sml_h, LR_DEFAULTCOLOR | LR_SHARED));

    if (h_big) SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(h_big));
    if (h_small) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(h_small));
}

bool HostImportUi::init_sdl_window(std::string* err) {
    SDL_SetHint(SDL_HINT_APP_NAME, "Thrill Kill");
    // SDL swallows the click that brings a window to the front, and at times the first one after that too: the button seemed dead.
    SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        if (err) *err = std::string("SDL_Init failed: ") + SDL_GetError();
        return false;
    }
    const SDL_DisplayID disp = SDL_GetPrimaryDisplay();
    float s = SDL_GetDisplayContentScale(disp);
    if (s < 1.0f) s = 1.0f;
    SDL_Rect usable{};
    if (SDL_GetDisplayUsableBounds(disp, &usable) && usable.w > 0 && usable.h > 60) {
        s = std::min({ s, usable.w / kWidth, (usable.h - 40) / kHeight });
    }
    window_ = SDL_CreateWindow("Thrill Kill", (int)(kWidth * s), (int)(kHeight * s), SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!window_) {
        if (err) *err = std::string("SDL_CreateWindow failed: ") + SDL_GetError();
        SDL_Quit();
        return false;
    }
    apply_window_icon_win32();
    renderer_ = SDL_CreateRenderer(window_, nullptr);
    if (!renderer_) {
        if (err) *err = std::string("SDL_CreateRenderer failed: ") + SDL_GetError();
        shutdown_sdl();
        return false;
    }
    art_loading_ = std::async(std::launch::async, load_launcher_art, opts_.paths.data_root, opts_.paths.kit_dir);
    SDL_SetRenderVSync(renderer_, 1);
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
    measure_window();
    return true;
}

void HostImportUi::shutdown_sdl() {
    forget_words();
    if (wall_) SDL_DestroyTexture(wall_);
    wall_ = nullptr;
    SDL_SetCursor(SDL_GetDefaultCursor());
    if (hand_) SDL_DestroyCursor(hand_);
    hand_ = nullptr;
    if (renderer_) SDL_DestroyRenderer(renderer_);
    if (window_) SDL_DestroyWindow(window_);
    renderer_ = nullptr;
    window_ = nullptr;
    SDL_Quit();
}

void HostImportUi::measure_window() {
    int pw = (int)kWidth, ph = (int)kHeight;
    SDL_GetWindowSizeInPixels(window_, &pw, &ph);
    w_ = (float)std::max(pw, 320);
    h_ = (float)std::max(ph, 200);
    s_ = std::min(w_ / kWidth, h_ / kHeight);
    const float density = SDL_GetWindowPixelDensity(window_);
    mouse_scale_ = density > 0.0f ? density : 1.0f;
    forget_words();      // they are painted at the size of the window
}

// ===========================================================================
// Choosing the file and building
// ===========================================================================

void SDLCALL HostImportUi::on_file_dialog_callback(void* userdata,
                                                   const char* const* filelist,
                                                   int /*filter*/) {
    std::unique_ptr<std::shared_ptr<PickerShared>> holder(
        static_cast<std::shared_ptr<PickerShared>*>(userdata));
    if (!holder || !(*holder)) return;
    auto& shared = **holder;

    PickerResult r;
    r.ready = true;
    if (!filelist) {
        r.had_error = true;
        const char* err = SDL_GetError();
        r.error_text = (err && *err) ? std::string(err) : std::string("Native file picker error.");
    } else if (!filelist[0] || !filelist[0][0]) {
        r.cancelled = true;
    } else {
        // Deep-copy UTF-8 result immediately; SDL frees filelist after callback returns.
        r.path_utf8 = std::string(filelist[0]);
    }

    std::lock_guard<std::mutex> lk(shared.mutex);
    shared.result = std::move(r);
}

void HostImportUi::open_picker() {
    if (worker_.is_running()) return;
    if (picker_open_) {
        // An open file window blocks this one, so a click only gets here while Windows is still busy opening it, or stuck.
        if (opts_.logger && notice_ != kPickerWaits) opts_.logger->log("WARN", "picker", "Pressed again while the file window is still opening.");
        notice_ = kPickerWaits;
        return;
    }
    picker_open_ = true;
    if (opts_.logger) opts_.logger->log("INFO", "picker", "Opening the file window.");
    auto* state_ptr = new std::shared_ptr<PickerShared>(picker_shared_);
    SDL_ShowOpenFileDialog(&HostImportUi::on_file_dialog_callback, state_ptr, window_, kDiscDialogFilters,
                           (int)SDL_arraysize(kDiscDialogFilters), nullptr, false);
}

void HostImportUi::poll_picker() {
    PickerResult r;
    {
        std::lock_guard<std::mutex> lk(picker_shared_->mutex);
        if (!picker_shared_->result.ready) return;
        r = std::move(picker_shared_->result);
        picker_shared_->result = PickerResult{};
    }
    picker_open_ = false;
    if (notice_ == kPickerWaits) notice_.clear();
    if (r.had_error) {
        if (opts_.logger) opts_.logger->log("WARN", "picker", r.error_text);
        notice_ = "The file window did not open. Drop the disc image onto this window instead.";
    } else if (!r.cancelled) {
        start(BuildJobRequest::Mode::ImportAndBuild, path_from_utf8(r.path_utf8));
    }
}

void HostImportUi::start(BuildJobRequest::Mode mode, const fs::path& path) {
    if (worker_.is_running()) return;
    BuildJobRequest req;
    req.mode = mode;
    req.input_path = path;
    notice_.clear();
    working_ = true;
    bar_ = 0.0f;
    progress_ = BuildProgress{};
    progress_.running = true;
    worker_.start(opts_.paths, req, opts_.logger);
}

void HostImportUi::launch(const InstallManifest& manifest) {
    result_.outcome = HostUiOutcome::LaunchRuntime;
    result_.manifest_to_launch = manifest;
    running_ = false;
}

HostUiResult HostImportUi::run(const HostUiLaunchOptions& options) {
    opts_ = options;
    result_ = HostUiResult{};
    notice_ = options.notice;
    std::string err;
    if (!init_sdl_window(&err)) {
        result_.outcome = HostUiOutcome::Error;
        result_.error_message = err;
        return result_;
    }
    running_ = true;
    if (!options.input_path.empty()) start(BuildJobRequest::Mode::ImportAndBuild, path_from_utf8(options.input_path));
    else if (options.rebuild) start(BuildJobRequest::Mode::RebuildFromStored, {});

    while (running_) {
        poll_picker();
        process_events();
        if (working_ && running_) {
            progress_ = worker_.snapshot();
            if (!progress_.running) {
                working_ = false;
                if (progress_.succeeded) {
                    launch(progress_.result_manifest);
                } else if (options.keep_playing) {
                    // The rebuild for a newer kit failed, but the game of the older one is whole.
                    if (opts_.logger) opts_.logger->log("WARN", "host", "Rebuild failed, starting the installed game: " + progress_.error_message);
                    launch(*options.keep_playing);
                } else {
                    // What the check found goes to the log; a player needs to know which disc to bring.
                    if (progress_.error_message.find("Wrong Thrill Kill revision") != std::string::npos)
                        notice_ = "This is another version of Thrill Kill. Please choose the full uncensored USA version of 13 October 1998 (SLUS-00752).";
                    else if (progress_.error_message.find("CHD header") != std::string::npos)
                        notice_ = "This file is damaged or not a disc image. Please choose the .chd or .cue file of your disc.";
                    else notice_ = progress_.error_message.empty() ? "The import did not finish." : progress_.error_message;
                }
            }
        }
        if (running_) render(SDL_GetTicks() / 1000.0);
        SDL_Delay(8);
    }

    if (worker_.is_running()) {
        SDL_HideWindow(window_);      // stopping the compiler takes a moment
        worker_.request_cancel();
    }
    worker_.join();
    shutdown_sdl();
    return result_;
}

void HostImportUi::process_events() {
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        switch (ev.type) {
            case SDL_EVENT_QUIT:
                running_ = false;
                return;
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
            case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
                measure_window();
                break;
            case SDL_EVENT_DROP_BEGIN:    drop_hover_ = true; break;
            case SDL_EVENT_DROP_COMPLETE: drop_hover_ = false; break;
            case SDL_EVENT_DROP_FILE: {
                drop_hover_ = false;
                if (!ev.drop.data || working_) break;
                const fs::path file = path_from_utf8(ev.drop.data);
                if (has_disc_extension(file)) start(BuildJobRequest::Mode::ImportAndBuild, file);
                else notice_ = "That is not a disc image. Please use a .chd or .cue file.";
                break;
            }
            case SDL_EVENT_MOUSE_MOTION:
                mouse_x_ = ev.motion.x * mouse_scale_;
                mouse_y_ = ev.motion.y * mouse_scale_;
                break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
                if (ev.button.button == SDL_BUTTON_LEFT && !working_ &&
                    rect_contains(button_, ev.button.x * mouse_scale_, ev.button.y * mouse_scale_)) open_picker();
                break;
            case SDL_EVENT_KEY_DOWN:
                if (!ev.key.repeat && !working_ &&
                    (ev.key.key == SDLK_RETURN || ev.key.key == SDLK_KP_ENTER || ev.key.key == SDLK_SPACE)) open_picker();
                break;
            default: break;
        }
    }
}

// ===========================================================================
// Drawing
// ===========================================================================

void HostImportUi::fill_rect(TkRect r, SDL_Color c) {
    if (r.w <= 0.0f || r.h <= 0.0f) return;
    SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b, c.a);
    const SDL_FRect fr{ std::round(r.x), std::round(r.y), std::round(r.w), std::round(r.h) };
    SDL_RenderFillRect(renderer_, &fr);
}

void HostImportUi::fade_rect(TkRect r, SDL_Color top, SDL_Color bottom) {
    const auto f = [](SDL_Color c) { return SDL_FColor{ c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f }; };
    const SDL_Vertex v[4] = { { { r.x, r.y }, f(top), {} }, { { r.x + r.w, r.y }, f(top), {} },
                              { { r.x + r.w, r.y + r.h }, f(bottom), {} }, { { r.x, r.y + r.h }, f(bottom), {} } };
    const int order[6] = { 0, 1, 2, 0, 2, 3 };
    SDL_RenderGeometry(renderer_, nullptr, v, 4, order, 6);
}

void HostImportUi::frame_rect(TkRect r, float thickness, SDL_Color c) {
    const float t = std::max(1.0f, std::round(thickness));
    fill_rect({ r.x, r.y, r.w, t }, c);
    fill_rect({ r.x, r.y + r.h - t, r.w, t }, c);
    fill_rect({ r.x, r.y + t, t, r.h - 2.0f * t }, c);
    fill_rect({ r.x + r.w - t, r.y + t, t, r.h - 2.0f * t }, c);
}

void HostImportUi::forget_words() {
    for (auto& [key, word] : words_) if (word.texture) SDL_DestroyTexture(word.texture);
    words_.clear();
}

// One centred line; y is the top of its capitals, cap their height in the window's own units.
void HostImportUi::draw_line(float y, const std::string& text, LauncherFace face, float cap, SDL_Color top, SDL_Color bottom) {
    if (text.empty()) return;
    if (!art_.letters) {                  // a damaged kit: SDL's own small letters still tell what is wrong
        const float k = std::max(1.0f, std::round(cap * s_ / 8.0f));
        SDL_SetRenderScale(renderer_, k, k);
        SDL_SetRenderDrawColor(renderer_, top.r, top.g, top.b, 255);
        SDL_RenderDebugText(renderer_, (w_ / k - 8.0f * (float)SDL_utf8strlen(text.c_str())) * 0.5f, y * s_ / k, text.c_str());
        SDL_SetRenderScale(renderer_, 1.0f, 1.0f);
        return;
    }
    const std::string key = std::to_string((int)face) + ' ' + std::to_string(cap) + ' ' + std::to_string(top.b) + ' ' + text;
    auto at = words_.find(key);
    if (at == words_.end()) at = words_.emplace(key, paint_word(renderer_, art_.letters, face, cap * s_, text, top, bottom)).first;
    const LauncherWord& word = at->second;
    if (!word.texture) return;
    SDL_FRect to{ 0, std::round(y * s_ - word.capital), 0, 0 };
    SDL_GetTextureSize(word.texture, &to.w, &to.h);
    to.x = std::round((w_ - to.w) * 0.5f);
    SDL_RenderTexture(renderer_, word.texture, nullptr, &to);
}

std::vector<std::string> HostImportUi::wrap(const std::string& text, float cap) const {
    const float room = kWidth - 120.0f;
    const auto wide = [&](const std::string& s) {
        return (art_.letters ? measure_word(LauncherFace::Body, cap, s) : 8.0f * (float)s.size()) > room;
    };
    std::vector<std::string> lines;
    std::istringstream words(text);
    std::string word, line;
    while (words >> word) {
        if (!line.empty() && wide(line + ' ' + word)) {
            lines.push_back(line);
            line.clear();
        }
        line += (line.empty() ? "" : " ") + word;
    }
    if (!line.empty()) lines.push_back(line);
    return lines;
}

void HostImportUi::draw_wall(double now_sec) {
    fill_rect({ 0, 0, w_, h_ }, { 10, 8, 8, 255 });
    if (art_.wall && !wall_) {
        wall_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, art_.wall.w, art_.wall.h);
        if (wall_) SDL_UpdateTexture(wall_, nullptr, art_.wall.rgba.data(), art_.wall.w * 4);
        art_.wall = LauncherPicture{};
        wall_since_ = now_sec;
    }
    if (wall_) {
        const float in = std::clamp((float)(now_sec - wall_since_) / 0.35f, 0.0f, 1.0f) * (art_.wall_has_title ? 1.0f : 0.45f);
        SDL_SetTextureColorModFloat(wall_, in, in, in);
        SDL_RenderTexture(renderer_, wall_, nullptr, nullptr);
    }
    if (!art_.wall_has_title) draw_line(110.0f, "Thrill Kill", LauncherFace::Display, 84.0f, { 240, 236, 230, 255 }, { 132, 122, 116, 255 });
    // The words stand in the dark at the foot of the wall.
    fade_rect({ 0, h_ * 0.50f, w_, h_ * 0.30f }, { 6, 4, 4, 0 }, { 6, 4, 4, 185 });
    fade_rect({ 0, h_ * 0.80f, w_, h_ * 0.20f }, { 6, 4, 4, 185 }, { 6, 4, 4, 225 });
}

void HostImportUi::render(double now_sec) {
    if (art_loading_.valid()) {
        if (art_loading_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            fill_rect({ 0, 0, w_, h_ }, { 10, 8, 8, 255 });
            SDL_RenderPresent(renderer_);
            return;
        }
        art_ = art_loading_.get();
    }
    draw_wall(now_sec);

    bool hot = false;
    if (working_) {
        if (progress_.stage != BuildStage::CompilingUnits) compile_start_ = now_sec;
        bar_ = std::max(bar_, overall_fraction(progress_, now_sec - compile_start_));      // never backwards
        draw_line(384.0f, "Importing  " + std::to_string((int)(bar_ * 100.0f)) + "%", LauncherFace::Display, 24.0f, kHotTop, kHotBottom);
        const TkRect bar{ 200.0f * s_, 436.0f * s_, w_ - 400.0f * s_, 10.0f * s_ };
        fill_rect(bar, { 0, 0, 0, 200 });
        const float in = std::max(1.0f, std::round(s_)), room = bar.w - 2.0f * in;
        const TkRect done{ bar.x + in, bar.y + in, room * bar_, bar.h - 2.0f * in };
        fade_rect(done, { 255, 176, 72, 255 }, { 196, 60, 20, 255 });
        // A light runs along the bar: it still works, also where a stage takes long.
        fill_rect({ done.x + (float)std::fmod(now_sec * 0.4, 1.0) * (room - 40.0f * s_), done.y, 40.0f * s_, done.h }, { 255, 255, 255, 40 });
        frame_rect(bar, s_, { 120, 84, 56, 255 });
        draw_line(474.0f, "Only needed once. The game starts when it is done.", LauncherFace::Body, 12.0f, kBone, kBone);
    } else {
        // What stands under the button grows upwards from the lower edge and pushes the button up when it is long.
        const bool plain = notice_.empty();
        const float cap = plain ? 12.0f : 13.0f, step = 25.0f;
        const std::vector<std::string> lines = plain
            ? std::vector<std::string>{ "Your own disc image, .chd or .cue", "USA uncensored version, 13 October 1998 (SLUS-00752)" }
            : wrap(notice_, cap);
        const float text_y = std::min(462.0f, kHeight - 30.0f - step * (float)lines.size());
        button_ = { (kWidth * 0.5f - 190.0f) * s_, (text_y - 92.0f) * s_, 380.0f * s_, 64.0f * s_ };
        hot = drop_hover_ || rect_contains(button_, mouse_x_, mouse_y_);
        fill_rect(button_, hot ? SDL_Color{ 122, 24, 26, 235 } : SDL_Color{ 12, 7, 6, 215 });
        frame_rect(button_, 1.5f * s_, hot ? SDL_Color{ 255, 168, 72, 255 } : SDL_Color{ 176, 92, 40, 255 });
        draw_line(text_y - 92.0f + 20.0f, drop_hover_ ? "Drop It Here" : "Select Game File", LauncherFace::Display, 24.0f, kHotTop, kHotBottom);
        for (size_t i = 0; i < lines.size(); ++i) {
            const SDL_Color c = !plain ? kWarn : i == 0 ? kIvory : kBone;
            draw_line(text_y + step * (float)i, lines[i], LauncherFace::Body, cap, c, c);
        }
    }
    if (hot != hand_shown_) {
        if (!hand_) hand_ = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_POINTER);
        SDL_SetCursor(hot && hand_ ? hand_ : SDL_GetDefaultCursor());
        hand_shown_ = hot;
    }
    SDL_RenderPresent(renderer_);
}

} // namespace tk::host

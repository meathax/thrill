#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "tk_import_ui.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <sstream>

namespace fs = std::filesystem;

namespace tk::host {

namespace {

// ===========================================================================
// Crisp 8x8 ASCII Bitmap Font (32..126, clean original public-domain style grid)
// Each byte is 8 horizontal pixels (bit 7 = leftmost, bit 0 = rightmost).
// ===========================================================================
constexpr uint8_t kFont8x8[95][8] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, // ' ' (32)
    {0x18,0x3C,0x3C,0x18,0x18,0x00,0x18,0x00}, // '!'
    {0x6C,0x6C,0x48,0x00,0x00,0x00,0x00,0x00}, // '"'
    {0x6C,0xFE,0x6C,0x6C,0xFE,0x6C,0x00,0x00}, // '#'
    {0x18,0x7E,0xC0,0x7C,0x06,0xFC,0x18,0x00}, // '$'
    {0xC6,0xCC,0x18,0x30,0x66,0xC6,0x00,0x00}, // '%'
    {0x38,0x6C,0x38,0x76,0xDC,0xCC,0x76,0x00}, // '&'
    {0x30,0x30,0x60,0x00,0x00,0x00,0x00,0x00}, // '''
    {0x18,0x30,0x60,0x60,0x60,0x30,0x18,0x00}, // '('
    {0x60,0x30,0x18,0x18,0x18,0x30,0x60,0x00}, // ')'
    {0x00,0x66,0x3C,0xFF,0x3C,0x66,0x00,0x00}, // '*'
    {0x00,0x18,0x18,0x7E,0x18,0x18,0x00,0x00}, // '+'
    {0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x30}, // ','
    {0x00,0x00,0x00,0x7E,0x00,0x00,0x00,0x00}, // '-'
    {0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x00}, // '.'
    {0x06,0x0C,0x18,0x30,0x60,0xC0,0x00,0x00}, // '/'
    {0x7C,0xC6,0xCE,0xD6,0xE6,0xC6,0x7C,0x00}, // '0'
    {0x18,0x38,0x18,0x18,0x18,0x18,0x7E,0x00}, // '1'
    {0x7C,0xC6,0x06,0x1C,0x30,0x60,0xFE,0x00}, // '2'
    {0x7C,0xC6,0x06,0x3C,0x06,0xC6,0x7C,0x00}, // '3'
    {0x1C,0x3C,0x6C,0xCC,0xFE,0x0C,0x0C,0x00}, // '4'
    {0xFE,0xC0,0xFC,0x06,0x06,0xC6,0x7C,0x00}, // '5'
    {0x3C,0x60,0xC0,0xFC,0xC6,0xC6,0x7C,0x00}, // '6'
    {0xFE,0x06,0x0C,0x18,0x30,0x30,0x30,0x00}, // '7'
    {0x7C,0xC6,0xC6,0x7C,0xC6,0xC6,0x7C,0x00}, // '8'
    {0x7C,0xC6,0xC6,0x7E,0x06,0x0C,0x78,0x00}, // '9'
    {0x00,0x18,0x18,0x00,0x18,0x18,0x00,0x00}, // ':'
    {0x00,0x18,0x18,0x00,0x18,0x18,0x30,0x00}, // ';'
    {0x0C,0x18,0x30,0x60,0x30,0x18,0x0C,0x00}, // '<'
    {0x00,0x00,0x7E,0x00,0x7E,0x00,0x00,0x00}, // '='
    {0x60,0x30,0x18,0x0C,0x18,0x30,0x60,0x00}, // '>'
    {0x7C,0xC6,0x0C,0x18,0x18,0x00,0x18,0x00}, // '?'
    {0x7C,0xC6,0xDE,0xDE,0xDC,0xC0,0x7C,0x00}, // '@'
    {0x38,0x6C,0xC6,0xC6,0xFE,0xC6,0xC6,0x00}, // 'A'
    {0xFC,0xC6,0xC6,0xFC,0xC6,0xC6,0xFC,0x00}, // 'B'
    {0x7C,0xC6,0xC0,0xC0,0xC0,0xC6,0x7C,0x00}, // 'C'
    {0xF8,0xCC,0xC6,0xC6,0xC6,0xCC,0xF8,0x00}, // 'D'
    {0xFE,0xC0,0xC0,0xF8,0xC0,0xC0,0xFE,0x00}, // 'E'
    {0xFE,0xC0,0xC0,0xF8,0xC0,0xC0,0xC0,0x00}, // 'F'
    {0x7C,0xC6,0xC0,0xCE,0xC6,0xC6,0x7E,0x00}, // 'G'
    {0xC6,0xC6,0xC6,0xFE,0xC6,0xC6,0xC6,0x00}, // 'H'
    {0x7E,0x18,0x18,0x18,0x18,0x18,0x7E,0x00}, // 'I'
    {0x1E,0x06,0x06,0x06,0xC6,0xC6,0x7C,0x00}, // 'J'
    {0xC6,0xCC,0xD8,0xF0,0xD8,0xCC,0xC6,0x00}, // 'K'
    {0xC0,0xC0,0xC0,0xC0,0xC0,0xC0,0xFE,0x00}, // 'L'
    {0xC6,0xEE,0xFE,0xD6,0xC6,0xC6,0xC6,0x00}, // 'M'
    {0xC6,0xE6,0xF6,0xDE,0xCE,0xC6,0xC6,0x00}, // 'N'
    {0x7C,0xC6,0xC6,0xC6,0xC6,0xC6,0x7C,0x00}, // 'O'
    {0xFC,0xC6,0xC6,0xFC,0xC0,0xC0,0xC0,0x00}, // 'P'
    {0x7C,0xC6,0xC6,0xC6,0xD6,0xCC,0x76,0x00}, // 'Q'
    {0xFC,0xC6,0xC6,0xFC,0xD8,0xCC,0xC6,0x00}, // 'R'
    {0x7C,0xC6,0xC0,0x7C,0x06,0xC6,0x7C,0x00}, // 'S'
    {0xFE,0x18,0x18,0x18,0x18,0x18,0x18,0x00}, // 'T'
    {0xC6,0xC6,0xC6,0xC6,0xC6,0xC6,0x7C,0x00}, // 'U'
    {0xC6,0xC6,0xC6,0xC6,0x6C,0x38,0x10,0x00}, // 'V'
    {0xC6,0xC6,0xC6,0xD6,0xFE,0xEE,0xC6,0x00}, // 'W'
    {0xC6,0x6C,0x38,0x38,0x6C,0xC6,0xC6,0x00}, // 'X'
    {0xC6,0xC6,0x6C,0x38,0x18,0x18,0x18,0x00}, // 'Y'
    {0xFE,0x06,0x0C,0x18,0x30,0x60,0xFE,0x00}, // 'Z'
    {0x78,0x60,0x60,0x60,0x60,0x60,0x78,0x00}, // '['
    {0xC0,0x60,0x30,0x18,0x0C,0x06,0x00,0x00}, // '\'
    {0x3C,0x0C,0x0C,0x0C,0x0C,0x0C,0x3C,0x00}, // ']'
    {0x10,0x38,0x6C,0xC6,0x00,0x00,0x00,0x00}, // '^'
    {0x00,0x00,0x00,0x00,0x00,0x00,0xFE,0x00}, // '_'
    {0x30,0x18,0x0C,0x00,0x00,0x00,0x00,0x00}, // '`'
    {0x00,0x00,0x78,0x0C,0x7C,0xCC,0x76,0x00}, // 'a'
    {0xC0,0xC0,0xDC,0xE6,0xC6,0xC6,0xFC,0x00}, // 'b'
    {0x00,0x00,0x7C,0xC6,0xC0,0xC6,0x7C,0x00}, // 'c'
    {0x06,0x06,0x76,0xCE,0xC6,0xC6,0x7E,0x00}, // 'd'
    {0x00,0x00,0x7C,0xC6,0xFE,0xC0,0x7C,0x00}, // 'e'
    {0x1C,0x30,0x7C,0x30,0x30,0x30,0x30,0x00}, // 'f'
    {0x00,0x00,0x7E,0xC6,0xC6,0x7E,0x06,0x7C}, // 'g'
    {0xC0,0xC0,0xDC,0xE6,0xC6,0xC6,0xC6,0x00}, // 'h'
    {0x18,0x00,0x38,0x18,0x18,0x18,0x3C,0x00}, // 'i'
    {0x0C,0x00,0x1C,0x0C,0x0C,0x0C,0xCC,0x78}, // 'j'
    {0xC0,0xC0,0xCC,0xD8,0xF0,0xD8,0xCC,0x00}, // 'k'
    {0x38,0x18,0x18,0x18,0x18,0x18,0x3C,0x00}, // 'l'
    {0x00,0x00,0xEC,0xFE,0xD6,0xC6,0xC6,0x00}, // 'm'
    {0x00,0x00,0xDC,0xE6,0xC6,0xC6,0xC6,0x00}, // 'n'
    {0x00,0x00,0x7C,0xC6,0xC6,0xC6,0x7C,0x00}, // 'o'
    {0x00,0x00,0xDC,0xE6,0xC6,0xFC,0xC0,0xC0}, // 'p'
    {0x00,0x00,0x76,0xCE,0xC6,0x7E,0x06,0x06}, // 'q'
    {0x00,0x00,0xDC,0xE6,0xC0,0xC0,0xC0,0x00}, // 'r'
    {0x00,0x00,0x7C,0xC0,0x7C,0x06,0xFC,0x00}, // 's'
    {0x30,0x30,0x7C,0x30,0x30,0x36,0x1C,0x00}, // 't'
    {0x00,0x00,0xC6,0xC6,0xC6,0xC6,0x7E,0x00}, // 'u'
    {0x00,0x00,0xC6,0xC6,0xC6,0x6C,0x38,0x00}, // 'v'
    {0x00,0x00,0xC6,0xC6,0xD6,0xFE,0x6C,0x00}, // 'w'
    {0x00,0x00,0xC6,0x6C,0x38,0x6C,0xC6,0x00}, // 'x'
    {0x00,0x00,0xC6,0xC6,0xC6,0x7E,0x06,0x7C}, // 'y'
    {0x00,0x00,0xFE,0x0C,0x18,0x30,0xFE,0x00}, // 'z'
    {0x0E,0x18,0x18,0x70,0x18,0x18,0x0E,0x00}, // '{'
    {0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x00}, // '|'
    {0x70,0x18,0x18,0x0E,0x18,0x18,0x70,0x00}, // '}'
    {0x76,0xDC,0x00,0x00,0x00,0x00,0x00,0x00}  // '~'
};

// SDL reads the filters until the dialog closes.
const SDL_DialogFileFilter kDiscDialogFilters[] = {
    { "PlayStation Disc Images (*.chd;*.cue)", "chd;cue" },
};

constexpr float kWidth = 800.0f, kHeight = 480.0f;      // the window, before the scaling of Windows

bool rect_contains(TkRect r, float x, float y) {
    return x >= r.x && x <= (r.x + r.w) && y >= r.y && y <= (r.y + r.h);
}

SDL_FColor to_fcolor(TkColor c) {
    return SDL_FColor{ c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f };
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
    SDL_SetRenderVSync(renderer_, 1);
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
    measure_window();
    return true;
}

void HostImportUi::shutdown_sdl() {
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
    tk_theme_build(&theme_, TK_THEME_DEFAULT, w_, h_, 1.0f, 1.0f, 1.0f);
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
    if (picker_open_ || worker_.is_running()) return;
    picker_open_ = true;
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

void HostImportUi::set_draw_color(TkColor c) {
    SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b, c.a);
}

void HostImportUi::fill_rect(TkRect r, TkColor c) {
    if (r.w <= 0.0f || r.h <= 0.0f) return;
    set_draw_color(c);
    SDL_FRect fr{ std::round(r.x), std::round(r.y), std::round(r.w), std::round(r.h) };
    SDL_RenderFillRect(renderer_, &fr);
}

void HostImportUi::stroke_rect(TkRect r, float thickness, TkColor c) {
    float t = std::max(1.0f, std::round(thickness));
    fill_rect({ r.x, r.y, r.w, t }, c);
    fill_rect({ r.x, r.y + r.h - t, r.w, t }, c);
    fill_rect({ r.x, r.y + t, t, r.h - 2.0f * t }, c);
    fill_rect({ r.x + r.w - t, r.y + t, t, r.h - 2.0f * t }, c);
}

float HostImportUi::measure_text_width(const std::string& text, float px_size) const {
    float scale = std::max(1.0f, std::round(px_size / 8.0f));
    return (float)text.size() * (8.0f * scale);
}

void HostImportUi::draw_text(float x, float y, const std::string& text, float px_size,
                             TkColor color, float max_width) {
    if (text.empty()) return;
    float scale = std::max(1.0f, std::round(px_size / 8.0f));
    float advance = 8.0f * scale;
    float cur_x = std::round(x);
    float base_y = std::round(y);

    // 1-unit dark drop shadow for crisp aged-ivory legibility
    TkColor shadow = tk_color_rgba(0, 0, 0, (uint8_t)((int)color.a * 180 / 255));

    auto draw_pass = [&](float ox, float oy, TkColor col) {
        set_draw_color(col);
        float px = cur_x + ox;
        for (size_t i = 0; i < text.size(); ++i) {
            if (max_width > 0.0f && (px - cur_x + advance) > max_width) {
                break;
            }
            unsigned char ch = (unsigned char)text[i];
            if (ch < 32 || ch > 126) ch = '?';
            const uint8_t* rows = kFont8x8[ch - 32];
            for (int row = 0; row < 8; ++row) {
                uint8_t bits = rows[row];
                if (!bits) continue;
                for (int bit = 0; bit < 8; ++bit) {
                    if (bits & (0x80u >> bit)) {
                        SDL_FRect r{ px + (float)bit * scale, base_y + oy + (float)row * scale,
                                     scale, scale };
                        SDL_RenderFillRect(renderer_, &r);
                    }
                }
            }
            px += advance;
        }
    };

    draw_pass(scale * 0.5f, scale * 0.5f, shadow);
    draw_pass(0.0f, 0.0f, color);
}

float HostImportUi::draw_centered(float y, const std::string& text, float px_size, TkColor color) {
    const float glyph = 8.0f * std::max(1.0f, std::round(px_size / 8.0f)), line_h = glyph * 1.5f;
    const size_t per_line = (size_t)std::max(8.0f, std::floor((w_ - 80.0f * s_) / glyph));
    std::istringstream words(text);
    std::string word, line;
    const auto flush = [&] {
        draw_text((w_ - measure_text_width(line, px_size)) * 0.5f, y, line, px_size, color);
        y += line_h;
    };
    while (words >> word) {
        if (!line.empty() && line.size() + 1 + word.size() > per_line) {
            flush();
            line.clear();
        }
        line += (line.empty() ? "" : " ") + word;
    }
    if (!line.empty()) flush();
    return y;
}

// Vector rendering of the original TK cut-metal monogram (from assets/branding/ThrillKill.svg).
void HostImportUi::render_tk_monogram(float cx, float cy, float radius) {
    auto pt = [&](float sx, float sy) -> SDL_FPoint {
        float nx = (sx - 128.0f) / 128.0f;
        float ny = (sy - 128.0f) / 128.0f;
        return SDL_FPoint{ cx + nx * radius, cy + ny * radius };
    };

    auto draw_fan = [&](const std::vector<SDL_FPoint>& poly, TkColor col) {
        if (poly.size() < 3) return;
        SDL_FColor fc = to_fcolor(col);
        std::vector<SDL_Vertex> verts;
        verts.reserve((poly.size() - 2) * 3);
        for (size_t i = 1; i + 1 < poly.size(); ++i) {
            verts.push_back(SDL_Vertex{ poly[0], fc, {0,0} });
            verts.push_back(SDL_Vertex{ poly[i], fc, {0,0} });
            verts.push_back(SDL_Vertex{ poly[i + 1], fc, {0,0} });
        }
        SDL_RenderGeometry(renderer_, nullptr, verts.data(), (int)verts.size(), nullptr, 0);
    };

    // 1. Cut steel seal ring (16-point polygon)
    std::vector<SDL_FPoint> seal;
    for (int i = 0; i < 16; ++i) {
        float a = (float)i * (6.2831853f / 16.0f);
        seal.push_back({ cx + std::cos(a) * radius, cy + std::sin(a) * radius });
    }
    draw_fan(seal, tk_color_hex(0x4A4346, 255));

    // 2. Inner dark crimson/iron plate
    std::vector<SDL_FPoint> inner;
    for (int i = 0; i < 20; ++i) {
        float a = (float)i * (6.2831853f / 20.0f);
        inner.push_back({ cx + std::cos(a) * (radius * 0.87f), cy + std::sin(a) * (radius * 0.87f) });
    }
    draw_fan(inner, tk_color_hex(0x1D1115, 255));

    // 3. Oxblood accent inner bezel
    std::vector<SDL_FPoint> ring_out;
    for (int i = 0; i < 20; ++i) {
        float a = (float)i * (6.2831853f / 20.0f);
        float r1 = radius * 0.83f;
        float r2 = radius * 0.78f;
        float a2 = (float)(i + 1) * (6.2831853f / 20.0f);
        if (i % 5 == 4) continue; // Fractured seal gaps
        SDL_FColor fc = to_fcolor(theme_.palette.accent_active);
        SDL_Vertex q[6] = {
            {{cx + std::cos(a) * r1, cy + std::sin(a) * r1}, fc, {0,0}},
            {{cx + std::cos(a2) * r1, cy + std::sin(a2) * r1}, fc, {0,0}},
            {{cx + std::cos(a2) * r2, cy + std::sin(a2) * r2}, fc, {0,0}},
            {{cx + std::cos(a) * r1, cy + std::sin(a) * r1}, fc, {0,0}},
            {{cx + std::cos(a2) * r2, cy + std::sin(a2) * r2}, fc, {0,0}},
            {{cx + std::cos(a) * r2, cy + std::sin(a) * r2}, fc, {0,0}}
        };
        SDL_RenderGeometry(renderer_, nullptr, q, 6, nullptr, 0);
    }

    // 4. Aged-ivory 'T' slash (two convex quads from ThrillKill.svg geometry)
    draw_fan({ pt(38,61), pt(143,44), pt(138,79), pt(31,96) }, theme_.palette.text_primary);
    draw_fan({ pt(68,85), pt(103,80), pt(76,211), pt(43,221) }, theme_.palette.text_primary);

    // 5. Crimson/oxblood 'K' slash
    TkColor k_red = tk_color_hex(0xD82628, 255);
    draw_fan({ pt(145,57), pt(178,50), pt(146,204), pt(111,212) }, k_red);
    draw_fan({ pt(156,112), pt(212,41), pt(242,35), pt(176,127) }, k_red);
    draw_fan({ pt(156,120), pt(183,124), pt(217,193), pt(180,189) }, k_red);
}

void HostImportUi::render(double now_sec) {
    const TkThemePalette& c = theme_.palette;
    fill_rect({ 0, 0, w_, h_ }, c.bg_canvas);
    fill_rect({ 0, 0, w_, 4.0f }, c.accent);
    render_tk_monogram(w_ * 0.5f, 84.0f * s_, 52.0f * s_);
    draw_centered(156.0f * s_, "THRILL KILL", 32.0f * s_, c.text_primary);

    if (working_) {
        draw_centered(232.0f * s_, "Importing the game", 16.0f * s_, c.text_primary);
        const TkRect bar{ 100.0f * s_, 276.0f * s_, w_ - 200.0f * s_, 24.0f * s_ };
        fill_rect(bar, c.panel_bg);
        stroke_rect(bar, 2.0f * s_, c.border_metal);
        if (progress_.stage != BuildStage::CompilingUnits) compile_start_ = now_sec;
        bar_ = std::max(bar_, overall_fraction(progress_, now_sec - compile_start_));      // never backwards
        const float in = 4.0f * s_, len = (bar.w - 2.0f * in) * bar_;
        fill_rect({ bar.x + in, bar.y + in, len, bar.h - 2.0f * in }, c.accent_active);
        // A light runs along the bar: it still works, also where a stage takes long.
        const float run = (float)std::fmod(now_sec * 0.6, 1.0) * (bar.w - 2.0f * in - 24.0f * s_);
        fill_rect({ bar.x + in + run, bar.y + in, 24.0f * s_, bar.h - 2.0f * in }, tk_color_rgba(255, 255, 255, 28));
        draw_centered(316.0f * s_, std::to_string((int)(bar_ * 100.0f)) + "%", 16.0f * s_, c.text_primary);
        draw_centered(380.0f * s_, "Only needed once. The game starts when it is done.", 8.0f * s_ * 1.5f, c.text_secondary);
    } else {
        const std::string label = drop_hover_ ? "Drop It Here" : "Select Game File";
        button_ = { w_ * 0.5f - 190.0f * s_, 226.0f * s_, 380.0f * s_, 56.0f * s_ };
        const bool hot = drop_hover_ || rect_contains(button_, mouse_x_, mouse_y_);
        fill_rect(button_, hot ? c.accent_active : c.accent);
        stroke_rect(button_, 2.0f * s_, c.border_strong);
        draw_centered(button_.y + (button_.h - 8.0f * std::max(1.0f, std::round(2.0f * s_))) * 0.5f, label, 16.0f * s_, c.text_on_accent);
        const float small = 8.0f * s_ * 1.5f;
        if (notice_.empty()) {
            const float y = draw_centered(312.0f * s_, "Your disc image (.chd or .cue)", 16.0f * s_, c.text_primary);
            draw_centered(y + 14.0f * s_, "USA uncensored version of 13 October 1998 (SLUS-00752)", small, c.text_secondary);
        } else {
            draw_centered(306.0f * s_, notice_, small, c.status_warn);
        }
    }
    SDL_RenderPresent(renderer_);
}

} // namespace tk::host

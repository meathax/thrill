#pragma once

#include <SDL3/SDL.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace tk::host {

struct LauncherPicture {
    int w = 0, h = 0;
    std::vector<uint8_t> rgba;
    explicit operator bool() const { return w > 0; }
};

// The art of the launcher's window. Nothing of it is inside ThrillKill.exe: the game's title wall lies in the data
// folder, the menus' lettering and sheet iron in the kit.
struct LauncherArt {
    LauncherPicture wall;             // 16:9
    bool wall_has_title = false;      // false: the package came without the menu pictures, the wall is plain iron
    LauncherPicture letters;          // assets/ui/type.png: r and a are used, see tools/remaster/ui_art/type.py
};

// Reads and unpacks all of it; takes a few tenths of a second. What is missing stays empty.
LauncherArt load_launcher_art(const std::filesystem::path& data_root, const std::filesystem::path& kit_dir);

enum class LauncherFace { Display = 0, Strong = 1, Body = 2 };      // the order of k_type_face

struct LauncherWord {
    SDL_Texture* texture = nullptr;   // the caller's to destroy
    float margin = 0.0f;              // empty room left of the first letter
    float capital = 0.0f;             // from the top of the texture to the top of a capital
};

float measure_word(LauncherFace face, float cap_px, const std::string& utf8);

// One line whose capitals are cap_px high, coloured from top to bottom, with a soft shadow around it.
LauncherWord paint_word(SDL_Renderer* renderer, const LauncherPicture& letters, LauncherFace face, float cap_px,
                        const std::string& utf8, SDL_Color top, SDL_Color bottom);

} // namespace tk::host

# Thrill Kill Remaster

> [Visit my Patreon](https://www.patreon.com/cw/Meathax) for updates on my projects! Your support keeps these ports coming!
>
> [Join the Sloppy Goblins](https://discord.gg/9bxMVCFQgG) discord for updates and news!

<a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

An enhanced native PC port of *Thrill Kill*, the four-player PlayStation fighter that was cancelled in 1998: play the original picture, or a remaster with path-traced lighting, Ultra Gore, widescreen up to 32:9, unlocked frame rates, PC saves and online play.

| | |
| --- | --- |
| ![Main menu: the Thrill Kill title over a wall of fire](screenshots/main-menu.jpg) | ![Tormentor earns a kill: lightning and fire break out of the cracked floor](screenshots/kill-ready.jpg) |
| ![Versus: Tormentor, Oddball, Belladonna and Cleetus, all ready](screenshots/versus.jpg) | ![Arena selection with a view of the Slaughterhouse of Flesh](screenshots/arena-select.jpg) |
| ![Four-way fight in the Sewer of Styx](screenshots/sewer.jpg) | ![A flying attack in Dante's Cage](screenshots/cage.jpg) |
| ![The Crematorium lit by its furnace](screenshots/crematorium.jpg) | ![Electricity in the blood-soaked Insane Asylum](screenshots/asylum.jpg) |
| ![Blood on the tiles of The Lavatory](screenshots/lavatory.jpg) | ![A kill by torchlight in the Chamber of Anguish](screenshots/finisher.jpg) |

> [!IMPORTANT]
> Bring your own disc image of **Thrill Kill (USA, full uncensored version, SLUS-00752)**, as `.cue` with its `.bin` files or as `.chd`. The game is compiled on your PC from your disc. No disc image, console BIOS, translated game code or music is included.

## 11 fighters, 10 arenas

**Belladonna** · **Cain** · **Cleetus** · **Dr. Faustus** · **The Imp** · **Judas** · **Mammoth** · **Marukka** · **Oddball** · **Tormentor** · **Violet**

**Chamber of Anguish** · **The Crematorium** · **Dante's Cage** · **Homicide Avenue** · **Insane Asylum** · **The Lavatory** · **Sacrificial Ruins** · **Sewer of Styx** · **Sinner's Cell** · **Slaughterhouse of Flesh**

## Key features

- **Original or Remaster** - switch between the 1998 picture and the new one at any moment with `F6`. The fight underneath stays the same. The game starts with the remaster in full screen at 16:9.
- **Path tracing** - torches, furnaces and lamps light the arena and the fighters, with real shadows, wet floors and smoke. Lighter lighting modes are there for slower graphics cards.
- **Ultra Gore** - blood sprays, runs, pools and stays on walls, floors and fighters between rounds. Beatings open wounds, and organs, bones and flesh fly. Original gore is one setting away.
- **Rebuilt kills** - every fighter's kills have their own frame-by-frame gore, and an earned kill erupts in fire and lightning before it starts.
- **Widescreen and ultrawide** - 4:3, 16:9, 21:9, 32:9 or fit to the window, with fights that really show more of the arena.
- **Unlocked frame rates** - 60 to 240 FPS, a custom cap or uncapped, without changing the speed of the game.
- **NVIDIA DLSS and DLAA, AMD FSR** - plus internal resolution up to 8x, HDR output and CRT filters.
- **Four players on one PC** - Xbox, PlayStation and Nintendo controllers with matching button prompts, or the keyboard. Buttons can be remapped for every player.
- **Online play** - two to four players with rollback, by room code or from the list on your own network. The computer fills empty places.
- **PC saves** - three save slots, auto-save and backups instead of memory card screens. An old memory card is taken over.
- **PC Settings in the game** - `F1`, `Select + Start` or `L3 + R3` opens every option.
- **Cheats** - a page in PC Settings opens all costumes and all fighters, Marukka in Arcade included, and makes computer fighters end a match with a random Thrill Kill. Saved progress stays as it is.
- **Enhanced Sound** - the game's own voices, music and effects, rendered in better quality.
- **Native code** - the game is statically recompiled for Windows x64.

## Play

Download `ThrillKill-1.08.zip` from [Releases](https://github.com/meathax/thrill/releases). Unpack it into a folder with a short path, for example `C:\Games\ThrillKill`.

Run `ThrillKill.exe` and choose your disc image, or drop the `.cue` or `.chd` on it. The disc is checked and the game is compiled once, which takes several minutes. Later starts go straight to the game. You need Windows 10 or 11 x64, about 3 GB of free space and a folder with a short path.

**Portable mode:** with `portable.txt` next to `ThrillKill.exe`, saves and settings live in a `data` folder beside it. Without that file they are in `%LOCALAPPDATA%\ThrillKill`.

The release package also holds upscaled textures, movies and repainted menu walls made from the disc's own art. They are game art, so they are not in this repository: a package built from source shows the original textures, movies and menu pages.

## Build from source

Windows x64, in PowerShell from the root of this repository. You need Git, Python 3.11 or later, the [Vulkan SDK](https://vulkan.lunarg.com/) 1.4.363.0, and Visual Studio with the C++ tools and the Windows SDK.

1. Get the engine at the exact versions and apply the patches:

   ```powershell
   git clone https://github.com/RetroPortingToolKit/psxrecomp.git
   git -C psxrecomp checkout 76458d969881cbfa5ca11c48be95687dfda04289
   git -C psxrecomp submodule update --init --recursive
   git -C psxrecomp apply ../patches/psxrecomp-thrillkill.patch
   git -C psxrecomp/lib/recomp-net apply ../../../patches/recomp-net-thrillkill.patch
   git clone https://github.com/RetroPortingToolKit/recomp-ui.git
   git -C recomp-ui checkout e27061e40c3ca64a8eef174adc7e179534e87633
   git clone https://github.com/mdqinc/SDL_GameControllerDB.git vendor/SDL_GameControllerDB
   git -C vendor/SDL_GameControllerDB checkout 3fcd764d7663159540146fc2840e044938581c1e
   ```

2. Unpack the `cmake-clang-v1` [toolchain 1.0.14](https://github.com/RetroPortingToolKit/RetroPorting-Toolchains/releases/tag/v1.0.14) into `tools/retcomm-win64`, so that `tools/retcomm-win64/bin/clang.exe` exists.

3. Build the recompiler:

   ```powershell
   $T = "$($PWD.Path -replace '\\','/')/tools/retcomm-win64"
   $env:PATH = "$T/bin;$T/python;$env:PATH"
   cmake -S psxrecomp/recompiler -B build/recompiler -G Ninja -DCMAKE_BUILD_TYPE=Release -DPSXRECOMP_STATIC_CLI=ON "-DZLIB_ROOT=$T/deps" "-DCMAKE_C_COMPILER=$T/bin/clang.exe" "-DCMAKE_CXX_COMPILER=$T/bin/clang++.exe"
   cmake --build build/recompiler --target psxrecomp-game psxrecomp-bios chdr
   New-Item -ItemType Directory -Force tools/psxrecomp-win64
   Copy-Item build/recompiler/psxrecomp-game.exe, build/recompiler/psxrecomp-bios.exe, build/recompiler/libchdr.dll tools/psxrecomp-win64
   ```

4. Fetch the upscalers and build their bridge:

   ```powershell
   python tools/upscale/fetch_sdks.py
   python tools/upscale/build_bridge.py
   ```

5. In the same window, build the compiler kit and the launcher, then put the package together:

   ```powershell
   python packaging/build_kit.py --out-dir work/clean-kit
   cmake -S host -B build/host -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_C_COMPILER=$T/bin/clang.exe" "-DCMAKE_CXX_COMPILER=$T/bin/clang++.exe"
   cmake --build build/host
   python packaging/stage_release.py --exe build/host/ThrillKill.exe --kit work/clean-kit --out work/release/ThrillKill
   ```

The finished package is in `work/release/ThrillKill`.

## Credits and license

*Thrill Kill* was developed by Paradox Development for Virgin Interactive. This is an unofficial port built with AI-assisted coding and automated tests. It is not affiliated with or endorsed by the rights holders.

Thanks to Matthew Stanley and the contributors of [**PSXRecomp**](https://github.com/RetroPortingToolKit/psxrecomp), [**recomp-ui**](https://github.com/RetroPortingToolKit/recomp-ui) and [**recomp-net**](https://github.com/RetroPortingToolKit/recomp-net), on which this port is built.

**NVIDIA DLSS and DLAA**: this game uses the NVIDIA DLSS SDK. © NVIDIA Corporation. NVIDIA, NVIDIA RTX, GeForce RTX and DLSS are trademarks and/or registered trademarks of NVIDIA Corporation in the U.S. and other countries.

**AMD FSR**: this game uses the AMD FSR SDK (FidelityFX Super Resolution). © Advanced Micro Devices, Inc. AMD, FidelityFX and FSR are trademarks of Advanced Micro Devices, Inc.

For noncommercial use only. The original game, its art and audio belong to their rights holders; this source grants no right to redistribute them or the player built from them. Third-party components keep their own licenses: [notices](THIRD_PARTY_NOTICES.md).

## My other PC Recompilation projects

- **Smash T.V. Remaster** — https://github.com/meathax/smashport
- **Sin & Punishment Star Successor Remaster** — https://github.com/meathax/sinandpun
- **In the Hunt Remaster** — https://github.com/meathax/inthehunt
- **Gauntlet: Dark Legacy Remaster** — https://github.com/meathax/gauntletdarkleg

THRILL KILL PC - QUICK-START GUIDE
==================================
For : Thrill Kill (USA, full uncensored version, SLUS-00752)


1. FIRST START
--------------
This package contains no game data. You need:
  - your own disc image of the USA uncensored version, SLUS-00752
    (a .cue with its .bin files, or a .chd)
  - about 3 GB of free disk space
  - a folder you may write to with a short path, for example C:\Games\ThrillKill

Double-click `ThrillKill.exe` and choose the disc image, or drop the .cue or
.chd file on `ThrillKill.exe`. The disc is checked, and the game is then
compiled on your PC. This happens once and takes several minutes. Later starts
go straight to the game.

`portable.txt` next to `ThrillKill.exe` keeps everything in this folder:
  - The game, saves, settings and logs live in `data\`.
  - Saves are `data\saves\slot1.tksave` to `slot3.tksave`.
  - Delete `portable.txt` before the first start to use
    `%LOCALAPPDATA%\ThrillKill` instead.


2. SEAMLESS NATIVE PC SAVE / LOAD
---------------------------------
PlayStation Memory Card prompts and management screens are replaced by a
seamless 3-slot native PC save system:
  - Save Files    : Stored atomically in `data\saves\slot1.tksave`,
                    `slot2.tksave`, and `slot3.tksave` with automatic `.bak`
                    backup rotation and corruption recovery.
  - Automatic Boot: On startup, your active save slot loads automatically into
                    the game with zero PlayStation Memory Card screens.
  - Auto-Save     : Automatically saves progress after match completion,
                    options changes, and clean exit (configurable in
                    `F1 -> System -> Auto-Save`).
  - Manual Save / : Manage slots (Save, Load, Delete, Switch Active Slot) at
    Load            any time via in-game `OPTIONS -> SAVE / LOAD` or from the
                    PC Settings overlay via `F1 -> Save / Load`.
  - Legacy Import : Existing PlayStation `card1.mcd` saves are silently
                    migrated (read-only) into `slot1.tksave` on first boot.


3. PC SETTINGS OVERLAY
----------------------
Press `F1` on keyboard - or `Select + Start` / `L3 + R3` on gamepad - at any
time to open or close the Thrill Kill PC Settings menu.
  - Guest simulation pauses safely at frame boundaries while the menu is open.
  - Navigate with D-Pad / Left Stick + A (Confirm) / B (Back), or keyboard
    Arrow keys + Enter / Esc.
  - The Cheats page has three switches, all off at first: all costumes, all
    characters (Cain, Judas and Marukka, in Arcade too), and AI Thrill Kills.
    Saved progress is not changed, and cheats rest in online matches.


4. TWO PRESENTATIONS: ORIGINAL VS. REMASTER
-------------------------------------------
Toggle live at any time in PC Settings -> Graphics -> Presentation (or press
the Quick Switch hotkey, default `F6`):
  - Original : Authentic PlayStation 1 presentation.
  - Remaster : Default - native-resolution rendering with the new lighting,
               PBR material, shadow, and atmosphere pipeline.

The game starts in Borderless Fullscreen at 16:9 with the Remaster, Effects
Quality on Ultra, HD textures and HUD, Ultra Gore, FXAA, an uncapped frame rate
and NVIDIA DLSS (Quality). Without an RTX card AMD FSR 1.0 takes its place.

Switching happens atomically on frame boundaries with zero guest divergence.


5. WIDESCREEN & ULTRAWIDE
-------------------------
Switch aspect ratio live in PC Settings -> Display -> Aspect Ratio:
  - 4:3   : Classic 4:3 framing.
  - 16:9  : Default - zero-seam outpainted front-end menu wings + native wide
            3D combat arenas and 4-corner anchored fight HUD.
  - 21:9  : Ultrawide native 3D arenas with centered 16:9 HUD safe band.
  - 32:9  : Super-ultrawide native 3D arenas with centered 16:9 HUD safe band.
  - Fit   : Adapts automatically to your window or display aspect ratio.


6. FRAME RATE, LOW LATENCY & HDR
--------------------------------
Configure motion and display output in PC Settings -> Motion & Display:
  - Frame Rate     : Original (30 Hz), 60, 90, 120, 144, 165, 240, Display
                     Synchronized, Custom Cap, or Uncapped.
  - NVIDIA Reflex  : Off / On / On + Boost (hardware VK_NV_low_latency2 when
                     supported by your GPU and driver).
  - HDR Output     : SDR / HDR10 / scRGB toggle (with Paper White, Peak Nits,
                     and UI Brightness tuning on HDR-capable displays).


7. WINDOWING & CURSOR
---------------------
  - Press `Alt+Enter` at any time to toggle cleanly between Borderless
    Fullscreen (3840x2160 native / desktop resolution) and Windowed mode.
  - The mouse cursor automatically hides over the active game canvas and
    reappears inside the `F1` PC Settings overlay or outside the game window.


8. 4-PLAYER MULTITAP & BUTTON PROMPTS
-------------------------------------
  - Plug in 1 to 4 Xbox, DualSense, DualShock, or XInput controllers (SCPH-1070
    4-player multitap is enabled automatically; hot-plugging is supported).
  - Player 1 can always play on the keyboard, unless another player has been
    given it in PC Settings -> Controls. Prompts switch to keys on a key press.
  - Button prompts show Xbox names until you choose another family in
    PC Settings -> Controls -> Button Prompts (Match the Controller,
    PlayStation, Nintendo or Keyboard).
  - Buttons and keys are two steps. PC Settings -> Controls -> Buttons says
    which key or controller button is Cross, Square and so on. Above it,
    Punches and Kicks says which of those does which move in a fight. It is the
    same table as Controller Config in the game's own options: Preset 1 is the
    standard, the others swap punches and kicks. If a kick comes where a punch
    should, set it to Preset 1 or use Reset This Page.

Default Keyboard Controls (Player 1):
  Move / Menu   : Arrow Keys
  Cross  (A)    : Z          Square   (X) : X
  Circle (B)    : D          Triangle (Y) : S
  L1     (LB)   : W          R1       (RB): R
  L2     (LT)   : Q          R2       (RT): E
  Start         : Enter      Select       : Backspace
  Warning Screen: Hold X + Z together (Xbox X + A / PS1 Square + Cross)


9. CLEAN RE-IMPORT, SAFE START & CLI FLAGS
------------------------------------------
Run `ThrillKill.exe` from a terminal or shortcut with optional flags:

  ThrillKill.exe --safe-start
      Resets Display, Motion, and Renderer settings to conservative safe
      defaults while preserving your native PC saves, memory cards, and bindings.

  ThrillKill.exe --import <path\to\game.cue|game.chd>
      Re-verifies your legally owned Thrill Kill (SLUS-00752) disc image and
      recompiles a fresh private runtime from scratch using the bundled clean
      offline kit (`kit\`).

  ThrillKill.exe --verify-only
      Verifies the installed disc image and compiled runtime integrity without
      launching the game.

  ThrillKill.exe --rebuild
      Recompiles the private runtime from the already imported verified disc
      image using the bundled `kit\`.

  ThrillKill.exe --prepare --import=<path\to\game.cue|game.chd>
      Sets the game up without a window and prints its progress. RecompLauncher
      uses it: under it, everything the game writes is in `recompdata\`.

10. MOVIES, ONLINE PLAY & EXIT
---------------------------------
  - Movies    : the game plays the movies of your disc. Upscaled movies are not
                part of this package.
  - Online    : main menu -> MULTIPLAYER, 2 to 4 players, by room code or from
                the list on your own network. Every player needs this same
                build. So far tested on one computer only.
  - Exit Game : on the main menu, closes the game and returns to Windows.

11. UPSCALERS
-------------
  - PC Settings -> Video -> Upscaler: AMD FSR 1.0, NVIDIA DLSS, NVIDIA DLAA or
    AMD FSR. All but FSR 1.0 act on fights in the full lighting. Where the card
    or driver does not support one, the menu says why.

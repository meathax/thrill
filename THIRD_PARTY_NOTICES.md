# Third-Party Notices & Attributions

**Project:** Thrill Kill PC Recompilation (Windows x64)  
**Target Disc Profile:** `tk-us-19981013-uncensored` (user-supplied disc only; zero original game data distributed)  
**Full Pin & Audit Ledger:** See [`packaging/LICENSES_LEDGER.md`](packaging/LICENSES_LEDGER.md) for exact commit hashes, SHA-256 digests, and per-file release checklist items.

---

## Distribution Terms & Zero-Game-Data Policy

This project is distributed **strictly free and noncommercially** under terms compatible with the **PolyForm Noncommercial License 1.0.0** and Matthew Stanley's `PERMISSIONS.md` standing noncommercial grant used by `psxrecomp` and `recomp-image-core`.

- **Zero original game data:** No PlayStation disc images, retail Sony BIOS images, translated game code, extracted textures, audio, video, or artwork are included in this repository or in any public release. Players supply their own disc image locally.
- **Trademarks:** "Thrill Kill", "Paradox Development", "Virgin Interactive", "Electronic Arts", and "PlayStation" are trademarks of their respective owners. All mentions are nominative only; no affiliation or endorsement is implied.

---

## 1. Core Recompiler Engine & Shared Cores

| Component | Upstream / Copyright | Version / Pin | License |
|---|---|---|---|
| **PSXRecomp** (`psxrecomp`) | RetroPortingToolKit (`psxrecomp`); Copyright (c) 2026 Matthew Stanley & contributors | `76458d969881cbfa5ca11c48be95687dfda04289` | **PolyForm Noncommercial 1.0.0** + `PERMISSIONS.md` |
| **recomp-image-core** | RetroPortingToolKit (`recomp-image-core`); Matthew Stanley, Alexandros Mandravillis, Alex Vanderveen, Pegasus | `43ffef557478a3acc402c2f8a9cc76dbda03dbcd` | **PolyForm Noncommercial 1.0.0** + `PERMISSIONS.md` + permissive deps |
| **mips-recomp-core** | `mstan/mips-recomp-core` | `ba7c9c123b3948b12f5e5d495f023c876bc07556` | **MIT** |
| **recomp-audio-core** (MIT `core` & `session` targets only) | `mstan/recomp-audio-core` | `3d8ede867da24be912cc88a94456a81127941993` | **MIT** (`aurora-gpl` explicitly excluded) |
| **recomp-diagnostics-core** | `mstan/recomp-diagnostics-core` | `7ffe0fb430004d3e25e84440cc2198543b3842cf` | **MIT** |
| **recomp-input-core** | `mstan/recomp-input-core` | `9eb46f920365d14f544c28b653cfe07e21687670` | **MIT** |
| **recomp-mod-core** | `mstan/recomp-mod-core` | `7bf874d692243bba04edba9c277bb6b28153a5d8` | **MIT** |
| **recomp-persistence-core** | `mstan/recomp-persistence-core` | `6d5d4a17284a1871087d6c06575c505b8de29ba2` | **MIT** |
| **recomp-presentation-core** | `mstan/recomp-presentation-core`; Copyright 2026 Alex Vanderveen / TechnicallyComputers; Matthew Stanley | `8cead9fc2feed3c2d899fd149a6edaf3ccdf766b` | **MIT** |
| **recomp-net** (online play) | RetroPortingToolKit (`recomp-net`); Copyright (c) 2026 recomp-net contributors | `c28e2391e2f2cb639c08b2ff24bb030248b8cd4f`, with local changes | **MIT** |
| **retcomm-rbengine** (rewind, rollback) | RetroPortingToolKit (`rbengine`); Copyright (c) 2026 retcomm-rbengine contributors | `28a2a472986a7d692d0378a22e756b0936413507` | **MIT** |
| **libjuice** (direct connections of online play) | Copyright (c) 2020-2022 Paul-Louis Ageneau (`paullouisageneau/libjuice`) | `v1.7.2`, unchanged | **Mozilla Public License 2.0** |

**Source code of libjuice:** <https://github.com/paullouisageneau/libjuice/archive/refs/tags/v1.7.2.tar.gz>, SHA-256
`75159867c4a5a689a6559e11aa0d30c9eba12ce73a4ae3d898b521467e1f635d`; the same archive lies in this project's source tree at
`psxrecomp/third_party/libjuice-v1.7.2.tar.gz`. The licence text is in `licenses/libjuice-MPL-2.0.txt`.

*(The optional submodule `recomp-compression-core` is disabled in this build.)*

---

## 2. Host Launcher, UI, Dialogs, Imaging & Fonts

The letters of the menus, of the fight display and of the prompt atlases are drawn by this project's tools
(`tools/remaster/ui_art/type.py`, `tools/remaster/hud_art/shapes.py`, `tools/gen_prompt_atlas.py`) from two typefaces under the
[SIL Open Font License 1.1](https://openfontlicense.org/open-font-license-official-text/):

- **Metal Mania**, Copyright (c) 2012 by Open Window, with Reserved Font Name "Metal Mania" (`licenses/MetalMania-OFL-1.1.txt`)
- **[Saira](https://github.com/Omnibus-Type/Saira)**, Copyright 2020 The Saira Project Authors (`licenses/Saira-OFL-1.1.txt`)

No font file is shipped for them.

| Component | Upstream / Copyright | Version / Pin | License |
|---|---|---|---|
| **recomp-ui** | RetroPortingToolKit (`recomp-ui`); Copyright (c) 2026 Matthew Stanley | `e27061e40c3ca64a8eef174adc7e179534e87633` | **MIT** |
| **Dear ImGui** | Omar Cornut (`ocornut/imgui`); Copyright (c) 2014–2025 Omar Cornut | Vendored in `recomp-ui/src/third_party/imgui/` | **MIT** |
| **tinyfiledialogs** | Guillaume Vareille (`tinyfiledialogs.sourceforge.net`); Copyright (c) 2014–2025 Guillaume Vareille | `v3.21.3` (compiled via `recomp-ui/recomp_ui.cmake`) | **Zlib License** |
| **stb_image_write.h** | Sean Barrett (`nothings/stb`); Copyright (c) 2017 Sean Barrett | `v1.16` (compiled via `recomp-ui/src/common/launcher_debug.c`) | **Public Domain (Unlicense) OR MIT** |
| **LatoLatin Fonts** (`LatoLatin-Regular.ttf`, `LatoLatin-Bold.ttf`) | Łukasz Dziedzic; Copyright (c) 2010–2015, Reserved Font Name "Lato" | `2.015` Latin subset | **SIL Open Font License 1.1 (OFL-1.1)** |
| **Noto Sans Symbols 2** (`NotoSansSymbols2-Regular.ttf`) & **Country Flags** (`flags.png`, rendered from Noto Color Emoji) | The Noto Project Authors | Bundled via `recomp-ui` allowlist | **SIL Open Font License 1.1 (OFL-1.1)** |

---

## 3. Clean-Room BIOS, Disc/Media & Runtime Libraries

| Component | Upstream / Copyright | Version / Pin | License |
|---|---|---|---|
| **OpenBIOS** (`openbios.bin`) | PCSX-Redux (`grumpycoders/pcsx-redux`), `nugget#418`, `uC-sdk`; Copyright (c) 2019 PCSX-Redux authors | `pcsx-redux` `55fbf04683` + `nugget` `8dba278a36` + `uC-sdk` `69e0687182` | **MIT** (+ permissive `uC-sdk` notices; `OpenBIOS.LICENSE` ships alongside `openbios.bin`) |
| **libchdr** (+ bundled decompressors) | Romain Tisserand (`rtissera/libchdr`) & contributors | `6cde5348eb118da3baf94f75a69577a005a484fd` | **BSD-3-Clause** (libchdr); **BSD-3-Clause** (Zstandard 1.5.7 selected from dual BSD-3-Clause/GPL-2.0); **MIT** (miniz 3.1.1); **Public Domain** (LZMA SDK 25.01, whose decoder `ThrillKill.exe` also uses to unpack its kit, `host/lzma/`) |
| **SDL3** | Sam Lantinga & contributors (`libsdl-org/SDL`); Copyright (C) 1997–2026 Sam Lantinga | `3.4.10` | **Zlib License** |
| **zlib** | Jean-loup Gailly & Mark Adler (`madler/zlib`); Copyright (C) 1995–2022 | `1.3.1` | **Zlib License** |
| **SDL_GameControllerDB** (`gamecontrollerdb.txt`) | `mdqinc/SDL_GameControllerDB`; Copyright (C) 1997–2025 Sam Lantinga & contributors | `3fcd764d7663159540146fc2840e044938581c1e` | **Zlib License** |
| **json11** | Dropbox, Inc. (`dropbox/json11`); Copyright (c) 2013 Dropbox, Inc. | Vendored in `psxrecomp` | **MIT** |
| **toml11** | Toru Niina (`ToruNiina/toml11`) | Vendored in `psxrecomp` | **MIT** |
| **stb_image** | Sean Barrett (`nothings/stb`) | `v2.27` | **Public Domain (Unlicense) OR MIT** |
| **xxHash** | Yann Collet (`Cyan4973/xxHash`) | `v0.8.3` | **BSD-2-Clause** |
| **libwebp** (static decoder only) | Google Inc. & WebM contributors | `v1.6.0` (`4fa2191233`) | **BSD-3-Clause** (+ WebM patent grant) |
| **ShadowVerifier & Color-Science Core** | JRickey (`JRickey/gba-recomp`) | C port in `psxrecomp` runtime | **MIT OR Apache-2.0** |
| **retcomm-studio** (`probe_disc.py`, `verify_disc_set.py`) | Alex Vanderveen (`RetroPortingToolKit/Retro-Studio`) | `06bb918b` | **MIT** |

---

## 4. Shaders, Graphics & Build-Time Vulkan / SPIR-V Tooling

| Component | Upstream / Copyright | Version / Scope | License |
|---|---|---|---|
| **AMD FidelityFX Super Resolution 1.0 (FSR 1)** | Advanced Micro Devices, Inc. (`GPUOpen-Effects/FidelityFX-FSR`); Copyright (c) 2021 AMD | GLSL EASU/RCAS port in `psxrecomp` runtime | **MIT** |
| **NVIDIA DLSS** (DLSS Super Resolution, DLAA) | (c) NVIDIA Corporation. NVIDIA, GeForce RTX and DLSS are trademarks of NVIDIA Corporation | SDK `v310.9.16`: `assets/upscalers/nvngx_dlss.dll`, unchanged, and the NGX library inside `tk_upscale.dll`; for NVIDIA cards only | **NVIDIA RTX SDKs License** (`licenses/NVIDIA-DLSS-LICENSE.txt`) |
| **AMD FSR** (FidelityFX Super Resolution) | Advanced Micro Devices, Inc.; Copyright (C) Advanced Micro Devices, Inc. | FSR SDK `v2.4.0`: `assets/upscalers/amd_fidelityfx_loader_dx12.dll` and `amd_fidelityfx_upscaler_dx12.dll`, unchanged | **MIT** (`licenses/AMD-FSR-LICENSE.txt`) |
| **xBR Edge-Directed Texture Filter** | Hyllian (`sergiogdb@gmail.com`); Copyright (C) 2011–2016 Hyllian | Runtime shader adaptation in `psxrecomp` | **MIT** |
| **Khronos Vulkan Headers** (`<vulkan/vulkan.h>`) | The Khronos Group Inc.; Copyright 2015–2026 The Khronos Group Inc. | Build-time / optional dev-build Vulkan C headers (`src/remaster/tk_vk_rt.h`, optional runtime backend) | **Apache-2.0 OR MIT** |
| **Shaderc (`glslc`) & Khronos SPIRV-Tools (`spirv-val`)** | Google LLC & The Khronos Group Inc. (via LunarG Vulkan SDK `1.4.363.0`) | Build-time shader compilation & SPIR-V validation (`tools/remaster/compile_shaders.py`; NOT redistributed in the offline player kit) | **Apache-2.0** (`glslang` under BSD-3-Clause / Apache-2.0 / MIT) |

---

## 5. Offline Local-Build Kit (Recompiler CLI & RetComM Compiler/Runtime Subset)

The zero-game-data offline local-build kit enables players to recompile and link their own disc locally without shipping any precompiled game code.

| Component | Upstream / Copyright | Version / Pin | License & Notice Files |
|---|---|---|---|
| **rabbitizer** | Decompollaborate (`Decompollaborate/rabbitizer`) | Vendored in `psxrecomp` recompiler CLI | **MIT** (`licenses/rabbitizer-LICENSE.txt`) |
| **ELFIO** | Serge Lamikhov-Center (`serge1/ELFIO`) | Vendored in `psxrecomp` recompiler CLI | **MIT** (`licenses/ELFIO-LICENSE.txt`) |
| **{fmt}** | Victor Zverovich (`fmtlib/fmt`) | Vendored in `psxrecomp` recompiler CLI | **MIT** (`licenses/fmt-LICENSE.rst` / `fmt-LICENSE.txt`) |
| **LLVM / Clang / LLD / `libc++` / `libunwind`** | LLVM Project via RetComM (`RetroPorting-Toolchains` `cmake-clang-v1` `v1.0.14`) | LLVM `22.1.8` (`clang.exe`, `clang-22.exe`, `ld.lld.exe`, `libLLVM-22.dll`, `libclang-cpp.dll`, `libc++.dll`, `libunwind.dll`) | **Apache-2.0 WITH LLVM-exception** + Legacy UIUC/NCSA (`licenses/LLVM-LICENSE.TXT`) |
| **MinGW-w64 Runtime & CRT** | mingw-w64 project & contributors (`llvm-mingw` `20260616`) | x86_64 UCRT CRT & runtime (`_mingw_dxhelper.h` Public Domain) | **ZPL-2.1 / BSD / MIT / ISC / Public Domain** (`licenses/COPYING`, `COPYING.MinGW-w64.txt`, `COPYING.MinGW-w64-runtime.txt`) |
| **MinGW-w64 winpthreads** (`libwinpthread-1.dll`) | mingw-w64 project (Copyright (c) 2011) & Lockless Inc. (Copyright (C) 2010) | `llvm-mingw` `20260616` | **MIT + BSD-3-Clause** (`licenses/COPYING.winpthreads.txt`) |
| **Wine-Derived MinGW-w64 DirectX / COM Headers** | The Wine Project & contributors (bundled inside `mingw-w64` headers: `d3d.h`, `ddraw.h`, `dinput.h`, `dplay.h`, `dsound.h`, `wia.h`, `xinput.h`, etc.) | `llvm-mingw` `20260616` | **GNU LGPL-2.1-or-later** — Compiling against data structures/macros/short inlines falls under LGPL-2.1 Section 5 para. 4 (no copyleft imposed on compiled objects). Any distribution bundling these Wine-derived `.h` files MUST include the verbatim **`COPYING.LGPLv2.1`** notice text alongside `COPYING.MinGW-w64.txt` and `COPYING.MinGW-w64-runtime.txt` (or exclude Wine LGPL-2.1 headers from the staged kit `include/` tree). |

---

### Online play and the network

- The program uses the network only for MULTIPLAYER. A player who never opens MULTIPLAYER causes no network traffic: no
  search for rooms, no question to the router, no look for updates, no sign-in, no statistics.
- While its page is open, MULTIPLAYER looks for rooms on the player's own network. Only a host who opens his room to
  the internet asks the router for a way in.
  A game server is spoken to only if the player has entered its address (PC Settings, Game Server; empty as delivered).
- For **Friends from Outside**, if automatic port mapping fails, the host asks Google STUN
  (`stun.l.google.com`, UDP 19302) for its public address and refreshes it while waiting. A guest joining
  by internet code also asks if a reply code is needed. STUN sees the public IP address and port.
  Direct invitations and reply codes encode that information. Local-only rooms skip these requests.
- A configured room server can supply its own STUN address and relay the match if players cannot connect directly.

---

## 6. Explicit Exclusions (Verified Not Shipped / Not Linked)

The following copyleft, ShareAlike, optional, or unlicensed components are **strictly excluded** from all public binaries, static libraries, and offline local-build kits:

- **Zero GPL-licensed toolchain utilities:** `busybox` (GPL-2.0), `ccache` (GPL-3.0), `mingw32-make` (GPL-3.0), and `gendef` (GPL-3.0-or-later) are never staged or distributed.
- **Zero GPL audio backends:** `recomp-audio::aurora-gpl` (GPL-3.0-or-later) is not linked; only the MIT `recomp-audio::core` and `recomp-audio::session` targets are used.
- **Zero ShareAlike / unrelated UI sample assets:** `OpenMoji-black-glyf.ttf` (CC BY-SA 4.0) and unrelated console asset trees (`gamecube`, `n64`, `ps2`, `vb`) are excluded.
- **Disabled optional engine dependencies:** `OpenXR-SDK` (`PSX_OPENXR=OFF`) and `TinyCC` (LGPL-2.1, unused) are neither linked nor shipped.
- **Zero `references/` code:** Local research/reference checkouts under `references/` (including unlicensed or GPL/LGPL projects) are gitignored and never copied, compiled, linked, or redistributed.

---

## 7. Complete License Texts

All full upstream license texts, copyright headers, and attribution notices for shipped components are bundled in the release package's `licenses/` directory alongside `packaging/LICENSES_LEDGER.md`.

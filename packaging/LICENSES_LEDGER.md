# Third-Party Licenses & Attribution Ledger

**Project:** Thrill Kill PC Recompilation (Windows x64)
**Target Disc Profile:** `tk-us-19981013-uncensored` (USA Full Uncensored, 1998-10-13 14:57:08 UTC, `SLUS-00752`, 14 tracks)
**Distribution Policy:** Free, noncommercial, **zero original game data** (no disc images, no retail Sony BIOS, no translated MIPS C/object code, no original artwork/audio/video/text assets).
**Audit Reference:** `THRILL_KILL_PC_PLAN.md` (Sections 02 & 11), `docs/staging-lock.json`, `packaging/allowlist.json`.

---

## 1. Summary Component Matrix (Public Host & Offline Local-Build Kit)

| Component | Role in Public Distribution | Exact Pin / Version | License | Required Shipped Notices | Status |
|---|---|---|---|---|---|
| [Saira](https://github.com/Omnibus-Type/Saira) (variable font, version 1.101) | Letters drawn into the prompt atlases by `tools/gen_prompt_atlas.py`; distance fields of its letters, digits and signs compiled into the program for the names on key caps, and in `assets/ui/type.png` for the menus' values and texts (`tools/remaster/ui_art/type.py`). No font file is shipped | `work/hd-textures/_fonts/Saira.ttf` SHA-256 `9d050fc5a01c85f74c4257c207d50b55d1e40c37308c642f974a2c5003231dde` | **SIL OFL-1.1** (Copyright 2020 The Saira Project Authors; no reserved font name) | Credit in `THIRD_PARTY_NOTICES.md`; `licenses/Saira-OFL-1.1.txt` | Verified against the name table of the font |
| **Metal Mania** (font, version 1.002) | Letters drawn into the fight display (`assets/hud`, `tools/remaster/hud_art/shapes.py`) and distance fields of its letters in `assets/ui/type.png` for titles and menu entries. No font file is shipped, and nothing made from it is offered as a font or carries its name | `MetalMania-Regular.ttf` SHA-256 `4b95f0e55b291990c26a7b68818b20c1b728a8be05a34982b7bb4736c46c19ea` | **SIL OFL-1.1** (Copyright (c) 2012 by Open Window, reserved font name "Metal Mania") | Credit in `THIRD_PARTY_NOTICES.md`; `licenses/MetalMania-OFL-1.1.txt` | Verified against the name table of the font |
| **recomp-net** (`psxrecomp/lib/recomp-net`) | Connections, rooms and the delay and rollback session of online play, linked into the runtime | Commit `c28e2391e2f2cb639c08b2ff24bb030248b8cd4f`, with local changes | **MIT** (Copyright (c) 2026 recomp-net contributors) | `licenses/recomp-net-LICENSE.txt` | Verified redistributable |
| **retcomm-rbengine** (`psxrecomp/lib/retcomm-rbengine`) | Ring of machine states for rewind and rollback, linked into the runtime | Commit `28a2a472986a7d692d0378a22e756b0936413507` | **MIT** (Copyright (c) 2026 retcomm-rbengine contributors) | `licenses/retcomm-rbengine-LICENSE.txt` | Verified redistributable |
| **libjuice** | Direct connections through routers (ICE) for online play, linked statically and unchanged through recomp-net | `v1.7.2`; `psxrecomp/third_party/libjuice-v1.7.2.tar.gz` SHA-256 `75159867c4a5a689a6559e11aa0d30c9eba12ce73a4ae3d898b521467e1f635d` | **MPL-2.0** (Copyright (c) 2020-2022 Paul-Louis Ageneau); contains picohash (public domain) | `licenses/libjuice-MPL-2.0.txt`: licence text and where its source is | **Review #8 (source offer)** |
| **Thrill Kill PC Host & Title Hooks** (`host/`, `src/`, `profiles/`, `aot/`, `seeds/`, `packaging/`) | Original public host EXE (`ThrillKill.exe`), import wizard, PC settings UI, title hooks, profile recipes | Project HEAD (original clean-room work) | Project License (compatible with PolyForm-NC 1.0.0 noncommercial distribution) | Project `LICENSE` & `LICENSES_LEDGER.md` | Original |
| **Original Branding Icon** (`assets/branding/ThrillKill.ico`, `.svg`, `.png`) | Original TK cut-metal monogram Windows icon (10 sizes 16–256 px, zero disc art) | SHA-256 `b06592b95800f73de53f4dbd5ad5feba296fc4611ebbf8baff188879ac5276c5` (`.ico`) | Original project asset | None external | Verified clean |
| **PSXRecomp Engine** (`psxrecomp/`) | MIPS R3000A static recompiler, PS1 device runtime (GTE/GPU/SPU/MDEC/CD/SIO/BIOS), native overlay machinery | Commit `76458d969881cbfa5ca11c48be95687dfda04289` (`76458d9698`) | **PolyForm Noncommercial 1.0.0** + `PERMISSIONS.md` | `psxrecomp/LICENSE`, `psxrecomp/PERMISSIONS.md`, `psxrecomp/THIRD_PARTY_ATTRIBUTION.md`, `psxrecomp/runtime/licenses/*` | **Review #1 (Noncommercial)** |
| **PSXRecomp Shared Cores** (`psxrecomp/external/shared-cores/*`, `psxrecomp/lib/*`) | Pinned generic engine subsystems (see Section 2 for all 11 pins) | 11 pinned commits (Section 2) | **MIT** (10 repos); **`recomp-image-core`** is **PolyForm-NC 1.0.0** + `PERMISSIONS.md` + permissive deps | Per-core `LICENSE` / `PERMISSIONS.md` / `LICENSES/*` | **Review #1 & #3** (`aurora-gpl` excluded) |
| **recomp-ui** (`recomp-ui/`) | Launcher & in-game overlay UI provider, binding model, SDL3 input integration (embeds Dear ImGui, `tinyfiledialogs`, `stb_image_write.h`) | Commit `e27061e40c3ca64a8eef174adc7e179534e87633` (`e27061e40c`) | **MIT** (`recomp-ui/LICENSE`); Dear ImGui (**MIT**); `tinyfiledialogs` (**Zlib**); `stb_image_write.h` (**Public Domain / MIT**) | `recomp-ui/LICENSE`, `recomp-ui/src/third_party/imgui/LICENSE.txt`, `tinyfiledialogs` Zlib notice, `stb_image_write.h` dual notice | **Review #4 (Fonts/sample assets)** |
| **tinyfiledialogs** (`recomp-ui/src/third_party/tinyfiledialogs.{c,h}`) | Native OS file-picker dialogs compiled into `recomp-ui` via `recomp-ui/recomp_ui.cmake:242` | `v3.21.3` (2026-02-12); `.c` SHA-256 `4812d64eef35b196c813d4b1d12e59b4617d8e30b2aa4a9db4b2ab845a027f6d`; `.h` SHA-256 `678e020ed6d8225f99a2c7cc47709b623f7f320e7ea2cfc892d2140e8527172d` | **Zlib License** (Copyright (c) 2014–2025 Guillaume Vareille) | Header Zlib notice (`tinyfiledialogs.h` lines 1–53) / `THIRD_PARTY_NOTICES.md` | Verified redistributable |
| **stb_image_write.h** (`recomp-ui/src/third_party/stb_image_write.h`) | Single-header PNG/BMP/TGA/JPEG/HDR image writer compiled via `recomp-ui/src/common/launcher_debug.c` | `v1.16`; SHA-256 `17f339e7582ff4d4d56e40b0e87d77eda8d8f8e62806278ddf8fcf0b8b3d9a84` | **Public Domain (Unlicense) OR MIT** dual-license (Copyright (c) 2017 Sean Barrett) | Header dual-license notice (`stb_image_write.h` lines 1684–1724) / `THIRD_PARTY_NOTICES.md` | Verified redistributable |
| **Khronos Vulkan Headers & SPIR-V Tools / SDK** (`<vulkan/vulkan.h>`, `glslc`, `spirv-val`) | Build-time / optional dev-build Vulkan C headers (`src/remaster/tk_vk_rt.h`, optional runtime backend) and GLSL-to-SPIR-V shader compilation & validation (`tools/remaster/compile_shaders.py`) | LunarG Vulkan SDK `1.4.363.0` (`<vulkan/vulkan.h>`, Shaderc `glslc` `v2026.4`, SPIRV-Tools `spirv-val` `v2026.4`) | **Apache-2.0 OR MIT** (Vulkan Headers); **Apache-2.0** (`glslc` / Shaderc & `spirv-val` / SPIRV-Tools) | Build-time tooling only (the tools are NOT redistributed in the offline kit; the player runtime is built with `PSX_ENABLE_VULKAN=ON` against the headers); attribution in `THIRD_PARTY_NOTICES.md` | Verified (build-time / dev only) |
| **OpenBIOS** (`psxrecomp/bios/openbios.bin`) | Free, clean-room PS1 BIOS image (`redistributable = true`); eliminates retail Sony BIOS requirement | `pcsx-redux` `55fbf04683` + `nugget#418` `8dba278a36` + `uC-sdk` `69e0687182`; SHA-256 `be97ad279c0330d4ab77334c922da3c869e5792078bbd321654d02f0303e491e` | **MIT** (+ permissive `uC-sdk` notices) | `psxrecomp/bios/OpenBIOS.LICENSE` (MUST ship alongside `openbios.bin`) | Verified redistributable |
| **libchdr** (+ bundled Zstd, miniz, LZMA SDK) | CHD v5 disc-image decompressor (linked statically in runtime and/or `libchdr.dll` in local importer) | Commit `6cde5348eb118da3baf94f75a69577a005a484fd`; archive SHA-256 `a222b1f1c842f988c2aad51e5f56ba94a423ed87ccab71f1abdb757caa7444f5`; `libchdr.dll` SHA-256 `91a9670eecac1a843a7dbcf0071e1e71d134aec486ac491d94c762f3cea52157` | **BSD-3-Clause**; Zstd 1.5.7 (**BSD-3-Clause** / GPL-2.0 dual, selected BSD-3-Clause); miniz 3.1.1 (**MIT**); LZMA SDK 25.01 (**Public Domain**) | `psxrecomp/runtime/licenses/libchdr-NOTICES.txt` | Verified redistributable |
| **SDL3** | Cross-platform windowing, OpenGL context, audio output, gamepad/HID input, native file dialog | `3.4.10`; archive SHA-256 `12b34280415ec8418c864408b93d008a20a6530687ee613d60bfbd20411f2785`; `libSDL3.a` SHA-256 `5316825fd642510c380fd9ddccdd03602c99a0f3b5126867b23b994e8a9a4943` | **zlib License** | `tools/retcomm-win64/deps/share/licenses/SDL3/LICENSE.txt` | Verified redistributable |
| **zlib** | General-purpose compression linked by runtime/tools | `1.3.1`; archive SHA-256 `9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23`; `libz.a` SHA-256 `ab6f6cf41c6a0b0778a1dbab1c273dd728f1ac2e5ccd8815a893a5e73d7df15d` | **zlib License** | `zlib-1.3.1/LICENSE` (reproduced in Section 4) | Verified redistributable |
| **SDL_GameControllerDB** (`gamecontrollerdb.txt`) | Supplemental SDL gamepad mapping database | Commit `3fcd764d7663159540146fc2840e044938581c1e`; `gamecontrollerdb.txt` SHA-256 `67c611e76b69dbd5fd5752aa93311d525e5719280d65993db85987ec8771dcc7` | **zlib License** | `vendor/SDL_GameControllerDB/LICENSE` | Verified redistributable |
| **RetComM Clang/LLD & MinGW-w64 Runtime Pieces** (`tools/retcomm-win64/` subset) | Minimal offline Windows x64 local-build compiler & C/C++ runtime DLLs (`clang.exe`, `clang-22.exe`, `ld.lld.exe`, `libLLVM-22.dll`, `libclang-cpp.dll`, `libc++.dll`, `libunwind.dll`, `libwinpthread-1.dll`, x64 CRT/headers) | `cmake-clang-v1` `v1.0.14`: LLVM `22.1.8`, `llvm-mingw` `20260616` | **Apache-2.0 WITH LLVM-exception** (LLVM/Clang/LLD/libc++/libunwind) + Legacy UIUC/NCSA; **ZPL-2.1 / BSD / MIT / Public Domain** (MinGW-w64 CRT & `_mingw_dxhelper.h`); **MIT + BSD-3-Clause** (winpthreads); **LGPL-2.1-or-later** (Wine-derived MinGW-w64 DirectX/COM headers e.g. `d3d.h`, `ddraw.h`, `dinput.h`, `dplay.h`, `dsound.h`, `wia.h`, `xinput.h`) | `tools/retcomm-win64/LICENSE.TXT`, `COPYING`, `COPYING.MinGW-w64.txt`, `COPYING.MinGW-w64-runtime.txt`, `COPYING.winpthreads.txt`, and **`COPYING.LGPLv2.1`** whenever Wine LGPL-2.1 headers are staged | **Review #5 (Minimal subset & Wine LGPL-2.1 headers)** |

---

## 2. Detailed Provenance & Exact Pins

### 2.1 Original Project Code & Branding Assets
- **Owner:** Thrill Kill PC Recompilation Project (clean-room implementation).
- **Files:**
  - `assets/branding/ThrillKill.ico` — SHA-256 `b06592b95800f73de53f4dbd5ad5feba296fc4611ebbf8baff188879ac5276c5` (verified original TK cut-metal monogram, 10 32-bit sizes 16–256 px, zero disc imagery).
  - `assets/branding/ThrillKill.png` — SHA-256 `8f3a88ec3c2c121e7fd2e1903f3a958c7b5dcdf55d1c76305d564ea9d75bd5e1` (256 px master preview; source-tree only unless explicitly allowlisted).
  - `assets/branding/ThrillKill.svg` — SHA-256 `9a7c9716d73c301f78a88f09980c4c923a3f97b067b1285b4ca76e5db9393048` (vector master; source-tree only).
  - `assets/ui/forge.png`, `forge_relief.png`, `steel.jpg`, `steel_n.png` — ironwork, anatomical signs, blood and sheet iron of the menus. Shapes, wear and stains come from formulas and seeded chance in `tools/remaster/ui_art/` (NumPy, SciPy, OpenCV), light from Blender Cycles; no photograph, scan, font, third-party model or game picture is used, nothing is traced. License: Original-Project-Asset.
  - Original host application (`host/`), title hooks and remaster modules (`src/title/`, `src/input/`, `src/ui/`, `src/render/`, `src/render/shaders/`, `src/remaster/`, `src/audio/`), disc verification metadata (`profiles/tk-us-19981013-uncensored/disc_allowlist.json`), AOT extraction recipes (`aot/overlays.json`), reviewed seed addresses (`seeds/`), and packaging audit tools (`packaging/`).
- **Zero-game-data invariant:** Contains zero raw sectors, zero executable payloads, zero generated MIPS-to-C files, and zero extracted game assets.

### 2.2 PSXRecomp Framework & Pinned Engine Dependencies
- **Upstream Repository:** `https://github.com/RetroPortingToolKit/psxrecomp.git`
- **Pinned Commit:** `76458d969881cbfa5ca11c48be95687dfda04289`
- **License:** PolyForm Noncommercial License 1.0.0 (`psxrecomp/LICENSE`) + Additional Permissions for PSXRecomp (`psxrecomp/PERMISSIONS.md`, Copyright (c) 2026 Matthew Stanley).
- **Host CLI Binaries Built Cleanly from Pin (`tools/psxrecomp-win64/`, built with zero game input):**
  - `psxrecomp-game.exe`: SHA-256 `de1dd688ae881dbbd35ac947d4ba0da7ba20fba0fbb6a1a87f8b8ac11bdf0cdc`
  - `psxrecomp-bios.exe`: SHA-256 `1b0a807fa14ac96947d7ae22e657ad859e5b5ca0d07b859f44ae367582cda6c7`
  - `psxrecomp-analyze.exe`: SHA-256 `d1b5fed7f1bedd2752e6f51a22511816b21fd3c4e77710bcf578a9bd7d1891d4` (developer-only; excluded from player release)
  - `psxrecomp-toml.exe`: SHA-256 `04551a2527bef614ad89abdefc1f7758af08637d4091ffed6f984924010919a4` (developer-only; excluded from player release)
  - `psxrecomp.exe`: SHA-256 `35d46005609083e65902f01da137e277537e116337399d85d87ed16b96ce2d90` (developer-only unless required)
  - `libchdr.dll`: SHA-256 `91a9670eecac1a843a7dbcf0071e1e71d134aec486ac491d94c762f3cea52157`

#### All 11 Pinned Submodules Inside `psxrecomp` (from `docs/staging-lock.json`)
| Submodule Path | Upstream Repository | Exact Commit | Aggregate License | Linked in Thrill Kill Build? |
|---|---|---|---|---|
| `psxrecomp/external/shared-cores/mips-recomp-core` | `https://github.com/mstan/mips-recomp-core.git` | `ba7c9c123b3948b12f5e5d495f023c876bc07556` | **MIT** (`LICENSE-SCOPE.md`) | Yes (recompiler/runtime) |
| `psxrecomp/external/shared-cores/recomp-audio-core` | `https://github.com/mstan/recomp-audio-core.git` | `3d8ede867da24be912cc88a94456a81127941993` | **MIT** (`core`/`session` targets); **`aurora-gpl` (GPL-3.0-or-later) EXCLUDED** | Yes (portable MIT targets only) |
| `psxrecomp/external/shared-cores/recomp-compression-core` | `https://github.com/RetroPortingToolKit/recomp-compression-core.git` | `a2e3361ba196185517fcb556746397d4e22e6850` | **MIT** | Disabled (`compression = false`) |
| `psxrecomp/external/shared-cores/recomp-diagnostics-core` | `https://github.com/mstan/recomp-diagnostics-core.git` | `7ffe0fb430004d3e25e84440cc2198543b3842cf` | **MIT** | Yes |
| `psxrecomp/external/shared-cores/recomp-image-core` | `https://github.com/mstan/recomp-image-core.git` | `43ffef557478a3acc402c2f8a9cc76dbda03dbcd` | **PolyForm-Noncommercial-1.0.0** + `PERMISSIONS.md` + permissive deps (`LICENSE-SCOPE.md`; PSX CUE/image contributions by Alexandros Mandravillis, Alex Vanderveen, Pegasus) | Yes (disc/CHD/CUE reader) |
| `psxrecomp/external/shared-cores/recomp-input-core` | `https://github.com/mstan/recomp-input-core.git` | `9eb46f920365d14f544c28b653cfe07e21687670` | **MIT** | Yes |
| `psxrecomp/external/shared-cores/recomp-mod-core` | `https://github.com/mstan/recomp-mod-core.git` | `7bf874d692243bba04edba9c277bb6b28153a5d8` | **MIT** | Yes |
| `psxrecomp/external/shared-cores/recomp-persistence-core` | `https://github.com/mstan/recomp-persistence-core.git` | `6d5d4a17284a1871087d6c06575c505b8de29ba2` | **MIT** | Yes |
| `psxrecomp/external/shared-cores/recomp-presentation-core` | `https://github.com/mstan/recomp-presentation-core.git` | `8cead9fc2feed3c2d899fd149a6edaf3ccdf766b` | **MIT** (Copyright 2026 Alex Vanderveen / TechnicallyComputers; Matthew Stanley) | Yes |
| `psxrecomp/lib/recomp-net` | `https://github.com/RetroPortingToolKit/recomp-net.git` | `c28e2391e2f2cb639c08b2ff24bb030248b8cd4f` | **MIT** | Yes (`netplay = true`) |
| `psxrecomp/lib/retcomm-rbengine` | `https://github.com/RetroPortingToolKit/rbengine.git` | `28a2a472986a7d692d0378a22e756b0936413507` | **MIT** | Yes (rewind and online play) |

#### Vendored & Embedded Third-Party Components Inside `psxrecomp` (from `psxrecomp/THIRD_PARTY_ATTRIBUTION.md`)
| Component | Author / Upstream | Pin / Version | License | Linked Into | Required Notice File |
|---|---|---|---|---|---|
| **json11** | Dropbox, Inc. (`dropbox/json11`) | Vendored (`runtime/third_party/json11/`) | **MIT** | Runtime | `psxrecomp/runtime/licenses/json11-LICENSE.txt` |
| **toml11** | Toru Niina (`ToruNiina/toml11`) | Vendored (`recompiler/lib/toml11/`) | **MIT** | Recompiler & Runtime | `psxrecomp/runtime/licenses/toml11-NOTICES.txt` |
| **stb_image** | Sean Barrett (`nothings/stb`) | v2.27 (`runtime/third_party/stb_image.h`) | **MIT OR Unlicense** | Runtime, launcher | `psxrecomp/runtime/licenses/stb_image-NOTICES.txt` |
| **xxHash** | Yann Collet (`Cyan4973/xxHash`) | v0.8.3 (`xxhash.h`, SHA-256 `17973c0dc49d9854ca26caa191f0e12f7a424b68858d9a78de3860d959d85e4b`) | **BSD-2-Clause** | Runtime | `psxrecomp/runtime/licenses/xxhash-NOTICES.txt` |
| **libwebp** (static decoder only) | Google Inc. & WebM contributors | `v1.6.0` (`4fa21912338357f89e4fd51cf2368325b59e9bd9`, archive SHA-256 `923f3382a47a2af185c3240c954cf004428b237bd7317413a95146d01eb4b94b`) | **BSD-3-Clause** (+ WebM patent grant) | Runtime, launcher (static decoder) | `psxrecomp/runtime/licenses/libwebp-NOTICES.txt` |
| **FidelityFX Super Resolution 1.0 (FSR 1)** | Advanced Micro Devices, Inc. | GLSL EASU/RCAS port of `ffx_fsr1.h` | **MIT** | Runtime shaders | `psxrecomp/runtime/licenses/FidelityFX-FSR1-LICENSE.txt` |
| **xBR Texture Filter** | Hyllian (`sergiogdb@gmail.com`) | Adaptation in `runtime/src/gpu_gl_renderer.c` | **MIT** | Runtime shaders | Reproduced in `THIRD_PARTY_ATTRIBUTION.md` & Section 4 below |
| **ShadowVerifier & Color Science Core** | JRickey (`JRickey/gba-recomp`) | C port in `audio_shadow.*`, `color_lut.*` | **MIT OR Apache-2.0** | Runtime | Attribution in `THIRD_PARTY_ATTRIBUTION.md` |
| **retcomm-studio** (`probe_disc.py`, `verify_disc_set.py`) | Alex Vanderveen (`RetroPortingToolKit/Retro-Studio`) | Commit `06bb918b` | **MIT** | Tooling / local import scripts | Attribution in `THIRD_PARTY_ATTRIBUTION.md` |
| **rabbitizer** | Decompollaborate (`Decompollaborate/rabbitizer`) | Vendored (`recompiler/lib/rabbitizer/`) | **MIT** | **Recompiler CLI (`psxrecomp-game.exe`, `psxrecomp-bios.exe`)** | `psxrecomp/recompiler/lib/rabbitizer/LICENSE` (**MUST ship if recompiler CLI is in local-build kit!**) |
| **ELFIO** | Serge Lamikhov-Center (`serge1/ELFIO`) | Vendored (`recompiler/lib/ELFIO/`) | **MIT** | **Recompiler CLI** | `psxrecomp/recompiler/lib/ELFIO/LICENSE.txt` (**MUST ship if recompiler CLI is in local-build kit!**) |
| **{fmt}** | Victor Zverovich (`fmtlib/fmt`) | Vendored (`recompiler/lib/fmt/`) | **MIT** | **Recompiler CLI** | `psxrecomp/recompiler/lib/fmt/LICENSE.rst` (**MUST ship if recompiler CLI is in local-build kit!**) |
| **libjuice** | Paul-Louis Ageneau (`paullouisageneau/libjuice`) | `v1.7.2` (SHA-256 `75159867c4a5a689a6559e11aa0d30c9eba12ce73a4ae3d898b521467e1f635d`) | **MPL-2.0** | Runtime (static, unchanged, through `recomp-net`) | `licenses/libjuice-MPL-2.0.txt` |
| **OpenXR-SDK** (+ JsonCpp) | Khronos Group Inc. | Tag `b76b80adaf65ac3ad6cc1ce61974fb29a5d02352` (`c15d38cb4b`) | **Apache-2.0** (+ JsonCpp MIT) | **NOT LINKED** (`PSX_OPENXR=OFF`) | Not required while excluded; `OpenXR-SDK-NOTICES.txt` if ever enabled |
| **TinyCC (TCC)** | Fabrice Bellard & contributors | Not vendored (`0.9.27` external only) | **LGPL-2.1** | **NOT USED** (RetComM Clang/LLD used instead) | If ever adopted as subprocess compiler, MUST ship `TinyCC-LICENSE.txt` + `COPYING` |

### 2.3 recomp-ui
- **Upstream Repository:** `https://github.com/RetroPortingToolKit/recomp-ui.git`
- **Pinned Commit:** `e27061e40c3ca64a8eef174adc7e179534e87633`
- **Core License:** **MIT** (`recomp-ui/LICENSE`, Copyright (c) 2026 Matthew Stanley).
- **Embedded Third-Party Code:**
  - **Dear ImGui** (`recomp-ui/src/third_party/imgui/`): **MIT** (`LICENSE.txt`, Copyright (c) 2014–2025 Omar Cornut).
  - **tinyfiledialogs** (`recomp-ui/src/third_party/tinyfiledialogs.c`, `recomp-ui/src/third_party/tinyfiledialogs.h`):
    - **Version:** `v3.21.3` (2026-02-12), compiled directly into `recomp-ui` via `recomp-ui/recomp_ui.cmake:242`.
    - **Author / Upstream:** Guillaume Vareille (`http://tinyfiledialogs.sourceforge.net`, `http://ysengrin.com`).
    - **License:** **Zlib License** (`SPDX-License-Identifier: Zlib`, Copyright (c) 2014–2025 Guillaume Vareille).
    - **Pinned Digests:**
      - `tinyfiledialogs.c`: SHA-256 `4812d64eef35b196c813d4b1d12e59b4617d8e30b2aa4a9db4b2ab845a027f6d`
      - `tinyfiledialogs.h`: SHA-256 `678e020ed6d8225f99a2c7cc47709b623f7f320e7ea2cfc892d2140e8527172d`
    - **Obligation:** Retain origin attribution / Zlib license notice in documentation & source distributions (`THIRD_PARTY_NOTICES.md` and `licenses/`).
  - **stb_image_write.h** (`recomp-ui/src/third_party/stb_image_write.h`):
    - **Version:** `v1.16`, compiled into `recomp-ui` via `#define STB_IMAGE_WRITE_IMPLEMENTATION` in `recomp-ui/src/common/launcher_debug.c` (line 14).
    - **Author / Upstream:** Sean Barrett (`http://nothings.org/stb`).
    - **License:** **Public Domain (Unlicense) OR MIT** dual-license (Copyright (c) 2017 Sean Barrett; full dual-license text embedded in header lines 1684–1724; copy also present at `psxrecomp/tools/release/licenses/static/stb-image-write-stb_image_write-LICENSE.txt`).
    - **Pinned Digest:** `stb_image_write.h` SHA-256 `17f339e7582ff4d4d56e40b0e87d77eda8d8f8e62806278ddf8fcf0b8b3d9a84`.
    - **Obligation:** Retain dual MIT / Public Domain attribution in `THIRD_PARTY_NOTICES.md` and `licenses/`.
- **Bundled Font & Image Assets (Selective Allowlist Only — Never Copy Full `recomp-ui/assets/`!):**
  - `LatoLatin-Regular.ttf`, `LatoLatin-Bold.ttf` (Lato 2.015 Latin subset): **SIL OFL-1.1** (Copyright (c) 2010–2015 Łukasz Dziedzic, Reserved Font Name "Lato"). Permitted if shipped with OFL-1.1 notice.
  - `NotoSansSymbols2-Regular.ttf`: **SIL OFL-1.1** (Copyright © The Noto Project Authors). Permitted if shipped with OFL-1.1 notice.
  - `flags.png` (`recomp-ui/assets/common/img/flags.png`, rendered from Noto Color Emoji): **SIL OFL-1.1** (Copyright © The Noto Project Authors; notice `recomp-ui/assets/common/img/NOTICE.md`).
  - `OpenMoji-black-glyf.ttf`: **CC BY-SA 4.0** (Copyright © OpenMoji Project). **EXCLUDED by default** (see Review Item #4 and Section 2.10).
  - `assets/consoles/{gamecube,n64,ps2,vb}/*`: Unrelated console sample assets. **EXCLUDED** per Plan Section 11.

### 2.4 OpenBIOS
- **Upstream:** PCSX-Redux (`https://github.com/grumpycoders/pcsx-redux`, `src/mips/openbios`) + `uC-sdk` (`https://github.com/grumpycoders/uC-sdk`) + `nugget` PR #418 memory card fix.
- **Exact Pins (`psxrecomp/bios/OpenBIOS.toml`):**
  - `pcsx-redux`: `55fbf0468345acfbe5512628a3be5c0cfe3f22e7`
  - `nugget#418`: `8dba278a36567fb2211c262009763dea9d7e3297`
  - `uC-sdk`: `69e06871824e2d62069487a7426ded09090ceb69`
- **Pinned Image Digests:**
  - `psxrecomp/bios/openbios.bin`: SHA-256 `be97ad279c0330d4ab77334c922da3c869e5792078bbd321654d02f0303e491e`
  - `psxrecomp/bios/OpenBIOS.LICENSE`: SHA-256 `25b1cc3e7f9a86f3d2877d6101c5c226c983507741200a0b3cff954b2a1654ba`
  - `psxrecomp/bios/OpenBIOS.toml`: SHA-256 `c88de6dffd38db3e85813f1d848b56d5b11cf3e9d483e3a73b3aa6574bf7060b`
- **License:** **MIT** (Copyright (c) 2019 PCSX-Redux authors) + permissive non-reciprocal `uC-sdk` attribution (`psxrecomp/bios/OpenBIOS.LICENSE`).
- **Required Notice:** `OpenBIOS.LICENSE` MUST ship alongside `openbios.bin` in every public distribution.

### 2.5 libchdr
- **Upstream:** `https://github.com/rtissera/libchdr`
- **Exact Pin:** Commit `6cde5348eb118da3baf94f75a69577a005a484fd`
- **Source Archive:** `psxrecomp/third_party/libchdr-6cde5348eb118da3baf94f75a69577a005a484fd.tar.gz`, SHA-256 `a222b1f1c842f988c2aad51e5f56ba94a423ed87ccab71f1abdb757caa7444f5`
- **Built Windows DLL:** `tools/psxrecomp-win64/libchdr.dll`, SHA-256 `91a9670eecac1a843a7dbcf0071e1e71d134aec486ac491d94c762f3cea52157`
- **Licenses:**
  - `libchdr`: **BSD-3-Clause** (Copyright Romain Tisserand)
  - Bundled `Zstandard 1.5.7`: Dual **BSD-3-Clause** / GPL-2.0 (Copyright (c) Meta Platforms, Inc. and affiliates; redistributed under BSD-3-Clause)
  - Bundled `miniz 3.1.1`: **MIT** (Copyright 2010–2014 Rich Geldreich, Tenacious Software LLC, RAD Game Tools, Valve Software)
  - Bundled `LZMA SDK 25.01`: **Public Domain**
- **Required Notice:** `psxrecomp/runtime/licenses/libchdr-NOTICES.txt` MUST ship in `licenses/`.

### 2.6 SDL3 & zlib
- **SDL3 `3.4.10`:**
  - Upstream: `https://github.com/libsdl-org/SDL/releases/download/release-3.4.10/SDL3-3.4.10.tar.gz`
  - Source archive SHA-256: `12b34280415ec8418c864408b93d008a20a6530687ee613d60bfbd20411f2785`
  - Staged static library `tools/retcomm-win64/deps/lib/libSDL3.a` SHA-256: `5316825fd642510c380fd9ddccdd03602c99a0f3b5126867b23b994e8a9a4943`
  - License: **zlib License** (Copyright (C) 1997–2026 Sam Lantinga).
- **zlib `1.3.1`:**
  - Upstream: `https://github.com/madler/zlib/releases/download/v1.3.1/zlib-1.3.1.tar.gz`
  - Source archive SHA-256: `9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23`
  - Staged static library `tools/retcomm-win64/deps/lib/libz.a` SHA-256: `ab6f6cf41c6a0b0778a1dbab1c273dd728f1ac2e5ccd8815a893a5e73d7df15d`
  - License: **zlib License** (Copyright (C) 1995–2022 Jean-loup Gailly and Mark Adler).

### 2.7 SDL_GameControllerDB
- **Upstream:** `https://github.com/mdqinc/SDL_GameControllerDB.git`
- **Pinned Commit:** `3fcd764d7663159540146fc2840e044938581c1e`
- **Files:**
  - `vendor/SDL_GameControllerDB/gamecontrollerdb.txt` — SHA-256 `67c611e76b69dbd5fd5752aa93311d525e5719280d65993db85987ec8771dcc7`
  - `vendor/SDL_GameControllerDB/LICENSE` — SHA-256 `6b8da877f518bae3e261b2613754cc97e916f20001c5499b4cea6680ac6d1e1b`
- **License:** **zlib License** (Copyright (C) 1997–2025 Sam Lantinga).
- **Note:** Only `gamecontrollerdb.txt` + its `LICENSE` may be staged into the public kit; do NOT ship the entire `vendor/` directory.

### 2.8 RetComM Toolchain Redistributable Compiler/Runtime Pieces
- **Upstream Pack:** `https://github.com/RetroPortingToolKit/RetroPorting-Toolchains/releases/tag/v1.0.14` (`cmake-clang-v1` v1.0.14, `llvm-mingw-ucrt` Windows x64).
- **Manifest:** `tools/retcomm-win64/retcomm-toolchain.json`, SHA-256 `c5f4f23b0882c0629059a7e008cb6a865edc4b19845115075dd20afce20b6032`.
- **Component Pins & Exact Redistributable Piece Digests (x86_64 Windows UCRT only):**
  - **LLVM / Clang / LLD `22.1.8`** (**Apache-2.0 WITH LLVM-exception** + legacy UIUC/NCSA, notice `tools/retcomm-win64/LICENSE.TXT`):
    - `clang.exe`: `a8b7a614eeadd9105f814be3701a7f312cda4cea51751b75b408c16100c94e85`
    - `clang-22.exe`: `870a1393b07b9debf407cfdad19f6d4680da32a213c33d0a6eb6ae7e8c8171a1`
    - `ld.lld.exe`: `ebc594a240cd325f1ea8b865ee88da0d004e94ea31eb1fc3f7f8f0ff8d93f58f`
    - `libLLVM-22.dll`: `1e2aed1785cedbbb6f19338eac72257649bab60157e044d0435883871a2f58af`
    - `libclang-cpp.dll`: `df189bb471795cd9c65958374d75356578c383ecb198bab1c248f281dfab3d6e`
    - `libc++.dll`: `952b41b1370ddb5e7299cc9fcefce2ad8c2021409948b057ec4d903c03760b6c`
    - `libunwind.dll`: `8d9f60801f50c0a6cb7beb7fd2e121f98bf39ebe40e6c7e07a8a39fccb817c03`
  - **MinGW-w64 Runtime, winpthreads & Wine-Derived DirectX Headers (`llvm-mingw` `20260616`):**
    - `libwinpthread-1.dll`: `849d176464140e0705bd4fdec6974a1d6efeba20efebc13a364c58b7bf0ba594` — **MIT + BSD-3-Clause** (Copyright (c) 2011 mingw-w64 project; Copyright (C) 2010 Lockless Inc.; notice `COPYING.winpthreads.txt`).
    - Static MinGW-w64 CRT & math/string runtime: **ZPL-2.1 / BSD / MIT / ISC / Public Domain** (notices in `COPYING.MinGW-w64-runtime.txt` — MUST be shipped whenever binaries statically link MinGW-w64 CRT).
    - **Wine-Derived LGPL-2.1 DirectX / COM Headers (`tools/retcomm-win64/include/`):** 88 top-level `.h` headers in `tools/retcomm-win64/include/` carry Wine **GNU LGPL-2.1-or-later** copyright headers, specifically including DirectX / multimedia headers **`d3d.h`**, **`ddraw.h`**, **`dinput.h`**, **`dplay.h`**, **`dsound.h`**, **`wia.h`**, and **`xinput.h`**, alongside the MinGW-w64 Wine-compatibility helper **`_mingw_dxhelper.h`** (Public Domain, part of the mingw-w64 runtime package). As documented in `COPYING.MinGW-w64.txt` ("DirectX and DDK headers") and `COPYING.MinGW-w64-runtime.txt` ("Headers and IDLs imported from Wine"), compiling against these headers falls under LGPL-2.1 Section 5 paragraph 4 (structure layouts/macros/short inlines do not impose LGPL on compiled objects), **but redistributing the Wine-derived `.h` files themselves in the offline local-build kit triggers a `COPYING.LGPLv2.1` notice obligation** (see Review Item #5).
- **Developer-Only & GPL-Licensed Pieces EXCLUDED from Public Distribution:**
  - Cross-architecture toolchains (`aarch64-w64-mingw32`, `arm64ec-w64-mingw32`, `armv7-w64-mingw32`, `i686-w64-mingw32`), GPL-licensed utilities (`busybox` / `busybox.exe`, `ccache` / `ccache.exe`, `mingw32-make` / `mingw32-make.exe`, `gendef` / `gendef.exe`), `lldb*`, `clangd`, `clang-tidy`, `cmake`, `ninja`, `python` (unless a verified minimal standalone build worker requires a specific pinned component), and all developer tools (`tools/mame`, `tools/ghidra_12.2_PUBLIC`, `tools/pcsx-redux-win64`, `tools/disc`, `tools/research`).

### 2.9 Khronos Vulkan Headers & SPIR-V Tools / SDK (Build-Time & Optional Dev-Build Tooling)
- **Components & Provenance:**
  - **Khronos Vulkan Headers (`<vulkan/vulkan.h>`):** Copyright 2015–2026 The Khronos Group Inc. — **Apache-2.0 OR MIT** (`SPDX-License-Identifier: Apache-2.0 OR MIT`). Conditionally included via `__has_include(<vulkan/vulkan.h>)` in `src/remaster/tk_vk_rt.h` and by the optional `psxrecomp/runtime` Vulkan backend when `PSX_ENABLE_VULKAN=ON`.
  - **Shaderc `glslc`** (`v2026.4`, bundled with LunarG Vulkan SDK `1.4.363.0`): **Apache-2.0** (Google LLC & contributors; includes `glslang` `11.1.0` under BSD-3-Clause / Apache-2.0 / MIT). Invoked at build/verification time by `tools/remaster/compile_shaders.py` (`--target-env=vulkan1.3`) to compile original remaster GLSL shaders (`src/render/shaders/*.{vert,frag,comp}`).
  - **Khronos SPIRV-Tools `spirv-val`** (`v2026.4`, bundled with LunarG Vulkan SDK `1.4.363.0`): **Apache-2.0** (The Khronos Group Inc. & contributors). Invoked by `tools/remaster/compile_shaders.py` to validate every compiled `.spv` module.
  - **LunarG Vulkan SDK (`1.4.363.0`):** Open-source aggregation (predominantly Apache-2.0 / MIT, per `C:\VulkanSDK\1.4.363.0\Licenses\LICENSE.txt`).
- **Distribution Scope & Obligations:**
  - **Not redistributed in the offline player local-build kit:** `packaging/build_kit.py` explicitly clears `VULKAN_SDK` from the environment. The runtime is built with `PSX_ENABLE_VULKAN=ON` and finds the driver's own loader at run time, so no Vulkan SDK binaries (`glslc`, `spirv-val`, layers, or loaders) are bundled into public packages.
  - Original `.spv` binaries compiled from our own `src/render/shaders/` sources carry no copyleft obligation from `glslc` / `spirv-val`; Apache-2.0 / MIT attribution for Khronos Vulkan Headers and SPIR-V Tools is recorded here and in root `THIRD_PARTY_NOTICES.md`.

### 2.10 Confirmed Exclusions — Zero GPL Tools, Zero ShareAlike Assets & Zero `references/` Code
The following components are **verified EXCLUDED** from the public host binary, runtime static libraries, and offline local-build kit (enforced by `packaging/allowlist.json` and `packaging/build_kit.py` preflight/postflight gates):

| Excluded Component | License / Legal Status | Exclusion Enforcement & Verification |
|---|---|---|
| **`busybox` (`busybox.exe`)** | GPL-2.0 | Excluded from kit toolchain staging; blocked by `build_kit.py` `FORBIDDEN_PATH_TOKENS` / `FORBIDDEN_BASENAMES` (`gpl_tools_present = false`). |
| **`ccache` (`ccache.exe`)** | GPL-3.0 | Disabled during clean-kit build; never staged; blocked by `build_kit.py` (`gpl_tools_present = false`). |
| **`mingw32-make` (`mingw32-make.exe`)** | GPL-3.0 | Never staged into kit; blocked by `build_kit.py` (`gpl_tools_present = false`). |
| **`gendef` (`gendef.exe`)** | GPL-3.0-or-later | Never staged into kit; blocked by `build_kit.py` (`gpl_tools_present = false`). |
| **`recomp-audio::aurora-gpl`** | GPL-3.0-or-later | Target unlinked (MIT `recomp-audio::core` / `session` only); symbol-audited across all compiled `.a` archives (`aurora_gpl_present = false`). |
| **`OpenMoji-black-glyf.ttf`** | CC BY-SA 4.0 (ShareAlike) | Explicitly excluded from font staging; blocked by `allowlist.json` (`OpenMoji*`) and `build_kit.py` (`openmoji_present = false`). |
| **`references/` repositories** | Unlicensed (no grant) or GPL/LGPL | Local gitignored study checkouts only; `references/` is in `allowlist.json` `forbidden_directories` and `build_kit.py` `FORBIDDEN_PATH_TOKENS`. **Zero** source files, headers, shaders, scripts, patches, or assets from `references/` are compiled, linked, or distributed. |

---

## 3. Mandatory License Review Items & Red Flags

> [!WARNING]
> All items below MUST be reviewed and signed off before any public distribution is published.

### Review Item #1 — PolyForm Noncommercial 1.0.0 + `PERMISSIONS.md` (`psxrecomp` & `recomp-image-core`)
- **Risk:** `psxrecomp` (`76458d9698`) and its submodule `recomp-image-core` (`43ffef5574`) are licensed under **PolyForm Noncommercial License 1.0.0**, NOT an OSI-approved permissive license.
- **Obligations:**
  1. Distribution MUST remain **strictly noncommercial** and **free to access** (no paid copies, paid early access, paywalled updates, or paid game content). Voluntary donations/tips/ads that do not gate access are permitted under Matthew Stanley's `PERMISSIONS.md` standing grant.
  2. Every public distribution MUST ship BOTH `LICENSE` (PolyForm Noncommercial 1.0.0 text or URL) AND `PERMISSIONS.md` (or URL) alongside `THIRD_PARTY_ATTRIBUTION.md`.
  3. Notice that `recomp-image-core` includes contributions from Alexandros Mandravillis, Alex Vanderveen, and Pegasus under PolyForm-NC 1.0.0 whose terms are not overridden by Matthew Stanley's MIT grant (`recomp-image-core/LICENSE-SCOPE.md`).
  4. Any commercial use requires separate written permission from all relevant copyright holders.

### Review Item #2 — ZERO Code Copying from Unlicensed Reference Repositories
- **Hard Prohibition:**
  - `references/same-title/ThrillKillRecomp` (`https://github.com/unbalanced69/ThrillKillRecomp`, commit `e46866664cd30bad11f8adc44a84432483610076`) has **NO top-level license grant** (`notices: []` in `docs/staging-lock.json`).
  - `references/ps1/xmen-mutant-academy-2-pc` (`https://github.com/GTTeancum/xmen-mutant-academy-2-pc`, commit `fccfbd2f7a6db28900402b26a911187e5e349b95`) has **NO top-level license grant** (`notices: []`).
- **Rule:** Under default copyright law, public GitHub visibility grants **no license** to copy, modify, or redistribute code. **NEVER copy code, patches, scripts, shaders, or assets** from `references/same-title/ThrillKillRecomp` or `references/ps1/xmen-mutant-academy-2-pc`. Study behavior for architectural research only and implement all Thrill Kill title logic cleanly and independently unless explicit written license permission is obtained.

### Review Item #3 — Quarantine of Copyleft / Excluded Reference Projects & Optional Backends
- **Do NOT copy code from GPL/LGPL references:** `references/ps1/shaolin-recomp` (LGPL-2.1-or-later), `references/ps1/mgsone-recomp` (GPL), `references/architecture/PsyDoom` (GPL), `references/architecture/Zelda64Recomp` (GPL).
- **Keep optional copyleft/unused `psxrecomp` backends DISABLED:**
  - `recomp-audio::aurora-gpl` (GPL-3.0-or-later) — MUST NOT be linked; use only MIT `recomp-audio::core` and `recomp-audio::session`.
  - `OpenXR-SDK` (Apache-2.0) — MUST remain disabled (`PSX_OPENXR=OFF`).
  - `TinyCC` (LGPL-2.1) — NOT used (local-build kit uses RetComM Clang/LLD). If TinyCC is ever introduced as a fallback subprocess compiler, full LGPL-2.1 compliance (`TinyCC-LICENSE.txt`, `COPYING`, exact upstream source URL, subprocess isolation without linking `libtcc`) is mandatory.

### Review Item #4 — `recomp-ui` Font & Sample Asset Hygiene (CC BY-SA 4.0)
- `recomp-ui/assets/common/fonts/OpenMoji-black-glyf.ttf` is licensed under **CC BY-SA 4.0** (ShareAlike copyleft!).
- **Action:** Do NOT include `OpenMoji-black-glyf.ttf` or unrelated console assets (`gamecube`, `n64`, `ps2`, `vb`) in the public package. Ship only explicitly audited **SIL OFL-1.1** fonts (`LatoLatin-Regular.ttf`, `LatoLatin-Bold.ttf`, `NotoSansSymbols2-Regular.ttf`) with their full OFL-1.1 notice, or clean original vector glyphs. Never copy `recomp-ui/assets/` wholesale.

### Review Item #5 — RetComM Local-Build Kit Subset & Wine-Derived MinGW-w64 DirectX Headers (LGPL-2.1)
- `tools/retcomm-win64/x86_64-w64-mingw32/share/mingw32/COPYING.MinGW-w64-runtime.txt` and `COPYING.MinGW-w64.txt` note that **DirectX, DDK, and Wine-imported Windows headers/IDLs are licensed under GNU LGPL-2.1-or-later** (`COPYING.LGPLv2.1`), and that the Cephes math code (Copyright 1984–1998 Stephen L. Moshier) carries an informal BSD-like historical note.
- **Audited Wine/DirectX Headers in `tools/retcomm-win64/include/`:**
  - 88 top-level `.h` headers carry Wine **GNU LGPL-2.1-or-later** notices, including **`d3d.h`**, **`ddraw.h`**, **`dinput.h`**, **`dplay.h`**, **`dsound.h`**, **`wia.h`**, and **`xinput.h`** (together with the MinGW-w64 Public Domain Wine-compatibility helper **`_mingw_dxhelper.h`**).
  - Under LGPL-2.1 Section 5 paragraph 4 (cited verbatim in `COPYING.MinGW-w64.txt`), compiling generated C units against headers containing data structure definitions, macros, and short inline functions does **not** apply LGPL to the resulting object files.
  - **Missing `COPYING.LGPLv2.1` Notice Obligation:** `tools/retcomm-win64/x86_64-w64-mingw32/share/mingw32/` currently contains `COPYING`, `COPYING.MinGW-w64.txt`, `COPYING.MinGW-w64-runtime.txt`, `COPYING.winpthreads.txt`, and `COPYING.winstorecompat.txt`, but does **not** include the standalone `COPYING.LGPLv2.1` file referenced inside `COPYING.MinGW-w64.txt`. Because `packaging/build_kit.py` copies top-level `.h`/`.inl` files from `tools/retcomm-win64/include/`, those Wine LGPL-2.1 DirectX/COM headers are staged into the offline kit unless explicitly pruned.
- **Action:**
  1. Ship only the minimal pinned x86_64 compiler/linker/runtime files needed for local private compilation of generated C units (never copy `tools/retcomm-win64/` wholesale; strictly exclude GPL utilities `busybox`, `ccache`, `mingw32-make`, `gendef`).
  2. Always ship `LLVM-LICENSE.txt` (Apache-2.0 WITH LLVM-exception), `COPYING`, `COPYING.MinGW-w64.txt`, `COPYING.MinGW-w64-runtime.txt`, and `COPYING.winpthreads.txt` in `licenses/`.
  3. **Resolve the Wine LGPL-2.1 header obligation before public release** via one of two compliant options:
     - **Option A (Recommended — Prune Unused Wine Headers):** Restrict the staged kit's `x86_64-w64-mingw32/include/` set to minimal standard C / CRT + `psxrecomp/runtime/include/` headers and exclude all Wine LGPL-2.1 DirectX/COM headers (`d3d.h`, `ddraw.h`, `dinput.h`, `dplay.h`, `dsound.h`, `wia.h`, `xinput.h`, and the remaining Wine LGPL-2.1 `.h` files — generated MIPS C units do not include DirectX/COM headers).
     - **Option B (Bundle Full LGPL-2.1 Notice):** If Wine LGPL-2.1 headers remain in the staged kit, ship the complete verbatim **`licenses/COPYING.LGPLv2.1`** license text alongside `COPYING.MinGW-w64.txt` and `COPYING.MinGW-w64-runtime.txt` together with the pinned `llvm-mingw` / `mingw-w64` upstream source reference.

### Review Item #6 — Recompiler-Only MIT Notices (`rabbitizer`, `ELFIO`, `{fmt}`)
- `psxrecomp/THIRD_PARTY_ATTRIBUTION.md` notes that `rabbitizer`, `ELFIO`, and `{fmt}` (all MIT) are linked into `psxrecomp-game.exe` / `psxrecomp-bios.exe` and are NOT in `psxrecomp/runtime/licenses/` because standard releases only ship precompiled games.
- **Action:** Because our **zero-game-data** architecture ships `psxrecomp-game.exe` (and optionally `psxrecomp-bios.exe`) in the public local-build kit so players compile locally, the MIT license texts for **`rabbitizer`**, **`ELFIO`**, and **`{fmt}`** MUST be copied into the public package's `licenses/` directory!

### Review Item #7 — Third-Party Trademarks & Original Game Intellectual Property
- **Zero original game content:** Neither the public repository nor any public distribution may include any bytes from `Thrill Kill (USA) Full Uncensored [SLUS-00752]` (`tk-us-19981013-uncensored`) or any other Thrill Kill disc image (CHD, CUE, BIN, ISO, `SLUS_007.52`, `GAME.EXE`, `K*.BIN`, `PRACTICE.BIN`, `SYSTEM.CNF`, `.STR`, `.PSX`, `.SPR`, `.DAT`, `.VB`, `.VH`, generated C/object files, AOT caches, memory cards, or screenshots of game art).
- **Trademarks:** "Thrill Kill", "Paradox Development", "Virgin Interactive", "Electronic Arts", and "PlayStation" are trademarks of their respective owners. All mentions are nominative only; no affiliation or endorsement is implied. Free, noncommercial distribution does not by itself grant any third-party IP or trademark rights.

### Review Item #8 — libjuice (MPL-2.0) in the runtime
- libjuice is linked since online play is on. MPL-2.0 covers its own files only; it does not reach the rest of the program.
- **Obligations (MPL-2.0, sections 3.1 and 3.2):** everybody who gets the program must be told that it contains libjuice, under which licence, and how to get its source at no more than the cost of handing it out. `licenses/libjuice-MPL-2.0.txt` says so and names the archive with its SHA-256.
- The archive is used **unchanged**. Whoever changes a file of libjuice must publish the changed file under MPL-2.0 and correct that text.
- Every place that offers the program should offer `libjuice-v1.7.2.tar.gz` (SHA-256 `75159867c4a5a689a6559e11aa0d30c9eba12ce73a4ae3d898b521467e1f635d`) beside it, or keep the link to the upstream archive alive.

### Review Item #9 — NVIDIA DLSS SDK (NVIDIA RTX SDKs License) and AMD FSR SDK (MIT)
- `assets/upscalers/nvngx_dlss.dll` (SDK `v310.9.16`, SHA-256 `d00b5b0ab29c3ca101b70c3a5ecb3a01b7ef33766a3383a28a18623083e6123e`) is the **release** file, unchanged. NVIDIA allows handing it out only as a part of an application, under terms no weaker than its own, and only for NVIDIA cards. The development file (`lib/Windows_x86_64/dev`) must never be handed out.
- `assets/upscalers/amd_fidelityfx_loader_dx12.dll` and `amd_fidelityfx_upscaler_dx12.dll` (SDK `v2.4.0`, SHA-256 `e2191d3c0828be45eb8affd4e3ec0378f2293adc345b772a7170edcf3b021ecb` and `aad4fccccb29084a655f9a4f9f613bd22c8c03fb4a0f8840148cc6543b4ccace`) are MIT.
- `licenses/NVIDIA-DLSS-LICENSE.txt` and `licenses/AMD-FSR-LICENSE.txt` go with every package.
- **Credits (project owner's decision, 2026-12-24):** NVIDIA and AMD are credited in `README.md` only, not on a splash screen or in the game's credits. The NVIDIA RTX supplement, section 7.1 b, asks for the NVIDIA marks in those places too. Section 4 asks to tell NVIDIA before a **commercial** release.

---

## 4. Required Shipped Notice Checklist (`licenses/` Directory in Public Package)

Every public distribution MUST include root `THIRD_PARTY_NOTICES.md` and a `licenses/` directory containing at minimum:
1. `licenses/PSXRECOMP-LICENSE.txt` (copy of `psxrecomp/LICENSE`, PolyForm Noncommercial 1.0.0)
2. `licenses/PSXRECOMP-PERMISSIONS.md` (copy of `psxrecomp/PERMISSIONS.md`)
3. `licenses/PSXRECOMP-THIRD-PARTY-ATTRIBUTION.md` (copy of `psxrecomp/THIRD_PARTY_ATTRIBUTION.md`)
4. `licenses/recomp-ui-LICENSE.txt` (copy of `recomp-ui/LICENSE`, MIT)
5. `licenses/imgui-LICENSE.txt` (copy of `recomp-ui/src/third_party/imgui/LICENSE.txt`, MIT)
6. `licenses/tinyfiledialogs-LICENSE.txt` (Zlib license notice from `recomp-ui/src/third_party/tinyfiledialogs.h`, Copyright (c) 2014–2025 Guillaume Vareille)
7. `licenses/stb_image_write-LICENSE.txt` (Public Domain / MIT dual-license notice from `recomp-ui/src/third_party/stb_image_write.h`, Copyright (c) 2017 Sean Barrett)
8. `licenses/OpenBIOS-LICENSE.txt` (copy of `psxrecomp/bios/OpenBIOS.LICENSE`, MIT + uC-sdk)
9. `licenses/libchdr-NOTICES.txt` (copy of `psxrecomp/runtime/licenses/libchdr-NOTICES.txt`, BSD-3-Clause + Zstd + miniz + LZMA SDK)
10. `licenses/SDL3-LICENSE.txt` (copy of `tools/retcomm-win64/deps/share/licenses/SDL3/LICENSE.txt`, zlib)
11. `licenses/zlib-LICENSE.txt` (zlib 1.3.1 license notice)
12. `licenses/SDL_GameControllerDB-LICENSE.txt` (copy of `vendor/SDL_GameControllerDB/LICENSE`, zlib)
13. `licenses/json11-LICENSE.txt`, `licenses/toml11-NOTICES.txt`, `licenses/stb_image-NOTICES.txt`, `licenses/xxhash-NOTICES.txt`, `licenses/libwebp-NOTICES.txt`, `licenses/FidelityFX-FSR1-LICENSE.txt` (from `psxrecomp/runtime/licenses/`)
14. `licenses/rabbitizer-LICENSE.txt`, `licenses/ELFIO-LICENSE.txt`, `licenses/fmt-LICENSE.txt` (required because `psxrecomp-game.exe` / `psxrecomp-bios.exe` ship in the local-build kit)
15. `licenses/LLVM-LICENSE.txt` (copy of `tools/retcomm-win64/LICENSE.TXT`, Apache-2.0 WITH LLVM-exception)
16. `licenses/COPYING`, `licenses/COPYING.MinGW-w64.txt`, `licenses/MinGW-w64-runtime-COPYING.txt` (copies from `tools/retcomm-win64/x86_64-w64-mingw32/share/mingw32/`)
17. `licenses/COPYING.LGPLv2.1` (**REQUIRED** whenever Wine-derived LGPL-2.1 MinGW-w64 DirectX/COM headers — including `d3d.h`, `ddraw.h`, `dinput.h`, `dplay.h`, `dsound.h`, `wia.h`, `xinput.h` — remain staged in the offline local-build kit; omit only if all Wine LGPL-2.1 headers are excluded)
18. `licenses/winpthreads-COPYING.txt` (copy of `tools/retcomm-win64/x86_64-w64-mingw32/share/mingw32/COPYING.winpthreads.txt`)
19. `licenses/OFL-1.1-FONTS-NOTICE.md` + `LatoLatin-OFL-1.1.txt` + `Noto-OFL-1.1.txt` + `recomp-ui-img-NOTICE.md` (when `LatoLatin`, `NotoSansSymbols2`, or `flags.png` are bundled)
20. `licenses/recomp-net-LICENSE.txt`, `licenses/retcomm-rbengine-LICENSE.txt` (MIT) and `licenses/libjuice-MPL-2.0.txt` (MPL-2.0 with the offer of its source) for online play
21. `licenses/MetalMania-OFL-1.1.txt`, `licenses/Saira-OFL-1.1.txt` for the letters in `assets/hud`, `assets/ui` and `assets/prompts`
22. `licenses/NVIDIA-DLSS-LICENSE.txt`, `licenses/AMD-FSR-LICENSE.txt` for `assets/upscalers`
23. `licenses/LICENSES_LEDGER.md` (this ledger) and root `THIRD_PARTY_NOTICES.md` (including Khronos Vulkan Headers / SPIR-V Tools attribution for build-time shader/RT compilation)

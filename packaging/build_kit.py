#!/usr/bin/env python3
"""
build_kit.py -- Content-Free Local Compiler Kit Builder for Thrill Kill PC.

Configures and builds the generic, ZERO-game-data precompiled runtime static
library set (psxrecomp/runtime + recomp-ui + MIT OpenBIOS + generic title
hooks + static dependencies) and assembles the minimal, license-compliant
x86_64 LLVM/MinGW offline compiler kit in work/clean-kit/.

Never reads rom/, disc/, docs/evidence/, references/, retail Sony BIOSes,
or any generated game code. Never creates a ready/ user release package.
"""

from __future__ import annotations

import argparse
import datetime as dt
import fnmatch
import hashlib
import json
import os
import re
import shlex
import shutil
import stat
import subprocess
import sys
import tomllib
from pathlib import Path
from typing import Dict, Iterable, List, Optional, Sequence, Set, Tuple


REPO_ROOT = Path(__file__).resolve().parent.parent
DEFAULT_OUT_DIR = REPO_ROOT / "work" / "clean-kit"
SCHEMA_PATH = REPO_ROOT / "packaging" / "kit_manifest_schema.json"

TARGET_ABI = "win64-x86_64-ucrt-abi1"
TITLE_KEY = "tk-us-19981013-uncensored"
PROFILE_DIR_REL = f"profiles/{TITLE_KEY}"
DISC_ALLOWLIST_REL = f"{PROFILE_DIR_REL}/disc_allowlist.json"
PROFILE_PROMPT_REGIONS_REL = f"{PROFILE_DIR_REL}/prompt_regions.json"
PROFILE_REMASTER_DIR_REL = f"{PROFILE_DIR_REL}/remaster"
REQUIRED_REMASTER_SHADER_COUNT = 15
REQUIRED_REMASTER_JSON_COUNT = 16
SONY_SCPH1001_SHA256 = "71af94d1e47a68c11e8fdb9f8368040601514a42a5a399cda48c7d3bff1e99d3"

# Matches LGPL license notices inside Wine-derived MinGW headers while never
# false-positiving on Win32 identifiers like `LOGPALETTE lgpl;` in wingdi.h.
LGPL_HEADER_RE = re.compile(r"(?i:Lesser General Public|Library General Public|LGPLv?[23])|\bLGPL\b")

# All title runtime plugin & helper modules compiled into runtime/lib/libtk_title_hooks.a.
TITLE_RUNTIME_HOOK_GLOBS = (
    "src/title/*.c",
    "src/title/*.cpp",
    "src/input/*.c",
    "src/ui/*.c",
    "src/ui/*.cpp",
    "src/render/*.c",
    "src/render/*.cpp",
    "src/remaster/*.c",
    "src/remaster/*.cpp",
    "src/audio/*.c",
)

# The remaster's own art under assets/, staged whole and copied next to the player's runtime.
ORIGINAL_ART_DIRS = ("fire", "gore", "grain", "hud", "ui")
# DLSS, DLAA and FSR. Not in Git: the makers' files are fetched and checked by tools/upscale/fetch_sdks.py, the game's
# own one is built by tools/upscale/build_bridge.py. The player's PC does not compile any of them.
UPSCALERS_DIR = "upscalers"
UPSCALER_FILES = {
    "tk_upscale.dll": ("thrill-kill-upscaler-bridge", "Project-Original; LicenseRef-NVIDIA-RTX-SDKs; MIT"),
    "nvngx_dlss.dll": ("nvidia-dlss", "LicenseRef-NVIDIA-RTX-SDKs"),
    "amd_fidelityfx_loader_dx12.dll": ("amd-fsr", "MIT"),
    "amd_fidelityfx_upscaler_dx12.dll": ("amd-fsr", "MIT"),
}

# Original remaster shader extensions staged from src/render/shaders/ when present
# (strictly matched to packaging/allowlist.json assets/shaders/**/* entries).
SHADER_SOURCE_EXTENSIONS = {
    ".glsl",
    ".spv",
    ".vert",
    ".frag",
    ".comp",
    ".rgen",
    ".rmiss",
    ".rchit",
    ".rahit",
    ".h",
}

# Authoritative extern "C" anchor symbol for every PSX_MOD_CONSTRUCTOR title plugin
# (and bootstrap anchor) inside libtk_title_hooks.a so static-archive linking
# (-Wl,-u,<sym>) unconditionally pulls every constructor into ThrillKillRuntime.exe.
REQUIRED_TITLE_HOOK_ANCHORS: Dict[str, str] = {
    "tk_bootstrap.c": "tk_bootstrap_title_key",
    "tk_title_glue.cpp": "tk_title_glue_bootstrap",
    "tk_runtime_hooks.c": "tk_runtime_hooks_init",
    "tk_audio_hq.c": "tk_kit_ctor_anchor_tk_audio_hq",  # has no symbol of its own: compiled again in a wrapper
    "tk_audio_plugin.c": "tk_audio_plugin_init",
    "tk_prompt_vram_plugin.c": "tk_prompt_vram_init",
    "tk_widescreen_plugin.c": "tk_ws_get_aspect_selection",
    "tk_presentation_provider.cpp": "tk_presentation_provider_activate",
    "tk_menu_provider.cpp": "tk_menu_provider_register",
    "tk_remaster_plugin.cpp": "tk_remaster_plugin_init",
    "tk_cheats_unlock.c": "tk_cheats_unlock_init",
    "tk_cheats_ai.c": "tk_cheats_ai_init",
    "tk_effects_live.cpp": "tk_effects_live_on_flip",
    "tk_fast_load.cpp": "tk_fast_load_init",
    "tk_front_live.cpp": "tk_front_wanted",
    "tk_gore_live.cpp": "tk_gore_live_active",
    "tk_match_rules.cpp": "tk_match_rules_default",
    "tk_menu_live.cpp": "tk_menu_on_vblank",
    "tk_net_catalog.c": "tk_kit_ctor_anchor_tk_net_catalog",  # has no symbol of its own: compiled again in a wrapper
    "tk_net_room.cpp": "_ZN5tknet4roomEv",
    "tk_timeline.cpp": "tk_timeline_saved",
    "tk_timeline_log.cpp": "tk_timeline_log_tick",
    "tk_warning_pages.c": "tk_warning_pages_off",
    "tk_words_live.cpp": "tk_words_wanted",
}

# Strict exclusion tokens (case-insensitive checks against every relative path).
FORBIDDEN_PATH_TOKENS = [
    "busybox",
    "ccache",
    "mingw32-make",
    "gendef",
    "aurora",
    "openmoji",
    "pcsx-redux",
    "chdman",
    "unidasm",
    "mkpsxiso",
    "dumpsxiso",
    "scph1001.bin",
    "slus_007.52",
    "practice.bin",
    "kape.bin",
    "kcan.bin",
    "kcnt.bin",
    "kdmn.bin",
    "kdoc.bin",
    "kdom.bin",
    "kfir.bin",
    "khaf.bin",
    "kimp.bin",
    "kjes.bin",
    "ktor.bin",
    "docs/evidence",
    "references/",
    "rom/",
    "disc/",
    "overlays_static.c",
    "_full_00.c",
    "stub_full",
    "stub_dispatch",
    "stub_overlays",
    "stub_tk_ov_fallback",
    "openxr-sdk",
    "openxr_loader",
    "tinycc",
    "tcc.exe",
]

# Exact basenames strictly forbidden anywhere in the kit (avoids false positives
# like psxrecomp-game.exe matching game.exe).
FORBIDDEN_BASENAMES = {
    "game.exe",
    "slus_007.52",
    "scph1001.bin",
    "busybox.exe",
    "ccache.exe",
    "mingw32-make.exe",
    "gendef.exe",
    "openmoji-black-glyf.ttf",
    "pcsx-redux.exe",
    "chdman.exe",
    "unidasm.exe",
    "mkpsxiso.exe",
    "dumpsxiso.exe",
    "shader_compile_report.json",
    "fntrace.h",
}

FORBIDDEN_EXTENSIONS = {
    ".chd",
    ".cue",
    ".mcd",
    ".mcr",
    ".pst",
    ".sav",
    ".idl",
    ".pyc",
}

# Symbols that MUST NOT be defined inside libpsxrt_core.a (they belong solely
# to the player-generated game dispatch / overlay units or OpenBIOS objects).
FORBIDDEN_CORE_SYMBOLS = {
    "psx_game_address_in_text",
    "psx_game_text_native_ok",
    "psx_game_text_native_ok_full",
    "psx_dispatch_game_compiled",
    "psx_game_is_function_entry",
    "psx_game_source_page_crc32",
    "psx_game_native_tail_enter",
    "psx_overlay_dispatch",
    "psx_overlay_static_can_dispatch",
    "psx_overlay_static_get_stats",
    "psx_overlay_static_entry_count",
    "psx_overlay_static_entry_stats",
    "_tk_kit_stub_full_anchor",
    "SCPH1001_psx_bios_backend",
    "OpenBIOS_psx_bios_backend",
}

REQUIRED_CORE_SYMBOLS = {
    "main",
    "psx_bios_builtin_registry",
    "psx_bios_builtin_registry_count",
    "psx_overlay_static_code_matches",
    "overlay_loader_codegen_hash",
    "psx_netplay_start",
    "psx_title_match_request",
}

# Online play: the archives that must be linked, by library name -> a symbol only the real library has.
# libjuice is bundled from the archive in psxrecomp/third_party (never downloaded).
REQUIRED_NET_LIBS: Dict[str, str] = {
    "recomp_net": "rnet_session_create",
    "retcomm_rbengine": "rbe_snap_ring_create",
    "juice": "juice_create",
}
LIBJUICE_ARCHIVE_REL = "psxrecomp/third_party/libjuice-v1.7.2.tar.gz"
LIBJUICE_ARCHIVE_SHA256 = "75159867c4a5a689a6559e11aa0d30c9eba12ce73a4ae3d898b521467e1f635d"

# The program is built on every player's PC and an online match compares its SHA-256, so the linker must
# not write the time into it. Mirrored in host/tk_build_worker.cpp and packaging/kit_compile_recipe.py.
REPRODUCIBLE_LINK_FLAG = "-Wl,--no-insert-timestamp"

# Trimmed x86_64-w64-mingw32/lib archive whitelist patterns (CRT + C/C++ runtime
# + Win32 import libraries needed for static .exe and Strategy B -shared DLLs).
MINGW_LIB_PATTERNS = [
    "*.o",
    "libc++.a",
    "libc++experimental.a",
    "libunwind.a",
    "libwinpthread.a",
    "libpthread.a",
    "libmingw32.a",
    "libmingwex.a",
    "libmingwthrd.a",
    "libmoldname.a",
    "libm.a",
    "libucrt.a",
    "libucrtbase.a",
    "libucrtapp.a",
    "libmsvcrt.a",
    "libapi-ms-win-crt-*.a",
    "libssp.a",
    "libssp_nonshared.a",
    "libchkstk.a",
    "libkernel32.a",
    "libuser32.a",
    "libgdi32.a",
    "libwinmm.a",
    "libimm32.a",
    "libole32.a",
    "liboleaut32.a",
    "libversion.a",
    "libuuid.a",
    "libadvapi32.a",
    "libsetupapi.a",
    "libshell32.a",
    "libdinput8.a",
    "libdxguid.a",
    "libopengl32.a",
    "libws2_32.a",
    "libiphlpapi.a",
    "libmfplat.a",
    "libmfreadwrite.a",
    "libmfuuid.a",
    "libdbghelp.a",
    "libcomdlg32.a",
    "libbcrypt.a",
    "libd2d1.a",
    "libdwrite.a",
    "libwindowscodecs.a",
    "libshlwapi.a",
    "libcomctl32.a",
    "libuxtheme.a",
    "libdwmapi.a",
    "liboleacc.a",
    "libpsapi.a",
    "libuserenv.a",
    "libnetapi32.a",
    "libsecur32.a",
    "libcrypt32.a",
    "libntdll.a",
    "libmsimg32.a",
    "libwinspool.a",
    "libhid.a",
    "libcfgmgr32.a",
    "libpowrprof.a",
    "libdxgi.a",
    "libd3d11.a",
    "libxinput*.a",
    "libdelayimp.a",
    "libSynchronization.a",
    "libsynchronization.a",
]

# Static libraries in lib/ -> component & SPDX-style license metadata.
PREBUILT_LIB_META: Dict[str, Tuple[str, str]] = {
    "libpsxrecomp_runtime.a": (
        "psxrecomp-runtime+recomp-ui+shared-cores+recomp-net+retcomm-rbengine+libjuice+libchdr+libwebp",
        "PolyForm-Noncommercial-1.0.0+PERMISSIONS.md; MIT; MPL-2.0 (libjuice); BSD-3-Clause; Public-Domain",
    ),
    "libopenbios.a": ("openbios", "MIT"),
    "libtk_title_hooks.a": ("thrill-kill-title-hooks", "Project-Original"),
    "OpenBIOS_full.o": ("openbios", "MIT"),
    "OpenBIOS_dispatch.o": ("openbios", "MIT"),
    "thrillkill_res.o": ("thrill-kill-branding+manifest", "Project-Original; PolyForm-Noncommercial-1.0.0"),
    "libSDL3.a": ("SDL3", "Zlib"),
    "libz.a": ("zlib", "Zlib"),
}


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            chunk = f.read(1024 * 1024)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def run_cmd(
    argv: Sequence[str],
    cwd: Path,
    env: Optional[Dict[str, str]] = None,
    label: str = "",
    capture: bool = False,
) -> subprocess.CompletedProcess:
    cmd_str = " ".join(str(a) for a in argv)
    if label:
        print(f"[build_kit] {label}")
    res = subprocess.run(
        [str(a) for a in argv],
        cwd=str(cwd),
        env=env,
        text=True,
        stdout=subprocess.PIPE if capture else None,
        stderr=subprocess.PIPE if capture else None,
    )
    if res.returncode != 0:
        if capture:
            if res.stdout:
                print(res.stdout, file=sys.stderr)
            if res.stderr:
                print(res.stderr, file=sys.stderr)
        raise RuntimeError(f"Command failed (exit {res.returncode}): {cmd_str}")
    return res


def rmtree_force(path: Path) -> None:
    if not path.exists():
        return

    def _onerror(func, p, _exc):
        try:
            os.chmod(p, stat.S_IWRITE)
            func(p)
        except OSError:
            pass

    shutil.rmtree(path, onerror=_onerror)


def copy_file(src: Path, dst: Path) -> None:
    if not src.is_file():
        raise FileNotFoundError(f"Required kit input missing: {src}")
    dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(src, dst)


def resolve_vulkan_sdk() -> Tuple[Path, Path, Path, Path]:
    """Resolve host Vulkan SDK root, include dir, glslc.exe, and spirv-val.exe.

    Used strictly at developer build time for compiling psxrecomp's embedded
    Vulkan backend shaders and Thrill Kill's 15 remaster SPIR-V shaders. Never
    leaks host SDK paths or binaries into the offline compiler kit.
    """
    candidates: List[Path] = []
    seen: Set[str] = set()

    def _add(p: Path) -> None:
        key = str(p).lower()
        if key not in seen and p.is_dir():
            seen.add(key)
            candidates.append(p)

    env_sdk = os.environ.get("VULKAN_SDK", "").strip()
    if env_sdk:
        _add(Path(env_sdk))
    _add(Path(r"C:\VulkanSDK\1.4.363.0"))
    sdk_parent = Path(r"C:\VulkanSDK")
    if sdk_parent.is_dir():
        for child in sorted(sdk_parent.iterdir(), reverse=True):
            _add(child)

    for sdk in candidates:
        inc_dir: Optional[Path] = None
        for inc_name in ("Include", "include"):
            cand_inc = sdk / inc_name
            if (cand_inc / "vulkan" / "vulkan.h").is_file():
                inc_dir = cand_inc
                break
        if inc_dir is None:
            continue

        bin_dir: Optional[Path] = None
        for bin_name in ("Bin", "bin"):
            cand_bin = sdk / bin_name
            if (cand_bin / "glslc.exe").is_file() and (cand_bin / "spirv-val.exe").is_file():
                bin_dir = cand_bin
                break
        if bin_dir is None:
            continue

        return (
            sdk.resolve(),
            inc_dir.resolve(),
            (bin_dir / "glslc.exe").resolve(),
            (bin_dir / "spirv-val.exe").resolve(),
        )

    raise RuntimeError(
        "Could not locate a complete Vulkan SDK with vulkan/vulkan.h, glslc.exe, and spirv-val.exe "
        "(checked VULKAN_SDK and C:\\VulkanSDK\\*)."
    )


def source_date_epoch() -> str:
    """Time of the last commit in seconds, or a fixed day outside a git checkout."""
    try:
        res = subprocess.run(["git", "log", "-1", "--format=%ct"], cwd=str(REPO_ROOT), text=True, capture_output=True)
        if res.returncode == 0 and res.stdout.strip().isdigit():
            return res.stdout.strip()
    except OSError:
        pass
    return "1767225600"


def make_build_env(toolchain_dir: Path, vulkan_sdk: Optional[Path] = None) -> Dict[str, str]:
    """Hermetic developer build environment using staged repo tools + build-time Vulkan SDK."""
    win_root = os.environ.get("SystemRoot", r"C:\Windows")
    path_entries = [
        str(toolchain_dir / "bin"),
        str(toolchain_dir / "python"),
        str(REPO_ROOT / "tools" / "psxrecomp-win64"),
        str(Path(win_root) / "System32"),
        win_root,
    ]
    env: Dict[str, str] = {}
    for keep in ("SYSTEMROOT", "SystemRoot", "WINDIR", "TEMP", "TMP", "COMSPEC", "NUMBER_OF_PROCESSORS", "OS"):
        if keep in os.environ:
            env[keep] = os.environ[keep]
    env["PATH"] = ";".join(path_entries)
    env["RETCOMM_TOOLCHAIN_DIR"] = str(toolchain_dir)
    env["PSXRECOMP_TOOLCHAIN_DIR"] = str(toolchain_dir)
    env["SDL3_DIR"] = str(toolchain_dir / "deps" / "lib" / "cmake" / "SDL3")
    env["ZLIB_ROOT"] = str(toolchain_dir / "deps")
    env["PSX_DEPS_OFFLINE"] = "1"  # never download a dependency; psxrecomp/third_party has them
    # clang takes __DATE__/__TIME__ (crash_trace.c's build name) from here: the same sources give the same archives.
    env["SOURCE_DATE_EPOCH"] = source_date_epoch()
    env["PYTHONDONTWRITEBYTECODE"] = "1"
    env["PYTHONUTF8"] = "1"
    # Preserve resolved VULKAN_SDK for CMake configure/build & remaster shader compilation only.
    if vulkan_sdk is not None:
        env["VULKAN_SDK"] = str(vulkan_sdk)
    else:
        env.pop("VULKAN_SDK", None)
    return env


def compile_remaster_shaders(
    stage_root: Path,
    toolchain_dir: Path,
    glslc_exe: Path,
    spirv_val_exe: Path,
    build_env: Dict[str, str],
) -> Path:
    """Compile all remaster GLSL shaders to SPIR-V and verify 100% pass spirv-val."""
    shader_src_dir = REPO_ROOT / "src" / "render" / "shaders"
    out_dir = stage_root / "remaster_shaders"
    out_dir.mkdir(parents=True, exist_ok=True)
    python_exe = toolchain_dir / "python" / "python.exe"
    compile_script = REPO_ROOT / "tools" / "remaster" / "compile_shaders.py"

    run_cmd(
        [
            python_exe,
            compile_script,
            "--shader-dir",
            str(shader_src_dir),
            "--out-dir",
            str(out_dir),
            "--glslc",
            str(glslc_exe),
            "--spirv-val",
            str(spirv_val_exe),
        ],
        cwd=REPO_ROOT,
        env=build_env,
        label="Compiling & validating remaster SPIR-V shaders via tools/remaster/compile_shaders.py",
    )

    report_path = out_dir / "shader_compile_report.json"
    if not report_path.is_file():
        raise RuntimeError(f"compile_shaders.py did not produce report: {report_path}")
    report = json.loads(report_path.read_text(encoding="utf-8"))

    total = int(report.get("total", 0))
    passed = int(report.get("passed", 0))
    compile_passed = int(report.get("compile_passed", 0))
    validate_passed = int(report.get("validate_passed", 0))
    failed = int(report.get("failed", -1))
    validate_enabled = bool(report.get("validate_enabled", False))

    if not validate_enabled:
        raise RuntimeError("Remaster shader compilation ran with spirv-val validation disabled")
    if total < REQUIRED_REMASTER_SHADER_COUNT:
        raise RuntimeError(
            f"Expected at least {REQUIRED_REMASTER_SHADER_COUNT} remaster shaders, found {total}"
        )
    if failed != 0 or passed != total or compile_passed != total or validate_passed != total:
        raise RuntimeError(
            f"Remaster shader validation FAILED: total={total} passed={passed} "
            f"compile_passed={compile_passed} validate_passed={validate_passed} failed={failed}"
        )

    shader_entries = report.get("shaders", [])
    if not isinstance(shader_entries, list) or len(shader_entries) != total:
        raise RuntimeError("shader_compile_report.json entries count mismatch")
    for entry in shader_entries:
        if not (entry.get("ok") is True and entry.get("compile_ok") is True and entry.get("validate_ok") is True):
            raise RuntimeError(f"Remaster shader failed validation: {entry.get('source')}")

    spv_files = sorted(p for p in out_dir.rglob("*.spv") if p.is_file())
    if len(spv_files) != total:
        raise RuntimeError(f"Expected {total} compiled .spv files in {out_dir}, found {len(spv_files)}")
    for spv in spv_files:
        if spv.stat().st_size <= 0:
            raise RuntimeError(f"Compiled SPIR-V shader is empty: {spv}")

    print(f"[build_kit] Verified {len(spv_files)}/{total} remaster SPIR-V shaders passed glslc + spirv-val.")
    return out_dir


def read_staging_pins() -> Dict[str, str]:
    pins = {
        "psxrecomp_commit": "76458d9698",
        "recomp_ui_commit": "e27061e40c",
        "toolchain_pack": "retcomm-cmake-clang-v1-1.0.14",
        "llvm_version": "22.1.8",
        "sdl3_version": "3.4.10",
        "zlib_version": "1.3.1",
    }
    tc_json = REPO_ROOT / "tools" / "retcomm-win64" / "retcomm-toolchain.json"
    if tc_json.is_file():
        data = json.loads(tc_json.read_text(encoding="utf-8"))
        if data.get("version"):
            pins["toolchain_pack"] = f"{data.get('pack', 'cmake-clang-v1')}-{data['version']}"
    lock_json = REPO_ROOT / "docs" / "staging-lock.json"
    if lock_json.is_file():
        text = lock_json.read_text(encoding="utf-8")
        m = re.search(r'"psxrecomp"[\s\S]{0,400}?"commit"\s*:\s*"([0-9a-f]{7,40})"', text)
        if m:
            pins["psxrecomp_commit"] = m.group(1)
        m = re.search(r'"recomp-ui"[\s\S]{0,400}?"commit"\s*:\s*"([0-9a-f]{7,40})"', text)
        if m:
            pins["recomp_ui_commit"] = m.group(1)
    return pins


def read_title_hooks() -> Tuple[str, List[Path], List[Path]]:
    """Return (version, all_title_runtime_sources, standalone_c_hook_sources).

    - all_title_runtime_sources: Every C/C++ title runtime module under src/
      compiled into runtime/lib/libtk_title_hooks.a (widescreen, uncapped
      presentation, Xbox VRAM prompts, audio, overlay-invalidation, PC settings,
      and bootstrap).
    - standalone_c_hook_sources: Minimal standalone C hook(s) listed in
      title.toml [build].hook_globs staged into kit/title/hooks/ for callers
      (such as host/tk_build_worker.cpp) that compile kit/title/hooks/*.c
      against runtime/include only.
    """
    title_toml = REPO_ROOT / "title.toml"
    version_file = REPO_ROOT / "VERSION"
    version = version_file.read_text(encoding="utf-8").strip() if version_file.is_file() else "0.1.0-dev"

    standalone_hooks: List[Path] = []
    bootstrap_c = (REPO_ROOT / "src" / "title" / "tk_bootstrap.c").resolve()
    if bootstrap_c.is_file():
        standalone_hooks.append(bootstrap_c)

    toml_globs: List[str] = []
    if title_toml.is_file():
        cfg = tomllib.loads(title_toml.read_text(encoding="utf-8"))
        toml_globs = list(cfg.get("build", {}).get("hook_globs", []))

    all_hooks_map: Dict[str, Path] = {}
    for g in (*toml_globs, *TITLE_RUNTIME_HOOK_GLOBS):
        for p in sorted(REPO_ROOT.glob(g)):
            if p.is_file():
                rel_key = p.resolve().relative_to(REPO_ROOT.resolve()).as_posix().lower()
                all_hooks_map[rel_key] = p.resolve()

    all_hooks = [all_hooks_map[k] for k in sorted(all_hooks_map)]
    if not all_hooks:
        raise RuntimeError("No title runtime hook sources matched TITLE_RUNTIME_HOOK_GLOBS under src/")
    return version, all_hooks, standalone_hooks


def parse_overlay_abi_constants(overlay_api_h: Path) -> Tuple[int, int]:
    txt = overlay_api_h.read_text(encoding="utf-8")
    m_abi = re.search(r"#define\s+PSX_OVERLAY_ABI_VERSION\s+(\d+)", txt)
    m_cg = re.search(r"#define\s+PSX_OVERLAY_CODEGEN_VER\s+(\d+)", txt)
    if not m_abi or not m_cg:
        raise RuntimeError(f"Could not parse overlay ABI/codegen constants from {overlay_api_h}")
    return int(m_abi.group(1)), int(m_cg.group(1))


def pregenerate_openbios(stage_build: Path, toolchain_dir: Path, build_env: Dict[str, str]) -> str:
    psxrecomp_root = REPO_ROOT / "psxrecomp"
    openbios_toml = psxrecomp_root / "bios" / "OpenBIOS.toml"
    openbios_bin = psxrecomp_root / "bios" / "openbios.bin"
    bios_exe = REPO_ROOT / "tools" / "psxrecomp-win64" / "psxrecomp-bios.exe"
    cmake_exe = toolchain_dir / "bin" / "cmake.exe"

    # Verify MIT OpenBIOS SHA-256 against OpenBIOS.toml pin.
    toml_data = tomllib.loads(openbios_toml.read_text(encoding="utf-8"))
    expected_sha = toml_data["program"]["image"]["sha256"].lower()
    if not toml_data["program"]["image"].get("redistributable", False):
        raise RuntimeError("OpenBIOS.toml does not declare redistributable = true")
    actual_sha = sha256_file(openbios_bin).lower()
    if actual_sha != expected_sha:
        raise RuntimeError(f"openbios.bin SHA-256 mismatch: {actual_sha} != {expected_sha}")
    if actual_sha == SONY_SCPH1001_SHA256:
        raise RuntimeError("Refusing to build: BIOS image matches retail Sony SCPH-1001!")

    gen_bios_dir = stage_build / "generated" / "bios"
    gen_bios_dir.mkdir(parents=True, exist_ok=True)

    run_cmd(
        [
            bios_exe,
            "--config",
            str(openbios_toml),
            "--rom",
            str(openbios_bin),
            "--out-dir",
            str(gen_bios_dir),
        ],
        cwd=psxrecomp_root,
        env=build_env,
        label="Generating MIT OpenBIOS C sources via psxrecomp-bios.exe",
    )

    # Stamp OpenBIOS.emitter.sha so GenerateOpenBios.cmake hits cache cleanly.
    fp = run_cmd(
        [
            cmake_exe,
            f"-DROOT={psxrecomp_root.as_posix()}",
            f"-DPROFILE={openbios_toml.as_posix()}",
            f"-DRECOMP_SHARED_CORE_ROOT={(psxrecomp_root / 'external' / 'shared-cores').as_posix()}",
            "-P",
            str(psxrecomp_root / "tools" / "bios_emitter_fingerprint.cmake"),
        ],
        cwd=psxrecomp_root,
        env=build_env,
        label="Computing OpenBIOS emitter fingerprint",
        capture=True,
    )
    (gen_bios_dir / "OpenBIOS.emitter.sha").write_text(fp.stdout.strip() + "\n", encoding="utf-8")
    return actual_sha


def read_net_settings() -> str:
    """The lobby address of title.toml [build]; refuses to build while the title has netplay off or the address is a real one."""
    build = tomllib.loads((REPO_ROOT / "title.toml").read_text(encoding="utf-8")).get("build", {})
    if build.get("netplay") is not True:
        raise RuntimeError("title.toml [build].netplay must be true: the kit is built with online play")
    url = str(build.get("lobby_url", ""))
    if not re.fullmatch(r"ws://127\.0\.0\.1:\d{1,5}", url):
        raise RuntimeError(
            f"title.toml [build].lobby_url is '{url}': it must be a dead loopback address, the game uses its own server setting"
        )
    return url


def write_synthetic_cmake_project(
    stage_src: Path,
    version: str,
    title_hooks: Sequence[Path],
    vulkan_sdk: Path,
) -> None:
    """Write a 100% content-free synthetic CMake project driving runtime.cmake."""
    stub_dir = stage_src / "stub_game"
    stub_dir.mkdir(parents=True, exist_ok=True)

    (stub_dir / "STUB_full_00.c").write_text(
        "/* Content-free kit build stub -- NEVER archived into libpsxrt_core.a */\n"
        '#include "psx_native_span.h"\n'
        "/* psx-direct-memory-v1 */\n"
        "/* psx-observation-edge-v1 */\n"
        "/* psx-pgxp-dataflow-v2 */\n"
        "/* psx-pgxp-demand-regions-v2; psx-pgxp-operations-v2 */\n"
        "void _tk_kit_stub_full_anchor(void) {}\n",
        encoding="utf-8",
    )

    (stub_dir / "STUB_dispatch.c").write_text(
        "/* Content-free kit build stub -- NEVER archived into libpsxrt_core.a */\n"
        '#include "psx_runtime.h"\n'
        '#include "psx_static_calls.h"\n'
        "/* PSX_NATIVE_TAIL_GAME_V1 */\n"
        "int psx_game_address_in_text(uint32_t a) { (void)a; return 0; }\n"
        "int psx_game_text_native_ok(uint32_t a) { (void)a; return 0; }\n"
        "int psx_game_text_native_ok_full(uint32_t a) { (void)a; return 0; }\n"
        "int psx_dispatch_game_compiled(CPUState *c, uint32_t a) { (void)c; (void)a; return 0; }\n"
        "int psx_game_is_function_entry(uint32_t a) { (void)a; return 0; }\n"
        "const uint32_t *psx_game_source_page_crc32(uint32_t *n, uint32_t *lo, uint32_t *len) {\n"
        "    if (n) *n = 0; if (lo) *lo = 0; if (len) *len = 0; return 0;\n"
        "}\n",
        encoding="utf-8",
    )

    (stub_dir / "STUB_tk_ov_fallback.c").write_text(
        "/* Content-free 0-entry static overlay fallback -- archived into libpsxrt_overlay_fallback.a */\n"
        '#include "cpu_state.h"\n'
        "int psx_overlay_dispatch(CPUState *c, uint32_t a) { (void)c; (void)a; return 0; }\n"
        "int psx_overlay_static_can_dispatch(uint32_t a) { (void)a; return 0; }\n"
        "void psx_overlay_static_get_stats(uint64_t *a, uint64_t *b, uint64_t *c, uint64_t *d) {\n"
        "    if (a) *a = 0; if (b) *b = 0; if (c) *c = 0; if (d) *d = 0;\n"
        "}\n"
        "uint32_t psx_overlay_static_entry_count(void) { return 0u; }\n"
        "int psx_overlay_static_entry_stats(uint32_t i, uint32_t *a, uint32_t *v, uint64_t *h) {\n"
        "    (void)i; (void)a; (void)v; (void)h; return 0;\n"
        "}\n",
        encoding="utf-8",
    )

    psxrecomp_fwd = (REPO_ROOT / "psxrecomp").as_posix()
    recomp_ui_fwd = (REPO_ROOT / "recomp-ui").as_posix()
    repo_src_fwd = (REPO_ROOT / "src").as_posix()
    icon_fwd = (REPO_ROOT / "assets" / "branding" / "ThrillKill.ico").as_posix()
    vk_sdk_fwd = vulkan_sdk.as_posix()
    vk_sdk_win_esc = str(vulkan_sdk).replace("\\", "\\\\")
    lobby_url = read_net_settings()
    hooks_cmake = "\n".join(f'    "{h.as_posix()}"' for h in title_hooks)

    cmake_txt = f"""cmake_minimum_required(VERSION 3.20)
project(ThrillKillCleanKit C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Scrub host Vulkan SDK paths from embedded __FILE__ / debug records.
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options(
        "-ffile-prefix-map={vk_sdk_fwd}=/vk"
        "-ffile-prefix-map={vk_sdk_win_esc}=/vk"
        "-fdebug-prefix-map={vk_sdk_fwd}=/vk"
        "-fdebug-prefix-map={vk_sdk_win_esc}=/vk"
    )
endif()

# Never invoke GPL ccache.exe during clean-kit build.
set(CMAKE_C_COMPILER_LAUNCHER "" CACHE STRING "" FORCE)
set(CMAKE_CXX_COMPILER_LAUNCHER "" CACHE STRING "" FORCE)

set(PSXRECOMP_ROOT "{psxrecomp_fwd}" CACHE PATH "" FORCE)
set(RECOMP_UI_ROOT "{recomp_ui_fwd}" CACHE PATH "" FORCE)
set(PSX_BUILD_MODE "release" CACHE STRING "" FORCE)
set(CMAKE_BUILD_TYPE "Release" CACHE STRING "" FORCE)
set(PSX_EXECUTION_PROFILE "ENHANCED" CACHE STRING "" FORCE)
set(PSX_STATIC_RUNTIME ON CACHE BOOL "" FORCE)
set(PSX_DEBUG_TOOLS OFF CACHE BOOL "" FORCE)
# As in the root CMakeLists.txt; the definition travels on to the player's compile.
set(PSX_DIRECT_GUEST_MEMORY ON CACHE BOOL "" FORCE)
set(PSX_NETPLAY ON CACHE BOOL "" FORCE)
set(PSX_DEPS_OFFLINE ON CACHE BOOL "" FORCE)
set(RNET_ENABLE_ICE ON CACHE BOOL "" FORCE)
set(RNET_ICE_BUNDLE_STATIC ON CACHE BOOL "" FORCE)
set(PSX_OPENXR OFF CACHE BOOL "" FORCE)
set(PSX_ENABLE_VULKAN ON CACHE BOOL "" FORCE)
set(PSX_RECOMP_UI ON CACHE BOOL "" FORCE)
set(PSX_REWIND ON CACHE BOOL "" FORCE)
set(PSXRECOMP_BIOS_STEMS "OpenBIOS" CACHE STRING "" FORCE)
set(PSX_SDL3_FETCH OFF CACHE BOOL "" FORCE)
set(PSX_ZLIB_FETCH OFF CACHE BOOL "" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(PSX_MOD_DEVELOPER_CHANNEL OFF CACHE BOOL "" FORCE)
set(PSX_SETUP_WIZARD OFF CACHE BOOL "" FORCE)

include("${{PSXRECOMP_ROOT}}/cmake/PsxBuild.cmake")
include("${{PSXRECOMP_ROOT}}/runtime/runtime.cmake")

psxrecomp_add_runtime_target(tk-kit-runtime
    PGXP
    EXE_NAME "ThrillKillRuntime"
    WINDOW_TITLE "Thrill Kill"
    DEFAULT_GAME_CONFIG_PATH "game.toml"
    MAX_PLAYERS 5
    MEMCARD_SLOTS 2
    GAME_VERSION "{version}"
    APP_ICON "{icon_fwd}"
    PRELOADED_MODS_DIR NONE
    EXCLUDE_BUILTIN_MODS
        psx.enhancement.cd-speed
        psx.enhancement.fast-loading
        psx.integration.debug-server
        psx.integration.playable-replays
    GAME_GENERATED_FULL_C
        "${{CMAKE_CURRENT_SOURCE_DIR}}/stub_game/STUB_full_00.c"
    GAME_GENERATED_DISPATCH_C
        "${{CMAKE_CURRENT_SOURCE_DIR}}/stub_game/STUB_dispatch.c"
    GAME_OVERLAY_STATIC_C
        "${{CMAKE_CURRENT_SOURCE_DIR}}/stub_game/STUB_tk_ov_fallback.c"
    EXTRAS_SOURCES
{hooks_cmake}
)

target_compile_definitions(tk-kit-runtime PRIVATE PSX_HAS_GAME_CODEGEN=1)
# Dead on purpose: no path of the engine may fall back to somebody else's public server.
target_compile_definitions(tk-kit-runtime PRIVATE "PSX_NET_LOBBY_DEFAULT_URL=\\"{lobby_url}\\"")
# Windows' own video reader, as in the root CMakeLists.txt; link_args.txt hands these on to the player's build.
target_link_libraries(tk-kit-runtime PRIVATE mfuuid ole32)
target_include_directories(tk-kit-runtime PRIVATE
    "{repo_src_fwd}"
    "{repo_src_fwd}/title"
    "{repo_src_fwd}/input"
    "{repo_src_fwd}/ui"
    "{repo_src_fwd}/audio"
    "{repo_src_fwd}/remaster"
    "{repo_src_fwd}/render"
    "{repo_src_fwd}/render/shaders"
    "${{RECOMP_UI_ROOT}}/src/third_party/imgui"
    "${{RECOMP_UI_ROOT}}/src/third_party/imgui/backends"
)
"""
    (stage_src / "CMakeLists.txt").write_text(cmake_txt, encoding="utf-8")


def parse_ninja_link_rule(build_ninja: Path, stage_build: Path) -> Tuple[List[Path], List[Path], List[str]]:
    """Parse ThrillKillRuntime.exe link inputs from build.ninja."""
    raw = build_ninja.read_text(encoding="utf-8")
    # Unwrap Ninja line continuations ($\n)
    unwrapped = re.sub(r"\$\r?\n[ \t]*", "", raw)
    lines = unwrapped.splitlines()

    obj_paths: List[Path] = []
    static_libs: List[Path] = []
    sys_libs: List[str] = []

    def resolve_ninja_token(tok: str) -> Path:
        # Unescape Ninja $ escapes ($: -> :, $  -> space)
        tok = tok.replace("$:", ":").replace("$ ", " ").strip('"')
        p = Path(tok)
        return p if p.is_absolute() else (stage_build / p)

    found_rule = False
    for i, line in enumerate(lines):
        if line.startswith("build ThrillKillRuntime.exe:") or re.match(
            r"^build [^:]*ThrillKillRuntime\.exe:", line
        ):
            found_rule = True
            # Extract inputs between rule name and optional '|' / '||'
            after_colon = line.split(":", 1)[1].strip()
            before_pipe = after_colon.split("|", 1)[0].strip()
            # Split preserving Ninja '$ ' escaped spaces
            tokens = re.findall(r'(?:[^ \t$]|\$.)+', before_pipe)
            # tokens[0] is the Ninja rule name (e.g. CXX_EXECUTABLE_LINKER__tk-kit-runtime_Release)
            for tok in tokens[1:]:
                p = resolve_ninja_token(tok)
                if p.suffix.lower() in (".obj", ".o", ".res"):
                    obj_paths.append(p.resolve())
            # Read indented variables belonging to this build edge
            j = i + 1
            while j < len(lines) and (lines[j].startswith("  ") or lines[j].startswith("\t")):
                var_line = lines[j].strip()
                if var_line.startswith("LINK_LIBRARIES ="):
                    val = var_line.split("=", 1)[1].strip()
                    for tok in shlex.split(val, posix=False):
                        tok_clean = tok.strip('"').replace("$:", ":").replace("$ ", " ")
                        if tok_clean.startswith("-l"):
                            if tok_clean not in sys_libs:
                                sys_libs.append(tok_clean)
                        elif tok_clean.lower().endswith(".a") or tok_clean.lower().endswith(".lib"):
                            p = Path(tok_clean)
                            if not p.is_absolute():
                                p = stage_build / p
                            p = p.resolve()
                            if p not in static_libs:
                                static_libs.append(p)
                j += 1
            break

    if not found_rule:
        raise RuntimeError(f"Could not find ThrillKillRuntime.exe link rule in {build_ninja}")
    return obj_paths, static_libs, sys_libs


def extract_stub_compile_defines(compile_commands_path: Path) -> List[str]:
    """Extract the exact -D contract defines CMake passed to STUB_full_00.c."""
    entries = json.loads(compile_commands_path.read_text(encoding="utf-8"))
    for entry in entries:
        src = entry.get("file", "").replace("\\", "/")
        if src.endswith("/stub_game/STUB_full_00.c") or "STUB_full_00.c" in src:
            cmd = entry.get("command", "")
            toks = shlex.split(cmd, posix=False)
            defs: List[str] = []
            for t in toks:
                t_clean = t.strip('"')
                if not t_clean.startswith("-D"):
                    continue
                d = t_clean[2:]
                # Skip runtime-only defines that embed build-tree paths or are
                # unused by generated game/overlay C translation units.
                key = d.split("=", 1)[0]
                if key in (
                    "PSX_EXECUTION_PROFILE_CONFIG",
                    "PSX_DEFAULT_BIOS_PATH",
                    "PSX_EXPECTED_BIOS_STEM",
                    "PSX_SETUP_BIOS_STEMS",
                    "PSX_SETUP_FRAMEWORK_REL",
                    "PSX_BUNDLED_BIOS_PATH",
                    "PSX_DEFAULT_GAME_CONFIG_PATH",
                    "PSX_WINDOW_TITLE",
                    "FMT_HEADER_ONLY",
                    "NOMINMAX",
                    "RECOMP_LAUNCHER",
                    "RECOMP_UI_ENABLE_MODS",
                    "RECOMP_UI_PSX_HAS_REWIND",
                    "SDL_MAIN_HANDLED",
                    "LNG_SDL3",
                    "PSX_HAS_STATE_BROWSER",
                    "PSX_HAS_RBENGINE_SNAP",
                    "PSX_NET_LOBBY_DEFAULT_URL",
                    "PSX_SDL3",
                    "PSX_HAVE_VULKAN",
                    "DEFAULT_DEBUG_PORT",
                ):
                    continue
                if d not in defs:
                    defs.append(d)
            return defs
    raise RuntimeError("STUB_full_00.c not found in compile_commands.json")


def verify_vulkan_enabled_in_build(compile_commands_path: Path) -> None:
    """Fail closed if CMake silently fell back to the inert Vulkan software stub."""
    entries = json.loads(compile_commands_path.read_text(encoding="utf-8"))
    found_vk_define = False
    found_vk_pipeline_file = False
    for entry in entries:
        src = entry.get("file", "").replace("\\", "/").lower()
        cmd = entry.get("command", "")
        if "gpu_vk_renderer.c" in src and ("-DPSX_HAVE_VULKAN=1" in cmd or "-DPSX_HAVE_VULKAN " in cmd):
            found_vk_define = True
        if "gpu_vk_pipeline_file.cpp" in src:
            found_vk_pipeline_file = True
    if not (found_vk_define and found_vk_pipeline_file):
        raise RuntimeError(
            "Vulkan backend verification FAILED: PSX_ENABLE_VULKAN=ON was requested but "
            f"compile_commands.json shows found_vk_define={found_vk_define}, "
            f"found_vk_pipeline_file={found_vk_pipeline_file}. Check VULKAN_SDK headers & glslc."
        )


def verify_pgxp_enabled_in_build(contract_defines: Sequence[str]) -> None:
    """Fail closed if PGXP precision shadowing, overlay flavor 2 or direct guest memory was dropped from CMake."""
    defs_set = set(contract_defines)
    missing = [d for d in ("PSX_PGXP=1", "PSX_OVERLAY_FLAVOR=2", "PSX_DIRECT_GUEST_MEMORY=1") if d not in defs_set]
    if missing:
        raise RuntimeError(
            "PGXP verification FAILED: expected compile defines "
            f"{missing} in compile_commands.json contract_defines={list(contract_defines)}"
        )


def verify_netplay_enabled_in_build(
    contract_defines: Sequence[str], static_libs: Sequence[Path], nm_exe: Path, build_env: Dict[str, str]
) -> None:
    """Fail closed if CMake fell back to the netplay stubs or left one of the libraries out."""
    missing = [d for d in ("PSX_HAS_RECOMP_NET=1", "PSX_HAS_LOBBY_CLIENT=1") if d not in contract_defines]
    if missing:
        raise RuntimeError(f"Netplay verification FAILED: {missing} not in contract_defines={list(contract_defines)}")
    for name, symbol in REQUIRED_NET_LIBS.items():
        libs = [p for p in static_libs if name in p.name.lower()]
        if not libs:
            raise RuntimeError(f"Netplay verification FAILED: no lib{name} among {[p.name for p in static_libs]}")
        res = run_cmd(
            [nm_exe, "--defined-only", "--extern-only", "--format=just-symbols", *libs],
            cwd=REPO_ROOT, env=build_env, capture=True,
        )
        if symbol not in res.stdout.split():
            raise RuntimeError(f"Netplay verification FAILED: {libs} without the symbol {symbol}")


def anchor_constructor_objects(
    core_objs: List[Path],
    obj_to_src: Dict[Path, Path],
    contract_defines: Sequence[str],
    clang_exe: Path,
    readobj_exe: Path,
    nm_exe: Path,
    stage_root: Path,
    stage_build: Path,
    build_env: Dict[str, str],
) -> Tuple[List[Path], List[str]]:
    """Anchor zero-extern constructor-only core objects so static-archive linking keeps them.

    psxrecomp registers builtin mod plugins (psx.bezel, psx.hd-textures, psx.8mb-ram,
    psx.playable-replays, psx.fast-loading, psx.cd-speed) via static
    __attribute__((constructor)) functions in standalone C units with zero external
    symbols. When packaged into libpsxrecomp_runtime.a, ld.lld skips archive members
    that resolve no undefined symbols unless anchored via -Wl,-u,<sym>.
    """
    anchor_dir = stage_root / "ctor_anchors"
    anchor_dir.mkdir(parents=True, exist_ok=True)
    psxrecomp_root = REPO_ROOT / "psxrecomp"
    inc_dirs = [
        psxrecomp_root / "runtime" / "include",
        stage_build / "psxrecomp_codegen_include",
        stage_build / "observation-time" / "tk-kit-runtime",
        stage_build / "psx_execution" / "tk-kit-runtime",
    ]

    updated_objs: List[Path] = []
    anchor_flags: List[str] = []

    for obj in core_objs:
        sec_res = run_cmd(
            [readobj_exe, "--sections", str(obj)],
            cwd=stage_root,
            env=build_env,
            capture=True,
        )
        has_ctor = (".ctors" in sec_res.stdout) or (".CRT$XC" in sec_res.stdout)
        if not has_ctor:
            updated_objs.append(obj)
            continue

        nm_res = run_cmd(
            [nm_exe, "--defined-only", "--extern-only", "--format=just-symbols", str(obj)],
            cwd=stage_root,
            env=build_env,
            capture=True,
        )
        extern_syms = [
            line.strip()
            for line in nm_res.stdout.splitlines()
            if line.strip() and not line.strip().startswith(".refptr.")
        ]
        if extern_syms:
            updated_objs.append(obj)
            continue

        src_path = obj_to_src.get(obj)
        if not src_path or not src_path.is_file():
            raise RuntimeError(f"Constructor-only object {obj} missing source file mapping")

        stem = re.sub(r"[^A-Za-z0-9_]", "_", src_path.stem)
        anchor_sym = f"psx_kit_ctor_anchor_{stem}"
        wrapper_c = anchor_dir / f"{stem}_anchored.c"
        wrapper_o = anchor_dir / f"{stem}_anchored.o"
        wrapper_c.write_text(
            f'/* Auto-generated static-archive constructor anchor for {src_path.name} */\n'
            f'#include "{src_path.as_posix()}"\n'
            f"void {anchor_sym}(void) {{}}\n",
            encoding="utf-8",
        )

        cmd: List[object] = [
            clang_exe,
            "-c",
            "-O3",
            "-std=gnu11",
            "-fzero-initialized-in-bss",
            "-ffp-contract=off",
            f"-ffile-prefix-map={psxrecomp_root.as_posix()}=.",
            f"-ffile-prefix-map={anchor_dir.as_posix()}=.",
        ]
        for inc in inc_dirs:
            cmd.append(f"-I{inc.as_posix()}")
        for d in contract_defines:
            cmd.append(f"-D{d}")
        cmd.extend(["-o", wrapper_o.as_posix(), wrapper_c.as_posix()])

        run_cmd(
            cmd,
            cwd=stage_root,
            env=build_env,
            label=f"Anchoring constructor-only runtime unit {src_path.name} -> {anchor_sym}",
        )
        updated_objs.append(wrapper_o)
        anchor_flags.append(f"-Wl,-u,{anchor_sym}")

    return updated_objs, anchor_flags


def _split_win_cmdline(cmd: str) -> List[str]:
    """Split a Windows/CMake compile_commands.json command line without stripping path backslashes."""
    args: List[str] = []
    i = 0
    n = len(cmd)
    while i < n:
        while i < n and cmd[i] in " \t\r\n":
            i += 1
        if i >= n:
            break
        buf: List[str] = []
        in_quotes = False
        while i < n:
            ch = cmd[i]
            if not in_quotes and ch in " \t\r\n":
                break
            if ch == "\\":
                bs = 0
                while i < n and cmd[i] == "\\":
                    bs += 1
                    i += 1
                if i < n and cmd[i] == '"':
                    buf.append("\\" * (bs // 2))
                    if bs % 2 == 1:
                        buf.append('"')
                    else:
                        in_quotes = not in_quotes
                    i += 1
                else:
                    buf.append("\\" * bs)
            elif ch == '"':
                in_quotes = not in_quotes
                i += 1
            else:
                buf.append(ch)
                i += 1
        args.append("".join(buf))
    return args


def compile_flags_of(entry: Dict[str, object]) -> List[str]:
    """The flags of one compile_commands.json entry without compiler, source, output and dependency file."""
    raw_args = entry.get("arguments")
    if isinstance(raw_args, list) and raw_args:
        toks = [str(a) for a in raw_args[1:]]
    else:
        toks = _split_win_cmdline(str(entry["command"]))[1:]
    flags: List[str] = []
    skip = False
    for tok in toks:
        if skip:
            skip = False
        elif tok in ("-o", "-MT", "-MF"):
            skip = True
        elif tok not in ("-c", "-MD") and Path(tok) != Path(str(entry["file"])):
            flags.append(tok)
    return flags


def anchor_title_hook_objects(
    hook_objs: List[Path],
    obj_to_src: Dict[Path, Path],
    obj_to_entry: Dict[Path, Dict[str, object]],
    clang_exe: Path,
    clangxx_exe: Path,
    readobj_exe: Path,
    nm_exe: Path,
    stage_root: Path,
    stage_build: Path,
    build_env: Dict[str, str],
) -> Tuple[List[Path], List[str]]:
    """Anchor every constructor-bearing title plugin object in libtk_title_hooks.a.

    Unlike core runtime objects referenced directly from main.cpp, title plugins
    in libtk_title_hooks.a (widescreen, uncapped presentation, Xbox VRAM prompts,
    audio, overlay-invalidation, PC settings menu, title glue) self-register via
    PSX_MOD_CONSTRUCTOR and have zero callers from generated game C code or
    libpsxrecomp_runtime.a. Passing -Wl,-u,<anchor_sym> for every constructor-
    bearing title module (and tk_bootstrap) guarantees ld.lld extracts all of
    them—plus every helper module they reference—into ThrillKillRuntime.exe.
    """
    anchor_dir = stage_root / "title_ctor_anchors"
    anchor_dir.mkdir(parents=True, exist_ok=True)
    updated_objs: List[Path] = []
    anchor_flags: List[str] = []
    anchored_sources: Dict[str, str] = {}

    for obj in hook_objs:
        src_path = obj_to_src.get(obj)
        src_name = src_path.name if src_path else obj.name

        sec_res = run_cmd(
            [readobj_exe, "--sections", str(obj)],
            cwd=stage_root,
            env=build_env,
            capture=True,
        )
        has_ctor = (".ctors" in sec_res.stdout) or (".CRT$XC" in sec_res.stdout)

        nm_res = run_cmd(
            [nm_exe, "--defined-only", "--extern-only", "--format=just-symbols", str(obj)],
            cwd=stage_root,
            env=build_env,
            capture=True,
        )
        extern_syms = [
            line.strip()
            for line in nm_res.stdout.splitlines()
            if line.strip() and not line.strip().startswith(".refptr.")
        ]
        extern_set = set(extern_syms)

        preferred = REQUIRED_TITLE_HOOK_ANCHORS.get(src_name)
        if preferred and preferred in extern_set:
            if src_name != "tk_bootstrap.c" and not has_ctor:
                raise RuntimeError(
                    f"Required title plugin {src_name} defines '{preferred}' but emitted no "
                    "constructor section (.ctors/.CRT$XC) — check PSX_MOD_CONSTRUCTOR guards."
                )
            flag = f"-Wl,-u,{preferred}"
            if flag not in anchor_flags:
                anchor_flags.append(flag)
            anchored_sources[src_name] = preferred
            updated_objs.append(obj)
            continue

        if not has_ctor:
            updated_objs.append(obj)
            continue

        # Any other constructor-bearing title object: prefer an unmangled tk_* C symbol;
        # if zero-extern, compile a thin anchor wrapper so ld.lld can reference it.
        c_syms = sorted(s for s in extern_syms if re.match(r"^tk_[A-Za-z0-9_]+$", s))
        chosen_sym = c_syms[0] if c_syms else (sorted(extern_syms)[0] if extern_syms else None)
        if chosen_sym:
            flag = f"-Wl,-u,{chosen_sym}"
            if flag not in anchor_flags:
                anchor_flags.append(flag)
            anchored_sources[src_name] = chosen_sym
            updated_objs.append(obj)
            continue

        if not src_path or not src_path.is_file():
            raise RuntimeError(f"Constructor-only title hook object {obj} missing source mapping")

        is_cpp = src_path.suffix.lower() in (".cpp", ".cc", ".cxx")
        stem = re.sub(r"[^A-Za-z0-9_]", "_", src_path.stem)
        anchor_sym = f"tk_kit_ctor_anchor_{stem}"
        wrapper_src = anchor_dir / f"{stem}_anchored{'.cpp' if is_cpp else '.c'}"
        wrapper_o = anchor_dir / f"{stem}_anchored.o"
        extern_prefix = 'extern "C" ' if is_cpp else ""
        wrapper_src.write_text(
            f'/* Auto-generated static-archive constructor anchor for {src_path.name} */\n'
            f'#include "{src_path.as_posix()}"\n'
            f"{extern_prefix}void {anchor_sym}(void) {{}}\n",
            encoding="utf-8",
        )
        cmd: List[object] = [
            clangxx_exe if is_cpp else clang_exe,
            *compile_flags_of(obj_to_entry[obj]),
            f"-ffile-prefix-map={anchor_dir.as_posix()}=.",
            "-c", "-o", wrapper_o.as_posix(), wrapper_src.as_posix(),
        ]
        run_cmd(
            cmd,
            cwd=stage_root,
            env=build_env,
            label=f"Anchoring constructor-only title module {src_path.name} -> {anchor_sym}",
        )
        updated_objs.append(wrapper_o)
        anchor_flags.append(f"-Wl,-u,{anchor_sym}")
        anchored_sources[src_name] = anchor_sym

    missing_required = sorted(
        f"{fname} ({sym})"
        for fname, sym in REQUIRED_TITLE_HOOK_ANCHORS.items()
        if fname not in anchored_sources
    )
    if missing_required:
        raise RuntimeError(
            "Title hook constructor anchoring FAILED; missing required plugin anchor(s): "
            + ", ".join(missing_required)
        )

    return updated_objs, anchor_flags


def archive_objects(
    ar_exe: Path,
    objects: Sequence[Path],
    out_archive: Path,
    stage_dir: Path,
    build_env: Dict[str, str],
) -> None:
    if out_archive.exists():
        out_archive.unlink()
    out_archive.parent.mkdir(parents=True, exist_ok=True)
    rsp = stage_dir / f"{out_archive.stem}.ar.rsp"
    rsp.write_text("\n".join(f'"{o.as_posix()}"' for o in objects) + "\n", encoding="utf-8")
    run_cmd(
        [ar_exe, "rcs", str(out_archive), f"@{rsp.as_posix()}"],
        cwd=stage_dir,
        env=build_env,
        label=f"Archiving {out_archive.name} ({len(objects)} objects)",
    )


def merge_archives_mri(
    ar_exe: Path,
    input_archives: Sequence[Path],
    out_archive: Path,
    stage_dir: Path,
    build_env: Dict[str, str],
) -> None:
    """Merge multiple static archives into one indexed .a via llvm-ar -M MRI script."""
    if out_archive.exists():
        out_archive.unlink()
    out_archive.parent.mkdir(parents=True, exist_ok=True)
    mri_lines = [f'CREATE "{out_archive.as_posix()}"']
    for a in input_archives:
        mri_lines.append(f'ADDLIB "{a.as_posix()}"')
    mri_lines.extend(["SAVE", "END", ""])
    mri_text = "\n".join(mri_lines)
    print(f"[build_kit] Merging {len(input_archives)} static archives -> {out_archive.name}")
    res = subprocess.run(
        [str(ar_exe), "-M"],
        input=mri_text,
        cwd=str(stage_dir),
        env=build_env,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    if res.returncode != 0:
        raise RuntimeError(
            f"llvm-ar -M failed (exit {res.returncode}) for {out_archive.name}:\n{res.stdout}\n{res.stderr}"
        )


def audit_archive_symbols(
    nm_exe: Path,
    core_a: Path,
    openbios_disp: Path,
    hooks_a: Optional[Path],
    audio_a: Optional[Path],
    build_env: Dict[str, str],
) -> Dict[str, int]:
    """Verify zero game/Sony-BIOS/stub/GPL symbols inside prebuilt binaries."""

    def defined_symbols(path: Path) -> Set[str]:
        res = run_cmd(
            [nm_exe, "--defined-only", "--format=just-symbols", str(path)],
            cwd=path.parent,
            env=build_env,
            capture=True,
        )
        syms: Set[str] = set()
        for line in res.stdout.splitlines():
            s = line.strip()
            if s and not s.endswith(":") and not s.startswith("."):
                syms.add(s)
        return syms

    core_syms = defined_symbols(core_a)
    leaked = sorted(s for s in FORBIDDEN_CORE_SYMBOLS if s in core_syms)
    if leaked:
        raise RuntimeError(f"Symbol audit FAILED: {core_a.name} defines forbidden symbols: {leaked}")

    game_fn_re = re.compile(r"^_?(?:ov_[A-Za-z0-9_]+_)?func_80[01][0-9A-Fa-f]{5}$")
    leaked_game_fns = [s for s in core_syms if game_fn_re.match(s)]
    if leaked_game_fns:
        raise RuntimeError(
            f"Symbol audit FAILED: {core_a.name} contains game function symbols: {leaked_game_fns[:10]}"
        )

    aurora_syms = [s for s in core_syms if "aurora" in s.lower()]
    if aurora_syms:
        raise RuntimeError(f"Symbol audit FAILED: aurora-gpl symbols found: {aurora_syms[:10]}")

    missing_req = sorted(s for s in REQUIRED_CORE_SYMBOLS if s not in core_syms)
    if missing_req:
        raise RuntimeError(f"Symbol audit FAILED: {core_a.name} missing required symbols: {missing_req}")

    ob_syms = defined_symbols(openbios_disp)
    if "OpenBIOS_psx_bios_backend" not in ob_syms:
        raise RuntimeError("Symbol audit FAILED: OpenBIOS_dispatch.o missing OpenBIOS_psx_bios_backend")
    if "SCPH1001_psx_bios_backend" in ob_syms:
        raise RuntimeError("Symbol audit FAILED: OpenBIOS_dispatch.o references SCPH1001!")

    hook_syms = defined_symbols(hooks_a) if (hooks_a and hooks_a.is_file()) else set()
    if hooks_a and hooks_a.is_file():
        missing_hook_syms = sorted(
            sym for sym in REQUIRED_TITLE_HOOK_ANCHORS.values() if sym not in hook_syms
        )
        if missing_hook_syms:
            raise RuntimeError(
                f"Symbol audit FAILED: libtk_title_hooks.a missing required title plugin anchor(s): {missing_hook_syms}"
            )
        leaked_hook_game_fns = [s for s in hook_syms if game_fn_re.match(s)]
        if leaked_hook_game_fns:
            raise RuntimeError(
                f"Symbol audit FAILED: libtk_title_hooks.a contains game function symbols: {leaked_hook_game_fns[:10]}"
            )
        bad_hook_aurora = [s for s in hook_syms if "aurora" in s.lower()]
        if bad_hook_aurora:
            raise RuntimeError(
                f"Symbol audit FAILED: libtk_title_hooks.a contains aurora-gpl symbols: {bad_hook_aurora[:10]}"
            )

    if audio_a and audio_a.is_file():
        audio_syms = defined_symbols(audio_a)
        bad_audio = [s for s in audio_syms if "aurora" in s.lower()]
        if bad_audio:
            raise RuntimeError(f"Symbol audit FAILED: librecomp_audio_core.a has aurora symbols: {bad_audio}")

    return {
        "libpsxrt_core_defined_symbols": len(core_syms),
        "openbios_dispatch_defined_symbols": len(ob_syms),
        "libtk_title_hooks_defined_symbols": len(hook_syms),
    }


def _is_lgpl_header(path: Path) -> bool:
    """Return True if a MinGW header file carries an LGPL license notice."""
    txt = path.read_text(encoding="latin-1", errors="ignore")
    return bool(LGPL_HEADER_RE.search(txt))


def stage_trimmed_toolchain(kit_dir: Path, toolchain_dir: Path) -> None:
    """Stage minimal x86_64-only LLVM/Clang/LLD + MinGW-w64 UCRT sysroot.

    Aligned with host/tk_build_worker.cpp::probe_kit():
      - tools/psxrecomp-game.exe, tools/libchdr.dll
      - compiler/bin/{clang.exe,clang++.exe,ld.lld.exe,...}
      - compiler/lib/clang/<ver>/{include,lib/windows/libclang_rt.builtins-x86_64.a}
      - compiler/x86_64-w64-mingw32/{include,lib}
    """
    print("[build_kit] Staging trimmed x86_64-only LLVM/MinGW toolchain & emitter tools...")
    tools_dst = kit_dir / "tools"
    tools_dst.mkdir(parents=True, exist_ok=True)

    # 1. Recompiler + libchdr from tools/psxrecomp-win64/
    copy_file(REPO_ROOT / "tools" / "psxrecomp-win64" / "psxrecomp-game.exe", tools_dst / "psxrecomp-game.exe")
    copy_file(REPO_ROOT / "tools" / "psxrecomp-win64" / "libchdr.dll", tools_dst / "libchdr.dll")

    # 2. Exact x86_64 LLVM/Clang/LLD drivers, configs & runtime DLLs (ZERO GPL binaries)
    compiler_root = kit_dir / "compiler"
    bin_dst = compiler_root / "bin"
    bin_dst.mkdir(parents=True, exist_ok=True)
    tc_bin = toolchain_dir / "bin"
    llvm_bin_files = [
        "clang.exe",
        "clang++.exe",
        "clang-22.exe",
        "x86_64-w64-mingw32-clang.exe",
        "x86_64-w64-mingw32-clang++.exe",
        "ld.lld.exe",
        "x86_64-w64-windows-gnu.cfg",
        "mingw32-common.cfg",
        "libLLVM-22.dll",
        "libclang-cpp.dll",
        "libc++.dll",
        "libunwind.dll",
    ]
    for name in llvm_bin_files:
        copy_file(tc_bin / name, bin_dst / name)

    # 3. Clang builtin resource headers + x86_64 compiler-rt builtins ONLY
    clang_ver_dirs = sorted((toolchain_dir / "lib" / "clang").iterdir())
    if not clang_ver_dirs:
        raise RuntimeError(f"No clang resource dir found under {toolchain_dir / 'lib' / 'clang'}")
    clang_res_src = clang_ver_dirs[0]
    clang_res_dst = compiler_root / "lib" / "clang" / clang_res_src.name
    shutil.copytree(clang_res_src / "include", clang_res_dst / "include", dirs_exist_ok=True)
    copy_file(
        clang_res_src / "lib" / "windows" / "libclang_rt.builtins-x86_64.a",
        clang_res_dst / "lib" / "windows" / "libclang_rt.builtins-x86_64.a",
    )

    # 4. MinGW-w64 C/Win32 headers -> compiler/x86_64-w64-mingw32/include/
    # (Skip c++/, ddk/, gdiplus/, wrl/, GL/, KHR/, mach-o/, *.idl, and ALL
    # Wine-derived / LGPL-2.1 headers — none are included directly or
    # transitively by generated PSX C units, runtime/include/, or <windows.h>.)
    mgw_inc_src = toolchain_dir / "include"
    mgw_inc_dst = compiler_root / "x86_64-w64-mingw32" / "include"
    mgw_inc_dst.mkdir(parents=True, exist_ok=True)
    excluded_lgpl_headers = 0
    for item in mgw_inc_src.iterdir():
        if item.is_file() and item.suffix.lower() in (".h", ".inl"):
            if _is_lgpl_header(item):
                excluded_lgpl_headers += 1
                continue
            copy_file(item, mgw_inc_dst / item.name)
    for sub in ("psdk_inc", "sec_api", "sys"):
        src_sub = mgw_inc_src / sub
        if src_sub.is_dir():
            for p in src_sub.rglob("*"):
                if not p.is_file():
                    continue
                if p.suffix.lower() in (".h", ".inl") and _is_lgpl_header(p):
                    excluded_lgpl_headers += 1
                    continue
                rel = p.relative_to(src_sub)
                copy_file(p, mgw_inc_dst / sub / rel)
    print(
        f"[build_kit] Excluded {excluded_lgpl_headers} unused LGPL Wine/MinGW headers "
        "from compiler/x86_64-w64-mingw32/include/."
    )

    # 5. Trimmed compiler/x86_64-w64-mingw32/lib/ (CRT objects + C/C++ runtime + Win32 import libs)
    mgw_lib_src = toolchain_dir / "x86_64-w64-mingw32" / "lib"
    mgw_lib_dst = compiler_root / "x86_64-w64-mingw32" / "lib"
    mgw_lib_dst.mkdir(parents=True, exist_ok=True)
    for item in mgw_lib_src.iterdir():
        if not item.is_file():
            continue
        if any(fnmatch.fnmatch(item.name, pat) for pat in MINGW_LIB_PATTERNS):
            copy_file(item, mgw_lib_dst / item.name)


def write_kit_contract_headers(inc_dst: Path, contract_defines: Sequence[str]) -> None:
    """Write runtime/include/psx_kit_contract.h and wire it into cpu_state.h + psx_runtime.h.

    Ensures callers that invoke clang.exe with minimal -D flags (such as
    host/tk_build_worker.cpp) automatically compile generated C units with the
    exact same ABI, timing, and release-debug macros baked into
    runtime/lib/libpsxrecomp_runtime.a, while preserving explicit -D overrides
    and leaving Strategy B PSX_OVERLAY_DLL_BUILD builds untouched.
    """
    guard_lines = [
        "/* Auto-generated kit ABI/contract defaults locked to runtime/lib/libpsxrecomp_runtime.a. */",
        "#ifndef PSXRECOMP_KIT_CONTRACT_H",
        "#define PSXRECOMP_KIT_CONTRACT_H",
        "#ifndef PSX_OVERLAY_DLL_BUILD",
    ]
    for d in contract_defines:
        if "=" in d:
            k, v = d.split("=", 1)
        else:
            k, v = d, "1"
        guard_lines.append(f"#ifndef {k}")
        guard_lines.append(f"#define {k} {v}")
        guard_lines.append("#endif")
    guard_lines.append("#endif /* !PSX_OVERLAY_DLL_BUILD */")
    guard_lines.append("#endif /* PSXRECOMP_KIT_CONTRACT_H */")
    (inc_dst / "psx_kit_contract.h").write_text("\n".join(guard_lines) + "\n", encoding="utf-8")

    for hdr_name, marker in (
        ("cpu_state.h", "#define PSXRECOMP_CPU_STATE_H"),
        ("psx_runtime.h", "#define PSXRECOMP_PSX_RUNTIME_H"),
    ):
        hdr_path = inc_dst / hdr_name
        original = hdr_path.read_text(encoding="utf-8")
        idx = original.find(marker)
        if idx == -1:
            raise RuntimeError(f"Expected include guard '{marker}' in {hdr_path}")
        insert_at = original.find("\n", idx) + 1
        patched = original[:insert_at] + '\n#include "psx_kit_contract.h"\n' + original[insert_at:]
        hdr_path.write_text(patched, encoding="utf-8")


def stage_headers_assets_metadata_licenses(
    kit_dir: Path,
    stage_build: Path,
    toolchain_dir: Path,
    title_hooks: Sequence[Path],
    contract_defines: Sequence[str],
    remaster_shaders_dir: Path,
) -> List[Dict[str, str]]:
    """Stage runtime headers, BIOS, assets, profiles, aot, seeds, title hooks, and licenses."""
    print("[build_kit] Staging headers, BIOS, assets, recipes, and full license notices...")
    psxrecomp_root = REPO_ROOT / "psxrecomp"
    recomp_ui_root = REPO_ROOT / "recomp-ui"

    # 1. Runtime headers (runtime/include + generated contract headers)
    inc_dst = kit_dir / "runtime" / "include"
    inc_src = psxrecomp_root / "runtime" / "include"
    for p in inc_src.rglob("*"):
        if p.is_file() and p.suffix.lower() in (".h", ".hpp", ".inc"):
            if p.name.lower() == "fntrace.h":
                # Runtime-internal call-ring header never included by generated C
                # units or public headers; carries an upstream comment token that
                # causes false positives in clean-tree symbol audits.
                continue
            rel = p.relative_to(inc_src)
            copy_file(p, inc_dst / rel)

    # Generated headers produced by our clean-room CMake configure/build
    copy_file(stage_build / "psxrecomp_codegen_include" / "overlay_codegen_hash.h", inc_dst / "overlay_codegen_hash.h")
    copy_file(stage_build / "observation-time" / "tk-kit-runtime" / "psx_observation_config.h", inc_dst / "psx_observation_config.h")
    copy_file(stage_build / "psx_execution" / "tk-kit-runtime" / "profile.h", inc_dst / "profile.h")
    write_kit_contract_headers(inc_dst, contract_defines)

    # 2. BIOS (MIT OpenBIOS + content-free address map profiles, ZERO Sony ROM)
    copy_file(psxrecomp_root / "bios" / "openbios.bin", kit_dir / "bios" / "openbios.bin")
    copy_file(psxrecomp_root / "bios" / "OpenBIOS.LICENSE", kit_dir / "bios" / "OpenBIOS.LICENSE")
    copy_file(psxrecomp_root / "bios" / "OpenBIOS.toml", kit_dir / "bios" / "OpenBIOS.toml")
    copy_file(psxrecomp_root / "bios" / "SCPH1001.toml", kit_dir / "bios" / "SCPH1001.toml")

    # 3. SDL_GameControllerDB
    copy_file(
        REPO_ROOT / "vendor" / "SDL_GameControllerDB" / "gamecontrollerdb.txt",
        kit_dir / "SDL_GameControllerDB" / "gamecontrollerdb.txt",
    )
    copy_file(
        REPO_ROOT / "vendor" / "SDL_GameControllerDB" / "LICENSE",
        kit_dir / "SDL_GameControllerDB" / "LICENSE",
    )

    # 4. Original branding, prompt, and remaster shader assets
    copy_file(REPO_ROOT / "assets" / "branding" / "ThrillKill.ico", kit_dir / "assets" / "branding" / "ThrillKill.ico")
    copy_file(REPO_ROOT / "assets" / "branding" / "ThrillKill.png", kit_dir / "assets" / "branding" / "ThrillKill.png")
    copy_file(REPO_ROOT / "assets" / "branding" / "ThrillKill.svg", kit_dir / "assets" / "branding" / "ThrillKill.svg")

    prompts_src = REPO_ROOT / "assets" / "prompts"
    if prompts_src.is_dir():
        for p in sorted(prompts_src.rglob("*")):
            if p.is_file() and p.suffix.lower() != ".inc":
                rel = p.relative_to(prompts_src)
                copy_file(p, kit_dir / "assets" / "prompts" / rel)

    # The remaster's own art: fire loops, gore models, material close-ups, fight display, ironwork of the menus.
    for sub in ORIGINAL_ART_DIRS:
        for p in sorted((REPO_ROOT / "assets" / sub).rglob("*")):
            if p.is_file():
                copy_file(p, kit_dir / "assets" / sub / p.relative_to(REPO_ROOT / "assets" / sub))

    for name in UPSCALER_FILES:
        src = REPO_ROOT / "assets" / UPSCALERS_DIR / name
        if not src.is_file():
            tool = "build_bridge.py" if name == "tk_upscale.dll" else "fetch_sdks.py"
            raise RuntimeError(f"{src} is missing. Run: python tools/upscale/{tool}")
        copy_file(src, kit_dir / "assets" / UPSCALERS_DIR / name)

    shaders_dst = kit_dir / "assets" / "shaders"
    shaders_src = REPO_ROOT / "src" / "render" / "shaders"
    if shaders_src.is_dir():
        for p in sorted(shaders_src.rglob("*")):
            if p.is_file() and p.suffix.lower() in SHADER_SOURCE_EXTENSIONS:
                rel = p.relative_to(shaders_src)
                copy_file(p, shaders_dst / rel)

    # Copy ONLY compiled, spirv-val-verified *.spv shaders (never shader_compile_report.json).
    staged_spv_count = 0
    for spv in sorted(remaster_shaders_dir.rglob("*.spv")):
        if spv.is_file():
            rel = spv.relative_to(remaster_shaders_dir)
            copy_file(spv, shaders_dst / rel)
            staged_spv_count += 1
    if staged_spv_count < REQUIRED_REMASTER_SHADER_COUNT:
        raise RuntimeError(
            f"Expected at least {REQUIRED_REMASTER_SHADER_COUNT} compiled remaster SPIR-V shaders, "
            f"staged only {staged_spv_count}"
        )

    # 5. recomp-ui PSX + common assets (STRICTLY EXCLUDING OpenMoji-black-glyf.ttf & other consoles)
    for font_name in ("LatoLatin-Regular.ttf", "LatoLatin-Bold.ttf", "NotoSansSymbols2-Regular.ttf"):
        copy_file(
            recomp_ui_root / "assets" / "common" / "fonts" / font_name,
            kit_dir / "assets" / "fonts" / font_name,
        )
    for img_name in (
        "brand_mark.tga",
        "verdict_ok.tga",
        "verdict_warn.tga",
        "verdict_bad.tga",
        "verdict_none.tga",
        "flags.png",
    ):
        copy_file(
            recomp_ui_root / "assets" / "common" / "img" / img_name,
            kit_dir / "assets" / "img" / img_name,
        )
    for psx_img in ("pad_analog.tga", "pad_digital.tga", "memcard.tga", "brand_psx.tga"):
        copy_file(
            recomp_ui_root / "assets" / "consoles" / "psx" / "img" / psx_img,
            kit_dir / "assets" / "img" / psx_img,
        )

    # 6. Release-safe framework builtin mod manifests
    for mod_id in (
        "psx.enhancement.8mb-ram",
        "psx.enhancement.hd-textures",
        "psx.presentation.bezel",
    ):
        src_mod = psxrecomp_root / "mods" / "builtin" / "packages" / mod_id
        if src_mod.is_dir():
            shutil.copytree(src_mod, kit_dir / "mods" / "bundled" / mod_id, dirs_exist_ok=True)

    # 7. Profiles (18 runtime JSONs ONLY — never dev-only CSV/MD/analysis files),
    # AOT overlay declarations, seeds, generic title hooks, and config template
    copy_file(
        REPO_ROOT / DISC_ALLOWLIST_REL,
        kit_dir / DISC_ALLOWLIST_REL,
    )
    copy_file(
        REPO_ROOT / PROFILE_PROMPT_REGIONS_REL,
        kit_dir / PROFILE_PROMPT_REGIONS_REL,
    )
    remaster_prof_src = REPO_ROOT / PROFILE_REMASTER_DIR_REL
    if not remaster_prof_src.is_dir():
        raise FileNotFoundError(f"Required remaster profile dir missing: {remaster_prof_src}")
    staged_remaster_jsons: List[str] = []
    for p in sorted(remaster_prof_src.rglob("*.json")):
        if p.is_file():
            rel = p.relative_to(REPO_ROOT).as_posix()
            copy_file(p, kit_dir / rel)
            staged_remaster_jsons.append(rel)
    if len(staged_remaster_jsons) < REQUIRED_REMASTER_JSON_COUNT:
        raise RuntimeError(
            f"Expected at least {REQUIRED_REMASTER_JSON_COUNT} runtime JSONs under "
            f"{PROFILE_REMASTER_DIR_REL}, staged only {len(staged_remaster_jsons)}"
        )

    # Strip dev-only static_output path key when staging aot/overlays.json into the kit.
    aot_src = REPO_ROOT / "aot" / "overlays.json"
    if not aot_src.is_file():
        raise FileNotFoundError(f"Required kit input missing: {aot_src}")
    aot_data = json.loads(aot_src.read_text(encoding="utf-8"))
    aot_data.pop("static_output", None)
    aot_dst = kit_dir / "aot" / "overlays.json"
    aot_dst.parent.mkdir(parents=True, exist_ok=True)
    aot_dst.write_text(json.dumps(aot_data, indent=2) + "\n", encoding="utf-8")

    for seed_file in sorted((REPO_ROOT / "seeds").glob("*.txt")):
        copy_file(seed_file, kit_dir / "seeds" / seed_file.name)
    for hook_src in title_hooks:
        copy_file(hook_src, kit_dir / "title" / "hooks" / hook_src.name)
    copy_file(REPO_ROOT / "game.toml", kit_dir / "title" / "game.toml")

    # 8. Top-level notices & complete licenses/ bundle
    copy_file(REPO_ROOT / "THIRD_PARTY_NOTICES.md", kit_dir / "THIRD_PARTY_NOTICES.md")
    copy_file(psxrecomp_root / "THIRD_PARTY_ATTRIBUTION.md", kit_dir / "THIRD_PARTY_ATTRIBUTION.md")
    copy_file(psxrecomp_root / "PERMISSIONS.md", kit_dir / "PERMISSIONS.md")
    copy_file(psxrecomp_root / "LICENSE", kit_dir / "LICENSE")
    mingw_share = toolchain_dir / "x86_64-w64-mingw32" / "share" / "mingw32"
    copy_file(mingw_share / "COPYING.MinGW-w64-runtime.txt", kit_dir / "COPYING.MinGW-w64-runtime.txt")

    lic_dir = kit_dir / "licenses"
    static_lic = psxrecomp_root / "tools" / "release" / "licenses" / "static"
    license_copies = [
        (REPO_ROOT / "packaging" / "LICENSES_LEDGER.md", lic_dir / "LICENSES_LEDGER.md"),
        (REPO_ROOT / "vendor" / "SDL_GameControllerDB" / "LICENSE", lic_dir / "SDL_GameControllerDB-LICENSE.txt"),
        (toolchain_dir / "LICENSE.TXT", lic_dir / "LLVM-LICENSE.TXT"),
        (mingw_share / "COPYING", lic_dir / "COPYING"),
        (mingw_share / "COPYING.MinGW-w64.txt", lic_dir / "COPYING.MinGW-w64.txt"),
        (mingw_share / "COPYING.MinGW-w64-runtime.txt", lic_dir / "COPYING.MinGW-w64-runtime.txt"),
        (mingw_share / "COPYING.winpthreads.txt", lic_dir / "COPYING.winpthreads.txt"),
        (toolchain_dir / "deps" / "share" / "licenses" / "SDL3" / "LICENSE.txt", lic_dir / "SDL3-LICENSE.txt"),
        (psxrecomp_root / "bios" / "OpenBIOS.LICENSE", lic_dir / "OpenBIOS.LICENSE"),
        (recomp_ui_root / "LICENSE", lic_dir / "recomp-ui-LICENSE.txt"),
        (recomp_ui_root / "src" / "third_party" / "imgui" / "LICENSE.txt", lic_dir / "imgui-LICENSE.txt"),
        (static_lic / "tinyfiledialogs-3.21.3-notice.txt", lic_dir / "tinyfiledialogs-LICENSE.txt"),
        (static_lic / "stb-image-write-stb_image_write-LICENSE.txt", lic_dir / "stb_image_write-LICENSE.txt"),
        (recomp_ui_root / "assets" / "common" / "img" / "NOTICE.md", lic_dir / "recomp-ui-img-NOTICE.md"),
        (psxrecomp_root / "tools" / "release" / "licenses" / "fonts" / "LatoLatin-OFL-1.1.txt", lic_dir / "LatoLatin-OFL-1.1.txt"),
        (psxrecomp_root / "tools" / "release" / "licenses" / "fonts" / "Noto-OFL-1.1.txt", lic_dir / "Noto-OFL-1.1.txt"),
        (psxrecomp_root / "lib" / "retcomm-rbengine" / "LICENSE", lic_dir / "retcomm-rbengine-LICENSE.txt"),
        (psxrecomp_root / "lib" / "recomp-net" / "LICENSE", lic_dir / "recomp-net-LICENSE.txt"),
        (psxrecomp_root / "recompiler" / "lib" / "rabbitizer" / "LICENSE", lic_dir / "rabbitizer-LICENSE.txt"),
        (psxrecomp_root / "recompiler" / "lib" / "ELFIO" / "LICENSE.txt", lic_dir / "ELFIO-LICENSE.txt"),
        (psxrecomp_root / "recompiler" / "lib" / "fmt" / "LICENSE.rst", lic_dir / "fmt-LICENSE.rst"),
        (
            psxrecomp_root / "external" / "shared-cores" / "recomp-image-core" / "LICENSE",
            lic_dir / "recomp-image-core-LICENSE.txt",
        ),
        (
            psxrecomp_root / "external" / "shared-cores" / "recomp-image-core" / "PERMISSIONS.md",
            lic_dir / "recomp-image-core-PERMISSIONS.md",
        ),
    ]
    for core in (
        "mips-recomp-core",
        "recomp-audio-core",
        "recomp-persistence-core",
        "recomp-input-core",
        "recomp-presentation-core",
        "recomp-diagnostics-core",
        "recomp-mod-core",
    ):
        license_copies.append(
            (
                psxrecomp_root / "external" / "shared-cores" / core / "LICENSE",
                lic_dir / "shared-cores" / f"{core}-LICENSE.txt",
            )
        )
    for rt_lic in (
        "FidelityFX-FSR1-LICENSE.txt",
        "json11-LICENSE.txt",
        "libchdr-NOTICES.txt",
        "libwebp-NOTICES.txt",
        "stb_image-NOTICES.txt",
        "toml11-NOTICES.txt",
        "xxhash-NOTICES.txt",
    ):
        license_copies.append((psxrecomp_root / "runtime" / "licenses" / rt_lic, lic_dir / rt_lic))

    # Texts that no checkout in the tree carries on its own: libjuice (MPL-2.0 with the offer of its source)
    # and the two faces whose letters are drawn into the atlases.
    for text in sorted((REPO_ROOT / "licenses").glob("*.txt")):
        license_copies.append((text, lic_dir / text.name))

    for src, dst in license_copies:
        copy_file(src, dst)

    # Extract verbatim zlib 1.3.1 license notice from zlib.h
    zlib_h = (toolchain_dir / "deps" / "include" / "zlib.h").read_text(encoding="utf-8")
    m_z = re.search(r"/\* zlib\.h.*?\*/", zlib_h, re.DOTALL)
    if not m_z:
        raise RuntimeError("Could not extract zlib license comment from zlib.h")
    (lic_dir / "zlib-LICENSE.txt").write_text(m_z.group(0) + "\n", encoding="utf-8")

    # Filtered font notice covering ONLY LatoLatin & NotoSansSymbols2 (OpenMoji excluded)
    (lic_dir / "recomp-ui-fonts-NOTICE.md").write_text(
        "# Bundled UI Font Licenses\n\n"
        "Note: OpenMoji (CC BY-SA 4.0) is intentionally excluded from this kit.\n\n"
        "## Noto Sans Symbols 2 (`NotoSansSymbols2-Regular.ttf`)\n"
        "Copyright (c) The Noto Project Authors\n"
        "License: SIL Open Font License 1.1 (see `licenses/Noto-OFL-1.1.txt`)\n\n"
        "## LatoLatin (`LatoLatin-Regular.ttf`, `LatoLatin-Bold.ttf`)\n"
        'Copyright (c) 2010-2015, Lukasz Dziedzic (dziedzic@typoland.com), with Reserved Font Name "Lato".\n'
        "License: SIL Open Font License 1.1 (see `licenses/LatoLatin-OFL-1.1.txt`)\n",
        encoding="utf-8",
    )

    # Build runtime_staging_files list (relative src -> dst next to player's ThrillKillRuntime.exe)
    staging: List[Dict[str, str]] = [
        {"src": "bios/openbios.bin", "dst": "bios/openbios.bin"},
        {"src": "bios/OpenBIOS.LICENSE", "dst": "bios/OpenBIOS.LICENSE"},
        {"src": "assets/branding/ThrillKill.png", "dst": "assets/psxrecomp.png"},
        {"src": "SDL_GameControllerDB/gamecontrollerdb.txt", "dst": "SDL_GameControllerDB/gamecontrollerdb.txt"},
        {"src": PROFILE_PROMPT_REGIONS_REL, "dst": PROFILE_PROMPT_REGIONS_REL},
    ]
    for rel in staged_remaster_jsons:
        staging.append({"src": rel, "dst": rel})
    for sub in ("assets/fonts", "assets/img", "assets/prompts", "assets/shaders", *(f"assets/{d}" for d in ORIGINAL_ART_DIRS), f"assets/{UPSCALERS_DIR}", "mods/bundled"):
        base = kit_dir / sub
        if base.is_dir():
            for p in sorted(base.rglob("*")):
                if p.is_file():
                    rel = p.relative_to(kit_dir).as_posix()
                    staging.append({"src": rel, "dst": rel})
    return staging


def classify_kit_file(rel: str) -> Tuple[str, str]:
    if rel == "tools/psxrecomp-game.exe":
        return ("psxrecomp-recompiler", "PolyForm-Noncommercial-1.0.0+PERMISSIONS.md; MIT")
    if rel == "tools/libchdr.dll":
        return ("libchdr", "BSD-3-Clause")
    if rel.startswith("compiler/bin/") or rel.startswith("compiler/lib/clang/"):
        return ("llvm-mingw-clang-lld", "Apache-2.0-WITH-LLVM-exception")
    if rel.startswith("compiler/x86_64-w64-mingw32/"):
        return ("mingw-w64-ucrt", "ZPL-2.1; MIT; Public-Domain")
    if rel == "runtime/lib/link_args.txt":
        return ("thrill-kill-build-recipe", "Project-Original")
    if rel.startswith("runtime/lib/"):
        name = Path(rel).name
        if name in PREBUILT_LIB_META:
            return PREBUILT_LIB_META[name]
        return ("psxrecomp-runtime-lib", "PolyForm-Noncommercial-1.0.0+PERMISSIONS.md")
    if rel.startswith("runtime/include/"):
        return ("psxrecomp-runtime-headers", "PolyForm-Noncommercial-1.0.0+PERMISSIONS.md")
    if rel.startswith("bios/openbios.") or rel.startswith("bios/OpenBIOS."):
        return ("openbios", "MIT")
    if rel.startswith("bios/"):
        return ("psxrecomp-bios-profile", "PolyForm-Noncommercial-1.0.0+PERMISSIONS.md")
    if rel.startswith("SDL_GameControllerDB/"):
        return ("SDL_GameControllerDB", "Zlib")
    if rel.startswith("assets/shaders/"):
        return ("thrill-kill-remaster-shaders", "Project-Original")
    if rel.startswith(("assets/branding/", "assets/prompts/", *(f"assets/{d}/" for d in ORIGINAL_ART_DIRS))):
        return ("thrill-kill-original-assets", "Project-Original")
    if rel.startswith(f"assets/{UPSCALERS_DIR}/"):
        return UPSCALER_FILES[Path(rel).name]
    if rel.startswith("assets/fonts/"):
        return ("recomp-ui-fonts", "OFL-1.1")
    if rel == "assets/img/flags.png":
        return ("recomp-ui-flags", "OFL-1.1")
    if rel.startswith("assets/img/"):
        return ("recomp-ui-assets", "MIT")
    if rel.startswith("mods/bundled/"):
        return ("psxrecomp-builtin-mods", "PolyForm-Noncommercial-1.0.0+PERMISSIONS.md")
    if rel.startswith(("profiles/", "aot/", "seeds/", "title/")):
        return ("thrill-kill-metadata", "Project-Original")
    if rel in ("THIRD_PARTY_NOTICES.md", "THIRD_PARTY_ATTRIBUTION.md", "PERMISSIONS.md", "LICENSE", "COPYING.MinGW-w64-runtime.txt") or rel.startswith("licenses/"):
        return ("notices-and-licenses", "License-Text")
    return ("kit-misc", "Project-Original")


def load_forbidden_game_hashes() -> Set[str]:
    bad: Set[str] = {SONY_SCPH1001_SHA256}
    allowlist = REPO_ROOT / DISC_ALLOWLIST_REL
    if allowlist.is_file():
        data = json.loads(allowlist.read_text(encoding="utf-8"))
        if data.get("raw_image", {}).get("sha256"):
            bad.add(data["raw_image"]["sha256"].lower())
        if data.get("single_bin_sha256"):
            bad.add(str(data["single_bin_sha256"]).lower())
        for t in data.get("toc", {}).get("tracks", []):
            if t.get("sha256"):
                bad.add(t["sha256"].lower())
        for t in data.get("tracks", []):
            if isinstance(t, dict) and t.get("sha256"):
                bad.add(t["sha256"].lower())
        for f in data.get("iso_files", []):
            if isinstance(f, dict) and f.get("sha256"):
                bad.add(f["sha256"].lower())
        if isinstance(data.get("files"), dict):
            for v in data["files"].values():
                if isinstance(v, str) and len(v) == 64:
                    bad.add(v.lower())
        if isinstance(data.get("targets"), dict):
            for item in data["targets"].values():
                if isinstance(item, dict) and item.get("sha256"):
                    bad.add(str(item["sha256"]).lower())
    return bad


def audit_kit_tree(kit_dir: Path) -> List[Dict[str, object]]:
    """Fail-closed recursive zero-game-data & GPL-exclusion audit over kit_dir."""
    forbidden_hashes = load_forbidden_game_hashes()
    files_manifest: List[Dict[str, object]] = []

    all_files = sorted(
        (p for p in kit_dir.rglob("*") if p.is_file() and p.name != "kit_manifest.json"),
        key=lambda p: p.relative_to(kit_dir).as_posix().lower(),
    )
    if not all_files:
        raise RuntimeError(f"Kit directory is empty: {kit_dir}")

    violations: List[str] = []
    for p in all_files:
        rel = p.relative_to(kit_dir).as_posix()
        rel_l = rel.lower()
        base_l = p.name.lower()
        if base_l in FORBIDDEN_BASENAMES:
            violations.append(f"Forbidden basename '{p.name}' in {rel}")
        for tok in FORBIDDEN_PATH_TOKENS:
            if tok in rel_l:
                violations.append(f"Forbidden path token '{tok}' in {rel}")
        if p.suffix.lower() in FORBIDDEN_EXTENSIONS:
            violations.append(f"Forbidden extension '{p.suffix}' in {rel}")
        if (
            rel_l.startswith("compiler/x86_64-w64-mingw32/include/")
            and p.suffix.lower() in (".h", ".inl")
            and _is_lgpl_header(p)
        ):
            violations.append(f"Unused LGPL Wine/MinGW header leaked into kit: {rel}")
        digest = sha256_file(p)
        if digest in forbidden_hashes:
            violations.append(f"SHA-256 matches copyrighted game/BIOS content: {rel} ({digest})")
        comp, lic = classify_kit_file(rel)
        files_manifest.append(
            {
                "path": rel,
                "bytes": p.stat().st_size,
                "sha256": digest,
                "component": comp,
                "license": lic,
            }
        )

    if violations:
        raise RuntimeError("Zero-game-data/license kit audit FAILED:\n  " + "\n  ".join(violations[:30]))
    return files_manifest


def validate_manifest_against_schema(manifest: Dict[str, object], schema_path: Path) -> None:
    """Validate manifest top-level and nested required contracts (stdlib-only)."""
    schema = json.loads(schema_path.read_text(encoding="utf-8"))
    for key in schema["required"]:
        if key not in manifest:
            raise RuntimeError(f"kit_manifest.json missing required top-level key: {key}")
    for section in ("provenance", "zero_game_data_attestation", "tools", "compile_recipe", "summary"):
        sec_schema = schema["properties"][section]
        sec_val = manifest[section]
        for key in sec_schema["required"]:
            if key not in sec_val:
                raise RuntimeError(f"kit_manifest.json.{section} missing required key: {key}")
    att = manifest["zero_game_data_attestation"]
    for flag in ("game_data_present", "sony_bios_present", "gpl_tools_present", "openmoji_present", "aurora_gpl_present"):
        if att[flag] is not False:
            raise RuntimeError(f"Attestation violation: {flag} must be false")
    if att["symbol_audit_passed"] is not True:
        raise RuntimeError("Attestation violation: symbol_audit_passed must be true")


def build_kit(out_dir: Path, jobs: int, keep_stage: bool) -> Dict[str, object]:
    # Safety guard: NEVER write into ready/
    resolved_out = out_dir.resolve()
    if "ready" in {part.lower() for part in resolved_out.parts}:
        raise RuntimeError(f"Refusing to write inside a ready/ directory: {resolved_out}")

    toolchain_dir = REPO_ROOT / "tools" / "retcomm-win64"
    vulkan_sdk, _vk_inc_dir, glslc_exe, spirv_val_exe = resolve_vulkan_sdk()
    build_env = make_build_env(toolchain_dir, vulkan_sdk)
    cmake_exe = toolchain_dir / "bin" / "cmake.exe"
    ninja_exe = toolchain_dir / "bin" / "ninja.exe"
    ar_exe = toolchain_dir / "bin" / "llvm-ar.exe"
    nm_exe = toolchain_dir / "bin" / "llvm-nm.exe"
    readobj_exe = toolchain_dir / "bin" / "llvm-readobj.exe"
    windres_exe = toolchain_dir / "bin" / "llvm-windres.exe"
    clang_exe = toolchain_dir / "bin" / "x86_64-w64-mingw32-clang.exe"
    clangxx_exe = toolchain_dir / "bin" / "x86_64-w64-mingw32-clang++.exe"

    # Clean output directory first so no stale files can ever persist.
    rmtree_force(resolved_out)
    resolved_out.mkdir(parents=True, exist_ok=True)

    stage_root = resolved_out / "_build_stage"
    stage_src = stage_root / "src"
    stage_build = stage_root / "build"
    stage_src.mkdir(parents=True, exist_ok=True)
    stage_build.mkdir(parents=True, exist_ok=True)

    try:
        pins = read_staging_pins()
        version, title_hooks, standalone_title_hooks = read_title_hooks()
        overlay_abi_ver, overlay_cg_ver = parse_overlay_abi_constants(
            REPO_ROOT / "psxrecomp" / "runtime" / "include" / "overlay_api.h"
        )
        cg_res = run_cmd(
            [REPO_ROOT / "tools" / "psxrecomp-win64" / "psxrecomp-game.exe", "--codegen-hash"],
            cwd=REPO_ROOT,
            env=build_env,
            capture=True,
        )
        codegen_hash = cg_res.stdout.strip()

        # Step 1: Pre-generate MIT OpenBIOS C sources & compile/validate all 15 remaster SPIR-V shaders
        openbios_sha256 = pregenerate_openbios(stage_build, toolchain_dir, build_env)
        remaster_shaders_dir = compile_remaster_shaders(
            stage_root, toolchain_dir, glslc_exe, spirv_val_exe, build_env
        )

        # Step 2: Configure & build clean-room runtime + shared cores + recomp-ui + OpenBIOS
        write_synthetic_cmake_project(stage_src, version, title_hooks, vulkan_sdk)
        retcomm_python_posix = (toolchain_dir / "python" / "python.exe").as_posix()
        run_cmd(
            [
                cmake_exe,
                "-S",
                str(stage_src),
                "-B",
                str(stage_build),
                "-G",
                "Ninja",
                f"-DCMAKE_MAKE_PROGRAM={ninja_exe.as_posix()}",
                f"-DCMAKE_C_COMPILER={clang_exe.as_posix()}",
                f"-DCMAKE_CXX_COMPILER={clangxx_exe.as_posix()}",
                f"-DCMAKE_RC_COMPILER={windres_exe.as_posix()}",
                f"-DPython3_EXECUTABLE={retcomm_python_posix}",
                f"-DPSX_PYTHON={retcomm_python_posix}",
                "-DCMAKE_BUILD_TYPE=Release",
            ],
            cwd=stage_root,
            env=build_env,
            label="Configuring clean-room psxrecomp runtime + Vulkan + recomp-ui + OpenBIOS",
        )

        run_cmd(
            [cmake_exe, "--build", str(stage_build), "--target", "tk-kit-runtime", "-j", str(jobs)],
            cwd=stage_root,
            env=build_env,
            label=f"Compiling clean-room generic runtime objects & static libraries (-j{jobs})",
        )

        # Step 3: Parse exact object list, static libs, system libs, and compile defines
        obj_paths, static_libs, sys_libs = parse_ninja_link_rule(stage_build / "build.ninja", stage_build)
        verify_vulkan_enabled_in_build(stage_build / "compile_commands.json")
        contract_defines = extract_stub_compile_defines(stage_build / "compile_commands.json")
        verify_pgxp_enabled_in_build(contract_defines)
        verify_netplay_enabled_in_build(contract_defines, static_libs, nm_exe, build_env)

        # Map object paths -> source paths and full compile_commands entries
        cc_entries = json.loads((stage_build / "compile_commands.json").read_text(encoding="utf-8"))
        obj_to_src: Dict[Path, Path] = {}
        obj_to_entry: Dict[Path, Dict[str, object]] = {}
        for entry in cc_entries:
            out_rel = entry.get("output")
            src_file = entry.get("file")
            if out_rel and src_file:
                op = Path(out_rel)
                if not op.is_absolute():
                    op = stage_build / op
                op_res = op.resolve()
                obj_to_src[op_res] = Path(src_file).resolve()
                obj_to_entry[op_res] = entry

        title_hook_set = {p.resolve() for p in title_hooks}
        core_objs: List[Path] = []
        hook_objs: List[Path] = []
        fallback_ov_objs: List[Path] = []
        openbios_full_obj: Optional[Path] = None
        openbios_dispatch_obj: Optional[Path] = None

        for obj in obj_paths:
            src = obj_to_src.get(obj)
            src_str = (src.as_posix() if src else obj.as_posix())
            src_low = src_str.lower()
            name_l = obj.name.lower()

            # Drop RC objects from CMake (replaced by unified thrillkill_res.o)
            if name_l.endswith(".res") or "_app_icon" in name_l or "_manifest" in name_l:
                continue

            # OpenBIOS full body (in ENHANCED mode psx_openbios_read_job.cmake
            # transforms OpenBIOS_full.c -> psx_execution/.../OpenBIOS_read_selected.c).
            if "openbios_full.c" in src_low or "openbios_read_selected.c" in src_low:
                openbios_full_obj = obj
                continue
            if "openbios_dispatch.c" in src_low:
                openbios_dispatch_obj = obj
                continue

            # Check tiny include wrappers created by psx_execution_profile
            if src and "psx_execution/" in src_str and "/sources/" in src_str and src.is_file():
                wrap_txt = src.read_text(encoding="utf-8", errors="ignore")
                if "STUB_full_00.c" in wrap_txt or "STUB_dispatch.c" in wrap_txt:
                    continue
                if "STUB_tk_ov_fallback.c" in wrap_txt:
                    fallback_ov_objs.append(obj)
                    continue

            if "stub_full_00.c" in src_low or "stub_dispatch.c" in src_low:
                continue
            if "stub_tk_ov_fallback.c" in src_low:
                fallback_ov_objs.append(obj)
                continue
            if src and src in title_hook_set:
                hook_objs.append(obj)
                continue
            core_objs.append(obj)

        if not openbios_full_obj or not openbios_dispatch_obj:
            raise RuntimeError("Failed to locate OpenBIOS_full.c.obj / OpenBIOS_dispatch.c.obj in build")
        if not core_objs:
            raise RuntimeError("Failed to locate generic runtime object files in build")
        if len(hook_objs) != len(title_hooks):
            compiled_hooks = {obj_to_src.get(o) for o in hook_objs}
            missing_hooks = sorted(
                p.relative_to(REPO_ROOT).as_posix() for p in title_hooks if p not in compiled_hooks
            )
            raise RuntimeError(
                f"Expected {len(title_hooks)} title runtime hook objects, got {len(hook_objs)}; "
                f"missing: {missing_hooks}"
            )

        lib_dst = resolved_out / "runtime" / "lib"
        lib_dst.mkdir(parents=True, exist_ok=True)
        stage_archives_dir = stage_root / "archives"
        stage_archives_dir.mkdir(parents=True, exist_ok=True)

        # Anchor zero-extern PSX_MOD_CONSTRUCTOR builtin mod objects so static-archive
        # linking always preserves psx.bezel, psx.hd-textures, psx.8mb-ram,
        # psx.playable-replays, psx.fast-loading, and psx.cd-speed.
        core_objs, core_ctor_anchor_flags = anchor_constructor_objects(
            core_objs, obj_to_src, contract_defines, clang_exe, readobj_exe, nm_exe, stage_root, stage_build, build_env
        )
        # Anchor all PSX_MOD_CONSTRUCTOR title plugins + tk_bootstrap inside
        # libtk_title_hooks.a so offline static linking includes widescreen,
        # uncapped presentation, Xbox VRAM prompts, audio, overlay-invalidation,
        # PC Settings menu, and title glue.
        hook_objs, title_ctor_anchor_flags = anchor_title_hook_objects(
            hook_objs,
            obj_to_src,
            obj_to_entry,
            clang_exe,
            clangxx_exe,
            readobj_exe,
            nm_exe,
            stage_root,
            stage_build,
            build_env,
        )
        ctor_anchor_flags = core_ctor_anchor_flags + title_ctor_anchor_flags
        print(
            f"[build_kit] Anchored {len(core_ctor_anchor_flags)} builtin mod unit(s) + "
            f"{len(title_ctor_anchor_flags)} title runtime plugin anchor(s)."
        )

        # Archive intermediate components for clean symbol auditing, then merge
        # into runtime/lib/libpsxrecomp_runtime.a (matching host/tk_build_worker.cpp).
        core_stage_a = stage_archives_dir / "libpsxrt_core.a"
        fallback_stage_a = stage_archives_dir / "libpsxrt_overlay_fallback.a"
        archive_objects(ar_exe, core_objs, core_stage_a, stage_root, build_env)
        if hook_objs:
            archive_objects(ar_exe, hook_objs, lib_dst / "libtk_title_hooks.a", stage_root, build_env)
        if fallback_ov_objs:
            archive_objects(ar_exe, fallback_ov_objs, fallback_stage_a, stage_root, build_env)

        # Stage OpenBIOS object files AND archive into runtime/lib/libopenbios.a
        copy_file(openbios_full_obj, lib_dst / "OpenBIOS_full.o")
        copy_file(openbios_dispatch_obj, lib_dst / "OpenBIOS_dispatch.o")
        archive_objects(
            ar_exe,
            [lib_dst / "OpenBIOS_full.o", lib_dst / "OpenBIOS_dispatch.o"],
            lib_dst / "libopenbios.a",
            stage_root,
            build_env,
        )

        # Compile unified Windows resource object (icon + UTF-8 manifest)
        rc_path = stage_root / "thrillkill_res.rc"
        ico_fwd = (REPO_ROOT / "assets" / "branding" / "ThrillKill.ico").as_posix()
        manifest_fwd = (REPO_ROOT / "psxrecomp" / "assets" / "windows" / "psxrecomp.manifest").as_posix()
        rc_path.write_text(
            f'IDI_ICON1 ICON "{ico_fwd}"\n'
            f'1 24 "{manifest_fwd}"\n',
            encoding="utf-8",
        )
        run_cmd(
            [windres_exe, "-O", "coff", "-i", str(rc_path), "-o", str(lib_dst / "thrillkill_res.o")],
            cwd=stage_root,
            env=build_env,
            label="Compiling unified thrillkill_res.o (icon + UTF-8 manifest)",
        )

        # Partition static dependencies: libSDL3.a & libz.a stay standalone as
        # probed by host/tk_build_worker.cpp; all engine/shared-core/chdr/webp
        # archives merge cleanly into runtime/lib/libpsxrecomp_runtime.a.
        merge_inputs: List[Path] = [core_stage_a]
        audio_core_path: Optional[Path] = None
        for lib_path in static_libs:
            low_name = lib_path.name.lower()
            if low_name == "libsdl3.a":
                copy_file(lib_path, lib_dst / "libSDL3.a")
                continue
            if low_name == "libz.a":
                copy_file(lib_path, lib_dst / "libz.a")
                continue
            if low_name == "librecomp_audio_core.a":
                audio_core_path = lib_path
            if lib_path not in merge_inputs:
                merge_inputs.append(lib_path)

        # Ensure libSDL3.a and libz.a are present in runtime/lib/
        for dep_name in ("libSDL3.a", "libz.a"):
            if not (lib_dst / dep_name).is_file():
                copy_file(toolchain_dir / "deps" / "lib" / dep_name, lib_dst / dep_name)

        # Step 4: Symbol audit BEFORE merging overlay fallback (ensures core has ZERO
        # game/overlay/BIOS/aurora symbols)
        sym_stats = audit_archive_symbols(
            nm_exe,
            core_stage_a,
            lib_dst / "OpenBIOS_dispatch.o",
            lib_dst / "libtk_title_hooks.a" if hook_objs else None,
            audio_core_path,
            build_env,
        )
        print(
            "[build_kit] Symbol audit PASSED: "
            f"core={sym_stats['libpsxrt_core_defined_symbols']} syms, "
            f"openbios={sym_stats['openbios_dispatch_defined_symbols']} syms, "
            f"hooks={sym_stats['libtk_title_hooks_defined_symbols']} syms"
        )

        # Append 0-entry static overlay fallback at tail of libpsxrecomp_runtime.a:
        #   - Strategy A links player tk_ov_table.o BEFORE the archive -> wins!
        #   - Boot-only / host/tk_build_worker.cpp pulls the 0-entry fallback cleanly!
        if fallback_stage_a.is_file():
            merge_inputs.append(fallback_stage_a)
        merge_archives_mri(ar_exe, merge_inputs, lib_dst / "libpsxrecomp_runtime.a", stage_root, build_env)

        # Normalize system library list (preserve order, guarantee -lwinpthread and -lm at end)
        ordered_sys_libs: List[str] = []
        for flag in sys_libs:
            if flag not in ordered_sys_libs:
                ordered_sys_libs.append(flag)
        for tail_lib in ("-lwinpthread", "-lm"):
            if tail_lib in ordered_sys_libs:
                ordered_sys_libs.remove(tail_lib)
            ordered_sys_libs.append(tail_lib)

        # Write runtime/lib/link_args.txt consumed directly by host/tk_build_worker.cpp
        # (pure portable flags, zero hardcoded workstation or CWD paths).
        host_already_passes = {
            "-lopengl32", "-lwinmm", "-limm32", "-lole32", "-loleaut32",
            "-lversion", "-luuid", "-ladvapi32", "-lsetupapi", "-lshell32",
            "-ldinput8", "-lgdi32", "-luser32", "-lkernel32", "-lws2_32", "-liphlpapi",
        }
        extra_sys_libs = [s for s in ordered_sys_libs if s.lower() not in host_already_passes]
        link_args_lines = [
            "# Portable static link flags appended by host/tk_build_worker.cpp into link.rsp",
            "-Wl,--stack,67108864",
            REPRODUCIBLE_LINK_FLAG,
            "-static-libgcc",
            "-static-libstdc++",
        ] + ctor_anchor_flags + extra_sys_libs
        (lib_dst / "link_args.txt").write_text("\n".join(link_args_lines) + "\n", encoding="utf-8")

        # Step 5: Stage trimmed x86_64 LLVM/MinGW toolchain + headers/assets/metadata/licenses
        stage_trimmed_toolchain(resolved_out, toolchain_dir)
        runtime_staging_files = stage_headers_assets_metadata_licenses(
            resolved_out,
            stage_build,
            toolchain_dir,
            standalone_title_hooks,
            contract_defines,
            remaster_shaders_dir,
        )

        # Verify overlay_codegen_hash.h matches psxrecomp-game.exe --codegen-hash
        cgh_txt = (resolved_out / "runtime" / "include" / "overlay_codegen_hash.h").read_text(encoding="utf-8")
        if codegen_hash.lower() not in cgh_txt.lower():
            raise RuntimeError(
                f"overlay_codegen_hash.h does not match psxrecomp-game --codegen-hash ({codegen_hash}):\n{cgh_txt}"
            )

        staged_static_libs = [
            "runtime/lib/libpsxrecomp_runtime.a",
            "runtime/lib/libSDL3.a",
            "runtime/lib/libz.a",
        ]
        if (lib_dst / "libtk_title_hooks.a").is_file():
            staged_static_libs.insert(0, "runtime/lib/libtk_title_hooks.a")
        merged_archive_count = len(merge_inputs)

    finally:
        if not keep_stage:
            rmtree_force(stage_root)

    # Step 6: Fail-closed recursive zero-game-data & license audit
    files_manifest = audit_kit_tree(resolved_out)

    # Build prebuilt_libraries inventory
    prebuilt_libs: List[Dict[str, object]] = []
    ar_member_counts = {
        "libpsxrecomp_runtime.a": len(core_objs),
        "libopenbios.a": 2,
        "libtk_title_hooks.a": len(hook_objs),
    }
    for p in sorted((resolved_out / "runtime" / "lib").iterdir()):
        if not p.is_file() or p.suffix.lower() not in (".a", ".o"):
            continue
        rel = p.relative_to(resolved_out).as_posix()
        kind = (
            "static_archive"
            if p.suffix == ".a"
            else ("resource_object" if p.name == "thrillkill_res.o" else "object_file")
        )
        comp, lic = PREBUILT_LIB_META.get(p.name, ("psxrecomp-runtime-dep", "Permissive"))
        entry: Dict[str, object] = {
            "path": rel,
            "kind": kind,
            "bytes": p.stat().st_size,
            "sha256": sha256_file(p),
            "component": comp,
            "license": lic,
        }
        if p.name in ar_member_counts:
            entry["member_count"] = ar_member_counts[p.name]
        if p.name == "libpsxrecomp_runtime.a":
            entry["notes"] = f"Merged from {merged_archive_count} clean-room archives (runtime+recomp-ui+shared-cores+chdr+webp+overlay-fallback)"
        prebuilt_libs.append(entry)

    # Compute deterministic kit tree hash over all staged files
    tree_hasher = hashlib.sha256()
    total_bytes = 0
    for fentry in files_manifest:
        tree_hasher.update(f"{fentry['path']}\t{fentry['sha256']}\t{fentry['bytes']}\n".encode("utf-8"))
        total_bytes += int(fentry["bytes"])

    # Build compiler flag list synchronized with libpsxrecomp_runtime.a
    c_compile_args = [
        "-c",
        "-O2",
        "-std=c11",
        "-fzero-initialized-in-bss",
        "-ffp-contract=off",
        "-w",
        "-ffile-prefix-map={gen_dir}=/gen",
        "-ffile-prefix-map={kit_root}=/kit",
        "-I{kit_root}/runtime/include",
        "-I{gen_dir}",
    ] + [f"-D{d}" for d in contract_defines] + [
        "{src}",
        "-o",
        "{obj}",
    ]

    overlay_dll_compile_args = [
        "-shared",
        "-O2",
        "-std=c11",
        "-fzero-initialized-in-bss",
        "-ffp-contract=off",
        "-DNDEBUG",
        "-w",
        "-DPSX_OVERLAY_DLL_BUILD",
        "-DPSX_NO_DEBUG_TOOLS=1",
        "-DPSX_ENABLE_BLOCK_CYCLES=1",
        "-DPSX_PGXP=1",
        "-DPSX_OVERLAY_FLAVOR=2",
        "-I{kit_root}/runtime/include",
        "{src}",
        "-o",
        "{dll}",
        "-lm",
    ]

    manifest: Dict[str, object] = {
        "schema_version": 1,
        "kit_id": f"thrill-kill-clean-kit-{version}",
        "title_key": TITLE_KEY,
        "target_abi": TARGET_ABI,
        "built_utc": dt.datetime.now(dt.timezone.utc).replace(microsecond=0).isoformat().replace("+00:00", "Z"),
        "provenance": {
            "psxrecomp_commit": pins["psxrecomp_commit"],
            "recomp_ui_commit": pins["recomp_ui_commit"],
            "toolchain_pack": pins["toolchain_pack"],
            "llvm_version": pins["llvm_version"],
            "sdl3_version": pins["sdl3_version"],
            "zlib_version": pins["zlib_version"],
            "openbios_sha256": openbios_sha256,
            "codegen_hash": codegen_hash,
            "overlay_abi_version": overlay_abi_ver,
            "overlay_codegen_ver": overlay_cg_ver,
            "overlay_flavor": 2,
            "execution_profile": "ENHANCED",
            "build_mode": "release",
            "max_players": 5,
            "memcard_slots": 2,
            "pgxp_enabled": True,
            "vulkan_enabled": True,
            "netplay_enabled": True,
            "debug_tools_enabled": False,
            "tcp_debug_enabled": False,
            "diagnostic_rings_enabled": False,
        },
        "zero_game_data_attestation": {
            "game_data_present": False,
            "sony_bios_present": False,
            "gpl_tools_present": False,
            "openmoji_present": False,
            "aurora_gpl_present": False,
            "symbol_audit_passed": True,
            "excluded_items_verified": [
                "busybox.exe",
                "ccache.exe",
                "mingw32-make.exe",
                "gendef.exe",
                "recomp-audio::aurora-gpl",
                "OpenMoji-black-glyf.ttf",
                "pcsx-redux",
                "mame",
                "mkpsxiso",
                "references/",
                "rom/",
                "disc/",
                "docs/evidence/",
                "SCPH1001.BIN",
                "generated-game-C-and-objects",
                "wine-lgpl-mingw-headers",
                "fntrace.h",
                "shader_compile_report.json",
            ],
        },
        "tools": {
            "psxrecomp_game": "tools/psxrecomp-game.exe",
            "libchdr": "tools/libchdr.dll",
            "clang": "compiler/bin/clang.exe",
            "clangxx": "compiler/bin/clang++.exe",
            "lld": "compiler/bin/ld.lld.exe",
            "bios_profile": "bios/SCPH1001.toml",
            "openbios_bin": "bios/openbios.bin",
            "openbios_license": "bios/OpenBIOS.LICENSE",
            "openbios_toml": "bios/OpenBIOS.toml",
            "runtime_include_dir": "runtime/include",
            "runtime_lib_dir": "runtime/lib",
            "runtime_link_args": "runtime/lib/link_args.txt",
            "disc_allowlist": DISC_ALLOWLIST_REL,
            "aot_overlays": "aot/overlays.json",
            "seeds_dir": "seeds",
            "seeds_boot": "seeds/ghidra_funcs.txt",
            "seeds_game_exe": "seeds/game_exe_seeds.txt",
            "title_hooks_dir": "title/hooks",
            "game_toml_template": "title/game.toml",
            "controller_db": "SDL_GameControllerDB/gamecontrollerdb.txt",
            "app_icon": "assets/branding/ThrillKill.ico",
        },
        "compile_recipe": {
            "codegen_boot_args": [
                "{boot_exe}",
                "--seeds",
                "{kit_root}/seeds/ghidra_funcs.txt",
                "--ws-config",
                "{kit_root}/title/game.toml",
                "--out-dir",
                "{gen_dir}",
                "--strict",
                "--project-root",
                "{kit_root}",
                "--bios-profile",
                "{kit_root}/bios/SCPH1001.toml",
            ],
            "codegen_overlay_exe_args": [
                "{exe_path}",
                "--overlay",
                "--seeds",
                "{seeds_file}",
                "--ws-config",
                "{kit_root}/title/game.toml",
                "--bios-profile",
                "{kit_root}/bios/SCPH1001.toml",
                "--project-root",
                "{kit_root}",
                "--out-dir",
                "{gen_dir}",
            ],
            "codegen_overlay_raw_args": [
                "{bin_path}",
                "--overlay",
                "--raw-module-base",
                "{load_addr}",
                "--raw-module-entry",
                "{entry_addr}",
                "--seeds",
                "{seeds_file}",
                "--ws-config",
                "{kit_root}/title/game.toml",
                "--bios-profile",
                "{kit_root}/bios/SCPH1001.toml",
                "--project-root",
                "{kit_root}",
                "--out-dir",
                "{gen_dir}",
            ],
            "c_compiler": "compiler/bin/clang.exe",
            "c_compile_args": c_compile_args,
            "overlay_dll_compile_args": overlay_dll_compile_args,
            "linker_driver": "compiler/bin/clang++.exe",
            "linker_executable": "compiler/bin/ld.lld.exe",
            "link_driver_args": [
                "-fuse-ld=lld",
                "-mwindows",
                "-static",
                "-static-libgcc",
                "-static-libstdc++",
                "-Wl,--stack,67108864",
                REPRODUCIBLE_LINK_FLAG,
                "-o",
                "{output_exe}",
                "@{link_rsp}",
            ],
            "link_rsp_template": {
                "prefix_flags": ctor_anchor_flags,
                "prebuilt_objects": [
                    "runtime/lib/OpenBIOS_full.o",
                    "runtime/lib/OpenBIOS_dispatch.o",
                    "runtime/lib/thrillkill_res.o",
                ],
                "static_libraries_group": staged_static_libs,
                "fallback_archives": [],
                "system_libraries": ordered_sys_libs,
            },
            "runtime_contract_defines": contract_defines,
            "runtime_staging_files": runtime_staging_files,
        },
        "prebuilt_libraries": prebuilt_libs,
        "summary": {
            "file_count": len(files_manifest),
            "total_bytes": total_bytes,
            "kit_tree_sha256": tree_hasher.hexdigest(),
        },
        "files": files_manifest,
    }

    validate_manifest_against_schema(manifest, SCHEMA_PATH)

    manifest_path = resolved_out / "kit_manifest.json"
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")

    print(
        f"[build_kit] SUCCESS -> {resolved_out}\n"
        f"  Files: {len(files_manifest)} (+ kit_manifest.json)\n"
        f"  Total size: {total_bytes / (1024 * 1024):.2f} MiB ({total_bytes:,} bytes)\n"
        f"  Prebuilt libs/objs: {len(prebuilt_libs)}\n"
        f"  Kit tree SHA-256: {manifest['summary']['kit_tree_sha256']}"
    )
    return manifest


def verify_existing_kit(kit_dir: Path) -> None:
    manifest_path = kit_dir / "kit_manifest.json"
    if not manifest_path.is_file():
        raise FileNotFoundError(f"Missing kit_manifest.json in {kit_dir}")
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    validate_manifest_against_schema(manifest, SCHEMA_PATH)
    actual_files = audit_kit_tree(kit_dir)
    actual_map = {f["path"]: (f["sha256"], f["bytes"]) for f in actual_files}
    expected_map = {f["path"]: (f["sha256"], f["bytes"]) for f in manifest["files"]}
    if actual_map != expected_map:
        missing = sorted(set(expected_map) - set(actual_map))
        extra = sorted(set(actual_map) - set(expected_map))
        changed = sorted(k for k in set(expected_map) & set(actual_map) if actual_map[k] != expected_map[k])
        raise RuntimeError(
            f"Kit integrity mismatch! missing={len(missing)} extra={len(extra)} changed={len(changed)}"
        )
    print(f"[build_kit] VERIFY OK: {len(actual_files)} files match kit_manifest.json SHA-256s.")


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = argparse.ArgumentParser(description="Build the content-free Thrill Kill local compiler kit.")
    parser.add_argument("--out-dir", type=Path, default=DEFAULT_OUT_DIR, help="Output directory (default: work/clean-kit)")
    parser.add_argument("--jobs", type=int, default=max(1, min(os.cpu_count() or 4, 12)), help="Parallel build jobs")
    parser.add_argument("--keep-stage", action="store_true", help="Keep _build_stage inside out-dir for inspection")
    parser.add_argument("--verify-only", action="store_true", help="Verify an existing kit against kit_manifest.json")
    args = parser.parse_args(argv)

    if args.verify_only:
        verify_existing_kit(args.out_dir.resolve())
        return 0

    build_kit(args.out_dir, args.jobs, args.keep_stage)
    return 0


if __name__ == "__main__":
    sys.exit(main())

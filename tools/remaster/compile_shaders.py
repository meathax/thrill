#!/usr/bin/env python3
"""
tools/remaster/compile_shaders.py

Shader discovery, SPIR-V compilation, and spirv-val verification pipeline for
the Thrill Kill PC Remaster (`src/render/shaders/`).

Discovers all Vulkan GLSL shaders (`.vert`, `.frag`, `.comp`, `.rgen`,
`.rmiss`, `.rchit`, `.rahit`) under `src/render/shaders/`, compiles each to
SPIR-V (`--target-env=vulkan1.3`) using `glslc.exe` (falling back to
`glslangValidator.exe`), validates every produced `.spv` with `spirv-val.exe`,
writes outputs and a JSON report under `work/remaster-shaders/`, and prints a
clean summary table (or JSON with `--json`).

Zero external Python dependencies (standard library only).
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys
import time
from dataclasses import asdict, dataclass
from pathlib import Path
from typing import Dict, List, Optional, Sequence, Tuple

REPO_ROOT = Path(__file__).resolve().parent.parent.parent
DEFAULT_SHADER_DIR = REPO_ROOT / "src" / "render" / "shaders"
DEFAULT_OUT_DIR = REPO_ROOT / "work" / "remaster-shaders"
DEFAULT_TARGET_ENV = "vulkan1.3"
DEFAULT_SDK_HINTS = (
    r"C:\VulkanSDK\1.4.363.0",
)

SHADER_EXTENSIONS = frozenset({
    ".vert",
    ".frag",
    ".comp",
    ".rgen",
    ".rmiss",
    ".rchit",
    ".rahit",
})

SPIRV_MAGIC = 0x07230203


@dataclass
class ShaderResult:
    source: str
    stage: str
    output: str
    compiler: str
    compile_ok: bool
    validate_ok: bool
    ok: bool
    spv_bytes: int
    spv_version: str
    spv_sha256: str
    compile_ms: float
    validate_ms: float
    compile_cmd: List[str]
    validate_cmd: List[str]
    compile_stderr: str
    validate_stderr: str


def _candidate_sdk_bin_dirs() -> List[Path]:
    dirs: List[Path] = []
    seen: set[str] = set()

    def _add(p: Path) -> None:
        key = str(p).lower()
        if key not in seen and p.is_dir():
            seen.add(key)
            dirs.append(p)

    env_sdk = os.environ.get("VULKAN_SDK", "")
    hints = (env_sdk, *DEFAULT_SDK_HINTS) if env_sdk else DEFAULT_SDK_HINTS
    for hint in hints:
        if hint:
            base = Path(hint)
            _add(base / "Bin")
            _add(base / "bin")

    # Also scan C:\VulkanSDK\* newest first if present
    sdk_root = Path(r"C:\VulkanSDK")
    if sdk_root.is_dir():
        for child in sorted(sdk_root.iterdir(), reverse=True):
            _add(child / "Bin")
            _add(child / "bin")

    return dirs


def find_tool(names: Sequence[str], override: Optional[str] = None) -> Optional[Path]:
    if override:
        p = Path(override)
        if p.is_file():
            return p
        found = shutil.which(override)
        return Path(found) if found else None

    for bin_dir in _candidate_sdk_bin_dirs():
        for name in names:
            candidate = bin_dir / name
            if candidate.is_file():
                return candidate

    for name in names:
        found = shutil.which(name)
        if found:
            return Path(found)

    return None


def discover_shaders(shader_dir: Path) -> List[Path]:
    if not shader_dir.is_dir():
        return []
    found = [
        p for p in shader_dir.rglob("*")
        if p.is_file() and p.suffix.lower() in SHADER_EXTENSIONS
    ]
    return sorted(found, key=lambda p: p.relative_to(shader_dir).as_posix().lower())


def inspect_spv_header(spv_path: Path) -> Tuple[int, str, str]:
    data = spv_path.read_bytes()
    size = len(data)
    sha256 = hashlib.sha256(data).hexdigest()
    version = "invalid"
    if size >= 20 and (size % 4 == 0):
        magic, ver_word = struct.unpack_from("<II", data, 0)
        if magic == SPIRV_MAGIC:
            major = (ver_word >> 16) & 0xFF
            minor = (ver_word >> 8) & 0xFF
            version = f"{major}.{minor}"
    return size, version, sha256


def compile_one_shader(
    shader_path: Path,
    shader_root: Path,
    out_dir: Path,
    target_env: str,
    compiler_kind: str,
    compiler_path: Path,
    spirv_val_path: Optional[Path],
    validate: bool,
    extra_defines: Sequence[str],
) -> ShaderResult:
    rel = shader_path.relative_to(shader_root)
    stage = shader_path.suffix.lower().lstrip(".")
    out_path = out_dir / rel.parent / f"{shader_path.name}.spv"
    out_path.parent.mkdir(parents=True, exist_ok=True)

    if out_path.exists():
        out_path.unlink()

    if compiler_kind == "glslc":
        compile_cmd = [
            str(compiler_path),
            f"--target-env={target_env}",
            "-I", str(shader_root),
            "-I", str(shader_path.parent),
            *[f"-D{d}" for d in extra_defines],
            str(shader_path),
            "-o", str(out_path),
        ]
    else:
        compile_cmd = [
            str(compiler_path),
            "-V",
            "--target-env", target_env,
            f"-I{shader_root}",
            f"-I{shader_path.parent}",
            *[f"-D{d}" for d in extra_defines],
            str(shader_path),
            "-o", str(out_path),
        ]

    t0 = time.perf_counter()
    try:
        cproc = subprocess.run(
            compile_cmd,
            capture_output=True,
            text=True,
            check=False,
            timeout=60,
        )
        compile_ms = (time.perf_counter() - t0) * 1000.0
        compile_stderr = "\n".join(
            s for s in (cproc.stdout.strip(), cproc.stderr.strip()) if s
        )
        compile_ok = (cproc.returncode == 0) and out_path.is_file() and out_path.stat().st_size > 0
    except subprocess.TimeoutExpired:
        compile_ms = (time.perf_counter() - t0) * 1000.0
        compile_stderr = "Shader compiler timed out after 60s"
        compile_ok = False

    spv_bytes = 0
    spv_version = "none"
    spv_sha256 = ""
    validate_cmd: List[str] = []
    validate_stderr = ""
    validate_ms = 0.0
    validate_ok = False

    if compile_ok:
        spv_bytes, spv_version, spv_sha256 = inspect_spv_header(out_path)
        if spv_version == "invalid":
            compile_ok = False
            compile_stderr = (compile_stderr + "\nInvalid SPIR-V header magic").strip()

    if compile_ok and validate:
        if spirv_val_path is None:
            validate_ok = False
            validate_stderr = "spirv-val.exe not found"
        else:
            validate_cmd = [
                str(spirv_val_path),
                "--target-env", target_env,
                str(out_path),
            ]
            v0 = time.perf_counter()
            try:
                vproc = subprocess.run(
                    validate_cmd,
                    capture_output=True,
                    text=True,
                    check=False,
                    timeout=60,
                )
                validate_ms = (time.perf_counter() - v0) * 1000.0
                validate_stderr = "\n".join(
                    s for s in (vproc.stdout.strip(), vproc.stderr.strip()) if s
                )
                validate_ok = (vproc.returncode == 0)
            except subprocess.TimeoutExpired:
                validate_ms = (time.perf_counter() - v0) * 1000.0
                validate_stderr = "spirv-val timed out after 60s"
                validate_ok = False
    elif compile_ok and not validate:
        validate_ok = True

    ok = compile_ok and validate_ok
    return ShaderResult(
        source=rel.as_posix(),
        stage=stage,
        output=str(out_path.relative_to(REPO_ROOT).as_posix())
        if out_path.is_relative_to(REPO_ROOT)
        else str(out_path),
        compiler=compiler_kind,
        compile_ok=compile_ok,
        validate_ok=validate_ok,
        ok=ok,
        spv_bytes=spv_bytes,
        spv_version=spv_version,
        spv_sha256=spv_sha256,
        compile_ms=round(compile_ms, 2),
        validate_ms=round(validate_ms, 2),
        compile_cmd=compile_cmd,
        validate_cmd=validate_cmd,
        compile_stderr=compile_stderr,
        validate_stderr=validate_stderr,
    )


def print_table(report: Dict[str, object]) -> None:
    results = report["shaders"]
    assert isinstance(results, list)

    print("=" * 96)
    print("Thrill Kill Remaster — SPIR-V Shader Compilation & spirv-val Suite")
    print("=" * 96)
    print(f"Shader dir : {report['shader_dir']}")
    print(f"Output dir : {report['out_dir']}")
    print(f"Target env : {report['target_env']}")
    print(f"Compiler   : {report['compiler_kind']} ({report['compiler_path']})")
    print(f"Validator  : {report['validator_path'] or 'DISABLED'}")
    print("-" * 96)
    print(
        f"{'Shader':<30} {'Stage':<6} {'Compile':<8} {'Validate':<9} "
        f"{'SPIR-V':<7} {'Bytes':>8} {'Time(ms)':>10}"
    )
    print("-" * 96)

    for item in results:
        c_str = "PASS" if item["compile_ok"] else "FAIL"
        v_str = (
            "SKIP"
            if not report["validate_enabled"]
            else ("PASS" if item["validate_ok"] else ("SKIP" if not item["compile_ok"] else "FAIL"))
        )
        total_ms = item["compile_ms"] + item["validate_ms"]
        print(
            f"{item['source']:<30} {item['stage']:<6} {c_str:<8} {v_str:<9} "
            f"{item['spv_version']:<7} {item['spv_bytes']:>8} {total_ms:>10.2f}"
        )

    print("-" * 96)
    print(
        f"Summary: {report['passed']}/{report['total']} passed "
        f"(compile_ok={report['compile_passed']}, validate_ok={report['validate_passed']}, "
        f"failed={report['failed']}) in {report['elapsed_ms']:.2f} ms"
    )
    print(f"JSON report: {report['report_path']}")
    print("=" * 96)

    failures = [item for item in results if not item["ok"]]
    if failures:
        print("\nFailure Diagnostics:")
        for item in failures:
            print(f"\n--- {item['source']} ---")
            if item["compile_stderr"]:
                print("[compiler]")
                print(item["compile_stderr"])
            if item["validate_stderr"]:
                print("[spirv-val]")
                print(item["validate_stderr"])


def parse_args(argv: Optional[Sequence[str]] = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Compile and validate Thrill Kill remaster GLSL shaders to SPIR-V."
    )
    parser.add_argument(
        "--shader-dir",
        type=Path,
        default=DEFAULT_SHADER_DIR,
        help="Root directory to search for GLSL shaders (default: src/render/shaders)",
    )
    parser.add_argument(
        "--out-dir",
        type=Path,
        default=DEFAULT_OUT_DIR,
        help="Output directory for .spv files and JSON report (default: work/remaster-shaders)",
    )
    parser.add_argument(
        "--target-env",
        default=DEFAULT_TARGET_ENV,
        help="Target Vulkan environment for glslc/glslangValidator/spirv-val (default: vulkan1.3)",
    )
    parser.add_argument(
        "--compiler",
        choices=("auto", "glslc", "glslangValidator"),
        default="auto",
        help="Preferred GLSL-to-SPIR-V compiler (default: auto = glslc then glslangValidator)",
    )
    parser.add_argument(
        "--glslc",
        default=None,
        help="Explicit path to glslc executable",
    )
    parser.add_argument(
        "--glslang",
        default=None,
        help="Explicit path to glslangValidator executable",
    )
    parser.add_argument(
        "--spirv-val",
        default=None,
        help="Explicit path to spirv-val executable",
    )
    parser.add_argument(
        "--no-validate",
        action="store_true",
        help="Skip spirv-val validation after compiling",
    )
    parser.add_argument(
        "-D",
        "--define",
        action="append",
        default=[],
        help="Additional preprocessor define passed to shader compiler (repeatable)",
    )
    parser.add_argument(
        "--json",
        action="store_true",
        help="Print full JSON report to stdout instead of formatted table",
    )
    return parser.parse_args(argv)


def main(argv: Optional[Sequence[str]] = None) -> int:
    args = parse_args(argv)
    shader_dir = args.shader_dir.resolve()
    out_dir = args.out_dir.resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    glslc_path = find_tool(("glslc.exe", "glslc"), args.glslc)
    glslang_path = find_tool(("glslangValidator.exe", "glslangValidator"), args.glslang)
    spirv_val_path = find_tool(("spirv-val.exe", "spirv-val"), args.spirv_val)

    compiler_kind = ""
    compiler_path: Optional[Path] = None
    if args.compiler == "glslc":
        compiler_kind, compiler_path = "glslc", glslc_path
    elif args.compiler == "glslangValidator":
        compiler_kind, compiler_path = "glslangValidator", glslang_path
    else:
        if glslc_path is not None:
            compiler_kind, compiler_path = "glslc", glslc_path
        elif glslang_path is not None:
            compiler_kind, compiler_path = "glslangValidator", glslang_path

    if compiler_path is None:
        print(
            "ERROR: Neither glslc.exe nor glslangValidator.exe found "
            "(checked VULKAN_SDK, C:\\VulkanSDK\\*, and PATH).",
            file=sys.stderr,
        )
        return 2

    validate = not args.no_validate
    if validate and spirv_val_path is None:
        print(
            "ERROR: spirv-val.exe not found (pass --no-validate to skip).",
            file=sys.stderr,
        )
        return 2

    shaders = discover_shaders(shader_dir)
    t_start = time.perf_counter()
    results: List[ShaderResult] = []
    for shader in shaders:
        results.append(
            compile_one_shader(
                shader_path=shader,
                shader_root=shader_dir,
                out_dir=out_dir,
                target_env=args.target_env,
                compiler_kind=compiler_kind,
                compiler_path=compiler_path,
                spirv_val_path=spirv_val_path,
                validate=validate,
                extra_defines=args.define,
            )
        )
    elapsed_ms = (time.perf_counter() - t_start) * 1000.0

    report_path = out_dir / "shader_compile_report.json"
    passed = sum(1 for r in results if r.ok)
    compile_passed = sum(1 for r in results if r.compile_ok)
    validate_passed = sum(1 for r in results if r.validate_ok)
    failed = len(results) - passed

    report: Dict[str, object] = {
        "shader_dir": str(shader_dir),
        "out_dir": str(out_dir),
        "target_env": args.target_env,
        "compiler_kind": compiler_kind,
        "compiler_path": str(compiler_path),
        "validator_path": str(spirv_val_path) if (validate and spirv_val_path) else None,
        "validate_enabled": validate,
        "total": len(results),
        "passed": passed,
        "compile_passed": compile_passed,
        "validate_passed": validate_passed,
        "failed": failed,
        "elapsed_ms": round(elapsed_ms, 2),
        "report_path": str(report_path),
        "shaders": [asdict(r) for r in results],
    }

    report_path.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")

    if args.json:
        print(json.dumps(report, indent=2))
    else:
        print_table(report)

    if len(results) == 0:
        print("WARNING: No shaders discovered under shader_dir.", file=sys.stderr)
        return 1

    return 0 if failed == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())

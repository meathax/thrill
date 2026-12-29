#!/usr/bin/env python3
"""Puts a player package together from a finished ThrillKill.exe and a finished kit, and has audit_clean.py check it.

  stage_release.py --exe build/host/ThrillKill.exe --kit work/clean-kit --out work/release/ThrillKill

Copies only the launcher, the kit, the player's guide, recomplauncher.json and the notices: never a data folder, never into ready/."""
import argparse
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
NOTICES = {"packaging/player/README.txt": "README.txt", "packaging/player/portable.txt": "portable.txt", "README.md": "README.md",
           "THIRD_PARTY_NOTICES.md": "THIRD_PARTY_NOTICES.md", "VERSION": "VERSION", "recomplauncher.json": "recomplauncher.json"}


def fail(why):
    sys.exit(f"stage_release: {why}")


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--exe", type=Path, required=True)
    p.add_argument("--kit", type=Path, required=True)
    p.add_argument("--out", type=Path, required=True)
    a = p.parse_args()
    out = a.out.resolve()
    if out == ROOT / "ready" or ROOT / "ready" in out.parents:
        fail("ready/ is not a place for this")
    if out.exists():
        fail(f"{out} is there already: name a new folder")
    if not a.exe.is_file():
        fail(f"no launcher at {a.exe}")
    if not (a.kit / "kit_manifest.json").is_file():
        fail(f"no kit at {a.kit}")
    out.mkdir(parents=True)
    shutil.copy2(a.exe, out / "ThrillKill.exe")
    shutil.copytree(a.kit, out / "kit", ignore=shutil.ignore_patterns("_build_stage", "__pycache__"))
    for src, dst in NOTICES.items():
        shutil.copy2(ROOT / src, out / dst)
    done = subprocess.run([sys.executable, "-B", str(ROOT / "packaging" / "audit_clean.py"), "--public-dir", str(out),
                           "--require-release-files", "--format", "text"])
    print(f"stage_release: {out}: " + ("clean" if done.returncode == 0 else "REFUSED by audit_clean.py, do not hand it out"))
    return done.returncode


if __name__ == "__main__":
    sys.exit(main())

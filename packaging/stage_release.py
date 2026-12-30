#!/usr/bin/env python3
"""Puts a player package together from a finished ThrillKill.exe and a finished kit, and has audit_clean.py check it.

  stage_release.py --exe build/host/ThrillKill.exe --kit work/clean-kit --out work/release/ThrillKill

Copies only the launcher, the kit, the player's guide, recomplauncher.json and the notices: never into ready/.

  --hd DIR   the full package: also puts fmv/, widescreen_menus/ and texture-packs/ of DIR into data/assets/. These pictures and
             movies are made from the game's own art, so audit_clean.py checks the package before they go in, not with them.
  --pack     the largest files of the kit go in as NAME.lzma, listed in kit/packed.txt, where that beats a zip by far. Nothing is
             lost: ThrillKill.exe unpacks and checks them at the first start (unpack_kit in host/tk_build_worker.cpp)."""
import argparse
import hashlib
import lzma
import shutil
import subprocess
import sys
import zlib
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
NOTICES = {"packaging/player/README.txt": "README.txt", "packaging/player/portable.txt": "portable.txt", "README.md": "README.md",
           "THIRD_PARTY_NOTICES.md": "THIRD_PARTY_NOTICES.md", "VERSION": "VERSION", "recomplauncher.json": "recomplauncher.json"}


HD = {"fmv": "*.mp4", "widescreen_menus": "*.*", "texture-packs": "SLUS-00752/catalog.json"}
MOVIES = ("the game plays the movies of your disc. Upscaled movies are not\n                part of this package.",
          "the upscaled movies play in Remaster with HD Textures on (OpenGL\n                renderer). Original shows the movies of your disc.")


def fail(why):
    sys.exit(f"stage_release: {why}")


def pack(kit):
    """Files over 1 MB that LZMA makes at least 200 KB smaller than a zip does."""
    def one(f):
        raw = f.read_bytes()
        small = lzma.compress(raw, format=lzma.FORMAT_ALONE,
                              filters=[{"id": lzma.FILTER_LZMA1, "preset": 9 | lzma.PRESET_EXTREME, "dict_size": 1 << 26}])
        gain = len(zlib.compress(raw, 9)) - len(small)
        if gain < 200_000:
            return None
        if lzma.decompress(small) != raw:
            fail(f"{f} does not come back from its packed form")
        f.with_name(f.name + ".lzma").write_bytes(small)
        f.unlink()
        return gain, f"{hashlib.sha256(raw).hexdigest()} {len(raw)} {f.relative_to(kit).as_posix()}\n"

    files = sorted(f for f in kit.rglob("*") if f.is_file() and f.stat().st_size > 1 << 20)
    with ThreadPoolExecutor(4) as crew:
        done = [d for d in crew.map(one, files) if d]
    (kit / "packed.txt").write_text("".join(line for _, line in done), encoding="utf-8", newline="\n")
    print(f"stage_release: {len(done)} files of the kit packed, {sum(gain for gain, _ in done) / 1e6:.1f} MB smaller than in a zip")


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--exe", type=Path, required=True)
    p.add_argument("--kit", type=Path, required=True)
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--hd", type=Path)
    p.add_argument("--pack", action="store_true")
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
    for name, need in HD.items() if a.hd else ():
        if not any((a.hd / name).glob(need)) or any((a.hd / name).rglob("*.part.mp4")):
            fail(f"{a.hd / name} is empty or not finished")
    out.mkdir(parents=True)
    shutil.copy2(a.exe, out / "ThrillKill.exe")
    shutil.copytree(a.kit, out / "kit", ignore=shutil.ignore_patterns("_build_stage", "__pycache__"))
    for src, dst in NOTICES.items():
        shutil.copy2(ROOT / src, out / dst)
    done = subprocess.run([sys.executable, "-B", str(ROOT / "packaging" / "audit_clean.py"), "--public-dir", str(out),
                           "--require-release-files", "--format", "text"])
    print(f"stage_release: {out}: " + ("clean" if done.returncode == 0 else "REFUSED by audit_clean.py, do not hand it out"))
    if done.returncode == 0 and a.hd:
        for name in HD:
            shutil.copytree(a.hd / name, out / "data" / "assets" / name)
        guide = out / "README.txt"
        text = guide.read_bytes().decode("utf-8")
        old, new = (s.replace("\n", "\r\n") if "\r\n" in text else s for s in MOVIES)
        if old not in text:
            fail("the line about the movies in README.txt has changed: update MOVIES")
        guide.write_bytes(text.replace(old, new).encode("utf-8"))
        print("stage_release: HD movies, menu pictures and textures added after the audit; they come from the game's own art")
    if done.returncode == 0 and a.pack:
        pack(out / "kit")
    return done.returncode


if __name__ == "__main__":
    sys.exit(main())

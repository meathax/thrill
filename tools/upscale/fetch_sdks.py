"""fetch_sdks.py : the vendors' upscalers, exactly the versions the game is made for.

Clones the two official repositories into vendor/ (only the folders that are needed), checks every file that goes
to the player against its SHA-256, and puts them into assets/upscalers/ (their licences are in licenses/):
    nvngx_dlss.dll                      NVIDIA DLSS Super Resolution and DLAA
    amd_fidelityfx_loader_dx12.dll      AMD FSR, the door
    amd_fidelityfx_upscaler_dx12.dll    AMD FSR
Then: tools/upscale/build_bridge.py. Needs git; nothing is run from what was fetched."""
import hashlib, pathlib, shutil, subprocess, sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
OUT = ROOT / 'assets' / 'upscalers'
SDKS = {
    'nvidia-dlss': ('https://github.com/NVIDIA/DLSS.git', 'v310.9.16', '9981c6350dc58c0ce21f024fd65e31e851c31689',
                    ['include/', 'LICENSE.txt', 'lib/Windows_x86_64/rel/nvngx_dlss.dll', 'lib/Windows_x86_64/x64/nvsdk_ngx_s.lib']),
    'amd-fsr': ('https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK.git', 'v2.4.0', '7539ae8b6568ad29ed78a753404351daf3b5cca7',
                ['3rdpartynotice.md', 'Kits/FidelityFX/api/include/', 'Kits/FidelityFX/upscalers/include/', 'Kits/FidelityFX/docs/license.md', 'Kits/FidelityFX/signedbin/amd_fidelityfx_loader_dx12.dll', 'Kits/FidelityFX/signedbin/amd_fidelityfx_upscaler_dx12.dll']),
}
# name in assets/upscalers : (place under vendor/, SHA-256)
FILES = {
    'nvngx_dlss.dll': ('nvidia-dlss/lib/Windows_x86_64/rel/nvngx_dlss.dll', 'd00b5b0ab29c3ca101b70c3a5ecb3a01b7ef33766a3383a28a18623083e6123e'),
    'amd_fidelityfx_loader_dx12.dll': ('amd-fsr/Kits/FidelityFX/signedbin/amd_fidelityfx_loader_dx12.dll', 'e2191d3c0828be45eb8affd4e3ec0378f2293adc345b772a7170edcf3b021ecb'),
    'amd_fidelityfx_upscaler_dx12.dll': ('amd-fsr/Kits/FidelityFX/signedbin/amd_fidelityfx_upscaler_dx12.dll', 'aad4fccccb29084a655f9a4f9f613bd22c8c03fb4a0f8840148cc6543b4ccace'),
}

def sha(p): return hashlib.sha256(p.read_bytes()).hexdigest()

def clone(name):
    url, tag, commit, dirs = SDKS[name]
    at = ROOT / 'vendor' / name
    git = lambda *a, cwd=at: subprocess.run(['git', *a], cwd=cwd, check=True, capture_output=True, text=True).stdout.strip()
    if not (at / '.git').exists():
        at.parent.mkdir(exist_ok=True)
        git('clone', '--depth', '1', '--branch', tag, '--filter=blob:none', '--sparse', url, str(at), cwd=ROOT)
        git('sparse-checkout', 'set', '--no-cone', *dirs)
    if (is_ := git('rev-parse', 'HEAD')) != commit: sys.exit(f'{name}: commit {is_}, expected {commit}')

def main():
    for name in SDKS: clone(name)
    OUT.mkdir(parents=True, exist_ok=True)
    for name, (src, want) in FILES.items():
        p = ROOT / 'vendor' / src
        if (is_ := sha(p)) != want: sys.exit(f'{p}: SHA-256 {is_}, expected {want}')
        shutil.copyfile(p, OUT / name)
        print(f'{name:36} {p.stat().st_size:>11,} bytes')

if __name__ == '__main__': main()

"""build_bridge.py [--test] : assets/upscalers/tk_upscale.dll out of src/upscale_bridge/ with Visual C++.

The vendors' static libraries are Visual C++ only, so this one file is built ahead and shipped finished; the game,
also when it is built on the player's PC, only loads it. Needs Visual Studio 2022 Build Tools or newer with the
Windows SDK, and tools/upscale/fetch_sdks.py run before. --test also builds and runs work/upscale/test_bridge.exe."""
import pathlib, subprocess, sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
WHERE = pathlib.Path('C:/Program Files (x86)/Microsoft Visual Studio/Installer/vswhere.exe')

def main():
    vs = subprocess.run([WHERE, '-products', '*', '-requires', 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64', '-latest', '-property', 'installationPath'], capture_output=True, text=True, check=True).stdout.strip()
    if not vs: sys.exit('No Visual C++ found.')
    out, tmp = ROOT / 'assets/upscalers', ROOT / 'work/upscale'
    out.mkdir(parents=True, exist_ok=True); tmp.mkdir(parents=True, exist_ok=True)
    fsr, dlss = ROOT / 'vendor/amd-fsr/Kits/FidelityFX', ROOT / 'vendor/nvidia-dlss'
    inc = ' '.join(f'/external:I "{p}"' for p in (dlss / 'include', fsr / 'api/include', fsr / 'upscalers/include'))
    libs = f'"{dlss / "lib/Windows_x86_64/x64/nvsdk_ngx_s.lib"}" d3d12.lib dxgi.lib version.lib user32.lib advapi32.lib shell32.lib ole32.lib setupapi.lib cfgmgr32.lib'
    flags = f'/nologo /std:c++17 /O2 /W4 /external:W0 /EHsc /MT /DNDEBUG /D_WINDOWS /Brepro {inc} /I "{ROOT / "src/remaster"}" /Fo"{tmp}\\\\"'
    lines = ['@echo off', 'set "PATH=%PATH%;C:\\Program Files (x86)\\Microsoft Visual Studio\\Installer"', f'call "{vs}\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul || exit /b 1',
             f'cl {flags} /LD "{ROOT / "src/upscale_bridge/tk_upscale.cpp"}" /Fe"{out / "tk_upscale.dll"}" /link /Brepro /IMPLIB:"{tmp / "tk_upscale.lib"}" {libs} || exit /b 1']
    if '--test' in sys.argv:
        lines.append(f'cl {flags} "{ROOT / "tools/upscale/test_bridge.cpp"}" /Fe"{tmp / "test_bridge.exe"}" /link d3d12.lib dxgi.lib user32.lib gdi32.lib opengl32.lib || exit /b 1')
    bat = tmp / 'build.bat'; bat.write_text('\r\n'.join(lines) + '\r\n', encoding='mbcs')
    if subprocess.run(['cmd', '/c', str(bat)], cwd=tmp).returncode: sys.exit('The bridge did not build.')
    print(f'tk_upscale.dll {(out / "tk_upscale.dll").stat().st_size:,} bytes')
    if '--test' in sys.argv: sys.exit(max(p.wait() for p in [subprocess.Popen([str(tmp / 'test_bridge.exe'), str(out), k]) for k in '12']))

if __name__ == '__main__': main()

cmake_minimum_required(VERSION 3.20)
project(ThrillKillHost C CXX)

# =============================================================================
# Standalone Public Host & Local Importer (ThrillKill.exe)
#
# ZERO-GAME-DATA BOUNDARY:
#   - Completely independent CMake project.
#   - NEVER includes PsxTitle.cmake.
#   - NEVER touches build/generated/, disc/, rom/, or translated game code.
#   - Links ONLY SDL3, Windows system libraries, host importer/verifier modules,
#     the WebP decoder, shared UI settings/theme modules, and original cut-metal icon resources.
# =============================================================================

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

get_filename_component(TK_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)

# Locate staged SDL3 from tools/retcomm-win64/deps by default (overridable via SDL3_DIR).
if(NOT DEFINED SDL3_DIR AND EXISTS "${TK_REPO_ROOT}/tools/retcomm-win64/deps/lib/cmake/SDL3/SDL3Config.cmake")
    set(SDL3_DIR "${TK_REPO_ROOT}/tools/retcomm-win64/deps/lib/cmake/SDL3" CACHE PATH "Staged SDL3 CMake dir")
endif()

find_package(SDL3 CONFIG REQUIRED)

# Generate UTF-8 + PerMonitorV2 DPI-aware Windows application manifest in build dir.
set(TK_HOST_MANIFEST "${CMAKE_CURRENT_BINARY_DIR}/tk_host.manifest")
file(WRITE "${TK_HOST_MANIFEST}" [=[<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">
  <assemblyIdentity version="1.0.0.0" processorArchitecture="amd64" name="ThrillKill.Host" type="win32"/>
  <description>Thrill Kill Standalone PC Host</description>
  <trustInfo xmlns="urn:schemas-microsoft-com:asm.v3">
    <security>
      <requestedPrivileges>
        <requestedExecutionLevel level="asInvoker" uiAccess="false"/>
      </requestedPrivileges>
    </security>
  </trustInfo>
  <compatibility xmlns="urn:schemas-microsoft-com:compatibility.v1">
    <application>
      <supportedOS Id="{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}"/>
      <supportedOS Id="{1f676c76-80e1-4239-95bb-83d0f6d0da78}"/>
      <supportedOS Id="{4a2f28e3-53b9-4441-ba9c-d69d4a4a6e38}"/>
      <supportedOS Id="{35138b9a-5d96-4fbd-8e2d-a2440225f93a}"/>
    </application>
  </compatibility>
  <application xmlns="urn:schemas-microsoft-com:asm.v3">
    <windowsSettings>
      <dpiAware xmlns="http://schemas.microsoft.com/SMI/2005/WindowsSettings">true/pm</dpiAware>
      <dpiAwareness xmlns="http://schemas.microsoft.com/SMI/2016/WindowsSettings">PerMonitorV2</dpiAwareness>
      <activeCodePage xmlns="http://schemas.microsoft.com/SMI/2019/WindowsSettings">UTF-8</activeCodePage>
      <longPathAware xmlns="http://schemas.microsoft.com/SMI/2016/WindowsSettings">true</longPathAware>
    </windowsSettings>
  </application>
</assembly>
]=])

set(TK_HOST_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/tk_host_main.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/tk_host_paths.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/tk_build_worker.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/tk_import_ui.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/tk_launcher_art.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/tk_disc_verify.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/lzma/LzmaDec.c"        # public domain, see lzma/LICENSE.txt
    "${TK_REPO_ROOT}/src/ui/tk_settings.c"
    "${TK_REPO_ROOT}/src/ui/tk_theme.c"
)

if(WIN32)
    list(APPEND TK_HOST_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/tk_host.rc")
endif()

add_executable(ThrillKill WIN32 ${TK_HOST_SOURCES})

set_target_properties(ThrillKill PROPERTIES
    OUTPUT_NAME "ThrillKill"
)

target_include_directories(ThrillKill PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${TK_REPO_ROOT}/src/ui"
    "${CMAKE_CURRENT_BINARY_DIR}"
)

if(WIN32)
    target_compile_definitions(ThrillKill PRIVATE
        UNICODE
        _UNICODE
        NOMINMAX
        _WIN32_WINNT=0x0A00
    )
endif()

# Prefer static SDL3 so ThrillKill.exe carries zero non-system DLL dependencies.
if(TARGET SDL3::SDL3-static)
    target_link_libraries(ThrillKill PRIVATE SDL3::SDL3-static)
else()
    target_link_libraries(ThrillKill PRIVATE SDL3::SDL3)
endif()

# WebP decoder from the archive in psxrecomp/third_party: the title picture of a small package is WebP.
set(PSXRECOMP_ROOT "${TK_REPO_ROOT}/psxrecomp")
include("${PSXRECOMP_ROOT}/runtime/texture_image_dependency.cmake")
set_target_properties(psx_texture_image_decode PROPERTIES EXCLUDE_FROM_ALL ON)      # only the runtime needs that one
target_link_libraries(ThrillKill PRIVATE webpdecoder)

if(WIN32)
    target_link_libraries(ThrillKill PRIVATE
        shell32
        ole32
        shlwapi
        uuid
        user32
        gdi32
        advapi32
        version
    )
endif()

if(MINGW)
    # Static C/C++/pthread runtime for a 100% self-contained Windows x64 executable.
    target_link_options(ThrillKill PRIVATE -static -municode)
    target_compile_options(ThrillKill PRIVATE -Wall -Wextra -Wno-unused-parameter)
elseif(MSVC)
    target_compile_options(ThrillKill PRIVATE /W4 /utf-8)
endif()

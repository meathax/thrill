cmake_minimum_required(VERSION 3.20)
project(ThrillKillPrivate C CXX)

# The game's own loads and stores reach plain RAM without a call.
set(PSX_DIRECT_GUEST_MEMORY ON CACHE BOOL "Inline ENHANCED scratchpad reads and unobserved CPU stores")

include("${CMAKE_CURRENT_SOURCE_DIR}/psxrecomp/cmake/PsxTitle.cmake")
psxrecomp_add_title()

# PsxTitle.cmake configures PSXT_TARGET inside function scope (defaulting to
# "psx-runtime"). Expose title subsystem include roots and, when recomp-ui is
# enabled, its vendored Dear ImGui headers so all src/**/*.c/.cpp hook modules
# compile cleanly in the runtime target.
set(_tk_runtime_target "psx-runtime")
if(DEFINED PSXT_TARGET AND TARGET "${PSXT_TARGET}")
    set(_tk_runtime_target "${PSXT_TARGET}")
endif()

if(TARGET "${_tk_runtime_target}")
    # Never add CMAKE_CURRENT_SOURCE_DIR as a -I search root on case-insensitive
    # Windows filesystems: C++20 <version> would collide with the repo VERSION file.
    target_include_directories("${_tk_runtime_target}" PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/title"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/input"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/ui"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/render"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/audio"
    )
    if(IS_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/src/remaster")
        target_include_directories("${_tk_runtime_target}" PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src/remaster"
        )
    endif()
    if(WIN32)
        target_link_libraries("${_tk_runtime_target}" PRIVATE mfuuid ole32)
    endif()
    # The same input gives the same program, on every PC and at every hour: an online match compares its SHA-256.
    if(MINGW)
        target_link_options("${_tk_runtime_target}" PRIVATE -Wl,--no-insert-timestamp)
    endif()
    if(PSX_RECOMP_UI)
        set(_tk_recomp_ui_root "${RECOMP_UI_ROOT}")
        if(NOT _tk_recomp_ui_root OR NOT IS_DIRECTORY "${_tk_recomp_ui_root}")
            set(_tk_recomp_ui_root "${CMAKE_CURRENT_SOURCE_DIR}/recomp-ui")
        endif()
        if(IS_DIRECTORY "${_tk_recomp_ui_root}/src/third_party/imgui")
            target_include_directories("${_tk_runtime_target}" PRIVATE
                "${_tk_recomp_ui_root}/src/third_party/imgui"
                "${_tk_recomp_ui_root}/src/third_party/imgui/backends"
            )
        endif()
    endif()
endif()

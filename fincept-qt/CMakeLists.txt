cmake_minimum_required(VERSION 3.27)

# ── RC compiler override (clang-cl + Windows only) ───────────────────────────
# When building with clang-cl, CMake's Windows-Clang module auto-enables the
# two-step `cmake -E cmake_llvm_rc` wrapper: preprocess the .rc with clang-cl
# then pipe to rc.exe. That wrapper inherits incompatible C flags (-MD, -FS,
# /showIncludes) and fails silently with exit 1 on Windows SDK rc.exe. Our
# app.rc is a trivial ICON declaration with no macros or #includes, so we
# bypass the wrapper and use rc.exe directly. Tracked as CMake issue #20198.
# Must run before project() so CMAKE_RC_COMPILER is set before RC language init.
if(WIN32 AND CMAKE_HOST_WIN32)
    # Heuristic: if CC/CXX env vars point to clang-cl, or the generator is likely
    # to pick up clang-cl from PATH, force MSVC rc.exe. Harmless on pure MSVC too.
    #
    # Discovery order:
    #   1. WindowsSdkVerBinPath env var (set by VS Developer PowerShell)
    #   2. WindowsSdkDir + WindowsSDKVersion env vars
    #   3. Glob over installed SDK versions — survives SDK upgrades without code edits
    set(_fincept_sdk_hints
        "$ENV{WindowsSdkVerBinPath}x64"
        "$ENV{WindowsSdkDir}bin/$ENV{WindowsSDKVersion}x64")
    file(GLOB _fincept_sdk_dirs
        "C:/Program Files (x86)/Windows Kits/10/bin/10.*/x64"
        "C:/Program Files/Windows Kits/10/bin/10.*/x64")
    list(SORT _fincept_sdk_dirs ORDER DESCENDING)  # newest first
    list(APPEND _fincept_sdk_hints ${_fincept_sdk_dirs})
    find_program(_fincept_rc_exe NAMES rc rc.exe HINTS ${_fincept_sdk_hints})
    if(_fincept_rc_exe)
        set(CMAKE_RC_COMPILER "${_fincept_rc_exe}" CACHE FILEPATH "Windows resource compiler" FORCE)
        set(CMAKE_RC_COMPILER_INIT "${_fincept_rc_exe}")
    endif()
    unset(_fincept_sdk_hints)
    unset(_fincept_sdk_dirs)
endif()

project(FinceptTerminal VERSION 4.5.4 LANGUAGES C CXX)

# Strip C/C++ flags out of RC invocations — rc.exe only understands /D, /I, /fo.
if(WIN32)
    set(CMAKE_RC_FLAGS "/nologo" CACHE STRING "" FORCE)
    set(CMAKE_RC_FLAGS_RELEASE "" CACHE STRING "" FORCE)
    set(CMAKE_RC_FLAGS_DEBUG "" CACHE STRING "" FORCE)
    set(CMAKE_RC_FLAGS_RELWITHDEBINFO "" CACHE STRING "" FORCE)
    set(CMAKE_RC_FLAGS_MINSIZEREL "" CACHE STRING "" FORCE)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

# ── Pinned toolchain enforcement ─────────────────────────────────────────────
# Fincept Terminal ships on 3 platforms and cannot tolerate compiler-version
# drift. These checks fail the build early with an actionable message rather
# than letting the user hit a cryptic template error 10 minutes into compile.
if(MSVC AND MSVC_VERSION LESS 1940)
    message(FATAL_ERROR
        "MSVC 19.40 (Visual Studio 2022 17.10) or newer required.\n"
        "Detected MSVC_VERSION: ${MSVC_VERSION}\n"
        "Install VS 2022 17.10+ from https://visualstudio.microsoft.com/downloads/\n"
        "Rationale: pinning to 17.10+ keeps the UCRT import lib in sync with "
        "Windows 11 26H2 / Server 2025 shipped UCRT (10.0.26100+). Older toolchains "
        "have been observed to produce STATUS_STACK_BUFFER_OVERRUN at startup on "
        "26H2 (see issue #215).")
endif()
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 12.3)
    message(FATAL_ERROR
        "GCC 12.3 or newer required. Detected: ${CMAKE_CXX_COMPILER_VERSION}\n"
        "Ubuntu 22.04+ / Debian 12+ ship a compatible GCC.")
endif()
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 15.0)
    message(FATAL_ERROR
        "Clang 15.0 or newer required (Apple Clang 15.0 = Xcode 15.2).\n"
        "Detected: ${CMAKE_CXX_COMPILER_VERSION}")
endif()

# ── Compiler cache (ccache / sccache) ────────────────────────────────────────
# Detected at configure time. If present, routes every C/C++ compilation
# through the cache. Cuts clean rebuilds by 5-20x when source hasn't changed.
#
# PCH SUPPORT — without this, ccache rejects 99% of calls with
# "Could not use precompiled header" because MSVC-style PCH files include
# a serialised path that defeats the cache key. The sloppiness flags +
# CCACHE_PCH_EXTSUM tell ccache to hash the PCH's contents instead of its
# path. This must be set both at configure time (when CMake records the
# launcher script) and at build time (when the launcher actually runs),
# so we wrap ccache in a CMake-generated script that exports the env vars
# unconditionally.
find_program(FINCEPT_CCACHE_PROGRAM NAMES ccache sccache)
if(FINCEPT_CCACHE_PROGRAM)
    # Expose the same env vars to interactive `ccache -s` runs by writing a
    # ccache.conf in the cache dir. This is idempotent — ccache reads it on
    # every invocation, so changes here propagate without a clean rebuild.
    if(WIN32)
        set(_fincept_ccache_dir "$ENV{LOCALAPPDATA}/ccache")
    elseif(APPLE)
        set(_fincept_ccache_dir "$ENV{HOME}/Library/Caches/ccache")
    else()
        set(_fincept_ccache_dir "$ENV{HOME}/.ccache")
    endif()
    if(_fincept_ccache_dir AND IS_DIRECTORY "${_fincept_ccache_dir}")
        # ccache.conf format: KEY = VALUE per line. We write only the keys we
        # need; ccache merges with defaults for everything else.
        file(WRITE "${_fincept_ccache_dir}/ccache.conf"
            "sloppiness = pch_defines,time_macros,include_file_mtime,include_file_ctime,locale\n"
            "pch_external_checksum = true\n"
            "depend_mode = true\n"
            "compiler_check = content\n"
            "max_size = 5G\n")
        message(STATUS "Wrote ccache config to ${_fincept_ccache_dir}/ccache.conf")
    endif()

    # Wrap ccache in a launcher script that exports the env vars unconditionally
    # — belt-and-braces in case ccache.conf isn't picked up (e.g. when the user
    # has CCACHE_DIR set to a non-default location).
    if(WIN32)
        set(_fincept_ccache_launcher "${CMAKE_BINARY_DIR}/ccache_launcher.cmd")
        file(WRITE "${_fincept_ccache_launcher}"
            "@echo off\r\n"
            "set CCACHE_SLOPPINESS=pch_defines,time_macros,include_file_mtime,include_file_ctime,locale\r\n"
            "set CCACHE_PCH_EXTSUM=true\r\n"
            "set CCACHE_DEPEND=1\r\n"
            "set CCACHE_COMPILERCHECK=content\r\n"
            "\"${FINCEPT_CCACHE_PROGRAM}\" %*\r\n")
    else()
        set(_fincept_ccache_launcher "${CMAKE_BINARY_DIR}/ccache_launcher.sh")
        file(WRITE "${_fincept_ccache_launcher}"
            "#!/bin/sh\n"
            "export CCACHE_SLOPPINESS=pch_defines,time_macros,include_file_mtime,include_file_ctime,locale\n"
            "export CCACHE_PCH_EXTSUM=true\n"
            "export CCACHE_DEPEND=1\n"
            "export CCACHE_COMPILERCHECK=content\n"
            "exec \"${FINCEPT_CCACHE_PROGRAM}\" \"$@\"\n")
        execute_process(COMMAND chmod +x "${_fincept_ccache_launcher}")
    endif()

    set(CMAKE_CXX_COMPILER_LAUNCHER "${_fincept_ccache_launcher}")
    set(CMAKE_C_COMPILER_LAUNCHER   "${_fincept_ccache_launcher}")
    message(STATUS "Compiler cache enabled: ${FINCEPT_CCACHE_PROGRAM} (PCH-aware launcher)")
endif()

# ── macOS rpath configuration ────────────────────────────────────────────────
# Set install rpaths so the binary looks inside its own bundle for frameworks.
# Without this, CMake embeds build-tree rpaths (e.g. _deps/qgeoview-build/lib)
# and CPack IFW fails trying to delete them after macdeployqt already rewrote them.
if(APPLE)
    # If not explicitly provided by the caller/preset, pin the minimum
    # supported macOS version so builds on newer runners do not accidentally
    # produce bundles that require that newer host OS at runtime.
    if(NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET OR CMAKE_OSX_DEPLOYMENT_TARGET STREQUAL "")
        set(CMAKE_OSX_DEPLOYMENT_TARGET "13.0" CACHE STRING
            "Minimum macOS version supported by Fincept Terminal" FORCE)
    endif()
    set(CMAKE_MACOSX_RPATH ON)
    set(CMAKE_INSTALL_RPATH "@executable_path/../Frameworks;@executable_path/../lib")
    set(CMAKE_BUILD_WITH_INSTALL_RPATH OFF)
    set(CMAKE_INSTALL_RPATH_USE_LINK_PATH FALSE)
    message(STATUS "macOS deployment target: ${CMAKE_OSX_DEPLOYMENT_TARGET}")
endif()

# Export compile_commands.json for clang-tidy
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# ── Build performance ─────────────────────────────────────────────────────────
# Developer iteration build. Set ON by the `win-dev` preset. Flips unity build
# OFF (so a single-file edit recompiles only that file, not its 20-file bundle)
# and enables /DEBUG:FASTLINK below for much faster incremental links. Release
# builds (Release/linux/macos presets) leave this OFF for the smaller, faster
# binary that unity + full PDB linking produce.
option(FINCEPT_DEV_BUILD "Developer iteration build: unity OFF + FASTLINK for fast single-file rebuilds" OFF)

# Unity build for infrastructure layers (safe — no local symbol conflicts).
# Screens are excluded below via SKIP_UNITY_BUILD_INCLUSION (too many local statics/functions).
# Disabled in dev builds so a one-line edit only recompiles that translation unit.
if(FINCEPT_DEV_BUILD)
    set(CMAKE_UNITY_BUILD OFF)
else()
    set(CMAKE_UNITY_BUILD ON)
endif()
set(CMAKE_UNITY_BUILD_BATCH_SIZE 20)

# FetchContent: default to skipping the update step after first download to cut
# configure time by 5-15s on incremental configures. Not FORCEd so developers
# can toggle it off (-DFETCHCONTENT_UPDATES_DISCONNECTED=OFF) when a GIT_TAG is
# bumped to a commit not yet present in the local clone — otherwise the build
# wedges with "Requested git ref ... is not present locally". CMake docs:
# https://cmake.org/cmake/help/latest/module/FetchContent.html#variable:FETCHCONTENT_UPDATES_DISCONNECTED
set(FETCHCONTENT_UPDATES_DISCONNECTED ON CACHE BOOL "Skip FetchContent update step after initial download")

# ── LTO (whole-program optimisation) ─────────────────────────────────────────
# /GL + /LTCG produce the smallest, fastest binary but make every incremental
# link a full whole-program rebuild over 400+ object files — easily 30-90s per
# link on a developer machine. Default OFF so daily iteration is fast; CI and
# explicit release builds opt in.
option(FINCEPT_ENABLE_LTO
    "Enable MSVC /GL + /LTCG and equivalent on GCC/Clang (slow link, smaller/faster binary)"
    OFF)
if(DEFINED ENV{CI})
    set(FINCEPT_ENABLE_LTO ON CACHE BOOL "" FORCE)
endif()

# ── Build concurrency cap (RAM-aware) ────────────────────────────────────────
# THE most important knob on a memory-constrained machine, and the fix for
# "the build hangs my whole computer". Ninja defaults to one compile job per
# logical core. Each MSVC Qt/C++20 translation unit peaks at ~1.2-1.6 GB
# (non-unity dev) up to ~3-4 GB (unity Release, batch 20) of RAM. Running one
# per core (e.g. 12 on a 6c/12t laptop) therefore demands 15-48 GB; on a box
# with ~16 GB the kernel spills to the pagefile and the ENTIRE MACHINE stalls,
# not just the build. The linker is hungrier still and must never run two at
# once.
#
# Ninja "job pools" cap concurrency independently of the -j the caller passes,
# so the limit holds from a bare `cmake --build`, an IDE, or CI alike. We size
# the compile pool from physical RAM: reserve headroom for the OS + (on AMD
# APUs) the iGPU's shared carve-out + the linker, then divide the remainder by
# a per-job RAM budget that depends on whether unity is on. Auto-sizing means a
# 64 GB workstation still gets full core utilisation while a 16 GB laptop stops
# thrashing. Override explicitly with -DFINCEPT_MAX_COMPILE_JOBS=N (>=1).
if(CMAKE_GENERATOR MATCHES "Ninja")
    cmake_host_system_information(RESULT _fincept_ram_mb    QUERY TOTAL_PHYSICAL_MEMORY)
    cmake_host_system_information(RESULT _fincept_ncores    QUERY NUMBER_OF_LOGICAL_CORES)

    # Per-compile RAM budget (MB). Unity TUs bundle up to BATCH_SIZE files into a
    # single cl.exe and need far more headroom than a lone non-unity dev TU.
    if(FINCEPT_DEV_BUILD)
        set(_fincept_mb_per_job 2048)   # non-unity, /Z7, PCH
    else()
        set(_fincept_mb_per_job 3072)   # unity batch 20 + optimiser
    endif()

    # RAM kept free for the OS, background apps, the iGPU shared pool, and the
    # link step (which runs concurrently with the tail of the compile phase).
    set(_fincept_ram_reserve_mb 5120)

    if(_fincept_ram_mb GREATER _fincept_ram_reserve_mb)
        math(EXPR _fincept_ram_jobs
             "(${_fincept_ram_mb} - ${_fincept_ram_reserve_mb}) / ${_fincept_mb_per_job}")
    else()
        set(_fincept_ram_jobs 1)
    endif()

    # Clamp to [2, logical cores]: never serialise to 1 on a healthy box, never
    # oversubscribe past the core count even when RAM is plentiful.
    if(_fincept_ram_jobs LESS 2)
        set(_fincept_ram_jobs 2)
    endif()
    if(_fincept_ram_jobs GREATER _fincept_ncores)
        set(_fincept_ram_jobs ${_fincept_ncores})
    endif()

    set(FINCEPT_MAX_COMPILE_JOBS "${_fincept_ram_jobs}" CACHE STRING
        "Max concurrent compile jobs (Ninja job pool). Auto-sized from RAM; override to taste.")

    set_property(GLOBAL PROPERTY JOB_POOLS
        fincept_compile_pool=${FINCEPT_MAX_COMPILE_JOBS}
        fincept_link_pool=1)
    set(CMAKE_JOB_POOL_COMPILE fincept_compile_pool)
    set(CMAKE_JOB_POOL_LINK    fincept_link_pool)

    message(STATUS
        "Build concurrency cap: ${FINCEPT_MAX_COMPILE_JOBS} compile job(s) + 1 link "
        "(host ${_fincept_ram_mb} MB RAM / ${_fincept_ncores} cores, "
        "${_fincept_mb_per_job} MB per-job budget). Override: -DFINCEPT_MAX_COMPILE_JOBS=N")
endif()

# MSVC compiler flags for maximum build throughput:
#   /Z7        — embed debug info in .obj instead of shared PDB → no PDB write
#                contention (major speedup with parallel compilation)
#   /Oi        — enable intrinsics (faster codegen, no extra passes)
#   /bigobj    — allow >65535 sections (needed by large unity TUs and MOC output)
#
# /MP is intentionally NOT set: Ninja already parallelises at the cl.exe level
# (one cl.exe per TU, capped at host CPU count). Adding /MP makes each cl.exe
# fork N more workers, oversubscribing the box and *slowing* builds. /MP is
# only useful under MSBuild, which parallelises by project not by TU.
if(MSVC)
    # /permissive- : enforces ISO C++ conformance — catches MS-specific non-portable
    #                code that would break on GCC/Clang (two-phase lookup, etc.)
    # /W4          : level-4 warnings (highest practical without /Wall noise)
    # /WX only in CI so local iteration isn't blocked by new warnings
    add_compile_options(/Z7 /Oi /bigobj /permissive- /W4)
    # Suppress /W4 warnings that have NO -Wall/-Wextra equivalent on GCC/Clang, so
    # all three compilers enforce a consistent policy under -Werror/-WX:
    #   C4456-C4459 = variable shadowing (GCC/Clang's -Wshadow, deliberately NOT in
    #                 -Wall -Wextra — pervasive/benign in Qt code, e.g. a local
    #                 'data' hiding QWidget::data, or 'self'/'w' shadowing a local).
    #   C4804       = bool used in a comparison (e.g. the Qt6 idiom
    #                 `QHash::remove(k) > 0`, where remove() now returns bool).
    # These are style, not bugs — the same code compiles clean under GCC/Clang.
    add_compile_options(/wd4456 /wd4457 /wd4458 /wd4459 /wd4804)
    if(DEFINED ENV{CI})
        add_compile_options(/WX)
    endif()
    # Replace /Zi and /ZI (shared PDB) with /Z7 in all configs
    foreach(flag_var
            CMAKE_CXX_FLAGS_DEBUG CMAKE_CXX_FLAGS_RELWITHDEBINFO
            CMAKE_CXX_FLAGS_RELEASE CMAKE_CXX_FLAGS_MINSIZEREL)
        string(REPLACE "/Zi" "/Z7" ${flag_var} "${${flag_var}}")
        string(REPLACE "/ZI" "/Z7" ${flag_var} "${${flag_var}}")
    endforeach()

    # Whole-program optimisation. /GL marks each .obj as IL; /LTCG merges at
    # link time. Both required together — using one without the other warns
    # and silently disables. Gated behind FINCEPT_ENABLE_LTO so incremental
    # dev links stay fast (incremental linking is incompatible with /LTCG).
    if(FINCEPT_ENABLE_LTO)
        add_compile_options($<$<CONFIG:Release>:/GL>)
        add_link_options($<$<CONFIG:Release>:/LTCG:incremental>)
    else()
        # /INCREMENTAL with debug info needs /DEBUG to emit a usable PDB even
        # though we use /Z7 (objects carry debug). Keep linker incremental for
        # fast Release-mode iteration. CMake's default Release link flags set
        # /INCREMENTAL:NO; override here.
        add_link_options($<$<CONFIG:Release>:/INCREMENTAL>)
        add_link_options($<$<CONFIG:RelWithDebInfo>:/INCREMENTAL>)
        # Dev iteration: /DEBUG:FASTLINK keeps debug info in the .obj files and
        # builds a thin PDB that references them rather than copying it all in.
        # This is the single biggest lever on incremental link wall-clock for a
        # 400+ object target. The objects must stay on disk (fine for a dev tree).
        # Release builds keep the default full PDB (portable, no obj dependency).
        if(FINCEPT_DEV_BUILD)
            add_link_options($<$<CONFIG:RelWithDebInfo>:/DEBUG:FASTLINK>)
        endif()
        # Replace any /INCREMENTAL:NO that CMake's defaults inserted.
        foreach(flag_var
                CMAKE_EXE_LINKER_FLAGS_RELEASE
                CMAKE_EXE_LINKER_FLAGS_RELWITHDEBINFO
                CMAKE_SHARED_LINKER_FLAGS_RELEASE
                CMAKE_SHARED_LINKER_FLAGS_RELWITHDEBINFO
                CMAKE_MODULE_LINKER_FLAGS_RELEASE
                CMAKE_MODULE_LINKER_FLAGS_RELWITHDEBINFO)
            string(REPLACE "/INCREMENTAL:NO" "/INCREMENTAL" ${flag_var} "${${flag_var}}")
        endforeach()
    endif()
endif()

# ── GCC / Clang warning flags ────────────────────────────────────────────────
# Mirror MSVC /W4 + /permissive- behavior on Unix compilers.
# -Werror only in CI so local iteration isn't blocked.
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options(-Wall -Wextra -Wpedantic)
    # `{.title = x, .ink = y}`: leaving the other fields to their defaults is the point of a
    # designated initializer. Clang 19+ (AppleClang 17) warns about every omitted field under
    # -Wextra; GCC and MSVC do not. Positional initializers are still checked
    # (-Wmissing-field-initializers stays on).
    include(CheckCXXCompilerFlag)
    check_cxx_compiler_flag(-Wno-missing-designated-field-initializers FINCEPT_HAS_WNO_MISSING_DESIGNATED_FIELD_INIT)
    if(FINCEPT_HAS_WNO_MISSING_DESIGNATED_FIELD_INIT AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        add_compile_options(-Wno-missing-designated-field-initializers)
    endif()
    if(DEFINED ENV{CI})
        add_compile_options(-Werror)
    endif()
endif()

# Suppress Windows min/max macros that break std::min/std::max in unity batches
add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN)

# ── Test suite (opt-in) ──────────────────────────────────────────────────────
# OFF by default so a normal build is unchanged. Turn on with
# -DFINCEPT_BUILD_TESTS=ON to compile the Qt Test executables under
# fincept-qt/tests/. Run via `ctest` in the build directory.
#
# STATUS: fincept-qt/tests/ now exists — Qt Test suites for tst_broker_modify_fields,
# tst_result and tst_order_validator. Each target compiles ONLY the sources it
# needs (see tests/README.md); the app is deliberately NOT split into an OBJECT
# library, because a main-source-list restructure re-batches the unity build and
# can break CI in ways that never reproduce on the unity-OFF win-dev preset.
# These complement — they do not replace — the headless `--selftest-*` flags on
# the main binary (DockLayout, ToolSelfTest, PaperTrading, PortfolioReplication,
# PortfolioMonitor, UniverseScan, FnoAlgo, Arena, Feeds), which CI runs in
# .github/workflows/build-cpp.yml. Original tracking item: AUDIT_2026-07-25.md §E.
option(FINCEPT_BUILD_TESTS "Build the Fincept Terminal test suite" OFF)

# ── Optional Apache Arrow / Parquet export ───────────────────────────────────
# OFF by default so builds work without Arrow/Parquet installed. Turn on with
# -DFINCEPT_ENABLE_PARQUET=ON to enable native Parquet export in HistoricalDataStore.
option(FINCEPT_ENABLE_PARQUET "Enable Apache Arrow/Parquet export in HistoricalDataStore" OFF)
set(FINCEPT_HAS_ARROW_PARQUET FALSE)
if(FINCEPT_ENABLE_PARQUET)
    find_package(Arrow REQUIRED)
    find_package(Parquet REQUIRED)
    set(FINCEPT_HAS_ARROW_PARQUET TRUE)
endif()

# ── Alpha Arena live-mode geofencing ─────────────────────────────────────────
# Live mode is gated by best-effort locale detection in AlphaArenaScreen.
# A handful of jurisdictions (US, NK, IR, …) are blocked. This flag exists
# *only* for development on machines that report a blocked locale; release
# builds must leave it OFF.
option(FINCEPT_UNSAFE_DISABLE_GEOFENCE
       "Alpha Arena: disable live-mode geofence (DEV ONLY)" OFF)
if(FINCEPT_UNSAFE_DISABLE_GEOFENCE)
    add_compile_definitions(FINCEPT_UNSAFE_DISABLE_GEOFENCE=1)
    message(WARNING "Alpha Arena: geofence DISABLED — do not ship this build.")
endif()

# ── Qt packages ──────────────────────────────────────────────────────────────
# Qt is pinned across all platforms. The shipped release artifact must use
# exactly the documented version to guarantee binary/ABI stability of the
# installer. Local development can tolerate patch drift.
#
# Pin modes (set via -DFINCEPT_QT_PIN_MODE=...):
#   EXACT  — require 6.8.3 exactly. Use for CI / release builds.
#   MINOR  — require 6.8.x (any patch). Default for developer builds — lets
#            "qt maintenance tool" patch updates work without breaking config.
#   ANY    — accept any Qt6 found on the system. Local experimentation only.
#
# Legacy FINCEPT_ALLOW_QT_DRIFT=ON is honoured and maps to ANY for back-compat.
set(FINCEPT_QT_VERSION 6.8.3)
set(FINCEPT_QT_VERSION_MINOR 6.8)
set(FINCEPT_QT_PIN_MODE "MINOR" CACHE STRING "Qt version pin mode: EXACT|MINOR|ANY")
set_property(CACHE FINCEPT_QT_PIN_MODE PROPERTY STRINGS EXACT MINOR ANY)
if(FINCEPT_ALLOW_QT_DRIFT)
    set(FINCEPT_QT_PIN_MODE "ANY")
endif()
# Force EXACT for tagged release builds.
if(FINCEPT_RELEASE_BUILD)
    set(FINCEPT_QT_PIN_MODE "EXACT")
    message(STATUS "FINCEPT_RELEASE_BUILD=ON → forcing Qt pin mode to EXACT (${FINCEPT_QT_VERSION})")
endif()

# Qt 6.8 FindWrapOpenGL.cmake hard-codes "-framework AGL" as a fallback when
# find_library(AGL) fails. Apple removed AGL in macOS 14+ (Sonoma), causing
# linker errors on modern SDKs. Pre-create WrapOpenGL::WrapOpenGL without AGL
# so Qt's FindWrapOpenGL takes its early-return path (target already exists).
if(APPLE AND NOT TARGET WrapOpenGL::WrapOpenGL)
    find_package(OpenGL QUIET)
    if(OpenGL_FOUND)
        add_library(WrapOpenGL::WrapOpenGL INTERFACE IMPORTED)
        get_target_property(_fincept_ogl_loc OpenGL::GL IMPORTED_LOCATION)
        if(_fincept_ogl_loc AND NOT _fincept_ogl_loc MATCHES "/([^/]+)\\.framework$")
            get_filename_component(_fincept_ogl_path "${_fincept_ogl_loc}" DIRECTORY)
        endif()
        if(NOT _fincept_ogl_path)
            set(_fincept_ogl_path "-framework OpenGL")
        endif()
        target_link_libraries(WrapOpenGL::WrapOpenGL INTERFACE "${_fincept_ogl_path}")
        set(WrapOpenGL_FOUND ON)
    endif()
endif()

# ── Qt path discovery ───────────────────────────────────────────────────────
# If CMAKE_PREFIX_PATH is not already set (by a preset, user preset, or -D
# flag), try to find Qt automatically:
#   1. QT_DIR env var (recommended — set once in your shell profile)
#   2. Common default install locations per platform
# If nothing is found, we let find_package fail with a clear error below.
if(NOT CMAKE_PREFIX_PATH)
    if(DEFINED ENV{QT_DIR} AND IS_DIRECTORY "$ENV{QT_DIR}")
        set(CMAKE_PREFIX_PATH "$ENV{QT_DIR}")
        message(STATUS "Qt path from QT_DIR env var: ${CMAKE_PREFIX_PATH}")
    else()
        # Probe common Qt Online Installer default locations.
        if(WIN32)
            file(GLOB _fincept_qt_candidates
                "C:/Qt/6.8.*/msvc*_64"
                "C:/Qt/6.8.*/mingw*_64"
                "$ENV{USERPROFILE}/Qt/6.8.*/msvc*_64")
        elseif(APPLE)
            file(GLOB _fincept_qt_candidates
                "$ENV{HOME}/Qt/6.8.*/macos"
                "/opt/Qt/6.8.*/macos"
                "/usr/local/Qt/6.8.*/macos")
        else()
            file(GLOB _fincept_qt_candidates
                "$ENV{HOME}/Qt/6.8.*/gcc_64"
                "/opt/Qt/6.8.*/gcc_64"
                "/usr/local/Qt/6.8.*/gcc_64")
        endif()
        list(SORT _fincept_qt_candidates ORDER DESCENDING)
        list(LENGTH _fincept_qt_candidates _fincept_qt_count)
        if(_fincept_qt_count GREATER 0)
            list(GET _fincept_qt_candidates 0 _fincept_qt_best)
            set(CMAKE_PREFIX_PATH "${_fincept_qt_best}")
            message(STATUS "Qt auto-detected at: ${CMAKE_PREFIX_PATH}")
        endif()
        unset(_fincept_qt_candidates)
        unset(_fincept_qt_count)
    endif()
endif()

# Build the version arg list once based on pin mode, then reuse it.
if(FINCEPT_QT_PIN_MODE STREQUAL "EXACT")
    set(_FINCEPT_QT_VER_ARGS ${FINCEPT_QT_VERSION} EXACT)
elseif(FINCEPT_QT_PIN_MODE STREQUAL "MINOR")
    set(_FINCEPT_QT_VER_ARGS ${FINCEPT_QT_VERSION_MINOR})  # any 6.8.x
else()
    set(_FINCEPT_QT_VER_ARGS "")  # ANY: no version constraint
endif()

find_package(Qt6 ${_FINCEPT_QT_VER_ARGS} QUIET COMPONENTS Widgets)
if(NOT Qt6_FOUND)
    message(FATAL_ERROR
        "Qt6 not found. Fincept Terminal requires Qt 6.8.x.\n\n"
        "Fix (pick one):\n"
        "  1. Set the QT_DIR environment variable:\n"
        "       Windows:  set QT_DIR=C:\\Qt\\6.8.3\\msvc2022_64\n"
        "       Linux:    export QT_DIR=~/Qt/6.8.3/gcc_64\n"
        "       macOS:    export QT_DIR=~/Qt/6.8.3/macos\n\n"
        "  2. Copy CMakeUserPresets.json.example to CMakeUserPresets.json\n"
        "     and set CMAKE_PREFIX_PATH to your Qt install path.\n\n"
        "  3. Pass it on the command line:\n"
        "       cmake -DCMAKE_PREFIX_PATH=/path/to/Qt/6.8.3/kit ...\n\n"
        "Install Qt 6.8.3 from: https://www.qt.io/download-qt-installer")
endif()

find_package(Qt6 ${_FINCEPT_QT_VER_ARGS} REQUIRED COMPONENTS
    Widgets Charts PrintSupport Network Sql Concurrent Multimedia LinguistTools)

# Optional: WebSockets (not always installed)
find_package(Qt6 ${_FINCEPT_QT_VER_ARGS} QUIET COMPONENTS WebSockets)
if(Qt6WebSockets_FOUND)
    set(HAS_WEBSOCKETS TRUE)
endif()

# Optional: MultimediaWidgets (for inline video/stream playback)
# Qt6::Multimedia is already required above (needed for QMediaPlayer in AiChatBubble / VideoPlayerWidget).
find_package(Qt6 ${_FINCEPT_QT_VER_ARGS} QUIET COMPONENTS MultimediaWidgets)
if(Qt6MultimediaWidgets_FOUND)
    set(HAS_MULTIMEDIA TRUE)
endif()

# Optional: TextToSpeech (cross-platform TTS — SAPI/AVSpeech/speech-dispatcher)
find_package(Qt6 ${_FINCEPT_QT_VER_ARGS} QUIET COMPONENTS TextToSpeech)
if(Qt6TextToSpeech_FOUND)
    set(HAS_TTS TRUE)
endif()

# Optional: WebEngineWidgets + WebChannel (KLineChart / JS-based charting)
find_package(Qt6 ${_FINCEPT_QT_VER_ARGS} QUIET COMPONENTS WebEngineWidgets WebChannel)
if(Qt6WebEngineWidgets_FOUND AND Qt6WebChannel_FOUND)
    set(HAS_WEBENGINE TRUE)
endif()

# Optional: WaylandClient — required to deploy Qt Wayland QPA plugin on Linux.
# Without this plugin, apps fall back to XWayland (often visually broken on
# fractional-scale Fedora/Ubuntu sessions) or fail outright on pure-Wayland
# compositors. Detection only; install rule is below in the Linux block.
if(UNIX AND NOT APPLE)
    find_package(Qt6 ${_FINCEPT_QT_VER_ARGS} QUIET COMPONENTS WaylandClient)
    if(Qt6WaylandClient_FOUND)
        set(HAS_WAYLAND TRUE)
    endif()
endif()

# macOS 14+ / Xcode 15+ removes the AGL framework. Qt6's WrapOpenGL target (pulled in
# by Qt6::Gui) hardcodes a fallback to `-framework AGL` if it isn't found on the system.
# We strip it from the INTERFACE_LINK_LIBRARIES to prevent `ld: framework 'AGL' not found`.
if(APPLE AND TARGET WrapOpenGL::WrapOpenGL)
    get_target_property(_gl_libs WrapOpenGL::WrapOpenGL INTERFACE_LINK_LIBRARIES)
    if(_gl_libs)
        set(_new_gl_libs "")
        foreach(_lib IN LISTS _gl_libs)
            if(NOT _lib MATCHES "AGL")
                list(APPEND _new_gl_libs "${_lib}")
            endif()
        endforeach()
        set_target_properties(WrapOpenGL::WrapOpenGL PROPERTIES INTERFACE_LINK_LIBRARIES "${_new_gl_libs}")
    endif()
endif()

# ── FetchContent dependencies ─────────────────────────────────────────────────
# Guard: prevent all FetchContent subdirectories from registering install()
# rules that would pollute CPack and cause "file not found" errors on packaging.
# Use CACHE FORCE so the flag is visible inside FetchContent sub-scopes
# (plain set() only propagates into add_subdirectory, not FetchContent processes).
include(FetchContent)
set(CMAKE_SKIP_INSTALL_RULES TRUE CACHE BOOL "" FORCE)

# ── Qt6::GuiPrivate availability check ───────────────────────────────────────
# QXlsx requires Qt6::GuiPrivate (uses private/qzipreader_p.h internally).
# The Qt6::GuiPrivate target is created as a side-effect of loading Qt6::Gui
# (which is pulled in by Qt6::Widgets above). There is NO separate cmake
# package called "Qt6GuiPrivate" — so find_package(Qt6 COMPONENTS GuiPrivate)
# always fails. The correct check is: if(TARGET Qt6::GuiPrivate).
#
# The official Qt installer (jurplel/install-qt-action, aqtinstall) always
# includes private headers. System Qt packages require an extra package:
#   Ubuntu/Debian : sudo apt-get install qt6-base-private-dev
#   Fedora        : sudo dnf install qt6-qtbase-private-devel
#   Arch Linux    : qt6-base (private headers included by default)
#   macOS Homebrew: included by default
# When private headers are absent, QXlsx is disabled and Excel export shows
# a "not available" message rather than crashing or failing to build.
if(TARGET Qt6::GuiPrivate)
    set(FINCEPT_HAS_PRIVATE_HEADERS TRUE)
else()
    set(FINCEPT_HAS_PRIVATE_HEADERS FALSE)
    message(WARNING
        "\n"
        "  Qt6::GuiPrivate not found — Excel export (QXlsx) will be disabled.\n"
        "  To enable it, install Qt6 private headers:\n"
        "    Ubuntu/Debian : sudo apt-get install qt6-base-private-dev\n"
        "    Fedora        : sudo dnf install qt6-qtbase-private-devel\n"
        "    Arch Linux    : qt6-base (already includes private headers)\n"
        "    macOS Homebrew: already included\n"
        "    CI/official   : jurplel/install-qt-action always includes them\n"
    )
endif()

# ── Qt 6.13+ compatibility: vendored QZipReader/QZipWriter ───────────────────
# Qt removed the private QZipReader/QZipWriter classes from QtCore in 6.13.
# QXlsx (Excel I/O) — including upstream master — still #include
# <private/qzipreader_p.h>, so building it against Qt >=6.13 fails to compile.
# Per the Qt maintainer's guidance (github issue #347, option 1: "copy the code
# into the project") we vendor Qt's own qzip implementation under third_party/qzip
# (same LGPL-3.0/GPL/commercial terms we already ship Qt under) and point QXlsx at
# it. On Qt <6.13 this is inert — Qt still provides the class, so nothing changes.
# Set -DFINCEPT_FORCE_VENDOR_QZIP=ON to exercise the vendored path on Qt <6.13.
option(FINCEPT_FORCE_VENDOR_QZIP "Force the vendored QZip backend (test the Qt 6.13 path on older Qt)" OFF)
set(FINCEPT_VENDOR_QZIP FALSE)
if(FINCEPT_HAS_PRIVATE_HEADERS AND (Qt6_VERSION VERSION_GREATER_EQUAL 6.13.0 OR FINCEPT_FORCE_VENDOR_QZIP))
    set(FINCEPT_VENDOR_QZIP TRUE)
endif()

# ── QXlsx (Excel file I/O) ────────────────────────────────────────────────────
# Only fetched and built when Qt6::GuiPrivate is available.
# A stub INTERFACE target is created when unavailable so all
# target_link_libraries(... QXlsx::QXlsx) calls still compile cleanly.
if(FINCEPT_HAS_PRIVATE_HEADERS)
    FetchContent_Declare(
        QXlsx
        GIT_REPOSITORY https://github.com/QtExcel/QXlsx.git
        GIT_TAG        3192b808a283f8eb18c97b9a087bf085054e9bb0  # v1.4.9
        SOURCE_SUBDIR  QXlsx
        GIT_SHALLOW    TRUE
    )
    FetchContent_MakeAvailable(QXlsx)

    # QXlsx uses implicit const char* -> QString conversions which are banned
    # by Qt6's strict cast macros. Undefine them for this target only.
    # Also silence upstream warnings so CI's -Werror doesn't fail on third-party
    # code. /WX- is critical on MSVC: /W0 suppresses warnings but does NOT
    # disable the directory-inherited /WX (warnings-as-errors) that promotes
    # any surviving warning to a build-breaking error.
    if(MSVC)
        target_compile_options(QXlsx PRIVATE
            /UQT_NO_CAST_FROM_ASCII /UQT_NO_CAST_FROM_BYTEARRAY
            /UQT_NO_CAST_TO_ASCII   /UQT_NO_URL_CAST_FROM_STRING
            /W0 /WX-
        )
    else()
        target_compile_options(QXlsx PRIVATE
            -UQT_NO_CAST_FROM_ASCII -UQT_NO_CAST_FROM_BYTEARRAY
            -UQT_NO_CAST_TO_ASCII   -UQT_NO_URL_CAST_FROM_STRING
            -w -Wno-error
        )
    endif()

    # Qt >=6.13: build the vendored qzip and make QXlsx use it instead of Qt's
    # (now-removed) private QZipReader/QZipWriter. Prepending the include dir makes
    # QXlsx's `#include <private/qzipreader_p.h>` resolve to our copy; the static
    # lib supplies the symbols. Inert on Qt <6.13 (FINCEPT_VENDOR_QZIP is FALSE).
    if(FINCEPT_VENDOR_QZIP)
        message(STATUS "Qt ${Qt6_VERSION}: using vendored QZipReader/QZipWriter for QXlsx (third_party/qzip)")
        add_library(fincept_qzip STATIC ${CMAKE_CURRENT_SOURCE_DIR}/third_party/qzip/qzip.cpp)
        target_include_directories(fincept_qzip PUBLIC
            ${CMAKE_CURRENT_SOURCE_DIR}/third_party/qzip           # QXlsx: <private/qzipreader_p.h>
            ${CMAKE_CURRENT_SOURCE_DIR}/third_party/qzip/private)  # qzip.cpp: "qzipreader_p.h"
        target_link_libraries(fincept_qzip PUBLIC Qt6::Core)
        if(WIN32)
            find_package(Qt6ZlibPrivate REQUIRED)
            target_link_libraries(fincept_qzip PRIVATE Qt6::ZlibPrivate)
        else()
            find_package(ZLIB REQUIRED)
            target_link_libraries(fincept_qzip PRIVATE ZLIB::ZLIB)
        endif()
        set_target_properties(fincept_qzip PROPERTIES UNITY_BUILD OFF)
        if(MSVC)
            target_compile_options(fincept_qzip PRIVATE /W0 /WX-)
        else()
            target_compile_options(fincept_qzip PRIVATE -w -Wno-error)
        endif()
        # BEFORE so our <private/qzipreader_p.h> wins over any Qt private include dir.
        target_include_directories(QXlsx BEFORE PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/qzip)
        # Plain signature — QXlsx's own CMakeLists links with the plain form, and
        # CMake forbids mixing plain and keyword target_link_libraries on one target.
        # $<BUILD_INTERFACE:> keeps fincept_qzip out of QXlsx's export set (QXlsx runs
        # install(TARGETS ... EXPORT); a local static lib can't appear in that export).
        target_link_libraries(QXlsx $<BUILD_INTERFACE:fincept_qzip>)
    endif()
else()
    # Stub target — satisfies target_link_libraries without pulling in QXlsx
    add_library(QXlsx_stub INTERFACE)
    add_library(QXlsx::QXlsx ALIAS QXlsx_stub)
endif()
# NOTE: FINCEPT_HAS_QXLSX compile definition is applied to FinceptTerminal
# after add_executable() — see the target_compile_definitions block below.

# ── In-app updater ──────────────────────────────────────────────────────────
# src/services/updater: finds a newer GitHub release (signed updates.json),
# downloads the release file for this installation and replaces the
# installation in place. Qt6::Network only — no third-party dependency. The
# step that applies the update is per platform (UpdateInstaller.h).
if(WIN32)
    set(_FINCEPT_UPDATER_PLATFORM_SOURCES src/services/updater/UpdateInstaller_win.cpp)
elseif(APPLE)
    set(_FINCEPT_UPDATER_PLATFORM_SOURCES src/services/updater/UpdateInstaller_mac.cpp)
else()
    set(_FINCEPT_UPDATER_PLATFORM_SOURCES src/services/updater/UpdateInstaller_linux.cpp)
endif()

# ── md4c (fast CommonMark markdown parser → HTML) ────────────────────────────
FetchContent_Declare(
    md4c
    GIT_REPOSITORY https://github.com/mity/md4c.git
    GIT_TAG        729e6b8b320caa96328968ab27d7db2235e4fb47  # release-0.5.2
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(md4c)
# md4c builds md4c (parser) and md4c-html (HTML renderer) as static libs.
# Disable any example/test targets it may expose.
set_target_properties(md4c PROPERTIES UNITY_BUILD OFF)
if(TARGET md4c-html)
    set_target_properties(md4c-html PROPERTIES UNITY_BUILD OFF)
endif()
# Silence upstream warnings so CI's -Werror doesn't fail on third-party code.
# /WX- / -Wno-error needed in addition to /W0 / -w because CI adds -Werror (/WX)
# at the directory level, which suppression flags alone don't override.
foreach(_md4c_tgt md4c md4c-html md2html)
    if(TARGET ${_md4c_tgt})
        if(MSVC)
            target_compile_options(${_md4c_tgt} PRIVATE /W0 /WX-)
        else()
            target_compile_options(${_md4c_tgt} PRIVATE -w -Wno-error)
        endif()
    endif()
endforeach()
# md4c's src/CMakeLists.txt installs from ${CMAKE_BINARY_DIR}/src/md4c.pc but
# configure_file() writes to ${CMAKE_CURRENT_BINARY_DIR}/md4c.pc (the subbuild
# dir). On CI these are different paths, causing CPack's "file INSTALL cannot
# find md4c.pc: File exists" error. Copy the generated .pc files at configure
# time to where md4c's install rules expect them.
file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/src")
foreach(_pc md4c.pc md4c-html.pc)
    if(EXISTS "${md4c_BINARY_DIR}/src/${_pc}")
        configure_file(
            "${md4c_BINARY_DIR}/src/${_pc}"
            "${CMAKE_BINARY_DIR}/src/${_pc}"
            COPYONLY
        )
    endif()
endforeach()

# ── QGeoView (interactive map widget with OSM tiles) ─────────────────────────
# PATCH_COMMAND removes -framework AGL which was deleted in macOS 14 (Sonoma).
# Uses a portable CMake script instead of sed (sed is unavailable in MSVC
# Developer Command Prompt on Windows and is fragile across platforms).
FetchContent_Declare(
    QGeoView
    GIT_REPOSITORY https://github.com/AmonRaNet/QGeoView.git
    GIT_TAG        4b2c52c80940e1073c259ded1a57df83036ba1c9  # master @ 2026-04-11
    # No GIT_SHALLOW: a --depth 1 clone only holds branch/tag tips, so a SHA
    # pinned to an untagged commit breaks ("unable to read tree") as soon as
    # upstream pushes past it. Repo is tiny; a full clone costs nothing.
    PATCH_COMMAND  ${CMAKE_COMMAND}
        -DFILE=<SOURCE_DIR>/lib/CMakeLists.txt
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/patches/qgeoview_remove_agl.cmake"
)
set(QGV_BUILD_SAMPLES OFF CACHE BOOL "" FORCE)
set(QGV_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(QGeoView)
# QGeoView has anonymous-namespace symbol clashes under unity build
set_target_properties(qgeoview PROPERTIES UNITY_BUILD OFF)
# Silence upstream warnings so CI's -Werror doesn't fail on third-party code.
if(MSVC)
    target_compile_options(qgeoview PRIVATE /W0 /WX-)
else()
    target_compile_options(qgeoview PRIVATE -w -Wno-error)
endif()

# Qt 6.8.3's FindWrapOpenGL.cmake adds "-framework AGL" which was removed in
# macOS 14 (Sonoma). The patch in setup.sh fixes this at the Qt install level.
# As a safety net, scrub AGL from qgeoview's resolved link libraries too.
# See GitHub issue #140.
if(APPLE)
    foreach(_prop LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
        get_target_property(_libs qgeoview ${_prop})
        if(_libs)
            list(REMOVE_ITEM _libs "-framework AGL" "AGL")
            set_target_properties(qgeoview PROPERTIES ${_prop} "${_libs}")
        endif()
    endforeach()
endif()

# ── Single-instance enforcement: in-tree InstanceLock (replaced SingleApplication)
# Previously used the SingleApplication library, which combined QSharedMemory
# and QSystemSemaphore. That stack leaked on macOS Qt 6.6+ (QTBUG-111855),
# silently exiting on Finder / `open` launches — see issues #234 and #252.
# We now ship src/app/InstanceLock.{h,cpp}: a small QLocalServer-based lock
# that uses Unix domain sockets / Windows named pipes. Same effective API
# (primary/secondary + IPC for "open new window"), no semaphore leaks, no
# path-length traps, no sandbox quirks.

# ── Qt Advanced Docking System (detachable panels) ───────────────────────────
# Panels become CDockWidgets — drag to float, dock, move to any monitor.
# LGPL — compatible with AGPL. Used in Qt Creator itself.
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_STATIC   ON  CACHE BOOL "" FORCE)  # static lib: simpler deployment, no extra DLL
set(QT_VERSION_MAJOR 6 CACHE STRING "" FORCE)
FetchContent_Declare(
    QtADS
    GIT_REPOSITORY https://github.com/githubuser0xFFFF/Qt-Advanced-Docking-System.git
    GIT_TAG        87cffe5d40307c61141c88b88c10c5e7d181d880  # 4.5.0
    GIT_SHALLOW    TRUE
    UPDATE_DISCONNECTED TRUE
)
set(ADS_VERSION "4.5.0" CACHE STRING "" FORCE)   # skip git_describe() in qtads CMakeLists
# qtads src/CMakeLists.txt does include(Versioning) unconditionally but only adds
# cmake/modules to CMAKE_MODULE_PATH inside the if(NOT ADS_VERSION) branch.
# Pre-set the path so the include succeeds regardless of which branch ran.
# FetchContent unpacks to <binary_dir>/_deps/<name_lower>-src — unless the
# source is supplied with FETCHCONTENT_SOURCE_DIR_QTADS, which is how every
# offline build provides it (the Flatpak manifest, distro packaging). Only the
# _deps path used to be listed, so those builds stopped at configure with
# "include could not find requested file: Versioning".
if(FETCHCONTENT_SOURCE_DIR_QTADS)
    list(APPEND CMAKE_MODULE_PATH "${FETCHCONTENT_SOURCE_DIR_QTADS}/cmake/modules")
endif()
list(APPEND CMAKE_MODULE_PATH "${CMAKE_BINARY_DIR}/_deps/qtads-src/cmake/modules")
FetchContent_MakeAvailable(QtADS)
# ADS target name is version-stamped: qtadvanceddocking-qt6
# Disable unity build — ADS uses anonymous namespaces internally
set_target_properties(qtadvanceddocking-qt6 PROPERTIES UNITY_BUILD OFF)

# Restore install rules for the main application targets
set(CMAKE_SKIP_INSTALL_RULES FALSE CACHE BOOL "" FORCE)
# Third-party code: silence warnings so CI's -Werror doesn't turn a benign
# upstream warning (e.g. -Wunused-but-set-variable on Clang) into a build failure.
if(MSVC)
    target_compile_options(qtadvanceddocking-qt6 PRIVATE /W0 /WX-)
else()
    target_compile_options(qtadvanceddocking-qt6 PRIVATE -w -Wno-error)
endif()

# ── ed25519 (orlp/ed25519) ───────────────────────────────────────────────────
# Public-domain Ed25519 reference implementation. We only use ed25519_verify
# in WalletService (signed-message challenge for Solana wallet connect).
# Upstream has no CMakeLists, so we build the .c files into a small static lib.
set(CMAKE_SKIP_INSTALL_RULES TRUE CACHE BOOL "" FORCE)
FetchContent_Declare(
    ed25519
    GIT_REPOSITORY https://github.com/orlp/ed25519.git
    GIT_TAG        b1f19fab4aebe607805620d25a5e42566ce46a0e  # master @ 2026-04-27
    # No GIT_SHALLOW: untagged SHA pin — see the QGeoView note above.
    UPDATE_DISCONNECTED TRUE
)
FetchContent_MakeAvailable(ed25519)
file(GLOB FINCEPT_ED25519_SRC "${ed25519_SOURCE_DIR}/src/*.c")
add_library(fincept_ed25519 STATIC ${FINCEPT_ED25519_SRC})
target_include_directories(fincept_ed25519 PUBLIC "${ed25519_SOURCE_DIR}/src")
set_target_properties(fincept_ed25519 PROPERTIES
    UNITY_BUILD OFF
    POSITION_INDEPENDENT_CODE ON
    C_STANDARD 99
)
if(MSVC)
    target_compile_options(fincept_ed25519 PRIVATE /W0 /WX-)
else()
    target_compile_options(fincept_ed25519 PRIVATE -w -Wno-error)
endif()
set(CMAKE_SKIP_INSTALL_RULES FALSE CACHE BOOL "" FORCE)

# ── Source files by module ────────────────────────────────────────────────────

# Core
set(CORE_SOURCES
    src/core/actions/ActionRegistry.cpp
    src/core/actions/builtin_actions.cpp
    src/core/config/AppConfig.cpp
    src/core/config/AppPaths.cpp
    # Exchange sessions / calendars and instrument currency (Qt Core only).
    src/core/market/MarketSessions.cpp
    src/core/market/InstrumentCurrency.cpp
    src/core/market/Countries.cpp
    src/core/market/VenueRules.cpp
    src/core/market/MarketProfile.cpp
    # Symbol system core: instrument record, normaliser, venue table, ranking (Qt Core only).
    src/core/instrument/SymbolInput.cpp
    src/core/instrument/VenueSymbols.cpp
    src/core/instrument/InstrumentRank.cpp
    # Report Builder worker-thread exports: ZIP writer, .odt and Markdown (Qt Core + zlib).
    src/core/report/ReportZipWriter.cpp
    src/core/report/ReportOdtWriter.cpp
    src/core/report/ReportMarkdownWriter.cpp
    src/core/config/ProfileManager.cpp
    src/core/logging/Logger.cpp
    # "An AI agent is operating the terminal" marker for the order path (Qt Core only).
    src/core/agent/AgentActionScope.cpp
    src/core/events/EventBus.cpp
    src/core/HealthMonitor.cpp
    src/core/layout/LayoutTypes.cpp
    src/core/layout/DockLayoutSelftest.cpp
    src/core/layout/LayoutCatalog.cpp
    src/core/layout/LayoutTemplates.cpp
    src/core/layout/WorkspaceMatcher.cpp
    src/core/layout/WorkspaceShell.cpp
    src/core/panel/PanelHandle.cpp
    src/core/panel/PanelMaterialiser.cpp
    src/core/panel/PanelRegistry.cpp
    src/core/profile/ProfilePaths.cpp
    src/core/screen/MonitorTopology.cpp
    src/core/screen/MonitorWatcher.cpp
    src/core/telemetry/ClientInfo.cpp
    src/core/telemetry/UsageReporter.cpp
    src/core/telemetry/UsageScrub.cpp
    src/core/debug/StressLoad.cpp
    src/core/debug/UiStallMonitor.cpp
    src/core/process/ProcessTree.cpp
    # Programs of the user's system from inside the Flatpak sandbox (flatpak-spawn --host).
    src/core/process/HostExec.cpp
    src/core/session/SessionManager.cpp
    src/core/session/ScreenStateManager.cpp
    src/core/i18n/CatalogTexts.cpp
    src/core/i18n/LanguageManager.cpp
    src/core/i18n/MessageTexts.cpp
    src/core/currency/CurrencyManager.cpp
    src/core/keys/KeyConfigManager.cpp
    src/core/keys/WindowCycler.cpp
    src/core/net/NetSpeedMeter.cpp
    src/core/net/NetworkWatch.cpp
    src/core/net/ProxyConfig.cpp
    src/core/symbol/SymbolContext.cpp
    src/core/symbol/SymbolGroupRegistry.cpp
    src/core/symbol/SymbolMime.cpp
    src/core/symbol/SymbolDragSource.cpp
    src/core/components/ComponentCatalog.cpp
    src/core/components/PopularityTracker.cpp
    src/core/crash/CrashHandler.cpp
    src/core/diagnostics/DiagnosticsBundle.cpp
    src/core/diagnostics/DiagnosticsFacts.cpp
    src/core/crypto/Totp.cpp
    src/core/window/WindowRegistry.cpp
)

# Network
set(NETWORK_SOURCES
    src/network/http/HttpClient.cpp
    src/network/cloud/CloudClient.cpp
)
# WebSocketClient is always compiled; it stubs out when HAS_QT_WEBSOCKETS is not defined
list(APPEND NETWORK_SOURCES src/network/websocket/WebSocketClient.cpp)

# DataHub (Phase 0 scaffolding — see fincept-qt/DATAHUB_ARCHITECTURE.md)
# Headers are always built so Q_OBJECT MOC runs; the .cpp bodies are only
# active when the feature flag is ON. Phase 1 will flesh out the stub.
set(DATAHUB_SOURCES
    src/datahub/DataHub.cpp
    src/datahub/DataHubMetaTypes.cpp
)

# Auth
set(AUTH_SOURCES
    src/auth/AuthManager.cpp
    src/auth/AuthApi.cpp
    src/auth/GoogleDesktopLogin.cpp
    src/auth/UserApi.cpp
    src/auth/SessionGuard.cpp
    src/auth/PinManager.cpp
    src/auth/InactivityGuard.cpp
    src/auth/SecurityAuditLog.cpp
    src/auth/lock/LockOverlayController.cpp
)

# Storage
set(STORAGE_SOURCES
    # Core databases
    src/storage/sqlite/Database.cpp
    src/storage/sqlite/CacheDatabase.cpp
    src/storage/sqlite/SqliteSupport.cpp

    # Workspace persistence (Phase 2 — multi-window refactor)
    src/storage/workspace/WorkspaceDb.cpp
    src/storage/workspace/WorkspaceSnapshotRing.cpp
    src/storage/workspace/CrashRecovery.cpp
    src/storage/workspace/WorkspaceFwspImporter.cpp

    # Migration system
    src/storage/sqlite/migrations/MigrationRunner.cpp
    src/storage/sqlite/migrations/v001_initial.cpp
    src/storage/sqlite/migrations/v002_llm_chat.cpp
    src/storage/sqlite/migrations/v003_data_mcp_agents.cpp
    src/storage/sqlite/migrations/v004_cleanup.cpp
    src/storage/sqlite/migrations/v005_dashboard_layout.cpp
    src/storage/sqlite/migrations/v006_portfolio_multi.cpp
    src/storage/sqlite/migrations/v007_news_baselines.cpp

    # Storage manager
    src/storage/StorageManager.cpp
    src/storage/LocalBackups.cpp
    src/storage/Retention.cpp
    # Cache + tab sessions
    src/storage/cache/CacheManager.cpp
    src/storage/cache/TabSessionStore.cpp

    # Secure storage: facade (tri-state reads) + the SQLite / AES-256-GCM backend
    src/storage/secure/SecureStorage.cpp
    src/storage/secure/SecureStorageSqlite.cpp

    # Repositories
    src/storage/repositories/SettingsRepository.cpp
    src/storage/repositories/OISnapshotsRepository.cpp
    src/storage/repositories/StrategiesRepository.cpp
    src/storage/repositories/FiiDiiRepository.cpp
    src/storage/repositories/IvHistoryRepository.cpp
    src/storage/repositories/WatchlistRepository.cpp
    src/storage/repositories/ScanWatchRepository.cpp
    src/storage/repositories/ScanEventRepository.cpp
    src/storage/repositories/NotesRepository.cpp
    src/storage/repositories/NotebookRepository.cpp
    src/storage/repositories/ReportRepository.cpp
    src/storage/repositories/PaperTradingRepository.cpp
    src/storage/repositories/NewsMonitorRepository.cpp
    src/storage/repositories/NewsArticleRepository.cpp
    src/storage/repositories/NewsAnalyticsRepository.cpp
    src/storage/repositories/RssFeedRepository.cpp
    src/storage/repositories/FeedSubscriptionRepository.cpp
    src/storage/repositories/FeedItemRepository.cpp
    src/storage/repositories/PortfolioHoldingsRepository.cpp
    src/storage/repositories/ChatRepository.cpp
    src/storage/repositories/DashboardLayoutRepository.cpp
    src/storage/repositories/LlmConfigRepository.cpp
    src/storage/repositories/LlmProfileRepository.cpp
    src/storage/repositories/DataSourceRepository.cpp
    src/storage/repositories/McpServerRepository.cpp
    src/storage/repositories/AgentConfigRepository.cpp
    src/storage/repositories/ContextRecordingRepository.cpp
    src/storage/repositories/PortfolioRepository.cpp
    src/storage/repositories/WorkflowRepository.cpp
    src/storage/repositories/CustomIndexRepository.cpp
    src/storage/repositories/DataMappingRepository.cpp
    src/storage/repositories/AccountRepository.cpp
    src/storage/repositories/OrderBasketRepository.cpp
    src/storage/repositories/ExitPlanRepository.cpp
    src/storage/repositories/SentOrderRepository.cpp

    # Workflow migration
    src/storage/sqlite/migrations/v008_workflows.cpp

    # Instrument master contract (Phase 1)
    src/storage/sqlite/migrations/v009_instruments.cpp

    # LLM Profiles — multi-provider support
    src/storage/sqlite/migrations/v010_llm_profiles.cpp

    # Custom Indices — user-defined index creation
    src/storage/sqlite/migrations/v011_custom_indices.cpp

    # Data normalization — mapping persistence and normalized data storage
    src/storage/sqlite/migrations/v012_data_normalization.cpp

    # News articles — dedicated news article storage
    src/storage/sqlite/migrations/v013_news_articles.cpp

    # LLM tools toggle
    src/storage/sqlite/migrations/v014_llm_tools_toggle.cpp

    # Screen UI state — crash-safe per-screen state in cache.db
    src/storage/sqlite/migrations/v015_screen_state.cpp

    # Multi-account broker support
    src/storage/sqlite/migrations/v016_broker_accounts.cpp
    src/storage/sqlite/migrations/v017_perf_indexes.cpp
    src/storage/sqlite/migrations/v018_widget_config.cpp
    src/storage/sqlite/migrations/v019_sector_cache.cpp
    src/storage/sqlite/migrations/v020_security_audit_log.cpp
    src/storage/sqlite/migrations/v021_max_tokens_default.cpp
    src/storage/sqlite/migrations/v022_portfolio_broker_link.cpp
    src/storage/sqlite/migrations/v023_algo_trading_deploy.cpp
    src/storage/sqlite/migrations/v024_alpha_arena.cpp
    src/storage/sqlite/migrations/v025_oi_snapshots.cpp
    src/storage/sqlite/migrations/v026_strategies.cpp
    src/storage/sqlite/migrations/v027_fii_dii.cpp
    src/storage/sqlite/migrations/v028_iv_history.cpp
    src/storage/sqlite/migrations/v029_secure_credentials.cpp
    src/storage/sqlite/migrations/v030_max_tool_rounds.cpp
    src/storage/sqlite/migrations/v031_rss_feeds.cpp
    src/storage/sqlite/migrations/v032_pending_orders.cpp
    src/storage/sqlite/migrations/v033_historify.cpp
    src/storage/sqlite/migrations/v034_strategy_portfolio.cpp
    src/storage/sqlite/migrations/v035_news_analysis.cpp
    src/storage/sqlite/migrations/v036_instrument_broker_token.cpp
    src/storage/sqlite/migrations/v037_cloud_sync.cpp
    src/storage/sqlite/migrations/v038_notebooks.cpp
    src/storage/sqlite/migrations/v039_algo_schema_fix.cpp
    src/storage/sqlite/migrations/v040_paper_trading_realism.cpp
    src/storage/sqlite/migrations/v041_scan_watches.cpp
    src/storage/sqlite/migrations/v042_scan_watch_events.cpp
    src/storage/sqlite/migrations/v043_feed_subscriptions.cpp
    src/storage/sqlite/migrations/v044_feed_items.cpp
    src/storage/sqlite/migrations/v045_scan_watch_universe.cpp
    src/storage/sqlite/migrations/v046_fno_algo.cpp
    src/storage/sqlite/migrations/v047_algo_multileg_trades.cpp
    src/storage/sqlite/migrations/v048_instruments_exchange_unique.cpp
    src/storage/sqlite/migrations/v049_order_baskets.cpp
    src/storage/sqlite/migrations/v050_alpha_arena_rewrite.cpp
    src/storage/sqlite/migrations/v051_drop_duplicate_indexes.cpp
    src/storage/sqlite/migrations/v052_coding_agents.cpp
    src/storage/sqlite/migrations/v053_instrument_indexes.cpp
    src/storage/sqlite/migrations/v054_watchlist_v2.cpp
    src/storage/sqlite/migrations/v055_portfolio_ledger.cpp
    src/storage/sqlite/migrations/v056_backtest_runs.cpp
    src/storage/sqlite/migrations/v057_algo_monitoring.cpp
    src/storage/sqlite/migrations/v058_news_analytics.cpp
    src/storage/sqlite/migrations/v059_agent_task_runs.cpp
    src/storage/sqlite/migrations/v060_symbol_master.cpp
    src/storage/sqlite/migrations/v061_harness_runs.cpp
    # Data Sources health + Data Mapping v2 (specs, revisions, outputs).
    src/storage/sqlite/migrations/v062_data_sources_v2.cpp
    # Chat Mode WP5 / WP6: run artefacts, task templates, schedules (v062 is another package's).
    src/storage/sqlite/migrations/v063_agent_run_library.cpp
    # M&A saved cases + Alt Investments fund book / holdings / DD checklists (one migration, both tabs).
    src/storage/sqlite/migrations/v064_ma_alt_workbench.cpp
    # Derivatives position book + saved strategies, and its repository (used off the GUI thread only).
    src/storage/sqlite/migrations/v065_deriv_book.cpp
    src/storage/repositories/DerivBookRepository.cpp
    # Notes board: status / order / review rows, named boards, wall layout (v065 is Derivatives').
    src/storage/sqlite/migrations/v066_notes_board.cpp
    src/storage/sqlite/migrations/v067_order_latency.cpp
    src/storage/sqlite/migrations/v068_paper_gtt.cpp
    src/storage/repositories/NoteBoardRepository.cpp
    # Watched screens, saved valuations, calendar reminders.
    src/storage/sqlite/migrations/v069_research_desk.cpp
    src/storage/repositories/ResearchDeskRepository.cpp
    src/services/screener/ScreenWatchService.cpp
    src/services/equity/CalendarItem.cpp
    src/services/equity/CalendarReminderService.cpp
    src/services/equity/CompanyDatesService.cpp
    src/services/equity/SavedValuation.cpp
    src/services/equity/ValuationLibrary.cpp
    src/services/equity/SectorBenchmark.cpp
    src/services/equity/ValuationWorkbook.cpp
    src/services/equity/ValuationWorkbook_Xlsx.cpp
    # Algo deployments: strategy snapshot, paused flag, saved state.
    src/storage/sqlite/migrations/v072_algo_deployment_state.cpp
    src/storage/sqlite/migrations/v073_iv_history_expiry.cpp
    src/storage/sqlite/migrations/v075_trading_desk.cpp
    # Trade journal: recorded executions, the trades made of them, what they cost.
    src/storage/sqlite/migrations/v077_trade_journal.cpp
    src/storage/repositories/TradeJournalRepository.cpp
    src/services/trade_journal/JournalKeys.cpp
    src/services/trade_journal/JournalTrades.cpp
    src/services/trade_journal/JournalExecution.cpp
    src/services/trade_journal/JournalStats.cpp
    src/services/trade_journal/JournalFills.cpp
    src/services/trade_journal/JournalFiles.cpp
    src/services/trade_journal/TradeJournalService.cpp
    src/trading/charges/TradeCharges.cpp
    src/trading/charges/BrokeragePlans.cpp
    # Symbol system WP2: the local instrument index (repository, bundled seed, async service).
    src/storage/repositories/SymbolMasterRepository.cpp
    src/services/instruments/SymbolSeed.cpp
    src/services/instruments/InstrumentIndex.cpp
    # Symbol system WP3: the resolver / search service and the backend-master sync.
    src/services/instruments/InstrumentResolver.cpp
    src/services/instruments/InstrumentResolverIndex.cpp
    src/services/instruments/InstrumentResolverSources.cpp
    src/services/instruments/BackendSymbolSearch.cpp
    src/services/instruments/InstrumentSync.cpp

    # Historical OHLCV data store (Historify, Phase 3 §13)
    src/storage/HistoricalDataStore.cpp

    # Cloud sync — durable outbox + device-local flags + id map (see CLOUD_SYNC_PLAN.md)
    src/storage/sync/SyncOutbox.cpp
    src/storage/sync/CloudSyncSettings.cpp
    src/storage/sync/SyncMap.cpp
)

# Python runner
set(PYTHON_SOURCES
    src/python/PythonEnvRelocation.cpp
    src/python/PythonEnvRepair.cpp
    src/python/PythonRunner.cpp
    src/python/PythonSetupManager.cpp
    src/python/PythonSetupManager_Repair.cpp
    src/python/PythonWorker.cpp
)

# LLM service — provider-neutral chat / streaming / tools layer
set(LLM_SERVICE_SOURCES
    src/services/llm/LlmService.cpp
    src/services/llm/LlmContentExtractors.cpp
    src/services/llm/LlmHttpHelpers.cpp
    src/services/llm/LlmRequestBuilders.cpp
    src/services/llm/LlmModelsApi.cpp
    src/services/llm/LlmFinceptAsync.cpp
    src/services/llm/LlmToolLoop.cpp
    src/services/llm/ModelCatalog.cpp
    src/services/llm/ProviderCatalog.cpp
    # Model-list parse / shaping (pure; runs on a worker for fetch_models)
    src/services/llm/ModelListParse.cpp
    # The user's portfolio / watchlist, read for a message to a model
    src/services/llm/OwnDataLoader.cpp
    # The PDFs and pictures of a chat
    src/services/llm/ChatMediaStore.cpp
    src/services/llm/LlmChatMedia.cpp
    # What the answers cost, per chat and per day
    src/services/llm/LlmCostLedger.cpp
    # ModelRouter: which model answers each AI feature (rule in ModelRouter.cpp,
    # live singleton in ModelRouter_Live.cpp; Q_OBJECT header found by AUTOMOC),
    # and LlmService's harness route.
    src/services/llm/ModelRouter.cpp
    src/services/llm/ModelRouter_Live.cpp
    src/services/llm/LlmHarnessBridge.cpp
)

# AI Chat screen — UI for chatting with the LLM service
set(AI_CHAT_SCREEN_SOURCES
    # AiChatScreen split; see header.
    src/screens/ai_chat/AiChatScreen.cpp
    src/screens/ai_chat/AiChatScreen_Layout.cpp
    src/screens/ai_chat/AiChatScreen_Sessions.cpp
    src/screens/ai_chat/AiChatScreen_Messaging.cpp
    src/screens/ai_chat/AiChatScreen_Tools.cpp
    src/screens/ai_chat/AiChatScreen_Attachments.cpp
    src/screens/ai_chat/AiChatBubble.cpp
    src/screens/ai_chat/AiChatTypes.cpp
    src/screens/ai_chat/AiChatWire.cpp
    src/screens/ai_chat/AttachmentPreview.cpp
    src/screens/ai_chat/AttachmentMenu.cpp
    src/screens/ai_chat/AiChatStyle.cpp
    src/screens/ai_chat/AiChatTranscript.cpp
    src/screens/ai_chat/AiChatTranscript_Blocks.cpp
    src/screens/ai_chat/AiChatSessionRail.cpp
    src/screens/ai_chat/AiChatContextRail.cpp
    src/screens/ai_chat/AiChatComposer.cpp
    src/screens/ai_chat/AiChatStartPage.cpp
    src/screens/ai_chat/ChatBubbleController.cpp
)

# MCP — Model Context Protocol system
set(MCP_SOURCES
    # Core
    src/mcp/McpProvider.cpp
    src/mcp/McpService.cpp
    src/mcp/McpClient.cpp
    src/mcp/McpManager.cpp
    src/mcp/McpInit.cpp
    src/mcp/SchemaValidator.cpp
    src/mcp/ToolSelfTest.cpp
    src/mcp/GeminiSchema.cpp
    src/mcp/ProviderToolFormatSelfTest.cpp
    src/mcp/TerminalMcpBridge.cpp
    src/mcp/JobRegistry.cpp
    src/mcp/ResultStore.cpp

    # External-agent MCP server (Claude Code / Codex / Cursor over Streamable
    # HTTP) — see src/mcp/server/McpHttpServer.h
    src/mcp/server/McpHttpServer.cpp
    src/mcp/server/McpHttpServer_Rpc.cpp
    src/mcp/server/McpHttpServer_Tools.cpp
    src/mcp/server/McpWire.cpp
    src/mcp/server/McpClientProfile.cpp
    src/mcp/server/McpServerEngine.cpp
    src/mcp/server/McpServerSelfCheck.cpp
    src/mcp/server/ApprovalPolicy.cpp
    src/mcp/server/ToolApprovalDialog.cpp
    src/mcp/server/McpServerSelfTest.cpp

    # Core tools — the whole internal tool surface: ten tools that operate the UI
    # like a person plus `python` for the bundled scripts. See src/mcp/core/CoreTools.h
    src/mcp/core/CoreTools.cpp
    src/mcp/core/CoreApproval.cpp
    src/mcp/core/PythonScriptTool.cpp
    src/mcp/core/PythonScriptPolicy.cpp
    src/mcp/core/UiModel.cpp
    src/mcp/core/UiObserve.cpp
    src/mcp/core/UiAct.cpp
    src/mcp/core/UiNavigate.cpp
    src/mcp/core/UiRefs.cpp
    src/mcp/core/UiItemViews.cpp
    src/mcp/core/UiWeb.cpp
    src/mcp/core/UiScreenshot.cpp
    src/mcp/core/UiHostTerminal.cpp
    src/mcp/core/UiRisk.cpp
    src/mcp/core/UiActTarget.cpp
    src/mcp/core/UiActEdit.cpp
    src/mcp/core/UiActRisk.cpp
    src/mcp/core/UiActWeb.cpp
    src/mcp/core/UiActDiff.cpp
    src/mcp/core/CoreToolCatalog.cpp
    src/mcp/core/CoreToolsSelfTest.cpp
    src/mcp/core/ReportTool.cpp
    src/mcp/core/ReportToolBackend.cpp
    # Not a tool: a screen as text for the terminal's own chat
    src/mcp/core/ScreenReadout.cpp
)

# Trading
set(TRADING_SOURCES
    src/trading/PaperTrading.cpp
    src/trading/PaperTradingSelftest.cpp
    src/trading/PaperVenueRules.cpp
    src/trading/replication/PortfolioReplicationService.cpp
    src/trading/replication/PortfolioReplicationSelftest.cpp
    src/trading/PaperMarkService.cpp
    src/trading/OrderMatcher.cpp
    src/trading/BrokerRegistry.cpp
    src/trading/UnifiedTrading.cpp
    src/trading/UnifiedPortfolioService.cpp
    src/trading/PortfolioMonitorSelftest.cpp
    src/trading/SmartOrderEngine.cpp
    src/trading/RateLimiter.cpp
    src/trading/ActionCenter.cpp
    src/trading/OrderThreadPool.cpp
    src/trading/OptionsStrategyBuilder.cpp
    src/trading/StrategyPortfolio.cpp
    src/trading/OrderValidator.cpp
    src/trading/OrderRiskGate.cpp
    src/trading/LatencyTracker.cpp
    src/trading/OrderWatch.cpp
    src/trading/ExitPlans.cpp
    src/trading/ExitPlans_Broker.cpp
    src/trading/ExitPlans_Paper.cpp
    src/trading/AccountManager.cpp
    src/trading/AccountDataStream.cpp
    src/trading/DataStreamManager.cpp
    src/trading/HistoricalDataService.cpp
    src/trading/ExchangeService.cpp
    src/trading/ExchangeSession.cpp
    src/trading/ExchangeSessionManager.cpp
    src/trading/ExchangeDaemonPool.cpp
    # Hyperliquid (Alpha Arena live mode — Phase 5c partial)
    src/trading/exchanges/hyperliquid/HyperliquidClient.cpp
    src/trading/exchanges/hyperliquid/Keccak256.cpp
    src/trading/exchanges/hyperliquid/HyperliquidSigner.cpp
    src/trading/exchanges/hyperliquid/HyperliquidVenue.cpp
    src/trading/brokers/BrokerHttp.cpp
    # Trading WebSocket
    src/trading/websocket/ZerodhaWebSocket.cpp
    src/trading/websocket/AngelOneWebSocket.cpp
    src/trading/websocket/FyersWebSocket.cpp
    # Phase 2 broker WebSocket adapters (shared base + per-broker)
    src/trading/websocket/BrokerWebSocketBase.cpp
    src/trading/websocket/BrokerFeedFactory.cpp
    src/trading/websocket/NorenWebSocket.cpp
    src/trading/websocket/AliceBlueWebSocket.cpp
    src/trading/websocket/ShoonyaWebSocket.cpp
    src/trading/websocket/FivePaisaWebSocket.cpp
    src/trading/websocket/MotilalPoller.cpp
    src/trading/websocket/DhanWebSocket.cpp
    src/trading/websocket/UpstoxWebSocket.cpp
    src/trading/websocket/KotakWebSocket.cpp
    src/trading/websocket/IIFLWebSocket.cpp
    src/trading/websocket/IciciDirectWebSocket.cpp
    # Indian brokers
    src/trading/brokers/zerodha/ZerodhaBroker.cpp
    src/trading/brokers/zerodha/ZerodhaAutoLogin.cpp
    src/trading/auth/RedirectServer.cpp
    src/trading/brokers/angelone/AngelOneBroker.cpp
    src/trading/brokers/fyers/FyersBroker.cpp
    src/trading/brokers/upstox/UpstoxBroker.cpp
    src/trading/brokers/dhan/DhanBroker.cpp
    src/trading/brokers/kotak/KotakBroker.cpp
    src/trading/brokers/groww/GrowwBroker.cpp
    src/trading/brokers/aliceblue/AliceBlueBroker.cpp
    src/trading/brokers/fivepaisa/FivePaisaBroker.cpp
    src/trading/brokers/iifl/IIFLBroker.cpp
    src/trading/brokers/motilal/MotilalBroker.cpp
    src/trading/brokers/NorenBroker.cpp
    src/trading/brokers/shoonya/ShoonyaBroker.cpp
    src/trading/brokers/samco/SamcoBroker.cpp
    src/trading/brokers/flattrade/FlattradeBroker.cpp
    src/trading/brokers/paytm/PaytmBroker.cpp
    src/trading/brokers/tradejini/TradejiniBroker.cpp
    src/trading/brokers/icicidirect/IciciDirectBroker.cpp
    # Global brokers
    src/trading/brokers/alpaca/AlpacaBroker.cpp
    src/trading/brokers/alpaca/AlpacaWebSocket.cpp
    src/trading/brokers/ibkr/IBKRBroker.cpp
    src/trading/brokers/tradier/TradierBroker.cpp
    src/trading/brokers/saxo/SaxoBankBroker.cpp
    src/trading/brokers/metaapi/MetaApiBroker.cpp
    src/trading/brokers/tickerall/TickerAllBroker.cpp

    # Instrument system (Phase 1)
    src/trading/instruments/InstrumentNormalize.cpp
    src/trading/instruments/InstrumentDecompress.cpp
    src/trading/instruments/InstrumentDownload.cpp
    src/trading/instruments/InstrumentRepository.cpp
    src/trading/instruments/ZerodhaInstrumentParser.cpp
    src/trading/instruments/AngelOneInstrumentParser.cpp
    src/trading/instruments/FyersInstrumentParser.cpp
    src/trading/instruments/GrowwInstrumentParser.cpp
    src/trading/instruments/DhanInstrumentParser.cpp
    src/trading/instruments/IciciInstrumentParser.cpp
    src/trading/instruments/InstrumentService.cpp
    src/trading/instruments/SymbolResolver.cpp
    # Unified cross-broker search — additional broker instrument sources
    src/trading/instruments/InstrumentSources.cpp
    src/trading/instruments/parsers/NorenSymbolParser.cpp
    src/trading/instruments/parsers/ShoonyaInstrumentSource.cpp
    src/trading/instruments/parsers/FlattradeInstrumentSource.cpp
    src/trading/instruments/parsers/SamcoInstrumentParser.cpp
    src/trading/instruments/parsers/UpstoxInstrumentParser.cpp
    src/trading/instruments/parsers/FivePaisaInstrumentParser.cpp
    src/trading/instruments/parsers/PaytmInstrumentParser.cpp
    src/trading/instruments/parsers/MotilalInstrumentParser.cpp
    src/trading/instruments/parsers/AliceBlueInstrumentParser.cpp
    src/trading/instruments/parsers/TradejiniInstrumentParser.cpp
    src/trading/instruments/parsers/KotakInstrumentParser.cpp
    src/trading/instruments/parsers/XtsInstrumentParser.cpp
)

# Algo Engine (native C++ trading engine — replaces Python algo runner)
set(ALGO_ENGINE_SOURCES
    src/algo_engine/AlgoEngineTypes.cpp
    src/algo_engine/CandleAggregator.cpp
    src/algo_engine/IndicatorEngine.cpp
    src/algo_engine/ConditionEvaluator.cpp
    src/algo_engine/PositionManager.cpp
    src/algo_engine/DeploymentStateStore.cpp
    src/algo_engine/PublicQuoteFeed.cpp
    src/algo_engine/PaperBook.cpp
    src/algo_engine/DeploymentRunner.cpp
    src/algo_engine/AlgoEngine.cpp
    src/algo_engine/AlgoEngineProducer.cpp
    src/algo_engine/AlgoScanner.cpp
    src/algo_engine/CandleDataFetcher.cpp
    src/algo_engine/ScanMonitor.cpp
    src/algo_engine/RealtimeScanRunner.cpp
    src/algo_engine/UniverseScanSelftest.cpp
    src/algo_engine/AlgoPaperSelftest.cpp
    src/algo_engine/BacktestEngine.cpp
    src/algo_engine/ExecutionModel.cpp
    src/algo_engine/PerformanceMetrics.cpp
    src/algo_engine/AlgoMarket.cpp
    src/algo_engine/fno/FnoAlgoTypes.cpp
    src/algo_engine/fno/FnoAlgoSelftest.cpp
    src/algo_engine/fno/FnoLegResolver.cpp
    src/algo_engine/fno/FnoStrategyPreview.cpp
    src/algo_engine/fno/FnoDataBridge.cpp
    src/algo_engine/fno/FnoExecution.cpp
)

# Services
set(SERVICE_SOURCES
    # Fincept Cloud sync orchestrator + domain adapters (see CLOUD_SYNC_PLAN.md)
    src/services/cloud/CloudSyncEngine.cpp
    src/services/cloud/WatchlistCloudAdapter.cpp
    src/services/cloud/NotesCloudAdapter.cpp
    src/services/cloud/PortfolioCloudAdapter.cpp
    src/services/cloud/AgentConfigCloudAdapter.cpp
    src/services/cloud/ReportCloudAdapter.cpp
    src/services/cloud/WorkflowCloudAdapter.cpp
    src/services/cloud/DashboardCloudAdapter.cpp
    src/services/cloud/SettingsCloudAdapter.cpp
    src/services/cloud/NewsMonitorCloudAdapter.cpp
    src/services/cloud/NewsFeedCloudAdapter.cpp
    src/services/cloud/NotebookCloudAdapter.cpp
    src/services/akshare/AkShareService.cpp
    src/services/akshare/AkShareDecode.cpp
    src/services/alpha_arena/ArenaStore.cpp
    src/services/alpha_arena/ArenaEvidence.cpp
    src/services/alpha_arena/ArenaIndicators.cpp
    src/services/alpha_arena/ArenaDecisionParser.cpp
    src/services/alpha_arena/PaperExchange.cpp
    src/services/alpha_arena/ArenaRisk.cpp
    src/services/alpha_arena/ArenaModelRegistry.cpp
    src/services/alpha_arena/ArenaPrompts.cpp
    src/services/alpha_arena/ArenaLlmClient.cpp
    src/services/alpha_arena/HarnessArenaClient.cpp
    src/services/alpha_arena/ArenaMarketData.cpp
    src/services/alpha_arena/ArenaEngine.cpp
    src/services/alpha_arena/HyperliquidLiveVenue.cpp
    # Header-only Q_OBJECT interface — listed so AUTOMOC scans it (no sibling .cpp).
    src/services/alpha_arena/ArenaMarketDataIface.h
    src/services/alpha_arena/ArenaSelftest.cpp
    src/services/asia_markets/AsiaMarketsService.cpp
    src/services/asia_markets/AsiaMarketsDecode.cpp
    src/services/crypto/PerpetualsProducer.cpp
    src/services/crypto/TotpService.cpp
    src/services/python_cli/PythonCliService.cpp
    src/services/markets/MarketDataService.cpp
    src/services/markets/CurrencyStrength.cpp
    src/services/markets/MarketDataService_Fallback.cpp
    src/services/markets/MarketDataParsing.cpp
    src/services/markets/MarketFallback.cpp
    src/services/markets/ProviderQuotes.cpp
    src/services/markets/MarketPerformance.cpp
    src/services/markets/FxRateService.cpp
    src/services/markets/FxRateMath.cpp
    src/services/markets/WatchlistAlertService.cpp
    src/services/markets/RiskCompositeService.cpp
    src/services/markets/ExchangeListingBook.cpp
    src/services/markets/ExchangeListings.cpp
    src/services/markets/MarketSearchService.cpp
    src/services/fincept_data/FinceptDataParse.cpp
    src/services/fincept_data/FinceptDataService.cpp
    src/services/options/OptionChainService.cpp
    src/services/options/ChainMath.cpp
    src/services/options/StrategyOrders.cpp
    src/services/options/OISnapshotter.cpp
    src/services/options/HeldContracts.cpp
    src/services/options/OptionHistory.cpp
    src/services/options/StrategyTemplates.cpp
    src/services/options/OptionPricing.cpp
    src/services/options/StrategyAnalytics.cpp
    src/services/options/DerivativesPricing.cpp
    src/services/options/FiiDiiService.cpp
    src/services/options/ImpliedDistribution.cpp
    src/services/options/StressSplit.cpp
    # Derivatives tab (D1-D6): pure pricing / vol / strategy / scenario / rates maths, the
    # free delayed option chain and the free curves service (scripts/derivatives/deriv_market.py).
    src/services/options/OptionModels.cpp
    src/services/options/ExoticPricing.cpp
    src/services/options/VolSurface.cpp
    src/services/options/StrategyMath.cpp
    src/services/options/ScenarioMath.cpp
    src/services/options/RatesMath.cpp
    src/services/options/DerivMarketData.cpp
    src/services/options/ExchangeOptions.cpp
    src/services/options/ExchangeOptionsService.cpp
    src/services/options/ChainSurfaces.cpp
    src/services/options/FreeOptionChainService.cpp
    src/services/options/CurveDataService.cpp
    # Derivatives D7 / D8: CDS credit maths, the position book's valuation and its store.
    src/services/options/CreditMath.cpp
    src/services/options/BookMath.cpp
    src/services/options/DerivBookStore.cpp
    src/services/data_normalization/DataNormalizationService.cpp
    src/services/data_normalization/DataMappingTestClient.cpp
    src/core/services/Services.cpp
    # NewsService split; see NewsService.cpp header.
    src/services/news/NewsService.cpp
    src/services/news/NewsLanguage.cpp
    src/services/news/NewsTickerTagger.cpp
    src/services/news/NewsAnalytics.cpp
    src/services/news/HeadlineReaction.cpp
    src/services/news/NewsSymbolDirectory.cpp
    src/services/news/NewsService_LiveFeed.cpp
    src/services/news/NewsService_Parsing.cpp
    src/services/news/NewsService_Classification.cpp
    src/services/news/NewsService_Feeds.cpp
    src/services/news/NewsClusterService.cpp
    src/services/news/NewsMonitorService.cpp
    src/services/news/NewsRuleService.cpp
    src/services/news/NewsVolumeBaseline.cpp
    src/services/news/NewsNlpService.cpp
    src/services/news/NewsNlpEngine.cpp
    src/services/news/VaderSentiment.cpp
    resources/vader/vader.qrc
    resources/fonts/fonts.qrc
    src/services/news/NewsCorrelationService.cpp
    src/services/news/NewsSignalDetector.cpp
    src/services/news/RssFeedProbeService.cpp
    # Generalized feed monitor (reusable RSS/XML/JSON/CSV scraper engine)
    src/services/feeds/FeedParseUtil.cpp
    src/services/feeds/FeedScraper.cpp
    src/services/feeds/FeedMonitor.cpp
    src/services/feeds/FeedSelfTest.cpp
    src/services/databento/DatabentoService.cpp
    src/services/dbnomics/DBnomicsService.cpp
    src/services/dbnomics/DBnomicsDecode.cpp
    src/services/gov_data/GovDataService.cpp
    src/services/gov_data/GovDataDecode.cpp
    src/services/equity/EquityResearchService.cpp
    src/services/equity/EquityTechnicalMath.cpp
    src/services/equity/SurpriseReaction.cpp
    src/services/equity/ReturnSources.cpp
    src/services/equity/PriceBehaviour.cpp
    src/services/equity/IncomeFlow.cpp
    src/services/equity/CalendarScore.cpp
    src/services/equity/EquityResearchService_Ext.cpp
    src/services/equity/EquityValuationModels.cpp
    src/services/equity/FairValueRanges.cpp
    src/services/equity/SecFilingsService.cpp
    src/services/equity/EquitySentimentService.cpp
    src/services/equity/MarketSentimentService.cpp
    src/services/equity/MarketSentimentSupport.cpp
    src/services/equity/TechnicalIndicators.cpp
    src/services/ma_analytics/MAAnalyticsService.cpp
    src/services/analytics/TableCells.cpp
    src/services/analytics/TableProfile.cpp
    src/services/alt_investments/AltInsights.cpp
    src/services/ma_analytics/DealInsights.cpp
    src/services/ma_analytics/MaCaseStore.cpp
    # Company snapshot for a symbol (X5: Yahoo + SEC company facts) and the Alt Investments services.
    src/services/company_snapshot/CompanySnapshotService.cpp
    src/services/alt_investments/AltInvestmentsService.cpp
    src/services/alt_investments/AltDdStore.cpp
    src/services/alt_investments/AltHoldingStore.cpp
    src/services/alt_investments/AltFundStore.cpp
    src/services/geopolitics/GeopoliticsService.cpp
    src/services/maritime/MaritimeService.cpp
    src/services/maritime/PortsCatalog.cpp
    src/services/maritime/GeocodingService.cpp
    src/services/ai_quant_lab/AIQuantLabService.cpp
    src/services/ai_quant_lab/SeriesCsv.cpp
    src/services/ai_quant_lab/SignalChurn.cpp
    src/services/ai_quant_lab/ViewShift.cpp
    src/services/ai_quant_lab/SeriesFile.cpp
    src/services/backtesting/BacktestingService.cpp
    src/services/backtesting/BacktestBrokerData.cpp
    src/services/backtesting/BacktestRunStore.cpp
    src/services/backtesting/BacktestRunProtocol.cpp
    src/services/backtesting/BacktestRequest.cpp
    src/services/backtesting/BacktestResultModel.cpp
    src/services/backtesting/RunEvidence.cpp
    src/services/backtesting/BacktestExportText.cpp
    src/services/algo_trading/AlgoTradingService.cpp
    src/services/algo_trading/AlgoMonitorStore.cpp
    src/services/analytics/GridReading.cpp
    src/services/analytics/BasketDiversity.cpp
    src/services/analytics/FlowEvidence.cpp
    src/services/algo_trading/DeploymentCheck.cpp
    src/services/algo_trading/TestedRules.cpp
    src/services/algo_trading/AlgoUniverses.cpp
    src/services/algo_trading/AlgoRuleLogic.cpp
    # PortfolioService split; see header comment.
    src/services/portfolio/PortfolioService.cpp
    src/services/portfolio/PortfolioLots.cpp
    src/services/portfolio/PortfolioPerformance.cpp
    src/services/portfolio/PortfolioValuation.cpp
    src/services/portfolio/PortfolioAllocation.cpp
    src/services/portfolio/DecisionFacts.cpp
    src/services/portfolio/BookFundamentals.cpp
    src/services/portfolio/PortfolioService_Summary.cpp
    src/services/portfolio/PortfolioService_Metrics.cpp
    src/services/portfolio/PortfolioService_ImportExport.cpp
    src/services/portfolio/PortfolioAnalyticsService.cpp
    src/services/portfolio/PortfolioDay.cpp
    src/services/analytics/CreditOutlook.cpp
    src/services/geopolitics/EventBrief.cpp
    src/services/analytics/NormalDay.cpp
    src/services/analytics/ListDynamics.cpp
    src/services/analytics/TradeSetStats.cpp
    src/services/akshare/AkSnapshot.cpp
    src/services/analytics/SeriesContext.cpp
    src/services/portfolio/PortfolioDecisions.cpp
    src/services/analytics/SeriesStats.cpp
    src/services/analytics/MarketMicro.cpp
    src/services/analytics/MarketInternals.cpp
    src/services/quantlib/QuantLibClient.cpp
    src/services/quantlib/QuantLibAccess.cpp
    src/services/quantlib/QuantLibMarketData.cpp
    src/services/economics/CountryMacro.cpp
    src/services/economics/EconomicsService.cpp
    src/services/economics/EconomicsDecode.cpp
    src/services/economics/TradeDependence.cpp
    src/services/economics/MacroCalendarService.cpp
    src/services/economics/FinceptMacroService.cpp
    src/services/analytics/YieldCurveMoves.cpp
    src/services/analytics/SeriesLinks.cpp
    src/services/analytics/PeerComparison.cpp
    src/services/economics/CountryGroups.cpp
    # Fincept API health probe (DataHub producer, system:health) and the
    # dashboard Web Scraper's shared fetch+parse service.
    src/services/connectivity/ConnectivityService.cpp
    src/services/connectivity/NetworkMonitor.cpp
    src/services/connectivity/ProxyService.cpp
    src/services/web_scrape/WebScrapeService.cpp
    # Python data-connector catalogue (resources/data_connectors.json) + shared runner/cache.
    src/services/connectors/ConnectorCatalog.cpp
    src/services/connectors/ConnectorService.cpp
    src/services/connectors/ConnectorCredentialBridge.cpp
    src/services/connectors/ConnectorEnvelope.cpp
    src/services/connectors/ConnectorArgs.cpp
    # Data Sources connections (tabular model, drivers, real tests) + Data Mapping v2 engine.
    src/services/data_sources/TabularData.cpp
    src/services/data_sources/SourceError.cpp
    src/services/data_sources/TableParsers.cpp
    src/services/data_sources/RequestSigning.cpp
    src/services/data_sources/ConnectionProfiles.cpp
    src/services/data_sources/ConnectionDrivers.cpp
    src/services/data_sources/ConnectionService.cpp
    src/services/data_sources/ConnectionTransfer.cpp
    src/services/data_mapping/MappingSpec.cpp
    src/services/data_mapping/MappingEngine.cpp
    src/services/data_mapping/MappingRunner.cpp
    src/services/data_mapping/MappingInbox.cpp
    # AgentService is split across multiple files; see AgentService.cpp header.
    src/services/agents/AgentService.cpp
    src/services/agents/AgentService_Discovery.cpp
    src/services/agents/AgentService_Execution.cpp
    src/services/agents/AgentService_Workflows.cpp
    # Agent Workbench — local Claude Code / Codex CLI runs wired to the
    # terminal's MCP server; CodingAgentService is split, see its header.
    src/services/coding_agents/CodingAgentTypes.cpp
    src/services/coding_agents/AgentStreamParsers.cpp
    src/services/coding_agents/CodingAgentPrompts.cpp
    src/services/coding_agents/CodingAgentRepository.cpp
    src/services/coding_agents/CodingAgentService.cpp
    src/services/coding_agents/CodingAgentService_Process.cpp
    # Agent harnesses (Claude Code, Codex, Grok, …): one adapter per CLI, the
    # shared stream parsers, detection, launch, and HarnessRegistry (Q_OBJECT;
    # header found by AUTOMOC). Adapters / parsers are Qt Core only.
    src/services/harness/HarnessDetect.cpp
    src/services/harness/HarnessHostDetect.cpp
    src/services/harness/HarnessLaunch.cpp
    src/services/harness/HarnessRegistry.cpp
    # Terminal AI answered by a harness: eligibility rule, process pool, the
    # per-call process runner and the app wiring (HarnessChatBackend).
    src/services/harness/HarnessEligibility.cpp
    src/services/harness/HarnessProcessPool.cpp
    src/services/harness/HarnessChatRun.cpp
    src/services/harness/HarnessChatBackend.cpp
    src/services/harness/adapters/AdapterSupport.cpp
    src/services/harness/adapters/ClaudeAdapter.cpp
    src/services/harness/adapters/CodexAdapter.cpp
    src/services/harness/adapters/GrokAdapter.cpp
    src/services/harness/adapters/CursorAdapter.cpp
    src/services/harness/adapters/CopilotAdapter.cpp
    src/services/harness/adapters/GeminiAdapter.cpp
    src/services/harness/adapters/QwenAdapter.cpp
    src/services/harness/parsers/StreamParserSupport.cpp
    src/services/harness/parsers/AcpUpdateParser.cpp
    src/services/harness/parsers/PlainTextParser.cpp
    src/services/harness/parsers/GeminiStreamParser.cpp
    src/services/harness/parsers/CursorStreamParser.cpp
    # Chat Mode run engine — long-running agentic tasks (runs, steps, events,
    # artefacts, schedules); see TaskRunService.h. IRunExecutor.h is a
    # header-only Q_OBJECT interface, listed so AUTOMOC scans it.
    src/services/agent_tasks/IRunExecutor.h
    src/services/agent_tasks/TaskRunTypes.cpp
    src/services/agent_tasks/CloudSseMapping.cpp
    src/services/agent_tasks/TaskRunStore.cpp
    src/services/agent_tasks/TaskRunService.cpp
    src/services/agent_tasks/CloudAgentClient.cpp
    src/services/agent_tasks/CloudTurnExecutor.cpp
    src/services/agent_tasks/CloudTurnDriver.cpp
    src/services/agent_tasks/CloudPlanExecutor.cpp
    src/services/agent_tasks/LocalAgenticExecutor.cpp
    src/services/agent_tasks/LocalAgentEngine.cpp
    src/services/agent_tasks/HarnessRunExecutor.cpp
    src/services/agent_tasks/ArtefactService.cpp
    src/services/agent_tasks/ArtefactLogic.cpp
    src/services/agent_tasks/RunTemplates.cpp
    src/services/agent_tasks/RunTemplateLibrary.cpp
    src/services/agent_tasks/ScheduleLogic.cpp
    src/services/agent_tasks/RunEconomics.cpp
    src/services/agent_tasks/TaskRunScheduler.cpp
    src/services/file_manager/FileManagerService.cpp
    src/services/notebooks/NotebookLibraryService.cpp
    src/services/notebooks/NotebookKernel.cpp

    # Wallet (Phase 1 — Solana wallet identity + balance display)
    src/services/wallet/Ed25519Verifier.cpp
    src/services/wallet/SolanaRpcClient.cpp
    src/services/wallet/SwapCheck.cpp
    src/services/wallet/LocalWalletBridge.cpp
    src/services/wallet/ConnectWalletDialog.cpp
    src/services/wallet/WalletService.cpp
    src/services/wallet/WalletTypes.cpp
    src/services/wallet/WalletInsight.cpp
    src/services/wallet/WalletBalanceProducer.cpp
    src/services/wallet/TokenPriceProducer.cpp
    # Wallet (Phase 2 — transaction-signing bridge + PumpPortal swap)
    src/services/wallet/WalletTxBridge.cpp
    src/services/wallet/SignTransactionDialog.cpp
    src/services/wallet/PumpFunSwapService.cpp
    # Wallet (Phase 2 Stage 2A.5 — multi-token holdings)
    src/services/wallet/TokenMetadataService.cpp
    # Wallet (Phase 2 Stage 2B — activity feed)
    src/services/wallet/WalletActivityProducer.cpp
    # Billing (Phase 2 Stage 2C — fee discount eligibility)
    src/services/billing/FeeDiscountService.cpp
    # Wallet (Phase 5 — buyback & burn dashboard producers)
    src/services/wallet/BuybackBurnService.cpp
    src/services/wallet/TreasuryService.cpp
    # Wallet (Phase 3 — STAKE / veFNCPT / real-yield)
    src/services/wallet/StakingService.cpp
    src/services/wallet/RealYieldService.cpp
    # Billing (Phase 3 — tier service driving cross-screen gating)
    src/services/billing/TierService.cpp
    src/services/billing/PlanAccess.cpp
    src/services/sectors/SectorResolver.cpp
    src/services/screener/ScreenerService.cpp
    src/services/screener/ScreenMap.cpp
    src/services/workflow/NodeRegistry.cpp
    src/services/workflow/WorkflowService.cpp
    src/services/workflow/WorkflowExecutor.cpp
    src/services/workflow/WorkflowGate.cpp
    src/services/workflow/ExpressionEngine.cpp

    src/services/pushpins/PushpinService.cpp
    src/services/workflow/nodes/TriggerNodes.cpp
    src/services/workflow/nodes/ControlFlowNodes.cpp
    # UtilityNodes split by tier; see header.
    src/services/workflow/nodes/UtilityNodes.cpp
    src/services/workflow/nodes/UtilityNodes_Tier1Core.cpp
    src/services/workflow/nodes/UtilityNodes_Tier1Extra.cpp
    src/services/workflow/nodes/UtilityNodes_Tier2.cpp
    src/services/workflow/nodes/MarketDataNodes.cpp
    src/services/workflow/nodes/TradingNodes.cpp
    src/services/workflow/nodes/AnalyticsNodes.cpp
    src/services/workflow/nodes/SafetyNodes.cpp
    src/services/workflow/nodes/NotificationNodes.cpp
    src/services/workflow/nodes/AgentNodes.cpp
    src/services/workflow/nodes/DataSourceNodes.cpp
    src/services/workflow/nodes/FileNodes.cpp
    src/services/workflow/nodes/DataFormatNodes.cpp
    src/services/workflow/nodes/IntegrationNodes.cpp

    # Workflow infrastructure
    src/services/workflow/AuditLogger.cpp
    src/services/workflow/RiskManager.cpp
    src/services/workflow/WorkflowCache.cpp
    src/services/workflow/Extensions.cpp
    src/services/workflow/adapters/ServiceBridges.cpp
    src/services/workflow/adapters/WorkflowPaperBook.cpp
    src/services/polymarket/PolymarketService.cpp
    src/services/polymarket/PolymarketWebSocket.cpp

    # Prediction Markets — exchange-agnostic abstraction (Polymarket, Kalshi, …)
    src/services/prediction/PredictionExchangeAdapter.cpp
    src/services/prediction/PredictionEdge.cpp
    src/services/prediction/PredictionExchangeRegistry.cpp
    src/services/prediction/PredictionCredentialStore.cpp
    src/services/prediction/polymarket/PolymarketTypeMap.cpp
    src/services/prediction/polymarket/PolymarketAdapter.cpp
    src/services/prediction/kalshi/KalshiRestClient.cpp
    src/services/prediction/kalshi/KalshiMarketProducer.cpp
    src/services/prediction/kalshi/KalshiWsClient.cpp
    src/services/prediction/kalshi/KalshiAdapter.cpp
    # Phase 4 — Fincept Internal prediction-market adapter (demo mode until
    # `fincept.markets_endpoint` is configured and `fincept_market` lands).
    src/services/prediction/fincept_internal/FinceptInternalAdapter.cpp

    # Speech-to-text service (Python speech_recognition + Google API)
    src/services/stt/SpeechService.cpp

    # Text-to-speech service (Python pyttsx3 — used as a portable substitute
    # for Qt6::TextToSpeech when the Qt Speech module isn't installed).
    src/services/tts/TtsService.cpp

    # Clap-to-start trigger — lightweight sounddevice loop that fires a signal
    # when it hears a (double-)clap. Wakes up the AiChatBubble mic.
    src/services/voice_trigger/ClapDetectorService.cpp

    # Modular notification system — service + 15 providers
    src/services/notifications/NotificationService.cpp
    # history (kept across restarts) + repeated delivery attempts
    src/services/notifications/NotificationOutbox.cpp
    src/services/notifications/providers/TelegramProvider.cpp
    src/services/notifications/providers/DiscordProvider.cpp
    src/services/notifications/providers/SlackProvider.cpp
    src/services/notifications/providers/EmailProvider.cpp
    src/services/notifications/providers/WhatsAppProvider.cpp
    src/services/notifications/providers/PushoverProvider.cpp
    src/services/notifications/providers/NtfyProvider.cpp
    src/services/notifications/providers/PushbulletProvider.cpp
    src/services/notifications/providers/GotifyProvider.cpp
    src/services/notifications/providers/MattermostProvider.cpp
    src/services/notifications/providers/TeamsProvider.cpp
    src/services/notifications/providers/WebhookProvider.cpp
    src/services/notifications/providers/PagerDutyProvider.cpp
    src/services/notifications/providers/OpsgenieProvider.cpp
    src/services/notifications/providers/SMSProvider.cpp
    # delivered / failed decision (pure) + the providers' one HTTP send path
    src/services/notifications/providers/DeliveryOutcome.cpp
    src/services/notifications/providers/ProviderHttp.cpp
)

# UI framework
set(UI_SOURCES
    src/ui/markdown/MarkdownRenderer.cpp
    src/ui/theme/Theme.cpp
    src/ui/theme/ThemeManager.cpp
    src/ui/theme/ThemeRestyle.cpp
    src/ui/theme/ThemePalettes.cpp
    src/ui/theme/ChartStyle.cpp
    src/ui/theme/StyleSheets.cpp
    src/ui/widgets/Card.cpp
    src/ui/widgets/GroupBadge.cpp
    src/ui/widgets/StatusBadge.cpp
    src/ui/pushpins/SymbolChip.cpp
    src/ui/pushpins/PushpinBar.cpp
    src/ui/components/ComponentCard.cpp
    src/ui/components/ComponentBrowserDialog.cpp
    src/ui/widgets/SearchBar.cpp
    src/ui/widgets/PaginationBar.cpp
    src/ui/widgets/GeometricBackground.cpp
    src/ui/widgets/WorldMapWidget.cpp
    src/ui/widgets/map/GeoBaseMap.cpp
    src/ui/widgets/map/ImageryTiles.cpp
    resources/maps/maps.qrc
    src/ui/widgets/LoadingOverlay.cpp
    src/ui/widgets/ConfettiOverlay.cpp
    src/ui/widgets/SpeedSparkline.cpp
    src/ui/widgets/PythonSetupChip.cpp
    src/ui/widgets/DataHealthChip.cpp
    src/ui/widgets/HealthFix.cpp
    src/ui/widgets/DiagnosticsDialog.cpp
    src/ui/widgets/PythonSetupBanner.cpp
    src/ui/widgets/LanguageSwitcher.cpp
    src/ui/widgets/CountryPicker.cpp
    src/ui/widgets/EnterprisePromo.cpp
    src/ui/widgets/PlanHint.cpp
    src/ui/widgets/ProAnalytics.cpp
    src/ui/widgets/UpdateDialog.cpp
    src/ui/tables/DataTable.cpp
    # Central number / currency / date formatter (locale, per-instrument
    # decimals, lakh-crore, display timezone).
    src/ui/formatting/FormatSettings.cpp
    src/ui/formatting/FormatSettingsStore.cpp
    src/ui/formatting/CurrencyTable.cpp
    src/ui/formatting/NumberFormat.cpp
    src/ui/formatting/DateFormat.cpp
    src/ui/formatting/FormatWidgets.cpp
    src/ui/formatting/CurrencyOverrideModel.cpp
    src/ui/formatting/FormatSettingsPanel.cpp
    # Selftest for the header-only LiveTableModel/LiveTableDelegate. Also the
    # only TU that includes them, so it is their compile check — a header with
    # no includer is never compiled and can rot unnoticed.
    src/ui/tables/LiveTableSelftest.cpp
    src/ui/charts/ChartFactory.cpp
    src/ui/charts/ChartIndicators.cpp
    src/ui/charts/OverlayLayer.cpp
    src/ui/charts/SeriesLayer.cpp
    src/ui/charts/HorizontalLineLayer.cpp
    src/ui/charts/ChartOverlayManager.cpp
    src/ui/charts/TimeAxisNavigator.cpp
    src/ui/charts/IndicatorPicker.cpp
    src/ui/charts/IndicatorParamDialog.cpp
    src/ui/charts/layers/EmaLayer.cpp
    src/ui/charts/layers/VwapLayer.cpp
    src/ui/charts/layers/BollingerLayer.cpp
    src/ui/charts/layers/SupportResistanceLayer.cpp
    src/ui/charts/layers/PivotLayer.cpp
    src/ui/charts/ChartDrawings.cpp
    src/ui/charts/ChartDrawingStore.cpp
    src/ui/charts/KLineChartWidget.cpp
    # Shared painted chart widgets (theme-driven, HiDPI, hover tooltips).
    src/ui/charts/Treemap.cpp
    src/ui/charts/HeatmapGrid.cpp
    src/ui/charts/MatrixHeatmap.cpp
    src/ui/charts/MonthlyReturnsHeatmap.cpp
    src/ui/charts/DistributionChart.cpp
    src/ui/charts/FanChart.cpp
    src/ui/charts/RangeBar.cpp
    src/ui/charts/Gauge.cpp
    src/ui/charts/DonutChart.cpp
    src/ui/charts/BarChart.cpp
    src/ui/charts/ScatterChart.cpp
    src/ui/charts/RangeRows.cpp
    src/ui/charts/SankeyChart.cpp
    src/ui/charts/PriceProfileChart.cpp
    src/ui/charts/LiquidityMap.cpp
    # Shared time-series chart kit.
    src/ui/charts/ChartAxisTicks.cpp
    src/ui/charts/ChartKit.cpp
    src/ui/charts/ChartExport.cpp
    src/ui/charts/Sparkline.cpp
    src/ui/charts/TimeSeriesChart.cpp
    src/ui/charts/TsChartPaint.cpp
    src/ui/charts/CandleChart.cpp
    src/ui/charts/ChartKitSelftest.cpp
    src/ui/tables/SparklineDelegate.cpp
    src/ui/tables/FlashCellDelegate.cpp
    src/ui/widgets/StatTile.cpp
    src/ui/widgets/KpiStrip.cpp
    src/ui/widgets/InsightList.cpp
    # Shared dense-screen bars (Notes first; Markets / Code / Backtesting next): command bar, status bar.
    src/ui/widgets/ScreenCommandBar.cpp
    src/ui/widgets/ScreenStatusBar.cpp
    # Shared wrapping flow layout and typed-key sort / filter proxy (replace the per-screen copies).
    src/ui/widgets/FlowLayout.cpp
    src/ui/widgets/KeySortProxy.cpp
    # Shared analytics result renderer (QuantLib / M&A / Alt Investments panes).
    src/ui/widgets/ResultLayout.cpp
    src/ui/widgets/ResultView.cpp
    src/ui/widgets/RunComparison.cpp
    # Editable data grid with paste / CSV import (Alt Investments cash flows, M&A, Report Builder).
    src/ui/widgets/DataGridEditor.cpp
    # Shared two-axis sensitivity grid (X2: DCF, LBO, accretion, real estate, Derivatives scenarios).
    src/ui/widgets/SensitivityTable.cpp
    # Shared loading / empty states (skeleton blocks, designed empty + preview state).
    src/ui/widgets/EmptyState.cpp
    src/ui/widgets/ModelBadge.cpp
    src/ui/widgets/LoadingSkeleton.cpp
    src/ui/widgets/AutoLoadPane.cpp
    src/ui/widgets/AutoLoadPolicy.cpp
    src/ui/widgets/AutoLoadGate.cpp
    src/ui/widgets/Requirements.cpp
    src/ui/widgets/RequirementsLive.cpp
    src/ui/widgets/InputMemory.cpp
    # Shared "Add to Report" action (Report Builder X1: any tab -> ReportInbox).
    src/ui/widgets/report/AddToReportButton.cpp
    # Named-scenario grid (X3: derivatives stress presets, allocation stress, case compare).
    src/ui/widgets/ScenarioGrid.cpp
    src/ui/tables/RangeBarDelegate.cpp
    src/ui/tables/BarCellDelegate.cpp
    src/ui/navigation/FKeyBar.cpp
    src/ui/navigation/StatusBar.cpp
    src/ui/navigation/ToolBar.cpp
    # Header search box (CommandBar.h) + its pieces; public row registry in src/core/command.
    src/ui/navigation/CommandBar.cpp
    src/ui/navigation/search/SearchActions.cpp
    src/ui/navigation/search/SearchController.cpp
    src/ui/navigation/search/SearchDelegate.cpp
    src/ui/navigation/search/SearchField.cpp
    src/ui/navigation/search/SearchInstruments.cpp
    src/ui/navigation/search/SearchModel.cpp
    src/ui/navigation/search/SearchPopup.cpp
    src/ui/navigation/search/SearchSources.cpp
    src/core/command/CommandRegistry.cpp
    src/core/command/CommandRank.cpp
    src/core/command/CommandPhrase.cpp
    src/core/command/CommandUsage.cpp
    src/core/command/CommandIndex.cpp
    src/core/command/CommandSeed.cpp
    src/ui/navigation/DockToolBar.cpp
    src/ui/navigation/DockStatusBar.cpp
    src/ui/navigation/KeyRouting.cpp
    src/ui/debug/DebugOverlay.cpp
    src/ui/command/CommandParser.cpp
    src/ui/command/SuggestionIndex.cpp
    src/ui/command/QuickCommandBar.cpp
    src/ui/command/CommandPalette.cpp
    src/ui/notifications/NotificationService.cpp
    src/ui/notifications/DesktopNotifier.cpp
    src/ui/error/ErrorPipeline.cpp

    src/ui/workspace/LayoutOpenDialog.cpp
    src/ui/workspace/LayoutPrompts.cpp
    src/ui/workspace/LayoutSaveAsDialog.cpp

    # In-app notification widgets
    src/ui/widgets/NotifToast.cpp
    src/ui/widgets/NotifBell.cpp
    src/ui/widgets/NotifPanel.cpp

    # Algo Trading visual strategy builder widgets
    src/ui/widgets/algo/BacktestReportPanel.cpp
    src/ui/widgets/algo/TradeEvidencePanel.cpp
    src/ui/widgets/algo/ExecutionCostPanel.cpp
    src/ui/widgets/algo/RiskManagementPanel.cpp
    src/ui/widgets/algo/SymbolChipInput.cpp
    src/ui/widgets/algo/FnoLegRuleEditor.cpp
    src/ui/widgets/algo/RuleTableEditor.cpp

    # Symbol system WP4: the one symbol picker (search box + result pop-up)
    src/ui/widgets/symbol/SymbolPickerPopup.cpp
    src/ui/widgets/symbol/SymbolSearchBox.cpp
)

# Screens
set(SCREEN_SOURCES
    src/screens/auth/LoginScreen.cpp
    src/screens/auth/RegisterScreen.cpp
    src/screens/auth/ForgotPasswordScreen.cpp
    src/screens/auth/PricingScreen.cpp
    src/screens/auth/LockScreen.cpp
    src/screens/devtools/DataHubInspector.cpp
    src/screens/profile/ProfileScreen.cpp
    src/screens/settings/SettingsScreen.cpp
    src/screens/settings/CredentialsSection.cpp
    src/screens/settings/AppearanceSection.cpp
    src/screens/settings/CloudSyncSection.cpp
    src/screens/settings/GeneralSection.cpp
    src/screens/settings/NotificationsSection.cpp
    src/screens/settings/StorageSection.cpp
    src/screens/settings/BackupsPanel.cpp
    src/screens/settings/DataSourcesSection.cpp
    src/screens/settings/MarketSourcesPanel.cpp
    src/screens/settings/ProxyPanel.cpp
    src/screens/settings/LlmConfigSection.cpp
    src/screens/settings/LlmConfigSection_Providers.cpp
    src/screens/settings/LlmConfigSection_Profiles.cpp
    src/screens/settings/LlmConfigSection_Harness.cpp
    src/screens/settings/McpServersSection.cpp
    src/screens/settings/AgentConnectSection.cpp
    src/screens/settings/LoggingSection.cpp
    src/screens/settings/SecuritySection.cpp
    src/screens/settings/ProfilesSection.cpp
    src/screens/settings/KeybindingsSection.cpp
    src/screens/settings/PythonEnvSection.cpp
    src/screens/settings/DeveloperSection.cpp
    src/screens/settings/VoiceConfigSection.cpp
    src/screens/about/AboutScreen.cpp
    src/screens/support/SupportScreen.cpp
    src/screens/support/SupportScreen_Layout.cpp
    src/screens/support/SupportScreen_Actions.cpp
    src/screens/trade_viz/TradeVizScreen.cpp
    src/screens/trade_viz/TradeDependencePanel.cpp
    # DocsScreen split into pages files; see DocsScreen.cpp header.
    src/screens/docs/DocsScreen.cpp
    src/screens/screener/ScreenerScreen.cpp
    src/screens/screener/ScreenerResultsModel.cpp
    src/screens/screener/ScreenerCriteriaBuilder.cpp
    src/screens/screener/ScreenerMapView.cpp
    src/screens/docs/DocsScreen_Pages_Intro.cpp
    src/screens/docs/DocsScreen_Pages_Trading.cpp
    src/screens/docs/DocsScreen_Pages_Data.cpp
    src/screens/chat_mode/ChatModeService.cpp
    src/screens/chat_mode/ChatSessionPanel.cpp
    src/screens/chat_mode/ChatMessagePanel.cpp
    src/screens/chat_mode/ChatAgentPanel.cpp
    src/screens/chat_mode/ChatModeScreen.cpp
    src/screens/chat_mode/TerminalToolBridge.cpp
    src/screens/chat_mode/ComposerContextBar.cpp
    src/screens/chat_mode/RunListPanel.cpp
    src/screens/chat_mode/RunPlanPanel.cpp
    src/screens/chat_mode/RunActivityView.cpp
    src/screens/chat_mode/RunStatusBar.cpp
    src/screens/chat_mode/RunArtefactsPanel.cpp
    src/screens/chat_mode/ToolResultCard.cpp
    src/screens/chat_mode/NewRunDialog.cpp
    src/screens/chat_mode/RunSchedulesDialog.cpp
    src/screens/chat_mode/RunRequestForm.cpp
    src/screens/chat_mode/ChatMarkdown.cpp
    src/screens/chat_mode/TranscriptBlocks.cpp
    src/screens/chat_mode/TranscriptView.cpp
    src/screens/chat_mode/ChatComposer.cpp
    src/screens/chat_mode/ChatStartPage.cpp
    src/screens/chat_mode/ChatModeLeftRail.cpp
    src/screens/chat_mode/ChatContextPage.cpp
    src/screens/setup/SetupScreen.cpp
    src/screens/launchpad/LaunchpadScreen.cpp
    src/screens/launchpad/OnboardingTour.cpp
    src/screens/recovery/CrashRecoveryDialog.cpp
    src/screens/info/ContactScreen.cpp
    src/screens/info/TermsScreen.cpp
    src/screens/info/PrivacyScreen.cpp
    src/screens/info/TrademarksScreen.cpp
    src/screens/info/HelpScreen.cpp
    src/screens/file_manager/FileManagerScreen.cpp
    src/screens/relationship_map/RelationshipMapScreen.cpp
    src/screens/relationship_map/RelationshipMapScreen_Detail.cpp
    src/screens/relationship_map/RelationshipGraphScene.cpp
    src/screens/relationship_map/RelationshipGraphModel.cpp
    src/screens/relationship_map/RelationshipGraphLayout.cpp
    src/screens/relationship_map/RelationshipLinkedViews.cpp
    src/screens/relationship_map/RelationshipFlowView.cpp
    src/screens/relationship_map/RelationshipMapCharts.cpp
    src/services/relationship_map/RelationshipMapService.cpp
    src/services/relationship_map/RelationshipMapParse.cpp
    src/services/relationship_map/HolderFlows.cpp
    src/services/report_builder/ReportBuilderService.cpp
    src/services/report_builder/ReportBuilderTemplates.cpp
    # Report Builder RB-2 / RB-4 / RB-5: data binder, library, send-to-report inbox, Files sync
    src/services/report_builder/ReportDataBinder.cpp
    src/services/report_builder/ReportLibrary.cpp
    src/services/report_builder/ReportInbox.cpp
    src/services/report_builder/ReportFileSync.cpp
    # Report Builder RB-3 / RB-7 / RB-8: off-thread charts, picture sync, AI drafting,
    # scheduled regeneration
    src/services/report_builder/ReportChartRenderer.cpp
    src/services/report_builder/ReportChartCache.cpp
    src/services/report_builder/ReportAssets.cpp
    src/services/report_builder/ReportAiSession.cpp
    src/services/report_builder/ReportAiLlmBackend.cpp
    src/services/report_builder/ReportRegenerator.cpp
    src/services/report_builder/ReportScheduler.cpp
    src/services/report_builder/ReportDocxWriter.cpp
    src/services/report_builder/ReportWorkbook.cpp
    src/services/report_builder/ReportWorkbook_Xlsx.cpp
    src/screens/markets/MarketsScreen.cpp
    src/screens/markets/MarketPanel.cpp
    src/screens/markets/MarketPanelStore.cpp
    src/screens/markets/MarketPanelEditor.cpp
    src/screens/markets/MarketColumns.cpp
    src/screens/markets/MarketsQuoteStore.cpp
    src/screens/markets/MarketPanelModel.cpp
    src/screens/markets/MarketPanelView.cpp
    src/screens/markets/MarketsScreen_Layout.cpp
    src/screens/markets/MarketsCommandBar.cpp
    src/screens/markets/MarketsPulseRibbon.cpp
    src/screens/markets/MarketsDetailPane.cpp
    src/screens/markets/MarketsOverviewViews.cpp
    src/screens/markets/MarketsTrendView.cpp
    src/screens/markets/MarketsSymbolEntry.cpp
    src/screens/dashboard/DashboardScreen.cpp
    src/screens/dashboard/DashboardToolBar.cpp
    src/screens/dashboard/DashboardStatusBar.cpp
    src/screens/dashboard/MarketPulsePanel.cpp
    src/screens/dashboard/TickerBar.cpp
    src/screens/dashboard/canvas/DashboardCanvas.cpp
    src/screens/dashboard/canvas/WidgetTile.cpp
    src/screens/dashboard/canvas/PlaceholderOverlay.cpp
    src/screens/dashboard/canvas/DashboardTemplates.cpp
    src/screens/dashboard/canvas/GridLayoutCodec.cpp
    src/screens/dashboard/canvas/WidgetRegistry.cpp
    src/screens/dashboard/canvas/AddWidgetDialog.cpp
    src/screens/dashboard/canvas/TemplatePicker.cpp
    src/screens/dashboard/widgets/BaseWidget.cpp
    src/screens/dashboard/widgets/LoadingOverlay.cpp
    src/screens/dashboard/widgets/QuoteTableWidget.cpp
    src/screens/dashboard/widgets/QuoteGrid.cpp
    src/screens/dashboard/widgets/SymbolListDialog.cpp
    src/screens/dashboard/widgets/PortfolioTileBase.cpp
    src/screens/dashboard/widgets/PortfolioPerformanceWidget.cpp
    src/screens/dashboard/widgets/PortfolioRiskWidget.cpp
    src/screens/dashboard/widgets/WorldClockWidget.cpp
    src/screens/dashboard/widgets/DataApiTiles.cpp
    src/screens/dashboard/widgets/MarketGridTiles.cpp
    src/screens/dashboard/widgets/TopMoversWidget.cpp
    src/screens/dashboard/widgets/NewsWidget.cpp
    src/screens/dashboard/widgets/SectorHeatmapWidget.cpp
    src/screens/dashboard/widgets/StockQuoteWidget.cpp
    src/screens/dashboard/widgets/DashboardCandleWidget.cpp
    src/screens/dashboard/widgets/WatchlistWidget.cpp
    src/screens/dashboard/widgets/PerformanceWidget.cpp
    src/screens/dashboard/widgets/MarketSentimentWidget.cpp
    src/screens/dashboard/widgets/EconomicCalendarWidget.cpp
    src/screens/dashboard/widgets/ScreenerWidget.cpp
    src/screens/dashboard/widgets/RiskMetricsWidget.cpp
    src/screens/dashboard/widgets/PortfolioSummaryWidget.cpp
    src/screens/dashboard/widgets/PortfolioDayView.cpp
    src/screens/dashboard/widgets/PortfolioDayWidget.cpp
    src/screens/dashboard/widgets/CurrencyStrengthView.cpp
    src/screens/dashboard/widgets/CurrencyStrengthWidget.cpp
    src/screens/dashboard/widgets/QuickTradeWidget.cpp
    src/screens/dashboard/widgets/OpenPositionsWidget.cpp
    src/screens/dashboard/widgets/OrderBookMiniWidget.cpp
    src/screens/dashboard/widgets/MarginUsageWidget.cpp
    src/screens/dashboard/widgets/TodayPnLWidget.cpp
    src/screens/dashboard/widgets/BrokerHoldingsWidget.cpp
    src/screens/dashboard/widgets/MarketQuoteStripWidget.cpp
    src/screens/dashboard/widgets/CryptoTickerWidget.cpp
    src/screens/dashboard/widgets/PolymarketPriceWidget.cpp
    src/screens/dashboard/widgets/AgentErrorsWidget.cpp
    src/screens/dashboard/widgets/SparklineStripWidget.cpp
    src/screens/dashboard/widgets/TradeTapeWidget.cpp
    src/screens/dashboard/widgets/NewsCategoryWidget.cpp
    src/screens/dashboard/widgets/RecentFilesWidget.cpp
    src/screens/dashboard/widgets/VideoPlayerWidget.cpp
    src/screens/dashboard/widgets/WebScraperWidget.cpp
    src/screens/dashboard/widgets/GeopoliticsEventsWidget.cpp
    src/screens/dashboard/widgets/MaritimeVesselsWidget.cpp
    src/screens/dashboard/widgets/NotesWidget.cpp
    src/screens/dashboard/widgets/ConnectionHealthWidget.cpp
    src/screens/dashboard/widgets/ScanAlertsWidget.cpp
    src/screens/dashboard/widgets/AutomationRunsWidget.cpp
    src/screens/dashboard/widgets/MacroSeriesWidget.cpp
    src/screens/dashboard/widgets/AiQuickAskWidget.cpp
    src/screens/dashboard/widgets/OptionsSnapshotWidget.cpp
    src/screens/dashboard/widgets/FiiDiiFlowsWidget.cpp
    src/screens/dashboard/widgets/KalshiPricesWidget.cpp
    # ReportBuilderScreen split; see header.
    src/screens/report_builder/ReportBuilderScreen.cpp
    src/screens/report_builder/ReportBuilderScreen_Components.cpp
    src/screens/report_builder/ReportBuilderScreen_Dialogs.cpp
    src/screens/report_builder/ComponentToolbar.cpp
    src/screens/report_builder/DocumentCanvas.cpp
    src/screens/report_builder/PropertiesPanel.cpp
    src/screens/report_builder/ReportRenderer.cpp
    src/screens/report_builder/ReportExportJob.cpp
    src/screens/report_builder/ReportLibraryPage.cpp
    src/screens/report_builder/ReportBuilderScreen_Tools.cpp
    src/screens/report_builder/ReportChartObject.cpp
    src/screens/report_builder/ReportNumberStyle.cpp
    src/screens/report_builder/ReportAiPanel.cpp
    src/screens/news/NewsScreen.cpp
    src/screens/news/NewsAnalyticsPanel.cpp
    src/screens/news/NewsReactionView.cpp
    src/screens/news/NewsCommandBar.cpp
    src/screens/news/NewsSidePanel.cpp
    src/screens/news/NewsFeedPanel.cpp
    src/screens/news/NewsFeedModel.cpp
    src/screens/news/NewsFeedDelegate.cpp
    src/screens/news/NewsDetailPanel.cpp
    src/screens/news/NewsTickerStrip.cpp
    src/screens/news/dialogs/RssFeedManagerDialog.cpp
    src/screens/news/dialogs/RssFeedEditDialog.cpp
    # CryptoTradingScreen split; see header comment.
    src/screens/crypto_trading/CryptoTradingScreen.cpp
    src/screens/crypto_trading/CryptoTradingScreen_Handlers.cpp
    src/screens/crypto_trading/CryptoTradingScreen_Refresh.cpp
    src/screens/crypto_trading/CryptoTradingScreen_AsyncFetch.cpp
    src/screens/crypto_trading/CryptoTickerBar.cpp
    src/screens/crypto_trading/CryptoWatchlist.cpp
    src/screens/crypto_trading/CryptoChart.cpp
    src/screens/crypto_trading/CryptoOrderEntry.cpp
    src/screens/crypto_trading/CryptoOrderBook.cpp
    src/screens/crypto_trading/CryptoBottomPanel.cpp
    src/screens/crypto_trading/CryptoCredentials.cpp
    src/screens/crypto_trading/CryptoTimeSales.cpp
    src/screens/crypto_trading/CryptoDepthChart.cpp
    src/screens/crypto_trading/CryptoFlowPanel.cpp
    src/screens/crypto_trading/CryptoPerpetualsPanel.cpp
    # EquityTradingScreen split; see header comment.
    src/screens/equity_trading/EquityTradingScreen.cpp
    src/screens/equity_trading/EquityTradingScreen_Paper.cpp
    src/screens/equity_trading/EquityTradingScreen_ChartOrders.cpp
    src/screens/equity_trading/EquitySymbolBox.cpp
    src/screens/equity_trading/EquityQuoteSnapshot.cpp
    src/screens/equity_trading/EquityTradingScreen_Streams.cpp
    src/screens/equity_trading/EquityTradingScreen_Handlers.cpp
    src/screens/equity_trading/EquityTradingScreen_Watchlists.cpp
    src/screens/equity_trading/EquityTradingScreen_Holdings.cpp
    src/screens/equity_trading/EquityTickerBar.cpp
    src/screens/equity_trading/EquityWatchlist.cpp
    src/screens/equity_trading/EquityChart.cpp
    src/screens/equity_trading/EquityChartPanel.cpp
    src/screens/equity_trading/EquityOrderEntry.cpp
    src/screens/equity_trading/EquityOrderBook.cpp
    src/screens/equity_trading/EquityBottomPanel.cpp
    src/screens/equity_trading/EquityPublicFeed.cpp
    src/screens/equity_trading/EquityWorkspace.cpp
    src/screens/equity_trading/EquityCommandBar.cpp
    src/screens/equity_trading/EquityStyle.cpp
    src/screens/common/PaperBlotterPanel.cpp
    src/screens/common/RecoveryDialog.cpp
    src/screens/common/RecoveryStore.cpp
    src/screens/common/SeriesContextPanel.cpp
    src/screens/common/TableProfileView.cpp
    src/screens/common/SeriesInsightView.cpp
    src/screens/common/SeriesLinksPanel.cpp
    src/screens/common/PeerComparisonPanel.cpp
    src/screens/common/MoveCheckStrip.cpp
    src/screens/equity_trading/AccountManagementDialog.cpp
    src/screens/equity_trading/BroadcastOrderDialog.cpp
    src/screens/equity_trading/BasketOrdersDialog.cpp
    src/screens/equity_trading/ModifyOrderDialog.cpp
    src/screens/equity_trading/ProtectPositionDialog.cpp
    src/screens/equity_trading/TriggerOrderDialog.cpp
    src/screens/equity_trading/TriggerOrdersPanel.cpp
    src/screens/equity_trading/OrderConfirmDialog.cpp
    src/screens/equity_trading/PortfolioReplicationDialog.cpp
    src/screens/portfolio_monitor/PortfolioMonitorScreen.cpp
    src/screens/trade_journal/JournalKit.cpp
    src/screens/trade_journal/JournalTradesView.cpp
    src/screens/trade_journal/JournalCharts.cpp
    src/screens/trade_journal/JournalDialogs.cpp
    src/screens/trade_journal/TradeJournalScreen.cpp
    # Feed monitor (reusable across screens)
    src/screens/common/feeds/FeedCardView.cpp
    src/screens/common/feeds/FeedTableView.cpp
    src/screens/common/feeds/FeedView.cpp
    src/screens/common/feeds/FloatingFeedWindow.cpp
    src/screens/common/feeds/FeedConfigDialog.cpp
    src/screens/common/feeds/FeedPanel.cpp
    # Action Center — pending-orders popover + status-bar badge (queued approvals).
    src/screens/action_center/PendingOrdersPanel.cpp
    src/screens/action_center/PendingOrdersBadge.cpp
    # Data Sources workspace (three panes); see DataSourcesScreen.h.
    src/screens/data_sources/DataSourcesScreen.cpp
    src/screens/data_sources/DataSourcesModels.cpp
    src/screens/data_sources/DataWorkspace.cpp
    src/screens/data_sources/ConnectionForm.cpp
    src/screens/data_sources/ConnectionDetailView.cpp
    src/screens/data_sources/CatalogConnectorView.cpp
    src/screens/data_sources/ConnectorParamForm.cpp
    src/screens/data_sources/DataSourcesHelpers.cpp
    src/screens/data_sources/ImportExportConnections.cpp
    src/screens/data_sources/ConnectorRegistry.cpp
    src/screens/data_sources/connectors/RelationalDatabases.cpp
    src/screens/data_sources/connectors/NoSqlDatabases.cpp
    src/screens/data_sources/connectors/TimeSeriesDatabases.cpp
    src/screens/data_sources/connectors/FileSources.cpp
    src/screens/data_sources/connectors/ApiStreaming.cpp
    src/screens/data_sources/connectors/CloudStorage.cpp
    src/screens/data_sources/connectors/MarketData.cpp
    src/screens/data_sources/connectors/SearchWarehouse.cpp
    src/screens/data_sources/connectors/AlternativeData.cpp
    src/screens/data_sources/connectors/OpenBanking.cpp
    src/screens/notes/NotesScreen.cpp
    src/screens/notes/NotesScreen_Data.cpp
    src/screens/notes/NotesScreen_Actions.cpp
    src/screens/notes/NotesStore.cpp
    src/screens/notes/NotesModels.cpp
    src/screens/notes/NotesEditor.cpp
    src/screens/notes/NotesCardPainter.cpp
    src/screens/notes/NotesBoardModel.cpp
    src/screens/notes/NotesBoardView.cpp
    src/screens/notes/NotesWallView.cpp
    src/screens/notes/NotesDetailPane.cpp
    src/screens/watchlist/WatchlistScreen.cpp
    src/screens/watchlist/WatchlistColumns.cpp
    src/screens/watchlist/WatchlistModel.cpp
    src/screens/watchlist/WatchlistView.cpp
    src/screens/watchlist/WatchlistDetailPane.cpp
    src/screens/watchlist/WatchlistAnalyticsViews.cpp
    src/screens/watchlist/WatchlistInsightsView.cpp
    src/screens/watchlist/WatchlistAlertDialog.cpp
    src/screens/watchlist/WatchlistImportExport.cpp
    src/screens/watchlist/WatchlistScreen_Data.cpp
    src/screens/watchlist/WatchlistScreen_Actions.cpp
    src/screens/watchlist/WatchlistColumnPrefs.cpp
    src/screens/surface_analytics/SurfaceDemoData.cpp
    src/screens/surface_analytics/SurfaceCsvImporter.cpp
    src/screens/surface_analytics/Surface3DWidget.cpp
    src/screens/surface_analytics/SurfaceTableWidget.cpp
    src/screens/surface_analytics/SurfaceLineWidget.cpp
    src/screens/surface_analytics/SurfaceReading.cpp
    src/screens/surface_analytics/SurfaceGridPanel.cpp
    src/screens/surface_analytics/SurfaceBasketPanel.cpp
    src/screens/surface_analytics/SurfaceReadView.cpp
    src/screens/surface_analytics/SurfaceControlPanel.cpp
    src/screens/surface_analytics/SurfaceDataInspector.cpp
    # SurfaceAnalyticsScreen is split; see SurfaceAnalyticsScreen.cpp header.
    src/screens/surface_analytics/SurfaceAnalyticsScreen.cpp
    src/screens/surface_analytics/SurfaceAnalyticsScreen_Layout.cpp
    src/screens/surface_analytics/SurfaceAnalyticsScreen_Views.cpp
    src/screens/surface_analytics/SurfaceAnalyticsScreen_Handlers.cpp
    src/screens/surface_analytics/SurfaceAnalyticsScreen_Providers.cpp
    src/screens/dbnomics/DBnomicsDataTable.cpp
    src/screens/dbnomics/DBnomicsChartWidget.cpp
    src/screens/dbnomics/DBnomicsSelectionPanel.cpp
    src/screens/dbnomics/DBnomicsScreen.cpp

    # Code Editor (Fincept Notebook) — partial-class split: see header comment.
    src/screens/code_editor/CodeEditorScreen.cpp
    src/screens/code_editor/CodeEditorScreen_Cells.cpp
    src/screens/code_editor/CodeEditorScreen_Navigator.cpp
    src/screens/code_editor/CodeEditorScreen_Library.cpp
    src/screens/code_editor/NotebookDocument.cpp
    src/screens/code_editor/NotebookOutputs.cpp
    src/screens/code_editor/NotebookCommandBar.cpp
    src/screens/code_editor/NotebookInspector.cpp

    # Excel Spreadsheet
    src/screens/excel/ExcelScreen.cpp
    src/screens/excel/ExcelScreen_Files.cpp
    src/screens/excel/SpreadsheetWidget.cpp
    src/screens/excel/FormulaEngine.cpp
    src/screens/excel/CsvText.cpp
    src/screens/excel/SafeFileWrite.cpp
    src/screens/excel/SheetRecovery.cpp
    src/screens/excel/SpreadsheetFile.cpp
    src/screens/excel/XlsxFormat.cpp
    src/screens/excel/XlsxFormula.cpp
    src/screens/excel/XlsxPatch.cpp
    src/screens/excel/XlsxReader.cpp
    src/screens/excel/XlsxSheetXml.cpp
    src/screens/excel/XlsxXml.cpp
    src/screens/excel/XlsxZip.cpp

    # Government Data
    src/screens/gov_data/GovDataScreen.cpp
    src/screens/gov_data/GovDataProviderPanel.cpp
    src/screens/gov_data/GovDataShape.cpp
    src/screens/gov_data/GovTableModel.cpp
    src/screens/gov_data/GovDataTreasuryPanel.cpp
    src/screens/gov_data/GovDataCongressPanel.cpp
    src/screens/gov_data/GovDataFrancePanel.cpp
    src/screens/gov_data/GovDataHKPanel.cpp
    src/screens/gov_data/GovDataUKPanel.cpp
    src/screens/gov_data/GovDataAustraliaPanel.cpp

    # Derivatives Pricing
    src/screens/derivatives/DerivativesScreen.cpp
    src/screens/derivatives/DerivCommon.cpp
    src/screens/derivatives/DerivPricerPage.cpp
    src/screens/derivatives/DerivPricerCompute.cpp
    src/screens/derivatives/DerivChainModel.cpp
    src/screens/derivatives/DerivChainPage.cpp
    src/screens/derivatives/DerivDensityChart.cpp
    src/screens/derivatives/DerivOddsPanel.cpp
    src/screens/derivatives/DerivStrategyPage.cpp
    src/screens/derivatives/DerivScenarioPage.cpp
    src/screens/derivatives/DerivStressPanel.cpp
    src/screens/derivatives/DerivCurvesPage.cpp
    src/screens/derivatives/DerivCreditPage.cpp
    src/screens/derivatives/DerivBookPage.cpp
    # Header-only Q_OBJECT class (signals, no .cpp): listed so AUTOMOC runs moc on it.
    src/screens/derivatives/DerivContext.h

    # F&O / Options (Sensibull-style tab)
    src/screens/fno/FnoScreen.cpp
    src/screens/fno/FnoHeaderBar.cpp
    src/screens/fno/OptionChainModel.cpp
    src/screens/fno/OptionChainTable.cpp
    src/screens/fno/ChainSubTab.cpp
    src/screens/fno/BuilderSubTab.cpp
    src/screens/fno/BuilderAnalyticsRibbon.cpp
    src/screens/fno/TemplatePickerPanel.cpp
    src/screens/fno/LegEditorTable.cpp
    src/screens/fno/PayoffChartWidget.cpp
    src/screens/fno/PayoffStripWidget.cpp
    src/screens/fno/TemplateToolbar.cpp
    src/screens/fno/OrderConfirmDialog.cpp
    src/screens/fno/StrategyOrderFlow.cpp
    src/screens/fno/OISubTab.cpp
    src/screens/fno/VolatilitySubTab.cpp
    src/screens/fno/MultiStrikeOIChart.cpp
    src/screens/fno/MaxPainChart.cpp
    src/screens/fno/OIBuildupTable.cpp
    src/screens/fno/IntradayOIChart.cpp
    src/screens/fno/FiiDiiSubTab.cpp
    src/screens/fno/FiiDiiChart.cpp
    src/screens/fno/MultiStraddleSubTab.cpp
    src/screens/fno/MultiStraddleChart.cpp
    src/screens/fno/ScreenerSubTab.cpp

    # AkShare Data Explorer
    src/screens/akshare/AkShareScreen.cpp

    # Asia Markets
    src/screens/asia_markets/AsiaMarketsScreen.cpp
    src/screens/asia_markets/AsiaAnalysisPage.cpp
    src/screens/asia_markets/AsiaDatedSeries.cpp
    src/screens/asia_markets/AsiaSnapshotPanel.cpp

    # Geopolitics
    src/screens/geopolitics/GeopoliticsScreen.cpp
    src/screens/geopolitics/ConflictMonitorPanel.cpp
    src/screens/geopolitics/GeoBriefingPanel.cpp
    src/screens/geopolitics/HDXDataPanel.cpp
    src/screens/geopolitics/RelationshipPanel.cpp
    src/screens/geopolitics/TradeAnalysisPanel.cpp

    # Maritime Intelligence — partial-class split; see header.
    src/screens/maritime/MaritimeScreen.cpp
    src/screens/maritime/MaritimeScreen_Layout.cpp
    src/screens/maritime/MaritimeScreen_Handlers.cpp

    # AI Quant Lab
    src/screens/ai_quant_lab/AIQuantLabScreen.cpp
    src/screens/ai_quant_lab/QuantModulePanel.cpp
    src/screens/ai_quant_lab/QuantModulePanel_Results.cpp
    src/screens/ai_quant_lab/QuantModulePanel_GS.cpp
    src/screens/ai_quant_lab/QuantModulePanel_Functime.cpp
    src/screens/ai_quant_lab/QuantModulePanel_Statsmodels.cpp
    src/screens/ai_quant_lab/QuantModulePanel_Fortitudo.cpp
    src/screens/ai_quant_lab/QuantModulePanel_Gluonts.cpp
    src/screens/ai_quant_lab/QuantModulePanel_CFA.cpp
    src/screens/ai_quant_lab/QuantModulePanel_CFA_Display.cpp
    src/screens/ai_quant_lab/QuantModulePanel_Backtesting.cpp
    src/screens/ai_quant_lab/QuantModulePanel_RL.cpp
    src/screens/ai_quant_lab/QuantModulePanel_DeepAgent.cpp
    src/screens/ai_quant_lab/QuantModulePanel_QuantReporting.cpp
    src/screens/ai_quant_lab/QuantModulePanel_AdvancedDisplays.cpp
    src/screens/ai_quant_lab/QuantModulePanel_AdvancedDisplays_Models.cpp
    src/screens/ai_quant_lab/QuantModulePanel_AdvancedDisplays_Factors.cpp
    src/screens/ai_quant_lab/QuantModulePanel_AIMLDisplays.cpp
    src/screens/ai_quant_lab/QuantModulePanel_CoreDisplays.cpp
    src/screens/ai_quant_lab/SignalChurnView.cpp
    src/screens/ai_quant_lab/ViewShiftView.cpp
    src/screens/ai_quant_lab/QuantModulePanel_Misc.cpp
    src/screens/ai_quant_lab/QuantModulePanel_HFT.cpp
    src/screens/ai_quant_lab/QuantModulePanel_LiveLearning.cpp
    src/screens/ai_quant_lab/QuantModulePanel_AutoLoad.cpp
    src/screens/ai_quant_lab/QuantModulePanel_Series.cpp
    src/screens/ai_quant_lab/QuantModulePanel_SeriesOwn.cpp
    src/screens/ai_quant_lab/QuantModulePanel_Export.cpp

    # Backtesting (shell + one file per sub-tab; see the BacktestingScreen.cpp header comment).
    src/screens/backtesting/BacktestingScreen.cpp
    src/screens/backtesting/BacktestResultData.cpp
    src/screens/backtesting/BacktestCharts.cpp
    src/screens/backtesting/BtTabKit.cpp
    src/screens/backtesting/BtRunController.cpp
    src/screens/backtesting/BtSetupPanel.cpp
    src/screens/backtesting/BtAnalysisTabs.cpp
    src/screens/backtesting/BtOverviewView.cpp
    src/screens/backtesting/BtPerformanceView.cpp
    src/screens/backtesting/BtRiskView.cpp
    src/screens/backtesting/BtTradesView.cpp
    src/screens/backtesting/BtExposureView.cpp
    src/screens/backtesting/BtCostsView.cpp
    src/screens/backtesting/BtAssumptionsView.cpp
    src/screens/backtesting/BtOptimizeView.cpp
    src/screens/backtesting/BtWalkForwardView.cpp
    src/screens/backtesting/BtMonteCarloView.cpp
    src/screens/backtesting/BtCompareView.cpp
    src/screens/backtesting/BtLuckView.cpp
    src/screens/backtesting/BtRunSetView.cpp
    src/screens/backtesting/BtRunsTab.cpp
    src/screens/backtesting/BtCompareTab.cpp
    src/screens/backtesting/BtResearchTab.cpp
    # Header-only Q_OBJECT declarations (their classes are defined in the .cpp files above):
    # listed so AUTOMOC runs moc on them.
    src/screens/backtesting/BtRunViews.h
    src/screens/backtesting/BtAnalysisViews.h
    src/screens/backtesting/BtWorkbenchTabs.h

    # Algo Trading
    src/screens/algo_trading/AlgoTradingScreen.cpp
    src/screens/algo_trading/StrategyBuilderPanel.cpp
    src/screens/algo_trading/StrategyListPanel.cpp
    src/screens/algo_trading/ScannerPanel.cpp
    src/screens/algo_trading/UniverseScannerPanel.cpp
    src/screens/algo_trading/AlertsPanel.cpp
    src/screens/algo_trading/DeploymentDashboard.cpp
    src/screens/algo_trading/DeploymentLogDialog.cpp
    src/screens/algo_trading/StrategyOptimizeDialog.cpp
    src/screens/algo_trading/AlgoDeployDialog.cpp
    src/screens/algo_trading/AlgoTabKit.cpp
    src/screens/algo_trading/AlertsView.cpp
    src/screens/algo_trading/DeploymentsView.cpp
    src/screens/algo_trading/DeploymentCheckPanel.cpp
    src/screens/algo_trading/StrategyLibraryView.cpp
    src/screens/algo_trading/ScannerView.cpp
    src/screens/algo_trading/UniverseView.cpp

    # Data Mapping (partial-class split; see DataMappingScreen.cpp header).
    src/screens/data_mapping/DataMappingScreen.cpp
    src/screens/data_mapping/MappingModels.cpp

    # Economics
    src/screens/economics/EconomicsScreen.cpp
    src/screens/economics/panels/EconComparable.cpp
    src/screens/economics/panels/CurveMovesPanel.cpp
    src/screens/economics/panels/EconPanelBase.cpp
    src/screens/economics/panels/EconTableAnalysis.cpp
    src/screens/economics/panels/WorldBankPanel.cpp
    src/screens/economics/panels/ImfPanel.cpp
    src/screens/economics/panels/FredPanel.cpp
    src/screens/economics/panels/FredAnalyticsPanel.cpp
    src/screens/economics/panels/OecdPanel.cpp
    src/screens/economics/panels/EcbPanel.cpp
    src/screens/economics/panels/EurostatPanel.cpp
    src/screens/economics/panels/BlsPanel.cpp
    src/screens/economics/panels/CensusPanel.cpp
    src/screens/economics/panels/EconDbPanel.cpp
    src/screens/economics/panels/TradingEconomicsPanel.cpp
    src/screens/economics/panels/EconomicCalendarPanel.cpp
    src/screens/economics/panels/BcbPanel.cpp
    src/screens/economics/panels/AkShareChinaPanel.cpp
    src/screens/economics/panels/CountryPanel.cpp
    src/screens/economics/panels/OnsPanel.cpp
    src/screens/economics/panels/GlobalCentralBanksPanel.cpp
    src/screens/economics/panels/FederalReservePanel.cpp
    src/screens/economics/panels/FiscalDataPanel.cpp
    src/screens/economics/panels/NberPanel.cpp
    src/screens/economics/panels/OwIdPanel.cpp
    src/screens/economics/panels/StatCanPanel.cpp
    src/screens/economics/panels/IlostatPanel.cpp
    src/screens/economics/panels/UnComtradePanel.cpp
    src/screens/economics/panels/WorldBankHealthPanel.cpp
    src/screens/economics/panels/BisPanel.cpp
    src/screens/economics/panels/AdbPanel.cpp
    src/screens/economics/panels/CftcPanel.cpp
    src/screens/economics/panels/EiaPanel.cpp
    src/screens/economics/panels/WtoPanel.cpp
    src/screens/economics/panels/UnescoPanel.cpp
    src/screens/economics/panels/BeaPanel.cpp
    src/screens/economics/panels/FinceptMacroPanel.cpp
    src/screens/economics/panels/MarketModelsPanel.cpp

    # Polymarket / Prediction Markets
    src/screens/polymarket/PolymarketScreen.cpp
    src/screens/polymarket/PolymarketCommandBar.cpp
    src/screens/polymarket/PolymarketMarketCard.cpp
    src/screens/polymarket/PolymarketBrowsePanel.cpp
    src/screens/polymarket/PolymarketDetailPanel.cpp
    src/screens/polymarket/PolymarketOrderBook.cpp
    src/screens/polymarket/PolymarketPriceChart.cpp
    src/screens/polymarket/PolymarketLeaderboard.cpp
    src/screens/polymarket/PolymarketActivityFeed.cpp
    src/screens/polymarket/PolymarketEdgePanel.cpp
    src/screens/polymarket/PolymarketOfferChart.cpp
    src/screens/polymarket/PolymarketStatusBar.cpp
    src/screens/polymarket/PredictionAccountDialog.cpp
    src/screens/polymarket/ExchangePresentation.cpp
    src/screens/polymarket/PolymarketOrderBlotter.cpp

    # Alpha Arena
    src/screens/alpha_arena/AlphaArenaScreen.cpp
    src/screens/alpha_arena/EquityCurveWidget.cpp
    src/screens/alpha_arena/LeaderboardCards.cpp
    src/screens/alpha_arena/ArenaTabs.cpp
    src/screens/alpha_arena/ArenaEvidencePanel.cpp
    src/screens/alpha_arena/NewCompetitionWizard.cpp
    src/screens/alpha_arena/panels/LiveModeGateDialog.cpp

    # Alternative Investments — partial-class split; see header.
    src/screens/alt_investments/AltInvestmentsScreen.cpp
    src/screens/alt_investments/AltInvestmentsScreen_Layout.cpp
    src/screens/alt_investments/AltInvestmentsScreen_Forms.cpp
    src/screens/alt_investments/AltInvestmentsScreen_Analysis.cpp
    src/screens/alt_investments/AltInvestmentsScreen_Live.cpp
    src/screens/alt_investments/AltWorkbenchKit.cpp
    src/screens/alt_investments/AltPrivateMarketsPanel.cpp
    src/screens/alt_investments/AltRealEstatePanel.cpp
    src/screens/alt_investments/AltInsightViews.cpp
    src/screens/alt_investments/AltFundAnalyticsPanel.cpp
    src/screens/alt_investments/AltAllocationPanel.cpp
    src/screens/alt_investments/AltDueDiligencePanel.cpp

    # MCP Servers — partial-class split; see header.
    src/screens/mcp_servers/McpServersScreen.cpp
    src/screens/mcp_servers/McpServersScreen_Layout.cpp
    src/screens/mcp_servers/McpServersScreen_Actions.cpp

    # Agent runs of the AGENTS screen (agent_config; the Agent Workbench was merged
    # into it — "agent_workbench" is a screen alias). HarnessRunOptionsWidget /
    # HarnessListWidget are shared with Settings › AI Agents.
    src/screens/agent_config/AgentRunComposer.cpp
    src/screens/agent_config/AgentRunPanel.cpp
    src/screens/agent_config/AgentTranscriptView.cpp
    src/screens/agent_config/AgentRunsPanel.cpp
    src/screens/agent_config/AgentRunCostsView.cpp
    src/screens/agent_config/AgentSchedulesPanel.cpp
    src/screens/agent_config/AgentPromptTemplates.cpp
    src/screens/agent_config/AgentRunCommon.cpp
    src/screens/agent_config/AgentRunFilesView.cpp
    src/screens/agent_config/HarnessRunOptionsWidget.cpp
    src/screens/agent_config/HarnessListWidget.cpp

    # QuantLib Suite — endpoint catalogs split out; see header comment.
    src/screens/quantlib/QuantLibScreen.cpp
    src/screens/quantlib/QuantLibScreen_Market.cpp
    src/screens/quantlib/QuantLibScreen_Data.cpp
    src/screens/quantlib/QuantLibParamForm.cpp
    src/screens/quantlib/QuantLibResultView.cpp
    src/screens/quantlib/QuantLibGuide.cpp

    # M&A Analytics
    src/screens/ma_analytics/MAAnalyticsScreen.cpp
    src/screens/ma_analytics/MAModulePanel.cpp
    src/screens/ma_analytics/MAValuationPanel.cpp
    src/screens/ma_analytics/MAMergerPanel.cpp
    src/screens/ma_analytics/MADealsPanel.cpp
    src/screens/ma_analytics/MAStartupPanel.cpp
    src/screens/ma_analytics/MAFairnessPanel.cpp
    src/screens/ma_analytics/MAIndustryPanel.cpp
    src/screens/ma_analytics/MAAdvancedPanel.cpp
    src/screens/ma_analytics/MAComparisonPanel.cpp
    src/screens/ma_analytics/MaDealsModel.cpp
    src/screens/ma_analytics/MaDealsWorkspace.cpp
    src/screens/ma_analytics/MaDealInsightViews.cpp
    src/screens/ma_analytics/MaDealGrid.cpp
    src/screens/ma_analytics/MaFootballField.cpp
    src/screens/ma_analytics/MaFootballFieldTab.cpp
    src/screens/ma_analytics/MaResultExport.cpp
    src/screens/ma_analytics/MaResultFormat.cpp
    src/screens/ma_analytics/MaCompanyPrefill.cpp
    src/screens/ma_analytics/MaResultActions.cpp
    src/screens/ma_analytics/MaSensitivityWidgets.cpp
    src/screens/ma_analytics/MaCases.cpp

    # Equity Research (7 tabs)
    src/screens/equity_research/EquityResearchScreen.cpp
    src/screens/equity_research/EquityStatementModel.cpp
    src/screens/equity_research/EquityResearchUi.cpp
    src/screens/equity_research/EquityValuationTab_Dcf.cpp
    src/screens/equity_research/EquityDividendsTab.cpp
    src/screens/equity_research/EquityEarningsTab.cpp
    src/screens/equity_research/EquityOverviewTab.cpp
    src/screens/equity_research/EquityFinancialsTab.cpp
    src/screens/equity_research/EquityFinancialsView.cpp
    src/screens/equity_research/EquityFinancialsCommon.cpp
    src/screens/equity_research/EquityFinancialsAnalytics.cpp
    src/screens/equity_research/EquityFinancialsCharts.cpp
    src/screens/equity_research/EquityFinancialsOverview.cpp
    src/screens/equity_research/EquityFinancialsStatements.cpp
    src/screens/equity_research/EquityFinancialsRatios.cpp
    src/screens/equity_research/EquityFilingsTab.cpp
    src/screens/equity_research/EquityExchangeFilings.cpp
    src/screens/equity_research/EquityFilingReader.cpp
    src/screens/equity_research/EquitySavedValuations.cpp
    src/screens/equity_research/EquityFairValuePanel.cpp
    src/screens/equity_research/EquityReportSource.cpp
    src/screens/equity_research/EquityStrengthPanel.cpp
    src/screens/equity_research/EquitySurprisePanel.cpp
    src/screens/equity_research/EquityReturnSourcesPanel.cpp
    src/screens/equity_research/EquityPriceBehaviourPanel.cpp
    src/screens/equity_research/EquityFinancialsCompare.cpp
    src/screens/equity_research/EquityStatementCompare.cpp
    src/screens/equity_research/EquityIncomeFlowPanel.cpp
    src/screens/equity_research/EquityResearchLinks.cpp
    src/screens/equity_research/EquityAnalysisTab.cpp
    src/screens/equity_research/EquityValuationTab.h
    src/screens/equity_research/EquityValuationTab.cpp
    src/screens/equity_research/EquityTechnicalsTab.cpp
    src/screens/equity_research/EquityPeersTab.cpp
    src/screens/equity_research/EquityDataTab.cpp
    src/screens/equity_research/EquityOptionsTab.cpp
    src/screens/equity_research/EquityAnalystTab.cpp
    src/screens/equity_research/EquityOwnershipTab.cpp
    src/screens/calendars/CalendarsScreen.cpp
    src/screens/calendars/CalendarPanel.cpp
    src/screens/calendars/CalendarActionBar.cpp
    src/screens/calendars/CalendarScoreboards.cpp
    src/screens/calendars/CalendarUi.cpp
    src/screens/calendars/EconWeekPanel.cpp
    src/screens/calendars/NamesCalendarPanel.cpp
    src/screens/equity_research/EquityNewsTab.cpp
    src/screens/equity_research/EquitySentimentTab.cpp

    # Portfolio — PortfolioScreen split; see header.
    src/screens/portfolio/PortfolioScreen.cpp
    src/screens/portfolio/PortfolioLedgerDialogs.cpp
    src/screens/portfolio/PortfolioScreen_Ledger.cpp
    src/screens/portfolio/views/TaxLotsView.cpp
    src/screens/portfolio/views/PortfolioDecisionsView.cpp
    src/screens/portfolio/views/PortfolioFundamentalsView.cpp
    src/screens/portfolio/views/IncomeView.cpp
    src/screens/portfolio/views/StressTestPanel.cpp
    src/screens/portfolio/views/RiskWhatIfPanel.cpp
    src/screens/portfolio/PortfolioScreen_Layout.cpp
    src/screens/portfolio/PortfolioScreen_Handlers.cpp
    src/screens/portfolio/PortfolioCommandBar.cpp
    src/screens/portfolio/PortfolioStatsRibbon.cpp
    src/screens/portfolio/PortfolioStatusBar.cpp
    src/screens/portfolio/PortfolioDialogs.cpp
    src/screens/portfolio/PortfolioHeatmap.cpp
    src/screens/portfolio/PortfolioPerfChart.cpp
    src/screens/portfolio/PortfolioSectorPanel.cpp
    src/screens/portfolio/PortfolioBlotter.cpp
    src/screens/portfolio/PortfolioTxnPanel.cpp
    src/screens/portfolio/PortfolioSparkline.cpp
    src/screens/portfolio/PortfolioOrderPanel.cpp
    src/screens/portfolio/PortfolioDetailWrapper.cpp
    src/screens/portfolio/views/AnalyticsSectorsView.cpp
    src/screens/portfolio/views/PerformanceRiskView.cpp
    src/screens/portfolio/views/RiskManagementView.cpp
    src/screens/portfolio/views/PortfolioOptimizationView.cpp
    src/screens/portfolio/views/QuantStatsView.cpp
    src/screens/portfolio/views/ReportsView.cpp
    src/screens/portfolio/views/CustomIndexView.cpp
    src/screens/portfolio/views/PlanningView.cpp
    src/screens/portfolio/views/EconomicsView.cpp
    src/screens/portfolio/PortfolioFFNView.cpp
    src/screens/portfolio/PortfolioInsightsPanel.cpp
    src/screens/agent_config/AgentConfigScreen.cpp
    src/screens/agent_config/AgentConfigScreen_Inspector.cpp
    src/screens/agent_config/AgentConfigScreen_Actions.cpp
    src/screens/agent_config/AgentRail.cpp
    src/screens/agent_config/AgentsViewPanel.cpp
    src/screens/agent_config/SystemViewPanel.cpp
    src/screens/agent_config/CreateAgentPanel.cpp
    src/screens/agent_config/CreateAgentPanel_Layout.cpp
    src/screens/agent_config/CreateAgentPanel_DataOps.cpp
    src/screens/agent_config/ToolsViewPanel.cpp
    src/screens/agent_config/AgentChatPanel.cpp
    src/screens/agent_config/TeamsViewPanel.cpp
    src/screens/agent_config/WorkflowsViewPanel.cpp
    src/screens/agent_config/PlannerViewPanel.cpp
    src/screens/agent_config/AgenticTasksPanel.cpp

    # Node Editor
    src/screens/node_editor/NodeEditorScreen.cpp
    src/screens/node_editor/canvas/NodeCanvas.cpp
    src/screens/node_editor/canvas/NodeScene.cpp
    src/screens/node_editor/canvas/NodeItem.cpp
    src/screens/node_editor/canvas/PortItem.cpp
    src/screens/node_editor/canvas/EdgeItem.cpp
    src/screens/node_editor/canvas/TempEdge.cpp
    src/screens/node_editor/canvas/MiniMap.cpp
    src/screens/node_editor/palette/NodePalette.cpp
    src/screens/node_editor/properties/NodePropertiesPanel.cpp
    src/screens/node_editor/properties/ParameterWidgets.cpp
    src/screens/node_editor/properties/ExecutionResultsPanel.cpp
    src/screens/node_editor/toolbar/NodeEditorToolbar.cpp
    src/screens/node_editor/toolbar/DeployDialog.cpp

    # Crypto Center
    src/screens/crypto_center/CryptoCenterScreen.cpp
    src/screens/crypto_center/HoldingsBar.cpp
    src/screens/crypto_center/WalletActionConfirmDialog.cpp
    src/screens/crypto_center/tabs/HomeTab.cpp
    src/screens/crypto_center/tabs/SettingsTab.cpp
    src/screens/crypto_center/tabs/TradeTab.cpp
    src/screens/crypto_center/tabs/ActivityTab.cpp
    src/screens/crypto_center/panels/SwapPanel.cpp
    src/screens/crypto_center/panels/HoldingsTable.cpp
    src/screens/crypto_center/panels/AllocationPanel.cpp
    src/screens/crypto_center/panels/TokenFlowPanel.cpp
    src/screens/crypto_center/panels/FeeDiscountPanel.cpp
    # Crypto Center — Phase 5 (buyback & burn dashboard)
    src/screens/crypto_center/tabs/RoadmapTab.cpp
    src/screens/crypto_center/panels/BuybackBurnPanel.cpp
    src/screens/crypto_center/panels/SupplyChartPanel.cpp
    src/screens/crypto_center/panels/TreasuryPanel.cpp
    src/screens/crypto_center/tabs/StakeTab.cpp
    src/screens/crypto_center/panels/ActiveLocksPanel.cpp
    src/screens/crypto_center/panels/LockPanel.cpp
    src/screens/crypto_center/panels/TierPanel.cpp
    # Crypto Center — Phase 4 (MARKETS tab — internal prediction markets)
    src/screens/crypto_center/tabs/MarketsTab.cpp
    src/screens/crypto_center/panels/MarketsListPanel.cpp
)

# App
set(APP_SOURCES
    src/app/main.cpp
    src/app/InstanceLock.cpp
    src/app/LegacyRootAdoption.cpp
    src/app/EditionRootDecision.cpp
    src/app/ScreenSmokeTest.cpp
    # WindowFrame is split across multiple files; see WindowFrame.cpp header
    # comment for the layout. All variants stay outside unity build (see
    # SKIP_UNITY_BUILD_INCLUSION block below).
    src/app/WindowFrame.cpp
    src/app/WindowFrame_Setup.cpp
    src/app/WindowFrame_Auth.cpp
    src/app/WindowFrame_Layout.cpp
    src/app/WindowFrame_Actions.cpp
    # DockScreenRouter split; see DockScreenRouter.cpp header.
    src/app/DockScreenRouter.cpp
    src/app/LeaveTerminal.cpp
    src/app/DockScreenRouter_Navigation.cpp
    src/app/DockScreenRouter_PanelOps.cpp
    src/app/DockScreenRouter_Materialize.cpp
    src/app/TerminalShell.cpp
    src/app/MonitorPickerDialog.cpp
    src/app/SecureStoreBlockedView.cpp
)

# All screen files compiled individually — they have local statics/functions that
# collide when batched, and many use QLineEdit/etc without explicit includes.
# Infrastructure layers (core, network, auth, storage, services) still benefit from unity.
set_source_files_properties(
    src/screens/about/AboutScreen.cpp
    src/screens/agent_config/AgentChatPanel.cpp
    src/screens/agent_config/AgentConfigScreen.cpp
    src/screens/agent_config/AgentConfigScreen_Inspector.cpp
    src/screens/agent_config/AgentConfigScreen_Actions.cpp
    src/screens/agent_config/AgentRail.cpp
    src/screens/agent_config/AgentsViewPanel.cpp
    src/screens/agent_config/CreateAgentPanel.cpp
    src/screens/agent_config/PlannerViewPanel.cpp
    src/screens/agent_config/SystemViewPanel.cpp
    src/screens/agent_config/TeamsViewPanel.cpp
    src/screens/agent_config/ToolsViewPanel.cpp
    src/screens/agent_config/WorkflowsViewPanel.cpp
    src/screens/agent_config/AgenticTasksPanel.cpp
    src/screens/agent_config/CreateAgentPanel_Layout.cpp
    src/screens/agent_config/CreateAgentPanel_DataOps.cpp
    src/screens/ai_chat/AiChatScreen.cpp
    src/screens/ai_chat/AiChatScreen_Layout.cpp
    src/screens/ai_chat/AiChatScreen_Sessions.cpp
    src/screens/ai_chat/AiChatScreen_Messaging.cpp
    src/screens/ai_chat/AiChatScreen_Tools.cpp
    src/screens/ai_chat/AiChatBubble.cpp
    src/screens/ai_chat/AiChatTypes.cpp
    src/screens/ai_chat/AiChatStyle.cpp
    src/screens/ai_chat/AiChatTranscript.cpp
    src/screens/ai_chat/AiChatTranscript_Blocks.cpp
    src/screens/ai_chat/AiChatSessionRail.cpp
    src/screens/ai_chat/AiChatContextRail.cpp
    src/screens/ai_chat/AiChatComposer.cpp
    src/screens/ai_chat/AiChatStartPage.cpp
    src/screens/ai_chat/ChatBubbleController.cpp
    src/screens/ai_chat/AiChatWire.cpp
    src/screens/ai_chat/AttachmentPreview.cpp
    src/screens/ai_chat/AttachmentMenu.cpp
    src/screens/ai_chat/AiChatScreen_Attachments.cpp
    src/screens/ai_quant_lab/AIQuantLabScreen.cpp
    src/screens/ai_quant_lab/QuantModulePanel.cpp
    src/screens/ai_quant_lab/QuantModulePanel_Results.cpp
    src/screens/ai_quant_lab/QuantModulePanel_GS.cpp
    src/screens/ai_quant_lab/QuantModulePanel_Functime.cpp
    src/screens/ai_quant_lab/QuantModulePanel_Statsmodels.cpp
    src/screens/ai_quant_lab/QuantModulePanel_Fortitudo.cpp
    src/screens/ai_quant_lab/QuantModulePanel_Gluonts.cpp
    src/screens/ai_quant_lab/QuantModulePanel_CFA.cpp
    src/screens/ai_quant_lab/QuantModulePanel_CFA_Display.cpp
    src/screens/ai_quant_lab/QuantModulePanel_Backtesting.cpp
    src/screens/ai_quant_lab/QuantModulePanel_RL.cpp
    src/screens/ai_quant_lab/QuantModulePanel_DeepAgent.cpp
    src/screens/ai_quant_lab/QuantModulePanel_QuantReporting.cpp
    src/screens/ai_quant_lab/QuantModulePanel_AdvancedDisplays.cpp
    src/screens/ai_quant_lab/QuantModulePanel_AdvancedDisplays_Models.cpp
    src/screens/ai_quant_lab/QuantModulePanel_AdvancedDisplays_Factors.cpp
    src/screens/ai_quant_lab/QuantModulePanel_AIMLDisplays.cpp
    src/screens/ai_quant_lab/QuantModulePanel_CoreDisplays.cpp
    src/screens/ai_quant_lab/SignalChurnView.cpp
    src/screens/ai_quant_lab/ViewShiftView.cpp
    src/screens/ai_quant_lab/QuantModulePanel_Misc.cpp
    src/screens/ai_quant_lab/QuantModulePanel_HFT.cpp
    src/screens/ai_quant_lab/QuantModulePanel_LiveLearning.cpp
    src/screens/ai_quant_lab/QuantModulePanel_AutoLoad.cpp
    src/screens/ai_quant_lab/QuantModulePanel_Series.cpp
    src/screens/ai_quant_lab/QuantModulePanel_SeriesOwn.cpp
    src/screens/ai_quant_lab/QuantModulePanel_Export.cpp
    src/screens/akshare/AkShareScreen.cpp
    src/screens/algo_trading/AlgoTradingScreen.cpp
    src/screens/algo_trading/DeploymentDashboard.cpp
    src/screens/algo_trading/DeploymentLogDialog.cpp
    src/screens/algo_trading/StrategyOptimizeDialog.cpp
    src/screens/algo_trading/ScannerPanel.cpp
    src/screens/algo_trading/UniverseScannerPanel.cpp
    src/screens/algo_trading/AlertsPanel.cpp
    src/screens/algo_trading/StrategyBuilderPanel.cpp
    src/screens/algo_trading/StrategyListPanel.cpp
    src/screens/algo_trading/AlgoDeployDialog.cpp
    src/screens/algo_trading/AlgoTabKit.cpp
    src/screens/algo_trading/AlertsView.cpp
    src/screens/algo_trading/DeploymentsView.cpp
    src/screens/algo_trading/DeploymentCheckPanel.cpp
    src/screens/algo_trading/StrategyLibraryView.cpp
    src/screens/algo_trading/ScannerView.cpp
    src/screens/algo_trading/UniverseView.cpp
    src/screens/alpha_arena/AlphaArenaScreen.cpp
    src/screens/alpha_arena/EquityCurveWidget.cpp
    src/screens/alpha_arena/LeaderboardCards.cpp
    src/screens/alpha_arena/ArenaTabs.cpp
    src/screens/alpha_arena/ArenaEvidencePanel.cpp
    src/screens/alpha_arena/NewCompetitionWizard.cpp
    src/screens/alpha_arena/panels/LiveModeGateDialog.cpp
    src/screens/alt_investments/AltInvestmentsScreen.cpp
    src/screens/alt_investments/AltInvestmentsScreen_Layout.cpp
    src/screens/alt_investments/AltInvestmentsScreen_Forms.cpp
    src/screens/alt_investments/AltInvestmentsScreen_Analysis.cpp
    src/screens/alt_investments/AltInvestmentsScreen_Live.cpp
    src/screens/alt_investments/AltWorkbenchKit.cpp
    src/screens/alt_investments/AltPrivateMarketsPanel.cpp
    src/screens/alt_investments/AltRealEstatePanel.cpp
    src/screens/alt_investments/AltInsightViews.cpp
    src/screens/alt_investments/AltFundAnalyticsPanel.cpp
    src/screens/alt_investments/AltAllocationPanel.cpp
    src/screens/alt_investments/AltDueDiligencePanel.cpp
    src/screens/asia_markets/AsiaMarketsScreen.cpp
    src/screens/asia_markets/AsiaAnalysisPage.cpp
    src/screens/asia_markets/AsiaDatedSeries.cpp
    src/screens/asia_markets/AsiaSnapshotPanel.cpp
    src/screens/auth/ForgotPasswordScreen.cpp
    src/screens/auth/LockScreen.cpp
    src/screens/auth/LoginScreen.cpp
    src/screens/auth/PricingScreen.cpp
    src/screens/auth/RegisterScreen.cpp
    src/screens/backtesting/BacktestingScreen.cpp
    src/screens/backtesting/BacktestResultData.cpp
    src/screens/backtesting/BacktestCharts.cpp
    src/screens/backtesting/BtTabKit.cpp
    src/screens/backtesting/BtRunController.cpp
    src/screens/backtesting/BtSetupPanel.cpp
    src/screens/backtesting/BtAnalysisTabs.cpp
    src/screens/backtesting/BtOverviewView.cpp
    src/screens/backtesting/BtPerformanceView.cpp
    src/screens/backtesting/BtRiskView.cpp
    src/screens/backtesting/BtTradesView.cpp
    src/screens/backtesting/BtExposureView.cpp
    src/screens/backtesting/BtCostsView.cpp
    src/screens/backtesting/BtAssumptionsView.cpp
    src/screens/backtesting/BtOptimizeView.cpp
    src/screens/backtesting/BtWalkForwardView.cpp
    src/screens/backtesting/BtMonteCarloView.cpp
    src/screens/backtesting/BtCompareView.cpp
    src/screens/backtesting/BtLuckView.cpp
    src/screens/backtesting/BtRunSetView.cpp
    src/screens/backtesting/BtRunsTab.cpp
    src/screens/backtesting/BtCompareTab.cpp
    src/screens/backtesting/BtResearchTab.cpp
    src/screens/code_editor/CodeEditorScreen.cpp
    src/screens/code_editor/CodeEditorScreen_Cells.cpp
    src/screens/code_editor/CodeEditorScreen_Navigator.cpp
    src/screens/code_editor/CodeEditorScreen_Library.cpp
    src/screens/code_editor/NotebookDocument.cpp
    src/screens/code_editor/NotebookOutputs.cpp
    src/screens/code_editor/NotebookCommandBar.cpp
    src/screens/code_editor/NotebookInspector.cpp
    src/services/notebooks/NotebookLibraryService.cpp
    src/services/notebooks/NotebookKernel.cpp
    # Added 2026-10: kept out of unity batches so adding them does not
    # re-batch (and possibly collide) every later service file.
    src/services/connectivity/ConnectivityService.cpp
    src/services/connectivity/NetworkMonitor.cpp
    src/services/connectivity/ProxyService.cpp
    src/services/web_scrape/WebScrapeService.cpp
    src/screens/crypto_trading/CryptoBottomPanel.cpp
    src/screens/crypto_trading/CryptoChart.cpp
    src/screens/crypto_trading/CryptoCredentials.cpp
    src/screens/crypto_trading/CryptoOrderBook.cpp
    src/screens/crypto_trading/CryptoOrderEntry.cpp
    src/screens/crypto_trading/CryptoTickerBar.cpp
    src/screens/crypto_trading/CryptoTimeSales.cpp
    src/screens/crypto_trading/CryptoTradingScreen.cpp
    src/screens/crypto_trading/CryptoTradingScreen_Handlers.cpp
    src/screens/crypto_trading/CryptoTradingScreen_Refresh.cpp
    src/screens/crypto_trading/CryptoTradingScreen_AsyncFetch.cpp
    src/screens/crypto_trading/CryptoWatchlist.cpp
    src/screens/crypto_trading/CryptoDepthChart.cpp
    src/screens/crypto_trading/CryptoFlowPanel.cpp
    src/screens/crypto_trading/CryptoPerpetualsPanel.cpp
    # EquityTradingScreen split; see header comment.
    src/screens/equity_trading/EquityTradingScreen.cpp
    src/screens/equity_trading/EquityTradingScreen_Paper.cpp
    src/screens/equity_trading/EquityTradingScreen_ChartOrders.cpp
    src/screens/equity_trading/EquitySymbolBox.cpp
    src/screens/equity_trading/EquityQuoteSnapshot.cpp
    src/screens/equity_trading/EquityTradingScreen_Streams.cpp
    src/screens/equity_trading/EquityTradingScreen_Handlers.cpp
    src/screens/equity_trading/EquityTradingScreen_Watchlists.cpp
    src/screens/equity_trading/EquityTradingScreen_Holdings.cpp
    src/screens/equity_trading/EquityTickerBar.cpp
    src/screens/equity_trading/EquityWatchlist.cpp
    src/screens/equity_trading/EquityChart.cpp
    src/screens/equity_trading/EquityChartPanel.cpp
    src/screens/equity_trading/EquityOrderEntry.cpp
    src/screens/equity_trading/EquityOrderBook.cpp
    src/screens/equity_trading/EquityBottomPanel.cpp
    src/screens/equity_trading/EquityPublicFeed.cpp
    src/screens/equity_trading/EquityWorkspace.cpp
    src/screens/equity_trading/EquityCommandBar.cpp
    src/screens/equity_trading/EquityStyle.cpp
    src/screens/common/PaperBlotterPanel.cpp
    src/screens/common/RecoveryDialog.cpp
    src/screens/common/RecoveryStore.cpp
    src/screens/common/SeriesContextPanel.cpp
    src/screens/common/TableProfileView.cpp
    src/screens/common/SeriesInsightView.cpp
    src/screens/common/SeriesLinksPanel.cpp
    src/screens/common/PeerComparisonPanel.cpp
    src/screens/common/MoveCheckStrip.cpp
    src/screens/equity_trading/AccountManagementDialog.cpp
    src/screens/equity_trading/BroadcastOrderDialog.cpp
    src/screens/equity_trading/BasketOrdersDialog.cpp
    src/screens/equity_trading/ModifyOrderDialog.cpp
    src/screens/equity_trading/ProtectPositionDialog.cpp
    src/screens/equity_trading/TriggerOrderDialog.cpp
    src/screens/equity_trading/TriggerOrdersPanel.cpp
    src/screens/equity_trading/OrderConfirmDialog.cpp
    src/screens/equity_trading/PortfolioReplicationDialog.cpp
    src/screens/portfolio_monitor/PortfolioMonitorScreen.cpp
    src/screens/trade_journal/JournalKit.cpp
    src/screens/trade_journal/JournalTradesView.cpp
    src/screens/trade_journal/JournalCharts.cpp
    src/screens/trade_journal/JournalDialogs.cpp
    src/screens/trade_journal/TradeJournalScreen.cpp
    # Feed monitor (reusable across screens)
    src/screens/common/feeds/FeedCardView.cpp
    src/screens/common/feeds/FeedTableView.cpp
    src/screens/common/feeds/FeedView.cpp
    src/screens/common/feeds/FloatingFeedWindow.cpp
    src/screens/common/feeds/FeedConfigDialog.cpp
    src/screens/common/feeds/FeedPanel.cpp
    # Action Center — pending-orders popover + status-bar badge (queued approvals).
    src/screens/action_center/PendingOrdersPanel.cpp
    src/screens/action_center/PendingOrdersBadge.cpp
    # Data Sources workspace (three panes); see DataSourcesScreen.h.
    src/screens/data_sources/DataSourcesScreen.cpp
    src/screens/data_sources/DataSourcesModels.cpp
    src/screens/data_sources/DataWorkspace.cpp
    src/screens/data_sources/ConnectionForm.cpp
    src/screens/data_sources/ConnectionDetailView.cpp
    src/screens/data_sources/CatalogConnectorView.cpp
    src/screens/data_sources/ConnectorParamForm.cpp
    src/screens/data_sources/DataSourcesHelpers.cpp
    src/screens/data_sources/ImportExportConnections.cpp
    src/screens/data_sources/ConnectorRegistry.cpp
    src/screens/data_sources/connectors/RelationalDatabases.cpp
    src/screens/data_sources/connectors/NoSqlDatabases.cpp
    src/screens/data_sources/connectors/TimeSeriesDatabases.cpp
    src/screens/data_sources/connectors/FileSources.cpp
    src/screens/data_sources/connectors/ApiStreaming.cpp
    src/screens/data_sources/connectors/CloudStorage.cpp
    src/screens/data_sources/connectors/MarketData.cpp
    src/screens/data_sources/connectors/SearchWarehouse.cpp
    src/screens/data_sources/connectors/AlternativeData.cpp
    src/screens/data_sources/connectors/OpenBanking.cpp
    src/screens/dashboard/DashboardScreen.cpp
    src/screens/dashboard/DashboardStatusBar.cpp
    src/screens/dashboard/DashboardToolBar.cpp
    src/screens/dashboard/MarketPulsePanel.cpp
    src/screens/dashboard/TickerBar.cpp
    src/screens/dashboard/canvas/AddWidgetDialog.cpp
    src/screens/dashboard/canvas/DashboardCanvas.cpp
    src/screens/dashboard/canvas/DashboardTemplates.cpp
    src/screens/dashboard/canvas/GridLayoutCodec.cpp
    src/screens/dashboard/canvas/PlaceholderOverlay.cpp
    src/screens/dashboard/canvas/TemplatePicker.cpp
    src/screens/dashboard/canvas/WidgetRegistry.cpp
    src/screens/dashboard/canvas/WidgetTile.cpp
    src/screens/dashboard/widgets/BaseWidget.cpp
    src/screens/dashboard/widgets/LoadingOverlay.cpp
    src/screens/dashboard/widgets/EconomicCalendarWidget.cpp
    src/screens/dashboard/widgets/MarketSentimentWidget.cpp
    src/screens/dashboard/widgets/NewsWidget.cpp
    src/screens/dashboard/widgets/PerformanceWidget.cpp
    src/screens/dashboard/widgets/PortfolioSummaryWidget.cpp
    src/screens/dashboard/widgets/PortfolioDayView.cpp
    src/screens/dashboard/widgets/PortfolioDayWidget.cpp
    src/screens/dashboard/widgets/CurrencyStrengthView.cpp
    src/screens/dashboard/widgets/CurrencyStrengthWidget.cpp
    src/screens/dashboard/widgets/QuickTradeWidget.cpp
    src/screens/dashboard/widgets/OpenPositionsWidget.cpp
    src/screens/dashboard/widgets/OrderBookMiniWidget.cpp
    src/screens/dashboard/widgets/MarginUsageWidget.cpp
    src/screens/dashboard/widgets/TodayPnLWidget.cpp
    src/screens/dashboard/widgets/BrokerHoldingsWidget.cpp
    src/screens/dashboard/widgets/MarketQuoteStripWidget.cpp
    src/screens/dashboard/widgets/CryptoTickerWidget.cpp
    src/screens/dashboard/widgets/PolymarketPriceWidget.cpp
    src/screens/dashboard/widgets/AgentErrorsWidget.cpp
    src/screens/dashboard/widgets/SparklineStripWidget.cpp
    src/screens/dashboard/widgets/TradeTapeWidget.cpp
    src/screens/dashboard/widgets/NewsCategoryWidget.cpp
    src/screens/dashboard/widgets/QuoteTableWidget.cpp
    src/screens/dashboard/widgets/QuoteGrid.cpp
    src/screens/dashboard/widgets/SymbolListDialog.cpp
    src/screens/dashboard/widgets/PortfolioTileBase.cpp
    src/screens/dashboard/widgets/PortfolioPerformanceWidget.cpp
    src/screens/dashboard/widgets/PortfolioRiskWidget.cpp
    src/screens/dashboard/widgets/WorldClockWidget.cpp
    src/screens/dashboard/widgets/DataApiTiles.cpp
    src/screens/dashboard/widgets/MarketGridTiles.cpp
    src/screens/dashboard/widgets/RiskMetricsWidget.cpp
    src/screens/dashboard/widgets/ScreenerWidget.cpp
    src/screens/dashboard/widgets/SectorHeatmapWidget.cpp
    src/screens/screener/ScreenerScreen.cpp
    src/screens/screener/ScreenerResultsModel.cpp
    src/screens/screener/ScreenerCriteriaBuilder.cpp
    src/screens/screener/ScreenerMapView.cpp
    src/screens/dashboard/widgets/StockQuoteWidget.cpp
    src/screens/dashboard/widgets/TopMoversWidget.cpp
    src/screens/dashboard/widgets/RecentFilesWidget.cpp
    src/screens/dashboard/widgets/VideoPlayerWidget.cpp
    src/screens/dashboard/widgets/WatchlistWidget.cpp
    src/screens/dashboard/widgets/WebScraperWidget.cpp
    src/screens/dashboard/widgets/GeopoliticsEventsWidget.cpp
    src/screens/dashboard/widgets/MaritimeVesselsWidget.cpp
    src/screens/dashboard/widgets/NotesWidget.cpp
    src/screens/dashboard/widgets/ConnectionHealthWidget.cpp
    src/screens/dashboard/widgets/ScanAlertsWidget.cpp
    src/screens/dashboard/widgets/AutomationRunsWidget.cpp
    src/screens/dashboard/widgets/MacroSeriesWidget.cpp
    src/screens/dashboard/widgets/AiQuickAskWidget.cpp
    src/screens/dashboard/widgets/OptionsSnapshotWidget.cpp
    src/screens/dashboard/widgets/FiiDiiFlowsWidget.cpp
    src/screens/dashboard/widgets/KalshiPricesWidget.cpp
    src/screens/data_mapping/DataMappingScreen.cpp
    src/screens/data_mapping/MappingModels.cpp
    src/screens/crypto_center/CryptoCenterScreen.cpp
    src/screens/crypto_center/HoldingsBar.cpp
    src/screens/crypto_center/WalletActionConfirmDialog.cpp
    src/screens/crypto_center/tabs/HomeTab.cpp
    src/screens/crypto_center/tabs/SettingsTab.cpp
    src/screens/crypto_center/tabs/TradeTab.cpp
    src/screens/crypto_center/tabs/ActivityTab.cpp
    src/screens/crypto_center/panels/SwapPanel.cpp
    src/screens/crypto_center/panels/HoldingsTable.cpp
    src/screens/crypto_center/panels/AllocationPanel.cpp
    src/screens/crypto_center/panels/TokenFlowPanel.cpp
    src/screens/crypto_center/panels/FeeDiscountPanel.cpp
    src/screens/crypto_center/tabs/RoadmapTab.cpp
    src/screens/crypto_center/panels/BuybackBurnPanel.cpp
    src/screens/crypto_center/panels/SupplyChartPanel.cpp
    src/screens/crypto_center/panels/TreasuryPanel.cpp
    src/screens/crypto_center/tabs/StakeTab.cpp
    src/screens/crypto_center/panels/ActiveLocksPanel.cpp
    src/screens/crypto_center/panels/LockPanel.cpp
    src/screens/crypto_center/panels/TierPanel.cpp
    src/screens/crypto_center/tabs/MarketsTab.cpp
    src/screens/crypto_center/panels/MarketsListPanel.cpp
    src/screens/dbnomics/DBnomicsChartWidget.cpp
    src/screens/dbnomics/DBnomicsDataTable.cpp
    src/screens/dbnomics/DBnomicsScreen.cpp
    src/screens/dbnomics/DBnomicsSelectionPanel.cpp
    src/screens/docs/DocsScreen.cpp
    src/screens/docs/DocsScreen_Pages_Intro.cpp
    src/screens/docs/DocsScreen_Pages_Trading.cpp
    src/screens/docs/DocsScreen_Pages_Data.cpp
    src/screens/derivatives/DerivativesScreen.cpp
    src/screens/derivatives/DerivCommon.cpp
    src/screens/derivatives/DerivPricerPage.cpp
    src/screens/derivatives/DerivPricerCompute.cpp
    src/screens/derivatives/DerivChainModel.cpp
    src/screens/derivatives/DerivChainPage.cpp
    src/screens/derivatives/DerivDensityChart.cpp
    src/screens/derivatives/DerivOddsPanel.cpp
    src/screens/derivatives/DerivStrategyPage.cpp
    src/screens/derivatives/DerivScenarioPage.cpp
    src/screens/derivatives/DerivStressPanel.cpp
    src/screens/derivatives/DerivCurvesPage.cpp
    src/screens/derivatives/DerivCreditPage.cpp
    src/screens/derivatives/DerivBookPage.cpp
    src/screens/fno/FnoScreen.cpp
    src/screens/fno/FnoHeaderBar.cpp
    src/screens/fno/OptionChainModel.cpp
    src/screens/fno/OptionChainTable.cpp
    src/screens/fno/ChainSubTab.cpp
    src/screens/fno/BuilderSubTab.cpp
    src/screens/fno/BuilderAnalyticsRibbon.cpp
    src/screens/fno/TemplatePickerPanel.cpp
    src/screens/fno/LegEditorTable.cpp
    src/screens/fno/PayoffChartWidget.cpp
    src/screens/fno/PayoffStripWidget.cpp
    src/screens/fno/TemplateToolbar.cpp
    src/screens/fno/OrderConfirmDialog.cpp
    src/screens/fno/StrategyOrderFlow.cpp
    src/screens/fno/OISubTab.cpp
    src/screens/fno/VolatilitySubTab.cpp
    src/screens/fno/MultiStrikeOIChart.cpp
    src/screens/fno/MaxPainChart.cpp
    src/screens/fno/OIBuildupTable.cpp
    src/screens/fno/IntradayOIChart.cpp
    src/screens/fno/FiiDiiSubTab.cpp
    src/screens/fno/FiiDiiChart.cpp
    src/screens/fno/MultiStraddleSubTab.cpp
    src/screens/fno/MultiStraddleChart.cpp
    src/screens/fno/ScreenerSubTab.cpp
    src/screens/economics/EconomicsScreen.cpp
    src/screens/economics/panels/EconComparable.cpp
    src/screens/economics/panels/CurveMovesPanel.cpp
    src/screens/equity_research/EquityAnalysisTab.cpp
    src/screens/equity_research/EquityFilingsTab.cpp
    src/screens/equity_research/EquityExchangeFilings.cpp
    src/screens/equity_research/EquityFilingReader.cpp
    src/screens/equity_research/EquitySavedValuations.cpp
    src/screens/equity_research/EquityFairValuePanel.cpp
    src/screens/equity_research/EquityReportSource.cpp
    src/screens/equity_research/EquityStrengthPanel.cpp
    src/screens/equity_research/EquitySurprisePanel.cpp
    src/screens/equity_research/EquityReturnSourcesPanel.cpp
    src/screens/equity_research/EquityPriceBehaviourPanel.cpp
    src/screens/equity_research/EquityFinancialsCompare.cpp
    src/screens/equity_research/EquityStatementCompare.cpp
    src/screens/equity_research/EquityIncomeFlowPanel.cpp
    src/screens/equity_research/EquityFinancialsTab.cpp
    src/screens/equity_research/EquityFinancialsView.cpp
    src/screens/equity_research/EquityFinancialsCommon.cpp
    src/screens/equity_research/EquityFinancialsAnalytics.cpp
    src/screens/equity_research/EquityFinancialsCharts.cpp
    src/screens/equity_research/EquityFinancialsOverview.cpp
    src/screens/equity_research/EquityFinancialsStatements.cpp
    src/screens/equity_research/EquityFinancialsRatios.cpp
    src/screens/equity_research/EquityNewsTab.cpp
    src/screens/equity_research/EquityResearchLinks.cpp
    src/screens/equity_research/EquityOverviewTab.cpp
    src/screens/equity_research/EquityPeersTab.cpp
    src/screens/equity_research/EquityDataTab.cpp
    src/screens/equity_research/EquityOptionsTab.cpp
    src/screens/equity_research/EquityAnalystTab.cpp
    src/screens/equity_research/EquityOwnershipTab.cpp
    src/screens/calendars/CalendarsScreen.cpp
    src/screens/calendars/CalendarPanel.cpp
    src/screens/calendars/CalendarActionBar.cpp
    src/screens/calendars/CalendarScoreboards.cpp
    src/screens/calendars/CalendarUi.cpp
    src/screens/calendars/EconWeekPanel.cpp
    src/screens/calendars/NamesCalendarPanel.cpp
    src/screens/equity_research/EquityResearchScreen.cpp
    src/screens/equity_research/EquityStatementModel.cpp
    src/screens/equity_research/EquityResearchUi.cpp
    src/screens/equity_research/EquityValuationTab_Dcf.cpp
    src/screens/equity_research/EquityDividendsTab.cpp
    src/screens/equity_research/EquityEarningsTab.cpp
    src/screens/equity_research/EquitySentimentTab.cpp
    src/screens/equity_research/EquityTechnicalsTab.cpp
    src/screens/excel/ExcelScreen.cpp
    src/screens/excel/ExcelScreen_Files.cpp
    src/screens/excel/SpreadsheetWidget.cpp
    src/screens/excel/FormulaEngine.cpp
    src/screens/excel/CsvText.cpp
    src/screens/excel/SafeFileWrite.cpp
    src/screens/excel/SheetRecovery.cpp
    src/screens/excel/SpreadsheetFile.cpp
    src/screens/excel/XlsxFormat.cpp
    src/screens/excel/XlsxFormula.cpp
    src/screens/excel/XlsxPatch.cpp
    src/screens/excel/XlsxReader.cpp
    src/screens/excel/XlsxSheetXml.cpp
    src/screens/excel/XlsxXml.cpp
    src/screens/excel/XlsxZip.cpp
    src/screens/file_manager/FileManagerScreen.cpp
    src/screens/geopolitics/ConflictMonitorPanel.cpp
    src/screens/geopolitics/GeoBriefingPanel.cpp
    src/screens/geopolitics/GeopoliticsScreen.cpp
    src/screens/geopolitics/HDXDataPanel.cpp
    src/screens/geopolitics/RelationshipPanel.cpp
    src/screens/geopolitics/TradeAnalysisPanel.cpp
    src/screens/gov_data/GovDataCongressPanel.cpp
    src/screens/gov_data/GovDataProviderPanel.cpp
    src/screens/gov_data/GovDataShape.cpp
    src/screens/gov_data/GovTableModel.cpp
    src/screens/gov_data/GovDataScreen.cpp
    src/screens/gov_data/GovDataTreasuryPanel.cpp
    src/screens/gov_data/GovDataFrancePanel.cpp
    src/screens/gov_data/GovDataHKPanel.cpp
    src/screens/gov_data/GovDataUKPanel.cpp
    src/screens/gov_data/GovDataAustraliaPanel.cpp
    src/screens/info/ContactScreen.cpp
    src/screens/info/HelpScreen.cpp
    src/screens/info/PrivacyScreen.cpp
    src/screens/info/TermsScreen.cpp
    src/screens/info/TrademarksScreen.cpp
    src/screens/ma_analytics/MAAnalyticsScreen.cpp
    src/screens/ma_analytics/MAModulePanel.cpp
    src/screens/ma_analytics/MAValuationPanel.cpp
    src/screens/ma_analytics/MAMergerPanel.cpp
    src/screens/ma_analytics/MADealsPanel.cpp
    src/screens/ma_analytics/MAStartupPanel.cpp
    src/screens/ma_analytics/MAFairnessPanel.cpp
    src/screens/ma_analytics/MAIndustryPanel.cpp
    src/screens/ma_analytics/MAAdvancedPanel.cpp
    src/screens/ma_analytics/MAComparisonPanel.cpp
    src/screens/ma_analytics/MaDealsModel.cpp
    src/screens/ma_analytics/MaDealsWorkspace.cpp
    src/screens/ma_analytics/MaDealInsightViews.cpp
    src/screens/ma_analytics/MaDealGrid.cpp
    src/screens/ma_analytics/MaFootballField.cpp
    src/screens/ma_analytics/MaFootballFieldTab.cpp
    src/screens/ma_analytics/MaResultExport.cpp
    src/screens/ma_analytics/MaResultFormat.cpp
    src/screens/ma_analytics/MaCompanyPrefill.cpp
    src/screens/ma_analytics/MaResultActions.cpp
    src/screens/ma_analytics/MaSensitivityWidgets.cpp
    src/screens/ma_analytics/MaCases.cpp
    src/screens/maritime/MaritimeScreen.cpp
    src/screens/maritime/MaritimeScreen_Layout.cpp
    src/screens/maritime/MaritimeScreen_Handlers.cpp
    src/screens/markets/MarketPanel.cpp
    src/screens/markets/MarketPanelStore.cpp
    src/screens/markets/MarketPanelEditor.cpp
    src/screens/markets/MarketsScreen.cpp
    src/screens/markets/MarketColumns.cpp
    src/screens/markets/MarketsQuoteStore.cpp
    src/screens/markets/MarketPanelModel.cpp
    src/screens/markets/MarketPanelView.cpp
    src/screens/markets/MarketsScreen_Layout.cpp
    src/screens/markets/MarketsCommandBar.cpp
    src/screens/markets/MarketsPulseRibbon.cpp
    src/screens/markets/MarketsDetailPane.cpp
    src/screens/markets/MarketsOverviewViews.cpp
    src/screens/markets/MarketsTrendView.cpp
    src/screens/markets/MarketsSymbolEntry.cpp
    src/screens/mcp_servers/McpServersScreen.cpp
    src/screens/mcp_servers/McpServersScreen_Layout.cpp
    src/screens/mcp_servers/McpServersScreen_Actions.cpp
    src/screens/agent_config/AgentRunComposer.cpp
    src/screens/agent_config/AgentRunPanel.cpp
    src/screens/agent_config/AgentTranscriptView.cpp
    src/screens/agent_config/AgentRunsPanel.cpp
    src/screens/agent_config/AgentRunCostsView.cpp
    src/screens/agent_config/AgentSchedulesPanel.cpp
    src/screens/agent_config/AgentPromptTemplates.cpp
    src/screens/agent_config/AgentRunCommon.cpp
    src/screens/agent_config/AgentRunFilesView.cpp
    src/screens/agent_config/HarnessRunOptionsWidget.cpp
    src/screens/agent_config/HarnessListWidget.cpp
    src/screens/news/NewsCommandBar.cpp
    src/screens/news/NewsDetailPanel.cpp
    src/screens/news/NewsFeedDelegate.cpp
    src/screens/news/NewsFeedModel.cpp
    src/screens/news/NewsFeedPanel.cpp
    src/screens/news/NewsScreen.cpp
    src/screens/news/NewsAnalyticsPanel.cpp
    src/screens/news/NewsReactionView.cpp
    src/screens/news/NewsSidePanel.cpp
    src/screens/news/NewsTickerStrip.cpp
    src/screens/news/dialogs/RssFeedManagerDialog.cpp
    src/screens/news/dialogs/RssFeedEditDialog.cpp
    src/screens/node_editor/NodeEditorScreen.cpp
    src/screens/node_editor/canvas/EdgeItem.cpp
    src/screens/node_editor/canvas/MiniMap.cpp
    src/screens/node_editor/canvas/NodeCanvas.cpp
    src/screens/node_editor/canvas/NodeItem.cpp
    src/screens/node_editor/canvas/NodeScene.cpp
    src/screens/node_editor/canvas/PortItem.cpp
    src/screens/node_editor/canvas/TempEdge.cpp
    src/screens/node_editor/palette/NodePalette.cpp
    src/screens/node_editor/properties/ExecutionResultsPanel.cpp
    src/screens/node_editor/properties/NodePropertiesPanel.cpp
    src/screens/node_editor/properties/ParameterWidgets.cpp
    src/screens/node_editor/toolbar/DeployDialog.cpp
    src/screens/node_editor/toolbar/NodeEditorToolbar.cpp
    src/screens/notes/NotesScreen.cpp
    src/screens/notes/NotesScreen_Data.cpp
    src/screens/notes/NotesScreen_Actions.cpp
    src/screens/notes/NotesStore.cpp
    src/screens/notes/NotesModels.cpp
    src/screens/notes/NotesEditor.cpp
    src/screens/notes/NotesCardPainter.cpp
    src/screens/notes/NotesBoardModel.cpp
    src/screens/notes/NotesBoardView.cpp
    src/screens/notes/NotesWallView.cpp
    src/screens/notes/NotesDetailPane.cpp
    src/screens/portfolio/PortfolioInsightsPanel.cpp
    src/screens/portfolio/PortfolioBlotter.cpp
    src/screens/portfolio/PortfolioCommandBar.cpp
    src/screens/portfolio/PortfolioDetailWrapper.cpp
    src/screens/portfolio/PortfolioDialogs.cpp
    src/screens/portfolio/PortfolioFFNView.cpp
    src/screens/portfolio/PortfolioHeatmap.cpp
    src/screens/portfolio/PortfolioOrderPanel.cpp
    src/screens/portfolio/PortfolioPerfChart.cpp
    src/screens/portfolio/PortfolioScreen.cpp
    src/screens/portfolio/PortfolioLedgerDialogs.cpp
    src/screens/portfolio/PortfolioScreen_Ledger.cpp
    src/screens/portfolio/views/TaxLotsView.cpp
    src/screens/portfolio/views/PortfolioDecisionsView.cpp
    src/screens/portfolio/views/PortfolioFundamentalsView.cpp
    src/screens/portfolio/views/IncomeView.cpp
    src/screens/portfolio/views/StressTestPanel.cpp
    src/screens/portfolio/views/RiskWhatIfPanel.cpp
    src/screens/portfolio/PortfolioScreen_Layout.cpp
    src/screens/portfolio/PortfolioScreen_Handlers.cpp
    src/screens/portfolio/PortfolioTxnPanel.cpp
    src/screens/portfolio/PortfolioSectorPanel.cpp
    src/screens/portfolio/PortfolioSparkline.cpp
    src/screens/portfolio/PortfolioStatsRibbon.cpp
    src/screens/portfolio/PortfolioStatusBar.cpp
    src/screens/portfolio/views/AnalyticsSectorsView.cpp
    src/screens/portfolio/views/CustomIndexView.cpp
    src/screens/portfolio/views/EconomicsView.cpp
    src/screens/portfolio/views/PerformanceRiskView.cpp
    src/screens/portfolio/views/PlanningView.cpp
    src/screens/portfolio/views/PortfolioOptimizationView.cpp
    src/screens/portfolio/views/QuantStatsView.cpp
    src/screens/portfolio/views/ReportsView.cpp
    src/screens/portfolio/views/RiskManagementView.cpp
    src/screens/profile/ProfileScreen.cpp
    src/screens/relationship_map/RelationshipGraphScene.cpp
    src/screens/relationship_map/RelationshipMapScreen.cpp
    src/screens/relationship_map/RelationshipMapScreen_Detail.cpp
    src/screens/relationship_map/RelationshipGraphModel.cpp
    src/screens/relationship_map/RelationshipGraphLayout.cpp
    src/screens/relationship_map/RelationshipLinkedViews.cpp
    src/screens/relationship_map/RelationshipFlowView.cpp
    src/screens/relationship_map/RelationshipMapCharts.cpp
    src/screens/report_builder/ComponentToolbar.cpp
    src/screens/report_builder/DocumentCanvas.cpp
    src/screens/report_builder/PropertiesPanel.cpp
    src/screens/report_builder/ReportBuilderScreen.cpp
    src/screens/report_builder/ReportBuilderScreen_Components.cpp
    src/screens/report_builder/ReportBuilderScreen_Dialogs.cpp
    src/screens/report_builder/ReportRenderer.cpp
    src/screens/report_builder/ReportExportJob.cpp
    src/screens/report_builder/ReportLibraryPage.cpp
    src/screens/report_builder/ReportBuilderScreen_Tools.cpp
    src/screens/report_builder/ReportChartObject.cpp
    src/screens/report_builder/ReportNumberStyle.cpp
    src/screens/report_builder/ReportAiPanel.cpp
    src/screens/settings/AppearanceSection.cpp
    src/screens/settings/CredentialsSection.cpp
    src/screens/settings/DataSourcesSection.cpp
    src/screens/settings/MarketSourcesPanel.cpp
    src/screens/settings/ProxyPanel.cpp
    src/screens/settings/DeveloperSection.cpp
    src/screens/settings/GeneralSection.cpp
    src/screens/settings/KeybindingsSection.cpp
    src/screens/settings/LlmConfigSection.cpp
    src/screens/settings/LlmConfigSection_Providers.cpp
    src/screens/settings/LlmConfigSection_Profiles.cpp
    src/screens/settings/LlmConfigSection_Harness.cpp
    src/screens/settings/LoggingSection.cpp
    src/screens/settings/McpServersSection.cpp
    src/screens/settings/AgentConnectSection.cpp
    src/screens/settings/NotificationsSection.cpp
    src/screens/settings/ProfilesSection.cpp
    src/screens/settings/PythonEnvSection.cpp
    src/screens/settings/SecuritySection.cpp
    src/screens/settings/SettingsScreen.cpp
    src/screens/settings/StorageSection.cpp
    src/screens/settings/BackupsPanel.cpp
    src/screens/setup/SetupScreen.cpp
    src/screens/launchpad/LaunchpadScreen.cpp
    src/screens/launchpad/OnboardingTour.cpp
    src/screens/recovery/CrashRecoveryDialog.cpp
    src/screens/support/SupportScreen.cpp
    src/screens/surface_analytics/Surface3DWidget.cpp
    src/screens/surface_analytics/SurfaceAnalyticsScreen.cpp
    src/screens/surface_analytics/SurfaceAnalyticsScreen_Layout.cpp
    src/screens/surface_analytics/SurfaceAnalyticsScreen_Views.cpp
    src/screens/surface_analytics/SurfaceAnalyticsScreen_Handlers.cpp
    src/screens/surface_analytics/SurfaceAnalyticsScreen_Providers.cpp
    src/screens/surface_analytics/SurfaceControlPanel.cpp
    src/screens/surface_analytics/SurfaceCsvImporter.cpp
    src/screens/surface_analytics/SurfaceDataInspector.cpp
    src/screens/surface_analytics/SurfaceDemoData.cpp
    src/screens/surface_analytics/SurfaceLineWidget.cpp
    src/screens/surface_analytics/SurfaceReading.cpp
    src/screens/surface_analytics/SurfaceGridPanel.cpp
    src/screens/surface_analytics/SurfaceBasketPanel.cpp
    src/screens/surface_analytics/SurfaceReadView.cpp
    src/screens/surface_analytics/SurfaceTableWidget.cpp
    src/screens/trade_viz/TradeVizScreen.cpp
    src/screens/trade_viz/TradeDependencePanel.cpp
    src/screens/watchlist/WatchlistScreen.cpp
    src/screens/watchlist/WatchlistColumns.cpp
    src/screens/watchlist/WatchlistModel.cpp
    src/screens/watchlist/WatchlistView.cpp
    src/screens/watchlist/WatchlistDetailPane.cpp
    src/screens/watchlist/WatchlistAnalyticsViews.cpp
    src/screens/watchlist/WatchlistInsightsView.cpp
    src/screens/watchlist/WatchlistAlertDialog.cpp
    src/screens/watchlist/WatchlistImportExport.cpp
    src/screens/watchlist/WatchlistScreen_Data.cpp
    src/screens/watchlist/WatchlistScreen_Actions.cpp
    src/screens/watchlist/WatchlistColumnPrefs.cpp
    # Storage repositories — each defines kCols in namespace fincept
    src/storage/repositories/AgentConfigRepository.cpp
    src/storage/repositories/ChatRepository.cpp
    src/storage/repositories/ContextRecordingRepository.cpp
    src/storage/repositories/DashboardLayoutRepository.cpp
    src/storage/repositories/DataSourceRepository.cpp
    src/storage/repositories/LlmConfigRepository.cpp
    src/storage/repositories/McpServerRepository.cpp
    src/storage/repositories/NewsMonitorRepository.cpp
    src/storage/repositories/NewsArticleRepository.cpp
    src/storage/repositories/NewsAnalyticsRepository.cpp
    src/storage/repositories/RssFeedRepository.cpp
    src/storage/repositories/NotesRepository.cpp
    src/storage/repositories/PaperTradingRepository.cpp
    src/storage/repositories/PortfolioHoldingsRepository.cpp
    src/storage/repositories/PortfolioRepository.cpp
    src/storage/repositories/ReportRepository.cpp
    src/storage/repositories/SettingsRepository.cpp
    src/storage/repositories/WatchlistRepository.cpp
    src/storage/repositories/ScanWatchRepository.cpp
    src/storage/repositories/ScanEventRepository.cpp
    src/storage/repositories/WorkflowRepository.cpp
    src/storage/repositories/CustomIndexRepository.cpp
    src/storage/repositories/DataMappingRepository.cpp
    src/storage/repositories/AccountRepository.cpp
    # Migration files — each defines sql() helper in anonymous namespace
    src/storage/sqlite/migrations/v001_initial.cpp
    src/storage/sqlite/migrations/v002_llm_chat.cpp
    src/storage/sqlite/migrations/v003_data_mcp_agents.cpp
    src/storage/sqlite/migrations/v004_cleanup.cpp
    src/storage/sqlite/migrations/v005_dashboard_layout.cpp
    src/storage/sqlite/migrations/v006_portfolio_multi.cpp
    src/storage/sqlite/migrations/v007_news_baselines.cpp
    src/storage/sqlite/migrations/v008_workflows.cpp
    src/storage/sqlite/migrations/v009_instruments.cpp
    src/storage/sqlite/migrations/v010_llm_profiles.cpp
    src/storage/sqlite/migrations/v011_custom_indices.cpp
    src/storage/sqlite/migrations/v012_data_normalization.cpp
    src/storage/sqlite/migrations/v013_news_articles.cpp
    src/storage/sqlite/migrations/v014_llm_tools_toggle.cpp
    src/storage/sqlite/migrations/v015_screen_state.cpp
    src/storage/sqlite/migrations/v016_broker_accounts.cpp
    src/storage/sqlite/migrations/v017_perf_indexes.cpp
    src/storage/sqlite/migrations/v018_widget_config.cpp
    src/storage/sqlite/migrations/v019_sector_cache.cpp
    src/storage/sqlite/migrations/v020_security_audit_log.cpp
    src/storage/sqlite/migrations/v021_max_tokens_default.cpp
    src/storage/sqlite/migrations/v022_portfolio_broker_link.cpp
    src/storage/sqlite/migrations/v023_algo_trading_deploy.cpp
    src/storage/sqlite/migrations/v024_alpha_arena.cpp
    src/storage/sqlite/migrations/v025_oi_snapshots.cpp
    src/storage/sqlite/migrations/v026_strategies.cpp
    src/storage/sqlite/migrations/v027_fii_dii.cpp
    src/storage/sqlite/migrations/v028_iv_history.cpp
    src/storage/sqlite/migrations/v029_secure_credentials.cpp
    src/storage/sqlite/migrations/v030_max_tool_rounds.cpp
    src/storage/sqlite/migrations/v031_rss_feeds.cpp
    src/storage/sqlite/migrations/v032_pending_orders.cpp
    src/storage/sqlite/migrations/v033_historify.cpp
    src/storage/sqlite/migrations/v034_strategy_portfolio.cpp
    src/storage/sqlite/migrations/v035_news_analysis.cpp
    src/storage/sqlite/migrations/v036_instrument_broker_token.cpp
    src/storage/sqlite/migrations/v037_cloud_sync.cpp
    src/storage/sqlite/migrations/v038_notebooks.cpp
    src/storage/sqlite/migrations/v039_algo_schema_fix.cpp
    src/storage/sqlite/migrations/v040_paper_trading_realism.cpp
    src/storage/sqlite/migrations/v041_scan_watches.cpp
    src/storage/sqlite/migrations/v042_scan_watch_events.cpp
    src/storage/sqlite/migrations/v043_feed_subscriptions.cpp
    src/storage/sqlite/migrations/v044_feed_items.cpp
    src/storage/sqlite/migrations/v045_scan_watch_universe.cpp
    src/storage/sqlite/migrations/v046_fno_algo.cpp
    src/storage/sqlite/migrations/v047_algo_multileg_trades.cpp
    src/storage/sqlite/migrations/v048_instruments_exchange_unique.cpp
    src/storage/sqlite/migrations/v049_order_baskets.cpp
    src/storage/sqlite/migrations/v050_alpha_arena_rewrite.cpp
    # v051: excluded from unity too. Not because it collides (its helper is
    # deliberately named sql_v051), but because a file that JOINS a unity batch
    # re-batches every source after it — which can collide two files that were
    # previously fine, and only on the unity-ON release/CI presets.
    src/storage/sqlite/migrations/v051_drop_duplicate_indexes.cpp
    # v052: same reasoning as v051 — joining a batch would re-batch everything after it.
    src/storage/sqlite/migrations/v052_coding_agents.cpp
    # v053: same reasoning as v051.
    src/storage/sqlite/migrations/v053_instrument_indexes.cpp
    src/storage/sqlite/migrations/v054_watchlist_v2.cpp
    src/storage/sqlite/migrations/v055_portfolio_ledger.cpp
    src/storage/sqlite/migrations/v056_backtest_runs.cpp
    src/storage/sqlite/migrations/v057_algo_monitoring.cpp
    src/storage/sqlite/migrations/v058_news_analytics.cpp
    # Symbol system WP2 (v060 + instrument index): file-scope helpers are uniquely named,
    # but new files joining a unity batch would re-batch every source after them.
    src/storage/sqlite/migrations/v060_symbol_master.cpp
    # Agent Workbench WP2 (v061, harness runs): same reasoning as v051.
    src/storage/sqlite/migrations/v061_harness_runs.cpp
    # Data Sources / Data Mapping v2 (v062 + services): uniquely named file-scope helpers, kept out of
    # unity batches so they never re-batch the sources after them.
    src/storage/sqlite/migrations/v062_data_sources_v2.cpp
    src/services/connectors/ConnectorEnvelope.cpp
    src/services/connectors/ConnectorArgs.cpp
    src/services/data_sources/TabularData.cpp
    src/services/data_sources/SourceError.cpp
    src/services/data_sources/TableParsers.cpp
    src/services/data_sources/RequestSigning.cpp
    src/services/data_sources/ConnectionProfiles.cpp
    src/services/data_sources/ConnectionDrivers.cpp
    src/services/data_sources/ConnectionService.cpp
    src/services/data_sources/ConnectionTransfer.cpp
    src/services/data_mapping/MappingSpec.cpp
    src/services/data_mapping/MappingEngine.cpp
    src/services/data_mapping/MappingRunner.cpp
    src/services/data_mapping/MappingInbox.cpp
    src/storage/repositories/SymbolMasterRepository.cpp
    src/services/instruments/SymbolSeed.cpp
    src/services/instruments/InstrumentIndex.cpp
    # Symbol system WP3 / WP4 (resolver, sync, picker widget): same reasoning as WP2;
    # InstrumentResolverSources.cpp also registers the resolver's sources at static init.
    src/services/instruments/InstrumentResolver.cpp
    src/services/instruments/InstrumentResolverIndex.cpp
    src/services/instruments/InstrumentResolverSources.cpp
    src/services/instruments/BackendSymbolSearch.cpp
    src/services/instruments/InstrumentSync.cpp
    src/ui/widgets/symbol/SymbolPickerPopup.cpp
    src/ui/widgets/symbol/SymbolSearchBox.cpp
    # Polymarket screen files — each defines static fmt_* helpers in same namespace
    src/screens/polymarket/PolymarketScreen.cpp
    src/screens/polymarket/PolymarketCommandBar.cpp
    src/screens/polymarket/PolymarketMarketCard.cpp
    src/screens/polymarket/PolymarketBrowsePanel.cpp
    src/screens/polymarket/PolymarketDetailPanel.cpp
    src/screens/polymarket/PolymarketOrderBook.cpp
    src/screens/polymarket/PolymarketPriceChart.cpp
    src/screens/polymarket/PolymarketLeaderboard.cpp
    src/screens/polymarket/PolymarketActivityFeed.cpp
    src/screens/polymarket/PolymarketEdgePanel.cpp
    src/screens/polymarket/PolymarketOfferChart.cpp
    src/screens/polymarket/PolymarketStatusBar.cpp
    src/screens/polymarket/PredictionAccountDialog.cpp
    src/screens/polymarket/PolymarketOrderBlotter.cpp
    src/screens/chat_mode/ChatAgentPanel.cpp
    src/screens/chat_mode/ChatModeScreen.cpp
    src/screens/chat_mode/ChatModeService.cpp
    src/screens/chat_mode/TerminalToolBridge.cpp
    src/screens/quantlib/QuantLibScreen.cpp
    src/screens/quantlib/QuantLibScreen_Market.cpp
    src/screens/quantlib/QuantLibScreen_Data.cpp
    src/screens/quantlib/QuantLibParamForm.cpp
    src/screens/quantlib/QuantLibResultView.cpp
    src/screens/quantlib/QuantLibGuide.cpp
    src/trading/brokers/BrokerHttp.cpp
    src/trading/websocket/ZerodhaWebSocket.cpp
    src/trading/websocket/AngelOneWebSocket.cpp
    # Trading broker files — each defines static now_ts() in same namespace
    src/trading/brokers/zerodha/ZerodhaBroker.cpp
    src/trading/brokers/zerodha/ZerodhaAutoLogin.cpp
    src/trading/auth/RedirectServer.cpp
    src/trading/brokers/angelone/AngelOneBroker.cpp
    src/trading/brokers/fyers/FyersBroker.cpp
    src/trading/brokers/upstox/UpstoxBroker.cpp
    src/trading/brokers/dhan/DhanBroker.cpp
    src/trading/brokers/kotak/KotakBroker.cpp
    src/trading/brokers/groww/GrowwBroker.cpp
    src/trading/brokers/aliceblue/AliceBlueBroker.cpp
    src/trading/brokers/fivepaisa/FivePaisaBroker.cpp
    src/trading/brokers/iifl/IIFLBroker.cpp
    src/trading/brokers/motilal/MotilalBroker.cpp
    src/trading/brokers/shoonya/ShoonyaBroker.cpp
    src/trading/brokers/samco/SamcoBroker.cpp
    src/trading/brokers/flattrade/FlattradeBroker.cpp
    src/trading/brokers/paytm/PaytmBroker.cpp
    src/trading/brokers/tradejini/TradejiniBroker.cpp
    src/trading/brokers/icicidirect/IciciDirectBroker.cpp
    src/trading/brokers/alpaca/AlpacaBroker.cpp
    src/trading/brokers/alpaca/AlpacaWebSocket.cpp
    src/trading/brokers/ibkr/IBKRBroker.cpp
    src/trading/brokers/tradier/TradierBroker.cpp
    src/trading/brokers/saxo/SaxoBankBroker.cpp
    src/trading/brokers/metaapi/MetaApiBroker.cpp
    src/trading/brokers/tickerall/TickerAllBroker.cpp
    PROPERTIES SKIP_UNITY_BUILD_INCLUSION TRUE
)

# Logger.cpp keeps its helper types in an anonymous namespace and uses them as fields of
# Logger::State. GCC accepts that only in a file compiled on its own: pulled into a unity
# batch it is an included file and -Wsubobject-linkage fires (an error in CI).
set_source_files_properties(src/core/logging/Logger.cpp PROPERTIES SKIP_UNITY_BUILD_INCLUSION TRUE)

# Resource files are compiled by an explicit rcc rule, one source each, outside the unity
# batches. Every compiled .qrc defines the same file-local names (qt_resource_data,
# qt_resource_name, qt_resource_struct). AUTORCC kept them apart on single-config generators
# only: with Visual Studio / Xcode it compiles them through per-config wrapper sources that
# are batched like any other file, and two in one batch do not compile (MSVC C2374 - the
# 4.5.3 Windows release build). That could not happen with one .qrc; there are three now.
set(_FINCEPT_QRC_FILES
    resources/vader/vader.qrc
    resources/fonts/fonts.qrc
    resources/maps/maps.qrc
)
set_source_files_properties(${_FINCEPT_QRC_FILES} PROPERTIES SKIP_AUTORCC ON)
qt6_add_resources(_FINCEPT_QRC_SOURCES ${_FINCEPT_QRC_FILES})
set_source_files_properties(${_FINCEPT_QRC_SOURCES}
    PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON SKIP_AUTOGEN ON SKIP_PRECOMPILE_HEADERS ON
)

# ADS files use anonymous namespaces and heavy Qt meta-object includes —
# exclude from unity to avoid ODR / symbol clashes in large batches
set_source_files_properties(
    src/app/WindowFrame.cpp
    src/app/WindowFrame_Setup.cpp
    src/app/WindowFrame_Auth.cpp
    src/app/WindowFrame_Layout.cpp
    src/app/WindowFrame_Actions.cpp
    src/app/DockScreenRouter.cpp
    src/app/LeaveTerminal.cpp
    src/app/DockScreenRouter_Navigation.cpp
    src/app/DockScreenRouter_PanelOps.cpp
    src/app/DockScreenRouter_Materialize.cpp
    src/app/TerminalShell.cpp
    src/app/SecureStoreBlockedView.cpp
    # Includes <windows.h> + <dpapi.h> on Windows: never batch it with other files.
    src/storage/secure/SecureStorageSqlite.cpp
    # Includes <windows.h> + <tlhelp32.h> on Windows (job objects).
    src/core/process/ProcessTree.cpp
    # POSIX / xattr headers on Linux; kept out of the batches like ProcessTree.
    src/core/process/HostExec.cpp
    PROPERTIES SKIP_UNITY_BUILD_INCLUSION TRUE
)

# Alpha Arena services and Hyperliquid integration use anonymous namespaces
# and Q_OBJECT-bearing helpers — exclude from unity to avoid the kind of
# ODR clashes that masked compile errors in early Phase 5c integration.
set_source_files_properties(
    src/services/alpha_arena/ArenaStore.cpp
    src/services/alpha_arena/ArenaEvidence.cpp
    src/services/alpha_arena/ArenaIndicators.cpp
    src/services/alpha_arena/ArenaDecisionParser.cpp
    src/services/alpha_arena/PaperExchange.cpp
    src/services/alpha_arena/ArenaRisk.cpp
    src/services/alpha_arena/ArenaModelRegistry.cpp
    src/services/alpha_arena/ArenaPrompts.cpp
    src/services/alpha_arena/ArenaLlmClient.cpp
    src/services/alpha_arena/HarnessArenaClient.cpp
    src/services/alpha_arena/ArenaMarketData.cpp
    src/services/alpha_arena/ArenaEngine.cpp
    src/services/alpha_arena/HyperliquidLiveVenue.cpp
    src/services/alpha_arena/ArenaSelftest.cpp
    src/trading/exchanges/hyperliquid/HyperliquidClient.cpp
    src/trading/exchanges/hyperliquid/Keccak256.cpp
    src/trading/exchanges/hyperliquid/HyperliquidSigner.cpp
    src/trading/exchanges/hyperliquid/HyperliquidVenue.cpp
    PROPERTIES SKIP_UNITY_BUILD_INCLUSION TRUE
)

# MCP core + tools: each defines TAG or kTimeoutMs in shared namespaces —
# must stay excluded from unity (batch size 1 = each file its own TU)
set_source_files_properties(
    src/mcp/McpProvider.cpp
    src/mcp/McpService.cpp
    src/mcp/McpClient.cpp
    src/mcp/McpManager.cpp
    src/mcp/McpInit.cpp
    src/mcp/SchemaValidator.cpp
    src/mcp/ToolSelfTest.cpp
    src/mcp/GeminiSchema.cpp
    src/mcp/ProviderToolFormatSelfTest.cpp
    src/mcp/TerminalMcpBridge.cpp
    src/mcp/server/McpHttpServer.cpp
    src/mcp/server/McpHttpServer_Rpc.cpp
    src/mcp/server/McpHttpServer_Tools.cpp
    src/mcp/server/McpWire.cpp
    src/mcp/server/McpClientProfile.cpp
    src/mcp/server/McpServerEngine.cpp
    src/mcp/server/McpServerSelfCheck.cpp
    src/mcp/server/ApprovalPolicy.cpp
    src/mcp/server/ToolApprovalDialog.cpp
    src/mcp/server/McpServerSelfTest.cpp
    src/mcp/core/CoreTools.cpp
    src/mcp/core/CoreApproval.cpp
    src/mcp/core/PythonScriptTool.cpp
    src/mcp/core/PythonScriptPolicy.cpp
    src/mcp/core/UiModel.cpp
    src/mcp/core/UiObserve.cpp
    src/mcp/core/UiAct.cpp
    src/mcp/core/UiNavigate.cpp
    src/mcp/core/UiRefs.cpp
    src/mcp/core/UiItemViews.cpp
    src/mcp/core/UiWeb.cpp
    src/mcp/core/UiScreenshot.cpp
    src/mcp/core/UiHostTerminal.cpp
    src/mcp/core/UiRisk.cpp
    src/mcp/core/UiActTarget.cpp
    src/mcp/core/UiActEdit.cpp
    src/mcp/core/UiActRisk.cpp
    src/mcp/core/UiActWeb.cpp
    src/mcp/core/UiActDiff.cpp
    src/mcp/core/CoreToolCatalog.cpp
    src/core/agent/AgentActionScope.cpp
    src/mcp/core/CoreToolsSelfTest.cpp
    src/mcp/core/ReportTool.cpp
    src/mcp/core/ReportToolBackend.cpp
    src/mcp/core/ScreenReadout.cpp
    src/algo_engine/fno/FnoAlgoSelftest.cpp
    src/algo_engine/fno/FnoLegResolver.cpp
    src/trading/PaperTradingSelftest.cpp
    src/trading/PaperMarkService.cpp
    # Portfolio Monitor: file-local helpers (signed_qty/approx) would collide with
    # sibling files' anonymous-namespace helpers inside a unity blob. (The screen
    # cpp is excluded via the screens block above.)
    src/trading/UnifiedPortfolioService.cpp
    src/trading/PortfolioMonitorSelftest.cpp
    PROPERTIES SKIP_UNITY_BUILD_INCLUSION TRUE
)

# Trading brokers: each defines static now_ts() / TAG at file scope —
# ODR collision if batched, must stay excluded from unity
set_source_files_properties(
    src/trading/brokers/zerodha/ZerodhaBroker.cpp
    src/trading/brokers/zerodha/ZerodhaAutoLogin.cpp
    src/trading/auth/RedirectServer.cpp
    src/trading/brokers/angelone/AngelOneBroker.cpp
    src/trading/brokers/fyers/FyersBroker.cpp
    src/trading/brokers/upstox/UpstoxBroker.cpp
    src/trading/brokers/dhan/DhanBroker.cpp
    src/trading/brokers/kotak/KotakBroker.cpp
    src/trading/brokers/groww/GrowwBroker.cpp
    src/trading/brokers/aliceblue/AliceBlueBroker.cpp
    src/trading/brokers/fivepaisa/FivePaisaBroker.cpp
    src/trading/brokers/iifl/IIFLBroker.cpp
    src/trading/brokers/motilal/MotilalBroker.cpp
    src/trading/brokers/shoonya/ShoonyaBroker.cpp
    src/trading/brokers/samco/SamcoBroker.cpp
    src/trading/brokers/flattrade/FlattradeBroker.cpp
    src/trading/brokers/paytm/PaytmBroker.cpp
    src/trading/brokers/tradejini/TradejiniBroker.cpp
    src/trading/brokers/icicidirect/IciciDirectBroker.cpp
    src/trading/brokers/alpaca/AlpacaBroker.cpp
    src/trading/brokers/alpaca/AlpacaWebSocket.cpp
    src/trading/brokers/ibkr/IBKRBroker.cpp
    src/trading/brokers/tradier/TradierBroker.cpp
    src/trading/brokers/saxo/SaxoBankBroker.cpp
    src/trading/websocket/ZerodhaWebSocket.cpp
    src/trading/websocket/AngelOneWebSocket.cpp
    src/trading/websocket/FyersWebSocket.cpp
    # Phase 2 broker WebSocket adapters — each defines file-scope kWsUrl /
    # anonymous-namespace helpers; keep out of unity to avoid ODR clashes
    src/trading/websocket/BrokerWebSocketBase.cpp
    src/trading/websocket/BrokerFeedFactory.cpp
    src/trading/websocket/NorenWebSocket.cpp
    src/trading/websocket/AliceBlueWebSocket.cpp
    src/trading/websocket/ShoonyaWebSocket.cpp
    src/trading/websocket/FivePaisaWebSocket.cpp
    src/trading/websocket/MotilalPoller.cpp
    src/trading/websocket/DhanWebSocket.cpp
    src/trading/websocket/UpstoxWebSocket.cpp
    src/trading/websocket/KotakWebSocket.cpp
    src/trading/websocket/IIFLWebSocket.cpp
    src/trading/websocket/IciciDirectWebSocket.cpp
    # Phase 3 trading services — file-scope kLog / anonymous-namespace helpers
    src/trading/ActionCenter.cpp
    # Dedicated order executors (perf). Kept out of unity batches so adding it
    # does not re-batch the sources after it.
    src/trading/OrderThreadPool.cpp
    src/trading/OrderRiskGate.cpp
    src/trading/StrategyPortfolio.cpp
    src/trading/OptionsStrategyBuilder.cpp
    src/services/options/DerivativesPricing.cpp
    # Derivatives maths / data: anonymous-namespace constants (kInvSqrt2 ...) like OptionPricing.cpp's
    src/services/options/OptionModels.cpp
    src/services/options/ExoticPricing.cpp
    src/services/options/VolSurface.cpp
    src/services/options/StrategyMath.cpp
    src/services/options/ScenarioMath.cpp
    src/services/options/RatesMath.cpp
    src/services/options/DerivMarketData.cpp
    src/services/options/ExchangeOptions.cpp
    src/services/options/ExchangeOptionsService.cpp
    src/services/options/ChainMath.cpp
    src/services/options/StrategyOrders.cpp
    src/services/options/ChainSurfaces.cpp
    src/services/options/FreeOptionChainService.cpp
    src/services/options/CurveDataService.cpp
    src/services/options/CreditMath.cpp
    src/services/options/BookMath.cpp
    src/services/options/DerivBookStore.cpp
    src/storage/sqlite/migrations/v065_deriv_book.cpp
    src/storage/repositories/DerivBookRepository.cpp
    src/services/news/NewsNlpEngine.cpp
    src/services/news/VaderSentiment.cpp
    # Phase 3 storage/core — file-scope kLog / anonymous-namespace helpers
    src/storage/HistoricalDataStore.cpp
    src/core/HealthMonitor.cpp
    src/core/crypto/Totp.cpp
    PROPERTIES SKIP_UNITY_BUILD_INCLUSION TRUE
)

# Logging tags: each of these files defines a file-scope `kTag` ("WS",
# "FwspImporter", "InstanceLock") in an
# anonymous namespace. Under unity, any two that land in the same batch merge
# into one TU and clash ("redefinition of 'kTag'"). Keep every free-standing
# kTag definer out of unity so a batch-grouping shift can't re-trigger it.
set_source_files_properties(
    src/network/websocket/WebSocketClient.cpp
    src/storage/workspace/WorkspaceFwspImporter.cpp
    src/app/InstanceLock.cpp
    src/app/LegacyRootAdoption.cpp
    src/app/EditionRootDecision.cpp
    src/python/PythonEnvRelocation.cpp
    PROPERTIES SKIP_UNITY_BUILD_INCLUSION TRUE
)

# Agent Workbench service files: uniquely-named file-scope helpers already, but
# they include <windows.h> (job objects) and new files joining a unity batch
# would re-batch every source after them — keep them out, like v051/v052.
set_source_files_properties(
    src/services/coding_agents/CodingAgentTypes.cpp
    src/services/coding_agents/AgentStreamParsers.cpp
    src/services/coding_agents/CodingAgentPrompts.cpp
    src/services/coding_agents/CodingAgentRepository.cpp
    src/services/coding_agents/CodingAgentService.cpp
    src/services/coding_agents/CodingAgentService_Process.cpp
    src/services/harness/HarnessDetect.cpp
    src/services/harness/HarnessHostDetect.cpp
    src/services/harness/HarnessLaunch.cpp
    src/services/harness/HarnessRegistry.cpp
    src/services/harness/adapters/AdapterSupport.cpp
    src/services/harness/adapters/ClaudeAdapter.cpp
    src/services/harness/adapters/CodexAdapter.cpp
    src/services/harness/adapters/GrokAdapter.cpp
    src/services/harness/adapters/CursorAdapter.cpp
    src/services/harness/adapters/CopilotAdapter.cpp
    src/services/harness/adapters/GeminiAdapter.cpp
    src/services/harness/adapters/QwenAdapter.cpp
    src/services/harness/parsers/StreamParserSupport.cpp
    src/services/harness/parsers/AcpUpdateParser.cpp
    src/services/harness/parsers/PlainTextParser.cpp
    src/services/harness/parsers/GeminiStreamParser.cpp
    src/services/harness/parsers/CursorStreamParser.cpp
    # Terminal AI through a harness (WP6/WP7): same reasons — Win32 job API via
    # HarnessLaunch, and new files must not re-batch the sources after them.
    src/services/harness/HarnessEligibility.cpp
    src/services/harness/HarnessProcessPool.cpp
    src/services/harness/HarnessChatRun.cpp
    src/services/harness/HarnessChatBackend.cpp
    src/services/llm/ModelRouter.cpp
    src/services/llm/ModelRouter_Live.cpp
    src/services/llm/LlmHarnessBridge.cpp
    PROPERTIES SKIP_UNITY_BUILD_INCLUSION TRUE
)

# Chat Mode run engine (services/agent_tasks), its migration and the Chat Mode
# workspace widgets: file-scope helpers are uniquely named, but new files joining
# a unity batch would re-batch every source after them — keep them out, like v052.
set_source_files_properties(
    src/storage/sqlite/migrations/v059_agent_task_runs.cpp
    src/storage/sqlite/migrations/v063_agent_run_library.cpp
    src/services/agent_tasks/TaskRunTypes.cpp
    src/services/agent_tasks/CloudSseMapping.cpp
    src/services/agent_tasks/TaskRunStore.cpp
    src/services/agent_tasks/TaskRunService.cpp
    src/services/agent_tasks/CloudAgentClient.cpp
    src/services/agent_tasks/CloudTurnExecutor.cpp
    src/services/agent_tasks/CloudTurnDriver.cpp
    src/services/agent_tasks/CloudPlanExecutor.cpp
    src/services/agent_tasks/LocalAgenticExecutor.cpp
    src/services/agent_tasks/LocalAgentEngine.cpp
    src/services/agent_tasks/HarnessRunExecutor.cpp
    src/services/agent_tasks/ArtefactService.cpp
    src/services/agent_tasks/ArtefactLogic.cpp
    src/services/agent_tasks/RunTemplates.cpp
    src/services/agent_tasks/RunTemplateLibrary.cpp
    src/services/agent_tasks/ScheduleLogic.cpp
    src/services/agent_tasks/RunEconomics.cpp
    src/services/agent_tasks/TaskRunScheduler.cpp
    src/screens/chat_mode/ComposerContextBar.cpp
    src/screens/chat_mode/RunListPanel.cpp
    src/screens/chat_mode/RunPlanPanel.cpp
    src/screens/chat_mode/RunActivityView.cpp
    src/screens/chat_mode/RunStatusBar.cpp
    src/screens/chat_mode/RunArtefactsPanel.cpp
    src/screens/chat_mode/ToolResultCard.cpp
    src/screens/chat_mode/NewRunDialog.cpp
    src/screens/chat_mode/RunSchedulesDialog.cpp
    src/screens/chat_mode/RunRequestForm.cpp
    src/screens/chat_mode/ChatMessagePanel.cpp
    src/screens/chat_mode/ChatSessionPanel.cpp
    src/screens/chat_mode/ChatMarkdown.cpp
    src/screens/chat_mode/TranscriptBlocks.cpp
    src/screens/chat_mode/TranscriptView.cpp
    src/screens/chat_mode/ChatComposer.cpp
    src/screens/chat_mode/ChatStartPage.cpp
    src/screens/chat_mode/ChatModeLeftRail.cpp
    src/screens/chat_mode/ChatContextPage.cpp
    PROPERTIES SKIP_UNITY_BUILD_INCLUSION TRUE
)

# Instrument subsystem — shared normalizer + per-broker parsers each carry
# file-scope anonymous-namespace helpers/maps (map_exchange, *_index_map, …);
# keep out of unity to avoid ODR/redefinition clashes when batched together.
set_source_files_properties(
    src/trading/instruments/InstrumentNormalize.cpp
    src/trading/instruments/InstrumentDecompress.cpp
    src/trading/instruments/InstrumentDownload.cpp
    src/trading/instruments/AngelOneInstrumentParser.cpp
    src/trading/instruments/InstrumentSources.cpp
    src/trading/instruments/parsers/NorenSymbolParser.cpp
    src/trading/instruments/parsers/ShoonyaInstrumentSource.cpp
    src/trading/instruments/parsers/FlattradeInstrumentSource.cpp
    src/trading/instruments/parsers/XtsInstrumentParser.cpp
    src/trading/instruments/parsers/UpstoxInstrumentParser.cpp
    src/trading/instruments/parsers/FivePaisaInstrumentParser.cpp
    src/trading/instruments/parsers/KotakInstrumentParser.cpp
    src/trading/instruments/parsers/MotilalInstrumentParser.cpp
    src/trading/instruments/parsers/PaytmInstrumentParser.cpp
    src/trading/instruments/parsers/AliceBlueInstrumentParser.cpp
    src/trading/instruments/parsers/SamcoInstrumentParser.cpp
    src/trading/instruments/parsers/TradejiniInstrumentParser.cpp
    PROPERTIES SKIP_UNITY_BUILD_INCLUSION TRUE
)

# Insight panels (what the data of a tab says as a whole): their charts and the maths behind them.
# Their file-scope names are prefixed, but new files that join a
# batch re-batch every source after them: kept out.
set_source_files_properties(
    src/services/analytics/TableCells.cpp
    src/services/analytics/TableProfile.cpp
    src/services/analytics/PeerComparison.cpp
    src/services/economics/CountryGroups.cpp
    src/services/analytics/GridReading.cpp
    src/services/analytics/BasketDiversity.cpp
    src/services/options/ImpliedDistribution.cpp
    src/services/options/StressSplit.cpp
    src/services/prediction/PredictionEdge.cpp
    src/services/analytics/FlowEvidence.cpp
    src/services/portfolio/DecisionFacts.cpp
    src/services/portfolio/BookFundamentals.cpp
    src/services/markets/CurrencyStrength.cpp
    src/services/portfolio/PortfolioDay.cpp
    src/services/alt_investments/AltInsights.cpp
    src/services/ma_analytics/DealInsights.cpp
    src/services/algo_trading/DeploymentCheck.cpp
    src/services/algo_trading/TestedRules.cpp
    src/algo_engine/PaperBook.cpp
    src/algo_engine/PublicQuoteFeed.cpp
    src/algo_engine/AlgoPaperSelftest.cpp
    src/services/screener/ScreenMap.cpp
    src/services/backtesting/RunEvidence.cpp
    src/services/equity/SurpriseReaction.cpp
    src/services/equity/ReturnSources.cpp
    src/services/equity/FairValueRanges.cpp
    src/services/analytics/SeriesLinks.cpp
    src/services/analytics/CreditOutlook.cpp
    src/services/economics/TradeDependence.cpp
    src/services/wallet/WalletInsight.cpp
    src/services/relationship_map/HolderFlows.cpp
    src/services/geopolitics/EventBrief.cpp
    src/services/equity/PriceBehaviour.cpp
    src/services/news/HeadlineReaction.cpp
    src/services/analytics/YieldCurveMoves.cpp
    src/services/equity/IncomeFlow.cpp
    src/services/equity/CalendarScore.cpp
    src/services/analytics/NormalDay.cpp
    src/services/analytics/ListDynamics.cpp
    src/ui/widgets/algo/TradeEvidencePanel.cpp
    src/services/analytics/TradeSetStats.cpp
    src/ui/widgets/RunComparison.cpp
    src/ui/charts/ScatterChart.cpp
    src/ui/charts/RangeRows.cpp
    src/ui/charts/SankeyChart.cpp
    src/ui/charts/PriceProfileChart.cpp
    src/ui/charts/LiquidityMap.cpp
    src/ui/widgets/InsightList.cpp
    src/services/portfolio/PortfolioDecisions.cpp
    src/services/analytics/SeriesStats.cpp
    src/services/analytics/MarketMicro.cpp
    src/services/analytics/MarketInternals.cpp
    src/services/analytics/SeriesContext.cpp
    src/services/akshare/AkSnapshot.cpp
    PROPERTIES SKIP_UNITY_BUILD_INCLUSION TRUE
)

# Result renderer: file-scope helpers and using-declarations in fincept::ui;
# kept out of unity so they cannot clash with a batch neighbour (and joining a
# batch would re-batch every UI source after them).
set_source_files_properties(
    src/ui/widgets/ResultLayout.cpp
    src/ui/widgets/ResultView.cpp
    src/ui/widgets/DataGridEditor.cpp
    src/ui/widgets/EmptyState.cpp
    src/ui/widgets/ModelBadge.cpp
    src/ui/widgets/LoadingSkeleton.cpp
    src/ui/widgets/AutoLoadPane.cpp
    src/ui/widgets/AutoLoadPolicy.cpp
    src/ui/widgets/AutoLoadGate.cpp
    src/ui/widgets/Requirements.cpp
    src/ui/widgets/RequirementsLive.cpp
    src/ui/widgets/InputMemory.cpp
    src/ui/widgets/ScenarioGrid.cpp
    PROPERTIES SKIP_UNITY_BUILD_INCLUSION TRUE
)

# Report Builder services (data binder, library, send-to-report inbox, Files sync, charts,
# assets, AI drafting, schedules), its worker-thread export writers and the shared "Add to
# Report" widget: file-scope helpers are uniquely prefixed (rdb_, rl_, ri_, rfs_, rcr_, rcc_,
# ras_, rg_, rs_, rzw_, odt_, rmd_, atr_), but new files joining a unity batch would re-batch every source after
# them — keep them out, like the Chat Mode services. (The new Report Builder screen files
# are in the screens block above.)
set_source_files_properties(
    src/services/report_builder/ReportDataBinder.cpp
    src/services/report_builder/ReportLibrary.cpp
    src/services/report_builder/ReportInbox.cpp
    src/services/report_builder/ReportFileSync.cpp
    src/services/report_builder/ReportChartRenderer.cpp
    src/services/report_builder/ReportChartCache.cpp
    src/services/report_builder/ReportAssets.cpp
    src/services/report_builder/ReportAiSession.cpp
    src/services/report_builder/ReportAiLlmBackend.cpp
    src/services/report_builder/ReportRegenerator.cpp
    src/services/report_builder/ReportScheduler.cpp
    src/services/report_builder/ReportDocxWriter.cpp
    src/services/report_builder/ReportWorkbook.cpp
    src/services/report_builder/ReportWorkbook_Xlsx.cpp
    src/core/report/ReportZipWriter.cpp
    src/core/report/ReportOdtWriter.cpp
    src/core/report/ReportMarkdownWriter.cpp
    src/ui/widgets/report/AddToReportButton.cpp
    PROPERTIES SKIP_UNITY_BUILD_INCLUSION TRUE
)

# M&A Analytics / Alternative Investments workbench (MA-3..MA-9, A3..A10) shared pieces: the
# two-axis sensitivity grid (X2), the company snapshot service (X5), the Alt services and stores and
# their migration. File-scope helpers are uniquely prefixed (sens_, snap_, alt_svc_, alt_dd_,
# alt_hold_, v064), but new files joining a unity batch would re-batch every source after them.
set_source_files_properties(
    src/ui/widgets/SensitivityTable.cpp
    src/services/company_snapshot/CompanySnapshotService.cpp
    src/services/alt_investments/AltInvestmentsService.cpp
    src/services/alt_investments/AltDdStore.cpp
    src/services/alt_investments/AltHoldingStore.cpp
    src/services/alt_investments/AltFundStore.cpp
    src/services/ma_analytics/MaCaseStore.cpp
    src/storage/sqlite/migrations/v064_ma_alt_workbench.cpp
    PROPERTIES SKIP_UNITY_BUILD_INCLUSION TRUE
)

# Notes board storage (v066 + its repository) and the shared dense-screen bars (ui::ScreenCommandBar,
# ui::ScreenStatusBar). File-scope helpers are uniquely prefixed (nbr_, v066, cb_, sbar_), but new files
# joining a unity batch would re-batch every source after them.
set_source_files_properties(
    src/storage/sqlite/migrations/v066_notes_board.cpp
    src/storage/sqlite/migrations/v067_order_latency.cpp
    src/storage/sqlite/migrations/v068_paper_gtt.cpp
    src/storage/repositories/NoteBoardRepository.cpp
    src/storage/sqlite/migrations/v069_research_desk.cpp
    src/storage/repositories/ResearchDeskRepository.cpp
    src/services/screener/ScreenWatchService.cpp
    src/services/equity/CalendarItem.cpp
    src/services/equity/CalendarReminderService.cpp
    src/services/equity/CompanyDatesService.cpp
    src/services/equity/SavedValuation.cpp
    src/services/equity/ValuationLibrary.cpp
    src/services/equity/SectorBenchmark.cpp
    src/services/equity/ValuationWorkbook.cpp
    src/services/equity/ValuationWorkbook_Xlsx.cpp
    src/services/news/NewsRuleService.cpp
    src/services/news/NewsVolumeBaseline.cpp
    src/storage/sqlite/migrations/v072_algo_deployment_state.cpp
    src/storage/sqlite/migrations/v073_iv_history_expiry.cpp
    src/storage/sqlite/migrations/v075_trading_desk.cpp
    # Trade journal: recorded executions, the trades made of them, what they cost.
    src/storage/sqlite/migrations/v077_trade_journal.cpp
    src/storage/repositories/TradeJournalRepository.cpp
    src/services/trade_journal/JournalKeys.cpp
    src/services/trade_journal/JournalTrades.cpp
    src/services/trade_journal/JournalExecution.cpp
    src/services/trade_journal/JournalStats.cpp
    src/services/trade_journal/JournalFills.cpp
    src/services/trade_journal/JournalFiles.cpp
    src/services/trade_journal/TradeJournalService.cpp
    src/trading/charges/TradeCharges.cpp
    src/trading/charges/BrokeragePlans.cpp
    src/algo_engine/DeploymentStateStore.cpp
    src/ui/widgets/ScreenCommandBar.cpp
    src/ui/widgets/ScreenStatusBar.cpp
    # ui::FlowLayout / ui::KeySortProxy (file-scope helpers prefixed ksp_): kept out for the same reason.
    src/ui/widgets/FlowLayout.cpp
    src/ui/widgets/KeySortProxy.cpp
    PROPERTIES SKIP_UNITY_BUILD_INCLUSION TRUE
)

# Header search box (ui/navigation/search) and the command registry (core/command). File-scope helpers
# are uniquely prefixed (sd_, sa_, si_, ss_, sc_, cb_, crk_, cph_, cs_, creg_, rl_), but new files joining
# a unity batch would re-batch every source after them.
set_source_files_properties(
    src/ui/navigation/CommandBar.cpp
    src/ui/navigation/search/SearchActions.cpp
    src/ui/navigation/search/SearchController.cpp
    src/ui/navigation/search/SearchDelegate.cpp
    src/ui/navigation/search/SearchField.cpp
    src/ui/navigation/search/SearchInstruments.cpp
    src/ui/navigation/search/SearchModel.cpp
    src/ui/navigation/search/SearchPopup.cpp
    src/ui/navigation/search/SearchSources.cpp
    src/core/command/CommandRegistry.cpp
    src/core/command/CommandRank.cpp
    src/core/command/CommandPhrase.cpp
    src/core/command/CommandUsage.cpp
    src/core/command/CommandIndex.cpp
    src/core/command/CommandSeed.cpp
    PROPERTIES SKIP_UNITY_BUILD_INCLUSION TRUE
)

# Notification delivery decision + send path, LLM model-list parse. File-scope helpers are uniquely
# prefixed (delivery_), but new files joining a unity batch would re-batch every source after them.
set_source_files_properties(
    src/services/notifications/providers/DeliveryOutcome.cpp
    src/services/notifications/providers/ProviderHttp.cpp
    src/services/notifications/NotificationOutbox.cpp
    src/services/llm/ModelListParse.cpp
    src/services/llm/OwnDataLoader.cpp
    src/services/ai_quant_lab/SeriesCsv.cpp
    src/services/ai_quant_lab/SignalChurn.cpp
    src/services/ai_quant_lab/ViewShift.cpp
    src/services/ai_quant_lab/SeriesFile.cpp
    src/services/llm/ChatMediaStore.cpp
    src/services/llm/LlmChatMedia.cpp
    src/services/llm/LlmCostLedger.cpp
    src/services/quantlib/QuantLibMarketData.cpp
    PROPERTIES SKIP_UNITY_BUILD_INCLUSION TRUE
)

# Storage repositories: each defines kCols — safe to batch in groups of 3
set_source_files_properties(
    src/storage/repositories/AgentConfigRepository.cpp
    src/storage/repositories/ChatRepository.cpp
    src/storage/repositories/ContextRecordingRepository.cpp
    src/storage/repositories/DashboardLayoutRepository.cpp
    src/storage/repositories/DataSourceRepository.cpp
    src/storage/repositories/LlmConfigRepository.cpp
    src/storage/repositories/McpServerRepository.cpp
    src/storage/repositories/NewsMonitorRepository.cpp
    src/storage/repositories/NewsArticleRepository.cpp
    src/storage/repositories/NewsAnalyticsRepository.cpp
    src/storage/repositories/RssFeedRepository.cpp
    src/storage/repositories/NotesRepository.cpp
    src/storage/repositories/PaperTradingRepository.cpp
    src/storage/repositories/PortfolioHoldingsRepository.cpp
    src/storage/repositories/PortfolioRepository.cpp
    src/storage/repositories/ReportRepository.cpp
    src/storage/repositories/SettingsRepository.cpp
    src/storage/repositories/WatchlistRepository.cpp
    src/storage/repositories/ScanWatchRepository.cpp
    src/storage/repositories/ScanEventRepository.cpp
    src/storage/repositories/WorkflowRepository.cpp
    src/storage/repositories/CustomIndexRepository.cpp
    src/storage/repositories/DataMappingRepository.cpp
    PROPERTIES UNITY_BUILD_BATCH_SIZE 3
)

# ── Edition identity ──────────────────────────────────────────────────────────
# Every per-user / machine-wide name this build gives the OS derives from
# FINCEPT_EDITION_ID: the data root, the QSettings store (registry key / .conf /
# plist), the single-instance key, the desktop entry, icon and AppStream id, the
# macOS bundle id and the installer's Start Menu folder. src/core/config/
# EditionIdentity.h receives the same values as compile definitions, and the
# packaging files are checked against them below, so code and packaging cannot
# drift. A separate private build of Fincept Terminal uses com.fincept.terminal,
# Fincept/FinceptTerminal and fincept-terminal(.desktop); releases of this
# terminal used them too, which made the two corrupt each other's data. None of
# the derived names can equal those, and none depends on the version.
set(FINCEPT_EDITION_ID "community" CACHE STRING
    "Edition id: names this build's data root, settings store, desktop entry and bundle id")
if(NOT FINCEPT_EDITION_ID MATCHES "^[a-z][a-z0-9]*$")
    message(FATAL_ERROR "FINCEPT_EDITION_ID='${FINCEPT_EDITION_ID}' must be lower-case letters and digits, "
                        "starting with a letter")
endif()
string(SUBSTRING "${FINCEPT_EDITION_ID}" 0 1 _fincept_ed_head)
string(SUBSTRING "${FINCEPT_EDITION_ID}" 1 -1 _fincept_ed_tail)
string(TOUPPER "${_fincept_ed_head}" _fincept_ed_head)
set(FINCEPT_EDITION_CAMEL "${_fincept_ed_head}${_fincept_ed_tail}")                  # Community
set(FINCEPT_EDITION_DATA_DIR_NAME "com.fincept.terminal.${FINCEPT_EDITION_ID}")      # data root folder
# Not "Fincept": the private build's uninstaller deletes HKCU\Software\Fincept
# and ~/.cache/Fincept recursively.
set(FINCEPT_EDITION_SETTINGS_ORG "Fincept${FINCEPT_EDITION_CAMEL}")                  # QSettings organization
set(FINCEPT_EDITION_SETTINGS_APP "FinceptTerminal${FINCEPT_EDITION_CAMEL}")          # QSettings app, WM_CLASS
set(FINCEPT_EDITION_DESKTOP_ID "fincept-terminal-${FINCEPT_EDITION_ID}")             # .desktop / icon / app_id
set(FINCEPT_EDITION_BUNDLE_ID "com.fincept.terminal.${FINCEPT_EDITION_ID}")          # macOS, AppStream, IFW
# The Flatpak app id is already published (release .flatpak bundles); changing
# it would strand every installed user's sandbox data. It stays, and the
# sandbox (one per app id) plus the edition data root inside it isolate it.
set(FINCEPT_EDITION_FLATPAK_ID "in.fincept.FinceptTerminal")
set(FINCEPT_EDITION_SHORTCUT_NAME "Fincept Terminal ${FINCEPT_EDITION_CAMEL}")       # Start Menu folder / desktop link
set(FINCEPT_EDITION_APP_BUNDLE_NAME "${FINCEPT_EDITION_SHORTCUT_NAME}")               # macOS .app name in the DMG
# The private build's .deb is "fincept-terminal" in /opt/fincept-terminal with
# /usr/bin/fincept-terminal: one shared package name made dpkg replace either
# edition with the other.
set(FINCEPT_EDITION_LINUX_PACKAGE "fincept-terminal-${FINCEPT_EDITION_ID}")          # .deb name, /usr/bin launcher
set(FINCEPT_EDITION_LINUX_PREFIX "/opt/${FINCEPT_EDITION_LINUX_PACKAGE}")            # .deb install prefix
set(FINCEPT_EDITION_TEMP_PREFIX "fincept-${FINCEPT_EDITION_ID}")                     # instance socket, boot log, screenshots
set(FINCEPT_EDITION_MCP_SERVER_NAME "fincept_${FINCEPT_EDITION_ID}")                 # MCP client config entry
foreach(_fincept_shared "com.fincept.terminal" "Fincept" "FinceptTerminal" "fincept-terminal"
                        "/opt/fincept-terminal" "fincept" "fincept_terminal" "Fincept Terminal")
    foreach(_fincept_name FINCEPT_EDITION_DATA_DIR_NAME FINCEPT_EDITION_SETTINGS_ORG FINCEPT_EDITION_SETTINGS_APP
                          FINCEPT_EDITION_DESKTOP_ID FINCEPT_EDITION_BUNDLE_ID FINCEPT_EDITION_APP_BUNDLE_NAME
                          FINCEPT_EDITION_LINUX_PACKAGE FINCEPT_EDITION_LINUX_PREFIX FINCEPT_EDITION_TEMP_PREFIX
                          FINCEPT_EDITION_MCP_SERVER_NAME)
        if("${${_fincept_name}}" STREQUAL "${_fincept_shared}")
            message(FATAL_ERROR "${_fincept_name}='${${_fincept_name}}' is a name the private build uses")
        endif()
    endforeach()
endforeach()
# Static packaging files that must carry the derived names (fail at configure
# time instead of shipping a desktop entry or installer that points elsewhere).
foreach(_fincept_check
        "packaging/linux/fincept-terminal.desktop|StartupWMClass=${FINCEPT_EDITION_SETTINGS_APP}"
        "packaging/linux/fincept-terminal.desktop|Icon=${FINCEPT_EDITION_DESKTOP_ID}"
        "packaging/linux/fincept-terminal.appdata.xml|<id>${FINCEPT_EDITION_BUNDLE_ID}</id>"
        "packaging/linux/fincept-terminal.appdata.xml|${FINCEPT_EDITION_DESKTOP_ID}.desktop</launchable>"
        "packaging/flatpak/in.fincept.FinceptTerminal.desktop|StartupWMClass=${FINCEPT_EDITION_SETTINGS_APP}"
        "packaging/installer/packages/com.fincept.terminal.core/meta/installscript.qs|${FINCEPT_EDITION_DESKTOP_ID}.desktop"
        "packaging/installer/packages/com.fincept.terminal.core/meta/installscript.qs|${FINCEPT_EDITION_SHORTCUT_NAME}.lnk"
        "packaging/installer/packages/com.fincept.terminal.core/meta/installscript.qs|${FINCEPT_EDITION_DATA_DIR_NAME}"
        "packaging/uninstall/uninstall.sh|PKG_NAME=\"${FINCEPT_EDITION_LINUX_PACKAGE}\""
        "packaging/uninstall/uninstall.sh|APP_ID=\"${FINCEPT_EDITION_BUNDLE_ID}\""
        "packaging/uninstall/uninstall.sh|MAC_APP_NAME=\"${FINCEPT_EDITION_APP_BUNDLE_NAME}.app\""
        "scripts/fincept_paths.py|EDITION_DATA_DIR_NAME = \"${FINCEPT_EDITION_DATA_DIR_NAME}\""
        # Release pipeline files live beside fincept-qt/ and are checked only
        # when present (a Flatpak or tarball build may carry fincept-qt/ alone).
        "?../.github/workflows/release.yml|PREFIX=\"${FINCEPT_EDITION_LINUX_PREFIX}\""
        "?../.github/workflows/release.yml|LAUNCHER=\"${FINCEPT_EDITION_LINUX_PACKAGE}\""
        "?../.github/workflows/release.yml|Package: ${FINCEPT_EDITION_LINUX_PACKAGE}"
        "?../.github/workflows/release.yml|/usr/bin/${FINCEPT_EDITION_LINUX_PACKAGE}"
        "?../.github/workflows/release.yml|${FINCEPT_EDITION_APP_BUNDLE_NAME}.app")
    string(REPLACE "|" ";" _fincept_check "${_fincept_check}")
    list(GET _fincept_check 0 _fincept_file)
    list(GET _fincept_check 1 _fincept_text)
    if(_fincept_file MATCHES "^\\?")
        string(SUBSTRING "${_fincept_file}" 1 -1 _fincept_file)
        if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_fincept_file}")
            continue()
        endif()
    endif()
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/${_fincept_file}" _fincept_content)
    string(FIND "${_fincept_content}" "${_fincept_text}" _fincept_at)
    if(_fincept_at EQUAL -1)
        message(FATAL_ERROR "Edition identity: ${_fincept_file} does not contain '${_fincept_text}' "
                            "(FINCEPT_EDITION_ID=${FINCEPT_EDITION_ID}) — update the packaging file")
    endif()
endforeach()
message(STATUS "Edition: ${FINCEPT_EDITION_ID} (data root ${FINCEPT_EDITION_DATA_DIR_NAME}, "
               "settings ${FINCEPT_EDITION_SETTINGS_ORG}/${FINCEPT_EDITION_SETTINGS_APP}, "
               "desktop id ${FINCEPT_EDITION_DESKTOP_ID}, bundle id ${FINCEPT_EDITION_BUNDLE_ID})")

# ── Executable ────────────────────────────────────────────────────────────────
# WIN32     — suppress console window on Windows
# MACOSX_BUNDLE — create a proper .app bundle on macOS
if(WIN32)
    set(_FINCEPT_EXE_FLAGS WIN32)
    # Generate app.rc from app.rc.in so FILEVERSION / PRODUCTVERSION / string
    # table reflect the project() VERSION. Without this the exe's PE version
    # resource is 0.0.0.0 and Windows Error Reporting cannot triage crashes
    # by app version (see issue #215). The .ico reference is relative to the
    # generated file's directory, so copy fincept.ico next to it.
    set(FINCEPT_VER_MAJOR ${PROJECT_VERSION_MAJOR})
    set(FINCEPT_VER_MINOR ${PROJECT_VERSION_MINOR})
    set(FINCEPT_VER_PATCH ${PROJECT_VERSION_PATCH})
    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/app.rc.in"
        "${CMAKE_CURRENT_BINARY_DIR}/app.rc"
        @ONLY)
    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/fincept.ico"
        "${CMAKE_CURRENT_BINARY_DIR}/fincept.ico"
        COPYONLY)
    set(_FINCEPT_PLATFORM_SOURCES "${CMAKE_CURRENT_BINARY_DIR}/app.rc")
elseif(APPLE)
    set(_FINCEPT_EXE_FLAGS MACOSX_BUNDLE)
    set(_FINCEPT_PLATFORM_SOURCES "")
else()
    set(_FINCEPT_EXE_FLAGS "")
    set(_FINCEPT_PLATFORM_SOURCES "")
endif()

add_executable(FinceptTerminal ${_FINCEPT_EXE_FLAGS}
    ${_FINCEPT_QRC_SOURCES}
    ${CORE_SOURCES}
    ${NETWORK_SOURCES}
    ${DATAHUB_SOURCES}
    ${AUTH_SOURCES}
    ${STORAGE_SOURCES}
    ${PYTHON_SOURCES}
    ${LLM_SERVICE_SOURCES}
    ${AI_CHAT_SCREEN_SOURCES}
    ${MCP_SOURCES}
    ${TRADING_SOURCES}
    ${ALGO_ENGINE_SOURCES}
    ${SERVICE_SOURCES}
    ${UI_SOURCES}
    ${SCREEN_SOURCES}
    ${APP_SOURCES}
    src/services/updater/UpdateService.cpp
    src/services/updater/UpdateManifest.cpp
    src/services/updater/InstallContext.cpp
    src/services/updater/UpdateDownloader.cpp
    src/services/updater/UpdateInstaller.cpp
    ${_FINCEPT_UPDATER_PLATFORM_SOURCES}
    ${_FINCEPT_PLATFORM_SOURCES}
)

target_include_directories(FinceptTerminal PRIVATE
    src
)



# ── Translations (.ts → .qm → resources) ──────────────────────────────────────
# Hand-authored .ts files under translations/ are compiled to .qm at build time
# (lrelease) and embedded in the Qt resource system at :/i18n/fincept_<locale>.qm.
# LanguageManager loads them by that path at runtime. We deliberately use
# qt6_add_lrelease (not qt6_add_translations) so lupdate never runs against the
# source tree — the .ts files are the source of truth and must not be auto-
# rewritten by scanning the C++. English is the source language; no .qm exists
# for it and LanguageManager falls back to the in-source tr() literals.
set(FINCEPT_TS_FILES
    translations/fincept_zh_CN.ts
    translations/fincept_zh_HK.ts
    translations/fincept_zh_TW.ts
    translations/fincept_id_ID.ts
    translations/fincept_vi_VN.ts
    translations/fincept_tr_TR.ts
    translations/fincept_de_DE.ts
    translations/fincept_pt_BR.ts
    translations/fincept_es_ES.ts
    translations/fincept_fr_FR.ts
    translations/fincept_it_IT.ts
    translations/fincept_ko_KR.ts
    translations/fincept_ru_RU.ts
    translations/fincept_ms_MY.ts
)
qt6_add_lrelease(FinceptTerminal
    TS_FILES ${FINCEPT_TS_FILES}
    QM_FILES_OUTPUT_VARIABLE FINCEPT_QM_FILES
    OPTIONS -removeidentical
)
# One resource per language: rcc writes C++ source, and with all of them in one file (some 100 MB) a
# compiler runs out of memory. Compiled alone, never in a unity batch (see _FINCEPT_QRC_FILES).
foreach(_fincept_qm IN LISTS FINCEPT_QM_FILES)
    get_filename_component(_fincept_lang "${_fincept_qm}" NAME_WE)
    qt6_add_resources(FinceptTerminal "i18n_${_fincept_lang}"
        PREFIX "/i18n"
        BASE "${CMAKE_CURRENT_BINARY_DIR}"
        FILES "${_fincept_qm}"
    )
    set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/.qt/rcc/qrc_i18n_${_fincept_lang}.cpp"
        PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON SKIP_AUTOGEN ON SKIP_PRECOMPILE_HEADERS ON)
endforeach()

# ── Optional translator-refresh target (manual) ───────────────────────────────
# Run with:
#   cmake --build build/win-release --target update_translations
# Scans the C++ source for tr() / QT_TRANSLATE_NOOP() calls and merges any
# new strings into the .ts files as <translation type="unfinished"/>. Hand-
# authored translations are preserved; only new source entries are appended.
#
# This target is intentionally NOT part of the default build — running it on
# every compile would race with manual edits and clutter diffs. Contributors
# invoke it on demand when they add new tr() calls.
qt6_add_lupdate(FinceptTerminal
    TS_FILES ${FINCEPT_TS_FILES}
    LUPDATE_TARGET update_translations
    NO_GLOBAL_TARGET
    OPTIONS -no-obsolete -locations none
)

# ── macOS bundle properties ───────────────────────────────────────────────────
if(APPLE)
    set_target_properties(FinceptTerminal PROPERTIES
        MACOSX_BUNDLE_GUI_IDENTIFIER    "${FINCEPT_EDITION_BUNDLE_ID}"
        MACOSX_BUNDLE_BUNDLE_NAME       "Fincept Terminal"
        MACOSX_BUNDLE_BUNDLE_VERSION    "${CMAKE_PROJECT_VERSION}"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${CMAKE_PROJECT_VERSION}"
        MACOSX_BUNDLE_ICON_FILE         "fincept.icns"
        MACOSX_BUNDLE_COPYRIGHT         "Copyright © 2025 Fincept Corporation"
    )
    # Copy .icns into the bundle Resources folder at build time
    set(_FINCEPT_ICNS "${CMAKE_CURRENT_SOURCE_DIR}/resources/fincept.icns")
    if(EXISTS "${_FINCEPT_ICNS}")
        target_sources(FinceptTerminal PRIVATE "${_FINCEPT_ICNS}")
        set_source_files_properties("${_FINCEPT_ICNS}"
            PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")
    else()
        message(WARNING "macOS icon not found at ${_FINCEPT_ICNS} — app will show generic icon. "
                        "Generate it with: iconutil -c icns -o resources/fincept.icns <iconset>")
    endif()
endif()

# ── macOS Qt deployment (equivalent of windeployqt) ──────────────────────────
if(APPLE AND DEPLOY_QT)
    find_program(MACDEPLOYQT_EXECUTABLE macdeployqt
        HINTS "${Qt6_DIR}/../../../bin"
              "$ENV{QTDIR}/bin"
    )
    if(MACDEPLOYQT_EXECUTABLE)
        add_custom_command(TARGET FinceptTerminal POST_BUILD
            COMMAND "${MACDEPLOYQT_EXECUTABLE}"
                "$<TARGET_BUNDLE_DIR:FinceptTerminal>"
                -no-strip -always-overwrite
            COMMENT "Running macdeployqt to bundle Qt frameworks..."
        )
        # Remove unused SQL driver plugins that reference libraries not present
        # on typical macOS installs (ODBC, PostgreSQL, Mimer). These cause
        # harmless but noisy "ERROR: no file at ..." warnings from macdeployqt.
        add_custom_command(TARGET FinceptTerminal POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E rm -f
                "$<TARGET_BUNDLE_DIR:FinceptTerminal>/Contents/PlugIns/sqldrivers/libqsqlodbc.dylib"
                "$<TARGET_BUNDLE_DIR:FinceptTerminal>/Contents/PlugIns/sqldrivers/libqsqlpsql.dylib"
                "$<TARGET_BUNDLE_DIR:FinceptTerminal>/Contents/PlugIns/sqldrivers/libqsqlmimer.dylib"
            COMMENT "Removing unused SQL driver plugins (ODBC/PostgreSQL/Mimer)..."
        )
    else()
        message(WARNING "macdeployqt not found — Qt frameworks will not be bundled. "
                        "Pass -DCMAKE_PREFIX_PATH=<Qt install dir> to help CMake find it.")
    endif()
endif()

# Precompiled header — Qt + std headers parsed once, reused across all TUs
# QDebug excluded — it adds overhead in Release and is only needed for debugging
target_precompile_headers(FinceptTerminal PRIVATE
    # ── Core Qt objects ───────────────────────────────────────────────────────
    <QObject>
    <QWidget>
    <QString>
    <QStringList>
    <QByteArray>
    <QList>
    <QVector>
    <QMap>
    <QHash>
    <QSet>
    <QVariant>
    <QPointer>
    # ── JSON ──────────────────────────────────────────────────────────────────
    <QJsonObject>
    <QJsonArray>
    <QJsonDocument>
    <QJsonValue>
    # ── Layouts ───────────────────────────────────────────────────────────────
    <QVBoxLayout>
    <QHBoxLayout>
    <QGridLayout>
    <QFormLayout>
    <QStackedLayout>
    # ── Common widgets ────────────────────────────────────────────────────────
    <QLabel>
    <QPushButton>
    <QToolButton>
    <QLineEdit>
    <QPlainTextEdit>
    <QTextEdit>
    <QComboBox>
    <QSpinBox>
    <QDoubleSpinBox>
    <QCheckBox>
    <QRadioButton>
    <QSlider>
    <QProgressBar>
    <QScrollArea>
    <QScrollBar>
    <QFrame>
    <QSplitter>
    <QTabWidget>
    <QStackedWidget>
    <QTableWidget>
    <QTableView>
    <QTreeWidget>
    <QTreeView>
    <QListWidget>
    <QListView>
    <QGroupBox>
    <QMessageBox>
    <QDialog>
    <QHeaderView>
    <QAbstractItemView>
    # ── Item models ───────────────────────────────────────────────────────────
    <QStandardItemModel>
    <QStandardItem>
    <QSortFilterProxyModel>
    # ── Timers & dates ────────────────────────────────────────────────────────
    <QTimer>
    <QDateTime>
    <QDate>
    <QTime>
    # ── Network ───────────────────────────────────────────────────────────────
    <QNetworkAccessManager>
    <QNetworkRequest>
    <QNetworkReply>
    <QUrl>
    <QUrlQuery>
    # ── Concurrency & process ─────────────────────────────────────────────────
    <QProcess>
    <QtConcurrent/QtConcurrent>
    <QThread>
    <QMutex>
    <QMutexLocker>
    <QReadWriteLock>
    <QAtomicInt>
    <QFuture>
    <QFutureWatcher>
    # ── I/O & paths ───────────────────────────────────────────────────────────
    <QSettings>
    <QStandardPaths>
    <QDir>
    <QFile>
    <QFileInfo>
    <QSaveFile>
    <QTemporaryFile>
    <QIODevice>
    # ── Graphics & painting ───────────────────────────────────────────────────
    <QPainter>
    <QPen>
    <QBrush>
    <QColor>
    <QFont>
    <QFontMetrics>
    <QPixmap>
    <QIcon>
    <QPalette>
    <QCursor>
    # ── Events ───────────────────────────────────────────────────────────────
    <QEvent>
    <QKeyEvent>
    <QMouseEvent>
    <QResizeEvent>
    <QWheelEvent>
    # ── Charts (Qt6::Charts — required dep) ──────────────────────────────────
    <QChart>
    <QChartView>
    <QLineSeries>
    <QBarSeries>
    <QBarSet>
    <QValueAxis>
    <QDateTimeAxis>
    <QBarCategoryAxis>
    # ── Multimedia (always available — required dep) ───────────────────────────
    <QAudioFormat>
    <QMediaDevices>
    # ── Misc Qt ──────────────────────────────────────────────────────────────
    <QUuid>
    <QRegularExpression>
    <QSqlQuery>
    <QApplication>
    <QAbstractScrollArea>
    # ── std ──────────────────────────────────────────────────────────────────
    <functional>
    <memory>
    <vector>
    <string>
    <optional>
    <variant>
    <atomic>
    <mutex>
    <algorithm>
    <numeric>
    <cmath>
    <cstdint>
    <utility>
    <tuple>
    <array>
    <span>
)

# ── OpenSSL — needed for Google Sheets JWT signing ────────────────────────────
# OPENSSL_ROOT_DIR can be set via:
#   - cmake -DOPENSSL_ROOT_DIR=<path>          (CI: passed from workflow)
#   - environment variable OPENSSL_ROOT_DIR    (CI: set by setup-openssl action)
#   - vcpkg on dev machine (auto-detected below if not already set)
if(WIN32 AND NOT OPENSSL_ROOT_DIR AND NOT DEFINED ENV{OPENSSL_ROOT_DIR})
    # Dev machine vcpkg fallback
    if(DEFINED ENV{VCPKG_INSTALLED_DIR} AND EXISTS "$ENV{VCPKG_INSTALLED_DIR}/x64-windows/lib/libcrypto.lib")
        set(OPENSSL_ROOT_DIR "$ENV{VCPKG_INSTALLED_DIR}/x64-windows" CACHE PATH "" FORCE)
    elseif(DEFINED ENV{VCPKG_ROOT} AND EXISTS "$ENV{VCPKG_ROOT}/installed/x64-windows/lib/libcrypto.lib")
        set(OPENSSL_ROOT_DIR "$ENV{VCPKG_ROOT}/installed/x64-windows" CACHE PATH "" FORCE)
    elseif(EXISTS "C:/windowsdisk/fincept-cpp/vcpkg_installed/x64-windows/lib/libcrypto.lib")
        set(OPENSSL_ROOT_DIR "C:/windowsdisk/fincept-cpp/vcpkg_installed/x64-windows" CACHE PATH "" FORCE)
    endif()
endif()

if(OPENSSL_ROOT_DIR)
    message(STATUS "OPENSSL_ROOT_DIR: ${OPENSSL_ROOT_DIR}")
endif()

find_package(OpenSSL REQUIRED)
message(STATUS "OpenSSL found: ${OPENSSL_VERSION} — include: ${OPENSSL_INCLUDE_DIR}")

# zlib: gzip (Upstox master) + zip (Shoonya symbol masters) decompression.
# See trading/instruments/InstrumentDecompress.cpp. System zlib on macOS/Linux,
# Qt-bundled on Windows.
if(WIN32)
    find_package(Qt6ZlibPrivate REQUIRED)
    message(STATUS "Using Qt bundled Zlib")
else()
    find_package(ZLIB REQUIRED)
    message(STATUS "ZLIB found: ${ZLIB_VERSION_STRING}")
endif()
# ── macOS: make Qt's openssl TLS plugin discoverable ─────────────────────────
# Qt's libqopensslbackend.dylib only searches /usr/local/lib, /opt/local/lib,
# /sw/lib, /usr/lib and Qt's own lib dir for libssl/libcrypto. Homebrew on
# Apple Silicon installs to /opt/homebrew which Qt does not search, so the
# openssl plugin fails to register and Qt falls back to the deprecated Apple
# SecureTransport backend — which double-frees in SSLWrite during QWebSocket
# close and crashes the crypto tab.
#
# Symlink the OpenSSL dylibs from OPENSSL_ROOT_DIR into Qt's lib dir at
# configure time so the openssl plugin loads and `QT_TLS_BACKEND=openssl`
# (set in main.cpp) actually takes effect. Runs at configure (idempotent),
# so it survives clean checkouts and Qt updates.
if(APPLE AND OPENSSL_ROOT_DIR)
    cmake_path(GET Qt6_DIR PARENT_PATH _ft_qt_cmake_dir)            # .../lib/cmake
    cmake_path(GET _ft_qt_cmake_dir PARENT_PATH _ft_qt_lib_dir)     # .../lib
    set(_ft_openssl_libs
        libcrypto.dylib       libssl.dylib
        libcrypto.3.dylib     libssl.3.dylib
    )
    foreach(_ft_lib IN LISTS _ft_openssl_libs)
        set(_ft_src "${OPENSSL_ROOT_DIR}/lib/${_ft_lib}")
        set(_ft_dst "${_ft_qt_lib_dir}/${_ft_lib}")
        if(EXISTS "${_ft_src}" AND NOT EXISTS "${_ft_dst}")
            execute_process(
                COMMAND "${CMAKE_COMMAND}" -E create_symlink "${_ft_src}" "${_ft_dst}"
                RESULT_VARIABLE _ft_rc
            )
            if(_ft_rc EQUAL 0)
                message(STATUS "Symlinked ${_ft_lib} into Qt lib dir for TLS plugin discovery")
            endif()
        endif()
    endforeach()
endif()

target_include_directories(FinceptTerminal PRIVATE
    "${OPENSSL_INCLUDE_DIR}"
    "${md4c_SOURCE_DIR}/src"
)
target_link_libraries(FinceptTerminal PRIVATE
    Qt6::Widgets
    Qt6::Charts
    Qt6::PrintSupport
    Qt6::Network
    Qt6::Sql
    Qt6::Concurrent
    Qt6::Multimedia
    QXlsx::QXlsx
    qgeoview
    md4c
    md4c-html
    qtadvanceddocking-qt6
    OpenSSL::SSL
    OpenSSL::Crypto
    fincept_ed25519
)

if(FINCEPT_HAS_ARROW_PARQUET)
    target_compile_definitions(FinceptTerminal PRIVATE FINCEPT_HAS_ARROW_PARQUET=1)
    if(TARGET Parquet::parquet_shared AND TARGET Arrow::arrow_shared)
        target_link_libraries(FinceptTerminal PRIVATE Parquet::parquet_shared Arrow::arrow_shared)
    else()
        target_link_libraries(FinceptTerminal PRIVATE Parquet::parquet_static Arrow::arrow_static)
    endif()
endif()
if(WIN32)
    target_link_libraries(FinceptTerminal PRIVATE Qt6::ZlibPrivate)
else()
    target_link_libraries(FinceptTerminal PRIVATE ZLIB::ZLIB)
endif()

# Live theme / font switching rewrites the stylesheet of every existing widget.
# With the QtWidgets private headers it does so without a style recalculation
# per widget (one for the whole application instead) — see
# src/ui/theme/ThemeRestyle.cpp. Without them it falls back to the public API,
# which is correct but several times slower.
if(TARGET Qt6::WidgetsPrivate)
    target_link_libraries(FinceptTerminal PRIVATE Qt6::WidgetsPrivate)
    target_compile_definitions(FinceptTerminal PRIVATE FINCEPT_HAS_WIDGETS_PRIVATE=1)
endif()
# SecureStorage stores credentials as SQLite + AES-256-GCM (OpenSSL) on every
# platform. The row key is a random DEK wrapped by a platform key: DPAPI on
# Windows (crypt32, below), PBKDF2 over the machine seed elsewhere. See
# storage/secure/SecureStorage.cpp.

# Windows: dbghelp for the crash-handler minidump writer (see
# src/core/crash/CrashHandler.cpp); crypt32 for the DPAPI
# CryptProtectData/CryptUnprotectData pair that wraps the SecureStorage DEK.
if(WIN32)
    # wintrust: Authenticode check of a downloaded installer (UpdateInstaller_win.cpp).
    target_link_libraries(FinceptTerminal PRIVATE dbghelp crypt32 wintrust)
    # A linker map next to the executable: lets the module+offset frames in
    # <logs>/ui_stalls.log (src/core/debug/UiStallMonitor.cpp) be resolved to
    # function names without shipping a PDB.
    if(MSVC)
        target_link_options(FinceptTerminal PRIVATE /MAP:$<TARGET_FILE_DIR:FinceptTerminal>/FinceptTerminal.map)
    endif()
endif()

# Copy OpenSSL DLLs to build output — Windows only
if(WIN32)
    get_target_property(OPENSSL_CRYPTO_DLL OpenSSL::Crypto IMPORTED_LOCATION)
    get_target_property(OPENSSL_SSL_DLL    OpenSSL::SSL    IMPORTED_LOCATION)

    # IMPORTED_LOCATION may point to the .lib on Windows — find the matching .dll
    if(OPENSSL_CRYPTO_DLL MATCHES "\\.lib$" OR NOT OPENSSL_CRYPTO_DLL)
        # Search common locations for the DLL
        find_file(OPENSSL_CRYPTO_DLL_FILE
            NAMES libcrypto-3-x64.dll libcrypto-3.dll libcrypto.dll
            HINTS
                "${OPENSSL_ROOT_DIR}/bin"
                "$ENV{QT_ROOT_DIR}/bin"
                "C:/Program Files/OpenSSL/bin"
                "C:/Program Files/OpenSSL-Win64/bin"
        )
        find_file(OPENSSL_SSL_DLL_FILE
            NAMES libssl-3-x64.dll libssl-3.dll libssl.dll
            HINTS
                "${OPENSSL_ROOT_DIR}/bin"
                "$ENV{QT_ROOT_DIR}/bin"
                "C:/Program Files/OpenSSL/bin"
                "C:/Program Files/OpenSSL-Win64/bin"
        )
    else()
        set(OPENSSL_CRYPTO_DLL_FILE "${OPENSSL_CRYPTO_DLL}")
        set(OPENSSL_SSL_DLL_FILE    "${OPENSSL_SSL_DLL}")
    endif()

    if(OPENSSL_CRYPTO_DLL_FILE AND OPENSSL_SSL_DLL_FILE)
        add_custom_command(TARGET FinceptTerminal POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${OPENSSL_CRYPTO_DLL_FILE}"
                "$<TARGET_FILE_DIR:FinceptTerminal>"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${OPENSSL_SSL_DLL_FILE}"
                "$<TARGET_FILE_DIR:FinceptTerminal>"
            COMMENT "Copying OpenSSL DLLs..."
        )
        message(STATUS "OpenSSL DLLs to deploy: ${OPENSSL_CRYPTO_DLL_FILE}, ${OPENSSL_SSL_DLL_FILE}")
    else()
        message(WARNING "OpenSSL DLLs not found for POST_BUILD copy — deploy manually")
    endif()
endif()

# ── Application version (single source of truth) ─────────────────────────────
# FINCEPT_VERSION_STRING is consumed by main.cpp so QApplication::applicationVersion()
# always matches the project() VERSION declared at the top of this file.
target_compile_definitions(FinceptTerminal PRIVATE
    FINCEPT_VERSION_STRING="${CMAKE_PROJECT_VERSION}")

# ── Edition identity → code (see "Edition identity" above; EditionIdentity.h) ──
target_compile_definitions(FinceptTerminal PRIVATE
    FINCEPT_EDITION_ID="${FINCEPT_EDITION_ID}"
    FINCEPT_EDITION_DATA_DIR_NAME="${FINCEPT_EDITION_DATA_DIR_NAME}"
    FINCEPT_EDITION_SETTINGS_ORG="${FINCEPT_EDITION_SETTINGS_ORG}"
    FINCEPT_EDITION_SETTINGS_APP="${FINCEPT_EDITION_SETTINGS_APP}"
    FINCEPT_EDITION_DESKTOP_ID="${FINCEPT_EDITION_DESKTOP_ID}"
    FINCEPT_EDITION_FLATPAK_ID="${FINCEPT_EDITION_FLATPAK_ID}"
    FINCEPT_EDITION_BUNDLE_ID="${FINCEPT_EDITION_BUNDLE_ID}"
    FINCEPT_EDITION_LINUX_PACKAGE="${FINCEPT_EDITION_LINUX_PACKAGE}"
    FINCEPT_EDITION_LINUX_PREFIX="${FINCEPT_EDITION_LINUX_PREFIX}"
    FINCEPT_EDITION_TEMP_PREFIX="${FINCEPT_EDITION_TEMP_PREFIX}"
    FINCEPT_EDITION_MCP_SERVER_NAME="${FINCEPT_EDITION_MCP_SERVER_NAME}")

# ── Database lineage ──────────────────────────────────────────────────────────
# Names this build's own database file, <data>/fincept.<lineage>.db. It is used
# only when the shared fincept.db was written by a different or newer build (the
# user chooses "Use a separate database for this version"), and afterwards in
# preference to fincept.db. Builds that number their migrations independently
# must use different lineages. Letters, digits, '-' and '_' only.
set(FINCEPT_DB_LINEAGE "community" CACHE STRING "Database lineage: names this build's separate fincept.<lineage>.db")
if(NOT FINCEPT_DB_LINEAGE MATCHES "^[A-Za-z0-9_-]+$")
    message(FATAL_ERROR "FINCEPT_DB_LINEAGE='${FINCEPT_DB_LINEAGE}' must contain only letters, digits, '-' and '_'")
endif()
target_compile_definitions(FinceptTerminal PRIVATE
    FINCEPT_DB_LINEAGE="${FINCEPT_DB_LINEAGE}")

# ── Optional feature compile definitions (applied after add_executable) ──────
if(FINCEPT_HAS_PRIVATE_HEADERS)
    target_compile_definitions(FinceptTerminal PRIVATE FINCEPT_HAS_QXLSX)
endif()

if(HAS_WEBSOCKETS)
    target_link_libraries(FinceptTerminal PRIVATE Qt6::WebSockets)
    target_compile_definitions(FinceptTerminal PRIVATE HAS_QT_WEBSOCKETS)
endif()

if(HAS_MULTIMEDIA)
    target_link_libraries(FinceptTerminal PRIVATE Qt6::MultimediaWidgets)
    target_compile_definitions(FinceptTerminal PRIVATE HAS_QT_MULTIMEDIA)
endif()

if(HAS_TTS)
    target_link_libraries(FinceptTerminal PRIVATE Qt6::TextToSpeech)
    target_compile_definitions(FinceptTerminal PRIVATE HAS_QT_TTS)
endif()

if(HAS_WEBENGINE)
    target_link_libraries(FinceptTerminal PRIVATE Qt6::WebEngineWidgets Qt6::WebChannel)
    target_compile_definitions(FinceptTerminal PRIVATE HAS_QT_WEBENGINE)
endif()

# ── Copy qgeoview DLL next to the exe so it's found at runtime ────────────────
if(WIN32)
    add_custom_command(TARGET FinceptTerminal POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:qgeoview>"
            "$<TARGET_FILE_DIR:FinceptTerminal>"
        COMMENT "Copying qgeoview.dll..."
    )
endif()

# ── Windows: deploy Qt DLLs ──────────────────────────────────────────────────
if(WIN32)
    # Derive the Qt bin/ dir from Qt6_DIR (which CMake set during find_package),
    # so we don't hardcode "C:/Qt/<version>/msvc2022_64/bin" — that path breaks
    # the moment a developer installs to a non-default location or upgrades.
    # Qt6_DIR points at <prefix>/lib/cmake/Qt6, so go up three levels.
    set(_fincept_qt_bin_hints "$ENV{QT_ROOT_DIR}/bin")
    if(Qt6_DIR)
        get_filename_component(_fincept_qt_prefix "${Qt6_DIR}/../../.." ABSOLUTE)
        list(APPEND _fincept_qt_bin_hints "${_fincept_qt_prefix}/bin")
    endif()
    # Dev redeploy trigger: wipe the windeployqt stamp on every configure so the
    # next build re-runs windeployqt exactly once (see the dev/release split below).
    if(FINCEPT_DEV_BUILD)
        file(REMOVE "${CMAKE_BINARY_DIR}/windeployqt_dev.stamp")
    endif()
    find_program(WINDEPLOYQT_EXE windeployqt HINTS ${_fincept_qt_bin_hints})
    unset(_fincept_qt_bin_hints)
    if(WINDEPLOYQT_EXE)
        # Deploy Qt DLLs/plugins next to the exe. windeployqt re-walks the WHOLE Qt
        # dependency tree (every QtQuick/Controls QML + plugin + WebEngine .pak) on
        # EVERY run — measured ~30 s on this project even when it copies nothing
        # ("X is up to date" x1400). On every incremental relink that tax dominates
        # the build, so we split by build type:
        #   • Release → always run. Guarantees a correct, fresh plugin set; the old
        #     DEPLOY_QT gate once shipped a stale set → 0xc0000005 crashes on launch.
        #   • Dev     → run ONCE per configure via a stamp, then skip. The stamp is
        #     deleted at configure time (above), so any CMake re-run — including the
        #     auto-reconfigure CMake performs when you edit CMakeLists to add a Qt
        #     module — forces one fresh redeploy. Plain .cpp edits skip windeployqt,
        #     turning a ~35 s build into ~5 s. Force a redeploy by deleting
        #     build/<preset>/windeployqt_dev.stamp or reconfiguring.
        if(FINCEPT_DEV_BUILD)
            add_custom_command(TARGET FinceptTerminal POST_BUILD
                COMMAND "${CMAKE_COMMAND}"
                    -D "WDQT=${WINDEPLOYQT_EXE}"
                    -D "EXE=$<TARGET_FILE:FinceptTerminal>"
                    -D "STAMP=${CMAKE_BINARY_DIR}/windeployqt_dev.stamp"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/deploy_qt_once.cmake"
                COMMENT "windeployqt (dev: once per configure, then skipped)..."
                VERBATIM
            )
        else()
            add_custom_command(TARGET FinceptTerminal POST_BUILD
                COMMAND "${WINDEPLOYQT_EXE}"
                ARGS "--no-translations" "--no-compiler-runtime" "$<TARGET_FILE:FinceptTerminal>"
                COMMENT "Running windeployqt..."
            )
        endif()
    endif()

    # ── Optional: override sqldrivers from a known-consistent Qt install ──────
    # Some local Qt installs end up with Qt6Core/Qt6Sql at one patch level and
    # sqldrivers/qsqlite.dll at an older one (the Qt Maintenance Tool sometimes
    # skips plugin updates), causing 0xc0000005 in qsqlite.dll on startup.
    # If you have a clean Qt install (e.g. from aqtinstall) and want to source
    # the SQL plugins from there, set FINCEPT_QT_CONSISTENT_PLUGINS_DIR to its
    # plugins/ directory. Empty (default) = skip override entirely.
    set(FINCEPT_QT_CONSISTENT_PLUGINS_DIR "" CACHE PATH
        "Optional: path to a clean Qt plugins/ dir to overwrite sqldrivers from")
    if(FINCEPT_QT_CONSISTENT_PLUGINS_DIR
       AND EXISTS "${FINCEPT_QT_CONSISTENT_PLUGINS_DIR}/sqldrivers/qsqlite.dll")
        add_custom_command(TARGET FinceptTerminal POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory
                "$<TARGET_FILE_DIR:FinceptTerminal>/sqldrivers"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${FINCEPT_QT_CONSISTENT_PLUGINS_DIR}/sqldrivers/qsqlite.dll"
                "$<TARGET_FILE_DIR:FinceptTerminal>/sqldrivers/qsqlite.dll"
            COMMENT "Overwriting sqldrivers from FINCEPT_QT_CONSISTENT_PLUGINS_DIR..."
        )
    elseif(FINCEPT_QT_CONSISTENT_PLUGINS_DIR)
        message(WARNING
            "FINCEPT_QT_CONSISTENT_PLUGINS_DIR set to '${FINCEPT_QT_CONSISTENT_PLUGINS_DIR}' "
            "but sqldrivers/qsqlite.dll not found there — skipping override.")
    endif()
endif()

# ── Copy Python scripts to build output ──────────────────────────────────────
# Syncs the scripts/ tree into the build output, then prunes junk that must
# never ship — backup folders (agents.deleted.*), test caches, local SQLite
# databases — because on macOS anything unexpected in the .app bundle makes
# codesign reject it ("bundle format unrecognized").
#
# This is delegated to sync_scripts.cmake, which is STAMP-GUARDED: it skips the
# whole copy+prune when nothing under scripts/ changed since the last sync. The
# previous version did an unconditional copy_directory of 4000+ files on every
# link, taxing every one-line C++ change with a multi-minute scripts re-copy.
#
# Driven as a real build edge (stamp OUTPUT + DEPENDS on the script files), not
# a POST_BUILD of the link: as a POST_BUILD it only ran when the exe relinked,
# so editing a Python script and rebuilding printed "ninja: no work to do" and
# the build output kept the stale copy. The dependency list is filtered the same
# way sync_scripts.cmake filters its walk — a stray scripts/.venv must never
# become 115k ninja dependencies.
# CONFIGURE_DEPENDS: every build re-checks this file list and re-runs CMake when a
# script was added or removed. Without it a deleted script stayed a DEPENDS of the
# stamp below and ninja failed ("missing and no known rule to make it") until
# someone reconfigured by hand.
file(GLOB_RECURSE FINCEPT_SCRIPT_DEPS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/scripts/*")
list(FILTER FINCEPT_SCRIPT_DEPS EXCLUDE REGEX
     "/(\\.venv|venv|env|__pycache__|\\.pytest_cache|\\.benchmarks|\\.firecrawl|\\.git|\\.mypy_cache|\\.ruff_cache|node_modules)/")
list(FILTER FINCEPT_SCRIPT_DEPS EXCLUDE REGEX "\\.(pyc|pyo|bak|log|db|sqlite|sqlite3)$")
list(FILTER FINCEPT_SCRIPT_DEPS EXCLUDE REGEX "\\.deleted")
list(LENGTH FINCEPT_SCRIPT_DEPS _fincept_script_dep_count)
message(STATUS "Python scripts tracked as build dependencies: ${_fincept_script_dep_count}")

set(FINCEPT_SCRIPTS_STAMP "${CMAKE_CURRENT_BINARY_DIR}/scripts_sync.stamp")
add_custom_command(
    OUTPUT "${FINCEPT_SCRIPTS_STAMP}"
    COMMAND ${CMAKE_COMMAND}
            -DSRC_DIR=${CMAKE_CURRENT_SOURCE_DIR}/scripts
            -DDST_DIR=$<TARGET_FILE_DIR:FinceptTerminal>/scripts
            -DSTAMP_FILE=${FINCEPT_SCRIPTS_STAMP}
            -DPRUNE_SCRIPT=${CMAKE_CURRENT_SOURCE_DIR}/cmake/prune_scripts_junk.cmake
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/sync_scripts.cmake"
    # The sync writes the stamp only when it actually copies; touch it here so
    # ninja sees the edge as satisfied on a no-op run too.
    COMMAND ${CMAKE_COMMAND} -E touch "${FINCEPT_SCRIPTS_STAMP}"
    DEPENDS ${FINCEPT_SCRIPT_DEPS}
    COMMENT "Syncing Python scripts to build output..."
    VERBATIM
)
add_custom_target(fincept_sync_scripts DEPENDS "${FINCEPT_SCRIPTS_STAMP}")
add_dependencies(FinceptTerminal fincept_sync_scripts)

# ── Copy requirements files to build output ──────────────────────────────────
# PythonSetupManager::find_requirements_file() searches exe_dir/resources/ first.
# Without this POST_BUILD step the files are only available via cmake --install,
# causing setup to silently fail in dev/debug builds.
add_custom_command(TARGET FinceptTerminal POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory
        "$<TARGET_FILE_DIR:FinceptTerminal>/resources"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/requirements-numpy1.txt"
        "$<TARGET_FILE_DIR:FinceptTerminal>/resources/requirements-numpy1.txt"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/requirements-numpy2.txt"
        "$<TARGET_FILE_DIR:FinceptTerminal>/resources/requirements-numpy2.txt"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/requirements-numpy2-core.txt"
        "$<TARGET_FILE_DIR:FinceptTerminal>/resources/requirements-numpy2-core.txt"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/component_catalog.json"
        "$<TARGET_FILE_DIR:FinceptTerminal>/resources/component_catalog.json"
    # Python data-connector catalogue (generated by .github/scripts/gen_data_connectors.py);
    # ConnectorCatalog loads it lazily from exe_dir/resources/ (+ packaged-layout fallbacks).
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/data_connectors.json"
        "$<TARGET_FILE_DIR:FinceptTerminal>/resources/data_connectors.json"
    COMMAND ${CMAKE_COMMAND} -E make_directory
        "$<TARGET_FILE_DIR:FinceptTerminal>/resources/wallet"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/wallet/connect.html"
        "$<TARGET_FILE_DIR:FinceptTerminal>/resources/wallet/connect.html"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/wallet/swap.html"
        "$<TARGET_FILE_DIR:FinceptTerminal>/resources/wallet/swap.html"
    COMMAND ${CMAKE_COMMAND} -E make_directory
        "$<TARGET_FILE_DIR:FinceptTerminal>/resources/wallet/vendor"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/wallet/vendor"
        "$<TARGET_FILE_DIR:FinceptTerminal>/resources/wallet/vendor"
    COMMAND ${CMAKE_COMMAND} -E make_directory
        "$<TARGET_FILE_DIR:FinceptTerminal>/resources/charts"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/charts/klinechart.html"
        "$<TARGET_FILE_DIR:FinceptTerminal>/resources/charts/klinechart.html"
    COMMAND ${CMAKE_COMMAND} -E make_directory
        "$<TARGET_FILE_DIR:FinceptTerminal>/resources/charts/vendor"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/charts/vendor"
        "$<TARGET_FILE_DIR:FinceptTerminal>/resources/charts/vendor"
    # Prebuilt Fincept Notebook library (manifest + .ipynb files).
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/notebooks"
        "$<TARGET_FILE_DIR:FinceptTerminal>/resources/notebooks"
    COMMENT "Copying requirements files to build output..."
)

# Bundle yt-dlp for dashboard YouTube playback on all platforms.
#
# Sourcing strategy (in priority order):
#   1. -DFINCEPT_YTDLP_EXE=/abs/path/to/yt-dlp[.exe]  — explicit override (air-gapped builds)
#   2. Auto-download the pinned release from GitHub at configure time, verified by SHA-256.
#
# The download is the default so a clean checkout on any platform self-provisions
# yt-dlp with zero machine setup. The pinned version + hashes make it reproducible
# and tamper-evident. Bump FINCEPT_YTDLP_VERSION + the three hashes together when
# upgrading (hashes come from the release's SHA2-256SUMS file).
set(FINCEPT_YTDLP_EXE "" CACHE FILEPATH "Path to yt-dlp executable to bundle (overrides auto-download)")
set(FINCEPT_YTDLP_VERSION "2026.03.17" CACHE STRING "Pinned yt-dlp release tag to download")
option(FINCEPT_DOWNLOAD_YTDLP "Auto-download yt-dlp at configure time if no override is set" ON)
# Default OFF so a transient network failure doesn't hard-block local dev builds.
# Set ON for official release builds so a missing yt-dlp fails the build loudly.
option(FINCEPT_REQUIRE_BUNDLED_YTDLP "Fail configure if yt-dlp can't be provisioned" OFF)

# Per-platform release asset name + SHA-256 for the pinned version. Update all
# three hashes whenever FINCEPT_YTDLP_VERSION changes.
if(WIN32)
    set(FINCEPT_YTDLP_ASSET  "yt-dlp.exe")
    set(FINCEPT_YTDLP_SHA256 "3db811b366b2da47337d2fcfdfe5bbd9a258dad3f350c54974f005df115a1545")
elseif(APPLE)
    set(FINCEPT_YTDLP_ASSET  "yt-dlp_macos")
    set(FINCEPT_YTDLP_SHA256 "e80c47b3ce712acee51d5e3d4eace2d181b44d38f1942c3a32e3c7ff53cd9ed5")
else()
    set(FINCEPT_YTDLP_ASSET  "yt-dlp_linux")
    set(FINCEPT_YTDLP_SHA256 "c2b0189f581fe4a2ddd41954f1bcb7d327db04b07ed0dea97e4f1b3e09b5dd8e")
endif()

set(FINCEPT_YTDLP_TO_BUNDLE "")
if(FINCEPT_YTDLP_EXE AND EXISTS "${FINCEPT_YTDLP_EXE}")
    # 1. Explicit override.
    set(FINCEPT_YTDLP_TO_BUNDLE "${FINCEPT_YTDLP_EXE}")
    message(STATUS "yt-dlp: using override ${FINCEPT_YTDLP_EXE}")
elseif(FINCEPT_DOWNLOAD_YTDLP)
    # 2. Auto-download the pinned, hash-verified release into the build tree.
    # The download dir must not be named "yt-dlp": on Linux that is exactly the
    # POST_BUILD target <bin_dir>/yt-dlp below, so the copy landed back inside
    # the directory and no runnable yt-dlp ever sat beside the binary (#415).
    # Drop a directory left at that path by older build trees.
    if(IS_DIRECTORY "${CMAKE_BINARY_DIR}/yt-dlp")
        file(REMOVE_RECURSE "${CMAKE_BINARY_DIR}/yt-dlp")
    endif()
    set(FINCEPT_YTDLP_DL_DIR  "${CMAKE_BINARY_DIR}/_ytdlp_download")
    set(FINCEPT_YTDLP_DL_FILE "${FINCEPT_YTDLP_DL_DIR}/${FINCEPT_YTDLP_ASSET}")
    set(FINCEPT_YTDLP_URL
        "https://github.com/yt-dlp/yt-dlp/releases/download/${FINCEPT_YTDLP_VERSION}/${FINCEPT_YTDLP_ASSET}")

    # Re-verify any existing download; a hash mismatch (partial/corrupt/tampered)
    # forces a fresh fetch.
    set(_ytdlp_need_download TRUE)
    if(EXISTS "${FINCEPT_YTDLP_DL_FILE}")
        file(SHA256 "${FINCEPT_YTDLP_DL_FILE}" _ytdlp_existing_hash)
        if(_ytdlp_existing_hash STREQUAL "${FINCEPT_YTDLP_SHA256}")
            set(_ytdlp_need_download FALSE)
        endif()
    endif()

    if(_ytdlp_need_download)
        message(STATUS "yt-dlp: downloading ${FINCEPT_YTDLP_VERSION} (${FINCEPT_YTDLP_ASSET})...")
        # No EXPECTED_HASH here: with it, a failed transfer is a hard configure
        # error ("file DOWNLOAD cannot compute hash on failed download") that
        # STATUS cannot intercept, so every build without network access —
        # the Flatpak sandbox, distro build farms — died at this line and the
        # warning below was unreachable. The hash is checked by hand instead.
        file(DOWNLOAD
            "${FINCEPT_YTDLP_URL}"
            "${FINCEPT_YTDLP_DL_FILE}"
            SHOW_PROGRESS
            STATUS _ytdlp_dl_status
            TLS_VERIFY ON)
        list(GET _ytdlp_dl_status 0 _ytdlp_dl_code)
        if(NOT _ytdlp_dl_code EQUAL 0)
            list(GET _ytdlp_dl_status 1 _ytdlp_dl_msg)
            # Drop the partial file so a retry doesn't see a bad cache.
            file(REMOVE "${FINCEPT_YTDLP_DL_FILE}")
            message(WARNING "yt-dlp download failed (${_ytdlp_dl_msg}). Video playback will be unavailable.")
        else()
            file(SHA256 "${FINCEPT_YTDLP_DL_FILE}" _ytdlp_dl_hash)
            if(NOT _ytdlp_dl_hash STREQUAL "${FINCEPT_YTDLP_SHA256}")
                # Never bundle a binary that is not the pinned one.
                file(REMOVE "${FINCEPT_YTDLP_DL_FILE}")
                message(WARNING
                    "yt-dlp download does not match the pinned SHA-256 "
                    "(got ${_ytdlp_dl_hash}, expected ${FINCEPT_YTDLP_SHA256}) — discarded. "
                    "Video playback will be unavailable.")
            endif()
        endif()
    endif()

    if(EXISTS "${FINCEPT_YTDLP_DL_FILE}")
        set(FINCEPT_YTDLP_TO_BUNDLE "${FINCEPT_YTDLP_DL_FILE}")
    endif()
endif()

if(FINCEPT_YTDLP_TO_BUNDLE AND EXISTS "${FINCEPT_YTDLP_TO_BUNDLE}")
    if(WIN32)
        set(FINCEPT_YTDLP_OUTPUT_NAME "yt-dlp.exe")
    else()
        set(FINCEPT_YTDLP_OUTPUT_NAME "yt-dlp")
    endif()

    add_custom_command(TARGET FinceptTerminal POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${FINCEPT_YTDLP_TO_BUNDLE}"
            "$<TARGET_FILE_DIR:FinceptTerminal>/${FINCEPT_YTDLP_OUTPUT_NAME}"
        COMMENT "Copying yt-dlp for dashboard video playback..."
    )

    if(UNIX)
        add_custom_command(TARGET FinceptTerminal POST_BUILD
            COMMAND chmod +x "$<TARGET_FILE_DIR:FinceptTerminal>/${FINCEPT_YTDLP_OUTPUT_NAME}"
            COMMENT "Setting executable permission on bundled yt-dlp..."
        )
    endif()
else()
    set(FINCEPT_YTDLP_MISSING_MSG
        "yt-dlp could not be provisioned. Auto-download is "
        "${FINCEPT_DOWNLOAD_YTDLP} for version ${FINCEPT_YTDLP_VERSION}; set "
        "-DFINCEPT_YTDLP_EXE=/path/to/yt-dlp to supply it manually (e.g. air-gapped builds). "
        "Bundling is required so end users need no setup."
    )
    if(FINCEPT_REQUIRE_BUNDLED_YTDLP)
        message(FATAL_ERROR "${FINCEPT_YTDLP_MISSING_MSG}")
    else()
        message(WARNING "${FINCEPT_YTDLP_MISSING_MSG}")
    endif()
endif()

# ── Install rules ─────────────────────────────────────────────────────────────
# Used by: cmake --install build --prefix /usr (Linux: the Flatpak build and
# source installs; the release .deb is assembled by .github/workflows/release.yml).

if(WIN32)
    # Windows: install exe + all DLLs beside it (windeployqt already copies them)
    install(TARGETS FinceptTerminal RUNTIME DESTINATION "." COMPONENT core)
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/scripts/"
            DESTINATION "scripts" COMPONENT scripts
            REGEX "(\\.deleted\\.|\\.pytest_cache|\\.benchmarks|__pycache__|\\.pyc$|\\.db$|\\.sqlite$|\\.sqlite3$|\\.bak$|\\.orig$|/(tests|_tools)(/|$))" EXCLUDE)
    # Requirements files — needed by PythonSetupManager at first run to install
    # Python packages. Must be deployed beside the exe so find_requirements_file()
    # can locate them at C:/Program Files/FinceptTerminal/resources/*.txt.
    install(FILES
            "${CMAKE_CURRENT_SOURCE_DIR}/resources/requirements-numpy1.txt"
            "${CMAKE_CURRENT_SOURCE_DIR}/resources/requirements-numpy2.txt"
            "${CMAKE_CURRENT_SOURCE_DIR}/resources/requirements-numpy2-core.txt"
            DESTINATION "resources" COMPONENT core)
    # Prebuilt Fincept Notebook library (bundled + seeded into the File Manager).
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/resources/notebooks/"
            DESTINATION "resources/notebooks" COMPONENT core)
    # Python data-connector catalogue (ConnectorCatalog: <exe_dir>/resources/).
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/resources/data_connectors.json"
            DESTINATION "resources" COMPONENT core)
    # yt-dlp (dashboard video playback). POST_BUILD copies it beside the exe in
    # the build dir, but no install rule captured it — the installer's *.dll
    # pattern skips .exe files — so installed builds reported "yt-dlp not found".
    # VideoPlayerWidget looks for <exe_dir>/yt-dlp.exe first.
    if(FINCEPT_YTDLP_TO_BUNDLE AND EXISTS "${FINCEPT_YTDLP_TO_BUNDLE}")
        install(PROGRAMS "${FINCEPT_YTDLP_TO_BUNDLE}"
                DESTINATION "." RENAME "yt-dlp.exe" COMPONENT core)
    endif()
    # Complete uninstaller (app + all user data); see packaging/uninstall/README.md.
    install(FILES
            "${CMAKE_CURRENT_SOURCE_DIR}/packaging/uninstall/uninstall.cmd"
            "${CMAKE_CURRENT_SOURCE_DIR}/packaging/uninstall/uninstall.ps1"
            DESTINATION "." COMPONENT core)
    # Edition marker beside the exe. The private build installs a
    # FinceptTerminal.exe too; uninstall.ps1 only removes a folder that carries
    # this edition's marker.
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/fincept-edition.txt" "${FINCEPT_EDITION_ID}\n")
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/fincept-edition.txt" DESTINATION "." COMPONENT core)

elseif(APPLE)
    if(FINCEPT_BUILD_INSTALLER)
        # ── macOS IFW installer path ─────────────────────────────────────────
        # Package the bundle that CI has ALREADY run macdeployqt + deep codesign
        # over (build/FinceptTerminal.app, signed in place). Copy it with
        # `ditto`, which preserves framework symlinks AND code signatures —
        # plain install(TARGETS)/file(INSTALL) rewrites them and triggers the
        # dyld "Code Signature Invalid" SIGKILL from issue #139. The signed
        # bundle already contains scripts/, resources/, requirements, and
        # notebooks (staged before signing), so we copy it whole and inject
        # NOTHING afterwards (any post-sign edit breaks the seal).
        # CONTRACT: CI must macdeployqt + codesign the bundle BEFORE `cpack -G IFW`.
        install(CODE "
            message(STATUS \"[Fincept] Packaging signed .app via ditto for IFW installer\")
            execute_process(
                COMMAND /usr/bin/ditto
                    \"$<TARGET_BUNDLE_DIR:FinceptTerminal>\"
                    \"\${CMAKE_INSTALL_PREFIX}/FinceptTerminal.app\"
                RESULT_VARIABLE _fincept_ditto_rc)
            if(NOT _fincept_ditto_rc EQUAL 0)
                message(FATAL_ERROR \"[Fincept] ditto of signed .app failed (rc=\${_fincept_ditto_rc})\")
            endif()
        " COMPONENT core)
    else()
        # ── Plain `cmake --install` (DMG path / dev) ─────────────────────────
        # macOS: install the .app bundle
        install(TARGETS FinceptTerminal BUNDLE DESTINATION "." COMPONENT core)
        # Requirements files — flattened into Contents/Resources/, the layout
        # PythonSetupManager::find_requirements_file() searches (../Resources/<file>)
        # and the one the CI DMG step produces.
        install(FILES
                "${CMAKE_CURRENT_SOURCE_DIR}/resources/requirements-numpy1.txt"
                "${CMAKE_CURRENT_SOURCE_DIR}/resources/requirements-numpy2.txt"
                "${CMAKE_CURRENT_SOURCE_DIR}/resources/requirements-numpy2-core.txt"
                DESTINATION "FinceptTerminal.app/Contents/Resources" COMPONENT core)
        # Prebuilt Fincept Notebook library (bundled + seeded into the File Manager).
        install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/resources/notebooks/"
                DESTINATION "FinceptTerminal.app/Contents/Resources/resources/notebooks" COMPONENT core)
        # Python data-connector catalogue (ConnectorCatalog searches ../Resources/ too).
        install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/resources/data_connectors.json"
                DESTINATION "FinceptTerminal.app/Contents/Resources" COMPONENT core)
    endif()

else()
    # Linux: FHS-compliant layout. Architecture-neutral — works for x86_64
    # and aarch64 (ARM64) without changes; CMake just installs the binary
    # produced for the target arch into share/fincept-terminal/. To build for
    # ARM64 cross-compile, configure with `-DCMAKE_SYSTEM_PROCESSOR=aarch64`
    # and an aarch64 Qt SDK on CMAKE_PREFIX_PATH.
    install(TARGETS FinceptTerminal
            RUNTIME DESTINATION "bin" COMPONENT core)

    # Qt Wayland QPA plugin — required so the app renders correctly on
    # Wayland sessions (Fedora 36+, Ubuntu 22.04+ default to Wayland).
    # Without this, Qt falls back to XWayland which has fractional-scale
    # bugs, broken HiDPI, and may fail entirely on pure-Wayland compositors.
    if(HAS_WAYLAND AND Qt6_DIR)
        get_filename_component(_fincept_qt_prefix "${Qt6_DIR}/../../.." ABSOLUTE)
        set(_fincept_wayland_plugin "${_fincept_qt_prefix}/plugins/platforms/libqwayland-generic.so")
        if(EXISTS "${_fincept_wayland_plugin}")
            install(FILES "${_fincept_wayland_plugin}"
                    DESTINATION "share/fincept-terminal/plugins/platforms"
                    COMPONENT core)
        endif()
        # Also bundle wayland-decoration-client and wayland shell integration plugins.
        foreach(_dir wayland-decoration-client wayland-shell-integration wayland-graphics-integration-client)
            if(EXISTS "${_fincept_qt_prefix}/plugins/${_dir}")
                install(DIRECTORY "${_fincept_qt_prefix}/plugins/${_dir}"
                        DESTINATION "share/fincept-terminal/plugins"
                        COMPONENT core)
            endif()
        endforeach()
    endif()

    # Python analytics scripts
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/scripts/"
            DESTINATION "share/fincept-terminal/scripts"
            USE_SOURCE_PERMISSIONS COMPONENT scripts
            REGEX "(\\.deleted\\.|\\.pytest_cache|\\.benchmarks|__pycache__|\\.pyc$|\\.db$|\\.sqlite$|\\.sqlite3$|\\.bak$|\\.orig$|/(tests|_tools)(/|$))" EXCLUDE)

    # Requirements files for the first-run Python setup. The binary is in
    # <prefix>/bin, and PythonSetupManager::find_requirements_file() searches
    # <exe_dir>/../share/fincept-terminal/resources/ — keep the two in sync.
    install(FILES
            "${CMAKE_CURRENT_SOURCE_DIR}/resources/requirements-numpy1.txt"
            "${CMAKE_CURRENT_SOURCE_DIR}/resources/requirements-numpy2.txt"
            "${CMAKE_CURRENT_SOURCE_DIR}/resources/requirements-numpy2-core.txt"
            DESTINATION "share/fincept-terminal/resources" COMPONENT core)

    # Prebuilt Fincept Notebook library (bundled + seeded into the File Manager).
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/resources/notebooks/"
            DESTINATION "share/fincept-terminal/resources/notebooks" COMPONENT core)

    # Python data-connector catalogue (ConnectorCatalog searches
    # <exe_dir>/../share/fincept-terminal/resources/).
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/resources/data_connectors.json"
            DESTINATION "share/fincept-terminal/resources" COMPONENT core)

    # Remaining runtime-read assets, resolved via AppPaths::bundled_resource()
    # (which searches <exe_dir>/../share/fincept-terminal/resources/). Without
    # these an FHS install had no KLineChart page (blank Equity charts), no
    # wallet connect/swap pages and an empty Component Browser.
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/resources/component_catalog.json"
            DESTINATION "share/fincept-terminal/resources" COMPONENT core)
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/resources/charts"
                      "${CMAKE_CURRENT_SOURCE_DIR}/resources/wallet"
            DESTINATION "share/fincept-terminal/resources" COMPONENT core
            PATTERN "README.md" EXCLUDE)

    # App icon (PNG required for hicolor theme; convert .ico → .png in CI)
    set(_ICON_PNG "${CMAKE_CURRENT_SOURCE_DIR}/resources/fincept.png")
    if(EXISTS "${_ICON_PNG}")
        install(FILES "${_ICON_PNG}"
                DESTINATION "share/icons/hicolor/256x256/apps"
                RENAME "${FINCEPT_EDITION_DESKTOP_ID}.png" COMPONENT core)
    else()
        message(STATUS "Linux icon not found at ${_ICON_PNG} — "
                       "convert resources/fincept.ico to fincept.png for proper desktop integration")
    endif()

    # .desktop file — installed under the edition's desktop id, which is also the
    # Wayland app_id main.cpp sets (EditionIdentity.h). The source file keeps its
    # name; the private build installs its own fincept-terminal.desktop.
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/packaging/linux/fincept-terminal.desktop"
            DESTINATION "share/applications"
            RENAME "${FINCEPT_EDITION_DESKTOP_ID}.desktop" COMPONENT core)

    # AppStream metadata (component id ${FINCEPT_EDITION_BUNDLE_ID})
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/packaging/linux/fincept-terminal.appdata.xml"
            DESTINATION "share/metainfo"
            RENAME "${FINCEPT_EDITION_DESKTOP_ID}.appdata.xml" COMPONENT core)

    # Complete uninstaller (app + all user data); see packaging/uninstall/README.md.
    install(PROGRAMS "${CMAKE_CURRENT_SOURCE_DIR}/packaging/uninstall/uninstall.sh"
            DESTINATION "share/fincept-terminal" COMPONENT core)

    # yt-dlp (if bundled) — private to the app, never in <prefix>/bin: a
    # `--prefix /usr` install would overwrite the distro's /usr/bin/yt-dlp (#415).
    # VideoPlayerWidget::resolve_ytdlp_program() searches this location.
    if(FINCEPT_YTDLP_TO_BUNDLE AND EXISTS "${FINCEPT_YTDLP_TO_BUNDLE}")
        install(PROGRAMS "${FINCEPT_YTDLP_TO_BUNDLE}"
                DESTINATION "libexec/fincept-terminal"
                RENAME "yt-dlp" COMPONENT core)
    endif()
endif()

# ── Installer (QtIFW via CPackIFW) ───────────────────────────────────────────
# Generate cross-platform installer with uninstaller:
#   cmake -B build -DFINCEPT_BUILD_INSTALLER=ON -DDEPLOY_QT=ON ...
#   cmake --build build --config Release
#   cd build && cpack -G IFW -C Release
#
# Requires: Qt Installer Framework (binarycreator on PATH or in Qt install)
# Output:   FinceptTerminal-<ver>-<platform>-setup.exe/.app
#
# Windows and macOS only. Linux ships the Flatpak and a .deb, both built by
# .github/workflows/release.yml; the Linux IFW wizard, the AppImage and the
# .rpm are discontinued.

option(FINCEPT_BUILD_INSTALLER "Generate QtIFW installer via CPack (Windows / macOS)" OFF)
if(FINCEPT_BUILD_INSTALLER AND UNIX AND NOT APPLE)
    message(FATAL_ERROR
        "FINCEPT_BUILD_INSTALLER is Windows / macOS only. Linux packages (Flatpak, .deb) are "
        "built by .github/workflows/release.yml (manual run: only = deb | flatpak).")
endif()

if(FINCEPT_BUILD_INSTALLER)

    # ── Windows: capture windeployqt output for the installer ────────────────
    if(WIN32 AND DEPLOY_QT)
        install(DIRECTORY "$<TARGET_FILE_DIR:FinceptTerminal>/"
                DESTINATION "."
                COMPONENT core
                FILES_MATCHING
                PATTERN "*.dll")
        # Qt WebEngine runtime helper + data files. windeployqt / the CI stage
        # step place these next to the exe in the build dir, but the *.dll
        # pattern above silently drops them: QtWebEngineProcess.exe is an .exe,
        # and the Chromium data lives in resources/*.pak + resources/icudtl.dat
        # and translations/qtwebengine_locales/*.pak. If they're absent from the
        # installed tree, constructing a QWebEngineView aborts the whole process
        # (the v4.1.0 Equity-tab crash). These install() calls are OPTIONAL so a
        # build without WebEngine (HAS_WEBENGINE=FALSE → no helper staged) still
        # packages cleanly; the runtime probe in KLineChartWidget degrades to the
        # Qt-Charts fallback in that case.
        install(FILES "$<TARGET_FILE_DIR:FinceptTerminal>/QtWebEngineProcess.exe"
                DESTINATION "." COMPONENT core OPTIONAL)
        # Chromium resource paks + ICU data + V8 startup snapshot. The source
        # resources/ tree is installed separately below (app assets); these are
        # *additional* files the CI stage step dropped into the build dir's
        # resources/ folder, so capture them by name from the staged dir rather
        # than re-globbing. v8_context_snapshot.bin was missing from this list in
        # 4.5.1 (#411): the stage dir had it (windeployqt deploys it), so the
        # smoke test passed, but the installer dropped it and every renderer then
        # died on "Error loading V8 startup snapshot file" — blank Equity charts.
        # (v8_context_snapshot.debug.bin is debugger-only and not shipped.)
        install(FILES
                "$<TARGET_FILE_DIR:FinceptTerminal>/resources/v8_context_snapshot.bin"
                "$<TARGET_FILE_DIR:FinceptTerminal>/resources/icudtl.dat"
                "$<TARGET_FILE_DIR:FinceptTerminal>/resources/qtwebengine_resources.pak"
                "$<TARGET_FILE_DIR:FinceptTerminal>/resources/qtwebengine_resources_100p.pak"
                "$<TARGET_FILE_DIR:FinceptTerminal>/resources/qtwebengine_resources_200p.pak"
                "$<TARGET_FILE_DIR:FinceptTerminal>/resources/qtwebengine_devtools_resources.pak"
                DESTINATION "resources" COMPONENT core OPTIONAL)
        # WebEngine locale paks (not covered by windeployqt --no-translations).
        install(DIRECTORY "$<TARGET_FILE_DIR:FinceptTerminal>/translations/qtwebengine_locales"
                DESTINATION "translations" COMPONENT core OPTIONAL)
        # Python analytics scripts (4000+ files) — required at runtime by
        # PythonRunner / ExchangeService. Without this the Crypto tab and all
        # Python-backed screens crash on an installed build.
        install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/scripts/"
                DESTINATION "scripts" COMPONENT scripts
                REGEX "(\\.deleted\\.|\\.pytest_cache|\\.benchmarks|__pycache__|\\.pyc$|\\.db$|\\.sqlite$|\\.sqlite3$|\\.bak$|\\.orig$|/(tests|_tools)(/|$))" EXCLUDE)
        # Full resources/ tree — icons, images, stylesheets, data files, etc.
        # Also catches requirements-*.txt. Without this, asset paths resolved
        # via AppPaths::resources_dir() return an empty dir and screens that
        # load PNGs / JSON config crash on missing-file errors.
        install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/resources/"
                DESTINATION "resources" COMPONENT core
                PATTERN ".git*" EXCLUDE
                PATTERN "*.pyc" EXCLUDE)
        # qt.conf — pins plugin/library paths relative to the exe. Without
        # this Qt uses hardcoded build-machine paths that don't exist on the
        # user's machine, producing "could not load the Qt platform plugin".
        install(FILES "$<TARGET_FILE_DIR:FinceptTerminal>/qt.conf"
                DESTINATION "." COMPONENT core OPTIONAL)
        # Qt plugin directories. OPTIONAL keeps the install non-fatal when
        # a plugin dir isn't produced by windeployqt on a given host (e.g.
        # texttospeech only appears when Qt TTS is present).
        foreach(_plugin_dir
                platforms sqldrivers imageformats iconengines styles tls
                multimedia texttospeech networkinformation platforminputcontexts
                printsupport generic)
            install(DIRECTORY "$<TARGET_FILE_DIR:FinceptTerminal>/${_plugin_dir}"
                    DESTINATION "." COMPONENT core OPTIONAL)
        endforeach()
    endif()

    # ── CPack general metadata ───────────────────────────────────────────────
    set(CPACK_PACKAGE_NAME "FinceptTerminal")
    set(CPACK_PACKAGE_VENDOR "Fincept Corporation")
    set(CPACK_PACKAGE_VERSION "${CMAKE_PROJECT_VERSION}")
    set(CPACK_PACKAGE_DESCRIPTION_SUMMARY
        "Professional financial intelligence terminal with AI analytics")
    set(CPACK_PACKAGE_HOMEPAGE_URL
        "https://github.com/Fincept-Corporation/FinceptTerminal")
    # Installer licence page = the repository-root LICENSE (verbatim
    # AGPL-3.0-or-later), the project's single licence file (#401). Copied at
    # configure time under a .txt name so every generator treats it as plain
    # text; there is deliberately no second checked-in copy to drift from it.
    set(_fincept_license_src "${CMAKE_CURRENT_SOURCE_DIR}/../LICENSE")
    if(NOT EXISTS "${_fincept_license_src}")
        message(FATAL_ERROR
            "FINCEPT_BUILD_INSTALLER needs the repository-root LICENSE "
            "(expected at ${_fincept_license_src}). Build from a full checkout.")
    endif()
    set(FINCEPT_LICENSE_TXT "${CMAKE_CURRENT_BINARY_DIR}/LICENSE.txt")
    configure_file("${_fincept_license_src}" "${FINCEPT_LICENSE_TXT}" COPYONLY)
    set(CPACK_RESOURCE_FILE_LICENSE "${FINCEPT_LICENSE_TXT}")
    set(CPACK_PACKAGE_ICON
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/fincept.ico")

    # ── Generators ────────────────────────────────────────────────────────────
    # IFW only (Windows / macOS; refused on Linux above).
    set(CPACK_GENERATOR "IFW")

    # ── QtIFW tool discovery ─────────────────────────────────────────────────
    find_program(BINARYCREATOR_EXE binarycreator
        HINTS
            "$ENV{QT_IFW_DIR}/bin"
            "$ENV{QT_ROOT_DIR}/../../Tools/QtInstallerFramework/4.8/bin"
            "C:/Qt/Tools/QtInstallerFramework/4.8/bin"
            "C:/Qt/Tools/QtInstallerFramework/4.7/bin"
            "/opt/Qt/Tools/QtInstallerFramework/4.8/bin"
            "$ENV{HOME}/Qt/Tools/QtInstallerFramework/4.8/bin"
    )
    if(BINARYCREATOR_EXE)
        get_filename_component(_IFW_BIN_DIR "${BINARYCREATOR_EXE}" DIRECTORY)
        set(CPACK_IFW_ROOT "${_IFW_BIN_DIR}/..")
        message(STATUS "QtIFW found: ${BINARYCREATOR_EXE}")
    else()
        message(WARNING "binarycreator not found — set QT_IFW_DIR or install Qt Installer Framework")
    endif()

    # ── CPackIFW installer configuration ─────────────────────────────────────
    set(CPACK_IFW_PACKAGE_TITLE "Fincept Terminal")
    # Installer id and Start Menu folder are the edition's: the private build's
    # installer uses com.fincept.terminal and Start Menu\Fincept\Fincept Terminal.lnk,
    # and either would overwrite (and on uninstall delete) the other's shortcuts.
    set(CPACK_IFW_PACKAGE_NAME "${FINCEPT_EDITION_BUNDLE_ID}")
    set(CPACK_IFW_PACKAGE_PUBLISHER "Fincept Corporation")
    set(CPACK_IFW_PACKAGE_START_MENU_DIRECTORY "${FINCEPT_EDITION_SHORTCUT_NAME}")
    set(CPACK_IFW_PACKAGE_ICON
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/fincept.ico")
    set(CPACK_IFW_PACKAGE_MAINTENANCE_TOOL_NAME "FinceptMaintenanceTool")
    set(CPACK_IFW_PACKAGE_WIZARD_STYLE "Modern")
    set(CPACK_IFW_PACKAGE_ALLOW_SPACE_IN_PATH ON)
    set(CPACK_IFW_PACKAGE_ALLOW_NON_ASCII_CHARACTERS ON)
    # Explicitly enable target-dir removal on uninstall. Defaults to ON in
    # CPackIFW, but #240 surfaced a case where the install root survived a
    # `purge` run — set explicit so the generated config.xml always carries
    # <RemoveTargetDir>true</RemoveTargetDir> regardless of CPackIFW version.
    set(CPACK_IFW_PACKAGE_REMOVE_TARGET_DIR ON)
    # Controller script for headless invocations (e.g. `purge --confirm-command
    # --default-answer`). Without it, IFW blocks on wizard pages even with
    # --confirm-command set, because page auto-advance is only wired for the
    # install path. NB: --accept-messages and --default-answer are mutually
    # exclusive in IFW — pass only one, or the tool exits 1 before running.
    set(CPACK_IFW_PACKAGE_CONTROL_SCRIPT
        "${CMAKE_CURRENT_SOURCE_DIR}/packaging/installer/config/controlscript.qs")

    # Target directory defaults per platform. These are only DEFAULTS — the
    # wizard's Target Directory page lets the user pick any path (the page is
    # shown interactively now that controlscript.qs guards its auto-advance
    # with isCommandLineInstance()).
    # Every default carries the edition name. The private build installs to
    # %LOCALAPPDATA%\Programs\FinceptTerminal, /Applications/FinceptTerminal,
    # ~/FinceptTerminal and /opt/FinceptTerminal, and its older releases (and this
    # terminal's) to C:\Program Files\FinceptTerminal, which its updater moves.
    # An existing install keeps its folder: the in-app update passes TargetDir.
    if(WIN32)
        set(CPACK_IFW_TARGET_DIRECTORY "@ApplicationsDirX64@/${FINCEPT_EDITION_SETTINGS_APP}")
    else()
        set(CPACK_IFW_TARGET_DIRECTORY "/Applications/${FINCEPT_EDITION_SETTINGS_APP}")
    endif()

    # Output file naming — arch-aware so the auto-updater manifest can point
    # at predictable, stable URLs. Scheme:
    #   FinceptTerminal-<version>-<platform>-<arch>-setup
    # Platform: windows | macos
    # Arch:     x64 | arm64
    # The CPack IFW generator appends .exe on Windows, .app on macOS.
    if(WIN32)
        # CMAKE_SYSTEM_PROCESSOR on Windows is "AMD64" for x64 and "ARM64" for arm64.
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "ARM64|aarch64")
            set(_FINCEPT_PKG_ARCH "arm64")
        else()
            set(_FINCEPT_PKG_ARCH "x64")
        endif()
        set(CPACK_PACKAGE_FILE_NAME
            "FinceptTerminal-${CMAKE_PROJECT_VERSION}-windows-${_FINCEPT_PKG_ARCH}-setup")
    else()
        # On macOS CMAKE_OSX_ARCHITECTURES is the authoritative source
        # (it drives the actual binary slice). Fall back to host processor.
        if(CMAKE_OSX_ARCHITECTURES)
            list(LENGTH CMAKE_OSX_ARCHITECTURES _osx_arch_count)
            if(_osx_arch_count GREATER 1)
                set(_FINCEPT_PKG_ARCH "universal")
            elseif("${CMAKE_OSX_ARCHITECTURES}" STREQUAL "arm64")
                set(_FINCEPT_PKG_ARCH "arm64")
            else()
                set(_FINCEPT_PKG_ARCH "x64")
            endif()
        elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64")
            set(_FINCEPT_PKG_ARCH "arm64")
        else()
            set(_FINCEPT_PKG_ARCH "x64")
        endif()
        set(CPACK_PACKAGE_FILE_NAME
            "FinceptTerminal-${CMAKE_PROJECT_VERSION}-macos-${_FINCEPT_PKG_ARCH}-setup")
    endif()
    message(STATUS "  Installer filename: ${CPACK_PACKAGE_FILE_NAME}")

    # ── Include CPack + IFW module ───────────────────────────────────────────
    include(CPack)
    include(CPackIFW)

    # ── Define install components ────────────────────────────────────────────
    cpack_add_component(core
        DISPLAY_NAME "Fincept Terminal"
        DESCRIPTION  "Core application executable and Qt runtime libraries"
        REQUIRED)

    # Scripts are a separate component on Windows only. On macOS they ship
    # inside the signed .app bundle, captured by the `core` component.
    #
    # REQUIRED + FORCED_INSTALLATION (below): the scripts are not optional at
    # runtime. Every market quote, chart and fundamentals request runs through
    # scripts/yfinance_data.py, so an install with this box unticked started
    # fine and then showed empty data screens with nothing to explain why.
    if(WIN32)
        cpack_add_component(scripts
            DISPLAY_NAME "Python Analytics Scripts"
            DESCRIPTION  "1300+ Python analytics scripts (equity, derivatives, portfolio, quant)"
            DEPENDS core
            REQUIRED)
    endif()

    # ── CPackIFW component configuration ─────────────────────────────────────
    cpack_ifw_configure_component(core
        NAME "com.fincept.terminal.core"
        VERSION "${CMAKE_PROJECT_VERSION}"
        SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/packaging/installer/packages/com.fincept.terminal.core/meta/installscript.qs"
        LICENSES "AGPL-3.0-or-later" "${FINCEPT_LICENSE_TXT}"
        SORTING_PRIORITY 100
        DEFAULT TRUE
        FORCED_INSTALLATION)

    if(WIN32)
        cpack_ifw_configure_component(scripts
            NAME "com.fincept.terminal.scripts"
            VERSION "${CMAKE_PROJECT_VERSION}"
            SORTING_PRIORITY 50
            DEFAULT TRUE
            FORCED_INSTALLATION
            DEPENDS "com.fincept.terminal.core")
    endif()

endif() # FINCEPT_BUILD_INSTALLER

# ── Code signing helpers ─────────────────────────────────────────────────────
# These are opt-in custom targets, not POST_BUILD steps, so signing only runs
# when explicitly invoked (CI / release pipeline). All inputs live in cache
# variables; nothing is hardcoded.

# macOS: codesign + notarytool + stapler
if(APPLE)
    set(FINCEPT_MACOS_SIGN_IDENTITY "" CACHE STRING
        "Codesign identity (e.g. 'Developer ID Application: Fincept Corp (TEAMID)')")
    set(FINCEPT_MACOS_NOTARY_APPLE_ID "" CACHE STRING "Apple ID for notarytool submission")
    set(FINCEPT_MACOS_NOTARY_TEAM_ID  "" CACHE STRING "Apple Developer Team ID")
    set(FINCEPT_MACOS_NOTARY_PASSWORD "" CACHE STRING "App-specific password for notarytool")

    if(FINCEPT_MACOS_SIGN_IDENTITY)
        find_program(_FINCEPT_MACDEPLOYQT macdeployqt HINTS "${_fincept_qt_prefix}/bin")
        find_program(_FINCEPT_NOTARYTOOL  notarytool)
        find_program(_FINCEPT_STAPLER     stapler)
        find_program(_FINCEPT_DITTO       ditto)

        # Sign-only target: useful for dev signing (not notarized).
        add_custom_target(sign-macos
            COMMAND "${_FINCEPT_MACDEPLOYQT}"
                "$<TARGET_BUNDLE_DIR:FinceptTerminal>"
                "-sign-for-notarization=${FINCEPT_MACOS_SIGN_IDENTITY}"
            COMMENT "Signing FinceptTerminal.app with ${FINCEPT_MACOS_SIGN_IDENTITY}..."
            VERBATIM)

        # Full release pipeline: sign → zip → submit → wait → staple.
        if(FINCEPT_MACOS_NOTARY_APPLE_ID
           AND FINCEPT_MACOS_NOTARY_TEAM_ID
           AND FINCEPT_MACOS_NOTARY_PASSWORD)
            add_custom_target(notarize-macos
                COMMAND "${_FINCEPT_DITTO}" -c -k --keepParent
                    "$<TARGET_BUNDLE_DIR:FinceptTerminal>"
                    "${CMAKE_BINARY_DIR}/FinceptTerminal-notarize.zip"
                COMMAND xcrun notarytool submit
                    "${CMAKE_BINARY_DIR}/FinceptTerminal-notarize.zip"
                    --apple-id "${FINCEPT_MACOS_NOTARY_APPLE_ID}"
                    --team-id  "${FINCEPT_MACOS_NOTARY_TEAM_ID}"
                    --password "${FINCEPT_MACOS_NOTARY_PASSWORD}"
                    --wait
                COMMAND xcrun stapler staple "$<TARGET_BUNDLE_DIR:FinceptTerminal>"
                DEPENDS sign-macos
                COMMENT "Notarizing + stapling FinceptTerminal.app..."
                VERBATIM)
        endif()
    endif()
endif()

# Windows: Authenticode signing via signtool
if(WIN32)
    set(FINCEPT_WIN_SIGN_CERT     "" CACHE FILEPATH "Path to .pfx code-signing certificate")
    set(FINCEPT_WIN_SIGN_PASSWORD "" CACHE STRING   "Password for the .pfx certificate")
    set(FINCEPT_WIN_SIGN_TIMESTAMP_URL
        "http://timestamp.digicert.com" CACHE STRING "RFC 3161 timestamp URL")

    if(FINCEPT_WIN_SIGN_CERT)
        find_program(_FINCEPT_SIGNTOOL signtool
            HINTS ${_fincept_sdk_dirs}
                  "$ENV{WindowsSdkVerBinPath}x64")
        if(_FINCEPT_SIGNTOOL)
            add_custom_target(sign-windows
                COMMAND "${_FINCEPT_SIGNTOOL}" sign
                    /fd SHA256
                    /tr "${FINCEPT_WIN_SIGN_TIMESTAMP_URL}"
                    /td SHA256
                    /f  "${FINCEPT_WIN_SIGN_CERT}"
                    /p  "${FINCEPT_WIN_SIGN_PASSWORD}"
                    "$<TARGET_FILE:FinceptTerminal>"
                COMMENT "Signing FinceptTerminal.exe with Authenticode..."
                VERBATIM)
        else()
            message(WARNING "FINCEPT_WIN_SIGN_CERT set but signtool.exe not found")
        endif()
    endif()
endif()

# ── Build configuration summary ──────────────────────────────────────────────
message(STATUS "")
message(STATUS "============================================================")
message(STATUS "  Fincept Terminal ${CMAKE_PROJECT_VERSION} — build summary")
message(STATUS "============================================================")
message(STATUS "  Qt version        : ${Qt6Core_VERSION}  (pin mode: ${FINCEPT_QT_PIN_MODE})")
message(STATUS "  Build type        : ${CMAKE_BUILD_TYPE}")
message(STATUS "  Platform          : ${CMAKE_SYSTEM_NAME} ${CMAKE_SYSTEM_PROCESSOR}")
message(STATUS "  Compiler          : ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
if(APPLE AND CMAKE_OSX_ARCHITECTURES)
message(STATUS "  macOS arch        : ${CMAKE_OSX_ARCHITECTURES}")
endif()
message(STATUS "------------------------------------------------------------")
message(STATUS "  Excel export      : ${FINCEPT_HAS_PRIVATE_HEADERS}  (Qt6::GuiPrivate / QXlsx)")
if(DEFINED HAS_WEBSOCKETS)
message(STATUS "  WebSockets        : ${HAS_WEBSOCKETS}")
endif()
if(DEFINED HAS_MULTIMEDIA)
message(STATUS "  Multimedia        : ${HAS_MULTIMEDIA}")
endif()
if(DEFINED HAS_TTS)
message(STATUS "  TextToSpeech      : ${HAS_TTS}")
endif()
if(DEFINED HAS_WAYLAND)
message(STATUS "  Wayland (Linux)   : ${HAS_WAYLAND}")
endif()
if(APPLE AND FINCEPT_MACOS_SIGN_IDENTITY)
message(STATUS "  macOS signing     : ON   (target: sign-macos / notarize-macos)")
endif()
if(WIN32 AND FINCEPT_WIN_SIGN_CERT)
message(STATUS "  Windows signing   : ON   (target: sign-windows)")
endif()
message(STATUS "  Tests             : ${FINCEPT_BUILD_TESTS}")
message(STATUS "============================================================")
message(STATUS "")

# ── Linux install rules (Flatpak, system packages) ────────────────────────────
# The binary, scripts/ and the requirements files are installed by the Linux
# branch of the main install rules above (bin/, share/fincept-terminal/...).
# They used to be installed a second time here — with a weaker exclude list,
# requirements-numpy2.txt only, into a directory the setup never searches, and
# (on the IFW path) a raw binary over the linuxdeploy-patched one.
if(UNIX AND NOT APPLE)
    include(GNUInstallDirs)

    # Flatpak packaging files (app ID: in.fincept.FinceptTerminal)
    install(FILES packaging/flatpak/in.fincept.FinceptTerminal.desktop
        DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
    install(FILES packaging/flatpak/in.fincept.FinceptTerminal.metainfo.xml
        DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)

    # Icon — install PNG if present, otherwise skip gracefully.
    # TODO: Add a 256x256+ PNG at resources/in.fincept.FinceptTerminal.png
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/resources/in.fincept.FinceptTerminal.png")
        install(FILES resources/in.fincept.FinceptTerminal.png
            DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/256x256/apps)
    endif()

    # Translations (.qm files generated during build)
    file(GLOB _QM_FILES "${CMAKE_BINARY_DIR}/*.qm")
    if(_QM_FILES)
        install(FILES ${_QM_FILES}
            DESTINATION ${CMAKE_INSTALL_DATADIR}/fincept-terminal/translations)
    endif()
endif()

# ── Test suite (opt-in; see fincept-qt/tests/CMakeLists.txt) ─────────────────
# The EXISTS guard is load-bearing: the tests/ tree is not in the repo yet, and
# a bare add_subdirectory(tests) makes -DFINCEPT_BUILD_TESTS=ON fail at CONFIGURE
# time with "add_subdirectory given source 'tests' which is not an existing
# directory" — i.e. the documented opt-in switch was unusable. Fail soft with a
# clear message instead, so turning the option on is diagnostic rather than fatal.
if(FINCEPT_BUILD_TESTS)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/CMakeLists.txt")
        # enable_testing() MUST be called from the top-level directory. Calling
        # it only inside tests/ writes a CTestTestfile.cmake under build/tests/
        # but none at the build root, so `ctest --test-dir build` fails with
        # "Cannot find file: .../CTestTestfile.cmake" even though the test
        # targets built fine. Scoped inside the option so a normal build still
        # generates no CTest machinery at all.
        enable_testing()
        add_subdirectory(tests)
    else()
        message(WARNING
            "FINCEPT_BUILD_TESTS=ON but ${CMAKE_CURRENT_SOURCE_DIR}/tests/CMakeLists.txt "
            "does not exist — no test targets will be built. Headless self-tests are still "
            "available via the --selftest-* flags on the main binary.")
    endif()
endif()

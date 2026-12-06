cmake_minimum_required(VERSION 3.21)

project(BlackKatRecomp
    VERSION 0.1.0
    DESCRIPTION "Native PC port scaffold for Pirates: The Legend of Black Kat (NTSC-U SLUS-20365)"
    LANGUAGES C CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# The macOS port targets Apple Silicon only (see docs/macos.md). Intel Macs are not supported.
if(APPLE AND NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(arm64|aarch64)$")
    message(FATAL_ERROR
        "BlackKatRecomp on macOS supports Apple Silicon (arm64) only; this configure targets "
        "'${CMAKE_SYSTEM_PROCESSOR}'. Use the macos-release preset on an Apple Silicon Mac.")
endif()

# ps2xRuntime includes <smmintrin.h> directly. Upstream CI passes the same flag.
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64)$")
    add_compile_options(-msse4.1)
endif()

# Opt-in profile-guided optimisation. The linux-release preset does not set this.
# Flags are applied only to the runtime, IOP, launcher, and the hand-written
# blackkat sources — not the ~37k generated EE functions, which would make a
# PGO rebuild take hours for little gain (see docs/pgo.md and tools/pgo.sh).
set(BLACKKAT_PGO "" CACHE STRING "PGO mode: empty (off), generate, or use")
set_property(CACHE BLACKKAT_PGO PROPERTY STRINGS "" generate use)
set(BLACKKAT_PGO_DIR "${CMAKE_BINARY_DIR}/pgo" CACHE PATH
    "Directory for PGO raw profiles and the merged profdata")
set(BLACKKAT_PGO_FILE "${BLACKKAT_PGO_DIR}/default.profdata" CACHE FILEPATH
    "Merged Clang profdata used when BLACKKAT_PGO=use")

string(TOLOWER "${BLACKKAT_PGO}" _bkr_pgo)
set(_bkr_pgo_compile "")
set(_bkr_pgo_link "")
if(_bkr_pgo STREQUAL "generate")
    file(MAKE_DIRECTORY "${BLACKKAT_PGO_DIR}")
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        set(_bkr_pgo_compile "-fprofile-generate=${BLACKKAT_PGO_DIR}")
        set(_bkr_pgo_link "-fprofile-generate=${BLACKKAT_PGO_DIR}")
        message(STATUS "BlackKatRecomp: PGO generate -> ${BLACKKAT_PGO_DIR} (Clang, runtime/launcher/overrides only).")
    elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        set(_bkr_pgo_compile "-fprofile-generate=${BLACKKAT_PGO_DIR}")
        set(_bkr_pgo_link "-fprofile-generate=${BLACKKAT_PGO_DIR}")
        message(STATUS "BlackKatRecomp: PGO generate -> ${BLACKKAT_PGO_DIR} (GCC, runtime/launcher/overrides only).")
    else()
        message(FATAL_ERROR "BLACKKAT_PGO=generate requires Clang or GCC (this compiler is ${CMAKE_CXX_COMPILER_ID})")
    endif()
elseif(_bkr_pgo STREQUAL "use")
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        if(NOT EXISTS "${BLACKKAT_PGO_FILE}")
            message(FATAL_ERROR
                "BLACKKAT_PGO=use needs a merged profile at BLACKKAT_PGO_FILE=${BLACKKAT_PGO_FILE}. "
                "Run the generate build, train, and llvm-profdata merge (see tools/pgo.sh).")
        endif()
        set(_bkr_pgo_compile "-fprofile-use=${BLACKKAT_PGO_FILE};-Wno-error=profile-instr-out-of-date;-Wno-error=profile-instr-unprofiled")
        set(_bkr_pgo_link "-fprofile-use=${BLACKKAT_PGO_FILE}")
        message(STATUS "BlackKatRecomp: PGO use <- ${BLACKKAT_PGO_FILE} (Clang, runtime/launcher/overrides only)")
    elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        set(_bkr_pgo_compile "-fprofile-use=${BLACKKAT_PGO_DIR};-fprofile-correction;-Wno-missing-profile")
        set(_bkr_pgo_link "-fprofile-use=${BLACKKAT_PGO_DIR};-fprofile-correction")
        message(STATUS "BlackKatRecomp: PGO use <- ${BLACKKAT_PGO_DIR} (GCC, runtime/launcher/overrides only)")
    else()
        message(FATAL_ERROR "BLACKKAT_PGO=use requires Clang or GCC (this compiler is ${CMAKE_CXX_COMPILER_ID})")
    endif()
elseif(NOT _bkr_pgo STREQUAL "")
    message(FATAL_ERROR "BLACKKAT_PGO must be empty, generate, or use (got '${BLACKKAT_PGO}')")
endif()

# Applied after the relevant targets exist (see bkr_apply_pgo() below).
function(bkr_apply_pgo)
    if(NOT _bkr_pgo_compile AND NOT _bkr_pgo_link)
        return()
    endif()
    foreach(_bkr_pgo_tgt IN ITEMS ps2_runtime ps2_iop blackkat_launcher)
        if(TARGET ${_bkr_pgo_tgt})
            if(_bkr_pgo_compile)
                target_compile_options(${_bkr_pgo_tgt} PRIVATE ${_bkr_pgo_compile})
            endif()
            if(_bkr_pgo_link)
                # STATIC libs still accept link options for dependents in some CMake
                # versions; the executable also gets them explicitly.
                target_link_options(${_bkr_pgo_tgt} PRIVATE ${_bkr_pgo_link})
            endif()
        endif()
    endforeach()
    if(TARGET blackkat)
        # Do not pass compile flags to the 37k generated EE sources on this target.
        if(_bkr_pgo_compile)
            set_property(SOURCE
                "${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp"
                "${CMAKE_CURRENT_SOURCE_DIR}/src/overrides/blackkat_slus_20365.cpp"
                APPEND PROPERTY COMPILE_OPTIONS ${_bkr_pgo_compile})
        endif()
        if(_bkr_pgo_link)
            target_link_options(blackkat PRIVATE ${_bkr_pgo_link})
        endif()
    endif()
endfunction()


# The Vita toolchain probe in PS2Recomp switches the whole build if this is set.
if(DEFINED ENV{VITASDK} AND NOT CMAKE_TOOLCHAIN_FILE)
    message(STATUS "Unsetting VITASDK so the Black Kat host build stays native")
    unset(ENV{VITASDK})
endif()

# Studio is a separate GUI and the test suite is upstream's. The default build
# is the recompiler, the analyzer, the runtime, and the blackkat host.
set(PS2X_BUILD_RECOMP ON CACHE BOOL "Build ps2_recomp")
set(PS2X_BUILD_ANALYZER ON CACHE BOOL "Build ps2_analyzer")
set(PS2X_BUILD_RUNTIME ON CACHE BOOL "Build ps2xRuntime")
set(PS2X_BUILD_STUDIO OFF CACHE BOOL "Build ps2xStudio (not required to port Black Kat)")
set(PS2X_BUILD_TEST OFF CACHE BOOL "Build ps2xTest")

# The port needs BlackKatRecomp's changes on top of the pinned PS2Recomp (patches/ps2recomp-series).
# Configure only checks them (no files are modified); tools/apply_patches.sh applies them.
option(BKR_APPLY_PATCHES "Check at configure time that the PS2Recomp patch series is applied" ON)
if(BKR_APPLY_PATCHES)
    find_program(BKR_BASH bash REQUIRED)
    execute_process(
        COMMAND "${BKR_BASH}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/apply_patches.sh" --check --quiet
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        RESULT_VARIABLE bkr_patch_result
        OUTPUT_VARIABLE bkr_patch_out
        ERROR_VARIABLE bkr_patch_err)
    if(bkr_patch_result EQUAL 2)
        message(FATAL_ERROR "PS2Recomp patches are not applied to third_party/PS2Recomp.\n"
            "Run from the repository root:  tools/apply_patches.sh\n"
            "(or configure with -DBKR_APPLY_PATCHES=OFF to skip this check)\n${bkr_patch_err}")
    elseif(NOT bkr_patch_result EQUAL 0)
        # Usually local work in the submodule on top of the series: keep building, but say so.
        message(WARNING "third_party/PS2Recomp differs from patches/ps2recomp-series (local changes, or a "
            "conflicting checkout). Run tools/apply_patches.sh --check for details; --reset restores the pin.")
    else()
        message(STATUS "PS2Recomp patch series: applied")
    endif()
endif()

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/PreparePs2RecompOverlay.cmake")
bkr_prepare_ps2recomp_overlay("${CMAKE_CURRENT_SOURCE_DIR}/third_party/PS2Recomp")

add_subdirectory("${BKR_PS2RECOMP_OVERLAY}" "${CMAKE_BINARY_DIR}/ps2recomp")

# Upstream turns IPO on for every Release target. Linking this tree with LTO
# needs much more RAM than a plain -O3 link. Keep the default Linux path
# buildable; opt back in with -DBKR_ENABLE_LTO=ON.
option(BKR_ENABLE_LTO "Enable interprocedural optimization on PS2Recomp targets" OFF)
if(NOT BKR_ENABLE_LTO)
    bkr_disable_ipo_recursive("${BKR_PS2RECOMP_OVERLAY}")
endif()

foreach(bkr_tool IN ITEMS ps2_recomp ps2_analyzer)
    if(TARGET ${bkr_tool})
        set_target_properties(${bkr_tool} PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
        )
    endif()
endforeach()

set(BKR_GENERATED_DIR "${CMAKE_SOURCE_DIR}/build/generated" CACHE PATH
    "Where ps2_recomp writes C++ for SLUS_203.65")
set(BKR_REGISTER_CPP "${BKR_GENERATED_DIR}/register_functions.cpp")

if(NOT TARGET ps2_runtime)
    message(STATUS
        "BlackKatRecomp: ps2_runtime was not built, so the blackkat game target is skipped.")
else()
    # Launcher UI (Dear ImGui through rlImGui, both fetched by PS2Recomp's runtime CMake) in its
    # own library: linking rlImGui to blackkat directly would add its include paths to every
    # generated source and rebuild all of them.
    if(NOT TARGET rlImGui)
        message(FATAL_ERROR "rlImGui target missing (needed by the blackkat launcher)")
    endif()
    # The in-game debug menu (src/debug_menu.cpp, F1) uses the same UI libraries and lives here too.
    add_library(blackkat_launcher STATIC src/launcher.cpp src/debug_menu.cpp src/controls.cpp src/minimap.cpp)
    target_link_libraries(blackkat_launcher PRIVATE rlImGui)
    # ps2_ui.h (where the interface is drawn: OpenGL, or Metal on macOS). Only that header is used from here.
    target_include_directories(blackkat_launcher PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/PS2Recomp/ps2xRuntime/include")
    target_compile_features(blackkat_launcher PRIVATE cxx_std_20)

    add_executable(blackkat
        src/main.cpp
        src/map_reveal.cpp
        src/mem_log.cpp
        src/overrides/blackkat_slus_20365.cpp
    )
    # Native VU1 microprograms (docs/vu1.md). The file is kept out of the public repository, so it
    # is built only when present; without it the runtime runs the microprograms as before.
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/overrides/blackkat_vu1_progs.cpp")
        target_sources(blackkat PRIVATE src/overrides/blackkat_vu1_progs.cpp)
    endif()
    target_link_libraries(blackkat PRIVATE ps2_runtime blackkat_launcher)
    target_include_directories(blackkat PRIVATE "${BKR_GENERATED_DIR}")
    target_compile_features(blackkat PRIVATE cxx_std_20)
    # ARM hosts (Apple Silicon, aarch64 Linux): PS2Recomp maps the SSE intrinsics in its headers
    # to NEON through sse2neon, but it sets the define and include path for its own directory
    # only. The blackkat sources and the generated C++ include the same headers.
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64|ARM64")
        include(FetchContent)
        FetchContent_GetProperties(sse2neon SOURCE_DIR bkr_sse2neon_dir)
        if(NOT bkr_sse2neon_dir)
            message(FATAL_ERROR "ARM host, but PS2Recomp did not fetch sse2neon")
        endif()
        target_compile_definitions(blackkat PRIVATE USE_SSE2NEON)
        target_include_directories(blackkat PRIVATE "${bkr_sse2neon_dir}")
    endif()
    set_target_properties(blackkat PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    if(APPLE)
        # src/main.cpp declares the PGO flush hooks weak. The macOS linker only accepts an
        # undefined weak symbol when it is told the name may be missing (-U); it is then null at
        # run time in builds without instrumentation, as on Linux.
        target_link_options(blackkat PRIVATE
            "LINKER:-U,___llvm_profile_write_file"
            "LINKER:-U,___gcov_dump")
    endif()

    if(EXISTS "${BKR_REGISTER_CPP}")
        file(GLOB BKR_GENERATED_SOURCES CONFIGURE_DEPENDS "${BKR_GENERATED_DIR}/*.cpp")
        target_sources(blackkat PRIVATE ${BKR_GENERATED_SOURCES})
        message(STATUS
            "BlackKatRecomp: compiling recompiled output from ${BKR_GENERATED_DIR}")
    else()
        target_sources(blackkat PRIVATE src/runtime/empty_function_table.cpp)
        message(STATUS
            "BlackKatRecomp: ${BKR_REGISTER_CPP} is not present, so blackkat is built with an empty function table. "
            "The game ELF is not required for this target. Extract game/SLUS_203.65, run ps2_recomp on config/slus_203.65.toml, then reconfigure to compile the generated C++.")
    endif()
endif()

if(TARGET ps2_recomp)
    add_custom_target(recompile
        COMMAND $<TARGET_FILE:ps2_recomp> "${CMAKE_SOURCE_DIR}/config/slus_203.65.toml"
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        DEPENDS ps2_recomp
        COMMENT "Recompile SLUS_203.65 into build/generated"
        USES_TERMINAL
        VERBATIM
    )
endif()

bkr_apply_pgo()

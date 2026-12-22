# Osmium's third-party dependencies, fetched at configure time and pinned.
# Every one of them is approved by the project owner first (spec §4).
#
# To build against a local checkout instead of the pinned copy, set
# FETCHCONTENT_SOURCE_DIR_<NAME> (e.g. FETCHCONTENT_SOURCE_DIR_SLAG); the
# "local-*" presets in CMakeUserPresets.json do that for Slag.

include(FetchContent)

# ---------------------------------------------------------------------------
# Slag (zlib): graphics. Pinned to a commit on the `metal` branch until the
# branch is merged into master (spec §12.2). The commit hash is the integrity
# check: git refuses a checkout whose content doesn't match it.
# ---------------------------------------------------------------------------

FetchContent_Declare(Slag
    GIT_REPOSITORY https://github.com/Joshua-A-Shelton/Slag.git
    GIT_TAG bd29bf973f449a6dc0b58324995c5f0c3db74da4 # metal: "Time render graph passes on the GPU (ADR 0075)"
)
# Osmium builds neither Slag's tests nor its samples, and doesn't use its
# render graph (Osmium draws 2D quads; spec §10.3).
set(SLAG_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(SLAG_BUILD_SAMPLES OFF CACHE BOOL "" FORCE)
set(SLAG_BUILD_RENDERGRAPH OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(Slag)
# The version of the D3D12 Agility SDK it uses (Windows), which executables
# have to export. Slag sets it only for its own directories.
if(SLAG_BACKEND_D3D12)
    get_directory_property(SLAG_AGILITY_SDK_VERSION DIRECTORY "${slag_SOURCE_DIR}"
                           DEFINITION SLAG_AGILITY_SDK_VERSION)
endif()

# ---------------------------------------------------------------------------
# SDL3 (zlib): windows, input, clipboard, DPI (spec §4.1). The same release
# and hash Slag's samples use. Built static, with the subsystems Osmium
# doesn't use turned off to keep the build and the binary small.
# ---------------------------------------------------------------------------

FetchContent_Declare(SDL3
    URL https://github.com/libsdl-org/SDL/releases/download/release-3.4.18/SDL3-3.4.18.tar.gz
    URL_HASH SHA256=9c75cf16330322c217dedd2e0609f1124f1b54b8633e763467b4684d0f4334a3)
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
# Audio, camera, game controllers, SDL's own GPU and 2D renderers, OpenGL and
# SDL's Vulkan loader (Slag has its own) are never used by Osmium.
foreach(_osmium_sdl_off SDL_AUDIO SDL_CAMERA SDL_GPU SDL_RENDER SDL_HAPTIC SDL_HIDAPI SDL_JOYSTICK SDL_SENSOR
                        SDL_POWER SDL_OPENGL SDL_OPENGLES SDL_VULKAN)
    set(${_osmium_sdl_off} OFF CACHE BOOL "" FORCE)
endforeach()
FetchContent_MakeAvailable(SDL3)

# ---------------------------------------------------------------------------
# doctest (MIT): unit tests only, never linked into Osmium itself. The same
# release Slag's tests use.
# ---------------------------------------------------------------------------

if(OSMIUM_BUILD_TESTS)
    FetchContent_Declare(doctest
        URL https://github.com/doctest/doctest/archive/refs/tags/v2.5.3.tar.gz
        URL_HASH SHA256=174ebc4e769928959614789c5b4e9c3d0a0f81a62bb608756b127bfebfb21331)
    FetchContent_MakeAvailable(doctest)
    # doctest_discover_tests(): registers each test case with CTest.
    include("${doctest_SOURCE_DIR}/scripts/cmake/doctest.cmake")
endif()

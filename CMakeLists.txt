cmake_minimum_required(VERSION 3.25)

project(Osmium
    VERSION 0.1.0
    DESCRIPTION "A GPU-rendered code editor built on Slag"
    LANGUAGES CXX C) # C: SDL3 is a C library built from source

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

option(OSMIUM_BUILD_TESTS "Build Osmium's unit tests" ${PROJECT_IS_TOP_LEVEL})
option(OSMIUM_BUILD_TOOLS "Build Osmium's development tools (textlab)" ${PROJECT_IS_TOP_LEVEL})

# Settings every Osmium target shares (spec §11): C++23, no exceptions,
# no RTTI, warnings on. Linked by every module instead of repeating them.
add_library(osmium_options INTERFACE)
target_compile_features(osmium_options INTERFACE cxx_std_23)
if(MSVC)
    # /Zc:preprocessor: the standard's preprocessor. MSVC's old one, still
    # its default, mishandles raw strings (R"(...)") inside macros.
    # _CRT_SECURE_NO_WARNINGS: no advice against standard C functions.
    target_compile_options(osmium_options INTERFACE /W4 /EHs-c- /GR- /utf-8 /Zc:preprocessor)
    target_compile_definitions(osmium_options INTERFACE _HAS_EXCEPTIONS=0 _CRT_SECURE_NO_WARNINGS)
else()
    # -Wno-missing-field-initializers: Slag's descriptor structs are meant to
    # be filled with designated initializers that name only what differs from
    # the defaults, which GCC would otherwise warn about.
    target_compile_options(osmium_options INTERFACE
        -Wall -Wextra -Wshadow -Wno-missing-field-initializers -fno-exceptions -fno-rtti)
endif()

# Third-party code: Slag and SDL3, pinned (spec §4.1, §12.2).
include(OsmiumDependencies)
include(OsmiumDotNet)

if(MSVC)
    # CMake turns exceptions on by default. Taken out for our own code, which
    # turns them off, or every file would give a warning about having both.
    string(REPLACE "/EHsc" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
endif()

# Modules (spec §6.3). Each one is a static library that may only link
# modules below it: core at the bottom; platform, render and text above it;
# app on top.
add_subdirectory(src/core)
add_subdirectory(src/platform)
add_subdirectory(src/render)
add_subdirectory(src/text)
add_subdirectory(src/buffer)
add_subdirectory(src/lsp)
add_subdirectory(src/ui)
add_subdirectory(src/project)
add_subdirectory(src/editor)
add_subdirectory(src/plugins)
add_subdirectory(src/app)
if(OSMIUM_BUILD_TOOLS)
    add_subdirectory(tools/textlab)
endif()

if(OSMIUM_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

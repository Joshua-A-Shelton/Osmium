# Builds C# projects along with the rest (spec §12): the plugin host, the
# plugins that come with Osmium, and their tests. Without the .NET SDK
# everything else is still built, and Osmium runs without plugins.

find_program(OSMIUM_DOTNET dotnet)
set(OSMIUM_HAS_DOTNET OFF)
if(OSMIUM_DOTNET)
    # There may be only the runtime.
    execute_process(COMMAND "${OSMIUM_DOTNET}" --list-sdks OUTPUT_VARIABLE _osmium_sdks ERROR_QUIET)
    string(REGEX MATCH "(^|\n)([0-9][0-9]+)\\." _osmium_sdk "${_osmium_sdks}") # 10 or newer
    if(_osmium_sdk)
        set(OSMIUM_HAS_DOTNET ON)
    endif()
endif()
if(NOT OSMIUM_HAS_DOTNET)
    message(WARNING "The .NET SDK (10 or newer) wasn't found: Osmium is built without plugins.")
endif()

# Everything goes below this: bin/<project>/<debug or release>.
set(OSMIUM_DOTNET_OUTPUT "${PROJECT_BINARY_DIR}/dotnet")
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(OSMIUM_DOTNET_CONFIGURATION Debug)
else()
    set(OSMIUM_DOTNET_CONFIGURATION Release)
endif()
string(TOLOWER "${OSMIUM_DOTNET_CONFIGURATION}" OSMIUM_DOTNET_FOLDER)

# osmium_add_dotnet_project(<target> <project file> SOURCES <folders>...)
#
# Builds it when a file in one of the folders has changed. One project after
# another, as they share what they're made from.
function(osmium_add_dotnet_project target project)
    cmake_parse_arguments(PARSE_ARGV 2 arg "" "" "SOURCES")
    set(sources "${PROJECT_SOURCE_DIR}/Directory.Build.props")
    foreach(folder IN LISTS arg_SOURCES)
        file(GLOB_RECURSE found CONFIGURE_DEPENDS "${folder}/*.cs" "${folder}/*.csproj" "${folder}/*.json")
        list(APPEND sources ${found})
    endforeach()
    set(stamp "${OSMIUM_DOTNET_OUTPUT}/${target}.stamp")
    add_custom_command(OUTPUT "${stamp}"
        COMMAND "${OSMIUM_DOTNET}" build "${project}" --configuration ${OSMIUM_DOTNET_CONFIGURATION}
                --nologo --verbosity quiet --artifacts-path "${OSMIUM_DOTNET_OUTPUT}" "-p:Version=${PROJECT_VERSION}"
        COMMAND "${CMAKE_COMMAND}" -E touch "${stamp}"
        DEPENDS ${sources}
        JOB_POOL osmium_dotnet
        COMMENT "Building ${target}"
        VERBATIM)
    add_custom_target(${target} ALL DEPENDS "${stamp}")
endfunction()
set_property(GLOBAL APPEND PROPERTY JOB_POOLS osmium_dotnet=1)

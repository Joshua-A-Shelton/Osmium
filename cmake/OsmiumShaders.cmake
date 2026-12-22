# Shaders compiled into Osmium's executable (spec §10.3).
#
#   osmium_embed_shader(<target> SOURCE <file.slang> ENTRY <name> STAGE <vertex|pixel|compute> NAME <variable>)
#
# Compiles the entry point with Slag's slag_add_shader (SPIR-V and/or DXIL,
# depending on which Slag backends are on), then turns the binaries into a
# generated .cpp that defines `const EmbeddedShader <variable>` and adds it
# to <target>. Declare the variable in a header with
# `extern const EmbeddedShader <variable>;`.

# Slag's slag_add_shader() relies on variables (slangc flags, where
# slag.slang lives) that SlagShaders.cmake sets in Slag's own directory
# scope, which Osmium's directories can't see. Including it again here sets
# them for Osmium too.
include("${slag_SOURCE_DIR}/cmake/SlagShaders.cmake")

set(OSMIUM_EMBED_SHADER_SCRIPT "${CMAKE_CURRENT_LIST_DIR}/EmbedShader.cmake")

function(osmium_embed_shader target)
    cmake_parse_arguments(ARG "" "SOURCE;ENTRY;STAGE;NAME" "" ${ARGN})
    slag_add_shader(${target} SOURCE ${ARG_SOURCE} ENTRY ${ARG_ENTRY} STAGE ${ARG_STAGE})

    # Where slag_add_shader writes its output.
    get_filename_component(_name "${ARG_SOURCE}" NAME_WE)
    set(_dir "${CMAKE_CURRENT_BINARY_DIR}/shaders")
    set(_inputs)
    set(_arguments)
    if(SLAG_BACKEND_VULKAN)
        list(APPEND _inputs "${_dir}/${_name}.${ARG_ENTRY}.spv")
        list(APPEND _arguments "-DSPIRV=${_dir}/${_name}.${ARG_ENTRY}.spv")
    endif()
    if(SLAG_BACKEND_D3D12)
        list(APPEND _inputs "${_dir}/${_name}.${ARG_ENTRY}.dxil")
        list(APPEND _arguments "-DDXIL=${_dir}/${_name}.${ARG_ENTRY}.dxil")
    endif()

    set(_cpp "${CMAKE_CURRENT_BINARY_DIR}/embedded/${ARG_NAME}.cpp")
    add_custom_command(OUTPUT "${_cpp}"
        COMMAND ${CMAKE_COMMAND} -DNAME=${ARG_NAME} ${_arguments} -DOUTPUT=${_cpp} -P "${OSMIUM_EMBED_SHADER_SCRIPT}"
        DEPENDS ${_inputs} "${OSMIUM_EMBED_SHADER_SCRIPT}"
        COMMENT "Embedding ${_name}.${ARG_ENTRY}"
        VERBATIM)
    target_sources(${target} PRIVATE "${_cpp}")
endfunction()

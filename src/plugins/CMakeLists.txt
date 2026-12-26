# plugins: the C# side of plugins (spec §9). Osmium.Plugins is what they're
# written against, and osmium-plugin-host runs them. The editor's side is in
# src/editor (Plugins, PluginHost).
set(OSMIUM_PLUGIN_HOST "${OSMIUM_DOTNET_OUTPUT}/bin/osmium-plugin-host/${OSMIUM_DOTNET_FOLDER}/osmium-plugin-host")
if(WIN32)
    string(APPEND OSMIUM_PLUGIN_HOST ".exe")
endif()
set(OSMIUM_PLUGIN_HOST "${OSMIUM_PLUGIN_HOST}" PARENT_SCOPE)
if(OSMIUM_HAS_DOTNET)
    osmium_add_dotnet_project(osmium_plugin_host
        "${CMAKE_CURRENT_SOURCE_DIR}/osmium-plugin-host/osmium-plugin-host.csproj"
        SOURCES "${CMAKE_CURRENT_SOURCE_DIR}")
endif()

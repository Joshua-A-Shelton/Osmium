# core: foundations every other module may use. No SDL, no Slag (spec §6.3).
add_library(osmium_core STATIC
    Error.h
    Log.h
    Log.cpp)
# Headers are included as "core/Log.h", so the include root is src/.
target_include_directories(osmium_core PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(osmium_core PUBLIC osmium_options)

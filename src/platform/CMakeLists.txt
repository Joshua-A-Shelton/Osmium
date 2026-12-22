# platform: windows and events through SDL3 (spec §6.3). SDL is linked
# PRIVATE, so modules above can't include SDL headers by accident.
add_library(osmium_platform STATIC
    Event.h
    Platform.h
    Platform.cpp)
target_link_libraries(osmium_platform
    PUBLIC osmium_core
    PRIVATE SDL3::SDL3-static)

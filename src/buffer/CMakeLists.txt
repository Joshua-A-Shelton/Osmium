# buffer: text storage (spec §6.3, §7). No SDL, no Slag: everything here
# can be tested without a window or a GPU.
add_library(osmium_buffer STATIC
    Rope.h
    Rope.cpp)
target_link_libraries(osmium_buffer PUBLIC osmium_core)

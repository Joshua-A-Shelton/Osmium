# buffer: text storage and searching in it (spec §6.3, §7). No SDL, no Slag: everything here
# can be tested without a window or a GPU.
add_library(osmium_buffer STATIC
    Encoding.h
    Encoding.cpp
    Rope.h
    Rope.cpp
    TextSearch.h
    TextSearch.cpp)
target_link_libraries(osmium_buffer PUBLIC osmium_core)

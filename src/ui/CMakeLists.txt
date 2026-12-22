# ui: our own retained-mode toolkit (spec §10.1): the widget tree, layout,
# event routing and shortcuts. It links neither platform nor render: events are plain
# data (platform/Event.h) and the draw list is only passed along, so all of
# it is unit tested without a window or a GPU.
add_library(osmium_ui STATIC
    Box.h
    Box.cpp
    Drag.h
    Keymap.h
    Keymap.cpp
    Tree.h
    Tree.cpp
    Widget.h
    Widget.cpp)
target_link_libraries(osmium_ui PUBLIC osmium_core)

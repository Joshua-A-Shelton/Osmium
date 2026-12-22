# project: the folder that's open (spec §10.6): its file tree, and later
# .gitignore, the file watcher and searching. No widgets and no threads of
# its own, so all of it is unit tested.
add_library(osmium_project STATIC
    FileTree.h
    FileTree.cpp
    Ignore.h
    Ignore.cpp
    Project.h
    Project.cpp)
target_link_libraries(osmium_project PUBLIC osmium_core)

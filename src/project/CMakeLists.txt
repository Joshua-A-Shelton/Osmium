# project: the folder that's open (spec §10.6): its file tree,
# .gitignore, and later searching; and noticing changes on disk, which has a thread. No widgets, so
# all of it is unit tested.
add_library(osmium_project STATIC
    FileTree.h
    FileTree.cpp
    FolderChanges.h
    FolderWatcher.h
    Ignore.h
    Ignore.cpp
    Project.h
    Project.cpp)
if(WIN32)
    target_sources(osmium_project PRIVATE FolderWatcherWindows.cpp)
else()
    target_sources(osmium_project PRIVATE FolderWatcherLinux.cpp)
endif()
target_link_libraries(osmium_project PUBLIC osmium_core)

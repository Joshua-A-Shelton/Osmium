# project: the folder that's open (spec §10.6): its file tree,
# .gitignore, noticing changes on disk (which has a thread), the system's
# trash, the list for quick open, and searching and replacing in files. No widgets, so all of it is unit tested.
add_library(osmium_project STATIC
    CompileCommands.h
    CompileCommands.cpp
    FileList.h
    FileList.cpp
    FileReplace.h
    FileReplace.cpp
    FileSearch.h
    FileSearch.cpp
    FileTree.h
    FileTree.cpp
    FolderChanges.h
    FolderWatcher.h
    Ignore.h
    Ignore.cpp
    Project.h
    Project.cpp
    Trash.h)
if(WIN32)
    target_sources(osmium_project PRIVATE FolderWatcherWindows.cpp TrashWindows.cpp)
    target_link_libraries(osmium_project PRIVATE ole32 shell32 uuid) # parts of Windows, for its Recycle Bin
else()
    target_sources(osmium_project PRIVATE FolderWatcherLinux.cpp TrashLinux.cpp)
endif()
target_link_libraries(osmium_project PUBLIC osmium_core osmium_buffer)

# core: foundations every other module may use. No SDL, no Slag (spec §6.3).
add_library(osmium_core STATIC
    Characters.h
    Characters.cpp
    Error.h
    File.h
    File.cpp
    FileLock.h
    FileLock.cpp
    Fuzzy.h
    Fuzzy.cpp
    Json.h
    Json.cpp
    Log.h
    Log.cpp
    Ref.h
    Regex.h
    Regex.cpp
    RegexProgram.h
    RegexProgram.cpp
    RegexTable.h
    RegexTable.cpp
    WorkerPool.h
    WorkerPool.cpp
    Utf8.h
    Utf8.cpp)
# Headers are included as "core/Log.h", so the include root is src/.
target_include_directories(osmium_core PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(osmium_core PUBLIC osmium_options)

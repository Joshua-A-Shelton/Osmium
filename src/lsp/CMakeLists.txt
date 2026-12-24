# lsp: talking to language servers (spec §8.1): the messages, and a client for
# one running server. No SDL and no Slag, so all of it is unit tested.
add_library(osmium_lsp STATIC
    Client.h
    Client.cpp
    Message.h
    Message.cpp
    Protocol.h
    Protocol.cpp)
target_link_libraries(osmium_lsp PUBLIC osmium_core osmium_buffer osmium_platform)

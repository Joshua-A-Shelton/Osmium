#pragma once

// How messages travel to and from a server: each with a header that says how
// long it is.
//
//   Content-Length: 52\r\n
//   \r\n
//   {"jsonrpc":"2.0","id":1,"method":"shutdown"}

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace osmium::lsp {

std::string framed(std::string_view message);

// Takes a server's output in pieces, and gives the messages in it.
class MessageReader
{
public:
    void add(std::string_view text)
    {
        // What's been given out is dropped only now and then.
        if (position > received.size() / 2)
        {
            received.erase(0, position);
            position = 0;
        }
        received += text;
    }
    // Nothing if none is complete yet.
    std::optional<std::string> next();
    // It isn't messages, so nothing after it can be made out either.
    bool isBroken() const
    {
        return broken;
    }

private:
    std::string received;
    size_t position = 0; // up to where it's been given out
    bool broken = false;
};

} // namespace osmium::lsp

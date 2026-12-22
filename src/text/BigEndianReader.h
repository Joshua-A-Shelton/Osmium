#pragma once

// Reads big-endian numbers out of a byte buffer, as font files store them.
//
// Font files are untrusted input: a broken or malicious font must produce an
// error, never a crash or an out-of-bounds read. So every read here is
// bounds-checked. A read past the end returns 0 and puts the reader into a
// failed state that stays failed ("sticky"); the caller checks ok() once
// after a group of reads instead of after every single one.

#include <cstddef>
#include <cstdint>
#include <span>

namespace osmium::text {

class BigEndianReader
{
public:
    explicit BigEndianReader(std::span<const std::byte> bytes, size_t start = 0)
        : data(bytes)
        , position(start)
    {
        if (start > bytes.size())
        {
            failed = true;
        }
    }

    // False once any read or seek went out of bounds.
    bool ok() const
    {
        return !failed;
    }

    size_t offset() const
    {
        return position;
    }

    void seek(size_t offset)
    {
        if (offset > data.size())
        {
            failed = true;
            return;
        }
        position = offset;
    }

    void skip(size_t count)
    {
        seek(position + count);
    }

    uint8_t u8()
    {
        return static_cast<uint8_t>(read(1));
    }

    int8_t i8()
    {
        return static_cast<int8_t>(u8());
    }

    uint16_t u16()
    {
        return static_cast<uint16_t>(read(2));
    }

    int16_t i16()
    {
        return static_cast<int16_t>(u16());
    }

    uint32_t u32()
    {
        return static_cast<uint32_t>(read(4));
    }

    // F2DOT14: a signed fixed-point number with 2 integer bits and 14
    // fraction bits, used for scale factors in composite glyphs.
    float f2dot14()
    {
        return static_cast<float>(i16()) / 16384.0f;
    }

private:
    // Assembles `size` bytes, most significant first.
    uint32_t read(size_t size)
    {
        if (failed || size > data.size() - position)
        {
            failed = true;
            return 0;
        }
        uint32_t value = 0;
        for (size_t i = 0; i < size; ++i)
        {
            value = (value << 8) | static_cast<uint32_t>(data[position + i]);
        }
        position += size;
        return value;
    }

    std::span<const std::byte> data;
    size_t position = 0;
    bool failed = false;
};

} // namespace osmium::text

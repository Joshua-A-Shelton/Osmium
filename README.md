# Osmium

A GPU-rendered code editor built on [Slag](https://github.com/Joshua-A-Shelton/Slag).
Early development; the design is in [`docs/spec.md`](docs/spec.md).

Licensed under zlib (`LICENSE`).

## Building

Needs CMake 3.25+, Ninja, a C++23 compiler (GCC 14+, Clang 18+, or current
MSVC), and a GPU that meets Slag's baseline (on Linux: Vulkan 1.4 with
`VK_EXT_descriptor_heap`, e.g. Mesa 26.2+). The .NET SDK (10 or newer)
is needed for plugins; without it, Osmium is built without them.

```bash
cmake --preset debug && cmake --build --preset debug
```

```bash
./build/debug/src/app/osmium
```

Presets: `debug` (Slag validation on) and `release`. To build against a
local Slag checkout, set `FETCHCONTENT_SOURCE_DIR_SLAG`, or add `local-*`
presets that set it in your own `CMakeUserPresets.json`.

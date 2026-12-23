# text: fonts, and later shaping, glyph caching and layout (spec §6.3, §10.4).
# No SDL, no Slag: everything here can be tested without a window or GPU.
add_library(osmium_text STATIC
    BigEndianReader.h
    Font.h
    Font.cpp
    CoverageRasterizer.h
    CoverageRasterizer.cpp
    Msdf.h
    Msdf.cpp
    Polynomial.h
    Polynomial.cpp
    Geometry.h
    Overlaps.h
    Overlaps.cpp
    SkylinePacker.h
    SkylinePacker.cpp
    GlyphAtlas.h
    GlyphAtlas.cpp
    GlyphCache.h
    GlyphCache.cpp
    Typeface.h
    Typeface.cpp
    FontFinder.h
    FontFinder.cpp)
target_link_libraries(osmium_text PUBLIC osmium_core)

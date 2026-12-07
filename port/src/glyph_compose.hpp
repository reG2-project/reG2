// Letters a style's fonts lack, built from the font's own glyphs: a base letter and a mark taken from an accented
// letter the font has (tilde from Ñ, acute from Ó, a dot of Ö's dieresis, Ç's cedilla mirrored for the ogonek), or
// drawn in the font's colours (Ł's stroke, a tilde where the font has no Ñ). No game headers: tools use it too.
#pragma once

#include "types.hpp"
#include <vector>

namespace PortGlyphCompose
{
// A glyph's 8-bit pixels, 0 transparent; stride bytes from a row to the next.
struct View
{
    s32 mWidth;
    s32 mHeight;
    s32 mStride;
    const u8* mpPixels;
};

struct Canvas
{
    s32 mWidth;
    s32 mHeight;
    std::vector<u8> mPixels; // mWidth bytes a row
};

// A font's glyph by the game's glyph code (33 to 176: ASCII, then the western accented letters); false where the font
// has none.
typedef bool (*GetGlyphFn)(void* pContext, u16 glyph_code, View* pOut);

// The letters built, by Unicode code point.
extern const u16 kLetters[];
extern const s32 kLetterCount;

// Builds letter (one of kLetters) in the font; false if its base letter is missing.
bool Compose(GetGlyphFn getGlyph, void* pContext, u16 letter, Canvas* pOut);
} // namespace PortGlyphCompose

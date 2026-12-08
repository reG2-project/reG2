// The large kanji fonts (201-203) with the port's CJK font: full width characters from the font file's large masks
// (KBnn chunks), drawn in the colours, outline, bevel and drop shadow of the style's own big Latin font, which
// draws the Latin characters itself.
#pragma once

#include "types.hpp"
#include <stddef.h>

struct sprite_index;
struct STexture;

namespace PortKanjiBig
{
// The masks of a font file: em x em bits a glyph, in KBIT's order; none after Clear.
void AddMasks(s32 em, const u8* pData, size_t size);
void ClearMasks();
// The style changed or the font is freed: the glyphs built so far go.
void Reset();

// The sprite and texture of a character in a large font; false where the font has no such glyph.
bool Glyph(u16 font_type, wchar_t text_char, u16 glyph_index, s32 palette_type, s16 palette, sprite_index** ppSprite,
           STexture** ppTexture);
// 0 where Glyph has nothing.
u16 Width(u16 font_type, wchar_t text_char, u16 glyph_index);
u16 SpaceWidth(u16 font_type);
s16 LineSpacing(u16 font_type);
} // namespace PortKanjiBig

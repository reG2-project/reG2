// The game's Japanese text path (KanjiFont, fonts 101-107 and 201-203) for the port's CJK languages, with the port's own
// font in data\kanji.dat's format (port/tools/kanji_font.py), and glyph textures of the port's own for any kanji font.
#pragma once

#include "types.hpp"
#include <stddef.h>

class KanjiFont;
struct sprite_index;
struct STexture;

namespace PortKanji
{
// Picks the language's font (registry code, NULL for none); a TextTable's ctor calls it.
void Select(const char* pLanguage);
// The selected language draws its text through the Japanese path.
bool Active();

// The text code of a code point: below 0x100 as it is, else never ending in 0x00, which KIDX keeps for codes below
// 0x100 (code << 8). 0 outside the BMP.
u16 TextCode(u32 code_point);

// Fills the font's KIDX and KBIT from the port's data, instead of data\kanji.dat; false when the language has none.
bool Load(KanjiFont* pFont);
// The glyph texture of a character in the font's current colours, rendered at its first use.
STexture* Texture(KanjiFont* pFont, wchar_t text_char, bool large);
// The style changed: textures in its kanji sprite's palette from now on.
void Reset(KanjiFont* pFont);
void Free(KanjiFont* pFont);

// With the port's font, characters below 0x100 are drawn at their own width: their sprite size, else pDefault.
sprite_index* Sprite(sprite_index* pDefault, u16 font_type, wchar_t text_char);
// Their width, 0 for the font's standard width.
u16 Width(u16 font_type, wchar_t text_char);
u16 SpaceWidth(u16 font_type);

// TextTable::InsertLineBreaksAndGetNumLines for CJK text: lines also break between characters, not before closing
// punctuation nor after opening punctuation, and not inside runs of Latin letters and digits. Returns the line count.
s32 InsertLineBreaks(wchar_t* pDest, const wchar_t* pSrc, s32 max_width, u16 font_type);

// After the LANGUAGE option made a new gText_0x14: the kanji font made or freed to match, the fonts set again.
void LanguageChanged();
} // namespace PortKanji

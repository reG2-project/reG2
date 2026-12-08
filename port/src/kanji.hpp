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
// The font loaded is the port's own, not the game's data\kanji.dat.
bool Ours();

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

// With the port's font: in the small fonts the characters below 0x100 at their own width, in the large ones the
// style's big Latin font's look (kanji_big.hpp). Leaves the sprite and texture where neither applies.
void Glyph(u16 font_type, wchar_t text_char, s32 palette_type, s16 palette, sprite_index** ppSprite, STexture** ppTexture);
// Their width, space width and line spacing; 0 for the font's standard ones.
u16 Width(u16 font_type, wchar_t text_char);
u16 SpaceWidth(u16 font_type);
s16 LineSpacing(u16 font_type);

// TextTable::InsertLineBreaksAndGetNumLines for CJK text: lines also break between characters, not before closing
// punctuation nor after opening punctuation, and not inside runs of Latin letters and digits. Returns the line count.
s32 InsertLineBreaks(wchar_t* pDest, const wchar_t* pSrc, s32 max_width, u16 font_type);

// A brief's length in reading time, as Latin characters: CJK ones count 3 each, the original's count
// (num_chars) otherwise.
s32 ReadingLength(const wchar_t* pText, s32 num_chars);

// The character's 16x16 1 bpp bitmap in the loaded font (rows of 2 bytes, high bit leftmost) and its width (narrower
// below 0x100 in the port's font); NULL without a font.
const u8* Bitmap(wchar_t text_char, s32* pWidth);

// The port's own menus in CJK text: the kanji font for a Latin font they use (101 white, 102 red for the selected
// fonts, 201 for the title),
// *pScale its size against the Latin one's line height (1 for the title); the font itself and 1 otherwise.
s16 MenuFont(s16 latin_font, f32* pScale);

// After the LANGUAGE option made a new gText_0x14: the kanji font made or freed to match, the fonts set again.
void LanguageChanged();
} // namespace PortKanji

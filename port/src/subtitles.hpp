#pragma once

#include "types.hpp"

struct STexture;
struct Vert;

// DISPLAY's SUBTITLES: the job briefs at the bottom of the screen (Hud_Brief::DrawBrief) in the colours the settings
// pick for their text and their highlighted words, of the font's own and its 9 remaps, alike in every style; with a
// shadow or an outline of the same letters in black, and a dark box behind them.
namespace PortSubtitles
{
// DrawString's palette at a '#', while a brief draws: into the letters between '#'s and out of them. HIGHLIGHT COLOUR is
// for the letters between them, or with KEY WORDS ONLY for the fewer letters, on either side: a brief can be one
// highlight with its key words out of it. False otherwise, for DrawString's own.
bool Toggle(u16 font, s32 textPaletteType, u16 textPalette, s32* pPaletteType, u16* pPalette);
// Whether DrawString draws the letter: in the bright pass, only of a bright colour.
bool Draws();
// DrawString's shade for its letters: 0, black, for a shadow or an outline, 255 otherwise.
u8 Shade();
// DrawString's letter as the brief's pass draws it (gbh_DrawQuad's arguments): not at all (Draws), in its shade, and the
// shadow's or the outline's at each of their places in one draw.
void DrawLetter(s32 flags, STexture* pTexture, Vert* pVerts);
// The brief's box and text as DrawBrief draws them, its first line's top at y on the 640x480 layout: the box goes under
// its face, before it.
void DrawBox(const wchar_t* pStr, s32 y, u16 font);
void DrawText(const wchar_t* pStr, s32 y, u16 font);
} // namespace PortSubtitles

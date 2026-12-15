#include "subtitles.hpp"
#include "pause_menu.hpp"
#include "settings.hpp"
#include "Camera.hpp"
#include "Draw.hpp"
#include "Frontend.hpp"
#include "gtx_0x106C.hpp"
#include "enums.hpp"

#if defined(GTA2_PORT_SDL)
void port_DrawPicture(s32 slot, s32 width, s32 height, const u32* pRgba, const f32* pXyuv, const u32* pColours, s32 count, bool nearest);
void port_DrawQuadCopies(s32 flags, STexture* pTexture, Vert* pVerts, s32 baseColour, const f32* pOffsets, s32 count);
#endif

namespace PortSubtitles
{
namespace
{
// While DrawText draws: the colours of the letters out of and between '#'s, whether the letters are between them, and the
// shade of the pass; in its bright pass, only the letters of a bright colour are drawn.
bool sDrawing;
s32 sOutColour;
s32 sInColour;
bool sHighlighted;
u8 sShade = 255;
bool sBrightPass;
// The shadow's or the outline's offsets in pixels (x, y pairs) while DrawString draws them, each letter at all of them
f32 sCopies[8];
s32 sNumCopies;

// Whether most of a brief's letters are between '#'s: a brief can be one highlight with its key words out of it ("#Apart
// from neutral areas like this one, ... the #Zaibatsu# in grey, ...#"), 204 of the 713 English ones with a '#' and 195 of
// Buka's 714. The original drew those TEAL with GOLD words.
bool MostlyBetween(const wchar_t* pStr)
{
    s32 counts[2] = {0, 0};
    s32 between = 0;
    for (; *pStr; pStr++)
    {
        if (*pStr == L'#')
        {
            between ^= 1;
        }
        else if (*pStr != L' ' && *pStr != L'\n')
        {
            counts[between]++;
        }
    }
    return counts[1] > counts[0];
}

// A colour of the settings' as DrawString's palette: of the font's, 0 its own (sprites_2's 0), 1 to 9 its remaps; one past
// the style's remaps, the font's own.
void Palette(s32 colour, s32* pPaletteType, u16* pPalette)
{
    const s32 font = colour / 2;
    if (font > 0 && font - 1 < gGtx_0x106C->GetPaletteBaseOfType(palette_types_enum::font_remaps_8))
    {
        *pPaletteType = palette_types_enum::font_remaps_8;
        *pPalette = static_cast<u16>(font - 1);
    }
    else
    {
        *pPaletteType = palette_types_enum::sprites_2;
        *pPalette = 0;
    }
}
} // namespace

bool Toggle(u16 font, s32 textPaletteType, u16 textPalette, s32* pPaletteType, u16* pPalette)
{
    // The kanji fonts' remaps are their own (5 for the highlight): left to DrawString.
    if (!sDrawing || font >= 101)
    {
        return false;
    }
    sHighlighted = !sHighlighted;
    if (sHighlighted)
    {
        Palette(sInColour, pPaletteType, pPalette);
    }
    else
    {
        *pPaletteType = textPaletteType;
        *pPalette = textPalette;
    }
    return true;
}

bool Draws()
{
    return !sBrightPass || (sHighlighted ? sInColour : sOutColour) % 2 != 0;
}

u8 Shade()
{
    return sShade;
}

void DrawLetter(s32 flags, STexture* pTexture, Vert* pVerts)
{
    if (!Draws())
    {
        return;
    }
    if (sNumCopies)
    {
#if defined(GTA2_PORT_SDL)
        port_DrawQuadCopies(flags, pTexture, pVerts, sShade, sCopies, sNumCopies);
#else
        // Without the SDL renderer, a quad a copy.
        for (s32 c = 0; c < sNumCopies; c++)
        {
            Vert moved[4];
            for (s32 i = 0; i < 4; i++)
            {
                moved[i] = pVerts[i];
                moved[i].x += sCopies[c * 2];
                moved[i].y += sCopies[c * 2 + 1];
            }
            pgbh_DrawQuad(flags, pTexture, moved, sShade);
        }
#endif
        return;
    }
    pgbh_DrawQuad(flags, pTexture, pVerts, sShade);
}

void DrawBox(const wchar_t* pStr, s32 y, u16 font)
{
#if defined(GTA2_PORT_SDL)
    // The pause menu's MESSAGES draw the briefs on its own page.
    if (!PortSettings::SubtitleBox() || PortPauseMenu::IsDrawingStats())
    {
        return;
    }
    // DrawBrief's face spans about x 8 to 56 and y 412 to 474 of the layout, its text from x 64 and y to 480.
    const f32 scale = gViewCamera->mUiScale.ToFloat();
    const f32 pad = 4 * scale;
    const f32 left = PortUiX(Fix16(8)).ToFloat() - pad;
    const f32 top = PortUiY(Fix16(y < 412 ? y : 412)).ToFloat() - pad;
    const f32 right = PortUiStringX(pStr, Fix16(64), font).ToFloat() + Frontend::GetMaxTextWidth(const_cast<wchar_t*>(pStr), font) * scale + pad;
    const f32 bottom = PortUiY(Fix16(480)).ToFloat() + pad;
    const f32 xyuv[] = {left, top, 0, 0, right, top, 0, 0, right, bottom, 0, 0, left, top, 0, 0, right, bottom, 0, 0, left, bottom, 0, 0};
    // Black at 60%: the letters read on a lit street, the street still shows.
    const u32 kColour = 0x99000000;
    const u32 colours[] = {kColour, kColour, kColour, kColour, kColour, kColour};
    port_DrawPicture(-1, 0, 0, NULL, xyuv, colours, 6, false);
#else
    (void)pStr;
    (void)y;
    (void)font;
#endif
}

void DrawText(const wchar_t* pStr, s32 y, u16 font)
{
    // KEY WORDS ONLY: TEXT COLOUR for most of the letters, HIGHLIGHT COLOUR for the rest, on whichever side of the '#'s
    // they are. Off, as the original: HIGHLIGHT COLOUR between them.
    const bool swap = PortSettings::SubtitleKeyWords() && MostlyBetween(pStr);
    sOutColour = swap ? PortSettings::HighlightColour() : PortSettings::SubtitleColour();
    sInColour = swap ? PortSettings::SubtitleColour() : PortSettings::HighlightColour();
    s32 paletteType;
    u16 palette;
    Palette(sOutColour, &paletteType, &palette);
    const Fix16 x = UI_STR_X(pStr, Fix16(64), font);
    const Fix16 top = UI_Y(Fix16(y));
    const Fix16 scale = gViewCamera->mUiScale;
    sDrawing = true;
    // The shadow and the outline a layout pixel or more out, on whole pixels of the screen. The outline: the letters moved
    // to the four diagonals, which cover the eight neighbours of every pixel of strokes two pixels thick or more, as the
    // font's are (the briefs at the Vita's HUD SCALE: the same pixels as eight). Each letter at all of them in one draw
    // (port_DrawQuadCopies): black over black, in any order the same. A quad a letter and a pass through DrawString each,
    // the eight made a long brief some 1400 quads a frame, 7 ms on the Vita.
    const s32 outline = PortSettings::SubtitleOutline();
    if (outline)
    {
        const f32 px = scale.ToFloat() < 1.5f ? 1.0f : static_cast<f32>(static_cast<s32>(scale.ToFloat() + 0.5f));
        sNumCopies = 0;
        for (s32 dy = -1; dy <= 1; dy += 2)
        {
            for (s32 dx = -1; dx <= 1; dx += 2)
            {
                if (outline == 2 || (dx == 1 && dy == 1))
                {
                    sCopies[sNumCopies * 2] = dx * px;
                    sCopies[sNumCopies * 2 + 1] = dy * px;
                    sNumCopies++;
                }
            }
        }
        sShade = 0;
        sHighlighted = false;
        DrawString(pStr, x, top, font, scale, paletteType, palette, 0, 0);
        sShade = 255;
        sNumCopies = 0;
    }
    sHighlighted = false;
    DrawString(pStr, x, top, font, scale, paletteType, palette, 0, 0);
    // Bright: the letters drawn again, added (CalcQuadFlags' mode 2): twice their colour, as far as white.
    if (sOutColour % 2 || sInColour % 2)
    {
        sBrightPass = true;
        sHighlighted = false;
        DrawString(pStr, x, top, font, scale, paletteType, palette, 2, 31);
        sBrightPass = false;
    }
    sDrawing = false;
}
} // namespace PortSubtitles

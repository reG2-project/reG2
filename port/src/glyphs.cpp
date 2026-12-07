#include "glyphs.hpp"
#include "TextureCache.hpp"
#include "enums.hpp"
#include "gbh_graphics.hpp"
#include "glyph_compose.hpp"
#include "gtx_0x106C.hpp"
#include <map>
#include <memory>
#include <vector>

namespace PortGlyphs
{
namespace
{
const u16 kFirst = 0xE000;

struct Built
{
    sprite_index mSprite; // its pixels in Style::mPixels, 256 bytes a row as the style's pages
    u16 mFont;
    s16 mBasePalette; // the physical palette of the font's base letter
};

struct Style
{
    std::vector<u8> mPixels;
    std::vector<Built> mBuilt;
    std::vector<s32> mIndex; // font * kLetterCount + letter: into mBuilt, -1 where not built
};

std::map<const gtx_0x106C*, std::unique_ptr<Style>> sStyles;

struct FontContext
{
    const gtx_0x106C* mpStyle;
    u16 mFont;
    s32 mCount;
};

s32 FontCount(const gtx_0x106C* pStyle, u16 font)
{
    const font_base* pBase = pStyle->mFontBase;
    const s32 end = font + 1 < pBase->mFontCount ? pBase->mBase[font + 1] : pStyle->mFontBaseTotal;
    return end - pBase->mBase[font];
}

bool GetGlyph(void* pContext, u16 code, PortGlyphCompose::View* pOut)
{
    const FontContext& c = *static_cast<FontContext*>(pContext);
    const s32 off = code - 33;
    if (off < 0 || off >= c.mCount)
    {
        return false;
    }
    const sprite_index* pSprite = &c.mpStyle->mSpriteIndex[c.mpStyle->mSpriteBase2->mFont + c.mpStyle->mFontBase->mBase[c.mFont] + off];
    *pOut = {pSprite->mWidth, pSprite->mHeight, 256, pSprite->mpData};
    return true;
}

s32 LetterIndex(u16 glyph_code)
{
    // By code point: the built letters are all below U+0500.
    static const std::vector<s16> sIndex = []()
    {
        std::vector<s16> index(0x500, -1);
        for (s32 i = 0; i < PortGlyphCompose::kLetterCount; i++)
        {
            index[PortGlyphCompose::kLetters[i]] = static_cast<s16>(i);
        }
        return index;
    }();
    const u32 c = static_cast<u32>(glyph_code) - kFirst;
    return glyph_code >= kFirst && c < sIndex.size() ? sIndex[c] : -1;
}

Style* Build(const gtx_0x106C* pStyle)
{
    auto& pEntry = sStyles[pStyle];
    if (pEntry)
    {
        return pEntry.get();
    }
    pEntry.reset(new Style());
    Style& style = *pEntry;
    const s32 letters = PortGlyphCompose::kLetterCount;
    const u16 fonts = pStyle->mFontBase ? pStyle->mFontBase->mFontCount : 0;
    style.mIndex.assign(static_cast<size_t>(fonts) * letters, -1);
    std::vector<PortGlyphCompose::Canvas> canvases;
    for (u16 font = 0; font < fonts; font++)
    {
        FontContext context = {pStyle, font, FontCount(pStyle, font)};
        PortGlyphCompose::View base;
        if (!GetGlyph(&context, 'A', &base))
        {
            continue;
        }
        const u16 sprite = pStyle->mSpriteBase2->mFont + pStyle->mFontBase->mBase[font] + 'A' - 33;
        const s16 palette = pStyle->get_phys_pal(pStyle->GetTruePalette(palette_types_enum::sprites_2, sprite));
        for (s32 i = 0; i < letters; i++)
        {
            PortGlyphCompose::Canvas canvas;
            if (PortGlyphCompose::Compose(GetGlyph, &context, PortGlyphCompose::kLetters[i], &canvas) && canvas.mWidth <= 255 &&
                canvas.mHeight <= 255)
            {
                style.mIndex[font * letters + i] = static_cast<s32>(style.mBuilt.size());
                style.mBuilt.push_back({{NULL, static_cast<u8>(canvas.mWidth), static_cast<u8>(canvas.mHeight), 0}, font, palette});
                canvases.push_back(canvas);
            }
        }
    }
    // Shelves of glyphs across 256-byte rows, a font's letters all as high as each other.
    std::vector<size_t> offsets(canvases.size());
    s32 x = 0, y = 0, shelf = 0;
    for (size_t i = 0; i < canvases.size(); i++)
    {
        if (x + canvases[i].mWidth > 256)
        {
            x = 0;
            y += shelf;
            shelf = 0;
        }
        offsets[i] = static_cast<size_t>(y) * 256 + x;
        x += canvases[i].mWidth;
        shelf = canvases[i].mHeight > shelf ? canvases[i].mHeight : shelf;
    }
    style.mPixels.assign(static_cast<size_t>(y + shelf) * 256, 0);
    for (size_t i = 0; i < canvases.size(); i++)
    {
        const PortGlyphCompose::Canvas& c = canvases[i];
        for (s32 row = 0; row < c.mHeight; row++)
        {
            for (s32 col = 0; col < c.mWidth; col++)
            {
                style.mPixels[offsets[i] + row * 256 + col] = c.mPixels[row * c.mWidth + col];
            }
        }
        style.mBuilt[i].mSprite.mpData = &style.mPixels[offsets[i]];
    }
    return &style;
}

const Built* FindBuilt(const gtx_0x106C* pStyle, u16 font_type, u16 glyph_code, s32* pIndex)
{
    const s32 letter = LetterIndex(glyph_code);
    if (letter < 0 || !pStyle || !pStyle->mFontBase || font_type >= pStyle->mFontBase->mFontCount)
    {
        return NULL;
    }
    Style* pBuilt = Build(pStyle);
    const s32 index = pBuilt->mIndex[font_type * PortGlyphCompose::kLetterCount + letter];
    *pIndex = index;
    return index < 0 ? NULL : &pBuilt->mBuilt[index];
}
} // namespace

u16 FromUnicode(u32 code_point)
{
    return code_point < 0x500 && LetterIndex(static_cast<u16>(kFirst + code_point)) >= 0 ? static_cast<u16>(kFirst + code_point) : 0;
}

bool IsGlyph(u16 glyph_code)
{
    return LetterIndex(glyph_code) >= 0;
}

u16 ToUpper(u16 glyph_code)
{
    if (!IsGlyph(glyph_code))
    {
        return glyph_code;
    }
    const u16 c = glyph_code - kFirst;
    if (c == 0x0131)
    {
        // Turkish dotless ı: I.
        return 'I';
    }
    // Latin-1's lower case letters are 0x20 above their capitals; Latin Extended-A's pairs are capital then lower case
    // (Ł/ł and Ź/ź to Ž/ž at an odd code point); Cyrillic а to я 0x20 above, ё to џ 0x50, ґ after Ґ.
    u16 upper;
    if (c >= 0x0430 && c <= 0x044F)
    {
        upper = c - 0x20;
    }
    else if (c >= 0x0450 && c <= 0x045F)
    {
        upper = c - 0x50;
    }
    else if (c >= 0x0400)
    {
        upper = c >= 0x0490 && (c & 1) ? c - 1 : c;
    }
    else
    {
        upper = c < 0x100 ? (c >= 0xE0 ? c - 0x20 : c) : ((c >= 0x139 && c <= 0x148) || c >= 0x179 ? (c & 1 ? c : c - 1) : (c & 1 ? c - 1 : c));
    }
    return IsGlyph(kFirst + upper) ? kFirst + upper : glyph_code;
}

sprite_index* Find(const gtx_0x106C* pStyle, u16 font_type, u16 glyph_code)
{
    s32 index;
    const Built* pBuilt = FindBuilt(pStyle, font_type, glyph_code, &index);
    return pBuilt ? const_cast<sprite_index*>(&pBuilt->mSprite) : NULL;
}

void Forget(const gtx_0x106C* pStyle)
{
    sStyles.erase(pStyle);
}

void RegisterTextures(TextureCache* pCache)
{
    const Style* pStyle = gGtx_0x106C->mFontBase ? Build(gGtx_0x106C) : NULL;
    if (!pStyle || pStyle->mBuilt.empty())
    {
        return;
    }
    const s16 remaps = gGtx_0x106C->GetPaletteBaseOfType(palette_types_enum::font_remaps_8);
    RemapTextureSet& set = pCache->mPortGlyphs;
    set.Alloc(static_cast<s16>(pStyle->mBuilt.size()), 1 + remaps, sprite_types_enum::font_7, palette_types_enum::font_remaps_8);
    for (size_t i = 0; i < pStyle->mBuilt.size(); i++)
    {
        const sprite_index& sprite = pStyle->mBuilt[i].mSprite;
        STexture** ppTextures = &set.mpTextures[i * (1 + remaps)];
        ppTextures[0] = pgbh_RegisterTexture(sprite.mWidth, sprite.mHeight, sprite.mpData, pStyle->mBuilt[i].mBasePalette, 0);
        for (s16 r = 0; r < remaps; r++)
        {
            const u16 palette = gGtx_0x106C->get_phys_pal(gGtx_0x106C->GetTruePalette(palette_types_enum::font_remaps_8, r));
            ppTextures[1 + r] = pgbh_RegisterTexture(sprite.mWidth, sprite.mHeight, sprite.mpData, palette, 1);
        }
    }
}

STexture* GetTexture(const TextureCache* pCache, u16 font_type, u16 glyph_code, s32 palette_type, s16 remap)
{
    s32 index;
    const RemapTextureSet& set = pCache->mPortGlyphs;
    if (!set.mpTextures || !FindBuilt(gGtx_0x106C, font_type, glyph_code, &index) ||
        static_cast<u32>(index) * set.mRemapsPerSprite >= set.mTextureCount)
    {
        return NULL;
    }
    const s32 slot = palette_type == palette_types_enum::font_remaps_8 && remap >= 0 && remap + 1 < set.mRemapsPerSprite ? remap + 1 : 0;
    return set.mpTextures[index * set.mRemapsPerSprite + slot];
}
} // namespace PortGlyphs

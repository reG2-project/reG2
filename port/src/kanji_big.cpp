#include "kanji_big.hpp"
#include "Frontend.hpp"
#include "TextTable.hpp"
#include "TextureCache.hpp"
#include "enums.hpp"
#include "gbh_graphics.hpp"
#include "gtx_0x106C.hpp"
#include <map>
#include <stdlib.h>
#include <memory>
#include <unordered_map>
#include <vector>

namespace PortKanjiBig
{
namespace
{
// The masks, by em size.
std::map<s32, std::vector<u8>> sMasks;

enum Side
{
    kLeft,
    kRight,
    kTop,
    kBottom,
};

// How a Latin font draws its strokes, from the stem of its L (or I) 2/5 down: the colours from the outside in on each
// side, and the fill by row (its vertical gradient).
struct Model
{
    bool mOk;
    s16 mFont;
    s32 mHeight;    // the font's sprite height
    s32 mInkTop;    // its capitals' top and height
    s32 mInkHeight;
    s32 mEm;        // the masks used
    const std::vector<u8>* mpMasks;
    std::vector<u8> mSide[4];
    std::vector<u8> mFill;
    u8 mShadow; // the drop shadow's colour, 0 for none
};

struct Built
{
    sprite_index mSprite;
    std::vector<u8> mPixels; // 256 bytes a row, as the style's pages
    std::vector<STexture*> mTextures; // by palette slot: the font's own, then its font remaps
};

std::map<s16, Model> sModels;
std::unordered_map<u32, std::unique_ptr<Built>> sBuilt; // font << 16 | code

u8 At(const sprite_index* pSprite, s32 x, s32 y)
{
    return x >= 0 && y >= 0 && x < pSprite->mWidth && y < pSprite->mHeight ? pSprite->mpData[y * 256 + x] : 0;
}

const sprite_index* LatinSprite(s16 font, wchar_t c, u16* pRelative)
{
    const font_base* pBase = gGtx_0x106C->mFontBase;
    if (!pBase || font < 0 || font >= pBase->mFontCount || c <= 32)
    {
        return NULL;
    }
    const u16 relative = gGtx_0x106C->GetSpriteIdxFromFont(font, c - 33);
    if (pRelative)
    {
        *pRelative = relative;
    }
    return gGtx_0x106C->get_sprite_index(gGtx_0x106C->GetSpriteTrueIndex(sprite_types_enum::font_7, relative));
}

s16 ModelFont(u16 font_type)
{
    if (font_type >= 203)
    {
        return gStyleMessageFont;
    }
    // The frontend's title font, the game's pause font, as the original's other languages have them.
    return gGtx_0x106C->mFontBase && gGtx_0x106C->mFontBase->mFontCount == 14 ? gFrontendTitleFont : gStylePauseFont;
}

bool Measure(const sprite_index* pRef, Model* pOut)
{
    Model& m = *pOut;
    s32 top = -1, bottom = -1, left = 256, right = -1;
    for (s32 y = 0; y < pRef->mHeight; y++)
    {
        for (s32 x = 0; x < pRef->mWidth; x++)
        {
            if (At(pRef, x, y))
            {
                top = top < 0 ? y : top;
                bottom = y;
                left = x < left ? x : left;
                right = x > right ? x : right;
            }
        }
    }
    if (top < 0)
    {
        return false;
    }
    const s32 ym = top + (bottom - top) * 2 / 5;
    s32 a = left;
    while (a <= right && !At(pRef, a, ym))
    {
        a++;
    }
    s32 b = a;
    while (At(pRef, b + 1, ym))
    {
        b++;
    }
    const s32 run = b - a + 1;
    s32 count[256] = {}, total[256] = {};
    for (s32 x = run >= 3 ? a + 1 : a; x <= (run >= 3 ? b - 1 : b); x++)
    {
        count[At(pRef, x, ym)]++;
    }
    for (s32 y = 0; y < pRef->mHeight; y++)
    {
        for (s32 x = 0; x < pRef->mWidth; x++)
        {
            total[At(pRef, x, y)]++;
        }
    }
    s32 fill = 1;
    for (s32 i = 1; i < 256; i++)
    {
        fill = count[i] > count[fill] || (count[i] == count[fill] && total[i] > total[fill]) ? i : fill;
    }
    for (std::vector<u8>& side : m.mSide)
    {
        side.clear();
    }
    for (s32 x = a; x <= b && At(pRef, x, ym) != fill && x - a < run / 2; x++)
    {
        m.mSide[kLeft].push_back(At(pRef, x, ym));
    }
    for (s32 x = b; x >= a && At(pRef, x, ym) != fill && b - x < run / 2; x--)
    {
        m.mSide[kRight].push_back(At(pRef, x, ym));
    }
    const s32 l = static_cast<s32>(m.mSide[kLeft].size()), r = static_cast<s32>(m.mSide[kRight].size());
    const s32 xm = (a + l + b - r) / 2;
    s32 t = top, bo = bottom;
    while (t < bottom && !At(pRef, xm, t))
    {
        t++;
    }
    while (bo > t && !At(pRef, xm, bo))
    {
        bo--;
    }
    const u8 topInner = At(pRef, xm, t + l + 2), bottomInner = At(pRef, xm, bo - r - 2);
    for (s32 i = 0; i < l + 2 && t + i < bo && At(pRef, xm, t + i) != topInner; i++)
    {
        m.mSide[kTop].push_back(At(pRef, xm, t + i));
    }
    for (s32 i = 0; i < r + 2 && bo - i > t && At(pRef, xm, bo - i) != bottomInner; i++)
    {
        m.mSide[kBottom].push_back(At(pRef, xm, bo - i));
    }
    const s32 from = t + static_cast<s32>(m.mSide[kTop].size());
    const s32 to = bo - static_cast<s32>(m.mSide[kBottom].size()) > from ? bo - static_cast<s32>(m.mSide[kBottom].size()) : from;
    m.mFill.assign(pRef->mHeight, static_cast<u8>(fill));
    for (s32 y = 0; y < pRef->mHeight; y++)
    {
        const u8 c = At(pRef, xm, y < from ? from : (y > to ? to : y));
        m.mFill[y] = c ? c : static_cast<u8>(fill);
    }
    // CJK strokes are thinner than the Latin stems: only each side's outer colours, the shadowed sides' darkest outside.
    m.mShadow = m.mSide[kBottom].empty() ? 0 : m.mSide[kBottom][0];
    const size_t keep[4] = {1, 2, 1, 2};
    for (s32 k = 0; k < 4; k++)
    {
        if (m.mSide[k].size() > keep[k])
        {
            m.mSide[k].resize(keep[k]);
        }
    }
    m.mHeight = pRef->mHeight;
    m.mInkTop = top;
    m.mInkHeight = bottom - top + 1;
    return true;
}

const Model* GetModel(u16 font_type)
{
    if (!gGtx_0x106C || sMasks.empty())
    {
        return NULL;
    }
    const s16 font = ModelFont(font_type);
    auto it = sModels.find(font);
    if (it == sModels.end())
    {
        Model m = {};
        m.mFont = font;
        const sprite_index* pRef = LatinSprite(font, 'L', NULL);
        if (!pRef || !Measure(pRef, &m))
        {
            pRef = LatinSprite(font, 'I', NULL);
            m.mOk = pRef && Measure(pRef, &m);
        }
        else
        {
            m.mOk = true;
        }
        // The masks whose em is nearest the capitals' height.
        const s32 want = m.mInkHeight;
        for (const auto& masks : sMasks)
        {
            if (!m.mpMasks || abs(masks.first - want) < abs(m.mEm - want))
            {
                m.mEm = masks.first;
                m.mpMasks = &masks.second;
            }
        }
        m.mOk = m.mOk && m.mpMasks && m.mHeight >= m.mEm;
        it = sModels.emplace(font, m).first;
    }
    return it->second.mOk ? &it->second : NULL;
}

bool MaskAt(const Model& m, u16 glyph, s32 x, s32 y)
{
    const s32 stride = (m.mEm + 7) / 8;
    const size_t at = (static_cast<size_t>(glyph) * m.mEm + y) * stride + x / 8;
    return x >= 0 && y >= 0 && x < m.mEm && y < m.mEm && at < m.mpMasks->size() && ((*m.mpMasks)[at] & (0x80 >> (x % 8)));
}

Built* Build(u16 font_type, const Model& m, wchar_t text_char, u16 glyph)
{
    const u32 key = static_cast<u32>(m.mFont) << 16 | static_cast<u16>(text_char);
    auto it = sBuilt.find(key);
    if (it != sBuilt.end())
    {
        return it->second.get();
    }
    std::unique_ptr<Built> pBuilt(new Built());
    // The mask as it is, its edges painted inside its strokes, and a one pixel drop shadow: grown by the font's edges
    // the strokes of dense characters (警, 赢) would close their gaps.
    const s32 w = m.mEm + 1, h = m.mEm + 1;
    std::vector<u8> ink(w * h, 0);
    bool any = false;
    for (s32 y = 0; y < h; y++)
    {
        for (s32 x = 0; x < w; x++)
        {
            ink[y * w + x] = MaskAt(m, glyph, x, y);
            any = any || ink[y * w + x];
        }
    }
    const s32 width = w + 2;
    const s32 top = m.mInkTop + (m.mInkHeight - m.mEm) / 2;
    pBuilt->mPixels.assign(static_cast<size_t>(m.mHeight) * 256, 0);
    const auto in = [&](s32 x, s32 y) { return x >= 0 && y >= 0 && x < w && y < h && ink[y * w + x]; };
    for (s32 y = 0; y < h && any; y++)
    {
        for (s32 x = 0; x < w; x++)
        {
            if (!in(x, y))
            {
                continue;
            }
            s32 d[4];
            const s32 dir[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
            for (s32 k = 0; k < 4; k++)
            {
                d[k] = 0;
                while (d[k] < 8 && in(x + dir[k][0] * (d[k] + 1), y + dir[k][1] * (d[k] + 1)))
                {
                    d[k]++;
                }
            }
            // On a tie the shadowed sides first, as the font's corners take the shadow.
            const s32 order[4] = {kBottom, kRight, kTop, kLeft};
            s32 best = -1;
            for (s32 k : order)
            {
                if (d[k] < static_cast<s32>(m.mSide[k].size()) && (best < 0 || d[k] < d[best]))
                {
                    best = k;
                }
            }
            const s32 row = top + y;
            if (row < 0 || row >= m.mHeight)
            {
                continue;
            }
            pBuilt->mPixels[row * 256 + x] = best >= 0 ? m.mSide[best][d[best]] : m.mFill[row];
        }
    }
    for (s32 y = 0; y + 1 < h && any; y++)
    {
        for (s32 x = 0; x + 1 < w; x++)
        {
            const s32 row = top + y + 1;
            if (in(x, y) && !in(x + 1, y + 1) && row >= 0 && row < m.mHeight)
            {
                pBuilt->mPixels[row * 256 + x + 1] = m.mShadow;
            }
        }
    }
    pBuilt->mSprite = {pBuilt->mPixels.data(), static_cast<u8>(width), static_cast<u8>(m.mHeight), 0};
    Built* pResult = pBuilt.get();
    sBuilt[key] = std::move(pBuilt);
    return pResult;
}

// The big message's '#' highlight: remap 5 in the kanji fonts, 0 in the Latin message font. Titles (201) pass 5.
s16 Remap(u16 font_type, s32 palette_type, s16 palette)
{
    if (palette_type != palette_types_enum::font_remaps_8)
    {
        return -1;
    }
    return font_type >= 203 && palette == 5 ? 0 : palette;
}
} // namespace

void AddMasks(s32 em, const u8* pData, size_t size)
{
    sMasks[em].assign(pData, pData + size);
}

void ClearMasks()
{
    Reset();
    sMasks.clear();
}

void Reset()
{
    for (auto& entry : sBuilt)
    {
        for (STexture* pTexture : entry.second->mTextures)
        {
            if (pTexture)
            {
                pgbh_FreeTexture(pTexture);
            }
        }
    }
    sBuilt.clear();
    sModels.clear();
}

bool Glyph(u16 font_type, wchar_t text_char, u16 glyph_index, s32 palette_type, s16 palette, sprite_index** ppSprite,
           STexture** ppTexture)
{
    const Model* pModel = GetModel(font_type);
    if (!pModel)
    {
        return false;
    }
    const s16 remap = Remap(font_type, palette_type, palette);
    if (text_char < 0x100)
    {
        // Latin: the big font's own letter.
        u16 relative;
        const wchar_t c = text_char < 0x80 ? text_char : gText_0x14->RemapExtendedChar(text_char);
        sprite_index* pSprite = const_cast<sprite_index*>(LatinSprite(pModel->mFont, c, &relative));
        if (!pSprite)
        {
            return false;
        }
        *ppSprite = pSprite;
        *ppTexture = gTextureCache_15D8->GetSpriteTexture(sprite_types_enum::font_7, relative,
                                                          remap >= 0 ? palette_types_enum::font_remaps_8 : palette_types_enum::sprites_2,
                                                          remap >= 0 ? remap : 0);
        return true;
    }
    if (glyph_index == 0xFFFF)
    {
        return false;
    }
    Built* pBuilt = Build(font_type, *pModel, text_char, glyph_index);
    const s32 slot = remap >= 0 ? remap + 1 : 0;
    if (pBuilt->mTextures.size() <= static_cast<size_t>(slot))
    {
        pBuilt->mTextures.resize(slot + 1, NULL);
    }
    if (!pBuilt->mTextures[slot])
    {
        const u16 sprite = gGtx_0x106C->GetSpriteTrueIndex(sprite_types_enum::font_7, gGtx_0x106C->GetSpriteIdxFromFont(pModel->mFont, 'A' - 33));
        const u16 pal = remap >= 0 ? gGtx_0x106C->get_phys_pal(gGtx_0x106C->GetTruePalette(palette_types_enum::font_remaps_8, remap))
                                   : gGtx_0x106C->get_phys_pal(gGtx_0x106C->GetTruePalette(palette_types_enum::sprites_2, sprite));
        pBuilt->mTextures[slot] = pgbh_RegisterTexture(pBuilt->mSprite.mWidth, pBuilt->mSprite.mHeight, pBuilt->mPixels.data(), pal, 0);
    }
    *ppSprite = &pBuilt->mSprite;
    *ppTexture = pBuilt->mTextures[slot];
    return true;
}

u16 Width(u16 font_type, wchar_t text_char, u16 glyph_index)
{
    const Model* pModel = GetModel(font_type);
    if (!pModel)
    {
        return 0;
    }
    if (text_char < 0x100)
    {
        const wchar_t c = text_char < 0x80 ? text_char : gText_0x14->RemapExtendedChar(text_char);
        const sprite_index* pSprite = LatinSprite(pModel->mFont, c, NULL);
        return pSprite ? pSprite->mWidth : 0;
    }
    return glyph_index == 0xFFFF ? 0 : Build(font_type, *pModel, text_char, glyph_index)->mSprite.mWidth;
}

u16 SpaceWidth(u16 font_type)
{
    const Model* pModel = GetModel(font_type);
    const u16 font = pModel ? pModel->mFont : 0;
    return pModel ? gGtx_0x106C->GetSpaceCharWidth(&font) : 0;
}

s16 LineSpacing(u16 font_type)
{
    const Model* pModel = GetModel(font_type);
    const u16 font = pModel ? pModel->mFont : 0;
    return pModel ? gGtx_0x106C->GetLineSpacing(&font) : 0;
}
} // namespace PortKanjiBig

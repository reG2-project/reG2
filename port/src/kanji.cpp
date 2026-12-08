#include "kanji.hpp"
#include "kanji_big.hpp"
#include "Frontend.hpp"
#include "KanjiFont.hpp"
#include "TextTable.hpp"
#include "TextureCache.hpp"
#include "enums.hpp"
#include "gbh_graphics.hpp"
#include "gtx_0x106C.hpp"
#include <stdio.h>
#include <string.h>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace PortKanji
{
namespace
{
#if __has_embed("../resources/fonts/zh_CN.kanji")
const unsigned char kChinese[] = {
#embed "../resources/fonts/zh_CN.kanji"
};
#define PORT_CHINESE_FONT kChinese, sizeof(kChinese)
#else
#define PORT_CHINESE_FONT NULL, 0
#endif

struct FontData
{
    const char* mLanguage;
    const unsigned char* mpData;
    size_t mSize;
};
const FontData kFonts[] = {{"zh_CN", PORT_CHINESE_FONT}};

const FontData* sSelected = NULL;
// The font loaded is the port's own: half width Latin.
bool sOurs = false;
size_t sGlyphCount = 0;
sprite_index sNarrow[2][256]; // small, large

const s32 kPage = 256 * 256;
const u32 kMissing = 0x25A1; // U+25A1 WHITE SQUARE

struct Slots
{
    s32 mWidth, mHeight, mPerRow, mPerPage, mUsed;
    std::vector<std::unique_ptr<u8[]>> mPages;

    u8* Next()
    {
        if (mUsed % mPerPage == 0)
        {
            mPages.emplace_back(new u8[kPage]());
        }
        const s32 i = mUsed++ % mPerPage;
        return mPages.back().get() + (i / mPerRow) * mHeight * 256 + (i % mPerRow) * mWidth;
    }
};
Slots sSlots[2] = {{16, 17, 16, 16 * 15, 0, {}}, {32, 34, 8, 8 * 7, 0, {}}};
std::unordered_map<u32, STexture*> sTextures[2];
s16 sPalette[2] = {-1, -1};

bool ReadFile(const std::string& path, std::vector<unsigned char>* pOut)
{
    FILE* pFile = fopen(path.c_str(), "rb");
    if (!pFile)
    {
        return false;
    }
    unsigned char buf[65536];
    size_t n;
    pOut->clear();
    while ((n = fread(buf, 1, sizeof(buf), pFile)) > 0)
    {
        pOut->insert(pOut->end(), buf, buf + n);
    }
    fclose(pFile);
    return true;
}

u32 ReadU32(const unsigned char* p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | static_cast<u32>(p[3]) << 24;
}

s16 SpritePalette(s16 font)
{
    const u16 sprite = gGtx_0x106C->GetSpriteTrueIndex(sprite_types_enum::font_7, gGtx_0x106C->GetSpriteIdxFromFont(font, 0));
    return static_cast<s16>(gGtx_0x106C->get_phys_pal(gGtx_0x106C->GetTruePalette(palette_types_enum::sprites_2, sprite)));
}

u16 GlyphIndex(const KanjiFont* pFont, wchar_t text_char)
{
    const u32 kidx = text_char < 0x100 ? static_cast<u32>(text_char) << 8 : static_cast<u16>(text_char);
    u16 glyph = kidx < static_cast<u32>(pFont->mKidxSizeWords) ? pFont->mpKidX[kidx] : 0xFFFF;
    // The port's font shows a missing character as its white square, the game's data as '!'.
    if (glyph == 0xFFFF && sOurs && pFont->mKidxSizeWords > kMissing)
    {
        glyph = pFont->mpKidX[kMissing];
    }
    if (glyph == 0xFFFF && pFont->mKidxSizeWords > 0x2100)
    {
        glyph = pFont->mpKidX[0x2100];
    }
    return glyph;
}

void SetNarrowSizes(const KanjiFont* pFont)
{
    for (s32 c = 0; c < 256; c++)
    {
        const u16 glyph = GlyphIndex(pFont, static_cast<wchar_t>(c));
        s32 right = -1;
        if (glyph < sGlyphCount)
        {
            const u8* pBits = &pFont->mpKBIT[32 * glyph];
            for (s32 row = 0; row < 16; row++)
            {
                const u32 bits = pBits[2 * row] << 8 | pBits[2 * row + 1];
                for (s32 x = 15; x > right; x--)
                {
                    if (bits & (0x8000 >> x))
                    {
                        right = x;
                    }
                }
            }
        }
        // The ink, then the outline's column.
        const s32 w = right < 0 ? 8 : right + 2;
        sNarrow[0][c] = {NULL, static_cast<u8>(w), 17, 0};
        sNarrow[1][c] = {NULL, static_cast<u8>(right < 0 ? 16 : 2 * right + 3), 34, 0};
    }
}

bool In(const wchar_t* pSet, wchar_t c)
{
    for (; *pSet; pSet++)
    {
        if (*pSet == c)
        {
            return true;
        }
    }
    return false;
}

// Characters a line does not start with, or end with.
bool NoLineStart(wchar_t c)
{
    return In(L",.!?:;)]}%\x3001\x3002\xFF0C\xFF0E\xFF01\xFF1F\xFF1A\xFF1B\xFF09\x300D\x300F\x201D\x2019\x2026\x300B\x3009\x3011\xFF5E", c);
}

bool NoLineEnd(wchar_t c)
{
    return In(L"([{$\xFF08\x300C\x300E\x201C\x2018\x300A\x3008\x3010", c);
}

// The visible character at or past i (after or before it with step -1), 0 for none.
wchar_t Visible(const std::vector<wchar_t>& text, s32 i, s32 step, s32 end)
{
    for (; i != end; i += step)
    {
        if (text[i] != '#')
        {
            return text[i];
        }
    }
    return 0;
}

} // namespace

void Select(const char* pLanguage)
{
    sSelected = NULL;
    for (const FontData& font : kFonts)
    {
        if (pLanguage && strcmp(font.mLanguage, pLanguage) == 0)
        {
            FILE* pFile = font.mpData ? NULL : fopen((std::string("translations\\") + font.mLanguage + ".kanji").c_str(), "rb");
            if (font.mpData || pFile)
            {
                sSelected = &font;
            }
            if (pFile)
            {
                fclose(pFile);
            }
        }
    }
}

bool Active()
{
    return sSelected != NULL;
}

bool Ours()
{
    return sOurs;
}

u16 TextCode(u32 code_point)
{
    if (code_point < 0x100)
    {
        return static_cast<u16>(code_point);
    }
    if (code_point > 0xFFFF)
    {
        return 0;
    }
    return static_cast<u16>(code_point & 0xFF ? code_point : 0xF000 | code_point >> 8);
}

namespace
{
bool Parse(KanjiFont* pFont, const unsigned char* pData, size_t size)
{
    PortKanjiBig::ClearMasks();
    if (!pData || size < 6 || memcmp(pData, "KANJ", 4) != 0 || (pData[4] | pData[5] << 8) != 100)
    {
        return false;
    }
    for (size_t pos = 6; pos + 8 <= size;)
    {
        const u32 len = ReadU32(pData + pos + 4);
        const unsigned char* pChunk = pData + pos + 8;
        if (len > size - pos - 8)
        {
            break;
        }
        if (memcmp(pData + pos, "KIDX", 4) == 0 && !pFont->mpKidX)
        {
            pFont->mKidxSizeWords = len >> 1;
            pFont->mpKidX = new u16[pFont->mKidxSizeWords];
            for (s32 i = 0; i < pFont->mKidxSizeWords; i++)
            {
                pFont->mpKidX[i] = static_cast<u16>(pChunk[2 * i] | pChunk[2 * i + 1] << 8);
            }
        }
        else if (memcmp(pData + pos, "KB", 2) == 0 && pData[pos + 2] >= '0' && pData[pos + 2] <= '9' && pData[pos + 3] >= '0' &&
                 pData[pos + 3] <= '9')
        {
            PortKanjiBig::AddMasks((pData[pos + 2] - '0') * 10 + pData[pos + 3] - '0', pChunk, len);
        }
        else if (memcmp(pData + pos, "KBIT", 4) == 0 && !pFont->mpKBIT)
        {
            pFont->mpKBIT = new u8[len];
            memcpy(pFont->mpKBIT, pChunk, len);
            sGlyphCount = len / 32;
        }
        pos += 8 + len;
    }
    if (!pFont->mpKidX || !pFont->mpKBIT)
    {
        delete[] pFont->mpKidX;
        delete[] pFont->mpKBIT;
        pFont->mpKidX = NULL;
        pFont->mpKBIT = NULL;
        return false;
    }
    // Glyph numbers past KBIT would read outside it.
    for (s32 i = 0; i < pFont->mKidxSizeWords; i++)
    {
        if (pFont->mpKidX[i] >= sGlyphCount)
        {
            pFont->mpKidX[i] = 0xFFFF;
        }
    }
    return true;
}

} // namespace

bool Load(KanjiFont* pFont)
{
    sOurs = false;
    if (!sSelected)
    {
        return false;
    }
    // A font in the game folder first, for translators adding characters; the built-in one if it is unreadable.
    std::vector<unsigned char> file;
    if (!(ReadFile(std::string("translations\\") + sSelected->mLanguage + ".kanji", &file) && Parse(pFont, file.data(), file.size())) &&
        !Parse(pFont, sSelected->mpData, sSelected->mSize))
    {
        return false;
    }
    sOurs = true;
    SetNarrowSizes(pFont);
    return true;
}

STexture* Texture(KanjiFont* pFont, wchar_t text_char, bool large)
{
    if (!pFont->mpKidX || !pFont->mpKBIT || !gGtx_0x106C)
    {
        return NULL;
    }
    const u32 key = static_cast<u16>(text_char) | pFont->mColour << 16 | pFont->mOutlineColour << 24;
    std::unordered_map<u32, STexture*>& textures = sTextures[large];
    const auto it = textures.find(key);
    if (it != textures.end())
    {
        return it->second;
    }
    if (sPalette[large] < 0)
    {
        sPalette[large] = SpritePalette(large ? gKanjiLargeFont : gKanjiSmallFont);
    }
    const u16 glyph = GlyphIndex(pFont, text_char);
    u8* pPixels = sSlots[large].Next();
    if (glyph != 0xFFFF)
    {
        if (large)
        {
            pFont->mpSprtData8DC = pPixels;
            pFont->ExpandLargeGlyph(&pFont->mpKBIT[32 * glyph]);
            pFont->OutlineGlyph(pPixels, 32, 34);
        }
        else
        {
            pFont->mpSprtData8D0 = pPixels;
            pFont->ExpandSmallGlyph(&pFont->mpKBIT[32 * glyph]);
            pFont->OutlineGlyph(pPixels, 16, 17);
        }
    }
    const s32 width = sOurs && text_char < 0x100 ? sNarrow[large][text_char].mWidth : sSlots[large].mWidth;
    STexture* pTexture = pgbh_RegisterTexture(width, sSlots[large].mHeight, pPixels, sPalette[large], 0);
    textures[key] = pTexture;
    return pTexture;
}

void Reset(KanjiFont* pFont)
{
    Free(pFont);
    sPalette[0] = SpritePalette(gKanjiSmallFont);
    sPalette[1] = SpritePalette(gKanjiLargeFont);
}

void Free(KanjiFont*)
{
    PortKanjiBig::Reset();
    for (s32 i = 0; i < 2; i++)
    {
        for (const auto& entry : sTextures[i])
        {
            if (entry.second)
            {
                pgbh_FreeTexture(entry.second);
            }
        }
        sTextures[i].clear();
        sSlots[i].mPages.clear();
        sSlots[i].mUsed = 0;
        sPalette[i] = -1;
    }
}

void Glyph(u16 font_type, wchar_t text_char, s32 palette_type, s16 palette, sprite_index** ppSprite, STexture** ppTexture)
{
    if (!sOurs || font_type < 101)
    {
        return;
    }
    if (font_type >= 201)
    {
        PortKanjiBig::Glyph(font_type, text_char, gKanjiFont ? GlyphIndex(gKanjiFont, text_char) : 0xFFFF, palette_type, palette, ppSprite,
                            ppTexture);
    }
    else if (text_char < 0x100)
    {
        *ppSprite = &sNarrow[0][text_char];
    }
}

u16 Width(u16 font_type, wchar_t text_char)
{
    if (!sOurs || font_type < 101)
    {
        return 0;
    }
    if (font_type >= 201)
    {
        return PortKanjiBig::Width(font_type, text_char, gKanjiFont ? GlyphIndex(gKanjiFont, text_char) : 0xFFFF);
    }
    return text_char < 0x100 ? sNarrow[0][text_char].mWidth : 0;
}

s16 MenuFont(s16 latin_font, f32* pScale)
{
    *pScale = 1.0f;
    if (!Active() || !sOurs || latin_font >= 101)
    {
        return latin_font;
    }
    if (latin_font == gFrontendTitleFont)
    {
        return 201;
    }
    // The frontend's big menu fonts at the kanji's size; the small ones' lines are 12 to 13 pixels apart, the kanji 17 high.
    const bool big = latin_font == gFrontendNormalFont || latin_font == gFrontendSelectedFont;
    *pScale = big ? 1.25f : 0.75f;
    const bool red = latin_font == gFrontendSelectedFont || latin_font == gFrontendPlayMenuScoreFont;
    return red ? 102 : 101;
}

const u8* Bitmap(wchar_t text_char, s32* pWidth)
{
    if (!gKanjiFont || !gKanjiFont->mpKidX || !gKanjiFont->mpKBIT)
    {
        return NULL;
    }
    const u16 glyph = GlyphIndex(gKanjiFont, text_char);
    if (glyph >= sGlyphCount)
    {
        return NULL;
    }
    *pWidth = sOurs && text_char < 0x100 ? sNarrow[0][text_char].mWidth : 16;
    return &gKanjiFont->mpKBIT[32 * glyph];
}

u16 SpaceWidth(u16 font_type)
{
    if (!sOurs || font_type < 101)
    {
        return 0;
    }
    const u16 big = font_type >= 201 ? PortKanjiBig::SpaceWidth(font_type) : 0;
    return big ? big : (font_type >= 201 ? 10 : 5);
}

s16 LineSpacing(u16 font_type)
{
    return sOurs && font_type >= 201 ? PortKanjiBig::LineSpacing(font_type) : 0;
}

s32 InsertLineBreaks(wchar_t* pDest, const wchar_t* pSrc, s32 max_width, u16 font_type)
{
    std::vector<wchar_t> out;
    const s32 space = gGtx_0x106C->GetSpaceCharWidth(&font_type);
    const auto widthOf = [&](wchar_t c) -> s32
    {
        return c == ' ' ? space : c == '#' ? 0 : gGtx_0x106C->GetFontWidth(&font_type, &c);
    };
    s32 lineStart = 0;
    s32 width = 0;
    for (; *pSrc; pSrc++)
    {
        const wchar_t c = *pSrc;
        out.push_back(c);
        if (c == '\n')
        {
            lineStart = static_cast<s32>(out.size());
            width = 0;
            continue;
        }
        width += widthOf(c);
        if (width <= max_width || c == ' ')
        {
            continue;
        }
        // The last place in the line it can break: a space, or between characters where one is CJK.
        const s32 end = static_cast<s32>(out.size()) - 1;
        s32 at = -1;
        for (s32 k = end; k > lineStart && at < 0; k--)
        {
            const wchar_t before = Visible(out, k - 1, -1, lineStart - 1);
            const wchar_t after = Visible(out, k, 1, end + 1);
            if (out[k] == ' ' || (before && after && before != ' ' && (before >= 0x100 || after >= 0x100) && !NoLineStart(after) &&
                                  !NoLineEnd(before)))
            {
                at = k;
            }
        }
        if (at < 0)
        {
            at = end;
        }
        if (out[at] == ' ')
        {
            out[at] = '\n';
        }
        else
        {
            out.insert(out.begin() + at, '\n');
        }
        lineStart = at + 1;
        width = 0;
        for (s32 k = lineStart; k < static_cast<s32>(out.size()); k++)
        {
            width += widthOf(out[k]);
        }
    }
    s32 lines = 1;
    for (const wchar_t c : out)
    {
        lines += c == '\n';
        *pDest++ = c;
    }
    *pDest = 0;
    return lines;
}

s32 ReadingLength(const wchar_t* pText, s32 num_chars)
{
    if (!Active())
    {
        return num_chars;
    }
    // The zh_CN briefs have a median of 3.08 English characters per CJK character (1691 briefs, en.txt).
    const s32 kCjkReading = 3;
    s32 length = 0;
    for (s32 i = 0; i < num_chars && pText[i]; i++)
    {
        length += pText[i] >= 0x100 ? kCjkReading : 1;
    }
    return length;
}

void LanguageChanged()
{
    const bool kanji = gText_0x14 && gText_0x14->LangIsJapanese();
    if (kanji && !gKanjiFont)
    {
        gKanjiFont = new KanjiFont();
        if (gGtx_0x106C && gTextureCache_15D8)
        {
            gKanjiFont->InitGlyphCaches();
        }
    }
    else if (!kanji && gKanjiFont)
    {
        delete gKanjiFont;
        gKanjiFont = NULL;
    }
    if (gFrontend)
    {
        gFrontend->SetFontTypes();
    }
}
} // namespace PortKanji

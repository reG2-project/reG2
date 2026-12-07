#include "glyph_compose.hpp"
#include <math.h>
#include <string.h>

namespace PortGlyphCompose
{
namespace
{
enum Mark
{
    kAcute,
    kTilde,
    kDot,
    kOgonek,
    kStroke,
};

struct Letter
{
    u16 mCodePoint;
    char mBase;
    Mark mMark;
};

const Letter kTable[] = {
    {0x0104, 'A', kOgonek}, {0x0105, 'a', kOgonek}, {0x0106, 'C', kAcute}, {0x0107, 'c', kAcute},
    {0x0118, 'E', kOgonek}, {0x0119, 'e', kOgonek}, {0x0141, 'L', kStroke}, {0x0142, 'l', kStroke},
    {0x0143, 'N', kAcute},  {0x0144, 'n', kAcute},  {0x015A, 'S', kAcute},  {0x015B, 's', kAcute},
    {0x0179, 'Z', kAcute},  {0x017A, 'z', kAcute},  {0x017B, 'Z', kDot},    {0x017C, 'z', kDot},
    {0x00C3, 'A', kTilde},  {0x00E3, 'a', kTilde},  {0x00D5, 'O', kTilde},  {0x00F5, 'o', kTilde},
};

// Accented letters of the western glyph codes and their base letters, the mark's donors: upper case, lower case.
struct Donor
{
    u16 mGlyph;
    char mBase;
};
const Donor kAcuteDonors[2][3] = {{{143, 'O'}, {129, 'A'}, {135, 'E'}}, {{166, 'o'}, {152, 'a'}, {158, 'e'}}};
const Donor kTildeDonors[2][1] = {{{173, 'N'}}, {{174, 'n'}}};
const Donor kDotDonors[2][2] = {{{145, 'O'}, {137, 'E'}}, {{168, 'o'}, {160, 'e'}}};
const Donor kCedillaDonors[2][1] = {{{133, 'C'}}, {{156, 'c'}}};

struct Pixel
{
    s32 mX;
    s32 mY;
    u8 mColour;
};

struct Ink
{
    bool mAny;
    s32 mLeft, mRight, mTop, mBottom;
};

u8 At(const View& v, s32 x, s32 y)
{
    return x >= 0 && y >= 0 && x < v.mWidth && y < v.mHeight ? v.mpPixels[y * v.mStride + x] : 0;
}

Ink InkOf(const View& v)
{
    Ink ink = {false, 0, 0, 0, 0};
    for (s32 y = 0; y < v.mHeight; y++)
    {
        for (s32 x = 0; x < v.mWidth; x++)
        {
            if (At(v, x, y))
            {
                if (!ink.mAny)
                {
                    ink = {true, x, x, y, y};
                }
                ink.mLeft = x < ink.mLeft ? x : ink.mLeft;
                ink.mRight = x > ink.mRight ? x : ink.mRight;
                ink.mTop = y < ink.mTop ? y : ink.mTop;
                ink.mBottom = y > ink.mBottom ? y : ink.mBottom;
            }
        }
    }
    return ink;
}

bool Get(GetGlyphFn getGlyph, void* pContext, u16 code, View* pOut)
{
    return getGlyph(pContext, code, pOut) && pOut->mpPixels && InkOf(*pOut).mAny;
}

// The donor's shift against its base letter over the base's rows: the accented letter can be wider.
s32 AlignX(const View& donor, const View& base, const Ink& baseInk)
{
    s32 best = 0;
    s32 bestMiss = 1 << 30;
    for (s32 dx = -4; dx <= 4; dx++)
    {
        s32 miss = 0;
        for (s32 y = baseInk.mTop; y <= baseInk.mBottom; y++)
        {
            for (s32 x = -4; x < base.mWidth + 4; x++)
            {
                miss += At(donor, x + dx, y) != At(base, x, y);
            }
        }
        if (miss < bestMiss || (miss == bestMiss && (dx < 0 ? -dx : dx) < (best < 0 ? -best : best)))
        {
            best = dx;
            bestMiss = miss;
        }
    }
    return best;
}

// The donor's mark in its base letter's coordinates: above the base's top, or from its bottom row down.
bool ExtractMark(GetGlyphFn getGlyph, void* pContext, const Donor& donor, s32 shift, bool below, std::vector<Pixel>* pMark,
                 Ink* pBaseInk)
{
    View d, b;
    if (!Get(getGlyph, pContext, static_cast<u16>(donor.mGlyph + shift), &d) || !Get(getGlyph, pContext, static_cast<u8>(donor.mBase), &b))
    {
        return false;
    }
    const Ink baseInk = InkOf(b);
    const s32 dx = AlignX(d, b, baseInk);
    pMark->clear();
    for (s32 y = 0; y < d.mHeight; y++)
    {
        const bool inRows = below ? y >= baseInk.mBottom : y < baseInk.mTop;
        for (s32 x = 0; inRows && x < d.mWidth; x++)
        {
            const u8 c = At(d, x, y);
            if (c && (y > baseInk.mBottom || y < baseInk.mTop || c != At(b, x - dx, y)))
            {
                pMark->push_back({x - dx, y, c});
            }
        }
    }
    *pBaseInk = baseInk;
    return !pMark->empty();
}

template <typename T, size_t N>
bool ExtractFrom(GetGlyphFn getGlyph, void* pContext, const T (&donors)[N], s32 shift, bool below, std::vector<Pixel>* pMark,
                 Ink* pBaseInk)
{
    for (size_t i = 0; i < N; i++)
    {
        if (ExtractMark(getGlyph, pContext, donors[i], shift, below, pMark, pBaseInk))
        {
            return true;
        }
    }
    return false;
}

void Bounds(const std::vector<Pixel>& mark, s32* pLeft, s32* pRight, s32* pTop, s32* pBottom)
{
    *pLeft = *pTop = 1 << 30;
    *pRight = *pBottom = -(1 << 30);
    for (const Pixel& p : mark)
    {
        *pLeft = p.mX < *pLeft ? p.mX : *pLeft;
        *pRight = p.mX > *pRight ? p.mX : *pRight;
        *pTop = p.mY < *pTop ? p.mY : *pTop;
        *pBottom = p.mY > *pBottom ? p.mY : *pBottom;
    }
}

// Some fonts have a plain A as glyph 128, before À: their accented letters all sit one code later.
s32 WesternShift(GetGlyphFn getGlyph, void* pContext)
{
    View a, first;
    if (!Get(getGlyph, pContext, 'A', &a) || !Get(getGlyph, pContext, 128, &first) || a.mWidth != first.mWidth ||
        a.mHeight != first.mHeight)
    {
        return 0;
    }
    for (s32 y = 0; y < a.mHeight; y++)
    {
        for (s32 x = 0; x < a.mWidth; x++)
        {
            if (At(a, x, y) != At(first, x, y))
            {
                return 0;
            }
        }
    }
    return 1;
}

// The leftmost 8-connected part of the mark: one dot of a dieresis. Where an outline joins the dots, the part left of
// the emptiest column of the mark's middle third.
std::vector<Pixel> FirstPart(const std::vector<Pixel>& mark)
{
    std::vector<bool> taken(mark.size(), false);
    size_t start = 0;
    for (size_t i = 1; i < mark.size(); i++)
    {
        start = mark[i].mX < mark[start].mX ? i : start;
    }
    std::vector<size_t> todo(1, start);
    taken[start] = true;
    std::vector<Pixel> part;
    while (!todo.empty())
    {
        const Pixel p = mark[todo.back()];
        todo.pop_back();
        part.push_back(p);
        for (size_t i = 0; i < mark.size(); i++)
        {
            const s32 ax = mark[i].mX - p.mX, ay = mark[i].mY - p.mY;
            if (!taken[i] && ax >= -1 && ax <= 1 && ay >= -1 && ay <= 1)
            {
                taken[i] = true;
                todo.push_back(i);
            }
        }
    }
    s32 l, r, t, b;
    Bounds(mark, &l, &r, &t, &b);
    if (part.size() < mark.size())
    {
        return part;
    }
    s32 split = (l + r) / 2, fewest = 1 << 30;
    for (s32 x = l + (r - l) / 3; x <= r - (r - l) / 3; x++)
    {
        s32 count = 0;
        for (const Pixel& p : mark)
        {
            count += p.mX == x;
        }
        if (count < fewest)
        {
            fewest = count;
            split = x;
        }
    }
    part.clear();
    for (const Pixel& p : mark)
    {
        if (p.mX < split)
        {
            part.push_back(p);
        }
    }
    return part;
}

// The colours a drawn mark takes from a glyph: its outline where the font has one, its fill row by row.
struct Colours
{
    bool mOutlined;
    u8 mOutline;
    u8 mFill[256];
    s32 mRows;
};

Colours ColoursOf(const std::vector<Pixel>& ink)
{
    Colours c = {};
    s32 rows = 0;
    for (const Pixel& p : ink)
    {
        rows = p.mY + 1 > rows ? p.mY + 1 : rows;
    }
    c.mRows = rows > 256 ? 256 : rows;
    std::vector<u8> grid(static_cast<size_t>(c.mRows) * 256, 0);
    for (const Pixel& p : ink)
    {
        if (p.mY >= 0 && p.mY < c.mRows && p.mX >= 0 && p.mX < 256)
        {
            grid[p.mY * 256 + p.mX] = p.mColour;
        }
    }
    const auto at = [&](s32 x, s32 y) { return x >= 0 && y >= 0 && x < 256 && y < c.mRows ? grid[y * 256 + x] : 0; };
    s32 borderCount[256] = {}, innerCount[256] = {}, borders = 0;
    std::vector<s32> rowCount(static_cast<size_t>(c.mRows) * 256, 0);
    for (s32 y = 0; y < c.mRows; y++)
    {
        for (s32 x = 0; x < 256; x++)
        {
            const u8 v = at(x, y);
            if (!v)
            {
                continue;
            }
            if (!at(x - 1, y) || !at(x + 1, y) || !at(x, y - 1) || !at(x, y + 1))
            {
                borderCount[v]++;
                borders++;
            }
            else
            {
                innerCount[v]++;
                rowCount[y * 256 + v]++;
            }
        }
    }
    s32 outline = 0, inner = 0;
    for (s32 i = 1; i < 256; i++)
    {
        outline = borderCount[i] > borderCount[outline] ? i : outline;
        inner = innerCount[i] > innerCount[inner] ? i : inner;
    }
    c.mOutline = static_cast<u8>(outline);
    c.mOutlined = inner && outline != inner && borderCount[outline] * 10 >= borders * 6 && !innerCount[outline];
    for (s32 y = 0; y < c.mRows; y++)
    {
        s32 best = 0;
        for (s32 i = 1; i < 256; i++)
        {
            if (!c.mOutlined || i != outline)
            {
                best = rowCount[y * 256 + i] > rowCount[y * 256 + best] ? i : best;
            }
        }
        c.mFill[y] = static_cast<u8>(rowCount[y * 256 + best] ? best : 0);
    }
    // Rows without inner pixels take the nearest row's fill.
    const u8 fallback = static_cast<u8>(inner ? inner : outline);
    for (s32 y = 0; y < c.mRows; y++)
    {
        if (c.mFill[y])
        {
            continue;
        }
        for (s32 d = 1; d < c.mRows && !c.mFill[y]; d++)
        {
            const u8 up = y - d >= 0 ? c.mFill[y - d] : 0;
            const u8 down = y + d < c.mRows ? c.mFill[y + d] : 0;
            c.mFill[y] = up ? up : down;
        }
        c.mFill[y] = c.mFill[y] ? c.mFill[y] : fallback;
    }
    return c;
}

std::vector<Pixel> PixelsOf(const View& v)
{
    std::vector<Pixel> out;
    for (s32 y = 0; y < v.mHeight; y++)
    {
        for (s32 x = 0; x < v.mWidth; x++)
        {
            if (const u8 c = At(v, x, y))
            {
                out.push_back({x, y, c});
            }
        }
    }
    return out;
}

// A stroke's core (shape[y * w + x], over the glyph's box shifted by baseX) in the colours: the fill row by row, and in
// an outlined font a pixel of outline around it where it meets neither the core nor the letter.
std::vector<Pixel> Paint(const std::vector<u8>& shape, s32 w, s32 h, const View& base, s32 baseX, const Colours& colours)
{
    std::vector<Pixel> out;
    const auto in = [&](s32 x, s32 y) { return x >= 0 && y >= 0 && x < w && y < h && shape[y * w + x]; };
    for (s32 y = 0; y < h; y++)
    {
        for (s32 x = 0; x < w; x++)
        {
            const s32 row = y < colours.mRows ? y : colours.mRows - 1;
            if (in(x, y))
            {
                out.push_back({x, y, colours.mFill[row < 0 ? 0 : row]});
                continue;
            }
            if (!colours.mOutlined || At(base, x - baseX, y))
            {
                continue;
            }
            bool near = false;
            for (s32 a = 0; a < 9 && !near; a++)
            {
                near = in(x + a % 3 - 1, y + a / 3 - 1);
            }
            if (near)
            {
                out.push_back({x, y, colours.mOutline});
            }
        }
    }
    return out;
}

// A wave from (x0, y) for w pixels, rising and falling amp pixels, thick pixels high, into shape.
void Wave(std::vector<u8>* pShape, s32 sw, s32 sh, s32 x0, f32 mid, f32 amp, s32 w, s32 thick)
{
    s32 prev = 0;
    for (s32 i = 0; i < w; i++)
    {
        const f32 t = w > 1 ? -0.1f + 1.2f * i / (w - 1) : 0.0f;
        const s32 y0 = static_cast<s32>(floorf(mid - amp * sinf(t * 6.2831853f) - (thick - 1) * 0.5f + 0.5f));
        // Joined to the previous column's span: no gap on a steep part.
        const s32 from = i && prev + thick < y0 ? prev + thick : y0;
        const s32 to = i && prev > y0 + thick ? prev - 1 : y0 + thick - 1;
        for (s32 y = from; y <= to; y++)
        {
            const s32 x = x0 + i;
            if (y >= 0 && y < sh && x >= 0 && x < sw)
            {
                (*pShape)[y * sw + x] = 1;
            }
        }
        prev = y0;
    }
}

// A tilde in the acute's colours, over its rows down to the letter's top, as wide as the acute and a half.
std::vector<Pixel> DrawTilde(const std::vector<Pixel>& acute, s32 letterTop, s32 targetCentre2, s32 boxW, s32 boxH)
{
    s32 left, right, top, bottom;
    Bounds(acute, &left, &right, &top, &bottom);
    const Colours colours = ColoursOf(acute);
    const s32 outline = colours.mOutlined ? 1 : 0;
    // Its core's rows, inside the outline: an outline's bottom row may lie on the letter's.
    const s32 coreTop = top + outline;
    const s32 coreBottom = (outline ? letterTop : bottom) - outline;
    const s32 h = coreBottom - coreTop + 1 > 2 ? coreBottom - coreTop + 1 : 2;
    const s32 thick = outline ? 1 : (h * 2 + 2) / 5 > 1 ? (h * 2 + 2) / 5 : 1;
    s32 w = (right - left + 1) * 3 / 2 - 2 * outline;
    w = w < 4 ? 4 : w;
    const s32 margin = 4;
    const s32 sw = boxW + 2 * margin;
    std::vector<u8> shape(static_cast<size_t>(sw) * boxH, 0);
    const s32 x0 = (targetCentre2 - (w - 1)) / 2 + margin;
    Wave(&shape, sw, boxH, x0, coreTop + (h - 1) * 0.5f, (h - thick) * 0.5f, w, thick);
    const View none = {0, 0, 0, NULL};
    std::vector<Pixel> out = Paint(shape, sw, boxH, none, 0, colours);
    for (Pixel& p : out)
    {
        p.mX -= margin;
    }
    return out;
}

// Ł's stroke: a slanted bar through the stem, in the letter's colours.
std::vector<Pixel> DrawStroke(const View& base, const Ink& ink)
{
    // The stem: the leftmost run of ink on the row halfway down the letter.
    const s32 midY = (ink.mTop + ink.mBottom) / 2;
    s32 stemL = ink.mLeft;
    while (stemL <= ink.mRight && !At(base, stemL, midY))
    {
        stemL++;
    }
    s32 stemR = stemL;
    while (At(base, stemR + 1, midY))
    {
        stemR++;
    }
    const Colours colours = ColoursOf(PixelsOf(base));
    const s32 stemW = stemR - stemL + 1;
    const s32 height = ink.mBottom - ink.mTop + 1;
    const s32 reach = height / 5 > 2 ? height / 5 : 2;
    s32 thick = colours.mOutlined ? (stemW - 2) * 3 / 5 : (stemW * 2 + 2) / 5;
    thick = thick < 1 ? 1 : thick;
    const s32 margin = reach + 4;
    const s32 w = base.mWidth + 2 * margin;
    std::vector<u8> shape(static_cast<size_t>(w) * base.mHeight, 0);
    const f32 cx = (stemL + stemR) * 0.5f;
    const f32 cy = ink.mTop + height * 0.55f;
    const f32 slope = 0.6f;
    // Little past the stem on the left, where it would widen the letter's box.
    const s32 reachLeft = reach / 3 > 1 ? reach / 3 : 1;
    for (s32 x = static_cast<s32>(cx - stemW * 0.5f - reachLeft + 0.5f); x <= static_cast<s32>(cx + stemW * 0.5f + reach); x++)
    {
        const s32 y0 = static_cast<s32>(floorf(cy - (x - cx) * slope - (thick - 1) * 0.5f + 0.5f));
        for (s32 y = y0; y < y0 + thick; y++)
        {
            if (y >= 0 && y < base.mHeight)
            {
                shape[y * w + x + margin] = 1;
            }
        }
    }
    std::vector<Pixel> out = Paint(shape, w, base.mHeight, base, margin, colours);
    for (Pixel& p : out)
    {
        p.mX -= margin;
    }
    return out;
}
} // namespace

const u16 kLetters[] = {0x0104, 0x0105, 0x0106, 0x0107, 0x0118, 0x0119, 0x0141, 0x0142, 0x0143, 0x0144,
                        0x015A, 0x015B, 0x0179, 0x017A, 0x017B, 0x017C, 0x00C3, 0x00E3, 0x00D5, 0x00F5};
const s32 kLetterCount = sizeof(kLetters) / sizeof(kLetters[0]);

bool Compose(GetGlyphFn getGlyph, void* pContext, u16 letter, Canvas* pOut)
{
    const Letter* pLetter = NULL;
    for (const Letter& l : kTable)
    {
        pLetter = l.mCodePoint == letter ? &l : pLetter;
    }
    View base;
    if (!pLetter || !getGlyph(pContext, static_cast<u8>(pLetter->mBase), &base) || !base.mpPixels)
    {
        return false;
    }
    const Ink ink = InkOf(base);
    const s32 shift = WesternShift(getGlyph, pContext);
    const s32 lower = pLetter->mBase >= 'a';
    std::vector<Pixel> mark;
    if (ink.mAny)
    {
        Ink donorInk;
        const s32 centre2 = ink.mLeft + ink.mRight;
        // A top mark keeps its place over its donor's base: centred the same, as high over the top.
        const auto placeTop = [&](std::vector<Pixel>& m, const Ink& from, bool centre)
        {
            s32 l, r, t, b;
            Bounds(m, &l, &r, &t, &b);
            const s32 shiftX = centre ? (centre2 - (l + r)) / 2 : (centre2 - (from.mLeft + from.mRight)) / 2;
            for (Pixel& p : m)
            {
                p.mX += shiftX;
                p.mY += ink.mTop - from.mTop;
            }
        };
        switch (pLetter->mMark)
        {
            case kAcute:
                if (ExtractFrom(getGlyph, pContext, kAcuteDonors[lower], shift, false, &mark, &donorInk))
                {
                    placeTop(mark, donorInk, false);
                }
                break;
            case kTilde:
                if (ExtractFrom(getGlyph, pContext, kTildeDonors[lower], shift, false, &mark, &donorInk))
                {
                    placeTop(mark, donorInk, true);
                }
                else if (ExtractFrom(getGlyph, pContext, kAcuteDonors[lower], shift, false, &mark, &donorInk))
                {
                    for (Pixel& p : mark)
                    {
                        p.mY += ink.mTop - donorInk.mTop;
                    }
                    mark = DrawTilde(mark, ink.mTop, centre2, base.mWidth, base.mHeight);
                }
                break;
            case kDot:
                if (ExtractFrom(getGlyph, pContext, kDotDonors[lower], shift, false, &mark, &donorInk))
                {
                    mark = FirstPart(mark);
                    placeTop(mark, donorInk, true);
                }
                break;
            case kOgonek:
                if (ExtractFrom(getGlyph, pContext, kCedillaDonors[lower], shift, true, &mark, &donorInk))
                {
                    // The cedilla mirrored, its right edge under the letter's last pixel on the bottom row.
                    s32 l, r, t, b;
                    Bounds(mark, &l, &r, &t, &b);
                    s32 right = ink.mRight;
                    while (right > ink.mLeft && !At(base, right, ink.mBottom))
                    {
                        right--;
                    }
                    for (Pixel& p : mark)
                    {
                        p.mX = right - (p.mX - l);
                        p.mY += ink.mBottom - donorInk.mBottom;
                    }
                }
                break;
            case kStroke:
                mark = DrawStroke(base, ink);
                break;
        }
    }

    // The glyph's box, grown for a mark past its sides; it keeps the base's gap after the letter.
    s32 left = 0, right = base.mWidth - 1;
    for (const Pixel& p : mark)
    {
        left = p.mX < left ? p.mX : left;
    }
    const s32 gap = ink.mAny ? base.mWidth - 1 - ink.mRight : 0;
    for (const Pixel& p : mark)
    {
        right = p.mX + gap > right ? p.mX + gap : right;
    }
    pOut->mWidth = right - left + 1;
    pOut->mHeight = base.mHeight;
    pOut->mPixels.assign(static_cast<size_t>(pOut->mWidth) * pOut->mHeight, 0);
    for (s32 y = 0; y < base.mHeight; y++)
    {
        for (s32 x = 0; x < base.mWidth; x++)
        {
            pOut->mPixels[y * pOut->mWidth + x - left] = At(base, x, y);
        }
    }
    for (const Pixel& p : mark)
    {
        if (p.mY >= 0 && p.mY < pOut->mHeight)
        {
            pOut->mPixels[p.mY * pOut->mWidth + p.mX - left] = p.mColour;
        }
    }
    return true;
}
} // namespace PortGlyphCompose

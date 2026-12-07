#include "glyph_compose.hpp"
#include <algorithm>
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

// How the font draws a stroke's edges, from a reference letter's stem (L or I): the colours from the outside in on
// each side (anti-aliasing, outline, bevel, and on the shadowed sides the drop shadow), and the fill row by row (the
// font's vertical gradient).
struct Edges
{
    std::vector<u8> mSide[4]; // left, right, top, bottom
    std::vector<u8> mFill;    // by row of the glyph box
    s32 mInner;               // the stem's width inside its edges
};

enum Side
{
    kLeft,
    kRight,
    kTop,
    kBottom,
};

bool EdgesOf(const View& ref, Edges* pOut)
{
    const Ink ink = InkOf(ref);
    if (!ink.mAny)
    {
        return false;
    }
    const s32 ym = ink.mTop + (ink.mBottom - ink.mTop) * 2 / 5;
    s32 a = ink.mLeft;
    while (a <= ink.mRight && !At(ref, a, ym))
    {
        a++;
    }
    s32 b = a;
    while (At(ref, b + 1, ym))
    {
        b++;
    }
    const s32 run = b - a + 1;
    // The fill: the commonest colour inside the run's end pixels.
    s32 count[256] = {};
    for (s32 x = run >= 3 ? a + 1 : a; x <= (run >= 3 ? b - 1 : b); x++)
    {
        count[At(ref, x, ym)]++;
    }
    s32 fill = 1;
    // A two pixel stem's tie goes to the colour the letter uses most.
    s32 total[256] = {};
    for (s32 i = 0; i < ref.mWidth * ref.mHeight; i++)
    {
        total[At(ref, i % ref.mWidth, i / ref.mWidth)]++;
    }
    for (s32 i = 1; i < 256; i++)
    {
        fill = count[i] > count[fill] || (count[i] == count[fill] && total[i] > total[fill]) ? i : fill;
    }
    Edges& e = *pOut;
    for (std::vector<u8>& side : e.mSide)
    {
        side.clear();
    }
    for (s32 x = a; x <= b && At(ref, x, ym) != fill && x - a < run / 2; x++)
    {
        e.mSide[kLeft].push_back(At(ref, x, ym));
    }
    for (s32 x = b; x >= a && At(ref, x, ym) != fill && b - x < run / 2; x--)
    {
        e.mSide[kRight].push_back(At(ref, x, ym));
    }
    const s32 left = static_cast<s32>(e.mSide[kLeft].size()), right = static_cast<s32>(e.mSide[kRight].size());
    e.mInner = run - left - right > 1 ? run - left - right : 1;
    const s32 xm = (a + left + b - right) / 2;
    // Top and bottom down and up the stem's middle column, up to the colour a little further in.
    s32 top = ink.mTop, bottom = ink.mBottom;
    while (top < ink.mBottom && !At(ref, xm, top))
    {
        top++;
    }
    while (bottom > top && !At(ref, xm, bottom))
    {
        bottom--;
    }
    const u8 topInner = At(ref, xm, top + left + 2), bottomInner = At(ref, xm, bottom - right - 2);
    for (s32 i = 0; i < left + 2 && top + i < bottom && At(ref, xm, top + i) != topInner; i++)
    {
        e.mSide[kTop].push_back(At(ref, xm, top + i));
    }
    for (s32 i = 0; i < right + 2 && bottom - i > top && At(ref, xm, bottom - i) != bottomInner; i++)
    {
        e.mSide[kBottom].push_back(At(ref, xm, bottom - i));
    }
    // The fill of each row from the middle column inside the edges, the nearest such row's past them.
    const s32 from = top + static_cast<s32>(e.mSide[kTop].size());
    const s32 to = bottom - static_cast<s32>(e.mSide[kBottom].size()) > from ? bottom - static_cast<s32>(e.mSide[kBottom].size()) : from;
    e.mFill.assign(ref.mHeight > 0 ? ref.mHeight : 1, static_cast<u8>(fill));
    for (s32 y = 0; y < ref.mHeight; y++)
    {
        const s32 row = y < from ? from : (y > to ? to : y);
        const u8 c = At(ref, xm, row);
        e.mFill[y] = c ? c : static_cast<u8>(fill);
    }
    return true;
}

// A band, column x0 + i from row tops[i] to bottoms[i], drawn as the font draws its strokes: the top and bottom
// sides' colours down from the column's ends, the left and right sides' in from the band's ends, the row's fill
// inside. Over the letter's own inside (past its edges on every side) the letter is kept, so no edge of the band
// crosses it; the letter's edges under the band take the band's colours, so none crosses the band.
std::vector<Pixel> PaintBand(s32 x0, const std::vector<s32>& tops, const std::vector<s32>& bottoms, s32 h, const View& letter,
                             const Edges& edges)
{
    const s32 n = static_cast<s32>(tops.size());
    const s32 size[4] = {static_cast<s32>(edges.mSide[kLeft].size()), static_cast<s32>(edges.mSide[kRight].size()),
                         static_cast<s32>(edges.mSide[kTop].size()), static_cast<s32>(edges.mSide[kBottom].size())};
    const auto depth = [&](s32 x, s32 y, s32 dx, s32 dy)
    {
        s32 d = 0;
        while (d < 64 && At(letter, x + dx * (d + 1), y + dy * (d + 1)))
        {
            d++;
        }
        return d;
    };
    std::vector<Pixel> out;
    for (s32 i = 0; i < n; i++)
    {
        const s32 x = x0 + i;
        for (s32 y = tops[i]; y <= bottoms[i]; y++)
        {
            if (y < 0 || y >= h)
            {
                continue;
            }
            if (At(letter, x, y) && depth(x, y, -1, 0) >= size[kLeft] && depth(x, y, 1, 0) >= size[kRight] &&
                depth(x, y, 0, -1) >= size[kTop] && depth(x, y, 0, 1) >= size[kBottom])
            {
                continue;
            }
            // On a tie the shadowed sides first: a corner takes the shadow.
            const s32 d[4] = {i, n - 1 - i, y - tops[i], bottoms[i] - y};
            const s32 order[4] = {kBottom, kRight, kTop, kLeft};
            s32 best = -1;
            for (s32 k : order)
            {
                if (d[k] < size[k] && (best < 0 || d[k] < d[best]))
                {
                    best = k;
                }
            }
            const u8 c = best >= 0 ? edges.mSide[best][d[best]] : edges.mFill[y < static_cast<s32>(edges.mFill.size()) ? y : edges.mFill.size() - 1];
            out.push_back({x, y, c});
        }
    }
    return out;
}

// A wave from x0 for w columns around row mid, rising and falling amp pixels, thick pixels high: each column's span,
// joined to the previous one's on a steep part.
void Wave(s32 w, f32 mid, f32 amp, s32 thick, std::vector<s32>* pTops, std::vector<s32>* pBottoms)
{
    s32 prev = 0;
    for (s32 i = 0; i < w; i++)
    {
        const f32 t = w > 1 ? -0.1f + 1.2f * i / (w - 1) : 0.0f;
        const s32 y0 = static_cast<s32>(floorf(mid - amp * sinf(t * 6.2831853f) - (thick - 1) * 0.5f + 0.5f));
        pTops->push_back(i && prev + thick < y0 ? prev + thick : y0);
        pBottoms->push_back(i && prev > y0 + thick ? prev - 1 : y0 + thick - 1);
        prev = y0;
    }
}

// A tilde over the rows an acute takes, down to just over the letter, as wide as the acute and a half. Where the
// rows leave the font's edges no room to wave, a one pixel core with a one pixel outline instead.
std::vector<Pixel> DrawTilde(const std::vector<Pixel>& acute, s32 letterTop, s32 targetCentre2, s32 boxH, const Edges& edges)
{
    s32 left, right, top, bottom;
    Bounds(acute, &left, &right, &top, &bottom);
    const s32 thick = static_cast<s32>(edges.mSide[kTop].size()) + 1 + static_cast<s32>(edges.mSide[kBottom].size());
    const s32 lowest = letterTop - 1 > bottom ? letterTop - 1 : bottom;
    const s32 h = lowest - top + 1;
    s32 w = (right - left + 1) * 3 / 2;
    if (h >= thick + 2)
    {
        w = w < thick + 3 ? thick + 3 : w;
        std::vector<s32> tops, bottoms;
        Wave(w, lowest - (h - 1) * 0.5f, (h - thick) * 0.5f, thick, &tops, &bottoms);
        const View none = {0, 0, 0, NULL};
        return PaintBand((targetCentre2 - (w - 1)) / 2, tops, bottoms, boxH, none, edges);
    }
    const bool outlined = !edges.mSide[kTop].empty();
    const s32 ring = outlined ? 1 : 0;
    w = right - left + 3 < 5 ? 5 : right - left + 3;
    std::vector<s32> tops, bottoms;
    Wave(w, top + ring + 0.5f, 0.5f, 1, &tops, &bottoms);
    const s32 x0 = (targetCentre2 - (w - 1)) / 2;
    const auto core = [&](s32 x, s32 y) { return x >= x0 && x < x0 + w && y >= tops[x - x0] && y <= bottoms[x - x0]; };
    std::vector<Pixel> out;
    for (s32 y = top; y <= top + 2 + 2 * ring && y < boxH; y++)
    {
        for (s32 x = x0 - ring; x < x0 + w + ring; x++)
        {
            bool near = false;
            for (s32 a = 0; a < 9 && ring && !near; a++)
            {
                near = core(x + a % 3 - 1, y + a / 3 - 1);
            }
            if (core(x, y))
            {
                out.push_back({x, y, edges.mFill[y < static_cast<s32>(edges.mFill.size()) ? y : edges.mFill.size() - 1]});
            }
            else if (near)
            {
                out.push_back({x, y, edges.mSide[kTop][0]});
            }
        }
    }
    return out;
}

// Ł's stroke: a short slanted bar behind the stem, as thick as the letter's foot, in the font's edges and fill; a
// foot and a half past the stem on the left, a stem and a half on the right, clear of the foot.
std::vector<Pixel> DrawStroke(const View& base, const Ink& ink, const Edges& fontEdges)
{
    // Top and bottom without the fill's first rows: an edge no deeper than the sides' less their inner bevel.
    Edges edges = fontEdges;
    const s32 sideLeft = static_cast<s32>(edges.mSide[kLeft].size()), sideRight = static_cast<s32>(edges.mSide[kRight].size());
    edges.mSide[kTop].resize(std::min(edges.mSide[kTop].size(), static_cast<size_t>(sideLeft > 2 ? sideLeft - 1 : 1)));
    edges.mSide[kBottom].resize(std::min(edges.mSide[kBottom].size(), static_cast<size_t>(sideRight > 2 ? sideRight - 1 : 1)));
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
    const s32 edgeLeft = static_cast<s32>(edges.mSide[kLeft].size());
    const s32 edgeTop = static_cast<s32>(edges.mSide[kTop].size()), edgeBottom = static_cast<s32>(edges.mSide[kBottom].size());
    // The foot's thickness inside its edges, down the column just inside its right end.
    const s32 footX = ink.mRight - static_cast<s32>(edges.mSide[kRight].size()) - 1;
    s32 footTop = ink.mBottom;
    while (footTop > ink.mTop && At(base, footX, footTop - 1))
    {
        footTop--;
    }
    s32 core = ink.mBottom - footTop + 1 - edgeTop - edgeBottom;
    core = core < 2 ? 2 : (core > edges.mInner ? edges.mInner : core);
    const s32 thick = edgeTop + core + edgeBottom;
    const s32 x0 = stemL - edgeLeft - core * 3 / 2, x1 = stemR + edges.mInner * 3 / 2 + sideRight;
    const f32 slope = 0.6f;
    const f32 cx = (stemL + stemR) * 0.5f;
    f32 cy = ink.mTop + (ink.mBottom - ink.mTop + 1) * 0.55f;
    // The bar's right end ends a row over the foot.
    const f32 lowest = footTop - 2 + (x1 - cx) * slope - (thick - 1) * 0.5f;
    cy = cy > lowest ? lowest : cy;
    std::vector<s32> tops, bottoms;
    for (s32 x = x0; x <= x1; x++)
    {
        const s32 y0 = static_cast<s32>(floorf(cy - (x - cx) * slope - (thick - 1) * 0.5f + 0.5f));
        tops.push_back(y0);
        bottoms.push_back(y0 + thick - 1);
    }
    const View none = {0, 0, 0, NULL};
    std::vector<Pixel> bar = PaintBand(x0, tops, bottoms, base.mHeight, none, edges), out;
    for (const Pixel& p : bar)
    {
        if (!At(base, p.mX, p.mY))
        {
            out.push_back(p);
        }
    }
    return out;
}

// Ł's stroke where the stem is at most two pixels inside its edges: a one pixel diagonal as a pixel artist draws it,
// left of the stem a row lower, right of it a row and two rows higher, over the stem's edges but never its fill. An
// outlined font rings it with its outline and drop shadow; others end it with the stem's right edge.
std::vector<Pixel> DrawPixelStroke(const View& base, const Ink& ink, const Edges& edges)
{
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
    const std::vector<u8>* side = edges.mSide;
    const s32 edgeLeft = static_cast<s32>(side[kLeft].size()), edgeRight = static_cast<s32>(side[kRight].size());
    // Outlined: the left edge's colour all round, under a drop shadow on the right and bottom if any.
    const u8 outline = edgeLeft ? side[kLeft][0] : 0;
    const auto has = [&](s32 k) { return (!side[k].empty() && side[k][0] == outline) || (side[k].size() > 1 && side[k][1] == outline); };
    const bool outlined = edgeLeft && !side[kTop].empty() && side[kTop][0] == outline && has(kRight) && has(kBottom);
    const u8 shadow = outlined && side[kRight][0] != outline && side[kRight][0] == side[kBottom][0] ? side[kRight][0] : 0;
    const s32 y = ink.mTop + (ink.mBottom - ink.mTop + 1) / 2 - 1;
    const auto fill = [&](s32 row) { return edges.mFill[row < static_cast<s32>(edges.mFill.size()) ? row : edges.mFill.size() - 1]; };
    std::vector<Pixel> out;
    for (s32 x = stemL - 1; x < stemL + edgeLeft; x++)
    {
        out.push_back({x, y + 1, fill(y + 1)});
    }
    for (s32 x = stemR - edgeRight + 1; x <= stemR; x++)
    {
        out.push_back({x, y, fill(y)});
    }
    out.push_back({stemR + 1, y - 1, fill(y - 1)});
    const size_t core = out.size();
    const auto free = [&](s32 x, s32 row, u8 under)
    {
        for (size_t i = 0; i < out.size(); i++)
        {
            if (out[i].mX == x && out[i].mY == row)
            {
                return false;
            }
        }
        const u8 c = At(base, x, row);
        return (!c || (under && c == under)) && row >= 0 && row < base.mHeight;
    };
    if (outlined)
    {
        for (size_t i = 0; i < core; i++)
        {
            for (s32 a = 0; a < 9; a++)
            {
                const s32 x = out[i].mX + a % 3 - 1, row = out[i].mY + a / 3 - 1;
                if (free(x, row, shadow))
                {
                    out.push_back({x, row, outline});
                }
            }
        }
        for (size_t i = 0, n = shadow ? out.size() : 0; i < n; i++)
        {
            if (free(out[i].mX + 1, out[i].mY + 1, 0))
            {
                out.push_back({out[i].mX + 1, out[i].mY + 1, shadow});
            }
        }
    }
    else if (edgeRight && free(stemR + 2, y - 1, 0))
    {
        out.push_back({stemR + 2, y - 1, side[kRight][0]});
    }
    return out;
}

bool FontEdges(GetGlyphFn getGlyph, void* pContext, Edges* pOut)
{
    View ref;
    return (Get(getGlyph, pContext, 'L', &ref) && EdgesOf(ref, pOut)) || (Get(getGlyph, pContext, 'I', &ref) && EdgesOf(ref, pOut));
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
                    Edges edges;
                    if (FontEdges(getGlyph, pContext, &edges))
                    {
                        mark = DrawTilde(mark, ink.mTop, centre2, base.mHeight, edges);
                    }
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
                    // Each row keeps its colours in their order from the left: the shading stays on its side.
                    std::vector<Pixel> mirrored = mark;
                    for (Pixel& p : mirrored)
                    {
                        p.mX = right - (p.mX - l);
                        p.mY += ink.mBottom - donorInk.mBottom;
                    }
                    const auto byX = [](const Pixel& a, const Pixel& b) { return a.mY != b.mY ? a.mY < b.mY : a.mX < b.mX; };
                    std::sort(mark.begin(), mark.end(), byX);
                    std::sort(mirrored.begin(), mirrored.end(), byX);
                    for (size_t i = 0; i < mark.size(); i++)
                    {
                        mirrored[i].mColour = mark[i].mColour;
                    }
                    mark = mirrored;
                }
                break;
            case kStroke:
            {
                Edges edges;
                if (FontEdges(getGlyph, pContext, &edges))
                {
                    mark = edges.mInner <= 2 ? DrawPixelStroke(base, ink, edges) : DrawStroke(base, ink, edges);
                }
                break;
            }
        }
    }

    // The glyph's box, grown for a mark past its sides; it keeps the base's gap after the letter.
    s32 left = 0, right = base.mWidth - 1;
    for (const Pixel& p : mark)
    {
        left = p.mX < left ? p.mX : left;
    }
    // A mark past the left side keeps a column clear before it, as the letters keep after them.
    left = left < 0 ? left - 1 : left;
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

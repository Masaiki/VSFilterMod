/*
 *	Copyright (C) 2003-2006 Gabest
 *	http://www.gabest.org
 *
 *  This Program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2, or (at your option)
 *  any later version.
 *
 *  This Program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with GNU Make; see the file COPYING.  If not, write to
 *  the Free Software Foundation, 675 Mass Ave, Cambridge, MA 02139, USA.
 *  http://www.gnu.org/copyleft/gpl.html
 *
 */

#include "stdafx.h"
#include <string.h>
#include <cmath>
#include <vector>
#include <algorithm>
#include <memory>
#include <new>
#include "Rasterizer.h"
#include <emmintrin.h>

int Rasterizer::GetKaraokeDivider(double progress) const
{
    // Scan conversion includes both endpoints. Padding moves the origin
    // inside the bitmap but must not lengthen the sweep over the path.
    if (!mOverlayWidth) return 0;
    return (mPathOffsetX - mOffsetX + static_cast<int>(progress * (mWidth - 1))) >> 3;
}

Rasterizer::Rasterizer() : mpPathTypes(NULL), mpPathPoints(NULL), mPathPoints(0), mpOverlayBuffer(NULL)
{
    mOverlayWidth = mOverlayHeight = 0;
    mPathOffsetX = mPathOffsetY = 0;
    mOffsetX = mOffsetY = 0;
}

Rasterizer::~Rasterizer()
{
    _TrashPath();
    _TrashOverlay();
}

void Rasterizer::_TrashPath()
{
    free(mpPathTypes);
    free(mpPathPoints);
    mpPathTypes = NULL;
    mpPathPoints = NULL;
    mPathPoints = 0;
}

void Rasterizer::_TrashOverlay()
{
    delete [] mpOverlayBuffer;
    mpOverlayBuffer = NULL;
    mOverlayWidth = mOverlayHeight = 0;
}

void Rasterizer::_ReallocEdgeBuffer(int edges)
{
    mEdgeHeapSize = edges;
    mpEdgeBuffer = (Edge*)realloc(mpEdgeBuffer, sizeof(Edge) * edges);
}

#ifdef _VSMOD
// Keep the shared spline endpoints identical under the Release /fp:fast build.
#pragma float_control(precise, on, push)
#endif
void Rasterizer::_EvaluateBezier(int ptbase, bool fBSpline)
{
    const POINT* pt0 = mpPathPoints + ptbase;
    const POINT* pt1 = mpPathPoints + ptbase + 1;
    const POINT* pt2 = mpPathPoints + ptbase + 2;
    const POINT* pt3 = mpPathPoints + ptbase + 3;

    double x0 = pt0->x;
    double x1 = pt1->x;
    double x2 = pt2->x;
    double x3 = pt3->x;
    double y0 = pt0->y;
    double y1 = pt1->y;
    double y2 = pt2->y;
    double y3 = pt3->y;

    double cx3, cx2, cx1, cx0, cy3, cy2, cy1, cy0;

    if(fBSpline)
    {
        // 1   [-1 +3 -3 +1]
        // - * [+3 -6 +3  0]
        // 6   [-3  0 +3  0]
        //	   [+1 +4 +1  0]

        double _1div6 = 1.0 / 6.0;

        cx3 = _1div6 * (-  x0 + 3 * x1 - 3 * x2 + x3);
        cx2 = _1div6 * (3 * x0 - 6 * x1 + 3 * x2);
        cx1 = _1div6 * (-3 * x0	   + 3 * x2);
        cx0 = _1div6 * (x0 + 4 * x1 + 1 * x2);

        cy3 = _1div6 * (-  y0 + 3 * y1 - 3 * y2 + y3);
        cy2 = _1div6 * (3 * y0 - 6 * y1 + 3 * y2);
        cy1 = _1div6 * (-3 * y0     + 3 * y2);
        cy0 = _1div6 * (y0 + 4 * y1 + 1 * y2);
    }
    else // bezier
    {
        // [-1 +3 -3 +1]
        // [+3 -6 +3  0]
        // [-3 +3  0  0]
        // [+1  0  0  0]

        cx3 = -  x0 + 3 * x1 - 3 * x2 + x3;
        cx2 =  3 * x0 - 6 * x1 + 3 * x2;
        cx1 = -3 * x0 + 3 * x1;
        cx0 =    x0;

        cy3 = -  y0 + 3 * y1 - 3 * y2 + y3;
        cy2 =  3 * y0 - 6 * y1 + 3 * y2;
        cy1 = -3 * y0 + 3 * y1;
        cy0 =    y0;
    }

    //
    // This equation is from Graphics Gems I.
    //
    // The idea is that since we're approximating a cubic curve with lines,
    // any error we incur is due to the curvature of the line, which we can
    // estimate by calculating the maximum acceleration of the curve.  For
    // a cubic, the acceleration (second derivative) is a line, meaning that
    // the absolute maximum acceleration must occur at either the beginning
    // (|c2|) or the end (|c2+c3|).  Our bounds here are a little more
    // conservative than that, but that's okay.
    //
    // If the acceleration of the parametric formula is zero (c2 = c3 = 0),
    // that component of the curve is linear and does not incur any error.
    // If a=0 for both X and Y, the curve is a line segment and we can
    // use a step size of 1.

    double maxaccel1 = fabs(2 * cy2) + fabs(6 * cy3);
    double maxaccel2 = fabs(2 * cx2) + fabs(6 * cx3);

    double maxaccel = maxaccel1 > maxaccel2 ? maxaccel1 : maxaccel2;
    double h = 1.0;

    if(maxaccel > 8.0) h = sqrt(8.0 / maxaccel);

    if(!fFirstSet)
    {
        firstp.x = (LONG)cx0;
        firstp.y = (LONG)cy0;
        lastp = firstp;
        fFirstSet = true;
    }

    for(double t = 0; t < 1.0; t += h)
    {
        double x = cx0 + t * (cx1 + t * (cx2 + t * cx3));
        double y = cy0 + t * (cy1 + t * (cy2 + t * cy3));
        _EvaluateLine(lastp.x, lastp.y, (int)x, (int)y);
    }

#ifdef _VSMOD
    double x = fBSpline ? (x1 + 4*x2 + x3) / 6.0 : cx0 + cx1 + cx2 + cx3;
    double y = fBSpline ? (y1 + 4*y2 + y3) / 6.0 : cy0 + cy1 + cy2 + cy3;
#else
    double x = cx0 + cx1 + cx2 + cx3;
    double y = cy0 + cy1 + cy2 + cy3;
#endif
    _EvaluateLine(lastp.x, lastp.y, (int)x, (int)y);
}
#ifdef _VSMOD
#pragma float_control(pop)
#endif

void Rasterizer::_EvaluateLine(int pt1idx, int pt2idx)
{
    const POINT* pt1 = mpPathPoints + pt1idx;
    const POINT* pt2 = mpPathPoints + pt2idx;

    _EvaluateLine(pt1->x, pt1->y, pt2->x, pt2->y);
}

void Rasterizer::_EvaluateLine(int x0, int y0, int x1, int y1)
{
    if(lastp.x != x0 || lastp.y != y0)
    {
        _EvaluateLine(lastp.x, lastp.y, x0, y0);
    }

    if(!fFirstSet)
    {
        firstp.x = x0;
        firstp.y = y0;
        fFirstSet = true;
    }
    lastp.x = x1;
    lastp.y = y1;

    if(y1 > y0)	// down
    {
        __int64 xacc = (__int64)x0 << 13;

        // prestep y0 down

        int dy = y1 - y0;
        int y = ((y0 + 3)&~7) + 4;
        int iy = y >> 3;

        y1 = (y1 - 5) >> 3;

        if(iy <= y1)
        {
            __int64 invslope = (__int64(x1 - x0) << 16) / dy;

            while(mEdgeNext + y1 + 1 - iy > mEdgeHeapSize)
                _ReallocEdgeBuffer(mEdgeHeapSize * 2);

            xacc += (invslope * (y - y0)) >> 3;

            while(iy <= y1)
            {
                int ix = (int)((xacc + 32768) >> 16);

                mpEdgeBuffer[mEdgeNext].next = mpScanBuffer[iy];
                mpEdgeBuffer[mEdgeNext].posandflag = ix * 2 + 1;

                mpScanBuffer[iy] = mEdgeNext++;

                ++iy;
                xacc += invslope;
            }
        }
    }
    else if(y1 < y0) // up
    {
        __int64 xacc = (__int64)x1 << 13;

        // prestep y1 down

        int dy = y0 - y1;
        int y = ((y1 + 3)&~7) + 4;
        int iy = y >> 3;

        y0 = (y0 - 5) >> 3;

        if(iy <= y0)
        {
            __int64 invslope = (__int64(x0 - x1) << 16) / dy;

            while(mEdgeNext + y0 + 1 - iy > mEdgeHeapSize)
                _ReallocEdgeBuffer(mEdgeHeapSize * 2);

            xacc += (invslope * (y - y1)) >> 3;

            while(iy <= y0)
            {
                int ix = (int)((xacc + 32768) >> 16);

                mpEdgeBuffer[mEdgeNext].next = mpScanBuffer[iy];
                mpEdgeBuffer[mEdgeNext].posandflag = ix * 2;

                mpScanBuffer[iy] = mEdgeNext++;

                ++iy;
                xacc += invslope;
            }
        }
    }
}

bool Rasterizer::BeginPath(HDC hdc)
{
    _TrashPath();

    return !!::BeginPath(hdc);
}

bool Rasterizer::EndPath(HDC hdc)
{
    ::CloseFigure(hdc);

    if(::EndPath(hdc))
    {
        mPathPoints = GetPath(hdc, NULL, NULL, 0);

        if(!mPathPoints)
            return true;

        mpPathTypes = (BYTE*)malloc(sizeof(BYTE) * mPathPoints);
        mpPathPoints = (POINT*)malloc(sizeof(POINT) * mPathPoints);

        if(mPathPoints == GetPath(hdc, mpPathPoints, mpPathTypes, mPathPoints))
            return true;
    }

    ::AbortPath(hdc);

    return false;
}

bool Rasterizer::PartialBeginPath(HDC hdc, bool bClearPath)
{
    if(bClearPath)
        _TrashPath();

    return !!::BeginPath(hdc);
}

bool Rasterizer::PartialEndPath(HDC hdc, long dx, long dy)
{
    ::CloseFigure(hdc);

    if(::EndPath(hdc))
    {
        int nPoints;
        BYTE* pNewTypes;
        POINT* pNewPoints;

        nPoints = GetPath(hdc, NULL, NULL, 0);

        if(!nPoints)
            return true;

        pNewTypes = (BYTE*)realloc(mpPathTypes, (mPathPoints + nPoints) * sizeof(BYTE));
        pNewPoints = (POINT*)realloc(mpPathPoints, (mPathPoints + nPoints) * sizeof(POINT));

        if(pNewTypes)
            mpPathTypes = pNewTypes;

        if(pNewPoints)
            mpPathPoints = pNewPoints;

        BYTE* pTypes = DNew BYTE[nPoints];
        POINT* pPoints = DNew POINT[nPoints];

        if(pNewTypes && pNewPoints && nPoints == GetPath(hdc, pPoints, pTypes, nPoints))
        {
            for(ptrdiff_t i = 0; i < nPoints; ++i)
            {
                mpPathPoints[mPathPoints + i].x = pPoints[i].x + dx;
                mpPathPoints[mPathPoints + i].y = pPoints[i].y + dy;
                mpPathTypes[mPathPoints + i] = pTypes[i];
            }

            mPathPoints += nPoints;

            delete[] pTypes;
            delete[] pPoints;
            return true;
        }
        else
            DebugBreak();

        delete[] pTypes;
        delete[] pPoints;
    }

    ::AbortPath(hdc);

    return false;
}

bool Rasterizer::ScanConvert()
{
    size_t lastmoveto = -1;
    size_t i;

    // Drop any outlines we may have.

    mOutline.clear();
    mWideOutline.clear();
    mWideBorder = 0;

    // Determine bounding box

    if(!mPathPoints)
    {
        mPathOffsetX = mPathOffsetY = 0;
        mWidth = mHeight = 0;
        return 0;
    }

    ptrdiff_t minx = INT_MAX;
    ptrdiff_t miny = INT_MAX;
    ptrdiff_t maxx = INT_MIN;
    ptrdiff_t maxy = INT_MIN;

    for(i = 0; i < mPathPoints; ++i)
    {
        ptrdiff_t ix = mpPathPoints[i].x;
        ptrdiff_t iy = mpPathPoints[i].y;

        if(ix < minx) minx = ix;
        if(ix > maxx) maxx = ix;
        if(iy < miny) miny = iy;
        if(iy > maxy) maxy = iy;
    }

    minx = (minx >> 3) & ~7;
    miny = (miny >> 3) & ~7;
    maxx = (maxx + 7) >> 3;
    maxy = (maxy + 7) >> 3;

    for(i = 0; i < mPathPoints; ++i)
    {
        mpPathPoints[i].x -= minx * 8;
        mpPathPoints[i].y -= miny * 8;
    }

    if(minx > maxx || miny > maxy)
    {
        mWidth = mHeight = 0;
        mPathOffsetX = mPathOffsetY = 0;
        _TrashPath();
        return true;
    }

    mWidth = maxx + 1 - minx;
    mHeight = maxy + 1 - miny;

    mPathOffsetX = minx;
    mPathOffsetY = miny;

    // Initialize edge buffer.  We use edge 0 as a sentinel.

    mEdgeNext = 1;
    mEdgeHeapSize = 2048;
    mpEdgeBuffer = (Edge*)malloc(sizeof(Edge) * mEdgeHeapSize);

    // Initialize scanline list.

    mpScanBuffer = DNew size_t[mHeight];
    memset(mpScanBuffer, 0, mHeight * sizeof(size_t));

    // Scan convert the outline.  Yuck, Bezier curves....

    // Unfortunately, Windows 95/98 GDI has a bad habit of giving us text
    // paths with all but the first figure left open, so we can't rely
    // on the PT_CLOSEFIGURE flag being used appropriately.

    fFirstSet = false;
    firstp.x = firstp.y = 0;
    lastp.x = lastp.y = 0;

    for(i = 0; i < mPathPoints; ++i)
    {
        BYTE t = mpPathTypes[i] & ~PT_CLOSEFIGURE;

        switch(t)
        {
        case PT_MOVETO:
            if(lastmoveto >= 0 && firstp != lastp)
                _EvaluateLine(lastp.x, lastp.y, firstp.x, firstp.y);
            lastmoveto = i;
            fFirstSet = false;
            lastp = mpPathPoints[i];
            break;
        case PT_MOVETONC:
            break;
        case PT_LINETO:
            if(mPathPoints - (i - 1) >= 2) _EvaluateLine(i - 1, i);
            break;
        case PT_BEZIERTO:
            if(mPathPoints - (i - 1) >= 4) _EvaluateBezier(i - 1, false);
            i += 2;
            break;
        case PT_BSPLINETO:
            if(mPathPoints - (i - 1) >= 4) _EvaluateBezier(i - 1, true);
            i += 2;
            break;
        case PT_BSPLINEPATCHTO:
            if(mPathPoints - (i - 3) >= 4) _EvaluateBezier(i - 3, true);
            break;
        }
    }

    if(lastmoveto >= 0 && firstp != lastp)
        _EvaluateLine(lastp.x, lastp.y, firstp.x, firstp.y);

    // Free the path since we don't need it anymore.

    _TrashPath();

    // Convert the edges to spans.  We couldn't do this before because some of
    // the regions may have winding numbers >+1 and it would have been a pain
    // to try to adjust the spans on the fly.  We use one heap to detangle
    // a scanline's worth of edges from the singly-linked lists, and another
    // to collect the actual scans.

    std::vector<int> heap;

    mOutline.reserve(mEdgeNext / 2);

    __int64 y = 0;

    for(y = 0; y < mHeight; ++y)
    {
        int count = 0;

        // Detangle scanline into edge heap.

        for(size_t ptr = (mpScanBuffer[y] & size_t(-1)); ptr; ptr = mpEdgeBuffer[ptr].next)
        {
            heap.push_back(mpEdgeBuffer[ptr].posandflag);
        }

        // Sort edge heap.  Note that we conveniently made the opening edges
        // one more than closing edges at the same spot, so we won't have any
        // problems with abutting spans.

        std::sort(heap.begin(), heap.end()/*begin() + heap.size()*/);

        // Process edges and add spans.  Since we only check for a non-zero
        // winding number, it doesn't matter which way the outlines go!

        std::vector<int>::iterator itX1 = heap.begin();
        std::vector<int>::iterator itX2 = heap.end(); // begin() + heap.size();

        size_t x1, x2;

        for(; itX1 != itX2; ++itX1)
        {
            size_t x = *itX1;

            if(!count)
                x1 = (x >> 1);

            if(x & 1)
                ++count;
            else
                --count;

            if(!count)
            {
                x2 = (x >> 1);

                if(x2 > x1)
                    mOutline.push_back(std::pair<__int64, __int64>((y << 32) + x1 + 0x4000000040000000i64, (y << 32) + x2 + 0x4000000040000000i64)); // G: damn Avery, this is evil! :)
            }
        }

        heap.clear();
    }

    // Dump the edge and scan buffers, since we no longer need them.

    free(mpEdgeBuffer);
    delete [] mpScanBuffer;

    // All done!

    return true;
}

using namespace std;

void Rasterizer::_OverlapRegion(tSpanBuffer& dst, const tSpanBuffer& src, int dx, int dy)
{
    tSpanBuffer previous;
    previous.swap(dst);
    dst.reserve(previous.size() + src.size());

    // Widening preserves the packed (y, x) order but can make adjacent
    // source spans overlap. Count each subpixel only once.
    const auto row = static_cast<unsigned __int64>(dy) << 32;
    const auto leftOffset = row - dx;
    const auto rightOffset = row + dx;
    auto existing = previous.cbegin();
    auto source = src.begin();
    while(source != src.end())
    {
        auto start = source->first + leftOffset;
        auto end = source->second + rightOffset;
        ++source;
        while(existing != previous.cend() && existing->second < start)
            dst.push_back(*existing++);
        if(existing != previous.cend())
            start = min(start, existing->first);

        // Either input can extend this run into the next span of the other.
        for(;;)
        {
            while(source != src.end() && source->first + leftOffset <= end)
            {
                end = max(end, source->second + rightOffset);
                ++source;
            }
            if(existing == previous.cend() || existing->first > end)
                break;
            do
            {
                end = max(end, existing->second);
                ++existing;
            }
            while(existing != previous.cend() && existing->first <= end);
        }
        dst.emplace_back(start, end);
    }
    dst.insert(dst.end(), existing, previous.cend());
}

bool Rasterizer::CreateWidenedRegion(int rx, int ry)
{
    if(rx < 0) rx = 0;
    if(ry < 0) ry = 0;

    mWideBorder = max(rx, ry);

    if(ry > 0)
    {
        for(ptrdiff_t y = -ry; y <= ry; ++y)
        {
            int x = (int)(0.5 + sqrt(float(double(ry) * ry - double(y) * y)) * float(rx) / float(ry));

            _OverlapRegion(mWideOutline, mOutline, x, y);
        }
    }
    else if(ry == 0 && rx > 0)
    {
        _OverlapRegion(mWideOutline, mOutline, rx, 0);
    }

    return true;
}

void Rasterizer::DeleteOutlines()
{
    mWideOutline.clear();
    mOutline.clear();
}

// Match xy's coefficient evaluation and convolution in builds using /fp:fast.
#pragma float_control(precise, on, push)
namespace
{
struct GaussianTap
{
    int offset;
    float weight;
};

template<class Sample>
float GaussianSample(const Sample* src, int length, int stride, int center,
                     const GaussianTap* taps, int count)
{
    __m128 sum = _mm_setzero_ps();
    for (int i = 0; i < count; ++i) {
        const int pos = center + taps[i].offset;
        if (pos >= 0 && pos < length) {
            sum = _mm_add_ss(sum, _mm_mul_ss(_mm_set_ss(static_cast<float>(src[pos * stride])),
                                            _mm_set_ss(taps[i].weight)));
        }
    }
    return _mm_cvtss_f32(sum);
}

std::unique_ptr<GaussianTap[]> GaussianTaps(int radius, double sigma)
{
    const int count = 2 * radius + 1;
    std::unique_ptr<GaussianTap[]> taps(new (std::nothrow) GaussianTap[count]);
    if (!taps) return nullptr;
    taps[radius] = {0, 1.0f};
    const double exp_a = exp(-1 / (sigma * sigma * 2));
    double weight = 1.0;
    double factor = exp_a;
    const double step = factor * factor;
    double volume = weight;
    for (int i = 1; i <= radius; ++i) {
        weight *= factor;
        factor *= step;
        taps[radius - i] = {-i, static_cast<float>(weight)};
        taps[radius + i] = {i, static_cast<float>(weight)};
        volume += weight;
        volume += weight;
    }
    for (int i = 0; i < count; ++i) taps[i].weight /= volume;
    // xy accumulates four taps in order 0, 2, 1, 3. Its three-tap path
    // uses natural order. Keep the same sums at byte rounding boundaries.
    if (count > 3) {
        for (int i = 0; i + 2 < count; i += 4) std::swap(taps[i + 1], taps[i + 2]);
    }

    return taps;
}

bool GaussianBlur(BYTE* plane, int pitch, int width, int height,
                  CSize radius, CSize edge, double sigmaX, double sigmaY)
{
    const int expanded_width = width + 2 * radius.cx;
    if (expanded_width > INT_MAX / int(sizeof(float)) / height) return false;
    std::unique_ptr<float[]> horizontal(new (std::nothrow) float[expanded_width * height]);
    auto taps = GaussianTaps(radius.cx, sigmaX);
    if (!taps || !horizontal) return false;

    BYTE* dst = plane + edge.cy * pitch + 2 * edge.cx;
    const BYTE* src = dst + radius.cy * pitch + 2 * radius.cx;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < expanded_width; ++x) {
            horizontal[y * expanded_width + x] = GaussianSample(src + y * pitch, width, 2,
                x - radius.cx, taps.get(), 2 * radius.cx + 1);
        }
    }
    if (sigmaX != sigmaY) {
        taps = GaussianTaps(radius.cy, sigmaY);
        if (!taps) return false;
    }
    for (int y = 0; y < height + 2 * radius.cy; ++y) {
        for (int x = 0; x < expanded_width; ++x) {
            const float value = GaussianSample(horizontal.get() + x, height, expanded_width,
                y - radius.cy, taps.get(), 2 * radius.cy + 1);
            // xy uses round-to-even in complete SIMD blocks and half-up in the tail.
            dst[y * pitch + 2 * x] = x < (expanded_width & ~15)
                ? static_cast<BYTE>(_mm_cvtss_si32(_mm_set_ss(value)))
                : static_cast<BYTE>(value + 0.5);
        }
    }
    return true;
}

void FractionalEdgeBlur(BYTE* plane, int lines, int length, int line_stride,
                        int pixel_stride, int edge_weight)
{
    const int center_weight = 256 - 2 * edge_weight;
    for (int line = 0; line < lines; ++line) {
        BYTE* row = plane + line * line_stride;
        int left = 0;
        for (int x = 0; x < length; ++x) {
            BYTE& pixel = row[x * pixel_stride];
            const int center = pixel;
            const int right = x + 1 < length ? row[(x + 1) * pixel_stride] : 0;
            const int sum = (left + right) * edge_weight + center * center_weight;
            pixel = static_cast<BYTE>((sum + 127 + ((sum >> 8) & 1)) >> 8);
            left = center;
        }
    }
}

bool EdgeBlur(BYTE* plane, int pitch, int width, int height, float strength)
{
    const int passes = static_cast<int>(strength);
    if (passes && width >= 3 && height >= 3) {
        // An integer pass truncates once after the full 3x3 [1 2 1] filter
        // and leaves the outer pixels intact. Keep the sums of the preceding rows.
        std::unique_ptr<WORD[]> rows(new (std::nothrow) WORD[2 * width]);
        if (!rows) return false;
        WORD* previous = rows.get();
        WORD* pair = previous + width;
        auto horizontal_sum = [](const BYTE* pixel) { return pixel[-2] + 2 * *pixel + pixel[2]; };
        for (int pass = 0; pass < passes; ++pass) {
            for (int x = 1; x < width - 1; ++x) {
                previous[x] = horizontal_sum(plane + 2 * x + pitch);
                pair[x] = previous[x] + horizontal_sum(plane + 2 * x);
            }
            for (int y = 2; y < height; ++y) {
                const BYTE* src = plane + y * pitch;
                BYTE* dst = plane + (y - 1) * pitch;
                for (int x = 1; x < width - 1; ++x) {
                    const int current = horizontal_sum(src + 2 * x);
                    const int sum = previous[x] + current;
                    dst[2 * x] = static_cast<BYTE>((pair[x] + sum) >> 4);
                    previous[x] = current;
                    pair[x] = sum;
                }
            }
        }
    }
    const float fraction = strength - passes;
    const int edge_weight = static_cast<int>(256 * fraction / (1 + 3 * fraction));
    if (edge_weight) {
        FractionalEdgeBlur(plane, height, width, pitch, 2, edge_weight);
        FractionalEdgeBlur(plane, width, height, 2, pitch, edge_weight);
    }
    return true;
}
}

bool Rasterizer::Rasterize(int xsub, int ysub, float fBlur, double fGaussianBlur,
                           double scaleX, double scaleY)
{
    _TrashOverlay();

    if (!mWidth || !mHeight) return true;
    if (mWidth < 0 || mHeight < 0) return false;

    xsub &= 7;
    ysub &= 7;

    const bool has_outline = !mWideOutline.empty();
    const int64_t outline_pad = has_outline ? (int64_t(mWideBorder) + 7) & ~7LL : 0;
    CSize radius(0, 0), edge(0, 0);
    const double sigmaX = fGaussianBlur * scaleX, sigmaY = fGaussianBlur * scaleY;
    if (fGaussianBlur > (fBlur > 0 ? 0.0 : 0.333333f)) {
        const double x = ceil(sigmaX * 3), y = ceil(sigmaY * 3);
        if (!(x <= INT_MAX / 8 && y <= INT_MAX / 8)) return false;
        radius = CSize(int(x) / 2, int(y) / 2);
    }
    if (fBlur > 0) {
        const float r = std::sqrt(fBlur * 0.25f);
        const double x = float(scaleX) * r + 0.5, y = float(scaleY) * r + 0.5;
        fBlur *= 0.5f * (float(scaleX) + float(scaleY));
        if (!(x <= INT_MAX / 16 && y <= INT_MAX / 16 && fBlur < double(INT_MAX))) return false;
        edge = CSize(int(x), int(y));
    }

    // The spans can be rasterized with the final combined padding. Gaussian
    // filtering still sees the original raster and guard row, before be padding.
    const int64_t raster_width = mWidth + 2 * outline_pad + xsub;
    const int64_t raster_height = mHeight + 2 * outline_pad;
    const CSize blur_pad = radius + edge;
    const int64_t padX = outline_pad + 8LL * blur_pad.cx;
    const int64_t padY = outline_pad + 8LL * blur_pad.cy;
    if (padX < 0 || padY < 0 || raster_width + 16LL * blur_pad.cx > INT_MAX ||
        raster_height + 16LL * blur_pad.cy > INT_MAX ||
        mPathOffsetX - padX - xsub < INT_MIN ||
        mPathOffsetY - padY - ysub < INT_MIN) return false;
    const int source_width = static_cast<int>((raster_width + 7) >> 3) + 1;
    const int source_height = static_cast<int>((raster_height + 14) >> 3) + 1;
    const int width = source_width + 2 * blur_pad.cx;
    const int height = source_height + 2 * blur_pad.cy;
    // Draw and blur address the interleaved plane with signed int offsets.
    if (width > INT_MAX / 2 / height) return false;
    const int pitch = 2 * width;
    std::unique_ptr<byte[]> buffer(new (std::nothrow) byte[pitch * height]());
    if (!buffer) return false;

    xsub += static_cast<int>(padX);
    ysub += static_cast<int>(padY);

    // Are we doing a border?

    tSpanBuffer* pOutline[2] = {&mOutline, &mWideOutline};

    for(ptrdiff_t i = countof(pOutline) - 1; i >= 0; i--)
    {
        tSpanBuffer::iterator it = pOutline[i]->begin();
        tSpanBuffer::iterator itEnd = pOutline[i]->end();

        for(; it != itEnd; ++it)
        {
            size_t y = (((*it).first >> 32) - 0x40000000 + ysub);
            size_t x1 = (((*it).first & 0xffffffff) - 0x40000000 + xsub);
            size_t x2 = (((*it).second & 0xffffffff) - 0x40000000 + xsub);

            if(x2 > x1)
            {
                size_t first = x1 >> 3;
                size_t last = (x2 - 1) >> 3;
                byte* dst = buffer.get() + pitch * (y >> 3) + 2 * first + i;

                if(first == last)
                    *dst += x2 - x1;
                else
                {
                    *dst += ((first + 1) << 3) - x1;
                    dst += 2;

                    while(++first < last)
                    {
                        *dst += 0x08;
                        dst += 2;
                    }

                    *dst += x2 - (last << 3);
                }
            }
        }
    }

    byte* plane = buffer.get() + (has_outline ? 1 : 0);
    if ((radius.cx || radius.cy) &&
        !GaussianBlur(plane, pitch, source_width, source_height, radius, edge, sigmaX, sigmaY)) return false;
    if (fBlur > 0 && !EdgeBlur(plane, pitch, width, height, fBlur)) return false;

    mOffsetX = mPathOffsetX - xsub;
    mOffsetY = mPathOffsetY - ysub;
    mOverlayWidth = width;
    mOverlayHeight = height;
    mpOverlayBuffer = buffer.release();
    return true;
}
#pragma float_control(pop)

///////////////////////////////////////////////////////////////////////////

// Blend once after combining shape, clip and paint opacity. The fourth
// channel stores inverse alpha, so its source value is zero.
static __forceinline void BlendPixel(DWORD* dst, DWORD color, DWORD opacity)
{
    BYTE* channels = reinterpret_cast<BYTE*>(dst);
    color &= 0xffffff;
    for (int i = 0; i < 4; ++i, color >>= 8) {
        channels[i] = static_cast<BYTE>(((color & 255) * opacity
            + channels[i] * (255 - opacity) + 127) / 255);
    }
}

static __forceinline void pixmix(DWORD* dst, DWORD color, DWORD alpha)
{
    BlendPixel(dst, color, (alpha * (color >> 24) + 32) >> 6);
}

static __forceinline void pixmix2(DWORD* dst, DWORD color, DWORD shapealpha, DWORD clipalpha)
{
    BlendPixel(dst, color, (shapealpha * clipalpha * (color >> 24) + 2048) >> 12);
}

#include <xmmintrin.h>
#include <emmintrin.h>

static __forceinline void BlendPixelSSE2(DWORD* dst, DWORD color, DWORD opacity)
{
    const __m128i zero = _mm_setzero_si128();
    const __m128i d = _mm_unpacklo_epi8(_mm_cvtsi32_si128(*dst), zero);
    const __m128i s = _mm_unpacklo_epi8(_mm_cvtsi32_si128(color & 0xffffff), zero);
    const __m128i sum = _mm_add_epi16(
        _mm_mullo_epi16(d, _mm_set1_epi16(static_cast<short>(255 - opacity))),
        _mm_mullo_epi16(s, _mm_set1_epi16(static_cast<short>(opacity))));
    // Exact rounded division by 255 for 0..255*255.
    const __m128i result = _mm_mulhi_epu16(_mm_add_epi16(sum, _mm_set1_epi16(128)), _mm_set1_epi16(257));
    *dst = static_cast<DWORD>(_mm_cvtsi128_si32(_mm_packus_epi16(result, result)));
}

static __forceinline void pixmix_sse2(DWORD* dst, DWORD color, DWORD alpha)
{
    BlendPixelSSE2(dst, color, (alpha * (color >> 24) + 32) >> 6);
}

static __forceinline void pixmix2_sse2(DWORD* dst, DWORD color, DWORD shapealpha, DWORD clipalpha)
{
    BlendPixelSSE2(dst, color, (shapealpha * clipalpha * (color >> 24) + 2048) >> 12);
}

#include <mmintrin.h>

// Calculate a - b clamping to 0 instead of underflowing

static __forceinline DWORD safe_subtract_sse2(DWORD a, DWORD b)
{
    __m128i ap = _mm_cvtsi32_si128(a);
    __m128i bp = _mm_cvtsi32_si128(b);
    __m128i rp = _mm_subs_epu16(ap, bp);

    return (DWORD)_mm_cvtsi128_si32(rp);
}

static __forceinline DWORD safe_subtract(DWORD a, DWORD b)
{
#ifndef _M_X64
    __m64 ap = _mm_cvtsi32_si64(a);
    __m64 bp = _mm_cvtsi32_si64(b);
    __m64 rp = _mm_subs_pu16(ap, bp);
    DWORD r = (DWORD)_mm_cvtsi64_si32(rp);
    _mm_empty();
    return r;
#else
    return safe_subtract_sse2(a, b);
#endif
}

// For CPUID usage in Rasterizer::Draw
#include "../dsutil/vd.h"

static const __int64 _00ff00ff00ff00ff = 0x00ff00ff00ff00ffi64;

// some helper procedures (Draw is so big)
void Rasterizer::Draw_noAlpha_spFF_Body_0(RasterizerNfo& rnfo)
{
    int h = rnfo.h;
    int color = rnfo.color;

    byte* s = rnfo.s;
    DWORD* dst = rnfo.dst;
    // The <<6 is due to pixmix expecting the alpha parameter to be
    // the multiplication of two 6-bit unsigned numbers but we
    // only have one here. (No alpha mask.)
    while(h--)
    {
        for(int wt = 0; wt < rnfo.w; ++wt)
            pixmix(&dst[wt], color, s[wt*2]);
        s += 2 * rnfo.overlayp;
        dst = (DWORD*)((char *)dst + rnfo.pitch);
    }
}

void Rasterizer::Draw_noAlpha_spFF_noBody_0(RasterizerNfo& rnfo)
{
    int h = rnfo.h;
    int color = rnfo.color;

    byte* src = rnfo.src;
    DWORD* dst = rnfo.dst;
    // src contains two different bitmaps, interlaced per pixel.
    // The first stored is the fill, the second is the widened
    // fill region created by CreateWidenedRegion().
    // Since we're drawing only the border, we must otain that
    // by subtracting the fill from the widened region. The
    // subtraction must be saturating since the widened region
    // pixel value can be smaller than the fill value.
    // This happens when blur edges is used.
    while(h--)
    {
        for(int wt = 0; wt < rnfo.w; ++wt)
            pixmix(&dst[wt], color, safe_subtract(src[wt*2+1], src[wt*2]));
        src += 2 * rnfo.overlayp;

        dst = (DWORD*)((char *)dst + rnfo.pitch);
    }
}

void Rasterizer::Draw_noAlpha_sp_Body_0(RasterizerNfo& rnfo)
{
    int h = rnfo.h;
    int color = rnfo.color;


    byte* s = rnfo.s;
    DWORD* dst = rnfo.dst;
    const int gran = rnfo.primaryWidth;
    int color2 = rnfo.sw[2];
    while(h--)
    {
        for(int wt = 0; wt < gran; ++wt)
            pixmix(&dst[wt], color, s[wt*2]);
        for(int wt = gran; wt < rnfo.w; ++wt)
            pixmix(&dst[wt], color2, s[wt*2]);
        s += 2 * rnfo.overlayp;
        dst = (DWORD*)((char *)dst + rnfo.pitch);
    }
}

void Rasterizer::Draw_noAlpha_sp_noBody_0(RasterizerNfo& rnfo)
{
    int h = rnfo.h;
    int color = rnfo.color;

    byte* src = rnfo.src;
    DWORD* dst = rnfo.dst;

    const int gran = rnfo.primaryWidth;
    int color2 = rnfo.sw[2];
    while(h--)
    {
        for(int wt = 0; wt < gran; ++wt)
            pixmix(&dst[wt], color, safe_subtract(src[wt*2+1], src[wt*2]));
        for(int wt = gran; wt < rnfo.w; ++wt)
            pixmix(&dst[wt], color2, safe_subtract(src[wt*2+1], src[wt*2]));
        src += 2 * rnfo.overlayp;
        dst = (DWORD*)((char *)dst + rnfo.pitch);
    }
}

void Rasterizer::Draw_Alpha_spFF_Body_0(RasterizerNfo& rnfo)
{
#ifdef _VSMOD // patch m006. moveable vector clip
    MOD_MOVEVC mod_vc = rnfo.mod_vc;
#else
    byte* am = rnfo.am;
#endif
    int h = rnfo.h;
    int color = rnfo.color;

    byte* s = rnfo.s;
    DWORD* dst = rnfo.dst;
    // Both s and am contain 6-bit bitmaps of two different
    // alpha masks; s is the subtitle shape and am is the
    // clipping mask.
    // Multiplying them together yields a 12-bit number.
    // I think some imprecision is introduced here??
    while(h--)
    {
        for(int wt = 0; wt < rnfo.w; ++wt)
#ifdef _VSMOD // patch m006. moveable vector clip
            pixmix2(&dst[wt], color, s[wt*2], mod_vc.GetAlphaValue(wt, h));
#else
            pixmix2(&dst[wt], color, s[wt*2], am[wt]);
        am += rnfo.spdw;
#endif
        s += 2 * rnfo.overlayp;
        dst = (DWORD*)((char *)dst + rnfo.pitch);
    }
}

void Rasterizer::Draw_Alpha_spFF_noBody_0(RasterizerNfo& rnfo)
{
#ifdef _VSMOD // patch m006. moveable vector clip
    MOD_MOVEVC mod_vc = rnfo.mod_vc;
#else
    byte* am = rnfo.am;
#endif
    int h = rnfo.h;
    int color = rnfo.color;

    byte* src = rnfo.src;
    DWORD* dst = rnfo.dst;

    const int gran = rnfo.primaryWidth;
    int color2 = rnfo.sw[2];
    while(h--)
    {
#ifdef _VSMOD // patch m006. moveable vector clip
        for(int wt = 0; wt < gran; ++wt)
            pixmix2(&dst[wt], color, safe_subtract(src[wt*2+1], src[wt*2]), mod_vc.GetAlphaValue(wt, h));
        for(int wt = gran; wt < rnfo.w; ++wt)
            pixmix2(&dst[wt], color2, safe_subtract(src[wt*2+1], src[wt*2]), mod_vc.GetAlphaValue(wt, h));
#else
        for(int wt = 0; wt < gran; ++wt)
            pixmix2(&dst[wt], color, safe_subtract(src[wt*2+1], src[wt*2]), am[wt]);
        for(int wt = gran; wt < rnfo.w; ++wt)
            pixmix2(&dst[wt], color2, safe_subtract(src[wt*2+1], src[wt*2]), am[wt]);
        am += rnfo.spdw;
#endif
        src += 2 * rnfo.overlayp;
        dst = (DWORD*)((char *)dst + rnfo.pitch);
    }
}

void Rasterizer::Draw_Alpha_sp_Body_0(RasterizerNfo& rnfo)
{
#ifdef _VSMOD // patch m006. moveable vector clip
    MOD_MOVEVC mod_vc = rnfo.mod_vc;
#else
    byte* am = rnfo.am;
#endif
    int h = rnfo.h;

    byte* s = rnfo.s;
    DWORD* dst = rnfo.dst;
    while(h--)
    {
        for(int wt = 0; wt < rnfo.w; ++wt)
        {
            const DWORD color = wt < rnfo.primaryWidth ? rnfo.color : rnfo.sw[2];
#ifdef _VSMOD // patch m006. moveable vector clip
            pixmix2(&dst[wt], color, s[wt*2], mod_vc.GetAlphaValue(wt, h));
        }
#else
            pixmix2(&dst[wt], color, s[wt*2], am[wt]);
        }
        am += rnfo.spdw;
#endif
        s += 2 * rnfo.overlayp;
        dst = (DWORD*)((char *)dst + rnfo.pitch);
    }
}

void Rasterizer::Draw_Alpha_sp_noBody_0(RasterizerNfo& rnfo)
{
#ifdef _VSMOD // patch m006. moveable vector clip
    MOD_MOVEVC mod_vc = rnfo.mod_vc;
#else
    byte* am = rnfo.am;
#endif
    int h = rnfo.h;
    int color = rnfo.color;


    byte* src = rnfo.src;
    DWORD* dst = rnfo.dst;
    const int gran = rnfo.primaryWidth;
    int color2 = rnfo.sw[2];
    while(h--)
    {
#ifdef _VSMOD // patch m006. moveable vector clip
        for(int wt = 0; wt < gran; ++wt)
            pixmix2(&dst[wt], color, safe_subtract(src[wt*2+1], src[wt*2]), mod_vc.GetAlphaValue(wt, h));
        for(int wt = gran; wt < rnfo.w; ++wt)
            pixmix2(&dst[wt], color2, safe_subtract(src[wt*2+1], src[wt*2]), mod_vc.GetAlphaValue(wt, h));
#else
        for(int wt = 0; wt < gran; ++wt)
            pixmix2(&dst[wt], color, safe_subtract(src[wt*2+1], src[wt*2]), am[wt]);
        for(int wt = gran; wt < rnfo.w; ++wt)
            pixmix2(&dst[wt], color2, safe_subtract(src[wt*2+1], src[wt*2]), am[wt]);
        am += rnfo.spdw;
#endif
        src += 2 * rnfo.overlayp;
        dst = (DWORD*)((char *)dst + rnfo.pitch);
    }
}//Draw_Alpha_sp_noBody_0(w,h,xo,spd.w,color,spd.pitch,dst,src,sw,am);

// == SSE2 func ==
void Rasterizer::Draw_noAlpha_spFF_Body_sse2(RasterizerNfo& rnfo)
{
    int h = rnfo.h;
    int color = rnfo.color;

    const DWORD* sw = rnfo.sw;
    byte* s = rnfo.s;
    DWORD* dst = rnfo.dst;
    // The <<6 is due to pixmix expecting the alpha parameter to be
    // the multiplication of two 6-bit unsigned numbers but we
    // only have one here. (No alpha mask.)
    while(h--)
    {
        for(int wt = 0; wt < rnfo.w; ++wt)
            pixmix_sse2(&dst[wt], color, s[wt*2]);
        s += 2 * rnfo.overlayp;
        dst = (DWORD*)((char *)dst + rnfo.pitch);
    }
}//Draw_noAlpha_spFF_Body_sse2(w,h,color,spd.pitch,dst,s);

void Rasterizer::Draw_noAlpha_spFF_noBody_sse2(RasterizerNfo& rnfo)
{
    int h = rnfo.h;
    int color = rnfo.color;

    const DWORD* sw = rnfo.sw;
    byte* src = rnfo.src;
    DWORD* dst = rnfo.dst;
    // src contains two different bitmaps, interlaced per pixel.
    // The first stored is the fill, the second is the widened
    // fill region created by CreateWidenedRegion().
    // Since we're drawing only the border, we must otain that
    // by subtracting the fill from the widened region. The
    // subtraction must be saturating since the widened region
    // pixel value can be smaller than the fill value.
    // This happens when blur edges is used.
    while(h--)
    {
        for(int wt = 0; wt < rnfo.w; ++wt)
            pixmix_sse2(&dst[wt], color, safe_subtract_sse2(src[wt*2+1], src[wt*2]));
        src += 2 * rnfo.overlayp;

        dst = (DWORD*)((char *)dst + rnfo.pitch);
    }
}//Draw_noAlpha_spFF_noBody_sse2(w,h,color,spd.pitch,dst,src);

void Rasterizer::Draw_noAlpha_sp_Body_sse2(RasterizerNfo& rnfo)
{
    int h = rnfo.h;

    int color = rnfo.color;

    byte* s = rnfo.s;
    DWORD* dst = rnfo.dst;
    const int gran = rnfo.primaryWidth;
    int color2 = rnfo.sw[2];
    while(h--)
    {
        for(int wt = 0; wt < gran; ++wt)
            pixmix_sse2(&dst[wt], color, s[wt*2]);
        for(int wt = gran; wt < rnfo.w; ++wt)
            pixmix_sse2(&dst[wt], color2, s[wt*2]);
        s += 2 * rnfo.overlayp;
        dst = (DWORD*)((char *)dst + rnfo.pitch);
    }
}

void Rasterizer::Draw_noAlpha_sp_noBody_sse2(RasterizerNfo& rnfo)
{
    int h = rnfo.h;
    int color = rnfo.color;


    byte* src = rnfo.src;
    DWORD* dst = rnfo.dst;
    const int gran = rnfo.primaryWidth;
    int color2 = rnfo.sw[2];
    while(h--)
    {
        for(int wt = 0; wt < gran; ++wt)
            pixmix_sse2(&dst[wt], color, safe_subtract_sse2(src[wt*2+1], src[wt*2]));
        for(int wt = gran; wt < rnfo.w; ++wt)
            pixmix_sse2(&dst[wt], color2, safe_subtract_sse2(src[wt*2+1], src[wt*2]));
        src += 2 * rnfo.overlayp;
        dst = (DWORD*)((char *)dst + rnfo.pitch);
    }
}

void Rasterizer::Draw_Alpha_spFF_Body_sse2(RasterizerNfo& rnfo)
{
#ifdef _VSMOD // patch m006. moveable vector clip
    MOD_MOVEVC mod_vc = rnfo.mod_vc;
#else
    byte* am = rnfo.am;
#endif
    int h = rnfo.h;
    int color = rnfo.color;

    byte* s = rnfo.s;
    DWORD* dst = rnfo.dst;
    // Both s and am contain 6-bit bitmaps of two different
    // alpha masks; s is the subtitle shape and am is the
    // clipping mask.
    // Multiplying them together yields a 12-bit number.
    // I think some imprecision is introduced here??
    while(h--)
    {
        for(int wt = 0; wt < rnfo.w; ++wt)
#ifdef _VSMOD // patch m006. moveable vector clip
            pixmix2_sse2(&dst[wt], color, s[wt*2], mod_vc.GetAlphaValue(wt, h));
#else
            pixmix2_sse2(&dst[wt], color, s[wt*2], am[wt]);
        am += rnfo.spdw;
#endif
        s += 2 * rnfo.overlayp;
        dst = (DWORD*)((char *)dst + rnfo.pitch);
    }
}

void Rasterizer::Draw_Alpha_spFF_noBody_sse2(RasterizerNfo& rnfo)
{
#ifdef _VSMOD // patch m006. moveable vector clip
    MOD_MOVEVC mod_vc = rnfo.mod_vc;
#else
    byte* am = rnfo.am;
#endif
    int h = rnfo.h;
    int color = rnfo.color;

    byte* src = rnfo.src;
    DWORD* dst = rnfo.dst;

    while(h--)
    {
        for(int wt = 0; wt < rnfo.w; ++wt)
#ifdef _VSMOD // patch m006. moveable vector clip
            pixmix2_sse2(&dst[wt], color, safe_subtract_sse2(src[wt*2+1], src[wt*2]), mod_vc.GetAlphaValue(wt, h));
#else
            pixmix2_sse2(&dst[wt], color, safe_subtract_sse2(src[wt*2+1], src[wt*2]), am[wt]);
        am += rnfo.spdw;
#endif
        src += 2 * rnfo.overlayp;
        dst = (DWORD*)((char *)dst + rnfo.pitch);
    }
}

void Rasterizer::Draw_Alpha_sp_Body_sse2(RasterizerNfo& rnfo)
{
#ifdef _VSMOD // patch m006. moveable vector clip
    MOD_MOVEVC mod_vc = rnfo.mod_vc;
#else
    byte* am = rnfo.am;
#endif
    int h = rnfo.h;
    int color = rnfo.color;


    byte* s = rnfo.s;
    DWORD* dst = rnfo.dst;

    const int gran = rnfo.primaryWidth;
    int color2 = rnfo.sw[2];
    while(h--)
    {
#ifdef _VSMOD // patch m006. moveable vector clip
        for(int wt = 0; wt < gran; ++wt)
            pixmix2_sse2(&dst[wt], color, s[wt*2], mod_vc.GetAlphaValue(wt, h));
        for(int wt = gran; wt < rnfo.w; ++wt)
            pixmix2_sse2(&dst[wt], color2, s[wt*2], mod_vc.GetAlphaValue(wt, h));
#else
        for(int wt = 0; wt < gran; ++wt)
            pixmix2_sse2(&dst[wt], color, s[wt*2], am[wt]);
        for(int wt = gran; wt < rnfo.w; ++wt)
            pixmix2_sse2(&dst[wt], color2, s[wt*2], am[wt]);
        am += rnfo.spdw;
#endif
        s += 2 * rnfo.overlayp;
        dst = (DWORD*)((char *)dst + rnfo.pitch);
    }
}

void Rasterizer::Draw_Alpha_sp_noBody_sse2(RasterizerNfo& rnfo)
{
#ifdef _VSMOD // patch m006. moveable vector clip
    MOD_MOVEVC mod_vc = rnfo.mod_vc;
#else
    byte* am = rnfo.am;
#endif
    int h = rnfo.h;

    DWORD color = rnfo.color;

    byte* src = rnfo.src;
    DWORD* dst = rnfo.dst;

    const int gran = rnfo.primaryWidth;
    int color2 = rnfo.sw[2];
    while(h--)
    {
#ifdef _VSMOD // patch m006. moveable vector clip
        for(int wt = 0; wt < gran; ++wt)
            pixmix2_sse2(&dst[wt], color, safe_subtract_sse2(src[wt*2+1], src[wt*2]), mod_vc.GetAlphaValue(wt, h));
        for(int wt = gran; wt < rnfo.w; ++wt)
            pixmix2_sse2(&dst[wt], color, safe_subtract_sse2(src[wt*2+1], src[wt*2]), mod_vc.GetAlphaValue(wt, h));
#else
        for(int wt = 0; wt < gran; ++wt)
            pixmix2_sse2(&dst[wt], color, safe_subtract_sse2(src[wt*2+1], src[wt*2]), am[wt]);
        for(int wt = gran; wt < rnfo.w; ++wt)
            pixmix2_sse2(&dst[wt], color, safe_subtract_sse2(src[wt*2+1], src[wt*2]), am[wt]);
        am += rnfo.spdw;
#endif
        src += 2 * rnfo.overlayp;
        dst = (DWORD*)((char *)dst + rnfo.pitch);
    }
}

#ifdef _VSMOD // patch m004. gradient colors
void Rasterizer::Draw_Grad_noAlpha_spFF_Body_0(RasterizerNfo& rnfo)
{
    double hfull = (double)rnfo.h;
    byte* s = rnfo.s;
    DWORD* dst = rnfo.dst;
    MOD_GRADIENT mod_grad = rnfo.mod_grad;
    MOD_MOVEVC mod_vc = rnfo.mod_vc;

    int typ = rnfo.typ;
    int h = rnfo.h;
    int w = rnfo.w;
    while(h--)
    {
        for(int wt = 0; wt < w; ++wt)
            pixmix(&dst[wt], mod_grad.getmixcolor(wt, h, typ), s[wt*2]);
        s += 2 * rnfo.overlayp;
        dst = (DWORD*)((char *)dst + rnfo.pitch);
    }
}//Draw_noAlpha_spFF_Body_0(w,h,color,spd.pitch,dst,s);

void Rasterizer::Draw_Grad_noAlpha_spFF_noBody_0(RasterizerNfo& rnfo)
{
    double hfull = (double)rnfo.h;
    byte* src = rnfo.src;
    DWORD* dst = rnfo.dst;
    MOD_GRADIENT mod_grad = rnfo.mod_grad;
    MOD_MOVEVC mod_vc = rnfo.mod_vc;

    int typ = rnfo.typ;
    int h = rnfo.h;
    int w = rnfo.w;
    while(h--)
    {
        for(int wt = 0; wt < w; ++wt)
            pixmix(&dst[wt], mod_grad.getmixcolor(wt, h, typ), safe_subtract(src[wt*2+1], src[wt*2]));
        src += 2 * rnfo.overlayp;

        dst = (DWORD*)((char *)dst + rnfo.pitch);
    }
}

void Rasterizer::Draw_Grad_noAlpha_sp_Body_0(RasterizerNfo& rnfo)
{
    double hfull = (double)rnfo.h;
    MOD_GRADIENT mod_grad = rnfo.mod_grad;

    byte* s = rnfo.s;
    DWORD* dst = rnfo.dst;

    int h = rnfo.h;
    int w = rnfo.w;

    const int gran = rnfo.primaryWidth;
    while(h--)
    {
        for(int wt = 0; wt < gran; ++wt)
            pixmix(&dst[wt], mod_grad.getmixcolor(wt, h, 0), s[wt*2]);
        for(int wt = gran; wt < w; ++wt)
            pixmix(&dst[wt], mod_grad.getmixcolor(wt, h, 1), s[wt*2]);
        s += 2 * rnfo.overlayp;
        dst = (DWORD*)((char *)dst + rnfo.pitch);
    }
}

void Rasterizer::Draw_Grad_noAlpha_sp_noBody_0(RasterizerNfo& rnfo)
{
    double hfull = (double)rnfo.h;
    MOD_GRADIENT mod_grad = rnfo.mod_grad;

    byte* src = rnfo.src;
    DWORD* dst = rnfo.dst;

    int h = rnfo.h;
    int w = rnfo.w;

    const int gran = rnfo.primaryWidth;
    while(h--)
    {
        for(int wt = 0; wt < gran; ++wt)
            pixmix(&dst[wt], mod_grad.getmixcolor(wt, h, 0), safe_subtract(src[wt*2+1], src[wt*2]));
        for(int wt = gran; wt < w; ++wt)
            pixmix(&dst[wt], mod_grad.getmixcolor(wt, h, 1), safe_subtract(src[wt*2+1], src[wt*2]));
        src += 2 * rnfo.overlayp;
        dst = (DWORD*)((char *)dst + rnfo.pitch);
    }
}

void Rasterizer::Draw_Grad_Alpha_spFF_Body_0(RasterizerNfo& rnfo)
{
    double hfull = (double)rnfo.h;
    byte* s = rnfo.s;
    DWORD* dst = rnfo.dst;
    MOD_GRADIENT mod_grad = rnfo.mod_grad;
    MOD_MOVEVC mod_vc = rnfo.mod_vc;

    int typ = rnfo.typ;
    int h = rnfo.h;
    int w = rnfo.w;
    while(h--)
    {
        for(int wt = 0; wt < w; ++wt)
            pixmix2(&dst[wt], mod_grad.getmixcolor(wt, h, typ), s[wt*2], mod_vc.GetAlphaValue(wt, h));
        s += 2 * rnfo.overlayp;
        dst = (DWORD*)((char *)dst + rnfo.pitch);
    }
}

void Rasterizer::Draw_Grad_Alpha_spFF_noBody_0(RasterizerNfo& rnfo)
{
    double hfull = (double)rnfo.h;
    byte* src = rnfo.src;
    DWORD* dst = rnfo.dst;
    MOD_GRADIENT mod_grad = rnfo.mod_grad;
    MOD_MOVEVC mod_vc = rnfo.mod_vc;

    int typ = rnfo.typ;
    int h = rnfo.h;
    int w = rnfo.w;
    while(h--)
    {
        for(int wt = 0; wt < w; ++wt)
            pixmix2(&dst[wt], mod_grad.getmixcolor(wt, h, typ), safe_subtract(src[wt*2+1], src[wt*2]), mod_vc.GetAlphaValue(wt, h));
        src += 2 * rnfo.overlayp;
        dst = (DWORD*)((char *)dst + rnfo.pitch);
    }
}

void Rasterizer::Draw_Grad_Alpha_sp_Body_0(RasterizerNfo& rnfo)
{
    double hfull = (double)rnfo.h;
    MOD_GRADIENT mod_grad = rnfo.mod_grad;
    MOD_MOVEVC mod_vc = rnfo.mod_vc;

    const int gran = rnfo.primaryWidth;
    byte* s = rnfo.s;
    DWORD* dst = rnfo.dst;

    int h = rnfo.h;
    int w = rnfo.w;

    while(h--)
    {
        for(int wt = 0; wt < gran; ++wt)
            pixmix2(&dst[wt], mod_grad.getmixcolor(wt, h, 0), s[wt*2], mod_vc.GetAlphaValue(wt, h));
        for(int wt = gran; wt < w; ++wt)
            pixmix2(&dst[wt], mod_grad.getmixcolor(wt, h, 1), s[wt*2], mod_vc.GetAlphaValue(wt, h));
        s += 2 * rnfo.overlayp;
        dst = (DWORD*)((char *)dst + rnfo.pitch);
    }
}

void Rasterizer::Draw_Grad_Alpha_sp_noBody_0(RasterizerNfo& rnfo)
{
    double hfull = (double)rnfo.h;
    MOD_GRADIENT mod_grad = rnfo.mod_grad;
    MOD_MOVEVC mod_vc = rnfo.mod_vc;

    const int gran = rnfo.primaryWidth;
    byte* src = rnfo.src;
    DWORD* dst = rnfo.dst;

    int h = rnfo.h;
    int w = rnfo.w;

    while(h--)
    {
        for(int wt = 0; wt < gran; ++wt)
            pixmix2(&dst[wt], mod_grad.getmixcolor(wt, h, 0), safe_subtract(src[wt*2+1], src[wt*2]), mod_vc.GetAlphaValue(wt, h));
        for(int wt = gran; wt < w; ++wt)
            pixmix2(&dst[wt], mod_grad.getmixcolor(wt, h, 1), safe_subtract(src[wt*2+1], src[wt*2]), mod_vc.GetAlphaValue(wt, h));
        src += 2 * rnfo.overlayp;
        dst = (DWORD*)((char *)dst + rnfo.pitch);
    }
}

// == SSE2 func ==
void Rasterizer::Draw_Grad_noAlpha_spFF_Body_sse2(RasterizerNfo& rnfo)
{
    double hfull = (double)rnfo.h;
    MOD_GRADIENT mod_grad = rnfo.mod_grad;
    int typ = rnfo.typ;

    byte* s = rnfo.s;
    DWORD* dst = rnfo.dst;

    int h = rnfo.h;
    int w = rnfo.w;
    while(h--)
    {
        for(int wt = 0; wt < w; ++wt)
            pixmix_sse2(&dst[wt], mod_grad.getmixcolor(wt, h, typ), s[wt*2]);
        s += 2 * rnfo.overlayp;
        dst = (DWORD*)((char *)dst + rnfo.pitch);
    }
}

void Rasterizer::Draw_Grad_noAlpha_spFF_noBody_sse2(RasterizerNfo& rnfo)
{
    double hfull = (double)rnfo.h;
    MOD_GRADIENT mod_grad = rnfo.mod_grad;
    int typ = rnfo.typ;

    byte* src = rnfo.src;
    DWORD* dst = rnfo.dst;

    int h = rnfo.h;
    int w = rnfo.w;
    while(h--)
    {
        for(int wt = 0; wt < w; ++wt)
            pixmix_sse2(&dst[wt], mod_grad.getmixcolor(wt, h, typ), safe_subtract_sse2(src[wt*2+1], src[wt*2]));
        src += 2 * rnfo.overlayp;

        dst = (DWORD*)((char *)dst + rnfo.pitch);
    }
}

void Rasterizer::Draw_Grad_noAlpha_sp_Body_sse2(RasterizerNfo& rnfo)
{
    double hfull = (double)rnfo.h;
    MOD_GRADIENT mod_grad = rnfo.mod_grad;

    byte* s = rnfo.s;
    DWORD* dst = rnfo.dst;

    int h = rnfo.h;
    int w = rnfo.w;
    const int gran = rnfo.primaryWidth;
    while(h--)
    {
        for(int wt = 0; wt < gran; ++wt)
            pixmix_sse2(&dst[wt], mod_grad.getmixcolor(wt, h, 0), s[wt*2]);
        for(int wt = gran; wt < w; ++wt)
            pixmix_sse2(&dst[wt], mod_grad.getmixcolor(wt, h, 1), s[wt*2]);
        s += 2 * rnfo.overlayp;
        dst = (DWORD*)((char *)dst + rnfo.pitch);
    }
}

void Rasterizer::Draw_Grad_noAlpha_sp_noBody_sse2(RasterizerNfo& rnfo)
{
    double hfull = (double)rnfo.h;
    MOD_GRADIENT mod_grad = rnfo.mod_grad;

    byte* src = rnfo.src;
    DWORD* dst = rnfo.dst;

    int h = rnfo.h;
    int w = rnfo.w;
    const int gran = rnfo.primaryWidth;
    while(h--)
    {
        for(int wt = 0; wt < gran; ++wt)
            pixmix_sse2(&dst[wt], mod_grad.getmixcolor(wt, h, 0), safe_subtract_sse2(src[wt*2+1], src[wt*2]));
        for(int wt = gran; wt < w; ++wt)
            pixmix_sse2(&dst[wt], mod_grad.getmixcolor(wt, h, 1), safe_subtract_sse2(src[wt*2+1], src[wt*2]));
        src += 2 * rnfo.overlayp;
        dst = (DWORD*)((char *)dst + rnfo.pitch);
    }
}

void Rasterizer::Draw_Grad_Alpha_spFF_Body_sse2(RasterizerNfo& rnfo)
//(int w, int h, int overlayp, int typ, MOD_GRADIENT& mod_grad, int pitch, DWORD* dst, const byte* s, MOD_MOVEVC& mod_vc)
{
    double hfull = (double)rnfo.h;
    byte* s = rnfo.s;
    DWORD* dst = rnfo.dst;
    MOD_GRADIENT mod_grad = rnfo.mod_grad;
    MOD_MOVEVC mod_vc = rnfo.mod_vc;

    int typ = rnfo.typ;
    int h = rnfo.h;
    int w = rnfo.w;
    while(h--)
    {
        for(int wt = 0; wt < w; ++wt)
            pixmix2_sse2(&dst[wt], mod_grad.getmixcolor(wt, h, typ), s[wt*2], mod_vc.GetAlphaValue(wt, h));
        s += 2 * rnfo.overlayp;
        dst = (DWORD*)((char *)dst + rnfo.pitch);
    }
}

void Rasterizer::Draw_Grad_Alpha_spFF_noBody_sse2(RasterizerNfo& rnfo)
//(int w, int h, int overlayp, int typ, MOD_GRADIENT& mod_grad, int pitch, DWORD* dst, const byte* src, MOD_MOVEVC& mod_vc)
{
    double hfull = (double)rnfo.h;
    byte* src = rnfo.src;
    DWORD* dst = rnfo.dst;
    MOD_GRADIENT mod_grad = rnfo.mod_grad;
    MOD_MOVEVC mod_vc = rnfo.mod_vc;

    int typ = rnfo.typ;
    int h = rnfo.h;
    int w = rnfo.w;
    while(h--)
    {
        for(int wt = 0; wt < w; ++wt)
            pixmix2_sse2(&dst[wt], mod_grad.getmixcolor(wt, h, typ), safe_subtract_sse2(src[wt*2+1], src[wt*2]), mod_vc.GetAlphaValue(wt, h));
        src += 2 * rnfo.overlayp;
        dst = (DWORD*)((char *)dst + rnfo.pitch);
    }
}

void Rasterizer::Draw_Grad_Alpha_sp_Body_sse2(RasterizerNfo& rnfo)
{
    double hfull = (double)rnfo.h;
    MOD_GRADIENT mod_grad = rnfo.mod_grad;
    MOD_MOVEVC mod_vc = rnfo.mod_vc;

    byte* s = rnfo.s;
    DWORD* dst = rnfo.dst;

    int h = rnfo.h;
    int w = rnfo.w;
    const int gran = rnfo.primaryWidth;
    while(h--)
    {
        for(int wt = 0; wt < gran; ++wt)
            pixmix2_sse2(&dst[wt], mod_grad.getmixcolor(wt, h, 0), s[wt*2], mod_vc.GetAlphaValue(wt, h));
        for(int wt = gran; wt < w; ++wt)
            pixmix2_sse2(&dst[wt], mod_grad.getmixcolor(wt, h, 1), s[wt*2], mod_vc.GetAlphaValue(wt, h));
        s += 2 * rnfo.overlayp;
        dst = (DWORD*)((char *)dst + rnfo.pitch);
    }
}

void Rasterizer::Draw_Grad_Alpha_sp_noBody_sse2(RasterizerNfo& rnfo)
{
    double hfull = (double)rnfo.h;
    MOD_GRADIENT mod_grad = rnfo.mod_grad;
    MOD_MOVEVC mod_vc = rnfo.mod_vc;

    byte* src = rnfo.src;
    DWORD* dst = rnfo.dst;

    int h = rnfo.h;
    int w = rnfo.w;
    const int gran = rnfo.primaryWidth;
    while(h--)
    {
        for(int wt = 0; wt < gran; ++wt)
            pixmix2_sse2(&dst[wt], mod_grad.getmixcolor(wt, h, 0), safe_subtract_sse2(src[wt*2+1], src[wt*2]), mod_vc.GetAlphaValue(wt, h));
        for(int wt = gran; wt < w; ++wt)
            pixmix2_sse2(&dst[wt], mod_grad.getmixcolor(wt, h, 1), safe_subtract_sse2(src[wt*2+1], src[wt*2]), mod_vc.GetAlphaValue(wt, h));
        src += 2 * rnfo.overlayp;
        dst = (DWORD*)((char *)dst + rnfo.pitch);
    }
}
#endif
// Render a subpicture onto a surface.
// spd is the surface to render on.
// clipRect is a rectangular clip region to render inside.
// pAlphaMask is an alpha clipping mask.
// xsub and ysub ???
// switchpts seems to be an array of fill colours interlaced with coordinates.
//    switchpts[i*2] contains a colour and switchpts[i*2+1] contains the coordinate to use that colour from
// fBody tells whether to render the body of the subs.
// fBorder tells whether to render the border of the subs.
#ifdef _VSMOD // patch m004. gradient colors
CRect Rasterizer::Draw(SubPicDesc& spd, CRect& clipRect, byte* pAlphaMask, int xsub, int ysub,
                       const DWORD* switchpts, bool fBody, bool fBorder, int typ, MOD_GRADIENT& mod_grad, MOD_MOVEVC& mod_vc)
#else
CRect Rasterizer::Draw(SubPicDesc& spd, CRect& clipRect, byte* pAlphaMask, int xsub, int ysub,
                       const DWORD* switchpts, bool fBody, bool fBorder)
#endif
{
    CRect bbox(0, 0, 0, 0);

    if(!switchpts || !fBody && !fBorder) return(bbox);

    // Limit drawn area to intersection of rendering surface and rectangular clip area
    CRect r(0, 0, spd.w, spd.h);
    r &= clipRect;

    // Remember that all subtitle coordinates are specified in 1/8 pixels
    // (x+4)>>3 rounds to nearest whole pixel.
    // ??? What is xsub, ysub, mOffsetX and mOffsetY ?
    int x = (xsub + mOffsetX + 4) >> 3;
    int y = (ysub + mOffsetY + 4) >> 3;
    int w = mOverlayWidth;
    int h = mOverlayHeight;
    int xo = 0, yo = 0;

    int yBeforeClip = y;

    // Again, limiting?
    if(x < r.left)
    {
        xo = r.left - x;
        w -= r.left - x;
        x = r.left;
    }
    if(y < r.top)
    {
        yo = r.top - y;
        h -= r.top - y;
        y = r.top;
    }
    if(x + w > r.right) w = r.right - x;
    if(y + h > r.bottom) h = r.bottom - y;

    // Check if there's actually anything to render
    if(w <= 0 || h <= 0) return(bbox);

    bbox.SetRect(x, y, x + w, y + h);
    bbox &= CRect(0, 0, spd.w, spd.h);

    // CPUID from VDub
    bool fSSE2 = !!(g_cpuid.m_flags & CCpuID::sse2);

#ifdef _VSMOD // patch m006. moveable vector clip
    mod_vc.hfull = h;
    mod_vc.curpos = CPoint(x, y);
    mod_vc.alphamask = pAlphaMask;
#endif

    // fill rasterize info
    RasterizerNfo rnfo;
    // Grab the first colour
    rnfo.color = switchpts[0];
    // How would this differ from src?
    rnfo.dst = (DWORD*)((char *)spd.bits + (spd.pitch * y)) + x;
    rnfo.sw = switchpts;

    rnfo.w = w;
    rnfo.h = h;
    // Convert the inclusive divider to a width within the clipped span.
    // Subtract in signed coordinates when the sweep is still left of the clip.
    rnfo.primaryWidth = switchpts[1] == 0xFFFFFFFF ? w
        : min(w, max(0, static_cast<int>(switchpts[3]) + 1 - xo));
    rnfo.overlayp = mOverlayWidth;
    rnfo.pitch = spd.pitch;
    rnfo.spdw = spd.w;
    // The alpha bitmap of the subtitles?
    rnfo.src = mpOverlayBuffer + 2 * (mOverlayWidth * yo + xo);
    // s points to what the "body" to use is
    // If we're rendering body fill and border, src+1 points to the array of
    // widened regions which contain both border and fill in one.
    rnfo.s = fBorder ? (rnfo.src + 1) : rnfo.src;
#ifdef _VSMOD // patch m006. moveable vector clip
    rnfo.mod_vc = mod_vc;
    rnfo.mod_grad = mod_grad;
    // The switch colors already follow the sweep direction. Reorder the
    // corresponding paint sources on this draw's copy, never on the word.
    if(typ == 0 && mod_grad.reverseKaraoke)
    {
        std::swap(rnfo.mod_grad.mode[0], rnfo.mod_grad.mode[1]);
        std::swap(rnfo.mod_grad.color[0], rnfo.mod_grad.color[1]);
        std::swap(rnfo.mod_grad.alpha[0], rnfo.mod_grad.alpha[1]);
        std::swap(rnfo.mod_grad.b_images[0], rnfo.mod_grad.b_images[1]);
    }
    // Opacity belongs to this draw, independent of when the PNG was loaded.
    rnfo.mod_grad.solid[typ] = switchpts[0];
    if(typ == 0) rnfo.mod_grad.solid[1] = switchpts[2];
    rnfo.mod_grad.width = mOverlayWidth;
    rnfo.mod_grad.height = mOverlayHeight;
    rnfo.mod_grad.xoffset = xo;
    rnfo.mod_grad.yoffset = yo;
    rnfo.typ = typ;
    rnfo.mod_grad.clipDiff = clipRect.bottom < yBeforeClip + mOverlayHeight ? yBeforeClip + mOverlayHeight - clipRect.bottom : 0;
#else
    // The complex "vector clip mask" I think.
    rnfo.am = pAlphaMask + spd.w * y + x;
#endif
    // Every remaining line in the bitmap to be rendered...
    // Basic case of no complex clipping mask
#ifdef _VSMOD // patch m004. gradient colors
    if (
        ((typ == 0) && ((mod_grad.mode[0] == 0) && (mod_grad.mode[1] == 0)))
        || ((typ != 0) && (mod_grad.mode[typ] == 0))
        )
        // No gradient
    {
#endif
        if (!pAlphaMask)
        {
            // If the first colour switching coordinate is at "infinite" we're
            // never switching and can use some simpler code.
            // ??? Is this optimisation really worth the extra readability issues it adds?
            if (switchpts[1] == 0xFFFFFFFF)
            {
                // fBody is true if we're rendering a fill or a shadow.
                if (fBody)
                {
                    if (fSSE2)
                    {
                        Draw_noAlpha_spFF_Body_sse2(rnfo);
                    }
                    else
                    {
                        Draw_noAlpha_spFF_Body_0(rnfo);
                    }
                }
                // Not painting body, ie. painting border without fill in it
                else
                {
                    if (fSSE2)
                    {
                        Draw_noAlpha_spFF_noBody_sse2(rnfo);
                    }
                    else
                    {
                        Draw_noAlpha_spFF_noBody_0(rnfo);
                    }
                }
            }
            // not (switchpts[1] == 0xFFFFFFFF)
            else
            {
                // switchpts plays an important rule here
                //const long *sw = switchpts;

                if (fBody)
                {
                    if (fSSE2)
                    {
                        Draw_noAlpha_sp_Body_sse2(rnfo);
                    }
                    else
                    {
                        Draw_noAlpha_sp_Body_0(rnfo);
                    }
                }
                // Not body
                else
                {
                    if (fSSE2)
                    {
                        Draw_noAlpha_sp_noBody_sse2(rnfo);
                    }
                    else
                    {
                        Draw_noAlpha_sp_noBody_0(rnfo);
                    }
                }
            }
        }
        // Here we *do* have an alpha mask
        else
        {
            if (switchpts[1] == 0xFFFFFFFF)
            {
                if (fBody)
                {
                    if (fSSE2)
                    {
                        Draw_Alpha_spFF_Body_sse2(rnfo);
                    }
                    else
                    {
                        Draw_Alpha_spFF_Body_0(rnfo);
                    }
                }
                else
                {
                    if (fSSE2)
                    {
                        Draw_Alpha_spFF_noBody_sse2(rnfo);
                    }
                    else
                    {
                        Draw_Alpha_spFF_noBody_0(rnfo);
                    }
                }
            }
            else
            {
                //const long *sw = switchpts;

                if (fBody)
                {
                    if (fSSE2)
                    {
                        Draw_Alpha_sp_Body_sse2(rnfo);
                    }
                    else
                    {
                        Draw_Alpha_sp_Body_0(rnfo);
                    }
                }
                else
                {
                    if (fSSE2)
                    {
                        Draw_Alpha_sp_noBody_sse2(rnfo);
                    }
                    else
                    {
                        Draw_Alpha_sp_noBody_0(rnfo);
                    }
                }
            }
        }
#ifdef _VSMOD // patch m004. gradient colors
    }
    else
    {
        if(!pAlphaMask)
        {
            // If the first colour switching coordinate is at "infinite" we're
            // never switching and can use some simpler code.
            // ??? Is this optimisation really worth the extra readability issues it adds?
            if(switchpts[1] == 0xFFFFFFFF)
            {
                // fBody is true if we're rendering a fill or a shadow.
                if(fBody)
                {
                    if(fSSE2)
                    {
                        Draw_Grad_noAlpha_spFF_Body_sse2(rnfo);
                    }
                    else
                    {
                        Draw_Grad_noAlpha_spFF_Body_0(rnfo);
                    }
                }
                // Not painting body, ie. painting border without fill in it
                else
                {
                    if(fSSE2)
                    {
                        Draw_Grad_noAlpha_spFF_noBody_sse2(rnfo);
                    }
                    else
                    {
                        Draw_Grad_noAlpha_spFF_noBody_0(rnfo);
                    }
                }
            }
            // not (switchpts[1] == 0xFFFFFFFF)
            else
            {
                // switchpts plays an important rule here
                //const long *sw = switchpts;

                if(fBody)
                {
                    if(fSSE2)
                    {
                        Draw_Grad_noAlpha_sp_Body_sse2(rnfo);
                    }
                    else
                    {
                        Draw_Grad_noAlpha_sp_Body_0(rnfo);
                    }
                }
                // Not body
                else
                {
                    if(fSSE2)
                    {
                        Draw_Grad_noAlpha_sp_noBody_sse2(rnfo);
                    }
                    else
                    {
                        Draw_Grad_noAlpha_sp_noBody_0(rnfo);
                    }
                }
            }
        }
        // Here we *do* have an alpha mask
        else
        {
            if(switchpts[1] == 0xFFFFFFFF)
            {
                if(fBody)
                {
                    if(fSSE2)
                    {
                        Draw_Grad_Alpha_spFF_Body_sse2(rnfo);
                    }
                    else
                    {
                        Draw_Grad_Alpha_spFF_Body_0(rnfo);
                    }
                }
                else
                {
                    if(fSSE2)
                    {
                        Draw_Grad_Alpha_spFF_noBody_sse2(rnfo);
                    }
                    else
                    {
                        Draw_Grad_Alpha_spFF_noBody_0(rnfo);
                    }
                }
            }
            else
            {
                //const long *sw = switchpts;

                if(fBody)
                {
                    if(fSSE2)
                    {
                        Draw_Grad_Alpha_sp_Body_sse2(rnfo);
                    }
                    else
                    {
                        Draw_Grad_Alpha_sp_Body_0(rnfo);
                    }
                }
                else
                {
                    if(fSSE2)
                    {
                        Draw_Grad_Alpha_sp_noBody_sse2(rnfo);
                    }
                    else
                    {
                        Draw_Grad_Alpha_sp_noBody_0(rnfo);
                    }
                }
            }
        }
    }

// patch m010. png background
//if(typ==0) rnfo.mod_grad.b_images[1].freeImage();
//rnfo.mod_grad.b_images[typ].freeImage();
#endif
    // Remember to EMMS!
    // Rendering fails in funny ways if we don't do this.

#ifndef _M_X64
    _mm_empty();
#endif

    return bbox;
}


#if 0
void Rasterizer::FillSolidRect(SubPicDesc& spd, int x, int y, int nWidth, int nHeight, DWORD lColor)
{
    bool fSSE2 = !!(g_cpuid.m_flags & CCpuID::sse2);

    // Warning : lColor is AARRGGBB (same format as DirectX D3DCOLOR_ARGB)
    for(int wy = y; wy < y + nHeight; wy++)
    {
        DWORD* dst = (DWORD*)((BYTE*)spd.bits + spd.pitch * wy) + x;

        memsetd(dst, lColor, nWidth * 4);
    }
}
#else
void Rasterizer::FillSolidRect(SubPicDesc& spd, int x, int y, int nWidth, int nHeight, DWORD lColor)
{
    bool fSSE2 = !!(g_cpuid.m_flags & CCpuID::sse2);

    for(int wy = y; wy < y + nHeight; wy++)
    {
        DWORD* dst = (DWORD*)((BYTE*)spd.bits + spd.pitch * wy) + x;

        if(fSSE2)
            for(int wt = 0; wt < nWidth; ++wt)
                pixmix_sse2(&dst[wt], lColor, 0x40);	// 0x40 because >> 6 in pixmix (to preserve tranparency)
        else
            for(int wt = 0; wt < nWidth; ++wt)
                pixmix(&dst[wt], lColor, 0x40);
    }
}
#endif

#ifdef _VSMOD // patch m006. moveable vector clip
MOD_MOVEVC::MOD_MOVEVC()
{
    clear();
}

void MOD_MOVEVC::clear()
{
    size = CSize(0, 0);
    pos = CPoint(0, 0);
    curpos = CPoint(0, 0);
    hfull = 0;
    alphamask = NULL;
    isInverse = false;
}

byte MOD_MOVEVC::GetAlphaValue(int column, int rowsRemaining) const
{
    // Drawing loops decrement h before sampling. Translate the current pixel
    // back into the full source mask, including its first row and column.
    const int x = curpos.x + column - pos.x;
    const int y = curpos.y + (hfull - 1 - rowsRemaining) - pos.y;
    if(x < 0 || x >= size.cx || y < 0 || y >= size.cy)
        return isInverse ? 0x40 : 0;

    return alphamask[size_t(y) * size.cx + x];
}
#endif

RasterizerNfo::RasterizerNfo()
{
    /*
    w = 0;
    h = 0;
    spdw = 0;
    overlayp = 0;
    typ = 0;
    pitch = 0;
    color = 0;

    primaryWidth = 0;

    sw = NULL;
    s = NULL;
    src = NULL;
    dst = NULL;

    #ifdef _VSMOD
    mod_grad.clear();
    mod_vc.clear();
    #else
    am = NULL;
    #endif
    */
}
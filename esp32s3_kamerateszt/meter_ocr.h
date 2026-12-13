#pragma once
#include <stdint.h>
#include <stddef.h>

namespace meter_ocr {
struct Rect { int x, y, w, h; };
struct Match { char digit; int score; int margin; };
constexpr int cols = 16;
constexpr int rows = 24;
constexpr uint16_t glyphs[10][rows] = {
    {0x07e0, 0x0ff8, 0x1ff8, 0x3ffc, 0x7e7e, 0x7c3e, 0x7c1e, 0x781f, 0xf81f, 0xf81f, 0xf81f, 0xf81f, 0xf81f, 0xf81f, 0xf81f, 0xf81f, 0x781f, 0x7c1e, 0x7c3e, 0x7e7e, 0x3ffc, 0x1ff8, 0x0ff8, 0x07e0},
    {0x07f8, 0x07ff, 0x07ff, 0x07ff, 0x07ff, 0x07e1, 0x07e0, 0x07e0, 0x07e0, 0x07e0, 0x07e0, 0x07e0, 0x07e0, 0x07e0, 0x07e0, 0x07e0, 0x07e0, 0x07e0, 0x07e0, 0x07e0, 0xffff, 0xffff, 0xffff, 0xffff},
    {0x07f8, 0x1fff, 0x3fff, 0x7fff, 0x7f0f, 0xfe03, 0xfc00, 0xfc00, 0xfc00, 0x7c00, 0x7e00, 0x3f00, 0x1f80, 0x0fc0, 0x07e0, 0x07f0, 0x01f8, 0x00fc, 0x00fe, 0x003f, 0xffff, 0xffff, 0xffff, 0xffff},
    {0x07f8, 0x1ffe, 0x3ffe, 0x7ffe, 0x7f06, 0x7c00, 0x7c00, 0x7c00, 0x7e00, 0x3ff8, 0x1ff8, 0x1ff8, 0x3ff8, 0x7ff8, 0x7e00, 0xfc00, 0xfc00, 0xfc00, 0xfc00, 0x7e07, 0x7fff, 0x3fff, 0x1fff, 0x03fc},
    {0x1f00, 0x1f80, 0x1f80, 0x1fc0, 0x1fc0, 0x1ee0, 0x1ef0, 0x1e70, 0x1e78, 0x1e38, 0x1e3c, 0x1e1c, 0x1e0e, 0x1e0e, 0x1e07, 0xffff, 0xffff, 0xffff, 0xffff, 0x1e00, 0x1e00, 0x1e00, 0x1e00, 0x1e00},
    {0x3ffe, 0x3ffe, 0x3ffe, 0x3ffe, 0x3ffe, 0x001e, 0x001e, 0x001e, 0x0ffe, 0x1ffe, 0x3ffe, 0x7ffe, 0x7f06, 0xfc00, 0xfc00, 0xfc00, 0xfc00, 0xfc00, 0x7e03, 0x7f1f, 0x7fff, 0x3fff, 0x1fff, 0x03f8},
    {0x1fc0, 0x7ff0, 0x7ff8, 0x7ffc, 0x60fc, 0x007e, 0x003e, 0x003e, 0x071f, 0x3fff, 0x3fff, 0x7fff, 0x7e7f, 0xfc3f, 0xf83f, 0xf83f, 0xf83e, 0xf83e, 0xf83e, 0x7c7e, 0x7ffc, 0x3ff8, 0x1ff0, 0x07c0},
    {0xffff, 0xffff, 0xffff, 0xffff, 0x7fff, 0x7c00, 0x7e00, 0x3e00, 0x3e00, 0x1f00, 0x1f00, 0x1f80, 0x0f80, 0x0fc0, 0x07c0, 0x07c0, 0x03e0, 0x03e0, 0x03f0, 0x01f0, 0x01f0, 0x01f8, 0x00f8, 0x00f8},
    {0x0ff0, 0x1ff8, 0x7ffc, 0x7ffe, 0x7c3e, 0xfc3e, 0xf83e, 0x783e, 0x7c3e, 0x3ffc, 0x1ff8, 0x1ff8, 0x3ffc, 0x7e7e, 0xfc3e, 0xf81f, 0xf81f, 0xf81f, 0xf81f, 0xfc3f, 0x7ffe, 0x7ffe, 0x3ff8, 0x0ff0},
    {0x03e0, 0x0ff8, 0x1ffc, 0x3ffe, 0x7e3e, 0x7c3f, 0x7c1f, 0xfc1f, 0xfc1f, 0xfc1f, 0xfc3f, 0xfe7e, 0xfffe, 0xfffc, 0xfff8, 0xf8e0, 0x7800, 0x7c00, 0x7c00, 0x3f06, 0x3ffe, 0x1ffe, 0x0ffe, 0x03f8},
};
constexpr int glyphAspect[] = {79, 71, 71, 72, 84, 74, 76, 75, 75, 76};

// RGB bytes may be in either RGB or BGR order. Only intensity is used.
inline uint8_t gray(const uint8_t* rgb, int stride, int x, int y) {
    const uint8_t* p = rgb + (size_t(y)*stride+x)*3;
    return (unsigned(p[0])+p[1]+p[2])/3;
}

inline Match classify(const uint8_t* rgb, int stride, Rect cell, bool mirror) {
    const int trim = cell.w / 12;
    cell.x += trim;
    cell.w -= 2 * trim;
    unsigned hist[256]{};
    unsigned sum = 0;
    for (int y=0;y<cell.h;++y) {
        for (int x=0;x<cell.w;++x) {
            const unsigned v=gray(rgb,stride,cell.x+x,cell.y+y);
            ++hist[v];
            sum+=v;
        }
    }

    const unsigned area=cell.w*cell.h;
    unsigned dark=0, darkSum=0;
    float merit=0;
    unsigned threshold=0;
    for (unsigned i=0;i<255;++i) {
        dark+=hist[i];
        darkSum+=i*hist[i];
        if (!dark || dark==area) continue;
        const float delta=float(darkSum)/dark - float(sum-darkSum)/(area-dark);
        const float score=float(dark)*(area-dark)*delta*delta;
        if (score>merit) {
            merit=score;
            threshold=i;
        }
    }

    int left=cell.w, top=cell.h, right=-1, bottom=-1;
    unsigned ink=0, inkSum=0;
    for (int y=0;y<cell.h;++y) {
        for (int x=0;x<cell.w;++x) {
            const unsigned v=gray(rgb,stride,cell.x+x,cell.y+y);
            if (v>threshold) continue;
            if (x<left) left=x;
            if (x>right) right=x;
            if (y<top) top=y;
            if (y>bottom) bottom=y;
            ++ink;
            inkSum+=v;
        }
    }
    const int w=right-left+1, h=bottom-top+1;
    if (w<2 || h<5 || h*3<cell.h || ink*16<area || ink*4>area*3 ||
        (sum-inkSum)/(area-ink) < inkSum/ink + 20) return {'?',0,0};

    uint16_t observed[rows]{};
    int total=0;
    for (int y=0;y<rows;++y) {
        for (int x=0;x<cols;++x) {
            const int dx=(2*x+1)*w/(2*cols);
            const int px=mirror ? right-dx : left+dx;
            const int py=top+(2*y+1)*h/(2*rows);
            if (gray(rgb,stride,cell.x+px,cell.y+py)<=threshold) {
                observed[y]|=uint16_t(1)<<x;
                ++total;
            }
        }
    }
    int best=-100, second=-100, winner=0;
    for (int digit=0;digit<10;++digit) {
        int overlap=0, expected=0;
        for (int row=0;row<rows;++row) {
            overlap+=__builtin_popcount(observed[row]&glyphs[digit][row]);
            expected+=__builtin_popcount(glyphs[digit][row]);
        }
        const int aspectDelta=w*100/h-glyphAspect[digit];
        const int score=200*overlap/(total+expected) -
                        (aspectDelta<0 ? -aspectDelta : aspectDelta)/3;
        if (score>best) {
            second=best;
            best=score;
            winner=digit;
        } else if (score>second) {
            second=score;
        }
    }
    const int margin=best-second;
    return {best>=66 && margin>=4 ? char('0'+winner) : '?', best, margin};
}

inline bool read(const uint8_t* rgb, int stride, Rect roi, bool mirror, Match (&digits)[5]) {
    bool allCertain=true;
    for (int i=0;i<5;++i) {
        const int cell=mirror ? 4-i : i;
        const int start=cell*roi.w/5;
        const int end=(cell+1)*roi.w/5;
        digits[i]=classify(rgb,stride,{roi.x+start,roi.y,end-start,roi.h},mirror);
        allCertain &= digits[i].digit!='?';
    }
    return allCertain;
}
}

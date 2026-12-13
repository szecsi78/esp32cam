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

    if (merit == 0) return {'?',0,0};
    constexpr int maxGridW=40, maxGridH=40;
    const int gw=cell.w<maxGridW ? cell.w : maxGridW;
    const int gh=cell.h<maxGridH ? cell.h : maxGridH;
    uint8_t mask[maxGridW*maxGridH]{};
    for (int y=0;y<gh;++y) {
        for (int x=0;x<gw;++x) {
            const int px=cell.x+(2*x+1)*cell.w/(2*gw);
            const int py=cell.y+(2*y+1)*cell.h/(2*gh);
            mask[y*gw+x]=gray(rgb,stride,px,py)<=threshold;
        }
    }

    // Remove long strokes close to a cell edge before isolating the glyph.
    for (int x=0;x<gw;++x) {
        if (x>=gw/3 && x<gw-gw/3) continue;
        int count=0;
        for (int y=0;y<gh;++y) count+=mask[y*gw+x];
        if (count*5>=gh*4)
            for (int y=0;y<gh;++y) mask[y*gw+x]=0;
    }
    for (int y=0;y<gh;++y) {
        if (y>=gh/5 && y<gh-gh/5) continue;
        int count=0;
        for (int x=0;x<gw;++x) count+=mask[y*gw+x];
        if (count*5>=gw*4)
            for (int x=0;x<gw;++x) mask[y*gw+x]=0;
    }

    uint16_t queue[maxGridW*maxGridH];
    uint16_t observed[rows]{};
    int total=0, w=0, h=0, bestComponent=0;
    for (int seed=0;seed<gw*gh;++seed) {
        if (mask[seed]!=1) continue;
        int left=gw, top=gh, right=-1, bottom=-1, count=1;
        queue[0]=seed;
        mask[seed]=2;
        for (int i=0;i<count;++i) {
            const int x=queue[i]%gw, y=queue[i]/gw;
            if (x<left) left=x;
            if (x>right) right=x;
            if (y<top) top=y;
            if (y>bottom) bottom=y;
            for (int dy=-1;dy<=1;++dy) {
                for (int dx=-1;dx<=1;++dx) {
                    const int nx=x+dx, ny=y+dy;
                    if (nx<0 || nx>=gw || ny<0 || ny>=gh) continue;
                    const int next=ny*gw+nx;
                    if (mask[next]!=1) continue;
                    mask[next]=2;
                    queue[count++]=next;
                }
            }
        }
        const int bw=right-left+1, bh=bottom-top+1;
        const int offset=left+right+1-gw;
        const int centerDistance=offset<0 ? -offset : offset;
        const int score=count*(gw-centerDistance);
        if (bw>=2 && bh>=5 && bh*3>=gh && bw*5>=gw && centerDistance*2<=gw &&
            !(top==0 && bottom==gh-1) && !(left==0 && right==gw-1) &&
            count*25>=gw*gh && count*4<gw*gh*3 && score>bestComponent) {
            bestComponent=score;
            w=bw;
            h=bh;
            total=0;
            for (int y=0;y<rows;++y) {
                observed[y]=0;
                for (int x=0;x<cols;++x) {
                    const int dx=(2*x+1)*w/(2*cols);
                    const int px=mirror ? right-dx : left+dx;
                    const int py=top+(2*y+1)*h/(2*rows);
                    if (mask[py*gw+px]==2) {
                        observed[y]|=uint16_t(1)<<x;
                        ++total;
                    }
                }
            }
        }
        for (int i=0;i<count;++i) mask[queue[i]]=3;
    }
    if (!bestComponent || !total) return {'?',0,0};
    int best=-100, second=-100, winner=0;
    for (int digit=0;digit<10;++digit) {
        int overlap=0, expected=0;
        for (int row=0;row<rows;++row) {
            overlap+=__builtin_popcount(observed[row]&glyphs[digit][row]);
            expected+=__builtin_popcount(glyphs[digit][row]);
        }
        const int aspectDelta=w*cell.w*gh*100/(h*cell.h*gw)-glyphAspect[digit];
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

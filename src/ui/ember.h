#pragma once
#include <X11/Xlib.h>
#include <algorithm>
#include <cstdio>
#include <cstring>

namespace ember {
constexpr const char* background = "#15131c";
constexpr const char* surface = "#211d29";
constexpr const char* raised = "#302735";
constexpr const char* border = "#80708b";
constexpr const char* text = "#f4edf2";
constexpr const char* muted = "#b9aebb";
constexpr const char* wine = "#722f37";
constexpr const char* fire = "#eea0ad";

inline unsigned long color(Display* d, const char* value) {
    XColor c{};
    if (XParseColor(d, DefaultColormap(d, DefaultScreen(d)), value, &c) &&
        XAllocColor(d, DefaultColormap(d, DefaultScreen(d)), &c)) return c.pixel;
    return BlackPixel(d, DefaultScreen(d));
}
inline void rounded(Display* d, Drawable dst, GC gc, int x, int y,
                    int w, int h, int radius, unsigned long fill) {
    if (w <= 0 || h <= 0) return;
    int r = std::clamp(radius, 0, std::min(w, h) / 2);
    XSetForeground(d, gc, fill);
    if (!r) { XFillRectangle(d, dst, gc, x, y, w, h); return; }
    XFillRectangle(d, dst, gc, x + r, y, w - 2*r, h);
    XFillRectangle(d, dst, gc, x, y + r, w, h - 2*r);
    XFillArc(d, dst, gc, x, y, 2*r, 2*r, 0, 360*64);
    XFillArc(d, dst, gc, x + w - 2*r, y, 2*r, 2*r, 0, 360*64);
    XFillArc(d, dst, gc, x, y + h - 2*r, 2*r, 2*r, 0, 360*64);
    XFillArc(d, dst, gc, x + w - 2*r, y + h - 2*r, 2*r, 2*r, 0, 360*64);
}
inline bool singleByteTextFont(const XFontStruct* f) {
    // XDrawString and XTextWidth consume one byte per glyph, never JIS/Unicode
    // two-byte core fonts. A wildcard encoding can silently select one at 16px.
    return f && f->min_byte1 == 0 && f->max_byte1 == 0 &&
           f->min_char_or_byte2 <= 32 && f->max_char_or_byte2 >= 126;
}
inline XFontStruct* textFont(Display* d, const char* pattern) {
    XFontStruct* f = XLoadQueryFont(d, pattern);
    if (f && !singleByteTextFont(f)) { XFreeFont(d,f); return nullptr; }
    return f;
}
inline XFontStruct* font(Display* d, int size = 13, bool bold = false) {
    size = std::clamp(size, 10, 20);
    char pattern[128];
    const char* weight = bold ? "bold" : "medium";
    std::snprintf(pattern, sizeof pattern,
        "-*-helvetica-%s-r-normal--%d-*-*-*-*-*-iso8859-1", weight, size);
    XFontStruct* f = textFont(d, pattern);
    if (!f) {
        std::snprintf(pattern, sizeof pattern,
            "-misc-fixed-%s-r-normal--%d-*-*-*-*-*-iso8859-1", weight, size);
        f = textFont(d, pattern);
    }
    if (!f && bold) {
        std::snprintf(pattern, sizeof pattern,
            "-misc-fixed-medium-r-normal--%d-*-*-*-*-*-iso8859-1", size);
        f = textFont(d, pattern);
    }
    if (!f) f = textFont(d, "fixed");
    return f;
}
// Layout metrics derived from the loaded font instead of fixed pixel constants,
// so rows, controls and padding follow the user's font size.
constexpr int kFontMin = 10;
constexpr int kFontMax = 20;
struct Metrics {
    int textHeight;     // ascent + descent of one text line
    int gap;            // vertical breathing room around a text line
    int rowHeight;      // one selectable text row
    int controlHeight;  // buttons, steppers, toggles, swatches
    int pad;            // inner padding
};
inline int textHeight(const XFontStruct* f) {
    return f ? f->ascent + f->descent : 15;
}
inline Metrics metricsForHeight(int th) {
    const int gap = std::max(4, th / 3);
    const int row = th + 2 * gap;
    return {th, gap, row, th + 2 * gap, std::max(8, th / 2)};
}
inline Metrics metricsFor(const XFontStruct* f) { return metricsForHeight(textHeight(f)); }
// Vertical baseline that centres one text line inside [top, top+height).
inline int baselineIn(int top, int height, const XFontStruct* f) {
    const int th = textHeight(f);
    const int ascent = f ? f->ascent : 11;
    return top + std::max(0, (height - th) / 2) + ascent;
}
// Geometric icons, not font glyphs: the same visual vocabulary on every surface.
inline void icon(Display* d, Drawable dst, GC gc, int kind, int x, int y,
                 unsigned long foreground) {
    XSetForeground(d, gc, foreground);
    XSetLineAttributes(d, gc, 2, LineSolid, CapRound, JoinRound);
    if (kind == 8) { // shield / segurança (fora do % 8 para não mexer nos índices antigos)
        XPoint shield[] = {{short(x+8),short(y)},{short(x+15),short(y+3)},{short(x+14),short(y+9)},
                           {short(x+8),short(y+16)},{short(x+2),short(y+9)},{short(x+1),short(y+3)},
                           {short(x+8),short(y)}};
        XDrawLines(d,dst,gc,shield,7,CoordModeOrigin);
        XDrawLine(d,dst,gc,x+5,y+8,x+7,y+10);
        XDrawLine(d,dst,gc,x+7,y+10,x+11,y+5);
        XSetLineAttributes(d, gc, 0, LineSolid, CapButt, JoinMiter);
        return;
    }
    switch (kind % 8) {
        case 0: // terminal
            XDrawRectangle(d,dst,gc,x,y,16,13);
            XDrawLine(d,dst,gc,x+3,y+4,x+6,y+7);
            XDrawLine(d,dst,gc,x+6,y+7,x+3,y+10);
            XDrawLine(d,dst,gc,x+9,y+10,x+13,y+10); break;
        case 1: // globe / personalization
            XDrawArc(d,dst,gc,x,y,16,16,0,360*64);
            XDrawArc(d,dst,gc,x+5,y,6,16,0,360*64);
            XDrawLine(d,dst,gc,x,y+8,x+16,y+8); break;
        case 2: // folder / desktop
            XDrawRectangle(d,dst,gc,x,y+4,16,11);
            XDrawLine(d,dst,gc,x,y+4,x,y+1);
            XDrawLine(d,dst,gc,x,y+1,x+6,y+1);
            XDrawLine(d,dst,gc,x+6,y+1,x+9,y+4); break;
        case 3: // document
            XDrawRectangle(d,dst,gc,x+2,y,12,16);
            for(int i=0;i<3;++i) {
                XDrawLine(d,dst,gc,x+5,y+5+i*4,x+11,y+5+i*4);
            }
            break;
        case 4: // graph / taskbar
            XDrawLine(d,dst,gc,x,y+15,x+16,y+15);
            XDrawLine(d,dst,gc,x+3,y+11,x+3,y+15);
            XDrawLine(d,dst,gc,x+8,y+5,x+8,y+15);
            XDrawLine(d,dst,gc,x+13,y+1,x+13,y+15); break;
        case 5: // settings
            XDrawArc(d,dst,gc,x+2,y+2,12,12,0,360*64);
            XDrawArc(d,dst,gc,x+6,y+6,4,4,0,360*64);
            XDrawLine(d,dst,gc,x+8,y,x+8,y+3);
            XDrawLine(d,dst,gc,x+8,y+13,x+8,y+16);
            XDrawLine(d,dst,gc,x,y+8,x+3,y+8);
            XDrawLine(d,dst,gc,x+13,y+8,x+16,y+8); break;
        case 6: // window
            XDrawRectangle(d,dst,gc,x,y,16,15);
            XDrawLine(d,dst,gc,x,y+5,x+16,y+5); break;
        default: // power
            XDrawArc(d,dst,gc,x+1,y+2,14,14,135*64,270*64);
            XDrawLine(d,dst,gc,x+8,y,x+8,y+8); break;
    }
    XSetLineAttributes(d, gc, 0, LineSolid, CapButt, JoinMiter);
}
inline void mark(Display* d, Drawable dst, GC gc, int x, int y,
                 unsigned long foreground) {
    XSetForeground(d,gc,foreground);
    XSetLineAttributes(d,gc,3,LineSolid,CapRound,JoinRound);
    XDrawLine(d,dst,gc,x,y+16,x,y);
    XDrawLine(d,dst,gc,x,y,x+12,y+16);
    XDrawLine(d,dst,gc,x+12,y+16,x+12,y);
    XSetLineAttributes(d,gc,0,LineSolid,CapButt,JoinMiter);
}
} // namespace ember

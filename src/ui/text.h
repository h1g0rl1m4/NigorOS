// text.h — texto do NigorOS: Xft (suave, UTF-8) com recuo automático para as
// fontes bitmap do X (ember::font). A interface nunca fica sem texto: se o Xft
// ou a fonte faltarem, ou com NIGOR_TEXT=bitmap, desenha-se como antes.
//
// Todas as cadeias são UTF-8. A cor é o foreground atual do GC, por isso
// substitui XDrawString sem mudar a ordem das chamadas.
#pragma once
#include "appearance.h"

#include <X11/Xlib.h>
#include <X11/Xft/Xft.h>

#include "ember.h"

#include <cstdio>
#include <cstdlib>
#include <string>

namespace nigor_text {

struct Font {
    XFontStruct* core = nullptr;
    XftFont* xft = nullptr;
    int ascent = 11, descent = 4;
    explicit operator bool() const { return core || xft; }
    int height() const { return ascent + descent; }
};

// Visual e colormap onde o texto Xft é desenhado. Por omissão os do ecrã; um
// programa com superfícies de vidro (glass.h, 32 bits) indica os seus com target().
struct Target { Visual* visual = nullptr; Colormap cmap = None; };
inline Target& target() { static Target t; return t; }
inline void target(Visual* v, Colormap c) { target() = {v, c}; }

inline Font open(Display* d, int px, bool bold = false) {
    Font f;
    px = std::clamp(px, ember::kFontMin, ember::kFontMax);
    const char* mode = std::getenv("NIGOR_TEXT");
    if (!(mode && !std::strcmp(mode, "bitmap"))) {
        char pattern[64];
        std::snprintf(pattern, sizeof pattern, "%s:pixelsize=%d%s", nigor_appearance::interfaceFamily, px, bold ? ":bold" : "");
        f.xft = XftFontOpenName(d, DefaultScreen(d), pattern);
    }
    if (f.xft) {
        f.ascent = f.xft->ascent;
        f.descent = f.xft->descent;
    } else if ((f.core = ember::font(d, px, bold))) {
        f.ascent = f.core->ascent;
        f.descent = f.core->descent;
    }
    return f;
}
inline void close(Display* d, Font& f) {
    if (f.xft) XftFontClose(d, f.xft);
    if (f.core) XFreeFont(d, f.core);
    f = Font{};
}

// Passo em bytes do carácter UTF-8 que começa em s[i] (1 se a sequência for inválida).
inline size_t step(const std::string& s, size_t i) {
    const unsigned char c = (unsigned char)s[i];
    size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
    if (i + n > s.size()) return 1;
    for (size_t k = 1; k < n; ++k)
        if (((unsigned char)s[i + k] & 0xC0) != 0x80) return 1;
    return n;
}
// UTF-8 -> Latin-1 para as fontes bitmap de 1 byte; fora do Latin-1 sai '?'.
inline std::string latin1(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size();) {
        const size_t n = step(s, i);
        const unsigned char c = (unsigned char)s[i];
        if (n == 1) out += c < 0x80 ? (char)c : '?';
        else if (n == 2 && (c & 0x1F) <= 3) out += (char)(((c & 0x1F) << 6) | ((unsigned char)s[i + 1] & 0x3F));
        else out += '?';
        i += n;
    }
    return out;
}

// Nomes de janela antigos (WM_NAME) podem vir em Latin-1: se a cadeia não for
// UTF-8 válido, converte-se, para o Xft nunca receber bytes soltos.
inline std::string utf8(const std::string& s) {
    bool valid = true;
    for (size_t i = 0; i < s.size() && valid; i += step(s, i))
        valid = (unsigned char)s[i] < 0x80 || step(s, i) > 1;
    if (valid) return s;
    std::string out;
    for (unsigned char c : s) {
        if (c < 0x80) out += (char)c;
        else { out += (char)(0xC0 | (c >> 6)); out += (char)(0x80 | (c & 0x3F)); }
    }
    return out;
}

inline int width(Display* d, const Font& f, const std::string& raw) {
    const std::string s = utf8(raw);
    if (f.xft) {
        XGlyphInfo e{};
        XftTextExtentsUtf8(d, f.xft, (const FcChar8*)s.data(), (int)s.size(), &e);
        return e.xOff;
    }
    const std::string l = latin1(s);
    return f.core ? XTextWidth(f.core, l.c_str(), (int)l.size()) : (int)l.size() * 6;
}

inline void draw(Display* d, Drawable dst, GC gc, const Font& f, int x, int baseline,
                 const std::string& raw) {
    if (raw.empty()) return;
    const std::string s = utf8(raw);
    if (f.xft) {
        XGCValues v{};
        XGetGCValues(d, gc, GCForeground, &v);
        Visual* vis = target().visual ? target().visual : DefaultVisual(d, DefaultScreen(d));
        Colormap cm = target().visual ? target().cmap : DefaultColormap(d, DefaultScreen(d));
        // Em TrueColor o píxel já contém as componentes; as máscaras dizem onde.
        auto channel = [&](unsigned long mask) -> unsigned short {
            if (!mask) return 0;
            int shift = 0;
            while (!((mask >> shift) & 1)) ++shift;
            const unsigned long max = mask >> shift;
            return (unsigned short)(((v.foreground & mask) >> shift) * 65535UL / max);
        };
        XftColor c{};
        c.pixel = v.foreground;
        c.color = {channel(vis->red_mask), channel(vis->green_mask), channel(vis->blue_mask), 0xFFFF};
        if (XftDraw* xd = XftDrawCreate(d, dst, vis, cm)) {
            XftDrawStringUtf8(xd, &c, f.xft, x, baseline, (const FcChar8*)s.data(), (int)s.size());
            XftDrawDestroy(xd);
        }
        return;
    }
    if (!f.core) return;
    const std::string l = latin1(s);
    XSetFont(d, gc, f.core->fid);
    XDrawString(d, dst, gc, x, baseline, l.c_str(), (int)l.size());
}

// Encurta por caracteres inteiros (nunca a meio de uma sequência UTF-8) até
// caber em maxW, acrescentando "..." quando corta.
inline std::string fit(Display* d, const Font& f, std::string s, int maxW) {
    if (width(d, f, s) <= maxW) return s;
    while (!s.empty()) {
        size_t last = 0;
        for (size_t i = 0; i < s.size(); i += step(s, i)) last = i;
        s.erase(last);
        if (width(d, f, s + "...") <= maxW) return s + "...";
    }
    return s;
}

inline ember::Metrics metrics(const Font& f) { return ember::metricsForHeight(f.height()); }
// Linha de base que centra uma linha de texto dentro de [top, top+height).
inline int baseline(int top, int height, const Font& f) {
    return top + std::max(0, (height - f.height()) / 2) + f.ascent;
}

}  // namespace nigor_text

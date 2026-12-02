// glass.h — material de vidro do NigorOS (Clear, Frosted, Adaptive, Solid).
//
// Vidro real, não imitação: a superfície é uma janela ARGB de 32 bits pintada
// com o tom da laca a um alfa < 1, e o compositor (picom) desfoca o que está
// por trás quando a janela tem _NIGOR_GLASS = 2 (regra em etc/nigor/picom.conf).
// Sem compositor, com o perfil «desempenho», no tema de alto contraste ou no
// material «solid», a superfície é a de sempre: visual por omissão e opaca.
//
// O alfa nunca é um número escolhido a olho: é o menor que mantém o texto e o
// texto secundário a >= 4.5:1 (WCAG AA) sobre todos os fundos considerados —
// qualquer fundo (preto a branco) para Clear/Frosted, ou as cores medidas do
// papel de parede por baixo da superfície para Adaptive.
#pragma once

#include "appearance.h"

#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace nigor_glass {

enum class Material { Liquid, Frosted, Clear, Adaptive, Solid };
enum class Profile { Premium, Balanced, Performance };

// Valores de [appearance] material / graphics. Desconhecido = o valor por omissão.
inline Material material(const std::string& v) {
    return v == "clear" ? Material::Clear : v == "adaptive" ? Material::Adaptive
         : v == "solid" ? Material::Solid : v == "frosted" ? Material::Frosted : Material::Liquid;
}
inline Profile profile(const std::string& v) {
    return v == "equilibrado" ? Profile::Balanced : v == "desempenho" ? Profile::Performance
         : Profile::Premium;
}

// ---- cor (sRGB codificado, 0..1) ----
struct Rgb { double r = 0, g = 0, b = 0; };
inline Rgb rgb(const char* hex) {
    unsigned v = 0;
    if (hex && hex[0] == '#') std::sscanf(hex + 1, "%6x", &v);
    return {((v >> 16) & 0xff) / 255.0, ((v >> 8) & 0xff) / 255.0, (v & 0xff) / 255.0};
}
inline double luminance(const Rgb& c) {
    auto lin = [](double x) { return x <= 0.03928 ? x / 12.92 : std::pow((x + 0.055) / 1.055, 2.4); };
    return 0.2126 * lin(c.r) + 0.7152 * lin(c.g) + 0.0722 * lin(c.b);
}
inline double contrast(const Rgb& a, const Rgb& b) {
    const double x = luminance(a), y = luminance(b);
    return (std::max(x, y) + 0.05) / (std::min(x, y) + 0.05);
}
// O picom e o XRender misturam os valores codificados (sem linearizar): o
// cálculo segue o que de facto chega ao ecrã.
inline Rgb over(const Rgb& top, double alpha, const Rgb& bottom) {
    return {top.r * alpha + bottom.r * (1 - alpha), top.g * alpha + bottom.g * (1 - alpha),
            top.b * alpha + bottom.b * (1 - alpha)};
}
// Fundo desconhecido: de preto a branco em 17 degraus de cinzento.
inline std::vector<Rgb> anyBackground() {
    std::vector<Rgb> out;
    for (int i = 0; i <= 16; ++i) out.push_back({i / 16.0, i / 16.0, i / 16.0});
    return out;
}
// Menor alfa (passo 0.01) que mantém todos os textos >= ratio sobre todos os fundos.
inline double minAlpha(const Rgb& tint, const std::vector<Rgb>& texts,
                       const std::vector<Rgb>& backgrounds, double ratio = 4.5) {
    for (int step = 0; step <= 100; ++step) {
        const double a = step / 100.0;
        bool ok = true;
        for (const Rgb& bg : backgrounds) {
            const Rgb seen = over(tint, a, bg);
            for (const Rgb& t : texts) ok = ok && contrast(t, seen) >= ratio;
            if (!ok) break;
        }
        if (ok) return a;
    }
    return 1.0;
}

inline Rgb mix(const Rgb& a, const Rgb& b, double k) { return over(b, k, a); }   // k=0 -> a, k=1 -> b
inline std::string hex(const Rgb& c) {
    char out[8];
    std::snprintf(out, sizeof out, "#%02X%02X%02X", (int)std::lround(c.r * 255), (int)std::lround(c.g * 255),
                  (int)std::lround(c.b * 255));
    return out;
}

struct Spec {
    double alpha = 1.0;  // 1 = opaco (superfície clássica)
    bool blur = false;   // pede desfoque ao compositor
    std::string dim;     // texto secundário legível neste vidro (vazio = o textDim do tema)
};
// Texto secundário sobre vidro: o textDim do tema, aproximado do texto principal
// só o necessário para continuar >= ratio sobre todos os fundos com este alfa.
inline std::string legibleDim(const nigor_appearance::Tokens& t, double alpha,
                              const std::vector<Rgb>& backgrounds, double ratio = 4.5) {
    for (int step = 0; step <= 20; ++step) {
        const Rgb d = mix(rgb(t.textDim), rgb(t.text), step / 20.0);
        if (minAlpha(rgb(t.bg), {d}, backgrounds, ratio) <= alpha + 1e-9) return hex(d);
    }
    return t.text;
}
// Material + perfil -> alfa e desfoque. `behind` são as cores por trás da
// superfície (só o Adaptive as usa; vazio = qualquer fundo).
inline Spec spec(Material m, Profile p, const nigor_appearance::Tokens& t,
                 const std::vector<Rgb>& behind = {}) {
    // Liquid pinta o próprio vidro (liquid.h): para o compositor é opaco.
    if (p == Profile::Performance || m == Material::Solid || m == Material::Liquid) return {};
    // O alfa segue o texto principal; o secundário ajusta a cor (legibleDim) em vez
    // de tornar o vidro opaco.
    const bool measured = m == Material::Adaptive && !behind.empty();
    const std::vector<Rgb>& bgs = measured ? behind : anyBackground();
    double a = minAlpha(rgb(t.bg), {rgb(t.text)}, bgs);
    // Frosted: mais denso que o mínimo legível — o desfoque mostra cor, não forma.
    if (m == Material::Frosted) a = std::max(a, 0.75);
    // Adaptive sobre um fundo muito favorável podia chegar a 0: a superfície tem de se ler como superfície.
    if (m == Material::Adaptive) a = std::max(a, 0.35);
    // Equilibrado: sem desfoque, por isso quase opaco (o que está por trás veria-se nítido).
    if (p == Profile::Balanced) a = std::max(a, 0.94);
    return {a, p != Profile::Balanced && a < 1.0, legibleDim(t, a, bgs)};
}

// ---- X ----
inline bool compositor(Display* d, int scr) {
    char name[32];
    std::snprintf(name, sizeof name, "_NET_WM_CM_S%d", scr);
    return XGetSelectionOwner(d, XInternAtom(d, name, False)) != None;
}

struct Surface {
    Visual* visual = nullptr;
    Colormap cmap = None;
    int depth = 24;
    bool argb = false;
    double alpha = 1.0;
    bool blur = false;
    bool liquid = false;   // Liquid Glass: o programa refrata o fundo (liquid.h)
    bool animate = false;  // perfil premium: animações e luz que segue o ponteiro
    std::string dim;   // texto secundário legível (vazio = textDim do tema)
    // Píxel para esta superfície; em ARGB, pré-multiplicado com o alfa dado.
    unsigned long pixel(Display* d, const char* hex, double a = 1.0) const {
        if (!argb) {
            XColor c{};
            if (hex && XParseColor(d, cmap, hex, &c) && XAllocColor(d, cmap, &c)) return c.pixel;
            return BlackPixel(d, DefaultScreen(d));
        }
        const Rgb c = rgb(hex);
        auto ch = [&](double v) { return (unsigned long)std::lround(v * a * 255.0); };
        return (ch(1.0) << 24) | (ch(c.r) << 16) | (ch(c.g) << 8) | ch(c.b);
    }
};

// Cores do papel de parede (_XROOTPMAP_ID) num retângulo do ecrã, amostradas
// numa grelha de no máximo 32x8. Vazio se não houver papel de parede legível.
inline std::vector<Rgb> wallpaperUnder(Display* d, int scr, int x, int y, int w, int h) {
    std::vector<Rgb> out;
    Atom type = None; int format = 0; unsigned long n = 0, left = 0; unsigned char* data = nullptr;
    const Atom prop = XInternAtom(d, "_XROOTPMAP_ID", True);
    if (prop == None || XGetWindowProperty(d, RootWindow(d, scr), prop, 0, 1, False, XA_PIXMAP, &type,
                                           &format, &n, &left, &data) != Success || !data) return out;
    const Pixmap pm = n ? *reinterpret_cast<Pixmap*>(data) : None;
    XFree(data);
    if (pm == None || w <= 0 || h <= 0) return out;
    Window root; int px, py; unsigned pw, ph, bw, depth;
    if (!XGetGeometry(d, pm, &root, &px, &py, &pw, &ph, &bw, &depth)) return out;
    x = std::clamp(x, 0, (int)pw - 1); y = std::clamp(y, 0, (int)ph - 1);
    w = std::min(w, (int)pw - x); h = std::min(h, (int)ph - y);
    XImage* img = XGetImage(d, pm, x, y, (unsigned)w, (unsigned)h, AllPlanes, ZPixmap);
    if (!img) return out;
    Visual* v = DefaultVisual(d, scr);
    auto chan = [](unsigned long p, unsigned long mask) {
        int s = 0; while (mask && !((mask >> s) & 1)) ++s;
        return mask ? (double)((p & mask) >> s) / (double)(mask >> s) : 0.0;
    };
    const int sx = std::max(1, w / 32), sy = std::max(1, h / 8);
    for (int j = 0; j < h; j += sy)
        for (int i = 0; i < w; i += sx) {
            const unsigned long p = XGetPixel(img, i, j);
            out.push_back({chan(p, v->red_mask), chan(p, v->green_mask), chan(p, v->blue_mask)});
        }
    XDestroyImage(img);
    return out;
}

// Superfície para uma janela que vai ocupar (x, y, w, h) no ecrã.
inline Surface surface(Display* d, int scr, int x = 0, int y = 0, int w = 0, int h = 0) {
    using namespace nigor_appearance;
    Surface s;
    s.visual = DefaultVisual(d, scr);
    s.cmap = DefaultColormap(d, scr);
    s.depth = DefaultDepth(d, scr);
    const Tokens& t = tokens(light());   // light() também decide o alto contraste
    if (highContrast()) return s;
    const Material m = material(setting("appearance", "material"));
    const Profile prof = profile(setting("appearance", "graphics"));
    const bool composited = compositor(d, scr);
    if (m == Material::Liquid && prof != Profile::Performance) {
        // Vidro líquido: o programa lê o fundo e refrata-o (liquid.h), por isso
        // funciona sem compositor; com compositor, ARGB só pelos cantos suaves.
        s.liquid = true;
        s.animate = prof == Profile::Premium && nigor_appearance::motion() != nigor_appearance::Motion::Off;
        XVisualInfo vi{};
        if (composited && XMatchVisualInfo(d, scr, 32, TrueColor, &vi)) {
            s.visual = vi.visual; s.depth = 32; s.argb = true;
            s.cmap = XCreateColormap(d, RootWindow(d, scr), vi.visual, AllocNone);
        }
        return s;
    }
    if (!composited) return s;
    const std::vector<Rgb> behind = m == Material::Adaptive ? wallpaperUnder(d, scr, x, y, w, h) : std::vector<Rgb>{};
    const Spec sp = spec(m, prof, t, behind);
    XVisualInfo vi{};
    if (sp.alpha >= 1.0 || !XMatchVisualInfo(d, scr, 32, TrueColor, &vi)) return s;
    s.visual = vi.visual;
    s.depth = 32;
    s.cmap = XCreateColormap(d, RootWindow(d, scr), vi.visual, AllocNone);
    s.argb = true;
    s.alpha = sp.alpha;
    s.blur = sp.blur;
    s.dim = sp.dim;
    return s;
}

// Rebordo especular do vidro: 1 px de luz no topo e um degradê que se apaga em
// `h` px, composto sobre o tom (`tint` a s.alpha). Só em ARGB; desenha por cima
// do fundo já pintado, por isso vai antes do conteúdo.
inline void rim(Display* d, Drawable dst, GC gc, const Surface& s, const char* tint,
                int x, int y, int w, int h, double peak = 0.28) {
    if (!s.argb || w <= 0 || h <= 0) return;
    const Rgb base = rgb(tint), white{1, 1, 1};
    for (int i = 0; i < h; ++i) {
        const double k = i == 0 ? peak : peak * 0.45 * (1.0 - (double)i / h);
        // branco a k sobre o tom a alfa: alfa final e cor (não pré-multiplicada)
        const double outA = k + s.alpha * (1 - k);
        const Rgb c = mix(base, white, k / outA);
        XSetForeground(d, gc, s.pixel(d, hex(c).c_str(), outA));
        XFillRectangle(d, dst, gc, x, y + i, (unsigned)w, 1);
    }
}

// Atributos obrigatórios de uma janela com esta superfície (visual próprio
// exige colormap e border_pixel explícitos, senão BadMatch).
inline unsigned long attributes(const Surface& s, XSetWindowAttributes& a, unsigned long mask) {
    a.colormap = s.cmap;
    a.border_pixel = 0;
    if (s.argb && !(mask & CWBackPixel)) a.background_pixel = 0;   // transparente até à 1.ª pintura
    return mask | CWColormap | CWBorderPixel | (s.argb ? CWBackPixel : 0);
}
inline Window create(Display* d, Window parent, int x, int y, int w, int h, const Surface& s,
                     XSetWindowAttributes& a, unsigned long mask) {
    mask = attributes(s, a, mask);
    return XCreateWindow(d, parent, x, y, (unsigned)std::max(1, w), (unsigned)std::max(1, h), 0, s.depth,
                         InputOutput, s.visual, mask, &a);
}
// Marca a janela para o compositor: 2 = vidro desfocado, 1 = só translúcido, 0 = sólido.
inline void mark(Display* d, Window w, const Surface& s) {
    const unsigned long v = s.liquid ? 3 : !s.argb ? 0 : s.blur ? 2 : 1;
    XChangeProperty(d, w, XInternAtom(d, "_NIGOR_GLASS", False), XA_CARDINAL, 32, PropModeReplace,
                    reinterpret_cast<const unsigned char*>(&v), 1);
}

}  // namespace nigor_glass

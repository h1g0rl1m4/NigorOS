// liquid.h — Liquid Glass do NigorOS: refração real do que está por trás.
//
// Não é transparência: a superfície lê os píxeis que tem por trás (o papel de
// parede, ou o ecrã antes de abrir), desfoca-os, satura-os e pinta-os como uma
// lâmina de vidro com rebordo curvo:
//   - perfil do rebordo: squircle convexo h(x) = (1 - (1-x)^4)^(1/4), x de 0 (aresta) a 1;
//   - refração: um raio vertical entra pela superfície com inclinação h'(x) e dobra
//     pela lei de Snell (n = 1.5); o desvio lateral é espessura * tan(θ1 - θ2),
//     sempre para dentro (um rebordo convexo mantém os raios dentro do vidro);
//   - franja cromática: vermelho e azul refratam com ±chroma da distância;
//   - luz especular no rebordo virada para a luz (e um reflexo mais fraco do
//     lado oposto), mais um brilho que segue o ponteiro;
//   - tom: o menor alfa do tom que mantém o texto a >= 4.5:1 sobre o fundo
//     desfocado que lá está de facto (glass.h, minAlpha).
// Referências da técnica: kube.io (Liquid Glass in the browser), aave.com
// (Building glass for the web). Código próprio; nada copiado.
#pragma once

#include "glass.h"

#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

namespace nigor_liquid {

using nigor_glass::Rgb;

struct Image {   // 0x00RRGGBB, linha a linha
    int w = 0, h = 0;
    std::vector<uint32_t> px;
    uint32_t at(int x, int y) const {
        return px[(size_t)std::clamp(y, 0, h - 1) * (size_t)w + (size_t)std::clamp(x, 0, w - 1)];
    }
};

struct Params {
    double radius = 18;      // raio dos cantos
    double bezel = 20;       // largura do rebordo curvo
    double thickness = 22;   // espessura do vidro (px): quanto o rebordo desvia
    double ior = 1.5;        // índice de refração (vidro)
    double chroma = 0.12;    // franja cromática (fração do desvio)
    double blur = 10;        // raio do desfoque do fundo
    double saturation = 1.45;
    double specular = 0.95;  // intensidade da luz no rebordo
    double lightDeg = -60;   // direção da luz (graus; -90 = de cima)
    double inset = 0;        // margem à volta do vidro (a barra flutuante)
    double alphaFloor = 0.25;   // opacidade mínima do tom (o material nunca fica mais fino)
};

// ---- Materiais com nome: o mesmo vidro em todo o sistema ----
// Segue as regras da Apple (HIG «Materials»): vidro só na camada funcional
// (barras, menus, painéis por cima do conteúdo); a camada de conteúdo
// (Definições, explorador, terminal, editor) fica sólida. «Regular» para texto
// abundante (mais opaco); «Clear» para pouco texto sobre conteúdo rico (mais
// fino, com escurecimento quando o fundo é claro — aqui medido, não fixo em 35 %).
enum class Material {
    Clear,         // barra de tarefas, Activity Bar
    Regular,       // menu Iniciar, controlos rápidos, centro de notificações, menus de contexto
    Thick,         // alertas, cartão do ecrã de bloqueio
    Control,       // sliders e toggles no estado ativo
    Notification,  // notificações pequenas
};
inline Params preset(Material m) {
    Params p;
    switch (m) {
        case Material::Clear:
            p.blur = 10; p.saturation = 1.45; p.thickness = 12; p.bezel = 14; p.specular = 0.85; p.alphaFloor = 0.25;
            break;
        case Material::Regular:
            p.blur = 14; p.saturation = 1.35; p.thickness = 22; p.bezel = 20; p.specular = 0.95; p.alphaFloor = 0.55;
            break;
        case Material::Thick:
            p.blur = 18; p.saturation = 1.2; p.thickness = 16; p.bezel = 16; p.specular = 0.7; p.alphaFloor = 0.75;
            break;
        case Material::Control:
            p.blur = 6; p.saturation = 1.5; p.thickness = 8; p.bezel = 8; p.specular = 1.0; p.alphaFloor = 0.40;
            p.radius = 12;
            break;
        case Material::Notification:
            p.blur = 12; p.saturation = 1.35; p.thickness = 14; p.bezel = 14; p.specular = 0.8; p.alphaFloor = 0.60;
            break;
    }
    return p;
}

// ---- puro (testado) ----
inline double profile(double x) {
    x = std::clamp(x, 0.0, 1.0);
    return std::pow(1.0 - std::pow(1.0 - x, 4.0), 0.25);
}
// Inclinação do rebordo em px/px no ponto t (px a partir da aresta, para dentro).
inline double slope(double t, const Params& p) {
    const double x = t / p.bezel, e = 1e-3;
    const double a = std::max(0.0, x - e), b = std::min(1.0, x + e);
    return (profile(b) - profile(a)) / (b - a) * p.thickness / p.bezel;
}
// Desvio lateral (px, para dentro) de um raio vertical a t px da aresta.
inline double shift(double t, const Params& p) {
    if (t >= p.bezel || t < 0) return 0;
    const double th1 = std::atan(slope(std::max(t, 0.25), p));
    const double th2 = std::asin(std::sin(th1) / p.ior);
    return p.thickness * std::tan(th1 - th2);
}
// Distância com sinal a um retângulo de cantos redondos (negativa dentro) e a
// direção para fora (gx, gy) no ponto mais próximo da aresta.
inline double sdf(double x, double y, double w, double h, double r, double& gx, double& gy) {
    const double cx = w / 2, cy = h / 2;
    r = std::min({r, cx, cy});
    const double qx = std::abs(x - cx) - (cx - r), qy = std::abs(y - cy) - (cy - r);
    const double sx = x < cx ? -1 : 1, sy = y < cy ? -1 : 1;
    if (qx > 0 && qy > 0) {
        const double l = std::max(1e-9, std::hypot(qx, qy));
        gx = sx * qx / l; gy = sy * qy / l;
        return l - r;
    }
    if (qx > qy) { gx = sx; gy = 0; return qx - r; }
    gx = 0; gy = sy;
    return qy - r;
}

inline Rgb rgbOf(uint32_t p) {
    return {((p >> 16) & 255) / 255.0, ((p >> 8) & 255) / 255.0, (p & 255) / 255.0};
}
inline uint32_t pack(const Rgb& c) {
    auto q = [](double v) { return (uint32_t)std::lround(std::clamp(v, 0.0, 1.0) * 255.0); };
    return q(c.r) << 16 | q(c.g) << 8 | q(c.b);
}

// Desfoque de caixa separável, 3 passagens (≈ gaussiano). Bordas: repete o píxel.
inline void boxBlur(Image& img, int r) {
    if (r < 1 || img.w < 2 || img.h < 2) return;
    std::vector<uint32_t> tmp(img.px.size());
    const int rr = std::max(1, (int)std::lround(r / 1.7));   // 3 caixas de raio r/1.7 ≈ gaussiano de raio r
    auto pass = [&](std::vector<uint32_t>& src, std::vector<uint32_t>& dst, bool horizontal) {
        const int n = horizontal ? img.w : img.h, lines = horizontal ? img.h : img.w;
        for (int l = 0; l < lines; ++l) {
            auto idx = [&](int i) {
                i = std::clamp(i, 0, n - 1);
                return horizontal ? (size_t)l * img.w + i : (size_t)i * img.w + l;
            };
            int sr = 0, sg = 0, sb = 0;
            for (int i = -rr; i <= rr; ++i) {
                const uint32_t p = src[idx(i)];
                sr += (p >> 16) & 255; sg += (p >> 8) & 255; sb += p & 255;
            }
            const int k = 2 * rr + 1;
            for (int i = 0; i < n; ++i) {
                dst[idx(i)] = (uint32_t)(sr / k) << 16 | (uint32_t)(sg / k) << 8 | (uint32_t)(sb / k);
                const uint32_t a = src[idx(i + rr + 1)], b = src[idx(i - rr)];
                sr += (int)((a >> 16) & 255) - (int)((b >> 16) & 255);
                sg += (int)((a >> 8) & 255) - (int)((b >> 8) & 255);
                sb += (int)(a & 255) - (int)(b & 255);
            }
        }
    };
    for (int k = 0; k < 3; ++k) { pass(img.px, tmp, true); pass(tmp, img.px, false); }
}
inline void saturate(Image& img, double s) {
    for (uint32_t& p : img.px) {
        Rgb c = rgbOf(p);
        const double l = 0.2126 * c.r + 0.7152 * c.g + 0.0722 * c.b;
        c = {l + (c.r - l) * s, l + (c.g - l) * s, l + (c.b - l) * s};
        p = pack(c);
    }
}

// Uma superfície de vidro líquido de w x h, pronta a pôr no ecrã.
struct Glass {
    int w = 0, h = 0;
    bool argb = false;       // píxeis ARGB pré-multiplicados (cantos suaves) ou 0RGB
    Params p;
    Rgb tint;
    double alpha = 0.5;      // alfa do tom sobre o fundo desfocado (legibilidade medida)
    std::string dim;         // texto secundário legível sobre este vidro
    Image back;              // o que está por trás, desfocado e saturado
    std::vector<uint32_t> out;
    struct Rim { int x, y; float gx, gy, t, cover, shift, edge; };   // shift e edge pré-calculados
    std::vector<Rim> rim;    // píxeis do rebordo (os únicos que a luz e a animação mexem)
    bool ready() const { return w > 0 && (int)out.size() == w * h; }
    uint32_t pixel(int x, int y) const { return out[(size_t)y * w + x]; }
};

inline uint32_t finish(const Glass& g, Rgb c, double cover) {
    if (!g.argb) return pack(c);
    auto q = [&](double v) { return (uint32_t)std::lround(std::clamp(v, 0.0, 1.0) * cover * 255.0); };
    return q(1.0) << 24 | q(c.r) << 16 | q(c.g) << 8 | q(c.b);
}

// Constrói o vidro sobre `behind` (mesmo tamanho). Mede a legibilidade no fundo real.
inline void build(Glass& g, Image behind, const Params& p, const nigor_appearance::Tokens& t, bool argb) {
    g.w = behind.w; g.h = behind.h; g.p = p; g.argb = argb;
    g.tint = nigor_glass::rgb(t.bg);
    // Sem ARGB a margem à volta do vidro mostra o próprio fundo, nítido.
    const Image raw = argb ? Image{} : behind;
    boxBlur(behind, (int)p.blur);
    saturate(behind, p.saturation);
    g.back = std::move(behind);
    // Legibilidade: amostras do fundo desfocado em toda a área (grelha de 24x24 no máximo).
    std::vector<Rgb> samples;
    const int sx = std::max(1, g.w / 24), sy = std::max(1, g.h / 24);
    for (int y = 0; y < g.h; y += sy)
        for (int x = 0; x < g.w; x += sx) samples.push_back(rgbOf(g.back.at(x, y)));
    g.alpha = std::max(p.alphaFloor, nigor_glass::minAlpha(g.tint, {nigor_glass::rgb(t.text)}, samples));
    g.dim = nigor_glass::legibleDim(t, g.alpha, samples);
    g.out.assign((size_t)g.w * g.h, 0);
    g.rim.clear();
    for (int y = 0; y < g.h; ++y)
        for (int x = 0; x < g.w; ++x) {
            double gx, gy;
            const double d = sdf(x + 0.5 - p.inset, y + 0.5 - p.inset, g.w - 2 * p.inset, g.h - 2 * p.inset,
                                 p.radius, gx, gy);
            const double cover = std::clamp(0.5 - d, 0.0, 1.0);
            if (cover <= 0) { if (!argb) g.out[(size_t)y * g.w + x] = raw.at(x, y); continue; }
            if (!argb && cover < 1) {   // aresta suave sem ARGB: mistura com o fundo nítido
                const Rgb glass = nigor_glass::over(g.tint, g.alpha, rgbOf(g.back.at(x, y)));
                g.out[(size_t)y * g.w + x] = pack(nigor_glass::over(glass, cover, rgbOf(raw.at(x, y))));
                continue;
            }
            if (-d < p.bezel)
                g.rim.push_back({x, y, (float)gx, (float)gy, (float)-d, (float)cover, (float)shift(-d, p),
                                 (float)std::pow(1.0 + d / p.bezel, 2.0)});
            else g.out[(size_t)y * g.w + x] =
                     finish(g, nigor_glass::over(g.tint, g.alpha, rgbOf(g.back.at(x, y))), cover);
        }
}

// Pinta o rebordo: refração (força `strength`, 1 = normal), franja, luz fixa e
// o brilho do ponteiro em (px, py) (fora do vidro = sem brilho).
inline void light(Glass& g, double strength = 1.0, double px = -1e9, double py = -1e9) {
    const double lx = std::cos(g.p.lightDeg * M_PI / 180), ly = std::sin(g.p.lightDeg * M_PI / 180);
    for (const Glass::Rim& r : g.rim) {
        const double s = r.shift * strength;
        auto sample = [&](double k) { return g.back.at((int)std::lround(r.x - r.gx * s * k), (int)std::lround(r.y - r.gy * s * k)); };
        const uint32_t mid = sample(1.0);
        const uint32_t red = sample(1.0 + g.p.chroma), blue = sample(1.0 - g.p.chroma);
        Rgb c{((red >> 16) & 255) / 255.0, ((mid >> 8) & 255) / 255.0, (blue & 255) / 255.0};
        c = nigor_glass::over(g.tint, g.alpha, c);
        const double edge = r.edge;   // (1 - t/bezel)^2: mais luz junto à aresta
        const double facing = r.gx * lx + r.gy * ly;
        const double f = std::max(0.0, facing), b = std::max(0.0, -facing);
        double spec = g.p.specular * edge * (f * f * f + 0.35 * b * b * b);
        spec += 0.18 * edge;   // aresta sempre um pouco acesa (Fresnel)
        const double dx = r.x - px, dy = r.y - py;
        const double d2 = dx * dx + dy * dy;
        if (d2 < 280.0 * 280.0) spec += 0.55 * edge * std::exp(-d2 / (2.0 * 70.0 * 70.0));
        spec = std::min(1.0, spec);
        c = {c.r + (1 - c.r) * spec, c.g + (1 - c.g) * spec, c.b + (1 - c.b) * spec};
        g.out[(size_t)r.y * g.w + r.x] = finish(g, c, r.cover);
    }
}

// ---- X ----
// Píxeis de um drawable (TrueColor) para Image.
inline Image grab(Display* d, Drawable src, int x, int y, int w, int h, Visual* v) {
    Image img;
    if (w <= 0 || h <= 0) return img;
    XImage* xi = XGetImage(d, src, x, y, (unsigned)w, (unsigned)h, AllPlanes, ZPixmap);
    if (!xi) return img;
    auto chan = [](unsigned long p, unsigned long m) {
        int s = 0; while (m && !((m >> s) & 1)) ++s;
        return m ? (uint32_t)(((p & m) >> s) * 255 / (m >> s)) : 0u;
    };
    img.w = w; img.h = h; img.px.resize((size_t)w * h);
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i) {
            const unsigned long p = XGetPixel(xi, i, j);
            img.px[(size_t)j * w + i] = chan(p, v->red_mask) << 16 | chan(p, v->green_mask) << 8 | chan(p, v->blue_mask);
        }
    XDestroyImage(xi);
    return img;
}
// O que o ecrã mostra agora em (x, y, w, h) — chamar antes de mapear a própria janela.
// Partes fora do ecrã repetem a aresta.
inline Image screen(Display* d, int scr, int x, int y, int w, int h) {
    const int sw = DisplayWidth(d, scr), sh = DisplayHeight(d, scr);
    const int x0 = std::clamp(x, 0, sw - 1), y0 = std::clamp(y, 0, sh - 1);
    const int x1 = std::clamp(x + w, x0 + 1, sw), y1 = std::clamp(y + h, y0 + 1, sh);
    // Cópia com IncludeInferiors: vêm as janelas por cima do fundo (ensaiado com o picom).
    const Window root = RootWindow(d, scr);
    const Pixmap pm = XCreatePixmap(d, root, (unsigned)(x1 - x0), (unsigned)(y1 - y0), (unsigned)DefaultDepth(d, scr));
    XGCValues gv{};
    gv.subwindow_mode = IncludeInferiors;
    const GC gc = XCreateGC(d, pm, GCSubwindowMode, &gv);
    XCopyArea(d, root, pm, gc, x0, y0, (unsigned)(x1 - x0), (unsigned)(y1 - y0), 0, 0);
    XFreeGC(d, gc);
    const Image part = grab(d, pm, 0, 0, x1 - x0, y1 - y0, DefaultVisual(d, scr));
    XFreePixmap(d, pm);
    if (part.px.empty()) return part;
    Image img; img.w = w; img.h = h; img.px.resize((size_t)w * h);
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i) img.px[(size_t)j * w + i] = part.at(x + i - x0, y + j - y0);
    return img;
}
// O papel de parede (_XROOTPMAP_ID) em (x, y, w, h); vazio se não houver.
inline Image wallpaper(Display* d, int scr, int x, int y, int w, int h) {
    Atom type = None; int format = 0; unsigned long n = 0, left = 0; unsigned char* data = nullptr;
    const Atom prop = XInternAtom(d, "_XROOTPMAP_ID", True);
    if (prop == None || XGetWindowProperty(d, RootWindow(d, scr), prop, 0, 1, False, XA_PIXMAP, &type, &format,
                                           &n, &left, &data) != Success || !data) return {};
    const Pixmap pm = n ? *reinterpret_cast<Pixmap*>(data) : None;
    XFree(data);
    Window root; int px, py; unsigned pw, ph, bw, depth;
    if (pm == None || !XGetGeometry(d, pm, &root, &px, &py, &pw, &ph, &bw, &depth)) return {};
    const int x0 = std::clamp(x, 0, (int)pw - 1), y0 = std::clamp(y, 0, (int)ph - 1);
    const int x1 = std::clamp(x + w, x0 + 1, (int)pw), y1 = std::clamp(y + h, y0 + 1, (int)ph);
    const Image part = grab(d, pm, x0, y0, x1 - x0, y1 - y0, DefaultVisual(d, scr));
    if (part.px.empty()) return part;
    Image img; img.w = w; img.h = h; img.px.resize((size_t)w * h);
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i) img.px[(size_t)j * w + i] = part.at(x + i - x0, y + j - y0);
    return img;
}
// Põe o vidro num drawable da superfície (visual 24 ou 32 bits com máscaras 8-8-8).
inline void put(Display* d, Drawable dst, GC gc, const Glass& g, Visual* v, int depth, int x = 0, int y = 0) {
    if (!g.ready()) return;
    XImage* xi = XCreateImage(d, v, (unsigned)depth, ZPixmap, 0, (char*)g.out.data(), (unsigned)g.w,
                              (unsigned)g.h, 32, 0);
    if (!xi) return;
    xi->byte_order = LSBFirst;   // os píxeis estão na ordem do processador (x86: LSB)
    XPutImage(d, dst, gc, xi, 0, 0, x, y, (unsigned)g.w, (unsigned)g.h);
    xi->data = nullptr;
    XDestroyImage(xi);
}

}  // namespace nigor_liquid

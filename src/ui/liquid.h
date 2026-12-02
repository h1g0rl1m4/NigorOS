// liquid.h — Liquid Glass do NigorOS: o fundo distorcido como por vidro líquido.
//
// Não é transparência: a superfície lê os píxeis que tem por trás (o papel de
// parede, ou o ecrã antes de abrir) e trata-os com a mesma receita do filtro SVG
// «container-glass» do botão Liquid Glass (React/Tailwind) que serve de referência:
//   1. feTurbulence fractalNoise, baseFrequency 0.05, 1 oitava  -> ruído (noise)
//   2. feGaussianBlur σ 2 sobre o ruído                           -> ruído suave
//   3. feDisplacementMap scale 70, canais R (x) e B (y)           -> o fundo «escorre»
//   4. feGaussianBlur σ 4 sobre o resultado                       -> vidro
// e o rebordo é a pilha de sombras interiores (box-shadow inset) do mesmo botão,
// no tema escuro a branco e no claro a preto: fio de 1 px em toda a volta,
// brilho interior de 6 px, crescente forte em baixo-direita e fraco em cima-esquerda,
// mais a sombra exterior (0 2px 6px e 0 0 12px) quando há margem transparente.
// O tom por cima é o menor alfa que mantém o texto a >= 4.5:1 sobre o fundo real
// (glass.h, minAlpha): a receita da web não tem texto por cima; aqui tem.
#pragma once

#include "glass.h"

#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>

#include <algorithm>
#include <chrono>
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
    double bezel = 10;       // largura da faixa do rebordo (onde vivem as sombras interiores)
    double noiseFreq = 0.05; // feTurbulence baseFrequency (ciclos por píxel)
    double noiseFreqY = -1;  // baseFrequency vertical (< 0: igual à horizontal)
    uint32_t seed = 1;       // feTurbulence seed
    double noiseBlur = 2;    // σ do desfoque do ruído
    double noiseScale = 70;  // feDisplacementMap scale (px): desvio máximo = scale / 2
    double blur = 4;         // σ do desfoque final
    double saturation = 1.0; // a receita não satura; fica o botão para quem quiser
    double preBlur = 0;      // σ do desfoque ANTES de deslocar (backdrop-filter: blur)
    double veil = 0;         // véu branco por cima do fundo (rgba(255,255,255,veil))
    bool dock = false;       // rebordo e sombra da receita «dock» (ver rimLight)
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
    Dock,          // barra de tarefas: receita do «GlassDock» (ondas largas, véu branco)
};
// A receita é a do botão (scale 70); onde há muito texto a distorção é menor.
inline Params preset(Material m) {
    Params p;
    switch (m) {
        case Material::Clear:        p.noiseScale = 70; p.alphaFloor = 0.25; break;
        case Material::Regular:      p.noiseScale = 56; p.alphaFloor = 0.55; break;
        case Material::Thick:        p.noiseScale = 40; p.alphaFloor = 0.75; break;
        case Material::Control:      p.noiseScale = 70; p.alphaFloor = 0.40; p.radius = 12; break;
        case Material::Notification: p.noiseScale = 56; p.alphaFloor = 0.60; break;
        // GlassDock: blur(3px) do fundo, feTurbulence 0.001/0.005 seed 17, desfoque σ 3,
        // feDisplacementMap 200 (R, G) e rgba(255,255,255,.25) por cima. O tom escuro só entra
        // se o texto precisar (alphaFloor 0); o feSpecularLighting da receita não chega ao
        // resultado (o deslocamento lê o softMap, não o litImage), por isso não se faz.
        case Material::Dock:
            p.noiseFreq = 0.001; p.noiseFreqY = 0.005; p.seed = 17; p.noiseBlur = 3; p.noiseScale = 200;
            p.preBlur = 3; p.blur = 0; p.veil = 0.10; p.alphaFloor = 0; p.dock = true; p.bezel = 4;   // véu 0,10 (receita: 0,25), a pedido: mais transparente
            break;
    }
    return p;
}

// ---- puro (testado) ----
// Ruído de gradiente (Perlin) em [0, 1], como o fractalNoise do feTurbulence com
// uma oitava: (n + 1) / 2. `seed` separa os canais (R e B são ruídos diferentes).
inline double noise(double x, double y, uint32_t seed) {
    auto hash = [seed](int i, int j) {
        uint32_t h = (uint32_t)i * 374761393u + (uint32_t)j * 668265263u + seed * 2246822519u;
        h = (h ^ (h >> 13)) * 1274126177u;
        return h ^ (h >> 16);
    };
    static const auto dirs = [] {   // 1024 direções: cos e sin calculados uma vez
        std::vector<std::pair<double, double>> v(1024);
        for (int k = 0; k < 1024; ++k) v[(size_t)k] = {std::cos(k * 2 * M_PI / 1024), std::sin(k * 2 * M_PI / 1024)};
        return v;
    }();
    auto grad = [&](int i, int j, double dx, double dy) {
        const auto& g = dirs[hash(i, j) & 1023];
        return g.first * dx + g.second * dy;
    };
    auto fade = [](double t) { return t * t * t * (t * (t * 6 - 15) + 10); };
    const int i = (int)std::floor(x), j = (int)std::floor(y);
    const double fx = x - i, fy = y - j, u = fade(fx), v = fade(fy);
    const double n0 = grad(i, j, fx, fy) + u * (grad(i + 1, j, fx - 1, fy) - grad(i, j, fx, fy));
    const double n1 = grad(i, j + 1, fx, fy - 1) + u * (grad(i + 1, j + 1, fx - 1, fy - 1) - grad(i, j + 1, fx, fy - 1));
    return std::clamp((n0 + v * (n1 - n0)) * 0.7071 + 0.5, 0.0, 1.0);   // ±√½ -> [0, 1]
}
// σ gaussiano -> raio do boxBlur (3 caixas de largura w: σ² = (w² - 1) / 4).
inline int blurRadius(double sigma) { return sigma <= 0 ? 0 : (int)std::lround((std::sqrt(4 * sigma * sigma + 1) - 1) / 2 * 1.7); }
inline double smooth(double a, double b, double x) {
    const double t = std::clamp((x - a) / (b - a), 0.0, 1.0);
    return t * t * (3 - 2 * t);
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
    bool dark = true;        // tema escuro: o rebordo acende a branco; no claro, a preto
    Params p;
    Rgb tint;
    double alpha = 0.5;      // alfa do tom sobre o fundo distorcido (legibilidade medida)
    std::string dim;         // texto secundário legível sobre este vidro
    Image back;              // o que está por trás, distorcido pelo ruído e desfocado
    std::vector<uint32_t> out;
    std::vector<uint32_t> base;   // `out` logo depois de construído: a gota e a luz pintam por cima e repõem
    struct Rim { int x, y; float gx, gy, t, cover; };   // normal para fora e distância à aresta
    std::vector<Rim> rim;    // píxeis do rebordo (os únicos que a luz e a animação mexem)
    bool ready() const { return w > 0 && (int)out.size() == w * h; }
    uint32_t pixel(int x, int y) const { return out[(size_t)y * w + x]; }
};

inline uint32_t finish(const Glass& g, Rgb c, double cover) {
    if (!g.argb) return pack(c);
    auto q = [&](double v) { return (uint32_t)std::lround(std::clamp(v, 0.0, 1.0) * cover * 255.0); };
    return q(1.0) << 24 | q(c.r) << 16 | q(c.g) << 8 | q(c.b);
}

// Passos 1 a 3 do filtro: ruído em R e B, desfocado, e o fundo deslocado por ele
// (feDisplacementMap: P'(x, y) = P(x + scale·(R - ½), y + scale·(B - ½))).
inline Image displace(const Image& src, const Params& p) {
    // O ruído (suave: período de ~20 px) gera-se e desfoca-se a meia resolução — um quarto do
    // custo — e lê-se com interpolação bilinear; o desfoque final σ 4 esconde a diferença.
    const int nw = (src.w + 1) / 2 + 1, nh = (src.h + 1) / 2 + 1;
    Image n{nw, nh, std::vector<uint32_t>((size_t)nw * nh)};
    for (int y = 0; y < nh; ++y)
        for (int x = 0; x < nw; ++x) {
            const double fy = p.noiseFreqY < 0 ? p.noiseFreq : p.noiseFreqY;
            const auto c = [&](uint32_t seed) { return (uint32_t)std::lround(noise(2 * x * p.noiseFreq, 2 * y * fy, seed) * 255); };
            n.px[(size_t)y * nw + x] = c(p.seed) << 16 | c(p.seed + 6);
        }
    boxBlur(n, blurRadius(p.noiseBlur / 2));
    Image out{src.w, src.h, std::vector<uint32_t>(src.px.size())};
    for (int y = 0; y < src.h; ++y)
        for (int x = 0; x < src.w; ++x) {
            const int i = x / 2, j = y / 2;
            const double fx = (x & 1) * 0.5, fy = (y & 1) * 0.5;
            auto chan = [&](int sh) {
                auto v = [&](int a, int b) { return (double)((n.at(a, b) >> sh) & 255); };
                return ((v(i, j) * (1 - fx) + v(i + 1, j) * fx) * (1 - fy) + (v(i, j + 1) * (1 - fx) + v(i + 1, j + 1) * fx) * fy) / 255.0;
            };
            const double dx = p.noiseScale * (chan(16) - 0.5), dy = p.noiseScale * (chan(0) - 0.5);
            out.px[(size_t)y * src.w + x] = src.at((int)std::lround(x + dx), (int)std::lround(y + dy));
        }
    return out;
}

// Constrói o vidro sobre `behind` (mesmo tamanho). Mede a legibilidade no fundo real.
inline void build(Glass& g, Image behind, const Params& p, const nigor_appearance::Tokens& t, bool argb) {
    g.w = behind.w; g.h = behind.h; g.p = p; g.argb = argb;
    g.tint = nigor_glass::rgb(t.bg);
    g.dark = nigor_glass::luminance(g.tint) < 0.4;
    // Sem ARGB a margem à volta do vidro mostra o próprio fundo, nítido (com a sombra exterior).
    const Image raw = argb ? Image{} : behind;
    boxBlur(behind, blurRadius(p.preBlur));
    behind = displace(behind, p);
    boxBlur(behind, blurRadius(p.blur));   // passo 4
    if (p.saturation != 1.0) saturate(behind, p.saturation);
    if (p.veil > 0)
        for (uint32_t& v : behind.px) v = pack(nigor_glass::over({1, 1, 1}, p.veil, rgbOf(v)));
    g.back = std::move(behind);
    // Legibilidade: amostras do fundo tratado em toda a área (grelha de 24x24 no máximo).
    std::vector<Rgb> samples;
    const int sx = std::max(1, g.w / 24), sy = std::max(1, g.h / 24);
    for (int y = 0; y < g.h; y += sy)
        for (int x = 0; x < g.w; x += sx) samples.push_back(rgbOf(g.back.at(x, y)));
    g.alpha = std::max(p.alphaFloor, nigor_glass::minAlpha(g.tint, {nigor_glass::rgb(t.text)}, samples));
    g.dim = nigor_glass::legibleDim(t, g.alpha, samples);
    g.out.assign((size_t)g.w * g.h, 0);
    g.rim.clear();
    const double iw = g.w - 2 * p.inset, ih = g.h - 2 * p.inset;
    for (int y = 0; y < g.h; ++y)
        for (int x = 0; x < g.w; ++x) {
            double gx, gy;
            const double d = sdf(x + 0.5 - p.inset, y + 0.5 - p.inset, iw, ih, p.radius, gx, gy);
            const double cover = std::clamp(0.5 - d, 0.0, 1.0);
            if (cover <= 0) {
                // Sombra exterior: 0 0 12px rgba(0,0,0,.15) e 0 2px 6px rgba(0,0,0,.08).
                double ox, oy;
                const double below = sdf(x + 0.5 - p.inset, y + 0.5 - p.inset - 2, iw, ih, p.radius, ox, oy);
                double sh = std::min(1.0, 0.15 * (1 - smooth(0, 12, d)) + 0.08 * (1 - smooth(0, 6, std::max(0.0, below))));
                if (p.dock) {   // 0 6px 6px rgba(0,0,0,.2) e 0 0 20px rgba(0,0,0,.1)
                    double ox6, oy6;
                    const double low = sdf(x + 0.5 - p.inset, y + 0.5 - p.inset - 6, iw, ih, p.radius, ox6, oy6);
                    sh = std::min(1.0, 0.10 * (1 - smooth(0, 20, d)) + 0.20 * (1 - smooth(0, 6, std::max(0.0, low))));
                }
                if (argb) g.out[(size_t)y * g.w + x] = (uint32_t)std::lround(sh * 255) << 24;   // preto pré-multiplicado
                else g.out[(size_t)y * g.w + x] = pack(nigor_glass::over({0, 0, 0}, sh, rgbOf(raw.at(x, y))));
                continue;
            }
            if (!argb && cover < 1) {   // aresta suave sem ARGB: mistura com o fundo nítido
                const Rgb glass = nigor_glass::over(g.tint, g.alpha, rgbOf(g.back.at(x, y)));
                g.out[(size_t)y * g.w + x] = pack(nigor_glass::over(glass, cover, rgbOf(raw.at(x, y))));
                continue;
            }
            if (-d < p.bezel) g.rim.push_back({x, y, (float)gx, (float)gy, (float)-d, (float)cover});
            else g.out[(size_t)y * g.w + x] = finish(g, nigor_glass::over(g.tint, g.alpha, rgbOf(g.back.at(x, y))), cover);
        }
    g.base = g.out;
}

// Quanto acende o rebordo a t px da aresta, com a normal (gx, gy) para fora: a pilha
// de box-shadow inset do botão (tema escuro; no claro o crescente de cima é forte).
inline double rimLight(double t, double gx, double gy, bool dark, bool dock = false) {
    const double k = gx + gy;   // > 0 em baixo-direita, < 0 em cima-esquerda
    double a = 0;
    auto add = [&](double v) { a = a + (1 - a) * std::clamp(v, 0.0, 1.0); };
    if (dock) {   // GlassDock: inset 2px 2px 1px 0 (.5) e inset -1px -1px 1px 1px (.5), sempre a branco
        add(0.5 * std::clamp(2 * (std::max(0.0, -gx) + std::max(0.0, -gy)) + 0.5 - t, 0.0, 1.0));
        add(0.5 * std::clamp(1 + std::max(0.0, gx) + std::max(0.0, gy) + 0.5 - t, 0.0, 1.0));
        return a;
    }
    add(0.12 * (1 - smooth(3, 9, t)));              // inset 0 0 6px 6px  (.12)
    add(0.06 * (1 - smooth(1, 4, t)));              // inset 0 0 2px 2px  (.06)
    add(0.60 * std::clamp(1.5 - t, 0.0, 1.0));      // inset ±1px ±1px 1px -0.5px (.6): fio de 1 px
    add(0.85 * std::clamp(3 * k - 3.0 - t, 0.0, 1.0));                  // inset -3px -3px ... (.85)
    add((dark ? 0.09 : 0.9) * std::clamp(-3 * k - 3.0 - t, 0.0, 1.0));  // inset 3px 3px ...
    return a;
}

// Pinta o rebordo: as sombras interiores (força `strength`, 1 = normal; a animação de
// abrir usa-a) e um brilho suave que segue o ponteiro em (px, py).
inline void light(Glass& g, double strength = 1.0, double px = -1e9, double py = -1e9) {
    const Rgb ink = g.dark || g.p.dock ? Rgb{1, 1, 1} : Rgb{0, 0, 0};
    for (const Glass::Rim& r : g.rim) {
        Rgb c = nigor_glass::over(g.tint, g.alpha, rgbOf(g.back.at(r.x, r.y)));
        double a = rimLight(r.t, r.gx, r.gy, g.dark, g.p.dock) * std::clamp(strength, 0.0, 1.5);
        const double dx = r.x - px, dy = r.y - py, d2 = dx * dx + dy * dy;
        if (d2 < 280.0 * 280.0) a += (1 - a) * 0.35 * (1 - smooth(0, g.p.bezel, r.t)) * std::exp(-d2 / (2.0 * 70.0 * 70.0));
        a = std::clamp(a, 0.0, 1.0);
        c = {c.r + (ink.r - c.r) * a, c.g + (ink.g - c.g) * a, c.b + (ink.b - c.b) * a};
        g.out[(size_t)r.y * g.w + r.x] = finish(g, c, r.cover);
    }
}

// ---- Spotlight: gota líquida e feixe de luz (componente «Liquid Glass Spotlight Navigation») ----
// Feito a partir da descrição e dos valores da demonstração (o código-fonte não foi lido):
// uma gota de vidro que desliza e assenta no item atual, e uma luz que segue o ponteiro.
// Valores da demonstração: refraction 18, glassOpacity 0.66, edgeLight 1, beamStrength 0.8 × 1.25.
struct Spotlight {
    double refraction = 18;  // px: quanto a gota puxa o fundo para dentro junto à aresta (lupa)
    double opacity = 0.66;   // quanto da gota é a imagem refratada (o resto é o vidro da barra)
    double edge = 1.0;       // luz no rebordo da gota
    double beam = 1.0;       // força do feixe que segue o ponteiro
};

// Repõe o vidro sem gota nem luz (antes de light(), drop() e beam() de cada desenho).
inline void restore(Glass& g) { if (g.base.size() == g.out.size()) g.out = g.base; }

// Gota: uma pílula de vidro em (x, y, w, h) que refrata o fundo como uma lente convexa.
inline void drop(Glass& g, double x, double y, double w, double h, const Spotlight& s) {
    if (!g.ready() || w < 2 || h < 2) return;
    const int x0 = std::max(0, (int)std::floor(x) - 4), x1 = std::min(g.w, (int)std::ceil(x + w) + 4);
    const int y0 = std::max(0, (int)std::floor(y)), y1 = std::min(g.h, (int)std::ceil(y + h) + 4);
    const double r = h / 2;
    for (int py = y0; py < y1; ++py)
        for (int px = x0; px < x1; ++px) {
            uint32_t& o = g.out[(size_t)py * g.w + px];
            if (g.argb && (o >> 24) < 255) continue;   // só dentro do vidro da barra
            const Rgb under = rgbOf(o & 0xFFFFFFu);
            double gx, gy;
            const double d = sdf(px + 0.5 - x, py + 0.5 - y, w, h, r, gx, gy);
            if (d > 0) {   // sombra curta por baixo da gota (profundidade)
                double ox, oy;
                const double below = sdf(px + 0.5 - x, py + 0.5 - y - 2, w, h, r, ox, oy);
                const double sh = 0.16 * (1 - smooth(0, 4, std::max(0.0, below)));
                if (sh > 0.003) o = finish(g, nigor_glass::over({0, 0, 0}, sh, under), 1);
                continue;
            }
            const double t = -d, cover = std::clamp(0.5 - d, 0.0, 1.0);
            // Lupa: junto à aresta o raio vem de mais para dentro (perfil quadrático).
            const double k = 1 - smooth(0, r, t), sh = s.refraction * k * k;
            const Rgb lens = nigor_glass::over(g.tint, g.alpha * 0.6, rgbOf(g.back.at((int)std::lround(px - gx * sh), (int)std::lround(py - gy * sh))));
            Rgb c = nigor_glass::over(lens, s.opacity, under);
            c = nigor_glass::over({1, 1, 1}, 0.08, c);   // a gota é um pouco mais clara que a barra
            // Rebordo: fio de luz forte em cima, fraco em baixo, e um brilho interior curto.
            double a = 0;
            auto add = [&](double v) { a = a + (1 - a) * std::clamp(v, 0.0, 1.0); };
            add(s.edge * (gy < 0 ? 0.55 : 0.22) * std::clamp(1.4 - t, 0.0, 1.0));
            add(s.edge * 0.10 * (1 - smooth(1, 5, t)));
            c = {c.r + (1 - c.r) * a, c.g + (1 - c.g) * a, c.b + (1 - c.b) * a};
            o = finish(g, nigor_glass::over(c, cover, under), 1);
        }
}

// Feixe: luz branca suave centrada no ponteiro (px), da altura do vidro.
inline void beam(Glass& g, double px, const Spotlight& s) {
    if (!g.ready() || px < -1e8 || s.beam <= 0) return;
    const double sigma = 56;
    const int x0 = std::max(0, (int)(px - 3 * sigma)), x1 = std::min(g.w, (int)(px + 3 * sigma));
    for (int y = 0; y < g.h; ++y) {
        const double vy = 1 - 0.45 * std::abs(y - g.h / 2.0) / (g.h / 2.0);
        for (int x = x0; x < x1; ++x) {
            uint32_t& o = g.out[(size_t)y * g.w + x];
            if (g.argb && (o >> 24) < 255) continue;
            const double dx = x - px, a = std::min(0.35, 0.13 * s.beam * vy * std::exp(-dx * dx / (2 * sigma * sigma)));
            if (a < 0.004) continue;
            o = finish(g, nigor_glass::over({1, 1, 1}, a, rgbOf(o & 0xFFFFFFu)), 1);
        }
    }
}

// Mola da gota: desliza e assenta com um pequeno balanço (subamortecida).
struct Spring {
    double x = -1, v = 0;
    // Avança dt segundos para `target`; devolve true enquanto ainda se mexe.
    bool step(double target, double dt, double stiffness = 320, double damping = 22) {
        if (x < 0) { x = target; v = 0; return false; }
        for (double left = dt; left > 0; left -= 0.004) {   // passos curtos: estável a qualquer dt
            const double h = std::min(0.004, left);
            v += (stiffness * (target - x) - damping * v) * h;
            x += v * h;
        }
        if (std::abs(target - x) < 0.3 && std::abs(v) < 4) { x = target; v = 0; return false; }
        return true;
    }
};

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

// ---- Painéis: o vidro do menu Iniciar em qualquer janela do NigorOS ----
// Liga com [appearance] material=liquid, fora do perfil «desempenho» e do alto contraste.
inline bool wanted() {
    nigor_appearance::tokens(nigor_appearance::light());   // light() também decide o alto contraste
    if (nigor_appearance::highContrast()) return false;
    return nigor_glass::material(nigor_appearance::setting("appearance", "material")) == nigor_glass::Material::Liquid &&
           nigor_glass::profile(nigor_appearance::setting("appearance", "graphics")) != nigor_glass::Profile::Performance;
}
// Uso: open() com a geometria no ecrã ANTES de mapear a janela (lê o que lá está), e no
// desenho paint() em vez de pintar o fundo sólido. Janelas que o utilizador arrasta
// (aplicações) usam wallpaperOnly: o papel de parede não muda com o que está por cima.
struct Panel {
    Glass g;
    bool on = false;
    int w = 0, h = 0;   // tamanho do último open() (com ou sem vidro): quem o chama compara este
    void open(Display* d, int scr, int x, int y, int w, int h, double radius = 12, bool wallpaperOnly = false) {
        on = false;
        this->w = w; this->h = h;
        if (w <= 0 || h <= 0 || !wanted()) return;
        Params p = preset(Material::Regular);   // o mesmo material do menu Iniciar
        p.radius = radius;
        Image back = wallpaperOnly ? wallpaper(d, scr, x, y, w, h) : screen(d, scr, x, y, w, h);
        if (back.px.empty()) return;
        build(g, std::move(back), p, nigor_appearance::tokens(nigor_appearance::light()), false);
        on = g.ready();
    }
    // Pinta o vidro em dst (o buffer da janela). false: sem vidro, o chamador pinta o fundo sólido.
    bool paint(Display* d, Drawable dst, GC gc, double px = -1e9, double py = -1e9, int x = 0, int y = 0) {
        if (!on) return false;
        restore(g);
        light(g, 1.0, px, py);
        const int scr = DefaultScreen(d);
        put(d, dst, gc, g, DefaultVisual(d, scr), DefaultDepth(d, scr), x, y);
        return true;
    }
};

// Cartão translúcido: mistura `tint` (alfa a) no próprio vidro, num retângulo de cantos r, com um
// fio de luz em cima, e põe só essa zona em dst. O X core não tem transparência: por isso o cartão
// é pintado dentro do vidro (g.out; restore() limpa-o no desenho seguinte). oy: deslocamento
// vertical entre dst e o vidro (vistas que deslizam dentro de um pixmap mais alto).
struct Box { int x0 = 0, y0 = 0, x1 = 0, y1 = 0; bool empty() const { return x0 >= x1 || y0 >= y1; } };
// A mistura do cartão no vidro (sem X; testada). Devolve a zona do vidro que mudou.
inline Box tintCard(Glass& g, int x, int y, int w, int h, int r, Rgb tint, double a, int oy = 0) {
    Box b;
    if (!g.ready() || w <= 0 || h <= 0) return b;
    const int x0 = std::max(0, x), x1 = std::min(g.w, x + w), y0 = std::max(0, y - oy), y1 = std::min(g.h, y - oy + h);
    b = {x0, y0, x1, y1};
    if (b.empty()) return b;
    for (int py = y0; py < y1; ++py)
        for (int px = x0; px < x1; ++px) {
            double gx, gy;
            const double dd = sdf(px + 0.5 - x, py + oy + 0.5 - y, w, h, r, gx, gy);
            const double cover = std::clamp(0.5 - dd, 0.0, 1.0);
            if (cover <= 0) continue;
            uint32_t& o = g.out[(size_t)py * g.w + px];
            Rgb c = nigor_glass::over(tint, a * cover, rgbOf(o & 0xFFFFFFu));
            if (-dd < 1.2 && gy < 0) c = nigor_glass::over({1, 1, 1}, 0.10 * cover, c);   // fio de luz no topo
            o = (o & 0xFF000000u) | pack(c);
        }
    return b;
}
inline void card(Display* d, Drawable dst, GC gc, Glass& g, int x, int y, int w, int h, int r, Rgb tint, double a, int oy = 0) {
    const Box b = tintCard(g, x, y, w, h, r, tint, a, oy);
    if (b.empty()) return;
    const int x0 = b.x0, y0 = b.y0, x1 = b.x1, y1 = b.y1;
    const int scr = DefaultScreen(d);
    XImage* xi = XCreateImage(d, DefaultVisual(d, scr), (unsigned)DefaultDepth(d, scr), ZPixmap, 0,
                              reinterpret_cast<char*>(g.out.data()), (unsigned)g.w, (unsigned)g.h, 32, 0);
    if (!xi) return;
    xi->byte_order = LSBFirst;
    XPutImage(d, dst, gc, xi, x0, y0, x0, y0 + oy, (unsigned)(x1 - x0), (unsigned)(y1 - y0));
    xi->data = nullptr;
    XDestroyImage(xi);
}
// Os papéis de cor dos painéis (appearance::panel) que viram cartões de vidro, e quanto cobrem.
// 1 superfície/cartão, 6 elevado/cursor por cima, 7 rebaixado/sombra; os outros ficam sólidos.
inline double cardAlpha(int role) { return role == 1 ? 0.42 : role == 6 ? 0.58 : role == 7 ? 0.30 : -1; }

// Janelas de aplicação (movidas e redimensionadas pelo utilizador): o vidro lê o papel de parede
// e refaz-se 150 ms depois de a janela parar. Uso: moved() em cada ConfigureNotify; wait() como
// limite de espera do ciclo de eventos (-1 = nada pendente); due() true quando é hora de refazer
// (então redesenhar); paint() como em Panel. Enquanto se arrasta, o vidro viaja com a janela.
struct WindowGlass {
    Panel panel;
    bool pending = false;
    std::chrono::steady_clock::time_point at{};
    void moved() { pending = true; at = std::chrono::steady_clock::now() + std::chrono::milliseconds(150); }
    int wait() const {
        if (!pending) return -1;
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(at - std::chrono::steady_clock::now()).count();
        return (int)std::max<long long>(0, left);
    }
    bool due(Display* d, Window win, double radius = 0) {
        if (!pending || std::chrono::steady_clock::now() < at) return false;
        pending = false;
        XWindowAttributes wa{};
        if (!XGetWindowAttributes(d, win, &wa)) return false;
        int rx = 0, ry = 0;
        Window child = None;
        XTranslateCoordinates(d, win, wa.root, 0, 0, &rx, &ry, &child);
        panel.open(d, DefaultScreen(d), rx, ry, wa.width, wa.height, radius, true);
        return true;
    }
    bool paint(Display* d, Drawable dst, GC gc, int w, int h) {
        return panel.on && panel.g.w == w && panel.g.h == h && panel.paint(d, dst, gc);
    }
    const char* dim(const char* fallback) const { return panel.on ? panel.g.dim.c_str() : fallback; }
};

}  // namespace nigor_liquid

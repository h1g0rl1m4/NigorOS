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
    double surfaceAlpha = 1.0; // opacidade da camada composta, para além do tom em si
    double shadowStrength = 1.0;
    std::string tintOverride;
    double alphaFloor = 0.25;   // opacidade mínima do tom (o material nunca fica mais fino)
    // Lente à Apple (por omissão em todos os materiais): vidro limpo, refração só no bisel
    // (perfil squircle, lei de Snell), dispersão de cor no bisel, brilho especular e Fresnel.
    // Referências: liquidGL (frost 0–2 px, bevelWidth ≈ 0,21 do lado mais curto), kube.io.
    bool lens = true;
    double bevelFrac = 0.21; // largura do bisel em fração do lado mais curto
    double bevelMin = 10;    // ... mas nunca menos de 10 px
    double bevelMax = 22;    // ... nem mais de 22 px (em janelas grandes um bisel largo vira moldura)
    double ior = 1.5;        // índice de refração do vidro
    double thickness = 1.1;  // espessura em múltiplos do bisel (quanto o bisel desvia)
    double chroma = 0.08;    // dispersão: vermelho e azul desviam ±8 % do verde
    double specular = 0.9;   // brilho do rebordo virado para a luz
    double lightDeg = -60;   // direção da luz (graus; -90 = de cima)
    // Superfície da barra do componente «Liquid Glass Spotlight Navigation» (valores medidos
    // no que o componente desenha): refração numa faixa de 10 px, desfoque 6 px, saturação 1,5,
    // brilho 1,04, camada rgb(31,31,31) a 66 %, brilho no topo e contornos (ver spotRim).
    bool spot = false;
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
    Spotlight,     // barra de tarefas: a superfície do componente Spotlight (ver Params::spot)
};
inline Material configuredMaterial(const char* component = "") {
    auto pick = *component ? nigor_appearance::setting("materials", component) : "";
    if (pick.empty() || pick == "auto") pick = nigor_appearance::setting("appearance", "material");
    if (pick == "clear" || pick == "liquid_clear") return Material::Clear;
    if (pick == "thick" || pick == "liquid_thick") return Material::Thick;
    return Material::Regular;
}

// A receita é a do botão (scale 70); onde há muito texto a distorção é menor.
inline Params preset(Material m) {
    Params p;
    switch (m) {
        // Lente: σ 1,5 de desfoque (quase limpo) e o tom mínimo que o texto precisa.
        case Material::Clear:        p.blur = 1.5; p.saturation = 1.15; p.alphaFloor = 0.12; break;
        case Material::Regular:      p.blur = 1.5; p.saturation = 1.15; p.alphaFloor = 0.30; break;
        case Material::Thick:        p.blur = 3;   p.saturation = 1.1;  p.alphaFloor = 0.55; break;
        case Material::Control:      p.blur = 1.5; p.saturation = 1.15; p.alphaFloor = 0.25; p.radius = 12; break;
        case Material::Notification: p.blur = 1.5; p.saturation = 1.15; p.alphaFloor = 0.35; break;
        // GlassDock: blur(3px) do fundo, feTurbulence 0.001/0.005 seed 17, desfoque σ 3,
        // feDisplacementMap 200 (R, G) e rgba(255,255,255,.25) por cima. O tom escuro só entra
        // se o texto precisar (alphaFloor 0); o feSpecularLighting da receita não chega ao
        // resultado (o deslocamento lê o softMap, não o litImage), por isso não se faz.
        case Material::Spotlight:
            p.lens = false; p.spot = true; p.bezel = 10; p.radius = 22;
            p.blur = 6; p.saturation = 1.5; p.alphaFloor = 0.66;
            break;
        case Material::Dock:
            p.noiseFreq = 0.001; p.noiseFreqY = 0.005; p.seed = 17; p.noiseBlur = 3; p.noiseScale = 200;
            p.preBlur = 3; p.blur = 0; p.veil = 0.10; p.alphaFloor = 0; p.dock = true; p.bezel = 4;   // véu 0,10 (receita: 0,25), a pedido: mais transparente
            p.lens = false;   // a receita do GlassDock é a do ruído
            break;
    }
    return p;
}

// ---- puro (testado) ----
// ---- Lente (puro, testado) ----
// Perfil squircle convexo do bisel: h(x) = (1 - (1-x)^4)^(1/4), x de 0 (aresta) a 1.
inline double profile(double x) {
    x = std::clamp(x, 0.0, 1.0);
    return std::pow(1.0 - std::pow(1.0 - x, 4.0), 0.25);
}
// Desvio lateral (px, para dentro) de um raio vertical a t px da aresta, num bisel de largura
// `bezel` e espessura `thick`: o raio entra com a inclinação h'(x) e dobra pela lei de Snell.
inline double lensShift(double t, double bezel, double thick, double ior) {
    if (t >= bezel || t < 0 || bezel <= 0) return 0;
    const double x = std::max(t, 0.25) / bezel, e = 1e-3;
    const double a = std::max(0.0, x - e), b = std::min(1.0, x + e);
    const double slope = (profile(b) - profile(a)) / (b - a) * thick / bezel;
    const double th1 = std::atan(slope), th2 = std::asin(std::sin(th1) / ior);
    return thick * std::tan(th1 - th2);
}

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

// ---- Superfície Spotlight (pura, testada) ----
// Refração do componente: um mapa de deslocamento neutro no meio e, numa faixa de `band` px junto
// à aresta, offset = 88·(1 − d/band)² (à volta de 128, em 0..255) para fora; três
// feDisplacementMap com escalas 18 (R), 16,92 (G) e 15,84 (B) dão a franja de cor do rebordo.
inline double spotOffset(double d, double band) {   // fração (0..0,345) que o mapa guarda
    if (d < 0 || d >= band) return 0;
    const double k = 1 - d / band;
    return 88.0 * k * k / 255.0;
}
inline Image spotRefract(const Image& src, double inset, double radius, double band) {
    Image out = src;
    const double iw = src.w - 2 * inset, ih = src.h - 2 * inset;
    static const double scale[3] = {18, 16.92, 15.84};
    for (int y = 0; y < src.h; ++y)
        for (int x = 0; x < src.w; ++x) {
            double gx, gy;
            const double d = -sdf(x + 0.5 - inset, y + 0.5 - inset, iw, ih, radius, gx, gy);
            const double off = spotOffset(d, band);
            if (off <= 0) continue;
            uint32_t c = 0;
            for (int ch = 0; ch < 3; ++ch) {   // amostra para fora, ao longo da normal
                const double sh = scale[ch] * off;
                const uint32_t v = src.at((int)std::lround(x + gx * sh), (int)std::lround(y + gy * sh));
                const int shift = ch == 0 ? 16 : ch == 1 ? 8 : 0;
                c |= ((v >> shift) & 255u) << shift;
            }
            out.px[(size_t)y * src.w + x] = c;
        }
    return out;
}
// Quanto acendem os contornos da barra Spotlight a t px da aresta (normal gx, gy), e o brilho do
// topo a `fromTop` px do cimo do vidro: inset 1px 1px 0 (.7), inset -1px -1px 0 (.36), inset 0 0 0
// 1px (.16), inset 0 10px 14px -10px (.4).
inline double spotRim(double t, double gx, double gy, double fromTop) {
    double a = 0;
    auto add = [&](double v) { a = a + (1 - a) * std::clamp(v, 0.0, 1.0); };
    const double line = std::clamp(1.2 - t, 0.0, 1.0);
    add(0.16 * line);
    add(0.70 * line * std::max(std::clamp(-gx, 0.0, 1.0), std::clamp(-gy, 0.0, 1.0)));
    add(0.36 * line * std::max(std::clamp(gx, 0.0, 1.0), std::clamp(gy, 0.0, 1.0)));
    add(0.40 * (1 - smooth(0, 7, fromTop)) * std::clamp(-gy + 0.3, 0.0, 1.0));
    return a;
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
    struct Rim { int x, y; float gx, gy, t, cover, shift = 0, edge = 0; };   // normal, distância à aresta, desvio da lente
    std::vector<Rim> rim;    // píxeis do rebordo (os únicos que a luz e a animação mexem)
    bool ready() const { return w > 0 && (int)out.size() == w * h; }
    uint32_t pixel(int x, int y) const { return out[(size_t)y * w + x]; }
};

inline uint32_t finish(const Glass& g, Rgb c, double cover) {
    if (!g.argb) return pack(c);
    auto q = [&](double v) { return (uint32_t)std::lround(std::clamp(v, 0.0, 1.0) * cover * g.p.surfaceAlpha * 255.0); };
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
    if (p.lens) {   // bisel proporcional ao tamanho (como no liquidGL), nunca mais de metade do lado
        const double shortSide = std::max(1.0, std::min(g.w - 2 * p.inset, g.h - 2 * p.inset));
        g.p.bezel = std::min(shortSide / 2, std::clamp(p.bevelFrac * shortSide, p.bevelMin, p.bevelMax));
    }
    g.tint = !p.tintOverride.empty() ? nigor_glass::rgb(p.tintOverride.c_str()) :
             p.spot ? Rgb{31 / 255.0, 31 / 255.0, 31 / 255.0} : nigor_glass::rgb(t.bg);   // Spotlight: rgb(31 31 31)
    g.dark = nigor_glass::luminance(g.tint) < 0.4;
    // Sem ARGB a margem à volta do vidro mostra o próprio fundo, nítido (com a sombra exterior).
    const Image raw = argb ? Image{} : behind;
    boxBlur(behind, blurRadius(p.preBlur));
    if (p.spot) behind = spotRefract(behind, p.inset, p.radius, p.bezel);   // refração antes do desfoque
    else if (!p.lens) behind = displace(behind, p);   // a lente não «derrete» o fundo: só o bisel refrata
    boxBlur(behind, blurRadius(p.blur));   // passo 4
    if (p.saturation != 1.0) saturate(behind, p.saturation);
    if (p.spot)   // brightness(1.04)
        for (uint32_t& v : behind.px) { const Rgb c = rgbOf(v); v = pack({c.r * 1.04, c.g * 1.04, c.b * 1.04}); }
    if (p.veil > 0)
        for (uint32_t& v : behind.px) v = pack(nigor_glass::over({1, 1, 1}, p.veil, rgbOf(v)));
    g.back = std::move(behind);
    // Legibilidade: amostras do fundo tratado em toda a área (grelha de 24x24 no máximo).
    std::vector<Rgb> samples;
    const int sx = std::max(1, g.w / 24), sy = std::max(1, g.h / 24);
    for (int y = 0; y < g.h; y += sy)
        for (int x = 0; x < g.w; x += sx) samples.push_back(rgbOf(g.back.at(x, y)));
    g.alpha = std::max(p.alphaFloor, nigor_glass::minAlpha(g.tint, {nigor_glass::rgb(t.text)}, samples));
    if (p.spot) {   // o brilho branco do topo (12 %) vem depois: o tom tem de chegar para ele também
        const Rgb ink = nigor_glass::rgb(t.text);
        auto worst = [&](double a) {
            double w = 99;
            for (const Rgb& bg : samples) w = std::min(w, nigor_glass::contrast(ink, nigor_glass::over({1, 1, 1}, 0.12, nigor_glass::over(g.tint, a, bg))));
            return w;
        };
        while (g.alpha < 1.0 && worst(g.alpha) < 4.5) g.alpha = std::min(1.0, g.alpha + 0.01);
    }
    if (argb && p.surfaceAlpha < 1) {
        const auto all = nigor_glass::anyBackground();
        const auto text = nigor_glass::rgb(t.text);
        g.p.surfaceAlpha = std::max(p.surfaceAlpha, nigor_glass::minAlpha(g.tint, {text}, all));
        g.dim = nigor_glass::legibleDim(t, g.p.surfaceAlpha * g.alpha, all);
    } else g.dim = nigor_glass::legibleDim(t, g.alpha, samples);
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
                if (p.spot) {   // 0 0 0 1px rgb(0 0 0/.1) e 0 18px 32px -18px rgb(0 0 0/.6)
                    double ox, oy;
                    const double low = sdf(x + 0.5 - p.inset, y + 0.5 - p.inset - 18, iw - 36, std::max(1.0, ih - 36), std::max(1.0, p.radius - 18), ox, oy);
                    sh = std::min(1.0, 0.10 * std::clamp(1.5 - d, 0.0, 1.0) + 0.6 * (1 - smooth(-4, 16, low)));
                }
                if (p.dock) {   // 0 6px 6px rgba(0,0,0,.2) e 0 0 20px rgba(0,0,0,.1)
                    double ox6, oy6;
                    const double low = sdf(x + 0.5 - p.inset, y + 0.5 - p.inset - 6, iw, ih, p.radius, ox6, oy6);
                    sh = std::min(1.0, 0.10 * (1 - smooth(0, 20, d)) + 0.20 * (1 - smooth(0, 6, std::max(0.0, low))));
                }
                sh *= p.shadowStrength;
                if (argb) g.out[(size_t)y * g.w + x] = (uint32_t)std::lround(sh * 255) << 24;   // preto pré-multiplicado
                else g.out[(size_t)y * g.w + x] = pack(nigor_glass::over({0, 0, 0}, sh, rgbOf(raw.at(x, y))));
                continue;
            }
            if (!argb && cover < 1) {   // aresta suave sem ARGB: mistura com o fundo nítido
                const Rgb glass = nigor_glass::over(g.tint, g.alpha, rgbOf(g.back.at(x, y)));
                g.out[(size_t)y * g.w + x] = pack(nigor_glass::over(glass, cover, rgbOf(raw.at(x, y))));
                continue;
            }
            if (-d < g.p.bezel) {
                Glass::Rim r{x, y, (float)gx, (float)gy, (float)-d, (float)cover};
                if (p.lens) {
                    r.shift = (float)lensShift(-d, g.p.bezel, g.p.thickness * g.p.bezel, g.p.ior);
                    r.edge = (float)std::pow(1.0 + d / g.p.bezel, 2.0);
                }
                g.rim.push_back(r);
            }
            else {
                Rgb c = nigor_glass::over(g.tint, g.alpha, rgbOf(g.back.at(x, y)));
                if (p.spot) {   // linear-gradient(rgb(255 255 255 / .12), transparent 55%)
                    const double fy = (y + 0.5 - p.inset) / std::max(1.0, ih * 0.55);
                    c = nigor_glass::over({1, 1, 1}, 0.12 * std::clamp(1 - fy, 0.0, 1.0), c);
                }
                g.out[(size_t)y * g.w + x] = finish(g, c, cover);
            }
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
    if (g.p.spot) {   // Spotlight: o mesmo vidro do interior mais o brilho do topo e os contornos
        const double ih = g.h - 2 * g.p.inset;
        for (const Glass::Rim& r : g.rim) {
            Rgb c = nigor_glass::over(g.tint, g.alpha, rgbOf(g.back.at(r.x, r.y)));
            const double fromTop = r.y + 0.5 - g.p.inset;
            c = nigor_glass::over({1, 1, 1}, 0.12 * std::clamp(1 - fromTop / std::max(1.0, ih * 0.55), 0.0, 1.0), c);
            const double a = spotRim(r.t, r.gx, r.gy, fromTop) * std::clamp(strength, 0.0, 1.0);
            c = {c.r + (1 - c.r) * a, c.g + (1 - c.g) * a, c.b + (1 - c.b) * a};
            g.out[(size_t)r.y * g.w + r.x] = finish(g, c, r.cover);
        }
        (void)px; (void)py;
        return;
    }
    if (g.p.lens) {   // lente: refração no bisel com dispersão, luz especular, Fresnel e brilho do ponteiro
        const double lx = std::cos(g.p.lightDeg * M_PI / 180), ly = std::sin(g.p.lightDeg * M_PI / 180);
        for (const Glass::Rim& r : g.rim) {
            const double sh = r.shift * std::clamp(strength, 0.0, 1.5);
            auto sample = [&](double k) { return g.back.at((int)std::lround(r.x - r.gx * sh * k), (int)std::lround(r.y - r.gy * sh * k)); };
            const uint32_t mid = sample(1.0), red = sample(1.0 - g.p.chroma), blue = sample(1.0 + g.p.chroma);
            Rgb c{((red >> 16) & 255) / 255.0, ((mid >> 8) & 255) / 255.0, (blue & 255) / 255.0};
            c = nigor_glass::over(g.tint, g.alpha, c);
            const double edge = r.edge;   // (1 - t/bisel)^2: mais luz junto à aresta
            const double facing = r.gx * lx + r.gy * ly;
            const double f = std::max(0.0, facing), b = std::max(0.0, -facing);
            double spec = g.p.specular * edge * (f * f * f + 0.35 * b * b * b);
            spec += 0.16 * edge;                                          // Fresnel: aresta sempre um pouco acesa
            spec += 0.45 * std::clamp(1.3 - r.t, 0.0, 1.0);               // fio de 1 px no contorno
            const double dx = r.x - px, dy = r.y - py, d2 = dx * dx + dy * dy;
            if (d2 < 280.0 * 280.0) spec += 0.5 * edge * std::exp(-d2 / (2.0 * 70.0 * 70.0));
            spec = std::clamp(spec, 0.0, 1.0) * std::min(1.0, std::max(0.0, strength));
            c = {c.r + (1 - c.r) * spec, c.g + (1 - c.g) * spec, c.b + (1 - c.b) * spec};
            g.out[(size_t)r.y * g.w + r.x] = finish(g, c, r.cover);
        }
        return;
    }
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

// ---- Spotlight: gota e luz do componente «Liquid Glass Spotlight Navigation» ----
// (Troy Lorents / AutomateFlows, MIT; lido do código original a 3/12/2026 e traduzido para C++.)
// Dois sinais separados: a gota assenta na janela ativa e só se mexe quando ela muda; a luz,
// no rebordo de cima, segue o ponteiro, atira um cone para baixo pelo vidro e, quando o
// ponteiro sai, volta para cima da gota a meia força.
struct Spotlight {
    double beam = 1.0;       // força da luz (demo: beamStrength 0.8 × 1.25 = 1.0)
    double edge = 1.0;       // luz no rebordo da gota
    Rgb accent{1, 1, 1};     // cor da gota (por omissão branca, como a luz)
    Rgb light{1, 1, 1};      // cor da luz
};

// Repõe o vidro sem gota nem luz (antes de light(), drop() e beam() de cada desenho).
inline void restore(Glass& g) { if (g.base.size() == g.out.size()) g.out = g.base; }

// cubic-bezier(x1, y1, x2, y2) do CSS: dado o tempo t (0..1), o progresso. Resolve x(u) = t por Newton.
inline double cubicBezier(double t, double x1, double y1, double x2, double y2) {
    t = std::clamp(t, 0.0, 1.0);
    auto bez = [](double u, double a, double b) { const double v = 1 - u; return 3 * v * v * u * a + 3 * v * u * u * b + u * u * u; };
    auto dbez = [](double u, double a, double b) { const double v = 1 - u; return 3 * v * v * a + 6 * v * u * (b - a) + 3 * u * u * (1 - b); };
    double u = t;
    for (int i = 0; i < 8; ++i) {
        const double dx = dbez(u, x1, x2);
        if (std::abs(dx) < 1e-6) break;
        u = std::clamp(u - (bez(u, x1, x2) - t) / dx, 0.0, 1.0);
    }
    return bez(u, y1, y2);
}
// O «achatar» da gota ao chegar (520 ms, ease-out): escala (sx, sy) no tempo t (0..1).
// Original: 1×1 → 1.08×0.82 (35 %) → 0.97×1.06 (75 %) → 1×1.
inline void squash(double t, double& sx, double& sy) {
    t = cubicBezier(t, 0, 0, 0.58, 1);   // ease-out
    struct K { double at, x, y; };
    static const K k[] = {{0, 1, 1}, {0.35, 1.08, 0.82}, {0.75, 0.97, 1.06}, {1, 1, 1}};
    for (int i = 0; i < 3; ++i)
        if (t <= k[i + 1].at) {
            const double f = (t - k[i].at) / (k[i + 1].at - k[i].at);
            sx = k[i].x + (k[i + 1].x - k[i].x) * f;
            sy = k[i].y + (k[i + 1].y - k[i].y) * f;
            return;
        }
    sx = sy = 1;
}
// Deslize da gota: posição e largura vão de `from` a `to` em 460 ms com cubic-bezier(.2,.8,.2,1);
// o achatar dura 520 ms. Devolve false quando tudo acabou.
struct Slide {
    double fromX = -1, fromW = 0, toX = -1, toW = 0, t = 1, tSquash = 1;
    double x() const { return fromX + (toX - fromX) * cubicBezier(t, .2, .8, .2, 1); }
    double w() const { return fromW + (toW - fromW) * cubicBezier(t, .2, .8, .2, 1); }
    void go(double x, double w, bool animate) {
        if (!animate || fromX < 0 || toX < 0) { fromX = toX = x; fromW = toW = w; t = tSquash = 1; return; }
        fromX = this->x(); fromW = this->w(); toX = x; toW = w; t = 0; tSquash = 0;
    }
    bool step(double dt) {
        t = std::min(1.0, t + dt / 0.46);
        tSquash = std::min(1.0, tSquash + dt / 0.52);
        return t < 1 || tSquash < 1;
    }
};
// Luz: desliza para o alvo com suavização exponencial (constante de 70 ms), em x, y e força.
struct Light {
    double x = 0, y = 0, power = 0, gx = 0, gy = 0, gpower = 0;
    bool placed = false;
    void target(double tx, double ty, double tp) { gx = tx; gy = ty; gpower = tp; if (!placed) { x = tx; y = ty; placed = true; } }
    bool step(double dt, bool reduced) {
        const double k = reduced ? 1 : 1 - std::exp(-dt * 1000 / 70);
        x += (gx - x) * k; y += (gy - y) * k; power += (gpower - power) * k;
        const bool done = std::abs(x - gx) < .2 && std::abs(y - gy) < .2 && std::abs(power - gpower) < .005;
        if (done) { x = gx; y = gy; power = gpower; }
        return !done;
    }
};

// A gota: pílula de (x, y, w, h), escalada por (sx, sy) à volta do centro. Uma gota de líquido
// claro: o vidro por baixo fica mais claro e saturado (backdrop blur 2px saturate 1.7
// brightness 1.3), luz de cima-esquerda, fio forte em cima, brilho em baixo, anel fino, sombra
// por baixo e um traço especular no topo, ao centro.
inline void drop(Glass& g, double x, double y, double w, double h, const Spotlight& s, double sx = 1, double sy = 1) {
    if (!g.ready() || w < 2 || h < 2) return;
    const double cx = x + w / 2, cy = y + h / 2;
    w *= sx; h *= sy; x = cx - w / 2; y = cy - h / 2;
    const double r = h / 2;
    const int x0 = std::max(0, (int)std::floor(x) - 2), x1 = std::min(g.w, (int)std::ceil(x + w) + 2);
    const int y0 = std::max(0, (int)std::floor(y) - 2), y1 = std::min(g.h, (int)std::ceil(y + h) + 10);
    const Rgb a = s.accent;
    for (int py = y0; py < y1; ++py)
        for (int px = x0; px < x1; ++px) {
            uint32_t& o = g.out[(size_t)py * g.w + px];
            if (g.argb && (o >> 24) < 255) continue;   // só dentro do vidro da barra
            const Rgb under = rgbOf(o & 0xFFFFFFu);
            double gx, gy;
            const double d = sdf(px + 0.5 - x, py + 0.5 - y, w, h, r, gx, gy);
            if (d > 0) {   // sombra: 0 8px 16px -8px (escura, só por baixo)
                double ox, oy;
                const double below = sdf(px + 0.5 - x, py + 0.5 - y - 8, w - 16, h - 16 > 0 ? h - 16 : 1, std::max(1.0, r - 8), ox, oy);
                const double sh = 0.8 * 0.35 * (1 - smooth(-2, 8, below));
                if (sh > 0.003 && py > cy) o = finish(g, nigor_glass::over({0, 0, 0}, sh, under), 1);
                continue;
            }
            const double t = -d, cover = std::clamp(0.5 - d, 0.0, 1.0);
            // O vidro por baixo da gota: mais claro e mais saturado.
            Rgb c = rgbOf(g.back.at(px, py));
            const double l = 0.2126 * c.r + 0.7152 * c.g + 0.0722 * c.b;
            c = {std::clamp((l + (c.r - l) * 1.7) * 1.3, 0.0, 1.0), std::clamp((l + (c.g - l) * 1.7) * 1.3, 0.0, 1.0),
                 std::clamp((l + (c.b - l) * 1.7) * 1.3, 0.0, 1.0)};
            c = nigor_glass::over(g.tint, g.alpha * 0.5, c);   // continua do mesmo vidro, mais fino
            auto mix = [&](double al) { al = std::clamp(al, 0.0, 1.0); c = {c.r + (a.r - c.r) * al, c.g + (a.g - c.g) * al, c.b + (a.b - c.b) * al}; };
            // Fundo: radial-gradient(120% 140% at 28% 0%, acento 24%) + linear acento 9% -> 2%.
            const double rx = (px + 0.5 - (x + 0.28 * w)) / (1.2 * w), ry = (py + 0.5 - y) / (1.4 * h);
            mix(0.24 * std::max(0.0, 1 - std::hypot(rx, ry) / 0.52));
            mix(0.09 + (0.02 - 0.09) * std::clamp((py + 0.5 - y) / h, 0.0, 1.0));
            // Rebordo: inset 0 1px 1px (.9) em cima; inset 0 -7px 10px -6px (.34) em baixo; anel 1px (.3).
            mix(s.edge * 0.30 * std::clamp(1.2 - t, 0.0, 1.0));
            if (gy < 0) mix(s.edge * 0.90 * std::clamp(1.5 - t, 0.0, 1.0) * std::clamp(-gy * 1.4, 0.0, 1.0));
            if (gy > 0) mix(s.edge * 0.34 * (1 - smooth(0, 7, t)) * std::clamp(gy * 1.4, 0.0, 1.0));
            // Traço especular: de 24 % a 76 % da largura, 4 px abaixo do topo, 7 px de altura.
            const double sx0 = x + 0.24 * w, sx1 = x + 0.76 * w, sy0 = y + 4, sy1 = sy0 + 7;
            if (px + 0.5 > sx0 && px + 0.5 < sx1 && py + 0.5 > sy0 && py + 0.5 < sy1) {
                const double ends = std::min(px + 0.5 - sx0, sx1 - px - 0.5) / 3.5;   // pontas redondas
                mix(0.75 * (1 - (py + 0.5 - sy0) / 7) * std::clamp(ends, 0.0, 1.0));
            }
            o = finish(g, nigor_glass::over(c, cover, under), 1);
        }
}

// A luz: fonte de 34×3 px no rebordo de cima (com brilho de 14 px), um cone que desce pelo vidro
// (conic-gradient a partir do topo: cheio entre ±10° da vertical, a apagar até ±32°, e a
// esbater para baixo) com opacidade power × .5, e um brilho radial de 56 px no ponteiro (power × .28).
inline void beam(Glass& g, const Light& L, const Spotlight& s, int top = 0) {
    if (!g.ready() || L.power <= 0.004) return;
    const double power = L.power * s.beam;
    const int origin = (int)std::lround(L.x), pointerY = (int)std::lround(L.y);
    const int x0 = std::max(0, origin - 110), x1 = std::min(g.w, origin + 110);
    const double hgt = std::max(1, g.h - top);
    // A geometria da fonte e do cone só muda quando a cápsula muda de altura.
    constexpr int half = 110, stride = half + 1;
    struct BeamWeights {
        int height = 0;
        std::vector<float> cone, source;
        std::array<float, 56 * 56> glow{};
    };
    thread_local BeamWeights weights;
    if (weights.height != g.h - top) {
        weights.height = g.h - top;
        weights.cone.resize((size_t)weights.height * stride);
        weights.source.resize(weights.cone.size());
        for (int y = 0; y < weights.height; ++y) {
            const double dy = y + .5;
            const double fade = std::clamp(1 - dy / (hgt * 1.15), 0.0, 1.0);
            for (int x = 0; x <= half; ++x) {
                const double angle = std::atan2(x, dy) * 180 / M_PI;
                const double distance = std::hypot(std::max(0, x - 17), std::max(0.0, dy - 3));
                weights.cone[(size_t)y * stride + x] = std::clamp((32 - angle) / 22, 0.0, 1.0) * fade * .5;
                weights.source[(size_t)y * stride + x] = distance < .5 ? 1 : .8 * std::exp(-distance / 5);
            }
        }
        for (int y = 0; y < 56; ++y)
            for (int x = 0; x < 56; ++x)
                weights.glow[y * 56 + x] = .14 * std::max(0.0, 1 - std::hypot(x, y) / 56);
    }
    const double core = std::min(1.0, power * 1.4);
    const int red = std::lround(255 * s.light.r), green = std::lround(255 * s.light.g), blue = std::lround(255 * s.light.b);
    for (int py = top; py < g.h; ++py) {
        const auto row = (size_t)(py - top) * stride;
        const int gy = std::abs(py - pointerY);
        for (int px = x0; px < x1; ++px) {
            uint32_t& pixel = g.out[(size_t)py * g.w + px];
            if (g.argb && (pixel >> 24) < 255) continue;
            const int dx = std::abs(px - origin);
            double alpha = weights.cone[row + dx] * power + weights.source[row + dx] * core;
            if (gy < 56 && dx < 56) alpha += weights.glow[gy * 56 + dx] * power;
            const int a = (int)(std::clamp(alpha, 0.0, 1.0) * 255 + .5);
            if (!a) continue;
            auto mix = [&](int base, int ink) { return (base * (255 - a) + ink * a + 127) / 255; };
            pixel = (pixel & 0xFF000000u) |
                    (mix((pixel >> 16) & 255, red) << 16) |
                    (mix((pixel >> 8) & 255, green) << 8) | mix(pixel & 255, blue);
        }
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
        Params p = preset(configuredMaterial());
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

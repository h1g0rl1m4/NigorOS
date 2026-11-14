// fluent.h — vocabulário visual inspirado no Windows 11 (Fluent Design,
// tema escuro Mica) para os painéis de som e de rede do NigorOS.
//
// Só desenho: paleta, cantos arredondados, sliders com thumb circular,
// toggles em pílula, ícones geométricos e recorte da janela em cantos
// arredondados (XShape). Nenhuma lógica de estado vive aqui.
//
// As fontes do X nesta imagem são bitmap (misc-fixed); ember::font escolhe
// o melhor tamanho disponível, por isso o texto segue a métrica escolhida.
#pragma once

#include <X11/Xlib.h>
#include <X11/extensions/shape.h>

#include "ember.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

namespace fluent {

// ---- paleta Win11 (escuro) ----
constexpr const char* mica      = "#202020";  // fundo do flyout
constexpr const char* card      = "#2b2b2b";  // superfície de cartão
constexpr const char* cardHover = "#323232";  // cartão sob o cursor
constexpr const char* stroke    = "#3d3d3d";  // contorno subtil
constexpr const char* divider   = "#2e2e2e";  // separador
constexpr const char* track     = "#454545";  // carril do slider (resto)
constexpr const char* text      = "#ffffff";
constexpr const char* textSec   = "#c8c8c8";
constexpr const char* textDim   = "#9a9a9a";
constexpr const char* accent    = "#4cc2ff";  // azul de acento Win11 (escuro)
constexpr const char* onAccent  = "#003a5c";  // texto/ícone sobre o acento
constexpr const char* toggleOff = "#5a5a5a";
constexpr const char* knob      = "#f3f3f3";
constexpr const char* danger    = "#ff99a4";

// ---- utilidades ----
inline unsigned long color(Display* d, const char* value) {
    XColor c{};
    Colormap cm = DefaultColormap(d, DefaultScreen(d));
    if (XParseColor(d, cm, value, &c) && XAllocColor(d, cm, &c)) return c.pixel;
    return BlackPixel(d, DefaultScreen(d));
}

inline int textHeight(XFontStruct* f) {
    return f ? f->ascent + f->descent : 15;
}
inline int textW(XFontStruct* f, const std::string& s) {
    return f ? XTextWidth(f, s.c_str(), (int)s.size()) : (int)s.size() * 6;
}
// Linha de base que centra uma linha de texto dentro de [top, top+height).
inline int baselineIn(int top, int height, XFontStruct* f) {
    const int th = textHeight(f);
    const int asc = f ? f->ascent : 11;
    return top + std::max(0, (height - th) / 2) + asc;
}
inline void textAt(Display* d, Drawable dst, GC gc, int x, int baseline,
                   const std::string& s, unsigned long px) {
    if (s.empty()) return;
    XSetForeground(d, gc, px);
    XDrawString(d, dst, gc, x, baseline, s.c_str(), (int)s.size());
}

// ---- formas ----
inline void fillRect(Display* d, Drawable dst, GC gc, int x, int y, int w,
                     int h, unsigned long px) {
    if (w <= 0 || h <= 0) return;
    XSetForeground(d, gc, px);
    XFillRectangle(d, dst, gc, x, y, w, h);
}

inline void circle(Display* d, Drawable dst, GC gc, int cx, int cy, int r,
                   unsigned long px) {
    if (r <= 0) return;
    XSetForeground(d, gc, px);
    XFillArc(d, dst, gc, cx - r, cy - r, 2 * r, 2 * r, 0, 360 * 64);
}

inline void roundedFill(Display* d, Drawable dst, GC gc, int x, int y, int w,
                        int h, int radius, unsigned long px) {
    if (w <= 0 || h <= 0) return;
    int r = std::clamp(radius, 0, std::min(w, h) / 2);
    XSetForeground(d, gc, px);
    if (!r) { XFillRectangle(d, dst, gc, x, y, w, h); return; }
    XFillRectangle(d, dst, gc, x + r, y, w - 2 * r, h);
    XFillRectangle(d, dst, gc, x, y + r, w, h - 2 * r);
    XFillArc(d, dst, gc, x, y, 2 * r, 2 * r, 0, 360 * 64);
    XFillArc(d, dst, gc, x + w - 2 * r, y, 2 * r, 2 * r, 0, 360 * 64);
    XFillArc(d, dst, gc, x, y + h - 2 * r, 2 * r, 2 * r, 0, 360 * 64);
    XFillArc(d, dst, gc, x + w - 2 * r, y + h - 2 * r, 2 * r, 2 * r, 0, 360 * 64);
}

inline void roundedStroke(Display* d, Drawable dst, GC gc, int x, int y, int w,
                          int h, int radius, unsigned long px) {
    if (w <= 0 || h <= 0) return;
    int r = std::clamp(radius, 0, std::min(w, h) / 2);
    XSetForeground(d, gc, px);
    XSetLineAttributes(d, gc, 1, LineSolid, CapButt, JoinMiter);
    XDrawLine(d, dst, gc, x + r, y, x + w - r - 1, y);
    XDrawLine(d, dst, gc, x + r, y + h - 1, x + w - r - 1, y + h - 1);
    XDrawLine(d, dst, gc, x, y + r, x, y + h - r - 1);
    XDrawLine(d, dst, gc, x + w - 1, y + r, x + w - 1, y + h - r - 1);
    if (r > 0) {
        int a = 90 * 64;
        XDrawArc(d, dst, gc, x, y, 2 * r, 2 * r, 90 * 64, a);
        XDrawArc(d, dst, gc, x + w - 2 * r - 1, y, 2 * r, 2 * r, 0, a);
        XDrawArc(d, dst, gc, x, y + h - 2 * r - 1, 2 * r, 2 * r, 180 * 64, a);
        XDrawArc(d, dst, gc, x + w - 2 * r - 1, y + h - 2 * r - 1, 2 * r, 2 * r,
                 270 * 64, a);
    }
}

// ---- controlos Win11 ----
// Slider horizontal: carril fino arredondado + porção preenchida no acento +
// thumb circular claro com núcleo de acento (assinatura do Fluent).
inline void slider(Display* d, Drawable dst, GC gc, int x, int yMid, int w,
                   double frac, bool enabled, bool hovered) {
    frac = std::clamp(frac, 0.0, 1.0);
    const int th = 4;
    const unsigned long trackCol = color(d, track);
    const unsigned long fillCol = color(d, enabled ? accent : toggleOff);
    roundedFill(d, dst, gc, x, yMid - th / 2, w, th, th / 2, trackCol);
    int fw = (int)(w * frac);
    if (fw > 0)
        roundedFill(d, dst, gc, x, yMid - th / 2, std::max(fw, th), th, th / 2,
                    fillCol);
    int cx = std::clamp(x + (int)(w * frac), x, x + w);
    int d1 = hovered ? 20 : 16;
    circle(d, dst, gc, cx, yMid, d1 / 2 + 1, color(d, mica));  // halo
    circle(d, dst, gc, cx, yMid, d1 / 2, color(d, knob));
    circle(d, dst, gc, cx, yMid, d1 / 2 - (d1 >= 20 ? 5 : 4),
           color(d, enabled ? accent : toggleOff));
}

// Interruptor em pílula (Wi-Fi on/off, como nas Quick Settings).
inline void toggleSwitch(Display* d, Drawable dst, GC gc, int x, int y, int w,
                         int h, bool on) {
    roundedFill(d, dst, gc, x, y, w, h, h / 2,
                color(d, on ? accent : toggleOff));
    int kd = h - 6;
    int kx = on ? x + w - kd - 3 : x + 3;
    circle(d, dst, gc, kx + kd / 2, y + h / 2, kd / 2, color(d, knob));
}

// Barras de intensidade do sinal Wi-Fi (4 barras alinhadas em baixo).
inline void signalBars(Display* d, Drawable dst, GC gc, int x, int yBase,
                       int signal, unsigned long strong, unsigned long weak) {
    int bars = (signal * 4 + 50) / 100;
    if (bars < 1 && signal > 0) bars = 1;
    if (bars > 4) bars = 4;
    for (int i = 0; i < 4; i++) {
        int bh = 5 + i * 4;
        roundedFill(d, dst, gc, x + i * 6, yBase - bh, 4, bh, 2,
                    i < bars ? strong : weak);
    }
}

// Altifalante com arcos (ou X quando em mute), desenhado numa caixa de 16px.
inline void speakerIcon(Display* d, Drawable dst, GC gc, int x, int yMid,
                        double vol, bool muted, unsigned long px) {
    XSetForeground(d, gc, px);
    XFillRectangle(d, dst, gc, x, yMid - 3, 4, 7);
    XFillRectangle(d, dst, gc, x + 4, yMid - 5, 2, 11);
    XDrawLine(d, dst, gc, x + 6, yMid - 5, x + 10, yMid - 9);
    XDrawLine(d, dst, gc, x + 6, yMid + 5, x + 10, yMid + 9);
    if (muted) {
        XSetForeground(d, gc, color(d, danger));
        XDrawLine(d, dst, gc, x + 12, yMid - 5, x + 19, yMid + 5);
        XDrawLine(d, dst, gc, x + 19, yMid - 5, x + 12, yMid + 5);
        return;
    }
    int arcs = vol > 0.66 ? 3 : vol > 0.33 ? 2 : 1;
    for (int i = 1; i <= arcs; i++)
        XDrawArc(d, dst, gc, x + 6 - i * 2, yMid - 4 - i * 3, i * 8, i * 8,
                 -50 * 64, 100 * 64);
}

// Recorta a janela num retângulo de cantos arredondados (XShape). Sem efeito
// se a extensão não existir; nunca falha o programa.
inline void roundWindow(Display* d, Window w, int width, int height, int radius) {
    int ev = 0, er = 0;
    if (!XShapeQueryExtension(d, &ev, &er)) return;
    if (width <= 0 || height <= 0) return;
    int r = std::clamp(radius, 0, std::min(width, height) / 2);
    Pixmap mask = XCreatePixmap(d, w, width, height, 1);
    if (!mask) return;
    GC mgc = XCreateGC(d, mask, 0, nullptr);
    XSetForeground(d, mgc, 0);
    XFillRectangle(d, mask, mgc, 0, 0, width, height);
    XSetForeground(d, mgc, 1);
    if (r > 0) {
        XFillRectangle(d, mask, mgc, r, 0, width - 2 * r, height);
        XFillRectangle(d, mask, mgc, 0, r, width, height - 2 * r);
        XFillArc(d, mask, mgc, 0, 0, 2 * r, 2 * r, 0, 360 * 64);
        XFillArc(d, mask, mgc, width - 2 * r, 0, 2 * r, 2 * r, 0, 360 * 64);
        XFillArc(d, mask, mgc, 0, height - 2 * r, 2 * r, 2 * r, 0, 360 * 64);
        XFillArc(d, mask, mgc, width - 2 * r, height - 2 * r, 2 * r, 2 * r, 0,
                 360 * 64);
    } else {
        XFillRectangle(d, mask, mgc, 0, 0, width, height);
    }
    XShapeCombineMask(d, w, ShapeBounding, 0, 0, mask, ShapeSet);
    XFreeGC(d, mgc);
    XFreePixmap(d, mask);
}

// ---- colocação do painel no ecrã ----
// Nas Definições rápidas do Windows 11 o flyout assenta sobre a barra,
// encostado ao canto inferior direito. A altura resolve-se de baixo para cima,
// para que o rodapé fique parado quando entram mais aplicações ou redes em vez
// de o painel escorregar para fora do ecrã.
constexpr int kTaskbarGap = 60;  // 48 px de barra + 12 de respiro
constexpr int kScreenMargin = 10;

inline int panelX(Display* d, int scr, int width) {
    return std::max(8, DisplayWidth(d, scr) - width - kScreenMargin);
}
inline int panelY(Display* d, int scr, int height) {
    return std::max(8, DisplayHeight(d, scr) - kTaskbarGap - height);
}
inline void placePanel(Display* d, int scr, Window w, int width, int height) {
    XMoveWindow(d, w, panelX(d, scr, width), panelY(d, scr, height));
}

// Corta o texto com "..." até caber em maxW.
inline std::string ellipsize(XFontStruct* f, std::string s, int maxW) {
    if (textW(f, s) <= maxW) return s;
    while (!s.empty() && textW(f, s + "...") > maxW) s.pop_back();
    return s + "...";
}

}  // namespace fluent

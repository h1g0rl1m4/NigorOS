#include "../ui/display_geometry.h"
#include "../ui/appearance.h"
// nigor-switcher — Alt+Tab com pré-visualização das janelas (modelo Windows 11).
// Lançado pelo nigor-hotkeys em cada Alt+Tab; vive enquanto Alt estiver premido:
// Tab/Shift+Tab ou setas mudam a seleção, largar Alt ativa, Esc cancela, clique
// escolhe. Um toque rápido (Alt já solto ao arrancar) troca logo para a janela
// anterior. --dump FICHEIRO.ppm desenha para ficheiro sem mapear nem agarrar o
// teclado (verificação visual); --selftest testa a lógica pura.
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/extensions/Xrender.h>
#include <X11/extensions/shape.h>
#include "ember.h"
#include "dynamic_glass.h"
#include "text.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <poll.h>
#include <unistd.h>

namespace {

// ---------- lógica pura ----------
// Os títulos ficam em UTF-8; text.h converte para Latin-1 só no recuo bitmap.
using nigor_text::latin1;

struct Card { int x = 0, y = 0, w = 0; };
struct Layout { int width = 0, height = 0; std::vector<Card> cards; };
constexpr int kPad = 16, kGap = 10, kInner = 8, kHeader = 28;

// Cartões em linhas centradas; `widths` são as larguras das miniaturas.
Layout layoutCards(const std::vector<int>& widths, int thumbH, int maxWidth) {
    Layout l;
    const int cardH = kHeader + thumbH + 2 * kInner;
    std::vector<std::pair<size_t, int>> rows;  // (primeiro índice, largura da linha)
    int x = 0;
    for (size_t i = 0; i < widths.size(); ++i) {
        const int cw = widths[i] + 2 * kInner;
        if (rows.empty() || x + kGap + cw > maxWidth - 2 * kPad) { rows.push_back({i, 0}); x = 0; }
        else x += kGap;
        l.cards.push_back({x, (int)(rows.size() - 1) * (cardH + kGap), cw});
        x += cw;
        rows.back().second = x;
    }
    for (auto& r : rows) l.width = std::max(l.width, r.second);
    for (size_t r = 0; r < rows.size(); ++r) {
        const size_t end = r + 1 < rows.size() ? rows[r + 1].first : widths.size();
        for (size_t i = rows[r].first; i < end; ++i) {
            l.cards[i].x += kPad + (l.width - rows[r].second) / 2;
            l.cards[i].y += kPad;
        }
    }
    l.width += 2 * kPad;
    l.height = (int)rows.size() * (cardH + kGap) - kGap + 2 * kPad;
    return l;
}

// Álbum: o cartão do meio é o escolhido (escala 1) e os outros vão encolhendo até
// aos extremos. [window_manager] switcher_layout: vertical = coluna encostada à
// esquerda do ecrã; horizontal = fila ao centro. `pos` é a posição (fracionária
// durante a animação). Slot.y/h são o início e o tamanho ao longo do eixo do álbum.
struct Slot { int y = 0, h = 0; double scale = 1; };
double albumScale(double distance) { return std::max(0.3, 1.0 - 0.28 * std::fabs(distance)); }
std::vector<Slot> albumSlots(int n, double pos, int base, int fixed, int length) {
    std::vector<Slot> slots((size_t)n);
    std::vector<double> centre((size_t)n);
    double y = 0;
    for (int i = 0; i < n; ++i) {
        Slot& s = slots[(size_t)i];
        s.scale = albumScale(i - pos);
        s.h = fixed + (int)(base * s.scale);
        centre[(size_t)i] = y + s.h / 2.0;
        s.y = (int)y;
        y += s.h + kGap;
    }
    if (!n) return slots;
    // O ponto `pos` (entre os centros dos dois cartões vizinhos) fica a meio do eixo.
    const int a = std::clamp((int)std::floor(pos), 0, n - 1), b = std::min(a + 1, n - 1);
    const double t = std::clamp(pos - a, 0.0, 1.0);
    const int shift = (int)std::lround(length / 2.0 - (centre[(size_t)a] * (1 - t) + centre[(size_t)b] * t));
    for (Slot& s : slots) s.y += shift;
    return slots;
}

// ---------- X ----------
struct Item {
    Window client = 0, frame = 0;
    bool minimized = false;
    int stack = 0, w = 1, h = 1;
    std::string title;
    Visual* visual = nullptr;
    std::vector<unsigned long> icon;  // _NET_WM_ICON escolhido: w, h, píxeis ARGB
};

Display* dpy = nullptr;
Window root = 0;
int scr = 0;
std::vector<Item> items;
Layout lay;
int thumbH = 160, sel = 0;
nigor_text::Font font;
// Tokens (appearance.h). cRibbon/cRibbonHi: a fita que marca a janela escolhida.
unsigned long cPanel, cCardSel, cOutline, cSheen, cRibbon, cRibbonHi, cText, cMuted, cThumbBg;

int ignoreErrors(Display*, XErrorEvent*) { return 0; }  // janelas podem fechar a meio

std::vector<unsigned long> property(Window w, const char* name, Atom type, long maxLongs) {
    Atom got; int fmt; unsigned long n = 0, after; unsigned char* p = nullptr;
    std::vector<unsigned long> out;
    if (XGetWindowProperty(dpy, w, XInternAtom(dpy, name, False), 0, maxLongs, False, type,
                           &got, &fmt, &n, &after, &p) == Success && p && fmt == 32)
        out.assign((unsigned long*)p, (unsigned long*)p + n);
    if (p) XFree(p);
    return out;
}

std::string titleOf(Window c) {
    Atom got; int fmt; unsigned long n, after; unsigned char* p = nullptr;
    std::string t;
    if (XGetWindowProperty(dpy, c, XInternAtom(dpy, "_NET_WM_NAME", False), 0, 256, False,
                           XInternAtom(dpy, "UTF8_STRING", False), &got, &fmt, &n, &after,
                           &p) == Success && p)
        t = (char*)p;
    if (p) XFree(p);
    char* name = nullptr;
    if (t.empty() && XFetchName(dpy, c, &name) && name) { t = name; XFree(name); }
    return t.empty() ? "janela" : t;
}

// Ícone mais pequeno com pelo menos `want` px de lado (ou o maior que houver).
std::vector<unsigned long> pickIcon(const std::vector<unsigned long>& data, unsigned long want) {
    size_t best = data.size();
    for (size_t i = 0; i + 2 <= data.size();) {
        const unsigned long w = data[i], h = data[i + 1];
        if (!w || !h || w > 1024 || h > 1024 || i + 2 + w * h > data.size()) break;
        if (best == data.size() ||
            (data[best] < want ? w > data[best] : (w >= want && w < data[best])))
            best = i;
        i += 2 + w * h;
    }
    if (best == data.size()) return {};
    return {data.begin() + (long)best, data.begin() + (long)(best + 2 + data[best] * data[best + 1])};
}

void collect() {
    Window r, parent, *kids = nullptr; unsigned nk = 0;
    std::vector<Window> stacking;
    if (XQueryTree(dpy, root, &r, &parent, &kids, &nk)) {
        stacking.assign(kids, kids + nk);
        if (kids) XFree(kids);
    }
    const auto current = property(root, "_NET_CURRENT_DESKTOP", XA_CARDINAL, 1);
    const long here = current.empty() ? 0 : (long)current[0];
    for (unsigned long c : property(root, "_NET_CLIENT_LIST", XA_WINDOW, 1024)) {
        // Janelas de outras áreas não entram (sem a propriedade, ou em todas: entram).
        const auto desk = property(c, "_NET_WM_DESKTOP", XA_CARDINAL, 1);
        if (!desk.empty() && (long)desk[0] != here && desk[0] != 0xFFFFFFFFul) continue;
        Item it;
        it.client = it.frame = c;
        kids = nullptr;
        if (XQueryTree(dpy, c, &r, &parent, &kids, &nk)) {
            if (kids) XFree(kids);
            if (parent && parent != root) it.frame = parent;
        }
        XWindowAttributes wa{};
        if (!XGetWindowAttributes(dpy, it.frame, &wa)) continue;
        it.minimized = wa.map_state != IsViewable;
        it.w = std::max(1, wa.width); it.h = std::max(1, wa.height);
        it.visual = wa.visual;
        it.stack = (int)(std::find(stacking.begin(), stacking.end(), it.frame) - stacking.begin());
        it.title = titleOf(c);
        it.icon = pickIcon(property(c, "_NET_WM_ICON", XA_CARDINAL, 1 << 20), 48);
        items.push_back(it);
    }
    // O WM levanta a janela que recebe foco: a pilha é a ordem de uso recente.
    std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) {
        if (a.minimized != b.minimized) return !a.minimized;
        return a.stack > b.stack;
    });
}

Picture scaled(Picture p, double srcW, double srcH, int dstW, int dstH) {
    XTransform t = {{{XDoubleToFixed(srcW / dstW), 0, 0},
                     {0, XDoubleToFixed(srcH / dstH), 0},
                     {0, 0, XDoubleToFixed(1)}}};
    XRenderSetPictureTransform(dpy, p, &t);
    XRenderSetPictureFilter(dpy, p, FilterBilinear, nullptr, 0);
    return p;
}

void drawIcon(Picture dst, const Item& it, int x, int y, int size, Drawable d, GC gc) {
    if (it.icon.size() < 3) {
        if (size <= 20) ember::icon(dpy, d, gc, 6, x, y, cMuted);
        return;
    }
    const int w = (int)it.icon[0], h = (int)it.icon[1];
    std::vector<uint32_t> px((size_t)w * h);
    for (size_t i = 0; i < px.size(); ++i) {  // XRender quer alfa pré-multiplicado
        const uint32_t v = (uint32_t)it.icon[i + 2], a = v >> 24;
        px[i] = (a << 24) | ((((v >> 16) & 255) * a / 255) << 16) |
                ((((v >> 8) & 255) * a / 255) << 8) | ((v & 255) * a / 255);
    }
    Pixmap pm = XCreatePixmap(dpy, root, w, h, 32);
    GC g32 = XCreateGC(dpy, pm, 0, nullptr);
    XImage* img = XCreateImage(dpy, DefaultVisual(dpy, scr), 32, ZPixmap, 0,
                               (char*)px.data(), w, h, 32, 0);
    if (img) {
        XPutImage(dpy, pm, g32, img, 0, 0, 0, 0, w, h);
        img->data = nullptr;
        XDestroyImage(img);
        Picture src = XRenderCreatePicture(
            dpy, pm, XRenderFindStandardFormat(dpy, PictStandardARGB32), 0, nullptr);
        XRenderComposite(dpy, PictOpOver, scaled(src, w, h, size, size), None, dst, 0, 0, 0, 0,
                         x, y, size, size);
        XRenderFreePicture(dpy, src);
    }
    XFreeGC(dpy, g32);
    XFreePixmap(dpy, pm);
}

nigor_liquid::LiveWindowGlass gGlass{"switcher"};
// Painel de laca: contorno, superfície e o fio de luz no topo (ou o vidro líquido).
void panel(Drawable d, GC gc) {
    if (gGlass.paint(dpy, d, gc, lay.width, lay.height)) return;
    XSetForeground(dpy, gc, cOutline);
    XFillRectangle(dpy, d, gc, 0, 0, lay.width, lay.height);
    ember::rounded(dpy, d, gc, 1, 1, lay.width - 2, lay.height - 2, nigor_appearance::r2 - 1, cPanel);
    XSetForeground(dpy, gc, cSheen);
    XDrawLine(dpy, d, gc, nigor_appearance::r2, 1, lay.width - nigor_appearance::r2 - 1, 1);
}

// Um cartão (cabeçalho + miniatura de altura `th`) em (x, y) com largura w.
void drawCard(Picture dst, Drawable d, GC gc, const Item& it, int x, int y, int w, int th0, bool on) {
    const int cardH = kHeader + th0 + 2 * kInner;
    if (on) {
        // Escolhida: sobe um degrau de tom e leva a fita na base.
        ember::rounded(dpy, d, gc, x, y, w, cardH, nigor_appearance::r1, cCardSel);
        XSetForeground(dpy, gc, cSheen);
        XDrawLine(dpy, d, gc, x + nigor_appearance::r1, y, x + w - nigor_appearance::r1 - 1, y);
        XSetForeground(dpy, gc, cRibbon);
        XFillRectangle(dpy, d, gc, x + kInner, y + cardH + 1, w - 2 * kInner, 3);
        XSetForeground(dpy, gc, cRibbonHi);
        XDrawLine(dpy, d, gc, x + kInner, y + cardH + 1, x + w - kInner - 1, y + cardH + 1);
    }
    // cabeçalho: ícone + título truncado
    drawIcon(dst, it, x + kInner, y + (kHeader - 16) / 2 + 2, 16, d, gc);
    XSetForeground(dpy, gc, on ? cText : cMuted);
    nigor_text::draw(dpy, d, gc, font, x + kInner + 24, nigor_text::baseline(y + 2, kHeader, font),
                     nigor_text::fit(dpy, font, it.title, w - 2 * kInner - 24));
    // miniatura: cabe inteira na área, centrada
    const int ax = x + kInner, ay = y + kHeader + kInner, aw = w - 2 * kInner;
    XSetForeground(dpy, gc, cThumbBg);
    XFillRectangle(dpy, d, gc, ax, ay, aw, th0);
    if (it.minimized) {
        const int sz = std::min(64, th0 / 2);
        drawIcon(dst, it, ax + (aw - sz) / 2, ay + (th0 - sz) / 2 - 8, sz, d, gc);
        const char* label = "minimizada";
        XSetForeground(dpy, gc, cMuted);
        if (th0 > 60)
            nigor_text::draw(dpy, d, gc, font, ax + (aw - nigor_text::width(dpy, font, label)) / 2,
                             ay + th0 - 10, label);
        return;
    }
    const double k = std::min((double)aw / it.w, (double)th0 / it.h);
    const int tw = std::max(1, (int)(it.w * k)), th = std::max(1, (int)(it.h * k));
    XRenderPictureAttributes pa{};
    pa.subwindow_mode = IncludeInferiors;
    // shortcut: lê o conteúdo guardado pelo compositor (picom); sem compositor
    // as partes tapadas saem erradas — aí seria preciso XCompositeRedirect.
    XRenderPictFormat* format = XRenderFindVisualFormat(dpy, it.visual);
    if (!format) return;
    Picture src = XRenderCreatePicture(dpy, it.frame, format, CPSubwindowMode, &pa);
    XRenderComposite(dpy, PictOpOver, scaled(src, it.w, it.h, tw, th), None, dst, 0, 0, 0, 0,
                     ax + (aw - tw) / 2, ay + (th0 - th) / 2, tw, th);
    XRenderFreePicture(dpy, src);
}

// Álbum: só os cartões que cabem; guarda onde ficaram para o clique.
struct Placed { int index, x, y, w, h; };
std::vector<Placed> placed;
int albumThumb = 160;
bool sideways = false;   // álbum horizontal
void drawAlbum(Drawable d, double pos) {
    GC gc = XCreateGC(dpy, d, 0, nullptr);
    Picture dst = XRenderCreatePicture(
        dpy, d, XRenderFindVisualFormat(dpy, DefaultVisual(dpy, scr)), 0, nullptr);
    panel(d, gc);
    placed.clear();
    const int full = albumThumb * 16 / 10 + 2 * kInner;   // largura do cartão em tamanho inteiro
    const int length = sideways ? lay.width : lay.height;
    const std::vector<Slot> slots = sideways
        ? albumSlots((int)items.size(), pos, full - 2 * kInner, 2 * kInner, length)
        : albumSlots((int)items.size(), pos, albumThumb, kHeader + 2 * kInner, length);
    for (size_t i = 0; i < items.size(); ++i) {
        const Slot& s = slots[i];
        if (s.y + s.h < 8 || s.y > length - 8) continue;   // fora do painel (os das pontas saem cortados)
        const int th = (int)(albumThumb * s.scale);
        const int w = sideways ? s.h : std::max(60, (int)(full * s.scale));
        const int h = kHeader + th + 2 * kInner;
        const int x = sideways ? s.y : (lay.width - w) / 2;
        const int y = sideways ? (lay.height - h) / 2 : s.y;
        drawCard(dst, d, gc, items[i], x, y, w, th, (int)i == sel);
        placed.push_back({(int)i, x, y, w, h});
    }
    XRenderFreePicture(dpy, dst);
    XFreeGC(dpy, gc);
}

void computeLayout(const nigor_display::Rect& mon) {
    sideways = nigor_appearance::setting("window_manager", "switcher_layout") != "vertical";
    albumThumb = std::clamp(mon.h / 6, 110, 200);
    lay = Layout{};
    if (sideways) {
        lay.width = mon.w * 86 / 100;
        lay.height = kHeader + albumThumb + 2 * kInner + 2 * kPad;
    } else {
        lay.width = albumThumb * 16 / 10 + 2 * kInner + 2 * kPad;
        lay.height = mon.h * 86 / 100;
    }
}

bool anyDown(std::initializer_list<KeySym> syms) {
    char keys[32];
    XQueryKeymap(dpy, keys);
    for (KeySym ks : syms) {
        const KeyCode kc = XKeysymToKeycode(dpy, ks);
        if (kc && (keys[kc / 8] & (1 << (kc % 8)))) return true;
    }
    return false;
}
bool altDown() { return anyDown({XK_Alt_L, XK_Alt_R, XK_Meta_L}); }

int activate() {
    XUngrabKeyboard(dpy, CurrentTime);
    XUngrabPointer(dpy, CurrentTime);
    XEvent ev{};
    ev.xclient.type = ClientMessage;
    ev.xclient.window = items[sel].client;
    ev.xclient.message_type = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = 2;
    XSendEvent(dpy, root, False, SubstructureRedirectMask | SubstructureNotifyMask, &ev);
    XSync(dpy, False);
    return 0;
}

int dump(const char* path) {
    Pixmap pm = XCreatePixmap(dpy, root, lay.width, lay.height, DefaultDepth(dpy, scr));
    drawAlbum(pm, sel);
    XImage* img = XGetImage(dpy, pm, 0, 0, lay.width, lay.height, AllPlanes, ZPixmap);
    FILE* f = img ? fopen(path, "wb") : nullptr;
    if (!f) return 1;
    fprintf(f, "P6\n%d %d\n255\n", lay.width, lay.height);
    for (int y = 0; y < lay.height; ++y)
        for (int x = 0; x < lay.width; ++x) {
            const unsigned long p = XGetPixel(img, x, y);
            fputc((p >> 16) & 255, f); fputc((p >> 8) & 255, f); fputc(p & 255, f);
        }
    fclose(f);
    return 0;
}

int selftest() {
    int fails = 0;
    auto check = [&](bool ok, const char* what) {
        printf("  %s %s\n", ok ? "OK  " : "FAIL", what);
        if (!ok) fails++;
    };
    check(latin1("Defini\xC3\xA7\xC3\xB5" "es") == "Defini\xE7\xF5" "es", "UTF-8 acentuado -> Latin-1");
    check(latin1("a\xE2\x82\xAC" "b") == "a?b", "fora de Latin-1 vira '?'");
    check(latin1("x\xC3") == "x?", "UTF-8 truncado não lê fora do texto");
    check(nigor_text::utf8("Defini\xE7\xF5" "es") == "Defini\xC3\xA7\xC3\xB5" "es",
          "título antigo em Latin-1 é convertido para UTF-8");
    check(nigor_text::utf8("a\xC3\xA7\xC3\xA3o") == "a\xC3\xA7\xC3\xA3o", "UTF-8 válido fica intacto");
    const Layout one = layoutCards({200}, 100, 1000);
    check(one.cards.size() == 1 && one.cards[0].x == kPad && one.width == 200 + 2 * kInner + 2 * kPad,
          "um cartão: margens do painel");
    const Layout wrap = layoutCards({300, 300, 300}, 100, 700);
    check(wrap.cards[2].y > wrap.cards[0].y && wrap.cards[1].y == wrap.cards[0].y,
          "terceiro cartão passa para a segunda linha");
    check(wrap.cards[2].x > wrap.cards[0].x, "linha incompleta fica centrada");
    const auto al = albumSlots(7, 3.0, 200, kHeader + 2 * kInner, 1000);
    check(al[3].scale == 1.0 && std::abs(al[3].y + al[3].h / 2 - 500) <= 1, "álbum: o escolhido fica a meio, em tamanho inteiro");
    check(al[2].scale < al[3].scale && al[1].scale < al[2].scale && al[0].scale < al[1].scale &&
          al[4].scale == al[2].scale && al[6].scale == al[0].scale, "álbum: encolhe por igual para cima e para baixo");
    check(al[2].y + al[2].h <= al[3].y && al[3].y + al[3].h <= al[4].y, "álbum: os cartões não se sobrepõem");
    const auto mid = albumSlots(7, 3.5, 200, kHeader + 2 * kInner, 1000);
    check(mid[3].scale == mid[4].scale && mid[3].scale < 1.0, "álbum: a meio do deslize os dois vizinhos têm o mesmo tamanho");
    check(albumSlots(0, 0, 200, 0, 1000).empty() && albumScale(50) == 0.3, "álbum: vazio e escala mínima");
    check(pickIcon({16, 16}, 48).empty(), "ícone com dados em falta é ignorado");
    std::vector<unsigned long> two(2 + 1 + 2 + 4, 0);
    two[0] = 1; two[1] = 1; two[3] = 2; two[4] = 2;
    check(pickIcon(two, 2).size() == 6, "escolhe o ícone que chega ao tamanho pedido");
    printf("switcher selftest: %d falhas\n", fails);
    return fails ? 1 : 0;
}

// ---------- vista geral das áreas de trabalho (Super+Tab) ----------
// Um cartão por área com o esquema das suas janelas (retângulos à escala do ecrã,
// com o título) e um cartão "+" que cria uma área nova. Enter ou clique muda de
// área; Esc fecha. Pede tudo ao nigor-wm pelas mensagens EWMH.
struct Sketch { int desktop = 0, x = 0, y = 0, w = 1, h = 1; std::string title; };

void sendRoot(const char* name, long value) {
    XEvent e{};
    e.xclient.type = ClientMessage;
    e.xclient.window = root;
    e.xclient.message_type = XInternAtom(dpy, name, False);
    e.xclient.format = 32;
    e.xclient.data.l[0] = value;
    e.xclient.data.l[1] = CurrentTime;
    XSendEvent(dpy, root, False, SubstructureRedirectMask | SubstructureNotifyMask, &e);
    XFlush(dpy);
}

int workspaces() {
    const auto cur = property(root, "_NET_CURRENT_DESKTOP", XA_CARDINAL, 1);
    const auto num = property(root, "_NET_NUMBER_OF_DESKTOPS", XA_CARDINAL, 1);
    const int current = cur.empty() ? 0 : (int)cur[0];
    const int count = std::max(1, num.empty() ? 1 : (int)num[0]);
    std::vector<Sketch> sketches;
    for (unsigned long c : property(root, "_NET_CLIENT_LIST", XA_WINDOW, 1024)) {
        const auto desk = property(c, "_NET_WM_DESKTOP", XA_CARDINAL, 1);
        const auto state = property(c, "WM_STATE", XInternAtom(dpy, "WM_STATE", False), 1);
        if (!state.empty() && state[0] == 3) continue;          // minimizada: não aparece no esquema
        Window r, parent, *kids = nullptr; unsigned nk = 0;
        Window frame = c;
        if (XQueryTree(dpy, c, &r, &parent, &kids, &nk)) {
            if (kids) XFree(kids);
            if (parent && parent != root) frame = parent;
        }
        XWindowAttributes wa{};
        if (!XGetWindowAttributes(dpy, frame, &wa)) continue;
        sketches.push_back({desk.empty() ? 0 : (int)desk[0], wa.x, wa.y, std::max(1, wa.width),
                            std::max(1, wa.height), titleOf(c)});
    }

    const auto mon = nigor_display::primary(dpy);
    const int cards = count + 1;   // + o cartão "Nova área"
    int thumbW = 0;
    for (thumbH = std::clamp(mon.h / 5, 90, 220);; thumbH = thumbH * 4 / 5) {
        thumbW = thumbH * mon.w / std::max(1, mon.h);
        lay = layoutCards(std::vector<int>((size_t)cards, thumbW), thumbH, mon.w * 85 / 100);
        if (lay.height <= mon.h * 85 / 100 || thumbH < 60) break;
    }
    sel = current;
    const int cardH = kHeader + thumbH + 2 * kInner;

    XSetWindowAttributes sa{};
    sa.override_redirect = True;
    sa.background_pixel = cPanel;
    sa.event_mask = KeyPressMask | ButtonPressMask | ExposureMask;
    Window win = XCreateWindow(dpy, root, mon.x + (mon.w - lay.width) / 2, mon.y + (mon.h - lay.height) / 2,
                               lay.width, lay.height, 0, CopyFromParent, InputOutput, CopyFromParent,
                               CWOverrideRedirect | CWBackPixel | CWEventMask, &sa);
    XStoreName(dpy, win, "NigorOS - areas de trabalho");
    const Atom lock = XInternAtom(dpy, "_NIGOR_WORKSPACES", False);
    XSetSelectionOwner(dpy, lock, win, CurrentTime);
    Pixmap mask = XCreatePixmap(dpy, win, lay.width, lay.height, 1);
    GC mgc = XCreateGC(dpy, mask, 0, nullptr);
    XSetForeground(dpy, mgc, 0);
    XFillRectangle(dpy, mask, mgc, 0, 0, lay.width, lay.height);
    ember::rounded(dpy, mask, mgc, 0, 0, lay.width, lay.height, nigor_appearance::r2, 1);
    XShapeCombineMask(dpy, win, ShapeBounding, 0, 0, mask, ShapeSet);
    XFreeGC(dpy, mgc);
    XFreePixmap(dpy, mask);
    XMapRaised(dpy, win);
    XSync(dpy, False);
    // O atalho ainda pode ter o teclado agarrado: insiste até 3 s.
    for (int tries = 0; XGrabKeyboard(dpy, win, True, GrabModeAsync, GrabModeAsync, CurrentTime) != GrabSuccess; ++tries) {
        if (tries > 600) return 1;
        usleep(5000);
    }
    XGrabPointer(dpy, win, False, ButtonPressMask, GrabModeAsync, GrabModeAsync, None, None, CurrentTime);

    auto choose = [&](int i) {
        if (i == count) {                     // "+": cria e muda para ela
            sendRoot("_NET_NUMBER_OF_DESKTOPS", count + 1);
            sendRoot("_NET_CURRENT_DESKTOP", count);
        } else if (i != current) {
            sendRoot("_NET_CURRENT_DESKTOP", i);
        }
        return 0;
    };
    auto paint = [&](Drawable d) {
        GC gc = XCreateGC(dpy, d, 0, nullptr);
        panel(d, gc);
        for (int i = 0; i < cards; ++i) {
            const Card& c = lay.cards[(size_t)i];
            const bool on = i == sel;
            if (on) {
                ember::rounded(dpy, d, gc, c.x, c.y, c.w, cardH, nigor_appearance::r1, cCardSel);
                XSetForeground(dpy, gc, cRibbon);
                XFillRectangle(dpy, d, gc, c.x + kInner, c.y + cardH + 1, c.w - 2 * kInner, 3);
                XSetForeground(dpy, gc, cRibbonHi);
                XDrawLine(dpy, d, gc, c.x + kInner, c.y + cardH + 1, c.x + c.w - kInner - 1, c.y + cardH + 1);
            }
            std::string head = i == count ? "Nova área" : "Área " + std::to_string(i + 1);
            if (i == current) head += " · atual";
            XSetForeground(dpy, gc, on ? cText : cMuted);
            nigor_text::draw(dpy, d, gc, font, c.x + kInner, nigor_text::baseline(c.y + 2, kHeader, font),
                             nigor_text::fit(dpy, font, head, c.w - 2 * kInner));
            const int ax = c.x + kInner, ay = c.y + kHeader + kInner, aw = c.w - 2 * kInner;
            XSetForeground(dpy, gc, cThumbBg);
            XFillRectangle(dpy, d, gc, ax, ay, aw, thumbH);
            if (i == count) {                 // o "+" desenhado, não uma letra
                const int cx = ax + aw / 2, cy = ay + thumbH / 2, arm = std::min(aw, thumbH) / 6;
                XSetForeground(dpy, gc, on ? cText : cMuted);
                XSetLineAttributes(dpy, gc, 3, LineSolid, CapRound, JoinRound);
                XDrawLine(dpy, d, gc, cx - arm, cy, cx + arm, cy);
                XDrawLine(dpy, d, gc, cx, cy - arm, cx, cy + arm);
                XSetLineAttributes(dpy, gc, 0, LineSolid, CapButt, JoinMiter);
                continue;
            }
            int shown = 0;
            for (const Sketch& k : sketches) {
                if (k.desktop != i) continue;
                ++shown;
                const int x = ax + (k.x - mon.x) * aw / mon.w, y = ay + (k.y - mon.y) * thumbH / mon.h;
                const int w = std::max(6, k.w * aw / mon.w), h = std::max(6, k.h * thumbH / mon.h);
                XSetForeground(dpy, gc, cOutline);
                XFillRectangle(dpy, d, gc, x, y, w, h);
                XSetForeground(dpy, gc, cCardSel);
                XFillRectangle(dpy, d, gc, x + 1, y + 1, std::max(1, w - 2), std::max(1, h - 2));
                if (h > font.height() + 4 && w > 24) {
                    XSetForeground(dpy, gc, cText);
                    nigor_text::draw(dpy, d, gc, font, x + 4, y + 2 + font.ascent,
                                     nigor_text::fit(dpy, font, k.title, w - 8));
                }
            }
            if (!shown) {
                const std::string empty = "Sem janelas";
                XSetForeground(dpy, gc, cMuted);
                nigor_text::draw(dpy, d, gc, font, ax + (aw - nigor_text::width(dpy, font, empty)) / 2,
                                 nigor_text::baseline(ay, thumbH, font), empty);
            }
        }
        XFreeGC(dpy, gc);
    };

    Pixmap buf = XCreatePixmap(dpy, win, lay.width, lay.height, DefaultDepth(dpy, scr));
    GC gc = XCreateGC(dpy, win, 0, nullptr);
    bool dirty = true;
    for (;;) {
        if (gGlass.due(dpy, win, nigor_appearance::r2)) {
            cMuted = ember::color(dpy, gGlass.dim(nigor_appearance::tokens(nigor_appearance::light()).textDim));
            dirty = true;
        }
        if (dirty && !XPending(dpy)) {
            paint(buf);
            XCopyArea(dpy, buf, win, gc, 0, 0, lay.width, lay.height, 0, 0);
            XFlush(dpy);
            dirty = false;
        }
        if (gGlass.wait() >= 0 && !XPending(dpy)) {
            pollfd fd{ConnectionNumber(dpy), POLLIN, 0};
            if (poll(&fd, 1, gGlass.wait()) <= 0) continue;
        }
        XEvent ev;
        XNextEvent(dpy, &ev);
        gGlass.event(ev);
        if (ev.type == Expose) dirty = true;
        else if (ev.type == KeyPress) {
            const KeySym ks = XLookupKeysym(&ev.xkey, 0);
            int step = 0;
            if (ks == XK_Tab) step = (ev.xkey.state & ShiftMask) ? -1 : 1;
            else if (ks == XK_ISO_Left_Tab || ks == XK_Left || ks == XK_Up) step = -1;
            else if (ks == XK_Right || ks == XK_Down) step = 1;
            else if (ks == XK_Return || ks == XK_KP_Enter || ks == XK_space) return choose(sel);
            else if (ks == XK_Escape) return 0;
            if (step) { sel = (sel + step + cards) % cards; dirty = true; }
        } else if (ev.type == ButtonPress) {
            for (int i = 0; i < cards; ++i) {
                const Card& c = lay.cards[(size_t)i];
                if (ev.xbutton.x >= c.x && ev.xbutton.x < c.x + c.w && ev.xbutton.y >= c.y &&
                    ev.xbutton.y < c.y + cardH)
                    return choose(i);
            }
            return 0;   // clique fora dos cartões fecha
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    bool reverse = false;
    const char* dumpPath = nullptr;
    bool overview = false;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--selftest")) return selftest();
        if (!strcmp(argv[i], "--reverse")) reverse = true;
        if (!strcmp(argv[i], "--workspaces")) overview = true;
        if (!strcmp(argv[i], "--dump") && i + 1 < argc) dumpPath = argv[++i];
    }
    dpy = XOpenDisplay(nullptr);
    if (!dpy) { fprintf(stderr, "nigor-switcher: sem display\n"); return 1; }
    scr = DefaultScreen(dpy);
    root = RootWindow(dpy, scr);
    XSetErrorHandler(ignoreErrors);

    // Uma só instância: um segundo Alt+Tab enquanto esta vive é tratado por ela.
    const Atom lock = XInternAtom(dpy, "_NIGOR_SWITCHER", False);
    if (!dumpPath && XGetSelectionOwner(dpy, lock) != None) return 0;

    if (!overview) collect();
    if (!overview && items.empty()) return 0;
    const int n = (int)items.size();
    // Shift premido conta como --reverse: o atalho pode chegar pelo mesmo comando.
    reverse = reverse || anyDown({XK_Shift_L, XK_Shift_R});
    sel = n == 1 ? 0 : reverse ? n - 1 : 1;

    const bool light = nigor_appearance::light();
    const nigor_appearance::Tokens& tk = nigor_appearance::tokens(light);
    cPanel = ember::color(dpy, tk.surface);
    cCardSel = ember::color(dpy, tk.raised);
    cOutline = ember::color(dpy, tk.outline);
    cSheen = ember::color(dpy, tk.sheen);
    // Corpo da fita: a cor de destaque do utilizador, como na barra.
    const std::string accent = nigor_appearance::setting("appearance", "accent_color");
    cRibbon = ember::color(dpy, accent.empty() ? tk.accentFill : accent.c_str());
    cRibbonHi = ember::color(dpy, tk.accent);
    cText = ember::color(dpy, tk.text);
    cMuted = ember::color(dpy, tk.textDim);
    cThumbBg = ember::color(dpy, tk.sunken);
    const std::string fs = nigor_appearance::setting("appearance", "font_size");
    font = nigor_text::open(dpy, fs.empty() ? 12 : atoi(fs.c_str()));

    if (overview) {
        // Segundo Super+Tab com a vista aberta: a primeira trata dele (ignora).
        if (XGetSelectionOwner(dpy, XInternAtom(dpy, "_NIGOR_WORKSPACES", False)) != None) return 0;
        return workspaces();
    }
    const auto mon = nigor_display::primary(dpy);
    computeLayout(mon);
    if (dumpPath) return dump(dumpPath);

    // Toque rápido: Alt já foi largado, troca sem mostrar nada.
    if (!altDown()) return activate();

    XSetWindowAttributes sa{};
    sa.override_redirect = True;
    sa.background_pixel = cPanel;
    sa.event_mask = KeyPressMask | KeyReleaseMask | ButtonPressMask | ExposureMask;
    Window win = XCreateWindow(dpy, root, sideways ? mon.x + (mon.w - lay.width) / 2 : mon.x + 12,
                               mon.y + (mon.h - lay.height) / 2, lay.width, lay.height, 0,
                               CopyFromParent, InputOutput, CopyFromParent,
                               CWOverrideRedirect | CWBackPixel | CWEventMask, &sa);
    XSetSelectionOwner(dpy, lock, win, CurrentTime);
    Pixmap mask = XCreatePixmap(dpy, win, lay.width, lay.height, 1);
    GC mgc = XCreateGC(dpy, mask, 0, nullptr);
    XSetForeground(dpy, mgc, 0);
    XFillRectangle(dpy, mask, mgc, 0, 0, lay.width, lay.height);
    ember::rounded(dpy, mask, mgc, 0, 0, lay.width, lay.height, nigor_appearance::r2, 1);
    XShapeCombineMask(dpy, win, ShapeBounding, 0, 0, mask, ShapeSet);
    XFreeGC(dpy, mgc);
    XFreePixmap(dpy, mask);
    XMapRaised(dpy, win);
    XSync(dpy, False);

    // O atalho do nigor-hotkeys ainda segura o teclado enquanto Tab está em
    // baixo: insiste até o conseguir (ou até Alt ser largado).
    for (int tries = 0;; ++tries) {
        if (XGrabKeyboard(dpy, win, True, GrabModeAsync, GrabModeAsync, CurrentTime) == GrabSuccess)
            break;
        if (!altDown() || tries > 600) return activate();
        usleep(5000);
    }
    XGrabPointer(dpy, win, False, ButtonPressMask, GrabModeAsync, GrabModeAsync, None, None,
                 CurrentTime);
    if (!altDown()) return activate();

    Pixmap buf = XCreatePixmap(dpy, win, lay.width, lay.height, DefaultDepth(dpy, scr));
    GC gc = XCreateGC(dpy, win, 0, nullptr);
    bool dirty = true;
    double pos = sel;          // posição mostrada no álbum; desliza até `sel`
    Time lastWheel = 0;
    for (;;) {
        if (gGlass.due(dpy, win, nigor_appearance::r2)) {
            cMuted = ember::color(dpy, gGlass.dim(nigor_appearance::tokens(nigor_appearance::light()).textDim));
            dirty = true;
        }
        if (dirty && !XPending(dpy)) {
            drawAlbum(buf, pos);
            XCopyArea(dpy, buf, win, gc, 0, 0, lay.width, lay.height, 0, 0);
            XFlush(dpy);
            dirty = false;
        }
        // A deslizar: um quadro a cada ~16 ms sem ficar preso à espera de eventos.
        if (pos != sel && !XPending(dpy)) {
            pollfd fd{ConnectionNumber(dpy), POLLIN, 0};
            if (poll(&fd, 1, gGlass.wait() < 0 ? 16 : std::min(16, gGlass.wait())) == 0) {
                pos += (sel - pos) * 0.3;
                if (std::fabs(sel - pos) < 0.02) pos = sel;
                dirty = true;
                continue;
            }
        }
        if (gGlass.wait() >= 0 && !XPending(dpy)) {
            pollfd fd{ConnectionNumber(dpy), POLLIN, 0};
            if (poll(&fd, 1, gGlass.wait()) <= 0) continue;
        }
        XEvent ev;
        XNextEvent(dpy, &ev);
        gGlass.event(ev);
        if (ev.type == Expose) {
            dirty = true;
        } else if (ev.type == KeyPress) {
            const KeySym ks = XLookupKeysym(&ev.xkey, 0);
            int step = 0;
            if (ks == XK_Tab || ks == XK_ISO_Left_Tab) step = (ev.xkey.state & ShiftMask) ? -1 : 1;
            else if (ks == XK_Right || ks == XK_Down) step = 1;
            else if (ks == XK_Left || ks == XK_Up) step = -1;
            else if (ks == XK_Return) return activate();
            else if (ks == XK_Escape) return 0;
            if (step) { sel = (sel + step + n) % n; dirty = true; }
        } else if (ev.type == KeyRelease) {
            const KeySym ks = XLookupKeysym(&ev.xkey, 0);
            if (ks == XK_Alt_L || ks == XK_Alt_R || ks == XK_Meta_L) return activate();
        } else if (ev.type == ButtonPress && (ev.xbutton.button == Button4 || ev.xbutton.button == Button5)) {
            // Roda do rato e dois dedos no touchpad (chegam como botões 4/5). O touchpad
            // manda muitos seguidos: um passo a cada 70 ms, sem dar a volta nos extremos.
            if (ev.xbutton.time - lastWheel >= 70) {
                lastWheel = ev.xbutton.time;
                sel = std::clamp(sel + (ev.xbutton.button == Button5 ? 1 : -1), 0, n - 1);
                dirty = true;
            }
        } else if (ev.type == ButtonPress && ev.xbutton.button == Button1) {
            for (const Placed& c : placed)
                if (ev.xbutton.x >= c.x && ev.xbutton.x < c.x + c.w && ev.xbutton.y >= c.y &&
                    ev.xbutton.y < c.y + c.h) {
                    sel = c.index;
                    return activate();
                }
            return 0;  // clique fora dos cartões cancela
        }
    }
}

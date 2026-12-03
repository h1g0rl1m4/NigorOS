// nigor-osd — indicador de volume/brilho das teclas do teclado.
//
// uso: nigor-osd volume|brilho [PERCENTAGEM]
//      sem percentagem lê o valor atual (pactl / nigor-brightness get).
//      nigor-osd --selftest
// Toques seguidos atualizam o mesmo indicador em vez de abrir outro: o novo
// processo escreve o estado na janela que já está aberta e sai.
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/extensions/shape.h>

#include "appearance.h"
#include "display_geometry.h"
#include "ember.h"
#include "dynamic_glass.h"
#include "text.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <poll.h>
#include <string>

namespace {

struct State { bool brightness = false; int percent = 0; bool muted = false; };

std::string run(const char* cmd) {
    std::string out;
    if (FILE* p = popen(cmd, "r")) {
        char buf[256];
        while (fgets(buf, sizeof buf, p)) out += buf;
        pclose(p);
    }
    return out;
}

// «Volume: front-left: 32768 /  50% / -18.06 dB, front-right: ... / 52% / ...»
// O maior canal, como o deslizador do painel de som.
int parseVolume(const std::string& s) {
    int best = -1;
    for (size_t i = s.find('%'); i != std::string::npos; i = s.find('%', i + 1)) {
        size_t b = i;
        while (b > 0 && std::isdigit(static_cast<unsigned char>(s[b - 1]))) --b;
        if (b < i) best = std::max(best, std::atoi(s.c_str() + b));
    }
    return best;
}
bool parseMuted(const std::string& s) { return s.find("yes") != std::string::npos; }
int parseBrightness(const std::string& s) {  // «0.50»
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    return end == s.c_str() ? -1 : static_cast<int>(v * 100 + 0.5);
}

State read(bool brightness) {
    State st{brightness, 0, false};
    if (brightness) st.percent = parseBrightness(run("/nigor/bin/nigor-brightness get 2>/dev/null"));
    else {
        st.percent = parseVolume(run("pactl get-sink-volume @DEFAULT_SINK@ 2>/dev/null"));
        st.muted = parseMuted(run("pactl get-sink-mute @DEFAULT_SINK@ 2>/dev/null"));
    }
    return st;
}

std::string encode(const State& s) {
    return std::string(s.brightness ? "b " : "v ") + std::to_string(s.percent) + (s.muted ? " 1" : " 0");
}
bool decode(const std::string& v, State& s) {
    char k = 0; int p = 0, m = 0;
    if (std::sscanf(v.c_str(), "%c %d %d", &k, &p, &m) != 3 || (k != 'b' && k != 'v')) return false;
    s = {k == 'b', std::clamp(p, 0, 999), m != 0};
    return true;
}

// Altifalante (com X se mudo, ondas conforme o nível) e sol, 20x20.
void glyph(Display* d, Drawable w, GC gc, const State& s, int x, int y, unsigned long fg, unsigned long dim) {
    XSetForeground(d, gc, fg);
    XSetLineAttributes(d, gc, 2, LineSolid, CapRound, JoinRound);
    if (s.brightness) {
        XDrawArc(d, w, gc, x + 6, y + 6, 8, 8, 0, 360 * 64);
        static const int ray[8][4] = {{10,0,10,3},{10,17,10,20},{0,10,3,10},{17,10,20,10},
                                      {3,3,5,5},{15,15,17,17},{3,17,5,15},{15,5,17,3}};
        for (const auto& r : ray) XDrawLine(d, w, gc, x + r[0], y + r[1], x + r[2], y + r[3]);
    } else {
        XPoint body[] = {{short(x+1),short(y+7)},{short(x+5),short(y+7)},{short(x+10),short(y+2)},
                         {short(x+10),short(y+18)},{short(x+5),short(y+13)},{short(x+1),short(y+13)}};
        XFillPolygon(d, w, gc, body, 6, Convex, CoordModeOrigin);
        if (s.muted || s.percent == 0) {
            XSetForeground(d, gc, dim);
            XDrawLine(d, w, gc, x + 13, y + 7, x + 19, y + 13);
            XDrawLine(d, w, gc, x + 19, y + 7, x + 13, y + 13);
        } else {
            XDrawArc(d, w, gc, x + 8, y + 6, 6, 8, -60 * 64, 120 * 64);
            if (s.percent > 33) XDrawArc(d, w, gc, x + 7, y + 3, 11, 14, -60 * 64, 120 * 64);
            if (s.percent > 66) XDrawArc(d, w, gc, x + 6, y, 16, 20, -60 * 64, 120 * 64);
        }
    }
    XSetLineAttributes(d, gc, 0, LineSolid, CapButt, JoinMiter);
}

int selftest() {
    int fail = 0;
    auto check = [&](bool ok, const char* what) { std::printf("%s %s\n", ok ? "PASS" : "FAIL", what); fail += !ok; };
    check(parseVolume("Volume: front-left: 32768 /  50% / -18.06 dB,   front-right: 34078 /  52% / -17 dB") == 52, "volume: maior canal");
    check(parseVolume("Volume: mono: 0 /   0% / -inf dB") == 0, "volume: zero");
    check(parseVolume("") == -1, "volume: sem pactl");
    check(parseMuted("Mute: yes\n") && !parseMuted("Mute: no\n"), "mudo");
    check(parseBrightness("0.50\n") == 50 && parseBrightness("1.00") == 100, "brilho");
    check(parseBrightness("") == -1, "brilho: sem valor");
    State s{};
    check(decode(encode({true, 70, false}), s) && s.brightness && s.percent == 70 && !s.muted, "estado: ida e volta brilho");
    check(decode(encode({false, 0, true}), s) && !s.brightness && s.muted, "estado: ida e volta mudo");
    check(!decode("x 1 1", s) && !decode("", s), "estado: rejeita lixo");
    std::printf("SUMMARY %d PASS %d FAIL\n", 9 - fail, fail);
    return fail != 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc > 1 && !std::strcmp(argv[1], "--selftest")) return selftest();
    const bool brightness = argc > 1 && (!std::strcmp(argv[1], "brilho") || !std::strcmp(argv[1], "brightness"));
    if (argc < 2 || (!brightness && std::strcmp(argv[1], "volume"))) {
        std::fprintf(stderr, "uso: nigor-osd volume|brilho [PERCENTAGEM]\n");
        return 2;
    }
    State st = argc > 2 ? State{brightness, std::clamp(std::atoi(argv[2]), 0, 999), false} : read(brightness);
    if (st.percent < 0) return 1;  // sem valor para mostrar (sem pactl ou sem retroiluminação)

    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) return 1;
    const Window root = DefaultRootWindow(dpy);
    const Atom owner = XInternAtom(dpy, "_NIGOR_OSD", False);
    const Atom prop = XInternAtom(dpy, "_NIGOR_OSD_STATE", False);
    const std::string msg = encode(st);

    // Já há um aberto: passa-lhe o estado e sai.
    // shortcut: se o aberto fechar entre estas duas linhas, este toque não aparece; inofensivo.
    if (const Window other = XGetSelectionOwner(dpy, owner); other != None) {
        XChangeProperty(dpy, other, prop, XA_STRING, 8, PropModeReplace,
                        reinterpret_cast<const unsigned char*>(msg.c_str()), static_cast<int>(msg.size()));
        XCloseDisplay(dpy);
        return 0;
    }

    using namespace nigor_appearance;
    const Tokens& t = tokens(light());
    const std::string fs = setting("appearance", "font_size");
    nigor_text::Font font = nigor_text::open(dpy, std::clamp(fs.empty() ? 13 : std::atoi(fs.c_str()), 10, 20));
    if (!font) return 1;

    const auto mon = nigor_display::primary(dpy);
    const int numW = nigor_text::width(dpy, font, "100%");
    const int w = 300, h = std::max(52, font.height() + 2 * s4);
    const int x = mon.x + (mon.w - w) / 2;
    const int y = mon.y + mon.h - h - 96;   // acima da barra, como o nigor-toast

    XSetWindowAttributes attrs{};
    attrs.override_redirect = True;
    attrs.event_mask = ExposureMask | ButtonPressMask | PropertyChangeMask;
    const Window win = XCreateWindow(dpy, root, x, y, w, h, 0, CopyFromParent, InputOutput, CopyFromParent,
                                     CWOverrideRedirect | CWEventMask, &attrs);
    XStoreName(dpy, win, "NigorOS - indicador");
    XClassHint hint{const_cast<char*>("nigor-osd"), const_cast<char*>("NigorOsd")};
    XSetClassHint(dpy, win, &hint);
    XSetSelectionOwner(dpy, owner, win, CurrentTime);

    const Pixmap mask = XCreatePixmap(dpy, win, w, h, 1);
    const GC mgc = XCreateGC(dpy, mask, 0, nullptr);
    XSetForeground(dpy, mgc, 0);
    XFillRectangle(dpy, mask, mgc, 0, 0, w, h);
    ember::rounded(dpy, mask, mgc, 0, 0, w, h, r2, 1);
    XShapeCombineMask(dpy, win, ShapeBounding, 0, 0, mask, ShapeSet);
    XFreeGC(dpy, mgc);
    XFreePixmap(dpy, mask);

    const Pixmap buf = XCreatePixmap(dpy, win, w, h, DefaultDepth(dpy, DefaultScreen(dpy)));
    const GC gc = XCreateGC(dpy, win, 0, nullptr);
    const unsigned long cOutline = ember::color(dpy, t.outline), cRaised = ember::color(dpy, t.raised),
        cSheen = ember::color(dpy, t.sheen), cAccent = ember::color(dpy, t.accent), cText = ember::color(dpy, t.text),
        cSunken = ember::color(dpy, t.sunken);
    nigor_liquid::LiveWindowGlass glass{"osd"};
    auto paint = [&] {
        const unsigned long cDim = ember::color(dpy, glass.dim(t.textDim));
        if (!glass.paint(dpy, buf, gc, w, h)) {
            ember::rounded(dpy, buf, gc, 0, 0, w, h, r2, cOutline);
            ember::rounded(dpy, buf, gc, 1, 1, w - 2, h - 2, r2 - 1, cRaised);
            XSetForeground(dpy, gc, cSheen);
            XDrawLine(dpy, buf, gc, r2, 1, w - r2 - 1, 1);
        }
        const bool off = !st.brightness && st.muted;
        glyph(dpy, buf, gc, st, s4, (h - 20) / 2, off ? cDim : cText, cDim);
        const int railX = s4 + 20 + s3, railW = w - railX - s3 - numW - s4, railH = 6, railY = (h - railH) / 2;
        ember::rounded(dpy, buf, gc, railX, railY, railW, railH, railH / 2, cSunken);
        const int fill = railW * std::min(st.percent, 100) / 100;
        if (fill > 0) ember::rounded(dpy, buf, gc, railX, railY, std::max(fill, railH), railH, railH / 2, off ? cDim : cAccent);
        const std::string num = off ? "Mudo" : std::to_string(st.percent) + "%";
        XSetForeground(dpy, gc, off ? cDim : cText);
        nigor_text::draw(dpy, buf, gc, font, w - s4 - nigor_text::width(dpy, font, num), nigor_text::baseline(0, h, font), num);
        XCopyArea(dpy, buf, win, gc, 0, 0, w, h, 0, 0);
        XFlush(dpy);
    };
    XMapRaised(dpy, win);

    using clock = std::chrono::steady_clock;
    const auto shown = std::chrono::milliseconds(1500);
    auto until = clock::now() + shown;
    for (bool open = true; open && clock::now() < until;) {
        while (XPending(dpy)) {
            XEvent e;
            XNextEvent(dpy, &e);
            glass.event(e);
            if (e.type == Expose && e.xexpose.count == 0) paint();
            if (e.type == ButtonPress || e.type == SelectionClear) open = false;
            if (e.type == PropertyNotify && e.xproperty.atom == prop && e.xproperty.state == PropertyNewValue) {
                Atom type; int format; unsigned long n, left; unsigned char* data = nullptr;
                if (XGetWindowProperty(dpy, win, prop, 0, 64, False, XA_STRING, &type, &format, &n, &left, &data) == Success && data) {
                    if (decode(std::string(reinterpret_cast<char*>(data), n), st)) { paint(); XRaiseWindow(dpy, win); until = clock::now() + shown; }
                    XFree(data);
                }
            }
        }
        pollfd p{ConnectionNumber(dpy), POLLIN, 0};
        if (glass.due(dpy, win, r2)) paint();
        poll(&p, 1, glass.wait() < 0 ? 100 : std::min(100, glass.wait()));
    }
    XCloseDisplay(dpy);
    return 0;
}

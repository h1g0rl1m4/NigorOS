// nigor-clip — histórico da área de transferência do NigorOS (Super+V), como no Windows.
//
// uso: nigor-clip            serviço da sessão: guarda o texto copiado (só em memória)
//      nigor-clip --mostrar  abre a lista no serviço em execução (Super+V)
//      nigor-clip --selftest
//
// Privacidade: nada vai para disco; até 25 entradas de texto (máx. 100 KB cada); o que os
// gestores de palavras-passe marcam (x-kde-passwordManagerHint) não entra no histórico.
// Escolher uma entrada torna o NigorOS dono da área de transferência com esse texto.
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/extensions/Xfixes.h>

#include "appearance.h"
#include "display_geometry.h"
#include "ember.h"
#include "dynamic_glass.h"
#include "text.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <deque>
#include <poll.h>
#include <string>
#include <vector>

namespace {

constexpr size_t kMax = 25, kMaxBytes = 100 * 1024;

// Guarda no topo; repetido sobe; vazio ou só espaços não entra. Devolve true se mudou.
bool remember(std::deque<std::string>& h, const std::string& text) {
    if (text.empty() || text.size() > kMaxBytes || text.find_first_not_of(" \t\r\n") == std::string::npos) return false;
    h.erase(std::remove(h.begin(), h.end(), text), h.end());
    h.push_front(text);
    while (h.size() > kMax) h.pop_back();
    return true;
}
// Uma linha para mostrar: espaços em branco seguidos viram um só.
std::string preview(const std::string& s) {
    std::string out;
    bool space = false;
    for (char c : s) {
        if (c == '\n' || c == '\r' || c == '\t' || c == ' ') { space = !out.empty(); continue; }
        if (space) { out += ' '; space = false; }
        out += c;
        if (out.size() > 300) break;
    }
    return out;
}

int selftest() {
    int fail = 0, total = 0;
    auto check = [&](bool ok, const char* what) { ++total; std::printf("%s %s\n", ok ? "PASS" : "FAIL", what); fail += !ok; };
    std::deque<std::string> h;
    remember(h, "a"); remember(h, "b"); remember(h, "a");
    check(h.size() == 2 && h[0] == "a" && h[1] == "b", "repetido sobe sem duplicar");
    check(!remember(h, "  \n ") && !remember(h, ""), "vazio não entra");
    check(!remember(h, std::string(kMaxBytes + 1, 'x')), "texto enorme não entra");
    for (int i = 0; i < 40; ++i) remember(h, std::to_string(i));
    check(h.size() == kMax && h[0] == "39", "máximo de 25");
    check(preview("  linha 1\n\n  linha 2\t fim ") == "linha 1 linha 2 fim", "pré-visualização numa linha");
    std::printf("SUMMARY %d PASS %d FAIL\n", total - fail, fail);
    return fail != 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1 && !std::strcmp(argv[1], "--selftest")) return selftest();
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) return 1;
    const Window root = DefaultRootWindow(dpy);
    const Atom aOwner = XInternAtom(dpy, "_NIGOR_CLIP", False), aCmd = XInternAtom(dpy, "_NIGOR_CLIP_CMD", False);
    if (argc > 1 && !std::strcmp(argv[1], "--mostrar")) {
        const Window o = XGetSelectionOwner(dpy, aOwner);
        if (o == None) { std::fprintf(stderr, "nigor-clip: o serviço não está a correr\n"); return 1; }
        static const char c[] = "mostrar";
        XChangeProperty(dpy, o, aCmd, XA_STRING, 8, PropModeReplace, reinterpret_cast<const unsigned char*>(c), sizeof c - 1);
        XCloseDisplay(dpy);
        return 0;
    }
    if (XGetSelectionOwner(dpy, aOwner) != None) return 0;   // já há um serviço
    int fixEv = 0, fixErr = 0;
    if (!XFixesQueryExtension(dpy, &fixEv, &fixErr)) return 1;

    const Atom aClip = XInternAtom(dpy, "CLIPBOARD", False), aTargets = XInternAtom(dpy, "TARGETS", False),
               aUtf8 = XInternAtom(dpy, "UTF8_STRING", False), aText = XInternAtom(dpy, "TEXT", False),
               aProp = XInternAtom(dpy, "_NIGOR_CLIP_DATA", False), aIncr = XInternAtom(dpy, "INCR", False),
               aSecret = XInternAtom(dpy, "x-kde-passwordManagerHint", False);
    const Window ctl = XCreateSimpleWindow(dpy, root, -1, -1, 1, 1, 0, 0, 0);
    XSelectInput(dpy, ctl, PropertyChangeMask);
    XSetSelectionOwner(dpy, aOwner, ctl, CurrentTime);
    XFixesSelectSelectionInput(dpy, root, aClip, XFixesSetSelectionOwnerNotifyMask);

    using namespace nigor_appearance;
    const Tokens* t = &tokens(light());
    const std::string fs = setting("appearance", "font_size");
    const int px = std::clamp(fs.empty() ? 13 : std::atoi(fs.c_str()), 10, 20);
    nigor_text::Font font = nigor_text::open(dpy, px), bold = nigor_text::open(dpy, px, true), small = nigor_text::open(dpy, std::max(10, px - 2));
    const GC gc = XCreateGC(dpy, root, 0, nullptr);
    subscribe(dpy);

    std::deque<std::string> hist;
    std::string serving;   // texto que estamos a servir como donos do CLIPBOARD
    Window popup = None;
    int pw = 420, ph = 0, sel = 0;
    struct Hit { int y, h, id; };
    std::vector<Hit> hits;

    nigor_liquid::LiveWindowGlass glass{"clipboard"};
    auto closePopup = [&] {
        if (!popup) return;
        XUngrabPointer(dpy, CurrentTime); XUngrabKeyboard(dpy, CurrentTime);
        glass.close();
        XDestroyWindow(dpy, popup); popup = None; XFlush(dpy);
    };
    const int rowH = small.height() + font.height() + 2 * s2;
    auto paint = [&] {
        if (!popup) return;
        hits.clear();
        const Pixmap buf = XCreatePixmap(dpy, popup, pw, ph, DefaultDepth(dpy, DefaultScreen(dpy)));
        auto fill = [&](int x, int y, int w, int h, const char* c, int r = 0) { ember::rounded(dpy, buf, gc, x, y, w, h, r, ember::color(dpy, c)); };
        auto txt = [&](int x, int top, const nigor_text::Font& f, const char* c, const std::string& v, int maxW) {
            XSetForeground(dpy, gc, ember::color(dpy, c));
            nigor_text::draw(dpy, buf, gc, f, x, top + f.ascent, nigor_text::fit(dpy, f, v, maxW));
        };
        if (!glass.paint(dpy, buf, gc, pw, ph)) {
            fill(0, 0, pw, ph, t->outline, r2);
            fill(1, 1, pw - 2, ph - 2, t->surface, r2 - 1);
        }
        const char* dim = glass.dim(t->textDim);
        int y = s3;
        txt(s4, y, bold, t->text, "Área de transferência", pw);
        if (!hist.empty()) {
            const std::string c = "Limpar tudo";
            const int w = nigor_text::width(dpy, small, c);
            txt(pw - s4 - w, y + 2, small, t->accent, c, w + 2);
            hits.push_back({y - s1, bold.height() + s2, -1});
        }
        y += bold.height() + s3;
        if (hist.empty()) txt(s4, y, font, dim, "Ainda não copiou texto nesta sessão.", pw - 2 * s4);
        for (int i = 0; i < (int)hist.size() && y + rowH <= ph - s3; ++i) {
            if (i == sel || !glass.panel.on) fill(s3, y, pw - 2 * s3, rowH, i == sel ? t->raised : t->surface, r1);
            if (i == sel) fill(s3, y + s1, 3, rowH - 2 * s1, t->accent);
            const std::string kind = hist[i].find('\n') != std::string::npos ? "texto · várias linhas" : "texto";
            txt(s4 + 4, y + s2, small, dim, i == 0 && hist[0] == serving ? kind + " · atual" : kind, pw - 2 * s4);
            txt(s4 + 4, y + s2 + small.height(), font, t->text, preview(hist[i]), pw - 2 * s4 - 8);
            hits.push_back({y, rowH, i});
            y += rowH + s1;
        }
        XCopyArea(dpy, buf, popup, gc, 0, 0, pw, ph, 0, 0);
        XFreePixmap(dpy, buf);
        XFlush(dpy);
    };
    auto choose = [&](int i) {
        if (i < 0 || i >= (int)hist.size()) return;
        serving = hist[i];
        remember(hist, serving);
        XSetSelectionOwner(dpy, aClip, ctl, CurrentTime);
        closePopup();
    };
    auto showPopup = [&] {
        if (popup) { closePopup(); return; }
        Window r, c; int rx = 0, ry = 0, wx, wy; unsigned m;
        XQueryPointer(dpy, root, &r, &c, &rx, &ry, &wx, &wy, &m);
        const auto mon = nigor_display::containing(dpy, {rx, ry, 1, 1});
        const int shown = std::clamp((int)hist.size(), 1, 8);
        ph = s3 + bold.height() + s3 + shown * (rowH + s1) + s3;
        const int x = std::clamp(rx - pw / 2, mon.x + 8, mon.x + mon.w - pw - 8), y = std::clamp(ry - ph / 2, mon.y + 8, mon.y + mon.h - ph - 8);
        XSetWindowAttributes a{};
        a.override_redirect = True;
        a.event_mask = ExposureMask | ButtonPressMask | KeyPressMask;
        popup = XCreateWindow(dpy, root, x, y, pw, ph, 0, CopyFromParent, InputOutput, CopyFromParent, CWOverrideRedirect | CWEventMask, &a);
        XClassHint hint{const_cast<char*>("nigor-clip"), const_cast<char*>("NigorClip")};
        XSetClassHint(dpy, popup, &hint);
        XMapRaised(dpy, popup);
        XGrabPointer(dpy, popup, False, ButtonPressMask, GrabModeAsync, GrabModeAsync, None, None, CurrentTime);
        XGrabKeyboard(dpy, popup, False, GrabModeAsync, GrabModeAsync, CurrentTime);
        sel = 0;
        paint();
    };

    for (;;) {
        while (XPending(dpy)) {
            XEvent e;
            XNextEvent(dpy, &e);
            if (popup) glass.event(e);
            if (e.type == fixEv + XFixesSelectionNotify) {
                auto* n = reinterpret_cast<XFixesSelectionNotifyEvent*>(&e);
                if (n->owner != ctl && n->owner != None) XConvertSelection(dpy, aClip, aTargets, aProp, ctl, n->selection_timestamp);
            } else if (e.type == SelectionNotify && e.xselection.requestor == ctl && e.xselection.property != None) {
                Atom type; int fmt; unsigned long n = 0, left = 0; unsigned char* data = nullptr;
                if (XGetWindowProperty(dpy, ctl, aProp, 0, (kMaxBytes + 3) / 4, True, AnyPropertyType, &type, &fmt, &n, &left, &data) != Success) continue;
                if (e.xselection.target == aTargets && type == XA_ATOM) {
                    bool secret = false, utf8 = false;
                    for (unsigned long i = 0; i < n; ++i) {
                        const Atom a = reinterpret_cast<Atom*>(data)[i];
                        secret = secret || a == aSecret;
                        utf8 = utf8 || a == aUtf8;
                    }
                    if (!secret) XConvertSelection(dpy, aClip, utf8 ? aUtf8 : XA_STRING, aProp, ctl, e.xselection.time);
                } else if (type != aIncr && left == 0 && fmt == 8 && data) {
                    remember(hist, std::string(reinterpret_cast<char*>(data), n));
                    if (popup) paint();
                }
                if (data) XFree(data);
            } else if (e.type == SelectionRequest) {
                // Servimos o texto escolhido no Super+V.
                XSelectionRequestEvent& q = e.xselectionrequest;
                XSelectionEvent r{};
                r.type = SelectionNotify; r.requestor = q.requestor; r.selection = q.selection; r.target = q.target; r.time = q.time;
                r.property = q.property == None ? q.target : q.property;
                if (q.target == aTargets) {
                    const Atom list[] = {aTargets, aUtf8, XA_STRING, aText};
                    XChangeProperty(dpy, q.requestor, r.property, XA_ATOM, 32, PropModeReplace, reinterpret_cast<const unsigned char*>(list), 4);
                } else if (q.target == aUtf8 || q.target == XA_STRING || q.target == aText) {
                    XChangeProperty(dpy, q.requestor, r.property, q.target == XA_STRING ? XA_STRING : aUtf8, 8, PropModeReplace,
                                    reinterpret_cast<const unsigned char*>(serving.data()), static_cast<int>(serving.size()));
                } else r.property = None;
                XSendEvent(dpy, q.requestor, False, 0, reinterpret_cast<XEvent*>(&r));
            } else if (e.type == SelectionClear && e.xselectionclear.selection == aClip) {
                serving.clear();
            } else if (e.type == PropertyNotify && e.xproperty.window == ctl && e.xproperty.atom == aCmd && e.xproperty.state == PropertyNewValue) {
                showPopup();
            } else if (e.type == Expose && e.xexpose.window == popup) paint();
            else if (e.type == ButtonPress && popup) {
                const int x = e.xbutton.x, y = e.xbutton.y;
                if (e.xbutton.window != popup || x < 0 || y < 0 || x >= pw || y >= ph) { closePopup(); continue; }
                for (const auto& h : hits)
                    if (y >= h.y && y < h.y + h.h) {
                        if (h.id == -1) { hist.clear(); paint(); }
                        else choose(h.id);
                        break;
                    }
            } else if (e.type == KeyPress && popup) {
                const KeySym ks = XLookupKeysym(&e.xkey, 0);
                if (ks == XK_Escape) closePopup();
                else if (ks == XK_Down) { sel = std::min(sel + 1, std::max(0, (int)hist.size() - 1)); paint(); }
                else if (ks == XK_Up) { sel = std::max(0, sel - 1); paint(); }
                else if (ks == XK_Return || ks == XK_KP_Enter) choose(sel);
            } else if (nigor_appearance::changed(dpy, e)) { t = &tokens(light()); paint(); }
        }
        pollfd p{ConnectionNumber(dpy), POLLIN, 0};
        if (popup && glass.due(dpy, popup, r2)) paint();
        if (poll(&p, 1, popup ? glass.wait() : -1) < 0) break;
        if (p.revents & (POLLHUP | POLLERR)) break;
    }
    return 0;
}

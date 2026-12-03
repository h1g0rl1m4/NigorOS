// nigor-tray — bandeja de sistema do NigorOS (programas em segundo plano).
//
// Sem argumentos: fica dono de _NET_SYSTEM_TRAY_S<ecrã> e recebe os ícones dos
// programas pelo protocolo XEmbed. Os ícones ficam guardados num painel escondido;
// o número deles é publicado em _NIGOR_TRAY_COUNT na janela raiz, e a barra mostra
// uma seta quando é maior que zero.
// --anchor X Y W H bottom|top: pede ao processo da bandeja que mostre (ou esconda,
// se já estiver visível) o painel acima desse retângulo. É o que a seta da barra chama.
// --selftest: grelha dos ícones, sem X.
//
// shortcut: programas que só falam StatusNotifierItem (D-Bus) sem recurso a XEmbed
// não aparecem; acrescentar uma ponte SNI se for preciso.
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/extensions/shape.h>

#include "appearance.h"
#include "ember.h"
#include "dynamic_glass.h"
#include "mixer_anchor.h"
#include "text.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <optional>
#include <poll.h>
#include <string>
#include <vector>

namespace {

constexpr int kIcon = 24, kCell = 32, kMaxColumns = 6;

struct Grid { int columns = 0, rows = 0, width = 0, height = 0; };
// Grelha de até 6 colunas; margem s2 à volta.
// Sem ícones o painel abre na mesma, com uma frase (recuperado da execução 6 de
// 18/11, cujo fonte se perdeu): antes o clique na seta não dava sinal nenhum.
constexpr const char* kEmpty = "Sem ícones na bandeja";
constexpr int kEmptyW = 220, kEmptyH = 48;
Grid gridFor(int count) {
    Grid g;
    if (count <= 0) return {0, 0, kEmptyW, kEmptyH};
    g.columns = std::min(count, kMaxColumns);
    g.rows = (count + kMaxColumns - 1) / kMaxColumns;
    g.width = g.columns * kCell + 2 * nigor_appearance::s2;
    g.height = g.rows * kCell + 2 * nigor_appearance::s2;
    return g;
}

int selftest() {
    int failures = 0;
    auto check = [&](bool ok, const char* what) { if (!ok) { ++failures; std::printf("FALHA: %s\n", what); } };
    check(gridFor(0).width == kEmptyW && gridFor(0).columns == 0, "sem ícones: painel com a frase");
    check(gridFor(1).columns == 1 && gridFor(1).rows == 1, "um ícone");
    check(gridFor(6).columns == 6 && gridFor(6).rows == 1, "seis numa linha");
    check(gridFor(7).columns == 6 && gridFor(7).rows == 2, "o sétimo passa à linha seguinte");
    check(gridFor(2).width == 2 * kCell + 2 * nigor_appearance::s2, "largura com margens");
    std::printf("tray selftest: %d falhas\n", failures);
    return failures ? 1 : 0;
}

Display* dpy = nullptr;
Window root = 0, panel = 0;
Atom aSelection, aOpcode, aManager, aXembed, aToggle, aCount, aOrientation;
std::vector<Window> icons;
bool shown = false, entered = false;

int ignoreErrors(Display*, XErrorEvent*) { return 0; }   // ícones podem desaparecer a qualquer momento

void publishCount() {
    const unsigned long n = icons.size();
    XChangeProperty(dpy, root, aCount, XA_CARDINAL, 32, PropModeReplace,
                    reinterpret_cast<const unsigned char*>(&n), 1);
    XFlush(dpy);
}

nigor_liquid::LiveWindowGlass glass{"tray"};
void paint() {
    const Grid g = gridFor(static_cast<int>(icons.size()));
    if (!g.width) return;
    const auto& t = nigor_appearance::tokens(nigor_appearance::light());
    const GC gc = XCreateGC(dpy, panel, 0, nullptr);
    if (!glass.paint(dpy, panel, gc, g.width, g.height)) {
        XClearWindow(dpy, panel);
        XSetForeground(dpy, gc, ember::color(dpy, t.sheen));
        XDrawLine(dpy, panel, gc, nigor_appearance::r2, 0, g.width - nigor_appearance::r2 - 1, 0);
    }
    if (icons.empty()) {
        static nigor_text::Font font = nigor_text::open(dpy, 13);
        XSetForeground(dpy, gc, ember::color(dpy, glass.dim(t.textDim)));
        const int tw = nigor_text::width(dpy, font, kEmpty);
        nigor_text::draw(dpy, panel, gc, font, (g.width - tw) / 2, nigor_text::baseline(0, g.height, font), kEmpty);
    }
    XFreeGC(dpy, gc);
}

void layout() {
    const Grid g = gridFor(static_cast<int>(icons.size()));
    if (!g.width) return;
    XResizeWindow(dpy, panel, static_cast<unsigned>(g.width), static_cast<unsigned>(g.height));
    glass.moved();
    for (size_t i = 0; i < icons.size(); ++i) {
        const int c = static_cast<int>(i) % kMaxColumns, r = static_cast<int>(i) / kMaxColumns;
        const int off = (kCell - kIcon) / 2 + nigor_appearance::s2;
        XMoveResizeWindow(dpy, icons[i], c * kCell + off, r * kCell + off, kIcon, kIcon);
    }
    // Cantos dos painéis recortados na própria janela.
    const Pixmap mask = XCreatePixmap(dpy, panel, static_cast<unsigned>(g.width), static_cast<unsigned>(g.height), 1);
    const GC mgc = XCreateGC(dpy, mask, 0, nullptr);
    XSetForeground(dpy, mgc, 0);
    XFillRectangle(dpy, mask, mgc, 0, 0, static_cast<unsigned>(g.width), static_cast<unsigned>(g.height));
    ember::rounded(dpy, mask, mgc, 0, 0, g.width, g.height, nigor_appearance::r2, 1);
    XShapeCombineMask(dpy, panel, ShapeBounding, 0, 0, mask, ShapeSet);
    XFreeGC(dpy, mgc);
    XFreePixmap(dpy, mask);
}

void hide() {
    if (!shown) return;
    glass.close();
    XUnmapWindow(dpy, panel);
    shown = false;
    entered = false;
}

void show(const mixer_anchor::Anchor& anchor) {
    const Grid g = gridFor(static_cast<int>(icons.size()));
    if (!g.width) return;
    layout();
    int x = anchor.x, y = anchor.y - g.height - 8;
    if (const auto placed = mixer_anchor::place(anchor, mixer_anchor::monitors(dpy), g.width, g.height,
                                                mixer_anchor::workArea(dpy))) {
        x = placed->x;
        y = placed->y;
    }
    XMoveWindow(dpy, panel, x, y);
    XMapRaised(dpy, panel);
    shown = true;
    entered = false;
}

void dock(Window icon) {
    if (std::find(icons.begin(), icons.end(), icon) != icons.end()) return;
    XSelectInput(dpy, icon, StructureNotifyMask);
    XAddToSaveSet(dpy, icon);   // se a bandeja terminar, o ícone volta à raiz em vez de morrer
    XReparentWindow(dpy, icon, panel, 0, 0);
    XResizeWindow(dpy, icon, kIcon, kIcon);
    XMapWindow(dpy, icon);
    XEvent e{};
    e.xclient.type = ClientMessage;
    e.xclient.window = icon;
    e.xclient.message_type = aXembed;
    e.xclient.format = 32;
    e.xclient.data.l[0] = CurrentTime;
    e.xclient.data.l[1] = 0;            // XEMBED_EMBEDDED_NOTIFY
    e.xclient.data.l[3] = static_cast<long>(panel);
    e.xclient.data.l[4] = 0;            // versão do protocolo
    XSendEvent(dpy, icon, False, NoEventMask, &e);
    icons.push_back(icon);
    layout();
    publishCount();
}

void forget(Window icon) {
    const auto it = std::find(icons.begin(), icons.end(), icon);
    if (it == icons.end()) return;
    icons.erase(it);
    if (icons.empty()) hide();
    else layout();
    publishCount();
}

int daemon() {
    char name[64];
    std::snprintf(name, sizeof name, "_NET_SYSTEM_TRAY_S%d", DefaultScreen(dpy));
    aSelection = XInternAtom(dpy, name, False);
    if (XGetSelectionOwner(dpy, aSelection) != None) {
        std::fprintf(stderr, "nigor-tray: já há uma bandeja de sistema nesta sessão\n");
        return 0;
    }
    const auto& t = nigor_appearance::tokens(nigor_appearance::light());
    XSetWindowAttributes attrs{};
    attrs.override_redirect = True;
    attrs.background_pixel = ember::color(dpy, t.raised);   // fundo que os ícones transparentes mostram
    attrs.event_mask = ExposureMask | EnterWindowMask | LeaveWindowMask | SubstructureNotifyMask;
    panel = XCreateWindow(dpy, root, 0, 0, 1, 1, 0, CopyFromParent, InputOutput, CopyFromParent,
                          CWOverrideRedirect | CWBackPixel | CWEventMask, &attrs);
    XStoreName(dpy, panel, "NigorOS - segundo plano");
    XClassHint hint{const_cast<char*>("nigor-tray"), const_cast<char*>("NigorTray")};
    XSetClassHint(dpy, panel, &hint);
    const unsigned long horizontal = 0;
    XChangeProperty(dpy, panel, aOrientation, XA_CARDINAL, 32, PropModeReplace,
                    reinterpret_cast<const unsigned char*>(&horizontal), 1);
    XSetSelectionOwner(dpy, aSelection, panel, CurrentTime);
    if (XGetSelectionOwner(dpy, aSelection) != panel) return 1;

    // Anuncia a bandeja aos programas que já estão à espera dela.
    XEvent m{};
    m.xclient.type = ClientMessage;
    m.xclient.window = root;
    m.xclient.message_type = aManager;
    m.xclient.format = 32;
    m.xclient.data.l[0] = CurrentTime;
    m.xclient.data.l[1] = static_cast<long>(aSelection);
    m.xclient.data.l[2] = static_cast<long>(panel);
    XSendEvent(dpy, root, False, StructureNotifyMask, &m);
    publishCount();

    for (;;) {
        if (shown && glass.due(dpy, panel, nigor_appearance::r2)) paint();
        if (shown && glass.wait() >= 0 && !XPending(dpy)) {
            pollfd fd{ConnectionNumber(dpy), POLLIN, 0};
            if (poll(&fd, 1, glass.wait()) <= 0) continue;
        }
        XEvent e;
        XNextEvent(dpy, &e);
        if (shown) glass.event(e);
        switch (e.type) {
            case ClientMessage:
                if (e.xclient.message_type == aOpcode && e.xclient.data.l[1] == 0)
                    dock(static_cast<Window>(e.xclient.data.l[2]));   // SYSTEM_TRAY_REQUEST_DOCK
                else if (e.xclient.message_type == aToggle) {
                    if (shown) hide();
                    else show(mixer_anchor::decode(e.xclient));
                }
                break;
            case DestroyNotify: forget(e.xdestroywindow.window); break;
            case ReparentNotify:
                if (e.xreparent.parent != panel) forget(e.xreparent.window);
                break;
            case Expose: if (e.xexpose.window == panel && e.xexpose.count == 0) paint(); break;
            case EnterNotify: if (e.xcrossing.window == panel) entered = true; break;
            case LeaveNotify:
                // Sair do painel depois de lá ter entrado fecha-o (os ícones são filhos: não conta).
                if (e.xcrossing.window == panel && entered && e.xcrossing.detail != NotifyInferior) hide();
                break;
            case SelectionClear:
                publishCount();
                return 0;
            default: break;
        }
    }
}

// Pede ao processo da bandeja que mostre ou esconda o painel; sem bandeja, nada a fazer.
int toggle(const mixer_anchor::Anchor& anchor) {
    char name[64];
    std::snprintf(name, sizeof name, "_NET_SYSTEM_TRAY_S%d", DefaultScreen(dpy));
    const Window owner = XGetSelectionOwner(dpy, XInternAtom(dpy, name, False));
    if (owner == None) return 0;
    XEvent e{};
    e.xclient.type = ClientMessage;
    e.xclient.window = owner;
    e.xclient.message_type = aToggle;
    e.xclient.format = 32;
    mixer_anchor::encode(e.xclient, anchor);
    XSendEvent(dpy, owner, False, NoEventMask, &e);
    XFlush(dpy);
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1 && !std::strcmp(argv[1], "--selftest")) return selftest();
    std::optional<mixer_anchor::Anchor> anchor;
    if (argc == 7 && !std::strcmp(argv[1], "--anchor"))
        anchor = mixer_anchor::parse(argv[2], argv[3], argv[4], argv[5], argv[6]);
    else if (argc != 1) {
        std::fprintf(stderr, "uso: nigor-tray [--anchor X Y W H bottom|top] | --selftest\n");
        return 2;
    }
    dpy = XOpenDisplay(nullptr);
    if (!dpy) return 1;
    XSetErrorHandler(ignoreErrors);
    root = DefaultRootWindow(dpy);
    aOpcode = XInternAtom(dpy, "_NET_SYSTEM_TRAY_OPCODE", False);
    aManager = XInternAtom(dpy, "MANAGER", False);
    aXembed = XInternAtom(dpy, "_XEMBED", False);
    aToggle = XInternAtom(dpy, "_NIGOR_TRAY_TOGGLE", False);
    aCount = XInternAtom(dpy, "_NIGOR_TRAY_COUNT", False);
    aOrientation = XInternAtom(dpy, "_NET_SYSTEM_TRAY_ORIENTATION", False);
    if (argc > 1) return anchor ? toggle(*anchor) : 2;
    return daemon();
}

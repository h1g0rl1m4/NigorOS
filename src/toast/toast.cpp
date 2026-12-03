// nigor-toast — aviso curto do NigorOS, ao fundo e ao centro do ecrã principal.
//
// uso: nigor-toast "texto" [segundos]   (por omissão 2 s, de 1 a 10)
//      nigor-toast --terminal-copiar     (mensagem fixa do Ctrl+C no xterm: o xterm
//                                         parte o comando nos espaços e ignora aspas)
// Um aviso novo substitui o anterior. Clicar fecha-o. Sem estado, sem rede.
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/extensions/shape.h>

#include "appearance.h"
#include "display_geometry.h"
#include "ember.h"
#include "dynamic_glass.h"
#include "text.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <poll.h>
#include <string>

int main(int argc, char** argv) {
    if (argc < 2 || !*argv[1]) {
        std::fprintf(stderr, "uso: nigor-toast \"texto\" [segundos]\n");
        return 2;
    }
    const std::string text = !std::strcmp(argv[1], "--terminal-copiar")
        ? "Copiado. Carrega Ctrl+C outra vez para interromper o programa."
        : argv[1];
    const int seconds = argc > 2 ? std::clamp(std::atoi(argv[2]), 1, 10) : 2;

    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) return 1;
    const int scr = DefaultScreen(dpy);
    const Window root = RootWindow(dpy, scr);

    // O aviso anterior, se ainda estiver aberto, fecha quando perde a seleção.
    const Atom owner = XInternAtom(dpy, "_NIGOR_TOAST", False);

    const nigor_appearance::Tokens& t = nigor_appearance::tokens(nigor_appearance::light());
    const std::string fs = nigor_appearance::setting("appearance", "font_size");
    nigor_text::Font font = nigor_text::open(dpy, std::clamp(fs.empty() ? 13 : std::atoi(fs.c_str()), 10, 20));
    if (!font) return 1;

    using namespace nigor_appearance;
    const auto mon = nigor_display::primary(dpy);
    const int maxW = std::max(200, mon.w - 2 * s5);
    const std::string shown = nigor_text::fit(dpy, font, text, maxW - 2 * s4);
    const int w = nigor_text::width(dpy, font, shown) + 2 * s4;
    const int h = font.height() + 2 * s3;
    const int x = mon.x + (mon.w - w) / 2;
    const int y = mon.y + mon.h - h - 96;   // acima da barra

    XSetWindowAttributes attrs{};
    attrs.override_redirect = True;
    attrs.event_mask = ExposureMask | ButtonPressMask;
    const Window win = XCreateWindow(dpy, root, x, y, static_cast<unsigned>(w), static_cast<unsigned>(h), 0,
                                     CopyFromParent, InputOutput, CopyFromParent,
                                     CWOverrideRedirect | CWEventMask, &attrs);
    XStoreName(dpy, win, "NigorOS - aviso");
    XClassHint hint{const_cast<char*>("nigor-toast"), const_cast<char*>("NigorToast")};
    XSetClassHint(dpy, win, &hint);
    XSetSelectionOwner(dpy, owner, win, CurrentTime);

    const Pixmap mask = XCreatePixmap(dpy, win, static_cast<unsigned>(w), static_cast<unsigned>(h), 1);
    const GC mgc = XCreateGC(dpy, mask, 0, nullptr);
    XSetForeground(dpy, mgc, 0);
    XFillRectangle(dpy, mask, mgc, 0, 0, static_cast<unsigned>(w), static_cast<unsigned>(h));
    ember::rounded(dpy, mask, mgc, 0, 0, w, h, r2, 1);
    XShapeCombineMask(dpy, win, ShapeBounding, 0, 0, mask, ShapeSet);
    XFreeGC(dpy, mgc);
    XFreePixmap(dpy, mask);

    const GC gc = XCreateGC(dpy, win, 0, nullptr);
    nigor_liquid::LiveWindowGlass glass{"toast"};
    auto paint = [&] {
        if (!glass.paint(dpy, win, gc, w, h)) {
            ember::rounded(dpy, win, gc, 0, 0, w, h, r2, ember::color(dpy, t.outline));
            ember::rounded(dpy, win, gc, 1, 1, w - 2, h - 2, r2 - 1, ember::color(dpy, t.raised));
            XSetForeground(dpy, gc, ember::color(dpy, t.sheen));
            XDrawLine(dpy, win, gc, r2, 1, w - r2 - 1, 1);
        }
        // A fita à esquerda: o aviso é sobre algo que acabou de acontecer.
        XSetForeground(dpy, gc, ember::color(dpy, t.accent));
        XFillRectangle(dpy, win, gc, 1, r2, 3, static_cast<unsigned>(h - 2 * r2));
        XSetForeground(dpy, gc, ember::color(dpy, t.text));
        nigor_text::draw(dpy, win, gc, font, s4, nigor_text::baseline(0, h, font), shown);
        XFlush(dpy);
    };
    XMapRaised(dpy, win);

    const time_t until = time(nullptr) + seconds;
    for (bool open = true; open && time(nullptr) < until;) {
        while (XPending(dpy)) {
            XEvent e;
            XNextEvent(dpy, &e);
            glass.event(e);
            if (e.type == Expose && e.xexpose.count == 0) paint();
            if (e.type == ButtonPress || e.type == SelectionClear) open = false;
        }
        pollfd p{ConnectionNumber(dpy), POLLIN, 0};
        if (glass.due(dpy, win, r2)) paint();
        poll(&p, 1, glass.wait() < 0 ? 200 : std::min(200, glass.wait()));
    }
    XCloseDisplay(dpy);
    return 0;
}

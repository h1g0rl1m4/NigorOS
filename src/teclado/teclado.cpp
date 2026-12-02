// nigor-teclado — teclado no ecrã do NigorOS (acessibilidade), como o do Windows.
//
// A janela não fica com o foco (override-redirect): as teclas vão para a janela onde se
// estava a escrever, enviadas pelo XTest com o layout ativo (ç, acentos). Shift, Ctrl e
// Alt valem para a tecla seguinte. Chamar outra vez fecha-o.
//
// uso: nigor-teclado | --selftest
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/extensions/XTest.h>
#include <X11/XKBlib.h>

#include "appearance.h"
#include "display_geometry.h"
#include "ember.h"
#include "liquid.h"
#include "text.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <poll.h>
#include <string>
#include <vector>

namespace {

// Uma tecla: rótulo normal / com Shift, keysym a enviar e largura em unidades.
struct Key { const char* label; const char* shifted; const char* keysym; double w; };
// Teclado português (PT/BR comum); as teclas especiais começam por '@'.
const std::vector<std::vector<Key>>& layout() {
    static const std::vector<std::vector<Key>> rows = {
        {{"1","!","1",1},{"2","\"","2",1},{"3","#","3",1},{"4","$","4",1},{"5","%","5",1},{"6","&","6",1},
         {"7","/","7",1},{"8","(","8",1},{"9",")","9",1},{"0","=","0",1},{"'","?","apostrophe",1},{"Apagar","Apagar","@BackSpace",2.6}},
        {{"q","Q","q",1},{"w","W","w",1},{"e","E","e",1},{"r","R","r",1},{"t","T","t",1},{"y","Y","y",1},
         {"u","U","u",1},{"i","I","i",1},{"o","O","o",1},{"p","P","p",1},{"+","*","plus",1},{"´","`","dead_acute",1},{"Enter","Enter","@Return",1.6}},
        {{"a","A","a",1},{"s","S","s",1},{"d","D","d",1},{"f","F","f",1},{"g","G","g",1},{"h","H","h",1},
         {"j","J","j",1},{"k","K","k",1},{"l","L","l",1},{"ç","Ç","ccedilla",1},{"~","^","dead_tilde",1},{"@","@","at",1},{"Tab","Tab","@Tab",1.6}},
        {{"Maiúsc.","Maiúsc.","@Shift",1.6},{"z","Z","z",1},{"x","X","x",1},{"c","C","c",1},{"v","V","v",1},{"b","B","b",1},
         {"n","N","n",1},{"m","M","m",1},{",",";","comma",1},{".",":","period",1},{"-","_","minus",1},{"Maiúsc.","Maiúsc.","@Shift",2}},
        {{"Ctrl","Ctrl","@Control_L",1.6},{"Alt","Alt","@Alt_L",1.4},{"Espaço","Espaço","space",4.2},{"Esq.","Esq.","@Left",1},
         {"Cima","Cima","@Up",1},{"Baixo","Baixo","@Down",1},{"Dir.","Dir.","@Right",1},{"Esc","Esc","@Escape",1.4},{"×","×","@Fechar",1}},
    };
    return rows;
}
bool special(const Key& k) { return k.keysym[0] == '@'; }
const char* symName(const Key& k) { return special(k) ? k.keysym + 1 : k.keysym; }
bool isModifier(const Key& k) {
    return !std::strcmp(k.keysym, "@Shift") || !std::strcmp(k.keysym, "@Control_L") || !std::strcmp(k.keysym, "@Alt_L");
}
double rowUnits(const std::vector<Key>& r) { double u = 0; for (const auto& k : r) u += k.w; return u; }

int selftest() {
    int fail = 0, total = 0;
    auto check = [&](bool ok, const char* what) { ++total; std::printf("%s %s\n", ok ? "PASS" : "FAIL", what); fail += !ok; };
    bool known = true;
    for (const auto& r : layout())
        for (const auto& k : r)
            if (std::strcmp(k.keysym, "@Fechar") && std::strcmp(k.keysym, "@Shift") && XStringToKeysym(symName(k)) == NoSymbol) known = false;
    check(known, "todas as teclas têm keysym conhecido");
    double widest = 0, narrowest = 1e9;
    for (const auto& r : layout()) { widest = std::max(widest, rowUnits(r)); narrowest = std::min(narrowest, rowUnits(r)); }
    check(widest - narrowest < 1.0, "linhas com larguras parecidas");
    check(isModifier(layout()[3][0]) && !isModifier(layout()[3][1]), "Shift é modificador, letras não");
    std::printf("SUMMARY %d PASS %d FAIL\n", total - fail, fail);
    return fail != 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1 && !std::strcmp(argv[1], "--selftest")) return selftest();
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) return 1;
    int ev, er, maj, min;
    if (!XTestQueryExtension(dpy, &ev, &er, &maj, &min)) return 1;
    const Window root = DefaultRootWindow(dpy);
    const Atom owner = XInternAtom(dpy, "_NIGOR_TECLADO", False);
    if (const Window other = XGetSelectionOwner(dpy, owner); other != None) {   // segunda chamada fecha
        XKillClient(dpy, other);
        XCloseDisplay(dpy);
        return 0;
    }
    using namespace nigor_appearance;
    const Tokens* t = &tokens(light());
    const std::string fs = setting("appearance", "font_size");
    const int px = std::clamp(fs.empty() ? 13 : std::atoi(fs.c_str()), 10, 20);
    nigor_text::Font font = nigor_text::open(dpy, px + 2), small = nigor_text::open(dpy, px);
    const auto mon = nigor_display::primary(dpy);
    const int W = std::min(mon.w - 32, 980), H = W * 30 / 100;
    XSetWindowAttributes a{};
    a.override_redirect = True;
    a.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask;
    nigor_liquid::Panel glass;   // o vidro do menu Iniciar (lido antes de mapear)
    glass.open(dpy, DefaultScreen(dpy), mon.x + (mon.w - W) / 2, mon.y + mon.h - H - 64, W, H, r2);
    const Window win = XCreateWindow(dpy, root, mon.x + (mon.w - W) / 2, mon.y + mon.h - H - 64, W, H, 0, CopyFromParent,
                                     InputOutput, CopyFromParent, CWOverrideRedirect | CWEventMask, &a);
    XStoreName(dpy, win, "Teclado no ecrã");
    XClassHint hint{const_cast<char*>("nigor-teclado"), const_cast<char*>("NigorTeclado")};
    XSetClassHint(dpy, win, &hint);
    XSetSelectionOwner(dpy, owner, win, CurrentTime);
    XMapRaised(dpy, win);
    subscribe(dpy);
    const GC gc = XCreateGC(dpy, win, 0, nullptr);

    bool shift = false, ctrl = false, alt = false;
    int pressed = -1;   // índice da tecla carregada (realce)
    struct Box { int x, y, w, h; const Key* k; };
    std::vector<Box> boxes;
    auto paint = [&] {
        boxes.clear();
        const Pixmap buf = XCreatePixmap(dpy, win, W, H, DefaultDepth(dpy, DefaultScreen(dpy)));
        if (!glass.paint(dpy, buf, gc)) {
            ember::rounded(dpy, buf, gc, 0, 0, W, H, r2, ember::color(dpy, t->outline));
            ember::rounded(dpy, buf, gc, 1, 1, W - 2, H - 2, r2 - 1, ember::color(dpy, t->surface));
        }
        const auto& rows = layout();
        const int pad = s2, gap = 6, rowH = (H - 2 * pad - gap * ((int)rows.size() - 1)) / (int)rows.size();
        int y = pad;
        for (const auto& r : rows) {
            const double unit = (W - 2 * pad - gap * ((int)r.size() - 1)) / rowUnits(r);
            double x = pad;
            for (const auto& k : r) {
                const int kw = (int)(k.w * unit);
                const bool on = (!std::strcmp(k.keysym, "@Shift") && shift) || (!std::strcmp(k.keysym, "@Control_L") && ctrl) ||
                                (!std::strcmp(k.keysym, "@Alt_L") && alt) || pressed == (int)boxes.size();
                ember::rounded(dpy, buf, gc, (int)x, y, kw, rowH, r1, ember::color(dpy, on ? t->accentFill : special(k) ? t->raised : t->sunken));
                const std::string label = shift ? k.shifted : k.label;
                const auto& f = std::strlen(label.c_str()) > 2 ? small : font;
                XSetForeground(dpy, gc, ember::color(dpy, !std::strcmp(k.keysym, "@Fechar") ? t->error : t->text));
                nigor_text::draw(dpy, buf, gc, f, (int)x + (kw - nigor_text::width(dpy, f, label)) / 2, y + (rowH - f.height()) / 2 + f.ascent, label);
                boxes.push_back({(int)x, y, kw, rowH, &k});
                x += kw + gap;
            }
            y += rowH + gap;
        }
        XCopyArea(dpy, buf, win, gc, 0, 0, W, H, 0, 0);
        XFreePixmap(dpy, buf);
        XFlush(dpy);
    };
    auto tap = [&](const Key& k) {
        const KeySym ks = XStringToKeysym(symName(k));
        const KeyCode code = ks == NoSymbol ? 0 : XKeysymToKeycode(dpy, ks);
        if (!code) return;
        // Se o keysym só existe no nível Shift da tecla (ex.: «@» no layout pt), o Shift vai junto.
        const bool needsShift = !special(k) && XkbKeycodeToKeysym(dpy, code, 0, 0) != ks && XkbKeycodeToKeysym(dpy, code, 0, 1) == ks;
        const bool needsAltGr = !special(k) && XkbKeycodeToKeysym(dpy, code, 0, 0) != ks && !needsShift;
        auto mod = [&](const char* name, bool down) { if (KeyCode c = XKeysymToKeycode(dpy, XStringToKeysym(name))) XTestFakeKeyEvent(dpy, c, down, 0); };
        if (ctrl) mod("Control_L", true);
        if (alt) mod("Alt_L", true);
        if (shift || needsShift) mod("Shift_L", true);
        if (needsAltGr) mod("ISO_Level3_Shift", true);
        XTestFakeKeyEvent(dpy, code, True, 0);
        XTestFakeKeyEvent(dpy, code, False, 0);
        if (needsAltGr) mod("ISO_Level3_Shift", false);
        if (shift || needsShift) mod("Shift_L", false);
        if (alt) mod("Alt_L", false);
        if (ctrl) mod("Control_L", false);
        XFlush(dpy);
        shift = ctrl = alt = false;   // de um só toque, como no Windows
    };
    paint();
    for (;;) {
        while (XPending(dpy)) {
            XEvent e;
            XNextEvent(dpy, &e);
            if (e.type == Expose) paint();
            else if (nigor_appearance::changed(dpy, e)) { t = &tokens(light()); paint(); }
            else if (e.type == ButtonPress) {
                for (size_t i = 0; i < boxes.size(); ++i) {
                    const Box& b = boxes[i];
                    if (e.xbutton.x < b.x || e.xbutton.x >= b.x + b.w || e.xbutton.y < b.y || e.xbutton.y >= b.y + b.h) continue;
                    const Key& k = *b.k;
                    if (!std::strcmp(k.keysym, "@Fechar")) { XCloseDisplay(dpy); return 0; }
                    if (!std::strcmp(k.keysym, "@Shift")) shift = !shift;
                    else if (!std::strcmp(k.keysym, "@Control_L")) ctrl = !ctrl;
                    else if (!std::strcmp(k.keysym, "@Alt_L")) alt = !alt;
                    else { pressed = (int)i; tap(k); }
                    break;
                }
                paint();
            } else if (e.type == ButtonRelease && pressed >= 0) { pressed = -1; paint(); }
        }
        XRaiseWindow(dpy, win);   // fica por cima das janelas
        pollfd p{ConnectionNumber(dpy), POLLIN, 0};
        if (poll(&p, 1, 1000) < 0) break;
    }
    return 0;
}

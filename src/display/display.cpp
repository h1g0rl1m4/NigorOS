// nigor-display — modos do segundo ecrã do NigorOS.
//
// Modos ([display] mode no settings.conf):
//   computador  só o ecrã do computador (o externo desliga-se)
//   duplicar    o externo mostra o mesmo que o do computador (espelhar)
//   estender    o externo continua o ambiente à direita
//   segundo     só o ecrã externo (o do computador desliga-se)
// Sem ecrã externo ligado aplica-se sempre "computador": nunca fica tudo apagado.
//
// uso: nigor-display apply        aplica o modo guardado
//      nigor-display next         passa ao modo seguinte, guarda-o e avisa
//      nigor-display menu         lista dos modos para escolher (Super+P); outro Super+P
//                                 com a lista aberta desce uma linha
//      nigor-display watch        aplica e fica a ouvir: um cabo ligado ou desligado reaplica
//      nigor-display plan [MODO]  só mostra os ecrãs e o comando xrandr, sem mudar nada
//      nigor-display --selftest   decisão dos modos, sem X
// Aplica com o xrandr (sem shell); a decisão é pura e testada.
#include <X11/Xlib.h>
#include <X11/extensions/Xrandr.h>
#include <X11/keysym.h>
#include <X11/extensions/shape.h>

#include "appearance.h"
#include "display_geometry.h"
#include "ember.h"
#include "text.h"

#include <algorithm>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <poll.h>
#include <sstream>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace {

const std::vector<std::string> kModes = {"computador", "duplicar", "estender", "segundo"};

// `active`: já tem imagem (CRTC atribuído). Um ecrã ativo mantém a resolução que tem.
struct Output { std::string name; bool connected = false; int w = 0, h = 0; bool active = false; };

bool internalName(const std::string& n) {
    return n.rfind("eDP", 0) == 0 || n.rfind("LVDS", 0) == 0 || n.rfind("DSI", 0) == 0;
}

// Argumentos do xrandr para o modo pedido. O primeiro ecrã ligado interno é o
// "do computador"; sem interno, o primeiro ligado faz esse papel.
std::vector<std::string> plan(std::string mode, const std::vector<Output>& outs) {
    const Output* pc = nullptr;
    const Output* ext = nullptr;
    for (const Output& o : outs)
        if (o.connected && internalName(o.name) && !pc) pc = &o;
    for (const Output& o : outs) {
        if (!o.connected) continue;
        if (!pc) { pc = &o; continue; }
        if (&o != pc && !ext) ext = &o;
    }
    std::vector<std::string> a;
    if (!pc) return a;                                   // nada ligado: não mexer
    if (!ext || std::find(kModes.begin(), kModes.end(), mode) == kModes.end()) mode = "computador";
    auto out = [&](const Output& o) { a.push_back("--output"); a.push_back(o.name); };
    // Ligar como principal sem mexer na resolução que o utilizador escolheu.
    auto main = [&](const Output& o) {
        out(o);
        if (!o.active) a.push_back("--auto");
        a.push_back("--primary");
    };
    if (mode == "computador") {
        main(*pc);
        if (ext) { out(*ext); a.push_back("--off"); }
    } else if (mode == "duplicar") {
        main(*pc);
        // O externo mostra a imagem do computador, escalada se a resolução diferir.
        out(*ext); a.insert(a.end(), {"--auto", "--same-as", pc->name});
        if (pc->w > 0 && pc->h > 0) { a.push_back("--scale-from"); a.push_back(std::to_string(pc->w) + "x" + std::to_string(pc->h)); }
    } else if (mode == "estender") {
        main(*pc);
        out(*ext); a.insert(a.end(), {"--auto", "--right-of", pc->name});
    } else {   // segundo
        main(*ext);
        out(*pc); a.push_back("--off");
    }
    // Outros ecrãs externos ligados ficam desligados.
    for (const Output& o : outs)
        if (o.connected && &o != pc && &o != ext) { out(o); a.push_back("--off"); }
    return a;
}

std::string nextMode(const std::string& mode) {
    const auto it = std::find(kModes.begin(), kModes.end(), mode);
    return it == kModes.end() || it + 1 == kModes.end() ? kModes[0] : *(it + 1);
}

int selftest() {
    int failures = 0;
    auto check = [&](bool ok, const char* what) { if (!ok) { ++failures; std::printf("FALHA: %s\n", what); } };
    auto join = [](const std::vector<std::string>& v) { std::string s; for (auto& x : v) s += (s.empty() ? "" : " ") + x; return s; };
    const std::vector<Output> solo = {{"eDP-1", true, 1920, 1080}, {"HDMI-1", false}, {"DP-1", false}};
    const std::vector<Output> dois = {{"eDP-1", true, 1920, 1080}, {"HDMI-1", true, 2560, 1440}, {"DP-1", false}};
    for (const std::string& m : kModes)
        check(join(plan(m, solo)) == "--output eDP-1 --auto --primary", "sem externo: sempre só o computador");
    check(join(plan("computador", dois)) == "--output eDP-1 --auto --primary --output HDMI-1 --off", "computador");
    check(join(plan("duplicar", dois)) ==
          "--output eDP-1 --auto --primary --output HDMI-1 --auto --same-as eDP-1 --scale-from 1920x1080", "duplicar");
    check(join(plan("estender", dois)) ==
          "--output eDP-1 --auto --primary --output HDMI-1 --auto --right-of eDP-1", "estender");
    check(join(plan("segundo", dois)) == "--output HDMI-1 --auto --primary --output eDP-1 --off", "segundo");
    check(join(plan("lixo", dois)) == join(plan("computador", dois)), "modo desconhecido = computador");
    check(plan("estender", {{"HDMI-1", false}}).empty(), "nada ligado: não mexe");
    const std::vector<Output> secretaria = {{"DP-1", true, 1920, 1080}, {"HDMI-1", true, 1280, 1024}};
    check(join(plan("segundo", secretaria)) == "--output HDMI-1 --auto --primary --output DP-1 --off",
          "sem ecrã interno: o primeiro ligado faz de computador");
    check(join(plan("computador", {{"eDP-1", true, 1920, 1080, true}})) == "--output eDP-1 --primary",
          "ecrã já ligado mantém a resolução escolhida");
    check(nextMode("computador") == "duplicar" && nextMode("segundo") == "computador" && nextMode("") == "computador",
          "Super+P roda os modos");
    std::printf("display selftest: %d falhas\n", failures);
    return failures ? 1 : 0;
}

std::vector<Output> outputs(Display* d) {
    std::vector<Output> out;
    XRRScreenResources* res = XRRGetScreenResourcesCurrent(d, DefaultRootWindow(d));
    if (!res) return out;
    for (int i = 0; i < res->noutput; ++i) {
        XRROutputInfo* info = XRRGetOutputInfo(d, res, res->outputs[i]);
        if (!info) continue;
        Output o{info->name, info->connection == RR_Connected};
        o.active = info->crtc != 0;
        if (o.connected && info->nmode > 0)   // modo preferido = o primeiro da lista
            for (int m = 0; m < res->nmode; ++m)
                if (res->modes[m].id == info->modes[0]) { o.w = (int)res->modes[m].width; o.h = (int)res->modes[m].height; }
        out.push_back(o);
        XRRFreeOutputInfo(info);
    }
    XRRFreeScreenResources(res);
    return out;
}

bool run(const std::vector<std::string>& args) {
    if (args.empty()) return true;
    std::vector<char*> argv{const_cast<char*>("xrandr")};
    for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    const pid_t pid = fork();
    if (pid == 0) { execvp("xrandr", argv.data()); _exit(127); }
    int status = 0;
    if (pid < 0 || waitpid(pid, &status, 0) < 0) return false;
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

std::string savedMode() { return nigor_appearance::setting("display", "mode"); }

// Grava [display] mode na camada do utilizador, sem tocar no resto do ficheiro.
bool saveMode(const std::string& mode) {
    const std::string path = nigor_appearance::userPath();
    std::ifstream in(path);
    std::vector<std::string> lines;
    for (std::string l; std::getline(in, l);) lines.push_back(l);
    bool inSection = false, done = false;
    size_t sectionEnd = lines.size();
    bool found = false;
    for (size_t i = 0; i < lines.size() && !done; ++i) {
        const std::string t = nigor_appearance::trim(lines[i]);
        if (!t.empty() && t[0] == '[') {
            if (inSection) { sectionEnd = i; break; }
            inSection = t == "[display]";
            if (inSection) found = true;
            continue;
        }
        if (inSection && t.rfind("mode", 0) == 0 && t.find('=') != std::string::npos &&
            nigor_appearance::trim(t.substr(0, t.find('='))) == "mode") {
            lines[i] = "mode=" + mode;
            done = true;
        }
    }
    if (!done) {
        if (found) lines.insert(lines.begin() + (long)sectionEnd, "mode=" + mode);
        else { lines.push_back(""); lines.push_back("[display]"); lines.push_back("mode=" + mode); }
    }
    const std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp);
        for (const auto& l : lines) out << l << "\n";
        if (!out) return false;
    }
    return std::rename(tmp.c_str(), path.c_str()) == 0;
}

std::string label(const std::string& mode) {
    if (mode == "duplicar") return "Ecrã: duplicar";
    if (mode == "estender") return "Ecrã: estender";
    if (mode == "segundo") return "Ecrã: só o segundo ecrã";
    return "Ecrã: só o ecrã do computador";
}

void toast(const std::string& text) {
    const char* local = std::getenv("NIGOR_LOCAL");
    const std::string bin = std::string(local && *local ? local : "/nigor") + "/bin/nigor-toast";
    if (fork() == 0) { execl(bin.c_str(), bin.c_str(), text.c_str(), static_cast<char*>(nullptr)); _exit(127); }
}

// ---- lista dos modos (Super+P) ----
const char* kTitles[4] = {"Só o ecrã do computador", "Duplicar", "Estender", "Só o segundo ecrã"};
const char* kHints[4] = {"O segundo ecrã fica desligado", "Os dois ecrãs mostram o mesmo",
                         "O segundo ecrã continua à direita", "O ecrã do computador desliga-se"};

int menu(Display* d) {
    const Window root = DefaultRootWindow(d);
    // Uma só lista: um segundo Super+P com ela aberta desce uma linha.
    const Atom owner = XInternAtom(d, "_NIGOR_DISPLAY_MENU", False);
    if (const Window other = XGetSelectionOwner(d, owner); other != None) {
        XEvent e{};
        e.xclient.type = ClientMessage;
        e.xclient.window = other;
        e.xclient.message_type = owner;
        e.xclient.format = 32;
        XSendEvent(d, other, False, NoEventMask, &e);
        XFlush(d);
        return 0;
    }
    const auto outs = outputs(d);
    int connected = 0;
    for (const auto& o : outs) connected += o.connected;
    const bool second = connected > 1;
    const std::string saved = savedMode();
    int current = 0;
    for (int i = 0; i < 4; ++i) if (kModes[(size_t)i] == saved) current = i;
    if (!second) current = 0;   // sem segundo ecrã está, de facto, só o do computador
    int sel = current, hover = -1;

    using namespace nigor_appearance;
    const Tokens& t = tokens(light());
    auto col = [&](const char* hex) { return ember::color(d, hex); };
    const std::string fs = setting("appearance", "font_size");
    const int px = std::clamp(fs.empty() ? 13 : std::atoi(fs.c_str()), 10, 16);
    nigor_text::Font body = nigor_text::open(d, px), small = nigor_text::open(d, std::max(10, px - 2)),
                     title = nigor_text::open(d, px + 2, true);
    if (!body || !small || !title) return 1;

    const int pad = s4, rowH = body.height() + small.height() + 2 * s2, gap = s1;
    const int headH = title.height() + s1 + small.height() + s3;
    const int W = 380, H = pad + headH + 4 * rowH + 3 * gap + pad;
    const auto mon = nigor_display::primary(d);
    XSetWindowAttributes a{};
    a.override_redirect = True;
    a.background_pixel = col(t.surface);
    a.event_mask = ExposureMask | KeyPressMask | ButtonPressMask | PointerMotionMask;
    const Window win = XCreateWindow(d, root, mon.x + (mon.w - W) / 2, mon.y + (mon.h - H) / 2, W, H, 0,
                                     CopyFromParent, InputOutput, CopyFromParent,
                                     CWOverrideRedirect | CWBackPixel | CWEventMask, &a);
    XStoreName(d, win, "NigorOS - segundo ecra");
    XSetSelectionOwner(d, owner, win, CurrentTime);
    const Pixmap mask = XCreatePixmap(d, win, W, H, 1);
    const GC mgc = XCreateGC(d, mask, 0, nullptr);
    XSetForeground(d, mgc, 0);
    XFillRectangle(d, mask, mgc, 0, 0, W, H);
    ember::rounded(d, mask, mgc, 0, 0, W, H, r2, 1);
    XShapeCombineMask(d, win, ShapeBounding, 0, 0, mask, ShapeSet);
    XFreeGC(d, mgc);
    XFreePixmap(d, mask);
    XMapRaised(d, win);
    XSync(d, False);
    // O atalho ainda pode ter o teclado: insiste até 3 s.
    for (int i = 0; XGrabKeyboard(d, win, True, GrabModeAsync, GrabModeAsync, CurrentTime) != GrabSuccess; ++i) {
        if (i > 600) return 1;
        usleep(5000);
    }
    XGrabPointer(d, win, False, ButtonPressMask | PointerMotionMask, GrabModeAsync, GrabModeAsync, None, None,
                 CurrentTime);
    const GC gc = XCreateGC(d, win, 0, nullptr);
    auto rowTop = [&](int i) { return pad + headH + i * (rowH + gap); };
    auto enabled = [&](int i) { return second || i == 0; };

    auto paint = [&] {
        const Pixmap buf = XCreatePixmap(d, win, W, H, (unsigned)DefaultDepth(d, DefaultScreen(d)));
        ember::rounded(d, buf, gc, 0, 0, W, H, 0, col(t.outline));
        ember::rounded(d, buf, gc, 1, 1, W - 2, H - 2, r2 - 1, col(t.surface));
        XSetForeground(d, gc, col(t.sheen));
        XDrawLine(d, buf, gc, r2, 1, W - r2 - 1, 1);
        XSetForeground(d, gc, col(t.text));
        nigor_text::draw(d, buf, gc, title, pad, pad + title.ascent, "Segundo ecrã");
        XSetForeground(d, gc, col(second ? t.textDim : t.error));
        nigor_text::draw(d, buf, gc, small, pad, pad + title.height() + s1 + small.ascent,
                         second ? "Escolhe como usar os ecrãs" : "Não há segundo ecrã ligado");
        for (int i = 0; i < 4; ++i) {
            const int y = rowTop(i);
            const bool on = i == sel, en = enabled(i);
            if (on || (i == hover && en)) {
                ember::rounded(d, buf, gc, pad - s2, y, W - 2 * (pad - s2), rowH, r1, col(t.raised));
            }
            if (on) {   // a fita marca a linha escolhida
                XSetForeground(d, gc, col(t.accentFill));
                XFillRectangle(d, buf, gc, pad - s2, y + s1, 3, rowH - 2 * s1);
            }
            XSetForeground(d, gc, col(en ? t.text : t.textDim));
            std::string head = kTitles[i];
            if (i == current) head += "  · atual";
            nigor_text::draw(d, buf, gc, body, pad + s2, y + s2 + body.ascent, head);
            XSetForeground(d, gc, col(t.textDim));
            nigor_text::draw(d, buf, gc, small, pad + s2, y + s2 + body.height() + small.ascent, kHints[i]);
        }
        XCopyArea(d, buf, win, gc, 0, 0, W, H, 0, 0);
        XFreePixmap(d, buf);
        XFlush(d);
    };
    auto choose = [&](int i) {
        if (!enabled(i)) return -1;
        const std::string mode = kModes[(size_t)i];
        XDestroyWindow(d, win);
        XFlush(d);
        if (i == current) return 0;
        saveMode(mode);
        notify(d);
        const bool ok = run(plan(mode, outs));
        toast(ok ? label(mode) : "Não foi possível mudar o modo do ecrã");
        return ok ? 0 : 1;
    };
    auto rowAt = [&](int y) {
        for (int i = 0; i < 4; ++i) if (y >= rowTop(i) && y < rowTop(i) + rowH) return i;
        return -1;
    };
    auto step = [&](int delta) {
        for (int k = 0; k < 4; ++k) {
            sel = (sel + delta + 4) % 4;
            if (enabled(sel)) break;
        }
        paint();
    };

    paint();
    for (;;) {
        XEvent e;
        XNextEvent(d, &e);
        if (e.type == Expose) paint();
        else if (e.type == ClientMessage && e.xclient.message_type == owner) step(1);
        else if (e.type == MotionNotify) {
            const int r = rowAt(e.xmotion.y);
            if (r != hover) { hover = r; paint(); }
        } else if (e.type == ButtonPress) {
            const int r = e.xbutton.x >= 0 && e.xbutton.x < W ? rowAt(e.xbutton.y) : -1;
            if (r < 0) return 0;               // clique fora fecha
            if (const int res = choose(r); res >= 0) return res;
        } else if (e.type == KeyPress) {
            const KeySym k = XLookupKeysym(&e.xkey, 0);
            if (k == XK_Escape) return 0;
            if (k == XK_Down || k == XK_Tab || k == XK_p) step(1);
            else if (k == XK_Up || k == XK_ISO_Left_Tab) step(-1);
            else if (k >= XK_1 && k <= XK_4) { if (const int res = choose((int)(k - XK_1)); res >= 0) return res; }
            else if (k == XK_Return || k == XK_KP_Enter || k == XK_space) {
                if (const int res = choose(sel); res >= 0) return res;
            }
        }
    }
}

// Uma barra em cada ecrã secundário ativo (o nigor-bar sai sozinho quando o ecrã dele
// desaparece). Lançada desligada deste processo (duplo fork, sem shell).
void ensureBars(Display* d) {
    const char* local = std::getenv("NIGOR_LOCAL");
    const std::string bar = std::string(local && *local ? local : "/nigor") + "/bin/nigor-bar";
    const auto main = nigor_display::primary(d);
    for (const auto& m : nigor_display::monitors(d)) {
        if (nigor_display::same(m, main) || (m.x == main.x && m.y == main.y)) continue;   // duplicar
        const Atom owner = XInternAtom(d, nigor_display::barOwnerName(m).c_str(), False);
        if (XGetSelectionOwner(d, owner) != None) continue;
        const std::string where = std::to_string(m.x) + "," + std::to_string(m.y);
        const pid_t pid = fork();
        if (pid == 0) {
            setsid();
            if (fork() == 0) {
                execl(bar.c_str(), "nigor-bar", "--monitor", where.c_str(), static_cast<char*>(nullptr));
                _exit(127);
            }
            _exit(0);
        }
        if (pid > 0) waitpid(pid, nullptr, 0);
    }
}

std::string connectedKey(const std::vector<Output>& outs) {
    std::string k;
    for (const auto& o : outs) if (o.connected) k += o.name + ";";
    return k;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string cmd = argc > 1 ? argv[1] : "";
    if (cmd == "--selftest") return selftest();
    if (cmd != "apply" && cmd != "next" && cmd != "watch" && cmd != "plan" && cmd != "menu") {
        std::fprintf(stderr, "uso: nigor-display apply|next|menu|watch|plan [MODO]|--selftest\n");
        return 2;
    }
    Display* d = XOpenDisplay(nullptr);
    if (!d) return 1;
    if (cmd == "apply") return run(plan(savedMode(), outputs(d))) ? 0 : 1;
    if (cmd == "menu") return menu(d);
    if (cmd == "plan") {
        const auto outs = outputs(d);
        for (const auto& o : outs)
            std::printf("%-10s %s %dx%d\n", o.name.c_str(), o.connected ? "ligado " : "desligado", o.w, o.h);
        const std::string mode = argc > 2 ? argv[2] : savedMode();
        std::printf("modo %s ->", mode.empty() ? "(predefinido)" : mode.c_str());
        for (const auto& a : plan(mode, outs)) std::printf(" %s", a.c_str());
        std::printf("\n");
        return 0;
    }
    if (cmd == "next") {
        const auto outs = outputs(d);
        int connected = 0;
        for (const auto& o : outs) connected += o.connected;
        if (connected < 2) { toast("Não há segundo ecrã ligado"); return 0; }
        const std::string mode = nextMode(savedMode());
        saveMode(mode);
        nigor_appearance::notify(d);
        const bool ok = run(plan(mode, outs));
        toast(ok ? label(mode) : "Não foi possível mudar o modo do ecrã");
        return ok ? 0 : 1;
    }
    // watch: aplica o modo quando muda o conjunto de ecrãs ligados, e mantém uma
    // barra em cada ecrã secundário (também depois de uma mudança de modo).
    const int base = nigor_display::subscribe(d);
    if (base < 0) return 1;
    std::string last = connectedKey(outputs(d));
    // No arranque só há algo a fazer com um segundo ecrã ligado.
    int connected = 0;
    for (const auto& o : outputs(d)) connected += o.connected;
    if (connected > 1) run(plan(savedMode(), outputs(d)));
    ensureBars(d);
    for (;;) {
        XEvent e;
        XNextEvent(d, &e);
        if (!nigor_display::changed(d, e, base)) continue;
        usleep(800000);   // o cabo assenta: vários eventos chegam juntos
        while (XPending(d)) { XNextEvent(d, &e); nigor_display::changed(d, e, base); }
        const auto outs = outputs(d);
        const std::string now = connectedKey(outs);
        if (now != last) {   // cabo ligado ou desligado (não uma mudança de modo nossa)
            last = now;
            run(plan(savedMode(), outs));
        }
        ensureBars(d);
    }
}

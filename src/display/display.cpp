// nigor-display — modos do segundo ecrã do NigorOS.
//
// Modos ([display] mode no settings.conf):
//   computador  só o ecrã do computador (o externo desliga-se)
//   duplicar    o externo mostra o mesmo que o do computador (espelhar)
//   estender    o externo continua o ambiente ao lado ([display] position:
//               direita, esquerda, cima ou baixo do ecrã do computador)
//   segundo     só o ecrã externo (o do computador desliga-se)
// Sem ecrã externo ligado aplica-se sempre "computador": nunca fica tudo apagado.
//
// uso: nigor-display apply        aplica o modo guardado
//      nigor-display next         passa ao modo seguinte, guarda-o e avisa
//      nigor-display menu         lista dos modos para escolher (Super+P); outro Super+P
//                                 com a lista aberta desce uma linha
//      nigor-display arrange      arrastar o segundo ecrã para o lado onde está na secretária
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
#include "liquid.h"
#include "text.h"

#include <algorithm>
#include <cmath>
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
// Onde fica o segundo ecrã em relação ao do computador (modo estender).
enum Side { OnRight = 0, OnLeft, OnTop, OnBottom };
const char* kSideKeys[4] = {"direita", "esquerda", "cima", "baixo"};
const char* kSideWords[4] = {"à direita", "à esquerda", "em cima", "em baixo"};
Side sideOf(const std::string& key) {
    for (int i = 0; i < 4; ++i) if (key == kSideKeys[i]) return Side(i);
    return OnRight;
}
// Lado para onde um ecrã arrastado encaixa: o eixo em que o centro dele se afastou
// mais do centro do principal (medido em larguras/alturas dos dois juntos).
Side snapSide(double dx, double dy, double sumW, double sumH) {
    if (std::abs(dx) / std::max(1.0, sumW) >= std::abs(dy) / std::max(1.0, sumH)) return dx >= 0 ? OnRight : OnLeft;
    return dy >= 0 ? OnBottom : OnTop;
}

// `active`: já tem imagem (CRTC atribuído). Um ecrã ativo mantém a resolução que tem.
struct Output { std::string name; bool connected = false; int w = 0, h = 0; bool active = false; };

bool internalName(const std::string& n) {
    return n.rfind("eDP", 0) == 0 || n.rfind("LVDS", 0) == 0 || n.rfind("DSI", 0) == 0;
}

// Argumentos do xrandr para o modo pedido. O primeiro ecrã ligado interno é o
// "do computador"; sem interno, o primeiro ligado faz esse papel.
std::vector<std::string> plan(std::string mode, const std::vector<Output>& outs, Side side = OnRight) {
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
    // Sempre em 0x0 fora do «estender»: o modo anterior pode tê-lo deixado deslocado.
    auto main = [&](const Output& o, const std::string& where = "0x0") {
        out(o);
        if (!o.active) a.push_back("--auto");
        a.insert(a.end(), {"--primary", "--pos", where, "--scale", "1x1"});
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
        // Posições explícitas, lado a lado, sem sobreposição. A escala do «duplicar»
        // (--scale-from) fica no ecrã até alguém a tirar: aqui volta a 1:1, senão o
        // externo continua a fingir a resolução do computador e invade o outro.
        const int pw = pc->w > 0 ? pc->w : 1920, ph = pc->h > 0 ? pc->h : 1080;
        const int ew = ext->w > 0 ? ext->w : pw, eh = ext->h > 0 ? ext->h : ph;
        int px = 0, py = 0, ex = 0, ey = 0;
        if (side == OnRight) ex = pw;
        else if (side == OnLeft) px = ew;
        else if (side == OnTop) py = eh;
        else ey = ph;
        auto pos = [](int x, int y) { return std::to_string(x) + "x" + std::to_string(y); };
        main(*pc, pos(px, py));
        out(*ext); a.insert(a.end(), {"--auto", "--pos", pos(ex, ey), "--scale", "1x1"});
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
        check(join(plan(m, solo)) == "--output eDP-1 --auto --primary --pos 0x0 --scale 1x1", "sem externo: sempre só o computador");
    check(join(plan("computador", dois)) == "--output eDP-1 --auto --primary --pos 0x0 --scale 1x1 --output HDMI-1 --off", "computador");
    check(join(plan("duplicar", dois)) ==
          "--output eDP-1 --auto --primary --pos 0x0 --scale 1x1 --output HDMI-1 --auto --same-as eDP-1 --scale-from 1920x1080", "duplicar");
    check(join(plan("estender", dois)) ==
          "--output eDP-1 --auto --primary --pos 0x0 --scale 1x1 --output HDMI-1 --auto --pos 1920x0 --scale 1x1",
          "estender: à direita, lado a lado, escala 1:1");
    check(join(plan("segundo", dois)) == "--output HDMI-1 --auto --primary --pos 0x0 --scale 1x1 --output eDP-1 --off", "segundo");
    check(join(plan("lixo", dois)) == join(plan("computador", dois)), "modo desconhecido = computador");
    check(plan("estender", {{"HDMI-1", false}}).empty(), "nada ligado: não mexe");
    const std::vector<Output> secretaria = {{"DP-1", true, 1920, 1080}, {"HDMI-1", true, 1280, 1024}};
    check(join(plan("segundo", secretaria)) == "--output HDMI-1 --auto --primary --pos 0x0 --scale 1x1 --output DP-1 --off",
          "sem ecrã interno: o primeiro ligado faz de computador");
    check(join(plan("computador", {{"eDP-1", true, 1920, 1080, true}})) == "--output eDP-1 --primary --pos 0x0 --scale 1x1",
          "ecrã já ligado mantém a resolução escolhida");
    // dois: eDP 1920x1080, HDMI 2560x1440
    check(join(plan("estender", dois, OnLeft)).find("eDP-1 --auto --primary --pos 2560x0") != std::string::npos &&
          join(plan("estender", dois, OnLeft)).find("HDMI-1 --auto --pos 0x0") != std::string::npos, "estender à esquerda");
    check(join(plan("estender", dois, OnTop)).find("eDP-1 --auto --primary --pos 0x1440") != std::string::npos &&
          join(plan("estender", dois, OnTop)).find("HDMI-1 --auto --pos 0x0") != std::string::npos, "estender em cima");
    check(join(plan("estender", dois, OnBottom)).find("HDMI-1 --auto --pos 0x1080") != std::string::npos, "estender em baixo");
    {   // nenhum lado sobrepõe os dois ecrãs
        bool apart = true;
        for (int sd = 0; sd < 4; ++sd) {
            const auto v = plan("estender", dois, Side(sd));
            int p[2][2] = {}, k = 0;
            for (size_t i = 0; i + 1 < v.size(); ++i) if (v[i] == "--pos" && k < 2) { std::sscanf(v[i + 1].c_str(), "%dx%d", &p[k][0], &p[k][1]); ++k; }
            const int ax = p[0][0], ay = p[0][1], bx = p[1][0], by = p[1][1];
            apart = apart && k == 2 && (ax + 1920 <= bx || bx + 2560 <= ax || ay + 1080 <= by || by + 1440 <= ay);
        }
        check(apart, "estender: os dois ecrãs nunca se sobrepõem");
    }
    check(sideOf("esquerda") == OnLeft && sideOf("baixo") == OnBottom && sideOf("") == OnRight && sideOf("lixo") == OnRight,
          "posição guardada; desconhecida = direita");
    check(snapSide(300, 10, 3000, 2000) == OnRight && snapSide(-300, 50, 3000, 2000) == OnLeft &&
          snapSide(20, -400, 3000, 2000) == OnTop && snapSide(-30, 500, 3000, 2000) == OnBottom,
          "arrastar encaixa no lado mais próximo");
    check(snapSide(100, 100, 4000, 1000) == OnBottom, "o eixo conta em proporção ao tamanho dos ecrãs");
    check(nextMode("computador") == "duplicar" && nextMode("segundo") == "computador" && nextMode("") == "computador",
          "Super+P roda os modos");
    std::printf("display selftest: %d falhas\n", failures);
    return failures ? 1 : 0;
}

std::vector<Output> outputs(Display* d) {
    std::vector<Output> out;
    // NIGOR_DISPLAY_ENSAIO: dois ecrãs fingidos, só para ver as janelas num X sem segundo ecrã.
    if (std::getenv("NIGOR_DISPLAY_ENSAIO"))
        return {{"eDP-1", true, 1920, 1080, true}, {"HDMI-1", true, 1360, 768, true}};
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
Side savedSide() { return sideOf(nigor_appearance::setting("display", "position")); }

// Grava [display] KEY=VALUE na camada do utilizador, sem tocar no resto do ficheiro.
bool saveDisplay(const std::string& key, const std::string& mode) {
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
        if (inSection && t.find('=') != std::string::npos &&
            nigor_appearance::trim(t.substr(0, t.find('='))) == key) {
            lines[i] = key + "=" + mode;
            done = true;
        }
    }
    if (!done) {
        if (found) lines.insert(lines.begin() + (long)sectionEnd, key + "=" + mode);
        else { lines.push_back(""); lines.push_back("[display]"); lines.push_back(key + "=" + mode); }
    }
    const std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp);
        for (const auto& l : lines) out << l << "\n";
        if (!out) return false;
    }
    return std::rename(tmp.c_str(), path.c_str()) == 0;
}
bool saveMode(const std::string& mode) { return saveDisplay("mode", mode); }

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
const char* kTitles[5] = {"Só o ecrã do computador", "Duplicar", "Estender", "Só o segundo ecrã",
                         "Organizar ecrãs…"};
const char* kHints[5] = {"O segundo ecrã fica desligado", "Os dois ecrãs mostram o mesmo",
                         "", "O ecrã do computador desliga-se",
                         "Arrasta o segundo ecrã para o lado onde está"};
constexpr int kRows = 5;

int arrange(Display* d, const std::vector<Output>& outs);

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
    const int px = std::clamp(fs.empty() ? 13 : std::atoi(fs.c_str()), 10, 20);
    nigor_text::Font body = nigor_text::open(d, px), small = nigor_text::open(d, std::max(10, px - 2)),
                     title = nigor_text::open(d, px + 2, true);
    if (!body || !small || !title) return 1;

    const int pad = s4, rowH = body.height() + small.height() + 2 * s2, gap = s1;
    const int headH = title.height() + s1 + small.height() + s3;
    const int W = 380, H = pad + headH + kRows * rowH + (kRows - 1) * gap + s2 + pad;
    const auto mon = nigor_display::primary(d);
    XSetWindowAttributes a{};
    a.override_redirect = True;
    a.background_pixel = col(t.surface);
    a.event_mask = ExposureMask | KeyPressMask | ButtonPressMask | PointerMotionMask;
    nigor_liquid::Panel glass;   // o vidro do menu Iniciar (lido antes de mapear)
    glass.open(d, DefaultScreen(d), mon.x + (mon.w - W) / 2, mon.y + (mon.h - H) / 2, W, H, r2);
    const char* dimHex = glass.on ? glass.g.dim.c_str() : t.textDim;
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
    auto rowTop = [&](int i) { return pad + headH + i * (rowH + gap) + (i == 4 ? s2 : 0); };   // separador antes de Organizar
    auto enabled = [&](int i) { return second || i == 0; };

    auto paint = [&] {
        const Pixmap buf = XCreatePixmap(d, win, W, H, (unsigned)DefaultDepth(d, DefaultScreen(d)));
        if (!glass.paint(d, buf, gc)) {
            ember::rounded(d, buf, gc, 0, 0, W, H, 0, col(t.outline));
            ember::rounded(d, buf, gc, 1, 1, W - 2, H - 2, r2 - 1, col(t.surface));
            XSetForeground(d, gc, col(t.sheen));
            XDrawLine(d, buf, gc, r2, 1, W - r2 - 1, 1);
        }
        XSetForeground(d, gc, col(t.text));
        nigor_text::draw(d, buf, gc, title, pad, pad + title.ascent, "Segundo ecrã");
        XSetForeground(d, gc, col(second ? t.textDim : t.error));
        nigor_text::draw(d, buf, gc, small, pad, pad + title.height() + s1 + small.ascent,
                         second ? "Escolhe como usar os ecrãs" : "Não há segundo ecrã ligado");
        XSetForeground(d, gc, col(t.outline));
        XDrawLine(d, buf, gc, pad, rowTop(4) - s1 - 1, W - pad - 1, rowTop(4) - s1 - 1);
        for (int i = 0; i < kRows; ++i) {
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
            XSetForeground(d, gc, col(dimHex));
            const std::string hint = i == 2 ? std::string("O segundo ecrã fica ") + kSideWords[savedSide()] : kHints[i];
            nigor_text::draw(d, buf, gc, small, pad + s2, y + s2 + body.height() + small.ascent, hint);
        }
        XCopyArea(d, buf, win, gc, 0, 0, W, H, 0, 0);
        XFreePixmap(d, buf);
        XFlush(d);
    };
    auto choose = [&](int i) {
        if (!enabled(i)) return -1;
        if (i == 4) {                         // Organizar: troca a lista pela vista dos ecrãs
            XUngrabPointer(d, CurrentTime);
            XUngrabKeyboard(d, CurrentTime);
            XDestroyWindow(d, win);
            XSetSelectionOwner(d, owner, None, CurrentTime);
            XFlush(d);
            return arrange(d, outs);
        }
        const std::string mode = kModes[(size_t)i];
        XDestroyWindow(d, win);
        XFlush(d);
        if (i == current) return 0;
        saveMode(mode);
        notify(d);
        const bool ok = run(plan(mode, outs, savedSide()));
        toast(ok ? label(mode) : "Não foi possível mudar o modo do ecrã");
        return ok ? 0 : 1;
    };
    auto rowAt = [&](int y) {
        for (int i = 0; i < kRows; ++i) if (y >= rowTop(i) && y < rowTop(i) + rowH) return i;
        return -1;
    };
    auto step = [&](int delta) {
        for (int k = 0; k < kRows; ++k) {
            sel = (sel + delta + kRows) % kRows;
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
            else if (k >= XK_1 && k <= XK_5) { if (const int res = choose((int)(k - XK_1)); res >= 0) return res; }
            else if (k == XK_Return || k == XK_KP_Enter || k == XK_space) {
                if (const int res = choose(sel); res >= 0) return res;
            }
        }
    }
}

// ---- organizar os ecrãs (como nas Definições de ecrã do Windows) ----
// Dois retângulos à escala das resoluções: o 1 (computador) fica parado ao centro,
// o 2 arrasta-se com o rato e, ao largar, encaixa no lado mais próximo. As setas
// também mudam o lado. Aplicar grava [display] position e passa a «estender».
int arrange(Display* d, const std::vector<Output>& outs) {
    const Output* pc = nullptr;
    const Output* ext = nullptr;
    for (const Output& o : outs) if (o.connected && internalName(o.name) && !pc) pc = &o;
    for (const Output& o : outs) {
        if (!o.connected) continue;
        if (!pc) { pc = &o; continue; }
        if (&o != pc && !ext) ext = &o;
    }
    if (!pc || !ext) { toast("Não há segundo ecrã ligado"); return 0; }
    const Window root = DefaultRootWindow(d);
    const Atom owner = XInternAtom(d, "_NIGOR_DISPLAY_MENU", False);
    if (XGetSelectionOwner(d, owner) != None) return 0;

    using namespace nigor_appearance;
    const Tokens& t = tokens(light());
    auto col = [&](const char* hex) { return ember::color(d, hex); };
    const std::string accent = setting("appearance", "accent_color");
    const std::string fs = setting("appearance", "font_size");
    const int px = std::clamp(fs.empty() ? 13 : std::atoi(fs.c_str()), 10, 20);
    nigor_text::Font body = nigor_text::open(d, px), small = nigor_text::open(d, std::max(10, px - 2)),
                     title = nigor_text::open(d, px + 2, true), big = nigor_text::open(d, px * 2 + 8, true);
    if (!body || !small || !title || !big) return 1;

    const int pad = s5, W = 600;
    const int headH = title.height() + s1 + small.height() + s4;
    const int canvasH = 300, btnH = body.height() + 2 * s2;
    const int H = pad + headH + canvasH + s4 + small.height() + s4 + btnH + pad;
    const int cx0 = pad, cy0 = pad + headH, cw = W - 2 * pad;
    const int pcW = std::max(1, pc->w), pcH = std::max(1, pc->h);
    const int exW = std::max(1, ext->w ? ext->w : pcW), exH = std::max(1, ext->h ? ext->h : pcH);
    // Escala para caber o 1 ao centro e o 2 em qualquer dos lados.
    const double k = 0.9 * std::min(double(cw) / (pcW + 2.0 * exW), double(canvasH) / (pcH + 2.0 * exH));
    const int aw = int(pcW * k), ah = int(pcH * k), bw = int(exW * k), bh = int(exH * k);
    const int ax = cx0 + (cw - aw) / 2, ay = cy0 + (canvasH - ah) / 2;
    constexpr int gap = 6;
    auto placed = [&](Side sd, int& x, int& y) {
        x = sd == OnRight ? ax + aw + gap : sd == OnLeft ? ax - bw - gap : ax;
        y = sd == OnBottom ? ay + ah + gap : sd == OnTop ? ay - bh - gap : ay;
    };
    Side side = savedSide();
    const Side before = side;
    int bx = 0, by = 0;
    placed(side, bx, by);
    bool dragging = false;
    int grabDx = 0, grabDy = 0;

    const auto mon = nigor_display::primary(d);
    XSetWindowAttributes a{};
    a.override_redirect = True;
    a.background_pixel = col(t.surface);
    a.event_mask = ExposureMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask;
    nigor_liquid::Panel glass;   // o vidro do menu Iniciar (lido antes de mapear)
    glass.open(d, DefaultScreen(d), mon.x + (mon.w - W) / 2, mon.y + (mon.h - H) / 2, W, H, r2);
    const char* dimHex = glass.on ? glass.g.dim.c_str() : t.textDim;
    const Window win = XCreateWindow(d, root, mon.x + (mon.w - W) / 2, mon.y + (mon.h - H) / 2, W, H, 0,
                                     CopyFromParent, InputOutput, CopyFromParent,
                                     CWOverrideRedirect | CWBackPixel | CWEventMask, &a);
    XStoreName(d, win, "NigorOS - organizar ecras");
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
    for (int i = 0; XGrabKeyboard(d, win, True, GrabModeAsync, GrabModeAsync, CurrentTime) != GrabSuccess; ++i) {
        if (i > 600) return 1;
        usleep(5000);
    }
    XGrabPointer(d, win, False, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, GrabModeAsync,
                 GrabModeAsync, None, None, CurrentTime);
    const GC gc = XCreateGC(d, win, 0, nullptr);

    // Botões (direita para a esquerda): Aplicar (fita) e Cancelar.
    const int applyW = nigor_text::width(d, body, "Aplicar") + 2 * s5;
    const int cancelW = nigor_text::width(d, body, "Cancelar") + 2 * s5;
    const int btnY = H - pad - btnH;
    const int applyX = W - pad - applyW, cancelX = applyX - s2 - cancelW;
    int hover = -1;   // 0 aplicar, 1 cancelar, 2 ecrã 2
    auto inside = [](int x, int y, int rx, int ry, int rw, int rh) { return x >= rx && x < rx + rw && y >= ry && y < ry + rh; };
    auto target = [&] {   // lado em que o 2 vai encaixar com a posição atual
        return snapSide((bx + bw / 2.0) - (ax + aw / 2.0), (by + bh / 2.0) - (ay + ah / 2.0), aw + bw, ah + bh);
    };

    auto screen = [&](Drawable buf, int x, int y, int w, int h, const char* num, const std::string& name, bool picked) {
        ember::rounded(d, buf, gc, x, y, w, h, r1, col(picked ? t.raised : t.sunken));
        if (picked) {   // o escolhido leva a fita, como na barra
            XSetForeground(d, gc, col(accent.empty() ? t.accentFill : accent.c_str()));
            XSetLineAttributes(d, gc, 2, LineSolid, CapButt, JoinMiter);
            XDrawRectangle(d, buf, gc, x + 1, y + 1, w - 3, h - 3);
            XSetLineAttributes(d, gc, 0, LineSolid, CapButt, JoinMiter);
        } else {
            XSetForeground(d, gc, col(t.outline));
            XDrawRectangle(d, buf, gc, x, y, w - 1, h - 1);
        }
        XSetForeground(d, gc, col(t.text));
        const int nw = nigor_text::width(d, big, num);
        nigor_text::draw(d, buf, gc, big, x + (w - nw) / 2, y + (h - big.height()) / 2 + big.ascent - small.height() / 2, num);
        XSetForeground(d, gc, col(dimHex));
        const std::string n = nigor_text::fit(d, small, name, w - 2 * s2);
        nigor_text::draw(d, buf, gc, small, x + (w - nigor_text::width(d, small, n)) / 2, y + h - s2 - small.descent, n);
    };
    auto paint = [&] {
        const Pixmap buf = XCreatePixmap(d, win, W, H, (unsigned)DefaultDepth(d, DefaultScreen(d)));
        if (!glass.paint(d, buf, gc)) {
            ember::rounded(d, buf, gc, 0, 0, W, H, 0, col(t.outline));
            ember::rounded(d, buf, gc, 1, 1, W - 2, H - 2, r2 - 1, col(t.surface));
            XSetForeground(d, gc, col(t.sheen));
            XDrawLine(d, buf, gc, r2, 1, W - r2 - 1, 1);
        }
        XSetForeground(d, gc, col(t.text));
        nigor_text::draw(d, buf, gc, title, pad, pad + title.ascent, "Organizar ecrãs");
        XSetForeground(d, gc, col(dimHex));
        nigor_text::draw(d, buf, gc, small, pad, pad + title.height() + s1 + small.ascent,
                         "Arrasta o ecrã 2 para o lado onde ele está na tua secretária");
        // Área de desenho rebaixada, como um tabuleiro.
        ember::rounded(d, buf, gc, cx0, cy0, cw, canvasH, r2, col(t.bg));
        screen(buf, ax, ay, aw, ah, "1", pc->name + " · " + std::to_string(pcW) + "×" + std::to_string(pcH), false);
        // Ao arrastar, o lado onde vai encaixar acende no ecrã 1.
        if (dragging) {
            const Side sd = target();
            XSetForeground(d, gc, col(t.accent));
            const int th = 4;
            if (sd == OnRight) XFillRectangle(d, buf, gc, ax + aw - th, ay, th, ah);
            if (sd == OnLeft) XFillRectangle(d, buf, gc, ax, ay, th, ah);
            if (sd == OnTop) XFillRectangle(d, buf, gc, ax, ay, aw, th);
            if (sd == OnBottom) XFillRectangle(d, buf, gc, ax, ay + ah - th, aw, th);
        }
        screen(buf, bx, by, bw, bh, "2", ext->name + " · " + std::to_string(exW) + "×" + std::to_string(exH),
               true);
        // Onde fica, em palavras (e as setas, para quem não usa o rato).
        XSetForeground(d, gc, col(dimHex));
        const Side shown = dragging ? target() : side;
        nigor_text::draw(d, buf, gc, small, pad, cy0 + canvasH + s4 + small.ascent,
                         std::string("Ecrã 2 ") + kSideWords[shown] + " do ecrã 1  ·  setas mudam o lado  ·  Enter aplica");
        auto button = [&](int x, const char* label, bool primary, bool hot) {
            ember::rounded(d, buf, gc, x, btnY, primary ? applyW : cancelW, btnH, r1,
                           col(primary ? t.accentFill : hot ? t.outline : t.raised));
            XSetForeground(d, gc, col(t.text));
            const int lw = nigor_text::width(d, body, label);
            nigor_text::draw(d, buf, gc, body, x + ((primary ? applyW : cancelW) - lw) / 2, btnY + s2 + body.ascent, label);
        };
        button(cancelX, "Cancelar", false, hover == 1);
        button(applyX, "Aplicar", true, hover == 0);
        XCopyArea(d, buf, win, gc, 0, 0, W, H, 0, 0);
        XFreePixmap(d, buf);
        XFlush(d);
    };
    auto finish = [&](bool apply) {
        XUngrabPointer(d, CurrentTime);
        XUngrabKeyboard(d, CurrentTime);
        XDestroyWindow(d, win);
        XFlush(d);
        if (!apply) return 0;
        if (side == before && savedMode() == "estender") return 0;
        saveDisplay("position", kSideKeys[side]);
        saveMode("estender");   // a posição só existe no modo estender
        nigor_appearance::notify(d);
        const bool ok = run(plan("estender", outs, side));
        toast(ok ? std::string("Segundo ecrã ") + kSideWords[side] : "Não foi possível mudar a posição do ecrã");
        return ok ? 0 : 1;
    };

    paint();
    for (;;) {
        XEvent e;
        XNextEvent(d, &e);
        if (e.type == Expose) paint();
        else if (e.type == ButtonPress && e.xbutton.button == Button1) {
            const int x = e.xbutton.x, y = e.xbutton.y;
            if (inside(x, y, applyX, btnY, applyW, btnH)) return finish(true);
            if (inside(x, y, cancelX, btnY, cancelW, btnH)) return finish(false);
            if (inside(x, y, bx, by, bw, bh)) { dragging = true; grabDx = x - bx; grabDy = y - by; paint(); }
            else if (!inside(x, y, 0, 0, W, H)) return finish(false);   // clique fora cancela
        } else if (e.type == MotionNotify) {
            const int x = e.xmotion.x, y = e.xmotion.y;
            if (dragging) {
                bx = std::clamp(x - grabDx, cx0, cx0 + cw - bw);
                by = std::clamp(y - grabDy, cy0, cy0 + canvasH - bh);
                paint();
            } else {
                const int h = inside(x, y, applyX, btnY, applyW, btnH) ? 0 : inside(x, y, cancelX, btnY, cancelW, btnH) ? 1
                            : inside(x, y, bx, by, bw, bh) ? 2 : -1;
                if (h != hover) { hover = h; paint(); }
            }
        } else if (e.type == ButtonRelease && e.xbutton.button == Button1 && dragging) {
            dragging = false;
            side = target();
            placed(side, bx, by);
            paint();
        } else if (e.type == KeyPress) {
            const KeySym ks = XLookupKeysym(&e.xkey, 0);
            if (ks == XK_Escape) return finish(false);
            if (ks == XK_Return || ks == XK_KP_Enter) return finish(true);
            const Side next = ks == XK_Right ? OnRight : ks == XK_Left ? OnLeft : ks == XK_Up ? OnTop : ks == XK_Down ? OnBottom : side;
            if (next != side) { side = next; placed(side, bx, by); paint(); }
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
    if (cmd != "apply" && cmd != "next" && cmd != "watch" && cmd != "plan" && cmd != "menu" && cmd != "arrange") {
        std::fprintf(stderr, "uso: nigor-display apply|next|menu|arrange|watch|plan [MODO]|--selftest\n");
        return 2;
    }
    Display* d = XOpenDisplay(nullptr);
    if (!d) return 1;
    if (cmd == "apply") return run(plan(savedMode(), outputs(d), savedSide())) ? 0 : 1;
    if (cmd == "menu") return menu(d);
    if (cmd == "arrange") {
        // NIGOR_DISPLAY_ENSAIO: dois ecrãs fingidos, só para ver a vista num X sem segundo ecrã.
        return arrange(d, outputs(d));
    }
    if (cmd == "plan") {
        const auto outs = outputs(d);
        for (const auto& o : outs)
            std::printf("%-10s %s %dx%d\n", o.name.c_str(), o.connected ? "ligado " : "desligado", o.w, o.h);
        const std::string mode = argc > 2 ? argv[2] : savedMode();
        std::printf("modo %s ->", mode.empty() ? "(predefinido)" : mode.c_str());
        for (const auto& a : plan(mode, outs, savedSide())) std::printf(" %s", a.c_str());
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
        const bool ok = run(plan(mode, outs, savedSide()));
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
    if (connected > 1) run(plan(savedMode(), outputs(d), savedSide()));
    ensureBars(d);
    // O fundo é uma imagem do tamanho do ecrã: quando o tamanho total muda (modo,
    // cabo, VirtualBox a redimensionar) volta a ser gerado. Antes era o
    // nigor-resolution watch a fazê-lo, a perguntar ao xrandr de segundo a segundo.
    auto rootSize = [&] { const auto r = nigor_display::rootRect(d); return std::make_pair(r.w, r.h); };
    auto lastSize = rootSize();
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
            run(plan(savedMode(), outs, savedSide()));
        }
        ensureBars(d);
        if (rootSize() != lastSize) {
            lastSize = rootSize();
            const char* local = std::getenv("NIGOR_LOCAL");
            const std::string init = std::string(local && *local ? local : "/nigor") + "/bin/nigor-wallpaper-init";
            const pid_t pid = fork();
            if (pid == 0) { execl(init.c_str(), init.c_str(), static_cast<char*>(nullptr)); _exit(127); }
            if (pid > 0) waitpid(pid, nullptr, 0);
        }
    }
}

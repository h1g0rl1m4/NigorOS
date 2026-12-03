// nigor-appcenter — Centro de Aplicações do NigorOS (pacman + Flatpak).
//
// uso: nigor-appcenter [PESQUISA]
//      nigor-appcenter --selftest
//
// Escreve-se para pesquisar (Enter procura nos repositórios do Arch e no Flathub); o botão
// (ou Ctrl+Enter) instala ou remove o selecionado.
// Instalar/Remover do Arch passa pelo pkexec: o próprio pedido de palavra-passe do Polkit
// é a confirmação. O Flatpak instala só para o utilizador (sem palavra-passe).
// Nada passa por uma shell: pesquisa e nomes de pacotes vão como argumentos do execvp.
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>

#include "appearance.h"
#include "display_geometry.h"
#include "ember.h"
#include "dynamic_glass.h"
#include "text.h"

#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <poll.h>
#include <set>
#include <sstream>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

// ======================= puro (testado) =======================
struct Pkg {
    std::string id, name, summary, version, source;   // source: repositório (extra, core...) ou "flathub"
    bool flatpak = false, installed = false;
    bool operator==(const Pkg&) const = default;
};

// Saída de `pacman -Ss`: "repo/nome versão [installed]" e a descrição na linha seguinte.
std::vector<Pkg> parsePacman(const std::string& out) {
    std::vector<Pkg> v;
    std::istringstream in(out);
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        if (line[0] == ' ' || line[0] == '\t') {
            if (!v.empty() && v.back().summary.empty()) v.back().summary = nigor_appearance::trim(line);
            continue;
        }
        const size_t slash = line.find('/'), sp = line.find(' ');
        if (slash == std::string::npos || sp == std::string::npos || slash > sp) continue;
        Pkg p;
        p.source = line.substr(0, slash);
        p.id = p.name = line.substr(slash + 1, sp - slash - 1);
        const size_t vend = line.find(' ', sp + 1);
        p.version = line.substr(sp + 1, vend == std::string::npos ? std::string::npos : vend - sp - 1);
        p.installed = line.find("[installed") != std::string::npos;
        v.push_back(p);
    }
    return v;
}
// Saída de `flatpak search --columns=application,name,description,remotes` (separada por tabs).
std::vector<Pkg> parseFlatpak(const std::string& out, const std::set<std::string>& installed) {
    std::vector<Pkg> v;
    std::istringstream in(out);
    std::string line;
    while (std::getline(in, line)) {
        std::vector<std::string> f;
        std::string cell;
        std::istringstream cells(line);
        while (std::getline(cells, cell, '\t')) f.push_back(cell);
        if (f.size() < 3 || f[0].find('.') == std::string::npos) continue;   // "No matches found" e afins
        Pkg p;
        p.flatpak = true;
        p.id = f[0];
        p.name = f[1];
        p.summary = f[2];
        p.source = f.size() > 3 && !f[3].empty() ? f[3].substr(0, f[3].find(',')) : "flathub";
        p.installed = installed.count(p.id) > 0;
        v.push_back(p);
    }
    return v;
}
// Nome exato primeiro, depois o que começa pela pesquisa, depois o resto (ordem original).
void rank(std::vector<Pkg>& v, const std::string& q) {
    auto low = [](std::string s) { for (char& c : s) c = (char)std::tolower((unsigned char)c); return s; };
    const std::string lq = low(q);
    auto key = [&](const Pkg& p) {
        const std::string n = low(p.name), id = low(p.id);
        if (n == lq || id == lq) return 0;
        if (n.rfind(lq, 0) == 0) return 1;
        return 2;
    };
    std::stable_sort(v.begin(), v.end(), [&](const Pkg& a, const Pkg& b) { return key(a) < key(b); });
}
// Comando de instalação/remoção (argv, sem shell).
std::vector<std::string> actionArgs(const Pkg& p) {
    if (p.flatpak) {
        if (p.installed) return {"flatpak", "uninstall", "-y", "--noninteractive", p.id};
        return {"flatpak", "install", "-y", "--noninteractive", "--user", p.source.empty() ? "flathub" : p.source, p.id};
    }
    if (p.installed) return {"pkexec", "pacman", "-Rns", "--noconfirm", "--", p.id};
    return {"pkexec", "pacman", "-S", "--needed", "--noconfirm", "--", p.id};
}

// Corre argv e devolve stdout (até 2 MB); `code` recebe o estado de saída.
std::string capture(const std::vector<std::string>& args, int& code) {
    int fd[2];
    code = -1;
    if (pipe(fd) != 0) return "";
    const pid_t pid = fork();
    if (pid == 0) {
        dup2(fd[1], 1);
        const int null = open("/dev/null", O_WRONLY);
        if (null >= 0) dup2(null, 2);
        close(fd[0]);
        close(fd[1]);
        std::vector<char*> av;
        for (const auto& a : args) av.push_back(const_cast<char*>(a.c_str()));
        av.push_back(nullptr);
        execvp(av[0], av.data());
        _exit(127);
    }
    close(fd[1]);
    std::string out;
    char buf[8192];
    ssize_t n;
    while ((n = read(fd[0], buf, sizeof buf)) > 0)
        if (out.size() < (2u << 20)) out.append(buf, (size_t)n);
    close(fd[0]);
    int st = 0;
    if (pid > 0 && waitpid(pid, &st, 0) == pid && WIFEXITED(st)) code = WEXITSTATUS(st);
    return out;
}

int selftest() {
    int fail = 0, total = 0;
    auto check = [&](bool ok, const char* what) { ++total; std::printf("%s %s\n", ok ? "PASS" : "FAIL", what); fail += !ok; };
    const auto pm = parsePacman("extra/gimp 3.2.8-2 [installed]\n    GNU Image Manipulation Program\n"
                                "extra/gimp-help-pt 2.10-1\n    Ajuda\nlixo sem barra\n");
    check(pm.size() == 2 && pm[0].id == "gimp" && pm[0].source == "extra" && pm[0].version == "3.2.8-2" && pm[0].installed &&
              pm[0].summary == "GNU Image Manipulation Program" && !pm[1].installed && pm[1].summary == "Ajuda",
          "pacman -Ss: repositório, versão, instalado e descrição");
    const auto fp = parseFlatpak("org.gimp.GIMP\tGIMP\tImagens\tflathub\nNo matches found\norg.x.Y\tY\tDesc\tflathub,outro\n",
                                 {"org.gimp.GIMP"});
    check(fp.size() == 2 && fp[0].flatpak && fp[0].installed && fp[0].name == "GIMP" && !fp[1].installed && fp[1].source == "flathub",
          "flatpak search: colunas, instalado e remoto");
    std::vector<Pkg> r{{"gimp-help", "gimp-help", "", "", "", false, false}, {"x", "agimp", "", "", "", false, false},
                       {"gimp", "gimp", "", "", "", false, false}};
    rank(r, "GIMP");
    check(r[0].id == "gimp" && r[1].id == "gimp-help" && r[2].id == "x", "nome exato primeiro, depois prefixo");
    Pkg a{"gimp", "gimp", "", "", "extra", false, false};
    check(actionArgs(a) == std::vector<std::string>{"pkexec", "pacman", "-S", "--needed", "--noconfirm", "--", "gimp"},
          "instalar do Arch pede palavra-passe (pkexec), com -- antes do nome");
    a.installed = true;
    check(actionArgs(a)[2] == "-Rns", "remover do Arch");
    Pkg f{"org.gimp.GIMP", "GIMP", "", "", "flathub", true, false};
    check(actionArgs(f) == std::vector<std::string>{"flatpak", "install", "-y", "--noninteractive", "--user", "flathub", "org.gimp.GIMP"},
          "Flatpak instala só para o utilizador");
    int code = 0;
    check(capture({"printf", "%s", "a;b $(x)"}, code) == "a;b $(x)" && code == 0, "argumentos nunca passam por uma shell");
    std::printf("SUMMARY %d PASS %d FAIL\n", total - fail, fail);
    return fail != 0;
}

// ======================= janela =======================
int run(std::string query) {
    Display* d = XOpenDisplay(nullptr);
    if (!d) return 1;
    using namespace nigor_appearance;
    const Tokens& t = tokens(light());
    auto col = [&](const char* hex) { return ember::color(d, hex); };
    const std::string fs = setting("appearance", "font_size");
    const int px = std::clamp(fs.empty() ? 13 : std::atoi(fs.c_str()), 10, 20);
    nigor_text::Font body = nigor_text::open(d, px), small = nigor_text::open(d, std::max(10, px - 2)),
                     bold = nigor_text::open(d, px, true), title = nigor_text::open(d, px + 6, true);
    if (!body || !small || !bold || !title) return 1;

    std::mutex mu;
    std::vector<Pkg> results;
    std::atomic<bool> searching{false}, dirty{false}, working{false};
    std::string status = "Escreve o nome de uma aplicação e carrega em Enter.";

    auto search = [&](const std::string& q) {
        if (q.empty() || searching) return;
        searching = true;
        { std::lock_guard<std::mutex> l(mu); results.clear(); status = "A procurar «" + q + "»..."; }
        std::thread([&, q] {
            int c1 = 0, c2 = 0, c3 = 0;
            std::vector<Pkg> v = parsePacman(capture({"pacman", "-Ss", "--", q}, c1));
            std::set<std::string> inst;
            std::istringstream il(capture({"flatpak", "list", "--app", "--columns=application"}, c2));
            for (std::string l; std::getline(il, l);) inst.insert(nigor_appearance::trim(l));
            const auto fp = parseFlatpak(capture({"flatpak", "search", "--columns=application,name,description,remotes", "--", q}, c3), inst);
            v.insert(v.end(), fp.begin(), fp.end());
            rank(v, q);
            if (v.size() > 300) v.resize(300);
            std::lock_guard<std::mutex> l(mu);
            results = std::move(v);
            status = results.empty() ? "Nada encontrado para «" + q + "»." : std::to_string(results.size()) + " resultados para «" + q + "».";
            searching = false;
            dirty = true;
        }).detach();
    };
    auto act = [&](Pkg p) {
        if (working) return;
        working = true;
        { std::lock_guard<std::mutex> l(mu); status = (p.installed ? "A remover " : "A instalar ") + p.name + "..."; }
        std::thread([&, p] {
            int code = 0;
            capture(actionArgs(p), code);
            std::lock_guard<std::mutex> l(mu);
            // 126/127 do pkexec: autenticação cancelada ou recusada.
            status = code == 0 ? (p.installed ? p.name + " removida." : p.name + " instalada.")
                   : code == 126 || code == 127 ? "Cancelado: a palavra-passe não foi confirmada."
                   : "Não foi possível " + std::string(p.installed ? "remover " : "instalar ") + p.name + " (código " + std::to_string(code) + ").";
            if (code == 0)
                for (auto& r : results) if (r.id == p.id && r.flatpak == p.flatpak) r.installed = !p.installed;
            working = false;
            dirty = true;
        }).detach();
    };

    const auto mon = nigor_display::primary(d);
    int W = std::min(900, mon.w - 80), H = std::min(640, mon.h - 120);
    XSetWindowAttributes a{};
    a.background_pixel = col(t.surface);
    a.event_mask = ExposureMask | KeyPressMask | ButtonPressMask | StructureNotifyMask;
    const Window win = XCreateWindow(d, DefaultRootWindow(d), mon.x + (mon.w - W) / 2, mon.y + (mon.h - H) / 2, W, H, 0,
                                     CopyFromParent, InputOutput, CopyFromParent, CWBackPixel | CWEventMask, &a);
    XStoreName(d, win, "Centro de Aplicações");
    const Atom utf8 = XInternAtom(d, "UTF8_STRING", False);
    const char* wname = "Centro de Aplicações";
    XChangeProperty(d, win, XInternAtom(d, "_NET_WM_NAME", False), utf8, 8, PropModeReplace, (const unsigned char*)wname, (int)std::strlen(wname));
    XClassHint ch{const_cast<char*>("nigor-appcenter"), const_cast<char*>("Nigor-appcenter")};
    XSetClassHint(d, win, &ch);
    Atom del = XInternAtom(d, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(d, win, &del, 1);
    XMapWindow(d, win);
    nigor_appearance::subscribe(d);
    const GC gc = XCreateGC(d, win, 0, nullptr);

    const int pad = s5, fieldH = body.height() + 2 * s3, rowH = body.height() + small.height() + 3 * s2;
    const int listY = pad + title.height() + s4 + fieldH + s4 + small.height() + s3;
    int sel = 0, scroll = 0;
    struct Hit { int x, y, w, h, kind, idx; };   // kind 0 linha, 1 botão, 2 atualizar tudo
    std::vector<Hit> hits;
    auto rows = [&] { return std::max(1, (H - listY - pad) / rowH); };

    nigor_liquid::LiveWindowGlass glass{"appcenter"};   // o vidro do menu Iniciar sobre o papel de parede
    auto paint = [&] {
        std::lock_guard<std::mutex> l(mu);
        hits.clear();
        const Pixmap buf = XCreatePixmap(d, win, (unsigned)W, (unsigned)H, (unsigned)DefaultDepth(d, DefaultScreen(d)));
        if (!glass.paint(d, buf, gc, W, H)) {
            XSetForeground(d, gc, col(t.surface));
            XFillRectangle(d, buf, gc, 0, 0, (unsigned)W, (unsigned)H);
        }
        XSetForeground(d, gc, col(t.text));
        nigor_text::draw(d, buf, gc, title, pad, pad + title.ascent, "Centro de Aplicações");
        // Atualizar tudo (abre o terminal com o atualizador existente, que mostra o progresso).
        const char* upd = "Atualizar tudo";
        const int uw = nigor_text::width(d, body, upd) + 2 * s4, uh = body.height() + 2 * s2, ux = W - pad - uw;
        ember::rounded(d, buf, gc, ux, pad, uw, uh, uh / 2, col(t.raised));
        XSetForeground(d, gc, col(t.text));
        nigor_text::draw(d, buf, gc, body, ux + s4, nigor_text::baseline(pad, uh, body), upd);
        hits.push_back({ux, pad, uw, uh, 2, 0});
        // campo de pesquisa
        const int fy = pad + title.height() + s4;
        ember::rounded(d, buf, gc, pad, fy, W - 2 * pad, fieldH, r2, col(t.sunken));
        XSetForeground(d, gc, col(query.empty() ? t.outline : t.accent));
        XFillRectangle(d, buf, gc, pad + s2, fy + fieldH - 2, (unsigned)(W - 2 * pad - 2 * s2), 2);
        XSetForeground(d, gc, col(query.empty() ? t.textDim : t.text));
        const std::string shown = query.empty() ? "Procurar aplicações (Arch e Flathub)" : query + "|";
        nigor_text::draw(d, buf, gc, body, pad + s3, nigor_text::baseline(fy, fieldH, body), shown);
        // estado
        XSetForeground(d, gc, col(searching || working ? t.accent : t.textDim));
        nigor_text::draw(d, buf, gc, small, pad, fy + fieldH + s4 + small.ascent, nigor_text::fit(d, small, status, W - 2 * pad));
        // resultados
        const int vr = rows();
        sel = std::clamp(sel, 0, std::max(0, (int)results.size() - 1));
        if (sel < scroll) scroll = sel;
        if (sel >= scroll + vr) scroll = sel - vr + 1;
        scroll = std::clamp(scroll, 0, std::max(0, (int)results.size() - vr));
        for (int r = 0; r < vr && scroll + r < (int)results.size(); ++r) {
            const int i = scroll + r, y = listY + r * rowH;
            const Pkg& p = results[(size_t)i];
            if (i == sel) {
                ember::rounded(d, buf, gc, pad - s2, y, W - 2 * pad + 2 * s2, rowH - s1, r2, col(t.raised));
                XSetForeground(d, gc, col(t.accent));
                XFillRectangle(d, buf, gc, pad - s2, y + s2, 3, (unsigned)(rowH - s1 - 2 * s2));
            }
            const char* btn = p.installed ? "Remover" : "Instalar";
            const int bw = nigor_text::width(d, body, btn) + 2 * s4, bh = body.height() + 2 * s2;
            const int bx = W - pad - bw, by = y + (rowH - s1 - bh) / 2;
            ember::rounded(d, buf, gc, bx, by, bw, bh, bh / 2, col(p.installed ? t.sunken : t.accentFill));
            XSetForeground(d, gc, col(t.text));
            nigor_text::draw(d, buf, gc, body, bx + s4, nigor_text::baseline(by, bh, body), btn);
            hits.push_back({bx, by, bw, bh, 1, i});
            // selo da origem
            const std::string badge = p.flatpak ? "Flatpak" : "Arch · " + p.source;
            const int bgw = nigor_text::width(d, small, badge) + 2 * s2, tx = pad + s2;
            std::string nm = p.name + (p.installed ? "  ✓ instalada" : "");
            const int maxName = bx - s4 - tx - bgw - s3;
            nm = nigor_text::fit(d, bold, nm, maxName);
            XSetForeground(d, gc, col(t.text));
            nigor_text::draw(d, buf, gc, bold, tx, y + s2 + bold.ascent, nm);
            const int bgx = tx + nigor_text::width(d, bold, nm) + s3, bgy = y + s2 + (bold.height() - small.height()) / 2 - 1;
            ember::rounded(d, buf, gc, bgx, bgy, bgw, small.height() + 2, r1, col(t.sunken));
            XSetForeground(d, gc, col(p.flatpak ? t.accent : t.textDim));
            nigor_text::draw(d, buf, gc, small, bgx + s2, bgy + 1 + small.ascent, badge);
            XSetForeground(d, gc, col(glass.dim(t.textDim)));
            std::string sum = p.summary + (p.version.empty() ? "" : "  ·  " + p.version);
            nigor_text::draw(d, buf, gc, small, tx, y + s2 + bold.height() + s1 + small.ascent, nigor_text::fit(d, small, sum, bx - s4 - tx));
            hits.push_back({pad - s2, y, bx - pad, rowH, 0, i});
        }
        XCopyArea(d, buf, win, gc, 0, 0, (unsigned)W, (unsigned)H, 0, 0);
        XFreePixmap(d, buf);
    };
    auto current = [&](int i, Pkg& out) {
        std::lock_guard<std::mutex> l(mu);
        if (i < 0 || i >= (int)results.size()) return false;
        out = results[(size_t)i];
        return true;
    };
    auto updateAll = [&] {
        // Dois forks: o terminal fica órfão (sem zombie) e o waitpid das pesquisas não o apanha.
        const pid_t mid = fork();
        if (mid == 0) {
            if (fork() == 0) {
                setsid();
                execlp("xterm", "xterm", "-T", "Atualizar o NigorOS", "-e", "/nigor/bin/nigor-apps-atualizar", (char*)nullptr);
                _exit(127);
            }
            _exit(0);
        }
        if (mid > 0) waitpid(mid, nullptr, 0);
    };
    signal(SIGCHLD, SIG_DFL);   // capture() espera pelos seus filhos
    if (!query.empty()) search(query);

    const int xfd = ConnectionNumber(d);
    for (;;) {
        if (!XPending(d)) {
            pollfd pf{xfd, POLLIN, 0};
            poll(&pf, 1, glass.wait() >= 0 ? std::min(150, glass.wait()) : 150);
            if (glass.due(d, win)) dirty = true;
            if (dirty.exchange(false)) paint();
            if (!XPending(d)) continue;
        }
        XEvent ev;
        XNextEvent(d, &ev);
        glass.event(ev);
        if (nigor_appearance::changed(d, ev)) { paint(); continue; }
        if (ev.type == ClientMessage && (Atom)ev.xclient.data.l[0] == del) break;
        if (ev.type == ConfigureNotify && ev.xconfigure.window == win) {
            glass.moved();
            if (ev.xconfigure.width != W || ev.xconfigure.height != H) { W = ev.xconfigure.width; H = ev.xconfigure.height; paint(); }
            continue;
        }
        if (ev.type == Expose && ev.xexpose.count == 0) { paint(); continue; }
        if (ev.type == ButtonPress) {
            if (ev.xbutton.button == 4 || ev.xbutton.button == 5) { sel += ev.xbutton.button == 5 ? 3 : -3; sel = std::max(0, sel); paint(); continue; }
            for (const Hit& h : hits) {
                if (ev.xbutton.x < h.x || ev.xbutton.x >= h.x + h.w || ev.xbutton.y < h.y || ev.xbutton.y >= h.y + h.h) continue;
                if (h.kind == 2) updateAll();
                else if (h.kind == 1) { Pkg p; sel = h.idx; if (current(h.idx, p)) act(p); }
                else sel = h.idx;
                break;
            }
            paint();
            continue;
        }
        if (ev.type != KeyPress) continue;
        char text[32] = {};
        KeySym ks = 0;
        const int n = XLookupString(&ev.xkey, text, sizeof text - 1, &ks, nullptr);
        const bool ctrl = ev.xkey.state & ControlMask;
        if (ks == XK_Escape) { if (query.empty()) break; query.clear(); }
        else if (ctrl && (ks == XK_q || ks == XK_w)) break;
        else if (ctrl && (ks == XK_Return || ks == XK_KP_Enter)) { Pkg p; if (current(sel, p)) act(p); }   // teclado: o botão do selecionado
        else if (ks == XK_Return || ks == XK_KP_Enter) { search(query); sel = 0; scroll = 0; }
        else if (ks == XK_Down) ++sel;
        else if (ks == XK_Up) sel = std::max(0, sel - 1);
        else if (ks == XK_Page_Down) sel += rows();
        else if (ks == XK_Page_Up) sel = std::max(0, sel - rows());
        else if (ks == XK_BackSpace) {
            if (!query.empty()) query.pop_back();
            while (!query.empty() && ((unsigned char)query.back() & 0xc0) == 0x80) query.pop_back();
        }
        else if (!ctrl && n > 0 && (unsigned char)text[0] >= 0x20 && query.size() < 60) query += nigor_text::utf8(std::string(text, (size_t)n));
        else continue;
        paint();
    }
    XCloseDisplay(d);
    std::_Exit(0);   // fios de pesquisa ainda a correr não seguram o fecho
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1 && !std::strcmp(argv[1], "--selftest")) return selftest();
    return run(argc > 1 ? argv[1] : "");
}

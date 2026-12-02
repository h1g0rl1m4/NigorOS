// nigor-files — explorador de ficheiros do NigorOS.
//
// uso: nigor-files [PASTA]     abre a pasta (por omissão, a pasta pessoal)
//      nigor-files --selftest
//
// Separadores (Ctrl+T, Ctrl+W, Ctrl+Tab), barra lateral com as pastas do utilizador,
// lista com nome, tamanho e data, filtro ao escrever, ocultos (Ctrl+H), nova pasta
// (Ctrl+Shift+N), copiar/cortar/colar (Ctrl+C/X/V, em segundo plano), apagar para o lixo
// (Delete, via gio trash: recuperável), abrir com a aplicação por omissão (Enter, duplo clique).
// Nomes de ficheiros nunca passam por uma shell: tudo é execvp com argumentos.
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>

#include "appearance.h"
#include "display_geometry.h"
#include "ember.h"
#include "liquid.h"
#include "text.h"

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <poll.h>
#include <string>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace {

// ======================= puro (testado) =======================
struct Entry {
    std::string name;
    bool dir = false;
    long long size = 0;
    time_t mtime = 0;
};

std::string lowerAscii(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}
// Pastas primeiro, depois por nome sem distinguir maiúsculas.
void sortEntries(std::vector<Entry>& v) {
    std::sort(v.begin(), v.end(), [](const Entry& a, const Entry& b) {
        if (a.dir != b.dir) return a.dir;
        const std::string la = lowerAscii(a.name), lb = lowerAscii(b.name);
        return la != lb ? la < lb : a.name < b.name;
    });
}
std::string humanSize(long long b) {
    const char* u[] = {"B", "KB", "MB", "GB", "TB"};
    double v = (double)b;
    int i = 0;
    while (v >= 1024 && i < 4) { v /= 1024; ++i; }
    char buf[32];
    std::snprintf(buf, sizeof buf, i == 0 ? "%.0f %s" : v < 10 ? "%.1f %s" : "%.0f %s", v, u[i]);
    std::string s = buf;
    std::replace(s.begin(), s.end(), '.', ',');
    return s;
}
std::string parentOf(const std::string& p) {
    if (p == "/") return "/";
    const size_t s = p.find_last_of('/');
    return s == 0 || s == std::string::npos ? "/" : p.substr(0, s);
}
std::string join(const std::string& dir, const std::string& name) { return dir == "/" ? "/" + name : dir + "/" + name; }
// «Nova pasta», «Nova pasta (2)», ... o primeiro que não existe em `taken`.
std::string uniqueName(const std::string& base, const std::vector<std::string>& taken) {
    auto used = [&](const std::string& n) { return std::find(taken.begin(), taken.end(), n) != taken.end(); };
    if (!used(base)) return base;
    for (int i = 2;; ++i) {
        const std::string n = base + " (" + std::to_string(i) + ")";
        if (!used(n)) return n;
    }
}
// O filtro aceita o nome em qualquer posição, sem maiúsculas.
bool matches(const Entry& e, const std::string& filter) {
    return filter.empty() || lowerAscii(e.name).find(lowerAscii(filter)) != std::string::npos;
}
std::string shortPath(const std::string& p, const std::string& home) {
    if (!home.empty() && p.compare(0, home.size(), home) == 0 && (p.size() == home.size() || p[home.size()] == '/'))
        return "~" + p.substr(home.size());
    return p;
}

std::vector<Entry> listDir(const std::string& path, bool hidden, bool& ok) {
    std::vector<Entry> out;
    DIR* d = opendir(path.c_str());
    ok = d != nullptr;
    if (!d) return out;
    while (dirent* e = readdir(d)) {
        if (!std::strcmp(e->d_name, ".") || !std::strcmp(e->d_name, "..")) continue;
        if (!hidden && e->d_name[0] == '.') continue;
        Entry en;
        en.name = e->d_name;
        struct stat st{};
        if (stat(join(path, en.name).c_str(), &st) == 0) {
            en.dir = S_ISDIR(st.st_mode);
            en.size = st.st_size;
            en.mtime = st.st_mtime;
        }
        out.push_back(en);
    }
    closedir(d);
    sortEntries(out);
    return out;
}

// Processo separado, sem shell; não espera (o SIGCHLD é ignorado, sem zombies).
void spawn(const std::vector<std::string>& args) {
    if (fork() == 0) {
        setsid();
        std::vector<char*> av;
        for (const auto& a : args) av.push_back(const_cast<char*>(a.c_str()));
        av.push_back(nullptr);
        execvp(av[0], av.data());
        _exit(127);
    }
}

int selftest() {
    int fail = 0, total = 0;
    auto check = [&](bool ok, const char* what) { ++total; std::printf("%s %s\n", ok ? "PASS" : "FAIL", what); fail += !ok; };
    std::vector<Entry> v{{"b.txt", false, 1, 0}, {"Zeta", true, 0, 0}, {"a.txt", false, 1, 0}, {"alfa", true, 0, 0}};
    sortEntries(v);
    check(v[0].name == "alfa" && v[1].name == "Zeta" && v[2].name == "a.txt" && v[3].name == "b.txt", "pastas primeiro, nomes sem maiúsculas");
    check(humanSize(512) == "512 B" && humanSize(1536) == "1,5 KB" && humanSize(50LL << 20) == "50 MB", "tamanhos legíveis");
    check(parentOf("/home/u/x") == "/home/u" && parentOf("/home") == "/" && parentOf("/") == "/", "pasta acima");
    check(join("/", "etc") == "/etc" && join("/a", "b") == "/a/b", "juntar caminhos");
    check(uniqueName("Nova pasta", {"Nova pasta", "Nova pasta (2)"}) == "Nova pasta (3)" && uniqueName("x", {}) == "x", "nomes únicos");
    check(matches({"Relatório.PDF", false, 0, 0}, "pdf") && !matches({"a", false, 0, 0}, "b"), "filtro sem maiúsculas");
    check(shortPath("/home/u/Docs", "/home/u") == "~/Docs" && shortPath("/home/uu", "/home/u") == "/home/uu", "caminho curto");
    char tmpl[] = "/tmp/nigor-files-XXXXXX";
    bool ok = false;
    if (mkdtemp(tmpl)) {
        const std::string t = tmpl;
        mkdir((t + "/pasta").c_str(), 0700);
        if (FILE* f = std::fopen((t + "/.oculto").c_str(), "w")) std::fclose(f);
        if (FILE* f = std::fopen((t + "/a.txt").c_str(), "w")) { std::fputs("abc", f); std::fclose(f); }
        const auto l = listDir(t, false, ok);
        const auto h = listDir(t, true, ok);
        check(ok && l.size() == 2 && l[0].dir && l[1].size == 3 && h.size() == 3, "listar: ocultos só a pedido, tamanhos lidos");
        unlink((t + "/.oculto").c_str()); unlink((t + "/a.txt").c_str()); rmdir((t + "/pasta").c_str()); rmdir(t.c_str());
    }
    listDir("/nao/existe", false, ok);
    check(!ok, "pasta inexistente assinalada");
    std::printf("SUMMARY %d PASS %d FAIL\n", total - fail, fail);
    return fail != 0;
}

// ======================= janela =======================
struct Tab {
    std::string path;
    std::vector<std::string> back, fwd;
    std::vector<Entry> all, shown;
    std::string filter;
    int sel = 0, scroll = 0;
    bool ok = true;
};

struct Place { const char* label; std::string path; };

std::string xdgDir(const std::string& home, const char* key, const char* fallback) {
    std::string conf = home + "/.config/user-dirs.dirs";
    if (const char* x = std::getenv("XDG_CONFIG_HOME"); x && *x == '/') conf = std::string(x) + "/user-dirs.dirs";
    if (FILE* f = std::fopen(conf.c_str(), "r")) {
        char line[1024];
        const std::string want = std::string("XDG_") + key + "_DIR=\"";
        while (std::fgets(line, sizeof line, f)) {
            std::string s(line);
            if (s.compare(0, want.size(), want)) continue;
            s = s.substr(want.size());
            s = s.substr(0, s.find('"'));
            if (s.compare(0, 5, "$HOME") == 0) s = home + s.substr(5);
            std::fclose(f);
            return s;
        }
        std::fclose(f);
    }
    return home + "/" + fallback;
}

int run(const std::string& start) {
    Display* d = XOpenDisplay(nullptr);
    if (!d) return 1;
    signal(SIGCHLD, SIG_IGN);
    const char* h = std::getenv("HOME");
    const std::string home = h && *h == '/' ? h : "/";
    using namespace nigor_appearance;
    const Tokens& t = tokens(light());
    auto col = [&](const char* hex) { return ember::color(d, hex); };
    const std::string fs = setting("appearance", "font_size");
    const int px = std::clamp(fs.empty() ? 13 : std::atoi(fs.c_str()), 10, 20);
    nigor_text::Font body = nigor_text::open(d, px), small = nigor_text::open(d, std::max(10, px - 2)),
                     bold = nigor_text::open(d, px, true);
    if (!body || !small || !bold) return 1;

    const std::vector<Place> places{{"Pasta pessoal", home},
                                    {"Ambiente de trabalho", xdgDir(home, "DESKTOP", "Desktop")},
                                    {"Documentos", xdgDir(home, "DOCUMENTS", "Documents")},
                                    {"Transferências", xdgDir(home, "DOWNLOAD", "Downloads")},
                                    {"Imagens", xdgDir(home, "PICTURES", "Pictures")},
                                    {"Música", xdgDir(home, "MUSIC", "Music")},
                                    {"Vídeos", xdgDir(home, "VIDEOS", "Videos")},
                                    {"Lixo", home + "/.local/share/Trash/files"},
                                    {"Sistema", "/"}};

    std::vector<Tab> tabs(1);
    int cur = 0;
    bool hidden = false;
    std::vector<std::string> clip;   // caminhos copiados/cortados
    bool clipCut = false;
    std::string status;

    auto refilter = [&](Tab& tb) {
        tb.shown.clear();
        for (const auto& e : tb.all) if (matches(e, tb.filter)) tb.shown.push_back(e);
        tb.sel = std::clamp(tb.sel, 0, std::max(0, (int)tb.shown.size() - 1));
    };
    auto reload = [&](Tab& tb) { tb.all = listDir(tb.path, hidden, tb.ok); refilter(tb); };
    auto go = [&](Tab& tb, const std::string& p, bool record = true) {
        if (record && !tb.path.empty() && tb.path != p) { tb.back.push_back(tb.path); tb.fwd.clear(); }
        tb.path = p; tb.filter.clear(); tb.sel = 0; tb.scroll = 0;
        reload(tb);
        status.clear();
    };
    {
        struct stat st{};
        go(tabs[0], !start.empty() && stat(start.c_str(), &st) == 0 && S_ISDIR(st.st_mode) ? start : home, false);
    }

    const auto mon = nigor_display::primary(d);
    int W = std::min(1000, mon.w - 80), H = std::min(640, mon.h - 120);
    XSetWindowAttributes a{};
    a.background_pixel = col(t.surface);
    a.event_mask = ExposureMask | KeyPressMask | ButtonPressMask | StructureNotifyMask;
    const Window win = XCreateWindow(d, DefaultRootWindow(d), mon.x + (mon.w - W) / 2, mon.y + (mon.h - H) / 2, W, H, 0,
                                     CopyFromParent, InputOutput, CopyFromParent, CWBackPixel | CWEventMask, &a);
    XStoreName(d, win, "Ficheiros");
    const Atom utf8 = XInternAtom(d, "UTF8_STRING", False);
    XChangeProperty(d, win, XInternAtom(d, "_NET_WM_NAME", False), utf8, 8, PropModeReplace, (const unsigned char*)"Ficheiros", 9);
    XClassHint ch{const_cast<char*>("nigor-files"), const_cast<char*>("Nigor-files")};
    XSetClassHint(d, win, &ch);
    Atom del = XInternAtom(d, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(d, win, &del, 1);
    XMapWindow(d, win);
    const GC gc = XCreateGC(d, win, 0, nullptr);
    nigor_appearance::subscribe(d);

    const int rowH = body.height() + 2 * s2, tabH = small.height() + 2 * s2, toolH = body.height() + 2 * s2 + 2 * s2;
    const int sideW = std::max(180, nigor_text::width(d, body, "Ambiente de trabalho") + 16 + s1 + s2 + 2 * s3);
    auto listTop = [&] { return tabH + toolH + rowH; };   // separadores, ferramentas, cabeçalho
    auto visibleRows = [&] { return std::max(1, (H - listTop() - small.height() - 2 * s2) / rowH); };
    auto ensureVisible = [&](Tab& tb) {
        const int vr = visibleRows();
        if (tb.sel < tb.scroll) tb.scroll = tb.sel;
        if (tb.sel >= tb.scroll + vr) tb.scroll = tb.sel - vr + 1;
        tb.scroll = std::clamp(tb.scroll, 0, std::max(0, (int)tb.shown.size() - vr));
    };
    // Áreas clicáveis, refeitas a cada desenho.
    struct Hit { int x, y, w, h, kind, idx; };   // kind: 0 separador, 1 fechar sep., 2 novo sep., 3 voltar, 4 avançar, 5 acima, 6 lugar, 7 linha
    std::vector<Hit> hits;

    nigor_liquid::WindowGlass glass;   // o vidro do menu Iniciar sobre o papel de parede
    auto paint = [&] {
        Tab& tb = tabs[(size_t)cur];
        hits.clear();
        const Pixmap buf = XCreatePixmap(d, win, (unsigned)W, (unsigned)H, (unsigned)DefaultDepth(d, DefaultScreen(d)));
        // Com vidro a janela é toda vidro: separadores e barra lateral não têm fundo próprio.
        const bool glassy = glass.paint(d, buf, gc, W, H);
        if (!glassy) {
            XSetForeground(d, gc, col(t.surface));
            XFillRectangle(d, buf, gc, 0, 0, (unsigned)W, (unsigned)H);
            XSetForeground(d, gc, col(t.bg));
            XFillRectangle(d, buf, gc, 0, 0, (unsigned)W, (unsigned)tabH);
        }
        int x = s2;
        for (int i = 0; i < (int)tabs.size(); ++i) {
            std::string name = tabs[(size_t)i].path == "/" ? "/" : tabs[(size_t)i].path.substr(tabs[(size_t)i].path.find_last_of('/') + 1);
            if (tabs[(size_t)i].path == home) name = "Pasta pessoal";
            const int tw = std::min(200, nigor_text::width(d, small, name) + 2 * s3 + 14);
            if (i == cur) ember::rounded(d, buf, gc, x, s1, tw, tabH - s1, r1, col(glassy ? t.raised : t.surface));
            XSetForeground(d, gc, col(i == cur ? t.text : t.textDim));
            nigor_text::draw(d, buf, gc, small, x + s3, nigor_text::baseline(0, tabH, small) + s1 / 2,
                             nigor_text::fit(d, small, name, tw - 2 * s3 - 14));
            if (tabs.size() > 1) {   // ×
                const int cx = x + tw - s2 - 8, cy = tabH / 2 - 3;
                XDrawLine(d, buf, gc, cx, cy, cx + 6, cy + 6);
                XDrawLine(d, buf, gc, cx + 6, cy, cx, cy + 6);
                hits.push_back({cx - 4, 0, 14, tabH, 1, i});
            }
            hits.push_back({x, 0, tw, tabH, 0, i});
            x += tw + s1;
        }
        XSetForeground(d, gc, col(glass.dim(t.textDim)));   // + novo separador
        XDrawLine(d, buf, gc, x + s2, tabH / 2, x + s2 + 10, tabH / 2);
        XDrawLine(d, buf, gc, x + s2 + 5, tabH / 2 - 5, x + s2 + 5, tabH / 2 + 5);
        hits.push_back({x, 0, 26, tabH, 2, 0});

        // ferramentas: ← → ↑ e o caminho
        const int ty = tabH + s2, bh = toolH - 2 * s2;
        // Setas desenhadas (as fontes do sistema nem sempre têm ← → ↑). dir: 0 esq., 1 dir., 2 cima.
        auto button = [&](int bx, int kind, bool enabled, int dir) {
            ember::rounded(d, buf, gc, bx, ty, bh, bh, r1, col(t.raised));
            XSetForeground(d, gc, col(enabled ? t.text : t.outline));
            XSetLineAttributes(d, gc, 2, LineSolid, CapRound, JoinRound);
            const int cx = bx + bh / 2, cy = ty + bh / 2, k = std::max(4, bh / 5);
            if (dir == 2) { XDrawLine(d, buf, gc, cx, cy - k, cx, cy + k); XDrawLine(d, buf, gc, cx - k, cy, cx, cy - k); XDrawLine(d, buf, gc, cx + k, cy, cx, cy - k); }
            else {
                const int sgn = dir == 0 ? -1 : 1;
                XDrawLine(d, buf, gc, cx - k, cy, cx + k, cy);
                XDrawLine(d, buf, gc, cx + sgn * k, cy, cx, cy - k);
                XDrawLine(d, buf, gc, cx + sgn * k, cy, cx, cy + k);
            }
            XSetLineAttributes(d, gc, 0, LineSolid, CapButt, JoinMiter);
            hits.push_back({bx, ty, bh, bh, kind, 0});
        };
        button(s3, 3, !tb.back.empty(), 0);
        button(s3 + bh + s1, 4, !tb.fwd.empty(), 1);
        button(s3 + 2 * (bh + s1), 5, tb.path != "/", 2);
        const int fx = s3 + 3 * (bh + s1) + s2, fw = W - fx - s3;
        ember::rounded(d, buf, gc, fx, ty, fw, bh, r1, col(t.sunken));
        XSetForeground(d, gc, col(t.text));
        std::string where = shortPath(tb.path, home);
        if (!tb.filter.empty()) where += "   •   filtro: " + tb.filter;
        nigor_text::draw(d, buf, gc, body, fx + s3, nigor_text::baseline(ty, bh, body), nigor_text::fit(d, body, where, fw - 2 * s3));
        if (!tb.filter.empty()) {
            XSetForeground(d, gc, col(t.accent));
            XFillRectangle(d, buf, gc, fx + s2, ty + bh - 2, (unsigned)(fw - 2 * s2), 2);
        }

        // barra lateral
        const int sy0 = tabH + toolH;
        if (!glassy) {
            XSetForeground(d, gc, col(t.bg));
            XFillRectangle(d, buf, gc, 0, sy0, (unsigned)sideW, (unsigned)(H - sy0));
        } else {
            XSetForeground(d, gc, col(t.outline));
            XDrawLine(d, buf, gc, sideW - 1, sy0 + s2, sideW - 1, H - s2);
        }
        for (int i = 0; i < (int)places.size(); ++i) {
            const int y = sy0 + s2 + i * rowH;
            const bool here = tb.path == places[(size_t)i].path;
            if (here) {
                ember::rounded(d, buf, gc, s2, y, sideW - 2 * s2, rowH, r1, col(t.raised));
                XSetForeground(d, gc, col(t.accent));
                XFillRectangle(d, buf, gc, s2, y + s2, 3, (unsigned)(rowH - 2 * s2));
            }
            ember::icon(d, buf, gc, i == (int)places.size() - 1 ? 6 : 2, s3 + s1, y + (rowH - 16) / 2, col(here ? t.accent : t.textDim));
            XSetForeground(d, gc, col(here ? t.text : t.textDim));
            nigor_text::draw(d, buf, gc, body, s3 + s1 + 16 + s2, nigor_text::baseline(y, rowH, body), places[(size_t)i].label);
            hits.push_back({0, y, sideW, rowH, 6, i});
        }

        // cabeçalho e lista
        const int lx = sideW, lw = W - sideW, dateW = nigor_text::width(d, small, "00/00/0000 00:00") + 2 * s3,
                  sizeW = nigor_text::width(d, small, "000,0 MB") + 2 * s3;
        const int hy = sy0;
        XSetForeground(d, gc, col(glass.dim(t.textDim)));
        nigor_text::draw(d, buf, gc, small, lx + s3 + 16 + s2, nigor_text::baseline(hy, rowH, small), "Nome");
        nigor_text::draw(d, buf, gc, small, W - dateW - sizeW, nigor_text::baseline(hy, rowH, small), "Tamanho");
        nigor_text::draw(d, buf, gc, small, W - dateW, nigor_text::baseline(hy, rowH, small), "Modificado");
        XSetForeground(d, gc, col(t.outline));
        XDrawLine(d, buf, gc, lx + s2, hy + rowH - 1, W - s2, hy + rowH - 1);
        ensureVisible(tb);
        const int vr = visibleRows();
        if (!tb.ok || tb.shown.empty()) {
            XSetForeground(d, gc, col(glass.dim(t.textDim)));
            const char* msg = !tb.ok ? "Sem acesso a esta pasta" : !tb.filter.empty() ? "Nada corresponde ao filtro" : "Pasta vazia";
            nigor_text::draw(d, buf, gc, body, lx + s4, listTop() + s4 + body.ascent, msg);
        }
        for (int r = 0; r < vr && tb.scroll + r < (int)tb.shown.size(); ++r) {
            const int i = tb.scroll + r, y = listTop() + r * rowH;
            const Entry& e = tb.shown[(size_t)i];
            if (i == tb.sel) {
                ember::rounded(d, buf, gc, lx + s1, y, lw - 2 * s1, rowH, r1, col(t.raised));
                XSetForeground(d, gc, col(t.accent));
                XFillRectangle(d, buf, gc, lx + s1, y + s2, 3, (unsigned)(rowH - 2 * s2));
            }
            const bool cut = clipCut && std::find(clip.begin(), clip.end(), join(tb.path, e.name)) != clip.end();
            ember::icon(d, buf, gc, e.dir ? 2 : 3, lx + s3, y + (rowH - 16) / 2, col(e.dir ? t.accent : t.textDim));
            XSetForeground(d, gc, col(cut ? t.textDim : t.text));
            nigor_text::draw(d, buf, gc, body, lx + s3 + 16 + s2, nigor_text::baseline(y, rowH, body),
                             nigor_text::fit(d, body, e.name, lw - dateW - sizeW - 16 - 3 * s3));
            XSetForeground(d, gc, col(glass.dim(t.textDim)));
            if (!e.dir) nigor_text::draw(d, buf, gc, small, W - dateW - sizeW, nigor_text::baseline(y, rowH, small), humanSize(e.size));
            char when[32] = "";
            if (e.mtime) std::strftime(when, sizeof when, "%d/%m/%Y %H:%M", std::localtime(&e.mtime));
            nigor_text::draw(d, buf, gc, small, W - dateW, nigor_text::baseline(y, rowH, small), when);
            hits.push_back({lx, y, lw, rowH, 7, i});
        }
        // rodapé
        const int fy = H - small.height() - 2 * s2;
        XSetForeground(d, gc, col(t.outline));
        XDrawLine(d, buf, gc, lx, fy, W, fy);
        XSetForeground(d, gc, col(glass.dim(t.textDim)));
        std::string foot = std::to_string(tb.shown.size()) + (tb.shown.size() == 1 ? " item" : " itens");
        if (hidden) foot += " · ocultos visíveis";
        if (!clip.empty()) foot += " · " + std::to_string(clip.size()) + (clipCut ? " para mover" : " para copiar");
        if (!status.empty()) foot += " · " + status;
        nigor_text::draw(d, buf, gc, small, lx + s3, fy + s2 + small.ascent, foot);
        XCopyArea(d, buf, win, gc, 0, 0, (unsigned)W, (unsigned)H, 0, 0);
        XFreePixmap(d, buf);
    };

    auto openEntry = [&](Tab& tb, int i) {
        if (i < 0 || i >= (int)tb.shown.size()) return;
        const Entry& e = tb.shown[(size_t)i];
        const std::string p = join(tb.path, e.name);
        if (e.dir) go(tb, p);
        else { spawn({"xdg-open", p}); status = "a abrir " + e.name; }
    };
    auto selectedPath = [&](Tab& tb) { return tb.shown.empty() ? std::string() : join(tb.path, tb.shown[(size_t)tb.sel].name); };
    // Copiar/mover em segundo plano (cp/mv sem shell); a lista recarrega depois.
    pid_t busy = 0;
    auto paste = [&](Tab& tb) {
        if (clip.empty() || busy) return;
        std::vector<std::string> args{clipCut ? "mv" : "cp", "-n"};
        if (!clipCut) args.push_back("-r");
        args.push_back("--");
        for (const auto& c : clip) args.push_back(c);
        args.push_back(tb.path);
        signal(SIGCHLD, SIG_DFL);
        busy = fork();
        if (busy == 0) {
            std::vector<char*> av;
            for (auto& s : args) av.push_back(const_cast<char*>(s.c_str()));
            av.push_back(nullptr);
            execvp(av[0], av.data());
            _exit(127);
        }
        status = clipCut ? "a mover..." : "a copiar...";
        if (clipCut) clip.clear();
    };

    for (;;) {
        // Operação em curso: espera sem bloquear e recarrega quando acabar.
        if (busy > 0) {
            int st = 0;
            if (waitpid(busy, &st, WNOHANG) == busy) {
                status = WIFEXITED(st) && WEXITSTATUS(st) == 0 ? "concluído" : "falhou (veja permissões e espaço livre)";
                busy = 0;
                signal(SIGCHLD, SIG_IGN);
                for (auto& tb : tabs) reload(tb);
                paint();
            }
            if (!XPending(d)) { usleep(100000); continue; }
        }
        if (glass.wait() >= 0 && !XPending(d)) {   // vidro por refazer: espera só até lá
            pollfd pf{ConnectionNumber(d), POLLIN, 0};
            poll(&pf, 1, glass.wait());
            if (glass.due(d, win)) paint();
            if (!XPending(d)) continue;
        }
        XEvent ev;
        XNextEvent(d, &ev);
        Tab& tb = tabs[(size_t)cur];
        if (nigor_appearance::changed(d, ev)) { paint(); continue; }
        if (ev.type == ClientMessage && (Atom)ev.xclient.data.l[0] == del) break;
        if (ev.type == ConfigureNotify) {
            glass.moved();
            if (ev.xconfigure.width != W || ev.xconfigure.height != H) { W = ev.xconfigure.width; H = ev.xconfigure.height; paint(); }
            continue;
        }
        if (ev.type == Expose && ev.xexpose.count == 0) { paint(); continue; }
        if (ev.type == ButtonPress) {
            const int bx = ev.xbutton.x, by = ev.xbutton.y;
            if (ev.xbutton.button == 4 || ev.xbutton.button == 5) {
                tb.scroll = std::max(0, tb.scroll + (ev.xbutton.button == 5 ? 3 : -3));
                tb.scroll = std::min(tb.scroll, std::max(0, (int)tb.shown.size() - visibleRows()));
                tb.sel = std::clamp(tb.sel, tb.scroll, std::max(tb.scroll, tb.scroll + visibleRows() - 1));
                paint();
                continue;
            }
            if (ev.xbutton.button == 8 && !tb.back.empty()) { tb.fwd.push_back(tb.path); const std::string p = tb.back.back(); tb.back.pop_back(); go(tb, p, false); paint(); continue; }
            static Time lastClick = 0;
            static int lastIdx = -1;
            for (const Hit& ht : hits) {
                if (bx < ht.x || bx >= ht.x + ht.w || by < ht.y || by >= ht.y + ht.h) continue;
                switch (ht.kind) {
                    case 0: cur = ht.idx; break;
                    case 1: tabs.erase(tabs.begin() + ht.idx); cur = std::min(cur, (int)tabs.size() - 1); break;
                    case 2: { const std::string p = tb.path; tabs.push_back({}); go(tabs.back(), p, false); cur = (int)tabs.size() - 1; break; }
                    case 3: if (!tb.back.empty()) { tb.fwd.push_back(tb.path); const std::string p = tb.back.back(); tb.back.pop_back(); go(tb, p, false); } break;
                    case 4: if (!tb.fwd.empty()) { tb.back.push_back(tb.path); const std::string p = tb.fwd.back(); tb.fwd.pop_back(); go(tb, p, false); } break;
                    case 5: go(tb, parentOf(tb.path)); break;
                    case 6: mkdir(places[(size_t)ht.idx].path.c_str(), 0755); go(tb, places[(size_t)ht.idx].path); break;
                    case 7:
                        if (ht.idx == lastIdx && ev.xbutton.time - lastClick < 400) openEntry(tb, ht.idx);
                        else tb.sel = ht.idx;
                        lastIdx = ht.idx;
                        lastClick = ev.xbutton.time;
                        break;
                }
                break;
            }
            paint();
            continue;
        }
        if (ev.type != KeyPress) continue;
        char text[32] = {};
        KeySym ks = 0;
        const int n = XLookupString(&ev.xkey, text, sizeof text - 1, &ks, nullptr);
        const bool ctrl = ev.xkey.state & ControlMask, shift = ev.xkey.state & ShiftMask, alt = ev.xkey.state & Mod1Mask;
        const int last = (int)tb.shown.size() - 1;
        if (ctrl && (ks == XK_t || ks == XK_T)) { const std::string p = tb.path; tabs.push_back({}); go(tabs.back(), p, false); cur = (int)tabs.size() - 1; }
        else if (ctrl && (ks == XK_w || ks == XK_W)) { if (tabs.size() == 1) break; tabs.erase(tabs.begin() + cur); cur = std::min(cur, (int)tabs.size() - 1); }
        else if (ctrl && (ks == XK_Tab || ks == XK_ISO_Left_Tab)) cur = (cur + (shift ? (int)tabs.size() - 1 : 1)) % (int)tabs.size();
        else if (ctrl && (ks == XK_h || ks == XK_H)) { hidden = !hidden; for (auto& x : tabs) reload(x); }
        else if (ctrl && shift && (ks == XK_n || ks == XK_N)) {
            std::vector<std::string> taken;
            for (const auto& e : tb.all) taken.push_back(e.name);
            const std::string nm = uniqueName("Nova pasta", taken);
            status = mkdir(join(tb.path, nm).c_str(), 0755) == 0 ? "criada «" + nm + "»" : std::string("não foi possível criar: ") + std::strerror(errno);
            reload(tb);
            for (int i = 0; i < (int)tb.shown.size(); ++i) if (tb.shown[(size_t)i].name == nm) tb.sel = i;
        }
        else if (ctrl && (ks == XK_c || ks == XK_C || ks == XK_x || ks == XK_X)) {
            const std::string p = selectedPath(tb);
            if (!p.empty()) { clip = {p}; clipCut = ks == XK_x || ks == XK_X; }
        }
        else if (ctrl && (ks == XK_v || ks == XK_V)) paste(tb);
        else if (ctrl && (ks == XK_q || ks == XK_Q)) break;
        else if (ks == XK_Delete) {
            const std::string p = selectedPath(tb);
            if (!p.empty()) {
                // gio trash: vai para o Lixo (recuperável), nunca apaga de vez.
                pid_t pid = fork();
                if (pid == 0) { execlp("gio", "gio", "trash", "--", p.c_str(), (char*)nullptr); _exit(127); }
                int st = 0;
                signal(SIGCHLD, SIG_DFL);
                waitpid(pid, &st, 0);
                signal(SIGCHLD, SIG_IGN);
                status = WIFEXITED(st) && WEXITSTATUS(st) == 0 ? "enviado para o Lixo" : "não foi possível enviar para o Lixo";
                reload(tb);
            }
        }
        else if (ks == XK_Return || ks == XK_KP_Enter) openEntry(tb, tb.sel);
        else if (ks == XK_Down) tb.sel = std::min(last, tb.sel + 1);
        else if (ks == XK_Up) tb.sel = std::max(0, tb.sel - 1);
        else if (ks == XK_Page_Down) tb.sel = std::min(last, tb.sel + visibleRows());
        else if (ks == XK_Page_Up) tb.sel = std::max(0, tb.sel - visibleRows());
        else if (ks == XK_Home) tb.sel = 0;
        else if (ks == XK_End) tb.sel = std::max(0, last);
        else if ((alt && ks == XK_Left)) { if (!tb.back.empty()) { tb.fwd.push_back(tb.path); const std::string p = tb.back.back(); tb.back.pop_back(); go(tb, p, false); } }
        else if ((alt && ks == XK_Right)) { if (!tb.fwd.empty()) { tb.back.push_back(tb.path); const std::string p = tb.fwd.back(); tb.fwd.pop_back(); go(tb, p, false); } }
        else if ((alt && ks == XK_Up)) go(tb, parentOf(tb.path));
        else if (ks == XK_BackSpace) {
            if (!tb.filter.empty()) { tb.filter.pop_back(); while (!tb.filter.empty() && ((unsigned char)tb.filter.back() & 0xc0) == 0x80) tb.filter.pop_back(); refilter(tb); }
            else go(tb, parentOf(tb.path));
        }
        else if (ks == XK_Escape) { if (!tb.filter.empty()) { tb.filter.clear(); refilter(tb); } else if (!clip.empty()) clip.clear(); }
        else if (!ctrl && !alt && n > 0 && (unsigned char)text[0] >= 0x20 && tb.filter.size() < 80) {
            tb.filter += nigor_text::utf8(std::string(text, (size_t)n));
            tb.sel = 0;
            refilter(tb);
        }
        else continue;
        ensureVisible(tabs[(size_t)cur]);
        paint();
    }
    XCloseDisplay(d);
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1 && !std::strcmp(argv[1], "--selftest")) return selftest();
    return run(argc > 1 ? argv[1] : "");
}

// nigor-widgets — widgets do ambiente de trabalho do NigorOS: relógio, data, CPU, memória,
// disco e bateria, num cartão no canto superior direito do ecrã principal.
//
// Fica por cima da imagem de fundo e por baixo das janelas (logo acima do nigor-desktop).
// Desliga-se em Definições › Área de trabalho › «Widgets» ([desktop] widgets=false).
//
// uso: nigor-widgets | --selftest
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/Xft/Xft.h>
#include <sys/statvfs.h>

#include "appearance.h"
#include "display_geometry.h"
#include "ember.h"
#include "liquid.h"
#include "text.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fstream>
#include <poll.h>
#include <chrono>
#include <string>

namespace {

// Percentagem de CPU entre duas leituras de /proc/stat (pura, testada).
struct CpuTimes { unsigned long long all = 0, idle = 0; };
CpuTimes parseCpu(const std::string& line) {
    CpuTimes c;
    unsigned long long v[8] = {0};
    if (std::sscanf(line.c_str(), "cpu %llu %llu %llu %llu %llu %llu %llu %llu", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]) < 4)
        return c;
    for (auto x : v) c.all += x;
    c.idle = v[3] + v[4];
    return c;
}
int cpuPercent(CpuTimes a, CpuTimes b) {
    if (b.all <= a.all) return 0;
    return std::clamp(int(100.0 * (1.0 - double(b.idle - a.idle) / double(b.all - a.all)) + 0.5), 0, 100);
}
bool enabled() { return nigor_appearance::setting("desktop", "widgets") != "false"; }
// Bateria: a primeira /sys/class/power_supply/BAT*; -1 se não houver.
int battery(bool& charging) {
    charging = false;
    DIR* d = opendir("/sys/class/power_supply");
    if (!d) return -1;
    int pct = -1;
    while (dirent* e = readdir(d)) {
        if (std::strncmp(e->d_name, "BAT", 3)) continue;
        const std::string base = std::string("/sys/class/power_supply/") + e->d_name;
        std::ifstream cap(base + "/capacity"), st(base + "/status");
        std::string s;
        if (cap >> pct) { st >> s; charging = s == "Charging" || s == "Full"; break; }
    }
    closedir(d);
    return pct;
}

int selftest() {
    int fail = 0, total = 0;
    auto check = [&](bool ok, const char* what) { ++total; std::printf("%s %s\n", ok ? "PASS" : "FAIL", what); fail += !ok; };
    const auto a = parseCpu("cpu 100 0 100 800 0 0 0 0"), b = parseCpu("cpu 150 0 150 900 0 0 0 0");
    check(a.all == 1000 && a.idle == 800, "lê /proc/stat");
    check(cpuPercent(a, b) == 50, "CPU entre duas leituras");
    check(cpuPercent(b, a) == 0 && parseCpu("lixo").all == 0, "leituras inválidas não rebentam");
    std::printf("SUMMARY %d PASS %d FAIL\n", total - fail, fail);
    return fail != 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1 && !std::strcmp(argv[1], "--selftest")) return selftest();
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) return 1;
    const Window root = DefaultRootWindow(dpy);
    const Atom owner = XInternAtom(dpy, "_NIGOR_WIDGETS", False);
    if (XGetSelectionOwner(dpy, owner) != None) return 0;
    using namespace nigor_appearance;
    const Tokens* t = &tokens(light());
    const std::string fs = setting("appearance", "font_size");
    const int px = std::clamp(fs.empty() ? 13 : std::atoi(fs.c_str()), 10, 20);
    nigor_text::Font font = nigor_text::open(dpy, px), small = nigor_text::open(dpy, std::max(10, px - 2)), big;
    big.xft = XftFontOpenName(dpy, DefaultScreen(dpy), "sans:pixelsize=64:weight=200");
    if (big.xft) { big.ascent = big.xft->ascent; big.descent = big.xft->descent; } else big = nigor_text::open(dpy, 20, true);
    const int W = 300, rowH = small.height() + s1 + 6 + s3;
    int H = s4 + big.height() + font.height() + s4 + 4 * rowH + s2;

    XSetWindowAttributes a{};
    a.override_redirect = True;
    a.event_mask = ExposureMask;
    const Window win = XCreateWindow(dpy, root, 0, 0, W, H, 0, CopyFromParent, InputOutput, CopyFromParent, CWOverrideRedirect | CWEventMask, &a);
    XStoreName(dpy, win, "NigorOS - widgets");
    XClassHint hint{const_cast<char*>("nigor-widgets"), const_cast<char*>("NigorWidgets")};
    XSetClassHint(dpy, win, &hint);
    XSetSelectionOwner(dpy, owner, win, CurrentTime);
    subscribe(dpy);
    const GC gc = XCreateGC(dpy, win, 0, nullptr);

    // Logo acima do ambiente de trabalho (nigor-desktop), por baixo de todas as janelas.
    auto restack = [&] {
        Window r, p, *kids = nullptr; unsigned n = 0;
        Window desktop = None;
        if (XQueryTree(dpy, root, &r, &p, &kids, &n)) {
            for (unsigned i = 0; i < n && !desktop; ++i) {
                XClassHint h{};
                if (XGetClassHint(dpy, kids[i], &h)) {
                    if (h.res_name && !std::strcmp(h.res_name, "nigor-desktop")) desktop = kids[i];
                    if (h.res_name) XFree(h.res_name);
                    if (h.res_class) XFree(h.res_class);
                }
            }
            if (kids) XFree(kids);
        }
        if (desktop) { XWindowChanges c{}; c.sibling = desktop; c.stack_mode = Above; XConfigureWindow(dpy, win, CWSibling | CWStackMode, &c); }
        else XLowerWindow(dpy, win);
    };
    nigor_liquid::Panel glass;   // o vidro do menu Iniciar
    auto place = [&] {
        auto m = nigor_display::primary(dpy);
        // A barra em cima empurra o cartão para baixo dela.
        const bool barTop = setting("taskbar", "position") == "top";
        XMoveWindow(dpy, win, m.x + m.w - W - s5, m.y + s5 + (barTop ? 48 : 0));
        // Fica sobre o ambiente de trabalho: o vidro lê o papel de parede.
        glass.open(dpy, DefaultScreen(dpy), m.x + m.w - W - s5, m.y + s5 + (barTop ? 48 : 0), W, H, r2, true);
    };
    std::ifstream stat0("/proc/stat");
    std::string line;
    std::getline(stat0, line);
    CpuTimes last = parseCpu(line);
    int cpu = 0;
    bool shown = false;
    auto paint = [&] {
        if (!shown) return;
        const Pixmap buf = XCreatePixmap(dpy, win, W, H, DefaultDepth(dpy, DefaultScreen(dpy)));
        auto fill = [&](int x, int y, int w, int h, const char* c, int r = 0) { ember::rounded(dpy, buf, gc, x, y, w, h, r, ember::color(dpy, c)); };
        auto txt = [&](int x, int top, const nigor_text::Font& f, const char* c, const std::string& v) {
            XSetForeground(dpy, gc, ember::color(dpy, c));
            nigor_text::draw(dpy, buf, gc, f, x, top + f.ascent, v);
        };
        if (!glass.paint(dpy, buf, gc)) {
            fill(0, 0, W, H, t->bg);
            fill(0, 0, W, H, t->outline, r2);
            fill(1, 1, W - 2, H - 2, t->surface, r2 - 1);
        }
        fill(r2, 1, W - 2 * r2, 1, t->sheen);
        const time_t now = time(nullptr);
        std::tm lt{};
        localtime_r(&now, &lt);
        char hm[8];
        std::strftime(hm, sizeof hm, "%H:%M", &lt);
        static const char* dias[] = {"domingo", "segunda-feira", "terça-feira", "quarta-feira", "quinta-feira", "sexta-feira", "sábado"};
        static const char* meses[] = {"janeiro", "fevereiro", "março", "abril", "maio", "junho", "julho", "agosto", "setembro", "outubro", "novembro", "dezembro"};
        char date[64];
        std::snprintf(date, sizeof date, "%s, %d de %s", dias[lt.tm_wday], lt.tm_mday, meses[lt.tm_mon]);
        int y = s3;
        txt(s4, y, big, t->text, hm);
        y += big.height();
        txt(s4, y, font, glass.on ? glass.g.dim.c_str() : t->textDim, date);
        y += font.height() + s4;
        auto bar = [&](const std::string& name, int pct, const std::string& detail) {
            txt(s4, y, small, t->text, name);
            txt(W - s4 - nigor_text::width(dpy, small, detail), y, small, glass.on ? glass.g.dim.c_str() : t->textDim, detail);
            y += small.height() + s1;
            fill(s4, y, W - 2 * s4, 6, t->sunken, 3);
            if (pct > 0) fill(s4, y, std::max(6, (W - 2 * s4) * std::min(pct, 100) / 100), 6, pct >= 90 ? t->warn : t->accent, 3);
            y += 6 + s3;
        };
        bar("CPU", cpu, std::to_string(cpu) + " %");
        long total = 0, avail = 0;
        std::ifstream mi("/proc/meminfo");
        std::string k, unit; long v;
        while (mi >> k >> v >> unit) { if (k == "MemTotal:") total = v; if (k == "MemAvailable:") avail = v; }
        char mem[48];
        std::snprintf(mem, sizeof mem, "%.1f de %.1f GB", (total - avail) / 1048576.0, total / 1048576.0);
        bar("Memória", total ? int(100 * (total - avail) / total) : 0, mem);
        struct statvfs d{};
        if (statvfs("/", &d) == 0 && d.f_blocks) {
            const double gb = 1024.0 * 1024 * 1024;
            char disk[48];
            std::snprintf(disk, sizeof disk, "%.0f GB livres", d.f_bavail * double(d.f_frsize) / gb);
            bar("Disco", int(100 - 100.0 * d.f_bavail / d.f_blocks), disk);
        }
        bool charging = false;
        const int bat = battery(charging);
        if (bat >= 0) bar("Bateria", bat, std::to_string(bat) + " %" + (charging ? " · a carregar" : ""));
        const int want = y + s1;
        if (want != H) { H = want; XResizeWindow(dpy, win, W, H); }
        XCopyArea(dpy, buf, win, gc, 0, 0, W, std::min(H, want), 0, 0);
        XFreePixmap(dpy, buf);
        XFlush(dpy);
    };
    auto sync = [&] {
        const bool want = enabled();
        if (want && !shown) { place(); XMapWindow(dpy, win); restack(); shown = true; paint(); }
        else if (!want && shown) { XUnmapWindow(dpy, win); shown = false; }
        XFlush(dpy);
    };
    sync();
    auto proxima = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    for (;;) {
        while (XPending(dpy)) {
            XEvent e;
            XNextEvent(dpy, &e);
            if (e.type == Expose && e.xexpose.count == 0) paint();
            else if (nigor_appearance::changed(dpy, e)) { t = &tokens(light()); sync(); place(); paint(); }
        }
        // Só amostra a cada 2 s: eventos X acordam o ciclo e um intervalo curto dá CPU aleatório.
        const auto agora = std::chrono::steady_clock::now();
        if (agora >= proxima) {
            proxima = agora + std::chrono::seconds(2);
            std::ifstream st("/proc/stat");
            std::getline(st, line);
            const CpuTimes now = parseCpu(line);
            cpu = cpuPercent(last, now);
            last = now;
            if (shown) { restack(); paint(); }
        }
        const int espera = (int)std::chrono::duration_cast<std::chrono::milliseconds>(proxima - std::chrono::steady_clock::now()).count();
        pollfd p{ConnectionNumber(dpy), POLLIN, 0};
        if (poll(&p, 1, espera > 0 ? espera : 0) < 0) break;
        if (p.revents & (POLLHUP | POLLERR)) break;
    }
    return 0;
}

// nigor-tarefas — Gestor de tarefas do NigorOS (Ctrl+Shift+Esc), como no Windows.
//
// Mostra os processos do utilizador (as aplicações com janela primeiro) com CPU e memória,
// e o total do sistema. «Terminar tarefa» envia SIGTERM; se o processo não sair em 3 s,
// SIGKILL. Só processos do próprio utilizador (o kernel recusa os outros).
//
// uso: nigor-tarefas | --selftest
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>

#include "appearance.h"
#include "ember.h"
#include "text.h"

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fstream>
#include <map>
#include <poll.h>
#include <set>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>

namespace {

struct Proc { int pid = 0; std::string name; unsigned long long ticks = 0; long rssKb = 0; bool window = false; double cpu = 0; };

// /proc/PID/stat: o nome vai entre parênteses e pode ter espaços; os campos contam depois do ')'.
bool parseStat(const std::string& line, std::string& name, unsigned long long& ticks) {
    const size_t a = line.find('('), b = line.rfind(')');
    if (a == std::string::npos || b == std::string::npos || b < a) return false;
    name = line.substr(a + 1, b - a - 1);
    std::istringstream rest(line.substr(b + 2));
    std::string f;
    unsigned long long ut = 0, st = 0;
    for (int i = 3; i <= 15 && rest >> f; ++i) {
        if (i == 14) ut = std::strtoull(f.c_str(), nullptr, 10);
        if (i == 15) st = std::strtoull(f.c_str(), nullptr, 10);
    }
    ticks = ut + st;
    return true;
}
std::string human(long kb) {
    char b[32];
    if (kb >= 1024 * 1024) std::snprintf(b, sizeof b, "%.1f GB", kb / 1048576.0);
    else if (kb >= 1024) std::snprintf(b, sizeof b, "%.0f MB", kb / 1024.0);
    else std::snprintf(b, sizeof b, "%ld KB", kb);
    return b;
}
// Ordem: com janela primeiro; depois CPU; depois memória.
bool before(const Proc& a, const Proc& b) {
    if (a.window != b.window) return a.window;
    if (std::abs(a.cpu - b.cpu) > 0.05) return a.cpu > b.cpu;
    return a.rssKb > b.rssKb;
}

std::vector<Proc> scan(const std::set<int>& windowPids) {
    std::vector<Proc> out;
    const uid_t me = getuid();
    DIR* d = opendir("/proc");
    if (!d) return out;
    while (dirent* e = readdir(d)) {
        const int pid = std::atoi(e->d_name);
        if (pid <= 0 || pid == getpid()) continue;
        const std::string base = std::string("/proc/") + e->d_name;
        std::ifstream st(base + "/status");
        std::string line;
        long rss = 0; bool mine = false; bool kernel = true;
        while (std::getline(st, line)) {
            if (!line.compare(0, 4, "Uid:")) mine = std::strtoul(line.c_str() + 4, nullptr, 10) == me;
            if (!line.compare(0, 6, "VmRSS:")) { rss = std::strtol(line.c_str() + 6, nullptr, 10); kernel = false; }
        }
        if (!mine || kernel) continue;
        std::ifstream sf(base + "/stat");
        std::getline(sf, line);
        Proc p;
        p.pid = pid; p.rssKb = rss; p.window = windowPids.count(pid);
        if (!parseStat(line, p.name, p.ticks)) continue;
        // O nome do kernel tem no máximo 15 caracteres; o executável diz o nome inteiro.
        if (p.name.size() >= 15) {
            char exe[512];
            const ssize_t k = readlink((base + "/exe").c_str(), exe, sizeof exe - 1);
            if (k > 0) { exe[k] = 0; std::string b = exe; b = b.substr(b.rfind('/') + 1); if (b.compare(0, 15, p.name) == 0) p.name = b; }
        }
        out.push_back(p);
    }
    closedir(d);
    return out;
}

int selftest() {
    int fail = 0, total = 0;
    auto check = [&](bool ok, const char* what) { ++total; std::printf("%s %s\n", ok ? "PASS" : "FAIL", what); fail += !ok; };
    std::string name; unsigned long long t = 0;
    check(parseStat("123 (Web Content) S 1 2 3 4 5 6 7 8 9 10 50 25 0 0", name, t) && name == "Web Content" && t == 75,
          "stat com espaços no nome");
    check(parseStat("9 (a) b)) R 1 2 3 4 5 6 7 8 9 10 1 2", name, t) && name == "a) b)" && t == 3, "stat com parênteses no nome");
    check(human(512) == "512 KB" && human(2048) == "2 MB" && human(3 * 1048576) == "3.0 GB", "memória legível");
    Proc a, b; a.window = true; b.cpu = 50;
    check(before(a, b), "aplicações com janela primeiro");
    a.window = false; a.cpu = 1; b.cpu = 2;
    check(before(b, a), "depois por CPU");
    std::printf("SUMMARY %d PASS %d FAIL\n", total - fail, fail);
    return fail != 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1 && !std::strcmp(argv[1], "--selftest")) return selftest();
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) return 1;
    const Window root = DefaultRootWindow(dpy);
    // Uma só janela: a segunda chamada traz a primeira para a frente.
    const Atom owner = XInternAtom(dpy, "_NIGOR_TAREFAS", False);
    if (const Window other = XGetSelectionOwner(dpy, owner); other != None) {
        XEvent e{};
        e.xclient.type = ClientMessage; e.xclient.window = other; e.xclient.format = 32;
        e.xclient.message_type = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False); e.xclient.data.l[0] = 2;
        XSendEvent(dpy, root, False, SubstructureRedirectMask | SubstructureNotifyMask, &e);
        XCloseDisplay(dpy);
        return 0;
    }
    using namespace nigor_appearance;
    const Tokens* t = &tokens(light());
    const std::string fs = setting("appearance", "font_size");
    const int px = std::clamp(fs.empty() ? 13 : std::atoi(fs.c_str()), 10, 16);
    nigor_text::Font font = nigor_text::open(dpy, px), bold = nigor_text::open(dpy, px, true), title = nigor_text::open(dpy, px + 5, true),
                     small = nigor_text::open(dpy, std::max(10, px - 2));
    int W = 720, H = 560;
    XSetWindowAttributes attrs{};
    attrs.background_pixel = ember::color(dpy, t->bg);
    attrs.event_mask = ExposureMask | ButtonPressMask | KeyPressMask | StructureNotifyMask;
    const Window win = XCreateWindow(dpy, root, 120, 80, W, H, 0, CopyFromParent, InputOutput, CopyFromParent, CWBackPixel | CWEventMask, &attrs);
    const char* name = "Gestor de tarefas";
    XStoreName(dpy, win, "Gestor de tarefas");
    XChangeProperty(dpy, win, XInternAtom(dpy, "_NET_WM_NAME", False), XInternAtom(dpy, "UTF8_STRING", False), 8, PropModeReplace,
                    reinterpret_cast<const unsigned char*>(name), static_cast<int>(std::strlen(name)));
    XClassHint hint{const_cast<char*>("nigor-tarefas"), const_cast<char*>("NigorTarefas")};
    XSetClassHint(dpy, win, &hint);
    Atom wmDelete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(dpy, win, &wmDelete, 1);
    XSetSelectionOwner(dpy, owner, win, CurrentTime);
    subscribe(dpy);
    XMapWindow(dpy, win);
    const GC gc = XCreateGC(dpy, win, 0, nullptr);

    const long hz = sysconf(_SC_CLK_TCK);
    const int cpus = std::max(1L, sysconf(_SC_NPROCESSORS_ONLN));
    std::map<int, unsigned long long> lastTicks;
    auto lastAt = std::chrono::steady_clock::now();
    std::vector<Proc> procs;
    int selected = -1, scroll = 0;
    std::string message;
    std::map<int, std::chrono::steady_clock::time_point> ending;   // pid → quando recebeu SIGTERM
    struct Hit { int x, y, w, h, id; };
    std::vector<Hit> hits;
    long memTotal = 0, memAvail = 0;
    double cpuTotal = 0;
    unsigned long long lastAll = 0, lastIdle = 0;

    auto windowPids = [&] {
        std::set<int> s;
        Atom type; int fmt; unsigned long n = 0, left; unsigned char* data = nullptr;
        if (XGetWindowProperty(dpy, root, XInternAtom(dpy, "_NET_CLIENT_LIST", False), 0, 4096, False, XA_WINDOW, &type, &fmt, &n, &left, &data) == Success && data) {
            const Atom aPid = XInternAtom(dpy, "_NET_WM_PID", False);
            for (unsigned long i = 0; i < n; ++i) {
                unsigned char* p = nullptr; unsigned long m = 0;
                if (XGetWindowProperty(dpy, reinterpret_cast<Window*>(data)[i], aPid, 0, 1, False, XA_CARDINAL, &type, &fmt, &m, &left, &p) == Success && p) {
                    if (m) s.insert(static_cast<int>(*reinterpret_cast<long*>(p)));
                    XFree(p);
                }
            }
            XFree(data);
        }
        return s;
    };
    auto refresh = [&] {
        const auto now = std::chrono::steady_clock::now();
        const double secs = std::max(0.2, std::chrono::duration<double>(now - lastAt).count());
        lastAt = now;
        const int keep = selected >= 0 && selected < (int)procs.size() ? procs[selected].pid : 0;
        procs = scan(windowPids());
        for (auto& p : procs) {
            const auto it = lastTicks.find(p.pid);
            p.cpu = it == lastTicks.end() ? 0 : (p.ticks - it->second) * 100.0 / hz / secs / cpus;
        }
        lastTicks.clear();
        for (const auto& p : procs) lastTicks[p.pid] = p.ticks;
        std::sort(procs.begin(), procs.end(), before);
        selected = -1;
        for (size_t i = 0; i < procs.size(); ++i) if (procs[i].pid == keep) selected = (int)i;
        std::ifstream mi("/proc/meminfo");
        std::string k; long v; std::string unit;
        while (mi >> k >> v >> unit) { if (k == "MemTotal:") memTotal = v; if (k == "MemAvailable:") memAvail = v; }
        std::ifstream st("/proc/stat");
        std::string cpu; unsigned long long a[8] = {0};
        st >> cpu >> a[0] >> a[1] >> a[2] >> a[3] >> a[4] >> a[5] >> a[6] >> a[7];
        unsigned long long all = 0; for (auto x : a) all += x;
        const unsigned long long idle = a[3] + a[4];
        if (lastAll && all > lastAll) cpuTotal = 100.0 * (1.0 - double(idle - lastIdle) / double(all - lastAll));
        lastAll = all; lastIdle = idle;
        // SIGTERM sem efeito em 3 s → SIGKILL
        for (auto it = ending.begin(); it != ending.end();) {
            if (kill(it->first, 0) != 0) { it = ending.erase(it); continue; }
            if (now - it->second > std::chrono::seconds(3)) { kill(it->first, SIGKILL); it = ending.erase(it); continue; }
            ++it;
        }
    };
    auto endTask = [&] {
        if (selected < 0 || selected >= (int)procs.size()) return;
        const Proc& p = procs[selected];
        if (kill(p.pid, SIGTERM) == 0) { ending[p.pid] = std::chrono::steady_clock::now(); message = "A terminar " + p.name + "…"; }
        else message = "Não foi possível terminar " + p.name + ".";
    };
    const int rowH = font.height() + 2 * s2;
    auto paint = [&] {
        hits.clear();
        const Pixmap buf = XCreatePixmap(dpy, win, W, H, DefaultDepth(dpy, DefaultScreen(dpy)));
        auto fill = [&](int x, int y, int w, int h, const char* c, int r = 0) { ember::rounded(dpy, buf, gc, x, y, w, h, r, ember::color(dpy, c)); };
        auto txt = [&](int x, int top, const nigor_text::Font& f, const char* c, const std::string& v, int maxW = 1 << 20) {
            XSetForeground(dpy, gc, ember::color(dpy, c));
            nigor_text::draw(dpy, buf, gc, f, x, top + f.ascent, nigor_text::fit(dpy, f, v, maxW));
        };
        fill(0, 0, W, H, t->bg);
        fill(0, 0, W, 3, t->accentFill);
        int y = s4;
        txt(s5, y, title, t->text, "Gestor de tarefas");
        char head[128];
        std::snprintf(head, sizeof head, "CPU %.0f %%  ·  Memória %s de %s", cpuTotal, human(memTotal - memAvail).c_str(), human(memTotal).c_str());
        txt(W - s5 - nigor_text::width(dpy, font, head), y + 4, font, t->textDim, head);
        y += title.height() + s4;
        const int cName = s5, cPid = W - 330, cCpu = W - 230, cMem = W - 130;
        txt(cName, y, small, t->textDim, "Nome"); txt(cPid, y, small, t->textDim, "PID");
        txt(cCpu, y, small, t->textDim, "CPU"); txt(cMem, y, small, t->textDim, "Memória");
        y += small.height() + s2;
        fill(s4, y, W - 2 * s4, 1, t->outline);
        y += s1;
        const int listTop = y, footH = font.height() + 2 * s3 + 2 * s3, listBottom = H - footH;
        const int visible = std::max(1, (listBottom - listTop) / rowH);
        scroll = std::clamp(scroll, 0, std::max(0, (int)procs.size() - visible));
        bool apps = true;
        for (int i = scroll; i < (int)procs.size() && y + rowH <= listBottom; ++i) {
            const Proc& p = procs[i];
            if (apps && !p.window) { apps = false; }
            if (i == selected) { fill(s4, y, W - 2 * s4, rowH, t->raised, r1); fill(s4, y + s1, 3, rowH - 2 * s1, t->accent); }
            const bool dying = ending.count(p.pid);
            txt(cName + (p.window ? 0 : 0), y + s2, p.window ? bold : font, dying ? t->textDim : t->text, p.name, cPid - cName - s3);
            txt(cPid, y + s2, font, t->textDim, std::to_string(p.pid));
            char c[16]; std::snprintf(c, sizeof c, "%.1f %%", p.cpu);
            txt(cCpu, y + s2, font, p.cpu > 50 ? t->warn : t->text, c);
            txt(cMem, y + s2, font, t->text, human(p.rssKb));
            hits.push_back({s4, y, W - 2 * s4, rowH, i});
            y += rowH;
        }
        // rodapé
        const int fy = H - footH;
        fill(0, fy, W, footH, t->surface);
        fill(0, fy, W, 1, t->outline);
        const std::string label = "Terminar tarefa";
        const int bw = nigor_text::width(dpy, font, label) + 2 * s4, bh = font.height() + 2 * s2;
        const bool can = selected >= 0;
        fill(W - s5 - bw, fy + (footH - bh) / 2, bw, bh, can ? t->accentFill : t->raised, r1);
        txt(W - s5 - bw + s4, fy + (footH - bh) / 2 + s2, font, can ? t->text : t->textDim, label);
        if (can) hits.push_back({W - s5 - bw, fy + (footH - bh) / 2, bw, bh, -1});
        txt(s5, fy + (footH - font.height()) / 2, font, t->textDim,
            message.empty() ? std::to_string(procs.size()) + " processos · as aplicações com janela aparecem primeiro" : message, W - bw - 3 * s5);
        XCopyArea(dpy, buf, win, gc, 0, 0, W, H, 0, 0);
        XFreePixmap(dpy, buf);
        XFlush(dpy);
    };
    refresh();
    auto lastRefresh = std::chrono::steady_clock::now();
    for (;;) {
        while (XPending(dpy)) {
            XEvent e;
            XNextEvent(dpy, &e);
            if (e.type == Expose && e.xexpose.count == 0) paint();
            else if (e.type == ConfigureNotify && (e.xconfigure.width != W || e.xconfigure.height != H)) { W = std::max(480, e.xconfigure.width); H = std::max(320, e.xconfigure.height); paint(); }
            else if (e.type == ClientMessage && (Atom)e.xclient.data.l[0] == wmDelete) { XCloseDisplay(dpy); return 0; }
            else if (nigor_appearance::changed(dpy, e)) { t = &tokens(light()); paint(); }
            else if (e.type == ButtonPress) {
                if (e.xbutton.button == Button4) { --scroll; paint(); continue; }
                if (e.xbutton.button == Button5) { ++scroll; paint(); continue; }
                for (const auto& h : hits)
                    if (e.xbutton.x >= h.x && e.xbutton.x < h.x + h.w && e.xbutton.y >= h.y && e.xbutton.y < h.y + h.h) {
                        if (h.id == -1) endTask(); else { selected = h.id; message.clear(); }
                        break;
                    }
                paint();
            } else if (e.type == KeyPress) {
                const KeySym ks = XLookupKeysym(&e.xkey, 0);
                if (ks == XK_Escape) { XCloseDisplay(dpy); return 0; }
                if (ks == XK_Down) selected = std::min((int)procs.size() - 1, selected + 1);
                if (ks == XK_Up) selected = std::max(0, selected - 1);
                if (ks == XK_Delete) endTask();
                paint();
            }
        }
        const auto now = std::chrono::steady_clock::now();
        if (now - lastRefresh > std::chrono::milliseconds(1500)) { refresh(); lastRefresh = now; paint(); }
        pollfd p{ConnectionNumber(dpy), POLLIN, 0};
        poll(&p, 1, 300);
    }
}

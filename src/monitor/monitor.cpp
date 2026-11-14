#include "../ui/appearance.h"
// nigor-monitor — reconstrução comportamental (RE) a partir do binário ELF.
// Não é o original; reimplementa o comportamento observado: janela X11 que
// mostra CPU%, RAM, load, uptime e processos ativos, com acento/tema lidos do
// settings.conf em camadas. Ver docs/source-recovery/INVENTORY.md.
#include <X11/Xlib.h>
#include <X11/Xutil.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <string>
#include <unistd.h>

namespace {
constexpr int kW = 340, kH = 220;

// --- config em camadas (user > system) ---
std::string cfg(const char* key) { return nigor_appearance::setting("appearance",key); }

unsigned long hexColor(Display* d, const char* hex) {
    XColor parsed{};
    Colormap cm = DefaultColormap(d, DefaultScreen(d));
    if (hex && *hex && XParseColor(d, cm, hex, &parsed) &&
        XAllocColor(d, cm, &parsed))
        return parsed.pixel;
    return WhitePixel(d, DefaultScreen(d));
}

// --- lógica de sistema (testável headless) ---
std::string formatBytes(uint64_t b) {
    const char* u[] = {"B", "KiB", "MiB", "GiB", "TiB"};
    double v = (double)b; int i = 0;
    while (v >= 1024.0 && i < 4) { v /= 1024.0; i++; }
    char buf[48];
    if (i == 0) snprintf(buf, sizeof buf, "%llu B", (unsigned long long)b);
    else snprintf(buf, sizeof buf, "%.1f %s", v, u[i]);
    return std::string(buf);
}

bool readMem(uint64_t& total, uint64_t& avail) {
    FILE* f = fopen("/proc/meminfo", "r");
    if (!f) return false;
    char name[64]; unsigned long kb; total = avail = 0;
    while (fscanf(f, "%63s %lu kB\n", name, &kb) == 2) {
        if (!strcmp(name, "MemTotal:")) total = kb * 1024ULL;
        else if (!strcmp(name, "MemAvailable:")) avail = kb * 1024ULL;
    }
    fclose(f);
    return total > 0;
}

bool readStat(uint64_t& idle, uint64_t& total) {
    FILE* f = fopen("/proc/stat", "r");
    if (!f) return false;
    char cpu[8]; unsigned long long u, ni, s, iow, irq, sirq, steal;
    unsigned long long idle_all;
    int n = fscanf(f, "%7s %llu %llu %llu %llu %llu %llu %llu %llu",
                   cpu, &u, &ni, &s, &iow, &irq, &sirq, &steal, &idle_all);
    fclose(f);
    if (n < 9) return false;
    idle = idle_all + iow;
    total = u + ni + s + iow + irq + sirq + steal + idle_all;
    return true;
}

bool readLoad(double& l1, int& run, int& tot) {
    FILE* f = fopen("/proc/loadavg", "r");
    if (!f) return false;
    char p[32] = {};
    int r = fscanf(f, "%lf %*s %*s %d/%d", &l1, &run, &tot);
    (void)p;
    fclose(f);
    return r == 3;
}

double readUptimeMin() {
    FILE* f = fopen("/proc/uptime", "r");
    if (!f) return 0;
    double up = 0; fscanf(f, "%lf", &up); fclose(f);
    return up / 60.0;
}
} // namespace

#ifndef NIGOR_MONITOR_NO_MAIN
namespace {
Display* display; Window win; GC gc; int screen;
unsigned long colBg, colFg, colMuted, colAccent;

void applyTheme() {
    std::string theme = cfg("theme"), accent = cfg("accent_color");
    bool light = theme == "light";
    colBg     = hexColor(display, light ? "#f5f6f8" : "#14161f");
    colFg     = hexColor(display, light ? "#14161f" : "#f1f3f7");
    colMuted  = hexColor(display, light ? "#dfe4ec" : "#232839");
    colAccent = hexColor(display, accent.empty() ? "#722f37" : accent.c_str());
    if(win)XSetWindowBackground(display,win,colBg);
}
void bar(int x, int y, int w, int h, double frac) {
    XSetForeground(display, gc, colBg == colMuted ? colMuted : colMuted);
    XFillRectangle(display, win, gc, x, y, w, h);
    int fw = (int)(w * (frac < 0 ? 0 : frac > 1 ? 1 : frac));
    XSetForeground(display, gc, colAccent);
    XFillRectangle(display, win, gc, x, y, fw, h);
}
void text(int x, int y, const std::string& s) {
    XSetForeground(display, gc, colFg);
    XDrawString(display, win, gc, x, y, s.c_str(), (int)s.size());
}

void drawMonitor() {
    XClearWindow(display, win);
    uint64_t mt = 0, ma = 0; readMem(mt, ma);
    text(16, 30, "NigorOS - Monitor");
    char b[96];
    snprintf(b, sizeof b, "RAM  %s / %s",
             formatBytes(mt - ma).c_str(), formatBytes(mt).c_str());
    text(16, 60, b);
    bar(16, 68, kW - 32, 12, mt ? (double)(mt - ma) / mt : 0);
    double l1; int run, tot; readLoad(l1, run, tot);
    snprintf(b, sizeof b, "Load %.2f   %d processos ativos", l1, tot);
    text(16, 108, b);
    snprintf(b, sizeof b, "Uptime %.0f min", readUptimeMin());
    text(16, 132, b);
    XFlush(display);
}
} // namespace

int main() {
    display = XOpenDisplay(nullptr);
    if (!display) { fprintf(stderr, "nigor-monitor: sem X\n"); return 1; }
    screen = DefaultScreen(display);
    applyTheme();
    win = XCreateSimpleWindow(display, RootWindow(display, screen),
        60, 60, kW, kH, 1, colMuted, colBg);
    gc = XCreateGC(display, win, 0, nullptr);
    XSelectInput(display, win, ExposureMask);
    nigor_appearance::subscribe(display);
    XStoreName(display, win, "NigorOS - Monitor");
    Atom wmDelete = XInternAtom(display, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(display, win, &wmDelete, 1);
    XMapWindow(display, win);

    uint64_t pIdle = 0, pTotal = 0, cIdle = 0, cTotal = 0; readStat(pIdle, pTotal);
    for (;;) {
        while (XPending(display)) {
            XEvent ev; XNextEvent(display, &ev);
            if(nigor_appearance::changed(display,ev)){applyTheme();drawMonitor();}
            if (ev.type == Expose) drawMonitor();
            if (ev.type == ClientMessage &&
                (Atom)ev.xclient.data.l[0] == wmDelete) return 0;
        }
        usleep(1500000);
        readStat(cIdle, cTotal);
        pIdle = cIdle; pTotal = cTotal;
        drawMonitor();
    }
}
#endif

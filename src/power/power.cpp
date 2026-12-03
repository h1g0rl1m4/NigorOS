// nigor-power — baterias do NigorOS num só sítio: o portátil e os dispositivos sem fios
// (auscultadores, rato, teclado, comando) ligados por Bluetooth ou por recetor USB.
//
// --anchor X Y W H bottom|top  painel acima do ícone da bateria da barra (clicar fora fecha)
// --vigiar                     segundo plano: avisa quando um dispositivo sem fios fica fraco
// --lista                      escreve os dispositivos no terminal
// --selftest                   funções puras, sem X
//
// Fontes, sem daemons novos: /sys/class/power_supply (portátil e periféricos HID, scope=Device)
// e o BlueZ através do bluetoothctl (Battery Percentage).
// shortcut: telemóveis só aparecem se o BlueZ lhes conhecer a bateria; uma ponte KDE Connect
// daria a bateria do telemóvel por Wi-Fi, se for preciso.
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/shape.h>

#include "appearance.h"
#include "ember.h"
#include "dynamic_glass.h"
#include "mixer_anchor.h"
#include "text.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <map>
#include <optional>
#include <poll.h>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

struct Device {
    std::string name;
    int pct = -1;
    bool charging = false;
    bool laptop = false;
    int minutesLeft = -1;   // só o portátil a descarregar
};

std::string readSmall(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "r");
    if (!f) return "";
    char buf[128] = {};
    const size_t n = std::fread(buf, 1, sizeof buf - 1, f);
    std::fclose(f);
    std::string v(buf, n);
    while (!v.empty() && (v.back() == '\n' || v.back() == ' ')) v.pop_back();
    return v;
}
long readLong(const std::string& path) {
    const std::string s = readSmall(path);
    char* end = nullptr;
    const long v = std::strtol(s.c_str(), &end, 10);
    return end == s.c_str() ? -1 : v;
}

// Pura: minutos até vazio (carga ou energia atual / consumo); -1 se não se sabe.
int minutesLeft(long now, long rate) {
    if (now <= 0 || rate <= 0) return -1;
    return static_cast<int>(now * 60 / rate);
}
// Pura: periféricos HID que só dão um nível ("Low") em vez de percentagem.
int levelToPct(const std::string& level) {
    if (level == "Full") return 100;
    if (level == "High") return 80;
    if (level == "Normal") return 50;
    if (level == "Low") return 20;
    if (level == "Critical") return 5;
    return -1;
}
// Pura: nome e percentagem do texto de «bluetoothctl info» (pct -1 se o BlueZ não a sabe).
Device parseBluetoothInfo(const std::string& info) {
    Device d;
    size_t pos = 0;
    while (pos < info.size()) {
        size_t end = info.find('\n', pos);
        if (end == std::string::npos) end = info.size();
        std::string line = info.substr(pos, end - pos);
        pos = end + 1;
        line.erase(0, line.find_first_not_of(" \t"));
        if (line.rfind("Alias: ", 0) == 0) d.name = line.substr(7);
        else if (line.rfind("Name: ", 0) == 0 && d.name.empty()) d.name = line.substr(6);
        else if (line.rfind("Battery Percentage:", 0) == 0) {
            const size_t open = line.find('(');
            if (open != std::string::npos) d.pct = std::clamp(std::atoi(line.c_str() + open + 1), 0, 100);
        }
    }
    return d;
}
bool isMac(const std::string& s) {
    if (s.size() != 17) return false;
    for (size_t i = 0; i < s.size(); ++i)
        if (i % 3 == 2 ? s[i] != ':' : !std::isxdigit(static_cast<unsigned char>(s[i]))) return false;
    return true;
}
std::string run(const std::string& cmd) {
    std::string out;
    if (FILE* p = popen(cmd.c_str(), "r")) {
        char buf[512];
        while (size_t n = std::fread(buf, 1, sizeof buf, p)) out.append(buf, n);
        pclose(p);
    }
    return out;
}

std::vector<Device> readDevices() {
    std::vector<Device> out;
    const char* env = std::getenv("NIGOR_POWER_SUPPLY");   // só para ensaio
    const std::string root = env && *env == '/' ? env : "/sys/class/power_supply";
    if (DIR* dir = opendir(root.c_str())) {
        while (dirent* e = readdir(dir)) {
            if (e->d_name[0] == '.') continue;
            const std::string p = root + "/" + e->d_name;
            if (readSmall(p + "/type") != "Battery" || readSmall(p + "/present") == "0") continue;
            Device d;
            d.laptop = readSmall(p + "/scope") != "Device";
            d.pct = static_cast<int>(readLong(p + "/capacity"));
            if (d.pct < 0) d.pct = levelToPct(readSmall(p + "/capacity_level"));
            if (d.pct < 0) continue;
            d.pct = std::clamp(d.pct, 0, 100);
            d.charging = readSmall(p + "/status").rfind("Discharging", 0) != 0;
            d.name = d.laptop ? "Este computador" : readSmall(p + "/model_name");
            if (d.name.empty()) d.name = e->d_name;
            if (d.laptop && !d.charging) {
                d.minutesLeft = minutesLeft(readLong(p + "/energy_now"), readLong(p + "/power_now"));
                if (d.minutesLeft < 0)
                    d.minutesLeft = minutesLeft(readLong(p + "/charge_now"), readLong(p + "/current_now"));
            }
            out.push_back(d);
        }
        closedir(dir);
    }
    // Bluetooth: só dispositivos ligados. O timeout protege de um bluetoothd preso.
    const std::string list = run("timeout 2 bluetoothctl devices Connected 2>/dev/null");
    size_t pos = 0;
    while ((pos = list.find("Device ", pos)) != std::string::npos) {
        const std::string mac = list.substr(pos + 7, 17);
        pos += 7;
        if (!isMac(mac)) continue;   // vai para uma linha de comando: só endereços válidos
        Device d = parseBluetoothInfo(run("timeout 2 bluetoothctl info " + mac + " 2>/dev/null"));
        if (d.pct >= 0) out.push_back(d);
    }
    std::stable_sort(out.begin(), out.end(), [](const Device& a, const Device& b) { return a.laptop > b.laptop; });
    return out;
}

std::string pctText(const Device& d) { return std::to_string(d.pct) + "%"; }
std::string detail(const Device& d) {
    if (d.charging) return d.pct >= 100 ? "Carregada" : "A carregar";
    if (d.minutesLeft > 0) {
        const int h = d.minutesLeft / 60, m = d.minutesLeft % 60;
        return "Cerca de " + (h ? std::to_string(h) + " h " : "") + std::to_string(m) + " min restantes";
    }
    return d.pct <= 20 ? "Bateria fraca" : "Em uso";
}

// Pura: limiar a anunciar (20 ou 10) ou 0, uma vez por descarga; carregar rearma.
int lowAlert(const Device& d, int& announced) {
    if (d.charging) { announced = 100; return 0; }
    for (const int t : {10, 20})
        if (d.pct <= t && announced > t) { announced = t; return t; }
    return 0;
}

int selftest() {
    int failures = 0;
    auto check = [&](bool ok, const char* what) { if (!ok) { ++failures; std::printf("FALHA: %s\n", what); } };
    const Device bt = parseBluetoothInfo("Device 94:8B:93:BA:BC:8A (public)\n\tName: Redmi Buds\n"
                                         "\tAlias: Buds da Ana\n\tBattery Percentage: 0x50 (80)\n");
    check(bt.name == "Buds da Ana" && bt.pct == 80, "bluetooth: alias e percentagem");
    check(parseBluetoothInfo("\tName: Rato\n\tConnected: yes\n").pct == -1, "bluetooth: sem bateria conhecida");
    check(isMac("94:8B:93:BA:BC:8A") && !isMac("94:8B:93:BA:BC:8A;rm") && !isMac("zz:8B:93:BA:BC:8A"),
          "bluetooth: só endereços válidos");
    check(minutesLeft(30000000, 15000000) == 120 && minutesLeft(5, 0) == -1, "autonomia");
    check(levelToPct("Low") == 20 && levelToPct("?") == -1, "nível HID");
    int a = 100;
    Device d; d.pct = 25;
    check(lowAlert(d, a) == 0, "25 %: sem aviso");
    d.pct = 20; check(lowAlert(d, a) == 20, "aviso aos 20 %");
    d.pct = 19; check(lowAlert(d, a) == 0, "20 % avisa só uma vez");
    d.pct = 8;  check(lowAlert(d, a) == 10 && lowAlert(d, a) == 0, "aviso aos 10 %, uma vez");
    d.charging = true; check(lowAlert(d, a) == 0 && a == 100, "carregar rearma");
    Device lap; lap.minutesLeft = 135;
    check(detail(lap) == "Cerca de 2 h 15 min restantes", "texto da autonomia");
    std::printf("power selftest: %d falhas\n", failures);
    return failures ? 1 : 0;
}

int watch() {
    std::signal(SIGCHLD, SIG_IGN);   // notify-send termina sozinho; sem zombies
    std::map<std::string, int> announced;
    for (;;) {
        for (const Device& d : readDevices()) {
            if (d.laptop) continue;   // a bateria do portátil já é avisada pela barra
            auto it = announced.try_emplace(d.name, 100).first;
            if (const int t = lowAlert(d, it->second)) {
                const pid_t pid = fork();
                if (pid == 0) {
                    setsid();
                    const std::string body = "Restam " + std::to_string(d.pct) + " %. Põe-no a carregar.";
                    execl("/usr/bin/notify-send", "notify-send", "-a", "NigorOS", "-u", t <= 10 ? "critical" : "normal",
                          "-i", "battery-caution", (d.name + ": bateria fraca").c_str(), body.c_str(), (char*)nullptr);
                    _exit(127);
                }
            }
        }
        std::this_thread::sleep_for(std::chrono::seconds(60));
    }
}

int panel(const mixer_anchor::Anchor& anchor) {
    const std::vector<Device> devs = readDevices();
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) return 1;
    using namespace nigor_appearance;
    const Tokens& t = tokens(light());
    const std::string fs = setting("appearance", "font_size");
    const int px = std::clamp(fs.empty() ? 13 : std::atoi(fs.c_str()), 10, 20);
    nigor_text::Font font = nigor_text::open(dpy, px), bold = nigor_text::open(dpy, px, true),
                     small = nigor_text::open(dpy, px - 2);
    if (!font) return 1;

    const int rowH = font.height() + small.height() + s3 + s1;
    const int w = 320, headH = bold.height() + 2 * s3;
    const int h = headH + std::max<int>(1, static_cast<int>(devs.size())) * rowH + s2;
    int x = anchor.x, y = anchor.y - h - 8;
    if (const auto placed = mixer_anchor::place(anchor, mixer_anchor::monitors(dpy), w, h, mixer_anchor::workArea(dpy))) {
        x = placed->x;
        y = placed->y;
    }
    const Window root = DefaultRootWindow(dpy);
    XSetWindowAttributes attrs{};
    attrs.override_redirect = True;
    attrs.event_mask = ExposureMask | ButtonPressMask | KeyPressMask;
    const Window win = XCreateWindow(dpy, root, x, y, w, h, 0, CopyFromParent, InputOutput, CopyFromParent,
                                     CWOverrideRedirect | CWEventMask, &attrs);
    XStoreName(dpy, win, "NigorOS - baterias");
    XClassHint hint{const_cast<char*>("nigor-power"), const_cast<char*>("NigorPower")};
    XSetClassHint(dpy, win, &hint);
    const Pixmap mask = XCreatePixmap(dpy, win, w, h, 1);
    const GC mgc = XCreateGC(dpy, mask, 0, nullptr);
    XSetForeground(dpy, mgc, 0);
    XFillRectangle(dpy, mask, mgc, 0, 0, w, h);
    ember::rounded(dpy, mask, mgc, 0, 0, w, h, r2, 1);
    XShapeCombineMask(dpy, win, ShapeBounding, 0, 0, mask, ShapeSet);
    XFreeGC(dpy, mgc);
    XFreePixmap(dpy, mask);

    const GC gc = XCreateGC(dpy, win, 0, nullptr);
    nigor_liquid::LiveWindowGlass glass{"power"};
    auto paint = [&] {
        const char* dim = glass.dim(t.textDim);
        if (!glass.paint(dpy, win, gc, w, h)) {
            ember::rounded(dpy, win, gc, 0, 0, w, h, r2, ember::color(dpy, t.outline));
            ember::rounded(dpy, win, gc, 1, 1, w - 2, h - 2, r2 - 1, ember::color(dpy, t.surface));
        }
        XSetForeground(dpy, gc, ember::color(dpy, t.text));
        nigor_text::draw(dpy, win, gc, bold, s4, nigor_text::baseline(0, headH, bold), "Baterias");
        if (devs.empty()) {
            XSetForeground(dpy, gc, ember::color(dpy, dim));
            nigor_text::draw(dpy, win, gc, font, s4, nigor_text::baseline(headH, rowH, font),
                             "Nenhum dispositivo com bateria ligado.");
        }
        int top = headH;
        for (const Device& d : devs) {
            const std::string pt = pctText(d);
            const int tw = nigor_text::width(dpy, font, pt);
            XSetForeground(dpy, gc, ember::color(dpy, t.text));
            nigor_text::draw(dpy, win, gc, font, s4, top + font.ascent,
                             nigor_text::fit(dpy, font, d.name, w - 3 * s4 - tw - 40));
            nigor_text::draw(dpy, win, gc, font, w - s4 - tw, top + font.ascent, pt);
            XSetForeground(dpy, gc, ember::color(dpy, dim));
            nigor_text::draw(dpy, win, gc, small, s4, top + font.height() + s1 + small.ascent, detail(d));
            // Barra de nível, à direita por baixo da percentagem.
            const int bw = 40, bx = w - s4 - bw, by = top + font.height() + s1 + small.height() / 2 - 2;
            XSetForeground(dpy, gc, ember::color(dpy, t.sunken));
            XFillRectangle(dpy, win, gc, bx, by, bw, 4);
            XSetForeground(dpy, gc, ember::color(dpy, d.charging ? t.accent : d.pct <= 10 ? t.error
                                                       : d.pct <= 20 ? t.warn : t.text));
            XFillRectangle(dpy, win, gc, bx, by, std::max(1, bw * d.pct / 100), 4);
            top += rowH;
        }
        XFlush(dpy);
    };
    XMapRaised(dpy, win);
    // Clicar fora (incluindo outra vez no ícone da barra) ou Esc fecha.
    for (int i = 0; i < 20 && XGrabPointer(dpy, win, True, ButtonPressMask, GrabModeAsync, GrabModeAsync,
                                           None, None, CurrentTime) != GrabSuccess; ++i) usleep(20000);
    XGrabKeyboard(dpy, win, True, GrabModeAsync, GrabModeAsync, CurrentTime);
    for (;;) {
        if (glass.due(dpy, win, r2)) paint();
        if (glass.wait() >= 0 && !XPending(dpy)) {
            pollfd fd{ConnectionNumber(dpy), POLLIN, 0};
            if (poll(&fd, 1, glass.wait()) <= 0) continue;
        }
        XEvent e;
        XNextEvent(dpy, &e);
        glass.event(e);
        if (e.type == Expose && e.xexpose.count == 0) paint();
        else if (e.type == KeyPress && XLookupKeysym(&e.xkey, 0) == XK_Escape) break;
        else if (e.type == ButtonPress &&
                 (e.xbutton.window != win || e.xbutton.x < 0 || e.xbutton.y < 0 || e.xbutton.x >= w || e.xbutton.y >= h))
            break;
    }
    XCloseDisplay(dpy);
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 2 && !std::strcmp(argv[1], "--selftest")) return selftest();
    if (argc == 2 && !std::strcmp(argv[1], "--vigiar")) return watch();
    if (argc == 2 && !std::strcmp(argv[1], "--lista")) {
        for (const Device& d : readDevices())
            std::printf("%s\t%d%%\t%s\n", d.name.c_str(), d.pct, detail(d).c_str());
        return 0;
    }
    if (argc == 7 && !std::strcmp(argv[1], "--anchor"))
        if (const auto a = mixer_anchor::parse(argv[2], argv[3], argv[4], argv[5], argv[6])) return panel(*a);
    std::fprintf(stderr, "uso: nigor-power --anchor X Y W H bottom|top | --vigiar | --lista | --selftest\n");
    return 2;
}

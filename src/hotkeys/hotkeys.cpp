// nigor-hotkeys — reconstrução comportamental (RE) de hotkeys.cpp.
// Mapa: activeWindow/closeActiveWindow/focusAltTabWindow/skipAltTabWindow/
// readPidFile/xErrorHandler + strings de ações/comandos. --list reproduz o
// formato exato do original (verificado por diff). SIGHUP recarrega.
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>

#include <algorithm>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <fcntl.h>
#include <unistd.h>
#include <cerrno>
#include <sys/wait.h>

namespace {
struct Binding {
    std::string combo, action;
    KeyCode kc;
    unsigned int mods;
};
std::vector<Binding> binds;
Display* dpy = nullptr;
Window root = 0;
int problems = 0;
volatile sig_atomic_t reloadFlag = 0;
bool superPressed = false, superConsumed = false;
Atom aClientList, aActive, aWmDelete, aWmProtocols;

std::string userConfPath() {
    const char* env = getenv("NIGOR_USER_CONF");
    if (env && *env) return env;
    std::string home = getenv("HOME") ? getenv("HOME") : "";
    return home + "/.config/nigor/shortcuts.conf";
}

unsigned int modMask(const std::string& m) {
    if (m == "ctrl") return ControlMask;
    if (m == "alt") return Mod1Mask;
    if (m == "shift") return ShiftMask;
    if (m == "super") return Mod4Mask;
    if (m == "altgr") return Mod5Mask;
    if (m == "mod1") return Mod1Mask;
    if (m == "mod2") return Mod2Mask;
    if (m == "mod3") return Mod3Mask;
    if (m == "mod4") return Mod4Mask;
    if (m == "mod5") return Mod5Mask;
    return 0xFFFFFFFF;
}

KeyCode keyFor(const std::string& name) {
    std::string n = name;
    if (n == "super") n = "Super_L";
    if (n == "alt") n = "Alt_L";
    if (n == "ctrl") n = "Control_L";
    if (n == "shift") n = "Shift_L";
    if (n.size() == 1) n = std::string(1, (char)tolower((unsigned char)n[0]));
    KeySym ks = XStringToKeysym(n.c_str());
    if (ks == NoSymbol) ks = XStringToKeysym(name.c_str());
    if (ks == NoSymbol) return 0;
    return XKeysymToKeycode(dpy, ks);
}

void parseLine(const std::string& line) {
    size_t eq = line.find('=');
    if (eq == std::string::npos) return;
    std::string combo = line.substr(0, eq);
    std::string action = line.substr(eq + 1);
    // remover CR/LF/espaços em qualquer lado (ficheiros com CRLF)
    auto trim = [](std::string& x) {
        size_t a = x.find_first_not_of(" \t\r\n");
        size_t b = x.find_last_not_of(" \t\r\n");
        x = a == std::string::npos ? "" : x.substr(a, b - a + 1);
    };
    trim(action);
    trim(combo);
    size_t s = combo.find_first_not_of(" \t");
    size_t e = combo.find_last_not_of(" \t");
    if (s == std::string::npos || action.empty()) return;
    combo = combo.substr(s, e - s + 1);

    unsigned int mods = 0;
    std::string keyName;
    size_t pos = 0;
    std::vector<std::string> parts;
    while (pos <= combo.size()) {
        size_t p = combo.find('+', pos);
        if (p == std::string::npos) p = combo.size();
        parts.push_back(combo.substr(pos, p - pos));
        pos = p + 1;
    }
    keyName = parts.back();
    for (size_t i = 0; i + 1 < parts.size(); i++) {
        unsigned int m = modMask(parts[i]);
        if (m == 0xFFFFFFFF) {
            fprintf(stderr, "nigor-hotkeys: modificador desconhecido '%s' em '%s'\n",
                    parts[i].c_str(), combo.c_str());
            problems++;
            return;
        }
        mods |= m;
    }
    KeyCode kc = keyFor(keyName);
    if (!kc) {
        fprintf(stderr, "nigor-hotkeys: tecla desconhecida '%s' em '%s'\n",
                keyName.c_str(), combo.c_str());
        problems++;
        return;
    }
    binds.push_back({combo, action, kc, mods});
}

void loadBindings() {
    binds.clear();
    problems = 0;
    const char* sys = "/nigor/etc/nigor/shortcuts.conf";
    std::string user = userConfPath();
    for (int pass = 0; pass < 2; pass++) {
        const char* path = pass == 0 ? sys : user.c_str();
        FILE* f = fopen(path, "r");
        if (!f) continue;
        char line[512];
        std::vector<std::pair<std::string, std::string>> userLines;
        while (fgets(line, sizeof line, f)) {
            char* p = line;
            while (*p == ' ' || *p == '\t') p++;
            if (*p == '#' || *p == '\n' || !*p) continue;
            std::string l(p);
            size_t eq = l.find('=');
            if (eq == std::string::npos) continue;
            std::string combo = l.substr(0, eq);
            // trim combo
            size_t a = combo.find_first_not_of(" \t");
            size_t b = combo.find_last_not_of(" \t");
            if (a == std::string::npos) continue;
            combo = combo.substr(a, b - a + 1);
            userLines.emplace_back(combo, l);
        }
        fclose(f);
        for (auto& [combo, full] : userLines) {
            // override: remover binding existente do mesmo combo
            for (size_t i = 0; i < binds.size(); i++)
                if (binds[i].combo == combo) {
                    binds.erase(binds.begin() + (long)i);
                    break;
                }
            parseLine(full);
        }
    }
    std::sort(binds.begin(), binds.end(),
              [](const Binding& a, const Binding& b) { return a.combo < b.combo; });
}

void grabAll(bool on) {
    XUngrabKeyboard(dpy, CurrentTime);
    for (auto& b : binds) {
        if (on) {
            unsigned int extras[] = {0, Mod2Mask, LockMask, Mod2Mask | LockMask};
            for (unsigned int x : extras)
                XGrabKey(dpy, b.kc, b.mods | x, root, True, GrabModeAsync,
                         GrabModeAsync);
        } else {
            unsigned int extras[] = {0, Mod2Mask, LockMask, Mod2Mask | LockMask};
            for (unsigned int x : extras)
                XUngrabKey(dpy, b.kc, b.mods | x, root);
        }
    }
    XSync(dpy, False);
}

Window activeWindow() {
    Atom got; int fmt; unsigned long n, after; unsigned char* p = nullptr;
    Window w = 0;
    if (XGetWindowProperty(dpy, root, aActive, 0, 1, False, XA_WINDOW, &got,
                           &fmt, &n, &after, &p) == Success && p && n)
        w = *(Window*)p;
    if (p) XFree(p);
    return w;
}

std::vector<Window> clientList() {
    std::vector<Window> out;
    Atom got; int fmt; unsigned long n, after; unsigned char* p = nullptr;
    if (XGetWindowProperty(dpy, root, aClientList, 0, 256, False, XA_WINDOW,
                           &got, &fmt, &n, &after, &p) == Success && p) {
        auto* ws = (Window*)p;
        out.assign(ws, ws + n);
        XFree(p);
    }
    return out;
}

bool skipAltTabWindow(Window w) {
    XWindowAttributes wa{};
    if (!XGetWindowAttributes(dpy, w, &wa)) return true;
    if (wa.override_redirect || wa.map_state != IsViewable) return true;
    return false;
}

void focusAltTabWindow(bool reverse) {
    auto list = clientList();
    if (list.empty()) return;
    Window cur = activeWindow();
    int idx = -1;
    for (size_t i = 0; i < list.size(); i++)
        if (list[i] == cur) idx = (int)i;
    int n = (int)list.size();
    for (int step = 0; step < n; step++) {
        idx = (idx + (reverse ? -1 : 1) + n) % n;
        if (!skipAltTabWindow(list[idx])) break;
    }
    XEvent ev{};
    ev.xclient.type = ClientMessage;
    ev.xclient.window = list[idx];
    ev.xclient.message_type = aActive;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = 2;  // pedido do utilizador (como a barra)
    ev.xclient.data.l[1] = CurrentTime;
    XSendEvent(dpy, root, False, SubstructureRedirectMask | SubstructureNotifyMask, &ev);
    XFlush(dpy);
}

void closeActiveWindow() {
    Window w = activeWindow();
    if (!w) return;
    Atom got; int fmt; unsigned long n, after; unsigned char* p = nullptr;
    if (XGetWindowProperty(dpy, w, aWmProtocols, 0, 32, False, XA_ATOM, &got,
                           &fmt, &n, &after, &p) == Success && p) {
        auto* atoms = (Atom*)p;
        bool hasDelete = false;
        for (unsigned long i = 0; i < n; i++)
            if (atoms[i] == aWmDelete) hasDelete = true;
        XFree(p);
        if (hasDelete) {
            XEvent ev{};
            ev.xclient.type = ClientMessage;
            ev.xclient.window = w;
            ev.xclient.message_type = aWmProtocols;
            ev.xclient.format = 32;
            ev.xclient.data.l[0] = (long)aWmDelete;
            ev.xclient.data.l[1] = CurrentTime;
            XSendEvent(dpy, w, False, NoEventMask, &ev);
            XFlush(dpy);
            return;
        }
    }
    XKillClient(dpy, w);
}

void runAction(const std::string& action) {
    const char* cmd = nullptr;
    std::string buf;
    if (action == "menu") cmd = "/nigor/bin/nigor-menu open";
    else if (action == "terminal") cmd = "/usr/bin/xterm";
    else if (action == "files") cmd = "/nigor/bin/nigor-files";
    else if (action == "browser") cmd = "/nigor/bin/nigor-browser";
    else if (action == "settings") cmd = "/nigor/bin/nigor-settings";
    else if (action == "monitor") cmd = "/nigor/bin/nigor-monitor";
    else if (action == "mixer") cmd = "/nigor/bin/nigor-mixer";
    else if (action == "network") cmd = "/nigor/bin/nigor-network";
    else if (action == "close") { closeActiveWindow(); return; }
    else if (action == "alt_tab") { focusAltTabWindow(false); return; }
    else if (action == "screenshot")
        cmd = "import -window root /tmp/nigor-screenshot-$(date +%s).png";
    else if (action == "reboot") cmd = "systemctl reboot";
    else if (action == "poweroff") cmd = "systemctl poweroff";
    else if (action == "lock") cmd = "xdg-screensaver lock 2>/dev/null || xset s activate";
    else cmd = action.c_str();  // comando de shell arbitrário
    buf = cmd;
    if (fork() == 0) {
        execl("/bin/sh", "sh", "-c", buf.c_str(), (char*)nullptr);
        _exit(127);
    }
}

// Toggle do menu Iniciar, como a tecla Windows: procura o menu mapeado e
// manda-lhe Escape; se nao existir, garante que a barra esta visivel e abre-o.
Window findMappedMenu() {
    Window rr = None, pr = None, *children = nullptr;
    unsigned int count = 0;
    if (!XQueryTree(dpy, root, &rr, &pr, &children, &count)) return None;
    Window found = None;
    for (unsigned int i = 0; i < count && found == None; ++i) {
        XClassHint hint{};
        if (!XGetClassHint(dpy, children[i], &hint)) continue;
        const bool isMenu = hint.res_name && !strcmp(hint.res_name, "nigor-menu");
        if (hint.res_name) XFree(hint.res_name);
        if (hint.res_class) XFree(hint.res_class);
        if (!isMenu) continue;
        XWindowAttributes attrs{};
        if (XGetWindowAttributes(dpy, children[i], &attrs) && attrs.map_state == IsViewable)
            found = children[i];
    }
    if (children) XFree(children);
    return found;
}

void setShowRequest(unsigned long v) {
    const Atom a = XInternAtom(dpy, "_NIGOR_BAR_SHOW", False);
    XChangeProperty(dpy, root, a, XA_CARDINAL, 32, PropModeReplace,
                    reinterpret_cast<unsigned char*>(&v), 1);
    XFlush(dpy);
}

void revealBar() {
    const Atom a = XInternAtom(dpy, "_NIGOR_BAR_SHOW", False);
    unsigned long v = 1;
    XChangeProperty(dpy, root, a, XA_CARDINAL, 32, PropModeReplace,
                    reinterpret_cast<unsigned char*>(&v), 1);
    XFlush(dpy);
}

void toggleStartMenu() {
    if (const Window menu = findMappedMenu()) {
        XKeyEvent ke{};
        ke.type = KeyPress; ke.display = dpy; ke.window = menu; ke.root = root;
        ke.subwindow = None; ke.time = CurrentTime;
        ke.x = ke.y = ke.x_root = ke.y_root = 0;
        ke.same_screen = True;
        ke.keycode = XKeysymToKeycode(dpy, XK_Escape);
        ke.state = 0;
        XSendEvent(dpy, menu, True, KeyPressMask, reinterpret_cast<XEvent*>(&ke));
        setShowRequest(0);   // fecha o menu: a barra pode voltar a esconder-se
        XFlush(dpy);
        return;
    }
    revealBar();   // sem barra visivel, o menu abria sozinho
    runAction("menu");
}

int readPidFile() {
    FILE* f = fopen("/tmp/nigor-hotkeys.pid", "r");
    if (!f) return -1;
    int pid = -1;
    if (fscanf(f, "%d", &pid) != 1) pid = -1;
    fclose(f);
    return pid;
}

void sigHup(int) { reloadFlag = 1; }
int xerr(Display*, XErrorEvent*) { return 0; }

void printList() {
    printf("Atalhos do NigorOS (%zu entradas)\n", binds.size());
    for (auto& b : binds)
        printf("  %-18s -> %-25s keycode=%u mods=0x%x\n", b.combo.c_str(),
               b.action.c_str(), (unsigned)b.kc, b.mods);
    printf("%d problema(s)\n", problems);
}
}  // namespace

// Colhe filhos terminados (fork+execl fire-and-forget): sem isto cada spawn
// deixa um zombie até ao fim da sessão.
static void reapChildren() {
    const int saved = errno;
    while (waitpid(-1, nullptr, WNOHANG) > 0) {}
    errno = saved;
}

int main(int argc, char** argv) {
    bool listOnly = argc > 1 && !strcmp(argv[1], "--list");
    dpy = XOpenDisplay(nullptr);
    if (!dpy) {
        fprintf(stderr, "nigor-hotkeys: sem display\n");
        return 1;
    }
    root = RootWindow(dpy, DefaultScreen(dpy));
    aClientList = XInternAtom(dpy, "_NET_CLIENT_LIST", False);
    aActive = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);
    aWmDelete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    aWmProtocols = XInternAtom(dpy, "WM_PROTOCOLS", False);
    loadBindings();
    if (listOnly) { printList(); return 0; }

    int old = readPidFile();
    if (old > 0 && old != getpid() && kill(old, 0) == 0) {
        fprintf(stderr, "nigor-hotkeys: já em execução (pid %d)\n", old);
        return 0;
    }
    if (FILE* f = fopen("/tmp/nigor-hotkeys.pid", "w")) {
        fprintf(f, "%d\n", getpid());
        fclose(f);
    }
    signal(SIGHUP, sigHup);
    XSetErrorHandler(xerr);
    XSelectInput(dpy, root, KeyPressMask | KeyReleaseMask);
    grabAll(true);

    while (XPending(dpy)) { XEvent drain; XNextEvent(dpy, &drain); }
    for (;;) {
        reapChildren();
        XEvent ev;
        XNextEvent(dpy, &ev);
        if (reloadFlag) {
            reloadFlag = 0;
            grabAll(false);
            loadBindings();
            grabAll(true);
            continue;
        }
        if (ev.type == KeyPress) {
            unsigned int mods = ev.xkey.state &
                (ShiftMask | ControlMask | Mod1Mask | Mod4Mask | Mod5Mask);
            for (auto& b : binds)
                if (b.kc == ev.xkey.keycode &&
                    (b.mods & ~ShiftMask) == (mods & ~ShiftMask) &&
                    (!(b.mods & ShiftMask) || (mods & ShiftMask))) {
                    if (b.action == "alt_tab")
                        focusAltTabWindow((bool)(mods & ShiftMask));
                    else {
                        if (b.combo == "super") {
                            superPressed = true;
                            superConsumed = false;
                            continue;
                        }
                        superConsumed = true;
                        runAction(b.action);
                    }
                    break;
                }
            if (mods & Mod4Mask) superConsumed = true;
        }
        if (ev.type == KeyRelease) {
            KeyCode superLc = XKeysymToKeycode(dpy, XK_Super_L);
            if (superPressed && ev.xkey.keycode == superLc) {
                superPressed = false;
                if (!superConsumed) {
                    fprintf(stderr, "nigor-hotkeys: super sozinho → toggle menu\n");
                    toggleStartMenu();
                } else {
                    fprintf(stderr, "nigor-hotkeys: super sozinho ignorado (premido com mais teclas)\n");
                }
                superConsumed = false;
            }
        }
    }
}

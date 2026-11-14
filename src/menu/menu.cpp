#include "../ui/display_geometry.h"
#include "../ui/appearance.h"
// nigor-menu — reconstrução comportamental (RE) de menu.cpp.
// Mapa: drawMenu(int)/paintConfirm/updateMenuMetrics/hexColor + grabs de
// teclado/rato, double-buffer (XCreatePixmap/XCopyArea), itens e comandos
// extraídos das strings do ELF. --probe: sem grabs, mapeia, desenha, sai.
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include "ember.h"
#include "screenshot_shortcuts.h"

#include <cstdio>
#include <fstream>
#include <iterator>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sstream>
#include <vector>
#include <sys/vfs.h>
#include <linux/magic.h>

#include <unistd.h>

namespace {

constexpr const char* kBg = ember::surface;
constexpr const char* kStrong = ember::raised;
constexpr const char* kBorder = ember::border;
constexpr const char* kText = ember::text;
constexpr const char* kMuted = ember::muted;
constexpr const char* kAccent = ember::wine;
constexpr const char* kAccentSoft = ember::fire;

struct Item {
    const char* label;
    const char* cmd;   // NULL = linha separadora; "" = ação de energia
    int kind;          // 0 exec, 1 reboot, 2 poweroff
    int icon;
};
// Menu reduzido a pedido do utilizador; os programas continuam instalados.
const Item allItems[] = {
    {"Terminal", "/usr/bin/xterm", 0, 0},
    {"Browser", "/nigor/bin/nigor-browser", 0, 1},
    {"Calculadora", "/nigor/bin/nigor-calculator", 0, 4},
    {"Ficheiros", "/usr/bin/pcmanfm", 0, 2},
    {"Editor", "/usr/bin/l3afpad", 0, 3},
    {"Monitor Sistema", "/nigor/bin/nigor-monitor", 0, 4},
    // Entrada que já existia no binário instalado (a razão de o fonte não o reproduzir).
    {"CyberSafe Assistant", "/usr/bin/cybersafe-assistant-linux-lite", 0, 8},
    // Fonte bitmap iso8859-1: o "ç" vai em Latin-1.
    {"Centro de Seguran\xe7" "a", "/nigor/bin/nigor-security-center", 0, 8},
    {"Definicoes", "/nigor/bin/nigor-settings", 0, 5},
    {"", nullptr, 0, 0},
    {"Reiniciar", "systemctl reboot", 1, 7},
    {"Desligar", "systemctl poweroff", 2, 7},
};
std::vector<Item> items;
int itemCount() { return static_cast<int>(items.size()); }

std::string decodeMountField(std::string value) {
    const std::pair<const char*,char> escapes[]={{"\\040",' '},{"\\011",'\t'},
                                                 {"\\012",'\n'},{"\\134",'\\'}};
    for (const auto& escape:escapes) {
        std::size_t at=0;
        while ((at=value.find(escape.first,at))!=std::string::npos) {
            value.replace(at,4,1,escape.second);
            ++at;
        }
    }
    return value;
}

bool hasArchisoBootMount(const std::string& mountInfo) {
    std::istringstream lines(mountInfo);
    std::string line;
    while (std::getline(lines,line)) {
        const std::size_t separator=line.find(" - ");
        if (separator==std::string::npos) continue;
        std::istringstream fields(line.substr(0,separator));
        std::string field,mountPoint;
        for (int index=0;index<=4;++index) {
            if (!(fields>>field)) { mountPoint.clear(); break; }
            if (index==4) mountPoint=decodeMountField(field);
        }
        if (mountPoint=="/run/archiso/bootmnt") return true;
    }
    return false;
}

bool isArchisoLive(const std::string& commandLine,const std::string& mountInfo,
                   bool overlayRoot) {
    std::istringstream args(commandLine);
    std::string token;
    bool hasBase=false;
    while (args>>token)
        if (token.rfind("archisobasedir=",0)==0 && token.size()>15) hasBase=true;
    return hasBase && overlayRoot && hasArchisoBootMount(mountInfo);
}

bool detectArchisoLive() {
    std::ifstream cmdFile("/proc/cmdline"),mountFile("/proc/self/mountinfo");
    if (!cmdFile || !mountFile) return false;
    std::string commandLine((std::istreambuf_iterator<char>(cmdFile)),{});
    std::string mountInfo((std::istreambuf_iterator<char>(mountFile)),{});
    struct statfs rootFs{};
    const bool overlayRoot=::statfs("/",&rootFs)==0 &&
        static_cast<unsigned long>(rootFs.f_type)==static_cast<unsigned long>(OVERLAYFS_SUPER_MAGIC);
    return isArchisoLive(commandLine,mountInfo,overlayRoot);
}

std::vector<Item> itemsFor(bool /* live */) { return {std::begin(allItems),std::end(allItems)}; }

int nextSelectable(int current,int direction) {
    const int count=itemCount();
    if (!count) return -1;
    int index=current;
    for (int tried=0;tried<count;++tried) {
        if (direction>0) index=(index<0 || index>=count-1)?0:index+1;
        else index=(index<=0)?count-1:index-1;
        if (*items[index].label) return index;
    }
    return -1;
}

Display* dpy = nullptr;
Window win = 0, root = 0;
GC gc = 0;
int scr = 0;
unsigned long cBg, cStrong, cBorder, cText, cMuted, cAccent, cAccentSoft;
XFontStruct* font = nullptr;
int mw = 220, mh = 0, rowH = 0, padX = 10, firstVisible=0;
int visibleRows() { return std::max(1,(mh-100)/std::max(1,rowH)); }
int sel = -1;
int confirmItem = -1;   // >=0 => ecrã de confirmação
bool probe = false;
Atom aScreenshotRegistry, aScreenshotRequest, aScreenshotComplete;
Window capturePeer = None;
bool capturePending = false, peerGone = false;
long captureToken = 0;

int xError(Display* display, XErrorEvent* ev) {
    if (ev->error_code == BadWindow) {
        if (ev->resourceid == capturePeer) peerGone = true;
        return 0; // the dispatcher may exit during discovery/completion
    }
    char message[128];
    XGetErrorText(display, ev->error_code, message, sizeof message);
    fprintf(stderr, "nigor-menu: X11 %s (request=%u)\n", message, ev->request_code);
    return 0;
}

bool grabMenu() {
    const int keyboardStatus = XGrabKeyboard(dpy, root, True, GrabModeAsync,
                                             GrabModeAsync, CurrentTime);
    if (keyboardStatus != GrabSuccess) {
        fprintf(stderr, "nigor-menu: keyboard grab status=%d\n", keyboardStatus);
        return false;
    }
    int pointerStatus = AlreadyGrabbed;
    // The taskbar starts us on ButtonPress; its implicit pointer grab lasts
    // until release. The WM may also process that release asynchronously after
    // the server button state is clear. Allow 200 ms for that handoff, or up to
    // two seconds while a button is held; never proceed without a valid grab.
    for (int attempt = 0; attempt < 200; ++attempt) {
        pointerStatus = XGrabPointer(dpy, root, True,
            ButtonPressMask | PointerMotionMask, GrabModeAsync, GrabModeAsync,
            None, None, CurrentTime);
        if (pointerStatus != AlreadyGrabbed) break;
        Window rr, child; int rx, ry, wx, wy; unsigned int buttons = 0;
        const bool held = XQueryPointer(dpy, root, &rr, &child, &rx, &ry,
            &wx, &wy, &buttons) &&
            (buttons & (Button1Mask | Button2Mask | Button3Mask |
                        Button4Mask | Button5Mask));
        if (!held && attempt >= 20) break;
        usleep(10000);
    }
    if (pointerStatus != GrabSuccess) {
        fprintf(stderr, "nigor-menu: pointer grab status=%d\n", pointerStatus);
        XUngrabKeyboard(dpy, CurrentTime);
        return false;
    }
    XSetInputFocus(dpy, win, RevertToParent, CurrentTime);
    return true;
}

bool requestScreenshot(const XKeyEvent& key) {
    Atom type = None; int format = 0;
    unsigned long count = 0, after = 0;
    unsigned char* data = nullptr;
    const unsigned long limit = 2 + 3 * screenshot_shortcuts::maxBindings;
    Window peer = None;
    bool matched = false;
    const unsigned int mods = key.state & screenshot_shortcuts::modifierMask;
    const int status = XGetWindowProperty(dpy, root, aScreenshotRegistry,
        0, static_cast<long>(limit), False, XA_CARDINAL,
        &type, &format, &count, &after, &data);
    if (status == Success && type == XA_CARDINAL && format == 32 && data &&
        count >= 2 && count <= limit && (count - 2) % 3 == 0 && after == 0) {
        const auto* values = reinterpret_cast<const unsigned long*>(data);
        if (values[0] == screenshot_shortcuts::version) {
            peer = static_cast<Window>(values[1]);
            for (unsigned long i = 2; i < count; i += 3)
                if (values[i] == key.keycode && values[i + 1] == mods &&
                    (values[i + 2] == screenshot_shortcuts::Full ||
                     values[i + 2] == screenshot_shortcuts::Region))
                    matched = true;
        }
    }
    if (data) XFree(data);
    if (!matched || !peer) return false;
    capturePeer = peer;
    peerGone = false;
    XWindowAttributes attrs{};
    if (!XGetWindowAttributes(dpy, peer, &attrs)) return false;
    XClassHint hint{};
    const bool hasClass = XGetClassHint(dpy, peer, &hint) != 0;
    const bool dispatcher = hasClass && hint.res_name && hint.res_class &&
        !strcmp(hint.res_name, "nigor-screenshot-dispatcher") &&
        !strcmp(hint.res_class, "NigorHotkeys");
    if (hint.res_name) XFree(hint.res_name);
    if (hint.res_class) XFree(hint.res_class);
    if (!dispatcher) return false;
    XSelectInput(dpy, peer, attrs.your_event_mask | StructureNotifyMask);
    XSync(dpy, False);
    if (peerGone) return false;
    captureToken = (captureToken + 1) & 0x7fffffff;
    if (!captureToken) captureToken = 1;
    capturePending = true;
    // Region selection needs the pointer/keyboard too. Keep our window mapped
    // while yielding both grabs, and suppress menu actions until completion.
    XUngrabPointer(dpy, CurrentTime);
    XUngrabKeyboard(dpy, CurrentTime);
    XSync(dpy, False);
    XEvent ev{};
    ev.xclient.type = ClientMessage;
    ev.xclient.window = peer;
    ev.xclient.message_type = aScreenshotRequest;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = static_cast<long>(win);
    ev.xclient.data.l[1] = key.keycode;
    ev.xclient.data.l[2] = mods;
    ev.xclient.data.l[3] = captureToken;
    ev.xclient.data.l[4] = screenshot_shortcuts::version;
    XSendEvent(dpy, peer, False, NoEventMask, &ev);
    XFlush(dpy);
    return true;
}

bool finishScreenshot() {
    capturePending = false;
    const bool grabbed = grabMenu();
    if (!grabbed) fprintf(stderr, "nigor-menu: nao foi possivel retomar os grabs apos captura\n");
    return grabbed;
}

std::string cfg(const std::string& key) { return nigor_appearance::setting(key=="height" || key=="position" ? "taskbar" : "appearance",key); }

unsigned long hexColor(const char* hex, unsigned long fb) {
    XColor p{};
    Colormap cm = DefaultColormap(dpy, scr);
    if (XParseColor(dpy, cm, hex, &p) && XAllocColor(dpy, cm, &p))
        return p.pixel;
    return fb;
}

void updateMenuMetrics() {
    rowH = std::max(34,font->ascent + font->descent + 16);
    int widest = 90;
    for (auto& it : items)
        if (*it.label)
            widest = widest > XTextWidth(font, it.label, strlen(it.label))
                         ? widest
                         : XTextWidth(font, it.label, strlen(it.label));
    mw = std::max(286,widest + 2 * padX + 72);
    mh = itemCount() * rowH + 100;
}

void drawItem(Pixmap buf, int i, int y) {
    if (!*items[i].label) {
        XSetForeground(dpy, gc, cBorder);
        XDrawLine(dpy, buf, gc, 8, y + rowH / 2, mw - 8, y + rowH / 2);
        return;
    }
    bool on = i == sel;
    if (on) {
        ember::rounded(dpy,buf,gc,8,y+2,mw-16,rowH-4,6,cStrong);
        XSetForeground(dpy, gc, cAccent);
        XFillRectangle(dpy, buf, gc, 4, y, 3, rowH);
    }
    ember::icon(dpy,buf,gc,items[i].icon,18,y+(rowH-16)/2,on?cAccentSoft:cMuted);
    XSetForeground(dpy, gc, on ? cText : cMuted);
    XDrawString(dpy, buf, gc, 48, y + (rowH+font->ascent-font->descent)/2,
                items[i].label, strlen(items[i].label));
}

void revealSelection() { if(sel<0)return;firstVisible=std::clamp(firstVisible,std::max(0,sel-visibleRows()+1),sel); }
void drawMenu() {
    firstVisible=std::clamp(firstVisible,0,std::max(0,itemCount()-visibleRows()));
    Pixmap buf = XCreatePixmap(dpy, win, mw, mh, DefaultDepth(dpy, scr));
    XSetForeground(dpy, gc, cBg);
    XFillRectangle(dpy, buf, gc, 0, 0, mw, mh);
    XSetForeground(dpy, gc, cBorder);
    XDrawRectangle(dpy, buf, gc, 0, 0, mw - 1, mh - 1);
    if (confirmItem < 0) {
        ember::rounded(dpy,buf,gc,12,12,mw-24,58,8,cStrong);
        ember::mark(dpy,buf,gc,26,29,cAccentSoft);
        XSetForeground(dpy,gc,cText);
        XDrawString(dpy,buf,gc,52,36,"NigorOS",7);
        XSetForeground(dpy,gc,cMuted);
        XDrawString(dpy,buf,gc,52,55,"Seu proximo passo.",17);
        int y = 78;
        for (int i = firstVisible; i < std::min(itemCount(),firstVisible+visibleRows()); i++, y += rowH) drawItem(buf, i, y);
        XSetForeground(dpy,gc,cMuted);
        XDrawString(dpy,buf,gc,16,mh-9,"Enter abre  |  Esc fecha",23);
    } else {
        const char* q = items[confirmItem].kind == 1
                            ? "Reiniciar o NigorOS?"
                            : "Desligar o NigorOS?";
        XSetForeground(dpy, gc, cText);
        XDrawString(dpy, buf, gc, padX, mh / 2 - 6, q, strlen(q));
        XSetForeground(dpy, gc, cAccentSoft);
        const char* h = "S confirmar   N/Esc cancelar";
        XDrawString(dpy, buf, gc, padX, mh / 2 + 18, h, strlen(h));
    }
    XCopyArea(dpy, buf, win, gc, 0, 0, mw, mh, 0, 0);
    XFreePixmap(dpy, buf);
    XFlush(dpy);
}

void activate(int i) {
    if (i < 0 || i >= itemCount() || !*items[i].label) return;
    if (items[i].kind) {
        confirmItem = i;
        sel = i;
        return;
    }
    if (!probe && fork() == 0) {
        execl("/bin/sh", "sh", "-c", items[i].cmd, (char*)nullptr);
        _exit(127);
    }
    if (probe) fprintf(stderr, "probe: ativaria '%s'\n", items[i].label);
    _exit(0);
}

void powerConfirm(bool yes) {
    if (!yes) {
        confirmItem = -1;
        sel = -1;
        return;
    }
    if (!probe && fork() == 0) {
        execl("/bin/sh", "sh", "-c", items[confirmItem].cmd, (char*)nullptr);
        _exit(127);
    }
    _exit(0);
}

int itemAtY(int y) {
    if (y < 78) return -1;
    if(y>=78+visibleRows()*rowH)return -1;
    int i = firstVisible + (y - 78) / rowH;
    if (i < 0 || i >= itemCount() || !*items[i].label) return -1;
    return i;
}

int selftest() {
    int pass=0,fail=0;
    auto check=[&](bool ok,const char* name) {
        std::printf("%s %s\n",ok?"PASS":"FAIL",name);
        if(ok)++pass;else ++fail;
    };
    const std::string liveCmd="BOOT_IMAGE=/vmlinuz archisobasedir=arch archisolabel=NIGOROS";
    const std::string liveMount="36 25 7:0 / /run/archiso/bootmnt ro,nosuid,nodev - iso9660 /dev/sr0 ro\n";
    check(isArchisoLive(liveCmd,liveMount,true),"live requires archiso cmdline, boot mount and overlay root");
    check(!isArchisoLive("root=UUID=123 rw",liveMount,true),"installed cmdline hides installer");
    check(!isArchisoLive(liveCmd,"",true),"cmdline alone is not live");
    check(!isArchisoLive(liveCmd,liveMount,false),"boot mount without overlay root is not live");
    check(!isArchisoLive("archisobasedir=",liveMount,true),"empty archiso base is rejected");
    const auto installed=itemsFor(false),live=itemsFor(true);
    auto hasInstaller=[](const std::vector<Item>& source) {
        for(const auto& item:source) if(std::strcmp(item.label,"Instalar NigorOS")==0)return true;
        return false;
    };
    check(installed.size()==12&&!hasInstaller(installed),"installed menu has 12 rows without installer");
    check(live.size()==12&&!hasInstaller(live),"live menu has 12 rows without installer");
    items=installed;
    check(nextSelectable(8,1)==10&&nextSelectable(11,1)==0,"installed keyboard skips separator and wraps");
    items=live;
    check(nextSelectable(8,1)==10&&nextSelectable(10,-1)==8,"live keyboard skips separator in both directions");
    check(std::strcmp(installed[7].cmd,"/nigor/bin/nigor-security-center")==0&&installed[7].icon==8,
          "Centro de Seguranca no menu com o escudo");
    std::printf("SUMMARY %d PASS %d FAIL\n",pass,fail);
    return fail?1:0;
}

}  // namespace

int main(int argc, char** argv) {
#ifdef NIGOR_MENU_TESTING
    int forcedLive=-1;
#endif
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--selftest")) return selftest();
        if (!strcmp(argv[i], "--probe")) probe = true;
#ifdef NIGOR_MENU_TESTING
        if (!strcmp(argv[i], "--probe-live")) { probe=true; forcedLive=1; }
        if (!strcmp(argv[i], "--probe-installed")) { probe=true; forcedLive=0; }
#endif
    }
    bool live=detectArchisoLive();
#ifdef NIGOR_MENU_TESTING
    if (forcedLive>=0) live=forcedLive!=0;
#endif
    items=itemsFor(live);
    dpy = XOpenDisplay(nullptr);
    if (!dpy) {
        fprintf(stderr, "nigor-menu: sem X\n");
        return 1;
    }
    scr = DefaultScreen(dpy);
    root = RootWindow(dpy, scr);
    XSetErrorHandler(xError);
    aScreenshotRegistry = XInternAtom(dpy, screenshot_shortcuts::registry, False);
    aScreenshotRequest = XInternAtom(dpy, screenshot_shortcuts::request, False);
    aScreenshotComplete = XInternAtom(dpy, screenshot_shortcuts::complete, False);

    std::string fs = cfg("font_size");
    int px = fs.empty() ? 13 : atoi(fs.c_str());
    px = std::clamp(px, 10, 20);
    font = ember::font(dpy,px);
    if (!font) {
        fprintf(stderr, "nigor-menu: sem fonte\n");
        return 1;
    }
    cBg = hexColor(nigor_appearance::light() ? "#FFFFFF" : kBg, BlackPixel(dpy, scr));
    cStrong = hexColor(nigor_appearance::light() ? "#EADFE5" : kStrong, cBg);
    cBorder = hexColor(nigor_appearance::light() ? "#B5A1AC" : kBorder, WhitePixel(dpy, scr));
    cText = hexColor(nigor_appearance::light() ? "#251B20" : kText, WhitePixel(dpy, scr));
    cMuted = hexColor(nigor_appearance::light() ? "#5E4E57" : kMuted, cText);
    const std::string accent = cfg("accent_color");
    cAccent = hexColor(accent.empty() ? kAccent : accent.c_str(), cBorder);
    cAccentSoft = hexColor(nigor_appearance::light() ? "#8F294C" : kAccentSoft, cText);

    updateMenuMetrics();
    int barH = atoi(cfg("height").c_str());
    if (barH <= 0) barH = 30;
    const int naturalW=mw,naturalH=mh;
    const int randrBase=nigor_display::subscribe(dpy);
    const auto initialMonitor=nigor_display::primary(dpy);
    mw=std::min(mw,std::max(1,initialMonitor.w-16));
    mh=std::min(mh,std::max(1,initialMonitor.h-barH-16));
    int x=initialMonitor.x+8;
    int y=initialMonitor.y+(cfg("position")=="top" ? barH+8 : initialMonitor.h-barH-mh-8);
    y=std::max(initialMonitor.y,y);
    XWindowAttributes rootAttrs{};XGetWindowAttributes(dpy,root,&rootAttrs);
    XSelectInput(dpy,root,rootAttrs.your_event_mask|StructureNotifyMask);

    XSetWindowAttributes swa{};
    swa.background_pixel = cBg;
    swa.border_pixel = cBorder;
    swa.override_redirect = True;
    swa.event_mask = ExposureMask | KeyPressMask | ButtonPressMask | PointerMotionMask;
    win = XCreateWindow(dpy, root, x, y, mw, mh, 1, DefaultDepth(dpy, scr),
                        InputOutput, DefaultVisual(dpy, scr),
                        CWBackPixel | CWBorderPixel | CWOverrideRedirect |
                            CWEventMask,
                        &swa);
    XClassHint ch{const_cast<char*>("nigor-menu"),
                  const_cast<char*>("Nigor-menu")};
    XSetClassHint(dpy, win, &ch);
    XStoreName(dpy,win,"NigorOS Menu");
    gc = XCreateGC(dpy, win, 0, nullptr);
    XSetFont(dpy, gc, font->fid);
    XMapRaised(dpy, win);
    if (!probe) {
        if (!grabMenu()) {
            fprintf(stderr, "nigor-menu: nao foi possivel capturar teclado/rato\n");
            return 1;
        }
    }
    drawMenu();
    if (probe) {
        printf("probe: menu mapeado %dx%d com %d itens\n", mw, mh, itemCount());
        XFlush(dpy);
#ifdef NIGOR_MENU_TESTING
        usleep(1500000);
#else
        usleep(400000);
#endif
        return 0;
    }

    for (;;) {
        XEvent ev;
        XNextEvent(dpy, &ev);
        if(nigor_display::changed(dpy,ev,randrBase)) {
            const auto monitor=nigor_display::primary(dpy);
            mw=std::min(naturalW,std::max(1,monitor.w-16));
            mh=std::min(naturalH,std::max(1,monitor.h-barH-16));
            x=monitor.x+8;
            y=monitor.y+(cfg("position")=="top" ? barH+8 : monitor.h-barH-mh-8);
            XMoveResizeWindow(dpy,win,x,std::max(monitor.y,y),mw,mh);drawMenu();
        }
        if (capturePending &&
            ((ev.type == DestroyNotify && ev.xdestroywindow.window == capturePeer) ||
             peerGone)) {
            if (!finishScreenshot()) return 1;
            continue;
        }
        if (ev.type == ClientMessage && capturePending &&
            ev.xclient.window == win && ev.xclient.message_type == aScreenshotComplete &&
            ev.xclient.format == 32 && ev.xclient.data.l[0] == captureToken &&
            ev.xclient.data.l[1] >= screenshot_shortcuts::Finished &&
            ev.xclient.data.l[1] <= screenshot_shortcuts::Busy &&
            ev.xclient.data.l[2] == screenshot_shortcuts::version &&
            static_cast<Window>(ev.xclient.data.l[3]) == capturePeer) {
            if (!finishScreenshot()) return 1;
            continue;
        }
        if (ev.type == Expose) drawMenu();
        if (capturePending) continue;
        if (ev.type == KeyPress) {
            KeySym ks = XLookupKeysym(&ev.xkey, 0);
            if (ks != XK_Escape && requestScreenshot(ev.xkey)) continue;
            if (confirmItem >= 0) {
                if (ks == XK_s || ks == XK_S || ks == XK_Return)
                    powerConfirm(true);
                else
                    powerConfirm(false);
                drawMenu();
                continue;
            }
            if (ks == XK_Escape) return 0;
            if (ks == XK_Up) {
                sel = nextSelectable(sel,-1); revealSelection();
                drawMenu();
            }
            if (ks == XK_Down) {
                sel = nextSelectable(sel,1); revealSelection();
                drawMenu();
            }
            if (ks == XK_Return && sel >= 0) {
                activate(sel);
                drawMenu();
            }
        }
        if (ev.type == MotionNotify && confirmItem < 0) {
            int localX=0,localY=0; Window child=0;
            XTranslateCoordinates(dpy,root,win,ev.xmotion.x_root,ev.xmotion.y_root,&localX,&localY,&child);
            int hover=localX>=0 && localX<mw ? itemAtY(localY) : -1;
            if(hover!=sel) {sel=hover;drawMenu();}
        }
        if (ev.type == ButtonPress) {
            if(ev.xbutton.button==Button4 || ev.xbutton.button==Button5) {
                firstVisible=std::clamp(firstVisible+(ev.xbutton.button==Button5?1:-1),0,
                    std::max(0,itemCount()-visibleRows()));sel=-1;drawMenu();continue;
            }
            if (confirmItem >= 0) {
                powerConfirm(false);
                drawMenu();
                continue;
            }
            int localX=0,localY=0; Window child=0;
            XTranslateCoordinates(dpy,root,win,ev.xbutton.x_root,ev.xbutton.y_root,&localX,&localY,&child);
            int i = localX>=0 && localX<mw ? itemAtY(localY) : -1;
            if (i >= 0) {
                sel = i;
                activate(i);
            } else
                return 0;
            drawMenu();
        }
    }
}

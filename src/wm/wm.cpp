#include "../ui/display_geometry.h"
#include "../ui/appearance.h"
// nigor-wm — reconstrução comportamental (RE) de wm.cpp.
// Inventário de funções do original (nm): frameWindow/frameByAnyWindow/
// frameExistingWindows/unframeWindow, drawFrameTitle/titleBaseline/
// redrawFrameBorders, beginResize/updateResize/endResize/resizeEdgesAt/
// cursorForResizeEdges/setResizeCursor/applyFrameGeometry/layoutDecorations,
// toggleMaximize/applyMaximized/saveRestoreGeometry/restoreFromMaximize/
// maxAreaY/maxAreaH, minimizeWindow/restoreWindow/removeMinimized/
// restoreLastMinimized/setWMState, setActiveWindow/getFocusedClient/
// focusNextVisible, closeClient, updateClientList, readBarVisibility,
// loadWmConfig/applyWmConfig/applyWmFont/onConfigHup, shouldSkip, hexColor.
// Diferença face ao original: reflow NATIVO em mudança de ecrã (o objetivo
// do Flow/wm-sync passa a ser redundante). --selftest testa a geometria
// pura sem X; nunca correr um 2.º WM numa sessão com WM ativo (SIGHUP sim).
#include <cstdint>
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/extensions/shape.h>
#include <X11/extensions/Xfixes.h>
#include "ember.h"
#include "liquid.h"
#include "text.h"

#include <algorithm>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstdarg>
#include <cstring>
#include <map>
#include <set>
#include <dirent.h>
#include <fstream>
#include <fcntl.h>
#include <sys/wait.h>
#include <string>
#include <vector>

#include <unistd.h>
#include <poll.h>

namespace {

// ---------- geometria pura (testável sem X) ----------
constexpr int EDGE_NONE = 0, EDGE_TOP = 1, EDGE_BOTTOM = 2, EDGE_LEFT = 4,
              EDGE_RIGHT = 8;
constexpr int GRAB = 6;  // espessura da zona de resize
constexpr int GRIP_IN = 1;  // px do anel por dentro do frame (borda do ecrã em janelas maximizadas)
constexpr int TITLE_BUTTON_WIDTH = 24;

int titleButtonAt(int width, int border, int titleHeight, int x, int y) {
    if (y < border || y >= border + titleHeight || x >= width - border)
        return -1;
    int start = width - border - 3 * TITLE_BUTTON_WIDTH;
    return x < start ? -1 : (x - start) / TITLE_BUTTON_WIDTH;
}


int resizeEdgesAt(int fw, int fh, int tbh, int bw, int x, int y) {
    (void)tbh;
    int e = EDGE_NONE;
    if (x < bw + GRAB) e |= EDGE_LEFT;
    if (x >= fw - bw - GRAB) e |= EDGE_RIGHT;
    if (y < bw + GRAB) e |= EDGE_TOP;
    if (y >= fh - bw - GRAB) e |= EDGE_BOTTOM;
    return e;
}

// área de trabalho com barra em baixo visível/oculta
int maxAreaY(int screenH, int barH, bool barTop, bool hidden) {
    (void)screenH;
    if (hidden) return 0;
    return barTop ? barH : 0;
}
int maxAreaH(int screenH, int barH, bool hidden) {
    return hidden ? screenH : screenH - barH;
}

// título: baseline centrada na barra de título
int titleBaselineFor(int tbh, int fontH) {
    return (tbh + fontH) / 2 - 2;
}

// clamp de janela ao ecrã (mínimo visível)
void clampPos(int& x, int& y, int w, int sw, int sh) {
    if (x > sw - 60) x = sw - 60;
    if (y > sh - 40) y = sh - 40;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    (void)w;
}

// Um frame maior que o ecrã esconde os seus próprios botões e a barra de
// título; alguns clientes (Electron em resolução partilhada) pedem isso.
void clampSize(int& w, int& h, int sw, int sh) {
    if (w > sw) w = sw;
    if (h > sh) h = sh;
}

// Janela sem posição pedida: cascata limitada, para não tapar a anterior.
void cascadePos(int slot, int top, int& x, int& y) {
    slot %= 8;
    x = 40 + slot * 28;
    y = top + 40 + slot * 28;
}

// _NET_WM_MOVERESIZE: direção pedida pela aplicação -> arestas; 8 = mover.
int edgesForMoveResize(long dir) {
    static const int map[8] = {EDGE_TOP | EDGE_LEFT, EDGE_TOP, EDGE_TOP | EDGE_RIGHT,
                               EDGE_RIGHT, EDGE_BOTTOM | EDGE_RIGHT, EDGE_BOTTOM,
                               EDGE_BOTTOM | EDGE_LEFT, EDGE_LEFT};
    return dir >= 0 && dir < 8 ? map[dir] : -1;
}

// Posição vertical de uma janela para caber na área livre da barra.
int yClearOfBar(int y, int h, int areaY, int areaH) {
    return std::max(areaY, std::min(y, areaY + areaH - h));
}

// ---------- estado ----------
struct Frame {
    Window frame = 0, client = 0;
    Window grip = 0;  // anel invisível à volta do frame: redimensiona sem borda
    int x = 0, y = 0, w = 0, h = 0;      // geometria do FRAME
    bool maximized = false, minimized = false;
    Time minimizedAt = 0;  // hora X da minimização (PropertyNotify do WM_STATE); 0 = desconhecida
    int rx = 0, ry = 0, rw = 0, rh = 0;  // geometria restaurável (client)
    unsigned long ignoreUnmaps = 0;
    int barShift = 0;  // px que a barra visível empurrou a janela; desfeito ao esconder
    bool bare = false;  // a aplicação desenha a sua própria barra de título
    int desktop = 0;    // área de trabalho (_NET_WM_DESKTOP)
    bool fullscreen = false;  // _NET_WM_STATE_FULLSCREEN: ocupa o ecrã inteiro, sem moldura
    int game = -1;            // -1 por saber; 1 jogo (ver isGameWindow)
    int reqW = 0, reqH = 0;   // tamanho que o cliente pediu (antes de o WM o ajustar à área útil)
    bool gameOptOut = false;  // o jogo pediu para sair do ecrã inteiro: não voltar a forçar
    int snap = 0;             // zona de encaixe (Snap) atual; 0 = livre
};

// ---------- Snap (encaixe como no Windows) ----------
// Super+setas e arrastar para a borda/canto. Funções puras: testadas no --selftest.
enum Zone { ZNone = 0, ZLeft, ZRight, ZTopLeft, ZTopRight, ZBotLeft, ZBotRight, ZMax, ZMin, ZRestore };
// Próxima zona a partir da atual e da seta ('L','R','U','D'), como no Windows 11.
int nextZone(int cur, char dir) {
    switch (cur) {
        case ZNone: return dir == 'L' ? ZLeft : dir == 'R' ? ZRight : dir == 'U' ? ZMax : ZMin;
        case ZLeft: return dir == 'R' ? ZRestore : dir == 'U' ? ZTopLeft : dir == 'D' ? ZBotLeft : ZLeft;
        case ZRight: return dir == 'L' ? ZRestore : dir == 'U' ? ZTopRight : dir == 'D' ? ZBotRight : ZRight;
        case ZTopLeft: return dir == 'D' ? ZLeft : dir == 'R' ? ZTopRight : ZTopLeft;
        case ZTopRight: return dir == 'D' ? ZRight : dir == 'L' ? ZTopLeft : ZTopRight;
        case ZBotLeft: return dir == 'U' ? ZLeft : dir == 'R' ? ZBotRight : dir == 'D' ? ZMin : ZBotLeft;
        case ZBotRight: return dir == 'U' ? ZRight : dir == 'L' ? ZBotLeft : dir == 'D' ? ZMin : ZBotRight;
        case ZMax: return dir == 'D' ? ZRestore : dir == 'L' ? ZLeft : dir == 'R' ? ZRight : ZMax;
    }
    return ZNone;
}
nigor_display::Rect zoneRect(nigor_display::Rect a, int z) {
    const int hw = a.w / 2, hh = a.h / 2;
    switch (z) {
        case ZLeft: return {a.x, a.y, hw, a.h};
        case ZRight: return {a.x + hw, a.y, a.w - hw, a.h};
        case ZTopLeft: return {a.x, a.y, hw, hh};
        case ZTopRight: return {a.x + hw, a.y, a.w - hw, hh};
        case ZBotLeft: return {a.x, a.y + hh, hw, a.h - hh};
        case ZBotRight: return {a.x + hw, a.y + hh, a.w - hw, a.h - hh};
    }
    return a;
}
// Zona pelo sítio onde o rato larga a janela: cantos → quartos, lados → metades, topo → maximizar.
int dragZone(int px, int py, nigor_display::Rect m) {
    constexpr int edge = 2, corner = 48;
    const bool left = px <= m.x + edge, right = px >= m.x + m.w - 1 - edge;
    const bool top = py <= m.y + edge, bottom = py >= m.y + m.h - 1 - edge;
    const bool nearTop = py < m.y + corner, nearBottom = py > m.y + m.h - 1 - corner;
    const bool nearLeft = px < m.x + corner, nearRight = px > m.x + m.w - 1 - corner;
    if ((left && nearTop) || (top && nearLeft)) return ZTopLeft;
    if ((right && nearTop) || (top && nearRight)) return ZTopRight;
    if ((left && nearBottom) || (bottom && nearLeft)) return ZBotLeft;
    if ((right && nearBottom) || (bottom && nearRight)) return ZBotRight;
    if (left) return ZLeft;
    if (right) return ZRight;
    if (top) return ZMax;
    return ZNone;
}

// Áreas de trabalho: começa com uma; cresce por pedido (vista geral, Super+→ na
// última não cria) e as vazias no fim desaparecem quando se sai delas.
constexpr int kMaxDesktops = 16;
int gDesktop = 0, gDesktopCount = 1;

// Número de áreas depois de mudar para `current`: as vazias do fim desaparecem,
// mas nunca a atual nem uma que tenha janelas.
int trimDesktopCount(const std::vector<int>& used, int count, int current) {
    int need = current + 1;
    for (const int d : used) need = std::max(need, d + 1);
    return std::clamp(std::min(need, count), 1, kMaxDesktops);
}

Frame* gResize = nullptr;
void endResize();

Display* dpy = nullptr;
Window root = 0;
int screen = 0, screenW = 0, screenH = 0, randrBase = -1;
GC gc = 0;
nigor_text::Font font;

struct Frame;
void layoutDecorations(Frame& f);
void drawFrameTitle(const Frame& f);
void focusNextVisible(Window skip);
void setActiveWindow(Window c);

// config (loadWmConfig)
int gBarEdge = 0;
int gBorderWidth = 2, gTitlebarH = 22;
// window_manager.titlebar_height é o mínimo pedido pelo utilizador; a altura
// efetiva cresce quando a letra configurada não cabe (applyTitlebarMetrics).
int gTitlebarConfigured = 22;
int bwOf(const Frame& f) { return f.bare || f.fullscreen ? 0 : gBorderWidth; }
int tbhOf(const Frame& f) { return f.bare || f.fullscreen ? 0 : gTitlebarH; }
// Cores das molduras: tokens (appearance.h). gAccent/gInactive são as bordas
// que o utilizador pode escolher em window_manager.*_border_color.
std::string gAccent, gInactive;
unsigned long cAccent, cInactive, cTitlebar, cTitlebarDim, cTitleFg, cTitleFgDim;
unsigned long cOutline, cSheen, cRibbonHi;
int gBarH = 30;
bool gDebug = false;

std::map<Window, Frame> frames;          // client -> frame
std::map<Window, Window> frameToClient;  // frame -> client
std::map<Window, Window> gripToClient;   // grip -> client
Window activeClient = 0;
std::vector<Window> minimized;

Atom aSupporting, aWmName, aClientList, aActive, aClose, aState, aProtocols,
    aDelete, aWindowType, aTypeDock, aTypeDesktop, aTypeUtility, aTypeToolbar,
    aTypeSplash, aHidden, aBarRect = None, aUtf8, aTakeFocus, aNetWMState, aMotifHints,
    aGtkExtents, aMoveResize, aChangeState;
volatile sig_atomic_t reloadFlag = 0;
Atom aMaxV, aMaxH;
int gCascadeN = 0;

void dbg(const char* fmt, ...) {
    if (!gDebug) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

// ---------- config em camadas ----------
std::string cfg(const std::string& section,const std::string& key) { return nigor_appearance::setting(section,key); }

// Barras de título de vidro (o material do menu Iniciar sobre o papel de parede), uma por
// janela, refeitas só quando a barra muda de sítio ou de tamanho.
struct TitleGlass { nigor_liquid::Panel p; int x = -1, y = -1, w = 0, h = 0; };
std::map<Window, TitleGlass> gTitleGlass;   // cliente -> vidro da barra
bool gTitleGlassOn = false;

void loadWmConfig() {
    const nigor_appearance::Tokens& t = nigor_appearance::tokens(nigor_appearance::light());
    gTitleGlassOn = nigor_liquid::wanted();
    gTitleGlass.clear();   // tema ou material mudou: refaz tudo
    gAccent = t.accentFill;
    gInactive = t.outline;
    std::string v;
    v = cfg("window_manager", "border_width");
    if (!v.empty()) gBorderWidth = atoi(v.c_str());
    v = cfg("window_manager", "titlebar_height");
    if (!v.empty()) gTitlebarConfigured = atoi(v.c_str());
    gBorderWidth = std::clamp(gBorderWidth, 0, 12);
    gTitlebarConfigured = std::clamp(gTitlebarConfigured, 18, 60);
    gTitlebarH = gTitlebarConfigured;
    v = cfg("window_manager", "active_border_color");
    if (!v.empty()) gAccent = v;
    v = cfg("window_manager", "inactive_border_color");
    if (!v.empty()) gInactive = v;
    v = cfg("taskbar", "height");
    if (!v.empty() && atoi(v.c_str()) > 0) gBarH = atoi(v.c_str());
    v = cfg("dock", "position");
    if (v.empty()) v = cfg("taskbar", "position");
    gBarEdge = v == "top" ? 1 : v == "left" ? 2 : v == "right" ? 3 : 0;
}

unsigned long hexColor(const char* hex) {
    XColor p{};
    Colormap cm = DefaultColormap(dpy, screen);
    if (XParseColor(dpy, cm, hex, &p) && XAllocColor(dpy, cm, &p))
        return p.pixel;
    return BlackPixel(dpy, screen);
}

void applyWmFont() {
    std::string fs = cfg("appearance", "font_size");
    int px = fs.empty() ? 12 : atoi(fs.c_str());
    if (px < 10 || px > 20) px = 12;
    nigor_text::Font nf = nigor_text::open(dpy,px,true);
    if (nf) {
        nigor_text::close(dpy, font);
        font = nf;
    }
}

// A barra de título precisa de caber uma linha de texto (2 px de folga em cima
// e em baixo); a preferência do utilizador é o mínimo, não um tecto.
void applyTitlebarMetrics() {
    const ember::Metrics m = nigor_text::metrics(font);
    gTitlebarH = std::clamp(std::max(gTitlebarConfigured, m.textHeight + 4), 18, 60);
}

void applyWmConfig() {
    loadWmConfig();
    cAccent = hexColor(gAccent.c_str());
    cInactive = hexColor(gInactive.c_str());
    const nigor_appearance::Tokens& t = nigor_appearance::tokens(nigor_appearance::light());
    cTitlebar = hexColor(t.surface);
    cTitlebarDim = hexColor(t.bg);
    cTitleFg = hexColor(t.text);
    cTitleFgDim = hexColor(t.textDim);
    cOutline = hexColor(t.outline);
    cSheen = hexColor(t.sheen);
    cRibbonHi = hexColor(t.accent);
    applyWmFont();
    applyTitlebarMetrics();
    for (auto& [c, f] : frames) {
        (void)c;
        layoutDecorations(f);
        drawFrameTitle(f);
    }
    XFlush(dpy);
}

// ---------- helpers de janela ----------
bool readBarVisibility() {
    Atom got; int fmt; unsigned long n, after; unsigned char* p = nullptr;
    long v = 0;
    if (XGetWindowProperty(dpy, root, aHidden, 0, 1, False, XA_CARDINAL, &got,
                           &fmt, &n, &after, &p) == Success && p && n)
        v = *(long*)p;
    if (p) XFree(p);
    return v != 0;
}

void updateConfinement();
void setFullscreen(Frame& f, bool on);
void gameMode(Window client, bool on);
void considerGame(Frame& f);
// Átomos _NIGOR_BAR_HIDDEN_<x>_<y> (barras dos ecrãs secundários), com cache.
std::map<Atom, bool> gBarAtomCache;
bool isSecondaryBarAtom(Atom a) {
    const auto hit = gBarAtomCache.find(a);
    if (hit != gBarAtomCache.end()) return hit->second;
    char* name = XGetAtomName(dpy, a);
    const bool yes = name && (std::strncmp(name, "_NIGOR_BAR_HIDDEN_", 18) == 0 ||
                              std::strncmp(name, "_NIGOR_BAR_RECT_", 16) == 0);
    if (name) XFree(name);
    return gBarAtomCache[a] = yes;
}
// Barra de um ecrã secundário visível? (sem barra lá, a propriedade não existe)
bool secondaryBarVisible(nigor_display::Rect monitor) {
    const Atom a = XInternAtom(dpy, nigor_display::barHiddenName(monitor).c_str(), True);
    if (a == None) return false;
    Atom got; int fmt; unsigned long n, after; unsigned char* p = nullptr;
    bool visible = false;
    if (XGetWindowProperty(dpy, root, a, 0, 1, False, XA_CARDINAL, &got, &fmt, &n, &after, &p) ==
            Success && p && n)
        visible = *(long*)p == 0;
    if (p) XFree(p);
    return visible;
}
// Altura que a barra principal desenha de facto (_NIGOR_BAR_RECT, publicada
// pela barra): pode ser maior que [taskbar] height (gBar.minHeight da letra).
// Sem a propriedade (barra antiga ou ausente) vale a configuração.
std::pair<int, int> barReserve(Atom property) {
    Atom got; int fmt = 0; unsigned long n = 0, after = 0; unsigned char* p = nullptr;
    int size = gBarH, edge = gBarEdge;
    if (XGetWindowProperty(dpy, root, property, 0, 5, False, XA_CARDINAL, &got, &fmt, &n, &after, &p) == Success && p) {
        const auto* v = reinterpret_cast<unsigned long*>(p);
        if (got == XA_CARDINAL && fmt == 32 && n >= 4) {
            if (n == 5 && v[4] <= 3) edge = (int)v[4];
            const unsigned long thickness = v[n == 5 && edge >= 2 ? 2 : 3];
            if (thickness >= 18 && thickness <= 200) size = (int)thickness;
        }
        XFree(p);
    }
    return {size, edge};
}
nigor_display::Rect reserveDock(nigor_display::Rect area, int size, int edge) {
    if (edge >= 2) {
        const int reserved = std::clamp(size, 0, std::max(0, area.w - 1));
        if (edge == 2) area.x += reserved;
        area.w -= reserved;
    } else {
        const int reserved = std::clamp(size, 0, std::max(0, area.h - 1));
        if (edge == 1) area.y += reserved;
        area.h -= reserved;
    }
    return area;
}
nigor_display::Rect workArea(nigor_display::Rect window) {
    auto area = nigor_display::containing(dpy, window);
    const bool primary = nigor_display::same(area, nigor_display::primary(dpy));
    if ((primary && readBarVisibility()) || (!primary && !secondaryBarVisible(area))) return area;
    const auto property = primary ? aBarRect : XInternAtom(dpy,
        ("_NIGOR_BAR_RECT_" + std::to_string(area.x) + "_" + std::to_string(area.y)).c_str(), True);
    const auto [size, edge] = property == None ? std::pair{gBarH, gBarEdge} : barReserve(property);
    return reserveDock(area, size, edge);
}
int workY() { return workArea(nigor_display::primary(dpy)).y; }

std::string clientTitle(Window c) {
    Atom got; int fmt; unsigned long n, after; unsigned char* p = nullptr;
    std::string t;
    if (XGetWindowProperty(dpy, c, aWmName, 0, 128, False, aUtf8, &got, &fmt,
                           &n, &after, &p) == Success && p) {
        t.assign((char*)p);
        XFree(p);
        return t;
    }
    char* cn = nullptr;
    if (XFetchName(dpy, c, &cn) && cn) { t = cn; XFree(cn); }
    return t.empty() ? "janela" : t;
}

bool shouldSkip(Window w) {
    XWindowAttributes wa{};
    if (!XGetWindowAttributes(dpy, w, &wa)) return true;
    if (wa.override_redirect) return true;
    Atom got; int fmt; unsigned long n, after; unsigned char* p = nullptr;
    bool skip = false;
    if (XGetWindowProperty(dpy, w, aWindowType, 0, 8, False, XA_ATOM, &got,
                           &fmt, &n, &after, &p) == Success && p) {
        auto* a = (Atom*)p;
        for (unsigned long i = 0; i < n; i++)
            if (a[i] == aTypeDock || a[i] == aTypeDesktop ||
                a[i] == aTypeUtility || a[i] == aTypeToolbar ||
                a[i] == aTypeSplash)
                skip = true;
        XFree(p);
    }
    return skip;
}

// A aplicação traz barra de título própria quando pede "sem decorações"
// (_MOTIF_WM_HINTS: Chromium, Electron, Qt) ou declara sombras desenhadas por
// ela (_GTK_FRAME_EXTENTS: GTK com headerbar).
bool wantsOwnTitlebar(Window c) {
    Atom got; int fmt; unsigned long n, after; unsigned char* p = nullptr;
    bool own = false;
    if (XGetWindowProperty(dpy, c, aMotifHints, 0, 5, False, AnyPropertyType, &got,
                           &fmt, &n, &after, &p) == Success && p && fmt == 32 && n >= 3) {
        const long* h = (long*)p;
        own = (h[0] & 2) && h[2] == 0;  // flags tem DECORATIONS e decorations == 0
    }
    if (p) XFree(p);
    p = nullptr;
    if (!own && XGetWindowProperty(dpy, c, aGtkExtents, 0, 4, False, AnyPropertyType,
                                   &got, &fmt, &n, &after, &p) == Success && got != None)
        own = true;
    if (p) XFree(p);
    return own;
}

// As aplicações com barra própria leem isto para trocar o botão maximizar/
// restaurar e esconder as sombras quando ocupam o ecrã.
Atom aFullscreen = None;
void setNetMaximized(const Frame& f) {   // publica todo o _NET_WM_STATE que o WM gere
    Atom states[3];
    int n = 0;
    if (f.maximized) { states[n++] = aMaxV; states[n++] = aMaxH; }
    if (f.fullscreen) states[n++] = aFullscreen;
    XChangeProperty(dpy, f.client, aNetWMState, XA_ATOM, 32, PropModeReplace,
                    (unsigned char*)states, n);
}

void setWMState(Window c, int state) {
    long data[2] = {state, 0};
    XChangeProperty(dpy, c, aState, aState, 32, PropModeReplace,
                    (unsigned char*)data, 2);
}

// O anel fica por cima do frame, recortado em forma de moldura: GRAB px para
// fora e GRIP_IN px para dentro. Assim redimensiona-se com borda 0, em janelas
// com barra de título própria e em janelas maximizadas (onde só o pixel da
// borda do ecrã está ao alcance), quase sem roubar cliques ao conteúdo.
void syncGrip(const Frame& f) {
    if (!f.grip) return;
    if (f.minimized || f.desktop != gDesktop || f.fullscreen) { XUnmapWindow(dpy, f.grip); return; }
    XMoveResizeWindow(dpy, f.grip, f.x - GRAB, f.y - GRAB, f.w + 2 * GRAB,
                      f.h + 2 * GRAB);
    XRectangle outer{0, 0, (unsigned short)(f.w + 2 * GRAB), (unsigned short)(f.h + 2 * GRAB)};
    XRectangle hole{(short)(GRAB + GRIP_IN), (short)(GRAB + GRIP_IN),
                    (unsigned short)std::max(1, f.w - 2 * GRIP_IN),
                    (unsigned short)std::max(1, f.h - 2 * GRIP_IN)};
    XShapeCombineRectangles(dpy, f.grip, ShapeBounding, 0, 0, &outer, 1, ShapeSet, Unsorted);
    XShapeCombineRectangles(dpy, f.grip, ShapeBounding, 0, 0, &hole, 1, ShapeSubtract, Unsorted);
    XMapWindow(dpy, f.grip);
}

// ---------- decoração ----------
void sendConfigureNotify(const Frame& f) {
    XEvent ev{};
    ev.xconfigure.type = ConfigureNotify;
    ev.xconfigure.display = dpy;
    ev.xconfigure.event = f.client;
    ev.xconfigure.window = f.client;
    ev.xconfigure.x = f.x + bwOf(f);
    ev.xconfigure.y = f.y + tbhOf(f) + bwOf(f);
    ev.xconfigure.width = std::max(1, f.w - 2 * bwOf(f));
    ev.xconfigure.height = std::max(1, f.h - tbhOf(f) - 2 * bwOf(f));
    ev.xconfigure.border_width = 0;
    ev.xconfigure.above = None;
    ev.xconfigure.override_redirect = False;
    XSendEvent(dpy, f.client, False, StructureNotifyMask, &ev);
}

void layoutDecorations(Frame& f) {
    int bw = bwOf(f), tbh = tbhOf(f);
    // cliente dentro do frame: (bw, tbh+bw) com w-2bw × h-tbh-2bw
    XMoveResizeWindow(dpy, f.client, bw, tbh + bw,
                      std::max(1, f.w - 2 * bw),
                      std::max(1, f.h - tbh - 2 * bw));
    sendConfigureNotify(f);
}

void drawFrameTitle(const Frame& f) {
    if (f.bare || f.fullscreen) return;
    int bw = bwOf(f), tbh = tbhOf(f);
    const ember::Metrics tm = nigor_text::metrics(font);
    // Texto, ícone e reserva à direita derivam da letra: texto maior trunca
    // mais cedo em vez de invadir os botões da barra de título.
    const int iconX = bw + tm.pad;
    const int textX = iconX + 16 + std::max(8, tm.gap);
    const int rightReserve = bw + tm.pad + 30;
    bool active = f.client == activeClient;
    // Barra de título: a janela ativa sobe um degrau de tom (surface); as
    // outras recuam para o fundo (bg).
    bool glassy = false;
    if (gTitleGlassOn && f.w - 2 * bw > 0 && tbh > 0) {
        TitleGlass& tg = gTitleGlass[f.client];
        const int gx = f.x + bw, gy = f.y + bw, gw = f.w - 2 * bw;
        if (tg.x != gx || tg.y != gy || tg.w != gw || tg.h != tbh) {
            tg.p.open(dpy, screen, gx, gy, gw, tbh, 0, true);
            tg.x = gx; tg.y = gy; tg.w = gw; tg.h = tbh;
        }
        glassy = tg.p.paint(dpy, f.frame, gc, -1e9, -1e9, bw, bw);
    }
    if (!glassy) {
        XSetForeground(dpy, gc, active ? cTitlebar : cTitlebarDim);
        XFillRectangle(dpy, f.frame, gc, bw, bw, f.w - 2 * bw, tbh);
    }
    if (active) {
        // A fita marca o foco: fio especular em cima, corpo no acento por baixo.
        XSetForeground(dpy, gc, cAccent);
        XFillRectangle(dpy, f.frame, gc, bw, bw, f.w - 2 * bw, 3);
        XSetForeground(dpy, gc, cRibbonHi);
        XDrawLine(dpy, f.frame, gc, bw, bw, f.w - bw - 1, bw);
    } else {
        XSetForeground(dpy, gc, cSheen);
        XDrawLine(dpy, f.frame, gc, bw, bw, f.w - bw - 1, bw);
    }
    // moldura completa (accent se ativa)
    XSetForeground(dpy, gc, active ? cAccent : cInactive);
    XDrawRectangle(dpy, f.frame, gc, 0, 0, f.w - 1, f.h - 1);
    if (bw > 0)
        XDrawRectangle(dpy, f.frame, gc, bw - 1, bw - 1, f.w - 2 * bw + 1,
                       f.h - 2 * bw + 1);
    ember::icon(dpy,f.frame,gc,6,iconX,bw+std::max(1,(tbh-16)/2),active?cRibbonHi:cTitleFgDim);
    XSetForeground(dpy,gc,cOutline);
    XDrawLine(dpy,f.frame,gc,bw,bw+tbh-1,f.w-bw-1,bw+tbh-1);
    // título
    std::string t = clientTitle(f.client);
    XSetForeground(dpy, gc, active ? cTitleFg : cTitleFgDim);
    // baseline(0,tbh,font) == (tbh + ascent - descent)/2, mas pela métrica.
    int base = font ? nigor_text::baseline(0, tbh, font) : titleBaselineFor(tbh,13);
    int buttonStart = f.w - bw - 3 * TITLE_BUTTON_WIDTH;
    if (font) t = nigor_text::fit(dpy, font, t, buttonStart - rightReserve);
    nigor_text::draw(dpy, f.frame, gc, font, textX, bw + base, t);
    for (int i = 0; i < 3; ++i) {
        int cx = buttonStart + i * TITLE_BUTTON_WIDTH + TITLE_BUTTON_WIDTH / 2;
        int cy = bw + tbh / 2;
        // Só glifos, sem caixa: fechar leva o acento na janela ativa.
        XSetForeground(dpy, gc, !active ? cTitleFgDim : i == 2 ? cRibbonHi : cTitleFg);
        if (i == 0) XDrawLine(dpy, f.frame, gc, cx - 4, cy + 3, cx + 4, cy + 3);
        else if (i == 1) XDrawRectangle(dpy, f.frame, gc, cx - 4, cy - 4, 8, 8);
        else {
            XDrawLine(dpy, f.frame, gc, cx - 4, cy - 4, cx + 4, cy + 4);
            XDrawLine(dpy, f.frame, gc, cx - 4, cy + 4, cx + 4, cy - 4);
        }
    }
    XFlush(dpy);
}

void redrawFrameBorders(Window client) {
    auto it = frames.find(client);
    if (it == frames.end()) return;
    drawFrameTitle(it->second);
}

void applyFrameGeometry(Frame& f, int x, int y, int w, int h, bool move,
                        bool size) {
    clampSize(w, h, screenW, screenH);
    if (move) clampPos(x, y, w, screenW, screenH);
    unsigned mask = CWX | CWY;
    if (size) {
        const auto fitted=nigor_display::fit({x,y,w,h},workArea({x,y,w,h}));
        x=fitted.x;y=fitted.y;w=fitted.w;h=fitted.h;
        mask |= CWWidth | CWHeight;
    }
    else { w = f.w; h = f.h; }
    XWindowChanges wc{};
    wc.x = x; wc.y = y; wc.width = w; wc.height = h;
    XConfigureWindow(dpy, f.frame, mask, &wc);
    f.x = x; f.y = y; f.w = w; f.h = h;
    syncGrip(f);
    if (size) {
        layoutDecorations(f);
        // Só o redimensionamento muda o conteúdo da moldura. Num movimento
        // puro os pixels viajam com a janela, por isso redesenhar o título a
        // cada evento de rato só gastava tempo e ajudava a deixar rasto.
        drawFrameTitle(f);
    } else {
        sendConfigureNotify(f);
    }
    XFlush(dpy);
}

// ---------- maximize/minimize/foco ----------
void saveRestoreGeometry(Frame& f) {
    XWindowAttributes wa{};
    if (XGetWindowAttributes(dpy, f.client, &wa)) {
        f.rx = f.x + bwOf(f);
        f.ry = f.y + tbhOf(f) + bwOf(f);
        f.rw = wa.width; f.rh = wa.height;
    }
}

void applyMaximized(Frame& f) {
    const auto area=workArea({f.x,f.y,f.w,f.h});
    f.x=area.x;f.y=area.y;f.w=area.w;f.h=area.h;
    XWindowChanges wc{};
    wc.x = f.x; wc.y = f.y; wc.width = f.w; wc.height = f.h;
    XConfigureWindow(dpy, f.frame, CWX | CWY | CWWidth | CWHeight, &wc);
    f.maximized = true;
    syncGrip(f);
    setNetMaximized(f);
    layoutDecorations(f);
    drawFrameTitle(f);
    XFlush(dpy);
}

void restoreFromMaximize(Frame& f, int nx, int ny) {
    f.maximized = false;
    setNetMaximized(f);
    applyFrameGeometry(f, nx, ny, f.rw + 2 * bwOf(f),
                       f.rh + tbhOf(f) + 2 * bwOf(f), true, true);
}

void toggleMaximize(Window c) {
    auto it = frames.find(c);
    if (it == frames.end()) return;
    Frame& f = it->second;
    if (f.maximized) {
        restoreFromMaximize(f, f.rx - bwOf(f),
                            f.ry - tbhOf(f) - bwOf(f));
    } else {
        saveRestoreGeometry(f);
        applyMaximized(f);
        considerGame(f);
    }
}

void minimizeWindow(Window c);
// Aplica uma zona à janela (guarda a geometria livre na primeira vez, como o maximizar).
void snapTo(Frame& f, int z) {
    if (f.fullscreen || z == ZNone) return;
    if (z == ZMin) { minimizeWindow(f.client); return; }
    if (z == ZRestore) {
        if (f.maximized) { toggleMaximize(f.client); }
        else if (f.snap) {
            f.snap = 0;
            applyFrameGeometry(f, f.rx - bwOf(f), f.ry - tbhOf(f) - bwOf(f), f.rw + 2 * bwOf(f),
                               f.rh + tbhOf(f) + 2 * bwOf(f), true, true);
        }
        return;
    }
    if (!f.snap && !f.maximized) saveRestoreGeometry(f);
    f.snap = 0;
    if (z == ZMax) { if (!f.maximized) applyMaximized(f); return; }
    if (f.maximized) { f.maximized = false; setNetMaximized(f); }
    const auto r = zoneRect(workArea({f.x, f.y, f.w, f.h}), z);
    applyFrameGeometry(f, r.x, r.y, r.w, r.h, true, true);
    f.snap = z;
    setActiveWindow(f.client);
}

void minimizeWindow(Window c) {
    auto it = frames.find(c);
    if (it == frames.end()) return;
    it->second.minimized = true;
    it->second.minimizedAt = 0;
    // WM_STATE primeiro: o PropertyNotify (com a hora X) chega antes de a aplicação ver o unmap.
    setWMState(c, 3 /*IconicState*/);
    syncGrip(it->second);
    XUnmapWindow(dpy, it->second.frame);
    XUnmapWindow(dpy, c);
    ++it->second.ignoreUnmaps;
    minimized.push_back(c);
    focusNextVisible(c);
    updateConfinement();
    XFlush(dpy);
}

void removeMinimized(Window c) {
    minimized.erase(std::remove(minimized.begin(), minimized.end(), c),
                    minimized.end());
}

void switchDesktop(int d);
void restoreWindow(Window c) {
    auto it = frames.find(c);
    if (it == frames.end()) return;
    if (it->second.desktop != gDesktop) switchDesktop(it->second.desktop);
    it->second.minimized = false;
    removeMinimized(c);
    syncGrip(it->second);
    XMapWindow(dpy, c);
    XMapRaised(dpy, it->second.frame);
    setWMState(c, 1 /*NormalState*/);
    setActiveWindow(c);
}

__attribute__((unused)) void restoreLastMinimized() {
    // paridade com o símbolo do original; usado por atalhos futuros (v2)
    if (!minimized.empty()) restoreWindow(minimized.back());
}

void updateClientList() {
    std::vector<Window> list;
    for (auto& [c, f] : frames) { (void)f; list.push_back(c); }
    XChangeProperty(dpy, root, aClientList, XA_WINDOW, 32, PropModeReplace,
                    (unsigned char*)list.data(), (int)list.size());
}

void raiseDocks() {
    Window parent=None, rootReturn=None, *children=nullptr;
    unsigned int count=0;
    if(!XQueryTree(dpy,root,&rootReturn,&parent,&children,&count)) return;
    for(unsigned int i=0;i<count;++i) {
        Atom type;int format;unsigned long n,after;unsigned char* data=nullptr;
        if(XGetWindowProperty(dpy,children[i],aWindowType,0,16,False,XA_ATOM,
                &type,&format,&n,&after,&data)==Success && data && format==32) {
            const auto* types=reinterpret_cast<Atom*>(data);
            if(std::find(types,types+n,aTypeDock)!=types+n) XRaiseWindow(dpy,children[i]);
        }
        if(data) XFree(data);
    }
    if(children) XFree(children);
}

std::map<int, Window> gLastActive;   // última janela ativa em cada área
void setActiveWindow(Window c) {
    if (!c) return;
    auto it = frames.find(c);
    if (it == frames.end()) return;
    activeClient = c;
    gLastActive[it->second.desktop] = c;
    XRaiseWindow(dpy, it->second.frame);
    XRaiseWindow(dpy, it->second.grip);  // anel recortado, logo acima do frame
    raiseDocks();
    if (it->second.fullscreen) XRaiseWindow(dpy, it->second.frame);   // ecrã inteiro tapa a barra
    XSetInputFocus(dpy, c, RevertToPointerRoot, CurrentTime);
    long data[1] = {(long)c};
    XChangeProperty(dpy, root, aActive, XA_WINDOW, 32, PropModeReplace,
                    (unsigned char*)data, 1);
    for (auto& [k, f] : frames) {
        // Interceptar só cliques em clientes inativos. ReplayPointer entrega
        // o mesmo clique ao app (inclusive widgets filhos) após dar-lhe foco.
        XUngrabButton(dpy, AnyButton, AnyModifier, k);
        if (k != c) {
            for (unsigned button : {Button1, Button2, Button3})
                XGrabButton(dpy, button, AnyModifier, k, False,
                            ButtonPressMask, GrabModeSync, GrabModeAsync,
                            None, None);
        }
        drawFrameTitle(f);
    }
    updateConfinement();
    XFlush(dpy);
}

void focusNextVisible(Window skip) {
    std::vector<Window> vis;
    for (auto& [c, f] : frames)
        if (!f.minimized && c != skip && f.desktop == gDesktop) vis.push_back(c);
    if (vis.empty()) {
        // Nada visível nesta área: ninguém fica com o foco.
        activeClient = 0;
        const long none = None;
        XChangeProperty(dpy, root, aActive, XA_WINDOW, 32, PropModeReplace,
                        (unsigned char*)&none, 1);
        XSetInputFocus(dpy, PointerRoot, RevertToPointerRoot, CurrentTime);
        for (auto& [k, f] : frames) { (void)k; drawFrameTitle(f); }
        updateConfinement();
        return;
    }
    auto nxt = std::find(vis.begin(), vis.end(), activeClient);
    if (nxt == vis.end() || activeClient == skip) nxt = vis.begin();
    else ++nxt;
    if (nxt == vis.end()) nxt = vis.begin();
    setActiveWindow(*nxt);
}

Window getFocusedClient() { return activeClient; }

void closeClient(const Frame& f) {
    Atom got; int fmt; unsigned long n, after; unsigned char* p = nullptr;
    bool canDelete = false, canTake = false;
    if (XGetWindowProperty(dpy, f.client, aProtocols, 0, 32, False, XA_ATOM,
                           &got, &fmt, &n, &after, &p) == Success && p) {
        auto* a = (Atom*)p;
        for (unsigned long i = 0; i < n; i++) {
            if (a[i] == aDelete) canDelete = true;
            if (a[i] == aTakeFocus) canTake = true;
        }
        XFree(p);
    }
    XEvent ev{};
    ev.xclient.type = ClientMessage;
    ev.xclient.window = f.client;
    ev.xclient.format = 32;
    if (canDelete) {
        ev.xclient.message_type = aProtocols;
        ev.xclient.data.l[0] = aDelete;
        ev.xclient.data.l[1] = CurrentTime;
        XSendEvent(dpy, f.client, False, NoEventMask, &ev);
    } else if (canTake) {
        ev.xclient.message_type = aTakeFocus;
        XSendEvent(dpy, f.client, False, NoEventMask, &ev);
        XKillClient(dpy, f.client);
    } else {
        XKillClient(dpy, f.client);
    }
    XFlush(dpy);
}

// ---------- frame/unframe ----------
Window frameByAnyWindow(Window w) {
    if (frameToClient.count(w)) return w;
    if (frames.count(w)) return frames[w].frame;
    return 0;
}

void frameWindow(Window c) {
    if (frames.count(c)) return;
    if (shouldSkip(c)) { XMapWindow(dpy, c); return; }
    XWindowAttributes wa{};
    if (!XGetWindowAttributes(dpy, c, &wa)) return;
    Frame f;
    f.client = c;
    f.bare = wantsOwnTitlebar(c);
    f.desktop = gDesktop;
    int bw = bwOf(f), tbh = tbhOf(f);
    f.w = wa.width + 2 * bw;
    f.h = wa.height + tbh + 2 * bw;
    f.reqW = wa.width; f.reqH = wa.height;
    XSizeHints hints{}; long supplied = 0;
    bool userPos = XGetWMNormalHints(dpy, c, &hints, &supplied) &&
                   (hints.flags & USPosition);
    if (userPos) {
        f.x = wa.x - bw;
        f.y = wa.y - tbh - bw;
    } else {
        cascadePos(gCascadeN++, workY(), f.x, f.y);
        f.x += nigor_display::primary(dpy).x;
    }
    const auto fitted=nigor_display::fit({f.x,f.y,f.w,f.h},workArea({f.x,f.y,f.w,f.h}));
    f.x=fitted.x;f.y=fitted.y;f.w=fitted.w;f.h=fitted.h;
    if (f.bare) {
        // Mesmo visual do cliente e sem fundo: as sombras transparentes de uma
        // janela ARGB não podem ficar pintadas com a cor da moldura.
        XSetWindowAttributes sa{};
        sa.colormap = wa.colormap;
        sa.border_pixel = 0;
        sa.background_pixmap = None;
        f.frame = XCreateWindow(dpy, root, f.x, f.y, f.w, f.h, 0, wa.depth,
                                InputOutput, wa.visual,
                                CWColormap | CWBorderPixel | CWBackPixmap, &sa);
    } else {
        f.frame = XCreateSimpleWindow(dpy, root, f.x, f.y, f.w, f.h, 0,
                                      cInactive, cTitlebar);
    }
    XSelectInput(dpy, f.frame,
                 SubstructureRedirectMask | SubstructureNotifyMask |
                     ButtonPressMask | ButtonReleaseMask | PointerMotionMask |
                     EnterWindowMask | ExposureMask);
    XSelectInput(dpy, c, PropertyChangeMask);
    XAddToSaveSet(dpy, c);
    XSetWindowBorderWidth(dpy, c, 0);
    // Reparent unmaps arrive on the old root, not the new frame.
    XReparentWindow(dpy, c, f.frame, bw, tbh + bw);
    XMapWindow(dpy, c);
    XMapWindow(dpy, f.frame);
    XSetWindowAttributes ga{};
    ga.override_redirect = True;
    ga.event_mask = ButtonPressMask | PointerMotionMask;
    f.grip = XCreateWindow(dpy, root, f.x - GRAB, f.y - GRAB, f.w + 2 * GRAB,
                           f.h + 2 * GRAB, 0, 0, InputOnly, CopyFromParent,
                           CWOverrideRedirect | CWEventMask, &ga);
    syncGrip(f);
    setWMState(c, 1);
    const long desk = f.desktop;
    XChangeProperty(dpy, c, XInternAtom(dpy, "_NET_WM_DESKTOP", False), XA_CARDINAL, 32,
                    PropModeReplace, (unsigned char*)&desk, 1);
    frames[c] = f;
    frameToClient[f.frame] = c;
    gripToClient[f.grip] = c;
    updateClientList();
    layoutDecorations(frames[c]);
    drawFrameTitle(frames[c]);
    setActiveWindow(c);
    {
        Atom got; int fmt; unsigned long n, after; unsigned char* p = nullptr;
        bool wantsFull = false;
        if (XGetWindowProperty(dpy, c, aNetWMState, 0, 16, False, XA_ATOM, &got, &fmt, &n, &after, &p) ==
                Success && p) {
            const Atom* states = (Atom*)p;
            wantsFull = std::find(states, states + n, aFullscreen) != states + n;
            XFree(p);
        }
        if (wantsFull) setFullscreen(frames[c], true);
        else considerGame(frames[c]);
    }
    dbg("framed 0x%lx %dx%d", c, f.w, f.h);
}

void unframeWindow(Window c, bool destroyed = false) {
    auto it = frames.find(c);
    if (it == frames.end()) return;
    if (gResize == &it->second) endResize();
    Frame f = it->second;
    gameMode(c, false);   // um jogo que fecha em ecrã inteiro sai do modo de jogo
    frameToClient.erase(f.frame);
    gTitleGlass.erase(it->first);
    frames.erase(it);
    if (!destroyed) {
        XUngrabButton(dpy, AnyButton, AnyModifier, c);
        XReparentWindow(dpy, c, root, f.x + bwOf(f),
                        f.y + tbhOf(f) + bwOf(f));
        XRemoveFromSaveSet(dpy, c);
        setWMState(c, 0 /*WithdrawnState*/);
    }
    XUnmapWindow(dpy, f.frame);
    XDestroyWindow(dpy, f.frame);
    gripToClient.erase(f.grip);
    XDestroyWindow(dpy, f.grip);
    removeMinimized(c);
    updateClientList();
    if (activeClient == c) {
        activeClient = 0;
        focusNextVisible(c);
    }
    updateConfinement();
    XFlush(dpy);
}

void frameExistingWindows() {
    Window rr, *kids = nullptr; unsigned nk = 0;
    if (XQueryTree(dpy, root, &rr, &rr, &kids, &nk)) {
        for (unsigned i = 0; i < nk; i++) {
            XWindowAttributes wa{};
            if (XGetWindowAttributes(dpy, kids[i], &wa) &&
                wa.map_state == IsViewable && !shouldSkip(kids[i])) {
                frameWindow(kids[i]);
            }
        }
        if (kids) XFree(kids);
    }
}

// ---------- resize/move ----------
bool gDragging = false;
int gDragX, gDragY, gOrigX, gOrigY, gOrigW, gOrigH, gEdges;

Cursor cursorForResizeEdges(int e) {
    unsigned shape = XC_top_side;
    if (e == (EDGE_TOP | EDGE_LEFT)) shape = XC_top_left_corner;
    else if (e == (EDGE_TOP | EDGE_RIGHT)) shape = XC_top_right_corner;
    else if (e == (EDGE_BOTTOM | EDGE_LEFT)) shape = XC_bottom_left_corner;
    else if (e == (EDGE_BOTTOM | EDGE_RIGHT)) shape = XC_bottom_right_corner;
    else if (e & (EDGE_LEFT | EDGE_RIGHT)) shape = (e & EDGE_LEFT ? XC_left_side : XC_right_side);
    else if (e & (EDGE_TOP | EDGE_BOTTOM)) shape = (e & EDGE_TOP ? XC_top_side : XC_bottom_side);
    return XCreateFontCursor(dpy, shape);
}

void setResizeCursor(Window fw, int e) {
    Cursor c = e ? cursorForResizeEdges(e) : None;
    if (c) { XDefineCursor(dpy, fw, c); XFreeCursor(dpy, c); }
    else XUndefineCursor(dpy, fw);
}

void beginResize(Frame& f, int gx, int gy, int edges, bool drag) {
    gResize = &f;
    gEdges = edges;
    gDragging = drag;
    gDragX = gx; gDragY = gy;
    gOrigX = f.x; gOrigY = f.y; gOrigW = f.w; gOrigH = f.h;
    XGrabPointer(dpy, f.frame, True,
                 ButtonMotionMask | ButtonReleaseMask, GrabModeAsync,
                 GrabModeAsync, None, None, CurrentTime);
    // Redimensionar à mão uma janela maximizada torna-a uma janela normal.
    if (!drag && f.maximized) { f.maximized = false; setNetMaximized(f); }
    if (!drag) f.snap = 0;
    setActiveWindow(f.client);
}

void updateResize(int gx, int gy) {
    if (!gResize) return;
    Frame& f = *gResize;
    f.barShift = 0;  // o utilizador escolheu a posição: não repor a antiga
    int dx = gx - gDragX, dy = gy - gDragY;
    if (gDragging) {
        if (f.maximized || f.snap) {
            // rw/rh já guardam o tamanho anterior à maximização/encaixe; a janela fica
            // debaixo do rato na mesma proporção da barra de título.
            const int fw = f.rw + 2 * bwOf(f);
            const int nx = gDragX - (gDragX - gOrigX) * fw / std::max(1, gOrigW);
            f.snap = 0;
            restoreFromMaximize(f, nx + dx, gOrigY + dy);
            gOrigX = nx; gOrigW = f.w;
        } else {
            applyFrameGeometry(f, gOrigX + dx, gOrigY + dy, f.w, f.h, true,
                               false);
        }
        return;
    }
    int nx = f.x, ny = f.y, nw = f.w, nh = f.h;
    if (gEdges & EDGE_LEFT) { nx = gOrigX + dx; nw = gOrigW - dx; }
    if (gEdges & EDGE_RIGHT) nw = gOrigW + dx;
    if (gEdges & EDGE_TOP) { ny = gOrigY + dy; nh = gOrigH - dy; }
    if (gEdges & EDGE_BOTTOM) nh = gOrigH + dy;
    if (nw < 120) nw = 120;
    if (nh < tbhOf(f) + 60) nh = tbhOf(f) + 60;
    applyFrameGeometry(f, nx, ny, nw, nh, true, true);
}

void endResize() {
    // Largar a janela numa borda ou canto encaixa-a.
    if (gResize && gDragging && !gResize->fullscreen) {
        Window r, ch; int px = 0, py = 0, wx, wy; unsigned mask;
        if (XQueryPointer(dpy, root, &r, &ch, &px, &py, &wx, &wy, &mask)) {
            const int z = dragZone(px, py, nigor_display::containing(dpy, {px, py, 1, 1}));
            if (z != ZNone && (px != gDragX || py != gDragY)) { Frame* f = gResize; gResize = nullptr; XUngrabPointer(dpy, CurrentTime); gDragging = false; snapTo(*f, z); return; }
        }
    }
    if (gResize) XUngrabPointer(dpy, CurrentTime);
    // Durante o arrasto a barra não se redesenha: ao largar, o vidro passa a ler o sítio novo.
    if (gResize && gTitleGlassOn) drawFrameTitle(*gResize);
    gResize = nullptr;
    gDragging = false;
}

// ---------- eventos ----------
bool gWmConflict = false;
int xErrorHandler(Display* display, XErrorEvent* ev) {
    if (ev->error_code == BadAccess && ev->resourceid == root) {
        gWmConflict = true;  // SubstructureRedirect pertence a outro WM
        return 0;
    }
    // Clients can disappear between an event and the corresponding request.
    if (ev->error_code == BadWindow) return 0;
    char message[256];
    XGetErrorText(display, ev->error_code, message, sizeof message);
    fprintf(stderr, "nigor-wm: X11 %s (request=%u resource=0x%lx)\n",
            message, ev->request_code, ev->resourceid);
    return 0;
}

void onConfigHup(int) { reloadFlag = 1; }

void onScreenResize() {
    // REFLOW nativo: maximizados seguem o ecrã; janelas normais são clampadas
    for (auto& [c, f] : frames) {
        (void)c;
        if (f.fullscreen) continue;   // o ecrã inteiro mantém-se onde está
        if (f.maximized) applyMaximized(f);
        else {
            const auto fitted=nigor_display::fit({f.x,f.y,f.w,f.h},workArea({f.x,f.y,f.w,f.h}));
            applyFrameGeometry(f,fitted.x,fitted.y,fitted.w,fitted.h,true,true);
        }
    }
    updateConfinement();   // os ecrãs mudaram: as barreiras também
    XFlush(dpy);
}

// A barra (auto-ocultar) apareceu ou escondeu-se: as janelas sobem para não
// ficarem por baixo dela e voltam ao sítio quando ela sai.
void onBarVisibility() {
    const bool shown = !readBarVisibility();
    for (auto& [c, f] : frames) {
        (void)c;
        if (f.fullscreen) continue;   // a barra não empurra um jogo em ecrã inteiro
        if (f.maximized) { applyMaximized(f); continue; }
        const int y = f.y + f.barShift;  // onde a janela está sem a barra
        const auto area = workArea({f.x, y, f.w, f.h});
        const int clear = shown ? yClearOfBar(y, f.h, area.y, area.h) : y;
        f.barShift = y - clear;
        if (clear != f.y) applyFrameGeometry(f, f.x, clear, f.w, f.h, true, false);
    }
    XFlush(dpy);
}

// ---------- ecrã inteiro e rato preso ao ecrã do jogo ----------
// Modo de jogo: uma janela que pede ecrã inteiro é registada no gamemode (Feral), se
// estiver instalado; enquanto houver uma, o processador fica em desempenho. O pedido
// vai por D-Bus num processo à parte (gdbus), por isso o WM nunca espera por ele.
std::map<Window, long> gGamePids;
void gameMode(Window client, bool on) {
    if (on == (gGamePids.count(client) > 0)) return;
    long pid = 0;
    if (on) {
        Atom type = None; int fmt = 0; unsigned long n = 0, after = 0; unsigned char* p = nullptr;
        if (XGetWindowProperty(dpy, client, XInternAtom(dpy, "_NET_WM_PID", False), 0, 1, False, XA_CARDINAL,
                               &type, &fmt, &n, &after, &p) == Success && p && n == 1 && fmt == 32)
            pid = *reinterpret_cast<long*>(p);
        if (p) XFree(p);
        if (pid <= 1) return;   // sem PID não há a quem dar o modo de jogo
        gGamePids[client] = pid;
    } else {
        pid = gGamePids[client];
        gGamePids.erase(client);
    }
    if (access("/usr/bin/gamemoded", X_OK) != 0 || access("/usr/bin/gdbus", X_OK) != 0) return;
    const std::string method = std::string("com.feralinteractive.GameMode.") + (on ? "RegisterGame" : "UnregisterGame");
    const std::string arg = std::to_string(pid);
    const pid_t child = fork();
    if (child == 0) {
        if (fork() == 0) {
            const int null = open("/dev/null", O_RDWR);
            if (null >= 0) { dup2(null, 0); dup2(null, 1); dup2(null, 2); }
            execl("/usr/bin/gdbus", "gdbus", "call", "--session", "--dest", "com.feralinteractive.GameMode",
                  "--object-path", "/com/feralinteractive/GameMode", "--method", method.c_str(), arg.c_str(),
                  static_cast<char*>(nullptr));
            _exit(127);
        }
        _exit(0);
    }
    if (child > 0) waitpid(child, nullptr, 0);
}

void setFullscreen(Frame& f, bool on) {
    if (on == f.fullscreen) return;
    gameMode(f.client, on);
    if (on) {
        if (!f.maximized) saveRestoreGeometry(f);
        const auto m = nigor_display::containing(dpy, {f.x, f.y, f.w, f.h});
        f.fullscreen = true;
        f.x = m.x; f.y = m.y; f.w = m.w; f.h = m.h;
        XMoveResizeWindow(dpy, f.frame, f.x, f.y, (unsigned)f.w, (unsigned)f.h);
        XRaiseWindow(dpy, f.frame);
    } else {
        f.fullscreen = false;
        if (f.maximized) applyMaximized(f);
        else applyFrameGeometry(f, f.rx - bwOf(f), f.ry - tbhOf(f) - bwOf(f),
                                f.rw + 2 * bwOf(f), f.rh + tbhOf(f) + 2 * bwOf(f), true, true);
    }
    syncGrip(f);
    setNetMaximized(f);
    layoutDecorations(f);
    drawFrameTitle(f);
    updateConfinement();
    XFlush(dpy);
}

// ---------- jogos que não pedem ecrã inteiro ----------
// Muitos jogos (Proton, Minecraft, Horizon) abrem uma janela sem moldura do tamanho do
// ecrã ou maximizada, sem _NET_WM_STATE_FULLSCREEN: a barra ficava por cima e a barra de
// título à vista. A geometria não chega (o Claude e os browsers também cobrem o ecrã), por
// isso conta a identidade: Steam/Wine, uma app com Categories=Game que não seja lançador,
// um processo lançado por um lançador de jogos, ou um motor de jogo carregado (SDL, GLFW/
// LWJGL do Minecraft Java, Unity, Godot, FNA, MonoGame, raylib).
const std::set<std::string> kGameLaunchers = {
    "steam", "steamwebhelper", "heroic", "lutris", "curseforge", "com.overwolf.curseforge",
    "overwolf", "minecraft-launcher", "horizon-launcher", "itch", "bottles", "minigalaxy",
    "prismlauncher", "gamehub"};
std::string lowerStr(std::string v) {
    for (char& ch : v) ch = (char)std::tolower((unsigned char)ch);
    return v;
}
bool isLauncherName(const std::string& n) { return kGameLaunchers.count(lowerStr(n)) > 0; }
// Pura (testada): uma linha de /proc/PID/maps com uma biblioteca de motor de jogo.
bool engineLibrary(const std::string& path) {
    const std::string file = lowerStr(path.substr(path.rfind('/') + 1));
    static const char* const kEngines[] = {"libsdl2", "libsdl3", "libsdl-1.2", "libglfw", "liblwjgl",
                                           "unityplayer", "libgodot", "libfna3d", "libmonogame", "libraylib"};
    for (const char* e : kEngines) if (file.rfind(e, 0) == 0) return true;
    return false;
}
bool loadsGameEngine(long pid) {
    std::ifstream maps("/proc/" + std::to_string(pid) + "/maps");
    std::string line;
    while (std::getline(maps, line)) {
        const size_t slash = line.find('/');
        if (slash != std::string::npos && engineLibrary(line.substr(slash))) return true;
    }
    return false;
}
// Pura (testada no --selftest).
bool gameIdentity(const std::string& cls, const std::string& inst, const std::vector<std::string>& ancestors,
                  bool steamEnv, bool wine, const std::set<std::string>& gameClasses, bool engine = false) {
    if (isLauncherName(cls) || isLauncherName(inst)) return false;
    if (steamEnv || wine || engine) return true;
    if (lowerStr(inst).rfind("steam_app_", 0) == 0) return true;
    if (gameClasses.count(lowerStr(cls)) || gameClasses.count(lowerStr(inst))) return true;
    for (const auto& a : ancestors) if (isLauncherName(a)) return true;
    return false;
}
// Categories=Game nos .desktop: StartupWMClass, nome do ficheiro e executável, em minúsculas.
std::set<std::string> scanGameDesktops() {
    std::set<std::string> out;
    const char* home = getenv("HOME");
    const std::string h = home ? home : "";
    for (const std::string& dir : {std::string("/usr/share/applications"), h + "/.local/share/applications",
                                  std::string("/var/lib/flatpak/exports/share/applications"),
                                  h + "/.local/share/flatpak/exports/share/applications"}) {
        DIR* d = opendir(dir.c_str());
        if (!d) continue;
        while (dirent* e = readdir(d)) {
            std::string name = e->d_name;
            if (name.size() < 9 || name.compare(name.size() - 8, 8, ".desktop")) continue;
            std::ifstream in(dir + "/" + name);
            std::string line, wm, exec;
            bool game = false;
            while (std::getline(in, line)) {
                if (line.rfind("[", 0) == 0 && line != "[Desktop Entry]") break;
                if (line.rfind("Categories=", 0) == 0) game = (";" + line.substr(11) + ";").find(";Game;") != std::string::npos;
                else if (line.rfind("StartupWMClass=", 0) == 0) wm = line.substr(15);
                else if (line.rfind("Exec=", 0) == 0) exec = line.substr(5);
            }
            if (!game) continue;
            out.insert(lowerStr(name.substr(0, name.size() - 8)));
            if (!wm.empty()) out.insert(lowerStr(wm));
            exec = exec.substr(0, exec.find(' '));
            exec.erase(std::remove(exec.begin(), exec.end(), '"'), exec.end());
            if (!exec.empty()) out.insert(lowerStr(exec.substr(exec.rfind('/') + 1)));
        }
        closedir(d);
    }
    return out;
}
const std::set<std::string>& gameDesktops() {
    static std::set<std::string> cache;
    static time_t at = 0;
    if (time(nullptr) - at > 60) { cache = scanGameDesktops(); at = time(nullptr); }   // apps novas sem reiniciar
    return cache;
}
std::string exeName(long pid) {
    char buf[4096];
    const ssize_t n = readlink(("/proc/" + std::to_string(pid) + "/exe").c_str(), buf, sizeof buf - 1);
    if (n <= 0) return "";
    std::string p(buf, (size_t)n);
    if (p.size() > 10 && p.compare(p.size() - 10, 10, " (deleted)") == 0) p.resize(p.size() - 10);
    return p.substr(p.rfind('/') + 1);
}
long parentPid(long pid) {
    std::ifstream st("/proc/" + std::to_string(pid) + "/stat");
    std::string all((std::istreambuf_iterator<char>(st)), {});
    const size_t r = all.rfind(')');
    if (r == std::string::npos) return 0;
    char state; long ppid = 0;
    return sscanf(all.c_str() + r + 1, " %c %ld", &state, &ppid) == 2 ? ppid : 0;
}
bool isGameWindow(Window c) {
    std::string cls, inst;
    XClassHint ch{};
    if (XGetClassHint(dpy, c, &ch)) {
        if (ch.res_name) { inst = ch.res_name; XFree(ch.res_name); }
        if (ch.res_class) { cls = ch.res_class; XFree(ch.res_class); }
    }
    long pid = 0;
    {
        Atom got; int fmt; unsigned long n, after; unsigned char* p = nullptr;
        if (XGetWindowProperty(dpy, c, XInternAtom(dpy, "_NET_WM_PID", False), 0, 1, False, XA_CARDINAL,
                               &got, &fmt, &n, &after, &p) == Success && p && n) pid = *(long*)p;
        if (p) XFree(p);
    }
    bool steamEnv = false, wine = false, engine = false;
    std::vector<std::string> ancestors;
    if (pid > 1) {
        std::ifstream env("/proc/" + std::to_string(pid) + "/environ");
        std::string var;
        while (std::getline(env, var, '\0'))
            if ((var.rfind("SteamAppId=", 0) == 0 || var.rfind("SteamGameId=", 0) == 0) &&
                var.substr(var.find('=') + 1) != "" && var.substr(var.find('=') + 1) != "0") steamEnv = true;
        const std::string exe = lowerStr(exeName(pid));
        wine = exe.find("wine") != std::string::npos ||
               (exe.size() > 4 && exe.compare(exe.size() - 4, 4, ".exe") == 0);
        for (long p = parentPid(pid), i = 0; p > 1 && i < 32; p = parentPid(p), i++) ancestors.push_back(exeName(p));
        engine = loadsGameEngine(pid);
    }
    const bool game = gameIdentity(cls, inst, ancestors, steamEnv, wine, gameDesktops(), engine);
    dbg("jogo? 0x%lx %s/%s steam=%d wine=%d motor=%d -> %d", c, inst.c_str(), cls.c_str(), steamEnv, wine, engine, game);
    return game;
}
// Só a janela principal do jogo: diálogos, janelas filhas e janelinhas (instaladores do Wine,
// avisos) ficam como estão.
bool mainGameWindow(const Frame& f) {
    Window owner = None;
    if (XGetTransientForHint(dpy, f.client, &owner) && owner) return false;
    if (f.reqW < 640 || f.reqH < 400) return false;
    Atom got; int fmt; unsigned long n, after; unsigned char* p = nullptr;
    bool normal = true;
    if (XGetWindowProperty(dpy, f.client, aWindowType, 0, 8, False, XA_ATOM, &got, &fmt, &n, &after, &p) ==
            Success && p && n)
        normal = ((Atom*)p)[0] == XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_NORMAL", False);
    if (p) XFree(p);
    return normal;
}
// Jogo reconhecido passa a ecrã inteiro, mesmo que abra em janela: sem barra de título, por
// cima da barra de tarefas, modo de jogo e rato preso ao ecrã. O F11 do jogo volta a janela.
void considerGame(Frame& f) {
    if (f.fullscreen || f.gameOptOut || f.minimized) return;
    if (f.game < 0) f.game = mainGameWindow(f) && isGameWindow(f.client) ? 1 : 0;
    if (f.game) setFullscreen(f, true);
}

// Enquanto a janela ativa está em ecrã inteiro (_NET_WM_STATE_FULLSCREEN, o que os
// jogos pedem), o rato não sai desse ecrã. Só o pedido explícito conta: uma janela
// sem moldura maximizada (Electron, browsers) também cobre o ecrã e não é um jogo. Barreiras XFixes: não roubam o rato
// à aplicação. Minimizar, mudar de janela ou de área solta-o.
bool gHasBarriers = false;
std::vector<PointerBarrier> gBarriers;
void updateConfinement() {
    if (!gHasBarriers) return;
    for (const PointerBarrier b : gBarriers) XFixesDestroyPointerBarrier(dpy, b);
    gBarriers.clear();
    const auto it = frames.find(activeClient);
    if (it == frames.end()) return;
    const Frame& f = it->second;
    if (f.minimized || f.desktop != gDesktop || !f.fullscreen) return;
    if (nigor_display::monitors(dpy).size() < 2) return;
    const auto m = nigor_display::containing(dpy, {f.x, f.y, f.w, f.h});
    const int x2 = m.x + m.w, y2 = m.y + m.h;
    gBarriers.push_back(XFixesCreatePointerBarrier(dpy, root, m.x, m.y, m.x, y2, 0, 0, nullptr));
    gBarriers.push_back(XFixesCreatePointerBarrier(dpy, root, x2, m.y, x2, y2, 0, 0, nullptr));
    gBarriers.push_back(XFixesCreatePointerBarrier(dpy, root, m.x, m.y, x2, m.y, 0, 0, nullptr));
    gBarriers.push_back(XFixesCreatePointerBarrier(dpy, root, m.x, y2, x2, y2, 0, 0, nullptr));
}

Atom aNumDesktops, aCurDesktop, aWmDesktop, aShowingDesktop, aSnap;
std::vector<Window> gShowDesktopHidden;   // janelas que o Super+D minimizou

void publishCardinal(Window w, Atom a, long v) {
    XChangeProperty(dpy, w, a, XA_CARDINAL, 32, PropModeReplace, (unsigned char*)&v, 1);
}
void publishDesktops() {
    publishCardinal(root, aNumDesktops, gDesktopCount);
    publishCardinal(root, aCurDesktop, gDesktop);
}
void applyDesktopVisibility(Frame& f) {
    if (f.desktop == gDesktop && !f.minimized) XMapWindow(dpy, f.frame);
    else XUnmapWindow(dpy, f.frame);   // o cliente continua mapeado dentro da moldura
    syncGrip(f);
}
void setShowingDesktop(bool on) {
    if (on) {
        gShowDesktopHidden.clear();
        for (auto& [c, f] : frames)
            if (f.desktop == gDesktop && !f.minimized) gShowDesktopHidden.push_back(c);
        for (const Window c : gShowDesktopHidden) minimizeWindow(c);
    } else {
        for (const Window c : gShowDesktopHidden) {
            auto it = frames.find(c);
            if (it != frames.end() && it->second.minimized && it->second.desktop == gDesktop)
                restoreWindow(c);
        }
        gShowDesktopHidden.clear();
    }
    publishCardinal(root, aShowingDesktop, on ? 1 : 0);
    XFlush(dpy);
}
// Super+D: com janelas visíveis minimiza-as todas; sem nenhuma, repõe as que minimizou.
void toggleShowingDesktop() {
    bool anyVisible = false;
    for (auto& [c, f] : frames) { (void)c; anyVisible |= f.desktop == gDesktop && !f.minimized; }
    setShowingDesktop(anyVisible);
}
void switchDesktop(int d) {
    d = std::clamp(d, 0, gDesktopCount - 1);
    if (d == gDesktop) return;
    gShowDesktopHidden.clear();
    publishCardinal(root, aShowingDesktop, 0);
    if (gResize) endResize();
    gDesktop = d;
    for (auto& [c, f] : frames) { (void)c; applyDesktopVisibility(f); }
    std::vector<int> used;
    for (auto& [c, f] : frames) { (void)c; used.push_back(f.desktop); }
    gDesktopCount = trimDesktopCount(used, gDesktopCount, gDesktop);
    publishDesktops();
    updateConfinement();
    const auto last = gLastActive.find(d);
    if (last != gLastActive.end() && frames.count(last->second) && !frames[last->second].minimized &&
        frames[last->second].desktop == d)
        setActiveWindow(last->second);
    else
        focusNextVisible(0);
    XFlush(dpy);
}
void setDesktopCount(int n) {
    std::vector<int> used;
    for (auto& [c, f] : frames) { (void)c; used.push_back(f.desktop); }
    int need = gDesktop + 1;
    for (const int d : used) need = std::max(need, d + 1);
    gDesktopCount = std::clamp(n, need, kMaxDesktops);
    publishDesktops();
}
void moveToDesktop(Window c, int d) {
    auto it = frames.find(c);
    if (it == frames.end()) return;
    d = std::clamp(d, 0, kMaxDesktops - 1);
    if (d >= gDesktopCount) setDesktopCount(d + 1);
    it->second.desktop = d;
    publishCardinal(c, aWmDesktop, d);
    applyDesktopVisibility(it->second);
    if (activeClient == c && d != gDesktop) focusNextVisible(c);
    XFlush(dpy);
}

// Prevenção de roubo de foco (EWMH): a barra, o Alt+Tab e os painéis (origem 2) repõem sempre.
// A própria aplicação (origem 1, ou 0 antiga) só repõe se trouxer uma interação do utilizador
// claramente posterior à minimização: o Electron/Chromium pede ativação logo a seguir ao Super+D,
// e com a hora de largar a tecla Super (que ainda recebe), uns milissegundos depois de minimizar.
constexpr int32_t kActivationGraceMs = 1500;
bool activationRestores(const Frame& f, long source, Time when) {
    if (source == 2) return true;
    if (!when || !f.minimizedAt) return false;
    return static_cast<int32_t>(static_cast<uint32_t>(when) - static_cast<uint32_t>(f.minimizedAt)) > kActivationGraceMs;
}
void handleClientMessage(XClientMessageEvent& ev) {
    if (ev.message_type == aCurDesktop && ev.format == 32) { switchDesktop((int)ev.data.l[0]); return; }
    if (ev.message_type == aNumDesktops && ev.format == 32) { setDesktopCount((int)ev.data.l[0]); return; }
    if (ev.message_type == aWmDesktop && ev.format == 32) { moveToDesktop(ev.window, (int)ev.data.l[0]); return; }
    if (ev.message_type == aShowingDesktop && ev.format == 32) {
        // 0 e 1 como no EWMH; 2 (do nigor-wm --msg show-desktop) alterna.
        if (ev.data.l[0] == 2) toggleShowingDesktop();
        else setShowingDesktop(ev.data.l[0] != 0);
        return;
    }
    if (ev.message_type == aSnap && ev.format == 32) {
        auto it = frames.find(ev.window);
        if (it != frames.end() && !it->second.minimized)
            snapTo(it->second, nextZone(it->second.maximized ? ZMax : it->second.snap, (char)ev.data.l[0]));
        return;
    }
    if (ev.message_type == aActive && ev.format == 32) {
        Window c = ev.window;
        if (frames.count(c)) {
            if (frames[c].desktop != gDesktop) switchDesktop(frames[c].desktop);
            if (frames[c].minimized) {
                if (activationRestores(frames[c], ev.data.l[0], (Time)ev.data.l[1])) restoreWindow(c);
            } else setActiveWindow(c);
        }
    } else if (ev.message_type == aMoveResize && ev.format == 32) {
        // A barra de título da própria aplicação pede para mover/redimensionar.
        auto it = frames.find(ev.window);
        if (it == frames.end()) return;
        const int edges = edgesForMoveResize(ev.data.l[2]);
        if (ev.data.l[2] == 8 || edges > 0) {
            XUngrabPointer(dpy, CurrentTime);  // o clique ainda é da aplicação
            beginResize(it->second, (int)ev.data.l[0], (int)ev.data.l[1],
                        edges > 0 ? edges : EDGE_NONE, ev.data.l[2] == 8);
        } else {
            endResize();
        }
    } else if (ev.message_type == aChangeState && ev.data.l[0] == 3 /*IconicState*/) {
        if (frames.count(ev.window)) minimizeWindow(ev.window);
    } else if (ev.message_type == aClose) {
        auto it = frames.find(ev.window);
        if (it != frames.end()) closeClient(it->second);
    } else if (ev.message_type == aNetWMState && ev.format == 32) {
        long s = ev.data.l[0];
        Atom s1 = (Atom)ev.data.l[1], s2 = (Atom)ev.data.l[2];
        auto it = frames.find(ev.window);
        if (it == frames.end()) return;
        if (s1 == aFullscreen || s2 == aFullscreen) {
            const bool on = s == 1 || (s == 2 && !it->second.fullscreen);
            if (!on) it->second.gameOptOut = true;   // F11 do jogo: respeitar a janela
            setFullscreen(it->second, on);
            return;
        }
        if (s1 == aMaxV || s1 == aMaxH || s2 == aMaxV || s2 == aMaxH) {
            bool isMax = it->second.maximized;
            if (s == 1 && !isMax) toggleMaximize(ev.window);
            else if ((s == 0 || s == 2) && isMax)
                toggleMaximize(ev.window);
            return;
        }
        if (s == 3) minimizeWindow(ev.window);
        else if (s == 1 && it->second.minimized) restoreWindow(ev.window);
    }
}

}  // namespace

// ---------- selftest ----------
static int selftest() {
    int fails = 0;
    auto check = [&](bool ok, const char* what) {
        printf("  %s %s\n", ok ? "OK  " : "FAIL", what);
        if (!ok) fails++;
    };
    // resizeEdgesAt: canto inferior direito de um frame 400x300, tbh22 bw2
    check(resizeEdgesAt(400, 300, 22, 2, 398, 298) == (EDGE_RIGHT | EDGE_BOTTOM),
          "canto inferior-direito = RIGHT|BOTTOM");
    check(resizeEdgesAt(400, 300, 22, 2, 398, 150) == EDGE_RIGHT,
          "meia-direita = RIGHT");
    check(resizeEdgesAt(400, 300, 22, 2, 200, 150) == EDGE_NONE,
          "centro = NONE");
    check(resizeEdgesAt(400, 300, 22, 2, 1, 150) == EDGE_LEFT, "esquerda = LEFT");
    // anel exterior de um frame 400x300 sem borda: 412x312, faixa de 6 px
    check(resizeEdgesAt(412, 312, 0, 0, 3, 150) == EDGE_LEFT, "anel: faixa esquerda");
    check(resizeEdgesAt(412, 312, 0, 0, 409, 309) == (EDGE_RIGHT | EDGE_BOTTOM), "anel: canto inferior-direito");
    check(resizeEdgesAt(412, 312, 0, 0, 200, 2) == EDGE_TOP, "anel: faixa de cima");
    // janela maximizada 1920x1080: o pixel 1919 do ecrã é x=1925 no anel
    check(resizeEdgesAt(1932, 1092, 0, GRIP_IN, 1925, 500) == EDGE_RIGHT, "anel: pixel da borda direita do ecrã");
    check(resizeEdgesAt(1932, 1092, 0, GRIP_IN, 6, 500) == EDGE_LEFT, "anel: pixel da borda esquerda do ecrã");
    // maximize com barra 30 em baixo, ecrã 1920x1080
    check(maxAreaY(1080, 30, false, false) == 0, "workY bottom-bar = 0");
    check(maxAreaH(1080, 30, false) == 1050, "workH = 1080-30");
    check(maxAreaH(1080, 30, true) == 1080, "workH bar-hidden = full");
    check(maxAreaY(1080, 30, true, false) == 30, "workY top-bar = 30");
    // baseline do título
    check(titleBaselineFor(22, 13) == (22 + 13) / 2 - 2, "titleBaseline fórmula");
    // clamp
    int x = 5000, y = -10;
    clampPos(x, y, 400, 1920, 1080);
    check(x == 1920 - 60 && y == 0, "clamp fora do ecrã");
    check(titleButtonAt(400, 0, 20, 340, 10) == 0, "minimize button");
    check(titleButtonAt(400, 0, 20, 365, 10) == 1, "maximize button");
    check(titleButtonAt(400, 0, 20, 390, 10) == 2, "close button");
    check(titleButtonAt(400, 0, 20, 100, 10) == -1, "title is not a button");
    check(titleButtonAt(400, 0, 20, 390, 21) == -1, "client area is not a button");
    check(edgesForMoveResize(4) == (EDGE_BOTTOM | EDGE_RIGHT), "moveresize 4 = canto inferior-direito");
    check(edgesForMoveResize(7) == EDGE_LEFT, "moveresize 7 = esquerda");
    check(yClearOfBar(700, 400, 0, 1050) == 650, "janela sob a barra sobe o necessário");
    check(yClearOfBar(100, 400, 0, 1050) == 100, "janela longe da barra não mexe");
    check(yClearOfBar(10, 2000, 0, 1050) == 0, "janela mais alta que a área não sai por cima");
    check(yClearOfBar(5, 400, 30, 1050) == 30, "barra em cima empurra para baixo");
    check(edgesForMoveResize(8) == -1 && edgesForMoveResize(11) == -1, "moveresize mover/cancelar não são arestas");
    // dimensões e cascata: os dois modos como um frame sai do ecrã
    {
        int w = 2560, h = 2000;
        clampSize(w, h, 1920, 1080);
        check(w == 1920 && h == 1080, "frame maior que o ecrã é limitado");
        clampSize(w, h, 1920, 1080);
        check(w == 1920 && h == 1080, "limite é estável");
    }
    {
        int x = 0, y = 0;
        cascadePos(0, 0, x, y);
        check(x == 40 && y == 40, "cascade slot 0");
        cascadePos(3, 30, x, y);
        check(x == 124 && y == 154, "cascade slot 3 com barra em cima");
        cascadePos(8, 0, x, y);
        check(x == 40 && y == 40, "cascade recomeça após 8 janelas");
    }
    check(trimDesktopCount({0, 0}, 3, 0) == 1, "áreas vazias do fim desaparecem ao sair");
    check(trimDesktopCount({0, 2}, 3, 0) == 3, "uma área com janelas fica");
    check(trimDesktopCount({}, 4, 2) == 3, "a área atual nunca desaparece");
    check(trimDesktopCount({}, 0, 0) == 1, "há sempre pelo menos uma área");
    check(nextZone(ZNone, 'L') == ZLeft && nextZone(ZLeft, 'R') == ZRestore && nextZone(ZLeft, 'U') == ZTopLeft,
          "snap: Super+← metade, Super+→ volta, Super+↑ quarto");
    check(nextZone(ZNone, 'U') == ZMax && nextZone(ZMax, 'D') == ZRestore && nextZone(ZNone, 'D') == ZMin,
          "snap: ↑ maximiza, ↓ restaura e depois minimiza");
    check(nextZone(ZBotRight, 'D') == ZMin && nextZone(ZTopRight, 'L') == ZTopLeft, "snap: quartos");
    {
        const nigor_display::Rect a{0, 0, 1920, 1032};
        const auto l = zoneRect(a, ZLeft), r = zoneRect(a, ZRight), q = zoneRect(a, ZBotRight);
        check(l.w + r.w == 1920 && r.x == 960 && l.h == 1032 && q.x == 960 && q.y == 516 && q.h == 516,
              "snap: metades e quartos cobrem a área");
        const nigor_display::Rect m{1920, 0, 1360, 768};
        check(dragZone(1920, 400, m) == ZLeft && dragZone(3279, 400, m) == ZRight && dragZone(2500, 0, m) == ZMax &&
              dragZone(1920, 10, m) == ZTopLeft && dragZone(3279, 767, m) == ZBotRight && dragZone(2500, 400, m) == ZNone,
              "snap: bordas e cantos do 2.º ecrã");
    }
    {
        Frame f; f.minimized = true; f.minimizedAt = 1000;
        check(activationRestores(f, 2, 0), "ativar: barra/Alt+Tab repõe sempre");
        check(!activationRestores(f, 1, 990) && !activationRestores(f, 1, 1000), "ativar: app sem interação nova não repõe");
        check(!activationRestores(f, 1, 0) && !activationRestores(f, 0, 0), "ativar: app sem hora não repõe");
        check(!activationRestores(f, 1, 1090), "ativar: largar a tecla Super logo a seguir não repõe");
        check(activationRestores(f, 1, 4000), "ativar: app com interação posterior repõe");
        f.minimizedAt = 0xFFFFFF00u;
        check(activationRestores(f, 1, 0x1000), "ativar: hora X com volta do contador");
        f.minimizedAt = 0;
        check(!activationRestores(f, 1, 5000), "ativar: hora da minimização desconhecida não repõe");
    }
    {
        const std::set<std::string> desks = {"horizon", "sober", "minecraft-launcher", "steam"};
        check(gameIdentity("horizon", "horizon", {}, false, false, desks), "jogo: app com Categories=Game");
        check(!gameIdentity("Horizon-launcher", "horizon-launcher", {}, false, false, desks), "jogo: lançador não é jogo");
        check(!gameIdentity("Steam", "steam", {}, false, false, desks), "jogo: cliente Steam não é jogo");
        check(gameIdentity("java", "java", {"bash", "minecraft-launcher"}, false, false, desks), "jogo: lançado por um lançador");
        check(gameIdentity("x", "steam_app_1234", {}, false, false, {}), "jogo: steam_app_*");
        check(gameIdentity("Game.exe", "game.exe", {}, true, false, {}), "jogo: SteamAppId no ambiente");
        check(!gameIdentity("com.anthropic.Claude", "com.anthropic.claude", {"systemd"}, false, false, desks),
              "jogo: Claude maximizado não é jogo");
        check(gameIdentity("Minecraft", "minecraft", {}, false, false, {}, true), "jogo: motor de jogo carregado");
        check(!gameIdentity("steam", "steam", {}, false, false, {}, true), "jogo: lançador com SDL não é jogo");
        check(engineLibrary("/usr/lib/libSDL2-2.0.so.0") && engineLibrary("/x/natives/liblwjgl_glfw.so") &&
              engineLibrary("/g/UnityPlayer.so") && !engineLibrary("/usr/lib/libGL.so.1") &&
              !engineLibrary("/usr/lib/libgdk-3.so"), "jogo: bibliotecas de motor");
    }
    const auto left = reserveDock({100, 50, 900, 600}, 48, 2);
    if (left.x != 148 || left.y != 50 || left.w != 852 || left.h != 600) {
        ++fails;
        puts("FAIL Dock à esquerda: reserva da área útil");
    }
    printf("wm selftest: %d falhas\n", fails);
    return fails ? 1 : 0;
}

// nigor-wm --msg ORDEM: fala com o nigor-wm em execução (é o que os atalhos chamam).
// show-desktop | desktop-next | desktop-prev | desktop-new | desktop N | move-next | move-prev
static int sendMessage(int argc, char** argv) {
    Display* d = XOpenDisplay(nullptr);
    if (!d) return 1;
    const Window r = DefaultRootWindow(d);
    auto get = [&](const char* name, long fallback) {
        Atom type; int format; unsigned long n, after; unsigned char* p = nullptr;
        long v = fallback;
        if (XGetWindowProperty(d, r, XInternAtom(d, name, False), 0, 1, False, AnyPropertyType, &type,
                               &format, &n, &after, &p) == Success && p) {
            if (n == 1) v = *(long*)p;
            XFree(p);
        }
        return v;
    };
    auto send = [&](Window w, const char* name, long value) {
        XEvent e{};
        e.xclient.type = ClientMessage;
        e.xclient.window = w;
        e.xclient.message_type = XInternAtom(d, name, False);
        e.xclient.format = 32;
        e.xclient.data.l[0] = value;
        e.xclient.data.l[1] = CurrentTime;
        XSendEvent(d, r, False, SubstructureRedirectMask | SubstructureNotifyMask, &e);
    };
    const std::string order = argc > 2 ? argv[2] : "";
    const long cur = get("_NET_CURRENT_DESKTOP", 0), count = get("_NET_NUMBER_OF_DESKTOPS", 1);
    const Window active = (Window)get("_NET_ACTIVE_WINDOW", 0);
    int status = 0;
    if (order == "show-desktop") send(r, "_NET_SHOWING_DESKTOP", 2);
    else if (order == "desktop-next") { if (cur + 1 < count) send(r, "_NET_CURRENT_DESKTOP", cur + 1); }
    else if (order == "desktop-prev") { if (cur > 0) send(r, "_NET_CURRENT_DESKTOP", cur - 1); }
    else if (order == "desktop-new") {
        send(r, "_NET_NUMBER_OF_DESKTOPS", count + 1);
        send(r, "_NET_CURRENT_DESKTOP", count);
    } else if (order == "desktop" && argc > 3) send(r, "_NET_CURRENT_DESKTOP", atol(argv[3]));
    else if (order == "snap" && argc > 3 && active && strchr("LRUD", argv[3][0]) && argv[3][0])
        send(active, "_NIGOR_SNAP", argv[3][0]);
    else if ((order == "move-next" || order == "move-prev") && active) {
        const long to = order == "move-next" ? cur + 1 : cur - 1;
        if (to >= 0 && to < kMaxDesktops) {
            send(active, "_NET_WM_DESKTOP", to);     // a janela vai e a vista segue-a
            send(r, "_NET_CURRENT_DESKTOP", to);
        }
    } else {
        fprintf(stderr, "uso: nigor-wm --msg show-desktop|desktop-next|desktop-prev|desktop-new|"
                        "desktop N|move-next|move-prev\n");
        status = 2;
    }
    XCloseDisplay(d);
    return status;
}

int main(int argc, char** argv) {
    if (argc > 1 && !strcmp(argv[1], "--selftest")) return selftest();
    if (argc > 1 && !strcmp(argv[1], "--msg")) return sendMessage(argc, argv);
    gDebug = getenv("NIGOR_WM_DEBUG") != nullptr;
    dpy = XOpenDisplay(nullptr);
    if (!dpy) { fprintf(stderr, "nigor-wm: sem display\n"); return 1; }
    screen = DefaultScreen(dpy);
    root = RootWindow(dpy, screen);
    screenW = DisplayWidth(dpy, screen);
    screenH = DisplayHeight(dpy, screen);
    randrBase=nigor_display::subscribe(dpy);
    aSupporting = XInternAtom(dpy, "_NET_SUPPORTING_WM_CHECK", False);
    aWmName = XInternAtom(dpy, "_NET_WM_NAME", False);
    aClientList = XInternAtom(dpy, "_NET_CLIENT_LIST", False);
    aActive = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);
    aClose = XInternAtom(dpy, "_NET_CLOSE_WINDOW", False);
    aState = XInternAtom(dpy, "WM_STATE", False);
    aNetWMState = XInternAtom(dpy, "_NET_WM_STATE", False);
    aProtocols = XInternAtom(dpy, "WM_PROTOCOLS", False);
    aDelete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    aTakeFocus = XInternAtom(dpy, "WM_TAKE_FOCUS", False);
    aWindowType = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False);
    aTypeDock = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DOCK", False);
    aTypeDesktop = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DESKTOP", False);
    aTypeUtility = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_UTILITY", False);
    aTypeToolbar = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_TOOLBAR", False);
    aTypeSplash = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_SPLASH", False);
    aHidden = XInternAtom(dpy, "_NIGOR_BAR_HIDDEN", False);
    aBarRect = XInternAtom(dpy, "_NIGOR_BAR_RECT", False);
    aMaxV = XInternAtom(dpy, "_NET_WM_STATE_MAXIMIZED_VERT", False);
    aMaxH = XInternAtom(dpy, "_NET_WM_STATE_MAXIMIZED_HORZ", False);
    aUtf8 = XInternAtom(dpy, "UTF8_STRING", False);
    aMotifHints = XInternAtom(dpy, "_MOTIF_WM_HINTS", False);
    aGtkExtents = XInternAtom(dpy, "_GTK_FRAME_EXTENTS", False);
    aMoveResize = XInternAtom(dpy, "_NET_WM_MOVERESIZE", False);
    aChangeState = XInternAtom(dpy, "WM_CHANGE_STATE", False);
    aNumDesktops = XInternAtom(dpy, "_NET_NUMBER_OF_DESKTOPS", False);
    aCurDesktop = XInternAtom(dpy, "_NET_CURRENT_DESKTOP", False);
    aWmDesktop = XInternAtom(dpy, "_NET_WM_DESKTOP", False);
    aShowingDesktop = XInternAtom(dpy, "_NET_SHOWING_DESKTOP", False);
    aSnap = XInternAtom(dpy, "_NIGOR_SNAP", False);
    aFullscreen = XInternAtom(dpy, "_NET_WM_STATE_FULLSCREEN", False);
    {
        int event = 0, error = 0, major = 5, minor = 0;
        gHasBarriers = XFixesQueryExtension(dpy, &event, &error) &&
                       XFixesQueryVersion(dpy, &major, &minor) && major >= 5;
    }

    XSetErrorHandler(xErrorHandler);
    XSelectInput(dpy, root,
                 SubstructureRedirectMask | SubstructureNotifyMask |
                     StructureNotifyMask | PropertyChangeMask |
                     FocusChangeMask);
    XSync(dpy, False);  // força entrega assíncrona do BadAccess
    if (gWmConflict) {
        fprintf(stderr, "nigor-wm: outro WM ativo — não posso gerir janelas\n");
        return 2;
    }

    gc = XCreateGC(dpy, root, 0, nullptr);
    applyWmConfig();

    // anunciar WM
    Window helper = XCreateSimpleWindow(dpy, root, -10, -10, 1, 1, 0, 0, 0);
    XChangeProperty(dpy, helper, aWmName, aUtf8, 8, PropModeReplace,
                    (const unsigned char*)"nigor-wm", 8);
    long hv = helper;
    XChangeProperty(dpy, root, aSupporting, XA_WINDOW, 32, PropModeReplace,
                    (unsigned char*)&hv, 1);
    XChangeProperty(dpy, helper, aSupporting, XA_WINDOW, 32, PropModeReplace,
                    (unsigned char*)&hv, 1);
    XStoreName(dpy, helper, "nigor-wm");
    // Sem esta lista as aplicações assumem que mover/maximizar não existem e
    // a barra de título delas fica sem efeito.
    Atom supported[] = {aSupporting, aClientList, aActive, aClose, aNetWMState,
                        aMaxV, aMaxH, aMoveResize, aGtkExtents, aNumDesktops,
                        aCurDesktop, aWmDesktop, aShowingDesktop, aFullscreen};
    XChangeProperty(dpy, root, XInternAtom(dpy, "_NET_SUPPORTED", False), XA_ATOM,
                    32, PropModeReplace, (unsigned char*)supported,
                    sizeof supported / sizeof supported[0]);

    signal(SIGHUP, onConfigHup);
    publishDesktops();
    publishCardinal(root, aShowingDesktop, 0);
    frameExistingWindows();

    for (;;) {
        if (reloadFlag) { reloadFlag = 0; applyWmConfig(); }
        if (!XPending(dpy)) {
            pollfd input{ConnectionNumber(dpy), POLLIN, 0};
            poll(&input, 1, 200);
            continue;
        }
        XEvent ev;
        XNextEvent(dpy, &ev);
        if(nigor_appearance::changed(dpy,ev)){applyWmConfig();continue;}
        if(nigor_display::changed(dpy,ev,randrBase)) {
            const auto size=nigor_display::rootRect(dpy);
            screenW=size.w;screenH=size.h;onScreenResize();
        }
        if(ev.type==PropertyNotify && ev.xproperty.window==root &&
           ev.xproperty.atom==XInternAtom(dpy,"_NIGOR_BAR_AUTO_HIDE",False)) onScreenResize();
        if(ev.type==PropertyNotify && ev.xproperty.window==root &&
           (ev.xproperty.atom==aHidden || ev.xproperty.atom==aBarRect || isSecondaryBarAtom(ev.xproperty.atom)))
            onBarVisibility();
        switch (ev.type) {
            case MapRequest: {
                Window c = ev.xmaprequest.window;
                auto it = frames.find(c);
                if (it != frames.end()) {
                    if (it->second.minimized) restoreWindow(c);
                } else {
                    frameWindow(c);
                }
                break;
            }
            case ConfigureRequest: {
                Window c = ev.xconfigurerequest.window;
                if (!frames.count(c)) {
                    XWindowChanges wc{};
                    wc.x = ev.xconfigurerequest.x;
                    wc.y = ev.xconfigurerequest.y;
                    wc.width = ev.xconfigurerequest.width;
                    wc.height = ev.xconfigurerequest.height;
                    wc.border_width = ev.xconfigurerequest.border_width;
                    wc.sibling = ev.xconfigurerequest.above;
                    wc.stack_mode = ev.xconfigurerequest.detail;
                    XConfigureWindow(dpy, c, ev.xconfigurerequest.value_mask, &wc);
                    XFlush(dpy);
                    break;
                }
                Frame& f = frames[c];
                if (f.fullscreen) { sendConfigureNotify(f); break; }
                unsigned m = ev.xconfigurerequest.value_mask;
                int nw = (m & CWWidth) ? ev.xconfigurerequest.width : f.w - 2 * bwOf(f);
                int nh = (m & CWHeight) ? ev.xconfigurerequest.height : f.h - tbhOf(f) - 2 * bwOf(f);
                f.reqW = nw; f.reqH = nh;
                if (f.maximized) {
                    f.rx = (m & CWX) ? ev.xconfigurerequest.x : f.rx;
                    f.ry = (m & CWY) ? ev.xconfigurerequest.y : f.ry;
                    f.rw = nw; f.rh = nh;
                    applyMaximized(f);
                } else {
                    applyFrameGeometry(f, f.x, f.y,
                                       nw + 2 * bwOf(f),
                                       nh + tbhOf(f) + 2 * bwOf(f),
                                       false, (m & (CWWidth | CWHeight)) != 0);
                }
                considerGame(f);   // jogo que passa a ocupar o ecrã (sem moldura do tamanho do monitor)
                break;
            }
            case UnmapNotify: {
                auto it = frames.find(ev.xunmap.window);
                if (it != frames.end() &&
                    (ev.xunmap.event == it->second.frame || ev.xunmap.send_event)) {
                    if (it->second.ignoreUnmaps && !ev.xunmap.send_event)
                        --it->second.ignoreUnmaps;
                    else unframeWindow(ev.xunmap.window);
                }
                break;
            }
            case DestroyNotify:
                if (frames.count(ev.xdestroywindow.window))
                    unframeWindow(ev.xdestroywindow.window, true);
                break;
            case ReparentNotify:
                if (ev.xreparent.parent == root &&
                    ev.xreparent.window != helper &&
                    frames.count(ev.xreparent.window))
                    unframeWindow(ev.xreparent.window);
                break;
            case ConfigureNotify:
                if (ev.xconfigure.window == root &&
                    (ev.xconfigure.width != screenW ||
                     ev.xconfigure.height != screenH)) {
                    screenW = ev.xconfigure.width;
                    screenH = ev.xconfigure.height;
                    onScreenResize();
                }
                break;
            case ClientMessage:
                handleClientMessage(ev.xclient);
                break;
            case ButtonPress: {
                if (auto g = gripToClient.find(ev.xbutton.window);
                    g != gripToClient.end()) {
                    Frame& f = frames[g->second];
                    int e = resizeEdgesAt(f.w + 2 * GRAB, f.h + 2 * GRAB, 0, GRIP_IN,
                                          ev.xbutton.x, ev.xbutton.y);
                    if (e && ev.xbutton.button == Button1)
                        beginResize(f, ev.xbutton.x_root, ev.xbutton.y_root, e, false);
                    break;
                }
                Window fw = frameByAnyWindow(ev.xbutton.window);
                if (!fw || !frameToClient.count(fw)) break;
                Frame& f = frames[frameToClient[fw]];
                if (ev.xbutton.window == f.client) {
                    // Clique no conteúdo: ativar sem tratar como título/resize.
                    setActiveWindow(f.client);
                    XAllowEvents(dpy, ReplayPointer, ev.xbutton.time);
                    XFlush(dpy);
                    break;
                }
                int lx = ev.xbutton.x, ly = ev.xbutton.y;
                static Time lastBtn = 0;
                static Window lastBtnWin = 0;
                bool dbl = (ev.xbutton.time - lastBtn < 400 &&
                            lastBtnWin == fw);
                lastBtn = ev.xbutton.time;
                lastBtnWin = fw;
                if (ev.xbutton.button == Button1) {
                    setActiveWindow(f.client);
                    int button = titleButtonAt(f.w, bwOf(f), tbhOf(f), lx, ly);
                    if (button == 0) { minimizeWindow(f.client); break; }
                    if (button == 1) { toggleMaximize(f.client); break; }
                    if (button == 2) { closeClient(f); break; }
                    if (dbl && ly < tbhOf(f) + bwOf(f))
                        toggleMaximize(f.client);
                    else if (ly < tbhOf(f) + bwOf(f))
                        beginResize(f, ev.xbutton.x_root, ev.xbutton.y_root,
                                    EDGE_NONE, true);
                    else {
                        int e = resizeEdgesAt(f.w, f.h, tbhOf(f),
                                              bwOf(f), lx, ly);
                        if (e) beginResize(f, ev.xbutton.x_root,
                                           ev.xbutton.y_root, e, false);
                    }
                } else if (ev.xbutton.button == Button3 &&
                           ly < tbhOf(f) + bwOf(f)) {
                    minimizeWindow(f.client);
                }
                break;
            }
            case MotionNotify:
                if (auto g = gripToClient.find(ev.xmotion.window);
                    !gResize && g != gripToClient.end()) {
                    const Frame& f = frames[g->second];
                    static Window lastWin = 0;
                    static int lastEdges = -1;
                    int e = resizeEdgesAt(f.w + 2 * GRAB, f.h + 2 * GRAB, 0, GRIP_IN,
                                          ev.xmotion.x, ev.xmotion.y);
                    if (lastWin != f.grip || lastEdges != e) {
                        setResizeCursor(f.grip, e);
                        lastWin = f.grip; lastEdges = e;
                    }
                    break;
                }
                if (gResize) {
                    // O rato gera eventos mais depressa do que o desenho
                    // acompanha. Só interessa a posição mais recente: drena a
                    // fila e aplica a última, em vez de mover passo a passo.
                    int gx = ev.xmotion.x_root, gy = ev.xmotion.y_root;
                    XEvent more;
                    while (XCheckTypedWindowEvent(dpy, ev.xmotion.window,
                                                  MotionNotify, &more)) {
                        gx = more.xmotion.x_root;
                        gy = more.xmotion.y_root;
                    }
                    updateResize(gx, gy);
                }
                break;
            case ButtonRelease:
                endResize();
                break;
            case EnterNotify: {
                Window fw = frameByAnyWindow(ev.xcrossing.window);
                if (fw && frameToClient.count(fw)) {
                    int e = 0;  // cursor de resize ao passar nas bordas
                    Frame& f = frames[frameToClient[fw]];
                    e = resizeEdgesAt(f.w, f.h, tbhOf(f), bwOf(f),
                                      ev.xcrossing.x, ev.xcrossing.y);
                    setResizeCursor(fw, e);
                    // Hover apenas muda o cursor; foco exige clique.
                }
                break;
            }
            case Expose: {
                auto it = frameToClient.find(ev.xexpose.window);
                if (it != frameToClient.end() && ev.xexpose.count == 0)
                    drawFrameTitle(frames[it->second]);
                break;
            }
            case PropertyNotify:
                if (ev.xproperty.atom == aState) {
                    auto it = frames.find(ev.xproperty.window);
                    if (it != frames.end() && it->second.minimized && !it->second.minimizedAt)
                        it->second.minimizedAt = ev.xproperty.time;
                }
                if (frames.count(ev.xproperty.window) &&
                    (ev.xproperty.atom == aWmName || ev.xproperty.atom == XA_WM_NAME))
                    redrawFrameBorders(ev.xproperty.window);
                if (ev.xproperty.atom == aActive &&
                    ev.xproperty.window == root) {
                    Window c = getFocusedClient();
                    if (c) redrawFrameBorders(c);
                }
                break;
        }
    }
}

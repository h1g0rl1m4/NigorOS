#include "../security/security_common.h"   // CyberSafe; antes do X11 (macro Status)
#include "../ui/display_geometry.h"
#include "../ui/appearance.h"
#include "dock.h"
// nigor-bar — reconstrução comportamental (RE) de taskbar.cpp.
// Mapa: drawBar/drawSysInfo/drawWifiGlyph/drawSpeakerGlyph/updateBarGeometry/
// setWindowProperties/restoreOrFocusWindow/handleButtonPress/hexColor.
// Dock X11: lista de janelas (_NET_CLIENT_LIST), foco por _NET_ACTIVE_WINDOW,
// relógio/cpu/ram/hostname, visibilidade via _NIGOR_BAR_HIDDEN.
// Diferença face ao original: superfícies usam a paleta Flow (o objetivo da
// recuperação); volume usa os vetores Flow fornecidos pelo utilizador.
// --probe: sem strut, desenha um frame e sai (teste seguro na sessão viva).
// Botões de tarefa (TASKBAR-ICONS-001): um botão por janela com o ícone da
// aplicação — _NET_WM_ICON, senão WM_CLASS -> .desktop (Icon=) num tema de
// ícones, senão um glifo geométrico. Ao passar o rato: pré-visualização das janelas.
// --selftest: lógica pura (PNG/XPM/.desktop/escala) sem X. --dump FICHEIRO:
// descodifica um ícone e imprime os píxeis (auditoria dos descodificadores).
// --icondebug: imprime no stderr, por janela, qual foi a fonte do ícone usada
// (propriedade, ficheiro do tema ou substituto) — instrumentação de teste,
// necessária para saber o que a barra escolheu sem inferir dos píxeis.
#include <gio/gio.h>
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xrender.h>
#include <X11/extensions/shape.h>
#include "ember.h"
#include "icon_image.h"
#include "text.h"
#include "glass.h"
#include "mpris.h"
#include "dynamic_glass.h"
#include "audio_client.h"
#include "mixer_anchor.h"
#include "volume_flow_icons.h"
#include "../network/ui_bar_client.h"   // NETWORK-005: estado real de rede
#include <zlib.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <cerrno>
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef NIGOR_START_LOGO_PATH
#define NIGOR_START_LOGO_PATH "/nigor/share/branding/nigor-emblem.png"
#endif
#ifndef NIGOR_MIXER_EXECUTABLE
#define NIGOR_MIXER_EXECUTABLE "/nigor/bin/nigor-mixer"
#endif
#ifndef NIGOR_NETWORK_EXECUTABLE
#define NIGOR_NETWORK_EXECUTABLE "/nigor/bin/nigor-network"
#endif
#ifndef NIGOR_SECURITY_EXECUTABLE
#define NIGOR_SECURITY_EXECUTABLE "/nigor/bin/nigor-security"
#endif
#ifndef NIGOR_TRAY_EXECUTABLE
#define NIGOR_TRAY_EXECUTABLE "/nigor/bin/nigor-tray"
#endif

namespace nigor_bar {
// Child-frame ConfigureNotify events arrive on the root subscription during
// every pointer-motion step of a resize. Only redraw for changes affecting the
// dock, screen geometry, EWMH client list, or active window.
bool eventNeedsRedraw(int type, Window eventWindow, Atom atom,
                      Window bar, Window root, Atom clientList, Atom active) {
    if (type == Expose) return eventWindow == bar;
    if (type == ConfigureNotify) return eventWindow == bar || eventWindow == root;
    if (type == PropertyNotify && eventWindow == root)
        return atom == clientList || atom == active;
    return false;
}
}  // namespace nigor_bar

namespace {
using namespace nigor_icon;


// ---- estado global mínimo ----
Display* dpy = nullptr;
Window barWin = 0;
GC gc = 0;
int scr = 0;
int screenW = 0, screenH = 0, barX = 0, barY = 0, rootH = 0, randrBase = -1;
// Cores da barra, todas dos tokens (appearance.h). cRibbon é a fita: o acento
// escolhido pelo utilizador, com o fio de luz cRibbonHi por cima.
// Superfície da barra (e da pré-visualização e da lista, que partilham o GC):
// vidro ARGB quando o material e o compositor o permitem, senão a clássica.
nigor_glass::Surface gSurf;
std::string gTint;   // tom do vidro (token bg), para o rebordo especular
// Liquid Glass da barra: pílula flutuante que refrata o papel de parede (liquid.h).
nigor_liquid::Glass gLiquid;         // cápsula das aplicações
nigor_liquid::Glass gLiquidStatus;   // cápsula do estado (relógio, som, rede...)
nigor_dock::Capsules gCaps{};        // onde estão as duas cápsulas na janela da barra
int gLiquidX = -1, gLiquidStatusX = -1;   // x com que cada vidro foi construído
nigor_liquid::Backdrop gDockScene, gStatusScene;
bool gDockSceneStarted = false;
bool gLiquidStale = true;              // papel de parede, tamanho ou tema mudaram
double gPointerX = -1e9, gPointerY = -1e9;   // brilho do rebordo junto ao ponteiro
// Spotlight: a gota de vidro sob a janela ativa (desliza com mola) e o feixe do ponteiro.
nigor_liquid::Spotlight gSpot;
nigor_liquid::Slide gDrop;           // posição e largura da gota (desliza 460 ms e achata 520 ms)
nigor_liquid::Light gLight;          // a luz do rebordo (segue o ponteiro; em repouso, sobre a gota)
double gDropTarget = -1, gDropW = 0; // célula ativa no último desenho (-1: nenhuma)
bool gPointerIn = false;
Drawable gBarTarget = None;   // o pixmap da barra a ser desenhado (o vidro só está por trás dele)
unsigned long cBg, cRaised, cOutline, cSheen, cText, cMuted, cRibbon, cRibbonHi, cError, cWarn;
Atom aType, aTypeDock, aStrut, aStrutPartial, aHidden, aClientList, aActive,
     aWmName, aNetWmName, aUtf8, aSupported, aNetWmIcon, aCells;
int gStatusTop = 0;    // quanto a cápsula de estado desce dentro da janela (Dock horizontal)
nigor_text::Font font, gSmallFont, gBoldFont;   // a data por baixo da hora; a hora a negrito

// «qui., 3 dez.»: a segunda linha do relógio (sem depender da localização do sistema).
std::string shortDate(const struct tm& t) {
    static const char* days[] = {"dom.", "seg.", "ter.", "qua.", "qui.", "sex.", "sáb."};
    static const char* months[] = {"jan.", "fev.", "mar.", "abr.", "mai.", "jun.", "jul.", "ago.", "set.", "out.", "nov.", "dez."};
    return std::string(days[(t.tm_wday % 7 + 7) % 7]) + ", " + std::to_string(t.tm_mday) + " " + months[(t.tm_mon % 12 + 12) % 12];
}
int barH = 30;
std::string barPos = "bottom";
bool traditionalBar = false, dockGlassEnabled = true, dockShadow = true;
int dockWidth = 90, dockPadding = 0, dockRadius = 0, dockBlur = -1, dockOpacity = -1;
std::string dockBackground;
double dockGlassIntensity = 1;
std::chrono::steady_clock::time_point dockPreviewUntil{};

bool showSeconds = false, showCpu = true, showRam = true, showHost = true,
     showClock = true, autoHide = false;
bool autoHideAwayTiming = false;
std::chrono::steady_clock::time_point autoHideAwaySince;
std::atomic<bool> dirty{true};
nigor_audio::Client audio;
// Rede: só leitura (allow_operations=false); degrada para "none" sem NM/D-Bus.
nigor_net_bar::Client network;
int hoverIndex = -1;  // botão sob o rato (-1 = nenhum)
volatile sig_atomic_t reloadFlag = 0;
void onConfigHup(int) { reloadFlag = 1; }
bool probeMode = false;
char** gArgv = nullptr;   // para reiniciar quando a superfície muda (vidro <-> sólido)
bool iconDebug = false;   // --icondebug: registar a fonte do ícone escolhida
XErrorHandler previousErrorHandler = nullptr;

// Caminho real deste programa. Reiniciar com execv("/proc/self/exe") mudava o nome do processo
// para «exe», e o pkill/pgrep -x nigor-bar da sessão e do instalador deixavam de a encontrar.
std::string selfExecutable() {
    char path[4096];
    const ssize_t n = readlink("/proc/self/exe", path, sizeof path - 1);
    return n > 0 ? std::string(path, (size_t)n) : std::string("/nigor/bin/nigor-bar");
}

int handleXError(Display* display, XErrorEvent* error) {
    // Uma janela da lista pode desaparecer entre XGetProperty e a leitura.
    if (error->error_code == BadWindow || error->error_code == BadDrawable || error->error_code == BadPixmap) return 0;
    // A barra não pode desaparecer por um pedido falhado (o tratador por omissão do Xlib sai do
    // programa e nada a volta a arrancar): fica no registo da sessão e a barra continua.
    char text[160] = "";
    XGetErrorText(display, error->error_code, text, sizeof text);
    fprintf(stderr, "nigor-bar: erro X ignorado: %s (pedido %d.%d)\n", text, error->request_code, error->minor_code);
    return 0;
}

// ---- config em camadas (user > system) ----
std::string cfg(const std::string& section,const std::string& key) { return nigor_appearance::setting(section,key); }

unsigned long hexColor(const char* hex, unsigned long fallback) {
    if (gSurf.argb) return hex && *hex == '#' ? gSurf.pixel(dpy, hex) : fallback;
    XColor parsed{};
    Colormap cm = DefaultColormap(dpy, scr);
    if (hex && *hex && XParseColor(dpy, cm, hex, &parsed) &&
        XAllocColor(dpy, cm, &parsed))
        return parsed.pixel;
    return fallback;
}

// ---- /proc ----
struct Cpu {
    uint64_t idle = 0, total = 0;
};
bool readCpu(Cpu& c) {
    FILE* f = fopen("/proc/stat", "r");
    if (!f) return false;
    char tag[8];
    unsigned long long u, ni, s, idl, io, irq, sirq, st;
    int n = fscanf(f, "%7s %llu %llu %llu %llu %llu %llu %llu %llu", tag, &u,
                   &ni, &s, &idl, &io, &irq, &sirq, &st);
    fclose(f);
    if (n < 9) return false;
    c.idle = idl + io;
    c.total = u + ni + s + idl + io + irq + sirq + st;
    return true;
}
struct Mem { uint64_t total = 0, avail = 0; };
bool readMem(Mem& m) {
    FILE* f = fopen("/proc/meminfo", "r");
    if (!f) return false;
    char name[64]; unsigned long kb;
    while (fscanf(f, "%63s %lu kB\n", name, &kb) == 2) {
        if (!strcmp(name, "MemTotal:")) m.total = kb * 1024ULL;
        else if (!strcmp(name, "MemAvailable:")) m.avail = kb * 1024ULL;
    }
    fclose(f);
    return m.total > 0;
}

// ---------------------- ícones das aplicações ----------------------
// TASKBAR-ICONS-001. Ordem das fontes: _NET_WM_ICON da própria janela,
// identidade da aplicação (WM_CLASS -> .desktop -> Icon=) num tema de ícones e,
// por fim, um glifo geométrico de substituição. Tudo o que vem do exterior
// (propriedades X, PNG, XPM, .desktop) é validado antes de ser usado e nenhum
// redesenho da barra lê o disco: guarda-se o glifo já escalado.
constexpr size_t kGlyphCacheMax = 96;                // entradas por cache (LRU)
constexpr size_t kWindowIconMax = 64;
constexpr long kIconReadChunk = 16384;               // itens por pedido X
constexpr time_t kIconRestatSeconds = 2;             // revalidação de ficheiros

// ---- formato de píxel do ecrã (empacotamento dos ícones) ----
struct VisualFormat {
    bool trueColor = false;
    int depth = 24;
    unsigned long rMask = 0xff0000ul, gMask = 0xff00ul, bMask = 0xfful;
    int rShift = 16, gShift = 8, bShift = 0;
    int rBits = 8, gBits = 8, bBits = 8;
};
VisualFormat gVis;

int maskShift(unsigned long mask) {
    int s = 0;
    while (mask && !(mask & 1)) { mask >>= 1; ++s; }
    return s;
}
int maskBits(unsigned long mask) {
    int n = 0;
    while (mask) { if (mask & 1) ++n; mask >>= 1; }
    return n;
}
void initVisualFormat() {
    Visual* v = gSurf.visual;
    gVis.depth = gSurf.depth;
    gVis.trueColor = v && v->c_class == TrueColor;
    if (!gVis.trueColor) return;
    gVis.rMask = v->red_mask; gVis.gMask = v->green_mask; gVis.bMask = v->blue_mask;
    gVis.rShift = maskShift(gVis.rMask); gVis.gShift = maskShift(gVis.gMask); gVis.bShift = maskShift(gVis.bMask);
    gVis.rBits = maskBits(gVis.rMask); gVis.gBits = maskBits(gVis.gMask); gVis.bBits = maskBits(gVis.bMask);
    if (!gVis.rBits || !gVis.gBits || !gVis.bBits) gVis.trueColor = false;
}
uint32_t channelTo8(unsigned long value, int bits) {
    if (bits <= 0) return 0;
    if (bits >= 8) return (uint32_t)(value >> (bits - 8));
    return (uint32_t)((value * 255ul) / ((1ul << bits) - 1ul));
}
uint32_t pixelToRgb(unsigned long p) {
    return (channelTo8((p & gVis.rMask) >> gVis.rShift, gVis.rBits) << 16) |
           (channelTo8((p & gVis.gMask) >> gVis.gShift, gVis.gBits) << 8) |
           channelTo8((p & gVis.bMask) >> gVis.bShift, gVis.bBits);
}
unsigned long rgbToPixel(uint32_t rgb) {
    const unsigned long r = (rgb >> 16) & 0xfful, g = (rgb >> 8) & 0xfful, b = rgb & 0xfful;
    const unsigned long rv = gVis.rBits >= 8 ? r >> (gVis.rBits - 8) : r >> (8 - gVis.rBits);
    const unsigned long gv = gVis.gBits >= 8 ? g >> (gVis.gBits - 8) : g >> (8 - gVis.gBits);
    const unsigned long bv = gVis.bBits >= 8 ? b >> (gVis.bBits - 8) : b >> (8 - gVis.bBits);
    return (rv << gVis.rShift) | (gv << gVis.gShift) | (bv << gVis.bShift);
}

// ---- escrita do ícone no pixmap da barra ----
// Um XImage reutilizado por tamanho: evita alocar e libertar memória a cada
// ícone de cada redesenho.
struct BlitCache { XImage* image=nullptr; uint32_t* buffer=nullptr; int box=0; };
BlitCache gIconBlit, gVolumeBlit, gNetworkBlit, gSecurityBlit, gCoverBlit;
// Separate caches avoid reallocating when application and volume icon sizes differ.
void blitFree(BlitCache& cache) {
    if (cache.image) { cache.image->data = nullptr; XDestroyImage(cache.image); cache.image = nullptr; }
    free(cache.buffer);
    cache.buffer = nullptr;
    cache.box = 0;
}
void blitFree() { blitFree(gIconBlit); blitFree(gVolumeBlit); blitFree(gNetworkBlit); blitFree(gSecurityBlit); blitFree(gCoverBlit); }
bool blitEnsure(int box, BlitCache& cache) {
    if (cache.image && cache.box == box) return true;
    blitFree(cache);
    cache.buffer = (uint32_t*)malloc((size_t)box * (size_t)box * sizeof(uint32_t));
    if (!cache.buffer) return false;
    cache.image = XCreateImage(dpy, gSurf.visual, (unsigned)gVis.depth,
                              ZPixmap, 0, (char*)cache.buffer, (unsigned)box,
                              (unsigned)box, 32, 0);
    if (!cache.image) { blitFree(cache); return false; }
    cache.image->byte_order = ImageByteOrder(dpy);
    cache.box = box;
    return true;
}
// Compõe o ícone sobre a cor de fundo da célula e escreve o resultado opaco no
// pixmap: a transparência fica correta mesmo sem visual com canal alfa.
// Em vidro (ARGB) o fundo é pré-multiplicado: compõe-se também o alfa, para o
// ícone não levar um quadrado opaco à volta.
void blitIcon(Drawable dst, const Image& glyph, int x, int y, int box, unsigned long bgPixel, BlitCache& cache=gIconBlit) {
    if (!glyph.ok() || !gVis.trueColor || !blitEnsure(box,cache)) return;
    // Sobre o vidro líquido o fundo muda píxel a píxel: lê-se do próprio vidro.
    const bool vertical = barPos == "left" || barPos == "right";
    const bool overGlass = gLiquid.ready() && bgPixel == cBg && dst == gBarTarget;
    auto bgAt = [&](int px, int py) -> unsigned long {
        if (!overGlass) return bgPixel;
        const int along = vertical ? py : px, cross = vertical ? px : py;
        if (cross < 0 || cross >= barH) return bgPixel;
        if (traditionalBar) {
            if (px < 0 || py < 0 || px >= gLiquid.w || py >= gLiquid.h) return bgPixel;
            return gLiquid.pixel(px, py);
        }
        const int apps = along - gCaps.appsX, status = along - gCaps.statusX;
        if (apps >= 0 && apps < gCaps.appsW) return vertical ? gLiquid.pixel(cross, apps) : gLiquid.pixel(apps, cross);
        if (gLiquidStatus.ready() && status >= 0 && status < gCaps.statusW)
            // A cápsula de estado começa gStatusTop abaixo (Dock horizontal): o vidro dela também.
            return vertical ? gLiquidStatus.pixel(cross, status) :
                   cross < gStatusTop ? bgPixel : gLiquidStatus.pixel(status, cross - gStatusTop);
        return bgPixel;
    };
    for (int j = 0; j < box; ++j)
        for (int i = 0; i < box; ++i) cache.buffer[(size_t)j * box + i] = (uint32_t)bgAt(x + i, y + j);
    const int ox = x + (box - glyph.w) / 2, oy = y + (box - glyph.h) / 2;
    for (int gy = 0; gy < glyph.h; ++gy) {
        const int py = oy + gy;
        if (py < y || py >= y + box) continue;
        for (int gx = 0; gx < glyph.w; ++gx) {
            const int px = ox + gx;
            if (px < x || px >= x + box) continue;
            const uint32_t p = glyph.px[(size_t)gy * glyph.w + gx];
            const unsigned a = p >> 24;
            if (!a) continue;
            const unsigned long bp = bgAt(px, py);
            const uint32_t bgRgb = pixelToRgb(bp);
            auto mix = [&](unsigned src, unsigned bg) { return (src * a + bg * (255u - a) + 127u) / 255u; };
            const uint32_t rgb = mix((p >> 16) & 0xffu, (bgRgb >> 16) & 0xffu) << 16 |
                                 mix((p >> 8) & 0xffu, (bgRgb >> 8) & 0xffu) << 8 | mix(p & 0xffu, bgRgb & 0xffu);
            if (gSurf.argb) {   // pré-multiplicado: ícone sobre o vidro, o alfa também se compõe
                const unsigned bgA = (unsigned)(bp >> 24) & 0xffu, outA = a + bgA * (255u - a) / 255u;
                cache.buffer[(size_t)(py - y) * (size_t)box + (size_t)(px - x)] = (outA << 24) | rgb;
                continue;
            }
            cache.buffer[(size_t)(py - y) * (size_t)box + (size_t)(px - x)] = (uint32_t)rgbToPixel(rgb);
        }
    }
    XPutImage(dpy, dst, gc, cache.image, 0, 0, x, y, (unsigned)box, (unsigned)box);
}
const Image& networkGlyph(nigor_network_icon::State state,int size) {
    static std::array<Image,36> cache;
    const unsigned column=size==16?0:size==20?1:size==24?2:3;
    Image& image=cache[static_cast<unsigned>(state)*4+column];
    if (!image.ok()) {
        const auto bitmap=nigor_network_icon::raster(state,size);
        image={bitmap.size,bitmap.size,{bitmap.pixels,bitmap.pixels+bitmap.size*bitmap.size}};
    }
    return image;
}
const Image& volumeGlyph(nigor_volume_icon::State state,int size) {
    static std::array<Image,24> cache;
    const unsigned column=size==16?0:size==20?1:size==24?2:3;
    Image& image=cache[static_cast<unsigned>(state)*4+column];
    if (!image.ok()) {
        const auto bitmap=nigor_volume_icon::raster(state,size);
        image={bitmap.size,bitmap.size,{bitmap.pixels,bitmap.pixels+bitmap.size*bitmap.size}};
    }
    return image;
}
// Substituto geométrico — nunca um emoji nem uma letra: uma janela em miniatura
// desenhada com a mesma linguagem visual do resto do tema.
void drawFallbackGlyph(Drawable dst, int x, int y, int box, unsigned long color,
                       unsigned long inner) {
    const int s = std::max(8, box);
    const int r = std::max(3, s / 5);
    const int t = std::max(2, s / 8);
    ember::rounded(dpy, dst, gc, x, y, s, s, r, color);
    ember::rounded(dpy, dst, gc, x + t, y + t, s - 2 * t, s - 2 * t,
                   std::max(1, r - t / 2), inner);
    XSetForeground(dpy, gc, color);
    XFillRectangle(dpy, dst, gc, x + t, y + t, s - 2 * t, std::max(1, s / 6));
}

// --icondebug: imprime uma imagem em ARGB para o stderr, para o teste poder
// comparar a fonte e o glifo exatamente como a barra os usou (sem inferir dos
// píxeis do ecrã). Só existe quando a flag está ligada.
void dumpImageDebug(const char* tag, const Image& img) {
    if (!img.ok()) {
        fprintf(stderr, "%s 0 0\n", tag);
        return;
    }
    fprintf(stderr, "%s %d %d\n", tag, img.w, img.h);
    for (int y = 0; y < img.h; ++y) {
        for (int x = 0; x < img.w; ++x) fprintf(stderr, "%08x", img.px[(size_t)y * img.w + x]);
        fputc('\n', stderr);
    }
}

// ---- _NET_WM_ICON ----
// Array CARDINAL de 32 bits [largura, altura, píxeis ARGB...]. Lido em pedaços,
// com validação de tipo, formato, contagem e truncagem: uma propriedade de 8 ou
// 16 bits, truncada ou com dimensões absurdas, é rejeitada em vez de lida.
bool readWmIcon(Window w, Image& out) {
    out = Image{};
    Atom got = None;
    int fmt = 0;
    unsigned long n = 0, after = 0;
    unsigned char* data = nullptr;
    if (XGetWindowProperty(dpy, w, aNetWmIcon, 0, 2, False, XA_CARDINAL, &got, &fmt,
                           &n, &after, &data) != Success)
        return false;
    bool ok = got == XA_CARDINAL && fmt == 32 && n == 2 && data != nullptr;
    long iw = 0, ih = 0;
    if (ok) {
        const long* head = reinterpret_cast<long*>(data);
        iw = head[0];
        ih = head[1];
        ok = iw > 0 && ih > 0 && iw <= kIconSourceMax && ih <= kIconSourceMax &&
             (size_t)iw * (size_t)ih <= kIconPixelMax;
    }
    if (data) XFree(data);
    if (!ok) return false;

    const long total = 2 + iw * ih;
    std::vector<uint32_t> values;
    values.reserve((size_t)total);
    long offset = 0;
    while (offset < total) {
        const long chunk = std::min(kIconReadChunk, total - offset);
        got = None; fmt = 0; n = 0; after = 0; data = nullptr;
        if (XGetWindowProperty(dpy, w, aNetWmIcon, offset, chunk, False, XA_CARDINAL,
                               &got, &fmt, &n, &after, &data) != Success)
            return false;
        const bool good = got == XA_CARDINAL && fmt == 32 && n > 0 && data != nullptr;
        if (good) {
            const long* vals = reinterpret_cast<long*>(data);
            for (unsigned long i = 0; i < n && (long)values.size() < total; ++i)
                values.push_back((uint32_t)vals[i]);
        }
        if (data) XFree(data);
        if (!good) return false;
        offset += (long)n;
    }
    if ((long)values.size() != total) return false;   // truncada ou a encolher
    out.w = iw;
    out.h = ih;
    out.px.assign(values.begin() + 2, values.end());
    return out.ok();
}

// ---- identidade da aplicação ----
struct ClassHint {
    std::string instance, cls;
};
ClassHint classOf(Window w) {
    ClassHint out;
    XClassHint hint{};
    if (XGetClassHint(dpy, w, &hint)) {
        if (hint.res_name) { out.instance = hint.res_name; XFree(hint.res_name); }
        if (hint.res_class) { out.cls = hint.res_class; XFree(hint.res_class); }
    }
    return out;
}
struct DesktopEntry {
    std::string name, icon, exec, wmClass, path, mime;
    bool ok = false;
};
bool readDesktopEntry(const std::string& path, DesktopEntry& entry) {
    FILE* f = fopen(path.c_str(), "r");
    if (!f) return false;
    entry = DesktopEntry{};
    entry.path = path;
    char line[1024];
    bool inEntry = false;
    while (fgets(line, sizeof line, f)) {
        char* s = line;
        while (*s == ' ' || *s == '\t') ++s;
        if (*s == '[') {
            char* close = strchr(s, ']');
            if (!close) continue;
            *close = '\0';
            inEntry = strcmp(s + 1, "Desktop Entry") == 0;
            continue;
        }
        if (!inEntry || *s == '#' || !*s) continue;
        char* eq = strchr(s, '=');
        if (!eq) continue;
        *eq = '\0';
        char* value = eq + 1;
        value[strcspn(value, "\r\n")] = '\0';
        if (!strcmp(s, "Name") && entry.name.empty()) entry.name = value;
        else if (!strcmp(s, "Icon") && entry.icon.empty()) entry.icon = value;
        else if (!strcmp(s, "Exec") && entry.exec.empty()) entry.exec = value;
        else if (!strcmp(s, "MimeType")) entry.mime = value;
        else if (!strcmp(s, "StartupWMClass") && entry.wmClass.empty()) entry.wmClass = value;
    }
    fclose(f);
    // Um .desktop que já pede um ícone Red Velvet mantém-no (a Lixeira executa os Ficheiros).
    const auto icon = nigor_icon::redVelvetIcon(firstToken(entry.exec));
    if (nigor_icon::redVelvetIconFile(entry.icon, 32).empty() && !nigor_icon::redVelvetIconFile(icon, 32).empty())
        entry.icon = icon;
    entry.ok = !entry.icon.empty() || !entry.name.empty();
    return entry.ok;
}
std::array<std::string, 5> desktopDirs() {
    const char* home = getenv("HOME") ? getenv("HOME") : "";
    const char* xdg = getenv("XDG_DATA_HOME");
    const std::string dataHome = (xdg && *xdg) ? xdg : (std::string(home) + "/.local/share");
    return {dataHome + "/applications",
                                 std::string(home) + "/.local/share/flatpak/exports/share/applications",
                                 "/var/lib/flatpak/exports/share/applications",
                                 "/usr/local/share/applications",
                                 "/usr/share/applications"};
}

struct DockPin { DesktopEntry entry; Image glyph; int size = 0; };
std::map<std::string, DockPin> dockPins;
std::vector<std::string> pinnedIds;
nigor_dock::Align dockAlign = nigor_dock::Align::Center;
int dockIconSize = 40;
int trashIndex = -1;   // posição da Lixeira na Dock (-1: não está)
bool dockSizeExplicit = false;
bool dockModelDirty = true;
long dockDesktop = 0, dockDesktops = 1;
Window dockActive = None;
std::map<Window, ClassHint> dockClasses;
std::map<std::string, Window> dockRecent;
std::vector<nigor_dock::DockItem> dockModel;


std::string pinnedPath() {
    return (std::filesystem::path(nigor_appearance::configPath()).parent_path() / "dock.list").string();
}

bool readDesktopId(const std::string& id, DesktopEntry& entry) {
    for (const auto& dir : desktopDirs())
        if (readDesktopEntry(dir + "/" + id, entry)) return !entry.exec.empty();
    return false;
}

void loadPins() {
    std::ifstream input(pinnedPath());
    if (input) {
        std::ostringstream contents;
        contents << input.rdbuf();
        pinnedIds = nigor_dock::parsePinned(contents.str());
    } else {
        std::string defaults = cfg("dock", "pinned_default");
        if (defaults.empty()) {
            DesktopEntry browser;
            const char* id = readDesktopId("firefox.desktop", browser) ? "firefox.desktop" : "chromium.desktop";
            pinnedIds = {"nigor-files.desktop", id, "xterm.desktop", "nigor-appcenter.desktop", "nigor-settings.desktop",
                         "nigor-trash.desktop"};
        } else {
            std::replace(defaults.begin(), defaults.end(), ',', '\n');
            pinnedIds = nigor_dock::parsePinned(defaults);
        }
    }
    dockModelDirty = true;
    dockPins.clear();
    for (const auto& id : pinnedIds) {
        DesktopEntry entry;
        if (readDesktopId(id, entry)) dockPins.emplace(id, DockPin{std::move(entry), {}, 0});
    }
}

bool savePins(const std::vector<std::string>& ids) {
    const std::string path = pinnedPath();
    std::error_code error;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), error);
    if (error) return false;
    std::string temp = path + ".XXXXXX";
    const int fd = mkstemp(temp.data());
    if (fd < 0) return false;
    FILE* out = fdopen(fd, "w");
    bool ok = out != nullptr;
    if (out) {
        for (const auto& id : ids)
            if (fprintf(out, "%s\n", id.c_str()) < 0) ok = false;
        if (fclose(out) != 0) ok = false;
    } else close(fd);
    if (ok && rename(temp.c_str(), path.c_str()) == 0) {
        loadPins();
        XChangeProperty(dpy, RootWindow(dpy, scr), XInternAtom(dpy, "_NIGOR_DOCK_PINS_CHANGED", False),
                        XA_CARDINAL, 32, PropModeReplace, nullptr, 0);
        return true;
    }
    unlink(temp.c_str());
    return false;
}

struct AppInfo {
    std::string name, icon, id;
    bool ok = false;
};
// WM_CLASS -> ficheiro .desktop. Preferência: StartupWMClass exato, nome do
// ficheiro igual à classe e, por fim, o executável do Exec=.
bool appInfoForClass(const ClassHint& hint, AppInfo& out) {
    const std::string cls = lower(hint.cls), inst = lower(hint.instance);
    if (cls.empty() && inst.empty()) return false;
    int best = 99;
    DesktopEntry found;
    std::set<std::string> visited;
    bool ambiguous = false;
    for (const std::string& dir : desktopDirs()) {
        DIR* d = opendir(dir.c_str());
        if (!d) continue;
        std::vector<std::string> files;
        struct dirent* ent;
        while ((ent = readdir(d))) {
            const std::string name = ent->d_name;
            if (name.size() > 8 && name.compare(name.size() - 8, 8, ".desktop") == 0)
                files.push_back(name);
        }
        closedir(d);
        std::sort(files.begin(), files.end());
        for (const std::string& file : files) {
            if (!visited.insert(file).second) continue;
            DesktopEntry entry;
            if (!readDesktopEntry(dir + "/" + file, entry)) continue;
            const std::string stem = lower(file.substr(0, file.size() - 8));
            const std::string argv0 = lower(baseName(firstToken(entry.exec)));
            const std::string wm = lower(entry.wmClass);
            int rank = 99;
            if (!wm.empty() && (wm == cls || wm == inst)) rank = 0;
            else if (stem == cls || stem == inst) rank = 1;
            else if (!argv0.empty() && (argv0 == cls || argv0 == inst)) rank = 2;
            if (rank < best) {
                best = rank;
                found = entry;
                out.id = file;
                ambiguous = false;
            } else if (rank == best && rank < 99) ambiguous = true;
        }
    }
    if (best >= 99) return false;
    if (ambiguous) out.id.clear();
    out.name = found.name;
    out.icon = found.icon;
    out.ok = true;
    return true;
}
std::map<std::string, AppInfo> appInfoCache;   // classe -> .desktop (com negativos)
bool lookupAppInfo(const ClassHint& hint, AppInfo& out) {
    const std::string key = lower(hint.cls) + "|" + lower(hint.instance);
    const auto cached = appInfoCache.find(key);
    if (cached != appInfoCache.end()) { out = cached->second; return out.ok; }
    const bool found = appInfoForClass(hint, out);
    appInfoCache[key] = out;
    return found;
}

// ---- temas de ícones e cache ----
struct GlyphEntry {
    Image img;
    std::string path;
    time_t stamp = 0;
    time_t checked = 0;
    uint64_t use = 0;
};
struct WindowIcon {
    Image glyph;
    int box = 0;
    bool resolved = false;
    std::string appName;
    std::string sourcePath;   // último ficheiro usado (para --icondebug)
    uint64_t use = 0;
};
std::map<std::string, GlyphEntry> glyphCache;       // caminho+caixa -> glifo
std::map<Window, WindowIcon> windowIcons;
std::set<Window> iconSubscriptions;
uint64_t iconClock = 0;

void pruneGlyphCache() {
    while (glyphCache.size() > kGlyphCacheMax) {
        auto oldest = glyphCache.begin();
        for (auto it = glyphCache.begin(); it != glyphCache.end(); ++it)
            if (it->second.use < oldest->second.use) oldest = it;
        glyphCache.erase(oldest);
    }
}
void pruneWindowIcons(const std::vector<Window>& live) {
    const std::set<Window> keep(live.begin(), live.end());
    for (auto it = windowIcons.begin(); it != windowIcons.end();) {
        if (!keep.count(it->first)) it = windowIcons.erase(it);
        else ++it;
    }
    while (windowIcons.size() > kWindowIconMax) {
        auto oldest = windowIcons.begin();
        for (auto it = windowIcons.begin(); it != windowIcons.end(); ++it)
            if (it->second.use < oldest->second.use) oldest = it;
        windowIcons.erase(oldest);
    }
}
// Subscreve _NET_WM_ICON das janelas listadas: é assim que a cache de uma
// aplicação é invalidada quando ela muda o próprio ícone (PropertyNotify).
void syncIconSubscriptions(const std::vector<Window>& live) {
    const std::set<Window> want(live.begin(), live.end());
    for (Window w : want)
        if (!iconSubscriptions.count(w)) {
            XSelectInput(dpy, w, PropertyChangeMask);
            iconSubscriptions.insert(w);
        }
    for (auto it = iconSubscriptions.begin(); it != iconSubscriptions.end();) {
        if (!want.count(*it)) {
            XSelectInput(dpy, *it, 0);
            it = iconSubscriptions.erase(it);
        } else {
            ++it;
        }
    }
}
void invalidateWindowIcon(Window w) {
    const auto it = windowIcons.find(w);
    if (it == windowIcons.end()) return;
    it->second.resolved = false;
    it->second.glyph = Image();
}
// Glifo de um botão: _NET_WM_ICON, senão o ícone do .desktop, senão nada (o
// desenho usa o substituto geométrico). Só a primeira resolução — e a
// revalidação de ficheiros a cada kIconRestatSeconds — toca no servidor ou no
// disco; um redesenho normal é só memória.
Image glyphForWindow(Window w, const ClassHint& hint, int box, std::string& appName) {
    ++iconClock;
    WindowIcon& entry = windowIcons[w];
    entry.use = iconClock;
    if (entry.resolved && entry.box == box) {
        appName = entry.appName;
        return entry.glyph;
    }
    entry.resolved = true;
    entry.box = box;
    entry.glyph = Image();
    entry.appName.clear();
    Image source;
    AppInfo info;
    lookupAppInfo(hint, info);
    const auto custom = info.icon.starts_with("nigor-") ? nigor_icon::redVelvetIconFile(info.icon, box) : "";
    if (!custom.empty() && loadImageFile(custom, source)) {
        entry.glyph = fitToBox(source, box);
        appName = entry.appName = info.name;
        return entry.glyph;
    }
    if (gVis.trueColor && readWmIcon(w, source)) {
        entry.glyph = fitToBox(source, box);
        if (entry.glyph.ok() && info.ok) entry.appName = info.name;
        appName = entry.appName;
        if (iconDebug) {
            fprintf(stderr, "ICONDBG win=0x%lx box=%d fonte=propriedade %dx%d\n", w, box,
                    source.w, source.h);
            dumpImageDebug("ICONSRC", source);
            dumpImageDebug("ICONGLYPH", entry.glyph);
        }
        return entry.glyph;
    }
    if (!info.ok) return entry.glyph;
    entry.appName = info.name;
    appName = entry.appName;
    const std::string path = iconFileForName(info.icon, box);
    if (iconDebug) {
        if (!path.empty() && path != entry.sourcePath)
            fprintf(stderr, "ICONDBG win=0x%lx box=%d fonte=ficheiro %s\n", w, box,
                    path.c_str());
        else if (path.empty())
            fprintf(stderr, "ICONDBG win=0x%lx box=%d fonte=substituto (sem icone)\n", w,
                    box);
    }
    if (path.empty()) return entry.glyph;
    const std::string key = path + "@" + std::to_string(box);
    auto cached = glyphCache.find(key);
    if (cached != glyphCache.end()) {
        cached->second.use = iconClock;
        const time_t now = time(nullptr);
        if (now - cached->second.checked >= kIconRestatSeconds) {
            cached->second.checked = now;
            struct stat st{};
            if (stat(path.c_str(), &st) != 0 || st.st_mtime != cached->second.stamp)
                cached = glyphCache.erase(cached);
        }
        if (cached != glyphCache.end()) {
            entry.glyph = cached->second.img;
            entry.sourcePath = path;
            if (iconDebug) dumpImageDebug("ICONGLYPH", entry.glyph);
            return entry.glyph;
        }
    }
    Image file;
    if (!loadImageFile(path, file)) return entry.glyph;
    const Image glyph = fitToBox(file, box);
    if (!glyph.ok()) return entry.glyph;
    GlyphEntry fresh;
    fresh.img = glyph;
    fresh.path = path;
    struct stat st{};
    fresh.stamp = stat(path.c_str(), &st) == 0 ? st.st_mtime : 0;
    fresh.checked = time(nullptr);
    fresh.use = iconClock;
    glyphCache[key] = fresh;
    pruneGlyphCache();
    entry.glyph = glyph;
    entry.sourcePath = path;
    if (iconDebug) dumpImageDebug("ICONGLYPH", entry.glyph);
    return entry.glyph;
}

// ---- janela ----
std::string windowName(Window w) {
    char* cname = nullptr;
    if (XFetchName(dpy, w, &cname) && cname && *cname) {
        std::string r(cname);
        XFree(cname);
        return r;
    }
    Atom got; int fmt; unsigned long n, after; unsigned char* p = nullptr;
    if (XGetWindowProperty(dpy, w, aNetWmName, 0, 64, False, aUtf8, &got, &fmt,
                           &n, &after, &p) == Success && p && n) {
        std::string r(reinterpret_cast<char*>(p));
        XFree(p);
        return r;
    }
    return "?";
}

std::vector<Window> clientList() {
    std::vector<Window> out;
    Atom got; int fmt; unsigned long n, after; unsigned char* p = nullptr;
    if (XGetWindowProperty(dpy, RootWindow(dpy, scr), aClientList, 0, 256,
                           False, XA_WINDOW, &got, &fmt, &n, &after,
                           &p) == Success && p) {
        auto* ws = reinterpret_cast<Window*>(p);
        out.assign(ws, ws + n);
        XFree(p);
    }
    return out;
}

Window activeWindow() {
    Atom got; int fmt; unsigned long n, after; unsigned char* p = nullptr;
    Window w = 0;
    if (XGetWindowProperty(dpy, RootWindow(dpy, scr), aActive, 0, 1, False,
                           XA_WINDOW, &got, &fmt, &n, &after,
                           &p) == Success && p && n)
        w = *reinterpret_cast<Window*>(p);
    if (p) XFree(p);
    return w;
}

bool barHidden() {
    Atom got; int fmt; unsigned long n, after; unsigned char* p = nullptr;
    long v = 0;
    if (XGetWindowProperty(dpy, RootWindow(dpy, scr), aHidden, 0, 1, False,
                           XA_CARDINAL, &got, &fmt, &n, &after,
                           &p) == Success && p && n)
        v = *reinterpret_cast<long*>(p);
    if (p) XFree(p);
    return v != 0;
}

// ---- geometria das células de tarefa ----
// Uma célula por aplicação: `wins` são as janelas do grupo (pela ordem da lista do
// WM) e `win` a que um clique simples traz à frente.
struct Cell {
    int x, w;
    Window win;
    std::vector<Window> wins;
    std::string id, name;
};
std::vector<nigor_dock::DockItem> overflowItems;
std::map<std::string, std::chrono::steady_clock::time_point> launching;
std::vector<Cell> cells;

// Agrupa índices de janelas pela chave da aplicação, pela ordem em que cada
// aplicação aparece primeiro. Chave vazia = janela sem classe: fica sozinha.
std::vector<std::vector<size_t>> groupByApp(const std::vector<std::string>& keys) {
    std::vector<std::vector<size_t>> groups;
    std::map<std::string, size_t> where;
    for (size_t i = 0; i < keys.size(); ++i) {
        if (!keys[i].empty()) {
            const auto found = where.find(keys[i]);
            if (found != where.end()) { groups[found->second].push_back(i); continue; }
            where[keys[i]] = groups.size();
        }
        groups.push_back({i});
    }
    return groups;
}
int startW = 108;

// ---- alvos clicáveis dos glifos de sistema ----
// Preenchidos durante o desenho (drawBar) e consumidos no ButtonPress. Sem
// isto os glifos de som/rede eram desenhados mas não reagiam ao clique.
struct HitBox { int x, w; };
HitBox gSpeakerBox{0, 0};
// Activity Bar: o que está a tocar (MPRIS), ao centro. Clique = play/pausa; ⏭ = seguinte.
nigor_mpris::Watcher gMedia;
nigor_mpris::Player gPlaying;
Image gCover;   // capa do álbum já reduzida e arredondada (vazia sem capa legível)
HitBox gMediaBox{0, 0}, gMediaNextBox{0, 0}, gMediaPrevBox{0, 0};
HitBox gWifiBox{0, 0};
// CyberSafe: o botão só existe quando o cliente oficial e o painel estão instalados.
// O estado no botão vem do adaptador oficial (cybersafe::AsyncPoller a 60 s, o
// ritmo de segundo plano do CONTRATO), numa thread própria e só na barra principal:
// a thread só levanta gSecurityFresh e o ciclo da barra lê o resultado.
HitBox gSecurityBox{0, 0};
HitBox gClockBox{0, 0};   // relógio: abre o painel (notificações, controlos, calendário)
HitBox gSearchBox{0, 0};  // barra tradicional: «Pesquisar» abre o menu (onde se escreve a pesquisa)

// ---------- bateria ----------
// Lida de /sys/class/power_supply (sem UPower). Sem bateria (desktop) nada aparece.
struct Battery { bool present = false; int pct = 0; bool charging = false; bool discharging = false; };
// Pura (testada): "Discharging" é a única descarga; "Charging", "Full" e "Not charging"
// (ligado à corrente com limite de carga) contam como ligado.
Battery parseBattery(const std::string& capacity, const std::string& status) {
    Battery b;
    char* end = nullptr;
    const long v = std::strtol(capacity.c_str(), &end, 10);
    if (end == capacity.c_str()) return b;
    b.present = true;
    b.pct = (int)std::clamp(v, 0L, 100L);
    b.charging = status == "Charging";
    b.discharging = status == "Discharging";
    return b;
}
std::string readSmallFile(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "r");
    if (!f) return "";
    char buf[64] = {};
    const size_t n = std::fread(buf, 1, sizeof buf - 1, f);
    std::fclose(f);
    std::string v(buf, n);
    while (!v.empty() && (v.back() == '\n' || v.back() == ' ')) v.pop_back();
    return v;
}
// Uma torre nao tem bateria para mostrar, mesmo que o firmware exponha um BAT*
// (UPS/UPS USB-C). SMBIOS chassis_type 3..7, 23..25, 28..32, 35 e 36 sao
// maquinas de secretaria. NIGOR_CHASSIS_TYPE forca o valor (ensaio).
int chassisType() {
    const char* env = std::getenv("NIGOR_CHASSIS_TYPE");
    if (env && *env) return std::atoi(env);
    return std::atoi(readSmallFile("/sys/class/dmi/id/chassis_type").c_str());
}
bool desktopChassis() {
    switch (chassisType()) {
        case 3: case 4: case 5: case 6: case 7:
        case 23: case 24: case 25:
        case 28: case 29: case 31: case 32:
        case 35: case 36: return true;
        default: return false;
    }
}
Battery readBattery() {
    // NIGOR_POWER_SUPPLY: só para ensaio (uma pasta com BAT0/{type,capacity,status}).
    const char* env = std::getenv("NIGOR_POWER_SUPPLY");
    const std::string root = env && *env == '/' ? env : "/sys/class/power_supply";
    if (!(env && *env == '/') && desktopChassis()) return {};   // torre: sem bateria
    DIR* d = opendir(root.c_str());
    if (!d) return {};
    Battery b;
    while (dirent* e = readdir(d)) {
        if (e->d_name[0] == '.') continue;
        const std::string dir = root + "/" + e->d_name;
        if (readSmallFile(dir + "/type") != "Battery" || readSmallFile(dir + "/present") == "0") continue;
        if (readSmallFile(dir + "/scope") == "Device") continue;   // rato/auscultadores: são do nigor-power
        b = parseBattery(readSmallFile(dir + "/capacity"), readSmallFile(dir + "/status"));
        if (b.present) break;
    }
    closedir(d);
    return b;
}
// Pura (testada): limiar a anunciar (10 ou 5) ou 0. Cada um uma vez por descarga; ligar
// o carregador rearma. Abaixo de 5 sem aviso dos 10 anuncia só o 5.
int batteryAlert(const Battery& b, int& announced) {
    if (!b.present || !b.discharging) { announced = 100; return 0; }
    for (const int t : {5, 10})
        if (b.pct <= t && announced > t) { announced = t; return t; }
    return 0;
}
Battery gBattery;
HitBox gBatteryBox{0, 0};
// Lê a bateria a cada 5 s; true se o que a barra mostra mudou. Avisa aos 10 % e 5 %.
bool batteryTick() {
    static auto next = std::chrono::steady_clock::time_point{};
    static int announced = 100;
    const auto now = std::chrono::steady_clock::now();
    if (now < next) return false;
    next = now + std::chrono::seconds(5);
    const Battery b = readBattery();
    const bool changed = b.present != gBattery.present || b.pct != gBattery.pct || b.charging != gBattery.charging;
    gBattery = b;
    if (const int t = batteryAlert(b, announced)) {
        const std::string pct = std::to_string(b.pct);
        nigor_security::spawnDetached({"/usr/bin/notify-send", "-a", "NigorOS", "-u", t <= 5 ? "critical" : "normal",
            "-i", t <= 5 ? "battery-empty" : "battery-caution",
            t <= 5 ? "Bateria quase vazia" : "Bateria fraca",
            t <= 5 ? "Restam " + pct + " %. Liga o carregador já: o computador vai desligar-se em breve."
                   : "Restam " + pct + " %. Liga o carregador."});
    }
    return changed;
}
Image gSecurityIcon;
std::unique_ptr<cybersafe::AsyncPoller> gSecurityPoller;
std::atomic<bool> gSecurityFresh{false};
nigor_security::Tone gSecurityTone = nigor_security::Tone::Neutral;   // Neutral = sem ponto
bool gSecurityOffline = false;          // serviço desligado: anel apagado, não ponto vermelho
nigor_security::AlertTracker gSecurityAlerts;   // alertas novos → notificação (com a app fechada)
// Bandeja: a seta só aparece quando o nigor-tray guarda algum ícone
// (_NIGOR_TRAY_COUNT na raiz, publicado por ele).
HitBox gTrayBox{0, 0};
Atom aTrayCount = None;
unsigned long gTrayCount = 0;
// Áreas de trabalho (publicadas pelo nigor-wm): a barra só lista as janelas da atual.
Atom aCurDesktop = None, aNumDesktops = None, aWmDesktop = None;
long readCardinal(Window w, Atom a, long fallback) {
    Atom type = None; int format = 0; unsigned long n = 0, after = 0; unsigned char* p = nullptr;
    long v = fallback;
    if (XGetWindowProperty(dpy, w, a, 0, 1, False, XA_CARDINAL, &type, &format, &n, &after, &p) ==
            Success && p) {
        if (n == 1 && format == 32) v = *reinterpret_cast<long*>(p);
        XFree(p);
    }
    return v;
}
void readTrayCount() {
    gTrayCount = 0;
    Atom type = None; int format = 0; unsigned long n = 0, after = 0; unsigned char* p = nullptr;
    if (XGetWindowProperty(dpy, RootWindow(dpy, scr), aTrayCount, 0, 1, False, XA_CARDINAL, &type,
                           &format, &n, &after, &p) == Success && p) {
        if (n == 1 && format == 32) gTrayCount = *reinterpret_cast<unsigned long*>(p);
        XFree(p);
    }
}
void loadSecurityIcon() {
    gSecurityIcon = Image{};
    if (access("/usr/bin/cybersafe-nigor-status", X_OK) == 0 &&
        access(NIGOR_SECURITY_EXECUTABLE, X_OK) == 0)
    {
        // O escudo Red Velvet do Centro de Segurança (referência aprovada); o oficial fica de recurso.
        const auto red = nigor_icon::redVelvetIconFile("nigor-security-center", 64);
        if (red.empty() || !loadImageFile(red, gSecurityIcon))
            loadImageFile("/usr/share/icons/hicolor/256x256/apps/cybersafe-assistant-linux-lite.png", gSecurityIcon);
    }
}
bool boxHit(const HitBox& b, int x) {
    return b.w > 0 && x >= b.x && x < b.x + b.w;
}

// O menu Iniciar e override-redirect e nao coopera pelo _NIGOR_BAR_HOLD. Para o
// toggle procuramos a janela mapeada e mandamos-lhe Escape, que e o caminho de
// saida que ele ja implementa (o mesmo que a tecla faz).
bool closeStartMenu() {
    Window rr = None, pr = None, *children = nullptr;
    unsigned int count = 0;
    if (!XQueryTree(dpy, RootWindow(dpy, scr), &rr, &pr, &children, &count)) return false;
    bool closed = false;
    for (unsigned int i = 0; i < count && !closed; ++i) {
        XClassHint hint{};
        if (!XGetClassHint(dpy, children[i], &hint)) continue;
        const bool isMenu = hint.res_name && !std::strcmp(hint.res_name, "nigor-menu");
        if (hint.res_name) XFree(hint.res_name);
        if (hint.res_class) XFree(hint.res_class);
        if (!isMenu) continue;
        XWindowAttributes attrs{};
        if (!XGetWindowAttributes(dpy, children[i], &attrs)) continue;
        if (attrs.map_state != IsViewable) continue;
        XKeyEvent ke{};
        ke.type = KeyPress; ke.display = dpy; ke.window = children[i];
        ke.root = RootWindow(dpy, scr); ke.subwindow = None;
        ke.time = CurrentTime; ke.x = 0; ke.y = 0; ke.x_root = 0; ke.y_root = 0;
        ke.same_screen = True; ke.keycode = XKeysymToKeycode(dpy, XK_Escape); ke.state = 0;
        XSendEvent(dpy, children[i], True, KeyPressMask, reinterpret_cast<XEvent*>(&ke));
        XFlush(dpy);
        closed = true;
    }
    if (children) XFree(children);
    return closed;
}

void launchDetached(const char* path, const char* argv0) {
    pid_t pid = fork();
    if (pid == 0) {
        execl(path, argv0, (char*)nullptr);
        _exit(127);
    }
}

// Resolve the button in root coordinates at click time; no shell or guessed
// resolution. The second invocation forwards these same data to the owner.
bool verticalDock();
int dockOffset();

void launchAnchored(const char* path, const char* argv0, const HitBox& box) {
    XWindowAttributes attributes{};Window child=None;int x=0,y=0;
    if (!XGetWindowAttributes(dpy,barWin,&attributes) ||
        !XTranslateCoordinates(dpy,barWin,RootWindow(dpy,scr),verticalDock() ? dockOffset() : box.x,verticalDock() ? box.x : dockOffset(),&x,&y,&child))return;
    const auto sx=std::to_string(x),sy=std::to_string(y);
    const auto sw=std::to_string(verticalDock() ? barH : box.w),sh=std::to_string(verticalDock() ? box.w : barH);
    const pid_t pid=fork();
    if(pid==0){
        execl(path,argv0,"--anchor",sx.c_str(),sy.c_str(),
              sw.c_str(),sh.c_str(),barPos.c_str(),(char*)nullptr);
        _exit(127);
    }
}
void launchAnchoredMixer() { launchAnchored(NIGOR_MIXER_EXECUTABLE, "nigor-mixer", gSpeakerBox); }

// Mesmo mecanismo do mixer: coordenadas de raiz no instante do clique, sem shell
// nem resolução adivinhada; o painel ancora a 8 px acima deste retângulo e o
// segundo clique é entregue ao dono (flock + _NIGOR_NETWORK_SHOW_ANCHORED_V1).
// A falha do exec NÃO é silenciosa: um pipe CLOEXEC traz o errno do filho.
void launchAnchoredNetwork() {
    XWindowAttributes attributes{};Window child=None;int x=0,y=0;
    if (!XGetWindowAttributes(dpy,barWin,&attributes) ||
        !XTranslateCoordinates(dpy,barWin,RootWindow(dpy,scr),verticalDock() ? dockOffset() : gWifiBox.x,verticalDock() ? gWifiBox.x : dockOffset(),&x,&y,&child))return;
    const auto sx=std::to_string(x),sy=std::to_string(y);
    const auto sw=std::to_string(verticalDock() ? barH : gWifiBox.w),sh=std::to_string(verticalDock() ? gWifiBox.w : barH);
    int descriptors[2];
    if (pipe2(descriptors,O_CLOEXEC)!=0){
        fprintf(stderr,"nigor-bar: sem pipe para lançar nigor-network (errno %d: %s)\n",
                errno,strerror(errno));
        return;
    }
    const pid_t pid=fork();
    if(pid==-1){
        close(descriptors[0]);close(descriptors[1]);
        fprintf(stderr,"nigor-bar: fork falhou ao lançar nigor-network (errno %d: %s)\n",
                errno,strerror(errno));
        return;
    }
    if(pid==0){
        close(descriptors[0]);
        execl(NIGOR_NETWORK_EXECUTABLE,"nigor-network","--anchor",sx.c_str(),sy.c_str(),
              sw.c_str(),sh.c_str(),barPos.c_str(),(char*)nullptr);
        const int failure=errno;
        const ssize_t sent=write(descriptors[1],&failure,sizeof failure);
        (void)sent;
        _exit(127);
    }
    close(descriptors[1]);
    pollfd watched{descriptors[0],POLLIN,0};
    if (poll(&watched,1,300)>0) {
        int failure=0;
        if (read(descriptors[0],&failure,sizeof failure)==(ssize_t)sizeof failure && failure)
            fprintf(stderr,"nigor-bar: nigor-network não arrancou (errno %d: %s)\n",
                    failure,strerror(failure));
    }
    close(descriptors[0]);
}

// Bar metrics derived from the loaded font, so the launcher pill, the window
// cells and the right-hand readouts grow with the user's font size instead of
// assuming a fixed 13px face.
struct BarLayout {
    int pad, startW, labelX, cellInset, glyphGap, minHeight;
};
BarLayout gBar{};

// Official ISO emblem copied unchanged from the frozen r13 branding payload.
Image gStartLogo;

int textW(const std::string& s) {
    return nigor_text::width(dpy, font, s);
}

// Margem da pílula de vidro à volta da barra (a mesma em build e no desenho).
int liquidInset() { return traditionalBar ? 0 : std::max(3, barH / 9); }

void refreshBarLayout() {
    const ember::Metrics m = nigor_text::metrics(font);
    BarLayout l{};
    l.pad = std::max(4, m.gap);
    l.labelX = l.pad + m.gap;
    if (gStartLogo.ok())
        l.startW = std::max(24, barH - 2 * l.pad + 4);
    else
        l.startW = std::max(m.textHeight * 3, l.labelX + textW("Iniciar") + l.pad);
    l.cellInset = std::max(3, m.gap - 1);
    l.glyphGap = std::max(4, m.gap + 2);
    l.minHeight = m.textHeight + 2 * std::max(4, m.gap) + 2;
    // Pílula de vidro: o emblema vive no círculo da ponta esquerda; as células começam depois dele.
    if (gStartLogo.ok()) l.startW = std::max(l.startW, barH - liquidInset() + 2);
    gBar = l;
    startW = l.startW;
}

// ---- pré-visualização das janelas (ao passar o rato) ----
// Como no Windows: parado ~350 ms sobre um botão, aparece por cima dele um cartão
// por janela do grupo, com o título e a imagem atual da janela (lida ao picom, como
// no Alt+Tab). Passar o rato para os cartões mantém-nos abertos; clicar num escolhe
// a janela, o ✕ fecha-a. Sair dos dois fecha a vista depois de ~300 ms.
// Pura: geometria dos cartões, encolhendo a altura das miniaturas até caberem em maxW.
struct PreviewGeom { int w = 0, h = 0, thumbH = 0; std::vector<std::pair<int, int>> cards; };   // (x, largura)
PreviewGeom previewGeometry(const std::vector<double>& aspects, int thumbH, int headH, int pad, int gap, int maxW) {
    PreviewGeom g;
    for (g.thumbH = thumbH;; g.thumbH = g.thumbH * 9 / 10) {
        g.cards.clear();
        int x = pad;
        for (double a : aspects) {
            const int tw = std::clamp((int)(g.thumbH * a), g.thumbH * 4 / 5, g.thumbH * 2);
            const int cw = tw + 2 * nigor_appearance::s2;
            g.cards.push_back({x, cw});
            x += cw + gap;
        }
        g.w = x - (aspects.empty() ? 0 : gap) + pad;
        if (g.w <= maxW || g.thumbH < 50) break;
    }
    g.h = pad + headH + g.thumbH + nigor_appearance::s2 * 2 + pad;
    return g;
}

Window tipWin = 0;          // a janela da pré-visualização
int tipShown = -1;          // célula mostrada (-1 = fechada)
int tipWanted = -1;         // célula sob o rato à espera do atraso
bool tipPointerIn = false;  // o rato está dentro da pré-visualização
std::chrono::steady_clock::time_point tipHoverAt, tipLeaveAt, tipPaintAt;
std::vector<Window> tipWins;
struct TipCard { int x, y, w, h; Window win; int cx, cy, cs; };   // cartão e o seu ✕
std::vector<TipCard> tipCards;
int tipHover = -1;
bool tipHoverClose = false;
int tipW = 0, tipH = 0;
BlitCache gTipBlit;
std::string windowName(Window w);
Window activeWindow();

Window frameOf(Window c) {
    Window r = 0, parent = 0, *kids = nullptr;
    unsigned nk = 0;
    if (!XQueryTree(dpy, c, &r, &parent, &kids, &nk)) return c;
    if (kids) XFree(kids);
    return parent && parent != RootWindow(dpy, scr) ? parent : c;
}

void closeTip() {
    if (tipWin && tipShown >= 0) XUnmapWindow(dpy, tipWin);
    tipShown = -1;
    tipCards.clear();
    tipHover = -1;
    tipPointerIn = false;
}

void paintTip() {
    if (!tipWin || tipShown < 0) return;
    using namespace nigor_appearance;
    const Pixmap buf = XCreatePixmap(dpy, tipWin, (unsigned)tipW, (unsigned)tipH, (unsigned)gSurf.depth);
    ember::rounded(dpy, buf, gc, 0, 0, tipW, tipH, 0, cOutline);
    ember::rounded(dpy, buf, gc, 1, 1, tipW - 2, tipH - 2, r2 - 1, cRaised);
    XSetForeground(dpy, gc, cSheen);
    XDrawLine(dpy, buf, gc, r2, 1, tipW - r2 - 1, 1);
    Picture dst = XRenderCreatePicture(dpy, buf, XRenderFindVisualFormat(dpy, gSurf.visual), 0, nullptr);
    const Window act = activeWindow();
    const int headH = font.height() + 2 * s2;
    for (size_t i = 0; i < tipCards.size(); ++i) {
        const TipCard& c = tipCards[i];
        const bool hot = (int)i == tipHover;
        if (hot) ember::rounded(dpy, buf, gc, c.x, c.y, c.w, c.h, r1, cOutline);
        if (c.win == act) {   // a fita marca a janela ativa, na base do cartão
            XSetForeground(dpy, gc, cRibbon);
            XFillRectangle(dpy, buf, gc, c.x + s2, c.y + c.h - 3, c.w - 2 * s2, 3);
            XSetForeground(dpy, gc, cRibbonHi);
            XDrawLine(dpy, buf, gc, c.x + s2, c.y + c.h - 3, c.x + c.w - s2 - 1, c.y + c.h - 3);
        }
        // cabeçalho: ícone, título e (sob o rato) o ✕
        int tx = c.x + s2;
        const auto icon = windowIcons.find(c.win);
        if (icon != windowIcons.end() && icon->second.glyph.ok()) {
            static Image small;
            small = fitToBox(icon->second.glyph, 16);
            blitIcon(buf, small, tx, c.y + (headH - 16) / 2, 16, hot ? cOutline : cRaised, gTipBlit);
            tx += 16 + s2;
        }
        std::string title = windowName(c.win);
        if (title.empty()) title = "Janela sem título";
        XSetForeground(dpy, gc, cText);
        nigor_text::draw(dpy, buf, gc, font, tx, nigor_text::baseline(c.y, headH, font),
                         nigor_text::fit(dpy, font, title, c.x + c.w - tx - (hot ? c.cs + s2 : s2)));
        if (hot) {
            if (tipHoverClose) ember::rounded(dpy, buf, gc, c.cx, c.cy, c.cs, c.cs, r1, cError);
            XSetForeground(dpy, gc, cText);
            XSetLineAttributes(dpy, gc, 2, LineSolid, CapRound, JoinRound);
            const int m = c.cs / 3;
            XDrawLine(dpy, buf, gc, c.cx + m, c.cy + m, c.cx + c.cs - m, c.cy + c.cs - m);
            XDrawLine(dpy, buf, gc, c.cx + m, c.cy + c.cs - m, c.cx + c.cs - m, c.cy + m);
            XSetLineAttributes(dpy, gc, 0, LineSolid, CapButt, JoinMiter);
        }
        // miniatura: o conteúdo atual da janela, inteiro e centrado
        const int ax = c.x + s2, ay = c.y + headH, aw = c.w - 2 * s2, ah = c.h - headH - s2;
        ember::rounded(dpy, buf, gc, ax, ay, aw, ah, 0, cBg);
        XWindowAttributes wa{};
        const Window fr = frameOf(c.win);
        if (XGetWindowAttributes(dpy, fr, &wa) && wa.map_state == IsViewable && wa.width > 0 && wa.height > 0) {
            if (XRenderPictFormat* fmt = XRenderFindVisualFormat(dpy, wa.visual)) {
                XRenderPictureAttributes pa{};
                pa.subwindow_mode = IncludeInferiors;
                Picture src = XRenderCreatePicture(dpy, fr, fmt, CPSubwindowMode, &pa);
                const double k = std::min((double)aw / wa.width, (double)ah / wa.height);
                const int tw = std::max(1, (int)(wa.width * k)), th = std::max(1, (int)(wa.height * k));
                XTransform t = {{{XDoubleToFixed((double)wa.width / tw), 0, 0},
                                 {0, XDoubleToFixed((double)wa.height / th), 0},
                                 {0, 0, XDoubleToFixed(1)}}};
                XRenderSetPictureTransform(dpy, src, &t);
                XRenderSetPictureFilter(dpy, src, FilterBilinear, nullptr, 0);
                XRenderComposite(dpy, PictOpSrc, src, None, dst, 0, 0, 0, 0,
                                 ax + (aw - tw) / 2, ay + (ah - th) / 2, (unsigned)tw, (unsigned)th);
                XRenderFreePicture(dpy, src);
            }
        } else {   // minimizada: não há imagem, só o ícone e a palavra
            if (icon != windowIcons.end() && icon->second.glyph.ok()) {
                const int box = std::min(48, ah / 2);
                static Image big;
                big = fitToBox(icon->second.glyph, box);
                blitIcon(buf, big, ax + (aw - box) / 2, ay + (ah - box) / 2 - font.height() / 2, box, cBg, gTipBlit);
            }
            const char* label = "minimizada";
            XSetForeground(dpy, gc, cMuted);
            nigor_text::draw(dpy, buf, gc, font, ax + (aw - textW(label)) / 2, ay + ah - s2 - font.descent, label);
        }
    }
    XRenderFreePicture(dpy, dst);
    XCopyArea(dpy, buf, tipWin, gc, 0, 0, (unsigned)tipW, (unsigned)tipH, 0, 0);
    XFreePixmap(dpy, buf);
    XFlush(dpy);
    tipPaintAt = std::chrono::steady_clock::now();
}

bool dockTooltips = true, dockPreviews = true, dockMagnify = true, dockNeighbours = true;
double dockScale = 1.16, dockPower = 0, dockPointer = -1, dockPointerGoal = -1;
int dockSpacing = 0;
bool dockPointerOver = false;
int dockMotionMs = 200;
auto dockMotion = nigor_appearance::Motion::Normal;
std::chrono::steady_clock::time_point dockReorderStart{};
std::map<std::string, int> dockPriorCentres;
Window nameTip = None;
std::string shownName;
int dockExtra() {
    return !traditionalBar && gSurf.argb && dockMagnify && dockMotion != nigor_appearance::Motion::Off ?
           int(std::ceil((dockScale - 1) * dockIconSize)) : 0;
}
int dockOffset() { return barPos == "bottom" || barPos == "right" ? dockExtra() : 0; }
bool verticalDock();
std::pair<int, int> dockPopup(int axis, int w, int h, int gap);

void openTip(int index) {
    using namespace nigor_appearance;
    if (nameTip) XUnmapWindow(dpy, nameTip);
    shownName.clear();
    tipWins = cells[(size_t)index].wins;
    if (tipWins.empty()) { closeTip(); return; }
    std::vector<double> aspects;
    for (const Window w : tipWins) {
        XWindowAttributes wa{};
        const bool ok = XGetWindowAttributes(dpy, frameOf(w), &wa) && wa.width > 0 && wa.height > 0;
        aspects.push_back(ok ? (double)wa.width / wa.height : 16.0 / 10);
    }
    const int headH = font.height() + 2 * s2;
    const PreviewGeom g = previewGeometry(aspects, std::clamp(screenH / 7, 90, 150), headH, s2, s2, screenW - 16);
    tipW = g.w;
    tipH = g.h;
    tipCards.clear();
    for (size_t i = 0; i < tipWins.size(); ++i) {
        const int cs = font.height() + s1;
        const auto [cx, cw] = g.cards[i];
        tipCards.push_back({cx, s2, cw, headH + g.thumbH + s2 * 2, tipWins[i], cx + cw - s1 - cs, s2 + (headH - cs) / 2, cs});
    }
    const auto& cell = cells[(size_t)index];
    const auto [x, y] = dockPopup(cell.x + cell.w / 2, tipW, tipH, dockExtra() + 6);
    if (!tipWin) {
        XSetWindowAttributes attr{};
        attr.override_redirect = True;
        attr.background_pixel = cRaised;
        attr.event_mask = ExposureMask | ButtonPressMask | PointerMotionMask | EnterWindowMask | LeaveWindowMask;
        tipWin = nigor_glass::create(dpy, RootWindow(dpy, scr), x, y, tipW, tipH, gSurf, attr,
                                     CWOverrideRedirect | CWBackPixel | CWEventMask);
        XStoreName(dpy, tipWin, "NigorOS Janelas");
    }
    XMoveResizeWindow(dpy, tipWin, x, y, (unsigned)tipW, (unsigned)tipH);
    // Cantos dos painéis (r2), como os outros flyouts.
    const Pixmap mask = XCreatePixmap(dpy, tipWin, (unsigned)tipW, (unsigned)tipH, 1);
    const GC mgc = XCreateGC(dpy, mask, 0, nullptr);
    XSetForeground(dpy, mgc, 0);
    XFillRectangle(dpy, mask, mgc, 0, 0, (unsigned)tipW, (unsigned)tipH);
    ember::rounded(dpy, mask, mgc, 0, 0, tipW, tipH, r2, 1);
    XShapeCombineMask(dpy, tipWin, ShapeBounding, 0, 0, mask, ShapeSet);
    XFreeGC(dpy, mgc);
    XFreePixmap(dpy, mask);
    tipShown = index;
    tipHover = -1;
    XMapRaised(dpy, tipWin);
    paintTip();
}

void closeNameTip() {
    if (!shownName.empty()) XUnmapWindow(dpy, nameTip);
    shownName.clear();
}

void showNameTip(const Cell& cell) {
    if (cell.name.empty() || cell.name == shownName) return;
    const int h = font.height() + 14;
    const int w = std::min(screenW - 8, textW(cell.name) + 22);
    const auto [x, y] = dockPopup(cell.x + cell.w / 2, w, h, dockExtra() + 5);
    if (!nameTip) {
        XSetWindowAttributes attr{};
        attr.override_redirect = True;
        nameTip = nigor_glass::create(dpy, RootWindow(dpy, scr), x, y, w, h, gSurf, attr, CWOverrideRedirect);
        XShapeCombineRectangles(dpy, nameTip, ShapeInput, 0, 0, nullptr, 0, ShapeSet, Unsorted);
        XStoreName(dpy, nameTip, "NigorOS Nome da aplicação");
    }
    XMoveResizeWindow(dpy, nameTip, x, y, w, h);
    XMapRaised(dpy, nameTip);
    XSetForeground(dpy, gc, cRaised);
    XFillRectangle(dpy, nameTip, gc, 0, 0, w, h);
    XSetForeground(dpy, gc, cText);
    nigor_text::draw(dpy, nameTip, gc, font, 11, nigor_text::baseline(0, h, font),
                     nigor_text::fit(dpy, font, cell.name, w - 22));
    shownName = cell.name;
}

// Chamado quando muda o botão sob o rato (-1 = nenhum).
void updateTooltip(int index) {
    closeNameTip();
    if (index >= 0 && index < (int)cells.size()) {
        tipWanted = index;
        tipHoverAt = std::chrono::steady_clock::now();
        if (tipShown >= 0) closeTip();
    } else {
        tipWanted = -1;
        tipLeaveAt = std::chrono::steady_clock::now();
        if (index < -1) closeTip();          // -2: fechar já (lista do grupo, barra escondida)
    }
}
bool tipActive() {
    if (tipShown >= 0) return true;
    if (tipWanted < 0 || tipWanted >= (int)cells.size()) return false;
    return (dockTooltips && shownName.empty()) || (dockPreviews && !cells[tipWanted].wins.empty());
}
// Batimento do ciclo da barra: atrasos de abrir/fechar e imagem ao vivo.
void tipTick() {
    using clock = std::chrono::steady_clock;
    const auto now = clock::now();
    if (tipShown < 0 && tipWanted >= 0 && tipWanted < (int)cells.size()) {
        const auto& cell = cells[(size_t)tipWanted];
        const auto elapsed = now - tipHoverAt;
        if (dockPreviews && !cell.wins.empty() && elapsed >= std::chrono::milliseconds(700))
            openTip(tipWanted);
        else if (dockTooltips && elapsed >= std::chrono::milliseconds(400))
            showNameTip(cell);
    }
    else if (tipShown >= 0 && tipWanted < 0 && !tipPointerIn && now - tipLeaveAt >= std::chrono::milliseconds(300))
        closeTip();
    else if (tipShown >= 0 && now - tipPaintAt >= std::chrono::milliseconds(500))
        paintTip();   // o que a janela está a mostrar agora
}
void restoreOrFocusWindow(Window w);
// Eventos da pré-visualização; devolve true se o evento era dela.
bool tipEvent(const XEvent& ev) {
    if (!tipWin || ev.xany.window != tipWin) return false;
    if (ev.type == Expose && ev.xexpose.count == 0) paintTip();
    else if (ev.type == EnterNotify) tipPointerIn = true;
    else if (ev.type == LeaveNotify) {
        tipPointerIn = false;
        tipLeaveAt = std::chrono::steady_clock::now();
        if (tipHover != -1) { tipHover = -1; paintTip(); }
    } else if (ev.type == MotionNotify || ev.type == ButtonPress) {
        const int px = ev.type == ButtonPress ? ev.xbutton.x : ev.xmotion.x;
        const int py = ev.type == ButtonPress ? ev.xbutton.y : ev.xmotion.y;
        int hit = -1;
        bool onClose = false;
        for (size_t i = 0; i < tipCards.size(); ++i) {
            const TipCard& c = tipCards[i];
            if (px >= c.x && px < c.x + c.w && py >= c.y && py < c.y + c.h) {
                hit = (int)i;
                onClose = px >= c.cx && px < c.cx + c.cs && py >= c.cy && py < c.cy + c.cs;
            }
        }
        if (ev.type == MotionNotify && (hit != tipHover || onClose != tipHoverClose)) {
            tipHover = hit;
            tipHoverClose = onClose;
            paintTip();
        }
        if (ev.type == ButtonPress && ev.xbutton.button == Button1 && hit >= 0) {
            const Window w = tipCards[(size_t)hit].win;
            if (onClose) {   // pede ao gestor de janelas que a feche (a aplicação pode perguntar)
                // A pré-visualização sai antes: nunca lê uma janela a meio de ser destruída
                // (com o picom a compor, isso deixava zonas do ecrã por redesenhar).
                closeTip();
                tipWanted = -1;
                XSync(dpy, False);
                XEvent e{};
                e.xclient.type = ClientMessage;
                e.xclient.window = w;
                e.xclient.message_type = XInternAtom(dpy, "_NET_CLOSE_WINDOW", False);
                e.xclient.format = 32;
                e.xclient.data.l[0] = CurrentTime;
                e.xclient.data.l[1] = 2;
                XSendEvent(dpy, RootWindow(dpy, scr), False, SubstructureRedirectMask | SubstructureNotifyMask, &e);
                XFlush(dpy);
            } else {
                closeTip();
                tipWanted = -1;
                restoreOrFocusWindow(w);
            }
        }
    }
    return true;
}

// A janela da barra tem a largura do ecrã, mas só as duas cápsulas existem: o resto não se
// desenha nem recebe cliques (vão para o que está por baixo). Com vidro (ARGB ou líquido) o
// recorte é o retângulo de cada cápsula, para a sombra exterior caber; no sólido sem compositor,
// a própria pílula. Só refaz quando a geometria muda.
bool verticalDock() { return barPos == "left" || barPos == "right"; }
int dockAxis(int x, int y) { return verticalDock() ? y : x; }
int dockCross(int x, int y) { return (verticalDock() ? x : y) - dockOffset(); }

std::pair<int, int> dockPopup(int axis, int w, int h, int gap) {
    if (verticalDock()) {
        const int x = barPos == "left" ? barX + barH + gap : barX + screenW - barH - w - gap;
        return {x, barY + std::clamp(axis - h / 2, 4, std::max(4, screenH - h - 4))};
    }
    const int x = barX + std::clamp(axis - w / 2, 4, std::max(4, screenW - w - 4));
    return {x, barY + (barPos == "top" ? barH + gap : screenH - barH - h - gap)};
}

void applyCapsuleShape(int m) {
    static std::array<int, 13> applied{};
    const bool pill = !gSurf.argb;
    const bool vertical = verticalDock();
    const int width = vertical ? barH : screenW, height = vertical ? screenH : barH;
    const std::array<int, 13> want{gCaps.appsX, gCaps.appsW, gCaps.statusX, gCaps.statusW,
                                  width, height, pill ? m : -1, vertical, dockExtra(), dockOffset(), traditionalBar, dockRadius, gStatusTop};
    if (want == applied) return;
    applied = want;
    if (traditionalBar) {
        XShapeCombineMask(dpy, barWin, ShapeBounding, 0, 0, None, ShapeSet);
        XShapeCombineMask(dpy, barWin, ShapeInput, 0, 0, None, ShapeSet);
        return;
    }
    const Pixmap mask = XCreatePixmap(dpy, barWin, width, height, 1);
    const GC mgc = XCreateGC(dpy, mask, 0, nullptr);
    XSetForeground(dpy, mgc, 0);
    XFillRectangle(dpy, mask, mgc, 0, 0, width, height);
    for (const auto& [start, length] : {std::pair{gCaps.appsX, gCaps.appsW}, std::pair{gCaps.statusX, gCaps.statusW}}) {
        const int inset = pill ? m : 0;
        if (length <= 2 * inset || barH <= 2 * inset) continue;
        const int top = start == gCaps.statusX ? gStatusTop : 0;
        const int x = (vertical ? 0 : start) + inset, y = (vertical ? start : top) + inset;
        const int w = (vertical ? barH : length) - 2 * inset, h = (vertical ? length : barH - top) - 2 * inset;
        if (pill) ember::rounded(dpy, mask, mgc, x, y, w, h, std::min(std::min(w, h) / 2, dockRadius > 0 ? dockRadius : INT_MAX), 1);
        else { XSetForeground(dpy, mgc, 1); XFillRectangle(dpy, mask, mgc, x, y, w, h); }
    }
    if (dockExtra()) {
        std::vector<XRectangle> bounds;
        if (gCaps.appsW > 0) {
            const int start = std::max(0, gCaps.appsX - dockExtra());
            const int end = std::min(vertical ? screenH : screenW, gCaps.appsX + gCaps.appsW + dockExtra());
            bounds.push_back({short(vertical ? 0 : start), short(vertical ? start : 0),
                              (unsigned short)(vertical ? barH + dockExtra() : end - start),
                              (unsigned short)(vertical ? end - start : barH + dockExtra())});
        }
        if (gCaps.statusW > 0)
            bounds.push_back({short(vertical ? dockOffset() : gCaps.statusX), short(vertical ? gCaps.statusX : dockOffset() + gStatusTop),
                              (unsigned short)(vertical ? barH : gCaps.statusW), (unsigned short)(vertical ? gCaps.statusW : barH - gStatusTop)});
        XShapeCombineRectangles(dpy, barWin, ShapeBounding, 0, 0, bounds.data(), (int)bounds.size(), ShapeSet, Unsorted);
    } else XShapeCombineMask(dpy, barWin, ShapeBounding, 0, 0, mask, ShapeSet);
    XShapeCombineMask(dpy, barWin, ShapeInput, vertical ? dockOffset() : 0, vertical ? 0 : dockOffset(), mask, ShapeSet);
    XFreeGC(dpy, mgc);
    XFreePixmap(dpy, mask);
}

bool batteryShimmer = false;

void drawBattery(Drawable target, int x, int centerY, int size) {
    // Como na referência: contorno claro, corpo de vidro, carga carmesim com reflexo no topo,
    // polo à direita e raio branco contornado a vinho. Âmbar até 20 %, vermelho até 10 %.
    const int width = size - 3, height = std::max(9, size * 14 / 25);
    const int y = centerY - height / 2, radius = std::max(2, height * 3 / 10);
    const bool low = gBattery.pct <= 10 && !gBattery.charging;
    const auto fill = low ? cError : gBattery.pct <= 20 && !gBattery.charging ? cWarn : cRibbon;
    const auto rim = low ? cError : cText;
    ember::rounded(dpy, target, gc, x + width, centerY - height * 3 / 16, 3, height * 3 / 8, 1, rim);
    ember::rounded(dpy, target, gc, x, y, width, height, radius, rim);
    ember::rounded(dpy, target, gc, x + 1, y + 1, width - 2, height - 2, std::max(1, radius - 1), cRaised);
    const int inner = width - 5, charge = std::max(gBattery.pct > 0 ? 2 : 0, inner * gBattery.pct / 100);
    if (charge) {
        ember::rounded(dpy, target, gc, x + 2 + (width - 4 - inner) / 2, y + 2, charge, height - 4, std::max(1, radius - 2), fill);
        XSetForeground(dpy, gc, cRibbonHi);   // reflexo: a luz vem de cima
        XDrawLine(dpy, target, gc, x + 4, y + 3, x + 2 + charge - 2, y + 3);
    }
    if (gBattery.charging && height >= 9) {
        const int c = x + width / 2;
        XPoint bolt[] = {{short(c + 1), short(y)}, {short(c - 4), short(centerY + 1)}, {short(c - 1), short(centerY + 1)},
                         {short(c - 2), short(y + height)}, {short(c + 4), short(centerY - 1)}, {short(c + 1), short(centerY - 1)}};
        XSetForeground(dpy, gc, cText);
        XFillPolygon(dpy, target, gc, bolt, 6, Nonconvex, CoordModeOrigin);
        XSetForeground(dpy, gc, cBg);
        XDrawLines(dpy, target, gc, bolt, 6, CoordModeOrigin);
    }
}

void drawBar() {
    const int pad = gBar.pad;
    const bool vertical = verticalDock();
    const int axisLen = vertical ? screenH : screenW;
    const int width = vertical ? barH : screenW, height = vertical ? screenH : barH;
    // Todo o desenho vai primeiro para um buffer fora do ecrã e só no fim é
    // copiado de uma vez. Sem isto, o XClearWindow e o reenchimento davam um
    // flash visível sempre que a barra redesenhava.
    const Drawable target = XCreatePixmap(dpy, barWin, width, height, (unsigned)gSurf.depth);
    gBarTarget = target;
    // Fora das cápsulas: transparente (ARGB) ou cortado pelo recorte XShape (applyCapsuleShape).
    XSetForeground(dpy, gc, gSurf.argb ? 0 : cBg);
    XFillRectangle(dpy, target, gc, 0, 0, width, height);

    // ---- 1. medir a cápsula de estado (leituras da direita) ----
    char buf[64];
    std::string clock, info, host;
    if (showClock) {
        time_t t = time(nullptr);
        struct tm lt{};
        localtime_r(&t, &lt);
        strftime(buf, sizeof buf, showSeconds ? "%H:%M:%S" : "%H:%M", &lt);
        clock = buf;
    }
    if (showCpu || showRam) {
        static Cpu prev{};
        static bool havePrev = false;
        Cpu now{};
        double cpuPct = -1;
        if (readCpu(now)) {
            if (havePrev && now.total > prev.total)
                cpuPct = 100.0 * (double)(now.total - prev.total -
                                          (now.idle - prev.idle)) /
                         (double)(now.total - prev.total);
            prev = now;
            havePrev = true;
        }
        Mem m{};
        readMem(m);
        char tmp[48];
        if (showCpu && cpuPct >= 0) {
            snprintf(tmp, sizeof tmp, "cpu %.0f%% ", cpuPct);
            info += tmp;
        }
        if (showRam && m.total) {
            snprintf(tmp, sizeof tmp, "ram %.0f%%",
                     100.0 * (double)(m.total - m.avail) / (double)m.total);
            info += tmp;
        }
    }
    if (showHost) {
        char h[64] = "nigor";
        gethostname(h, sizeof h);
        host = h;
    }
    const int glyphH = traditionalBar || verticalDock() ? barH : barH - nigor_dock::statusLift(barH - 2 * liquidInset());
    const int speakerW = nigor_volume_icon::sizeForHeight(glyphH);
    const int wifiW = nigor_network_icon::sizeForHeight(glyphH);
    const int speakerGap = std::max(8,gBar.glyphGap);
    const bool trayShown = gTrayCount > 0 || access(NIGOR_TRAY_EXECUTABLE, X_OK) == 0;
    int statusContent = 0;
    std::string dateLine;
    if (!clock.empty() && !vertical && barH >= 40 && gSmallFont) {
        time_t t = time(nullptr);
        struct tm lt{};
        localtime_r(&t, &lt);
        dateLine = shortDate(lt);
    }
    const auto& clockFont = dateLine.empty() || !gBoldFont ? font : gBoldFont;
    const int clockW = std::max(nigor_text::width(dpy, clockFont, clock), dateLine.empty() ? 0 : nigor_text::width(dpy, gSmallFont, dateLine));
    if (!clock.empty()) statusContent += clockW + gBar.glyphGap;
    const std::string batteryText = gBattery.present ? std::to_string(gBattery.pct) + "%" : "";
    const int batteryW = wifiW;   // pilha deitada, da largura de um ícone
    if (gBattery.present) statusContent += batteryW + 4 + textW(batteryText) + gBar.glyphGap;
    statusContent += speakerW + speakerGap;
    statusContent += wifiW + gBar.glyphGap;
    if (gSecurityIcon.ok()) statusContent += wifiW + gBar.glyphGap;
    if (trayShown) statusContent += wifiW / 2 + gBar.glyphGap;
    if (!info.empty()) statusContent += textW(info) + gBar.glyphGap;
    if (!host.empty()) statusContent += textW(host);
    else statusContent -= gBar.glyphGap;   // o último elemento não leva espaço à esquerda
    // Multimédia: vive na cápsula de estado, à esquerda das leituras.
    int mediaW = 0, mediaChrome = 0, mediaG = 0, mediaPh = 0;
    std::string mediaLabel;
    if (!gPlaying.bus.empty()) {
        using namespace nigor_appearance;
        mediaLabel = nigor_mpris::label(gPlaying);
        mediaG = std::max(10, font.height() * 3 / 4);
        mediaPh = std::min(barH - 2 * std::max(gBar.cellInset, liquidInset() + 3) + 4, font.height() + 2 * s2);
        gMedia.setCoverSize(mediaPh - 4);   // a próxima capa já vem neste tamanho
        const int cover = gCover.ok() ? mediaPh - 4 : 0;
        const int lead = cover ? 2 + cover + s2 : s3;
        mediaChrome = lead + mediaG + s2 + mediaG + s2 + s2 + mediaG + s3;
        mediaW = std::min(mediaChrome + textW(mediaLabel), std::max(mediaChrome, screenW / 5));
        if (mediaW < mediaChrome + textW("abcdef")) mediaW = 0;   // sem espaço para ~6 letras, não aparece
    }
    const int m = liquidInset();                       // margem do vidro dentro de cada cápsula
    // Dock horizontal: o estado é uma pílula mais baixa, assente na mesma base da Dock.
    const int sTop = traditionalBar || vertical ? 0 : nigor_dock::statusLift(barH - 2 * m), sH = barH - sTop;
    const int statusPad = traditionalBar ? std::max(8, barH / 5) : m + (sH - 2 * m) / 3;      // longe da curva da ponta
    gStatusTop = sTop;
    const int statusRow = std::max(24, barH / 2);
    const int statusRows = 2 + !clock.empty() + gBattery.present + trayShown + gSecurityIcon.ok() + 3 * !gPlaying.bus.empty();
    const int statusW = vertical ? std::min(axisLen * 3 / 4, 2 * statusPad + statusRows * statusRow) :
                                  2 * statusPad + statusContent + (mediaW ? mediaW + gBar.glyphGap : 0);

    // ---- 2. medir a cápsula das aplicações ----
    cells.clear();
    if (dockModelDirty) {
        dockModelDirty = false;
        const Window root = RootWindow(dpy, scr);
        dockDesktop = readCardinal(root, aCurDesktop, 0);
        dockDesktops = readCardinal(root, aNumDesktops, 1);
        dockActive = activeWindow();
        const auto allWindows = clientList();
        std::vector<Window> clients;
        std::vector<std::pair<Window, std::string>> windowApps;
        dockClasses.clear();
        for (const Window win : allWindows) {
            const long desktop = readCardinal(win, aWmDesktop, -1);
            if (desktop >= 0 && desktop != dockDesktop && desktop != 0xFFFFFFFF) continue;
            clients.push_back(win);
            const auto hint = classOf(win);
            dockClasses.emplace(win, hint);
            AppInfo info;
            lookupAppInfo(hint, info);
            const std::string cls = lower(hint.cls.empty() ? hint.instance : hint.cls);
            const auto id = !info.id.empty() ? info.id : !cls.empty() ? "wm:" + cls : "win:" + std::to_string(win);
            windowApps.emplace_back(win, id);
            if (win == dockActive) dockRecent[id] = win;
        }
        const std::set<Window> live(allWindows.begin(), allWindows.end());
        std::erase_if(dockRecent, [&](const auto& app) { return !live.count(app.second); });
        syncIconSubscriptions(allWindows);
        pruneWindowIcons(clients);
        std::vector<std::string> availablePins;
        for (const auto& id : pinnedIds)
            if (dockPins.count(id)) availablePins.push_back(id);
        dockModel = nigor_dock::dockItems(availablePins, windowApps);
    }
    const auto& items = dockModel;
    const auto act = dockActive;
    const auto desktop = dockDesktop, desktops = dockDesktops;
    const int inset = std::max(gBar.cellInset, m + 3), cellCh = barH - 2 * inset;
    const std::string where = desktops > 1 ? std::to_string(desktop + 1) + "/" + std::to_string(desktops) : "";
    const double scale = !dockMagnify || !dockMotionMs ? 1.0 :
                         gSurf.argb ? dockScale : std::min(dockScale, 1.12);
    const int cellGap = nigor_dock::iconGap(std::min(dockIconSize, cellCh - 4), scale, dockSpacing);
    const int whereW = where.empty() ? 0 : vertical ? font.height() + cellGap : textW(where) + cellGap * 2;
    const int margin = traditionalBar ? 5 : std::max(0, 10 - m);
    const int padding = traditionalBar ? 0 : dockPadding;
    const int groupGap = traditionalBar ? 8 : 12;
    // Barra tradicional: a caixa «Pesquisar» a seguir ao botão Iniciar (referência).
    const int searchW = traditionalBar && !vertical ? std::max(160, std::min(280, axisLen / 7)) : 0;
    const int chrome = gBar.startW + whereW + inset + 2 * padding + (searchW ? searchW + cellGap : 0);
    const int limit = std::min(axisLen * (traditionalBar ? 100 : dockWidth) / 100,
                               axisLen - statusW - 2 * margin - groupGap);
    int shown = 0;
    const int cw = nigor_dock::fitIcon((int)items.size(), std::min(dockIconSize + 4, cellCh),
                                      cellGap, limit - chrome, shown);
    const int iconPx = std::max(8, std::min(dockIconSize, cw - 4));
    overflowItems.assign(items.begin() + (shown < (int)items.size() && shown > 0 ? shown - 1 : shown), items.end());
    // A Lixeira fica no fim, separada das aplicações por um fio (só na Dock).
    trashIndex = -1;
    for (int i = 0; i < shown; ++i) if (items[i].id == "nigor-trash.desktop") trashIndex = i;
    const int trashGap = !traditionalBar && !vertical && trashIndex > 0 ? cellGap + 2 : 0;
    if (trashGap == 0) trashIndex = -1;
    const int appsW = std::max(barH, chrome + shown * (cw + cellGap) + trashGap);

    // ---- 3. posicionar: aplicações ao centro do ecrã inteiro, estado no canto ----
    gCaps = nigor_dock::layoutCapsules(axisLen, appsW, statusW, margin, groupGap, dockAlign);

    // ---- 4. fundo de cada cápsula ----
    if (gSurf.liquid) {
        // Cada cápsula amostra apenas a sua região e exclui a janela da barra.
        if (!gDockSceneStarted) {
            gDockScene.start(dpy, scr, barWin, false);
            gStatusScene.start(dpy, scr, barWin, false);
            gDockSceneStarted = true;
        }
        const int wy = barY + (barPos == "top" ? 0 : screenH - barH);
        const int wx = barX + (barPos == "right" ? screenW - barH : 0);
        auto glass = [&](nigor_liquid::Backdrop& scene, nigor_liquid::Glass& g, int& builtX, int pos, int length, int top = 0) {
            const int w = vertical ? barH : length, h = vertical ? length : barH - top;
            const int x = vertical ? wx : barX + pos, y = vertical ? barY + pos : wy + top;
            scene.move(x, y, w, h);
            if (w <= 0 || h <= 0) { g = {}; return; }
            const auto& theme = nigor_appearance::tokens(nigor_appearance::light());
            auto back = scene.sample(theme, 1);
            if (back.px.empty() && !gLiquidStale && g.w == w && g.h == h && builtX == pos) return;
            auto lp = nigor_liquid::preset(traditionalBar ? nigor_liquid::Material::Thick :
                                                            nigor_liquid::Material::Spotlight);
            lp.inset = traditionalBar && dockShadow ? 1 : m;
            const double radius = std::min(w - 2 * m, h - 2 * m) / 2.0;
            lp.radius = traditionalBar ? 0 : std::min(radius, dockRadius ? (double)dockRadius : radius);
            lp.bezel = traditionalBar ? 2 : std::min(lp.bezel * dockGlassIntensity, lp.radius);
            lp.tintOverride = dockBackground.empty() ? "" : gTint;
            lp.shadowStrength = dockShadow ? (traditionalBar ? .25 : 1.0) : 0;
            lp.blur = dockBlur >= 0 ? dockBlur : traditionalBar ? 2 : 5;
            if (traditionalBar) {
                lp.bevelMin = lp.bevelMax = 2;
                lp.thickness = .30 * dockGlassIntensity;
                lp.chroma = .03;
                lp.specular = .10 * dockGlassIntensity;
                lp.alphaFloor = !gSurf.argb && dockOpacity >= 0 ? std::max(.75, dockOpacity / 100.0) : .88;
                lp.surfaceAlpha = dockOpacity < 0 ? .96 : dockOpacity / 100.0;
            } else {
                lp.alphaFloor = dockOpacity < 0 ? .66 : dockOpacity / 100.0;
                lp.saturation = 1 + .5 * dockGlassIntensity;
            }
            if (back.px.empty()) back = nigor_liquid::wallpaper(dpy, scr, x, y, w, h);
            if (back.px.empty()) back = {w, h, std::vector<uint32_t>((size_t)w * h, pixelToRgb(cBg))};
            auto tokens = nigor_appearance::tokens(nigor_appearance::light());
            if (!lp.tintOverride.empty()) tokens.bg = lp.tintOverride.c_str();
            nigor_liquid::build(g, std::move(back), lp, tokens, gSurf.argb);
            // O rebordo Spotlight é estático. Só a gota e a luz mudam depois disto.
            nigor_liquid::light(g);
            g.base = g.out;
            builtX = pos;
        };
        if (traditionalBar) {
            glass(gDockScene, gLiquid, gLiquidX, 0, axisLen);
            if (gLiquidStatus.ready()) gStatusScene.pause();
            gStatusScene.move(0, 0, 0, 0);
            gLiquidStatus = {};
        } else {
            glass(gDockScene, gLiquid, gLiquidX, gCaps.appsX, gCaps.appsW);
            glass(gStatusScene, gLiquidStatus, gLiquidStatusX, gCaps.statusX, gCaps.statusW, sTop);
        }
        gLiquidStale = false;
        if (gLiquid.ready()) cMuted = hexColor(gLiquid.dim.c_str(), cText);
    }
    if (traditionalBar) {
        if (gLiquid.ready()) nigor_liquid::put(dpy, target, gc, gLiquid, gSurf.visual, gSurf.depth);
        else {
            XSetForeground(dpy, gc, cBg);
            XFillRectangle(dpy, target, gc, 0, 0, width, height);
        }
        XSetForeground(dpy, gc, cOutline);
        const int edge = barPos == "left" || barPos == "top" ? barH - 1 : 0;
        XDrawLine(dpy, target, gc, vertical ? edge : 0, vertical ? 0 : edge,
                  vertical ? edge : width - 1, vertical ? height - 1 : edge);
    } else if (gLiquid.ready()) {   // Liquid Glass: rebordo, gota sob a janela ativa e feixe do ponteiro
        nigor_liquid::restore(gLiquid);
        if (gDropTarget >= 0 && gDrop.toX >= 0) {
            const int dh = barH - 2 * inset;
            double sx = 1, sy = 1;
            if (gSurf.animate) nigor_liquid::squash(gDrop.tSquash, sx, sy);
            if (vertical) nigor_liquid::drop(gLiquid, inset, gDrop.x(), dh, gDrop.w(), gSpot, sy, sx);
            else nigor_liquid::drop(gLiquid, gDrop.x(), inset, gDrop.w(), dh, gSpot, sx, sy);
        }
        if (gSurf.animate && !vertical) nigor_liquid::beam(gLiquid, gLight, gSpot, (int)gLiquid.p.inset);
        nigor_liquid::put(dpy, target, gc, gLiquid, gSurf.visual, gSurf.depth, vertical ? 0 : gCaps.appsX, vertical ? gCaps.appsX : 0);
        nigor_liquid::put(dpy, target, gc, gLiquidStatus, gSurf.visual, gSurf.depth, vertical ? 0 : gCaps.statusX, vertical ? gCaps.statusX : sTop);
    } else {
        // Sólido ou translúcido do picom: a mesma pílula, com o fio de luz em cima.
        const int r = std::min((barH - 2 * m) / 2, dockRadius > 0 ? dockRadius : INT_MAX);
        for (const auto [cx, cw] : {std::pair{gCaps.appsX, gCaps.appsW}, std::pair{gCaps.statusX, gCaps.statusW}}) {
            if (cw <= 2 * m) continue;
            const int top = cx == gCaps.statusX ? sTop : 0;
            if (vertical) {
                ember::rounded(dpy, target, gc, m, cx + m, barH - 2 * m, cw - 2 * m, r, cBg);
                continue;
            }
            const int rr = std::min(r, (barH - top - 2 * m) / 2);
            ember::rounded(dpy, target, gc, cx + m, top + m, cw - 2 * m, barH - top - 2 * m, rr, cBg);
            if (gSurf.argb && dockGlassEnabled) nigor_glass::rim(dpy, target, gc, gSurf, gTint.c_str(), cx + m + rr, top + m, cw - 2 * m - 2 * rr, std::max(4, barH / 7));
            else { XSetForeground(dpy, gc, cSheen); XDrawLine(dpy, target, gc, cx + m + rr, top + m, cx + cw - m - rr, top + m); }
        }
    }

    // O emblema assenta no círculo da ponta da cápsula, a 62 % do diâmetro: longe da curva e do rebordo.
    if (gStartLogo.ok()) {
        const int d = barH - 2 * m;
        const int box = std::max(8, d * (traditionalBar ? 62 : 76) / 100);
        const Image fitted = fitToBox(gStartLogo, box);
        const int offset = m + (d - box) / 2;
        blitIcon(target, fitted, offset + (vertical ? 0 : gCaps.appsX), offset + (vertical ? gCaps.appsX : 0), box, cBg);
    } else {
        if (vertical) ember::icon(dpy, target, gc, 6, barH / 2 - 8, gCaps.appsX + pad + 2, cRibbonHi);
        XSetForeground(dpy,gc,cText);
        if (!vertical) nigor_text::draw(dpy,target,gc,font,gCaps.appsX+gBar.labelX,nigor_text::baseline(0,barH,font),"Iniciar");
    }

    // ---- 5. células das aplicações ----
    // Um botão por aplicação, com o ícone centrado e sem texto permanente. A
    // geometria é publicada em _NIGOR_BAR_CELLS para inspeção externa.
    int x = gCaps.appsX + gBar.startW + cellGap + padding;
    gSearchBox = {0, 0};
    if (searchW) {
        const int ph = std::min(barH - 2 * inset, font.height() + 2 * nigor_appearance::s3), py = (barH - ph) / 2;
        ember::rounded(dpy, target, gc, x, py, searchW, ph, ph / 2, cOutline);
        ember::rounded(dpy, target, gc, x + 1, py + 1, searchW - 2, ph - 2, ph / 2 - 1, cRaised);
        XSetForeground(dpy, gc, cText);
        XSetLineAttributes(dpy, gc, 2, LineSolid, CapRound, JoinRound);
        const int gx = x + ph / 2, gy = py + ph / 2 - 6;
        XDrawArc(dpy, target, gc, gx - 2, gy, 10, 10, 0, 360 * 64);
        XDrawLine(dpy, target, gc, gx + 7, gy + 9, gx + 11, gy + 13);
        XSetLineAttributes(dpy, gc, 0, LineSolid, CapButt, JoinMiter);
        XSetForeground(dpy, gc, cMuted);
        nigor_text::draw(dpy, target, gc, font, gx + 18, nigor_text::baseline(py, ph, font), "Pesquisar");
        gSearchBox = {x, searchW};
        x += searchW + cellGap;
    }
    if (!where.empty()) {
        // Indicador da área: "2/4", logo a seguir ao emblema.
        XSetForeground(dpy, gc, cMuted);
        nigor_text::draw(dpy, target, gc, font, vertical ? (barH-textW(where))/2 : x,
                         vertical ? x + font.ascent : nigor_text::baseline(0, barH, font), where);
        x += whereW;
    }
    // Separadores da Dock, como na referência: um fio vertical que se apaga nas pontas.
    auto separator = [&](int at) {
        if (traditionalBar || vertical) return;
        const int top = barH * 3 / 10, bottom = barH * 7 / 10;
        XSetForeground(dpy, gc, cOutline);
        XDrawLine(dpy, target, gc, at, top + 3, at, bottom - 3);
        XSetForeground(dpy, gc, cSheen);
        XDrawLine(dpy, target, gc, at, top + (bottom - top) / 3, at, bottom - (bottom - top) / 3);
    };
    if (gStartLogo.ok()) separator(gCaps.appsX + gBar.startW + (cellGap + padding) / 2);
    std::vector<int> nominalCenters;
    for (int i = 0, extra = 0; i < shown; ++i) {
        if (i == trashIndex) extra = trashGap;
        nominalCenters.push_back(x + extra + i * (cw + cellGap) + cw / 2);
    }
    std::vector<double> drawCenters;
    const auto scales = nigor_dock::magnify(nominalCenters, iconPx, dockPointer,
        dockPriorCentres.empty() ? 1 + nigor_dock::smoothMotion(dockPower) * (scale - 1) : 1, dockNeighbours, drawCenters);
    const int reorderMs = nigor_appearance::motionMs(180, dockMotion);
    double rearrange = 1;
    if (!dockPriorCentres.empty() && reorderMs > 0) {
        const double elapsed = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - dockReorderStart).count();
        rearrange = nigor_appearance::easeOutCubic(elapsed / reorderMs);
    }
    if (rearrange >= 1) dockPriorCentres.clear();
    double dropTarget = -1;
    for (int index = 0; index < shown; ++index) {
        const auto& item = items[index];
        const bool overflow = index == shown - 1 && !overflowItems.empty();
        const auto wins = overflow ? std::vector<Window>{} : item.wins;
        const bool active = std::find(wins.begin(), wins.end(), act) != wins.end();
        const auto recent = dockRecent.find(item.id);
        Window w = active ? act : wins.empty() ? None : wins.back();
        if (!active && recent != dockRecent.end() && std::find(wins.begin(), wins.end(), recent->second) != wins.end())
            w = recent->second;
        const std::string id = overflow ? "" : item.id;
        std::string appName;
        Image glyph;
        if (w != None) launching.erase(id);
        if (w != None && !dockPins.count(id)) {
            glyph = glyphForWindow(w, dockClasses.at(w), iconPx, appName);
        } else if (auto pin = dockPins.find(id); pin != dockPins.end()) {
            auto& data = pin->second;
            appName = data.entry.name;
            if (data.size != iconPx) {
                Image image;
                const auto path = iconFileForName(data.entry.icon, iconPx);
                data.glyph = loadImageFile(path, image) ? fitToBox(image, iconPx) : Image{};
                data.size = iconPx;
            }
            glyph = data.glyph;
        }
        if (appName.empty()) appName = overflow ? "Mais aplicações" : w != None ? windowName(w) : id;
        if (index == trashIndex) { separator(x + trashGap / 2 - cellGap / 2); x += trashGap; }
        if (x + cw > gCaps.appsX + gCaps.appsW - inset) break;
        const bool hovered = ((int)index == hoverIndex);
        // Com vidro líquido a célula ativa não tem fundo próprio: é a gota (desenhada no vidro).
        if (traditionalBar && index > 0 && !item.pinned && items[index - 1].pinned) {
            XSetForeground(dpy, gc, cOutline);
            const int divider = x - cellGap / 2;
            XDrawLine(dpy, target, gc, vertical ? barH / 3 : divider, vertical ? divider : barH / 3,
                      vertical ? barH * 2 / 3 : divider, vertical ? divider : barH * 2 / 3);
        }
        const bool dropCell = !traditionalBar && active && gLiquid.ready();
        if (dropCell) { dropTarget = x - gCaps.appsX; gDropW = cw; }   // coordenadas do vidro
        const unsigned long fill = (active || hovered) && !dropCell ? cRaised : cBg;
        if ((active || hovered) && !dropCell) {
            ember::rounded(dpy,target,gc,vertical ? inset : x,vertical ? x : inset,vertical ? cellCh : cw,vertical ? cw : cellCh,nigor_appearance::r1,fill);
            XSetForeground(dpy, gc, cSheen);
            if (!vertical) XDrawLine(dpy, target, gc, x + nigor_appearance::r1, inset,
                      x + cw - nigor_appearance::r1 - 1, inset);
        }
        const int scaled = overflow ? iconPx : std::min(barH - 10, (int)std::lround(iconPx * scales[index]));
        double destination = drawCenters[index];
        if (const auto previous = dockPriorCentres.find(id); previous != dockPriorCentres.end())
            destination = previous->second + rearrange * (destination - previous->second);
        const int center = std::clamp(int(std::lround(destination)), scaled / 2, std::max(scaled / 2, axisLen - scaled / 2));
        const int along = center - scaled / 2;
        const bool edgeHigh = barPos == "bottom" || barPos == "right";
        const int lift = 2 + (scaled - iconPx) / 3;
        const int cross = std::clamp((barH - scaled) / 2 + (edgeHigh ? -lift : lift),
                                     edgeHigh ? 0 : 7, barH - scaled - (edgeHigh ? 7 : 0));
        const int ix = vertical ? cross : along, iy = vertical ? along : cross;
        if (overflow) {
            XSetForeground(dpy, gc, cText);
            nigor_text::draw(dpy, target, gc, font, vertical ? (barH - textW("»")) / 2 : x + (cw - textW("»")) / 2,
                             vertical ? nigor_text::baseline(x, cw, font) : nigor_text::baseline(0, barH, font), "»");
        } else if (glyph.ok()) {
            blitIcon(target, scaled == iconPx ? glyph : fitToBox(glyph, scaled), ix, iy, scaled, fill);
        } else {
            drawFallbackGlyph(target, ix, iy, scaled, active ? cText : cMuted, fill);
        }
        const auto pending = launching.find(id);
        const bool pulse = pending != launching.end() && (dockMotion == nigor_appearance::Motion::Off ||
            std::chrono::duration_cast<std::chrono::milliseconds>(pending->second - std::chrono::steady_clock::now()).count() % 600 > 300);
        if (w != None || pulse) {
            const auto mark = nigor_dock::runningMark(center, cross, scaled, (double)scaled / iconPx, active, edgeHigh);
            // Halo carmesim por baixo e o ponto luminoso por cima (o brilho da referência).
            ember::rounded(dpy, target, gc, (vertical ? mark.cross : mark.along) - 2, (vertical ? mark.along : mark.cross) - 2,
                           (vertical ? mark.thickness : mark.length) + 4, (vertical ? mark.length : mark.thickness) + 4, 4, cRibbon);
            ember::rounded(dpy, target, gc, vertical ? mark.cross : mark.along, vertical ? mark.along : mark.cross,
                           vertical ? mark.thickness : mark.length, vertical ? mark.length : mark.thickness, 2, cRibbonHi);
        }
        const int hit = std::max(cw, scaled);
        cells.push_back({center - hit / 2, hit, w, wins, id, appName});
        x += cw + cellGap;
    }
    // A gota vai para a célula ativa no próximo passo da mola; sem janela ativa, desaparece.
    if (dropTarget != gDropTarget || (dropTarget >= 0 && gDrop.toW != gDropW)) {
        // Só se mexe quando a janela ativa muda (nunca ao passar o rato); aparece já no sítio da 1.ª vez.
        gDrop.go(dropTarget, gDropW, gSurf.animate && gDropTarget >= 0 && dropTarget >= 0);
        gDropTarget = dropTarget;
    }
    if (!gPointerIn)   // em repouso, a luz fica sobre a gota a meia força (sem janela ativa, apaga-se)
        gLight.target(dropTarget >= 0 ? dropTarget + gDropW / 2 : gLight.gx, barH / 2.0, dropTarget >= 0 ? 0.5 : 0);
    static std::vector<unsigned long> publishedCells;
    static bool publishedOnce = false;
    std::vector<unsigned long> layout;
    layout.reserve(cells.size() * 2);
    for (const auto& cell : cells) {
        layout.push_back((unsigned long)cell.x);
        layout.push_back((unsigned long)cell.w);
    }
    if (!publishedOnce || publishedCells != layout) {
        XChangeProperty(dpy, barWin, aCells, XA_CARDINAL, 32, PropModeReplace,
                        reinterpret_cast<unsigned char*>(layout.data()), (int)layout.size());
        publishedCells = std::move(layout);
        publishedOnce = true;
    }

    if (vertical) {
        int position = gCaps.statusX + statusPad;
        auto row = [&](HitBox& box) {
            const int top = position;
            position += statusRow;
            box = position <= gCaps.statusX + gCaps.statusW - m ? HitBox{top, statusRow} : HitBox{0, 0};
            return box.w > 0;
        };
        auto label = [&](HitBox& box, const std::string& value) {
            if (value.empty() || !row(box)) return;
            const auto text = nigor_text::fit(dpy, font, value, barH - 2 * m - 4);
            XSetForeground(dpy, gc, cText);
            nigor_text::draw(dpy, target, gc, font, (barH - textW(text)) / 2,
                             nigor_text::baseline(box.x, box.w, font), text);
        };
        auto icon = [&](HitBox& box, const Image& glyph, int size) {
            if (row(box)) blitIcon(target, glyph, (barH - size) / 2, box.x + (box.w - size) / 2, size, cBg);
        };
        gSpeakerBox = gWifiBox = gClockBox = gBatteryBox = gSecurityBox = gTrayBox = {0, 0};
        gMediaPrevBox = gMediaBox = gMediaNextBox = {0, 0};
        const auto* output = audio.master();
        const int size = std::min(statusRow - 2, wifiW);
        if (!gPlaying.bus.empty()) {
            label(gMediaPrevBox, "<<");
            label(gMediaBox, gPlaying.status == "Playing" ? "II" : ">");
            label(gMediaNextBox, ">>");
        }
        if (trayShown) label(gTrayBox, "...");
        if (gSecurityIcon.ok()) icon(gSecurityBox, fitToBox(gSecurityIcon, size), size);
        icon(gSpeakerBox, volumeGlyph(nigor_volume_icon::state(output != nullptr, output && output->muted,
                      output ? nigor_audio::level(output->volume) : 0.0), size), size);
        icon(gWifiBox, networkGlyph(network.icon(), size), size);
        if (gBattery.present && row(gBatteryBox)) {
            const int w = std::min(size, 20);
            const int tw = textW(batteryText);
            const bool showLevel = barH >= w + tw + 10;
            const int x = (barH - w - (showLevel ? tw + 4 : 0)) / 2;
            drawBattery(target, x, gBatteryBox.x + statusRow / 2, w);
            if (showLevel) {
                XSetForeground(dpy, gc, cText);
                nigor_text::draw(dpy, target, gc, font, x + w + 4,
                                 nigor_text::baseline(gBatteryBox.x, statusRow, font), batteryText);
            }
        }
        label(gClockBox, clock);
    } else {
    // direita: relógio, glifos e leituras, com recuos derivados da fonte
    const int base = nigor_text::baseline(sTop, sH, font), sMid = sTop + sH / 2;
    int rx = gCaps.statusX + gCaps.statusW - statusPad;
    gClockBox = {0, 0};
    if (!clock.empty()) {
        const int tw = nigor_text::width(dpy, clockFont, clock);
        gClockBox = {rx - clockW - 6, clockW + 14};
        XSetForeground(dpy, gc, cText);
        if (dateLine.empty()) nigor_text::draw(dpy, target, gc, font, rx - tw, base, clock);
        else {   // hora em cima, data por baixo, alinhadas à direita
            const int total = clockFont.height() + gSmallFont.height();
            const int top = sTop + (sH - total) / 2;
            nigor_text::draw(dpy, target, gc, clockFont, rx - tw, top + clockFont.ascent, clock);
            XSetForeground(dpy, gc, cMuted);
            nigor_text::draw(dpy, target, gc, gSmallFont, rx - nigor_text::width(dpy, gSmallFont, dateLine),
                             top + clockFont.height() + gSmallFont.ascent, dateLine);
        }
        rx -= clockW + gBar.glyphGap;
    }
    // Bateria: pilha deitada que enche com a carga, e a percentagem. Âmbar até 20 %,
    // vermelho até 10 %; a carregar, enchimento no acento e um raio.
    gBatteryBox = {0, 0};
    if (gBattery.present) {
        const int tw = textW(batteryText);
        XSetForeground(dpy, gc, gBattery.charging ? cText : gBattery.pct <= 10 ? cError : cMuted);
        nigor_text::draw(dpy, target, gc, font, rx - tw, base, batteryText);
        rx -= tw + 4;
        const int bx = rx - batteryW;
        drawBattery(target, bx, sMid, batteryW);
        gBatteryBox = {bx - 2, rx - bx + 4 + tw};
        rx -= batteryW + gBar.glyphGap;
    }
    // Flow vectors, rasterized at build time. Existing AUDIO-006 state only.
    const auto* output=audio.master();
    const auto state=nigor_volume_icon::state(output!=nullptr,output && output->muted,
                                              output?nigor_audio::level(output->volume):0.0);
    gSpeakerBox = {rx+1-speakerW,speakerW}; // contains the old clickable region
    blitIcon(target,volumeGlyph(state,speakerW),gSpeakerBox.x,sTop+(sH-speakerW)/2,
             speakerW,cBg,gVolumeBlit);
    XSetForeground(dpy,gc,cMuted);
    // Button layout, like _NIGOR_BAR_CELLS: local coordinates, no audio data.
    // Publish only if geometry changes; the launcher still resolves root
    // coordinates at the instant of the click.
    static std::array<unsigned long,4> publishedSpeaker{};
    const std::array<unsigned long,4> speakerBounds={static_cast<unsigned long>(gSpeakerBox.x),0,
        static_cast<unsigned long>(gSpeakerBox.w),static_cast<unsigned long>(barH)};
    if(publishedSpeaker!=speakerBounds){
        XChangeProperty(dpy,barWin,XInternAtom(dpy,"_NIGOR_BAR_VOLUME_BUTTON",False),XA_CARDINAL,32,
                        PropModeReplace,reinterpret_cast<const unsigned char*>(speakerBounds.data()),4);
        publishedSpeaker=speakerBounds;
    }
    rx -= speakerW + speakerGap;
    // Rede: glifo Flow derivado do snapshot real (NETWORK-005). Sem animações —
    // o desenho só muda quando o hash relevante do snapshot muda (contrato §8/§9).
    // A área clicável antiga [rx-14, rx+8) fica contida na nova.
    gWifiBox = {rx + 1 - wifiW, wifiW + 8};
    blitIcon(target, networkGlyph(network.icon(), wifiW), rx - wifiW, sTop + (sH - wifiW) / 2,
             wifiW, cBg, gNetworkBlit);
    // Geometria publicada como a do altifalante: coordinates locais, sem dados de rede.
    static std::array<unsigned long,4> publishedNetwork{};
    const std::array<unsigned long,4> networkBounds={static_cast<unsigned long>(gWifiBox.x),0,
        static_cast<unsigned long>(gWifiBox.w),static_cast<unsigned long>(barH)};
    if(publishedNetwork!=networkBounds){
        XChangeProperty(dpy,barWin,XInternAtom(dpy,"_NIGOR_BAR_NETWORK_BUTTON",False),XA_CARDINAL,32,
                        PropModeReplace,reinterpret_cast<const unsigned char*>(networkBounds.data()),4);
        publishedNetwork=networkBounds;
    }
    rx -= wifiW + gBar.glyphGap;
    // CyberSafe: o ícone oficial, sem estado (o estado vê-se no painel).
    gSecurityBox = {0, 0};
    if (gSecurityIcon.ok()) {
        static Image fitted;
        if (fitted.w != wifiW && fitted.h != wifiW) fitted = fitToBox(gSecurityIcon, wifiW);
        gSecurityBox = {rx - wifiW, wifiW + 4};
        blitIcon(target, fitted, rx - wifiW, sTop + (sH - wifiW) / 2, wifiW, cBg, gSecurityBlit);
        // Ponto de estado: vermelho = crítico / erro, âmbar = proteção incompleta, anel apagado =
        // serviço desligado (app fechada). Sem ponto antes da primeira leitura e com proteção completa.
        if (gSecurityOffline) {
            const int dot = std::max(6, wifiW / 3);
            const int dx = rx - dot, dy = sTop + (sH - wifiW) / 2 + wifiW - dot;
            XSetForeground(dpy, gc, cBg);
            XFillArc(dpy, target, gc, dx - 1, dy - 1, dot + 2, dot + 2, 0, 360 * 64);
            XSetForeground(dpy, gc, cMuted);
            XSetLineAttributes(dpy, gc, 2, LineSolid, CapRound, JoinRound);
            XDrawArc(dpy, target, gc, dx + 1, dy + 1, dot - 2, dot - 2, 0, 360 * 64);
            XSetLineAttributes(dpy, gc, 0, LineSolid, CapButt, JoinMiter);
        } else if (gSecurityTone == nigor_security::Tone::Bad || gSecurityTone == nigor_security::Tone::Warn) {
            const int dot = std::max(6, wifiW / 3);
            const int dx = rx - dot, dy = sTop + (sH - wifiW) / 2 + wifiW - dot;
            XSetForeground(dpy, gc, cBg);
            XFillArc(dpy, target, gc, dx - 1, dy - 1, dot + 2, dot + 2, 0, 360 * 64);
            XSetForeground(dpy, gc, gSecurityTone == nigor_security::Tone::Bad ? cError : cWarn);
            XFillArc(dpy, target, gc, dx, dy, dot, dot, 0, 360 * 64);
        }
        rx -= wifiW + gBar.glyphGap;
    }
    // Seta da bandeja: um chevron para cima, do tamanho de meio ícone.
    gTrayBox = {0, 0};
    if (trayShown) {
        const int aw = wifiW / 2, cx = rx - aw / 2, cy = sMid;
        gTrayBox = {rx - aw - 4, aw + 8};
        XSetForeground(dpy, gc, cText);
        XSetLineAttributes(dpy, gc, 2, LineSolid, CapRound, JoinRound);
        XDrawLine(dpy, target, gc, cx - aw / 3, cy + aw / 6, cx, cy - aw / 6);
        XDrawLine(dpy, target, gc, cx, cy - aw / 6, cx + aw / 3, cy + aw / 6);
        XSetLineAttributes(dpy, gc, 0, LineSolid, CapButt, JoinMiter);
        rx -= aw + gBar.glyphGap;
    }
    if (!info.empty()) {
        const int tw = textW(info);
        XSetForeground(dpy, gc, cMuted);
        nigor_text::draw(dpy, target, gc, font, rx - tw, base, info);
        rx -= tw + gBar.glyphGap;
    }
    if (!host.empty()) {
        const int tw = textW(host);
        XSetForeground(dpy, gc, cMuted);
        nigor_text::draw(dpy, target, gc, font, rx - tw, base, host);
        rx -= tw + gBar.glyphGap;
    }
    // Activity Bar: a pílula do que está a tocar, à esquerda das leituras na cápsula de estado.
    gMediaBox = gMediaNextBox = gMediaPrevBox = {0, 0};
    if (mediaW) {
        using namespace nigor_appearance;
        const std::string& lab = mediaLabel;
        const int g = mediaG, ph = mediaPh, pw = mediaW, pxl = gCaps.statusX + statusPad;
        const int cover = gCover.ok() ? ph - 4 : 0;   // capa à esquerda, dentro da pílula
        const int lead = cover ? 2 + cover + s2 : s3;
        const int py = sTop + (sH - ph) / 2;
        {
            ember::rounded(dpy, target, gc, pxl, py, pw, ph, ph / 2, cRaised);
            XSetForeground(dpy, gc, cSheen);
            XDrawLine(dpy, target, gc, pxl + ph / 2, py, pxl + pw - ph / 2, py);
            if (cover) blitIcon(target, gCover, pxl + 2, py + 2, cover, cRaised, gCoverBlit);
            const int px0 = pxl + lead, gy = py + (ph - g) / 2;
            XSetForeground(dpy, gc, cMuted);   // anterior: barra e triângulo
            XFillRectangle(dpy, target, gc, px0, gy, std::max(2, g / 6), g);
            XPoint prv[] = {{short(px0 + g), short(gy)}, {short(px0 + g / 3), short(gy + g / 2)}, {short(px0 + g), short(gy + g)}};
            XFillPolygon(dpy, target, gc, prv, 3, Convex, CoordModeOrigin);
            const int gx = px0 + g + s2;
            XSetForeground(dpy, gc, cRibbonHi);
            if (gPlaying.status == "Playing") {   // a tocar: mostra pausa
                XFillRectangle(dpy, target, gc, gx + g / 6, gy, g / 4, g);
                XFillRectangle(dpy, target, gc, gx + g - g / 6 - g / 4, gy, g / 4, g);
            } else {
                XPoint tri[] = {{short(gx + g / 6), short(gy)}, {short(gx + g), short(gy + g / 2)}, {short(gx + g / 6), short(gy + g)}};
                XFillPolygon(dpy, target, gc, tri, 3, Convex, CoordModeOrigin);
            }
            const int tx = gx + g + s2, nx = pxl + pw - s3 - g;
            XSetForeground(dpy, gc, cText);
            nigor_text::draw(dpy, target, gc, font, tx, base, nigor_text::fit(dpy, font, lab, nx - s2 - tx));
            XSetForeground(dpy, gc, cMuted);   // seguinte: triângulo e barra
            XPoint nxt[] = {{short(nx), short(gy)}, {short(nx + g * 2 / 3), short(gy + g / 2)}, {short(nx), short(gy + g)}};
            XFillPolygon(dpy, target, gc, nxt, 3, Convex, CoordModeOrigin);
            XFillRectangle(dpy, target, gc, nx + g * 2 / 3, gy, std::max(2, g / 6), g);
            gMediaPrevBox = {pxl, gx - s2 / 2 - pxl};
            gMediaNextBox = {nx - s2, pxl + pw - (nx - s2)};
            gMediaBox = {gMediaPrevBox.x + gMediaPrevBox.w, gMediaNextBox.x - gMediaPrevBox.x - gMediaPrevBox.w};
        }
    }
    }
    applyCapsuleShape(m);
    if (dockExtra()) {
        XSetForeground(dpy, gc, 0);
        XFillRectangle(dpy, barWin, gc, 0, 0, width + (vertical ? dockExtra() : 0),
                       height + (vertical ? 0 : dockExtra()));
    }
    XCopyArea(dpy, target, barWin, gc, 0, 0, width, height,
              vertical ? dockOffset() : 0, vertical ? 0 : dockOffset());
    XFreePixmap(dpy, target);
    XFlush(dpy);
}

void updateBarGeometry();
bool activeIsFullscreen();

void setAutoHidden(bool hidden) {
    if (barHidden() == hidden) return;
    unsigned long value = hidden ? 1 : 0;
    XChangeProperty(dpy, RootWindow(dpy, scr), aHidden, XA_CARDINAL, 32,
                    PropModeReplace, reinterpret_cast<unsigned char*>(&value), 1);
    updateBarGeometry();
}

// Popups ancorados na barra (menu Iniciar, painel de som/rede) impedem o
// auto-hide. Duas fontes: o contrato _NIGOR_BAR_HOLD (menus que cooperam) e a
// classe X11 das janelas mapeadas (cobre o menu instalado, cujo fonte nao temos).
Atom aHold = None;
// Pedido externo de "mostra a barra" (tecla Windows com a barra escondida).
Atom aShowRequest = None;
bool holdWindowGone = false;
int holdProbeError(Display*, XErrorEvent* ev) {
    if (ev->error_code == BadWindow) holdWindowGone = true;
    return 0;
}

// O menu Iniciar aberto (seleção _NIGOR_MENU_S0 com dono; ver a máquina de estados
// em src/menu/menu.cpp). Um menu morto perde a seleção sozinho: nunca fica preso.
Atom aMenuSel = None, aMenuState = None;
bool menuOpen() { return aMenuSel != None && XGetSelectionOwner(dpy, aMenuSel) != None; }

bool popupHoldActive() {
    if (menuOpen()) return true;
    if (aHold == None) return false;
    Atom got; int fmt; unsigned long n = 0, after = 0; unsigned char* p = nullptr;
    Window holder = None;
    if (XGetWindowProperty(dpy, RootWindow(dpy, scr), aHold, 0, 1, False, XA_WINDOW,
                           &got, &fmt, &n, &after, &p) != Success) return false;
    if (p) {
        if (got == XA_WINDOW && fmt == 32 && n == 1) holder = *reinterpret_cast<Window*>(p);
        XFree(p);
    }
    if (holder == None) return false;
    XWindowAttributes attrs{};
    holdWindowGone = false;
    XErrorHandler prev = XSetErrorHandler(holdProbeError);
    const bool alive = XGetWindowAttributes(dpy, holder, &attrs) != 0;
    XSetErrorHandler(prev);
    if (!alive || holdWindowGone) {
        XDeleteProperty(dpy, RootWindow(dpy, scr), aHold);
        return false;
    }
    return attrs.map_state == IsViewable;
}

Window listWin = 0;   // lista de janelas agrupadas (aberta pelo botão de um grupo)
// Qualquer popup override-redirect visível encostado à barra (menu, som, rede,
// bandeja, relógio, bateria, CyberSafe...) conta como "rato na barra". Recuperado
// da execução 6 de 18/11, cujo fonte se perdeu: só o binário em ~/.local/bin o tinha.
bool popupWindowMapped() {
    if (listWin) return true;
    Window rr = None, pr = None, *children = nullptr;
    unsigned int count = 0;
    if (!XQueryTree(dpy, RootWindow(dpy, scr), &rr, &pr, &children, &count)) return false;
    bool found = false;
    const int barTop = barY + (barPos == "top" ? 0 : screenH - barH);
    for (unsigned int i = 0; i < count && !found; ++i) {
        const Window w = children[i];
        if (w == barWin || w == tipWin || w == nameTip) continue;   // as da própria barra
        XWindowAttributes attrs{};
        holdWindowGone = false;
        XErrorHandler prev = XSetErrorHandler(holdProbeError);
        const bool got = XGetWindowAttributes(dpy, w, &attrs) != 0;
        XSetErrorHandler(prev);
        // Uma janela solta (ou gerida pelo WM, como o painel de rede antigo) não
        // pode travar o auto-hide para sempre: só popups override-redirect.
        if (!got || holdWindowGone || attrs.map_state != IsViewable || !attrs.override_redirect) continue;
        // Os anéis invisíveis de redimensionamento do WM (InputOnly) de uma janela maximizada
        // passam uns px por baixo da barra: não são popups. Nem o é nada com mais de 3/4 da altura.
        if (attrs.c_class == InputOnly || attrs.height > screenH * 3 / 4) continue;
        const int left = attrs.x, right = attrs.x + attrs.width, top = attrs.y, bottom = attrs.y + attrs.height;
        if (right <= barX || left >= barX + screenW) continue;   // tem de se sobrepor à barra na horizontal
        found = barPos == "top" ? (top >= barTop + barH - 8 && top <= barTop + barH + 48)
                                : (bottom <= barTop + 8 && bottom >= barTop - 48);
    }
    if (children) XFree(children);
    return found;
}

void updateAutoHide() {
    if (probeMode) return;
    if (!autoHide) {
        autoHideAwayTiming = false;
        return;
    }
    Window rootReturn = None, childReturn = None;
    int rootX = 0, rootY = 0, windowX = 0, windowY = 0;
    unsigned int mask = 0;
    if (!XQueryPointer(dpy, RootWindow(dpy, scr), &rootReturn, &childReturn,
                       &rootX, &rootY, &windowX, &windowY, &mask)) return;
    rootX -= barX; rootY -= barY;
    const bool onMonitor = rootX >= 0 && rootX < screenW && rootY >= 0 && rootY < screenH;
    const int distance = barPos == "left" ? rootX : barPos == "right" ? screenW - 1 - rootX :
                         barPos == "top" ? rootY : screenH - 1 - rootY;
    if (std::chrono::steady_clock::now() < dockPreviewUntil && !activeIsFullscreen()) {
        autoHideAwayTiming = false;
        setAutoHidden(false);
        return;
    }
    const bool atBarEdge = onMonitor && distance < 1;
    const bool overVisibleBar = !barHidden() && onMonitor && distance < barH;
    // Num jogo em ecrã inteiro o rato encosta à borda a toda a hora: a barra não aparece.
    if ((atBarEdge || overVisibleBar) && !activeIsFullscreen()) {
        autoHideAwayTiming = false;
        setAutoHidden(false);
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (!autoHideAwayTiming) {
        autoHideAwayTiming = true;
        autoHideAwaySince = now;
    } else if (now - autoHideAwaySince >= std::chrono::milliseconds(150)) {
        const bool held = popupHoldActive() || popupWindowMapped();
        if (getenv("NIGOR_BAR_DEBUG_HOLD"))
            fprintf(stderr, "hold: %s\n", held ? "suppress" : "hide");
        if (held) return;
        setAutoHidden(true);
    }
}

// Ecrã desta barra. Sem --monitor é o principal; com --monitor X,Y é o ecrã
// secundário com essa origem. Uma barra secundária termina quando o ecrã dela
// desaparece ou passa a ser o principal (o nigor-display volta a lançá-la se preciso).
bool gSecondary = false;
int gMonX = 0, gMonY = 0;
void startSecurityPoller() {
    if (gSecurityPoller || gSecondary || !gSecurityIcon.ok()) return;
    gSecurityPoller = std::make_unique<cybersafe::AsyncPoller>(
        cybersafe::Client{}, std::chrono::seconds(60), [] { gSecurityFresh = true; });
    gSecurityPoller->start();
}
// Durante um jogo em ecrã inteiro a barra não consulta o CyberSafe (o cliente é um
// processo Node: picos de CPU a cada minuto). A consulta pendente acaba noutra thread.
bool gameCheckPending = false;   // um evento chegou dentro dos 250 ms: rever no batimento
bool activeIsFullscreen() {
    const Window w = activeWindow();
    if (!w) return false;
    Atom type = None; int fmt = 0; unsigned long n = 0, after = 0; unsigned char* p = nullptr;
    bool full = false;
    const Atom fs = XInternAtom(dpy, "_NET_WM_STATE_FULLSCREEN", False);
    if (XGetWindowProperty(dpy, w, XInternAtom(dpy, "_NET_WM_STATE", False), 0, 32, False, XA_ATOM, &type,
                           &fmt, &n, &after, &p) == Success && p && fmt == 32)
        for (unsigned long i = 0; i < n; ++i) full = full || reinterpret_cast<Atom*>(p)[i] == fs;
    if (p) XFree(p);
    return full;
}
void pauseSecurityForGames() {
    const bool game = activeIsFullscreen();
    if (game && gSecurityPoller) {
        std::thread([p = std::move(gSecurityPoller)]() mutable { p.reset(); }).detach();
    } else if (!game) {
        startSecurityPoller();
    }
}
// Lê o último estado quando a thread trouxe um novo; true se o ponto mudou.
bool readSecurityTone() {
    if (!gSecurityPoller || !gSecurityFresh.exchange(false)) return false;
    const auto snap = gSecurityPoller->latest();
    if (snap && snap->ok()) {
        std::vector<nigor_security::Notice> notices;
        for (const auto& a : gSecurityAlerts.fresh(*snap->value))
            if (auto n = nigor_security::notice(a)) notices.push_back(*n);
        // Com a janela do CyberSafe aberta é ela que avisa; o Centro, se aberto, funde-se no mesmo aviso.
        if (!notices.empty() && !nigor_security::appWindowOpen())
            for (const auto& n : notices) nigor_security::notify(n, nigor_security::centerBinary());
    }
    const nigor_security::Tone tone = snap ? nigor_security::tone(*snap) : nigor_security::Tone::Neutral;
    const bool off = snap && nigor_security::offline(*snap);
    if (tone == gSecurityTone && off == gSecurityOffline) return false;
    gSecurityTone = tone;
    gSecurityOffline = off;
    return true;
}
nigor_display::Rect barMonitor() {
    const auto main = nigor_display::primary(dpy);
    if (!gSecondary) return main;
    for (const auto& m : nigor_display::monitors(dpy))
        if (m.x == gMonX && m.y == gMonY && !nigor_display::same(m, main)) return m;
    // O ecrã já não existe: a barra sai e deixa de reservar espaço.
    XDeleteProperty(dpy, RootWindow(dpy, scr), aHidden);
    const std::string name = "_NIGOR_BAR_RECT_" + std::to_string(gMonX) + "_" + std::to_string(gMonY);
    XDeleteProperty(dpy, RootWindow(dpy, scr), XInternAtom(dpy, name.c_str(), False));
    XCloseDisplay(dpy);
    _exit(0);
}

void updateBarGeometry() {
    const auto monitor = barMonitor();
    barX=monitor.x; barY=monitor.y; screenW=monitor.w; screenH=monitor.h;
    rootH=nigor_display::rootRect(dpy).h;
    const bool vertical = verticalDock();
    const int x = barX + (barPos == "right" ? screenW - barH : 0);
    const int y = barY + (barPos == "bottom" ? screenH - barH : 0);
    bool hidden = probeMode ? false : barHidden();
    XWindowChanges wc{};
    wc.x = x - (vertical ? dockOffset() : 0);
    wc.y = hidden ? rootH : y - (vertical ? 0 : dockOffset());
    wc.width = vertical ? barH + dockExtra() : screenW;
    wc.height = vertical ? screenH : barH + dockExtra();
    XConfigureWindow(dpy, barWin, CWX | CWY | CWWidth | CWHeight, &wc);
    if (!hidden && !activeIsFullscreen()) XRaiseWindow(dpy, barWin);   // nunca por cima de um jogo
    unsigned long autoValue = autoHide ? 1 : 0;
    const Atom autoAtom = XInternAtom(dpy, "_NIGOR_BAR_AUTO_HIDE", False);
    Atom type; int format; unsigned long count, after; unsigned char* data=nullptr;
    const bool present = XGetWindowProperty(dpy, RootWindow(dpy,scr), autoAtom, 0, 1, False, XA_CARDINAL,
        &type,&format,&count,&after,&data)==Success && data && count;
    const bool changed = !present || *(unsigned long*)data != autoValue;
    if(data) XFree(data);
    if(!probeMode && changed) XChangeProperty(dpy,RootWindow(dpy,scr),autoAtom,XA_CARDINAL,32,
        PropModeReplace,reinterpret_cast<unsigned char*>(&autoValue),1);
    long strut[12] = {0};
    if (!probeMode) {
        if (!autoHide && !hidden && vertical) {
            const int rootWidth = nigor_display::rootRect(dpy).w;
            if (barPos == "left" && barX == 0) {
                strut[0] = barH;
                strut[4] = barY; strut[5] = barY + screenH - 1;
            } else if (barPos == "right" && barX + screenW == rootWidth) {
                strut[1] = barH;
                strut[6] = barY; strut[7] = barY + screenH - 1;
            }
        } else if (!autoHide && !hidden && barPos == "top" && barY == 0) {
            strut[2] = barH;
            strut[8] = barX; strut[9] = barX + screenW - 1;  // top_end_x
        } else if (!autoHide && !hidden && barPos == "bottom" && barY + screenH == rootH) {
            strut[3] = barH;
            strut[10] = barX; strut[11] = barX + screenW - 1;  // bottom_end_x
        }
        XChangeProperty(dpy, barWin, aStrutPartial, XA_CARDINAL, 32,
                        PropModeReplace, (unsigned char*)strut, 12);
        long simple[4] = {strut[0], strut[1], strut[2], strut[3]};
        XChangeProperty(dpy, barWin, aStrut, XA_CARDINAL, 32, PropModeReplace,
                        (unsigned char*)simple, 4);
    }
    if (!probeMode) {
        const std::string name = gSecondary ?
            "_NIGOR_BAR_RECT_" + std::to_string(gMonX) + "_" + std::to_string(gMonY) : "_NIGOR_BAR_RECT";
        long rect[5] = {x, hidden ? rootH : y, vertical ? barH : screenW, vertical ? screenH : barH,
                        barPos == "top" ? 1 : barPos == "left" ? 2 : barPos == "right" ? 3 : 0};
        XChangeProperty(dpy, RootWindow(dpy, scr), XInternAtom(dpy, name.c_str(), False), XA_CARDINAL, 32,
                        PropModeReplace, reinterpret_cast<unsigned char*>(rect), 5);
    }
    if (hidden || probeMode) {
        // Sem barra visível não há botão sob o rato: a pré-visualização sai do ecrã.
        updateTooltip(-2);
    }
    XFlush(dpy);
}

void restoreOrFocusWindow(Window w);

// Lista das janelas de um grupo, acima do botão. Enquanto está aberta agarra o
// ponteiro: um clique numa linha escolhe a janela, um clique fora fecha.
// listWin: declarada antes do popupWindowMapped
int listScroll = 0, listVisible = 0;
nigor_liquid::Glass listGlass;
std::vector<std::string> listLabels;
std::vector<nigor_dock::Act> listActions;
Cell listCell{};
std::vector<nigor_dock::DockItem> listHiddenItems;
void launchDockApp(const std::string& id, const std::vector<std::string>& files = {});
std::vector<Window> listWins;
int listHover = -1, listRowH = 0, listW = 0;
void closeGroupList() {
    if (!listWin) return;
    XUngrabPointer(dpy, CurrentTime);
    XUngrabKeyboard(dpy, CurrentTime);
    XDestroyWindow(dpy, listWin);
    listWin = 0;
    listWins.clear();
    listLabels.clear();
    listActions.clear();
    listScroll = listVisible = 0;
    listGlass = {};
    listHiddenItems.clear();
    listHover = -1;
}
void drawGroupList() {
    if (!listWin) return;
    const int pad = nigor_appearance::s3;
    const int h = listVisible * listRowH + 2 * nigor_appearance::s1;
    if (listGlass.ready()) {
        nigor_liquid::put(dpy, listWin, gc, listGlass, gSurf.visual, gSurf.depth);
    } else {
        XSetForeground(dpy, gc, cOutline);
        XFillRectangle(dpy, listWin, gc, 0, 0, listW, h);
        XSetForeground(dpy, gc, cRaised);
        XFillRectangle(dpy, listWin, gc, 1, 1, listW - 2, h - 2);
        XSetForeground(dpy, gc, cSheen);
        XDrawLine(dpy, listWin, gc, 1, 1, listW - 2, 1);
    }
    const Window act = activeWindow();
    for (int row = 0; row < listVisible; ++row) {
        const auto i = (size_t)(listScroll + row);
        const int y = nigor_appearance::s1 + row * listRowH;
        if ((int)i == listHover) {
            XSetForeground(dpy, gc, cOutline);
            XFillRectangle(dpy, listWin, gc, 2, y, listW - 4, listRowH);
        }
        if (i < listWins.size() && listWins[i] == act) {   // a fita marca a janela ativa
            XSetForeground(dpy, gc, cRibbon);
            XFillRectangle(dpy, listWin, gc, 2, y + 4, 3, listRowH - 8);
        }
        std::string title = listLabels[i];
        if (title.empty()) title = "Janela sem título";
        XSetForeground(dpy, gc, cText);
        nigor_text::draw(dpy, listWin, gc, font, pad,
                         nigor_text::baseline(y, listRowH, font),
                         nigor_text::fit(dpy, font, title, listW - 2 * pad));
    }
    XFlush(dpy);
}
void openDockList(const Cell& cell, bool context = false) {
    closeGroupList();
    updateTooltip(-2);
    listCell = cell;
    if (context) {
        DesktopEntry entry;
        const bool launchable = !cell.id.empty() && cell.id.ends_with(".desktop") && readDesktopId(cell.id, entry);
        listActions = nigor_dock::contextActions(dockPins.count(cell.id), cell.wins.size(), launchable);
        static const char* labels[] = {"Abrir", "Nova janela", "Mostrar todas as janelas",
            "Fixar na Dock", "Retirar da Dock", "Fechar janela", "Fechar todas as janelas"};
        for (const auto action : listActions) listLabels.emplace_back(labels[int(action)]);
    } else if (cell.id.empty() && cell.wins.empty()) {
        listHiddenItems = overflowItems;
        for (const auto& item : listHiddenItems) {
            DesktopEntry entry;
            if (item.id.ends_with(".desktop") && readDesktopId(item.id, entry)) listLabels.push_back(entry.name);
            else listLabels.push_back(item.wins.empty() ? item.id : windowName(item.wins.back()));
        }
    } else {
        listWins = cell.wins;
        for (const Window w : listWins) listLabels.push_back(windowName(w));
    }
    if (listLabels.empty()) return;
    listRowH = font.height() + 2 * nigor_appearance::s2;
    int widest = 0;
    for (const auto& label : listLabels) widest = std::max(widest, textW(label));
    listW = std::clamp(widest + 2 * nigor_appearance::s3, 180, 420);
    const int room = verticalDock() ? screenH - 12 : screenH - barH - 12;
    listVisible = std::clamp((room - 2 * nigor_appearance::s1) / listRowH, 1, (int)listLabels.size());
    const int h = listVisible * listRowH + 2 * nigor_appearance::s1;
    const auto [x, y] = dockPopup(cell.x + cell.w / 2, listW, h, dockExtra() + 4);
    if (context && gSurf.liquid) {
        auto background = nigor_liquid::screen(dpy, scr, x, y, listW, h);
        if (!background.px.empty()) {
            auto params = nigor_liquid::preset(nigor_liquid::Material::Control);
            params.radius = nigor_appearance::r2;
            nigor_liquid::build(listGlass, std::move(background), params,
                               nigor_appearance::tokens(nigor_appearance::light()), gSurf.argb);
            nigor_liquid::light(listGlass);
        }
    }
    XSetWindowAttributes attr{};
    attr.override_redirect = True;
    attr.event_mask = ExposureMask | ButtonPressMask | PointerMotionMask | KeyPressMask;
    listWin = nigor_glass::create(dpy, RootWindow(dpy, scr), x, y, listW, h, gSurf, attr,
                                  CWOverrideRedirect | CWEventMask);
    XStoreName(dpy, listWin, context ? "NigorOS Dock" : "NigorOS Janelas");
    XMapRaised(dpy, listWin);
    XGrabPointer(dpy, listWin, False, ButtonPressMask | PointerMotionMask, GrabModeAsync,
                 GrabModeAsync, None, None, CurrentTime);
    XGrabKeyboard(dpy, listWin, False, GrabModeAsync, GrabModeAsync, CurrentTime);
    drawGroupList();
}
// Trata um evento da lista; devolve true se o evento era dela.
bool groupListEvent(const XEvent& ev) {
    if (!listWin || ev.xany.window != listWin) return false;
    if (ev.type == Expose) drawGroupList();
    if (ev.type == KeyPress && XLookupKeysym(const_cast<XKeyEvent*>(&ev.xkey), 0) == XK_Escape)
        closeGroupList();
    if (ev.type != ButtonPress && ev.type != MotionNotify) return true;
    const int px = ev.type == ButtonPress ? ev.xbutton.x : ev.xmotion.x;
    const int py = ev.type == ButtonPress ? ev.xbutton.y : ev.xmotion.y;
    const int y = py - nigor_appearance::s1;
    const int row = px >= 0 && px < listW && y >= 0 ? y / listRowH : -1;
    const int picked = row >= 0 && row < listVisible ? listScroll + row : -1;
    if (ev.type == MotionNotify && picked != listHover) { listHover = picked; drawGroupList(); }
    if (ev.type == ButtonPress) {
        if (ev.xbutton.button == Button4 || ev.xbutton.button == Button5) {
            listScroll = std::clamp(listScroll + (ev.xbutton.button == Button4 ? -1 : 1),
                                    0, (int)listLabels.size() - listVisible);
            listHover = -1;
            drawGroupList();
            return true;
        }
        const auto cell = listCell;
        if (picked < 0) { closeGroupList(); return true; }
        if (!listHiddenItems.empty()) {
            const auto item = listHiddenItems[picked];
            closeGroupList();
            if (item.wins.empty()) launchDockApp(item.id);
            else if (item.wins.size() == 1) restoreOrFocusWindow(item.wins.back());
            else openDockList({cell.x, cell.w, item.wins.back(), item.wins, item.id, ""});
        } else if (!listActions.empty()) {
            using nigor_dock::Act;
            const auto action = listActions[picked];
            closeGroupList();
            if (action == Act::Open || action == Act::NewWindow) launchDockApp(cell.id);
            else if (action == Act::ShowAll) openDockList(cell);
            else if (action == Act::Pin || action == Act::Unpin) {
                loadPins();
                auto ids = pinnedIds;
                std::erase(ids, cell.id);
                if (action == Act::Pin) ids.push_back(cell.id);
                savePins(ids);
            } else {
                for (const Window win : cell.wins) {
                    XEvent message{};
                    message.xclient = {ClientMessage, 0, False, dpy, win,
                                       XInternAtom(dpy, "_NET_CLOSE_WINDOW", False), 32, {}};
                    message.xclient.data.l[1] = 2;
                    XSendEvent(dpy, RootWindow(dpy, scr), False,
                               SubstructureRedirectMask | SubstructureNotifyMask, &message);
                }
            }
        } else {
            const Window chosen = listWins[picked];
            closeGroupList();
            restoreOrFocusWindow(chosen);
        }
    }
    return true;
}

void restoreOrFocusWindow(Window w) {
    XEvent ev{};
    ev.xclient.type = ClientMessage;
    ev.xclient.display = dpy;
    ev.xclient.window = w;
    ev.xclient.message_type = aActive;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = 2;  // pager
    ev.xclient.data.l[1] = CurrentTime;
    XSendEvent(dpy, RootWindow(dpy, scr), False,
               SubstructureRedirectMask | SubstructureNotifyMask, &ev);
    XRaiseWindow(dpy, w);
    XFlush(dpy);
}

void placePin(const std::string& id, int pointer) {
    DesktopEntry entry;
    if (nigor_dock::parsePinned(id) != std::vector<std::string>{id} || !readDesktopId(id, entry)) return;
    loadPins();
    auto ids = pinnedIds;
    std::erase(ids, id);
    auto before = ids.end();
    for (const auto& cell : cells) {
        if (cell.id == id || pointer >= cell.x + cell.w / 2) continue;
        const auto it = std::find(ids.begin(), ids.end(), cell.id);
        if (it != ids.end()) { before = it; break; }
    }
    ids.insert(before, id);
    if (ids == pinnedIds) return;
    if (!savePins(ids)) {
        fprintf(stderr, "nigor-bar: não foi possível guardar a Dock\n");
        return;
    }
    dockPriorCentres.clear();
    for (const auto& cell : cells)
        if (!cell.id.empty()) dockPriorCentres.emplace(cell.id, cell.x + cell.w / 2);
    dockReorderStart = std::chrono::steady_clock::now();
}

void activateDockCell(const Cell& cell) {
    if (cell.id.empty()) { openDockList(cell); return; }
    if (cell.wins.empty()) { launchDockApp(cell.id); return; }
    const Window active = activeWindow();
    if (cell.win != active) { restoreOrFocusWindow(cell.win); return; }
    const auto action = cfg("dock", "active_click");
    if (action == "none") return;
    if (action == "cycle") {
        if (cell.wins.size() > 1) {
            const auto next = std::find(cell.wins.begin(), cell.wins.end(), active) + 1;
            restoreOrFocusWindow(next == cell.wins.end() ? cell.wins.front() : *next);
        }
    } else XIconifyWindow(dpy, cell.win, scr);
}

int cellAt(int axis) {
    int selected = -1, distance = INT_MAX;
    for (size_t i = 0; i < cells.size(); ++i) {
        const auto& cell = cells[i];
        if (axis < cell.x || axis >= cell.x + cell.w) continue;
        const int fromCentre = std::abs(axis - (cell.x + cell.w / 2));
        if (fromCentre < distance) { distance = fromCentre; selected = (int)i; }
    }
    return selected;
}

// A origem fornece os URI através da seleção depois de receber XdndDrop.
struct DockDrop {
    Window source = None;
    bool uriList = false, waiting = false;
    std::string id;
    std::chrono::steady_clock::time_point deadline;

    static Atom atom(const char* name) { return XInternAtom(dpy, name, False); }
    void reply(const char* kind, bool accepted) const {
        XEvent message{};
        message.xclient = {ClientMessage, 0, False, dpy, source, atom(kind), 32, {}};
        message.xclient.data.l[0] = (long)barWin;
        message.xclient.data.l[1] = accepted;
        message.xclient.data.l[std::strcmp(kind, "XdndFinished") == 0 ? 2 : 4] =
            accepted ? (long)atom("XdndActionCopy") : 0;
        XSendEvent(dpy, source, False, NoEventMask, &message);
    }

    bool event(const XEvent& event) {
        if (event.type != ClientMessage && event.type != SelectionNotify) return false;
        static const Atom uri = atom("text/uri-list");
        static const Atom property = atom("_NIGOR_DOCK_DROP");
        if (event.type == SelectionNotify && waiting && event.xselection.requestor == barWin &&
            event.xselection.selection == atom("XdndSelection")) {
            Atom type = None; int format; unsigned long count, remaining;
            unsigned char* data = nullptr;
            std::vector<std::string> files;
            if (event.xselection.property == property &&
                XGetWindowProperty(dpy, barWin, property, 0, 16384, True, uri, &type,
                                   &format, &count, &remaining, &data) == Success &&
                type == uri && format == 8 && !remaining && data) {
                DesktopEntry entry;
                if (readDesktopId(id, entry)) {
                    const std::string mimes = ";" + entry.mime + ";";
                    std::istringstream input(std::string((char*)data, count));
                    for (std::string line; std::getline(input, line);) {
                        line = nigor_appearance::trim(line);
                        if (line.empty() || line[0] == '#') continue;
                        gchar* host = nullptr;
                        gchar* path = g_filename_from_uri(line.c_str(), &host, nullptr);
                        bool accepted = false;
                        if (path && (!host || !strcmp(host, "localhost"))) {
                            GFile* file = g_file_new_for_path(path);
                            GFileInfo* info = g_file_query_info(file, G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE,
                                                              G_FILE_QUERY_INFO_NONE, nullptr, nullptr);
                            const gchar* mime = info ? g_file_info_get_content_type(info) : nullptr;
                            accepted = mime && mimes.find(std::string(";") + mime + ";") != std::string::npos;
                            if (accepted) files.emplace_back(path);
                            if (info) g_object_unref(info);
                            g_object_unref(file);
                        }
                        g_free(path);
                        g_free(host);
                        if (!accepted) { files.clear(); break; }
                    }
                }
            }
            if (data) XFree(data);
            XDeleteProperty(dpy, barWin, property);
            if (!files.empty()) launchDockApp(id, files);
            reply("XdndFinished", !files.empty());
            *this = {};
            return true;
        }
        if (event.type != ClientMessage || event.xclient.window != barWin || event.xclient.format != 32)
            return false;
        const auto& message = event.xclient;
        const Window sender = (Window)message.data.l[0];
        if (message.message_type == atom("XdndEnter")) {
            *this = {};
            if ((message.data.l[1] >> 24) < 3) return true;
            source = sender;
            if (message.data.l[1] & 1) {
                Atom type = None; int format; unsigned long n, remaining; unsigned char* data = nullptr;
                if (XGetWindowProperty(dpy, sender, atom("XdndTypeList"), 0, 256, False,
                    XA_ATOM, &type, &format, &n, &remaining, &data) == Success && type == XA_ATOM && format == 32 && data) {
                    const auto* atoms = reinterpret_cast<const Atom*>(data);
                    uriList = std::find(atoms, atoms + n, uri) != atoms + n;
                }
                if (data) XFree(data);
            } else {
                for (int i = 2; i < 5; ++i) uriList |= (Atom)message.data.l[i] == uri;
            }
        } else if (source && sender == source && message.message_type == atom("XdndPosition")) {
            const int rx = short(message.data.l[2] >> 16), ry = short(message.data.l[2] & 0xffff);
            Window child;
            int x, y;
            XTranslateCoordinates(dpy, RootWindow(dpy, scr), barWin, rx, ry, &x, &y, &child);
            const int index = cellAt(dockAxis(x, y));
            id.clear();
            DesktopEntry entry;
            if (uriList && index >= 0 && dockCross(x, y) >= 0 && dockCross(x, y) < barH &&
                cells[index].id.ends_with(".desktop") && readDesktopId(cells[index].id, entry) && !entry.mime.empty())
                id = cells[index].id;
            reply("XdndStatus", !id.empty());
        } else if (source && sender == source && message.message_type == atom("XdndDrop")) {
            if (id.empty()) { reply("XdndFinished", false); *this = {}; }
            else {
                waiting = true;
                deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
                XConvertSelection(dpy, atom("XdndSelection"), uri, property, barWin, (Time)message.data.l[2]);
            }
        } else if (source && sender == source && message.message_type == atom("XdndLeave")) {
            *this = {};
        } else return false;
        return true;
    }
};

void launchDockApp(const std::string& id, const std::vector<std::string>& files) {
    DesktopEntry entry;
    if (!readDesktopId(id, entry)) return;
    std::vector<std::string> args{"/usr/bin/gio", "launch", entry.path};
    args.insert(args.end(), files.begin(), files.end());
    nigor_security::spawnDetached(args);
    if (id != "nigor-trash.desktop") launching[id] = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    dirty = true;
}

void loadConfig() {
    std::string v;
    v = cfg("taskbar", "height");
    barH = v.empty() ? 30 : std::clamp(atoi(v.c_str()), 18, 160);
    v = cfg("dock", "position");
    if (v.empty()) v = cfg("taskbar", "position");
    barPos = v == "top" || v == "left" || v == "right" ? v : "bottom";
    const auto align = cfg("dock", "align");
    // A barra tradicional (referência) alinha ao início se o utilizador não escolher outra coisa.
    const bool traditionalStyle = cfg("dock", "style") == "traditional";
    dockAlign = align == "start" || (align.empty() && traditionalStyle) ? nigor_dock::Align::Start :
                align == "end" ? nigor_dock::Align::End : nigor_dock::Align::Center;
    v = cfg("dock", "icon_size");
    dockSizeExplicit = !v.empty();
    dockIconSize = v.empty() ? 40 : std::clamp(atoi(v.c_str()), 28, 64);
    loadPins();
    traditionalBar = cfg("dock", "style") == "traditional";
    dockGlassEnabled = cfg("dock", "glass") != "false";
    dockShadow = cfg("dock", "shadow") != "false";
    const auto integer = [](const char* key, int fallback, int low, int high) {
        const auto val = cfg("dock", key);
        return val.empty() ? fallback : std::clamp(atoi(val.c_str()), low, high);
    };
    dockWidth = integer("max_width", 90, 50, 100);
    dockPadding = integer("padding", 0, 0, 18);
    dockRadius = integer("radius", 0, 0, 48);
    dockOpacity = integer(traditionalBar ? "traditional_opacity" : "opacity", -1, 0, 100);
    dockBlur = integer(traditionalBar ? "traditional_blur" : "blur", -1, 0, 12);
    dockBackground = cfg("dock", "background");
    if (dockBackground.size() != 7 || dockBackground[0] != '#' ||
        !std::all_of(dockBackground.begin() + 1, dockBackground.end(), [](unsigned char ch) { return std::isxdigit(ch); }))
        dockBackground.clear();
    v = cfg("dock", "glass_intensity");
    dockGlassIntensity = v == "subtle" ? .65 : v == "strong" ? 1.35 : 1.0;
    dockMotion = nigor_appearance::motion();
    dockTooltips = cfg("dock", "tooltip") != "false";
    dockPreviews = cfg("dock", "previews") != "false";
    dockMagnify = cfg("dock", traditionalBar ? "traditional_magnify" : "magnify") != "false";
    dockNeighbours = dockMotion == nigor_appearance::Motion::Normal && cfg("dock", "magnify_neighbours") != "false";
    v = cfg("dock", traditionalBar ? "traditional_magnify_scale" : "magnify_scale");
    const double defaultScale = traditionalBar ? 1.07 : 1.16;
    const double preferredScale = v.empty() ? defaultScale : std::strtod(v.c_str(), nullptr);
    dockScale = std::isfinite(preferredScale) ?
                std::clamp(preferredScale, traditionalBar ? 1.04 : 1.10, traditionalBar ? 1.10 : 1.28) : defaultScale;
    if (dockMotion == nigor_appearance::Motion::Reduced) dockScale = std::min(1.08, dockScale);
    v = cfg("dock", "spacing");
    dockSpacing = v == "compact" ? -1 : v == "wide" ? 1 : 0;
    v = cfg("dock", "magnify_ms");
    dockMotionMs = nigor_appearance::motionMs(v.empty() ? 200 : std::clamp(atoi(v.c_str()), 100, 400), dockMotion);
    auto boolean = [&](const char* k, bool def) {
        std::string s = cfg("taskbar", k);
        if (s == "true") return true;
        if (s == "false") return false;
        return def;
    };
    showClock = boolean("show_clock", showClock);
    showSeconds = boolean("show_seconds", showSeconds);
    showCpu = boolean("show_cpu", showCpu);
    showRam = boolean("show_ram", showRam);
    showHost = boolean("show_hostname", showHost);
    autoHide = boolean("auto_hide", false);
}

nigor_text::Font loadFont() {
    std::string fs = cfg("appearance", "font_size");
    int px = fs.empty() ? 13 : atoi(fs.c_str());
    if (px < 10 || px > 20) px = 13;
    if (gSmallFont) nigor_text::close(dpy, gSmallFont);
    gSmallFont = nigor_text::open(dpy, std::max(9, px - 2));
    if (gBoldFont) nigor_text::close(dpy, gBoldFont);
    gBoldFont = nigor_text::open(dpy, px, true);
    return nigor_text::open(dpy, px);
}

void applyPalette() {
    const nigor_appearance::Tokens& t = nigor_appearance::tokens(nigor_appearance::light());
    const std::string accent = cfg("appearance", "accent_color");
    gTint = dockBackground.empty() || nigor_appearance::highContrast() ? t.bg : dockBackground;
    const auto tint = nigor_glass::rgb(gTint.c_str());
    if (nigor_glass::contrast(tint, nigor_glass::rgb(t.text)) < 4.5) gTint = t.bg;
    cBg = gSurf.argb ? gSurf.pixel(dpy, gTint.c_str(), gSurf.alpha) : hexColor(gTint.c_str(), BlackPixel(dpy, scr));
    cRaised = hexColor(t.raised, cBg);
    cOutline = hexColor(t.outline, WhitePixel(dpy, scr));
    cSheen = hexColor(t.sheen, cOutline);
    cText = hexColor(t.text, WhitePixel(dpy, scr));
    cMuted = hexColor(gSurf.dim.empty() ? t.textDim : gSurf.dim.c_str(), cText);
    cRibbonHi = hexColor(t.accent, cText);
    cRibbon = hexColor(accent.empty() ? t.accentFill : accent.c_str(),
                       hexColor(t.accentFill, cRibbonHi));
    cError = hexColor(t.error, cText);
    cWarn = hexColor(t.warn, cText);
}

nigor_glass::Surface barSurface() {
    // O Adaptive mede o papel de parede na faixa onde a barra assenta.
    const int h = std::max(barH, 32);
    auto surface = nigor_glass::surface(dpy, scr, barX, barY + (barPos == "top" ? 0 : screenH - h), screenW, h);
    if (!dockGlassEnabled || traditionalBar) {
        surface.animate = false;
        surface.blur = false;
        surface.alpha = 1.0;
        surface.dim.clear();
        if (!dockGlassEnabled) surface.liquid = false;
    }
    return surface;
}

void reloadBarConfig() {
    loadConfig();
    gLiquidStale = true;
    {
        const nigor_glass::Surface next = barSurface();
        if (next.argb != gSurf.argb) {
            // shortcut: o visual de uma janela X não muda depois de criada; trocar
            // entre vidro e sólido reinicia a barra com os mesmos argumentos.
            if (gArgv) execv(selfExecutable().c_str(), gArgv);
        } else {
            gSurf.alpha = next.alpha;
            gSurf.blur = next.blur;
            gSurf.dim = next.dim;
            gSurf.animate = next.animate;
            gSurf.liquid = next.liquid;
            if (next.argb && next.cmap != gSurf.cmap) XFreeColormap(dpy, next.cmap);
            if (!gSurf.liquid) { gLiquid = {}; gLiquidStatus = {}; }
            nigor_glass::mark(dpy, barWin, gSurf);
        }
    }
    applyPalette();
    loadSecurityIcon();
    startSecurityPoller();
    nigor_text::Font nextFont = loadFont();
    if (nextFont) {
        nigor_text::close(dpy, font);
        font = nextFont;
    }
    refreshBarLayout();
    barH = std::max({barH, gBar.minHeight, (dockSizeExplicit ? (dockIconSize + 10) * 9 / 7 + 1 : 0)});
    refreshBarLayout();
    updateBarGeometry();
    autoHideAwayTiming = false;
    if (!autoHide && !probeMode) setAutoHidden(false);
    updateAutoHide();
    dirty = true;
}

}  // namespace

// Colhe filhos terminados (fork+execl fire-and-forget): sem isto cada
// lançamento de menu/som/rede deixa um zombie até ao fim da sessão.
// --selftest: lógica pura (sem X, sem sessão gráfica). Dá uma base reprodutível
// ao QA e à auditoria, incluindo as fixtures reais de /usr/share.
int runSelfTest() {
    int checks = 0, failures = 0;
    auto check = [&](bool ok, const char* name) {
        ++checks;
        if (!ok) ++failures;
        printf("%s  %s\n", ok ? "OK  " : "FAIL", name);
    };
    check(xpmColor("None") == 0x00000000u, "XPM: None -> transparente");
    check(xpmColor("#f00") == 0xffff0000u, "XPM: hex de 3 digitos");
    check(xpmColor("#FF0000") == 0xffff0000u, "XPM: hex de 6 digitos");
    check(xpmColor("#ff") == 0xff000000u, "XPM: hex invalido -> opaco");
    const std::string xpm =
        "/* XPM */\nstatic char * t[] = {\n\"3 2 3 1\",\n\".\tc None\",\n\"+\tc #FF0000\",\n"
        "\"#\tc #00FF00\",\n\"+.+\",\n\"##.\"};\n";
    Image img;
    const bool haveXpm = xpmDecode(xpm, img) && img.ok();
    check(haveXpm && img.w == 3 && img.h == 2, "XPM: dimensoes 3x2");
    check(haveXpm && img.px[0] == 0xffff0000u && img.px[1] == 0x00000000u &&
              img.px[2] == 0xffff0000u,
          "XPM: cores e transparencia da primeira linha");
    check(haveXpm && img.px[4] == 0xff00ff00u && img.px[5] == 0x00000000u,
          "XPM: segunda linha");
    Image cut;
    check(!xpmDecode("2 2 1 1\n\".\tc #000000\"\n\".\"\n", cut),
          "XPM: linhas em falta sao rejeitadas");

    // PNG sintetico (4x4 RGBA, filtro 0) para exercitar o caminho completo.
    auto pngFixture = [](std::vector<unsigned char>& out, bool badDepth) {
        auto appendChunk = [&](const char* type, const std::vector<unsigned char>& data) {
            const uint32_t len = (uint32_t)data.size();
            for (int i = 3; i >= 0; --i) out.push_back((unsigned char)((len >> (8 * i)) & 0xff));
            const size_t start = out.size();
            out.insert(out.end(), type, type + 4);
            out.insert(out.end(), data.begin(), data.end());
            uLong crc = crc32(0L, Z_NULL, 0);
            crc = crc32(crc, &out[start], (uInt)(4 + data.size()));
            for (int i = 3; i >= 0; --i) out.push_back((unsigned char)((crc >> (8 * i)) & 0xff));
        };
        const unsigned char sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
        out.assign(sig, sig + 8);
        std::vector<unsigned char> ihdr = {0, 0, 0, 4, 0, 0, 0, 4, 8, 6, 0, 0, 0};
        if (badDepth) ihdr[8] = 7;   // profundidade invalida para RGBA
        appendChunk("IHDR", ihdr);
        std::vector<unsigned char> raw;
        for (int y = 0; y < 4; ++y) {
            raw.push_back(0);
            for (int x = 0; x < 4; ++x) {
                raw.push_back(0xff);
                raw.push_back((unsigned char)(x * 60));
                raw.push_back((unsigned char)(y * 60));
                raw.push_back(0x80);
            }
        }
        uLongf bound = compressBound((uLong)raw.size());
        std::vector<unsigned char> packed(bound);
        if (compress(packed.data(), &bound, raw.data(), (uLong)raw.size()) == Z_OK) {
            packed.resize(bound);
            appendChunk("IDAT", packed);
        }
        appendChunk("IEND", std::vector<unsigned char>());
    };
    std::vector<unsigned char> png;
    pngFixture(png, false);
    Image decoded;
    check(pngDecode(png, decoded) && decoded.w == 4 && decoded.h == 4,
          "PNG: 4x4 RGBA descodificado");
    check(decoded.ok() && (decoded.px[0] >> 24) == 0x80u, "PNG: alfa preservado");
    check(decoded.px[0] == 0x80ff0000u, "PNG: cor do primeiro pixel");
    std::vector<unsigned char> badDepth;
    pngFixture(badDepth, true);
    check(!pngDecode(badDepth, decoded), "PNG: profundidade invalida e rejeitada");
    std::vector<unsigned char> badCrc = png;
    badCrc[badCrc.size() / 2] ^= 0xff;
    check(!pngDecode(badCrc, decoded), "PNG: corrupcao no meio do ficheiro e rejeitada");
    std::vector<unsigned char> clipped = png;
    clipped.resize(clipped.size() / 2);
    check(!pngDecode(clipped, decoded), "PNG: ficheiro truncado e rejeitado");
    check(!pngDecode(std::vector<unsigned char>{1, 2, 3}, decoded), "PNG: assinatura invalida");

    // Fixtures reais do sistema (só correm quando existem).
    for (const char* path : {"/usr/share/icons/hicolor/48x48/apps/chromium.png",
                             "/usr/share/pixmaps/xterm-color_48x48.xpm"}) {
        if (!fileExists(path)) continue;
        Image real;
        check(loadImageFile(path, real) && real.ok() && real.w >= 16 && real.h >= 16,
              path);
        const Image box = fitToBox(real, 18);
        check(box.ok() && box.w <= 18 && box.h <= 18 && box.w >= 1 && box.h >= 1,
              "escala para a caixa mantem a proporcao");
    }
    // Com os ícones Red Velvet instalados, o xterm passa a usar o Terminal Red Velvet.
    const std::string xtermIcon = nigor_icon::redVelvetIconFile("nigor-terminal", 32).empty()
                                      ? "xterm-color_48x48" : "nigor-terminal";
    DesktopEntry entry;
    check(readDesktopEntry("/usr/share/applications/xterm.desktop", entry) &&
              entry.icon == xtermIcon,
          ".desktop: Icon= do xterm (ou o Terminal Red Velvet, se instalado)");
    ClassHint hint;
    hint.cls = "XTerm";
    hint.instance = "xterm";
    AppInfo info;
    check(appInfoForClass(hint, info) && info.icon == xtermIcon,
          "WM_CLASS -> .desktop -> Icon=");
    ClassHint unknown;
    unknown.cls = "NaoExisteDeCerteza";
    unknown.instance = "naoexiste";
    check(!appInfoForClass(unknown, info), "classe desconhecida -> sem .desktop");
    check(iconFileForName("xterm-color_48x48", 18) ==
              "/usr/share/pixmaps/xterm-color_48x48.xpm",
          "Icon= -> /usr/share/pixmaps (XPM)");
    const std::string chromium = iconFileForName("chromium", 18);
    check(chromium.rfind("/usr/share/icons/hicolor/", 0) == 0,
          "Icon=chromium -> hicolor (PNG)");
    check(iconFileForName("nao-existe-de-certeza", 18).empty(),
          "icone inexistente -> substituto");
    // ---- NETWORK-005: ícone de rede derivado do snapshot (puro, sem X) ----
    using nigor_net_view::NetState;
    using nigor_net_view::PanelModel;
    using nigor_network_icon::State;
    auto rowOf = [](const std::string& title, bool inUse, int bars) {
        nigor_net_view::Row row;
        row.key = "dev:" + title; row.title = title; row.inUse = inUse; row.bars = bars;
        return row;
    };
    auto modelWith = [](NetState state, const std::vector<nigor_net_view::Row>& wifi,
                       const std::vector<nigor_net_view::Row>& ethernet) {
        PanelModel model;
        model.hasSnapshot = true;
        model.state = state;
        model.wifi.rows = wifi;
        model.ethernet.rows = ethernet;
        return model;
    };
    check(nigor_network_icon::sizeForHeight(30) == 16, "rede: barra de 30 px usa glifo de 16 px");
    check(nigor_network_icon::sizeForHeight(44) == 32, "rede: barra alta usa glifo de 32 px");
    {
        bool allRasters = true;
        for (unsigned s = 0; s <= static_cast<unsigned>(State::Failed); ++s)
            for (int size : {16, 20, 24, 32}) {
                const auto raster = nigor_network_icon::raster(static_cast<State>(s), size);
                if (raster.size != size || raster.pixels == nullptr) allRasters = false;
            }
        check(allRasters, "rede: 9 estados x 4 tamanhos com raster embutido");
    }
    check(nigor_network_icon::state(false, nigor_network_icon::Transport::Wired, 0,
                                    nigor_network_icon::Phase::Stable) == State::Absent,
          "rede: sem serviço nunca afirma ligação");
    check(nigor_net_view::deriveIcon(modelWith(NetState::Connected, {}, {rowOf("enp0s3", true, 0)}))
              == State::Ethernet, "rede: cabo confirmado -> ethernet");
    check(nigor_net_view::deriveIcon(modelWith(NetState::Connected, {rowOf("Casa", true, 3)}, {}))
              == State::Wifi3, "rede: wi-fi forte -> wifi-3");
    check(nigor_net_view::deriveIcon(modelWith(NetState::Connected, {rowOf("Casa", true, 1)}, {}))
              == State::Wifi1, "rede: wi-fi fraco -> wifi-1");
    check(nigor_net_view::deriveIcon(modelWith(NetState::Limited, {rowOf("Hotel", true, 2)}, {}))
              == State::Limited, "rede: LIMITED tem glifo próprio (AMEND-1)");
    check(nigor_net_view::deriveIcon(modelWith(NetState::Connecting, {}, {}))
              == State::Connecting, "rede: operação em curso -> connecting");
    check(nigor_net_view::deriveIcon(modelWith(NetState::Failed, {}, {}))
              == State::Failed, "rede: erro tipificado -> error");
    {
        PanelModel none;   // sem snapshot: UNKNOWN, nunca "ligado"
        check(nigor_net_view::deriveIcon(none) == State::Absent,
              "rede: sem snapshot -> none (UNKNOWN, AMEND-2)");
        none.state = NetState::ServiceUnavailable;
        check(nigor_net_view::deriveIcon(none) == State::Absent,
              "rede: NetworkManager em baixo -> none, não bloqueia");
    }
    check(nigor_net_bar::Client{}.icon() == State::Absent,
          "rede: cliente da barra arranca em none sem NM/D-Bus");
    {
        const HitBox old{ -14, 22 };   // área clicável anterior, relativa a rx
        const int rx = 0, wifiW = 16;
        const HitBox nv{rx + 1 - wifiW, wifiW + 8};
        check(nv.x <= old.x && nv.x + nv.w >= old.x + old.w,
              "rede: nova área clicável contém a antiga");
    }
    {
        const auto g = groupByApp({"xterm", "chromium", "xterm", "", "", "xterm"});
        check(g.size() == 4 && g[0] == std::vector<size_t>{0, 2, 5} && g[1] == std::vector<size_t>{1},
              "agrupar: a mesma aplicação partilha um botão, pela ordem de chegada");
        check(g[2] == std::vector<size_t>{3} && g[3] == std::vector<size_t>{4},
              "agrupar: janelas sem classe ficam cada uma no seu botão");
        check(groupByApp({}).empty(), "agrupar: sem janelas, sem botões");
    }
    {   // pré-visualização: cartões lado a lado, centrados na largura, encolhem para caber
        const PreviewGeom one = previewGeometry({16.0 / 9}, 120, 24, 8, 8, 1000);
        check(one.cards.size() == 1 && one.cards[0].first == 8 && one.w == one.cards[0].second + 16 &&
              one.thumbH == 120, "um cartão com as margens do painel");
        const PreviewGeom many = previewGeometry(std::vector<double>(8, 16.0 / 9), 150, 24, 8, 8, 900);
        check(many.w <= 900 && many.thumbH < 150, "muitos cartões encolhem até caber no ecrã");
        bool ordered = true;
        for (size_t i = 1; i < many.cards.size(); ++i)
            ordered = ordered && many.cards[i].first >= many.cards[i - 1].first + many.cards[i - 1].second;
        check(ordered, "os cartões não se sobrepõem");
        const PreviewGeom tall = previewGeometry({0.2, 9.0}, 100, 24, 8, 8, 2000);
        check(tall.cards[0].second == 80 + 2 * nigor_appearance::s2 && tall.cards[1].second == 200 + 2 * nigor_appearance::s2,
              "janelas muito estreitas ou largas ficam com miniaturas razoáveis");
    }
    {
        const Battery none = parseBattery("", "Discharging");
        const Battery low = parseBattery("9\n", "Discharging"), plug = parseBattery("100", "Not charging");
        check(!none.present && low.present && low.pct == 9 && !low.charging, "bateria: leitura e descarga");
        const Battery full = parseBattery("101", "Full");
        check(!plug.charging && !plug.discharging && parseBattery("50", "Charging").charging &&
              full.pct == 100 && !full.charging && !full.discharging,
              "bateria: carregamento, bateria cheia e pausa do carregador têm estados distintos");
        int announced = 100;
        check(batteryAlert(parseBattery("11", "Discharging"), announced) == 0, "bateria: 11 % sem aviso");
        check(batteryAlert(parseBattery("10", "Discharging"), announced) == 10, "bateria: aviso aos 10 %");
        check(batteryAlert(parseBattery("9", "Discharging"), announced) == 0, "bateria: 10 % avisa só uma vez");
        check(batteryAlert(parseBattery("5", "Discharging"), announced) == 5 &&
              batteryAlert(parseBattery("4", "Discharging"), announced) == 0, "bateria: aviso aos 5 %, uma vez");
        check(batteryAlert(parseBattery("4", "Charging"), announced) == 0 &&
              batteryAlert(parseBattery("8", "Discharging"), announced) == 10, "bateria: carregar rearma os avisos");
        int fresh = 100;
        check(batteryAlert(parseBattery("3", "Discharging"), fresh) == 5, "bateria: abaixo de 5 % avisa o 5 %");
    }
    {   // Bateria só em portáteis (recuperado de 18/11): torres não mostram BAT* de UPS
        setenv("NIGOR_CHASSIS_TYPE", "3", 1);
        const bool tower3 = desktopChassis();
        setenv("NIGOR_CHASSIS_TYPE", "7", 1);
        const bool tower7 = desktopChassis();
        setenv("NIGOR_CHASSIS_TYPE", "10", 1);
        const bool laptop = !desktopChassis();
        unsetenv("NIGOR_CHASSIS_TYPE");
        check(tower3 && tower7 && laptop, "bateria: chassis 3 e 7 = secretária, 10 = portátil");
    }
    {   // Liquid Glass (liquid.h): física do rebordo, geometria e legibilidade
        namespace L = nigor_liquid;
        const L::Params p;
        bool range = true;
        double lo = 1, hi = 0;
        for (int i = 0; i < 4000; ++i) {
            const double v = L::noise(i * 0.137, i * 0.091, 1);
            range = range && v >= 0 && v <= 1;
            lo = std::min(lo, v); hi = std::max(hi, v);
        }
        check(range && lo < 0.3 && hi > 0.7 && L::noise(3.3, 4.4, 1) == L::noise(3.3, 4.4, 1) &&
                  L::noise(3.3, 4.4, 1) != L::noise(3.3, 4.4, 7),
              "liquid: ruído em [0,1], com amplitude, repetível, canais R e B diferentes");
        L::Image stripes{80, 40, std::vector<uint32_t>(3200)};
        for (int i = 0; i < 3200; ++i) stripes.px[(size_t)i] = (i % 80) / 8 % 2 ? 0xFFFFFFu : 0u;
        const L::Image moved = L::displace(stripes, p);
        int changed = 0;
        for (size_t i = 0; i < moved.px.size(); ++i) changed += moved.px[i] != stripes.px[i];
        check(changed > 400, "liquid: o deslocamento (scale 70) mexe o fundo");
        L::Image still{80, 40, std::vector<uint32_t>(3200, 0x336699u)};
        check(L::displace(still, p).px == still.px, "liquid: fundo liso continua liso depois de deslocado");
        check(L::rimLight(0, 0, 1, true) > L::rimLight(5, 0, 1, true) && L::rimLight(5, 0, 1, true) > L::rimLight(9.5, 0, 1, true),
              "liquid: o rebordo acende junto à aresta e apaga-se para dentro");
        check(L::rimLight(0, 0.7071, 0.7071, true) > L::rimLight(0, -0.7071, -0.7071, true),
              "liquid (escuro): baixo-direita mais acesa que cima-esquerda, como no botão");
        check(L::blurRadius(4) > L::blurRadius(2) && L::blurRadius(0) == 0, "liquid: σ 4 desfoca mais que σ 2");
        double gx, gy;
        check(L::sdf(50, 30, 100, 60, 10, gx, gy) < 0 && L::sdf(0.5, 0.5, 100, 60, 10, gx, gy) > 0,
              "liquid: centro dentro, canto arredondado fora");
        L::sdf(99, 30, 100, 60, 10, gx, gy);
        check(gx == 1 && gy == 0, "liquid: na aresta direita a normal aponta para fora (+x)");
        L::Image flat{40, 30, std::vector<uint32_t>(1200, 0x336699u)};
        L::boxBlur(flat, 6);
        check(std::all_of(flat.px.begin(), flat.px.end(), [](uint32_t v) { return v == 0x336699u; }),
              "liquid: o desfoque não muda uma imagem lisa");
        // Fundo meio branco meio preto: o texto continua legível em todo o vidro.
        const auto& tk = nigor_appearance::tokens(false);
        L::Image half{120, 80, std::vector<uint32_t>(9600)};
        for (int i = 0; i < 9600; ++i) half.px[(size_t)i] = (i % 120) < 60 ? 0xFFFFFFu : 0x000000u;
        L::Glass g;
        L::build(g, half, p, tk, false);
        double worst = 99;
        for (int y = (int)p.bezel; y < g.h - (int)p.bezel; ++y)
            for (int x = (int)p.bezel; x < g.w - (int)p.bezel; ++x)
                worst = std::min(worst, nigor_glass::contrast(nigor_glass::rgb(tk.text), L::rgbOf(g.pixel(x, y))));
        printf("      liquid: alfa %.2f, pior contraste do texto %.2f\n", g.alpha, worst);
        check(worst >= 4.5, "liquid: texto >= 4.5:1 sobre o vidro medido (fundo branco e preto)");
        L::Glass a;
        L::build(a, half, p, tk, true);
        check((a.pixel(0, 0) >> 24) < 80 && (a.pixel(0, 0) & 0xFFFFFFu) == 0 && (a.pixel(60, 40) >> 24) == 255,
              "liquid ARGB: canto só com a sombra exterior (preto translúcido), centro opaco");
        using M = L::Material;
        check(L::preset(M::Clear).alphaFloor < L::preset(M::Regular).alphaFloor &&
                  L::preset(M::Regular).alphaFloor < L::preset(M::Thick).alphaFloor,
              "materiais: Clear mais fino que Regular, Regular mais fino que Thick");
        bool legivel = true;
        for (M m : {M::Clear, M::Regular, M::Thick, M::Control, M::Notification, M::Dock, M::Spotlight}) {
            L::Glass mg;
            L::build(mg, half, L::preset(m), tk, false);
            for (int y = 24; y < mg.h - 24; y += 4)
                for (int x = 24; x < mg.w - 24; x += 4)
                    legivel = legivel && nigor_glass::contrast(nigor_glass::rgb(tk.text), L::rgbOf(mg.pixel(x, y))) >= 4.5;
        }
        check(legivel, "materiais: os seis (com o Dock da barra) mantêm o texto >= 4.5:1 sobre branco e preto");
        {   // Spotlight: mola, gota e feixe
            check(std::abs(L::cubicBezier(0, .2, .8, .2, 1)) < 1e-9 && std::abs(L::cubicBezier(1, .2, .8, .2, 1) - 1) < 1e-9 &&
                      L::cubicBezier(0.3, .2, .8, .2, 1) > 0.6,
                  "spotlight: curva cubic-bezier(.2,.8,.2,1) do original (arranca depressa, assenta devagar)");
            double qx = 0, qy = 0, ex = 0, ey = 0;
            L::squash(0, qx, qy); L::squash(1, ex, ey);
            double mx = 0, my = 0;
            for (double t = 0; t <= 1; t += 0.01) { double a2, b2; L::squash(t, a2, b2); mx = std::max(mx, a2); my = std::max(my, b2); }
            check(qx == 1 && qy == 1 && ex == 1 && ey == 1 && mx > 1.07 && mx <= 1.08 + 1e-9 && my > 1.05,
                  "spotlight: achatar 1.08×0.82 -> 0.97×1.06 -> 1×1, como no original");
            L::Slide sl;
            sl.go(100, 40, false);
            sl.go(300, 50, true);
            int frames = 0;
            while (sl.step(0.016) && frames < 200) ++frames;
            check(sl.x() == 300 && sl.w() == 50 && frames >= 30 && frames <= 34, "spotlight: a gota leva ~520 ms (32 quadros) e assenta no sítio");
            L::Light lt;
            lt.target(0, 22, 0);
            lt.target(200, 10, 1);
            int lf = 0;
            while (lt.step(0.016, false) && lf < 200) ++lf;
            check(lt.x == 200 && lt.power == 1 && lf > 10 && lf < 60, "spotlight: a luz desliza para o ponteiro (suavização de 70 ms)");
            L::Image dark{200, 44, std::vector<uint32_t>(8800, 0x202020u)};
            for (int i = 0; i < 8800; i += 7) dark.px[(size_t)i] = 0xFFFFFFu;
            L::Glass sg;
            L::build(sg, dark, L::preset(M::Dock), tk, true);
            const uint32_t before = sg.pixel(50, 22);
            L::drop(sg, 30, 6, 40, 32, L::Spotlight{});
            check(sg.pixel(50, 22) != before && sg.pixel(150, 22) == sg.base[(size_t)22 * 200 + 150],
                  "spotlight: a gota muda o vidro onde está e só aí");
            L::restore(sg);
            check(sg.out == sg.base, "spotlight: restore repõe o vidro sem gota");
            L::Light at;
            at.target(180, 22, 1);
            at.power = 1;   // já chegou (no código a força sobe com a animação)
            L::beam(sg, at, L::Spotlight{});
            const auto lum = [&](uint32_t v) { return nigor_glass::luminance(L::rgbOf(v & 0xFFFFFFu)); };
            check(lum(sg.pixel(180, 22)) > lum(sg.base[(size_t)22 * 200 + 180]) && sg.pixel(5, 22) == sg.base[(size_t)22 * 200 + 5],
                  "spotlight: o feixe acende junto ao ponteiro e não chega longe");
        }
        {   // Cartões de vidro (rede e som): tingem o vidro só dentro do cartão, com cantos
            L::Image flat{60, 40, std::vector<uint32_t>(2400, 0x808080u)};
            L::Glass cg;
            L::build(cg, flat, L::preset(M::Regular), tk, false);
            const std::vector<uint32_t> before = cg.out;
            const L::Box bx = L::tintCard(cg, 10, 10, 30, 20, 6, {1, 0, 0}, 0.5);
            const auto at = [&](int x, int y) { return cg.out[(size_t)y * 60 + x]; };
            check(bx.x0 == 10 && bx.y1 == 30 && ((at(25, 20) >> 16) & 255) > ((before[(size_t)20 * 60 + 25] >> 16) & 255) &&
                      at(5, 5) == before[(size_t)5 * 60 + 5] && at(10, 10) == before[(size_t)10 * 60 + 10],
                  "cartão de vidro: tinge por dentro, fora e no canto arredondado fica o vidro");
            check(L::cardAlpha(1) > 0 && L::cardAlpha(6) > L::cardAlpha(1) && L::cardAlpha(3) < 0,
                  "cartão de vidro: só cartões, cursor e sombras ficam translúcidos; o acento fica sólido");
        }
        {   // Lente à Apple: refração só no bisel, mais forte na aresta, zero no meio; Dock fica no ruído
            const double b0 = L::lensShift(0, 20, 22, 1.5), bm = L::lensShift(10, 20, 22, 1.5), be = L::lensShift(20, 20, 22, 1.5);
            check(b0 > bm && bm > 0 && be == 0, "lente: o bisel desvia mais na aresta e nada a partir do fim do bisel");
            L::Image st{200, 80, std::vector<uint32_t>(16000)};
            for (int i = 0; i < 16000; ++i) st.px[(size_t)i] = (i % 200) / 10 % 2 ? 0x8A1030u : 0x103A6Au;   // riscas escuras: o texto lê-se sem escurecer
            L::Glass lg;
            L::build(lg, st, L::preset(M::Regular), tk, false);
            L::Image wide{1000, 640, std::vector<uint32_t>(640000, 0x203040u)};
            L::Glass wg2;
            L::build(wg2, wide, L::preset(M::Regular), tk, false);
            check(lg.p.lens && std::abs(lg.p.bezel - 0.21 * 80) < 1e-6 && wg2.p.bezel == 22 && !L::preset(M::Dock).lens,
                  "lente: bisel de 21 % do lado mais curto, entre 10 e 22 px; o GlassDock continua no ruído");
            // No meio, o vidro é limpo: as riscas continuam a ver-se (contraste alto entre colunas).
            const uint32_t pa = lg.pixel(115, 40), pb = lg.pixel(105, 40);   // uma risca vermelha e uma azul
            check(((pa >> 16) & 255) > ((pb >> 16) & 255) + 40 && (pb & 255) > (pa & 255) + 40 && lg.alpha < 0.45,
                  "lente: no centro as cores de trás veem-se nítidas (vidro limpo, tom baixo)");
        }
        {   // Superfície Spotlight: o mapa de refração medido (40, 77, 104, 121, 128) e os contornos
            const int band = 10;
            const int m0 = (int)std::lround(128 - L::spotOffset(0, band) * 255), m5 = (int)std::lround(128 - L::spotOffset(5, band) * 255);
            check(m0 == 40 && m5 == 106 && L::spotOffset(10, band) == 0 && L::spotOffset(20, band) == 0,
                  "spotlight: mapa 128-88·(1-d/10)² (40 na aresta, neutro a partir de 10 px)");
            check(L::spotRim(0.2, 0, -1, 0) > L::spotRim(0.2, 0, 1, 30) && L::spotRim(0.2, -1, 0, 20) > L::spotRim(0.2, 1, 0, 20) &&
                      L::spotRim(5, 0, 1, 30) == 0,
                  "spotlight: contorno de cima/esquerda (.7) mais forte que baixo/direita (.36); nada no interior");
            L::Image col{120, 52, std::vector<uint32_t>(6240, 0x3366CCu)};
            for (int y = 0; y < 52; ++y) col.px[(size_t)y * 120] = 0xFF0000u;   // uma coluna vermelha na aresta
            const L::Image rf = L::spotRefract(col, 0, 26, band);
            check(rf.px[(size_t)26 * 120 + 60] == 0x3366CCu && rf.px[(size_t)26 * 120 + 2] == 0xFF0000u && col.px[(size_t)26 * 120 + 2] == 0x3366CCu,
                  "spotlight: o centro não distorce; o rebordo lê para fora (com franja de cor)");
        }
        {   // Janelas de aplicação: o vidro só se refaz 150 ms depois de a janela parar
            L::WindowGlass wg;
            const bool idle = wg.wait() == -1;
            wg.moved();
            const int first = wg.wait();
            check(idle && first > 100 && first <= 150 && !wg.due(nullptr, None),
                  "vidro das janelas: nada pendente parado; depois de mover espera ~150 ms antes de refazer");
        }
        check(L::rimLight(0.5, 0, -1, true, true) > 0.4 && L::rimLight(3.5, 0, -1, true, true) == 0,
              "dock: fio branco de 2 px em cima, nada a 3,5 px da aresta");
        {   // Dock à largura da barra: desloca, e em ondas largas (linhas vizinhas quase iguais)
            const L::Params dp = L::preset(M::Dock);
            const int W = 1920, H = 40;
            L::Image stripes{W, H, std::vector<uint32_t>((size_t)W * H)};
            for (int i = 0; i < W * H; ++i) stripes.px[(size_t)i] = (i % W) / 16 % 2 ? 0xFFFFFFu : 0u;
            const L::Image dm = L::displace(stripes, dp);
            int moved = 0, sameRow = 0;
            for (int x = 0; x < W; ++x) {
                moved += dm.px[(size_t)20 * W + x] != stripes.px[(size_t)20 * W + x];
                sameRow += dm.px[(size_t)20 * W + x] == dm.px[(size_t)21 * W + x];
            }
            check(moved > W / 10 && sameRow > W * 9 / 10, "dock: o fundo desloca-se em ondas largas (linhas vizinhas quase iguais)");
        }
        L::light(g);
        const auto lum = [&](int x, int y) { return nigor_glass::luminance(L::rgbOf(g.pixel(x, y))); };
        check(lum(30, 0) > lum(30, 20), "liquid: o fio do rebordo é mais claro que o interior");
    }
    {   // Activity Bar: que leitor se mostra
        using nigor_mpris::Player;
        const std::vector<Player> ps{{"a", "Paused", "Pausado", "", ""}, {"b", "Playing", "A tocar", "Banda", ""},
                                     {"c", "Playing", "", "", ""}, {"d", "Stopped", "Parado", "", ""}};
        check(nigor_mpris::pick(ps) == 1, "mpris: a tocar ganha à pausa; sem título não conta");
        check(nigor_mpris::pick({ps[0], ps[3]}) == 0 && nigor_mpris::pick({ps[2], ps[3]}) == -1,
              "mpris: pausa mostra-se; parado ou sem título, nada");
        check(nigor_mpris::label(ps[1]) == "A tocar · Banda" && nigor_mpris::label(ps[0]) == "Pausado",
              "mpris: rótulo título · artista");
        check(nigor_mpris::artPath("file:///tmp/a%20b.jpg") == "/tmp/a b.jpg" && nigor_mpris::artPath("https://x/y.jpg").empty(),
              "mpris: capa file:// descodifica %20");
        check(nigor_mpris::remoteArt("https://i.scdn.co/image/ab67") && !nigor_mpris::remoteArt("ftp://x/y") &&
                  !nigor_mpris::remoteArt("https://x/a b") && !nigor_mpris::remoteArt("file:///a") &&
                  nigor_mpris::coverCacheName("https://a/b") == nigor_mpris::coverCacheName("https://a/b") &&
                  nigor_mpris::coverCacheName("https://a/b") != nigor_mpris::coverCacheName("https://a/c"),
              "mpris: capas http(s) aceites (sem espaços nem outros esquemas) e com nome fixo na cache");
        const Image cov = nigor_mpris::loadCover(NIGOR_START_LOGO_PATH, 20);
        check(cov.ok() && cov.w == 20 && cov.h == 20 && (cov.px[0] >> 24) < 0x40,
              "mpris: capa quadrada no tamanho pedido, com cantos arredondados");
    }
    {   // Relógio em duas linhas, como na referência: «qui., 3 dez.»
        struct tm d{}; d.tm_wday = 4; d.tm_mday = 3; d.tm_mon = 11;
        check(shortDate(d) == "qui., 3 dez.", "data curta em português");
        d.tm_wday = 6; d.tm_mday = 21; d.tm_mon = 2;
        check(shortDate(d) == "sáb., 21 mar.", "data curta: sábado e março");
        DesktopEntry lixo;
        check(readDesktopEntry(std::string(getenv("NIGOR_LOCAL") ? getenv("NIGOR_LOCAL") : "/nigor") == "/nigor" ?
                                   "/dev/null" : std::string(getenv("NIGOR_LOCAL")) + "/share/applications/nigor-trash.desktop", lixo)
                  ? lixo.icon == "nigor-trash" : true,
              "Lixeira: mantém o ícone nigor-trash (o Exec é o dos Ficheiros)");
        check(nigor_icon::redVelvetIcon("/usr/bin/chromium") == "nigor-browser" &&
                  nigor_icon::redVelvetIcon("firefox") == "nigor-browser", "navegador: ícone Red Velvet");
    }
    {   // Ao reiniciar-se, a barra executa o caminho real: o nome do processo continua «nigor-bar».
        const std::string self = selfExecutable();
        check(self.size() > 9 && self.compare(self.size() - 9, 9, "nigor-bar") == 0 && self.find("/proc/") == std::string::npos,
              "reinício pelo caminho real (pkill/pgrep -x nigor-bar continuam a encontrá-la)");
    }
    check(nigor_dock::statusLift(74) == 17 && nigor_dock::statusLift(0) == 0,
          "cápsula de estado 24 % mais baixa que a Dock (74 -> 57), alinhada pela base");
    {   // Dock: duas cápsulas (aplicações centradas no ecrã inteiro, estado no canto)
        using namespace nigor_dock;
        check(parsePinned("a.desktop\n\n# comentário\nb.desktop\na.desktop\n../mal.desktop\n") ==
              std::vector<std::string>{"a.desktop", "b.desktop"}, "Dock: pins válidos por ordem");
        const auto items = dockItems({"a.desktop", "b.desktop"}, {{1, "b.desktop"}, {2, "wm:c"}, {3, "wm:c"}});
        check(items.size() == 3 && items[0].wins.empty() && items[1].wins == std::vector<unsigned long>{1}
              && items[2].wins == std::vector<unsigned long>{2, 3}, "Dock: fixadas abertas e fechadas");
        int shown = 0;
        check(fitIcon(30, 40, 8, 900, shown) == 28 && shown < 30, "Dock: excesso de aplicações");
        std::vector<double> positions;
        const auto scales = magnify({20, 60, 100, 140, 180, 220, 260}, 36, 140, 1.16, true, positions);
        check(std::abs(scales[3] - 1.16) < .001 && positions[3] == 140 && scales[0] == 1 &&
              scales[2] > 1.03 && scales[2] < 1.08 && scales[1] == 1,
              "Dock: ampliação moderada com decaimento para os vizinhos");
        const auto mark = runningMark(65, 8, 39, 1.16, true, true);
        check(mark.along + mark.length / 2 == 65 && mark.cross == 51 && runningMark(65, 8, 39, 1, false, true).length == 5,
              "Dock: indicador centrado e solidário com o ícone");
        const std::vector<int> crowded{20, 54, 88, 122, 156};
        bool overlaps = false;
        for (int pointer = 20; pointer <= 156; ++pointer) {
            const auto sizes = magnify(crowded, 34, pointer, 1.28, true, positions);
            for (size_t i = 1; i < positions.size(); ++i)
                overlaps |= positions[i] - positions[i-1] < 17 * (sizes[i] + sizes[i-1]) + 2.9;
        }
        check(!overlaps, "Dock: varrimento com espaçamento e sem sobreposição");
        check(contextActions(true, 3, false) == std::vector{Act::ShowAll, Act::Unpin, Act::CloseAll},
              "Dock: ações de contexto conforme as capacidades");
        using nigor_dock::Align; using nigor_dock::layoutCapsules;
        const auto c = layoutCapsules(1920, 400, 300, 10, 12, Align::Center);
        check(c.appsX == 760 && c.appsW == 400 && c.statusX == 1610 && c.statusW == 300,
              "dock: aplicações no centro verdadeiro do ecrã, estado encostado à direita");
        const auto t = layoutCapsules(1200, 700, 300, 10, 12, Align::Center);
        check(t.appsX == 178 && t.appsW == 700 && t.appsX + t.appsW + 12 == t.statusX,
              "dock: a tocar no estado, as aplicações deslizam para a esquerda sem encolher");
        const auto n = layoutCapsules(600, 700, 300, 10, 12, Align::Center);
        check(n.appsX == 10 && n.appsW == 600 - 10 - 300 - 12 - 10,
              "dock: ecrã estreito, as aplicações encolhem e nunca tapam o estado");
        check(layoutCapsules(1920, 400, 300, 10, 12, Align::Start).appsX == 10,
              "dock: alinhamento ao início");
        const auto e = layoutCapsules(1920, 400, 300, 10, 12, Align::End);
        check(e.appsX + e.appsW + 12 == e.statusX, "dock: alinhamento ao fim, junto ao estado");
    }
    printf("SELFTEST checks=%d failures=%d\n", checks, failures);
    return failures ? 1 : 0;
}

// --dump FICHEIRO: imprime a imagem descodificada em ARGB, para cruzar o
// resultado com um descodificador independente (PIL).
int dumpIcon(const char* path) {
    Image img;
    if (!loadImageFile(path, img)) {
        printf("DUMP %s RECUSADO\n", path);
        return 1;
    }
    printf("DUMP %s %d %d\n", path, img.w, img.h);
    for (int y = 0; y < img.h; ++y) {
        for (int x = 0; x < img.w; ++x) printf("%08x", img.px[(size_t)y * img.w + x]);
        printf("\n");
    }
    return 0;
}

static void reapChildren() {
    const int saved = errno;
    while (waitpid(-1, nullptr, WNOHANG) > 0) {}
    errno = saved;
}

int main(int argc, char** argv) {
    gArgv = argv;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--probe")) probeMode = true;
        if (!strcmp(argv[i], "--icondebug")) iconDebug = true;
        if (!strcmp(argv[i], "--selftest")) return runSelfTest();
        if (!strcmp(argv[i], "--dump") && i + 1 < argc) return dumpIcon(argv[i + 1]);
        if (!strcmp(argv[i], "--monitor") && i + 1 < argc) {
            if (std::sscanf(argv[++i], "%d,%d", &gMonX, &gMonY) != 2) {
                fprintf(stderr, "nigor-bar: --monitor X,Y\n");
                return 2;
            }
            gSecondary = true;
        }
    }
    // Os testes privados podem compilar sem contactar NetworkManager.
#ifndef NIGOR_BAR_TEST_NO_NETWORK
    network.start();
#endif
    dpy = XOpenDisplay(nullptr);
    if (!dpy) {
        fprintf(stderr, "nigor-bar: sem X\n");
        return 1;
    }
    previousErrorHandler = XSetErrorHandler(handleXError);
    scr = DefaultScreen(dpy);
    nigor_icon::gColorDisplay = dpy;
    // Barra secundária: o estado oculto e a posse são deste ecrã; uma por ecrã.
    if (gSecondary) {
        const nigor_display::Rect at{gMonX, gMonY, 1, 1};
        const Atom owner = XInternAtom(dpy, nigor_display::barOwnerName(at).c_str(), False);
        if (XGetSelectionOwner(dpy, owner) != None) return 0;
        XSetSelectionOwner(dpy, owner, XCreateSimpleWindow(dpy, RootWindow(dpy, scr), -1, -1, 1, 1, 0, 0, 0),
                           CurrentTime);
    }
    aHidden = XInternAtom(dpy, gSecondary ? nigor_display::barHiddenName({gMonX, gMonY, 1, 1}).c_str()
                                          : "_NIGOR_BAR_HIDDEN", False);
    aHold = XInternAtom(dpy, "_NIGOR_BAR_HOLD", False);
    aMenuSel = XInternAtom(dpy, "_NIGOR_MENU_S0", False);
    aMenuState = XInternAtom(dpy, "_NIGOR_MENU_STATE", False);
    aShowRequest = XInternAtom(dpy, "_NIGOR_BAR_SHOW", False);
    const auto initial = barMonitor();
    screenW=initial.w; screenH=initial.h; barX=initial.x; barY=initial.y;
    randrBase=nigor_display::subscribe(dpy);
    loadConfig();
    gSurf = barSurface();
    nigor_text::target(gSurf.visual, gSurf.cmap);
    initVisualFormat();

    aType = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False);
    aTypeDock = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DOCK", False);
    aStrut = XInternAtom(dpy, "_NET_WM_STRUT", False);
    aStrutPartial = XInternAtom(dpy, "_NET_WM_STRUT_PARTIAL", False);
    aClientList = XInternAtom(dpy, "_NET_CLIENT_LIST", False);
    aActive = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);
    aWmName = XA_WM_NAME;
    aNetWmName = XInternAtom(dpy, "_NET_WM_NAME", False);
    aUtf8 = XInternAtom(dpy, "UTF8_STRING", False);
    aSupported = XInternAtom(dpy, "_NET_SUPPORTED", False);
    aNetWmIcon = XInternAtom(dpy, "_NET_WM_ICON", False);
    aCells = XInternAtom(dpy, "_NIGOR_BAR_CELLS", False);
    aTrayCount = XInternAtom(dpy, "_NIGOR_TRAY_COUNT", False);
    aCurDesktop = XInternAtom(dpy, "_NET_CURRENT_DESKTOP", False);
    aNumDesktops = XInternAtom(dpy, "_NET_NUMBER_OF_DESKTOPS", False);
    aWmDesktop = XInternAtom(dpy, "_NET_WM_DESKTOP", False);
    readTrayCount();
    signal(SIGHUP, onConfigHup);

    applyPalette();
    loadSecurityIcon();
    startSecurityPoller();
    if (!probeMode) gMedia.start();

    if (!loadImageFile(NIGOR_START_LOGO_PATH, gStartLogo) || !gStartLogo.ok()) {
        gStartLogo = Image{};
        fprintf(stderr, "nigor-bar: emblema oficial indisponível; uso a etiqueta Iniciar\n");
    }
    font = loadFont();
    if (!font) {
        fprintf(stderr, "nigor-bar: sem fonte\n");
        return 1;
    }
    refreshBarLayout();
    barH = std::max({barH, gBar.minHeight, (dockSizeExplicit ? (dockIconSize + 10) * 9 / 7 + 1 : 0)});
    refreshBarLayout();

    XSetWindowAttributes barAttr{};
    barAttr.background_pixel = cBg;
    barWin = nigor_glass::create(dpy, RootWindow(dpy, scr), 0, 0, screenW, barH, gSurf, barAttr, CWBackPixel);
    nigor_glass::mark(dpy, barWin, gSurf);
    XStoreName(dpy, barWin, "NigorOS Bar");
    XSetClassHint(dpy, barWin, new XClassHint{const_cast<char*>("nigor-bar"),
                                              const_cast<char*>("NigorBar")});
    gc = XCreateGC(dpy, barWin, 0, nullptr);
    XSetGraphicsExposures(dpy, gc, False);
    XSelectInput(dpy, barWin, ExposureMask | ButtonPressMask | ButtonReleaseMask | StructureNotifyMask |
                                 PointerMotionMask | LeaveWindowMask);
    XSelectInput(dpy, RootWindow(dpy, scr),
                 PropertyChangeMask | SubstructureNotifyMask | StructureNotifyMask);
    XChangeProperty(dpy, barWin, aType, XA_ATOM, 32, PropModeReplace,
                    (unsigned char*)&aTypeDock, 1);
    updateBarGeometry();
    unsigned long xdndVersion = 5;
    XChangeProperty(dpy, barWin, DockDrop::atom("XdndAware"), XA_ATOM, 32, PropModeReplace,
                    reinterpret_cast<unsigned char*>(&xdndVersion), 1);
    DockDrop dockDrop;
    XMapWindow(dpy, barWin);
    if (!probeMode) setAutoHidden(false);

    auto deadline = std::chrono::steady_clock::now() +
                    std::chrono::seconds(probeMode ? 3 : 3600 * 24 * 365);
    auto lastDraw = std::chrono::steady_clock::time_point{};
    Cell pressed{};
    bool armed = false;
    int pressX = 0, pressY = 0;
    const auto previewRequest = XInternAtom(dpy, "_NIGOR_BAR_PREVIEW", False);
    const auto pinRequest = XInternAtom(dpy, "_NIGOR_DOCK_PIN", False);
    const auto pinsChanged = XInternAtom(dpy, "_NIGOR_DOCK_PINS_CHANGED", False);
    for (;;) {
        reapChildren();
        while (XPending(dpy)) {
            XEvent ev;
            XNextEvent(dpy, &ev);
            const bool dockDamage = gDockScene.event(ev);
            const bool statusDamage = gStatusScene.event(ev);
            if (dockDamage || statusDamage || dockDrop.event(ev) || groupListEvent(ev)) continue;
            if (tipEvent(ev)) continue;
            if (nigor_appearance::changed(dpy,ev)) reloadFlag = 1;
            if (ev.type == PropertyNotify && ev.xproperty.window == RootWindow(dpy, scr) &&
                ev.xproperty.atom == previewRequest) dockPreviewUntil = std::chrono::steady_clock::now() + std::chrono::seconds(3);
            if (nigor_display::changed(dpy,ev,randrBase)) {
                updateBarGeometry(); dirty=true;
                autoHideAwayTiming=false;
            }
            if (ev.type == PropertyNotify &&
                ev.xproperty.window == RootWindow(dpy, scr) &&
                ev.xproperty.atom == aHidden)
                updateBarGeometry();
            // Um popup que reserva a barra (menu aberto pela tecla Windows com a barra
            // escondida) também a mostra: o nigor-hotkeys instalado não sabe pedir.
            if (ev.type == PropertyNotify && ev.xproperty.window == RootWindow(dpy, scr) &&
                (ev.xproperty.atom == aHold || ev.xproperty.atom == aMenuState) &&
                ev.xproperty.state == PropertyNewValue && autoHide && barHidden() && popupHoldActive()) {
                autoHideAwayTiming = false;
                setAutoHidden(false);
                dirty = true;
            }
            if (ev.type == PropertyNotify &&
                ev.xproperty.window == RootWindow(dpy, scr) &&
                ev.xproperty.atom == aShowRequest) {
                autoHideAwayTiming = false;
                setAutoHidden(false);
                dirty = true;
            }
            if (ev.type == PropertyNotify && ev.xproperty.window == RootWindow(dpy, scr) &&
                (ev.xproperty.atom == aCurDesktop || ev.xproperty.atom == aNumDesktops))
                dirty = true;
            if (ev.type == PropertyNotify && ev.xproperty.window == RootWindow(dpy, scr) &&
                ev.xproperty.atom == aTrayCount) {
                readTrayCount();
                dirty = true;
            }
            if (ev.type == PropertyNotify &&
                ((ev.xproperty.window == RootWindow(dpy, scr) &&
                   (ev.xproperty.atom == aActive || ev.xproperty.atom == aClientList ||
                    ev.xproperty.atom == aCurDesktop || ev.xproperty.atom == aNumDesktops)) ||
                 (iconSubscriptions.count(ev.xproperty.window) &&
                   (ev.xproperty.atom == XA_WM_CLASS || ev.xproperty.atom == aWmDesktop)))) {
                dockModelDirty = true;
                dirty = true;
            }
            if (ev.type == PropertyNotify && iconSubscriptions.count(ev.xproperty.window) &&
                ev.xproperty.atom == aNetWmIcon) {
                // A aplicação mudou o próprio ícone: refazer só esta entrada, sem
                // tocar nas restantes.
                invalidateWindowIcon(ev.xproperty.window);
                dirty = true;
            }
            if (ev.type == PropertyNotify && ev.xproperty.window == RootWindow(dpy, scr) &&
                ev.xproperty.atom == XInternAtom(dpy, "_XROOTPMAP_ID", False) && gSurf.liquid) {
                gLiquidStale = true;   // papel de parede novo: refratar o novo
                dirty = true;
            }
            if (ev.type == MotionNotify && ev.xmotion.window == barWin && gSurf.animate && gLiquid.ready()) {
                static auto last = std::chrono::steady_clock::time_point{};
                const auto now = std::chrono::steady_clock::now();
                if (now - last >= std::chrono::milliseconds(33)) {   // brilho do rebordo: ≤ 30 por segundo
                    last = now;
                    gPointerX = dockAxis(ev.xmotion.x, ev.xmotion.y);
                    gPointerY = dockCross(ev.xmotion.x, ev.xmotion.y);
                    gPointerIn = true;
                    gLight.target(gPointerX - gCaps.appsX, gPointerY, 1.0);   // a luz vive no vidro das aplicações
                    dirty = true;
                }
            }
            if (ev.type == LeaveNotify && ev.xcrossing.window == barWin && gPointerX > -1e8) {
                gPointerX = gPointerY = -1e9;
                gPointerIn = false;
                if (gDropTarget >= 0) gLight.target(gDropTarget + gDropW / 2, barH / 2.0, 0.5);
                else gLight.target(gLight.gx, barH / 2.0, 0);
                dirty = true;
            }
            if (ev.type == MotionNotify && ev.xmotion.window == barWin) {
                const int axis = dockAxis(ev.xmotion.x, ev.xmotion.y);
                const int found = cellAt(axis);
                dockPointerOver = !cells.empty() && axis >= cells.front().x && axis < cells.back().x + cells.back().w;
                if (dockMagnify && dockMotion != nigor_appearance::Motion::Off && dockPointerOver) {
                    if (dockPower == 0) dockPointer = axis;
                    dockPointerGoal = axis;
                }
                static Time lastTime = 0;
                static int lastAxis = 0;
                const auto dt = ev.xmotion.time - lastTime;
                if (dt && dt < 250 && std::abs(axis - lastAxis) * 1000.0 / dt > 600) {
                    tipHoverAt = std::chrono::steady_clock::now();
                    closeNameTip();
                }
                lastTime = ev.xmotion.time;
                lastAxis = axis;
                if (found != hoverIndex) {
                    hoverIndex = found;
                    updateTooltip(found);
                    dirty = true;
                }
            }
            if (ev.type == LeaveNotify && ev.xcrossing.window == barWin) {
                dockPointerOver = false;
                if (hoverIndex != -1) {
                    hoverIndex = -1;
                    updateTooltip(-1);
                    dirty = true;
                }
            }
            Window eventWindow = ev.xany.window;
            if (ev.type == ConfigureNotify) eventWindow = ev.xconfigure.window;
            else if (ev.type == PropertyNotify) eventWindow = ev.xproperty.window;
            else if (ev.type == Expose) eventWindow = ev.xexpose.window;
            const Atom eventAtom = ev.type == PropertyNotify ? ev.xproperty.atom : None;
            if (nigor_bar::eventNeedsRedraw(ev.type, eventWindow, eventAtom, barWin,
                                    RootWindow(dpy, scr), aClientList, aActive))
                dirty = true;
            // Mudou a janela ativa, ou uma janela mudou de tamanho (entrar/sair de ecrã
            // inteiro): revê a pausa do CyberSafe, no máximo 4 vezes por segundo.
            if ((ev.type == PropertyNotify && ev.xproperty.window == RootWindow(dpy, scr) &&
                 ev.xproperty.atom == aActive) ||
                (ev.type == ConfigureNotify && ev.xconfigure.event == RootWindow(dpy, scr))) {
                static auto lastCheck = std::chrono::steady_clock::time_point{};
                const auto now = std::chrono::steady_clock::now();
                if (now - lastCheck >= std::chrono::milliseconds(250)) { lastCheck = now; pauseSecurityForGames(); }
                else gameCheckPending = true;
            }
            if (ev.type == PropertyNotify && ev.xproperty.window == RootWindow(dpy, scr) &&
                ev.xproperty.atom == pinsChanged) {
                if (!listHiddenItems.empty()) closeGroupList();
                loadPins();
                dirty = true;
            }
            if (ev.type == ClientMessage && ev.xclient.window == barWin &&
                ev.xclient.message_type == pinRequest && ev.xclient.format == 32) {
                Atom type = None; int format; unsigned long count, remaining;
                unsigned char* data = nullptr;
                if (XGetWindowProperty(dpy, barWin, pinRequest, 0, 256, True, XA_STRING,
                    &type, &format, &count, &remaining, &data) == Success && type == XA_STRING &&
                    format == 8 && !remaining && data) {
                    const int axis = (int)ev.xclient.data.l[0];
                    if (axis >= gCaps.appsX && axis < gCaps.appsX + gCaps.appsW)
                        placePin(std::string((char*)data, count), axis);
                }
                if (data) XFree(data);
                continue;
            }
            if (ev.type == ButtonRelease && ev.xbutton.window == barWin && ev.xbutton.button == Button1 && armed) {
                armed = false;
                const int dx = ev.xbutton.x - pressX, dy = ev.xbutton.y - pressY;
                const int axis = dockAxis(ev.xbutton.x, ev.xbutton.y);
                const int cross = dockCross(ev.xbutton.x, ev.xbutton.y);
                if (dx * dx + dy * dy > 36 && cross >= 0 && cross < barH &&
                    axis >= gCaps.appsX && axis < gCaps.appsX + gCaps.appsW) {
                    if (!pressed.id.empty()) placePin(pressed.id, axis);
                } else if (dx * dx + dy * dy <= 36) {
                    const int index = cellAt(axis);
                    if (index >= 0 && cells[index].id == pressed.id) {
                        activateDockCell(cells[index]);
                        updateTooltip(index);
                    }
                }
                continue;
            }
            if (ev.type == ButtonPress && ev.xbutton.window == barWin) {
                const int axis = dockAxis(ev.xbutton.x, ev.xbutton.y);
                const int index = cellAt(axis);
                if (index >= 0) {
                    const auto& cell = cells[index];
                    if (ev.xbutton.button == Button3) openDockList(cell, !cell.id.empty());
                    else if (ev.xbutton.button == Button1) {
                        armed = true;
                        updateTooltip(-2);
                        pressed = cell;
                        pressX = ev.xbutton.x;
                        pressY = ev.xbutton.y;
                    }
                    continue;
                }
                if (ev.xbutton.button != Button1) continue;
                if (boxHit(gMediaNextBox, axis)) {
                    gMedia.command("Next");
                } else if (boxHit(gMediaPrevBox, axis)) {
                    gMedia.command("Previous");
                } else if (boxHit(gMediaBox, axis)) {
                    gMedia.command("PlayPause");
                } else if ((axis >= gCaps.appsX && axis < gCaps.appsX + startW) || boxHit(gSearchBox, axis)) {
                    // Emblema (ou «Pesquisar»): abre o menu; se ja estiver aberto, fecha-o (toggle).
                    if (!closeStartMenu())
                        launchDetached("/nigor/bin/nigor-menu", "nigor-menu");
                } else if (boxHit(gSpeakerBox, axis)) {
                    // som: painel de volume, como no ELF original
                    launchAnchoredMixer();
                } else if (boxHit(gWifiBox, axis)) {
                    // rede: painel Network Flow ancorado acima deste ícone
                    launchAnchoredNetwork();
                } else if (boxHit(gTrayBox, axis)) {
                    // programas em segundo plano: o nigor-tray mostra ou esconde o painel
                    launchAnchored(NIGOR_TRAY_EXECUTABLE, "nigor-tray", gTrayBox);
                } else if (boxHit(gBatteryBox, axis)) {
                    // bateria: portátil e dispositivos sem fios (clicar fora fecha)
                    launchAnchored("/nigor/bin/nigor-power", "nigor-power", gBatteryBox);
                } else if (boxHit(gClockBox, axis)) {
                    // relógio: painel do nigor-notify (como a data/hora no Windows)
                    if (fork() == 0) { setsid(); execl("/nigor/bin/nigor-notify", "nigor-notify", "--painel", (char*)nullptr); _exit(127); }
                } else if (boxHit(gSecurityBox, axis)) {
                    // CyberSafe: painel de estado; um segundo clique fecha-o
                    launchAnchored(NIGOR_SECURITY_EXECUTABLE, "nigor-security", gSecurityBox);
                }
            }
        }
        if (dockDrop.waiting && std::chrono::steady_clock::now() >= dockDrop.deadline) {
            dockDrop.reply("XdndFinished", false);
            dockDrop = {};
        }
        if (reloadFlag) {
            reloadFlag = 0;
            reloadBarConfig();
        }
        audio.tick();
        if (audio.takeChanged()) dirty = true;
        if (gMedia.take(gPlaying, &gCover)) dirty = true;
        // Rede no mesmo batimento (audio.wait tem timeout de 500 ms): tick() nunca
        // faz D-Bus nem dorme, e a barra continua a arrancar sem NM.
        network.tick();
        if (network.takeChanged()) dirty = true;
        // O relógio muda sem eventos X: redesenhar quando muda o segundo (ou o
        // minuto) mostrado. O loop acorda pelo menos a cada 500 ms, por isso o
        // atraso máximo é de 500 ms.
        if (showClock) {
            static time_t shownKey = -1;
            const time_t nowT = time(nullptr);
            const time_t key = showSeconds ? nowT : nowT / 60;
            if (key != shownKey) {
                shownKey = key;
                dirty = true;
            }
        }
        updateAutoHide();
        // Gota: avança a mola até assentar (só enquanto se mexe; parada não custa nada).
        bool dropMoving = !dockPriorCentres.empty();
        if (dropMoving) dirty = true;
        {
            static auto lastStep = std::chrono::steady_clock::now();
            const auto now = std::chrono::steady_clock::now();
            const double dt = std::min(0.05, std::chrono::duration<double>(now - lastStep).count());
            lastStep = now;
            const double goal = dockMagnify && dockMotionMs && dockPointerOver && !armed ? 1 : 0;
            if (goal != dockPower) {
                dockPower = std::clamp(dockPower + (goal > dockPower ? 1 : -1) *
                                       1000 * dt / std::max(1, dockMotionMs), 0.0, 1.0);
                dropMoving = true;
                dirty = true;
            }
            if (goal > 0 && dockPointer != dockPointerGoal) {
                dockPointer = std::lerp(dockPointer, dockPointerGoal, -std::expm1(-dt / .045));
                if (std::abs(dockPointer - dockPointerGoal) < .3) dockPointer = dockPointerGoal;
                dropMoving = true;
                dirty = true;
            }
            if (gDrop.t < 1 || gDrop.tSquash < 1) { dropMoving |= gDrop.step(dt); dirty = true; }
            if (gSurf.animate && gLiquid.ready() && gLight.step(dt, dockMotion != nigor_appearance::Motion::Normal)) {
                dropMoving = true;
                dirty = true;
            }
        }
        if (readSecurityTone()) dirty = true;
        if (batteryTick()) dirty = true;
        const bool shimmer = gBattery.charging && dockMotion == nigor_appearance::Motion::Normal && !barHidden() &&
                             std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now().time_since_epoch()).count() % 1600 < 550;
        if (shimmer != batteryShimmer) { batteryShimmer = shimmer; dirty = true; }
        if (!launching.empty()) {
            static auto lastPulse = std::chrono::steady_clock::time_point{};
            const auto now = std::chrono::steady_clock::now();
            if (now - lastPulse >= std::chrono::milliseconds(dockMotion == nigor_appearance::Motion::Off ? 500 : 150)) {
                std::erase_if(launching, [&](const auto& pair) { return pair.second <= now; });
                lastPulse = now;
                dirty = true;
            }
        }
        // XRender transport has the same budget as the CPU rendering, even while the pointer floods X.
        const auto frameDue = lastDraw + std::chrono::milliseconds(dropMoving || dockPower > 0 ? 33 : 16);
        const auto frameNow = std::chrono::steady_clock::now();
        const int dockWait = gSurf.liquid && !barHidden() ? gDockScene.wait() : -1;
        const int statusWait = gSurf.liquid && !barHidden() && !traditionalBar ? gStatusScene.wait() : -1;
        if (dockWait == 0 || statusWait == 0) dirty = true;
        if (dirty && frameNow >= frameDue) {
            dirty = false;
            lastDraw = frameNow;
            drawBar();
            // As células acabaram de mudar: a pré-visualização segue (ou fecha se o botão sumiu).
            if (tipShown >= 0 && tipShown < (int)cells.size() && cells[tipShown].wins != tipWins) openTip(tipShown);
            else if (tipShown >= (int)cells.size()) updateTooltip(-2);
        }
        int fd = ConnectionNumber(dpy);
        if (gameCheckPending) { gameCheckPending = false; pauseSecurityForGames(); }
        tipTick();
        // Acordar só o necessário: escondida, espreita a borda a cada 100 ms; visível,
        // o rato a sair da barra (LeaveNotify) acorda o ciclo e o temporizador de 150 ms
        // corre a 50 ms; parada, 500 ms chegam para o relógio e as leituras.
        int wakeMs = dirty ? std::max(1, (int)std::chrono::ceil<std::chrono::milliseconds>(
                            frameDue - std::chrono::steady_clock::now()).count())
                         : dropMoving ? 16
                         : tipActive() || (autoHide && autoHideAwayTiming) || !launching.empty() ? 50
                         : autoHide && barHidden() ? 100 : 500;
        if (!dirty && dockWait > 0) wakeMs = std::min(wakeMs, dockWait);
        if (!dirty && statusWait > 0) wakeMs = std::min(wakeMs, statusWait);
        audio.wait(fd, wakeMs);
        if (std::chrono::steady_clock::now() > deadline) {
            blitFree();
            return 0;
        }
    }
}

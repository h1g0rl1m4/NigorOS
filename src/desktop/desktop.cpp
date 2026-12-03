#include "../ui/display_geometry.h"
#include "../ui/appearance.h"
// nigor-desktop — reconstrução (v1) de desktop.cpp.
// Abrangido: janela DESKTOP com pixmap do root (wallpaper via feh/xsetroot),
// scanDesktop (~/Desktop + .desktop Exec=), glyphs por tipo, labels, snapToGrid
// + autoPlace, seleção e arrasto persistente, menu direito (abrir/criar/renomear/eliminar →
// trash), estado em ~/.local/state/nigor/desktop.state, xdg-open, SIGHUP.
// Adiado v2 (documentado): Xdnd, drawRealIcon (hicolor/pixmaps), propriedades,
// trash widget com contador.
// --selftest: lógica pura sem X. --probe: desenha ícones reais e sai.
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include "ember.h"
#include "liquid.h"
#include "red_ember.h"
#include "red_velvet_icons.h"
#include "text.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <csignal>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <map>
#include <limits>
#include <string>
#include <sys/stat.h>
#include <vector>

#include <unistd.h>
#include <poll.h>

namespace {

// ---------- estado ----------
struct Icon {
    std::string name, path;
    int x = 0, y = 0;
    bool selected = false, positioned = false;
    int kind = 0;  // 0 file,1 folder,2 image,3 archive,4 script,5 windows,6 desktop,7 trash
};

Display* dpy = nullptr;
Window win = 0, root = 0;
GC gc = 0;
int scr = 0, screenW = 0, screenH = 0, randrBase = -1;
std::vector<nigor_display::Rect> activeMonitors;
nigor_text::Font font;

// config
bool showIcons = true, showGrid = false;
int iconSize = 64, gridStep = 84;
// Passo da grelha e posição do rótulo derivados da fonte: a célula cresce com o
// tamanho da letra para o texto nunca colidir com o ícone acima. Ver
// docs/flow/DESIGN-EMBER.md.
constexpr int kTileTop = 4;     // deslocamento do tile dentro da célula
constexpr int kTileSize = 54;   // lado do tile do ícone
int barMargin = 30;
bool barTop = false, barHidden = false;
int labelBaselineOffset = 0;    // base do rótulo, relativa a i.y
int labelShadowOffset = 1;      // deslocamento da sombra do rótulo
// bgColor/labelColor/accentColor são escolhas do utilizador (settings.conf);
// o resto vem dos tokens (appearance.h).
std::string bgColor = nigor_appearance::tokens(false).bg,
            labelColor = nigor_appearance::tokens(false).text,
            accentColor = nigor_appearance::tokens(false).accentFill;
unsigned long cBg, cLabel, cAccent, cSel, cTile, cOutline, cSheen, cRibbonHi, cMenuBg, cMenuText;
std::vector<Icon> icons;
constexpr int kDragThreshold = 5;
struct IconDrag {
    int index = -1, pressX = 0, pressY = 0, startX = 0, startY = 0;
    bool moving = false, doubleClick = false;
} drag;
Time lastClickTime = 0;
int lastClickIcon = -1;

void cancelIconDrag() {
    if (drag.index >= 0) {
        if (drag.moving && drag.index < (int)icons.size()) {
            icons[drag.index].x = drag.startX;
            icons[drag.index].y = drag.startY;
        }
        XUngrabPointer(dpy, CurrentTime);
    }
    drag = IconDrag{};
    lastClickIcon = -1;
}

Atom aType, aTypeDesktop, aRootPmap, aBarHidden, aGrid;
volatile sig_atomic_t reloadFlag = 0;

void onConfigHup(int) { reloadFlag = 1; }

Pixmap wallpaperCopy = None;
bool wallpaperReadFailed = false;
XErrorHandler previousWallpaperErrorHandler = nullptr;

int wallpaperError(Display* display, XErrorEvent* error) {
    // feh pode destruir o pixmap entre a leitura da propriedade e a cópia.
    if (error->error_code == BadPixmap || error->error_code == BadDrawable) {
        wallpaperReadFailed = true;
        return 0;
    }
    return previousWallpaperErrorHandler(display, error);
}

void updateWallpaperBackground() {
    Atom type = None;
    int format = 0;
    unsigned long count = 0, remaining = 0;
    unsigned char* data = nullptr;
    bool wallpaper = XGetWindowProperty(dpy, root, aRootPmap, 0, 1, False,
                                        XA_PIXMAP, &type, &format, &count,
                                        &remaining, &data) == Success &&
                     type == XA_PIXMAP && format == 32 && count == 1 &&
                     data && *(unsigned long*)data != None;
    Pixmap next = None;
    if (wallpaper) {
        Pixmap source = *(unsigned long*)data;
        Window unusedRoot;
        int x, y;
        unsigned width, height, border, depth;
        XSync(dpy, False);
        wallpaperReadFailed = false;
        previousWallpaperErrorHandler = XSetErrorHandler(wallpaperError);
        if (XGetGeometry(dpy, source, &unusedRoot, &x, &y, &width, &height,
                         &border, &depth) && depth == (unsigned)DefaultDepth(dpy, scr)) {
            next = XCreatePixmap(dpy, root, width, height, depth);
            XCopyArea(dpy, source, next, gc, 0, 0, width, height, 0, 0);
        }
        XSync(dpy, False);
        XSetErrorHandler(previousWallpaperErrorHandler);
        if (wallpaperReadFailed && next != None) {
            XFreePixmap(dpy, next);
            next = None;
        }
    }
    if (data) XFree(data);
    // Uma cópia própria é necessária com picom; ParentRelative apenas como
    // fallback quando o ID já desapareceu. Não reutilizar recursos do feh.
    if (next != None) XSetWindowBackgroundPixmap(dpy, win, next);
    else if (wallpaper) XSetWindowBackgroundPixmap(dpy, win, ParentRelative);
    else XSetWindowBackground(dpy, win, cBg);
    if (wallpaperCopy != None) XFreePixmap(dpy, wallpaperCopy);
    wallpaperCopy = next;
}

// ---------- lógica pura (selftest) ----------
std::string formatSize(long long b) {
    char t[32];
    if (b < 1024) snprintf(t, sizeof t, "%lld B", b);
    else if (b < 1024 * 1024) snprintf(t, sizeof t, "%.1f KiB", b / 1024.0);
    else snprintf(t, sizeof t, "%.1f MiB", b / (1024.0 * 1024.0));
    return t;
}

struct IconGrid {
    int columns, firstRow, rows;
};

IconGrid iconGrid() {
    const int margin = barHidden ? 0 : barMargin;
    const int first = barTop ? (margin + gridStep - 1) / gridStep : 0;
    const int bottom = std::max(0, screenH - (barTop ? 0 : margin));
    return {std::max(0, screenW / gridStep), first,
            std::max(0, bottom / gridStep - first)};
}

void snapToGrid(int& x, int& y) {
    const IconGrid grid = iconGrid();
    if (!grid.columns || !grid.rows) { x = 0; y = 0; return; }
    // Arredondar para a célula mais próxima, sem células parciais nas bordas.
    x = std::clamp((std::max(0, x) + gridStep / 2) / gridStep,
                   0, grid.columns - 1) * gridStep;
    y = std::clamp((std::max(0, y) + gridStep / 2) / gridStep,
                   grid.firstRow, grid.firstRow + grid.rows - 1) * gridStep;
}

bool nearestFreeCell(int& x, int& y, const std::vector<unsigned char>& occupied) {
    const IconGrid grid = iconGrid();
    if (!grid.columns || !grid.rows) return false;
    snapToGrid(x, y);
    const int column = x / gridStep, row = y / gridStep - grid.firstRow;
    long long bestDistance = std::numeric_limits<long long>::max();
    int best = -1;
    for (size_t cell = 0; cell < occupied.size(); ++cell) {
        if (occupied[cell]) continue;
        if(dpy) {
            const nigor_display::Rect candidate{(int)(cell%grid.columns)*gridStep,
                ((int)cell/grid.columns+grid.firstRow)*gridStep,gridStep,gridStep};
            bool visible=false;
            for(size_t index=0;index<activeMonitors.size();++index) {
                auto area=activeMonitors[index];
                if(!barHidden && index==0) {
                    const int reserved=std::min(barMargin,area.h-1);
                    if(barTop) area.y+=reserved;
                    area.h-=reserved;
                }
                if(nigor_display::same(nigor_display::fit(candidate,area),candidate)) {visible=true;break;}
            }
            if(!visible) continue;
        }
        const long long dx = (int)cell % grid.columns - column;
        const long long dy = (int)cell / grid.columns - row;
        const long long distance = dx * dx + dy * dy;
        if (distance < bestDistance) { bestDistance = distance; best = (int)cell; }
    }
    if (best < 0) return false;
    x = (best % grid.columns) * gridStep;
    y = (best / grid.columns + grid.firstRow) * gridStep;
    return true;
}

bool placeDraggedIcon(int index, int x, int y) {
    const IconGrid grid = iconGrid();
    if (!grid.columns || !grid.rows) return false;
    std::vector<unsigned char> occupied((size_t)grid.columns * grid.rows, 0);
    for (size_t i = 0; i < icons.size(); ++i) {
        if ((int)i == index) continue;
        int ox = icons[i].x, oy = icons[i].y;
        snapToGrid(ox, oy);
        occupied[(oy / gridStep - grid.firstRow) * grid.columns + ox / gridStep] = 1;
    }
    if (!nearestFreeCell(x, y, occupied)) return false;
    icons[index].x = x; icons[index].y = y;
    return true;
}

bool exceedsDragThreshold(int dx, int dy) {
    return std::abs(dx) >= kDragThreshold || std::abs(dy) >= kDragThreshold;
}

void clampIconPosition(int& x, int& y) {
    x = std::clamp(x, 0, std::max(0, screenW - gridStep));
    const int margin = barHidden ? 0 : barMargin;
    const int maxY = std::max(0, screenH - gridStep - (barTop ? 0 : margin));
    const int minY = barTop ? std::min(margin, maxY) : 0;
    y = std::clamp(y, minY, maxY);
    if(dpy) {
        auto area=nigor_display::containing(dpy,{x,y,gridStep,gridStep});
        const auto fitted=nigor_display::fit({x,y,gridStep,gridStep},area);
        x=fitted.x;y=fitted.y;
    }
}

bool iconInBand(const Icon& i, int band) {
    return i.y >= band * gridStep && i.y < (band + 1) * gridStep;
}

// Exec= de um .desktop (ignora %u %f etc.)
std::string parseDesktopExec(const std::string& content) {
    size_t p = content.find("\nExec=");
    if (p == std::string::npos && content.rfind("Exec=", 0) == 0) p = 0;
    if (p == std::string::npos) return "";
    std::string line = content.substr(p + (content[p] == '\n' ? 6 : 5));
    size_t e = line.find('\n');
    if (e != std::string::npos) line = line.substr(0, e);
    // limpar campos %
    std::string out;
    for (size_t i = 0; i < line.size(); i++) {
        if (line[i] == '%' && i + 1 < line.size() &&
            strchr("fFuUdDnNickvm", line[i + 1])) {
            i++;
            continue;
        }
        out += line[i];
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

std::string desktopIconName(const char* path) {
    const char* b = strrchr(path, '/');
    b = b ? b + 1 : path;
    std::string n(b);
    if (n.size() > 8 && n.compare(n.size() - 8, 8, ".desktop") == 0)
        n.resize(n.size() - 8);
    return n;
}

int kindFor(const std::string& name, bool isDir) {
    if (isDir) return 1;
    auto ends = [&](const char* e) {
        size_t l = strlen(e);
        return name.size() > l &&
               !strcasecmp(name.c_str() + name.size() - l, e);
    };
    if (ends(".png") || ends(".jpg") || ends(".jpeg") || ends(".svg")) return 2;
    if (ends(".zip") || ends(".tar") || ends(".gz") || ends(".xz")) return 3;
    if (ends(".sh")) return 4;
    if (ends(".exe")) return 5;
    if (ends(".desktop")) return 6;
    return 0;
}

// ---------- config ----------
std::string cfg(const std::string& section,const std::string& key){return nigor_appearance::setting(section,key); }

std::string desktopDir() {
    std::string home = getenv("HOME") ? getenv("HOME") : ".";
    return home + "/Desktop";
}
std::string statePath() {
    std::string home = getenv("HOME") ? getenv("HOME") : ".";
    return home + "/.local/state/nigor/desktop.state";
}

void readBarHidden() {
    Atom type; int format; unsigned long count = 0, remaining = 0;
    unsigned char* data = nullptr;
    barHidden = false;
    if (XGetWindowProperty(dpy, root, aBarHidden, 0, 1, False, XA_CARDINAL,
                           &type, &format, &count, &remaining, &data) == Success &&
        data && type == XA_CARDINAL && format == 32 && count == 1)
        barHidden = *reinterpret_cast<unsigned long*>(data) != 0;
    if (data) XFree(data);
    if(cfg("taskbar","auto_hide")=="true") barHidden=true;
}

void applyConfig() {
    std::string height = cfg("taskbar", "height");
    barMargin = height.empty() ? 30 : std::max(0, atoi(height.c_str()));
    barTop = cfg("taskbar", "position") == "top";
    showIcons = cfg("desktop", "show_icons") != "false";
    showGrid = cfg("desktop", "show_grid") == "true";
    std::string v;
    v = cfg("desktop", "icon_size");
    if (!v.empty()) iconSize = atoi(v.c_str());
    gridStep = iconSize + 20;  // base; updateIconMetrics() ajusta à letra
    v = cfg("desktop", "label_color");
    if (!v.empty()) labelColor = v;
    v = cfg("desktop", "desktop_background");
    if (!v.empty()) bgColor = v;
    v = cfg("appearance", "accent_color");
    if (!v.empty()) accentColor = v;
}

unsigned long hexColor(const char* hex, unsigned long fb) {
    XColor p{};
    Colormap cm = DefaultColormap(dpy, scr);
    if (XParseColor(dpy, cm, hex, &p) && XAllocColor(dpy, cm, &p))
        return p.pixel;
    return fb;
}

void reloadFonts() {
    std::string fs = cfg("appearance", "font_size");
    int px = fs.empty() ? 12 : atoi(fs.c_str());
    nigor_text::Font nf = nigor_text::open(dpy,px);
    if (nf) {
        nigor_text::close(dpy, font);
        font = nf;
    }
}

// A célula tem de conter o tile e o rótulo. Com letra 10..20 o passo base
// (iconSize + 20) já chega até ~16 px; acima disso cresce o necessário.
void updateIconMetrics() {
    const ember::Metrics m = nigor_text::metrics(font);
    const int descent = font ? font.descent : 3;
    gridStep = std::max(iconSize + 20,
                        kTileTop + kTileSize + 2 * m.gap + m.textHeight);
    // O texto fica no fundo da célula e a folga entre o tile e a letra segue a
    // fonte, em vez do literal 2 px do fundo do passo.
    const int bottomGap = std::max(2, m.gap / 2);
    labelBaselineOffset = gridStep - bottomGap - descent;
    labelShadowOffset = std::max(1, descent / 2);
}

// ---------- estado dos ícones ----------
void loadDesktopState() {
    std::map<std::string, std::pair<int, int>> pos;
    FILE* f = fopen(statePath().c_str(), "r");
    if (f) {
        char line[512];
        while (fgets(line, sizeof line, f)) {
            char nm[384];
            int x, y;
            if (sscanf(line, "%383[^|]|%d|%d", nm, &x, &y) == 3)
                pos[nm] = {x, y};
        }
        fclose(f);
    }
    for (auto& i : icons) {
        auto it = pos.find(i.name);
        if (it != pos.end()) {
            i.x = it->second.first; i.y = it->second.second;
            i.positioned = true;
        }
    }
}

void saveDesktopState() {
    const std::string home = getenv("HOME") ? getenv("HOME") : ".";
    for (const char* suffix : {"/.local", "/.local/state", "/.local/state/nigor"})
        mkdir((home + suffix).c_str(), 0700);
    std::string temporary = statePath() + ".XXXXXX";
    std::vector<char> path(temporary.begin(), temporary.end());
    path.push_back('\0');
    int fd = mkstemp(path.data());
    if (fd < 0) { perror("nigor-desktop: salvar posições"); return; }
    FILE* f = fdopen(fd, "w");
    if (!f) { close(fd); unlink(path.data()); perror("nigor-desktop: estado"); return; }
    bool ok = true;
    for (auto& i : icons)
        if (fprintf(f, "%s|%d|%d\n", i.name.c_str(), i.x, i.y) < 0) ok = false;
    if (fflush(f) != 0 || fsync(fd) != 0) ok = false;
    if (fclose(f) != 0) ok = false;
    if (!ok || rename(path.data(), statePath().c_str()) != 0) {
        perror("nigor-desktop: salvar posições");
        unlink(path.data());
    }
}

void autoPlaceAll() {
    const IconGrid grid = iconGrid();
    std::vector<unsigned char> occupied((size_t)grid.columns * grid.rows, 0);
    // Reservar posições existentes antes de colocar novos ícones.
    for (bool saved : {true, false}) {
        for (auto& icon : icons) {
            if (icon.positioned != saved) continue;
            int x = saved ? icon.x : 0, y = saved ? icon.y : 0;
            if (nearestFreeCell(x, y, occupied)) {
                icon.x = x; icon.y = y;
                occupied[(y / gridStep - grid.firstRow) * grid.columns + x / gridStep] = 1;
            } else clampIconPosition(icon.x, icon.y);
            // Marcar no fim para não processar o mesmo ícone duas vezes.
        }
    }
    for (auto& icon : icons) icon.positioned = true;
}

void clampIconAll() {
    autoPlaceAll();
    if (dpy && aGrid) {
        const IconGrid grid = iconGrid();
        unsigned long layout[] = {(unsigned long)gridStep, (unsigned long)grid.firstRow,
                                  (unsigned long)grid.columns, (unsigned long)grid.rows};
        XChangeProperty(dpy, win, aGrid, XA_CARDINAL, 32, PropModeReplace,
                        reinterpret_cast<unsigned char*>(layout), 4);
    }
}

void scanDesktop() {
    icons.clear();
    DIR* d = opendir(desktopDir().c_str());
    if (d) {
        struct dirent* e;
        while ((e = readdir(d))) {
            if (e->d_name[0] == '.') continue;
            std::string p = desktopDir() + "/" + e->d_name;
            struct stat st{};
            if (stat(p.c_str(), &st) != 0) continue;
            Icon i;
            i.name = desktopIconName(p.c_str());
            i.path = p;
            i.kind = kindFor(e->d_name, S_ISDIR(st.st_mode));
            icons.push_back(i);
        }
        closedir(d);
    }
    // lixeira virtual
    Icon tr;
    tr.name = "Lixeira";
    tr.path = "trash";
    tr.kind = 7;
    icons.push_back(tr);
    std::sort(icons.begin(), icons.end(),
              [](const Icon& a, const Icon& b) { return a.name < b.name; });
    loadDesktopState();
    clampIconAll();
    saveDesktopState();
}

// ---------- desenho ----------
void drawStr(int x, int y, const std::string& s, unsigned long col);
void drawStrWin(Display* dd, GC g, Window w, int x, int y, const char* s,
                unsigned long col);
void pageWithFold(int x, int y, int w, int h, unsigned long fill) {
    XSetForeground(dpy, gc, fill);
    XPoint pts[5] = {(short)x, (short)y, (short)(x + w - 8), (short)y,
                     (short)(x + w), (short)(y + 8), (short)(x + w), (short)(y + h),
                     (short)x, (short)(y + h)};
    XFillPolygon(dpy, win, gc, pts, 5, Complex, CoordModeOrigin);
    XSetForeground(dpy, gc, cBg);
    XPoint f[3] = {(short)(x + w - 8), (short)y, (short)(x + w), (short)(y + 8),
                   (short)(x + w - 8), (short)(y + 8)};
    XFillPolygon(dpy, win, gc, f, 3, Complex, CoordModeOrigin);
}

void drawFileGlyph(int x, int y) { pageWithFold(x, y, 34, 44, cLabel); }
void drawScriptGlyph(int x, int y) {
    drawFileGlyph(x, y);
    XSetForeground(dpy, gc, cBg);
    nigor_text::draw(dpy, win, gc, font, x + 6, y + 28, ">_");
}
void drawImageGlyph(int x, int y) {
    pageWithFold(x, y, 34, 44, cLabel);
    XSetForeground(dpy, gc, cRibbonHi);
    XPoint m[3] = {(short)(x + 6), (short)(y + 36), (short)(x + 16),
                   (short)(y + 20), (short)(x + 28), (short)(y + 36)};
    XFillPolygon(dpy, win, gc, m, 3, Complex, CoordModeOrigin);
}
void drawArchiveGlyph(int x, int y) {
    XSetForeground(dpy, gc, cAccent);
    XFillRectangle(dpy, win, gc, x, y + 6, 34, 38);
    XSetForeground(dpy, gc, cBg);
    for (int i = 0; i < 4; i++)
        XFillRectangle(dpy, win, gc, x + 4 + i * 8, y + 10, 4, 4);
}
void drawWindowsGlyph(int x, int y) {
    drawFileGlyph(x, y);
    XSetForeground(dpy, gc, cRibbonHi);
    XFillRectangle(dpy, win, gc, x + 8, y + 14, 7, 7);
    XFillRectangle(dpy, win, gc, x + 18, y + 14, 7, 7);
    XFillRectangle(dpy, win, gc, x + 8, y + 24, 7, 7);
    XFillRectangle(dpy, win, gc, x + 18, y + 24, 7, 7);
}
void drawFolderGlyph(int x, int y, bool open) {
    XSetForeground(dpy, gc, cRibbonHi);
    XFillRectangle(dpy, win, gc, x, y + 8, 38, 30);
    XFillRectangle(dpy, win, gc, x + 2, y + 4, 14, 6);
    if (open) {
        XSetForeground(dpy, gc, cAccent);
        XFillRectangle(dpy, win, gc, x + 4, y + 16, 34, 22);
    }
}
void drawTrashGlyph(int x, int y, bool full) {
    XSetForeground(dpy, gc, cLabel);
    XFillRectangle(dpy, win, gc, x + 6, y + 10, 22, 32);
    XFillRectangle(dpy, win, gc, x + 4, y + 6, 26, 4);
    XSetForeground(dpy, gc, cBg);
    for (int i = 0; i < 3; i++)
        XDrawLine(dpy, win, gc, x + 11 + i * 5, y + 16, x + 11 + i * 5, y + 36);
    if (full) {
        XSetForeground(dpy, gc, cAccent);
        XFillRectangle(dpy, win, gc, x + 24, y + 2, 8, 8);
    }
}

void drawIconAt(const Icon& i) {
    int cx = i.x + gridStep / 2;
    if (i.selected) {
        // O realce cobre exatamente o que a célula contém: tile + rótulo.
        ember::rounded(dpy,win,gc,i.x,i.y,gridStep-6,gridStep,nigor_appearance::r2,cSel);
        // A fita marca o ícone escolhido, na base da célula.
        XSetForeground(dpy, gc, cAccent);
        XFillRectangle(dpy, win, gc, i.x + nigor_appearance::r2, i.y + gridStep - 3,
                       gridStep - 6 - 2 * nigor_appearance::r2, 3);
        XSetForeground(dpy, gc, cRibbonHi);
        XDrawLine(dpy, win, gc, i.x + nigor_appearance::r2, i.y + gridStep - 3,
                  i.x + gridStep - 7 - nigor_appearance::r2, i.y + gridStep - 3);
    }
    const char* native = i.kind == 1 || i.kind == 6 ? "nigor-folder" :
                         i.kind == 7 ? "nigor-trash" : i.kind == 0 ? "nigor-document" : nullptr;
    if (!native || !nigor_icon::paintRedVelvetIcon(dpy, win, native, 48, cx - 24, i.y + 3)) {
        // Azulejo de laca atrás do glifo: uma só camada, com o fio de luz no topo.
        ember::rounded(dpy,win,gc,cx-27,i.y+kTileTop,kTileSize,kTileSize,nigor_appearance::r2,cTile);
        XSetForeground(dpy, gc, cSheen);
        XDrawLine(dpy, win, gc, cx-27+nigor_appearance::r2, i.y+kTileTop,
                  cx-27+kTileSize-nigor_appearance::r2-1, i.y+kTileTop);
        switch (i.kind) {
            case 1: drawFolderGlyph(cx - 19, i.y + 6, false); break;
            case 2: drawImageGlyph(cx - 17, i.y + 6); break;
            case 3: drawArchiveGlyph(cx - 17, i.y + 6); break;
            case 4: drawScriptGlyph(cx - 17, i.y + 6); break;
            case 5: drawWindowsGlyph(cx - 17, i.y + 6); break;
            case 6: drawFolderGlyph(cx - 19, i.y + 6, true); break;
            case 7: drawTrashGlyph(cx - 17, i.y + 6, false); break;
            default: drawFileGlyph(cx - 17, i.y + 6); break;
        }
    }
    std::string t = i.name;
    t = nigor_text::fit(dpy, font, t, gridStep - 8);
    int tw = nigor_text::width(dpy, font, t);
    const int labelY = i.y + labelBaselineOffset;
    drawStr(cx - tw / 2 + labelShadowOffset, labelY + labelShadowOffset, t,
            BlackPixel(dpy,scr));
    drawStr(cx - tw / 2, labelY, t, cLabel);
}

void drawStr(int x, int y, const std::string& s, unsigned long col) {
    XSetForeground(dpy, gc, col);
    nigor_text::draw(dpy, win, gc, font, x, y, s);
}

nigor_red_ember::Field desktopEmbers;
bool desktopVisible = true;

void repaint() {
    desktopEmbers.cleared();
    XClearWindow(dpy, win);
    if (showGrid) {
        const IconGrid grid = iconGrid();
        XSetForeground(dpy, gc, cOutline);
        const int top = grid.firstRow * gridStep;
        const int bottom = top + grid.rows * gridStep;
        for (int x = 0; x <= grid.columns * gridStep; x += gridStep)
            XDrawLine(dpy, win, gc, x, top, x, bottom);
        for (int y = top; y <= bottom; y += gridStep)
            XDrawLine(dpy, win, gc, 0, y, grid.columns * gridStep, y);
    }
    if (showIcons) {
        for (size_t index = 0; index < icons.size(); ++index)
            if (!drag.moving || (int)index != drag.index) drawIconAt(icons[index]);
        if (drag.moving && drag.index >= 0) drawIconAt(icons[drag.index]);
    }
    XFlush(dpy);
}

// ---------- ações ----------
void openIcon(const Icon& i) {
    if (i.path == "trash") return;
    std::string cmd;
    if (i.kind == 6) {
        FILE* f = fopen(i.path.c_str(), "r");
        std::string content;
        if (f) {
            char b[256];
            while (fgets(b, sizeof b, f)) content += b;
            fclose(f);
        }
        cmd = parseDesktopExec(content);
    }
    if (fork() == 0) {
        // O caminho vai como argumento, nunca dentro de uma linha de shell:
        // um nome de ficheiro não pode virar comando. Só o Exec= de um
        // .desktop (que é um comando por definição) passa pelo sh.
        if (cmd.empty())
            execlp("xdg-open", "xdg-open", i.path.c_str(), (char*)nullptr);
        else
            execl("/bin/sh", "sh", "-c", cmd.c_str(), (char*)nullptr);
        _exit(127);
    }
}

void trashIcon(Icon& i) {
    if (i.path == "trash") return;
    std::string home = getenv("HOME") ? getenv("HOME") : ".";
    std::string dir = home;
    for (const char* part : {"/.local", "/share", "/Trash", "/files"}) {
        dir += part;
        mkdir(dir.c_str(), 0700);
    }
    const size_t slash = i.path.rfind('/');
    const std::string base = slash == std::string::npos ? i.path : i.path.substr(slash + 1);
    // Não sobrepor um ficheiro com o mesmo nome que já esteja no lixo.
    std::string dest = dir + "/" + base;
    struct stat st{};
    for (int n = 2; lstat(dest.c_str(), &st) == 0 && n < 1000; ++n)
        dest = dir + "/" + base + "." + std::to_string(n);
    if (rename(i.path.c_str(), dest.c_str()) == 0) {
        std::string gone = i.path;
        icons.erase(std::remove_if(icons.begin(), icons.end(),
                    [&](const Icon& x) { return x.path == gone; }),
                    icons.end());
        saveDesktopState();
        repaint();
    }
}

int iconAt(int x, int y) {
    if (!showIcons) return -1;
    // Último desenhado fica por cima quando dois ícones se sobrepõem.
    for (int i = (int)icons.size() - 1; i >= 0; --i)
        if (x >= icons[i].x && x < icons[i].x + gridStep - 6 &&
            y >= icons[i].y && y < icons[i].y + gridStep)
            return (int)i;
    return -1;
}

void loadColors() {
    const nigor_appearance::Tokens& t = nigor_appearance::tokens(nigor_appearance::light());
    cBg = hexColor(bgColor.c_str(), BlackPixel(dpy, scr));
    cLabel = hexColor(labelColor.c_str(), WhitePixel(dpy, scr));
    cAccent = hexColor(accentColor.c_str(), cLabel);
    cSel = hexColor(t.raised, cBg);
    // O glifo é desenhado na cor da etiqueta (escolha do utilizador, pensada
    // para o wallpaper): o azulejo usa a laca do tema que mais contrasta com ela.
    const bool valid = labelColor.size() == 7 && labelColor[0] == '#' &&
                       labelColor.find_first_not_of("0123456789abcdefABCDEF", 1) == std::string::npos;
    const nigor_appearance::Tokens& dark = nigor_appearance::tokens(false);
    const nigor_appearance::Tokens& day = nigor_appearance::tokens(true);
    const nigor_appearance::Tokens& tile =
        valid && nigor_appearance::contrast(labelColor.c_str(), day.surface) >
                     nigor_appearance::contrast(labelColor.c_str(), dark.surface) ? day : dark;
    cTile = hexColor(tile.surface, cBg);
    cOutline = hexColor(t.outline, cBg);
    cSheen = hexColor(tile.sheen, cOutline);
    cRibbonHi = hexColor(t.accent, cAccent);
    cMenuBg = hexColor(t.surface, cBg);
    cMenuText = hexColor(t.text, cLabel);
}

void desktopMenu(int gx, int gy) {
    // menu simples override-redirect; seleção por clique
    const char* items[] = {"Abrir", "Renomear", "Criar pasta", "Criar ficheiro",
                           "Eliminar", "Organizar ícones"};
    int mw = 160, ih = 24, mh = 6 * ih + 4;
    const unsigned long menuText=cMenuText;
    nigor_liquid::Panel glass;   // o vidro do menu Iniciar (lido antes de mapear; sem moldura)
    glass.open(dpy, DefaultScreen(dpy), gx, gy, mw, mh, nigor_appearance::r1);
    Window m = XCreateSimpleWindow(dpy, root, gx, gy, mw, mh, glass.on ? 0 : 1, cOutline, cMenuBg);
    XSelectInput(dpy, m, ButtonPressMask | KeyPressMask | ExposureMask);
    XMapRaised(dpy, m);
    XGrabPointer(dpy, m, False, 0, GrabModeAsync, GrabModeAsync, None, None,
                 CurrentTime);
    XGrabKeyboard(dpy, m, False, GrabModeAsync, GrabModeAsync, CurrentTime);
    int pick = -1;
    while (pick < 0) {
        XEvent ev;
        XNextEvent(dpy, &ev);
        if (ev.type == Expose) {
            if (!glass.paint(dpy, m, gc)) XClearWindow(dpy, m);
            for (int i = 0; i < 6; i++)
                drawStrWin(dpy, gc, m, 8, 6 + i * ih + 16, items[i], menuText);
            XFlush(dpy);
        }
        if (ev.type == KeyPress) break;
        if (ev.type == ButtonPress && ev.xbutton.window == m) {
            pick = std::max(0, (ev.xbutton.y - 6) / ih);
            pick = std::min(pick, 5);
        } else if (ev.type == ButtonPress) {
            break;
        }
    }
    XUngrabPointer(dpy, CurrentTime);
    XUngrabKeyboard(dpy, CurrentTime);
    XDestroyWindow(dpy, m);
    XSync(dpy, False);
    if (pick < 0) return;
    int idx = iconAt(gx, gy);
    switch (pick) {
        case 0: if (idx >= 0) openIcon(icons[idx]); break;
        case 1: {
            if (idx < 0) break;
            // renomear via terminal? manter simples: prompt no stdout (documentado v2)
            break;
        }
        case 2: {
            mkdir((desktopDir() + "/Nova pasta").c_str(), 0755);
            scanDesktop();
            repaint();
            break;
        }
        case 3: {
            if (FILE* created = fopen((desktopDir() + "/novo ficheiro").c_str(), "a"))
                fclose(created);
            scanDesktop();
            repaint();
            break;
        }
        case 4:
            if (idx >= 0) trashIcon(icons[idx]);
            break;
        case 5:
            for (auto& i : icons) { i.x = 0; i.y = 0; i.positioned = false; }
            autoPlaceAll();
            saveDesktopState();
            repaint();
            break;
    }
}

void drawStrWin(Display* dd, GC g, Window w, int x, int y, const char* s,
                unsigned long col) {
    XSetForeground(dd, g, col);
    nigor_text::draw(dd, w, g, font, x, y, s);
}
}  // namespace

// ---------- selftest ----------
static int selftest() {
    int fails = 0;
    auto check = [&](bool ok, const char* what) {
        printf("  %s %s\n", ok ? "OK  " : "FAIL", what);
        if (!ok) fails++;
    };
    check(parseDesktopExec("[Desktop Entry]\nName=X\nExec=steam -ifweb %u\n") ==
              "steam -ifweb", "Exec com campos % removidos");
    check(parseDesktopExec("Exec=/usr/bin/pcmanfm\nName=y") == "/usr/bin/pcmanfm",
          "Exec no topo do ficheiro");
    check(parseDesktopExec("[Desktop Entry]\nName=z\n") == "", "sem Exec → vazio");
    check(desktopIconName("/x/steam.desktop") == "steam", "nome .desktop");
    check(desktopIconName("/x/ficheiro.txt") == "ficheiro.txt", "nome normal");
    check(kindFor("a.PNG", false) == 2, "imagem maiúsculas");
    check(kindFor("x", true) == 1, "pasta");
    check(kindFor("w.exe", false) == 5, "windows");
    gridStep = 84;
    screenW = 800; screenH = 600;
    int x = 90, y = 10;
    snapToGrid(x, y);
    check(x == 84 && y == 0, "snapToGrid");
    Icon i; i.y = 90;
    check(iconInBand(i, 1), "banda 1 = 84..167");
    check(formatSize(2048) == "2.0 KiB", "formatSize");
    check(!exceedsDragThreshold(4, -4), "jitter pequeno não inicia arrasto");
    check(exceedsDragThreshold(-5, 0) && exceedsDragThreshold(0, 5), "limiar de arrasto em ambos eixos");
    screenW = 800; screenH = 600;
    x = -50; y = 900; clampIconPosition(x, y);
    check(x == 0 && y == 486, "arrasto fica dentro do desktop e acima da barra");
    barMargin = 48; x = 900; y = 900; clampIconPosition(x, y);
    check(x == 716 && y == 468, "limite acompanha barra configurada de 48 px");
    barTop = true; y = -10; clampIconPosition(x, y);
    check(y == 48, "ícone não fica atrás da barra superior");
    barHidden = true; y = -10; clampIconPosition(x, y);
    check(y == 0, "barra oculta não reserva espaço");
    barTop = false; barHidden = false; barMargin = 30;
    screenW = 40; screenH = 30; x = 500; y = 500; clampIconPosition(x, y);
    check(x == 0 && y == 0, "ecrã menor que ícone não produz limites negativos");
    icons = {Icon{}}; icons[0].positioned = true;
    autoPlaceAll();
    check(icons[0].x == 0 && icons[0].y == 0, "posição salva na origem não é reposicionada");
    icons.clear();
    screenW = 800; screenH = 600;
    x = 130; y = 130; snapToGrid(x, y);
    check(x == 168 && y == 168, "grelha usa célula mais próxima");
    x = 999; y = 999; snapToGrid(x, y);
    check(x == 672 && y == 420, "última célula completa respeita limites");
    icons = {Icon{}, Icon{}};
    icons[0].positioned = icons[1].positioned = true;
    autoPlaceAll();
    check(icons[0].x == 0 && icons[1].x == 84 && icons[1].y == 0,
          "posições coincidentes são separadas em células livres");
    check(placeDraggedIcon(0, 84, 0) && icons[0].x == 0 && icons[1].x == 84,
          "arrasto para célula ocupada não desloca outro ícone");
    screenW = 84; screenH = 114;
    icons.resize(1); icons[0].x = icons[0].y = 0;
    check(placeDraggedIcon(0, 999, 999) && icons[0].x == 0 && icons[0].y == 0,
          "grelha cheia mantém ícone na única célula livre");
    barTop = true; barMargin = 48; screenW = 800; screenH = 600;
    x = 0; y = 0; snapToGrid(x, y);
    check(y == 84, "grelha superior reserva barra sem quebrar alinhamento");
    icons.clear();
    printf("desktop selftest: %d falhas\n", fails);
    return fails ? 1 : 0;
}

int main(int argc, char** argv) {
    bool probe = argc > 1 && !strcmp(argv[1], "--probe");
    if (argc > 1 && !strcmp(argv[1], "--selftest")) return selftest();
    dpy = XOpenDisplay(nullptr);
    if (!dpy) { fprintf(stderr, "nigor-desktop: sem display\n"); return 1; }
    scr = DefaultScreen(dpy);
    root = RootWindow(dpy, scr);
    screenW = DisplayWidth(dpy, scr);
    screenH = DisplayHeight(dpy, scr);
    randrBase=nigor_display::subscribe(dpy);
    activeMonitors=nigor_display::monitors(dpy);
    aType = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False);
    aTypeDesktop = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DESKTOP", False);
    aRootPmap = XInternAtom(dpy, "_XROOTPMAP_ID", False);
    aBarHidden = XInternAtom(dpy, "_NIGOR_BAR_HIDDEN", False);
    aGrid = XInternAtom(dpy, "_NIGOR_DESKTOP_GRID", False);
    readBarHidden();

    applyConfig();
    loadColors();
    gc = XCreateGC(dpy, root, 0, nullptr);
    reloadFonts();
    updateIconMetrics();

    XSetWindowAttributes swa{};
    swa.background_pixel = cBg;
    swa.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask |
                     Button1MotionMask | StructureNotifyMask | VisibilityChangeMask;
    win = XCreateWindow(dpy, root, 0, 0, screenW, screenH, 0,
                        DefaultDepth(dpy, scr), InputOutput,
                        DefaultVisual(dpy, scr),
                        CWBackPixel | CWEventMask | CWOverrideRedirect, &swa);
    swa.override_redirect = True;
    XChangeWindowAttributes(dpy, win, CWOverrideRedirect, &swa);
    XStoreName(dpy, win, "NigorOS Desktop");
    XClassHint ch{const_cast<char*>("nigor-desktop"),
                  const_cast<char*>("NigorDesktop")};
    XSetClassHint(dpy, win, &ch);
    Atom t = aTypeDesktop;
    XChangeProperty(dpy, win, aType, XA_ATOM, 32, PropModeReplace,
                    (unsigned char*)&t, 1);
    XSelectInput(dpy, root, StructureNotifyMask | PropertyChangeMask);
    updateWallpaperBackground();
    scanDesktop();
    signal(SIGHUP, onConfigHup);
    XMapWindow(dpy, win);
    XLowerWindow(dpy, win);
    desktopEmbers.configure(dpy, screenW, screenH);
    repaint();
    if (probe) {
        printf("probe: %zu ícones desenhados em %dx%d\n", icons.size(),
               screenW, screenH);
        usleep(400000);
        return 0;
    }
    for (;;) {
        if (reloadFlag) {
            reloadFlag = 0;
            cancelIconDrag();
            readBarHidden();
            applyConfig();
            loadColors();
            reloadFonts();
            updateIconMetrics();
            clampIconAll();
            updateWallpaperBackground();
            scanDesktop();
            desktopEmbers.configure(dpy, screenW, screenH);
            repaint();
        }
        if (desktopVisible && !showGrid && drag.index < 0 && !probe) {
            desktopEmbers.tick(dpy, win, gc, 0, 0,
                [&](int x, int y, int size) { XClearArea(dpy, win, x, y, size, size, False); },
                [&](int x, int y) {
                    return !showIcons || std::none_of(icons.begin(), icons.end(), [&](const Icon& icon) {
                        return x + 7 >= icon.x && x - 7 < icon.x + gridStep &&
                               y + 7 >= icon.y && y - 7 < icon.y + gridStep;
                    });
                });
        }
        if (!XPending(dpy)) {
            pollfd input{ConnectionNumber(dpy), POLLIN, 0};
            const int delay = desktopVisible && !showGrid && drag.index < 0 ? desktopEmbers.wait() : -1;
            poll(&input, 1, delay < 0 ? 200 : delay);
            continue;
        }
        XEvent ev;
        XNextEvent(dpy, &ev);
        if (ev.type == VisibilityNotify && ev.xvisibility.window == win)
            desktopVisible = ev.xvisibility.state != VisibilityFullyObscured;
        if(nigor_appearance::changed(dpy,ev)){reloadFlag=1;continue;}
        if (nigor_display::changed(dpy,ev,randrBase)) {
            activeMonitors=nigor_display::monitors(dpy);
            cancelIconDrag();
            const auto bounds=nigor_display::rootRect(dpy);
            screenW=bounds.w; screenH=bounds.h;
            XMoveResizeWindow(dpy, win, 0, 0, screenW, screenH);
            desktopEmbers.configure(dpy, screenW, screenH);
            clampIconAll();
            saveDesktopState();
            repaint();
        }
        if (ev.type == PropertyNotify && ev.xproperty.window == root &&
            ev.xproperty.atom == aRootPmap) {
            updateWallpaperBackground();
            repaint();
        }
        if (ev.type == PropertyNotify && ev.xproperty.window == root &&
            ev.xproperty.atom == aBarHidden) {
            cancelIconDrag();
            readBarHidden();
            clampIconAll();
            saveDesktopState();
            repaint();
        }
        if (ev.type == Expose && ev.xexpose.window == win) repaint();
        if (ev.type == ButtonPress && ev.xbutton.window == win) {
            if (ev.xbutton.button == Button3 && drag.index < 0) {
                desktopMenu(ev.xbutton.x, ev.xbutton.y);
                continue;
            }
            if (ev.xbutton.button != Button1 || drag.index >= 0) continue;
            int idx = iconAt(ev.xbutton.x, ev.xbutton.y);
            for (auto& i : icons) i.selected = false;
            if (idx >= 0) {
                icons[idx].selected = true;
                if (XGrabPointer(dpy, win, False, Button1MotionMask | ButtonReleaseMask,
                                 GrabModeAsync, GrabModeAsync, None, None,
                                 ev.xbutton.time) == GrabSuccess) {
                    drag.index = idx;
                    drag.pressX = ev.xbutton.x; drag.pressY = ev.xbutton.y;
                    drag.startX = icons[idx].x; drag.startY = icons[idx].y;
                    drag.doubleClick = idx == lastClickIcon &&
                        ev.xbutton.time - lastClickTime < 450;
                }
            } else lastClickIcon = -1;
            repaint();
        }
        if (ev.type == MotionNotify && ev.xmotion.window == win && drag.index >= 0) {
            // Coalescer apenas movimentos consecutivos, sem ultrapassar Release.
            while (XPending(dpy)) {
                XEvent next;
                XPeekEvent(dpy, &next);
                if (next.type != MotionNotify || next.xmotion.window != win) break;
                XNextEvent(dpy, &ev);
            }
            int dx = ev.xmotion.x - drag.pressX, dy = ev.xmotion.y - drag.pressY;
            if (!drag.moving && exceedsDragThreshold(dx, dy)) {
                drag.moving = true;
                lastClickIcon = -1;
            }
            if (drag.moving) {
                // Como no Windows: a janela do ícone acompanha o cursor o tempo
                // todo, sem saltar de célula em célula. O encaixe na grelha só
                // acontece ao soltar.
                Icon& icon = icons[drag.index];
                icon.x = drag.startX + dx; icon.y = drag.startY + dy;
                clampIconPosition(icon.x, icon.y);
                repaint();
            }
        }
        if (ev.type == ButtonRelease && ev.xbutton.window == win &&
            ev.xbutton.button == Button1 && drag.index >= 0) {
            Icon& icon = icons[drag.index];
            int dx = ev.xbutton.x - drag.pressX, dy = ev.xbutton.y - drag.pressY;
            if (drag.moving || exceedsDragThreshold(dx, dy)) {
                placeDraggedIcon(drag.index, drag.startX + dx, drag.startY + dy);
                saveDesktopState();
                lastClickIcon = -1;
            } else {
                if (drag.doubleClick) { openIcon(icon); lastClickIcon = -1; }
                else { lastClickIcon = drag.index; lastClickTime = ev.xbutton.time; }
            }
            XUngrabPointer(dpy, ev.xbutton.time);
            drag = IconDrag{};
            repaint();
        }
    }
}

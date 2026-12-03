// nigor-capture — ferramenta de captura de ecrã do NigorOS.
//
//   nigor-capture                    abre a ferramenta (modo região)
//   nigor-capture region             seleção retangular com sobreposição
//   nigor-capture window             janela sob o rato (com atraso de 1 s)
//   nigor-capture full               ecrã inteiro
//   nigor-capture region --delay 3   conta 3 s antes de mostrar a sobreposição
//   nigor-capture editor FICHEIRO    abre o editor
//   nigor-capture --selftest         lógica pura, sem X
//
// Sem dependências além de Xlib e zlib. O PNG é escrito diretamente (sem scrot,
// sem ImageMagick) para não acrescentar processos nem pacotes.

#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/cursorfont.h>

#include <zlib.h>

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <cerrno>
#include <thread>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>
#include <pwd.h>

namespace {

struct Image {
    int w = 0, h = 0;
    std::vector<unsigned int> px;  // 0xAARRGGBB
    bool ok() const { return w > 0 && h > 0 && px.size() == (size_t)w * h; }
    unsigned int at(int x, int y) const {
        if (!ok() || x < 0 || y < 0 || x >= w || y >= h) return 0;
        return px[(size_t)y * w + x];
    }
};

Display* dpy = nullptr;
int scr = 0;
Window root = 0;
GC gc = 0;
XFontStruct* font = nullptr;
int rootW = 0, rootH = 0;

unsigned int cBack = 0, cText = 0, cAccent = 0xff8b0000;

// ------------------------------------------------------------------ utilidades
unsigned long allocColor(const char* hex, unsigned long fallback) {
    XColor c{};
    if (XParseColor(dpy, DefaultColormap(dpy, scr), hex, &c) &&
        XAllocColor(dpy, DefaultColormap(dpy, scr), &c))
        return c.pixel;
    return fallback;
}

Image grab(Drawable d, int x, int y, int w, int h) {
    Image out;
    if (w <= 0 || h <= 0) return out;
    XImage* xi = XGetImage(dpy, d, x, y, w, h, AllPlanes, ZPixmap);
    if (!xi) return out;
    out.w = w; out.h = h;
    out.px.resize((size_t)w * h);
    // Converte para 0xAARRGGBB com as máscaras reais do visual.
    const unsigned long rm = xi->red_mask, gm = xi->green_mask, bm = xi->blue_mask;
    auto shiftOf = [](unsigned long m) { int s = 0; while (m && !(m & 1)) { m >>= 1; ++s; } return s; };
    auto bitsOf = [](unsigned long m) { int b = 0; while (m) { b += (int)(m & 1); m >>= 1; } return b; };
    const int rs = shiftOf(rm), gs = shiftOf(gm), bs = shiftOf(bm);
    const int rb = bitsOf(rm), gb = bitsOf(gm), bb = bitsOf(bm);
    for (int yy = 0; yy < h; ++yy)
        for (int xx = 0; xx < w; ++xx) {
            const unsigned long p = XGetPixel(xi, xx, yy);
            auto scale = [](unsigned long v, int bits) {
                if (bits <= 0) return 0UL;
                if (bits == 8) return v;
                unsigned long m = (1UL << bits) - 1;
                return ((v & m) * 255UL) / m;
            };
            const unsigned int r = (unsigned int)scale(p >> rs, rb);
            const unsigned int g = (unsigned int)scale(p >> gs, gb);
            const unsigned int b = (unsigned int)scale(p >> bs, bb);
            out.px[(size_t)yy * w + xx] = 0xff000000u | (r << 16) | (g << 8) | b;
        }
    XDestroyImage(xi);
    return out;
}

void blend(unsigned int& dst, unsigned int src, int alpha /*0..255*/) {
    const unsigned int sr = (src >> 16) & 0xff, sg = (src >> 8) & 0xff, sb = src & 0xff;
    const unsigned int dr = (dst >> 16) & 0xff, dg = (dst >> 8) & 0xff, db = dst & 0xff;
    const unsigned int r = (sr * alpha + dr * (255 - alpha)) / 255;
    const unsigned int g = (sg * alpha + dg * (255 - alpha)) / 255;
    const unsigned int b = (sb * alpha + db * (255 - alpha)) / 255;
    dst = 0xff000000u | (r << 16) | (g << 8) | b;
}

// ------------------------------------------------------------------ PNG
unsigned int crcTable[256];
bool crcReady = false;
void initCrc() {
    if (crcReady) return;
    for (unsigned int n = 0; n < 256; ++n) {
        unsigned int c = n;
        for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xedb88320u ^ (c >> 1) : c >> 1;
        crcTable[n] = c;
    }
    crcReady = true;
}

unsigned int crc32buf(const unsigned char* buf, size_t len) {
    initCrc();
    unsigned int c = 0xffffffffu;
    for (size_t i = 0; i < len; ++i) c = crcTable[(c ^ buf[i]) & 0xff] ^ (c >> 8);
    return c ^ 0xffffffffu;
}

void be32(std::vector<unsigned char>& v, unsigned int x) {
    v.push_back((unsigned char)(x >> 24));
    v.push_back((unsigned char)(x >> 16));
    v.push_back((unsigned char)(x >> 8));
    v.push_back((unsigned char)x);
}

void chunk(std::vector<unsigned char>& out, const char* type,
           const std::vector<unsigned char>& data) {
    be32(out, (unsigned int)data.size());
    std::vector<unsigned char> body(type, type + 4);
    body.insert(body.end(), data.begin(), data.end());
    out.insert(out.end(), body.begin(), body.end());
    be32(out, crc32buf(body.data(), body.size()));
}

bool writePng(const std::string& path, const Image& img) {
    if (!img.ok()) return false;
    std::vector<unsigned char> raw;
    raw.reserve((size_t)img.h * (img.w * 4 + 1));
    for (int y = 0; y < img.h; ++y) {
        raw.push_back(0);  // filtro None
        for (int x = 0; x < img.w; ++x) {
            const unsigned int p = img.px[(size_t)y * img.w + x];
            raw.push_back((unsigned char)((p >> 16) & 0xff));
            raw.push_back((unsigned char)((p >> 8) & 0xff));
            raw.push_back((unsigned char)(p & 0xff));
            raw.push_back((unsigned char)((p >> 24) & 0xff));
        }
    }
    uLongf bound = compressBound((uLong)raw.size());
    std::vector<unsigned char> z(bound);
    if (compress2(z.data(), &bound, raw.data(), (uLong)raw.size(), 6) != Z_OK) return false;
    z.resize(bound);

    std::vector<unsigned char> out = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    std::vector<unsigned char> ihdr;
    be32(ihdr, (unsigned int)img.w);
    be32(ihdr, (unsigned int)img.h);
    ihdr.push_back(8);  // bit depth
    ihdr.push_back(6);  // RGBA
    ihdr.push_back(0); ihdr.push_back(0); ihdr.push_back(0);
    chunk(out, "IHDR", ihdr);
    chunk(out, "IDAT", z);
    chunk(out, "IEND", {});
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    const size_t n = fwrite(out.data(), 1, out.size(), f);
    fclose(f);
    return n == out.size();
}

// Leitor mínimo de PNG (RGBA/RGB, 8 bits) para o editor abrir o ficheiro real.
bool readPng(const std::string& path, Image& out) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    std::vector<unsigned char> buf;
    unsigned char tmp[8192];
    size_t n;
    while ((n = fread(tmp, 1, sizeof tmp, f)) > 0) buf.insert(buf.end(), tmp, tmp + n);
    fclose(f);
    if (buf.size() < 8 || buf[0] != 0x89 || buf[1] != 'P') return false;
    size_t pos = 8;
    int w = 0, h = 0, depth = 0, ctype = 0;
    std::vector<unsigned char> idat;
    auto rd32 = [&](size_t at) {
        return ((unsigned int)buf[at] << 24) | ((unsigned int)buf[at+1] << 16) |
               ((unsigned int)buf[at+2] << 8) | buf[at+3];
    };
    while (pos + 8 <= buf.size()) {
        const unsigned int len = rd32(pos);
        const std::string type((const char*)&buf[pos+4], 4);
        pos += 8;
        if (pos + len + 4 > buf.size()) return false;
        if (type == "IHDR" && len >= 13) {
            w = (int)rd32(pos); h = (int)rd32(pos+4);
            depth = buf[pos+8]; ctype = buf[pos+9];
        } else if (type == "IDAT") {
            idat.insert(idat.end(), buf.begin() + pos, buf.begin() + pos + len);
        } else if (type == "IEND") break;
        pos += len + 4;
    }
    if (w <= 0 || h <= 0 || depth != 8) return false;
    const int ch = (ctype == 6) ? 4 : (ctype == 2 ? 3 : 0);
    if (!ch) return false;
    std::vector<unsigned char> raw((size_t)h * (w * ch + 1));
    uLongf rawLen = (uLongf)raw.size();
    if (uncompress(raw.data(), &rawLen, idat.data(), (uLong)idat.size()) != Z_OK) return false;
    out.w = w; out.h = h;
    out.px.assign((size_t)w * h, 0xff000000u);
    std::vector<unsigned char> prev((size_t)w * ch, 0), cur((size_t)w * ch, 0);
    const int stride = w * ch;
    for (int y = 0; y < h; ++y) {
        if (rawLen < (uLong)((size_t)(y + 1) * (stride + 1))) return false;
        const unsigned char* row = &raw[(size_t)y * (stride + 1)];
        const int filter = row[0];
        for (int i = 0; i < stride; ++i) {
            const int a = i >= ch ? cur[i - ch] : 0;
            const int b = prev[i];
            const int c = i >= ch ? prev[i - ch] : 0;
            int v = row[1 + i];
            if (filter == 1) v += a;
            else if (filter == 2) v += b;
            else if (filter == 3) v += (a + b) / 2;
            else if (filter == 4) {
                const int p = a + b - c;
                const int pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
                v += (pa <= pb && pa <= pc) ? a : (pb <= pc ? b : c);
            }
            cur[i] = (unsigned char)(v & 0xff);
        }
        for (int x = 0; x < w; ++x) {
            const unsigned char* p = &cur[x * ch];
            const unsigned int a = (ch == 4) ? p[3] : 255;
            out.px[(size_t)y * w + x] = (a << 24) | (p[0] << 16) | (p[1] << 8) | p[2];
        }
        prev.swap(cur);
    }
    return out.ok();
}

// ------------------------------------------------------------------ destino
std::string homeDir() {
    const char* h = getenv("HOME");
    if (h && *h) return h;
    struct passwd* pw = getpwuid(getuid());
    return pw && pw->pw_dir ? pw->pw_dir : "/tmp";
}

std::string captureDir() {
    // Preferir XDG (Imagens/Capturas de ecrã), com fallback estável.
    std::string base;
    const char* xdg = getenv("XDG_PICTURES_DIR");
    if (xdg && *xdg) base = xdg;
    if (base.empty()) {
        const std::string cfg = homeDir() + "/.config/user-dirs.dirs";
        FILE* f = fopen(cfg.c_str(), "r");
        if (f) {
            char line[1024];
            while (fgets(line, sizeof line, f)) {
                if (strncmp(line, "XDG_PICTURES_DIR=", 17) == 0) {
                    std::string v(line + 17);
                    while (!v.empty() && (v.back() == '\n' || v.back() == '"')) v.pop_back();
                    if (v.size() > 1 && v.front() == '"') v.erase(0, 1);
                    const std::string tok = "$HOME";
                    const size_t at = v.find(tok);
                    if (at != std::string::npos) v.replace(at, tok.size(), homeDir());
                    base = v;
                    break;
                }
            }
            fclose(f);
        }
    }
    if (base.empty()) base = homeDir() + "/Pictures";
    return base + "/Capturas de ecrã";
}

// Cria o caminho inteiro (Imagens/Capturas de ecrã), não só a última pasta.
bool ensureDir(const std::string& dir) {
    struct stat st{};
    if (stat(dir.c_str(), &st) == 0) return S_ISDIR(st.st_mode);
    const size_t slash = dir.find_last_of('/');
    if (slash != std::string::npos && slash > 0 && !ensureDir(dir.substr(0, slash))) return false;
    return mkdir(dir.c_str(), 0755) == 0 || errno == EEXIST;
}

std::string stampName(const char* suffix = "") {
    char buf[64];
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
    localtime_r(&t, &tm);
    strftime(buf, sizeof buf, "%Y-%m-%d_%H-%M-%S", &tm);
    return std::string("Captura_") + buf + suffix + ".png";
}

// ------------------------------------------------------------------ notificação
void notify(const std::string& path) {
    // notify-send mostra a miniatura com -i e usa o daemon de sessão (nigor-notify).
    std::string cmd = "notify-send -a NigorOS -u low -t 6000 -i '" + path +
                      "' 'Captura de ecrã guardada' '" + path + "'";
    if (system(("command -v notify-send >/dev/null 2>&1 && " + cmd).c_str()) != 0) {
        fprintf(stderr, "nigor-capture: notificação indisponível\n");
    }
}

void copyToClipboard(const std::string& path) {
    if (system(("command -v xclip >/dev/null 2>&1 && xclip -selection clipboard -t image/png -i '" +
                path + "' >/dev/null 2>&1").c_str()) != 0)
        fprintf(stderr, "nigor-capture: sem xclip; captura não copiada\n");
}

// Uma captura interrompida por sinal (fim de sessão, kill) deixava
// _NIGOR_BAR_HOLD publicado: a barra ficava sem auto-hide para sempre e a raiz
// dizia que havia um popup aberto. Estes dois globais permitem limpar no sinal.
Window gOverlayWin = None;
Atom gHoldAtom = None;
void releaseOnSignal(int sig) {
    if (dpy && gHoldAtom) {
        XUngrabPointer(dpy, CurrentTime);
        XUngrabKeyboard(dpy, CurrentTime);
        XDeleteProperty(dpy, DefaultRootWindow(dpy), gHoldAtom);
        XSync(dpy, False);
        XCloseDisplay(dpy);
    }
    _exit(sig == 0 ? 0 : 128 + sig);
}

// ------------------------------------------------------------------ seleção
struct Rect { int x = 0, y = 0, w = 0, h = 0; };

// "None" é um macro do Xlib (0L): o enumerador tem de usar outro nome.
enum class DragMode { Idle, New, Move, ResizeL, ResizeR, ResizeT, ResizeB,
                      ResizeTL, ResizeTR, ResizeBL, ResizeBR };

int nearEdge(const Rect& r, int x, int y) {
    const int m = 8;
    const bool inL = std::abs(x - r.x) <= m;
    const bool inR = std::abs(x - (r.x + r.w)) <= m;
    const bool inT = std::abs(y - r.y) <= m;
    const bool inB = std::abs(y - (r.y + r.h)) <= m;
    const bool inX = x >= r.x - m && x <= r.x + r.w + m;
    const bool inY = y >= r.y - m && y <= r.y + r.h + m;
    if (inL && inT) return 1;
    if (inR && inT) return 2;
    if (inL && inB) return 3;
    if (inR && inB) return 4;
    if (inL && inY) return 5;
    if (inR && inY) return 6;
    if (inT && inX) return 7;
    if (inB && inX) return 8;
    return 0;
}

void drawOverlay(Window win, Pixmap dark, Pixmap bright, const Rect& sel, bool hasSel,
                 const std::string& hint, int mx, int my) {
    XCopyArea(dpy, dark, win, gc, 0, 0, rootW, rootH, 0, 0);
    if (hasSel && sel.w > 0 && sel.h > 0) {
        XCopyArea(dpy, bright, win, gc, sel.x, sel.y, sel.w, sel.h, sel.x, sel.y);
        XSetForeground(dpy, gc, cAccent);
        XSetLineAttributes(dpy, gc, 2, LineSolid, CapButt, JoinMiter);
        XDrawRectangle(dpy, win, gc, sel.x, sel.y, sel.w, sel.h);
        // pegas de redimensionamento
        const int hs = 6;
        const int xs[3] = {sel.x, sel.x + sel.w / 2, sel.x + sel.w};
        const int ys[3] = {sel.y, sel.y + sel.h / 2, sel.y + sel.h};
        XSetForeground(dpy, gc, cAccent);
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) {
                if (i == 1 && j == 1) continue;
                XFillRectangle(dpy, win, gc, xs[i] - hs / 2, ys[j] - hs / 2, hs, hs);
            }
        char dims[96];
        snprintf(dims, sizeof dims, "%d x %d", sel.w, sel.h);
        const int w = XTextWidth(font, dims, (int)strlen(dims));
        int ty = sel.y - 10;
        if (ty < font->ascent + 4) ty = sel.y + 18;
        XSetForeground(dpy, gc, cBack);
        XFillRectangle(dpy, win, gc, sel.x, ty - font->ascent - 3, w + 10,
                       font->ascent + font->descent + 6);
        XSetForeground(dpy, gc, cText);
        XDrawString(dpy, win, gc, sel.x + 5, ty, dims, (int)strlen(dims));
    } else if (hasSel) {
        XSetForeground(dpy, gc, cAccent);
        XDrawLine(dpy, win, gc, mx - 12, my, mx + 12, my);
        XDrawLine(dpy, win, gc, mx, my - 12, mx, my + 12);
    }
    if (!hint.empty()) {
        const int w = XTextWidth(font, hint.c_str(), (int)hint.size());
        const int bx = (rootW - w) / 2 - 16, by = 24;
        XSetForeground(dpy, gc, cBack);
        XFillRectangle(dpy, win, gc, bx, by, w + 32, font->ascent + font->descent + 18);
        XSetForeground(dpy, gc, cText);
        XDrawString(dpy, win, gc, bx + 16, by + font->ascent + 9, hint.c_str(),
                    (int)hint.size());
    }
    XFlush(dpy);
}

Pixmap pixmapFrom(const Image& img, Drawable ref) {
    if (!img.ok()) return None;
    Pixmap pm = XCreatePixmap(dpy, ref, img.w, img.h, DefaultDepth(dpy, scr));
    XImage* xi = XCreateImage(dpy, DefaultVisual(dpy, scr), DefaultDepth(dpy, scr),
                              ZPixmap, 0, nullptr, img.w, img.h, 32, 0);
    if (!xi) return pm;
    xi->data = (char*)calloc((size_t)xi->bytes_per_line * img.h, 1);
    if (!xi->data) { XDestroyImage(xi); return pm; }
    for (int y = 0; y < img.h; ++y)
        for (int x = 0; x < img.w; ++x) {
            const unsigned int p = img.px[(size_t)y * img.w + x];
            XPutPixel(xi, x, y, ((p >> 16) & 0xff) << 16 | ((p >> 8) & 0xff) << 8 | (p & 0xff));
        }
    XPutImage(dpy, pm, gc, xi, 0, 0, 0, 0, img.w, img.h);
    XDestroyImage(xi);
    return pm;
}

// Recorte para uma imagem nova. Quem chama pode passar a mesma imagem como origem e destino
// (selectRegion(shot, d, shot)): antes, escrever no destino mudava a largura da origem a meio da
// cópia — as capturas de zona saíam inclinadas ou totalmente transparentes.
Image cropOf(const Image& src, int x0, int y0, int w, int h) {
    Image res;
    if (w <= 0 || h <= 0) return res;
    res.w = w; res.h = h;
    res.px.resize((size_t)w * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) res.px[(size_t)y * w + x] = src.at(x0 + x, y0 + y);
    return res;
}

bool selectRegion(Image& screen, int delaySeconds, Image& out) {
    if (delaySeconds > 0) std::this_thread::sleep_for(std::chrono::seconds(delaySeconds));
    screen = grab(root, 0, 0, rootW, rootH);
    if (!screen.ok()) { fprintf(stderr, "nigor-capture: falha ao ler o ecrã\n"); return false; }

    Image dark = screen;
    for (auto& p : dark.px) blend(p, 0x00000000u, 110);

    XSetWindowAttributes swa{};
    swa.override_redirect = True;
    swa.background_pixel = BlackPixel(dpy, scr);
    swa.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask |
                     PointerMotionMask | KeyPressMask | StructureNotifyMask;
    Window win = XCreateWindow(dpy, root, 0, 0, rootW, rootH, 0, DefaultDepth(dpy, scr),
                               InputOutput, DefaultVisual(dpy, scr),
                               CWOverrideRedirect | CWBackPixel | CWEventMask, &swa);
    XStoreName(dpy, win, "Captura de ecrã");
    XClassHint ch{const_cast<char*>("nigor-capture"), const_cast<char*>("NigorCapture")};
    XSetClassHint(dpy, win, &ch);
    Pixmap darkPm = pixmapFrom(dark, win);
    Pixmap brightPm = pixmapFrom(screen, win);
    Cursor cursor = XCreateFontCursor(dpy, XC_crosshair);

    // Reservar a barra enquanto a sobreposição existir.
    const Atom aHold = XInternAtom(dpy, "_NIGOR_BAR_HOLD", False);
    unsigned long holdVal = (unsigned long)win;
    XChangeProperty(dpy, root, aHold, XA_WINDOW, 32, PropModeReplace,
                    (unsigned char*)&holdVal, 1);

    XMapRaised(dpy, win);
    const int grabPointer = XGrabPointer(dpy, win, False, ButtonPressMask | ButtonReleaseMask |
                                        PointerMotionMask, GrabModeAsync, GrabModeAsync,
                                        win, cursor, CurrentTime);
    const int grabKeyboard = XGrabKeyboard(dpy, win, False, GrabModeAsync, GrabModeAsync,
                                          CurrentTime);
    if (grabPointer != GrabSuccess || grabKeyboard != GrabSuccess)
        fprintf(stderr, "nigor-capture: grabs parciais (ptr=%d kbd=%d)\n", grabPointer, grabKeyboard);

    // O teclado pode chegar por foco mesmo que o grab falhe (outro cliente com
    // grab activo, por exemplo). Sem isto o Esc não fazia nada.
    XSetInputFocus(dpy, win, RevertToPointerRoot, CurrentTime);
    XSync(dpy, False);
    gOverlayWin = win;
    gHoldAtom = aHold;
    for (const int sig : {SIGINT, SIGTERM, SIGHUP}) std::signal(sig, releaseOnSignal);

    Rect sel{};
    bool hasSel = false, dragging = false, done = false, cancelled = false;
    DragMode mode = DragMode::Idle;
    int startX = 0, startY = 0, mx = rootW / 2, my = rootH / 2;
    const std::string hint = "Arrasta para selecionar  ·  Enter confirma  ·  Esc cancela";

    drawOverlay(win, darkPm, brightPm, sel, false, hint, mx, my);
    while (!done && !cancelled) {
        XEvent ev;
        XNextEvent(dpy, &ev);
        if (ev.type == Expose) {
            drawOverlay(win, darkPm, brightPm, sel, hasSel, sel.w > 4 ? "" : hint, mx, my);
        } else if (ev.type == MotionNotify) {
            mx = ev.xmotion.x; my = ev.xmotion.y;
            if (dragging) {
                if (mode == DragMode::New) {
                    sel.x = std::min(startX, mx);
                    sel.y = std::min(startY, my);
                    sel.w = std::abs(mx - startX);
                    sel.h = std::abs(my - startY);
                } else if (mode == DragMode::Move) {
                    sel.x += mx - startX; sel.y += my - startY;
                    startX = mx; startY = my;
                } else {
                    int l = sel.x, t = sel.y, r = sel.x + sel.w, b = sel.y + sel.h;
                    if (mode == DragMode::ResizeL || mode == DragMode::ResizeTL ||
                        mode == DragMode::ResizeBL) l = mx;
                    if (mode == DragMode::ResizeR || mode == DragMode::ResizeTR ||
                        mode == DragMode::ResizeBR) r = mx;
                    if (mode == DragMode::ResizeT || mode == DragMode::ResizeTL ||
                        mode == DragMode::ResizeTR) t = my;
                    if (mode == DragMode::ResizeB || mode == DragMode::ResizeBL ||
                        mode == DragMode::ResizeBR) b = my;
                    sel.x = std::min(l, r); sel.y = std::min(t, b);
                    sel.w = std::abs(r - l); sel.h = std::abs(b - t);
                }
                sel.x = std::max(0, std::min(sel.x, rootW - 1));
                sel.y = std::max(0, std::min(sel.y, rootH - 1));
                sel.w = std::min(sel.w, rootW - sel.x);
                sel.h = std::min(sel.h, rootH - sel.y);
                hasSel = true;
            }
            drawOverlay(win, darkPm, brightPm, sel, hasSel, "", mx, my);
        } else if (ev.type == ButtonPress && ev.xbutton.button == Button1) {
            startX = ev.xbutton.x; startY = ev.xbutton.y;
            const int edge = hasSel ? nearEdge(sel, startX, startY) : 0;
            if (hasSel && edge) {
                mode = (DragMode)(5 + edge - 1);  // 1..4 cantos -> TL..BR
                if (edge == 1) mode = DragMode::ResizeTL;
                if (edge == 2) mode = DragMode::ResizeTR;
                if (edge == 3) mode = DragMode::ResizeBL;
                if (edge == 4) mode = DragMode::ResizeBR;
                if (edge == 5) mode = DragMode::ResizeL;
                if (edge == 6) mode = DragMode::ResizeR;
                if (edge == 7) mode = DragMode::ResizeT;
                if (edge == 8) mode = DragMode::ResizeB;
            } else if (hasSel && startX > sel.x && startX < sel.x + sel.w &&
                       startY > sel.y && startY < sel.y + sel.h) {
                mode = DragMode::Move;
            } else {
                mode = DragMode::New;
                sel = Rect{startX, startY, 0, 0};
                hasSel = true;
            }
            dragging = true;
        } else if (ev.type == ButtonRelease && ev.xbutton.button == Button1) {
            dragging = false;
            if (mode == DragMode::New && sel.w > 4 && sel.h > 4) { done = true; }
            else if (mode != DragMode::New && sel.w > 4 && sel.h > 4) { /* ajustar até Enter */ }
            drawOverlay(win, darkPm, brightPm, sel, hasSel, sel.w > 4 ? "" : hint, mx, my);
        } else if (ev.type == KeyPress) {
            const KeySym ks = XLookupKeysym(&ev.xkey, 0);
            if (ks == XK_Escape) cancelled = true;
            else if (ks == XK_Return && sel.w > 4 && sel.h > 4) done = true;
        }
    }

    XUngrabPointer(dpy, CurrentTime);
    XUngrabKeyboard(dpy, CurrentTime);
    XDeleteProperty(dpy, root, aHold);
    XDestroyWindow(dpy, win);
    XFreePixmap(dpy, darkPm);
    XFreePixmap(dpy, brightPm);
    XFreeCursor(dpy, cursor);
    XFlush(dpy);
    if (cancelled) return false;

    out = cropOf(screen, sel.x, sel.y, sel.w, sel.h);
    return out.ok();
}

bool captureWindow(Image& out) {
    std::this_thread::sleep_for(std::chrono::milliseconds(900));
    Window rr = None, child = None;
    int rx = 0, ry = 0, wx = 0, wy = 0;
    unsigned int mask = 0;
    if (!XQueryPointer(dpy, root, &rr, &child, &rx, &ry, &wx, &wy, &mask) || child == None) {
        fprintf(stderr, "nigor-capture: sem janela sob o rato\n");
        return false;
    }
    XWindowAttributes at{};
    if (!XGetWindowAttributes(dpy, child, &at)) return false;
    int ax = 0, ay = 0; Window tmp = None;
    XTranslateCoordinates(dpy, child, root, 0, 0, &ax, &ay, &tmp);
    out = grab(root, ax, ay, at.width, at.height);
    return out.ok();
}

// ------------------------------------------------------------------ editor
struct Stroke { std::vector<std::pair<int,int>> pts; int color; int width; };

void drawImage(Window win, const Image& img, int zoom, int offX, int offY,
               const std::vector<Stroke>& strokes) {
    XSetForeground(dpy, gc, allocColor("#171923", BlackPixel(dpy, scr)));
    XFillRectangle(dpy, win, gc, 0, 0, 20000, 20000);
    for (int y = 0; y < img.h; ++y)
        for (int x = 0; x < img.w; ++x) {
            const unsigned int p = img.px[(size_t)y * img.w + x];
            XSetForeground(dpy, gc, ((p >> 16) & 0xff) << 16 | ((p >> 8) & 0xff) << 8 | (p & 0xff));
            XFillRectangle(dpy, win, gc, offX + x * zoom, offY + y * zoom, zoom, zoom);
        }
    for (const auto& s : strokes) {
        XSetForeground(dpy, gc, s.color);
        XSetLineAttributes(dpy, gc, s.width, LineSolid, CapRound, JoinRound);
        for (size_t i = 1; i < s.pts.size(); ++i)
            XDrawLine(dpy, win, gc, offX + s.pts[i-1].first * zoom, offY + s.pts[i-1].second * zoom,
                      offX + s.pts[i].first * zoom, offY + s.pts[i].second * zoom);
    }
    XFlush(dpy);
}

void bakeStrokes(Image& img, const std::vector<Stroke>& strokes) {
    for (const auto& s : strokes) {
        for (size_t i = 1; i < s.pts.size(); ++i) {
            int x0 = s.pts[i-1].first, y0 = s.pts[i-1].second;
            int x1 = s.pts[i].first, y1 = s.pts[i].second;
            const int dx = std::abs(x1 - x0), dy = std::abs(y1 - y0);
            const int steps = std::max(1, std::max(dx, dy));
            for (int k = 0; k <= steps; ++k) {
                const int x = x0 + (x1 - x0) * k / steps;
                const int y = y0 + (y1 - y0) * k / steps;
                for (int oy = -s.width / 2; oy <= s.width / 2; ++oy)
                    for (int ox = -s.width / 2; ox <= s.width / 2; ++ox) {
                        const int px = x + ox, py = y + oy;
                        if (px < 0 || py < 0 || px >= img.w || py >= img.h) continue;
                        if (s.width > 3) blend(img.px[(size_t)py * img.w + px], s.color, 90);
                        else img.px[(size_t)py * img.w + px] = s.color;
                    }
            }
        }
    }
}

int runEditor(Image& img, const std::string& sourcePath) {
    const int winW = 1100, winH = 760;
    XSetWindowAttributes swa{};
    swa.event_mask = ExposureMask | KeyPressMask | ButtonPressMask |
                     ButtonReleaseMask | PointerMotionMask | StructureNotifyMask;
    swa.background_pixel = allocColor("#171923", BlackPixel(dpy, scr));
    Window win = XCreateWindow(dpy, root, 80, 60, winW, winH, 0, DefaultDepth(dpy, scr),
                               InputOutput, DefaultVisual(dpy, scr),
                               CWBackPixel | CWEventMask, &swa);
    XStoreName(dpy, win, "NigorOS — Captura de ecrã");
    XClassHint ch{const_cast<char*>("nigor-capture"), const_cast<char*>("NigorCapture")};
    XSetClassHint(dpy, win, &ch);
    XMapWindow(dpy, win);
    XSetInputFocus(dpy, win, RevertToPointerRoot, CurrentTime);

    int zoom = std::max(1, std::min(winW / std::max(1, img.w), winH / std::max(1, img.h)));
    if (zoom < 1) zoom = 1;
    std::vector<Stroke> strokes, redo;
    int penColor = 0xffff3b30, penWidth = 3;
    bool marker = false, drawing = false;
    int offX = 10, offY = 40;

    for (;;) {
        XEvent ev;
        XNextEvent(dpy, &ev);
        if (ev.type == Expose) {
            drawImage(win, img, zoom, offX, offY, strokes);
            XSetForeground(dpy, gc, allocColor("#8b0000", cAccent));
            XFillRectangle(dpy, win, gc, 0, 0, winW, 32);
            XSetForeground(dpy, gc, allocColor("#ffffff", cText));
            const std::string bar = "Penna P | Marcador M | Undo U | Redo R | Zoom +/- | Guardar S | Copiar C | Esc";
            XDrawString(dpy, win, gc, 10, 21, bar.c_str(), (int)bar.size());
            XFlush(dpy);
        } else if (ev.type == ButtonPress && ev.xbutton.button == Button1) {
            drawing = true;
            strokes.push_back(Stroke{{{(ev.xbutton.x - offX) / zoom, (ev.xbutton.y - offY) / zoom}},
                                     marker ? penColor : penColor, marker ? 10 : penWidth});
            redo.clear();
            drawImage(win, img, zoom, offX, offY, strokes);
        } else if (ev.type == MotionNotify && drawing) {
            strokes.back().pts.push_back({(ev.xmotion.x - offX) / zoom,
                                          (ev.xmotion.y - offY) / zoom});
            drawImage(win, img, zoom, offX, offY, strokes);
        } else if (ev.type == ButtonRelease && ev.xbutton.button == Button1) {
            drawing = false;
        } else if (ev.type == KeyPress) {
            const KeySym ks = XLookupKeysym(&ev.xkey, 0);
            if (ks == XK_Escape) break;
            if (ks == XK_p) marker = false;
            if (ks == XK_m) marker = true;
            if (ks == XK_plus || ks == XK_equal) { if (zoom < 8) ++zoom; }
            if (ks == XK_minus) { if (zoom > 1) --zoom; }
            if (ks == XK_u && !strokes.empty()) { redo.push_back(strokes.back()); strokes.pop_back(); }
            if (ks == XK_r && !redo.empty()) { strokes.push_back(redo.back()); redo.pop_back(); }
            if (ks == XK_s) {
                Image out = img;
                bakeStrokes(out, strokes);
                const std::string dir = captureDir();
                ensureDir(dir);
                const std::string path = dir + "/" + stampName("_editada");
                if (writePng(path, out)) {
                    fprintf(stderr, "nigor-capture: guardada em %s\n", path.c_str());
                    notify(path);
                }
            }
            if (ks == XK_c) {
                Image out = img;
                bakeStrokes(out, strokes);
                const std::string tmp = std::string("/tmp/nigor-capture-copy-") +
                                        std::to_string(getpid()) + ".png";
                if (writePng(tmp, out)) copyToClipboard(tmp);
            }
            drawImage(win, img, zoom, offX, offY, strokes);
            XSetForeground(dpy, gc, allocColor("#8b0000", cAccent));
            XFillRectangle(dpy, win, gc, 0, 0, winW, 32);
            XSetForeground(dpy, gc, allocColor("#ffffff", cText));
            const std::string bar = marker ? "MODO MARCADOR | Penna P | Undo U | Guardar S | Copiar C | Esc"
                                           : "MODO PENNA | Marcador M | Undo U | Guardar S | Copiar C | Esc";
            XDrawString(dpy, win, gc, 10, 21, bar.c_str(), (int)bar.size());
            XFlush(dpy);
        }
    }
    XDestroyWindow(dpy, win);
    (void)sourcePath;
    return 0;
}

// ------------------------------------------------------------------ selftest
int selftest() {
    int pass = 0, fail = 0;
    auto check = [&](bool ok, const char* name) {
        printf("%s %s\n", ok ? "PASS" : "FAIL", name);
        ok ? ++pass : ++fail;
    };
    Rect r{10, 20, 100, 50};
    check(nearEdge(r, 10, 20) == 1, "canto superior esquerdo");
    check(nearEdge(r, 110, 70) == 4, "canto inferior direito");
    check(nearEdge(r, 10, 45) == 5, "aresta esquerda");
    check(nearEdge(r, 60, 45) == 0, "interior não é aresta");
    Image img;
    img.w = 4; img.h = 2;
    img.px = {0xff000000u, 0xffff0000u, 0xff00ff00u, 0xff0000ffu,
              0xffffffffu, 0xff112233u, 0xff445566u, 0xff778899u};
    check(img.at(0, 0) == 0xff000000u && img.at(3, 1) == 0xff778899u, "leitura de pixels");
    {   // O erro das capturas de zona: origem e destino na mesma imagem.
        Image big;
        big.w = 10; big.h = 6;
        big.px.resize(60);
        for (int i = 0; i < 60; ++i) big.px[(size_t)i] = 0xff000000u | (unsigned)(i % 10) << 16 | (unsigned)(i / 10);
        big = cropOf(big, 2, 1, 5, 3);
        bool same = big.ok() && big.w == 5 && big.h == 3;
        for (int y = 0; y < 3 && same; ++y)
            for (int x = 0; x < 5 && same; ++x) same = big.px[(size_t)y * 5 + x] == (0xff000000u | (unsigned)(x + 2) << 16 | (unsigned)(y + 1));
        check(same, "recorte de zona com origem = destino: nem inclinado nem transparente");
    }
    check(img.at(-1, 0) == 0u && img.at(4, 0) == 0u, "fora dos limites devolve 0");
    unsigned int p = 0xff000000u;
    blend(p, 0xffffffffu, 128);
    check(((p >> 16) & 0xff) > 120 && ((p >> 16) & 0xff) < 136, "blend a 50%");
    check(captureDir().find("Capturas de ecrã") != std::string::npos, "pasta de capturas");
    printf("SUMMARY %d PASS %d FAIL\n", pass, fail);
    return fail ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
    std::string mode = "region", editorFile;
    int delay = 0;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--selftest") return selftest();
        if (a == "-h" || a == "--help") {
            printf("uso: %s [region|window|full] [--delay N] [editor FICHEIRO]\n", argv[0]);
            return 0;
        }
        if (a == "region" || a == "window" || a == "full") mode = a;
        else if (a == "--delay" && i + 1 < argc) delay = atoi(argv[++i]);
        else if (a == "editor" && i + 1 < argc) { editorFile = argv[++i]; }
    }

    dpy = XOpenDisplay(nullptr);
    if (!dpy) { fprintf(stderr, "nigor-capture: sem X\n"); return 1; }
    scr = DefaultScreen(dpy);
    root = RootWindow(dpy, scr);
    rootW = DisplayWidth(dpy, scr);
    rootH = DisplayHeight(dpy, scr);
    gc = XCreateGC(dpy, root, 0, nullptr);
    font = XLoadQueryFont(dpy, "fixed");
    if (font) XSetFont(dpy, gc, font->fid);
    cBack = allocColor("#171923", BlackPixel(dpy, scr));
    cText = allocColor("#ffffff", WhitePixel(dpy, scr));
    cAccent = allocColor("#8b0000", cText);

    if (!editorFile.empty()) {
        Image img;
        if (!readPng(editorFile, img)) {
            fprintf(stderr, "nigor-capture: não consegui ler %s\n", editorFile.c_str());
            return 1;
        }
        return runEditor(img, editorFile);
    }

    Image shot;
    bool ok = false;
    if (mode == "full") {
        if (delay > 0) std::this_thread::sleep_for(std::chrono::seconds(delay));
        shot = grab(root, 0, 0, rootW, rootH);
        ok = shot.ok();
    } else if (mode == "window") {
        ok = captureWindow(shot);
    } else {
        ok = selectRegion(shot, delay, shot);
    }
    if (!ok) {
        fprintf(stderr, "nigor-capture: captura cancelada ou falhou\n");
        return 130;
    }
    const std::string dir = captureDir();
    if (!ensureDir(dir)) { fprintf(stderr, "nigor-capture: sem escrita em %s\n", dir.c_str()); return 1; }
    std::string path = dir + "/" + stampName();
    for (int i = 1; !writePng(path, shot) && i < 100; ++i) {
        char suffix[16];
        snprintf(suffix, sizeof suffix, "_%03d", i);
        path = dir + "/" + stampName(suffix);
    }
    printf("%s\n", path.c_str());
    notify(path);
    if (getenv("NIGOR_CAPTURE_COPY")) copyToClipboard(path);
    XFreeGC(dpy, gc);
    if (font) XFreeFont(dpy, font);
    XCloseDisplay(dpy);
    return 0;
}

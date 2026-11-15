#include "../ui/appearance.h"
// nigor-wobbly — janelas "gelatina" ao arrastar (efeito clássico Compiz/KDE).
//
// Implementação própria para X11; não deriva de código de terceiros. Corre ao
// lado do nigor-wm e do picom, sem os alterar:
//   1. vê os frames a moverem-se (ConfigureNotify) com o botão do rato premido;
//   2. desenha o conteúdo do frame numa sobreposição OpenGL transparente,
//      deformado por uma grelha 4x4 de molas (superfície de Bézier);
//   3. enquanto dura, o frame verdadeiro fica por baixo do desktop, e volta ao
//      mesmo lugar da pilha no fim.
// Liga/desliga em settings.conf: [window_manager] wobbly=true|false (lido de
// novo quando as Definições avisam). Desligado, o programa fica à espera sem
// criar contexto gráfico.
// --selftest: física e malha, sem X. --dump 0xJANELA FICHEIRO.ppm: desenha um
// frame deformado para ficheiro, sem mostrar nada no ecrã.
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xcomposite.h>
#include <X11/extensions/shape.h>
#include <GL/gl.h>
#include <GL/glx.h>
#include <GL/glxext.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <vector>

#include <poll.h>
#include <unistd.h>

namespace {

// ---------- física (pura, testável sem X) ----------
constexpr int G = 4;                 // grelha G x G de pontos
// Molas e amortecimento seguem [window_manager] wobbly_intensity
// (1 = quase rígida, 10 = muito gelatinosa; 5 = os valores originais 30 / 220 / 7).
// A escala é larga de propósito: com passos pequenos a diferença não se via.
double kHome = 30.0;       // mola para a posição de repouso
double kSpring = 220.0;    // mola entre vizinhos
double kFriction = 7.0;
void setIntensity(int level) {
    level = std::clamp(level, 1, 10);
    kHome = 30.0 * std::pow(0.72, level - 5);      // 1: 112 … 10: 5,8
    kSpring = 220.0 * std::pow(0.62, level - 5);   // 1: 1489 … 10: 20
    kFriction = 7.0 * std::pow(0.78, level - 5);   // 1: 18,9 … 10: 2,0
}
constexpr double kStep = 1.0 / 120;  // passo fixo de simulação (s)

struct Vec { double x = 0, y = 0; };
struct Rect { int x = 0, y = 0, w = 1, h = 1; };

struct Mesh {
    Vec pos[G][G], vel[G][G];
    int ai = -1, aj = -1;  // ponto agarrado pelo rato (-1 = solto)

    static Vec home(const Rect& r, int i, int j) {
        return {r.x + r.w * i / double(G - 1), r.y + r.h * j / double(G - 1)};
    }
    void reset(const Rect& r) {
        for (int i = 0; i < G; ++i)
            for (int j = 0; j < G; ++j) { pos[i][j] = home(r, i, j); vel[i][j] = {}; }
    }
    void grab(const Rect& r, int px, int py) {
        ai = std::clamp((int)std::lround((px - r.x) * double(G - 1) / r.w), 0, G - 1);
        aj = std::clamp((int)std::lround((py - r.y) * double(G - 1) / r.h), 0, G - 1);
    }
    void step(const Rect& r) {
        Vec force[G][G];
        for (int i = 0; i < G; ++i)
            for (int j = 0; j < G; ++j) {
                const Vec h = home(r, i, j);
                Vec f{kHome * (h.x - pos[i][j].x), kHome * (h.y - pos[i][j].y)};
                const int di[] = {1, -1, 0, 0}, dj[] = {0, 0, 1, -1};
                for (int n = 0; n < 4; ++n) {
                    const int a = i + di[n], b = j + dj[n];
                    if (a < 0 || a >= G || b < 0 || b >= G) continue;
                    const Vec nh = home(r, a, b);
                    f.x += kSpring * ((pos[a][b].x - pos[i][j].x) - (nh.x - h.x));
                    f.y += kSpring * ((pos[a][b].y - pos[i][j].y) - (nh.y - h.y));
                }
                force[i][j] = f;
            }
        const double damp = std::exp(-kFriction * kStep);
        for (int i = 0; i < G; ++i)
            for (int j = 0; j < G; ++j) {
                if (i == ai && j == aj) { pos[i][j] = home(r, i, j); vel[i][j] = {}; continue; }
                vel[i][j].x = (vel[i][j].x + force[i][j].x * kStep) * damp;
                vel[i][j].y = (vel[i][j].y + force[i][j].y * kStep) * damp;
                pos[i][j].x += vel[i][j].x * kStep;
                pos[i][j].y += vel[i][j].y * kStep;
            }
    }
    bool atRest(const Rect& r) const {
        for (int i = 0; i < G; ++i)
            for (int j = 0; j < G; ++j) {
                const Vec h = home(r, i, j);
                if (std::fabs(pos[i][j].x - h.x) > 0.5 || std::fabs(pos[i][j].y - h.y) > 0.5 ||
                    std::fabs(vel[i][j].x) > 5 || std::fabs(vel[i][j].y) > 5)
                    return false;
            }
        return true;
    }
    // Superfície de Bézier bicúbica sobre os 16 pontos, (u,v) em [0,1].
    Vec at(double u, double v) const {
        auto basis = [](double t, double b[4]) {
            const double s = 1 - t;
            b[0] = s * s * s; b[1] = 3 * s * s * t; b[2] = 3 * s * t * t; b[3] = t * t * t;
        };
        double bu[4], bv[4];
        basis(u, bu); basis(v, bv);
        Vec p;
        for (int i = 0; i < G; ++i)
            for (int j = 0; j < G; ++j) {
                p.x += bu[i] * bv[j] * pos[i][j].x;
                p.y += bu[i] * bv[j] * pos[i][j].y;
            }
        return p;
    }
};

int selftest() {
    int fails = 0;
    auto check = [&](bool ok, const char* what) {
        printf("  %s %s\n", ok ? "OK  " : "FAIL", what);
        if (!ok) fails++;
    };
    Rect r{100, 100, 600, 400};
    Mesh m;
    m.reset(r);
    const Vec mid = m.at(0.5, 0.25);
    check(std::fabs(mid.x - 400) < 1e-6 && std::fabs(mid.y - 200) < 1e-6,
          "em repouso a malha é o retângulo da janela");
    m.grab(r, 110, 105);
    check(m.ai == 0 && m.aj == 0, "rato no canto agarra o ponto do canto");
    r.x += 300; r.y += 50;  // a janela salta com o rato
    m.step(r);
    check(m.pos[0][0].x == 400 && m.pos[0][0].y == 150, "ponto agarrado segue a janela");
    check(m.pos[3][3].x < 700 + 300 - 100, "canto oposto fica para trás (atraso)");
    bool finite = true;
    double maxStretch = 0;
    for (int n = 0; n < 120 * 4; ++n) {
        m.step(r);
        for (int i = 0; i < G; ++i)
            for (int j = 0; j < G; ++j) {
                finite = finite && std::isfinite(m.pos[i][j].x) && std::isfinite(m.pos[i][j].y);
                maxStretch = std::max(maxStretch, std::fabs(m.pos[i][j].x - Mesh::home(r, i, j).x));
            }
    }
    check(finite, "a simulação nunca diverge");
    check(maxStretch <= 300.5, "a deformação nunca excede o salto da janela");
    check(m.atRest(r), "a malha assenta em 4 segundos");
    m.ai = m.aj = -1;
    r.x -= 80;
    for (int n = 0; n < 120 * 4; ++n) m.step(r);
    check(m.atRest(r), "solta, a malha também assenta");
    // Intensidade: 5 repõe os valores originais; os extremos continuam estáveis.
    setIntensity(5);
    check(std::fabs(kSpring - 220) < 1e-9 && std::fabs(kFriction - 7) < 1e-9, "intensidade 5 = valores originais");
    setIntensity(0);
    const double stiff = kSpring;
    setIntensity(99);
    check(stiff > 220 && kSpring < 220 && kFriction < 7, "intensidade limitada a 1..10");
    for (int level : {1, 10}) {
        setIntensity(level);
        Mesh w;
        Rect q{100, 100, 600, 400};
        w.reset(q);
        w.grab(q, 110, 105);
        q.x += 300;
        bool ok = true;
        for (int n = 0; n < 120 * 6; ++n) {
            w.step(q);
            ok = ok && std::isfinite(w.pos[3][3].x);
        }
        w.ai = w.aj = -1;
        for (int n = 0; n < 120 * 6; ++n) w.step(q);
        check(ok && w.atRest(q), level == 1 ? "intensidade 1 estável e assenta" : "intensidade 10 estável e assenta");
    }
    setIntensity(5);
    printf("wobbly selftest: %d falhas\n", fails);
    return fails ? 1 : 0;
}

// ---------- X / OpenGL ----------
Display* dpy = nullptr;
Window root = 0;
int scr = 0;
volatile sig_atomic_t quit = 0;

using BindTex = void (*)(Display*, GLXDrawable, int, const int*);
using ReleaseTex = void (*)(Display*, GLXDrawable, int);
BindTex bindTex = nullptr;
ReleaseTex releaseTex = nullptr;

GLXFBConfig overlayConfig{}, pbufferConfig{};
GLXContext ctx = nullptr;
Window overlay = 0;
GLuint tex = 0;
bool glReady = false, glFailed = false;
bool glTouched = false;   // o driver já foi carregado (mesmo que o contexto tenha falhado)

int xerror(Display*, XErrorEvent*) { return 0; }  // janelas fecham a meio de um arrasto

bool initGL() {
    if (glReady || glFailed) return glReady;
    glTouched = true;
    glFailed = true;
    const char* ext = glXQueryExtensionsString(dpy, scr);
    if (!ext || !strstr(ext, "GLX_EXT_texture_from_pixmap")) {
        fprintf(stderr, "nigor-wobbly: sem GLX_EXT_texture_from_pixmap\n");
        return false;
    }
    bindTex = (BindTex)glXGetProcAddress((const GLubyte*)"glXBindTexImageEXT");
    releaseTex = (ReleaseTex)glXGetProcAddress((const GLubyte*)"glXReleaseTexImageEXT");
    int n = 0;
    GLXFBConfig* all = glXGetFBConfigs(dpy, scr, &n);
    bool haveOverlay = false, havePbuffer = false;
    for (int i = 0; all && i < n; ++i) {
        int type = 0, dbl = 0, alpha = 0, render = 0;
        glXGetFBConfigAttrib(dpy, all[i], GLX_DRAWABLE_TYPE, &type);
        glXGetFBConfigAttrib(dpy, all[i], GLX_DOUBLEBUFFER, &dbl);
        glXGetFBConfigAttrib(dpy, all[i], GLX_ALPHA_SIZE, &alpha);
        glXGetFBConfigAttrib(dpy, all[i], GLX_RENDER_TYPE, &render);
        if (!(render & GLX_RGBA_BIT) || alpha < 8) continue;
        XVisualInfo* vi = glXGetVisualFromFBConfig(dpy, all[i]);
        const int depth = vi ? vi->depth : 0;
        if (vi) XFree(vi);
        if (!haveOverlay && (type & GLX_WINDOW_BIT) && dbl && depth == 32) {
            overlayConfig = all[i]; haveOverlay = true;
        }
        if (!havePbuffer && (type & GLX_PBUFFER_BIT)) { pbufferConfig = all[i]; havePbuffer = true; }
    }
    if (all) XFree(all);
    if (!bindTex || !releaseTex || !haveOverlay || !havePbuffer) {
        fprintf(stderr, "nigor-wobbly: sem configuração OpenGL com transparência\n");
        return false;
    }
    ctx = glXCreateNewContext(dpy, overlayConfig, GLX_RGBA_TYPE, nullptr, True);
    if (!ctx) return false;
    glFailed = false;
    return glReady = true;
}

// Configuração capaz de ligar um pixmap desta profundidade a uma textura.
bool pixmapConfig(int depth, GLXFBConfig& out, int& format, bool& yInverted) {
    int n = 0;
    GLXFBConfig* all = glXGetFBConfigs(dpy, scr, &n);
    bool found = false;
    for (int i = 0; all && i < n && !found; ++i) {
        int type = 0, rgba = 0, rgb = 0, inv = 0, target = 0;
        glXGetFBConfigAttrib(dpy, all[i], GLX_DRAWABLE_TYPE, &type);
        glXGetFBConfigAttrib(dpy, all[i], GLX_BIND_TO_TEXTURE_RGBA_EXT, &rgba);
        glXGetFBConfigAttrib(dpy, all[i], GLX_BIND_TO_TEXTURE_RGB_EXT, &rgb);
        glXGetFBConfigAttrib(dpy, all[i], GLX_BIND_TO_TEXTURE_TARGETS_EXT, &target);
        glXGetFBConfigAttrib(dpy, all[i], GLX_Y_INVERTED_EXT, &inv);
        if (!(type & GLX_PIXMAP_BIT) || !(target & GLX_TEXTURE_2D_BIT_EXT)) continue;
        XVisualInfo* vi = glXGetVisualFromFBConfig(dpy, all[i]);
        const int d = vi ? vi->depth : 0;
        if (vi) XFree(vi);
        if (d != depth || !(depth == 32 ? rgba : rgb)) continue;
        out = all[i];
        format = depth == 32 ? GLX_TEXTURE_FORMAT_RGBA_EXT : GLX_TEXTURE_FORMAT_RGB_EXT;
        yInverted = inv != 0;
        found = true;
    }
    if (all) XFree(all);
    return found;
}

// Conteúdo de um frame como textura viva.
struct Source {
    Pixmap pixmap = 0;
    GLXPixmap glx = 0;
    bool yInverted = false;

    bool open(Window frame, int depth) {
        GLXFBConfig cfg{};
        int format = 0;
        if (!pixmapConfig(depth, cfg, format, yInverted)) return false;
        pixmap = XCompositeNameWindowPixmap(dpy, frame);
        const int attrs[] = {GLX_TEXTURE_TARGET_EXT, GLX_TEXTURE_2D_EXT,
                             GLX_TEXTURE_FORMAT_EXT, format, None};
        glx = glXCreatePixmap(dpy, cfg, pixmap, attrs);
        return glx != 0;
    }
    void close() {
        if (glx) glXDestroyPixmap(dpy, glx);
        if (pixmap) XFreePixmap(dpy, pixmap);
        glx = 0; pixmap = 0;
    }
};

// Desenha a malha em coordenadas de ecrã deslocadas por (ox, oy).
void drawMesh(const Mesh& m, Source& src, int viewW, int viewH, double ox, double oy) {
    glViewport(0, 0, viewW, viewH);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, viewW, viewH, 0, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    if (!tex) glGenTextures(1, &tex);
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    bindTex(dpy, src.glx, GLX_FRONT_LEFT_EXT, nullptr);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);  // conteúdo já vem pré-multiplicado
    glColor4f(1, 1, 1, 1);
    constexpr int N = 16;
    for (int j = 0; j < N; ++j) {
        glBegin(GL_TRIANGLE_STRIP);
        for (int i = 0; i <= N; ++i)
            for (int k = 0; k < 2; ++k) {
                const double u = i / double(N), v = (j + k) / double(N);
                const Vec p = m.at(u, v);
                glTexCoord2d(u, src.yInverted ? v : 1 - v);
                glVertex2d(p.x - ox, p.y - oy);
            }
        glEnd();
    }
    releaseTex(dpy, src.glx, GLX_FRONT_LEFT_EXT);
    glDisable(GL_TEXTURE_2D);
}

// Tamanho atual da raiz (todos os ecrãs). DisplayWidth/Height ficam com o valor do
// arranque: um segundo ecrã ligado depois deixava a cópia animada fora da camada e a
// janela invisível enquanto era arrastada para lá.
int rootW() { XWindowAttributes a{}; XGetWindowAttributes(dpy, root, &a); return std::max(1, a.width); }
int rootH() { XWindowAttributes a{}; XGetWindowAttributes(dpy, root, &a); return std::max(1, a.height); }
int overlayW = 1, overlayH = 1;   // medido no início de cada arrasto

void createOverlay() {
    XVisualInfo* vi = glXGetVisualFromFBConfig(dpy, overlayConfig);
    XSetWindowAttributes sa{};
    sa.override_redirect = True;
    sa.colormap = XCreateColormap(dpy, root, vi->visual, AllocNone);
    sa.border_pixel = 0;
    sa.background_pixel = 0;
    overlay = XCreateWindow(dpy, root, 0, 0, rootW(), rootH(), 0,
                            vi->depth, InputOutput, vi->visual,
                            CWOverrideRedirect | CWColormap | CWBorderPixel | CWBackPixel, &sa);
    XFree(vi);
    // Sem região de entrada: os cliques atravessam a sobreposição.
    XShapeCombineRectangles(dpy, overlay, ShapeInput, 0, 0, nullptr, 0, ShapeSet, Unsorted);
    XStoreName(dpy, overlay, "nigor-wobbly");
}

// ---------- animação de um arrasto ----------
struct Drag {
    Window frame = 0, above = 0;  // `above`: quem estava logo por cima na pilha
    Rect rect;
    Mesh mesh;
    Source src;
    int frames = 0;
    bool hidden = false, released = false;
    std::chrono::steady_clock::time_point last, releasedAt;
    double pending = 0;
} drag;

bool buttonDown(int* px = nullptr, int* py = nullptr) {
    Window r, c; int rx, ry, wx, wy; unsigned mask = 0;
    XQueryPointer(dpy, root, &r, &c, &rx, &ry, &wx, &wy, &mask);
    if (px) *px = rx;
    if (py) *py = ry;
    return mask & Button1Mask;
}

// Só frames de janelas geridas pelo WM entram no efeito (não a barra, menus...).
bool isManagedFrame(Window w) {
    Atom got; int fmt; unsigned long n = 0, after; unsigned char* p = nullptr;
    bool managed = false;
    if (XGetWindowProperty(dpy, root, XInternAtom(dpy, "_NET_CLIENT_LIST", False), 0, 1024, False,
                           XA_WINDOW, &got, &fmt, &n, &after, &p) == Success && p) {
        for (unsigned long i = 0; i < n && !managed; ++i) {
            Window r, parent, *kids = nullptr; unsigned nk = 0;
            if (XQueryTree(dpy, ((Window*)p)[i], &r, &parent, &kids, &nk)) {
                if (kids) XFree(kids);
                managed = parent == w;
            }
        }
    }
    if (p) XFree(p);
    return managed;
}

void restoreStacking() {
    if (!drag.hidden) return;
    XWindowChanges wc{};
    wc.sibling = drag.above;
    wc.stack_mode = drag.above ? Below : Above;
    XConfigureWindow(dpy, drag.frame, drag.above ? CWSibling | CWStackMode : CWStackMode, &wc);
    drag.hidden = false;
}

void endDrag() {
    if (!drag.frame) return;
    restoreStacking();
    XSync(dpy, False);
    usleep(30000);  // o compositor mostra a janela verdadeira antes de a cópia sair
    XUnmapWindow(dpy, overlay);
    drag.src.close();
    drag.frame = 0;
    XFlush(dpy);
}

void beginDrag(Window frame, const Rect& before, const Rect& now) {
    if (!initGL() || !isManagedFrame(frame)) return;
    XWindowAttributes wa{};
    if (!XGetWindowAttributes(dpy, frame, &wa) || wa.map_state != IsViewable) return;
    if (!overlay) createOverlay();
    glXMakeCurrent(dpy, overlay, ctx);
    drag = Drag{};
    if (!drag.src.open(frame, wa.depth)) { drag.src.close(); return; }
    drag.frame = frame;
    drag.rect = now;
    drag.mesh.reset(before);  // parte de onde estava: o primeiro salto já ondula
    int px = 0, py = 0;
    buttonDown(&px, &py);
    drag.mesh.grab(now, px, py);
    Window r, parent, *kids = nullptr; unsigned nk = 0;
    if (XQueryTree(dpy, root, &r, &parent, &kids, &nk)) {
        for (unsigned i = 0; i + 1 < nk; ++i)
            if (kids[i] == frame) drag.above = kids[i + 1];
        if (kids) XFree(kids);
    }
    drag.last = std::chrono::steady_clock::now();
    overlayW = rootW();
    overlayH = rootH();
    XMoveResizeWindow(dpy, overlay, 0, 0, overlayW, overlayH);
    XMapRaised(dpy, overlay);
}

void animate() {
    const auto now = std::chrono::steady_clock::now();
    drag.pending = std::min(0.1, drag.pending + std::chrono::duration<double>(now - drag.last).count());
    drag.last = now;
    if (!drag.released && !buttonDown()) {
        drag.released = true;
        drag.releasedAt = now;
        drag.mesh.ai = drag.mesh.aj = -1;
    }
    for (; drag.pending >= kStep; drag.pending -= kStep) drag.mesh.step(drag.rect);
    drawMesh(drag.mesh, drag.src, overlayW, overlayH, 0, 0);
    glXSwapBuffers(dpy, overlay);
    // Só esconde a janela verdadeira depois de a cópia já estar no ecrã.
    if (++drag.frames == 3) {
        XLowerWindow(dpy, drag.frame);
        drag.hidden = true;
    }
    if (drag.released && (drag.mesh.atRest(drag.rect) ||
                          now - drag.releasedAt > std::chrono::seconds(3)))
        endDrag();
}

int dump(Window frame, const char* path) {
    XWindowAttributes wa{};
    if (!initGL() || !XGetWindowAttributes(dpy, frame, &wa)) return 1;
    const int margin = 60, W = wa.width + 2 * margin, H = wa.height + 2 * margin;
    const int attrs[] = {GLX_PBUFFER_WIDTH, W, GLX_PBUFFER_HEIGHT, H, None};
    GLXPbuffer pb = glXCreatePbuffer(dpy, pbufferConfig, attrs);
    GLXContext c = glXCreateNewContext(dpy, pbufferConfig, GLX_RGBA_TYPE, nullptr, True);
    if (!pb || !c || !glXMakeContextCurrent(dpy, pb, pb, c)) return 1;
    Source src;
    if (!src.open(frame, wa.depth)) return 1;
    Rect r{margin, margin, wa.width, wa.height};
    Mesh m;
    m.reset(r);
    m.grab(r, r.x + r.w / 2, r.y);  // agarrada a meio do topo e puxada para a direita
    r.x += 50;
    for (int i = 0; i < 12; ++i) m.step(r);
    drawMesh(m, src, W, H, 25, 0);
    glFinish();
    std::vector<unsigned char> px((size_t)W * H * 4);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    FILE* f = fopen(path, "wb");
    if (!f) return 1;
    fprintf(f, "P6\n%d %d\n255\n", W, H);
    for (int y = H - 1; y >= 0; --y)
        for (int x = 0; x < W; ++x) {  // fundo cinzento onde a sobreposição é transparente
            const unsigned char* p = &px[((size_t)y * W + x) * 4];
            for (int ch = 0; ch < 3; ++ch) fputc(p[ch] + (255 - p[3]) * 90 / 255, f);
        }
    fclose(f);
    src.close();
    return 0;
}

bool enabled() {
    const std::string level = nigor_appearance::setting("window_manager", "wobbly_intensity");
    setIntensity(level.empty() ? 5 : std::atoi(level.c_str()));
    return nigor_appearance::setting("window_manager", "wobbly") == "true";
}
// Parado não há nada a repor; a animar, o ciclo principal repõe a janela.
void onSignal(int) { if (!drag.frame) _exit(0); quit = 1; }

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1 && !strcmp(argv[1], "--selftest")) return selftest();
    dpy = XOpenDisplay(nullptr);
    if (!dpy) { fprintf(stderr, "nigor-wobbly: sem display\n"); return 1; }
    scr = DefaultScreen(dpy);
    root = RootWindow(dpy, scr);
    XSetErrorHandler(xerror);
    if (argc > 3 && !strcmp(argv[1], "--dump"))
        return dump((Window)strtoul(argv[2], nullptr, 0), argv[3]);

    // Uma só instância por sessão.
    const Atom lock = XInternAtom(dpy, "_NIGOR_WOBBLY", False);
    if (XGetSelectionOwner(dpy, lock) != None) return 0;
    XSetSelectionOwner(dpy, lock, XCreateSimpleWindow(dpy, root, -1, -1, 1, 1, 0, 0, 0), CurrentTime);

    int event = 0, error = 0;
    if (!XCompositeQueryExtension(dpy, &event, &error)) {
        fprintf(stderr, "nigor-wobbly: sem extensão Composite\n");
        return 1;
    }
    signal(SIGTERM, onSignal);
    signal(SIGINT, onSignal);
    XSelectInput(dpy, root, SubstructureNotifyMask | PropertyChangeMask);
    bool on = enabled();
    std::map<Window, Rect> known;  // última geometria vista de cada janela de topo

    auto idleSince = std::chrono::steady_clock::now();
    while (!quit) {
        // Parado, espera por eventos; a animar, corre a ~120 quadros/s.
        while (!quit && (XPending(dpy) || !drag.frame)) {
            // O OpenGL (driver: ~30 MB, quase tudo LLVM) só carrega no primeiro arrasto e
            // não há forma de o descarregar. Depois de 60 s sem arrastar, o programa
            // recomeça-se a si próprio (mesmo PID) e volta a ocupar ~2 MB.
            if (glTouched && !drag.frame && !XPending(dpy)) {
                const char* t = getenv("NIGOR_WOBBLY_IDLE");   // segundos; só para ensaios
                const auto left = std::chrono::seconds(t ? std::max(1, atoi(t)) : 60) -
                                  (std::chrono::steady_clock::now() - idleSince);
                pollfd fd{ConnectionNumber(dpy), POLLIN, 0};
                if (left <= std::chrono::milliseconds(0) ||
                    poll(&fd, 1, (int)std::chrono::duration_cast<std::chrono::milliseconds>(left).count()) == 0) {
                    fprintf(stderr, "nigor-wobbly: sem arrastos há algum tempo, a libertar o OpenGL\n");
                    if (overlay) XDestroyWindow(dpy, overlay);
                    XCloseDisplay(dpy);   // larga a seleção _NIGOR_WOBBLY antes do exec
                    // Pelo caminho real (não /proc/self/exe): o nome do processo continua
                    // nigor-wobbly e o pkill -x das Definições/instalação continua a encontrá-lo.
                    char self[4096];
                    const ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
                    if (n > 0) { self[n] = '\0'; execv(self, argv); }
                    _exit(1);             // sem exec não há wobbly: a sessão não depende dele
                }
                continue;
            }
            XEvent ev;
            XNextEvent(dpy, &ev);
            if (nigor_appearance::changed(dpy, ev)) {
                on = enabled();
                if (!on) endDrag();
            } else if (ev.type == DestroyNotify) {
                known.erase(ev.xdestroywindow.window);
                if (ev.xdestroywindow.window == drag.frame) { drag.hidden = false; endDrag(); }
            } else if (ev.type == UnmapNotify && ev.xunmap.window == drag.frame) {
                endDrag();
            } else if (ev.type == ConfigureNotify && ev.xconfigure.event == root &&
                       !ev.xconfigure.override_redirect) {
                const Window w = ev.xconfigure.window;
                const Rect now{ev.xconfigure.x, ev.xconfigure.y, ev.xconfigure.width,
                               ev.xconfigure.height};
                const auto it = known.find(w);
                const bool sameSize = it != known.end() && it->second.w == now.w && it->second.h == now.h;
                const bool moved = sameSize && (it->second.x != now.x || it->second.y != now.y);
                if (w == drag.frame) {
                    if (!sameSize) endDrag();  // redimensionada a meio: desiste
                    else drag.rect = now;
                } else if (on && !drag.frame && moved && buttonDown()) {
                    beginDrag(w, it->second, now);
                }
                known[w] = now;
            }
        }
        if (drag.frame) {
            animate();
            usleep(8000);
            idleSince = std::chrono::steady_clock::now();
        }
    }
    endDrag();
    XSync(dpy, False);
    return 0;
}

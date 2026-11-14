// nigor-mixer — painel de som do NigorOS.
//
// Front-end inspirado no flyout de volume do Windows 11 (Fluent, escuro):
// superfície Mica com cantos arredondados (XShape), um botão de altifalante
// que silencia, sliders finos com thumb circular claro e núcleo de acento,
// e uma lista de aplicações em linhas separadas.
//
// Back-end igual ao anterior: contexto libpulse com callbacks, subscrição de
// SINK/SINK_INPUT/SERVER para o painel seguir o estado real, re-sync periódico
// com gerações (uma resposta atrasada não repõe um valor mais novo) e escritas
// locais otimistas.
// Interação: clique no carril define o volume, clique no altifalante/nome
// comuta o mute, a roda afina a linha sob o cursor, ↑↓←→/'m' o sink principal.
// --probe: lista sinks/streams reais e sai sem abrir janela.
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>

#include <pulse/pulseaudio.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <unistd.h>

#include "fluent.h"

namespace {
using fluent::color;

struct Sink { uint32_t idx; std::string name; double vol; bool muted; uint64_t gen; };
struct Stream { uint32_t idx; std::string name; double vol; bool muted; uint64_t gen; };

Display* dpy = nullptr;
Window win = 0;
GC gc = 0;
int scr = 0;
unsigned long cMica, cCard, cCardHover, cStroke, cDivider, cText, cTextSec,
    cTextDim, cAccent, cOnAccent, cDanger;
XFontStruct* font = nullptr;
std::vector<Sink> sinks;
std::vector<Stream> streams;
std::atomic<bool> dirty{true};
bool probe = false;
pa_context* ctx = nullptr;
uint64_t gen = 0;
std::atomic<bool> needSync{false};

// Tamanho de letra do utilizador (mesma leitura em camadas do resto do shell).
std::string cfgValue(const std::string& key) {
    std::string home = getenv("HOME") ? getenv("HOME") : "";
    std::string user = home + "/.config/nigor/settings.conf";
    const char* overridePath = getenv("NIGOR_USER_CONF");
    std::vector<std::string> list = {"/nigor/etc/nigor/settings.conf", user,
                                     overridePath ? overridePath : ""};
    std::string r;
    for (auto& p : list) {
        FILE* f = fopen(p.c_str(), "r");
        if (!f) continue;
        char line[256];
        while (fgets(line, sizeof line, f)) {
            char* eq = strchr(line, '=');
            if (!eq) continue;
            *eq = 0;
            if (!strcmp(line, key.c_str())) {
                char* v = eq + 1;
                r.assign(v, strcspn(v, "\r\n"));
            }
        }
        fclose(f);
    }
    return r;
}

// ---- geometria (uma só fonte de verdade para desenho e hit-test) ----
constexpr int kPanelW = 360;
constexpr int kPad = 16;
constexpr int kRadius = 8;
constexpr int kHeaderH = 44;   // título "Som"
constexpr int kRowH = 46;      // altura de cada linha
constexpr int kBtn = 36;       // botão do altifalante
constexpr int kSepH = 14;      // respiro em volta do separador
constexpr int kFootH = 30;     // dica
constexpr int kPctW = 44;      // coluna da percentagem
constexpr int kBtnW = 36;

int masterTop() { return kHeaderH; }
int streamsTop() { return kHeaderH + kRowH + kSepH; }
int rowTop(int r) { return r == 0 ? masterTop() : streamsTop() + (r - 1) * kRowH; }
int panelH() { return streamsTop() + (int)streams.size() * kRowH + kFootH; }
int sliderLeft(int r) { return r == 0 ? kPad + kBtnW + 14 : kPad + 132; }
int sliderRight() { return kPanelW - kPad - kPctW; }
int totalRows() { return (int)sinks.size() + (int)streams.size(); }

int rowAt(int y) {
    if (y >= masterTop() && y < masterTop() + kRowH) return 0;
    int rel = y - streamsTop();
    if (rel >= 0) {
        int i = rel / kRowH;
        if (i < (int)streams.size()) return i + 1;
    }
    return -1;
}

// ---- pulse ----
void syncLists();

void applyMasterVolume(uint32_t idx, double v) {
    v = v < 0 ? 0 : (v > 1 ? 1 : v);
    for (auto& s : sinks)
        if (s.idx == idx) { s.vol = v; s.gen = gen + 1; dirty = true; }
    pa_cvolume cv;
    pa_cvolume_set(&cv, 2, PA_VOLUME_NORM * v);
    pa_operation* o =
        pa_context_set_sink_volume_by_index(ctx, idx, &cv, nullptr, nullptr);
    if (o) pa_operation_unref(o);
}

void applyStreamVolume(uint32_t idx, double v) {
    v = v < 0 ? 0 : (v > 1 ? 1 : v);
    for (auto& s : streams)
        if (s.idx == idx) { s.vol = v; s.gen = gen + 1; dirty = true; }
    pa_cvolume cv;
    pa_cvolume_set(&cv, 2, PA_VOLUME_NORM * v);
    pa_operation* o = pa_context_set_sink_input_volume(
        ctx, idx, &cv, nullptr, nullptr);
    if (o) pa_operation_unref(o);
}

void applyMute(uint32_t idx, bool isStream, bool muted) {
    if (isStream)
        for (auto& s : streams)
            if (s.idx == idx) { s.muted = muted; s.gen = gen + 1; dirty = true; }
    for (auto& s : sinks)
        if (!isStream && s.idx == idx) { s.muted = muted; s.gen = gen + 1; dirty = true; }
    pa_operation* o = isStream
        ? pa_context_set_sink_input_mute(ctx, idx, muted, nullptr, nullptr)
        : pa_context_set_sink_mute_by_index(ctx, idx, muted, nullptr, nullptr);
    if (o) pa_operation_unref(o);
}

void setVolume(uint32_t idx, bool isStream, double v) {
    if (isStream) applyStreamVolume(idx, v);
    else applyMasterVolume(idx, v);
}

void sinkInfoCb(pa_context*, const pa_sink_info* i, int eol, void* ud) {
    const uint64_t g = (uint64_t)(uintptr_t)ud;
    if (eol > 0) {
        for (auto it = sinks.begin(); it != sinks.end();)
            it = (it->gen < g) ? sinks.erase(it) : it + 1;
        dirty = true;
        return;
    }
    if (!i) return;
    for (auto& s : sinks)
        if (s.idx == i->index) {
            if (g < s.gen) return;  // resposta antiga não repõe estado mais novo
            s.vol = (double)i->volume.values[0] / PA_VOLUME_NORM;
            s.muted = i->mute;
            s.gen = g;
            dirty = true;
            return;
        }
    sinks.push_back({i->index, i->description,
                     (double)i->volume.values[0] / PA_VOLUME_NORM,
                     (bool)i->mute, g});
    dirty = true;
}

void sinkInputCb(pa_context*, const pa_sink_input_info* i, int eol, void* ud) {
    const uint64_t g = (uint64_t)(uintptr_t)ud;
    if (eol > 0) {
        for (auto it = streams.begin(); it != streams.end();)
            it = (it->gen < g) ? streams.erase(it) : it + 1;
        dirty = true;
        return;
    }
    if (!i) return;
    std::string nm = i->name ? i->name : "stream";
    for (auto& s : streams)
        if (s.idx == i->index) {
            if (g < s.gen) return;
            s.vol = (double)i->volume.values[0] / PA_VOLUME_NORM;
            s.muted = i->mute;
            s.name = nm;
            s.gen = g;
            dirty = true;
            return;
        }
    streams.push_back({i->index, nm,
                       (double)i->volume.values[0] / PA_VOLUME_NORM,
                       (bool)i->mute, g});
    dirty = true;
}

void subCb(pa_context*, pa_subscription_event_type_t, uint32_t, void*) {
    needSync = true;
    dirty = true;
}

void syncLists() {
    if (!ctx || pa_context_get_state(ctx) != PA_CONTEXT_READY) return;
    gen++;
    void* tag = (void*)(uintptr_t)gen;
    pa_operation* o = pa_context_get_sink_info_list(ctx, sinkInfoCb, tag);
    if (o) pa_operation_unref(o);
    o = pa_context_get_sink_input_info_list(ctx, sinkInputCb, tag);
    if (o) pa_operation_unref(o);
}

// ---- desenho ----
void drawRow(Drawable buf, int r, const std::string& label, double vol,
             bool muted) {
    const int top = rowTop(r);
    const int yMid = top + kRowH / 2;
    if (r == 0) {
        // botão do altifalante: acento quando silenciado
        fluent::roundedFill(dpy, buf, gc, kPad, yMid - kBtn / 2, kBtn, kBtn, 8,
                            muted ? cAccent : cCard);
        fluent::speakerIcon(dpy, buf, gc, kPad + 9, yMid, vol, muted,
                            muted ? cOnAccent : cTextSec);
    } else {
        fluent::circle(dpy, buf, gc, kPad + 6, yMid, 3, muted ? cTextDim : cAccent);
        fluent::textAt(dpy, buf, gc, kPad + 16,
                       fluent::baselineIn(top, kRowH, font),
                       fluent::ellipsize(font, label, 104), cTextSec);
    }
    const int left = sliderLeft(r), right = sliderRight();
    fluent::slider(dpy, buf, gc, left, yMid, right - left, vol, true, false);
    char pct[16];
    snprintf(pct, sizeof pct, "%3.0f%%", vol * 100);
    fluent::textAt(dpy, buf, gc, kPanelW - kPad - fluent::textW(font, pct),
                   fluent::baselineIn(top, kRowH, font), pct,
                   muted ? cTextDim : cText);
}

void drawPanel() {
    const int H = panelH();
    Pixmap buf = XCreatePixmap(dpy, win, kPanelW, H, DefaultDepth(dpy, scr));
    if (!buf) return;
    fluent::fillRect(dpy, buf, gc, 0, 0, kPanelW, H, cMica);
    // cabeçalho
    fluent::textAt(dpy, buf, gc, kPad,
                   fluent::baselineIn(0, kHeaderH, font), "Som", cText);
    // linha principal + streams
    {
        int r = 0;
        for (auto& s : sinks) drawRow(buf, r++, s.name, s.vol, s.muted);
        for (auto& st : streams) drawRow(buf, r++, st.name, st.vol, st.muted);
    }
    // separador depois da linha principal
    fluent::fillRect(dpy, buf, gc, kPad, masterTop() + kRowH + kSepH / 2,
                     kPanelW - 2 * kPad, 1, cDivider);
    // dica
    fluent::textAt(dpy, buf, gc, kPad,
                   fluent::baselineIn(H - kFootH, kFootH, font),
                   "roda afina . clique define . botao silencia", cTextDim);

    XCopyArea(dpy, buf, win, gc, 0, 0, kPanelW, H, 0, 0);
    XFreePixmap(dpy, buf);
    XWindowAttributes attr;
    if (XGetWindowAttributes(dpy, win, &attr) &&
        (attr.width != kPanelW || attr.height != H)) {
        XResizeWindow(dpy, win, kPanelW, H);
        // Ancorado em baixo: com mais aplicações a tocar o painel cresce para
        // cima e o rodapé fica onde estava.
        fluent::placePanel(dpy, scr, win, kPanelW, H);
    }
    fluent::roundWindow(dpy, win, kPanelW, H, kRadius);
    // Flyout sem gestor de janelas: medido no painel de rede que uma janela
    // gerida (moldura maximizada de um xterm) pode ficar por cima depois do
    // redimensionamento, e nesse estado os cliques deixam de chegar ao painel.
    // Reafirmar o topo a cada desenho mantem-no clicavel enquanto estiver aberto.
    XRaiseWindow(dpy, win);
    XFlush(dpy);
}

void handleClick(const XButtonEvent& b) {
    const int r = rowAt(b.y);
    if (r < 0 || r > totalRows()) return;
    const bool isStream = r > 0;
    if (isStream && r - 1 >= (int)streams.size()) return;
    if (!isStream && sinks.empty()) return;
    const int li = isStream ? r - 1 : 0;
    const uint32_t id = isStream ? streams[li].idx : sinks[li].idx;
    const bool muted = isStream ? streams[li].muted : sinks[li].muted;
    const double vol = isStream ? streams[li].vol : sinks[li].vol;

    if (b.button == 4 || b.button == 5) {
        setVolume(id, isStream, vol + (b.button == 4 ? 0.05 : -0.05));
        return;
    }
    if (b.button != 1) return;
    const int left = sliderLeft(r), right = sliderRight();
    if (b.x >= left && b.x <= right) {
        setVolume(id, isStream, (double)(b.x - left) / (right - left));
    } else if (b.x < left) {
        applyMute(id, isStream, !muted);  // altifalante / nome
    }
}

void masterStep(double delta) {
    if (sinks.empty()) return;
    applyMasterVolume(sinks[0].idx, sinks[0].vol + delta);
}

void masterMute() {
    if (sinks.empty()) return;
    applyMute(sinks[0].idx, false, !sinks[0].muted);
}
}  // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--probe")) probe = true;
    if (!getenv("XDG_RUNTIME_DIR")) {
        static std::string rt = "/run/user/" + std::to_string(getuid());
        setenv("XDG_RUNTIME_DIR", rt.c_str(), 1);
    }
    pa_mainloop* ml = pa_mainloop_new();
    if (!ml) { fprintf(stderr, "nigor-mixer: sem mainloop\n"); return 1; }
    pa_mainloop_api* api = pa_mainloop_get_api(ml);
    ctx = pa_context_new(api, "nigor-mixer");
    if (pa_context_connect(ctx, nullptr, PA_CONTEXT_NOFLAGS, nullptr) < 0) {
        fprintf(stderr, "nigor-mixer: pulse indisponível\n");
        return 1;
    }
    bool connected = false;
    for (int i = 0; i < 20 && !connected; i++) {
        if (pa_mainloop_iterate(ml, 1, nullptr) < 0) break;
        connected = pa_context_get_state(ctx) == PA_CONTEXT_READY;
    }
    if (!connected) { fprintf(stderr, "nigor-mixer: timeout pulse\n"); return 1; }

    pa_context_set_subscribe_callback(ctx, subCb, nullptr);
    pa_context_subscribe(ctx,
                         (pa_subscription_mask_t)(PA_SUBSCRIPTION_MASK_SINK |
                                                  PA_SUBSCRIPTION_MASK_SINK_INPUT |
                                                  PA_SUBSCRIPTION_MASK_SERVER),
                         nullptr, nullptr);
    syncLists();
    for (int i = 0; i < 60 && sinks.empty(); i++)
        if (pa_mainloop_iterate(ml, 1, nullptr) < 0) break;

    if (probe) {
        printf("probe: sinks=%zu streams=%zu", sinks.size(), streams.size());
        for (auto& s : sinks)
            printf(" | %s %.0f%%%s", s.name.c_str(), s.vol * 100,
                   s.muted ? " MUTED" : "");
        printf("\n");
        pa_context_disconnect(ctx);
        pa_mainloop_free(ml);
        return 0;
    }

    dpy = XOpenDisplay(nullptr);
    if (!dpy) { fprintf(stderr, "nigor-mixer: sem X\n"); return 1; }
    scr = DefaultScreen(dpy);
    std::string fs = cfgValue("font_size");
    int px = fs.empty() ? 13 : atoi(fs.c_str());
    if (px < 10 || px > 20) px = 13;
    font = ember::font(dpy, px);
    if (!font) { fprintf(stderr, "sem fonte\n"); return 1; }
    cMica = color(dpy, fluent::mica);
    cCard = color(dpy, fluent::card);
    cCardHover = color(dpy, fluent::cardHover);
    cStroke = color(dpy, fluent::stroke);
    cDivider = color(dpy, fluent::divider);
    cText = color(dpy, fluent::text);
    cTextSec = color(dpy, fluent::textSec);
    cTextDim = color(dpy, fluent::textDim);
    cAccent = color(dpy, fluent::accent);
    cOnAccent = color(dpy, fluent::onAccent);
    cDanger = color(dpy, fluent::danger);

    // Flyout e não janela gerida: o gestor de janelas punha moldura à volta do
    // painel e descartava o X/Y dos pedidos de configuração (aplicava sempre a
    // posição antiga), por isso o painel crescia para fora do ecrã em vez de
    // subir. Em override-redirect a geometria é nossa, como no menu do sistema.
    const int H0 = panelH();
    XSetWindowAttributes swa{};
    swa.background_pixel = cMica;
    swa.override_redirect = True;
    win = XCreateWindow(dpy, RootWindow(dpy, scr),
                        fluent::panelX(dpy, scr, kPanelW),
                        fluent::panelY(dpy, scr, H0), kPanelW, H0, 0,
                        DefaultDepth(dpy, scr), InputOutput,
                        DefaultVisual(dpy, scr),
                        CWBackPixel | CWOverrideRedirect, &swa);
    XStoreName(dpy, win, "Mixer");
    XClassHint ch{const_cast<char*>("nigor-mixer"),
                  const_cast<char*>("Nigor-mixer")};
    XSetClassHint(dpy, win, &ch);
    gc = XCreateGC(dpy, win, 0, nullptr);
    XSetFont(dpy, gc, font->fid);
    XSelectInput(dpy, win,
                 ExposureMask | ButtonPressMask | KeyPressMask |
                 StructureNotifyMask);
    fluent::roundWindow(dpy, win, kPanelW, H0, kRadius);
    XMapRaised(dpy, win);
    // Sem gestor de janelas a tratar do foco, o teclado (setas, m) só chega ao
    // painel se este o pedir.
    XSetInputFocus(dpy, win, RevertToParent, CurrentTime);
    drawPanel();

    int tick = 0;
    for (;;) {
        while (XPending(dpy)) {
            XEvent ev;
            XNextEvent(dpy, &ev);
            if (ev.type == Expose) drawPanel();
            if (ev.type == ConfigureNotify && ev.xconfigure.window == win)
                drawPanel();
            if (ev.type == KeyPress) {
                KeySym ks;
                XLookupString(&ev.xkey, nullptr, 0, &ks, nullptr);
                if (ks == XK_Escape) { pa_context_disconnect(ctx); return 0; }
                if (ks == XK_Up || ks == XK_Right) masterStep(0.05);
                if (ks == XK_Down || ks == XK_Left) masterStep(-0.05);
                if (ks == XK_m) masterMute();
            }
            if (ev.type == ButtonPress) handleClick(ev.xbutton);
        }
        pa_mainloop_iterate(ml, 0, nullptr);
        if (needSync.exchange(false) || ++tick >= 8) {
            tick = 0;
            syncLists();
        }
        if (dirty) {
            dirty = false;
            drawPanel();
        }
        usleep(30000);
    }
}

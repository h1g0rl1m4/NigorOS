// nigor-security — painel CyberSafe da barra do NigorOS.
//
// Os dados vêm do adaptador oficial do CyberSafe (cybersafe::AsyncPoller sobre
// /usr/bin/cybersafe-nigor-status, numa thread própria): a janela nunca espera
// pelo serviço. Não lê credenciais, bases de dados nem sockets do CyberSafe e
// nunca declara uma proteção que cybersafe::fullyProtected() não declare.
//
// uso: nigor-security [--anchor X Y W H bottom|top|left|right] [--status-binary CAMINHO]
//                     [--update-binary CAMINHO] | --selftest
// Um segundo arranque com o painel aberto fecha-o (como os painéis da barra).
#include "security_common.h"   // antes do X11 (macro Status)

#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/extensions/shape.h>

#include "appearance.h"
#include "ember.h"
#include "dynamic_glass.h"
#include "text.h"
#include "mixer_anchor.h"
#undef Status

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <mutex>
#include <optional>
#include <poll.h>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

namespace cs = cybersafe;
namespace sec = nigor_security;
using sec::Tone;

constexpr int kWidth = 380;
constexpr int kMaxAlerts = 3;
constexpr long kUpdateCacheSeconds = 6 * 3600;   // CONTRATO: canal no máximo a cada 6 h

// ======================= estado =======================

cs::ClientConfig config;
std::unique_ptr<cs::AsyncPoller> poller;
int wakePipe[2] = {-1, -1};
std::mutex updateMutex;
std::optional<cs::Result<cs::UpdateStatus>> update;   // nullopt = a verificar
std::thread updateWorker;

void wake() {
    if (wakePipe[1] >= 0) { const char c = 1; if (write(wakePipe[1], &c, 1) < 0) {} }
}

// ======================= janela =======================

Display* dpy = nullptr;
Window win = 0;
GC gc = 0;
int W = kWidth, H = 400;
int winX = 0, winY = 0;
nigor_text::Font fBody, fSmall, fTitle;
unsigned long cBg, cSurface, cRaised, cOutline, cSheen, cText, cDim, cAccent, cAccentFill, cError, cWarn;
Atom aOwner = 0;

std::string stamp;                    // "Atualizado às HH:MM:SS"
bool running = true, dirty = true;

enum ButtonId { Close = 0, Refresh = 1, Open = 2, Center = 3, kButtons = 4 };
struct Button { int x = 0, y = 0, w = 0, h = 0; };
Button buttons[kButtons];
int focus = -1, hover = -1;
bool appInstalled = false, centerInstalled = false;

unsigned long color(const char* hex) { return ember::color(dpy, hex); }

void loadPalette() {
    const nigor_appearance::Tokens& t = nigor_appearance::tokens(nigor_appearance::light());
    cBg = color(t.bg); cSurface = color(t.surface); cRaised = color(t.raised);
    cOutline = color(t.outline); cSheen = color(t.sheen); cText = color(t.text);
    cDim = color(t.textDim); cAccent = color(t.accent); cAccentFill = color(t.accentFill);
    cError = color(t.error); cWarn = color(t.warn);
}

unsigned long toneColor(Tone tone) {
    return tone == Tone::Bad ? cError : tone == Tone::Warn ? cWarn : tone == Tone::Good ? cText : cDim;
}

// Parte o texto por palavras em linhas que cabem em maxW; a última linha leva "..." se sobrar texto.
std::vector<std::string> wrap(const std::string& text, const nigor_text::Font& f, int maxW, int maxLines) {
    std::vector<std::string> lines;
    std::string current;
    std::size_t at = 0;
    while (at < text.size()) {
        std::size_t end = text.find(' ', at);
        if (end == std::string::npos) end = text.size();
        const std::string word = text.substr(at, end - at);
        const std::string tried = current.empty() ? word : current + " " + word;
        if (current.empty() || nigor_text::width(dpy, f, tried) <= maxW) current = tried;
        else {
            if (static_cast<int>(lines.size()) == maxLines - 1) { current = tried; break; }
            lines.push_back(current);
            current = word;
        }
        at = end + 1;
    }
    if (at < text.size()) current += " " + text.substr(at);
    if (!current.empty()) lines.push_back(nigor_text::fit(dpy, f, current, maxW));
    return lines;
}

struct Summary { std::string title, detail; Tone tone; };
Summary summarize(const std::optional<cs::AsyncPoller::Snapshot>& snap) {
    if (!snap) return {"A consultar o CyberSafe…", "", Tone::Neutral};
    if (!snap->ok()) {
        switch (snap->error.kind) {
            case cs::ErrorKind::NotInstalled:
                return {"CyberSafe não está instalado", snap->error.message, Tone::Bad};
            case cs::ErrorKind::Timeout:
                return {"Estado não verificado", "O CyberSafe não respondeu a tempo: não se assume proteção.", Tone::Bad};
            case cs::ErrorKind::IncompatibleVersion:
            case cs::ErrorKind::InvalidResponse:
                return {"Versão do CyberSafe incompatível", snap->error.message, Tone::Bad};
            default:
                return {"Serviço CyberSafe sem resposta",
                        "Abra a aplicação CyberSafe ou ligue a proteção em segundo plano no Centro de Segurança (Definições).", Tone::Bad};
        }
    }
    return {sec::headline(*snap->value), sec::detail(*snap->value), sec::tone(*snap)};
}

// Desenha (paint) ou só mede; devolve a altura usada. Uma só função para as duas
// coisas, para a janela ter sempre o tamanho do que desenha.
nigor_liquid::LiveWindowGlass glass{"security"};

int render(Drawable d, const std::optional<cs::AsyncPoller::Snapshot>& snap, bool paint) {
    using namespace nigor_appearance;
    const int pad = s4, inner = W - 2 * pad;
    auto put = [&](int x, int baseline, const std::string& s, unsigned long ink,
                   const nigor_text::Font& f, int maxW = 1 << 20) {
        if (!paint) return;
        XSetForeground(dpy, gc, ink);
        nigor_text::draw(dpy, d, gc, f, x, baseline, nigor_text::fit(dpy, f, s, maxW));
    };
    auto fill = [&](int x, int y, int w, int h, int radius, unsigned long ink) {
        if (paint) ember::rounded(dpy, d, gc, x, y, w, h, radius, ink);
    };
    auto line = [&](int x1, int y1, int x2, int y2, unsigned long ink) {
        if (!paint) return;
        XSetForeground(dpy, gc, ink);
        XDrawLine(dpy, d, gc, x1, y1, x2, y2);
    };

    if (!paint || !glass.paint(dpy, d, gc, W, H)) fill(0, 0, W, 4096, r0, cBg);
    // A fita no topo: corpo no acento, fio especular por cima.
    fill(0, 0, W, 3, r0, cAccentFill);
    line(0, 0, W - 1, 0, cAccent);

    int y = 3 + s3;
    const int closeSize = fBody.height() + s2;
    buttons[Close] = {W - pad - closeSize, y, closeSize, closeSize};
    put(pad, y + fTitle.ascent, "CyberSafe", cText, fTitle, inner - closeSize - s2);
    y += fTitle.height();
    put(pad, y + fSmall.ascent, "Segurança do NigorOS", cDim, fSmall);
    y += fSmall.height() + s3;

    // resumo
    const Summary sum = summarize(snap);
    const int textX = pad + s3 + 10 + s2, textW = inner - (textX - pad) - s3;
    const std::vector<std::string> detail = wrap(sum.detail, fSmall, textW, 2);
    const int cardH = s3 + fBody.height() + (detail.empty() ? 0 : s1) +
                      static_cast<int>(detail.size()) * fSmall.height() + s3;
    fill(pad, y, inner, cardH, r2, cRaised);
    line(pad + r2, y, pad + inner - r2 - 1, y, cSheen);
    if (paint) {
        XSetForeground(dpy, gc, sum.tone == Tone::Bad ? cError : sum.tone == Tone::Warn ? cWarn
                                : sum.tone == Tone::Good ? cAccent : cDim);
        XFillArc(dpy, d, gc, pad + s3, y + s3 + fBody.height() / 2 - 5, 10, 10, 0, 360 * 64);
    }
    put(textX, y + s3 + fBody.ascent, sum.title, cText, fBody, textW);
    for (std::size_t i = 0; i < detail.size(); ++i)
        put(textX, y + s3 + fBody.height() + s1 + static_cast<int>(i) * fSmall.height() + fSmall.ascent,
            detail[i], sum.tone == Tone::Bad ? cError : cDim, fSmall, textW);
    y += cardH + s4;

    auto section = [&](const char* title) {
        put(pad, y + fSmall.ascent, title, cDim, fSmall);
        y += fSmall.height() + s1;
        line(pad, y, pad + inner - 1, y, cOutline);
        y += s2;
    };
    auto row = [&](const std::string& label, const std::string& value, Tone tone) {
        put(pad, y + fBody.ascent, label, cText, fBody, inner / 2);
        const std::string v = nigor_text::fit(dpy, fBody, value, inner / 2);
        put(pad + inner - nigor_text::width(dpy, fBody, v), y + fBody.ascent, v, toneColor(tone), fBody);
        y += fBody.height() + s1;
    };
    const cs::Status* s = snap && snap->ok() ? &*snap->value : nullptr;

    section("Serviço");
    row("Serviço", !snap ? "a consultar…" : s ? sec::serviceText(s->serviceRunning)
                 : snap->error.kind == cs::ErrorKind::NotInstalled ? "não instalado" : "sem resposta",
        s && s->serviceRunning == true ? Tone::Good : snap ? Tone::Bad : Tone::Neutral);
    row("Monitorização", s ? sec::monitoringText(s->monitoringEnabled) : "sem informação",
        s && s->monitoringEnabled == true ? Tone::Good : s ? Tone::Bad : Tone::Neutral);
    y += s3;

    section("Motores");
    const std::pair<const char*, const cs::Engine*> engines[] = {
        {"ClamAV", s ? &s->engines.clamav : nullptr}, {"YARA", s ? &s->engines.yara : nullptr},
        {"HashDB", s ? &s->engines.hashDb : nullptr}, {"Motor C++", s ? &s->engines.native : nullptr}};
    for (const auto& [name, e] : engines)
        row(name, e ? cs::engineText(*e) : "—", e ? sec::engineTone(*e) : Tone::Neutral);
    y += s3;

    section("Última análise");
    if (!s || !s->latestScan) {
        put(pad, y + fBody.ascent, s ? "Sem análises registadas" : "—", cDim, fBody);
        y += fBody.height() + s1;
    } else {
        const cs::ScanSummary& scan = *s->latestScan;
        std::string head = cs::scanText(scan);
        if (scan.endedAt) head += " · " + sec::localTime(*scan.endedAt);
        put(pad, y + fBody.ascent, head, toneColor(sec::scanTone(scan)), fBody, inner);
        y += fBody.height() + s1;
        put(pad, y + fSmall.ascent, sec::scanCounts(scan), cDim, fSmall, inner);
        y += fSmall.height() + s1;
        if (scan.filesInconclusive.value_or(0) > 0 && scan.threatsFound.value_or(0) == 0) {
            put(pad, y + fSmall.ascent, "Inconclusivo não significa seguro.", cWarn, fSmall, inner);
            y += fSmall.height() + s1;
        }
    }
    y += s3;

    section(s && s->alertsScope == "service-session" ? "Alertas desde o arranque do serviço" : "Alertas recentes");
    if (!s || s->alerts.empty()) {
        put(pad, y + fBody.ascent, s ? "Sem alertas" : "—", cDim, fBody);
        y += fBody.height() + s1;
    } else {
        const int shown = std::min<int>(kMaxAlerts, static_cast<int>(s->alerts.size()));
        for (int i = 0; i < shown; ++i) {
            const cs::Alert& a = s->alerts[static_cast<std::size_t>(i)];
            std::string text = sec::alertLabel(a.type) + " · " + sec::severityLabel(a.severity);
            if (a.timestamp) text += " · " + sec::localTime(*a.timestamp);
            put(pad, y + fBody.ascent, text, a.type == "threat.detected" ? cError : cText, fBody, inner);
            y += fBody.height() + s1;
        }
        if (static_cast<int>(s->alerts.size()) > shown) {
            put(pad, y + fSmall.ascent, "+" + sec::count(static_cast<int64_t>(s->alerts.size()) - shown,
                                                         "alerta", "alertas") + " no Centro de Segurança",
                cDim, fSmall);
            y += fSmall.height() + s1;
        }
    }
    y += s3;

    section("Atualizações");
    {
        std::lock_guard lock(updateMutex);
        if (!update) row("CyberSafe", "a verificar…", Tone::Neutral);
        else if (!update->ok()) row("CyberSafe", update->error.message, Tone::Warn);
        else {
            const cs::UpdateStatus& u = *update->value;
            const bool available = u.state == cs::UpdateState::Available;
            row("CyberSafe " + u.installed.value_or(""),
                available ? "nova versão " + u.available.value_or("?")
                : u.state == cs::UpdateState::UpToDate ? "atualizado" : sec::updateText(u),
                available ? Tone::Warn : u.state == cs::UpdateState::UpToDate ? Tone::Good : Tone::Warn);
        }
    }
    y += s3;

    // rodapé: quando foi a leitura e as métricas que o CyberSafe mede
    line(pad, y, pad + inner - 1, y, cOutline);
    y += s2;
    std::string foot = poller && poller->busy() ? "A atualizar…" : stamp;
    auto pct = [](std::optional<double> v) { return std::to_string(static_cast<int>(*v + 0.5)) + " %"; };
    if (s && s->cpuPercent) foot += (foot.empty() ? "" : " · ") + std::string("CPU ") + pct(s->cpuPercent);
    if (s && s->ramPercent) foot += " · RAM " + pct(s->ramPercent);
    put(pad, y + fSmall.ascent, foot, cDim, fSmall, inner);
    y += fSmall.height() + s3;

    // Ações: o Centro de Segurança em largura total; Atualizar e Abrir CyberSafe por baixo.
    const int bh = fBody.height() + 2 * s2;
    buttons[Center] = {pad, y, inner, bh};
    y += bh + s2;
    const int half = (inner - s2) / 2;
    buttons[Refresh] = {pad, y, half, bh};
    buttons[Open] = {pad + half + s2, y, inner - half - s2, bh};
    if (paint) {
        auto drawButton = [&](ButtonId id, const char* label, bool primary, bool enabled) {
            const Button& b = buttons[id];
            const unsigned long base = primary && enabled ? cAccentFill : cRaised;
            fill(b.x, b.y, b.w, b.h, r1, hover == id && enabled && !primary ? cOutline : base);
            const std::string text = nigor_text::fit(dpy, fBody, label, b.w - 2 * s2);
            const int tw = nigor_text::width(dpy, fBody, text);
            put(b.x + (b.w - tw) / 2, b.y + (b.h - fBody.height()) / 2 + fBody.ascent, text,
                enabled ? cText : cDim, fBody);
        };
        drawButton(Center, "Abrir o Centro de Segurança", true, centerInstalled);
        drawButton(Refresh, "Atualizar", false, !(poller && poller->busy()));
        drawButton(Open, "Abrir CyberSafe", false, appInstalled);
        const Button& c = buttons[Close];
        XSetForeground(dpy, gc, hover == Close ? cText : cDim);
        XSetLineAttributes(dpy, gc, 2, LineSolid, CapRound, JoinRound);
        const int m = c.w / 3;
        XDrawLine(dpy, d, gc, c.x + m, c.y + m, c.x + c.w - m, c.y + c.h - m);
        XDrawLine(dpy, d, gc, c.x + m, c.y + c.h - m, c.x + c.w - m, c.y + m);
        XSetLineAttributes(dpy, gc, 0, LineSolid, CapButt, JoinMiter);
        if (focus >= 0) {   // foco de teclado visível
            const Button& f = buttons[focus];
            XSetForeground(dpy, gc, cAccent);
            XDrawRectangle(dpy, d, gc, f.x - 2, f.y - 2, static_cast<unsigned>(f.w + 3),
                           static_cast<unsigned>(f.h + 3));
        }
    }
    y += bh + pad;
    return y;
}

bool growUp = true;   // painel acima da barra: cresce para cima, a base fica no sítio

void reshape() {
    const Pixmap mask = XCreatePixmap(dpy, win, static_cast<unsigned>(W), static_cast<unsigned>(H), 1);
    const GC mgc = XCreateGC(dpy, mask, 0, nullptr);
    XSetForeground(dpy, mgc, 0);
    XFillRectangle(dpy, mask, mgc, 0, 0, static_cast<unsigned>(W), static_cast<unsigned>(H));
    ember::rounded(dpy, mask, mgc, 0, 0, W, H, nigor_appearance::r2, 1);   // cantos dos painéis
    XShapeCombineMask(dpy, win, ShapeBounding, 0, 0, mask, ShapeSet);
    XFreeGC(dpy, mgc);
    XFreePixmap(dpy, mask);
}

void draw() {
    const auto snap = poller->latest();
    const int need = render(None, snap, false);
    if (need != H) {
        if (growUp) winY = std::max(0, winY + H - need);   // nunca acima do ecrã
        H = need;
        XMoveResizeWindow(dpy, win, winX, winY, static_cast<unsigned>(W), static_cast<unsigned>(H));
        reshape();
    }
    if (glass.due(dpy, win, nigor_appearance::r2))
        cDim = ember::color(dpy, glass.dim(nigor_appearance::tokens(nigor_appearance::light()).textDim));
    const Pixmap buf = XCreatePixmap(dpy, win, static_cast<unsigned>(W), static_cast<unsigned>(H),
                                     static_cast<unsigned>(DefaultDepth(dpy, DefaultScreen(dpy))));
    render(buf, snap, true);
    XCopyArea(dpy, buf, win, gc, 0, 0, static_cast<unsigned>(W), static_cast<unsigned>(H), 0, 0);
    XFreePixmap(dpy, buf);
    XFlush(dpy);
    dirty = false;
}

void activate(int id) {
    if (id == Close) running = false;
    else if (id == Refresh && !poller->busy()) { poller->refreshNow(); dirty = true; }
    else if (id == Open && appInstalled) { cs::Client(config).openApp(); running = false; }
    else if (id == Center && centerInstalled) { sec::spawnDetached({sec::centerBinary()}); running = false; }
}

int hit(int x, int y) {
    for (int i = 0; i < kButtons; ++i) {
        const Button& b = buttons[i];
        if (x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h) return i;
    }
    return -1;
}

void handle(XEvent& e) {
    glass.event(e);
    switch (e.type) {
        case Expose: if (e.xexpose.count == 0) dirty = true; break;
        case ButtonPress:
            if (e.xbutton.button == Button1) { const int id = hit(e.xbutton.x, e.xbutton.y); if (id >= 0) activate(id); }
            break;
        case MotionNotify: {
            const int id = hit(e.xmotion.x, e.xmotion.y);
            if (id != hover) { hover = id; dirty = true; }
            break;
        }
        case LeaveNotify: if (hover != -1) { hover = -1; dirty = true; } break;
        case KeyPress: {
            const KeySym key = XLookupKeysym(&e.xkey, 0);
            if (key == XK_Escape) running = false;
            else if (key == XK_Tab || key == XK_ISO_Left_Tab) {
                const int step = (e.xkey.state & ShiftMask) || key == XK_ISO_Left_Tab ? kButtons - 1 : 1;
                focus = (std::max(focus, 0) + step) % kButtons;
                dirty = true;
            } else if ((key == XK_Return || key == XK_KP_Enter || key == XK_space) && focus >= 0)
                activate(focus);
            else if (key == XK_F5) activate(Refresh);
            break;
        }
        case ClientMessage:   // outro clique no botão da barra: fechar
            if (e.xclient.message_type == aOwner) running = false;
            break;
        case SelectionClear: running = false; break;
        case PropertyNotify:
            if (nigor_appearance::changed(dpy, e)) { loadPalette(); dirty = true; }
            break;
        default: break;
    }
}

void startUpdateCheck() {
    if (const auto cached = sec::loadUpdateCache(kUpdateCacheSeconds)) {
        auto parsed = cs::parseUpdate(*cached);
        if (parsed.ok()) { std::lock_guard lock(updateMutex); update = parsed; return; }
    }
    updateWorker = std::thread([] {
        auto r = sec::checkUpdates(config);
        { std::lock_guard lock(updateMutex); update = std::move(r); }
        wake();
    });
}

void stampNow() {
    char text[32];
    const time_t now = time(nullptr);
    std::tm local{};
    localtime_r(&now, &local);
    std::strftime(text, sizeof text, "Atualizado às %H:%M:%S", &local);
    stamp = text;
}

int run(int argc, char** argv) {
    std::optional<mixer_anchor::Anchor> anchor;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--anchor") && i + 5 < argc) {
            anchor = mixer_anchor::parse(argv[i + 1], argv[i + 2], argv[i + 3], argv[i + 4], argv[i + 5]);
            i += 5;
        } else if (!std::strcmp(argv[i], "--status-binary") && i + 1 < argc) config.statusBinary = argv[++i];
        else if (!std::strcmp(argv[i], "--update-binary") && i + 1 < argc) config.updateBinary = argv[++i];
        else {
            std::fprintf(stderr, "uso: nigor-security [--anchor X Y W H bottom|top|left|right] "
                                 "[--status-binary CAMINHO] [--update-binary CAMINHO] | --selftest\n");
            return 2;
        }
    }
    dpy = XOpenDisplay(nullptr);
    if (!dpy) { std::fprintf(stderr, "nigor-security: sem ligação ao X\n"); return 1; }
    const int scr = DefaultScreen(dpy);
    const Window root = RootWindow(dpy, scr);

    // Uma só instância: se já houver painel, pede-lhe que feche e sai.
    aOwner = XInternAtom(dpy, "_NIGOR_SECURITY_PANEL", False);
    if (const Window other = XGetSelectionOwner(dpy, aOwner); other != None) {
        XEvent e{};
        e.xclient.type = ClientMessage;
        e.xclient.window = other;
        e.xclient.message_type = aOwner;
        e.xclient.format = 32;
        XSendEvent(dpy, other, False, NoEventMask, &e);
        XCloseDisplay(dpy);
        return 0;
    }

    loadPalette();
    std::string fs = nigor_appearance::setting("appearance", "font_size");
    const int px = std::clamp(fs.empty() ? 13 : std::atoi(fs.c_str()), 10, 20);
    fBody = nigor_text::open(dpy, px);
    fSmall = nigor_text::open(dpy, std::max(10, px - 2));
    fTitle = nigor_text::open(dpy, px + 4, true);
    if (!fBody || !fSmall || !fTitle) { std::fprintf(stderr, "nigor-security: sem fonte\n"); return 1; }
    appInstalled = access(config.appBinary.c_str(), X_OK) == 0;
    centerInstalled = access(sec::centerBinary().c_str(), X_OK) == 0;
    if (pipe2(wakePipe, O_CLOEXEC | O_NONBLOCK) != 0) wakePipe[0] = wakePipe[1] = -1;
    // Painel visível: estado a cada 10 s (CONTRATO), uma consulta de cada vez.
    poller = std::make_unique<cs::AsyncPoller>(cs::Client(config), std::chrono::seconds(10), [] { wake(); });
    gc = XCreateGC(dpy, root, 0, nullptr);
    H = render(None, std::nullopt, false);

    // Sem âncora (arranque manual): canto inferior direito, sempre dentro do ecrã.
    int x = std::max(0, DisplayWidth(dpy, scr) - W - 16);
    int y = std::max(8, DisplayHeight(dpy, scr) - H - 64);
    if (anchor) {
        growUp = anchor->edge == mixer_anchor::Edge::Bottom;
        if (const auto placed = mixer_anchor::place(*anchor, mixer_anchor::monitors(dpy), W, H,
                                                    mixer_anchor::workArea(dpy))) {
            x = placed->x; y = placed->y; W = placed->w; H = placed->h;
        }
    }
    winX = x;
    winY = y;

    XSetWindowAttributes attrs{};
    attrs.override_redirect = True;
    attrs.background_pixel = cBg;
    attrs.event_mask = ExposureMask | ButtonPressMask | PointerMotionMask | LeaveWindowMask |
                       KeyPressMask | StructureNotifyMask;
    win = XCreateWindow(dpy, root, x, y, static_cast<unsigned>(W), static_cast<unsigned>(H), 0,
                        CopyFromParent, InputOutput, CopyFromParent,
                        CWOverrideRedirect | CWBackPixel | CWEventMask, &attrs);
    XStoreName(dpy, win, "NigorOS - CyberSafe");
    const char* title = "NigorOS — CyberSafe";
    XChangeProperty(dpy, win, XInternAtom(dpy, "_NET_WM_NAME", False), XInternAtom(dpy, "UTF8_STRING", False),
                    8, PropModeReplace, reinterpret_cast<const unsigned char*>(title),
                    static_cast<int>(std::strlen(title)));
    XClassHint hint{const_cast<char*>("nigor-security"), const_cast<char*>("NigorSecurity")};
    XSetClassHint(dpy, win, &hint);
    XSetSelectionOwner(dpy, aOwner, win, CurrentTime);
    if (XGetSelectionOwner(dpy, aOwner) != win) { XCloseDisplay(dpy); return 0; }

    reshape();

    nigor_appearance::subscribe(dpy);
    XMapRaised(dpy, win);
    XEvent e{};
    do XWindowEvent(dpy, win, StructureNotifyMask, &e); while (e.type != MapNotify);
    XSetInputFocus(dpy, win, RevertToParent, CurrentTime);

    poller->start();
    startUpdateCheck();
    bool wasBusy = false;
    while (running) {
        while (running && XPending(dpy)) { XNextEvent(dpy, &e); handle(e); }
        if (!running) break;
        if (glass.due(dpy, win, nigor_appearance::r2)) {
            cDim = ember::color(dpy, glass.dim(nigor_appearance::tokens(nigor_appearance::light()).textDim));
            dirty = true;
        }
        if (dirty) draw();
        pollfd fds[2] = {{ConnectionNumber(dpy), POLLIN, 0}, {wakePipe[0], POLLIN, 0}};
        poll(fds, wakePipe[0] >= 0 ? 2 : 1, glass.wait() < 0 ? 250 : std::min(250, glass.wait()));
        if (wakePipe[0] >= 0 && (fds[1].revents & POLLIN)) {
            char b[64];
            while (read(wakePipe[0], b, sizeof b) > 0) {}
            stampNow();
            dirty = true;
        }
        if (poller->busy() != wasBusy) { wasBusy = !wasBusy; dirty = true; }   // "A atualizar…"
    }
    XDestroyWindow(dpy, win);
    XCloseDisplay(dpy);
    // Sem esperar pelas threads: uma consulta pendente pode demorar até 8 s e o
    // processo filho dela termina sozinho. Nada fica por gravar.
    std::fflush(nullptr);
    _exit(0);
}

// ======================= self-test =======================

int selftest() {
    int failures = 0, checks = 0;
    auto check = [&](bool ok, const char* what) {
        ++checks;
        if (!ok) { ++failures; std::printf("FALHA: %s\n", what); }
    };
    // Forma real devolvida pelo 0.2.4-2 em 2026-11-14 (ClamAV/YARA não instalados).
    const std::string real =
        R"({"version":1,"serviceRunning":true,"protection":{"status":"critical","enabled":false},)"
        R"("engines":{"clamav":"unavailable","yara":"unavailable","hashDb":"active","native":"active"},)"
        R"("engineReasons":{"clamav":"not-installed","yara":"not-installed","hashDb":null,"native":null},)"
        R"("latestScan":{"status":"completed","endedAt":"2026-11-14T20:45:02.519Z","filesAnalyzed":4,)"
        R"("filesFailed":0,"filesInconclusive":4,"threatsFound":0},"history":[],"alerts":[],)"
        R"("alertsScope":"service-session","metrics":{"cpuPercent":64,"ramPercent":48}})";
    const auto r = cs::parseStatus(real);
    check(r.ok() && r.value->serviceRunning == true && r.value->monitoringEnabled == false, "estado real lido");
    const cs::Status& st = *r.value;
    check(cs::engineText(st.engines.clamav) == "Não instalado" && cs::engineText(st.engines.native) == "Ativo",
          "motores pelo engineText do adaptador");
    check(!st.clamavDatabaseVersion && !st.clamavPublishedAt, "versões antigas mantêm a data das assinaturas desconhecida");
    const auto novo = cs::parseStatus(
        R"({"version":1,"engines":{"clamav":"degraded"},"engineReasons":{"clamav":"definitions-stale"},)"
        R"("definitions":{"clamav":{"databaseVersion":"28182","publishedAt":"2026-11-13T00:00:00Z"}}})");
    check(novo.ok() && cs::engineText(novo.value->engines.clamav) == "Assinaturas desatualizadas" &&
          novo.value->clamavDatabaseVersion == "28182" && novo.value->clamavPublishedAt == "2026-11-13T00:00:00Z",
          "aviso e metadados da base ClamAV no contrato atualizado");
    check(sec::headline(st) == "Monitorização desligada" && sec::tone(r) == Tone::Bad, "monitorização desligada é má");
    check(sec::scanCounts(*st.latestScan) == "4 analisados · 0 falhas · 4 inconclusivos · 0 ameaças", "contagens");
    check(!st.latestScan->clean() && sec::scanTone(*st.latestScan) == Tone::Warn, "inconclusivo não é limpo");

    cs::Status on = st;
    on.monitoringEnabled = true;
    on.protection = cs::ProtectionStatus::Safe;
    check(sec::headline(on) == "Proteção incompleta" && sec::tone({on, {}}) == Tone::Warn,
          "safe com motores em falta não é proteção completa");
    check(sec::detail(on).rfind("2 de 4", 0) == 0, "conta os motores em falta");
    on.engines.clamav.state = on.engines.yara.state = cs::EngineState::Active;
    check(sec::headline(on) != "Proteção completa" && sec::tone({on, {}}) != Tone::Good,
          "sem prevenção confirmada não é proteção completa");
    on.preventionConfirmed = true;
    check(sec::headline(on) == "Proteção completa" && sec::tone({on, {}}) == Tone::Good, "tudo ativo e safe");
    on.engines.yara.state = cs::EngineState::Unknown;
    check(sec::headline(on) != "Proteção completa" && sec::engineTone(on.engines.yara) == Tone::Neutral,
          "motor desconhecido nunca conta como ativo");

    const auto noFields = cs::parseStatus(R"({"version":1})");
    check(noFields.ok() && sec::headline(*noFields.value) == "Monitorização desligada" &&
          sec::tone(noFields) == Tone::Bad, "campos ausentes nunca são seguros");
    check(!cs::parseStatus(R"({"version":2})").ok(), "versão desconhecida recusada");
    check(!cs::parseStatus("isto não é json").ok(), "lixo recusado");

    const cs::Result<cs::Status> offline{std::nullopt, {cs::ErrorKind::Offline, "x"}};
    check(summarize(offline).tone == Tone::Bad && summarize(offline).title == "Serviço CyberSafe sem resposta",
          "serviço sem resposta");
    const cs::Result<cs::Status> late{std::nullopt, {cs::ErrorKind::Timeout, "x"}};
    check(summarize(late).title == "Estado não verificado", "timeout identificado");
    check(summarize(std::nullopt).tone == Tone::Neutral, "antes da primeira leitura");
    check(sec::offline(offline) && !sec::offline(late), "desligado ≠ sem resposta a tempo");
    {
        cs::Status stopped; stopped.serviceRunning = false;
        check(sec::offline({stopped, {}}) && sec::tone({stopped, {}}) == Tone::Bad, "serviço parado: desligado e nunca seguro");
        cs::Status a1;
        a1.alerts.push_back({"threat.detected", std::string("critical"), std::string("2026-11-16T12:00:00Z")});
        sec::AlertTracker tr;
        check(tr.fresh(a1).empty(), "avisos: o que já existia não é anunciado");
        a1.alerts.push_back({"quarantine.failed", std::string("high"), std::string("2026-11-16T12:01:00Z")});
        a1.alerts.push_back({"engine.health", std::string("low"), std::string("2026-11-16T12:01:01Z")});
        const auto fresh = tr.fresh(a1);
        check(fresh.size() == 2 && tr.fresh(a1).empty(), "avisos: novos uma só vez");
        check(sec::notice(fresh[0]) && sec::notice(fresh[0])->critical && !sec::notice(fresh[1]),
              "avisos: quarentena falhada é crítica, rotina não incomoda");
        const auto u = sec::parseUnitState("enabled\n", 0, "active\n");
        const auto d = sec::parseUnitState("disabled\n", 1, "inactive\n");
        const auto n = sec::parseUnitState("not-found\n", 4, "inactive\n");
        check(u.installed && u.enabledAtLogin && u.active && d.installed && !d.enabledAtLogin && !d.active &&
              !n.installed && !sec::parseUnitState("", 1, "").known, "estado da unidade systemd");
    }

    const auto alerts = cs::parseStatus(
        R"({"version":1,"alerts":[{"type":"threat.detected","severity":"high","timestamp":"2026-11-14T20:00:00Z"},)"
        R"({"type":"novo.tipo"},{"severity":"low"}]})");
    check(alerts.ok() && alerts.value->alerts.size() == 2 &&
          sec::alertLabel(alerts.value->alerts[0].type) == "Ameaça detetada" &&
          sec::severityLabel(alerts.value->alerts[0].severity) == "alta" &&
          sec::alertLabel("novo.tipo") == "novo.tipo" &&
          sec::severityLabel(std::nullopt) == "gravidade desconhecida", "alertas do contrato v1");

    const auto upd = cs::parseUpdate(
        R"({"schema":1,"state":"available","installed":"0.2.4-2","available":{"version":"0.2.5-1","size":1048576,"signature":"ed25519-verified"}})");
    check(upd.ok() && sec::updateText(*upd.value) == "Nova versão disponível: 0.2.5-1" && upd.value->signatureVerified,
          "atualização disponível e assinada");
    check(sec::localTime("não é data") == "não é data" && sec::localTime("2026-11-14T00:27:45Z").size() == 11, "datas");

    // Cliente ausente: o adaptador diz NotInstalled, sem bloquear.
    cs::ClientConfig missing;
    missing.statusBinary = "/nao/existe/cybersafe-nigor-status";
    const auto none = cs::Client(missing).status();
    check(!none.ok() && none.error.kind == cs::ErrorKind::NotInstalled, "cliente ausente");

    std::printf("security selftest: %d verificações, %d falhas\n", checks, failures);
    return failures ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
    config.updateBinary = sec::updateBinary();
    if (argc > 1 && !std::strcmp(argv[1], "--selftest")) return selftest();
    return run(argc, argv);
}

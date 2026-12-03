// nigor-security-center — Centro de Segurança do NigorOS.
//
// Adaptação NigorOS do Security Center de referência do CyberSafe
// (third_party/cybersafe/reference/security_center.cpp, pacote 0.2.4-2). Mantém
// as seis secções, o adaptador oficial e as regras de honestidade da referência;
// o que muda é só a integração no Nigor:
//   · Tema   → nigorTheme() lê os tokens de src/ui/appearance.h e o tamanho da
//              letra das Definições, e acompanha a mudança de tema em direto;
//   · Texto  → nigor_text (Xft com recuo para fontes bitmap), duplo buffer;
//   · Janela → uma só instância (um segundo arranque traz a janela à frente);
//   · Scanner→ escolher ficheiro ou pasta, caminho validado antes do pedido;
//   · Atualizações → verificar, descarregar e pedir a instalação ao sistema;
//   · Avisos → NotificationSink ligado às notificações do NigorOS (só alertas reais e novos).
// Dados SÓ do adaptador cybersafe/nigor.hpp e dos clientes oficiais. Sem endpoints novos.
//
// uso: nigor-security-center [--status-binary CAMINHO] [--update-binary CAMINHO]
//                            [--self-test [--screenshot-prefix PREFIXO]] | --selftest
#include "security_common.h"   // antes do X11 (macro Status)

#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>

#include "appearance.h"
#include "ember.h"
#include "dynamic_glass.h"
#include "text.h"
#include "icon_image.h"
#undef Status

#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <set>
#include <sys/select.h>
#include <sys/stat.h>
#include <zlib.h>

using namespace cybersafe;
namespace sec = nigor_security;

// NIGOR_FIREWALL só para ensaios antes de instalar.
// Logótipo próprio do Centro (diferente do ícone da app CyberSafe).
inline std::string logoPath() {
    const char* t = std::getenv("NIGOR_SECURITY_LOGO");
    if (t && *t == '/') return t;
    for (const char* p : {"/usr/local/share/icons/hicolor/256x256/apps/nigor-security-center.png",
                          "/nigor/share/icons/hicolor/256x256/apps/nigor-security-center.png"})
        if (access(p, R_OK) == 0) return p;
    return {};
}
inline std::string firewallBinary() {
    const char* t = std::getenv("NIGOR_FIREWALL");
    return t && *t == '/' ? t : "/nigor/bin/nigor-firewall";
}
constexpr const char* kZenity = "/usr/bin/zenity";
constexpr const char* kXterm = "/usr/bin/xterm";

// ───────────── Pontos de adaptação ─────────────
struct Theme {
    const char *bg, *surface, *surfaceHi, *fg, *muted, *accent, *accentFill, *ok, *warn, *crit, *outline, *sheen;
    int fontPx;
};
/// Tokens reais do NigorOS (src/ui/appearance.h). O «ok» é o texto normal: no
/// Nigor o carmesim é fita de estado, não cor de texto corrido.
Theme nigorTheme() {
    const nigor_appearance::Tokens& t = nigor_appearance::tokens(nigor_appearance::light());
    const std::string fs = nigor_appearance::setting("appearance", "font_size");
    const int px = std::clamp(fs.empty() ? 13 : std::atoi(fs.c_str()), 10, 20);
    return {t.bg, t.surface, t.raised, t.text, t.textDim, t.accent, t.accentFill,
            t.text, t.warn, t.error, t.outline, t.sheen, px};
}

/// Avisos fora da janela: notificações do NigorOS (nigor-notify), clicar abre este Centro.
struct NotificationSink {
    virtual ~NotificationSink() = default;
    virtual void securityStateChanged(const Status&) {}
};
class NotifySink : public NotificationSink {
  public:
    std::vector<Alert> fresh(const Status& s) { return tracker_.fresh(s); }
    void securityStateChanged(const Status& s) override {
        const auto news = fresh(s);
        if (news.empty() || sec::appWindowOpen()) return;
        std::vector<sec::Notice> notices;
        for (const Alert& a : news) if (auto n = sec::notice(a)) notices.push_back(*n);
        if (notices.size() == 1) sec::notify(notices[0], sec::centerBinary());
        else if (notices.size() > 1) {
            bool crit = false;
            for (const auto& n : notices) crit = crit || n.critical;
            sec::notify({std::to_string(notices.size()) + " alertas de segurança",
                         "Abra o Centro de Segurança para ver o que o CyberSafe encontrou.", crit}, sec::centerBinary());
        }
    }
  private:
    sec::AlertTracker tracker_;
};

// ───────────── Janela ─────────────
enum class Tab { Overview, Scanner, Engines, History, Updates, Settings };
static const std::pair<Tab, const char*> kTabs[] = {
    {Tab::Overview, "Visão geral"}, {Tab::Scanner, "Scanner"}, {Tab::Engines, "Motores"},
    {Tab::History, "Histórico e alertas"}, {Tab::Updates, "Atualizações"}, {Tab::Settings, "Definições"},
};

struct Button { int x, y, w, h; std::string id; };

// Caminho para o Scanner: absoluto, existente, ficheiro ou pasta, sem ligações
// simbólicas (o cliente recusa-as com o mesmo código de «serviço indisponível»,
// por isso a causa é dita aqui antes do pedido).
std::optional<std::string> pathProblem(std::string p) {
    while (p.size() > 1 && p.back() == '/') p.pop_back();
    if (p.empty() || p[0] != '/') return "Indique um caminho absoluto (começa por /).";
    struct stat st{};
    if (lstat(p.c_str(), &st) != 0) return "Esse caminho não existe.";
    if (S_ISLNK(st.st_mode)) return "Ligações simbólicas não são aceites: escolha o destino real.";
    if (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode)) return "Escolha um ficheiro ou uma pasta.";
    return std::nullopt;
}

class SecurityCenter {
  public:
    SecurityCenter(Client client, NotificationSink& sink) : client_(std::move(client)), sink_(sink) {
        if (pipe2(wake_, O_CLOEXEC | O_NONBLOCK) != 0) wake_[0] = wake_[1] = -1;
        // Janela visível: estado a cada 10 s (CONTRATO), uma consulta de cada vez.
        poller_ = std::make_unique<AsyncPoller>(client_, std::chrono::seconds(10), [this] { wake(); });
    }

    bool open(bool selfTest) {
        dpy_ = XOpenDisplay(nullptr);
        if (!dpy_) { std::cerr << "nigor-security-center: sem sessão X11 (DISPLAY).\n"; exitNow(1); }
        const int scr = DefaultScreen(dpy_);
        const Window root = RootWindow(dpy_, scr);
        // Uma só instância: o segundo arranque (barra, menu, Definições) traz a primeira à frente.
        aOwner_ = XInternAtom(dpy_, "_NIGOR_SECURITY_CENTER", False);
        if (!selfTest) {
            if (const Window other = XGetSelectionOwner(dpy_, aOwner_); other != None) {
                XEvent e{};
                e.xclient.type = ClientMessage;
                e.xclient.window = other;
                e.xclient.message_type = aOwner_;
                e.xclient.format = 32;
                XSendEvent(dpy_, other, False, NoEventMask, &e);
                XFlush(dpy_);
                return false;
            }
        }
        loadTheme();
        gc_ = XCreateGC(dpy_, root, 0, nullptr);
        const int sw = DisplayWidth(dpy_, scr), sh = DisplayHeight(dpy_, scr);
        w_ = std::min(w_, sw - 40);
        h_ = std::min(h_, sh - 80);
        XSetWindowAttributes attrs{};
        attrs.background_pixel = c_.bg;
        attrs.event_mask = ExposureMask | ButtonPressMask | KeyPressMask | StructureNotifyMask;
        win_ = XCreateWindow(dpy_, root, std::max(0, (sw - w_) / 2), std::max(0, (sh - h_) / 2), w_, h_, 0,
                             CopyFromParent, InputOutput, CopyFromParent, CWBackPixel | CWEventMask, &attrs);
        XStoreName(dpy_, win_, "Centro de Seguranca");
        const char* title = "Centro de Segurança";
        XChangeProperty(dpy_, win_, XInternAtom(dpy_, "_NET_WM_NAME", False), XInternAtom(dpy_, "UTF8_STRING", False),
                        8, PropModeReplace, reinterpret_cast<const unsigned char*>(title),
                        static_cast<int>(std::strlen(title)));
        XClassHint hint{const_cast<char*>("nigor-security-center"), const_cast<char*>("NigorSecurityCenter")};
        XSetClassHint(dpy_, win_, &hint);
        XSizeHints size{};
        size.flags = PMinSize;
        size.min_width = 640;
        size.min_height = 420;
        XSetWMNormalHints(dpy_, win_, &size);
        wmDelete_ = XInternAtom(dpy_, "WM_DELETE_WINDOW", False);
        XSetWMProtocols(dpy_, win_, &wmDelete_, 1);
        loadLogo();
        if (!selfTest) XSetSelectionOwner(dpy_, aOwner_, win_, CurrentTime);
        nigor_appearance::subscribe(dpy_);
        XMapWindow(dpy_, win_);
        poller_->start();
        checkUpdates();   // CONTRATO: atualizações ao abrir
        return true;
    }

    // Termina sem deixar processos: os auxiliares (zenity, consultas, descarga)
    // estão no grupo de processos deste programa e recebem SIGTERM; a instalação
    // corre noutra sessão e nunca é interrompida a meio do pacman.
    [[noreturn]] void exitNow(int code) {
        if (dpy_) {
            if (win_) XDestroyWindow(dpy_, win_);
            XCloseDisplay(dpy_);
        }
        std::fflush(nullptr);
        signal(SIGTERM, SIG_IGN);
        if (getpgrp() == getpid()) kill(0, SIGTERM);
        _exit(code);
    }

    /// Captura a janela para PNG (só para provas de teste; nenhum dado sai da máquina).
    bool screenshot(const std::string& file) {
        XWindowAttributes wa;
        XGetWindowAttributes(dpy_, win_, &wa);
        XImage* img = XGetImage(dpy_, win_, 0, 0, wa.width, wa.height, AllPlanes, ZPixmap);
        if (!img) return false;
        std::string raw;
        for (int y = 0; y < wa.height; ++y) {
            raw += '\0';
            for (int x = 0; x < wa.width; ++x) {
                unsigned long px = XGetPixel(img, x, y);
                raw += char((px >> 16) & 0xff); raw += char((px >> 8) & 0xff); raw += char(px & 0xff);
            }
        }
        XDestroyImage(img);
        uLongf len = compressBound(raw.size());
        std::string z(len, '\0');
        if (compress2(reinterpret_cast<Bytef*>(z.data()), &len, reinterpret_cast<const Bytef*>(raw.data()), raw.size(), 9) != Z_OK) return false;
        z.resize(len);
        auto be = [](uint32_t v) { std::string b(4, '\0'); b[0] = char(v >> 24); b[1] = char(v >> 16); b[2] = char(v >> 8); b[3] = char(v); return b; };
        auto chunk = [&](const char* type, const std::string& data) {
            std::string td = std::string(type, 4) + data;
            return be(static_cast<uint32_t>(data.size())) + td + be(static_cast<uint32_t>(crc32(0, reinterpret_cast<const Bytef*>(td.data()), td.size())));
        };
        std::string ihdr = be(wa.width) + be(wa.height) + std::string("\x08\x02\x00\x00\x00", 5);
        std::ofstream out(file, std::ios::binary);
        out << std::string("\x89PNG\r\n\x1a\n", 8) << chunk("IHDR", ihdr) << chunk("IDAT", z) << chunk("IEND", "");
        return static_cast<bool>(out);
    }
    std::string shotPrefix;
    std::optional<Tab> startTab;

    /// Ciclo de eventos: X11 + pipe de despertar do poller/trabalhadores. Nunca bloqueia em I/O do CyberSafe.
    int run(bool selfTest) {
        if (startTab) tab_ = *startTab;
        refreshUnit();
        refreshFirewall();
        const int xfd = ConnectionNumber(dpy_);
        int frames = 0;
        while (!quit_) {
            while (XPending(dpy_)) { XEvent e; XNextEvent(dpy_, &e); handle(e); }
            if (quit_) break;
            if (selfTest) {
                auto snap = poller_->latest();
                bool updateKnown;
                { std::lock_guard l(jobM_); updateKnown = update_.has_value(); }
                if (snap && updateKnown) {   // percorre os separadores uma vez e termina
                    tab_ = kTabs[frames % 6].first;
                    redraw();
                    XSync(dpy_, False);
                    if (!shotPrefix.empty()) screenshot(shotPrefix + std::to_string(frames) + ".png");
                    if (++frames >= 6) {
                        std::cout << "self-test: " << (snap->ok() ? "estado lido" : "erro: " + snap->error.message) << "\n";
                        return 0;
                    }
                    continue;
                }
            }
            if (dirty_) redraw();
            fd_set fds;
            FD_ZERO(&fds);
            FD_SET(xfd, &fds);
            if (wake_[0] >= 0) FD_SET(wake_[0], &fds);
            const int gw = glass_.wait();
            timeval tv{gw >= 0 ? 0 : 1, gw >= 0 ? gw * 1000 : 0};
            const int n = select(std::max(xfd, wake_[0]) + 1, &fds, nullptr, nullptr, &tv);
            if (wake_[0] >= 0 && n > 0 && FD_ISSET(wake_[0], &fds)) {
                char b[64];
                while (read(wake_[0], b, sizeof b) > 0) {}
                onWake();
            }
            if (n == 0 && busyAny()) dirty_ = true;   // relógio de «A descarregar… 12 s»
            if (glass_.due(dpy_, win_)) dirty_ = true;
            if (poller_->busy() != polling_) { polling_ = !polling_; dirty_ = true; }
        }
        return 0;
    }

  private:
    // ── estado ──
    Client client_;
    NotificationSink& sink_;
    std::unique_ptr<AsyncPoller> poller_;
    int wake_[2]{-1, -1};
    Display* dpy_ = nullptr;
    Window win_{};
    GC gc_{};
    Atom wmDelete_{}, aOwner_{};
    nigor_text::Font font_, bold_, title_, small_;
    struct Pix { unsigned long bg, surface, surfaceHi, fg, muted, accent, accentFill, ok, warn, crit, outline, sheen; } c_{};
    int w_ = 880, h_ = 600;
    int dy_ = 0, bottom_ = 0, scroll_ = 0, maxScroll_ = 0;
    Tab scrollTab_ = Tab::Overview;
    Tab tab_ = Tab::Overview;
    bool quit_ = false, dirty_ = true, polling_ = false;
    std::vector<Button> buttons_;
    Drawable d_ = None;
    // Tudo o que os trabalhadores escrevem fica sob jobM_.
    std::mutex jobM_;
    std::string path_;
    bool confirming_ = false;
    std::string jobMessage_;
    sec::UnitState unit_;
    std::string unitMessage_;
    std::string fwService_, fwProfile_, fwMessage_;
    bool fwBad_ = false, fwBusy_ = false, fwConfirm_ = false;
    bool unitBad_ = false, unitBusy_ = false, unitConfirm_ = false;
    bool jobBad_ = false;
    std::optional<std::string> scanId_;
    std::optional<std::string> scanBaseline_;   // endedAt da última análise quando o pedido foi aceite
    std::optional<ScanSummary> scanAfter_;      // primeira entrada nova no histórico depois do pedido
    std::optional<Result<UpdateStatus>> update_;
    bool updateBusy_ = false, downloadBusy_ = false, installBusy_ = false, installConfirm_ = false;
    std::optional<std::string> downloaded_;     // versão descarregada e verificada (SHA-256 do manifesto)
    std::string updateMessage_;
    bool updateBad_ = false;
    time_t busySince_ = 0;
    std::atomic<int> pickers_{0};

    void wake() { if (wake_[1] >= 0) { char c = 1; if (write(wake_[1], &c, 1) < 0) {} } }
    void onWake() {
        dirty_ = true;
        auto snap = poller_->latest();
        if (!snap || !snap->ok()) return;
        sink_.securityStateChanged(*snap->value);
        std::lock_guard l(jobM_);
        // Uma entrada nova no histórico depois do pedido aceite. O contrato v1 não
        // traz o ID da análise, por isso diz-se «nova entrada», não «a sua análise».
        const auto& ls = snap->value->latestScan;
        if (scanId_ && !scanAfter_ && ls && ls->endedAt != scanBaseline_) scanAfter_ = *ls;
    }
    // Trabalho em segundo plano: a thread fica solta (detach) e o processo termina
    // com exitNow, que não espera por ela.
    template <class F> void background(F f) { std::thread([this, f] { f(); wake(); }).detach(); }
    bool busyAny() { std::lock_guard l(jobM_); return downloadBusy_ || updateBusy_ || installBusy_; }
    void setJob(std::string m, bool bad = false) { std::lock_guard l(jobM_); jobMessage_ = std::move(m); jobBad_ = bad; }

    // ── tema ──
    void loadTheme() {
        const Theme t = nigorTheme();
        auto px = [&](const char* hex) { return ember::color(dpy_, hex); };
        c_ = {px(t.bg), px(t.surface), px(t.surfaceHi), px(t.fg), px(t.muted), px(t.accent), px(t.accentFill),
              px(t.ok), px(t.warn), px(t.crit), px(t.outline), px(t.sheen)};
        for (auto* f : {&font_, &bold_, &title_, &small_}) if (*f) nigor_text::close(dpy_, *f);
        font_ = nigor_text::open(dpy_, t.fontPx);
        bold_ = nigor_text::open(dpy_, t.fontPx, true);
        title_ = nigor_text::open(dpy_, t.fontPx + 5, true);
        small_ = nigor_text::open(dpy_, std::max(10, t.fontPx - 2));
        if (win_) XSetWindowBackground(dpy_, win_, c_.bg);
    }

    // ── logótipo: ícone da janela (_NET_WM_ICON) e cabeçalho da navegação ──
    nigor_icon::Image logo_;
    void loadLogo() {
        nigor_icon::Image src;
        const std::string path = logoPath();
        if (path.empty() || !nigor_icon::loadImageFile(path, src)) return;
        logo_ = nigor_icon::fitToBox(src, 48);
        std::vector<unsigned long> data;
        for (int size : {64, 32}) {
            const auto img = nigor_icon::fitToBox(src, size);
            if (!img.ok()) continue;
            data.push_back(img.w); data.push_back(img.h);
            for (uint32_t v : img.px) data.push_back(v);
        }
        if (!data.empty())
            XChangeProperty(dpy_, win_, XInternAtom(dpy_, "_NET_WM_ICON", False), XA_CARDINAL, 32, PropModeReplace,
                            reinterpret_cast<const unsigned char*>(data.data()), static_cast<int>(data.size()));
    }
    // Mistura o logótipo (alfa reto) sobre a cor de fundo e desenha-o no pixmap.
    void drawLogo(int x, int y, unsigned long under) {
        if (!logo_.ok()) return;
        Visual* vis = DefaultVisual(dpy_, DefaultScreen(dpy_));
        if (vis->c_class != TrueColor || DefaultDepth(dpy_, DefaultScreen(dpy_)) < 24) return;
        XImage* im = XCreateImage(dpy_, vis, DefaultDepth(dpy_, DefaultScreen(dpy_)), ZPixmap, 0, nullptr,
                                  logo_.w, logo_.h, 32, 0);
        if (!im) return;
        im->data = static_cast<char*>(std::malloc(static_cast<size_t>(im->bytes_per_line) * logo_.h));
        const bool overGlass = glassy_ && glass_.panel.g.ready();
        for (int j = 0; j < logo_.h; ++j)
            for (int i = 0; i < logo_.w; ++i) {
                // Sobre o vidro, o fundo de cada píxel é o próprio vidro (não uma cor lisa).
                const unsigned long u = overGlass && x + i < glass_.panel.g.w && y + j < glass_.panel.g.h
                                            ? glass_.panel.g.pixel(x + i, y + j) : under;
                const int br = (u >> 16) & 255, bg = (u >> 8) & 255, bb = u & 255;
                const uint32_t v = logo_.px[j * logo_.w + i];
                const int a = v >> 24;
                const auto mix = [a](int fg, int b) { return (fg * a + b * (255 - a)) / 255; };
                XPutPixel(im, i, j, (unsigned long)(mix((v >> 16) & 255, br) << 16 | mix((v >> 8) & 255, bg) << 8 | mix(v & 255, bb)));
            }
        XPutImage(dpy_, d_, gc_, im, 0, 0, x, y, logo_.w, logo_.h);
        XDestroyImage(im);
    }

    // ── desenho (sobre um pixmap; copiado de uma vez para a janela) ──
    // dy_: deslocamento do conteúdo (scroll); bottom_: fundo do conteúdo sem deslocamento.
    void rect(int x, int y, int w, int h, unsigned long ink, int radius = nigor_appearance::r0) {
        bottom_ = std::max(bottom_, y + h);
        ember::rounded(dpy_, d_, gc_, x, y + dy_, w, h, radius, ink);
    }
    void text(int x, int top, const std::string& s, unsigned long ink, const nigor_text::Font& f, int maxW = 1 << 20) {
        bottom_ = std::max(bottom_, top + f.height());
        XSetForeground(dpy_, gc_, ink);
        nigor_text::draw(dpy_, d_, gc_, f, x, top + dy_ + f.ascent, nigor_text::fit(dpy_, f, s, maxW));
    }
    // Texto partido por palavras; devolve o y seguinte.
    int para(int x, int y, const std::string& s, unsigned long ink, const nigor_text::Font& f, int maxW, int maxLines = 4) {
        std::string current;
        int lines = 0;
        std::size_t at = 0;
        auto flush = [&](const std::string& l) { text(x, y, l, ink, f, maxW); y += f.height() + 2; ++lines; };
        while (at <= s.size()) {
            std::size_t end = s.find(' ', at);
            if (end == std::string::npos) end = s.size();
            const std::string word = s.substr(at, end - at);
            const std::string tried = current.empty() ? word : current + " " + word;
            if (current.empty() || nigor_text::width(dpy_, f, tried) <= maxW || lines == maxLines - 1) current = tried;
            else { flush(current); current = word; }
            at = end + 1;
        }
        if (!current.empty()) flush(current);
        return y;
    }
    int lh() const { return font_.height() + nigor_appearance::s2; }
    int button(int x, int y, const std::string& label, const std::string& id, bool enabled = true, bool primary = false) {
        using namespace nigor_appearance;
        const int w = nigor_text::width(dpy_, font_, label) + 2 * s4, h = font_.height() + 2 * s2;
        rect(x, y, w, h, enabled ? (primary ? c_.accentFill : c_.surfaceHi) : c_.surface, r1);
        text(x + s4, y + s2, label, enabled ? c_.fg : c_.muted, font_);
        if (enabled) buttons_.push_back({x, y + dy_, w, h, id});
        return w;
    }
    int buttonH() const { return font_.height() + 2 * nigor_appearance::s2; }
    unsigned long toneInk(sec::Tone t) {
        return t == sec::Tone::Good ? c_.ok : t == sec::Tone::Warn ? c_.warn : t == sec::Tone::Bad ? c_.crit : c_.muted;
    }
    int navWidth() {
        int w = nigor_text::width(dpy_, title_, "Segurança");
        for (auto& [t, label] : kTabs) w = std::max(w, nigor_text::width(dpy_, font_, label));
        return w + 2 * nigor_appearance::s5;
    }

    nigor_liquid::LiveWindowGlass glass_{"security-center", true};
    bool glassy_ = false;
    void redraw() {
        using namespace nigor_appearance;
        buttons_.clear();
        const Pixmap buf = XCreatePixmap(dpy_, win_, w_, h_, DefaultDepth(dpy_, DefaultScreen(dpy_)));
        d_ = buf;
        const int nav = navWidth();
        glassy_ = glass_.paint(dpy_, buf, gc_, w_, h_);
        if (!glassy_) {
            rect(0, 0, w_, h_, c_.bg);
            // Navegação como nas Definições: superfície à esquerda, fita no separador ativo.
            rect(0, 0, nav, h_, c_.surface);
        }
        rect(0, 0, w_, 3, c_.accentFill);
        int y = s5;
        if (logo_.ok()) { drawLogo(s5, y, c_.surface); y += logo_.h + s2; }
        text(s5, y, "Segurança", c_.fg, title_);
        y += title_.height();
        text(s5, y, "CyberSafe no NigorOS", c_.muted, small_);
        y += small_.height() + s5;
        const int rowH = font_.height() + 2 * s3;
        for (auto& [t, label] : kTabs) {
            if (t == tab_) { rect(0, y, nav, rowH, c_.surfaceHi); rect(0, y, 3, rowH, c_.accent); }
            text(s5, y + s3, label, t == tab_ ? c_.fg : c_.muted, font_, nav - s5 - s2);
            buttons_.push_back({0, y, nav, rowH, std::string("tab:") + label});
            y += rowH + s1;
        }
        const int x0 = nav + s5, cw = w_ - x0 - s5;
        if (tab_ != scrollTab_) { scroll_ = 0; scrollTab_ = tab_; }
        dy_ = -scroll_;
        bottom_ = 0;
        auto snap = poller_->latest();
        if (!snap) text(x0, s5, "A consultar o CyberSafe…", c_.muted, bold_);
        else switch (tab_) {
            case Tab::Overview: drawOverview(x0, cw, *snap); break;
            case Tab::Scanner: drawScanner(x0, cw, *snap); break;
            case Tab::Engines: drawEngines(x0, cw, *snap); break;
            case Tab::History: drawHistory(x0, cw, *snap); break;
            case Tab::Updates: drawUpdates(x0, cw); break;
            case Tab::Settings: drawSettings(x0, cw); break;
        }
        dy_ = 0;
        // O conteúdo que subiu não pisa a margem de cima; o fim fica alcançável.
        if (glassy_) {   // a margem de cima volta a ser vidro (o conteúdo que subiu não a pisa)
            nigor_liquid::Glass& g = glass_.panel.g;
            const int scr = DefaultScreen(dpy_);
            XImage* xi = XCreateImage(dpy_, DefaultVisual(dpy_, scr), (unsigned)DefaultDepth(dpy_, scr), ZPixmap, 0,
                                      reinterpret_cast<char*>(g.out.data()), (unsigned)g.w, (unsigned)g.h, 32, 0);
            if (xi) {
                xi->byte_order = LSBFirst;
                XPutImage(dpy_, buf, gc_, xi, nav, 0, nav, 0, (unsigned)(w_ - nav), (unsigned)s3);
                xi->data = nullptr;
                XDestroyImage(xi);
            }
        } else rect(nav, 0, w_ - nav, s3, c_.bg);
        rect(0, 0, w_, 3, c_.accentFill);
        maxScroll_ = std::max(0, bottom_ + s5 - h_);
        if (scroll_ > maxScroll_) { scroll_ = maxScroll_; dirty_ = true; }
        if (maxScroll_ > 0) {   // indicador discreto de posição
            const int track = h_ - 2 * s3, thumb = std::max(24, track * h_ / (bottom_ + s5));
            rect(w_ - 5, s3 + (track - thumb) * scroll_ / maxScroll_, 3, thumb, c_.surfaceHi, 1);
        }
        XCopyArea(dpy_, buf, win_, gc_, 0, 0, w_, h_, 0, 0);
        XFreePixmap(dpy_, buf);
        d_ = None;
        XFlush(dpy_);
        dirty_ = false;
    }

    bool offline(int x0, int cw, const Result<Status>& s) {
        if (s.ok()) return false;
        int y = nigor_appearance::s5;
        const bool missing = s.error.kind == ErrorKind::NotInstalled;
        text(x0, y, missing ? "CyberSafe não instalado" : s.error.kind == ErrorKind::Timeout ? "Estado não verificado: o CyberSafe não respondeu a tempo"
                    : s.error.kind == ErrorKind::IncompatibleVersion ? "Versão do CyberSafe incompatível" : "Serviço CyberSafe indisponível",
             c_.crit, title_, cw);
        y += title_.height() + nigor_appearance::s2;
        y = para(x0, y, s.error.message + " O estado é desconhecido: não se assume proteção.", c_.muted, font_, cw);
        if (!missing && s.error.kind == ErrorKind::Offline)
            y = para(x0, y, "Abra a aplicação CyberSafe ou ligue a proteção em segundo plano em Definições.",
                     c_.muted, font_, cw);
        y += nigor_appearance::s3;
        const int w = button(x0, y, "Atualizar", "refresh", !polling_);
        button(x0 + w + nigor_appearance::s2, y, "Abrir CyberSafe", "open");
        return true;
    }

    void engineCards(int x0, int y, int cw, const Status& s) {
        using namespace nigor_appearance;
        const std::pair<const char*, const Engine*> engines[] = {
            {"ClamAV", &s.engines.clamav}, {"YARA", &s.engines.yara}, {"HashDB", &s.engines.hashDb}, {"Motor C++", &s.engines.native}};
        const int cols = cw >= 4 * 130 + 3 * s2 ? 4 : 2;
        const int cardW = (cw - (cols - 1) * s2) / cols, cardH = s3 + small_.height() + s1 + bold_.height() + s3;
        for (int i = 0; i < 4; ++i) {
            const int cx = x0 + (i % cols) * (cardW + s2), cy = y + (i / cols) * (cardH + s2);
            rect(cx, cy, cardW, cardH, c_.surface, r2);
            text(cx + s3, cy + s3, engines[i].first, c_.muted, small_, cardW - 2 * s3);
            text(cx + s3, cy + s3 + small_.height() + s1, engineText(*engines[i].second),
                 toneInk(sec::engineTone(*engines[i].second)), bold_, cardW - 2 * s3);
        }
    }
    int engineCardsHeight(int cw) {
        using namespace nigor_appearance;
        const int rows = cw >= 4 * 130 + 3 * s2 ? 1 : 2;
        return rows * (s3 + small_.height() + s1 + bold_.height() + s3) + (rows - 1) * s2;
    }

    void drawOverview(int x0, int cw, const Result<Status>& r) {
        using namespace nigor_appearance;
        if (offline(x0, cw, r)) return;
        const Status& s = *r.value;
        const sec::Tone tone = sec::tone(r);
        int y = s5;
        rect(x0, y + s1, 10, 10, tone == sec::Tone::Good ? c_.accent : toneInk(tone), 5);   // a fita marca o estado
        text(x0 + 10 + s2, y - 4, sec::headline(s), tone == sec::Tone::Good ? c_.fg : toneInk(tone), title_, cw - 20);
        y += title_.height();
        y = para(x0, y, sec::detail(s) + (fullyProtected(s) ? "" : " Proteção completa só com serviço, monitorização e os quatro motores ativos."),
                 c_.muted, font_, cw, 2);
        y += s2;
        text(x0, y, "Serviço: " + sec::serviceText(s.serviceRunning), s.serviceRunning == true ? c_.fg : c_.crit, font_, cw / 2);
        text(x0 + cw / 2, y, "Monitorização: " + sec::monitoringText(s.monitoringEnabled),
             s.monitoringEnabled == true ? c_.fg : c_.crit, font_, cw / 2);
        y += lh() + s2;
        engineCards(x0, y, cw, s);
        y += engineCardsHeight(cw) + s4;
        text(x0, y, "Última análise", c_.fg, bold_);
        y += lh();
        if (!s.latestScan) { text(x0, y, "Sem análises registadas", c_.muted, font_, cw); y += lh(); }
        else {
            std::string head = scanText(*s.latestScan);
            if (s.latestScan->endedAt) head += " · " + sec::localTime(*s.latestScan->endedAt);
            text(x0, y, head, toneInk(sec::scanTone(*s.latestScan)), font_, cw);
            y += lh();
            text(x0, y, sec::scanCounts(*s.latestScan), c_.muted, small_, cw);
            y += small_.height() + s2;
        }
        y += s2;
        text(x0, y, "Alertas: " + std::to_string(s.alerts.size()) +
                    (s.alertsScope == "service-session" ? " desde o arranque do serviço" : ""),
             s.alerts.empty() ? c_.fg : c_.crit, bold_, cw);
        y += lh();
        auto metric = [](std::optional<double> v) { return v ? std::to_string(static_cast<int>(*v + 0.5)) + " %" : std::string("—"); };
        text(x0, y, "CPU " + metric(s.cpuPercent) + "   RAM " + metric(s.ramPercent), c_.muted, font_, cw);
        y += lh();
        {
            std::lock_guard l(jobM_);
            const std::string u = updateBusy_ ? "Atualizações: a verificar…"
                                : !update_ ? "Atualizações: ainda não verificado"
                                : !update_->ok() ? "Atualizações: " + update_->error.message
                                : "Atualizações: " + sec::updateText(*update_->value);
            text(x0, y, u, update_ && update_->ok() && update_->value->state == UpdateState::Available ? c_.warn : c_.muted, font_, cw);
        }
        const int by = h_ - s5 - buttonH();
        int bx = x0;
        bx += button(bx, by, polling_ ? "A atualizar…" : "Atualizar", "refresh", !polling_) + s2;
        button(bx, by, "Abrir CyberSafe", "open");
    }

    void drawScanner(int x0, int cw, const Result<Status>& r) {
        using namespace nigor_appearance;
        std::lock_guard l(jobM_);
        int y = s5;
        text(x0, y - 4, "Scanner", c_.fg, title_);
        y += title_.height();
        y = para(x0, y, "Escolha um ficheiro ou uma pasta (ou escreva o caminho absoluto). A análise corre no serviço CyberSafe.",
                 c_.muted, font_, cw, 2);
        y += s2;
        const int fieldH = font_.height() + 2 * s2;
        rect(x0, y, cw, fieldH, c_.surface, r1);
        rect(x0, y + fieldH - 2, cw, 2, path_.empty() ? c_.outline : c_.accent);
        text(x0 + s2, y + s2, path_.empty() ? "/caminho/absoluto" : path_, path_.empty() ? c_.muted : c_.fg, font_, cw - 2 * s2);
        y += fieldH + s2;
        const bool canPick = access(kZenity, X_OK) == 0 && pickers_ == 0;
        int bx = x0;
        bx += button(bx, y, "Ficheiro…", "pick-file", canPick && !confirming_) + s2;
        bx += button(bx, y, "Pasta…", "pick-dir", canPick && !confirming_) + s2;
        y += buttonH() + s4;
        if (confirming_) {
            const int boxH = s3 + bold_.height() + s1 + font_.height() + s3 + buttonH() + s3;
            rect(x0, y, cw, boxH, c_.surfaceHi, r2);
            text(x0 + s3, y + s3, "Confirmar a análise de:", c_.warn, bold_, cw - 2 * s3);
            text(x0 + s3, y + s3 + bold_.height() + s1, path_, c_.fg, font_, cw - 2 * s3);
            const int by = y + s3 + bold_.height() + s1 + font_.height() + s3;
            const int w = button(x0 + s3, by, "Analisar", "confirm", true, true);
            button(x0 + s3 + w + s2, by, "Cancelar", "unconfirm");
            y += boxH + s3;
        } else {
            bx = x0;
            bx += button(bx, y, "Iniciar análise", "scan", !path_.empty(), true) + s2;
            if (scanId_ && !scanAfter_) button(bx, y, "Cancelar análise", "cancel");
            y += buttonH() + s3;
        }
        if (!jobMessage_.empty()) y = para(x0, y, jobMessage_, jobBad_ ? c_.crit : c_.fg, font_, cw, 3);
        if (scanAfter_) {
            y = para(x0, y, "Nova entrada no histórico: " + scanText(*scanAfter_) + " — " + sec::scanCounts(*scanAfter_),
                     toneInk(sec::scanTone(*scanAfter_)), font_, cw, 2);
        } else if (r.ok() && r.value->latestScan) {
            y = para(x0, y, "Última análise no histórico: " + scanText(*r.value->latestScan), c_.muted, font_, cw, 2);
        }
        y += s2;
        para(x0, y, "Pedido aceite não é análise concluída: o resultado aparece no histórico quando o serviço terminar. "
                    "O contrato v1 não liga o ID do pedido à entrada do histórico.", c_.muted, small_, cw, 3);
    }

    void drawEngines(int x0, int cw, const Result<Status>& r) {
        using namespace nigor_appearance;
        if (offline(x0, cw, r)) return;
        int y = s5;
        text(x0, y - 4, "Motores", c_.fg, title_);
        y += title_.height() + s2;
        const Status& s = *r.value;
        const std::pair<const char*, const Engine*> engines[] = {
            {"ClamAV", &s.engines.clamav}, {"YARA", &s.engines.yara}, {"HashDB", &s.engines.hashDb}, {"Motor C++", &s.engines.native}};
        const int rowH = s3 + bold_.height() + s1 + small_.height() + s3;
        for (auto& [name, e] : engines) {
            rect(x0, y, cw, rowH, c_.surface, r2);
            text(x0 + s3, y + s3, name, c_.fg, bold_, cw / 3);
            text(x0 + cw / 3, y + s3, engineText(*e), toneInk(sec::engineTone(*e)), bold_, cw * 2 / 3 - s3);
            const char* hint = e->reason == EngineReason::NotInstalled ? "Instale o pacote do motor (ver cybersafe-linux-diagnose)."
                             : e->reason == EngineReason::NoDefinitions ? "Faltam bases de assinaturas (sudo freshclam)."
                             : e->reason == EngineReason::ExecFailed ? "O executável do motor falhou; veja os detalhes no CyberSafe."
                             : e->reason == EngineReason::Starting ? "O serviço ainda está a verificar este motor."
                             : e->state == EngineState::Error ? "Falha reportada pelo serviço; veja os detalhes no CyberSafe."
                             : e->state == EngineState::Unknown ? "Sem leitura deste motor: não conta como ativo." : "";
            std::string info = hint;
            if (e == &s.engines.clamav && (s.clamavDatabaseVersion || s.clamavPublishedAt)) {
                info = "Base de assinaturas " + s.clamavDatabaseVersion.value_or("sem versão");
                if (s.clamavPublishedAt) info += " · publicada em " + sec::localTime(*s.clamavPublishedAt);
            }
            text(x0 + s3, y + s3 + bold_.height() + s1, info, c_.muted, small_, cw - 2 * s3);
            y += rowH + s2;
        }
        y += s2;
        y = para(x0, y, "Para instalar o que falta: cybersafe-linux-diagnose --install clamav yara --consent "
                        "(pede a autorização do sistema).", c_.muted, small_, cw, 2);
        button(x0, y + s2, "Abrir detalhes no CyberSafe", "open");
    }

    void drawHistory(int x0, int cw, const Result<Status>& r) {
        using namespace nigor_appearance;
        if (offline(x0, cw, r)) return;
        const Status& s = *r.value;
        int y = s5;
        text(x0, y - 4, "Histórico e alertas", c_.fg, title_);
        y += title_.height() + s2;
        text(x0, y, "Análises (até 5, as mais recentes primeiro)", c_.fg, bold_, cw);
        y += lh();
        if (s.history.empty()) { text(x0, y, "Sem análises registadas.", c_.muted, font_); y += lh(); }
        for (auto& h : s.history) {
            text(x0, y, (h.endedAt ? sec::localTime(*h.endedAt) : "—"), c_.muted, font_, cw / 5);
            text(x0 + cw / 5, y, scanText(h), toneInk(sec::scanTone(h)), font_, cw * 4 / 5);
            y += font_.height();
            text(x0 + cw / 5, y, sec::scanCounts(h), c_.muted, small_, cw * 4 / 5);
            y += small_.height() + s2;
        }
        y += s3;
        text(x0, y, s.alertsScope == "service-session" ? "Alertas desde o arranque do serviço" : "Alertas recentes", c_.fg, bold_, cw);
        y += lh();
        if (s.alerts.empty()) { text(x0, y, "Sem alertas.", c_.muted, font_); y += lh(); }
        for (auto& a : s.alerts) {
            text(x0, y, a.timestamp ? sec::localTime(*a.timestamp) : "—", c_.muted, font_, cw / 5);
            text(x0 + cw / 5, y, sec::alertLabel(a.type) + " · " + sec::severityLabel(a.severity),
                 a.type == "threat.detected" ? c_.crit : c_.fg, font_, cw * 4 / 5);
            y += lh();
        }
        para(x0, h_ - s5 - 2 * (small_.height() + 2),
             "O histórico é persistente; os alertas só existem desde o arranque do serviço. Uma ameaça no "
             "histórico sem alerta (por exemplo, depois de reiniciar o serviço) não é contradição.", c_.muted, small_, cw, 2);
    }

    void drawUpdates(int x0, int cw) {
        using namespace nigor_appearance;
        std::lock_guard l(jobM_);
        int y = s5;
        text(x0, y - 4, "Atualizações do CyberSafe Linux", c_.fg, title_, cw);
        y += title_.height() + s2;
        const bool available = update_ && update_->ok() && update_->value->state == UpdateState::Available;
        const bool idle = !updateBusy_ && !downloadBusy_ && !installBusy_;
        int bx = x0;
        bx += button(bx, y, updateBusy_ ? "A verificar…" : "Verificar agora", "check-update", idle) + s2;
        if (available)
            bx += button(bx, y, downloadBusy_ ? "A descarregar…" : downloaded_ ? "Descarregado" : "Descarregar",
                         "download", idle && !downloaded_) + s2;
        if (available && downloaded_) button(bx, y, "Instalar…", "install", idle && !installConfirm_, true);
        y += buttonH() + s4;
        if (!update_) {
            text(x0, y, updateBusy_ ? "A consultar o canal assinado…" : "Ainda não verificado nesta sessão.", c_.muted, font_, cw);
            y += lh();
        } else if (!update_->ok()) {
            y = para(x0, y, update_->error.message, c_.warn, font_, cw);
        } else {
            const auto& u = *update_->value;
            text(x0, y, sec::updateText(u), available ? c_.warn : c_.fg, bold_, cw);
            y += lh();
            auto row = [&](const char* label, const std::string& value, unsigned long ink) {
                text(x0, y, label, c_.muted, font_, cw / 3);
                text(x0 + cw / 3, y, value, ink, font_, cw * 2 / 3);
                y += lh();
            };
            row("Versão instalada", u.installed.value_or("—"), c_.fg);
            row("Versão no canal", u.available.value_or("—"), c_.fg);
            row("Canal", u.channel.value_or("—"), c_.fg);
            row("Assinatura do manifesto", u.signatureVerified ? "Ed25519 verificada" : "não verificada",
                u.signatureVerified ? c_.fg : c_.crit);
            if (u.size) row("Tamanho", std::to_string(*u.size / (1024 * 1024)) + " MB", c_.fg);
            if (u.checkedAt) row("Verificado", sec::localTime(*u.checkedAt), c_.muted);
            if (available && u.notes) y = para(x0, y + s1, *u.notes, c_.muted, small_, cw, 3);
        }
        y += s2;
        if (downloadBusy_ || installBusy_) {
            const long secs = static_cast<long>(time(nullptr) - busySince_);
            y = para(x0, y, (downloadBusy_ ? "A descarregar e a verificar o SHA-256… " : "À espera da janela de instalação… ")
                            + std::to_string(secs) + " s", c_.fg, font_, cw, 2);
        }
        if (installConfirm_) {
            const int boxH = s3 + 2 * (font_.height() + 2) + s2 + buttonH() + s3;
            rect(x0, y, cw, boxH, c_.surfaceHi, r2);
            const int ty = para(x0 + s3, y + s3, "Instalar o CyberSafe " + (downloaded_ ? *downloaded_ : std::string("?")) +
                                " com o pacman? O sistema vai pedir a palavra-passe de administrador numa janela de terminal.",
                                c_.fg, font_, cw - 2 * s3, 2);
            const int w = button(x0 + s3, ty + s2, "Pedir autorização e instalar", "install-confirm", true, true);
            button(x0 + s3 + w + s2, ty + s2, "Cancelar", "install-cancel");
            y += boxH + s3;
        }
        if (!updateMessage_.empty()) y = para(x0, y, updateMessage_, updateBad_ ? c_.crit : c_.fg, font_, cw, 3);
        para(x0, h_ - s5 - 2 * (small_.height() + 2),
             "A instalação usa sempre o pacman com autorização do sistema (pkexec). Nada é instalado em silêncio "
             "e a verificação de integridade nunca é desligada.", c_.muted, small_, cw, 2);
    }

    void drawSettings(int x0, int cw) {
        using namespace nigor_appearance;
        int y = s5;
        text(x0, y - 4, "Definições", c_.fg, title_);
        y += title_.height() + s2;
        y = para(x0, y, "As definições de proteção vivem na aplicação CyberSafe; aqui não há interruptores sem efeito real.",
                 c_.muted, font_, cw);
        y += s2;
        button(x0, y, "Abrir CyberSafe", "open");
        y += buttonH() + s5;
        auto item = [&](const std::string& title, const std::string& cmd) {
            text(x0, y, title, c_.fg, bold_, cw);
            y += lh();
            y = para(x0, y, cmd, c_.muted, font_, cw, 2) + s2;
        };
        drawService(x0, cw, y);
        drawFirewall(x0, cw, y);
        item("Dependências e motores", "cybersafe-linux-diagnose");
        item("Canal de atualizações", (sec::updateBinary().substr(9) + " prefs --stable | --experimental"));
        item("Avisos", "Ameaças e quarentenas aparecem como notificação do NigorOS (canto inferior direito); "
                       "clicar abre este Centro. Com a aplicação CyberSafe aberta, é ela que avisa.");
    }

    // Serviço em segundo plano: só muda com um clique e uma confirmação.
    void drawService(int x0, int cw, int& y) {
        using namespace nigor_appearance;
        sec::UnitState u;
        std::string msg; bool bad = false, busy = false, confirm = false;
        { std::lock_guard l(jobM_); u = unit_; msg = unitMessage_; bad = unitBad_; busy = unitBusy_; confirm = unitConfirm_; }
        // A app aberta traz o seu próprio serviço; a unidade só faz falta com ela fechada.
        const auto snap = poller_->latest();
        const bool viaApp = !u.active && snap && snap->ok() && snap->value->serviceRunning == true;
        text(x0, y, "Proteção em segundo plano", c_.fg, bold_, cw);
        y += lh();
        const std::string state = !u.known ? "Estado do serviço desconhecido."
            : !u.installed ? "O serviço cybersafe-linux.service não está instalado."
            : std::string(u.enabledAtLogin ? "Arranca ao iniciar sessão" : "Não arranca sozinho")
              + (u.active ? " · a correr agora." : viaApp ? " · o serviço corre agora dentro da aplicação aberta." : " · parado agora.");
        y = para(x0, y, state, u.enabledAtLogin && u.active ? c_.ok : c_.warn, font_, cw, 2);
        y = para(x0, y, "Mantém o CyberSafe a vigiar com a aplicação fechada. Só começa depois de iniciar sessão: "
                        "não há proteção no ecrã de login nem antes dele. O NigorOS nunca o liga sem o seu clique.",
                 c_.muted, small_, cw, 3) + s2;
        if (u.installed) {
            int bx = x0;
            if (confirm) {
                rect(x0, y, cw, buttonH() + 2 * s3, c_.surface, r1);
                bx = x0 + s3;
                const int w = button(bx, y + s3, "Sim, arrancar sempre ao iniciar sessão", "unit-enable-yes", !busy, true);
                button(bx + w + s2, y + s3, "Cancelar", "unit-enable-no");
                y += buttonH() + 2 * s3 + s2;
            } else {
                if (!u.enabledAtLogin) bx += button(bx, y, "Ligar ao iniciar sessão…", "unit-enable", !busy, true) + s2;
                else bx += button(bx, y, "Desligar ao iniciar sessão", "unit-disable", !busy) + s2;
                if (!u.active && !viaApp) button(bx, y, "Iniciar agora", "unit-start", !busy);
                y += buttonH() + s2;
            }
        }
        if (!msg.empty()) y = para(x0, y, msg, bad ? c_.crit : c_.fg, font_, cw, 2);
        y += s4;
    }
    // Firewall: estado sem privilégios; ativar/desativar só com confirmação e autorização (polkit).
    void drawFirewall(int x0, int cw, int& y) {
        using namespace nigor_appearance;
        std::string service, profile, msg; bool bad = false, busy = false, confirm = false, known = false;
        {
            std::lock_guard l(jobM_);
            service = fwService_; profile = fwProfile_; msg = fwMessage_; bad = fwBad_; busy = fwBusy_;
            confirm = fwConfirm_; known = !fwService_.empty();
        }
        const bool on = service == "active";
        text(x0, y, "Firewall (nftables)", c_.fg, bold_, cw);
        y += lh();
        const std::string state = !known ? "A consultar…"
            : access(firewallBinary().c_str(), X_OK) != 0 ? "O nigor-firewall não está instalado."
            : on ? (profile == "nigor" ? "Ligada com o perfil de secretária do NigorOS." : "Ligada com regras próprias deste computador.")
                 : "Desligada: qualquer programa que abra uma porta fica visível na rede.";
        y = para(x0, y, state, on ? c_.ok : c_.warn, font_, cw, 2);
        y = para(x0, y, "Perfil de secretária: bloqueia ligações que chegam sem serem pedidas e deixa sair tudo "
                        "(navegar, jogar e atualizar continuam iguais). Pede a palavra-passe de administrador.",
                 c_.muted, small_, cw, 3) + s2;
        if (access(firewallBinary().c_str(), X_OK) == 0 && known) {
            if (confirm) {
                rect(x0, y, cw, buttonH() + 2 * s3, c_.surface, r1);
                const int w = button(x0 + s3, y + s3, on ? "Sim, desligar a firewall" : "Sim, ligar com o perfil de secretária",
                                     on ? "fw-off-yes" : "fw-on-yes", !busy, true);
                button(x0 + s3 + w + s2, y + s3, "Cancelar", "fw-no");
                y += buttonH() + 2 * s3 + s2;
            } else {
                button(x0, y, busy ? "A aguardar autorização…" : on ? "Desligar firewall…" : "Ligar firewall…", "fw-ask", !busy, !on);
                y += buttonH() + s2;
            }
        }
        if (!msg.empty()) y = para(x0, y, msg, bad ? c_.crit : c_.fg, font_, cw, 2);
        y += s4;
    }
    void readFirewall(const std::string& json) {
        const auto j = JsonParser::parse(json);
        const auto str = [&](const char* k) {
            const Json* v = j ? j->get(k) : nullptr;
            return v && v->str() ? *v->str() : std::string();
        };
        fwService_ = str("service").empty() ? "unknown" : str("service");
        fwProfile_ = str("profile");
    }
    void refreshFirewall() {
        background([this] {
            const auto p = runProcess({firewallBinary(), "estado"}, std::chrono::seconds(5));
            std::lock_guard l(jobM_);
            readFirewall(p.out);
        });
    }
    void changeFirewall(bool on) {
        { std::lock_guard l(jobM_); fwBusy_ = true; fwConfirm_ = false; fwMessage_.clear(); }
        background([this, on] {
            // pkexec mostra o pedido de palavra-passe do agente polkit da sessão.
            const auto p = runProcess({"/usr/bin/pkexec", firewallBinary(), on ? "ativar" : "desativar"}, std::chrono::minutes(3));
            const auto st = runProcess({firewallBinary(), "estado"}, std::chrono::seconds(5));
            std::lock_guard l(jobM_);
            fwBusy_ = false;
            readFirewall(st.out);
            fwBad_ = p.exitCode != 0;
            fwMessage_ = p.exitCode == 0 ? (on ? "Firewall ligada. Fica ligada nos próximos arranques." : "Firewall desligada.")
                       : p.exitCode == 126 ? "Autorização recusada ou cancelada. Nada mudou."
                       : p.exitCode == 127 ? "Sem agente de autorização na sessão (polkit). Nada mudou."
                       : p.timedOut ? "O pedido de autorização expirou. Nada mudou."
                       : "A firewall recusou o perfil; as regras anteriores ficaram como estavam.";
        });
    }
    void refreshUnit() {
        background([this] {
            auto u = sec::unitState();
            std::lock_guard l(jobM_);
            unit_ = u;
        });
    }
    void changeUnit(std::vector<std::string> verb, std::string done) {
        { std::lock_guard l(jobM_); unitBusy_ = true; unitConfirm_ = false; unitMessage_.clear(); }
        background([this, verb, done] {
            const std::string err = sec::setUnit(verb);
            auto u = sec::unitState();
            std::lock_guard l(jobM_);
            unit_ = u;
            unitBusy_ = false;
            unitMessage_ = err.empty() ? done : err;
            unitBad_ = !err.empty();
        });
        poller_->refreshNow();
    }

    // ── atualizações ──
    void checkUpdates() {
        { std::lock_guard l(jobM_); if (updateBusy_) return; updateBusy_ = true; updateMessage_.clear(); }
        dirty_ = true;
        background([this] {
            auto u = sec::checkUpdates(client_.config());
            std::lock_guard l(jobM_);
            update_ = u;
            updateBusy_ = false;
        });
    }
    void download() {
        { std::lock_guard l(jobM_); downloadBusy_ = true; busySince_ = time(nullptr); updateMessage_.clear(); }
        background([this] {
            // O atualizador verifica o tamanho e o SHA-256 do manifesto assinado; a
            // descarga pode ser retomada, por isso o tempo limite é largo.
            const auto p = runProcess({client_.config().updateBinary, "download"}, std::chrono::minutes(30));
            const auto j = JsonParser::parse(p.out);
            const Json* dl = j ? j->get("download") : nullptr;
            const auto state = dl && dl->get("state") ? dl->get("state")->str() : std::nullopt;
            std::lock_guard l(jobM_);
            downloadBusy_ = false;
            if (p.timedOut) { updateMessage_ = "A descarga demorou demasiado e foi interrompida (pode ser retomada)."; updateBad_ = true; }
            else if (state == "verified") {
                downloaded_ = update_ && update_->ok() ? update_->value->available : std::nullopt;
                if (!downloaded_) downloaded_ = "?";
                updateMessage_ = "Pacote descarregado e verificado (tamanho e SHA-256 do manifesto assinado).";
                updateBad_ = false;
            } else {
                const auto reason = dl && dl->get("reason") ? dl->get("reason")->str() : std::nullopt;
                updateMessage_ = "A descarga não ficou verificada" + (reason ? " (" + *reason + ")" : std::string()) + ".";
                updateBad_ = true;
            }
        });
    }
    // O pkexec precisa de um agente polkit; a sessão Nigor ainda não tem um gráfico,
    // por isso o comando oficial corre num xterm, onde o pkexec usa o agente de
    // texto. O xterm fica noutra sessão (setsid): fechar esta janela não interrompe o pacman.
    void install() {
        if (access(kXterm, X_OK) != 0) { std::lock_guard l(jobM_); updateMessage_ = "Falta o xterm para pedir a autorização."; updateBad_ = true; return; }
        { std::lock_guard l(jobM_); installBusy_ = true; installConfirm_ = false; busySince_ = time(nullptr); updateMessage_.clear(); }
        const std::string updater = client_.config().updateBinary;
        background([this, updater] {
            const pid_t pid = fork();
            if (pid == 0) {
                setsid();
                execl(kXterm, kXterm, "-T", "Instalar atualização do CyberSafe", "-hold", "-e",
                      updater.c_str(), "install", "--consent", static_cast<char*>(nullptr));
                _exit(127);
            }
            int status = 0;
            if (pid > 0) waitpid(pid, &status, 0);
            auto u = sec::checkUpdates(client_.config());   // a versão instalada diz se resultou
            std::lock_guard l(jobM_);
            installBusy_ = false;
            const std::optional<std::string> before = update_ && update_->ok() ? update_->value->installed : std::nullopt;
            update_ = u;
            const std::optional<std::string> after = u.ok() ? u.value->installed : std::nullopt;
            if (pid < 0) { updateMessage_ = "Não foi possível abrir o terminal de instalação."; updateBad_ = true; }
            else if (after && after != before) {
                updateMessage_ = "Instalado: CyberSafe " + *after + ". Reabra a aplicação CyberSafe.";
                updateBad_ = false;
                downloaded_.reset();
            } else {
                updateMessage_ = "A versão instalada não mudou: a instalação foi recusada, cancelada ou falhou. "
                                 "O resultado do pacman ficou na janela do terminal.";
                updateBad_ = true;
            }
        });
    }

    // ── eventos ──
    void handle(XEvent& e) {
        glass_.event(e);
        if (e.type == ClientMessage && e.xclient.message_type == aOwner_) {   // segundo arranque: vir à frente
            XEvent a{};
            a.xclient.type = ClientMessage;
            a.xclient.window = win_;
            a.xclient.message_type = XInternAtom(dpy_, "_NET_ACTIVE_WINDOW", False);
            a.xclient.format = 32;
            a.xclient.data.l[0] = 2;
            XMapRaised(dpy_, win_);
            XSendEvent(dpy_, DefaultRootWindow(dpy_), False, SubstructureRedirectMask | SubstructureNotifyMask, &a);
            poller_->refreshNow();
        } else if (e.type == ClientMessage && static_cast<Atom>(e.xclient.data.l[0]) == wmDelete_) quit_ = true;
        else if (e.type == SelectionClear) quit_ = true;
        else if (e.type == Expose && e.xexpose.count == 0) dirty_ = true;
        else if (e.type == ConfigureNotify && e.xconfigure.window == win_) {
            glass_.moved();
            if (e.xconfigure.width != w_ || e.xconfigure.height != h_) { w_ = e.xconfigure.width; h_ = e.xconfigure.height; dirty_ = true; }
        } else if (e.type == PropertyNotify && nigor_appearance::changed(dpy_, e)) { loadTheme(); dirty_ = true; }
        else if (e.type == ButtonPress && (e.xbutton.button == Button4 || e.xbutton.button == Button5)) {
            const int step = 3 * lh();
            scroll_ = std::clamp(scroll_ + (e.xbutton.button == Button5 ? step : -step), 0, maxScroll_);
            dirty_ = true;
        }
        else if (e.type == ButtonPress && e.xbutton.button == Button1) {
            for (auto& b : buttons_)
                if (e.xbutton.x >= b.x && e.xbutton.x < b.x + b.w && e.xbutton.y >= b.y && e.xbutton.y < b.y + b.h) { click(b.id); break; }
            dirty_ = true;
        } else if (e.type == KeyPress) {
            char buf[32];
            KeySym ks;
            const int n = XLookupString(&e.xkey, buf, sizeof buf, &ks, nullptr);
            bool submit = false;
            {
                std::lock_guard l(jobM_);
                if (ks == XK_Escape) confirming_ = installConfirm_ = false;
                else if (tab_ != Tab::Scanner || confirming_) return;
                else if (ks == XK_BackSpace) { if (!path_.empty()) path_.pop_back(); }
                else if (ks == XK_Return || ks == XK_KP_Enter) submit = true;
                // shortcut: só ASCII pelo teclado (XLookupString sem método de entrada); caminhos
                // com acentos escolhem-se com Ficheiro…/Pasta…. Trocar por Xutf8LookupString + XIC se for preciso.
                else if (n == 1 && static_cast<unsigned char>(buf[0]) >= 0x20 && static_cast<unsigned char>(buf[0]) < 0x7f) path_ += buf[0];
            }
            if (submit) click("scan");
            dirty_ = true;
        }
    }
    void pick(bool directory) {
        ++pickers_;
        background([this, directory] {
            std::vector<std::string> argv = {kZenity, "--file-selection",
                                             directory ? "--title=Escolher pasta para analisar" : "--title=Escolher ficheiro para analisar"};
            if (directory) argv.push_back("--directory");
            const auto p = runProcess(argv, std::chrono::minutes(30));
            if (p.exitCode == 0 && !p.out.empty()) {
                std::string s = p.out;
                while (!s.empty() && s.back() == '\n') s.pop_back();
                std::lock_guard l(jobM_);
                path_ = s;
                jobMessage_.clear();
            }
            --pickers_;
        });
    }
    void click(const std::string& id) {
        for (auto& [t, label] : kTabs) if (id == std::string("tab:") + label) { tab_ = t; if (t == Tab::Settings) { refreshUnit(); refreshFirewall(); } return; }
        if (id == "refresh") poller_->refreshNow();
        else if (id == "open") { if (!client_.openApp()) setJob("Não foi possível abrir o CyberSafe.", true); }
        else if (id == "pick-file") pick(false);
        else if (id == "pick-dir") pick(true);
        else if (id == "scan") {
            std::lock_guard l(jobM_);
            if (path_.empty()) return;
            while (path_.size() > 1 && path_.back() == '/') path_.pop_back();
            if (const auto problem = pathProblem(path_)) { jobMessage_ = *problem; jobBad_ = true; return; }
            confirming_ = true;
            jobMessage_.clear();
        } else if (id == "unconfirm") { std::lock_guard l(jobM_); confirming_ = false; }
        else if (id == "confirm") {
            std::string target;
            {
                std::lock_guard l(jobM_);
                confirming_ = false;
                target = path_;
                scanId_.reset();
                scanAfter_.reset();
                const auto snap = poller_->latest();
                scanBaseline_ = snap && snap->ok() && snap->value->latestScan ? snap->value->latestScan->endedAt : std::nullopt;
            }
            setJob("A enviar o pedido ao CyberSafe…");
            background([this, target] {
                auto r = client_.scan(target, /*consent=*/true);
                if (r.ok()) {
                    std::lock_guard l(jobM_);
                    scanId_ = r.value->scanId;
                    jobMessage_ = "Pedido aceite (ID " + r.value->scanId + "). A aguardar o resultado no histórico.";
                    jobBad_ = false;
                } else setJob("Análise não iniciada: " + r.error.message, true);
                poller_->refreshNow();
            });
        } else if (id == "cancel") {
            std::optional<std::string> sid;
            { std::lock_guard l(jobM_); sid = scanId_; }
            if (sid) background([this, sid] {
                auto r = client_.cancel(*sid, /*consent=*/true);
                setJob(r.ok() ? (r.value->success ? "Cancelamento aceite pelo serviço." : "O serviço não cancelou (a análise pode já ter terminado).")
                              : "Cancelamento falhou: " + r.error.message, !r.ok());
                poller_->refreshNow();
            });
        } else if (id == "fw-ask") { std::lock_guard l(jobM_); fwConfirm_ = true; }
        else if (id == "fw-no") { std::lock_guard l(jobM_); fwConfirm_ = false; }
        else if (id == "fw-on-yes") changeFirewall(true);
        else if (id == "fw-off-yes") changeFirewall(false);
        else if (id == "unit-enable") { std::lock_guard l(jobM_); unitConfirm_ = true; }
        else if (id == "unit-enable-no") { std::lock_guard l(jobM_); unitConfirm_ = false; }
        else if (id == "unit-enable-yes") changeUnit({"enable", "--now"}, "Ligado: o serviço arranca sempre que iniciar sessão.");
        else if (id == "unit-disable") changeUnit({"disable", "--now"}, "Desligado: o serviço já não arranca sozinho.");
        else if (id == "unit-start") changeUnit({"start"}, "Serviço iniciado (só até terminar a sessão).");
        else if (id == "check-update") checkUpdates();
        else if (id == "download") download();
        else if (id == "install") { std::lock_guard l(jobM_); installConfirm_ = true; }
        else if (id == "install-cancel") { std::lock_guard l(jobM_); installConfirm_ = false; updateMessage_ = "Instalação cancelada."; updateBad_ = false; }
        else if (id == "install-confirm") install();
    }
};

// ───────────── self-test sem X (make check) ─────────────
int selftest() {
    int failures = 0, checks = 0;
    auto check = [&](bool ok, const char* what) { ++checks; if (!ok) { ++failures; std::printf("FALHA: %s\n", what); } };
    char dir[] = "/tmp/nigor-sc-XXXXXX";
    check(mkdtemp(dir) != nullptr, "pasta temporária");
    const std::string base = dir, file = base + "/a.txt", link = base + "/ligacao";
    { std::ofstream(file) << "benigno\n"; }
    check(symlink(file.c_str(), link.c_str()) == 0, "ligação de ensaio");
    check(!pathProblem(base) && !pathProblem(base + "/") && !pathProblem(file), "pasta e ficheiro aceites");
    check(pathProblem("relativo").has_value() && pathProblem("").has_value(), "caminho relativo recusado");
    check(pathProblem(base + "/nao-existe").has_value(), "caminho inexistente recusado");
    check(pathProblem(link).has_value(), "ligação simbólica recusada");
    check(pathProblem("/dev/null").has_value(), "dispositivo recusado");
    unlink(link.c_str());
    unlink(file.c_str());
    rmdir(dir);

    // O primeiro estado só serve de referência; um alerta novo depois disso é anunciado uma vez.
    NotifySink sink;
    Status s;
    s.alerts.push_back({"threat.detected", std::string("high"), std::string("2026-11-14T20:00:00Z")});
    check(sink.fresh(s).empty(), "alertas já existentes não são anunciados");
    check(sink.fresh(s).empty(), "o mesmo alerta não se repete");
    s.alerts.push_back({"process.blocked", std::nullopt, std::string("2026-11-14T20:05:00Z")});
    const auto news = sink.fresh(s);
    check(news.size() == 1 && news[0].type == "process.blocked", "alerta novo anunciado uma vez");
    check(sink.fresh(s).empty(), "e só uma vez");

    check(std::string(nigorTheme().bg) == nigor_appearance::tokens(nigor_appearance::light()).bg, "tema = tokens do Nigor");
    std::printf("security-center selftest: %d verificações, %d falhas\n", checks, failures);
    return failures ? 1 : 0;
}

int main(int argc, char** argv) {
    ClientConfig cfg;
    cfg.updateBinary = sec::updateBinary();
    bool selfTest = false;
    std::string shots;
    std::optional<Tab> startTab;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--selftest") return selftest();
        if (a == "--self-test") selfTest = true;
        else if (a == "--status-binary" && i + 1 < argc) cfg.statusBinary = argv[++i];
        else if (a == "--update-binary" && i + 1 < argc) cfg.updateBinary = argv[++i];
        else if (a == "--screenshot-prefix" && i + 1 < argc) shots = argv[++i];
        else if (a == "--tab" && i + 1 < argc) {
            const std::string t = argv[++i];
            startTab = t == "scanner" ? Tab::Scanner : t == "motores" ? Tab::Engines : t == "historico" ? Tab::History
                     : t == "atualizacoes" ? Tab::Updates : t == "definicoes" ? Tab::Settings : Tab::Overview;
        } else {
            std::fprintf(stderr, "uso: nigor-security-center [--tab visao|scanner|motores|historico|atualizacoes|definicoes] "
                                 "[--status-binary CAMINHO] [--update-binary CAMINHO] [--self-test [--screenshot-prefix P]] | --selftest\n");
            return 2;
        }
    }
    if (getpgrp() != getpid()) setpgid(0, 0);   // os auxiliares ficam no nosso grupo (ver exitNow)
    NotifySink sink;
    SecurityCenter app(Client(cfg), sink);
    app.shotPrefix = shots;
    app.startTab = startTab;
    if (!app.open(selfTest)) app.exitNow(0);   // outra instância trouxe-se à frente, ou sem X
    app.exitNow(app.run(selfTest));
}

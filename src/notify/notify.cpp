// nigor-notify — servidor de notificações do NigorOS (org.freedesktop.Notifications).
//
// Qualquer programa que use libnotify/notify-send, o Electron (CyberSafe) ou o GLib
// passa a mostrar avisos no estilo Nigor: canto inferior direito, por cima da barra,
// empilhados (máx. 4), clicar abre a ação «default» e fecha; ✕ só fecha.
// Críticos não expiram sozinhos. Repetições iguais em 5 s fundem-se na mesma janela.
//
// Painel (clicar no relógio da barra, como no Windows): controlos rápidos (Wi-Fi, Não
// incomodar, Definições, volume, brilho), histórico das notificações e calendário.
//
// uso: nigor-notify            (fica no bus de sessão; sai se já houver outro servidor)
//      nigor-notify --painel   (abre/fecha o painel do servidor em execução)
//      nigor-notify --selftest
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/keysym.h>
#include <X11/extensions/shape.h>
#include <systemd/sd-bus.h>

#include "appearance.h"
#include "display_geometry.h"
#include "ember.h"
#include "dynamic_glass.h"
#include "text.h"
#include "icon_image.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <ctime>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <sys/wait.h>
#include <unistd.h>
#include <poll.h>
#include <string>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

// ---------- modelo (puro, testado) ----------

// Tira marcação simples (<b>, <i>, <a href>) e entidades comuns: anunciamos só «body».
std::string plain(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '<') { const size_t e = s.find('>', i); if (e != std::string::npos) { i = e; continue; } }
        if (s[i] == '&') {
            static const std::pair<const char*, char> ent[] = {{"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}};
            bool hit = false;
            for (const auto& [name, ch] : ent)
                if (!s.compare(i, std::strlen(name), name)) { out += ch; i += std::strlen(name) - 1; hit = true; break; }
            if (hit) continue;
        }
        out += s[i];
    }
    return out;
}

// Parte o texto em linhas que cabem em maxW (por palavras; palavra longa demais é cortada por fit).
std::vector<std::string> wrap(const std::string& text, int maxW, size_t maxLines,
                              const std::function<int(const std::string&)>& width,
                              const std::function<std::string(const std::string&)>& fit) {
    std::vector<std::string> lines;
    size_t start = 0;
    while (start <= text.size() && lines.size() < maxLines) {
        const size_t nl = text.find('\n', start);
        const std::string para = text.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
        std::string cur;
        size_t i = 0;
        while (i < para.size() && lines.size() < maxLines) {
            size_t j = para.find(' ', i);
            if (j == std::string::npos) j = para.size();
            const std::string word = para.substr(i, j - i);
            const std::string cand = cur.empty() ? word : cur + " " + word;
            if (width(cand) <= maxW) cur = cand;
            else if (cur.empty()) { lines.push_back(fit(word)); }
            else { lines.push_back(cur); cur = width(word) <= maxW ? word : fit(word); }
            i = j + 1;
        }
        if (!cur.empty() && lines.size() < maxLines) lines.push_back(cur);
        if (nl == std::string::npos) break;
        start = nl + 1;
    }
    // Sobrou texto: a última linha ganha reticências.
    if (lines.size() == maxLines && !lines.empty()) {
        size_t used = 0;
        for (const auto& l : lines) used += l.size() + 1;
        if (used < text.size()) lines.back() = fit(lines.back() + " …");
    }
    return lines;
}

struct Note {
    uint32_t id = 0;
    std::string app, summary, body;
    std::vector<std::string> actions;  // pares chave, rótulo
    std::string image;                 // pré-visualização (hint image-path ou ícone que é um ficheiro)
    nigor_icon::Image thumb;
    uint8_t urgency = 1;
    int timeoutMs = -1;
    Clock::time_point shown{}, until{};
    Window win = None;
    int w = 0, h = 0, y = 0;

};

constexpr int kDefaultTimeoutMs = 6000;
constexpr int kThumbMaxH = 180;   // altura máxima da pré-visualização no cartão

// Caminho local da pré-visualização: a hint image-path (file://, com %XX) ou o ícone, se for um ficheiro.
std::string localImage(const std::string& hint, const std::string& icon) {
    auto local = [](std::string v) -> std::string {
        if (v.rfind("file://", 0) == 0) {
            std::string out;
            for (size_t i = 7; i < v.size(); ++i) {
                if (v[i] == '%' && i + 2 < v.size() && std::isxdigit((unsigned char)v[i + 1]) && std::isxdigit((unsigned char)v[i + 2])) {
                    out += (char)std::stoi(v.substr(i + 1, 2), nullptr, 16);
                    i += 2;
                } else out += v[i];
            }
            v = out;
        }
        return !v.empty() && v[0] == '/' ? v : "";
    };
    const std::string fromHint = local(hint);
    return fromHint.empty() ? local(icon) : fromHint;
}
constexpr size_t kMaxVisible = 4;

bool hasButtons(const Note& n) {
    for (size_t i = 0; i + 1 < n.actions.size(); i += 2) if (n.actions[i] != "default") return true;
    return false;
}
Clock::time_point deadline(const Note& n, Clock::time_point now) {
    // Crítico, ou à espera de resposta (ex.: código de emparelhamento): fica até ser fechado.
    if ((n.urgency >= 2 || hasButtons(n)) && n.timeoutMs <= 0) return Clock::time_point::max();
    const int ms = n.timeoutMs < 0 ? kDefaultTimeoutMs : n.timeoutMs == 0 ? kDefaultTimeoutMs * 2 : n.timeoutMs;
    return now + std::chrono::milliseconds(ms);
}

// Repetição recente com o mesmo conteúdo? (alertas que chegam por dois caminhos)
const Note* duplicateOf(const std::vector<Note>& notes, const Note& n, Clock::time_point now) {
    for (const auto& o : notes)
        if (o.app == n.app && o.summary == n.summary && o.body == n.body && now - o.shown < std::chrono::seconds(5)) return &o;
    return nullptr;
}

bool hasDefault(const Note& n) {
    for (size_t i = 0; i + 1 < n.actions.size(); i += 2) if (n.actions[i] == "default") return true;
    return false;
}
// Clicar no corpo é a ação «default» (especificação freedesktop). Só um pedido de resposta sem
// «default» (ex.: Confirmar/Recusar) ignora o clique no texto, para não responder por engano.
bool bodyClickIgnored(const Note& n) { return hasButtons(n) && !hasDefault(n); }

// Botões das ações (tudo menos "default"), numa linha ao fundo do cartão, larguras iguais.
// Pura (testada): o desenho e o clique usam a mesma geometria.
struct Button { int x, y, w, h; std::string key, label; };
std::vector<Button> buttonsFor(const Note& n, int left, int right, int bh) {
    std::vector<Button> out;
    for (size_t i = 0; i + 1 < n.actions.size(); i += 2)
        if (n.actions[i] != "default") out.push_back({0, 0, 0, bh, n.actions[i], n.actions[i + 1]});
    if (out.empty()) return out;
    const int gap = 8, k = static_cast<int>(out.size()), bw = (n.w - left - right - gap * (k - 1)) / k;
    for (int i = 0; i < k; ++i) out[i] = {left + i * (bw + gap), n.h - 12 - bh, bw, bh, out[i].key, out[i].label};
    return out;
}

// ---------- painel: modelo (puro, testado) ----------
struct Hist { std::string app, summary, body; time_t when = 0; uint8_t urgency = 1; };
constexpr size_t kHistMax = 50;
void remember(std::deque<Hist>& h, Hist e) {
    h.push_front(std::move(e));
    while (h.size() > kHistMax) h.pop_back();
}
// ---------- leituras do sistema para o centro de controlo (puras, testadas) ----------
int bluetoothPowered(const std::string& show) {   // saída de «bluetoothctl show»
    if (show.find("Powered: yes") != std::string::npos) return 1;
    if (show.find("Powered: no") != std::string::npos) return 0;
    return -1;
}
bool airplaneOn(const std::string& soft) {   // «rfkill -n -o SOFT»: uma linha por rádio
    bool any = false;
    for (size_t at = 0; at < soft.size();) {
        const size_t nl = soft.find('\n', at);
        const std::string line = soft.substr(at, nl == std::string::npos ? std::string::npos : nl - at);
        at = nl == std::string::npos ? soft.size() : nl + 1;
        if (line.empty()) continue;
        if (line != "blocked") return false;
        any = true;
    }
    return any;
}
int batteryHealth(long long full, long long design) {
    if (full <= 0 || design <= 0) return -1;
    return (int)std::min<long long>(100, full * 100 / design);
}

// «Não incomodar»: os avisos vão só para o histórico, exceto os críticos.
bool popupAllowed(bool dnd, uint8_t urgency) { return !dnd || urgency >= 2; }
int daysInMonth(int year, int month0) {
    static const int d[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    return month0 == 1 && leap ? 29 : d[month0];
}
// Coluna do dia 1 numa semana que começa à segunda (0 = segunda … 6 = domingo).
int firstColumn(int year, int month0) {
    std::tm t{};
    t.tm_year = year - 1900; t.tm_mon = month0; t.tm_mday = 1; t.tm_hour = 12;
    const time_t when = timegm(&t);
    std::tm g{};
    gmtime_r(&when, &g);
    return (g.tm_wday + 6) % 7;
}
// «Volume: front-left: … /  50% / …» → o maior canal.
int parseVolume(const std::string& s) {
    int best = -1;
    for (size_t i = s.find('%'); i != std::string::npos; i = s.find('%', i + 1)) {
        size_t b = i;
        while (b > 0 && s[b - 1] >= '0' && s[b - 1] <= '9') --b;
        if (b < i) best = std::max(best, std::atoi(s.c_str() + b));
    }
    return best;
}
std::string run(const char* cmd) {   // comandos fixos, sem dados externos
    std::string out;
    if (FILE* f = popen(cmd, "r")) {
        char b[256];
        while (fgets(b, sizeof b, f)) out += b;
        pclose(f);
    }
    return out;
}
// Lança sem shell e sem esperar (duplo fork: não deixa zombies).
void spawn(const std::vector<std::string>& argv) {
    const pid_t pid = fork();
    if (pid == 0) {
        setsid();
        if (fork() == 0) {
            std::vector<char*> a;
            for (const auto& x : argv) a.push_back(const_cast<char*>(x.c_str()));
            a.push_back(nullptr);
            execvp(a[0], a.data());
            _exit(127);
        }
        _exit(0);
    }
    if (pid > 0) waitpid(pid, nullptr, 0);
}
std::string whenText(time_t when, time_t now) {
    std::tm a{}, b{};
    localtime_r(&when, &a);
    localtime_r(&now, &b);
    char buf[32];
    std::strftime(buf, sizeof buf, a.tm_yday == b.tm_yday && a.tm_year == b.tm_year ? "%H:%M" : "%d/%m %H:%M", &a);
    return buf;
}
const char* const kMonths[] = {"janeiro", "fevereiro", "março", "abril", "maio", "junho", "julho",
                               "agosto", "setembro", "outubro", "novembro", "dezembro"};

// ---------- servidor ----------

struct Server {
    Display* dpy = nullptr;
    sd_bus* bus = nullptr;
    nigor_text::Font font{}, bold{}, small{};
    std::vector<Note> notes;  // a mais recente primeiro
    uint32_t nextId = 1;
    GC gc = nullptr;
    const nigor_appearance::Tokens* t = nullptr;
    // painel
    Window ctl = None, panel = None;
    Atom aCmd = None;
    bool dnd = false;
    std::deque<Hist> hist;
    int calYear = 0, calMonth = 0, volume = -1, bright = -1, wifi = -1, bt = -1, battery = -1, health = -1;
    bool airplane = false, charging = false;
    std::string ssid;
    int pw = 924, ph = 664;
    static constexpr int kNotesW = 440, kCtlW = 460, kGap = 24;   // dois painéis, como na referência
    struct Hit { int x, y, w, h; std::string id; };
    std::vector<Hit> hits;

    nigor_display::Rect area() {
        auto mon = nigor_display::primary(dpy);
        // A área de trabalho do WM já desconta a barra (em cima ou em baixo).
        Atom type; int fmt; unsigned long n = 0, left; unsigned char* data = nullptr;
        if (XGetWindowProperty(dpy, DefaultRootWindow(dpy), XInternAtom(dpy, "_NET_WORKAREA", False), 0, 4, False,
                               XA_CARDINAL, &type, &fmt, &n, &left, &data) == Success && data && n >= 4) {
            const long* v = reinterpret_cast<long*>(data);
            const int x0 = std::max<int>(mon.x, v[0]), y0 = std::max<int>(mon.y, v[1]);
            const int x1 = std::min<int>(mon.x + mon.w, v[0] + v[2]), y1 = std::min<int>(mon.y + mon.h, v[1] + v[3]);
            if (x1 - x0 > 200 && y1 - y0 > 200) mon = {x0, y0, x1 - x0, y1 - y0};
            else mon.h -= 56;
        } else mon.h -= 56;
        if (data) XFree(data);
        return mon;
    }

    void signalClosed(uint32_t id, uint32_t reason) {
        sd_bus_emit_signal(bus, "/org/freedesktop/Notifications", "org.freedesktop.Notifications",
                           "NotificationClosed", "uu", id, reason);
    }

    std::map<Window, nigor_liquid::LiveWindowGlass> noteGlass;

    void destroy(Note& n) {
        if (!n.win) return;
        if (auto it = noteGlass.find(n.win); it != noteGlass.end()) {
            it->second.close();
            noteGlass.erase(it);
        }
        XDestroyWindow(dpy, n.win);
        n.win = None;
    }

    void close(uint32_t id, uint32_t reason) {
        auto it = std::find_if(notes.begin(), notes.end(), [&](const Note& n) { return n.id == id; });
        if (it == notes.end()) return;
        destroy(*it);
        notes.erase(it);
        signalClosed(id, reason);
        layout();
    }

    void measure(Note& n) {
        using namespace nigor_appearance;
        n.w = 360;
        const int text = n.w - 2 * s4 - 4;
        const auto body = wrap(plain(n.body), text, 4,
            [&](const std::string& s) { return nigor_text::width(dpy, font, s); },
            [&](const std::string& s) { return nigor_text::fit(dpy, font, s, text); });
        n.h = s3 + small.height() + s1 + bold.height() + (body.empty() ? 0 : s1 + int(body.size()) * font.height()) + s3;
        nigor_icon::Image src;
        if (!n.image.empty() && !n.thumb.ok() && nigor_icon::loadImageFile(n.image, src)) {
            const int longest = std::max(src.w, src.h);
            n.thumb = nigor_icon::fitToBox(src, std::min({longest, text * longest / src.w, kThumbMaxH * longest / src.h}));
        }
        if (n.thumb.ok()) n.h += n.thumb.h + s2;
        if (hasButtons(n)) n.h += buttonH() + s2;
    }
    int buttonH() const { return font.height() + 2 * nigor_appearance::s2; }
    std::vector<Button> buttons(const Note& n) const { return buttonsFor(n, nigor_appearance::s4 + 4, nigor_appearance::s4, buttonH()); }

    void layout() {
        using namespace nigor_appearance;
        const auto a = area();
        int bottom = a.y + a.h - s3;
        size_t shown = 0;
        for (auto& n : notes) {
            // Em espera: o tempo só começa a contar quando aparece.
            if (shown++ >= kMaxVisible) { if (n.win) XUnmapWindow(dpy, n.win); n.until = deadline(n, Clock::now()); continue; }
            n.y = bottom - n.h;
            bottom = n.y - s2;
            const int x = a.x + a.w - n.w - s3;
            if (!n.win) create(n, x);
            else { XMoveResizeWindow(dpy, n.win, x, n.y, n.w, n.h); XMapRaised(dpy, n.win); }
            noteGlass.try_emplace(n.win, "notifications").first->second.moved();
            paint(n);
        }
        XFlush(dpy);
    }

    void create(Note& n, int x) {
        XSetWindowAttributes attrs{};
        attrs.override_redirect = True;
        attrs.event_mask = ExposureMask | ButtonPressMask;
        n.win = XCreateWindow(dpy, DefaultRootWindow(dpy), x, n.y, n.w, n.h, 0, CopyFromParent, InputOutput,
                              CopyFromParent, CWOverrideRedirect | CWEventMask, &attrs);
        XStoreName(dpy, n.win, "NigorOS - notificação");
        XClassHint hint{const_cast<char*>("nigor-notify"), const_cast<char*>("NigorNotify")};
        XSetClassHint(dpy, n.win, &hint);
        const Pixmap mask = XCreatePixmap(dpy, n.win, n.w, n.h, 1);
        const GC mgc = XCreateGC(dpy, mask, 0, nullptr);
        XSetForeground(dpy, mgc, 0);
        XFillRectangle(dpy, mask, mgc, 0, 0, n.w, n.h);
        ember::rounded(dpy, mask, mgc, 0, 0, n.w, n.h, nigor_appearance::r2, 1);
        XShapeCombineMask(dpy, n.win, ShapeBounding, 0, 0, mask, ShapeSet);
        XFreeGC(dpy, mgc);
        XFreePixmap(dpy, mask);
        XMapRaised(dpy, n.win);
    }

    // ✕ no canto superior direito (zona de clique 24x24).
    bool onClose(const Note& n, int x, int y) const { return x >= n.w - 28 && y <= 28; }

    void paint(const Note& n) {
        using namespace nigor_appearance;
        if (!n.win) return;
        const Pixmap buf = XCreatePixmap(dpy, n.win, n.w, n.h, DefaultDepth(dpy, DefaultScreen(dpy)));
        auto& glass = noteGlass.at(n.win);
        if (!glass.paint(dpy, buf, gc, n.w, n.h)) {
            ember::rounded(dpy, buf, gc, 0, 0, n.w, n.h, r2, ember::color(dpy, t->outline));
            ember::rounded(dpy, buf, gc, 1, 1, n.w - 2, n.h - 2, r2 - 1, ember::color(dpy, t->raised));
            XSetForeground(dpy, gc, ember::color(dpy, t->sheen));
            XDrawLine(dpy, buf, gc, r2, 1, n.w - r2 - 1, 1);
        }
        const char* dim = glass.dim(t->textDim);
        // A fita: carmesim normal, vermelho de erro nos críticos.
        XSetForeground(dpy, gc, ember::color(dpy, n.urgency >= 2 ? t->error : t->accent));
        XFillRectangle(dpy, buf, gc, 1, r2, 3, n.h - 2 * r2);
        const int x = s4 + 4, text = n.w - 2 * s4 - 4;
        int y = s3;
        XSetForeground(dpy, gc, ember::color(dpy, dim));
        nigor_text::draw(dpy, buf, gc, small, x, y + small.ascent, nigor_text::fit(dpy, small, n.app.empty() ? "Aviso" : n.app, text - 24));
        // ✕
        XSetLineAttributes(dpy, gc, 2, LineSolid, CapRound, JoinRound);
        XDrawLine(dpy, buf, gc, n.w - 20, 12, n.w - 12, 20);
        XDrawLine(dpy, buf, gc, n.w - 12, 12, n.w - 20, 20);
        XSetLineAttributes(dpy, gc, 0, LineSolid, CapButt, JoinMiter);
        y += small.height() + s1;
        XSetForeground(dpy, gc, ember::color(dpy, t->text));
        nigor_text::draw(dpy, buf, gc, bold, x, y + bold.ascent, nigor_text::fit(dpy, bold, plain(n.summary), text));
        y += bold.height() + s1;
        const auto body = wrap(plain(n.body), text, 4,
            [&](const std::string& s) { return nigor_text::width(dpy, font, s); },
            [&](const std::string& s) { return nigor_text::fit(dpy, font, s, text); });
        XSetForeground(dpy, gc, ember::color(dpy, dim));
        for (const auto& line : body) { nigor_text::draw(dpy, buf, gc, font, x, y + font.ascent, line); y += font.height(); }
        if (n.thumb.ok()) {   // a imagem real (a captura acabada de fazer), com um contorno fino
            y += s2;
            std::vector<uint32_t> px(n.thumb.px.begin(), n.thumb.px.end());
            XImage* img = XCreateImage(dpy, DefaultVisual(dpy, DefaultScreen(dpy)), DefaultDepth(dpy, DefaultScreen(dpy)),
                                       ZPixmap, 0, reinterpret_cast<char*>(px.data()), n.thumb.w, n.thumb.h, 32, 0);
            if (img) {
                XPutImage(dpy, buf, gc, img, 0, 0, x, y, n.thumb.w, n.thumb.h);
                img->data = nullptr;   // os píxeis são do vetor
                XDestroyImage(img);
                XSetForeground(dpy, gc, ember::color(dpy, t->outline));
                XDrawRectangle(dpy, buf, gc, x - 1, y - 1, n.thumb.w + 1, n.thumb.h + 1);
            }
            y += n.thumb.h;
        }
        bool first = true;   // a primeira ação é a principal (ex.: «Confirmar»)
        for (const auto& b : buttons(n)) {
            ember::rounded(dpy, buf, gc, b.x, b.y, b.w, b.h, r1, ember::color(dpy, first ? t->accentFill : t->surface));
            const std::string label = nigor_text::fit(dpy, font, b.label, b.w - 2 * s2);
            XSetForeground(dpy, gc, ember::color(dpy, t->text));
            nigor_text::draw(dpy, buf, gc, font, b.x + (b.w - nigor_text::width(dpy, font, label)) / 2,
                             nigor_text::baseline(b.y, b.h, font), label);
            first = false;
        }
        XCopyArea(dpy, buf, n.win, gc, 0, 0, n.w, n.h, 0, 0);
        XFreePixmap(dpy, buf);
    }

    // Ecrã bloqueado (nigor-lock): nada aparece por cima, nem os críticos.
    bool locked() { return XGetSelectionOwner(dpy, XInternAtom(dpy, "_NIGOR_LOCK", False)) != None; }
    uint32_t add(Note n) {
        const auto now = Clock::now();
        const bool quiet = !popupAllowed(dnd, n.urgency) || locked();
        if (n.id) {  // replaces_id
            auto it = std::find_if(notes.begin(), notes.end(), [&](const Note& o) { return o.id == n.id; });
            if (it != notes.end()) { n.win = it->win; notes.erase(it); }
            else n.id = 0;
        }
        if (!n.id || quiet) {
            if (const Note* d = duplicateOf(notes, n, now)) {
                const uint32_t id = d->id;
                for (auto& o : notes) if (o.id == id) o.until = deadline(o, now);
                return id;
            }
            n.id = nextId++;
            if (!nextId) nextId = 1;
        }
        remember(hist, {n.app, n.summary, n.body, time(nullptr), n.urgency});
        if (panel) paintPanel();
        if (quiet) { signalClosed(n.id, 1); return n.id; }
        n.shown = now;
        n.until = deadline(n, now);
        measure(n);
        notes.insert(notes.begin(), std::move(n));
        layout();
        return notes.front().id;
    }

    // ---------- painel ----------
    void readState() {
        volume = parseVolume(run("pactl get-sink-volume @DEFAULT_SINK@ 2>/dev/null"));
        const std::string b = run("/nigor/bin/nigor-brightness get 2>/dev/null");
        bright = b.empty() ? -1 : int(std::strtod(b.c_str(), nullptr) * 100 + 0.5);
        const std::string w = run("nmcli radio wifi 2>/dev/null");
        wifi = w.rfind("enabled", 0) == 0 ? 1 : w.rfind("disabled", 0) == 0 ? 0 : -1;
        ssid = run("nmcli -t -f active,ssid dev wifi 2>/dev/null | sed -n 's/^yes://p' | head -1");
        while (!ssid.empty() && (ssid.back() == '\n' || ssid.back() == '\r')) ssid.pop_back();
        bt = access("/usr/bin/bluetoothctl", X_OK) == 0 ? bluetoothPowered(run("timeout 1 bluetoothctl show 2>/dev/null")) : -1;
        airplane = access("/usr/bin/rfkill", X_OK) == 0 && airplaneOn(run("rfkill -n -o SOFT 2>/dev/null"));
        battery = -1;
        for (const char* b : {"BAT0", "BAT1", "BAT2"}) {
            const std::string dir = std::string("/sys/class/power_supply/") + b + "/";
            const std::string cap = run(("cat " + dir + "capacity 2>/dev/null").c_str());
            if (cap.empty()) continue;
            battery = std::atoi(cap.c_str());
            charging = run(("cat " + dir + "status 2>/dev/null").c_str()).rfind("Charging", 0) == 0;
            auto num = [&](const char* f) { return std::atoll(run(("cat " + dir + f + " 2>/dev/null").c_str()).c_str()); };
            health = batteryHealth(num("energy_full") ? num("energy_full") : num("charge_full"),
                                   num("energy_full_design") ? num("energy_full_design") : num("charge_full_design"));
            break;
        }
    }
    void togglePanel() {
        if (panel) { closePanel(); return; }
        readState();
        const time_t now = time(nullptr);
        std::tm lt{};
        localtime_r(&now, &lt);
        calYear = lt.tm_year + 1900; calMonth = lt.tm_mon;
        const auto a = area();
        pw = kNotesW + kGap + kCtlW;
        ph = std::min(664, a.h - 2 * nigor_appearance::s3);
        XSetWindowAttributes attrs{};
        attrs.override_redirect = True;
        attrs.event_mask = ExposureMask | ButtonPressMask | KeyPressMask;
        // Por cima da cápsula de estado, encostados à direita (a área útil já desconta a Dock).
        panel = XCreateWindow(dpy, DefaultRootWindow(dpy), a.x + a.w - pw - 40 + nigor_appearance::s3, a.y + a.h - ph - 6,
                              pw, ph, 0, CopyFromParent, InputOutput, CopyFromParent, CWOverrideRedirect | CWEventMask, &attrs);
        {   // duas pílulas de vidro: notificações e controlos, com o fundo a passar entre elas
            const Pixmap mask = XCreatePixmap(dpy, panel, pw, ph, 1);
            const GC mgc = XCreateGC(dpy, mask, 0, nullptr);
            XSetForeground(dpy, mgc, 0);
            XFillRectangle(dpy, mask, mgc, 0, 0, pw, ph);
            ember::rounded(dpy, mask, mgc, 0, 0, kNotesW, ph, 28, 1);
            ember::rounded(dpy, mask, mgc, kNotesW + kGap, 0, kCtlW, ph, 28, 1);
            XShapeCombineMask(dpy, panel, ShapeBounding, 0, 0, mask, ShapeSet);
            XFreeGC(dpy, mgc);
            XFreePixmap(dpy, mask);
        }
        XStoreName(dpy, panel, "NigorOS - painel");
        XClassHint hint{const_cast<char*>("nigor-notify"), const_cast<char*>("NigorPanel")};
        XSetClassHint(dpy, panel, &hint);
        XMapRaised(dpy, panel);
        // Clicar fora fecha (como no Windows): o painel fica com o rato e o teclado.
        XGrabPointer(dpy, panel, False, ButtonPressMask, GrabModeAsync, GrabModeAsync, None, None, CurrentTime);
        XGrabKeyboard(dpy, panel, False, GrabModeAsync, GrabModeAsync, CurrentTime);
        paintPanel();
    }
    void closePanel() {
        if (!panel) return;
        XUngrabPointer(dpy, CurrentTime);
        XUngrabKeyboard(dpy, CurrentTime);
        panelGlass.close();
        XDestroyWindow(dpy, panel);
        panel = None;
        XFlush(dpy);
    }
    nigor_liquid::LiveWindowGlass panelGlass{"notification-center"};
    void paintPanel() {
        using namespace nigor_appearance;
        if (!panel) return;
        hits.clear();
        const Pixmap buf = XCreatePixmap(dpy, panel, pw, ph, DefaultDepth(dpy, DefaultScreen(dpy)));
        auto fill = [&](int x, int y, int w, int h, const char* c, int r = 0) { ember::rounded(dpy, buf, gc, x, y, w, h, r, ember::color(dpy, c)); };
        auto txt = [&](int x, int top, const nigor_text::Font& f, const char* c, const std::string& v, int maxW = 1 << 20) {
            XSetForeground(dpy, gc, ember::color(dpy, c));
            nigor_text::draw(dpy, buf, gc, f, x, top + f.ascent, nigor_text::fit(dpy, f, v, maxW));
        };
        if (!panelGlass.paint(dpy, buf, gc, pw, ph)) {
            fill(0, 0, pw, ph, t->outline);
            fill(1, 1, pw - 2, ph - 2, t->surface);
        }
        const char* dim = panelGlass.dim(t->textDim);
        auto rim = [&](int x, int w) {   // contorno claro de cada painel (o rebordo do vidro)
            XSetForeground(dpy, gc, ember::color(dpy, t->outline));
            XDrawArc(dpy, buf, gc, x, 0, 56, 56, 90 * 64, 90 * 64);
            XDrawLine(dpy, buf, gc, x + 28, 0, x + w - 29, 0);
        };
        rim(0, kNotesW);
        rim(kNotesW + kGap, kCtlW);
        // Glifos dos controlos (traço de 2 px, a família dos da barra), centrados em (cx, cy).
        auto glyph = [&](const std::string& k, int cx, int cy, const char* c) {
            XSetForeground(dpy, gc, ember::color(dpy, c));
            XSetLineAttributes(dpy, gc, 2, LineSolid, CapRound, JoinRound);
            if (k == "wifi") {
                for (int r : {12, 8, 4}) XDrawArc(dpy, buf, gc, cx - r, cy - r + 4, 2 * r, 2 * r, 45 * 64, 90 * 64);
                XFillArc(dpy, buf, gc, cx - 2, cy + 3, 4, 4, 0, 360 * 64);
            } else if (k == "bt") {
                XPoint p[] = {{short(cx - 5), short(cy - 5)}, {short(cx + 5), short(cy + 5)}, {short(cx), short(cy + 9)},
                              {short(cx), short(cy - 9)}, {short(cx + 5), short(cy - 5)}, {short(cx - 5), short(cy + 5)}};
                XDrawLines(dpy, buf, gc, p, 6, CoordModeOrigin);
            } else if (k == "dnd") {
                XDrawArc(dpy, buf, gc, cx - 7, cy - 8, 14, 14, 0, 180 * 64);
                XDrawLine(dpy, buf, gc, cx - 7, cy - 1, cx - 7, cy + 4);
                XDrawLine(dpy, buf, gc, cx + 7, cy - 1, cx + 7, cy + 4);
                XDrawLine(dpy, buf, gc, cx - 9, cy + 5, cx + 9, cy + 5);
                XDrawArc(dpy, buf, gc, cx - 3, cy + 5, 6, 5, 180 * 64, 180 * 64);
            } else if (k == "settings") {
                XDrawArc(dpy, buf, gc, cx - 5, cy - 5, 10, 10, 0, 360 * 64);
                for (int a = 0; a < 8; ++a) {
                    const double r = a * 3.14159265 / 4;
                    XDrawLine(dpy, buf, gc, cx + (int)(7 * std::cos(r)), cy + (int)(7 * std::sin(r)), cx + (int)(10 * std::cos(r)), cy + (int)(10 * std::sin(r)));
                }
            } else if (k == "plane") {
                XPoint p[] = {{short(cx), short(cy - 10)}, {short(cx + 2), short(cy - 2)}, {short(cx + 10), short(cy + 3)},
                              {short(cx + 2), short(cy + 1)}, {short(cx + 1), short(cy + 7)}, {short(cx + 4), short(cy + 10)},
                              {short(cx - 4), short(cy + 10)}, {short(cx - 1), short(cy + 7)}, {short(cx - 2), short(cy + 1)},
                              {short(cx - 10), short(cy + 3)}, {short(cx - 2), short(cy - 2)}, {short(cx), short(cy - 10)}};
                XDrawLines(dpy, buf, gc, p, 12, CoordModeOrigin);
            } else if (k == "display") {
                XDrawRectangle(dpy, buf, gc, cx - 10, cy - 8, 20, 13);
                XDrawLine(dpy, buf, gc, cx - 4, cy + 10, cx + 4, cy + 10);
                XDrawLine(dpy, buf, gc, cx, cy + 5, cx, cy + 10);
            } else if (k == "access") {
                XFillArc(dpy, buf, gc, cx - 2, cy - 10, 5, 5, 0, 360 * 64);
                XDrawLine(dpy, buf, gc, cx - 8, cy - 3, cx + 8, cy - 3);
                XDrawLine(dpy, buf, gc, cx, cy - 3, cx, cy + 3);
                XDrawLine(dpy, buf, gc, cx, cy + 3, cx - 5, cy + 10);
                XDrawLine(dpy, buf, gc, cx, cy + 3, cx + 5, cy + 10);
            } else if (k == "lock") {
                XDrawRectangle(dpy, buf, gc, cx - 7, cy - 2, 14, 11);
                XDrawArc(dpy, buf, gc, cx - 5, cy - 10, 10, 12, 0, 180 * 64);
            }
            XSetLineAttributes(dpy, gc, 0, LineSolid, CapButt, JoinMiter);
        };
        const time_t now = time(nullptr);

        // ---- notificações (à esquerda) ----
        {
            const int x0 = 22, cw = kNotesW - 44;
            int y = 22;
            txt(x0, y, bold, t->text, "Notificações");
            if (!hist.empty()) {
                const std::string c = "Limpar tudo";
                const int w = nigor_text::width(dpy, small, c) + 2 * s3, h = small.height() + s3;
                fill(x0 + cw - w, y - 2, w, h, t->raised, 10);
                txt(x0 + cw - w + s3, y - 2 + (h - small.height()) / 2, small, dim, c);
                hits.push_back({x0 + cw - w, y - 2, w, h, "clear"});
            }
            y += bold.height() + s3;
            // calendário compacto no fundo
            const int cell = cw / 7, rowH = small.height() + s2 + 2;
            const int calH = bold.height() + s2 + small.height() + s1 + 6 * rowH;
            const int calTop = ph - 18 - calH;
            if (hist.empty()) txt(x0, y, font, dim, dnd ? "Sem notificações · avisos silenciados" : "Sem notificações");
            std::string lastApp;
            for (const auto& h : hist) {
                const std::string app = h.app.empty() ? "Aviso" : h.app;
                const int headH = app != lastApp ? small.height() + s2 : 0;
                const int cardH = s3 + bold.height() + font.height() * 2 + s3;
                if (y + headH + cardH > calTop - s3) break;
                if (headH) {   // grupo: o nome da aplicação em maiúsculas
                    std::string up;
                    for (unsigned char ch : app) up += (char)std::toupper(ch);
                    txt(x0 + s1, y, small, dim, up, cw);
                    y += headH;
                    lastApp = app;
                }
                fill(x0, y, cw, cardH, t->raised, 18);
                if (h.urgency >= 2) fill(x0, y + 10, 3, cardH - 20, t->error);
                const std::string when = whenText(h.when, now);
                txt(x0 + cw - s3 - nigor_text::width(dpy, small, when), y + s3, small, dim, when);
                txt(x0 + s3, y + s3, bold, t->text, plain(h.summary), cw - 2 * s3 - nigor_text::width(dpy, small, when) - s2);
                const auto body = wrap(plain(h.body), cw - 2 * s3, 2,
                    [&](const std::string& v) { return nigor_text::width(dpy, font, v); },
                    [&](const std::string& v) { return nigor_text::fit(dpy, font, v, cw - 2 * s3); });
                int by = y + s3 + bold.height();
                for (const auto& line : body) { txt(x0 + s3, by, font, dim, line); by += font.height(); }
                y += cardH + s2;
            }
            y = calTop;
            fill(x0, y - s3, cw, 1, t->outline);
            const std::string title = std::string(kMonths[calMonth]) + " de " + std::to_string(calYear);
            txt(x0, y, bold, t->text, title);
            const int bw = 28;
            txt(x0 + cw - 2 * bw + 8, y, bold, dim, "‹");
            txt(x0 + cw - bw + 8, y, bold, dim, "›");
            hits.push_back({x0 + cw - 2 * bw, y - s1, bw, bold.height() + s2, "prev"});
            hits.push_back({x0 + cw - bw, y - s1, bw, bold.height() + s2, "next"});
            y += bold.height() + s2;
            static const char* wd[] = {"S", "T", "Q", "Q", "S", "S", "D"};
            for (int i = 0; i < 7; ++i)
                txt(x0 + i * cell + (cell - nigor_text::width(dpy, small, wd[i])) / 2, y, small, dim, wd[i]);
            y += small.height() + s1;
            std::tm lt{};
            localtime_r(&now, &lt);
            const int first = firstColumn(calYear, calMonth), days = daysInMonth(calYear, calMonth);
            for (int d = 1; d <= days; ++d) {
                const int slot = first + d - 1, cx = x0 + (slot % 7) * cell, cy = y + (slot / 7) * rowH;
                const bool today = d == lt.tm_mday && calMonth == lt.tm_mon && calYear == lt.tm_year + 1900;
                if (today) fill(cx + (cell - rowH) / 2, cy, rowH, rowH, t->accentFill, rowH / 2);
                const std::string n = std::to_string(d);
                txt(cx + (cell - nigor_text::width(dpy, small, n)) / 2, cy + (rowH - small.height()) / 2, small,
                    today ? t->text : (slot % 7 >= 5 ? dim : t->text), n);
            }
        }

        // ---- controlos (à direita) ----
        auto this_glyph = [&](const std::string& k, int cx, int cy) { glyph(k, cx, cy, t->text); };
        {
            const int x0 = kNotesW + kGap + 22, cw = kCtlW - 44;
            int y = 22;
            const int tw = (cw - 12) / 2, th = 64;
            auto bigTile = [&](int col, const std::string& name, const std::string& state, bool on, const std::string& id, int glyph) {
                const int x = x0 + col * (tw + 12);
                fill(x, y, tw, th, t->raised, 20);
                fill(x + 12, y + (th - 40) / 2, 40, 40, on ? t->accentFill : t->sunken, 14);
                (void)glyph;
                this_glyph(id, x + 12 + 20, y + th / 2);
                txt(x + 64, y + (th - bold.height() - small.height()) / 2, bold, t->text, name, tw - 72);
                txt(x + 64, y + (th - bold.height() - small.height()) / 2 + bold.height(), small, dim, state, tw - 72);
                hits.push_back({x, y, tw, th, id});
            };
            bigTile(0, "Wi-Fi", wifi < 0 ? "indisponível" : wifi ? (ssid.empty() ? "ligado" : ssid) : "desligado", wifi == 1, "wifi", 2);
            bigTile(1, "Bluetooth", bt < 0 ? "sem adaptador" : bt ? "ligado" : "desligado", bt == 1, "bt", 6);
            y += th + 12;
            bigTile(0, "Não incomodar", dnd ? "ligado" : "desligado", dnd, "dnd", 7);
            bigTile(1, "Definições", "abrir", false, "settings", 5);
            y += th + 12;
            // botões pequenos: avião, ecrã, acessibilidade, bloquear
            const int sw = (cw - 3 * 12) / 4, sh = 74;
            struct Small { const char* label; const char* id; bool on; int glyph; };
            const Small smalls[] = {{"Avião", "plane", airplane, 6}, {"Ecrã", "display", false, 4},
                                    {"Acessível", "access", false, 5}, {"Bloquear", "lock", false, 8}};
            for (int i = 0; i < 4; ++i) {
                const int x = x0 + i * (sw + 12);
                fill(x, y, sw, sh, smalls[i].on ? t->accentFill : t->raised, 18);
                this_glyph(smalls[i].id, x + sw / 2, y + 26);
                const int lw = nigor_text::width(dpy, small, smalls[i].label);
                txt(x + (sw - lw) / 2, y + sh - small.height() - 12, small, smalls[i].on ? t->text : dim, smalls[i].label);
                hits.push_back({x, y, sw, sh, smalls[i].id});
            }
            y += sh + 14;
            // volume e brilho num cartão
            const int sliders = (volume >= 0) + (bright >= 0);
            if (sliders) {
                const int ch = 16 + sliders * 38 + 8;
                fill(x0, y, cw, ch, t->raised, 20);
                int sy = y + 16;
                auto slider = [&](const std::string& name, int value, const std::string& id) {
                    txt(x0 + 16, sy, small, dim, name);
                    const std::string v = std::to_string(value) + "%";
                    txt(x0 + cw - 16 - nigor_text::width(dpy, small, v), sy, small, dim, v);
                    const int bx = x0 + 16 + 64, bw2 = cw - 32 - 64 - 48, by = sy + small.height() / 2 - 3;
                    fill(bx, by, bw2, 6, t->sunken, 3);
                    const int fw = std::max(6, bw2 * std::min(value, 100) / 100);
                    fill(bx, by, fw, 6, t->accent, 3);
                    fill(bx + fw - 9, by - 6, 18, 18, t->text, 9);
                    hits.push_back({bx, by - 10, bw2, 26, id});
                    sy += 38;
                };
                if (volume >= 0) slider("Volume", volume, "vol");
                if (bright >= 0) slider("Brilho", bright, "bri");
                y += ch + 14;
            }
            // bateria: a pilha grande, a percentagem e o estado
            if (battery >= 0 && y + 110 < ph - 18) {
                const int ch = 110;
                fill(x0, y, cw, ch, t->raised, 22);
                const int bx = x0 + 22, bw2 = 92, bh2 = 52, by = y + (ch - bh2) / 2;
                fill(bx, by, bw2, bh2, t->text, 14);
                fill(bx + 3, by + 3, bw2 - 6, bh2 - 6, t->sunken, 11);
                const int fw = std::max(6, (bw2 - 12) * std::min(battery, 100) / 100);
                fill(bx + 6, by + 6, fw, bh2 - 12, battery <= 10 && !charging ? t->error : t->accentFill, 8);
                fill(bx + 7, by + 7, std::max(1, fw - 2), (bh2 - 12) / 3, t->accent, 6);
                fill(bx + bw2 + 2, by + bh2 / 2 - 8, 6, 16, t->text, 3);
                const std::string pct = std::to_string(battery) + "%";
                txt(bx + bw2 + 28, y + 22, bold, t->text, pct);
                txt(bx + bw2 + 28, y + 22 + bold.height() + 4, small, dim, charging ? "A carregar" : "Na bateria");
                if (health >= 0) txt(bx + bw2 + 28, y + 22 + bold.height() + 4 + small.height(), small, dim,
                                     "Saúde da bateria: " + std::to_string(health) + " %");
                hits.push_back({x0, y, cw, ch, "power"});
            }
        }
        XCopyArea(dpy, buf, panel, gc, 0, 0, pw, ph, 0, 0);
        XFreePixmap(dpy, buf);
        XFlush(dpy);
    }
    void panelClick(int x, int y, int rootX, int rootY) {
        (void)rootX; (void)rootY;
        if (x < 0 || y < 0 || x >= pw || y >= ph) { closePanel(); return; }
        for (const auto& h : hits) {
            if (x < h.x || x >= h.x + h.w || y < h.y || y >= h.y + h.h) continue;
            const int pct = std::clamp((x - h.x) * 100 / std::max(1, h.w), 0, 100);
            if (h.id == "wifi" && wifi >= 0) { spawn({"nmcli", "radio", "wifi", wifi ? "off" : "on"}); wifi = !wifi; }
            else if (h.id == "dnd") dnd = !dnd;
            else if (h.id == "bt" && bt >= 0) { spawn({"bluetoothctl", "power", bt ? "off" : "on"}); bt = !bt; }
            else if (h.id == "plane") { spawn({"rfkill", airplane ? "unblock" : "block", "all"}); airplane = !airplane; }
            else if (h.id == "display") { closePanel(); spawn({"/nigor/bin/nigor-display", "menu"}); return; }
            else if (h.id == "access") { closePanel(); spawn({"/nigor/bin/nigor-settings", "--pagina", "Acessibilidade"}); return; }
            else if (h.id == "lock") { closePanel(); spawn({"/nigor/bin/nigor-lock"}); return; }
            else if (h.id == "power") { closePanel(); spawn({"/nigor/bin/nigor-power"}); return; }
            else if (h.id == "settings") { closePanel(); spawn({"/nigor/bin/nigor-settings"}); return; }
            else if (h.id == "vol") { volume = pct; spawn({"pactl", "set-sink-volume", "@DEFAULT_SINK@", std::to_string(pct) + "%"}); }
            else if (h.id == "bri") {
                bright = std::max(5, pct);
                char v[16];
                std::snprintf(v, sizeof v, "%.2f", bright / 100.0);
                spawn({"/nigor/bin/nigor-brightness", "set", v});
            }
            else if (h.id == "clear") hist.clear();
            else if (h.id == "prev") { if (--calMonth < 0) { calMonth = 11; --calYear; } }
            else if (h.id == "next") { if (++calMonth > 11) { calMonth = 0; ++calYear; } }
            paintPanel();
            return;
        }
    }

    void click(Window w, int x, int y) {
        for (auto& n : notes) {
            if (n.win != w) continue;
            const uint32_t id = n.id;
            if (!onClose(n, x, y))
                for (const auto& b : buttons(n))
                    if (x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h) {
                        sd_bus_emit_signal(bus, "/org/freedesktop/Notifications", "org.freedesktop.Notifications",
                                           "ActionInvoked", "us", id, b.key.c_str());
                        close(id, 2);
                        return;
                    }
            if (bodyClickIgnored(n) && !onClose(n, x, y)) return;
            if (!onClose(n, x, y) && hasDefault(n))
                sd_bus_emit_signal(bus, "/org/freedesktop/Notifications", "org.freedesktop.Notifications",
                                   "ActionInvoked", "us", id, "default");
            close(id, 2);
            return;
        }
    }

    void expire() {
        const auto now = Clock::now();
        std::vector<uint32_t> gone;
        for (const auto& n : notes) if (n.until <= now) gone.push_back(n.id);
        for (auto id : gone) close(id, 1);
    }

    int nextTimeoutMs() const {
        auto best = Clock::time_point::max();
        for (const auto& n : notes) best = std::min(best, n.until);
        if (best == Clock::time_point::max()) return -1;
        return std::max<int>(0, std::chrono::duration_cast<std::chrono::milliseconds>(best - Clock::now()).count() + 1);
    }
};

Server* gServer = nullptr;

int methodNotify(sd_bus_message* m, void*, sd_bus_error*) {
    const char *app = "", *icon = "", *summary = "", *body = "";
    uint32_t replaces = 0;
    int r = sd_bus_message_read(m, "susss", &app, &replaces, &icon, &summary, &body);
    if (r < 0) return r;
    Note n;
    n.app = app; n.id = replaces; n.summary = summary; n.body = body; n.image = icon;
    if ((r = sd_bus_message_enter_container(m, 'a', "s")) < 0) return r;
    const char* s;
    while ((r = sd_bus_message_read(m, "s", &s)) > 0) n.actions.emplace_back(s);
    if (r < 0) return r;
    sd_bus_message_exit_container(m);
    if ((r = sd_bus_message_enter_container(m, 'a', "{sv}")) < 0) return r;
    while ((r = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
        const char* key;
        if ((r = sd_bus_message_read(m, "s", &key)) < 0) return r;
        if (!std::strcmp(key, "image-path") || !std::strcmp(key, "image_path")) {
            const char* sig = nullptr;
            sd_bus_message_peek_type(m, nullptr, &sig);
            const char* v = nullptr;
            if (sig && !std::strcmp(sig, "s") && sd_bus_message_read(m, "v", "s", &v) >= 0 && v) n.image = v;
            else sd_bus_message_skip(m, "v");
        } else if (!std::strcmp(key, "urgency")) {
            const char* sig = nullptr;
            sd_bus_message_peek_type(m, nullptr, &sig);
            if (sig && !std::strcmp(sig, "y")) { uint8_t u; sd_bus_message_read(m, "v", "y", &u); n.urgency = u; }
            else sd_bus_message_skip(m, "v");
        } else sd_bus_message_skip(m, "v");
        sd_bus_message_exit_container(m);
    }
    if (r < 0) return r;
    sd_bus_message_exit_container(m);
    int32_t timeout = -1;
    if ((r = sd_bus_message_read(m, "i", &timeout)) < 0) return r;
    n.timeoutMs = timeout;
    n.image = localImage(n.image == icon ? "" : n.image, icon);
    return sd_bus_reply_method_return(m, "u", gServer->add(std::move(n)));
}

int methodClose(sd_bus_message* m, void*, sd_bus_error*) {
    uint32_t id = 0;
    int r = sd_bus_message_read(m, "u", &id);
    if (r < 0) return r;
    gServer->close(id, 3);
    return sd_bus_reply_method_return(m, "");
}

int methodCaps(sd_bus_message* m, void*, sd_bus_error*) {
    sd_bus_message* reply = nullptr;
    int r = sd_bus_message_new_method_return(m, &reply);
    if (r < 0) return r;
    sd_bus_message_append_strv(reply, (char**)(const char*[]){"body", "actions", "persistence", nullptr});
    r = sd_bus_send(nullptr, reply, nullptr);
    sd_bus_message_unref(reply);
    return r;
}

int methodInfo(sd_bus_message* m, void*, sd_bus_error*) {
    return sd_bus_reply_method_return(m, "ssss", "nigor-notify", "NigorOS", "1.0", "1.2");
}

const sd_bus_vtable kVtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Notify", "susssasa{sv}i", "u", methodNotify, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("CloseNotification", "u", "", methodClose, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetCapabilities", "", "as", methodCaps, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetServerInformation", "", "ssss", methodInfo, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_SIGNAL("NotificationClosed", "uu", 0),
    SD_BUS_SIGNAL("ActionInvoked", "us", 0),
    SD_BUS_VTABLE_END,
};

int selftest() {
    int fail = 0, total = 0;
    auto check = [&](bool ok, const char* what) { ++total; std::printf("%s %s\n", ok ? "PASS" : "FAIL", what); fail += !ok; };
    check(plain("<b>Ameaça</b> em &lt;Downloads&gt; &amp; mais") == "Ameaça em <Downloads> & mais", "marcação e entidades");
    check(plain("sem marcação") == "sem marcação", "texto simples intacto");
    check(bluetoothPowered("Controller 00:11 x\n\tPowered: yes\n") == 1 && bluetoothPowered("\tPowered: no\n") == 0 &&
              bluetoothPowered("No default controller available\n") == -1, "Bluetooth: ligado, desligado ou sem adaptador");
    check(airplaneOn("blocked\nblocked\n") && !airplaneOn("blocked\nunblocked\n") && !airplaneOn(""),
          "modo de avião: todos os rádios bloqueados");
    check(batteryHealth(4300000, 5000000) == 86 && batteryHealth(0, 5000000) == -1 && batteryHealth(6000000, 5000000) == 100,
          "saúde da bateria: carga máxima atual / de fábrica");
    check(localImage("file:///home/u/C%C3%A1p.png", "") == "/home/u/Cáp.png" && localImage("/t/a.png", "x") == "/t/a.png" &&
              localImage("", "/t/b.png") == "/t/b.png" && localImage("", "dialog-information").empty() &&
              localImage("https://x/a.png", "").empty(),
          "miniatura: image-path (file:// ou caminho) e ícone que é um ficheiro");
    check(plain("a & b") == "a & b", "& solto intacto");
    {
        Note n; n.w = 360; n.h = 150; n.actions = {"default", "Abrir", "yes", "Confirmar", "no", "Recusar"};
        const auto bs = buttonsFor(n, 20, 16, 30);
        check(bs.size() == 2 && bs[0].key == "yes" && bs[1].label == "Recusar", "ações viram botões (sem a default)");
        check(bs[1].x + bs[1].w <= 360 - 16 && bs[0].x + bs[0].w < bs[1].x && bs[0].y == 150 - 12 - 30, "botões cabem no cartão");
        check(deadline(n, Clock::now()) == Clock::time_point::max(), "à espera de resposta: não expira");
        n.actions = {"default", "Abrir"};
        check(buttonsFor(n, 20, 16, 30).empty() && deadline(n, Clock::now()) != Clock::time_point::max(), "só default: sem botões");
        n.actions = {"default", "Abrir", "copy", "Copiar"};
        check(!bodyClickIgnored(n), "captura (default + Copiar): clicar no corpo abre");
        n.actions = {"yes", "Confirmar", "no", "Recusar"};
        check(bodyClickIgnored(n), "pedido de resposta sem default: clicar no texto não responde");
    }
    auto w = [](const std::string& s) { return int(s.size()); };
    auto f = [](const std::string& s) { return s.substr(0, 10); };
    auto l = wrap("um dois tres quatro", 9, 4, w, f);
    check(l.size() == 3 && l[0] == "um dois" && l[1] == "tres" && l[2] == "quatro", "quebra por palavras");
    l = wrap("linha1\nlinha2", 20, 4, w, f);
    check(l.size() == 2 && l[1] == "linha2", "respeita mudanças de linha");
    l = wrap("a b c d e f g h", 1, 2, w, f);
    check(l.size() == 2, "limite de linhas");
    check(wrap("", 10, 4, w, f).empty(), "corpo vazio");
    const auto now = Clock::now();
    Note n; n.urgency = 2; n.timeoutMs = -1;
    check(deadline(n, now) == Clock::time_point::max(), "crítico não expira");
    n.urgency = 1;
    check(deadline(n, now) - now == std::chrono::milliseconds(kDefaultTimeoutMs), "tempo por omissão");
    n.timeoutMs = 2500;
    check(deadline(n, now) - now == std::chrono::milliseconds(2500), "tempo pedido pela app");
    std::vector<Note> list(1);
    list[0].app = "CyberSafe"; list[0].summary = "Ameaça"; list[0].body = "x"; list[0].shown = now; list[0].id = 7;
    Note dup = list[0]; dup.id = 0;
    check(duplicateOf(list, dup, now + std::chrono::seconds(2)) != nullptr, "repetição em 5 s funde");
    check(duplicateOf(list, dup, now + std::chrono::seconds(6)) == nullptr, "repetição tardia é nova");
    dup.body = "y";
    check(duplicateOf(list, dup, now) == nullptr, "conteúdo diferente é novo");
    Note a; a.actions = {"default", "Abrir"};
    check(hasDefault(a) && !hasDefault(Note{}), "ação default");
    std::deque<Hist> h;
    for (int i = 0; i < 60; ++i) remember(h, {"a", std::to_string(i), "", 0, 1});
    check(h.size() == kHistMax && h.front().summary == "59", "histórico: mais recente primeiro, máx. 50");
    check(popupAllowed(false, 1) && !popupAllowed(true, 1) && popupAllowed(true, 2), "não incomodar deixa passar críticos");
    check(daysInMonth(2026, 1) == 28 && daysInMonth(2024, 1) == 29 && daysInMonth(2000, 1) == 29 && daysInMonth(1900, 1) == 28,
          "calendário: fevereiro e bissextos");
    check(firstColumn(2026, 10) == 6 && firstColumn(2026, 11) == 1, "calendário: nov/2026 começa ao domingo, dez à terça");
    check(parseVolume("Volume: front-left: 1 /  40% / x, front-right: 1 /  45% / x") == 45, "volume do painel");
    std::printf("SUMMARY %d PASS %d FAIL\n", total - fail, fail);
    return fail != 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1 && !std::strcmp(argv[1], "--selftest")) return selftest();
    if (argc > 1 && !std::strcmp(argv[1], "--painel")) {
        Display* d = XOpenDisplay(nullptr);
        if (!d) return 1;
        const Window owner = XGetSelectionOwner(d, XInternAtom(d, "_NIGOR_NOTIFY", False));
        if (owner == None) { std::fprintf(stderr, "nigor-notify: o servidor não está a correr\n"); return 1; }
        static const char cmd[] = "painel";
        XChangeProperty(d, owner, XInternAtom(d, "_NIGOR_NOTIFY_CMD", False), XA_STRING, 8, PropModeReplace,
                        reinterpret_cast<const unsigned char*>(cmd), sizeof cmd - 1);
        XCloseDisplay(d);
        return 0;
    }

    Server s;
    gServer = &s;
    if (sd_bus_open_user(&s.bus) < 0) { std::fprintf(stderr, "nigor-notify: sem bus de sessão\n"); return 1; }
    sd_bus_slot* slot = nullptr;
    if (sd_bus_add_object_vtable(s.bus, &slot, "/org/freedesktop/Notifications", "org.freedesktop.Notifications", kVtable, nullptr) < 0) return 1;
    // Sem ALLOW_REPLACEMENT/REPLACE: se outro servidor já existe, ele fica e este sai.
    if (const int r = sd_bus_request_name(s.bus, "org.freedesktop.Notifications", 0); r < 0) {
        std::fprintf(stderr, "nigor-notify: já existe um servidor de notificações (%s)\n", std::strerror(-r));
        return 0;
    }
    s.dpy = XOpenDisplay(nullptr);
    if (!s.dpy) { std::fprintf(stderr, "nigor-notify: sem ecrã X\n"); return 1; }
    s.t = &nigor_appearance::tokens(nigor_appearance::light());
    const std::string fs = nigor_appearance::setting("appearance", "font_size");
    const int px = std::clamp(fs.empty() ? 13 : std::atoi(fs.c_str()), 10, 20);
    s.font = nigor_text::open(s.dpy, px);
    s.bold = nigor_text::open(s.dpy, px, true);
    s.small = nigor_text::open(s.dpy, std::max(10, px - 2));
    if (!s.font || !s.bold || !s.small) return 1;
    s.gc = XCreateGC(s.dpy, DefaultRootWindow(s.dpy), 0, nullptr);
    nigor_appearance::subscribe(s.dpy);
    s.ctl = XCreateSimpleWindow(s.dpy, DefaultRootWindow(s.dpy), -1, -1, 1, 1, 0, 0, 0);
    XSelectInput(s.dpy, s.ctl, PropertyChangeMask);
    s.aCmd = XInternAtom(s.dpy, "_NIGOR_NOTIFY_CMD", False);
    XSetSelectionOwner(s.dpy, XInternAtom(s.dpy, "_NIGOR_NOTIFY", False), s.ctl, CurrentTime);

    for (;;) {
        while (sd_bus_process(s.bus, nullptr) > 0) {}
        while (XPending(s.dpy)) {
            XEvent e;
            XNextEvent(s.dpy, &e);
            if (s.panel) s.panelGlass.event(e);
            for (auto& [win, glass] : s.noteGlass) glass.event(e);
            if (e.type == Expose && e.xexpose.count == 0) {
                if (e.xexpose.window == s.panel) s.paintPanel();
                for (const auto& n : s.notes) if (n.win == e.xexpose.window) s.paint(n);
            }
            if (e.type == PropertyNotify && e.xproperty.window == s.ctl && e.xproperty.atom == s.aCmd &&
                e.xproperty.state == PropertyNewValue) s.togglePanel();
            if (e.type == KeyPress && s.panel && XLookupKeysym(&e.xkey, 0) == XK_Escape) s.closePanel();
            if (e.type == ButtonPress && s.panel) s.panelClick(e.xbutton.x_root - [&] { XWindowAttributes a{}; XGetWindowAttributes(s.dpy, s.panel, &a); return a.x; }(),
                                                            e.xbutton.y_root - [&] { XWindowAttributes a{}; XGetWindowAttributes(s.dpy, s.panel, &a); return a.y; }(),
                                                            e.xbutton.x_root, e.xbutton.y_root);
            else if (e.type == ButtonPress) s.click(e.xbutton.window, e.xbutton.x, e.xbutton.y);
            if (nigor_appearance::changed(s.dpy, e)) {  // tema mudou
                s.t = &nigor_appearance::tokens(nigor_appearance::light());
                for (const auto& n : s.notes) s.paint(n);
                s.paintPanel();
            }
        }
        s.expire();
        XFlush(s.dpy);
        pollfd p[2] = {{ConnectionNumber(s.dpy), POLLIN, 0}, {sd_bus_get_fd(s.bus), (short)sd_bus_get_events(s.bus), 0}};
        int timeout = s.nextTimeoutMs();
        auto glassTimeout = [&](nigor_liquid::LiveWindowGlass& glass, Window win, auto redraw) {
            if (glass.due(s.dpy, win, nigor_appearance::r2)) redraw();
            const int due = glass.wait();
            if (due >= 0) timeout = timeout < 0 ? due : std::min(timeout, due);
        };
        if (s.panel) glassTimeout(s.panelGlass, s.panel, [&] { s.paintPanel(); });
        for (const auto& n : s.notes)
            if (auto it = s.noteGlass.find(n.win); it != s.noteGlass.end())
                glassTimeout(it->second, n.win, [&] { s.paint(n); });
        XFlush(s.dpy);
        uint64_t busUsec = 0;
        if (sd_bus_get_timeout(s.bus, &busUsec) >= 0 && busUsec != UINT64_MAX) {
            timespec ts{};
            clock_gettime(CLOCK_MONOTONIC, &ts);
            const uint64_t now = uint64_t(ts.tv_sec) * 1000000 + ts.tv_nsec / 1000;
            const int busMs = busUsec <= now ? 0 : int(std::min<uint64_t>((busUsec - now + 999) / 1000, 60000));
            timeout = timeout < 0 ? busMs : std::min(timeout, busMs);
        }
        if (poll(p, 2, timeout) < 0 && errno != EINTR) break;
        if (p[0].revents & (POLLHUP | POLLERR)) break;  // o X fechou: a sessão acabou
    }
    return 0;
}

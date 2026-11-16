// nigor-notify — servidor de notificações do NigorOS (org.freedesktop.Notifications).
//
// Qualquer programa que use libnotify/notify-send, o Electron (CyberSafe) ou o GLib
// passa a mostrar avisos no estilo Nigor: canto inferior direito, por cima da barra,
// empilhados (máx. 4), clicar abre a ação «default» e fecha; ✕ só fecha.
// Críticos não expiram sozinhos. Repetições iguais em 5 s fundem-se na mesma janela.
//
// uso: nigor-notify            (fica no bus de sessão; sai se já houver outro servidor)
//      nigor-notify --selftest
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/extensions/shape.h>
#include <systemd/sd-bus.h>

#include "appearance.h"
#include "display_geometry.h"
#include "ember.h"
#include "text.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <ctime>
#include <cstdio>
#include <cstring>
#include <functional>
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
    uint8_t urgency = 1;
    int timeoutMs = -1;
    Clock::time_point shown{}, until{};
    Window win = None;
    int w = 0, h = 0, y = 0;
};

constexpr int kDefaultTimeoutMs = 6000;
constexpr size_t kMaxVisible = 4;

Clock::time_point deadline(const Note& n, Clock::time_point now) {
    if (n.urgency >= 2 && n.timeoutMs <= 0) return Clock::time_point::max();  // crítico: fica até ser fechado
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

// ---------- servidor ----------

struct Server {
    Display* dpy = nullptr;
    sd_bus* bus = nullptr;
    nigor_text::Font font{}, bold{}, small{};
    std::vector<Note> notes;  // a mais recente primeiro
    uint32_t nextId = 1;
    GC gc = nullptr;
    const nigor_appearance::Tokens* t = nullptr;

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

    void destroy(Note& n) { if (n.win) XDestroyWindow(dpy, n.win); n.win = None; }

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
    }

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
        ember::rounded(dpy, buf, gc, 0, 0, n.w, n.h, r2, ember::color(dpy, t->outline));
        ember::rounded(dpy, buf, gc, 1, 1, n.w - 2, n.h - 2, r2 - 1, ember::color(dpy, t->raised));
        XSetForeground(dpy, gc, ember::color(dpy, t->sheen));
        XDrawLine(dpy, buf, gc, r2, 1, n.w - r2 - 1, 1);
        // A fita: carmesim normal, vermelho de erro nos críticos.
        XSetForeground(dpy, gc, ember::color(dpy, n.urgency >= 2 ? t->error : t->accent));
        XFillRectangle(dpy, buf, gc, 1, r2, 3, n.h - 2 * r2);
        const int x = s4 + 4, text = n.w - 2 * s4 - 4;
        int y = s3;
        XSetForeground(dpy, gc, ember::color(dpy, t->textDim));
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
        XSetForeground(dpy, gc, ember::color(dpy, t->textDim));
        for (const auto& line : body) { nigor_text::draw(dpy, buf, gc, font, x, y + font.ascent, line); y += font.height(); }
        XCopyArea(dpy, buf, n.win, gc, 0, 0, n.w, n.h, 0, 0);
        XFreePixmap(dpy, buf);
    }

    uint32_t add(Note n) {
        const auto now = Clock::now();
        if (n.id) {  // replaces_id
            auto it = std::find_if(notes.begin(), notes.end(), [&](const Note& o) { return o.id == n.id; });
            if (it != notes.end()) { n.win = it->win; notes.erase(it); }
            else n.id = 0;
        }
        if (!n.id) {
            if (const Note* d = duplicateOf(notes, n, now)) {
                const uint32_t id = d->id;
                for (auto& o : notes) if (o.id == id) o.until = deadline(o, now);
                return id;
            }
            n.id = nextId++;
            if (!nextId) nextId = 1;
        }
        n.shown = now;
        n.until = deadline(n, now);
        measure(n);
        notes.insert(notes.begin(), std::move(n));
        layout();
        return notes.front().id;
    }

    void click(Window w, int x, int y) {
        for (auto& n : notes) {
            if (n.win != w) continue;
            const uint32_t id = n.id;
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
    n.app = app; n.id = replaces; n.summary = summary; n.body = body;
    if ((r = sd_bus_message_enter_container(m, 'a', "s")) < 0) return r;
    const char* s;
    while ((r = sd_bus_message_read(m, "s", &s)) > 0) n.actions.emplace_back(s);
    if (r < 0) return r;
    sd_bus_message_exit_container(m);
    if ((r = sd_bus_message_enter_container(m, 'a', "{sv}")) < 0) return r;
    while ((r = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
        const char* key;
        if ((r = sd_bus_message_read(m, "s", &key)) < 0) return r;
        if (!std::strcmp(key, "urgency")) {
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
    check(plain("a & b") == "a & b", "& solto intacto");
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
    std::printf("SUMMARY %d PASS %d FAIL\n", total - fail, fail);
    return fail != 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1 && !std::strcmp(argv[1], "--selftest")) return selftest();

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
    const int px = std::clamp(fs.empty() ? 13 : std::atoi(fs.c_str()), 10, 16);
    s.font = nigor_text::open(s.dpy, px);
    s.bold = nigor_text::open(s.dpy, px, true);
    s.small = nigor_text::open(s.dpy, std::max(10, px - 2));
    if (!s.font || !s.bold || !s.small) return 1;
    s.gc = XCreateGC(s.dpy, DefaultRootWindow(s.dpy), 0, nullptr);
    nigor_appearance::subscribe(s.dpy);

    for (;;) {
        while (sd_bus_process(s.bus, nullptr) > 0) {}
        while (XPending(s.dpy)) {
            XEvent e;
            XNextEvent(s.dpy, &e);
            if (e.type == Expose && e.xexpose.count == 0)
                for (const auto& n : s.notes) if (n.win == e.xexpose.window) s.paint(n);
            if (e.type == ButtonPress) s.click(e.xbutton.window, e.xbutton.x, e.xbutton.y);
            if (nigor_appearance::changed(s.dpy, e)) {  // tema mudou
                s.t = &nigor_appearance::tokens(nigor_appearance::light());
                for (const auto& n : s.notes) s.paint(n);
            }
        }
        s.expire();
        XFlush(s.dpy);
        pollfd p[2] = {{ConnectionNumber(s.dpy), POLLIN, 0}, {sd_bus_get_fd(s.bus), (short)sd_bus_get_events(s.bus), 0}};
        int timeout = s.nextTimeoutMs();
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

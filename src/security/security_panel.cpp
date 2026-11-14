// nigor-security — painel CyberSafe da barra do NigorOS.
//
// Mostra o estado devolvido pelo cliente oficial `cybersafe-nigor-status` e abre a
// aplicação CyberSafe. Não lê credenciais, bases de dados nem sockets do CyberSafe,
// não tem lógica de segurança própria e nunca declara uma proteção que o CyberSafe
// não declare. O cliente corre num processo filho: a janela nunca espera por ele.
//
// É a base do futuro Nigor Security Center: o modelo (Reading/parse/summarize) é
// puro e testado em --selftest; o desenho segue os tokens de src/ui/appearance.h.
//
// uso: nigor-security [--anchor X Y W H bottom|top|left|right] | --selftest
// Um segundo arranque com o painel aberto fecha-o (como os painéis da barra).
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <X11/extensions/shape.h>

#include "appearance.h"
#include "ember.h"
#include "text.h"
#include "mixer_anchor.h"
// shortcut: reutiliza o leitor JSON do painel de rede; passar para src/ui/json.h
// quando um terceiro componente precisar dele.
#include "../network/ui_client.h"

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <optional>
#include <poll.h>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace {

namespace js = nigor_net_client::json;

constexpr const char* kClient = "/usr/bin/cybersafe-nigor-status";
constexpr const char* kApp = "/usr/bin/cybersafe-assistant-linux-lite";
constexpr int kWidth = 380;
constexpr long long kQueryTimeoutMs = 15000;   // o cliente sem serviço demora ~5 s
constexpr long long kRefreshMs = 5000;
constexpr std::size_t kMaxOutput = 1 << 20;
constexpr int kMaxAlerts = 3;

// ======================= modelo (puro, sem X) =======================

enum class Tone { Neutral, Good, Bad };

struct Reading {
    enum class Kind { Loading, Missing, Offline, Invalid, Ok } kind = Kind::Loading;
    bool service = false, monitoring = false;
    std::string protection;          // protection.status, tal como vem
    std::string engines[4];          // vazio = o cliente não trouxe o campo
    bool hasScan = false;
    std::string scanStatus, scanEnded;
    long long analyzed = -1, failed = -1, inconclusive = -1, threats = -1;
    std::vector<std::string> alerts;
    long long cpu = -1, ram = -1;
};
constexpr const char* kEngineKeys[4] = {"clamav", "yara", "hashDb", "native"};
constexpr const char* kEngineNames[4] = {"ClamAV", "YARA", "HashDB", "Motor C++"};

std::string alertText(const js::Value& alert) {
    if (alert.kind == js::Value::Kind::Text) return alert.text;
    if (alert.kind != js::Value::Kind::Map) return "Alerta (formato desconhecido)";
    // O formato dos alertas ainda não está documentado: usa o primeiro texto conhecido.
    for (const char* key : {"message", "title", "description", "type"}) {
        const std::string text = alert.at(key, std::string());
        if (!text.empty()) return text;
    }
    return "Alerta (sem descrição)";
}

// `exitCode`: 0 sucesso, 127 cliente ausente, outro valor = o cliente desistiu.
Reading parse(const std::string& out, int exitCode) {
    Reading r;
    if (exitCode == 127) { r.kind = Reading::Kind::Missing; return r; }
    if (exitCode != 0) { r.kind = Reading::Kind::Offline; return r; }
    js::Value root;
    try { root = js::read(out); } catch (...) { r.kind = Reading::Kind::Invalid; return r; }
    if (root.kind != js::Value::Kind::Map || root.at("version", 0LL) != 1) {
        r.kind = Reading::Kind::Invalid;
        return r;
    }
    r.kind = Reading::Kind::Ok;
    r.service = root.at("serviceRunning", false);
    if (const js::Value* p = root.find("protection"); p && p->kind == js::Value::Kind::Map) {
        r.monitoring = p->at("enabled", false);
        r.protection = p->at("status", std::string());
    }
    if (const js::Value* e = root.find("engines"); e && e->kind == js::Value::Kind::Map)
        for (int i = 0; i < 4; ++i) r.engines[i] = e->at(kEngineKeys[i], std::string());
    if (const js::Value* s = root.find("latestScan"); s && s->kind == js::Value::Kind::Map) {
        r.hasScan = true;
        r.scanStatus = s->at("status", std::string());
        r.scanEnded = s->at("endedAt", std::string());
        r.analyzed = s->at("filesAnalyzed", -1LL);
        r.failed = s->at("filesFailed", -1LL);
        r.inconclusive = s->at("filesInconclusive", -1LL);
        r.threats = s->at("threatsFound", -1LL);
    }
    if (const js::Value* a = root.find("alerts"); a && a->kind == js::Value::Kind::List)
        for (const js::Value& item : a->items) r.alerts.push_back(alertText(item));
    if (const js::Value* m = root.find("metrics"); m && m->kind == js::Value::Kind::Map) {
        r.cpu = m->at("cpuPercent", -1LL);
        r.ram = m->at("ramPercent", -1LL);
    }
    return r;
}

std::string engineLabel(const std::string& raw) {
    if (raw.empty()) return "sem informação";
    if (raw == "active") return "ativo";
    if (raw == "unavailable") return "indisponível";
    if (raw == "error") return "erro";
    if (raw == "disabled") return "desligado";
    if (raw == "updating") return "a atualizar";
    return raw;
}

std::string protectionLabel(const std::string& raw) {
    if (raw.empty()) return "sem informação";
    if (raw == "critical") return "crítico";
    if (raw == "warning") return "aviso";
    if (raw == "ok") return "ok";
    return raw;
}

struct Summary { std::string title, detail; Tone tone; };

// Nunca diz "protegido": no melhor caso diz que a monitorização está ligada e cita
// o estado que o próprio CyberSafe indica.
Summary summarize(const Reading& r) {
    switch (r.kind) {
        case Reading::Kind::Loading:
            return {"A consultar o CyberSafe…", "", Tone::Neutral};
        case Reading::Kind::Missing:
            return {"CyberSafe não está instalado", "O cliente cybersafe-nigor-status não existe.",
                    Tone::Bad};
        case Reading::Kind::Offline:
            return {"Serviço CyberSafe sem resposta",
                    "Abre a aplicação ou inicia o serviço do CyberSafe.", Tone::Bad};
        case Reading::Kind::Invalid:
            return {"Estado do CyberSafe ilegível",
                    "O cliente devolveu um formato que este painel não conhece.", Tone::Bad};
        case Reading::Kind::Ok: break;
    }
    if (!r.service)
        return {"Serviço CyberSafe parado", "O CyberSafe não está a analisar este computador.",
                Tone::Bad};
    if (!r.monitoring)
        return {"Monitorização desligada", "O CyberSafe não está a proteger este computador.",
                Tone::Bad};
    int missing = 0;
    for (const std::string& engine : r.engines) missing += engine != "active";
    if (missing)
        return {"Monitorização ligada",
                std::to_string(missing) + " de 4 motores indisponíveis: proteção incompleta.",
                Tone::Bad};
    return {"Monitorização ligada", "Estado indicado pelo CyberSafe: " + protectionLabel(r.protection),
            r.protection == "ok" ? Tone::Good : Tone::Neutral};
}

std::string scanStatusLabel(const std::string& raw) {
    if (raw == "completed") return "Concluída";
    if (raw == "running") return "Em curso";
    if (raw == "cancelled" || raw == "canceled") return "Cancelada";
    if (raw == "failed") return "Falhou";
    if (raw == "queued") return "Em espera";
    return raw.empty() ? "Estado desconhecido" : raw;
}

// "2026-11-14T00:27:45.287Z" (UTC) -> "14/11 00:27" na hora local; outro formato passa tal como vem.
std::string localTime(const std::string& iso) {
    std::tm t{};
    if (std::sscanf(iso.c_str(), "%d-%d-%dT%d:%d:%d", &t.tm_year, &t.tm_mon, &t.tm_mday,
                    &t.tm_hour, &t.tm_min, &t.tm_sec) != 6)
        return iso;
    t.tm_year -= 1900;
    t.tm_mon -= 1;
    const time_t when = timegm(&t);
    std::tm local{};
    localtime_r(&when, &local);
    char text[32];
    std::strftime(text, sizeof text, "%d/%m %H:%M", &local);
    return text;
}

std::string count(long long n, const char* one, const char* many) {
    return std::to_string(n) + " " + (n == 1 ? one : many);
}

std::string scanCounts(const Reading& r) {
    std::string out;
    auto add = [&out](long long n, const char* one, const char* many) {
        if (n < 0) return;
        if (!out.empty()) out += " · ";
        out += count(n, one, many);
    };
    add(r.analyzed, "analisado", "analisados");
    add(r.failed, "falha", "falhas");
    add(r.inconclusive, "inconclusivo", "inconclusivos");
    add(r.threats, "ameaça", "ameaças");
    return out;
}

// ======================= janela =======================

Display* dpy = nullptr;
Window win = 0;
GC gc = 0;
int W = kWidth, H = 400;
nigor_text::Font fBody, fSmall, fTitle;
unsigned long cBg, cSurface, cRaised, cOutline, cSheen, cText, cDim, cAccent, cAccentFill, cError;
Atom aOwner = 0;

Reading reading;
std::string stamp;                    // "Atualizado às HH:MM:SS"
bool running = true, dirty = true;

struct Query { pid_t pid = -1; int fd = -1; std::string out; long long started = 0; } query;
long long nextQueryAt = 0;

enum ButtonId { Close = 0, Refresh = 1, Open = 2 };
struct Button { int x = 0, y = 0, w = 0, h = 0; };
Button buttons[3];
int focus = -1, hover = -1;
bool appInstalled = false;

long long nowMs() {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return static_cast<long long>(t.tv_sec) * 1000 + t.tv_nsec / 1000000;
}

void finish(const Reading& r) {
    reading = r;
    char text[32];
    const time_t now = time(nullptr);
    std::tm local{};
    localtime_r(&now, &local);
    std::strftime(text, sizeof text, "Atualizado às %H:%M:%S", &local);
    stamp = text;
    nextQueryAt = nowMs() + kRefreshMs;
    dirty = true;
}

void startQuery() {
    if (query.pid > 0) return;
    if (access(kClient, X_OK) != 0) { finish(parse("", 127)); return; }
    int fds[2];
    if (pipe2(fds, O_CLOEXEC) != 0) { finish(parse("", 1)); return; }
    const pid_t pid = fork();
    if (pid == 0) {
        dup2(fds[1], STDOUT_FILENO);
        const int null = open("/dev/null", O_RDWR);
        if (null >= 0) { dup2(null, STDIN_FILENO); dup2(null, STDERR_FILENO); }
        execl(kClient, "cybersafe-nigor-status", static_cast<char*>(nullptr));
        _exit(127);
    }
    close(fds[1]);
    if (pid < 0) { close(fds[0]); finish(parse("", 1)); return; }
    fcntl(fds[0], F_SETFL, O_NONBLOCK);
    query = {pid, fds[0], std::string(), nowMs()};
}

void pumpQuery() {
    if (query.pid <= 0) return;
    char buffer[4096];
    ssize_t n = 0;
    while ((n = read(query.fd, buffer, sizeof buffer)) > 0)
        if (query.out.size() < kMaxOutput) query.out.append(buffer, static_cast<std::size_t>(n));
    const bool ended = n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR);
    const bool late = nowMs() - query.started > kQueryTimeoutMs;
    if (!ended && !late) return;
    if (!ended) kill(query.pid, SIGKILL);
    close(query.fd);
    int status = 0;
    waitpid(query.pid, &status, 0);
    const int code = ended && WIFEXITED(status) ? WEXITSTATUS(status) : 1;
    const std::string out = std::move(query.out);
    query = Query{};
    finish(parse(out, code));
}

// A aplicação fica independente do painel: duplo fork, sem shell.
void launchApp() {
    const pid_t pid = fork();
    if (pid == 0) {
        setsid();
        if (fork() == 0) {
            execl(kApp, kApp, static_cast<char*>(nullptr));
            _exit(127);
        }
        _exit(0);
    }
    if (pid > 0) waitpid(pid, nullptr, 0);
}

unsigned long color(const char* hex) { return ember::color(dpy, hex); }

void loadPalette() {
    const nigor_appearance::Tokens& t = nigor_appearance::tokens(nigor_appearance::light());
    cBg = color(t.bg); cSurface = color(t.surface); cRaised = color(t.raised);
    cOutline = color(t.outline); cSheen = color(t.sheen); cText = color(t.text);
    cDim = color(t.textDim); cAccent = color(t.accent); cAccentFill = color(t.accentFill);
    cError = color(t.error);
}

unsigned long toneColor(Tone tone) {
    return tone == Tone::Bad ? cError : tone == Tone::Good ? cText : cDim;
}

// Desenha (paint) ou só mede; devolve a altura usada. Uma só função para as duas
// coisas, para a janela ter sempre o tamanho do que desenha.
// Parte o texto por palavras em linhas que cabem em maxW; a última linha leva "…" se sobrar texto.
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

int render(Drawable d, const Reading& r, bool paint) {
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

    fill(0, 0, W, 4096, r0, cBg);
    // A fita no topo: corpo no acento, fio especular por cima.
    fill(0, 0, W, 3, r0, cAccentFill);
    line(0, 0, W - 1, 0, cAccent);

    int y = 3 + s3;
    // cabeçalho + botão fechar
    const int closeSize = fBody.height() + s2;
    buttons[Close] = {W - pad - closeSize, y, closeSize, closeSize};
    put(pad, y + fTitle.ascent, "CyberSafe", cText, fTitle, inner - closeSize - s2);
    y += fTitle.height();
    put(pad, y + fSmall.ascent, "Segurança do NigorOS", cDim, fSmall);
    y += fSmall.height() + s3;

    // resumo
    const Summary sum = summarize(r);
    const int textX = pad + s3 + 10 + s2, textW = inner - (textX - pad) - s3;
    const std::vector<std::string> detail = wrap(sum.detail, fSmall, textW, 2);
    const int cardH = s3 + fBody.height() + (detail.empty() ? 0 : s1) +
                      static_cast<int>(detail.size()) * fSmall.height() + s3;
    fill(pad, y, inner, cardH, r2, cRaised);
    line(pad + r2, y, pad + inner - r2 - 1, y, cSheen);
    if (paint) {
        XSetForeground(dpy, gc, sum.tone == Tone::Bad ? cError : sum.tone == Tone::Good ? cAccent : cDim);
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
    const bool ok = r.kind == Reading::Kind::Ok;

    section("Serviço");
    const char* service = r.kind == Reading::Kind::Loading ? "a consultar…"
                        : r.kind == Reading::Kind::Missing ? "não instalado"
                        : r.kind == Reading::Kind::Offline ? "sem resposta"
                        : r.kind == Reading::Kind::Invalid ? "desconhecido"
                        : r.service ? "a responder" : "parado";
    row("Serviço", service, ok && r.service ? Tone::Good : Tone::Bad);
    row("Monitorização", ok ? (r.monitoring ? "ligada" : "desligada") : "sem informação",
        ok && r.monitoring ? Tone::Good : Tone::Bad);
    y += s3;

    section("Motores");
    for (int i = 0; i < 4; ++i)
        row(kEngineNames[i], ok ? engineLabel(r.engines[i]) : "—",
            !ok ? Tone::Neutral : r.engines[i] == "active" ? Tone::Good : Tone::Bad);
    y += s3;

    section("Última análise");
    if (!ok || !r.hasScan) {
        put(pad, y + fBody.ascent, ok ? "Sem análises registadas" : "—", cDim, fBody);
        y += fBody.height() + s1;
    } else {
        std::string head = scanStatusLabel(r.scanStatus);
        if (!r.scanEnded.empty()) head += " · " + localTime(r.scanEnded);
        put(pad, y + fBody.ascent, head, cText, fBody, inner);
        y += fBody.height() + s1;
        put(pad, y + fSmall.ascent, scanCounts(r), cDim, fSmall, inner);
        y += fSmall.height() + s1;
        if (r.threats > 0)
            put(pad, y + fSmall.ascent, "Foram encontradas ameaças: abre o CyberSafe.", cError, fSmall, inner);
        else if (r.inconclusive > 0)
            put(pad, y + fSmall.ascent, "Inconclusivo não significa seguro.", cError, fSmall, inner);
        if (r.threats > 0 || r.inconclusive > 0) y += fSmall.height() + s1;
    }
    y += s3;

    section("Alertas recentes");
    if (!ok || r.alerts.empty()) {
        put(pad, y + fBody.ascent, ok ? "Sem alertas" : "—", cDim, fBody);
        y += fBody.height() + s1;
    } else {
        const int shown = std::min<int>(kMaxAlerts, static_cast<int>(r.alerts.size()));
        for (int i = 0; i < shown; ++i) {
            put(pad, y + fBody.ascent, r.alerts[static_cast<std::size_t>(i)], cText, fBody, inner);
            y += fBody.height() + s1;
        }
        if (static_cast<int>(r.alerts.size()) > shown) {
            put(pad, y + fSmall.ascent, "+" + count(static_cast<long long>(r.alerts.size()) - shown,
                                                    "alerta", "alertas") + " na aplicação",
                cDim, fSmall);
            y += fSmall.height() + s1;
        }
    }
    y += s3;

    // rodapé: quando foi a leitura e as métricas que o CyberSafe mede
    line(pad, y, pad + inner - 1, y, cOutline);
    y += s2;
    std::string foot = query.pid > 0 && reading.kind != Reading::Kind::Loading ? "A atualizar…" : stamp;
    if (ok && r.cpu >= 0) foot += (foot.empty() ? "" : " · ") + std::string("CPU ") + std::to_string(r.cpu) + " %";
    if (ok && r.ram >= 0) foot += " · RAM " + std::to_string(r.ram) + " %";
    put(pad, y + fSmall.ascent, foot, cDim, fSmall, inner);
    y += fSmall.height() + s3;

    const int bh = fBody.height() + 2 * s2;
    const int openW = nigor_text::width(dpy, fBody, "Abrir CyberSafe") + 2 * s4;
    const int refreshW = nigor_text::width(dpy, fBody, "Atualizar") + 2 * s4;
    buttons[Open] = {pad + inner - openW, y, openW, bh};
    buttons[Refresh] = {buttons[Open].x - s2 - refreshW, y, refreshW, bh};
    if (paint) {
        auto drawButton = [&](ButtonId id, const char* label, bool primary, bool enabled) {
            const Button& b = buttons[id];
            const unsigned long base = primary && enabled ? cAccentFill : cRaised;
            fill(b.x, b.y, b.w, b.h, r1, hover == id && enabled && !primary ? cOutline : base);
            const int tw = nigor_text::width(dpy, fBody, label);
            put(b.x + (b.w - tw) / 2, b.y + (b.h - fBody.height()) / 2 + fBody.ascent, label,
                enabled ? cText : cDim, fBody);
        };
        drawButton(Refresh, "Atualizar", false, query.pid <= 0);
        drawButton(Open, "Abrir CyberSafe", true, appInstalled);
        // fechar: só o glifo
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

int winX = 0, winY = 0;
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
    const int need = render(None, reading, false);
    if (need != H) {
        if (growUp) winY = std::max(0, winY + H - need);   // nunca acima do ecrã
        H = need;
        XMoveResizeWindow(dpy, win, winX, winY, static_cast<unsigned>(W), static_cast<unsigned>(H));
        reshape();
    }
    const Pixmap buf = XCreatePixmap(dpy, win, static_cast<unsigned>(W), static_cast<unsigned>(H),
                                     static_cast<unsigned>(DefaultDepth(dpy, DefaultScreen(dpy))));
    render(buf, reading, true);
    XCopyArea(dpy, buf, win, gc, 0, 0, static_cast<unsigned>(W), static_cast<unsigned>(H), 0, 0);
    XFreePixmap(dpy, buf);
    XFlush(dpy);
    dirty = false;
}


void activate(int id) {
    if (id == Close) running = false;
    else if (id == Refresh && query.pid <= 0) { nextQueryAt = 0; dirty = true; }
    else if (id == Open && appInstalled) { launchApp(); running = false; }
}

int hit(int x, int y) {
    for (int i = 0; i < 3; ++i) {
        const Button& b = buttons[i];
        if (x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h) return i;
    }
    return -1;
}

void handle(XEvent& e) {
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
                const int step = (e.xkey.state & ShiftMask) || key == XK_ISO_Left_Tab ? 2 : 1;
                focus = (std::max(focus, 0) + step) % 3;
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

int run(int argc, char** argv) {
    std::optional<mixer_anchor::Anchor> anchor;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--anchor") && i + 5 < argc) {
            anchor = mixer_anchor::parse(argv[i + 1], argv[i + 2], argv[i + 3], argv[i + 4], argv[i + 5]);
            i += 5;
        } else {
            std::fprintf(stderr, "uso: nigor-security [--anchor X Y W H bottom|top|left|right] | --selftest\n");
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
    const int px = std::clamp(fs.empty() ? 13 : std::atoi(fs.c_str()), 10, 16);
    fBody = nigor_text::open(dpy, px);
    fSmall = nigor_text::open(dpy, std::max(10, px - 2));
    fTitle = nigor_text::open(dpy, px + 4, true);
    if (!fBody || !fSmall || !fTitle) { std::fprintf(stderr, "nigor-security: sem fonte\n"); return 1; }
    appInstalled = access(kApp, X_OK) == 0;
    gc = XCreateGC(dpy, root, 0, nullptr);
    H = render(None, reading, false);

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

    startQuery();
    while (running) {
        while (running && XPending(dpy)) { XNextEvent(dpy, &e); handle(e); }
        if (!running) break;
        if (dirty) draw();
        pollfd fds[2] = {{ConnectionNumber(dpy), POLLIN, 0}, {query.fd, POLLIN, 0}};
        poll(fds, query.pid > 0 ? 2 : 1, 250);
        pumpQuery();
        if (query.pid <= 0 && nowMs() >= nextQueryAt) { startQuery(); dirty = true; }
    }
    if (query.pid > 0) { kill(query.pid, SIGKILL); waitpid(query.pid, nullptr, 0); }
    XDestroyWindow(dpy, win);
    XCloseDisplay(dpy);
    return 0;
}

// ======================= self-test =======================

int selftest() {
    int failures = 0, checks = 0;
    auto check = [&](bool ok, const char* what) {
        ++checks;
        if (!ok) { ++failures; std::printf("FALHA: %s\n", what); }
    };
    // Forma real devolvida em 2026-11-14 (ClamAV/YARA em falta, monitorização desligada).
    const std::string real =
        R"({"version":1,"serviceRunning":true,"protection":{"status":"critical","enabled":false},)"
        R"("engines":{"clamav":"unavailable","yara":"error","hashDb":"active","native":"active"},)"
        R"("latestScan":{"status":"completed","endedAt":"2026-11-14T00:27:45.287Z","filesAnalyzed":98,)"
        R"("filesFailed":0,"filesInconclusive":98,"threatsFound":0},"history":[],"alerts":[],)"
        R"("metrics":{"cpuPercent":16,"ramPercent":45}})";
    const Reading r = parse(real, 0);
    check(r.kind == Reading::Kind::Ok && r.service && !r.monitoring, "estado real: serviço sim, monitorização não");
    check(r.engines[0] == "unavailable" && r.engines[1] == "error" && r.engines[3] == "active", "motores lidos");
    check(r.inconclusive == 98 && r.threats == 0 && r.cpu == 16 && r.ram == 45, "análise e métricas");
    const Summary s = summarize(r);
    check(s.title == "Monitorização desligada" && s.tone == Tone::Bad, "monitorização desligada nunca é boa");
    check(scanCounts(r) == "98 analisados · 0 falhas · 98 inconclusivos · 0 ameaças", "contagens");

    check(parse("", 1).kind == Reading::Kind::Offline, "saída 1 = sem resposta");
    check(parse("", 127).kind == Reading::Kind::Missing, "saída 127 = não instalado");
    check(parse(R"({"version":2})", 0).kind == Reading::Kind::Invalid, "versão desconhecida recusada");
    check(parse("isto não é json", 0).kind == Reading::Kind::Invalid, "lixo recusado");
    check(parse(R"({"version":1,"x":"\uZZZZ"})", 0).kind != Reading::Kind::Loading, "\\u inválido não rebenta");

    Reading on = r;
    on.monitoring = true;
    check(summarize(on).title == "Monitorização ligada" && summarize(on).tone == Tone::Bad &&
          summarize(on).detail.rfind("2 de 4", 0) == 0, "motores em falta = proteção incompleta");
    for (auto& engine : on.engines) engine = "active";
    on.protection = "ok";
    check(summarize(on).tone == Tone::Good, "tudo ativo e ok");
    for (const Reading& any : {r, on, parse("", 1), parse("", 127), parse("{}", 0)})
        check(summarize(any).title.find("rotegid") == std::string::npos, "nunca diz \"protegido\"");

    Reading off = r;
    off.service = false;
    check(summarize(off).title == "Serviço CyberSafe parado", "serviço parado");

    const Reading noEngines = parse(R"({"version":1,"serviceRunning":true})", 0);
    check(engineLabel(noEngines.engines[0]) == "sem informação", "motor sem campo");
    check(engineLabel("active") == "ativo" && engineLabel("weird") == "weird", "rótulos de motor");

    const Reading alerts = parse(R"({"version":1,"alerts":[{"message":"Ficheiro suspeito"},"texto",{"x":1},3]})", 0);
    check(alerts.alerts.size() == 4 && alerts.alerts[0] == "Ficheiro suspeito" && alerts.alerts[1] == "texto" &&
          alerts.alerts[2] == "Alerta (sem descrição)" && alerts.alerts[3] == "Alerta (formato desconhecido)",
          "alertas em qualquer forma");
    check(localTime("não é data") == "não é data" && localTime("2026-11-14T00:27:45Z").size() == 11, "datas");

    std::printf("security selftest: %d verificações, %d falhas\n", checks, failures);
    return failures ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1 && !std::strcmp(argv[1], "--selftest")) return selftest();
    return run(argc, argv);
}

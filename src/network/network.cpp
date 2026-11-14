// nigor-network — painel de rede (Wi-Fi) do NigorOS.
//
// Front-end inspirado nas Quick Settings do Windows 11 (Fluent, escuro):
// superfície Mica com cantos arredondados (XShape), interruptor em pílula
// para o rádio e a lista de redes como cartões arredondados, com barras de
// intensidade, nome, estado e a rede atual realçada a acento.
//
// Back-end igual ao anterior: um thread de fundo re-lê o nmcli a cada ~2 s
// (com rescan periódico), por isso redes que aparecem/desaparecem entram e
// saem sozinhas. Só a thread principal toca no X.
// Interação: clique num cartão liga a rede (nmcli; se faltar credencial abre
// nmtui-connect), clique no cabeçalho/interruptor liga-desliga o rádio,
// roda força uma procura, 'r' procura, 'w' comuta o rádio, Enter abre nmtui.
// --probe: desenha um frame com dados reais e sai.
#include <X11/Xlib.h>
#include <X11/Xutil.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <poll.h>
#include <sys/file.h>
#include <unistd.h>

#include "fluent.h"

namespace {
using fluent::color;

struct Net {
    bool inUse;
    std::string ssid;
    int signal;
    std::string security;
};

Display* dpy = nullptr;
Window win = 0;
GC gc = 0;
int scr = 0;
unsigned long cMica, cCard, cStroke, cDivider, cText, cTextSec, cTextDim,
    cAccent, cOnAccent, cTrack;
XFontStruct* font = nullptr;
bool probe = false;

std::mutex gMtx;
std::vector<Net> nets;
bool wifiOn = false;
// WIFI-HW: existe radio nesta maquina? WIFI e so o interruptor — numa maquina
// sem radio ele diz "enabled" e a lista fica vazia para sempre.
bool hwPresent = true;
// Ligacao ativa (cabo/Wi-Fi) descrita em texto, para o estado vazio responder a
// "a maquina esta ligada a que rede?".
std::string activeConn;
std::string status;
std::chrono::steady_clock::time_point statusAt;
std::atomic<bool> dirty{true};
std::atomic<bool> quitThread{false};
std::atomic<bool> forceRescan{false};

// ---- geometria (uma só fonte de verdade para desenho e hit-test) ----
constexpr int kPanelW = 384;
constexpr int kPad = 16;
constexpr int kRadius = 8;
constexpr int kHeaderH = 64;
constexpr int kCardsTop = 74;
constexpr int kCardH = 48;
constexpr int kCardGap = 6;
constexpr int kCardStride = kCardH + kCardGap;
constexpr int kFootH = 46;
constexpr int kToggleW = 44;
constexpr int kToggleH = 22;

int contentH(int n) { return n > 0 ? n * kCardH + (n - 1) * kCardGap : 34; }
int cardTop(int i) { return kCardsTop + i * kCardStride; }

// ---- config (mesma leitura em camadas do resto do shell) ----
std::string cfg(const std::string& key) {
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

std::string run(const char* cmd) {
    FILE* p = popen(cmd, "r");
    if (!p) return "";
    std::string out;
    char buf[256];
    while (fgets(buf, sizeof buf, p)) out += buf;
    pclose(p);
    return out;
}

std::string shq(const std::string& s) {
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') out += "'\\''";
        else out += c;
    }
    out += "'";
    return out;
}

void setStatus(const std::string& s) {
    {
        std::lock_guard<std::mutex> lk(gMtx);
        status = s;
        statusAt = std::chrono::steady_clock::now();
    }
    dirty = true;
}

// Descreve a ligacao ativa que nao seja loopback, ex.: "Ligado por cabo: Wired
// connection 1". O nmcli separa os campos por ':' e o nome pode conter ':', por
// isso o tipo le-se da ultima posicao.
std::string activeConnection() {
    const std::string raw =
        run("nmcli -t -f NAME,TYPE connection show --active 2>/dev/null");
    size_t pos = 0;
    while (pos < raw.size()) {
        size_t eol = raw.find('\n', pos);
        if (eol == std::string::npos) eol = raw.size();
        std::string line = raw.substr(pos, eol - pos);
        pos = eol + 1;
        if (line.empty()) continue;
        size_t c = line.rfind(':');
        if (c == std::string::npos) continue;
        const std::string name = line.substr(0, c);
        const std::string type = line.substr(c + 1);
        if (type == "loopback") continue;
        std::string kind = type == "802-3-ethernet" ? "cabo"
                           : type.rfind("wireless", 0) == 0 ? "Wi-Fi"
                                                            : type;
        return "Ligado por " + kind + ": " + name;
    }
    return "";
}

void refresh() {
    // Sem esta leitura o painel mentia: sem hardware Wi-Fi o interruptor diz
    // "enabled", a lista nunca enche e o painel escrevia "A procurar redes..."
    // para sempre. Falha em seguro: so afirma "sem hardware" quando o nmcli o diz.
    const std::string hw = run("nmcli -t -f WIFI-HW general 2>/dev/null");
    const bool haveHw = hw.find("missing") == std::string::npos;
    std::string act = activeConnection();

    std::string wifi = run("nmcli -t -f WIFI general 2>/dev/null");
    bool on = wifi.find("enabled") != std::string::npos;
    std::vector<Net> list;
    if (on && haveHw) {
        std::string raw = run(
            "nmcli -t -f IN-USE,SSID,SIGNAL,SECURITY,DEVICE device wifi list "
            "--rescan no 2>/dev/null");
        size_t pos = 0;
        while (pos < raw.size()) {
            size_t eol = raw.find('\n', pos);
            if (eol == std::string::npos) eol = raw.size();
            std::string line = raw.substr(pos, eol - pos);
            pos = eol + 1;
            if (line.empty()) continue;
            std::vector<std::string> f;
            size_t cur = 0;
            while (cur <= line.size()) {
                size_t c = line.find(':', cur);
                if (c == std::string::npos) c = line.size();
                f.push_back(line.substr(cur, c - cur));
                cur = c + 1;
                if (c == line.size()) break;
            }
            if (f.size() < 4) continue;
            Net n;
            n.inUse = f[0] == "*";
            n.ssid = f[1].empty() ? "(oculta)" : f[1];
            n.signal = atoi(f[2].c_str());
            n.security = f[3];
            list.push_back(n);
        }
    }
    {
        std::lock_guard<std::mutex> lk(gMtx);
        wifiOn = on;
        hwPresent = haveHw;
        activeConn = act;
        nets.swap(list);
    }
    dirty = true;
}

void refreshLoop() {
    int n = 0;
    while (!quitThread.load()) {
        bool rescan = forceRescan.exchange(false) || ((++n % 5) == 0);
        if (rescan) run("nmcli device wifi rescan 2>/dev/null");
        refresh();
        for (int i = 0; i < 20 && !quitThread.load(); i++)
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}

void toggleWifi() {
    bool on;
    { std::lock_guard<std::mutex> lk(gMtx); on = wifiOn; }
    setStatus(on ? "A desligar o Wi-Fi..." : "A ligar o Wi-Fi...");
    run(on ? "nmcli radio wifi off 2>/dev/null"
           : "nmcli radio wifi on 2>/dev/null");
    forceRescan = true;
}

void connectTo(const std::string& ssid) {
    if (probe) { fprintf(stderr, "probe: ligaria a %s\n", ssid.c_str()); return; }
    setStatus("A ligar a " + ssid + "...");
    std::string cmd = "nmcli --wait 20 device wifi connect " + shq(ssid) +
                      " >/tmp/nigor-wifi-connect.log 2>&1";
    int rc = system(cmd.c_str());
    if (rc == 0) {
        setStatus("Ligado a " + ssid);
    } else {
        setStatus("Credenciais para " + ssid);
        std::string t = "(xterm -e nmtui-connect " + shq(ssid) +
                        " >/dev/null 2>&1 &)";
        system(t.c_str());
    }
    forceRescan = true;
}

void openNmtui() {
    if (probe) { fprintf(stderr, "probe: abriria nmtui\n"); return; }
    run("(xterm -e nmtui >/tmp/nigor-nmtui.log 2>&1 &)");
}

// ---- desenho ----
void drawCard(Drawable buf, int i, const Net& n) {
    const int top = cardTop(i);
    fluent::roundedFill(dpy, buf, gc, kPad, top, kPanelW - 2 * kPad, kCardH, 6,
                        cCard);
    if (n.inUse) {  // marca de ligação à esquerda
        fluent::roundedFill(dpy, buf, gc, kPad, top + 8, 3, kCardH - 16, 1,
                            cAccent);
    }
    // barras de intensidade
    fluent::signalBars(dpy, buf, gc, kPad + 16, top + kCardH - 12, n.signal,
                       n.inUse ? cAccent : cTextSec, cTrack);
    // nome
    char sig[8];
    snprintf(sig, sizeof sig, "%d%%", n.signal);
    const int sigW = fluent::textW(font, sig);
    const int textX = kPad + 52;
    const int textMax = kPanelW - kPad - kPad - sigW - 16 - textX;
    const int nameBase = top + 10 + font->ascent;
    fluent::textAt(dpy, buf, gc, textX, nameBase,
                   fluent::ellipsize(font, n.ssid, textMax),
                   n.inUse ? cText : cTextSec);
    // estado
    std::string sub = n.inUse ? "Ligada"
                              : (n.security.empty() || n.security == "--"
                                     ? "Aberta"
                                     : n.security);
    fluent::textAt(dpy, buf, gc, textX, nameBase + font->ascent + 5,
                   fluent::ellipsize(font, sub, textMax),
                   n.inUse ? cAccent : cTextDim);
    // intensidade à direita
    fluent::textAt(dpy, buf, gc, kPanelW - kPad - sigW,
                   fluent::baselineIn(top, kCardH, font), sig, cTextDim);
}

void drawPanel() {
    std::vector<Net> ns;
    bool on;
    bool hwp = true;
    std::string act, st;
    {
        std::lock_guard<std::mutex> lk(gMtx);
        ns = nets;
        on = wifiOn;
        hwp = hwPresent;
        act = activeConn;
        if (std::chrono::steady_clock::now() - statusAt <
            std::chrono::seconds(8))
            st = status;
    }
    // Sem hardware e com ligacao ativa sao duas linhas (a razao da lista vazia +
    // a que rede a maquina esta mesmo ligada), por isso o vazio cresce o suficiente.
    int body = contentH((int)ns.size());
    if (ns.empty() && !hwp && !act.empty()) body = 52;
    const int H = kCardsTop + body + kFootH;
    Pixmap buf = XCreatePixmap(dpy, win, kPanelW, H, DefaultDepth(dpy, scr));
    if (!buf) return;
    fluent::fillRect(dpy, buf, gc, 0, 0, kPanelW, H, cMica);

    // cabeçalho: título + interruptor do rádio
    fluent::textAt(dpy, buf, gc, kPad, fluent::baselineIn(10, 24, font),
                   "Wi-Fi", cText);
    fluent::toggleSwitch(dpy, buf, gc, kPanelW - kPad - kToggleW, 17, kToggleW,
                         kToggleH, on);
    fluent::textAt(dpy, buf, gc, kPad, fluent::baselineIn(36, 22, font),
                   on ? "Ligado" : "Desligado", on ? cTextSec : cTextDim);

    // separador
    fluent::fillRect(dpy, buf, gc, kPad, kHeaderH - 10, kPanelW - 2 * kPad, 1,
                     cDivider);

    if (!hwp) {
        // Sem radio: dizer porque a lista esta vazia e a que rede a maquina esta
        // realmente ligada, em vez de "A procurar redes..." eternamente.
        fluent::textAt(dpy, buf, gc, kPad,
                       fluent::baselineIn(kCardsTop, act.empty() ? 34 : 24, font),
                       "Sem hardware Wi-Fi", cTextSec);
        if (!act.empty())
            fluent::textAt(dpy, buf, gc, kPad,
                           fluent::baselineIn(kCardsTop + 24, 24, font),
                           fluent::ellipsize(font, act, kPanelW - 2 * kPad),
                           cTextDim);
    } else if (!on) {
        fluent::textAt(dpy, buf, gc, kPad,
                       fluent::baselineIn(kCardsTop, 34, font),
                       "Ligue o Wi-Fi para ver as redes", cTextDim);
    } else if (ns.empty()) {
        fluent::textAt(dpy, buf, gc, kPad,
                       fluent::baselineIn(kCardsTop, 34, font),
                       "A procurar redes...", cTextDim);
    } else {
        for (int i = 0; i < (int)ns.size(); i++) drawCard(buf, i, ns[i]);
    }

    // rodapé: dica + mensagem de estado
    fluent::textAt(dpy, buf, gc, kPad,
                   fluent::baselineIn(H - kFootH, 20, font),
                   "clique: ligar . r: procurar . w: radio", cTextDim);
    if (!st.empty())
        fluent::textAt(dpy, buf, gc, kPad,
                       fluent::baselineIn(H - kFootH + 20, 20, font),
                       fluent::ellipsize(font, st, kPanelW - 2 * kPad), cAccent);

    XCopyArea(dpy, buf, win, gc, 0, 0, kPanelW, H, 0, 0);
    XFreePixmap(dpy, buf);
    XWindowAttributes attr;
    if (XGetWindowAttributes(dpy, win, &attr) &&
        (attr.width != kPanelW || attr.height != H)) {
        XResizeWindow(dpy, win, kPanelW, H);
        // Ancorado em baixo: quando aparecem mais redes o painel cresce para
        // cima em vez de avançar sobre a barra.
        fluent::placePanel(dpy, scr, win, kPanelW, H);
    }
    fluent::roundWindow(dpy, win, kPanelW, H, kRadius);
    // Flyout sem gestor de janelas: medido que uma janela gerida pode ficar por
    // cima do painel (moldura maximizada de um xterm, depois de o painel se
    // redimensionar) e que nesse estado os cliques deixam de chegar —
    // XQueryPointer resolvia para a moldura, nao para o painel, e um
    // XRaiseWindow manual devolvia-lhe os cliques. Reafirmar o topo a cada
    // desenho (inclui o ciclo de ~2 s) mantem o painel clicavel enquanto aberto.
    XRaiseWindow(dpy, win);
    XFlush(dpy);
}
}  // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--probe")) probe = true;
    int lock = open("/tmp/nigor-network.lock", O_CREAT | O_RDWR, 0600);
    if (lock >= 0 && flock(lock, LOCK_EX | LOCK_NB) != 0) {
        fprintf(stderr, "nigor-network: já em execução\n");
        return 0;
    }
    dpy = XOpenDisplay(nullptr);
    if (!dpy) { fprintf(stderr, "nigor-network: sem X\n"); return 1; }
    scr = DefaultScreen(dpy);
    std::string fs = cfg("font_size");
    int px = fs.empty() ? 13 : atoi(fs.c_str());
    if (px < 10 || px > 20) px = 13;
    font = ember::font(dpy, px);
    if (!font) { fprintf(stderr, "sem fonte\n"); return 1; }
    cMica = color(dpy, fluent::mica);
    cCard = color(dpy, fluent::card);
    cStroke = color(dpy, fluent::stroke);
    cDivider = color(dpy, fluent::divider);
    cText = color(dpy, fluent::text);
    cTextSec = color(dpy, fluent::textSec);
    cTextDim = color(dpy, fluent::textDim);
    cAccent = color(dpy, fluent::accent);
    cOnAccent = color(dpy, fluent::onAccent);
    cTrack = color(dpy, fluent::track);

    refresh();  // primeira leitura síncrona: a janela abre já com os dados
    // Flyout e não janela gerida: o gestor de janelas punha moldura à volta do
    // painel e descartava o X/Y dos pedidos de configuração (aplicava sempre a
    // posição antiga), por isso ao aparecerem mais redes o painel crescia para
    // fora do ecrã em vez de subir. Em override-redirect a geometria é nossa,
    // como no menu do sistema.
    const int H0 = kCardsTop + contentH(0) + kFootH;
    XSetWindowAttributes swa{};
    swa.background_pixel = cMica;
    swa.override_redirect = True;
    win = XCreateWindow(dpy, RootWindow(dpy, scr),
                        fluent::panelX(dpy, scr, kPanelW),
                        fluent::panelY(dpy, scr, H0), kPanelW, H0, 0,
                        DefaultDepth(dpy, scr), InputOutput,
                        DefaultVisual(dpy, scr),
                        CWBackPixel | CWOverrideRedirect, &swa);
    XStoreName(dpy, win, "Redes Wi-Fi");
    XClassHint ch{const_cast<char*>("nigor-network"),
                  const_cast<char*>("Nigor-network")};
    XSetClassHint(dpy, win, &ch);
    gc = XCreateGC(dpy, win, 0, nullptr);
    XSetFont(dpy, gc, font->fid);
    XSelectInput(dpy, win,
                 ExposureMask | KeyPressMask | ButtonPressMask |
                 StructureNotifyMask);
    fluent::roundWindow(dpy, win, kPanelW, H0, kRadius);
    XMapRaised(dpy, win);
    // Sem gestor de janelas a tratar do foco, o teclado só chega ao painel se
    // este o pedir.
    XSetInputFocus(dpy, win, RevertToParent, CurrentTime);
    drawPanel();
    if (probe) {
        std::lock_guard<std::mutex> lk(gMtx);
        printf("probe: wifi=%s hw=%s redes=%zu ligacao=[%s]\n",
               wifiOn ? "on" : "off", hwPresent ? "present" : "missing",
               nets.size(), activeConn.c_str());
        usleep(300000);
        return 0;
    }

    std::thread th(refreshLoop);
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
                if (ks == XK_Escape) {
                    quitThread = true;
                    th.detach();
                    return 0;
                }
                if (ks == XK_r) forceRescan = true;
                if (ks == XK_w) toggleWifi();
                if (ks == XK_Return) openNmtui();
            }
            if (ev.type == ButtonPress) {
                if (ev.xbutton.button == 4 || ev.xbutton.button == 5) {
                    forceRescan = true;  // roda força uma nova procura
                    continue;
                }
                if (ev.xbutton.button != 1) continue;
                if (ev.xbutton.y < kHeaderH) {
                    toggleWifi();
                    continue;
                }
                int rel = ev.xbutton.y - kCardsTop;
                if (rel >= 0) {
                    int i = rel / kCardStride;
                    std::string ssid;
                    {
                        std::lock_guard<std::mutex> lk(gMtx);
                        if (i >= 0 && i < (int)nets.size() && !nets[i].inUse)
                            ssid = nets[i].ssid;
                    }
                    if (!ssid.empty() && ssid != "(oculta)") connectTo(ssid);
                }
            }
        }
        pollfd p{ConnectionNumber(dpy), POLLIN, 0};
        poll(&p, 1, 150);
        if (dirty) {
            dirty = false;
            drawPanel();
        }
    }
}

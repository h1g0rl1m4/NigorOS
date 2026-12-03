// nigor-lock — ecrã de bloqueio do NigorOS (Super+L, menu «Bloquear» e «Suspender»).
//
// uso: nigor-lock              bloqueia; sai quando a palavra-passe do utilizador é aceite
//      nigor-lock --suspender  bloqueia e depois suspende (systemctl suspend)
//      nigor-lock --selftest
//
// Segurança:
//   · só diz que bloqueou depois de agarrar teclado E rato; se não conseguir, sai com erro
//     (e não suspende) em vez de deixar um ecrã que parece bloqueado mas não está;
//   · cobre todos os ecrãs e volta para cima de tudo a cada meio segundo;
//   · a palavra-passe vai para o PAM (serviço nigor-lock, ou system-auth) e é apagada da
//     memória logo a seguir; nunca vai para ficheiros, logs ou argumentos de processos;
//   · enquanto existir a seleção _NIGOR_LOCK, o nigor-notify não mostra avisos por cima.
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <security/pam_appl.h>
#include <X11/XKBlib.h>
#include <dirent.h>
#include <fstream>
#include <random>

#include "appearance.h"
#include "display_geometry.h"
#include "ember.h"
#include "text.h"
#include "liquid.h"
#include "red_ember.h"
#include "red_velvet_icons.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <poll.h>
#include <pwd.h>
#include <string>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {

constexpr size_t kMaxPassword = 256;

// Edição do campo (pura, testada). Só bytes imprimíveis entram; Backspace tira o último
// carácter UTF-8 inteiro; Ctrl+U/Esc limpam.
void typeInto(std::string& pw, const char* bytes, int n) {
    for (int i = 0; i < n && pw.size() < kMaxPassword; ++i) {
        const unsigned char c = static_cast<unsigned char>(bytes[i]);
        if (c >= 0x20 && c != 0x7f) pw.push_back(static_cast<char>(c));
    }
}
void backspace(std::string& pw) {
    if (pw.empty()) return;
    size_t i = pw.size() - 1;
    while (i > 0 && (static_cast<unsigned char>(pw[i]) & 0xC0) == 0x80) --i;
    explicit_bzero(&pw[i], pw.size() - i);
    pw.resize(i);
}
void wipe(std::string& pw) {
    if (!pw.empty()) explicit_bzero(&pw[0], pw.size());
    pw.clear();
}
// Latin-1 do XLookupString → UTF-8 (palavras-passe com acentos).
std::string latin1ToUtf8(const char* s, int n) {
    std::string out;
    for (int i = 0; i < n; ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) out.push_back(static_cast<char>(c));
        else { out.push_back(static_cast<char>(0xC0 | (c >> 6))); out.push_back(static_cast<char>(0x80 | (c & 0x3F))); }
    }
    return out;
}
size_t glyphs(const std::string& pw) {
    size_t n = 0;
    for (unsigned char c : pw) n += (c & 0xC0) != 0x80;
    return n;
}

// ---- estado mostrado no ecrã (só leitura de /sys; nada de processos) ----
std::string readLine(const std::string& path) {
    std::ifstream f(path);
    std::string v;
    std::getline(f, v);
    return v;
}
// "Bateria 80 %" ou "" (sem bateria).
std::string batteryText() {
    DIR* d = opendir("/sys/class/power_supply");
    if (!d) return "";
    std::string out;
    while (const dirent* e = readdir(d)) {
        const std::string base = std::string("/sys/class/power_supply/") + e->d_name;
        if (readLine(base + "/type") != "Battery" || readLine(base + "/scope") == "Device") continue;
        const std::string cap = readLine(base + "/capacity");
        if (!cap.empty()) { out = "Bateria " + cap + " %" + (readLine(base + "/status") == "Charging" ? " a carregar" : ""); break; }
    }
    closedir(d);
    return out;
}
// "Ligado à rede" se alguma interface (que não lo) estiver up.
std::string networkText() {
    DIR* d = opendir("/sys/class/net");
    if (!d) return "Sem rede";
    bool up = false;
    while (const dirent* e = readdir(d))
        if (e->d_name[0] != '.' && std::strcmp(e->d_name, "lo") && readLine(std::string("/sys/class/net/") + e->d_name + "/operstate") == "up")
            up = true;
    closedir(d);
    return up ? "Ligado à rede" : "Sem rede";
}
// Partículas só nas laterais: nunca por cima do relógio, do cartão nem das dicas.
bool outsideCenter(int x, int screenW, int halfBand) { return x < screenW / 2 - halfBand || x > screenW / 2 + halfBand; }

// ---- PAM ----
struct ConvData { const char* password; };
int conversation(int n, const pam_message** msg, pam_response** resp, void* data) {
    if (n <= 0 || n > PAM_MAX_NUM_MSG) return PAM_CONV_ERR;
    auto* r = static_cast<pam_response*>(std::calloc(static_cast<size_t>(n), sizeof(pam_response)));
    if (!r) return PAM_BUF_ERR;
    for (int i = 0; i < n; ++i) {
        if (msg[i]->msg_style == PAM_PROMPT_ECHO_OFF || msg[i]->msg_style == PAM_PROMPT_ECHO_ON) {
            r[i].resp = strdup(static_cast<ConvData*>(data)->password);
            if (!r[i].resp) { for (int j = 0; j < i; ++j) std::free(r[j].resp); std::free(r); return PAM_BUF_ERR; }
        }
    }
    *resp = r;
    return PAM_SUCCESS;
}
const char* pamService() { return access("/etc/pam.d/nigor-lock", R_OK) == 0 ? "nigor-lock" : "system-auth"; }
bool authenticate(const std::string& user, const std::string& password) {
    ConvData data{password.c_str()};
    pam_conv conv{conversation, &data};
    pam_handle_t* pam = nullptr;
    if (pam_start(pamService(), user.c_str(), &conv, &pam) != PAM_SUCCESS) return false;
    int r = pam_authenticate(pam, 0);
    if (r == PAM_SUCCESS) r = pam_acct_mgmt(pam, 0);
    pam_end(pam, r);
    return r == PAM_SUCCESS;
}

int selftestEcra(int& failures) {
    auto check = [&](bool ok, const char* what) { std::printf("%s %s\n", ok ? "PASS" : "FAIL", what); failures += !ok; };
    check(!outsideCenter(960, 1920, 320) && outsideCenter(100, 1920, 320) && outsideCenter(1800, 1920, 320),
          "partículas fora da faixa central (texto e campo)");
    check(networkText() == "Ligado à rede" || networkText() == "Sem rede", "estado da rede lido de /sys");
    return failures;
}
int selftest() {
    int fail = 0, total = 0;
    auto check = [&](bool ok, const char* what) { ++total; std::printf("%s %s\n", ok ? "PASS" : "FAIL", what); fail += !ok; };
    std::string pw;
    typeInto(pw, "ab\x01" "c", 4);
    check(pw == "abc", "só imprimíveis entram no campo");
    const std::string acento = latin1ToUtf8("\xe7", 1);   // ç
    typeInto(pw, acento.data(), static_cast<int>(acento.size()));
    check(glyphs(pw) == 4 && pw.size() == 5, "acentos contam como um carácter");
    backspace(pw);
    check(pw == "abc", "Backspace apaga o carácter UTF-8 inteiro");
    std::string longo(400, 'x');
    std::string campo;
    typeInto(campo, longo.data(), static_cast<int>(longo.size()));
    check(campo.size() == kMaxPassword, "campo limitado");
    wipe(campo);
    check(campo.empty(), "palavra-passe apagada");
    check(!authenticate("utilizador-que-nao-existe-nigor", "x"), "PAM recusa utilizador inexistente");
    { int f = 0; selftestEcra(f); fail += f; total += 2; }
    std::printf("SUMMARY %d PASS %d FAIL\n", total - fail, fail);
    return fail != 0;
}

bool grabAll(Display* d, Window w) {
    for (int i = 0; i < 100; ++i) {   // até 2 s: um menu aberto pode estar a segurar o teclado
        const int k = XGrabKeyboard(d, w, True, GrabModeAsync, GrabModeAsync, CurrentTime);
        const int p = XGrabPointer(d, w, False, ButtonPressMask | PointerMotionMask, GrabModeAsync, GrabModeAsync, w, None, CurrentTime);
        if (k == GrabSuccess && p == GrabSuccess) return true;
        if (k == GrabSuccess) XUngrabKeyboard(d, CurrentTime);
        if (p == GrabSuccess) XUngrabPointer(d, CurrentTime);
        usleep(20000);
    }
    return false;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1 && !std::strcmp(argv[1], "--selftest")) return selftest();
    const bool suspend = argc > 1 && !std::strcmp(argv[1], "--suspender");
    const passwd* pwent = getpwuid(getuid());
    if (!pwent) return 1;
    const std::string user = pwent->pw_name;
    mlockall(MCL_CURRENT | MCL_FUTURE);   // a palavra-passe não vai para a swap (se o limite deixar)

    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) return 1;
    const Window root = DefaultRootWindow(dpy);
    const Atom owner = XInternAtom(dpy, "_NIGOR_LOCK", False);
    if (XGetSelectionOwner(dpy, owner) != None) {   // já bloqueado: só suspende, se pedido
        XCloseDisplay(dpy);
        if (suspend) execl("/usr/bin/systemctl", "systemctl", "suspend", (char*)nullptr);
        return 0;
    }
    const auto all = nigor_display::rootRect(dpy);
    const auto mon = nigor_display::primary(dpy);
    using namespace nigor_appearance;
    const Tokens& t = tokens(false);   // sempre escuro: o ecrã de bloqueio não acende a sala
    XSetWindowAttributes attrs{};
    attrs.override_redirect = True;
    attrs.background_pixel = ember::color(dpy, t.bg);
    attrs.event_mask = ExposureMask | KeyPressMask | ButtonPressMask | VisibilityChangeMask;
    const Window win = XCreateWindow(dpy, root, all.x, all.y, all.w, all.h, 0, CopyFromParent, InputOutput, CopyFromParent,
                                     CWOverrideRedirect | CWBackPixel | CWEventMask, &attrs);
    XStoreName(dpy, win, "NigorOS - bloqueado");
    XClassHint hint{const_cast<char*>("nigor-lock"), const_cast<char*>("NigorLock")};
    XSetClassHint(dpy, win, &hint);
    // Cursor invisível
    char none[1] = {0};
    const Pixmap blank = XCreateBitmapFromData(dpy, win, none, 1, 1);
    XColor black{};
    const Cursor invisible = XCreatePixmapCursor(dpy, blank, blank, &black, &black, 0, 0);
    XDefineCursor(dpy, win, invisible);
    XMapRaised(dpy, win);
    XSync(dpy, False);
    if (!grabAll(dpy, win)) {
        std::fprintf(stderr, "nigor-lock: não foi possível agarrar o teclado e o rato; o ecrã NÃO foi bloqueado\n");
        XDestroyWindow(dpy, win);
        XCloseDisplay(dpy);
        return 1;
    }
    XSetSelectionOwner(dpy, owner, win, CurrentTime);
    XSync(dpy, False);
    if (suspend && fork() == 0) { execl("/usr/bin/systemctl", "systemctl", "suspend", (char*)nullptr); _exit(127); }

    nigor_text::Font font = nigor_text::open(dpy, 16), small = nigor_text::open(dpy, 14), big, dateFont, nameFont, initialFont;
    // Relógio e data como na referência: Noto Sans fina, o relógio a ~18 % da altura do ecrã.
    // (Maiores do que o teto de nigor_text::open, feito para janelas normais.)
    auto xft = [&](nigor_text::Font& f, int px, const char* weight, bool bold) {
        const std::string name = std::string(nigor_appearance::interfaceFamily) + ":pixelsize=" + std::to_string(px) + weight;
        f.xft = XftFontOpenName(dpy, DefaultScreen(dpy), name.c_str());
        if (f.xft) { f.ascent = f.xft->ascent; f.descent = f.xft->descent; }
        else f = nigor_text::open(dpy, std::min(px, 28), bold);
    };
    xft(big, std::clamp(mon.h * 176 / 1000, 72, 260), ":weight=40", false);
    xft(dateFont, std::clamp(mon.h / 41, 18, 34), ":weight=50", false);
    xft(nameFont, 22, ":bold", true);
    xft(initialFont, 38, ":bold", true);
    const GC gc = XCreateGC(dpy, win, 0, nullptr);
    std::string pw, message;
    bool checking = false, reveal = false;
    const int depth = DefaultDepth(dpy, DefaultScreen(dpy));
    Visual* visual = DefaultVisual(dpy, DefaultScreen(dpy));
    // Fundo: o papel de parede deste ecrã, desfocado e escurecido (uma vez, ao bloquear).
    const Pixmap backdrop = XCreatePixmap(dpy, win, mon.w, mon.h, depth);
    nigor_liquid::Image wall = nigor_liquid::wallpaper(dpy, DefaultScreen(dpy), mon.x, mon.y, mon.w, mon.h);
    if (wall.px.empty()) {
        ember::rounded(dpy, backdrop, gc, 0, 0, mon.w, mon.h, 0, ember::color(dpy, t.bg));
    } else {
        nigor_liquid::boxBlur(wall, 28);
        const auto base = nigor_glass::rgb(t.bg);
        for (uint32_t& px : wall.px) px = nigor_liquid::pack(nigor_glass::over(base, 0.38, nigor_liquid::rgbOf(px)));
        nigor_liquid::Glass shown;
        shown.w = wall.w; shown.h = wall.h; shown.out = wall.px;
        nigor_liquid::put(dpy, backdrop, gc, shown, visual, depth);
    }
    // Cartão do utilizador em vidro espesso (Material::Thick) sobre o fundo real.
    const int cardW = 420, cardH = 230, cardX = (mon.w - cardW) / 2, cardY = mon.h * 565 / 1000;
    nigor_liquid::Glass card;
    if (!wall.px.empty()) {
        nigor_liquid::Image under{cardW, cardH, std::vector<uint32_t>((size_t)cardW * cardH)};
        for (int yy = 0; yy < cardH; ++yy)
            for (int xx = 0; xx < cardW; ++xx) under.px[(size_t)yy * cardW + xx] = wall.at(cardX + xx, cardY + yy);
        nigor_liquid::Params cp = nigor_liquid::preset(nigor_liquid::Material::Thick);
        cp.radius = 22;
        nigor_liquid::build(card, under, cp, t, false);
        nigor_liquid::light(card);
    }
    const std::string fullName = [&] {
        std::string g = pwent->pw_gecos ? pwent->pw_gecos : "";
        g = g.substr(0, g.find(','));
        return g.empty() ? user : g;
    }();
    // Frame composto (fundo + cartão + texto): as partículas restauram a partir dele.
    const Pixmap frame = XCreatePixmap(dpy, win, mon.w, mon.h, depth);
    auto paint = [&] {
        const Pixmap buf = frame;
        XCopyArea(dpy, backdrop, buf, gc, 0, 0, mon.w, mon.h, 0, 0);
        auto centered = [&](const nigor_text::Font& f, const char* c, const std::string& s, int top) {
            XSetForeground(dpy, gc, ember::color(dpy, c));
            nigor_text::draw(dpy, buf, gc, f, (mon.w - nigor_text::width(dpy, f, s)) / 2, top + f.ascent, s);
        };
        const time_t now = time(nullptr);
        std::tm lt{};
        localtime_r(&now, &lt);
        char hm[16], date[64];
        std::strftime(hm, sizeof hm, "%H:%M", &lt);
        static const char* dias[] = {"domingo", "segunda-feira", "terça-feira", "quarta-feira", "quinta-feira", "sexta-feira", "sábado"};
        static const char* meses[] = {"janeiro", "fevereiro", "março", "abril", "maio", "junho", "julho", "agosto",
                                      "setembro", "outubro", "novembro", "dezembro"};
        std::snprintf(date, sizeof date, "%s, %d de %s", dias[lt.tm_wday], lt.tm_mday, meses[lt.tm_mon]);
        int y = mon.h * 14 / 100;
        const int logo = std::clamp(mon.h / 23, 24, 48);
        nigor_icon::paintRedVelvetIcon(dpy, buf, "nigor-emblem", logo, (mon.w - logo) / 2, std::max(12, mon.h * 52 / 1000));
        centered(big, t.text, hm, y);
        y += big.height() - big.descent / 2;
        centered(dateFont, t.text, date, y);
        // Cartão: vidro espesso (ou laca, sem papel de parede).
        if (card.ready()) nigor_liquid::put(dpy, buf, gc, card, visual, depth, cardX, cardY);
        else ember::rounded(dpy, buf, gc, cardX, cardY, cardW, cardH, r2, ember::color(dpy, t.surface));
        // Avatar com a inicial, a sair do topo do cartão (referência), num anel carmesim.
        const int av = 96, ax = (mon.w - av) / 2, ay = cardY - av * 3 / 5;
        XSetForeground(dpy, gc, ember::color(dpy, t.accent));
        XFillArc(dpy, buf, gc, ax - 3, ay - 3, av + 6, av + 6, 0, 360 * 64);
        XSetForeground(dpy, gc, ember::color(dpy, t.accentFill));
        XFillArc(dpy, buf, gc, ax, ay, av, av, 0, 360 * 64);
        {
            const std::string initial = fullName.empty() ? "?" : std::string(1, (char)std::toupper((unsigned char)fullName[0]));
            XSetForeground(dpy, gc, ember::color(dpy, t.text));
            nigor_text::draw(dpy, buf, gc, initialFont, (mon.w - nigor_text::width(dpy, initialFont, initial)) / 2,
                             ay + (av + initialFont.ascent - initialFont.descent) / 2, initial);
        }
        y = ay + av + s3;
        centered(nameFont, t.text, fullName, y);
        y += nameFont.height();
        centered(small, t.textDim, "Sessão bloqueada", y);
        y += small.height() + s4;
        const int bw = 356, bh = 52, bx = (mon.w - bw) / 2;
        ember::rounded(dpy, buf, gc, bx - 2, y - 2, bw + 4, bh + 4, bh / 2 + 2, ember::color(dpy, t.accentFill));
        ember::rounded(dpy, buf, gc, bx, y, bw, bh, bh / 2, ember::color(dpy, t.accent));
        ember::rounded(dpy, buf, gc, bx + 1, y + 1, bw - 2, bh - 2, bh / 2 - 1, ember::color(dpy, t.sunken));
        {   // botão redondo de entrar, com a seta (Enter)
            const int gs = 38, gx = bx + bw - gs - 7, gy = y + (bh - gs) / 2;
            XSetForeground(dpy, gc, ember::color(dpy, t.accentFill));
            XFillArc(dpy, buf, gc, gx, gy, gs, gs, 0, 360 * 64);
            XSetForeground(dpy, gc, ember::color(dpy, t.text));
            XSetLineAttributes(dpy, gc, 2, LineSolid, CapRound, JoinRound);
            XDrawLine(dpy, buf, gc, gx + 11, gy + gs / 2, gx + gs - 11, gy + gs / 2);
            XDrawLine(dpy, buf, gc, gx + gs - 17, gy + gs / 2 - 6, gx + gs - 11, gy + gs / 2);
            XDrawLine(dpy, buf, gc, gx + gs - 17, gy + gs / 2 + 6, gx + gs - 11, gy + gs / 2);
            XSetLineAttributes(dpy, gc, 0, LineSolid, CapButt, JoinMiter);
        }
        // Olho (Tab mostra/esconde): aberto = a mostrar.
        const int ex = bx + bw - 38 - 7 - 22, ey = y + bh / 2;
        XSetForeground(dpy, gc, ember::color(dpy, reveal ? t.accent : t.textDim));
        XSetLineAttributes(dpy, gc, 2, LineSolid, CapRound, JoinRound);
        XDrawArc(dpy, buf, gc, ex - 9, ey - 6, 18, 12, 0, 360 * 64);
        XFillArc(dpy, buf, gc, ex - 3, ey - 3, 6, 6, 0, 360 * 64);
        if (!reveal) XDrawLine(dpy, buf, gc, ex - 9, ey + 7, ex + 9, ey - 7);
        XSetLineAttributes(dpy, gc, 0, LineSolid, CapButt, JoinMiter);
        const size_t n = std::min<size_t>(glyphs(pw), 24);
        if (checking) centered(small, t.textDim, "A verificar…", y + (bh - small.height()) / 2);
        else if (n == 0) centered(small, t.textDim, "Palavra-passe", y + (bh - small.height()) / 2);
        else if (reveal) centered(font, t.text, pw, y + (bh - font.height()) / 2);
        else {
            const int dot = 8, gap = 6, w = static_cast<int>(n) * (dot + gap) - gap;
            XSetForeground(dpy, gc, ember::color(dpy, t.text));
            for (size_t i = 0; i < n; ++i) XFillArc(dpy, buf, gc, (mon.w - w) / 2 + static_cast<int>(i) * (dot + gap), y + (bh - dot) / 2, dot, dot, 0, 360 * 64);
        }
        y += bh + s3;
        unsigned caps = 0;
        XkbGetIndicatorState(dpy, XkbUseCoreKbd, &caps);
        if (!message.empty()) centered(small, t.error, message, y);
        else if (caps & 1) centered(small, t.warn, "Caps Lock ativo", y);
        else centered(small, t.textDim, "Prima Enter para desbloquear · Tab mostra a palavra-passe", y);
        // Rodapé: estado real (rede e bateria) em baixo à esquerda, como na referência.
        std::string status = networkText();
        if (const std::string bat = batteryText(); !bat.empty()) status += "    " + bat;
        XSetForeground(dpy, gc, ember::color(dpy, t.text));
        nigor_text::draw(dpy, buf, gc, small, 40, mon.h - 40, status);
        centered(small, t.textDim, "Esc limpa", mon.h - 40);
        XCopyArea(dpy, buf, win, gc, 0, 0, mon.w, mon.h, mon.x - all.x, mon.y - all.y);
        XFlush(dpy);
    };
    nigor_red_ember::Field embers;
    embers.configure(dpy, mon.w, mon.h);
    paint();
    auto lastRaise = std::chrono::steady_clock::now();
    int lastMinute = -1;
    for (bool locked = true; locked;) {
        while (XPending(dpy)) {
            XEvent e;
            XNextEvent(dpy, &e);
            if (e.type == Expose) paint();
            else if (e.type == VisibilityNotify && e.xvisibility.state != VisibilityUnobscured) XRaiseWindow(dpy, win);
            else if (e.type == KeyPress) {
                char b[32];
                KeySym ks = 0;
                const int n = XLookupString(&e.xkey, b, sizeof b, &ks, nullptr);
                message.clear();
                if (ks == XK_Tab) { reveal = !reveal; paint(); continue; }
                if (ks == XK_Return || ks == XK_KP_Enter) {
                    reveal = false;
                    if (pw.empty()) continue;
                    checking = true; paint();
                    const bool ok = authenticate(user, pw);
                    wipe(pw);
                    checking = false;
                    if (ok) { locked = false; break; }
                    message = "Palavra-passe incorreta.";
                } else if (ks == XK_Escape || ((e.xkey.state & ControlMask) && (ks == XK_u || ks == XK_U))) { wipe(pw); reveal = false; }
                else if (ks == XK_BackSpace) backspace(pw);
                else if (n > 0 && !(e.xkey.state & ControlMask)) {
                    const std::string u = latin1ToUtf8(b, n);
                    typeInto(pw, u.data(), static_cast<int>(u.size()));
                }
                explicit_bzero(b, sizeof b);
                paint();
            }
        }
        if (!locked) break;
        const auto now = std::chrono::steady_clock::now();
        if (now - lastRaise > std::chrono::milliseconds(500)) { XRaiseWindow(dpy, win); lastRaise = now; }
        const time_t tt = time(nullptr);
        std::tm lt{};
        localtime_r(&tt, &lt);
        if (lt.tm_min != lastMinute) { lastMinute = lt.tm_min; paint(); }
        embers.tick(dpy, win, gc, mon.x - all.x, mon.y - all.y,
            [&](int x, int y, int size) {
                XCopyArea(dpy, frame, win, gc, x, y, size, size, x + mon.x - all.x, y + mon.y - all.y);
            }, [&](int x, int) { return outsideCenter(x, mon.w, cardW / 2 + 46); });
        pollfd p{ConnectionNumber(dpy), POLLIN, 0};
        poll(&p, 1, embers.active() ? embers.wait() : 250);
        while (waitpid(-1, nullptr, WNOHANG) > 0) {}
    }
    wipe(pw);
    XUngrabKeyboard(dpy, CurrentTime);
    XUngrabPointer(dpy, CurrentTime);
    XFreePixmap(dpy, frame);
    XFreePixmap(dpy, backdrop);
    XDestroyWindow(dpy, win);
    XCloseDisplay(dpy);
    return 0;
}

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

#include "appearance.h"
#include "display_geometry.h"
#include "ember.h"
#include "text.h"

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

    nigor_text::Font font = nigor_text::open(dpy, 16), small = nigor_text::open(dpy, 14), big;
    // O relógio é maior do que o teto de nigor_text::open (feito para janelas normais).
    big.xft = XftFontOpenName(dpy, DefaultScreen(dpy), "sans:pixelsize=80:weight=200");
    if (big.xft) { big.ascent = big.xft->ascent; big.descent = big.xft->descent; }
    else big = nigor_text::open(dpy, 20, true);
    const GC gc = XCreateGC(dpy, win, 0, nullptr);
    std::string pw, message;
    bool checking = false;
    auto paint = [&] {
        const Pixmap buf = XCreatePixmap(dpy, win, mon.w, mon.h, DefaultDepth(dpy, DefaultScreen(dpy)));
        ember::rounded(dpy, buf, gc, 0, 0, mon.w, mon.h, 0, ember::color(dpy, t.bg));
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
        int y = mon.h / 2 - big.height() - 80;
        centered(big, t.text, hm, y);
        y += big.height() + s2;
        centered(font, t.textDim, date, y);
        y += font.height() + s5 + s4;
        centered(font, t.text, user, y);
        y += font.height() + s3;
        const int bw = 320, bh = font.height() + 2 * s3, bx = (mon.w - bw) / 2;
        ember::rounded(dpy, buf, gc, bx, y, bw, bh, r1, ember::color(dpy, t.outline));
        ember::rounded(dpy, buf, gc, bx + 1, y + 1, bw - 2, bh - 2, r1, ember::color(dpy, t.sunken));
        // A fita: carmesim no campo, como o foco no resto do NigorOS.
        XSetForeground(dpy, gc, ember::color(dpy, t.accent));
        XFillRectangle(dpy, buf, gc, bx + 1, y + bh - 3, bw - 2, 2);
        const size_t n = std::min<size_t>(glyphs(pw), 24);
        if (checking) centered(small, t.textDim, "A verificar…", y + (bh - small.height()) / 2);
        else if (n == 0) centered(small, t.textDim, "Palavra-passe", y + (bh - small.height()) / 2);
        else {
            const int dot = 8, gap = 6, w = static_cast<int>(n) * (dot + gap) - gap;
            XSetForeground(dpy, gc, ember::color(dpy, t.text));
            for (size_t i = 0; i < n; ++i) XFillArc(dpy, buf, gc, (mon.w - w) / 2 + static_cast<int>(i) * (dot + gap), y + (bh - dot) / 2, dot, dot, 0, 360 * 64);
        }
        y += bh + s3;
        if (!message.empty()) centered(small, t.error, message, y);
        centered(small, t.textDim, "Enter desbloqueia · Esc limpa", mon.h - 60);
        XCopyArea(dpy, buf, win, gc, 0, 0, mon.w, mon.h, mon.x - all.x, mon.y - all.y);
        XFreePixmap(dpy, buf);
        XFlush(dpy);
    };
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
                if (ks == XK_Return || ks == XK_KP_Enter) {
                    if (pw.empty()) continue;
                    checking = true; paint();
                    const bool ok = authenticate(user, pw);
                    wipe(pw);
                    checking = false;
                    if (ok) { locked = false; break; }
                    message = "Palavra-passe incorreta.";
                } else if (ks == XK_Escape || ((e.xkey.state & ControlMask) && (ks == XK_u || ks == XK_U))) wipe(pw);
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
        pollfd p{ConnectionNumber(dpy), POLLIN, 0};
        poll(&p, 1, 250);
        while (waitpid(-1, nullptr, WNOHANG) > 0) {}
    }
    wipe(pw);
    XUngrabKeyboard(dpy, CurrentTime);
    XUngrabPointer(dpy, CurrentTime);
    XDestroyWindow(dpy, win);
    XCloseDisplay(dpy);
    return 0;
}

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <security/pam_appl.h>

#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <cstdlib>
#include <cstring>
#include <grp.h>
#include <pwd.h>
#include <string>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "appearance.h"

namespace {
constexpr int kWindowWidth = 440;
constexpr int kWindowHeight = 340;
constexpr int kMaxXauthSize = 1024 * 1024;
constexpr std::size_t kUserSize = 64;
constexpr std::size_t kPasswordSize = 128;
#ifndef NIGOR_SESSION_START_PATH
#define NIGOR_SESSION_START_PATH "/nigor/bin/nigor-session-start"
#endif
#ifndef NIGOR_DEFAULT_USERNAME
#define NIGOR_DEFAULT_USERNAME "nigor"
#endif
constexpr const char* kSessionStartPath = NIGOR_SESSION_START_PATH;

// Paleta: os tokens escuros do sistema (src/ui/appearance.h, "Seda sobre laca").
// O greeter corre antes da sessão, como root: usa só as constantes de tokens(),
// nunca lê o settings.conf de ninguém, não tem variante clara e mantém as
// fontes bitmap do X (nada de Xft/fontconfig num processo root).
const nigor_appearance::Tokens& kTokens = nigor_appearance::tokens(false);
const char* const kBackground = kTokens.bg;
const char* const kSurface = kTokens.surface;
const char* const kFieldFill = kTokens.sunken;
const char* const kBorder = kTokens.outline;
const char* const kAccent = kTokens.accentFill;     // corpo da fita
const char* const kAccentBright = kTokens.accent;   // fio da fita e foco
const char* const kSheen = kTokens.sheen;
const char* const kText = kTokens.text;
const char* const kTextMuted = kTokens.textDim;
const char* const kDanger = kTokens.error;

Display* display = nullptr;
Window root = 0;
Window window = 0;
GC gc = 0;
int screen = 0;
XFontStruct* fontTitle = nullptr;
XFontStruct* fontBody = nullptr;

char username[kUserSize] = NIGOR_DEFAULT_USERNAME;
char password[kPasswordSize] = {};
char statusMessage[128] = {};
bool editingPassword = false;

unsigned long color(const char* value) {
    XColor parsed{};
    Colormap colormap = DefaultColormap(display, screen);
    if (!XParseColor(display, colormap, value, &parsed) ||
        !XAllocColor(display, colormap, &parsed)) {
        return BlackPixel(display, screen);
    }
    return parsed.pixel;
}

void setFont(XFontStruct* font) {
    if (font != nullptr) XSetFont(display, gc, font->fid);
}

void drawText(int x, int y, const char* value, std::size_t length,
              unsigned long foreground, XFontStruct* font = nullptr) {
    setFont(font);
    XSetForeground(display, gc, foreground);
    XDrawString(display, window, gc, x, y, value,
                static_cast<int>(length));
}

void drawCentered(int y, const char* value, unsigned long foreground,
                  XFontStruct* font = nullptr) {
    const std::size_t length = std::strlen(value);
    const int width = font != nullptr
        ? XTextWidth(font, value, static_cast<int>(length))
        : static_cast<int>(length) * 6;
    drawText(kWindowWidth / 2 - width / 2, y, value, length,
             foreground, font);
}

void drawField(int y, const char* label, const char* value,
               std::size_t length, bool selected) {
    drawText(48, y - 10, label, std::strlen(label), color(kTextMuted),
             fontBody);
    XSetForeground(display, gc, color(kFieldFill));
    XFillRectangle(display, window, gc, 48, y, 344, 36);
    XSetForeground(display, gc,
                   color(selected ? kAccentBright : kBorder));
    XDrawRectangle(display, window, gc, 48, y, 343, 35);
    if (selected) {
        XDrawRectangle(display, window, gc, 49, y + 1, 341, 33);
    }
    drawText(60, y + 24, value, length, color(kText), fontBody);
}

void drawLogin() {
    XSetForeground(display, gc, color(kBackground));
    XFillRectangle(display, window, gc, 0, 0, kWindowWidth, kWindowHeight);

    XSetForeground(display, gc, color(kSurface));
    XFillRectangle(display, window, gc, 28, 24, 384, 296);
    XSetForeground(display, gc, color(kBorder));
    XDrawRectangle(display, window, gc, 28, 24, 383, 295);
    // A fita no topo do cartão: corpo no acento, fio especular por cima.
    XSetForeground(display, gc, color(kAccent));
    XFillRectangle(display, window, gc, 28, 24, 384, 3);
    XSetForeground(display, gc, color(kAccentBright));
    XDrawLine(display, window, gc, 28, 24, 411, 24);
    XSetForeground(display, gc, color(kSheen));
    XDrawLine(display, window, gc, 29, 27, 410, 27);

    drawCentered(74, "NigorOS", color(kText), fontTitle);
    drawCentered(96, "Nova Igor Operating System", color(kTextMuted),
                 fontBody);
    XSetForeground(display, gc, color(kBorder));
    XDrawLine(display, window, gc, 60, 112, kWindowWidth - 60, 112);

    drawField(148, "Utilizador:", username, std::strlen(username),
              !editingPassword);
    std::string masked(std::strlen(password), '*');
    drawField(214, "Palavra-passe:", masked.c_str(), masked.size(),
              editingPassword);

    if (statusMessage[0] != '\0') {
        drawCentered(274, statusMessage, color(kDanger), fontBody);
    }
    drawCentered(298, "Tab alterna campos  |  Enter confirma",
                 color(kTextMuted), fontBody);
    drawCentered(316, "Esc limpa os campos", color(kTextMuted), fontBody);
    XFlush(display);
}

int pamConversation(int count, const pam_message** messages,
                    pam_response** responses, void* data) {
    (void)data;
    if (count <= 0 || messages == nullptr || responses == nullptr) {
        return PAM_CONV_ERR;
    }

    auto* reply = static_cast<pam_response*>(
        std::calloc(static_cast<std::size_t>(count), sizeof(pam_response)));
    if (reply == nullptr) return PAM_BUF_ERR;

    for (int i = 0; i < count; ++i) {
        if (messages[i] == nullptr) {
            for (int j = 0; j < i; ++j) std::free(reply[j].resp);
            std::free(reply);
            return PAM_CONV_ERR;
        }

        const char* answer = nullptr;
        switch (messages[i]->msg_style) {
            case PAM_PROMPT_ECHO_ON:
                answer = username;
                break;
            case PAM_PROMPT_ECHO_OFF:
                answer = password;
                break;
            case PAM_TEXT_INFO:
            case PAM_ERROR_MSG:
                reply[i].resp = nullptr;
                continue;
            default:
                for (int j = 0; j < i; ++j) std::free(reply[j].resp);
                std::free(reply);
                return PAM_CONV_ERR;
        }

        reply[i].resp = ::strdup(answer);
        if (reply[i].resp == nullptr) {
            for (int j = 0; j < i; ++j) std::free(reply[j].resp);
            std::free(reply);
            return PAM_BUF_ERR;
        }
    }

    *responses = reply;
    return PAM_SUCCESS;
}

void wipePassword() {
    volatile char* value = password;
    for (std::size_t i = 0; i < sizeof(password); ++i) value[i] = '\0';
}

bool ensureRuntimeDirectory(const passwd& account, char* path,
                            std::size_t pathSize, bool* created) {
    const int length = std::snprintf(path, pathSize, "/run/user/%u",
                                     static_cast<unsigned int>(account.pw_uid));
    if (length < 0 || static_cast<std::size_t>(length) >= pathSize) return false;

    struct stat info{};
    if (lstat(path, &info) == 0) {
        return S_ISDIR(info.st_mode) && !S_ISLNK(info.st_mode) &&
               info.st_uid == account.pw_uid &&
               (info.st_mode & 0777) == 0700;
    }
    if (errno != ENOENT || mkdir(path, 0700) != 0) return false;
    if (chown(path, account.pw_uid, account.pw_gid) != 0 ||
        chmod(path, 0700) != 0) {
        rmdir(path);
        return false;
    }
    *created = true;
    return true;
}

bool copyXAuthority(const passwd& account, char* destination,
                    std::size_t destinationSize) {
    const char* sourcePath = std::getenv("XAUTHORITY");
    if (sourcePath == nullptr || sourcePath[0] == '\0') {
        sourcePath = "/root/.Xauthority";
    }

    int input = open(sourcePath, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (input < 0) return false;
    struct stat sourceInfo{};
    if (fstat(input, &sourceInfo) != 0 ||
        !S_ISREG(sourceInfo.st_mode) || sourceInfo.st_uid != 0 ||
        sourceInfo.st_size <= 0 || sourceInfo.st_size > kMaxXauthSize) {
        close(input);
        return false;
    }

    int length = std::snprintf(destination, destinationSize,
                               "/tmp/.nigoros-xauth-%ld-XXXXXX",
                               static_cast<long>(getpid()));
    if (length < 0 || static_cast<std::size_t>(length) >= destinationSize) {
        close(input);
        return false;
    }

    int output = mkstemp(destination);
    if (output < 0) {
        close(input);
        return false;
    }
    bool success = fchmod(output, S_IRUSR | S_IWUSR) == 0 &&
                   fchown(output, account.pw_uid, account.pw_gid) == 0;

    char buffer[4096];
    while (success) {
        ssize_t bytesRead = read(input, buffer, sizeof(buffer));
        if (bytesRead == 0) break;
        if (bytesRead < 0) {
            if (errno == EINTR) continue;
            success = false;
            break;
        }
        ssize_t offset = 0;
        while (offset < bytesRead) {
            ssize_t bytesWritten = write(output, buffer + offset,
                                         static_cast<std::size_t>(bytesRead - offset));
            if (bytesWritten < 0) {
                if (errno == EINTR) continue;
                success = false;
                break;
            }
            offset += bytesWritten;
        }
    }

    close(input);
    if (close(output) != 0) success = false;
    if (!success) unlink(destination);
    return success;
}

void freePamEnvironment(char** environment) {
    if (environment == nullptr) return;
    for (char** item = environment; *item != nullptr; ++item) std::free(*item);
    std::free(environment);
}

bool runUserSession(pam_handle_t* pam, const passwd& account) {
    if (pam_setcred(pam, PAM_ESTABLISH_CRED) != PAM_SUCCESS) {
        std::strcpy(statusMessage, "Nao foi possivel preparar a conta.");
        return false;
    }

    if (pam_open_session(pam, 0) != PAM_SUCCESS) {
        pam_setcred(pam, PAM_DELETE_CRED);
        std::strcpy(statusMessage, "Nao foi possivel abrir a sessao.");
        return false;
    }

    char runtimePath[64] = {};
    bool createdRuntimeDirectory = false;
    if (!ensureRuntimeDirectory(account, runtimePath, sizeof(runtimePath),
                                &createdRuntimeDirectory)) {
        pam_close_session(pam, 0);
        pam_setcred(pam, PAM_DELETE_CRED);
        std::strcpy(statusMessage, "Nao foi possivel preparar a sessao do utilizador.");
        return false;
    }

    char authorityPath[128] = {};
    if (!copyXAuthority(account, authorityPath, sizeof(authorityPath))) {
        if (createdRuntimeDirectory) rmdir(runtimePath);
        pam_close_session(pam, 0);
        pam_setcred(pam, PAM_DELETE_CRED);
        std::strcpy(statusMessage, "Nao foi possivel iniciar o ambiente grafico.");
        return false;
    }

    char** pamEnvironment = pam_getenvlist(pam);
    XUnmapWindow(display, window);
    XFlush(display);
    pid_t child = fork();
    if (child == 0) {
        close(ConnectionNumber(display));
        clearenv();
        if (pamEnvironment != nullptr) {
            for (char** item = pamEnvironment; *item != nullptr; ++item) {
                char* separator = std::strchr(*item, '=');
                if (separator == nullptr) continue;
                *separator = '\0';
                setenv(*item, separator + 1, 1);
                *separator = '=';
            }
        }

        setenv("HOME", account.pw_dir, 1);
        setenv("USER", account.pw_name, 1);
        setenv("LOGNAME", account.pw_name, 1);
        setenv("SHELL", account.pw_shell, 1);
        setenv("PATH", "/nigor/bin:/usr/local/sbin:/usr/local/bin:/usr/bin", 1);
        setenv("DISPLAY", DisplayString(display), 1);
        setenv("XAUTHORITY", authorityPath, 1);
        setenv("XDG_RUNTIME_DIR", runtimePath, 1);
        setenv("XDG_SESSION_TYPE", "x11", 1);
        setenv("XDG_CURRENT_DESKTOP", "NigorOS", 1);
        setenv("DESKTOP_SESSION", "nigoros", 1);
        setenv("NIGOR_LIVE", "1", 1);

        if (chdir(account.pw_dir) != 0 ||
            initgroups(account.pw_name, account.pw_gid) != 0 ||
            setgid(account.pw_gid) != 0 || setuid(account.pw_uid) != 0) {
            _exit(126);
        }

        char* const sessionArguments[] = {
            const_cast<char*>("/usr/bin/dbus-run-session"),
            const_cast<char*>("--"), const_cast<char*>("/bin/bash"),
            const_cast<char*>("--login"),
            const_cast<char*>(kSessionStartPath), nullptr};
        execv(sessionArguments[0], sessionArguments);
        _exit(127);
    }

    bool success = child > 0;
    if (child > 0) {
        int childStatus = 0;
        while (waitpid(child, &childStatus, 0) < 0) {
            if (errno == EINTR) continue;
            success = false;
            break;
        }
        if (success && (!WIFEXITED(childStatus) || WEXITSTATUS(childStatus) != 0)) {
            success = false;
        }
    }

    freePamEnvironment(pamEnvironment);
    unlink(authorityPath);
    if (createdRuntimeDirectory) rmdir(runtimePath);
    pam_close_session(pam, 0);
    pam_setcred(pam, PAM_DELETE_CRED);

    XMapRaised(display, window);
    XSync(display, False);
    XSetInputFocus(display, window, RevertToParent, CurrentTime);

    if (!success) {
        std::strcpy(statusMessage,
                    "A sessao terminou; verifica a configuracao do ambiente.");
    } else {
        statusMessage[0] = '\0';
    }
    return success;
}

bool authenticateAndRunSession() {
    passwd* account = getpwnam(username);
    if (account == nullptr || account->pw_uid == 0 ||
        account->pw_shell == nullptr ||
        std::strstr(account->pw_shell, "nologin") != nullptr ||
        std::strstr(account->pw_shell, "false") != nullptr) {
        std::strcpy(statusMessage, "Utilizador ou palavra-passe incorretos.");
        wipePassword();
        return false;
    }

    const std::string accountName(account->pw_name);
    const uid_t accountUid = account->pw_uid;
    const gid_t accountGid = account->pw_gid;
    const std::string accountHome(account->pw_dir);
    const std::string accountShell(account->pw_shell);
    passwd safeAccount{};
    safeAccount.pw_name = const_cast<char*>(accountName.c_str());
    safeAccount.pw_uid = accountUid;
    safeAccount.pw_gid = accountGid;
    safeAccount.pw_dir = const_cast<char*>(accountHome.c_str());
    safeAccount.pw_shell = const_cast<char*>(accountShell.c_str());

    pam_conv conversation{pamConversation, nullptr};
    pam_handle_t* pam = nullptr;
    int result = pam_start("login", accountName.c_str(), &conversation, &pam);
    if (result != PAM_SUCCESS || pam == nullptr) {
        wipePassword();
        if (pam != nullptr) pam_end(pam, result);
        std::strcpy(statusMessage, "Nao foi possivel iniciar a autenticacao.");
        return false;
    }
    result = pam_set_item(pam, PAM_TTY, "/dev/tty1");
    if (result == PAM_SUCCESS) result = pam_authenticate(pam, 0);
    if (result == PAM_SUCCESS) result = pam_acct_mgmt(pam, 0);
    wipePassword();

    if (result != PAM_SUCCESS) {
        std::strcpy(statusMessage, "Utilizador ou palavra-passe incorretos.");
        if (pam != nullptr) pam_end(pam, result);
        return false;
    }

    statusMessage[0] = '\0';
    drawLogin();
    runUserSession(pam, safeAccount);
    pam_end(pam, PAM_SUCCESS);
    return true;
}

bool validUsernameCharacter(unsigned char value) {
    return (value >= 'a' && value <= 'z') ||
           (value >= 'A' && value <= 'Z') ||
           (value >= '0' && value <= '9') ||
           value == '_' || value == '-' || value == '.';
}
}  // namespace

int main() {
    if (geteuid() != 0) {
        std::fprintf(stderr, "nigor-login must run as root to authenticate with PAM.\n");
        return 1;
    }

    display = XOpenDisplay(nullptr);
    if (display == nullptr) return 1;

    screen = DefaultScreen(display);
    root = DefaultRootWindow(display);
    const int screenWidth = DisplayWidth(display, screen);
    const int screenHeight = DisplayHeight(display, screen);

    XSetWindowBackground(display, root, color(kBackground));
    XClearWindow(display, root);
    // Seta em vez do "X" que o servidor X mostra por omissão sobre o fundo.
    XDefineCursor(display, root, XCreateFontCursor(display, XC_left_ptr));
    window = XCreateSimpleWindow(display, root,
        (screenWidth - kWindowWidth) / 2,
        (screenHeight - kWindowHeight) / 2,
        kWindowWidth, kWindowHeight, 0,
        color(kAccent), color(kBackground));
    XSetWindowAttributes windowAttributes{};
    windowAttributes.override_redirect = True;
    XChangeWindowAttributes(display, window, CWOverrideRedirect,
                            &windowAttributes);

    XSelectInput(display, window,
                 ExposureMask | KeyPressMask | StructureNotifyMask);
    XMapRaised(display, window);

    XEvent mapEvent{};
    do {
        XWindowEvent(display, window, StructureNotifyMask, &mapEvent);
    } while (mapEvent.type != MapNotify);

    XSetInputFocus(display, window, RevertToParent, CurrentTime);
    XFlush(display);
    gc = XCreateGC(display, window, 0, nullptr);
    fontTitle = XLoadQueryFont(display, "10x20");
    fontBody = XLoadQueryFont(display, "9x15");

    XEvent event{};
    while (true) {
        XNextEvent(display, &event);
        if (event.type == Expose) {
            drawLogin();
            continue;
        }
        if (event.type != KeyPress) continue;

        KeySym key = NoSymbol;
        char input[32] = {};
        XLookupString(&event.xkey, input, sizeof(input), &key, nullptr);

        if (key == XK_Escape) {
            std::strcpy(username, NIGOR_DEFAULT_USERNAME);
            wipePassword();
            editingPassword = false;
            statusMessage[0] = '\0';
        } else if (key == XK_Tab) {
            editingPassword = !editingPassword;
            statusMessage[0] = '\0';
        } else if (key == XK_Return) {
            if (!editingPassword) {
                editingPassword = true;
                statusMessage[0] = '\0';
            } else {
                authenticateAndRunSession();
                editingPassword = false;
            }
        } else if (key == XK_BackSpace) {
            char* target = editingPassword ? password : username;
            std::size_t length = std::strlen(target);
            if (length > 0) target[length - 1] = '\0';
            statusMessage[0] = '\0';
        } else if (input[0] >= 32 && input[0] < 127) {
            if (editingPassword) {
                const std::size_t length = std::strlen(password);
                if (length < sizeof(password) - 1) {
                    password[length] = input[0];
                    password[length + 1] = '\0';
                }
            } else if (validUsernameCharacter(
                           static_cast<unsigned char>(input[0]))) {
                const std::size_t length = std::strlen(username);
                if (length < sizeof(username) - 1) {
                    username[length] = input[0];
                    username[length + 1] = '\0';
                }
            }
            statusMessage[0] = '\0';
        }
        drawLogin();
    }
}

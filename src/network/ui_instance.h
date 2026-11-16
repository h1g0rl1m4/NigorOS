#pragma once
// NETWORK-004 (QODER) — instância única do painel de rede.
//
// Mesma disciplina do Mixer Flow-007 (`src/mixer/mixer_instance.h`, que NÃO é
// editado — decisão D-2 do Maestro): o lock do kernel é a autoridade, nenhum PID
// persistido é confiado e o ficheiro de lock nunca é unlinked.
//
// Porque é uma cópia com âmbito próprio e não uma reutilização: o escopo do mixer
// deriva dos *nomes* (`_NIGOR_MIXER_OWNER_<scope>`, directório `nigor-mixer/`,
// átomos `_NIGOR_MIXER_SHOW*`). Um painel de rede que usasse essa classe sem
// alterar o âmbito partilharia o lock com o mixer — abrir a rede "mostrava" o
// mixer e o painel de rede terminava silenciosamente. Os dois painéis têm de
// poder coexistir, ancorados a ícones diferentes. Aqui tudo é `_NIGOR_NETWORK_*`.

#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <poll.h>
#include <sys/file.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>

#include "../ui/mixer_anchor.h"

namespace nigor_net_instance {

class Instance {
    int lockFd = -1;
    Window mailbox = None;
    Atom show = None;
    Atom positionedShow = None;

    static constexpr const char* kSelectionBase = "_NIGOR_NETWORK_OWNER_";
    static constexpr const char* kShowName = "_NIGOR_NETWORK_SHOW";
    static constexpr const char* kAnchoredName = "_NIGOR_NETWORK_SHOW_ANCHORED_V1";
    static constexpr const char* kServerBase = "_NIGOR_NETWORK_SERVER_";
    static constexpr const char* kDirectory = "nigor-network";
    static constexpr const char* kTempFallback = "/tmp/nigor-network-";

    bool send(Display* d, Window owner, const mixer_anchor::Anchor* anchor) const {
        XEvent event{};
        event.xclient.type = ClientMessage;
        event.xclient.window = owner;
        event.xclient.message_type = anchor ? positionedShow : show;
        event.xclient.format = 32;
        if (anchor) mixer_anchor::encode(event.xclient, *anchor);
        return XSendEvent(d, owner, False, NoEventMask, &event) != 0;
    }

    static bool privateDirectory(int fd) {
        struct stat info {};
        return fd >= 0 && fstat(fd, &info) == 0 && S_ISDIR(info.st_mode) &&
               info.st_uid == geteuid() && (info.st_mode & 0777) == 0700;
    }

    // Serializa a criação do token neste servidor X, incluindo aliases de
    // DISPLAY. Nunca se segura o grab do servidor durante operações no sistema
    // de ficheiros nem enquanto se espera por seja o que for.
    static std::string serverToken(Display* d, Window root) {
        const std::string property = kServerBase + std::to_string(geteuid());
        const Atom atom = XInternAtom(d, property.c_str(), False);
        Atom type = None;
        int format = 0;
        unsigned long count = 0, after = 0;
        unsigned char* data = nullptr;
        XGrabServer(d);
        const int result = XGetWindowProperty(d, root, atom, 0, 4, False, AnyPropertyType,
                                              &type, &format, &count, &after, &data);
        unsigned char token[16] {};
        bool valid = result == Success;
        if (valid && type == None) {
            std::size_t got = 0;
            while (got < sizeof token) {
                const ssize_t read = getrandom(token + got, sizeof token - got, 0);
                if (read < 0 && errno == EINTR) continue;
                if (read <= 0) { valid = false; break; }
                got += static_cast<std::size_t>(read);
            }
            if (valid)
                XChangeProperty(d, root, atom, XA_STRING, 8, PropModeReplace, token,
                                static_cast<int>(sizeof token));
        } else {
            valid = valid && type == XA_STRING && format == 8 && count == sizeof token &&
                    after == 0 && data;
            if (valid)
                for (std::size_t i = 0; i < sizeof token; ++i) token[i] = data[i];
        }
        if (data) XFree(data);
        XUngrabServer(d);
        XFlush(d);
        if (!valid) return {};
        std::string text;
        const char* hex = "0123456789abcdef";
        for (unsigned char byte : token) { text += hex[byte >> 4]; text += hex[byte & 15]; }
        return text;
    }

    bool openLock(const std::string& name) {
        const char* runtime = std::getenv("XDG_RUNTIME_DIR");
        std::string base = runtime && *runtime ? runtime : kTempFallback + std::to_string(geteuid());
        if (base.empty() || base[0] != '/') return false;
        if ((!runtime || !*runtime) && mkdir(base.c_str(), 0700) != 0 && errno != EEXIST) return false;
        const int parent = open(base.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (!privateDirectory(parent)) { if (parent >= 0) close(parent); return false; }
        if (mkdirat(parent, kDirectory, 0700) != 0 && errno != EEXIST) { close(parent); return false; }
        const int directory = openat(parent, kDirectory, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        close(parent);
        if (!privateDirectory(directory)) { if (directory >= 0) close(directory); return false; }
        lockFd = openat(directory, name.c_str(), O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
        struct stat file {}, path {};
        const bool valid = lockFd >= 0 && fstat(lockFd, &file) == 0 &&
            fstatat(directory, name.c_str(), &path, AT_SYMLINK_NOFOLLOW) == 0 &&
            S_ISREG(file.st_mode) && file.st_uid == geteuid() && file.st_nlink == 1 &&
            (file.st_mode & 0777) == 0600 && file.st_dev == path.st_dev &&
            file.st_ino == path.st_ino;
        close(directory);
        return valid;
    }

public:
    enum class Result { Primary, Forwarded, Failed };

    Instance() = default;
    Instance(const Instance&) = delete;
    Instance& operator=(const Instance&) = delete;
    ~Instance() { if (lockFd >= 0) close(lockFd); }

    Result acquire(Display* d, const char* mode, const mixer_anchor::Anchor* anchor = nullptr) {
        if (anchor && !anchor->valid()) return Result::Failed;
        if (!mode || !*mode) mode = "live";
        const Window root = DefaultRootWindow(d);
        const std::string token = serverToken(d, root);
        if (token.empty()) return Result::Failed;
        const std::string scope = token + "-" + std::to_string(DefaultScreen(d)) + "-" + mode;
        if (!openLock(scope + ".lock")) return Result::Failed;

        const Atom selection = XInternAtom(d, (std::string(kSelectionBase) + scope).c_str(), False);
        show = XInternAtom(d, kShowName, False);
        positionedShow = XInternAtom(d, kAnchoredName, False);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        for (;;) {
            if (flock(lockFd, LOCK_EX | LOCK_NB) == 0) {
                // O mailbox publica-se ANTES das fontes e do desenho: pedidos que
                // cheguem durante a construção da UI ficam em fila, não perdidos.
                XGrabServer(d);
                const Window existing = XGetSelectionOwner(d, selection);
                if (existing != None) {
                    // O mesmo X server pode ser lançado com outro runtime dir
                    // válido; a posse da seleção impede roubar a UI de lá.
                    const bool sent = send(d, existing, anchor);
                    XUngrabServer(d);
                    XFlush(d);
                    return sent ? Result::Forwarded : Result::Failed;
                }
                mailbox = XCreateWindow(d, root, 0, 0, 1, 1, 0, 0, InputOnly, CopyFromParent,
                                        0, nullptr);
                XSetSelectionOwner(d, selection, mailbox, CurrentTime);
                const bool owns = XGetSelectionOwner(d, selection) == mailbox;
                XUngrabServer(d);
                XFlush(d);
                return owns ? Result::Primary : Result::Failed;
            }
            if (errno != EWOULDBLOCK && errno != EAGAIN) return Result::Failed;
            // Protects the owner lookup/send from its window disappearing in
            // between: a bounded, tiny X transaction, never a wait.
            XGrabServer(d);
            const Window owner = XGetSelectionOwner(d, selection);
            if (owner != None) {
                const bool sent = send(d, owner, anchor);
                XUngrabServer(d);
                XFlush(d);
                return sent ? Result::Forwarded : Result::Failed;
            }
            XUngrabServer(d);
            XFlush(d);
            if (std::chrono::steady_clock::now() >= deadline) return Result::Failed;
            // Só cobre a janela de arranque lock→mailbox. Não é um loop residente.
            poll(nullptr, 0, 100);
        }
    }

    bool activation(const XEvent& event, mixer_anchor::Anchor* anchor = nullptr) const {
        if (event.type != ClientMessage || event.xclient.window != mailbox ||
            event.xclient.format != 32) return false;
        if (event.xclient.message_type == show) {
            if (anchor) *anchor = mixer_anchor::Anchor {};
            return true;
        }
        if (event.xclient.message_type != positionedShow) return false;
        const mixer_anchor::Anchor decoded = mixer_anchor::decode(event.xclient);
        if (!decoded.valid()) return false;
        if (anchor) *anchor = decoded;
        return true;
    }

    // Deixa no WM a política normal de restauro/foco: sem override_redirect e
    // sem regras globais no gestor de janelas.
    static void activate(Display* d, Window window) {
        XMapRaised(d, window);
        XEvent event {};
        event.xclient.type = ClientMessage;
        event.xclient.window = window;
        event.xclient.message_type = XInternAtom(d, "_NET_ACTIVE_WINDOW", False);
        event.xclient.format = 32;
        event.xclient.data.l[0] = 2;  // pedido do utilizador (como a barra)
        event.xclient.data.l[1] = CurrentTime;
        XSendEvent(d, DefaultRootWindow(d), False,
                   SubstructureNotifyMask | SubstructureRedirectMask, &event);
        XFlush(d);
    }

    Window mailboxWindow() const { return mailbox; }
    Atom showAtom() const { return show; }
    Atom anchoredAtom() const { return positionedShow; }
};

}  // namespace nigor_net_instance

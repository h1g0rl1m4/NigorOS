// mpris.h — o que está a tocar (MPRIS, org.mpris.MediaPlayer2.*) para a Activity Bar.
//
// Um fio próprio com a sua ligação sd-bus ao barramento da sessão lê o leitor
// ativo uma vez por segundo e publica uma cópia; o fio da interface só lê essa
// cópia e pede comandos (play/pausa, seguinte, anterior). Um leitor pendurado
// nunca bloqueia a barra: cada chamada tem um limite de 300 ms e corre fora dela.
#pragma once

#include <systemd/sd-bus.h>
#include <turbojpeg.h>

#include "icon_image.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace nigor_mpris {

struct Player {
    std::string bus, status, title, artist;   // status: Playing, Paused, Stopped
    std::string art;                          // mpris:artUrl (só file:// é lido)
    bool operator==(const Player&) const = default;
};

// ---- puro (testado) ----
// O que está a tocar ganha; depois o que está em pausa; parado ou sem título não conta.
inline int pick(const std::vector<Player>& players) {
    int best = -1, bestRank = 0;
    for (int i = 0; i < (int)players.size(); ++i) {
        const Player& p = players[(size_t)i];
        const int rank = p.title.empty() ? 0 : p.status == "Playing" ? 2 : p.status == "Paused" ? 1 : 0;
        if (rank > bestRank) { best = i; bestRank = rank; }
    }
    return best;
}
inline std::string label(const Player& p) {
    return p.artist.empty() ? p.title : p.title + " · " + p.artist;
}
// file:///a%20b.jpg -> /a b.jpg; outro esquema -> "" (as capas http(s) vão por coverFile).
inline std::string artPath(const std::string& url) {
    if (url.rfind("file://", 0) != 0) return "";
    std::string out;
    for (size_t i = 7; i < url.size(); ++i) {
        if (url[i] == '%' && i + 2 < url.size() && nigor_icon::hexDigit(url[i + 1]) >= 0 && nigor_icon::hexDigit(url[i + 2]) >= 0) {
            out += (char)(nigor_icon::hexDigit(url[i + 1]) * 16 + nigor_icon::hexDigit(url[i + 2]));
            i += 2;
        } else out += url[i];
    }
    return out;
}
// Capa da internet (ex.: Spotify, i.scdn.co): só http(s), sem espaços nem aspas no endereço.
inline bool remoteArt(const std::string& url) {
    return (url.rfind("https://", 0) == 0 || url.rfind("http://", 0) == 0) && url.size() < 2048 &&
           url.find_first_of(" \t\n\"'\\") == std::string::npos;
}
// Ficheiro da cache para um endereço (FNV-1a de 64 bits: o mesmo endereço, o mesmo ficheiro).
inline std::string coverCacheName(const std::string& url) {
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : url) { h ^= c; h *= 1099511628211ull; }
    char buf[32];
    std::snprintf(buf, sizeof buf, "%016llx.img", (unsigned long long)h);
    return buf;
}
// Caminho local da capa: file:// direto; http(s) descarregado uma vez para ~/.cache/nigor/capas
// (curl sem shell, 6 s e 8 MB no máximo). Corre no fio do MPRIS, nunca no da barra.
inline std::string coverFile(const std::string& url) {
    if (!remoteArt(url)) return artPath(url);
    const char* xc = std::getenv("XDG_CACHE_HOME");
    const char* home = std::getenv("HOME");
    const std::string dir = (xc && *xc == '/' ? std::string(xc) : std::string(home ? home : "/tmp") + "/.cache") + "/nigor/capas";
    const std::string file = dir + "/" + coverCacheName(url);
    struct stat st{};
    if (stat(file.c_str(), &st) == 0 && st.st_size > 0) return file;
    mkdir((dir.substr(0, dir.size() - 6)).c_str(), 0755);
    mkdir(dir.c_str(), 0755);
    const std::string tmp = file + ".part";
    const pid_t pid = fork();
    if (pid == 0) {
        execlp("curl", "curl", "-fsSL", "--proto", "=http,https", "--max-time", "6", "--max-filesize", "8000000",
               "-o", tmp.c_str(), "--", url.c_str(), (char*)nullptr);
        _exit(127);
    }
    if (pid > 0) waitpid(pid, nullptr, 0);   // com SIGCHLD ignorado falha, mas o ficheiro diz se correu bem
    if (stat(tmp.c_str(), &st) == 0 && st.st_size > 0 && std::rename(tmp.c_str(), file.c_str()) == 0) return file;
    unlink(tmp.c_str());
    return "";
}
// Cantos arredondados por alfa (raio r), com meia-transição na borda.
inline void roundCorners(nigor_icon::Image& img, int r) {
    for (int y = 0; y < img.h; ++y)
        for (int x = 0; x < img.w; ++x) {
            const int cx = x < r ? r : x >= img.w - r ? img.w - r - 1 : x;
            const int cy = y < r ? r : y >= img.h - r ? img.h - r - 1 : y;
            const double d = std::hypot(x - cx, y - cy) - (r - 0.5);
            if (d <= 0) continue;
            uint32_t& p = img.px[(size_t)y * img.w + x];
            const double keep = std::max(0.0, 1.0 - d);
            p = ((uint32_t)((p >> 24) * keep) << 24) | (p & 0xffffffu);
        }
}
// Capa: PNG pelo descodificador da casa, JPEG pelo libjpeg-turbo; reduzida a box.
inline nigor_icon::Image loadCover(const std::string& path, int box) {
    nigor_icon::Image src;
    std::vector<unsigned char> data;
    if (path.empty() || !nigor_icon::readFile(path, data, 16u * 1024u * 1024u) || data.size() < 4) return {};
    if (data[0] == 0x89 && data[1] == 'P') {
        if (!nigor_icon::pngDecode(data, src)) return {};
    } else if (data[0] == 0xff && data[1] == 0xd8) {
        tjhandle tj = tjInitDecompress();
        int w = 0, h = 0, sub = 0, cs = 0;
        if (tj && tjDecompressHeader3(tj, data.data(), (unsigned long)data.size(), &w, &h, &sub, &cs) == 0 &&
            w > 0 && h > 0 && (size_t)w * h <= 40u * 1024u * 1024u) {
            std::vector<unsigned char> rgb((size_t)w * h * 3);
            if (tjDecompress2(tj, data.data(), (unsigned long)data.size(), rgb.data(), w, 0, h, TJPF_RGB, TJFLAG_FASTDCT) == 0) {
                src.w = w; src.h = h; src.px.resize((size_t)w * h);
                for (size_t i = 0; i < src.px.size(); ++i)
                    src.px[i] = 0xff000000u | (uint32_t)rgb[i * 3] << 16 | (uint32_t)rgb[i * 3 + 1] << 8 | rgb[i * 3 + 2];
            }
        }
        if (tj) tjDestroy(tj);
    }
    if (!src.ok()) return {};
    // Recorta ao quadrado central antes de reduzir: as capas não ficam com faixas.
    const int side = std::min(src.w, src.h), ox = (src.w - side) / 2, oy = (src.h - side) / 2;
    nigor_icon::Image sq;
    sq.w = sq.h = side;
    sq.px.resize((size_t)side * side);
    for (int y = 0; y < side; ++y)
        std::copy_n(&src.px[(size_t)(y + oy) * src.w + ox], side, &sq.px[(size_t)y * side]);
    nigor_icon::Image out = nigor_icon::fitToBox(sq, box);
    roundCorners(out, std::max(2, box / 5));
    return out;
}

// ---- sd-bus ----
constexpr const char* kPath = "/org/mpris/MediaPlayer2";
constexpr const char* kIface = "org.mpris.MediaPlayer2.Player";

inline bool readMetadata(sd_bus* bus, Player& p) {
    sd_bus_error err = SD_BUS_ERROR_NULL;
    sd_bus_message* m = nullptr;
    if (sd_bus_get_property(bus, p.bus.c_str(), kPath, kIface, "Metadata", &err, &m, "a{sv}") < 0) {
        sd_bus_error_free(&err);
        return false;
    }
    if (sd_bus_message_enter_container(m, 'a', "{sv}") > 0) {
        while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
            const char* key = nullptr;
            if (sd_bus_message_read(m, "s", &key) < 0) break;
            if (key && !std::strcmp(key, "xesam:title") && sd_bus_message_enter_container(m, 'v', "s") > 0) {
                const char* v = nullptr;
                if (sd_bus_message_read(m, "s", &v) >= 0 && v) p.title = v;
                sd_bus_message_exit_container(m);
            } else if (key && !std::strcmp(key, "mpris:artUrl") && sd_bus_message_enter_container(m, 'v', "s") > 0) {
                const char* v = nullptr;
                if (sd_bus_message_read(m, "s", &v) >= 0 && v) p.art = v;
                sd_bus_message_exit_container(m);
            } else if (key && !std::strcmp(key, "xesam:artist") && sd_bus_message_enter_container(m, 'v', "as") > 0) {
                char** list = nullptr;
                if (sd_bus_message_read_strv(m, &list) >= 0 && list) {
                    if (list[0]) p.artist = list[0];
                    for (char** s = list; *s; ++s) free(*s);
                    free(list);
                }
                sd_bus_message_exit_container(m);
            } else {
                sd_bus_message_skip(m, "v");
            }
            sd_bus_message_exit_container(m);
        }
        sd_bus_message_exit_container(m);
    }
    sd_bus_message_unref(m);
    return true;
}

inline std::vector<Player> list(sd_bus* bus) {
    std::vector<Player> out;
    sd_bus_error err = SD_BUS_ERROR_NULL;
    sd_bus_message* reply = nullptr;
    if (sd_bus_call_method(bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
                           "ListNames", &err, &reply, "") < 0) {
        sd_bus_error_free(&err);
        return out;
    }
    char** names = nullptr;
    if (sd_bus_message_read_strv(reply, &names) >= 0 && names) {
        for (char** n = names; *n; ++n) {
            if (!std::strncmp(*n, "org.mpris.MediaPlayer2.", 23)) {
                Player p;
                p.bus = *n;
                char* status = nullptr;
                if (sd_bus_get_property_string(bus, *n, kPath, kIface, "PlaybackStatus", &err, &status) >= 0 && status) {
                    p.status = status;
                    free(status);
                }
                sd_bus_error_free(&err);
                if (p.status == "Playing" || p.status == "Paused") readMetadata(bus, p);
                out.push_back(p);
            }
            free(*n);
        }
        free(names);
    }
    sd_bus_message_unref(reply);
    return out;
}

class Watcher {
public:
    void start() {
        if (worker_.joinable()) return;
        worker_ = std::thread([this] { run(); });
        worker_.detach();   // vive com o processo; a barra nunca o espera
    }
    // Leitor ativo (bus vazio = nada a tocar). Mudou desde a última chamada?
    bool take(Player& out, nigor_icon::Image* cover = nullptr) {
        std::lock_guard<std::mutex> lock(mutex_);
        out = current_;
        if (cover) *cover = cover_;
        return changed_.exchange(false);
    }
    void setCoverSize(int px) { coverBox_ = px; }
    void command(const char* method) {
        std::lock_guard<std::mutex> lock(mutex_);
        pending_ = method;
        wake_.notify_one();
    }

private:
    void run() {
        sd_bus* bus = nullptr;
        if (sd_bus_open_user(&bus) < 0) return;
        sd_bus_set_method_call_timeout(bus, 300000);   // µs
        for (;;) {
            std::string cmd, target;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                // shortcut: lê a cada segundo em vez de ouvir PropertiesChanged; chega para um
                // título e um botão. Ouvir os sinais se a medição mostrar custo real.
                wake_.wait_for(lock, std::chrono::seconds(1), [this] { return !pending_.empty(); });
                cmd.swap(pending_);
                target = current_.bus;
            }
            if (!cmd.empty() && !target.empty()) {
                sd_bus_error err = SD_BUS_ERROR_NULL;
                sd_bus_call_method(bus, target.c_str(), kPath, kIface, cmd.c_str(), &err, nullptr, "");
                sd_bus_error_free(&err);
            }
            const std::vector<Player> players = list(bus);
            const int i = pick(players);
            const Player next = i >= 0 ? players[(size_t)i] : Player{};
            // A capa descodifica-se aqui, fora da barra, e só quando o endereço muda.
            nigor_icon::Image cover;
            const bool newArt = next.art != current_.art;
            if (newArt) cover = loadCover(coverFile(next.art), coverBox_);
            std::lock_guard<std::mutex> lock(mutex_);
            if (newArt) cover_ = std::move(cover);
            if (!(next == current_)) { current_ = next; changed_ = true; }
        }
    }
    std::thread worker_;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::string pending_;
    Player current_;
    nigor_icon::Image cover_;
    std::atomic<int> coverBox_{32};
    std::atomic<bool> changed_{false};
};

}  // namespace nigor_mpris

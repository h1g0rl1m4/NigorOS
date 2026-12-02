// mpris.h — o que está a tocar (MPRIS, org.mpris.MediaPlayer2.*) para a Activity Bar.
//
// Um fio próprio com a sua ligação sd-bus ao barramento da sessão lê o leitor
// ativo uma vez por segundo e publica uma cópia; o fio da interface só lê essa
// cópia e pede comandos (play/pausa, seguinte, anterior). Um leitor pendurado
// nunca bloqueia a barra: cada chamada tem um limite de 300 ms e corre fora dela.
#pragma once

#include <systemd/sd-bus.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace nigor_mpris {

struct Player {
    std::string bus, status, title, artist;   // status: Playing, Paused, Stopped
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
    bool take(Player& out) {
        std::lock_guard<std::mutex> lock(mutex_);
        out = current_;
        return changed_.exchange(false);
    }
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
            std::lock_guard<std::mutex> lock(mutex_);
            if (!(next == current_)) { current_ = next; changed_ = true; }
        }
    }
    std::thread worker_;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::string pending_;
    Player current_;
    std::atomic<bool> changed_{false};
};

}  // namespace nigor_mpris

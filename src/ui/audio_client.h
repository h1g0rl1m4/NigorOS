// Single-threaded PulseAudio client (also PipeWire's Pulse compatibility).
// tick() never blocks. All state is confirmed by server introspection; writes
// are not optimistic. No autospawn, shell commands, hardware access or threads.
#pragma once
#include <pulse/pulseaudio.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>
#include <poll.h>

namespace nigor_audio {
struct Output {
    uint32_t id;
    std::string name, label;
    pa_cvolume volume;
    bool muted;
};
struct Stream {
    uint32_t id;
    std::string label;
    pa_cvolume volume;
    bool muted;
};
// The displayed slider uses the loudest channel, matching pa_cvolume_scale.
// This preserves balance and makes the confirmed slider equal its requested value.
inline double level(const pa_cvolume& v) {
    return pa_cvolume_valid(&v) ? double(pa_cvolume_max(&v)) / PA_VOLUME_NORM : 0;
}
// Scale the existing channel map rather than assuming stereo or destroying balance.
inline pa_cvolume scaled(pa_cvolume v, double value) {
    if (std::isfinite(value) && pa_cvolume_valid(&v))
        pa_cvolume_scale(&v, static_cast<pa_volume_t>(std::clamp(value, 0.0, 1.0) * PA_VOLUME_NORM));
    return v;
}
class Client {
    using Clock = std::chrono::steady_clock;
    pa_mainloop* loop_ = nullptr;
    pa_context* ctx_ = nullptr;
    Clock::time_point retry_{}, connecting_{}, queryStarted_{}, writeStarted_{};
    bool refresh_ = false, refreshing_ = false, valid_ = false, queryFailed_ = false;
    bool changed_ = true, pending_ = false, subscriptionFailed_ = false;
    int outstanding_ = 0;
    int externalFd_ = -1;
    std::vector<pollfd> pollfds_;
    std::string stagedDefault_;
    std::vector<Output> stagedOutputs_;
    std::vector<Stream> stagedStreams_;
    void changed() { changed_ = true; }
    static int combinedPoll(pollfd* fds, unsigned long count, int timeout, void* p) {
        auto& s = *static_cast<Client*>(p);
        s.pollfds_.clear();
        for (unsigned long i = 0; i < count; ++i) s.pollfds_.push_back(fds[i]);
        if (s.externalFd_ >= 0) s.pollfds_.push_back({s.externalFd_, POLLIN, 0});
        const int result = ::poll(s.pollfds_.data(), s.pollfds_.size(), timeout);
        for (unsigned long i = 0; i < count; ++i) fds[i].revents = s.pollfds_[i].revents;
        return result;
    }
    static void subscription(pa_context*, pa_subscription_event_type_t, uint32_t, void* p) {
        static_cast<Client*>(p)->refresh_ = true;
    }
    static void state(pa_context* c, void* p) {
        auto& self = *static_cast<Client*>(p);
        const auto s = pa_context_get_state(c);
        if (s == PA_CONTEXT_READY) {
            self.error.clear(); self.subscriptionFailed_ = false;
            pa_context_set_subscribe_callback(c, subscription, p);
            auto* op = pa_context_subscribe(c, static_cast<pa_subscription_mask_t>(
                PA_SUBSCRIPTION_MASK_SINK | PA_SUBSCRIPTION_MASK_SINK_INPUT |
                PA_SUBSCRIPTION_MASK_SERVER), subscribed, p);
            if (op) pa_operation_unref(op);
            else { self.error = "Falha na subscricao de audio"; self.subscriptionFailed_ = true; }
            self.refresh_ = true;
        } else if (s == PA_CONTEXT_FAILED || s == PA_CONTEXT_TERMINATED) {
            self.valid_ = false;
            self.outputs.clear(); self.streams.clear(); self.defaultName.clear();
            self.error = "Servico de audio indisponivel";
        }
        self.changed();
    }
    static void subscribed(pa_context*, int ok, void* p) {
        auto& s = *static_cast<Client*>(p);
        if (!ok) { s.error = "Falha na subscricao de audio"; s.subscriptionFailed_ = true; s.valid_ = false; s.changed(); }
    }
    static void written(pa_context*, int ok, void* p) {
        auto& s = *static_cast<Client*>(p);
        s.pending_ = false;
        s.error = ok ? "" : "Alteracao de audio recusada";
        s.refresh_ = true; s.changed();
    }
    void finished(bool ok) {
        queryFailed_ |= !ok;
        if (--outstanding_ != 0) return;
        refreshing_ = false;
        valid_ = !queryFailed_;
        if (valid_) {
            outputs.swap(stagedOutputs_); streams.swap(stagedStreams_);
            defaultName = stagedDefault_;
        } else error = "Falha ao consultar audio";
        changed();
    }
    static void server(pa_context*, const pa_server_info* info, void* p) {
        auto& s = *static_cast<Client*>(p);
        if (info) s.stagedDefault_ = info->default_sink_name ? info->default_sink_name : "";
        s.finished(info != nullptr);
    }
    static void sink(pa_context*, const pa_sink_info* i, int eol, void* p) {
        auto& s = *static_cast<Client*>(p);
        if (eol) { s.finished(eol > 0); return; }
        if (!i || !i->name || !pa_cvolume_valid(&i->volume) || s.stagedOutputs_.size() >= 256) {
            s.queryFailed_ = true; return;
        }
        s.stagedOutputs_.push_back({i->index, i->name, i->description ? i->description : i->name, i->volume, i->mute != 0});
    }
    static void stream(pa_context*, const pa_sink_input_info* i, int eol, void* p) {
        auto& s = *static_cast<Client*>(p);
        if (eol) { s.finished(eol > 0); return; }
        if (!i || !pa_cvolume_valid(&i->volume) || s.stagedStreams_.size() >= 512) {
            s.queryFailed_ = true; return;
        }
        s.stagedStreams_.push_back({i->index, i->name ? i->name : "Aplicacao", i->volume, i->mute != 0});
    }
    void query() {
        refresh_ = false; refreshing_ = true; queryFailed_ = false;
        queryStarted_ = Clock::now();
        stagedOutputs_.clear(); stagedStreams_.clear(); stagedDefault_.clear();
        outstanding_ = 3;
        auto* a = pa_context_get_server_info(ctx_, server, this);
        auto* b = pa_context_get_sink_info_list(ctx_, sink, this);
        auto* c = pa_context_get_sink_input_info_list(ctx_, stream, this);
        if (a) pa_operation_unref(a); else finished(false);
        if (b) pa_operation_unref(b); else finished(false);
        if (c) pa_operation_unref(c); else finished(false);
    }
    void release() {
        if (ctx_) {
            pa_context_set_state_callback(ctx_, nullptr, nullptr);
            pa_context_set_subscribe_callback(ctx_, nullptr, nullptr);
            pa_context_disconnect(ctx_); pa_context_unref(ctx_); ctx_ = nullptr;
        }
        refreshing_ = pending_ = valid_ = subscriptionFailed_ = false;
        outputs.clear(); streams.clear(); defaultName.clear();
    }
    bool operation(pa_operation* op) {
        if (!op) { error = "Nao foi possivel enviar a alteracao"; changed(); return false; }
        pa_operation_unref(op); pending_ = true; writeStarted_ = Clock::now(); changed(); return true;
    }
public:
    std::vector<Output> outputs;
    std::vector<Stream> streams;
    std::string defaultName, error;
    Client() : loop_(pa_mainloop_new()) {
        if (loop_) pa_mainloop_set_poll_func(loop_, combinedPoll, this);
    }
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;
    ~Client() { release(); if (loop_) pa_mainloop_free(loop_); }
    bool ready() const { return valid_ && ctx_ && pa_context_get_state(ctx_) == PA_CONTEXT_READY; }
    bool busy() const { return pending_ || refreshing_ || refresh_; }
    const Output* master() const {
        if (!ready()) return nullptr;
        for (const auto& o : outputs) if (o.name == defaultName) return &o;
        return nullptr;
    }
    bool takeChanged() { bool v = changed_; changed_ = false; return v; }
    // Wait for either X11 or audio I/O, preserving the caller's maximum timeout.
    // This avoids delaying each protocol round-trip by the bar's clock timer.
    void wait(int fd, int timeoutMs) {
        timeoutMs = std::clamp(timeoutMs, 0, 500);
        if (!loop_) { pollfd x{fd, POLLIN, 0}; ::poll(&x, 1, timeoutMs); return; }
        externalFd_ = fd;
        if (pa_mainloop_prepare(loop_, timeoutMs * 1000) >= 0 && pa_mainloop_poll(loop_) >= 0)
            pa_mainloop_dispatch(loop_);
        externalFd_ = -1;
    }
    void tick() {
        auto now = Clock::now();
        if (!loop_) { error = "Sem mainloop de audio"; return; }
        if (ctx_) {
            // Bounded nonblocking dispatch also serves callers ticking at 2 Hz.
            for (int i = 0; i < 8; ++i) {
                if (pa_mainloop_iterate(loop_, 0, nullptr) < 0) {
                    release(); retry_ = now + std::chrono::seconds(5); changed(); break;
                }
            }
        }
        if (ctx_) {
            auto s = pa_context_get_state(ctx_);
            if (subscriptionFailed_ || s == PA_CONTEXT_FAILED || s == PA_CONTEXT_TERMINATED ||
                (s != PA_CONTEXT_READY && now - connecting_ > std::chrono::seconds(3))) {
                release(); retry_ = now + std::chrono::seconds(5);
                error = "Servico de audio indisponivel"; changed();
            }
        }
        if (ctx_ && ((refreshing_ && now - queryStarted_ > std::chrono::seconds(3)) ||
                     (pending_ && now - writeStarted_ > std::chrono::seconds(3)))) {
            release(); retry_ = now + std::chrono::seconds(5);
            error = "Audio sem resposta; estado nao confirmado"; changed();
        }
        if (!ctx_ && now >= retry_) {
            ctx_ = pa_context_new(pa_mainloop_get_api(loop_), "NigorOS audio");
            connecting_ = now;
            if (ctx_) pa_context_set_state_callback(ctx_, state, this);
            if (!ctx_ || pa_context_connect(ctx_, nullptr, PA_CONTEXT_NOAUTOSPAWN, nullptr) < 0) {
                release(); retry_ = now + std::chrono::seconds(5);
                error = "Servico de audio indisponivel"; changed();
            }
        }
        if (ctx_ && pa_context_get_state(ctx_) == PA_CONTEXT_READY && refresh_ && !refreshing_ && !pending_) query();
    }
    bool setVolume(uint32_t id, bool isStream, double value) {
        if (!ready() || busy() || !std::isfinite(value)) return false;
        if (isStream) {
            for (const auto& s : streams) if (s.id == id) {
                auto v = scaled(s.volume, value);
                return operation(pa_context_set_sink_input_volume(ctx_, id, &v, written, this));
            }
        } else for (const auto& o : outputs) if (o.id == id) {
            auto v = scaled(o.volume, value);
            return operation(pa_context_set_sink_volume_by_index(ctx_, id, &v, written, this));
        }
        return false;
    }
    bool setMute(uint32_t id, bool isStream, bool muted) {
        if (!ready() || busy()) return false;
        if (isStream) {
            for (const auto& s : streams) if (s.id == id)
                return operation(pa_context_set_sink_input_mute(ctx_, id, muted, written, this));
        } else for (const auto& o : outputs) if (o.id == id)
            return operation(pa_context_set_sink_mute_by_index(ctx_, id, muted, written, this));
        return false;
    }
    bool selectOutput(const std::string& name) {
        if (!ready() || busy()) return false;
        for (const auto& o : outputs) if (o.name == name)
            return operation(pa_context_set_default_sink(ctx_, name.c_str(), written, this));
        return false;
    }
};
} // namespace nigor_audio

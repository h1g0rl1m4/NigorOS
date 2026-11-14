#include "net_client.h"
#include "nm_adapter.h"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <deque>
#include <map>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <sys/eventfd.h>
#include <unistd.h>

namespace nigor::network {
Millis monotonic_ms() { return g_get_monotonic_time() / 1000; }
const char* name(ErrorCode c) {
#define E(x) case ErrorCode::x: return #x
    switch (c) {
    E(NO_HARDWARE); E(RADIO_DISABLED); E(HARDWARE_BLOCKED); E(UNMANAGED_DEVICE);
    E(DAEMON_UNAVAILABLE); E(PERMISSION_DENIED); E(AUTHENTICATION_REQUIRED);
    E(SECRETS_REQUIRED); E(AUTH_FAILED); E(PROFILE_INVALID); E(NETWORK_NOT_FOUND);
    E(SCAN_FAILED); E(ASSOCIATION_FAILED); E(DHCP_FAILED); E(IP_CONFIG_FAILED); E(DNS_FAILED);
    E(NO_DEFAULT_ROUTE); E(CAPTIVE_PORTAL); E(CONNECTIVITY_LIMITED); E(TIMEOUT);
    E(BUSY); E(CANCELLED); E(INTERNAL);
    }
#undef E
    return "INTERNAL";
}
Error make_error(ErrorCode c, std::string stage, std::string detail) {
    const char* message = "Erro interno de rede.";
    switch (c) {
    case ErrorCode::NO_HARDWARE: message = "Sem hardware Wi-Fi."; break;
    case ErrorCode::RADIO_DISABLED: message = "O Wi-Fi está desligado."; break;
    case ErrorCode::HARDWARE_BLOCKED: message = "Rádio bloqueado pelo hardware."; break;
    case ErrorCode::UNMANAGED_DEVICE: message = "Dispositivo não gerido pelo NetworkManager."; break;
    case ErrorCode::DAEMON_UNAVAILABLE: message = "NetworkManager indisponível."; break;
    case ErrorCode::PERMISSION_DENIED: message = "Sem permissão para esta operação."; break;
    case ErrorCode::AUTHENTICATION_REQUIRED: message = "É necessária autorização."; break;
    case ErrorCode::SECRETS_REQUIRED: message = "São necessárias credenciais."; break;
    case ErrorCode::AUTH_FAILED: message = "A autenticação da rede falhou."; break;
    case ErrorCode::PROFILE_INVALID: message = "Perfil ou parâmetros de rede inválidos."; break;
    case ErrorCode::NETWORK_NOT_FOUND: message = "Rede ou dispositivo não encontrado."; break;
    case ErrorCode::SCAN_FAILED: message = "A procura de redes falhou."; break;
    case ErrorCode::ASSOCIATION_FAILED: message = "Não foi possível associar à rede."; break;
    case ErrorCode::DHCP_FAILED: message = "Não foi possível obter configuração IP."; break;
    case ErrorCode::IP_CONFIG_FAILED: message = "A configuração IP falhou."; break;
    case ErrorCode::DNS_FAILED: message = "A resolução DNS falhou."; break;
    case ErrorCode::NO_DEFAULT_ROUTE: message = "Sem rota de saída."; break;
    case ErrorCode::CAPTIVE_PORTAL: message = "A rede requer início de sessão."; break;
    case ErrorCode::CONNECTIVITY_LIMITED: message = "Ligação com acesso limitado."; break;
    case ErrorCode::TIMEOUT: message = "A operação excedeu o tempo limite."; break;
    case ErrorCode::BUSY: message = "Já existe uma operação em curso."; break;
    case ErrorCode::CANCELLED: message = "Pedido cancelado."; break;
    case ErrorCode::INTERNAL: break;
    }
    return {c, message, std::move(stage), std::move(detail),
            c != ErrorCode::PROFILE_INVALID && c != ErrorCode::PERMISSION_DENIED};
}
bool terminal(const Operation& o) { return o.state == "CONFIRMED" || o.state == "FAILED"; }
std::string principal_connectivity(const Snapshot& s) {
    const auto it = std::find_if(s.devices.begin(), s.devices.end(), [&](const Device& d) {
        return d.id == s.active.device_id && d.default4;
    });
    return it != s.devices.end() ? s.connectivity.ipv4 : s.connectivity.nm;
}
std::string ui_state(const Snapshot& s, Millis now, Millis freshness) {
    if (s.stale || !s.backend.ready || !s.backend.daemon_running ||
        now < s.observed_ms || now - s.observed_ms > freshness) return "CONFIRMING";
    for (auto it = s.operations.rbegin(); it != s.operations.rend(); ++it) {
        if (!terminal(*it) && it->kind == "connect")
            return it->stage == "secrets" || it->stage == "authorization" ?
                   "AUTHENTICATING" : "CONNECTING";
    }
    const auto device = std::find_if(s.devices.begin(), s.devices.end(), [&](const Device& d) {
        return d.id == s.active.device_id && d.state == "activated";
    });
    if (device != s.devices.end()) {
        if (!s.connectivity.checked_ms || now < s.connectivity.checked_ms ||
            now - s.connectivity.checked_ms > freshness) return "CONFIRMING";
        const auto c = principal_connectivity(s);
        if (c == "full") return "CONNECTED";
        // NETWORK-008 B02: LIMITED exige prova de `limited`/`portal`. `none` é a
        // ausência de Internet comprovada, não conectividade limitada — é LINKED,
        // o mesmo que a vista publica (ui_view.h), para a barra e o painel não
        // dizerem coisas diferentes sobre o mesmo snapshot.
        if (c == "limited" || c == "portal") return "LIMITED";
        if (c == "none") return "LINKED";
        // B-01: `unknown` é a resposta normal do NetworkManager quando a verificação de
        // conectividade está desligada (ou ainda não correu). O dispositivo está
        // `activated` e a evidência é datada e fresca: existe ligação local, não existe
        // prova de Internet. Isso é LINKED. CONNECTED continua a exigir `full`.
        if (c == "unknown") return "LINKED";
        return "CONFIRMING";
    }
    if (!s.operations.empty() && s.operations.back().state == "FAILED" &&
        (!s.operations.back().error || s.operations.back().error->code != ErrorCode::CANCELLED))
        return "FAILED";
    if (s.wifi.scan.state == "running") return "SCANNING";
    return "DISCONNECTED";
}
SecretBuffer::SecretBuffer(std::vector<std::uint8_t> b) : bytes_(std::move(b)) {}
SecretBuffer::SecretBuffer(std::size_t size) : bytes_(size, 0) {}
void SecretBuffer::assign(const std::uint8_t* data, std::size_t size) {
    SecretBuffer next(size); // allocate while old storage is still alive
    if (size) std::copy_n(data, size, next.bytes_.begin());
    *this = std::move(next); // wipes the old bytes before releasing storage
}
void SecretBuffer::assign(const std::string& value) {
    assign(reinterpret_cast<const std::uint8_t*>(value.data()), value.size());
}
SecretBuffer SecretBuffer::terminated() const {
    SecretBuffer result(bytes_.size() + 1);
    std::copy(bytes_.begin(), bytes_.end(), result.bytes_.begin());
    return result;
}
SecretBuffer::SecretBuffer(SecretBuffer&& b) noexcept : bytes_(std::move(b.bytes_)) {}
SecretBuffer& SecretBuffer::operator=(SecretBuffer&& b) noexcept {
    if (this != &b) { clear(); bytes_ = std::move(b.bytes_); } return *this;
}
void SecretBuffer::clear() noexcept {
    volatile std::uint8_t* p = bytes_.data();
    for (std::size_t i = 0; i < bytes_.size(); ++i) p[i] = 0;
    bytes_.clear();
}
SecretBuffer::~SecretBuffer() { clear(); }

namespace {
// No free-form daemon message is serialized: detail contains domain/code/reason only.
std::string quote(const std::string& s) {
    gchar* valid = g_utf8_make_valid(s.data(), static_cast<gssize>(s.size()));
    std::ostringstream out; out << '"';
    for (const unsigned char c : std::string(valid)) {
        if (c == '"' || c == '\\') out << '\\' << c;
        else if (c < 32) {
            static constexpr char hex[] = "0123456789abcdef";
            out << "\\u00" << hex[c >> 4] << hex[c & 15];
        } else out << c;
    }
    g_free(valid); out << '"'; return out.str();
}
std::string boolean(bool b) { return b ? "true" : "false"; }
std::string error_json(const std::optional<Error>& e) {
    if (!e) return "null";
    return "{\"code\":" + quote(name(e->code)) + ",\"message\":" + quote(e->message) +
        ",\"retryable\":" + boolean(e->retryable) + ",\"stage\":" + quote(e->stage) +
        ",\"detail\":" + (e->detail.empty() ? "null" : quote(e->detail)) + "}";
}
std::string strings(const std::vector<std::string>& a) {
    std::string r = "["; for (const auto& x : a) { if (r.size() > 1) r += ','; r += quote(x); }
    return r + "]";
}
const Device* device_by_id(const Snapshot& s, const std::string& id) {
    for (const auto& d : s.devices) if (d.id == id) return &d;
    return nullptr;
}
}
std::string to_json(const Snapshot& s) {
    std::ostringstream o;
    o << "{\"schema\":" << s.schema << ",\"generation\":" << s.generation
      << ",\"seq\":" << s.seq << ",\"observed_ms\":" << s.observed_ms
      << ",\"stale\":" << boolean(s.stale)
      << ",\"backend\":{\"ready\":" << boolean(s.backend.ready)
      << ",\"daemon_running\":" << boolean(s.backend.daemon_running)
      << ",\"version\":" << quote(s.backend.version) << ",\"bus_owner\":" << quote(s.backend.bus_owner)
      << ",\"last_error\":" << error_json(s.backend.last_error)
      << ",\"observed_ms\":" << s.backend.observed_ms << "}"
      << ",\"permissions\":{\"can_scan\":" << quote(s.permissions.can_scan)
      << ",\"can_toggle_wifi\":" << quote(s.permissions.can_toggle_wifi)
      << ",\"can_activate\":" << quote(s.permissions.can_activate)
      << ",\"can_modify_profile\":" << quote(s.permissions.can_modify_profile)
      << ",\"can_modify_system\":" << quote(s.permissions.can_modify_system)
      << ",\"observed_ms\":" << s.permissions.observed_ms << "}"
      << ",\"radio\":{\"wifi_device_count\":" << s.radio.wifi_device_count
      << ",\"wifi_present\":" << boolean(s.radio.wifi_present)
      << ",\"software_enabled\":" << boolean(s.radio.software_enabled)
      << ",\"hardware_enabled\":" << quote(s.radio.hardware_enabled)
      << ",\"blocked\":" << quote(s.radio.blocked)
      << ",\"rfkill_soft\":" << boolean(s.radio.rfkill_soft)
      << ",\"rfkill_hard\":" << boolean(s.radio.rfkill_hard)
      << ",\"observed_ms\":" << s.radio.observed_ms << "},\"devices\":[";
    bool first = true;
    for (const auto& d : s.devices) {
        if (!first) o << ',';
        first = false;
        o << "{\"id\":" << quote(d.id) << ",\"ifname\":" << quote(d.ifname)
          << ",\"kind\":" << quote(d.kind) << ",\"managed\":" << boolean(d.managed)
          << ",\"carrier\":" << boolean(d.carrier) << ",\"state\":" << quote(d.state)
          << ",\"state_reason\":" << d.state_reason
          << ",\"active_connection_id\":" << quote(d.active_connection_id)
          << ",\"ip4\":" << strings(d.ip4) << ",\"ip6\":" << strings(d.ip6)
          << ",\"gateway4\":" << quote(d.gateway4) << ",\"default4\":" << boolean(d.default4)
          << ",\"metric\":" << (d.metric ? std::to_string(*d.metric) : "null")
          << ",\"observed_ms\":" << d.observed_ms << '}';
    }
    o << "],\"wifi\":{\"observed_ms\":" << s.wifi.observed_ms
      << ",\"scan\":{\"op_id\":" << (s.wifi.scan.op_id ? quote(*s.wifi.scan.op_id) : "null")
      << ",\"state\":" << quote(s.wifi.scan.state) << ",\"last_scan_ms\":"
      << (s.wifi.scan.last_scan_ms ? std::to_string(*s.wifi.scan.last_scan_ms) : "null")
      << ",\"observed_ms\":" << s.wifi.scan.observed_ms << "},\"networks\":[";
    first = true;
    for (const auto& n : s.wifi.networks) {
        if (!first) o << ',';
        first = false;
        o << "{\"device_id\":" << quote(n.device_id) << ",\"ap_path\":" << quote(n.ap_path)
          << ",\"bssid\":" << quote(n.bssid) << ",\"ssid_bytes\":[";
        for (std::size_t i = 0; i < n.ssid_bytes.size(); ++i) {
            if (i) o << ',';
            o << static_cast<unsigned>(n.ssid_bytes[i]);
        }
        o << "],\"display_name\":" << quote(n.display_name) << ",\"signal\":"
          << (n.signal ? std::to_string(*n.signal) : "null")          << ",\"security\":" << quote(n.security)
          << ",\"active\":" << boolean(n.active) << ",\"known\":" << boolean(n.known)
          << ",\"frequency_mhz\":" << n.frequency_mhz << ",\"band\":" << quote(n.band)
          << ",\"observed_ms\":" << n.observed_ms << '}';
    }
    o << "],\"known\":[",
    first = true;
    for (const auto& k : s.wifi.known) {
        if (!first) o << ',';
        first = false;
        o << "{\"profile_path\":" << quote(k.profile_path) << ",\"uuid\":" << quote(k.uuid)
          << ",\"ssid_bytes\":[";
        for (std::size_t i = 0; i < k.ssid_bytes.size(); ++i) {
            if (i) o << ',';
            o << static_cast<unsigned>(k.ssid_bytes[i]);
        }
        o << "],\"display_name\":" << quote(k.ssid_display) << ",\"security\":" << quote(k.security)
          << ",\"autoconnect\":" << boolean(k.autoconnect)
          << ",\"last_used_ms\":" << k.last_used_ms
          << ",\"scope\":" << quote(k.scope) << ",\"profile_saved\":" << boolean(k.profile_saved) << '}';
    }
    o << "]},\"active\":{\"connection_id\":" << quote(s.active.connection_id)
      << ",\"uuid\":" << quote(s.active.uuid) << ",\"type\":" << quote(s.active.type)
      << ",\"device_id\":" << quote(s.active.device_id) << ",\"primary\":" << boolean(s.active.primary)
      << ",\"default4\":" << boolean(s.active.default4) << ",\"default6\":" << boolean(s.active.default6)
      << ",\"observed_ms\":" << s.active.observed_ms << "},\"connectivity\":{\"nm\":"
      << quote(s.connectivity.nm) << ",\"ipv4\":" << quote(s.connectivity.ipv4)
      << ",\"ipv6\":" << quote(s.connectivity.ipv6) << ",\"source\":" << quote(s.connectivity.source)
      << ",\"checked_ms\":" << s.connectivity.checked_ms
      << ",\"observed_ms\":" << s.connectivity.observed_ms << "},\"operations\":[";
    first = true;
    for (const auto& op : s.operations) {
        if (!first) o << ',';
        first = false;
        o << "{\"op_id\":" << quote(op.op_id) << ",\"kind\":" << quote(op.kind)
          << ",\"target\":" << quote(op.target) << ",\"device_id\":" << quote(op.device_id)
          << ",\"ssid\":" << quote(op.ssid)
          << ",\"stage\":" << quote(op.stage) << ",\"state\":" << quote(op.state)
          << ",\"started_ms\":" << op.started_ms << ",\"deadline_ms\":" << op.deadline_ms
          << ",\"profile_saved\":" << boolean(op.profile_saved)
          << ",\"error\":" << error_json(op.error) << '}';
    }
    o << "],\"errors\":{\"last\":" << error_json(s.errors.last) << "}}";
    return o.str();
}

struct Client::Impl : std::enable_shared_from_this<Client::Impl> {
    Options options;
    std::unique_ptr<detail::Adapter> adapter;
    GMainContext* context = g_main_context_new();
    GMainLoop* loop = g_main_loop_new(context, FALSE);
    GSource* timer = nullptr;
    std::thread worker;
    int fd = -1;
    Snapshot state;
    SnapshotPtr visible = std::make_shared<const Snapshot>();
    std::mutex queue_mutex;
    std::deque<SnapshotPtr> queue;
    std::vector<Event> queued_events, events;
    std::vector<SecretRequest> secret_requests;
    std::vector<std::string> secret_cancellations;
    std::shared_ptr<SecretProvider> provider;
    std::atomic<std::uint64_t> next_id{0};
    std::string owner;
    bool seen_owner = false, stopping = false;
    struct Pending {
        detail::Command command;
        bool accepted = false, checking = false, target_seen = false;
        std::string active_path;
        Millis activated_ms = 0, next_check_ms = 0, scan_before = -1;
    };
    std::map<std::string, Pending> pending;
    std::map<std::string, Millis> last_scan_request;
    Impl(Options o, std::unique_ptr<detail::Adapter> a) : options(o), adapter(std::move(a)) {
        fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
        if (fd < 0) throw std::runtime_error("eventfd unavailable");
    }
    ~Impl() { close(fd); g_main_loop_unref(loop); g_main_context_unref(context); }
    void post(std::function<void()> f) {
        auto* task = new std::function<void()>(std::move(f));
        GSource* source = g_idle_source_new();
        g_source_set_callback(source, [](gpointer p) -> gboolean {
            (*static_cast<std::function<void()>*>(p))(); return G_SOURCE_REMOVE;
        }, task, [](gpointer p) { delete static_cast<std::function<void()>*>(p); });
        g_source_attach(source, context); g_source_unref(source);
    }
    void start() {
        auto self = shared_from_this();
        worker = std::thread([self] {
            g_main_context_push_thread_default(self->context);
            std::weak_ptr<Impl> weak = self;
            self->adapter->start(self->context, self->options.allow_operations, [weak](Snapshot s) {
                if (auto p = weak.lock()) if (!p->stopping) p->observe(std::move(s));
            }, [weak](detail::Result r) {
                if (auto p = weak.lock()) if (!p->stopping) p->complete(std::move(r));
            });
            self->timer = g_timeout_source_new(100);
            g_source_set_callback(self->timer, [](gpointer p) -> gboolean {
                static_cast<Impl*>(p)->timeouts(); return G_SOURCE_CONTINUE;
            }, self.get(), nullptr);
            g_source_attach(self->timer, self->context);
            g_main_loop_run(self->loop);
            g_source_destroy(self->timer); g_source_unref(self->timer);
            g_main_context_pop_thread_default(self->context);
        });
    }
    void stop() {
        post([self = shared_from_this()] {
            self->stopping = true;
            for (const auto& entry : self->pending) self->adapter->cancel(entry.second.command.token);
            self->adapter->stop([self] { g_main_loop_quit(self->loop); });
        });
        if (worker.joinable()) worker.join();
        // Consumer thread: providers may own a pending SecretBuffer for any request.
        if (provider) {
            for (const auto& op : state.operations) {
                try { provider->cancel(op.op_id); } catch (...) {}
            }
        }
        provider.reset();
        secret_requests.clear(); secret_cancellations.clear();
    }
    Operation* find_op(const std::string& id) {
        for (auto& op : state.operations) if (op.op_id == id) return &op;
        return nullptr;
    }
    void wake_locked() {
        std::uint64_t one = 1;
        ssize_t result;
        do { result = write(fd, &one, sizeof one); } while (result < 0 && errno == EINTR);
    }
    void publish(const std::string& type = "SnapshotChanged", const Operation* op = nullptr) {
        ++state.seq;
        auto snap = std::make_shared<const Snapshot>(state);
        Event event{type, op ? op->op_id : "", op ? op->stage : "", op ? op->state : "",
                    state.generation, state.seq};
        std::lock_guard<std::mutex> guard(queue_mutex);
        if (queue.size() == 64) queue.pop_front();
        queue.push_back(std::move(snap));
        if (queued_events.size() == 256) queued_events.erase(queued_events.begin());
        queued_events.push_back(std::move(event)); wake_locked();
    }
    void finish(std::string id, std::optional<Error> error = {}) {
        auto* op = find_op(id);
        if (!op || terminal(*op)) return;
        op->state = error ? "FAILED" : "CONFIRMED";
        op->error = error;
        if (error) state.errors.last = error;
        if (op->kind == "scan") state.wifi.scan.state = error ? "failed" : "completed";
        const auto it = pending.find(id);
        if (it != pending.end()) { adapter->cancel(it->second.command.token); pending.erase(it); }
        {
            std::lock_guard<std::mutex> guard(queue_mutex);
            secret_cancellations.push_back(id);
        }
        publish(error ? (error->code == ErrorCode::CANCELLED ? "OperationCancelled" : "OperationFailed") :
                "OperationSucceeded", op);
    }
    void stage(const std::string& id, const std::string& value) {
        auto* op = find_op(id);
        if (!op || terminal(*op) || (op->stage == value && op->state == "IN_PROGRESS")) return;
        op->stage = value; op->state = "IN_PROGRESS"; publish("OperationProgress", op);
    }
    void observe(Snapshot observed) {
        if (!seen_owner || owner != observed.backend.bus_owner ||
            state.backend.daemon_running != observed.backend.daemon_running) {
            seen_owner = true; owner = observed.backend.bus_owner;
            ++state.generation;
            std::vector<std::string> ids;
            for (const auto& item : pending) ids.push_back(item.first);
            for (const auto& id : ids) finish(id, make_error(ErrorCode::DAEMON_UNAVAILABLE, "requested"));
            state.backend = observed.backend; state.backend.ready = false;
            state.permissions = {}; state.radio = {}; state.devices.clear(); state.wifi = {};
            state.active = {}; state.connectivity = {}; state.stale = true;
            last_scan_request.clear();
            state.observed_ms = observed.observed_ms;
            publish("BackendUnavailable"); // generation barrier: never reuse old connectivity.
        }
        observed.generation = state.generation; observed.seq = state.seq;
        observed.operations = std::move(state.operations);
        observed.errors = state.errors;
        if (!observed.radio.wifi_present) {
            observed.wifi.networks.clear(); observed.wifi.scan = {};
            observed.wifi.scan.observed_ms = observed.observed_ms;
        } else {
            const auto last = observed.wifi.scan.last_scan_ms;
            observed.wifi.scan = state.wifi.scan;
            observed.wifi.scan.last_scan_ms = last;
            observed.wifi.scan.observed_ms = observed.observed_ms;
            if (observed.wifi.scan.state == "unavailable") observed.wifi.scan.state = "idle";
        }
        state = std::move(observed);
        reconcile(); publish(state.stale ? "BackendUnavailable" : "SnapshotChanged");
    }
    void reconcile() {
        std::vector<std::string> ids;
        for (const auto& entry : pending) ids.push_back(entry.first);
        for (const auto& id : ids) {
            auto it = pending.find(id);
            if (it == pending.end()) continue;
            auto& p = it->second;
            auto* op = find_op(id);
            if (!op) continue;
            const auto* d = device_by_id(state, op->device_id);
            if (op->kind != "set_wifi_enabled" && op->kind != "forget" && !d) {
                finish(id, make_error(ErrorCode::NO_HARDWARE, op->stage)); continue;
            }
            if (op->kind == "connect") {
                if (!p.accepted || !d) continue;
                if (d->active_connection_path == p.active_path) p.target_seen = true;
                if (p.target_seen && d->state == "failed") {
                    finish(id, detail::from_nm_reason(static_cast<unsigned>(d->state_reason), op->stage)); continue;
                }
                if (d->active_connection_path != p.active_path) continue;
                if (d->state == "need-auth") stage(id, "secrets");
                else if (d->state == "prepare" || d->state == "config") stage(id, "associating");
                else if (d->state == "ip-config" || d->state == "ip-check" || d->state == "secondaries")
                    stage(id, "ip-config");
                else if (d->state == "activated") {
                    if (!p.activated_ms) { p.activated_ms = monotonic_ms(); stage(id, "activated"); }
                    if (!p.checking && monotonic_ms() >= p.next_check_ms) {
                        p.checking = true; stage(id, "connectivity");
                        adapter->check_connectivity(p.command.token);
                    }
                } else if (d->state == "disconnected" || d->state == "unavailable") {
                    finish(id, detail::from_nm_reason(static_cast<unsigned>(d->state_reason), op->stage));
                }
            } else if (op->kind == "forget" && p.accepted) {
                const bool exists = std::any_of(state.wifi.known.begin(), state.wifi.known.end(),
                    [&](const KnownNetwork& k) { return k.profile_path == p.command.profile_path; });
                if (!state.stale && state.backend.ready && !exists) finish(id);
            } else if (op->kind == "disconnect" && p.accepted && d &&
                       d->active_connection_path.empty() && d->state != "activated") {
                finish(id);
            } else if (op->kind == "set_wifi_enabled" && p.accepted &&
                       state.radio.software_enabled == p.command.enabled) {
                finish(id);
            }
        }
    }
    void complete(detail::Result result) {
        auto it = pending.find(result.token.op_id);
        if (it == pending.end() || !(it->second.command.token == result.token) ||
            result.token.generation != state.generation) return;
        const auto id = result.token.op_id;
        if (result.error) { finish(id, result.error); return; }
        if (result.scan_completed) { finish(id); return; }
        if (result.connectivity_checked) {
            const auto* d = device_by_id(state, it->second.command.device_id);
            const bool targeted = !result.checked_device.empty();
            const auto c = targeted ? result.connectivity : principal_connectivity(state);
            const auto checked = targeted ? result.checked_ms : state.connectivity.checked_ms;
            const bool right_device = targeted ? result.checked_device == it->second.command.device_id :
                state.active.device_id == it->second.command.device_id;
            // B-01: `unknown` não é falha. Com a verificação de conectividade do NM
            // desligada a resposta é sempre `unknown`; exigi-la diferente fazia toda a
            // activação acabar em TIMEOUT com a ligação boa. O que confirma a operação é
            // a activação observada (dispositivo `activated`, caminho activo, evidência
            // datada e fresca); `unknown` deixa a UI em LINKED — CONNECTED exige `full`.
            if (d && right_device && d->state == "activated" && d->active_connection_path == it->second.active_path &&
                !state.stale && state.backend.ready && checked >= it->second.activated_ms &&
                checked <= monotonic_ms() && monotonic_ms() - checked <= options.freshness_ms) {
                if (c != "full" && c != "unknown") state.errors.last = make_error(
                    c == "portal" ? ErrorCode::CAPTIVE_PORTAL : ErrorCode::CONNECTIVITY_LIMITED, "connectivity");
                finish(id); // activation confirmed; UI stays LINKED when connectivity is unknown.
            }
            else {
                it->second.checking = false;
                it->second.next_check_ms = monotonic_ms() + 5000;
            }
            // Unknown/wrong-device evidence cannot confirm; retry bounded by the deadline.
            return;
        }
        it->second.accepted = true;
        it->second.active_path = std::move(result.active_path);
        if (auto* op = find_op(id)) op->profile_saved = result.profile_saved;
        reconcile(); publish();
    }
    std::optional<Error> validate(detail::Command& cmd) {
        const auto fail = [](ErrorCode c) { return std::optional<Error>(make_error(c, "requested")); };
        if (!state.backend.ready || !state.backend.daemon_running || state.stale) return fail(ErrorCode::DAEMON_UNAVAILABLE);
        if (!options.allow_operations) return fail(ErrorCode::PERMISSION_DENIED);
        // Forget works without any radio: it edits NM profiles, not the device.
        const bool wifi_op = cmd.kind != "disconnect" && cmd.kind != "forget";
        if (wifi_op && !state.radio.wifi_present) return fail(ErrorCode::NO_HARDWARE);
        const auto* d = device_by_id(state, cmd.device_id);
        // `forget` edita o perfil no NM: não tem (nem precisa de) dispositivo.
        if (cmd.kind != "set_wifi_enabled" && cmd.kind != "forget") {
            if (!d) return fail(ErrorCode::NETWORK_NOT_FOUND);
            if (!d->managed) return fail(ErrorCode::UNMANAGED_DEVICE);
            if (wifi_op && d->kind != "wifi") return fail(ErrorCode::NO_HARDWARE);
        }
        if (wifi_op && state.radio.blocked == "true") return fail(ErrorCode::HARDWARE_BLOCKED);
        if ((cmd.kind == "connect" || cmd.kind == "scan") && !state.radio.software_enabled)
            return fail(ErrorCode::RADIO_DISABLED);
        const auto permission = cmd.kind == "forget" ? std::string("yes") :
            cmd.kind == "scan" ? state.permissions.can_scan :
            cmd.kind == "set_wifi_enabled" ? state.permissions.can_toggle_wifi : state.permissions.can_activate;
        if (permission == "no") return fail(ErrorCode::PERMISSION_DENIED);
        if (permission == "unknown") return fail(ErrorCode::AUTHENTICATION_REQUIRED);
        for (const auto& entry : pending) {
            const auto& other = entry.second.command;
            const auto* other_d = device_by_id(state, other.device_id);
            if ((!cmd.device_id.empty() && cmd.device_id == other.device_id) ||
                (!cmd.profile_path.empty() && cmd.profile_path == other.profile_path) ||
                (cmd.kind == "set_wifi_enabled" && other_d && other_d->kind == "wifi") ||
                (other.kind == "set_wifi_enabled" && d && d->kind == "wifi")) return fail(ErrorCode::BUSY);
        }
        if (cmd.kind == "scan") {
            const auto it = last_scan_request.find(cmd.device_id);
            if (it != last_scan_request.end() && monotonic_ms() - it->second < options.scan_interval_ms)
                return fail(ErrorCode::BUSY);
        }
        if (cmd.kind == "forget") {
            if (cmd.profile_path.empty()) return fail(ErrorCode::PROFILE_INVALID);
            const auto found = std::find_if(state.wifi.known.begin(), state.wifi.known.end(),
                [&](const KnownNetwork& k) { return k.profile_path == cmd.profile_path; });
            if (found == state.wifi.known.end()) return fail(ErrorCode::NETWORK_NOT_FOUND);
            if (found->scope == "foreign") return fail(ErrorCode::PERMISSION_DENIED);
            const auto& modify = found->scope == "own" ? state.permissions.can_modify_profile :
                                                          state.permissions.can_modify_system;
            if (modify == "no") return fail(ErrorCode::PERMISSION_DENIED);
            if (modify == "unknown") return fail(ErrorCode::AUTHENTICATION_REQUIRED);
            return {}; // auth goes to NM/polkit; callback alone cannot confirm removal
        }
        if (cmd.kind == "connect") {
            if (auto error = detail::validate_target(state, cmd.target, cmd.security)) return error;
            const auto found = std::find_if(state.wifi.known.begin(), state.wifi.known.end(),
                [&](const KnownNetwork& k) {
                    return k.security == cmd.security && k.ssid_bytes == cmd.target.ssid_bytes &&
                           k.scope != "foreign";
                });
            cmd.known_profile = found != state.wifi.known.end();
            if (cmd.known_profile) {
                cmd.profile_path = found->profile_path;
                for (const auto& entry : pending)
                    if (entry.second.command.profile_path == cmd.profile_path)
                        return fail(ErrorCode::BUSY);
                cmd.can_save_profile = found->profile_saved;
                // Existing profiles without a replacement secret need NETWORK_CONTROL only.
                if (!cmd.target.secret_supplied) return {};
                const auto& modify = found->scope == "own" ? state.permissions.can_modify_profile :
                                                              state.permissions.can_modify_system;
                if (modify == "no") return fail(ErrorCode::PERMISSION_DENIED);
                if (modify == "unknown") return fail(ErrorCode::AUTHENTICATION_REQUIRED);
                // Preserve disk profiles even when polkit must authorise an update.
                cmd.can_save_profile = found->profile_saved || modify == "yes";
            } else {
                const auto& system = state.permissions.can_modify_system;
                const auto& own = state.permissions.can_modify_profile;
                cmd.can_save_profile = system == "yes" || (own == "no" && system == "auth");
                const auto& modify = cmd.can_save_profile ? system : own;
                if (modify == "no") return fail(ErrorCode::PERMISSION_DENIED);
                if (modify == "unknown") return fail(ErrorCode::AUTHENTICATION_REQUIRED);
            }
        }
        return {};
    }
    void submit(detail::Command cmd) {
        Operation op;
        op.op_id = cmd.token.op_id; op.kind = cmd.kind; op.device_id = cmd.device_id;
        if (cmd.kind == "connect") {
            for (const auto& n : state.wifi.networks) {
                if (n.device_id == cmd.device_id &&
                    (cmd.target.ap_path.empty() || cmd.target.ap_path == n.ap_path) &&
                    (cmd.target.ssid_bytes.empty() || cmd.target.ssid_bytes == n.ssid_bytes)) {
                    op.ssid = n.display_name; break;
                }
            }
            if (op.ssid.empty() && !cmd.target.ssid_bytes.empty()) {
                char* text = nm_utils_ssid_to_utf8(cmd.target.ssid_bytes.data(), cmd.target.ssid_bytes.size());
                if (text) op.ssid = text;
                g_free(text);
            }
            if (op.ssid.empty()) op.ssid = "Rede oculta";
        }
        op.target = cmd.kind == "connect" ? op.ssid :
                    cmd.kind == "set_wifi_enabled" ? (cmd.enabled ? "enabled" : "disabled") :
                    cmd.kind == "forget" ? cmd.profile_path : cmd.device_id;
        op.started_ms = monotonic_ms(); op.deadline_ms = op.started_ms + options.operation_timeout_ms;
        if (state.operations.size() >= 64) {
            const auto old = std::find_if(state.operations.begin(), state.operations.end(), terminal);
            if (old != state.operations.end()) state.operations.erase(old);
        }
        state.operations.push_back(std::move(op));
        publish("OperationStarted", &state.operations.back());
        const auto id = cmd.token.op_id;
        if (auto error = validate(cmd)) { finish(id, error); return; }
        cmd.token.generation = state.generation; cmd.token.request_seq = state.seq;
        Pending p; p.command = cmd;
        p.scan_before = state.wifi.scan.last_scan_ms.value_or(-1);
        pending.emplace(id, std::move(p));
        if (cmd.kind == "scan") {
            last_scan_request[cmd.device_id] = monotonic_ms();
            state.wifi.scan.op_id = id; state.wifi.scan.state = "running";
        }
        stage(id, "authorization");
        // A saved profile with a stored secret is activated without asking again.
        const bool needs_secret = cmd.security != "open" &&
            !(cmd.known_profile && !cmd.target.secret_supplied);
        if (cmd.kind == "connect" && needs_secret) {
            stage(id, "secrets");
            // A-01: `display_name` é só rótulo — a identidade do pedido é `id` (op_id).
            // Preenche-se por melhor esforço (AP quando existe, senão bytes do SSID):
            // um rótulo vazio não pode voltar a ser critério de associação no adaptador.
            std::string display;
            for (const auto& n : state.wifi.networks) {
                if (n.device_id != cmd.device_id) continue;
                if (!cmd.target.ap_path.empty() && n.ap_path != cmd.target.ap_path) continue;
                if (!cmd.target.ssid_bytes.empty() && n.ssid_bytes != cmd.target.ssid_bytes) continue;
                display = n.display_name;
                break;
            }
            {
                std::lock_guard<std::mutex> lock(queue_mutex);
                secret_requests.push_back({id, cmd.device_id, display, cmd.security, state.generation});
                wake_locked();
            }
        } else {
            if (cmd.kind == "connect") stage(id, "associating");
            adapter->execute(cmd, {});
        }
    }
    void secret(const detail::Token& token, SecretBuffer buffer, bool cancelled) {
        auto it = pending.find(token.op_id);
        if (it == pending.end() || !(it->second.command.token == token) || token.generation != state.generation) return;
        auto* op = find_op(token.op_id);
        if (!op || op->stage != "secrets") return; // one-shot reply.
        if (cancelled) { finish(token.op_id, make_error(ErrorCode::CANCELLED, "secrets")); return; }
        if (buffer.bytes().empty()) { finish(token.op_id, make_error(ErrorCode::SECRETS_REQUIRED, "secrets")); return; }
        if (!detail::valid_personal_secret(buffer, it->second.command.security)) {
            finish(token.op_id, make_error(ErrorCode::PROFILE_INVALID, "secrets")); return;
        }
        stage(token.op_id, "associating");
        adapter->execute(it->second.command, std::move(buffer));
    }
    void cancel_op(const std::string& id) {
        // Reconcile first: an already observed successful completion wins the race.
        reconcile();
        auto* op = find_op(id);
        if (op && !terminal(*op)) finish(id, make_error(ErrorCode::CANCELLED, op->stage));
    }
    void timeouts() {
        const auto now = monotonic_ms();
        std::vector<std::string> expired;
        for (const auto& op : state.operations) if (!terminal(op) && now >= op.deadline_ms) expired.push_back(op.op_id);
        for (const auto& id : expired) {
            auto* op = find_op(id); finish(id, make_error(ErrorCode::TIMEOUT, op ? op->stage : ""));
        }
        if (!state.stale && now - state.observed_ms > options.freshness_ms) {
            state.stale = true; state.connectivity = {}; publish("SnapshotChanged");
        }
    }
};
Client::Client(Options o) : Client(o, detail::make_nm_adapter()) {}
Client::Client(Options o, std::unique_ptr<detail::Adapter> a) {
    if (!a || o.operation_timeout_ms <= 0 || o.scan_interval_ms < 0 || o.freshness_ms <= 0)
        throw std::invalid_argument("invalid network client options");
    impl_ = std::make_shared<Impl>(o, std::move(a)); impl_->start();
}
Client::~Client() { if (impl_) impl_->stop(); }
int Client::wakeup_fd() const noexcept { return impl_->fd; }
SnapshotPtr Client::snapshot() const { return std::atomic_load(&impl_->visible); }
bool Client::tick() {
    std::vector<SecretRequest> requests;
    std::vector<std::string> cancellations;
    SnapshotPtr latest;
    {
        std::unique_lock<std::mutex> lock(impl_->queue_mutex, std::try_to_lock);
        if (!lock.owns_lock()) return false;
        if (!impl_->queue.empty()) { latest = impl_->queue.back(); impl_->queue.clear(); }
        impl_->events.insert(impl_->events.end(), impl_->queued_events.begin(), impl_->queued_events.end());
        impl_->queued_events.clear();
        if (impl_->events.size() > 256)
            impl_->events.erase(impl_->events.begin(), impl_->events.end() - 256);
        requests.swap(impl_->secret_requests); cancellations.swap(impl_->secret_cancellations);
        std::uint64_t value;
        while (read(impl_->fd, &value, sizeof value) < 0 && errno == EINTR) {}
    }
    if (latest) std::atomic_store(&impl_->visible, latest);
    if (impl_->provider) for (const auto& id : cancellations) impl_->provider->cancel(id);
    for (const auto& request : requests) {
        const auto snap = snapshot();
        const auto it = std::find_if(snap->operations.begin(), snap->operations.end(), [&](const Operation& op) {
            return op.op_id == request.op_id && !terminal(op) && op.stage == "secrets";
        });
        if (request.generation != snap->generation || it == snap->operations.end()) continue;
        // Capture the immutable request identity; obtain backend token without UI access to pending.
        std::weak_ptr<Impl> weak = impl_;
        const auto deliver = [weak, request](SecretBuffer secret, bool cancelled) {
            auto box = std::make_shared<SecretBuffer>(std::move(secret));
            if (auto p = weak.lock()) p->post([weak, request, box, cancelled] {
                if (auto self = weak.lock()) {
                    const auto it2 = self->pending.find(request.op_id);
                    if (it2 == self->pending.end() || request.generation != self->state.generation) return;
                    self->secret(it2->second.command.token, std::move(*box), cancelled);
                }
            });
        };
        try {
            if (impl_->provider) impl_->provider->request(request, deliver);
            else deliver({}, false);
        } catch (...) { deliver({}, false); }
    }
    return static_cast<bool>(latest);
}
std::vector<Event> Client::take_events() { std::vector<Event> e; e.swap(impl_->events); return e; }
void Client::set_secret_provider(std::shared_ptr<SecretProvider> p) { impl_->provider = std::move(p); }
std::string Client::scan(std::string device) {
    detail::Command cmd; cmd.kind = "scan"; cmd.device_id = std::move(device);
    cmd.token.op_id = "op-" + std::to_string(++impl_->next_id);
    const auto id = cmd.token.op_id; impl_->post([p = impl_, cmd] { p->submit(cmd); }); return id;
}
std::string Client::connect(ConnectTarget target) {
    detail::Command cmd; cmd.kind = "connect"; cmd.device_id = target.device_id; cmd.target = std::move(target);
    cmd.token.op_id = "op-" + std::to_string(++impl_->next_id);
    const auto id = cmd.token.op_id; impl_->post([p = impl_, cmd] { p->submit(cmd); }); return id;
}
std::string Client::disconnect(std::string device) {
    detail::Command cmd; cmd.kind = "disconnect"; cmd.device_id = std::move(device);
    cmd.token.op_id = "op-" + std::to_string(++impl_->next_id);
    const auto id = cmd.token.op_id; impl_->post([p = impl_, cmd] { p->submit(cmd); }); return id;
}
std::string Client::forget(std::string profile_path) {
    detail::Command cmd; cmd.kind = "forget"; cmd.profile_path = std::move(profile_path);
    cmd.token.op_id = "op-" + std::to_string(++impl_->next_id);
    const auto id = cmd.token.op_id; impl_->post([p = impl_, cmd] { p->submit(cmd); }); return id;
}
std::string Client::set_wifi_enabled(bool enabled) {
    detail::Command cmd; cmd.kind = "set_wifi_enabled"; cmd.enabled = enabled;
    cmd.token.op_id = "op-" + std::to_string(++impl_->next_id);
    const auto id = cmd.token.op_id; impl_->post([p = impl_, cmd] { p->submit(cmd); }); return id;
}
void Client::cancel(std::string id) { impl_->post([p = impl_, id = std::move(id)] { p->cancel_op(id); }); }
} // namespace nigor::network

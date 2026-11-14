#pragma once
// Live adapter: nigor::network::Client (NETWORK-003) -> nigor_net_client::Source
// (NETWORK-004). Written by the Maestro because the two agents cannot share
// files; it only maps the contract snapshot and forwards the five operations.
//
// Security: operations are opt-in (Options.allow_operations). The panel uses
// allow_operations=true; tests must use --live-readonly so nothing can change
// the real network. Secrets live only in memory and are handed to the backend
// through SecretProvider -- never argv, files or logs.

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "net_client.h"
#include "ui_client.h"

namespace nigor_net_live {

// A-01/NA-8: a identidade de um segredo é a operação, nunca o nome da rede.
// `display_name` é rótulo para o texto do pedido e chega vazio quando o NM pede
// credenciais sem AP correspondente; usá-lo (ou aceitar vazio) entregava o segredo
// pendente ao pedido seguinte. Estas duas regras são a única decisão de associação e
// ficam aqui para poderem ser testadas sem X, sem NM e sem instância de Client.
inline bool secret_reply_for(const std::string& pending_op_id,
                             const nigor::network::SecretRequest& req) {
    return !pending_op_id.empty() && !req.op_id.empty() && req.op_id == pending_op_id;
}

// B-04: cancelar/terminar A não pode limpar o segredo de B.
inline bool cancel_targets(const std::string& pending_op_id, const std::string& op_id) {
    return !pending_op_id.empty() && pending_op_id == op_id;
}

inline std::string bytesToString(const std::vector<std::uint8_t>& bytes) {
    std::string out;
    out.reserve(bytes.size());
    for (unsigned char c : bytes) out.push_back(static_cast<char>(c));
    return out;
}

inline nigor_net_view::ErrorInfo mapError(const nigor::network::Error& e) {
    nigor_net_view::ErrorInfo out;
    out.code = nigor::network::name(e.code);
    out.message = e.message;
    out.detail = e.detail;
    out.retryable = e.retryable;
    return out;
}

inline void mapSnapshot(const nigor::network::Snapshot& s, nigor_net_view::Snapshot& out) {
    out.schema = static_cast<int>(s.schema);
    out.seq = s.seq;
    out.tsMonotonicMs = s.observed_ms;
    // B02: a idade e o `stale` do backend chegam à UI tal como são publicados — a
    // janela de frescura aplica-se uma única vez, na derivação do estado.
    out.stale = s.stale;
    out.observedMs = s.observed_ms;
    out.connectivityCheckedMs = s.connectivity.checked_ms;
    out.available = s.backend.ready && s.backend.daemon_running;
    out.wifiEnabled = s.radio.software_enabled;
    out.wifiHwPresent = s.radio.wifi_present;
    out.version = s.backend.version;
    out.connectivity = s.connectivity.nm;
    out.wifiSupported = s.radio.wifi_present;
    out.wifiScanning = s.wifi.scan.state == "running";

    out.networks.clear();
    out.networks.reserve(s.wifi.networks.size());
    for (const auto& n : s.wifi.networks) {
        nigor_net_view::Network row;
        row.ssid = n.display_name.empty() ? bytesToString(n.ssid_bytes) : n.display_name;
        // A04: os bytes crus são a identidade; o nome apresentado é só texto.
        row.ssidBytes = bytesToString(n.ssid_bytes);
        row.deviceId = n.device_id;
        row.bssid = n.bssid;
        row.security = n.security;
        row.hasSignal = n.signal.has_value();
        row.signal = n.signal ? static_cast<int>(*n.signal) : 0;
        row.inUse = n.active;
        row.frequencyMhz = static_cast<int>(n.frequency_mhz);
        row.band = n.band;
        out.networks.push_back(std::move(row));
    }

    out.known.clear();
    out.known.reserve(s.wifi.known.size());
    for (const auto& k : s.wifi.known) {
        nigor_net_view::KnownProfile row;
        row.profilePath = k.profile_path;
        row.ssid = k.ssid_display;
        row.ssidBytes = bytesToString(k.ssid_bytes);
        row.security = k.security;
        row.autoconnect = k.autoconnect;
        row.lastUsedMs = k.last_used_ms;
        out.known.push_back(std::move(row));
    }

    out.devices.clear();
    out.devices.reserve(s.devices.size());
    for (const auto& d : s.devices) {
        nigor_net_view::Device row;
        row.id = d.id;
        row.type = d.kind;
        row.state = d.state;
        row.iface = d.ifname;
        row.ip4 = d.ip4.empty() ? std::string() : d.ip4.front();
        row.gateway = d.gateway4;
        row.connection = d.active_connection_id;
        row.managed = d.managed;
        out.devices.push_back(std::move(row));
    }

    out.hasActive = !s.active.connection_id.empty();
    out.activeDeviceId = s.active.device_id;
    out.activeConnection = s.active.connection_id;
    out.activeType = s.active.type;
    // B-FINAL-02: a prova de Internet tem de ser a da interface principal — com
    // default IPv4 é `connectivity.ipv4`, não o valor global do NetworkManager
    // (outra família pode estar `full` e o IPv4 `none`). `ui_state()` usa a mesma
    // regra; sem isto a vista afirmava CONNECTED com IPv4 sem Internet.
    out.activeInternet = nigor::network::principal_connectivity(s);
    out.internetEvidence = s.connectivity.source;
    out.linkCheckedMs = s.connectivity.checked_ms;

    out.operations.clear();
    out.operations.reserve(s.operations.size());
    for (const auto& o : s.operations) {
        nigor_net_view::Operation row;
        row.opId = o.op_id;
        row.kind = o.kind;
        row.target = o.target;
        // A03: identidade da operação — o `target` é rótulo humano, nunca destino binário.
        row.deviceId = o.device_id;
        row.ssid = o.ssid;
        row.stage = o.stage;
        row.state = o.state;
        row.startedMs = o.started_ms;
        row.profileSaved = o.profile_saved;
        if (o.error) {
            row.hasError = true;
            row.error = mapError(*o.error);
        }
        out.operations.push_back(std::move(row));
    }
}

class LiveSource final : public nigor_net_client::Source,
                         public nigor::network::SecretProvider {
public:
    explicit LiveSource(bool allow_operations) {
        nigor::network::Options options;
        options.allow_operations = allow_operations;
        client_ = std::make_unique<nigor::network::Client>(options);
        client_->set_secret_provider(
            std::shared_ptr<nigor::network::SecretProvider>(this, [](auto*) {}));
    }
    ~LiveSource() override {
        if (client_) client_->set_secret_provider(nullptr);
        pendingSecret_.clear();      // A05: nada sobrevive à fonte
        pendingOpId_.clear();
        client_.reset();
    }

    bool ready() const override {
        const auto snap = client_->snapshot();
        return snap && snap->backend.ready;
    }
    bool busy() const override {
        const auto snap = client_->snapshot();
        if (!snap) return false;
        for (const auto& op : snap->operations) {
            if (op.state == "REQUESTED" || op.state == "IN_PROGRESS") return true;
        }
        return false;
    }
    void tick() override {
        if (client_->tick()) changed_ = true;
        const auto snap = client_->snapshot();
        if (snap && snap->seq != lastSeq_) {
            lastSeq_ = snap->seq;
            changed_ = true;
        }
        lastEvents_ = client_->take_events();
    }
    int waitFd() const override { return client_->wakeup_fd(); }
    bool takeChanged() override {
        const bool value = changed_ || !lastEvents_.empty();
        changed_ = false;
        lastEvents_.clear();
        return value;
    }
    bool snapshot(nigor_net_view::Snapshot& out) const override {
        const auto snap = client_->snapshot();
        if (!snap) return false;
        mapSnapshot(*snap, out);
        return true;
    }
    std::string lastError() const override {
        const auto snap = client_->snapshot();
        if (!snap) return "NetworkManager indisponível";
        if (snap->errors.last) return snap->errors.last->message;
        if (snap->backend.last_error) return snap->backend.last_error->message;
        return std::string();
    }

    std::string requestScan() override {
        const auto snap = client_->snapshot();
        std::string device;
        if (snap) {
            for (const auto& d : snap->devices) {
                if (d.kind == "wifi") { device = d.id; break; }
            }
        }
        if (device.empty()) return std::string();
        return client_->scan(device);
    }
    std::string requestConnect(const std::string& deviceId, const std::string& ssid,
                               const std::string& ssidBytes,
                               const std::string& password) override {
        // A04: o que vai ao NetworkManager são os bytes do SSID; o nome apresentado
        // serve o texto e o pedido de segredo. Sem bytes (rede fora de alcance, nome
        // reconstruído) o nome é o único candidato honesto.
        const std::string& identity = ssidBytes.empty() ? ssid : ssidBytes;
        pendingSsid_ = ssid;
        nigor::network::ConnectTarget target;
        target.device_id = deviceId;
        target.ssid_bytes.assign(identity.begin(), identity.end());
        // Sem BSSID: o NM escolhe o AP e pode fazer roaming no mesmo SSID.
        target.pin_bssid = false;
        target.secret_supplied = !password.empty();
        // A05: copy directly into final, wipeable storage; no vector temporary.
        // The caller still owns password and must wipe its own storage.
        pendingSecret_.assign(password);
        // A-01: o id desta operação passa a ser a única chave do segredo pendente.
        pendingOpId_ = client_->connect(std::move(target));
        return pendingOpId_;
    }
    std::string requestDisconnect(const std::string& deviceId) override {
        return client_->disconnect(deviceId);
    }
    std::string requestWifiEnabled(bool enabled) override {
        return client_->set_wifi_enabled(enabled);
    }
    std::string requestForget(const std::string& profilePath) override {
        return client_->forget(profilePath);
    }
    std::string requestCancel(const std::string& opId) override {
        client_->cancel(opId);
        return opId;
    }

    // SecretProvider
    void request(const nigor::network::SecretRequest& req, Reply reply) override {
        // A-01/NA-8: só responde ao pedido da operação que guardou o segredo. Sem id
        // correspondente (ou sem id nenhum do outro lado) a resposta é vazia, o que o
        // Client traduz em SECRETS_REQUIRED — reabrir o campo é melhor do que entregar a
        // password à rede errada.
        const bool sameOp = secret_reply_for(pendingOpId_, req);
        if (sameOp && !pendingSecret_.bytes().empty()) {
            reply(std::move(pendingSecret_), false);
            pendingOpId_.clear();
            pendingSsid_.clear();
            return;
        }
        // B-FINAL-03: sem segredo pendente isto NÃO é um cancelamento do utilizador.
        // `cancelled=false` com buffer vazio faz o Client terminar em
        // SECRETS_REQUIRED (net_client.cpp:624), que é o que reabre o campo na vista;
        // antes, uma rede protegida sem password acabava CANCELLED e o campo desaparecia.
        // Activar o segredo guardado por iniciativa da UI continua a não acontecer (§6).
        // Pedido de outra operação: responde-se vazio, mas o segredo pendente fica
        // onde está — quem o guardou é a operação dona, e apagá-lo aqui tiraria ao
        // utilizador a password que ele já escreveu para ela.
        reply(nigor::network::SecretBuffer{}, false);
    }
    // B-04: o Client chama isto por operação que termina; só a dona do segredo o apaga.
    void cancel(const std::string& op_id) override {
        if (!cancel_targets(pendingOpId_, op_id)) return;
        pendingSecret_.clear();
        pendingOpId_.clear();
        pendingSsid_.clear();
    }

private:
    std::unique_ptr<nigor::network::Client> client_;
    mutable bool changed_ = false;
    mutable std::uint64_t lastSeq_ = 0;
    mutable std::vector<nigor::network::Event> lastEvents_;
    nigor::network::SecretBuffer pendingSecret_;
    std::string pendingOpId_;     // A-01: identidade do segredo pendente
    std::string pendingSsid_;     // só rótulo/debug; nunca decide associação
};

}  // namespace nigor_net_live

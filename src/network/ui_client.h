#pragma once
// NETWORK-004 (QODER) — interface lógica ao `net_client` + adaptador de fixtures.
//
// O `net_client` do CODEX (NETWORK-003) ainda não existe nesta árvore. Esta
// declaração é a frente de consumo acordada na decisão D-5 do Maestro: espelha
// `nigor_audio::Client` (`ready/busy/tick/waitFd/takeChanged/snapshot/erro`) e
// nada mais. Se a implementação do Codex divergir, o adaptador escreve-se no
// Maestro — o QODER não altera o backend.
//
// Em testes usa-se `FixtureSource`, que lê o JSON do contrato §3 (`--fixture`,
// permitido apenas em testes por AMEND-3). Um campo ausente no fixture fica
// ausente no snapshot: a UI não inventa estados para preencher vazios.

#include <chrono>
#include <cstdint>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "ui_view.h"

namespace nigor_net_client {

// ---- frente de consumo (D-5) ----
class Source {
public:
    virtual ~Source() = default;
    virtual bool ready() const = 0;
    virtual bool busy() const = 0;
    virtual void tick() = 0;
    virtual int waitFd() const = 0;            // -1: nada para aguardar
    virtual bool takeChanged() = 0;
    virtual bool snapshot(nigor_net_view::Snapshot& out) const = 0;
    virtual std::string lastError() const = 0;
    // O instante em que a leitura do snapshot deve ser avaliada (B02). 0 = relógio
    // monotónico real. Em fixture o relógio da máquina não tem qualquer relação com
    // o estado escrito no ficheiro, por isso é o ficheiro que o declara.
    virtual long long clockMs() const { return 0; }
    // Operações: devolvem já o op_id (contrato §5). Vazio = recusada, com
    // `lastError()` a explicar. Nunca bloqueiam o ciclo X11.
    virtual std::string requestScan() = 0;
    // `ssid` é o nome apresentado (texto e pedido); `ssidBytes` é a identidade enviada
    // ao NetworkManager (A04) — podem diferir quando o SSID não é UTF-8 válido.
    virtual std::string requestConnect(const std::string& deviceId, const std::string& ssid,
                                       const std::string& ssidBytes,
                                       const std::string& password) = 0;
    virtual std::string requestDisconnect(const std::string& deviceId) = 0;
    virtual std::string requestWifiEnabled(bool enabled) = 0;
    // Esquecer um perfil guardado (caminho D-Bus do NetworkManager).
    virtual std::string requestForget(const std::string& profilePath) = 0;
    virtual std::string requestCancel(const std::string& opId) = 0;
};

// ---- JSON mínimo (só o necessário para o snapshot do contrato §3) ----
// Nomes dos enumeradores evitam `Null`/`Bool`/`String`: o Xlib define `None`,
// `Bool` e `String` como macros, e este header é incluído depois de <X11/Xlib.h>.
namespace json {

struct Value {
    enum class Kind { Nothing, Flag, Number, Text, List, Map } kind = Kind::Nothing;
    bool boolean = false;
    double number = 0;
    std::string text;
    std::vector<Value> items;
    std::vector<std::pair<std::string, Value>> members;

    const Value* find(const std::string& key) const {
        for (const auto& member : members) if (member.first == key) return &member.second;
        return nullptr;
    }
    bool at(const std::string& key, bool fallback) const {
        const Value* value = find(key);
        return value && value->kind == Kind::Flag ? value->boolean : fallback;
    }
    long long at(const std::string& key, long long fallback) const {
        const Value* value = find(key);
        return value && value->kind == Kind::Number ? static_cast<long long>(value->number) : fallback;
    }
    std::string at(const std::string& key, const std::string& fallback) const {
        const Value* value = find(key);
        return value && value->kind == Kind::Text ? value->text : fallback;
    }
    bool present(const std::string& key) const {
        const Value* value = find(key);
        return value && value->kind != Kind::Nothing;
    }
};

class Parser {
    const std::string& text_;
    std::size_t index_ = 0;
    int depth_ = 0;

    void space() {
        while (index_ < text_.size() &&
               (text_[index_] == ' ' || text_[index_] == '\t' || text_[index_] == '\n' ||
                text_[index_] == '\r')) ++index_;
    }
    bool literal(const char* word) {
        const std::size_t length = std::string(word).size();
        if (text_.compare(index_, length, word) != 0) return false;
        index_ += length;
        return true;
    }
    std::string string() {
        std::string out;
        if (index_ >= text_.size() || text_[index_] != '"') return out;
        ++index_;
        while (index_ < text_.size() && text_[index_] != '"') {
            if (text_[index_] == '\\' && index_ + 1 < text_.size()) {
                const char next = text_[index_ + 1];
                switch (next) {
                    case 'n': out += '\n'; break;
                    case 't': out += '\t'; break;
                    case 'r': out += '\r'; break;
                    case 'b': out += '\b'; break;
                    case 'f': out += '\f'; break;
                    case '"': out += '"'; break;
                    case '\\': out += '\\'; break;
                    case '/': out += '/'; break;
                    case 'u': {
                        if (index_ + 5 < text_.size()) {
                            const std::string hex = text_.substr(index_ + 2, 4);
                            const unsigned code = static_cast<unsigned>(std::stoul(hex, nullptr, 16));
                            if (code < 0x80) out += static_cast<char>(code);
                            else if (code < 0x800) {
                                out += static_cast<char>(0xC0 | (code >> 6));
                                out += static_cast<char>(0x80 | (code & 0x3F));
                            } else {
                                out += static_cast<char>(0xE0 | (code >> 12));
                                out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
                                out += static_cast<char>(0x80 | (code & 0x3F));
                            }
                            index_ += 4;
                        }
                        break;
                    }
                    default: break;
                }
                index_ += 2;
                continue;
            }
            out += text_[index_++];
        }
        if (index_ < text_.size()) ++index_;     // fecho das aspas
        return out;
    }
    Value parse() {
        space();
        Value value;
        if (index_ >= text_.size()) return value;
        const char c = text_[index_];
        if (c == '{' || c == '[') {
            if (++depth_ > 24) return value;     // defesa contra entrada adversa
            const bool object = c == '{';
            ++index_;
            for (;;) {
                space();
                if (index_ >= text_.size()) break;
                if (text_[index_] == (object ? '}' : ']')) { ++index_; break; }
                if (object) {
                    const std::string key = string();
                    space();
                    if (index_ < text_.size() && text_[index_] == ':') ++index_;
                    Value member = parse();
                    value.members.emplace_back(key, std::move(member));
                } else {
                    value.items.push_back(parse());
                }
                value.kind = object ? Value::Kind::Map : Value::Kind::List;
                space();
                if (index_ < text_.size() && text_[index_] == ',') ++index_;
            }
            --depth_;
            return value;
        }
        if (c == '"') { value.kind = Value::Kind::Text; value.text = string(); return value; }
        if (literal("true")) { value.kind = Value::Kind::Flag; value.boolean = true; return value; }
        if (literal("false")) { value.kind = Value::Kind::Flag; value.boolean = false; return value; }
        if (literal("null")) { value.kind = Value::Kind::Nothing; return value; }
        const std::size_t start = index_;
        while (index_ < text_.size() &&
               (std::isdigit(static_cast<unsigned char>(text_[index_])) || text_[index_] == '-' ||
                text_[index_] == '+' || text_[index_] == '.' || text_[index_] == 'e' ||
                text_[index_] == 'E')) ++index_;
        if (index_ > start) {
            try { value.number = std::stod(text_.substr(start, index_ - start)); }
            catch (...) { value.number = 0; }
            value.kind = Value::Kind::Number;
        }
        return value;
    }

public:
    explicit Parser(const std::string& text) : text_(text) {}
    Value read() { return parse(); }
};

inline Value read(const std::string& text) { return Parser(text).read(); }

}  // namespace json

// ---- mapeamento JSON (§3) → Snapshot ----
inline void fillError(const json::Value* value, nigor_net_view::ErrorInfo& out) {
    if (!value || value->kind != json::Value::Kind::Map) return;
    out.code = value->at("code", std::string());
    out.message = value->at("message", std::string());
    out.detail = value->at("detail", std::string());
    out.retryable = value->at("retryable", false);
}

// `ssid_bytes` é um array numérico (o SSID do 802.11 são bytes, não texto). Um
// array ausente deixa a string vazia: a UI cai então no nome apresentado, mas nunca
// agrupa redes por um nome que pode colidir.
inline std::string bytesField(const json::Value& item, const char* key) {
    const json::Value* list = item.find(key);
    if (!list || list->kind != json::Value::Kind::List) return std::string();
    std::string out;
    out.reserve(list->items.size());
    for (const auto& v : list->items)
        if (v.kind == json::Value::Kind::Number)
            out.push_back(static_cast<char>(static_cast<unsigned>(v.number) & 0xFFu));
    return out;
}

inline nigor_net_view::Snapshot toSnapshot(const json::Value& root) {
    nigor_net_view::Snapshot s;
    s.schema = static_cast<int>(root.at("schema", 0LL));
    s.seq = static_cast<unsigned long long>(root.at("seq", 0LL));
    // B02: a leitura só é fiável se o `stale` do backend o disser e se `observed_ms`
    // estiver dentro da janela. Um `observed_ms` ausente = sem evidência nenhuma.
    s.stale = root.at("stale", true);
    s.observedMs = root.at("observed_ms", 0LL);
    s.tsMonotonicMs = root.at("ts_monotonic_ms", 0LL);

    if (const json::Value* manager = root.find("manager")) {
        s.available = manager->at("available", false);
        s.version = manager->at("version", std::string());
        s.wifiEnabled = manager->at("wifi_enabled", false);
        s.wifiHwPresent = manager->at("wifi_hw_present", false);
        s.connectivity = manager->at("connectivity", std::string("unknown"));
    }
    // O backend publica `connectivity{}`; os fixtures antigos usam `link{}` + o
    // rótulo em `manager.connectivity`. A prova lê-se de um ou do outro, nunca dos
    // dois inventados.
    const json::Value* proof = root.find("connectivity");
    if (proof) {
        const std::string nm = proof->at("nm", std::string());
        if (!nm.empty()) s.connectivity = nm;
        s.connectivityCheckedMs = proof->at("checked_ms", 0LL);
    }
    if (const json::Value* devices = root.find("devices")) {
        for (const auto& item : devices->items) {
            nigor_net_view::Device d;
            d.id = item.at("id", std::string());
            d.type = item.at("type", std::string());
            d.state = item.at("state", std::string());
            d.managed = item.at("managed", true);
            d.iface = item.at("iface", std::string());
            d.ip4 = item.at("ip4", std::string());
            d.gateway = item.at("gateway", std::string());
            d.connection = item.at("connection", std::string());
            s.devices.push_back(d);
        }
    }
    if (const json::Value* wifi = root.find("wifi")) {
        s.wifiSupported = wifi->at("supported", false);
        s.wifiScanning = wifi->at("scanning", false);
        if (const json::Value* networks = wifi->find("networks")) {
            for (const auto& item : networks->items) {
                nigor_net_view::Network n;
                // O backend publica `display_name` (SSID em UTF-8); os fixtures usam `ssid`.
                n.ssid = item.at("ssid", item.at("display_name", std::string()));
                n.ssidBytes = bytesField(item, "ssid_bytes");
                n.bssid = item.at("bssid", std::string());
                if (item.present("signal")) {
                    n.hasSignal = true;
                    n.signal = static_cast<int>(item.at("signal", 0LL));
                }
                n.security = item.at("security", std::string("unknown"));
                n.inUse = item.at("in_use", false);
                n.frequencyMhz = static_cast<int>(item.at("frequency_mhz", 0LL));
                n.band = item.at("band", std::string());
                n.deviceId = item.at("device_id", std::string());
                if (item.present("last_error")) {
                    n.hasError = true;
                    fillError(item.find("last_error"), n.error);
                }
                s.networks.push_back(n);
            }
        }
    }
    const json::Value* wifiNode = root.find("wifi");
    const json::Value* known = wifiNode ? wifiNode->find("known") : root.find("known");
    if (known) {
        for (const auto& item : known->items) {
            nigor_net_view::KnownProfile k;
            k.profilePath = item.at("profile_path", std::string());
            k.ssid = item.at("display_name", item.at("ssid", std::string()));
            k.ssidBytes = bytesField(item, "ssid_bytes");
            k.security = item.at("security", std::string("unknown"));
            k.autoconnect = item.at("autoconnect", false);
            k.lastUsedMs = item.at("last_used_ms", 0LL);
            if (!k.profilePath.empty()) s.known.push_back(std::move(k));
        }
    }
    if (const json::Value* active = root.find("active")) {
        s.hasActive = active->kind == json::Value::Kind::Map;
        s.activeDeviceId = active->at("device_id", std::string());
        s.activeConnection = active->at("connection", std::string());
        s.activeType = active->at("type", std::string());
        s.activeInternet = active->at("internet", std::string("unknown"));
    }
    if (const json::Value* operations = root.find("operations")) {
        for (const auto& item : operations->items) {
            nigor_net_view::Operation o;
            o.opId = item.at("op_id", std::string());
            o.kind = item.at("kind", std::string());
            o.target = item.at("target", std::string());
            o.deviceId = item.at("device_id", std::string());
            o.ssid = item.at("ssid", std::string());
            o.stage = item.at("stage", std::string());
            o.state = item.at("state", std::string());
            o.startedMs = item.at("started_ms", 0LL);
            o.profileSaved = item.at("profile_saved", true);
            if (item.present("error")) {
                o.hasError = true;
                fillError(item.find("error"), o.error);
            }
            s.operations.push_back(o);
        }
    }
    if (const json::Value* link = root.find("link")) {
        s.internetEvidence = link->at("internet_evidence", std::string());
        s.linkCheckedMs = link->at("checked_ms", 0LL);
        // Em fixture a prova pode vir só em `link{}`: é o mesmo número de evidência.
        if (s.connectivityCheckedMs == 0) s.connectivityCheckedMs = s.linkCheckedMs;
    }
    return s;
}

// Instante de avaliação de um fixture: o declarado por o ficheiro, senão um pouco
// depois da leitura que ele próprio descreve (o estado do ficheiro é o estado
// mostrado; a janela de frescura nunca dependeu da hora da máquina).
inline long long fixtureClock(const json::Value& root) {
    const long long declared = root.at("now_ms", 0LL);
    if (declared > 0) return declared;
    nigor_net_view::Snapshot s = toSnapshot(root);
    const long long reference = std::max(s.observedMs, std::max(s.connectivityCheckedMs, s.linkCheckedMs));
    return reference > 0 ? reference + 1 : 0;
}

// ---- fonte de teste ----
class FixtureSource final : public Source {
    std::vector<nigor_net_view::Snapshot> snapshots_;
    std::vector<long long> clocks_;
    std::size_t current_ = 0;
    bool changed_ = true;
    std::string error_;
    std::string refusal_;

public:
    bool load(const std::string& path, std::string& failure) {
        std::ifstream file(path);
        if (!file) { failure = "fixture ilegivel: " + path; return false; }
        std::ostringstream buffer;
        buffer << file.rdbuf();
        const json::Value root = json::read(buffer.str());
        if (root.kind == json::Value::Kind::List) {
            for (const auto& item : root.items) {
                snapshots_.push_back(toSnapshot(item));
                clocks_.push_back(fixtureClock(item));
            }
        } else if (root.kind == json::Value::Kind::Map) {
            snapshots_.push_back(toSnapshot(root));
            clocks_.push_back(fixtureClock(root));
        } else {
            failure = "fixture sem objecto JSON: " + path;
            return false;
        }
        if (snapshots_.empty()) { failure = "fixture vazio: " + path; return false; }
        return true;
    }

    // `--fixture-step k` escolhe o snapshot k, para que cada captura de ecrã
    // mostre exactamente o estado do ficheiro — sem simular transições.
    bool select(std::size_t index) {
        if (index >= snapshots_.size()) return false;
        current_ = index;
        changed_ = true;
        return true;
    }
    std::size_t count() const { return snapshots_.size(); }

    bool ready() const override { return !snapshots_.empty(); }
    bool busy() const override { return false; }
    void tick() override {}
    int waitFd() const override { return -1; }
    bool takeChanged() override { const bool value = changed_; changed_ = false; return value; }
    bool snapshot(nigor_net_view::Snapshot& out) const override {
        if (snapshots_.empty()) return false;
        out = snapshots_[current_];
        return true;
    }
    long long clockMs() const override {
        return current_ < clocks_.size() ? clocks_[current_] : 0;
    }
    std::string lastError() const override { return error_.empty() ? refusal_ : error_; }

    // Em fixture não há backend: uma operação não produz estado nenhum e dizê-lo
    // com clareza, em vez de fingir um progresso que ninguém confirmou (§1.1).
    std::string refuse(const std::string& what) {
        refusal_ = "operacao " + what + " ignorada: modo de teste (fixture), sem backend";
        changed_ = true;
        return std::string();
    }
    std::string requestScan() override { return refuse("scan"); }
    std::string requestConnect(const std::string&, const std::string&, const std::string&,
                               const std::string&) override { return refuse("connect"); }
    std::string requestDisconnect(const std::string&) override { return refuse("disconnect"); }
    std::string requestWifiEnabled(bool) override { return refuse("set_wifi_enabled"); }
    std::string requestForget(const std::string&) override { return refuse("forget"); }
    std::string requestCancel(const std::string&) override { return refuse("cancel"); }
};

// ---- fonte sem backend ligado (o caminho real é o do CODEX) ----
// Não afirma nada: sem snapshot, a apresentação fica `UNKNOWN` (contrato §8:
// "primeira leitura assíncrona com estado "unknown" explícito, nao 'ligado'").
class UnboundSource final : public Source {
public:
    bool ready() const override { return false; }
    bool busy() const override { return false; }
    void tick() override {}
    int waitFd() const override { return -1; }
    bool takeChanged() override { return false; }
    bool snapshot(nigor_net_view::Snapshot&) const override { return false; }
    std::string lastError() const override { return "net_client ainda não integrado nesta arvore"; }
    std::string requestScan() override { return {}; }
    std::string requestConnect(const std::string&, const std::string&, const std::string&,
                               const std::string&) override { return {}; }
    std::string requestDisconnect(const std::string&) override { return {}; }
    std::string requestWifiEnabled(bool) override { return {}; }
    std::string requestForget(const std::string&) override { return {}; }
    std::string requestCancel(const std::string&) override { return {}; }
};

inline long long nowMs() { return nigor_net_view::nowMs(); }

}  // namespace nigor_net_client

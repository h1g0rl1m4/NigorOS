#pragma once
// NETWORK-004 (QODER) — modelo de apresentação do Network Flow.
//
// Ficheiro PURO: sem X11, sem I/O. Recebe o Snapshot do contrato (§3) e devolve
// aquilo que o painel desenha. É aqui — e só aqui — que as regras de honestidade
// do contrato se aplicam:
//
//   * `CONNECTED` exige `activated` **e** evidência de conectividade §1.1, §4 e,
//     desde B02, evidência *fresca*: leitura e prova dentro da mesma janela de 15 s
//     do backend; obsoleto é `UNKNOWN`/`LINKED`, nunca "Ligado";
//   * `LIMITED` só com `limited`/`portal`/`none` reportados, nunca por timeout da UI;
//   * `UNKNOWN` e `SERVICE_UNAVAILABLE` são estados afirmativos próprios (AMEND-2),
//     e não "sem redes";
//   * `seq` não mais recente que o último aplicado é descartado (§5);
//   * um erro de operação não apaga uma ligação real: o badge segue o snapshot,
//     o erro vai na faixa;
//   * nada é inventado: um campo ausente no snapshot não aparece no painel.
//
// `deriveIcon` é a função partilhada com a barra: os dois consumidores chamam-na e
// por isso não podem divergir (critério §11.5 do contrato).

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

#include "../ui/network_icons.h"

namespace nigor_net_view {

// ---- dados de leitura (nomes 1:1 com o JSON do contrato §3) ----
struct ErrorInfo {
    std::string code, message, detail;
    bool retryable = false;
};

struct Network {
    std::string ssid, bssid, security, deviceId;
    std::string ssidBytes;                    // SSID cru (pode conter NUL): identidade real
    bool hasSignal = false;                 // `signal` é `null` quando não há Wi-Fi
    int signal = 0;                         // 0..100, tal como reportado
    bool inUse = false;
    int frequencyMhz = 0;                   // 0 quando o NM não reporta
    std::string band;                       // "2.4" | "5" | "6" | ""
    bool hasError = false;
    ErrorInfo error;
};

// Perfil guardado no NetworkManager. `profilePath` é a identidade para esquecer.
struct KnownProfile {
    std::string profilePath, ssid, security;
    std::string ssidBytes;                    // idem: agrupar/relacionar por bytes
    bool autoconnect = false;
    long long lastUsedMs = 0;
};

struct Device {
    std::string id, type, state, iface, ip4, gateway, connection;
    bool managed = true;
};

struct Operation {
    std::string opId, kind, target, state;  // REQUESTED|IN_PROGRESS|CONFIRMED|FAILED|CANCELLED
    std::string deviceId;                   // alvo real de `disconnect`/retry (A03)
    std::string ssid;                       // nome da rede alvo; só em `connect`
    std::string stage;                      // requested|authorization|secrets|associating|ip-config|activated|connectivity|scan
    long long startedMs = 0;
    bool profileSaved = true;               // false: ligado, mas sem perfil guardado
    bool hasError = false;
    ErrorInfo error;
};

struct Snapshot {
    int schema = 0;
    unsigned long long seq = 0;
    long long tsMonotonicMs = 0;
    bool stale = true;                      // raiz `stale` (B02)
    long long observedMs = 0;               // raiz `observed_ms`
    long long connectivityCheckedMs = 0;    // `connectivity.checked_ms`
    bool available = false, wifiEnabled = false, wifiHwPresent = false;
    std::string version, connectivity;      // full|limited|portal|none|unknown
    bool wifiSupported = false, wifiScanning = false;
    std::vector<Network> networks;
    std::vector<KnownProfile> known;
    std::vector<Device> devices;
    bool hasActive = false;
    std::string activeDeviceId, activeConnection, activeType, activeInternet;
    std::vector<Operation> operations;
    std::string internetEvidence;
    long long linkCheckedMs = 0;
};

// ---- estados de apresentação (§4 + AMEND-2) ----
enum class NetState {
    Unknown, ServiceUnavailable, Disconnected, Scanning, Connecting,
    Authenticating, Connected, Linked, Limited, Failed
};

inline const char* stateName(NetState s) {
    switch (s) {
        case NetState::Unknown: return "UNKNOWN";
        case NetState::ServiceUnavailable: return "SERVICE_UNAVAILABLE";
        case NetState::Disconnected: return "DISCONNECTED";
        case NetState::Scanning: return "SCANNING";
        case NetState::Connecting: return "CONNECTING";
        case NetState::Authenticating: return "AUTHENTICATING";
        case NetState::Connected: return "CONNECTED";
        // Ligação local confirmada, Internet NÃO comprovada.
        case NetState::Linked: return "LINKED";
        case NetState::Limited: return "LIMITED";
        case NetState::Failed: return "FAILED";
    }
    return "UNKNOWN";
}

inline NetState stateFromName(const std::string& text) {
    for (int i = 0; i <= static_cast<int>(NetState::Failed); ++i) {
        const auto s = static_cast<NetState>(i);
        if (text == stateName(s)) return s;
    }
    return NetState::Unknown;
}

enum class Tone { Neutral, Link, Warning, Error, Progress };

// ---- linhas já em texto de apresentação ----
struct Row {
    std::string key;                        // id estável para hit-test/foco
    std::string profilePath;                // preenchido quando há perfil guardado
    std::string deviceId;                   // alvo real de "Desligar" (nunca o SSID)
    std::string ssid;                       // nome apresentado (pedido + texto)
    std::string ssidBytes;                  // identidade enviada ao NM (pode conter NUL)
    std::string title, subtitle, right;
    int bars = 0, barCapacity = 3;
    bool hasBars = false;
    bool inUse = false;                     // marca vertical de 3 px + destaque
    bool enabled = true;
    bool busy = false;
    bool canConnect = false;
    bool canDisconnect = false;             // AMEND-4: "Desligar" por dispositivo
    bool canForget = false;                 // perfil guardado: "Esquecer"
    bool needsSecret = false;
    std::string disabledReason;
    Tone tone = Tone::Neutral;
};

struct Section {
    std::string label, emptyMessage;
    bool visible = false;
    bool hasToggle = false, toggleOn = false, toggleEnabled = true;
    std::vector<Row> rows;
};

struct Banner {
    bool visible = false;
    Tone tone = Tone::Neutral;
    std::string text, action, opId, target, detail;  // action: "" | "retry" | "cancel"
};

struct Credentials {
    bool visible = false;
    std::string deviceId, ssid, ssidBytes, prompt, errorText;
    std::string opId;                       // connect em curso, para "Cancelar" cancelar
    bool busy = false;
};

struct PanelModel {
    NetState state = NetState::Unknown;
    std::string headline, subline, detail, evidence, footer, scanActionReason, notice;
    Tone badge = Tone::Neutral;
    bool hasSnapshot = false, scanning = false;
    unsigned long long seq = 0;
    Section wifi, ethernet;
    Banner banner;
    Credentials credentials;
};

// ---- vocabulário partilhado ----
inline bool isWirelessType(const std::string& type) {
    return type == "wifi" || type == "wireless" || type == "802-11-wireless";
}
inline bool isEthernetType(const std::string& type) {
    return type == "ethernet" || type == "802-3-ethernet";
}

// Buckets de sinal = UI-SPEC §3.4 aceite, por analogia com as bandas visuais do
// áudio (>0–25, >26–50, >51). Três níveis porque o vocabulário é `wifi-{0..3}`:
// 0 = sem sinal útil. A barra e o painel usam esta única função.
inline int signalBucket(int signal, bool hasSignal) {
    if (!hasSignal || signal <= 0) return 0;
    if (signal <= 25) return 1;
    if (signal <= 50) return 2;
    return 3;
}

// ---- frescura da evidência (B02) ----
// Uma única janela, a mesma de `ui_state()` do backend: 15 s. Dois factos separados
// — a leitura do estado e a prova de Internet — expiram de forma independente; o
// painel nunca pergunta a hora ao sistema dentro dos testes, recebe `nowMs`.
inline constexpr long long kEvidenceWindowMs = 15000;

inline long long nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

inline bool withinWindow(long long stamp, long long now) {
    return stamp > 0 && now >= stamp && now - stamp <= kEvidenceWindowMs;
}
// A leitura global: `stale` do backend manda, depois a idade de `observed_ms`.
inline bool readingFresh(const Snapshot& s, long long now) {
    return !s.stale && withinWindow(s.observedMs, now);
}
// A prova de Internet: `checked_ms` nulo = nunca verificada, não "verificada há pouco".
inline bool proofFresh(const Snapshot& s, long long now) {
    return withinWindow(s.connectivityCheckedMs, now);
}

// ---- identidade de uma rede (A04) ----
// O nome apresentado é UTF-8 reconstruído pelo backend e pode colidir ou estar
// vazio; os bytes crus do SSID é que distinguem duas redes. Com NULs dentro, a
// única chave utilizável em texto é o hex.
inline std::string identityKey(const std::string& bytes, const std::string& display) {
    if (bytes.empty()) return display;
    static const char digits[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (unsigned char c : bytes) {
        out += digits[c >> 4];
        out += digits[c & 0x0F];
    }
    return out;
}

inline const Device* findDevice(const Snapshot& s, const std::string& id) {
    if (id.empty()) return nullptr;
    for (const auto& d : s.devices) if (d.id == id) return &d;
    return nullptr;
}

inline const Device* firstDeviceOfType(const Snapshot& s, bool wireless) {
    for (const auto& d : s.devices)
        if (wireless ? isWirelessType(d.type) : isEthernetType(d.type)) return &d;
    return nullptr;
}

inline const std::string& wirelessDeviceId(const Snapshot& s) {
    static const std::string empty;
    const Device* d = firstDeviceOfType(s, true);
    return d ? d->id : empty;
}

inline bool opInProgress(const Operation& o) {
    return o.state == "REQUESTED" || o.state == "IN_PROGRESS";
}

inline const Operation* inProgressOperation(const Snapshot& s, const std::string& kind) {
    for (const auto& o : s.operations)
        if (opInProgress(o) && (kind.empty() || o.kind == kind)) return &o;
    return nullptr;
}

inline const Operation* findOperation(const Snapshot& s, const std::string& opId) {
    if (opId.empty()) return nullptr;
    for (const auto& o : s.operations) if (o.opId == opId) return &o;
    return nullptr;
}

// A operação terminada mais recente, por `started_ms` (não pela ordem do vector):
// um erro antigo não pode continuar na faixa depois de uma tentativa bem-sucedida,
// nem bloquear o campo de password (§4 "última operação", P2).
inline const Operation* lastTerminalOperation(const Snapshot& s) {
    const Operation* last = nullptr;
    for (const auto& o : s.operations) {
        if (opInProgress(o)) continue;
        if (!last || o.startedMs >= last->startedMs) last = &o;
    }
    return last;
}

// Contrato §6: só `AUTH_FAILED` e `SECRETS_REQUIRED` reabrem o pedido de password.
inline bool asksSecretCode(const std::string& code) {
    return code == "AUTH_FAILED" || code == "SECRETS_REQUIRED";
}

// A última operação terminada com erro tipificado.
inline const Operation* lastFailedOperation(const Snapshot& s) {
    const Operation* last = lastTerminalOperation(s);
    return last && last->state == "FAILED" && last->hasError ? last : nullptr;
}

// Contrato §5: uma operação contraditória no mesmo dispositivo é recusada com
// `BUSY` enquanto houver outra em curso — a UI desativa o controlo.
inline bool deviceBusy(const Snapshot& s, const std::string& deviceId) {
    for (const auto& o : s.operations) {
        if (!opInProgress(o)) continue;
        // A identidade da operação é `device_id` (A03); `target` é rótulo humano e já
        // não serve para comparar. Sem `device_id` publicado, `connect` bloqueia o
        // rádio por não se poder provar outro destino.
        if (!deviceId.empty() && !o.deviceId.empty()) {
            if (o.deviceId == deviceId) return true;
            continue;
        }
        if (o.kind == "connect") return true;
    }
    return false;
}

// Etapas reais do NetworkManager traduzidas (`devices[].state` do contrato §3) —
// nunca uma percentagem nem uma contagem inventada.
inline std::string stepText(const std::string& deviceState, bool authenticating) {
    if (authenticating || deviceState == "need-auth") return "autenticação";
    if (deviceState == "prepare") return "a preparar";
    if (deviceState == "config") return "a configurar";
    if (deviceState == "ip-config") return "a obter IP";
    if (deviceState == "activated") return "confirmada";
    if (deviceState == "deactivating") return "a desligar";
    return "em curso";
}

// Vocabulário de `operations[].stage` (A03): quando o backend publica a etapa da
// operação é essa a palavra mostrada — o dispositivo pode estar noutra fase.
inline std::string stageText(const std::string& stage) {
    if (stage == "secrets" || stage == "authorization") return "autenticação";
    if (stage == "associating") return "a associar";
    if (stage == "ip-config") return "a obter IP";
    if (stage == "connectivity") return "a confirmar a Internet";
    if (stage == "activated") return "confirmada";
    if (stage == "deactivating") return "a desligar";
    if (stage == "scan") return "a procurar redes";
    return std::string();
}

inline bool stageAsksSecret(const std::string& stage) {
    return stage == "secrets" || stage == "authorization";
}

inline std::string deviceStateDuring(const Snapshot& s, const Operation* op) {
    if (op && !op->deviceId.empty()) {
        if (const Device* d = findDevice(s, op->deviceId)) return d->state;
    }
    if (const Device* d = findDevice(s, s.activeDeviceId)) return d->state;
    if (op) {
        const std::string& wifi = wirelessDeviceId(s);
        if (const Device* d = findDevice(s, wifi)) {
            if (d->state == "need-auth" || d->state == "prepare" || d->state == "config" ||
                d->state == "ip-config") return d->state;
        }
    }
    for (const auto& d : s.devices) {
        const std::string& state = d.state;
        if (state == "need-auth" || state == "prepare" || state == "config" ||
            state == "ip-config") return state;
    }
    return std::string();
}

// Texto da faixa para uma operação em curso: a etapa da operação primeiro, o estado
// do dispositivo como recurso (as duas fontes nunca se misturam).
inline std::string operationStep(const Snapshot& s, const Operation* op, bool authenticating) {
    if (op) {
        const std::string text = stageText(op->stage);
        if (!text.empty()) return text;
    }
    return stepText(deviceStateDuring(s, op), authenticating);
}

// As três fontes legítimas do pedido de segredo numa operação em curso: a etapa, o
// estado do dispositivo, ou o erro tipificado que o backend lhe anexou. É a única
// maneira de o painel e a derivação do estado dizerem a mesma coisa.
inline bool operationAsksSecret(const Snapshot& s, const Operation* op) {
    if (!op) return false;
    return stageAsksSecret(op->stage) || deviceStateDuring(s, op) == "need-auth" ||
           op->error.code == "SECRETS_REQUIRED";
}

inline std::string securityLabel(const std::string& security) {
    if (security.empty() || security == "open" || security == "--") return "Aberta";
    if (security == "wep") return "WEP";
    if (security == "wpa") return "WPA";
    if (security == "wpa2") return "WPA2";
    if (security == "wpa3") return "WPA3";
    if (security == "enterprise") return "WPA empresarial";
    return "Protegida";
}

inline bool isOpenNetwork(const std::string& security) {
    return security.empty() || security == "open" || security == "--";
}

// ---- derivação do estado global (§4, com precedência de verdade) ----
inline NetState deriveState(const Snapshot& s, long long now = nowMs()) {
    if (!s.available) return NetState::ServiceUnavailable;

    const Device* active = findDevice(s, s.activeDeviceId);
    const bool activated = active && active->state == "activated";
    const std::string internet = !s.activeInternet.empty() ? s.activeInternet : s.connectivity;

    // B02: sem leitura fresca não se afirma ligação nenhuma. `activated` é um facto
    // da interface e continua dito; sem esse facto é UNKNOWN ("a verificar"), que é
    // afirmativo e não "sem redes".
    if (!readingFresh(s, now)) return activated ? NetState::Linked : NetState::Unknown;

    // `CONNECTED` é cumulativo (§2): activated + prova `full` + prova dentro da janela.
    // `LIMITED` só com `limited`/`portal` reportados (§4) — `none`/`unknown` ou prova
    // expirada não são Limited nem Connected: são LINKED.
    if (activated && proofFresh(s, now)) {
        if (internet == "full") return NetState::Connected;
        if (internet == "limited" || internet == "portal") return NetState::Limited;
    }

    const Operation* connect = inProgressOperation(s, "connect");
    const Operation* other = inProgressOperation(s, "");
    if (connect || other) {
        const Operation* op = connect ? connect : other;
        // Uma `connect` a aguardar segredo é AUTHENTICATING; qualquer outra operação
        // em curso é CONNECTING — nunca o contrário (§4).
        return operationAsksSecret(s, op) ? NetState::Authenticating : NetState::Connecting;
    }

    // Ligação local confirmada sem evidência de Internet (ausente, `unknown` ou
    // expirada): a ligação existe, mas `CONNECTED` não se afirma (§1.1 + B02).
    if (activated) return NetState::Linked;

    if (s.wifiScanning) return NetState::Scanning;
    if (lastFailedOperation(s)) return NetState::Failed;
    return NetState::Disconnected;
}

// ---- blocos de apresentação ----
inline void fillStatus(PanelModel& m, const Snapshot& s, NetState state, long long now) {
    m.state = state;
    m.subline = s.activeConnection;
    const Device* active = findDevice(s, s.activeDeviceId);

    switch (state) {
        case NetState::Unknown:
            m.badge = Tone::Neutral; m.headline = "A verificar o estado da rede";
            m.detail = s.observedMs == 0 ? "Ainda sem primeira leitura do serviço de rede"
                                         : "A última leitura do serviço de rede expirou";
            return;
        case NetState::ServiceUnavailable:
            m.badge = Tone::Error; m.headline = "O NetworkManager não está acessível";
            m.detail = "Sem serviço de rede do sistema"; return;
        case NetState::Connected:
            m.badge = Tone::Link; m.headline = "Ligado"; break;
        case NetState::Linked:
            m.badge = Tone::Warning; m.headline = "Ligado · Internet não confirmada";
            m.evidence = proofFresh(s, now)
                ? "Ligação local confirmada; a Internet não foi reportada"
                : "Ligação local confirmada; prova de Internet desactualizada";
            break;
        case NetState::Limited:
            m.badge = Tone::Warning;
            m.headline = s.activeInternet == "portal" ? "Portal de autenticação" : "Ligação limitada";
            break;
        case NetState::Connecting:
            m.badge = Tone::Progress; m.headline = "A ligar"; break;
        case NetState::Authenticating:
            m.badge = Tone::Progress; m.headline = "Autenticação necessária"; break;
        case NetState::Scanning:
            m.badge = Tone::Neutral; m.headline = "À procura de redes"; break;
        case NetState::Failed:
            m.badge = Tone::Error; m.headline = "Sem ligação"; break;
        case NetState::Disconnected:
            m.badge = Tone::Neutral; m.headline = "Sem ligação"; break;
    }

    if (!active) return;
    std::string detail;
    if (!active->iface.empty()) detail = active->iface;
    if (!active->ip4.empty()) detail += (detail.empty() ? "" : "  ·  ") + active->ip4;
    if (!active->gateway.empty())
        detail += (detail.empty() ? std::string() : std::string("  ·  ")) +
                  "gateway " + active->gateway;
    m.detail = detail;
    const std::string kind = isWirelessType(active->type) ? "Wi-Fi"
                            : isEthernetType(active->type) ? "Cabo" : active->type;
    m.subline = s.activeConnection.empty() ? kind : kind + ": " + s.activeConnection;
    if (state == NetState::Limited && !s.internetEvidence.empty())
        m.evidence = "Prova: " + s.internetEvidence;
}

// O perfil guardado relaciona-se pela identidade do SSID (A04). A segurança é
// critério de igualdade quando o perfil a reporta; um perfil sem segurança
// publicada continua a ser o melhor candidato, porque é o que o NM activaria.
inline const KnownProfile* knownFor(const Snapshot& s, const std::string& identity,
                                    const std::string& security) {
    const KnownProfile* loose = nullptr;
    for (const auto& k : s.known) {
        if (identityKey(k.ssidBytes, k.ssid) != identity) continue;
        if (k.security == security) return &k;
        if (!loose && (k.security.empty() || k.security == "unknown")) loose = &k;
    }
    return loose;
}

inline void fillWifiSection(PanelModel& m, const Snapshot& s, NetState state) {
    Section wifi;
    wifi.label = "Wi-Fi";
    // Sem rádio a lista não existe, mas o painel TEM de o dizer: esconder a secção
    // deixaria o utilizador sem saber se falta hardware ou se o painel falhou.
    if (!s.wifiSupported) {
        wifi.visible = true;
        wifi.hasToggle = false;
        wifi.emptyMessage = "Nenhum adaptador Wi-Fi detetado.";
        m.wifi = wifi;
        return;
    }

    wifi.visible = true;
    wifi.hasToggle = true;
    wifi.toggleOn = s.wifiEnabled;
    const std::string deviceId = wirelessDeviceId(s);
    const bool radioOff = !s.wifiEnabled;
    const bool busy = deviceBusy(s, deviceId);
    wifi.toggleEnabled = !busy;
    wifi.emptyMessage = "Nenhuma rede Wi-Fi encontrada.";
    if (radioOff) wifi.emptyMessage = "Ligue o Wi-Fi para ver as redes";
    else if (s.networks.empty() && s.wifiScanning) wifi.emptyMessage = "A procurar redes";

    // Um SSID pode ter vários APs (mesh/roaming): uma linha por identidade, com o
    // sinal do melhor AP e a contagem. A identidade são os bytes do SSID (A04) — o
    // nome apresentado colide e pode estar vazio — e só se agrupam APs com a mesma
    // segurança, porque é a segurança que diz qual segredo pede.
    struct Group {
        std::string identity;               // hex dos bytes, ou o nome quando não há bytes
        std::string ssid;
        const Network* best = nullptr;
        int count = 0;
        bool inUse = false;
    };
    std::vector<Group> groups;
    for (const auto& n : s.networks) {
        const std::string identity = identityKey(n.ssidBytes, n.ssid);
        auto it = std::find_if(groups.begin(), groups.end(), [&](const Group& g) {
            return g.identity == identity && g.best->security == n.security;
        });
        if (it == groups.end()) {
            groups.push_back(Group{identity, n.ssid, &n, 1, n.inUse});
            continue;
        }
        ++it->count;
        it->inUse = it->inUse || n.inUse;
        const int lhs = n.hasSignal ? n.signal : -1;
        const int rhs = it->best->hasSignal ? it->best->signal : -1;
        if (lhs > rhs) it->best = &n;
    }

    std::vector<std::string> attached;      // perfis já mostrados numa linha ao alcance
    for (const auto& g : groups) {
        const Network& n = *g.best;
        Row row;
        // A chave leva a segurança: o mesmo SSID com WPA2 e WPA3 são duas linhas e
        // precisam de dois focos/hit-tests distintos (A04).
        row.key = "wifi:" + g.identity + ":" + n.security;
        row.ssid = g.ssid;
        row.ssidBytes = n.ssidBytes;
        const KnownProfile* profile = knownFor(s, g.identity, n.security);
        if (profile) attached.push_back(profile->profilePath);
        row.profilePath = profile ? profile->profilePath : std::string();
        row.deviceId = n.deviceId.empty() ? wirelessDeviceId(s) : n.deviceId;
        row.title = g.ssid.empty() ? "(oculta)" : g.ssid;
        row.bars = signalBucket(n.signal, n.hasSignal);
        row.hasBars = true;
        if (n.hasSignal) row.right = std::to_string(n.signal) + "%";
        row.inUse = g.inUse;
        row.needsSecret = !isOpenNetwork(n.security) && row.profilePath.empty();
        std::string sub = securityLabel(n.security);
        if (!n.band.empty()) sub += "  ·  " + n.band + " GHz";
        if (g.count > 1) sub += "  ·  " + std::to_string(g.count) + " APs";
        if (!row.profilePath.empty()) sub += "  ·  guardada";
        if (row.inUse) sub = "Ligada  ·  " + sub;
        row.subtitle = sub;
        row.tone = row.inUse ? Tone::Link : Tone::Neutral;

        // Ligável quando há identidade: uma rede oculta (bytes sem nome) liga-se
        // pelos bytes; um SSID vazio a dois bytes não é rede nenhuma.
        row.canConnect = !g.identity.empty() && !row.inUse && !radioOff && !busy;
        row.canDisconnect = row.inUse && !busy &&
            (state == NetState::Connected || state == NetState::Linked ||
             state == NetState::Limited || state == NetState::Connecting ||
             state == NetState::Authenticating);
        row.canForget = !row.profilePath.empty() && !busy;
        if (!row.canConnect && !row.inUse) {
            row.enabled = false;
            row.disabledReason = radioOff ? "Rádio Wi-Fi desligado"
                               : busy ? "Há uma operação em curso" : "";
        }
        if (row.inUse && !row.canDisconnect) {
            row.busy = busy;
            if (busy) row.disabledReason = "Há uma operação em curso";
        }
        if (n.hasError && !n.error.message.empty()) {
            row.subtitle = n.error.message;
            row.tone = Tone::Error;
        }
        wifi.rows.push_back(row);
    }

    // Perfis guardados que não estão ao alcance: continuam consultáveis e podem
    // ser esquecidos sem esperar que o rádio os veja. A relação é por caminho do
    // perfil já anexado (A04), não por nome — dois perfis com o mesmo rótulo são
    // linhas distintas.
    for (const auto& k : s.known) {
        if (std::find(attached.begin(), attached.end(), k.profilePath) != attached.end())
            continue;
        Row row;
        row.key = "known:" + k.profilePath;
        row.profilePath = k.profilePath;
        row.ssid = k.ssid;
        row.ssidBytes = k.ssidBytes;
        row.deviceId = wirelessDeviceId(s);
        row.title = k.ssid.empty() ? "(oculta)" : k.ssid;
        row.subtitle = "Guardada  ·  fora de alcance";
        row.canForget = !busy;
        row.enabled = true;
        row.busy = busy;
        wifi.rows.push_back(row);
    }

    // Ordem é apresentação (o contrato não ordena): ligada, guardadas, resto.
    std::stable_sort(wifi.rows.begin(), wifi.rows.end(), [](const Row& a, const Row& b) {
        if (a.inUse != b.inUse) return a.inUse;
        if (!a.profilePath.empty() != !b.profilePath.empty()) return !a.profilePath.empty();
        if (a.needsSecret != b.needsSecret) return !a.needsSecret;
        return false;
    });
    m.wifi = wifi;
}

inline void fillEthernetSection(PanelModel& m, const Snapshot& s) {
    Section eth;
    eth.label = "Cabo";
    for (const auto& d : s.devices) {
        if (!isEthernetType(d.type)) continue;
        Row row;
        row.key = "dev:" + d.id;
        row.deviceId = d.id;                   // alvo literal de "Desligar" (A03)
        row.title = d.connection.empty() ? d.id : d.connection;
        std::string detail;
        if (!d.iface.empty()) detail = d.iface;
        if (!d.ip4.empty()) detail += (detail.empty() ? "" : "  ·  ") + d.ip4;
        row.subtitle = detail;
        row.inUse = s.hasActive && s.activeDeviceId == d.id;
        if (row.inUse) row.tone = Tone::Link;
        if (d.state == "unavailable") row.subtitle = "Sem cabo";
        else if (d.state == "unmanaged") row.subtitle = "Não gerida pelo NetworkManager";
        else if (d.state == "disconnected") row.subtitle = "Desligada";
        else if (d.state == "need-auth") row.subtitle = "Autenticação necessária";
        else if (d.state == "failed") row.subtitle = "Falha no dispositivo";
        const bool busy = deviceBusy(s, d.id);
        row.busy = busy;
        row.enabled = !busy;
        row.canDisconnect = row.inUse && !busy;
        if (busy) row.disabledReason = "Há uma operação em curso neste dispositivo";
        eth.rows.push_back(row);
    }
    eth.visible = !eth.rows.empty();
    m.ethernet = eth;
}

inline std::string knownNameFor(const Snapshot& s, const std::string& profilePath) {
    for (const auto& k : s.known) if (k.profilePath == profilePath) return k.ssid;
    return std::string();
}

// Rótulo humano da operação (A03): `ssid` quando o backend o publica, `target`
// como recurso. `target` nunca é tratado como SSID para enviar ao NM.
inline std::string operationLabel(const Snapshot& s, const Operation& op) {
    if (!op.ssid.empty()) return op.ssid;
    if (op.kind == "forget") return knownNameFor(s, op.target);
    return op.target;
}

// Encabezamento da faixa: o verbo sai do `kind`, nunca de uma suposição sobre o
// destino — um caminho de perfil não é um nome de rede.
inline std::string operationHeading(const Snapshot& s, const Operation& op) {
    const std::string name = operationLabel(s, op);
    if (op.kind == "scan") return "A procurar redes";
    if (op.kind == "set_wifi_enabled")
        return op.target == "disabled" ? "A desligar o Wi-Fi" : "A ligar o Wi-Fi";
    if (op.kind == "forget") return name.empty() ? "A esquecer a rede guardada" : "A esquecer " + name;
    if (op.kind == "disconnect") return name.empty() ? "A desligar" : "A desligar " + name;
    return name.empty() ? "A ligar" : "A ligar a " + name;
}

inline void fillBanner(PanelModel& m, const Snapshot& s, NetState state) {
    Banner banner;
    const Operation* inProgress = inProgressOperation(s, "");
    const Operation* failed = lastFailedOperation(s);
    if (inProgress) {
        banner.visible = true;
        banner.tone = Tone::Progress;
        banner.text = operationHeading(s, *inProgress) + "  ·  " +
                      operationStep(s, inProgress, state == NetState::Authenticating);
        banner.action = "cancel";
        banner.opId = inProgress->opId;
        banner.target = operationLabel(s, *inProgress);
    } else if (failed) {
        // O erro vai na faixa; o badge continua a dizer a verdade sobre o link.
        banner.visible = true;
        banner.tone = Tone::Error;
        banner.text = failed->error.message.empty() ? "A operação falhou" : failed->error.message;
        banner.action = failed->error.retryable ? "retry" : "";
        banner.opId = failed->opId;
        banner.target = operationLabel(s, *failed);
        banner.detail = failed->error.code;
        if (!failed->error.detail.empty())
            banner.detail += banner.detail.empty() ? failed->error.detail
                                                   : "  ·  " + failed->error.detail;
    }
    m.banner = banner;
}

// Bytes do SSID a enviar ao NM para uma rede conhecida pelo nome (A04): os bytes
// publicados pela rede ao alcance, depois os do perfil guardado, e só em último
// recurso o próprio nome — que foi reconstruído a partir desses bytes.
inline std::string ssidBytesFor(const Snapshot& s, const std::string& label) {
    if (label.empty()) return std::string();
    for (const auto& n : s.networks)
        if (n.ssid == label && !n.ssidBytes.empty()) return n.ssidBytes;
    for (const auto& k : s.known)
        if (k.ssid == label && !k.ssidBytes.empty()) return k.ssidBytes;
    return label;
}

// Contrato §6: `AUTH_FAILED` e `SECRETS_REQUIRED` são os únicos que podem reabrir
// o pedido de password. A UI não abre o campo por iniciativa própria.
// `dismissedSsid`: o utilizador dispensou o pedido dessa rede com "Cancelar"; sem
// operação em curso o campo não ressurge à mesma hora, porque um botão que não
// produz efeito é uma mentira sobre o estado.
inline void fillCredentials(PanelModel& m, const Snapshot& s, NetState state, long long now,
                            const std::string& dismissedSsid) {
    Credentials c;
    // B02: com a leitura obsoleta não se pede nem se mantém um segredo em aberto —
    // escrever sobre evidência velha liga-se à rede errada.
    if (!readingFresh(s, now)) { m.credentials = c; return; }

    const Operation* connect = inProgressOperation(s, "connect");
    const Operation* failed = lastFailedOperation(s);
    const bool failedAsks = failed && failed->kind == "connect" &&
                            failed->hasError && asksSecretCode(failed->error.code);
    const Operation* source = connect ? connect : (failedAsks ? failed : nullptr);

    const Network* target = nullptr;
    if (source) {
        const std::string label = operationLabel(s, *source);
        for (const auto& n : s.networks) {
            if (!n.hasError || !asksSecretCode(n.error.code)) continue;
            if (label.empty() || n.ssid == label) { target = &n; break; }
        }
    }
    const bool asking = state == NetState::Authenticating;
    // Só três motivos abrem o campo: o estado a pedir o segredo, a rede a reportar o
    // erro, ou a última operação terminal com esse erro. Uma ligação a meio de um
    // `associating` não é motivo nenhum — abrir o campo seria mentir sobre a etapa.
    if (!asking && !target && !failedAsks) { m.credentials = c; return; }

    c.visible = true;
    c.ssid = target ? target->ssid : (source ? operationLabel(s, *source) : std::string());
    // Sem operação em curso o "Cancelar" é uma dispensa: o pedido não volta a abrir
    // para a mesma rede nesta leitura.
    if (!connect && !dismissedSsid.empty() && c.ssid == dismissedSsid) {
        m.credentials = Credentials {};
        return;
    }
    c.ssidBytes = target && !target->ssidBytes.empty() ? target->ssidBytes
                                                      : ssidBytesFor(s, c.ssid);
    c.opId = connect ? connect->opId : std::string();
    if (source && !source->deviceId.empty()) c.deviceId = source->deviceId;
    else if (target && !target->deviceId.empty()) c.deviceId = target->deviceId;
    else c.deviceId = wirelessDeviceId(s);
    if (c.deviceId.empty()) c.deviceId = s.activeDeviceId;
    c.prompt = c.ssid.empty() ? "Esta rede precisa de credenciais" : "Palavra-passe de " + c.ssid;
    // O campo é editável enquanto é precisamente o que o NetworkManager pede (etapa
    // `secrets`/`authorization`, `need-auth`, ou o erro `SECRETS_REQUIRED`); noutra
    // etapa em curso não se escreve por cima de uma operação em andamento (P3).
    c.busy = connect != nullptr && !operationAsksSecret(s, connect);
    // Mensagem específica: "autenticação falhou" não diz ao utilizador o que fazer.
    const std::string code = target ? target->error.code : (failedAsks ? failed->error.code : std::string());
    if (code == "AUTH_FAILED") c.errorText = "Palavra-passe incorreta. Tenta outra vez.";
    else if (code == "SECRETS_REQUIRED") c.errorText = "Esta rede precisa de uma palavra-passe.";
    else if (target && !target->error.message.empty()) c.errorText = target->error.message;
    else if (failedAsks && !failed->error.message.empty()) c.errorText = failed->error.message;
    m.credentials = c;
}

inline PanelModel derive(const Snapshot& s, long long now = nowMs(),
                         const std::string& dismissedSsid = std::string()) {
    PanelModel m;
    m.hasSnapshot = true;
    m.seq = s.seq;
    const NetState state = deriveState(s, now);
    fillStatus(m, s, state, now);
    fillWifiSection(m, s, state);
    fillEthernetSection(m, s);
    fillBanner(m, s, state);
    fillCredentials(m, s, state, now, dismissedSsid);
    m.scanning = s.wifiScanning;
    // Um connect confirmado sem perfil guardado é um sucesso parcial: dizer a verdade.
    const Operation* last = lastTerminalOperation(s);
    if (last && last->kind == "connect" && last->state == "CONFIRMED" && !last->profileSaved)
        m.notice = "Ligado, mas o perfil não ficou guardado (falta autorização do sistema).";
    const bool busy = deviceBusy(s, wirelessDeviceId(s));
    m.scanActionReason = !s.wifiSupported ? "Sem hardware Wi-Fi"
                          : !s.wifiEnabled ? "Rádio Wi-Fi desligado"
                          : m.scanning ? "Já à procura"
                          : busy ? "Há uma operação em curso" : "";
    m.footer = "Tab: foco  ·  setas: navegar  ·  Enter: ligar  ·  Delete: desligar  ·  Esc: fechar";
    return m;
}

// ---- guarda de sequêndia (contrato §5: respostas atrasadas não repõem estado) ----
class SeqGuard {
    unsigned long long last_ = 0;
    bool seen_ = false;
public:
    bool apply(const Snapshot& s) {
        if (seen_ && s.seq <= last_) return false;
        seen_ = true;
        last_ = s.seq;
        return true;
    }
    unsigned long long last() const { return seen_ ? last_ : 0; }
    void reset() { last_ = 0; seen_ = false; }
};

// ---- ícone da barra: a mesma função pura para painel e barra ----
// Nota de integração: os nomes dos enumeradores evitam `None`/`Failure`, que são
// `#define` do Xlib — este header é incluído pela barra, que inclui X11.
inline nigor_network_icon::State deriveIcon(const PanelModel& m) {
    using namespace nigor_network_icon;
    const bool serviceUp = m.hasSnapshot && m.state != NetState::ServiceUnavailable &&
                           m.state != NetState::Unknown;
    Phase phase = Phase::Stable;
    if (m.state == NetState::Connecting || m.state == NetState::Authenticating)
        phase = Phase::Progress;
    else if (m.state == NetState::Limited) phase = Phase::Restricted;
    // LINKED é restrição também para a barra: há ligação local, não há prova de
    // Internet; o glifo limpo afirmaria mais do que o painel afirma.
    else if (m.state == NetState::Linked) phase = Phase::Restricted;
    else if (m.state == NetState::Failed) phase = Phase::Failed;

    Transport transport = Transport::Absent;
    int bucket = 0;
    const bool linked = m.state == NetState::Connected || m.state == NetState::Limited ||
                        m.state == NetState::Linked;
    if (linked) {
        for (const auto& r : m.ethernet.rows) if (r.inUse) transport = Transport::Wired;
        if (transport == Transport::Absent)
            for (const auto& r : m.wifi.rows)
                if (r.inUse) { transport = Transport::Wireless; bucket = r.bars; break; }
    }
    return state(serviceUp, transport, bucket, phase);
}

}  // namespace nigor_net_view

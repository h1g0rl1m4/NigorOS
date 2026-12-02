// security_common.h — leitura do CyberSafe partilhada pela barra, pelo painel
// (nigor-security) e pelo Centro de Segurança (nigor-security-center).
//
// Os dados vêm SÓ do adaptador oficial third_party/cybersafe/include/cybersafe/nigor.hpp
// (que chama /usr/bin/cybersafe-nigor-status e /usr/bin/cybersafe-linux-update).
// Aqui só há texto PT-PT e as regras de apresentação do NigorOS:
//   · «Proteção completa» só quando cybersafe::fullyProtected() o diz;
//   · motor desconhecido nunca aparece como ativo;
//   · análise inconclusiva, com falhas ou ameaças nunca aparece como limpa.
//
// Incluir ANTES de qualquer cabeçalho X11: Xlib define `Status` como macro.
#pragma once

#include <cybersafe/nigor.hpp>

#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <set>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace nigor_security {

namespace cs = cybersafe;

enum class Tone { Neutral, Good, Warn, Bad };

// "2026-11-14T00:27:45.287Z" (UTC) -> "14/11 00:27" na hora local; outro formato passa tal como vem.
inline std::string localTime(const std::string& iso) {
    std::tm t{};
    if (std::sscanf(iso.c_str(), "%d-%d-%dT%d:%d:%d", &t.tm_year, &t.tm_mon, &t.tm_mday,
                    &t.tm_hour, &t.tm_min, &t.tm_sec) != 6)
        return iso;
    t.tm_year -= 1900;
    t.tm_mon -= 1;
    const time_t when = timegm(&t);
    std::tm local{};
    localtime_r(&when, &local);
    char text[32];
    std::strftime(text, sizeof text, "%d/%m %H:%M", &local);
    return text;
}

// O título curto do estado. cybersafe::toText(Safe) diz «Protegido» mesmo com a
// monitorização desligada; aqui «protegido» exige fullyProtected().
inline std::string headline(const cs::Status& s) {
    if (cs::fullyProtected(s)) return "Proteção completa";
    if (s.serviceRunning == false) return "Proteção inativa";   // serviço parado: nunca «protegido»
    if (s.monitoringEnabled != true) return "Monitorização desligada";
    if (s.protection == cs::ProtectionStatus::Safe) return "Proteção incompleta";
    // Sem resposta clara do motor: «Estado não verificado» em vez de «Estado desconhecido».
    if (s.protection != cs::ProtectionStatus::Safe && s.protection != cs::ProtectionStatus::Attention &&
        s.protection != cs::ProtectionStatus::Critical && s.protection != cs::ProtectionStatus::Degraded)
        return "Estado não verificado";
    return cs::toText(s.protection);
}

inline int enginesActive(const cs::Status& s) {
    int n = 0;
    for (const cs::Engine* e : {&s.engines.clamav, &s.engines.yara, &s.engines.hashDb, &s.engines.native})
        n += e->state == cs::EngineState::Active;
    return n;
}

// Uma frase que explica o título (porque não é proteção completa).
inline std::string detail(const cs::Status& s) {
    if (cs::fullyProtected(s)) return "Serviço, monitorização e os quatro motores ativos.";
    if (s.serviceRunning == false) return "O CyberSafe não está a analisar este computador.";
    if (s.monitoringEnabled != true) return "O CyberSafe não está a vigiar este computador em tempo real.";
    const int active = enginesActive(s);
    if (active < 4) return std::to_string(4 - active) + " de 4 motores sem estar ativos.";
    return "Estado indicado pelo CyberSafe.";
}

inline Tone tone(const cs::Result<cs::Status>& r) {
    if (!r.ok()) return Tone::Bad;
    const cs::Status& s = *r.value;
    if (cs::fullyProtected(s)) return Tone::Good;
    if (s.serviceRunning != true || s.protection == cs::ProtectionStatus::Critical) return Tone::Bad;
    for (const cs::Engine* e : {&s.engines.clamav, &s.engines.yara, &s.engines.hashDb, &s.engines.native})
        if (e->state == cs::EngineState::Error) return Tone::Bad;
    return Tone::Warn;
}

inline Tone engineTone(const cs::Engine& e) {
    switch (e.state) {
        case cs::EngineState::Active: return Tone::Good;
        case cs::EngineState::Error: return Tone::Bad;
        case cs::EngineState::Unknown: return Tone::Neutral;
        default: return Tone::Warn;
    }
}

inline std::string serviceText(std::optional<bool> v) {
    return v == true ? "a responder" : v == false ? "parado" : "desconhecido";
}
inline std::string monitoringText(std::optional<bool> v) {
    return v == true ? "ligada" : v == false ? "desligada" : "desconhecida";
}

inline std::string count(int64_t n, const char* one, const char* many) {
    return std::to_string(n) + " " + (n == 1 ? one : many);
}
// "4 analisados · 0 falhas · 4 inconclusivos · 0 ameaças" (contagens ausentes ficam de fora).
inline std::string scanCounts(const cs::ScanSummary& s) {
    std::string out;
    auto add = [&out](std::optional<int64_t> n, const char* one, const char* many) {
        if (!n) return;
        if (!out.empty()) out += " · ";
        out += count(*n, one, many);
    };
    add(s.filesAnalyzed, "analisado", "analisados");
    add(s.filesFailed, "falha", "falhas");
    add(s.filesInconclusive, "inconclusivo", "inconclusivos");
    add(s.threatsFound, "ameaça", "ameaças");
    return out;
}
inline Tone scanTone(const cs::ScanSummary& s) {
    if (s.threatsFound.value_or(0) > 0 || s.status == cs::ScanStatus::Failed) return Tone::Bad;
    return s.clean() ? Tone::Good : Tone::Warn;
}

inline std::string alertLabel(const std::string& type) {
    if (type == "threat.detected") return "Ameaça detetada";
    if (type == "quarantine.failed") return "Quarentena falhou";
    if (type == "process.blocked") return "Processo bloqueado";
    return type;   // tipo novo do contrato: mostrado tal como vem
}
inline std::string severityLabel(const std::optional<std::string>& s) {
    if (!s) return "gravidade desconhecida";
    if (*s == "low") return "baixa";
    if (*s == "medium") return "média";
    if (*s == "high") return "alta";
    if (*s == "critical") return "crítica";
    return *s;
}

inline std::string updateText(const cs::UpdateStatus& u) {
    switch (u.state) {
        case cs::UpdateState::Available: return "Nova versão disponível: " + u.available.value_or("?");
        case cs::UpdateState::UpToDate: return "Atualizado (" + u.installed.value_or("?") + ")";
        case cs::UpdateState::NotConfigured: return "Canal de atualizações não configurado";
        case cs::UpdateState::NoRelease: return "Sem versões publicadas no canal";
        case cs::UpdateState::DowngradeRefused: return "Versão do canal mais antiga (recusada)";
        case cs::UpdateState::Invalid: return "Manifesto inválido ou assinatura recusada";
        case cs::UpdateState::Error: return "Não foi possível consultar o canal";
        default: return "Estado das atualizações desconhecido";
    }
}

// Cache da última verificação de atualizações (o contrato pede no máximo uma
// consulta ao canal a cada 6 h fora do Centro de Segurança). Guarda o JSON que o
// próprio cybersafe-linux-update devolveu; nada é inventado.
inline std::string updateCachePath() {
    const char* xdg = std::getenv("XDG_CACHE_HOME");
    const char* home = std::getenv("HOME");
    const std::string base = xdg && *xdg == '/' ? xdg : std::string(home ? home : "") + "/.cache";
    return base + "/nigor/cybersafe-update.json";
}
inline void saveUpdateCache(const std::string& json) {
    const std::string path = updateCachePath();
    const std::string dir = path.substr(0, path.rfind('/'));
    mkdir(dir.substr(0, dir.rfind('/')).c_str(), 0700);
    mkdir(dir.c_str(), 0700);
    const std::string tmp = path + ".tmp";
    if (FILE* f = std::fopen(tmp.c_str(), "w")) {
        const bool ok = std::fwrite(json.data(), 1, json.size(), f) == json.size();
        if (std::fclose(f) == 0 && ok) std::rename(tmp.c_str(), path.c_str());
        else unlink(tmp.c_str());
    }
}
// Devolve o JSON guardado se tiver menos de maxAgeSeconds.
inline std::optional<std::string> loadUpdateCache(long maxAgeSeconds) {
    const std::string path = updateCachePath();
    struct stat st{};
    if (stat(path.c_str(), &st) != 0 || time(nullptr) - st.st_mtime > maxAgeSeconds) return std::nullopt;
    FILE* f = std::fopen(path.c_str(), "r");
    if (!f) return std::nullopt;
    std::string out;
    char buf[4096];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0 && out.size() < (1 << 20)) out.append(buf, n);
    std::fclose(f);
    return out;
}
// Edição Nigor: cybersafe-nigor-update; a edição Linux genérica só tem cybersafe-linux-update.
inline std::string updateBinary() {
    static const char* nigor = "/usr/bin/cybersafe-nigor-update";
    return access(nigor, X_OK) == 0 ? nigor : cs::ClientConfig{}.updateBinary;
}
// Consulta o canal (bloqueia até ao timeout do adaptador: chamar numa thread de trabalho).
inline cs::Result<cs::UpdateStatus> checkUpdates(const cs::ClientConfig& cfg) {
    const auto p = cs::runProcess({cfg.updateBinary, "check"}, std::chrono::seconds(65));
    if (p.spawnFailed) return {std::nullopt, {cs::ErrorKind::NotInstalled, "Atualizador CyberSafe não instalado."}};
    if (p.timedOut) return {std::nullopt, {cs::ErrorKind::Timeout, "O atualizador não respondeu a tempo."}};
    auto r = cs::parseUpdate(p.out);
    // Só o atualizador oficial alimenta a cache (os ensaios com --update-binary não).
    if (r.ok() && cfg.updateBinary == updateBinary()) saveUpdateCache(p.out);
    return r;
}

// Lança um programa fora da sessão do chamador (duplo fork, setsid, sem shell).
inline void spawnDetached(const std::vector<std::string>& argv) {
    if (argv.empty() || argv[0].empty() || argv[0][0] != '/') return;
    const pid_t pid = fork();
    if (pid == 0) {
        setsid();
        if (fork() == 0) {
            std::vector<char*> args;
            for (const std::string& a : argv) args.push_back(const_cast<char*>(a.c_str()));
            args.push_back(nullptr);
            const int null = open("/dev/null", O_RDWR);
            if (null >= 0) { dup2(null, 0); dup2(null, 1); dup2(null, 2); }
            execv(args[0], args.data());
            _exit(127);
        }
        _exit(0);
    }
    if (pid > 0) waitpid(pid, nullptr, 0);
}

// ── Serviço desligado ≠ problema ──
// Sem resposta porque o serviço não corre (app fechada, unidade parada): a barra
// mostra um anel apagado em vez do ponto vermelho. Nunca é «protegido».
inline bool offline(const cs::Result<cs::Status>& r) {
    if (!r.ok()) return r.error.kind == cs::ErrorKind::Offline;
    return r.value->serviceRunning == false;
}

// ── Avisos (servidor de notificações do NigorOS, via notify-send) ──
struct Notice { std::string summary, body; bool critical = false; };
inline std::optional<Notice> notice(const cs::Alert& a) {
    const bool crit = a.severity == "critical" || a.severity == "high";
    if (a.type == "threat.detected")
        return Notice{"Ameaça detetada", "O CyberSafe encontrou uma ameaça. Abra o Centro de Segurança para ver o ficheiro e o que foi feito.", true};
    if (a.type == "quarantine.failed")
        return Notice{"Quarentena falhou", "Um ficheiro perigoso não pôde ser isolado e continua no sítio. Veja os detalhes no Centro de Segurança.", true};
    if (a.type == "quarantine.added")
        return Notice{"Ficheiro isolado", "Um ficheiro perigoso foi colocado em quarentena.", false};
    if (a.type == "process.blocked")
        return Notice{"Processo bloqueado", "O CyberSafe bloqueou um processo suspeito.", crit};
    return std::nullopt;   // eventos de rotina não incomodam o utilizador
}
// Só alertas que apareceram DEPOIS da primeira leitura: o que já lá estava não volta a ser anunciado.
class AlertTracker {
  public:
    std::vector<cs::Alert> fresh(const cs::Status& s) {
        std::vector<cs::Alert> out;
        for (const cs::Alert& a : s.alerts) {
            const std::string key = a.type + "|" + a.timestamp.value_or("") + "|" + a.severity.value_or("");
            if (seen_.insert(key).second && primed_) out.push_back(a);
        }
        primed_ = true;
        return out;
    }
  private:
    bool primed_ = false;
    std::set<std::string> seen_;
};
// A janela da app CyberSafe (processo principal do Electron, sem argumentos) já
// envia os seus avisos; com ela aberta o NigorOS não repete.
inline bool appWindowOpen() {
    // Edição Nigor e edição Linux genérica (o executável tem o mesmo nome nas duas).
    static const std::string apps[] = {"/opt/cybersafe-assistant-nigor/cybersafe-assistant-linux-lite",
                                       "/opt/cybersafe-assistant-linux-lite/cybersafe-assistant-linux-lite"};
    DIR* d = opendir("/proc");
    if (!d) return false;
    bool found = false;
    while (dirent* e = readdir(d)) {
        if (!std::isdigit(static_cast<unsigned char>(e->d_name[0]))) continue;
        FILE* f = std::fopen(("/proc/" + std::string(e->d_name) + "/cmdline").c_str(), "r");
        if (!f) continue;
        char buf[256];
        const size_t n = std::fread(buf, 1, sizeof buf, f);
        std::fclose(f);
        // cmdline = "caminho\0" e nada mais
        for (const auto& app : apps)
            if (n == app.size() + 1 && !std::memcmp(buf, app.c_str(), app.size() + 1)) found = true;
        if (found) break;
    }
    closedir(d);
    return found;
}
// Lança o aviso; clicar abre o Centro de Segurança. Os textos vão como argumentos
// posicionais do sh (nunca interpolados no comando).
inline void notify(const Notice& n, const std::string& center) {
    if (access("/usr/bin/notify-send", X_OK) != 0) return;
    spawnDetached({"/bin/sh", "-c",
                   "r=$(/usr/bin/notify-send -w -a CyberSafe -u \"$1\" -A default='Abrir o Centro de Segurança' \"$2\" \"$3\"); "
                   "[ \"$r\" = default ] && exec \"$4\"",
                   "nigor-security-notify", n.critical ? "critical" : "normal", n.summary, n.body, center});
}

// ── Serviço de utilizador cybersafe-linux.service ──
// Só corre depois do login (unidade de utilizador): nada aqui protege antes disso.
constexpr const char* kUnit = "cybersafe-linux.service";
struct UnitState { bool known = false, installed = false, enabledAtLogin = false, active = false; };
inline UnitState parseUnitState(const std::string& enabledOut, int enabledCode, const std::string& activeOut) {
    UnitState u;
    const auto first = [](const std::string& s) { return s.substr(0, s.find_first_of("\r\n")); };
    const std::string en = first(enabledOut), ac = first(activeOut);
    u.known = !en.empty();
    u.installed = u.known && en != "not-found";
    u.enabledAtLogin = enabledCode == 0 && (en == "enabled" || en == "enabled-runtime");
    u.active = ac == "active" || ac == "activating" || ac == "reloading";
    return u;
}
inline UnitState unitState() {
    const auto en = cs::runProcess({"/usr/bin/systemctl", "--user", "is-enabled", kUnit}, std::chrono::seconds(5));
    const auto ac = cs::runProcess({"/usr/bin/systemctl", "--user", "is-active", kUnit}, std::chrono::seconds(5));
    if (en.spawnFailed || en.timedOut) return {};
    return parseUnitState(en.out, en.exitCode, ac.out);
}
// Mudança pedida pelo utilizador num botão; devolve o texto do erro, vazio se correu bem.
inline std::string setUnit(const std::vector<std::string>& verb) {
    std::vector<std::string> argv{"/usr/bin/systemctl", "--user"};
    argv.insert(argv.end(), verb.begin(), verb.end());
    argv.push_back(kUnit);
    const auto p = cs::runProcess(argv, std::chrono::seconds(20));
    if (p.spawnFailed) return "systemctl não está disponível.";
    if (p.timedOut) return "O systemd não respondeu a tempo.";
    if (p.exitCode != 0) return p.err.empty() ? "O systemd recusou o pedido." : p.err.substr(0, p.err.find('\n'));
    return {};
}

// O Centro de Segurança instalado; NIGOR_SECURITY_CENTER só para ensaios antes de instalar.
inline std::string centerBinary() {
    const char* test = std::getenv("NIGOR_SECURITY_CENTER");
    return test && *test == '/' ? test : "/nigor/bin/nigor-security-center";
}

}  // namespace nigor_security

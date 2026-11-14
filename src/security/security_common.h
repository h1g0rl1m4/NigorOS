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

#include <cstdio>
#include <ctime>
#include <fcntl.h>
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
    if (s.serviceRunning == false) return "Serviço CyberSafe parado";
    if (s.monitoringEnabled != true) return "Monitorização desligada";
    if (s.protection == cs::ProtectionStatus::Safe) return "Proteção incompleta";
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
// Consulta o canal (bloqueia até ao timeout do adaptador: chamar numa thread de trabalho).
inline cs::Result<cs::UpdateStatus> checkUpdates(const cs::ClientConfig& cfg) {
    const auto p = cs::runProcess({cfg.updateBinary, "check"}, cfg.statusTimeout);
    if (p.spawnFailed) return {std::nullopt, {cs::ErrorKind::NotInstalled, "Atualizador Linux não instalado."}};
    if (p.timedOut) return {std::nullopt, {cs::ErrorKind::Timeout, "O atualizador não respondeu a tempo."}};
    auto r = cs::parseUpdate(p.out);
    // Só o atualizador oficial alimenta a cache (os ensaios com --update-binary não).
    if (r.ok() && cfg.updateBinary == cs::ClientConfig{}.updateBinary) saveUpdateCache(p.out);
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

// O Centro de Segurança instalado; NIGOR_SECURITY_CENTER só para ensaios antes de instalar.
inline std::string centerBinary() {
    const char* test = std::getenv("NIGOR_SECURITY_CENTER");
    return test && *test == '/' ? test : "/nigor/bin/nigor-security-center";
}

}  // namespace nigor_security

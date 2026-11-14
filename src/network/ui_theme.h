#pragma once
// NETWORK-004 (QODER) — tokens de identidade do Network Flow.
//
// Paleta Red Velvet da ronda Flow. Os oito primeiros valores são os mesmos do
// Mixer Flow-007 (`src/mixer/frontend.cpp:24`, candidato MIXER-FLOW-007), para
// que painel de som e painel de rede sejam a mesma família. Decisão D-1 do
// Maestro: o acento é FIXO #C64A70 — `accent_color` do utilizador não se aplica
// a este painel. Nada aqui é lido de `fluent.h` (sistema azul do Win11) nem de
// `ember.h` (vinho/brasa): são outras três paletas, não esta.
//
// Só dados e derivação pura — nenhum toque em X11, para que os testes de vista
// usem os mesmos valores que o painel desenha.

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>

namespace nigor_net_theme {

enum Color {
    Background = 0,  // superfície do painel
    Card,            // cartões de rede, botões normais
    AccentDeep,      // preenchimentos activos: barra de progresso, marca de ligação
    Accent,          // estado afirmativo, anel de foco, badge "Ligado"
    Text,            // texto primário
    Muted,           // texto secundário, controlos desactivados
    Hover,           // fundo sob o cursor, carril inativo
    Shade,           // cartão-sombra por baixo do cabeçalho (assinatura Flow)
    Border,          // filetes de cartão e separadores      ← valor revisável
    Danger,          // banner FAILED                        ← valor revisável
    Warning,         // badge LIMITED (portal/limitado)      ← valor revisável
    Count
};

inline const std::array<const char*, Count>& hex() {
    static const std::array<const char*, Count> values = {{
        "#141014",  // Background  = frontend.cpp:24 índice 0
        "#24171D",  // Card        = índice 1
        "#9B284D",  // AccentDeep  = índice 2
        "#C64A70",  // Accent      = índice 3  (identidade TASK-0043)
        "#F5F0F2",  // Text        = índice 4  (TASK-0043)
        "#A99AA1",  // Muted       = índice 5
        "#39232E",  // Hover       = índice 6
        "#100C10",  // Shade       = índice 7
        "#3A2833",  // Border      — proposto no UI-SPEC §4.2, a confirmar em revisão
        "#E4737C",  // Danger      — proposto, a confirmar com rácio medido
        "#E0A96A"   // Warning     — proposto para LIMITED, a confirmar
    }};
    return values;
}

inline const char* name(Color index) {
    static const char* names[Count] = {"Background","Card","AccentDeep","Accent","Text",
        "Muted","Hover","Shade","Border","Danger","Warning"};
    return names[std::clamp(static_cast<int>(index), 0, Count - 1)];
}

// ---- tipografia (D-3: escalada por `font_size`, proporção 9/11/17 do mixer) ----
struct Fonts {
    int normal, small, title;
    bool operator==(const Fonts& o) const {
        return normal == o.normal && small == o.small && title == o.title;
    }
};

// `font_size` do sistema está em pixéis e o X core font do painel antigo usava-o
// directamente; aqui segue a mesma escala, mantendo a proporção do Mixer Flow.
inline Fonts fontsFor(int fontSizePx) {
    const int base = std::clamp(fontSizePx, 10, 20);   // mesmo intervalo de ember::font
    Fonts f{};
    f.normal = base;                                   // 11 → 11
    f.small  = std::max(8, (base * 9 + 5) / 11);       // 11 → 9
    f.title  = (base * 17 + 5) / 11;                   // 11 → 17
    return f;
}

inline std::array<std::string, 3> patterns(const Fonts& fonts) {
    const auto fmt = [](const char* weight, int px) {
        char text[64];
        std::snprintf(text, sizeof text, "sans:%s:pixelsize=%d", weight, px);
        return std::string(text);
    };
    return {fmt("medium", fonts.normal), fmt("medium", fonts.small), fmt("bold", fonts.title)};
}

// ---- leitura de configuração (mesma ordem em camadas do resto do shell) ----
// Precedente do painel anterior (`src/network/network.cpp:86-109`): sistema,
// utilizador, override — a última ocorrência ganha. Não é o `config_ipc.h` das
// Definições (esse é protocolo de escrita, não leitura de ficheiro).
inline std::string setting(const std::string& key) {
    const char* home = std::getenv("HOME");
    const char* overridePath = std::getenv("NIGOR_USER_CONF");
    const std::array<std::string, 3> paths = {{
        "/nigor/etc/nigor/settings.conf",
        std::string(home ? home : "") + "/.config/nigor/settings.conf",
        overridePath ? std::string(overridePath) : std::string()
    }};
    std::string value;
    for (const auto& path : paths) {
        if (path.empty()) continue;
        std::ifstream file(path);
        if (!file) continue;
        std::string line;
        while (std::getline(file, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const std::size_t equals = line.find('=');
            if (equals == std::string::npos) continue;
            std::string name = line.substr(0, equals);
            const std::size_t start = name.find_first_not_of(" \t");
            if (start == std::string::npos) continue;
            const std::size_t end = name.find_last_not_of(" \t");
            name = name.substr(start, end - start + 1);
            if (name.front() == '#' || name != key) continue;
            std::string raw = line.substr(equals + 1);
            const std::size_t hash = raw.find('#');            // comentário no fim da linha
            if (hash != std::string::npos) raw = raw.substr(0, hash);
            const std::size_t from = raw.find_first_not_of(" \t");
            value = from == std::string::npos ? std::string() : raw.substr(from);
        }
    }
    return value;
}

inline int fontSizePx() {
    const std::string raw = setting("font_size");
    if (raw.empty()) return 13;                                 // predefinição do painel antigo
    int value = 0;
    try { value = std::stoi(raw); } catch (...) { return 13; }
    return std::clamp(value, 10, 20);
}

}  // namespace nigor_net_theme

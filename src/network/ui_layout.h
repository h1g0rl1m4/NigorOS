#pragma once
// NETWORK-004 (QODER) — geometria pura do painel Network Flow.
//
// Nada de X11 aqui: recebe o modelo de apresentação e devolve rectângulos,
// controlos clicáveis e alturas. É o que permite testar hit-testing, scroll e
// ancoragem sem servidor X, e é a única fonte de verdade de geometria — desenhar
// e responder a cliques usam o mesmo `Plan`.
//
// Ancoragem: reutiliza `src/ui/mixer_anchor.h` (candidato MIXER-FLOW-007, fonte
// única por decisão D-2) — gap de 8 px acima do ícone, escolha de monitor por
// distância ao rectângulo e clamp à região livre. NÃO usa `fluent::kTaskbarGap`
// (60 px, que assumia uma barra de 48): a barra real é 30 px e a sua geometria
// chega no âncora, não de uma constante.

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

#include "../ui/mixer_anchor.h"
#include "ui_theme.h"
#include "ui_view.h"

namespace nigor_net_layout {

// O layout fala da linguagem do modelo de apresentação: mesmos tipos, sem cópias.
using nigor_net_view::PanelModel;
using nigor_net_view::Row;
using nigor_net_view::Section;
using nigor_net_view::Tone;

// ---- constantes de identidade geométrica ----
constexpr int kPanelWidth = 384;        // largura do painel actual, provada com barra de 30 px
constexpr int kPreferredHeight = 600;
constexpr int kLogicalMinHeight = 420;  // abaixo disto a lista entra em viewport rolado
constexpr int kMinWidth = 320;
constexpr int kBarHeight = 30;          // /nigor/etc/nigor/settings.conf: [taskbar] height=30
constexpr int kAnchorGap = 8;           // o gap de mixer_anchor::place, replicado só p/ o fallback
constexpr int kCardRadius = 12;
constexpr int kButtonRadius = 9;
constexpr int kWindowRadius = 16;
constexpr int kRingInset = 2;           // anel de foco: rectângulo +2 px, raio 9
constexpr int kCardGap = 6;
constexpr int kBarCapacity = 3;         // coerente com signalBucket (wifi-0..3)
constexpr int kIconBox = 16;            // tamanho de glifo reservado ao lado do título
constexpr int kCloseBox = 30;
constexpr int kActionWidth = 80;   // botão Desligar dentro do cartão
constexpr int kScanWidth = 76;     // botão Procurar (desenho e clique usam o mesmo valor)

struct Rect {
    int x = 0, y = 0, w = 0, h = 0;
    bool contains(int px, int py) const {
        return px >= x && px < x + w && py >= y && py < y + h;
    }
    bool operator==(const Rect& o) const {
        return x == o.x && y == o.y && w == o.w && h == o.h;
    }
};

struct Metrics {
    nigor_net_theme::Fonts fonts{};
    int textHeight = 0, smallHeight = 0, gap = 0, pad = 0;
    int cardHeight = 0, buttonHeight = 0, toggleWidth = 0, toggleHeight = 0;
    int headerHeight = 0, statusHeight = 0, footerHeight = 0, sectionHeight = 0;
    int barsWidth = 0, barsHeight = 0;
};

// `fonts` são ALTURAS DE LINHA (ascent + descent) das três fontes. O painel passa
// as medidas reais das fontes abertas: com o tamanho nominal em píxeis os blocos
// ficavam mais baixos do que o texto e as linhas desenhavam-se umas sobre as outras.
inline Metrics metricsFor(const nigor_net_theme::Fonts& fonts) {
    Metrics m{};
    m.fonts = fonts;
    m.textHeight = fonts.normal;
    m.smallHeight = fonts.small;
    m.gap = std::max(4, fonts.normal / 3);
    m.pad = std::max(8, fonts.normal / 2);
    // Cartão: título + subtítulo, com uma folga em cima e outra em baixo.
    m.cardHeight = std::max(44, fonts.normal + fonts.small + 2 * m.gap);
    m.buttonHeight = std::max(28, fonts.small + 2 * m.gap);
    m.toggleHeight = std::max(20, fonts.small + 4);
    m.toggleWidth = m.toggleHeight * 2;
    // Cabeçalho: margem, [folga, título, legenda, folga], margem.
    m.headerHeight = 4 * m.gap + fonts.title + fonts.small;
    // Estado: [folga, 2 linhas normais, folga, 1 linha pequena, folga] + margem.
    m.statusHeight = 4 * m.gap + 2 * fonts.normal + fonts.small;
    m.sectionHeight = m.buttonHeight + m.gap;   // cabe o interruptor e o "Procurar"
    m.footerHeight = m.gap * 2 + fonts.small;
    m.barsWidth = 4 * kBarCapacity;     // 3 barras de 4 px
    m.barsHeight = 16;                  // a barra mais alta tem 16 px
    return m;
}

// ---- controlos clicáveis (a mesma lista serve desenho, clique e teste) ----
enum class Action {
    Inactive, Close, ToggleWifi, Connect, Disconnect, Scan, Retry, Cancel,
    FocusField, SubmitCredential, ToggleSecret, Forget
};

inline const char* actionName(Action action) {
    switch (action) {
        case Action::Close: return "close";
        case Action::ToggleWifi: return "toggle-wifi";
        case Action::Connect: return "connect";
        case Action::Disconnect: return "disconnect";
        case Action::Scan: return "scan";
        case Action::Retry: return "retry";
        case Action::Cancel: return "cancel";
        case Action::FocusField: return "focus-field";
        case Action::SubmitCredential: return "submit-credential";
        case Action::ToggleSecret: return "toggle-secret";
        case Action::Forget: return "forget";
        case Action::Inactive: break;
    }
    return "none";
}

struct Control {
    std::string key;
    Rect rect;
    Action action = Action::Inactive;
    std::string target;     // ssid ou device_id conforme a acção
    std::string opId;
    bool enabled = true;
    bool navigable = false;  // entra no anel de foco do teclado
};

// ---- plano: alturas de bloco e origem de cada secção ----
struct Plan {
    Metrics metrics{};
    int width = kPanelWidth;
    int logicalHeight = kPreferredHeight;
    int viewportHeight = kPreferredHeight;
    int scrollOffset = 0;

    int headerTop = 0, statusTop = 0, bannerTop = 0, credentialsTop = 0;
    int ethernetTop = 0, wifiTop = 0, listTop = 0, footerTop = 0;

    bool hasBanner = false, hasCredentials = false;
    int bannerHeight = 0, credentialsHeight = 0;
    int statusHeight = 0;            // cresce uma linha quando há evidência E detalhe
    int ethernetRowsHeight = 0, wifiRowsHeight = 0;
    int listHeight = 0;              // área rolável disponível para linhas
    std::vector<Control> controls;
};

inline int rowsHeight(const std::vector<Row>& rows, int cardHeight) {
    if (rows.empty()) return 0;
    return static_cast<int>(rows.size()) * cardHeight + static_cast<int>(rows.size() - 1) * kCardGap;
}

// Constrói o plano a partir do modelo. O painel NÃO muda o tamanho da janela
// quando chegam redes: a lista de Wi-Fi é um viewport rolado e o rodapé fica
// colado ao fundo (correlecção dos defeitos D3/D4 do painel actual, que
// redimensionava a janela e fugia do ecrã).
inline Plan buildPlan(const PanelModel& model, const Metrics& metrics, int width, int viewport) {
    Plan plan;
    plan.metrics = metrics;
    plan.width = std::max(kMinWidth, width);
    plan.viewportHeight = std::max(1, viewport);

    const int pad = metrics.pad;
    plan.headerTop = 0;
    plan.statusTop = metrics.headerHeight;
    plan.statusHeight = metrics.statusHeight +
        (!model.evidence.empty() && !model.detail.empty() ? metrics.smallHeight : 0);
    int above = metrics.headerHeight + plan.statusHeight;

    plan.hasBanner = model.banner.visible;
    if (plan.hasBanner) {
        plan.bannerTop = above;
        plan.bannerHeight = metrics.buttonHeight + metrics.gap;
        above += plan.bannerHeight;
    }
    plan.hasCredentials = model.credentials.visible;
    if (plan.hasCredentials) {
        plan.credentialsTop = above;
        plan.credentialsHeight = metrics.gap * 2 + metrics.smallHeight + 2 * metrics.buttonHeight +
                                 2 * metrics.gap;
        // A mensagem de erro tem a sua linha, em vez de cair sobre a secção seguinte.
        if (!model.credentials.errorText.empty())
            plan.credentialsHeight += metrics.smallHeight + metrics.gap;
        above += plan.credentialsHeight;
    }
    if (model.ethernet.visible) {
        plan.ethernetTop = above;
        plan.ethernetRowsHeight = rowsHeight(model.ethernet.rows, metrics.cardHeight);
        above += metrics.sectionHeight + plan.ethernetRowsHeight + kCardGap;
    }
    if (model.wifi.visible) {
        plan.wifiTop = above;
        plan.wifiRowsHeight = rowsHeight(model.wifi.rows, metrics.cardHeight);
        above += metrics.sectionHeight;
    }
    plan.listTop = above;
    const int footerReserve = metrics.footerHeight + 2 * pad;
    plan.listHeight = std::max(0, plan.viewportHeight - plan.listTop - footerReserve);
    plan.footerTop = plan.listTop + plan.listHeight;
    plan.logicalHeight = plan.viewportHeight;
    return plan;
}

inline int maxScroll(const Plan& plan) {
    return std::max(0, plan.wifiRowsHeight - plan.listHeight);
}

inline int clampScroll(const Plan& plan) {
    return std::clamp(plan.scrollOffset, 0, maxScroll(plan));
}

// Rectângulo de uma linha de Wi-Fi no viewport rolado. Pode ficar parcialmente
// fora: quem desenha aplica a clip-region da lista; `controlsFor` só publica as
// linhas que intersetam a área visível, para um clique fora da lista não ligar
// uma rede invisível.
// Botão de acção dentro de um cartão: slot 0 = mais à direita. Desenho e
// hit-test usam esta única função para não divergirem.
inline Rect cardActionRect(const Plan& plan, const Rect& card, int slot) {
    const int pad = plan.metrics.pad;
    const int x = plan.width - pad - kActionWidth * (slot + 1) + 2;
    const int h = std::min(plan.metrics.buttonHeight, card.h - 4);
    return {x, card.y + (card.h - h) / 2, kActionWidth - 8, h};
}

inline Rect rowCard(const Plan& plan, std::size_t index) {
    const int stride = plan.metrics.cardHeight + kCardGap;
    const int y = plan.listTop + static_cast<int>(index) * stride - clampScroll(plan);
    return {plan.metrics.pad, y, plan.width - 2 * plan.metrics.pad, plan.metrics.cardHeight};
}

// Cartão do cabo: fora do viewport rolado, mas com a MESMA geometria do desenho.
// O hit-test e o `drawRow` do cabo chamam esta função — foi aqui que o botão
// "Desligar" do painel anterior divergia (hit-test 4 px mais largo que o desenho).
inline Rect ethernetCard(const Plan& plan, std::size_t index) {
    const int stride = plan.metrics.cardHeight + kCardGap;
    const int y = plan.ethernetTop + plan.metrics.sectionHeight + static_cast<int>(index) * stride;
    return {plan.metrics.pad, y, plan.width - 2 * plan.metrics.pad, plan.metrics.cardHeight};
}

// O anel de foco nunca sai da área visível da lista: um cartão rolado a meio mostra
// o anel cortado pelo viewport, não o anel por cima do rodapé. Fora da lista (botões
// de bloco, interruptor, credenciais) o rectângulo passa sem recorte.
inline Rect focusRect(const Plan& plan, const Control& control) {
    if (plan.listHeight <= 0) return control.rect;
    const int top = std::max(control.rect.y, plan.listTop);
    const int bottom = std::min(control.rect.y + control.rect.h, plan.listTop + plan.listHeight);
    if (bottom <= top) return {control.rect.x, plan.listTop, control.rect.w, 0};
    return {control.rect.x, top, control.rect.w, bottom - top};
}

// ---- controlos: um por secção/bloco, derivados do plano (nunco do desenho) ----
inline std::vector<Control> controlsFor(const Plan& base, const PanelModel& model) {
    Plan plan = base;
    plan.scrollOffset = clampScroll(plan);
    const Metrics& m = plan.metrics;
    const int pad = m.pad;
    const int inner = plan.width - 2 * pad;
    std::vector<Control> out;

    out.push_back({"close", {plan.width - pad - kCloseBox, m.gap, kCloseBox, kCloseBox},
                   Action::Close, "", "", true, false});

    if (model.ethernet.visible) {
        for (std::size_t index = 0; index < model.ethernet.rows.size(); ++index) {
            const Row& row = model.ethernet.rows[index];
            const Rect card = ethernetCard(plan, index);
            if (row.canDisconnect)
                out.push_back({row.key + ":off", cardActionRect(plan, card, 0),
                               Action::Disconnect, row.deviceId, "", true, true});
            if (!row.enabled && !row.disabledReason.empty())
                out.push_back({row.key + ":info", card, Action::Inactive, "", "", false, false});
        }
    }

    if (model.wifi.visible) {
        const int sectionY = plan.wifiTop;
        const int scanWidth = kScanWidth;
        const int scanX = plan.width - pad - scanWidth;
        out.push_back({"wifi:scan", {scanX, sectionY + (m.sectionHeight - m.buttonHeight) / 2,
                                    scanWidth, m.buttonHeight}, Action::Scan, "", "",
                       model.scanActionReason.empty(), true});
        // Sem hardware não existe interruptor: nem desenhado nem clicável.
        if (model.wifi.hasToggle)
            out.push_back({"wifi:toggle",
                           {scanX - kCardGap - m.toggleWidth,
                            sectionY + (m.sectionHeight - m.toggleHeight) / 2,
                            m.toggleWidth, m.toggleHeight},
                           Action::ToggleWifi, "", "", model.wifi.toggleEnabled, true});
        for (std::size_t index = 0; index < model.wifi.rows.size(); ++index) {
            const Row& row = model.wifi.rows[index];
            const Rect card = rowCard(plan, index);
            const bool visible = card.y + card.h > plan.listTop && card.y < plan.listTop + plan.listHeight;
            if (!visible) continue;                    // linha clipada não é clicável
            out.push_back({row.key, card, row.canConnect ? Action::Connect : Action::Inactive,
                           row.ssid, "", row.enabled, true});
            int slot = 0;
            if (row.canForget)
                out.push_back({row.key + ":forget", cardActionRect(plan, card, slot++),
                               Action::Forget, row.profilePath, "", true, true});
            if (row.canDisconnect)
                out.push_back({row.key + ":off", cardActionRect(plan, card, slot),
                               Action::Disconnect, row.deviceId, "", true, true});
        }
    }

    if (plan.hasBanner) {
        const Rect box{pad, plan.bannerTop, inner, plan.bannerHeight};
        if (model.banner.action == "cancel")
            out.push_back({"banner:cancel", {plan.width - pad - 84, box.y + 2, 80, m.buttonHeight},
                           Action::Cancel, "", model.banner.opId, true, true});
        if (model.banner.action == "retry")
            out.push_back({"banner:retry", {plan.width - pad - 96, box.y + 2, 92, m.buttonHeight},
                           Action::Retry, "", model.banner.opId, true, true});
    }

    if (plan.hasCredentials) {
        const int fieldH = m.buttonHeight;
        const int fieldY = plan.credentialsTop + m.gap * 2 + m.smallHeight;
        out.push_back({"secret:field", {pad, fieldY, inner - 96, fieldH},
                       Action::FocusField, model.credentials.ssid, "", !model.credentials.busy, true});
        out.push_back({"secret:reveal", {pad + inner - 92, fieldY, 92, fieldH},
                       Action::ToggleSecret, "", "", true, true});
        const int buttonY = fieldY + fieldH + m.gap;
        out.push_back({"secret:submit", {plan.width - pad - 88, buttonY, 84, m.buttonHeight},
                       Action::SubmitCredential, model.credentials.ssid, "",
                       !model.credentials.busy, true});
        // "Cancelar" tem de ter o que cancelar: leva o op_id da operação em curso.
        // Sem operação, o painel dispensa o pedido (ver `dismissedSsid` no modelo).
        out.push_back({"secret:cancel", {plan.width - pad - 180, buttonY, 84, m.buttonHeight},
                       Action::Cancel, model.credentials.ssid, model.credentials.opId, true, true});
    }

    return out;
}

// Navegação por teclado: a ordem é a da lista de controlos navegáveis, tal como
// aparecem no ecrã (topo para baixo), que é a ordem em que `controlsFor` os cria.
inline std::vector<std::string> focusRing(const std::vector<Control>& controls) {
    std::vector<std::string> keys;
    for (const auto& c : controls)
        if (c.navigable && (c.enabled || c.action == Action::Inactive)) keys.push_back(c.key);
    return keys;
}

inline const Control* hitTest(const std::vector<Control>& controls, int x, int y) {
    // Itera de trás para a frente: os controlos desenhados por cima (botões de
    // acção dentro de um cartão) ganham ao cartão que os contém.
    for (auto it = controls.rbegin(); it != controls.rend(); ++it)
        if (it->enabled && it->rect.contains(x, y)) return &*it;
    return nullptr;
}

inline const Control* findControl(const std::vector<Control>& controls, const std::string& key) {
    for (const auto& c : controls) if (c.key == key) return &c;
    return nullptr;
}

// ---- texto: elisão por código-ponto, não por byte ----
// O painel anterior partia UTF-8 a meio (`fluent::ellipsize` faz pop_back por
// byte), o que produz mojibake em SSIDs acentuados. `width` é injectado para que
// o teste puro use uma função fake sem X.
template <class WidthFn>
inline std::string elide(const std::string& text, int maxPixels, WidthFn width) {
    if (maxPixels <= 0 || width(text) <= maxPixels) return text;
    std::size_t index = 0;
    std::vector<std::string> codepoints;
    while (index < text.size()) {
        const unsigned char lead = static_cast<unsigned char>(text[index]);
        std::size_t length = 1;
        if ((lead & 0xE0) == 0xC0) length = 2;
        else if ((lead & 0xF0) == 0xE0) length = 3;
        else if ((lead & 0xF8) == 0xF0) length = 4;
        if (index + length > text.size()) length = text.size() - index;
        codepoints.push_back(text.substr(index, length));
        index += length;
    }
    const std::string ellipsis = "\xE2\x80\xA6";   // …
    std::string best;
    for (std::size_t take = 0; take < codepoints.size(); ++take) {
        std::string candidate;
        for (std::size_t i = 0; i < take; ++i) candidate += codepoints[i];
        if (width(candidate + ellipsis) <= maxPixels) best = candidate;
        else break;
    }
    return best + ellipsis;
}

inline int baselineIn(int top, int height, int ascent, int descent) {
    const int textHeight = ascent + descent;
    return top + std::max(0, (height - textHeight) / 2) + ascent;
}

// ---- barras de intensidade (3 níveis, alinhadas em baixo) ----
struct Bars { Rect box; };
inline Bars barsBox(const Rect& card, const Metrics& m) {
    return {{card.x + m.pad, card.y + card.h - m.barsHeight - 4, m.barsWidth, m.barsHeight}};
}

// ---- ancoragem ----
// O âncora chega do lançador (barra) em coordenadas de raiz. Sem âncora — painel
// aberto a partir de um terminal — construimos um âncora plausível no canto do
// iconede rede de uma barra de 30 px, e passamos pelo MESMO `place()` para que o
// clamp e a escolha de monitor não tenham duas versões.
inline mixer_anchor::Anchor fallbackAnchor(int screenWidth, int screenHeight, int barHeight,
                                           bool barOnTop) {
    mixer_anchor::Anchor anchor{};
    const int glyph = 16;
    anchor.w = glyph;
    anchor.h = std::max(12, barHeight);
    anchor.x = screenWidth - 34;
    // O retângulo é a própria faixa da barra: com barra em baixo, anchor.y é o
    // topo da barra, para que place() encoste o painel a 8 px desse topo.
    anchor.y = barOnTop ? 0 : screenHeight - std::max(12, barHeight);
    anchor.edge = barOnTop ? mixer_anchor::Edge::Top : mixer_anchor::Edge::Bottom;
    return anchor;
}

struct Placement { int x = 0, y = 0, width = kPanelWidth, height = kPreferredHeight; };

inline std::optional<Placement> placePanel(const mixer_anchor::Anchor& anchor,
                                      const std::vector<mixer_anchor::Rect>& monitors,
                                      int width = kPanelWidth,
                                      int height = kPreferredHeight,
                                      std::optional<mixer_anchor::Rect> workArea = {}) {
    const auto rect = mixer_anchor::place(anchor, monitors, std::max(kMinWidth, width),
                                         std::max(kLogicalMinHeight, height), workArea);
    if (!rect) return std::nullopt;
    Placement out;
    out.x = rect->x; out.y = rect->y; out.width = rect->w; out.height = rect->h;
    return out;
}

// Distância vertical entre o topo da barra e a base do painel: tem de ser o gap
// do âncora, medido na geometria resultante.
inline int gapToAnchor(const mixer_anchor::Anchor& anchor, const Placement& panel) {
    if (anchor.edge == mixer_anchor::Edge::Bottom) return anchor.y - (panel.y + panel.height);
    if (anchor.edge == mixer_anchor::Edge::Top) return panel.y - (anchor.y + anchor.h);
    if (anchor.edge == mixer_anchor::Edge::Left) return anchor.x - (panel.x + panel.width);
    return panel.x - (anchor.x + anchor.w);
}

inline bool insideMonitor(const Placement& panel, const mixer_anchor::Rect& monitor) {
    return panel.x >= monitor.x && panel.y >= monitor.y &&
           panel.x + panel.width <= monitor.x + monitor.w &&
           panel.y + panel.height <= monitor.y + monitor.h;
}

}  // namespace nigor_net_layout

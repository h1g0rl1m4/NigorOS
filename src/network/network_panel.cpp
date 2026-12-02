#include "../ui/appearance.h"
// nigor-network — painel de conectividade do NigorOS Flow (NETWORK-004).
//
// Identidade Red Velvet (tokens em src/network/ui_theme.h; decisão D-1 do Maestro:
// acento fixo #C64A70, `accent_color` do utilizador não se aplica aqui).
//
// Janela GERIDA pelo gestor de janelas: sem override_redirect e sem XRaiseWindow
// por frame. A posição impõe-se por SizeHints com USPosition e, se o dono estiver
// maximizado, remove-se MAXIMIZED_* antes do ConfigureRequest — o mesmo caminho
// com que o Mixer Flow-007 provou ancoragem, foco e restauro sob o WM real
// (candidato MIXER-FLOW-007, REPORT.md:13-14).
//
// Estado: só do snapshot do contrato §3. Nesta fase o painel consome fixtures
// (`--fixture`, permitido apenas em testes — AMEND-3), porque o `net_client` do
// CODEX ainda não existe nesta árvore. Sem fixture o painel fica em UNKNOWN
// explícito e não afirma nada (contrato §8).
//
// Redes reais: nada neste binário faz scan/connect/disconnect enquanto corre em
// modo fixture; as operações são recusada com mensagem em vez de fingir progresso.
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <X11/Xft/Xft.h>
#include <X11/XKBlib.h>
#include <X11/cursorfont.h>
#include <X11/extensions/shape.h>
#include <X11/keysym.h>

#include <poll.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "../ui/ember.h"
#include "../ui/liquid.h"
#include "ui_client.h"
#include "ui_instance.h"
#include "ui_live_client.h"
#include "ui_layout.h"
#include "ui_theme.h"
#include "ui_view.h"

namespace {

using namespace nigor_net_layout;
using namespace nigor_net_view;
using mixer_anchor::Anchor;
using nigor_net_theme::Color;

constexpr const char* kPanelTitle = "NigorOS \xe2\x80\x94 Rede";       // sem "Quick Settings"
constexpr const char* kSubTitle = "NigorOS Flow  /  Rede";
constexpr const char* kStateProperty = "_NIGOR_NETWORK_PANEL_STATE";
constexpr const char* kBullets[] = {"\xe2\x80\xa2", nullptr};           // UTF-8
constexpr const char* kEllipsis = "\xe2\x80\xa6";
constexpr const char* kClose = "\xc3\x97";

const char* maskSecret(std::size_t codepoints) {
    static std::string mask;
    mask.clear();
    for (std::size_t index = 0; index < codepoints; ++index) mask += kBullets[0];
    return mask.c_str();
}

std::size_t codepoints(const std::string& text) {
    std::size_t count = 0;
    for (std::size_t index = 0; index < text.size(); ++index)
        if ((static_cast<unsigned char>(text[index]) & 0xC0) != 0x80) ++count;
    return count;
}

// A05.3: `XLookupString` escreve o carácter da tecla — que pode ser um pedaço da password —
// num buffer de pilha, e o `std::string` copia-o outra vez. `key()` tem oito `return`
// antecipados, portanto limpar no fim não cobria nada: este tipo apaga os dois no seu
// destruidor, em qualquer saída (return antecipado ou desenrolar de excepção). O `reserve`
// antes de qualquer escrita garante que o `text` nunca realoca com segredo dentro.
struct KeyBuffer {
    char raw[32] = {0};
    std::string text;
    KeyBuffer() { text.reserve(sizeof raw); }
    ~KeyBuffer() {
        explicit_bzero(raw, sizeof raw);
        if (text.capacity() > 0) {
            text.resize(text.capacity(), '\0');
            explicit_bzero(text.data(), text.size());
            text.clear();
        }
    }
    KeyBuffer(const KeyBuffer&) = delete;
    KeyBuffer& operator=(const KeyBuffer&) = delete;
};

class Panel {
public:
    // A05: o segredo não pode depender de o caminho de saída chamar `teardown()`.
    // Qualquer return novo, ou uma excepção a desenrolar, passa por aqui.
    Panel() { secret_.reserve(kSecretReserve); }
    ~Panel() { clearSecret(); }

private:
    // Reserva fixa: até este tamanho o buffer de credenciais nunca volta a alocar, e
    // por isso nunca liberta uma alocação com a password lá dentro.
    static constexpr std::size_t kSecretReserve = 256;
    // A05.1b: o tecto é 64, não 63, porque o WPA tem duas formas legítimas e o backend
    // aceita ambas (`valid_personal_secret`, nm_adapter.cpp:239-246): uma passphrase de
    // 8..63 caracteres, OU um PSK hexadecimal de exactamente 64 caracteres. Com 63 o painel
    // recusava um PSK hex válido — limitação funcional que a correcção introduziu.
    // A regra por segurança (wpa3 pede <=63; os 64 têm de ser dígitos hex) fica no backend,
    // que é onde está a informação; aqui só se limita o crescimento do buffer.
    // 64 < `kSecretReserve`, portanto continua a não haver realocação com segredo dentro.
    static constexpr std::size_t kSecretMaxBytes = 64;
    Display* display_ = nullptr;
    Window window_ = None;
    GC gc_ = nullptr;
    Pixmap pixmap_ = None;
    XftDraw* draw_ = nullptr;
    XftFont* normal_ = nullptr;
    XftFont* small_ = nullptr;
    XftFont* heading_ = nullptr;
    std::array<XftColor, nigor_net_theme::Count> colors_ {};
    Cursor arrow_ = None, hand_ = None, caret_ = None;
    Atom wmDelete_ = None, wmProtocols_ = None, stateAtom_ = None;
    Atom netWmState_ = None, maximizedV_ = None, maximizedH_ = None;
    int screen_ = 0;

    std::unique_ptr<nigor_net_client::Source> source_;
    Snapshot snapshot_;
    PanelModel model_;
    SeqGuard guard_;

    std::optional<Anchor> origin_;
    int width_ = kPanelWidth;
    int height_ = kPreferredHeight;
    int scroll_ = 0;
    int fontPx_ = 13;
    bool inspect_ = false;
    bool dirty_ = true;
    bool running_ = true;
    bool reveal_ = false;
    bool focusRequested_ = false;
    std::string secret_;
    std::string focusKey_ {"wifi:scan"};
    std::string hoverKey_;
    std::string notice_;
    std::string opId_;
    // Confirmação em dois toques para "Esquecer" (a operação é irreversível).
    std::string forgetPath_;
    long long forgetUntil_ = 0;
    // Pedido de segredo que o utilizador dispensou com "Cancelar" sem operação em
    // curso; expira na próxima operação ou noutra rede.
    std::string dismissed_;
    Plan plan_;
    std::vector<Control> controls_;
    nigor_net_instance::Instance instance_;

    unsigned long ink(Color role) const { return colors_[role].pixel; }
    // O vidro do menu Iniciar sobre o papel de parede (a janela pode ser movida pelo WM).
    nigor_liquid::Panel glass_;
    int glassX_ = -1, glassY_ = -1;

    // ---------------- primitivas de desenho ----------------
    void paint(Rect r, int radius, Color role) {
        // Com vidro, cartões, cursor e sombra são vidro tingido (translúcido); o resto é sólido.
        if (glass_.on && glass_.g.w == width_ && glass_.g.h == height_ && nigor_liquid::cardAlpha(role) > 0) {
            nigor_liquid::card(display_, pixmap_, gc_, glass_.g, r.x, r.y, r.w, r.h, radius,
                               nigor_glass::rgb(nigor_appearance::panel(nigor_appearance::light())[static_cast<std::size_t>(role)]),
                               nigor_liquid::cardAlpha(role));
            return;
        }
        ember::rounded(display_, pixmap_, gc_, r.x, r.y, r.w, r.h, radius, ink(role));
    }
    void outline(Rect r, int radius, Color role) {
        const unsigned long value = ink(role);
        XSetForeground(display_, gc_, value);
        XSetLineAttributes(display_, gc_, 1, LineSolid, CapButt, JoinMiter);
        const int corner = std::clamp(radius, 0, std::min(r.w, r.h) / 2);
        XDrawLine(display_, pixmap_, gc_, r.x + corner, r.y, r.x + r.w - corner - 1, r.y);
        XDrawLine(display_, pixmap_, gc_, r.x + corner, r.y + r.h - 1, r.x + r.w - corner - 1,
                  r.y + r.h - 1);
        XDrawLine(display_, pixmap_, gc_, r.x, r.y + corner, r.x, r.y + r.h - corner - 1);
        XDrawLine(display_, pixmap_, gc_, r.x + r.w - 1, r.y + corner, r.x + r.w - 1,
                  r.y + r.h - corner - 1);
        if (corner > 0) {
            const int quarter = 90 * 64;
            XDrawArc(display_, pixmap_, gc_, r.x, r.y, 2 * corner, 2 * corner, quarter, quarter);
            XDrawArc(display_, pixmap_, gc_, r.x + r.w - 2 * corner - 1, r.y, 2 * corner,
                     2 * corner, 0, quarter);
            XDrawArc(display_, pixmap_, gc_, r.x, r.y + r.h - 2 * corner - 1, 2 * corner,
                     2 * corner, 2 * quarter, quarter);
            XDrawArc(display_, pixmap_, gc_, r.x + r.w - 2 * corner - 1, r.y + r.h - 2 * corner - 1,
                     2 * corner, 2 * corner, 3 * quarter, quarter);
        }
        XSetLineAttributes(display_, gc_, 0, LineSolid, CapButt, JoinMiter);
    }
    void dot(int cx, int cy, int radius, Color role) {
        XSetForeground(display_, gc_, ink(role));
        XFillArc(display_, pixmap_, gc_, cx - radius, cy - radius, 2 * radius, 2 * radius, 0,
                 360 * 64);
    }
    // A05.2: a variante sobre (pointer, tamanho) existe para que se possa medir um
    // prefixo de `secret_` sem construir nenhuma string intermédia.
    int width(const char* data, std::size_t size, XftFont* font) const {
        XGlyphInfo extents {};
        XftTextExtentsUtf8(display_, font, reinterpret_cast<const FcChar8*>(data),
                           static_cast<int>(size), &extents);
        return extents.xOff;
    }
    int width(const std::string& text, XftFont* font) const {
        return width(text.data(), text.size(), font);
    }
    void text(int x, int baseline, const std::string& value, Color role, XftFont* font,
              int maxPixels = 1 << 20) {
        if (value.empty()) return;
        const std::string clipped = elide(value, maxPixels,
                                          [this, font](const std::string& part) {
                                              return width(part, font);
                                          });
        XftDrawStringUtf8(draw_, &colors_[role], font, x, baseline,
                          reinterpret_cast<const FcChar8*>(clipped.data()),
                          static_cast<int>(clipped.size()));
    }
    int baseline(Rect box, XftFont* font) const {
        return nigor_net_layout::baselineIn(box.y, box.h, font->ascent, font->descent);
    }
    // A05.2: o segredo revelado é desenhado directamente sobre `secret_.data()`. `text()`
    // passa por `elide()`, que devolve uma string nova — uma cópia da password em claro,
    // libertada sem limpeza a cada frame. Aqui nada é copiado: corta-se por código-ponto
    // (a mesma regra de `elide`, ui_layout.h:348-370) e a elipse vai atrás, medida à parte.
    void drawSecret(int x, int y, Color role, XftFont* font, int maxPixels) {
        if (secret_.empty()) return;
        const auto glyph = [this, role, font, y](const char* data, std::size_t size, int at) {
            XftDrawStringUtf8(draw_, &colors_[role], font, at, y,
                              reinterpret_cast<const FcChar8*>(data), static_cast<int>(size));
        };
        // A primeira condição é a mesma de `elide` (ui_layout.h:350): sem limite, desenha tudo.
        if (maxPixels <= 0 || width(secret_.data(), secret_.size(), font) <= maxPixels) {
            glyph(secret_.data(), secret_.size(), x);
            return;
        }
        const std::size_t ellipsisSize = std::strlen(kEllipsis);
        const int ellipsisWidth = width(kEllipsis, ellipsisSize, font);
        std::size_t fitted = 0;
        for (std::size_t index = 0; index < secret_.size();) {
            const unsigned char lead = static_cast<unsigned char>(secret_[index]);
            std::size_t length = 1;
            if ((lead & 0xE0) == 0xC0) length = 2;
            else if ((lead & 0xF0) == 0xE0) length = 3;
            else if ((lead & 0xF8) == 0xF0) length = 4;
            if (index + length > secret_.size()) length = secret_.size() - index;
            index += length;
            if (width(secret_.data(), index, font) + ellipsisWidth > maxPixels) break;
            fitted = index;
        }
        if (fitted > 0) glyph(secret_.data(), fitted, x);
        glyph(kEllipsis, ellipsisSize, x + width(secret_.data(), fitted, font));
    }
    void ring(Rect r) {
        outline({r.x - kRingInset, r.y - kRingInset, r.w + 2 * kRingInset,
                 r.h + 2 * kRingInset}, kButtonRadius + kRingInset, Color::Accent);
    }
    Color toneColor(Tone tone) const {
        switch (tone) {
            case Tone::Link: return Color::Accent;
            case Tone::Warning: return Color::Warning;
            case Tone::Error: return Color::Danger;
            case Tone::Progress: return Color::AccentDeep;
            case Tone::Neutral: break;
        }
        return Color::Muted;
    }
    void button(Rect box, const std::string& key, const std::string& label, bool solid,
                bool enabled) {
        paint(box, kButtonRadius,
              solid ? Color::AccentDeep : (hoverKey_ == key ? Color::Hover : Color::Card));
        if (focusKey_ == key && enabled) ring(box);
        const int x = box.x + (box.w - width(label, small_)) / 2;
        text(x, baseline(box, small_), label, enabled ? Color::Text : Color::Muted, small_,
             box.w - 8);
    }
    void bars(Rect box, int filled, Color strong, Color weak) {
        for (int index = 0; index < kBarCapacity; ++index) {
            const int height = 6 + index * 5;
            const Rect piece {box.x + index * 6, box.y + box.h - height, 4, height};
            paint(piece, 2, index < filled ? strong : weak);
        }
    }
    void toggle(Rect box, bool on) {
        paint(box, box.h / 2, on ? Color::AccentDeep : Color::Hover);
        const int knob = box.h - 6;
        const int cx = on ? box.x + box.w - 3 - knob / 2 : box.x + 3 + knob / 2;
        dot(cx, box.y + box.h / 2, knob / 2, Color::Text);
    }
    // Glifo do cabeçalho: globo do tema, em traço — nunca uma letra.
    void headerMark(Rect box) {
        paint(box, kCardRadius, Color::Card);
        ember::icon(display_, pixmap_, gc_, 1, box.x + (box.w - 16) / 2,
                    box.y + (box.h - 16) / 2, ink(Color::Accent));
    }

    // ---------------- desenho ----------------
    void drawHeader() {
        const Metrics& m = plan_.metrics;
        const int pad = m.pad;
        // O cartão acaba uma folga antes do bloco de estado, em vez de lhe tocar.
        const Rect box {pad, m.gap, plan_.width - 2 * pad, m.headerHeight - 2 * m.gap};
        paint({box.x, box.y + 3, box.w, box.h}, kCardRadius, Color::Shade);
        paint(box, kCardRadius, Color::Card);
        headerMark({box.x + 8, box.y + (box.h - 34) / 2, 34, 34});
        const int textX = box.x + 50;
        const int reserved = kCloseBox + 18;
        // Título e legenda centrados no cartão, pelas medidas reais das fontes.
        const int titleBase = box.y + (box.h - lineHeight(heading_) - lineHeight(small_)) / 2 +
                              heading_->ascent;
        text(textX, titleBase, "Rede", Color::Text, heading_,
             box.w - (textX - box.x) - reserved);
        text(textX, titleBase + heading_->descent + small_->ascent, kSubTitle, Color::Muted,
             small_, box.w - (textX - box.x) - reserved);
        button({plan_.width - pad - kCloseBox, m.gap, kCloseBox, kCloseBox}, "close", kClose,
               false, true);
    }

    void drawStatus() {
        const Metrics& m = plan_.metrics;
        // Uma folga separa o cartão do bloco seguinte; cada linha tem a sua altura real.
        const Rect box {m.pad, plan_.statusTop, plan_.width - 2 * m.pad,
                        plan_.statusHeight - m.gap};
        paint(box, kCardRadius, Color::Card);
        const Color badge = toneColor(model_.badge);
        const int top = box.y + m.gap;
        dot(box.x + 14, top + m.textHeight / 2, 5, badge);
        text(box.x + 28, top + normal_->ascent, model_.headline, Color::Text, normal_,
             box.w - 44);
        if (!model_.subline.empty())
            text(box.x + 28, top + m.textHeight + normal_->ascent, model_.subline,
                 badge == Color::Muted ? Color::Muted : badge, normal_, box.w - 44);
        int detailBase = box.y + box.h - m.gap - small_->descent;
        if (!model_.evidence.empty()) {
            text(box.x + 10, detailBase, model_.evidence, Color::Muted, small_, box.w - 20);
            detailBase -= m.smallHeight;
        }
        if (!model_.detail.empty())
            text(box.x + 10, detailBase, model_.detail, Color::Muted, small_, box.w - 20);
    }

    void drawBanner() {
        if (!plan_.hasBanner) return;
        const Metrics& m = plan_.metrics;
        const Rect box {m.pad, plan_.bannerTop, plan_.width - 2 * m.pad, plan_.bannerHeight};
        paint(box, kCardRadius, Color::Card);
        outline(box, kCardRadius,
                model_.banner.tone == Tone::Error ? Color::Danger : Color::AccentDeep);
        const int reserve = model_.banner.action.empty() ? 12 : 116;
        text(box.x + 12, baseline(box, small_), model_.banner.text,
             model_.banner.tone == Tone::Error ? Color::Danger : Color::Text, small_,
             box.w - 24 - reserve);
        if (model_.banner.action == "cancel")
            button({plan_.width - m.pad - 84, box.y + 2, 80, m.buttonHeight}, "banner:cancel",
                   "Cancelar", false, true);
        if (model_.banner.action == "retry")
            button({plan_.width - m.pad - 108, box.y + 2, 104, m.buttonHeight}, "banner:retry",
                   "Tentar de novo", false, true);
    }

    void drawCredentials() {
        if (!plan_.hasCredentials) return;
        const Metrics& m = plan_.metrics;
        const int pad = m.pad;
        text(pad, plan_.credentialsTop + m.gap + small_->ascent, model_.credentials.prompt,
             Color::Muted, small_, plan_.width - 2 * pad);
        const int fieldY = plan_.credentialsTop + m.gap * 2 + m.smallHeight;
        const Rect field {pad, fieldY, plan_.width - 2 * pad - 100, m.buttonHeight};
        paint(field, kButtonRadius, Color::Hover);
        outline(field, kButtonRadius, focusKey_ == "secret:field" ? Color::Accent : Color::Border);
        // A05.2: três caminhos explícitos — placeholder, revelado desenhado a partir de
        // `secret_` sem cópia, e mascarado (pontos, onde `maskSecret` é seguro).
        if (secret_.empty())
            text(field.x + 10, baseline(field, normal_), "Palavra-passe", Color::Muted, normal_,
                 field.w - 20);
        else if (reveal_)
            drawSecret(field.x + 10, baseline(field, normal_), Color::Text, normal_, field.w - 20);
        else
            text(field.x + 10, baseline(field, normal_), maskSecret(codepoints(secret_)),
                 Color::Text, normal_, field.w - 20);
        button({plan_.width - pad - 96, fieldY, 96, m.buttonHeight}, "secret:reveal",
               reveal_ ? "Ocultar" : "Mostrar", false, true);
        const int buttonY = fieldY + m.buttonHeight + m.gap;
        button({plan_.width - pad - 180, buttonY, 84, m.buttonHeight}, "secret:cancel", "Cancelar",
               false, true);
        button({plan_.width - pad - 88, buttonY, 84, m.buttonHeight}, "secret:submit", "Ligar",
               true, !model_.credentials.busy);
        if (!model_.credentials.errorText.empty())
            text(pad, buttonY + m.buttonHeight + m.gap + small_->ascent,
                 model_.credentials.errorText, Color::Danger, small_, plan_.width - 2 * pad);
    }

    void drawRow(const Row& row, Rect box) {
        const Metrics& m = plan_.metrics;
        paint(box, kCardRadius, row.inUse ? Color::Hover : Color::Card);
        if (row.inUse) paint({box.x, box.y + 8, 3, box.h - 16}, 1, Color::Accent);
        const int actions = (row.canDisconnect ? 1 : 0) + (row.canForget ? 1 : 0);
        const int actionReserve = actions ? actions * kActionWidth + 4 : 12;
        const int rightReserve = row.right.empty() ? 8 : 44;
        const int textX = box.x + m.pad + (row.hasBars ? 26 : 0);
        if (row.hasBars)
            bars({box.x + 12, box.y + (box.h - m.barsHeight) / 2, m.barsWidth, m.barsHeight},
                 row.bars, row.inUse ? Color::Accent : Color::Text, Color::Border);
        // Título e subtítulo centrados no cartão, pelas medidas reais das fontes.
        const int titleBase = box.y + (box.h - m.textHeight - m.smallHeight) / 2 + normal_->ascent;
        const int subBase = titleBase + normal_->descent + small_->ascent;
        text(textX, titleBase, row.title,
             row.enabled ? Color::Text : Color::Muted, normal_,
             box.w - (textX - box.x) - actionReserve - rightReserve);
        std::string sub = row.subtitle;
        if (sub.empty()) sub = row.disabledReason;   // o motivo diz-se em texto, não em %
        const Color subColor = row.tone == Tone::Error ? Color::Danger
                             : row.tone == Tone::Link ? Color::Accent : Color::Muted;
        text(textX, subBase, sub,
             row.enabled ? subColor : Color::Muted, small_,
             box.w - (textX - box.x) - actionReserve - rightReserve);
        if (!row.right.empty())
            text(box.x + box.w - actionReserve - width(row.right, small_),
                 subBase, row.right, Color::Muted, small_);
        int slot = 0;
        if (row.canForget) {
            const bool confirm = !row.profilePath.empty() && row.profilePath == forgetPath_ &&
                                 nigor_net_client::nowMs() < forgetUntil_;
            button(cardActionRect(plan_, box, slot++), row.key + ":forget",
                   confirm ? "Confirmar?" : "Esquecer", false, true);
        }
        if (row.canDisconnect)
            button(cardActionRect(plan_, box, slot), row.key + ":off", "Desligar", false, true);
        if (focusKey_ == row.key) ring(box);
    }

    void drawSections() {
        const Metrics& m = plan_.metrics;
        if (model_.ethernet.visible) {
            text(m.pad, baseline({0, plan_.ethernetTop, 0, m.sectionHeight}, small_),
                 model_.ethernet.label, Color::Muted, small_, plan_.width - 2 * m.pad);
            for (std::size_t index = 0; index < model_.ethernet.rows.size(); ++index)
                drawRow(model_.ethernet.rows[index], ethernetCard(plan_, index));
        }
        if (!model_.wifi.visible) return;
        text(m.pad, baseline({0, plan_.wifiTop, 0, m.sectionHeight}, small_), model_.wifi.label,
             Color::Muted, small_, plan_.width - 2 * m.pad - 150);
        const int scanX = plan_.width - m.pad - kScanWidth;
        button({scanX, plan_.wifiTop + (m.sectionHeight - m.buttonHeight) / 2, kScanWidth,
                m.buttonHeight}, "wifi:scan", "Procurar", false, model_.scanActionReason.empty());
        // Sem rádio não há interruptor: um controlo que não pode funcionar não se desenha.
        if (model_.wifi.hasToggle)
            toggle({scanX - kCardGap - m.toggleWidth,
                    plan_.wifiTop + (m.sectionHeight - m.toggleHeight) / 2, m.toggleWidth,
                    m.toggleHeight}, model_.wifi.toggleOn);

        XRectangle clip {};
        clip.x = 0;
        clip.y = static_cast<short>(plan_.listTop);
        clip.width = static_cast<unsigned short>(plan_.width);
        clip.height = static_cast<unsigned short>(plan_.listHeight);
        XSetClipRectangles(display_, gc_, 0, 0, &clip, 1, Unsorted);
        // O GC só recorta as formas; o texto é do Xft e tem o seu próprio recorte.
        // Sem ele, as linhas roladas escreviam por cima do rodapé.
        XftDrawSetClipRectangles(draw_, 0, 0, &clip, 1);
        for (std::size_t index = 0; index < model_.wifi.rows.size(); ++index)
            drawRow(model_.wifi.rows[index], rowCard(plan_, index));
        XSetClipMask(display_, gc_, None);
        XftDrawSetClip(draw_, nullptr);

        if (plan_.listHeight > 0) {
            if (model_.wifi.rows.empty()) {
                // O estado vazio é do modelo (ex.: "Nenhum adaptador Wi-Fi detetado.");
                // um aviso transitório não o substitui.
                text(m.pad, plan_.listTop + m.gap + small_->ascent, model_.wifi.emptyMessage,
                     Color::Muted, small_, plan_.width - 2 * m.pad);
            } else if (maxScroll(plan_) > 0) {
                const int stride = m.cardHeight + kCardGap;
                const int total = static_cast<int>(model_.wifi.rows.size()) * stride;
                const int size = std::max(15, plan_.listHeight * plan_.listHeight / total);
                const int y = plan_.listTop + (plan_.listHeight - size) * clampScroll(plan_) /
                                                    std::max(1, maxScroll(plan_));
                paint({plan_.width - 8, y, 3, size}, 1, Color::AccentDeep);
            }
        }
    }

    void drawFooter() {
        const Metrics& m = plan_.metrics;
        const Rect box {m.pad, plan_.footerTop, plan_.width - 2 * m.pad, m.footerHeight};
        if (!notice_.empty())
            text(box.x, baseline(box, small_), notice_, Color::Muted, small_, box.w);
        else if (!model_.notice.empty())
            text(box.x, baseline(box, small_), model_.notice, Color::Muted, small_, box.w);
        else if (!model_.scanActionReason.empty() && model_.wifi.visible)
            text(box.x, baseline(box, small_), model_.scanActionReason, Color::Muted, small_,
                 box.w);
        else
            text(box.x, baseline(box, small_), model_.footer, Color::Muted, small_, box.w);
    }

    void publish() {
        if (!inspect_) return;
        std::ostringstream out;
        out << "state=" << stateName(model_.state) << "\nheadline=" << model_.headline
            << "\nseq=" << model_.seq << "\nicon="
            << nigor_network_icon::name(deriveIcon(model_)) << "\nfocus=" << focusKey_
            << "\nhover=" << hoverKey_ << "\nscroll=" << clampScroll(plan_) << "\nsize="
            << width_ << "x" << height_ << "\nlist=" << plan_.listTop << "+" << plan_.listHeight
            << "\nwifi_rows=" << model_.wifi.rows.size() << "\nempty=" << model_.wifi.emptyMessage
            << "\nethernet_rows="
            << model_.ethernet.rows.size() << "\nbanner=" << (model_.banner.visible ? 1 : 0)
            << "\nbanner_action=" << model_.banner.action << "\ncredentials="
            << (model_.credentials.visible ? 1 : 0) << "\nsecret_len=" << secret_.size()
            << "\nreveal=" << (reveal_ ? 1 : 0) << "\nop=" << opId_ << "\nnotice=" << notice_
            << "\nscan_reason=" << model_.scanActionReason << "\nradio="
            << (model_.wifi.toggleOn ? 1 : 0)
            // `supported=` é hardware presente (P4), não "a secção aparece".
            << "\nsupported=" << (snapshot_.wifiHwPresent ? 1 : 0)
            << "\nstale=" << (snapshot_.stale ? 1 : 0)
            << "\nscanning=" << (model_.scanning ? 1 : 0) << "\nfont=" << fontPx_ << "\n";
        const std::string body = out.str();
        XChangeProperty(display_, window_, stateAtom_, XA_STRING, 8, PropModeReplace,
                        reinterpret_cast<const unsigned char*>(body.data()),
                        static_cast<int>(body.size()));
    }

    void draw() {
        plan_.scrollOffset = clampScroll(plan_);
        controls_ = controlsFor(plan_, model_);
        {
            int rx = 0, ry = 0;
            Window child = None;
            XTranslateCoordinates(display_, window_, RootWindow(display_, screen_), 0, 0, &rx, &ry, &child);
            if (rx != glassX_ || ry != glassY_ || glass_.w != width_ || glass_.h != height_) {
                glass_.open(display_, screen_, rx, ry, width_, height_, nigor_appearance::r2, true);
                glassX_ = rx; glassY_ = ry;
            }
        }
        if (!glass_.paint(display_, pixmap_, gc_)) paint({0, 0, width_, height_}, 0, Color::Background);
        drawHeader();
        drawStatus();
        drawBanner();
        drawCredentials();
        drawSections();
        drawFooter();
        if (const Control* control = findControl(controls_, focusKey_))
            if (control->enabled) {
                const Rect box = focusRect(plan_, *control);
                if (box.h > 0) ring(box);
            }
        publish();
        XCopyArea(display_, pixmap_, window_, gc_, 0, 0, static_cast<unsigned>(width_),
                  static_cast<unsigned>(height_), 0, 0);
        XFlush(display_);
        dirty_ = false;
    }

    // ---------------- modelo / plano ----------------
    static int lineHeight(const XftFont* font) { return font->ascent + font->descent; }
    void rebuild() {
        // Alturas de linha reais quando as fontes já estão abertas; antes disso, o nominal.
        nigor_net_theme::Fonts lines = nigor_net_theme::fontsFor(fontPx_);
        if (normal_ && small_ && heading_)
            lines = {lineHeight(normal_), lineHeight(small_), lineHeight(heading_)};
        plan_ = buildPlan(model_, metricsFor(lines), width_, height_);
        // Cada atualização da rede refaz o plano: sem repor a posição, a lista
        // voltava ao topo a cada segundo e a roda do rato parecia não funcionar.
        applyScroll();
    }
    // clampScroll() lê plan_.scrollOffset: é preciso pôr lá primeiro a posição pedida.
    // Antes fazia-se `plan_.scrollOffset = scroll_ = clampScroll(plan_)`, que limitava o
    // valor ANTIGO (zero) e deitava fora o pedido — a roda e o Page Down nunca rolavam.
    void applyScroll() {
        plan_.scrollOffset = scroll_;
        plan_.scrollOffset = scroll_ = clampScroll(plan_);
    }

    void refresh() {
        if (!source_ || !source_->snapshot(snapshot_) || !guard_.apply(snapshot_)) {
            if (!source_ || !source_->ready()) {
                model_ = PanelModel {};
                model_.state = NetState::Unknown;
                model_.headline = "A verificar o estado da rede";
                model_.detail = source_ ? source_->lastError() : std::string();
                model_.footer = "Esc: fechar";
            }
            rebuild();
            dirty_ = true;
            return;
        }
        const bool hadCredentials = model_.credentials.visible;
        // Em fixture é o ficheiro que declara o instante de avaliação (B02); no
        // caminho live é o relógio monotónico real, comparável com `observed_ms`.
        const long long clock = source_->clockMs() > 0 ? source_->clockMs() : nigor_net_view::nowMs();
        model_ = derive(snapshot_, clock, dismissed_);
        rebuild();
        controls_ = controlsFor(plan_, model_);
        // Um controlo que saiu do anel (linha clipada, campo inerte) não pode manter
        // o anel nem engolir teclas.
        const std::vector<std::string> ring = focusRing(controls_);
        if (!focusKey_.empty() && std::find(ring.begin(), ring.end(), focusKey_) == ring.end())
            focusKey_.clear();
        // Não focar um campo inerte: enquanto a operação corre e o campo não é
        // editável, as teclas vão para o anel, não para a password.
        if (model_.credentials.visible && !hadCredentials && !model_.credentials.busy &&
            findControl(controls_, "secret:field"))
            focusKey_ = "secret:field";
        dirty_ = true;
    }

    // ---------------- credenciais ----------------
    // A05: apaga a *alocação inteira*, não só o tamanho lógico. `clear()` sozinho
    // deixava na cauda os bytes de uma password anterior mais longa. O `resize(capacity)`
    // é legítimo (size <= capacity) e é o que permite escrever até ao fim do buffer.
    void clearSecret() {
        if (secret_.capacity() > 0) {
            secret_.resize(secret_.capacity(), '\0');
            explicit_bzero(secret_.data(), secret_.size());
            secret_.clear();
        }
        reveal_ = false;
        // NA-7: a memória limpa e os pixéis são dois estados distintos. Sem marcar o
        // painel como sujo, um segredo *revelado* continua desenhado até outro evento
        // repintar — limpar a alocação não limpa o ecrã.
        dirty_ = true;
    }

    // ---------------- ações ----------------
    const Row* rowForKey(const std::string& key) const {
        for (const auto& row : model_.wifi.rows) if (row.key == key) return &row;
        for (const auto& row : model_.ethernet.rows) if (row.key == key) return &row;
        return nullptr;
    }

    void act(const Control& control) {
        notice_.clear();
        switch (control.action) {
            case Action::Close:
                running_ = false;
                return;
            case Action::ToggleWifi:
                opId_ = source_->requestWifiEnabled(!model_.wifi.toggleOn);
                break;
            case Action::Scan:
                opId_ = source_->requestScan();
                break;
            case Action::Connect: {
                // A identidade vem da linha (A03/A04): `deviceId` para o destino,
                // `ssidBytes` para o NetworkManager, `ssid` só para o texto.
                const Row* row = rowForKey(control.key);
                if (!row) break;
                opId_ = source_->requestConnect(row->deviceId, row->ssid, row->ssidBytes, secret_);
                dismissed_.clear();
                clearSecret();
                break;
            }
            case Action::Disconnect:
                opId_ = source_->requestDisconnect(control.target);
                break;
            case Action::Cancel:
                if (control.opId.empty() && control.key == "secret:cancel") {
                    // Nada em curso: "Cancelar" dispensa o pedido desta rede, em vez
                    // de fingir que cancelou alguma coisa.
                    dismissed_ = control.target;
                    clearSecret();
                } else {
                    opId_ = source_->requestCancel(control.opId);
                    dismissed_.clear();
                }
                break;
            case Action::Retry: {
                // Repete a MESMA operação, com a identidade que o backend publicou
                // (A03): `target` de um `connect` é o nome apresentado, nunca bytes.
                const Operation* op = findOperation(snapshot_, model_.banner.opId);
                if (!op) break;
                if (op->kind == "connect") {
                    const std::string ssid = op->ssid.empty() ? op->target : op->ssid;
                    const std::string device = op->deviceId.empty() ? wirelessDeviceId(snapshot_)
                                                                     : op->deviceId;
                    opId_ = source_->requestConnect(device, ssid, ssidBytesFor(snapshot_, ssid),
                                                   secret_);
                    clearSecret();
                } else if (op->kind == "disconnect") {
                    opId_ = source_->requestDisconnect(op->deviceId);
                } else if (op->kind == "forget") {
                    opId_ = source_->requestForget(op->target);
                } else if (op->kind == "set_wifi_enabled") {
                    opId_ = source_->requestWifiEnabled(op->target != "disabled");
                } else {
                    opId_ = source_->requestScan();
                }
                dismissed_.clear();
                break;
            }
            case Action::SubmitCredential:
                opId_ = source_->requestConnect(model_.credentials.deviceId,
                                                model_.credentials.ssid,
                                                model_.credentials.ssidBytes, secret_);
                dismissed_.clear();
                clearSecret();
                break;
            case Action::Forget: {
                const long long now = nigor_net_client::nowMs();
                if (control.target == forgetPath_ && now < forgetUntil_) {
                    opId_ = source_->requestForget(control.target);
                    if (!opId_.empty()) notice_ = "A esquecer a rede…";
                    forgetPath_.clear();
                    forgetUntil_ = 0;
                } else {
                    forgetPath_ = control.target;
                    forgetUntil_ = now + 5000;
                    notice_ = "Esquecer esta rede? Confirma em \"Confirmar?\".";
                }
                dirty_ = true;
                return;
            }
            case Action::ToggleSecret:
                reveal_ = !reveal_;
                break;
            case Action::FocusField:
            case Action::Inactive:
                return;
        }
        if (opId_.empty() && !source_->lastError().empty()) notice_ = source_->lastError();
        dirty_ = true;
    }

    void moveFocus(int delta) {
        const std::vector<std::string> ring = focusRing(controls_);
        if (ring.empty()) return;
        const auto position = std::find(ring.begin(), ring.end(), focusKey_);
        int index = position == ring.end() ? 0 : static_cast<int>(position - ring.begin());
        index = (index + delta + static_cast<int>(ring.size())) % static_cast<int>(ring.size());
        focusKey_ = ring[static_cast<std::size_t>(index)];
        revealFocus();
        dirty_ = true;
    }

    void revealFocus() {
        const Control* control = findControl(controls_, focusKey_);
        if (!control || plan_.listHeight <= 0) return;
        const int top = control->rect.y;
        if (top < plan_.listTop) scroll_ -= plan_.listTop - top;
        else if (top + control->rect.h > plan_.listTop + plan_.listHeight)
            scroll_ += top + control->rect.h - (plan_.listTop + plan_.listHeight);
        applyScroll();
        controls_ = controlsFor(plan_, model_);
    }

    void type(const std::string& bytes) {
        if (focusKey_ != "secret:field" || model_.credentials.busy) return;
        // A05.1: o que exceda o limite é ignorado, não truncado — um evento que não cabe
        // por inteiro não entra. Truncar em silêncio daria uma password errada a submeter.
        if (secret_.size() + bytes.size() > kSecretMaxBytes) return;
        secret_ += bytes;
        dirty_ = true;
    }

    void backspace() {
        // A mesma guarda do `type`: com o campo inerte nenhuma tecla o atravessa.
        if (focusKey_ != "secret:field" || model_.credentials.busy || secret_.empty()) return;
        std::size_t start = secret_.size() - 1;
        while (start > 0 && (static_cast<unsigned char>(secret_[start]) & 0xC0) == 0x80) --start;
        secret_.erase(start);
        dirty_ = true;
    }

    void press(XButtonEvent event) {
        if (event.button != Button1) {
            if (event.button != Button4 && event.button != Button5) return;
            scroll_ += event.button == Button5 ? 60 : -60;
            applyScroll();
            controls_ = controlsFor(plan_, model_);
            dirty_ = true;
            return;
        }
        XSetInputFocus(display_, window_, RevertToParent, event.time);
        const Control* hit = hitTest(controls_, event.x, event.y);
        if (!hit) return;
        focusKey_ = hit->key;
        act(*hit);
    }

    void hover(int x, int y) {
        const Control* hit = hitTest(controls_, x, y);
        const std::string key = hit ? hit->key : std::string();
        if (key != hoverKey_) {
            hoverKey_ = key;
            dirty_ = true;
        }
        Cursor cursor = arrow_;
        if (hit && hit->action == Action::FocusField) cursor = caret_;
        else if (hit) cursor = hand_;
        XDefineCursor(display_, window_, cursor);
    }

    void key(XKeyEvent event) {
        KeySym symbol = NoSymbol;
        KeyBuffer buffer;  // A05.3: limpa `raw` e `text` seja qual for o caminho de saída
        const int length =
            XLookupString(&event, buffer.raw, sizeof buffer.raw - 1, &symbol, nullptr);
        if (symbol == XK_Escape) {
            if (!secret_.empty() || reveal_) clearSecret();
            else running_ = false;
            dirty_ = true;
            return;
        }
        if (symbol == XK_Tab || symbol == XK_ISO_Left_Tab) {
            const bool backwards = symbol == XK_ISO_Left_Tab || (event.state & ShiftMask) != 0;
            moveFocus(backwards ? -1 : 1);
            return;
        }
        if (symbol == XK_Up) { moveFocus(-1); return; }
        if (symbol == XK_Down) { moveFocus(1); return; }
        if (symbol == XK_Page_Up || symbol == XK_Page_Down) {
            scroll_ += (symbol == XK_Page_Down ? 1 : -1) * std::max(40, plan_.listHeight - 40);
            applyScroll();
            controls_ = controlsFor(plan_, model_);
            dirty_ = true;
            return;
        }
        if (symbol == XK_space && focusKey_ == "secret:field") {
            // C-01: no campo do segredo o espaço é texto, não activação. Com o campo
            // inerte (a submeter) `type` recusa e nada acontece — também não activa.
            type(" ");
            return;
        }
        if (symbol == XK_Return || symbol == XK_KP_Enter || symbol == XK_space) {
            if (const Control* control = findControl(controls_, focusKey_);
                control && control->enabled)
                act(*control);
            return;
        }
        if (symbol == XK_Delete) {
            if (const Control* off = findControl(controls_, focusKey_ + ":off");
                off && off->enabled) {
                focusKey_ = off->key;
                act(*off);
            }
            return;
        }
        if (symbol == XK_BackSpace) { backspace(); return; }
        if (length > 0 && static_cast<unsigned char>(buffer.raw[0]) >= 32) {
            buffer.text.assign(buffer.raw, static_cast<std::size_t>(length));
            type(buffer.text);
        }
    }

    // ---------------- janela ----------------
    void shapeCorners() {
        int eventBase = 0, errorBase = 0;
        if (!XShapeQueryExtension(display_, &eventBase, &errorBase)) return;
        if (width_ <= 0 || height_ <= 0) return;
        const int radius = kWindowRadius;
        Pixmap mask = XCreatePixmap(display_, window_, static_cast<unsigned>(width_),
                                    static_cast<unsigned>(height_), 1);
        if (!mask) return;
        GC maskGc = XCreateGC(display_, mask, 0, nullptr);
        XSetForeground(display_, maskGc, 0);
        XFillRectangle(display_, mask, maskGc, 0, 0, static_cast<unsigned>(width_),
                       static_cast<unsigned>(height_));
        XSetForeground(display_, maskGc, 1);
        XFillRectangle(display_, mask, maskGc, radius, 0, static_cast<unsigned>(width_ - 2 * radius),
                       static_cast<unsigned>(height_));
        XFillRectangle(display_, mask, maskGc, 0, radius, static_cast<unsigned>(width_),
                       static_cast<unsigned>(height_ - 2 * radius));
        for (int quadrant = 0; quadrant < 4; ++quadrant) {
            const int x = quadrant % 2 == 0 ? 0 : width_ - 2 * radius;
            const int y = quadrant < 2 ? 0 : height_ - 2 * radius;
            XFillArc(display_, mask, maskGc, x, y, 2 * radius, 2 * radius, 0, 360 * 64);
        }
        XShapeCombineMask(display_, window_, ShapeBounding, 0, 0, mask, ShapeSet);
        XFreeGC(display_, maskGc);
        XFreePixmap(display_, mask);
    }

    void resize(int newWidth, int newHeight) {
        width_ = std::max(kMinWidth, newWidth);
        height_ = std::max(kLogicalMinHeight, newHeight);
        if (draw_) XftDrawDestroy(draw_);
        if (pixmap_) XFreePixmap(display_, pixmap_);
        pixmap_ = XCreatePixmap(display_, window_, static_cast<unsigned>(width_),
                                static_cast<unsigned>(height_),
                                static_cast<unsigned>(DefaultDepth(display_, screen_)));
        draw_ = XftDrawCreate(display_, pixmap_, DefaultVisual(display_, screen_),
                              DefaultColormap(display_, screen_));
        shapeCorners();
        rebuild();
        dirty_ = true;
    }

    bool applyAnchor(const Anchor& anchor, bool wasMapped) {
        const auto placement = placePanel(anchor, mixer_anchor::monitors(display_), kPanelWidth,
                                         kPreferredHeight, mixer_anchor::workArea(display_));
        if (!placement) {
            std::fprintf(stderr,
                         "nigor-network: não existe área visível para ancorar o painel\n");
            return false;
        }
        const Placement p = *placement;
        XSizeHints hints {};
        hints.flags = PMinSize | PPosition | USPosition;
        hints.min_width = kMinWidth;
        hints.min_height = kLogicalMinHeight;
        hints.width = p.width;
        hints.height = p.height;
        hints.x = p.x;
        hints.y = p.y;
        XSetWMNormalHints(display_, window_, &hints);
        if (wasMapped) {
            // Um dono maximizado tem de repôr-se antes de o WM tratar do novo
            // ConfigureRequest. Sem regra global no WM e sem override_redirect.
            XEvent event {};
            event.xclient.type = ClientMessage;
            event.xclient.window = window_;
            event.xclient.message_type = netWmState_;
            event.xclient.format = 32;
            event.xclient.data.l[0] = 0;
            event.xclient.data.l[1] = static_cast<long>(maximizedV_);
            event.xclient.data.l[2] = static_cast<long>(maximizedH_);
            XSendEvent(display_, DefaultRootWindow(display_), False,
                       SubstructureNotifyMask | SubstructureRedirectMask, &event);
        }
        if (p.width != width_ || p.height != height_) resize(p.width, p.height);
        XMoveResizeWindow(display_, window_, p.x, p.y, static_cast<unsigned>(p.width),
                          static_cast<unsigned>(p.height));
        origin_ = anchor;
        return true;
    }

    bool createWindow() {
        screen_ = DefaultScreen(display_);
        Visual* visual = DefaultVisual(display_, screen_);
        const Colormap colormap = DefaultColormap(display_, screen_);
        const auto patterns = nigor_net_theme::patterns(nigor_net_theme::fontsFor(fontPx_));
        normal_ = XftFontOpenName(display_, screen_, patterns[0].c_str());
        small_ = XftFontOpenName(display_, screen_, patterns[1].c_str());
        heading_ = XftFontOpenName(display_, screen_, patterns[2].c_str());
        if (!normal_ || !small_ || !heading_) {
            std::fprintf(stderr, "nigor-network: fonte indisponível (%s)\n", patterns[2].c_str());
            return false;
        }
        for (int index = 0; index < nigor_net_theme::Count; ++index) {
            if (!XftColorAllocName(display_, visual, colormap,
                                   nigor_appearance::panel(nigor_appearance::light())[static_cast<std::size_t>(index)],
                                   &colors_[static_cast<std::size_t>(index)])) {
                std::fprintf(stderr, "nigor-network: cor indisponível %s\n",
                             nigor_appearance::panel(nigor_appearance::light())[static_cast<std::size_t>(index)]);
                return false;
            }
        }
        nigor_appearance::subscribe(display_);
        window_ = XCreateSimpleWindow(display_, RootWindow(display_, screen_), 80, 40,
                                      static_cast<unsigned>(width_),
                                      static_cast<unsigned>(height_), 0, ink(Color::Background),
                                      ink(Color::Background));
        XStoreName(display_, window_, kPanelTitle);
        XClassHint classHint {const_cast<char*>("nigor-network"),
                              const_cast<char*>("NigorNetwork")};
        XSetClassHint(display_, window_, &classHint);
        unsigned long motif[] = {2, 0, 0, 0, 0};
        const Atom motifAtom = XInternAtom(display_, "_MOTIF_WM_HINTS", False);
        XChangeProperty(display_, window_, motifAtom, motifAtom, 32, PropModeReplace,
                        reinterpret_cast<unsigned char*>(motif), 5);
        XSizeHints hints {};
        hints.flags = PMinSize;
        hints.min_width = kMinWidth;
        hints.min_height = kLogicalMinHeight;
        XSetWMNormalHints(display_, window_, &hints);
        wmDelete_ = XInternAtom(display_, "WM_DELETE_WINDOW", False);
        wmProtocols_ = XInternAtom(display_, "WM_PROTOCOLS", False);
        stateAtom_ = XInternAtom(display_, kStateProperty, False);
        netWmState_ = XInternAtom(display_, "_NET_WM_STATE", False);
        maximizedV_ = XInternAtom(display_, "_NET_WM_STATE_MAXIMIZED_VERT", False);
        maximizedH_ = XInternAtom(display_, "_NET_WM_STATE_MAXIMIZED_HORZ", False);
        XSetWMProtocols(display_, window_, &wmDelete_, 1);
        XSelectInput(display_, window_,
                     ExposureMask | StructureNotifyMask | ButtonPressMask | PointerMotionMask |
                         KeyPressMask | FocusChangeMask | LeaveWindowMask);
        gc_ = XCreateGC(display_, window_, 0, nullptr);
        arrow_ = XCreateFontCursor(display_, XC_left_ptr);
        hand_ = XCreateFontCursor(display_, XC_hand2);
        caret_ = XCreateFontCursor(display_, XC_xterm);
        XkbSetDetectableAutoRepeat(display_, True, nullptr);
        resize(width_, height_);
        if (origin_ && !applyAnchor(*origin_, false)) return false;
        XMapWindow(display_, window_);
        return true;
    }

    void reloadTheme() {
        const auto& hex=nigor_appearance::panel(nigor_appearance::light());
        std::array<XftColor,nigor_net_theme::Count> next{};
        for(std::size_t i=0;i<next.size();++i) {
            if(!XftColorAllocName(display_,DefaultVisual(display_,screen_),DefaultColormap(display_,screen_),hex[i],&next[i])) {
                for(std::size_t j=0;j<i;++j)XftColorFree(display_,DefaultVisual(display_,screen_),DefaultColormap(display_,screen_),&next[j]);
                return;
            }
        }
        for(auto& col:colors_)XftColorFree(display_,DefaultVisual(display_,screen_),DefaultColormap(display_,screen_),&col);
        colors_=next;dirty_=true;
    }

    void loop() {
        while (running_) {
            source_->tick();          // drena o eventfd do backend; sem isto o live nunca actualiza
            if (source_->takeChanged()) refresh();
            if (dirty_) draw();
            const int xFd = ConnectionNumber(display_);
            const int serviceFd = source_->waitFd();
            if (serviceFd >= 0 && !XPending(display_)) {
                std::array<pollfd, 2> descriptors {{pollfd {xFd, POLLIN, 0},
                                                 pollfd {serviceFd, POLLIN, 0}}};
                ::poll(descriptors.data(), static_cast<nfds_t>(descriptors.size()), -1);
                continue;
            }
            XEvent event {};
            XNextEvent(display_, &event);
            if(nigor_appearance::changed(display_,event)){reloadTheme();continue;}       // bloqueia: sem polling nem timers
            if (event.type == MotionNotify)
                while (XPending(display_)) {
                    XEvent next {};
                    XPeekEvent(display_, &next);
                    if (next.type != MotionNotify || next.xmotion.window != window_) break;
                    XNextEvent(display_, &event);
                }
            switch (event.type) {
                case Expose: dirty_ = true; break;
                case MapNotify:
                    // Foco só depois do mapeamento: pedi-lo antes dá BadMatch no WM real
                    // (defeito NETWORK-007). Sem WM, é isto que torna o painel utilizável
                    // pelo teclado; com WM, o WM continua a decidir o foco.
                    if (event.xmap.window == window_ && !focusRequested_) {
                        focusRequested_ = true;
                        XSetInputFocus(display_, window_, RevertToParent, CurrentTime);
                        XFlush(display_);
                    }
                    break;
                case ConfigureNotify:
                    if (event.xconfigure.window == window_ &&
                        (event.xconfigure.width != width_ || event.xconfigure.height != height_))
                        resize(event.xconfigure.width, event.xconfigure.height);
                    break;
                case ButtonPress: press(event.xbutton); break;
                case MotionNotify: hover(event.xmotion.x, event.xmotion.y); break;
                case LeaveNotify:
                    if (!hoverKey_.empty()) { hoverKey_.clear(); dirty_ = true; }
                    break;
                case KeyPress: key(event.xkey); break;
                case FocusOut:
                    if (event.xfocus.mode != NotifyGrab && event.xfocus.mode != NotifyUngrab) {
                        Window focus = None;
                        int revert = 0;
                        XGetInputFocus(display_, &focus, &revert);
                        if (focus != window_) clearSecret();   // segredo nunca visível sem foco
                    }
                    break;
                case UnmapNotify:
                    if (event.xany.window == window_) clearSecret();
                    break;
                case ClientMessage: {
                    Anchor requested {};
                    if (instance_.activation(event, &requested)) {
                        if (requested.valid()) applyAnchor(requested, true);
                        nigor_net_instance::Instance::activate(display_, window_);
                        refresh();
                        break;
                    }
                    if (event.xclient.window == window_ &&
                        event.xclient.message_type == wmProtocols_ && event.xclient.format == 32 &&
                        static_cast<Atom>(event.xclient.data.l[0]) == wmDelete_)
                        running_ = false;
                    break;
                }
                default: break;
            }
        }
    }

    void teardown() {
        clearSecret();
        if (!display_) return;
        Visual* visual = DefaultVisual(display_, screen_);
        const Colormap colormap = DefaultColormap(display_, screen_);
        if (draw_) XftDrawDestroy(draw_);
        if (pixmap_) XFreePixmap(display_, pixmap_);
        if (gc_) XFreeGC(display_, gc_);
        if (arrow_) XFreeCursor(display_, arrow_);
        if (hand_) XFreeCursor(display_, hand_);
        if (caret_) XFreeCursor(display_, caret_);
        for (auto& color : colors_) XftColorFree(display_, visual, colormap, &color);
        if (normal_) XftFontClose(display_, normal_);
        if (small_) XftFontClose(display_, small_);
        if (heading_) XftFontClose(display_, heading_);
        if (window_) XDestroyWindow(display_, window_);
    }

public:
    int run(int argc, char** argv) {
        std::string fixturePath;
        std::size_t step = 0;
        std::string mode = "live";
        bool liveReadOnly = false;
        for (int index = 1; index < argc; ++index) {
            const std::string argument = argv[index];
            if (argument == "--inspect") inspect_ = true;
            else if (argument == "--fixture" && index + 1 < argc) {
                fixturePath = argv[++index];
                mode = "fixture";
            } else if (argument == "--fixture-step" && index + 1 < argc) {
                try { step = static_cast<std::size_t>(std::stoul(argv[++index])); }
                catch (...) { return 2; }
            } else if (argument == "--live") mode = "live";
            else if (argument == "--live-readonly") { mode = "live"; liveReadOnly = true; }
            else if (argument == "--font-size" && index + 1 < argc) {
                try { fontPx_ = std::clamp(std::stoi(argv[++index]), 10, 20); }
                catch (...) { return 2; }
            } else if (argument == "--anchor" && index + 5 < argc) {
                if (origin_) { std::fprintf(stderr, "nigor-network: âncora duplicada\n"); return 2; }
                const auto parsed = mixer_anchor::parse(argv[index + 1], argv[index + 2],
                                                        argv[index + 3], argv[index + 4],
                                                        argv[index + 5]);
                if (!parsed) { std::fprintf(stderr, "nigor-network: âncora inválida\n"); return 2; }
                origin_ = parsed;
                index += 5;
            } else {
                std::fprintf(stderr,
                             "Usage: nigor-network [--live] [--fixture FICHEIRO] "
                             "[--fixture-step N] [--inspect] [--font-size 10..20] "
                             "[--anchor x y w h bottom|top|left|right]\n");
                return 2;
            }
        }
        if (fixturePath.empty()) fontPx_ = nigor_net_theme::fontSizePx();

        display_ = XOpenDisplay(nullptr);
        if (!display_) {
            std::fprintf(stderr, "nigor-network: sem servidor X11\n");
            return 1;
        }
        const auto ownership = instance_.acquire(display_, mode.c_str(),
                                                 origin_ ? &*origin_ : nullptr);
        if (ownership != nigor_net_instance::Instance::Result::Primary) {
            XCloseDisplay(display_);
            if (ownership == nigor_net_instance::Instance::Result::Forwarded) return 0;
            std::fprintf(stderr, "nigor-network: não foi possível coordenar a instância\n");
            return 1;
        }

        if (!fixturePath.empty()) {
            auto fixture = std::make_unique<nigor_net_client::FixtureSource>();
            std::string failure;
            if (!fixture->load(fixturePath, failure)) {
                std::fprintf(stderr, "nigor-network: %s\n", failure.c_str());
                XCloseDisplay(display_);
                return 1;
            }
            if (step >= fixture->count()) step = fixture->count() - 1;
            fixture->select(step);
            source_ = std::move(fixture);
        } else if (mode == "live") {
            // Painel real: backend NETWORK-003 com operações ligadas (o utilizador clica).
            source_ = std::make_unique<nigor_net_live::LiveSource>(!liveReadOnly);
        } else {
            source_ = std::make_unique<nigor_net_client::UnboundSource>();
        }

        if (!createWindow()) {
            teardown();
            XCloseDisplay(display_);
            return 1;
        }
        refresh();
        loop();
        teardown();
        XCloseDisplay(display_);
        return 0;
    }
};

}  // namespace

int main(int argc, char** argv) {
    Panel panel;
    return panel.run(argc, argv);
}

#pragma once
// NETWORK-005 (QODER) — cliente de rede da barra.
//
// Só leitura: `allow_operations = false` no adapter do Maestro, por isso nenhum
// scan/connect/disconnect/radio pode sair daqui. A barra e o painel não falam
// entre si; cada um instancia o cliente e os dois chamam a mesma função pura
// `nigor_net_view::deriveIcon` → não podem divergir (contrato §11.5).
//
// Não bloqueia: `tick()` é o despacho limitado do backend e `snapshot()` é O(1)
// de posse partilhada. Sem NetworkManager nem D-Bus nada acontece — o ícone fica
// `none` (UNKNOWN) e o arranque da barra não espera por nada (contrato §9, D-6).
//
// Redesenho: a barra só marca `dirty` quando o **glifo** muda, que é a projecção
// dos campos contratados (type/state/internet/signal-bucket). Mudanças de
// snapshot irrelevantes para o glifo não custam frames (contrato §8).

#include <memory>
#include <string>
#include <utility>

#include "ui_live_client.h"
#include "ui_view.h"

namespace nigor_net_bar {

class Client {
    // O backend é criado por `start()`, nunca em init estático: libnm admite um
    // só NMClient por processo e `--selftest`/`--dump` têm de continuar puros.
    std::unique_ptr<nigor_net_live::LiveSource> source_;
    bool started_ = false;
    nigor_net_view::Snapshot view_ {};
    nigor_net_view::PanelModel model_ {};
    nigor_network_icon::State icon_ = nigor_network_icon::State::Absent;
    bool haveView_ = false;
    bool iconChanged_ = false;

public:
    // Depois de a barra decidir correr a UI. Nunca bloqueia: se não houver
    // NetworkManager nem D-Bus, fica tudo em `none`.
    void start() {
        if (started_) return;
        started_ = true;
        try {
            source_ = std::make_unique<nigor_net_live::LiveSource>(false);  // só leitura
        } catch (...) {
            source_.reset();          // sem backend: a barra segue sem rede
            started_ = false;
        }
    }

    // Chamar uma vez por iteração do loop de 500 ms da barra.
    void tick() {
        if (!source_) return;
        source_->tick();
        if (!source_->takeChanged()) return;
        if (!source_->snapshot(view_)) {
            // Sem snapshot: nada é afirmado. O glifo permanece `none`.
            if (haveView_) {
                haveView_ = false;
                model_ = nigor_net_view::PanelModel {};
                setIcon(nigor_net_view::deriveIcon(model_));
            }
            return;
        }
        haveView_ = true;
        model_ = nigor_net_view::derive(view_);
        setIcon(nigor_net_view::deriveIcon(model_));
    }

    // Verdadeiro apenas quando o glifo visível mudou.
    bool takeChanged() {
        const bool value = iconChanged_;
        iconChanged_ = false;
        return value;
    }

    int waitFd() const { return source_ ? source_->waitFd() : -1; }
    bool ready() const { return source_ && source_->ready(); }
    nigor_network_icon::State icon() const { return icon_; }
    const char* iconName() const { return nigor_network_icon::name(icon_); }
    const nigor_net_view::Snapshot& snapshot() const { return view_; }
    const nigor_net_view::PanelModel& model() const { return model_; }
    std::string lastError() const { return source_ ? source_->lastError()
                                                    : std::string("sem cliente de rede"); }

private:
    void setIcon(nigor_network_icon::State next) {
        if (next == icon_) return;
        icon_ = next;
        iconChanged_ = true;
    }
};

}  // namespace nigor_net_bar

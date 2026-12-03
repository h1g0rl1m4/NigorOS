#pragma once
// Dock do NigorOS: lógica pura (sem X), testada no --selftest da barra.
// Ver docs/superpowers/specs/2026-12-03-dock-redesign-design.md.
#include <algorithm>

namespace nigor_dock {

enum class Align { Start, Center, End };

// Cápsula de aplicações e cápsula de estado, em coordenadas da janela da barra (largura do ecrã).
struct Capsules { int appsX, appsW, statusX, statusW; };

// O estado encosta ao fim; as aplicações centram-se no ecrã INTEIRO (não no espaço que sobra),
// encostam ao início ou ficam junto ao estado. Se tocarem no estado deslizam para trás até
// ficarem a `gap` px e, só se ainda assim não couberem, encolhem.
inline Capsules layoutCapsules(int screenW, int appsW, int statusW, int margin, int gap, Align a) {
    Capsules c{};
    c.statusW = statusW;
    c.statusX = screenW - margin - statusW;
    const int limit = c.statusX - gap;   // a cápsula de aplicações acaba antes daqui
    c.appsW = std::max(0, std::min(appsW, limit - margin));
    c.appsX = a == Align::Start ? margin : a == Align::End ? limit - c.appsW : (screenW - c.appsW) / 2;
    c.appsX = std::max(margin, std::min(c.appsX, limit - c.appsW));
    return c;
}

}  // namespace nigor_dock

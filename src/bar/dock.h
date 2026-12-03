#pragma once
// Dock do NigorOS: lógica pura (sem X), testada no --selftest da barra.
// Ver docs/superpowers/specs/2026-12-03-dock-redesign-design.md.
#include <algorithm>
#include <map>
#include <cmath>
#include <numbers>
#include <sstream>
#include <string>
#include <vector>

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

inline std::vector<std::string> parsePinned(const std::string& contents) {
    std::istringstream input(contents);
    std::vector<std::string> ids;
    for (std::string line; std::getline(input, line);) {
        const auto start = line.find_first_not_of(" \t\r");
        if (start == std::string::npos || line[start] == '#') continue;
        line = line.substr(start, line.find_last_not_of(" \t\r") - start + 1);
        if (!line.ends_with(".desktop") || line.find('/') != std::string::npos) continue;
        if (std::find(ids.begin(), ids.end(), line) == ids.end()) ids.push_back(line);
    }
    return ids;
}

struct DockItem {
    std::string id;
    std::vector<unsigned long> wins;
    bool pinned;
};

inline std::vector<DockItem> dockItems(const std::vector<std::string>& pinned,
                                     const std::vector<std::pair<unsigned long, std::string>>& windowApp) {
    std::vector<DockItem> items;
    std::map<std::string, size_t> indices;
    for (const auto& id : pinned) {
        indices.emplace(id, items.size());
        items.push_back({id, {}, true});
    }
    for (const auto& [win, id] : windowApp) {
        const auto [it, added] = indices.emplace(id, items.size());
        if (added) items.push_back({id, {}, false});
        items[it->second].wins.push_back(win);
    }
    return items;
}

inline int fitIcon(int count, int icon, int gap, int space, int& shown) {
    shown = 0;
    if (count < 1) return icon;
    const int size = std::clamp((space + gap) / count - gap, std::min(28, icon), icon);
    shown = std::clamp((space + gap) / (size + gap), 0, count);
    return size;
}

inline std::vector<double> magnify(const std::vector<int>& centers, int icon, double pointer,
                                    double maxScale, bool neighbours, std::vector<double>& positions) {
    positions.assign(centers.begin(), centers.end());
    std::vector<double> scales(centers.size(), 1);
    if (centers.empty() || icon <= 0 || maxScale <= 1) return scales;
    const auto near = std::min_element(centers.begin(), centers.end(), [&](int a, int b) {
        return std::abs(a - pointer) < std::abs(b - pointer);
    });
    const auto anchor = size_t(near - centers.begin());
    const double radius = icon * (neighbours ? 2.5 : 0.5);
    for (size_t i = 0; i < centers.size(); ++i) {
        const double distance = std::abs(centers[i] - pointer);
        if (distance >= radius || (!neighbours && i != anchor)) continue;
        const double value = std::cos(std::numbers::pi * distance / (2 * radius));
        scales[i] += (maxScale - 1) * value * value;
    }
    for (size_t i = anchor + 1; i < centers.size(); ++i)
        positions[i] = positions[i - 1] + centers[i] - centers[i - 1] +
                       icon * (scales[i] + scales[i - 1] - 2) / 2;
    for (size_t i = anchor; i > 0; --i)
        positions[i - 1] = positions[i] + centers[i - 1] - centers[i] -
                           icon * (scales[i - 1] + scales[i] - 2) / 2;
    return scales;
}

enum class Act { Open, NewWindow, ShowAll, Pin, Unpin, Close, CloseAll };

inline std::vector<Act> contextActions(bool pinned, size_t wins, bool launchable) {
    std::vector<Act> actions;
    if (launchable && !wins) actions.push_back(Act::Open);
    if (launchable && wins) actions.push_back(Act::NewWindow);
    if (wins > 1) actions.push_back(Act::ShowAll);
    if (pinned) actions.push_back(Act::Unpin);
    else if (launchable) actions.push_back(Act::Pin);
    if (wins) actions.push_back(wins == 1 ? Act::Close : Act::CloseAll);
    return actions;
}

}  // namespace nigor_dock

#pragma once
// Frontend-only state. No Linux audio API, IPC, filesystem or service access.
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace mixer_view {
struct AudioSessionView {
    std::string id, name;
    int volume = 50;
    bool muted = false, available = true;
    int icon = 0;
};
struct OutputView { std::string id, name; bool available = true; };
struct ViewState {
    AudioSessionView master{"master", "Volume principal", 65, false, true, 0};
    std::vector<AudioSessionView> sessions;
    std::vector<OutputView> outputs;
    std::string selectedOutput;
    AudioSessionView* find(const std::string& id) {
        if (id == master.id) return &master;
        for (auto& s : sessions) if (s.id == id) return &s;
        return nullptr;
    }
    const OutputView* output() const {
        for (const auto& o : outputs) if (o.id == selectedOutput) return &o;
        return nullptr;
    }
    bool enabled(const std::string& id) {
        auto* s = find(id);
        return s && s->available && (id != master.id || (output() && output()->available));
    }
    bool setVolume(const std::string& id, int value) {
        if (!enabled(id)) return false;
        find(id)->volume = std::clamp(value, 0, 100);
        return true;
    }
    bool toggleMute(const std::string& id) {
        if (!enabled(id)) return false;
        auto* s = find(id); s->muted = !s->muted; return true;
    }
    bool selectOutput(const std::string& id) {
        for (const auto& o : outputs) if (o.id == id && o.available) {
            selectedOutput = id; return true;
        }
        return false;
    }
    bool remove(const std::string& id) {
        auto it = std::find_if(sessions.begin(), sessions.end(), [&](const auto& s){ return s.id == id; });
        if (it == sessions.end()) return false;
        sessions.erase(it); return true;
    }
};
struct Rect {
    int x=0, y=0, w=0, h=0;
    bool contains(int px,int py) const { return px>=x && py>=y && px<x+w && py<y+h; }
};
struct Layout {
    int width, height;
    static constexpr int rowHeight=90;
    Rect list() const { return {20,350,std::max(1,width-40),std::max(0,height-440)}; }
    int capacity() const { return list().h/rowHeight; }
    int maxOffset(int count) const { return std::max(0,count-capacity()); }
    Rect masterSlider() const { return {78,190,std::max(1,width-160),30}; }
    Rect sessionSlider(int row) const { return {78,350+row*rowHeight+48,std::max(1,width-160),30}; }
};
// A stable ID, never a vector pointer/index, owns the gesture. Motion updates
// immediately, including outside the window while the X pointer grab is held.
struct SliderDrag {
    std::string id;
    Rect track;
    int pressX=0, offset=0;
    bool moved=false;
    void cancel() { id.clear(); moved=false; }
    bool begin(ViewState& state,const std::string& key,Rect r,int x) {
        cancel(); if (!state.enabled(key) || r.w<=1) return false;
        id=key; track=r; pressX=x;
        const int thumb=r.x+static_cast<int>(std::lround((r.w-1)*state.find(key)->volume/100.0));
        offset=std::abs(x-thumb)<=12 ? x-thumb : 0;
        return true;
    }
    bool motion(ViewState& state,int x) {
        if (id.empty()) return false;
        if (!state.enabled(id)) { cancel(); return false; }
        if (!moved && std::abs(x-pressX)<2) return false;
        moved=true;
        int v=static_cast<int>(std::lround(100.0*(x-offset-track.x)/(track.w-1)));
        return state.setVolume(id,v);
    }
};
} // namespace mixer_view

#pragma once

#include <X11/Xlib.h>
#include <chrono>
#include <cmath>
#include <random>
#include <vector>
#include "appearance.h"
#include "ember.h"

namespace nigor_red_ember {

class Field {
    using Clock = std::chrono::steady_clock;
    static constexpr int interval = 80;
    struct Dot {
        double baseX, y, speed, phase, size;
        int x = 0, py = 0;
        bool visible = false;
    };
    std::vector<Dot> dots_;
    std::mt19937 engine_{std::random_device{}()};
    Clock::time_point last_{};
    int width_ = 0, height_ = 0;
    double speed_ = 1, size_ = 1, light_ = 1;
    unsigned long low_ = 0, high_ = 0;

    double random(double low, double high) {
        return std::uniform_real_distribution<double>(low, high)(engine_);
    }
    void spawn(Dot& dot, bool anywhere) {
        const double edge = random(10, std::max(11, (int)(width_ * .19)));
        dot = {random(0, 1) < .5 ? edge : width_ - edge,
               anywhere ? random(8, height_ - 8) : height_ + 8.0,
               random(7, 17), random(0, 6.28), random(1.0, 2.4)};
    }

public:
    void configure(Display* dpy, int width, int height) {
        using namespace nigor_appearance;
        dots_.clear();
        width_ = width;
        height_ = height;
        if (width < 66 || height < 30 || motion() != Motion::Normal ||
            setting("particles", "enabled") == "false" || highContrast()) return;
        const auto level = setting("particles", "profile");
        auto percent = [](const char* key) {
            const auto v = setting("particles", key);
            return v.empty() ? 1.0 : std::clamp(std::atoi(v.c_str()), 25, 175) / 100.0;
        };
        speed_ = percent("speed");
        size_ = percent("size");
        light_ = percent("glow");
        const auto color = setting("particles", "color");
        const char* hi = color == "crimson" ? redVelvet::crimson : color == "red" ? redVelvet::red : redVelvet::glow;
        high_ = ember::color(dpy, hi);
        low_ = ember::color(dpy, redVelvet::burgundy);
        const int base = level == "subtle" ? 11 : level == "strong" ? 33 : 22;
        dots_.resize(std::clamp((int)std::lround(base * percent("density")), 1, 48));
        for (auto& dot : dots_) spawn(dot, true);
        last_ = Clock::now();
    }

    bool active() const { return !dots_.empty(); }
    int wait() const {
        return active() ? std::max(0, (int)std::chrono::ceil<std::chrono::milliseconds>(
                            last_ + std::chrono::milliseconds(interval) - Clock::now()).count()) : -1;
    }
    void cleared() {
        for (auto& dot : dots_) dot.visible = false;
    }

    template<class Restore, class Place>
    void tick(Display* dpy, Drawable target, GC gc, int dx, int dy, Restore restore, Place place) {
        if (wait() != 0) return;
        const auto now = Clock::now();
        const double dt = std::min(.15, std::chrono::duration<double>(now - last_).count());
        last_ = now;
        for (auto& dot : dots_) {
            if (dot.visible) restore(dot.x - 6, dot.py - 6, 13);
            dot.visible = false;
        }
        for (auto& dot : dots_) {
            dot.y -= speed_ * dot.speed * dt;
            dot.phase += dt * .9;
            if (dot.y < -8) spawn(dot, false);
            dot.x = std::clamp((int)std::lround(dot.baseX + 6 * std::sin(dot.phase * .75)), 7, width_ - 7);
            dot.py = (int)std::lround(dot.y);
            if (dot.py < 7 || dot.py >= height_ - 7 || !place(dot.x, dot.py)) continue;
            const double pulse = .5 + .5 * std::sin(dot.phase);
            const int r = std::clamp((int)std::lround(dot.size * size_ * (.75 + .25 * pulse)), 1, 4);
            XSetForeground(dpy, gc, low_);
            if (light_ * pulse > .32)
                XFillArc(dpy, target, gc, dx + dot.x - r - 1, dy + dot.py - r - 1, 2 * r + 2, 2 * r + 2, 0, 360 * 64);
            XSetForeground(dpy, gc, light_ * pulse > .52 ? high_ : low_);
            XFillArc(dpy, target, gc, dx + dot.x - r, dy + dot.py - r, 2 * r, 2 * r, 0, 360 * 64);
            dot.visible = true;
        }
        XFlush(dpy);
    }
};
}

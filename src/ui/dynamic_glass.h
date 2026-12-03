#pragma once

#include <X11/extensions/Xcomposite.h>
#include <X11/extensions/Xdamage.h>
#include <X11/extensions/Xrender.h>
#include <map>
#include "liquid.h"

namespace nigor_liquid {

// Amostra só a região do painel, a partir de pixmaps que o compositor já redirecionou.
class Backdrop {
    using Clock = std::chrono::steady_clock;
    static constexpr int divisor = 2;
    Display* display_ = nullptr;
    Window root_ = None, panel_ = None;
    int screen_ = 0, damageEvent_ = 0;
    bool composite_ = false, pending_ = true, stackDirty_ = true, followPanel_ = true;
    Atom wallpaper_ = None;
    Clock::time_point next_{};
    struct Layer {
        Window window;
        Pixmap pixmap;
        int x, y, w, h;
        XRenderPictFormat* format;
    };
    int x_ = 0, y_ = 0, w_ = 0, h_ = 0;
    std::map<Window, Damage> damage_;
    std::vector<Layer> layers_;

    struct SceneRequests {
        Display* display;
        XErrorHandler previous;
        explicit SceneRequests(Display* dpy)
            : display(dpy), previous(XSetErrorHandler([](Display*, XErrorEvent*) { return 0; })) {}
        ~SceneRequests() {
            XSync(display, False);
            XSetErrorHandler(previous);
        }
    };

    void refreshLayers() {
        stackDirty_ = false;
        auto previous = std::move(layers_);
        layers_.clear();
        if (!composite_) return;
        Window serverRoot, parent, *children = nullptr;
        unsigned count = 0;
        if (!XQueryTree(display_, root_, &serverRoot, &parent, &children, &count)) return;
        std::map<Window, Damage> found;
        for (unsigned i = 0; i < count; ++i) {
            const Window window = children[i];
            if (window == panel_) break;
            XWindowAttributes a{};
            if (!XGetWindowAttributes(display_, window, &a) || a.c_class == InputOnly ||
                a.map_state != IsViewable || a.x + a.width <= x_ || a.y + a.height <= y_ ||
                a.x >= x_ + w_ || a.y >= y_ + h_) continue;
            auto* format = XRenderFindVisualFormat(display_, a.visual);
            if (!format) continue;
            const int border = a.border_width;
            const int layerW = a.width + 2 * border, layerH = a.height + 2 * border;
            Pixmap source = None;
            if (auto old = std::find_if(previous.begin(), previous.end(), [&](const Layer& layer) {
                return layer.window == window && layer.pixmap && layer.w == layerW && layer.h == layerH;
            }); old != previous.end()) {
                source = old->pixmap;
                old->pixmap = None;
            } else {
                // Janelas auxiliares do Picom e janelas sem redireção não têm um pixmap Composite.
                Window pixRoot;
                int px, py;
                unsigned pw, ph, pb, depth;
                source = XCompositeNameWindowPixmap(display_, window);
                if (!XGetGeometry(display_, source, &pixRoot, &px, &py, &pw, &ph, &pb, &depth))
                    source = None;
            }
            if (!source) continue;
            layers_.push_back({window, source, a.x, a.y, layerW, layerH, format});
            if (auto match = damage_.find(window); match != damage_.end()) {
                found.emplace(window, match->second);
                damage_.erase(match);
            } else found.emplace(window, XDamageCreate(display_, window, XDamageReportNonEmpty));
        }
        if (children) XFree(children);
        for (const auto& layer : previous)
            if (layer.pixmap) XFreePixmap(display_, layer.pixmap);
        for (const auto& entry : damage_) XDamageDestroy(display_, entry.second);
        damage_ = std::move(found);
    }

    void paste(Picture dest, Drawable src, const XRenderPictFormat* format,
               int srcX, int srcY, int left, int top, int width, int height, int operation) const {
        if (width <= 0 || height <= 0) return;
        Picture picture = XRenderCreatePicture(display_, src, format, 0, nullptr);
        XTransform transform{{{XDoubleToFixed(divisor), 0, XDoubleToFixed(x_ - srcX)},
                              {0, XDoubleToFixed(divisor), XDoubleToFixed(y_ - srcY)},
                              {0, 0, XDoubleToFixed(1)}}};
        XRenderSetPictureTransform(display_, picture, &transform);
        XRenderSetPictureFilter(display_, picture, FilterBilinear, nullptr, 0);
        XRenderComposite(display_, operation, picture, None, dest, left, top, 0, 0, left, top, width, height);
        XRenderFreePicture(display_, picture);
    }

public:
    void start(Display* display, int screen, Window panel, bool followPanel = true) {
        display_ = display;
        screen_ = screen;
        root_ = RootWindow(display, screen);
        panel_ = panel;
        followPanel_ = followPanel;
        int event, error;
        composite_ = nigor_glass::compositor(display, screen) &&
                     XCompositeQueryExtension(display, &event, &error) &&
                     XDamageQueryExtension(display, &damageEvent_, &error);
        wallpaper_ = XInternAtom(display, "_XROOTPMAP_ID", False);
        XWindowAttributes a{};
        if (XGetWindowAttributes(display_, root_, &a))
            XSelectInput(display_, root_, a.your_event_mask | SubstructureNotifyMask | PropertyChangeMask);
    }

    void retarget(Window panel) {
        if (panel_ != panel) { panel_ = panel; pending_ = stackDirty_ = true; }
    }

    void pause() {
        for (const auto& layer : layers_)
            if (layer.pixmap) XFreePixmap(display_, layer.pixmap);
        for (const auto& entry : damage_) XDamageDestroy(display_, entry.second);
        layers_.clear();
        damage_.clear();
        pending_ = stackDirty_ = true;
    }

    void move(int x, int y, int w, int h) {
        if (x != x_ || y != y_ || w != w_ || h != h_) {
            x_ = x; y_ = y; w_ = w; h_ = h;
            pending_ = stackDirty_ = true;
        }
    }

    bool event(const XEvent& event) {
        if (!display_) return false;
        if (composite_ && event.type == damageEvent_ + XDamageNotify) {
            const auto& damage = reinterpret_cast<const XDamageNotifyEvent&>(event);
            if (const auto it = damage_.find(damage.drawable); it != damage_.end() && it->second == damage.damage) {
                XDamageSubtract(display_, it->second, None, None);
                pending_ = true;
            }
            return true;
        }
        if (event.type == PropertyNotify && event.xproperty.window == root_ && event.xproperty.atom == wallpaper_)
            pending_ = true;
        if (composite_ && (event.type == MapNotify || event.type == UnmapNotify)) {
            const Window changed = event.type == MapNotify ? event.xmap.window : event.xunmap.window;
            for (auto& layer : layers_) {
                if (layer.window == changed && layer.pixmap) {
                    XFreePixmap(display_, layer.pixmap);
                    layer.pixmap = None;
                }
            }
        }
        if (followPanel_ && event.type == ConfigureNotify && event.xconfigure.window == panel_) {
            move(event.xconfigure.x, event.xconfigure.y, event.xconfigure.width, event.xconfigure.height);
        } else if (composite_ && (event.type == ConfigureNotify || event.type == MapNotify ||
                   event.type == UnmapNotify || event.type == CirculateNotify || event.type == ReparentNotify ||
                   event.type == DestroyNotify)) {
            stackDirty_ = pending_ = true;
        }
        return false;
    }

    int wait() const {
        if (!display_ || !pending_) return -1;
        return std::max(0, (int)std::chrono::ceil<std::chrono::milliseconds>(next_ - Clock::now()).count());
    }

    bool due(Glass& glass, Params params, const nigor_appearance::Tokens& tokens, bool argb) {
        if (wait() != 0 || w_ <= 0 || h_ <= 0) return false;
        SceneRequests requests(display_);
        pending_ = false;
        next_ = Clock::now() + std::chrono::milliseconds(42);
        if (stackDirty_) refreshLayers();
        const int sw = (w_ + divisor - 1) / divisor, sh = (h_ + divisor - 1) / divisor;
        auto* rgb = XRenderFindVisualFormat(display_, DefaultVisual(display_, screen_));
        if (!rgb) return false;
        const Pixmap pix = XCreatePixmap(display_, root_, sw, sh, DefaultDepth(display_, screen_));
        const Picture canvas = XRenderCreatePicture(display_, pix, rgb, 0, nullptr);
        const auto tint = nigor_glass::rgb(tokens.bg);
        const XRenderColor background{(unsigned short)std::lround(65535 * tint.r),
                                      (unsigned short)std::lround(65535 * tint.g),
                                      (unsigned short)std::lround(65535 * tint.b), 65535};
        XRenderFillRectangle(display_, PictOpSrc, canvas, &background, 0, 0, sw, sh);
        Atom type;
        int format;
        unsigned long n, remaining;
        unsigned char* data = nullptr;
        if (XGetWindowProperty(display_, root_, wallpaper_, 0, 1, False, XA_PIXMAP,
            &type, &format, &n, &remaining, &data) == Success && type == XA_PIXMAP && n == 1) {
            const auto backgroundPixmap = *reinterpret_cast<Pixmap*>(data);
            paste(canvas, backgroundPixmap, rgb, 0, 0, 0, 0, sw, sh, PictOpOver);
        }
        if (data) XFree(data);
        for (const auto& layer : layers_) {
            const int left = std::clamp((layer.x - x_) / divisor, 0, sw);
            const int top = std::clamp((layer.y - y_) / divisor, 0, sh);
            const int right = std::clamp((layer.x + layer.w - x_ + divisor - 1) / divisor, 0, sw);
            const int bottom = std::clamp((layer.y + layer.h - y_ + divisor - 1) / divisor, 0, sh);
            paste(canvas, layer.pixmap, layer.format, layer.x, layer.y, left, top,
                  right - left, bottom - top, PictOpOver);
        }
        auto image = grab(display_, pix, 0, 0, sw, sh, DefaultVisual(display_, screen_));
        XRenderFreePicture(display_, canvas);
        XFreePixmap(display_, pix);
        if (image.px.empty()) return false;
        params.radius /= divisor; params.bezel /= divisor;
        params.bevelMin /= divisor; params.bevelMax /= divisor;
        params.blur /= divisor; params.preBlur /= divisor;
        params.surfaceAlpha = argb ? .94 : 1.0;
        build(glass, std::move(image), params, tokens, argb);
        return true;
    }

    void paint(Drawable target, GC gc, const Glass& glass, const nigor_glass::Surface& surface) const {
        const auto* fmt = XRenderFindVisualFormat(display_, surface.visual);
        if (!fmt || w_ <= 0 || h_ <= 0) return;
        const Pixmap small = XCreatePixmap(display_, root_, glass.w, glass.h, surface.depth);
        put(display_, small, gc, glass, surface.visual, surface.depth);
        const Picture source = XRenderCreatePicture(display_, small, fmt, 0, nullptr);
        const Picture dest = XRenderCreatePicture(display_, target, fmt, 0, nullptr);
        XTransform transform{{{XDoubleToFixed((double)glass.w / w_), 0, 0},
                              {0, XDoubleToFixed((double)glass.h / h_), 0},
                              {0, 0, XDoubleToFixed(1)}}};
        XRenderSetPictureTransform(display_, source, &transform);
        XRenderSetPictureFilter(display_, source, FilterBilinear, nullptr, 0);
        XRenderComposite(display_, PictOpSrc, source, None, dest, 0, 0, 0, 0, 0, 0, w_, h_);
        XRenderFreePicture(display_, source);
        XRenderFreePicture(display_, dest);
        XFreePixmap(display_, small);
    }
};

// As janelas geridas amostram só a região do cliente, excluindo o respetivo frame inteiro.
class LiveWindowGlass {
    Backdrop backdrop_;
    Glass glass_;
    nigor_glass::Surface surface_;
    Window frame_ = None;
    const char* component_;
    bool geometryDirty_ = true, materialDirty_ = true, enabled_ = false, visible_ = false;
    bool started_ = false, reparented_ = true;
    Display* display_ = nullptr;
    Window client_ = None;
    Material material_ = Material::Regular;

public:
    explicit LiveWindowGlass(const char* component) : component_(component) {}
    void moved() { geometryDirty_ = true; }
    void event(const XEvent& event) {
        if (frame_ && ((event.type == ConfigureNotify && event.xconfigure.window == frame_) ||
                       (event.type == MapNotify && event.xmap.window == frame_) ||
                       (event.type == UnmapNotify && event.xunmap.window == frame_))) moved();
        if (client_ && ((event.type == MapNotify && event.xmap.window == client_) ||
                        (event.type == UnmapNotify && event.xunmap.window == client_))) moved();
        if (event.type == ReparentNotify && event.xreparent.window == client_) {
            reparented_ = true;
            moved();
        }
        if (display_ && event.type == PropertyNotify && nigor_appearance::changed(display_, event)) {
            materialDirty_ = true;
            moved();
        }
        backdrop_.event(event);
    }
    int wait() const { return geometryDirty_ ? 0 : enabled_ && visible_ ? backdrop_.wait() : -1; }
    const char* dim(const char* fallback) const { return glass_.ready() ? glass_.dim.c_str() : fallback; }
    bool due(Display* display, Window win, double radius = 0) {
        display_ = display;
        client_ = win;
        if (materialDirty_) {
            materialDirty_ = false;
            enabled_ = wanted();
            material_ = configuredMaterial(component_);
            if (started_) backdrop_.pause();
        }
        if (geometryDirty_) {
            geometryDirty_ = false;
            if (!enabled_) {
                const bool changed = glass_.ready();
                glass_ = {};
                return changed;
            }
            XWindowAttributes attr{};
            visible_ = XGetWindowAttributes(display, win, &attr) && attr.map_state == IsViewable;
            if (!visible_) {
                if (started_) backdrop_.pause();
                return false;
            }
            const int screen = DefaultScreen(display);
            if (reparented_) {
                reparented_ = false;
                Window candidate = win, root, parent, *children = nullptr;
                unsigned count;
                while (XQueryTree(display, candidate, &root, &parent, &children, &count)) {
                    if (children) XFree(children);
                    if (!parent || parent == root) break;
                    candidate = parent;
                }
                frame_ = candidate;
                surface_.visual = attr.visual;
                surface_.depth = attr.depth;
                if (!started_) {
                    backdrop_.start(display, screen, frame_, false);
                    started_ = true;
                } else backdrop_.retarget(frame_);
            }
            Window child;
            int x, y;
            XTranslateCoordinates(display, win, attr.root, 0, 0, &x, &y, &child);
            backdrop_.move(x, y, attr.width, attr.height);
        }
        if (!enabled_ || !started_ || !visible_) return false;
        Params params = preset(material_);
        params.radius = radius;
        return backdrop_.due(glass_, params, nigor_appearance::tokens(nigor_appearance::light()), false);
    }
    bool paint(Display*, Drawable target, GC gc, int w, int h) const {
        if (!glass_.ready() || (w + 1) / 2 != glass_.w || (h + 1) / 2 != glass_.h) return false;
        backdrop_.paint(target, gc, glass_, surface_);
        return true;
    }
};
}

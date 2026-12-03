#pragma once

#include <X11/extensions/Xrender.h>
#include "icon_image.h"

namespace nigor_icon {

// Os glifos PNG têm alfa. Compô-los sobre o destino mantém o fundo dos cartões de vidro.
inline bool paintRedVelvetIcon(Display* display, Drawable dst, const char* name, int size, int x, int y) {
    static std::map<std::pair<std::string, int>, Pixmap> cache;
    const auto key = std::pair{std::string(name), size};
    auto it = cache.find(key);
    if (it == cache.end()) {
        Image src;
        const char* local = std::getenv("NIGOR_LOCAL");
        const auto path = key.first == "nigor-emblem" ?
            std::string(local && *local ? local : "/nigor") + "/share/branding/nigor-emblem.png" : redVelvetIconFile(name, size);
        if (path.empty() || !loadImageFile(path, src)) return false;
        const int screen = DefaultScreen(display);
        XVisualInfo visual{};
        if (!XMatchVisualInfo(display, screen, 32, TrueColor, &visual)) return false;
        const Image glyph = fitToBox(src, size);
        auto* pixels = static_cast<uint32_t*>(std::calloc(size_t(size) * size, sizeof(uint32_t)));
        if (!pixels) return false;
        for (int j = 0; j < glyph.h; ++j)
            for (int i = 0; i < glyph.w; ++i) {
                const auto pixel = glyph.px[size_t(j) * glyph.w + i];
                const uint32_t alpha = pixel >> 24;
                auto channel = [&](int shift) { return (((pixel >> shift) & 255) * alpha + 127) / 255; };
                pixels[size_t(j + (size - glyph.h) / 2) * size + i + (size - glyph.w) / 2] =
                    alpha << 24 | channel(16) << 16 | channel(8) << 8 | channel(0);
            }
        XImage* image = XCreateImage(display, visual.visual, 32, ZPixmap, 0,
                                    reinterpret_cast<char*>(pixels), size, size, 32, 0);
        if (!image) { std::free(pixels); return false; }
        const Pixmap pix = XCreatePixmap(display, dst, size, size, 32);
        const GC gc = XCreateGC(display, pix, 0, nullptr);
        XPutImage(display, pix, gc, image, 0, 0, 0, 0, size, size);
        XFreeGC(display, gc);
        XDestroyImage(image);
        it = cache.emplace(key, pix).first;
    }
    const Picture source = XRenderCreatePicture(display, it->second, XRenderFindStandardFormat(display, PictStandardARGB32), 0, nullptr);
    const auto* fmt = XRenderFindVisualFormat(display, DefaultVisual(display, DefaultScreen(display)));
    const Picture dest = XRenderCreatePicture(display, dst, fmt, 0, nullptr);
    XRenderComposite(display, PictOpOver, source, None, dest, 0, 0, 0, 0, x, y, size, size);
    XRenderFreePicture(display, source);
    XRenderFreePicture(display, dest);
    return true;
}
}

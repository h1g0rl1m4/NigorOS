/* Janelas por trás da barra que desenham sem parar e são destruídas a meio (DamageNotify em voo). */
#include <X11/Xlib.h>
#include <stdlib.h>
#include <unistd.h>
int main(int argc, char** argv) {
    int n = argc > 1 ? atoi(argv[1]) : 60;
    Display* d = XOpenDisplay(NULL); if (!d) return 1;
    int s = DefaultScreen(d), H = DisplayHeight(d, s), W = DisplayWidth(d, s);
    for (int i = 0; i < n; i++) {
        XSetWindowAttributes at = {0}; at.override_redirect = True; at.background_pixel = 0xa31f45;
        Window w = XCreateWindow(d, RootWindow(d, s), 300 + (i * 53) % (W - 900), H - 200, 600, 200, 0, CopyFromParent, InputOutput, CopyFromParent, CWOverrideRedirect | CWBackPixel, &at);
        XMapWindow(d, w); XLowerWindow(d, w); XFlush(d);
        GC gc = XCreateGC(d, w, 0, NULL);
        for (int k = 0; k < 40; k++) { XSetForeground(d, gc, (k * 0x070307) & 0xffffff); XFillRectangle(d, w, gc, 0, 0, 600, 200); XFlush(d); usleep(4000); }
        XFreeGC(d, gc); XDestroyWindow(d, w); XFlush(d);
    }
    XCloseDisplay(d); return 0;
}

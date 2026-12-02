/* arrasta X1 Y1 X2 Y2 — prime o botão 1 em (X1,Y1), arrasta em 10 passos até (X2,Y2) e larga.
 * Só para os ensaios no Xephyr (redimensionar pelo anel, arrastar janelas). cc arrasta.c -lX11 -lXtst */
#include <X11/Xlib.h>
#include <X11/extensions/XTest.h>
#include <stdlib.h>
#include <unistd.h>
int main(int argc, char** argv) {
    if (argc < 5) return 2;
    Display* d = XOpenDisplay(0);
    if (!d) return 1;
    const int x1 = atoi(argv[1]), y1 = atoi(argv[2]), x2 = atoi(argv[3]), y2 = atoi(argv[4]);
    XTestFakeMotionEvent(d, -1, x1, y1, 0); XSync(d, 0); usleep(150000);
    XTestFakeButtonEvent(d, 1, True, 0); XSync(d, 0); usleep(100000);
    for (int i = 1; i <= 10; ++i) {
        XTestFakeMotionEvent(d, -1, x1 + (x2 - x1) * i / 10, y1 + (y2 - y1) * i / 10, 0);
        XSync(d, 0); usleep(30000);
    }
    XTestFakeButtonEvent(d, 1, False, 0); XSync(d, 0); usleep(100000);
    XCloseDisplay(d);
    return 0;
}
